# Typing a frequency: the top bar, and a VFO outside the band

Added in the Dreikor17 fork of the suite (2026-11-29), not part of the
KrakenRF original. From the first field test on a Windows laptop: "I hit the
edit icon in the D0 VFO to type in a frequency ... hit enter and it never
saved. I had to tune with the Frequency at the top. That has no type in
feature."

Files: `kraken_doa.html` only - the markup in `#tb-freq`, its CSS next to
`.freq-selector`, the "FREQ TYPE-IN" script block after `initFreqSelector`,
and a branch at the top of `handleActualFreqInput`.

## The top bar

- A ✎ button (`#freq-type-ed`) after the digits swaps in a text box
  (`#freq-type`, `#tb-freq.typing`), as wide as the digits so the rest of
  the bar doesn't move. Enter or leaving the box tunes; Escape keeps the old
  frequency; text that isn't a number, or the same frequency, sends nothing.
  A comma is taken as the decimal point.
- `tuneCentreTo(mhz)` is the digits' own path (`changeFreqDigit`): clamped
  to `FREQ_MIN` .. `FREQ_MAX`, rounded to 1 kHz, shown at once with the echo
  held off 500 ms (`freqUserChanging`), the VFO cards refreshed, then
  `sendFreqChange` (FREQ, or WIDEBAND_FREQ in wideband scan mode, and the
  Windows retune hold).
- Hidden in independent and sweep mode with the rest of `#tb-freq`; it stays
  in the top bar on a phone (not in `MOBILE_RELOCATIONS`).

## A VFO typed outside the band the receiver takes in

Upstream clamps a typed VFO frequency to the edge of the band the receiver
takes in ("the receiver isn't retuned"), so typing 462.550 with the receiver
on 100 MHz put the VFO on 100.84 - on a live receiver that read as "it never
saved". Now, in coherent mode, a frequency beyond the VFO's reach (more than
`maxOffsetHz` from the centre) retunes the receiver: `tuneCentreTo` to the
typed frequency (rounded to 1 kHz) and the VFO to the rest of it
(462.5625 -> centre 462.563, VFO -0.5 kHz = 462.5625 exactly). The other
VFOs keep their offsets, as with any retune. Inside the band nothing
changed; in wideband scan mode and outside the receiver's range the old
clamp stays.

## Tests (2026-11-29, this PC: the page served over plain HTTP, a stub for the socket)

- Top bar, real mouse and keys: ✎, "910.525", Enter -> `FREQ:910.525`, the
  digits 910.525, the box gone, the template note following; Escape ->
  nothing sent, the old frequency; "abc" + Enter -> nothing sent; box width
  274 px = the digits' 274 px, the station badge whole.
- VFO: typed 146.520 with the centre on 462.55 -> `FREQ:146.520`,
  `SET_DECIMATOR_FREQ:0:0`; 146.600 then (inside) -> `SET_DECIMATOR_FREQ:0:80`
  only; 462.5625 from 146.6 -> `FREQ:462.563`, `SET_DECIMATOR_FREQ:0:-0.5`.
- Not tested: a real receiver retuning (heimdall on the laptop), wideband
  scan mode, the phone layout.
