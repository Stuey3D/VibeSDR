// vibe_spot_ledger.h — ★★ 12-11 THE AMATEUR SPOTS BAND LEDGER (Stuart 12-11: "every hour and live shows the full bands the
// server is set to decode at all times regardless of activity … 2200m at the top 10m at the bottom … even overnight when 10m
// isn't decoding anything you just see 10m 0 spots 0 countries" — "this is the gallery so the server should save it like
// that"). The SERVER records each hour's band table; the page draws what was saved and never invents the band list.
//
//  Where: <gallery>/.shared/hours-YYYYMMDD.jsonl — one file a UTC day, shared by every radio process on the machine (the
//  decoder logs are ONE per server across radios), appended under the shared Lock (vibe_gallery_shared.h). Two kinds of line:
//   • A BAND-HOUR's figures — written by Ft8SummaryTap::writeHour beside the hourly card it writes (an hour, or the part a
//     run heard): {"h":hour,"b":"40m","k":"ft8","s":spots,"c":countries,["p":1,]"f":card,["o":origin,]"hz":dial,["t":from,]
//     "ms":{"FT8":4922,…}} — the per-mode counts the card's text holds, so the page needs no card to expand a band.
//     Nothing is written for a stretch that heard nothing (the card is not written either) — the zeros come from:
//   • THE BANDS THE RADIO WAS SET TO DECODE that hour — {"h":hour,"cfg":["160m",…],"r":radio}, written by BandsClock once
//     an hour per radio process when its hour closes: every band of the background plan's spotting VFOs (the profile due
//     then — DECODE EVERYTHING / BY FAMILY or the owner's own), whether the radio was decoding or a listener had it.
//  Read back (vibe_spot_history.h historyJson): an hour's bands = every radio's "cfg" ∪ the bands with figures, in the fixed
//  order 2200m … 10m then VHF/UHF; a band two radios decode is ONE band (spots summed as the cards are, countries the most
//  one card heard — a floor). Hours before the ledger existed fall back to the cards' titles.
//  And NOW: BandsClock keeps <gallery>/.shared/spotbands-<radio>.bands (the bands it is set to decode, rewritten when they
//  change and every kRefreshSec so a stopped radio's file goes stale) — the live readout's band list (liveJson).
//
//  COST: one appended line (~200 bytes) a band-hour per summary card that was written anyway, one "cfg" line an hour a radio,
//  one tiny file rewrite every 10 minutes a radio. Bounded: a day's file is removed once the gallery holds nothing older
//  than that day (it rotates with the gallery's own space — the files count in it, sideBytes), and never past kMaxDays.
//  NEVER wiped by a restart, a listener arriving or a settings change: it is append-only; only prune() removes whole days.
#pragma once
#include "vibe_gallery.h"
#include "vibe_gallery_shared.h"
#include "vibe_spot_report.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace vibe {
namespace spotledger {

static constexpr int64_t kHour = 3600, kDay = 86400;
static constexpr int64_t kMaxDays = 400;            ///< never kept longer than this, whatever the gallery holds
static constexpr int64_t kRefreshSec = 600;         ///< the .bands file is rewritten at least this often
static constexpr int64_t kFreshSec = 3 * kRefreshSec / 2 + 300;   ///< a .bands file older than this = that radio is not running
static constexpr size_t kMaxLine = 2048;

/** "hours-20261211.jsonl" — the day the hour `h` is in (UTC). */
inline std::string dayFile(int64_t h) {
    const time_t t = (time_t)h; struct tm tmv{}; gmtime_r(&t, &tmv);
    char b[40]; std::snprintf(b, sizeof b, "hours-%04d%02d%02d.jsonl", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday);
    return b;
}
/** "hours-20261211.jsonl" → that day's start (UTC seconds); -1 when the name is not a ledger day. */
inline int64_t dayOfName(const std::string& n) {
    if (n.size() != 20 || n.compare(0, 6, "hours-") != 0 || n.compare(14, 6, ".jsonl") != 0) return -1;
    for (size_t i = 6; i < 14; i++) if (n[i] < '0' || n[i] > '9') return -1;
    struct tm tmv{};
    tmv.tm_year = std::atoi(n.substr(6, 4).c_str()) - 1900; tmv.tm_mon = std::atoi(n.substr(10, 2).c_str()) - 1; tmv.tm_mday = std::atoi(n.substr(12, 2).c_str());
    return (int64_t)timegm(&tmv);
}

/** A band's place in the fixed order (2200m … 10m, then 6m … 23cm); anything else after them. */
inline int order(const std::string& b) { const int i = spotreport::bandIndex(b); return i < 0 ? 1000 : i; }
inline bool before(const std::string& a, const std::string& b) { const int x = order(a), y = order(b); return x != y ? x < y : a < b; }
/** Band names → known bands only, in the fixed order, once each. */
inline std::vector<std::string> normBands(std::vector<std::string> b) {
    b.erase(std::remove_if(b.begin(), b.end(), [](const std::string& x) { return spotreport::bandIndex(x) < 0; }), b.end());
    std::sort(b.begin(), b.end(), before);
    b.erase(std::unique(b.begin(), b.end()), b.end());
    return b;
}

/** Append whole lines to the day file of hour `h` (the shared Lock held: two radios never interleave). */
inline bool append(const gallery::Store& st, int64_t h, const std::string& lines) {
    const std::string dir = gallery::sharedday::stateDir(st);
    if (dir.empty() || lines.empty() || !st.enabled()) return false;
    gallery::sharedday::Lock fl(st.dir());
    ::mkdir(dir.c_str(), 0755);
    const int fd = ::open((dir + "/" + dayFile(h)).c_str(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    size_t off = 0;
    while (off < lines.size()) {
        const ssize_t n = ::write(fd, lines.data() + off, lines.size() - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        off += (size_t)n;
    }
    ::close(fd);
    return off == lines.size();
}

/** One band-hour's figures, as a summary card states them. */
struct TapHour {
    int64_t h = 0;                     ///< the UTC hour (its start)
    std::string band, kind, f, o;      ///< band ("40m"), the card's kind, the card's file ("" = not saved), origin
    long s = 0, c = 0;                 ///< spots, countries
    bool partial = false;
    double hz = 0;                     ///< the card's dial
    int64_t t = 0;                     ///< the card's own start (≠ h for a part hour)
    std::vector<std::pair<std::string, long>> ms;   ///< spots per mode
};
inline std::string tapLine(const TapHour& x) {
    std::string o = "{\"h\":" + std::to_string((long long)x.h) + ",\"b\":\"" + gallery::jsonEsc(x.band) + "\",\"k\":\"" + gallery::jsonEsc(x.kind)
                  + "\",\"s\":" + std::to_string(x.s) + ",\"c\":" + std::to_string(x.c) + (x.partial ? ",\"p\":1" : "")
                  + ",\"f\":\"" + gallery::jsonEsc(x.f) + "\"";
    if (!x.o.empty() && x.o != "background") o += ",\"o\":\"" + gallery::jsonEsc(x.o) + "\"";   // ★ the usual origin is left unsaid
    o += ",\"hz\":" + std::to_string((long long)std::llround(x.hz));
    if (x.t && x.t != x.h) o += ",\"t\":" + std::to_string((long long)x.t);
    o += ",\"ms\":{";
    size_t n = 0;
    for (const auto& m : x.ms) {
        if (m.first.empty() || m.first.size() > 20 || m.second <= 0) continue;
        if (n++) o += ',';
        o += "\"" + gallery::jsonEsc(m.first) + "\":" + std::to_string(m.second);
    }
    return o + "}}\n";
}
/** The summary tap's hour → the ledger. A band outside every amateur band is "other". */
inline bool recordTapHour(const gallery::Store& st, TapHour x) {
    if (x.h <= 0 || x.s <= 0) return false;
    x.h -= x.h % kHour;
    if (x.band.empty()) x.band = "other";
    return append(st, x.h, tapLine(x));
}
inline std::string cfgLine(int64_t h, const std::vector<std::string>& bands, const std::string& radio) {
    std::string o = "{\"h\":" + std::to_string((long long)h) + ",\"cfg\":[";
    for (size_t i = 0; i < bands.size(); i++) o += std::string(i ? "," : "") + "\"" + gallery::jsonEsc(bands[i]) + "\"";
    return o + "],\"r\":\"" + gallery::jsonEsc(radio) + "\"}\n";
}

/** "FT8":4922,… of a line's "ms" object. */
inline std::vector<std::pair<std::string, long>> modesOf(const std::string& l) {
    std::vector<std::pair<std::string, long>> v;
    size_t p = l.find("\"ms\":{");
    if (p == std::string::npos) return v;
    p += 6;
    while (p < l.size() && l[p] == '"' && v.size() < 40) {
        const size_t e = l.find('"', p + 1);
        if (e == std::string::npos || e + 1 >= l.size() || l[e + 1] != ':') break;
        const std::string k = l.substr(p + 1, e - p - 1);
        char* end = nullptr;
        const long n = std::strtol(l.c_str() + e + 2, &end, 10);
        if (!end) break;
        if (!k.empty() && n > 0) v.emplace_back(k, n);
        p = (size_t)(end - l.c_str());
        if (p < l.size() && l[p] == ',') ++p;
    }
    return v;
}
/** The "cfg" bands of a line. */
inline std::vector<std::string> cfgOf(const std::string& l) {
    std::vector<std::string> v;
    size_t p = l.find("\"cfg\":[");
    if (p == std::string::npos) return v;
    p += 7;
    while (p < l.size() && l[p] == '"' && v.size() < 40) {
        const size_t e = l.find('"', p + 1);
        if (e == std::string::npos) break;
        v.push_back(l.substr(p + 1, e - p - 1));
        p = e + 1;
        if (p < l.size() && l[p] == ',') ++p;
    }
    return v;
}

/** Every ledger line of hours ≥ `fromHour` (0 = every day kept), oldest day first. `fn(line)`. */
template <class Fn> inline void forEachLine(const std::string& sharedDir, int64_t fromHour, Fn&& fn) {
    if (sharedDir.empty()) return;
    std::vector<std::pair<int64_t, std::string>> days;
    if (DIR* dp = ::opendir(sharedDir.c_str())) {
        while (dirent* e = ::readdir(dp)) {
            const int64_t d = dayOfName(e->d_name);
            if (d >= 0 && (fromHour <= 0 || d + kDay > fromHour)) days.emplace_back(d, e->d_name);
        }
        ::closedir(dp);
    }
    std::sort(days.begin(), days.end());
    for (const auto& d : days) {
        FILE* f = std::fopen((sharedDir + "/" + d.second).c_str(), "rb");
        if (!f) continue;
        char buf[kMaxLine];
        while (std::fgets(buf, sizeof buf, f)) {
            std::string l(buf);
            if (l.empty() || l.back() != '\n') { int c; while (l.size() && l.back() != '\n' && (c = std::fgetc(f)) != EOF && c != '\n') {} continue; }   // ★ an over-long / torn line: skipped
            l.pop_back();
            if (l.size() < 10 || l[0] != '{') continue;
            const int64_t h = (int64_t)gallery::lineNum(l, "h");
            if (h <= 0 || h % kHour || (fromHour > 0 && h < fromHour)) continue;
            fn(l, h);
        }
        std::fclose(f);
    }
}

/** The .bands file of radio `id`. */
inline std::string bandsPath(const std::string& sharedDir, const std::string& id) {
    std::string s;
    for (char c : id) s += ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_') ? c : '_';
    return sharedDir + "/spotbands-" + s.substr(0, 64) + ".bands";
}
/** Every running radio's bands NOW (.bands files written lately), in the fixed order. */
inline std::vector<std::string> currentBands(const std::string& sharedDir, int64_t now) {
    std::vector<std::string> all;
    if (DIR* dp = sharedDir.empty() ? nullptr : ::opendir(sharedDir.c_str())) {
        while (dirent* e = ::readdir(dp)) {
            const std::string n = e->d_name;
            if (n.rfind("spotbands-", 0) != 0 || n.size() < 17 || n.compare(n.size() - 6, 6, ".bands") != 0) continue;
            const std::string p = sharedDir + "/" + n;
            struct stat sb{};
            if (::stat(p.c_str(), &sb) != 0 || !S_ISREG(sb.st_mode) || now - (int64_t)sb.st_mtime > kFreshSec || sb.st_size > 1024) continue;
            FILE* f = std::fopen(p.c_str(), "rb");
            if (!f) continue;
            char b[1100]; const size_t k = std::fread(b, 1, sizeof b - 1, f); std::fclose(f); b[k] = 0;
            std::string s(b); size_t q = 0;
            while (q < s.size()) { size_t c = s.find_first_of(",\n", q); if (c == std::string::npos) c = s.size(); if (c > q) all.push_back(s.substr(q, c - q)); q = c + 1; }
        }
        ::closedir(dp);
    }
    return normBands(std::move(all));
}

/** Whole days the gallery no longer reaches go: a day ends before the oldest item still kept (oldestUtc; an empty
 *  gallery keeps everything), or more than kMaxDays back. And radios' .bands files not written for a day. */
inline void prune(const gallery::Store& st, int64_t now) {
    const std::string dir = gallery::sharedday::stateDir(st);
    if (dir.empty()) return;
    const int64_t oldest = st.oldestUtc();
    const int64_t keepFrom = std::max(oldest > 0 ? oldest - oldest % kDay : (int64_t)0, now - now % kDay - kMaxDays * kDay);
    gallery::sharedday::Lock fl(st.dir());
    if (DIR* dp = ::opendir(dir.c_str())) {
        std::vector<std::string> gone;
        while (dirent* e = ::readdir(dp)) {
            const std::string n = e->d_name;
            const int64_t d = dayOfName(n);
            if (d >= 0 && d + kDay <= keepFrom) gone.push_back(n);
            else if (n.rfind("spotbands-", 0) == 0) {
                struct stat sb{};
                if (::stat((dir + "/" + n).c_str(), &sb) == 0 && now - (int64_t)sb.st_mtime > kDay) gone.push_back(n);
            }
        }
        ::closedir(dp);
        for (const auto& n : gone) ::unlink((dir + "/" + n).c_str());
    }
}

/** ★ A radio process's clock for the ledger: tick() it with the bands it is set to decode NOW (every couple of seconds is
 *  fine — it writes only at an hour's close, on a change, and every kRefreshSec). The hour's "cfg" is every band it was set
 *  to decode at any moment of the hour it saw. */
class BandsClock {
public:
    void tick(const gallery::Store& st, int64_t now, std::vector<std::string> bands, const std::string& radioId) {
        bands = normBands(std::move(bands));
        const int64_t h = now - now % kHour;
        if (hour_ && h != hour_) {
            if (!seen_.empty()) {
                std::vector<std::string> v(seen_.begin(), seen_.end());
                append(st, hour_, cfgLine(hour_, normBands(v), radioId));
            }
            seen_.clear();
            prune(st, now);   // ★ once an hour a radio
        }
        hour_ = h;
        for (const auto& b : bands) seen_.insert(b);
        if (bands != written_ || now - writtenAt_ >= kRefreshSec || now < writtenAt_) {
            const std::string dir = gallery::sharedday::stateDir(st);
            if (dir.empty() || !st.enabled()) return;
            std::string text;
            for (size_t i = 0; i < bands.size(); i++) text += (i ? "," : "") + bands[i];
            ::mkdir(dir.c_str(), 0755);
            const std::string p = bandsPath(dir, radioId.empty() ? std::to_string((long)::getpid()) : radioId), tmp = p + ".tmp";
            if (FILE* f = std::fopen(tmp.c_str(), "wb")) {
                const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
                if (std::fclose(f) == 0 && ok && ::rename(tmp.c_str(), p.c_str()) == 0) { written_ = bands; writtenAt_ = now; }
                else ::unlink(tmp.c_str());
            }
        }
    }
    int64_t hour() const { return hour_; }
private:
    int64_t hour_ = 0, writtenAt_ = 0;
    std::set<std::string> seen_;
    std::vector<std::string> written_{ "?" };   // ★ never equal at first: the first tick writes
};

}  // namespace spotledger
}  // namespace vibe
