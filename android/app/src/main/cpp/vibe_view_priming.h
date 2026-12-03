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

}}  // namespace vibe::viewprime
