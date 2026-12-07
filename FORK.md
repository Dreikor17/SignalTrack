# SignalTrack

*Software for a five-channel coherent receiver whose name this fork may no
longer carry.*

## Why the name changed

This fork was published as `krakensdr_suite`, the same name as the original.
On 2026-12-06 KrakenRF released version 1.1 of the KrakenSDR Source Available
Licence, which covers `kraken_doa_v2/`. Section 3(e) now requires a modified
version to have a name of its own, one that "must not contain 'Kraken',
'KrakenSDR' or 'KrakenRF'". Version 1.0 had no such rule. Version 1.1 also
states that it applies to earlier commits as well, so keeping the old name
was not an option.

Section 14 makes the stakes concrete: any dispute over the licence is to be
"brought only in the state or federal courts located in Wyoming". Had this
fork kept its name, KrakenRF could have sued me there, and could also seek an
injunction in a court near me.

How I feel about it: I respect KrakenRF's right to protect its trademark, and
this fork still says plainly where the software comes from. But I am
disappointed. This is a personal, non-commercial fork whose additions (and
bug fixes offered back upstream) exist to make their hardware more useful. A
rule that makes every hobbyist fork rename itself, backed by out-of-state
courts, discourages exactly the community work that helps their product. I
have complied, and I hope they reconsider.

A fork of [krakenrf/krakensdr_suite](https://github.com/krakenrf/krakensdr_suite)
with a few additions. It is not the KrakenRF original and is not made,
endorsed or supported by KrakenRF Inc. Every part keeps its licence
([LICENSE](LICENSE)); `kraken_doa_v2/` is under the KrakenSDR Source Available
Licence - free for personal and hobbyist use only.

`main` here is KrakenRF's `main` with the additions below merged on top (never
rebased), so a receiver cloned from this fork updates from the page (Setup
Settings -> Update) as one cloned from KrakenRF does.

Every file changed here says so where it was changed ("Changed in the
Dreikor17 fork" / "added in the Dreikor17 fork"), except fixes meant for
KrakenRF, which are written as their pull request will carry them and listed
under *Fixes for KrakenRF* below.

## Additions

| Since | What | Files | Design |
|---|---|---|---|
| 2026-11-29 | MUSIC DoA: a **Template** switch - the 3D-printed spacing template's slots in a dropdown in place of the Radius box, and the best slot for the highest VFO with a Use button | `kraken_doa_v2/kraken_doa.html`, `kraken_doa_v2/src/settings_store.cpp` | `kraken_doa_v2/docs/dev/array-template.md` |
| 2026-11-29 | **USB GPS on Windows**: with Location = KrakenPi GPS Station Information has Port / Baud (Auto / Auto at every start), Refresh and Connect; Connect runs a GPS bridge with no window (a USB GPS's NMEA served as gpsd on 127.0.0.1:2947) - one attempt, a failure says why; nothing runs at launch (`GPS_CONNECT:`, `GPS_PORTS`; `gps_bridge.log`). "Mobile App" is labelled "not implemented yet" (the receiver takes no position from the phone app). `gps.bat` runs the bridge by hand | `kraken_doa_v2/src/gps_bridge.cpp`, `include/gps_bridge.hpp`, `src/control_handler.cpp`, `src/settings_store.cpp`, `src/message_builders.cpp`, `src/main.cpp`, `Makefile`, `.gitignore`, `kraken_doa.html`; `windows/gps_bridge.ps1`, `windows/package.sh`, `gps.bat`, `WINDOWS.md` | `kraken_doa_v2/docs/dev/gps-bridge.md` |
| 2026-12-01 | **Power-line noise (arcing)** decoder plugin: gap-discharge sparks from bad pole hardware, confirmed by their lock to the mains, numbered as sources - a table row, a one-cycle signature plot and its OWN bearing in the DF panel each (its spark samples alone; the Digital squelch / Focus for the VFO's); mixed / cycling / signature flags. Its own MIT licence. Test scenes, a checker, a scorer and a debug-playback entry (`powerline-three`) in its tools | `kraken_doa_v2/plugins/powerline/` (new), `kraken_doa_v2/CLAUDE.md`, `kraken_doa_v2/docs/dev/README.md` | `kraken_doa_v2/docs/dev/plugin-powerline.md`, `plugins/powerline/README.md` |
| 2026-12-03 | Power-line plugin, M6 from the first field recordings: the **comb** - mains-locked pulsing in the wideband power, heard (arc-like / device-like, where in the cycle) where single sparks are too weak to count (an arc at ~500 ft); a **same place** flag for sources from one direction | `kraken_doa_v2/plugins/powerline/` (`comb.cpp`, `comb.hpp` new) | `kraken_doa_v2/docs/dev/plugin-powerline.md`, `plugins/powerline/README.md` (M6) |

## Fixes for KrakenRF

Bugs found in KrakenRF's code, fixed on a branch of their `main` (for a pull
request to krakenrf/krakensdr_suite) and merged here meanwhile.

| Since | What | Files | Branch | Pull request |
|---|---|---|---|---|
| 2026-11-29 | **DoA plot trails**: `PolarPlot.drawBg()` cleared the bitmap's size under `fit()`'s 250-unit scale, so a plot under 250 px (a narrow pane, DoA + Map "Both") kept old lobes along its right and bottom edges; it clears 250 x 250 now | `kraken_doa_v2/kraken_doa.html`, `kraken_doa_v2/docs/dev/map.md` | `fix/doa-polar-clear` | not opened yet (being tested) |
