#pragma once
// gps_bridge - added in the Dreikor17 fork of the suite (2026-11-29), not part
// of the KrakenRF original. docs/dev/gps-bridge.md.
//
// A USB GPS on Windows for the "KrakenPi GPS" location source. Windows has no
// gpsd, so kraken_doa runs the GPS bridge (../windows/gps_bridge.ps1, Windows
// PowerShell) with no window when the page's Connect asks for it - never by
// itself at launch (the user's choice): it finds the COM port that sends NMEA
// (Auto) or uses the chosen one, and serves it as gpsd on 127.0.0.1:2947, where
// GpsdClient reads it as on Linux. One attempt per Connect. The page's Refresh
// lists the COM ports (the script's -List, nothing opened). The bridge writes
// its state to gps_bridge_status.txt and what it did to gps_bridge.log (both
// cwd-relative); the state goes to the pages in the system status
// ("gps":{"bridge":{...}}).
//
// Linux / macOS: a real gpsd serves the GPS; nothing here runs (available() is
// false, status_json() is empty). Windows: off with KRAKEN_NO_GPS=1, or when
// the script or powershell.exe is missing.
#include <string>

namespace gpsbridge {

bool available();
// The manager thread (main.cpp, after GpsdClient started; it lists the COM
// ports once) / its end, which also ends a running bridge (before GpsdClient
// stops). The bridge runs in a Job object of its own, so it ends with
// kraken_doa in any case.
void init();
void shutdown();
// LOCATION_SOURCE: the receiver's GPS selected (on) or not. Off stops a
// running bridge; on starts nothing (Connect does). Only stores the wish: the
// manager thread does the work (never the caller's thread - the uWS loop).
void set_wanted(bool on);
// GPS_CONNECT: port "" = Auto (find it), else e.g. "COM5" with baud (0 = try
// the usual speeds). Starts the bridge afresh, also when one runs.
void connect(const std::string& port, int baud);
// GPS_PORTS: list the COM ports again (the page's Refresh)
void refresh_ports();
// {"available":true,"wanted":..,"connected":..,"listing":..,
//  "state":"off|idle|starting|searching|running|lost|failed|busy|stopped",
//  "port":..,"baud":..,"message":..,"set_port":..,"set_baud":..,"ports":[{"port":..,"name":..}]}
// or "" when the bridge isn't available (no "bridge" key then)
std::string status_json();

}  // namespace gpsbridge
