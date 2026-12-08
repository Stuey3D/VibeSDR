// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
/* ★★ THE TEF'S BAND SNAPSHOT (Stuart 12-07 / 12-08: "a little SNR bar for every stepped rate", under the dial).
 *
 *  A TEF has no IQ, so it has no spectrum, but the DX Log's scan already stops on every FM channel and reads its
 *  level (tefDwell). Until now an empty channel's reading was thrown away. This keeps ALL of them: one level per
 *  100 kHz channel, 87.5–108 MHz, each with the time it was read and where the reading came from.
 *
 *   • SCAN: the idle DX Log's hops and the owner's FM scan. These are the BASE of the picture.
 *   • LISTENER: a channel someone has sat on long enough for a settled reading (kSettleS), refreshed every kEverySecs
 *     while they stay. Only that channel moves, so the bars rise and fall with what is being listened to while the
 *     overall view stays the scan's.
 *
 *  Served inside GET /vibeserver/dxlog.json ("tefBand"), so it reaches a page only where the DX Log is on and through
 *  that request's gate. A page without a DX Log never sees bars (a control that works in one setup is hidden, never dead).
 *  The footnote's time is `scanAt`, the newest SCAN reading — a listener's reading never makes the snapshot look fresh.
 *  Header-only and lock-free on purpose: the caller holds its own mutex (the shim's tefBandMtx). */
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace vibe::tefband {

constexpr int kLoKhz = 87500, kHiKhz = 108000, kStepKhz = 100;
constexpr int kN = (kHiKhz - kLoKhz) / kStepKhz + 1;   // 206
constexpr double kSettleS = 3.0;    // ★ on a channel this long before a listener's reading counts (a passing tune never does)
constexpr double kEverySecs = 2.0;  // ★ …then refreshed this often while they stay
constexpr double kEma = 0.3;        // ★ the live S line jumps ±2 dBf: smoothed, so a bar breathes rather than flickers

enum Src : uint8_t { kNone = 0, kScan = 1, kListener = 2 };

/** The channel index of a frequency, or -1 off the raster / out of the band. */
inline int indexOf(long khz) {
    if (khz < kLoKhz || khz > kHiKhz || (khz - kLoKhz) % kStepKhz) return -1;
    return (int)((khz - kLoKhz) / kStepKhz);
}

struct Table {
    float dbf[kN];
    int64_t at[kN];
    uint8_t src[kN];
    int64_t scanAt = 0;   ///< the newest SCAN reading (UTC s) — the footnote's time
    // the listener's channel being settled on
    long heldKhz = 0;
    double heldSince = 0, lastPut = 0, ema = 0;
    bool emaOk = false;
    uint32_t changes = 0;   ///< bumped by every reading kept — the file is written only when this moved (SD-card wear)

    Table() { clear(); }
    void clear() {
        for (int i = 0; i < kN; ++i) { dbf[i] = 0; at[i] = 0; src[i] = kNone; }
        scanAt = 0; heldKhz = 0; emaOk = false;
    }
    bool any() const { for (int i = 0; i < kN; ++i) if (src[i] != kNone) return true; return false; }

    /** A scan's reading of one channel (every channel the scan stopped on, empty or not). */
    void scan(long khz, double levelDbf, int64_t utc) {
        const int i = indexOf(khz);
        if (i < 0 || !std::isfinite(levelDbf)) return;
        dbf[i] = (float)levelDbf; at[i] = utc; src[i] = kScan; ++changes;
        if (utc > scanAt) scanAt = utc;
    }

    /** ★★ 12-08 (Stuart: "I thought the snapshot came from the existing DX-Log") a reading the DX Log already HOLDS — a
     *  station's last level when it was last heard. Kept only where the table has nothing, or something older, so a fresh
     *  scan or listener reading always wins. @return true when it was used. */
    bool seed(long khz, double levelDbf, int64_t utc) {
        const int i = indexOf(khz);
        if (i < 0 || !std::isfinite(levelDbf) || utc <= 0 || (src[i] != kNone && at[i] >= utc)) return false;
        dbf[i] = (float)levelDbf; at[i] = utc; src[i] = kScan;
        if (utc > scanAt) scanAt = utc;
        return true;
    }

    /** ★★ 12-08 (Stuart: "DX-Log also needs to keep the in between stations levels") EVERY channel's last reading — the
     *  empty ones too, the floor between stations — for the file beside the DX Log (dxlog-*.json.band). Absolute times,
     *  so a restart a day later still shows how old each reading is: {"v":1,"lo":87500,"step":100,"scanAt":…,
     *  "ch":[[index,dBf,utc,src],…]} — channels never read are left out. */
    std::string fileJson() const {
        std::string j;
        char b[96];
        std::snprintf(b, sizeof b, "{\"v\":1,\"lo\":%d,\"step\":%d,\"scanAt\":%lld,\"ch\":[", kLoKhz, kStepKhz, (long long)scanAt);
        j += b;
        bool first = true;
        for (int i = 0; i < kN; ++i) {
            if (src[i] == kNone) continue;
            std::snprintf(b, sizeof b, "%s[%d,%.1f,%lld,%d]", first ? "" : ",", i, (double)dbf[i], (long long)at[i], (int)src[i]);
            j += b; first = false;
        }
        j += "]}";
        return j;
    }
    /** Read fileJson() back, MERGED by time (the newer reading of a channel wins). A file for another raster (lo/step),
     *  or one that does not parse, changes nothing. @return the channels taken from it. */
    int mergeFile(const std::string& t) {
        auto num = [&](const char* key, long long& out) {
            const size_t p = t.find(key);
            if (p == std::string::npos) return false;
            out = std::strtoll(t.c_str() + p + std::strlen(key), nullptr, 10);
            return true;
        };
        long long lo = 0, step = 0, sa = 0;
        if (!num("\"lo\":", lo) || !num("\"step\":", step) || lo != kLoKhz || step != kStepKhz) return 0;
        num("\"scanAt\":", sa);
        size_t p = t.find("\"ch\":[");
        if (p == std::string::npos) return 0;
        p += 6;
        int took = 0;
        while ((p = t.find('[', p)) != std::string::npos) {
            int i = -1, s = 0; double lv = 0; long long a = 0;
            if (std::sscanf(t.c_str() + p, "[%d,%lf,%lld,%d]", &i, &lv, &a, &s) != 4) break;
            ++p;
            if (i < 0 || i >= kN || !std::isfinite(lv) || a <= 0 || (s != kScan && s != kListener)) continue;
            if (src[i] != kNone && at[i] >= a) continue;
            dbf[i] = (float)lv; at[i] = a; src[i] = (uint8_t)s; ++took;
        }
        if (sa > scanAt) scanAt = sa;
        return took;
    }

    /** The live S line while a person has the dial (NOT during a scan — the caller's rule). @p mono = seconds.
     *  @return true when a channel's bar changed (worth telling the pages). */
    bool listen(long khz, double levelDbf, double mono, int64_t utc) {
        const int i = indexOf(khz);
        if (i < 0 || !std::isfinite(levelDbf)) { heldKhz = 0; emaOk = false; return false; }
        if (khz != heldKhz) { heldKhz = khz; heldSince = mono; lastPut = 0; emaOk = false; }
        ema = emaOk ? ema + kEma * (levelDbf - ema) : levelDbf;
        emaOk = true;
        if (mono - heldSince < kSettleS || (lastPut > 0 && mono - lastPut < kEverySecs)) return false;
        lastPut = mono;
        dbf[i] = (float)ema; at[i] = utc; src[i] = kListener; ++changes;
        return true;
    }
    /** The dial left the band, or a scan took it: the next listener reading starts its settle again. */
    void unhold() { heldKhz = 0; emaOk = false; }

    /** {"lo":87500,"step":100,"scanAt":…,"lv":[12.3,null,…],"age":[s,…],"src":"SSL-…"} — null / "-" = never read. */
    std::string json(int64_t now) const {
        std::string j;
        j.reserve(kN * 12 + 96);
        char b[96];   // ★★ 12-08 was 48: the header with a REAL scanAt is 50 chars — snprintf cut the `:[` off and broke the whole DX Log answer
        std::snprintf(b, sizeof b, "{\"lo\":%d,\"step\":%d,\"scanAt\":%lld,\"lv\":[", kLoKhz, kStepKhz, (long long)scanAt);
        j += b;
        for (int i = 0; i < kN; ++i) {
            if (i) j += ',';
            if (src[i] == kNone) { j += "null"; continue; }
            std::snprintf(b, sizeof b, "%.1f", (double)dbf[i]); j += b;
        }
        j += "],\"age\":[";
        for (int i = 0; i < kN; ++i) {
            if (i) j += ',';
            const long long a = src[i] == kNone ? -1 : (long long)(now - at[i]);
            std::snprintf(b, sizeof b, "%lld", a < -1 ? 0 : a); j += b;
        }
        j += "],\"src\":\"";
        for (int i = 0; i < kN; ++i) j += src[i] == kScan ? 'S' : src[i] == kListener ? 'L' : '-';
        j += "\"}";
        return j;
    }
};

}  // namespace vibe::tefband
