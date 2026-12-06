// VibeSDR V12 — synchronous AM (SAM, SAM-U/L, ECSS-U/L), AM stereo (C-QUAM compatible) and AM auto
// bandwidth. Original VibeSDR code, written from the published descriptions of each technique; no GPL
// source was copied. See SyncAm in vibedsp.h for the design and docs/v12/AM-SYNC.md for the measurements.
#include "vibedsp.h"
#include "simd_internal.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace vibedsp {

namespace {
inline float poleFor(double rate, double cornerHz) {          // one-pole coefficient for a corner
    return (float)(1.0 - std::exp(-2.0 * M_PI * cornerHz / std::max(1.0, rate)));
}
inline float poleTau(double rate, double tauSec) {             // one-pole coefficient for a time constant
    return (float)(1.0 - std::exp(-1.0 / std::max(1e-9, rate * tauSec)));
}
/** Σ x — four lanes where the build allows. */
inline float sumBlock(const float* x, int n) {
    int i = 0; float s = 0.0f;
#if VIBE_NEON
    float32x4_t a = vdupq_n_f32(0.0f);
    for (; i + 4 <= n; i += 4) a = vaddq_f32(a, vld1q_f32(x + i));
    s = vaddvq_f32(a);
#elif VIBE_SSE
    __m128 a = _mm_setzero_ps();
    for (; i + 4 <= n; i += 4) a = _mm_add_ps(a, _mm_loadu_ps(x + i));
    s = sseAddv(a);
#endif
    for (; i < n; ++i) s += x[i];
    return s;
}
/** DSB's phase detector input: Σ(I² − Q²), Σ 2IQ (= y², re and im) and Σ(I² + Q²) — four lanes where the build allows. */
inline void sqSums(const float* yI, const float* yQ, int n, float& a, float& b, float& p) {
    int i = 0; float sa = 0.0f, sb = 0.0f, sp = 0.0f;
#if VIBE_NEON
    float32x4_t va = vdupq_n_f32(0.0f), vb = va, vp = va;
    for (; i + 4 <= n; i += 4) {
        const float32x4_t x = vld1q_f32(yI + i), y = vld1q_f32(yQ + i);
        const float32x4_t xx = vmulq_f32(x, x), yy = vmulq_f32(y, y);
        va = vaddq_f32(va, vsubq_f32(xx, yy)); vp = vaddq_f32(vp, vaddq_f32(xx, yy)); vb = vmlaq_f32(vb, x, y);
    }
    sa = vaddvq_f32(va); sb = 2.0f * vaddvq_f32(vb); sp = vaddvq_f32(vp);
#elif VIBE_SSE
    __m128 va = _mm_setzero_ps(), vb = va, vp = va;
    for (; i + 4 <= n; i += 4) {
        const __m128 x = _mm_loadu_ps(yI + i), y = _mm_loadu_ps(yQ + i);
        const __m128 xx = _mm_mul_ps(x, x), yy = _mm_mul_ps(y, y);
        va = _mm_add_ps(va, _mm_sub_ps(xx, yy)); vp = _mm_add_ps(vp, _mm_add_ps(xx, yy)); vb = _mm_add_ps(vb, _mm_mul_ps(x, y));
    }
    sa = sseAddv(va); sb = 2.0f * sseAddv(vb); sp = sseAddv(vp);
#endif
    for (; i < n; ++i) { const float x = yI[i], y = yQ[i]; sa += x * x - y * y; sb += 2.0f * x * y; sp += x * x + y * y; }
    a += sa; b += sb; p += sp;
}
/** out[i] = (x[i] − d[i])·g[i] — DSB's in-phase arm with the carrier DC removed, levelled. In place allowed (out = x). */
inline void subMul(const float* x, const float* d, const float* g, float* out, int n) {
    int i = 0;
#if VIBE_NEON
    for (; i + 4 <= n; i += 4) vst1q_f32(out + i, vmulq_f32(vsubq_f32(vld1q_f32(x + i), vld1q_f32(d + i)), vld1q_f32(g + i)));
#elif VIBE_SSE
    for (; i + 4 <= n; i += 4) _mm_storeu_ps(out + i, _mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(x + i), _mm_loadu_ps(d + i)), _mm_loadu_ps(g + i)));
#endif
    for (; i < n; ++i) out[i] = (x[i] - d[i]) * g[i];
}
/** out[i] = a + (b − a)·(p0 + i + 1)/K — the per-sample ramp of a value updated once per sub-block. */
inline void rampFill(float* out, int n, float a, float b, int p0, int K) {
    const float d = (b - a) / (float)K;
    const float base = a + d * (float)(p0 + 1);
    int i = 0;
#if VIBE_NEON
    const float idx[4] = { 0.0f, 1.0f, 2.0f, 3.0f };
    float32x4_t v = vmlaq_n_f32(vdupq_n_f32(base), vld1q_f32(idx), d);
    const float32x4_t inc = vdupq_n_f32(4.0f * d);
    for (; i + 4 <= n; i += 4) { vst1q_f32(out + i, v); v = vaddq_f32(v, inc); }
#elif VIBE_SSE
    __m128 v = _mm_add_ps(_mm_set1_ps(base), _mm_mul_ps(_mm_setr_ps(0.0f, 1.0f, 2.0f, 3.0f), _mm_set1_ps(d)));
    const __m128 inc = _mm_set1_ps(4.0f * d);
    for (; i + 4 <= n; i += 4) { _mm_storeu_ps(out + i, v); v = _mm_add_ps(v, inc); }
#endif
    for (; i < n; ++i) out[i] = base + d * (float)i;
}
/** The coherent combine: id = (I − dcI), ed = (|z| − dcE); U = id − hq, L = id + hq. */
inline void sideSplit(const float* iD, const float* dcI, const float* hq, float* u, float* l, int n) {
    int i = 0;
#if VIBE_NEON
    for (; i + 4 <= n; i += 4) {
        const float32x4_t id = vsubq_f32(vld1q_f32(iD + i), vld1q_f32(dcI + i)), h = vld1q_f32(hq + i);
        vst1q_f32(u + i, vsubq_f32(id, h)); vst1q_f32(l + i, vaddq_f32(id, h));
    }
#elif VIBE_SSE
    for (; i + 4 <= n; i += 4) {
        const __m128 id = _mm_sub_ps(_mm_loadu_ps(iD + i), _mm_loadu_ps(dcI + i)), h = _mm_loadu_ps(hq + i);
        _mm_storeu_ps(u + i, _mm_sub_ps(id, h)); _mm_storeu_ps(l + i, _mm_add_ps(id, h));
    }
#endif
    for (; i < n; ++i) { const float id = iD[i] - dcI[i]; u[i] = id - hq[i]; l[i] = id + hq[i]; }
}
/** out = a·u + (1−a)·l (in place into u). */
inline void mix2(float* u, const float* l, float a, int n) {
    const float b = 1.0f - a;
    int i = 0;
#if VIBE_NEON
    for (; i + 4 <= n; i += 4) vst1q_f32(u + i, vmlaq_n_f32(vmulq_n_f32(vld1q_f32(u + i), a), vld1q_f32(l + i), b));
#elif VIBE_SSE
    const __m128 av = _mm_set1_ps(a), bv = _mm_set1_ps(b);
    for (; i + 4 <= n; i += 4) _mm_storeu_ps(u + i, _mm_add_ps(_mm_mul_ps(_mm_loadu_ps(u + i), av), _mm_mul_ps(_mm_loadu_ps(l + i), bv)));
#endif
    for (; i < n; ++i) u[i] = a * u[i] + b * l[i];
}
/** out[i] = env + bl·(coh − env), env = (ed − dcE)·g, coh = c·g. */
inline void blendOut(const float* c, const float* ed, const float* dcE, const float* g, const float* bl, float* out, int n) {
    int i = 0;
#if VIBE_NEON
    for (; i + 4 <= n; i += 4) {
        const float32x4_t gv = vld1q_f32(g + i);
        const float32x4_t ev = vmulq_f32(vsubq_f32(vld1q_f32(ed + i), vld1q_f32(dcE + i)), gv);
        const float32x4_t cv = vmulq_f32(vld1q_f32(c + i), gv);
        vst1q_f32(out + i, vmlaq_f32(ev, vld1q_f32(bl + i), vsubq_f32(cv, ev)));
    }
#elif VIBE_SSE
    for (; i + 4 <= n; i += 4) {
        const __m128 gv = _mm_loadu_ps(g + i);
        const __m128 ev = _mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(ed + i), _mm_loadu_ps(dcE + i)), gv);
        const __m128 cv = _mm_mul_ps(_mm_loadu_ps(c + i), gv);
        _mm_storeu_ps(out + i, _mm_add_ps(ev, _mm_mul_ps(_mm_loadu_ps(bl + i), _mm_sub_ps(cv, ev))));
    }
#endif
    for (; i < n; ++i) { const float ev = (ed[i] - dcE[i]) * g[i]; const float cv = c[i] * g[i]; out[i] = ev + bl[i] * (cv - ev); }
}
/** C-QUAM-compatible decode, four at a time: S = (|y| − dcE)·g, D = |y|·Q/max(I, |y|/4)·g. */
inline void cquamDecode(const cf32* y, const float* dcE, const float* g, float* s, float* d, int n) {
    const float* f = reinterpret_cast<const float*>(y);
    int i = 0;
#if VIBE_NEON
    const float32x4_t q4 = vdupq_n_f32(0.25f), tiny = vdupq_n_f32(1e-20f);
    for (; i + 4 <= n; i += 4) {
        const float32x4x2_t v = vld2q_f32(f + 2 * i);
        const float32x4_t m2 = vmlaq_f32(vmulq_f32(v.val[0], v.val[0]), v.val[1], v.val[1]);
        // |y| = m2·rsqrt(m2), two Newton steps (the scalar path uses sqrt; agreement checked by the test)
        float32x4_t r = vrsqrteq_f32(vmaxq_f32(m2, tiny));
        r = vmulq_f32(r, vrsqrtsq_f32(vmulq_f32(vmaxq_f32(m2, tiny), r), r));
        r = vmulq_f32(r, vrsqrtsq_f32(vmulq_f32(vmaxq_f32(m2, tiny), r), r));
        const float32x4_t mag = vmulq_f32(m2, r);
        const float32x4_t gv = vld1q_f32(g + i);
        vst1q_f32(s + i, vmulq_f32(vsubq_f32(mag, vld1q_f32(dcE + i)), gv));
        const float32x4_t den = vmaxq_f32(v.val[0], vmaxq_f32(vmulq_f32(mag, q4), tiny));
        float32x4_t rec = vrecpeq_f32(den);
        rec = vmulq_f32(rec, vrecpsq_f32(den, rec));
        rec = vmulq_f32(rec, vrecpsq_f32(den, rec));
        vst1q_f32(d + i, vmulq_f32(vmulq_f32(vmulq_f32(mag, v.val[1]), rec), gv));
    }
#elif VIBE_SSE
    const __m128 q4 = _mm_set1_ps(0.25f), tiny = _mm_set1_ps(1e-20f);
    for (; i + 4 <= n; i += 4) {
        __m128 re, im; sseLoad2(f + 2 * i, re, im);
        const __m128 mag = _mm_sqrt_ps(_mm_add_ps(_mm_mul_ps(re, re), _mm_mul_ps(im, im)));
        const __m128 gv = _mm_loadu_ps(g + i);
        _mm_storeu_ps(s + i, _mm_mul_ps(_mm_sub_ps(mag, _mm_loadu_ps(dcE + i)), gv));
        const __m128 den = _mm_max_ps(re, _mm_max_ps(_mm_mul_ps(mag, q4), tiny));
        _mm_storeu_ps(d + i, _mm_mul_ps(_mm_div_ps(_mm_mul_ps(mag, im), den), gv));
    }
#endif
    for (; i < n; ++i) {
        const float re = f[2 * i], im = f[2 * i + 1];
        const float mag = std::sqrt(re * re + im * im);
        s[i] = (mag - dcE[i]) * g[i];
        const float den = std::max(re, std::max(mag * 0.25f, 1e-20f));
        d[i] = mag * im / den * g[i];
    }
}
}  // namespace

// ── biquads ──────────────────────────────────────────────────────────────────
void SyncAm::Biq::lp(double fs, double f, double q) {
    const double w0 = 2.0 * M_PI * std::min(f, fs * 0.49) / fs;
    const double c = std::cos(w0), al = std::sin(w0) / (2.0 * q), a0 = 1.0 + al;
    b0 = (float)((1.0 - c) * 0.5 / a0); b1 = (float)((1.0 - c) / a0); b2 = b0;
    a1 = (float)(-2.0 * c / a0); a2 = (float)((1.0 - al) / a0);
}
void SyncAm::Biq::notch(double fs, double f, double q) {
    const double w0 = 2.0 * M_PI * std::min(f, fs * 0.49) / fs;
    const double c = std::cos(w0), al = std::sin(w0) / (2.0 * q), a0 = 1.0 + al;
    b0 = (float)(1.0 / a0); b1 = (float)(-2.0 * c / a0); b2 = b0;
    a1 = (float)(-2.0 * c / a0); a2 = (float)((1.0 - al) / a0);
}
void SyncAm::Lp8::design(double fs, double fc) {
    if (fc == f) return;      // ★ the states are KEPT across a redesign: no restart transient
    f = (float)fc;
    // 8th-order Butterworth: Q_k = 1 / (2 cos((2k−1)π/16))
    static const double kQ[4] = { 0.50979558, 0.60134489, 0.89997622, 2.56291545 };
    for (int k = 0; k < 4; ++k) s[k].lp(fs, fc, kQ[k]);
}
/* ★★ b101 AUTO'S CUT AS STEEP AS THE LISTENER'S OWN (Stuart 12-03 14:55, 6130 kHz SAM: "it's saying 4.3 but the
 *  audio hasn't changed" — and "4.3 manually set is avoiding it too"). AUTO cut with an 8th-order Butterworth: −3 dB at
 *  the label, only 11 dB down at the 5 kHz-raster carrier from a 4.3 kHz edge. The listener's own width is the chain's
 *  FIR — on the same capture its 4.3 kHz leaves the carrier's whistle 31.5 dB under the programme, AUTO's 4.0 only 7.5 dB.
 *  So the same label did not mean the same filter. Now a 12th-order Chebyshev type I, 0.1 dB ripple, flat to the label:
 *  ~37 dB down at 1.16 × fc (5.0 kHz from 4.3), ~50 dB at 1.25 ×. Six biquads (twelve multiply-adds a sample more than
 *  the Butterworth at ~26 kS/s: ~0.3 M MAC/s a listener — nothing on a Pi 2 next to the Hilbert). Poles: the analogue
 *  prototype's, s_k = −sinh(v)·sin θ_k + j·cosh(v)·cos θ_k, θ_k = (2k−1)π/2n, v = asinh(1/ε)/n; each conjugate pair a
 *  low-pass section with ω0 = |s_k|·fc and Q = |s_k| / (2·sinh(v)·sin θ_k), bilinear (RBJ), states kept across a redesign
 *  as the edge glides. */
double SyncAm::LpCut::eps2() { return std::pow(10.0, kRippleDb / 10.0) - 1.0; }
void SyncAm::LpCut::design(double fs, double fc) {
    if (fc == f) return;
    f = (float)fc;
    const int n = kOrder;
    const double v = std::asinh(1.0 / std::sqrt(eps2())) / n;
    for (int k = 1; k <= n / 2; ++k) {
        const double th = (2.0 * k - 1.0) * M_PI / (2.0 * n);
        const double re = std::sinh(v) * std::sin(th), im = std::cosh(v) * std::cos(th);
        const double mag = std::sqrt(re * re + im * im);
        s[k - 1].lp(fs, fc * mag, mag / (2.0 * re));
    }
}
void SyncAm::LpCut::run(float* x, int n) {
    for (auto& b : s) {
        float z1 = b.z1, z2 = b.z2;
        const float b0 = b.b0, b1 = b.b1, b2 = b.b2, a1 = b.a1, a2 = b.a2;
        for (int i = 0; i < n; ++i) { const float y = b0 * x[i] + z1; z1 = b1 * x[i] - a1 * y + z2; z2 = b2 * x[i] - a2 * y; x[i] = y; }
        b.z1 = std::isfinite(z1) ? z1 : 0.0f; b.z2 = std::isfinite(z2) ? z2 : 0.0f;
    }
}
double SyncAm::LpCut::attenDb(double fr, double fc) {
    const double x = fr / fc;
    const double t = x <= 1.0 ? std::cos(kOrder * std::acos(x)) : std::cosh(kOrder * std::acosh(x));
    return 10.0 * std::log10(1.0 + eps2() * t * t);
}
double SyncAm::LpCut::edgeFor(double fr, double db) {
    const double t = std::sqrt((std::pow(10.0, db / 10.0) - 1.0) / eps2());
    return fr / std::cosh(std::acosh(std::max(1.0, t)) / kOrder);
}
void SyncAm::Lp8::run(float* x, int n) {
    for (auto& b : s) {
        float z1 = b.z1, z2 = b.z2;
        const float b0 = b.b0, b1 = b.b1, b2 = b.b2, a1 = b.a1, a2 = b.a2;
        for (int i = 0; i < n; ++i) { const float y = b0 * x[i] + z1; z1 = b1 * x[i] - a1 * y + z2; z2 = b2 * x[i] - a2 * y; x[i] = y; }
        b.z1 = std::isfinite(z1) ? z1 : 0.0f; b.z2 = std::isfinite(z2) ? z2 : 0.0f;
    }
}

SyncAm::SyncAm() = default;
SyncAm::~SyncAm() = default;

void SyncAm::configure(Det d, double rate, double userEdgeHz) {
    det_ = d; fs_ = rate;
    autoMax_ = 0.0f;   // ★ b101 wide auto: off until setAutoRange (the pipeline builds AUTO's channel and says so)
    userEdge_ = std::max(200.0, std::min(userEdgeHz, rate * 0.45));
    const double fu = rate / K, T = 1.0 / fu;
    auto gains = [&](double fnHz, float& kp, float& ki) {
        const double wn = 2.0 * M_PI * fnHz * T, zeta = 0.7071;
        kp = (float)(2.0 * zeta * wn); ki = (float)(wn * wn);
    };
    gains(20.0, kpAcq_, kiAcq_);
    // ★ STEREO tracks slower: the loop must not follow the 25 Hz pilot or the bass of L−R.
    /* ★ DSB tracks at 2 Hz: its phase comes from the sidebands, and on skywave selective fading makes them disagree a
     *  little all the time — a slower loop averages that instead of following it (measured on 6130/6150 off air: the
     *  readout ±2.5 Hz at 5 Hz, ±1.3 at 2 Hz; the synthetic selective fade's worst second 15.8 → 22.4 dB SINAD).
     *  The y² low-pass stays at 30 Hz: at 10 the lock readout fell out in speech pauses. */
    gains(d == Det::STEREO ? 2.5 : d == Det::DSB ? 2.0 : 5.0, kpTrk_, kiTrk_);
    aLpAcq_ = poleFor(fu, 120.0);
    aLpTrk_ = poleFor(fu, d == Det::STEREO ? 10.0 : 30.0);
    aRef_  = poleTau(fu, 0.5);
    aLock_ = poleTau(fu, 0.3);
    aDc_   = poleFor(fu, 20.0);
    aLvl_  = poleTau(fu, 2.0);
    aLvlUp_ = poleTau(fu, 0.3);
    aBlUp_ = poleTau(fu, 0.15);
    aBlDn_ = poleTau(fu, 0.30);
    aPil_  = poleTau(fu, 0.25);
    aSep_  = poleTau(rate, 0.3);
    pilotStep_ = (float)(2.0 * M_PI * 25.0 / fu);
    // ★ DSB: the lock range is the dial ±250 Hz (the search below); the loop may follow a drift a little past it
    maxOmega_ = 2.0 * M_PI * (d == Det::DSB ? 320.0 : 1200.0) / rate * K;
    // acquisition: ~0.1 s of signal (DSB ≥ 0.15 s: y²'s line sits on the programme's own m² spectrum, so finer bins)
    acqN_ = 1024; while (acqN_ < rate * (d == Det::DSB ? 0.15 : 0.1) && acqN_ < 16384) acqN_ *= 2;
    acqPow_.assign(d == Det::DSB ? (size_t)acqN_ : 0, 0.0f); acqAvg_ = 0;
    acqFft_ = std::make_unique<ComplexFFT>(acqN_);
    acqBuf_.assign((size_t)acqN_, cf32(0, 0)); acqOut_.assign((size_t)acqN_, cf32(0, 0));
    // Hilbert: lower passband edge ~150 Hz (3·fs/N for the Blackman window), capped for cost.
    hM_ = 0; hTaps_.clear();
    if (coherent() && d != Det::DSB) {         // ★ DSB is the in-phase arm alone: no sideband split, no Hilbert
        hM_ = std::max(31, std::min(511, (int)std::lround(rate / 100.0)));
        if ((hM_ & 1) == 0) ++hM_;
        for (int m = 1; m <= hM_; m += 2) {
            const double w = 0.42 + 0.5 * std::cos(M_PI * m / (hM_ + 1)) + 0.08 * std::cos(2.0 * M_PI * m / (hM_ + 1));
            hTaps_.push_back((float)(2.0 / (M_PI * m) * w));
        }
    }
    // measurement: ~10 frames a second, ~35 Hz bins
    mN_ = rate > 24000.0 ? 1024 : 512;
    mFft_ = std::make_unique<ComplexFFT>(mN_);
    mBuf_.assign((size_t)mN_, cf32(0, 0)); mOut_.assign((size_t)mN_, cf32(0, 0));
    mWin_.resize((size_t)mN_);
    for (int i = 0; i < mN_; ++i) mWin_[i] = (float)(0.5 - 0.5 * std::cos(2.0 * M_PI * i / mN_));
    mHop_ = std::max(mN_, (int)(rate / 10.0));
    decideEvery_ = 5;
    mAlpha_ = 0.025f;          // ~4 s average (10 frames/s): long enough to ride over a pause
    env_.reset(); rfCut_.reset();
    if (d == Det::ENV) env_ = std::make_unique<AmDemod>();
    if (d == Det::ENV || d == Det::STEREO) { rfCut_ = std::make_unique<AdaptiveIf>(); rfCut_->configure(rate); }
    reset();
}

void SyncAm::setUserEdge(double e) {
    if (autoMax_ > 0.0f) return;   // ★ b101 wide auto: the channel is AUTO's; the listener's width does not reach here
    userEdge_ = std::max(200.0, std::min(e, fs_ * 0.45));
    if (edgeU_ > userEdge_ || edgeU_ <= 0.0f) edgeU_ = (float)userEdge_;
    if (edgeL_ > userEdge_ || edgeL_ <= 0.0f) edgeL_ = (float)userEdge_;
    applyEdges_();
}

void SyncAm::retune() {
    st_ = St::ACQ; stCount_ = 0; badCount_ = 0; acqFill_ = 0;
    kp_ = kpAcq_; ki_ = kiAcq_; aLp_ = aLpAcq_;
    s1r_ = s1i_ = s2r_ = s2i_ = 0; ampRef_ = 0; lockNum_ = lockDen_ = 0;
    sA_ = sB_ = sP_ = 0; q1r_ = q1i_ = q2r_ = q2i_ = 0; qRef_ = 0; goodSet_ = false; acqAvg_ = 0;
    std::fill(acqPow_.begin(), acqPow_.end(), 0.0f);
    // measurement + every auto-bandwidth verdict: a limit never travels with the dial
    std::fill(pU_.begin(), pU_.end(), 0.0f); std::fill(pL_.begin(), pL_.end(), 0.0f); std::fill(pX_.begin(), pX_.end(), 0.0f); std::fill(pXi_.begin(), pXi_.end(), 0.0f);
    mFrames_ = 0; mFill_ = 0; mSkip_ = 0; sinceDecide_ = 0; narrowVotes_[0] = narrowVotes_[1] = 0; widenVotes_[0] = widenVotes_[1] = 0;
    edgeU_ = edgeL_ = (float)userEdge_; mrcTarget_ = 0.5f; mrcHiT_ = 0.5f; splitF_ = (float)userEdge_; notchF_[0] = notchF_[1] = 0.0f;
    pilotOn_ = false; pilotCount_ = 0; p1r_ = p1i_ = p2r_ = p2i_ = 0; pilotAmp_ = 0;
    /* ★★ b101 WIDE AUTO ON A RETUNE: every piece of evidence goes (a verdict never travels with the dial), but the width
     *  being PLAYED stays where it is — snapping back to the listener's own on every fine-tuning step and creeping back
     *  in again four seconds later is exactly the pumping this must not do. The first verdict on the new signal is
     *  taken quickly (wFirst_). */
    wVotes_[0] = wVotes_[1] = 0; wDir_[0] = wDir_[1] = 0; holdDec_ = 0; wFirst_ = true;
    subFrames_ = 0; histPos_ = 0; histFill_ = 0; coreSt_ = coreLt_ = 0.0f;
    nHistPos_ = 0; nHistFill_ = 0; noiseEdge_ = 0.0f; midP90Db_ = 99.0f;
    nHistSPos_ = 0; nHistSFill_ = 0; weak_ = 0.0f; talkEdge_ = 0.0f; xtalk_[0] = xtalk_[1] = 0.0f; talkMode_ = false; talkCnt_ = 0;
    for (int b = 0; b < 64; ++b) xHits_[0][b] = xHits_[1][b] = 0.0f;
    for (int b = 0; b < 64; ++b) { bs_[0][b] = bs_[1][b] = bq_[0][b] = bq_[1][b] = bx_[b] = 0.0; corrE_[b] = modE_[0][b] = modE_[1][b] = 0.0f; }
    bN_ = 0; blocks_ = 0;
    for (int sd = 0; sd < 2; ++sd) { std::fill(bSt_[sd].begin(), bSt_[sd].end(), 0.0f);
                                     std::fill(bMin_[sd].begin(), bMin_[sd].end(), 3.0e38f);
                                     lineHits_[sd].assign((size_t)(mN_ / 2), 0.0f); spurF_[sd] = spurLvl_[sd] = 0.0f; spurGone_[sd] = 0;
                                     nbrF_[sd] = nbrCand_[sd] = nbrStart_[sd] = 0.0f; nbrMirror_[sd] = true; nbrSeen_[sd] = nbrGone_[sd] = nbrMove_[sd] = 0;
                                     std::fill(nbrR_[sd], nbrR_[sd] + 64, 0.0f); }
    nbrN_ = 0; wideDec_ = 0;
    applyEdges_();
}

void SyncAm::setAutoRange(double minHz, double maxHz, double startHz) {
    if (maxHz <= 0.0 || fs_ <= 0.0) { autoMax_ = 0.0f; applyEdges_(); return; }
    autoMax_ = (float)std::min(maxHz, userEdge_);
    autoMin_ = (float)std::max(500.0, std::min(minHz, (double)autoMax_));
    autoStart_ = (float)std::max((double)autoMin_, std::min(startHz, (double)autoMax_));
    tgt_[0] = tgt_[1] = app_[0] = app_[1] = autoStart_;
    // the 250 Hz bands the verdict is taken in, from 150 Hz to the channel's edge
    const double bin = fs_ / mN_;
    nbM_ = std::max(1, (int)((userEdge_ - 150.0) / 250.0));
    binBand_.assign((size_t)(mN_ / 2), -1);
    for (int k = 1; k < mN_ / 2; ++k) { const double f = k * bin; if (f >= 150.0 && f < 150.0 + nbM_ * 250.0) binBand_[k] = (int)((f - 150.0) / 250.0); }
    for (int sd = 0; sd < 2; ++sd) { bSt_[sd].assign((size_t)nbM_, 0.0f); bMin_[sd].assign((size_t)nbM_, 3.0e38f);
                                     bHist_[sd].assign((size_t)(6 * nbM_), 3.0e38f); }
    nHist_.assign((size_t)(kNoiseHist * nbM_), 0.0f);
    nHistS_.assign((size_t)(kShortDec * nbM_), 0.0f);
    if (rfCut_) rfCut_->setBandwidth(0.0);
    retune();
}

void SyncAm::restartWidth(double startHz) {
    if (!autoWide_()) return;
    retune();
    autoStart_ = (float)std::max((double)autoMin_, std::min(startHz, (double)autoMax_));
    tgt_[0] = tgt_[1] = app_[0] = app_[1] = autoStart_;
    applyWide_();
}

void SyncAm::reset() {
    pos_ = 0; cr_ = 1.0f; ci_ = 0.0f; omega_ = 0.0; stepC_ = 1.0f; stepS_ = 0.0f;
    sI_ = sQ_ = sM_ = 0; dcE1_ = dcE2_ = 0; lvl_ = 0; blend_ = 0;
    dcIa_ = dcIb_ = dcEa_ = dcEb_ = ga_ = gb_ = bla_ = blb_ = 0;
    everLocked_ = false; mrcA_ = 0.5f; mrcHi_ = 0.5f;
    pU_.assign((size_t)mN_ / 2, 0.0f); pL_.assign((size_t)mN_ / 2, 0.0f); pX_.assign((size_t)mN_ / 2, 0.0f); pXi_.assign((size_t)mN_ / 2, 0.0f);
    dI_.assign((size_t)hM_, 0.0f); dE_.assign((size_t)hM_, 0.0f); hBuf_.assign((size_t)(2 * hM_), 0.0f);
    lpA_ = Lp8{}; lpW1_ = Lp8{}; lpW2_ = Lp8{};
    notch_[0] = Biq{}; notch_[1] = Biq{};
    sep_ = 0; pilotPh_ = 0; dSum_ = 0; dPos_ = 0;
    if (env_) env_->reset();
    if (rfCut_) rfCut_->reset();
    retune();
}

void SyncAm::applyEdges_() {
    if (fs_ <= 0.0) return;
    if (autoMax_ > 0.0f) { applyWide_(); return; }
    const double E = userEdge_;
    const double inactive = std::min(E * 1.3, fs_ * 0.45);
    float eu = edgeU_, el = edgeL_;
    if (forceHi_ > 0.0f) eu = std::min(forceHi_, (float)E);
    if (forceLo_ > 0.0f) el = std::min(forceLo_, (float)E);
    const double fu = eu >= E - 1.0 ? inactive : eu, fl = el >= E - 1.0 ? inactive : el;
    switch (det_) {
        case Det::SAM_U: case Det::ECSS_U: lpA_.design(fs_, fu); break;
        case Det::SAM_L: case Det::ECSS_L: lpA_.design(fs_, fl); break;
        case Det::DSB: lpA_.design(fs_, std::min(fu, fl)); break;   // ★ symmetric, like AM: the I arm is both sidebands
        case Det::SAM:
            // ★ no hard cut in SAM: the dirtier side's region above the split is weighted down, not removed
            splitF_ = (float)std::min(eu, el);
            if (splitF_ < E - 1.0 && splitF_ != hLowF_ && hM_ > 0) designHilbertLow_(splitF_);
            break;
        case Det::ENV: case Det::STEREO: {
            const double e = std::min(eu, el);
            if (rfCut_) rfCut_->setBandwidth(e < E - 1.0 ? 2.0 * e : 0.0);
            break;
        }
    }
    for (int s = 0; s < 2; ++s) if (notchF_[s] > 0.0f) notch_[s].notch(fs_, notchF_[s], std::max(5.0, notchF_[s] / 40.0));
}

// ── acquisition: where is the carrier? ───────────────────────────────────────
void SyncAm::acquire_(const cf32* in, int n) {
    for (int i = 0; i < n && acqFill_ < acqN_; ++i) acqBuf_[(size_t)acqFill_++] = in[i];
    if (acqFill_ < acqN_) return;
    acqFill_ = 0;
    // ★ The raw input, not y: the search is for the carrier's frequency in the channel itself.
    for (int i = 0; i < acqN_; ++i) acqBuf_[i] *= (float)(0.5 - 0.5 * std::cos(2.0 * M_PI * i / acqN_));
    acqFft_->forward(acqBuf_.data(), acqOut_.data());
    const double bin = fs_ / acqN_;
    const int kmax = std::min(acqN_ / 2 - 2, (int)(1000.0 / bin));
    std::vector<float> p((size_t)(2 * kmax + 1));
    int best = 0; float bestP = -1.0f;
    for (int k = -kmax; k <= kmax; ++k) {
        const cf32 v = acqOut_[(size_t)((k + acqN_) % acqN_)];
        const float pw = std::norm(v);
        p[(size_t)(k + kmax)] = pw;
        if (pw > bestP) { bestP = pw; best = k; }
    }
    std::vector<float> sorted = p;
    std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
    const float med = sorted[sorted.size() / 2];
    // ★ A carrier is a LINE: 15 dB over the median of ±1 kHz (programme and noise are spread).
    if (!(bestP > 30.0f * med) || bestP <= 0.0f) return;
    double delta = 0.0;
    if (best > -kmax && best < kmax) {
        const double a = std::log(p[(size_t)(best + kmax - 1)] + 1e-30), b = std::log(bestP + 1e-30),
                     c = std::log(p[(size_t)(best + kmax + 1)] + 1e-30);
        const double den = a - 2.0 * b + c;
        if (den < 0.0) delta = std::max(-0.5, std::min(0.5, 0.5 * (a - c) / den));
    }
    const double fHz = (best + delta) * bin;
    omega_ = 2.0 * M_PI * fHz / fs_ * K;
    stepC_ = (float)std::cos(omega_ / K); stepS_ = (float)std::sin(omega_ / K);
    st_ = St::PULL; stCount_ = 0; badCount_ = 0;
    kp_ = kpAcq_; ki_ = kiAcq_; aLp_ = aLpAcq_;
    s1r_ = s1i_ = s2r_ = s2i_ = 0; ampRef_ = 0; lockNum_ = lockDen_ = 0;
}

/** ★★ DSB ACQUISITION: where is the suppressed carrier? y² = Σ_f Y(Δf+f)·Y(Δf−f) has a LINE at 2·Δf whenever the two
 *  sidebands mirror each other about Δf — with or without a carrier. Three ~0.17 s spectra of y² are averaged (noise's
 *  own y² is a spread continuum whose peak/median tail shrinks with averaging), then the strongest bin within ±500 Hz
 *  (= ±250 Hz of the dial) must stand 10 dB over the median there. Nothing found = carry on at the last frequency. */
void SyncAm::acquireDsb_(const cf32* in, int n) {
    for (int i = 0; i < n && acqFill_ < acqN_; ++i) acqBuf_[(size_t)acqFill_++] = in[i] * in[i];
    if (acqFill_ < acqN_) return;
    acqFill_ = 0;
    for (int i = 0; i < acqN_; ++i) acqBuf_[i] *= (float)(0.5 - 0.5 * std::cos(2.0 * M_PI * i / acqN_));
    acqFft_->forward(acqBuf_.data(), acqOut_.data());
    const double bin = fs_ / acqN_;
    const int kmax = std::min(acqN_ / 2 - 2, (int)(500.0 / bin));
    for (int k = -kmax; k <= kmax; ++k) {
        const size_t j = (size_t)((k + acqN_) % acqN_);
        acqPow_[j] += std::norm(acqOut_[j]);
    }
    if (++acqAvg_ < 3) return;
    acqAvg_ = 0;
    std::vector<float> p((size_t)(2 * kmax + 1));
    int best = 0; float bestP = -1.0f;
    for (int k = -kmax; k <= kmax; ++k) {
        const size_t j = (size_t)((k + acqN_) % acqN_);
        const float pw = acqPow_[j]; acqPow_[j] = 0.0f;
        p[(size_t)(k + kmax)] = pw;
        if (pw > bestP) { bestP = pw; best = k; }
    }
    std::vector<float> sorted = p;
    std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
    const float med = sorted[sorted.size() / 2];
    if (!(bestP > 10.0f * med) || bestP <= 0.0f) return;
    double delta = 0.0;
    if (best > -kmax && best < kmax) {
        const double a = std::log(p[(size_t)(best + kmax - 1)] + 1e-30), b = std::log(bestP + 1e-30),
                     c = std::log(p[(size_t)(best + kmax + 1)] + 1e-30);
        const double den = a - 2.0 * b + c;
        if (den < 0.0) delta = std::max(-0.5, std::min(0.5, 0.5 * (a - c) / den));
    }
    const double fHz = 0.5 * (best + delta) * bin;     // ★ half: the line is at TWICE the carrier offset
    omega_ = 2.0 * M_PI * fHz / fs_ * K;
    stepC_ = (float)std::cos(omega_ / K); stepS_ = (float)std::sin(omega_ / K);
    st_ = St::PULL; stCount_ = 0; badCount_ = 0;
    kp_ = kpAcq_; ki_ = kiAcq_; aLp_ = aLpAcq_;
    q1r_ = q1i_ = q2r_ = q2i_ = 0; qRef_ = 0; lockNum_ = lockDen_ = 0;
}

// ── the DSB loop (squaring / Costas), once per K samples ─────────────────────
/** ★★ The phase detector is the angle of a two-pole low-pass of y² — 2φ — halved. Weighted by |LP y²| over its own
 *  0.5 s average (already a POWER, so not squared again): in a fade the loop coasts on its frequency integrator, the
 *  same flywheel SAM has. Lock quality = the weighted mean of cos 2φ (SAM's own measure). TRACK → lost after 2 s below
 *  0.3: back to the search, at the LAST GOOD frequency — the audio carries on, coherent, never muted. */
void SyncAm::loopDsb_(float mb) {
    const float inv = 1.0f / K;
    const float qa = sA_ * inv, qb = sB_ * inv;
    sA_ = sB_ = sP_ = 0.0f;
    q1r_ += aLp_ * (qa - q1r_); q1i_ += aLp_ * (qb - q1i_);
    q2r_ += aLp_ * (q1r_ - q2r_); q2i_ += aLp_ * (q1i_ - q2i_);
    const float amp = std::sqrt(q2r_ * q2r_ + q2i_ * q2i_);
    dcE1_ += aDc_ * (mb - dcE1_); dcE2_ += aDc_ * (dcE1_ - dcE2_);
    if (lvl_ <= 0.0f) lvl_ = dcE2_ > 0.0f ? dcE2_ : mb;
    else lvl_ += (dcE2_ > lvl_ ? aLvlUp_ : aLvl_) * (dcE2_ - lvl_);
    if (st_ != St::ACQ) {
        if (qRef_ <= 0.0f) qRef_ = amp; else qRef_ += aRef_ * (amp - qRef_);
        float w = amp / (qRef_ + 1e-30f); if (w > 1.0f) w = 1.0f;
        const float e = 0.5f * fastAtan2(q2i_, q2r_);
        const float ew = e * w;
        omega_ += ki_ * ew;
        if (omega_ > maxOmega_) omega_ = maxOmega_; else if (omega_ < -maxOmega_) omega_ = -maxOmega_;
        const float kick = kp_ * ew;
        const float kc = std::cos(kick), ks = std::sin(kick);
        const float nr = cr_ * kc - ci_ * ks, ni = cr_ * ks + ci_ * kc; cr_ = nr; ci_ = ni;
        stepC_ = (float)std::cos(omega_ / K); stepS_ = (float)std::sin(omega_ / K);
        const float c2 = q2r_ / (amp + 1e-30f);
        lockNum_ += aLock_ * (w * c2 - lockNum_); lockDen_ += aLock_ * (w - lockDen_);
        const float lq = lockNum_ / (lockDen_ + 1e-30f);
        const int fu = (int)(fs_ / K);
        ++stCount_;
        if (st_ == St::PULL) {
            if (stCount_ > fu / 2 && lq > 0.6f) {
                st_ = St::TRACK; kp_ = kpTrk_; ki_ = kiTrk_; aLp_ = aLpTrk_; badCount_ = 0; everLocked_ = true;
            } else if (stCount_ > 2 * fu) {
                st_ = St::ACQ; acqFill_ = 0; acqAvg_ = 0;
                if (goodSet_) omega_ = goodOmega_;
            }
        } else {                                        // TRACK
            if (lq > 0.6f) { goodOmega_ = omega_; goodSet_ = true; }
            badCount_ = lq < 0.3f ? badCount_ + 1 : 0;
            if (badCount_ > 2 * fu) {
                st_ = St::ACQ; acqFill_ = 0; acqAvg_ = 0;
                if (goodSet_) omega_ = goodOmega_;     // ★ keep demodulating at the last good frequency
                edgeU_ = edgeL_ = (float)userEdge_; notchF_[0] = notchF_[1] = 0.0f;
                mFrames_ = 0; applyEdges_();
            }
        }
        stepC_ = (float)std::cos(omega_ / K); stepS_ = (float)std::sin(omega_ / K);
    }
    const float lq = lockNum_ / (lockDen_ + 1e-30f);
    float bt = 0.0f;
    if (st_ == St::TRACK) bt = std::max(0.0f, std::min(1.0f, (lq - 0.35f) / 0.35f));
    blend_ += (bt > blend_ ? aBlUp_ : aBlDn_) * (bt - blend_);   // ★ the lock READOUT only: DSB never blends to the envelope
    if (!std::isfinite(omega_) || !std::isfinite(cr_) || !std::isfinite(ci_) || !std::isfinite(q2r_) ||
        !std::isfinite(lvl_) || !std::isfinite(s2r_) || !std::isfinite(dcE2_)) {
        reset(); return;   // ★ recursive state: a NaN here would be forever
    }
    dcIa_ = dcIb_; dcIb_ = s2r_;
    ga_ = gb_; gb_ = carrierLevel_ ? 0.5f / std::max(lvl_, 1e-12f) : 2.0f;
}

// ── the loop, once per K samples ─────────────────────────────────────────────
void SyncAm::loopUpdate_() {
    const float inv = 1.0f / K;
    const float ybr = sI_ * inv, ybi = sQ_ * inv, mb = sM_ * inv;
    sI_ = sQ_ = sM_ = 0.0f;
    // ★ DSB: this low-pass only removes the carrier's DC from the audio (the loop reads y²), so it stays at the
    //   tracking corner throughout — the acquisition corner (120 Hz) would take the bass out while it pulls in
    const float aC = det_ == Det::DSB ? aLpTrk_ : aLp_;
    s1r_ += aC * (ybr - s1r_); s1i_ += aC * (ybi - s1i_);
    s2r_ += aC * (s1r_ - s2r_); s2i_ += aC * (s1i_ - s2i_);
    if (det_ == Det::DSB) { loopDsb_(mb); return; }
    const float amp2 = s2r_ * s2r_ + s2i_ * s2i_, amp = std::sqrt(amp2);
    dcE1_ += aDc_ * (mb - dcE1_); dcE2_ += aDc_ * (dcE1_ - dcE2_);
    // ★ The level reference rises in 0.3 s and falls over 2 s: a station that fades (or goes) must not have its
    //   NOISE lifted to programme level within a second — that is the pumping this exists to remove.
    if (lvl_ <= 0.0f) lvl_ = dcE2_ > 0.0f ? dcE2_ : mb;
    else lvl_ += (dcE2_ > lvl_ ? aLvlUp_ : aLvl_) * (dcE2_ - lvl_);
    if (st_ != St::ACQ) {
        if (ampRef_ <= 0.0f) ampRef_ = amp; else ampRef_ += aRef_ * (amp - ampRef_);
        float w = amp / (ampRef_ + 1e-20f); if (w > 1.0f) w = 1.0f;
        const float w2 = w * w;
        const float e = fastAtan2(s2i_, s2r_);
        const float ew = e * w2;                       // ★ the flywheel: a faded carrier barely steers
        omega_ += ki_ * ew;
        if (omega_ > maxOmega_) omega_ = maxOmega_; else if (omega_ < -maxOmega_) omega_ = -maxOmega_;
        const float kick = kp_ * ew;
        const float kc = std::cos(kick), ks = std::sin(kick);
        const float nr = cr_ * kc - ci_ * ks, ni = cr_ * ks + ci_ * kc; cr_ = nr; ci_ = ni;
        stepC_ = (float)std::cos(omega_ / K); stepS_ = (float)std::sin(omega_ / K);
        const float c2 = (s2r_ * s2r_ - s2i_ * s2i_) / (amp2 + 1e-30f);
        lockNum_ += aLock_ * (w2 * c2 - lockNum_); lockDen_ += aLock_ * (w2 - lockDen_);
        const float lq = lockNum_ / (lockDen_ + 1e-30f);
        const int fu = (int)(fs_ / K);
        ++stCount_;
        if (st_ == St::PULL) {
            if (stCount_ > fu / 2 && lq > 0.6f) {
                st_ = St::TRACK; kp_ = kpTrk_; ki_ = kiTrk_; aLp_ = aLpTrk_; badCount_ = 0; everLocked_ = true;
            } else if (stCount_ > 2 * fu) { st_ = St::ACQ; acqFill_ = 0; }
        } else {                                        // TRACK
            badCount_ = lq < 0.3f ? badCount_ + 1 : 0;
            if (badCount_ > 2 * fu) {
                st_ = St::ACQ; acqFill_ = 0;
                // ★ no lock = no honest measurement: open the filter back up rather than hold a cut
                //   (★ b101 wide auto: AUTO's width simply holds — "open" would be its whole channel)
                edgeU_ = edgeL_ = (float)userEdge_; notchF_[0] = notchF_[1] = 0.0f; mrcTarget_ = 0.5f; mrcHiT_ = 0.5f;
                mFrames_ = 0; applyEdges_();
            }
        }
    }
    const float lq = lockNum_ / (lockDen_ + 1e-30f);
    float bt = 0.0f;
    if (st_ == St::TRACK) bt = std::max(0.0f, std::min(1.0f, (lq - 0.35f) / 0.35f));
    if (!safety_ && st_ != St::ACQ) bt = 1.0f;
    blend_ += (bt > blend_ ? aBlUp_ : aBlDn_) * (bt - blend_);
    if (!std::isfinite(omega_) || !std::isfinite(cr_) || !std::isfinite(ci_) || !std::isfinite(blend_) ||
        !std::isfinite(lvl_) || !std::isfinite(s2r_) || !std::isfinite(dcE2_)) {
        reset(); return;   // ★ recursive state: a NaN here would be forever
    }
    dcIa_ = dcIb_; dcIb_ = s2r_;
    dcEa_ = dcEb_; dcEb_ = dcE2_;
    ga_ = gb_; gb_ = carrierLevel_ ? 0.5f / std::max(lvl_, 1e-12f) : 2.0f;
    bla_ = blb_; blb_ = blend_;
}

// ── Hilbert: out[i] = Σ h_m (x[i−M−m] − x[i−M+m]) — four outputs per tap ────
/** ★★ The BAND-LIMITED Hilbert, |f| < splitF_: h[m] = (1 − cos ω_s m)/(π m) for every m ≠ 0 (the full Hilbert is its
 *  ω_s = π case, where the even taps vanish). Same length and window as the full one, so the SAME delay — which is what
 *  lets SAM split the band into two regions with no phase error between them (an IIR split did not: −0.9 dB on 1044 kHz). */
void SyncAm::hilbertLow_(int n, float* out) {
    const int M = hM_;
    const float* b = hBuf_.data();
    const float* h = hLowTaps_.data();
    int i = 0;
#if VIBE_NEON
    for (; i + 4 <= n; i += 4) {
        float32x4_t acc = vdupq_n_f32(0.0f);
        const float* c = b + i + M;
        for (int m = 1; m <= M; ++m) acc = vmlaq_n_f32(acc, vsubq_f32(vld1q_f32(c - m), vld1q_f32(c + m)), h[m - 1]);
        vst1q_f32(out + i, acc);
    }
#elif VIBE_SSE
    for (; i + 4 <= n; i += 4) {
        __m128 acc = _mm_setzero_ps();
        const float* c = b + i + M;
        for (int m = 1; m <= M; ++m) acc = _mm_add_ps(acc, _mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(c - m), _mm_loadu_ps(c + m)), _mm_set1_ps(h[m - 1])));
        _mm_storeu_ps(out + i, acc);
    }
#endif
    for (; i < n; ++i) {
        float acc = 0.0f;
        const float* c = b + i + M;
        for (int m = 1; m <= M; ++m) acc += h[m - 1] * (c[-m] - c[m]);
        out[i] = acc;
    }
}
void SyncAm::designHilbertLow_(double fSplit) {
    hLowTaps_.assign((size_t)hM_, 0.0f);
    const double ws = 2.0 * M_PI * fSplit / fs_;
    for (int m = 1; m <= hM_; ++m) {
        const double w = 0.42 + 0.5 * std::cos(M_PI * m / (hM_ + 1)) + 0.08 * std::cos(2.0 * M_PI * m / (hM_ + 1));
        hLowTaps_[(size_t)(m - 1)] = (float)((1.0 - std::cos(ws * m)) / (M_PI * m) * w);
    }
    hLowF_ = (float)fSplit;
}
void SyncAm::hilbert_(const float* x, int n, float* out, bool compute, float* outLow) {
    const int M = hM_, H = 2 * M;
    hBuf_.resize((size_t)(H + n));
    std::memcpy(hBuf_.data() + H, x, sizeof(float) * (size_t)n);
    if (outLow) hilbertLow_(n, outLow);
    if (!compute) {                 // ★ history kept, so the day it is needed its first output is already right
        std::memset(out, 0, sizeof(float) * (size_t)n);
        std::memmove(hBuf_.data(), hBuf_.data() + n, sizeof(float) * (size_t)H);
        return;
    }
    const float* b = hBuf_.data();
    const int T = (int)hTaps_.size();
    const float* h = hTaps_.data();
    int i = 0;
#if VIBE_NEON
    for (; i + 4 <= n; i += 4) {
        float32x4_t acc = vdupq_n_f32(0.0f);
        const float* c = b + i + M;
        for (int t = 0; t < T; ++t) {
            const int m = 2 * t + 1;
            acc = vmlaq_n_f32(acc, vsubq_f32(vld1q_f32(c - m), vld1q_f32(c + m)), h[t]);
        }
        vst1q_f32(out + i, acc);
    }
#elif VIBE_SSE
    for (; i + 4 <= n; i += 4) {
        __m128 acc = _mm_setzero_ps();
        const float* c = b + i + M;
        for (int t = 0; t < T; ++t) {
            const int m = 2 * t + 1;
            acc = _mm_add_ps(acc, _mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(c - m), _mm_loadu_ps(c + m)), _mm_set1_ps(h[t])));
        }
        _mm_storeu_ps(out + i, acc);
    }
#endif
    for (; i < n; ++i) {
        float acc = 0.0f;
        const float* c = b + i + M;
        for (int t = 0; t < T; ++t) { const int m = 2 * t + 1; acc += h[t] * (c[-m] - c[m]); }
        out[i] = acc;
    }
    std::memmove(hBuf_.data(), hBuf_.data() + n, sizeof(float) * (size_t)H);
}

// ── measurement: the per-sideband S/N, judged on the uncut signal ───────────
void SyncAm::measure_(const float* yI, const float* yQ, int n) {
    int i = 0;
    while (i < n) {
        if (mSkip_ > 0) { const int k = std::min(mSkip_, n - i); mSkip_ -= k; i += k; continue; }
        const int k = std::min(mN_ - mFill_, n - i);
        for (int j = 0; j < k; ++j) mBuf_[(size_t)(mFill_ + j)] = cf32(yI[i + j] * mWin_[mFill_ + j], yQ[i + j] * mWin_[mFill_ + j]);
        mFill_ += k; i += k;
        if (mFill_ < mN_) break;
        mFill_ = 0; mSkip_ = mHop_ - mN_;
        mFft_->forward(mBuf_.data(), mOut_.data());
        const int half = mN_ / 2;
        // ★ b101 wide auto: a running mean while it warms up (an EMA seeded by its first frame still gives that one frame
        //   half the weight after 25 frames — the first verdict would be a verdict on 0.1 s)
        //   ★ and ~8 s, not 4: short-wave fading cycles over seconds, and at 4 s weak 6150 kHz's width followed them
        //     (2.5 ↔ 4.5 kHz through its first minute)
        const float a = mFrames_ == 0 ? 1.0f : (autoWide_() ? std::max(0.0125f, 1.0f / (float)(mFrames_ + 1)) : mAlpha_);
        /* ★★ b101 wide auto measures in CARRIER-REFERENCED units — the audio is levelled on the carrier, so this is the
         *  programme and noise the listener hears, and a gain step or a capture's level ramp (20 dB in the first 10 s of
         *  the 12-02 RX888 grabs) moves nothing. Measured in absolute units the minimum statistics lagged the ramp and
         *  6150 kHz opened to 9 kHz for 7 s. */
        const float wn = autoWide_() ? 1.0f / std::max(lvl_ * lvl_, 1e-24f) : 1.0f;
        for (int b = 1; b < half; ++b) {
            const cf32 u = mOut_[(size_t)b], l = mOut_[(size_t)(mN_ - b)];
            const float pu = wn * std::norm(u), pl = wn * std::norm(l), x = wn * (u.real() * l.real() - u.imag() * l.imag());
            pU_[b] += a * (pu - pU_[b]); pL_[b] += a * (pl - pL_[b]); pX_[b] += a * (x - pX_[b]);
            if (autoWide_()) { const float xi = wn * (u.real() * l.imag() + u.imag() * l.real()); pXi_[b] += a * (xi - pXi_[b]); }
        }
        if (autoWide_()) measureBands_();
        ++mFrames_;
        if (++sinceDecide_ >= decideEvery_) { sinceDecide_ = 0; decide_(); }
    }
}

void SyncAm::decide_() {
    if (!autoBw_) {
        if (edgeU_ < userEdge_ || edgeL_ < userEdge_ || notchF_[0] > 0 || notchF_[1] > 0 || mrcTarget_ != 0.5f || mrcHiT_ != 0.5f) {
            edgeU_ = edgeL_ = (float)userEdge_; notchF_[0] = notchF_[1] = 0; mrcTarget_ = 0.5f; mrcHiT_ = 0.5f; applyEdges_();
        }
        return;
    }
    if (autoWide_()) { decideWide_(); return; }
    if (st_ != St::TRACK || mFrames_ < 25) return;      // ★ 2.5 s of evidence before any cut
    const double bin = fs_ / mN_, E = userEdge_;
    const int half = mN_ / 2;
    constexpr double kBand = 250.0, kLow = 150.0;
    const int nb = std::max(1, (int)((E - kLow) / kBand));
    std::vector<double> S((size_t)nb, 0.0), Nu((size_t)nb, 0.0), Nl((size_t)nb, 0.0);
    for (int k = 1; k < half; ++k) {
        const double f = k * bin;
        if (f < kLow || f >= kLow + nb * kBand) continue;
        const int b = (int)((f - kLow) / kBand);
        const double s = std::max(0.0, (double)pX_[k]);
        S[b] += s; Nu[b] += std::max(1e-30, pU_[k] - s); Nl[b] += std::max(1e-30, pL_[k] - s);
    }
    const bool sideModes = det_ != Det::STEREO;           // ★ STEREO's L−R is not mirrored: no noise arm
    double want[2];                                        // [0] lower, [1] upper
    for (int side = 0; side < 2; ++side) {
        const std::vector<double>& Ns = side ? Nu : Nl;
        const std::vector<double>& No = side ? Nl : Nu;
        double e = E;
        if (armNoise_ && sideModes) {
            double prog = -1.0;
            for (int b = nb - 1; b >= 0; --b) if (S[b] >= 2.0 * Ns[b]) { prog = kLow + (b + 1) * kBand; break; }
            if (prog > 0.0) e = std::max(2000.0, prog + 200.0);
        }
        if (armInterf_) {
            /* ★★ A NEIGHBOUR, not noise: this side 6 dB dirtier than the other AND the dirt above OUR programme in
             *  that band (twice it where the cut is symmetric, envelope/stereo: there it costs both sides). The cut
             *  goes at the lowest band from which MOST (≥ 60 %) of the bands up to the edge are dirty — a neighbour's
             *  sideband is contiguous to the edge; a single dirty band is not a reason to throw away everything above.
             *  The first version took the first dirty band at all and chattered 1.5 ↔ 4.4 kHz on 7350 under 7355. */
            const double need = 4.0;   // ★ measured: 1× (coherent) / 2× (envelope) narrowed MW skywave stations it then hurt
            std::vector<char> dirty((size_t)nb, 0);
            for (int b = 0; b < nb; ++b) dirty[b] = Ns[b] > interfRatio_ * No[b] && Ns[b] > need * S[b];
            for (int b = 0; b < nb; ++b) {
                const double f0 = kLow + b * kBand;
                if (f0 < 1500.0) continue;
                int d = 0; for (int c = b; c < nb; ++c) d += dirty[c];
                if (dirty[b] && d >= 0.6 * (nb - b)) { e = std::min(e, std::max(1500.0, f0 - 250.0)); break; }
            }
        }
        want[side] = std::min(e, E);
    }
    // heterodyne: a steady line on ONE side only
    float newNotch[2] = { 0.0f, 0.0f };
    if (armNotch_) {
        for (int side = 0; side < 2; ++side) {
            const std::vector<float>& Ps = side ? pU_ : pL_;
            const std::vector<float>& Po = side ? pL_ : pU_;
            int bestK = -1; double bestR = 0.0;
            const int k0 = (int)(800.0 / bin), k1 = std::min(half - 12, (int)(E / bin));
            std::vector<float> loc;
            for (int k = std::max(k0, 12); k <= k1; ++k) {
                loc.assign(Ps.begin() + (k - 10), Ps.begin() + (k + 11));
                std::nth_element(loc.begin(), loc.begin() + 10, loc.end());
                const double med = std::max(1e-30, (double)loc[10]);
                const double r = Ps[k] / med;
                if (r > 40.0 && Ps[k] > 10.0 * Po[k] && Ps[k] >= Ps[k - 1] && Ps[k] >= Ps[k + 1] && r > bestR) { bestR = r; bestK = k; }
            }
            if (bestK > 0) {
                const double a = std::log(Ps[bestK - 1] + 1e-30), b = std::log(Ps[bestK] + 1e-30), c = std::log(Ps[bestK + 1] + 1e-30);
                const double den = a - 2.0 * b + c;
                const double d = den < 0.0 ? std::max(-0.5, std::min(0.5, 0.5 * (a - c) / den)) : 0.0;
                const float f = (float)((bestK + d) * bin);
                if (f < want[side] - 100.0) newNotch[side] = f;
            }
        }
    }
    bool changed = false;
    float* cur[2] = { &edgeL_, &edgeU_ };
    for (int side = 0; side < 2; ++side) {
        /* ★★ NARROW SLOWLY, WIDEN SOON, NEVER CHATTER. A narrowing needs four decisions running (2 s) and goes to
         *  the WIDEST of them (the least it can do that all four agreed on); a widening needs two (1 s). Each move
         *  is audible, so a late one beats a wrong one — the lesson of the FM controller. */
        const float w = (float)want[side];
        if (w < *cur[side] - 250.0f) {
            narrowMax_[side] = narrowVotes_[side] == 0 ? w : std::max(narrowMax_[side], w);
            widenVotes_[side] = 0;
            if (++narrowVotes_[side] >= 4) { *cur[side] = narrowMax_[side]; narrowVotes_[side] = 0; changed = true; }
        } else if (w > *cur[side] + 250.0f) {
            narrowVotes_[side] = 0;
            widenMin_[side] = widenVotes_[side] == 0 ? w : std::min(widenMin_[side], w);
            if (++widenVotes_[side] >= 2) { *cur[side] = widenMin_[side]; widenVotes_[side] = 0; changed = true; }
        } else { narrowVotes_[side] = 0; widenVotes_[side] = 0; }
        // notch: adopt only a line seen on two decisions running (±2 bins)
        if (newNotch[side] > 0.0f && notchF_[side] > 0.0f && std::fabs(newNotch[side] - notchF_[side]) < 2.0 * bin) {
            /* hold */
        } else if (newNotch[side] > 0.0f) {
            if (std::fabs(notchPend_[side] - newNotch[side]) < 2.0 * bin) { notchF_[side] = newNotch[side]; changed = true; }
            notchPend_[side] = newNotch[side];
        } else if (notchF_[side] > 0.0f) { notchF_[side] = 0.0f; changed = true; }
    }
    /* ★★★ SAM DOES NOT CUT, IT WEIGHS (2026-10-31, measured). A hard cut of the dirty side throws away the 3 dB a
     *  second copy of the programme is worth: on 972 kHz under a stronger 963 it cost 1.9 dB of coherence score
     *  against plain SAM. So the band is split where the neighbour starts, and each region combines the two
     *  sidebands with maximum-ratio weights from their own measured noise+interference (w_U = N_L / (N_U + N_L)):
     *  below the split usually 0.5 (plain DSB), above it the clean side dominates without the dirty one going to
     *  zero. Without a neighbour there is one region and the weights stay at 0.5 unless the sides differ by 3 dB. */
    if (det_ == Det::SAM) {
        const double split = std::min(edgeU_, edgeL_);
        double nuLo = 0, nlLo = 0, nuHi = 0, nlHi = 0;
        for (int b = 0; b < nb; ++b) {
            const double f1 = kLow + (b + 1) * kBand;
            if (f1 <= split) { nuLo += Nu[b]; nlLo += Nl[b]; } else { nuHi += Nu[b]; nlHi += Nl[b]; }
        }
        float lo = 0.5f, hi = 0.5f;
        if (armMrc_ && nuLo > 0 && nlLo > 0 && (nuLo > 4.0 * nlLo || nlLo > 4.0 * nuLo))
            lo = (float)std::max(0.05, std::min(0.95, nlLo / (nuLo + nlLo)));
        if (split < userEdge_ - 1.0 && nuHi > 0 && nlHi > 0) hi = (float)std::max(0.02, std::min(0.98, nlHi / (nuHi + nlHi)));
        else hi = lo;
        mrcTarget_ = lo; mrcHiT_ = hi;
    } else { mrcTarget_ = 0.5f; mrcHiT_ = 0.5f; }
    if (changed) applyEdges_();
}

// ── the block ────────────────────────────────────────────────────────────────
void SyncAm::process(const cf32* in, float* outL, float* outR, int n) {
    if (n <= 0) return;
    if (det_ == Det::ENV && !autoBw_) {          // ★ plain AM, byte-for-byte the shipping detector
        env_->process(in, outL, n);
        if (outR) std::memcpy(outR, outL, sizeof(float) * (size_t)n);
        return;
    }
    const size_t N = (size_t)n;
    if (yI_.size() < N) { yI_.resize(N); yQ_.resize(N); mag_.resize(N); dcI_.resize(N); dcE_.resize(N); g_.resize(N); bl_.resize(N);
                          hq_.resize(N); tmpA_.resize(N); tmpB_.resize(N); tmpC_.resize(N); d_.resize(N); }
    magnitudes(in, mag_.data(), n);
    // 1. the tracker
    int i = 0;
    while (i < n) {
        const int len = std::min(K - pos_, n - i);
        if (st_ == St::ACQ) { if (det_ == Det::DSB) acquireDsb_(in + i, len); else acquire_(in + i, len); }
        rotateBlockIlv(in + i, len, cr_, ci_, stepC_, stepS_, yI_.data() + i, yQ_.data() + i, nullptr, nullptr);
        sI_ += sumBlock(yI_.data() + i, len); sQ_ += sumBlock(yQ_.data() + i, len); sM_ += sumBlock(mag_.data() + i, len);
        if (det_ == Det::DSB) sqSums(yI_.data() + i, yQ_.data() + i, len, sA_, sB_, sP_);
        rampFill(dcI_.data() + i, len, dcIa_, dcIb_, pos_, K);
        rampFill(dcE_.data() + i, len, dcEa_, dcEb_, pos_, K);
        rampFill(g_.data() + i, len, ga_, gb_, pos_, K);
        rampFill(bl_.data() + i, len, bla_, blb_, pos_, K);
        pos_ += len; i += len;
        if (pos_ == K) { pos_ = 0; loopUpdate_(); }
    }
    // 2. the measurement, on the uncut signal
    if (autoBw_ || forceLo_ > 0.0f || forceHi_ > 0.0f) {
        if (st_ == St::TRACK) measure_(yI_.data(), yQ_.data(), n);
    } else if (edgeU_ < userEdge_ || edgeL_ < userEdge_ || notchF_[0] > 0.0f || notchF_[1] > 0.0f) decide_();
    /* ★★ b101 WIDE AUTO GLIDES. The applied edge walks to the verdict at 1.5 kHz a second (a 2 kHz change takes ~1.3 s),
     *  the 8th-order cut redesigned as it goes with its state kept — no step in the audio, no click, no "pumping". */
    if (autoWide_()) {
        const float step = (float)(1500.0 * n / fs_);
        bool moved = false;
        for (int sd = 0; sd < 2; ++sd) if (app_[sd] != tgt_[sd]) {
            const float d = tgt_[sd] - app_[sd];
            app_[sd] = std::fabs(d) <= step ? tgt_[sd] : app_[sd] + (d > 0 ? step : -step);
            moved = true;
        }
        if (moved) applyWide_();
    }
    mrcA_ += 0.02f * (mrcTarget_ - mrcA_);
    if (std::fabs(mrcA_ - mrcTarget_) < 0.001f) mrcA_ = mrcTarget_;
    mrcHi_ += 0.02f * (mrcHiT_ - mrcHi_);
    if (std::fabs(mrcHi_ - mrcHiT_) < 0.001f) mrcHi_ = mrcHiT_;
    // 3. the detector
    switch (det_) {
        case Det::ENV: {
            yc_.resize(N);
            if (autoWide_()) { lpYI_.run(yI_.data(), n); lpYQ_.run(yQ_.data(), n); }   // ★ b101: AUTO's symmetric RF cut
            for (int k = 0; k < n; ++k) yc_[k] = cf32(yI_[k], yQ_[k]);
            if (rfCut_) rfCut_->process(yc_.data(), n);
            env_->process(yc_.data(), outL, n);
            for (int s = 0; s < 2; ++s) if (notchF_[s] > 0.0f) for (int k = 0; k < n; ++k) outL[k] = notch_[s].step(outL[k]);
            if (outR) std::memcpy(outR, outL, sizeof(float) * N);
            break;
        }
        case Det::STEREO: {
            yc_.resize(N);
            if (autoWide_()) { lpYI_.run(yI_.data(), n); lpYQ_.run(yQ_.data(), n); }   // ★ b101: AUTO's symmetric RF cut
            for (int k = 0; k < n; ++k) yc_[k] = cf32(yI_[k], yQ_[k]);
            if (rfCut_) rfCut_->process(yc_.data(), n);
            float* S = tmpA_.data(); float* D = d_.data();
            cquamDecode(yc_.data(), dcE_.data(), g_.data(), S, D, n);
            // pilot: 25 Hz on L−R, detected synchronously at the loop rate and subtracted exactly
            const float lockOk = blend_;
            const float target = (pilotOn_ && lockOk > 0.8f) ? 1.0f : 0.0f;
            const float ws = (float)(2.0 * M_PI * 25.0 / fs_);
            const float wc = std::cos(ws), wsn = std::sin(ws);
            float pc = std::cos(pilotPh_), ps = std::sin(pilotPh_);
            for (int k = 0; k < n; ++k) {
                dSum_ += D[k];
                // reconstructed pilot 2·Re(P·e^{jψ}) and its removal
                const float pil = 2.0f * (p2r_ * pc - p2i_ * ps);
                D[k] -= pil;
                if (++dPos_ == K) {
                    const float m = dSum_ / K; dSum_ = 0.0f; dPos_ = 0;
                    if (st_ == St::TRACK) {
                        const float mr = m * pc, mi = -m * ps;     // m·e^{−jψ}
                        p1r_ += aPil_ * (mr - p1r_); p1i_ += aPil_ * (mi - p1i_);
                        p2r_ += aPil_ * (p1r_ - p2r_); p2i_ += aPil_ * (p1i_ - p2i_);
                        pilotAmp_ = 2.0f * std::sqrt(p2r_ * p2r_ + p2i_ * p2i_);
                        // the pilot's phase must stand still against our 25 Hz (a real pilot is crystal)
                        const float ph = std::atan2(p2i_, p2r_);
                        float dph = ph - pilotPrevPh_;
                        if (dph > (float)M_PI) dph -= 2.0f * (float)M_PI; else if (dph < -(float)M_PI) dph += 2.0f * (float)M_PI;
                        pilotPrevPh_ = ph;
                        pilotDrift_ += 0.02f * (std::fabs(dph) * (float)(fs_ / K) - pilotDrift_);   // rad/s
                        const int fu = (int)(fs_ / K);
                        const bool present = pilotAmp_ > (pilotOn_ ? 0.008f : 0.015f) && pilotDrift_ < 2.0f * (float)M_PI * 0.5f;
                        if (present != pilotOn_) { if (++pilotCount_ > fu * 3 / 10) { pilotOn_ = present; pilotCount_ = 0; } }
                        else pilotCount_ = 0;
                    } else { pilotOn_ = false; p1r_ += aPil_ * (0 - p1r_); p1i_ += aPil_ * (0 - p1i_); p2r_ += aPil_ * (p1r_ - p2r_); p2i_ += aPil_ * (p1i_ - p2i_); }
                }
                const float npc = pc * wc - ps * wsn, nps = pc * wsn + ps * wc; pc = npc; ps = nps;
                sep_ += aSep_ * (target * std::min(1.0f, lockOk) - sep_);
                const float dd = sep_ * D[k];
                outL[k] = S[k] + dd;
                if (outR) outR[k] = S[k] - dd;
            }
            pilotPh_ = std::atan2(ps, pc);
            for (int s = 0; s < 2; ++s) if (notchF_[s] > 0.0f) {
                for (int k = 0; k < n; ++k) outL[k] = notch_[s].step(outL[k]);
            }
            if (!outR) break;
            if (notchF_[0] > 0.0f || notchF_[1] > 0.0f) {
                // ★ the same notch on R: mirror the L filter's design with its own state
                Biq* rn = notchR_;
                for (int s = 0; s < 2; ++s) if (notchF_[s] > 0.0f) {
                    rn[s].b0 = notch_[s].b0; rn[s].b1 = notch_[s].b1; rn[s].b2 = notch_[s].b2; rn[s].a1 = notch_[s].a1; rn[s].a2 = notch_[s].a2;
                    for (int k = 0; k < n; ++k) outR[k] = rn[s].step(outR[k]);
                }
            }
            break;
        }
        case Det::DSB: {
            /* ★★ The in-phase arm: both sidebands, coherently — (I − carrier DC)·level in one pass, then the symmetric
             *  auto cut (lpA_: a pass-through 30 % over the listener's edge while inactive) and any heterodyne notch.
             *  The level moves once per 32 samples and slowly, so levelling ahead of the filters changes nothing heard. */
            subMul(yI_.data(), dcI_.data(), g_.data(), outL, n);
            lpA_.run(outL, n);
            for (int s = 0; s < 2; ++s) if (notchF_[s] > 0.0f) for (int k = 0; k < n; ++k) outL[k] = notch_[s].step(outL[k]);
            if (outR) std::memcpy(outR, outL, sizeof(float) * N);
            break;
        }
        default: {                                         // the coherent family
            const int M = hM_;
            float* U = tmpA_.data(); float* L = tmpB_.data();
            // delayed I and |z| — aligned with the Hilbert's own delay (and, at ~10 ms, with the DC estimate's lag)
            dI_.resize((size_t)M + N); dE_.resize((size_t)M + N);
            std::memcpy(dI_.data() + M, yI_.data(), sizeof(float) * N);
            std::memcpy(dE_.data() + M, mag_.data(), sizeof(float) * N);
            /* ★ Plain DSB (equal weights, equal edges) is a·U + (1−a)·L = I exactly: the Hilbert term cancels, so it
             *  is not computed — that is most of SAM's cost, and the usual case. */
            const bool bin = binaural_ && outR && det_ == Det::SAM;   // ★★ b101 Binaural AM — see setBinaural
            const bool dsbPlain = det_ == Det::SAM && !bin && mrcA_ == 0.5f && mrcTarget_ == 0.5f && mrcHi_ == 0.5f && mrcHiT_ == 0.5f
                                  && notchF_[0] <= 0.0f && notchF_[1] <= 0.0f;
            const bool split = det_ == Det::SAM && !bin && splitF_ < (float)userEdge_ - 1.0f && std::fabs(mrcA_ - mrcHi_) > 1e-4f
                               && hLowF_ == splitF_;
            hqLow_.resize(N);
            hilbert_(yQ_.data(), n, hq_.data(), !dsbPlain, split ? hqLow_.data() : nullptr);
            sideSplit(dI_.data(), dcI_.data(), hq_.data(), U, L, n);
            if (notchF_[1] > 0.0f) for (int k = 0; k < n; ++k) U[k] = notch_[1].step(U[k]);
            if (notchF_[0] > 0.0f) for (int k = 0; k < n; ++k) L[k] = notch_[0].step(L[k]);
            float* C = U;
            const bool wide = autoWide_();   // ★ b101: AUTO's cut is on the output (lpS_), envelope fallback included
            if (bin) {
                /* ★★ b101 BINAURAL AM: L = the lower sideband, R = the upper, each through the same envelope fallback
                 *  (unlocked, both ears hear the envelope — mono, centred) and each through its own side's AUTO cut. */
                float* ed = dE_.data();
                blendOut(L, ed, dcE_.data(), g_.data(), bl_.data(), outL, n);
                blendOut(U, ed, dcE_.data(), g_.data(), bl_.data(), outR, n);
                if (wide) { lpS_.run(outL, n); lpSR_.run(outR, n); }
                std::memmove(dI_.data(), dI_.data() + n, sizeof(float) * (size_t)M);
                std::memmove(dE_.data(), dE_.data() + n, sizeof(float) * (size_t)M);
                break;
            }
            switch (det_) {
                case Det::SAM_U: case Det::ECSS_U: if (!wide) lpA_.run(U, n); break;
                case Det::SAM_L: case Det::ECSS_L: if (!wide) lpA_.run(L, n); C = L; break;
                default: {                                 // SAM: both sides, two regions
                    /* C = a·U + (1−a)·L with U − L = −2·H{Q}: above the split a = aHi, below it aLo, so
                     *   out = aHi·U + (1−aHi)·L − 2(aLo − aHi)·H_low{Q}
                     * where H_low is the Hilbert band-limited to the split — linear phase, the full Hilbert's own delay. */
                    mix2(U, L, mrcHi_, n);
                    if (split) {
                        const float k2 = -2.0f * (mrcA_ - mrcHi_);
                        const float* hl = hqLow_.data();
                        for (int k = 0; k < n; ++k) U[k] += k2 * hl[k];
                    }
                    break;
                }
            }
            // envelope fallback, delayed the same, and the blend
            float* ed = dE_.data();
            blendOut(C, ed, dcE_.data(), g_.data(), bl_.data(), outL, n);
            if (wide) lpS_.run(outL, n);
            std::memmove(dI_.data(), dI_.data() + n, sizeof(float) * (size_t)M);
            std::memmove(dE_.data(), dE_.data() + n, sizeof(float) * (size_t)M);
            if (outR) std::memcpy(outR, outL, sizeof(float) * N);
            break;
        }
    }
}

SyncAm::Status SyncAm::status() const {
    Status s;
    if (autoWide_()) {   // ★ b101: AUTO owns the width — always reported, so the labels say what is playing
        s.lockQ = lockDen_ > 0.0f ? std::max(0.0f, std::min(1.0f, lockNum_ / lockDen_)) : 0.0f;
        s.blend = blend_; s.locked = st_ == St::TRACK && blend_ > 0.5f;
        s.offsetHz = (float)(omega_ / K * fs_ / (2.0 * M_PI));
        s.pilot = pilotOn_ && det_ == Det::STEREO; s.pilotLevel = pilotAmp_; s.sep = sep_;
        switch (det_) {
            case Det::SAM_U: case Det::ECSS_U: s.edgeLoHz = 0.0f; s.edgeHiHz = tgt_[1]; break;
            case Det::SAM_L: case Det::ECSS_L: s.edgeLoHz = tgt_[0]; s.edgeHiHz = 0.0f; break;
            case Det::SAM: s.edgeLoHz = tgt_[0]; s.edgeHiHz = tgt_[1]; break;
            default: s.edgeLoHz = s.edgeHiHz = std::min(tgt_[0], tgt_[1]); break;   // envelope / stereo: one symmetric cut
        }
        s.autoCut = true; s.autoWide = true;
        s.appLoHz = app_[0]; s.appHiHz = app_[1];
        s.mrcUpper = mrcA_; s.mrcUpperHi = mrcHi_;
        return s;
    }
    s.lockQ = lockDen_ > 0.0f ? std::max(0.0f, std::min(1.0f, lockNum_ / lockDen_)) : 0.0f;
    s.blend = blend_;
    s.locked = st_ == St::TRACK && blend_ > 0.5f;
    s.offsetHz = (float)(omega_ / K * fs_ / (2.0 * M_PI));
    s.pilot = pilotOn_ && det_ == Det::STEREO;
    s.pilotLevel = pilotAmp_;
    s.sep = sep_;
    const float E = (float)userEdge_;
    const float lo = forceLo_ > 0.0f ? std::min(forceLo_, E) : edgeL_, hi = forceHi_ > 0.0f ? std::min(forceHi_, E) : edgeU_;
    switch (det_) {
        case Det::SAM_U: case Det::ECSS_U: s.edgeLoHz = 0.0f; s.edgeHiHz = hi; break;
        case Det::SAM_L: case Det::ECSS_L: s.edgeLoHz = lo; s.edgeHiHz = 0.0f; break;
        case Det::SAM:   // ★ shown as an edge only where that side is really weighted down (< 0.5) above the split
            s.edgeLoHz = (lo < E - 1.0f && mrcHi_ > 0.5f) ? lo : E;
            s.edgeHiHz = (hi < E - 1.0f && mrcHi_ < 0.5f) ? hi : E;
            break;
        default: s.edgeLoHz = s.edgeHiHz = std::min(lo, hi); break;
    }
    s.autoCut = (s.edgeLoHz > 0.0f && s.edgeLoHz < E - 1.0f) || (s.edgeHiHz > 0.0f && s.edgeHiHz < E - 1.0f);
    s.notchHz = notchF_[1] > 0.0f ? notchF_[1] : (notchF_[0] > 0.0f ? -notchF_[0] : 0.0f);
    s.mrcUpper = mrcA_;
    s.mrcUpperHi = mrcHi_;
    return s;
}

// ── b101 WIDE AUTO: each side's width from what is actually useful ───────────────────────────────────────────────
/* ★★★ WHY NOT THE OLD NOISE ARM. It read the programme off the mirror cross-spectrum Re(Y(f)·Y(−f)), and on skywave
 *  selective fading turns H(f) and H(−f) different, so it under-read a healthy station (6060 kHz cut to 2 kHz, −1.8 dB).
 *  This reads POWER only, per side, so fading cannot hide the programme:
 *    noise N(f)    = the smaller of (a) the quietest band's long-term power anywhere in 1.5 kHz…9 kHz (both sides) and
 *                    (b) that band's own MINIMUM over ~6 s of 0.3 s averages (minimum statistics: a pause, a trough, a
 *                    fade lets the floor show through), times the minimum's bias;
 *    programme S   = what stands above N, mirrored: the mean of the two sides when they agree within 6 dB, else the
 *                    cleaner side's (a sideband 6 dB dirtier than its mirror image is carrying someone else);
 *    interference  = the dirtier side's excess over the programme;
 *  and SAM's side weights from those (maximum-ratio, §2). ★★★ b101 (12-03) the EDGE no longer comes from the band
 *  S/N: AUTO is wide by default and narrows a side only for someone else's signal — a spur or carrier (findSpurs_) or
 *  an adjacent channel's skirt (findNeighbours_). See decideWide_. */
namespace { constexpr float kMinBias = 2.0f; }   // long-term power ÷ its 6 s minimum, on noise alone (measured, §13)
void SyncAm::measureBands_() {
    if (nbM_ <= 0 || (int)binBand_.size() < mN_ / 2) return;
    const int half = mN_ / 2;
    float inst[2][64]; int cnt[64];
    const int nb = std::min(nbM_, 64);
    for (int b = 0; b < nb; ++b) { inst[0][b] = inst[1][b] = 0.0f; cnt[b] = 0; }
    float core = 0.0f;
    const double bin = fs_ / mN_;
    const float wn = 1.0f / std::max(lvl_ * lvl_, 1e-24f);   // carrier-referenced, as measure_
    for (int k = 1; k < half; ++k) {
        const float pu = wn * std::norm(mOut_[(size_t)k]), pl = wn * std::norm(mOut_[(size_t)(mN_ - k)]);
        const double f = k * bin;
        if (f >= 300.0 && f < 2000.0) core += pu + pl;
        const int b = binBand_[k];
        if (b < 0 || b >= nb) continue;
        inst[1][b] += pu; inst[0][b] += pl; ++cnt[b];
    }
    const bool first = mFrames_ == 0;
    for (int sd = 0; sd < 2; ++sd) for (int b = 0; b < nb; ++b) {
        const float v = cnt[b] ? inst[sd][b] / cnt[b] : 0.0f;
        float& st = bSt_[sd][b];
        st = first ? v : st + 0.3f * (v - st);
        if (st < bMin_[sd][b]) bMin_[sd][b] = st;
    }
    /* ★★ b101 WHOSE IS THIS BAND (Stuart 12-03: "the 2.5 really isolated it well" — a station between Panjab and a strong
     *  one below). The station's OWN programme modulates both sidebands with the same audio, so a band's power on the two
     *  sides rises and falls TOGETHER frame by frame (words, notes) — even on skywave, where selective fading turns the
     *  mirror's PHASE (so the cross-spectrum fails, §4) but only slowly changes each side's gain. Another station's
     *  sidebands (on one side, or one on each side at the same level, which mirror each other in level) and noise do
     *  not. So: per band, the correlation of the two sides' 0.1 s band powers over ~15 s. RAW powers, not carrier-
     *  referenced: dividing both sides by OUR carrier's fading would correlate two independent neighbours. */
    {
        const float iwn = 1.0f / wn;
        for (int b = 0; b < nb; ++b) {
            const double x = cnt[b] ? (double)inst[0][b] * iwn / cnt[b] : 0.0, y = cnt[b] ? (double)inst[1][b] * iwn / cnt[b] : 0.0;
            bs_[0][b] += x; bs_[1][b] += y; bq_[0][b] += x * x; bq_[1][b] += y * y; bx_[b] += x * y;
        }
        if (++bN_ >= 20) {                                    // a 2 s block
            const float ab = std::max(1.0f / 8.0f, 1.0f / (float)(++blocks_));
            for (int b = 0; b < nb; ++b) {
                const double ma = bs_[0][b] / bN_, mc = bs_[1][b] / bN_;
                const double va = bq_[0][b] / bN_ - ma * ma, vc = bq_[1][b] / bN_ - mc * mc, cv = bx_[b] / bN_ - ma * mc;
                const float r = va > 0.0 && vc > 0.0 ? (float)(cv / std::sqrt(va * vc)) : 0.0f;
                corrE_[b] += ab * (r - corrE_[b]);
                modE_[0][b] += ab * ((ma > 0.0 ? (float)(va / (ma * ma)) : 0.0f) - modE_[0][b]);
                modE_[1][b] += ab * ((mc > 0.0 ? (float)(vc / (mc * mc)) : 0.0f) - modE_[1][b]);
                bs_[0][b] = bs_[1][b] = bq_[0][b] = bq_[1][b] = bx_[b] = 0.0;
            }
            bN_ = 0;
        }
    }
    coreSt_ = first ? core : coreSt_ + 0.3f * (core - coreSt_);
    coreLt_ = first ? core : coreLt_ + std::max(0.02f, 1.0f / (float)(mFrames_ + 1)) * (core - coreLt_);
    if (++subFrames_ >= 10) {            // one second's minimum into the 6 s history
        for (int sd = 0; sd < 2; ++sd) for (int b = 0; b < nb; ++b) {
            bHist_[sd][(size_t)(histPos_ * nbM_ + b)] = bMin_[sd][b]; bMin_[sd][b] = 3.0e38f; }
        histPos_ = (histPos_ + 1) % 6; histFill_ = std::min(6, histFill_ + 1); subFrames_ = 0;
    }
}

void SyncAm::decideWide_() {
    if (holdDec_ > 0) --holdDec_;
    /* ★ 4 s of evidence first, four whole seconds of minima among it: the first try (2.5 s, two seconds of minima) read
     *  the floor high before any trough had shown it and cut 6130 kHz to 3.75 kHz, then had to widen again. */
    if (st_ != St::TRACK) return;
    if (mFrames_ < 40 || histFill_ < 4) {
        /* ★★ b101 THE WALLS' QUICK LOOK (Stuart 12-03 12:44, 6160 kHz just tuned: "still catching an edge spike" — 6165's
         *  carrier at +5 kHz sat on the 5 kHz edge). A spur or a neighbour's carrier is a stationary line: it needs none
         *  of the 4 s the noise floor does. From 1 s after a tune the lines are looked for, and a wall narrows the edge
         *  AT ONCE (no CALM votes — a line does not come and go with the programme). */
        if (mFrames_ >= 10 && spurOn_ && !std::getenv("VIBE_AMAUTO_NOSPUR")) {
            findSpurs_();
            double e[2]; spurEdges_(std::min(nbM_, 64), e);
            for (int sd = 0; sd < 2; ++sd) snapToWall_(sd, e[sd]);
        }
        return;
    }
    // ★ a pause or a deep fade says nothing about how wide the programme is: no vote either way (no pumping)
    if (coreLt_ > 0.0f && coreSt_ < 0.1f * coreLt_) return;
    const int nb = std::min(nbM_, 64), half = mN_ / 2;
    // (bench A/B: VIBE_AMAUTO_NOSPUR=1 — read each decision, twice a second, so one test process can run both)
    if (spurOn_ && !std::getenv("VIBE_AMAUTO_NOSPUR")) findSpurs_(); else spurF_[0] = spurF_[1] = spurLvl_[0] = spurLvl_[1] = 0.0f;
    double Pl[64], Pu[64], Nl[64], Nu[64], S[64], Il[64], Iu[64]; int cnt[64];
    for (int b = 0; b < nb; ++b) { Pl[b] = Pu[b] = 0.0; cnt[b] = 0; }
    for (int k = 1; k < half; ++k) { const int b = binBand_[k]; if (b < 0 || b >= nb) continue; Pl[b] += pL_[k]; Pu[b] += pU_[k]; ++cnt[b]; }
    auto f0 = [](int b) { return 150.0 + 250.0 * b; };
    double floorP = 1e300;
    for (int b = 0; b < nb; ++b) {
        if (cnt[b]) { Pl[b] /= cnt[b]; Pu[b] /= cnt[b]; }
        if (f0(b) >= 1500.0 && f0(b) + 250.0 <= std::min(userEdge_ - 300.0, (double)autoMax_ + 500.0))
            floorP = std::min(floorP, std::min(Pl[b], Pu[b]));
    }
    if (!(floorP < 1e300)) return;
    for (int b = 0; b < nb; ++b) {
        double tl = bMin_[0][b], tu = bMin_[1][b];
        for (int h = 0; h < histFill_; ++h) { tl = std::min(tl, (double)bHist_[0][(size_t)(h * nbM_ + b)]); tu = std::min(tu, (double)bHist_[1][(size_t)(h * nbM_ + b)]); }
        Nl[b] = std::max(1e-30, std::min(floorP, tl * kMinBias)); Nu[b] = std::max(1e-30, std::min(floorP, tu * kMinBias));
        const double a = std::max(0.0, Pl[b] - Nl[b]), c = std::max(0.0, Pu[b] - Nu[b]);
        const double hi = std::max(a, c), lo = std::min(a, c);
        Il[b] = Iu[b] = 0.0;
        if (hi <= 4.0 * lo) S[b] = 0.5 * (a + c);
        else { S[b] = lo; (a > c ? Il[b] : Iu[b]) = hi - lo; }
    }
    // each detector's own band S/N (the trace; SAM's weights below use S, N and I directly)
    double snrSym[64];
    for (int b = 0; b < nb; ++b) {
        const double nl = Nl[b] + Il[b], nu = Nu[b] + Iu[b];
        snrSym[b] = det_ == Det::SAM ? S[b] / nl + S[b] / nu : 4.0 * S[b] / (nl + nu);
    }
    /* ★★★ b101 WIDE BY DEFAULT (Stuart 12-03, 549 kHz SAM beside Panjab Radio on 558: "try and keep the bandwidth as wide
     *  as possible to preserve audio fidelity"). An edge is narrowed ONLY for a real reason — someone else's signal:
     *    • a SPUR or a neighbour's CARRIER (findSpurs_: narrow, fixed, not part of the modulation) — the edge goes a guard
     *      short of it on its side;
     *    • an ADJACENT CHANNEL's skirt (findNeighbours_) — that side's edge sits just inside the held wall.
     *  Otherwise each side runs to AUTO's ceiling (autoMax_, 9 kHz AM / 6 kHz ECSS). The station's OWN treble being weak
     *  or absent is no reason: the old scan stopped where the programme's band S/N fell under a bar set by its own core
     *  (keepFor, 5…10 dB on a 750 Hz mean), so CNR5 on 549 swung 5 → 2.5/3.3 → 5 kHz with its own programme (minutes
     *  apart; 368 of 480 s at 2.5 kHz on the capture), and every weak station at night sat near the 2.5 kHz floor. That
     *  scan is gone; a weak station now plays wide, hiss and all — accepted (the owner's choice). What it ALSO caught,
     *  and where that went: a neighbour's carrier or a whistle in one band (its "hopeless band") — findSpurs_ calls a
     *  9 kHz raster carrier a line too (549: both 540's and 558's), and a line well above the spurs' level gets a wider
     *  guard (kStrongLine); a neighbour's splatter (its interference term) — findNeighbours_. The pause / fade no-vote
     *  above and the CALM below are unchanged. */
    char stopSide[2] = { '-', '-' };   // (the trace: 's' = that side's edge is a spur's / carrier's wall)
    auto wallFor = [&](int sd) { return spurWall_(sd); };
    auto edgeUnder = [&](double wall, int sd) {
        const double e = edgeUnderWall_(wall, nb);
        if (wall < 1e8) stopSide[sd] = 's';
        return e;
    };
    double want[2];
    switch (det_) {
        case Det::SAM_U: case Det::ECSS_U: want[0] = want[1] = edgeUnder(wallFor(1), 1); break;
        case Det::SAM_L: case Det::ECSS_L: want[0] = want[1] = edgeUnder(wallFor(0), 0); break;
        /* SAM and the symmetric detectors: the lowest line on either side walls both (as before: 630's pair is not always
         *  seen on both sides at once — per side, the edge flicked 4.5/9 kHz with whichever side's count was up) */
        default: want[0] = want[1] = edgeUnder(std::min(wallFor(0), wallFor(1)), 0); break;
    }
    /* ★★ b101 …and an ADJACENT CHANNEL is a wall on its own side (findNeighbours_): that edge sits just inside the held
     *  wall, the other side keeps its own width. The wall alone decides that side — nothing in the station's programme
     *  moves it — so it does not hunt (549: 4.5 kHz from 5 s to the end of the 480 s capture). */
    if (nbrOn_ && !std::getenv("VIBE_AMAUTO_NONBR")) findNeighbours_(Pl, Pu, floorP, nb);
    else nbrF_[0] = nbrF_[1] = 0.0f;
    for (int sd = 0; sd < 2; ++sd) if (nbrF_[sd] > 0.0f) {
        const bool plays = det_ == Det::SAM_U || det_ == Det::ECSS_U ? sd == 1 : det_ == Det::SAM_L || det_ == Det::ECSS_L ? sd == 0 : true;
        if (!plays) continue;
        const double w = std::max((double)autoMin_, 100.0 * std::floor(((double)nbrStart_[sd] - kNbrFineGuardHz) / 100.0));
        if (det_ == Det::SAM) want[sd] = std::min(want[sd], w);          // ★ SAM: per side (the other sideband carries above it)
        else { want[0] = std::min(want[0], w); want[1] = std::min(want[1], w); }   // one-sided / envelope: the one width
    }
    {   // ★★ the gentle noise edge (noiseEdgeOf_): never under kNoiseFloorHz, and only ever narrower than the walls
        const double ne = noiseEdgeOf_(S, Nl, Nu, nb);
        for (int sd = 0; sd < 2; ++sd) want[sd] = std::min(want[sd], ne);
        /* ★★ CROSSTALK IN THE QUIET OF SPEECH (Stuart 12-03: "when a song is playing it's usually strong enough to hide
         *  the crosstalk from overlapping stations, but the DJ talking is where you hear it creeping in, and that's where
         *  the narrowing helps"). While the talk rule has the edge in (the programme NOW narrower than the songs'), on a
         *  station that is not strong (weak_ ≥ 0.5: its 1.5–3.5 kHz p90 ≤ 15 dB over the noise), a side where another
         *  station's signal shows now (xtalk_: the mirror or whose-band test, two bands running — in a song the
         *  station's own sidebands own those bands, in speech the neighbour does) comes in to just under it, past the
         *  3.5 kHz talk floor, as far as AUTO's 2.5 kHz. Back out with the songs. */
        if (talkMode_ && talkEdge_ > 0.0f && weak_ > 0.0f) {
            for (int sd = 0; sd < 2; ++sd) if (xtalk_[sd] > 0.0f) {
                const bool plays = det_ == Det::SAM_U || det_ == Det::ECSS_U ? sd == 1 : det_ == Det::SAM_L || det_ == Det::ECSS_L ? sd == 0 : true;
                if (!plays) continue;
                const double w = std::max((double)autoMin_, (double)xtalk_[sd] - kNbrGuardHz);
                if (det_ == Det::SAM) want[sd] = std::min(want[sd], w);
                else { want[0] = std::min(want[0], w); want[1] = std::min(want[1], w); }
            }
        }
    }
    /* ★★ WIDEN ONLY ONCE EVERYTHING HAS LOOKED (Stuart 12-03 12:47: "it widened up to 7.5K before dropping to 4.5K,
     *  which is where it should be. It should've dropped to 4.5K without widening to 7.5K first"). Narrowing may happen
     *  as soon as anything finds a reason; widening waits until every test that could take it back has had its look
     *  at the new width: the walls (6 decisions), the whose-band test (7 blocks, 14 s), and the noise edge (its first
     *  verdict). Until then the edge may only come in. (Before: a flat 20 s, after which the walls alone could open it
     *  to the carriers' guard, 7.5 kHz, and the noise edge took it back a few seconds later.) */
    {   // ★★★ b103 CLEANER's ceiling by strength (styleCap_) — under the walls, like the noise edge
        const double cap = styleCap_(midP90Db_);
        for (int sd = 0; sd < 2; ++sd) want[sd] = std::min(want[sd], cap);
    }
    ++wideDec_;
    if (wideDec_ < 6 || blocks_ < 7 || noiseEdge_ <= 0.0f)
        for (int sd = 0; sd < 2; ++sd) want[sd] = std::min(want[sd], (double)tgt_[sd]);
    static const bool trace = std::getenv("VIBE_AMAUTO_TRACE") != nullptr;
    if (trace) {
        std::fprintf(stderr, "[amauto] want %.0f/%.0f tgt %.0f/%.0f floor %.2f dB spur %.0f/%.0f (%.0f/%.0f dB) nbr %.0f/%.0f (cand %.0f/%.0f) stop %c/%c noise %.0f/%.0f (%.0f dB, mid %.0f dB, weak %.2f, talk %d, xt %.0f/%.0f) core %.1f dB |", want[0], want[1], tgt_[0], tgt_[1], 10 * std::log10(floorP + 1e-30), spurF_[0], spurF_[1], 10 * std::log10(spurLvl_[0] + 1e-30), 10 * std::log10(spurLvl_[1] + 1e-30), nbrF_[0], nbrF_[1], nbrCand_[0], nbrCand_[1], stopSide[0], stopSide[1], noiseEdge_, talkEdge_, noiseHissDb_, midP90Db_, weak_, (int)talkMode_, xtalk_[0], xtalk_[1], 10 * std::log10(coreSt_ / std::max(coreLt_, 1e-30f) + 1e-9));
        for (int b = 0; b < nb; b += 2) std::fprintf(stderr, " %.1fk:%+.0f", f0(b) / 1000.0, 10 * std::log10(snrSym[b] + 1e-9));
        std::fprintf(stderr, "\n");
    }
    /* ★★ CALM: a verdict must differ from what is playing by ≥ 500 Hz (or 8 %), and hold for six decisions running
     *  (3 s) before the width moves — to the most cautious of those six (narrowing: the widest; widening: the narrowest).
     *  After a move, 4 s with no other. The first verdict on a new signal needs three (1.5 s). */
    /* ★★ b101 FINE STEPS (Stuart 12-03 14:43, 6130: "rather than large jumps it should smoothly flow up and down 3.8 3.9
     *  4.0 4.1 etc and only do the large jumps when it has to"). Within one 100 Hz step of what plays: no vote (the hysteresis —
     *  it does not wander on noise). A SMALL difference (under 500 Hz / 8 %) moves ONE 100 Hz step after six agreeing
     *  decisions (3 s), the applied edge gliding there; a LARGE one jumps, as before, to the most cautious of its votes at
     *  100 Hz resolution. Walls still narrow at once (snapToWall_), widening still only once everything has looked. */
    for (int sd = 0; sd < 2; ++sd) {
        const double cur = tgt_[sd], w = want[sd];
        const double thr = std::max(500.0, 0.08 * cur);
        if (std::fabs(w - cur) < 100.0) { wVotes_[sd] = 0; wDir_[sd] = 0; continue; }
        const bool small = std::fabs(w - cur) < thr;
        const int dir = w < cur ? -1 : 1;
        if (dir != wDir_[sd]) { wVotes_[sd] = 0; wDir_[sd] = dir; }
        wExt_[sd] = wVotes_[sd] == 0 ? (float)w : (dir < 0 ? std::max(wExt_[sd], (float)w) : std::min(wExt_[sd], (float)w));
        ++wVotes_[sd];
        // ★ b101 narrowing on 4 votes (2 s), widening on 6 (3 s) — Stuart 12-03: the narrowing "just a touch slow"
        if (small) {
            if (wVotes_[sd] < 6) continue;
            tgt_[sd] = std::max(autoMin_, std::min(autoMax_, tgt_[sd] + 100.0f * dir));
            wVotes_[sd] = 0; wDir_[sd] = 0;
            continue;
        }
        if (holdDec_ > 0 || wVotes_[sd] < (wFirst_ ? 3 : dir < 0 ? 4 : 6)) continue;
        tgt_[sd] = std::round(wExt_[sd] / 100.0f) * 100.0f;
        tgt_[sd] = std::max(autoMin_, std::min(autoMax_, tgt_[sd]));
        wVotes_[sd] = 0; wDir_[sd] = 0;
        if (sd == 1) { holdDec_ = 6; wFirst_ = false; }
    }
    {   // ★ a spur / carrier wall narrows at once, past the CALM (a stationary line, not programme)
        double e[2]; spurEdges_(nb, e);
        for (int sd = 0; sd < 2; ++sd) snapToWall_(sd, e[sd]);
    }
    if (wVotes_[0] == 0 && wVotes_[1] == 0) wFirst_ = false;   // the first verdict agreed with what is playing
    /* SAM still weighs a dirty side down rather than throw its copy of the programme away (§2): the region split at the
     *  lowest band from which most bands up to the edge carry a neighbour on one side, the weights from each side's
     *  noise + interference below and above it. */
    if (det_ == Det::SAM) {
        const double e = std::min(tgt_[0], tgt_[1]);
        double split = e;
        for (int sd = 0; sd < 2; ++sd) {
            const double* I = sd ? Iu : Il; const double* Nn = sd ? Nu : Nl;
            for (int b = 0; b < nb && f0(b) + 250.0 <= e; ++b) {
                if (f0(b) < 1500.0) continue;
                int d = 0, t = 0;
                for (int c = b; c < nb && f0(c) + 250.0 <= e; ++c) { ++t; d += I[c] > 4.0 * Nn[c] && I[c] > S[c]; }
                const bool dirty = I[b] > 4.0 * Nn[b] && I[b] > S[b];
                if (dirty && d >= 0.6 * t) { split = std::min(split, f0(b)); break; }
            }
        }
        double nuLo = 0, nlLo = 0, nuHi = 0, nlHi = 0;
        for (int b = 0; b < nb && f0(b) + 250.0 <= e; ++b) {
            if (f0(b) + 250.0 <= split) { nuLo += Nu[b] + Iu[b]; nlLo += Nl[b] + Il[b]; } else { nuHi += Nu[b] + Iu[b]; nlHi += Nl[b] + Il[b]; }
        }
        float lo = 0.5f, hi = 0.5f;
        if (armMrc_ && nuLo > 0 && nlLo > 0 && (nuLo > 4.0 * nlLo || nlLo > 4.0 * nuLo))
            lo = (float)std::max(0.05, std::min(0.95, nlLo / (nuLo + nlLo)));
        if (split < e - 1.0 && nuHi > 0 && nlHi > 0) hi = (float)std::max(0.02, std::min(0.98, nlHi / (nuHi + nlHi)));
        else if (std::fabs(tgt_[0] - tgt_[1]) >= 1.0f) {
            // ★★ b101 a neighbour's wall on one side (findNeighbours_): above the narrower edge only the other sideband
            //    plays — the cut (lpS_) is at the wider edge, so each side ends at its own
            split = e; hi = tgt_[1] > tgt_[0] ? 0.98f : 0.02f;
        }
        else { hi = lo; split = userEdge_; }
        if (std::fabs(split - splitF_) >= 500.0 || (split >= userEdge_ - 1.0) != (splitF_ >= (float)userEdge_ - 1.0f)) {
            splitF_ = (float)split;
            if (splitF_ < userEdge_ - 1.0 && splitF_ != hLowF_ && hM_ > 0) designHilbertLow_(splitF_);
        }
        mrcTarget_ = lo; mrcHiT_ = hi;
    } else { mrcTarget_ = 0.5f; mrcHiT_ = 0.5f; }
}

/* ★★ b101 SPURS (Stuart 12-03, RX888 on 630 kHz SAM: "2 symmetrical noise spikes either side … auto wanted 5.5 and 5 kHz
 *  but 4.5 kHz was the better option"). A pair of lines at ±4.85 kHz, each standing in one 250 Hz band, read as programme:
 *  they are mirrored (so S, not interference) and well above the floor, and the 750 Hz mean carried the scan through them
 *  and a band beyond. Their LEVEL is no use — they swung 25 dB (−10…+16 dB about their mean) over 10–30 s on the capture,
 *  and a test on steadiness would have called them programme too. What does differ:
 *    WIDTH   — a line is a few bins: the bin at its peak stands ≥ 7 dB (×5) over the median of its shoulders 200–600 Hz
 *              away, and the bins 3 away (outside a Hann window's main lobe) are ≥ 8 dB under it. Programme, averaged
 *              over 8 s (pU_/pL_), is broad and fills the band; it has no such shape.
 *    PLACE   — a spur's frequency does not move. Each decision that finds the shape credits its bin to a leaky count
 *              (0.97 a decision: ~16 s); a line counts once the count over its bin and the two beside it reaches 24 —
 *              ~20 s of being there on one side, ~7.5 s as a mirrored pair (each side ≥ 8). A held note moves on first.
 *    NOT THE MODULATION — a tone IN the programme (a held note, a jingle: 2.67 kHz for 16 s on the 630 capture, as narrow
 *              and as fixed as the spurs while it lasted) modulates the carrier, so its two sidebands are a coherent
 *              mirror: |U·L| over the 8 s average (pX_, pXi_) is 0.7–0.9 of √(|U|²|L|²) on a ground-wave station. The
 *              spurs' never passed 0.26 (630 kHz; and 6130 kHz's 5 kHz-spaced neighbours' carriers, the same shape).
 *              Skywave turns the mirror's phase, so a held tone's coherence comes and goes (0.05…0.63, 2.06 kHz on
 *              6130): a line seen coherent ONCE (≥ 0.35) is programme and its count, both sides, goes back to nothing.
 *    SYMMETRY — supporting only: a mirrored pair needs half the time of a line on one side.
 *  spurF_[side] = the lowest line from 1.5 kHz up to AUTO's ceiling (one side's own lines, plus the mirror's pair sum). */
void SyncAm::findSpurs_() {
    const int half = mN_ / 2;
    if ((int)lineHits_[0].size() != half) { for (int sd = 0; sd < 2; ++sd) lineHits_[sd].assign((size_t)half, 0.0f); }
    const double bin = fs_ / mN_;
    const int sh0 = std::max(4, (int)std::lround(200.0 / bin)), sh1 = std::max(sh0 + 4, (int)std::lround(600.0 / bin));
    const double fTop = std::min(userEdge_, (double)autoMax_ + 500.0);
    const int kLo = std::max(sh1 + 1, (int)std::ceil(1500.0 / bin)), kHi = std::min(half - sh1 - 1, (int)(fTop / bin));
    float shv[64];
    for (int sd = 0; sd < 2; ++sd) {
        const float* p = sd ? pU_.data() : pL_.data();
        float* h = lineHits_[sd].data();
        for (int k = 0; k < half; ++k) h[k] *= 0.97f;
        for (int k = kLo; k <= kHi; ++k) {
            const float pk = p[k];
            if (!(pk > 0.0f) || pk < p[k - 1] || pk < p[k + 1]) continue;
            if (p[k - 3] * 6.3f > pk || p[k + 3] * 6.3f > pk) continue;        // narrow: ≥ 8 dB down 3 bins away
            int m = 0;
            for (int d = sh0; d <= sh1 && m < 62; ++d) { shv[m++] = p[k - d]; shv[m++] = p[k + d]; }
            std::nth_element(shv, shv + m / 2, shv + m);
            if (pk < 5.0f * shv[m / 2]) continue;                               // stands clear of its shoulders
            // ★ …and it is not the station's own: a tone in the programme modulates the carrier, so its two sidebands
            //   are a coherent mirror (|U·L| averaged ≈ |U||L|); a spur is no part of the modulation. Seen coherent even
            //   once, the line is programme and its count goes (skywave turns the mirror's phase, so a held tone's
            //   coherence comes and goes — 0.05…0.63 on 6130 kHz — while the spurs' never passed 0.26)
            const double xr = (double)pX_[k - 1] + pX_[k] + pX_[k + 1], xi = (double)pXi_[k - 1] + pXi_[k] + pXi_[k + 1];
            const double uu = (double)pU_[k - 1] + pU_[k] + pU_[k + 1], ll = (double)pL_[k - 1] + pL_[k] + pL_[k + 1];
            if (xr * xr + xi * xi > 0.35 * 0.35 * uu * ll) {
                for (int s2 = 0; s2 < 2; ++s2) for (int d = -1; d <= 1; ++d) lineHits_[s2][(size_t)(k + d)] = 0.0f;
                continue;
            }
            /* ★ b101 a line ON A BROADCAST RASTER (within 60 Hz of 5, 9 or 10 kHz) is a neighbour's carrier: stationary
             *  by nature, it needs no 16 s to prove it — counted ×12, it walls in 2 decisions (1 s). Stuart 12-03 12:44,
             *  6160 kHz just tuned: "still catching an edge spike" — 6165's carrier at +5 kHz sat on the 5 kHz edge. */
            const double fk = k * bin;
            const bool onRaster = std::fabs(fk - 5000.0) < 60.0 || std::fabs(fk - 9000.0) < 60.0 || std::fabs(fk - 10000.0) < 60.0;
            h[k] += onRaster ? 12.0f : 1.0f;
        }
    }
    const float heldF[2] = { spurF_[0], spurF_[1] }, heldLvl[2] = { spurLvl_[0], spurLvl_[1] };
    /* ★★ b102 ONLY A LINE THE CUT CAN GET UNDER (Stuart 12-05, 1368 kHz Manx Radio Gold at night: "underwater", the treble
     *  gone for 24 s). The station carries a mirrored pair at ±2.38–2.40 kHz the whole capture (its own modulation: the two
     *  sides within ~2 dB, 1 s mirror coherence 0.1–0.87 — skywave turning the mirror's phase pulls its 8 s coherence under
     *  the 0.35 test, so at 133 s and 144 s it counted as a spur pair). Its wall asked for a 2.0 kHz edge; AUTO's floor
     *  (autoMin_, 2.5 kHz) is ABOVE the line, so the snap went to 2.5 kHz — every bit of 2.5–7.7 kHz programme thrown away
     *  and the line itself still in the audio (an 8th-order cut 2.5 kHz → ~1.7 dB down at 2.39 kHz). A line under
     *  autoMin_ + the spur guard (300 Hz) cannot be cut, so it is no wall: the search starts there. A line above it is
     *  judged exactly as before (630's 4.85 kHz pair, the 5 / 9 / 10 kHz raster carriers). */
    const int kWall = std::max(kLo, (int)std::ceil(((double)autoMin_ + 300.0) / bin));
    for (int sd = 0; sd < 2; ++sd) {
        spurF_[sd] = spurLvl_[sd] = 0.0f;
        const float* h = lineHits_[sd].data(); const float* o = lineHits_[sd ^ 1].data();
        const float* p = sd ? pU_.data() : pL_.data();
        for (int k = kWall; k <= kHi; ++k) {
            const float own = h[k - 1] + h[k] + h[k + 1], mir = o[k - 1] + o[k] + o[k + 1];
            if (own >= 24.0f || (own >= 8.0f && mir >= 8.0f && own + mir >= 24.0f)) {
                const int kp = h[k + 1] > h[k] && h[k + 1] > h[k - 1] ? k + 1 : h[k - 1] > h[k] ? k - 1 : k;   // its own bin
                spurF_[sd] = (float)(kp * bin); spurLvl_[sd] = std::max(p[kp - 1], std::max(p[kp], p[kp + 1])); break;
            }
        }
    }
    /* ★ HELD, as a neighbour's wall is: with the edge now running to AUTO's ceiling, a line that dropped under its count
     *  let the edge straight out past it and back (630 in SAM-U: the upper spur, fading −10 dB, went uncounted for 35 s
     *  and the edge sat at 9 kHz with it in the audio for 16 s of them). A held line goes only after 40 decisions (20 s)
     *  unseen — and never while its MIRROR is still seen at the same offset (a pair is one source: 630's lower line was
     *  counted throughout). */
    const double binHz = bin;
    for (int sd = 0; sd < 2; ++sd) {
        if (spurF_[sd] > 0.0f) { spurGone_[sd] = 0; continue; }
        if (heldF[sd] <= 0.0f) { spurGone_[sd] = 0; continue; }
        const bool mirrored = spurF_[sd ^ 1] > 0.0f && std::fabs(spurF_[sd ^ 1] - heldF[sd]) <= 2.5 * binHz;
        if (mirrored || ++spurGone_[sd] < 40) { spurF_[sd] = heldF[sd]; spurLvl_[sd] = heldLvl[sd]; }
        else spurGone_[sd] = 0;
    }
}

/* ★★ b101 ADJACENT CHANNELS (Stuart 12-03, 549 kHz SAM at night: Panjab Radio on 558, far stronger, its lower sideband down
 *  to ~553 — AUTO sat at 5 kHz "just into the neighbouring station", then 3.3, then 5 again: "I'd cut the upper to 4.5").
 *  The scan read the neighbour's skirt as programme wherever the wanted station had content of its own at the same
 *  offset on the other side (the mirror test takes two sidebands within 6 dB as programme), and its S/N bar is the
 *  station's own, so it rose and fell with both stations' modulation.
 *  The neighbour is read straight off the spectrum instead, per side, on the 8 s band powers (Pl, Pu):
 *    THE SKIRT — from the lowest band b* (≥ 1.5 kHz) on, the side stands ≥ 6 dB over its own mirror (the other side, the
 *                wanted station's reference; the excess in dB averaged over ~30 s of decisions) and ≥ 6 dB over the noise floor in ≥ 75 % of the bands out to 8.5 kHz
 *                (≥ 1 kHz of them), with b* itself so; a DSB programme is a mirror, so a station alone never does this;
 *    THE RASTER — supporting, never required: a carrier line on that side at 9 kHz (Europe/Asia MW), 10 kHz (Americas)
 *                or 5 kHz (SW) eases the share to 60 %;
 *    THE WALL — b*'s lower edge, the trough where the neighbour takes over; the edge goes kNbrGuardHz under it.
 *  HELD, so it does not hunt with either station's modulation (8 s averages already ride over a pause): a wall is set
 *  after 3 decisions running (1.5 s), moves only when a candidate ≥ 500 Hz away has stood for 20 (10 s), and goes only
 *  after 40 decisions (20 s) with no skirt at all (on a ~30 s mean: ~40 s after it really goes) — a neighbour off air or faded out, not between its words. */
void SyncAm::findNeighbours_(const double* Pl, const double* Pu, double floorP, int nb) {
    ++nbrN_;
    auto f0 = [](int b) { return 150.0 + 250.0 * b; };
    const double bin = fs_ / mN_;
    auto carrierAt = [&](const std::vector<float>& p, double fc) {       // a line within ±120 Hz of fc
        const int half = mN_ / 2, k0 = (int)std::lround(fc / bin), w = std::max(1, (int)std::lround(120.0 / bin));
        const int sh0 = std::max(4, (int)std::lround(200.0 / bin)), sh1 = std::max(sh0 + 4, (int)std::lround(600.0 / bin));
        if (k0 + w + sh1 >= half) return false;
        int kp = k0 - w; for (int k = k0 - w; k <= k0 + w; ++k) if (p[(size_t)k] > p[(size_t)kp]) kp = k;
        float v[64]; int m = 0;
        for (int d = sh0; d <= sh1 && m < 62; ++d) { v[m++] = p[(size_t)(kp - d)]; v[m++] = p[(size_t)(kp + d)]; }
        std::nth_element(v, v + m / 2, v + m);
        return p[(size_t)kp] > 10.0f * v[m / 2];
    };
    const float aR = std::max(1.0f / 60.0f, 1.0f / (float)(nbrN_ + 1));
    /* (and AUDIBLE: within 30 dB of the station's own core band level, 300–2000 Hz median — a strong station's leakage
     *  far under its programme, modulated and uncorrelated as it is, walled a lone 9 kHz station's lower side at 6.9) */
    double coreBand = 0.0;
    {
        double c[8]; int m = 0;
        for (int b = 0; b < nb && m < 8; ++b) if (f0(b) >= 300.0 && f0(b) + 250.0 <= 2000.0) c[m++] = 0.5 * (Pl[b] + Pu[b]);
        if (m) { std::sort(c, c + m); coreBand = c[m / 2]; }
    }
    /* ★★ NEIGHBOURS ON BOTH SIDES AT ONCE, or one far stronger whose splatter fills a side (Stuart 12-03: "that
     *  station that had Panjab just above and another super strong one below it — the 2.5 really isolated it well").
     *  Two neighbours at the same level mirror each other, so the side-over-mirror test cannot see them, and a side
     *  splattered from below while the other has Panjab has no clean mirror either. So also WHOSE the band is
     *  (sideCorr_, measureBands_): a band standing ≥ 6 dB over its own noise on this side whose two sides' powers do NOT
     *  move together (correlation < kForeignCorr over ~15 s) is someone else's. Measured: the station's own programme
     *  0.43…1.0 (549 CNR5 at 1.6–3.4 kHz, +5…+8 dB, night skywave; 693, 648 ≥ 0.83), Panjab's skirt on 549 0.05…0.22,
     *  6130's 5 kHz-raster neighbours above 6 kHz −0.03…0.12, noise ±0.1. Used where the mirror test finds nothing, the
     *  same 75 % share out to 8.5 kHz; the wall can go down to AUTO's 2.5 kHz floor. */
    if (std::getenv("VIBE_AMAUTO_BANDS")) {
        for (int b = 0; b < std::min(nb, 64); b += 1) if (f0(b) >= 1500.0)
            std::fprintf(stderr, " %.2f:%.2f/%.2f/%.2f", f0(b) / 1000, sideCorr_(b), modE_[0][b], modE_[1][b]);
        std::fprintf(stderr, "\n");
    }
    for (int sd = 0; sd < 2; ++sd) {
        const double* P = sd ? Pu : Pl; const double* O = sd ? Pl : Pu;
        const std::vector<float>& ps = sd ? pU_ : pL_;
        const bool raster = carrierAt(ps, 9000.0) || carrierAt(ps, 10000.0) || carrierAt(ps, 5000.0);
        const double share = raster ? 0.6 : 0.75;
        int bTop = -1; for (int b = 0; b < nb; ++b) if (f0(b) + 250.0 <= 8500.0) bTop = b;
        // ★ the side's excess over its mirror, in dB, averaged over ~30 s of decisions: where the trough sits moves with
        //   both stations' modulation in the 8 s spectra (3.65…4.9 kHz on the 549 capture); the 30 s mean holds it
        float* R = nbrR_[sd];
        for (int b = 0; b < std::min(nb, 64); ++b) {
            const float r = (float)(10.0 * std::log10((P[b] + 1e-30) / (O[b] + 1e-30)));
            R[b] += aR * (std::max(-30.0f, std::min(30.0f, r)) - R[b]);
        }
        auto byMirror = [&](int b) { return R[b] >= 6.0f && P[b] >= 4.0 * floorP; };
        /* ★ "something there" is MODULATION, not level: a band's 0.1 s power varies far more under a programme (notes,
         *  words, pauses) than under noise, whose spread is fixed by the bins it averages (var/mean² within 2 s blocks,
         *  on AUTO's own fixed channel: 0.22–0.44 on the noise-only bands of 549, 693, 648; 0.63–5.9 under a programme —
         *  549's 540 kHz low audio at −8.5 kHz 0.63–0.88, Panjab's skirt 0.65–2.6, 6130's SW neighbours 1.1–3.7).
         *  The level would not do: between two stations at the same level the quietest band is the trough where their
         *  skirts meet, and the in-band noise under a continuous programme cannot be seen at all. */
        constexpr double modBar = 0.6;
        auto modulated = [&](int b) { return modE_[sd][b] > modBar; };
        // ★ …and on THIS side: the correlation says the two sides are not one programme, not which side is someone
        //   else's — so the side must not be the much quieter one (within 6 dB of its mirror): with Panjab above, CNR5's
        //   own lower side is ~8 dB under it and is not "foreign" for being uncorrelated with Panjab
        // (only once the correlation has 15 s behind it: an early, half-formed one set the first wall anywhere)
        auto byForeign = [&](int b) { return b < 64 && blocks_ >= 7 && modulated(b) && P[b] >= 1e-3 * coreBand && P[b] >= 0.25 * O[b] && sideCorr_(b) < kForeignCorr; };
        auto dirty = [&](int b) { return byMirror(b) || byForeign(b); };
        auto candOf = [&](auto&& dirtyAt) {
            for (int b = 0; b + 3 <= bTop; ++b) {
                // ★ a skirt starts with TWO dirty bands running (6150 pm: one band of the station's own at 3.15 kHz whose
                //   correlation dipped to 0.26 walled the lower edge at 2.9 kHz for 24 s)
                if (f0(b) < 1500.0 || !dirtyAt(b) || !dirtyAt(b + 1)) continue;
                int d = 0, t = 0;
                for (int c = b; c <= bTop; ++c) { ++t; d += dirtyAt(c); }
                if (d >= share * t) return (float)f0(b);
            }
            return 0.0f;
        };
        /* the mirror test first; the whose-band test only where it finds nothing — never mixed band by band: on 549 the
         *  whose-band test alone puts Panjab's outer skirt from 3.65 kHz (−36 dBc, ~8 dB over the floor), and unioned
         *  with the mirror's 4.65 the wall would sit at 3.4, not the 4.5 Stuart asked for there (SAM weighs that side
         *  down above the split in any case) */
        const float candM = candOf(byMirror);
        float cand = candM > 0.0f ? candM : candOf(byForeign);
        nbrCand_[sd] = cand;
        if (cand > 0.0f) nbrMirror_[sd] = candM > 0.0f;
        // a move needs `need` decisions running on that side of the wall, and goes to the MOST CAUTIOUS candidate of the
        // streak (the lowest), not the last: a wandering one (3.9 / 5.4 / 5.65 / 6.15 kHz) took the wall to the last
        auto streak = [&](int need) {
            nbrTo_[sd] = nbrMove_[sd] == 0 ? cand : std::min(nbrTo_[sd], cand);
            if (++nbrMove_[sd] >= need) { nbrF_[sd] = nbrTo_[sd]; nbrMove_[sd] = 0; }
        };
        if (cand > 0.0f) {
            nbrGone_[sd] = 0;
            if (nbrF_[sd] <= 0.0f) { if (++nbrSeen_[sd] >= 3) { nbrF_[sd] = cand; nbrSeen_[sd] = 0; nbrMove_[sd] = 0; } }
            else if (cand >= nbrF_[sd] + 500.0f) {
                /* out: 10 s — and only over a CLEAN gap (no band from the held wall up to the candidate dirty by either
                 *  test): the candidate alone wandered 3.9 → 5.65 → 6.4 kHz on a pair of overlapping skirts (where the
                 *  75 % share starts moves with both stations' modulation) and the wall ratcheted out into them */
                bool clean = true;
                for (int b = 0; b < std::min(nb, 64) && clean; ++b) if (f0(b) >= nbrF_[sd] && f0(b) < cand) clean = !dirty(b);
                if (clean) streak(20); else nbrMove_[sd] = 0;
            }
            else if (cand <= nbrF_[sd] - 500.0f) {
                /* ★★ IN only for a skirt that DOMINATES the gap (every band from the candidate up to the held wall ≥ 12 dB
                 *  over its mirror on the ~30 s mean) for 30 s running. On 549 the candidate crept from 4.65 to 3.9 kHz
                 *  after ~190 s — not the neighbour moving, but CNR5's own 3.7–4.5 kHz content fading, so Panjab's outer
                 *  skirt (−36 dBc, +5…+10 dB over the mirror) won the mirror test there: the station's weak treble again,
                 *  which is no reason to narrow. A neighbour that really fades UP clears 12 dB. */
                bool strong = true;
                for (int b = 0; b < std::min(nb, 64) && strong; ++b)
                    if (f0(b) >= cand && f0(b) < nbrF_[sd]) strong = R[b] >= 12.0f || byForeign(b);
                if (strong) streak(60); else nbrMove_[sd] = 0;
            }
            else nbrMove_[sd] = 0;
        } else {
            nbrSeen_[sd] = 0; nbrMove_[sd] = 0;
            if (nbrF_[sd] > 0.0f && ++nbrGone_[sd] >= 40) { nbrF_[sd] = 0.0f; nbrGone_[sd] = 0; }
        }
        /* ★ b101 WHERE IN ITS BAND THE NEIGHBOUR STARTS (Stuart 12-03 14:43, 6130: AUTO at 3.8 kHz with room to ~4.1 before
         *  the neighbour): the wall is a 250 Hz band's lower edge; the crossing is found between the band under it and
         *  the band itself by linear interpolation of the very test that found it — the side's excess over its mirror
         *  through 6 dB (R, ~30 s mean), or the two sides' correlation down through kForeignCorr — between the two band
         *  centres. The edge then sits kNbrFineGuardHz (200 Hz) under that, at 100 Hz resolution. 549: +2 → +7 dB across
         *  4.4 / 4.65 kHz puts the crossing at ~4.73, the edge 4.5 kHz, as before. */
        //   HELD like the wall itself: it moves only when the crossing has moved more than 200 Hz (549's wandered 4.3–4.5
        //   kHz with the 30 s means, and the fine steps followed it)
        const int bw = (int)std::lround((nbrF_[sd] - 150.0) / 250.0);
        if (nbrF_[sd] <= 0.0f) nbrStart_[sd] = 0.0f;
        else if (bw >= 1 && bw < std::min(nb, 64)) {
            double x = 0.5;
            if (nbrMirror_[sd]) { const double r0 = R[bw - 1], r1 = R[bw]; if (r1 > r0) x = (6.0 - r0) / (r1 - r0); }
            else { const double c0 = sideCorr_(bw - 1), c1 = sideCorr_(bw); if (c0 > c1) x = (c0 - kForeignCorr) / (c0 - c1); }
            x = std::max(0.0, std::min(1.0, x));
            const float st = (float)(f0(bw - 1) + 125.0 + 250.0 * x);
            if (nbrStart_[sd] <= 0.0f || std::fabs(st - nbrStart_[sd]) > 200.0f) nbrStart_[sd] = st;
        } else nbrStart_[sd] = nbrF_[sd];
    }
}

/* ★ The audio cut is an 8th-order Butterworth: a line 300 Hz past a 4.5 kHz edge is only ~6 dB down — fine for 630's
 *  −31 dBc spurs (Stuart: "4.5 kHz was the better option"), not for a neighbour's carrier at −16 dBc (540 beside 549: a
 *  9 kHz whistle). A CARRIER is put ≥ 12 dB down: the edge at 0.84 × its frequency. A carrier is a line on a broadcast
 *  raster (within 60 Hz of 5, 9 or 10 kHz — 630's spurs sat at 4.83, 170 Hz off; 549's carriers on 9.00 to the bin) or
 *  one above kStrongLine. The raster test is what holds it as it fades: 540's carrier fell from 32 to 23 dB over the
 *  capture, across any level threshold, and the edge went 7.5 → 8.75. Returns the wall (Hz), 1e9 = none. */
double SyncAm::spurWall_(int sd) const {
    if (spurF_[sd] <= 0.0f) return 1e9;
    constexpr double kSpurGuardHz = 300.0;
    const double f = spurF_[sd];
    const bool raster = std::fabs(f - 5000.0) < 60.0 || std::fabs(f - 9000.0) < 60.0 || std::fabs(f - 10000.0) < 60.0;
    if (!(raster || spurLvl_[sd] > kStrongLine)) return f - kSpurGuardHz;
    /* ★★ b101 CALIBRATED BY EAR (Stuart 12-03 14:50–15:00, 6130 kHz, the 5 kHz-raster carriers at ±5.004 kHz, −9 / −15
     *  dBc, 22–26 dB over their surroundings): "4.3 is too wide here as there is a squeal", "4.2 avoids it too", "4k seems
     *  clean", 3.8 fine. Through the 8th-order Butterworth, |H|² = 1 / (1 + (f/e)^16), the carrier is 11.1 dB down at 4.3
     *  kHz and 12.6 dB at 4.2 — the squeal stops between. The edge goes where the carrier is kCarrierCutDb (14 dB) down:
     *  e = f / (10^(A/10) − 1)^(1/16) = 0.82 f — 4.1 kHz for a 5 kHz carrier (the middle of his clean 4.0–4.2), 7.4 for a
     *  9 kHz one. (A level-aware guard — the line's height over its surroundings + 3 dB — put 6130 at 3.5: those heights
     *  do not predict the squeal; the programme masks.) */
    return LpCut::edgeFor(f, kCarrierCutDb);
}
/** The top of the last whole 250 Hz band under a wall (≥ 1.5 kHz), clamped to AUTO's range; no wall: AUTO's ceiling. */
double SyncAm::edgeUnderWall_(double wall, int nb) const {
    double e = 150.0 + 250.0 * nb;
    // ★ b101 at 100 Hz, not the 250 Hz band grid (Stuart 12-03 14:43, 6130: "smoothly flow up and down 3.8 3.9 4.0 4.1")
    if (wall < e) e = std::max(1500.0, 100.0 * std::floor(wall / 100.0));
    return std::max((double)autoMin_, std::min((double)autoMax_, e));
}
/** Narrow a side to a spur / carrier wall's edge at once (never widens; the CALM's votes for it are dropped). */
void SyncAm::snapToWall_(int sd, double e) {
    const float w = std::max(autoMin_, std::min(autoMax_, std::floor((float)e / 100.0f) * 100.0f));
    if (w < tgt_[sd] - 1.0f) { tgt_[sd] = w; wVotes_[sd] = 0; wDir_[sd] = 0; }
}
/** This detector's spur / carrier edge per side (as decideWide_ plays it: SAM and the symmetric ones take the lower). */
void SyncAm::spurEdges_(int nb, double* e) const {
    switch (det_) {
        case Det::SAM_U: case Det::ECSS_U: e[0] = e[1] = edgeUnderWall_(spurWall_(1), nb); break;
        case Det::SAM_L: case Det::ECSS_L: e[0] = e[1] = edgeUnderWall_(spurWall_(0), nb); break;
        default: e[0] = e[1] = edgeUnderWall_(std::min(spurWall_(0), spurWall_(1)), nb); break;
    }
}

/* ★★ b101 THE GENTLE NOISE EDGE (Stuart 12-03 08:20: "the narrowing when weak treble helped with noise, but … when a
 *  DJ would speak between songs it would often drop to 2.5k when 3.5k would have been the better choice … the narrowing
 *  doesn't have to be TOO aggressive"). Where the station's own treble is not worth its hiss — and only there — the edge
 *  comes in, but judged so that a stretch of speech between songs cannot pull it:
 *    • per 250 Hz band, the band S/N (the station's programme S over the noise floor N, §13.2) at every decision for the
 *      last 48 s (kNoiseHist; 60 s until Stuart 12-03 12:47 found the narrowing "just a touch slow"), and its 90th
 *      PERCENTILE: a band is the station's treble if it stood clear for 5 s of that — a song keeps it through a link;
 *    • the bar is ABSOLUTE, "above this the band is only noise": p90 ≥ 0 dB (the programme at least as strong as the
 *      noise in that band 10 % of the time). Measured: bands above a station's audio read −1…−8 dB (549 5.4–8 kHz,
 *      693 and 1089 above 6.5 / 5.5 kHz), real treble +3…+27 dB. The edge = the top of the last band from 3.5 kHz up
 *      that passes, the scan stopping at 750 Hz (three bands) of failures;
 *    • HYSTERESIS: the edge comes IN only to where even the 0 dB bar fails, and goes OUT as soon as the bands beyond it
 *      pass 3 dB — between the two it stays put (549's 3.5–4.9 kHz treble swings across 3 dB over minutes);
 *    • the FLOOR is 3.0 kHz (kNoiseFloorHz) — never the 2.5 kHz that only another station's signal may take it to;
 *    • and only when the hiss is AUDIBLE: the noise in the bands it would cut, against the station's programme in the
 *      bands it keeps (medians over the minute), above −25 dB. A strong clean station (693: −29 dB) stays wide —
 *      the empty bands above its audio cost nothing.
 *  Slow by construction (a band leaves after ~43 s of failing), prompt to widen (6 s of treble, plus the 8 s average
 *  the band powers are taken over), and blind to everything the walls handle — it only ever narrows under them. */
double SyncAm::noiseEdgeOf_(const double* S, const double* Nl, const double* Nu, int nb) {
    auto f0 = [](int b) { return 150.0 + 250.0 * b; };
    /* ★★★ b103 the style: DEFAULT 0 dB to stay / 3 dB out (b102, exactly); CLEANER a band must stand 3 dB over its noise
     *  to stay and 6 dB to come back; FIDELITY keeps a band down to −3 dB and lets it back at 0 dB */
    const double kBarIn = autoStyle_ == 1 ? 2.0 : autoStyle_ == 2 ? 0.5 : 1.0;
    const double kBarOut = autoStyle_ == 1 ? 4.0 : autoStyle_ == 2 ? 1.0 : 2.0;
    talkEdge_ = 0.0f; weak_ = 0.0f;                  // (no talk verdict unless reached below)
    if ((int)nHist_.size() < kNoiseHist * nbM_) return autoMax_;
    for (int b = 0; b < nb; ++b) {
        const double n = det_ == Det::SAM_U || det_ == Det::ECSS_U ? Nu[b] : det_ == Det::SAM_L || det_ == Det::ECSS_L ? Nl[b] : 0.5 * (Nl[b] + Nu[b]);
        nHist_[(size_t)(nHistPos_ * nbM_ + b)] = (float)(S[b] / std::max(n, 1e-30));
    }
    nHistPos_ = (nHistPos_ + 1) % kNoiseHist; nHistFill_ = std::min(kNoiseHist, nHistFill_ + 1);
    /* the SHORT-term programme for the talk rule: the band powers' ~0.3 s average (bSt_), not the 8 s one — an 8 s
     *  exponential takes ~25 s to forget a song's treble 15 dB over the noise, so the DJ had nearly finished before
     *  the edge came in. The cleaner side's excess (a neighbour on one side is not programme). */
    if ((int)nHistS_.size() == kShortDec * nbM_) {
        for (int b = 0; b < nb; ++b) {
            const double xl = std::max(0.0, (double)bSt_[0][b] - Nl[b]) / std::max(Nl[b], 1e-30), xu = std::max(0.0, (double)bSt_[1][b] - Nu[b]) / std::max(Nu[b], 1e-30);
            const double x = det_ == Det::SAM_U || det_ == Det::ECSS_U ? xu : det_ == Det::SAM_L || det_ == Det::ECSS_L ? xl : std::min(xl, xu);
            nHistS_[(size_t)(nHistSPos_ * nbM_ + b)] = (float)x;
        }
        nHistSPos_ = (nHistSPos_ + 1) % kShortDec; nHistSFill_ = std::min(kShortDec, nHistSFill_ + 1);
    }
    /* ★ CROSSTALK NOW: the station's own speech is a mirror; a band whose short-term power stands ≥ 6 dB over its mirror
     *  AND ≥ 6 dB over the noise is someone else's showing through. A leaky count (×0.8 a decision) of such decisions;
     *  where two bands running hold ≥ 3, that side's crosstalk starts (decideWide_ uses it only in talk). */
    for (int sd = 0; sd < 2; ++sd) {
        xtalk_[sd] = 0.0f;
        const double* Ns = sd ? Nu : Nl;
        for (int b = 0; b < nb && b < 64; ++b) {
            const double p = bSt_[sd][b], o = bSt_[sd ^ 1][b];
            xHits_[sd][b] = 0.8f * xHits_[sd][b] + ((p >= 4.0 * o && p >= 4.0 * Ns[b]) ? 1.0f : 0.0f);
        }
        for (int b = 0; b + 1 < nb && b + 1 < 64; ++b)
            if (f0(b) >= 1500.0 && xHits_[sd][b] >= 3.0f && xHits_[sd][b + 1] >= 3.0f) { xtalk_[sd] = (float)f0(b); break; }
    }
    if (nHistFill_ < 10) { noiseEdge_ = 0.0f; return autoMax_; }
    float p90[64], p50[64], v[kNoiseHist];
    for (int b = 0; b < nb; ++b) {
        for (int h = 0; h < nHistFill_; ++h) v[h] = nHist_[(size_t)(h * nbM_ + b)];
        const int q9 = (int)(0.9 * (nHistFill_ - 1)), q5 = (nHistFill_ - 1) / 2;
        std::nth_element(v, v + q9, v + nHistFill_); p90[b] = v[q9];
        std::nth_element(v, v + q5, v + q9); p50[b] = v[q5];
    }
    /* ★★ A WEAK STATION COMES IN PROMPTLY (Stuart 12-03 11:52, 540 kHz by day: "a signal this weak should drop to say
     *  3K" — AUTO showed 7.5 kHz, walled only by 531/549's carriers). On the capture the edge did come in, to 3.5 kHz —
     *  but only after 20 s of decisions + 4 s of evidence from a tune, and a retune keeps the width that was playing
     *  (7.5 from the station before) while every tuning step starts the clock again: on the air that reads as "went the
     *  wrong way". The minute's history protects a station that HAS treble in its songs from a DJ's talk; a station whose
     *  whole sideband is weak — even 1.5–3.5 kHz, the heart of speech, stands under 6 dB at its own 90th percentile
     *  (540: −1…+2 dB; 549 CNR5 at night +4…+12; any station with songs far more) — has none to protect, so it may act
     *  after 5 s (10 decisions) instead of 15 (30 decisions; 20 until 12-03 12:47). */
    float mid[8]; int nm = 0;
    for (int b = 0; b < nb && nm < 8; ++b) if (f0(b) >= 1500.0 && f0(b) + 250.0 <= 3500.0) mid[nm++] = p90[b];
    std::sort(mid, mid + nm);
    midP90Db_ = nm ? (float)(10.0 * std::log10(std::max(mid[nm / 2], 1e-9f))) : 99.0f;
    if (nHistFill_ < 30 && midP90Db_ >= kWeakMidDb) { noiseEdge_ = 0.0f; return autoMax_; }
    auto edgeOn = [&](const float* p, double bar) {
        double e = kNoiseFloorHz; int fails = 0;
        for (int b = 0; b < nb; ++b) {
            if (f0(b) + 250.0 <= kNoiseFloorHz) continue;
            if (p[b] >= bar) { e = f0(b) + 250.0; fails = 0; } else if (++fails >= 3) break;
        }
        return std::min((double)autoMax_, e);
    };
    auto edgeAt = [&](double bar) { return edgeOn(p90, bar); };
    const double eIn = edgeAt(kBarIn), eOut = edgeAt(kBarOut);
    double cur = noiseEdge_ > 0.0f ? noiseEdge_ : autoMax_;
    if (cur > eIn) cur = eIn; else if (cur < eOut) cur = eOut;
    noiseEdge_ = (float)cur;
    // audible? the noise it cuts (one N per band) against the programme it keeps (median S/N, in N units)
    double prog = 0.0; int cut = 0;
    for (int b = 0; b < nb; ++b) {
        if (f0(b) + 250.0 <= cur) prog += std::max(0.0f, p50[b]);
        else if (f0(b) < autoMax_) ++cut;
    }
    noiseHissDb_ = cut > 0 ? (float)(10.0 * std::log10(cut / std::max(prog, 1e-9))) : -99.0f;
    // ★★★ b103 CLEANER cuts hiss 6 dB quieter than DEFAULT calls audible; FIDELITY only hiss 6 dB louder
    if (noiseHissDb_ < kHissDb + (autoStyle_ == 1 ? -6.0f : autoStyle_ == 2 ? 6.0f : 0.0f)) return autoMax_;
    /* ★★ TALK BETWEEN SONGS, GENTLY (Stuart 12-03: "I don't mind it narrowing on a DJ talking, it just needs to be less
     *  aggressive — if a song kept it at say 6K, a DJ shouldn't drop it to 2.5K, it should drop to maybe 3.5–4K, and only
     *  really if the signal is weak like Caroline gets in the evening. A strong signal like BBC R5 should stay wide").
     *  `cur` is the width the songs hold (the 48 s p90 above). Over the last 6 s alone (kShortDec) the same test gives
     *  the width the programme has NOW — a DJ's voice, ~3 kHz. The edge may follow it in, but:
     *    • never under talkFloor = 0.62 × the songs' width, and never under 3.5 kHz on talk (6 kHz songs → 3.7);
     *    • by how WEAK the station is: the whole way for a programme ≤ 10 dB over the noise at its 1.5–3.5 kHz p90
     *      (midP90Db_: 549 CNR5 +2…+6, 630 +3…+5, 6150 +4…+16, 648 by day +9…+11), none of it at ≥ 20 dB (693, 1089),
     *      linearly between;
     *    • never wider than the songs' width; and back out once the treble is back (widening through the CALM's six
     *      votes). A station weak throughout (540) is already at its songs' width, 3.0. */
    const int ns = std::max(1, nHistSFill_);
    float p90s[64];
    for (int b = 0; b < nb; ++b) {
        for (int j = 0; j < ns; ++j) v[j] = nHistS_[(size_t)(j * nbM_ + b)];
        const int q = (int)(0.9 * (ns - 1));
        std::nth_element(v, v + q, v + ns); p90s[b] = v[q];
    }
    const double eNow = edgeOn(p90s, kBarIn);
    const double weak = std::max(0.0, std::min(1.0, (20.0 - midP90Db_) / 10.0));   // 1 = ≤ 10 dB, 0 = ≥ 20 dB
    weak_ = (float)weak;
    // ★★★ b103 CLEANER: talk may take it to 3 kHz / half the songs' width; FIDELITY: no talk rule (it rides the programme)
    const double talkFloor = std::min(cur, autoStyle_ == 1 ? std::max(kNoiseFloorHz, 0.5 * cur) : std::max(kTalkFloorHz, 0.62 * cur));
    const double floorNow = cur - (cur - talkFloor) * weak;
    /* ENGAGED only when the programme now is clearly narrower than the songs (≤ 80 % of their width), released when it
     *  is back over 90 % — in a song the short window's edge swings 6.1…7.4 kHz with the music, and followed directly it
     *  pumped the edge 6.25 ↔ 7.0 kHz through every song */
    //   … and each change of mode must hold: in after 8 decisions (4 s) of talk; out after 10 (5 s) of music, and not
    //   before 15 s in talk — CNR5's own speech on 549 flicked the short window across the line every few seconds and
    //   the edge with it (21 changes in 480 s)
    if (weak <= 0.0 || autoStyle_ == 2) { talkMode_ = false; talkCnt_ = 0; }
    else if (!talkMode_) { talkCnt_ = eNow <= 0.8 * cur ? talkCnt_ + 1 : 0; if (talkCnt_ >= 8) { talkMode_ = true; talkCnt_ = 0; talkAge_ = 0; } }
    else { ++talkAge_; talkCnt_ = eNow >= 0.9 * cur ? talkCnt_ + 1 : 0; if (talkCnt_ >= 10 && talkAge_ >= 30) { talkMode_ = false; talkCnt_ = 0; } }
    //   In talk the edge sits AT the talk floor — two states, the songs' width and the talk width, not the short window's
    //   own edge (it swung 3.5 ↔ 4.9 kHz within CNR5's talk and the edge followed)
    talkEdge_ = talkMode_ ? (float)std::min(cur, floorNow) : (float)cur;
    return std::max(autoStyle_ == 2 ? kFidelityFloorHz : kNoiseFloorHz, (double)talkEdge_);
}

/* ★★★ b103 CLEANER's CEILING (Stuart 12-06: "it should still learn the conditions but it prefers 3-5K for noise reduction
 *  and only go wider on super strong stable stations like BBC 5 Live"). By the station's strength — the median of its
 *  1.5–3.5 kHz bands' 90th-percentile S/N (midP90Db_, the same measure the talk rule weighs: 549 CNR5 +2…+6 dB, 630
 *  +3…+5, 648 by day +9…+11, 693 / 1089 ≥ 20):
 *     ≤ 8 dB   3.5 kHz          (weak: as the car, but the walls and the noise edge may still take it in further)
 *     8–16 dB  3.5 → 5 kHz
 *    16–20 dB  5 kHz
 *    20–26 dB  5 kHz → AUTO's ceiling (9 kHz)   — only a rock-solid station opens past 5
 *  Until the minute's history has a verdict (midP90Db_ = 99) there is no cap: the start width holds as in DEFAULT, and
 *  widening waits for the noise edge's first verdict anyway (decideWide_), by which time this has its measure. */
double SyncAm::styleCap_(double midDb) const {
    if (autoStyle_ != 1 || midDb >= 90.0) return 1e9;
    auto lerp = [](double x, double x0, double x1, double y0, double y1) {
        const double t = std::max(0.0, std::min(1.0, (x - x0) / (x1 - x0))); return y0 + (y1 - y0) * t; };
    double cap = midDb < 16.0 ? lerp(midDb, 8.0, 16.0, 3500.0, 5000.0) : midDb < 20.0 ? 5000.0 : lerp(midDb, 20.0, 26.0, 5000.0, (double)autoMax_);
    return std::max((double)autoMin_, 100.0 * std::round(cap / 100.0));
}

void SyncAm::applyWide_() {
    notchF_[0] = notchF_[1] = 0.0f;
    switch (det_) {
        case Det::SAM_U: case Det::ECSS_U: lpS_.design(fs_, app_[1]); break;
        case Det::SAM_L: case Det::ECSS_L: lpS_.design(fs_, app_[0]); break;
        case Det::SAM:
            if (binaural_) { lpS_.design(fs_, app_[0]); lpSR_.design(fs_, app_[1]); break; }   // ★★ b101 Binaural AM: each ear its side's edge
            lpS_.design(fs_, std::max(app_[0], app_[1])); break;   // ★ b101: per side (the split weighs above the narrower)
        case Det::ENV: case Det::STEREO: {
            const double e = std::min(app_[0], app_[1]);
            lpYI_.design(fs_, e); lpYQ_.design(fs_, e);
            if (rfCut_) rfCut_->setBandwidth(0.0);
            break;
        }
    }
}

}  // namespace vibedsp
