// Added in the Dreikor17 fork of krakensdr_suite (not part of the KrakenRF
// original). MIT licence: see LICENSE in this folder.
//
// Power-line noise (arcing): gap discharges on loose or floating pole
// hardware - groups of nanosecond sparks near every voltage peak, locked to
// the mains. Built in milestones (README.md here):
//   M1: stages 0-3 - every antenna's floor, the calibration hold, spark
//   candidates and their checks, groups by time and direction.
//   M2: stages 4-5 - a group must come back one mains cycle later from the
//   same direction, and those that do must be locked to the mains (its
//   frequency found and tracked, jumps in its phase set right).
//   M3: stages 6-7 - sources: where their groups gather in the
//   half-cycle, from about one direction, numbered once they have lasted and
//   look like gap noise; a table row and a one-cycle plot each.
//   M4: stage 8 - every numbered source a talker: each of its groups
//   a packet carrying its own covariance (its unclipped spark samples of every
//   antenna), and valid() for the Digital squelch. Every antenna (process_multi)
//   M5: stage 9 (sources.cpp) + the Focus option.
//   M6 (the field recordings of 2026-12-02): the comb (comb.cpp) - mains-
//   locked pulsing in the wideband power, heard where single sparks can't be
//   counted; SAME PLACE (sources.cpp) - a numbered source from the direction
//   of an earlier-numbered one (two gaps on one pole).
// Every antenna in coherent mode with DoA on, antenna 0 otherwise.
// POWERLINE_DUMP=<file>: every event, group, hold, lock and comb evaluation
// and source as text lines (tools/powerline_score.py reads them).

#include "comb.hpp"
#include "kraken_plugin.hpp"
#include "lock.hpp"
#include "sources.hpp"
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
                             " | G,first,last,n,nclip,peak_db,rank1,recur,cand,instep,source"
                             " | T,sample,key,num,state,rate,n_med,span_ms,centre,jitter_us,occupancy,level,duty,persist,structure,tight,halves,mixed,mixed_flag,cycling,why"
                             " | H,from,to,why (g guard, c calibration, b burst chunk),share"
                             " | L,sample,f,z,p_corr,p_a,p_b,n,pass,locked,jump_ms,edge,leap,held"
                             " | P,sample,f,z,z_null,ratio,n,pass,present,edge,halves,width_ms,narrow,held,low,duty,solid\n");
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

    // a retune (heimdall recalibrates) or a restart: everything afresh, held a
    // while - the numbered sources' signatures kept, to spot them at the new
    // frequency
    void reset() override {
        src_.remember(last_rf_);
        m_ = 0;
    }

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
                comb_.configure(rate_, par_);
            }
        } else if (key == "single") {
            par_.single = value == "1";
            src_.set_params(par_);
        } else if (key == "confirm") {
            const double v = value.empty() ? 10.0 : std::strtod(value.c_str(), nullptr);
            par_.confirm_s = v >= 2 && v <= 600 ? v : 10.0;
            src_.set_params(par_);
        } else if (key == "focus") {
            focus_ = value.empty() ? 0 : std::atoi(value.c_str());
        } else if (key == "keep") {
            const double v = value.empty() ? 1800.0 : std::strtod(value.c_str(), nullptr);
            par_.src_keep_s = v >= 60 ? v : 1800.0;
            src_.set_params(par_);
            host.table_keep(std::max(600.0, par_.src_keep_s + 60));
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
        src_.configure(par_);
        comb_.configure(rate_, par_);
        epoch_seen_ = lock_.epoch();
        for (auto& k : rows_) host.table_remove(k);
        rows_.clear();
        host.table_columns({"Source", "State", "Groups/s", "Sparks/group", "Span ms", "Phase ms", "Jitter us", "Level dB",
                            "Duty", "Halves", "Flags"});
        choices_.clear();
        host.table_keep(std::max(600.0, par_.src_keep_s + 60));
        prev_ = pl::Stats{};
        g1_ = g2_ = pg1_ = pg2_ = cand_ = pcand_ = instep_ = pinstep_ = 0;
        base_t_ = host.time();   // the time of the plugin's sample 0 (start() runs before the block)
        last_ = pl::LockReport{};
        next_facts_ = static_cast<uint64_t>(rate_);
        host.fact("Mode", m >= 2 ? fmt("%d antennas", m) : "antenna 0 only - bearings need coherent mode with DoA on");
        host.fact("Version", "M6 (field work): the mains-pulsing comb, the same-place flag; M5: sources with their own bearings, the consistency checks, Focus");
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
        for (uint64_t p : det_.hot) comb_.add(p);
        det_.hot.clear();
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
        if (det_.held()) src_.hold(static_cast<double>(det_.done()) / rate_);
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
            if (r.jump) {
                host.event(fmt("Mains phase jumped %.2f ms (samples lost?): set right", r.jump_ms), 30);
                src_.jumped(r.t - par_.lock_step_s - 0.1);   // the groups since were placed wrongly
            }
        }
        // the comb: every comb_step_s on the hot bins of the last comb_window_s
        pl::CombReport cr;
        if (comb_.step(static_cast<double>(det_.done()) / rate_, det_.held(), cr)) {
            if (dump_)
                std::fprintf(dump_, "P,%llu,%.5f,%.1f,%.1f,%.2f,%.0f,%d,%d,%d,%d,%.2f,%d,%d,%.3f,%.3f,%d\n",
                             static_cast<unsigned long long>(det_.done()), cr.f, cr.z, cr.z_null, cr.ratio, cr.n, cr.pass ? 1 : 0,
                             cr.present ? 1 : 0, cr.edge ? 1 : 0, cr.halves, cr.width_ms, cr.narrow ? 1 : 0, cr.held ? 1 : 0, cr.low,
                             cr.duty, cr.solid ? 1 : 0);
            if (cr.pass) comb_shape_ = cr;
            if (cr.acquired) {
                host.event(comb_text(comb_shape_, true), 30);
                comb_narrow_ = comb_shape_.narrow;
            } else if (cr.present && cr.pass && cr.narrow != comb_narrow_) {
                comb_narrow_ = cr.narrow;   // its shape changed
                host.event(comb_text(cr, true), 30);
            }
            if (cr.lost) host.event("Mains-locked pulsing gone", 30);
        }
        if (lock_.epoch() != epoch_seen_) {
            // a new phase reference: the sources are placed in it again
            epoch_seen_ = lock_.epoch();
            src_.unanchor();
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
        int key = 0;
        if (cand) {
            lock_.add(ge.t);
            cand_++;
            step = lock_.in_step(ge.t);
            instep_ += step;
            // stages 6-7: while locked (a phase running on blind misplaces groups)
            if (lock_.locked()) {
                pl::GroupInfo gi;
                gi.t = ge.t;
                gi.fold = lock_.fold(ge.t);
                gi.fold1 = lock_.fold1(ge.t);
                gi.n = g.n;
                gi.span_s = static_cast<double>(g.last - g.first) / rate_;
                gi.level_db = g.peak_db;
                gi.m = g.m;
                gi.has_v = g.has_v;
                gi.v = g.v;
                for (size_t i = 0; i < g.pos.size(); i++) {
                    gi.spark_f1.push_back(static_cast<float>(lock_.fold1(static_cast<double>(g.pos[i]) / rate_)));
                    gi.spark_db.push_back(g.lv[i]);
                }
                key = src_.add(gi, lock_.locked());
                // stage 8: a numbered source's group goes to the DoA as a packet
                // carrying its OWN covariance - its unclipped spark samples of
                // every antenna, nothing between them
                const pl::Source* s = key > 0 ? src_.find(key) : nullptr;
                // Focus: only that source's (the VFO's own bearing and the heat map follow it alone)
                if (s && s->state == pl::Sources::CONFIRMED && s->anchored && g.has_v && g.m >= 2 &&
                    (focus_ == 0 || focus_ == s->num))
                    report(*s, g);
            }
            // the decoder data log (Log All): one line per recurring group -
            // when, which source (0 = none yet), its sparks, span, level, its
            // place in the half-cycle and the mains frequency then
            if (host.raw_wanted()) {
                const pl::Source* s = key > 0 ? src_.find(key) : nullptr;
                std::string sp;
                for (size_t i = 0; i < g.pos.size(); i++)
                    sp += fmt("%s%.0f:%.1f", i ? "," : "", (static_cast<double>(g.pos[i] - g.first)) / rate_ * 1e6, g.lv[i]);
                host.raw(fmt("t=%.6f src=%d n=%d span_us=%.0f lvl=%.1f ph_ms=%.3f f=%.4f%s sparks_us_db=%s",
                             base_t_ + ge.t, s ? s->num : 0, g.n, static_cast<double>(g.last - g.first) / rate_ * 1e6, g.peak_db,
                             lock_.phase_valid() ? lock_.fold(ge.t) * 500.0 / par_.line_hz : -1.0, lock_.locked() ? lock_.f() : 0.0,
                             g.nclip ? fmt(" clipped=%d", g.nclip).c_str() : "", sp.c_str()));
            }
        }
        if (dump_)
            std::fprintf(dump_, "G,%llu,%llu,%d,%d,%.1f,%.3f,%d,%d,%d,%d\n", static_cast<unsigned long long>(g.first),
                         static_cast<unsigned long long>(g.last), g.n, g.nclip, g.peak_db, g.rank1, hits, cand ? 1 : 0,
                         step ? 1 : 0, key);
    }

    // once a second: the sources, their table rows and plots
    void sources() {
        const double now = static_cast<double>(det_.done()) / rate_;
        if (const double rf = host.rf_hz(); std::isfinite(rf) && rf > 0) {
            last_rf_ = rf;
            src_.set_rf(rf);
        }
        std::vector<std::string> ev;
        src_.tick(now, lock_.locked(), ev);
        for (auto& e : ev) host.event(e, 1);
        // a split source's bearing so far mixed two places: it starts again
        for (int n : src_.split_nums) host.talker_forget(fmt("src%d", n));
        src_.split_nums.clear();
        const auto& L = src_.list();
        // phases against the lowest-numbered source in the table
        const pl::Source* ref = nullptr;
        for (auto& s : L)
            if (s.num > 0 && s.anchored && (!ref || s.num < ref->num)) ref = &s;
        std::vector<std::string> now_rows;
        const double half_ms = 500.0 / par_.line_hz;
        for (auto& s : L) {
            if (dump_)
                std::fprintf(dump_, "T,%llu,%d,%d,%d,%.1f,%.1f,%.3f,%.4f,%.0f,%.3f,%.1f,%.2f,%.2f,%d,%d,%.2f,%.3f,%d,%d,%s\n",
                             static_cast<unsigned long long>(det_.done()), s.key, s.num, s.state, s.rate, s.n_med,
                             s.span_ms, s.centre, s.jitter_us, s.occupancy, s.level, s.duty, s.persist, s.structure ? 1 : 0,
                             s.tight ? 1 : 0, s.halves, s.mixed, s.mixed_flag ? 1 : 0, s.cycling.empty() ? 0 : 1, s.why.c_str());
            if (s.num <= 0) continue;
            const std::string key = fmt("src%d", s.num);
            now_rows.push_back(key);
            double ph = s.centre - (ref ? ref->centre : 0);
            ph -= std::floor(ph);
            std::string flags = s.tight ? "sparks us apart (restrikes?)" : "";
            auto add = [&](const std::string& f) { flags += (flags.empty() ? "" : "; ") + f; };
            if (!s.anchored) add("placing it again");
            if (s.mixed_flag) add("MIXED: more than one direction");
            if (!s.cycling.empty()) add("cycles " + s.cycling + " (thermostat / doorbell / timer?)");
            if (!s.like.empty()) add("signature of " + s.like);
            if (s.same_as > 0) add(fmt("same place as #%d", s.same_as));
            if (focus_ == s.num) add("in focus");
            host.table_row(key, {fmt("#%d", s.num), s.state == pl::Sources::QUIET ? "quiet" : "active", fmt("%.0f", s.rate),
                                 fmt("%.1f", s.n_med), fmt("%.2f", s.span_ms), s.anchored && ref ? fmt("%.2f", ph * half_ms) : "-",
                                 fmt("%.0f", s.jitter_us), fmt("%.0f", s.level), fmt("%.0f %%", 100 * s.duty),
                                 s.halves > 0.8 ? "one" : s.halves < 0.5 ? "both" : "both, uneven", flags});
        }
        for (auto& k : rows_)
            if (std::find(now_rows.begin(), now_rows.end(), k) == now_rows.end()) {
                host.table_remove(k);
                host.talker_forget(k);   // forgotten: out of the DF panel too
            }
        rows_ = now_rows;
        host.fact("Sources", fmt("%d confirmed, %d tentative; to the DoA: %.0f groups / s%s", src_.confirmed(), src_.tentative(),
                                 static_cast<double>(packets_ - ppackets_),
                                 focus_ ? fmt(" (Focus: Source %d only)", focus_).c_str() : ""));
        // the Focus list: the numbered sources (sent when it changes)
        std::vector<std::pair<std::string, std::string>> ch = {{"0", "All sources"}};
        for (auto& s : L)
            if (s.num > 0) ch.push_back({std::to_string(s.num), fmt("Source %d", s.num)});
        if (ch != choices_) {
            host.option_choices("focus", ch);
            choices_ = ch;
        }
        ppackets_ = packets_;
        // one plot per confirmed source (the 4 busiest): its sparks over one
        // mains cycle in the last 2 s, as a signature analyser shows them
        std::vector<const pl::Source*> act;
        for (auto& s : L)
            if (s.state == pl::Sources::CONFIRMED) act.push_back(&s);
        std::sort(act.begin(), act.end(), [](const pl::Source* a, const pl::Source* b) { return a->rate > b->rate; });
        constexpr int NB = 500;
        const int nplot = std::min<int>(4, static_cast<int>(act.size()));
        for (int k = 0; k < std::max(nplot, plots_); k++) {
            kp::Plot p;
            p.id = fmt("p%d", k + 1);
            p.x_unit = "ms in the cycle";
            p.y_unit = "dB";
            p.x0 = 0;
            p.dx = 1000.0 / par_.line_hz / NB;
            p.y_min = 0;
            p.y.assign(NB, 0.0f);
            if (k < nplot) {
                const pl::Source& s = *act[static_cast<size_t>(k)];
                p.title = fmt("Source %d: its sparks over one mains cycle, the last 2 s", s.num);
                for (auto& g : s.recent) {
                    if (g.t < now - 2) continue;
                    for (size_t i = 0; i < g.spark_f1.size(); i++) {
                        const int b = std::min(NB - 1, static_cast<int>(g.spark_f1[i] * NB));
                        p.y[static_cast<size_t>(b)] = std::max(p.y[static_cast<size_t>(b)], g.spark_db[i]);
                    }
                }
                // a marker on its strongest bin, naming its talker: a click
                // shows its bearing alone on the map
                const auto pk = std::max_element(p.y.begin(), p.y.end());
                if (*pk > 0)
                    p.markers.push_back({p.x0 + p.dx * static_cast<double>(pk - p.y.begin()), fmt("#%d", s.num), fmt("src%d", s.num)});
            } else {
                p.title = "(no source)";
            }
            host.plot(p);
        }
        plots_ = nplot;
    }

    void facts() {
        const pl::Stats& s = det_.st;
        const double secs = static_cast<double>(s.samples - prev_.samples) / rate_;
        if (!(secs > 0)) return;
        auto per = [&](uint64_t a, uint64_t b) { return static_cast<double>(a - b) / secs; };
        host.fact("Noise floor", fmt("%.1f dBFS", det_.floor_dbfs()));
        host.fact("Status", det_.calibrating() ? "holding: calibration noise"
                            : det_.held()      ? "holding (after a retune or a calibration)"
                            : comb_.present() && !lock_.locked()
                                ? "listening - mains-locked pulsing heard, its sparks too weak yet to count one by one"
                                : "listening");
        host.fact("Mains pulsing", comb_.present() ? comb_text(comb_shape_, false)
                                   : comb_.last().held || !(comb_.last().n > 0)
                                       ? "not heard"
                                       : fmt("not heard (score %.1f x chance)", comb_.last().ratio));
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
        const auto t0 = std::chrono::steady_clock::now();
        sources();
        busy_s_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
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
    pl::Sources src_;
    pl::Comb comb_;
    pl::CombReport comb_shape_;   // the comb's last pass (its frequency, shape)
    bool comb_narrow_ = false;
    int epoch_seen_ = 0;
    std::vector<std::string> rows_;
    int plots_ = 0;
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
    double base_t_ = 0;          // host.time() of sample 0
    double last_rf_ = NAN;       // the RF at the last tick (a retune's reset() keeps the signatures at it)
    int focus_ = 0;              // 0 = all sources report, N = Source N only
    std::vector<std::pair<std::string, std::string>> choices_;
    uint64_t packets_ = 0, ppackets_ = 0;

    // the comb in words: arc-like (spread over milliseconds near the voltage
    // peaks) or device-like (at one instant every time)
    std::string comb_text(const pl::CombReport& c, bool event) const {
        const std::string where = c.halves == 2 ? "both halves of the cycle" : "one half of the cycle";
        if (c.narrow)
            return fmt("%sat one instant (%.1f ms) in %s, %.3f Hz, %.0f x chance: a dimmer, rectifier or power supply is more "
                       "likely than arcing", event ? "Mains-locked pulsing " : "device-like: ", c.width_ms, where.c_str(), c.f,
                       c.ratio);
        return fmt("%sspread over %.1f ms in %s, %.3f Hz, %.0f x chance%s", event ? "Mains-locked pulsing like arcing: " : "arc-like: ",
                   c.width_ms, where.c_str(), c.f, c.ratio,
                   event && !lock_.locked() ? " - its sparks too weak yet to count: no source or bearing from it yet" : "");
    }

    void report(const pl::Source& s, const pl::Group& g) {
        kp::Talker t;
        t.id = fmt("src%d", s.num);   // = its table row's key: a click on the row selects it in the DF panel
        t.label = fmt("Power-line source %d", s.num);
        t.start_s = base_t_ + (static_cast<double>(g.first) - 1) / rate_;
        t.end_s = base_t_ + (static_cast<double>(g.last) + 2) / rate_;
        t.packet = true;
        t.avg_s = 2.0;                // ~200 groups averaged: a fixed source, sparks every half-cycle
        t.keep_s = par_.src_keep_s;
        t.m = g.m;
        t.cov.assign(g.R.begin(), g.R.begin() + g.m * g.m);
        double tr = 0;
        for (int i = 0; i < g.m; i++) tr += t.cov[static_cast<size_t>(i * g.m + i)].real();
        if (!(tr > 0)) return;
        host.talker(t);
        host.valid();                 // the Digital squelch opens on it (no span: the packet holds the samples)
        packets_++;
    }
};

KRAKEN_PLUGIN(PowerlineDecoder,
              {.id = "powerline",
               .name = "Power-line noise (arcing)",
               .category = "RFI",
               .description = "Arcing on power-line hardware (gap discharge): spark groups locked to the mains. "
                              "Lock the VFO on the band (e.g. 325 MHz). Every source its own bearing in the DF panel, mixed / cycling flags, Focus; "
                              "M6: mains-locked pulsing heard before single sparks can be counted.",
               .version = "0.5",
               .sample_rate = 2400000,
               .min_vfo_rate = 2400000,
               .author = "Dreikor17",
               .options = {{"sens", "Spark threshold (dB)", "13", "range:10:20:1",
                            "how far over the noise floor a spark's strongest antenna must be (ITU-R SM.1753: 13 dB)"},
                           {"line", "Mains", "60", "60=60 Hz|50=50 Hz", "the grid's frequency where you are"},
                           {"single", "Single-spark sources", "0", "0=Off|1=On",
                            "On: a source may also be a lone spark per half-cycle - finds more, and more false ones"},
                           {"confirm", "Confirm after (s)", "10", "range:5:60:5",
                            "how long a source must last, looking like gap noise, before it gets a number"},
                           {"keep", "Keep quiet sources", "1800", "600=10 min|1800=30 min|7200=2 h|86400=24 h",
                            "how long a source that went quiet stays in the table"},
                           {"focus", "Focus", "0", "0=All sources",
                            "one source only to the DoA: the VFO's own bearing (Digital squelch) and the heat map follow it "
                            "alone; the others' bearings in the DF panel pause"}},
               .manual_only = true,
               .talkers = true,
               .lock_vfo = true,
               .multichannel = true,
               .squelch_hold_s = 0.35})
