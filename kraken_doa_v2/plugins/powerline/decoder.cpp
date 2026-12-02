// Added in the Dreikor17 fork of krakensdr_suite (not part of the KrakenRF
// original). MIT licence: see LICENSE in this folder.
//
// Power-line noise (arcing): gap discharges on loose or floating pole
// hardware - groups of nanosecond sparks near every voltage peak, locked to
// the mains. Built in milestones (README.md here):
//   M1: stages 0-3 - every antenna's floor, the calibration hold, spark
//   candidates and their checks, groups by time and direction.
//   M2 (this): stages 4-5 - a group must come back one mains cycle later
//   from the same direction, and those that do must be locked to the mains
//   (its frequency found and tracked, jumps in its phase set right).
// Facts only: no sources, no IDs, no bearings, and never valid() - nothing
// is confirmed yet. Every antenna (process_multi) in coherent mode with DoA
// on, antenna 0 otherwise. POWERLINE_DUMP=<file>: every event, group, hold
// and lock evaluation as text lines (tools/powerline_score.py reads them).

#include "kraken_plugin.hpp"
#include "lock.hpp"
#include "spark.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

std::string fmt(const char* f, ...) {
    char b[512];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    return b;
}

}  // namespace

class PowerlineDecoder : public kp::Decoder {
public:
    explicit PowerlineDecoder(kp::Host& h) : Decoder(h) {
        if (const char* d = std::getenv("POWERLINE_DUMP"); d && *d) {
            dump_ = std::fopen(d, "w");
            if (dump_)
                std::fprintf(dump_,
                             "# S,pos,a,b,peak_db,mean_db,ants,width,clipped,rank1,bal_db,flat,why"
                             " | G,first,last,n,nclip,peak_db,rank1,recur,cand,instep"
                             " | H,from,to,why (g guard, c calibration, b burst chunk),share"
                             " | L,sample,f,z,p_corr,p_a,p_b,n,pass,locked,jump_ms,edge,leap,held\n");
        }
    }
    ~PowerlineDecoder() override {
        if (dump_) std::fclose(dump_);
    }

    void process(const kp::cf* x, size_t n) override {
        const kp::cf* p[1] = {x};
        run(p, 1, n);
    }
    void process_multi(const kp::cf* const* x, int m, size_t n) override { run(x, m, n); }

    // a retune (heimdall recalibrates) or a restart: everything afresh, held a while
    void reset() override { m_ = 0; }

    void option(const std::string& key, const std::string& value) override {
        if (key == "sens") {
            float v = value.empty() ? 13.0f : std::strtof(value.c_str(), nullptr);
            if (!(v >= 6 && v <= 30)) v = 13;
            par_.sens_db = v;
            par_.low_db = std::min(10.0f, v);
            det_.set_params(par_);
        } else if (key == "line") {
            const double hz = value == "50" ? 50 : 60;
            if (hz != par_.line_hz) {
                par_.line_hz = hz;
                rec_.configure(par_);
                lock_.configure(par_);
            }
        } else if (key == "single") {
            par_.single = value == "1";
        }
    }

private:
    void start(int m) {
        const bool again = m_ != 0 || started_;
        m_ = m;
        rate_ = host.sample_rate();
        if (!(rate_ > 0)) rate_ = 2.4e6;
        det_.configure(m, rate_, par_);
        grp_.configure(rate_, par_);
        rec_.configure(par_);
        lock_.configure(par_);
        prev_ = pl::Stats{};
        g1_ = g2_ = pg1_ = pg2_ = cand_ = pcand_ = instep_ = pinstep_ = 0;
        last_ = pl::LockReport{};
        next_facts_ = static_cast<uint64_t>(rate_);
        host.fact("Mode", m >= 2 ? fmt("%d antennas", m) : "antenna 0 only - bearings need coherent mode with DoA on");
        host.fact("Version", "M2: sparks, groups and the mains lock - sources, IDs and bearings come in later versions");
        if (again) host.event(fmt("Starting afresh with %d antenna%s (held %.0f s)", m, m == 1 ? "" : "s", par_.reset_guard_s), 5);
        started_ = true;
    }

    void run(const kp::cf* const* x, int m, size_t n) {
        if (m != m_) start(m);
        const auto t0 = std::chrono::steady_clock::now();
        det_.push(x, m, n, sparks_);
        for (auto& s : sparks_) {
            if (dump_)
                std::fprintf(dump_, "S,%llu,%llu,%llu,%.1f,%.1f,%d,%d,%d,%.3f,%.1f,%.3f,%c\n",
                             static_cast<unsigned long long>(s.pos), static_cast<unsigned long long>(s.a),
                             static_cast<unsigned long long>(s.b), s.peak_db, s.mean_db, s.ants, s.width,
                             s.clipped ? 1 : 0, s.rank1, s.bal_db, s.flat, s.why ? s.why : '-');
            grp_.add(s, groups_);
        }
        sparks_.clear();
        grp_.flush(det_.done(), groups_);
        for (auto& g : groups_) groups(g);
        groups_.clear();
        for (auto& mk : det_.marks) {
            if (dump_ && mk.kind != 'C')
                std::fprintf(dump_, "H,%llu,%llu,%c,%.2f\n", static_cast<unsigned long long>(mk.a),
                             static_cast<unsigned long long>(mk.b), mk.kind, mk.share);
            if (mk.kind == 'C') host.event("Calibration noise (the floor rose on every antenna): holding", 5);
        }
        det_.marks.clear();
        // stage 5: every lock_step_s, on the groups handed out so far
        pl::LockReport r;
        if (lock_.step(static_cast<double>(det_.done()) / rate_, det_.held(), r)) {
            if (!r.held) last_ = r;
            if (dump_)
                std::fprintf(dump_, "L,%llu,%.5f,%.1f,%.3g,%.3g,%.3g,%d,%d,%d,%.3f,%d,%d,%d\n",
                             static_cast<unsigned long long>(det_.done()), r.f, r.z, r.p_corr, r.p_a, r.p_b, r.n,
                             r.pass ? 1 : 0, r.locked ? 1 : 0, r.jump ? r.jump_ms : 0.0, r.edge ? 1 : 0, r.leap ? 1 : 0,
                             r.held ? 1 : 0);
            if (r.acquired) host.event(fmt("Mains lock: %.3f Hz", r.f), 30);
            if (r.lost) host.event("Mains lock lost", 30);
            if (r.jump) host.event(fmt("Mains phase jumped %.2f ms (samples lost?): set right", r.jump_ms), 30);
        }
        busy_s_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (det_.pos() >= next_facts_) {
            facts();
            next_facts_ += static_cast<uint64_t>(rate_);
        }
    }

    // stages 4-5 for one closed group
    void groups(const pl::Group& g) {
        (g.n >= 2 ? g2_ : g1_)++;
        pl::GroupEv ge;
        ge.t = 0.5 * static_cast<double>(g.first + g.last) / rate_;
        ge.n = g.n;
        ge.m = g.m;
        ge.has_v = g.has_v;
        ge.v = g.v;
        const double T = 1.0 / (lock_.locked() ? lock_.f() : par_.line_hz);
        const int hits = rec_.add(ge, T);
        const bool cand = (g.n >= 2 || par_.single) && hits >= par_.rec_hits_min;
        bool step = false;
        if (cand) {
            lock_.add(ge.t);
            cand_++;
            step = lock_.in_step(ge.t);
            instep_ += step;
        }
        if (dump_)
            std::fprintf(dump_, "G,%llu,%llu,%d,%d,%.1f,%.3f,%d,%d,%d\n", static_cast<unsigned long long>(g.first),
                         static_cast<unsigned long long>(g.last), g.n, g.nclip, g.peak_db, g.rank1, hits, cand ? 1 : 0,
                         step ? 1 : 0);
    }

    void facts() {
        const pl::Stats& s = det_.st;
        const double secs = static_cast<double>(s.samples - prev_.samples) / rate_;
        if (!(secs > 0)) return;
        auto per = [&](uint64_t a, uint64_t b) { return static_cast<double>(a - b) / secs; };
        host.fact("Noise floor", fmt("%.1f dBFS", det_.floor_dbfs()));
        host.fact("Status", det_.calibrating() ? "holding: calibration noise"
                            : det_.held()      ? "holding (after a retune or a calibration)"
                                               : "listening");
        host.fact("Sparks", fmt("%.0f / s (%.0f candidate events / s)", per(s.sparks, prev_.sparks), per(s.events, prev_.events)));
        host.fact("Groups", fmt("%.0f / s with 2+ sparks, %.0f / s single", (g2_ - pg2_) / secs, (g1_ - pg1_) / secs));
        host.fact("Recurring groups", fmt("%.0f / s (%.0f / s in step with the mains)", (cand_ - pcand_) / secs,
                                          (instep_ - pinstep_) / secs));
        if (lock_.locked())
            host.fact("Mains", fmt("%.3f Hz, locked", lock_.f()));
        else if (std::isfinite(last_.f))
            host.fact("Mains", fmt("not locked (best %.3f Hz, p %.1g)", last_.f, last_.p_corr));
        else
            host.fact("Mains", fmt("not locked (%d recurring groups in %.0f s: too few)", last_.n, par_.lock_window_s));
        host.fact("Rejected", fmt("too long %.0f, wide %.0f, not one source %.0f, uneven %.0f, narrowband %.0f (per s)",
                                  per(s.rej_x, prev_.rej_x), per(s.rej_w, prev_.rej_w), per(s.rej_r, prev_.rej_r),
                                  per(s.rej_b, prev_.rej_b), per(s.rej_f, prev_.rej_f)));
        const double clip = 100.0 * per(s.clipped_samples, prev_.clipped_samples) / rate_;
        host.fact("Clipping", fmt("%.3f %% of samples", clip));
        if (clip > 0.1) host.event(fmt("⚠ Clipping on %.2f %% of samples: turn the RF gain down", clip), 60);
        host.fact("Calibration holds", fmt("%llu", static_cast<unsigned long long>(s.holds)));
        host.fact("Load", fmt("%.1f %% of a core", 100.0 * busy_s_ / secs));
        busy_s_ = 0;
        prev_ = s;
        pg1_ = g1_;
        pg2_ = g2_;
        pcand_ = cand_;
        pinstep_ = instep_;
    }

    pl::Params par_;
    pl::Detector det_;
    pl::Grouper grp_;
    pl::Recurrence rec_;
    pl::MainsLock lock_;
    pl::LockReport last_;
    std::vector<pl::Spark> sparks_;
    std::vector<pl::Group> groups_;
    int m_ = 0;
    bool started_ = false;
    double rate_ = 2.4e6;
    uint64_t next_facts_ = 0;
    pl::Stats prev_;
    uint64_t g1_ = 0, g2_ = 0, pg1_ = 0, pg2_ = 0, cand_ = 0, pcand_ = 0, instep_ = 0, pinstep_ = 0;
    FILE* dump_ = nullptr;
    double busy_s_ = 0;
};

KRAKEN_PLUGIN(PowerlineDecoder,
              {.id = "powerline",
               .name = "Power-line noise (arcing)",
               .category = "RFI",
               .description = "Arcing on power-line hardware (gap discharge): spark groups locked to the mains. "
                              "Lock the VFO on the band (e.g. 325 MHz). M2: detection and the mains lock - no sources or bearings yet.",
               .version = "0.2",
               .sample_rate = 2400000,
               .min_vfo_rate = 2400000,
               .author = "Dreikor17",
               .options = {{"sens", "Spark threshold (dB)", "13", "range:10:20:1",
                            "how far over the noise floor a spark's strongest antenna must be (ITU-R SM.1753: 13 dB)"},
                           {"line", "Mains", "60", "60=60 Hz|50=50 Hz", "the grid's frequency where you are"},
                           {"single", "Single-spark sources", "0", "0=Off|1=On",
                            "On: a source may also be a lone spark per half-cycle - finds more, and more false ones"}},
               .manual_only = true,
               .talkers = true,
               .lock_vfo = true,
               .multichannel = true,
               .squelch_hold_s = 0.35})
