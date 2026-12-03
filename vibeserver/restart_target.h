// restart_target.h — ★★★ WHICH PROCESS A SAVE RESTARTS, AND HOW IT IS TOLD (b101, 2026-12-03).
//
// live_settings.h says WHETHER a save needs a restart. This says WHAT must restart, and who does it.
//
// ★★★ THE GAP (the RX888 Docker box). A restart-needed field on ONE radio (its sample rate), saved through the FRONT
//     DOOR's setup page, restarted the front door and nothing else:
//       • the save path's only restart was "this process exits" (main.cpp, g_restartRequested), and the process that
//         answered was the door, which owns no radio;
//       • under systemd the radios came with it only because vibeserver@<serial> is PartOf=vibeserver.service and
//         systemd's automatic restart of the door is a JOB_RESTART that carries on to its PartOf units — every radio
//         bounced, not just the one that changed;
//       • in Docker there is no systemd. vsd-unit restarts the door's process (Restart=always) and does NOT carry the
//         restart on to the radios (vsd_restart does, but nobody called it), so the radio kept running on the OLD rate
//         with the new one written in config.json. The save said "restarting" and the change never applied;
//       • and a save answered by a RADIO's process restarted only that radio — a machine-level restart field (the port,
//         the mode, the .local name …) reached neither the door nor the other radios, on every init.
//
// ★★ THE FIX, ONE SHAPE FOR EVERY INIT: a radio restarts ITSELF, through the restart path it already has (exit 0 for
//    systemd's / vsd-unit's Restart=always; on a box with no service manager it execv()s itself in place, pid and
//    PR_SET_PDEATHSIG kept). Another process asks it to by dropping a request file beside the handover sockets
//    (/run/vibeserver/<serial>.restart-request — the door and the radios run as the same user there and already share
//    that directory). Each radio looks for its own once a second. Nothing needs root, nothing needs `systemctl` (the
//    daemon cannot run it: NoNewPrivileges, no polkit rule), and nothing needs to know which init is underneath.
//    • A change to ONE radio's restart fields restarts that radio only. The door, the other radios, every listener on
//      them and the directory listing (the door's tunnel) stay up.
//    • A machine-level change (or the set of radios changing) restarts the door, which takes the radios with it —
//      systemd by PartOf, a no-init box by the door's own reap-and-re-fork, Docker by vsd-unit (now PartOf-aware, see
//      vibeserver/docker/vsd-unit) AND by the door asking each radio on its way out, so an image built before that
//      vsd-unit fix still restarts them.
//    • A machine-level change saved through a RADIO's page asks the door (.door.restart-request) to do the above.
//
// ★ Pure logic plus a few file operations, so test-restart-target can drive it with a fake child process.
#pragma once

#include "live_settings.h"
#include "vibeserver_config.h"

#include <cstdio>
#include <ctime>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace vsrestart {

/** What a restart has to reach. Empty (whole false, no radios) = nothing restarts. */
struct Plan {
    bool whole = false;                  ///< the door and every radio (a machine-level field, the set of radios)
    std::vector<std::string> radios;     ///< otherwise: only these radios' processes (by serial)
    bool any() const { return whole || !radios.empty(); }
};

inline void addRadio(Plan& p, const std::string& serial) {
    for (const auto& s : p.radios) if (s == serial) return;
    p.radios.push_back(serial);
}
inline void merge(Plan& into, const Plan& from) {
    into.whole = into.whole || from.whole;
    for (const auto& s : from.radios) addRadio(into, s);
}

/** ★★★ Going from `before` (the file as it is) to `after` (what is about to be written): what must restart?
 *  The same comparison as vslive::classify (a whitelist of live fields; anything else restarts), split by owner. */
inline Plan plan(const vsconfig::ServerConfig& before, const vsconfig::ServerConfig& after) {
    Plan p;
    // ★ A radio added, removed or re-pointed: the set of radio processes and their ports changes — the whole server.
    bool sameRadios = after.radios.size() == before.radios.size();
    for (size_t i = 0; sameRadios && i < after.radios.size(); i++)
        sameRadios = after.radios[i].serial == before.radios[i].serial && after.radios[i].driver == before.radios[i].driver;
    if (!sameRadios) { p.whole = true; return p; }
    // ★ The machine's own fields (radios held as they were): every process reads these at start.
    {
        vsconfig::ServerConfig a = after;
        vslive::copyHotServer(a, before);
        a.radios = before.radios;
        if (vsconfig::toJson(a) != vsconfig::toJson(before)) { p.whole = true; return p; }
    }
    for (size_t i = 0; i < after.radios.size(); i++) {
        vsconfig::RadioConfig r = after.radios[i];
        const vsconfig::RadioConfig& b = before.radios[i];
        vslive::copyLiveRadio(r, b);
        vslive::copyRuntimeRadio(r, b);
        vsconfig::ServerConfig sa = before, sb = before;
        sa.radios[i] = r;
        if (vsconfig::toJson(sa) == vsconfig::toJson(sb)) continue;
        /* ★★ ENABLED / CONFIGURED decide WHICH processes run and which ports the others take (portForRadio counts the
         *  served radios before each one) — the supervisor's business (vibeserver-radios), not one radio's. And a radio
         *  with no serial has no process of its own to ask. */
        if (r.enabled != b.enabled || r.configured != b.configured || b.serial.empty()) { p.whole = true; p.radios.clear(); return p; }
        addRadio(p, b.serial);
    }
    return p;
}

// ── the .restart-pending marker (a per-tab save's owed restart) ──────────────────────────────────────────────────
// ★ Lines: the reasons, as before, plus "@whole" or "@radio <serial>" — what the owed restart must reach. A marker
//   written by the version before this one has no "@" line: it is honoured as a WHOLE restart (it was one then).
inline std::string encodePending(const Plan& p, const std::vector<std::string>& why) {
    std::string s;
    if (p.whole) s += "@whole\n";
    else for (const auto& r : p.radios) s += "@radio " + r + "\n";
    for (const auto& w : why) if (!w.empty() && w[0] != '@') s += w + "\n";
    return s;
}
inline void decodePending(const std::string& text, Plan& p, std::vector<std::string>& why) {
    bool sawTarget = false, sawAny = false;
    size_t at = 0;
    while (at < text.size()) {
        size_t nl = text.find('\n', at); if (nl == std::string::npos) nl = text.size();
        std::string l = text.substr(at, nl - at); at = nl + 1;
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        if (l.empty()) continue;
        sawAny = true;
        if (l == "@whole") { p.whole = true; sawTarget = true; continue; }
        if (l.rfind("@radio ", 0) == 0 && l.size() > 7) { addRadio(p, l.substr(7)); sawTarget = true; continue; }
        if (l[0] == '@') continue;
        if (why.size() < 16) why.push_back(l);
    }
    if (!sawTarget) p.whole = true;          // ★ an older marker, or an empty one: as it was then — everything
    if (!sawAny && why.empty()) why.push_back("an earlier save");
}

// ── who does what ────────────────────────────────────────────────────────────────────────────────────────────────
/** What is underneath: systemd (/run/systemd/system and not a container), our container supervisor (the same marker,
 *  vibeserver/docker), or nothing — the door forks its radios itself and re-execs to restart. */
enum class Supervisor { Systemd, Container, None };

inline const char* supervisorName(Supervisor s) {
    return s == Supervisor::Systemd ? "systemd" : s == Supervisor::Container ? "container" : "none";
}

struct Steps {
    bool restartSelf = false;            ///< this process restarts (main.cpp's g_restartRequested path)
    bool askDoor = false;                ///< ask the front door to restart (the whole server)
    std::vector<std::string> askRadios;  ///< ask these radios' processes to restart themselves
    bool radiosOnly = false;             ///< the door stays up: only radio processes restart
};

/** ★★★ THE DECISION. `amDoor` = this process is the front door; `behindDoor` = this process is a radio served behind
 *  one (Full mode, a serial of its own); `mySerial` = this radio's serial. One-process (Simple) servers are neither:
 *  the one process IS the server, and restarts itself for anything. */
inline Steps steps(const Plan& p, bool amDoor, bool behindDoor, const std::string& mySerial) {
    Steps s;
    if (!p.any()) return s;
    if (amDoor) {
        if (p.whole) s.restartSelf = true;                 // ★ the radios follow — see doorExitAsksRadios
        else { s.askRadios = p.radios; s.radiosOnly = true; }
        return s;
    }
    if (behindDoor && !mySerial.empty()) {
        if (p.whole) { s.askDoor = true; return s; }       // ★ the door's restart takes this radio with it
        s.radiosOnly = true;
        for (const auto& r : p.radios) {
            if (r == mySerial) s.restartSelf = true;
            else s.askRadios.push_back(r);
        }
        return s;
    }
    s.restartSelf = true;
    return s;
}

/** ★★ WHEN THE DOOR RESTARTS FOR THE WHOLE SERVER, DOES IT ALSO ASK EACH RADIO? Only in our container. systemd
 *  carries the door's restart on to every PartOf radio itself, and with no service manager the door reaps its radios
 *  and forks them again. vsd-unit did neither until b101 — and an image built before that keeps its old vsd-unit even
 *  after apt updates the server — so the door asks. With the new vsd-unit the radio is stopped by it as well: the
 *  radio still bounces once (its runner is told to stop, and vibeserver-radios starts it with the door). */
inline bool doorExitAsksRadios(Supervisor s) { return s == Supervisor::Container; }

// ── the request files ────────────────────────────────────────────────────────────────────────────────────────────
/** ★ A serial becomes a file name: the same shape vibeserver-radios and vsd-lib.sh accept, and never a dot first
 *  (".door" is the door's own, so no serial can collide with it). */
inline bool safeSerial(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    for (size_t i = 0; i < s.size(); i++) {
        const char c = s[i];
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == ':'
                        || (i > 0 && (c == '.' || c == '-'));
        if (!ok) return false;
    }
    return true;
}
/** "" = the front door. Empty result = no request can be made (no directory, a serial unfit for a file name). */
inline std::string requestPath(const std::string& dir, const std::string& serial) {
    if (dir.empty()) return "";
    if (serial.empty()) return dir + "/.door.restart-request";
    if (!safeSerial(serial)) return "";
    return dir + "/" + serial + ".restart-request";
}
/** Ask: the reasons, one per line, for the log of the process that restarts. Written whole and renamed into place, so
 *  a reader never sees half of it. */
inline bool writeRequest(const std::string& dir, const std::string& serial, const std::vector<std::string>& why) {
    const std::string path = requestPath(dir, serial);
    if (path.empty()) return false;
    const std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "w");
    if (!f) return false;
    for (const auto& w : why) std::fprintf(f, "%s\n", w.c_str());
    const bool good = std::fclose(f) == 0;
    if (!good || std::rename(tmp.c_str(), path.c_str()) != 0) { std::remove(tmp.c_str()); return false; }
    return true;
}
enum class Take { None, Restart, Stale };
/** ★ Look for this process's request and remove it. `startedAt` = when this process started (wall clock): a request
 *  written BEFORE that was written before this process read config.json, so it already runs the saved settings —
 *  Stale (removed, not honoured). The same second counts as fresh: one restart too many is a bounce, one too few is a
 *  setting that never applies. `why` = the reasons, joined, for the log. */
inline Take takeRequest(const std::string& dir, const std::string& serial, std::time_t startedAt, std::string& why) {
    why.clear();
    const std::string path = requestPath(dir, serial);
    if (path.empty()) return Take::None;
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0) return Take::None;
    if (FILE* f = std::fopen(path.c_str(), "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            std::string l = line; while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
            if (!l.empty() && why.size() < 400) why += (why.empty() ? "" : ", ") + l;
        }
        std::fclose(f);
    }
    std::remove(path.c_str());
    return (std::time_t)st.st_mtime < startedAt ? Take::Stale : Take::Restart;
}

}  // namespace vsrestart
