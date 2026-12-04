// vibe_wefax_clean.h — WEFAX's chart clean-up after the OTH-radar canceller (V12 b101, Stuart 12-04: "make our WEFAX
// decoder the best on the market … noise filtering too … as long as it isn't CPU intensive").
//
//   canceller (vibe_periodic_cancel.h) → the decoder's own band-pass and discriminator (decoders/radiofax.cpp) →
//   BAD-LINE REPAIR (here, on the gallery's chart).
//
// ★★ CHART MODE = BAD-LINE REPAIR (repairBadLines, below; the gallery runs it on a WEFAX chart before it is finished). Stuart
//    12-04 rejected a first form that denoised every pixel ("all it seems to do is reduce the contrast"): GOOD LINES ARE NEVER
//    TOUCHED; only lines a burst or fade ruined are replaced, from the good lines either side.
// ✗ REMOVED 12-04 (Stuart): the FM TRACKING FILTER (FmTracker) that stood between the canceller and the decoder. A scored
//    A/B on real weak charts showed no measurable benefit — Northwood 11086.5 at −2.8 dB: correlation 0.343 off / 0.348 auto,
//    speckle up 370 → 433; Pinneberg 3855: 0.684 / 0.686; forced on at 11 dB, slightly worse thin strokes. Git has it.
// ★ COST: the repair ≈ 2 passes over a finished chart.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vibe {

/** ★★★ b101 BAD-LINE REPAIR — chart mode as Stuart asked for it (12-04: "all it seems to do is reduce the contrast … the
 *  original … the text looks easier to read"). The noise on a weak chart is LINE-SHAPED: a burst or a fade hits whole scan
 *  lines. So nothing is smoothed and nothing is thresholded: GOOD LINES ARE NOT TOUCHED (bit-identical); a line is BAD when
 *  its grain (crossings of the page's mid-grey along the line) is far above the page's typical line, and a run of
 *  at most kMaxRun such lines is REPLACED by interpolating, column by column, between the nearest good lines above and below
 *  — which are in register, so isobars and text strokes run straight through it.
 *  A longer run is left alone (a real change, or a fade too long to invent). Rows marked missing in `got` (nullptr = all
 *  present) are neither judged nor used. Grey 0 … 255, row-major w × h, in place. Returns the lines repaired. */
inline int repairBadLines(uint8_t* px, uint32_t w, uint32_t h, const uint8_t* got = nullptr, int kMaxRun = 8) {
    if (w < 16 || h < 5) return 0;
    auto row = [&](uint32_t y) { return px + (size_t)y * w; };
    auto have = [&](int y) { return y >= 0 && (uint32_t)y < h && (!got || got[y]); };
    // each line's GRAIN: how often it crosses the page's own mid-grey along the line (the 10th / 90th percentile's midpoint)
    // — a noise burst flips black / white hundreds of times a line; paper, strokes and text a few dozen (Bangkok HSW64's text
    // page, 12-03: noise bands 200–270, text lines 50–100, the page's median 72)
    std::vector<uint32_t> hist(256, 0); uint64_t tot = 0;
    for (uint32_t y = 0; y < h; ++y) if (have((int)y)) { const uint8_t* r = row(y); for (uint32_t x = 0; x < w; x += 4) { hist[r[x]]++; ++tot; } }
    if (!tot) return 0;
    auto pct = [&](double q) { uint64_t acc = 0; for (int v = 0; v < 256; ++v) { acc += hist[(size_t)v]; if ((double)acc >= q * (double)tot) return v; } return 255; };
    const int mid = (pct(0.10) + pct(0.90)) / 2;
    std::vector<float> fl(h, 0.0f);
    for (uint32_t y = 0; y < h; ++y) {
        if (!have((int)y)) continue;
        const uint8_t* r = row(y); int n = 0; bool d = r[0] < mid;
        for (uint32_t x = 1; x < w; ++x) { const bool e = r[x] < mid; n += e != d; d = e; }
        fl[y] = (float)n;
    }
    std::vector<float> srt; for (uint32_t y = 0; y < h; ++y) if (have((int)y)) srt.push_back(fl[y]);
    if (srt.size() < 5) return 0;
    std::nth_element(srt.begin(), srt.begin() + srt.size() / 2, srt.end());
    const float med = srt[srt.size() / 2];
    // a BAD line: grain well over the page's typical line (2.5× its median, and at least 120 crossings — 1809 px)
    const float thr = std::max(2.5f * med, 120.0f * (float)w / 1809.0f);
    std::vector<uint8_t> bad(h, 0);
    for (uint32_t y = 0; y < h; ++y) bad[y] = have((int)y) && fl[y] > thr;
    int fixed = 0;
    for (uint32_t y = 0; y < h; ) {
        if (!bad[y]) { ++y; continue; }
        uint32_t e = y; while (e < h && bad[e]) ++e;           // the run [y, e)
        const int a = (int)y - 1, b = (int)e;                   // the good lines either side
        if ((int)(e - y) <= kMaxRun && have(a) && have(b) && !bad[(size_t)a] && !bad[(size_t)b]) {
            const uint8_t* A = row((uint32_t)a); const uint8_t* B = row((uint32_t)b);
            for (uint32_t k = y; k < e; ++k) {
                const double t = (double)((int)k - a) / (double)(b - a);
                uint8_t* R = row(k);
                for (uint32_t x = 0; x < w; ++x) R[x] = (uint8_t)std::lround((1 - t) * A[x] + t * B[x]);
                ++fixed;
            }
        }
        y = e;
    }
    return fixed;
}

} // namespace vibe
