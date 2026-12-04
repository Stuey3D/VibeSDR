// vibe_wefax_bar.h — ★★ b101 a WEAK chart's margin bar, found by INTEGRATING the whole page (Stuart 12-04: "on weak charts
// the margin/phasing bar isn't found, and the image comes out split around a dark vertical bar").
//
// ★ WHY: the finisher (vibe_wefax_finish.h, the port of the client's wefaxAlign.ts) finds a black margin strip line by line
//   — a column is "solid" when it is dark on 90 % of the lines (STRIP_SOLID). At −3 dB the noise lightens a quarter of
//   the strip's pixels and darkens a quarter of the paper's, so no column passes and the chart is saved unaligned: its
//   picture split around the bar (Guangzhou XSQ 12629.25, 12-02 / 12-03; Tokyo JMH 7795, 12-03 — the bar 2/3 across).
//   Yet the bar is plain to the eye: averaged down the page, the noise falls away (σ/√lines) and the bar stands ~90 grey
//   levels darker than the paper either side of it.
//
// ★ HOW (published methods: column-mean integration + a Hough-style search over the line slope):
//   1. Content lines (received, not flat) are summed in blocks of kBlock lines → a block's column profile (darkness).
//   2. For each candidate drift k (px per line, ±0.15 round the station's own, coarse 0.005 then fine 0.001) the blocks
//      are added, each rotated by round(k × its middle line) — the vote of every line for a vertical feature at that
//      lean. A straight dark bar is SHARPEST (steepest two edges) at the true lean.
//   3. At the best lean the strongest pair of edges 30…200 px apart is the bar candidate. It is TAKEN only when
//      everything a margin bar is holds: dark against its sides by ≥ 40 levels and ≥ 35 % of the paper's headroom;
//      darker than the page's median too; the only such feature on the line (the next is under half as strong); and
//      there in ≥ 60 % of the blocks (a bar runs the whole page — a land mass or a dark band in one part does not).
//   4. As the strip rule in wefaxAlign.ts: the seam goes down the bar's MIDDLE; a bar already across the line's end (or
//      its middle within STRIP_EDGE of it) is phased — left where it is.
//
// ★★ NEVER WORSE ON A CLEAN CHART: the finisher calls this ONLY when its own replay found nothing (no alignment, not phased).
//    A chart the client aligns is decided exactly as before (the parity test with the TypeScript holds); the gates in 3 keep
//    a chart without a bar as it was.
// ★ COST: one pass over the page (SIMD sums), then ~70 leans × blocks × W float adds (SIMD) — ~4 ms for a 1809 × 3000 chart
//   on the M5, once per saved chart, on the gallery's save (never the audio or network thread). Memory: blocks × W floats
//   (~0.7 MB for 3000 lines), freed on return.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#if defined(__ARM_NEON) && !defined(VIBE_FORCE_SCALAR)
  #include <arm_neon.h>
  #define VIBE_WB_NEON 1
#elif (defined(__x86_64__) || defined(_M_X64) || defined(__SSE2__)) && !defined(VIBE_FORCE_SCALAR)
  #include <emmintrin.h>
  #define VIBE_WB_SSE 1
#endif

namespace vibe {
namespace wefaxbar {

constexpr int kBlock = 32;            ///< content lines a block
constexpr int kMinBlocks = 5;         ///< ≥ 160 content lines before a bar is believed
constexpr int kMaxBlocks = 256;       ///< 8192 lines (the gallery's cap is far below)
constexpr int kBarMin = 30, kBarMax = 200;
constexpr double kLeanSpan = 0.15, kLeanCoarse = 0.005, kLeanFine = 0.001;
constexpr double kMinContrast = 40, kHeadroom = 0.35, kBelowMedian = 0.8, kRival = 0.5, kConsistent = 0.5;
constexpr int kStripEdge = 24;        ///< wefaxAlign.ts STRIP_EDGE
constexpr int kSide = 40, kSideGap = 6, kEdgeHalf = 3;

/** What was found. `ok` = a bar passed every gate; `phased` = it already sits across the line's end (shift stays 0). */
struct Found {
    bool ok = false, phased = false;
    int seam = 0;          ///< the bar's middle at line 0 (the shift that puts the seam at the edge)
    int at = 0, len = 0;   ///< its first column (line 0) and width
    double slant = 0;      ///< px / line, the finisher's convention (pixel x of line y is read from x + round(slant·y))
    double contrast = 0, consistent = 0, rival = 0, inside = 0, outside = 0;
    int blocks = 0;
};

namespace detail {
inline int wrap(long long a, int W) { return (int)(((a % W) + W) % W); }
inline double jsRound(double x) { const double f = std::floor(x); return (x - f >= 0.5) ? f + 1.0 : f; }

/** acc[x] += 255 − r[x] (uint16, ≤ kBlock lines so ≤ 8160). */
inline void addDark(uint16_t* acc, const uint8_t* r, int W) {
    int x = 0;
#if defined(VIBE_WB_NEON)
    const uint8x16_t ff = vdupq_n_u8(255);
    for (; x + 16 <= W; x += 16) {
        const uint8x16_t d = vsubq_u8(ff, vld1q_u8(r + x));
        vst1q_u16(acc + x, vaddw_u8(vld1q_u16(acc + x), vget_low_u8(d)));
        vst1q_u16(acc + x + 8, vaddw_u8(vld1q_u16(acc + x + 8), vget_high_u8(d)));
    }
#elif defined(VIBE_WB_SSE)
    const __m128i ff = _mm_set1_epi8((char)0xff), z = _mm_setzero_si128();
    for (; x + 16 <= W; x += 16) {
        const __m128i d = _mm_xor_si128(_mm_loadu_si128((const __m128i*)(r + x)), ff);
        __m128i* a = (__m128i*)(acc + x);
        _mm_storeu_si128(a, _mm_add_epi16(_mm_loadu_si128(a), _mm_unpacklo_epi8(d, z)));
        _mm_storeu_si128(a + 1, _mm_add_epi16(_mm_loadu_si128(a + 1), _mm_unpackhi_epi8(d, z)));
    }
#endif
    for (; x < W; x++) acc[x] = (uint16_t)(acc[x] + (255 - r[x]));
}
/** d[i] += s[i], n floats. */
inline void addF(float* d, const float* s, int n) {
    int i = 0;
#if defined(VIBE_WB_NEON)
    for (; i + 4 <= n; i += 4) vst1q_f32(d + i, vaddq_f32(vld1q_f32(d + i), vld1q_f32(s + i)));
#elif defined(VIBE_WB_SSE)
    for (; i + 4 <= n; i += 4) _mm_storeu_ps(d + i, _mm_add_ps(_mm_loadu_ps(d + i), _mm_loadu_ps(s + i)));
#endif
    for (; i < n; i++) d[i] += s[i];
}
/** A row is FLAT (no picture: a header, a tone, a black line) — std of its 8-px means under 16 (wefaxAlign.ts rowIsFlat). */
inline bool flatRow(const uint8_t* r, int W) {
    const int B = W / 8;
    if (B < 2) return true;
    double s = 0, ss = 0;
    for (int j = 0; j < B; j++) { int a = 0; for (int k = 0; k < 8; k++) a += r[j * 8 + k]; const double m = a / 8.0; s += m; ss += m * m; }
    const double m = s / B;
    return std::sqrt(std::max(0.0, ss / B - m * m)) < 16;
}
} // namespace detail

/**
 * ★ Look for a margin bar on a chart of H rows × W greys (`got[y]` = row y received; null = all were). `station` = the
 * station's own slant (the search is centred on it). Pure: `px` is only read.
 */
inline Found find(const uint8_t* px, int W, int H, const uint8_t* got, double station) {
    using namespace detail;
    Found f;
    if (!px || W < 2 * kBarMax || H < kBlock * kMinBlocks) return f;
    // 1. block profiles
    std::vector<float> blk; blk.reserve((size_t)std::min(kMaxBlocks, H / kBlock + 1) * W);
    std::vector<double> yc;
    std::vector<uint16_t> acc((size_t)W, 0);
    int n = 0; double ysum = 0;
    for (int y = 0; y < H && (int)yc.size() < kMaxBlocks; y++) {
        if (got && !got[y]) continue;
        const uint8_t* r = px + (size_t)y * W;
        if (flatRow(r, W)) continue;
        addDark(acc.data(), r, W); n++; ysum += y;
        if (n == kBlock) {
            const size_t o = blk.size(); blk.resize(o + W);
            for (int x = 0; x < W; x++) blk[o + x] = acc[x] * (1.0f / kBlock);
            yc.push_back(ysum / n);
            std::fill(acc.begin(), acc.end(), 0); n = 0; ysum = 0;
        }
    }
    const int nb = (int)yc.size();
    f.blocks = nb;
    if (nb < kMinBlocks) return f;
    std::vector<float> prof((size_t)W);
    std::vector<double> sm((size_t)W), e((size_t)W);
    auto profileAt = [&](double k) {
        std::fill(prof.begin(), prof.end(), 0.0f);
        for (int i = 0; i < nb; i++) {
            const int off = wrap((long long)jsRound(k * yc[i]), W);
            const float* b = &blk[(size_t)i * W];
            addF(prof.data(), b + off, W - off);            // prof[x] += b[(x + off) % W]
            if (off) addF(prof.data() + (W - off), b, off);
        }
        const float inv = 1.0f / nb;
        for (int x = 0; x < W; x++) prof[x] *= inv;
        double a = 0;
        for (int k2 = -2; k2 <= 2; k2++) a += prof[wrap(k2, W)];
        for (int x = 0; x < W; x++) { sm[x] = a / 5; a += prof[wrap(x + 3, W)] - prof[wrap(x - 2, W)]; }
        for (int x = 0; x < W; x++) e[x] = sm[wrap(x + kEdgeHalf, W)] - sm[wrap(x - kEdgeHalf, W)];
    };
    auto sharpness = [&]() { double up = 0, dn = 0; for (int x = 0; x < W; x++) { up = std::max(up, e[x]); dn = std::max(dn, -e[x]); } return up + dn; };
    // 2. the lean
    double bestK = station, bestS = -1, atStation = 0;
    for (int i = -(int)std::lround(kLeanSpan / kLeanCoarse); i <= (int)std::lround(kLeanSpan / kLeanCoarse); i++) {
        const double k = jsRound((station + i * kLeanCoarse) * 1000) / 1000;
        profileAt(k);
        const double s = sharpness();
        if (i == 0) atStation = s;
        if (s > bestS) { bestS = s; bestK = k; }
    }
    const double c = bestK;
    for (int i = -4; i <= 4; i++) {
        if (!i) continue;
        const double k = jsRound((c + i * kLeanFine) * 1000) / 1000;
        profileAt(k);
        const double s = sharpness();
        if (s > bestS) { bestS = s; bestK = k; }
    }
    // ★ a lean is believed only when it sharpens the bar clearly (10 %) over the station's own — else the station's
    const double k = bestS > 1.1 * atStation ? bestK : station;
    profileAt(k);
    f.slant = k;
    // 3. the bar: the strongest rising edge then falling edge kBarMin…kBarMax apart
    double bestPair = -1; int a0 = 0, b0 = 0;
    for (int b = 0; b < W; b++) {
        if (-e[b] <= 0) continue;
        for (int L = kBarMin; L <= kBarMax; L++) {
            const int a = wrap(b - L, W);
            const double s = e[a] - e[b];
            if (e[a] > 0 && s > bestPair) { bestPair = s; a0 = a; b0 = b; }
        }
    }
    if (bestPair <= 0) return f;
    const int len = wrap(b0 - a0, W);
    auto meanOf = [&](int from, int count) { double s = 0; for (int i = 0; i < count; i++) s += prof[wrap(from + i, W)]; return s / std::max(1, count); };
    const int inFrom = a0 + kEdgeHalf, inLen = std::max(1, len - 2 * kEdgeHalf);
    const double inside = meanOf(inFrom, inLen);
    const double left = meanOf(a0 - kSideGap - kSide, kSide), right = meanOf(b0 + kSideGap, kSide);
    const double outside = (left + right) / 2;
    std::vector<float> srt(prof.begin(), prof.end());
    std::nth_element(srt.begin(), srt.begin() + W / 2, srt.end());
    const double median = srt[W / 2];
    // the rival: the darkest window of the bar's width anywhere else on the line (≥ 50 px clear of it)
    double rival = 0;
    {
        double s = 0;
        for (int i = 0; i < inLen; i++) s += prof[wrap(i, W)];
        const int from = a0 - 50 - inLen, span = len + 100 + inLen;   // window starts that would touch the bar ± 50
        for (int x = 0; x < W; x++) {
            if (wrap(x - from, W) > span) rival = std::max(rival, s / inLen - median);
            s += prof[wrap(x + inLen, W)] - prof[x];
        }
    }
    // consistency down the page: the bar darker than its sides in each block (at the lean)
    int held = 0;
    const double contrast = inside - outside;
    for (int i = 0; i < nb; i++) {
        const int off = wrap((long long)jsRound(k * yc[i]), W);
        const float* bk = &blk[(size_t)i * W];
        auto bm = [&](int from, int count) { double s = 0; for (int j = 0; j < count; j++) s += bk[wrap(from + j + off, W)]; return s / count; };
        const double bi = bm(inFrom, inLen), bo = (bm(a0 - kSideGap - kSide, kSide) + bm(b0 + kSideGap, kSide)) / 2;
        if (bi - bo >= contrast / 3) held++;
    }
    f.at = a0; f.len = len; f.contrast = contrast; f.inside = inside; f.outside = outside;
    f.consistent = (double)held / nb; f.rival = rival;
    const bool ok = contrast >= kMinContrast && contrast >= kHeadroom * (255 - outside)
                 && inside - median >= kBelowMedian * contrast
                 && rival < kRival * (inside - median)
                 && f.consistent >= kConsistent;
    if (!ok) return f;
    f.ok = true;
    f.seam = wrap(a0 + len / 2, W);
    // 4. phased: across the line's end already, or its middle within kStripEdge of it
    f.phased = std::min(f.seam, W - f.seam) <= kStripEdge || a0 + len > W;
    return f;
}

} // namespace wefaxbar
} // namespace vibe
