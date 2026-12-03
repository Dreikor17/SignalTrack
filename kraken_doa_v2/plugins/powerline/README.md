# Power-line noise (arcing) - `powerline`

Added in the Dreikor17 fork of krakensdr_suite (not part of the KrakenRF
original). MIT licence ([LICENSE](LICENSE)): built from its own files, the
plugin SDK and pffft only.

Finds arcing on power-line hardware - gap discharges on loose or floating
pole hardware, the cause of nearly all power-line interference above 30 MHz:
nanosecond sparks, in groups under ~2 ms wide near each voltage peak, 120
groups a second (60 when one polarity fires), locked to the mains. The goal
is a detector that stays silent until a source is confirmed by that pattern,
gives every source its own ID and hands the receiver only that source's
spark samples, so every bearing comes from the sparks alone.

**Status: M6 - the field work, under way (the first recordings: 2026-12-02).**
M6 added the **comb** (mains-locked pulsing in the wideband power, heard
where single sparks are too weak to count - see the M6 section below) and
the **same place** flag. It finds sparks, groups
them, keeps the groups that come back every mains cycle, locks onto the
mains they keep step with, and turns them into numbered sources - each with
a table row, a one-cycle plot and its OWN bearing in the 🗺 Map's 📡 DF
panel, computed from its spark samples alone. With the VFO's squelch on
"Digital", the VFO's own bearing comes from the confirmed sparks only (all
sources together - or one, with Focus). Each source is checked for being
MIXED (two places at once: split in two when it can be), CYCLING (a
thermostat / doorbell / timer rhythm), which HALVES of the cycle it fires in,
and after a retune for the SIGNATURE of a source heard at another
frequency. Replayed on four real recordings (M6, below); not yet run live
with the array. The milestones (M0 test scenes .. M6 live beside a Radar
Engineers M330) and the reasoning behind every stage are in the build plan
and the research report it rests on (kept outside the repository).

## Use

- A VFO with this decoder, tuned where gap noise is strong and other noise
  rare - 325 MHz is where an M330 works (the decoder locks the VFO on its
  tuner's whole 2.4 MHz).
- Coherent mode with DoA on gives it every antenna (`process_multi`);
  otherwise it works on antenna 0 (the Mode fact says which).
- Fixed RF gain, AGC off; the Clipping fact says when to turn it down.
- Options: **Spark threshold** (dB over the floor of the strongest antenna,
  default 13); **Mains** (60 / 50 Hz); **Single-spark sources** (Off: a
  group needs 2+ sparks to count - On finds more sources, and more false
  ones); **Confirm after** (5-60 s, default 10: how long a source must last
  before it gets a number); **Keep quiet sources** (10 min - 24 h, default
  30 min); **Focus** (All sources, or one of them - the list fills as they
  are numbered: only that source goes to the DoA, so the VFO's own bearing
  (Digital squelch) and the heat map while driving follow it alone; the
  others' bearings in the DF panel pause meanwhile).

**Sources table**: Source (#1, #2 ...), State (active / quiet), Groups/s,
Sparks/group, Span ms (first to last spark of a group), Phase ms (where in
the half-cycle, against the lowest-numbered source: sources on phases A / B
/ C are 2.78 ms apart, across a delta-wye 1.39 ms), Jitter us (its timing
from cycle to cycle), Level dB, Duty (share of the last minute it was
there), Halves (both / one: which polarities it fires on), Flags ("sparks
us apart (restrikes?)"; "placing it again" after a new phase reference;
"MIXED: more than one direction"; "cycles on ~X s, off ~Y s (thermostat /
doorbell / timer?)"; "signature of #N at F MHz"; "same place as #N" (M6: the
direction of an earlier-numbered source); "in focus"). **Plots** (up to 4, the busiest sources): each
source's sparks over one mains cycle in the last 2 s - what a signature
analyser shows (where the cycle starts is arbitrary).

Facts: Mode, Noise floor (dBFS), Status (listening / holding; "mains-locked
pulsing heard, its sparks too weak yet to count one by one" while the comb
hears it and nothing is locked), Mains pulsing (M6, the comb: arc-like or
device-like, where in the cycle, the frequency, how many times chance - or
not heard), Sparks per
second (and the candidate events they came from), Groups per second (2+
sparks / single), Recurring groups per second (and how many in step with
the lock), Mains (the frequency locked, or the best one and its p-value),
Sources (confirmed / tentative), Rejected per second by check, Clipping (%
of samples), Calibration holds, Load (% of a core). Events: the lock found
/ lost, a phase jump set right, a source confirmed / quiet / back, a source
at the same place as another, mains-locked pulsing heard (and its shape) /
gone, calibration noise, clipping.

**Decoder data log** (the decoder tab's Logging on "Log All": `decoder_logs/powerline/`):
the events, and one line per recurring group - `t=` (receiver time, s) `src=` (its
source, 0 = none yet) `n=` `span_us=` `lvl=` (dB over the floor) `ph_ms=` (its place in
the half-cycle, -1 = no phase) `f=` (the locked mains, 0 = none) [`clipped=`]
`sparks_us_db=` (each spark: us after the first : dB). About 120 lines a second a source.

## Stages built (M1-M4)

All counted in the plugin's own sample clock; processed in chunks of 2^15
samples (13.65 ms), handed on one chunk late (a calibration that starts in
a chunk's tail drops that chunk too).

| Stage | What | Starting values |
|---|---|---|
| 0 hygiene | Floor per antenna = median of 64-sample means over the chunk. Calibration hold: the floor >= 6 dB over its baseline (median of the last 16 chunk floors) on >= 80 % of the antennas AND antenna 0's spectrum (64 bins) up >= 3 dB in >= 75 % of its central bins - the noise source fills the band, a carrier keying up nearby (TDMA) doesn't and is no reason to go deaf - held until it is back within 3 dB, + 1 s; a floor that FELL the same way = we started inside one: a new baseline. Held 5 s after every start / reset (a retune). A chunk with > 3 % candidate samples (a broadband burst) is dropped with the chunk before. Clipped = \|I\| or \|Q\| >= 0.96 or \|x\| >= 1.3 (full scale 1.0) | `Params` in `spark.hpp` |
| 1 candidates | >= 3 of 5 antennas (60 %) >= 10 dB over their floor and one >= the threshold (13 dB); 1 / 2 antennas: all of them | `sens_db`, `low_db`; the report's 5-antenna sum >= 30.6 behind `use_sum` |
| 2 checks | Candidates <= 4 samples apart = one event. Width (samples within 10 dB of the peak, first to last) <= 6; extent (first to last candidate) <= 24. One source: the top eigenvalue of the event's own covariance >= 0.8 of its trace. Even: the strongest antenna <= 10 dB over the median one. Broadband (events >= 20 dB): the excess spectrum of 16 samples on the strongest antenna, 11 central bins, geometric / arithmetic mean >= 0.6 (true sparks in the scenes: 1st percentile 0.77). A clipped event keeps its timing, never its samples | `merge_gap`, `max_width`, `max_extent`, `rank1_min`, `balance_max_db`, `flat_min_db`, `flat_min` |
| 3 groups | Sparks <= 2.2 ms apart, a group spanning <= 2.5 ms (US 5,657,244) - **and from the same direction**: a spark joins a group only if \|u^H v\|^2 of its principal vector and the group's is >= 0.7; up to 4 groups gathered at once. Sources whose groups overlap in time (phases 60 degrees apart are 2.8 ms apart) stay apart, and so do two single impulses from two places (dimmers firing 0.7 ms apart, which made 120 two-spark groups a second without it). Clipped sparks / one antenna: by time alone | `group_gap_s`, `group_max_s`, `group_sim_min`, `group_open_max` |
| 4 recurrence | A group of 2+ sparks counts only if, in >= 5 of the last 8 mains cycles, a group (single-spark ones too) sat within 0.4 ms of one cycle earlier - from the same direction (\|v^H v\|^2 >= 0.7). The cycle: the locked mains, else the nominal one. No mains reference (US 5,657,244's own rule) | `rec_tol_s`, `rec_cycles`, `rec_hits_min` |
| 5 mains lock | Every 0.5 s on the recurring groups of the last 3 s (>= 20 of them over >= 1 s): their times folded at twice the mains, Z^2_4 searched over 59.90-60.10 Hz (49.90-50.10) in 2.5 mHz steps, parabola-refined. A pass: p x 81 (the frequencies tried) < 1e-6, each half of the window on its own p < 1e-3, the best NOT at the end of the range (the real peak lies outside it), and within 15 mHz of the last frequency accepted (more the longer since: 15 mHz a step, at most 60 mHz - the grid drifts a few mHz a second, an engine near 120 sparks / s leaps). Locked after 3 passes in a row; lost after 2 failures (a window short of groups after a hold or a jump is excused). Tracked: a continuous phase at the frequency locked; every step the last 0.5 s of groups folded on it against a reference histogram (64 bins per half-cycle) - a shift is nudged half back (a PLL), one of >= 6 bins (0.78 ms) is a JUMP (samples the plugin never got): set right at once, the groups before it dropped from the search. Held (calibration, a guard): the lock is kept, the phase goes on. In step: a recurring group whose fold bin (+-1) holds >= 20 % of the reference's peak. A lock lost for less than 10 s keeps its phase (found again: the same reference, every source in its place); longer, a new reference | `line_hz`, `lock_*`, `jump_bins`, `instep_frac`, `phase_keep_s` |
| 6 structure | Per source, over its last 5 s: sparks a group (median) >= 2 (unless Single-spark sources is On); 90 % of its groups within 30 % of the half-cycle (a dead zone round the zero crossings); not CLOCKWORK - jitter (the second difference of its times one mains cycle apart, MAD, / sqrt 6: free of the lock's own ~60 us phase noise and of drift) < 25 us together with lone sparks or sparks us apart (median gap < 20 us). Dimmers / rectifiers fire to the us (scenes: 1-5 us); gap groups wander (scenes: 105-175 us) | `src_occupancy_max`, `src_single_jitter_us`, `src_tight_us` |
| 7 sources | While locked, each recurring group joins the source whose place in the half-cycle it is within max(0.33 ms, 3 sd of that source's groups, at most 0.67 ms) of AND whose direction it shares (\|v^H v\|^2 >= 0.5, ~35 degrees at 0.41 wavelength; followed slowly while driving) - an established source before a tentative one. Groups no source takes go to a 3 s pool: chained within 0.21 ms in the half-cycle, split by direction, >= 30 of them make a TENTATIVE source. Numbered (CONFIRMED) after `confirm` s (only while locked) when it was there (>= 3 groups) in >= 80 % of its seconds, has >= 10 groups / s and passes stage 6. QUIET after 5 s without groups, BACK at >= 10 / s, forgotten after `keep`. Its place follows its groups slowly (a third a second, only while locked: a phase that ran blind misplaces them). A tentative source within 0.33 ms of another, from the same direction (>= 0.8), is merged into it. Held seconds count neither way; held, nobody goes quiet or is dropped. A phase jump throws out the groups placed since it happened and any tentative source made only of them. A new phase reference: every source is placed again by its direction (>= 0.8) from its next 10 groups | `confirm_s`, `src_*`, `pool_s` |
| 8 report | Every group of a numbered source: a talker packet `srcN` with its own covariance (its sparks' unclipped samples, every antenna) + `valid()` - the details under M4 below. Focus: one source only | `report()` in decoder.cpp |
| comb (M6) | Hot 10 us bins: the strongest sample's power averaged over the antennas, each over its own floor, >= 10 dB (13 dB with one antenna); held samples never count; more than 10 hot bins in a row (100 us: a carrier keying up, a hum clipping at its peaks, a long burst - not sparks) are dropped whole (a TDMA carrier every 60 ms against the chunks' own floors made a comb at 8 x 16.67 - 73.24 = 60.09 Hz without it). Binned at 0.1 ms; every 0.5 s the last 3 s: Z^2_10 over the hot bins at 10 harmonics of the mains FUNDAMENTAL (one polarity counts too), searched over 59.90-60.10 Hz (49.90-50.10) in 5 mHz steps, parabola-refined, against the largest Z^2_10 over four bands as wide off the mains (x 1.022 / 1.045 / 1.068 / 1.092: no harmonic up to the 10th lands on the mains' - hot bins come in bursts, so chance is measured, not assumed). A pass: >= 4 x that, >= 60, >= 30 hot bins, the best not within 10 mHz of the range's end, not SOLID; heard after 2 passes in a row within 20 mHz, gone after 4 failures; held: nothing changes. Folded over one cycle at the frequency found (64 bins): the bins clearly over the median bin are where it fires - 1 or 2 halves of the cycle (the far half >= 25 % of the near one); its widest run of them <= 0.6 ms = at one instant (DEVICE-LIKE: a dimmer, a rectifier, a power supply, an engine held at 120 sparks / s), else ARC-LIKE; more than 30 % of their 10 us bins hot = SOLID (an arc at 50 ft: 3-4 %). A fact, events and the Status line only: no source, no bearing (yet) | `comb_*` |
| 9 consistency | Per numbered source, every second. HALVES: its groups' places in the whole cycle fall near c or c + 1/2; \|a - b\| / (a + b) > 0.8 = one polarity. MIXED: lambda2 / lambda1 of the sum of its groups' direction outer products over 3 s >= 0.08 for 3 s in a row (single sources in the scenes: <= 0.010, one driving past included) - an event, a flag; then a SPLIT by spherical 2-means started from the mean direction +- the spread: both parts >= 25 % of its groups, \|c0^H c1\|^2 < 0.85, and both present in >= 50 % of its half-second bins (a bearing that swung while driving shows one then the other: no split); the part nearer its own direction keeps its number, the other a new one, and the old talker is forgotten (its bearing so far mixed two places). Groups go to the source of the closer direction when two share a place. CYCLING: 3+ quiet stretches, on and off times each varying < 35 % (sd / mean) - the times as heard: the lock comes back ~3 s after the source does, so "on" reads short. SIGNATURE: a retune keeps the numbered sources' (sparks a group, span, halves) at the old frequency; a newly numbered source matching exactly one of another frequency (+-1 spark, span x 0.6-1.67, the same halves) gets a hint and an event - never the same number (a direction doesn't carry across frequencies; numbers go on counting over a retune). SAME PLACE (M6): a numbered source whose direction matches an earlier-numbered active one (\|v^H v\|^2 >= 0.9) gets "same place as #N" and an event with how far apart they are in the half-cycle - two gaps on one pole (or one gap firing twice), one place to find; two poles in a line from the array look alike too | `mixed_min`, `split_*`, `cycle_cv_max`, `src_same_sim` |

Changes from the plan's stages: the plugin is not told the array's
geometry, so the spatial check is geometry-free (one source, even antennas)
rather than a fit to the array; grouping uses direction as well as time
(the patent's detector had one antenna); the calibration hold needs a
broadband rise; the recurrence's predecessor must come from the same
direction; the lock needs its frequency inside the range, steady, three
times in a row; **a source is split by direction** (the plan kept bearing
out of the fingerprint entirely - here direction only keeps two sources on
one phase at two places apart, it never joins anything, and it follows a
moving bearing); stage 6's "fires at one instant" test is the cycle-to-cycle
jitter (the lock's own phase noise hid it) and also refuses multi-spark
clockwork (an engine held at 1800 rpm: my inference, not from the
research); the fingerprint is the place in the half-cycle, the direction
and these statistics - not the plan's DBSCAN over every feature (simpler,
and it separated every scene); stage 9's bearing checks (spread against a
moving vehicle's heading) can't run in the plugin, which never sees a
bearing - the direction spread (mixed) stands in; a coherent reflection
(re-radiating hardware) is one wavefront and can't be told from the
directions alone; day-only / night-only flags are not built (they need hours
of a wall clock: M6).

## M6: the field recordings (2026-12-02)

Four 30 s IQ recordings (Full band: every antenna, 2.4 MHz at 325.022 MHz,
gain 29.7 dB) at one arcing pole, the five antennas on a truck - its
aluminium roof left no array geometry, so the bearings mean nothing, but
the antennas' different patterns still tell directions apart. Replayed with
the settings used there (Spark threshold 10, Confirm after 10 s; the first
5 s are the start-up guard):

| Recording | Spark stages (M1-M5) | The comb (M6) |
|---|---|---|
| ~500 ft | 393 sparks / s, nothing recurring, no lock, no source | arc-like (one half of the cycle, 3.6 ms, 59.98 Hz) from 6.5 s, 10-30 x chance |
| ~50 ft | lock 60.010 Hz at 7.6 s; sources #1 and #2 at 18 s ("same place") | arc-like (both halves, 3.5-3.9 ms), up to 214 x |
| truck: engine off, on at ~3 s, driving off from ~15 s | lock 59.987 Hz at 7.6 s; #1 and #2 at 18 s; both MIXED and split (#3, #4) as the truck drove off | arc-like, up to 224 x |
| driving up from ~500 ft | lock 59.997 Hz at 8.1 s; #1 and #2 at 19 s | arc-like from 6.0 s (16 x), 199 x at the end |

What they showed:

- **The comb hears what the spark stages can't.** At 500 ft single sparks
  never cleared the threshold on 3 of 5 antennas (most of the 393 / s were
  other impulses, spread evenly over the cycle), but the mains comb in the
  antennas' averaged power stood 10-30 times over chance in every window.
- **One pole, two spark populations.** Its groups' middles fell in two
  clusters 2.4 ms apart in the half-cycle (1.2-2.3 and 3.5-5.0 ms, about
  1 ms empty between), from one direction, both polarities each, and firing
  in the same half-cycle more often than chance (63 % of the half-cycles
  with either): two gaps on one piece of hardware, or one gap firing twice.
  Hence the SAME PLACE flag rather than a merge. Their sparks overlap in
  time (a group spans 1.6-2.4 ms), so the sparks' own fold looks like one
  5 ms window - the groups' middles are what separate them.
- **Real gap groups:** 6-7 sparks, 1.5-2.4 ms, cycle-to-cycle jitter
  30-155 us, every half-cycle (100 % duty); the scenes' groups are
  narrower (0.4-1.6 ms).
- **The receiver's noise is about 1 LSB** rms per I / Q at 29.7 dB (-36 to
  -43 dBFS per antenna); the scenes use 4 LSB.
- **The truck:** a carrier at exactly 324.000 MHz from the ignition (a clock
  harmonic, warming: -0.7 kHz in 26 s) and +2.6-2.8 dB of floor on two
  antennas - neither made a spark, a group or a source. Every source was the
  pole: its direction signature matched by PLACE across the recordings
  (parked at one spot: 0.87-0.99; driving off: 0.15-0.32 against it).
- **No calibration hold** in any recording, and the recorder's calibration
  flag stayed off throughout.
- Not explained: live on the laptop (M5, Windows) beside the pole, ~10 min
  before these, the plugin counted only ~35 sparks / s and nothing recurred;
  the same plugin locks on these recordings, offline and through the
  receiver's own playback (Linux).

**The comb on every scene** (2026-12-03; every other stage's scores
unchanged from M5, line for line):

| Scenes | Mains pulsing |
|---|---|
| every pos_* and mix_* (gap sources: one, three on A / B / C, weak, 50 Hz, drifting with drops, jumps, cycling, moving, at one phase in two places, beside calibration noise / an idling V8) | ARC-LIKE, 1.0-1.8 ms (the scenes' groups are narrower than the field's 3-4 ms), 116-648 x chance |
| neg_dimmer, neg_rectifier, neg_single_regular (a dimmer and a rectifier, single sparks on), neg_ignition_steady (an engine held at 120.00 sparks / s), neg_hum_clip | DEVICE-LIKE: at one instant (0.3-0.5 ms) in both halves, 188-260 x |
| neg_noise, neg_calibration, neg_fence, neg_ignition (a V8 wandering 1 %) | not heard (at most 1 pass, never heard) |
| neg_bursts (ADS-B-like + TDMA every 60 ms) | not heard - before the run-length rule, heard in 14 of 20 evaluations at 60.09 Hz |
| The field recordings | ARC-LIKE, 3.1-3.9 ms (above); the 500 ft one heard 1.5 s after the start-up guard |

End to end (the test receiver on this PC, the 500 ft recording through the
receiver's own playback): Status "listening - mains-locked pulsing heard,
its sparks too weak yet to count one by one", Mains pulsing "arc-like:
spread over 2.9-3.6 ms in one half of the cycle, 59.98 Hz, 12-26 x chance".
The comb costs about 1 % of a core (Load 6-9 % on the field recordings).

## Tools (`tools/`)

- `powerline_gen.py SCENE.json OUT.cu8` - 5-antenna UCA recordings of gap
  sources and look-alikes, OUT.json (the sidecar) + OUT.truth.json (every
  spark / group / event). Its docstring lists the scene format.
- `powerline_check.py OUT.cu8` - the generator's own test: the recording
  holds what its truth says.
- `powerline_score.py OUT.cu8 OUT.dump` - the plugin's detections
  (`POWERLINE_DUMP=OUT.dump decoder --file OUT.cu8 --channels 5`) against
  the truth.
- `scenes/` - `pos_*` (gap sources: one; three on phases A / B / C with one
  single-polarity; a weak one; one with a drifting mains and dropped
  stretches), `neg_*` (noise, dimmers at 90 and 45 degrees, a rectifier,
  ignition, a fence, ADS-B-like and TDMA bursts, a hummy carrier that clips,
  calibration noise, an engine held at exactly 120 sparks / s),
  `mix_source_calibration`, `mix_source_ignition` (a source beside an idling
  V8), `pos_50hz` (`decoder_opts`: line=50), `pos_jumps` (drops of 0.36,
  1.32 and 0.50 half-cycles), `pos_same_phase` (two sources on one phase at
  60 and 200 degrees), `pos_cycling` (a source off from 14 to 20 s),
  `neg_single_regular` (a dimmer and a rectifier with Single-spark sources
  On), `mix_close_pair` (two sources on one phase 25 degrees apart: merged by
  stage 7, split by stage 9), `pos_cycles` (on 8 s / off 7 s), `pos_moving`
  (a source whose bearing turns 4 degrees a second). A gap source's
  `bearing_dps` moves it. A scene's `decoder_opts` are passed as `--opt key=value` (most use
  confirm=5 to stay short).

5 antennas at 2.4 MHz are 24 MB/s as cu8: generate a scene, run it, delete
it.

## Tests

**M0 (2026-12-01, this PC):** `powerline_check.py` on every scene: all
checks pass - the floor (4.03 LSB for 4.0), the strong sparks at their level
and from their bearing (median error 0.0 degrees, fit 0.99), 116-118 groups
/ s (120 less the misses; 59 for the single-polarity source), each
polarity's groups within 0.03 ms of the scene's place in the mains cycle -
through a drifting mains (+20 mHz offset, sigma 30 mHz) and three dropped
stretches too; dimmers and the rectifier one event per half-cycle at their
firing angle; ignition at its rate and not in step with the mains; the fence
about once a second; the hummy carrier clipping at its hum peaks (120 Hz
clustering > 0.8); calibration noise +24.4 dB on every antenna, coherence
0.997.

**M1 (2026-12-01, this PC: the plugin built in the Linux build image,
`decoder --file SCENE.cu8 --channels 5`, `powerline_score.py`).** The first
5 s of every run are held (the start-up guard); held stretches are left out.

| Scene | Result |
|---|---|
| pos_one (20 dB +- 3) | true sparks passed: 13-16 dB 90 %, 16-20 dB 99.7 %, >= 20 dB 99.9 %; groups of 2+ found 99.4 %, with 2+ sparks 95.4 %; no spark of another source |
| pos_three (A / B / C on three phases, 60 / 200 / 300 degrees) | sparks >= 16 dB 99.7-100 %; groups with 2+ sparks: A 94.8 %, B (one polarity) 99.0 %, C (16 dB, 2 sparks a group) 76.3 %; A's one-spark groups no longer merge with B's (before direction grouping 69 % did) |
| pos_weak (13 dB +- 3) | 13-16 dB 85 %, 16-20 dB 99.8 %; groups with 2+ sparks 56.5 % |
| pos_drift_drops | sparks >= 16 dB 99.6-99.9 %, groups with 2+ sparks 98.7 % |
| mix_source_calibration | 2 calibration holds; 0 sparks inside the noise bursts; the source as in pos_one outside them |
| neg_noise (30 s) | 0 candidates, 0 sparks |
| neg_calibration | 3 holds, 0 sparks |
| neg_hum_clip | 0 sparks (36 % of samples clipped: the Clipping fact) |
| neg_dimmer (90 / 45 degrees, two directions) | 233 sparks / s pass (single impulses) - in 0 groups of 2+ (119 / s before direction grouping: the two fire 0.7 ms apart) |
| neg_rectifier | 31 sparks / s pass, 0 groups of 2+ (most rings rejected as wide / narrowband) |
| neg_ignition | 223 sparks / s pass, 41 groups of 2+ / s (restrikes): for stages 4-5 (not in step with the mains) |
| neg_fence | 5.6 sparks / s, 0.9 groups of 2+ / s: for stages 4-5 |
| neg_bursts (ADS-B-like + TDMA) | 0 calibration holds (12 before the spectral test, 249 before that); 19.5 sparks / s, 4.4 groups of 2+ / s: for stages 4-5. The TDMA carrier keying up mid-chunk drops that chunk and the one before (> 3 % candidates): ~40 % of the time is lost while it transmits - a carrier notch (deferred to real data) would keep it |

Broadband flatness of strong true sparks: 1st percentile 0.77, 5th 0.83
(threshold 0.6). The plugin's own load ("Load" fact): 4.6-9.3 % of a core
of this PC at 2.4 MHz x 5 antennas.

**M2 (2026-12-01, this PC, as M1; 17 scenes).** The lock is evaluated every
0.5 s; "in step" counts the true groups after the first lock.

| Scene | Lock | Groups |
|---|---|---|
| pos_one | after 2.6 s (after the 5 s guard), then locked 100 %; frequency error median 0.63 mHz, max 3.2 mHz | 2+ groups recurring 91 %, recurring and in step 87 % |
| pos_three | 2.6 s, 100 %; 0.60 / 2.3 mHz | A 91 / 86 %, B 85 / 78 %, C 76 / 73 % |
| pos_weak (13 dB) | 2.6 s, 100 %; 0.82 / 2.6 mHz | 40 / 38 % (only 57 % of its groups are found with 2+ sparks) |
| pos_50hz (line=50) | 2.6 s, 100 % at 50.000 Hz; 0.50 / 3.3 mHz | 86 / 82 % |
| pos_drift_drops (+20 mHz, sigma 30 mHz, tau 5 s; drops of 6.01, 24.02, 0.60 half-cycles) | 2.6 s, 100 %; 3.3 / 8.9 mHz; one jump found (+3.38 ms: the 0.60 half-cycle drop), none for the two whole-cycle drops | 91 / 80 % |
| pos_jumps (drops of 0.36, 1.32, 0.50 half-cycles) | 2.6 s, 100 %; 1.8 / 4.0 mHz; all three jumps found (-3.13, -2.74, +4.04 ms) | 89 / 71 % |
| mix_source_calibration | 5.6 s (a calibration in the way), 100 % - kept through the second 2 s calibration (before the hold rule: 67 %); a 0.91 ms phase slip after it (the grid moved 30 mHz while the phase ran on blind) found and set right | 88 / 62 % |
| mix_source_ignition | 2.6 s, 100 %; 0.80 / 2.5 mHz | 81 / 76 %; the V8's groups: 9.6 recurring / s, **0 in step** |
| neg_noise, neg_calibration, neg_dimmer, neg_rectifier, neg_fence, neg_bursts, neg_hum_clip | never locked (p x trials 1: nothing recurring) | 0 recurring |
| neg_ignition (V8 at 120 / s, 1 % wander; a car passing) | never locked - before the edge / steadiness / three-in-a-row rules it locked in 7 of 20 evaluations (p down to 3e-39, at 59.900 Hz: the end of the range) | 8.9 recurring / s, 0 in step |
| neg_ignition_steady (an engine held at 120.00 sparks / s, 0.02 % wander) | **locks** (21 of 26) at 59.98 Hz | 38 in step / s |

The engine held at 120.00 sparks / s passes stages 4-5; M3's stage 6
refuses it (below).

**M3 (2026-12-01, this PC, as M1; 20 scenes, confirm 5 s unless said).**
"Pure" = of the groups under a number, the share from its true source
(matched by spark, so two sources firing at the same instant are told
apart); "complete" = of a true source's recurring groups after it was
numbered, the share under its number.

| Scene | Sources numbered | Pure / complete |
|---|---|---|
| pos_one | 1, at 13.0 s (5 s guard + 2.6 s lock + ~0.5 s pool + 5 s) | 100 % / 100 % |
| pos_three (confirm 10 s) | 3, at 18.0 s: A -> #1, C -> #2, B (one polarity) -> #3 | 100 % each / 99.2, 99.1, 98.9 % |
| pos_same_phase (one phase, 60 and 200 degrees) | 2 | 99.9 % each / 99.3, 99.1 % |
| pos_weak (13 dB) | 1 | 100 % / 99.7 % |
| pos_50hz | 1 | 100 % / 100 % |
| pos_drift_drops | 1 | 100 % / 93.5 % |
| pos_jumps | 1 | 100 % / 86.2 % (the 0.5 s before each of three jumps is caught) |
| pos_cycling (off 14-20 s) | 1: quiet at 20 s, BACK as #1 at 24 s (before the fixes: a second number for it) | 100 % / 75 % (no lock while it was away and until it locks again) |
| mix_source_calibration | 1, at 16 s (calibration seconds don't count against it; before: never) | 100 % / 95.1 % |
| mix_source_ignition | 1 (the V8: none) | 100 % / 100 % |
| neg_noise, neg_calibration, neg_dimmer, neg_rectifier, neg_fence, neg_bursts, neg_hum_clip, neg_ignition | 0 (no lock) | - |
| neg_single_regular (Single-spark sources On: a dimmer, a rectifier - the lock does lock on them) | **0**: clockwork, jitter 5 / 1 us (before the jitter test: 2 numbered - the spread round the lock showed ~66 us for both) | - |
| neg_ignition_steady (an engine held at 120.00 / s) | **0**: clockwork, jitter 1 us, sparks us apart (before the rule: numbered, flagged "restrikes?") | - |

Gap sources' jitter in the scenes: 105-175 us; the plugin's load: 4.5-6.9 %
of a core.

Known limits: the clockwork test is my inference (a real gap's groups
wandering by ~100 us is what the scenes assume; the research has one
handbook snippet calling a group's first impulse "very stable") - real
recordings must confirm it, and a real source refused as clockwork would
show in the T dump lines' `why`. A carrier keying on and off (M1) costs
time. Same-phase sources from one direction (two poles in a line, seen end
on) stay one source until M5's mixed-source check.

**M4 (2026-12-01, this PC).** Stage 8: every group of a numbered source
(confirmed, placed) goes to the DoA as a talker packet `srcN` ("Power-line
source N" - the key of its table row, so a click on the row selects it in
the DF panel; its plot's marker names it too) carrying its OWN covariance:
the sum of x x^H over its sparks' unclipped samples on every antenna (the
samples above 10 dB, nothing between the sparks), start / end = its first
spark - 1 to its last + 2 samples (the weight it gets in the Digital
squelch's average), avg 2 s, kept as long as the source is listed; and
`valid()` (no span: the packet holds the samples) for the Digital squelch.
A forgotten source is taken out of the DF panel (`talker_forget`). Not
from a clipped spark, a source being placed again, or one antenna.

| Test | Result |
|---|---|
| Offline, every scene (`decoder --file --channels 5 --uca 0.3188`, the plugin's covariance "by code") | every numbered source within 0.1 degrees of its true bearing: pos_one 60.0, pos_three 60.0 / 299.9 / 200.0, pos_same_phase 60.0 / 200.0 (one phase, two places), pos_weak 139.9, pos_50hz 100.0, pos_drift_drops 330.0, pos_jumps 59.9, pos_cycling 249.9, mix_source_calibration 60.0, mix_source_ignition 59.9 (no talker for the V8). Every negative scene: no talker, VALID FRAMES 0 |
| End to end: the stock receiver image (krakensdr:local) with this plugin copied in, its debug playback of the scenes (10-18 s, looped, real time), read over its WebSocket and its AI assistant's `get_bearings` | `powerline-three` (the catalogue entry below): talkers at 60.0 / 300.0 / 200.0 in the DF panel, ~230 packets / s, 99 % taken. `powerline-one` with the Digital squelch: talker 60.0, **the VFO's own bearing 60.2** (confidence 1.0). `powerline-cal` (calibration noise bursts, Digital squelch): "holding: calibration noise", **no packet during a burst or its 1 s guard** (the DoA's packet count flat), the mains lock kept, talker 60.0, VFO 59.9. Plugin 8 % of a core of this PC in the receiver |

With several sources the VFO's own bearing (Digital squelch) is one
estimate over all their sparks together - the three-source playback read
199.2 - so read each source's bearing in the DF panel, or use Focus (M5).

**Debug playback:** `tools/testsignals.json` - `powerline-three` (three
sources on three phases, 10 s looped, Confirm after 5, Digital squelch on):
Setup -> Debug Playback -> Generate, then Play; the plugin's tools make the
recording (`powerline_gen.py`, numpy + scipy as for the other entries).

**M5 (2026-12-01, this PC).** Offline on all 23 scenes (as M4): every
earlier result unchanged (every numbered source 99.9-100 % pure, within 0.1
degrees; nothing in any negative scene); HALVES "one" for pos_three's
one-polarity source (1.00), "both" for every other (0.01-0.35); MIXED max
0.001-0.005 for single sources, 0.010 for the one driving past (no flag, not
split - one source, 99.9 % of its groups).

| Test | Result |
|---|---|
| mix_close_pair offline | merged by stage 7 (72.4 degrees, between them), MIXED (0.117) at 15 s and SPLIT the same second: #2 98.9 % pure at 84.9; #1's groups after the split 98.5 % from the 60-degree one |
| mix_close_pair end to end (debug playback) | the DF panel after the split: **85 and 60 degrees** (the forgotten talker started again; the offline sum over every packet still read 62.8 for #1) |
| pos_cycles | CYCLING at 55 s: "on ~5 s, off ~10 s" (the scene: 8 / 7 - heard ~3 s late by the lock); pos_cycling's single gap: no flag |
| A retune (`tools/digi_test` - the real decoder engine - `--retune 20:150e6`, one source) | Source 1 at 325 MHz; after the retune "Starting afresh", Source 2 confirmed and "**has the signature of Source 1 heard at 325.000 MHz** - perhaps the same hardware: compare their bearings"; its row's flag says so; the Focus list = the sources there |
| Focus end to end (powerline-three) | the VFO's own bearing with all three: 198.6 (meaningless, as said); `focus:2` (the 300-degree source): **300.5** |

The debug playback restarts the plugin process at every Play, so a playback
can't test the retune - hence digi_test (built from the receiver's own
sources, `tools/digi_test.cpp`'s header).

Windows: the five sources compile with MinGW-w64 GCC 12 (`-fsyntax-only`, the
plugins Makefile's Windows flags, `-Wall -Wextra`) without a warning. M5 ran
on the field laptop (Windows, `build_windows.bat`); M6 not yet.

Not covered yet: the array in the field (bearings against the pole), M6 on
a live receiver, the receiver's own calibration flag reaching the plugin
(the playback never sets it - the plugin's own noise-burst test is what
held it here), day / night flags.
