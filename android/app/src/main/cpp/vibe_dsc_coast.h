// vibe_dsc_coast.h — DSC COAST STATIONS ON THE MAP (V12, 2026-11-30; Stuart: "yes do the same as we do for the hfdl
// stations"). docs/v12/DSC-COAST.md.
//
// ★★★ WHY. On HF most DSC calls are TEST calls between ships and coast stations ("SAFETY TEST · to coast station
//     002241022 (Spain) · from 374270000 (Panama) · acknowledgement requested"). A test call carries no position, so the
//     DSC layer — positions sent in calls — stayed empty on a station that hears dozens of calls a day. The COAST STATION
//     has a published position, as an HFDL ground station has. So, as the AIR & SEA map's HFDL STATIONS layer draws the
//     ground stations heard, its DSC COAST STATIONS layer draws the coast stations heard:
//       · a coast station is HEARD when it is in a call this server decoded — as the SENDER (its own call: an
//         acknowledgement, a test, a relay) or as the ADDRESSEE (a ship called it). The answer says which, and how often.
//       · its card has its last calls (time, frequency, the call's own line).
//       · the SHIP in such a call is listed WITHOUT a position — never invented — with "called <coast station>" (or
//         "called by …"), and the server's DSC ship list carries the link so the web and app lists can show it.
//
// ★★★ THE GALLERY IS THE SOURCE OF TRUTH — no second store (the NAVTEX map's rule, vibe_navtex_map.h). Every call this
//     server heard on any radio is a line of the day's DSC log for its frequency (vibe_dsc_gallery.h: "day-YYYYMMDD-<Hz>",
//     "HH:MM:SS  8414.5 kHz  <the call's line>"). This file reads those lines back. The line is dsc::describe()'s own
//     text, so the parse below reads exactly what that writes ("to coast station 00MIDxxxx (Country)", "from <MMSI>") —
//     scripts' test-dsc-coast builds calls, describes them and reads them back, so the two cannot drift apart unseen.
//     When the gallery's cap evicts a day's log its calls go from the map too (ALL = everything still in the gallery).
//
// ★ THE TABLE (vibe_dsc_coast_table.h) — the ITU's published coast-station list (MARS, List IV), facts only. A coast
//   station heard that the table does not have is still listed ("heard, not placed") — with its MMSI and its MID's
//   country — never placed by guess.
//
// ★★ NO COUNT CAPS (Stuart 11-29, feedback_no_map_count_caps): every coast station heard is drawn; the ship list's
//    ceiling is the box's RAM share (vibe_map_ceiling.h), and the answer says "of" when it trims. A card's LAST calls are
//    the newest kRecent — a card, not the map.
#pragma once
#include "vibe_dsc_coast_table.h"
#include "vibe_maritime_mid.h"
#include "vibe_map_ceiling.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace vibe {
namespace dsccoast {

static constexpr size_t kRecent = 12;   ///< the last calls on a coast station's card

/** The table's row for a nine-digit coast-station MMSI, or null. Binary search (the table is in MMSI order). */
inline const Station* find(const std::string& mmsi) {
    if (mmsi.size() != 9) return nullptr;
    size_t n = 0; const Station* t = table(n);
    size_t lo = 0, hi = n;
    while (lo < hi) {
        const size_t mi = (lo + hi) / 2;
        const int c = std::strcmp(t[mi].mmsi, mmsi.c_str());
        if (c == 0) return &t[mi];
        if (c < 0) lo = mi + 1; else hi = mi;
    }
    return nullptr;
}
inline bool isCoast(const std::string& d9) { int m = -1; return mid::kindOf(d9, m) == mid::Kind::Coast; }
inline bool isShip(const std::string& d9) { int m = -1; return mid::kindOf(d9, m) == mid::Kind::Ship; }

// ── one call's line → who called whom ────────────────────────────────────────────────────────────────────────────────
/** What a call's line says about the stations in it. `to` / `from`: the nine digits after "to " / "from " (any kind —
 *  "coast station ", "group ", "handheld " … are skipped to the digits), "" where the call has none (all ships, an area,
 *  a distress alert's "MMSI …"). `what`: the call's first part ("SAFETY TEST", "DISTRESS RELAY", "ROUTINE"). */
struct Parties { std::string what, to, from; };
inline bool nineDigits(const std::string& s, size_t p) {
    if (p + 9 > s.size()) return false;
    for (size_t k = 0; k < 9; ++k) if (s[p + k] < '0' || s[p + k] > '9') return false;
    return p + 9 == s.size() || s[p + 9] < '0' || s[p + 9] > '9';
}
/** The MMSI a part names after `head` ("to ", "from "): "to coast station 002241022 (Spain)" → 002241022. */
inline std::string partyOf(const std::string& part, const char* head) {
    const size_t h = std::strlen(head);
    if (part.compare(0, h, head) != 0) return "";
    size_t p = h;
    // the kind words describeMmsi puts before the digits (mid::kindWord): letters, spaces and hyphens only
    while (p < part.size() && !(part[p] >= '0' && part[p] <= '9')) {
        const char c = part[p];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == ' ' || c == '-')) return "";
        if (p - h > 32) return "";
        ++p;
    }
    return nineDigits(part, p) ? part.substr(p, 9) : std::string();
}
/** A call's line (dsc::describe's text, " · " between its parts) → its parties. */
inline Parties parties(const std::string& line) {
    static const std::string dot = " \xc2\xb7 ";
    Parties r;
    size_t p = 0;
    bool first = true;
    while (p <= line.size()) {
        size_t e = line.find(dot, p);
        if (e == std::string::npos) e = line.size();
        const std::string part = line.substr(p, e - p);
        if (first) { r.what = part; first = false; }
        else if (r.to.empty() && part.compare(0, 3, "to ") == 0) r.to = partyOf(part, "to ");
        else if (r.from.empty() && part.compare(0, 5, "from ") == 0) r.from = partyOf(part, "from ");
        if (e == line.size()) break;
        p = e + dot.size();
    }
    return r;
}

// ── a day's log line ─────────────────────────────────────────────────────────────────────────────────────────────────
/** "14:32:07  8414.5 kHz  SAFETY TEST · …" → seconds into the day, the frequency (kHz) and the call's line. False for
 *  anything else (the log's header, "(N positioned calls … not pinned)"). */
inline bool logLine(const std::string& l, int& secOfDay, double& khz, std::string& call) {
    if (l.size() < 12 || l[2] != ':' || l[5] != ':' || l[8] != ' ' || l[9] != ' ') return false;
    for (int k : { 0, 1, 3, 4, 6, 7 }) if (l[(size_t)k] < '0' || l[(size_t)k] > '9') return false;
    secOfDay = ((l[0] - '0') * 10 + (l[1] - '0')) * 3600 + ((l[3] - '0') * 10 + (l[4] - '0')) * 60 + (l[6] - '0') * 10 + (l[7] - '0');
    if (secOfDay >= 86400) return false;
    size_t p = 10;
    khz = 0;
    // the frequency as freqText writes it: "2187.5 kHz" or "156.525 MHz"
    const size_t sp = l.find(' ', p);
    if (sp == std::string::npos) return false;
    const double v = std::atof(l.substr(p, sp - p).c_str());
    if (l.compare(sp, 6, " kHz  ") == 0) { khz = v; p = sp + 6; }
    else if (l.compare(sp, 6, " MHz  ") == 0) { khz = v * 1000.0; p = sp + 6; }
    else return false;
    if (p >= l.size() || l[p] == '(') return false;
    call = l.substr(p);
    return !call.empty();
}

// ── the fold ─────────────────────────────────────────────────────────────────────────────────────────────────────────
struct Recent { int64_t t; double khz; std::string line; bool sent; };
struct ShipLink { std::string mmsi; int64_t t = 0; uint32_t n = 0; bool calledBy = false; };   ///< calledBy: the coast station called the ship
struct Agg {
    std::string mmsi;
    uint32_t n = 0, sent = 0, recv = 0;
    int64_t first = 0, last = 0;
    std::set<long> khz10;               ///< the frequencies heard on, in tenths of a kHz
    std::vector<Recent> recent;         ///< newest first, at most kRecent
    std::map<std::string, ShipLink> ships;
};
/** A SHIP heard in a call with a coast station: listed without a position, with the coast station it called (or that
 *  called it) last. */
struct Ship { std::string mmsi; int64_t t = 0; uint32_t n = 0; std::string coast; bool calledBy = false; std::string line; double khz = 0; };
struct Result {
    std::vector<Agg> stations;          ///< newest heard first
    std::vector<Ship> ships;            ///< newest first, at most shipCeiling()
    uint64_t calls = 0, shipsAll = 0;   ///< calls that named a coast station; ships before the ceiling
    int64_t oldest = 0;
};
/** ★ The ships kept: the box's RAM share (≈ 512 B a row in the fold and the answer), never fewer than 2 048. */
inline size_t shipCeiling() { return mapceil::rows(512, 2048, 65536); }

class Fold {
public:
    explicit Fold(int64_t since) : since_(since) {}
    /** One call, heard at `t` (UTC seconds) on `khz`. */
    void add(int64_t t, double khz, const std::string& line) {
        if (t < since_) return;
        const Parties p = parties(line);
        const bool toC = isCoast(p.to), fromC = isCoast(p.from);
        if (!toC && !fromC) return;
        ++res_.calls;
        if (!res_.oldest || t < res_.oldest) res_.oldest = t;
        if (fromC) take(p.from, true, p.to, t, khz, line);
        if (toC) take(p.to, false, p.from, t, khz, line);
        // the ship in it (the other party, a ship's MMSI)
        const std::string& coast = toC ? p.to : p.from;
        const std::string& other = toC ? p.from : p.to;
        if (isShip(other)) {
            Ship& s = ships_[other];
            if (s.mmsi.empty()) s.mmsi = other;
            ++s.n;
            if (t >= s.t) { s.t = t; s.coast = coast; s.calledBy = !toC; s.line = line; s.khz = khz; }
        }
    }
    Result finish() {
        for (auto& kv : by_) {
            Agg& a = kv.second;
            std::sort(a.recent.begin(), a.recent.end(), [](const Recent& x, const Recent& y) { return x.t > y.t; });
            res_.stations.push_back(std::move(a));
        }
        std::sort(res_.stations.begin(), res_.stations.end(), [](const Agg& x, const Agg& y) { return x.last > y.last || (x.last == y.last && x.mmsi < y.mmsi); });
        res_.shipsAll = ships_.size();
        for (auto& kv : ships_) res_.ships.push_back(std::move(kv.second));
        std::sort(res_.ships.begin(), res_.ships.end(), [](const Ship& x, const Ship& y) { return x.t > y.t || (x.t == y.t && x.mmsi < y.mmsi); });
        const size_t cap = shipCeiling();
        if (res_.ships.size() > cap) res_.ships.resize(cap);
        by_.clear(); ships_.clear();
        return std::move(res_);
    }
private:
    void take(const std::string& coast, bool sent, const std::string& other, int64_t t, double khz, const std::string& line) {
        Agg& a = by_[coast];
        if (a.mmsi.empty()) a.mmsi = coast;
        ++a.n; (sent ? a.sent : a.recv)++;
        if (!a.first || t < a.first) a.first = t;
        if (t > a.last) a.last = t;
        if (khz > 0 && a.khz10.size() < 64) a.khz10.insert(std::lround(khz * 10));
        // ★ the last kRecent: kept trimmed as the fold goes (a busy week is thousands of calls a station)
        if (a.recent.size() < kRecent || t > a.recent.back().t) {
            a.recent.push_back({ t, khz, line, sent });
            std::sort(a.recent.begin(), a.recent.end(), [](const Recent& x, const Recent& y) { return x.t > y.t; });
            if (a.recent.size() > kRecent) a.recent.pop_back();
        }
        if (isShip(other)) {
            ShipLink& s = a.ships[other];
            if (s.mmsi.empty()) s.mmsi = other;
            ++s.n;
            if (t >= s.t) { s.t = t; s.calledBy = sent; }
        }
    }
    int64_t since_;
    std::map<std::string, Agg> by_;
    std::unordered_map<std::string, Ship> ships_;
    Result res_;
};

/** ★ A day's log, whole: its day (UTC seconds of its midnight, the item's "t") and its text. */
inline void foldLog(Fold& f, int64_t dayStart, const std::string& text) {
    size_t p = 0;
    std::string call;
    while (p < text.size()) {
        size_t e = text.find('\n', p);
        if (e == std::string::npos) e = text.size();
        int sod = 0; double khz = 0;
        if (logLine(text.substr(p, e - p), sod, khz, call)) f.add(dayStart + sod, khz, call);
        p = e + 1;
    }
}

/** ★ Which gallery items are DSC day logs, and their day: an index line of kind "dsc" whose slot is "day-YYYYMMDD-…".
 *  False for a distress / position item (its call is in the day's log as well — read once). */
inline bool dayLogOf(const std::string& indexLine, std::string& file, int64_t& dayStart) {
    auto str = [&](const char* key, std::string& out) {
        const std::string k = std::string("\"") + key + "\":\"";
        const size_t p = indexLine.find(k);
        if (p == std::string::npos) return false;
        const size_t q = indexLine.find('"', p + k.size());
        if (q == std::string::npos) return false;
        out = indexLine.substr(p + k.size(), q - p - k.size());
        return true;
    };
    std::string k, s;
    if (!str("k", k) || k != "dsc" || !str("s", s) || s.compare(0, 4, "day-") != 0 || !str("f", file) || file.empty()) return false;
    const size_t tp = indexLine.find("\"t\":");
    if (tp == std::string::npos) return false;
    dayStart = std::atoll(indexLine.c_str() + tp + 4);
    dayStart -= ((dayStart % 86400) + 86400) % 86400;   // ★ the log's own midnight (its "t" is written as the day's start)
    return dayStart > 0;
}

// ── the answer ───────────────────────────────────────────────────────────────────────────────────────────────────────
inline std::string jesc(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o;
}
/** {"now","since","calls","oldest","stations":[…],"ships":[…],"shipsAll"} — /vibeserver/gallery/dsc-coast.json. */
inline std::string toJson(const Result& r, int64_t now, long since) {
    char b[320];
    std::snprintf(b, sizeof b, "{\"now\":%lld,\"since\":%ld,\"calls\":%llu,\"oldest\":%lld,\"source\":\"%s\",\"stations\":[",
                  (long long)now, since, (unsigned long long)r.calls, (long long)r.oldest, kSource);
    std::string o = b;
    bool firstS = true;
    for (const auto& a : r.stations) {
        if (!firstS) o += ',';
        firstS = false;
        std::string iso;
        const std::string country = mid::countryOf(a.mmsi, &iso);
        const Station* st = find(a.mmsi);
        o += "{\"mmsi\":\"" + a.mmsi + "\",\"country\":\"" + jesc(country) + "\",\"iso\":\"" + jesc(iso) + "\"";
        if (st) {
            o += ",\"name\":\"" + jesc(st->name) + "\"" + (st->site && *st->site ? ",\"site\":\"" + jesc(st->site) + "\"" : std::string());
            // ★ placed only where the list gives a readable position — never guessed
            if (std::isfinite(st->lat) && std::isfinite(st->lon)) { std::snprintf(b, sizeof b, ",\"lat\":%.4f,\"lon\":%.4f", st->lat, st->lon); o += b; }
        }
        std::snprintf(b, sizeof b, ",\"n\":%u,\"sent\":%u,\"recv\":%u,\"first\":%lld,\"last\":%lld,\"khz\":[", a.n, a.sent, a.recv, (long long)a.first, (long long)a.last);
        o += b;
        bool fk = true;
        for (long k : a.khz10) { std::snprintf(b, sizeof b, "%s%.1f", fk ? "" : ",", k / 10.0); o += b; fk = false; }
        o += "],\"recent\":[";
        bool fr = true;
        for (const auto& c : a.recent) {
            std::snprintf(b, sizeof b, "%s{\"t\":%lld,\"khz\":%.1f,\"sent\":%d,\"line\":\"", fr ? "" : ",", (long long)c.t, c.khz, c.sent ? 1 : 0);
            o += b; o += jesc(c.line); o += "\"}";
            fr = false;
        }
        o += "],\"ships\":[";
        // ★ the ships it worked, newest first
        std::vector<const ShipLink*> sl;
        sl.reserve(a.ships.size());
        for (const auto& kv : a.ships) sl.push_back(&kv.second);
        std::sort(sl.begin(), sl.end(), [](const ShipLink* x, const ShipLink* y) { return x->t > y->t; });
        bool fs = true;
        for (const auto* s : sl) {
            std::snprintf(b, sizeof b, "%s{\"mmsi\":\"%s\",\"t\":%lld,\"n\":%u,\"by\":%d,\"country\":\"", fs ? "" : ",", s->mmsi.c_str(), (long long)s->t, s->n, s->calledBy ? 1 : 0);
            o += b; o += jesc(mid::countryOf(s->mmsi)); o += "\"}";
            fs = false;
        }
        o += "]}";
    }
    std::snprintf(b, sizeof b, "],\"shipsAll\":%llu,\"ships\":[", (unsigned long long)r.shipsAll);
    o += b;
    bool fsh = true;
    for (const auto& s : r.ships) {
        const Station* st = find(s.coast);
        std::snprintf(b, sizeof b, "%s{\"mmsi\":\"%s\",\"t\":%lld,\"n\":%u,\"khz\":%.1f,\"coast\":\"%s\",\"by\":%d,\"country\":\"",
                      fsh ? "" : ",", s.mmsi.c_str(), (long long)s.t, s.n, s.khz, s.coast.c_str(), s.calledBy ? 1 : 0);
        o += b; o += jesc(mid::countryOf(s.mmsi)); o += "\",\"coastName\":\"";
        o += jesc(st ? std::string(st->name) : "coast station " + s.coast); o += "\",\"coastCountry\":\"";
        o += jesc(mid::countryOf(s.coast)); o += "\",\"line\":\""; o += jesc(s.line); o += "\"}";
        fsh = false;
    }
    o += "]}";
    return o;
}

} // namespace dsccoast
} // namespace vibe
