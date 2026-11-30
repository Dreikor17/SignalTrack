#pragma once
// gps_bridge - added in the Dreikor17 fork of the suite (2026-11-29), not part
// of the KrakenRF original. docs/dev/gps-bridge.md.
//
// A USB GPS on Windows for the "KrakenPi GPS" location source. Windows has no
// gpsd, so while that source is selected kraken_doa runs the GPS bridge
// (../windows/gps_bridge.ps1, Windows PowerShell) with no window: it finds the
// COM port that sends NMEA (or uses the one GPS_DEVICE: names; a search that
// finds nothing is tried again every 10 s) and serves it as gpsd on
// 127.0.0.1:2947, where GpsdClient reads it as on Linux. The bridge writes its
// state to gps_bridge_status.txt and what it did to gps_bridge.log (both
// cwd-relative); the state goes to the pages in the system status
// ("gps":{"bridge":{...}}): the page shows it, why a search failed, and offers
// a port / baud picker.
//
// Linux / macOS: a real gpsd serves the GPS; nothing here runs (available()
// is false, status_json() is empty). Windows: off with KRAKEN_NO_GPS=1, or
// when the script or powershell.exe is missing.
#include <string>

namespace gpsbridge {

bool available();
// The manager thread (main.cpp, after GpsdClient started) / its end, which
// also ends a running bridge (before GpsdClient stops). The bridge runs in a
// Job object of its own, so it ends with kraken_doa in any case.
void init();
void shutdown();
// LOCATION_SOURCE: the receiver's GPS selected (on) or not. Only stores the
// wish: the manager thread starts / stops the bridge (never the caller's
// thread - this runs on the uWS loop).
void set_wanted(bool on);
// GPS_DEVICE: port "" = find it (auto), else e.g. "COM5" with baud (0 = try
// the usual speeds). Every call starts the bridge afresh (Connect = retry).
void set_device(const std::string& port, int baud);
// {"available":true,"wanted":..,"state":"off|starting|searching|running|lost|failed|busy|stopped",
//  "port":..,"baud":..,"message":..,"set_port":..,"set_baud":..,"ports":[{"port":..,"name":..}]}
// or "" when the bridge isn't available (no "bridge" key then)
std::string status_json();

}  // namespace gpsbridge
