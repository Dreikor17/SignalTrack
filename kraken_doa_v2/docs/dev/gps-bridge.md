# GPS bridge: a USB GPS on Windows

Added in the Dreikor17 fork of the suite (2026-11-29), not part of the
KrakenRF original. The request, from a field test on a Windows laptop: the
GPS in the main stack with a window of its own; "if Receiver GPS is set it
will start GPSD and attempt to auto connect to a GPS device. If it is
unsuccessful it can say the auto detection failed and offer the user to put
in the COM port and BAUD rate." The location choices stay as upstream has
them, with Mobile App marked "not implemented yet".

## Why

`GpsdClient` reads gpsd's JSON on 127.0.0.1:2947, and Windows has no gpsd
(WINDOWS.md said: a gpsd on the network, or a static location). A USB GPS
sends NMEA 0183 on a COM port.

## The parts

- `windows/gps_bridge.ps1` (MIT, Windows PowerShell 5.1 - nothing to
  install): claims 127.0.0.1:2947 first (taken -> state `busy`, exit 0),
  lists the COM ports (Win32_PnPEntity names), finds the one that sends NMEA
  (`$G?RMC` / `$G?GGA` within 2.5 s; 9600, 4800, 38400, 115200; ports that
  look like a GPS first; the last one that worked - `%LOCALAPPDATA%\KrakenSDR\
  gps_bridge.json` - first, at its speed first), opens it with DTR and RTS
  low (both are reset lines on ESP32-style boards), and serves what
  `GpsdClient::process_line` reads: VERSION, DEVICES (with a path = a GPS is
  there), WATCH, then per RMC a TPV (mode, ISO 8601 UTC time, lat / lon,
  altMSL, speed in m/s, track) and a SKY (uSat, nSat); NMEA checksums
  checked, the invariant culture for every number. Unplugged while running:
  a TPV mode 1 (no fix), state `lost`, the same port reopened every 2 s.
  A port probe is `nmea`, `quiet` (open, no NMEA at that speed), `busy`
  (another program has it - retried every 0.5 s for 6 s first: a bridge
  that was just stopped lets go of the port a moment later) or `gone`; busy
  and gone skip the port's other speeds. `-Managed`: a search that finds
  nothing writes `failed` with each port's reason ("COM5 is in use by
  another program", "COM5 sends no NMEA at 9600, 4800, 38400, 115200 baud
  (in a binary mode?)", "no COM port: is the GPS plugged in?") and tries
  again every 10 s, quietly (no `searching` in between, so the page's
  picker stays). `-Managed -StatusFile <file> -LogFile <file>` writes its
  state (below) and what it does (each run anew, up to 1 MB); `-Stop` ends
  every other bridge and returns only once they are gone (+ 0.5 s for the
  port); `-List` shows the ports; `-Replay <file>` plays recorded NMEA
  (tests). `gps.bat` runs it by hand.
- **The first field test (2026-11-29, one USB GPS, the only COM port)**:
  Auto said failed, the same port picked by hand worked at once. The probe
  then counted a port it could not open as "no NMEA" - at every speed, in
  milliseconds - and `-Stop` did not wait for the bridge it ended; the bridge
  `run.bat` had started under the previous version was most likely still
  running and holding the port when kraken_doa's first start stopped it and
  probed at once (not proven: the failure's reason was in a hover tip only).
  Hence the busy wait, `-Stop` waiting, the retries, the reason shown under
  Device and the log.
- `src/gps_bridge.cpp` / `include/gps_bridge.hpp`: the manager in
  kraken_doa. Windows only (`_WIN32`; Linux and macOS get empty stubs: gpsd
  is the system's there). A thread looks every 500 ms at what is wanted
  (`set_wanted` from LOCATION_SOURCE, `set_device` from GPS_DEVICE - both
  only store, they run on the uWS loop) and at what runs; changes within
  1 s count as one (the startup replay sets both). It starts the bridge as
  `powershell.exe -NoProfile -NonInteractive -WindowStyle Hidden -File
  ..\windows\gps_bridge.ps1 -Managed -StatusFile gps_bridge_status.txt
  -LogFile gps_bridge.log [-Port COM5 [-Baud 9600]]` through kproc
  (Console::Hidden = CREATE_NO_WINDOW, kill_tree): no window at all (the
  user's wish - the first version ran it through `cmd /c start /min` in a
  minimized window of its own, which popped up), and `kill()` ends its Job
  (a crashed kraken_doa's Job ends it too). Before its first start
  it runs `gps_bridge.ps1 -Stop` once (an earlier bridge would hold the GPS
  and the port). A bridge that ended is not started again by itself: a new
  GPS_DEVICE (Connect) or a change of the location source starts one.
  Not available with `KRAKEN_NO_GPS=1`, without the script or without
  powershell.exe (the log says which).
- Status file `gps_bridge_status.txt` (cwd-relative, gitignored): `state=`,
  `port=`, `baud=`, `message=` lines and one `comport=<port><TAB><name>` per
  COM port, replaced whole by a move. States: `starting` (spawned, no file
  yet), `searching` (with the port and speed being tried), `running`,
  `lost`, `failed` (with the reason: no COM port, no NMEA - "is the GPS in
  NMEA mode", a port in use, a port that can't be opened; "trying again every
  10 s"), `busy`, `stopped` (it ended unasked - Task Manager, PowerShell
  failing: the log says what it did), `off`. Log `gps_bridge.log` (likewise).
- `GPS_DEVICE:auto` | `GPS_DEVICE:COM<n>,<baud>` (baud 0 = try the speeds;
  4800, 9600, 19200, 38400, 57600, 115200; anything else refused), persisted
  (`gps_device`, default `auto`, after `location_source` in the schema - the
  replay order) and replayed; every one starts the bridge afresh. Stored on
  Linux too, unused there.
- System status: `"gps":{..., "bridge":{"available","wanted","state","port",
  "baud","message","set_port","set_baud","ports":[{"port","name"}]}}` -
  only where the bridge is available (no key on Linux or an older receiver).
- Page (Station Information, "GPS BRIDGE" script after `updateGpsStatus`):
  a **Device** line under the GPS state - "Searching COM5 at 9600…", "COM5 ·
  9600 baud" (green), "Unplugged - waiting", "Auto-detect failed" / "No GPS
  on COM5" (red), "Port 2947 in use", "Bridge ended" - and for those and
  `lost` the reason on a line of its own under it (`#gps-bridge-why`, as
  text). When it failed (or after **Change**) **Port** (Auto + the ports
  by their Windows names + a set port that is gone) and **Baud** (Auto, or
  a speed - only for a chosen port) with **Connect**, which sends
  GPS_DEVICE. Drawn from the receiver's state only; the lists are rebuilt
  only when they changed and never under an open list. Hidden unless the
  source is KrakenPi GPS on a receiver that has the bridge.
- Location: "Mobile App" is labelled "(not implemented yet)" - the receiver
  takes no position from the phone app (`station_info.hpp`: it resolves to
  0's; the app's API, NATIVE_APP_API.md, has no location command; in
  kraken_doa v1 the same choice was "None").

## Tests (2026-11-29, this PC - no GPS, no Windows build here)

- The bridge on recorded NMEA (`-Replay`, a made-up drive in Kansas) with a
  client that speaks to it as `GpsdClient` does: every line JSON; DEVICES
  with a path; no-fix seconds mode 1 without a position; 3D fixes with lat /
  lon (N / W), speed knots -> m/s, course, altitude, time; SKY 9 used / 14
  seen (GPS + GLONASS); a bad checksum skipped.
- Managed mode: a recording -> `state=running` and the port list; a second
  bridge on the same gpsd port -> `busy`, exit 0; `-Port COM99` -> `failed`,
  "COM99 sends no NMEA at 9600 baud (is the GPS in NMEA mode, ...)", exit 2.
  Only `-List` style enumeration touched this PC's real COM ports.
- After the field test (hidden, as kraken_doa runs it): `-Port COM99` ->
  `failed` "COM99 could not be opened - trying again every 10 s", still
  running 14 s later, the retry 11 s after the first pass in the log; `-Stop`
  returned after 1.1 s with the bridge gone; a recording -> `running`, logged.
  The probe on stand-ins that raise Windows' own errors as SerialPort.Open()
  does: access denied three times, then open -> waited through them (1.5 s);
  always denied -> `busy` after 6.1 s; a port that doesn't exist -> `gone`
  at once.
- kraken_doa, Linux (the Docker image built with this change, on this PC):
  compiles with no new warnings (`gps_bridge.cpp` is the stub there); over
  its WebSocket `GPS_DEVICE:COM5,9600` echoed to the pages and saved,
  `GPS_DEVICE:COM12` -> `COM12,0`, `bogus` / `COM5,1234` / `COM,9600`
  refused with the reason in the log, `auto` saved; the system status has no
  `bridge` key.
- kraken_doa, Windows: `gps_bridge.cpp` compiles with MinGW-w64 GCC 12
  (`-std=c++20 -Wall -Wextra -fsyntax-only`, the Makefile's Windows defines)
  without a warning (again after the field fixes). First real run: the
  laptop, 2026-11-29 - the bridge started, Auto failed (above), Connect with
  the port found the GPS and it worked; the window it then had is gone now.
- Page (served over plain HTTP, the status fed as the receiver sends it):
  hidden without a `bridge` key and when not wanted; "Searching COM5 at
  9600…", "COM5 · 9600 baud" with Change, "Unplugged - waiting", "Auto-detect
  failed" / "No GPS on COM7" with the picker open, the reason in the title, a
  set port that is gone listed as "(not plugged in)", Baud disabled for Auto;
  picking COM5 / 9600 and a mouse click on Connect sends
  `GPS_DEVICE:COM5,9600`, Auto sends `GPS_DEVICE:auto`; the Location list
  reads "Mobile App (not implemented yet)".
