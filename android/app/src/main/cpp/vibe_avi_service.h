// vibe_avi_service.h — V12 aviation datalink: the service around the decoders (vibe_acars.h, vibe_vdl2.h, vibe_hfdl.h).
// Its own thread fed by copy, the aircraft table every message lands in, and the JSON the clients draw.
// docs/v12/AVIATION.md §Service. Wired: the shim's "Aircraft datalink" mode (ACARS / VDL2, a whole-radio mode) and the
// listeners' HFDL decoder (vibe_hfdl_run.h) both land in sharedTracker(); /addon/hfdl/* is served from its HFDL rows.
//
// ★★★ OFF THE DSP THREAD, AND IT DROPS RATHER THAN WAITS (ADS-B's, ISM's and AIS's rule: Network > Audio > Spectrum >
//     Decoders). feed() copies and returns; a queue over half a second loses the OLDEST block and counts it.
// ★★★ ONE ROW PER AIRCRAFT, from every decoder: VDL2 names it by its ICAO 24-bit address (the AVLC source), ACARS by its
//     registration and flight, HFDL by its ICAO address (logons) or flight (performance / frequency data). A row keeps
//     whatever has been heard — registration, flight, ICAO, the last position, the labels — so the ADS-B view can join
//     it to the same aircraft by ICAO address (or by registration through the aircraft database).
// ★★★ MESSAGE BODIES ARE THE OWNER'S CHOICE (docs/v12/DECODER-RESEARCH.md §4.3). Flight IDs, registrations, positions
//     and labels are shown by default; ACARS free text only when the owner has switched `bodies` on (off by default,
//     with the jurisdiction notice on the setup page), to the owner — or, b104, per message type (ACARS / VDL2 / HFDL: Off /
//     Admin only / Everybody, the warning beside it; local_sdr_shim.cpp vsTextReach) to every listener of this server —
//     and never in a public gallery.
#pragma once
#include "vibe_acars.h"
#include "vibe_acars_apps.h"   // ★ what the messages say: positions, OOOI, ADS-C / CPDLC named (§Applications)
#include "vibe_vdl2.h"
#include "vibe_hfdl.h"
#include "vibe_avi_msglog.h"      // ★★★ b101 the message log: RAM + disk, 24 h
#include "vibe_aircraft_share.h"   // ★ V12 2026-11-16 the shared table every radio on the machine writes (the AVIATION MAP)
#include "vibe_dab_scan_store.h"    // ★★★ b101 vibedabscan::writeAtomic — the HFDL state file (temp + fsync + rename)
#include "vibe_log_radio.h"        // ★★★ b101 …named after this radio (its own table)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <string>
#include <thread>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace vibeavi {

inline std::string jsonEsc(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c < 0x20 || c == 0x7F) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += char(c);
    }
    return o;
}

/** A short, plain-words name for the common ACARS labels (ARINC 620 is paid; these are the widely published meanings). */
inline const char* labelName(const std::string& l) {
    static const struct { const char* l; const char* n; } t[] = {
        { "_\x7f", "link test / ack" }, { "Q0", "link test" }, { "SQ", "ground station squitter" }, { "H1", "message to/from crew or ops" },
        { "H2", "weather report" }, { "16", "position report" }, { "15", "position report" }, { "10", "departure" },
        { "11", "arrival" }, { "5U", "weather request" }, { "5Z", "airline ops" }, { "B6", "ADS-C" }, { "BA", "CPDLC / ATS" },
        { "SA", "media advisory" }, { "QA", "out of gate" }, { "QB", "off the ground" }, { "QC", "on the ground" }, { "QD", "in at the gate" },
        { "80", "airline ops" }, { "1L", "airline ops" }, { "Q1", "OOOI" }, { "RA", "uplink to the printer" },
        // ★ the labels vibe_acars_apps.h reads (libacars for the ATS ones, the MIT sample set for the OOOI ones)
        { "QP", "out of gate" }, { "QQ", "off the ground" }, { "QR", "on the ground" }, { "QS", "in at the gate" },
        { "AA", "ATS uplink (CPDLC / ADS-C)" }, { "A6", "ADS-C request" }, { "44", "position / OOOI" },
    };
    for (const auto& e : t) if (l == e.l) return e.n;
    return "";
}

struct Aircraft {
    uint32_t icao = 0;               ///< 0 = not known (ACARS alone)
    std::string reg, flight;
    double lat = NAN, lon = NAN, posAt = -1;
    // ★ from the ACARS applications (vibe_acars_apps.h) — flight data, shown by default like the registration
    bool hasAlt = false; int altFt = 0;
    std::string posSrc, posTime;     ///< "ADS-C" | "FMS" | "ACARS" | "HFDL"; the fix time AS REPORTED ("21:57:54", ":06:36")
    std::string from, to;            ///< ICAO airports from an OOOI / FMS / weather report
    std::string oooi, oooiTime;      ///< the last OUT / OFF / ON / IN event and its time ("20:30")
    std::string app;                 ///< the last structured message's application: "ADS-C", "CPDLC", "OOOI", "FMS", "position"
    double first = 0, last = 0;
    int count = 0;
    std::string via;                 ///< "VDL2 136.975", "ACARS 131.725", "HFDL 8977 (Reykjavik)"
    float level = -120;
    float snr = NAN;                  ///< ★ beta96 the aircraft's LAST message's SNR, dB (its decoder's own measure)
    const char* snrMode = "";        ///< ★ which scale: "acars" "vdl2" "hfdl300" "hfdl600" "hfdl1200" "hfdl1800" (src/utils/snrColour.ts)
    std::string lastLabel, lastText; ///< lastText: only kept when bodies are on
    unsigned lastTextBit = kTextAcars; ///< ★★★ b104 the type lastText came from (kTextAcars / kTextVdl2 / kTextHfdl)
    // ★ HFDL: the last burst's ground station, frequency and level, and when (the map's /addon/hfdl/aircraft fields)
    int gsId = -1; double hfdlKhz = 0, hfdlAt = -1; float hfdlLevel = 0;
    // ★ V12 2026-11-16 the shared table (vibe_aircraft_share.h): which decoders heard it and when (wall seconds), and how many
    //   of its messages have already been handed over
    uint8_t srcMask = 0; double srcAt[vibeavshare::kNSrc] = {}; int countShared = 0;
    /** ★★ 11-28 the heading DERIVED from its last two fixes of one source (vibe_aircraft_share.h derivedTrack) — NAN = none;
     *  dSrc: the source of the fix it was derived at (a later fix of another source, or past the 30 min, ends it) */
    double dTrk = NAN, dAt = -1; int dSrc = -1;
    int fixSrc = -1;   ///< ★★ 11-28 the source of the fix now held (posSrcCode when it was set)
    /** ★★★ b101 THE TRAIL (Stuart 12-03: "I thought we were remembering the trails for HFDL and VDL2 aircraft when we have
     *  tracked them over multiple check-ins"): every position fix, from every bearer (HFDL, VDL2, ACARS, ADS-C) — see
     *  trailAdd. Oldest first. `trailCut` = fixes the caps dropped (the answer's "N of M"); `trailSaved` = how many of
     *  `trail` are already in the fixes file (Tracker::saveState appends only the rest). */
    struct Fix { double t; float lat, lon; int32_t alt; uint8_t src; };
    std::vector<Fix> trail;
    uint32_t trailCut = 0;
    size_t trailSaved = 0;
};
/** ★★★ b101 the trail's rules: 24 h, at most trailPerAircraft() fixes an aircraft (RAM-scaled; the oldest go), and a box-wide ceiling from
 *  the RAM (trailCeiling — no fixed small cap: vibe_map_ceiling.h, 1/128 of the machine at 32 B a fix, never fewer than
 *  64 000). A fix within kTrailSameDeg of the last one, at the same altitude, is the same place reported again (two
 *  bearers carrying one report, an aircraft at the gate): the last fix's time moves on instead. */
static constexpr double kTrailKeepS = 86400;
static constexpr int32_t kTrailNoAlt = INT32_MIN;
static constexpr double kTrailSameDeg = 0.0005;
inline size_t trailCeiling() { return vibe::mapceil::rows(32, 64000, 4000000); }
/** ★★★ b101 (no fixed count caps on maps) the fixes ONE aircraft may keep: a 128th of the box-wide ceiling — 500 on the
 *  smallest box (the 64 000 floor), 512 at 256 MB, 2 048 at 1 GB, 8 192 at 4 GB, at most 16 384 — still only 24 h of them. */
inline size_t trailPerAircraft() { return std::min<size_t>(16384, std::max<size_t>(500, trailCeiling() / 128)); }
/** ★★★ b101 THE MAP'S KEY FOR AN AIRCRAFT WITH NO ICAO ADDRESS (UAL953 shown as "~1861A4", Stuart 12-03): the clients
 *  draw it under '~' + the low 24 bits of FNV-1a over its shared-table key — "r:" + the registration (vibeavshare::regKey),
 *  else "f:" + the flight (flightKey) — src/services/aviationMap.ts stableHex. The same hash here, so the trail endpoints
 *  find the aircraft the map asked for. */
inline uint32_t stableHex24(const std::string& key) {
    uint32_t h = 0x811c9dc5u;
    for (unsigned char c : key) { h ^= c; h *= 0x01000193u; }
    return h & 0xFFFFFFu;
}
/** Whether an aircraft known by `reg` / `flight` is the map's '~'-address `h` (by its registration's key or its flight's). */
inline bool stableHexIs(uint32_t h, const std::string& reg, const std::string& flight) {
    return (!reg.empty() && stableHex24("r:" + vibeavshare::regKey(reg)) == h) || (!flight.empty() && stableHex24("f:" + vibeavshare::flightKey(flight)) == h);
}
inline const char* trailSrcName(int s) { return s >= 0 && s < vibeavshare::kNSrc ? vibeavshare::srcName(s) : ""; }
/** Drop fixes older than kTrailKeepS (keeps trailSaved pointing at the same fixes). */
inline void trailPrune(Aircraft& a, double now) {
    size_t k = 0;
    while (k < a.trail.size() && now - a.trail[k].t > kTrailKeepS) ++k;
    if (!k) return;
    a.trail.erase(a.trail.begin(), a.trail.begin() + std::ptrdiff_t(k));
    a.trailSaved = a.trailSaved > k ? a.trailSaved - k : 0;
}
/** A fix for the trail (`alt` feet or kTrailNoAlt). @return true when a new fix was kept (not a repeat). */
inline bool trailAdd(Aircraft& a, double lat, double lon, int32_t alt, int src, double now) {
    if (!(std::fabs(lat) <= 90) || !(std::fabs(lon) <= 180)) return false;
    trailPrune(a, now);
    if (!a.trail.empty()) {
        Aircraft::Fix& l = a.trail.back();
        if (std::fabs(l.lat - lat) < kTrailSameDeg && std::fabs(l.lon - lon) < kTrailSameDeg && (alt == l.alt || alt == kTrailNoAlt)) {
            if (now > l.t && a.trailSaved < a.trail.size()) l.t = now;   // ★ not yet written: its time moves on
            return false;
        }
        if (now < l.t) return false;   // ★ never backwards (a late duplicate from a slower decoder)
    }
    if (a.trail.size() >= trailPerAircraft()) { a.trail.erase(a.trail.begin()); a.trailSaved = a.trailSaved ? a.trailSaved - 1 : 0; ++a.trailCut; }
    a.trail.push_back({ now, float(lat), float(lon), alt, uint8_t(src) });
    return true;
}
/** ★ The source a datalink row's POSITION came from (the shared table's code): ADS-C, HFDL, else the bearer it was heard on. */
inline int posSrcCode(const Aircraft& a) {
    return a.posSrc == "ADS-C" ? vibeavshare::kAdsc : a.posSrc == "HFDL" ? vibeavshare::kHfdl
         : a.via.compare(0, 4, "VDL2") == 0 ? vibeavshare::kVdl2 : a.via.compare(0, 4, "HFDL") == 0 ? vibeavshare::kHfdl : vibeavshare::kAcars;
}
/** ★★ 11-28 a new fix for `a` (its posSrc / via already set for it): the derived heading from the fix before, then the fix. */
inline void setFix(Aircraft& a, double lat, double lon, double now) {
    const int src = posSrcCode(a), prevSrc = a.fixSrc;
    const double d = std::isnan(a.lat) ? NAN
        : vibeavshare::derivedTrack(prevSrc, a.lat, a.lon, (int64_t)std::llround(a.posAt * 1000), src, lat, lon, (int64_t)std::llround(now * 1000));
    if (std::isfinite(d)) { a.dTrk = d; a.dAt = now; a.dSrc = src; }
    else if (!(a.dSrc == src && now - a.dAt <= vibeavshare::kDeriveMaxGapMs / 1000.0)) { a.dTrk = NAN; a.dSrc = -1; }   // ★ a short hop keeps it
    a.lat = lat; a.lon = lon; a.posAt = now; a.fixSrc = src;
    trailAdd(a, lat, lon, a.hasAlt ? int32_t(a.altFt) : kTrailNoAlt, src, now);   // ★★★ b101 the trail
}

/** ★ The HFDL ground stations (the public HFDL station list: id, name, position to a tenth of a degree). */
struct GroundStation { int id; const char* name; double lat, lon; };
inline const std::vector<GroundStation>& groundStations() {
    static const std::vector<GroundStation> v = {
        { 1, "San Francisco", 37.4, -122.4 }, { 2, "Molokai", 21.2, -157.2 }, { 3, "Reykjavik", 64.1, -21.9 },
        { 4, "Riverhead", 40.9, -72.6 }, { 5, "Auckland", -37.0, 174.8 }, { 6, "Hat Yai", 6.9, 100.4 },
        { 7, "Shannon", 52.7, -8.9 }, { 8, "Johannesburg", -26.1, 28.1 }, { 9, "Barrow", 71.3, -156.8 },
        { 10, "Muan", 35.0, 126.4 }, { 11, "Albrook", 9.0, -79.6 }, { 13, "Santa Cruz", -17.7, -63.1 },
        { 14, "Krasnoyarsk", 56.2, 92.5 }, { 15, "Al Muharraq", 26.3, 50.6 }, { 16, "Agana", 13.5, 144.8 },
        { 17, "Canarias", 27.9, -15.4 },
    };
    return v;
}

/** The table: one row per aircraft, merged from every decoder. Thread-safe. */
class Tracker {
public:
    explicit Tracker(bool bodies = false, MsgLog::Opts logOpts = MsgLog::Opts()) : log_(logOpts), bodies_(bodies) {}
    void setBodies(bool on) { std::lock_guard<std::mutex> lk(m_); bodies_ = on; if (!on) for (auto& a : rows_) a.lastText.clear(); }

    void addVdl2(const vibevdl2::Frame& f, double now) {
        std::lock_guard<std::mutex> lk(m_);
        const bool fromAc = f.src.type == 1;
        const uint32_t ic = fromAc ? f.src.addr : (f.dst.type == 1 ? f.dst.addr : 0);
        if (!ic) { ++other_; return; }
        Aircraft& a = row_(ic, f.hasAcars ? f.acars.reg : "", now, f.hasAcars && f.acarsCrcOk ? f.acars.flight : "");
        char via[48]; std::snprintf(via, sizeof via, "VDL2 %.3f", f.hz / 1e6);
        a.via = via;
        heard_(a, vibeavshare::kVdl2, now);
        if (fromAc) a.level = f.levelDb;
        a.snr = fromAc ? f.snrDb : NAN;   // ★ beta96 an uplink's SNR is the ground station's, not this aircraft's
        a.snrMode = "vdl2";
        if (f.hasAcars && f.acarsCrcOk) acars_(a, f.acars, now);
        ++msgs_; heardAt_(now);
    }
    void addAcars(const vibeacars::Block& b, double now) {
        std::lock_guard<std::mutex> lk(m_);
        if (b.reg.empty()) { ++other_; return; }
        Aircraft& a = row_(0, b.reg, now, b.flight);
        char via[48]; std::snprintf(via, sizeof via, "ACARS %.3f", b.hz / 1e6);
        a.via = via; a.level = b.levelDb; a.snr = b.downlink ? b.snrDb : NAN; a.snrMode = "acars";
        heard_(a, vibeavshare::kAcars, now);
        acars_(a, b, now);
        ++msgs_; heardAt_(now);
    }
    void addHfdl(const vibehfdl::Message& m0, double now) {
        std::lock_guard<std::mutex> lk(m_);
        stateDirty_ = true;   // ★★★ b101 the HFDL state file is written at most every kStateGapS (saveStateIfDue)
        vibehfdl::Message m = m0;
        heardGs_(m.downlink ? m.dstId : m.srcId, m.hz / 1e3, m.snrDb, now);
        /* ★★★ 12-01 WHO IS AIRCRAFT n? A ground station gives each aircraft a one-byte ID in its LOGON CONFIRM (uplink:
         *  the ICAO address and the ID); every later burst names the aircraft by that ID alone. Performance data, ACARS
         *  and ADS-C then arrive with a flight or a registration but no ICAO, and became rows of their own — the same
         *  aircraft two or three times, its position on a row the map did not match. The confirm is remembered per
         *  (frequency, ID) for an hour (a logoff or denial ends it) and every downlink from that ID takes its ICAO. */
        const int khz = int(std::lround(m.hz / 1e3));
        if (!m.downlink && m.assignedId >= 0 && m.icao) idIcao_[idKey_(khz, m.assignedId)] = { m.icao, now };
        if ((m.lpduType == 0x3F || m.lpduType == 0x2F) && m.icao)
            for (auto it = idIcao_.begin(); it != idIcao_.end();) { if (it->second.icao == m.icao && (it->first >> 8) == khz) it = idIcao_.erase(it); else ++it; }
        if (m.downlink && !m.icao && m.srcId >= 0 && m.srcId < 255) {
            auto it = idIcao_.find(idKey_(khz, m.srcId));
            if (it != idIcao_.end() && now - it->second.at <= kIdTtlS) m.icao = it->second.icao;
        }
        if (idIcao_.size() > 4096) for (auto it = idIcao_.begin(); it != idIcao_.end();) { if (now - it->second.at > kIdTtlS) it = idIcao_.erase(it); else ++it; }
        if (!m.downlink || (!m.icao && m.flight.empty() && !m.hasAcars)) { ++other_; return; }
        Aircraft& a = hfdlRow_(m.icao, m.hasAcars ? m.acars.reg : "", m.flight, now);
        char via[64]; std::snprintf(via, sizeof via, "HFDL %.0f%s%s", m.hz / 1e3, *vibehfdl::gsName(m.dstId) ? " " : "", vibehfdl::gsName(m.dstId));
        a.via = via;
        heard_(a, vibeavshare::kHfdl, now);
        a.gsId = m.dstId; a.hfdlKhz = m.hz / 1e3; a.hfdlAt = now; a.hfdlLevel = m.snrDb; a.snr = m.snrDb;
        { const int bps = vibehfdl::bitRate(m.mode); a.snrMode = bps >= 1800 ? "hfdl1800" : bps >= 1200 ? "hfdl1200" : bps >= 600 ? "hfdl600" : "hfdl300"; }
        if (!m.flight.empty()) a.flight = m.flight;
        // ★ the demodulator already refuses the "no fix" pattern; off-the-globe values are refused here too (the map)
        if (!std::isnan(m.lat) && !std::isnan(m.lon) && std::fabs(m.lat) <= 90.0 && std::fabs(m.lon) <= 180.0) { a.posSrc = "HFDL"; a.posTime.clear(); a.hasAlt = false; setFix(a, m.lat, m.lon, now); fixesDirty_ = true; }
        if (m.hasAcars && m.acarsCrcOk) acars_(a, m.acars, now);
        ++msgs_; heardAt_(now);
    }
    /** ★★★ beta97 hotfix (Stuart: "is the list limited to 200 messages only for VDL2?") THE MESSAGE LOG: every decoded datalink
     *  message (ACARS, VDL2, HFDL, ADS-C — every ACARS-bearing message this server decodes), in arrival order, each with a
     *  sequence number. ★★★ b101 (Stuart 11-30: "latest 500" at 5.4 messages/s — the newest 1500 were 4.5 minutes) now
     *  vibe_avi_msglog.h: the newest in RAM (a RAM-scaled ceiling, never fewer than kLogMax) and EVERY message on disk for
     *  24 h (setLogDir), across restarts, numbers never going backwards. A body is kept only while the owner's bodies switch
     *  is on (the same rule as the aircraft table's lastText), at most kLogTextMax. */
    static constexpr size_t kLogMax = MsgLog::kRamFloor;   ///< the RAM's floor (the beta97 log's whole size)
    static constexpr double kLogKeepS = MsgLog::kKeepS;
    static constexpr size_t kLogTextMax = 220;
    /** The log's folder (<gallery>/.avmsgs); '' = RAM only. */
    void setLogDir(const std::string& dir) { log_.setDir(dir); }
    MsgLog& log() { return log_; }
    /** The old call (window / since / max): {"v":2,"seq","keep","max","total","more","from","disk","msgs":[…],"trunc"}. */
    std::string msgsJson(double now, unsigned long long since, double windowS, size_t maxN, bool withText) {
        MsgLog::Query q; q.since = since; q.windowS = windowS; q.max = maxN; q.withText = withText;
        return msgsJson(now, q);
    }
    /** ★ b101 with paging back (before=), one aircraft (key=) and the total — vibe_avi_msglog.h json. */
    std::string msgsJson(double now, const MsgLog::Query& q) {
        return log_.json(now, q, [](const std::string& l) { return labelName(l); }, [](const std::string& x) { return jsonEsc(x); });
    }
    /** Rows heard in the last `keepS` seconds, newest first: {"aircraft":[{icao, reg, flight, lat, lon, via, n, age, label, text}]}. */
    /** `withText`: the asker may see every type's message bodies — still only when the owner switched them on. */
    std::string json(double now, double keepS = 3600, bool withText = true) { return jsonFor(now, keepS, withText ? kTextAll : 0u); }
    /** ★★★ b104 `textMask`: the message types (kText* bits) whose last text this asker may read — Off / Admin only /
     *  Everybody per type (local_sdr_shim.cpp vsAvTextMask); 0 = none. */
    std::string jsonFor(double now, double keepS, unsigned textMask) {
        loadStateIfNeeded(now);   // ★★★ b101
        std::lock_guard<std::mutex> lk(m_);
        std::vector<const Aircraft*> v;
        for (const auto& a : rows_) if (now - a.last <= keepS) v.push_back(&a);
        std::sort(v.begin(), v.end(), [](const Aircraft* x, const Aircraft* y) { return x->last > y->last; });
        std::string o = "{\"msgs\":" + std::to_string(msgs_);
        char cb[160];
        // ★★ beta96 (Stuart 11-26: "a messages per minute like ais … it will allow me to check antenna performance quickly"):
        //    the last 60 s, AIS's rule (vibe_ais_service.h) — over the time listened when that is under a minute
        while (!rateWin_.empty() && now - rateWin_.front() > 60) rateWin_.pop_front();
        if (start_ < 0) start_ = now;
        std::snprintf(cb, sizeof cb, ",\"msgRate\":%.2f", rateWin_.size() / std::min(60.0, std::max(1.0, now - start_)) * 60.0);
        o += cb;
        std::snprintf(cb, sizeof cb, ",\"apps\":{\"pos\":%llu,\"oooi\":%llu,\"adsc\":%llu,\"cpdlc\":%llu,\"unparsed\":%llu}",
                      (unsigned long long)nPos_, (unsigned long long)nOooi_, (unsigned long long)nAdsc_, (unsigned long long)nCpdlc_, (unsigned long long)nUnparsed_);
        o += cb;
        o += ",\"aircraft\":[";
        char b[160];
        for (size_t i = 0; i < v.size(); ++i) {
            const Aircraft& a = *v[i];
            if (i) o += ',';
            o += '{';
            if (a.icao) { std::snprintf(b, sizeof b, "\"icao\":\"%06X\",", a.icao); o += b; }
            if (!a.reg.empty()) o += "\"reg\":\"" + jsonEsc(a.reg) + "\",";
            if (!a.flight.empty()) o += "\"flight\":\"" + jsonEsc(a.flight) + "\",";
            if (!std::isnan(a.lat)) {
                std::snprintf(b, sizeof b, "\"lat\":%.4f,\"lon\":%.4f,\"posAge\":%.0f,", a.lat, a.lon, now - a.posAt); o += b;
                if (a.hasAlt) { std::snprintf(b, sizeof b, "\"alt\":%d,", a.altFt); o += b; }
                if (!a.posSrc.empty()) o += "\"posSrc\":\"" + jsonEsc(a.posSrc) + "\",";
                // ★★ 11-28 the heading derived from its last two fixes of one source — marked, it turns the icon only
                if (std::isfinite(a.dTrk)) { std::snprintf(b, sizeof b, "\"trk\":%.0f,\"trkSrc\":\"derived\",", a.dTrk); o += b; }
                if (!a.posTime.empty()) o += "\"posTime\":\"" + jsonEsc(a.posTime) + "\",";
            }
            if (!a.from.empty()) o += "\"from\":\"" + jsonEsc(a.from) + "\",\"to\":\"" + jsonEsc(a.to) + "\",";
            if (!a.oooi.empty()) o += "\"oooi\":\"" + jsonEsc(a.oooi) + "\",\"oooiTime\":\"" + jsonEsc(a.oooiTime) + "\",";
            if (!a.app.empty()) o += "\"app\":\"" + jsonEsc(a.app) + "\",";
            if (!a.lastLabel.empty()) o += "\"label\":\"" + jsonEsc(a.lastLabel) + "\",\"labelName\":\"" + jsonEsc(labelName(a.lastLabel)) + "\",";
            if (bodies_ && (textMask & a.lastTextBit) && !a.lastText.empty()) o += "\"text\":\"" + jsonEsc(a.lastText) + "\",";
            std::snprintf(b, sizeof b, "\"level\":%.1f,\"n\":%d,\"age\":%.0f,", a.level, a.count, now - a.last); o += b;
            // ★ beta96 the last message's SNR (MESSAGE-SNR.md: ACARS carrier / VDL2 burst over the channel floor, HFDL the
            //   equaliser's) — only when it came from the aircraft, as the level (a ground uplink says nothing of our aerial)
            if (a.snr == a.snr) { std::snprintf(b, sizeof b, "\"snr\":%.1f,\"sm\":\"%s\",", a.snr, a.snrMode); o += b; }
            o += "\"via\":\"" + jsonEsc(a.via) + "\"}";
        }
        o += "]}";
        return o;
    }
    size_t size() { std::lock_guard<std::mutex> lk(m_); return rows_.size(); }
    uint64_t messages() { std::lock_guard<std::mutex> lk(m_); return msgs_; }
    /** Forget every row (a fresh entry into the mode keeps nothing from a radio that has moved on). */
    void clear() { std::lock_guard<std::mutex> lk(m_); rows_.clear(); gs_.clear(); msgs_ = other_ = 0; rateWin_.clear(); start_ = -1; nPos_ = nOooi_ = nAdsc_ = nCpdlc_ = nUnparsed_ = 0; reasm_ = vibeacarsapps::Reassembler(); }


    /* ★★★ b101 THE HFDL PICTURE SURVIVES A RESTART (Stuart 12-02: after an update he has to "watch them all come back").
     *  What a restart lost, and has to re-learn from the air: the HFDL aircraft (the HFDL map, the AIR & SEA list), the
     *  ground stations this receiver has heard and on which frequencies (HFDL STATIONS), and — the slow one — the LOGON
     *  table (frequency, aircraft ID) → ICAO: an aircraft logs on ONCE per ground station, so after a restart its later
     *  bursts (performance data, ACARS, positions) came in under a one-byte ID nobody could name until its next logon,
     *  up to an hour on. The message list was already on disk (vibe_avi_msglog.h, <gallery>/.avmsgs) and is not repeated.
     *
     *  ── The file: <gallery>/.hfdl/<radio id>.state (this radio's own table; "radio" where it has no id) ──
     *  Text, one record a line, tab-separated: "HFDLSTATE 1 <saved at>" then G (a ground station heard: id, when, level,
     *  kHz,…) · I (a logon: kHz, aircraft ID, ICAO, when) · A (an HFDL aircraft row, the fields below). Every time is the
     *  WALL clock, as the table's own (the decoders stamp system_clock), so a restored row ages exactly as it would have
     *  aged had the server kept running: the same "age" / "last_seen", the same keep window, never shown as live (the
     *  message rate counts only this run). A fresh burst overrides a restored row field by field, as any burst does.
     *  ★ Kept: aircraft HFDL heard within kStateRowS (the HFDL map's keep), logons within kIdTtlS (their own TTL), ground
     *    stations within kStateGsS (a day — a server off longer starts its station list afresh). Never a message body.
     *  ★★★ SD-CARD WEAR (Stuart 12-02): never a write per message. The table is RAM; the file is rewritten only when HFDL
     *    changed something (dirty), at most every kStateGapS (5 min, the DX log's pace), by the Sharer's thread (never a
     *    decoder's), and once more on a clean stop (saveState — an update loses nothing). ~200 B an aircraft. */
    static constexpr double kStateGapS = 300, kStateRowS = 3600, kStateGsS = 86400;
    /** The gallery folder the state lives under ('' = none: RAM only). The file is read the first time it is wanted. */
    void setStateDir(const std::string& galleryDir) {
        std::lock_guard<std::mutex> lk(m_);
        stateDir_ = galleryDir.empty() ? std::string() : galleryDir + "/.hfdl";
    }
    /** The file this radio's state is in ('' = none). */
    std::string statePath() { std::lock_guard<std::mutex> lk(m_); return statePath_(); }
    /** Read the file if it has not been (or this radio's name changed since). Cheap after the first time. */
    void loadStateIfNeeded(double now) {
        std::lock_guard<std::mutex> lk(m_);
        const std::string p = statePath_();
        if (p.empty() || p == stateLoaded_) return;
        stateLoaded_ = p;
        loadState_(p, now);
        loadFixes_(fixesPath_(), now);   // ★★★ b101 the trails
        { const size_t n = rows_.size(); foldAll_(); if (rows_.size() != n) { fixesCompact_ = fixesDirty_ = stateDirty_ = true; } }   // ★ one row an aircraft
    }
    /** From the Sharer's thread every couple of seconds: write when HFDL changed something and kStateGapS has passed. */
    bool saveStateIfDue(double now) {
        loadStateIfNeeded(now);
        {
            std::lock_guard<std::mutex> lk(m_);
            trailBudget_(now);
            if (!(stateDirty_ || fixesDirty_) || now - stateWrote_ < kStateGapS) return false;
        }
        return saveState(now);
    }
    /** Write now when anything changed (a clean stop). The state file is rewritten (atomic); the trail's NEW fixes are
     *  APPENDED to <radio>.fixes — only what arrived since the last write, never the whole trail again — and that file is
     *  rewritten (atomic, the last 24 h only) when it has grown to over twice what is live. */
    bool saveState(double now) {
        std::string p, fp, text, fixes;
        bool doState = false, doFixes = false, compact = false;
        {
            std::lock_guard<std::mutex> lk(m_);
            p = statePath_();
            if (p.empty() || !(stateDirty_ || fixesDirty_)) return false;
            fp = fixesPath_();
            doState = stateDirty_; doFixes = fixesDirty_;
            if (doState) text = stateText_(now);
            if (doFixes) {
                size_t live = 0;
                for (auto& a : rows_) { trailPrune(a, now); live += a.trail.size(); }
                compact = fixesCompact_ || fixesFileBytes_ > 2 * live * 64 + (256u << 10);
                fixes = fixesText_(compact);
            }
            stateDirty_ = fixesDirty_ = false; stateWrote_ = now;
            if (compact) fixesCompact_ = false;
        }
        ::mkdir(p.substr(0, p.find_last_of('/')).c_str(), 0755);
        bool ok = true;
        if (doState) {
            const bool k = vibedabscan::writeAtomic(p, text);
            std::lock_guard<std::mutex> lk(m_);
            if (k) { ++stateWrites_; stateBytes_ += text.size(); } else { stateDirty_ = true; ok = false; }   // ★ tried again kStateGapS on
        }
        if (doFixes && (compact || !fixes.empty())) {
            const bool k = compact ? vibedabscan::writeAtomic(fp, fixes) : appendFile_(fp, fixes);
            std::lock_guard<std::mutex> lk(m_);
            if (k) { ++stateWrites_; stateBytes_ += fixes.size(); fixesFileBytes_ = compact ? fixes.size() : fixesFileBytes_ + fixes.size(); }
            else { fixesDirty_ = fixesCompact_ = true; ok = false; }   // ★ a failed append: the next write is a whole rewrite
        }
        return ok;
    }
    /** ★★★ b101 one aircraft's TRAIL (GET /addon/hfdl/trail/<icao>, and /adsb/trail/<hex> for an aircraft ADS-B has no trail
     *  for): {"type":"avi_trail","hex","n","of","pts":[[lat,lon,alt ft|null,t (unix s),"HFDL"|"VDL2"|"ACARS"|"ADS-C"],…]},
     *  oldest first. "of" > "n" when the caps dropped some ("N of M"). This radio's own table; an aircraft it never had a fix
     *  for is looked up in the machine's other radios' fixes files (<gallery>/.hfdl/<radio>.fixes — written at most 5 min ago). */
    std::string trailJson(const std::string& hex0, double now) {
        // ★★★ b101 "~xxxxxx" (or "%7Exxxxxx"): an aircraft with no ICAO address, by the map's own key (stableHex24)
        std::string hex = hex0;
        bool tilde = false;
        if (!hex.empty() && hex[0] == '~') { tilde = true; hex.erase(0, 1); }
        else if (hex.size() > 3 && hex[0] == '%' && hex[1] == '7' && (hex[2] == 'E' || hex[2] == 'e')) { tilde = true; hex.erase(0, 3); }
        uint32_t icao = 0; bool ok = hex.size() == 6;
        for (char c : hex) { const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; if (v < 0) { ok = false; break; } icao = icao << 4 | uint32_t(v); }
        std::vector<Aircraft::Fix> pts; uint32_t cut = 0; std::string dir, own;
        if (ok && (icao || tilde)) {
            loadStateIfNeeded(now);
            std::lock_guard<std::mutex> lk(m_);
            Aircraft* hit = nullptr;
            if (!tilde) { for (auto& a : rows_) if (a.icao == icao) { hit = &a; break; } }
            else {   // ★ the row with no address first (the map's '~' is that row's), else one that learnt its address since
                for (auto& a : rows_) if (!a.icao && stableHexIs(icao, a.reg, a.flight)) { hit = &a; break; }
                if (!hit) for (auto& a : rows_) if (stableHexIs(icao, a.reg, a.flight)) { hit = &a; break; }
            }
            if (hit) { trailPrune(*hit, now); pts = hit->trail; cut = hit->trailCut; }
            dir = stateDir_; own = fixesPath_();
        }
        if (ok && (icao || tilde) && pts.empty() && !dir.empty()) pts = trailFromFiles(dir, icao, own, now, tilde);
        char b[160];
        std::snprintf(b, sizeof b, "{\"type\":\"avi_trail\",\"hex\":\"%s%06x\",\"n\":%zu,\"of\":%zu,\"pts\":[", tilde ? "~" : "", ok ? icao : 0, pts.size(), pts.size() + cut);
        std::string o = b;
        for (size_t i = 0; i < pts.size(); ++i) {
            const auto& f = pts[i];
            if (f.alt == kTrailNoAlt) std::snprintf(b, sizeof b, "%s[%.4f,%.4f,null,%.0f,\"%s\"]", i ? "," : "", f.lat, f.lon, f.t, trailSrcName(f.src));
            else std::snprintf(b, sizeof b, "%s[%.4f,%.4f,%d,%.0f,\"%s\"]", i ? "," : "", f.lat, f.lon, int(f.alt), f.t, trailSrcName(f.src));
            o += b;
        }
        return o + "]}";
    }
    /** The fixes of `icao` in every <dir>/<radio>.fixes but `skip` (the other radios of the machine), the last 24 h, time order. */
    static std::vector<Aircraft::Fix> trailFromFiles(const std::string& dir, uint32_t icao, const std::string& skip, double now, bool tilde = false) {
        std::vector<Aircraft::Fix> out;
        DIR* dp = ::opendir(dir.c_str());
        if (!dp) return out;
        while (dirent* e = ::readdir(dp)) {
            const std::string n = e->d_name;
            if (n.size() < 7 || n.compare(n.size() - 6, 6, ".fixes") != 0 || dir + "/" + n == skip) continue;
            FILE* f = std::fopen((dir + "/" + n).c_str(), "r");
            if (!f) continue;
            char line[512];
            size_t read = 0;
            while (std::fgets(line, sizeof line, f) && (read += std::strlen(line)) < (32u << 20)) {
                FixLine x;
                if (!parseFixLine_(line, x) || now - x.f.t > kTrailKeepS) continue;
                if (tilde ? !stableHexIs(icao, x.reg, x.flight) : x.icao != icao) continue;
                out.push_back(x.f);
            }
            std::fclose(f);
        }
        ::closedir(dp);
        std::stable_sort(out.begin(), out.end(), [](const Aircraft::Fix& a, const Aircraft::Fix& b) { return a.t < b.t; });
        if (out.size() > trailPerAircraft()) out.erase(out.begin(), out.end() - std::ptrdiff_t(trailPerAircraft()));
        return out;
    }
    /** Tests: the fixes this table keeps for `icao` (0 = none). */
    size_t trailSize(uint32_t icao) { std::lock_guard<std::mutex> lk(m_); for (const auto& a : rows_) if (a.icao == icao) return a.trail.size(); return 0; }
    std::string fixesPath() { std::lock_guard<std::mutex> lk(m_); return fixesPath_(); }
    uint64_t stateWrites() { std::lock_guard<std::mutex> lk(m_); return stateWrites_; }
    uint64_t stateBytes() { std::lock_guard<std::mutex> lk(m_); return stateBytes_; }
    /** Tests: the (kHz, aircraft ID) → ICAO the logon table holds now (0 = none, or older than its hour). */
    uint32_t logonIcao(int khz, int id, double now) {
        std::lock_guard<std::mutex> lk(m_);
        auto it = idIcao_.find(idKey_(khz, id));
        return it != idIcao_.end() && now - it->second.at <= kIdTtlS ? it->second.icao : 0;
    }

    /** ★ /addon/hfdl/aircraft — the HFDL map's shape (src/components/MapOverlay.tsx fetchAC): an array of
     *  {key, icao, flight, reg, lat, lon, last_seen (unix s), gs_id, freq_khz, msg_count}. ★ No sig_level: the map reads
     *  it as dBFS and the demodulator measures an SNR — a wrong unit on a meter is worse than no meter. Rows HFDL has heard
     *  in the last `keepS` seconds; positions only where one was reported. `nowUnix` is the wall clock (the map ages by it). */
    std::string hfdlAircraftJson(double now, double nowUnix, double keepS = 3600) {
        loadStateIfNeeded(nowUnix);   // ★★★ b101 the HFDL picture from before a restart (aged, never live)
        std::lock_guard<std::mutex> lk(m_);
        std::string o = "[";
        char b[200];
        bool first = true;
        for (const auto& a : rows_) {
            if (a.hfdlAt < 0 || now - a.hfdlAt > keepS) continue;
            o += first ? "{" : ",{"; first = false;
            if (a.icao) std::snprintf(b, sizeof b, "\"key\":\"%06X\",\"icao\":\"%06X\",", a.icao, a.icao);
            else std::snprintf(b, sizeof b, "\"key\":\"%s\",", jsonEsc(!a.flight.empty() ? a.flight : a.reg).c_str());
            o += b;
            if (!a.flight.empty()) o += "\"flight\":\"" + jsonEsc(a.flight) + "\",";
            if (!a.reg.empty()) o += "\"reg\":\"" + jsonEsc(a.reg) + "\",";
            if (!std::isnan(a.lat)) { std::snprintf(b, sizeof b, "\"lat\":%.4f,\"lon\":%.4f,", a.lat, a.lon); o += b; }
            std::snprintf(b, sizeof b, "\"last_seen\":%.0f,\"gs_id\":%d,\"freq_khz\":%.0f,\"msg_count\":%d}",
                          nowUnix - (now - a.hfdlAt), a.gsId, a.hfdlKhz, a.count);
            o += b;
        }
        return o + "]";
    }
    /** ★ /addon/hfdl/groundstations — every station on the public list with its position; `frequencies` are the ones
     *  THIS receiver has heard it on (never a list of our own), `last_heard` (unix s) when heard (no dBFS level: see above). */
    std::string hfdlGroundStationsJson(double now, double nowUnix) {
        loadStateIfNeeded(nowUnix);   // ★★★ b101
        std::lock_guard<std::mutex> lk(m_);
        std::string o = "[";
        char b[200];
        bool first = true;
        for (const auto& g : groundStations()) {
            std::snprintf(b, sizeof b, "%s{\"gs_id\":%d,\"location\":\"%s\",\"lat\":%.1f,\"lon\":%.1f,\"frequencies\":[", first ? "" : ",",
                          g.id, g.name, g.lat, g.lon);
            o += b; first = false;
            auto it = gs_.find(g.id);
            if (it != gs_.end()) {
                bool f1 = true;
                for (double k : it->second.khz) { std::snprintf(b, sizeof b, "%s{\"freq_khz\":%.0f,\"enabled\":true}", f1 ? "" : ",", k); o += b; f1 = false; }
                std::snprintf(b, sizeof b, "],\"last_heard\":%.0f}", nowUnix - (now - it->second.at));
                o += b;
            } else o += "]}";
        }
        return o + "]";
    }

    /** ★★ V12 2026-11-16 THE SHARED TABLE's provider (vibe_aircraft_share.h Sharer): the rows heard since `sinceMs` (wall
     *  clock), as updates — never a message body — and the HFDL ground stations heard since. Under the table's lock, briefly. */
    void shareSince(int64_t sinceMs, std::vector<vibeavshare::Update>& out, std::vector<vibeavshare::GsHeard>& gs) {
        std::lock_guard<std::mutex> lk(m_);
        const double since = reshare_ ? 0.0 : sinceMs / 1000.0;   // ★★★ b101 rows just restored from the state file
        reshare_ = false;
        for (auto& a : rows_) {
            if (a.last < since || !a.srcMask) continue;
            vibeavshare::Update u;
            u.icao = a.icao; u.reg = a.reg; u.flight = a.flight; u.from = a.from; u.to = a.to; u.label = a.lastLabel; u.app = a.app; u.via = a.via;
            u.srcMask = a.srcMask;
            for (int s = 0; s < vibeavshare::kNSrc; ++s) u.srcMs[s] = (int64_t)std::llround(a.srcAt[s] * 1000);
            u.heardMs = (int64_t)std::llround(a.last * 1000);
            if (!std::isnan(a.lat)) {
                u.hasPos = true; u.lat = a.lat; u.lon = a.lon; u.posMs = (int64_t)std::llround(a.posAt * 1000);
                u.posSrc = posSrcCode(a);
                u.hasAlt = a.hasAlt; u.altFt = a.altFt; u.posTime = a.posTime;
            }
            u.count = (uint32_t)std::max(0, a.count - a.countShared); a.countShared = a.count;
            out.push_back(std::move(u));
            if (out.size() >= vibeavshare::cap()) break;
        }
        for (const auto& kv : gs_) if (kv.second.at >= since) {
            vibeavshare::GsHeard g; g.id = kv.first; g.ms = (int64_t)std::llround(kv.second.at * 1000); g.khz = kv.second.khz.empty() ? 0 : kv.second.khz.back();
            gs.push_back(g);
        }
    }

private:
    static void heard_(Aircraft& a, int src, double now) { a.srcMask |= uint8_t(1u << src); a.srcAt[src] = now; }
    void acars_(Aircraft& a, const vibeacars::Block& b, double now) {
        if (!b.reg.empty()) a.reg = b.reg;
        if (!b.flight.empty()) a.flight = b.flight;
        a.lastLabel = b.label;
        if (bodies_) a.lastText = b.text; else a.lastText.clear();
        a.lastTextBit = textBitOf(a.via);   // ★★★ b104 this message's type (the via was set for it just before)
        logMsg_(a, b, now);   // ★★★ beta97 hotfix EVERY message, not each aircraft's latest (the MESSAGES list's own log)
        // ★ the applications: only once the whole message is in (ETB blocks joined), only what vibe_acars_apps.h is sure of
        std::string whole;
        if (!reasm_.add(b, now, whole)) return;
        const vibeacarsapps::Result r = vibeacarsapps::parse(b.label, whole, b.downlink);
        if (r.kind.empty()) { if (!whole.empty()) ++nUnparsed_; return; }
        if (r.app == "cpdlc") { ++nCpdlc_; a.app = "CPDLC"; }        // ★ named only: CPDLC content is never decoded
        else if (r.app == "adsc") { ++nAdsc_; a.app = "ADS-C"; }
        else if (r.app == "oooi") { ++nOooi_; a.app = "OOOI"; }
        else if (r.app == "pos") { ++nPos_; a.app = r.kind.compare(0, 3, "FMS") == 0 ? "FMS" : "position"; }
        else a.app = "FMS";
        if (r.hasPos) {
            a.hasAlt = r.hasAlt; a.altFt = r.altFt;
            a.posSrc = r.app == "adsc" ? "ADS-C" : r.kind.compare(0, 3, "FMS") == 0 ? "FMS" : "ACARS";
            setFix(a, r.lat, r.lon, now);   // ★★ 11-28 with the heading from the fix before (same source)
            fixesDirty_ = true;             // ★★★ b101 the trail's fixes file (saveState)
            if (r.app == "adsc") heard_(a, vibeavshare::kAdsc, now);   // ★ the map names ADS-C beside its bearer
            a.posTime = vibeacarsapps::fixTimeText(r);
        }
        if (!r.from.empty()) { a.from = r.from; a.to = r.to; }
        if (!r.oooi.empty()) {
            a.oooi = r.oooi;
            char t[8];
            if (r.oooiSec >= 0) { std::snprintf(t, sizeof t, "%02d:%02d", r.oooiSec / 3600, r.oooiSec / 60 % 60); a.oooiTime = t; } else a.oooiTime.clear();
        }
        if (a.flight.empty() && !r.flight.empty()) a.flight = r.flight;
    }
    /* ★★★ b101 ONE AIRCRAFT, ONE ROW — WHATEVER IT WAS FIRST HEARD AS (Stuart 12-03). An aircraft is known by up to three
     *  names: its ICAO 24-bit address (VDL2's AVLC address, an HFDL logon, ADS-C), its REGISTRATION (ACARS, VDL2's ACARS) and
     *  its FLIGHT (HFDL performance / frequency data, ACARS). Messages give whichever they carry, in any order and on any
     *  bearer. The links:
     *   · the same ICAO address — always;
     *   · the same registration (compared as vibeavshare::regKey: no dots, hyphens or spaces) — unless the two rows have
     *     DIFFERENT ICAO addresses;
     *   · the same flight (flightKey) — only within kFlightLinkS of each other (a flight number is flown again the next day
     *     by another airframe), and never across two different ICAO addresses or two different registrations;
     *   · an HFDL burst that names only its one-byte aircraft ID takes the ICAO address its logon confirm gave (idIcao_).
     *  Whenever a message joins two names, every other row of the same aircraft is FOLDED into the one it landed on: the
     *  newest position, the whole trail (time order, repeats once), the counts, the first-heard time, the sources. The fixes
     *  file is then rewritten (its lines named the old rows) and the state file marked changed — no orphan trail. */
    static constexpr double kFlightLinkS = 3 * 3600;
    /** a == b as vibeavshare::regKey / flightKey compare them (the skipped characters, case), without building either key. */
    static bool keySame_(const std::string& a, const std::string& b, bool reg) {
        auto skip = [reg](char c) { return c == ' ' || c == '.' || (reg && c == '-'); };
        size_t i = 0, j = 0, n = 0;
        for (;;) {
            while (i < a.size() && skip(a[i])) ++i;
            while (j < b.size() && skip(b[j])) ++j;
            if (i == a.size() || j == b.size()) return i == a.size() && j == b.size() && n > 0;
            if (std::toupper((unsigned char)a[i]) != std::toupper((unsigned char)b[j])) return false;
            ++i; ++j; ++n;
        }
    }
    static bool regSame_(const std::string& a, const std::string& b) { return keySame_(a, b, true); }
    static bool fltSame_(const std::string& a, const std::string& b) { return keySame_(a, b, false); }
    /** Whether rows `h` and `o` are the same aircraft (the links above). */
    static bool sameAircraft_(const Aircraft& h, const Aircraft& o) {
        if (h.icao && o.icao) return h.icao == o.icao;
        if (!h.reg.empty() && !o.reg.empty() && !regSame_(h.reg, o.reg)) return false;
        if (regSame_(h.reg, o.reg)) return true;
        return fltSame_(h.flight, o.flight) && std::fabs(h.last - o.last) <= kFlightLinkS;
    }
    /** Fold `o` into `h` (see above). */
    void mergeRow_(Aircraft& h, const Aircraft& o) {
        if (!h.icao) h.icao = o.icao;
        if (h.reg.empty()) h.reg = o.reg;
        if (h.flight.empty()) h.flight = o.flight;
        if (!std::isnan(o.lat) && (std::isnan(h.lat) || o.posAt > h.posAt)) {
            h.lat = o.lat; h.lon = o.lon; h.posAt = o.posAt; h.posSrc = o.posSrc; h.posTime = o.posTime;
            h.hasAlt = o.hasAlt; h.altFt = o.altFt; h.fixSrc = o.fixSrc; h.dTrk = o.dTrk; h.dAt = o.dAt; h.dSrc = o.dSrc;
        }
        if (h.from.empty()) { h.from = o.from; h.to = o.to; }
        if (o.last > h.last) {   // ★ the newer row's last-message fields
            h.via = o.via; h.level = o.level; h.snr = o.snr; h.snrMode = o.snrMode; h.lastLabel = o.lastLabel; h.lastText = o.lastText; h.lastTextBit = o.lastTextBit;
            if (!o.app.empty()) h.app = o.app;
            if (!o.oooi.empty()) { h.oooi = o.oooi; h.oooiTime = o.oooiTime; }
        }
        if (o.hfdlAt > h.hfdlAt) { h.gsId = o.gsId; h.hfdlKhz = o.hfdlKhz; h.hfdlAt = o.hfdlAt; h.hfdlLevel = o.hfdlLevel; }
        h.first = h.first > 0 && o.first > 0 ? std::min(h.first, o.first) : std::max(h.first, o.first);
        h.last = std::max(h.last, o.last);
        h.count += o.count; h.countShared += o.countShared;
        h.srcMask |= o.srcMask;
        for (int k = 0; k < vibeavshare::kNSrc; ++k) h.srcAt[k] = std::max(h.srcAt[k], o.srcAt[k]);
        if (!o.trail.empty()) {   // ★★★ b101 one aircraft, one trail: the folded row's fixes join it, in time order, a repeat once
            std::vector<Aircraft::Fix> all = h.trail;
            all.insert(all.end(), o.trail.begin(), o.trail.end());
            std::stable_sort(all.begin(), all.end(), [](const Aircraft::Fix& x, const Aircraft::Fix& y) { return x.t < y.t; });
            std::vector<Aircraft::Fix> one;
            for (const auto& f : all) if (one.empty() || !(one.back().t == f.t && one.back().lat == f.lat && one.back().lon == f.lon)) one.push_back(f);
            h.trailCut += o.trailCut;
            const size_t cap = trailPerAircraft();
            if (one.size() > cap) { h.trailCut += uint32_t(one.size() - cap); one.erase(one.begin(), one.end() - std::ptrdiff_t(cap)); }
            h.trail.swap(one);
            h.trailSaved = 0; fixesCompact_ = true; fixesDirty_ = true;   // ★ the file's lines name the old row: rewrite it
        }
        stateDirty_ = true;
    }
    /** Fold every other row of the aircraft at `hit` into it. @return its index afterwards. */
    size_t foldInto_(size_t hit) {
        for (bool again = true; again;) {   // ★ a fold can teach `hit` a new name (an ICAO address, a registration): look again
            again = false;
            std::vector<size_t> fold;
            for (size_t i = 0; i < rows_.size(); ++i) if (i != hit && sameAircraft_(rows_[hit], rows_[i])) fold.push_back(i);
            for (size_t i : fold) {
                const uint32_t ic = rows_[hit].icao; const std::string rg = rows_[hit].reg;
                mergeRow_(rows_[hit], rows_[i]);
                if (rows_[hit].icao != ic || rows_[hit].reg != rg) again = true;
            }
            for (size_t k = fold.size(); k-- > 0;) {
                rows_.erase(rows_.begin() + std::ptrdiff_t(fold[k]));
                if (fold[k] < hit) --hit;
            }
        }
        return hit;
    }
    /** Every row folded (after a restore: lines written before a fold, rows from the state and the fixes files). */
    void foldAll_() { for (size_t i = 0; i < rows_.size(); ++i) i = foldInto_(i); }
    /** The row for this aircraft (any bearer): by ICAO address, else registration, else flight (the links above); a new one
     *  if none. The names this message carries are added to it, and the aircraft's other rows folded in. */
    Aircraft& row_(uint32_t icao, const std::string& reg, double now, const std::string& flight = "") {
        size_t hit = rows_.size();
        if (icao) for (size_t i = 0; i < rows_.size() && hit == rows_.size(); ++i) if (rows_[i].icao == icao) hit = i;
        if (hit == rows_.size() && !reg.empty())
            for (size_t i = 0; i < rows_.size() && hit == rows_.size(); ++i) if (regSame_(rows_[i].reg, reg) && (!icao || !rows_[i].icao)) hit = i;
        if (hit == rows_.size() && !flight.empty())
            for (size_t i = 0; i < rows_.size() && hit == rows_.size(); ++i) {
                const Aircraft& a = rows_[i];
                if (fltSame_(a.flight, flight) && (!icao || !a.icao) && (reg.empty() || a.reg.empty() || regSame_(a.reg, reg)) && now - a.last <= kFlightLinkS) hit = i;
            }
        if (hit == rows_.size()) {
            if (rows_.size() >= 2000) rows_.pop_front();
            rows_.emplace_back(); rows_.back().first = now;
            hit = rows_.size() - 1;
        }
        {
            Aircraft& h = rows_[hit];
            const bool named = (icao && !h.icao) || (!reg.empty() && h.reg.empty()) || (!flight.empty() && h.flight.empty());
            if (icao) h.icao = icao;
            if (!reg.empty()) h.reg = reg;
            if (h.flight.empty() && !flight.empty()) h.flight = flight;
            h.last = now;
            // ★ its fixes already in the file were written under its old names: rewrite the file at the next write (rare —
            //   once per name an aircraft learns), so no line is left under a name the aircraft no longer goes by
            if (named && h.trailSaved > 0) { fixesCompact_ = true; fixesDirty_ = true; }
            if (named) hit = foldInto_(hit);   // ★ a new name is the only thing that can join it to another row
        }
        Aircraft& h = rows_[hit];
        h.last = now; h.count++;
        return h;
    }
    Aircraft& hfdlRow_(uint32_t icao, const std::string& reg, const std::string& flight, double now) { return row_(icao, reg, now, flight); }
    // ── ★★★ b101 the HFDL state file (see setStateDir) ──
    std::string stateDir_, stateLoaded_;
    bool stateDirty_ = false, reshare_ = false;
    double stateWrote_ = -1e18;
    uint64_t stateWrites_ = 0, stateBytes_ = 0;
    std::string statePath_() const {
        if (stateDir_.empty()) return std::string();
        const std::string id = vibe::logradio::mine();
        return stateDir_ + "/" + (id.empty() ? std::string("radio") : id) + ".state";
    }
    // ── ★★★ b101 the trail's fixes file: <gallery>/.hfdl/<radio>.fixes, one fix a line, appended ──
    //   F \t t \t lat \t lon \t alt ft | "" \t source \t ICAO hex | "" \t registration \t flight     (~60 B a fix)
    bool fixesDirty_ = false, fixesCompact_ = false;
    uint64_t fixesFileBytes_ = 0;
    std::string fixesPath_() const { const std::string p = statePath_(); return p.empty() ? p : p.substr(0, p.size() - 6) + ".fixes"; }
    struct FixLine { Aircraft::Fix f{}; uint32_t icao = 0; std::string reg, flight; };
    static bool parseFixLine_(const std::string& l0, FixLine& x) {
        std::string l = l0; while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
        const std::vector<std::string> v = split_(l);
        if (v.size() != 9 || v[0] != "F") return false;
        char* e = nullptr;
        x.f.t = std::strtod(v[1].c_str(), &e); if (e == v[1].c_str() || !(x.f.t > 1e9)) return false;
        const double la = std::strtod(v[2].c_str(), nullptr), lo = std::strtod(v[3].c_str(), nullptr);
        if (!(std::fabs(la) <= 90) || !(std::fabs(lo) <= 180) || v[2].empty() || v[3].empty()) return false;
        x.f.lat = float(la); x.f.lon = float(lo);
        x.f.alt = v[4].empty() ? kTrailNoAlt : int32_t(std::strtol(v[4].c_str(), nullptr, 10));
        const int s = int(std::strtol(v[5].c_str(), nullptr, 10)); if (s < 0 || s >= vibeavshare::kNSrc) return false;
        x.f.src = uint8_t(s);
        x.icao = v[6].empty() ? 0 : uint32_t(std::strtoul(v[6].c_str(), nullptr, 16));
        x.reg = v[7]; x.flight = v[8];
        return x.icao || !x.reg.empty() || !x.flight.empty();
    }
    std::string fixesText_(bool all) {
        std::string o; char b[160];
        for (auto& a : rows_) {
            const size_t from = all ? 0 : std::min(a.trailSaved, a.trail.size());
            if (from >= a.trail.size()) continue;
            char ic[8] = ""; if (a.icao) std::snprintf(ic, sizeof ic, "%06X", a.icao);
            const std::string tail = std::string("\t") + ic + "\t" + field_(a.reg) + "\t" + field_(a.flight) + "\n";
            for (size_t i = from; i < a.trail.size(); ++i) {
                const auto& f = a.trail[i];
                if (f.alt == kTrailNoAlt) std::snprintf(b, sizeof b, "F\t%.1f\t%.5f\t%.5f\t\t%d", f.t, f.lat, f.lon, int(f.src));
                else std::snprintf(b, sizeof b, "F\t%.1f\t%.5f\t%.5f\t%d\t%d", f.t, f.lat, f.lon, int(f.alt), int(f.src));
                o += b; o += tail;
            }
            a.trailSaved = a.trail.size();
        }
        return o;
    }
    static bool appendFile_(const std::string& p, const std::string& text) {
        const int fd = ::open(p.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
        if (fd < 0) return false;
        size_t off = 0;
        while (off < text.size()) {
            const ssize_t w = ::write(fd, text.data() + off, text.size() - off);
            if (w < 0) { if (errno == EINTR) continue; ::close(fd); return false; }
            off += size_t(w);
        }
        const bool ok = ::fsync(fd) == 0;
        ::close(fd);
        return ok;
    }
    /** The box-wide ceiling (trailCeiling): over it, the oldest fixes everywhere go — the keep window shrinks a quarter at a
     *  time until the whole fits. Counted into each aircraft's trailCut ("N of M"). */
    void trailBudget_(double now) {
        size_t total = 0;
        for (const auto& a : rows_) total += a.trail.size();
        const size_t cap = trailCeiling();
        double keep = kTrailKeepS;
        while (total > cap && keep > 60) {
            keep *= 0.75; total = 0;
            for (auto& a : rows_) {
                size_t k = 0; while (k < a.trail.size() && now - a.trail[k].t > keep) ++k;
                if (k) { a.trail.erase(a.trail.begin(), a.trail.begin() + std::ptrdiff_t(k)); a.trailCut += uint32_t(k); a.trailSaved = a.trailSaved > k ? a.trailSaved - k : 0; }
                total += a.trail.size();
            }
        }
    }
    /** After the state file: the fixes file read back — each fix to its aircraft (ICAO, else registration, else flight); an
     *  aircraft with no row yet gets a row from its fixes alone (its identity, its last fix — aged as everything restored). */
    void loadFixes_(const std::string& path, double now) {
        FILE* f = std::fopen(path.c_str(), "r");
        if (!f) return;
        std::map<Aircraft*, std::vector<Aircraft::Fix>> got;
        std::vector<Aircraft> fresh;
        std::vector<std::pair<size_t, Aircraft::Fix>> freshFix;
        char line[512];
        size_t lines = 0, kept = 0, bytes = 0;
        auto find = [&](const FixLine& x) -> Aircraft* {
            for (auto& r : rows_) if ((x.icao && r.icao == x.icao) || (!x.icao && ((!x.reg.empty() && r.reg == x.reg) || (x.reg.empty() && r.flight == x.flight)))) return &r;
            return nullptr;
        };
        std::map<std::string, size_t> freshIdx;
        while (std::fgets(line, sizeof line, f)) {
            bytes += std::strlen(line); ++lines;
            if (bytes > (64u << 20)) break;
            FixLine x;
            if (!parseFixLine_(line, x) || now - x.f.t > kTrailKeepS) continue;
            ++kept;
            if (Aircraft* r = find(x)) { got[r].push_back(x.f); continue; }
            char k[16]; std::snprintf(k, sizeof k, "%06X", x.icao);
            const std::string key = x.icao ? std::string(k) : "R" + x.reg + "\x01F" + x.flight;
            auto it = freshIdx.find(key);
            if (it == freshIdx.end()) {
                Aircraft a; a.icao = x.icao; a.reg = x.reg; a.flight = x.flight; a.first = x.f.t;
                it = freshIdx.emplace(key, fresh.size()).first; fresh.push_back(std::move(a));
            }
            freshFix.push_back({ it->second, x.f });
        }
        std::fclose(f);
        fixesFileBytes_ = bytes;
        if (lines > 2 * kept + 64) { fixesCompact_ = true; fixesDirty_ = true; }   // ★ mostly expired lines: rewrite it
        auto settle = [&](Aircraft& a, std::vector<Aircraft::Fix>& v) {
            std::stable_sort(v.begin(), v.end(), [](const Aircraft::Fix& x, const Aircraft::Fix& y) { return x.t < y.t; });
            std::vector<Aircraft::Fix> all;
            for (const auto& fx : v) {   // ★ the same rules as trailAdd: a repeat is no new fix
                if (!all.empty() && std::fabs(all.back().lat - fx.lat) < kTrailSameDeg && std::fabs(all.back().lon - fx.lon) < kTrailSameDeg
                    && (fx.alt == all.back().alt || fx.alt == kTrailNoAlt)) { all.back().t = std::max(all.back().t, fx.t); continue; }
                all.push_back(fx);
            }
            if (all.size() > trailPerAircraft()) { a.trailCut += uint32_t(all.size() - trailPerAircraft()); all.erase(all.begin(), all.end() - std::ptrdiff_t(trailPerAircraft())); }
            const size_t saved = all.size();
            for (const auto& fx : a.trail) if (all.empty() || fx.t > all.back().t) all.push_back(fx);   // ★ live fixes since the start, after
            a.trail.swap(all);
            a.trailSaved = std::min(saved, a.trail.size());
        };
        for (auto& kv : got) settle(*kv.first, kv.second);
        if (!fresh.empty()) {
            std::vector<std::vector<Aircraft::Fix>> per(fresh.size());
            for (auto& pf : freshFix) per[pf.first].push_back(pf.second);
            for (size_t i = 0; i < fresh.size(); ++i) {
                Aircraft& a = fresh[i];
                settle(a, per[i]);
                if (a.trail.empty()) continue;
                const Aircraft::Fix& l = a.trail.back();
                a.last = l.t; a.first = a.trail.front().t; a.count = 1;
                a.lat = l.lat; a.lon = l.lon; a.posAt = l.t; a.fixSrc = l.src;
                a.hasAlt = l.alt != kTrailNoAlt; a.altFt = a.hasAlt ? l.alt : 0;
                a.posSrc = l.src == vibeavshare::kAdsc ? "ADS-C" : l.src == vibeavshare::kHfdl ? "HFDL" : "ACARS";
                a.via = trailSrcName(l.src);
                a.srcMask = uint8_t(1u << l.src); a.srcAt[l.src] = l.t;
                a.countShared = 1;
            }
            std::sort(fresh.begin(), fresh.end(), [](const Aircraft& x, const Aircraft& y) { return x.last > y.last; });
            for (auto& a : fresh) { if (a.trail.empty() || rows_.size() >= 2000) continue; rows_.push_front(std::move(a)); reshare_ = true; }
        }
    }
    /** A field for a tab-separated line: tabs and line breaks become spaces; every other byte stays (a label "_\x7f" must
     *  come back as itself — a fix's flight / registration is how it finds its aircraft again). */
    static std::string field_(const std::string& x) { std::string o; for (char c : x) o += (c == '\t' || c == '\n' || c == '\r') ? ' ' : c; return o; }
    static const char* snrModeOf_(const std::string& x) {
        static const char* k[] = { "acars", "vdl2", "hfdl300", "hfdl600", "hfdl1200", "hfdl1800" };
        for (const char* m : k) if (x == m) return m;
        return "";
    }
    std::string stateText_(double now) const {
        std::string o;
        char b[512];
        std::snprintf(b, sizeof b, "HFDLSTATE\t1\t%.1f\n", now); o += b;
        for (const auto& kv : gs_) {
            if (now - kv.second.at > kStateGsS) continue;
            std::snprintf(b, sizeof b, "G\t%d\t%.1f\t%.1f\t", kv.first, kv.second.at, kv.second.level); o += b;
            for (size_t i = 0; i < kv.second.khz.size(); ++i) { std::snprintf(b, sizeof b, "%s%.0f", i ? "," : "", kv.second.khz[i]); o += b; }
            o += '\n';
        }
        for (const auto& kv : idIcao_) {
            if (now - kv.second.at > kIdTtlS) continue;
            std::snprintf(b, sizeof b, "I\t%d\t%d\t%06X\t%.1f\n", kv.first >> 8, kv.first & 0xFF, kv.second.icao, kv.second.at); o += b;
        }
        for (const auto& a : rows_) {
            if (a.hfdlAt < 0 || now - a.hfdlAt > kStateRowS) continue;
            std::snprintf(b, sizeof b, "A\t%06X\t%.5f\t%.5f\t%.1f\t%d\t%d\t%.1f\t%.1f\t%d\t%.1f\t%.1f\t%d\t%.1f\t%.1f\t%.1f\t%.1f\t%d\t%.1f\t%d\t%d\t%u",
                          a.icao, a.lat, a.lon, a.posAt, a.hasAlt ? 1 : 0, a.altFt, a.first, a.last, a.count, (double)a.level, (double)a.snr,
                          a.gsId, a.hfdlKhz, a.hfdlAt, (double)a.hfdlLevel, a.dTrk, a.dSrc, a.dAt, a.fixSrc, a.countShared, (unsigned)a.srcMask);
            o += b;
            for (int s = 0; s < vibeavshare::kNSrc; ++s) { std::snprintf(b, sizeof b, "\t%.1f", a.srcAt[s]); o += b; }
            for (const std::string* x : { &a.reg, &a.flight, &a.posSrc, &a.posTime, &a.from, &a.to, &a.oooi, &a.oooiTime, &a.app, &a.via, &a.lastLabel })
                { o += '\t'; o += field_(*x); }
            o += '\t'; o += a.snrMode ? a.snrMode : "";
            o += '\n';
        }
        return o;
    }
    static std::vector<std::string> split_(const std::string& l) {
        std::vector<std::string> v; size_t p = 0;
        for (;;) { const size_t q = l.find('\t', p); v.push_back(l.substr(p, q == std::string::npos ? std::string::npos : q - p)); if (q == std::string::npos) break; p = q + 1; }
        return v;
    }
    /** Merge the file in: what the table already holds (a burst since the start) wins; expired lines are skipped. */
    void loadState_(const std::string& path, double now) {
        FILE* f = std::fopen(path.c_str(), "r");
        if (!f) return;
        std::string text; char buf[4096]; size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0 && text.size() < (8u << 20)) text.append(buf, n);
        std::fclose(f);
        if (text.compare(0, 11, "HFDLSTATE\t1") != 0) return;
        std::vector<Aircraft> add;
        size_t p = 0;
        while (p < text.size()) {
            size_t e = text.find('\n', p); if (e == std::string::npos) e = text.size();
            const std::vector<std::string> v = split_(text.substr(p, e - p));
            p = e + 1;
            auto d = [&](size_t i) { return i < v.size() ? std::strtod(v[i].c_str(), nullptr) : NAN; };
            auto in = [&](size_t i) { return i < v.size() ? (int)std::strtol(v[i].c_str(), nullptr, 10) : 0; };
            if (v[0] == "G" && v.size() >= 5) {
                const int id = in(1); const double at = d(2);
                if (id < 0 || id > 127 || !(now - at <= kStateGsS) || gs_.count(id)) continue;
                GsHeard g; g.at = at; g.level = float(d(3));
                size_t q = 0; const std::string& ks = v[4];
                while (q < ks.size() && g.khz.size() < 16) { size_t c = ks.find(',', q); if (c == std::string::npos) c = ks.size(); const double k = std::strtod(ks.substr(q, c - q).c_str(), nullptr); if (k > 0) g.khz.push_back(k); q = c + 1; }
                gs_[id] = g;
            } else if (v[0] == "I" && v.size() >= 5) {
                const int khz = in(1), id = in(2); const uint32_t icao = (uint32_t)std::strtoul(v[3].c_str(), nullptr, 16); const double at = d(4);
                if (!icao || id < 0 || id > 255 || !(now - at <= kIdTtlS)) continue;
                auto it = idIcao_.find(idKey_(khz, id));
                if (it == idIcao_.end() || it->second.at < at) idIcao_[idKey_(khz, id)] = { icao, at };
            } else if (v[0] == "A" && v.size() >= 22 + vibeavshare::kNSrc + 12) {
                Aircraft a;
                a.icao = (uint32_t)std::strtoul(v[1].c_str(), nullptr, 16);
                a.lat = d(2); a.lon = d(3); a.posAt = d(4); a.hasAlt = in(5) != 0; a.altFt = in(6); a.first = d(7); a.last = d(8); a.count = in(9);
                a.level = float(d(10)); a.snr = float(d(11)); a.gsId = in(12); a.hfdlKhz = d(13); a.hfdlAt = d(14); a.hfdlLevel = float(d(15));
                a.dTrk = d(16); a.dSrc = in(17); a.dAt = d(18); a.fixSrc = in(19); a.countShared = in(20); a.srcMask = uint8_t(in(21));
                for (int s = 0; s < vibeavshare::kNSrc; ++s) a.srcAt[s] = d(22 + s);
                size_t k = 22 + vibeavshare::kNSrc;
                for (std::string* x : { &a.reg, &a.flight, &a.posSrc, &a.posTime, &a.from, &a.to, &a.oooi, &a.oooiTime, &a.app, &a.via, &a.lastLabel }) *x = v[k++];
                a.snrMode = snrModeOf_(v[k]);
                if (!(a.hfdlAt >= 0) || !(now - a.hfdlAt <= kStateRowS) || !(a.last >= a.hfdlAt - 1)) continue;
                if (!(std::fabs(a.lat) <= 90) || !(std::fabs(a.lon) <= 180)) { a.lat = a.lon = NAN; a.posAt = -1; }
                if (!a.icao && a.reg.empty() && a.flight.empty()) continue;
                bool have = false;
                for (const auto& r : rows_)
                    if ((a.icao && r.icao == a.icao) || (!a.icao && ((!a.reg.empty() && r.reg == a.reg) || (a.reg.empty() && r.flight == a.flight)))) { have = true; break; }
                if (!have) add.push_back(std::move(a));
            }
        }
        // ★ oldest first, in FRONT of anything heard since the start: the table's eviction (oldest inserted) takes them first
        std::sort(add.begin(), add.end(), [](const Aircraft& x, const Aircraft& y) { return x.last > y.last; });
        for (auto& a : add) { if (rows_.size() >= 2000) break; rows_.push_front(std::move(a)); }
        if (!add.empty() || !gs_.empty()) reshare_ = true;
    }
    struct IdIcao { uint32_t icao; double at; };
    static constexpr double kIdTtlS = 3600;
    static int idKey_(int khz, int id) { return khz << 8 | (id & 0xFF); }
    std::unordered_map<int, IdIcao> idIcao_;   // ★ (frequency kHz, aircraft ID) → the ICAO its logon confirm gave
    struct GsHeard { double at = 0; float level = 0; std::vector<double> khz; };
    void heardGs_(int id, double khz, float level, double now) {
        if (id < 0 || id > 127) return;
        GsHeard& g = gs_[id];
        g.at = now; g.level = level;
        const double k = std::round(khz);
        if (std::find(g.khz.begin(), g.khz.end(), k) == g.khz.end()) {
            if (g.khz.size() >= 16) g.khz.erase(g.khz.begin());   // ★ bounded: a station has at most a dozen
            g.khz.push_back(k);
        }
    }
    std::mutex m_;
    std::deque<Aircraft> rows_;
    // ★★★ beta97 hotfix the message log — ★★★ b101 RAM + disk, 24 h (vibe_avi_msglog.h)
    MsgLog log_;
    void logMsg_(const Aircraft& a, const vibeacars::Block& b, double now) {
        if (b.label.empty() && b.text.empty()) return;
        LogMsg m;
        m.t = now; m.icao = a.icao; m.reg = a.reg; m.flight = a.flight; m.via = a.via; m.label = b.label;
        // the source: the decoder that heard THIS message (the row's via names it: "VDL2 136.975" · "ACARS 131.725" · "HFDL 8977 …")
        m.src = a.via.compare(0, 4, "VDL2") == 0 ? "VDL2" : a.via.compare(0, 4, "HFDL") == 0 ? "HFDL" : "ACARS";
        if (bodies_) m.text = b.text.size() > kLogTextMax ? b.text.substr(0, kLogTextMax) : b.text;
        m.snr = a.snr; m.snrMode = a.snrMode ? a.snrMode : "";
        log_.add(std::move(m));   // ★ pending: numbered and written by the log's own thread (or the next question), never here
    }
    std::map<int, GsHeard> gs_;   // ★ ≤ 128 ids
    bool bodies_;
    uint64_t msgs_ = 0, other_ = 0;
    /** ★★ beta96 when each message of the last minute arrived (msgRate), and when listening began (−1 = not yet) */
    std::deque<double> rateWin_;
    double start_ = -1;
    void heardAt_(double now) {
        if (start_ < 0) start_ = now;
        rateWin_.push_back(now);
        if (rateWin_.size() > 20000) rateWin_.pop_front();
    }
    uint64_t nPos_ = 0, nOooi_ = 0, nAdsc_ = 0, nCpdlc_ = 0, nUnparsed_ = 0;   ///< ★ unparsed = had text, no layout we are sure of
    vibeacarsapps::Reassembler reasm_;   // ★ bounded (32 messages × 8 blocks)
};

/** The whole-radio decoder (ACARS or VDL2) on its own thread. `kind` "acars" | "vdl2" | "acars+vdl2".
 *  ★★ V12 2026-11-24 "acars+vdl2" (the combined band, vibe_avi_mode.h): BOTH decoders on one wide capture, each on its
 *  OWN thread (a LANE: its own queue, its own channeliser), the channels split by isAcarsChannel. VDL2's channels then
 *  spread over its own workers (vibe_avi_workers.h) as before — D8PSK per channel is the heavy half; ACARS' four MSK
 *  channels sit on their lane's thread. A block is copied ONCE and shared by the lanes (at 8 MS/s half a second is 32 MB
 *  of samples; two copies would be 64). Each lane drops its own oldest past half a second, and counts it. */
class Service {
public:
    explicit Service(Tracker& t) : tr_(t) {}
    ~Service() { stop(); }
    /** ★ Which decoder a channel belongs to in the combined band: ACARS lives at 129–132 MHz, VDL2 at 136–137 MHz. */
    static bool isAcarsChannel(double hz) { return hz < 134.0e6; }
    void start(const std::string& kind, double hwCentreHz, double rateHz, const std::vector<double>& chans) {
        stop();
        kind_ = kind; rate_ = rateHz;
        std::vector<double> ac, vd;
        if (kind == "acars") ac = chans;
        else if (kind == "vdl2") vd = chans;
        else for (double h : chans) (isAcarsChannel(h) ? ac : vd).push_back(h);
        if (!vd.empty()) { lanes_.emplace_back(new Lane); lanes_.back()->vdl2.reset(new vibevdl2::Receiver(rateHz, hwCentreHz, vd)); }
        if (!ac.empty()) { lanes_.emplace_back(new Lane); lanes_.back()->acars.reset(new vibeacars::Receiver(rateHz, hwCentreHz, ac)); }
        { std::lock_guard<std::mutex> lk(mtx_); dropped_ = 0; run_ = true; health_ = Health(); clipN_ = clipSeen_ = 0; winStart_ = 0; }
        for (size_t i = 0; i < lanes_.size(); ++i) {
            Lane* L = lanes_[i].get();
            const bool first = i == 0;   // ★ the clip share is measured once, on the first lane
            L->th = std::thread([this, L, first] { vibeDecoderThread(L->acars ? "vibe-acars" : "vibe-vdl2"); loop_(*L, first); });   // ★ decoder priority (vibe_thread.h)
        }
    }
    void stop() {
        { std::lock_guard<std::mutex> lk(mtx_); run_ = false; }
        cv_.notify_all();
        for (auto& L : lanes_) if (L->th.joinable()) L->th.join();
        std::lock_guard<std::mutex> lk(mtx_);
        lanes_.clear();
    }
    bool running() { std::lock_guard<std::mutex> lk(mtx_); return run_; }
    /** From the DSP thread: copy once and return. Over half a second queued on a lane, that lane's OLDEST block goes
     *  (and is counted). */
    void feed(const cf32* iq, size_t n) {
        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (!run_ || lanes_.empty()) return;
            auto blk = std::make_shared<const std::vector<cf32>>(iq, iq + n);
            for (auto& L : lanes_) {
                L->q.push_back(blk);
                L->queued += n;
                while (L->queued > size_t(rate_ * 0.5) && L->q.size() > 1) { L->queued -= L->q.front()->size(); L->q.pop_front(); ++dropped_; }
            }
        }
        cv_.notify_all();
    }
    uint64_t dropped() { std::lock_guard<std::mutex> lk(mtx_); return dropped_; }
    uint64_t messages() const { return msgs_.load(); }
    const std::string& kind() const { return kind_; }
    /** How many decoders run (1, or 2 for "acars+vdl2") — each on its own thread. */
    size_t lanes() { std::lock_guard<std::mutex> lk(mtx_); return lanes_.size(); }
    /** ★ The gain rule's input (ISM's / AIS's vibeism::GainRule): the share of samples near full scale over the last
     *  second, measured on the service thread (every 4th sample), never the DSP's. `valid` once a second has passed. */
    struct Health { double clipFrac = 0; uint64_t msgs = 0; bool valid = false; };
    Health health() { std::lock_guard<std::mutex> lk(mtx_); return health_; }

private:
    struct Lane {
        std::unique_ptr<vibeacars::Receiver> acars;
        std::unique_ptr<vibevdl2::Receiver> vdl2;
        std::deque<std::shared_ptr<const std::vector<cf32>>> q;
        size_t queued = 0;
        std::thread th;
    };
    static double now_() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }
    void loop_(Lane& L, bool measure) {
        std::unique_lock<std::mutex> lk(mtx_);
        while (run_) {
            cv_.wait_for(lk, std::chrono::milliseconds(250), [&] { return !run_ || !L.q.empty(); });
            while (run_ && !L.q.empty()) {
                std::shared_ptr<const std::vector<cf32>> b = std::move(L.q.front());
                L.q.pop_front();
                L.queued -= b->size();
                lk.unlock();
                size_t clip = 0, seen = 0;
                if (measure)
                    for (size_t i = 0; i < b->size(); i += 4, ++seen) if (std::fabs((*b)[i].real()) > 0.93f || std::fabs((*b)[i].imag()) > 0.93f) ++clip;
                const double t = now_();
                if (L.acars) L.acars->feed(b->data(), b->size(), [&](const vibeacars::Block& x) { tr_.addAcars(x, t); ++msgs_; });
                if (L.vdl2) L.vdl2->feed(b->data(), b->size(), [&](const vibevdl2::Frame& x) { tr_.addVdl2(x, t); ++msgs_; });
                b.reset();
                lk.lock();
                if (!measure) continue;
                clipN_ += clip; clipSeen_ += seen;
                if (t - winStart_ >= 1.0) {
                    if (winStart_ > 0) { health_.clipFrac = clipSeen_ ? double(clipN_) / double(clipSeen_) : 0; health_.msgs = msgs_.load(); health_.valid = true; }
                    winStart_ = t; clipN_ = clipSeen_ = 0;
                }
            }
        }
    }
    Tracker& tr_;
    std::string kind_;
    double rate_ = 0;
    std::vector<std::unique_ptr<Lane>> lanes_;
    std::mutex mtx_;
    std::condition_variable cv_;
    uint64_t dropped_ = 0, clipN_ = 0, clipSeen_ = 0;
    double winStart_ = 0;
    Health health_;
    bool run_ = false;
    std::atomic<uint64_t> msgs_{0};
};

/** ★ THE ONE TABLE of this radio process: the datalink mode (ACARS / VDL2) and every listener's HFDL land here, so an
 *  aircraft heard on VHF and on HF is one row, and /addon/hfdl/aircraft + groundstations and the mode's report read the same rows. Bounded
 *  (2000 rows, 128 stations). Bodies start OFF: the shim sets the owner's choice before anything is decoded. */
inline Tracker& sharedTracker() { static Tracker t(false); return t; }

/** ★★ V12 2026-11-16: hand this process's datalink table to the shared table (vibe_aircraft_share.h) — called when the
 *  datalink mode starts or a listener's HFDL decoder attaches. Idempotent (the provider is replaced by name). */
inline void shareTrackerProvide() {
    vibeavshare::sharer().provide("avi", [](int64_t since, std::vector<vibeavshare::Update>& out, std::vector<vibeavshare::GsHeard>& gs) {
        // ★★★ b101 the restored HFDL rows (read the first time) go to the shared table too, whatever `since` says
        sharedTracker().loadStateIfNeeded(std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count());
        sharedTracker().shareSince(since, out, gs);
        // ★★★ b101 the HFDL state file: on this (the Sharer's) thread, at most every 5 min, only when HFDL changed something
        sharedTracker().saveStateIfDue(std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count());
    });
}

}  // namespace vibeavi
