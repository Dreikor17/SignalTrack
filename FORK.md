# Dreikor17/krakensdr_suite

A fork of [krakenrf/krakensdr_suite](https://github.com/krakenrf/krakensdr_suite)
with a few additions. It is not the KrakenRF original and is not made,
endorsed or supported by KrakenRF Inc. Every part keeps its licence
([LICENSE](LICENSE)); `kraken_doa_v2/` is under the KrakenSDR Source Available
Licence - free for personal and hobbyist use only.

`main` here is KrakenRF's `main` with the additions below merged on top (never
rebased), so a receiver cloned from this fork updates from the page (Setup
Settings -> Update) as one cloned from KrakenRF does.

Every file changed here says so where it was changed ("Changed in the
Dreikor17 fork" / "added in the Dreikor17 fork").

## Additions

| Since | What | Files | Design |
|---|---|---|---|
| 2026-11-29 | MUSIC DoA: a **Template** switch - the 3D-printed spacing template's slots in a dropdown in place of the Radius box, and the best slot for the highest VFO with a Use button | `kraken_doa_v2/kraken_doa.html`, `kraken_doa_v2/src/settings_store.cpp` | `kraken_doa_v2/docs/dev/array-template.md` |
| 2026-11-29 | **Type the frequency**: a ✎ in the top bar; a VFO typed outside the band the receiver takes in retunes the receiver (it was clamped to the band's edge) | `kraken_doa_v2/kraken_doa.html` | `kraken_doa_v2/docs/dev/freq-type-in.md` |
| 2026-11-29 | **USB GPS on Windows**: `gps.bat` serves a GPS's NMEA as gpsd on 127.0.0.1:2947; `run.bat` starts it with the stack and `run.bat stop` stops it | `gps.bat`, `windows/gps_bridge.ps1`, `run.bat`, `WINDOWS.md` | `WINDOWS.md` (GPS), the script's header |
