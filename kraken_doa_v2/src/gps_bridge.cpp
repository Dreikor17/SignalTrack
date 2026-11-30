// gps_bridge.cpp - added in the Dreikor17 fork of the suite (2026-11-29).
// The Windows GPS bridge's manager: gps_bridge.hpp, docs/dev/gps-bridge.md.
#include "gps_bridge.hpp"

#ifndef _WIN32

// Linux / macOS: gpsd is the system's; nothing to manage
namespace gpsbridge {
bool available() { return false; }
void init() {}
void shutdown() {}
void set_wanted(bool) {}
void set_device(const std::string&, int) {}
std::string status_json() { return ""; }
}  // namespace gpsbridge

#else

#include "utils/process.hpp"
#include "utils/json_escape.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

namespace gpsbridge {
namespace {

using clk = std::chrono::steady_clock;

// cwd-relative, like every runtime file of kraken_doa (its cwd is kraken_doa_v2/;
// the script sits in ../windows/ in a checkout and in the package alike)
constexpr const char* SCRIPT = "..\\windows\\gps_bridge.ps1";
constexpr const char* STATUS_FILE = "gps_bridge_status.txt";
constexpr const char* LOG_FILE = "gps_bridge.log";   // what the windowless bridge did (each run anew)
constexpr auto SETTLE = std::chrono::milliseconds(1000);   // changes this close together: one start

struct ComPort { std::string port, name; };

std::mutex mu;
std::condition_variable cv;
bool g_avail = false, g_inited = false, g_stop = false;
std::string g_ps;            // powershell.exe
std::thread g_thread;

// what is wanted (set_wanted / set_device) ...
bool w_on = false;
std::string w_port;
int w_baud = 0;
uint64_t w_gen = 0;          // +1 on every change: a new start
clk::time_point w_changed = clk::now();
// ... and what runs
std::shared_ptr<kproc::Process> g_proc;
uint64_t run_gen = 0;
bool stale_cleared = false;

// the bridge's state (its status file), shown on the page
std::string st_state = "off", st_port, st_message;
int st_baud = 0;
std::vector<ComPort> st_ports;

bool file_exists(const char* p) {
    std::ifstream f(p);
    return f.good();
}

// The status file: "key=value" lines, "comport=<port>\t<name>" per COM port.
// false when it isn't there (yet)
bool read_status(std::string& state, std::string& port, int& baud, std::string& message, std::vector<ComPort>& ports) {
    std::ifstream f(STATUS_FILE);
    if (!f) return false;
    std::string line;
    std::vector<ComPort> pl;
    bool any = false;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "state") { state = v; any = true; }
        else if (k == "port") port = v;
        else if (k == "baud") baud = std::atoi(v.c_str());
        else if (k == "message") message = v;
        else if (k == "comport" && pl.size() < 64) {
            const size_t t = v.find('\t');
            pl.push_back({v.substr(0, t), t == std::string::npos ? v : v.substr(t + 1)});
        }
    }
    if (any) ports = std::move(pl);
    return any;
}

// kraken_doa's own bridge only: an earlier one (a kraken_doa that crashed - its
// Job normally ends it -, a gps.bat window) would hold the GPS and port 2947
void clear_stale() {
    kproc::SpawnOptions o;
    o.argv = {g_ps, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", SCRIPT, "-Stop"};
    o.in = o.out = o.err = kproc::Stdio::Null;
    o.console = kproc::Console::Hidden;
    kproc::Process p;
    std::string err;
    if (!p.spawn(o, &err)) return;
    kproc::ExitStatus st;
    if (!p.wait_for(15000, &st)) p.kill();
    p.close();
}

// powershell.exe itself, with no window (Console::Hidden = CREATE_NO_WINDOW: the user's
// wish 2026-11-29 - it was a minimized window through cmd /c start, which popped up);
// what it does goes to LOG_FILE, its state to STATUS_FILE. kill() ends its Job (kill_tree)
std::shared_ptr<kproc::Process> spawn_bridge(const std::string& port, int baud, std::string* err) {
    kproc::SpawnOptions o;
    o.argv = {g_ps, "-NoProfile", "-NonInteractive", "-WindowStyle", "Hidden", "-ExecutionPolicy", "Bypass",
              "-File", SCRIPT, "-Managed", "-StatusFile", STATUS_FILE, "-LogFile", LOG_FILE};
    if (!port.empty()) {
        o.argv.push_back("-Port");
        o.argv.push_back(port);
        if (baud > 0) {
            o.argv.push_back("-Baud");
            o.argv.push_back(std::to_string(baud));
        }
    }
    o.search_path = true;
    o.in = o.out = o.err = kproc::Stdio::Null;
    o.console = kproc::Console::Hidden;
    o.kill_tree = true;
    auto p = std::make_shared<kproc::Process>();
    if (!p->spawn(o, err)) return nullptr;
    return p;
}

void set_state_locked(const std::string& s, const std::string& msg) {
    st_state = s;
    st_message = msg;
    st_port.clear();
    st_baud = 0;
}

void manager() {
    std::unique_lock<std::mutex> lk(mu);
    while (!g_stop) {
        cv.wait_for(lk, std::chrono::milliseconds(500));
        if (g_stop) break;

        // the running bridge: its state, or its end
        if (g_proc) {
            std::string s, p, m;
            int b = 0;
            std::vector<ComPort> pl;
            if (read_status(s, p, b, m, pl)) {
                st_state = s; st_port = p; st_baud = b; st_message = m;
                if (!pl.empty()) st_ports = std::move(pl);
            }
            kproc::ExitStatus es;
            if (g_proc->try_wait(&es)) {
                g_proc->close();
                g_proc.reset();
                // failed / busy keep their reason; one that ended running or searching ended unasked
                // (ended from the Task Manager, PowerShell itself failing): its log says what it did
                if (st_state != "failed" && st_state != "busy")
                    set_state_locked("stopped", std::string("The GPS bridge ended - kraken_doa_v2\\") + LOG_FILE + " says what it did");
                std::cout << "GPS bridge ended: " << st_state << (st_message.empty() ? "" : " - " + st_message) << std::endl;
            }
        }

        if (clk::now() - w_changed < SETTLE) continue;
        const bool want = w_on, fresh = run_gen != w_gen;
        if (g_proc && (!want || fresh)) {
            auto p = g_proc;
            g_proc.reset();
            lk.unlock();   // never hold the lock over process calls: set_wanted runs on the uWS loop
            p->kill();
            kproc::ExitStatus es;
            p->wait_for(5000, &es);
            p->close();
            lk.lock();
            set_state_locked("off", "");
            std::cout << "GPS bridge stopped" << std::endl;
        }
        if (!g_proc && want && fresh) {
            const std::string port = w_port;
            const int baud = w_baud;
            const uint64_t gen = w_gen;
            set_state_locked("starting", "");
            lk.unlock();
            if (!stale_cleared) { clear_stale(); stale_cleared = true; }
            std::remove(STATUS_FILE);
            std::string err;
            auto p = spawn_bridge(port, baud, &err);
            lk.lock();
            run_gen = gen;
            if (p) {
                g_proc = p;
                std::cout << "GPS bridge started (" << (port.empty() ? "auto-detect" : port) << ")" << std::endl;
            } else {
                set_state_locked("failed", "The GPS bridge could not be started: " + err);
                std::cerr << "GPS bridge: " << st_message << std::endl;
            }
        }
    }
    // the end of kraken_doa
    if (g_proc) {
        auto p = g_proc;
        g_proc.reset();
        lk.unlock();
        p->kill();
        kproc::ExitStatus es;
        p->wait_for(5000, &es);
        p->close();
        lk.lock();
    }
}

}  // namespace

bool available() {
    std::lock_guard<std::mutex> lk(mu);
    return g_avail;
}

void init() {
    std::lock_guard<std::mutex> lk(mu);
    if (g_inited) return;
    g_inited = true;
    const char* off = std::getenv("KRAKEN_NO_GPS");
    if (off && std::string(off) == "1") {
        std::cout << "GPS bridge: off (KRAKEN_NO_GPS=1)" << std::endl;
        return;
    }
    if (!file_exists(SCRIPT)) {
        std::cout << "GPS bridge: not available - " << SCRIPT << " is missing" << std::endl;
        return;
    }
    g_ps = kproc::find_in_path("powershell");
    if (g_ps.empty()) {
        std::cout << "GPS bridge: not available - powershell.exe not found" << std::endl;
        return;
    }
    g_avail = true;
    g_thread = std::thread(manager);
    std::cout << "GPS bridge: ready (runs while the location source is the receiver's GPS)" << std::endl;
}

void shutdown() {
    {
        std::lock_guard<std::mutex> lk(mu);
        if (!g_thread.joinable()) return;
        g_stop = true;
    }
    cv.notify_all();
    g_thread.join();
}

void set_wanted(bool on) {
    {
        std::lock_guard<std::mutex> lk(mu);
        if (on == w_on) return;
        w_on = on;
        w_gen++;
        w_changed = clk::now();
    }
    cv.notify_all();
}

void set_device(const std::string& port, int baud) {
    {
        std::lock_guard<std::mutex> lk(mu);
        w_port = port;
        w_baud = baud;
        w_gen++;
        w_changed = clk::now();
    }
    cv.notify_all();
}

std::string status_json() {
    std::lock_guard<std::mutex> lk(mu);
    if (!g_avail) return "";
    std::ostringstream j;
    j << "{\"available\":true,\"wanted\":" << (w_on ? "true" : "false")
      << ",\"state\":\"" << json_escape(w_on ? st_state : std::string("off")) << "\""
      << ",\"port\":\"" << json_escape(st_port) << "\",\"baud\":" << st_baud
      << ",\"message\":\"" << json_escape(st_message) << "\""
      << ",\"set_port\":\"" << json_escape(w_port) << "\",\"set_baud\":" << w_baud
      << ",\"ports\":[";
    for (size_t i = 0; i < st_ports.size(); i++)
        j << (i ? "," : "") << "{\"port\":\"" << json_escape(st_ports[i].port) << "\",\"name\":\""
          << json_escape(st_ports[i].name) << "\"}";
    j << "]}";
    return j.str();
}

}  // namespace gpsbridge

#endif
