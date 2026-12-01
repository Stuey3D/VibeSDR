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
#include <climits>
#include <cstdlib>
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

// ════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════
// ★★ b101 STRONG CLEAN — ✗ EXPERIMENTAL, NOT WIRED to any key, URL or download (12-01, second attempt: TEXT-AWARE).
//   Text lines (textMask), thin chains, faint rules and broken lines between kept ink are now protected: Northwood's title
//   (…-124808-…-33b5) loses 0 ink pixels and the 92d3 coast that was eaten is kept. But (a) a 6-pixel faint stub beside that
//   coast still goes, and (b) the protections leave little to remove: 0.3–0.4 % of the ink on the streaky charts (ea0f,
//   b800, bc14, 3147), hardly visible — a one-row streak of dashes IS a broken thin line by every local measure. Held back
//   (Stuart: "I would rather leave it than have something that makes images worse"). greyStreaks (S2) is not run at all: it
//   lightened faint drawn rules (92d3's box). Comparisons: the 12-01 report (scratchpad wefax-strong/).
// ★★ b101 STRONG CLEAN (Stuart 12-01: "a stronger clean would be good"). The gentle passes above take only lone specks; the
//   noise a listener SEES on an HF chart is (a) short dark DASHES smeared along a scan line by an impulse / QRM burst —
//   bands of them a few rows tall — with small blobs among them, and (b) faint grey STREAKS: a scan line (or a long part of
//   one) greyer than the lines above and below. Two more passes, run BEFORE the gentle three, each bounded so that chart
//   detail cannot be taken:
//   S1. FLAT MARKS IN A CROWD: an ink component (8-connected, darker than kSpeck) that is FLAT — at most 2 rows tall (3
//       rows only when at least kFlat3MinW wide) and at most kFlatMaxW wide — is removed ONLY when at least kCrowd other
//       flat marks start within ±kCrowdRows rows and ±kCrowdCols columns of it (a noise band), and NOT when it is one of
//       three evenly spaced, equal marks along its row (a drawn dashed or dotted line). Anything touching a line, a letter
//       or a bigger blob is part of THAT component, so it is not flat: lettering (taller than 3 rows), isobars, coasts and
//       long grid lines (wider than kFlatMaxW) cannot be taken; a lone hyphen or "=" in text has no crowd round it. The
//       removed pixels become the paper above and below them (the mean of the first pixel outside the mark up and down,
//       both lighter than kSpeck — never ink).
//   S2. GREY STREAKS: a run of at least kRidgeRun pixels along one row (gaps ≤ kRidgeGap) that are grey (>= kInk — ink is
//       never touched) and at least kRidge darker than the rows above AND below (a 1- or 2-row ridge) → the mean of those
//       rows. A thin line that is part of the chart is ink-dark, or not that flat for that long.
//   Then the gentle three tidy what is left.
// ★ BOUNDED: one byte of marks per pixel, a copy for S2, a 7-row ring of prefix counts, the flood capped at the biggest flat
//   mark (kFlatMaxW × 3). O(pixels). Integers only — src/utils/wefaxClean.ts is pixel-identical (test_wefax_clean.ts).
// ════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════
constexpr int kMark = 160;         ///< a mark's core is darker than this (its grey halo, up to kSpeck, goes with it)
constexpr int kFlatMaxH = 12;      ///< a noise mark is at most this tall (a clump of smears chained corner to corner) …
constexpr int kFlatMaxW = 48;      ///< … and this wide (grid lines and isobar tops are far longer) …
constexpr int kFlatMaxRun = 4;     ///< … and no column of it is darker for more than this many rows running: it is made of
                                   ///<   horizontal smears. A letter's or a digit's upright, a steep line, are longer.
constexpr int kCrowd = 8;          ///< other flat marks needed round one before it goes (a noise band, not a lone hyphen)
constexpr int kCrowdRows = 2, kCrowdCols = 96;
/** ★ A LINE IS NOT A CROWD: a thin line that decoded broken (a grid line, a box, a faint coast) is a row of flat pieces
 *  crowding each other. Any row of the mark where a 3-row strip has ink in at least kLinePct % of the columns from
 *  kLineReach before the mark to kLineReach after it is a line, and the mark stays. Measured 12-01 on real charts: drawn
 *  lines 74–90 %, the densest noise band 26–57 %. */
constexpr int kLinePct = 70, kLineReach = 48;
/** ★ … and a FAINT or dotted line (92d3's box rule, uber2's table, 12-01): the 3-row strip inked over ≥ kLineFaintPct %
 *  of ±kLineFaintReach columns AND ≥ kLineContrast × the strips kLineSide rows above and below it. A noise band is
 *  thicker than three rows, so its neighbouring strips are inked too. (A one-row streak on clean paper looks just like a
 *  dotted line and stays: the price.) */
constexpr int kLineFaintPct = 25, kLineFaintReach = 96, kLineContrast = 3, kLineSide = 3;
/** ★ NOR IS A PIECE OF A LETTER: a mark within kNearKeep pixels of ink that stays (a letter, a line, a bigger blob) stays —
 *  thin lettering decodes in pieces ("E"'s foot a pixel off its upright, a broken coast), and those pieces sit right
 *  beside their letter or line. Noise right against a line stays too: that is the price, and the gentle passes' rule. */
constexpr int kNearKeep = 2;
/** ★ NOR IS WEAK LETTERING: thin type decodes as pieces of ink with GREY between them (an "e"'s bowl, an "A"'s bar — seen
 *  on Northwood's title, 12-01). A mark joined to ink that stays through grey (darker than kSpeck) within kBridge pixels
 *  stays. A noise blob greyed onto a line stays too — the price, again. */
constexpr int kBridge = 3;
constexpr int kRidge = 24;         ///< a grey streak is at least this much darker than the rows either side
constexpr int kRidgeRun = 32;      ///< … for at least this many pixels along its row
constexpr int kRidgeGap = 2;       ///< gaps up to this long inside a streak's run
/** Rows of context a STRONG-cleaned row depends on, either side (S1 ≤ 10, S2 ≤ 2, then the gentle passes ≤ 16). */
constexpr int kStrongMargin = 32;

enum : uint8_t { kmInk = 1, kmSeen = 2, kmKeep = 4, kmFlat = 8, kmSeed = 16, kmTmp = 32, kmGo = 64, kmGrey = 128 };
constexpr uint8_t kmAnchor = kmSeen;   ///< (kmSeen is free after the labelling: re-used as "joined to ink that stays")

/** Floods the component at (sx, sy) over kmInk into px (marking kmSeen); false as soon as it cannot be flat. */
inline bool floodFlat(std::vector<uint8_t>& m, int w, int h, int sx, int sy, std::vector<int32_t>& px) {
    px.clear();
    int x0 = sx, x1 = sx, y0 = sy, y1 = sy;
    const size_t cap = size_t(kFlatMaxW) * kFlatMaxH;
    px.push_back(sy * w + sx); m[size_t(sy) * w + sx] |= kmSeen;
    for (size_t head = 0; head < px.size(); ++head) {
        const int i = px[head], y = i / w, x = i - y * w;
        for (int dy = -1; dy <= 1; ++dy) {
            const int yy = y + dy;
            if (yy < 0 || yy >= h) continue;
            for (int dx = -1; dx <= 1; ++dx) {
                const int xx = x + dx;
                if (xx < 0 || xx >= w) continue;
                const size_t j = size_t(yy) * w + xx;
                const uint8_t f = m[j];
                if (!(f & kmInk) || (f & kmSeen && !(f & kmKeep))) continue;
                if (f & kmKeep) return false;                    // joined to something already known not to be flat
                m[j] |= kmSeen; px.push_back(int32_t(j));
                x0 = std::min(x0, xx); x1 = std::max(x1, xx); y0 = std::min(y0, yy); y1 = std::max(y1, yy);
                if (y1 - y0 + 1 > kFlatMaxH || x1 - x0 + 1 > kFlatMaxW || px.size() > cap) return false;
            }
        }
    }
    // the longest vertical run inside it (from each pixel that starts one)
    for (int32_t i : px) {
        const int y = i / w;
        if (y > 0 && (m[size_t(i) - w] & kmInk)) continue;
        int run = 1;
        while (y + run < h && (m[size_t(i) + size_t(run) * w] & kmInk)) if (++run > kFlatMaxRun) return false;
    }
    return true;
}

/* ★★ TEXT LINES (Stuart 12-01: the strong clean must not touch lettering). Weak type decodes as PIECES — an "e" in two, an
 *  "A" without its bar — and a line of text is as crowded as a noise band, so neither a piece's shape nor its crowd tells
 *  them apart. What does: lettering stands on a BASELINE under a CAP / x-HEIGHT. The pieces at kSpeck (grey joins most of a
 *  letter) that are letter-sized (kTxtMinH…kTxtMaxH tall, ≤ kTxtMaxW wide, ≥ kTxtMinArea pixels) and whose neighbour along
 *  the line — at most a letter's height away — shares its top (±kTxtTop) or its bottom (±kTxtBot) with a similar height
 *  are linked; kTxtChain or more linked pieces are a TEXT LINE. Every piece of it (box + kTxtPad) and the space between
 *  linked pairs is protected. Turned-round text (Pinneberg's schedule is sent on its side) is the same with x and y
 *  swapped. A noise band's blobs have no common top or bottom; the few that line up by chance are only left alone.
 *  BOUNDED: one byte per pixel and ≤ w·h / kTxtPieceDiv pieces (more than that — a pure noise field — S1 is skipped). */
constexpr int kTxtMinH = 3, kTxtMaxH = 40, kTxtMaxW = 40, kTxtMinArea = 6;
constexpr int kTxtLineTall = 2;  ///< a text group's box at most this many letters tall is one line
constexpr int kTxtGapPlus = 4;   ///< neighbours along a line at most a letter's height + this apart
constexpr int kTxtTop = 1, kTxtBot = 2, kTxtChain = 3, kTxtPad = 5, kTxtPieceDiv = 24;

struct TxtPiece { int32_t x0, y0, x1, y1; };

inline int32_t ufFind(std::vector<int32_t>& p, int32_t a) { while (p[size_t(a)] != a) { p[size_t(a)] = p[size_t(p[size_t(a)])]; a = p[size_t(a)]; } return a; }

/** Links pieces along a line: `lead(i)` = the edge that lines letters up (top or bottom), `pos0/pos1` = start/end along the
 *  line, `size` = a letter's height across it. Calls link(i, j) for each neighbour pair. Sorted keys, binary search: O(n log n). */
template <class Lead, class P0, class P1, class Sz, class Link>
inline void txtPairs(const std::vector<TxtPiece>& P, int tol, Lead lead, P0 pos0, P1 pos1, Sz size, Link link) {
    std::vector<int32_t> ord(P.size());
    for (size_t i = 0; i < P.size(); ++i) ord[i] = int32_t(i);
    auto key = [&](int32_t i) { return (int64_t(lead(P[size_t(i)])) << 32) | uint32_t(pos0(P[size_t(i)])); };
    std::sort(ord.begin(), ord.end(), [&](int32_t a, int32_t b) { const int64_t ka = key(a), kb = key(b); return ka != kb ? ka < kb : a < b; });
    for (size_t i = 0; i < P.size(); ++i) {
        const TxtPiece& A = P[i];
        const int sa = size(A), e = pos1(A);
        for (int L = lead(A) - tol; L <= lead(A) + tol; ++L) {
            const int64_t lo = (int64_t(L) << 32) | uint32_t(std::max(0, e - 1));
            auto it = std::lower_bound(ord.begin(), ord.end(), lo, [&](int32_t a, int64_t k) { return key(a) < k; });
            for (; it != ord.end(); ++it) {
                const TxtPiece& B = P[size_t(*it)];
                if (lead(B) != L || pos0(B) > e + 1 + kTxtMaxH + kTxtGapPlus) break;
                const int sb = size(B);
                if (size_t(*it) == i || pos0(B) > e + 1 + std::max(sa, sb) + kTxtGapPlus) continue;
                if (2 * sa > 5 * sb || 2 * sb > 5 * sa) continue;          // heights within 2.5×
                link(int32_t(i), *it);
            }
        }
    }
}

/** The protected-text mask (1 = lettering, leave it), or EMPTY if the chart is too busy to judge (then S1 does nothing). */
inline std::vector<uint8_t> textMask(const std::vector<uint8_t>& g, int w, int h) {
    std::vector<uint8_t> t(size_t(w) * h);
    for (size_t i = 0; i < t.size(); ++i) t[i] = g[i] < kSpeck ? 1 : 0;           // 1 ink · 2 seen · 4 too big
    std::vector<TxtPiece> P;
    const size_t cap = size_t(w) * size_t(h) / kTxtPieceDiv + 16;
    std::vector<int32_t> px;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i0 = size_t(y) * w + x;
            if (t[i0] != 1) continue;
            px.clear(); px.push_back(int32_t(i0)); t[i0] |= 2;
            int x0 = x, x1 = x, y1 = y;
            bool big = false;
            for (size_t hd = 0; hd < px.size() && !big; ++hd) {
                const int k = px[hd], ky = k / w, kx = k - ky * w;
                for (int dy = -1; dy <= 1 && !big; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                    const int yy = ky + dy, xx = kx + dx;
                    if (yy < 0 || yy >= h || xx < 0 || xx >= w) continue;
                    const size_t j = size_t(yy) * w + xx;
                    if (!(t[j] & 1) || (t[j] & 2 && !(t[j] & 4))) continue;
                    if (t[j] & 4) { big = true; break; }
                    t[j] |= 2; px.push_back(int32_t(j));
                    x0 = std::min(x0, xx); x1 = std::max(x1, xx); y1 = std::max(y1, yy);
                    if (y1 - y + 1 > kTxtMaxH || x1 - x0 + 1 > kTxtMaxW) { big = true; break; }
                }
            }
            if (big) { for (int32_t j : px) t[size_t(j)] |= 4; continue; }
            const int ph = y1 - y + 1;
            if (ph < kTxtMinH || int(px.size()) < kTxtMinArea) continue;
            if (P.size() >= cap) return {};
            P.push_back({x0, y, x1, y1});
        }
    std::fill(t.begin(), t.end(), 0);
    const int32_t n = int32_t(P.size());
    std::vector<int32_t> uf(static_cast<size_t>(n), 0), cnt(static_cast<size_t>(n), 0);
    for (int32_t i = 0; i < n; ++i) uf[size_t(i)] = i;
    auto uni = [&](int32_t a, int32_t b) { a = ufFind(uf, a); b = ufFind(uf, b); if (a != b) uf[size_t(std::max(a, b))] = std::min(a, b); };
    auto H = [](const TxtPiece& p) { return p.y1 - p.y0 + 1; };
    auto Wd = [](const TxtPiece& p) { return p.x1 - p.x0 + 1; };
    auto top = [](const TxtPiece& p) { return p.y0; }; auto bot = [](const TxtPiece& p) { return p.y1; };
    auto lft = [](const TxtPiece& p) { return p.x0; }; auto rgt = [](const TxtPiece& p) { return p.x1; };
    auto each = [&](auto link) {
        txtPairs(P, kTxtTop, top, lft, rgt, H, link);   // along a row, same top
        txtPairs(P, kTxtBot, bot, lft, rgt, H, link);   // along a row, same baseline
        txtPairs(P, kTxtTop, lft, top, bot, Wd, link);  // turned-round text: same left edge …
        txtPairs(P, kTxtBot, rgt, top, bot, Wd, link);  // … or same right edge
    };
    each([&](int32_t a, int32_t b) { uni(a, b); });
    for (int32_t i = 0; i < n; ++i) ++cnt[size_t(ufFind(uf, i))];
    auto paint = [&](int x0, int y0, int x1, int y1) {
        x0 = std::max(0, x0 - kTxtPad); y0 = std::max(0, y0 - kTxtPad); x1 = std::min(w - 1, x1 + kTxtPad); y1 = std::min(h - 1, y1 + kTxtPad);
        for (int y = y0; y <= y1; ++y) std::fill(&t[size_t(y) * w + x0], &t[size_t(y) * w + x1] + 1, uint8_t(1));
    };
    // ★ a whole text LINE (its pieces' box, one letter further at each end — the weak letter that decoded too faint to
    //   be a piece: "DEC"'s C on Northwood's title, 12-01) when the box is one line: no taller than kTxtLineTall letters
    std::vector<TxtPiece> box(size_t(n), TxtPiece{INT32_MAX, INT32_MAX, -1, -1});
    std::vector<int32_t> mh(size_t(n), 0), mw(size_t(n), 0);
    for (int32_t i = 0; i < n; ++i) {
        const int32_t r = ufFind(uf, i);
        if (cnt[size_t(r)] < kTxtChain) continue;
        TxtPiece& B = box[size_t(r)]; const TxtPiece& A = P[size_t(i)];
        B.x0 = std::min(B.x0, A.x0); B.y0 = std::min(B.y0, A.y0); B.x1 = std::max(B.x1, A.x1); B.y1 = std::max(B.y1, A.y1);
        mh[size_t(r)] = std::max(mh[size_t(r)], H(A)); mw[size_t(r)] = std::max(mw[size_t(r)], Wd(A));
    }
    for (int32_t r = 0; r < n; ++r) {
        const TxtPiece& B = box[size_t(r)];
        if (B.x1 < 0) continue;
        const int bw = B.x1 - B.x0 + 1, bh = B.y1 - B.y0 + 1;
        if (bw >= bh && bh <= kTxtLineTall * mh[size_t(r)]) paint(B.x0 - mh[size_t(r)], B.y0, B.x1 + mh[size_t(r)], B.y1);
        else if (bh > bw && bw <= kTxtLineTall * mw[size_t(r)]) paint(B.x0, B.y0 - mw[size_t(r)], B.x1, B.y1 + mw[size_t(r)]);
    }
    each([&](int32_t a, int32_t b) {
        if (cnt[size_t(ufFind(uf, a))] < kTxtChain) return;
        const TxtPiece &A = P[size_t(a)], &B = P[size_t(b)];
        paint(std::min(A.x0, B.x0), std::min(A.y0, B.y0), std::max(A.x1, B.x1), std::max(A.y1, B.y1));
    });
    return t;
}

/** Is the mark whose row-y run holds x one of three evenly spaced, equal runs along row y (a drawn dashed / dotted line)? */
inline bool dashedLine(const std::vector<uint8_t>& m, int w, int y, int x) {
    const uint8_t* r = &m[size_t(y) * w];
    auto ink = [&](int c) { return c >= 0 && c < w && (r[c] & kmInk); };
    int a = x, b = x;
    while (ink(a - 1)) --a;
    while (ink(b + 1)) ++b;
    // up to two runs either side, within reach (kCrowdCols): s[k] = start, e[k] = end (inclusive), index 2 = this one
    int s[5], e[5]; bool have[5] = {false, false, true, false, false};
    s[2] = a; e[2] = b;
    for (int k = 3, c = b + 1; k <= 4; ++k) {
        while (c < w && c <= b + kCrowdCols && !ink(c)) ++c;
        if (c >= w || c > b + kCrowdCols) break;
        s[k] = c; while (ink(c + 1)) ++c; e[k] = c; have[k] = true; ++c;
    }
    for (int k = 1, c = a - 1; k >= 0; --k) {
        while (c >= 0 && c >= a - kCrowdCols && !ink(c)) --c;
        if (c < 0 || c < a - kCrowdCols) break;
        e[k] = c; while (ink(c - 1)) --c; s[k] = c; have[k] = true; --c;
    }
    for (int t = 0; t <= 2; ++t) {                                 // the triples (t, t+1, t+2) that hold index 2
        if (!have[t] || !have[t + 1] || !have[t + 2]) continue;
        const int l0 = e[t] - s[t], l1 = e[t + 1] - s[t + 1], l2 = e[t + 2] - s[t + 2];
        const int g0 = s[t + 1] - e[t], g1 = s[t + 2] - e[t + 1];
        if (std::abs(l0 - l1) <= 1 && std::abs(l1 - l2) <= 1 && std::abs(l0 - l2) <= 1 && std::abs(g0 - g1) <= 1 && g0 >= 3) return true;
    }
    return false;
}

/* ★★ A CHAIN IS ONE THING, NOT A CROWD (the 92d3 coast, 12-01): a thin coast or line that decoded broken is a chain of flat
 *  pieces joined by GREY (< kLinkGrey), and its pieces crowd each other. Pieces joined through grey (not through ink that
 *  stays) count as ONE group: the crowd is the number of OTHER groups with a mark starting within the window. A noise band
 *  is many separate groups; a broken coast on clean paper is one. Flooded inside the window only (bounded). */
constexpr int kLinkGrey = 200;
constexpr int kCrowdGroups = 4;
/** ★ A BROKEN LINE BETWEEN TWO LINES (the 92d3 isobar out of its "1020" label, 12-01): a mark at least kBridgeMinW wide
 *  with ink that stays within kBridgeReach columns (±kBridgeRows rows) beyond BOTH of its ends stays. */
constexpr int kBridgeMinW = 12, kBridgeReach = 10, kBridgeRows = 4;
/** ★ A THIN CHAIN IS A LINE (the 92d3 coasts, 12-01): if the mark's own group (flat pieces ≤ kLinkGap apart, and grey)
 *  reaches kChainLen pixels and holds at most kChainThick flat-ink pixels per pixel of that length, it is a broken line,
 *  not a band, and stays. A single-row streak looks the same and stays too: the price. */
constexpr int kChainLen = 16, kChainThick = 3;
constexpr int kGroupMinInk = 4;    ///< a group counts towards a crowd only with this much ink
constexpr int kLinkGap = 2;        ///< flat pieces this close (any paper between) are one chain too
/** The other groups round a mark: seeds within ±kCrowdRows rows of its top and ±kCrowdCols columns, grouped by flood over
 *  flat ink and loose grey inside rows [y0 − kCrowdRows − kFlatMaxH, y1 + kCrowdRows + kFlatMaxH]. */
inline int crowdGroups(const std::vector<uint8_t>& g, const std::vector<uint8_t>& m, int w, int h,
                       int x0, int y0, int x1, int y1, int32_t self) {
    const int wx0 = std::max(0, x0 - kCrowdCols), wx1 = std::min(w - 1, x1 + kCrowdCols);
    const int wy0 = std::max(0, y0 - kCrowdRows - kFlatMaxH), wy1 = std::min(h - 1, y1 + kCrowdRows + kFlatMaxH);
    const int WW = wx1 - wx0 + 1, WH = wy1 - wy0 + 1;
    thread_local std::vector<int32_t> lab, q;
    lab.assign(size_t(WW) * WH, 0);
    auto open = [&](int x, int y) {                                // joins a group: flat ink, or grey that is not ink that stays
        const size_t i = size_t(y) * w + x;
        if (m[i] & kmFlat) return true;
        return !(m[i] & (kmInk | kmAnchor)) && g[i] < kLinkGrey;
    };
    int groups = 0, mine = 0;
    int inkN = 0;
    auto flood = [&](int sx, int sy) {
        const int id = ++groups;
        inkN = 0;
        q.clear(); q.push_back((sy - wy0) * WW + (sx - wx0)); lab[size_t(q[0])] = id;
        for (size_t hd = 0; hd < q.size(); ++hd) {
            const int k = q[hd], ly = k / WW, lx = k - ly * WW;
            for (int dy = -kLinkGap; dy <= kLinkGap; ++dy) for (int dx = -kLinkGap; dx <= kLinkGap; ++dx) {
                const int yy = ly + dy, xx = lx + dx;
                if (yy < 0 || yy >= WH || xx < 0 || xx >= WW) continue;
                const int j = yy * WW + xx;
                if (lab[size_t(j)]) continue;
                const bool near = dx >= -1 && dx <= 1 && dy >= -1 && dy <= 1;
                if (near ? !open(xx + wx0, yy + wy0) : !(m[size_t(yy + wy0) * w + xx + wx0] & kmFlat)) continue;
                lab[size_t(j)] = id; q.push_back(j);
            }
        }
        for (int k : q) { const int ly = k / WW, lx = k - ly * WW; inkN += (m[size_t(ly + wy0) * w + lx + wx0] & kmFlat) ? 1 : 0; }
        return id;
    };
    { const int sy = self / w, sx = self - sy * w; mine = flood(sx, sy); }
    {   // ★ A THIN CHAIN IS A LINE: its own group long (≥ kChainLen) and thin (flat ink ≤ kChainThick per pixel of length)
        int gx0 = WW, gx1 = -1, gy0 = WH, gy1 = -1;
        for (int k : q) { const int ly = k / WW, lx = k - ly * WW; gx0 = std::min(gx0, lx); gx1 = std::max(gx1, lx); gy0 = std::min(gy0, ly); gy1 = std::max(gy1, ly); }
        const int ext = std::max(gx1 - gx0 + 1, gy1 - gy0 + 1);
        if (ext >= kChainLen && inkN <= kChainThick * ext) return -1;
    }
    int others = 0;
    for (int y = std::max(0, y0 - kCrowdRows); y <= std::min(h - 1, y0 + kCrowdRows); ++y)
        for (int x = wx0; x <= wx1; ++x) {
            if (!(m[size_t(y) * w + x] & kmSeed)) continue;
            const size_t li = size_t(y - wy0) * WW + (x - wx0);
            if (lab[li] == mine) continue;
            if (lab[li]) continue;                                 // a group already counted
            flood(x, y); if (inkN >= kGroupMinInk) ++others;   // lone specks are the gentle pass's business
        }
    return others;
}

/** S1: flat marks in a crowd → paper. Returns pixels changed. */
inline size_t flatMarks(std::vector<uint8_t>& g, int w, int h) {
    const std::vector<uint8_t> prot = textMask(g, w, h);
    if (prot.empty()) return 0;                                    // too busy to tell lettering from noise: leave it
    std::vector<uint8_t> m(size_t(w) * h);
    for (size_t i = 0; i < m.size(); ++i) m[i] = g[i] < kMark ? kmInk : 0;
    std::vector<int32_t> px;
    px.reserve(size_t(kFlatMaxW) * kFlatMaxH + 16);
    // 1. every component, once, from its first pixel in raster order: flat (kmFlat, a kmSeed at that first pixel) or kept
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * w + x;
            if (!(m[i] & kmInk) || (m[i] & kmSeen)) continue;
            const bool flat = floodFlat(m, w, h, x, y, px);
            for (int32_t j : px) m[size_t(j)] |= flat ? kmFlat : kmKeep;
            if (flat) m[i] |= kmSeed;
        }
    // 1b. ANCHORED: ink that stays, grown kBridge steps through grey (< kSpeck) — a flat mark touching it is joined to it
    for (size_t i = 0; i < m.size(); ++i) {
        m[i] = uint8_t(m[i] & ~kmSeen);
        if (g[i] < kSpeck) m[i] |= kmGrey;
        if (m[i] & kmKeep) m[i] |= kmAnchor;
    }
    for (int it = 0; it < kBridge; ++it) {
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y) * w + x;
                if ((m[i] & (kmGrey | kmInk | kmAnchor)) != kmGrey) continue;   // grey paper not yet anchored
                bool by = false;
                for (int dy = -1; dy <= 1 && !by; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                    const int yy = y + dy, xx = x + dx;
                    if (yy < 0 || yy >= h || xx < 0 || xx >= w) continue;
                    if (m[size_t(yy) * w + xx] & kmAnchor) { by = true; break; }
                }
                if (by) m[i] |= kmTmp;
            }
        for (auto& f : m) if (f & kmTmp) f = uint8_t((f & ~kmTmp) | kmAnchor);
    }
    // 2. each flat mark, at its seed: the other seeds round it (a ring of prefix counts over rows y−R … y+kFlatMaxH−1+R)
    const int R = kCrowdRows, span = 2 * R + 1, W1 = w + 1;
    // ★ and a ring of the 3-row strips' prefix counts (columns with ink in rows r−1 … r+1) for rows y … y+kFlatMaxH−1
    //   (rows y − kLineSide … y+kFlatMaxH−1+kLineSide: the strips beside a mark's rows too)
    const int LS = kFlatMaxH + 2 * kLineSide;
    std::vector<int32_t> lring(size_t(LS) * W1, 0);
    auto lpre = [&](int yy) -> const int32_t* { return &lring[size_t(((yy % LS) + LS) % LS) * W1]; };
    auto lfill = [&](int yy) {
        int32_t* p = &lring[size_t(((yy % LS) + LS) % LS) * W1];
        p[0] = 0;
        if (yy < 0 || yy >= h) { for (int x = 0; x < w; ++x) p[x + 1] = 0; return; }
        const uint8_t* a = yy > 0 ? &m[size_t(yy - 1) * w] : nullptr;
        const uint8_t* b = &m[size_t(yy) * w];
        const uint8_t* c = yy + 1 < h ? &m[size_t(yy + 1) * w] : nullptr;
        for (int x = 0; x < w; ++x) p[x + 1] = p[x] + (((b[x] | (a ? a[x] : 0) | (c ? c[x] : 0)) & kmInk) ? 1 : 0);
    };
    for (int yy = -kLineSide; yy < kFlatMaxH - 1 + kLineSide; ++yy) lfill(yy);
    std::vector<int32_t> ring(size_t(span) * W1, 0);
    auto pre = [&](int yy) -> const int32_t* { return &ring[size_t(((yy % span) + span) % span) * W1]; };
    auto fill = [&](int yy) {
        int32_t* p = &ring[size_t(((yy % span) + span) % span) * W1];
        p[0] = 0;
        if (yy < 0 || yy >= h) { for (int x = 0; x < w; ++x) p[x + 1] = 0; return; }
        const uint8_t* r = &m[size_t(yy) * w];
        for (int x = 0; x < w; ++x) p[x + 1] = p[x] + ((r[x] & kmSeed) ? 1 : 0);
    };
    for (int yy = -R; yy < -R + span - 1; ++yy) fill(yy);
    size_t n = 0;
    for (int y = 0; y < h; ++y) {
        fill(y + R);                                               // the ring now holds rows y−R … y+R
        lfill(y + kFlatMaxH - 1 + kLineSide);                      // and the strip ring rows y−kLineSide … y+kFlatMaxH−1+kLineSide
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * w + x;
            if (!(m[i] & kmSeed)) continue;
            // this mark's pixels again (all kmFlat, connected) and its box
            px.clear(); px.push_back(int32_t(i)); m[i] |= kmTmp;
            int x0 = x, x1 = x, y1 = y;
            for (size_t head = 0; head < px.size(); ++head) {
                const int k = px[head], ky = k / w, kx = k - ky * w;
                for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                    const int yy = ky + dy, xx = kx + dx;
                    if (yy < 0 || yy >= h || xx < 0 || xx >= w) continue;
                    const int32_t j = yy * w + xx;
                    if ((m[size_t(j)] & (kmFlat | kmTmp)) != kmFlat) continue;
                    m[size_t(j)] |= kmTmp; px.push_back(j);
                    x0 = std::min(x0, xx); x1 = std::max(x1, xx); y1 = std::max(y1, yy);
                }
            }
            const int cx0 = std::max(0, x0 - kCrowdCols), cx1 = std::min(w - 1, x1 + kCrowdCols);
            int others = -1;                                       // (this mark's own seed is in the window)
            for (int yy = y - R; yy <= y + R; ++yy) { const int32_t* p = pre(yy); others += p[cx1 + 1] - p[cx0]; }
            bool go = others >= kCrowd && !dashedLine(m, w, y, x);
            for (size_t k = 0; k < px.size() && go; ++k) if (prot[size_t(px[k])]) go = false;   // ★ lettering
            if (go) go = crowdGroups(g, m, w, h, x0, y, x1, y1, px[0]) >= kCrowdGroups;            // ★ a chain is one
            for (size_t k = 0; k < px.size() && go; ++k) {         // ★ nor a piece of a letter
                const int ky = px[k] / w, kx = px[k] - ky * w;
                for (int yy = std::max(0, ky - kNearKeep); yy <= std::min(h - 1, ky + kNearKeep) && go; ++yy)
                    for (int xx = std::max(0, kx - kNearKeep); xx <= std::min(w - 1, kx + kNearKeep); ++xx)
                        if (m[size_t(yy) * w + xx] & kmKeep) { go = false; break; }
                for (int dy = -1; dy <= 1 && go; ++dy) for (int dx = -1; dx <= 1; ++dx) {   // ★ nor weak lettering
                    const int yy = ky + dy, xx = kx + dx;
                    if (yy < 0 || yy >= h || xx < 0 || xx >= w) continue;
                    if ((m[size_t(yy) * w + xx] & (kmAnchor | kmInk)) == kmAnchor) { go = false; break; }
                }
            }
            if (go) {                                              // ★ a line is not a crowd
                const int lx0 = std::max(0, x0 - kLineReach), lx1 = std::min(w - 1, x1 + kLineReach), n1 = lx1 - lx0 + 1;
                const int fx0 = std::max(0, x0 - kLineFaintReach), fx1 = std::min(w - 1, x1 + kLineFaintReach), n2 = fx1 - fx0 + 1;
                auto cov = [&](int yy, int a, int b) { const int32_t* p = lpre(yy); return p[b + 1] - p[a]; };
                for (int yy = y; yy <= y1 && go; ++yy) {
                    if (100 * cov(yy, lx0, lx1) >= kLinePct * n1) go = false;
                    // ★ a FAINT line: a thin strip inked well above its neighbours on both sides, far along the row
                    const int c = cov(yy, fx0, fx1), side = std::max(cov(yy - kLineSide, fx0, fx1), cov(yy + kLineSide, fx0, fx1));
                    if (100 * c >= kLineFaintPct * n2 && c >= kLineContrast * side) go = false;
                }
            }
            for (int32_t j : px) m[size_t(j)] = uint8_t((m[size_t(j)] & ~kmTmp) | (go ? kmGo : 0));
        }
    }
    // 2b. ★ A BROKEN LINE BETWEEN TWO THINGS THAT STAY: a going mark at least kBridgeMinW wide with staying ink (anything not
    //     going) within kBridgeReach columns beyond BOTH ends stays. Judged on the decisions of 2, all at once (no cascade).
    for (auto& f : m) f = uint8_t(f & ~kmSeen);                    // (kmAnchor is done with: kmSeen is "visited" again)
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * w + x;
            if ((m[i] & (kmSeed | kmGo)) != (kmSeed | kmGo)) continue;
            px.clear(); px.push_back(int32_t(i)); m[i] |= kmSeen;
            int x0 = x, x1 = x, ly = y, ry = y;
            for (size_t hd = 0; hd < px.size(); ++hd) {
                const int k = px[hd], ky = k / w, kx = k - ky * w;
                for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                    const int yy = ky + dy, xx = kx + dx;
                    if (yy < 0 || yy >= h || xx < 0 || xx >= w) continue;
                    const size_t j = size_t(yy) * w + xx;
                    if ((m[j] & (kmGo | kmSeen)) != kmGo) continue;
                    m[j] |= kmSeen; px.push_back(int32_t(j));
                }
            }
            for (int32_t j : px) {                                 // its leftmost / rightmost pixels (topmost of each)
                const int jy = j / w, jx = j - jy * w;
                if (jx < x0 || (jx == x0 && jy < ly)) { x0 = jx; ly = jy; }
                if (jx > x1 || (jx == x1 && jy < ry)) { x1 = jx; ry = jy; }
            }
            if (x1 - x0 + 1 < kBridgeMinW) continue;
            auto stayNear = [&](int cx0, int cx1, int cy) {
                for (int yy = std::max(0, cy - kBridgeRows); yy <= std::min(h - 1, cy + kBridgeRows); ++yy)
                    for (int xx = std::max(0, cx0); xx <= std::min(w - 1, cx1); ++xx)
                        if ((m[size_t(yy) * w + xx] & (kmInk | kmGo)) == kmInk) return true;
                return false;
            };
            if (stayNear(x0 - kBridgeReach, x0 - 1, ly) && stayNear(x1 + 1, x1 + kBridgeReach, ry))
                for (int32_t j : px) m[size_t(j)] |= kmTmp;
        }
    for (auto& f : m) if (f & kmTmp) f = uint8_t(f & ~(kmTmp | kmGo));
    // 3. a going mark's grey HALO goes with it: a pixel lighter than kMark but darker than kSpeck, touching a going mark
    //    and NOT touching ink that stays (the fringe between a noise blob and an isobar is the isobar's)
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * w + x;
            if ((m[i] & kmInk) || g[i] >= kSpeck) continue;
            bool byGo = false, byKept = false;
            for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
                const int yy = y + dy, xx = x + dx;
                if (yy < 0 || yy >= h || xx < 0 || xx >= w) continue;
                const uint8_t f = m[size_t(yy) * w + xx];
                if (f & kmGo) byGo = byGo || (f & kmInk);
                else if (f & kmInk) byKept = true;
            }
            if (byGo && !byKept) m[i] |= kmTmp;                    // (kmTmp = halo; made kmGo below, so it cannot chain)
        }
    for (auto& f : m) if (f & kmTmp) f = uint8_t((f & ~kmTmp) | kmGo);
    // 4. the marks that go → the paper above and below them (first pixel outside, up and down: never ink, by 3)
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (!(m[size_t(y) * w + x] & kmGo)) continue;
            int u = y - 1, d = y + 1;
            while (u >= 0 && (m[size_t(u) * w + x] & kmGo)) --u;
            while (d < h && (m[size_t(d) * w + x] & kmGo)) ++d;
            const int a = u >= 0 ? g[size_t(u) * w + x] : kPaper, b = d < h ? g[size_t(d) * w + x] : kPaper;
            g[size_t(y) * w + x] = uint8_t(std::max(a, b));
            ++n;
        }
    return n;
}

/** S2: grey streaks along a row (1 or 2 rows tall) → the mean of the rows either side. Returns pixels changed. */
inline size_t greyStreaks(std::vector<uint8_t>& g, int w, int h) {
    if (h < 4) return 0;
    const std::vector<uint8_t> s = g;
    std::vector<uint8_t> hit(static_cast<size_t>(w), 0);
    size_t n = 0;
    for (int t = 1; t <= 2; ++t)                                   // a 1-row streak, then a 2-row one
        for (int y = 1; y + t < h; ++y) {
            const uint8_t* up = &s[size_t(y - 1) * w];
            const uint8_t* dn = &s[size_t(y + t) * w];
            for (int x = 0; x < w; ++x) {
                int hi = 0, lo = 255;
                for (int k = 0; k < t; ++k) { const int v = s[size_t(y + k) * w + x]; hi = std::max(hi, v); lo = std::min(lo, v); }
                hit[size_t(x)] = lo >= kInk && up[x] >= hi + kRidge && dn[x] >= hi + kRidge;
            }
            for (int x = 0; x < w;) {                              // runs of hits, gaps ≤ kRidgeGap inside
                if (!hit[size_t(x)]) { ++x; continue; }
                int e = x, gap = 0, c = x + 1;
                for (; c < w; ++c) {
                    if (hit[size_t(c)]) { e = c; gap = 0; }
                    else if (++gap > kRidgeGap) break;
                }
                if (e - x + 1 >= kRidgeRun)
                    for (int c2 = x; c2 <= e; ++c2) {
                        if (!hit[size_t(c2)]) continue;
                        const uint8_t v = uint8_t((up[c2] + dn[c2] + 1) >> 1);
                        for (int k = 0; k < t; ++k) {
                            uint8_t& o = g[size_t(y + k) * w + c2];
                            if (v > o) { o = v; ++n; }             // ★ only ever lighter
                        }
                    }
                x = e + 1;
            }
        }
    return n;
}

// ════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════
// ★★ b101 ENHANCE (Stuart 12-01: "the removal side is too subtle" — make the chart's lines POP). ✗ EXPERIMENTAL, NOT WIRED:
//   for Stuart to judge by eye. After the clean: (1) the local PAPER level = the lightest pixel within ±kEnhR (a separable
//   max — ink is thinner than that), floored at kEnhBgFloor so a filled front or a black block is not "paper"; each pixel
//   is divided by it, so grey paper and haze become white wherever the paper is; (2) a contrast curve on that: at or above
//   kEnhWhite → white, at or below kEnhBlack → half as light (ink deepened), a straight line between — thin grey isobars
//   and coasts get darker, faint grey haze and faint dashes lighter. (3) Ink (< kInk) is never made lighter, paper is only
//   ever pushed lighter or kept, and the curve is monotonic: nothing is drawn that was not there, nothing changes place,
//   nothing gets thicker. BOUNDED: one byte per pixel for the paper level + one row; O(pixels × kEnhR).
// ════════════════════════════════════════════════════════════════════════════════════════════════════════════════════════
constexpr int kEnhR = 7, kEnhBgFloor = 160, kEnhWhite = 210, kEnhBlack = 120;
constexpr int kDeblur = 6, kDeblurH = 2;   ///< deblur strength in quarters (6 = 1.5×), and the extra along the row
inline void enhance(std::vector<uint8_t>& g, int w, int h) {
    if (w <= 0 || h <= 0 || g.size() != size_t(w) * size_t(h)) return;
    const std::vector<uint8_t> in = g;                              // (ink is judged on what came in)
    {   // (0) ★ DEBLUR: the saved chart was smoothed by crispLine's 5×5 [1 4 6 4 1]/16 (vibe_wefax_finish.h / wefaxCrisp.ts),
        //     which runs fine strokes together ("1020" on 92d3). Undo some of it: g + kDeblur/4 × (g − that same blur),
        //     horizontal kDeblurH/4 × as strong again (the strokes merge across the row). Integers; clamped 0…255.
        std::vector<int32_t> t(g.size());
        static const int K[5] = {1, 4, 6, 4, 1};
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                int a = 0;
                for (int k = -2; k <= 2; ++k) a += K[k + 2] * g[size_t(std::max(0, std::min(h - 1, y + k))) * w + x];
                t[size_t(y) * w + x] = a;                                          // ×16
            }
        std::vector<uint8_t> o(g.size());
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                int a = 0, hb = 0;
                for (int k = -2; k <= 2; ++k) a += K[k + 2] * t[size_t(y) * w + std::max(0, std::min(w - 1, x + k))];
                for (int k = -2; k <= 2; ++k) hb += K[k + 2] * g[size_t(y) * w + std::max(0, std::min(w - 1, x + k))];
                const int p = g[size_t(y) * w + x];
                const int v = p + (kDeblur * (256 * p - a)) / (4 * 256) + (kDeblurH * (16 * p - hb)) / (4 * 16);
                o[size_t(y) * w + x] = uint8_t(std::max(0, std::min(255, v)));
            }
        g.swap(o);
    }
    std::vector<uint8_t> bg(g.size()), row(size_t(std::max(w, h)));
    for (int y = 0; y < h; ++y) {                                   // max along rows
        const uint8_t* r = &g[size_t(y) * w];
        for (int x = 0; x < w; ++x) {
            uint8_t m = 0;
            for (int k = std::max(0, x - kEnhR); k <= std::min(w - 1, x + kEnhR); ++k) m = std::max(m, r[k]);
            bg[size_t(y) * w + x] = m;
        }
    }
    for (int x = 0; x < w; ++x) {                                   // then along columns
        for (int y = 0; y < h; ++y) row[size_t(y)] = bg[size_t(y) * w + x];
        for (int y = 0; y < h; ++y) {
            uint8_t m = 0;
            for (int k = std::max(0, y - kEnhR); k <= std::min(h - 1, y + kEnhR); ++k) m = std::max(m, row[size_t(k)]);
            bg[size_t(y) * w + x] = m;
        }
    }
    uint8_t lut[256];                                               // the curve on the paper-normalised value
    for (int n = 0; n < 256; ++n) {
        int v;
        if (n >= kEnhWhite) v = 255;
        else if (n <= kEnhBlack) v = n / 2;
        else v = kEnhBlack / 2 + (n - kEnhBlack) * (255 - kEnhBlack / 2) / (kEnhWhite - kEnhBlack);
        lut[n] = uint8_t(v);
    }
    for (size_t i = 0; i < g.size(); ++i) {
        const int v = g[i], b = std::max<int>(bg[i], kEnhBgFloor);
        const int n = std::min(255, v * 255 / b);
        int o = lut[n];
        if (in[i] < kInk) o = std::min(o, int(in[i]));              // ink never lighter (not even by the deblur)
        g[i] = uint8_t(o);
    }
}

struct Stats { size_t specks = 0, haze = 0, flat = 0, streaks = 0; };
/** All the passes, in place, on 8-bit grey: STRONG adds S1 and S2 before the gentle three. */
inline Stats clean(std::vector<uint8_t>& g, int w, int h, float sharpen = kSharpen, bool strong = false) {
    Stats s;
    if (w <= 0 || h <= 0 || g.size() != size_t(w) * size_t(h)) return s;
    if (strong) s.flat = flatMarks(g, w, h);   // (greyStreaks is NOT run: it lightened faint drawn rules — 92d3, 12-01)
    s.specks = lone(g, w, h, 1) + lone(g, w, h, 2);
    s.haze = haze(g, w, h);
    edges(g, w, h, sharpen);
    return s;
}

/** A saved chart (PNG) → its clean copy (grey PNG; `strong` = STRONG CLEAN). "" and `err` on anything else; the input is
 *  never changed. */
inline std::string cleaned(const std::string& png, std::string& err, bool strong = false) {
    int w = 0, h = 0;
    std::vector<uint8_t> rgb;
    err = vibelrpt::burn::decodeRgb(png, w, h, rgb);
    if (!err.empty()) return "";
    std::vector<uint8_t> g(size_t(w) * h);
    for (size_t i = 0; i < g.size(); ++i) g[i] = uint8_t((rgb[3 * i] * 77 + rgb[3 * i + 1] * 150 + rgb[3 * i + 2] * 29) >> 8);
    rgb.clear(); rgb.shrink_to_fit();
    clean(g, w, h, kSharpen, strong);
    std::string out = vibe::png::encode(w, h, 1, g.data(), strong
        ? "VibeSDR STRONG CLEAN view: noise dashes, grey streaks, lone specks and paper haze removed, edges sharpened"
        : "VibeSDR CLEAN view: lone specks and paper haze removed, edges sharpened");
    if (out.empty()) err = "could not encode";
    return out;
}

}  // namespace wefaxclean
}  // namespace vibe
