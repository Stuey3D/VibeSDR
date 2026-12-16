#pragma once
// vibe_wide_window.h — the WIDE waterfall row's window, applied IN FREQUENCY (Stuart 12-13/12-16).
//
// The wide row comes off the channelizer's forward FFT, which must stay UNWINDOWED (overlap-save fast convolution; every
// listener and decoder takes those bins as they are). Unwindowed = a rectangular window, whose sidelobes fall only 6 dB an
// octave: zoomed out, a strong MW carrier grew skirts tens of kHz wide ("Christmas trees") and hid the weak signals beside
// it. The zoomed-in view is its own Nuttall FFT, so only the wide row had it.
//
// A window on the samples is a short convolution across the bins, so the row gets a 4-term Blackman-Harris (−92 dB
// sidelobes) for 7 real taps a bin, at the row rate only — no second FFT. For the PERIODIC window
//   w[t] = a0 − a1·cos(2πt/N) + a2·cos(4πt/N) − a3·cos(6πt/N)
//   Y[k] = a0·X[k] − a1/2·(X[k−1] + X[k+1]) + a2/2·(X[k−2] + X[k+2]) − a3/2·(X[k−3] + X[k+3])   (indices mod N — exact)
// Used by local_sdr_shim.cpp emitWideFromBins and by vibeserver/test-varatag.cpp (the tagger reads this row).
#include <complex>

namespace vibe::widewin {

constexpr float kA0 = 0.35875f, kA1 = 0.48829f, kA2 = 0.14128f, kA3 = 0.01168f;
/** −20·log10(a0): the coherent gain the window costs a carrier's peak — added back so a peak reads as it did unwindowed. */
constexpr float kCoherentDb = 8.9037f;

/** |Y[k]|² of bin k (natural FFT order, 0 … n−1), the 4-term Blackman-Harris window applied in frequency. */
inline float bhPower(const std::complex<float>* x, int n, int k) {
    constexpr float c0 = kA0, c1 = -kA1 * 0.5f, c2 = kA2 * 0.5f, c3 = -kA3 * 0.5f;
    const int k1m = k >= 1 ? k - 1 : k - 1 + n, k1p = k + 1 < n ? k + 1 : k + 1 - n;
    const int k2m = k >= 2 ? k - 2 : k - 2 + n, k2p = k + 2 < n ? k + 2 : k + 2 - n;
    const int k3m = k >= 3 ? k - 3 : k - 3 + n, k3p = k + 3 < n ? k + 3 : k + 3 - n;
    const float re = c0 * x[k].real() + c1 * (x[k1m].real() + x[k1p].real())
                   + c2 * (x[k2m].real() + x[k2p].real()) + c3 * (x[k3m].real() + x[k3p].real());
    const float im = c0 * x[k].imag() + c1 * (x[k1m].imag() + x[k1p].imag())
                   + c2 * (x[k2m].imag() + x[k2p].imag()) + c3 * (x[k3m].imag() + x[k3p].imag());
    return re * re + im * im;
}

}  // namespace vibe::widewin
