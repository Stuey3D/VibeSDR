// vibe_dc_bin_repair.h — THE TUNER'S DC LINE TAKEN OFF THE PICTURE, AND ONLY OFF THE PICTURE (b101, 2026-12-03).
//
// ★★★ Sloper (RSPdx, a shared tuner with the VFO centre locked, 12.0.0~beta100): "is it possible to get rid of that
//     central 'spike' in the DC? It's honestly unbearable." Stuart's screen recording of the same radio on an empty 27 MHz
//     band: the spike FOLLOWS the VFO, a few kHz above it — the offset tuning doing its job (hwOffsetHz: 15 kHz on
//     beta100, 250 kHz on an RSP from b101), so the listener never HEARS it. What is left is the LINE ON THE WATERFALL.
//
// ★★ WHY THERE IS A LINE AT ALL. An RSP runs zero-IF (sdrplay_source.cpp: ifType IF_Zero at every rate except low-IF DAB),
//    so the LO's leakage and the ADC's offset land at the capture's physical centre. Two correctors already take the MEAN
//    out — the API's own (DCenable/IQenable, periodic dcCal, recalibrated on every retune and gain step: dcRecalibrate)
//    and ours (IqCleaner, the capture cleaner, tau 1 s) — and the journal says they succeed: "capture clean: dc
//    0.0000,-0.0000" on the Lenovo's RSP1A. What neither can take out is the part that MOVES: each periodic re-estimate
//    is a small step, and the 1 s cleaner follows it, so a residue of slow wander sits in the DC bin and its window lobe
//    (the engine's Nuttall window: ±4 bins). On a quiet band that is a bright line one wire bin wide, exactly where the eye
//    goes. Better correction cannot be had without measuring the hardware; the line, however, is at a place we KNOW.
//
// ★★★ SO THE REPAIR IS DISPLAY-ONLY, NARROW AND PLACED BY ARITHMETIC, NOT BY SEARCHING:
//     - only the spectrum ROW is touched (the dB row each engine FFT hands onSpectrum / onZoomSpectrum) — never the IQ,
//       never a demodulator, a decoder, the raw IQ out or a listener's audio;
//     - only the bins around the physical DC (rtlCenter + hwOffsetHz() + the AFC's capture shift) — ±kHalfHz, never fewer
//       than the window's main lobe (kMinHalfBins) and never more than a 32nd of the row (a deep zoom's bins are a few Hz
//       wide, and a line is not a band);
//     - they are bridged by a straight line between the LOWER MEDIANS of the kEdgeBins bins just outside on each side — a
//       lower median so a carrier sitting beside the gap cannot pull the bridge up, and a straight line so the repair can
//       never invent a peak. Every bin outside the gap is left BIT-IDENTICAL.
// ★★★ THE WATERFALL AUTO-RANGE IS NOT TOUCHED (feedback_waterfall_autorange_untouchable): its code is unchanged and its
//     input differs only in the repaired bins — at the wire's 1024 bins over a full RSP span that is one bin or two, which the
//     auto-range's noise percentile and peak exclusion never reach (scripts/test_wf_dc_repair.ts runs the real
//     SignalProcessor over both and finds every range bit-identical).
// ★★ WHO (Stuart 12-03: "DC spikes affect several SDR types"): an OWNER OPTION, "Hide DC spike" (config dcRepair, Setup ›
//    the radio's hardware), ON by default and live, on every radio with a DC at a known place — an RTL (USB or rtl_tcp), an
//    RSP, a HackRF, an Airspy R2/Mini, a USRP (the shim's dcSpikeHz() > 0). Not an HF+, an RX888, a SpyServer, an Icom or a
//    relayed rtl_tcp stream (no spike of ours), nor the whole-radio modes; and not with the RSPdx's HDR live (no zero-IF in
//    the path: its output is a digital down-conversion, there is no DC line and a real carrier there must be drawn).
//    VIBE_DC_REPAIR=0 forces it off whatever the owner chose (an A/B: the picture exactly as before).
#pragma once

#include <algorithm>
#include <cmath>

namespace vibe {
namespace dcrepair {

/** ★ Half-width of the repair, Hz. Five 61 Hz bins at the RSP's 2 MS/s (32768-point FFT) — the Nuttall main lobe and one
 *  bin of wander — and the same five bins at any wider rate, where the minimum below takes over. */
constexpr double kHalfHz = 150.0;
/** ★ Never fewer than the window's main lobe (Nuttall: ±4 bins) plus one, whatever the bin width. */
constexpr int kMinHalfBins = 5;
/** ★ Bins either side of the gap that the bridge is measured from. */
constexpr int kEdgeBins = 4;

/** The inclusive bin range the repair would write, in an fftshifted row of `bins` (DC of the ROW at bins/2), for a DC
 *  sitting `dcFromRowCentreHz` from the row's centre. Empty (lo > hi) when nothing is to be done: no row, no bin width,
 *  or the DC outside the row altogether. */
struct Gap { int lo = 0, hi = -1; bool empty() const { return lo > hi; } };
inline Gap gapFor(int bins, double binHz, double dcFromRowCentreHz) {
    Gap g;
    if (bins < 4 * (kMinHalfBins + kEdgeBins) || !(binHz > 0.0) || !std::isfinite(dcFromRowCentreHz)) return g;
    const double c = bins / 2 + dcFromRowCentreHz / binHz;          // the DC, in (fractional) bins
    int half = (int)std::ceil(kHalfHz / binHz);
    half = std::max(kMinHalfBins, std::min(half, std::max(kMinHalfBins, bins / 32)));
    const long long lo = (long long)std::floor(c) - half, hi = (long long)std::ceil(c) + half;
    if (hi < 0 || lo >= bins) return g;                              // not in this row: nothing to draw over
    g.lo = (int)std::max(0LL, lo);
    g.hi = (int)std::min((long long)bins - 1, hi);
    return g;
}

/** The lower median of row[a..b] (inclusive, clipped to the row); NAN when the range is empty. */
inline float lowerMedian(const float* row, int bins, int a, int b) {
    a = std::max(a, 0); b = std::min(b, bins - 1);
    if (a > b) return NAN;
    float v[kEdgeBins];
    int n = 0;
    for (int i = a; i <= b && n < kEdgeBins; i++) v[n++] = row[i];
    std::sort(v, v + n);
    return v[(n - 1) / 2];
}

/** ★ Repairs `row` in place (see the header). Returns the gap it wrote, empty when it wrote nothing. */
inline Gap repair(float* row, int bins, double binHz, double dcFromRowCentreHz) {
    const Gap g = gapFor(bins, binHz, dcFromRowCentreHz);
    if (g.empty()) return g;
    float L = lowerMedian(row, bins, g.lo - kEdgeBins, g.lo - 1);
    float R = lowerMedian(row, bins, g.hi + 1, g.hi + kEdgeBins);
    if (std::isnan(L) && std::isnan(R)) return Gap{};               // the gap is the whole row: leave it alone
    if (std::isnan(L)) L = R;                                        // at an edge: flat from the side that exists
    if (std::isnan(R)) R = L;
    const int span = g.hi - g.lo + 2;                                // from bin lo-1 (L) to bin hi+1 (R)
    for (int i = g.lo; i <= g.hi; i++) {
        const float t = (float)(i - g.lo + 1) / (float)span;
        row[i] = L + (R - L) * t;
    }
    return g;
}

}  // namespace dcrepair
}  // namespace vibe
