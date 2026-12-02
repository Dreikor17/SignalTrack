// Added in the Dreikor17 fork of krakensdr_suite (not part of the KrakenRF
// original). MIT licence: see LICENSE in this folder.
//
// Stages 4-5 of the power-line noise detector: a group must come back one
// mains cycle later from the same direction (stage 4, the Radar Engineers
// patent's rule), and the groups that do must be locked to the mains -
// searched over the grid's range, tested for significance and replicated in
// both halves of the window, then tracked: its frequency, a continuous phase
// (where every group falls in the half-cycle) and jumps in it (samples the
// plugin never got make the phase jump).
#pragma once

#include "spark.hpp"

#include <array>
#include <cmath>
#include <deque>
#include <vector>

namespace pl {

// a group as stages 4-5 see it
struct GroupEv {
    double t = 0;   // its middle, seconds of the plugin's clock
    int n = 0, m = 0;
    bool has_v = false;
    std::array<cf, MAXM> v{};
};

// stage 4
class Recurrence {
public:
    void configure(const Params& p) {
        p_ = p;
        hist_.clear();
    }
    void reset() { hist_.clear(); }
    // how many of the last rec_cycles cycles (period T s) had a group within
    // rec_tol_s of t - k T from the same direction; g is kept as a
    // predecessor (single-spark groups too: a missed spark mustn't break the chain)
    int add(const GroupEv& g, double T);

private:
    Params p_;
    std::deque<GroupEv> hist_;
};

struct LockReport {
    double t = 0;                  // when it was evaluated (s)
    int n = 0;                     // recurring groups in the window
    double f = NAN;                // the search's best mains frequency
    double z = 0;                  // Z^2_m there
    double p_corr = 1;             // its p-value x the frequencies tried
    double p_a = 1, p_b = 1;       // each half of the window at that frequency
    bool pass = false, locked = false, acquired = false, lost = false, jump = false;
    bool edge = false;             // the best frequency was at the end of the range searched (not a pass)
    bool leap = false;             // it moved more than lock_df_max_hz from the last (not a pass)
    bool held = false;             // the detector was held: not evaluated, the lock kept
    double jump_ms = 0;            // the phase jump found (a drop), ms
};

// stage 5 (a lost lock keeps its phase reference phase_keep_s: found again
// within that, every source is where it was in the cycle)
class MainsLock {
public:
    void configure(const Params& p);
    void reset();
    void add(double t) { ev_.push_back(t); }
    // true when it evaluated (every lock_step_s); held = the detector hears
    // nothing now (calibration noise, a guard): the lock is kept through it
    bool step(double now, bool held, LockReport& r);
    bool locked() const { return locked_; }
    double f() const { return f_; }
    // where t lies in the half-cycle (0..1) / the whole cycle on the tracked
    // phase (phase_valid: locked, or lost less than phase_keep_s ago). The
    // whole cycle's polarity is arbitrary - and after a jump of an odd number
    // of half-cycles it is the other one
    double fold(double t) const;
    double fold1(double t) const;
    bool phase_valid() const { return phase_valid_; }
    // a new phase reference (the sources' places in it start afresh)
    int epoch() const { return epoch_; }
    // the group at t sits where the recurring groups gather (locked, with a reference)
    bool in_step(double t) const;

private:
    double zstat(const double* t, size_t n, double f2) const;
    void track(double now, LockReport& r);

    Params p_;
    std::deque<double> ev_;
    double next_ = 0;
    bool locked_ = false;
    int bad_ = 0;
    int agree_ = 0;                         // passes in a row whose frequencies agree (not locked yet)
    double f_last_ = NAN;                   // the last pass's frequency
    double grace_until_ = 0;                // a window short of groups is excused until then (after a hold / jump)
    double f_ = 60;
    double f_t_ = 0, f_last_t_ = 0;          // when f_ / f_last_ were accepted
    double anchor_t_ = 0, anchor_ph_ = 0;   // fold(t) = frac(anchor_ph_ + 2 f_ (t - anchor_t_))
    double anchor1_ = 0;                    // fold1(t) = frac(anchor1_ + f_ (t - anchor_t_))
    bool phase_valid_ = false;
    double lost_at_ = -1e9;
    int epoch_ = 0;
    void shift(double d);
    static constexpr int HB = 64;           // folded histogram bins over the half-cycle (0.13 ms at 60 Hz)
    std::array<float, HB> ref_{};
    bool have_ref_ = false;
};

}  // namespace pl
