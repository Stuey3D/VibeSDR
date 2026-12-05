// voice_clean.cpp — VoiceNR and AudioImpulseBlanker. See voice_clean.h for what, why and the literature.
// Original VibeSDR code, written 2026-12-02 from the papers cited there (clean-room: docs/v12/CLEAN-NR.md).
#include "voice_clean.h"
#include "simd_internal.h"
#include "third_party/pffft/pffft.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace vibedsp {
namespace {

// ════════════════════════════════════════════════════════════════════════════════════════════════════════════════
// A four-lane float vector — the same three branches as simd_internal.h (NEON / SSE2 / scalar). Every hot loop
// below is written once against these, so the three paths compute the same arithmetic in the same order; the
// only differences are rounding (armv7's reciprocal-and-refine division, SSE2's lack of FMA), checked by the
// test against the scalar reference.
// ════════════════════════════════════════════════════════════════════════════════════════════════════════════════
#if VIBE_NEON
using V = float32x4_t;
using M = uint32x4_t;
inline V vset(float a) { return vdupq_n_f32(a); }
inline V vld(const float* p) { return vld1q_f32(p); }
inline void vst(float* p, V v) { vst1q_f32(p, v); }
inline V vadd(V a, V b) { return vaddq_f32(a, b); }
inline V vsub(V a, V b) { return vsubq_f32(a, b); }
inline V vmul(V a, V b) { return vmulq_f32(a, b); }
inline V vmax(V a, V b) { return vmaxq_f32(a, b); }
inline V vmin(V a, V b) { return vminq_f32(a, b); }
inline V vabs(V a) { return vabsq_f32(a); }
inline M vgt(V a, V b) { return vcgtq_f32(a, b); }
inline M vlt(V a, V b) { return vcltq_f32(a, b); }
inline V vsel(M m, V a, V b) { return vbslq_f32(m, a, b); }
inline bool vany(M m) { return vmaxvq_u32(m) != 0; }
inline V vdiv(V a, V b) {
#if defined(__aarch64__)
    return vdivq_f32(a, b);
#else
    V r = vrecpeq_f32(b);                          // ★ armv7 has no divide: estimate + two Newton steps (~1 ulp)
    r = vmulq_f32(r, vrecpsq_f32(b, r));
    r = vmulq_f32(r, vrecpsq_f32(b, r));
    return vmulq_f32(a, r);
#endif
}
inline V vfloor(V x) {                             // floor for |x| < 2^23, same on both ARM ISAs
    const V t = vcvtq_f32_s32(vcvtq_s32_f32(x));   // truncation toward zero
    return vsubq_f32(t, vbslq_f32(vcgtq_f32(t, x), vdupq_n_f32(1.0f), vdupq_n_f32(0.0f)));
}
inline V vpow2i(V n) {                             // 2^n for integral n in [-126, 127]
    const int32x4_t e = vshlq_n_s32(vaddq_s32(vcvtq_s32_f32(n), vdupq_n_s32(127)), 23);
    return vreinterpretq_f32_s32(e);
}
inline void vsplit(V x, V& mant, V& expo) {        // x = mant * 2^expo, mant in [1,2)
    const int32x4_t b = vreinterpretq_s32_f32(x);
    expo = vcvtq_f32_s32(vsubq_s32(vshrq_n_s32(b, 23), vdupq_n_s32(127)));
    mant = vreinterpretq_f32_s32(vorrq_s32(vandq_s32(b, vdupq_n_s32(0x007fffff)), vdupq_n_s32(0x3f800000)));
}
#elif VIBE_SSE
using V = __m128;
using M = __m128;
inline V vset(float a) { return _mm_set1_ps(a); }
inline V vld(const float* p) { return _mm_loadu_ps(p); }
inline void vst(float* p, V v) { _mm_storeu_ps(p, v); }
inline V vadd(V a, V b) { return _mm_add_ps(a, b); }
inline V vsub(V a, V b) { return _mm_sub_ps(a, b); }
inline V vmul(V a, V b) { return _mm_mul_ps(a, b); }
inline V vmax(V a, V b) { return _mm_max_ps(a, b); }
inline V vmin(V a, V b) { return _mm_min_ps(a, b); }
inline V vabs(V a) { return sseAbs(a); }
inline M vgt(V a, V b) { return _mm_cmpgt_ps(a, b); }
inline M vlt(V a, V b) { return _mm_cmplt_ps(a, b); }
inline V vsel(M m, V a, V b) { return sseSel(m, a, b); }
inline bool vany(M m) { return _mm_movemask_ps(m) != 0; }
inline V vdiv(V a, V b) { return _mm_div_ps(a, b); }
inline V vfloor(V x) {
    const V t = _mm_cvtepi32_ps(_mm_cvttps_epi32(x));
    return _mm_sub_ps(t, _mm_and_ps(_mm_cmpgt_ps(t, x), _mm_set1_ps(1.0f)));
}
inline V vpow2i(V n) {
    const __m128i e = _mm_slli_epi32(_mm_add_epi32(_mm_cvttps_epi32(n), _mm_set1_epi32(127)), 23);
    return _mm_castsi128_ps(e);
}
inline void vsplit(V x, V& mant, V& expo) {
    const __m128i b = _mm_castps_si128(x);
    expo = _mm_cvtepi32_ps(_mm_sub_epi32(_mm_srli_epi32(b, 23), _mm_set1_epi32(127)));
    mant = _mm_castsi128_ps(_mm_or_si128(_mm_and_si128(b, _mm_set1_epi32(0x007fffff)), _mm_set1_epi32(0x3f800000)));
}
#else
struct V { float v[4]; };
struct M { bool v[4]; };
#define VMAP(expr) V r; for (int i = 0; i < 4; ++i) r.v[i] = (expr); return r
inline V vset(float a) { VMAP(a); }
inline V vld(const float* p) { VMAP(p[i]); }
inline void vst(float* p, V a) { for (int i = 0; i < 4; ++i) p[i] = a.v[i]; }
inline V vadd(V a, V b) { VMAP(a.v[i] + b.v[i]); }
inline V vsub(V a, V b) { VMAP(a.v[i] - b.v[i]); }
inline V vmul(V a, V b) { VMAP(a.v[i] * b.v[i]); }
inline V vmax(V a, V b) { VMAP(a.v[i] > b.v[i] ? a.v[i] : b.v[i]); }
inline V vmin(V a, V b) { VMAP(a.v[i] < b.v[i] ? a.v[i] : b.v[i]); }
inline V vabs(V a) { VMAP(std::fabs(a.v[i])); }
inline M vgt(V a, V b) { M m; for (int i = 0; i < 4; ++i) m.v[i] = a.v[i] > b.v[i]; return m; }
inline M vlt(V a, V b) { M m; for (int i = 0; i < 4; ++i) m.v[i] = a.v[i] < b.v[i]; return m; }
inline V vsel(M m, V a, V b) { VMAP(m.v[i] ? a.v[i] : b.v[i]); }
inline bool vany(M m) { return m.v[0] || m.v[1] || m.v[2] || m.v[3]; }
inline V vdiv(V a, V b) { VMAP(a.v[i] / b.v[i]); }
inline V vfloor(V x) { VMAP(std::floor(x.v[i])); }
inline V vpow2i(V n) { VMAP(std::ldexp(1.0f, (int)n.v[i])); }
inline void vsplit(V x, V& mant, V& expo) {
    for (int i = 0; i < 4; ++i) {
        uint32_t b; std::memcpy(&b, &x.v[i], 4);
        expo.v[i] = (float)((int)(b >> 23) - 127);
        const uint32_t mb = (b & 0x007fffffu) | 0x3f800000u;
        std::memcpy(&mant.v[i], &mb, 4);
    }
}
#undef VMAP
#endif

inline V vmla(V a, V b, V c) { return vadd(a, vmul(b, c)); }

/** e^x, |rel err| < 2e-7 on [-87, 88]: x·log2e = n + f, 2^f by its Taylor series in f·ln2 to the 6th power. */
inline V vexp(V x) {
    x = vmin(vmax(x, vset(-87.0f)), vset(88.0f));
    const V t = vmul(x, vset(1.44269504089f));
    const V n = vfloor(vadd(t, vset(0.5f)));
    const V r = vmul(vsub(t, n), vset(0.69314718056f));          // |r| <= ln2/2
    V p = vset(1.0f / 720.0f);
    p = vmla(vset(1.0f / 120.0f), p, r);
    p = vmla(vset(1.0f / 24.0f), p, r);
    p = vmla(vset(1.0f / 6.0f), p, r);
    p = vmla(vset(0.5f), p, r);
    p = vmla(vset(1.0f), p, r);
    p = vmla(vset(1.0f), p, r);
    return vmul(p, vpow2i(n));
}

/** ln x for x > 0 (normal floats): x = m·2^e, m folded into [√½, √2), ln m = 2·atanh(s), s = (m−1)/(m+1), to s^9. */
inline V vlog(V x) {
    V m, e;
    vsplit(x, m, e);
    const M big = vgt(m, vset(1.41421356f));
    m = vsel(big, vmul(m, vset(0.5f)), m);
    e = vsel(big, vadd(e, vset(1.0f)), e);
    const V s = vdiv(vsub(m, vset(1.0f)), vadd(m, vset(1.0f)));
    const V s2 = vmul(s, s);
    V p = vset(1.0f / 9.0f);
    p = vmla(vset(1.0f / 7.0f), p, s2);
    p = vmla(vset(1.0f / 5.0f), p, s2);
    p = vmla(vset(1.0f / 3.0f), p, s2);
    p = vmla(vset(1.0f), p, s2);
    return vmla(vmul(e, vset(0.69314718056f)), vmul(vset(2.0f), s), p);
}

/** exp(½·E1(v)) — the MMSE-LSA gain's special-function factor — for v in [1e-6, 40].
 *  E1 by Abramowitz & Stegun: the convergent series 5.1.11 for v < 1 (to v^5, |err| < 3e-4), the rational
 *  approximation 5.1.56 for v ≥ 1 (|rel err| < 5e-5). Both branches are evaluated and the lane picks one. */
inline V vlsaFactor(V v) {
    v = vmin(vmax(v, vset(1e-6f)), vset(40.0f));
    // series: −γ − ln v + v − v²/4 + v³/18 − v⁴/96 + v⁵/600
    V ser = vset(1.0f / 600.0f);
    ser = vmla(vset(-1.0f / 96.0f), ser, v);
    ser = vmla(vset(1.0f / 18.0f), ser, v);
    ser = vmla(vset(-0.25f), ser, v);
    ser = vmla(vset(1.0f), ser, v);
    ser = vmul(ser, v);
    ser = vsub(vsub(ser, vset(0.5772156649f)), vlog(v));
    // rational: e^-v / v · (v² + 2.334733 v + 0.250621) / (v² + 3.330657 v + 1.681534)
    const V num = vmla(vmla(vset(0.250621f), v, vset(2.334733f)), v, v);   // 0.250621 + 2.334733v + v²
    const V den = vmla(vmla(vset(1.681534f), v, vset(3.330657f)), v, v);
    const V rat = vdiv(vmul(vexp(vsub(vset(0.0f), v)), num), vmul(v, den));
    const V e1 = vsel(vlt(v, vset(1.0f)), ser, rat);
    return vexp(vmul(vset(0.5f), e1));
}

inline int roundUp4(int k) { return (k + 3) & ~3; }

/** Σ a[i]·b[i] (SIMD). ★ Its own, not simd_internal's dotReal, so that the vector and scalar builds add in the SAME
 *  order (four lanes, then (l0+l2)+(l1+l3), then the tail): the blanker makes yes/no decisions on these sums, and a
 *  last-bit difference must not flip one between platforms. */
inline float vdot(const float* a, const float* b, int n) {
    V acc = vset(0.0f);
    int i = 0;
    for (; i + 4 <= n; i += 4) acc = vmla(acc, vld(a + i), vld(b + i));
    float t[4]; vst(t, acc);
    float r = (t[0] + t[2]) + (t[1] + t[3]);
    for (; i < n; ++i) r += a[i] * b[i];
    return r;
}

/** max |x[i]| over n samples (SIMD). */
inline float maxAbs(const float* x, int n) {
    V m = vset(0.0f);
    int i = 0;
    for (; i + 4 <= n; i += 4) m = vmax(m, vabs(vld(x + i)));
    float t[4]; vst(t, m);
    float r = std::max(std::max(t[0], t[1]), std::max(t[2], t[3]));
    for (; i < n; ++i) r = std::max(r, std::fabs(x[i]));
    return r;
}

float* alignedBlock(size_t floats) {
    float* p = (float*)pffft_aligned_malloc(floats * sizeof(float));
    if (p) std::memset(p, 0, floats * sizeof(float));
    return p;
}

} // namespace

// ════════════════════════════════════════════════════════════════════════════════════════════════════════════════
// VoiceNR
// ════════════════════════════════════════════════════════════════════════════════════════════════════════════════

VoiceNR::VoiceNR(int sampleRate) { configure(sampleRate); }
VoiceNR::~VoiceNR() { freeAll(); }

void VoiceNR::freeAll() {
    if (fft_) { pffft_destroy_setup((PFFFT_Setup*)fft_); fft_ = nullptr; }
    if (mem_) { pffft_aligned_free(mem_); mem_ = nullptr; }
    if (memS_) { pffft_aligned_free(memS_); memS_ = nullptr; }
    inL_ = inR_ = olaL_ = olaR_ = outqL_ = outqR_ = frameS_ = specL_ = specR_ = nullptr;
    st_ = false;
}

void VoiceNR::configure(int sampleRate) {
    freeAll();
    rate_ = std::max(8000, std::min(192000, sampleRate));
    // ★ Frame ≈ 21 ms (the smallest power of two ≥ 20 ms): 256 at 12 kHz, 512 at 24 kHz, 1024 at 48 kHz.
    //   Short enough that a syllable onset is not smeared ahead of itself (pre-echo), long enough to resolve a
    //   voice's harmonics (47 Hz bins). Measured against 43 ms in CLEAN-NR.md: same suppression, crisper onsets.
    int n = 64;
    while (n < (int)std::lround(rate_ * 0.020)) n *= 2;
    if (frameOverride_ >= 64) n = frameOverride_;
    n_ = n; h_ = n / 2; k_ = n / 2 + 1; kp_ = roundUp4(k_ + 1);
    fft_ = pffft_new_setup(n_, PFFFT_REAL);

    // win, in, frame, spec, work, ola : n each; outq: h; 7 per-bin arrays of kp
    const size_t total = (size_t)n_ * 6 + h_ + (size_t)(kp_ + 8) * 21 + 64;
    mem_ = alignedBlock(total);
    float* p = mem_;
    auto take = [&](size_t c) { float* q = p; p += (c + 3) & ~size_t(3); return q; };
    win_ = take(n_); in_ = take(n_); frame_ = take(n_); spec_ = take(n_); work_ = take(n_); ola_ = take(n_);
    outq_ = take(h_);
    re_ = take(kp_); im_ = take(kp_); pow_ = take(kp_ + 8) + 4; lam_ = take(kp_ + 8) + 4; pbar_ = take(kp_); s2_ = take(kp_);
    gain_ = take(kp_); ps_ = take(kp_); smin_ = take(kp_);
    for (auto& m : mins_) m = take(kp_);
    pk1_ = take(kp_ + 8) + 4; pkNow_ = take(kp_ + 8) + 4; stab_ = take(kp_ + 8) + 4; tonal_ = take(kp_); gprev_ = take(kp_);
    tage_ = take(kp_); xi_ = take(kp_ + 8) + 4;

    // √(periodic Hann): analysis × synthesis = Hann, which sums to exactly 1 at 50 % overlap.
    for (int i = 0; i < n_; ++i) win_[i] = (float)std::sqrt(0.5 - 0.5 * std::cos(2.0 * M_PI * i / n_));

    // Recursive constants are specified at the papers' 16 ms frame step and rescaled to this hop, so the
    // TIME constants are the same at every rate and frame size.
    const double hopRatio = (double)h_ / rate_ / 0.016;
    // ★ 0.95, not the paper's 0.8: a noise floor that moves over ~0.3 s instead of ~0.07 s. Measured on our clips
    //   (CLEAN-NR.md) it is better on every one — less speech leaks into the estimate between syllables — and an HF
    //   band's noise changes over seconds (QSB, a neighbour keying up), not tens of milliseconds.
    aNoise_ = (float)std::pow(0.95, hopRatio);   // Gerkmann & Hendriks 2012: α_pow (their 0.8 — see above)
    aPbar_  = (float)std::pow(0.9, hopRatio);    // … stagnation guard smoothing 0.9
    aRel_   = (float)std::pow(0.9, hopRatio);
    carEvery_ = std::max(1, (int)std::lround(0.085 * rate_ / h_));   // the carrier history's step (~85 ms; 118 = 10 s)
    aMusic_ = (float)std::pow(0.97, hopRatio);   // music-likeness smoothing (~0.5 s)    // speech-presence release (~150 ms)
    aPs_    = (float)std::pow(0.3, hopRatio);    // the minimum-statistics floor's periodogram smoothing (light: ~15 ms)
    subLen_ = std::max(1, (int)std::lround(0.4 * rate_ / h_));   // four 0.4 s sub-windows = a 1.6 s minimum
    aDD_    = (float)std::pow(0.98, hopRatio);   // Ephraim & Malah decision-directed α = 0.98
    applyStrength();
    reset();
}

/* ★★★ THE STRENGTH CURVE IS VIBESERVER'S, MEASURED (Stuart 12-02: "how our servers noise reduction works i am happy
 *     with"). The server's previous NR was run as a black box over the test clips at seven strengths and its OUTPUT
 *     measured (docs/v12/CLEAN-NR.md): how far the noise falls between words, how much further it falls under speech,
 *     how much the voice itself is attenuated. These two tables are those measurements — the behaviour, not its code —
 *     and the floor below is set to land on them. Note the flat step 0.75 → 1.0: the old engine did nothing more there,
 *     and the sliders (web nrStrength, app onLocalNR) were tuned on that; kept so the slider feels the same. */
namespace {
// ★★ 1.4 → 2.0 IS NEW (Stuart 12-02): the old engine stopped at 1.4, so the slider's top quarter did nothing. A new
//    client sends up to 2.0 there; an old server clamps it to 1.4 (as today), an old client never sends more than 1.4.
const float kStrength[8]    = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 1.2f, 1.4f, 2.0f};
const float kSilenceDb[8]   = {0.0f, -2.40f, -5.47f, -8.44f, -8.44f, -9.50f, -10.22f, -15.0f};   // noise between words (2.0: a target; measured ~12–14 dB on speech)
const float kUnderSpeech[8] = {0.0f, -0.16f, -0.58f, -1.40f, -1.40f, -1.63f, -1.89f, -2.6f};    // further, under speech
float interpStrength(const float* tab, float s) {
    if (s <= kStrength[0]) return tab[0];
    for (int i = 1; i < 8; ++i)
        if (s <= kStrength[i]) {
            const float t = (s - kStrength[i - 1]) / (kStrength[i] - kStrength[i - 1]);
            return tab[i - 1] + t * (tab[i] - tab[i - 1]);
        }
    return tab[7];
}
} // namespace

void VoiceNR::applyStrength() {
    const float s = strength_;
    // Calibrated on the clips (CLEAN-NR.md): the LSA gain sits above its floor more often the deeper the floor is, so
    // the floor goes 10 % deeper than the target at 5.5 dB and ~20 % at 10 dB; the extra depth ×1.7 (applied in
    // proportion to the frame's speech presence) lands the noise under speech.
    const float target = interpStrength(kSilenceDb, s);
    const float floorDb = target * (1.10f + 0.025f * std::max(0.0f, -target - 5.5f));
    gmin_ = std::pow(10.0f, floorDb / 20.0f);                       // 0 dB at strength 0 = the input, untouched
    extraDb_ = 1.7f * interpStrength(kUnderSpeech, s);              // the floor's extra depth while speech is present
    xiMin_ = std::pow(10.0f, (floorDb - 1.0f) / 10.0f);             // Cappé: ξ floor just under the gain floor
}

void VoiceNR::setStrength(float s) {
    if (!(s >= 0.0f)) s = 0.0f;
    userStrength_ = std::min(s, 2.0f);
    // ★★★ THE SLIDER IS A HARD CEILING (Stuart 12-02: 100 % → 75 %, the badge read NR87 then stuck at NR78). Lowered
    //     under the strength in use, AUTO drops to it AT ONCE — never a glide down from above, and never parked there
    //     by the hysteresis below (78 % = 0.975 vs 75 % = 0.9375 is a 0.0375 gap, inside its 0.04). AUTO's own moves
    //     below the ceiling still glide.
    if (!auto_ || strength_ > userStrength_) { strength_ = userStrength_; applyStrength(); }
}

/* ★★★ NR AUTO (Stuart 12-02: "when the station comes in super strong the NR won't be needed as much so it could back off
 *     and then when it fades and the hiss kicks in it ramps up"). The slider is the MAXIMUM; the strength actually used
 *     follows the channel's SNR (setChannelSnrDb — VibeServer's sig.snr, passband over noise in the same bandwidth):
 *     ≤ kAutoLoDb → the whole slider, ≥ kAutoHiDb → kAutoFloor of it (a little hiss shaping stays), a raised-cosine
 *     between. UP fast (τ 0.25 s: catch the hiss as a fade lets it in), DOWN slow (τ 4 s: no pumping) — and never more
 *     than ~1 dB of floor per frame, so the gain floor glides. Unknown SNR (NaN) = the whole slider (as AUTO off) — so a
 *     caller must hand it a real figure: VibeServer passes the one its signal meter shows (local_sdr_shim.cpp, sig.snr,
 *     else the meter's own chan − floor fallback), never a NaN the meter does not show.
 *     ★★★ strengthInUse() ≤ strength() ALWAYS: lowering the slider under the strength in use takes effect at once.
 *     Everything else — the broadcast-music hint, the carrier-aware fade — reads the strength in use, so they stack:
 *     strong → light NR with full instrument protection; fading → the slider's NR, and the fade eases the hiss down. */
float VoiceNR::autoFactor(float snrDb) {
    if (!std::isfinite(snrDb)) return 1.0f;
    if (snrDb <= kAutoLoDb) return 1.0f;
    if (snrDb >= kAutoHiDb) return kAutoFloor;
    const float t = (snrDb - kAutoLoDb) / (kAutoHiDb - kAutoLoDb);
    const float c = 0.5f + 0.5f * std::cos(3.14159265f * t);           // 1 → 0
    return kAutoFloor + (1.0f - kAutoFloor) * c;
}

void VoiceNR::autoStep_() {
    if (!auto_) { if (strength_ != userStrength_) { strength_ = userStrength_; applyStrength(); } return; }
    // ★★ b102 BINAURAL AM: THE SNR OF THE AUDIO THIS NR ACTUALLY GETS (Stuart 12-05: "the NR should be last so it only has
    //   to clean up what the rest of the processing cannot do … if the NR is running off the SNR from the unprocessed signal
    //   its too high"). snrDb_ is the channel's, measured before the coherence filter; that filter has already taken the
    //   hiss down by its own cut, so Adaptive is credited with it: the power-mean of the coherence gain over 1–4.5 kHz (the
    //   hiss band), in dB, smoothed over ~1 s. No coherence gain (AM stereo, Binaural I/Q, mono, every other mode) = no
    //   credit = as before.
    if (creditOn_ && st_ && priorG_ && priorK_ == k_) {
        const int b0 = (int)(1000.0f * n_ / rate_), b1 = std::min(k_ - 1, (int)(4500.0f * n_ / rate_));
        double m = 0.0; for (int b = b0; b <= b1; ++b) m += (double)priorG_[b] * priorG_[b];
        const float inst = -10.0f * std::log10((float)std::max(m / std::max(1, b1 - b0 + 1), 1e-6));
        cohCut_ += (1.0f - std::exp(-(float)h_ / rate_ / 1.0f)) * (inst - cohCut_);
    } else cohCut_ = 0.0f;
    float target = userStrength_ * autoFactor(snrDb_ + cohCut_);
    // ★ hysteresis: a target within 0.04 of where we are is where we are — the SNR's own wander does not pump the NR
    if (std::fabs(target - strength_) < 0.04f) target = strength_;
    if (strength_ > userStrength_) { strength_ = userStrength_; applyStrength(); return; }   // ★★★ the ceiling (setStrength)
    const float dt = (float)h_ / rate_;
    const float a = target > strength_ ? 1.0f - std::exp(-dt / 0.25f) : 1.0f - std::exp(-dt / 4.0f);
    float next = strength_ + a * (target - strength_);
    const float maxStep = 0.03f;                                          // ≈ 1 dB of floor per frame at most
    next = std::max(strength_ - maxStep, std::min(strength_ + maxStep, next));
    next = std::min(next, userStrength_);                                // never above the slider
    if (std::fabs(next - strength_) > 1e-5f) { strength_ = next; applyStrength(); }
}

void VoiceNR::reset() {
    if (!mem_) return;
    std::memset(in_, 0, sizeof(float) * n_);
    std::memset(ola_, 0, sizeof(float) * n_);
    std::memset(outq_, 0, sizeof(float) * h_);
    std::memset(lam_, 0, sizeof(float) * kp_);
    std::memset(pbar_, 0, sizeof(float) * kp_);
    std::memset(s2_, 0, sizeof(float) * kp_);
    std::memset(ps_, 0, sizeof(float) * kp_);
    for (int b = 0; b < kp_; ++b) smin_[b] = 3.4e38f;
    for (auto& m : mins_) for (int b = 0; b < kp_; ++b) m[b] = 3.4e38f;
    if (memS_) {   // ★ b101 linked stereo: the ears' audio in flight goes with the mid's
        for (float* a : { inL_, inR_, olaL_, olaR_ }) std::memset(a, 0, sizeof(float) * n_);
        std::memset(outqL_, 0, sizeof(float) * h_); std::memset(outqR_, 0, sizeof(float) * h_);
    }
    std::memset(pk1_ - 4, 0, sizeof(float) * (kp_ + 8));
    std::memset(pkNow_ - 4, 0, sizeof(float) * (kp_ + 8));
    for (int b = -4; b < kp_ + 4; ++b) stab_[b] = 1.0f;          // "noise-like" until measured
    std::memset(tonal_, 0, sizeof(float) * kp_);
    std::memset(tage_, 0, sizeof(float) * kp_);
    std::memset(xi_ - 4, 0, sizeof(float) * (kp_ + 8));
    std::memset(gprev_, 0, sizeof(float) * kp_);
    subCount_ = 0; subFilled_ = 0;
    pos_ = 0; frames_ = 0; q_ = 0.0f; refGainDb_ = inGainDb_; cnrMed_ = NAN; fadeDb_ = 0.0f; fadeG_ = 1.0f; fadeOutG_ = 1.0f; carFill_ = 0; carPos_ = 0; carTick_ = 0; guard_ = 0.0f; guardLive_ = false; music_ = 0.0f; flux_ = 0.0f; broadRun_ = 0; bm_ = bcastTarget_ ? 1.0f : 0.0f;
}

void VoiceNR::process(float* io, int n) {
    if (!fft_) return;
    if (st_) leaveLinked_();
    int i = 0;
    while (i < n) {
        const int take = std::min(h_ - pos_, n - i);
        std::memcpy(in_ + (n_ - h_) + pos_, io + i, sizeof(float) * take);
        std::memcpy(io + i, outq_ + pos_, sizeof(float) * take);
        pos_ += take; i += take;
        if (pos_ == h_) { pos_ = 0; runFrame(); }
    }
}

/* ★★★ b101 LINKED STEREO (voice_clean.h processLinked). The MID goes through the mono engine's own input (in_), so its
 *     analysis — noise tracking, Adaptive NR, the gain — is the mono engine's, unchanged; runFrame then synthesises the
 *     two EARS with that frame's gain (synthEar_) instead of the mid. */
void VoiceNR::enterLinked_() {
    if (!memS_) {
        const size_t total = (size_t)n_ * 7 + (size_t)h_ * 2 + 64;
        memS_ = alignedBlock(total);
        float* p = memS_;
        auto take = [&](size_t c) { float* q = p; p += (c + 3) & ~size_t(3); return q; };
        inL_ = take(n_); inR_ = take(n_); olaL_ = take(n_); olaR_ = take(n_); frameS_ = take(n_); specL_ = take(n_); specR_ = take(n_);
        outqL_ = take(h_); outqR_ = take(h_);
    }
    // ★ from mono: what is in flight was L = R = the mono audio — both ears carry on from it, no gap
    std::memcpy(inL_, in_, sizeof(float) * n_);  std::memcpy(inR_, in_, sizeof(float) * n_);
    std::memcpy(olaL_, ola_, sizeof(float) * n_); std::memcpy(olaR_, ola_, sizeof(float) * n_);
    std::memcpy(outqL_, outq_, sizeof(float) * h_); std::memcpy(outqR_, outq_, sizeof(float) * h_);
    st_ = true;
}

void VoiceNR::leaveLinked_() {
    // ★ back to mono: in_ already holds the mid; the output in flight becomes the ears' mid too
    for (int i = 0; i < n_; ++i) ola_[i] = 0.5f * (olaL_[i] + olaR_[i]);
    for (int i = 0; i < h_; ++i) outq_[i] = 0.5f * (outqL_[i] + outqR_[i]);
    st_ = false;
}

void VoiceNR::processLinked(float* l, float* r, int n) {
    if (!fft_) return;
    if (!st_) enterLinked_();
    int i = 0;
    while (i < n) {
        const int take = std::min(h_ - pos_, n - i);
        float* dm = in_ + (n_ - h_) + pos_;
        float* dl = inL_ + (n_ - h_) + pos_;
        float* dr = inR_ + (n_ - h_) + pos_;
        for (int k = 0; k < take; ++k) {
            const float a = l[i + k], b = r[i + k];
            dm[k] = 0.5f * (a + b); dl[k] = a; dr[k] = b;
        }
        std::memcpy(l + i, outqL_ + pos_, sizeof(float) * take);
        std::memcpy(r + i, outqR_ + pos_, sizeof(float) * take);
        pos_ += take; i += take;
        if (pos_ == h_) { pos_ = 0; runFrame(); }
    }
}

void VoiceNR::processLinkedInterleaved(float* lr, int n) {
    if (!fft_ || n <= 0) return;
    // in blocks of a hop, de-interleaved on the stack — no allocation on the audio thread
    float l[512], r[512];
    int i = 0;
    while (i < n) {
        const int m = std::min(512, n - i);
        for (int k = 0; k < m; ++k) { l[k] = lr[2 * (i + k)]; r[k] = lr[2 * (i + k) + 1]; }
        processLinked(l, r, m);
        for (int k = 0; k < m; ++k) { lr[2 * (i + k)] = l[k]; lr[2 * (i + k) + 1] = r[k]; }
        i += m;
    }
}

/* One ear's analysis: window, FFT (ordered: [DC, Nyq, r1, i1, …]) — the mono analysis on another input. SIMD. */
void VoiceNR::anaEar_(float* in, float* spec) {
    const int N = n_, H = h_;
    for (int i = 0; i < N; i += 4) vst(frameS_ + i, vmul(vld(in + i), vld(win_ + i)));
    std::memmove(in, in + H, sizeof(float) * (N - H));
    pffft_transform_ordered((PFFFT_Setup*)fft_, frameS_, spec, work_, PFFFT_FORWARD);
}

/* One ear's synthesis: × THIS frame's gain_ (real — the ear keeps its own phase), inverse, synthesis window + overlap-add
 * — the mono synthesis, sample for sample, on another spectrum. SIMD. */
/** ★★ b102 THE COMBINED CUT CAP (setPriorGain): per bin, gc = the coherence filter's gain already on the audio, gn = this
 *  frame's NR gain. The combined gc·gn may go no deeper than min(gc, gn) × allow (the deeper of the two alone, plus the
 *  allowance), nor than the fixed ceiling if one is set — so gn is raised to target / gc where it would, never above 1. Only
 *  gain_ (what is applied) moves; gprev_ / s2_ (the NR's own memory) keep the NR's own decision, so the NR behaves exactly
 *  as alone. */
void VoiceNR::capStack_() {
    const int K = k_;
    if (gmin_ > 0.98f) return;   // NR at strength 0 = off: nothing to cap (gn = 1 would otherwise undo the coherence filter)
    const float a = stackAllow_ > 1.0f ? 1.0f / stackAllow_ : 1.0f, ce = stackCeil_;
    const float lgmin = std::log10(std::max(gmin_, 1e-4f)), span = stackSpanDb_ / 20.0f;
    bool any = false;
    for (int b = 0; b < K; ++b) {
        const float gc = std::max(priorG_[b], 1e-4f), gn = gain_[b];
        float t = (stackReNr_ ? gn : std::min(gc, gn)) * a;   // re NR alone (bench) / re the deeper of the two (shipping)
        if (span > 0.0f) {
            // ★ PRESENCE: how far NR has lifted this bin off its floor says whether programme is there. At the floor (hiss,
            //   pauses) the two stack as before; spanDb above it (programme) the combination is held to the cap. Between, the
            //   coherence filter's share of the cut is scaled: target = cap × gc^(1 − p).
            const float p = std::min(1.0f, std::max(0.0f, (std::log10(std::max(gn, 1e-4f)) - lgmin) / span));
            t *= std::pow(gc, 1.0f - p);
        }
        if (ce > 0.0f) t = std::max(t, std::min(ce, gc));   // a fixed floor on the total — never below coherence alone
        // ★ up to 1 / gc, i.e. at most back to the level before the coherence filter: on a weak station the coherence
        //   filter ALONE cuts the mids 10–12 dB (its floor) — measured 12-05 — so a cap that could only stop NR adding to it
        //   could never hold the combination to NR alone's cut. Re NR, the coherence cut is limited, not just NR's.
        if (gc * gn < t) { gain_[b] = std::min(stackReNr_ ? 1.0f / gc : 1.0f, t / gc); any = true; }
    }
    if (any) ++capFrames_;
}

void VoiceNR::synthEar_(float* spec, float* ola, float* outq) {
    const int N = n_, H = h_, K = k_;
    float* specS_ = spec;
    specS_[0] *= gain_[0];
    specS_[1] *= gain_[K - 1];
    {
        int b = 1;
#if VIBE_NEON
        for (; b + 4 <= K - 1; b += 4) {
            const float32x4_t g = vld1q_f32(gain_ + b);
            float32x4x2_t z = vld2q_f32(specS_ + 2 * b);
            z.val[0] = vmulq_f32(z.val[0], g); z.val[1] = vmulq_f32(z.val[1], g);
            vst2q_f32(specS_ + 2 * b, z);
        }
#elif VIBE_SSE
        for (; b + 4 <= K - 1; b += 4) {
            const __m128 g = _mm_loadu_ps(gain_ + b);
            __m128 r, m; sseLoad2(specS_ + 2 * b, r, m);
            sseStore2(specS_ + 2 * b, _mm_mul_ps(r, g), _mm_mul_ps(m, g));
        }
#endif
        for (; b < K - 1; ++b) { specS_[2 * b] *= gain_[b]; specS_[2 * b + 1] *= gain_[b]; }
    }
    pffft_transform_ordered((PFFFT_Setup*)fft_, specS_, frameS_, work_, PFFFT_BACKWARD);
    const V sc = vset(1.0f / N);
    for (int i = 0; i < N; i += 4)
        vst(ola + i, vmla(vld(ola + i), vmul(vld(frameS_ + i), sc), vld(win_ + i)));
    std::memcpy(outq, ola, sizeof(float) * H);
    std::memmove(ola, ola + H, sizeof(float) * (N - H));
    std::memset(ola + (N - H), 0, sizeof(float) * H);
}

/* ★★★ AGC-COMPENSATED NOISE ESTIMATE (Stuart 12-02, a fading Floyd on 6150: "keep the NR at the same level … the hiss
 *     stays removed"). The receiver's AGC raises its gain as a carrier fades, so the hiss at the NR's input jumps at
 *     once — and an estimate that has to LEARN the new level (rate-limited, ~0.5 dB a frame) lets the fade come up as
 *     louder hiss. The pipeline tells us the gain it applied (setInputGainDb); every level-valued piece of state is
 *     moved by exactly that change, in the frame it happens, before the tracker runs — so the tracker's own rate limit
 *     never sees it. SIMD. */
void VoiceNR::compensateGain_() {
    const float d = inGainDb_ - refGainDb_;
    if (!(std::fabs(d) > 0.01f) || !std::isfinite(d)) return;
    refGainDb_ = inGainDb_;
    if (frames_ == 0) return;
    const V r = vset(std::pow(10.0f, d / 10.0f));
    float* arr[] = { lam_, ps_, smin_, s2_, pk1_, mins_[0], mins_[1], mins_[2], mins_[3] };
    for (float* a : arr)
        for (int b = 0; b < kp_; b += 4) vst(a + b, vmul(vld(a + b), r));   // +inf (an empty minimum) stays +inf
}

/* ★★★ CARRIER-AWARE FADE (AM family). When the carrier fades the programme goes and what is left is hiss — even with
 *     the hiss at the slider's depth, a fade still sounds like the station dissolving into noise. The carrier-to-noise
 *     ratio is measured here: the carrier at this input (setCarrierDb + the gain the pipeline applied, so in the same
 *     units as the audio) against the noise power this NR is tracking (Parseval on its noise PSD). As the carrier sinks
 *     below its own recent median (a slow tracker — a steady weak station sits ON its median and is never touched) AND
 *     the CNR is towards the noise (under ~28 dB, fully at 16 dB — the estimate reads a little high, it carries some programme),
 *     the output is eased down — from 3 dB below the median, fully by 9 dB below — to a depth the slider sets (14 dB × strength: gentle low on the slider, close to silence at the
 *     top). Attack 200 ms, release 100 ms, a per-sample ramp: no gate, no chop, no click. Off for every other mode. */
void VoiceNR::fadeFrame_() {
    float target = 0.0f;
    if (std::isfinite(carDb_) && frames_ > 4) {
        V acc = vset(0.0f);
        for (int b = 0; b < kp_; b += 4) acc = vadd(acc, vld(lam_ + b));
        float t[4]; vst(t, acc);
        const float sumLam = (t[0] + t[2]) + (t[1] + t[3]);
        const float noiseDb = 10.0f * std::log10(std::max(4.0f * sumLam / ((float)n_ * (float)n_), 1e-30f));
        const float cnr = carDb_ + inGainDb_ - noiseDb;
        const float hopScale = (float)h_ / rate_ / 0.01067f;
        (void)hopScale;
        // the FADE DEPTH is the carrier's own drop below its MEDIAN OVER THE LAST ~10 s (a steady station, however
        // weak, sits on it); the CNR says whether the drop has taken it towards the noise. (The CNR is not used for the
        // depth: the noise estimate carries some programme, so it moves less than the carrier does.) The history takes a
        // value every ~85 ms; the receiver's carrier level is itself smoothed, so nothing faster is needed.
        if (++carTick_ >= carEvery_) {
            carTick_ = 0;
            carHist_[carPos_] = carDb_; carPos_ = (carPos_ + 1) % kCarHist; if (carFill_ < kCarHist) ++carFill_;
            float tmp[kCarHist];
            std::memcpy(tmp, carHist_, sizeof(float) * carFill_);
            std::nth_element(tmp, tmp + carFill_ / 2, tmp + carFill_);
            cnrMed_ = tmp[carFill_ / 2];
        }
        const float depth = carFill_ >= 12 ? cnrMed_ - carDb_ : 0.0f;   // ≥ ~1 s of history before it acts
        const float f = std::min(1.0f, std::max(0.0f, (depth - 3.0f) / 6.0f))
                      * std::min(1.0f, std::max(0.0f, (28.0f - cnr) / 12.0f));
        target = -14.0f * strength_ * f;
        lastCnr_ = cnr;
    } else { cnrMed_ = NAN; carFill_ = 0; }
    const float dt = (float)h_ / rate_;
    const float a = target < fadeDb_ ? 1.0f - std::exp(-dt / 0.20f) : 1.0f - std::exp(-dt / 0.10f);
    fadeDb_ += a * (target - fadeDb_);
    const float g1 = std::pow(10.0f, fadeDb_ / 20.0f), g0 = fadeOutG_;
    fadeG_ = g1;
    // ★★★ b102 Adaptive's fade guard: the fade goes into the next frame's per-bin gain (the hiss bins), not onto the output.
    //     fadeOutG_ = what the output last had (= fadeG_ whenever the guard is not live: today's ramp exactly).
    if (guardLive_) { fadeOutG_ = 1.0f; return; }
    fadeOutG_ = g1;
    if (g0 == 1.0f && g1 == 1.0f) return;
    // linear ramp g0 → g1 over the hop (SIMD)
    const float step = (g1 - g0) / h_;
    const V st4 = vset(4.0f * step);
    V g = vset(0.0f);
    { float t4[4] = { g0 + step, g0 + 2 * step, g0 + 3 * step, g0 + 4 * step }; g = vld(t4); }
    if (st_) {   // ★ b101 linked stereo: the same ramp on both ears
        const V g0v = g;
        for (int i = 0; i < h_; i += 4) { vst(outqL_ + i, vmul(vld(outqL_ + i), g)); g = vadd(g, st4); }
        g = g0v;
        for (int i = 0; i < h_; i += 4) { vst(outqR_ + i, vmul(vld(outqR_ + i), g)); g = vadd(g, st4); }
        return;
    }
    for (int i = 0; i < h_; i += 4) { vst(outq_ + i, vmul(vld(outq_ + i), g)); g = vadd(g, st4); }
}

/* ★★★ b102 ADAPTIVE NR's FADE GUARD (Stuart 12-05: "NR STABLE > DEEP — steady natural floor, never gating/pumping"; he runs
 *     Adaptive, which raises the NR as a station fades). Measured on a fading SW music station (6130 kHz, the carrier down
 *     up to 30 dB, NR at the web's 50 %, Adaptive on): in the fades the PROGRAMME came out ~1.2 dB thinner than outside them
 *     at the median and up to 7–10 dB at the worst moments — two causes, both in a fade only:
 *       • the carrier-aware fade (fadeFrame_) eased the WHOLE output down — the programme with the hiss;
 *       • the spectral gain took programme bins down: the AGC lifts the hiss at once (compensateGain_ — rightly), the
 *         decision-directed ξ lags a partial that climbs out of it, so a bin well over the noise is cut like noise.
 *     In a fade, with Adaptive on, the guard keeps ADAPTIVE'S HISS CONTROL and protects the PROGRAMME:
 *       • the carrier-aware fade goes into the per-bin gain instead of the output — the hiss bins still go down by it;
 *       • a bin over the noise estimate (its ±1-bin mean power 3 → 7 dB over λ, ramped in) keeps at least the
 *         power-subtraction gain √(1 − λ/P) — only the noise it carries is taken, never the programme under it. The
 *         three bins' mean keeps hiss bins out (a hiss bin's 3-bin mean passes 2× on ~6 % of frames and only at the foot
 *         of the ramp; one bin alone would pass 2× on 14 %) — measured: the hiss in fades is cut 2.3 dB (2.5 without).
 *     The weight: the carrier 0 → 2 dB under its own ~10 s median (the carrier-aware fade's history) → 0 → 1, on in
 *     ~20 ms, released over ~1.2 s (binaural_coherence's fade guard) — the NR comes back as the station does, no step.
 *     (Swept 12-05 on 6130: a 2 → 6 dB onset left the fades' programme 0.4 dB thinner than outside them; 0 → 2 dB is level.)
 *     ★★★ ADAPTIVE ONLY (Stuart 12-05: "the standard NR needs to just stay a fixed level"): Adaptive off — or no carrier
 *     (SSB, CW, FM: carDb_ NaN) — is bit-identical to before. */
void VoiceNR::guardStep_() {
    guardLive_ = auto_ && fadeGuardOn_ && std::isfinite(carDb_) && frames_ > 4;
    if (!guardLive_) { guard_ = 0.0f; return; }
    const float depth = (carFill_ >= 12 && std::isfinite(cnrMed_)) ? cnrMed_ - carDb_ : 0.0f;
    const float target = std::min(1.0f, std::max(0.0f, depth / 2.0f));
    const float dt = (float)h_ / rate_;
    const float a = target > guard_ ? 1.0f - std::exp(-dt / 0.02f) : 1.0f - std::exp(-dt / 1.2f);
    guard_ += a * (target - guard_);
}

void VoiceNR::runFrame() {
    const int N = n_, H = h_, K = k_;
    compensateGain_();
    autoStep_();
    guardStep_();
    // ── analysis window (SIMD) ──
    for (int i = 0; i < N; i += 4) vst(frame_ + i, vmul(vld(in_ + i), vld(win_ + i)));
    std::memmove(in_, in_ + H, sizeof(float) * (N - H));
    pffft_transform_ordered((PFFFT_Setup*)fft_, frame_, spec_, work_, PFFFT_FORWARD);

    // ── unpack to split re/im: [DC, Nyq, r1, i1, r2, i2, …] → re[0..K), im[0..K) (SIMD deinterleave) ──
    re_[0] = spec_[0]; im_[0] = 0.0f;
    re_[K - 1] = spec_[1]; im_[K - 1] = 0.0f;
    {
        int b = 1;
#if VIBE_NEON
        for (; b + 4 <= K - 1; b += 4) {
            const float32x4x2_t z = vld2q_f32(spec_ + 2 * b);
            vst1q_f32(re_ + b, z.val[0]); vst1q_f32(im_ + b, z.val[1]);
        }
#elif VIBE_SSE
        for (; b + 4 <= K - 1; b += 4) {
            __m128 r, m; sseLoad2(spec_ + 2 * b, r, m);
            _mm_storeu_ps(re_ + b, r); _mm_storeu_ps(im_ + b, m);
        }
#endif
        for (; b < K - 1; ++b) { re_[b] = spec_[2 * b]; im_[b] = spec_[2 * b + 1]; }
    }
    for (int b = K; b < kp_; ++b) { re_[b] = 0.0f; im_[b] = 0.0f; }
    if (st_) {
        /* ★★★ b101 LINKED STEREO: the engine below sees, per bin, the two ears' MEAN power — as re² (im 0), the one thing it
         *  reads them for. Each ear's SNR, never the mid's flattering one (voice_clean.h processLinked). L = R gives the
         *  mono power exactly. The ears' spectra are kept for synthEar_. */
        anaEar_(inL_, specL_);
        anaEar_(inR_, specR_);
        const float* a = specL_; const float* c = specR_;
        re_[0] = std::sqrt(0.5f * (a[0] * a[0] + c[0] * c[0]));
        re_[K - 1] = std::sqrt(0.5f * (a[1] * a[1] + c[1] * c[1]));
        for (int b = 1; b < K - 1; ++b) {
            const float pl = a[2 * b] * a[2 * b] + a[2 * b + 1] * a[2 * b + 1];
            const float pr = c[2 * b] * c[2 * b] + c[2 * b + 1] * c[2 * b + 1];
            re_[b] = std::sqrt(0.5f * (pl + pr));
        }
        for (int b = 0; b < K; ++b) im_[b] = 0.0f;
    }

    // ── power + noise tracking + gain (SIMD, four bins a go; kp_ is a multiple of 4, the pad lanes are zeros) ──
    const V tiny = vset(1e-20f), one = vset(1.0f), zero = vset(0.0f);
    if (frames_ < 4) {
        // Start-up: the noise estimate is the MINIMUM of the first four periodograms. NR is often switched on in the
        // middle of a programme, and a mean of four frames of music or speech is the programme itself — the tracker
        // can take seconds to climb back down from that, eating the audio meanwhile. A minimum starts low, and an
        // estimate that is too low is lifted by the tracker and the minimum-statistics floor within ~1.6 s.
        for (int b = 0; b < kp_; b += 4) {
            const V r = vld(re_ + b), m = vld(im_ + b);
            const V P = vmla(vmul(r, r), m, m);
            vst(pow_ + b, P);
            // frame 0 is half the zero-primed buffer: it only seeds; frames 1–3 take the minimum
            const V l = vmax(frames_ <= 1 ? P : vmin(vld(lam_ + b), P), tiny);
            vst(lam_ + b, l);
            vst(ps_ + b, l);
            vst(pk1_ + b, P);
        }
    } else {
        // Gerkmann & Hendriks 2012: a-posteriori speech-presence probability with a FIXED a-priori SNR (15 dB) and
        // prior 0.5, a stagnation guard on its smoothed value, then the MMSE noise periodogram, recursively averaged.
        const float xiH1 = 31.6227766f;
        const V c0 = vset(1.0f + xiH1), c1 = vset(-xiH1 / (1.0f + xiH1));
        const V aN = vset(aNoise_), aN1 = vset(1.0f - aNoise_), aP = vset(aPbar_), aP1 = vset(1.0f - aPbar_);
        // ★ Stagnation cap 0.999, not the paper's 0.99: at 0.99 a bin that holds a steady voice harmonic for a second
        //   lets ~10 % of it leak into the noise estimate, and a clean voice came out at 25 dB SNR; at 0.999 it is 40 dB.
        //   What the looser cap gives up — following a noise floor that jumps UP — the minimum-statistics floor below
        //   takes over (≤ 1.6 s).
        const V cap = vset(0.999f);
        const V aS = vset(aPs_), aS1 = vset(1.0f - aPs_), bias = vset(1.0f);
        const bool haveMin = subFilled_ > 0;
        for (int b = 0; b < kp_; b += 4) {
            const V r = vld(re_ + b), m = vld(im_ + b);
            vst(pow_ + b, vmla(vmul(r, r), m, m));
        }
        /* ★★ AUTOMATIC TONAL PROTECTION — music without a switch (Stuart 12-02: one NR slider, voice and music).
         *    A noise tracker cannot tell a held note from hum: a partial that sits in one bin for a second is, to it,
         *    stationary noise, and the minimum-statistics floor (1.6 s) learns it outright — the note fades away
         *    under the NR. Noise in a bin is the opposite of steady: its periodogram jumps by ~5 dB frame to frame,
         *    while a held partial moves by a fraction of a dB. So a bin whose level is STEADY (the frame-to-frame
         *    change of ln P, smoothed over ~25 ms, under 0.35 neper ≈ 1.5 dB) and 6 dB over the noise estimate is
         *    "tonal", with its two neighbours (a partial spreads over three bins): its noise estimate is frozen and
         *    kept out of the minimum, and its gain may only fall ~1.6 dB a frame (no warble on a decaying note).
         *    Speech seldom holds a level that steadily, and where it does the bin is high-SNR with a gain of ~1
         *    anyway — the voice curves are unchanged (CLEAN-NR.md). */
        /* ★★ THE MINIMUM LEARNS FROM NOISE, NOT FROM THE PROGRAMME. Martin's minimum over 1.6 s is what lets the
         *    estimate follow a noise floor that JUMPS — but in continuous music (and AM broadcast is continuous) a bin
         *    can hold programme energy for longer than 1.6 s, its minimum is then the music, and the floor drags the
         *    estimate up to it: measured, the matched NR took 4–6 dB off music partials 20 dB above the hiss. A noise
         *    jump is BROADBAND — every noisy bin rises together — and a programme is not: between its partials and
         *    formants the bins stay at the noise. So a bin more than 6 dB over the estimate updates its minimum only
         *    while ≥ 60 % of the noise-carrying bins have risen 6 dB with it for ~0.2 s (a 6 dB+ broadband jump puts
         *    ~75–100 % there; a programme, with its gaps between partials, far fewer); otherwise it is left out of the
         *    minimum. */
        bool broadUp;
        {
            const V four = vset(4.0f);
            V accL0 = zero;
            for (int b = 0; b < kp_; b += 4) accL0 = vadd(accL0, vld(lam_ + b));
            float t4[4];
            vst(t4, accL0);
            // the bins that carry noise at all (out of the passband the estimate is ~0 and does not vote)
            const V live = vset(1e-3f * ((t4[0] + t4[2]) + (t4[1] + t4[3])) / kp_);
            V accU = zero, accN = zero;
            for (int b = 0; b < kp_; b += 4) {
                const V l = vld(lam_ + b);
                const V isLive = vsel(vgt(l, live), one, zero);
                accN = vadd(accN, isLive);
                accU = vadd(accU, vsel(vgt(vld(pow_ + b), vmul(four, l)), isLive, zero));
            }
            vst(t4, accU); const float su = (t4[0] + t4[2]) + (t4[1] + t4[3]);
            vst(t4, accN); const float sn = (t4[0] + t4[2]) + (t4[1] + t4[3]);
            // ★ …and SUSTAINED (~0.2 s): a drum hit or a plosive is broadband too, but brief; a new noise floor stays.
            broadRun_ = (sn > 0.0f && su >= 0.6f * sn) ? broadRun_ + 1 : 0;
            broadUp = broadRun_ * h_ >= (int)(0.2 * rate_);
        }
        float tonalShare = 0.0f, flux = 0.0f;
        if (tonalOn_) {
            const V four = vset(4.0f), aD = vset(0.55f), aD1 = vset(0.45f), lim = vset(0.35f), tinyP = vset(1e-20f);
            V accT = zero, accA = zero, accF = zero, accO = zero;
            for (int b = 0; b < kp_; b += 4) {
                const V P = vmax(vld(pow_ + b), tinyP), Pp = vmax(vld(pk1_ + b), tinyP);
                const V d = vabs(vsub(vlog(P), vlog(Pp)));
                const V st = vmla(vmul(aD, vld(stab_ + b)), aD1, d);
                vst(stab_ + b, st);
                // prominent: 6 dB over the spectrum three bins either side (outside the partial's own main lobe) — NOT
                // over the noise estimate, which on a programme switched on mid-note may already hold the note
                const V side = vmax(vld(pow_ + b - 3), vld(pow_ + b + 3));
                vst(pkNow_ + b, vsel(vlt(st, lim), vsel(vgt(P, vmul(four, side)), one, zero), zero));
                accF = vadd(accF, vmax(vsub(P, Pp), zero));
                accO = vadd(accO, Pp);
                vst(pk1_ + b, P);
            }
            const V half0 = vset(0.5f), maxAge = vset((float)std::lround(4.0 * rate_ / h_));
            for (int b = 0; b < kp_; b += 4) {
                V t = vmax(vmax(vld(pkNow_ + b - 1), vld(pkNow_ + b)), vld(pkNow_ + b + 1));
                // ★ A HETERODYNE IS NOT A NOTE. Both are steady lines; a note moves on within seconds (the melody), a
                //   carrier or a whistle sits for ever. Protection lapses after ~4 s of one bin being continuously
                //   tonal, so a whistle is learned as noise again, as the old NR always did (measured on Stuart's
                //   60 m QSO, 5399 kHz: a 1.2 kHz carrier under the speech).
                const V age = vsel(vgt(t, half0), vadd(vld(tage_ + b), one), zero);
                vst(tage_ + b, age);
                t = vsel(vlt(age, maxAge), t, zero);
                vst(tonal_ + b, t);
                const V P = vld(pow_ + b);
                accT = vadd(accT, vmul(t, P)); accA = vadd(accA, P);
            }
            float t4[4];
            vst(t4, accT); const float sT = (t4[0] + t4[2]) + (t4[1] + t4[3]);
            vst(t4, accA); const float sA = (t4[0] + t4[2]) + (t4[1] + t4[3]);
            vst(t4, accF); const float sF = (t4[0] + t4[2]) + (t4[1] + t4[3]);
            vst(t4, accO); const float sO = (t4[0] + t4[2]) + (t4[1] + t4[3]);
            tonalShare = sA > 0.0f ? sT / sA : 0.0f;
            flux = sO > 0.0f ? sF / sO : 0.0f;
            music_ = aMusic_ * music_ + (1.0f - aMusic_) * tonalShare;
            flux_ = flux;
        }
        V accP = vset(0.0f), accL = vset(0.0f);
        const V half = vset(0.5f);
        for (int b = 0; b < kp_; b += 4) {
            const V P = vld(pow_ + b);
            const V lam = vld(lam_ + b);
            accP = vadd(accP, P); accL = vadd(accL, lam);
            const V gam = vdiv(P, vmax(lam, tiny));
            V p = vdiv(one, vmla(one, c0, vexp(vmul(gam, c1))));
            const V pb = vmla(vmul(aP, vld(pbar_ + b)), aP1, p);
            vst(pbar_ + b, pb);
            p = vsel(vgt(pb, cap), vmin(p, cap), p);
            const V nExp = vmla(vmul(vsub(one, p), P), p, lam);
            V l = vmax(vmla(vmul(aN, lam), aN1, nExp), tiny);
            // minimum statistics (Martin 2001): a lightly smoothed periodogram, its running minimum per 0.4 s
            // sub-window, the minimum of those (1.6 s) as a floor, unscaled. Lightly smoothed, that minimum sits far
            // under a stationary noise's own level (a minimum of many near-independent values), so it never acts in
            // steady noise or speech — a heavier smoothing let a voice's short gaps hold it up and cost 10 dB of
            // clean-voice fidelity. After a +20 dB jump it lifts the estimate to where the tracker's γ is small again
            // and the tracker finishes the job. Measured (CLEAN-NR.md): at strength 1.0, back to −9.5 dB ~2.5 s after
            // the jump; without it, still −1 dB after 6 s. A clean voice comes through at 37 dB SNR (old server NR: 27).
            const V ps = vmla(vmul(aS, vld(ps_ + b)), aS1, P);
            vst(ps_ + b, ps);
            const M ton = vgt(vld(tonal_ + b), half);
            const V sm0 = vld(smin_ + b);
            // not offered (tonal, or loud without a broadband rise): the sub-window minimum is left as it is — it may stay
            // empty (+inf), and an all-empty history sets no floor at all
            const M skip = (minGuard_ && !broadUp) ? vgt(ps, vmul(vset(4.0f), lam)) : vlt(one, zero);
            const V sm = vsel(ton, sm0, vsel(skip, sm0, vmin(sm0, ps)));
            vst(smin_ + b, sm);
            if (haveMin) {
                const V m = vmin(vmin(vmin(vld(mins_[0] + b), vld(mins_[1] + b)), vmin(vld(mins_[2] + b), vld(mins_[3] + b))), sm);
                l = vsel(vgt(m, vset(1e37f)), l, vmax(l, vmul(bias, m)));
            }
            // tonal: the estimate may not rise, and is pulled down to its neighbours' (the noise either side of the
            // partial) — which also undoes a start-up estimate that learned the note
            l = vsel(ton, vmin(lam, vmul(half, vadd(vld(lam_ + b - 3), vld(lam_ + b + 3)))), l);
            // ★ and no estimate rises faster than ~0.5 dB a frame (≈ 45 dB/s): a line whose protection lapses (a whistle
            //   after 4 s, or a drone) fades into the noise estimate over ~0.5 s instead of dropping 20 dB at once
            l = vmin(l, vmul(lam, vset(1.122f)));
            vst(lam_ + b, l);
        }
        // Frame speech presence: the whole spectrum's a-posteriori SNR, 1 dB → 0, 6 dB → 1; instant attack, ~150 ms
        // release (a word's tail keeps the deeper floor a moment, so the floor does not pump between syllables).
        {
            float tp[4], tl[4]; vst(tp, accP); vst(tl, accL);
            const float sp = (tp[0] + tp[2]) + (tp[1] + tp[3]), sl = (tl[0] + tl[2]) + (tl[1] + tl[3]);
            const float rDb = 10.0f * std::log10(std::max(sp, 1e-30f) / std::max(sl, 1e-30f));
            const float qt = std::min(1.0f, std::max(0.0f, (rDb - 1.0f) / 5.0f));
            q_ = qt > q_ ? qt : aRel_ * q_ + (1.0f - aRel_) * qt;
        }
        if (++subCount_ >= subLen_) {                 // rotate the sub-window minima
            float* oldest = mins_[3];
            mins_[3] = mins_[2]; mins_[2] = mins_[1]; mins_[1] = mins_[0]; mins_[0] = oldest;
            std::memcpy(mins_[0], smin_, sizeof(float) * kp_);
            for (int b = 0; b < kp_; ++b) smin_[b] = 3.4e38f;
            subCount_ = 0; ++subFilled_;
        }
    }
    {
        // Ephraim & Malah: decision-directed ξ, LSA gain G = ξ/(1+ξ)·exp(½E1(v)), v = ξγ/(1+ξ); ξ ≥ ξmin; G in [Gmin, 1].
        const V xiMin = vset(xiMin_);
        // ★★ BROADCAST MUSIC (the mode + band hint, setBroadcastHint): blended in over ~0.5 s so a band edge or a mode
        //    change never jumps. bm = 0 is the speech behaviour exactly.
        {
            const float target = bcastTarget_ ? 1.0f : 0.0f, step = (float)h_ / (0.5f * rate_);
            bm_ += std::max(-step, std::min(step, target - bm_));
        }
        // ★★ PROGRESSIVE (Stuart 12-02: "could sacrifice the instruments slightly for more NR at higher levels"): full
        //    protection up to strength ~0.5 (30 % of the app's slider), then less as the slider rises — more hiss out of the
        //    music, a little instrument loss at the top.
        const float prot = std::max(0.3f, std::min(1.0f, 1.0f - (strength_ - 0.5f) * 0.5f));
        const float bm = bm_ * prot;
        // …and at the top of the slider, on broadcast music, the noise estimate is over-weighted (over-subtraction):
        // the hiss under the music goes, at a little instrument cost
        const float topDb = bm_ * 3.5f * std::max(0.0f, strength_ - 1.0f);
        const V over = vset(std::pow(10.0f, topDb / 10.0f));
        const V gmin = vset(gmin_ * std::pow(10.0f, (1.0f - bm) * extraDb_ * q_ / 20.0f));
        // ★ A drum hit in MUSIC (most of the energy tonal over the last ~0.5 s, and the frame's energy more than
        //   doubling): the decision-directed ξ would lag the hit by a frame and blunt it, so this frame takes the
        //   instantaneous estimate instead. Speech never meets the music condition, so its onsets are unchanged.
        const bool onset = tonalOn_ && music_ > 0.4f && flux_ > 1.0f;
        const V aD = vset(onset ? 0.0f : aDD_), aD1 = vset(onset ? 1.0f : 1.0f - aDD_);
        const bool first = frames_ == 0;
        const V rel = vset(0.83f), half = vset(0.5f);   // −1.6 dB per ~10.7 ms hop
        // pass 1: the decision-directed a-priori SNR of every bin (kept: pass 2 reads its neighbours)
        for (int b = 0; b < kp_; b += 4) {
            const V P = vld(pow_ + b);
            const V lamE = vmax(vmul(vld(lam_ + b), over), tiny);
            const V gam = vdiv(P, lamE);
            const V ml = vmax(vsub(gam, one), zero);
            V xi = first ? ml : vmla(vmul(aD, vdiv(vld(s2_ + b), lamE)), aD1, ml);
            vst(xi_ + b, vmax(xi, xiMin));
        }
        /* pass 2: the gain. ★★ In broadcast music the gain may not fall below a SPECTRALLY SMOOTHED Wiener amplitude
         *    gain √(ξs/(1+ξs)), ξs the a-priori SNR averaged over ±2 bins (±94 Hz): content that sits among other content
         *    — an instrument's partials, the body of a guitar chord, which move frame to frame and are not "tonal" —
         *    keeps its level, while an isolated noise bin in a quiet passage is still taken down as before. And every
         *    bin's gain releases at most 1.6 dB a frame, so what is reduced is reduced steadily: no swirl, no
         *    "underwater". (Music masks the noise around it; it does not mask a gain that flutters.) */
        const V bmV = vset(bm), fifth = vset(0.2f), halfE = vset(0.5f), tinyX = vset(1e-12f);
        const V bcBeta = vset(1.0f + 8.0f * strength_);   // the slider still bites: more strength, more taken from thin content
        const V fadeLin = vset(fadeG_), gw8 = vset(guard_), third = vset(1.0f / 3.0f), two = vset(2.0f);
        for (int b = 0; b < kp_; b += 4) {
            const V P = vld(pow_ + b);
            const V lamE = vmax(vmul(vld(lam_ + b), over), tiny);
            const V gam = vdiv(P, lamE);
            const V xi = vld(xi_ + b);
            const V q = vdiv(xi, vadd(one, xi));
            V g = vmul(q, vlsaFactor(vmul(q, gam)));
            g = vmax(vmin(g, one), gmin);
            g = vsel(vgt(vld(tonal_ + b), half), vmax(g, vmul(vld(gprev_ + b), rel)), g);   // tonal: slow release
            if (bm > 0.0f) {
                const V xs = vmul(fifth, vadd(vadd(vadd(vld(xi_ + b - 2), vld(xi_ + b - 1)), vadd(xi, vld(xi_ + b + 1))), vld(xi_ + b + 2)));
                const V gw = vexp(vmul(halfE, vlog(vmax(vdiv(xs, vadd(bcBeta, xs)), tinyX))));
                V gb = vmax(g, vmin(gw, one));
                gb = vmax(gb, vmul(vld(gprev_ + b), rel));
                g = vmla(g, bmV, vsub(gb, g));
            }
            if (guardLive_) {   // ★★★ b102 Adaptive's fade guard (guardStep_): the fade on the hiss, the programme kept
                g = vmul(g, fadeLin);
                const V Ps = vmul(third, vadd(vadd(vld(pow_ + b - 1), P), vld(pow_ + b + 1)));
                const V gs = vdiv(Ps, lamE);
                const V ramp = vmin(one, vmax(zero, vmul(vsub(gs, two), third)));
                const V gp = vexp(vmul(halfE, vlog(vmax(vsub(one, vdiv(lamE, vmax(P, tiny))), tinyX))));
                g = vmla(g, vmul(gw8, ramp), vmax(vsub(vmin(gp, one), g), zero));
            }
            vst(gprev_ + b, g);
            vst(gain_ + b, g);
            vst(s2_ + b, vmul(vmul(g, g), P));
        }
    }
    ++frames_;

    if (st_) {   // ★★★ b101 linked stereo: this frame's gain on each ear; the mid itself is never synthesised
        if (auto_ && capOn_ && priorCap_ && priorG_ && priorK_ == k_) capStack_();   // ★★★ ADAPTIVE ONLY: standard NR = a fixed level, as ever   // ★★ b102 Binaural AM: never stack with the coherence filter
        synthEar_(specL_, olaL_, outqL_);
        synthEar_(specR_, olaR_, outqR_);
        fadeFrame_();
        return;
    }

    // ── apply the gain and re-interleave (SIMD) ──
    spec_[0] = re_[0] * gain_[0];
    spec_[1] = re_[K - 1] * gain_[K - 1];
    {
        int b = 1;
#if VIBE_NEON
        for (; b + 4 <= K - 1; b += 4) {
            const float32x4_t g = vld1q_f32(gain_ + b);
            float32x4x2_t z; z.val[0] = vmulq_f32(vld1q_f32(re_ + b), g); z.val[1] = vmulq_f32(vld1q_f32(im_ + b), g);
            vst2q_f32(spec_ + 2 * b, z);
        }
#elif VIBE_SSE
        for (; b + 4 <= K - 1; b += 4) {
            const __m128 g = _mm_loadu_ps(gain_ + b);
            sseStore2(spec_ + 2 * b, _mm_mul_ps(_mm_loadu_ps(re_ + b), g), _mm_mul_ps(_mm_loadu_ps(im_ + b), g));
        }
#endif
        for (; b < K - 1; ++b) { spec_[2 * b] = re_[b] * gain_[b]; spec_[2 * b + 1] = im_[b] * gain_[b]; }
    }
    pffft_transform_ordered((PFFFT_Setup*)fft_, spec_, frame_, work_, PFFFT_BACKWARD);

    // ── synthesis window + overlap-add, 1/N for PFFFT's unscaled inverse (SIMD) ──
    const V sc = vset(1.0f / N);
    for (int i = 0; i < N; i += 4)
        vst(ola_ + i, vmla(vld(ola_ + i), vmul(vld(frame_ + i), sc), vld(win_ + i)));
    std::memcpy(outq_, ola_, sizeof(float) * H);
    fadeFrame_();
    std::memmove(ola_, ola_ + H, sizeof(float) * (N - H));
    std::memset(ola_ + (N - H), 0, sizeof(float) * H);
}

// ════════════════════════════════════════════════════════════════════════════════════════════════════════════════
// AudioImpulseBlanker
// ════════════════════════════════════════════════════════════════════════════════════════════════════════════════

AudioImpulseBlanker::AudioImpulseBlanker(int sampleRate) { configure(sampleRate); }

void AudioImpulseBlanker::freeAll() {
    if (mem_) { pffft_aligned_free(mem_); mem_ = nullptr; }
    buf_ = nullptr;
}

void AudioImpulseBlanker::configure(int sampleRate) {
    freeAll();
    rate_ = std::max(8000, std::min(192000, sampleRate));
    const double sr = rate_;
    p_     = std::max(8, std::min(32, (int)std::lround(sr / 1000.0)));   // AR order: 12 @ 12 k, 24 @ 24 k, 32 @ 48 k
    b_     = 4 * std::max(1, (int)std::lround(sr / 4000.0));             // detection block ≈ 1 ms, a multiple of 4
    lmax_  = (int)std::lround(sr * 0.006);                               // longest run that is still an impulse (a crash's strokes)
    guard_ = std::max(2, (int)std::lround(sr * 0.0004));                 // repaired either side of the run
    gap_   = std::max(2, (int)std::lround(sr * 0.0025));                 // flags this close belong to one event
    bfit_  = 2 * p_;                                                     // clean samples needed after a gap
    w_     = std::max(4 * p_, (int)std::lround(sr * 0.012));             // history the AR model is fitted on
    iso_   = (int)std::lround(sr * 0.005);                               // the neighbourhood an impulse must stand out of:
    clear_ = (int)std::lround(sr * 0.003);                               // 5 ms either side, starting 3 ms clear of it
    const int need = lmax_ + 2 * guard_ + gap_ + std::max(bfit_, iso_ + clear_) + 2 * b_;
    d_     = ((need + b_ - 1) / b_) * b_;                                // look-ahead = output latency
    refreshEvery_ = ((int)std::lround(sr * 0.010) / b_ + 1) * b_;        // detection model refit ≈ every 10 ms
    keep_  = d_ + w_ + 4 * p_ + 2 * lmax_ + 64;
    cap_   = keep_ + std::max(4096, 8 * b_);
    thresh_ = 5.0f;                                                      // |residual| > 5 × its running mean |·|
    prom_   = 4.0f;                                                      // … AND |x| > 4 × the signal's running RMS
    isoRatio_ = 3.0f;                                                    // … AND its peak > 3 × any peak around it
    tailRel_ = 0.1f;                                                     // ring below −20 dB of the peak = tail
    aSigma_ = (float)std::exp(-(double)b_ / (sr * 0.020));
    aRate_  = (float)(1.0 - std::exp(-(double)b_ / (sr * 1.0)));        // the readout's smoothing, ~1 s               // running scale, τ = 20 ms (per block)

    const size_t total = (size_t)cap_ + 4 * (size_t)(p_ + 4) + 2 * (size_t)(lmax_ + 4 * guard_ + p_ + 8)
                       + (size_t)w_ + 4 + (size_t)b_ + 4 + (size_t)(p_ + 4) + 64;
    mem_ = alignedBlock(total);
    float* q = mem_;
    auto take = [&](size_t c) { float* r = q; q += (c + 3) & ~size_t(3); return r; };
    buf_  = take(cap_);
    aRev_ = take(p_ + 4); aFwd_ = take(p_ + 4);
    tmpA_ = take(lmax_ + 4 * guard_ + p_ + 8); tmpB_ = take(lmax_ + 4 * guard_ + p_ + 8);
    hist_ = take(w_ + 4); res_ = take(b_ + 4); r_ = take(p_ + 4);
    reset();
}

void AudioImpulseBlanker::reset() {
    if (!mem_) return;
    std::memset(buf_, 0, sizeof(float) * cap_);
    std::memset(aRev_, 0, sizeof(float) * p_);
    base_ = 0;
    // The buffer starts as d_ samples of silence already "written", so the first input sample is output d_ later.
    wAbs_ = 0; nextBlock_ = 0; lastRefresh_ = 0;
    sigma_ = 0.0f; env2_ = 0.0f; sigmaInit_ = false; haveModel_ = false; blankRate_ = 0.0f; pendingRep_ = 0;
    nReg_ = 0; repaired_ = 0; events_ = 0;
}

void AudioImpulseBlanker::process(float* io, int n) {
    if (!buf_) return;
    int i = 0;
    while (i < n) {
        // compact: keep the last keep_ samples (history + look-ahead) when the linear buffer fills
        if (wAbs_ - base_ >= cap_) {
            const int64_t newBase = wAbs_ - keep_;
            std::memmove(buf_, buf_ + (newBase - base_), sizeof(float) * keep_);
            base_ = newBase;
        }
        const int64_t room = cap_ - (wAbs_ - base_);
        const int64_t toBlock = (nextBlock_ + b_) - wAbs_;
        const int take = (int)std::min<int64_t>({(int64_t)(n - i), room, toBlock});
        float* dst = at(wAbs_);
        std::memcpy(dst, io + i, sizeof(float) * take);
        // output = the sample d_ behind; before the first d_ samples have passed, silence
        for (int k = 0; k < take; ++k) {
            const int64_t o = wAbs_ + k - d_;
            io[i + k] = (o >= base_) ? buf_[o - base_] : 0.0f;
        }
        wAbs_ += take; i += take;
        if (wAbs_ == nextBlock_ + b_) {
            detectBlock(nextBlock_);
            nextBlock_ += b_;
            maybeRepairPending();
        }
    }
}

/** Autocorrelation method + Levinson–Durbin (Makhoul, "Linear prediction: a tutorial review", Proc. IEEE 63(4),
 *  1975). x is Hann-windowed into hist_ first. aFwd[k-1] = a_k, predictor x̂[n] = Σ a_k x[n−k]. False = unusable. */
bool AudioImpulseBlanker::fitAR(const float* x, int len, float* aFwd) {
    const int p = p_;
    if (len < 2 * p) return false;
    for (int i = 0; i < len; ++i) hist_[i] = x[i] * (float)(0.5 - 0.5 * std::cos(2.0 * M_PI * (i + 0.5) / len));
    for (int k = 0; k <= p; ++k) r_[k] = vdot(hist_, hist_ + k, len - k);   // SIMD
    if (!(r_[0] > 1e-12f)) return false;
    r_[0] *= 1.0001f;                                                         // −40 dB white-noise floor: conditioning
    double a[33] = {0}, tmp[33];
    double err = r_[0];
    for (int i = 1; i <= p; ++i) {
        double acc = r_[i];
        for (int j = 1; j < i; ++j) acc -= a[j] * r_[i - j];
        const double k = acc / err;
        if (!(std::fabs(k) < 1.0)) return false;
        for (int j = 1; j < i; ++j) tmp[j] = a[j] - k * a[i - j];
        for (int j = 1; j < i; ++j) a[j] = tmp[j];
        a[i] = k;
        err *= (1.0 - k * k);
    }
    for (int k = 1; k <= p; ++k) aFwd[k - 1] = (float)a[k];
    return true;
}

void AudioImpulseBlanker::refreshModel() {
    // Fit on the most recent OUTPUT-SIDE samples (already repaired), so an impulse never trains the detector.
    const int64_t end = wAbs_ - d_;
    const int64_t start = end - w_;
    if (start < base_ || start < 0) return;
    if (fitAR(at(start), w_, aFwd_)) {
        for (int k = 0; k < p_; ++k) aRev_[p_ - 1 - k] = aFwd_[k];   // reversed: dot with x[n−p .. n−1]
        haveModel_ = true;
    }
}

void AudioImpulseBlanker::detectBlock(int64_t b0) {
    const int B = b_, p = p_;
    if (b0 - lastRefresh_ >= refreshEvery_) { refreshModel(); lastRefresh_ = b0; }
    if (b0 - p < base_ || b0 < w_ + d_) return;                    // warm-up: not enough history yet

    // prediction residual, one SIMD dot product of length p per sample
    const float* x = at(b0);
    if (haveModel_) for (int i = 0; i < B; ++i) res_[i] = x[i] - vdot(aRev_, x + i - p, p);
    else            for (int i = 0; i < B; ++i) res_[i] = x[i];

    // |e| and its reference level — the mean over the KEPT samples only (the IQ blanker's rule: what is blanked never
    // trains the reference), falling back to a 3σ-clipped mean in a block with almost nothing kept, so a loud
    // sustained signal still lifts it and the run limit stands the blanker down — the signal's robust block mean
    // square (clipped at (3·rms)²), and "any over threshold". SIMD.
    // ★ TWO TESTS, BOTH NEEDED. The residual alone also fires on voiced speech's glottal pulses (every pitch period,
    //   ~1 ms — the very shape of an impulse) and the waveform alone fires on every loud syllable. An impulse is the
    //   thing that is BOTH unpredictable from what came before AND far above the signal's own level.
    const V clip = vset(sigmaInit_ ? 3.0f * sigma_ : 3.4e38f), thr = vset(thresh_ * sigma_);
    const V clip2 = vset(sigmaInit_ ? 9.0f * env2_ : 3.4e38f);
    const V zero4 = vset(0.0f), one4 = vset(1.0f);
    V acc = zero4, acc2 = zero4, accK = zero4, cntK = zero4;
    bool any = false;
    for (int i = 0; i < B; i += 4) {
        const V a = vabs(vld(res_ + i));
        const V xv = vld(x + i);
        vst(res_ + i, a);
        const M over = vgt(a, thr);
        acc = vadd(acc, vmin(a, clip));
        accK = vadd(accK, vsel(over, zero4, a));
        cntK = vadd(cntK, vsel(over, zero4, one4));
        acc2 = vadd(acc2, vmin(vmul(xv, xv), clip2));
        if (sigmaInit_ && vany(over)) any = true;
    }
    float t[4]; vst(t, acc);
    const float clippedMean = ((t[0] + t[2]) + (t[1] + t[3])) / B;
    vst(t, accK);
    const float keptSum = (t[0] + t[2]) + (t[1] + t[3]);
    vst(t, cntK);
    const float kept = (t[0] + t[2]) + (t[1] + t[3]);
    const float mean = (sigmaInit_ && kept >= 0.25f * B) ? keptSum / kept : clippedMean;
    vst(t, acc2);
    const float ms = ((t[0] + t[2]) + (t[1] + t[3])) / B;
    if (!sigmaInit_) { sigma_ = std::max(mean, 1e-9f); env2_ = std::max(ms, 1e-18f); sigmaInit_ = true; return; }

    if (any) {
        const float th = thresh_ * sigma_;
        for (int i = 0; i < B; ++i) {
            if (res_[i] <= th) continue;
            const int64_t a = b0 + i;
            Region* open = (nReg_ > 0 && reg_[nReg_ - 1].open) ? &reg_[nReg_ - 1] : nullptr;
            if (open && a - open->e <= gap_) {
                // ★ A receiver's passband filter makes every impulse RING; the ring decays, a voice does not. Flags
                //   more than 20 dB under the event's own peak are its tail — they neither extend nor reject it.
                if (res_[i] < tailRel_ * open->peak) continue;
                open->e = a;
                open->peak = std::max(open->peak, res_[i]);
                if (open->e - open->s + 1 > lmax_) open->rejected = true;
            } else {
                if (open) closeRegion(*open);
                if (nReg_ == kMaxRegions) {                       // full: drop the oldest pending (left untouched)
                    std::memmove(reg_, reg_ + 1, sizeof(Region) * (kMaxRegions - 1));
                    --nReg_;
                }
                reg_[nReg_++] = Region{a, a, res_[i], true, false, false};
            }
        }
    }
    // close a region once its gap has passed
    if (nReg_ > 0 && reg_[nReg_ - 1].open && (b0 + B - 1) - reg_[nReg_ - 1].e > gap_) closeRegion(reg_[nReg_ - 1]);
    sigma_ = aSigma_ * sigma_ + (1.0f - aSigma_) * std::max(mean, 1e-9f);
    env2_  = aSigma_ * env2_  + (1.0f - aSigma_) * std::max(ms, 1e-18f);
    blankRate_ += aRate_ * (std::min(1.0f, (float)pendingRep_ / B) - blankRate_);
    pendingRep_ = 0;
}

void AudioImpulseBlanker::closeRegion(Region& r) {
    r.open = false;
    if (r.rejected) return;                                          // longer than an impulse: the signal itself
    r.s = std::max<int64_t>(base_, r.s - guard_);
    r.e += guard_;
    // ★ "far above the signal" is judged on the event's whole span: the residual flags an impulse's ONSET, a sample
    //   or two before the passband filter lets its waveform peak through.
    r.strong = maxAbs(at(r.s), (int)(r.e - r.s + 1)) > prom_ * std::sqrt(env2_);
    if (!r.strong) r.rejected = true;                                // not above the signal: leave it
}

void AudioImpulseBlanker::maybeRepairPending() {
    int keepN = 0;
    for (int i = 0; i < nReg_; ++i) {
        Region& r = reg_[i];
        if (r.open) { reg_[keepN++] = r; continue; }
        if (r.rejected) continue;
        if (wAbs_ < r.e + 1 + std::max(bfit_, iso_ + clear_)) { reg_[keepN++] = r; continue; }   // wait for what follows it
        // ★ ISOLATION — the third test, and the one that separates a click from a voice: a glottal pulse or a
        //   plosive is as brief and as unpredictable as an impulse, and as loud, but the voice puts another like it
        //   a pitch period away. An impulse stands out of its own neighbourhood on BOTH sides.
        const int L = (int)(r.e - r.s + 1);
        const int64_t a1 = std::max<int64_t>(base_, r.s - clear_), a0 = std::max<int64_t>(base_, a1 - iso_);
        const float pk = maxAbs(at(r.s), L);
        const float nb = std::max(maxAbs(at(a0), (int)(a1 - a0)), maxAbs(at(r.e + 1 + clear_), iso_));
        if (pk > isoRatio_ * nb) repair(r.s, r.e);
    }
    nReg_ = keepN;
}

void AudioImpulseBlanker::repair(int64_t s, int64_t e) {
    const int p = p_;
    const int64_t outPos = wAbs_ - d_;
    if (s < outPos) s = outPos;                                      // never rewrite what has been played
    if (e < s) return;
    const int L = (int)(e - s + 1);
    if (L > lmax_ + 4 * guard_) return;
    ++events_; repaired_ += (uint64_t)L; pendingRep_ += L;

    const int64_t h0 = std::max<int64_t>(base_, s - w_);
    const int hl = (int)(s - h0);
    float* x = at(s);
    const float before = (s - 1 >= base_) ? x[-1] : 0.0f, after = x[L];
    if (hl < 2 * p || !fitAR(at(h0), hl, aFwd_)) {
        for (int j = 0; j < L; ++j) x[j] = before + (after - before) * (float)(j + 1) / (float)(L + 1);
        return;
    }
    float aRev[32];
    for (int k = 0; k < p; ++k) aRev[p - 1 - k] = aFwd_[k];
    // forward extrapolation: tmpA = [x[s−p..s), f[0..L)]
    std::memcpy(tmpA_, x - p, sizeof(float) * p);
    for (int j = 0; j < L; ++j) tmpA_[p + j] = vdot(aRev, tmpA_ + j, p);
    // backward extrapolation (a stationary AR process has the same predictor run backwards): tmpB = [b[0..L), x(e..e+p]]
    std::memcpy(tmpB_ + L, x + L, sizeof(float) * p);
    for (int j = L - 1; j >= 0; --j) tmpB_[j] = vdot(aFwd_, tmpB_ + j + 1, p);
    // guard against a blown-up model: compare with the local peak level
    float peak = 1e-9f;
    for (int j = 1; j <= std::min(hl, 4 * p); ++j) peak = std::max(peak, std::fabs(x[-j]));
    for (int j = 0; j < p; ++j) peak = std::max(peak, std::fabs(x[L + j]));
    bool sane = true;
    for (int j = 0; j < L; ++j) {
        const float w = 0.5f + 0.5f * (float)std::cos(M_PI * (j + 1) / (L + 1));   // 1 → 0 raised cosine
        const float y = w * tmpA_[p + j] + (1.0f - w) * tmpB_[j];
        if (!(std::fabs(y) <= 2.0f * peak)) { sane = false; break; }
        tmpA_[p + j] = y;
    }
    if (!sane) {
        for (int j = 0; j < L; ++j) x[j] = before + (after - before) * (float)(j + 1) / (float)(L + 1);
        return;
    }
    std::memcpy(x, tmpA_ + p, sizeof(float) * L);
}

} // namespace vibedsp

// ── C API ───────────────────────────────────────────────────────────────────────────────────────────────────────
using vibedsp::VoiceNR;
using vibedsp::AudioImpulseBlanker;
extern "C" {
void* vibe_voicenr_create(int sr) { return new VoiceNR(sr); }
void  vibe_voicenr_destroy(void* h) { delete static_cast<VoiceNR*>(h); }
void  vibe_voicenr_configure(void* h, int sr) { if (h) static_cast<VoiceNR*>(h)->configure(sr); }
void  vibe_voicenr_set_strength(void* h, float s) { if (h) static_cast<VoiceNR*>(h)->setStrength(s); }
void  vibe_voicenr_reset(void* h) { if (h) static_cast<VoiceNR*>(h)->reset(); }
void  vibe_voicenr_set_broadcast_hint(void* h, int on) { if (h) static_cast<VoiceNR*>(h)->setBroadcastHint(on != 0); }
void  vibe_voicenr_set_auto(void* h, int on) { if (h) static_cast<VoiceNR*>(h)->setAuto(on != 0); }
void  vibe_voicenr_set_channel_snr(void* h, float db) { if (h) static_cast<VoiceNR*>(h)->setChannelSnrDb(db); }
void  vibe_voicenr_set_levels(void* h, float gainDb, float carrierDb) { if (h) { static_cast<VoiceNR*>(h)->setInputGainDb(gainDb); static_cast<VoiceNR*>(h)->setCarrierDb(carrierDb); } }
void  vibe_voicenr_process(void* h, float* io, int n) { if (h && io && n > 0) static_cast<VoiceNR*>(h)->process(io, n); }
int   vibe_voicenr_latency(void* h) { return h ? static_cast<VoiceNR*>(h)->latency() : 0; }
float vibe_voicenr_strength_in_use(void* h) { return h ? static_cast<VoiceNR*>(h)->strengthInUse() : -1.0f; }

void* vibe_audionb_create(int sr) { return new AudioImpulseBlanker(sr); }
void  vibe_audionb_destroy(void* h) { delete static_cast<AudioImpulseBlanker*>(h); }
void  vibe_audionb_configure(void* h, int sr) { if (h) static_cast<AudioImpulseBlanker*>(h)->configure(sr); }
void  vibe_audionb_reset(void* h) { if (h) static_cast<AudioImpulseBlanker*>(h)->reset(); }
void  vibe_audionb_process(void* h, float* io, int n) { if (h && io && n > 0) static_cast<AudioImpulseBlanker*>(h)->process(io, n); }
int   vibe_audionb_latency(void* h) { return h ? static_cast<AudioImpulseBlanker*>(h)->latency() : 0; }
float vibe_audionb_blanked_fraction(void* h) { return h ? static_cast<AudioImpulseBlanker*>(h)->blankedFraction() : 0.0f; }
}
