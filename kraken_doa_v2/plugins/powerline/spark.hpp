// Added in the Dreikor17 fork of krakensdr_suite (not part of the KrakenRF
// original). MIT licence: see LICENSE in this folder.
//
// Stages 0-3 of the power-line noise detector: the floor of every antenna,
// the calibration hold, spark candidates, the checks a spark must pass, and
// sparks gathered into groups. Everything counts in the plugin's own sample
// clock (samples received since the last reset).
#pragma once

#include <array>
#include <complex>
#include <cstdint>
#include <deque>
#include <vector>

namespace pl {

using cf = std::complex<float>;
constexpr int MAXM = 8;
constexpr size_t CHUNK = size_t(1) << 15;   // 13.65 ms at 2.4 MHz: one floor per chunk
constexpr int MEAN_N = 64;                  // the floor = the median of 64-sample means (as the radar plugin)
constexpr int RING = 256;                   // recent samples of every antenna (the broadband check)

struct Params {
    float sens_db = 13;          // a candidate: one antenna at least this far over its floor (ITU-R SM.1753's 13 dB)
    float low_db = 10;           // ... and `need` antennas at least this far
    bool use_sum = false;        // instead: the sum of every antenna's power over its floor >= sum_thr
    float sum_thr = 30.6f;
    int merge_gap = 4;           // candidate samples this close (samples) are one event
    int max_width = 6;           // the event's samples within 10 dB of its peak, first to last
    int max_extent = 24;         // the event's candidates, first to last (10 us)
    float rank1_min = 0.8f;      // the top eigenvalue's share of the event's own covariance (one source)
    float balance_max_db = 10;   // the strongest antenna over the median one, at the peak
    float flat_min_db = 20;      // the broadband check only for events at least this strong ...
    float flat_min = 0.6f;       // ... their 16-point spectrum's excess flatness (central bins; true sparks
                                 // in the M1 scenes: 1st percentile 0.77)
    float clip_level = 0.96f;    // |I| or |Q| at least this (full scale 1.0) = clipped (as the radar plugin)
    float cal_rise_db = 6;       // the floor this far over its baseline on most antennas = calibration noise ...
    float cal_bins = 0.75f;      // ... if it rose >= 3 dB in this share of the central spectrum bins too (the
                                 // noise source fills the band; a carrier keying up - TDMA nearby - doesn't)
    double cal_guard_s = 1.0;    // held this long after it ends
    double reset_guard_s = 5.0;  // held after a reset (a retune: heimdall recalibrates)
    float burst_frac = 0.03f;    // a chunk with more candidate samples than this: a broadband burst, dropped
    double group_gap_s = 2.2e-3; // sparks this close are one group (US 5,657,244)
    double group_max_s = 2.5e-3; // a group spans at most this
    float group_sim_min = 0.7f;  // a spark joins a group only from the same direction: |u^H v|^2 of its and
                                 // the group's principal vectors (geometry-free; every antenna only)
    int group_open_max = 4;      // groups being gathered at once (sources whose groups overlap in time)
    // --- stages 4-5 (lock.hpp) ---
    double line_hz = 60;         // the mains (option: 60 / 50)
    bool single = false;         // single-spark groups may be confirmed too (option; more found, more false)
    double rec_tol_s = 0.4e-3;   // stage 4: a predecessor one cycle back within this ...
    int rec_cycles = 8;          // ... in at least rec_hits_min of the last rec_cycles cycles
    int rec_hits_min = 5;
    double lock_window_s = 3;    // stage 5: the recurring groups of the last this long ...
    double lock_min_span_s = 1;  // ... spanning at least this, at least lock_min_events of them
    int lock_min_events = 20;
    double lock_step_s = 0.5;    // evaluated this often
    double lock_search_hz = 0.1; // line_hz +- this (the grid's range) ...
    double lock_df_hz = 0.0025;  // ... in steps of this (81 frequencies tried: the trials correction)
    int lock_harm = 4;           // Z^2_m with m harmonics of twice the mains
    double lock_p = 1e-6;        // locked: p x frequencies tried below this ...
    double lock_half_p = 1e-3;   // ... and each half of the window on its own below this
    int lock_lose = 2;           // lost after this many failed evaluations in a row
    int lock_confirm = 3;        // locked after this many passes in a row whose frequencies agree ...
    double lock_df_max_hz = 0.015; // ... within this of the one before; locked, a pass that moves further fails
                                 // (the grid drifts a few mHz a second; an engine near 120 sparks / s leaps)
    int jump_bins = 6;           // a shift of the folded groups this big (of 64 per half-cycle, 0.78 ms): a jump
    float instep_frac = 0.2f;    // in step: its fold bin holds at least this share of the reference's peak
    double phase_keep_s = 10;    // a lost lock keeps its phase this long (found again: the same reference)
    // --- stages 6-7 (sources.hpp) ---
    double confirm_s = 10;       // a source gets a number after this long (option)
    double src_tol = 0.04;       // a group joins a source within this of the half-cycle (0.33 ms at 60 Hz) ...
    double src_tol_max = 0.08;   // ... or 3 sd of its groups, at most this
    float src_sim_min = 0.5f;    // ... and from about its direction (|v^H v|^2 >= this, ~35 deg at 0.41 wavelength)
    double src_eps = 0.025;      // new sources: groups chained this close in the half-cycle (0.21 ms) ...
    int src_min_pts = 30;        // ... at least this many in the pool ...
    double pool_s = 3;           // ... of the last this long (groups no source took)
    double src_min_rate = 10;    // groups / s a source needs (to be confirmed, to be back)
    double src_persist = 0.8;    // share of its seconds with groups (to be confirmed)
    double src_occupancy_max = 0.3;   // stage 6: 90 % of its groups within this share of the half-cycle
    double src_single_jitter_us = 25; // stage 6, single-spark sources: a dimmer / rectifier fires within us
                                      // (jitter: the second difference of its times a cycle apart)
    double src_quiet_s = 5;      // no groups this long: quiet
    double src_keep_s = 1800;    // a quiet source stays listed this long (option)
    double src_tight_us = 20;    // flagged: its groups' sparks this close (restrikes, not gap noise?)
    // --- stage 9 (sources.hpp) ---
    double mixed_min = 0.08;     // lambda2 / lambda1 of a source's groups' directions over 3 s: mixed (3 s in a row)
    double split_min_share = 0.25;   // a split: each part at least this share of its groups ...
    double split_sep_max = 0.85;     // ... the two directions' |c0^H c1|^2 below this ...
    double split_together = 0.5;     // ... and both there in this share of its half-second bins (at once)
    double cycle_cv_max = 0.35;  // cycling: 3+ quiet stretches whose on and off times vary less than this (sd / mean)
    // --- M6: the same place (sources.hpp) ---
    float src_same_sim = 0.9f;   // two numbered sources this alike in direction: at the same place (two gaps on
                                 // one pole - the field's arc: two group populations 2.4 ms apart, one direction)
    // --- M6: the comb (comb.hpp): mains-locked pulsing in the wideband power ---
    float comb_db = 10;          // a hot 10 us bin: a sample whose power, averaged over the antennas (each over
                                 // its floor), is this far up (3 dB more with one antenna)
    double comb_window_s = 3;    // evaluated on the hot bins of the last this long ...
    double comb_step_s = 0.5;    // ... this often
    int comb_harm = 10;          // Z^2_m with m harmonics of the mains (its fundamental: one polarity counts too)
    double comb_df_hz = 0.005;   // the search: line_hz +- lock_search_hz in steps of this (and as wide off the mains)
    double comb_ratio = 4;       // a pass: Z^2 at the mains at least this many times the largest off the mains ...
    double comb_z_min = 60;      // ... and at least this, from at least comb_min_n hot bins, not at the range's end
    int comb_min_n = 30;
    int comb_acquire = 2;        // heard after this many passes in a row (each within comb_df_max_hz of the last) ...
    double comb_df_max_hz = 0.02;
    int comb_lose = 4;           // ... gone after this many failures in a row
    double comb_narrow_ms = 0.6; // its widest run of active profile bins this narrow: at one instant (a device)
    double comb_edge_hz = 0.01;  // not a pass: the best this close to the end of the range searched
    int comb_run_max = 10;       // hot bins in a row beyond this (100 us) are a carrier keying, a clipping hum, a
                                 // long burst - not sparks - and never reach the comb: a TDMA carrier every 60 ms
                                 // against the chunks' own floors made a comb at 8 x 16.67 - 73.24 = 60.09 Hz
    double comb_solid = 0.3;     // its active profile bins more than this share hot: solid - a hum or a carrier
                                 // clipping at the peaks, not sparks (an arc at 50 ft: <= 5 %) - not a pass
};

struct Spark {
    uint64_t pos = 0;            // the peak sample
    uint64_t a = 0, b = 0;       // first / last candidate sample
    float peak_db = 0;           // the strongest antenna at the peak, over its floor
    float mean_db = 0;           // the mean over the antennas at the peak
    int ants = 0;                // antennas at least low_db over their floor at the peak
    int width = 0;               // samples within 10 dB of the peak, first to last
    bool clipped = false;        // a sample of it is clipped: its timing counts, its samples never do
    float rank1 = 1, bal_db = 0, flat = -1;   // the checks' values (flat -1 = not checked)
    bool pass = false;
    char why = 0;                // 'x' extent, 'w' width, 'r' rank, 'b' balance, 'f' flatness
    int m = 0;
    int nR = 0;                  // samples in R
    std::array<cf, MAXM * MAXM> R{};   // sum of x x^H over its unclipped samples above low_db
    bool has_u = false;          // its direction: the principal vector of R (unit; m >= 2, not clipped)
    std::array<cf, MAXM> u{};
};

struct Stats {
    uint64_t samples = 0, cand = 0, events = 0, sparks = 0, clipped_samples = 0, clipped_sparks = 0;
    uint64_t rej_x = 0, rej_w = 0, rej_r = 0, rej_b = 0, rej_f = 0;
    uint64_t held_samples = 0, holds = 0, bursts = 0;
};

class Detector {
public:
    Detector() = default;
    Detector(const Detector&) = delete;
    Detector& operator=(const Detector&) = delete;
    ~Detector();
    void configure(int m, double rate, const Params& p);
    void set_params(const Params& p) { p_ = p; }
    // hold from now for s seconds (a reset, a retune)
    void guard(double s);
    void push(const cf* const* x, int m, size_t n, std::vector<Spark>& out);
    uint64_t pos() const { return pos_; }
    // every spark before this sample has been handed out
    uint64_t done() const { return done_; }
    bool calibrating() const { return cal_; }
    bool held() const { return cal_ || pos_ < hold_until_; }
    double floor_dbfs() const;
    int m() const { return m_; }
    Stats st;
    // what was held, for the facts / events / the debug dump: [a, b) and why -
    // 'g' a guard (reset, retune), 'c' calibration noise (b = its end + the
    // guard; reported when it ends, 'C' when it starts with b = 0), 'b' a
    // chunk crowded with candidates (dropped with the chunk before)
    struct Hold {
        uint64_t a, b;
        char kind;
        float share = 0;   // 'C' / 'c': the share of central spectrum bins that rose at its start
    };
    std::vector<Hold> marks;
    // M6, for the comb: the first sample of every hot 10 us bin since the
    // caller last cleared it (held samples never count)
    std::vector<uint64_t> hot;

private:
    void chunk(std::vector<Spark>& out);
    void finish(Spark& e, std::vector<Spark>& into);
    void check(Spark& e);

    Params p_;
    int m_ = 0;
    double rate_ = 2.4e6;
    std::vector<cf> buf_[MAXM];
    size_t fill_ = 0;
    uint64_t pos_ = 0, chunk0_ = 0, done_ = 0;
    float floor_[MAXM] = {};
    std::deque<std::array<float, MAXM>> hist_;
    // antenna 0's spectrum (64 bins, 64 blocks of 64 samples per chunk) and its history: is a rise broadband?
    static constexpr int NB = 64;
    std::array<float, NB> spec_{};
    std::deque<std::array<float, NB>> spec_hist_;
    void* fft_in_ = nullptr;
    void* fft_out_ = nullptr;
    void* fft_plan_ = nullptr;
    float win_[NB] = {};
    float cal_share_ = 0;
    float spectrum_change(float th_db, bool up) const;   // the share of central bins that moved th_db up / down
    bool cal_ = false;
    uint64_t hold_until_ = 0, cal_from_ = 0;
    // the event being built (it may run over a chunk's end)
    bool open_ = false;
    Spark ev_;
    uint64_t last_cand_ = 0;
    std::vector<std::pair<uint64_t, float>> prof_;   // (sample, mean power / floor) of the open event
    // closed events waiting for the samples after their peak (the broadband check)
    std::deque<Spark> closing_;
    std::vector<Spark> cur_, pending_;
    cf ring_[MAXM][RING] = {};
    // the comb's 10 us bin being looked at: its index and strongest sample;
    // the run of hot bins it may extend (handed out once it ends short)
    uint64_t hbin_ = UINT64_MAX, hbin_n_ = 24;
    float hmax_ = 0, hot_thr_ = 10;
    uint64_t hrun0_ = 0;
    int hrun_ = 0;
    void hot_bin(uint64_t b, bool hot);
};

struct Group {
    uint64_t first = 0, last = 0;   // its first / last spark's peak
    int n = 0, nclip = 0;
    float peak_db = 0;
    std::vector<uint64_t> pos;
    std::vector<float> lv;
    int m = 0;
    std::array<cf, MAXM * MAXM> R{};   // its sparks' R summed: the group's direction
    bool has_v = false;
    std::array<cf, MAXM> v{};
    float rank1 = 1;                 // the top eigenvalue's share of R (one source = near 1)
};

class Grouper {
public:
    void configure(double rate, const Params& p);
    void reset() { open_.clear(); }
    void add(const Spark& s, std::vector<Group>& out);
    // closes the groups nothing can join any more (handed out by their first spark)
    void flush(uint64_t done, std::vector<Group>& out);

private:
    std::vector<Group> open_;
    uint64_t gap_ = 5280, span_ = 6000;
    float sim_min_ = 0.7f;
    size_t open_max_ = 4;
};

}  // namespace pl
