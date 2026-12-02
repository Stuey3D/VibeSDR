// vibe_aircraft_share.h — V12 2026-11-16 THE SHARED AIRCRAFT TABLE: every aircraft any radio on this machine heard — ADS-B
// (1090), ACARS, VDL2, HFDL and the ADS-C positions they carry — ONE ROW PER AIRCRAFT, for the AVIATION MAP.
// docs/v12/AVIATION.md §The shared table.
//
// ★★★ WHY (Stuart, 2026-11-16): a server with two SDRs — one on ADS-B, one on ACARS/VDL2 — must not show the same aircraft
//     twice. Each radio is its own PROCESS (vibeserver/main.cpp superviseRadios, or systemd's vibeserver@<serial>), and each
//     holds its own tables (vibe_adsb.h Tracker, vibe_avi_service.h Tracker). So the rows have to meet where every radio
//     can read them: one small fixed file, under a kernel lock — the ship store's pattern (vibe_ais_store.h).
//
// ── The merge (one rule, applied by every writer under the lock) ────────────────────────────────────────────────────
//   1. by the ICAO 24-bit address where it is known (ADS-B, VDL2's AVLC address, HFDL logons);
//   2. else by REGISTRATION (ACARS, the ADS-B aircraft database) — compared without dots, hyphens or spaces, and never
//      across two different ICAO addresses;
//   3. else by FLIGHT ID — exactly, and never across two different addresses or registrations.
//   A row that learns both keys (a VDL2 frame carries the address AND an ACARS registration; ADS-B's database maps the
//   address to its registration) absorbs a row that had only the other: an aircraft first heard on ACARS (registration)
//   and then on ADS-B (address + registration) becomes ONE row with both sources.
//   ★ Field by field the newest wins; the position is the newest FIX by arrival (ADS-B's every second while it is in range,
//     a datalink report when it is not), with the source it came from.
//   ★ Each row carries WHICH SOURCES heard it (a bit each) and when each last did.
//
// ── The file: <runtime dir>/aircraft-live.dat ─────────────────────────────────────────────────────────────────────────
//   header (64 B) · HFDL ground stations heard (128 × 16 B) · records (cap() × 256 B, fixed; cap() from the box's RAM, vibe_map_ceiling.h) — 264 256 B at the 1024 floor, made at full size.
//   ★★ BOUNDED BY CONSTRUCTION: cap() rows. Full: the row heard longest ago gives its slot up. A row unheard for kKeepSec
//      is free. Nothing grows.
//   ★★ IN RAM, NOT ON THE SD CARD: the runtime directory (vibeserver/main.cpp handoffDir: /run/vibeserver, a tmpfs, on a
//      Linux server). ADS-B rewrites its aircraft every couple of seconds — a Pi's card must never see that. Nothing in it
//      is meant to outlive the server: it is the live picture, not a log.
//   ★★ NO DIRECTORY (the Android app's one radio, a test): the same table in memory, under a mutex — one code path.
//   ★ OFF EVERY DSP AND DECODER THREAD: one Sharer thread per process gathers what changed (ADS-B's snapshot, the datalink
//     table's rows) every kFlushSec and writes it; a map's read is one pread of the file under a shared lock.
//   ⚖ What is in it: addresses, registrations, flights, positions, altitudes, airports, the last label — flight data, shown
//     by default like the registration. NEVER a message body (vibe_avi_service.h keeps those behind the owner's opt-in).
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "vibe_thread.h"
#include "vibe_log_radio.h"
#include "vibe_map_ceiling.h"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace vibeavshare {

/** The sources, a bit each. ADS-C is an application inside ACARS (over VHF ACARS, VDL2 or HFDL): its bit is set beside
 *  the bearer's when an ADS-C report gave the position. */
enum Src : int { kAdsb = 0, kAcars = 1, kVdl2 = 2, kHfdl = 3, kAdsc = 4, kNSrc = 5 };
inline const char* srcName(int s) { static const char* n[kNSrc] = { "ADS-B", "ACARS", "VDL2", "HFDL", "ADS-C" }; return s >= 0 && s < kNSrc ? n[s] : ""; }

static constexpr const char* kFile = "aircraft-live.dat";
static constexpr uint32_t kMagic = 0x31525641;     // "AVR1"
static constexpr uint32_t kVersion = 1;
static constexpr uint32_t kCapFloor = 1024;        ///< the old fixed cap: never fewer rows than this, on any box
static constexpr uint32_t kCapHardMax = 16384;     ///< ≈ 4 MB file — bounds the per-tick O(rows) work on a big box
static constexpr uint32_t kRecSize = 256;
/** ★★★ beta98-2 THE ROWS (Stuart 11-29: "on a strong day loads come in such as aircraft etc then they need to display"):
 *  no longer a fixed 1024 — vibe_map_ceiling.h's share of THIS machine's RAM at ≈ 1 KB a row (the 256 B record, its read
 *  copy and the Row it becomes): 2 048 on a 256 MB box, 4 096 at 512 MB, 8 192 at 1 GB, 16 384 from 2 GB. Every process of
 *  one machine reads the same MemTotal, so they agree on the file's size (the header's cap; a mismatch re-makes it). */
inline uint32_t cap() { return (uint32_t)vibe::mapceil::rows(1024, kCapFloor, kCapHardMax); }
static constexpr uint32_t kHeader = 64;
static constexpr uint32_t kGs = 128, kGsSize = 16;
static constexpr int64_t kKeepSec = 3600;          ///< a row unheard for an hour is free (the datalink table's own keep)
static constexpr double kFlushSec = 2.0;
/** ★★ V12 beta88 (Stuart, 2026-11-20, the Pi 500 in ACARS mode on the V4L that normally does ADS-B: "how is there 326 adsb
 *  aircraft on the map when i am in ACARS mode? … there should be 0 then"). The hour above is the DATALINK's keep — an
 *  ACARS / VDL2 / HFDL aircraft talks in bursts minutes apart, so an hour-old row is still worth a line. ADS-B is not like
 *  that: an aircraft in range squitters its position twice a second, so one not heard for a minute has flown out of range
 *  (or the radio stopped listening). The map counts and draws an ADS-B aircraft only while ADS-B heard it within
 *  kAdsbNowSec — the same constant as the clients' AV_ADSB_NOW_SEC (src/services/aviationMap.ts). */
static constexpr int64_t kAdsbNowSec = 60;
/** ★ "Is any radio on this server decoding ADS-B NOW?" Every process whose ADS-B decoder is running stamps the file's
 *  header each flush (kFlushSec); a stamp older than this means none is (the radio left ADS-B mode — Stuart's case — or
 *  its process ended). Five flushes: a busy Pi's decoder-priority Sharer thread may run late, never that late. */
static constexpr int64_t kAdsbLiveSec = 10;

/** ★★ 11-28 A HEADING FROM TWO FIXES (Stuart: "with HFDL, UberSDR shows the planes pointing the correct direction when they
 *  have provided a couple of messages, can we do the same" · "community map and servers need it too, same for VDL2 and
 *  ACARS"). A datalink position (ACARS, VDL2, HFDL, ADS-C) comes with no track; two of them say which way it is going:
 *  the INITIAL great-circle bearing from the previous fix to the newest, when both came from the SAME source, are at
 *  least kDeriveMinKm apart (closer, the jitter of a report would spin the glyph) and the previous one is no more than
 *  kDeriveMaxGapMs older (HFDL reports are sparse, but an hour-old fix says nothing about now). A REPORTED track always
 *  wins (Update::hasTrk). It turns the icon only — it is published as "trk" with "trkSrc":"derived" and never flown on.
 *  The clients apply the same rule to their own fixes for an older server (src/utils/derivedHeading.ts). */
static constexpr double kDeriveMinKm = 2.0;
static constexpr int64_t kDeriveMaxGapMs = 30 * 60 * 1000;
/** The derived heading (0…360, degrees true) from fix 1 to fix 2, or NAN when the rule above says none. */
inline double derivedTrack(int src1, double lat1, double lon1, int64_t ms1, int src2, double lat2, double lon2, int64_t ms2) {
    if (src1 != src2 || src1 <= kAdsb || src1 >= kNSrc) return NAN;
    if (!(ms2 > ms1) || ms2 - ms1 > kDeriveMaxGapMs) return NAN;
    if (!(std::isfinite(lat1) && std::isfinite(lon1) && std::isfinite(lat2) && std::isfinite(lon2))) return NAN;
    const double d2r = 3.14159265358979323846 / 180.0, p1 = lat1 * d2r, p2 = lat2 * d2r, dl = (lon2 - lon1) * d2r;
    const double h = std::sin((p2 - p1) / 2) * std::sin((p2 - p1) / 2) + std::cos(p1) * std::cos(p2) * std::sin(dl / 2) * std::sin(dl / 2);
    const double km = 2 * 6371.0088 * std::asin(std::min(1.0, std::sqrt(h)));
    if (km < kDeriveMinKm) return NAN;
    const double y = std::sin(dl) * std::cos(p2), x = std::cos(p1) * std::sin(p2) - std::sin(p1) * std::cos(p2) * std::cos(dl);
    double b = std::atan2(y, x) / d2r;
    if (b < 0) b += 360;
    return b >= 360 ? b - 360 : b;
}

/** What one writer knows about one aircraft (only the fields it knows are set). Times are wall-clock milliseconds. */
struct Update {
    uint32_t icao = 0;
    std::string reg, flight, type, from, to, label, app, posTime, via;
    uint8_t srcMask = 0;
    int64_t srcMs[kNSrc] = {};          ///< when each source in srcMask last heard it
    int64_t heardMs = 0;                ///< the newest of srcMs
    bool hasPos = false; double lat = NAN, lon = NAN; int64_t posMs = 0; int posSrc = -1;
    bool hasAlt = false; int altFt = 0;
    bool hasTrk = false; float trk = 0;
    bool hasGs = false; float gs = 0;
    bool ground = false;
    uint32_t count = 0;                 ///< messages since this writer's last update (added)
    uint32_t radios = 0;                ///< ★ beta96 the writer's radio bit(s) — Table::write sets this process's own
    /** ★★ b96-2 "NOT AT THIS SITE": the writer is a feed source the owner ticked off-site (vibe_feeds.h SourceCfg::offsite) —
     *  its aircraft go on every map, but its positions say nothing about THIS server's range (offsiteOnly below). */
    bool offsite = false;
};
struct GsHeard { int id = -1; int64_t ms = 0; double khz = 0; };

#pragma pack(push, 1)
/** ★ ONE AIRCRAFT, 256 bytes on disk. Wall-clock milliseconds; positions 1e-7 degree. */
struct Rec {
    uint32_t icao;
    uint8_t used, srcMask, flags, posSrc;     ///< flags: 1 pos · 2 alt · 4 trk · 8 gs · 16 on the ground · 32 pos from an off-site feed
    int64_t firstMs, lastMs, posMs;
    int64_t srcMs[kNSrc];
    int32_t lat, lon, altFt;
    float trk, gs;
    uint32_t count;
    char reg[12], flight[12], type[8], from[8], to[8], label[4], app[8], posTime[12], via[40];
    /** ★★★ beta96 WHICH RADIOS HEARD IT (the maps' "OTHER RADIOS ON THIS SERVER" switch, docs/v12/MAP-SHARED.md): bit n =
     *  line n of <runtime dir>/radios.idx (vibe_log_radio.h's registry, kept beside this file). In what was padding: a
     *  record an older build wrote reads 0 = unknown (shown under every radio, the logs' rule); same layout, same version. */
    uint32_t radios;
    /** ★★ b96-2 "NOT AT THIS SITE": when a source AT THIS SITE (a radio here, a feed not ticked off-site) last heard it, wall ms.
     *  In what was padding: an older build's record reads 0. With Rec::flags 32 (the position came from an off-site feed)
     *  it decides offsiteOnly — the range outline's rule. */
    int64_t siteMs;
    /** ★★ 11-28 THE DERIVED HEADING (Stuart: "with HFDL, UberSDR shows the planes pointing the correct direction when they
     *  have provided a couple of messages"): with Rec::flags kTrkDerived, the bearing from this aircraft's previous fix to
     *  its newest, both from the SAME source (derivedTrack), and when that newest fix was made (wall ms). In what was
     *  padding: an older build's record reads 0 and no flag — no derived heading, as before. */
    float dTrk;
    int64_t dMs;
};
#pragma pack(pop)
static_assert(sizeof(Rec) <= kRecSize, "an aircraft record is 256 bytes");
struct GsRec { int64_t ms; double khz; };
static_assert(sizeof(GsRec) == kGsSize, "a ground station is 16 bytes");
/* ★★ b101 HFDL MESSAGES A MINUTE, SERVER-WIDE (Stuart 12-02, the RX888's 105 background channels: "no messages per minute
 *  count though for HFDL" — he reads it to judge the aerial at a glance, as AIS's and ADS-B's). Every HFDL decoder of every
 *  radio process (a listener's, background decoding's — vibe_hfdl_run.h HfdlRun) counts what it decodes into its process's
 *  HfdlCounter; the Sharer thread folds those counts into this window in the file's header each flush (kFlushSec), under
 *  the file's lock, so the map's aircraft.json — which it already polls — says the whole server's rate ("hfdlRate", per
 *  minute). No new request, nothing on a decoder thread but an add under a small mutex.
 *  ★ A ring of minutes: the current one and kHfdlMins − 1 whole ones before it — the rate is over that window (4–5
 *    minutes), or over the time HFDL has been decoding when that is shorter, never under a minute (one burst in the first
 *    seconds is not "60/min"). Per minute, as the datalink mode's own msgRate.
 *  ★ "liveMs": a process with an HFDL decoder running stamps it each flush; none for kHfdlLiveSec = no HFDL decoding on the
 *    server, and no rate is said at all (never a false "0/min"). "sinceMs": when this run of decoding began. */
static constexpr int kHfdlMins = 5;
static constexpr int64_t kHfdlLiveSec = 10;
struct HfdlWin { int64_t liveMs = 0, sinceMs = 0; uint32_t baseMin = 0; uint32_t n[kHfdlMins] = {}; };
static_assert(sizeof(HfdlWin) == 40, "the HFDL window is the header's 40 spare bytes");
/** ★ adsbLiveMs (beta88) and the HFDL window (b101) sit in what was padding: a file made by an older build reads 0 there =
 *  "never", the same file layout, the same version — an older writer never touches those bytes. */
struct Header { uint32_t magic = kMagic, version = kVersion, cap = vibeavshare::cap(), recSize = kRecSize; int64_t adsbLiveMs = 0; HfdlWin hfdl; };
static constexpr uint64_t kAdsbLiveAt = 16;   ///< the byte offset of Header::adsbLiveMs
static constexpr uint64_t kHfdlAt = 24;       ///< …and of Header::hfdl
static_assert(sizeof(Header) == kHeader, "the header is 64 bytes");
static_assert(offsetof(Header, adsbLiveMs) == kAdsbLiveAt, "adsbLiveMs is at byte 16");
static_assert(offsetof(Header, hfdl) == kHfdlAt, "the HFDL window is at byte 24");

/** One process's counts to fold in: (minute since the epoch, messages). */
using HfdlCounts = std::vector<std::pair<uint32_t, uint32_t>>;
/** Fold one process's counts into the shared window at `nowMs`. `live`: an HFDL decoder runs in that process now. */
inline void hfdlFold(HfdlWin& w, bool live, const HfdlCounts& add, int64_t nowMs) {
    const uint32_t cur = uint32_t(nowMs / 60000);
    // ★ nonsense (the clock stepped back by minutes, a torn file): start again rather than say a wrong number
    if (w.baseMin > cur || w.liveMs > nowMs + 60000 || w.sinceMs > nowMs + 60000) w = HfdlWin{};
    const bool wasLive = w.liveMs > 0 && nowMs - w.liveMs <= kHfdlLiveSec * 1000;
    if (live) {
        if (!wasLive) { w = HfdlWin{}; w.sinceMs = nowMs; w.baseMin = cur; }   // ★ a new run: the last run's minutes are not this one's
        w.liveMs = nowMs;
    }
    if (w.baseMin < cur) {   // the minutes since the last fold are empty
        const uint32_t gap = cur - w.baseMin;
        for (uint32_t k = 1; k <= std::min<uint32_t>(gap, kHfdlMins); ++k) w.n[(w.baseMin + k) % kHfdlMins] = 0;
        w.baseMin = cur;
    }
    for (const auto& a : add) {
        if (a.first > cur || cur - a.first >= (uint32_t)kHfdlMins) continue;   // ★ too old for the window (or from the future)
        uint32_t& c = w.n[a.first % kHfdlMins];
        c = c > UINT32_MAX - a.second ? UINT32_MAX : c + a.second;
    }
}
/** The server's HFDL messages a minute at `nowMs`, or −1 when no HFDL decoder has run within kHfdlLiveSec. */
inline double hfdlPerMin(const HfdlWin& w, int64_t nowMs) {
    if (!(w.liveMs > 0 && nowMs - w.liveMs <= kHfdlLiveSec * 1000 && w.liveMs <= nowMs + 60000)) return -1;
    const uint32_t cur = uint32_t(nowMs / 60000);
    if (w.baseMin > cur) return -1;
    const int64_t winStart = (int64_t)(cur - (uint32_t)(kHfdlMins - 1)) * 60000;
    double sum = 0;
    for (int k = 0; k < kHfdlMins; ++k) {
        const uint32_t m = cur - (uint32_t)k;
        if (m > w.baseMin || w.baseMin - m >= (uint32_t)kHfdlMins) continue;   // not written since that minute: empty
        sum += w.n[m % kHfdlMins];
    }
    const double spanMin = std::max(1.0, double(nowMs - std::max(winStart, w.sinceMs)) / 60000.0);
    return sum / spanMin;
}
/** ★ This process's HFDL decoders: how many run (HfdlRun registers itself), and the messages they decoded since the
 *  Sharer last took them, by minute. Bounded: at most kHfdlMins + 2 minutes are held (older ones are dropped — the window
 *  no longer wants them). Thread-safe; heard() is the only call on a decoder thread. */
class HfdlCounter {
public:
    void decoderOn() { live_.fetch_add(1); }
    void decoderOff() { live_.fetch_sub(1); }
    bool live() const { return live_.load() > 0; }
    void heard(int64_t ms, uint32_t n = 1) {
        const uint32_t m = uint32_t(ms / 60000);
        std::lock_guard<std::mutex> lk(m_);
        for (auto& p : pend_) if (p.first == m) { p.second += n; return; }
        pend_.push_back({ m, n });
        if (pend_.size() > (size_t)kHfdlMins + 2) pend_.erase(pend_.begin());
    }
    /** The counts since the last take (cleared), and whether a decoder runs now. */
    bool take(HfdlCounts& out) {
        out.clear();
        { std::lock_guard<std::mutex> lk(m_); out.swap(pend_); }
        return live();
    }
private:
    std::atomic<int> live_{0};
    std::mutex m_;
    HfdlCounts pend_;
};
inline HfdlCounter& hfdlCounter() { static HfdlCounter c; return c; }
inline uint64_t fileBytes() { return kHeader + (uint64_t)kGs * kGsSize + (uint64_t)cap() * kRecSize; }

inline void putStr(char* dst, size_t n, const std::string& s) { std::memset(dst, 0, n); std::memcpy(dst, s.data(), std::min(n - 1, s.size())); }
inline std::string getStr(const char* src, size_t n) { size_t k = 0; while (k < n && src[k]) ++k; return std::string(src, k); }
/** Printable ASCII only (a space kept inside, none at the ends), at most `max` (they reach JSON and text frames). */
inline std::string clean(const std::string& x, size_t max) {
    std::string o;
    for (char c : x) if (c >= 0x20 && c < 0x7F) o += c;
    const size_t a = o.find_first_not_of(' ');
    if (a == std::string::npos) return std::string();
    o = o.substr(a, o.find_last_not_of(' ') - a + 1);
    if (o.size() > max) o.resize(max);
    return o;
}
/** ★ The registration as a KEY: upper case, no dots, hyphens or spaces ("G-EZWK", ".G-EZWK" and "GEZWK" are one). */
inline std::string regKey(const std::string& r) {
    std::string o;
    for (char c : r) { if (c == '.' || c == '-' || c == ' ') continue; o += (char)std::toupper((unsigned char)c); }
    return o;
}
inline std::string flightKey(const std::string& f) {
    std::string o;
    for (char c : f) { if (c == ' ' || c == '.') continue; o += (char)std::toupper((unsigned char)c); }
    return o;
}

/** A row in memory (the file's Rec with strings). */
struct Row {
    bool used = false;
    uint32_t icao = 0;
    uint8_t srcMask = 0, flags = 0; int posSrc = -1;
    int64_t firstMs = 0, lastMs = 0, posMs = 0;
    int64_t srcMs[kNSrc] = {};
    double lat = NAN, lon = NAN; int altFt = 0; float trk = 0, gs = 0;
    uint32_t count = 0;
    std::string reg, flight, type, from, to, label, app, posTime, via;
    uint32_t radios = 0;   ///< ★ beta96 the radios that heard it (Rec::radios); 0 = unknown
    int64_t siteMs = 0;    ///< ★★ b96-2 when a source at this site last heard it (Rec::siteMs); 0 = none / an older writer
    float dTrk = 0; int64_t dMs = 0;   ///< ★★ 11-28 the derived heading (flags kTrkDerived) and its newest fix's time
};
/** ★★ 11-28 Rec::flags 64: dTrk holds a heading derived from two fixes of one source (derivedTrack). */
static constexpr uint8_t kTrkDerived = 64;
/** The heading to publish: a reported one, else a derived one — {has, degrees, derived}. */
struct Heading { bool has = false; double deg = 0; bool derived = false; };
inline Heading headingOf(const Row& w) {
    Heading h;
    if (!(w.flags & 1)) return h;
    if (w.flags & 4) { h.has = true; h.deg = w.trk; return h; }
    if (w.flags & kTrkDerived) { h.has = true; h.deg = w.dTrk; h.derived = true; }
    return h;
}
inline Row fromRec(const Rec& r) {
    Row w;
    w.used = r.used == 1; w.icao = r.icao & 0xFFFFFF; w.srcMask = r.srcMask & 0x1F; w.flags = r.flags;
    w.posSrc = r.posSrc < kNSrc ? r.posSrc : -1;
    w.firstMs = r.firstMs; w.lastMs = r.lastMs; w.posMs = r.posMs;
    for (int s = 0; s < kNSrc; ++s) w.srcMs[s] = r.srcMs[s];
    w.lat = (r.flags & 1) ? r.lat / 1e7 : NAN; w.lon = (r.flags & 1) ? r.lon / 1e7 : NAN;
    w.altFt = r.altFt; w.trk = r.trk; w.gs = r.gs; w.count = r.count; w.radios = r.radios; w.siteMs = r.siteMs;
    w.dTrk = r.dTrk; w.dMs = r.dMs;
    w.reg = getStr(r.reg, sizeof r.reg); w.flight = getStr(r.flight, sizeof r.flight); w.type = getStr(r.type, sizeof r.type);
    w.from = getStr(r.from, sizeof r.from); w.to = getStr(r.to, sizeof r.to); w.label = getStr(r.label, sizeof r.label);
    w.app = getStr(r.app, sizeof r.app); w.posTime = getStr(r.posTime, sizeof r.posTime); w.via = getStr(r.via, sizeof r.via);
    // ★ a hostile or torn record never reaches the JSON as anything but printable text and finite numbers
    if (!(std::isfinite(w.lat) && std::isfinite(w.lon) && std::fabs(w.lat) <= 90 && std::fabs(w.lon) <= 180)) { w.flags &= ~1; w.lat = w.lon = NAN; }
    if (!std::isfinite(w.trk)) w.flags &= ~4;
    if (!std::isfinite(w.dTrk) || w.dTrk < 0 || w.dTrk >= 360) w.flags &= ~kTrkDerived;
    if (!std::isfinite(w.gs)) w.flags &= ~8;
    return w;
}
inline Rec toRec(const Row& w) {
    Rec r; std::memset(&r, 0, sizeof r);
    r.used = w.used ? 1 : 0; r.icao = w.icao; r.srcMask = w.srcMask; r.flags = w.flags; r.posSrc = (uint8_t)(w.posSrc < 0 ? 0xFF : w.posSrc);
    r.firstMs = w.firstMs; r.lastMs = w.lastMs; r.posMs = w.posMs;
    for (int s = 0; s < kNSrc; ++s) r.srcMs[s] = w.srcMs[s];
    if (w.flags & 1) { r.lat = (int32_t)std::lround(w.lat * 1e7); r.lon = (int32_t)std::lround(w.lon * 1e7); }
    r.altFt = w.altFt; r.trk = w.trk; r.gs = w.gs; r.count = w.count; r.radios = w.radios; r.siteMs = w.siteMs;
    r.dTrk = w.dTrk; r.dMs = w.dMs;
    putStr(r.reg, sizeof r.reg, w.reg); putStr(r.flight, sizeof r.flight, w.flight); putStr(r.type, sizeof r.type, w.type);
    putStr(r.from, sizeof r.from, w.from); putStr(r.to, sizeof r.to, w.to); putStr(r.label, sizeof r.label, w.label);
    putStr(r.app, sizeof r.app, w.app); putStr(r.posTime, sizeof r.posTime, w.posTime); putStr(r.via, sizeof r.via, w.via);
    return r;
}

/** ★★ b96-2 Rec::flags 32: the position came from a feed the owner ticked "Not at this site". */
static constexpr uint8_t kPosOffsite = 32;
/** ★★★ b96-2 "NOT AT THIS SITE" (Stuart chose option 1, 11-27; docs/v12/RANGE-FEED.md): is this row's position one that says
 *  nothing about THIS server's range? Yes when it came from an off-site feed AND no source at this site (a radio here, a feed
 *  not ticked) heard the aircraft within kAdsbNowSec of that fix — an aircraft also heard here counts. The range outline (the
 *  radio's follower and the page's live one) skips such a position; every map still draws the aircraft. aircraft.json and
 *  the delta mark it "offsite":1. An older writer's row (no bit, no siteMs) counts, as before. */
inline bool offsiteOnly(const Row& w) {
    if (!(w.flags & 1) || !(w.flags & kPosOffsite)) return false;
    return !w.siteMs || w.posMs - w.siteMs > kAdsbNowSec * 1000;
}

/** ★ Apply one update to a row (newest wins field by field). */
inline void apply(Row& w, const Update& u) {
    const bool newer = u.heardMs >= w.lastMs;
    if (!w.used) { w = Row(); w.used = true; w.firstMs = u.heardMs; }
    if (u.icao) w.icao = u.icao;
    auto take = [&](std::string& dst, const std::string& v, size_t max) { const std::string c = clean(v, max); if (!c.empty() && (newer || dst.empty())) dst = c; };
    take(w.reg, u.reg, 11); take(w.flight, u.flight, 11); take(w.type, u.type, 7);
    take(w.label, u.label, 3); take(w.app, u.app, 7); take(w.via, u.via, 39);
    if (!u.from.empty() || !u.to.empty()) { if (newer || w.from.empty()) { w.from = clean(u.from, 7); w.to = clean(u.to, 7); } }
    w.srcMask |= u.srcMask;
    w.radios |= u.radios;   // ★ beta96 every radio that heard it
    if (!u.offsite) w.siteMs = std::max(w.siteMs, u.heardMs);   // ★★ b96-2 a source at this site heard it
    for (int s = 0; s < kNSrc; ++s) if ((u.srcMask >> s) & 1) w.srcMs[s] = std::max(w.srcMs[s], u.srcMs[s] ? u.srcMs[s] : u.heardMs);
    w.lastMs = std::max(w.lastMs, u.heardMs);
    if (!w.firstMs || u.heardMs < w.firstMs) w.firstMs = std::min(w.firstMs ? w.firstMs : u.heardMs, u.heardMs);
    w.count += u.count;
    if (u.hasPos && std::isfinite(u.lat) && std::isfinite(u.lon) && std::fabs(u.lat) <= 90 && std::fabs(u.lon) <= 180
        && (!(w.flags & 1) || u.posMs >= w.posMs)) {
        // ★★ 11-28 the heading from the previous fix to this one (same source, ≥ 2 km, ≤ 30 min — derivedTrack); a hop too
        //   short keeps the heading it had (one source's jitter never spins it); a reported track, or another source's fix
        //   too far from it in time, ends it
        const double dt = (w.flags & 1) && !u.hasTrk ? derivedTrack(w.posSrc, w.lat, w.lon, w.posMs, u.posSrc, u.lat, u.lon, u.posMs) : NAN;
        bool derived = false;
        if (std::isfinite(dt)) { w.dTrk = (float)dt; w.dMs = u.posMs; derived = true; }
        else if (!u.hasTrk && (w.flags & kTrkDerived) && u.posSrc == w.posSrc && u.posMs - w.dMs <= kDeriveMaxGapMs) derived = true;
        w.lat = u.lat; w.lon = u.lon; w.posMs = u.posMs; w.posSrc = u.posSrc;
        w.flags = uint8_t((w.flags & ~(1 | 2 | 4 | 8 | 16 | kPosOffsite | kTrkDerived)) | 1 | (u.hasAlt ? 2 : 0) | (u.hasTrk ? 4 : 0) | (u.hasGs ? 8 : 0) | (u.ground ? 16 : 0)
                          | (u.offsite ? kPosOffsite : 0) | (derived ? kTrkDerived : 0));   // ★★ b96-2 whose position this is
        w.altFt = u.hasAlt ? u.altFt : 0; w.trk = u.hasTrk ? u.trk : 0; w.gs = u.hasGs ? u.gs : 0;
        w.posTime = clean(u.posTime, 11);
    } else if (u.hasAlt && newer && !(w.flags & 1)) { w.flags |= 2; w.altFt = u.altFt; }
}
/** ★ Absorb row `b` into row `a` (they turned out to be one aircraft): every source, the newest of each field. */
inline void absorb(Row& a, const Row& b) {
    const bool bNewer = b.lastMs > a.lastMs;
    if (!a.icao) a.icao = b.icao;
    auto fill = [&](std::string& dst, const std::string& v) { if (!v.empty() && (dst.empty() || bNewer)) dst = v; };
    fill(a.reg, b.reg); fill(a.flight, b.flight); fill(a.type, b.type); fill(a.label, b.label); fill(a.app, b.app); fill(a.via, b.via);
    if (!b.from.empty() && (a.from.empty() || bNewer)) { a.from = b.from; a.to = b.to; }
    a.srcMask |= b.srcMask;
    a.radios |= b.radios;   // ★ beta96
    a.siteMs = std::max(a.siteMs, b.siteMs);   // ★★ b96-2 (the position's own off-site bit travels with it in flags)
    for (int s = 0; s < kNSrc; ++s) a.srcMs[s] = std::max(a.srcMs[s], b.srcMs[s]);
    a.firstMs = std::min(a.firstMs ? a.firstMs : b.firstMs, b.firstMs ? b.firstMs : a.firstMs);
    a.lastMs = std::max(a.lastMs, b.lastMs);
    a.count += b.count;
    if ((b.flags & 1) && (!(a.flags & 1) || b.posMs > a.posMs)) {
        a.lat = b.lat; a.lon = b.lon; a.posMs = b.posMs; a.posSrc = b.posSrc; a.altFt = b.altFt; a.trk = b.trk; a.gs = b.gs; a.posTime = b.posTime;
        a.flags = b.flags; a.dTrk = b.dTrk; a.dMs = b.dMs;   // ★★ 11-28 the derived heading goes with the position
    }
}

/** ★★ THE MERGE over a whole table: `rows` (cap(), from the file), the updates of one writer; returns the indexes changed. */
inline std::vector<size_t> mergeInto(std::vector<Row>& rows, const std::vector<Update>& ups, int64_t nowMs) {
    std::vector<char> dirty(rows.size(), 0);
    // expiry: an hour unheard frees the slot
    for (size_t i = 0; i < rows.size(); ++i) if (rows[i].used && nowMs - rows[i].lastMs > kKeepSec * 1000) { rows[i] = Row(); dirty[i] = 1; }
    std::unordered_map<uint32_t, size_t> byIcao;
    std::unordered_map<std::string, size_t> byReg, byFlight;
    auto index = [&](size_t i) {
        const Row& w = rows[i];
        if (!w.used) return;
        if (w.icao) byIcao[w.icao] = i;
        if (!w.reg.empty()) byReg[regKey(w.reg)] = i;
        if (!w.flight.empty()) byFlight[flightKey(w.flight)] = i;
    };
    auto unindex = [&](size_t i) {
        const Row& w = rows[i];
        if (w.icao) { auto it = byIcao.find(w.icao); if (it != byIcao.end() && it->second == i) byIcao.erase(it); }
        if (!w.reg.empty()) { auto it = byReg.find(regKey(w.reg)); if (it != byReg.end() && it->second == i) byReg.erase(it); }
        if (!w.flight.empty()) { auto it = byFlight.find(flightKey(w.flight)); if (it != byFlight.end() && it->second == i) byFlight.erase(it); }
    };
    for (size_t i = 0; i < rows.size(); ++i) index(i);
    size_t freeCur = 0;   // ★ slots below it are known used (an absorbed row's freed slot moves it back)
    auto icaoOk = [&](const Row& w, uint32_t ic) { return !ic || !w.icao || w.icao == ic; };
    auto regOk = [&](const Row& w, const std::string& rk) { return rk.empty() || w.reg.empty() || regKey(w.reg) == rk; };
    for (const Update& u : ups) {
        if (!u.icao && u.reg.empty() && u.flight.empty()) continue;
        const std::string rk = regKey(clean(u.reg, 11)), fk = flightKey(clean(u.flight, 11));
        long a = -1, b = -1, c = -1;
        if (u.icao) { auto it = byIcao.find(u.icao); if (it != byIcao.end()) a = (long)it->second; }
        if (!rk.empty()) { auto it = byReg.find(rk); if (it != byReg.end() && icaoOk(rows[it->second], u.icao)) b = (long)it->second; }
        if (a < 0 && b < 0 && !fk.empty()) {
            auto it = byFlight.find(fk);
            if (it != byFlight.end() && icaoOk(rows[it->second], u.icao) && regOk(rows[it->second], rk)) c = (long)it->second;
        }
        long at = a >= 0 ? a : b >= 0 ? b : c;
        // ★ the update names two rows (its address one, its registration the other): they are one aircraft
        if (a >= 0 && b >= 0 && a != b) { unindex((size_t)b); absorb(rows[(size_t)a], rows[(size_t)b]); rows[(size_t)b] = Row(); dirty[(size_t)b] = 1; freeCur = std::min(freeCur, (size_t)b); }
        if (at < 0) {
            // a free slot, else the row heard longest ago. ★ beta98-2 the free slots are found by ONE forward cursor (the
            // table can be 16 384 rows: a scan from 0 per new aircraft was O(rows²) on a busy start)
            long freeI = -1, oldest = -1;
            while (freeCur < rows.size() && rows[freeCur].used) ++freeCur;
            if (freeCur < rows.size()) freeI = (long)freeCur;
            else for (size_t i = 0; i < rows.size(); ++i) if (oldest < 0 || rows[i].lastMs < rows[(size_t)oldest].lastMs) oldest = (long)i;
            at = freeI >= 0 ? freeI : oldest;
            if (at < 0) continue;
            unindex((size_t)at);
            rows[(size_t)at] = Row();
        } else unindex((size_t)at);
        apply(rows[(size_t)at], u);
        dirty[(size_t)at] = 1;
        index((size_t)at);
    }
    std::vector<size_t> out;
    for (size_t i = 0; i < rows.size(); ++i) if (dirty[i]) out.push_back(i);
    return out;
}

/** ★ The table: a file in `dir` under flock, or (dir "") the same bytes in memory under a mutex. */
class Table {
public:
    void setDir(const std::string& d) { std::lock_guard<std::mutex> lk(m_); dir_ = d; }
    std::string dir() { std::lock_guard<std::mutex> lk(m_); return dir_; }
    std::string path() { std::lock_guard<std::mutex> lk(m_); return dir_.empty() ? std::string() : dir_ + "/" + kFile; }

    /** Merge one writer's updates and the ground stations it heard. Returns the rows changed. `adsbLive`: this writer's
     *  ADS-B decoder is running now — the header's stamp (kAdsbLiveSec) says so to every reader. */
    size_t write(const std::vector<Update>& ups0, const std::vector<GsHeard>& gs, int64_t nowMs, bool adsbLive = false, const std::string& asId = std::string()) {
        // ★★★ beta96 every update carries the radio that heard it: this process's radio (vibe_log_radio.h mine()), or `asId`
        //     for a writer that is not this radio (a feed: give it its own id, e.g. "feed", so the maps' OTHER RADIOS switch
        //     hides it on a radio). No id (the Android app's own radio, a test) = untagged = unknown.
        const uint32_t bit = radioBit(asId.empty() ? vibe::logradio::mine() : asId);
        std::vector<Update> tagged;
        const std::vector<Update>* upsP = &ups0;
        if (bit && !ups0.empty()) { tagged = ups0; for (Update& u : tagged) u.radios |= bit; upsP = &tagged; }
        const std::vector<Update>& ups = *upsP;
        Io io(*this, false);
        if (!io.ok()) return 0;
        if (adsbLive) io.write(kAdsbLiveAt, &nowMs, sizeof nowMs);
        if (ups.empty() && gs.empty()) return 0;
        std::vector<Row> rows(cap());
        std::vector<Rec> recs(cap());
        io.read(kHeader + kGs * kGsSize, recs.data(), (size_t)cap() * kRecSize, true);
        for (uint32_t i = 0; i < cap(); ++i) rows[i] = fromRec(recs[i]);
        const std::vector<size_t> d = mergeInto(rows, ups, nowMs);
        for (size_t i : d) { const Rec r = toRec(rows[i]); io.write(kHeader + (uint64_t)kGs * kGsSize + (uint64_t)i * kRecSize, &r, sizeof r); }
        if (!gs.empty()) {
            GsRec g[kGs];
            io.readRaw(kHeader, g, sizeof g);
            for (const auto& h : gs) if (h.id >= 0 && h.id < (int)kGs && h.ms >= g[h.id].ms) { g[h.id].ms = h.ms; g[h.id].khz = h.khz; }
            io.write(kHeader, g, sizeof g);
        }
        return d.size();
    }
    /** Every row heard since `sinceMs` (0 = all still kept), newest first, and the ground stations. `adsbLiveMs`: when a
     *  radio's ADS-B decoder last said it was running (0 = never, since this file was made). */
    std::vector<Row> read(int64_t nowMs, int64_t sinceMs, std::vector<GsHeard>* gs = nullptr, int64_t* adsbLiveMs = nullptr) {
        std::vector<Row> out;
        Io io(*this, true);
        if (!io.ok()) return out;
        if (adsbLiveMs) { int64_t v = 0; io.readRaw(kAdsbLiveAt, &v, sizeof v); *adsbLiveMs = v > 0 && v <= nowMs + 60000 ? v : 0; }
        std::vector<Rec> recs(cap());
        io.read(kHeader + kGs * kGsSize, recs.data(), (size_t)cap() * kRecSize, true);
        for (const Rec& r : recs) {
            if (r.used != 1) continue;
            Row w = fromRec(r);
            if (nowMs - w.lastMs > kKeepSec * 1000 || w.lastMs < sinceMs) continue;
            out.push_back(std::move(w));
        }
        std::sort(out.begin(), out.end(), [](const Row& a, const Row& b) { return a.lastMs > b.lastMs; });
        if (gs) {
            GsRec g[kGs];
            io.readRaw(kHeader, g, sizeof g);
            for (int i = 0; i < (int)kGs; ++i) if (g[i].ms > 0 && nowMs - g[i].ms <= kKeepSec * 1000 && std::isfinite(g[i].khz)) gs->push_back({ i, g[i].ms, g[i].khz });
        }
        return out;
    }
    /** ★★ b101 fold this process's HFDL counts into the header's window (hfdlFold), under the file's lock. */
    void hfdlWrite(bool live, const HfdlCounts& add, int64_t nowMs) {
        Io io(*this, false);
        if (!io.ok()) return;
        HfdlWin w;
        io.readRaw(kHfdlAt, &w, sizeof w);
        hfdlFold(w, live, add, nowMs);
        io.write(kHfdlAt, &w, sizeof w);
    }
    /** ★★ b101 the server's HFDL messages a minute (hfdlPerMin; −1 = no HFDL decoding) — one 40-byte read. */
    double hfdlRate(int64_t nowMs) {
        Io io(*this, true);
        if (!io.ok()) return -1;
        HfdlWin w;
        io.readRaw(kHfdlAt, &w, sizeof w);
        return hfdlPerMin(w, nowMs);
    }
    /** ★ beta96 the registry beside the file (bit n = line n): the ids a row's radios mask names. Empty without a directory. */
    std::vector<std::string> radioRegistry() { return vibe::logradio::readRegistry(dir()); }
    /** Forget everything (tests). */
    void reset() {
        std::lock_guard<std::mutex> lk(m_);
        bitId_.clear(); bit_ = 0;
        mem_.clear();
        if (!dir_.empty()) ::unlink((dir_ + "/" + kFile).c_str());
    }

private:
    /** ★ One locked access: the file (flock, made at its full size, a wrong magic / version / size re-made empty) or the
     *  memory copy (the mutex). */
    struct Io {
        Table& t; bool shared; int fd = -1; bool mem = false; std::unique_lock<std::mutex> lk;
        Io(Table& tt, bool sh) : t(tt), shared(sh), lk(tt.m_) {
            if (t.dir_.empty()) {
                mem = true;
                if (t.mem_.size() != fileBytes()) { t.mem_.assign(fileBytes(), 0); Header h; std::memcpy(t.mem_.data(), &h, sizeof h); }
                return;
            }
            lk.unlock();   // ★ the file's own lock serialises writers across processes; the mutex only guards dir_ / mem_
            const std::string p = t.dir_ + "/" + kFile;
            fd = ::open(p.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
            if (fd < 0) return;
            ::flock(fd, LOCK_EX);   // ★ the check-and-make below needs it exclusive; a reader downgrades after
            struct stat st{};
            Header h{};
            const bool good = ::fstat(fd, &st) == 0 && (uint64_t)st.st_size == fileBytes() && ::pread(fd, &h, sizeof h, 0) == (ssize_t)sizeof h
                              && h.magic == kMagic && h.version == kVersion && h.cap == cap() && h.recSize == kRecSize;
            if (!good) {
                if (::ftruncate(fd, 0) != 0 || ::ftruncate(fd, (off_t)fileBytes()) != 0) { ::flock(fd, LOCK_UN); ::close(fd); fd = -1; return; }
                Header nh;
                if (::pwrite(fd, &nh, sizeof nh, 0) != (ssize_t)sizeof nh) { ::flock(fd, LOCK_UN); ::close(fd); fd = -1; return; }
            }
            if (shared) ::flock(fd, LOCK_SH);
        }
        ~Io() { if (fd >= 0) { ::flock(fd, LOCK_UN); ::close(fd); } }
        bool ok() const { return mem || fd >= 0; }
        void readRaw(uint64_t at, void* p, size_t n) {
            if (mem) { std::memcpy(p, t.mem_.data() + at, n); return; }
            char* c = (char*)p; size_t got = 0;
            while (got < n) { const ssize_t k = ::pread(fd, c + got, n - got, (off_t)(at + got)); if (k <= 0) break; got += (size_t)k; }
            if (got < n) std::memset(c + got, 0, n - got);
        }
        void read(uint64_t at, Rec* recs, size_t bytes, bool) {
            // records are kRecSize apart on disk, sizeof(Rec) in memory
            std::vector<char> raw(bytes);
            readRaw(at, raw.data(), bytes);
            for (uint32_t i = 0; i < cap(); ++i) std::memcpy(&recs[i], raw.data() + (size_t)i * kRecSize, sizeof(Rec));
        }
        void write(uint64_t at, const void* p, size_t n) {
            if (mem) { std::memcpy(t.mem_.data() + at, p, n); return; }
            const char* c = (const char*)p; size_t put = 0;
            while (put < n) { const ssize_t k = ::pwrite(fd, c + put, n - put, (off_t)(at + put)); if (k <= 0) break; put += (size_t)k; }
        }
    };
    /** ★ beta96 the mask bit for `id` in this table's registry (resolved once per id, appended under its flock the first
     *  time); 0 = none (no id, no directory, the registry full). */
    uint32_t radioBit(const std::string& id) {
        if (id.empty()) return 0;
        std::string d;
        { std::lock_guard<std::mutex> lk(m_); if (id == bitId_) return bit_; d = dir_; }
        const int b = d.empty() ? -1 : vibe::logradio::bitFor(d, id);
        std::lock_guard<std::mutex> lk(m_);
        if (id != vibe::logradio::mine()) return b >= 0 ? (1u << b) : 0u;   // ★ a feed's id: not cached over our own
        bitId_ = id; bit_ = b >= 0 ? (1u << b) : 0u;
        return bit_;
    }
    std::mutex m_;
    std::string dir_;
    std::vector<char> mem_;
    std::string bitId_;
    uint32_t bit_ = 0;
};
inline Table& table() { static Table t; return t; }

// ── The JSON the AVIATION MAP reads (GET /vibeserver/aircraft.json) ────────────────────────────────────────────────
inline std::string jsonEsc(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c < 0x20 || c == 0x7F) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += char(c);
    }
    return o;
}
/** ★ beta88: is a radio decoding ADS-B now (the header's stamp, kAdsbLiveSec)? */
inline bool adsbLiveNow(int64_t adsbLiveMs, int64_t nowMs) { return adsbLiveMs > 0 && nowMs - adsbLiveMs <= kAdsbLiveSec * 1000; }
/** ★ beta88: an aircraft ADS-B heard NOW — within kAdsbNowSec, and only while a radio is decoding ADS-B. */
inline bool adsbHeardNow(const Row& w, int64_t adsbLiveMs, int64_t nowMs) {
    return ((w.srcMask >> kAdsb) & 1) && adsbLiveNow(adsbLiveMs, nowMs) && nowMs - w.srcMs[kAdsb] <= kAdsbNowSec * 1000;
}
/** `labelName(label)` → the plain-words meaning (vibe_avi_service.h's table — passed in so this header stands alone).
 *  ★ beta88 `adsbLiveMs` (Table::read's; < 0 = not given): the map's ADS-B state — "adsbLive" 1/0 (a radio is decoding
 *  ADS-B now), "adsbLast" (seconds since one last was; -1 never), "adsbNow" (aircraft ADS-B heard in the last kAdsbNowSec
 *  — the count the map shows), "adsbOff" (the owner switched ADS-B off). The rows stay the hour: the datalink needs it, and
 *  the clients apply the same now-rule (aviationMap.ts avNowRule). */
/** ★★ V12 beta91 WHAT EACH AIRCRAFT IS, FOR EVERY SOURCE (Stuart, 2026-11-22: "our adsb logos and silhouettes could apply
 *  to vdl2 acars hfdl cant it, they are the same aircraft after all"). `extra` (vibe_aircraft_info.h's Cache::extra —
 *  passed in, so this header stands alone) fills, for one row, what the aircraft data says: the registration / type
 *  where the row has none, `fields` — the ADS-B aircraft data's own JSON members (op, opName, logo, sil, country,
 *  countryName, mil, desc, wtc, eng, species), pre-formatted as ",\"op\":\"RYR\",…" — and `route` (the ADS-B route
 *  object) used only where the row has no airports of its own. ★ A map lookup, never a table read: the network thread
 *  must not wait on the aircraft data. */
struct Extra {
    std::string reg, type, fields, route;
    /** ★ beta96 what the glyph needs, plain (the community feed's compact rows carry them — iconClassOf in adsblayer.js
     *  picks the glyph from them): wake class L/M/H/J, the description letter (L/S/A/H/G/T), engines ("2J"), military. */
    std::string wtc, species, eng;
    bool mil = false;
};
using ExtraFn = std::function<void(const Row&, Extra&)>;
inline std::string toJson(const std::vector<Row>& rows, const std::vector<GsHeard>& gs, int64_t nowMs,
                          const std::function<std::string(const std::string&)>& labelName = nullptr,
                          const std::function<bool(int, std::string&, double&, double&)>& gsInfo = nullptr,
                          int64_t adsbLiveMs = -1, bool adsbOff = false, const ExtraFn& extra = nullptr,
                          const std::vector<std::string>& radioReg = {}) {
    char b[256];
    std::snprintf(b, sizeof b, "{\"now\":%lld,\"count\":%zu", (long long)(nowMs / 1000), rows.size());
    std::string o = b;
    if (adsbLiveMs >= 0) {
        size_t n = 0;
        for (const Row& w : rows) if (adsbHeardNow(w, adsbLiveMs, nowMs)) ++n;
        std::snprintf(b, sizeof b, ",\"adsbLive\":%d,\"adsbLast\":%lld,\"adsbNow\":%zu,\"adsbWin\":%lld%s",
                      adsbLiveNow(adsbLiveMs, nowMs) ? 1 : 0, adsbLiveMs > 0 ? (long long)std::max<int64_t>(0, (nowMs - adsbLiveMs) / 1000) : -1LL,
                      n, (long long)kAdsbNowSec, adsbOff ? ",\"adsbOff\":1" : "");
        o += b;
    }
    o += ",\"aircraft\":[";
    bool first = true;
    for (const Row& w : rows) {
        o += first ? "{" : ",{"; first = false;
        if (w.icao) std::snprintf(b, sizeof b, "\"key\":\"%06X\",\"icao\":\"%06X\"", w.icao, w.icao);
        else if (!w.reg.empty()) std::snprintf(b, sizeof b, "\"key\":\"r:%s\"", jsonEsc(regKey(w.reg)).c_str());
        else std::snprintf(b, sizeof b, "\"key\":\"f:%s\"", jsonEsc(flightKey(w.flight)).c_str());
        o += b;
        auto str = [&](const char* k, const std::string& v) { if (!v.empty()) { o += ",\""; o += k; o += "\":\""; o += jsonEsc(v); o += '"'; } };
        Extra ex;
        if (extra) extra(w, ex);
        str("reg", w.reg.empty() ? ex.reg : w.reg); str("flight", w.flight); str("type", w.type.empty() ? ex.type : w.type);
        o += ex.fields;
        if (w.from.empty() && !ex.route.empty()) { o += ",\"route\":"; o += ex.route; }
        if (w.flags & 1) {
            std::snprintf(b, sizeof b, ",\"lat\":%.5f,\"lon\":%.5f,\"posAge\":%lld", w.lat, w.lon, (long long)std::max<int64_t>(0, (nowMs - w.posMs) / 1000));
            o += b;
            if (w.posSrc >= 0) str("posSrc", srcName(w.posSrc));
            if (w.flags & 2) { std::snprintf(b, sizeof b, ",\"alt\":%d", w.altFt); o += b; }
            { const Heading hd = headingOf(w);   // ★★ 11-28 a reported track, else one derived from two fixes (marked so)
              if (hd.has) { std::snprintf(b, sizeof b, ",\"trk\":%.0f%s", hd.deg, hd.derived ? ",\"trkSrc\":\"derived\"" : ""); o += b; } }
            if (w.flags & 8) { std::snprintf(b, sizeof b, ",\"gs\":%.0f", (double)w.gs); o += b; }
            if (w.flags & 16) o += ",\"ground\":1";
            str("posTime", w.posTime);
            if (offsiteOnly(w)) o += ",\"offsite\":1";   // ★★ b96-2 not counted in this server's range outline
        } else if (w.flags & 2) { std::snprintf(b, sizeof b, ",\"alt\":%d", w.altFt); o += b; }
        if (!w.from.empty()) { str("from", w.from); str("to", w.to); }
        if (!w.label.empty()) { str("label", w.label); if (labelName) str("labelName", labelName(w.label)); }
        str("app", w.app); str("via", w.via);
        o += ",\"src\":[";
        bool f1 = true;
        for (int s = 0; s < kNSrc; ++s) if ((w.srcMask >> s) & 1) { o += f1 ? "\"" : ",\""; o += srcName(s); o += '"'; f1 = false; }
        o += "],\"srcAge\":{";
        f1 = true;
        for (int s = 0; s < kNSrc; ++s) if ((w.srcMask >> s) & 1) {
            std::snprintf(b, sizeof b, "%s\"%s\":%lld", f1 ? "" : ",", srcName(s), (long long)std::max<int64_t>(0, (nowMs - w.srcMs[s]) / 1000));
            o += b; f1 = false;
        }
        // ★★★ beta96 "first": seconds since ANY radio here first heard it (the maps' THIS SESSION); "radios": the radios that
        //     heard it (absent = unknown — the maps show it under every radio)
        std::snprintf(b, sizeof b, "},\"age\":%lld,\"first\":%lld,\"n\":%u", (long long)std::max<int64_t>(0, (nowMs - w.lastMs) / 1000),
                      (long long)std::max<int64_t>(0, (nowMs - (w.firstMs ? w.firstMs : w.lastMs)) / 1000), w.count);
        o += b;
        if (w.radios && !radioReg.empty()) {
            const std::vector<std::string> ids = vibe::logradio::idsOf(radioReg, w.radios);
            if (!ids.empty()) { o += ",\"radios\":["; for (size_t i = 0; i < ids.size(); ++i) { if (i) o += ','; o += '"'; o += ids[i]; o += '"'; } o += ']'; }
        }
        o += '}';
    }
    o += "],\"stations\":[";
    first = true;
    for (const auto& g : gs) {
        std::string name; double lat = NAN, lon = NAN;
        if (!gsInfo || !gsInfo(g.id, name, lat, lon)) continue;
        std::snprintf(b, sizeof b, "%s{\"id\":%d,\"name\":\"%s\",\"lat\":%.1f,\"lon\":%.1f,\"khz\":%.0f,\"age\":%lld}", first ? "" : ",", g.id,
                      jsonEsc(name).c_str(), lat, lon, g.khz, (long long)std::max<int64_t>(0, (nowMs - g.ms) / 1000));
        o += b; first = false;
    }
    return o + "]}";
}

inline int64_t wallMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

/** ★★ THE SHARER: one thread per radio process. Every kFlushSec it asks each provider for what changed since its last
 *  flush (ADS-B's aircraft, the datalink table's rows — each under its own lock, briefly) and writes them, the decoders
 *  never waiting on the file. Bounded: a provider's batch is at most cap() updates. */
class Sharer {
public:
    using Provider = std::function<void(int64_t sinceMs, std::vector<Update>& out, std::vector<GsHeard>& gs)>;
    Sharer() { (void)table(); }   // ★ the table is made first, so it outlives this thread at exit
    ~Sharer() { stop(); }
    /** Register (or replace) a provider by name: "adsb", "avi". ★★ beta96 `asId`: the radio its updates are written as
     *  ("" = this process's own radio; "feed" = the server-level aircraft feeds, vibe_feeds.h kFeedRadioId) — each provider's
     *  updates go to Table::write in their own call with it, never mixed with another's. */
    void provide(const std::string& name, Provider p, const std::string& asId = std::string()) {
        { std::lock_guard<std::mutex> lk(m_); prov_[name] = { std::move(p), 0, asId }; }
        start_();
    }
    /** Tests: see every write the Sharer makes (updates, ground stations, the ADS-B stamp, asId) instead of the table. */
    using Writer = std::function<void(const std::vector<Update>&, const std::vector<GsHeard>&, int64_t, bool, const std::string&)>;
    void writerForTest(Writer w) { std::lock_guard<std::mutex> lk(m_); writer_ = std::move(w); }
    void remove(const std::string& name) { std::lock_guard<std::mutex> lk(m_); prov_.erase(name); if (name == "adsb") adsbLive_ = nullptr; }
    /** ★ beta88: "is this process's ADS-B decoder running now?" — asked each flush; true stamps the header (kAdsbLiveSec),
     *  so every radio's map knows whether ANY radio on the server is decoding ADS-B. Cheap (an atomic read). */
    void adsbLive(std::function<bool()> f) { std::lock_guard<std::mutex> lk(m_); adsbLive_ = std::move(f); }
    /** ★ beta96 …and another answer beside the decoder's: the server-level aircraft feeds (vibe_feeds.h) — an ADS-B feed
     *  source that is live counts as "decoding ADS-B now". nullptr removes it. */
    void adsbLiveExtra(const std::string& name, std::function<bool()> f) {
        std::lock_guard<std::mutex> lk(m_);
        if (f) liveExtra_[name] = std::move(f); else liveExtra_.erase(name);
    }
    /** Write now (a test; a mode leaving, so its last updates are not lost). Never from a DSP thread. */
    void flushNow() { std::lock_guard<std::mutex> fl(flushMtx_); flush_(); }
    void stop() {
        { std::lock_guard<std::mutex> lk(m_); run_ = false; }
        cv_.notify_all();
        if (th_.joinable()) th_.join();
    }

private:
    void start_() {
        std::lock_guard<std::mutex> lk(m_);
        if (run_) return;
        run_ = true;
        th_ = std::thread([this] {
            vibeDecoderThread("vibe-avshare");   // ★ decoder priority (vibe_thread.h): below network, audio and spectrum
            std::unique_lock<std::mutex> lk2(m_);
            while (run_) {
                cv_.wait_for(lk2, std::chrono::milliseconds((int)(kFlushSec * 1000)), [this] { return !run_; });
                if (!run_) break;
                lk2.unlock();
                { std::lock_guard<std::mutex> fl(flushMtx_); flush_(); }
                lk2.lock();
            }
        });
    }
    void flush_() {
        std::vector<std::pair<std::string, Provider>> ps;
        std::map<std::string, int64_t> since;
        std::map<std::string, std::string> asOf;
        Writer writer;
        { std::lock_guard<std::mutex> lk(m_); for (auto& kv : prov_) { ps.push_back({ kv.first, kv.second.fn }); since[kv.first] = kv.second.lastMs; asOf[kv.first] = kv.second.asId; }
          writer = writer_; }
        const int64_t now = wallMs();
        std::map<std::string, std::vector<Update>> byAs;   // ★★ beta96 each asId's updates in a call of their own ("" = ours)
        std::vector<GsHeard> gs;
        for (auto& p : ps) {
            std::vector<Update> u;
            // ★ a little overlap: an update stamped just before the last flush's clock read is not lost
            p.second(since[p.first] > 0 ? since[p.first] - 500 : 0, u, gs);
            if (u.size() > cap()) u.resize(cap());
            auto& ups = byAs[asOf[p.first]];
            ups.insert(ups.end(), std::make_move_iterator(u.begin()), std::make_move_iterator(u.end()));
        }
        std::vector<Update>& ups = byAs[std::string()];
        std::function<bool()> live;
        std::vector<std::function<bool()>> extra;
        { std::lock_guard<std::mutex> lk(m_); for (auto& p : ps) { auto it = prov_.find(p.first); if (it != prov_.end()) it->second.lastMs = now; } live = adsbLive_;
          for (auto& kv : liveExtra_) extra.push_back(kv.second); }
        bool adsbOn = live && live();
        for (auto& f : extra) if (!adsbOn && f && f()) adsbOn = true;
        auto put = [&](const std::vector<Update>& u, const std::vector<GsHeard>& g, bool live, const std::string& as) {
            if (writer) writer(u, g, now, live, as); else table().write(u, g, now, live, as);
        };
        if (!(ups.empty() && gs.empty() && !adsbOn)) put(ups, gs, adsbOn, std::string());
        for (auto& kv : byAs) if (!kv.first.empty() && !kv.second.empty()) put(kv.second, {}, adsbOn, kv.first);
        // ★★ b101 this process's HFDL messages into the server's rate (a test's writer sees only the rows)
        HfdlCounts hc;
        const bool hfdlOn = hfdlCounter().take(hc);
        if (!writer && (hfdlOn || !hc.empty())) table().hfdlWrite(hfdlOn, hc, now);
    }
    struct P { Provider fn; int64_t lastMs = 0; std::string asId; };
    std::mutex m_, flushMtx_;
    std::condition_variable cv_;
    std::map<std::string, P> prov_;
    std::function<bool()> adsbLive_;
    std::map<std::string, std::function<bool()>> liveExtra_;
    Writer writer_;
    bool run_ = false;
    std::thread th_;
};
inline Sharer& sharer() { static Sharer s; return s; }

}  // namespace vibeavshare
