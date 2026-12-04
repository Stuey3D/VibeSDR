// vibe_wefax_paper.h — ★★ b101 a chart with NO black bar, seamed in its own BLANK PAPER MARGIN, found by integrating the whole
// page (Pinneberg DWD 7880, 2026-12-04 10:07 UTC, an ICE CHART: saved split mid-map, the "ICE CHART" title strip and the white
// margin in the middle of the picture; Stuart put it right by hand with SHIFT +1100).
//
// ★ WHY: DWD/DDK send no black margin — the map sits in a frame on white paper. The finisher (vibe_wefax_finish.h, the port of
//   the client's wefaxAlign.ts) cuts a white border only when it is CONFIRMED: by DDK's header bar, or by a frame line solid
//   and straight down the whole look (bandConfirmed: ≥ 80 ink, dark in 6 of 8 stretches). The ice chart has neither: joined
//   without the header, and its frame is a ticked scale — 95–112 ink but dark on only 40–55 % of lines, and patchily. So the
//   chart was saved as received, its seam wherever the line happened to start. Yet its margin is plain to the eye: a 225 px band
//   of columns blank down the ENTIRE page (≤ 1 % of lines touched), the only such band on the line.
//   (The bar search, vibe_wefax_bar.h, looks for a DARK band; this is the white one.)
//
// ★ HOW: the whole page at the station's slant (never a measured one — the slant is the client's rules' business), in blocks of
//   kBlock content lines:
//   1. each column's share of lines on which it is INK (a dark PAIR of pixels — wefaxAlign.ts 'INK IS TWO PIXELS': noise is
//      single pixels), over the page;
//   2. the paper: the lightest 15 columns (floor). The chart must have white paper (floor ≤ kFloorMax) AND a picture clearly
//      inkier than it (median − floor ≥ kContrast) — a page of noise or a blank page has neither;
//   3. the margin: the longest run of columns within kBlankTol of the paper. TAKEN only when everything a margin is holds:
//        wide (≥ kMinLen — DDK's border is 105–329 px grown, nothing on 60 Northwood charts reached 65 in 300 lines; over a
//        whole page less), not a third of the line; the ONLY such band (the next is under kRival of it — a text page's white
//        columns, an ocean between isobars, come in several); blank in ≥ kHeld of the blocks down the page (a margin runs
//        top to bottom; a light patch of map does not); and wholly INSIDE the line, ≥ kEdge from both ends — a margin already
//        across the line's end is a chart already seamed in it: left exactly as received.
//   4. the seam goes down the band's middle (the border rule of wefaxAlign.ts: "equal white either side").
//
// ★★ NEVER WORSE: the finisher calls this ONLY when its own replay AND the bar search found nothing. Every gate failing = the
//    chart stays as received (no guess). A chart the client aligns is decided exactly as before.
// ★ COST: one pass over the page (counting dark pairs), then W × blocks adds — ~2 ms for 1809 × 3000 on the M5, once per saved
//   chart on the gallery's save (never the audio or network thread). Memory: blocks × W bytes (~0.4 MB at 3000 lines).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vibe {
namespace wefaxpaper {

constexpr int kBlock = 32;          ///< content lines a block
constexpr int kMinBlocks = 5;       ///< ≥ 160 content lines before a margin is believed
constexpr int kMaxBlocks = 256;
constexpr double kFloorMax = 0.03;  ///< the paper: its lightest columns inked on ≤ 3 % of lines
constexpr double kContrast = 0.05;  ///< the picture's median column inked on ≥ 5 % of lines more than the paper
constexpr double kBlankTol = 0.02;  ///< a margin column: within 2 % of lines of the paper
constexpr double kGrowTol = 0.08;   ///< a margin's edges: grown over columns within 8 % of lines of the paper…
constexpr int kGrow = 120;          ///< …at most this far a side (wefaxAlign.ts GUTTER_GROW)
constexpr int kMinLen = 90;         ///< wefaxAlign.ts BORDER_MIN
constexpr double kMaxShare = 1.0 / 3;
constexpr double kRival = 0.5;
constexpr double kHeld = 0.85;
constexpr double kBlockInk = 2.0;   ///< a block's margin core: ≤ 2 of its 32 lines inked on average
constexpr int kCoreTrim = 8;        ///< px off each side of the band for the block test (a frame's ticks)
constexpr int kEdge = 24;           ///< wefaxAlign.ts STRIP_EDGE
constexpr int kBarLook = 400, kBarRows = 6, kBarGapMin = 30, kBarGapMax = 200, kBarAgree = 8;
constexpr double kBarDark = 0.85;   ///< wefaxAlign.ts BAR_DARK
constexpr int kBarGapEdge = 40;     ///< a header gap this close to the line's end = a phased chart

struct Found {
    bool ok = false, phased = false;
    int seam = 0, at = 0, len = 0;
    double floor = 0, median = 0, held = 0;
    int rival = 0, blocks = 0;
    int barGap = -1;       ///< the header bar's gap centre (−1 = no bar received)
};

namespace detail {
inline int wrap(long long a, int W) { return (int)(((a % W) + W) % W); }
inline double jsRound(double x) { const double f = std::floor(x); return (x - f >= 0.5) ? f + 1.0 : f; }
/** wefaxAlign.ts rowIsFlat (as vibe_wefax_bar.h). */
inline bool flatRow(const uint8_t* r, int W) {
    const int B = W / 8;
    if (B < 2) return true;
    double s = 0, ss = 0;
    for (int j = 0; j < B; j++) { int a = 0; for (int k = 0; k < 8; k++) a += r[j * 8 + k]; const double m = a / 8.0; s += m; ss += m * m; }
    const double m = s / B;
    return std::sqrt(std::max(0.0, ss / B - m * m)) < 16;
}
/** Longest circular run of `blank` columns: its start and length (the whole line when every column is blank). */
inline void longestRun(const std::vector<uint8_t>& blank, int W, int& at, int& len) {
    at = 0; len = 0;
    int start = -1;
    for (int x = 0; x < W; x++) if (!blank[x]) { start = x; break; }
    if (start < 0) { len = W; return; }
    int run = 0;
    for (int i = 1; i <= W; i++) {
        const int x = (start + i) % W;
        if (blank[x]) { if (++run > len) { len = run; at = wrap(x - run + 1, W); } } else run = 0;
    }
}
/** The header bar's gap (as wefaxAlign.ts findHeaderBar, on any received row of the first kBarLook): ≥ kBarRows rows
 *  ≥ kBarDark black (5-px means), each with one light run kBarGapMin…kBarGapMax wide, ¾ of them (and ≥ kBarRows) within
 *  kBarAgree px of their median. *  Its centre, or −1. Station slant ignored (≤ 0.15 px/line × 400 lines is inside kBarGapEdge). */
inline int headerGap(const uint8_t* px, int W, int H, const uint8_t* got) {
    std::vector<int> centres;
    std::vector<double> m((size_t)W);
    for (int y = 0; y < H && y < kBarLook; y++) {
        if (got && !got[y]) continue;
        const uint8_t* r = px + (size_t)y * W;
        double a = 0;
        for (int k = -2; k <= 2; k++) a += r[wrap(k, W)];
        for (int x = 0; x < W; x++) { m[x] = a / 5; a += r[wrap(x + 3, W)] - r[wrap(x - 2, W)]; }
        int dark = 0;
        for (int x = 0; x < W; x++) if (m[x] < 128) dark++;
        if (dark < kBarDark * W) { if ((int)centres.size() >= kBarRows) break; centres.clear(); continue; }
        int start = -1;
        for (int x = 0; x < W; x++) if (m[x] < 128) { start = x; break; }
        if (start < 0) continue;
        int bLen = 0, bAt = 0, len = 0, light = 0;
        for (int i = 1; i <= W; i++) {
            const int x = (start + i) % W;
            if (m[x] >= 128) { len++; light++; if (len > bLen) { bLen = len; bAt = wrap(x - len + 1, W); } } else len = 0;
        }
        if (bLen < kBarGapMin || bLen > kBarGapMax || light > bLen + 20) continue;
        centres.push_back(wrap(bAt + bLen / 2, W));
    }
    if ((int)centres.size() < kBarRows) return -1;
    // ★ most rows must agree (the bar's first and last rows are part-drawn — DDK 7880 12-02 10:50: its first row's gap
    //   44 px against the next 14 rows' 89): the circular median, and ≥ kBarRows rows within kBarAgree of it
    const int ref = centres[0];
    std::vector<int> d;
    for (int c : centres) d.push_back(wrap(c - ref + W / 2, W) - W / 2);
    std::sort(d.begin(), d.end());
    const int med = d[d.size() / 2];
    int agree = 0;
    for (int x : d) if (std::abs(x - med) <= kBarAgree) agree++;
    return agree >= kBarRows && agree * 4 >= (int)d.size() * 3 ? wrap(ref + med, W) : -1;
}
} // namespace detail

/** ★ Look for a blank paper margin on a chart of H rows × W greys (`got[y]` = row y received; null = all). Pure. */
inline Found find(const uint8_t* px, int W, int H, const uint8_t* got, double station) {
    using namespace detail;
    Found f;
    if (!px || W < 4 * kMinLen || H < kBlock * kMinBlocks) return f;
    // 1. per block, per column (at the station's slant): lines on which it is ink — a dark PAIR (as columnProfile)
    std::vector<uint8_t> blk;
    std::vector<int> yc;
    std::vector<uint8_t> cnt((size_t)W, 0);
    int n = 0; long long ysum = 0;
    for (int y = 0; y < H && (int)yc.size() < kMaxBlocks; y++) {
        if (got && !got[y]) continue;
        const uint8_t* r = px + (size_t)y * W;
        if (flatRow(r, W)) continue;
        const int off = wrap((long long)jsRound(station * y), W);
        int prev = r[(W - 1 + off) % W], last = -1;
        for (int x = 0; x < W; x++) {
            const int v = r[(x + off) % W];
            if (prev + v < 320) { if (last != x - 1) cnt[wrap(x - 1, W)]++; cnt[x]++; last = x; }
            prev = v;
        }
        n++; ysum += y;
        if (n == kBlock) {
            blk.insert(blk.end(), cnt.begin(), cnt.end());
            yc.push_back((int)(ysum / n));
            std::fill(cnt.begin(), cnt.end(), 0); n = 0; ysum = 0;
        }
    }
    const int nb = (int)yc.size();
    f.blocks = nb;
    if (nb < kMinBlocks) return f;
    std::vector<double> prof((size_t)W, 0.0);
    for (int i = 0; i < nb; i++) { const uint8_t* b = &blk[(size_t)i * W]; for (int x = 0; x < W; x++) prof[x] += b[x]; }
    for (int x = 0; x < W; x++) prof[x] /= (double)nb * kBlock;
    // 2. the paper and the picture
    double fl = 1e9;
    {
        double a = 0;
        for (int k = -7; k <= 7; k++) a += prof[wrap(k, W)];
        for (int x = 0; x < W; x++) { fl = std::min(fl, a / 15); a += prof[wrap(x + 8, W)] - prof[wrap(x - 7, W)]; }
    }
    std::vector<double> srt(prof);
    std::nth_element(srt.begin(), srt.begin() + W / 2, srt.end());
    f.floor = fl; f.median = srt[W / 2];
    if (fl > kFloorMax || f.median - fl < kContrast) return f;
    // 3. the margin: the longest band at the paper, and the longest other one
    std::vector<uint8_t> blank((size_t)W);
    for (int x = 0; x < W; x++) blank[x] = prof[x] <= fl + kBlankTol ? 1 : 0;
    int at = 0, len = 0;
    longestRun(blank, W, at, len);
    if (len >= W) return f;
    // ★ grown to the margin's true edges over columns barely touched (≤ kGrowTol of lines more than the paper — a stray
    //   mark, a crossing streak, the map's latitude labels sticking out into it; a frame or the map's edge is 20–50 %), at
    //   most kGrow px a side. On the 10:07 ice chart the strict run stopped at a faint mark 60 px inside the left edge:
    //   centre 1106, grown 1080 — its simultaneous 3855 copy (the reference) says 1082. On DDK's North Sea SST (12-04
    //   09:45) the labels stopped the strict run at different places on the 7880 and 3855 copies (seams 813 / 864); grown
    //   at 8 %, 838 / 840 (at 5 %, still 813 / 864).
    int gl = 0, gr = 0;
    while (gl < kGrow && prof[wrap(at - 1, W)] <= fl + kGrowTol && len < W) { at = wrap(at - 1, W); len++; gl++; }
    while (gr < kGrow && prof[wrap(at + len, W)] <= fl + kGrowTol && len < W) { len++; gr++; }
    f.at = at; f.len = len;
    // ★★ …and BOUNDED: the margin's edges are where the picture starts. Grown kGrow px and still light on a side = a light
    //    REGION, not a margin (Boston NMF 4235 / 6340.5, 12-03: the chart's right half is no picture at all, ~900 px of
    //    faint noise — a 330–430 px "margin" in the middle of it moved the map 1300 px across the line).
    if (gl >= kGrow || gr >= kGrow) return f;
    if (len < kMinLen || len > kMaxShare * W) return f;
    for (int i = 0; i < len; i++) blank[wrap(at + i, W)] = 0;
    int rAt = 0, rLen = 0;
    longestRun(blank, W, rAt, rLen);
    f.rival = rLen;
    if (rLen >= kRival * len) return f;
    // blank down the page: in each block the band's core is inked on ≤ kBlockInk lines on average
    const int cAt = at + kCoreTrim, cLen = len - 2 * kCoreTrim;
    int held = 0;
    for (int i = 0; i < nb; i++) {
        const uint8_t* b = &blk[(size_t)i * W];
        long s = 0;
        for (int j = 0; j < cLen; j++) s += b[wrap(cAt + j, W)];
        if ((double)s / cLen <= kBlockInk) held++;
    }
    f.held = (double)held / nb;
    if (f.held < kHeld) return f;
    // ★★ THE HEADER BAR OUTRANKS THE PAPER (wefaxAlign.ts findHeaderBar: DDK's black bar at the top, its white gap where the
    //    line starts). Received, its gap says where the seam goes: at the line's end already → the chart is phased, leave it
    //    (DDK 7880 12-02 10:50, saved with the gap 17 px from the end and a 155 px white band just inside it); in the band →
    //    agreed; anywhere else → the two disagree, leave it.
    f.barGap = headerGap(px, W, H, got);
    if (f.barGap >= 0) {
        if (std::min(f.barGap, W - f.barGap) <= kBarGapEdge) { f.phased = true; return f; }
        if (wrap(f.barGap - at, W) >= len) return f;
    }
    f.ok = true;
    f.seam = wrap(at + len / 2, W);
    // 4. already across the line's end (or near it): a chart seamed in its margin — left as received
    f.phased = at + len > W - kEdge || at < kEdge;
    return f;
}

} // namespace wefaxpaper
} // namespace vibe
