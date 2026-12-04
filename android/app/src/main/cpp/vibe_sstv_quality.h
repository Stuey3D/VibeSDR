// vibe_sstv_quality.h — ★★ b101 an SSTV picture's quality as the EYE sees it (Stuart 12-04: "−31 dB" on a clearly readable
// picture, "29 dB"-type nonsense on noise).
//
// ★ WHY: the gallery's number was the tone meter's (vibe_capture_quality.h ToneMeter): the picture band (1050–2450 Hz) over
//   a noise band BELOW it (250–850 Hz). On the air that band is not noise: an SSB filter's skirt, a voice, a carrier, the
//   other sideband's QRM, a receiver's own audio shaping. Fill it and the signal minus "the noise" floors at 1/1000 — −47 dB a
//   reading, −31 dB a picture — on a picture anyone can read. Empty it and pure static reads +5 dB. On the RX888's 575
//   gallery SSTV pictures (12-04) its number and the picture agreed only loosely: readable pictures at −9 dB, noise at +4.6.
//
// ★ NOW, from the picture and its sync pulses (published methods: robust noise estimation from pixel differences — the
//   median absolute deviation, Donoho & Johnstone — and the sync pulse's tone-in-noise score), both turned into the SAME
//   scale the gallery's colours were set on (SNR in the receiver's band; red under 3 dB, green from 6 — the SSTV bench's
//   "SSIM holds to ~6 dB, falls from 3"):
//   1. LINE-TO-LINE: SSTV noise lands line by line (each line is its own stretch of audio), a picture's detail does not —
//      it is the same up and down as along. So over ±3 lines round each row: σv = the median |Y(y) − Y(y−1)| (down) and σh =
//      the median |Y(x) − Y(x−1)| (along), each / (0.6745·√2) — a median is blind to the few edges a picture has. The
//      line-to-line noise N = √(σv² − min(σh², σv²/2)); q_img = 20·log10(K / N).
//   2. SYNC: the decoder's own score of each line's 1200 Hz pulse where the fitted line clock puts it (≈ 0.8 clean, ~0 on
//      noise; sstv_rx.cpp onLineQuality). In white noise it follows s ≈ 0.8·x / (x + 5.3), x = the band SNR — inverted:
//      q_sync = 10·log10(5.3·s / (0.8 − s)). It knows nothing of the picture's content, and the picture knows nothing of the
//      pulse: two looks at one signal.
//   3. Each row: the mean of the two where they agree within 9 dB, else the picture's (what is SEEN wins: a pulse notched
//      by a filter, or noise inside the picture band the pulse does not see). Rows the decoder blanked (after the signal
//      ended) have no measure.
//   CALIBRATED (test-sstv-snr): K = 40. The generator's pictures (four real pictures × five modes) through white noise:
//   true band SNR −3 / 0 / 3 / 6 / 9 dB read −4.0 / −0.5 / 3.0 / 6.9 / 10.7 (the colour edges land where the bench put
//   them). The RX888's 575 gallery pictures (12-04), 48 graded by eye (unreadable / noisy but readable / good): the new
//   colour agrees on 40 (the tone meter's on 30), and never calls a good picture red or static green (the tone meter did
//   both: pure static at +4.6 dB, a clean one at +0.5). K = 45 fitted the bench a little better and the eye worse (36).
//   A real recording (14.230, 2026-10-05, 12 pictures): static −7 … −3 dB, noisy-but-readable 0 … 4, good 7 … 8.
// ★ The cq record's format is unchanged: the same packDb bytes in "st" and the time graph, the same "sm":"sstv" scale.
// ★ COST: once per saved picture — one pass for the luma, sliding 256-bin histograms for the medians (~0.2 ms for 320×256
//   on the M5; a PD-290 800×616 ~0.8 ms). Not a hot loop (no SIMD needed): never on the audio or network thread.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "vibe_capture_quality.h"

namespace vibe {
namespace sstvq {

constexpr double kK = 40.0;          ///< line-to-line noise N → dB: 20·log10(K / N)
constexpr int kHalf = 3;             ///< rows each side in a row's window
constexpr double kMaxDb = 30.0, kMinDb = -10.0;
constexpr double kAgreeDb = 9.0;     ///< the two looks are averaged only this close
/** ★ The along-the-line differences are credited to picture detail only up to this share of the down-the-page energy: a
 *  picture's detail runs both ways, but noise that is ALSO independent pixel to pixel along the line would otherwise
 *  cancel itself out (the decoder's own noise is smooth along a line — its pixel windows and median — so this binds only
 *  on such noise; the 575 real gallery pictures never reach it but on static). */
constexpr double kAlongMax = 0.5;

/** A line's sync score → the band SNR it implies (dB). */
inline double syncDb(double s) {
    if (!(s > 0.005)) return kMinDb;
    if (s >= 0.79) return kMaxDb;
    return std::max(kMinDb, std::min(kMaxDb, 10.0 * std::log10(5.3 * s / (0.8 - s))));
}
/** The line-to-line noise N → dB. */
inline double imgDb(double N) { return std::max(kMinDb, std::min(kMaxDb, 20.0 * std::log10(kK / std::max(N, kK / std::pow(10.0, kMaxDb / 20))))); }

namespace detail {
/** The median of a 256-bin histogram of `n` values, interpolated inside its bin. */
inline double median(const uint32_t* h, uint32_t n) {
    if (!n) return 0;
    const double half = n / 2.0;
    uint32_t cum = 0;
    for (int b = 0; b < 256; b++) {
        if (cum + h[b] >= half) return b + (h[b] ? (half - cum) / h[b] : 0.0) - 0.5;
        cum += h[b];
    }
    return 255;
}
} // namespace detail

/**
 * ★ Each row's quality (dB; NaN = no measure) for an RGB picture W × H whose first `rows` rows were received. `sync` (may
 * be null) = each row's line sync score, NaN where the decoder gave none.
 */
inline std::vector<float> rowsDb(const uint8_t* rgb, int W, int H, int rows, const float* sync) {
    std::vector<float> out((size_t)std::max(0, H), NAN);
    rows = std::min(rows, H);
    if (!rgb || W < 8 || rows < 4) return out;
    std::vector<uint8_t> Y((size_t)W * rows);
    std::vector<uint8_t> blank((size_t)rows, 0);
    for (int y = 0; y < rows; y++) {
        const uint8_t* p = rgb + (size_t)y * W * 3;
        uint8_t* q = &Y[(size_t)y * W];
        int mx = 0;
        for (int x = 0; x < W; x++) { q[x] = (uint8_t)((77 * p[3 * x] + 150 * p[3 * x + 1] + 29 * p[3 * x + 2]) >> 8); mx = std::max(mx, (int)p[3 * x] | p[3 * x + 1] | p[3 * x + 2]); }
        blank[y] = mx <= 8;   // ★ a row the decoder blanked (after the signal ended) — no measure
    }
    // per row: its histogram of |down| (row y against y−1) and |along|, added to / taken from the window as it slides
    uint32_t hv[256] = {0}, hh[256] = {0}; uint32_t nv = 0, nh = 0;
    auto rowHist = [&](int y, int sgn) {
        if (y < 1 || y >= rows || blank[y] || blank[y - 1]) return;
        const uint8_t* a = &Y[(size_t)y * W]; const uint8_t* b = &Y[(size_t)(y - 1) * W];
        for (int x = 0; x < W; x++) { hv[std::abs(a[x] - b[x])] += sgn; }
        for (int x = 1; x < W; x++) { hh[std::abs(a[x] - a[x - 1])] += sgn; }
        nv += sgn * W; nh += sgn * (W - 1);
    };
    for (int y = 0; y < std::min(rows, kHalf + 1); y++) rowHist(y, +1);
    const double k = 1.0 / (0.6745 * std::sqrt(2.0));
    for (int y = 0; y < rows; y++) {
        if (y > 0) { rowHist(y + kHalf, +1); rowHist(y - kHalf - 1, -1); }
        if (blank[y] || nv < (uint32_t)W * 2) continue;
        const double sv = detail::median(hv, nv) * k, sh = detail::median(hh, nh) * k;
        const double N = std::sqrt(std::max(sv * sv - std::min(sh * sh, kAlongMax * sv * sv), 0.0));
        double q = imgDb(N);
        if (sync) {
            double s = 0; int n = 0;
            for (int j = std::max(0, y - kHalf); j <= std::min(rows - 1, y + kHalf); j++) if (std::isfinite(sync[j])) { s += sync[j]; n++; }
            if (n) { const double qs = syncDb(s / n); if (std::fabs(qs - q) <= kAgreeDb) q = 0.5 * (q + qs); }
        }
        out[(size_t)y] = (float)q;
    }
    return out;
}

/** The picture's figure: the mean of its measured rows (dB), with the lowest and highest; false = none. */
inline bool summary(const std::vector<float>& r, double& avg, double& lo, double& hi) {
    double s = 0; int n = 0; lo = 1e9; hi = -1e9;
    for (float v : r) if (std::isfinite(v)) { s += v; n++; lo = std::min(lo, (double)v); hi = std::max(hi, (double)v); }
    if (!n) return false;
    avg = s / n;
    return true;
}

/**
 * ★ The picture's record (vibe_capture_quality.h Quality, from the tone meter) with its SNR made THIS: the strip (one byte
 * a line group, the group's WORST row — the recorder's rule — keeping its "we lost capture here" bit), the headline mean
 * and the lowest / highest group, and the time graph (rows spread evenly over the picture's time: an SSTV picture's lines
 * come at a steady rate; each point keeps its lost bit). The format is unchanged. False = no row could be measured: the
 * record then claims no SNR at all rather than the tone meter's.
 */
inline bool applyTo(capq::Quality& q, const std::vector<float>& r) {
    double avg = 0, lo = 0, hi = 0;
    const bool have = summary(r, avg, lo, hi);
    q.haveSnr = have;
    if (!have) {
        for (auto& b : q.strip) b = capq::packDb(0, capq::packedLost(b), false);
        for (auto& b : q.graph) b = capq::packDb(0, capq::packedLost(b), false);
        for (auto& b : q.gLo) b = capq::packDb(0, false, false);
        for (auto& b : q.gHi) b = capq::packDb(0, false, false);
        return false;
    }
    const size_t n = std::min(r.size(), (size_t)std::max(q.rows, 0));
    if (n && !q.strip.empty()) {
        const size_t per = (n + capq::kMaxStrip - 1) / capq::kMaxStrip;
        std::vector<uint8_t> st;
        double gLo = 1e9, gHi = -1e9;
        for (size_t a = 0, g = 0; a < n; a += per, g++) {
            const size_t e = std::min(n, a + per);
            double worst = 1e9; bool any = false;
            for (size_t k = a; k < e; k++) if (std::isfinite(r[k])) { worst = std::min(worst, (double)r[k]); any = true; }
            const bool lost = g < q.strip.size() && capq::packedLost(q.strip[g]);
            st.push_back(capq::packDb(any ? worst : 0, lost, any));
            if (any) { gLo = std::min(gLo, worst); gHi = std::max(gHi, worst); }
        }
        q.strip.swap(st);
        if (gLo <= gHi) { lo = gLo; hi = std::max(gHi, lo); }
    }
    q.avg = avg; q.lo = lo; q.hi = hi;
    if (!q.graph.empty() && n) {
        const size_t G = q.graph.size();
        for (size_t p = 0; p < G; p++) {
            const size_t a = p * n / G, e = std::max(a + 1, (p + 1) * n / G);
            double s = 0, mn = 1e9, mx = -1e9; int k = 0;
            for (size_t y = a; y < e && y < n; y++) if (std::isfinite(r[y])) { s += std::pow(10.0, r[y] / 10.0); mn = std::min(mn, (double)r[y]); mx = std::max(mx, (double)r[y]); k++; }
            const bool lost = capq::packedLost(q.graph[p]);
            q.graph[p] = capq::packDb(k ? 10 * std::log10(s / k) : 0, lost, k > 0);
            if (p < q.gLo.size()) q.gLo[p] = capq::packDb(mn, false, k > 0);
            if (p < q.gHi.size()) q.gHi[p] = capq::packDb(mx, false, k > 0);
        }
    }
    return true;
}

} // namespace sstvq
} // namespace vibe
