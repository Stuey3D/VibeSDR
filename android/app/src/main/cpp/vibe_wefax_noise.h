// vibe_wefax_noise.h — does a finished WEFAX chart hold a PICTURE anywhere, or is it static? The gallery's noise-page gate.
//
// ★★★ WHY (Stuart, 2026-12-02): background WEFAX starts charts on weak signals (Boston NMF 6340.5 at −2…−12 dB) and on
//     interference, and many saved charts (~1.4 MB each) are pure static — vertical bars, moiré, speckle. A chart with NO
//     structure anywhere is not saved and not listed; anything with structure in ANY region (a partial chart, a fade, a
//     chart above a band of noise, a header strip) stays. Calibrated on 708 charts from Stuart's RX888 gallery
//     (2026-11-30 … 12-02) + the "almost flawless" Northwood reference — see docs/v12/CLEAN-WEFAX-SSTV.md, "The gallery's noise-page gate".
//
// ★★ WHAT IT MEASURES — LINES AND EDGES, NOT "VARIANCE". A chart is thin ink strokes (coastlines, isobars, text, grids) or
//    blobs (a satellite picture); static is texture. Correlating a line with the one above (the decoder's own test) is
//    fooled by anything PERIODIC — steady vertical bars (a 40 Hz pulsed interferer is an exact multiple of the 2 Hz line
//    rate, so its pulses land in the same columns every line), and moiré / zig-zag texture from a carrier or a data signal
//    in the passband — because those continue from line to line too. So instead, on the chart at half resolution:
//      1. per 64-row block, every COLUMN's mean is removed (steady bars and the phasing bars go), then every ROW's mean
//         (fades, noise bands, a row's level);
//      2. a LINE DETECTOR: the mean along a 33-pixel segment (66 chart pixels) through each pixel, at 12 orientations —
//         a stroke along the segment keeps its full contrast, noise averages away;
//      3. CFAR, PER BAND OF 32 ROWS: each orientation's response is scored against that band's own median and MAD (the
//         robust spread). A texture that fills the band — bars, moiré, zig-zag, the streaky row noise of a weak chart —
//         IS the band's spread, so it scores nothing; a stroke stands out of it. z = |R − median| / (1.4826 · MAD).
//      4. per 64×64 tile (128 chart pixels), the fraction of pixels with z > 4 at any orientation. The chart's score is
//         the BEST tile — structure in one region is enough.
//
// ★★★ A LAST-RESORT NET, NOT A FILTER (Stuart 2026-12-03: "I don't like the dropping"). The first gate (12-02) counted
//    z > 6 and kept at 0.008: no static page passed, but FAINT real charts scored 0.000–0.006 alongside them — Athens'
//    thin coasts, Boston's header under the radar bars, Tokyo's grid, grainy Northwood 4610 strips — and were lost (a
//    per-station history was bolted on to rescue some; it is gone). Now that the decoder no longer turns static into
//    charts (radiofax.cpp: zero-shift likeness, probation, the static tail trimmed), the gate leans to KEEPING: z > 4
//    sees the faint strokes, and kKeep sits well under the faintest chart a person kept.
//    Measured (best tile, z > 4): the 18 charts kept by eye in ~/VibeSDR-test-audio/wefax-noise-gate ≥ 0.0215 (Tokyo
//    13988.5's faint grid; every other ≥ 0.037); the 30 charts of the RX888's first night on the new decoder ≥ 0.126;
//    every chart the old gate kept in the 708-chart RX888 gallery ≥ 0.015. The 292 static pages deleted on 12-03: 236
//    still score under 0.015 and are dropped; 56 — bars that start or stop part-way, moiré with a seam — score over it
//    and would be kept. Those came from the old decoder's toneless starts, which no longer happen.
//
// ★ COST: 12 × 33 adds a half-resolution pixel — a 1809 × 1300 chart ~0.25 G adds, a 3000-line run ~0.5 G; auto-
//   vectorised, once per chart, on the decoder's thread (never the audio thread). Memory: the half-resolution chart as
//   floats (W/2 × H/2 × 4 bytes: 2.7 MB for a 3000-line run) + one band — the finisher's buffer is already freed.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vibe {
namespace wefaxnoise {

constexpr int    kHalfSeg   = 16;     // segment = 2·16 + 1 half-resolution pixels
constexpr int    kAngles    = 12;     // orientations, 15° apart
constexpr int    kBand      = 32;     // rows (half resolution) a CFAR band
constexpr int    kColBlock  = 64;     // rows (half resolution) a column-mean block
constexpr int    kTile      = 64;     // tile edge (half resolution) = 128 chart pixels
constexpr double kZ         = 4.0;    // a pixel this far out of its band's spread is a stroke (faint ones too; 12-03)
constexpr double kKeep      = 0.015;  // best tile's stroke fraction at or above which the chart is KEPT (faintest kept chart 0.0215)
constexpr int    kMinRows   = 32;     // a chart under 64 lines is not judged (kept)

struct Score {
    double best = 0;      ///< the best tile's fraction of stroke pixels (0 … 1)
    int    bestX = 0, bestY = 0;   ///< where (chart pixels, the tile's top-left)
    int    tiles = 0;     ///< tiles measured
    int    strong = 0;    ///< tiles at or over kKeep
    bool   measured = false;       ///< false: too small to judge (kept)
    bool keep() const { return !measured || best >= kKeep; }
};

namespace detail {
/** The median of v (v is reordered). */
inline float median(std::vector<float>& v) {
    const size_t m = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + (std::ptrdiff_t)m, v.end());
    return v[m];
}
}  // namespace detail

/** Score a FINISHED chart (grey 0 black … 255 white, W × H, row-major) — what the gallery would save. */
inline Score structure(const uint8_t* px, int W, int H) {
    Score s;
    const int w = W / 2, h = H / 2;
    if (!px || w < kTile || h < kMinRows) return s;
    s.measured = true;
    // ── half resolution (2 × 2 means), then per-block column means and per-row means removed ──
    std::vector<float> a((size_t)w * h);
    for (int y = 0; y < h; y++) {
        const uint8_t* r0 = px + (size_t)(2 * y) * W;
        const uint8_t* r1 = r0 + W;
        float* o = a.data() + (size_t)y * w;
        for (int x = 0; x < w; x++) o[x] = (float)(r0[2 * x] + r0[2 * x + 1] + r1[2 * x] + r1[2 * x + 1]) * (1.0f / 1020.0f);
    }
    std::vector<float> cm((size_t)w);
    for (int y0 = 0; y0 < h; y0 += kColBlock) {
        const int y1 = std::min(h, y0 + kColBlock);
        std::fill(cm.begin(), cm.end(), 0.0f);
        for (int y = y0; y < y1; y++) { const float* r = a.data() + (size_t)y * w; for (int x = 0; x < w; x++) cm[x] += r[x]; }
        const float inv = 1.0f / (float)(y1 - y0);
        for (int y = y0; y < y1; y++) { float* r = a.data() + (size_t)y * w; for (int x = 0; x < w; x++) r[x] -= cm[x] * inv; }
    }
    for (int y = 0; y < h; y++) {
        float* r = a.data() + (size_t)y * w;
        double m = 0; for (int x = 0; x < w; x++) m += r[x];
        const float mf = (float)(m / w);
        for (int x = 0; x < w; x++) r[x] -= mf;
    }
    // ── the segment offsets per orientation ──
    int dy[kAngles][2 * kHalfSeg + 1], dx[kAngles][2 * kHalfSeg + 1];
    for (int i = 0; i < kAngles; i++) {
        const double th = 3.14159265358979323846 * i / kAngles;
        for (int k = -kHalfSeg; k <= kHalfSeg; k++) {
            // lround (half away from zero) — the thresholds were calibrated on this code, not the Python prototype
            dy[i][k + kHalfSeg] = (int)std::lround(k * std::sin(th));
            dx[i][k + kHalfSeg] = (int)std::lround(k * std::cos(th));
        }
    }
    // ── per band: responses, the band's CFAR, the max z per pixel; tiles counted as bands complete ──
    // ★ tile rows every kTile rows; the chart's last rows, if they would make a short tile, get a FULL one ending at the
    //   bottom (overlapping the one above) — a short tile's fraction is noisy. A chart under kTile rows is one tile row.
    const int tilesX = w / kTile;
    std::vector<int> tStart;
    for (int y = 0; y + kTile <= h; y += kTile) tStart.push_back(y);
    if (h < kTile) tStart.push_back(0);
    else if (h % kTile >= kMinRows / 2) tStart.push_back(h - kTile);
    const int tileRows = (int)tStart.size();
    const int tileH = std::min(kTile, h);
    std::vector<uint32_t> hits((size_t)tilesX * (size_t)tileRows, 0);
    std::vector<float> acc, zmax, tmp;
    const float invLen = 1.0f / (float)(2 * kHalfSeg + 1);
    for (int b0 = 0; b0 < h; b0 += kBand) {
        const int b1 = std::min(h, b0 + kBand), bh = b1 - b0;
        const size_t n = (size_t)bh * w;
        zmax.assign(n, 0.0f);
        for (int i = 0; i < kAngles; i++) {
            acc.assign(n, 0.0f);
            for (int k = 0; k < 2 * kHalfSeg + 1; k++) {
                const int ddy = dy[i][k], ddx = ((dx[i][k] % w) + w) % w;
                for (int y = b0; y < b1; y++) {
                    const int sy = y + ddy;
                    if (sy < 0 || sy >= h) continue;           // beyond the chart: zero (the chart is mean-removed)
                    const float* src = a.data() + (size_t)sy * w;
                    float* o = acc.data() + (size_t)(y - b0) * w;
                    // o[x] += src[(x + ddx) mod w] — two runs, each a straight vectorisable loop
                    const int run = w - ddx;
                    for (int x = 0; x < run; x++) o[x] += src[x + ddx];
                    for (int x = run; x < w; x++) o[x] += src[x + ddx - w];
                }
            }
            for (size_t j = 0; j < n; j++) acc[j] *= invLen;
            tmp.assign(acc.begin(), acc.end());
            const float med = detail::median(tmp);
            for (size_t j = 0; j < n; j++) tmp[j] = std::fabs(acc[j] - med);
            const float mad = detail::median(tmp) * 1.4826f + 1e-6f;
            const float inv = 1.0f / mad;
            for (size_t j = 0; j < n; j++) { const float z = std::fabs(acc[j] - med) * inv; if (z > zmax[j]) zmax[j] = z; }
        }
        for (int y = b0; y < b1; y++) {
            const float* zr = zmax.data() + (size_t)(y - b0) * w;
            for (int ty = 0; ty < tileRows; ty++) {
                if (y < tStart[ty] || y >= tStart[ty] + tileH) continue;
                for (int tx = 0; tx < tilesX; tx++) {
                    uint32_t c = 0;
                    for (int x = tx * kTile; x < (tx + 1) * kTile; x++) c += zr[x] > (float)kZ;
                    hits[(size_t)ty * tilesX + tx] += c;
                }
            }
        }
    }
    for (int ty = 0; ty < tileRows; ty++) {
        for (int tx = 0; tx < tilesX; tx++) {
            const double f = (double)hits[(size_t)ty * tilesX + tx] / (double)(tileH * kTile);
            s.tiles++;
            if (f >= kKeep) s.strong++;
            if (f > s.best) { s.best = f; s.bestX = tx * kTile * 2; s.bestY = tStart[ty] * 2; }
        }
    }
    if (s.tiles == 0) s.measured = false;
    return s;
}

}  // namespace wefaxnoise
}  // namespace vibe
