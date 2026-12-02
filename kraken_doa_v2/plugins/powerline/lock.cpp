// Added in the Dreikor17 fork of krakensdr_suite (not part of the KrakenRF
// original). MIT licence: see LICENSE in this folder.
//
// Stages 4-5 of the power-line noise detector (lock.hpp).
#include "lock.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace pl {

namespace {

constexpr double kPi = 3.14159265358979323846;

double frac(double x) { return x - std::floor(x); }

float similarity(const cf* a, const cf* b, int m) {
    cf s = 0;
    for (int i = 0; i < m; i++) s += std::conj(a[i]) * b[i];
    return std::norm(s);
}

// P(chi^2 with 2m degrees of freedom > z)
double chi2_sf_even(double z, int m) {
    if (!(z > 0)) return 1;
    const double h = z / 2;
    double term = 1, sum = 1;
    for (int k = 1; k < m; k++) {
        term *= h / k;
        sum += term;
    }
    return std::min(1.0, std::exp(-h) * sum);
}

}  // namespace

// --- stage 4 -----------------------------------------------------------------

int Recurrence::add(const GroupEv& g, double T) {
    const double keep = p_.rec_cycles * T + 2 * p_.rec_tol_s;
    while (!hist_.empty() && hist_.front().t < g.t - keep) hist_.pop_front();
    int hits = 0;
    for (int k = 1; k <= p_.rec_cycles; k++) {
        const double want = g.t - k * T;
        for (const GroupEv& h : hist_) {
            if (std::fabs(h.t - want) > p_.rec_tol_s) continue;
            if (g.has_v && h.has_v && g.m == h.m && similarity(g.v.data(), h.v.data(), g.m) < p_.group_sim_min) continue;
            hits++;
            break;
        }
    }
    hist_.push_back(g);
    return hits;
}

// --- stage 5 -----------------------------------------------------------------

void MainsLock::configure(const Params& p) {
    p_ = p;
    reset();
}

void MainsLock::reset() {
    ev_.clear();
    next_ = 0;
    locked_ = false;
    bad_ = 0;
    agree_ = 0;
    f_last_ = NAN;
    grace_until_ = 0;
    f_t_ = f_last_t_ = 0;
    f_ = p_.line_hz;
    anchor_t_ = anchor_ph_ = anchor1_ = 0;
    have_ref_ = false;
    phase_valid_ = false;
    lost_at_ = -1e9;
}

double MainsLock::fold1(double t) const { return frac(anchor1_ + f_ * (t - anchor_t_)); }

// the tracked phase set back by d of a half-cycle (the full cycle by half that)
void MainsLock::shift(double d) {
    anchor_ph_ = frac(anchor_ph_ - d);
    anchor1_ = frac(anchor1_ - 0.5 * d);
}

// Z^2_m of the times folded at f2 (twice the mains: both polarities' groups
// fall on one half-cycle)
double MainsLock::zstat(const double* t, size_t n, double f2) const {
    if (n == 0) return 0;
    const int m = p_.lock_harm;
    double c[8] = {}, s[8] = {};
    const double t0 = t[0];
    for (size_t i = 0; i < n; i++) {
        const double ph = 2 * kPi * frac(f2 * (t[i] - t0));
        for (int k = 1; k <= m; k++) {
            c[k - 1] += std::cos(k * ph);
            s[k - 1] += std::sin(k * ph);
        }
    }
    double z = 0;
    for (int k = 0; k < m; k++) z += c[k] * c[k] + s[k] * s[k];
    return 2.0 * z / static_cast<double>(n);
}

double MainsLock::fold(double t) const { return frac(anchor_ph_ + 2 * f_ * (t - anchor_t_)); }

bool MainsLock::in_step(double t) const {
    if (!locked_ || !have_ref_) return false;
    const float mx = *std::max_element(ref_.begin(), ref_.end());
    const int b = std::min(HB - 1, static_cast<int>(fold(t) * HB));
    float v = 0;
    for (int d = -1; d <= 1; d++) v = std::max(v, ref_[static_cast<size_t>((b + d + HB) % HB)]);
    return mx > 0 && v >= p_.instep_frac * mx;
}

bool MainsLock::step(double now, bool held, LockReport& r) {
    if (now < next_) return false;
    next_ = now + p_.lock_step_s;
    r = LockReport{};
    r.t = now;
    r.held = held;
    while (!ev_.empty() && ev_.front() < now - p_.lock_window_s) ev_.pop_front();
    // the tracked phase moves on at the frequency it had (through a short
    // loss of the lock too: the sources keep their places in the cycle)
    if (phase_valid_) {
        anchor_ph_ = frac(anchor_ph_ + 2 * f_ * (now - anchor_t_));
        anchor1_ = frac(anchor1_ + f_ * (now - anchor_t_));
        anchor_t_ = now;
        if (!locked_ && now - lost_at_ > p_.phase_keep_s) {
            phase_valid_ = false;
            have_ref_ = false;
        }
    }
    // a jump first: the search must not mix times from before and after one
    if (locked_ && !held) track(now, r);
    if (held) {
        // the plugin hears nothing (calibration noise, a guard): the lock is
        // kept - the phase goes on - and a window short of groups afterwards
        // is excused
        grace_until_ = now + p_.lock_window_s;
        r.n = static_cast<int>(ev_.size());
        r.locked = locked_;
        return true;
    }
    r.n = static_cast<int>(ev_.size());
    const bool enough = r.n >= p_.lock_min_events && ev_.back() - ev_.front() >= p_.lock_min_span_s;
    if (enough) {
        std::vector<double> t(ev_.begin(), ev_.end());
        // the search over the grid's range
        const int nf = static_cast<int>(std::lround(2 * p_.lock_search_hz / p_.lock_df_hz)) + 1;
        const double f0 = p_.line_hz - p_.lock_search_hz;
        std::vector<double> z(static_cast<size_t>(nf));
        int best = 0;
        for (int i = 0; i < nf; i++) {
            z[static_cast<size_t>(i)] = zstat(t.data(), t.size(), 2 * (f0 + i * p_.lock_df_hz));
            if (z[static_cast<size_t>(i)] > z[static_cast<size_t>(best)]) best = i;
        }
        double fb = f0 + best * p_.lock_df_hz;
        if (best > 0 && best < nf - 1) {
            const double a = z[static_cast<size_t>(best - 1)], b = z[static_cast<size_t>(best)], c = z[static_cast<size_t>(best + 1)];
            const double den = a - 2 * b + c;
            if (den < 0) fb += std::clamp(0.5 * (a - c) / den, -1.0, 1.0) * p_.lock_df_hz;
        }
        r.f = fb;
        r.z = zstat(t.data(), t.size(), 2 * fb);
        r.p_corr = std::min(1.0, chi2_sf_even(r.z, p_.lock_harm) * nf);
        // replicated: each half of the window on its own, at that frequency
        const double mid = 0.5 * (t.front() + t.back());
        const size_t h = static_cast<size_t>(std::lower_bound(t.begin(), t.end(), mid) - t.begin());
        if (h >= 8 && t.size() - h >= 8) {
            r.p_a = chi2_sf_even(zstat(t.data(), h, 2 * fb), p_.lock_harm);
            r.p_b = chi2_sf_even(zstat(t.data() + h, t.size() - h, 2 * fb), p_.lock_harm);
        }
        r.pass = r.p_corr < p_.lock_p && r.p_a < p_.lock_half_p && r.p_b < p_.lock_half_p;
        // the best at the end of the range: the real peak lies outside it (an
        // engine near 120 sparks / s, not the grid)
        r.edge = best == 0 || best == nf - 1;
        // the grid drifts a few mHz a second; a leap is something else
        // (allowed more the longer since the last one accepted: after a hold
        // or a jump the grid has moved on - at most 0.06 Hz)
        const double ref = locked_ ? f_ : f_last_;
        const double since = locked_ ? now - f_t_ : now - f_last_t_;
        const double tol = std::min(0.06, p_.lock_df_max_hz * std::max(1.0, since / p_.lock_step_s));
        r.leap = std::isfinite(ref) && std::fabs(r.f - ref) > tol;
        if (r.pass && !r.edge && !r.leap) {
            f_last_ = r.f;
            f_last_t_ = now;
        } else {
            f_last_ = r.pass && !r.edge ? r.f : NAN;   // a passing leap starts a new run
            f_last_t_ = now;
            r.pass = false;
        }
    } else {
        f_last_ = NAN;
    }
    if (r.pass) {
        bad_ = 0;
        if (!locked_ && ++agree_ >= p_.lock_confirm) {
            locked_ = true;
            r.acquired = true;
            if (!phase_valid_) {
                // a new phase reference: where the sources sit in it starts afresh
                anchor_t_ = now;
                anchor_ph_ = anchor1_ = 0;
                have_ref_ = false;
                phase_valid_ = true;
                epoch_++;
            }
        }
        if (locked_) {
            f_ = r.f;
            f_t_ = now;
        }
    } else {
        agree_ = std::isfinite(f_last_) ? 1 : 0;
        const bool excused = !enough && now < grace_until_;   // refilling after a hold or a jump
        if (locked_ && !excused && ++bad_ >= p_.lock_lose) {
            locked_ = false;   // the phase and its reference are kept phase_keep_s
            lost_at_ = now;
            r.lost = true;
            agree_ = 0;
        }
    }
    r.locked = locked_;
    return true;
}

// Where the last step's groups fall in the half-cycle against the
// reference: a small shift is the tracked phase slipping (nudged back, a
// PLL); a big one is a jump - samples the plugin never got - set right at
// once, and the groups before it are dropped from the search (their times
// don't fit the ones after).
void MainsLock::track(double now, LockReport& r) {
    std::array<float, HB> h{};
    int n = 0;
    for (auto it = ev_.rbegin(); it != ev_.rend() && *it >= now - p_.lock_step_s; ++it) {
        h[static_cast<size_t>(std::min(HB - 1, static_cast<int>(fold(*it) * HB)))] += 1;
        n++;
    }
    if (n < 10) return;
    std::array<float, HB> sm{};
    for (int i = 0; i < HB; i++)
        sm[static_cast<size_t>(i)] = 0.25f * h[static_cast<size_t>((i + HB - 1) % HB)] + 0.5f * h[static_cast<size_t>(i)] +
                                     0.25f * h[static_cast<size_t>((i + 1) % HB)];
    float tot = 0;
    for (float v : sm) tot += v;
    for (float& v : sm) v /= tot;
    if (!have_ref_) {
        ref_ = sm;
        have_ref_ = true;
        return;
    }
    int bs = 0;
    double bc = -1, e1 = 0, e2 = 0;
    for (int i = 0; i < HB; i++) {
        e1 += double(sm[static_cast<size_t>(i)]) * sm[static_cast<size_t>(i)];
        e2 += double(ref_[static_cast<size_t>(i)]) * ref_[static_cast<size_t>(i)];
    }
    for (int s = -HB / 2; s < HB / 2; s++) {
        double c = 0;
        for (int i = 0; i < HB; i++) c += double(sm[static_cast<size_t>((i + s + HB) % HB)]) * ref_[static_cast<size_t>(i)];
        if (c > bc) {
            bc = c;
            bs = s;
        }
    }
    if (!(e1 > 0 && e2 > 0) || bc / std::sqrt(e1 * e2) < 0.5) return;
    if (std::abs(bs) >= p_.jump_bins) {
        shift(static_cast<double>(bs) / HB);
        r.jump = true;
        r.jump_ms = static_cast<double>(bs) / HB / (2 * f_) * 1e3;
        while (!ev_.empty() && ev_.front() < now - p_.lock_step_s) ev_.pop_front();
        grace_until_ = now + p_.lock_min_span_s + p_.lock_step_s;
    } else if (bs != 0) {
        shift(0.5 * static_cast<double>(bs) / HB);
    }
    for (int i = 0; i < HB; i++)
        ref_[static_cast<size_t>(i)] = 0.8f * ref_[static_cast<size_t>(i)] + 0.2f * sm[static_cast<size_t>((i + bs + HB) % HB)];
}

}  // namespace pl
