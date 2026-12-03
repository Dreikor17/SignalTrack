// Added in the Dreikor17 fork of krakensdr_suite (not part of the KrakenRF
// original). MIT licence: see LICENSE in this folder.
//
// The comb (comb.hpp).
#include "comb.hpp"

#include <algorithm>
#include <array>

namespace pl {

namespace {

constexpr double kPi = 3.14159265358979323846;

// the off-mains bands, as multiples of the mains: no harmonic up to the 10th
// of a frequency in them lands on one of the mains' within the band's width
constexpr double kNull[] = {1.0217, 1.0450, 1.0683, 1.0917};

}  // namespace

void Comb::configure(double rate, const Params& p) {
    p_ = p;
    rate_ = rate > 0 ? rate : 2.4e6;
    H_ = std::clamp(p_.comb_harm, 1, 20);
    freqs_.clear();
    const double df = std::max(1e-4, p_.comb_df_hz);
    const int half = static_cast<int>(std::lround(p_.lock_search_hz / df));
    for (int i = -half; i <= half; i++) freqs_.push_back(p_.line_hz + i * df);
    nmain_ = static_cast<int>(freqs_.size());
    for (double r : kNull)
        for (int i = -half; i <= half; i++) freqs_.push_back(p_.line_hz * r + i * df);
    reset();
}

void Comb::reset() {
    blocks_.clear();
    ev_.clear();
    bin_ = -1;
    bin_n_ = 0;
    last_eval_ = -1;
    present_ = false;
    agree_ = fails_ = 0;
    f_last_ = NAN;
    last_ = CombReport{};
}

Comb::Block& Comb::block_for(int64_t k) {
    if (blocks_.empty() || blocks_.back().k < k) {
        blocks_.emplace_back();
        blocks_.back().k = k;
        blocks_.back().S.assign(freqs_.size() * static_cast<size_t>(H_), std::complex<float>(0, 0));
    }
    return blocks_.back();
}

void Comb::add(uint64_t pos) {
    const int64_t b = static_cast<int64_t>(static_cast<double>(pos) / rate_ / bin_s_);
    if (b != bin_) {
        flush_bin();
        bin_ = b;
    }
    bin_n_ += 1;
}

// the 0.1 ms bin is complete: into its block's sums
void Comb::flush_bin() {
    if (bin_ < 0 || bin_n_ <= 0) {
        bin_n_ = 0;
        return;
    }
    const double t = (static_cast<double>(bin_) + 0.5) * bin_s_;
    const double step = std::max(0.05, p_.comb_step_s);
    Block& B = block_for(static_cast<int64_t>(std::floor(t / step)));
    const float c = bin_n_;
    for (size_t fi = 0; fi < freqs_.size(); fi++) {
        const double ph = freqs_[fi] * t;
        const float a = static_cast<float>(-2 * kPi * (ph - std::floor(ph)));
        const std::complex<float> z(std::cos(a), std::sin(a));
        std::complex<float> zk = z;
        std::complex<float>* S = &B.S[fi * static_cast<size_t>(H_)];
        for (int h = 0; h < H_; h++) {
            S[h] += c * zk;
            zk *= z;
        }
    }
    B.n += c;
    ev_.push_back({t, c});
    bin_n_ = 0;
}

bool Comb::step(double now, bool held, CombReport& r) {
    const double step = std::max(0.05, p_.comb_step_s);
    const int64_t kdone = static_cast<int64_t>(std::floor(now / step)) - 1;   // the last complete block
    if (kdone <= last_eval_) return false;
    last_eval_ = kdone;
    if (bin_ >= 0 && (static_cast<double>(bin_) + 1) * bin_s_ <= now) flush_bin();
    const int nwin = std::max(1, static_cast<int>(std::lround(p_.comb_window_s / step)));
    const int64_t k0 = kdone - nwin + 1;
    while (!blocks_.empty() && blocks_.front().k < k0) blocks_.pop_front();
    const double from = static_cast<double>(k0) * step, to = static_cast<double>(kdone + 1) * step;
    while (!ev_.empty() && ev_.front().first < from) ev_.pop_front();
    r = CombReport{};
    r.t = now;
    r.present = present_;
    if (held) {
        // held (calibration noise, a guard): nothing changes
        r.held = true;
        r.f = last_.f;
        last_ = r;
        return true;
    }
    std::vector<double> Z(freqs_.size(), 0.0);
    std::vector<std::complex<float>> S;
    double n = 0;
    for (auto& B : blocks_)
        if (B.k <= kdone) n += B.n;
    r.n = n;
    if (n >= 2) {
        S.assign(freqs_.size() * static_cast<size_t>(H_), std::complex<float>(0, 0));
        for (auto& B : blocks_) {
            if (B.k > kdone) continue;
            for (size_t i = 0; i < S.size(); i++) S[i] += B.S[i];
        }
        for (size_t fi = 0; fi < freqs_.size(); fi++) {
            double z = 0;
            for (int h = 0; h < H_; h++) z += std::norm(S[fi * static_cast<size_t>(H_) + static_cast<size_t>(h)]);
            Z[fi] = 2.0 * z / n;
        }
    }
    int best = 0;
    for (int i = 1; i < nmain_; i++)
        if (Z[static_cast<size_t>(i)] > Z[static_cast<size_t>(best)]) best = i;
    double zn = 0;
    for (size_t i = static_cast<size_t>(nmain_); i < Z.size(); i++) zn = std::max(zn, Z[i]);
    r.z = Z[static_cast<size_t>(best)];
    r.z_null = zn;
    r.ratio = r.z / std::max(zn, 2.0 * H_);
    // the grid's frequency lies well inside the range: a best at (or near) its
    // end means a stronger peak outside it - not the mains
    const int edge_n = std::max(1, static_cast<int>(std::lround(p_.comb_edge_hz / std::max(1e-4, p_.comb_df_hz))));
    r.edge = best < edge_n || best > nmain_ - 1 - edge_n;
    // the peak between the frequencies tried (a parabola through three)
    double f = freqs_[static_cast<size_t>(best)];
    if (best > 0 && best < nmain_ - 1) {
        const double a = Z[static_cast<size_t>(best - 1)], b = Z[static_cast<size_t>(best)], c = Z[static_cast<size_t>(best + 1)];
        const double d = a - 2 * b + c;
        if (d < 0) f += std::clamp(0.5 * (a - c) / d, -0.5, 0.5) * (freqs_[1] - freqs_[0]);
    }
    r.f = f;
    // the first two harmonics' share (for the debug dump only: sources on
    // three phases cancel there, so it can't be a rule)
    if (!S.empty()) {
        double lo = 0, all = 0;
        for (int h = 0; h < H_; h++) {
            const double e = std::norm(S[static_cast<size_t>(best) * static_cast<size_t>(H_) + static_cast<size_t>(h)]);
            all += e;
            if (h < 2) lo += e;
        }
        r.low = all > 0 ? lo / all : 0;
    }
    const bool comb = n >= p_.comb_min_n && !r.edge && r.z >= p_.comb_z_min && r.ratio >= p_.comb_ratio;
    if (comb) profile(f, from, to, r);
    r.pass = comb && !r.solid;
    if (r.pass) {
        agree_ = agree_ > 0 && std::isfinite(f_last_) && std::fabs(f - f_last_) <= p_.comb_df_max_hz ? agree_ + 1 : 1;
        f_last_ = f;
        fails_ = 0;
    } else {
        agree_ = 0;
        fails_++;
    }
    if (!present_ && agree_ >= p_.comb_acquire) {
        present_ = true;
        r.acquired = true;
    } else if (present_ && fails_ >= p_.comb_lose) {
        present_ = false;
        r.lost = true;
    }
    r.present = present_;
    last_ = r;
    return true;
}

// where in the cycle: the window's hot bins folded at f over one cycle (64
// bins); the active bins are those clearly over the cycle's quiet part (the
// median bin). Its widest run of active bins says at one instant (a device)
// or spread (arcing); how full they are, sparks or something solid
void Comb::profile(double f, double from, double to, CombReport& r) const {
    constexpr int NB = 64;
    std::array<double, NB> h{};
    for (auto& e : ev_) {
        if (e.first < from || e.first >= to) continue;
        const double ph = f * e.first;
        h[static_cast<size_t>(std::min(NB - 1, static_cast<int>((ph - std::floor(ph)) * NB)))] += e.second;
    }
    std::array<double, NB> s = h;
    std::nth_element(s.begin(), s.begin() + NB / 2, s.end());
    const double base = s[NB / 2];
    const int ip = static_cast<int>(std::max_element(h.begin(), h.end()) - h.begin());
    const double top = h[static_cast<size_t>(ip)] - base;
    if (!(top > 0)) return;
    const double thr = base + std::max(3.0 * std::sqrt(base + 1.0), 0.1 * top);
    std::array<bool, NB> on{};
    int act = 0;
    double near = 0, far = 0, hot = 0;
    for (int i = 0; i < NB; i++) {
        const double x = h[static_cast<size_t>(i)] - base;
        on[static_cast<size_t>(i)] = h[static_cast<size_t>(i)] > thr;
        if (on[static_cast<size_t>(i)]) {
            act++;
            hot += h[static_cast<size_t>(i)];
        }
        if (x <= 0) continue;
        int d = std::abs(i - ip);
        d = std::min(d, NB - d);
        (d <= NB / 4 ? near : far) += x;
    }
    r.halves = far >= 0.25 * near ? 2 : 1;
    // the widest run of active bins (round the circle)
    int run = 0, best = 0;
    for (int i = 0; i < 2 * NB && act < NB; i++) {
        run = on[static_cast<size_t>(i % NB)] ? run + 1 : 0;
        best = std::max(best, std::min(run, NB));
    }
    if (act == NB) best = NB;
    r.width_ms = best * (1000.0 / f / NB);
    r.narrow = r.width_ms <= p_.comb_narrow_ms;
    // the 10 us bins that fall in one profile bin over the window
    const double per = (to - from) / 10e-6 / NB;
    r.duty = act > 0 && per > 0 ? hot / (act * per) : 0;
    r.solid = r.duty > p_.comb_solid;
}

}  // namespace pl
