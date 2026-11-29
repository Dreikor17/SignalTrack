# 3D-printed template: slots in place of the Radius box

Added in the Dreikor17 fork of the suite (2026-11-29), not part of the
KrakenRF original. The request: "tick a box indicating the use of the 3d
printed template and switch from the radius number input to a dropdown for
the templates positions. Maybe even the recommended setting based on the VFO
setting."

Files: `kraken_doa.html` (the markup in the MUSIC DoA box's UCA panel `#ucp`,
the "3D-PRINTED TEMPLATE" script block after `updateSpacingFactor`, the
globals `tplOn` / `TPL_MARKS_MHZ` / `TPL_ELEMENTS`, `applyUiSetting`'s
`ARRAY_TEMPLATE` case, a `tplRender()` call where `decimatorInfo` is set) and
`src/settings_store.cpp` (one schema row).

## The template

The KrakenSDR spacing template holds the five magnetic mounts in slots
marked with the highest frequency each one suits. A slot's radius puts
neighbouring antennas of the five-element circle half a wavelength apart at
its mark: chord `2 r sin(pi/5) = c / (2 f)`, so `r = c / (4 f sin(pi/5))`.

| Mark | Radius (`tplRadiusMm`) |
|---|---|
| 1800 MHz | 70.8 mm |
| 1100 MHz | 115.9 mm |
| 800 MHz | 159.3 mm |
| 600 MHz | 212.5 mm |
| 500 MHz | 255.0 mm |
| 450 MHz | 283.3 mm |
| 400 MHz | 318.7 mm |

- Computed from the marks, not measured off a printed template (not done
  yet - a ruler across a slot pair would confirm it). `c` = 299 792 458 m/s
  as in `updateSpacingFactor`, rounded DOWN to 0.1 mm, so the spacing note
  reads 0.4997-0.4999 lambda at a slot's own mark and never shows "Too
  large" there. The same formula with c = 300 000 km/s (an earlier add-on
  for kraken_doa v1) gives values within 0.3 mm; the read-back's 1 mm window
  takes either, and those rounded to the millimetre.
- kraken_doa v1's 0.21 m default was the 600 slot; the suite's default is
  50 mm, which is no slot.

## What the page does

- **Template** (a switch, UCA panel, under the diagram). On: the Radius row
  is hidden and a **Slot** dropdown (1800 ... 400 MHz, each option's title
  its radius) takes its place. Shown only with five antennas
  (`activeNumElements === TPL_ELEMENTS`); with any other count the row is
  hidden and the Radius box is back, the setting kept. Not in the Wideband
  panel (its radius follows the antenna ring).
- **The radius stays the one setting** (`RADIUS:`). Picking a slot writes its
  radius into `#arr` and runs `sar()` - the diagram, the spacing note and
  the debounced `RADIUS:` - exactly as typing it would. The dropdown shows
  the slot READ BACK from the radius (`tplSlotFor`, within 1 mm, which also
  takes a radius typed from a measured template), never a stored slot, so
  the two can't disagree. A radius that is no slot shows as an extra option
  "<radius> mm" (title "Not a slot of the template").
- **Best slot** (the `#tpl-advice` note): the widest slot whose mark is at or
  above the highest VFO frequency (`tplBestFor(tplTopFreq().f)`). Every VFO
  gets its own MUSIC DoA, so the slot must suit all of them; with no VFO the
  centre frequency. Wider spacing gives sharper bearings up to half a
  wavelength; below 400 MHz every slot fits and 400 (the widest) is best;
  above 1800 MHz none fits ("No slot fits ...", red).
  - In the best slot: "Best slot for 462.550 MHz", green.
  - Otherwise "Best for 462.550 MHz: 500 MHz" and a **Use** button: red when
    the slot in use is marked below the frequency (aliased: a bearing can
    point the wrong way), amber when it is narrower than the best (it works,
    with blunter bearings) or the radius is no slot.
  - The title names the VFO (`D<id>`) the frequency comes from.
- **Use never happens by itself.** It sets the best slot's radius, and its
  title says to move the mounts first. A retune only changes the note: only
  the operator at the array knows where the mounts are, and a radius that
  silently followed the frequency would describe mounts that never moved -
  the aliasing warning would go quiet exactly when it is needed. (Learned in
  an earlier add-on for kraken_doa v1, which auto-filled the slot and then
  needed a "pending move" with Done / Undo to stay honest.)
- Refreshed from `updateSpacingFactor()` (the radius, the centre frequency,
  the antenna count, a remote `RADIUS:`, the start) and when a
  `decimator_info` arrives (a VFO moved, added or removed). The dropdown is
  rebuilt only when its options changed and never while it has the focus.

## Fixed after the first field test (2026-11-29)

- **Use did nothing on a live receiver.** `tplRender()` runs on every
  spectrum frame (`specHeaderSync` -> `updateFreqDisplay` ->
  `updateSpacingFactor`), and it rewrote the note's `innerHTML` each time,
  so the Use button was replaced several times a second - between the press
  and the release of a click, which then never fired. The Docker test
  receiver streams no frames, so it worked there. The note is now written
  only when its HTML changed (`setAdv`, the text kept in `data-html`); the
  dropdown already was (`data-opts`). Check: 30 calls a second of
  `updateFreqDisplay`, the button the same element across frames, a mouse
  click on Use sets the radius and sends `RADIUS:`.
- **"50 mm" in the dropdown read as a choice.** A radius that is no slot
  (the suite's default 50 mm) now shows as a disabled "Pick a slot", the
  radius in its title.

## The setting

`UI:ARRAY_TEMPLATE:0|1` through the receiver's generic `UI:` path
(`handle_websocket_message`: known schema keys only, stored for the connect
replay, saved, broadcast to every page). Schema row `array_template`, BOOL,
default 0, in `doa_settings.json`. Which control is shown, nothing else - so
it is a `UI:` key and not an array setting: recordings and the debug
playback carry the radius, not this.

The page applies the switch at once and sends it (as `DOA_CONV`), so an
older receiver - which refuses the unknown `UI:` key - still gives a
working switch for that page's session. An older page ignores the key.

## Tests (2026-11-29, this PC)

- `node` on the functions taken out of the page (scratch `tpl/unit.mjs`, 42
  checks): every slot's radius; the spacing at each mark by the page's own
  formula 0.4997-0.4999 lambda; each radius, and each v1 add-on radius to the
  millimetre (71 ... 319 mm), read back as its slot; 50 mm and 210 mm read as no slot; the best slot for
  462.55 (500), 910.525 (1100), 146.52, 24, 400 (400), 400.001, 450 (450),
  915, 1100.5, 1766, 1800 (1800) and 1800.001 MHz (none).
- Every inline script block of the page parses (`tpl/syntax.mjs`).
- The real receiver, built in Docker on this PC (no KrakenSDR: heimdall
  without tuners, centre frequency 100 MHz, VFO D0 at 99.16 MHz), the page
  in a browser:
  - switch on: Slot row instead of Radius, `doa_settings.json` gets
    `"array_template": true`; slots picked by hand reached the receiver
    (`RADIUS:` 318.7 / 283.3 / 255.0 in its log);
  - Use clicked with the mouse: radius 318.7 mm, the 400 MHz slot shown, the
    note green, `array_radius_mm` 318.7 saved;
  - page reloaded: the switch and the 400 MHz slot came back from the
    receiver; the note follows D0 once the VFO list arrives (the centre
    frequency until then);
  - switch off: the Radius box back with 318.7, the note empty; on again;
  - four antennas (page-side `onActiveElementsChanged(4)`): the switch and
    the slot hidden, the Radius box shown, the setting kept; five: back;
  - the note at other frequencies (page-side only, nothing sent: the test
    receiver can't retune): 462.55 MHz in the 500 slot green, in the 600
    slot amber + Use; 910.525 MHz in the 500 slot red + Use, in the 1100
    slot green; 146.52 MHz at 210 mm ("210 mm" in the list) amber + Use;
    2000 MHz "No slot fits";
  - no console errors, no refused command in the receiver's log;
    `tools/theme_palette.py --check` OK.
- Not tested: a real KrakenSDR, a real retune (the note following a VFO
  moved to another band), a phone-width sidebar, an older receiver (the
  switch for the session only, by reading of the code).
