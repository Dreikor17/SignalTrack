// Added in the Dreikor17 fork of krakensdr_suite (not part of the KrakenRF
// original). MIT licence: see LICENSE in this folder.
//
// The comb (M6): mains-locked pulsing in the wideband power, heard long
// before single sparks can be told from the noise. The detector marks every
// 10 us bin whose strongest sample, the antennas' power averaged (each over
// its own floor), is comb_db up - a "hot" bin, whatever made it. Every
// comb_step_s the hot bins of the last comb_window_s are tested for a comb:
// Z^2_m with m = comb_harm harmonics of the mains FUNDAMENTAL (one polarity
// counts as well as both), searched over the grid's range, against the same
// search over frequencies off the mains (the hot bins come in bursts - a
// spark group fills several - so chance is measured, not assumed). Folded
// over one cycle at the frequency found, the hot bins say where in the cycle
// the pulsing is: spread over milliseconds near the voltage peaks (arcing)
// or at one instant every half-cycle (a dimmer, a rectifier, a power
// supply). Field recordings 2026-12-02 (325 MHz, 29.7 dB): an arc at 500 ft
// whose sparks the spark stages never counted scored 6-14 times the largest
// off-mains score in every 3 s window.
#pragma once

#include "spark.hpp"

#include <cmath>
#include <complex>
#include <cstdint>
#include <deque>
#include <utility>
#include <vector>

namespace pl {

struct CombReport {
    double t = 0;              // when it was evaluated (s)
    double n = 0;              // hot bins in the window
    double f = NAN;            // the best mains frequency (the comb's fundamental)
    double z = 0;              // Z^2_m there
    double z_null = 0;         // the largest Z^2_m off the mains
    double ratio = 0;          // z over max(z_null, 2 m)
    bool edge = false;         // the best at the end of the range searched (not a pass)
    bool held = false;         // the detector is held: not evaluated, nothing changed
    bool pass = false, present = false, acquired = false, lost = false;
    int halves = 0;            // the cycle's halves it fires in (1 one polarity, 2 both; 0 = no profile)
    double width_ms = 0;       // its profile's widest run of active bins
    bool narrow = false;       // at one instant each time: device-like
    double low = 0;            // the share of Z^2 in the first two harmonics (the dump only)
    double duty = 0;           // the share of its active profile bins' 10 us bins that are hot
    bool solid = false;        // duty over comb_solid: a hum or a carrier, not sparks
};

class Comb {
public:
    void configure(double rate, const Params& p);
    void reset();
    // a hot 10 us bin starting at sample pos (in increasing order)
    void add(uint64_t pos);
    // true when it evaluated (a block of comb_step_s completed by now)
    bool step(double now, bool held, CombReport& r);
    bool present() const { return present_; }
    const CombReport& last() const { return last_; }

private:
    struct Block {
        int64_t k = 0;                         // [k, k + 1) x comb_step_s
        double n = 0;                          // hot bins in it
        std::vector<std::complex<float>> S;    // per frequency tried, per harmonic: sum of e^-i2pi h f t
    };
    void flush_bin();
    Block& block_for(int64_t k);
    void profile(double f, double from, double to, CombReport& r) const;

    Params p_;
    double rate_ = 2.4e6;
    std::vector<double> freqs_;    // the mains search, then the off-mains bands
    int nmain_ = 0;
    int H_ = 10;
    std::deque<Block> blocks_;
    std::deque<std::pair<double, float>> ev_;   // (t, hot bins) of the 0.1 ms bins, the last window
    int64_t bin_ = -1;             // the 0.1 ms bin being counted ...
    float bin_n_ = 0;              // ... and its hot 10 us bins
    double bin_s_ = 1e-4;
    int64_t last_eval_ = -1;
    bool present_ = false;
    int agree_ = 0, fails_ = 0;
    double f_last_ = NAN;
    CombReport last_;
};

}  // namespace pl
