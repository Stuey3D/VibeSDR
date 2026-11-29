// vibe_wefax_clean.h — ★★ b100 WEFAX: THE CLEAN VIEW (Stuart, 2026-11-29: "could we do non destructive despeckling on the
// wefax images or is there too much risk of accidentally erasing actual data" … then, on the comparison: "this looks really
// good actually, a despeckling and sharpness pass looks much easier to read"; but "I would rather leave it than have
// something that makes images worse").
//
// ★★★ NOTHING IS ERASED THAT IS PART OF THE CHART, BY CONSTRUCTION — three passes, each only allowed to do one safe thing:
//   1. LONE SPECKS: a dark blob (< kSpeck) is removed only if it fits in a 2×2 box AND the ring of pixels all round that box
//      is clean paper — it touches nothing, so it cannot be part of a line, a letter, a dash or another blob. Cascaded 1×1
//      then 2×2 (a 2×2 box needs a bigger clean ring, so the 1×1 pass goes first). Removed pixels become paper (245).
//   2. HAZE: the light-grey texture between the lines (the bulk of the "speckle" — measured on 22 real charts, 2026-11-29,
//      ~/VibeSDR-test-audio/wefax-despeckle) gets the 3×3 median — but ONLY on a pixel that is already light (>= kHaze), has
//      no ink (< kInk) within two pixels, and only ever LIGHTER. Ink and the pixels round it are never touched by it.
//   3. EDGES: a mild unsharp mask (amount kSharpen) only on pixels with ink within one pixel — so the strokes get crisper but
//      open paper (where it would bring the haze back) is left alone. On ink it can only darken. It tapers off in busy ground
//      (kBusyFullPct … kBusyNonePct), so a noise field is not made harsher.
//   A plain 3×3 median was tried and REJECTED: it fades and blurs thin lettering ("Sea Surface Temperature" on UberSDR's
//   chart). Filling light holes inside ink was REJECTED: it drew "o" rings.
//
// ★ NON-DESTRUCTIVE: the gallery keeps the decoded PNG; /vibeserver/gallery/file/<chart>.png?clean=1 makes the clean copy
//   now (like ?outline=1, vibe_lrpt_burn.h), nothing is stored. The viewer's CLEAN switch (off by default) asks for it.
// ★ BOUNDED: vibelrpt::burn::decodeRgb's kMaxPixels; the work is O(pixels) with integral images; one grey copy + one int32
//   integral image + two byte masks at once (a 1809 × 1500 chart: ~2.7 MB grey, ~11 MB integral).
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "vibe_lrpt_burn.h"
#include "vibe_png.h"

namespace vibe {
namespace wefaxclean {

constexpr int kSpeck = 200;    ///< darker than this counts as a speck's ink (the haze is mostly 128–240)
constexpr int kInk = 120;      ///< darker than this is ink: the haze pass keeps two pixels away from it
constexpr int kHaze = 150;     ///< the haze pass only touches pixels at least this light
constexpr float kSharpen = 1.0f;
/* ★ The sharpen TAPERS OFF in busy ground (b100 review of all 22 charts: on a pure-noise field — a start-tone band, a weak
 *  8 MHz decode — sharpening the "ink" made the noise harsher, which is worse). The share of the 7×7 round a pixel darker than
 *  kSpeck: round lettering and lines on paper 0.55–0.67 (median), round noise 0.78–1.0. Full strength up to kBusyFullPct,
 *  none from kBusyNonePct, a straight line between. Chosen on the charts' noise fields (mean neighbour difference, CLEAN ÷
 *  original): 0.60–0.85 left them ×1.02–1.11 rougher; 0.50–0.70 ×1.00–1.04, with the lettering no different to the eye. */
constexpr int kBusyFullPct = 50, kBusyNonePct = 70;
// ★ INTEGER arithmetic in the sharpen, on purpose: float there gave different pixels on ARM (fused multiply-add) and x86, and
//   the web / app live picture (src/utils/wefaxClean.ts) must be pixel-identical to this — test_wefax_clean.ts checks it.
constexpr uint8_t kPaper = 245;

/** Integral image of (v < thr): (h+1) × (w+1). */
inline void integral(const std::vector<uint8_t>& g, int w, int h, int thr, std::vector<int32_t>& I) {
    I.assign(size_t(w + 1) * size_t(h + 1), 0);
    for (int y = 0; y < h; ++y) {
        int32_t run = 0;
        const uint8_t* r = &g[size_t(y) * w];
        int32_t* o = &I[size_t(y + 1) * (w + 1) + 1];
        const int32_t* u = &I[size_t(y) * (w + 1) + 1];
        for (int x = 0; x < w; ++x) { run += r[x] < thr; o[x] = u[x] + run; }
    }
}
/** Count in rows [y, y+k) × cols [x, x+k), clipped to the image (outside = 0). */
inline int32_t boxAt(const std::vector<int32_t>& I, int w, int h, int y, int x, int k) {
    const int y0 = std::max(0, std::min(y, h)), x0 = std::max(0, std::min(x, w));
    const int y1 = std::max(0, std::min(y + k, h)), x1 = std::max(0, std::min(x + k, w));
    const size_t W = size_t(w) + 1;
    return I[y1 * W + x1] - I[y0 * W + x1] - I[y1 * W + x0] + I[y0 * W + x0];
}

/** Pass 1 for box size k: lone specks that fit k×k with a clean ring round them become paper. Returns pixels changed. */
inline size_t lone(std::vector<uint8_t>& g, int w, int h, int k) {
    std::vector<int32_t> I;
    integral(g, w, h, kSpeck, I);
    std::vector<uint8_t> hit(size_t(w) * h, 0);
    // a window anchored at (y, x): the outer (k+2) square there, the inner k square at (y+1, x+1)
    for (int y = -1; y < h; ++y)
        for (int x = -1; x < w; ++x) {
            const int32_t in = boxAt(I, w, h, y + 1, x + 1, k);
            if (in == 0 || boxAt(I, w, h, y, x, k + 2) != in) continue;
            for (int yy = y + 1; yy < std::min(h, y + 1 + k); ++yy)
                for (int xx = x + 1; xx < std::min(w, x + 1 + k); ++xx) hit[size_t(yy) * w + xx] = 1;
        }
    size_t n = 0;
    for (size_t i = 0; i < hit.size(); ++i) if (hit[i] && g[i] < kSpeck) { g[i] = kPaper; ++n; }
    return n;
}

inline uint8_t median9(uint8_t* v) { std::nth_element(v, v + 4, v + 9); return v[4]; }
inline uint8_t at(const std::vector<uint8_t>& g, int w, int h, int y, int x) {   // edge-padded
    y = std::max(0, std::min(h - 1, y)); x = std::max(0, std::min(w - 1, x));
    return g[size_t(y) * w + x];
}

/** Pass 2: the haze — light pixels with no ink within two, lightened to their 3×3 median. */
inline size_t haze(std::vector<uint8_t>& g, int w, int h) {
    std::vector<int32_t> I;
    integral(g, w, h, kInk, I);
    std::vector<uint8_t> out = g;
    size_t n = 0;
    uint8_t v[9];
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const uint8_t p = g[size_t(y) * w + x];
            if (p < kHaze || boxAt(I, w, h, y - 2, x - 2, 5) != 0) continue;
            int i = 0;
            for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) v[i++] = at(g, w, h, y + dy, x + dx);
            const uint8_t m = median9(v);
            if (m > p) { out[size_t(y) * w + x] = m; ++n; }
        }
    g.swap(out);
    return n;
}

/** Pass 3: a mild unsharp mask on pixels with ink within one (never in open paper). */
inline void edges(std::vector<uint8_t>& g, int w, int h, float amount) {
    if (amount <= 0) return;
    const int64_t a256max = (int64_t)(amount * 256.0f + 0.5f);
    std::vector<int32_t> I, B;
    integral(g, w, h, kInk, I);
    integral(g, w, h, kSpeck, B);
    std::vector<uint8_t> out = g;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (boxAt(I, w, h, y - 1, x - 1, 3) == 0) continue;
            // the 7×7's area inside the image (an edge pixel's window is clipped)
            const int ay = std::min(h, y + 4) - std::max(0, y - 3), ax = std::min(w, x + 4) - std::max(0, x - 3);
            // a = amount × clamp((NONE − busy) / (NONE − FULL)), busy = count / area — in 1/256ths, integers only
            const int64_t area = int64_t(ay) * ax, cnt = boxAt(B, w, h, y - 3, x - 3, 7);
            const int64_t num = int64_t(kBusyNonePct) * area - 100 * cnt, den = int64_t(kBusyNonePct - kBusyFullPct) * area;
            if (num <= 0) continue;
            const int64_t a256 = num >= den ? a256max : a256max * num / den;
            if (a256 <= 0) continue;
            int s = 0;
            for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) s += at(g, w, h, y + dy, x + dx);
            const int p = g[size_t(y) * w + x];
            const int64_t v = p + (a256 * (9 * p - s)) / (9 * 256);   // ★ / truncates toward zero (the TS uses Math.trunc)
            out[size_t(y) * w + x] = (uint8_t)std::max<int64_t>(0, std::min<int64_t>(255, v));
        }
    g.swap(out);
}

struct Stats { size_t specks = 0, haze = 0; };
/** All three passes, in place, on 8-bit grey. */
inline Stats clean(std::vector<uint8_t>& g, int w, int h, float sharpen = kSharpen) {
    Stats s;
    if (w <= 0 || h <= 0 || g.size() != size_t(w) * size_t(h)) return s;
    s.specks = lone(g, w, h, 1) + lone(g, w, h, 2);
    s.haze = haze(g, w, h);
    edges(g, w, h, sharpen);
    return s;
}

/** A saved chart (PNG) → its clean copy (grey PNG). "" and `err` on anything else; the input is never changed. */
inline std::string cleaned(const std::string& png, std::string& err) {
    int w = 0, h = 0;
    std::vector<uint8_t> rgb;
    err = vibelrpt::burn::decodeRgb(png, w, h, rgb);
    if (!err.empty()) return "";
    std::vector<uint8_t> g(size_t(w) * h);
    for (size_t i = 0; i < g.size(); ++i) g[i] = uint8_t((rgb[3 * i] * 77 + rgb[3 * i + 1] * 150 + rgb[3 * i + 2] * 29) >> 8);
    rgb.clear(); rgb.shrink_to_fit();
    clean(g, w, h);
    std::string out = vibe::png::encode(w, h, 1, g.data(), "VibeSDR CLEAN view: lone specks and paper haze removed, edges sharpened");
    if (out.empty()) err = "could not encode";
    return out;
}

}  // namespace wefaxclean
}  // namespace vibe
