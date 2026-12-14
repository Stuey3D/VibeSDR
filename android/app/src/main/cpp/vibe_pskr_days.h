// vibe_pskr_days.h — ★★ 12-14 PSK REPORTER "CLOSE OF PLAY": one small record a UTC day of where this server stood when the
// day closed (Stuart 12-14: "the server could also save that snapshot every day for the gallery so I could in theory go back
// and see 12/12/26 and see that I sent 58000 was placed 49th and spotted 156 Countries and placed 32nd and then the band
// placements. Card could read totals at close of play 12/12/26 2359 UTC").
//
//  WHAT A DAY IS: the LAST ranking snapshot (vibe_spot_report.h ranks history) whose DATA TIME — the directory's own round
//  (psk.fetched), else our fetch — is inside that UTC day; normally the 23:30 round. Plus PSK Reporter's own 24 h totals as
//  they stood then (opt-in setting): the shared stats file's figures, only when fetched before 00:00 and within 2 h of it.
//  A day with no snapshot is never invented: no record, and the tab says the day is missing.
//
//  WHERE: <gallery>/.shared/pskr-day-YYYYMMDD.json — one small file a UTC day (~0.3–1.5 KB), beside the AMATEUR SPOTS band
//  ledger's hours-YYYYMMDD.jsonl (vibe_spot_ledger.h), counted in the gallery's space (Store::sideBytes counts .shared).
//  Written once, under the shared Lock (vibe_gallery_shared.h), temp + rename: two radio processes never write a day twice.
//  The record (one line of JSON):
//    {"v":1,"day":<00:00 UTC of the day, unix s>,"call":"G4ABC","t":<our fetch>,"data":<data time>,
//     ["psk":1,]["allKnown":1,]["all":{"reports":49,"reportsN":58000,"countries":32,"countriesN":156},]
//     "bands":{"40m":{"reports":12,"reportsN":9000,…},…},["wspr":{"40m":{"rank":3,"n":120},…},]
//     ["own":{"reports":58000,"countries":156,"fetched":<unix s>},]["rb":["160m","80m",…]]}
//   · our own places and counts only — never No. 50's bars (Stuart 12-14: a band outside the top 50 reads just "Not in
//     the top 50" in a saved day). "allKnown" = PSK Reporter's all-bands row was known that round (the directory sends
//     it whenever the call is in it), so a missing "all" then means NOT in the overall top 50, not "unknown".
//   · "rb" = the bands this server reported to PSK Reporter, only when the record was written within 2 h of the close
//     (a backfill hours later would be today's bands, not that day's).
//
//  WHEN: DayClock::tick (bgTick, every 2 s, each radio process) looks at most every kCheckSec and at once when the UTC day
//  turns — so a day is written in the first seconds after 00:00. Every complete day the 49 h history still holds and the
//  gallery does not have is written then, so a server down over midnight BACKFILLS on start.
//
//  KEPT: kKeepDays (400 days, the ledger's own ceiling) whatever the gallery's space does — the gallery's eviction only ever
//  removes ITEMS, never .shared files, and these are tiny (≤ ~0.6 MB a year). Unlike the band ledger they do NOT rotate
//  with the oldest item (Stuart wants to look a year back; a small gallery would otherwise lose them in weeks).
#pragma once
#include "vibe_gallery.h"
#include "vibe_gallery_shared.h"
#include "vibe_spot_report.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

namespace vibe {
namespace pskrdays {

static constexpr int64_t kDay = 86400;
static constexpr int64_t kKeepDays = 400;           ///< kept at least this long (≥ a year), whatever the gallery holds
static constexpr int64_t kCheckSec = 600;           ///< looked at this often (and at once when the UTC day turns)
static constexpr int64_t kOwnFreshSec = 2 * 3600;   ///< PSK Reporter's own totals count only if fetched this close to 00:00
static constexpr int64_t kBandsFreshSec = 2 * 3600; ///< "rb" only when written this soon after the close
static constexpr size_t kMaxRecord = 16384;

/** "pskr-day-20261212.json" for the day starting at `day`. */
inline std::string fileName(int64_t day) {
    const time_t t = (time_t)day; struct tm tmv{}; gmtime_r(&t, &tmv);
    char b[40]; std::snprintf(b, sizeof b, "pskr-day-%04d%02d%02d.json", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday);
    return b;
}
/** The name → its day's 00:00 UTC; -1 when it is not a day record. */
inline int64_t dayOfName(const std::string& n) {
    if (n.size() != 22 || n.compare(0, 9, "pskr-day-") != 0 || n.compare(17, 5, ".json") != 0) return -1;
    for (size_t i = 9; i < 17; i++) if (n[i] < '0' || n[i] > '9') return -1;
    struct tm tmv{};
    tmv.tm_year = std::atoi(n.substr(9, 4).c_str()) - 1900; tmv.tm_mon = std::atoi(n.substr(13, 2).c_str()) - 1; tmv.tm_mday = std::atoi(n.substr(15, 2).c_str());
    return (int64_t)timegm(&tmv);
}

// ── a minimal JSON reader for the directory's small answer (objects of objects of numbers) ──
namespace js {
inline void ws(const std::string& s, size_t& i) { while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i; }
/** Past one value (string-aware, nesting counted). False when malformed. */
inline bool skip(const std::string& s, size_t& i) {
    ws(s, i);
    if (i >= s.size()) return false;
    if (s[i] == '"') {
        for (++i; i < s.size(); ++i) { if (s[i] == '\\') { ++i; continue; } if (s[i] == '"') { ++i; return true; } }
        return false;
    }
    if (s[i] == '{' || s[i] == '[') {
        int depth = 0;
        for (; i < s.size(); ++i) {
            const char c = s[i];
            if (c == '"') { if (!skip(s, i)) return false; --i; continue; }
            if (c == '{' || c == '[') ++depth;
            else if (c == '}' || c == ']') { if (--depth == 0) { ++i; return true; } }
        }
        return false;
    }
    const size_t a = i;
    while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']' && s[i] != ' ' && s[i] != '\n' && s[i] != '\r' && s[i] != '\t') ++i;
    return i > a;
}
/** An object's members: key → the raw text of its value. Empty when `v` is not an object. */
inline std::vector<std::pair<std::string, std::string>> members(const std::string& v) {
    std::vector<std::pair<std::string, std::string>> out;
    size_t i = 0;
    ws(v, i);
    if (i >= v.size() || v[i] != '{') return out;
    ++i;
    for (int guard = 0; guard < 400; ++guard) {
        ws(v, i);
        if (i >= v.size() || v[i] == '}') break;
        if (v[i] != '"') return {};
        const size_t k0 = i;
        if (!skip(v, i)) return {};
        std::string key = v.substr(k0 + 1, i - k0 - 2);
        ws(v, i);
        if (i >= v.size() || v[i] != ':') return {};
        ++i; ws(v, i);
        const size_t a = i;
        if (!skip(v, i)) return {};
        out.emplace_back(std::move(key), v.substr(a, i - a));
        ws(v, i);
        if (i < v.size() && v[i] == ',') ++i;
    }
    return out;
}
inline std::string get(const std::string& obj, const char* key) {
    for (auto& m : members(obj)) if (m.first == key) return m.second;
    return "";
}
/** A whole number 0…1e12 (counts, places and unix times), else -1. */
inline long num(const std::string& v) {
    if (v.empty() || v.size() > 16) return -1;
    char* e = nullptr;
    const double d = std::strtod(v.c_str(), &e);
    if (!e || *e || !(d >= 0) || d > 1e12) return -1;
    return (long)std::llround(d);
}
}  // namespace js

/** A band name we keep ("40m", "2200m", "70cm"). */
inline bool bandKey(const std::string& b) {
    if (b.size() < 2 || b.size() > 8) return false;
    size_t i = 0; bool dig = false;
    while (i < b.size() && ((b[i] >= '0' && b[i] <= '9') || b[i] == '.')) { dig = dig || b[i] != '.'; ++i; }
    return dig && (b.compare(i, std::string::npos, "m") == 0 || b.compare(i, std::string::npos, "cm") == 0);
}
/** {"reports":12,"reportsN":9000,…} — only the named whole-number fields; "" when none. */
inline std::string figures(const std::string& obj, std::initializer_list<const char*> keys) {
    const auto mem = js::members(obj);
    std::string o;
    for (const char* k : keys) for (const auto& m : mem) if (m.first == k) {
        const long n = js::num(m.second);
        if (n < 0) continue;
        o += std::string(o.empty() ? "{" : ",") + "\"" + k + "\":" + std::to_string(n);
        break;
    }
    return o.empty() ? o : o + "}";
}
/** A band table: {"40m":{…},…} in the fixed band order, known names only. */
inline std::string bandTable(const std::string& obj, std::initializer_list<const char*> keys) {
    std::vector<std::pair<std::string, std::string>> v;
    for (const auto& m : js::members(obj)) {
        if (!bandKey(m.first)) continue;
        const std::string f = figures(m.second, keys);
        if (!f.empty()) v.emplace_back(m.first, f);
    }
    std::sort(v.begin(), v.end(), [](const std::pair<std::string, std::string>& a, const std::pair<std::string, std::string>& b) {
        const int x = spotreport::bandIndex(a.first), y = spotreport::bandIndex(b.first);
        const int xx = x < 0 ? 1000 : x, yy = y < 0 ? 1000 : y;
        return xx != yy ? xx < yy : a.first < b.first;
    });
    std::string o = "{";
    for (size_t i = 0; i < v.size(); i++) o += std::string(i ? "," : "") + "\"" + v[i].first + "\":" + v[i].second;
    return o + "}";
}

/** A snapshot's data time: the directory's round (psk.fetched), else our fetch. */
inline long dataTime(long t, const std::string& body) {
    const long f = js::num(js::get(js::get(body, "psk"), "fetched"));
    return f > 0 ? f : t;
}
/** A snapshot that carries anything to keep: a PSK Reporter or WSPR table. */
inline bool hasTables(const std::string& body) {
    const std::string p = js::get(body, "psk"), w = js::get(body, "wspr");
    return (!p.empty() && p[0] == '{') || (!w.empty() && w[0] == '{');
}

/** The record for `day` from the snapshot (t, body) — see the head of the file. `writtenAt` decides "rb". */
inline std::string record(int64_t day, const spotreport::Reporter::DaySource& src, long t, const std::string& body, int64_t writtenAt) {
    std::string o = "{\"v\":1,\"day\":" + std::to_string((long long)day) + ",\"call\":\"" + gallery::jsonEsc(src.call) + "\",\"t\":" + std::to_string(t)
                  + ",\"data\":" + std::to_string(dataTime(t, body));
    const std::string psk = js::get(body, "psk");
    if (!psk.empty() && psk[0] == '{') {
        o += ",\"psk\":1";
        const std::string all = js::get(psk, "all"), top = js::get(psk, "top50");
        const bool allKnown = (!all.empty() && all[0] == '{') || js::members(top).size() > 0;   // ★ pskrTab.ts overall()
        if (allKnown) o += ",\"allKnown\":1";
        const std::string a = figures(all, { "reports", "reportsN", "countries", "countriesN" });
        if (!a.empty()) o += ",\"all\":" + a;
        o += ",\"bands\":" + bandTable(js::get(psk, "bands"), { "reports", "reportsN", "countries", "countriesN" });
    }
    const std::string ws = js::get(body, "wspr");
    if (!ws.empty() && ws[0] == '{') {
        const std::string w = bandTable(js::get(ws, "bands"), { "rank", "n" });
        if (w != "{}") o += ",\"wspr\":" + w;
    }
    const int64_t close = day + kDay;
    const spotreport::OwnStats& own = src.own;
    if (src.stats && own.ok() && own.call == src.call && own.fetched < close && close - own.fetched <= kOwnFreshSec)
        o += ",\"own\":{\"reports\":" + std::to_string(own.reports24) + ",\"countries\":" + std::to_string(own.countries24)
           + ",\"fetched\":" + std::to_string(own.fetched) + "}";
    if (src.bandsKnown && writtenAt >= close && writtenAt - close <= kBandsFreshSec) {
        o += ",\"rb\":[";
        size_t n = 0;
        for (const auto& b : src.bands) if (bandKey(b)) o += std::string(n++ ? "," : "") + "\"" + b + "\"";
        o += "]";
    }
    return o + "}";
}

/** Every complete UTC day (ended by `now`) the snapshots hold → its record, oldest first. */
inline std::vector<std::pair<int64_t, std::string>> closes(const spotreport::Reporter::DaySource& src, int64_t now) {
    std::map<int64_t, std::pair<long, const std::string*>> last;   // day → (data time, …) of its last snapshot
    std::map<int64_t, long> lastT;
    for (const auto& s : src.snaps) {
        if (!hasTables(s.second)) continue;
        const long dt = dataTime(s.first, s.second);
        const int64_t day = (int64_t)dt - (int64_t)dt % kDay;
        if (day + kDay > now) continue;   // ★ not over yet
        auto it = last.find(day);
        // ★ the latest data time wins; the same round asked twice: the later fetch
        if (it == last.end() || dt > it->second.first || (dt == it->second.first && s.first >= lastT[day])) {
            last[day] = { dt, &s.second };
            lastT[day] = s.first;
        }
    }
    std::vector<std::pair<int64_t, std::string>> out;
    for (const auto& d : last) out.emplace_back(d.first, record(d.first, src, lastT[d.first], *d.second.second, now));
    return out;
}

/** Write each record whose day the gallery does not have yet. Returns how many were written. */
inline int writeMissing(const gallery::Store& st, const spotreport::Reporter::DaySource& src, int64_t now) {
    const std::string dir = gallery::sharedday::stateDir(st);
    if (dir.empty() || !st.enabled() || !src.on || src.call.empty()) return 0;
    const auto recs = closes(src, now);
    if (recs.empty()) return 0;
    gallery::sharedday::Lock fl(st.dir());
    ::mkdir(dir.c_str(), 0755);
    int n = 0;
    for (const auto& r : recs) {
        if (r.first + kDay <= now - kKeepDays * kDay) continue;
        const std::string p = dir + "/" + fileName(r.first);
        struct stat sb{};
        if (::stat(p.c_str(), &sb) == 0) continue;   // ★ never a day twice (whichever radio process wrote it)
        const std::string tmp = p + ".tmp." + std::to_string((long)::getpid());
        FILE* f = std::fopen(tmp.c_str(), "wb");
        if (!f) continue;
        const std::string text = r.second + "\n";
        const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
        if (std::fclose(f) == 0 && ok && ::rename(tmp.c_str(), p.c_str()) == 0) ++n;
        else ::unlink(tmp.c_str());
    }
    return n;
}

/** Records past kKeepDays go (and a torn temp file a day old). */
inline void prune(const gallery::Store& st, int64_t now) {
    const std::string dir = gallery::sharedday::stateDir(st);
    if (dir.empty()) return;
    const int64_t keepFrom = now - now % kDay - kKeepDays * kDay;
    gallery::sharedday::Lock fl(st.dir());
    if (DIR* dp = ::opendir(dir.c_str())) {
        std::vector<std::string> gone;
        while (dirent* e = ::readdir(dp)) {
            const std::string n = e->d_name;
            const int64_t d = dayOfName(n);
            if (d >= 0) { if (d + kDay <= keepFrom) gone.push_back(n); continue; }
            if (n.rfind("pskr-day-", 0) == 0 && n.find(".tmp.") != std::string::npos) {
                struct stat sb{};
                if (::stat((dir + "/" + n).c_str(), &sb) == 0 && now - (int64_t)sb.st_mtime > kDay) gone.push_back(n);
            }
        }
        ::closedir(dp);
        for (const auto& n : gone) ::unlink((dir + "/" + n).c_str());
    }
}

/** ★ The gallery's answer, /vibeserver/gallery/ranks-days.json: {"days":[record,…]} NEWEST FIRST, every day kept (no
 *  count cap — a year is ~400 small lines). Asked only when the PSK REPORTER tab opens. */
inline std::string listJson(const gallery::Store& st) {
    const std::string dir = gallery::sharedday::stateDir(st);
    std::vector<std::pair<int64_t, std::string>> days;
    if (DIR* dp = dir.empty() ? nullptr : ::opendir(dir.c_str())) {
        while (dirent* e = ::readdir(dp)) {
            const int64_t d = dayOfName(e->d_name);
            if (d >= 0) days.emplace_back(d, e->d_name);
        }
        ::closedir(dp);
    }
    std::sort(days.begin(), days.end(), [](const std::pair<int64_t, std::string>& a, const std::pair<int64_t, std::string>& b) { return a.first > b.first; });
    std::string o = "{\"days\":[";
    size_t n = 0;
    for (const auto& d : days) {
        FILE* f = std::fopen((dir + "/" + d.second).c_str(), "rb");
        if (!f) continue;
        char buf[kMaxRecord + 2];
        const size_t k = std::fread(buf, 1, sizeof buf - 1, f);
        std::fclose(f);
        std::string r(buf, k);
        while (!r.empty() && (r.back() == '\n' || r.back() == '\r')) r.pop_back();
        // ★ ours, but read back from disk: whole objects only, no markup, nothing over the cap
        if (k > kMaxRecord || r.size() < 2 || r.front() != '{' || r.back() != '}' || r.find('<') != std::string::npos || r.find('\n') != std::string::npos) continue;
        if (js::num(js::get(r, "day")) != (long)d.first) continue;
        o += (n++ ? "," : "") + r;
    }
    return o + "]}";
}

/** A radio process's clock for the day records: tick() it often (bgTick). It looks at most every kCheckSec, and at once
 *  when the UTC day turns, so a day is written in the first seconds after 00:00 — and on start, any day the history still
 *  holds (the backfill). Prunes once a day. */
class DayClock {
public:
    template <class SourceFn> void tick(const gallery::Store& st, int64_t now, SourceFn&& source) {
        const int64_t day = now - now % kDay;
        if (checked_ && day == day_ && now - checked_ < kCheckSec && now >= checked_) return;
        checked_ = now;
        if (day != day_) { day_ = day; prune(st, now); }
        if (!st.enabled()) return;
        const spotreport::Reporter::DaySource src = source();
        if (!src.on) return;
        written_ += writeMissing(st, src, now);
    }
    int written() const { return written_; }
private:
    int64_t checked_ = 0, day_ = 0;
    int written_ = 0;
};

}  // namespace pskrdays
}  // namespace vibe
