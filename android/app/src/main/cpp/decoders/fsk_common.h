// decoders/fsk_common.h — the shared front end of VibeSDR's two-tone FSK receivers (RTTY, decoders/rtty_rx.h, and
// NAVTEX / SITOR-B, decoders/navtex_rx.h). Written for VibeSDR in December 2026 from the standards and the general
// signal-processing literature only (see docs/v12/CLEAN-FSK.md for the sources and the clean-room procedure).
//
// ── What it does ───────────────────────────────────────────────────────────────────────────────────────────────────
//   input (int16 audio, or analytic complex audio) at fs
//     → STAGE 1: mixed to complex baseband around the centre (a phase-continuous rotator) and INTEGRATED-AND-DUMPED by
//       D1 (a boxcar decimator: its nulls fall on every multiple of the new rate, so what folds back onto the narrow
//       band we keep is tiny — the band is a few hundred hertz, the dump rate several kilohertz)
//     → STAGE 2: a short Hann-windowed low-pass FIR, decimating by D2, to the final rate (≈ 16–24 samples a bit)
//     → per tone: rotated to 0 Hz and summed over exactly one bit (the MATCHED filter for a rectangular tone burst —
//       non-coherent detection of orthogonal-ish FSK, any communications text, e.g. Proakis, "Digital Communications",
//       ch. 4/5) → complex outputs U (upper tone) and L (lower tone) every final-rate sample.
//   Every hot loop — the rotators, the dump, the FIR dot products, the bit-long sums, the energies and the soft
//   decisions — has a NEON body (ARMv7 and AArch64), an SSE2 body (every x86-64, and i386 built with -msse2) and a
//   scalar body. The three are kept as separate functions (…_neon / …_sse / …_scalar) so a test can run all of them
//   that the machine has on the same data and compare (vibeserver/test-fsk-simd.cpp).
//
// ── The soft decision (Atc) ────────────────────────────────────────────────────────────────────────────────────────
//   Each tone fades on its own on HF (selective fading), so the decision is not "which tone is louder" but the
//   log-likelihood ratio of the two hypotheses for non-coherent detection with KNOWN per-tone amplitudes a_u, a_l and
//   noise power s2 (= E|n|² of a matched-filter output):
//       LLR = lnI0(2·a_u·|U|/s2) − lnI0(2·a_l·|L|/s2) − (a_u² − a_l²)/s2
//   (the Rician likelihoods; this is the "diversity combining of two fading tones" of Kahn's ratio combining, and the
//   "automatic threshold correction" of the RTTY literature in its exact form). ln I0(x) is approximated by
//   √(x² + 4) − 2 (exact as x→0, x²/4; within 0.3 of the true value for large x, where it tends to x − 2).
//   a_u, a_l and s2 are tracked from the decisions themselves (decision-directed, one-pole averages).
#pragma once
#include "vibedsp/vibedsp.h"
#include <cmath>
#include <complex>
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#if defined(__ARM_NEON)
  #include <arm_neon.h>
  #define VIBE_FSK_HAVE_NEON 1
#endif
#if defined(__x86_64__) || defined(_M_X64) || defined(__SSE2__)
  #include <emmintrin.h>
  #define VIBE_FSK_HAVE_SSE 1
#endif
// VIBE_FORCE_SCALAR (the project's switch, vibedsp/simd_internal.h) builds the scalar bodies as the ones used.
#if defined(VIBE_FSK_HAVE_NEON) && !defined(VIBE_FORCE_SCALAR)
  #define VIBE_FSK_PATH_NEON 1
#elif defined(VIBE_FSK_HAVE_SSE) && !defined(VIBE_FORCE_SCALAR)
  #define VIBE_FSK_PATH_SSE 1
#endif

namespace vibe {
namespace fsk {

using cf32 = std::complex<float>;

/** Which body the dispatchers below run: "neon", "sse2" or "scalar" (for logs and the benches). */
const char* simdPath();

// ── Kernels. Each has up to three bodies; the plain name dispatches to the build's best. ─────────────────────────────
// A ROTATOR is four complex phasors (lanes k = 0..3 hold e^{-jφ(n+k)}) and the step e^{-j4ω}: each group of four
// samples multiplies by the lanes, then the lanes by the step. Re-seeded from a double-precision phase at every call,
// so the float recursion never runs longer than one block and cannot drift.
struct Rot4 { float re[4], im[4]; float sre, sim; };
/** Seed `r` for phase φ0 (radians) and step ω (radians/sample): lane k = e^{-j(φ0 + kω)}, step = e^{-j4ω}. */
void seedRot(Rot4& r, double phi0, double w);

/** out[i] = x[i]·scale·e^{-jφ_i} for real int16 x (interleaved complex out). n need not be a multiple of 4. */
void mixS16_scalar(const int16_t* x, int n, float scale, Rot4& r, float* out);
/** out[i] = z[i]·scale·e^{-jφ_i} for interleaved complex z. */
void mixC_scalar(const float* z, int n, float scale, Rot4& r, float* out);
/** Σ of K interleaved complex samples. */
cf32 sumC_scalar(const float* z, int K);
/** p[i] = |z[i]|². */
void power_scalar(const float* z, int n, float* p);
/** The soft decision for n samples: llr[i] = g(cu·√pu[i]) − g(cl·√pl[i]) − bias, g(x) = √(x²+4) − 2. */
void llr_scalar(const float* pu, const float* pl, int n, float cu, float cl, float bias, float* llr);
#if defined(VIBE_FSK_HAVE_NEON)
void mixS16_neon(const int16_t* x, int n, float scale, Rot4& r, float* out);
void mixC_neon(const float* z, int n, float scale, Rot4& r, float* out);
cf32 sumC_neon(const float* z, int K);
void power_neon(const float* z, int n, float* p);
void llr_neon(const float* pu, const float* pl, int n, float cu, float cl, float bias, float* llr);
#endif
#if defined(VIBE_FSK_HAVE_SSE)
void mixS16_sse(const int16_t* x, int n, float scale, Rot4& r, float* out);
void mixC_sse(const float* z, int n, float scale, Rot4& r, float* out);
cf32 sumC_sse(const float* z, int K);
void power_sse(const float* z, int n, float* p);
void llr_sse(const float* pu, const float* pl, int n, float cu, float cl, float bias, float* llr);
#endif
/** Σ x[i]² over int16 samples (the level meter), and over floats. */
float sumSqS16_scalar(const int16_t* x, int n);
float sumSqF_scalar(const float* x, int n);
#if defined(VIBE_FSK_HAVE_NEON)
float sumSqS16_neon(const int16_t* x, int n);
float sumSqF_neon(const float* x, int n);
#endif
#if defined(VIBE_FSK_HAVE_SSE)
float sumSqS16_sse(const int16_t* x, int n);
float sumSqF_sse(const float* x, int n);
#endif
/** Σ t[k]·z[k] — real taps, interleaved complex z (the FIR's dot product). */
cf32 dotRC_scalar(const float* t, const float* z, int K);
#if defined(VIBE_FSK_HAVE_NEON)
cf32 dotRC_neon(const float* t, const float* z, int K);
#endif
#if defined(VIBE_FSK_HAVE_SSE)
cf32 dotRC_sse(const float* t, const float* z, int K);
#endif

#if defined(VIBE_FSK_PATH_NEON)
inline void mixS16(const int16_t* x, int n, float s, Rot4& r, float* o) { mixS16_neon(x, n, s, r, o); }
inline void mixC(const float* z, int n, float s, Rot4& r, float* o) { mixC_neon(z, n, s, r, o); }
inline cf32 sumC(const float* z, int K) { return sumC_neon(z, K); }
inline void power(const float* z, int n, float* p) { power_neon(z, n, p); }
inline void llr(const float* a, const float* b, int n, float cu, float cl, float bias, float* o) { llr_neon(a, b, n, cu, cl, bias, o); }
inline cf32 dotRC(const float* t, const float* z, int K) { return dotRC_neon(t, z, K); }
inline float sumSqS16(const int16_t* x, int n) { return sumSqS16_neon(x, n); }
inline float sumSqF(const float* x, int n) { return sumSqF_neon(x, n); }
#elif defined(VIBE_FSK_PATH_SSE)
inline void mixS16(const int16_t* x, int n, float s, Rot4& r, float* o) { mixS16_sse(x, n, s, r, o); }
inline void mixC(const float* z, int n, float s, Rot4& r, float* o) { mixC_sse(z, n, s, r, o); }
inline cf32 sumC(const float* z, int K) { return sumC_sse(z, K); }
inline void power(const float* z, int n, float* p) { power_sse(z, n, p); }
inline void llr(const float* a, const float* b, int n, float cu, float cl, float bias, float* o) { llr_sse(a, b, n, cu, cl, bias, o); }
inline cf32 dotRC(const float* t, const float* z, int K) { return dotRC_sse(t, z, K); }
inline float sumSqS16(const int16_t* x, int n) { return sumSqS16_sse(x, n); }
inline float sumSqF(const float* x, int n) { return sumSqF_sse(x, n); }
#else
inline void mixS16(const int16_t* x, int n, float s, Rot4& r, float* o) { mixS16_scalar(x, n, s, r, o); }
inline void mixC(const float* z, int n, float s, Rot4& r, float* o) { mixC_scalar(z, n, s, r, o); }
inline cf32 sumC(const float* z, int K) { return sumC_scalar(z, K); }
inline void power(const float* z, int n, float* p) { power_scalar(z, n, p); }
inline void llr(const float* a, const float* b, int n, float cu, float cl, float bias, float* o) { llr_scalar(a, b, n, cu, cl, bias, o); }
inline cf32 dotRC(const float* t, const float* z, int K) { return dotRC_scalar(t, z, K); }
inline float sumSqS16(const int16_t* x, int n) { return sumSqS16_scalar(x, n); }
inline float sumSqF(const float* x, int n) { return sumSqF_scalar(x, n); }
#endif

/** ln I0(x) as used by the soft decision: √(x² + 4) − 2. */
inline float lnI0(float x) { return std::sqrt(x * x + 4.0f) - 2.0f; }

// ── The front end ──────────────────────────────────────────────────────────────────────────────────────────────────
/** One block's worth of matched-filter outputs at the final rate. Arrays are owned by the Front and valid until the
 *  next call. u / l: the upper and lower tones' bit-long sums (interleaved complex); pu / pl their energies; bb the
 *  baseband itself (for measurements that need their own windows). */
struct Block {
    int n = 0;
    const float* u = nullptr; const float* l = nullptr;
    const float* pu = nullptr; const float* pl = nullptr;
    const float* bb = nullptr;   ///< interleaved complex baseband at the final rate, n samples
};

class Front {
public:
    /** fs: the input rate. centre: the midpoint between the tones (Hz, audio). shift: the tone spacing. baud: the
     *  bit rate (sets the matched filters' length and, with the shift, the rates and the FIR). */
    Front(double fs, double centre, double shift, double baud);
    /** Real int16 audio. The block returned is empty when no final-rate sample was completed. */
    const Block& process(const int16_t* x, int n);
    /** Analytic (complex) audio, `scale` multiplies it first (a tone a + 0j of magnitude A becomes the same level as a
     *  real tone of peak A would). */
    const Block& processC(const cf32* z, int n, float scale);
    /** ★ A BANK of tone-filter pairs, offset by k·stepHz for k = −side..side (default: one pair, on the centre). The
     *  block carries the pair whose louder tone has carried the most energy over the last couple of seconds (a switch
     *  needs 10 % more) — so a station a few tens of hertz off the dial is decoded by filters that sit on it, without
     *  moving anything (no AFC loop: an on-tune station stays on the centre pair). */
    void setBank(int side, double stepHz);
    double bankOffsetHz() const { return ((double)sel_ - bankSide_) * bankStep_; }
    /** Move the centre (Hz) — phase-continuous, every filter and state kept. */
    void setCentre(double centre);
    double centre() const { return centre_; }
    double shift() const { return shift_; }
    double rate() const { return fo_; }          ///< the final rate
    double samplesPerBit() const { return fo_ / baud_; }
    int boxLen() const { return K_; }
    /** How many final-rate samples the decimating filters smear a step over. */
    int firSpan() const { return (L2_ + D2_ - 1) / D2_ + 1; }
    double inputRate() const { return fs_; }
    /** The upper tone's offset from the centre in final-rate radians/sample (the lower is its negative). */
    double toneW() const { return wt_; }

    // ── absolute measurements (display only: NAVTEX's SNR) ──
    /** The baseband at the final rate is kept in a ring: sample `abs` (an absolute final-rate index, see first())
     *  for the last ~4 bits. */
    cf32 bbAt(long long abs) const { const float* p = &ring_[2 * (size_t)(abs & (ringN_ - 1))]; return cf32(p[0], p[1]); }
    long long first() const { return first_; }   ///< absolute index of the block's first sample
    /** ★ A bit's level and noise, measured exactly whatever the filters. Over a window of Km baseband samples inside
     *  one bit, the steady tone that is ON (and, for real input, its mirror image left by the mix) is fitted by least
     *  squares; the fit's coefficient gives the tone, what is left over the noise. Their expected values for a real
     *  tone of peak A in real white noise of variance σ² per input sample are
     *      E|a|² = (A²/4)·H² + Ga·σ²        E(residual) = Gr·σ²
     *  with H, Ga and Gr computed here from the actual filters (the noise in the window is correlated by them, and
     *  that is in Gr). So σ² and A²/2 follow without bias — no leakage of the tone into the "noise", at any SNR. */
    struct MeasCal { int Km = 0; bool ok = false, built = false, cplx = false; double H[2] = {0, 0}, Ga[2] = {0, 0}, Gr[2] = {0, 0};
                     std::vector<cf32> pinv[2]; std::vector<cf32> col[2][2]; int ncol[2] = {0, 0}; };
    /** Build (once, and after a retune) the calibration for windows of Km samples; complexIn: the analytic path
     *  (no mirror image to fit). */
    const MeasCal& measCal(int Km, bool complexIn);
    /** Measure tone `t` (0 upper, 1 lower) over bb[start .. start+Km): |a|² and the residual energy. */
    bool measure(int t, long long start, double& a2, double& res) const;

private:
    void design_();
    void runStage2_(int nIn);   // stage-1 outputs in s1_ → final-rate samples appended to the block
    void finishBlock_();
    double fs_, centre_, shift_, baud_;
    int D1_ = 1, D2_ = 1, L2_ = 1, K_ = 1;
    double fo_ = 0, f1_ = 0, wt_ = 0;
    std::vector<float> taps_;          // stage-2 FIR, real, includes 1/D1
    // stage 1
    double phIn_ = 0, wIn_ = 0;        // input rotator: phase (rad), step
    Rot4 rot_{};
    std::vector<float> mix_;           // the mixed block (interleaved)
    cf32 acc_{}; int accN_ = 0;        // the dump in progress
    std::vector<float> s1_;            // stage-1 outputs this block (interleaved)
    // stage 2
    std::vector<float> hist_;          // 2·L2 complex, double-written ring
    int hpos_ = 0, d2_ = 0;
    // stage 3: per tone
    struct Bank { double phU = 0, phL = 0, score = 0; std::vector<float> uH, lH, u, l, pu, pl; };
    std::vector<Bank> banks_;          // pairs of tone filters, offset by k·step (k = −side..side)
    int bankSide_ = 0; double bankStep_ = 0; size_t sel_ = 0;
    static constexpr double kBankTau = 3.0, kBankSwitch = 1.1;
    std::vector<float> ring_; size_t ringN_ = 0; long long first_ = 0, total_ = 0;
    std::vector<float> u_, l_, pu_, pl_, bbBlk_;
    Block blk_;
    MeasCal cal_;
};

/** Decision-directed tracking of the two tones' amplitudes and the noise (see the header), and the soft decision. */
class Atc {
public:
    /** aAmp, aNoise: the one-pole weights per update (per bit). */
    void configure(float aAmp, float aNoise) { aA_ = aAmp; aN_ = aNoise; }
    void reset() { au2_ = al2_ = 0; s2_ = 0; n_ = 0; }
    /** One bit's energies (pu, pl at its sampling instant) and the decision taken on it (true = upper). */
    void update(float pu, float pl, bool upper);
    /** The constants for fsk::llr: cu = 2·a_u/s2, cl = 2·a_l/s2, bias = (a_u² − a_l²)/s2. */
    void coeffs(float& cu, float& cl, float& bias) const;
    float llrOf(float pu, float pl) const {
        float cu, cl, b; coeffs(cu, cl, b);
        return lnI0(cu * std::sqrt(pu)) - lnI0(cl * std::sqrt(pl)) - b;
    }
    bool ready() const { return n_ >= 4; }
    float noise() const { return s2_; }
    float ampU2() const { return au2_; }
    float ampL2() const { return al2_; }
private:
    float au2_ = 0, al2_ = 0, s2_ = 0, aA_ = 0.1f, aN_ = 0.03f;
    int n_ = 0;
};

/** The input's level (RMS, int16 units: a full-scale sine reads 23170) over ~50 ms, and the quiet gate. */
class Level {
public:
    explicit Level(double fs) : win_(std::max(1, (int)(fs * 0.05))) {}
    void addS16(const int16_t* x, int n) { add_(x, nullptr, n, 1.0f); }
    /** Complex input: |z|²·scale² / 2 per sample — a complex tone of magnitude A reads as a real tone of peak A. */
    void addC(const cf32* z, int n, float scale) { add_(nullptr, reinterpret_cast<const float*>(z), n, scale); }
    double rms() const { return rms_; }
    /** Quiet for at least this long (seconds of input, in windows). */
    double quietSec() const { return quiet_ * 0.05; }
    static constexpr double kThreshold = 20.0;   ///< below this RMS (≈ −61 dBFS) the input is taken as no signal
private:
    void add_(const int16_t* s, const float* z, int n, float scale) {
        while (n > 0) {
            const int take = std::min(n, win_ - cnt_);
            if (s) { acc_ += sumSqS16(s, take); s += take; }
            else { acc_ += sumSqF(z, 2 * take) * scale * scale * 0.5f; z += 2 * take; }
            cnt_ += take; n -= take;
            if (cnt_ == win_) {
                rms_ = std::sqrt(acc_ / win_); acc_ = 0; cnt_ = 0;
                quiet_ = rms_ < kThreshold ? quiet_ + 1 : 0;
            }
        }
    }
    int win_, cnt_ = 0, quiet_ = 0;
    double acc_ = 0, rms_ = 0;
};

/** Parse "5N1.5", "7E1", "8N2" … → data bits, parity ('N','E','O','M','S') and stop bits; false if unreadable. */
bool parseFraming(const std::string& f, int& bits, char& parity, double& stop);

} // namespace fsk
} // namespace vibe
