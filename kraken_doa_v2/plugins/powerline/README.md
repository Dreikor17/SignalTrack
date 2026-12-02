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

**Status: M1 - spark detection only.** It finds sparks and groups them; it
does not yet confirm sources, name them or give bearings, and it never calls
`valid()`. The milestones (M0 test scenes .. M6 live beside a Radar
Engineers M330) and the reasoning behind every stage are in the build plan
and the research report it rests on (kept outside the repository).

## Use

- A VFO with this decoder, tuned where gap noise is strong and other noise
  rare - 325 MHz is where an M330 works (the decoder locks the VFO on its
  tuner's whole 2.4 MHz).
- Coherent mode with DoA on gives it every antenna (`process_multi`);
  otherwise it works on antenna 0 (the Mode fact says which).
- Fixed RF gain, AGC off; the Clipping fact says when to turn it down.
- Option: **Spark threshold** (dB over the floor of the strongest antenna,
  default 13).

Facts: Mode, Noise floor (dBFS), Status (listening / holding), Sparks per
second (and the candidate events they came from), Groups per second (2+
sparks / single), Rejected per second by check, Clipping (% of samples),
Calibration holds.

## Stages built (M1)

All counted in the plugin's own sample clock; processed in chunks of 2^15
samples (13.65 ms), handed on one chunk late (a calibration that starts in
a chunk's tail drops that chunk too).

| Stage | What | Starting values |
|---|---|---|
| 0 hygiene | Floor per antenna = median of 64-sample means over the chunk. Calibration hold: the floor >= 6 dB over its baseline (median of the last 16 chunk floors) on >= 80 % of the antennas AND antenna 0's spectrum (64 bins) up >= 3 dB in >= 75 % of its central bins - the noise source fills the band, a carrier keying up nearby (TDMA) doesn't and is no reason to go deaf - held until it is back within 3 dB, + 1 s; a floor that FELL the same way = we started inside one: a new baseline. Held 5 s after every start / reset (a retune). A chunk with > 3 % candidate samples (a broadband burst) is dropped with the chunk before. Clipped = \|I\| or \|Q\| >= 0.96 or \|x\| >= 1.3 (full scale 1.0) | `Params` in `spark.hpp` |
| 1 candidates | >= 3 of 5 antennas (60 %) >= 10 dB over their floor and one >= the threshold (13 dB); 1 / 2 antennas: all of them | `sens_db`, `low_db`; the report's 5-antenna sum >= 30.6 behind `use_sum` |
| 2 checks | Candidates <= 4 samples apart = one event. Width (samples within 10 dB of the peak, first to last) <= 6; extent (first to last candidate) <= 24. One source: the top eigenvalue of the event's own covariance >= 0.8 of its trace. Even: the strongest antenna <= 10 dB over the median one. Broadband (events >= 20 dB): the excess spectrum of 16 samples on the strongest antenna, 11 central bins, geometric / arithmetic mean >= 0.6 (true sparks in the scenes: 1st percentile 0.77). A clipped event keeps its timing, never its samples | `merge_gap`, `max_width`, `max_extent`, `rank1_min`, `balance_max_db`, `flat_min_db`, `flat_min` |
| 3 groups | Sparks <= 2.2 ms apart, a group spanning <= 2.5 ms (US 5,657,244) - **and from the same direction**: a spark joins a group only if \|u^H v\|^2 of its principal vector and the group's is >= 0.7; up to 4 groups gathered at once. Sources whose groups overlap in time (phases 60 degrees apart are 2.8 ms apart) stay apart, and so do two single impulses from two places (dimmers firing 0.7 ms apart, which made 120 two-spark groups a second without it). Clipped sparks / one antenna: by time alone | `group_gap_s`, `group_max_s`, `group_sim_min`, `group_open_max` |

Changes from the plan's stages: the plugin is not told the array's
geometry, so the spatial check is geometry-free (one source, even antennas)
rather than a fit to the array; grouping uses direction as well as time
(the patent's detector had one antenna); the calibration hold needs a
broadband rise.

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
  calibration noise), `mix_source_calibration`.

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

Not covered yet: real recordings, a live receiver, Windows.
