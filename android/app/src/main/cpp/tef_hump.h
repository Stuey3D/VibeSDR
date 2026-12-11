// tef_hump.h — ★★★ THE TEF DX LOG's HUMP RULE (Stuart 12-11). A broad noise HUMP — 78.5–81.5 MHz and 66–68 MHz on the
// rig's DP-666, a smooth rise of 10–15 dB over a couple of MHz with no station in it — read as dozens of "stations":
// every channel on it sat over the 10 dBf look level with a low ultrasonic noise (80.000 MHz: 14.7 dBf, USN 13 %), and
// the noise even threw up one-off PIs that never named themselves (79.80 "DFAC", 80.25 "40AE"…). Pages of junk.
//
// Stuart: "if there is a pattern like in that image maybe it should just discard it unless one signal really sticks
// out, all those DX's appear to be locking onto a weird hump". So:
//
//  1. THE HUMP: a run of adjacent channels, all ELEVATED (≥ kRiseDb over the range's quiet floor, its 20th percentile)
//     and SMOOTH (no step between neighbours over kSmoothDb), at least kSpanKhz wide. Real stations never make one:
//     each is a ~200 kHz peak, and a band full of them reads as a saw (steps of 10–40 dB), never a smooth slope.
//     The TEF's odd lone low reading (a channel ≥ kGlitchDb under both neighbours — every few channels in the snapshot,
//     -5 dBf in the middle of a 15 dBf hump) does not break a run, nor does a pair of them.
//  2. A catch ON a hump is discarded unless it STICKS OUT: kStandOutDb over the hump around it, 200–350 kHz either side
//     (outside a real station's own ±150 kHz footprint, inside a hump's slow slope). The catch's own reading is left out
//     when the hump is found, so a station on a hump cannot hide the hump under itself.
//  3. Only outside 87.5–108 MHz (kMainLoKhz). Applied to every catch the RDS does not name: no RDS at all, or a PI with no whole PS (the noise's one-off PIs).
//     A station with a whole PS is never touched (it named itself; the hump cannot).
// Measured on the rig's live log and snapshot (12-11): of the 168 entries in 65.8–70 and 77.5–82.5 MHz, 166 are discarded
// by this rule; nothing with RDS and a PS anywhere, and nothing in 87.5–108 MHz (Radio LaB 97.1 included), is touched.
// Pure — vibeserver/test-tef-hump.cpp drives it with the rig's snapshot.
#pragma once
#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

namespace tefhump {

constexpr double kGlitchDb = 4.0;      ///< a lone reading this far under both neighbours is the tuner's glitch, not a gap (the rig: -5.8 among -0.5 / -1.1)
constexpr double kRiseDb = 4.0;        ///< ELEVATED: this far over the range's quiet floor
constexpr double kSmoothDb = 4.0;      ///< SMOOTH: no step between neighbouring channels over this (12-11 18:19: 3.0 split the
                                       ///<   OIRT hump at a 3.5 dB jitter step and four catches got through)
constexpr int    kSpanKhz = 500;       ///< a smooth elevated run this wide is a hump (a station's peak is ~200 kHz)
constexpr double kStandOutDb = 6.0;    ///< a catch on a hump must stand this far over the hump around it
constexpr int    kRingInKhz = 200, kRingOutKhz = 350;   ///< "around it": outside its own footprint, inside the hump's slope
/** ★★★ 12-11 18:30 NOT IN 87.5–108 MHz. The humps are out of band (66–68, 78.5–81.5 MHz); in the broadcast band a dense
 *  run of real stations on the 100 kHz raster can read as smooth — on the rig the 104.5–107.5 MHz cluster did, and the
 *  rule dropped 106.4 / 106.5 / 106.6 at 25–30 dBf (each with its own PI) and 106.8. There the weak path's own checks
 *  (skirt, symmetry, the hop, the lines) judge a no-RDS catch, as before. */
constexpr int    kMainLoKhz = 87500, kMainHiKhz = 108000;

/** ★ The TEF's lone low reading: `x` this far under BOTH its neighbours. Never a gap in a hump, never a channel's floor. */
inline bool loneLow(double prev, double x, double next) { return x <= std::min(prev, next) - kGlitchDb; }

inline double pct(std::vector<double> v, double p) {
    if (v.empty()) return NAN;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, (size_t)(p * (v.size() - 1) + 0.5))];
}
inline double median(std::vector<double> v) {
    if (v.empty()) return NAN;
    std::sort(v.begin(), v.end());
    const size_t n = v.size();
    return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
}

struct Verdict {
    bool onHump = false;      ///< the channel sits on a hump
    bool standsOut = false;   ///< …and its reading sticks out of it
    double bg = NAN;          ///< the hump around it (dBf)
    int loKhz = 0, hiKhz = 0; ///< the hump's edges
    bool reject() const { return onHump && !standsOut; }
    std::string why() const {
        if (!onHump) return "";
        char b[160];
        std::snprintf(b, sizeof b, "on a noise hump %.2f\xe2\x80\x93%.2f MHz (%.1f dBf around it)%s", loKhz / 1e3, hiKhz / 1e3, bg,
                      standsOut ? " \xe2\x80\x94 but it sticks out" : "");
        return b;
    }
};

/** ★ The verdict for `khz` read at `dbf`, among the range's readings `lv` (khz → dBf on one raster of `stepKhz`).
 *  `lv` may hold `khz` itself: it is left out while the hump is found. */
inline Verdict judge(const std::map<int, double>& lv, int stepKhz, int khz, double dbf) {
    Verdict v;
    if (stepKhz <= 0 || !std::isfinite(dbf)) return v;
    if (khz >= kMainLoKhz && khz <= kMainHiKhz) return v;   // ★★★ never in the broadcast band (see kMainLoKhz)
    std::vector<std::pair<int, double>> r;   // the others, in order
    r.reserve(lv.size());
    for (const auto& kv : lv) if (kv.first != khz && std::isfinite(kv.second)) r.push_back(kv);
    if (r.size() < 5) return v;
    // 1. the lone low glitches, filled from their neighbours (≤ 3 steps apart: across the catch's own gap too)
    std::vector<double> c(r.size());
    for (size_t i = 0; i < r.size(); ++i) c[i] = r[i].second;
    for (size_t i = 1; i + 1 < r.size(); ++i) {
        const double a = r[i - 1].second, b = r[i + 1].second;
        if (r[i + 1].first - r[i - 1].first <= 3 * stepKhz && loneLow(a, r[i].second, b)) c[i] = (a + b) / 2;
    }
    // …and a PAIR of them, which is what a lone low pair looks like once the catch between them is left out (12-11 18:19:
    // 66.53 0.5 · [66.56 the catch] · 66.59 0.2 among 17–19 dBf — two lows side by side, neither "lone", the hump split)
    for (size_t i = 1; i + 2 < r.size(); ++i) {
        const double a = r[i - 1].second, b = r[i + 2].second, lo = std::min(a, b) - kGlitchDb;
        if (r[i + 2].first - r[i - 1].first <= 4 * stepKhz && r[i].second <= lo && r[i + 1].second <= lo) c[i] = c[i + 1] = (a + b) / 2;
    }
    const double floor = pct(c, 0.2);
    // 2. the smooth elevated run through the catch's place (bridging the catch's own gap)
    std::vector<size_t> run, best;
    auto close = [&]() {
        if (run.empty()) return;
        const int lo = r[run.front()].first, hi = r[run.back()].first;
        if (hi - lo >= kSpanKhz && lo - stepKhz <= khz && khz <= hi + stepKhz) best = run;
        run.clear();
    };
    for (size_t i = 0; i < r.size(); ++i) {
        const bool el = c[i] >= floor + kRiseDb;
        if (el && !run.empty() && r[i].first - r[run.back()].first <= 2 * stepKhz && std::fabs(c[i] - c[run.back()]) <= kSmoothDb) run.push_back(i);
        else { close(); if (el) run.push_back(i); }
    }
    close();
    if (best.empty()) return v;
    v.onHump = true; v.loKhz = r[best.front()].first; v.hiKhz = r[best.back()].first;
    // 3. the hump around it
    std::vector<double> ring, all;
    for (size_t i : best) {
        const int d = std::abs(r[i].first - khz);
        all.push_back(c[i]);
        if (d >= kRingInKhz && d <= kRingOutKhz) ring.push_back(c[i]);
    }
    v.bg = median(ring.size() >= 3 ? ring : all);
    v.standsOut = dbf - v.bg >= kStandOutDb;
    return v;
}

}  // namespace tefhump
