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

**Status: M2 - sparks, groups and the mains lock.** It finds sparks, groups
them, keeps the groups that come back every mains cycle and locks onto the
mains they keep step with; it does not yet confirm sources, name them or
give bearings, and it never calls `valid()`. The milestones (M0 test scenes .. M6 live beside a Radar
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
  ones).

Facts: Mode, Noise floor (dBFS), Status (listening / holding), Sparks per
second (and the candidate events they came from), Groups per second (2+
sparks / single), Recurring groups per second (and how many in step with
the lock), Mains (the frequency locked, or the best one and its p-value),
Rejected per second by check, Clipping (% of samples), Calibration holds,
Load (% of a core). Events: the lock found / lost, a phase jump set right,
calibration noise, clipping.

## Stages built (M1, M2)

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
| 5 mains lock | Every 0.5 s on the recurring groups of the last 3 s (>= 20 of them over >= 1 s): their times folded at twice the mains, Z^2_4 searched over 59.90-60.10 Hz (49.90-50.10) in 2.5 mHz steps, parabola-refined. A pass: p x 81 (the frequencies tried) < 1e-6, each half of the window on its own p < 1e-3, the best NOT at the end of the range (the real peak lies outside it), and within 15 mHz of the last frequency accepted (more the longer since: 15 mHz a step, at most 60 mHz - the grid drifts a few mHz a second, an engine near 120 sparks / s leaps). Locked after 3 passes in a row; lost after 2 failures (a window short of groups after a hold or a jump is excused). Tracked: a continuous phase at the frequency locked; every step the last 0.5 s of groups folded on it against a reference histogram (64 bins per half-cycle) - a shift is nudged half back (a PLL), one of >= 6 bins (0.78 ms) is a JUMP (samples the plugin never got): set right at once, the groups before it dropped from the search. Held (calibration, a guard): the lock is kept, the phase goes on. In step: a recurring group whose fold bin (+-1) holds >= 20 % of the reference's peak | `line_hz`, `lock_*`, `jump_bins`, `instep_frac` |

Changes from the plan's stages: the plugin is not told the array's
geometry, so the spatial check is geometry-free (one source, even antennas)
rather than a fit to the array; grouping uses direction as well as time
(the patent's detector had one antenna); the calibration hold needs a
broadband rise; the recurrence's predecessor must come from the same
direction; the lock needs its frequency inside the range, steady, three
times in a row.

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
  1.32 and 0.50 half-cycles).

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

Known limits: an impulsive source held steadily at twice the mains (+-0.1
Hz) - an engine at 1800 rpm held to 0.02 % - passes stages 4-5; stage 6's
structure, stage 7's fingerprint and stage 9's consistency (and the bearing)
are what can still refuse it. A carrier keying on and off (M1) costs time.

Not covered yet: real recordings, a live receiver, Windows.
