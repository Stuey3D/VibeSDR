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
#include <vector>

namespace vibe::tefband {

/* ★★ 12-09 ONE TABLE PER FM RANGE (Stuart: "no spectrum snapshot for OIRT and I'm sure I ticked to scan that band too"):
 * the scan now covers OIRT and extended FM too (tefDxPlan), each on its own channel grid — the same ranges as the DX
 * Log's kFmRanges. `Bands` routes a frequency to its range's table; the main band's table is the one it always was. */
constexpr int kLoKhz = 87500, kHiKhz = 108000, kStepKhz = 100;   // the main band
constexpr int kN = (kHiKhz - kLoKhz) / kStepKhz + 1;   // 206
constexpr double kSettleS = 3.0;    // ★ on a channel this long before a listener's reading counts (a passing tune never does)
constexpr double kEverySecs = 2.0;  // ★ …then refreshed this often while they stay
constexpr double kEma = 0.3;        // ★ the live S line jumps ±2 dBf: smoothed, so a bar breathes rather than flickers

enum Src : uint8_t { kNone = 0, kScan = 1, kListener = 2 };

struct Table {
    int loKhz = kLoKhz, stepKhz = kStepKhz, n = kN;
    std::vector<float> dbf;
    std::vector<int64_t> at;
    std::vector<uint8_t> src;
    int64_t scanAt = 0;   ///< the newest SCAN reading (UTC s) — the footnote's time
    // the listener's channel being settled on
    long heldKhz = 0;
    double heldSince = 0, lastPut = 0, ema = 0;
    bool emaOk = false;
    uint32_t changes = 0;   ///< bumped by every reading kept — the file is written only when this moved (SD-card wear)

    Table() : Table(kLoKhz, kHiKhz, kStepKhz) {}
    Table(int lo, int hi, int step) : loKhz(lo), stepKhz(step), n((hi - lo) / step + 1) { clear(); }
    void clear() {
        dbf.assign((size_t)n, 0.0f); at.assign((size_t)n, 0); src.assign((size_t)n, (uint8_t)kNone);
        scanAt = 0; heldKhz = 0; emaOk = false;
    }
    /** The channel index of a frequency, or -1 off the raster / out of the range. */
    int indexOf(long khz) const {
        if (khz < loKhz || khz > loKhz + (long)(n - 1) * stepKhz || (khz - loKhz) % stepKhz) return -1;
        return (int)((khz - loKhz) / stepKhz);
    }
    bool covers(long khz) const { return khz >= loKhz && khz <= loKhz + (long)(n - 1) * stepKhz; }
    bool any() const { for (int i = 0; i < n; ++i) if (src[i] != kNone) return true; return false; }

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
        std::snprintf(b, sizeof b, "{\"v\":1,\"lo\":%d,\"step\":%d,\"scanAt\":%lld,\"ch\":[", loKhz, stepKhz, (long long)scanAt);
        j += b;
        bool first = true;
        for (int i = 0; i < n; ++i) {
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
        if (!num("\"lo\":", lo) || !num("\"step\":", step) || lo != loKhz || step != stepKhz) return 0;
        num("\"scanAt\":", sa);
        size_t p = t.find("\"ch\":[");
        if (p == std::string::npos) return 0;
        p += 6;
        int took = 0;
        while ((p = t.find('[', p)) != std::string::npos) {
            int i = -1, s = 0; double lv = 0; long long a = 0;
            if (std::sscanf(t.c_str() + p, "[%d,%lf,%lld,%d]", &i, &lv, &a, &s) != 4) break;
            ++p;
            if (i < 0 || i >= n || !std::isfinite(lv) || a <= 0 || (s != kScan && s != kListener)) continue;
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
        j.reserve((size_t)n * 12 + 96);
        char b[96];   // ★★ 12-08 was 48: the header with a REAL scanAt is 50 chars — snprintf cut the `:[` off and broke the whole DX Log answer
        std::snprintf(b, sizeof b, "{\"lo\":%d,\"step\":%d,\"scanAt\":%lld,\"lv\":[", loKhz, stepKhz, (long long)scanAt);
        j += b;
        for (int i = 0; i < n; ++i) {
            if (i) j += ',';
            if (src[i] == kNone) { j += "null"; continue; }
            std::snprintf(b, sizeof b, "%.1f", (double)dbf[i]); j += b;
        }
        j += "],\"age\":[";
        for (int i = 0; i < n; ++i) {
            if (i) j += ',';
            const long long a = src[i] == kNone ? -1 : (long long)(now - at[i]);
            std::snprintf(b, sizeof b, "%lld", a < -1 ? 0 : a); j += b;
        }
        j += "],\"src\":\"";
        for (int i = 0; i < n; ++i) j += src[i] == kScan ? 'S' : src[i] == kListener ? 'L' : '-';
        j += "\"}";
        return j;
    }
};

/** ★★ 12-09 the three FM ranges' tables (OIRT 30 kHz, extended 50 kHz, the main band 100 kHz) behind the one Table API
 *  the shim already used. The file holds them all ({"v":2,"bands":[…v1 tables…]}); a v1 file (main band only) still loads.
 *  The page answer is the MAIN band's object, with the others in "more" when they hold anything. */
struct Bands {
    Table t[3] = { Table(65810, 74000, 30), Table(76000, 87450, 50), Table(kLoKhz, kHiKhz, kStepKhz) };
    uint32_t changes = 0;
    Table* of(long khz) { for (auto& x : t) if (x.covers(khz)) return &x; return nullptr; }
    void sync() { changes = t[0].changes + t[1].changes + t[2].changes; }
    bool any() const { for (const auto& x : t) if (x.any()) return true; return false; }
    void scan(long khz, double lv, int64_t utc) { if (Table* x = of(khz)) { x->scan(khz, lv, utc); sync(); } }
    bool seed(long khz, double lv, int64_t utc) { Table* x = of(khz); return x && x->seed(khz, lv, utc); }
    bool listen(long khz, double lv, double mono, int64_t utc) {
        Table* x = of(khz);
        for (auto& y : t) if (&y != x) y.unhold();
        const bool ch = x && x->listen(khz, lv, mono, utc);
        sync();
        return ch;
    }
    void unhold() { for (auto& x : t) x.unhold(); }
    std::string fileJson() const {
        std::string j = "{\"v\":2,\"bands\":[";
        bool first = true;
        for (const auto& x : t) { if (!x.any()) continue; if (!first) j += ','; j += x.fileJson(); first = false; }
        return j + "]}";
    }
    int mergeFile(const std::string& text) {
        int took = 0;
        for (size_t p = text.find("{\"v\":1,"); p != std::string::npos;) {
            const size_t q = text.find("{\"v\":1,", p + 1);
            const std::string part = text.substr(p, q == std::string::npos ? std::string::npos : q - p);
            for (auto& x : t) took += x.mergeFile(part);   // ★ each takes only its own lo/step
            p = q;
        }
        sync();
        return took;
    }
    std::string json(int64_t now) const {
        std::string j = t[2].json(now);
        std::string more;
        for (int i = 0; i < 2; ++i) if (t[i].any()) { if (!more.empty()) more += ','; more += t[i].json(now); }
        if (more.empty()) return j;
        j.pop_back();   // the closing }
        return j + ",\"more\":[" + more + "]}";
    }
};

}  // namespace vibe::tefband
