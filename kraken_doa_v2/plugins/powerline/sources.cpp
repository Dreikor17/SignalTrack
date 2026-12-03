// Added in the Dreikor17 fork of krakensdr_suite (not part of the KrakenRF
// original). MIT licence: see LICENSE in this folder.
//
// Stages 6-7 of the power-line noise detector (sources.hpp).
#include "sources.hpp"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>

namespace pl {

namespace {

constexpr double kPi = 3.14159265358979323846;

double frac(double x) { return x - std::floor(x); }
// a - b on the circle of the half-cycle, in (-0.5, 0.5]
double cdiff(double a, double b) { return frac(a - b + 0.5) - 0.5; }

double cmean(const std::vector<double>& f) {
    double c = 0, s = 0;
    for (double v : f) {
        c += std::cos(2 * kPi * v);
        s += std::sin(2 * kPi * v);
    }
    return frac(std::atan2(s, c) / (2 * kPi));
}

float similarity(const cf* a, const cf* b, int m) {
    cf s = 0;
    for (int i = 0; i < m; i++) s += std::conj(a[i]) * b[i];
    return std::norm(s);
}

// b turned to a's phase (unit vectors have an arbitrary phase), added into acc
void add_aligned(std::array<cf, MAXM>& acc, const std::array<cf, MAXM>& ref, const std::array<cf, MAXM>& b, int m, float w) {
    cf c = 0;
    for (int i = 0; i < m; i++) c += std::conj(b[i]) * ref[i];
    const float a = std::abs(c);
    const cf rot = a > 0 ? c / a : cf(1, 0);
    for (int i = 0; i < m; i++) acc[static_cast<size_t>(i)] += w * b[static_cast<size_t>(i)] * rot;
}

void normalize(std::array<cf, MAXM>& v, int m) {
    float n = 0;
    for (int i = 0; i < m; i++) n += std::norm(v[static_cast<size_t>(i)]);
    n = std::sqrt(n);
    if (n > 0)
        for (int i = 0; i < m; i++) v[static_cast<size_t>(i)] /= n;
}

template <typename T>
T median(std::vector<T> v) {
    if (v.empty()) return T{};
    std::nth_element(v.begin(), v.begin() + static_cast<long>(v.size() / 2), v.end());
    return v[v.size() / 2];
}

std::string fmt(const char* f, ...) {
    char b[400];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    return b;
}

void count_second(Source& s, double t) {
    const int64_t sec = static_cast<int64_t>(std::floor(t));
    if (s.secs.empty() || s.secs.back().first < sec) {
        s.secs.push_back({sec, 1});
        return;
    }
    // an older group (a merge): in its place
    auto it = std::lower_bound(s.secs.begin(), s.secs.end(), sec,
                               [](const std::pair<int64_t, int>& e, int64_t v) { return e.first < v; });
    if (it != s.secs.end() && it->first == sec)
        it->second++;
    else
        s.secs.insert(it, {sec, 1});
}

}  // namespace

void Sources::reset() {
    src_.clear();
    pool_.clear();
    hold_until_ = -1e9;
    held_secs_.clear();
    next_key_ = 1;   // numbers and the signature library carry over (a retune)
}

void Sources::unanchor() {
    for (auto& s : src_) {
        s.anchored = false;
        s.reanchor.clear();
    }
    pool_.clear();
}

int Sources::confirmed() const {
    int n = 0;
    for (auto& s : src_) n += s.state == CONFIRMED;
    return n;
}

int Sources::tentative() const {
    int n = 0;
    for (auto& s : src_) n += s.state == TENTATIVE;
    return n;
}

void Sources::hold(double now) {
    hold_until_ = now + 2;
    const int64_t sec = static_cast<int64_t>(std::floor(now));
    if (held_secs_.empty() || held_secs_.back() < sec) held_secs_.push_back(sec);
    while (!held_secs_.empty() && held_secs_.front() < sec - 120) held_secs_.pop_front();
}

void Sources::jumped(double since) {
    while (!pool_.empty() && pool_.back().t >= since) pool_.pop_back();
    src_.erase(std::remove_if(src_.begin(), src_.end(), [&](const Source& s) { return s.state == TENTATIVE && s.created >= since; }),
               src_.end());
}

int Sources::add(const GroupInfo& g, bool may_pool) {
    int best = -1;
    double bscore = 1e9;
    for (size_t i = 0; i < src_.size(); i++) {
        const Source& s = src_[i];
        const bool dir = g.has_v && s.has_v && g.m == s.m;
        double score;
        if (s.anchored) {
            const double tol = std::clamp(3 * s.sd_fold, p_.src_tol, p_.src_tol_max);
            const double d = std::fabs(cdiff(g.fold, s.centre));
            if (d > tol) continue;
            if (dir && similarity(g.v.data(), s.v.data(), g.m) < p_.src_sim_min) continue;
            score = d / tol;
            if (dir) score += 1.0 - similarity(g.v.data(), s.v.data(), g.m);   // the closer direction first (a split pair)
        } else {
            // placed again by where it comes from alone (a new phase reference)
            if (!dir) continue;
            const float sim = similarity(g.v.data(), s.v.data(), g.m);
            if (sim < 0.8f) continue;
            score = 1.5 - sim;   // after any anchored match
        }
        if (s.state == TENTATIVE) score += 0.5;   // an established source first
        if (score < bscore) {
            bscore = score;
            best = static_cast<int>(i);
        }
    }
    if (best < 0) {
        if (may_pool) pool_.push_back(g);
        return 0;
    }
    Source& s = src_[static_cast<size_t>(best)];
    if (!s.anchored) {
        s.reanchor.push_back(g.fold);
        if (s.reanchor.size() >= 10) {
            s.centre = cmean(s.reanchor);
            s.anchored = true;
            s.reanchor.clear();
        }
    }
    s.recent.push_back(g);
    s.last = std::max(s.last, g.t);
    if (g.has_v) {
        if (!s.has_v || s.m != g.m) {
            s.v = g.v;
            s.m = g.m;
            s.has_v = true;
        } else {
            // follows slowly - a bearing changes while driving
            std::array<cf, MAXM> acc{};
            for (int i = 0; i < s.m; i++) acc[static_cast<size_t>(i)] = 0.9f * s.v[static_cast<size_t>(i)];
            add_aligned(acc, s.v, g.v, s.m, 0.1f);
            normalize(acc, s.m);
            s.v = acc;
        }
    }
    count_second(s, g.t);
    return s.key;
}

void Sources::features(Source& s, double now, bool locked) {
    while (!s.recent.empty() && s.recent.front().t < now - 10) s.recent.pop_front();
    while (!s.secs.empty() && s.secs.front().first < static_cast<int64_t>(std::floor(now)) - 60) s.secs.pop_front();
    std::vector<double> folds;
    std::vector<float> ns, spans, lv, gaps;
    int n2 = 0;
    for (const GroupInfo& g : s.recent) {
        if (g.t >= now - 2) n2++;
        if (g.t < now - 5) continue;
        folds.push_back(g.fold);
        ns.push_back(static_cast<float>(g.n));
        spans.push_back(static_cast<float>(g.span_s * 1e3));
        lv.push_back(g.level_db);
        if (g.n >= 2) gaps.push_back(static_cast<float>(g.span_s / (g.n - 1) * 1e6));
    }
    s.rate = n2 / 2.0;
    if (folds.size() >= 5) {
        // its place follows its groups slowly, and only while locked: a phase
        // that ran on blind (lost lock) misplaces them until it is set right
        if (s.anchored && locked) s.centre = frac(s.centre + 0.3 * cdiff(cmean(folds), s.centre));
        std::vector<double> d;
        double ss = 0;
        for (double f : folds) {
            const double x = cdiff(f, s.centre);
            d.push_back(std::fabs(x));
            ss += x * x;
        }
        s.sd_fold = std::sqrt(ss / static_cast<double>(folds.size()));
        std::sort(d.begin(), d.end());
        s.occupancy = 2 * d[std::min(d.size() - 1, static_cast<size_t>(0.9 * static_cast<double>(d.size())))];
        s.n_med = median(ns);
        s.span_ms = median(spans);
        s.level = median(lv);
        s.tight = s.n_med >= 2 && !gaps.empty() && median(gaps) < p_.src_tight_us;
    }
    s.sd_us = s.sd_fold / (2 * p_.line_hz) * 1e6;
    // timing from cycle to cycle, free of the lock's phase noise and of a
    // drift: the second difference of times one mains cycle apart
    {
        const double T = 1.0 / p_.line_hz, tol = 0.5e-3;
        std::vector<double> t;
        for (const GroupInfo& g : s.recent)
            if (g.t >= now - 5) t.push_back(g.t);
        std::vector<double> d2;
        size_t j = 0, k = 0;
        for (size_t i = 0; i < t.size(); i++) {
            while (j < t.size() && t[j] < t[i] + T - tol) j++;
            while (k < t.size() && t[k] < t[i] + 2 * T - tol) k++;
            if (j < t.size() && k < t.size() && std::fabs(t[j] - t[i] - T) <= tol && std::fabs(t[k] - t[i] - 2 * T) <= tol)
                d2.push_back(t[k] - 2 * t[j] + t[i]);
        }
        if (d2.size() >= 10) {
            // robust: the median absolute deviation
            const double med = median(d2);
            std::vector<double> ad;
            for (double v : d2) ad.push_back(std::fabs(v - med));
            s.jitter_us = 1.4826 * median(ad) / std::sqrt(6.0) * 1e6;
        }
    }
    // persistence and duty over whole seconds of its life
    const int64_t cur = static_cast<int64_t>(std::floor(now));
    const int64_t born = static_cast<int64_t>(std::ceil(s.created));
    auto count_in = [&](int64_t sec) {
        for (auto& e : s.secs)
            if (e.first == sec) return e.second;
        return 0;
    };
    auto held = [&](int64_t sec) { return std::find(held_secs_.begin(), held_secs_.end(), sec) != held_secs_.end(); };
    // seconds the detector was held in count neither way
    const int kp = static_cast<int>(std::min<int64_t>(static_cast<int64_t>(p_.confirm_s), cur - born));
    int good = 0, live = 0;
    for (int k = 1; k <= kp; k++) {
        if (held(cur - k)) continue;
        live++;
        good += count_in(cur - k) >= 3;
    }
    s.persist = live > 0 ? static_cast<double>(good) / live : 0;
    const int kd = static_cast<int>(std::min<int64_t>(60, cur - born));
    int on = 0;
    live = 0;
    for (int k = 1; k <= kd; k++) {
        if (held(cur - k)) continue;
        live++;
        on += count_in(cur - k) >= 1;
    }
    s.duty = live > 0 ? static_cast<double>(on) / live : 0;
    // stage 6: gap noise's structure
    const bool sparks_ok = s.n_med >= 2 || p_.single;
    const bool narrow_ok = s.occupancy <= p_.src_occupancy_max;
    // clockwork: timing to a few us cycle after cycle AND lone sparks or
    // sparks us apart - a dimmer, a rectifier, an engine held at 1800 rpm;
    // gap groups wander by ~100 us (the scenes; my inference for real ones)
    const bool clockwork = s.jitter_us < p_.src_single_jitter_us && (s.n_med < 2 || s.tight);
    const bool wanders_ok = !clockwork;
    s.structure = sparks_ok && narrow_ok && wanders_ok;
    s.why.clear();
    if (!sparks_ok) s.why += "1 spark a group; ";
    if (!narrow_ok) s.why += fmt("spread over %.0f %% of the half-cycle; ", 100 * s.occupancy);
    if (!wanders_ok)
        s.why += fmt("clockwork (jitter %.0f us, %s: a dimmer / rectifier / engine?); ", s.jitter_us,
                     s.n_med < 2 ? "lone sparks" : "sparks us apart");
    if (now - s.created < p_.confirm_s) s.why += "young; ";
    if (s.persist < p_.src_persist) s.why += fmt("there %.0f %% of its seconds; ", 100 * s.persist);
    if (s.rate < p_.src_min_rate) s.why += fmt("%.0f groups / s; ", s.rate);
}

// new sources from the groups no source took: chained close together in
// the half-cycle, then split by where they come from
void Sources::create(double now) {
    while (!pool_.empty() && pool_.front().t < now - p_.pool_s) pool_.pop_front();
    if (static_cast<int>(pool_.size()) < p_.src_min_pts) return;
    std::vector<size_t> idx(pool_.size());
    for (size_t i = 0; i < idx.size(); i++) idx[i] = i;
    std::sort(idx.begin(), idx.end(), [&](size_t a, size_t b) { return pool_[a].fold < pool_[b].fold; });
    // chains: a gap wider than eps ends one; the circle closes at 1 -> 0
    std::vector<std::vector<size_t>> chains(1);
    for (size_t k = 0; k < idx.size(); k++) {
        if (k > 0 && pool_[idx[k]].fold - pool_[idx[k - 1]].fold > p_.src_eps) chains.emplace_back();
        chains.back().push_back(idx[k]);
    }
    if (chains.size() > 1 && pool_[idx.front()].fold + 1 - pool_[idx.back()].fold <= p_.src_eps) {
        chains.front().insert(chains.front().end(), chains.back().begin(), chains.back().end());
        chains.pop_back();
    }
    std::vector<bool> used(pool_.size(), false);
    for (auto& ch : chains) {
        if (static_cast<int>(ch.size()) < p_.src_min_pts) continue;
        // by direction: each joins the first part whose direction it shares
        struct Part {
            std::array<cf, MAXM> v{};
            int m = 0;
            bool has_v = false;
            std::vector<size_t> g;
        };
        std::vector<Part> parts;
        std::vector<size_t> nodir;
        for (size_t i : ch) {
            const GroupInfo& g = pool_[i];
            if (!g.has_v) {
                nodir.push_back(i);
                continue;
            }
            Part* hit = nullptr;
            for (auto& pt : parts)
                if (pt.m == g.m && similarity(pt.v.data(), g.v.data(), g.m) >= p_.src_sim_min) {
                    hit = &pt;
                    break;
                }
            if (!hit) {
                parts.emplace_back();
                hit = &parts.back();
                hit->v = g.v;
                hit->m = g.m;
                hit->has_v = true;
            } else {
                std::array<cf, MAXM> acc = hit->v;
                add_aligned(acc, hit->v, g.v, g.m, 1.0f / static_cast<float>(hit->g.size() + 1));
                normalize(acc, g.m);
                hit->v = acc;
            }
            hit->g.push_back(i);
        }
        if (parts.empty()) parts.emplace_back();
        auto biggest = std::max_element(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return a.g.size() < b.g.size(); });
        biggest->g.insert(biggest->g.end(), nodir.begin(), nodir.end());
        for (auto& pt : parts) {
            if (static_cast<int>(pt.g.size()) < p_.src_min_pts) continue;
            Source s;
            s.key = next_key_++;
            s.state = TENTATIVE;
            s.created = now;
            s.m = pt.m;
            s.has_v = pt.has_v;
            s.v = pt.v;
            std::sort(pt.g.begin(), pt.g.end(), [&](size_t a, size_t b) { return pool_[a].t < pool_[b].t; });
            std::vector<double> folds;
            for (size_t i : pt.g) {
                s.recent.push_back(pool_[i]);
                folds.push_back(pool_[i].fold);
                s.last = std::max(s.last, pool_[i].t);
                count_second(s, pool_[i].t);
                used[i] = true;
            }
            s.created = s.recent.front().t;
            s.centre = cmean(folds);
            src_.push_back(std::move(s));
        }
    }
    std::deque<GroupInfo> rest;
    for (size_t i = 0; i < pool_.size(); i++)
        if (!used[i]) rest.push_back(pool_[i]);
    pool_.swap(rest);
}

void Sources::tick(double now, bool locked, std::vector<std::string>& events) {
    for (auto& s : src_) features(s, now, locked);
    const bool frozen = now < hold_until_;   // held: nobody goes quiet or is dropped for it
    for (auto it = src_.begin(); it != src_.end();) {
        Source& s = *it;
        bool drop = false;
        switch (s.state) {
            case TENTATIVE:
                if (locked && now - s.created >= p_.confirm_s && s.persist >= p_.src_persist && s.rate >= p_.src_min_rate &&
                    s.structure) {
                    s.state = CONFIRMED;
                    s.num = next_num_++;
                    s.confirmed_at = now;
                    events.push_back(fmt("Source %d confirmed: %.0f groups / s, %.0f sparks a group, %.2f ms wide, jitter %.0f us%s",
                                         s.num, s.rate, s.n_med, s.span_ms, s.jitter_us,
                                         s.tight ? " - its sparks are us apart (restrikes? not like gap noise)" : ""));
                    match(s, events);
                } else if (!frozen && (now - s.last > 3 || now - s.created > 3 * p_.confirm_s + (now - s.last))) {
                    drop = true;   // never lasted / never looked like gap noise
                }
                break;
            case CONFIRMED:
                if (!frozen && now - s.last > p_.src_quiet_s) {
                    s.state = QUIET;
                    s.quiet_at = now;
                    s.offs.push_back({s.last, -1});   // its end: set when it is back
                    events.push_back(fmt("Source %d quiet", s.num));
                }
                break;
            case QUIET:
                if (now - s.last < 1 && s.rate >= p_.src_min_rate) {
                    s.state = CONFIRMED;
                    events.push_back(fmt("Source %d back (after %.0f s)", s.num, now - s.quiet_at));
                    if (!s.offs.empty() && s.offs.back().second < 0) {
                        double first = s.last;
                        for (auto& g : s.recent)
                            if (g.t > s.offs.back().first + 1) {
                                first = g.t;
                                break;
                            }
                        s.offs.back().second = first;
                        if (s.offs.size() > 20) s.offs.erase(s.offs.begin());
                    }
                } else if (now - s.last > p_.src_keep_s) {
                    drop = true;
                }
                break;
        }
        it = drop ? src_.erase(it) : it + 1;
    }
    // a tentative source where another already is: the same one
    for (size_t i = 0; i < src_.size(); i++) {
        if (src_[i].state != TENTATIVE || !src_[i].anchored) continue;
        for (size_t j = 0; j < src_.size(); j++) {
            if (j == i || !src_[j].anchored || (src_[j].state == TENTATIVE && j > i)) continue;
            const Source& a = src_[j];
            Source& b = src_[i];
            if (std::fabs(cdiff(a.centre, b.centre)) > p_.src_tol) continue;
            if (a.has_v && b.has_v && a.m == b.m && similarity(a.v.data(), b.v.data(), a.m) < 0.8f) continue;
            for (auto& g : b.recent) {
                src_[j].recent.push_back(g);
                count_second(src_[j], g.t);
            }
            std::sort(src_[j].recent.begin(), src_[j].recent.end(), [](const GroupInfo& x, const GroupInfo& y) { return x.t < y.t; });
            src_[j].last = std::max(src_[j].last, b.last);
            b.state = -1;   // merged
            break;
        }
    }
    src_.erase(std::remove_if(src_.begin(), src_.end(), [](const Source& s) { return s.state < 0; }), src_.end());
    // stage 9 on the numbered ones (a split adds a source: by index)
    const size_t n0 = src_.size();
    for (size_t i = 0; i < n0; i++) {
        if (src_[i].num <= 0) continue;
        stage9(src_[i], now, events);
        if (src_[i].mixed_flag && src_[i].state == CONFIRMED) split(i, now, events);
    }
    same_place(events);
    if (locked) create(now);
}

// --- stage 9 -------------------------------------------------------------------

namespace {

// the largest eigenvalue and its unit eigenvector of a Hermitian m x m
double top_eig(const std::vector<std::complex<double>>& C, int m, std::vector<std::complex<double>>& u) {
    int jmax = 0;
    for (int i = 0; i < m; i++)
        if (C[static_cast<size_t>(i * m + i)].real() > C[static_cast<size_t>(jmax * m + jmax)].real()) jmax = i;
    u.assign(static_cast<size_t>(m), 0);
    double nn = 0;
    for (int i = 0; i < m; i++) {
        u[static_cast<size_t>(i)] = C[static_cast<size_t>(i * m + jmax)];
        nn += std::norm(u[static_cast<size_t>(i)]);
    }
    if (!(nn > 0)) return 0;
    double lam = 0;
    for (int it = 0; it < 60; it++) {
        nn = std::sqrt(nn);
        for (auto& x : u) x /= nn;
        std::vector<std::complex<double>> w(static_cast<size_t>(m), 0);
        for (int i = 0; i < m; i++)
            for (int j = 0; j < m; j++) w[static_cast<size_t>(i)] += C[static_cast<size_t>(i * m + j)] * u[static_cast<size_t>(j)];
        nn = 0;
        for (auto& x : w) nn += std::norm(x);
        lam = std::sqrt(nn);
        u = w;
        if (!(nn > 0)) return 0;
    }
    nn = std::sqrt(nn);
    for (auto& x : u) x /= nn;
    return lam;
}

// the two largest eigenvalues (deflation)
void two_eig(std::vector<std::complex<double>> C, int m, double& l1, double& l2, std::vector<std::complex<double>>& u1,
             std::vector<std::complex<double>>& u2) {
    l1 = top_eig(C, m, u1);
    for (int i = 0; i < m; i++)
        for (int j = 0; j < m; j++) C[static_cast<size_t>(i * m + j)] -= l1 * u1[static_cast<size_t>(i)] * std::conj(u1[static_cast<size_t>(j)]);
    l2 = top_eig(C, m, u2);
}

void outer_add(std::vector<std::complex<double>>& C, const std::array<cf, MAXM>& v, int m) {
    for (int i = 0; i < m; i++)
        for (int j = 0; j < m; j++)
            C[static_cast<size_t>(i * m + j)] += std::complex<double>(v[static_cast<size_t>(i)]) * std::conj(std::complex<double>(v[static_cast<size_t>(j)]));
}

double sim_d(const std::array<cf, MAXM>& v, const std::vector<std::complex<double>>& u, int m) {
    std::complex<double> s = 0;
    for (int i = 0; i < m; i++) s += std::conj(std::complex<double>(v[static_cast<size_t>(i)])) * u[static_cast<size_t>(i)];
    return std::norm(s);
}

double cv(const std::vector<double>& x) {
    if (x.size() < 2) return 1e9;
    double m = 0, v = 0;
    for (double a : x) m += a;
    m /= static_cast<double>(x.size());
    for (double a : x) v += (a - m) * (a - m);
    v /= static_cast<double>(x.size() - 1);
    return m > 0 ? std::sqrt(v) / m : 1e9;
}

}  // namespace

void Sources::stage9(Source& s, double now, std::vector<std::string>& events) {
    // which halves of the cycle: the groups' places in the whole cycle fall
    // near c or c + 1/2 (c from their doubled angles)
    {
        std::vector<double> f2;
        for (auto& g : s.recent)
            if (g.t >= now - 5) f2.push_back(frac(2 * g.fold1));
        if (f2.size() >= 20) {
            const double c = cmean(f2) / 2;
            int a = 0, b = 0;
            for (auto& g : s.recent)
                if (g.t >= now - 5) (frac(g.fold1 - c + 0.25) < 0.5 ? a : b)++;
            s.halves = static_cast<double>(std::abs(a - b)) / std::max(1, a + b);
        }
    }
    // mixed: how its groups' directions spread over the last 3 s
    {
        const int m = s.m;
        std::vector<std::complex<double>> C(static_cast<size_t>(m * m), 0);
        int n = 0;
        for (auto& g : s.recent)
            if (g.t >= now - 3 && g.has_v && g.m == m) {
                outer_add(C, g.v, m);
                n++;
            }
        if (s.has_v && m >= 2 && n >= 30) {
            double l1, l2;
            std::vector<std::complex<double>> u1, u2;
            two_eig(C, m, l1, l2, u1, u2);
            s.mixed = l1 > 0 ? l2 / l1 : 0;
            s.mixed_ticks = s.mixed >= p_.mixed_min ? s.mixed_ticks + 1 : 0;
            const bool was = s.mixed_flag;
            s.mixed_flag = s.mixed_ticks >= 3;
            if (s.mixed_flag && !was)
                events.push_back(fmt("Source %d looks mixed: its sparks come from more than one direction (two places, a "
                                     "reflection, or its bearing moved) - its bearing is not one place's", s.num));
        }
    }
    // cycling: three or more quiet stretches, the on and off times regular
    {
        std::vector<double> on, off;
        for (size_t k = 0; k < s.offs.size(); k++) {
            if (s.offs[k].second < 0) continue;
            off.push_back(s.offs[k].second - s.offs[k].first);
            if (k + 1 < s.offs.size()) on.push_back(s.offs[k + 1].first - s.offs[k].second);
        }
        const bool regular = off.size() >= 3 && on.size() >= 2 && cv(off) < p_.cycle_cv_max && cv(on) < p_.cycle_cv_max;
        if (regular) {
            double a = 0, b = 0;
            for (double x : on) a += x;
            for (double x : off) b += x;
            const std::string c = fmt("on ~%.0f s, off ~%.0f s", a / static_cast<double>(on.size()), b / static_cast<double>(off.size()));
            if (s.cycling.empty())
                events.push_back(fmt("Source %d cycles on and off (%s): a thermostat, a doorbell transformer or a timer is more "
                                     "likely than line hardware", s.num, c.c_str()));
            s.cycling = c;
        }
    }
}

// a mixed source's groups in two by direction (spherical 2-means from the two
// main eigenvectors): split only if both parts are big, far enough apart and
// there AT ONCE - a single source whose bearing swung (driving) shows one
// direction and then the other
bool Sources::split(size_t i, double now, std::vector<std::string>& events) {
    Source& s = src_[i];
    const int m = s.m;
    std::vector<size_t> idx;
    std::vector<std::complex<double>> C(static_cast<size_t>(m * m), 0);
    for (size_t k = 0; k < s.recent.size(); k++)
        if (s.recent[k].t >= now - 5 && s.recent[k].has_v && s.recent[k].m == m) {
            idx.push_back(k);
            outer_add(C, s.recent[k].v, m);
        }
    if (idx.size() < 60) return false;
    double l1, l2;
    std::vector<std::complex<double>> c0, c1;
    two_eig(C, m, l1, l2, c0, c1);
    // start from the mean direction plus / minus the spread: for two
    // directions of about equal weight u1 ~ a + b and u2 ~ a - b
    {
        const double w1 = std::sqrt(std::max(l1, 0.0)), w2 = std::sqrt(std::max(l2, 0.0));
        std::vector<std::complex<double>> a0(static_cast<size_t>(m)), a1(static_cast<size_t>(m));
        double n0 = 0, n1 = 0;
        for (int k = 0; k < m; k++) {
            a0[static_cast<size_t>(k)] = w1 * c0[static_cast<size_t>(k)] + w2 * c1[static_cast<size_t>(k)];
            a1[static_cast<size_t>(k)] = w1 * c0[static_cast<size_t>(k)] - w2 * c1[static_cast<size_t>(k)];
            n0 += std::norm(a0[static_cast<size_t>(k)]);
            n1 += std::norm(a1[static_cast<size_t>(k)]);
        }
        if (n0 > 0 && n1 > 0) {
            for (int k = 0; k < m; k++) {
                a0[static_cast<size_t>(k)] /= std::sqrt(n0);
                a1[static_cast<size_t>(k)] /= std::sqrt(n1);
            }
            c0 = a0;
            c1 = a1;
        }
    }
    std::vector<int> part(idx.size(), 0);
    for (int it = 0; it < 8; it++) {
        std::vector<std::complex<double>> A(static_cast<size_t>(m * m), 0), B(static_cast<size_t>(m * m), 0);
        for (size_t k = 0; k < idx.size(); k++) {
            const auto& v = s.recent[idx[k]].v;
            part[k] = sim_d(v, c1, m) > sim_d(v, c0, m) ? 1 : 0;
            outer_add(part[k] ? B : A, v, m);
        }
        top_eig(A, m, c0);
        top_eig(B, m, c1);
    }
    const size_t nb = static_cast<size_t>(std::count(part.begin(), part.end(), 1));
    const size_t na = idx.size() - nb;
    if (std::min(na, nb) < p_.split_min_share * static_cast<double>(idx.size())) return false;
    std::complex<double> dot = 0;
    for (int k = 0; k < m; k++) dot += std::conj(c0[static_cast<size_t>(k)]) * c1[static_cast<size_t>(k)];
    if (std::norm(dot) >= p_.split_sep_max) return false;
    // at once: of the half-second bins with groups, the share with both parts
    std::vector<int> ba(10, 0), bb(10, 0);
    for (size_t k = 0; k < idx.size(); k++) {
        const int bin = std::clamp(static_cast<int>((now - s.recent[idx[k]].t) / 0.5), 0, 9);
        (part[k] ? bb : ba)[static_cast<size_t>(bin)]++;
    }
    int any = 0, both = 0;
    for (int b = 0; b < 10; b++) {
        any += ba[static_cast<size_t>(b)] || bb[static_cast<size_t>(b)];
        both += ba[static_cast<size_t>(b)] && bb[static_cast<size_t>(b)];
    }
    if (any == 0 || static_cast<double>(both) / any < p_.split_together) return false;
    // the new source: the part further from the source's own direction
    Source t = s;
    t.key = next_key_++;
    t.num = next_num_++;
    t.recent.clear();
    t.secs.clear();
    t.offs.clear();
    t.cycling.clear();
    t.like.clear();
    Source keep = s;
    keep.recent.clear();
    keep.secs.clear();
    std::deque<GroupInfo> all = s.recent;
    std::vector<bool> to_t(all.size(), false);
    const int newpart = sim_d(s.v, c1, m) > sim_d(s.v, c0, m) ? 0 : 1;
    for (size_t k = 0; k < idx.size(); k++) to_t[idx[k]] = part[k] == newpart;
    for (size_t k = 0; k < all.size(); k++) {
        Source& dst = to_t[k] ? t : keep;
        dst.recent.push_back(all[k]);
        count_second(dst, all[k].t);
    }
    auto setv = [&](Source& x, const std::vector<std::complex<double>>& c) {
        for (int k = 0; k < m; k++)
            x.v[static_cast<size_t>(k)] = cf(static_cast<float>(c[static_cast<size_t>(k)].real()), static_cast<float>(c[static_cast<size_t>(k)].imag()));
        x.mixed = 0;
        x.mixed_ticks = 0;
        x.mixed_flag = false;
    };
    setv(t, newpart ? c1 : c0);
    setv(keep, newpart ? c0 : c1);
    t.confirmed_at = now;
    src_[i] = keep;
    src_.push_back(t);
    split_nums.push_back(keep.num);
    events.push_back(fmt("Source %d split: its sparks came from two directions at once - the other one is now Source %d "
                         "(another place, or a reflection of it)", s.num, t.num));
    return true;
}

// M6: a numbered source from the direction of an earlier-numbered one
// (both active) is at the same place - its timing apart, so two gaps (or one
// firing twice), but one pole to find. A direction is only what the antennas
// see: two poles in a line from the array look alike too
void Sources::same_place(std::vector<std::string>& events) {
    for (auto& s : src_) {
        if (s.num <= 0 || s.state != CONFIRMED || !s.has_v) continue;
        const Source* o = nullptr;
        for (auto& t : src_) {
            if (&t == &s || t.num <= 0 || t.num >= s.num || t.state != CONFIRMED || !t.has_v || t.m != s.m) continue;
            if (similarity(s.v.data(), t.v.data(), s.m) < p_.src_same_sim) continue;
            if (!o || t.num < o->num) o = &t;
        }
        if (!o) continue;   // kept while either is quiet: still the same place
        if (o->num != s.same_as) {
            const double ms = 500.0 / p_.line_hz;
            const double d = s.anchored && o->anchored ? std::fabs(cdiff(s.centre, o->centre)) * ms : -1;
            events.push_back(fmt("Source %d is at the same place as Source %d (the same direction)%s: two gaps on one piece of "
                                 "hardware, or one gap firing twice (two phase conductors' sparks sit %.2f ms apart)",
                                 s.num, o->num, d >= 0 ? fmt(", %.2f ms apart in the half-cycle", d).c_str() : "", ms / 3));
        }
        s.same_as = o->num;
    }
}

void Sources::remember(double rf_hz) {
    if (!(rf_hz > 0)) return;
    for (auto& s : src_)
        if (s.num > 0) lib_.push_back({s.num, rf_hz, s.n_med, s.span_ms, s.halves > 0.8});
    while (lib_.size() > 50) lib_.erase(lib_.begin());
}

// a newly numbered source against the signatures heard at other frequencies:
// sparks a group (+-1), span (x 0.6 .. 1.67), one polarity or both - a hint
// only when exactly one fits
void Sources::match(Source& s, std::vector<std::string>& events) {
    if (!(rf_ > 0)) return;
    const Signature* hit = nullptr;
    int n = 0;
    for (auto& L : lib_) {
        if (std::fabs(L.rf_hz - rf_) < 1e5) continue;
        if (std::fabs(L.n_med - s.n_med) > 1) continue;
        const double r = L.span_ms > 0 ? s.span_ms / L.span_ms : 0;
        if (r < 0.6 || r > 1.67) continue;
        if (L.one_polarity != (s.halves > 0.8)) continue;
        hit = &L;
        n++;
    }
    if (n == 1) {
        s.like = fmt("#%d at %.3f MHz", hit->num, hit->rf_hz / 1e6);
        events.push_back(fmt("Source %d has the signature of Source %d heard at %.3f MHz (%.0f sparks a group, %.2f ms) - "
                             "perhaps the same hardware: compare their bearings", s.num, hit->num, hit->rf_hz / 1e6, s.n_med, s.span_ms));
    }
}

}  // namespace pl
