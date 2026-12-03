// vibe_view_priming.h — when a listener's private zoom view must be PRIMED from the shared wide row.
//
// ★★★ b101 (Stuart 12-03, RX888 MkII, 64.8 MS/s locked range): "the spectrum's noise floor jumps up and down when
// tuning, I haven't seen it on other radios". Priming hands a listener the SHARED wide row until its own view emits
// again, and that row is cut from the engine's 32768-point FFT — 1977 Hz a bin at 64.8 MS/s against a 120 kHz view's
// 117 Hz. The same noise reads 10·log10(1977/117) = 12.3 dB higher in a wide bin; measured +15…+21 dB on the floor of
// the one or two frames it supplied, which the trace's fast-rise smoothing then held for half a second. ~3 dB on an
// 8 MS/s RSP (244 Hz a bin), less on an RTL — which is why it was only seen on the RX888.
//
// Every tune primed (clientRetune → clientRetuneView), and so did the zoom message that follows a tune — but a pan or a
// tune at the same span and bin count leaves ZoomSpectrum's shape alone (configure(): same decimation = sameShape, no
// rebuild, and since b98 the frame clock is kept), so the private view keeps emitting on its own cadence and there is
// no gap for the shared row to cover. Only a NEW view channel, a new SPAN (its decimation may change) or a new BIN
// COUNT (the pipeline rebuilds the zoom FFT) empties it — those still prime, so a zoom never freezes the picture.
// Header-only so vibeserver/test-spec-floor-pan.cpp holds the shim to the same rule.
#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace vibe { namespace viewprime {

/** What the private view was last configured for. 0 = never. */
struct Shape {
    double spanHz = 0;
    int    bins   = 0;
};

/** True when this (re)configuration empties the view's zoom FFT, so the shared row must cover until it refills.
 *  `rebuilt` = the view channel's pipeline was (re)created this call. Updates `last` to the new shape. */
inline bool needsPriming(Shape& last, bool rebuilt, double spanHz, int bins) {
    const bool prime = rebuilt || last.spanHz != spanHz || last.bins != bins;
    last.spanHz = spanHz;
    last.bins   = bins;
    return prime;
}

/* ★★★ b101 THE BORROWED FRAMES OF A ZOOM, LEVELLED (Stuart 12-03: "oh yes I noticed, if it can be fixed").
 *  A real zoom (new span) still primes — the private view's window empties and the shared row covers until it refills,
 *  so the picture never stops. On an RX888 those borrowed frames read +16…+26 dB on the floor (the wide FFT's 1977 Hz
 *  bins). Each borrowed frame is shifted DOWN by one constant so its noise floor meets the floor of this listener's
 *  last PRIVATE frame, both measured the same way (kFloorPct of the bins over the frequencies the two share). No private
 *  frame to compare (first open, from the full-span view where the shared row WAS the view, a new band) → the RBW ratio
 *  10·log10(sharedBin / viewBin). Never up; at most kMaxShiftDb; nothing at all where the ratio is ≤ kMinRatioDb (an RTL,
 *  where the private view hardly ever engages, keeps exactly what it had).
 *  ★ Trade-off (Stuart OK'd): a carrier in a borrowed frame draws that many dB low, for the frame or two until the
 *    private view's first frame — which ends the borrowing, and the shift with it. */
constexpr double kFloorPct    = 0.20;
constexpr double kMaxShiftDb  = 20.0;
constexpr double kMinRatioDb  = 1.5;
constexpr int    kMinOverlap  = 16;    // bins each side, or the comparison is not trusted

/** The listener's last PRIVATE frame, low → high frequency, in the wire's dB (u8 − 256; 0 = no data is skipped). */
struct OwnRow {
    std::vector<float> db;
    double centreHz = 0, spanHz = 0;
    bool   valid = false;
};

/** kFloorPct of the bins of a low→high row (`centre`, `span`) that fall in [lo, hi]; NAN if fewer than kMinOverlap. */
inline double floorIn(const float* db, int n, double centre, double span, double lo, double hi) {
    if (n <= 0 || !(span > 0)) return NAN;
    std::vector<float> v; v.reserve((size_t)n);
    const double bw = span / n, f0 = centre - span / 2 + bw / 2;
    for (int i = 0; i < n; ++i) {
        const double f = f0 + i * bw;
        if (f < lo || f > hi || db[i] <= -255.5f) continue;   // −256 = the no-data sentinel
        v.push_back(db[i]);
    }
    if ((int)v.size() < kMinOverlap) return NAN;
    const size_t k = (size_t)(kFloorPct * (double)(v.size() - 1));
    std::nth_element(v.begin(), v.begin() + (long)k, v.end());
    return v[k];
}

/** dB to take OFF one borrowed frame (low→high `db`, `n` bins over `centre`±`span`/2) cut from a shared FFT of
 *  `sharedBinHz` bins, for a listener whose last private frame is `own`. 0 = leave it alone. */
inline double borrowedShiftDb(const OwnRow& own, const float* db, int n, double centre, double span, double sharedBinHz) {
    if (n <= 0 || !(span > 0) || !(sharedBinHz > 0)) return 0.0;
    const double ratio = 10.0 * std::log10(sharedBinHz / (span / n));
    if (!(ratio > kMinRatioDb)) return 0.0;
    double shift = ratio;
    if (own.valid && !own.db.empty() && own.spanHz > 0) {
        const double lo = std::max(centre - span / 2, own.centreHz - own.spanHz / 2);
        const double hi = std::min(centre + span / 2, own.centreHz + own.spanHz / 2);
        if (hi > lo) {
            const double b = floorIn(db, n, centre, span, lo, hi);
            const double o = floorIn(own.db.data(), (int)own.db.size(), own.centreHz, own.spanHz, lo, hi);
            if (b == b && o == o) shift = b - o;
        }
    }
    return std::max(0.0, std::min(kMaxShiftDb, shift));
}

}}  // namespace vibe::viewprime
