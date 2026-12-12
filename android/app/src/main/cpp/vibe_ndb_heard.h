// vibe_ndb_heard.h — THE NDB BEACONS THIS SERVER HAS HEARD, FOR THE AIR & SEA MAP (V12 2026-12-12; Stuart: "I'd like to
// see the NDB performance on the map too"). GET /vibeserver/gallery/ndb-heard.json?since=<seconds back>.
//
// ★★★ THE GALLERY IS THE SOURCE OF TRUTH — no second store (the NAVTEX and DSC COAST maps' rule). Every beacon any radio
//     here identified (a listener in NDB mode or background decoding, "DECODE EVERYTHING") is a line of that UTC day's
//     HEARD LOG card (vibe_ndb_gallery.h DayLog, slot "ndbsum-YYYY-MM-DD"). This file folds those cards — read back with
//     the writer's own parser, ndbgal::parseCard, so the two cannot drift apart — into ONE row per beacon (ident +
//     frequency): first heard the earliest, last heard the latest, best SNR the best, its station and position the
//     latest card's. When the gallery's cap evicts a day's card its beacons go from the map too (ALL = everything still
//     in the gallery).
//
// ★★ THE SERVER'S OWN DOUBTS ARE NOT DRAWN (the community map's rule, local_sdr_shim.cpp communitySection "b"): a row the
//    card marks "(unlikely: …)" is a listed match the server itself doubts — counted ("doubted"), never placed. A beacon
//    not in the published list has no position — counted ("unplaced"), never placed by guess.
// ★★ NO COUNT CAPS (Stuart 11-29, feedback_no_map_count_caps): the ceiling is the box's RAM share (vibe_map_ceiling.h),
//    and the answer says how many there were ("total") when it trims ("shown" < "total").
//
// The answer: {"now","since","total","shown","unplaced","doubted","beacons":[{"id","name","cc","khz","lat","lon","best",
//              "km","first","last"}]} — newest first; "km" = the distance the card recorded (absent when it had none).
#pragma once
#include "vibe_ndb_gallery.h"
#include "vibe_map_ceiling.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace vibe {
namespace ndbheard {

/** ★ The ceiling: one row is ≈ 200 bytes in the answer; at least 1 024, at most 16 384 (there are ~10 000 NDBs listed worldwide). */
inline size_t maxRows() { return vibe::mapceil::rows(2048, 1024, 16384); }

/** "ndbsum-2026-12-12" → its UTC day number (days since 1970-01-01); -1 when it is not a day card's slot. */
inline int64_t daySlot(const std::string& slot) {
    int y = 0, m = 0, d = 0;
    if (slot.rfind("ndbsum-", 0) != 0 || slot.size() != 17 || std::sscanf(slot.c_str() + 7, "%4d-%2d-%2d", &y, &m, &d) != 3) return -1;
    if (y < 2000 || y > 2200 || m < 1 || m > 12 || d < 1 || d > 31) return -1;
    // days_from_civil (H. Hinnant)
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}
/** The card's beacon list only: the clean-up's set-aside section (vibe_ndb_gallery_clean.h) is not the day's list. */
inline std::string listOf(std::string body) {
    const size_t sa = body.find(std::string("\n") + vibe::ndbgal::kSetAsideHeading + "\n");
    if (sa != std::string::npos) body.resize(sa + 1);
    return body;
}

struct Beacon {
    std::string ident, name, cc;
    double hz = 0, lat = NAN, lon = NAN, km = -1;
    float best = -99;
    int64_t first = 0, last = 0;
    bool placed() const { return std::isfinite(lat) && std::isfinite(lon) && !(lat == 0 && lon == 0); }
};

/** ★ The fold: cards in any order; rows heard before `from` (0 = everything) are left out. */
class Fold {
public:
    explicit Fold(int64_t from) : from_(from) {}
    void add(const std::vector<vibe::ndbgal::CardBeacon>& rows) {
        for (const auto& c : rows) {
            if (c.ident.empty() || c.hz <= 0 || (from_ > 0 && c.last < from_)) continue;
            const std::string k = c.ident + "@" + std::to_string((long long)std::lround(c.hz / 500.0));
            if (!c.unlikely.empty()) { doubted_.insert(k); continue; }   // ★ the server's own doubt: never placed
            auto it = by_.find(k);
            if (it == by_.end()) {
                Beacon b; b.ident = c.ident; b.name = c.name; b.cc = c.cc; b.hz = c.hz; b.lat = c.lat; b.lon = c.lon; b.km = c.km;
                b.best = c.best; b.first = c.first; b.last = c.last;
                by_.emplace(k, std::move(b));
                continue;
            }
            Beacon& b = it->second;
            if (c.last >= b.last) {   // ★ the latest card's details
                b.last = c.last; b.hz = c.hz;
                if (!c.name.empty()) b.name = c.name;
                if (!c.cc.empty()) b.cc = c.cc;
                if (std::isfinite(c.lat) && std::isfinite(c.lon)) { b.lat = c.lat; b.lon = c.lon; }
                if (c.km >= 0) b.km = c.km;
            }
            if (c.first < b.first) b.first = c.first;
            if (c.best > b.best) b.best = c.best;
        }
    }
    /** Every beacon, newest first. */
    std::vector<Beacon> beacons() const {
        std::vector<Beacon> v;
        v.reserve(by_.size());
        for (const auto& kv : by_) v.push_back(kv.second);
        std::sort(v.begin(), v.end(), [](const Beacon& a, const Beacon& b) { return a.last != b.last ? a.last > b.last : a.ident < b.ident; });
        return v;
    }
    /** Doubted beacons that were never heard as a clean match in the window. */
    size_t doubted() const { size_t n = 0; for (const auto& k : doubted_) if (!by_.count(k)) n++; return n; }
private:
    int64_t from_;
    std::map<std::string, Beacon> by_;
    std::set<std::string> doubted_;
};

/** At most `n` bytes, never cutting a UTF-8 character in two. */
inline std::string cut(const std::string& s, size_t n) {
    if (s.size() <= n) return s;
    size_t e = n;
    while (e > 0 && ((unsigned char)s[e] & 0xC0) == 0x80) e--;
    return s.substr(0, e);
}
inline std::string toJson(const Fold& f, int64_t now, long since, size_t cap = maxRows()) {
    using vibe::gallery::jsonEsc;
    const auto all = f.beacons();
    size_t total = 0, unplaced = 0, shown = 0;
    std::string rows;
    char b[256];
    for (const auto& r : all) {
        if (!r.placed()) { unplaced++; continue; }
        total++;
        if (shown >= cap) continue;
        std::snprintf(b, sizeof b, "%s{\"id\":\"%s\",\"khz\":%.3f,\"lat\":%.4f,\"lon\":%.4f,\"best\":%.0f,", shown ? "," : "",
                      jsonEsc(r.ident).c_str(), r.hz / 1e3, r.lat, r.lon, (double)r.best);
        rows += b;
        if (r.km >= 0) { std::snprintf(b, sizeof b, "\"km\":%.0f,", r.km); rows += b; }
        std::snprintf(b, sizeof b, "\"first\":%lld,\"last\":%lld,\"name\":\"", (long long)r.first, (long long)r.last);
        rows += b;
        rows += jsonEsc(cut(r.name, 80)) + "\",\"cc\":\"" + jsonEsc(cut(r.cc, 3)) + "\"}";
        shown++;
    }
    std::snprintf(b, sizeof b, "{\"now\":%lld,\"since\":%ld,\"total\":%zu,\"shown\":%zu,\"unplaced\":%zu,\"doubted\":%zu,\"beacons\":[",
                  (long long)now, since, total, shown, unplaced, f.doubted());
    return b + rows + "]}";
}

} // namespace ndbheard
} // namespace vibe
