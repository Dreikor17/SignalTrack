// Added in the Dreikor17 fork of krakensdr_suite (not part of the KrakenRF
// original). MIT licence: see LICENSE in this folder.
//
// Stages 0-3 of the power-line noise detector (spark.hpp).
#include "spark.hpp"

#include "kraken_fft.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace pl {

namespace {

constexpr double kPi = 3.14159265358979323846;

float db(float v) { return 10.0f * std::log10(std::max(v, 1e-30f)); }

// the top eigenvalue's share of the trace of a Hermitian m x m (power
// iteration from its strongest column); its unit eigenvector into u if given
float rank1_share(const cf* R, int m, cf* u = nullptr) {
    double tr = 0;
    int jmax = 0;
    for (int i = 0; i < m; i++) {
        tr += R[i * m + i].real();
        if (R[i * m + i].real() > R[jmax * m + jmax].real()) jmax = i;
    }
    if (!(tr > 0)) return 1;
    std::complex<double> v[MAXM], w[MAXM];
    double nn = 0;
    for (int i = 0; i < m; i++) {
        v[i] = std::complex<double>(R[i * m + jmax]);
        nn += std::norm(v[i]);
    }
    nn = std::sqrt(nn);
    if (!(nn > 0)) return 0;
    for (int i = 0; i < m; i++) v[i] /= nn;
    double lam = 0;
    for (int it = 0; it < 40; it++) {
        nn = 0;
        for (int i = 0; i < m; i++) {
            std::complex<double> s = 0;
            for (int j = 0; j < m; j++) s += std::complex<double>(R[i * m + j]) * v[j];
            w[i] = s;
            nn += std::norm(s);
        }
        nn = std::sqrt(nn);
        if (!(nn > 0)) return 0;
        for (int i = 0; i < m; i++) v[i] = w[i] / nn;
        lam = nn;   // |R v| with |v| = 1
    }
    if (u)
        for (int i = 0; i < m; i++) u[i] = cf(static_cast<float>(v[i].real()), static_cast<float>(v[i].imag()));
    return static_cast<float>(lam / tr);
}

// |a^H b|^2 of two unit vectors
float similarity(const cf* a, const cf* b, int m) {
    cf s = 0;
    for (int i = 0; i < m; i++) s += std::conj(a[i]) * b[i];
    return std::norm(s);
}

}  // namespace

void Detector::configure(int m, double rate, const Params& p) {
    p_ = p;
    m_ = std::clamp(m, 1, MAXM);
    rate_ = rate > 0 ? rate : 2.4e6;
    for (auto& b : buf_) b.assign(CHUNK, cf{});
    fill_ = 0;
    pos_ = chunk0_ = done_ = 0;
    hist_.clear();
    spec_hist_.clear();
    if (!fft_plan_) {
        fft_in_ = kfft_alloc_complex(NB);
        fft_out_ = kfft_alloc_complex(NB);
        fft_plan_ = kfft_plan_dft_1d(NB, static_cast<kfft_complex*>(fft_in_), static_cast<kfft_complex*>(fft_out_), KFFT_FORWARD);
        // Hann: a strong carrier leaks into a few bins, not across the band
        for (int t = 0; t < NB; t++) win_[t] = static_cast<float>(0.5 - 0.5 * std::cos(2 * kPi * t / NB));
    }
    cal_ = false;
    hold_until_ = 0;
    open_ = false;
    prof_.clear();
    closing_.clear();
    cur_.clear();
    pending_.clear();
    for (auto& r : ring_) std::fill(std::begin(r), std::end(r), cf{});
    st = Stats{};
    marks.clear();
    hot.clear();
    hbin_ = UINT64_MAX;
    hmax_ = 0;
    hrun0_ = 0;
    hrun_ = 0;
    hbin_n_ = static_cast<uint64_t>(std::max<long long>(1, std::llround(rate_ * 10e-6)));
    hot_thr_ = std::pow(10.0f, (p_.comb_db + (m_ == 1 ? 3.0f : 0.0f)) / 10);
    guard(p_.reset_guard_s);
}

Detector::~Detector() {
    if (fft_plan_) kfft_destroy_plan(static_cast<kfft_plan>(fft_plan_));
    if (fft_in_) kfft_free(fft_in_);
    if (fft_out_) kfft_free(fft_out_);
}

float Detector::spectrum_change(float th_db, bool up) const {
    if (spec_hist_.size() < 4) return 0;
    std::vector<float> h(spec_hist_.size());
    int n = 0, moved = 0;
    for (int j = 0; j < NB; j++) {
        const int f = j < NB / 2 ? j : j - NB;   // signed bin
        if (std::abs(f) >= NB * 3 / 8) continue;  // the central 75 %: inside the receiver's passband
        for (size_t i = 0; i < spec_hist_.size(); i++) h[i] = spec_hist_[i][static_cast<size_t>(j)];
        std::nth_element(h.begin(), h.begin() + static_cast<long>(h.size() / 2), h.end());
        const float d = db(spec_[static_cast<size_t>(j)] / std::max(h[h.size() / 2], 1e-20f));
        moved += up ? d >= th_db : d <= -th_db;
        n++;
    }
    return n ? static_cast<float>(moved) / n : 0;
}

void Detector::guard(double s) {
    const uint64_t until = pos_ + static_cast<uint64_t>(std::max(0.0, s) * rate_);
    if (until > hold_until_) marks.push_back({pos_, until, 'g'});
    hold_until_ = std::max(hold_until_, until);
}

double Detector::floor_dbfs() const {
    double s = 0;
    for (int k = 0; k < m_; k++) s += db(floor_[k]);
    return m_ ? s / m_ : -999;
}

void Detector::push(const cf* const* x, int m, size_t n, std::vector<Spark>& out) {
    m = std::min(m, m_);
    size_t i = 0;
    while (i < n) {
        const size_t take = std::min(n - i, CHUNK - fill_);
        for (int k = 0; k < m; k++) std::copy(x[k] + i, x[k] + i + take, buf_[k].begin() + static_cast<long>(fill_));
        fill_ += take;
        pos_ += take;
        i += take;
        if (fill_ == CHUNK) {
            chunk(out);
            chunk0_ += CHUNK;
            fill_ = 0;
        }
    }
}

void Detector::chunk(std::vector<Spark>& out) {
    const int m = m_;
    const uint64_t end = chunk0_ + CHUNK;
    const uint64_t guard_n = static_cast<uint64_t>(p_.cal_guard_s * rate_);

    // --- stage 0: the floor of every antenna, the calibration hold -----------
    float tmp[CHUNK / MEAN_N];
    for (int k = 0; k < m; k++) {
        const cf* b = buf_[k].data();
        for (size_t j = 0; j < CHUNK / MEAN_N; j++) {
            float s = 0;
            for (int t = 0; t < MEAN_N; t++) s += std::norm(b[j * MEAN_N + t]);
            tmp[j] = s / MEAN_N;
        }
        const size_t mid = CHUNK / MEAN_N / 2;
        std::nth_element(tmp, tmp + mid, tmp + CHUNK / MEAN_N);
        floor_[k] = std::max(tmp[mid], 1e-12f);
    }
    // antenna 0's spectrum: 64 blocks of 64 samples spread over the chunk, the
    // MEDIAN of every bin over them - a short broadband burst in one block (an
    // ADS-B-like packet) must not look like the noise source filling the band
    {
        auto* in = static_cast<kfft_complex*>(fft_in_);
        auto* o = static_cast<kfft_complex*>(fft_out_);
        constexpr int NBLK = 64;
        static thread_local float bins[NB][NBLK];
        const size_t step = CHUNK / NBLK;
        for (int blk = 0; blk < NBLK; blk++) {
            const cf* b = buf_[0].data() + static_cast<size_t>(blk) * step;
            for (int t = 0; t < NB; t++) {
                in[t][0] = b[t].real() * win_[t];
                in[t][1] = b[t].imag() * win_[t];
            }
            kfft_execute(static_cast<kfft_plan>(fft_plan_));
            for (int j = 0; j < NB; j++) bins[j][blk] = o[j][0] * o[j][0] + o[j][1] * o[j][1];
        }
        for (int j = 0; j < NB; j++) {
            std::nth_element(bins[j], bins[j] + NBLK / 2, bins[j] + NBLK);
            spec_[static_cast<size_t>(j)] = bins[j][NBLK / 2];
        }
    }
    const bool have = hist_.size() >= 4;
    float rise[MAXM] = {};
    if (have) {
        std::vector<float> h(hist_.size());
        for (int k = 0; k < m; k++) {
            for (size_t j = 0; j < hist_.size(); j++) h[j] = hist_[j][static_cast<size_t>(k)];
            std::nth_element(h.begin(), h.begin() + static_cast<long>(h.size() / 2), h.end());
            rise[k] = db(floor_[k] / std::max(h[h.size() / 2], 1e-12f));
        }
    }
    const int need = std::max(1, static_cast<int>(std::ceil(0.8 * m)));
    int nup = 0, nback = 0, ndown = 0;
    for (int k = 0; k < m; k++) {
        nup += rise[k] >= p_.cal_rise_db;
        nback += rise[k] < 3;
        ndown += rise[k] <= -6;
    }
    // a rise / fall on every antenna that fills the band = the noise source;
    // one that doesn't (a carrier keying up nearby) is no reason to hold
    const float share_up = have && nup >= need ? spectrum_change(3, true) : 0;
    if (!cal_ && have && nup >= need && share_up >= p_.cal_bins) {
        // calibration noise (or another broadband step on every antenna):
        // nothing from now on, nor what the chunk before still holds back
        cal_ = true;
        st.holds++;
        cal_from_ = chunk0_ >= CHUNK ? chunk0_ - CHUNK : 0;   // the chunk before is dropped too
        cal_share_ = share_up;
        marks.push_back({cal_from_, 0, 'C', share_up});
        pending_.clear();
        closing_.clear();
        open_ = false;
    } else if (cal_ && nback >= need) {
        cal_ = false;
        hold_until_ = std::max(hold_until_, end + guard_n);
        marks.push_back({cal_from_, end + guard_n, 'c', cal_share_});
    }
    if (!cal_ && have && ndown >= need && spectrum_change(3, false) >= p_.cal_bins) {
        // the floor fell on every antenna: we started inside a calibration - a new baseline
        hist_.clear();
        spec_hist_.clear();
        hold_until_ = std::max(hold_until_, end + guard_n);
    }
    if (!cal_) {
        std::array<float, MAXM> f{};
        for (int k = 0; k < m; k++) f[static_cast<size_t>(k)] = floor_[k];
        hist_.push_back(f);
        while (hist_.size() > 16) hist_.pop_front();
        spec_hist_.push_back(spec_);
        while (spec_hist_.size() > 16) spec_hist_.pop_front();
    }

    // --- stages 1-2: candidates, events, checks ------------------------------
    float inv[MAXM];
    for (int k = 0; k < m; k++) inv[k] = 1.0f / floor_[k];
    const float lo = std::pow(10.0f, p_.low_db / 10), hi = std::pow(10.0f, p_.sens_db / 10);
    const int needc = m == 1 ? 1 : m == 2 ? 2 : std::max(2, static_cast<int>(std::ceil(0.6 * m)));
    const float clip = p_.clip_level, clip_abs2 = 1.69f;   // |x| >= 1.3: a clipped sample turned by the calibration
    const size_t prof_cap = static_cast<size_t>(p_.max_extent + p_.merge_gap + 16);
    uint64_t cand_n = 0;
    st.samples += CHUNK;
    for (size_t i = 0; i < CHUNK; i++) {
        const uint64_t p = chunk0_ + i;
        for (int k = 0; k < m; k++) ring_[k][p % RING] = buf_[k][i];
        // closed events whose samples after the peak are in the ring now
        while (!closing_.empty() && p >= closing_.front().pos + 8) {
            check(closing_.front());
            cur_.push_back(closing_.front());
            closing_.pop_front();
        }
        if (cal_ || p < hold_until_) {
            st.held_samples++;
            if (open_) {
                open_ = false;
                prof_.clear();
            }
            continue;
        }
        float q[MAXM];
        float qmax = 0, qsum = 0;
        int nlo = 0;
        bool clipped = false;
        for (int k = 0; k < m; k++) {
            const cf v = buf_[k][i];
            q[k] = std::norm(v) * inv[k];
            qmax = std::max(qmax, q[k]);
            qsum += q[k];
            nlo += q[k] >= lo;
            clipped = clipped || std::fabs(v.real()) >= clip || std::fabs(v.imag()) >= clip || std::norm(v) >= clip_abs2;
        }
        st.clipped_samples += clipped;
        // M6, the comb: the strongest sample of every 10 us bin - the
        // antennas' power averaged, each over its own floor (a clipped one
        // counts as strong)
        {
            const uint64_t hb = p / hbin_n_;
            if (hb != hbin_) {
                if (hbin_ != UINT64_MAX) hot_bin(hbin_, hmax_ >= hot_thr_);
                hbin_ = hb;
                hmax_ = 0;
            }
            hmax_ = std::max(hmax_, clipped ? std::numeric_limits<float>::max() : qsum / static_cast<float>(m));
        }
        const bool cand = p_.use_sum ? qsum >= p_.sum_thr : (nlo >= needc && qmax >= hi);
        cand_n += cand;
        if (open_ && p - last_cand_ > static_cast<uint64_t>(p_.merge_gap)) {
            finish(ev_, cur_);
            open_ = false;
        }
        if (cand && !open_) {
            open_ = true;
            ev_ = Spark{};
            ev_.a = p;
            ev_.m = m;
            ev_.mean_db = -1e9f;
            prof_.clear();
        }
        if (!open_) continue;
        if (cand) {
            last_cand_ = p;
            ev_.b = p;
        }
        if (prof_.size() < prof_cap) prof_.push_back({p, qsum / m});
        if (clipped) ev_.clipped = true;
        if (nlo >= 1 && !clipped) {
            for (int a = 0; a < m; a++)
                for (int b = 0; b < m; b++) ev_.R[static_cast<size_t>(a * m + b)] += buf_[a][i] * std::conj(buf_[b][i]);
            ev_.nR++;
        }
        if (cand && db(qsum / m) > ev_.mean_db) {
            ev_.pos = p;
            ev_.mean_db = db(qsum / m);
            ev_.peak_db = db(qmax);
            ev_.ants = nlo;
            if (m >= 3) {
                float s[MAXM];
                std::copy(q, q + m, s);
                std::nth_element(s, s + m / 2, s + m);
                ev_.bal_db = db(qmax / std::max(s[m / 2], 1e-12f));
            }
        }
    }

    // a chunk crowded with candidates: a broadband burst (a calibration
    // starting, a strong digital burst) - dropped with the chunk before
    if (static_cast<float>(cand_n) > p_.burst_frac * static_cast<float>(CHUNK)) {
        st.bursts++;
        marks.push_back({chunk0_ >= CHUNK ? chunk0_ - CHUNK : 0, end, 'b'});
        pending_.clear();
        cur_.clear();
    }
    for (auto& s : pending_) out.push_back(s);
    pending_.swap(cur_);
    cur_.clear();
    uint64_t d = end;
    if (!pending_.empty()) d = std::min(d, pending_.front().pos);
    if (!closing_.empty()) d = std::min(d, closing_.front().pos);
    if (open_) d = std::min(d, ev_.a);
    done_ = std::max(done_, d);
}

// M6, the comb: a 10 us bin is complete. Hot bins in a row are a run; a run
// of at most comb_run_max is impulses (sparks, a dimmer's edge) and goes to
// the comb, a longer one is something solid (a carrier keying up, a hum
// clipping, a long burst) and is dropped whole. A gap in the bins (held
// samples) ends a run too
void Detector::hot_bin(uint64_t b, bool is_hot) {
    if (is_hot && hrun_ > 0 && b == hrun0_ + static_cast<uint64_t>(hrun_)) {
        hrun_++;
        return;
    }
    if (hrun_ > 0 && hrun_ <= p_.comb_run_max)
        for (int k = 0; k < hrun_; k++) hot.push_back((hrun0_ + static_cast<uint64_t>(k)) * hbin_n_);
    hrun_ = 0;
    if (is_hot) {
        hrun0_ = b;
        hrun_ = 1;
    }
}

// the event is complete: its width, then it waits in closing_ for the
// samples after its peak
void Detector::finish(Spark& e, std::vector<Spark>& into) {
    (void)into;
    float pk = 0;
    for (auto& v : prof_) pk = std::max(pk, v.second);
    uint64_t f = 0, l = 0;
    bool any = false;
    for (auto& v : prof_)
        if (v.second >= pk * 0.1f) {
            if (!any) f = v.first;
            l = v.first;
            any = true;
        }
    e.width = any ? static_cast<int>(l - f + 1) : 0;
    prof_.clear();
    closing_.push_back(e);
}

void Detector::check(Spark& e) {
    const int m = e.m;
    st.events++;
    char why = 0;
    const uint64_t extent = e.b - e.a + 1;
    if (extent > static_cast<uint64_t>(p_.max_extent)) {
        why = 'x';
    } else if (e.width > p_.max_width) {
        why = 'w';
    } else {
        if (m >= 2 && !e.clipped && e.nR >= 1) {
            e.rank1 = rank1_share(e.R.data(), m, e.u.data());
            e.has_u = true;
            if (e.nR >= 2 && e.rank1 < p_.rank1_min) why = 'r';
        }
        if (!why && m >= 3 && e.bal_db > p_.balance_max_db) why = 'b';
        if (!why && !e.clipped && e.peak_db >= p_.flat_min_db) {
            // 16 samples around the peak on its strongest antenna, the 11
            // central bins of their spectrum (an impulse is flat there): the
            // excess over the noise, geometric over arithmetic mean
            int kb = 0;
            float best = -1;
            for (int k = 0; k < m; k++) {
                const float v = std::norm(ring_[k][e.pos % RING]) / floor_[k];
                if (v > best) {
                    best = v;
                    kb = k;
                }
            }
            cf y[16];
            for (int t = 0; t < 16; t++) y[t] = ring_[kb][(e.pos + RING - 7 + static_cast<uint64_t>(t)) % RING];
            const float nb = 16 * floor_[kb];
            double lsum = 0, sum = 0;
            int nbin = 0;
            for (int j = -5; j <= 5; j++) {
                std::complex<double> X = 0;
                for (int t = 0; t < 16; t++) X += std::complex<double>(y[t]) * std::polar(1.0, -2 * kPi * j * t / 16.0);
                const double E = std::max(std::norm(X) - nb, 1e-3 * nb);
                lsum += std::log(E);
                sum += E;
                nbin++;
            }
            e.flat = static_cast<float>(std::exp(lsum / nbin) / (sum / nbin));
            if (e.flat < p_.flat_min) why = 'f';
        }
    }
    e.why = why;
    e.pass = !why;
    switch (why) {
        case 'x': st.rej_x++; break;
        case 'w': st.rej_w++; break;
        case 'r': st.rej_r++; break;
        case 'b': st.rej_b++; break;
        case 'f': st.rej_f++; break;
        default:
            st.sparks++;
            st.clipped_sparks += e.clipped;
    }
}

// --- stage 3: groups --------------------------------------------------------
// Sparks close in time AND from the same direction: two sources whose groups
// overlap in time (phases 60 degrees apart: 2.8 ms) stay apart, and so do two
// single impulses from two places (dimmers firing 0.7 ms apart). A spark
// without a direction (clipped, one antenna) joins by time alone.

void Grouper::configure(double rate, const Params& p) {
    gap_ = static_cast<uint64_t>(std::llround(p.group_gap_s * rate));
    span_ = static_cast<uint64_t>(std::llround(p.group_max_s * rate));
    sim_min_ = p.group_sim_min;
    open_max_ = static_cast<size_t>(std::max(1, p.group_open_max));
    open_.clear();
}

void Grouper::add(const Spark& s, std::vector<Group>& out) {
    if (!s.pass) return;
    int best = -1;
    float best_sim = -1;
    uint64_t best_last = 0;
    for (size_t i = 0; i < open_.size(); i++) {
        const Group& g = open_[i];
        if (s.pos < g.last || s.pos - g.last > gap_ || s.pos - g.first > span_) continue;
        if (s.has_u && g.has_v) {
            const float sim = similarity(s.u.data(), g.v.data(), s.m);
            if (sim >= sim_min_ && sim > best_sim) {
                best = static_cast<int>(i);
                best_sim = sim;
            }
        } else if (best_sim < 0 && (best < 0 || g.last > best_last)) {
            best = static_cast<int>(i);   // by time alone: the latest
            best_last = g.last;
        }
    }
    if (best < 0) {
        if (open_.size() >= open_max_) {
            // too many at once: the oldest is done
            auto it = std::min_element(open_.begin(), open_.end(), [](const Group& a, const Group& b) { return a.last < b.last; });
            out.push_back(std::move(*it));
            open_.erase(it);
        }
        open_.emplace_back();
        open_.back().first = s.pos;
        open_.back().m = s.m;
        best = static_cast<int>(open_.size() - 1);
    }
    Group& g = open_[static_cast<size_t>(best)];
    g.last = s.pos;
    g.n++;
    g.nclip += s.clipped;
    g.peak_db = std::max(g.peak_db, s.peak_db);
    g.pos.push_back(s.pos);
    g.lv.push_back(s.peak_db);
    if (s.has_u) {
        for (int k = 0; k < s.m * s.m; k++) g.R[static_cast<size_t>(k)] += s.R[static_cast<size_t>(k)];
        g.rank1 = rank1_share(g.R.data(), s.m, g.v.data());
        g.has_v = true;
    }
}

void Grouper::flush(uint64_t done, std::vector<Group>& out) {
    const size_t n0 = out.size();
    for (size_t i = 0; i < open_.size();) {
        if (done > open_[i].last + gap_) {
            out.push_back(std::move(open_[i]));
            open_.erase(open_.begin() + static_cast<long>(i));
        } else {
            i++;
        }
    }
    std::sort(out.begin() + static_cast<long>(n0), out.end(), [](const Group& a, const Group& b) { return a.first < b.first; });
}

}  // namespace pl
