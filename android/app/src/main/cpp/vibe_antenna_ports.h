#pragma once
// ★★★ A MULTI-PORT RADIO'S "ANTENNA PORTS" GROUP (b101, Stuart 2026-12-03). In the radio's hardware setup:
//
//     Antenna ports in use:   A [x]  B [x]  C [ ]        unticked = hidden everywhere (details, listeners, choices)
//     Default antenna:        [Antenna A ▾]              only in-use ports; none chosen = the first the radio lists
//     Auto switch antenna based on frequency range? [x]
//         0 – 200 MHz      [Antenna A]                   From / To + unit + antenna; add / remove rows
//         200 – 2000 MHz   [Antenna B]
//     Allow users to manually change antenna [x]         = the existing lock (antennaPortLocked), inverted
//     Return to default antenna after user leaves [ ]
//
// ★★ THE RULES, ALL HERE so the server, the tests and (by hwinfoJson) the clients agree:
//    · Auto switching ON: the FIRST row covering the frequency wins (overlaps: first row wins — the page says so);
//      no row covers it → the DEFAULT antenna. Rows naming a port not in use are skipped.
//    · Auto switching OFF: the server never moves the aerial by itself.
//    · With this group saved, a listener's manual choice stands until the band's answer CHANGES (ManualHold — the
//      external switch's rule since 10-09) rather than being put back on the next tick.
//    · Return to default: when the listener who last changed it by hand leaves — to the default antenna, or, with auto
//      switching on, to whatever the rows say for where the next listener tunes.
//    · Manual changes allowed = !antennaPortLocked. Off = like the other locked hardware controls: the server refuses a
//      listener's switch, a signed-in admin's still goes through; the automatic switch is the owner's and never asks.
//
// ★★★ AN UNCONFIGURED RADIO BEHAVES EXACTLY AS TODAY (Stuart: "so that behaves as today"). Not saved =
//     all ports in use · auto OFF · users may switch (antennaPortLocked's own default, false) · return-to-default OFF
//     (today the aerial stays where the last listener left it) · no manual hold (today's tick) · no default applied.
//     A config with only the old free-text `antennaMap` ("0-30MHz Antenna C, 30-150MHz A, 150MHz+ B") is followed
//     exactly as before: auto on, first match wins, nothing covers → leave it, the tick re-asserts the rule. The setup
//     page turns that text into rows when it opens the radio (antennaMap is kept, for a downgrade); once saved, rows win.
//     The external MQTT switch uses the same rows (its antennas are the ports then).
//
// STORED in the radio's config entry as a string, `antennaPorts`:
//   {"inUse":["A","B"],"default":"A","auto":true,"returnDefault":false,
//    "rows":[{"lo":0,"hi":200000000,"unit":"MHz","port":"A"},{"lo":200000000,"hi":2000000000,"unit":"MHz","port":"B"}]}
// ★ BOUNDED AND CLEANED HERE on every way in (config load, setup save, the shim's setter): ≤16 ports in use, ≤32 rows,
//   port names 32 bytes, 0 ≤ lo < hi ≤ 1e12 Hz, a blob ≤ 4000 bytes; a bad row is dropped, never half-applied.
// PUBLISHED in hwinfo as `radio.antennaPorts` (hwinfoJson): {"auto":bool,"default":"A","rules":[["A",lo,hi],…]} — the
//   rules in first-match order, so a client's "preferred here" is exactly the server's choice. The in-use filter is
//   applied to hwinfo `antennas` itself (withInUse), with the radio's full list kept in `antennasAll` for the setup page.
// Tested by vibeserver/test-antenna-ports.cpp.
#include "vibe_bands.h"
#include "vibe_port_names.h"   // clean / esc, and antswitch's strict JSON reader

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace vibe {
namespace antports {

constexpr size_t kMaxPorts     = 16;
constexpr size_t kMaxRows      = 32;
constexpr size_t kMaxPortBytes = 32;
constexpr size_t kMaxBlobBytes = 4000;
constexpr double kTop          = 1e12;   // "and upwards" — the same sentinel "all" uses (vibe_bands.h)

struct Row { double lo = 0, hi = 0; std::string unit; std::string port; };
struct Setup {
    bool saved = false;                  // the owner has saved this group (else: today's behaviour)
    std::vector<std::string> inUse;      // empty = every port the radio has
    std::string def;                     // the default antenna; "" = the first port the radio lists
    bool autoSwitch = false;
    bool returnDefault = false;
    std::vector<Row> rows;               // first match wins
    bool hfDual = false;                 // an Airspy HF+ that is a DUAL PORT (owner says so — see bandInputsFor)
};

inline bool sameName(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i])) return false;
    return true;
}

/** Is `port` one of the ports in use? (No list saved = all of them.) Case-insensitive: the typed list wrote "antenna c". */
inline bool inUse(const Setup& s, const std::string& port) {
    if (port.empty()) return false;
    if (s.inUse.empty()) return true;
    for (const auto& p : s.inUse) if (sameName(p, port)) return true;
    return false;
}

/** The default antenna: the owner's, else the first in-use port of the radio's own list (`radioPorts`), else "". */
inline std::string defaultPort(const Setup& s, const std::vector<std::string>& radioPorts) {
    if (!s.def.empty() && inUse(s, s.def)) return s.def;
    for (const auto& p : radioPorts) if (inUse(s, p)) return p;
    return std::string();
}

/** The stored blob → a cleaned setup. "" / malformed = not saved. */
inline Setup parse(const std::string& blob) {
    Setup out;
    if (blob.empty() || blob.size() > kMaxBlobBytes) return out;
    antswitch::Json j;
    try {
        antswitch::Parser ps(blob);
        if (!ps.parse(j) || j.kind != antswitch::Json::Obj) return out;
    } catch (...) { return out; }   // ★ the reader's \u uses stoul, which throws on "\uZZZZ"
    out.saved = true;
    if (const auto* a = j.get("inUse"); a && a->kind == antswitch::Json::Arr)
        for (const auto& e : a->a) {
            if (e.kind != antswitch::Json::Str || out.inUse.size() >= kMaxPorts) continue;
            const std::string p = portnames::clean(e.s, kMaxPortBytes);
            if (!p.empty() && std::none_of(out.inUse.begin(), out.inUse.end(), [&](const std::string& x) { return x == p; }))
                out.inUse.push_back(p);
        }
    out.def = portnames::clean(j.str("default"), kMaxPortBytes);
    if (!out.def.empty() && !inUse(out, out.def)) out.def.clear();   // ★ a default that is not in use is no default
    if (const auto* a = j.get("auto"); a && a->kind == antswitch::Json::Bool) out.autoSwitch = a->b;
    if (const auto* a = j.get("returnDefault"); a && a->kind == antswitch::Json::Bool) out.returnDefault = a->b;
    if (const auto* a = j.get("hfDual"); a && a->kind == antswitch::Json::Bool) out.hfDual = a->b;
    if (const auto* rs = j.get("rows"); rs && rs->kind == antswitch::Json::Arr)
        for (const auto& e : rs->a) {
            if (e.kind != antswitch::Json::Obj || out.rows.size() >= kMaxRows) continue;
            const auto* lo = e.get("lo");
            const auto* hi = e.get("hi");
            if (!lo || !hi || lo->kind != antswitch::Json::Num || hi->kind != antswitch::Json::Num) continue;
            Row r;
            r.lo = lo->n; r.hi = std::min(hi->n, kTop);
            if (!std::isfinite(r.lo) || !std::isfinite(r.hi) || r.lo < 0 || r.hi <= r.lo) continue;   // ★ from < to
            r.port = portnames::clean(e.str("port"), kMaxPortBytes);
            if (r.port.empty()) continue;
            const std::string u = e.str("unit");
            r.unit = (u == "kHz" || u == "MHz" || u == "GHz") ? u : std::string();
            out.rows.push_back(r);
        }
    return out;
}

namespace detail {
inline std::string num(double v) { char b[40]; std::snprintf(b, sizeof b, "%.0f", v); return b; }
}  // namespace detail

/** The stored form; "" when not saved (an untouched radio writes nothing). */
inline std::string toJson(const Setup& s) {
    if (!s.saved) return std::string();
    std::string o = "{\"inUse\":[";
    for (size_t i = 0; i < s.inUse.size(); ++i) o += (i ? ",\"" : "\"") + portnames::esc(s.inUse[i]) + "\"";
    o += "],\"default\":\"" + portnames::esc(s.def) + "\",\"auto\":" + (s.autoSwitch ? "true" : "false")
       + ",\"returnDefault\":" + (s.returnDefault ? "true" : "false")
       + (s.hfDual ? ",\"hfDual\":true" : "") + ",\"rows\":[";
    for (size_t i = 0; i < s.rows.size(); ++i) {
        const Row& r = s.rows[i];
        o += std::string(i ? "," : "") + "{\"lo\":" + detail::num(r.lo) + ",\"hi\":" + detail::num(r.hi)
           + (r.unit.empty() ? std::string() : ",\"unit\":\"" + r.unit + "\"") + ",\"port\":\"" + portnames::esc(r.port) + "\"}";
    }
    return o + "]}";
}

inline std::string normalise(const std::string& blob) { return toJson(parse(blob)); }

/** Is the automatic switch on? The saved toggle; never saved → on exactly when the old free text is set (back-compat). */
inline bool autoOn(const Setup& s, const std::string& legacyMap) { return s.saved ? s.autoSwitch : !legacyMap.empty(); }

/** The rules the automatic switch follows, in first-match order, ports not in use left out. Off → none. Saved → its
 *  rows; never saved → the old free text exactly as before. */
inline vibebands::AntennaRules effectiveRules(const Setup& s, const std::string& legacyMap) {
    vibebands::AntennaRules out;
    if (!autoOn(s, legacyMap)) return out;
    if (s.saved) {
        for (const auto& r : s.rows) {
            if (!inUse(s, r.port)) continue;
            vibebands::AntennaRule a; a.band.lo = r.lo; a.band.hi = r.hi; a.port = r.port;
            out.push_back(a);
        }
        return out;
    }
    for (const auto& a : vibebands::parseAntennaList(legacyMap)) out.push_back(a);
    return out;
}

/** ★★★ THE ANTENNA THE SERVER WANTS AT `hz`, or "" for "leave it where it is": the first row that covers it, else
 *  (saved, auto on) the default antenna, else nothing. `radioPorts` = the radio's own list (for the default). Never asks
 *  the listener lock. */
inline std::string pickAt(const Setup& s, const std::string& legacyMap, double hz,
                          const std::vector<std::string>& radioPorts = {}) {
    if (!autoOn(s, legacyMap)) return std::string();
    const std::string hit = vibebands::antennaAt(effectiveRules(s, legacyMap), hz);
    if (!hit.empty()) return hit;
    return s.saved ? defaultPort(s, radioPorts) : std::string();
}

/** Where "return to default antenna after user leaves" goes: "" = do nothing (option off, never saved, no default) or
 *  — auto on — let the rows decide for wherever the next listener tunes (the caller just ends the manual hold). */
inline std::string returnTarget(const Setup& s, const std::string& legacyMap, const std::vector<std::string>& radioPorts) {
    if (!s.saved || !s.returnDefault || autoOn(s, legacyMap)) return std::string();
    return defaultPort(s, radioPorts);
}

/** "Allow users to manually change antenna" (= !antennaPortLocked). May THIS request move the aerial to `port`?
 *  Locked → only a signed-in admin; never to a port the owner has taken out of use (admin or not). */
inline bool listenerMaySwitch(const Setup& s, bool locked, bool admin, const std::string& port) {
    if (!inUse(s, port)) return false;
    return !locked || admin;
}

/** ★ THE MANUAL CHOICE STANDS UNTIL THE BAND'S ANSWER CHANGES (saved setups only — an unconfigured or free-text radio
 *  keeps today's tick, which re-asserts the rule). Remembered: a manual choice is in force, and what the band wanted at
 *  that moment; a different answer later (the dial moved into another row) ends it. */
struct ManualHold {
    bool active = false;
    bool learning = false;          // chosen, and the band's answer not yet seen (the message path does not know it)
    std::string wantAtChoice;
    void choose(const std::string& wantNow) { active = true; learning = false; wantAtChoice = wantNow; }
    void chooseNow() { active = true; learning = true; wantAtChoice.clear(); }
    void clear() { active = false; learning = false; wantAtChoice.clear(); }
    /** True = leave the aerial alone this time. */
    bool holds(const std::string& wantNow) {
        if (!active) return false;
        if (learning) { learning = false; wantAtChoice = wantNow; return true; }
        if (sameName(wantNow, wantAtChoice)) return true;
        clear();
        return false;
    }
};

/** hwinfo's `antennaPorts` value, or "" when there is nothing to say (an unconfigured radio publishes nothing new). */
inline std::string hwinfoJson(const Setup& s, const std::string& legacyMap, const std::vector<std::string>& radioPorts = {}) {
    const auto rs = effectiveRules(s, legacyMap);
    if (rs.empty() && !s.saved) return std::string();
    const bool on = autoOn(s, legacyMap);
    const std::string def = s.saved ? defaultPort(s, radioPorts) : std::string();
    std::string o = std::string("{\"auto\":") + (on ? "true" : "false") + ",\"default\":\"" + portnames::esc(def) + "\",\"rules\":[";
    for (size_t i = 0; i < rs.size() && i < 64; ++i)
        o += (i ? ",[\"" : "[\"") + portnames::esc(portnames::clean(rs[i].port, kMaxPortBytes)) + "\","
           + detail::num(rs[i].band.lo) + "," + detail::num(std::min(rs[i].band.hi, kTop)) + "]";
    return o + "]}";
}

/** hwinfo's radio object with `antennaPorts` added — only when the radio LISTED ports (as portnames::withNames). */
inline std::string withPorts(const std::string& caps, const std::string& portsJson) {
    if (portsJson.size() < 2 || caps.empty() || caps.back() != '}') return caps;
    if (caps.find(",\"antennas\":[\"") == std::string::npos && caps.find("{\"antennas\":[\"") == std::string::npos) return caps;
    if (caps.find("\"antennaPorts\":") != std::string::npos) return caps;
    std::string out = caps;
    out.insert(out.size() - 1, ",\"antennaPorts\":" + portsJson);
    return out;
}

/** The `antennas` array of a hwinfo radio object: [first, last] byte offsets of the '[' … ']', or npos. */
inline std::pair<size_t, size_t> antennasSpan(const std::string& caps) {
    const std::string key = "\"antennas\":[";
    size_t k = caps.find(key);
    while (k != std::string::npos && k > 0 && caps[k - 1] != ',' && caps[k - 1] != '{') k = caps.find(key, k + 1);
    if (k == std::string::npos) return { std::string::npos, std::string::npos };
    const size_t a = k + key.size() - 1;
    bool inStr = false;
    for (size_t e = a + 1; e < caps.size(); ++e) {
        const char c = caps[e];
        if (inStr) { if (c == '\\') ++e; else if (c == '"') inStr = false; }
        else if (c == '"') inStr = true;
        else if (c == ']') return { a, e };
    }
    return { std::string::npos, std::string::npos };
}

/** The radio's own port list from its hwinfo object (empty when it lists none). */
inline std::vector<std::string> portsOf(const std::string& caps) {
    std::vector<std::string> out;
    const auto sp = antennasSpan(caps);
    if (sp.first == std::string::npos) return out;
    antswitch::Json j;
    const std::string arr = caps.substr(sp.first, sp.second - sp.first + 1);   // ★ Parser keeps a REFERENCE: no temporary
    try {
        antswitch::Parser ps(arr);
        if (!ps.parse(j) || j.kind != antswitch::Json::Arr) return out;
    } catch (...) { return out; }
    for (const auto& v : j.a) if (v.kind == antswitch::Json::Str) out.push_back(v.s);
    return out;
}

/** ★★ "UNTICKED PORTS ARE HIDDEN EVERYWHERE": hwinfo's `antennas` cut to the ports in use (in the radio's order), with
 *  the radio's whole list kept as `antennasAll` — the setup page offers every port to tick, listeners see only these.
 *  Nothing saved / everything in use / no list → unchanged. A cut that would leave none keeps the radio's list (a
 *  config naming ports this radio does not have must not hide the ones it does). */
inline std::string withInUse(const std::string& caps, const Setup& s) {
    if (s.inUse.empty() || caps.empty() || caps.back() != '}') return caps;
    if (caps.find("\"antennasAll\":") != std::string::npos) return caps;
    const auto sp = antennasSpan(caps);
    if (sp.first == std::string::npos) return caps;
    const std::vector<std::string> all = portsOf(caps);
    std::vector<std::string> keep;
    for (const auto& p : all) if (inUse(s, p)) keep.push_back(p);
    if (all.size() < 2 || keep.size() == all.size() || keep.empty()) return caps;
    auto list = [](const std::vector<std::string>& v) {
        std::string o = "[";
        for (size_t i = 0; i < v.size(); ++i) o += (i ? ",\"" : "\"") + portnames::esc(v[i]) + "\"";
        return o + "]";
    };
    std::string out = caps.substr(0, sp.first) + list(keep) + caps.substr(sp.second + 1);
    out.insert(out.size() - 1, ",\"antennasAll\":" + list(all));
    return out;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  ★★★ THREE KINDS OF AERIAL INPUT (Stuart 2026-12-03) — hwinfo `antennaMode`, so the setup page and both clients draw
//      the right layout and never a dead control:
//    "switchable"  ≥2 ports the server chooses between (RSPdx A/B/C, RSP2 A/B/Hi-Z, RSPduo tuners, USRP RX2 / TX/RX):
//                  the whole Antenna ports group, and a listener selector.
//    "band-fixed"  inputs the HARDWARE picks by frequency (an Airspy HF+ Dual Port: HF ≤31 MHz, VHF 60–260 MHz; an RX888
//                  once its tuner input exists): one details block per input ("HF Antenna", "VHF Antenna"), NO switching
//                  controls at all, and listeners see which input serves the dial, read-only. `bandInputs` lists them.
//    "single"      everything else — today's single block, unchanged (every RTL, an HF+ Discovery, today's RX888).
//  ★ Adding a band-fixed input later is one more entry in bandInputsFor — nothing else learns anything.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────

struct BandInput { std::string name; double lo, hi; };

/** The band inputs a radio has. ★ An Airspy HF+ DUAL PORT has an HF and a V/UHF input, chosen by the radio by frequency;
 *  the HF+ Discovery has one input for both. libairspyhf reports no model (board id 1 for both, model() says "Airspy
 *  HF+"), so the OWNER says which it is (`hfDual`, a tick shown only for an HF+). Windows from airspyhf_source.cpp
 *  tuneRangeContains: 0.5 kHz–31 MHz and 60–260 MHz. ★ The RX888: one HF input today (direct sampling); when its
 *  R828D tuner path is built, its entry goes here as {"HF",…},{"VHF",…}. */
inline std::vector<BandInput> bandInputsFor(const std::string& driver, const Setup& s) {
    if (driver == "airspyhf" && s.hfDual) return { { "HF", 500.0, 31.0e6 }, { "VHF", 60.0e6, 260.0e6 } };
    return {};
}

/** The input that serves `hz`, or "" (in the hole between them, or no inputs). */
inline std::string bandInputAt(const std::vector<BandInput>& in, double hz) {
    for (const auto& b : in) if (hz >= b.lo && hz <= b.hi) return b.name;
    return std::string();
}

inline const char* antennaMode(size_t switchablePorts, size_t bandInputs) {
    return bandInputs >= 2 ? "band-fixed" : switchablePorts >= 2 ? "switchable" : "single";
}

/** hwinfo's radio object with `antennaMode` (always) and `bandInputs` (band-fixed only) added. Call BEFORE withInUse:
 *  the mode is the radio's, whatever the owner has ticked. */
inline std::string withMode(const std::string& caps, const std::vector<BandInput>& inputs) {
    if (caps.empty() || caps.back() != '}' || caps.find("\"antennaMode\":") != std::string::npos) return caps;
    const size_t ports = portsOf(caps).size();
    const char* mode = antennaMode(ports, inputs.size());
    std::string add = std::string(caps.size() > 2 ? "," : "") + "\"antennaMode\":\"" + mode + "\"";
    if (inputs.size() >= 2) {
        add += ",\"bandInputs\":[";
        for (size_t i = 0; i < inputs.size(); ++i)
            add += std::string(i ? "," : "") + "{\"name\":\"" + portnames::esc(inputs[i].name) + "\",\"lo\":"
                 + detail::num(inputs[i].lo) + ",\"hi\":" + detail::num(inputs[i].hi) + "}";
        add += "]";
    }
    std::string out = caps;
    out.insert(out.size() - 1, add);
    return out;
}

}  // namespace antports
}  // namespace vibe
