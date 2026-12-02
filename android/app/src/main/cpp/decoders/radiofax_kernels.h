// radiofax_kernels.h — the WEFAX receiver's vector inner loops (radiofax.cpp), each beside its scalar reference so
// test-wefax-demod can hold the NEON (armv7 + aarch64) and SSE2 paths to it. Written for VibeSDR, clean-room
// (docs/v12/CLEAN-WEFAX-SSTV.md). The project's one SIMD switch is vibedsp/simd_internal.h (VIBE_NEON / VIBE_SSE,
// VIBE_FORCE_SCALAR builds the fallback anywhere); its 4-wide atan2 and dot products are reused, not re-derived.
#pragma once

#include "../vibedsp/simd_internal.h"

#include <cmath>

namespace vibe {
namespace rfx {

/** The FM discriminator: out[i] = the phase step from z[i] to z[i+1], radians in (−π, π].
 *  `z` holds n+1 complex samples, interleaved re/im. arg(z[i+1] · conj(z[i])) — the product's angle is the step, so no
 *  unwrapping is needed as long as the instantaneous frequency stays inside ± half the output rate (it does: the
 *  band-pass keeps it within ~600 … 3200 Hz at ~12 kHz). Uses vibedsp's 7th-order atan2 (~1e-6 rad). */
static inline void phaseSteps(const float* z, float* out, int n) {
    int i = 0;
#if VIBE_NEON
    for (; i + 4 <= n; i += 4) {
        const float32x4x2_t a = vld2q_f32(z + 2 * i);        // z[i]   … z[i+3]
        const float32x4x2_t b = vld2q_f32(z + 2 * i + 2);    // z[i+1] … z[i+4]
        // b · conj(a) = (br·ar + bi·ai) + j(bi·ar − br·ai)
        const float32x4_t re = vmlaq_f32(vmulq_f32(b.val[0], a.val[0]), b.val[1], a.val[1]);
        const float32x4_t im = vmlsq_f32(vmulq_f32(b.val[1], a.val[0]), b.val[0], a.val[1]);
        vst1q_f32(out + i, vibedsp::fastAtan2q(im, re));
    }
#elif VIBE_SSE
    for (; i + 4 <= n; i += 4) {
        __m128 ar, ai, br, bi;
        vibedsp::sseLoad2(z + 2 * i, ar, ai);
        vibedsp::sseLoad2(z + 2 * i + 2, br, bi);
        const __m128 re = _mm_add_ps(_mm_mul_ps(br, ar), _mm_mul_ps(bi, ai));
        const __m128 im = _mm_sub_ps(_mm_mul_ps(bi, ar), _mm_mul_ps(br, ai));
        _mm_storeu_ps(out + i, vibedsp::fastAtan2q(im, re));
    }
#endif
    for (; i < n; ++i) {
        const float ar = z[2 * i], ai = z[2 * i + 1], br = z[2 * i + 2], bi = z[2 * i + 3];
        out[i] = vibedsp::fastAtan2(bi * ar - br * ai, br * ar + bi * ai);
    }
}

/** Reference for phaseSteps: the same product, std::atan2 in double. */
static inline void phaseStepsRef(const float* z, float* out, int n) {
    for (int i = 0; i < n; ++i) {
        const double ar = z[2 * i], ai = z[2 * i + 1], br = z[2 * i + 2], bi = z[2 * i + 3];
        out[i] = (float)std::atan2(bi * ar - br * ai, br * ar + bi * ai);
    }
}

/** Phase steps → grey, clamped to [lo, hi]: out[i] = clamp(step[i]·scale + offset). In place is fine. */
static inline void stepsToGrey(const float* s, float* out, int n, float scale, float offset, float lo, float hi) {
    int i = 0;
#if VIBE_NEON
    const float32x4_t sc = vdupq_n_f32(scale), of = vdupq_n_f32(offset), l = vdupq_n_f32(lo), h = vdupq_n_f32(hi);
    for (; i + 4 <= n; i += 4) vst1q_f32(out + i, vminq_f32(h, vmaxq_f32(l, vmlaq_f32(of, vld1q_f32(s + i), sc))));
#elif VIBE_SSE
    const __m128 sc = _mm_set1_ps(scale), of = _mm_set1_ps(offset), l = _mm_set1_ps(lo), h = _mm_set1_ps(hi);
    for (; i + 4 <= n; i += 4) _mm_storeu_ps(out + i, _mm_min_ps(h, _mm_max_ps(l, vibedsp::sseMla(of, _mm_loadu_ps(s + i), sc))));
#endif
    for (; i < n; ++i) { const float g = offset + s[i] * scale; out[i] = g < lo ? lo : (g > hi ? hi : g); }
}

/** out[i] = (a[i] − m) · w[i] — a line, its mean removed, under the analysis window. */
static inline void centreWindow(const float* a, const float* w, float m, float* out, int n) {
    int i = 0;
#if VIBE_NEON
    const float32x4_t mv = vdupq_n_f32(m);
    for (; i + 4 <= n; i += 4) vst1q_f32(out + i, vmulq_f32(vsubq_f32(vld1q_f32(a + i), mv), vld1q_f32(w + i)));
#elif VIBE_SSE
    const __m128 mv = _mm_set1_ps(m);
    for (; i + 4 <= n; i += 4) _mm_storeu_ps(out + i, _mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(a + i), mv), _mm_loadu_ps(w + i)));
#endif
    for (; i < n; ++i) out[i] = (a[i] - m) * w[i];
}

/** Σ a[i] — two accumulators (see vibedsp::dotReal on why). */
static inline float sum(const float* a, int n) {
    int i = 0;
#if VIBE_NEON
    float32x4_t s0 = vdupq_n_f32(0.0f), s1 = vdupq_n_f32(0.0f);
    for (; i + 8 <= n; i += 8) { s0 = vaddq_f32(s0, vld1q_f32(a + i)); s1 = vaddq_f32(s1, vld1q_f32(a + i + 4)); }
    float s = vaddvq_f32(vaddq_f32(s0, s1));
#elif VIBE_SSE
    __m128 s0 = _mm_setzero_ps(), s1 = _mm_setzero_ps();
    for (; i + 8 <= n; i += 8) { s0 = _mm_add_ps(s0, _mm_loadu_ps(a + i)); s1 = _mm_add_ps(s1, _mm_loadu_ps(a + i + 4)); }
    float s = vibedsp::sseAddv(_mm_add_ps(s0, s1));
#else
    float s0 = 0, s1 = 0, s2 = 0, s3 = 0;
    for (; i + 4 <= n; i += 4) { s0 += a[i]; s1 += a[i + 1]; s2 += a[i + 2]; s3 += a[i + 3]; }
    float s = (s0 + s1) + (s2 + s3);
#endif
    for (; i < n; ++i) s += a[i];
    return s;
}

} // namespace rfx
} // namespace vibe
