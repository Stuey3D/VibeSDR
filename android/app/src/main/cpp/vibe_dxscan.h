#pragma once
// ★★★ THE IDLE DX SCANNER — the log, its rules and its schedule (V12, 2026-11-04). docs/v12/DX-SCANNER.md.
//
// Stuart's brief (BRIEF-dx-scanner.md): when a radio is idle, VibeServer slowly sweeps Broadcast FM (87.5–108 MHz) and DAB
// Band III and keeps what it hears in a DX LOG — apart from the bookmarks. Its job is to catch TRANSIENT stations (Sporadic-E,
// tropo, meteor scatter); strong locals are logged once, then stay out of the way.
//
// This header is PURE: no radio, no sockets, no threads, no clock of its own (every call is given `now`, UTC seconds). The
// shim drives it (dxTick, local_sdr_shim.cpp); vibeserver/test-dxscan.cpp drives every rule here with made-up detections.
//
//   Config      the owner's settings (RadioConfig::dxScan's JSON — one blob, as bgDecode)
//   planFm      the FM hops for this radio's capture: as wide as the rate allows, every raster channel in exactly one hop
//   Log         entries (FM keyed PI+frequency, DAB keyed EId+block[+TII]), their openings, presence, class, alerts
//
// ★★ THE RULES THAT MATTER (brief §6, §7 — each is a test):
//   • FM is logged only with the PI in ≥ 3 CRC-valid groups in ONE dwell, or the PS fully assembled — a single valid group
//     is never enough (fmConfirmed). Phantom PIs pass the CRC on weak signals; repetition is the defence.
//   • DAB is logged on the first CRC-valid FIB carrying an EId. With TII the key is EId + block + TII main/sub, so two SFN
//     sites are two entries; without it, EId + block.
//   • STABILITY IS JUDGED ON THE PI, NEVER THE PS. A scrolling PS is stored as variants for display only.
//   • A visit cut short (a listener arrived mid-hop) is never recorded — the caller simply does not commit it.
//   • Presence is counted per VISIT of the hop/block that covers an entry (not per whole sweep), in 4-hour buckets over 7
//     days, so a scanner interrupted all day still measures every station fairly.
//   • Local = present in ≥ 75 % (kLocalRatio, 12-09) of its visits across a 7-day window, every day of it (a 3-day duct is not a local). The
//     first 24 h of a new log are the BOOTSTRAP: everything provisional, no alerts; at its end the baseline is classified
//     on what the bootstrap saw (so the locals land once and never alert). A Local unheard for 7 days drops back to DX.
//   • A new FM detection on the IMAGE (mirror about the capture's DC) or a 3rd-order INTERMOD (2·f1 − f2) of known Locals
//     in the same capture is SUSPECT: kept, greyed, never alerted.
//   • An opening is a contiguous run of detections; a gap over 30 min (configurable) starts the next one.
//
// ★★ BOUNDED (the 256 MB floor): kMaxEntries entries, kMaxOpenings per entry, kMaxVariants PS variants, kMaxServices DAB
//    services, kMaxAlerts alerts. At the cap the oldest Suspect go first, then Provisional, then DX, then Local; a PROMOTED
//    entry is never pruned. Every page the API serves is paged (≤ 100 entries).
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "vibe_antswitch.h"   // ★ its small strict JSON reader (Json / parseJson) — pure, no sockets
#include "vibe_bands.h"       // ★ Ranges / allows — which hops this radio tunes and the owner permits (keepTunable)

namespace vibe {
namespace dx {

/** ★★★ 103-2 (Stuart 12-07: the TEF's DX log "reset back to 24 hours and only shows one station"). printf writes a NaN
 *  or an infinity as `nan` / `inf`, which is not JSON: the loader refused the whole file and the next flush wrote an empty
 *  log over it — twice on the Beast (112 KB at 15:30, 94 KB at 21:15). A figure that is not a number is written as `d`. */
inline double finOr(double x, double d) { return std::isfinite(x) ? x : d; }

using Json = vibe::antswitch::Json;

// ── limits ──────────────────────────────────────────────────────────────────────────────────────────────────────────
static constexpr int    kMaxEntries   = 1000;
static constexpr int    kMaxOpenings  = 32;      // per entry, newest kept
static constexpr int    kMaxVariants  = 8;       // PS variants per FM entry
static constexpr int    kMaxServices  = 32;      // DAB services per entry
static constexpr int    kMaxOpeningServices = 16;   // …and named per opening (§12 q3) — bounded tighter: there are 32 openings
static constexpr int    kMaxAlerts    = 100;
static constexpr int    kBuckets      = 42;      // 7 days of 4-hour presence buckets
static constexpr int64_t kBucketSec   = 4 * 3600;
static constexpr int64_t kWindowSec   = 7 * 86400;
static constexpr int64_t kBootstrapSec = 24 * 3600;
/* ★★ 12-09 (Stuart, the TEF's log: BBC R1 99.7 heard in 121 of 138 scans, H F M and Classic 100.4 in 124 — "most certainly
 *  locals", all listed as DX against a 90 % cut). A moderate local misses the odd scan because its RDS does not always
 *  decode inside one dwell, not because it faded; nothing that is really DX is there 3 scans in 4 all day. The week's
 *  every-day rule (judge) still keeps a duct out. */
static constexpr double kLocalRatio   = 0.75;
static constexpr int    kLocalMinVisitsBootstrap = 3;   // a baseline local must have been visited at least this often
/* ★★ (2026-11-16, the G35: 107.4 / 107.6 / 107.8 stereo at 19–22 dB on the listener's meter, never logged — nothing filed
 *  under 12.6 dB in 4 sweeps) a LOCKED 19 kHz PILOT IS THE PROOF, whatever the level: there used to be a 12 dB bar on it
 *  as well (kFmNoRdsPilotSnr), and the scanner's channel SNR (±80 kHz of power over the quietest tenth of the hop's bins)
 *  reads a weak stereo station well under the listener's figure. The skirt / image / intermod rules still mark a pilot
 *  that belongs to a stronger neighbour as Suspect. */
static constexpr float  kFmNoRdsMonoSnr  = 25.0f;   // …or, mono, this far (a hi-fi tuner's stop level, over any local's skirt)
static constexpr int64_t kListenCountSec = 600;   // ★ 12-08 a listener's hearing counts at most once per 10 min a station
static constexpr int    kFmMinGroups  = 3;      // ★ brief §6: PI in at least 3 CRC-valid groups within one dwell
static constexpr double kFmBandLoHz   = 87.5e6, kFmBandHiHz = 108.0e6;

/* ★★★ THE FM RANGES THE SCANNER SWEEPS (V12, 2026-11-16 — Stuart: "We need to cover the extended FM range, so we cover the
 *  Dutch pirates and the Japanese and the OIRT range too"). One row per range; adding one is a row here (and its switch
 *  in Config). Each has its OWN raster — the plan, the peak-pick and the log all take the hop's raster, never one global.
 *    oirt  65.81–73.97 MHz, 30 kHz: Eastern Europe's band (Sporadic-E DX in the UK). The raster is 65.81 + n·30 kHz —
 *          66.44, 69.80, 70.31 … are all on it. ★ Its STEREO is the polar-modulation system (a 31.25 kHz pilot-tone), which
 *          nothing here decodes: an OIRT station is found by its RDS (rare), a 19 kHz pilot (the CCIR-stereo minority), or —
 *          mono — its strength (kFmNoRdsMonoSnr). Never claimed stereo from polar.
 *    ext   76.00–87.45 MHz, 50 kHz: Japan (76–95) and Brazil's eFM (76–88) and the Dutch pirates who "hang around just
 *          under 87 MHz" (Stuart) — not always on a 100 kHz channel, so 50 kHz (86.65 is a channel). Joined to the main
 *          band, so 76–108 is one continuous sweep.
 *    fm    87.5–108 MHz, the owner's raster (100 or 50 kHz).
 *  ★ A range runs only where this radio tunes it and the owner permits it (the shim's dxFmPlan). Both extra ranges default
 *    ON: they are what Sporadic-E brings, and a radio that cannot reach them simply skips them. */
struct FmRange { const char* id; const char* name; double loHz, hiHz; int rasterKhz; };   // rasterKhz 0 = the owner's
static constexpr FmRange kFmRanges[] = {
    { "oirt", "OIRT 65.8\xe2\x80\x93" "74",                                 65.81e6, 74.0e6,  30 },
    { "ext",  "Extended FM 76\xe2\x80\x93" "87.5 (Japan / Dutch pirates)", 76.0e6,  87.45e6, 50 },
    { "fm",   "FM 87.5\xe2\x80\x93" "108",                                   87.5e6,  108.0e6, 0 },
};
static constexpr int kFmRangeCount = (int)(sizeof kFmRanges / sizeof kFmRanges[0]);
/** Which range a channel is in (-1 = none of them). */
inline int fmRangeOf(int khz) {
    for (int i = 0; i < kFmRangeCount; ++i)
        if (khz >= (int)std::lround(kFmRanges[i].loHz / 1e3) && khz <= (int)std::lround(kFmRanges[i].hiHz / 1e3)) return i;
    return -1;
}
inline bool fmInAnyRange(int khz) { return fmRangeOf(khz) >= 0; }

inline std::string esc(const std::string& s) {
    std::string o; o.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o;
}
inline std::string trimRight(std::string s) { while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) s.pop_back(); return s; }

// ── the owner's settings ────────────────────────────────────────────────────────────────────────────────────────────

/** RadioConfig::dxScan, one JSON blob: {"on":false,"bands":"both","waitMin":5,"raster":100,"viewAdmin":false,
 *  "proof":false,"gapMin":30}. Absent keys take these defaults. ★ Default OFF per radio (brief §10). */
struct Config {
    bool on = false;
    bool fm = true, dab = true;        // "bands": "fm" | "dab" | "both"
    int  waitMin = 5;                  // idle delay before scanning starts
    int  rasterKhz = 100;              // FM raster: 100 or 50
    bool viewAdmin = false;            // admin lock on viewing the log (default open)
    bool proof = false;                // ★ §12 q2 decided: proof clips opt-in, default OFF (not drawn yet — see the doc)
    int  gapMin = 30;                  // a new opening after this many minutes unheard
    bool oirt = true;                  // ★ the extra FM ranges (kFmRanges) — options under the FM band, default ON
    bool ext = true;
    bool any() const { return on && (fm || dab); }
    /** Is range `i` of kFmRanges swept? (the main band whenever FM is) */
    bool range(int i) const {
        if (!fm || i < 0 || i >= kFmRangeCount) return false;
        const std::string id = kFmRanges[i].id;
        return id == "oirt" ? oirt : id == "ext" ? ext : true;
    }
    int rasterFor(int i) const { return i >= 0 && i < kFmRangeCount && kFmRanges[i].rasterKhz > 0 ? kFmRanges[i].rasterKhz : rasterKhz; }
};
inline std::string bandsWord(const Config& c) { return c.fm && c.dab ? "both" : c.fm ? "fm" : c.dab ? "dab" : "none"; }
inline std::string toJson(const Config& c) {
    char b[240];
    std::snprintf(b, sizeof b, "{\"on\":%s,\"bands\":\"%s\",\"waitMin\":%d,\"raster\":%d,\"viewAdmin\":%s,\"proof\":%s,\"gapMin\":%d,"
                  "\"oirt\":%s,\"ext\":%s}",
                  c.on ? "true" : "false", bandsWord(c).c_str(), c.waitMin, c.rasterKhz, c.viewAdmin ? "true" : "false",
                  c.proof ? "true" : "false", c.gapMin, c.oirt ? "true" : "false", c.ext ? "true" : "false");
    return b;
}
/** @return false (and `err`) on a blob that is not a JSON object. Out-of-range numbers are clamped, never refused —
 *  a hand-edited config should still scan. "" = the defaults (off). */
inline bool parseConfig(const std::string& text, Config& out, std::string& err) {
    out = Config{};
    if (text.empty()) return true;
    Json j;
    if (!vibe::antswitch::parseJson(text, j) || j.kind != Json::Obj) { err = "the DX scanner settings are not a JSON object"; return false; }
    auto num = [&](const char* k, double d) { const Json* v = j.get(k); return v && v->kind == Json::Num ? v->n : d; };
    auto bo  = [&](const char* k, bool d) { const Json* v = j.get(k); return v && v->kind == Json::Bool ? v->b : d; };
    out.on = bo("on", false);
    const std::string bands = j.str("bands", "both");
    out.fm = bands == "fm" || bands == "both";
    out.dab = bands == "dab" || bands == "both";
    if (!out.fm && !out.dab) { out.fm = out.dab = true; }
    out.waitMin = std::max(1, std::min(240, (int)std::lround(num("waitMin", 5))));
    out.rasterKhz = (int)std::lround(num("raster", 100)) == 50 ? 50 : 100;
    out.viewAdmin = bo("viewAdmin", false);
    out.proof = bo("proof", false);
    out.gapMin = std::max(5, std::min(24 * 60, (int)std::lround(num("gapMin", 30))));
    out.oirt = bo("oirt", true);
    out.ext = bo("ext", true);
    return true;
}

// ── confirmation (brief §6) ─────────────────────────────────────────────────────────────────────────────────────────

/** ★★ FM: the PI in at least kFmMinGroups CRC-valid groups within one dwell, OR the PS fully assembled (which needs all
 *  four segments, so it cannot come from one group either). `groups` = CRC-valid groups whose block A carried this PI. */
inline bool fmConfirmed(int groups, bool psComplete) { return groups >= kFmMinGroups || (psComplete && groups >= 1); }
/** ★ DAB: the first CRC-valid FIB carrying an EId. */
inline bool dabConfirmed(uint32_t eid, int fibOk) { return eid != 0 && fibOk > 0; }

// ── the FM hops ─────────────────────────────────────────────────────────────────────────────────────────────────────

/** Half the capture a hop may use: the outer tenth of each side is the radio's own filter roll-off, and a channel needs
 *  ±100 kHz of it — so a channel's centre must sit inside ±(0.4·rate − 100 kHz) of the capture centre. */
inline double fmHalfUse(double rateHz) { return std::max(0.0, 0.4 * rateHz - 100e3); }

struct FmHopPlan {
    double centreHz = 0;           // the capture centre (tuned)
    double loHz = 0, hiHz = 0;     // the raster channels this hop owns, inclusive (each channel in exactly one hop)
    int    rasterKhz = 100;        // ★ this hop's raster (its range's — OIRT 30, extended 50, the main band the owner's)
    int    range = 2;              // index into kFmRanges
};
/** The hops that cover every raster channel of [loHz, hiHz] once each. A capture centre sits half a raster step off the
 *  raster, so no channel lands on the dongle's DC. Empty when the capture is too narrow to hold one channel. */
/** ★ `ifHz` > 0: the tuner's IF filter the hop will run behind (a local RTL on auto IF — the shim's dxFmPlan). A hop then
 *  owns no more than the filter passes whole: half = (ifHz - one 200 kHz channel) / 2. Stuart 2026-11-14: 1400 kHz is the
 *  FM balance found on the RTLs beside Heart and BBC Northampton — 600 kHz each side, ~18 hops for 87.5-108 instead of ~12. */
inline std::vector<FmHopPlan> planFm(double rateHz, int rasterKhz, double loHz = kFmBandLoHz, double hiHz = kFmBandHiHz, double ifHz = 0) {
    std::vector<FmHopPlan> out;
    double half = fmHalfUse(rateHz);
    if (ifHz > 0) half = std::min(half, std::max(0.0, (ifHz - 200e3) / 2.0));
    const double r = rasterKhz * 1000.0;
    if (half < r || hiHz < loHz) return out;
    // the raster: 87.5 + n·r (100 kHz: 87.5, 87.6 …; 50 kHz: 87.50, 87.55 …)
    const long nCh = (long)std::floor((hiHz - loHz) / r + 1e-6) + 1;
    long i = 0;
    while (i < nCh) {
        const double f0 = loHz + i * r;
        // the highest centre ≡ r/2 (mod r) whose window still reaches down to f0
        double c = f0 + half;
        c = std::floor((c - loHz - r / 2) / r) * r + loHz + r / 2;
        long last = i;
        while (last + 1 < nCh && loHz + (last + 1) * r <= c + half + 1e-3) ++last;
        FmHopPlan h; h.centreHz = c; h.loHz = f0; h.hiHz = loHz + last * r; h.rasterKhz = rasterKhz;
        h.range = fmRangeOf((int)std::lround(f0 / 1e3)); if (h.range < 0) h.range = kFmRangeCount - 1;
        out.push_back(h);
        i = last + 1;
    }
    return out;
}
/** ★ The hops a radio can make: every channel of the hop inside what it TUNES (`hw`, the driver's ranges; empty = all),
 *  and some of the hop inside what the owner PERMITS (`perm`; empty = no limit — the hits are filtered again at commit). */
inline std::vector<FmHopPlan> keepTunable(const std::vector<FmHopPlan>& plan, const vibebands::Ranges& hw, const vibebands::Ranges& perm) {
    std::vector<FmHopPlan> out;
    for (const auto& h : plan) {
        if (!hw.empty() && !(vibebands::allows(hw, h.loHz) && vibebands::allows(hw, h.hiHz))) continue;
        if (!perm.empty() && !(vibebands::allows(perm, h.loHz) || vibebands::allows(perm, h.hiHz) || vibebands::allows(perm, h.centreHz))) continue;
        out.push_back(h);
    }
    return out;
}
/** ★★ EVERY RANGE THE OWNER HAS ON, low to high, each on its own raster — one sweep from 65.8 to 108. The shim drops the
 *  hops this radio cannot tune or the owner does not permit. */
inline std::vector<FmHopPlan> planFmRanges(double rateHz, const Config& c, double ifHz = 0) {
    std::vector<FmHopPlan> out;
    for (int i = 0; i < kFmRangeCount; ++i) {
        if (!c.range(i)) continue;
        for (auto h : planFm(rateHz, c.rasterFor(i), kFmRanges[i].loHz, kFmRanges[i].hiHz, ifHz)) { h.range = i; out.push_back(h); }
    }
    return out;
}
/** Which hop of `plan` owns `khz` (the resume cursor is a FREQUENCY, so a changed rate or raster resumes sensibly). */
inline int fmHopFor(const std::vector<FmHopPlan>& plan, int khz) {
    for (size_t k = 0; k < plan.size(); ++k) if (khz <= (int)std::lround(plan[k].hiHz / 1e3)) return (int)k;
    return 0;
}

// ── detections ──────────────────────────────────────────────────────────────────────────────────────────────────────

struct FmHit {
    int      khz = 0;
    uint16_t pi = 0;
    std::string ps;            // as last assembled (display only)
    bool     psComplete = false;
    int      groups = 0;       // CRC-valid groups carrying `pi` in this dwell
    float    levelDb = -200;   // channel power, dB full scale (uncalibrated — not dBm)
    float    snrDb = 0;        // over the hop's noise floor
    bool     pilot = false;    // ★ the 19 kHz stereo pilot locked at the end of the dwell — a real FM station, RDS or not
    bool     quiet = false;    // ★ b103: the receiver's own quieting test said a carrier is there (a TEF: sustained level + low USN)
    /** ★★ 12-10 THE TEF's WEAK-SIGNAL PATH (tef_weak.h, Stuart 12-09): a channel clearly above its OWN floor, programme
     *  heard in the noise, seen again on a later sweep and — beside a strong station — CLEARED by the spillover check
     *  (symmetry + the strong ↔ candidate hop). Logged without RDS as UNIDENTIFIED; the skirt rule does not re-judge it
     *  (the hop already did, with the audio). */
    bool     cleared = false;
    /** ★★★ 12-11 …and the hop heard it as a DIFFERENT station from every station with RDS within 200 kHz: a "beside X"
     *  Suspect the log already holds for it is promoted (Stuart: "weak next to strong like radio lab is worth promoting"). */
    bool     ownProgramme = false;
};
struct DabHit {
    int      block = -1;       // index into vibedab::kBandIII
    std::string blockName;     // "12B"
    uint32_t eid = 0;
    int      ecc = -1;
    std::string label;         // ensemble label
    std::vector<std::pair<uint32_t, std::string>> services;   // SId, label
    float    snrDb = 0;        // MER
    float    fibRate = 0;
    int      fibOk = 0;
    int      tiiMain = -1, tiiSub = -1;
    double   hz = 0;
};

// ── the log ─────────────────────────────────────────────────────────────────────────────────────────────────────────

enum class Cls { Provisional, Local, Dx, Suspect };
inline const char* clsWord(Cls c) {
    switch (c) { case Cls::Provisional: return "provisional"; case Cls::Local: return "local"; case Cls::Suspect: return "suspect"; default: return "dx"; }
}
inline Cls clsFrom(const std::string& s) {
    return s == "provisional" ? Cls::Provisional : s == "local" ? Cls::Local : s == "suspect" ? Cls::Suspect : Cls::Dx;
}

struct Opening {
    int64_t start = 0, end = 0;
    int     detections = 0;
    float   peakLevelDb = -200, peakSnrDb = 0;
    std::vector<std::string> services;   // ★ §12 q3 decided: a DAB opening records the services that decoded
    std::string proof;                   // optional clip/slide ref (proof clips are opt-in; nothing writes it yet)
};

struct Entry {
    int      id = 0;
    bool     dab = false;
    std::string key;
    Cls      cls = Cls::Dx;
    std::string suspectWhy;
    // FM
    int      khz = 0;
    uint16_t pi = 0;
    int      dcKhz = 0, halfKhz = 0;     // ★ the capture it was last heard in (its DC and half-width) — the image check
    std::string psLast;
    std::vector<std::string> psVariants;
    int64_t  listenCounted = 0;           // ★ 12-08 when a LISTENER's hearing last counted (runtime only — noteListenerFm)
    bool     stereo = false;              // ★ a pilot was locked when it was heard (shown for a station with no RDS)
    bool     unid = false;                // ★★ 12-10 found by the TEF's weak-signal path: no RDS, UNIDENTIFIED — named by ear
    // DAB
    int      block = -1;
    std::string blockName;
    uint32_t eid = 0;
    int      ecc = -1;
    std::string ensLabel;
    std::vector<std::pair<uint32_t, std::string>> services;
    int      tiiMain = -1, tiiSub = -1;    // ★ the transmitter heard on the LATEST visit that read one
    /* ★★ THE TRANSMITTERS HEARD, INSIDE THE ONE ENTRY (Stuart, 2026-11-05). The TII used to be part of the KEY, so a
     *  visit that read 23/2 and one that read none filed the same multiplex twice — the BBC "found 29 times" beside
     *  everything else's 61 was 35 + 37 split across two rows, Coventry four rows (three transmitters and "none").
     *  One multiplex is one entry; which masts were heard, and how often, is a list in it. */
    struct Tx { int main = -1, sub = -1, times = 0; int64_t last = 0; };
    std::vector<Tx> txs;
    // both
    int64_t  firstHeard = 0, lastHeard = 0;
    int      timesHeard = 0;
    float    peakLevelDb = -200, peakSnrDb = 0;
    float    lastLevelDb = -200;          // ★★ 12-08 the level when LAST heard (a TEF's band snapshot is built from it)
    float    presence = 0;               // presence_ratio_7d, refreshed on every visit
    std::string promoted;                // promoted_bookmark_id ("" = not promoted)
    /** ★★ V12 2026-11-16 THIS LOCAL HAS BEEN HANDED TO THE DISCOVERED BOOKMARKS (Stuart: "once the DX Log has established
     *  the locals then we can add them to the RDS discovered bookmarks, same with the DAB multiplexes too"). Set once the
     *  shim has written it (localsForBookmarks / markLocalBookmarked); cleared when the entry stops being Local, so a
     *  station that is established AGAIN later is offered again. ★ ONE-SHOT while it stays Local: after this the shim only
     *  ever refreshes a row that is still there, so a bookmark the owner deleted does not come back every sweep. */
    bool     bmLocal = false;
    std::vector<Opening> openings;
    uint32_t lastSweep = 0;              // the band's sweep number when last heard ("Live now")
    /* ★★ VISITS THAT LOOKED AND MISSED IT since it was last heard (Stuart, 2026-11-05: "heard 117 times in 5 openings" on a
     *  local that never went away — that's the confusing line). An opening ends only when the scanner actually swept its
     *  block or hop and did not hear it; time the scanner was NOT sweeping (a listener on the radio, a restart, an
     *  update) is not a gap in reception and must not split a run. */
    uint32_t missedVisits = 0;
    // presence buckets (4 h each): visits of the hop/block that covers it, and how many of those heard it
    int32_t  bStamp[kBuckets] = {};
    uint16_t bVisits[kBuckets] = {}, bHits[kBuckets] = {};
};

inline std::string fmKey(uint16_t pi, int khz) { char b[32]; std::snprintf(b, sizeof b, "FM:%04X:%d", pi, khz); return b; }
/** ★★ 12-09 RDS AREA-COVERAGE VARIANTS ARE ONE STATION (Stuart's TEF log: 96.6 Heart as C363 ×130 AND C663 ×7 at 50 dB SNR;
 *  Classic C2A1 / C7A1 / C9A1, Smooth C3A2 / C7A2). The PI's second nibble is the coverage area — 2 national, 3 supra-
 *  regional, 4–F regional R1..R12 — and a network switches it during a regional opt-out. Two PIs that differ ONLY there, one
 *  of them regional, are the same service on that channel (a car radio's "regional off"); anything else stays apart. */
inline bool piSameFamily(uint16_t a, uint16_t b) {
    if (!a || !b || a == b || (a & 0xF0FF) != (b & 0xF0FF)) return false;
    return ((a >> 8) & 0xF) >= 4 || ((b >> 8) & 0xF) >= 4;
}
/** ★ ONE MULTIPLEX = ONE KEY: the EId on its block. The transmitter (TII) is NOT part of it — see Entry::txs. */
inline std::string dabKey(uint32_t eid, const std::string& block, int /*tiiMain*/ = -1, int /*tiiSub*/ = -1) {
    char b[64];
    std::snprintf(b, sizeof b, "DAB:%04X:%s", (unsigned)eid, block.c_str());
    return b;
}
static constexpr int kMaxTx = 16;   // transmitters remembered per multiplex (the strongest few are what anyone reads)
/** Count one visit's transmitter into the entry. */
inline void noteTx(Entry& e, int main, int sub, int64_t now) {
    if (main < 0) return;
    e.tiiMain = main; e.tiiSub = sub;
    for (auto& t : e.txs) if (t.main == main && t.sub == sub) { ++t.times; t.last = now; return; }
    if ((int)e.txs.size() >= kMaxTx) {   // ★ full: the least-heard goes
        auto lo = std::min_element(e.txs.begin(), e.txs.end(), [](const Entry::Tx& a, const Entry::Tx& b) { return a.times < b.times; });
        *lo = Entry::Tx{};
        lo->main = main; lo->sub = sub; lo->times = 1; lo->last = now;
        return;
    }
    Entry::Tx t; t.main = main; t.sub = sub; t.times = 1; t.last = now;
    e.txs.push_back(t);
}

/** ★★ 12-11 THE DX LOG's SEARCH (Stuart: "need a way to search frequency as there are so many pages of junk") — GET
 *  dxlog.json?q=. The same rule as the clients' dxMatches (src/utils/dxLog.ts; scripts/test_dxlog_search.ts holds both to
 *  one table):
 *    · a FREQUENCY, as typed: "97.1", "97.10", "97.100" (MHz — the decimals typed must agree) or "971" / "97" / "1042"
 *      (the MHz digits without the point: a prefix of "97100", "104200", "65810");
 *    · or TEXT, anywhere in the name it shows (PS, every PS seen, "Unidentified" / "No RDS"), the PI, a DAB ensemble,
 *      service, block or EId — case ignored. */
inline std::string dxLower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
inline bool dxMatch(const Entry& e, const std::string& query) {
    std::string q = dxLower(query);
    while (!q.empty() && std::isspace((unsigned char)q.back())) q.pop_back();
    while (!q.empty() && std::isspace((unsigned char)q.front())) q.erase(q.begin());
    if (q.size() > 3 && q.compare(q.size() - 3, 3, "mhz") == 0) { q.erase(q.size() - 3); while (!q.empty() && q.back() == ' ') q.pop_back(); }
    if (q.empty()) return true;
    // the frequency
    const size_t dot = q.find('.');
    bool numeric = !q.empty() && q.find_first_not_of("0123456789.") == std::string::npos && q.find('.', dot + 1) == std::string::npos && q != ".";
    if (numeric && !e.dab && e.khz > 0) {
        char fr[8]; std::snprintf(fr, sizeof fr, "%03d", e.khz % 1000);
        const std::string ip = std::to_string(e.khz / 1000), frac = fr;
        if (dot == std::string::npos) { if ((ip + frac).compare(0, q.size(), q) == 0 && q.size() <= ip.size() + frac.size()) return true; }
        else {
            std::string fp = q.substr(dot + 1);
            while (fp.size() > 3 && fp.back() == '0') fp.pop_back();
            if (q.substr(0, dot) == ip && fp.size() <= 3 && frac.compare(0, fp.size(), fp) == 0) return true;
        }
    }
    // the text
    auto has = [&](const std::string& s) { return !s.empty() && dxLower(s).find(q) != std::string::npos; };
    char hx[8];
    if (!e.dab) {
        if (has(e.psLast)) return true;
        for (const auto& v : e.psVariants) if (has(v)) return true;
        if (e.pi) { std::snprintf(hx, sizeof hx, "%04x", e.pi); if (has(hx) || has(std::string("pi ") + hx)) return true; }
        else if (e.psLast.empty() && has(e.unid ? "unidentified" : "no rds")) return true;
    } else {
        if (has(e.ensLabel) || has(e.blockName)) return true;
        for (const auto& s : e.services) if (has(s.second)) return true;
        std::snprintf(hx, sizeof hx, "%04x", (unsigned)e.eid);
        if (e.eid && (has(hx) || has(std::string("eid ") + hx))) return true;
    }
    return false;
}

struct Alert { uint32_t seq = 0; int64_t utc = 0; int entryId = 0; std::string kind, text; };

/** What the log hands back from a committed visit, for the admin line and the server's own log. */
struct VisitResult { int newEntries = 0, newOpenings = 0, alerts = 0, suspects = 0; };

class Log {
public:
    explicit Log(int64_t now = 0) { created_ = now; }

    int64_t created() const { return created_; }
    bool bootstrapping(int64_t now) const { return now - created_ < kBootstrapSec; }
    void setGapMin(int m) { gapSec_ = std::max(5, m) * 60; }
    int  gapMin() const { return (int)(gapSec_ / 60); }
    size_t size() const { return entries_.size(); }
    uint32_t sweeps(bool dab) const { return dab ? sweepsDab_ : sweepsFm_; }
    uint32_t alertSeq() const { return alertSeq_; }
    bool dirty() const { return dirty_; }
    void clean() { dirty_ = false; }
    /** ★★ b103 A RECEIVER WITH NO IQ HAS NO IMAGES (Stuart 12-07, the TEF's DX Log: 96.3 hidden as "image of 96.6 MHz (50 dB
     *  weaker, no RDS)"). The mirror-about-the-DC rules are the RTL's own IQ image; a TEF6686 tunes each channel itself, so
     *  they only ever hide real stations. Called by the TEF scanner before each visit: the rules stop, and any entry filed
     *  as an image is restored (Provisional in the bootstrap, else DX). Spill and intermod still apply — a TEF has those. */
    void setNoImages(int64_t now) {
        iqImages_ = false;
        for (auto& kv : entries_) {
            Entry& e = kv.second;
            if (e.dab || e.cls != Cls::Suspect || e.suspectWhy.rfind("image of ", 0) != 0) continue;
            e.cls = bootstrapping(now) ? Cls::Provisional : Cls::Dx; e.suspectWhy.clear(); dirty_ = true;
        }
    }
    const std::map<int, Entry>& entries() const { return entries_; }
    const std::vector<Alert>& alerts() const { return alerts_; }
    const Entry* find(int id) const { auto it = entries_.find(id); return it == entries_.end() ? nullptr : &it->second; }
    const Entry* findKey(const std::string& k) const { auto it = byKey_.find(k); return it == byKey_.end() ? nullptr : find(it->second); }

    // ── the resume cursor (brief §3) — persisted with the log ──
    int  fmCursorKhz = 87500;   // the lowest channel of the next FM hop to visit
    int  dabCursor = 0;         // the next Band III block to visit
    bool nextDab = false;       // which band the scheduler does next

    /** A whole sweep of a band has been completed (the cursor wrapped). */
    void completeSweep(bool dab) { (dab ? sweepsDab_ : sweepsFm_)++; dirty_ = true; }

    /** ★★ COMMIT ONE COMPLETED FM VISIT: the hop covering [loKhz, hiKhz] with its capture DC at `dcKhz` heard `hits`
     *  (already through fmConfirmed or not — unconfirmed hits are dropped here too). Every entry inside the hop counts one
     *  visit, and one hit if heard. A visit cut short is never committed. */
    /** `near`: the hits of the hops either side, this sweep (the shim's dxFmHop) — a strong local just over a hop boundary
     *  spills into this one (104.2 BBC Northampton → "104.3 CF11", the Sony 2026-11-14), so the spill rule sees them too. */
    VisitResult commitFm(int loKhz, int hiKhz, int dcKhz, int rasterKhz, const std::vector<FmHit>& hits, int64_t now,
                         const std::vector<FmHit>* near = nullptr) {
        VisitResult vr;
        classifyBootstrapEnd(now);
        std::vector<int> heard;
        for (const auto& h : hits) {
            /* ★★★ STATIONS WITHOUT RDS ARE STATIONS (Stuart, 2026-11-14: "we still need to include non RDS stations like a
             *  digital HiFi tuner doing a scan too"). A hit whose RDS did not confirm is logged by its FREQUENCY (PI 0000)
             *  when its 19 kHz pilot locked (a real stereo station — at any level, see kFmNoRdsMonoSnr), or — mono — at ≥ kFmNoRdsMonoSnr
             *  (a hi-fi tuner's stop level; well above a strong local's skirt). The image / intermod checks below apply as
             *  to any station. A frequency that already has an RDS station logged is not filed again without RDS. */
            const bool rds = fmConfirmed(h.groups, h.psComplete) && h.pi != 0;
            const bool noRds = !rds && (h.pilot || h.quiet || h.cleared || h.snrDb >= kFmNoRdsMonoSnr);
            if (!rds && !noRds) continue;
            if (noRds && hasRdsAt(h.khz)) continue;
            const uint16_t pi = rds ? h.pi : 0;
            const std::string k = fmFamilyKey(pi, h.khz);   // ★ 12-09 a coverage variant files under its sibling
            int id;
            auto it = byKey_.find(k);
            const bool isNew = it == byKey_.end();
            if (isNew) {
                if (!makeRoom()) continue;
                Entry e; e.id = nextId_++; e.dab = false; e.key = k; e.khz = h.khz; e.pi = pi; e.firstHeard = now;
                e.cls = bootstrapping(now) ? Cls::Provisional : Cls::Dx;
                e.dcKhz = dcKhz; e.halfKhz = std::max(dcKhz - loKhz, hiKhz - dcKhz);
                std::string mirror = !iqImages_ ? std::string()
                    : rds ? mirrorOf(h, hits, dcKhz, rasterKhz) : mirrorByLevel(h, hits, dcKhz, rasterKhz);
                if (mirror.empty() && !(h.cleared && !rds)) mirror = spillOf(h, hits, near);   // ★★ 12-10 cleared by the audio
                const std::string why = !mirror.empty() ? mirror : suspectWhy(h.khz, pi, dcKhz, e.halfKhz, rasterKhz);
                // ★ A mirror heard IN THIS VERY VISIT (the same PI, far weaker, on the other side of the DC) is an image
                //   whatever the class — the bootstrap included, so a new server's first day does not log its locals twice.
                if (!mirror.empty() || (!why.empty() && e.cls != Cls::Provisional)) { e.cls = Cls::Suspect; e.suspectWhy = why; ++vr.suspects; }
                else if (!why.empty()) e.suspectWhy = why;   // ★ remembered: the bootstrap's end decides with it
                // ★ the same frequency's no-RDS entry becomes this RDS one: first heard and the count carried, never two rows
                if (rds) foldNoRdsInto(e, h.khz);
                entries_[e.id] = e; byKey_[k] = e.id; id = e.id;
                ++vr.newEntries;
            } else id = it->second;
            Entry& e = entries_[id];
            if (h.pilot) e.stereo = true;
            if (!rds && h.cleared) {
                e.unid = true;
                /* ★★★ 12-11 (Stuart: "weak next to strong like radio lab is worth promoting") — a "beside X" Suspect that the
                 *  weak path has now HEARD as its own programme (lines in the spectrum, tef_weak.h) AND the hop called a different
                 *  station from every RDS station within 200 kHz (ownProgramme) is that station, not X's skirt: DX (or the baseline).
                 *  Radio LaB 97.1 was filed "beside 97.2" on its first sighting, before the weak path existed, and stayed
                 *  hidden. Only the skirt rule's verdict is lifted — never a spill of the same PI, an image or an intermod. */
                if (!isNew && h.ownProgramme && e.cls == Cls::Suspect && e.suspectWhy.rfind("beside ", 0) == 0 && e.promoted.empty()) {
                    e.cls = bootstrapping(now) ? Cls::Provisional : Cls::Dx; e.suspectWhy.clear(); dirty_ = true;
                }
            }
            e.dcKhz = dcKhz; e.halfKhz = std::max(dcKhz - loKhz, hiKhz - dcKhz); rasterKhz_ = rasterKhz;
            const std::string ps = trimRight(h.ps);
            /* ★ ONLY A WHOLE PS IS A NAME (2026-11-04: an interrupted dwell logged "FR INT" for "FR INTER"). A half-built PS is
             *  not kept — the entry stays "PI F201" until a later visit assembles all eight characters. */
            if (!ps.empty() && h.psComplete) {
                e.psLast = ps;
                if (std::find(e.psVariants.begin(), e.psVariants.end(), ps) == e.psVariants.end()) {
                    e.psVariants.push_back(ps);
                    if ((int)e.psVariants.size() > kMaxVariants) e.psVariants.erase(e.psVariants.begin());
                }
            }
            heardOne(e, isNew, h.levelDb, h.snrDb, now, {}, vr, sweepsFm_);
            heard.push_back(id);
        }
        // every entry this hop covers was visited
        for (auto& kv : entries_) {
            Entry& e = kv.second;
            if (e.dab || e.khz < loKhz || e.khz > hiKhz) continue;
            visit(e, std::find(heard.begin(), heard.end(), e.id) != heard.end(), now);
        }
        dirty_ = true;
        return vr;
    }

    /** ★★ COMMIT ONE COMPLETED DAB BLOCK VISIT: `hit` is null when nothing decoded there. */
    VisitResult commitDab(int block, const DabHit* hit, int64_t now) {
        VisitResult vr;
        classifyBootstrapEnd(now);
        int heardId = -1;
        if (hit && dabConfirmed(hit->eid, hit->fibOk)) {
            const std::string k = dabKey(hit->eid, hit->blockName, hit->tiiMain, hit->tiiSub);
            auto it = byKey_.find(k);
            const bool isNew = it == byKey_.end();
            int id = -1;
            if (isNew && makeRoom()) {
                Entry e; e.id = nextId_++; e.dab = true; e.key = k; e.block = block; e.blockName = hit->blockName;
                e.eid = hit->eid; e.firstHeard = now;
                e.khz = (int)std::lround(hit->hz / 1e3);   // ★ the block's centre — a client tunes it without a table of its own
                e.cls = bootstrapping(now) ? Cls::Provisional : Cls::Dx;
                entries_[e.id] = e; byKey_[k] = e.id; id = e.id; ++vr.newEntries;
            } else if (!isNew) id = it->second;
            if (id >= 0) {
                Entry& e = entries_[id];
                if (hit->ecc >= 0) e.ecc = hit->ecc;
                noteTx(e, hit->tiiMain, hit->tiiSub, now);
                if (!trimRight(hit->label).empty()) e.ensLabel = trimRight(hit->label);
                std::vector<std::string> names;
                for (const auto& s : hit->services) {
                    const std::string l = trimRight(s.second);
                    if (l.empty()) continue;
                    names.push_back(l);
                    bool have = false;
                    for (auto& es : e.services) if (es.first == s.first) { es.second = l; have = true; break; }
                    if (!have && (int)e.services.size() < kMaxServices) e.services.push_back({ s.first, l });
                }
                if ((int)names.size() > kMaxServices) names.resize(kMaxServices);
                heardOne(e, isNew, -200.0f, hit->snrDb, now, names, vr, sweepsDab_);
                heardId = id;
            }
        }
        const std::string bn = hit ? hit->blockName : std::string();
        for (auto& kv : entries_) {
            Entry& e = kv.second;
            if (!e.dab || e.block != block) continue;
            visit(e, e.id == heardId, now);
        }
        dirty_ = true;
        return vr;
    }

    /** ★★ A LOCAL FOR THE DISCOVERED BOOKMARKS — only what a bookmark needs, copied out so the shim can write the bookmarks
     *  without holding the log's lock. */
    struct LocalBm {
        int id = 0;
        bool dab = false;
        bool fresh = false;              // true = not yet handed over (add it); false = handed over before (refresh only)
        int khz = 0;                     // FM: the channel; DAB: the block's centre
        uint16_t pi = 0;                 // FM: 0 = a station with no RDS
        std::string ps;                  // FM: the last WHOLE PS ("" = none assembled)
        int block = -1;                  // DAB
        uint32_t eid = 0;
        int ecc = -1;
        std::vector<std::pair<uint32_t, std::string>> services;
        int64_t lastHeard = 0;
    };
    /** ★★ EVERY LOCAL, AND NOTHING ELSE (Stuart 2026-11-16: only the LOCALS go into the discovered bookmarks — a DX catch,
     *  Sporadic-E, tropo, meteor scatter, a provisional or a suspect, stays in the DX Log). The log's own rule decides:
     *  class Local, nothing more is asked here. A DAB local needs a named service (a multiplex that named none has nothing
     *  to bookmark); an FM local needs a channel in the band. Bounded by kMaxEntries. */
    std::vector<LocalBm> localsForBookmarks() const {
        std::vector<LocalBm> v;
        for (const auto& kv : entries_) {
            const Entry& e = kv.second;
            if (e.cls != Cls::Local) continue;
            if (e.dab && (e.block < 0 || e.services.empty() || !e.eid)) continue;
            if (!e.dab && !fmInAnyRange(e.khz)) continue;   // ★ every FM range (OIRT and extended FM included)
            LocalBm b;
            b.id = e.id; b.dab = e.dab; b.fresh = !e.bmLocal; b.khz = e.khz; b.pi = e.pi; b.ps = e.psLast;
            b.block = e.block; b.eid = e.eid; b.ecc = e.ecc; b.services = e.services; b.lastHeard = e.lastHeard;
            v.push_back(std::move(b));
        }
        return v;
    }
    /** The shim wrote this local into the bookmarks: not offered as new again while it stays Local. */
    bool markLocalBookmarked(int id) {
        auto it = entries_.find(id);
        if (it == entries_.end() || it->second.cls != Cls::Local || it->second.bmLocal) return false;
        it->second.bmLocal = true; dirty_ = true; return true;
    }

    /** ★★ A LISTENER'S RDS NAMES A STATION (Stuart, 2026-11-20, the Sony: 104.5 sat in the log as "PI 0000, DX, 59 min ago"
     *  while he was listening to it with "PI C717 BBC 3CR" on screen — and 97.2 Smooth the same). The sweeps only look while
     *  nobody listens and give a weak station a few seconds; a listener sits on it for minutes. `pi` is one the bookmark
     *  learner has held (kProvisionalDwellSecs), `ps` the name it voted and settled ("" = none yet) — never raw RDS.
     *  ★ Identity only: a listener is not a sweep, so visits, presence and the class stay the sweeps' — except that a
     *  frequency's no-RDS entry becomes this PI's (as foldNoRdsInto does for a sweep) and is judged again with its PI, and
     *  a station the log has never seen is filed (and alerted, if DX) like a sweep's new one. Returns 2 when it learned something
     *  (a name, a PI, a new station), 1 when only "heard now" moved, 0 for nothing. */
    int noteListenerFm(int khz, uint16_t pi, const std::string& psIn, int64_t now) {
        if (pi == 0 || fmRangeOf(khz) < 0) return 0;   // ★ 12-09 every FM range the scan covers (OIRT, extended, the main band)
        const std::string ps = trimRight(psIn);
        bool changed = false, news = false;
        auto name = [&](Entry& e) {
            if (!ps.empty() && e.psLast != ps) { e.psLast = ps; changed = news = true; }
            if (!ps.empty() && std::find(e.psVariants.begin(), e.psVariants.end(), ps) == e.psVariants.end()) {
                e.psVariants.push_back(ps);
                if ((int)e.psVariants.size() > kMaxVariants) e.psVariants.erase(e.psVariants.begin());
                changed = news = true;
            }
            if (now - e.lastHeard >= 60) { e.lastHeard = now; changed = true; }   // ★ heard now (a minute's grain: no churn)
        };
        /* ★★ 12-08 (Stuart: "a user listening to a station that hasn't been saved to the DX Log as a local — that is a DX spot
         *  and should be logged regardless of whether a scan picked it up or a user listening got it"): a listener's catch
         *  COUNTS like a scan's — timesHeard, the opening, the alert — once per kListenCountSec, so an evening on one
         *  station is a handful of hearings, not one a minute. (Before, a known entry only had its lastHeard touched.) */
        auto counted = [&](Entry& e) {
            if (now - e.listenCounted < kListenCountSec) return;
            e.listenCounted = now;
            VisitResult vr;
            heardOne(e, false, -200.0f, 0.0f, now, {}, vr, sweepsFm_);
            changed = true;
        };
        const std::string k = fmFamilyKey(pi, khz);   // ★ 12-09 a coverage variant is the same station
        if (auto it = byKey_.find(k); it != byKey_.end()) {
            name(entries_[it->second]);
            counted(entries_[it->second]);
        } else if (auto z = byKey_.find(fmKey(0, khz)); z != byKey_.end()) {
            // ★ the unnamed entry IS this station: same id, row, history — now with its PI, and judged again with it
            Entry e = entries_[z->second];
            byKey_.erase(z);
            e.pi = pi; e.key = k;
            name(e);
            if (e.cls != Cls::Local) {
                const std::string why = suspectWhy(khz, pi, e.dcKhz ? e.dcKhz : khz, e.halfKhz ? e.halfKhz : 1200, rasterKhz_);
                if (!why.empty()) { e.cls = Cls::Suspect; e.suspectWhy = why; }
                else if (e.cls == Cls::Suspect) { e.cls = bootstrapping(now) ? Cls::Provisional : Cls::Dx; e.suspectWhy.clear(); }
            }
            entries_[e.id] = e; byKey_[k] = e.id;
            counted(entries_[e.id]);
            changed = news = true;
        } else {
            if (!makeRoom()) return 0;
            Entry e; e.id = nextId_++; e.dab = false; e.key = k; e.khz = khz; e.pi = pi; e.firstHeard = now;
            e.cls = bootstrapping(now) ? Cls::Provisional : Cls::Dx;
            e.dcKhz = khz; e.halfKhz = 1200;   // ★ no capture of its own: the neighbours either side are what a spill rule needs
            const std::string why = suspectWhy(khz, pi, e.dcKhz, e.halfKhz, rasterKhz_);
            if (!why.empty()) { e.cls = Cls::Suspect; e.suspectWhy = why; }
            name(e);
            entries_[e.id] = e; byKey_[k] = e.id;
            VisitResult vr;
            heardOne(entries_[e.id], true, -200.0f, 0.0f, now, {}, vr, sweepsFm_);
            entries_[e.id].listenCounted = now;
            changed = news = true;
        }
        if (changed) dirty_ = true;
        return news ? 2 : changed ? 1 : 0;
    }

    /** Promote: the caller wrote the bookmark; this remembers it (and makes the entry unprunable). */
    bool setPromoted(int id, const std::string& bm) {
        auto it = entries_.find(id); if (it == entries_.end()) return false;
        it->second.promoted = bm; dirty_ = true; return true;
    }
    /** Clear the log. ★ Promoted entries are kept (never auto-deleted — and "clear" is the closest thing to it). The
     *  bootstrap does NOT restart: the baseline is a property of the aerial, not of the list. */
    int clear(bool keepPromoted = true) {
        int n = 0;
        for (auto it = entries_.begin(); it != entries_.end();) {
            if (keepPromoted && !it->second.promoted.empty()) { ++it; continue; }
            byKey_.erase(it->second.key); it = entries_.erase(it); ++n;
        }
        alerts_.clear();
        dirty_ = true;
        return n;
    }

    /** Live now: heard in the current or the last completed sweep of its band. */
    bool liveNow(const Entry& e) const {
        const uint32_t cur = e.dab ? sweepsDab_ : sweepsFm_;
        return e.timesHeard > 0 && e.lastSweep + 1 >= cur;
    }

    /** Re-judge every entry's class (called on every commit; also from the tick once a minute so a quiet band still ages). */
    void evaluate(int64_t now) {
        classifyBootstrapEnd(now);
        for (auto& kv : entries_) judge(kv.second, now);
    }

    // ── JSON ──

    /** One entry for the API. */
    std::string entryJson(const Entry& e, bool withOpenings) const {
        std::string j = "{\"id\":" + std::to_string(e.id) + ",\"band\":\"" + (e.dab ? "DAB" : "FM") + "\",\"key\":\"" + esc(e.key)
                      + "\",\"class\":\"" + clsWord(e.cls) + "\"";
        if (!e.suspectWhy.empty() && e.cls == Cls::Suspect) j += ",\"suspectWhy\":\"" + esc(e.suspectWhy) + "\"";
        char b[160];
        if (!e.dab) {
            std::snprintf(b, sizeof b, ",\"freqKhz\":%d,\"pi\":\"%04X\",\"rds\":%s,\"stereo\":%s", e.khz, e.pi, e.pi ? "true" : "false", e.stereo ? "true" : "false"); j += b;
            if (e.unid && !e.pi) j += ",\"unid\":true";   // ★★ 12-10 the TEF's weak-signal path: unidentified, name it by ear
            // ★ which FM range (kFmRanges) — the views show OIRT's 30 kHz channels to two decimals (69.80)
            if (const int ri = fmRangeOf(e.khz); ri >= 0) j += std::string(",\"range\":\"") + kFmRanges[ri].id + "\"";
            j += ",\"ps\":\"" + esc(e.psLast) + "\",\"psVariants\":[";
            for (size_t i = 0; i < e.psVariants.size(); ++i) j += (i ? ",\"" : "\"") + esc(e.psVariants[i]) + "\"";
            j += "]";
        } else {
            std::snprintf(b, sizeof b, ",\"block\":\"%s\",\"freqKhz\":%d,\"eid\":\"%04X\",\"ecc\":%d", esc(e.blockName).c_str(), e.khz, (unsigned)e.eid, e.ecc); j += b;
            j += ",\"ensemble\":\"" + esc(e.ensLabel) + "\",\"services\":[";
            for (size_t i = 0; i < e.services.size(); ++i)
                j += std::string(i ? "," : "") + "{\"sid\":" + std::to_string(e.services[i].first) + ",\"label\":\"" + esc(e.services[i].second) + "\"}";
            j += "]";
            if (e.tiiMain >= 0) { std::snprintf(b, sizeof b, ",\"tii\":{\"main\":%d,\"sub\":%d}", e.tiiMain, e.tiiSub); j += b; }
            if (!e.txs.empty()) {   // ★ every transmitter heard on this multiplex, most-heard first
                std::vector<Entry::Tx> t = e.txs;
                std::sort(t.begin(), t.end(), [](const Entry::Tx& a, const Entry::Tx& b) { return a.times > b.times; });
                j += ",\"transmitters\":[";
                for (size_t i = 0; i < t.size(); ++i) {
                    std::snprintf(b, sizeof b, "%s{\"main\":%d,\"sub\":%d,\"timesHeard\":%d,\"lastHeard\":%lld}", i ? "," : "",
                                  t[i].main, t[i].sub, t[i].times, (long long)t[i].last);
                    j += b;
                }
                j += "]";
            }
        }
        std::snprintf(b, sizeof b, ",\"firstHeard\":%lld,\"lastHeard\":%lld,\"timesHeard\":%d,\"presence\":%.3f,\"openings\":%zu,\"live\":%s",
                      (long long)e.firstHeard, (long long)e.lastHeard, e.timesHeard, finOr(e.presence, 0), e.openings.size(), liveNow(e) ? "true" : "false");
        j += b;
        if (std::isfinite(e.peakLevelDb) && e.peakLevelDb > -199) { std::snprintf(b, sizeof b, ",\"peakLevelDb\":%.1f", e.peakLevelDb); j += b; }
        if (std::isfinite(e.lastLevelDb) && e.lastLevelDb > -199) { std::snprintf(b, sizeof b, ",\"lastLevelDb\":%.1f", e.lastLevelDb); j += b; }
        std::snprintf(b, sizeof b, ",\"peakSnrDb\":%.1f", finOr(e.peakSnrDb, 0)); j += b;
        if (!e.promoted.empty()) j += ",\"promoted\":\"" + esc(e.promoted) + "\"";
        if (e.bmLocal && e.cls == Cls::Local) j += ",\"inBookmarks\":true";   // ★ a local handed to the discovered bookmarks
        if (withOpenings) {
            j += ",\"openingList\":[";
            for (size_t i = e.openings.size(); i-- > 0;) {   // newest first
                const Opening& o = e.openings[i];
                std::snprintf(b, sizeof b, "%s{\"start\":%lld,\"end\":%lld,\"detections\":%d,\"peakSnrDb\":%.1f",
                              i + 1 == e.openings.size() ? "" : ",", (long long)o.start, (long long)o.end, o.detections, finOr(o.peakSnrDb, 0));
                j += b;
                if (std::isfinite(o.peakLevelDb) && o.peakLevelDb > -199) { std::snprintf(b, sizeof b, ",\"peakLevelDb\":%.1f", o.peakLevelDb); j += b; }
                if (!o.services.empty()) {
                    j += ",\"services\":[";
                    for (size_t s = 0; s < o.services.size(); ++s) j += (s ? ",\"" : "\"") + esc(o.services[s]) + "\"";
                    j += "]";
                }
                if (!o.proof.empty()) j += ",\"proof\":\"" + esc(o.proof) + "\"";
                j += "}";
            }
            j += "]";
        }
        return j + "}";
    }

    struct Query {
        bool showLocal = false, showSuspect = false;   // ★ default: DX only (provisional shows too — it is not yet judged)
        std::string band;                              // "" | "FM" | "DAB"
        std::string sort = "last";                     // last | first | peak | times
        int offset = 0, limit = 50;
        /** ★★ V12 2026-11-16 THE DIAL'S DX LABELS (?dial=1 — knownSignals.ts dxDialSignals): see dialJson. */
        bool dial = false;
        /** ★★ 12-11 THE SEARCH (?q=, dxMatch): only the entries that match — of EVERY class, so a station the log filed as
         *  Suspect or Local is found by its frequency too (Radio LaB 97.1 was in the log all along, filed Suspect and hidden),
         *  each row still wearing its tag and its reason. */
        std::string q;
    };

    /** ★★ HOW LONG A DX CATCH STAYS ON THE DIAL after it was last heard (Stuart, 2026-11-16: "shown for 1 week from when it
     *  was last heard. After that it leaves the dial and lives only in the DX Log"). The clients apply the same cut. */
    static constexpr int64_t kDialSec = 7 * 86400;
    static constexpr int kDialMax = 100;
    /**
     * ★★★ THE DIAL'S DX CATCHES (GET /vibeserver/dxlog.json?dial=1 — Stuart, 2026-11-16: "show DX catches on the dial as
     * signal labels too, marked as sporadic"). Only what a label needs, and only REAL catches:
     *   • class DX — never a Local (it is in the discovered bookmarks), a Suspect (a spill, an image, an intermod: not a
     *     station there at all) or a Provisional (the first day's baseline, not yet judged — mostly the locals);
     *   • last heard within kDialSec (a week) of `now`;
     *   • ★ a LOCAL WINS ITS CHANNEL: none on an FM frequency or a DAB block where the log holds a Local — the local's label
     *     (its bookmark) is the one drawn there;
     *   • one per channel — the most recently heard (an opening that brought two PIs to 99.3 shows the latest);
     *   • newest first, at most kDialMax (a few kB; the 256 MB floor).
     * The page's head is listJson's (counts, now…) so a client reads both alike; an older server ignores ?dial=1 and sends
     * its ordinary page, which the clients filter by the same rules (class, the week).
     */
    std::string dialJson(int64_t now) const {
        std::set<int> localFm; std::set<std::string> localDab;
        for (const auto& kv : entries_) {
            const Entry& e = kv.second;
            if (e.cls != Cls::Local) continue;
            if (e.dab) localDab.insert(e.blockName); else localFm.insert(e.khz);
        }
        std::vector<const Entry*> v;
        for (const auto& kv : entries_) {
            const Entry& e = kv.second;
            if (e.cls != Cls::Dx || e.lastHeard <= 0 || now - e.lastHeard > kDialSec || e.lastHeard - now > 3600) continue;
            if (e.dab ? (e.blockName.empty() || localDab.count(e.blockName)) : (!fmInAnyRange(e.khz) || localFm.count(e.khz))) continue;
            v.push_back(&e);
        }
        std::stable_sort(v.begin(), v.end(), [](const Entry* a, const Entry* b) { return a->lastHeard > b->lastHeard; });
        std::set<std::string> chan;
        std::string j;
        int n = 0;
        for (const Entry* e : v) {
            if (n >= kDialMax) break;
            if (!chan.insert(e->dab ? "D" + e->blockName : "F" + std::to_string(e->khz)).second) continue;   // the latest on it
            char b[200];
            if (!e->dab) {
                const int ri = fmRangeOf(e->khz);
                std::snprintf(b, sizeof b, "{\"id\":%d,\"band\":\"FM\",\"class\":\"dx\",\"freqKhz\":%d,\"range\":\"%s\",\"pi\":\"%04X\",\"rds\":%s,\"ps\":\"",
                              e->id, e->khz, ri >= 0 ? kFmRanges[ri].id : "fm", e->pi, e->pi ? "true" : "false");
                j += std::string(n ? "," : "") + b + esc(e->psLast) + "\"";
                if (e->unid && !e->pi) j += ",\"unid\":true";
            } else {
                std::snprintf(b, sizeof b, "{\"id\":%d,\"band\":\"DAB\",\"class\":\"dx\",\"freqKhz\":%d,\"block\":\"%s\",\"eid\":\"%04X\",\"ensemble\":\"",
                              e->id, e->khz, esc(e->blockName).c_str(), (unsigned)e->eid);
                j += std::string(n ? "," : "") + b + esc(e->ensLabel) + "\"";
            }
            std::snprintf(b, sizeof b, ",\"lastHeard\":%lld}", (long long)e->lastHeard);
            j += b;
            ++n;
        }
        char h[160];
        std::snprintf(h, sizeof h, "{\"ok\":true,\"dial\":true,\"total\":%d,\"offset\":0,\"limit\":%d,\"now\":%lld,\"maxAgeSec\":%lld,\"entries\":[",
                      n, kDialMax, (long long)now, (long long)kDialSec);
        return h + j + "]}";
    }
    /** The DX Log page: filtered, sorted, paged. `total` = how many match the filter. */
    std::string listJson(const Query& q, int64_t now) const {
        if (q.dial) return dialJson(now);
        std::vector<const Entry*> v;
        int nLocal = 0, nSuspect = 0, nDx = 0, nProv = 0;
        for (const auto& kv : entries_) {
            const Entry& e = kv.second;
            switch (e.cls) { case Cls::Local: ++nLocal; break; case Cls::Suspect: ++nSuspect; break; case Cls::Provisional: ++nProv; break; default: ++nDx; }
            if (!q.band.empty() && q.band != (e.dab ? "DAB" : "FM")) continue;
            if (!q.q.empty()) { if (dxMatch(e, q.q)) v.push_back(&e); continue; }   // ★ a search: every class
            if (e.cls == Cls::Local && !q.showLocal) continue;
            if (e.cls == Cls::Suspect && !q.showSuspect) continue;
            v.push_back(&e);
        }
        auto peak = [](const Entry* e) { return e->peakLevelDb > -199 ? e->peakLevelDb : e->peakSnrDb - 100.0f; };
        std::stable_sort(v.begin(), v.end(), [&](const Entry* a, const Entry* b) {
            if (q.sort == "first") return a->firstHeard > b->firstHeard;
            if (q.sort == "peak")  return a->peakSnrDb != b->peakSnrDb ? a->peakSnrDb > b->peakSnrDb : peak(a) > peak(b);
            if (q.sort == "times") return a->timesHeard > b->timesHeard;
            return a->lastHeard > b->lastHeard;
        });
        const int lim = std::max(1, std::min(100, q.limit));
        const int off = std::max(0, std::min((int)v.size(), q.offset));
        char b[256];
        std::snprintf(b, sizeof b, "{\"ok\":true,\"total\":%zu,\"offset\":%d,\"limit\":%d,\"counts\":{\"dx\":%d,\"local\":%d,\"suspect\":%d,\"provisional\":%d},"
                      "\"bootstrap\":%s,\"bootstrapEnds\":%lld,\"sweeps\":{\"fm\":%u,\"dab\":%u},\"alertSeq\":%u,\"now\":%lld,\"entries\":[",
                      v.size(), off, lim, nDx, nLocal, nSuspect, nProv, bootstrapping(now) ? "true" : "false",
                      (long long)(created_ + kBootstrapSec), sweepsFm_, sweepsDab_, alertSeq_, (long long)now);
        std::string j = b;
        for (int i = off; i < std::min((int)v.size(), off + lim); ++i) j += (i > off ? "," : "") + entryJson(*v[(size_t)i], false);
        j += "]";
        if (!q.q.empty()) j += ",\"q\":\"" + esc(q.q) + "\"";   // ★ the search was applied (an older server sends no "q")
        return j + "}";
    }
    /** Alerts newer than `since` (the client keeps the last seq it showed). */
    std::string alertsJson(uint32_t since) const {
        std::string j = "{\"ok\":true,\"alertSeq\":" + std::to_string(alertSeq_) + ",\"alerts\":[";
        bool first = true;
        for (const auto& a : alerts_) {
            if (a.seq <= since) continue;
            char b[96]; std::snprintf(b, sizeof b, "{\"seq\":%u,\"utc\":%lld,\"id\":%d,\"kind\":\"", a.seq, (long long)a.utc, a.entryId);
            j += std::string(first ? "" : ",") + b + esc(a.kind) + "\",\"text\":\"" + esc(a.text) + "\"}";
            first = false;
        }
        return j + "]}";
    }

    /** The whole log, for the file (flushed every ~5 min and at shutdown — never per detection: SD-card wear). */
    std::string toFileJson() const {
        std::string j;
        j.reserve(256 + entries_.size() * 600);
        char b[256];
        std::snprintf(b, sizeof b, "{\"v\":1,\"created\":%lld,\"nextId\":%d,\"sweepsFm\":%u,\"sweepsDab\":%u,\"alertSeq\":%u,"
                      "\"fmCursorKhz\":%d,\"dabCursor\":%d,\"nextDab\":%s,\"bootDone\":%s,\"entries\":[",
                      (long long)created_, nextId_, sweepsFm_, sweepsDab_, alertSeq_, fmCursorKhz, dabCursor,
                      nextDab ? "true" : "false", bootDone_ ? "true" : "false");
        j += b;
        bool first = true;
        for (const auto& kv : entries_) {
            const Entry& e = kv.second;
            j += first ? "" : ",";
            first = false;
            j += entryJson(e, true);
            j.pop_back();   // reopen the object for the private fields
            std::snprintf(b, sizeof b, ",\"khz\":%d,\"piN\":%u,\"st\":%d,\"dc\":%d,\"hw\":%d,\"blk\":%d,\"eidN\":%u,\"tm\":%d,\"ts\":%d,\"lastSweep\":%u,\"mv\":%u,\"un\":%d,\"buckets\":[",
                          e.khz, e.pi, e.stereo ? 1 : 0, e.dcKhz, e.halfKhz, e.block, e.eid, e.tiiMain, e.tiiSub, e.lastSweep, e.missedVisits, e.unid ? 1 : 0);
            j += b;
            bool fb = true;
            for (int i = 0; i < kBuckets; ++i) {
                if (!e.bVisits[i]) continue;
                std::snprintf(b, sizeof b, "%s[%d,%u,%u]", fb ? "" : ",", e.bStamp[i], e.bVisits[i], e.bHits[i]);
                j += b; fb = false;
            }
            j += "]}";
        }
        j += "],\"alerts\":[";
        for (size_t i = 0; i < alerts_.size(); ++i) {
            const Alert& a = alerts_[i];
            std::snprintf(b, sizeof b, "%s{\"seq\":%u,\"utc\":%lld,\"id\":%d,\"kind\":\"", i ? "," : "", a.seq, (long long)a.utc, a.entryId);
            j += b + esc(a.kind) + "\",\"text\":\"" + esc(a.text) + "\"}";
        }
        return j + "]}";
    }
    /** Load a file written by toFileJson. @return false on anything unreadable (the caller starts a fresh log). */
    bool fromFileJson(const std::string& text) {
        Json j;
        // ★★★ 103-2 the file's own size limit (the loader reads up to 32 MB), not the parser's 64 KB request default
        if (!vibe::antswitch::parseJson(text, j, size_t(32) << 20) || j.kind != Json::Obj) return false;
        auto num = [](const Json& o, const char* k, double d) { const Json* v = o.get(k); return v && v->kind == Json::Num ? v->n : d; };
        auto bo  = [](const Json& o, const char* k, bool d) { const Json* v = o.get(k); return v && v->kind == Json::Bool ? v->b : d; };
        entries_.clear(); byKey_.clear(); alerts_.clear(); remapIds_.clear(); dirty_ = false;
        created_ = (int64_t)num(j, "created", 0);
        nextId_ = (int)num(j, "nextId", 1);
        sweepsFm_ = (uint32_t)num(j, "sweepsFm", 0); sweepsDab_ = (uint32_t)num(j, "sweepsDab", 0);
        alertSeq_ = (uint32_t)num(j, "alertSeq", 0);
        fmCursorKhz = (int)num(j, "fmCursorKhz", 87500); dabCursor = (int)num(j, "dabCursor", 0);
        nextDab = bo(j, "nextDab", false); bootDone_ = bo(j, "bootDone", false);
        if (const Json* es = j.get("entries"); es && es->kind == Json::Arr) {
            for (const auto& o : es->a) {
                if (o.kind != Json::Obj || (int)entries_.size() >= kMaxEntries) continue;
                Entry e;
                e.id = (int)num(o, "id", 0);
                if (e.id <= 0) continue;
                e.dab = o.str("band") == "DAB";
                e.key = o.str("key");
                if (e.key.empty()) continue;
                e.cls = clsFrom(o.str("class"));
                e.suspectWhy = o.str("suspectWhy");
                e.khz = (int)num(o, "khz", 0); e.pi = (uint16_t)num(o, "piN", 0);
                e.dcKhz = (int)num(o, "dc", 0); e.halfKhz = (int)num(o, "hw", 0);
                e.psLast = o.str("ps");
                e.stereo = num(o, "st", 0) != 0;
                e.unid = num(o, "un", 0) != 0;
                if (const Json* pv = o.get("psVariants"); pv && pv->kind == Json::Arr)
                    for (const auto& s : pv->a) if (s.kind == Json::Str && (int)e.psVariants.size() < kMaxVariants) e.psVariants.push_back(s.s);
                e.block = (int)num(o, "blk", -1); e.blockName = o.str("block"); e.eid = (uint32_t)num(o, "eidN", 0);
                e.ecc = (int)num(o, "ecc", -1); e.ensLabel = o.str("ensemble");
                e.tiiMain = (int)num(o, "tm", -1); e.tiiSub = (int)num(o, "ts", -1);
                if (const Json* tx = o.get("transmitters"); tx && tx->kind == Json::Arr)
                    for (const auto& t : tx->a)
                        if (t.kind == Json::Obj && (int)e.txs.size() < kMaxTx) {
                            Entry::Tx x; x.main = (int)num(t, "main", -1); x.sub = (int)num(t, "sub", -1);
                            x.times = (int)num(t, "timesHeard", 0); x.last = (int64_t)num(t, "lastHeard", 0);
                            if (x.main >= 0) e.txs.push_back(x);
                        }
                if (const Json* sv = o.get("services"); sv && sv->kind == Json::Arr)
                    for (const auto& s : sv->a)
                        if (s.kind == Json::Obj && (int)e.services.size() < kMaxServices)
                            e.services.push_back({ (uint32_t)num(s, "sid", 0), s.str("label") });
                e.firstHeard = (int64_t)num(o, "firstHeard", 0); e.lastHeard = (int64_t)num(o, "lastHeard", 0);
                e.timesHeard = (int)num(o, "timesHeard", 0);
                e.peakLevelDb = (float)num(o, "peakLevelDb", -200); e.peakSnrDb = (float)num(o, "peakSnrDb", 0);
                e.lastLevelDb = (float)num(o, "lastLevelDb", -200);   // ★ absent in a log written before 12-08
                e.presence = (float)num(o, "presence", 0);
                e.promoted = o.str("promoted");
                e.bmLocal = bo(o, "inBookmarks", false) && e.cls == Cls::Local;
                e.lastSweep = (uint32_t)num(o, "lastSweep", 0);
                e.missedVisits = (uint32_t)num(o, "mv", 0);
                if (const Json* ol = o.get("openingList"); ol && ol->kind == Json::Arr) {
                    for (size_t i = ol->a.size(); i-- > 0;) {   // stored newest first
                        const Json& p = ol->a[i];
                        if (p.kind != Json::Obj) continue;
                        Opening op;
                        op.start = (int64_t)num(p, "start", 0); op.end = (int64_t)num(p, "end", 0);
                        op.detections = (int)num(p, "detections", 0);
                        op.peakLevelDb = (float)num(p, "peakLevelDb", -200); op.peakSnrDb = (float)num(p, "peakSnrDb", 0);
                        if (const Json* sv = p.get("services"); sv && sv->kind == Json::Arr)
                            for (const auto& s : sv->a) if (s.kind == Json::Str && (int)op.services.size() < kMaxOpeningServices) op.services.push_back(s.s);
                        op.proof = p.str("proof");
                        e.openings.push_back(op);
                    }
                    if ((int)e.openings.size() > kMaxOpenings) e.openings.erase(e.openings.begin(), e.openings.end() - kMaxOpenings);
                }
                if (const Json* bk = o.get("buckets"); bk && bk->kind == Json::Arr)
                    for (const auto& t : bk->a) {
                        if (t.kind != Json::Arr || t.a.size() != 3) continue;
                        const int32_t st = (int32_t)t.a[0].n;
                        const int slot = ((st % kBuckets) + kBuckets) % kBuckets;
                        e.bStamp[slot] = st; e.bVisits[slot] = (uint16_t)t.a[1].n; e.bHits[slot] = (uint16_t)t.a[2].n;
                    }
                if (entries_.count(e.id)) continue;
                /* ★★ A LOG WRITTEN BEFORE 2026-11-05 filed one multiplex under a key per transmitter ("DAB:CE15:12B:23/2"
                 *  beside "DAB:CE15:12B"). Each is folded into the one multiplex entry here, its TII becoming one of the
                 *  entry's transmitters — so the counts add up again the first time a server starts on this build. */
                if (e.dab && e.eid) {
                    const std::string base = dabKey(e.eid, e.blockName);
                    if (e.key != base) {
                        if (e.tiiMain >= 0 && e.txs.empty()) {
                            Entry::Tx x; x.main = e.tiiMain; x.sub = e.tiiSub; x.times = e.timesHeard; x.last = e.lastHeard;
                            e.txs.push_back(x);
                        }
                        e.key = base;
                        dirty_ = true;
                    }
                    if (auto it = byKey_.find(base); it != byKey_.end()) {
                        mergeInto(entries_[it->second], e);
                        remapIds_[e.id] = it->second;
                        nextId_ = std::max(nextId_, e.id + 1);
                        continue;
                    }
                }
                if (byKey_.count(e.key)) continue;
                nextId_ = std::max(nextId_, e.id + 1);
                byKey_[e.key] = e.id;
                entries_[e.id] = e;
            }
        }
        foldPiFamilies();   // ★ 12-09 coverage-variant twins → one station
        if (const Json* al = j.get("alerts"); al && al->kind == Json::Arr)
            for (const auto& a : al->a) {
                if (a.kind != Json::Obj || (int)alerts_.size() >= kMaxAlerts) continue;
                Alert x; x.seq = (uint32_t)num(a, "seq", 0); x.utc = (int64_t)num(a, "utc", 0); x.entryId = (int)num(a, "id", 0);
                if (auto r = remapIds_.find(x.entryId); r != remapIds_.end()) x.entryId = r->second;   // ★ a folded entry's alert
                x.kind = a.str("kind"); x.text = a.str("text");
                alerts_.push_back(x);
            }
        const bool folded = !remapIds_.empty() || dirty_;
        remapIds_.clear();
        dirty_ = folded;   // ★ a fold is written back at the next flush
        return true;
    }

    /** Presence over the window (exposed for tests). */
    static float presenceOf(const Entry& e, int64_t now, int* visitsOut = nullptr) {
        const int32_t nb = (int32_t)(now / kBucketSec);
        unsigned v = 0, h = 0;
        for (int i = 0; i < kBuckets; ++i)
            if (e.bVisits[i] && e.bStamp[i] > nb - kBuckets && e.bStamp[i] <= nb) { v += e.bVisits[i]; h += e.bHits[i]; }
        if (visitsOut) *visitsOut = (int)v;
        return v ? (float)h / (float)v : 0.0f;
    }

private:
    std::map<int, int> remapIds_;   // ★ load only: a folded entry's id → the multiplex entry it went into
    /** Fold `src` (the same multiplex, filed under an old per-transmitter key) into `dst`. */
    /** ★ 12-09 the key an FM hit files under: its own, or a coverage-variant sibling already on that channel. */
    std::string fmFamilyKey(uint16_t pi, int khz) const {
        const std::string k = fmKey(pi, khz);
        if (!pi || byKey_.count(k)) return k;
        for (int n = 0; n < 16; ++n) {
            const uint16_t q = (uint16_t)((pi & 0xF0FF) | (n << 8));
            if (!piSameFamily(pi, q)) continue;
            if (auto it = byKey_.find(fmKey(q, khz)); it != byKey_.end()) return it->first;
        }
        return k;
    }
    /** ★ 12-09 on load: a channel's coverage-variant twins (filed apart before this build) fold into the one heard most —
     *  counts add, the presence history combines (a visit that heard either is a hit), the earliest first-heard and the best
     *  peaks are kept; Local or promoted on either side survives. Written back at the next flush. */
    void foldPiFamilies() {
        std::vector<int> ids;
        for (const auto& kv : entries_) if (!kv.second.dab && kv.second.pi) ids.push_back(kv.first);
        for (size_t i = 0; i < ids.size(); ++i) {
            auto a = entries_.find(ids[i]);
            if (a == entries_.end()) continue;
            for (size_t j = i + 1; j < ids.size(); ++j) {
                auto b = entries_.find(ids[j]);
                if (b == entries_.end() || b->second.khz != a->second.khz || !piSameFamily(a->second.pi, b->second.pi)) continue;
                const bool aMain = a->second.timesHeard >= b->second.timesHeard;
                Entry& dst = aMain ? a->second : b->second;
                Entry src = aMain ? b->second : a->second;
                mergeInto(dst, src);
                for (const auto& v : src.psVariants)
                    if ((int)dst.psVariants.size() < kMaxVariants && std::find(dst.psVariants.begin(), dst.psVariants.end(), v) == dst.psVariants.end())
                        dst.psVariants.push_back(v);
                if (dst.psLast.empty()) dst.psLast = src.psLast;
                dst.stereo = dst.stereo || src.stereo;
                dst.bmLocal = dst.bmLocal || src.bmLocal;
                if (src.cls == Cls::Local && dst.cls != Cls::Local) dst.cls = Cls::Local;
                byKey_.erase(src.key);
                remapIds_[src.id] = dst.id;
                const int gone = src.id;
                entries_.erase(gone);
                dirty_ = true;
                if (!aMain) { a = entries_.find(ids[i]); if (a == entries_.end()) break; }
            }
        }
    }
    static void mergeInto(Entry& dst, const Entry& src) {
        const bool srcNewer = src.lastHeard > dst.lastHeard;
        dst.timesHeard += src.timesHeard;
        if (src.firstHeard && (!dst.firstHeard || src.firstHeard < dst.firstHeard)) dst.firstHeard = src.firstHeard;
        if (srcNewer) {
            dst.lastHeard = src.lastHeard;
            if (src.lastLevelDb > -199) dst.lastLevelDb = src.lastLevelDb;
            if (src.tiiMain >= 0) { dst.tiiMain = src.tiiMain; dst.tiiSub = src.tiiSub; }
            if (!src.ensLabel.empty()) dst.ensLabel = src.ensLabel;
        }
        dst.lastSweep = std::max(dst.lastSweep, src.lastSweep);
        dst.missedVisits = 0;   // ★ split rows each "missed" the visits the other one heard — meaningless once folded
        dst.peakLevelDb = std::max(dst.peakLevelDb, src.peakLevelDb);
        dst.peakSnrDb = std::max(dst.peakSnrDb, src.peakSnrDb);
        if (dst.ecc < 0) dst.ecc = src.ecc;
        if (dst.promoted.empty()) dst.promoted = src.promoted;
        for (const auto& s : src.services) {
            bool have = false;
            for (const auto& d : dst.services) if (d.first == s.first) { have = true; break; }
            if (!have && (int)dst.services.size() < kMaxServices) dst.services.push_back(s);
        }
        for (const auto& t : src.txs) {
            bool have = false;
            for (auto& d : dst.txs) if (d.main == t.main && d.sub == t.sub) { d.times += t.times; d.last = std::max(d.last, t.last); have = true; break; }
            if (!have && (int)dst.txs.size() < kMaxTx) dst.txs.push_back(t);
        }
        dst.openings.insert(dst.openings.end(), src.openings.begin(), src.openings.end());
        std::sort(dst.openings.begin(), dst.openings.end(), [](const Opening& a, const Opening& b) { return a.start < b.start; });
        if ((int)dst.openings.size() > kMaxOpenings) dst.openings.erase(dst.openings.begin(), dst.openings.end() - kMaxOpenings);
        // ★ presence buckets: every split row was VISITED on every visit of the block, so visits are the same count —
        //   the hits add (capped at the visits: one visit hears a multiplex once)
        for (int i = 0; i < kBuckets; ++i) {
            if (!src.bVisits[i]) continue;
            if (dst.bStamp[i] == src.bStamp[i] && dst.bVisits[i]) {
                dst.bVisits[i] = std::max(dst.bVisits[i], src.bVisits[i]);
                dst.bHits[i] = (uint16_t)std::min<unsigned>(dst.bVisits[i], (unsigned)dst.bHits[i] + src.bHits[i]);
            } else if (!dst.bVisits[i] || src.bStamp[i] > dst.bStamp[i]) {
                dst.bStamp[i] = src.bStamp[i]; dst.bVisits[i] = src.bVisits[i]; dst.bHits[i] = src.bHits[i];
            }
        }
    }
    std::map<int, Entry> entries_;
    std::map<std::string, int> byKey_;
    std::vector<Alert> alerts_;
    int64_t  created_ = 0;
    int64_t  gapSec_ = 30 * 60;
    int      rasterKhz_ = 100;
    int      nextId_ = 1;
    uint32_t sweepsFm_ = 0, sweepsDab_ = 0, alertSeq_ = 0;
    bool     bootDone_ = false;
    bool     dirty_ = false;
    bool     iqImages_ = true;   // ★ b103 false on a TEF (setNoImages)

    void addAlert(const Entry& e, const char* kind, int64_t now, VisitResult& vr) {
        Alert a; a.seq = ++alertSeq_; a.utc = now; a.entryId = e.id; a.kind = kind;
        char b[64];
        if (!e.dab) {
            std::snprintf(b, sizeof b, "%.1f MHz", e.khz / 1000.0);
            a.text = std::string(kind[0] == 'n' ? "New DX: " : "DX back: ") + b + " PI " + e.key.substr(3, 4) + (e.psLast.empty() ? "" : " " + e.psLast);
        } else {
            a.text = std::string(kind[0] == 'n' ? "New DX: DAB " : "DX back: DAB ") + e.blockName + (e.ensLabel.empty() ? "" : " " + e.ensLabel);
        }
        alerts_.push_back(a);
        if ((int)alerts_.size() > kMaxAlerts) alerts_.erase(alerts_.begin());
        ++vr.alerts;
    }

    /** One detection of `e`: counters, peaks, the opening (new after the gap), and the alert if it is DX. */
    void heardOne(Entry& e, bool isNew, float level, float snr, int64_t now, const std::vector<std::string>& svcs,
                  VisitResult& vr, uint32_t sweepNow) {
        // ★ a NEW opening needs both: over the gap since it was last heard, AND at least one visit in that time that missed
        //   it (missedVisits). Silence from not looking is not an end of reception.
        const bool newOpening = e.openings.empty() || (now - e.openings.back().end > gapSec_ && e.missedVisits > 0);
        e.missedVisits = 0;
        if (newOpening) {
            Opening o; o.start = now; o.end = now;
            e.openings.push_back(o);
            if ((int)e.openings.size() > kMaxOpenings) e.openings.erase(e.openings.begin());
            if (!isNew) ++vr.newOpenings;
        }
        Opening& o = e.openings.back();
        o.end = now; ++o.detections;
        if (level > o.peakLevelDb) o.peakLevelDb = level;
        if (snr > o.peakSnrDb) o.peakSnrDb = snr;
        for (const auto& s : svcs)
            if ((int)o.services.size() < kMaxOpeningServices && std::find(o.services.begin(), o.services.end(), s) == o.services.end()) o.services.push_back(s);
        // ★ a Local unheard for over the window has dropped back (judge does it on visits; this catches a band unvisited)
        if (e.cls == Cls::Local && e.lastHeard > 0 && now - e.lastHeard > kWindowSec) { e.cls = Cls::Dx; e.bmLocal = false; }
        e.lastHeard = now; ++e.timesHeard; e.lastSweep = sweepNow;
        if (std::isfinite(level)) e.lastLevelDb = level;
        if (level > e.peakLevelDb) e.peakLevelDb = level;
        if (snr > e.peakSnrDb) e.peakSnrDb = snr;
        // ★ Alerts: DX only — never Local, Suspect or Provisional (the bootstrap floods nobody)
        if (e.cls == Cls::Dx) {
            if (isNew) addAlert(e, "new", now, vr);
            else if (newOpening) addAlert(e, "opening", now, vr);
        }
    }

    void visit(Entry& e, bool hit, int64_t now) {
        const int32_t nb = (int32_t)(now / kBucketSec);
        const int slot = ((nb % kBuckets) + kBuckets) % kBuckets;
        if (e.bStamp[slot] != nb) { e.bStamp[slot] = nb; e.bVisits[slot] = 0; e.bHits[slot] = 0; }
        if (e.bVisits[slot] < 65535) ++e.bVisits[slot];
        if (hit && e.bHits[slot] < 65535) ++e.bHits[slot];
        if (!hit && e.missedVisits < 0xFFFFFFu) ++e.missedVisits;   // ★ it looked and did not hear it — see Entry::missedVisits
        judge(e, now);
    }

    /** ★★ THE CLASS (brief §7). Never PS — only presence of the KEY (PI+frequency / EId+block). */
    void judge(Entry& e, int64_t now) {
        int visits = 0;
        e.presence = presenceOf(e, now, &visits);
        if (e.cls == Cls::Provisional) return;                  // the bootstrap's end decides (classifyBootstrapEnd)
        if (e.cls == Cls::Local) {
            if (now - e.lastHeard > kWindowSec) { e.cls = Cls::Dx; e.bmLocal = false; }   // ★ gone a week: drops back, unclassified
            return;
        }
        if (e.cls == Cls::Suspect) return;
        /* ★★ 12-09 THE BASELINE, RE-JUDGED: a station the bootstrap already heard (first heard inside it) that reaches the
         *  local share in its first week is a Local now — not after a week more. The bootstrap's end judged it on a day; a
         *  moderate local that missed a few scans that day (or a log judged under the old 90 % cut) would otherwise wear "DX"
         *  for 7 days. Same visit floor as the bootstrap's end. */
        if (e.firstHeard < created_ + kBootstrapSec && now - e.firstHeard < kWindowSec) {
            if (visits >= kLocalMinVisitsBootstrap && e.presence >= kLocalRatio) e.cls = Cls::Local;
            return;
        }
        // DX → Local: heard for the whole window, ≥ 75 % of its visits, and on every day of it that had visits
        if (now - e.firstHeard < kWindowSec || e.presence < kLocalRatio) return;
        const int32_t nb = (int32_t)(now / kBucketSec);
        int daysVisited = 0;
        for (int d = 0; d < 7; ++d) {
            unsigned v = 0, h = 0;
            for (int k = 0; k < 6; ++k) {
                const int32_t st = nb - (d * 6 + k);
                const int slot = ((st % kBuckets) + kBuckets) % kBuckets;
                if (e.bStamp[slot] == st) { v += e.bVisits[slot]; h += e.bHits[slot]; }
            }
            if (!v) continue;
            ++daysVisited;
            if ((double)h / v < 0.75) return;   // a day it mostly was not there: not a local (a duct that came and went)
        }
        if (daysVisited >= 6) e.cls = Cls::Local;
    }

    /** ★ The bootstrap's end: the baseline is judged on what it saw. Present in ≥ 75 % (kLocalRatio) of ≥ 3 visits → Local (logged once,
     *  silent); a provisional on an image of a new Local → Suspect; the rest → DX, with no alert for having been found
     *  during the bootstrap (their NEXT opening alerts). */
    void classifyBootstrapEnd(int64_t now) {
        if (bootDone_ || bootstrapping(now)) return;
        bootDone_ = true;
        for (auto& kv : entries_) {
            Entry& e = kv.second;
            if (e.cls != Cls::Provisional) continue;
            int visits = 0;
            const float p = presenceOf(e, now, &visits);
            e.cls = (visits >= kLocalMinVisitsBootstrap && p >= kLocalRatio) ? Cls::Local : Cls::Dx;
        }
        // ★ …and now the Locals are known, a baseline detection on one's image or intermod is Suspect
        for (auto& kv : entries_) {
            Entry& e = kv.second;
            if (e.dab || e.cls != Cls::Dx || !e.dcKhz) continue;
            const std::string why = suspectWhy(e.khz, e.pi, e.dcKhz, e.halfKhz, rasterKhz_);
            if (!why.empty()) { e.cls = Cls::Suspect; e.suspectWhy = why; }
        }
        dirty_ = true;
    }

    /** ★★ THE RTL IMAGE / INTERMOD CHECK: a new FM detection on the mirror of a known Local about this capture's DC, or on
     *  2·f1 − f2 of two Locals both inside the capture. "" = not suspect. */
    std::string suspectWhy(int khz, uint16_t pi, int dcKhz, int halfKhz, int rasterKhz) const {
        const int tol = std::max(1, rasterKhz / 2);
        const int spanLo = dcKhz - halfKhz - 200, spanHi = dcKhz + halfKhz + 200;   // the capture this one was heard in
        std::vector<const Entry*> locals;
        for (const auto& kv : entries_) {
            const Entry& e = kv.second;
            if (e.dab || e.cls != Cls::Local) continue;
            if (e.khz < spanLo || e.khz > spanHi) continue;
            locals.push_back(&e);
        }
        char b[96];
        if (iqImages_) for (const Entry* l : locals) {   // ★ b103 no IQ, no images (setNoImages)
            /* ★ An image carries its parent's PI. A station whose own PI is known and is NOT this local's cannot be its image
             *  (the Sony, 2026-11-19: Classic FM's brief C7A1 on 100.4 filed as "image of 99.7 MHz (PI C201)" — BBC R1's). */
            if (pi != 0 && l->pi != 0 && l->pi != pi) continue;
            const int img = 2 * dcKhz - l->khz;
            if (std::abs(img - khz) < tol && l->khz != khz) {
                std::snprintf(b, sizeof b, "image of %.1f MHz (PI %04X)%s", l->khz / 1000.0, l->pi, l->pi == pi ? ", same PI" : "");
                return b;
            }
        }
        for (const Entry* a : locals)
            for (const Entry* c : locals) {
                if (a == c) continue;
                const int imd = 2 * a->khz - c->khz;
                if (std::abs(imd - khz) < tol && a->khz != khz && c->khz != khz) {
                    std::snprintf(b, sizeof b, "intermod of %.1f and %.1f MHz", a->khz / 1000.0, c->khz / 1000.0);
                    return b;
                }
            }
        return "";
    }

    /** Is an RDS station already logged on this frequency? */
    bool hasRdsAt(int khz) const {
        for (const auto& kv : entries_) if (!kv.second.dab && kv.second.khz == khz && kv.second.pi != 0) return true;
        return false;
    }
    /** A frequency's no-RDS entry, folded into its new RDS entry `e` (first heard, times heard) and removed. */
    void foldNoRdsInto(Entry& e, int khz) {
        auto it = byKey_.find(fmKey(0, khz));
        if (it == byKey_.end()) return;
        auto en = entries_.find(it->second);
        if (en != entries_.end()) {
            const Entry& o = en->second;
            if (o.firstHeard && (!e.firstHeard || o.firstHeard < e.firstHeard)) e.firstHeard = o.firstHeard;
            e.timesHeard += o.timesHeard;
            e.stereo = e.stereo || o.stereo;
            entries_.erase(en);
        }
        byKey_.erase(it);
    }
 public:
    /** ★★ SPILL OF A STRONG LOCAL (the Sony's log, 2026-11-14: BBC Northampton CF11 filed at 104.2, 104.3 and 104.8; R1
     *  at 98.2 and 98.3; Classic at 101.8 and 101.9). A strong station's skirt — and, from a front end it is pushing,
     *  its products a few hundred kHz off — decode as that station: the SAME PI, far weaker, close by. No network puts two
     *  transmitters of one PI that close together within one listener's reach, so it is filed Suspect, never a station:
     *    · RDS: the same PI within kSpillKhz of a hit at least kSpillDb stronger (kSpillNextDb on the next channel) — or on 2·f1 − f2 of two stronger hits of
     *      that PI (a front end pushed by both: 2·104.2 − 103.6 = 104.8). ✗ Not "same PI within 1 MHz": BBC Northampton
     *      really is on 103.6 AND 104.2, 600 kHz apart;
     *    · no RDS: within kSkirtKhz of any hit at least kSkirtDb stronger (a pilot heard through the neighbour's skirt).
     *  Heard here or in the hops either side (`near`). "" = not spill. */
    static constexpr int   kSpillKhz = 300, kSkirtKhz = 200;
    static constexpr float kSpillDb = 10.0f, kSpillNextDb = 6.0f, kSkirtDb = 15.0f;
    static std::string spillOf(const FmHit& h, const std::vector<FmHit>& hits, const std::vector<FmHit>* near) {
        const bool rds = fmConfirmed(h.groups, h.psComplete) && h.pi != 0;
        auto test = [&](const std::vector<FmHit>& v) -> std::string {
            for (const auto& g : v) {
                if (&g == &h || g.khz == h.khz) continue;
                const int d = std::abs(g.khz - h.khz);
                const float db = g.levelDb - h.levelDb;
                // ★ the next channel needs less: the Sony's 104.3 sat 9 dB under 104.2
                const bool spill = rds ? (g.pi == h.pi && d <= kSpillKhz && db >= (d <= 100 ? kSpillNextDb : kSpillDb))
                                       : (d <= kSkirtKhz && db >= kSkirtDb);
                if (!spill) continue;
                char b[112];
                if (rds) std::snprintf(b, sizeof b, "spill of %.1f MHz (same PI %04X, %.0f dB weaker)", g.khz / 1000.0, g.pi, db);
                else std::snprintf(b, sizeof b, "beside %.1f MHz (%.0f dB weaker, no RDS)", g.khz / 1000.0, db);
                return b;
            }
            return "";
        };
        std::string w = test(hits);
        if (w.empty() && near) w = test(*near);
        if (w.empty() && rds) {   // ★ the third-order product of two stronger carriers of this PI
            std::vector<const FmHit*> big;
            // ★ the product is weaker than both: f1 (doubled) well above it, f2 merely above it (103.6 is ~4 dB over 104.8)
            for (const auto& g : hits) if (&g != &h && g.pi == h.pi && g.khz != h.khz && g.levelDb > h.levelDb) big.push_back(&g);
            if (near) for (const auto& g : *near) if (g.pi == h.pi && g.khz != h.khz && g.levelDb > h.levelDb) big.push_back(&g);
            for (const FmHit* a : big) for (const FmHit* b : big)
                if (a->khz != b->khz && a->levelDb - h.levelDb >= kSpillDb && std::abs(2 * a->khz - b->khz - h.khz) <= 100) {
                    char b2[112]; std::snprintf(b2, sizeof b2, "intermod of %.1f and %.1f MHz (same PI %04X)", a->khz / 1000.0, b->khz / 1000.0, h.pi);
                    return b2;
                }
        }
        return w;
    }
    /** ★ The hop AFTER can show that the hop before filed a spill (101.8 "Classic" committed one hop before 101.9 itself
     *  was heard): `older` = the previous hop's hits, `newer` = this one's. An entry filed from `older` that spillOf now
     *  names is made Suspect — never a Local (it has a week of presence behind it) or a promoted one. Returns how many. */
    int markSpill(const std::vector<FmHit>& older, const std::vector<FmHit>& newer) {
        int n = 0;
        const std::vector<FmHit> none;
        for (const auto& h : older) {
            const bool rds = fmConfirmed(h.groups, h.psComplete) && h.pi != 0;
            if (!rds && h.cleared) continue;   // ★★ 12-10 the spillover check already heard it
            const std::string w = spillOf(h, none, &newer);
            if (w.empty()) continue;
            auto it = byKey_.find(fmKey(rds ? h.pi : 0, h.khz));
            if (it == byKey_.end()) continue;
            Entry& e = entries_[it->second];
            if (e.cls == Cls::Suspect || e.cls == Cls::Local || !e.promoted.empty()) continue;
            e.cls = Cls::Suspect; e.suspectWhy = w; dirty_ = true; ++n;
        }
        return n;
    }
 private:
    /** ★ A NO-RDS hit has no PI to match its mirror by: an image is a hit on the mirror frequency about the DC that is at
     *  least 20 dB STRONGER in this same visit (RTL images sit 25–45 dB down). "" = not one. */
    static std::string mirrorByLevel(const FmHit& h, const std::vector<FmHit>& all, int dcKhz, int rasterKhz) {
        const int tol = std::max(1, rasterKhz / 2);
        for (const auto& g : all)
            if (&g != &h && std::abs((2 * dcKhz - g.khz) - h.khz) < tol && g.levelDb - h.levelDb >= 20.0f) {
                char b[96]; std::snprintf(b, sizeof b, "image of %.1f MHz (%.0f dB weaker, no RDS)", g.khz / 1000.0, g.levelDb - h.levelDb);
                return b;
            }
        return "";
    }

    /** ★★ THE IMAGE IN THE SAME CAPTURE: another hit of this visit carries the SAME PI on the mirror frequency about the DC
     *  and is at least 10 dB stronger — the dongle's own IQ image of it (RTL images sit 25–45 dB down: strong enough to
     *  decode on a local). "" = not one. */
    static std::string mirrorOf(const FmHit& h, const std::vector<FmHit>& all, int dcKhz, int rasterKhz) {
        const int tol = std::max(1, rasterKhz / 2);
        for (const auto& g : all) {
            if (&g == &h || g.pi != h.pi || g.khz == h.khz) continue;
            if (std::abs((2 * dcKhz - g.khz) - h.khz) < tol && g.levelDb >= h.levelDb + 10.0f) {
                char b[96]; std::snprintf(b, sizeof b, "image of %.1f MHz (same PI %04X, %.0f dB weaker)", g.khz / 1000.0, g.pi, g.levelDb - h.levelDb);
                return b;
            }
        }
        return "";
    }
    /** Make room for one more entry: the oldest Suspect, then Provisional, then DX, then Local — never Promoted. */
    bool makeRoom() {
        if ((int)entries_.size() < kMaxEntries) return true;
        for (Cls c : { Cls::Suspect, Cls::Provisional, Cls::Dx, Cls::Local }) {
            int victim = -1; int64_t oldest = INT64_MAX;
            for (const auto& kv : entries_)
                if (kv.second.cls == c && kv.second.promoted.empty() && kv.second.lastHeard < oldest) { oldest = kv.second.lastHeard; victim = kv.first; }
            if (victim >= 0) { byKey_.erase(entries_[victim].key); entries_.erase(victim); dirty_ = true; return true; }
        }
        return false;
    }
};

// ── the schedule (brief §3): which visit is next, and moving the cursor on ──────────────────────────────────────────

/** One visit: an FM hop (index into planFm's list) or a DAB block (index into vibedab::kBandIII). */
struct Job { bool dab = false; int index = 0; };

/** ★ THE NEXT VISIT. Each band has its own cursor, so an idle period carries on from the next unscanned hop or block —
 *  never from the start of the band. With both bands on, whole sweeps alternate (FM, then DAB, then FM …): a sweep is
 *  short (FM ≈ a minute, DAB a few) and Es openings are short too, so neither band waits long. */
inline Job nextJob(const Log& log, const Config& c, const std::vector<FmHopPlan>& fm, int dabBlocks) {
    Job j;
    const bool canFm = c.fm && !fm.empty(), canDab = c.dab && dabBlocks > 0;
    j.dab = canDab && (!canFm || log.nextDab);
    j.index = j.dab ? std::max(0, std::min(dabBlocks - 1, log.dabCursor)) : fmHopFor(fm, log.fmCursorKhz);
    return j;
}
/** ★ A visit COMPLETED (never called for one cut short): the cursor moves on; a wrap completes that band's sweep, and
 *  with both bands on the other band goes next. */
inline void advance(Log& log, const Config& c, const Job& j, const std::vector<FmHopPlan>& fm, int dabBlocks) {
    const bool both = c.fm && c.dab && !fm.empty() && dabBlocks > 0;
    if (j.dab) {
        log.dabCursor = j.index + 1;
        if (log.dabCursor >= dabBlocks) { log.dabCursor = 0; log.completeSweep(true); if (both) log.nextDab = false; }
    } else {
        const int nx = j.index + 1;
        if (nx >= (int)fm.size()) {
            log.fmCursorKhz = fm.empty() ? 87500 : (int)std::lround(fm.front().loHz / 1e3);
            log.completeSweep(false);
            if (both) log.nextDab = true;
        } else log.fmCursorKhz = (int)std::lround(fm[(size_t)nx].loHz / 1e3);
    }
}

}  // namespace dx
}  // namespace vibe
