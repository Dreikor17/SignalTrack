# GPS bridge: a USB GPS on Windows

Added in the Dreikor17 fork of the suite (2026-11-29), not part of the
KrakenRF original.

## What the user asked for, in order

1. The GPS in the main stack, started by the location setting, auto-detected,
   and when that fails "say the auto detection failed and offer the user to
   put in the COM port and BAUD rate". The location choices stay as upstream
   has them, with Mobile App marked "not implemented yet".
   (KrakenRF has since built it, as **Phone**: `nav-phone-position.md`; the
   label is theirs again since the 2026-12-24 merge.)
2. After the first field test: "have the gpsd run silently and not pop up a
   command prompt or PowerShell window".
3. After the second: "ditch the auto connect GPS at launch. Just have the com
   and baud set to auto. The user can work through the fails. Lets just get a
   refresh and connect button." - the design below.

## Why a bridge

`GpsdClient` reads gpsd's JSON on 127.0.0.1:2947, and Windows has no gpsd
(WINDOWS.md said: a gpsd on the network, or a static location). A USB GPS
sends NMEA 0183 on a COM port.

## The parts

- **Page** (Station Information, "GPS BRIDGE" script after
  `updateGpsStatus`), shown with Location = KrakenPi GPS on a receiver that has
  the bridge: **Device** (the state: Not connected, Searching COM5 at 9600…,
  COM5 · 9600 baud in green, Unplugged - waiting, Not found / No GPS on COM5,
  Port 2947 in use, Bridge ended), under it the reason when something failed
  (`#gps-bridge-why`, as text), **Port** (Auto + the COM ports by their Windows
  names), **Baud** (Auto, or a speed - only for a chosen port), **Refresh**
  (`GPS_PORTS`; "Refreshing…" while it lists) and **Connect**
  (`GPS_CONNECT:auto` or `GPS_CONNECT:COM5,9600`). Port and Baud are Auto at
  every start (nothing is saved); a refresh keeps the user's choice, a port
  that went away goes back to Auto. What is shown comes from the receiver's
  state.
- **`GPS_CONNECT:`** `auto` | `COM<n>,<baud>` (baud 0 = try the speeds; 4800,
  9600, 19200, 38400, 57600, 115200; anything else refused) and **`GPS_PORTS`**:
  actions - `is_query_command` (not saved, not echoed, not replayed); their
  result rides in the system status. A Connect while a bridge runs starts it
  afresh with the new choice.
- **`src/gps_bridge.cpp` / `include/gps_bridge.hpp`** (Windows; empty stubs on
  Linux / macOS, where gpsd is the system's): a manager thread looks every
  500 ms at what is wanted - `set_wanted` (LOCATION_SOURCE: off stops a
  running bridge, on starts nothing), `connect`, `refresh_ports` (all three
  only store: they run on the uWS loop) - and at what runs. **Nothing starts
  at launch**; it lists the COM ports once. Connect runs `powershell.exe
  -NoProfile -NonInteractive -WindowStyle Hidden -File
  ..\windows\gps_bridge.ps1 -Managed -StatusFile gps_bridge_status.txt
  -LogFile gps_bridge.log [-Port COM5 [-Baud 9600]]` through kproc
  (Console::Hidden = CREATE_NO_WINDOW, kill_tree): no window; `kill()` ends its
  Job (a crashed kraken_doa's Job ends it too). Before its first start it runs
  `-Stop` once (an earlier bridge would hold the GPS and port 2947). Refresh
  runs `-List -StatusFile gps_bridge_ports.txt` (ports listed, none opened). A
  bridge that ended is not started again by itself. Not available with
  `KRAKEN_NO_GPS=1`, without the script or without powershell.exe (the log
  says which).
- **`windows/gps_bridge.ps1`** (MIT, Windows PowerShell 5.1 - nothing to
  install): claims 127.0.0.1:2947 first (taken -> `busy`, exit 0), lists the
  COM ports (Win32_PnPEntity names), then **one attempt**: Auto tries every
  port (those that look like a GPS first; the last one that worked -
  `%LOCALAPPDATA%\KrakenSDR\gps_bridge.json` - first, at its speed first), a
  chosen port only that one; 9600, 4800, 38400, 115200 unless a speed is given.
  A probe is `nmea` (`$G?RMC` / `$G?GGA` within 2.5 s), `quiet` (open, no
  NMEA), `busy` (another program has it - retried every 0.5 s for 6 s first: a
  bridge just stopped lets go of the port a moment later) or `gone`; busy and
  gone skip the port's other speeds. Found: opened with DTR and RTS low (reset
  lines on ESP32-style boards) and served as `GpsdClient::process_line` reads
  it - VERSION, DEVICES (a path = a GPS is there), WATCH, then per RMC a TPV
  (mode, ISO 8601 UTC time, lat / lon, altMSL, speed in m/s, track) and a SKY
  (uSat, nSat); NMEA checksums checked, the invariant culture for every
  number. Unplugged while running: a TPV mode 1 (no fix), `lost`, the same
  port reopened every 2 s. Not found: `failed` with each port's reason ("COM5
  is in use by another program", "COM5 sends no NMEA at 9600, 4800, 38400,
  115200 baud (in a binary mode?)", "COM5 could not be opened", "no COM port:
  is the GPS plugged in?"), exit 2. `-LogFile`: what it does, each run anew,
  up to 1 MB. `-Stop` ends every other bridge and returns once they are gone
  (+ 0.5 s for the port). `-List`, `-Replay <file>` (recorded NMEA, tests).
  `gps.bat` runs it by hand.
- **Files** (cwd-relative, gitignored): `gps_bridge_status.txt` / the ports
  file - `state=`, `port=`, `baud=`, `message=` lines and one
  `comport=<port><TAB><name>` per COM port, replaced whole by a move;
  `gps_bridge.log`.
- **System status**: `"gps":{..., "bridge":{"available","wanted","connected",
  "listing","state","port","baud","message","set_port","set_baud",
  "ports":[{"port","name"}]}}` - only where the bridge is available (no key on
  Linux or an older receiver). `state`: off (another source), idle (no Connect
  yet), starting, searching, running, lost, failed, busy, stopped.
- **Location**: KrakenRF's list as it is. Until the 2026-12-24 merge "Mobile
  App" was labelled "(not implemented yet)" here; it is now their **Phone**
  source (`nav-phone-position.md`), which stops the bridge like any other.

## Field tests (the laptop, a KrakenSDR, one USB GPS - the only COM port)

1. The first version (auto-connect at launch, a minimized window through
   `cmd /c start`): Auto said failed; the same port picked by hand worked at
   once; the window popped up. The probe then counted a port it could not
   open as "no NMEA" - at every speed, in milliseconds - and `-Stop` did not
   wait for the bridge it ended; most likely the bridge `run.bat` had started
   under the previous version still held the port (not proven: the reason was
   in a hover tip only). -> the busy wait, `-Stop` waiting, no window, the
   reason under Device, the log.
2. The second: "No GPS on COM5" (COM5 was the GPS), then Auto failed too;
   after unplugging and replugging the GPS and restarting, Auto connected. The
   reason was not read and the log was overwritten by the restart, so what held
   or stopped COM5 is not known - not the search (the same code connected
   after the replug). -> the user-driven design above.

## Tests (this PC - no GPS, no Windows build here)

- The bridge on recorded NMEA (`-Replay`, a made-up drive in Kansas) with a
  client that speaks to it as `GpsdClient` does: every line JSON; DEVICES with
  a path; no-fix seconds mode 1 without a position; 3D fixes with lat / lon
  (N / W), speed knots -> m/s, course, altitude, time; SKY 9 used / 14 seen;
  a bad checksum skipped.
- Managed, hidden, as kraken_doa runs it: `-Port COM99` -> `failed`, "COM99
  could not be opened", exit 2 after one attempt, logged; a second bridge on
  the same gpsd port -> `busy`, exit 0; `-Stop` returned after 1.1 s with the
  bridge gone; `-List -StatusFile` -> the ports (COM1, COM6 - listed, never
  opened). The probe on stand-ins raising Windows' own errors as
  SerialPort.Open() does: denied three times then open -> waited (1.5 s);
  always denied -> `busy` after 6.1 s; missing -> `gone` at once. Only listing
  touched this PC's real COM ports.
- kraken_doa, Linux (Docker image, this PC): builds; see the commit for the
  WebSocket checks of `GPS_CONNECT` / `GPS_PORTS`; no `bridge` key in the
  status.
- kraken_doa, Windows: `gps_bridge.cpp` compiles with MinGW-w64 GCC 12
  (`-std=c++20 -Wall -Wextra -fsyntax-only`, the Makefile's Windows defines)
  without a warning. Runs on the laptop only.
- Page (plain HTTP, the status fed as the receiver sends it): at launch "Not
  connected", Auto / Auto, Baud locked; Refresh sends `GPS_PORTS` and reads
  "Refreshing…" while listing; COM5 / 9600 kept when a refresh adds a port,
  Auto again when COM5 disappears; Connect sends `GPS_CONNECT:COM5,9600` /
  `GPS_CONNECT:auto`; "Searching COM5 at 9600…", "No GPS on COM5" with "COM5 is
  in use by another program" under it, "COM5 · 9600 baud"; hidden with another
  location source.
