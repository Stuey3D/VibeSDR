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
#include <algorithm>
#include <complex>
#include "vibedsp/simd_internal.h"   // powerToDb / powerToDbq — the waterfall's fast dB, scalar and 4-wide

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

/** ★★ 12-18 ONE WHOLE BLOCK OF THE WIDE ROW, ADDED INTO `sum` IN DISPLAY ORDER (sum[i] += dB of bin (i + n/2) mod n) — the
 *  windowed power, × scale, to dB, + calDb. The same sum emitWideFromBins built a bin at a time, 4 bins at a time.
 *  WHY (Stuart 12-18, the RSP1B beside the Air at 4.0–4.75 MHz: "the RSP1B looks really grainy"): the CPU front end averages
 *  only the blocks that fit in VIBE_WIDE_AVG_PCT (3 %) of real time, and std::log10 + a modulo per bin per block made that
 *  ~10 blocks a row on the Lenovo against the Air's ~130 on the GPU — a floor rough by ±2–3 dB. The cost a block is what
 *  sets the count, so it is the cost that is cut: no wrap test inside the run, and the waterfall's own fast log (≤0.001 dB
 *  from log10 — measured, b.cpp 12-18), so the same 3 % buys several times the blocks.
 *  ★ The 3 bins at each end of the natural order wrap; they take the scalar bhPower, as before. */
inline void bhDbAccum(const std::complex<float>* x, int n, float scale, float calDb, float* sum) {
    const int half = n / 2;
    const float* z = reinterpret_cast<const float*>(x);
    auto scalarAt = [&](int k) { return vibedsp::powerToDb(bhPower(x, n, k) * scale) + calDb; };
    auto outOf = [&](int k) { return k >= half ? k - half : k + half; };   // display index of natural bin k
    // the wrapped ends
    for (int k = 0; k < 3 && k < n; k++) sum[outOf(k)] += scalarAt(k);
    for (int k = std::max(3, n - 3); k < n; k++) sum[outOf(k)] += scalarAt(k);
    // the interior [3, n-3), in the two runs where display order is contiguous: [3, half) and [half, n-3)
    auto run = [&](int k0, int k1) {
        int k = k0;
#if VIBE_NEON
        constexpr float c0 = kA0, c1 = -kA1 * 0.5f, c2 = kA2 * 0.5f, c3 = -kA3 * 0.5f;
        const float32x4_t sc = vdupq_n_f32(scale), cal = vdupq_n_f32(calDb);
        for (; k + 4 <= k1; k += 4) {
            const float32x4x2_t m3 = vld2q_f32(z + 2 * (k - 3)), m2 = vld2q_f32(z + 2 * (k - 2)), m1 = vld2q_f32(z + 2 * (k - 1));
            const float32x4x2_t a0 = vld2q_f32(z + 2 * k);
            const float32x4x2_t p1 = vld2q_f32(z + 2 * (k + 1)), p2 = vld2q_f32(z + 2 * (k + 2)), p3 = vld2q_f32(z + 2 * (k + 3));
            float32x4_t re = vmulq_n_f32(a0.val[0], c0), im = vmulq_n_f32(a0.val[1], c0);
            re = vmlaq_n_f32(re, vaddq_f32(m1.val[0], p1.val[0]), c1); im = vmlaq_n_f32(im, vaddq_f32(m1.val[1], p1.val[1]), c1);
            re = vmlaq_n_f32(re, vaddq_f32(m2.val[0], p2.val[0]), c2); im = vmlaq_n_f32(im, vaddq_f32(m2.val[1], p2.val[1]), c2);
            re = vmlaq_n_f32(re, vaddq_f32(m3.val[0], p3.val[0]), c3); im = vmlaq_n_f32(im, vaddq_f32(m3.val[1], p3.val[1]), c3);
            const float32x4_t pw = vmulq_f32(vmlaq_f32(vmulq_f32(re, re), im, im), sc);
            float* o = sum + outOf(k);
            vst1q_f32(o, vaddq_f32(vld1q_f32(o), vaddq_f32(vibedsp::powerToDbq(pw), cal)));
        }
#elif VIBE_SSE
        constexpr float c0 = kA0, c1 = -kA1 * 0.5f, c2 = kA2 * 0.5f, c3 = -kA3 * 0.5f;
        const __m128 sc = _mm_set1_ps(scale), cal = _mm_set1_ps(calDb);
        const __m128 C0 = _mm_set1_ps(c0), C1 = _mm_set1_ps(c1), C2 = _mm_set1_ps(c2), C3 = _mm_set1_ps(c3);
        for (; k + 4 <= k1; k += 4) {
            __m128 r[7], i_[7];
            for (int d = 0; d < 7; d++) vibedsp::sseLoad2(z + 2 * (k - 3 + d), r[d], i_[d]);
            __m128 re = _mm_mul_ps(r[3], C0), im = _mm_mul_ps(i_[3], C0);
            re = _mm_add_ps(re, _mm_mul_ps(_mm_add_ps(r[2], r[4]), C1)); im = _mm_add_ps(im, _mm_mul_ps(_mm_add_ps(i_[2], i_[4]), C1));
            re = _mm_add_ps(re, _mm_mul_ps(_mm_add_ps(r[1], r[5]), C2)); im = _mm_add_ps(im, _mm_mul_ps(_mm_add_ps(i_[1], i_[5]), C2));
            re = _mm_add_ps(re, _mm_mul_ps(_mm_add_ps(r[0], r[6]), C3)); im = _mm_add_ps(im, _mm_mul_ps(_mm_add_ps(i_[0], i_[6]), C3));
            const __m128 pw = _mm_mul_ps(_mm_add_ps(_mm_mul_ps(re, re), _mm_mul_ps(im, im)), sc);
            float* o = sum + outOf(k);
            _mm_storeu_ps(o, _mm_add_ps(_mm_loadu_ps(o), _mm_add_ps(vibedsp::powerToDbq(pw), cal)));
        }
#endif
        for (; k < k1; k++) sum[outOf(k)] += scalarAt(k);
    };
    if (n >= 8) { run(3, half); run(half, n - 3); }
    else for (int k = 3; k < n - 3; k++) sum[outOf(k)] += scalarAt(k);
}

}  // namespace vibe::widewin
