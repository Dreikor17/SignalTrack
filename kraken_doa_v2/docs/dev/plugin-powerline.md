# Power-line noise (arcing) plugin

Added in the Dreikor17 fork of krakensdr_suite (2026-12-01), not part of the
KrakenRF original. The plugin is under its own MIT licence
(`plugins/powerline/LICENSE`: the plugin SDK + pffft only, no `lib/`). Its
README (`plugins/powerline/README.md`) holds every stage's numbers and every
test; this file is the map.

**Power-line noise (`plugins/powerline/`):**
- What: gap discharges on loose or floating pole hardware - nanosecond
  sparks, in groups under ~2 ms near each voltage peak, 120 groups / s (60
  on one polarity), locked to the mains - found, confirmed by that pattern,
  numbered as SOURCES, each one a talker with its own bearing from its spark
  samples alone. Silent (no talker, no `valid()`) until a source is
  confirmed. `sample_rate` = `min_vfo_rate` = 2.4 MHz, `lock_vfo`,
  `multichannel` (bearings need coherent mode with DoA on; antenna 0
  otherwise: sources, no bearings), `manual_only`, `talkers`,
  `squelch_hold_s` 0.35. Where: 325 MHz is where a Radar Engineers M330
  works; the 3D-printed template's 400 MHz slot is 0.41 wavelength there
- `spark.cpp` (stages 0-3): per 2^15-sample chunk (13.65 ms, handed on one
  chunk late) each antenna's floor (median of 64-sample means); a
  CALIBRATION hold (the floor up >= 6 dB on >= 80 % of the antennas AND
  antenna 0's median 64-bin spectrum up >= 3 dB in >= 75 % of its central
  bins - the noise source fills the band, a TDMA carrier doesn't) + 1 s, 5
  s after every start / reset; candidates (>= 3 of 5 antennas >= 10 dB, one
  >= 13); events (width, extent, one source = rank-1 share of its own
  covariance, even antennas, broadband flatness >= 0.6 on strong ones;
  clipped: timing only); GROUPS by time (<= 2.2 ms, US 5,657,244) AND
  direction (principal vectors |u^H v|^2 >= 0.7, up to 4 at once)
- `lock.cpp` (stages 4-5): RECURRENCE (a group one cycle back within 0.4 ms
  from the same direction in >= 5 of 8 cycles); MAINS LOCK every 0.5 s on 3
  s of recurring groups: Z^2_4 at twice the mains over 59.90-60.10 Hz (or
  50), p x 81 < 1e-6, both halves < 1e-3, not at the range's end, steady
  (15 mHz a step, more with time), 3 passes in a row; a PLL on the folded
  groups, JUMPS >= 0.78 ms (dropped samples) set right at once (checked
  before the search); kept through holds and 10 s after a loss
- `sources.cpp` (stages 6-7, 9): while locked, groups join a source by
  their place in the half-cycle (0.33 ms / 3 sd) and direction (>= 0.5, a
  split only); a 3 s pool of the rest makes tentative ones; NUMBERED after
  `confirm` s (80 % of its seconds, >= 10 / s, STRUCTURE: 2+ sparks, 90 %
  within 30 % of the half-cycle, not CLOCKWORK = cycle-to-cycle jitter < 25
  us with lone or us-apart sparks - dimmers, rectifiers, an engine held at
  1800 rpm); quiet / back / forgotten. Stage 9: HALVES (both polarities or
  one), MIXED (lambda2 / lambda1 of its groups' directions over 3 s >= 0.08
  for 3 s) and a SPLIT when the two directions are big, apart (< 0.85) and
  there at once (>= 50 % of half-second bins - a bearing swinging while
  driving isn't), CYCLING (3+ quiet stretches with regular on / off times),
  and after a retune a SIGNATURE match against the sources numbered at other
  frequencies (sparks a group +-1, span x 0.6-1.67, halves - a hint in the
  Flags, never the same number); M6: SAME PLACE (a numbered source with an
  earlier-numbered one's direction, >= 0.9: a flag and an event)
- `comb.cpp` (M6): mains-locked pulsing in the wideband power - hot 10 us
  bins (the antennas' mean power over their floors >= 10 dB; runs of more
  than 10 dropped: carriers, hum, long bursts) from the detector, every
  0.5 s on the last 3 s: Z^2_10 at the mains FUNDAMENTAL's harmonics over
  59.90-60.10 Hz against the same over four off-mains bands (>= 4 x, chance
  measured: hot bins come in bursts; not within 10 mHz of the range's end);
  folded over one cycle: halves, the widest active run - ARC-LIKE, or
  DEVICE-LIKE (<= 0.6 ms: at one instant); > 30 % hot = SOLID, not a pass.
  Facts / events / Status only - no source, no bearing from it
- `decoder.cpp` (stage 8 + UI): every group of a numbered, placed source a
  talker packet `srcN` with its OWN covariance (`t.m`, `t.cov`: its sparks'
  unclipped samples of every antenna) + `valid()` (no span); the table
  (Source, State, Groups/s, Sparks/group, Span ms, Phase ms, Jitter us,
  Level dB, Duty, Halves, Flags; key = the talker id), up to 4 one-cycle
  plots (marker = the talker), facts (Mode, Floor, Status, Sparks, Groups,
  Recurring groups, Mains, Mains pulsing, Sources, Rejected, Clipping,
  Calibration holds, Load), events. Options: Spark threshold, Mains 60 / 50, Single-spark
  sources, Confirm after, Keep quiet sources, FOCUS (run-time choices: one
  source only to the DoA - the VFO's own bearing and the heat map follow it;
  a split source's talker is forgotten so its bearing restarts).
  `POWERLINE_DUMP=<file>`: S / G / H / L / T / P (comb) lines for the tools
- Host behaviour that shaped it (2026-12-01, from the code): at 2.4 MHz a
  `valid(start, end)` span needs 2 whole 16-sample chunks of the covariance
  ring (a 3-sample spark can't be one); own-covariance packets feed both the
  talker and the Digital squelch's VFO bearing (`add_packet` ->
  `dig_add_locked`) but skip the calibration gate - hence the plugin's own
  noise-burst test; multichannel plugins get no gap flag (dropped samples
  never reach them: the jump detector); with several sources the VFO's own
  Digital-squelch bearing is one estimate over all of them (use the DF
  panel, or Focus)
- Tools (`plugins/powerline/tools/`): `powerline_gen.py` (5-antenna UCA
  scenes + truth: gap sources, moving ones, phases, polarities, drift, drops,
  dimmers, a rectifier, ignition, a fence, bursts, a clipping carrier,
  calibration noise), `powerline_check.py` (the generator's own test),
  `powerline_score.py` (the plugin's dump + a `--uca` run's talker bearings
  against the truth), `scenes/` (23), `testsignals.json` (debug playback:
  `powerline-three`)
- Tests (2026-12-01, this PC, Linux build image; README Tests): every
  scene offline - every numbered source 99.9-100 % pure and within 0.1
  degrees, no source / talker / valid frame in any negative scene; end to
  end in the stock image (debug playback, WebSocket + the AI assistant's
  `get_bearings`): per-source talkers in the DF panel, the VFO's own
  Digital-squelch bearing from one source's sparks, nothing to the DoA
  during calibration noise. M6 (2026-12-03): four field recordings
  (2026-12-02, 325 MHz, no array: the antennas on a truck) replayed - README
  "M6". Not yet: the array in the field
- Plan / research (outside the repository): the M0-M6 build plan and the
  research report it rests on; M6 = a field recording at poles a Radar
  Engineers M330 confirmed, beside it
