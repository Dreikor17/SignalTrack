// Added in the Dreikor17 fork of krakensdr_suite (not part of the KrakenRF
// original). MIT licence: see LICENSE in this folder.
//
// Stages 6-7 of the power-line noise detector: the recurring groups (stage
// 4) while the mains phase is known (stage 5) become SOURCES - each one where
// its groups gather in the half-cycle and about where they come from - and a
// source is numbered only once it has lasted (persistence) and looks like
// gap noise (structure): 2+ sparks a group, its groups within a narrow part
// of the half-cycle (a dead zone round the zero crossings), and a lone spark
// that wanders (a dimmer or a rectifier fires at one instant, to the us).
// Stage 9 (M5), per numbered source: MIXED - its groups' directions spread
// like two places, not one (lambda2 / lambda1 of the sum of their direction
// vectors' outer products), and if the two are both there at once, split in
// two; CYCLING - it went quiet and came back three times or more, the on and
// off times regular (a thermostat, a doorbell transformer, a timer); which
// HALVES of the cycle it fires in (both polarities or one); and, after a
// retune, a source with the signature of one heard at another frequency
// (a hint - by timing alone, a direction doesn't carry across frequencies).
// M6: SAME PLACE - a numbered source from the direction of an earlier-
// numbered one (the field recordings' pole: two group populations 2.4 ms
// apart in the half-cycle, one direction, mostly firing in the same
// half-cycles - two gaps on one piece of hardware).
#pragma once

#include "spark.hpp"

#include <array>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace pl {

// a recurring group as stages 6-7 see it
struct GroupInfo {
    double t = 0;          // its middle (s, the plugin's clock)
    double fold = 0;       // where in the half-cycle (0..1)
    double fold1 = 0;      // where in the whole cycle (0..1; which polarity is arbitrary)
    int n = 0;
    double span_s = 0;     // first to last spark
    float level_db = 0;    // its strongest spark
    int m = 0;
    bool has_v = false;
    std::array<cf, MAXM> v{};
    std::vector<float> spark_f1;   // its sparks: where in the whole cycle (0..1) ...
    std::vector<float> spark_db;   // ... and how strong (dB over the floor)
};

struct Source {
    int key = 0;           // internal, from creation
    int num = 0;           // shown: 1, 2 ... once confirmed (0 = tentative)
    int state = 0;         // TENTATIVE, CONFIRMED, QUIET
    double created = 0, confirmed_at = 0, last = 0, quiet_at = 0;
    double centre = 0;     // where its groups gather in the half-cycle
    double sd_fold = 0;    // their spread (of the half-cycle)
    bool anchored = true;  // false after a new phase reference, until its groups place it again
    std::vector<double> reanchor;   // folds of the groups that placed it again
    int m = 0;
    bool has_v = false;
    std::array<cf, MAXM> v{};    // about where they come from (follows slowly: driving)
    std::deque<GroupInfo> recent;            // the last 10 s of its groups
    std::deque<std::pair<int64_t, int>> secs;  // groups per whole second of the clock, the last 60 s
    // from recent, every tick
    double rate = 0;       // groups / s (the last 2 s)
    float n_med = 0;       // sparks a group (median)
    double span_ms = 0;    // its groups' span (median)
    double sd_us = 0;      // its groups' spread round the centre (the lock's own phase noise included)
    double jitter_us = 0;  // its timing from cycle to cycle: sd of t(k+2) - 2 t(k+1) + t(k) a cycle apart, / sqrt 6
    double occupancy = 0;  // the share of the half-cycle 90 % of its groups lie in
    float level = 0;       // median level of its groups' strongest sparks
    double duty = 0;       // share of the last 60 s (or its life) with groups
    double persist = 0;    // share of its seconds with groups (up to confirm_s)
    bool structure = false;
    bool tight = false;    // its groups' sparks are us apart (restrikes?)
    std::string why;       // why not (yet) confirmed
    // stage 9
    double halves = 0;     // |groups in one half - in the other| / all (0 = both polarities alike, 1 = one only)
    double mixed = 0;      // lambda2 / lambda1 of its groups' directions (the last 3 s)
    int mixed_ticks = 0;   // seconds in a row it looked mixed
    bool mixed_flag = false;
    std::vector<std::pair<double, double>> offs;   // its quiet stretches: (last group before, first group after)
    std::string cycling;   // "on ~12 s, off ~10 s" once regular, else ""
    std::string like;      // "#1 at 325.000 MHz": the signature of a source heard at another frequency
    int same_as = 0;       // M6: the earlier-numbered source at the same place (its direction), 0 = none
};

// a numbered source's signature, kept over a retune
struct Signature {
    int num = 0;
    double rf_hz = 0;
    float n_med = 0;
    double span_ms = 0;
    bool one_polarity = false;
};

class Sources {
public:
    enum { TENTATIVE = 0, CONFIRMED = 1, QUIET = 2 };
    void configure(const Params& p) {
        p_ = p;
        reset();
    }
    void set_params(const Params& p) { p_ = p; }
    void reset();
    // a new phase reference: every source must be placed in it again
    void unanchor();
    // a recurring group while the phase is known: the key of the source it joined (0 = none)
    // may_pool: a group no source takes may start a new one (only while locked:
    // a phase running on blind would put an old source in a new place)
    int add(const GroupInfo& g, bool may_pool);
    // the detector is held now (calibration, a guard): nobody goes quiet or is
    // dropped for it, and its seconds don't count against persistence
    void hold(double now);
    // the phase jumped (set right now): the groups placed since `since` were
    // placed wrongly - out of the pool, and no new source from them
    void jumped(double since);
    // once a second: features, numbering, quiet / back, new sources; lines for the event log
    void tick(double now, bool locked, std::vector<std::string>& events);
    const std::deque<Source>& list() const { return src_; }
    const Source* find(int key) const {
        for (auto& s : src_)
            if (s.key == key) return &s;
        return nullptr;
    }
    int confirmed() const;
    int tentative() const;
    // before a retune: the numbered sources' signatures at rf_hz (kept over reset())
    void remember(double rf_hz);
    // the frequency now (for the signatures of the sources numbered from now on)
    void set_rf(double rf_hz) { rf_ = rf_hz; }
    // the numbers of the sources split since the caller last cleared it (their
    // bearing so far mixed two places: the caller restarts it)
    std::vector<int> split_nums;

private:
    void features(Source& s, double now, bool locked);
    void create(double now);
    void stage9(Source& s, double now, std::vector<std::string>& events);
    bool split(size_t i, double now, std::vector<std::string>& events);
    void match(Source& s, std::vector<std::string>& events);
    void same_place(std::vector<std::string>& events);
    Params p_;
    std::deque<Source> src_;
    std::deque<GroupInfo> pool_;
    double hold_until_ = -1e9;
    std::deque<int64_t> held_secs_;   // whole seconds the detector was held in
    int next_key_ = 1, next_num_ = 1;   // next_num_ carries over a retune: a number names one source
    std::vector<Signature> lib_;
    double rf_ = 0;
};

}  // namespace pl
