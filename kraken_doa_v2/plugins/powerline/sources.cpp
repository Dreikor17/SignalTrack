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
    next_key_ = next_num_ = 1;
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
                } else if (!frozen && (now - s.last > 3 || now - s.created > 3 * p_.confirm_s + (now - s.last))) {
                    drop = true;   // never lasted / never looked like gap noise
                }
                break;
            case CONFIRMED:
                if (!frozen && now - s.last > p_.src_quiet_s) {
                    s.state = QUIET;
                    s.quiet_at = now;
                    events.push_back(fmt("Source %d quiet", s.num));
                }
                break;
            case QUIET:
                if (now - s.last < 1 && s.rate >= p_.src_min_rate) {
                    s.state = CONFIRMED;
                    events.push_back(fmt("Source %d back (after %.0f s)", s.num, now - s.quiet_at));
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
    if (locked) create(now);
}

}  // namespace pl
