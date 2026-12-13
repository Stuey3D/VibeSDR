// vibe_periodic_cancel.h — THE PERIODIC-INTERFERENCE ("OTH RADAR") CANCELLER on a decoder's IQ (V12 b101, Stuart 12-03).
//
// ★★★ WHY. Over-the-horizon radars sweep a block of HF 10–20 kHz wide, tens of times a second, and the sweep repeats
//     exactly. On 2026-12-03 one sat over Boston WEFAX (6340.5 kHz, block ~6328–6343 kHz): the chart came out barred and the
//     decoder missed the start and the phasing. Offline (~/VibeSDR-test-audio/wefax-6340-radar/work/cancel.cpp) the radar
//     proved COHERENT in complex IQ — period exactly 1200 samples at 48 kS/s (40.000 Hz, no drift in 15 min), period-to-period
//     |R| 0.97 with a constant phase advance — so a template built from neighbouring periods and subtracted took the radar
//     band down 16 dB to the noise floor, kept the fax and let the shipping decoder catch the start it had missed.
//
// ★★ WHAT (published techniques only: synchronous / comb averaging of a periodic interferer, i.e. an adaptive comb
//    predictor, with least-squares gain; FFT autocorrelation pitch detection; windowed-sinc fractional delay). Per sample:
//
//        t[n] = e^{iφ} · ( α·t[n−P] + (1−α)·x[n−P] )        the template: an exponentially weighted average of the past
//                                                            periods, each rotated on by the radar's own phase advance φ
//        y[n] = x[n] − m·g·t[n]                              g = complex LS gain over the last few periods, m = engage ramp
//
//    • CAUSAL: t[n] uses samples ≥ one period old only — zero added latency, block size free.
//    • FRACTIONAL P: x[n−P], t[n−P] are read through a 16-tap windowed-sinc fractional delay (exact single tap when P is an
//      integer). The delay is constant between period updates, so its coefficients are designed once per update.
//    • φ: first from the autocorrelation's phase at P, then held by a loop on arg(g) (a φ error of ε smears the template by
//      ε per period of age; with mean age 1/(1−α) the LS gain turns by ≈ ε/(1−α)).
//    • α = 0.8: mean age 5 periods, ~9 periods of averaging (the prototype's ±10 neighbours: mean distance 5.5). Tuned on
//      the Boston capture (12-03, the tap at 12 kS/s, 300 s): the 40 Hz periodic share of the envelope 69 % → α 0.9: 18 %,
//      0.8: 3.5 %, 0.7: 1.0 %; the IQ's power −7.9 / −8.5 / −8.4 dB (the floor — fax + noise — is ≈ −8.2 dB). Shorter
//      memory follows the radar's slowly wandering shape; longer adds less of the past periods' noise ((1−α)/(1+α) of it:
//      +0.5 dB on the non-radar part at 0.8, paid only while engaged).
//
// ★★★ TWO TEMPLATES. CAUSAL (above): zero latency. CENTRED (setCentred — WEFAX, Stuart 12-03 "a slight delay is
//     tolerable"): the mean of the W periods before AND the W after each sample (W = min(10, what fits in kCentreSec =
//     0.3 s): 10 at ≥ 35 Hz), each turned back by its own j·φ, read whole-sample when P is within 0.05/W of an integer, else
//     through 8-tap fractional reads. The output is ALWAYS the input delayed by a fixed latencySamples() (bit for bit while
//     nothing is taken off), so engaging never moves the picture. φ's loop compares the future half's gain with the past's.
//     Boston 12-03 (900 s, tap 12 kS/s): the 40 Hz periodic share 72 % → causal 17 %, centred 1.2 %; IQ power −10.3 / −11.4 dB.
// ★★★ STANDING BY COSTS ALMOST NOTHING (Stuart 12-04: it should engage rarely — mainly Boston): the block is only READ (a
//     running sum, one complex value kept per ⌊rate/3000⌋ samples — zero copy in causal mode; centred writes its delay
//     line), and every 3 s a 0.6 s window of that 3 kS/s stream is autocorrelated with small FFTs. Only a peak there wakes
//     the full-rate check below.
// ★★ WHEN. DETECTION: the complex autocorrelation of the last 0.6 s by FFT (once a second while confirming), over every lag from
//    rate/100 to rate/5 (100 Hz … 5 Hz repetition). A periodic interferer is a sharp peak at its period; a steady carrier is
//    flat |R| at every lag, so the test is the peak AND its contrast over the median lag. The period is refined to a small
//    fraction of a sample by band-limited (sinc) interpolation of the correlation, doubling the lag to k·P as far as the
//    window allows (the error divides by k), and re-measured every 2 s so slow drift is followed.
//    ENGAGE only when detected in kSustain checks in a row (~3 s) AND the template, already running in the shadow, lowers
//    the IQ's power by ≥ kEngageDb, AND (12-04) the find is something ADDED to the signal, not the signal's own picture:
//    the IQ's POWER repeats at P too (kOnEnv) and, where the caller set the signal's band (setSignalBand — DecoderHost and
//    the background slices do), the bins OUTSIDE it repeat at P (kOnOut). See "A RADAR IS ADDED" at the constants.
//    RELEASE after kRelease misses at a lower threshold (hysteresis) or when it stops helping.
//    ★★★ NOT ENGAGED = THE INPUT UNTOUCHED, BIT FOR BIT: process() does not write the block at all (test-periodic-cancel).
//    ★★ SELF-PROTECT: the residual it would leave is measured out of sample (with the gain from BEFORE each block); a
//       subtraction that does not lower the power by kKeepDb within ~2 s is backed out (ramped to zero, kept in the shadow).
//
// ★ COST: standing by = a running sum + two 4096-point FFTs every 3 s (unchanged by the 12-04 envelope / band tests: they
//   run only on the confirming checks); confirming = two full-rate FFTs a second + the power's correlation at 4 lags and
//   one pass over the spectrum (the band test); engaged = the lags round P (+ the power's, 4 lags) every 2 s,
//   and per sample: causal 2×16 real taps on two complex streams + ~20 flops; centred 20 complex taps (whole-sample P)
//   or 160 (fractional) + ~30 flops — four lanes wide (NEON / SSE2, scalar fallback). test-periodic-cancel prints it.
// ★ STATUS: note() — "radar removed (40 Hz, −16 dB)" while engaged; the dB is the PERIODIC power before / after (the
//   coherent share of the IQ at lag P, input and output), so the decoder's own signal does not dilute it.
#pragma once
#include "vibedsp/vibedsp.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#if defined(__ARM_NEON) && !defined(VIBE_FORCE_SCALAR)
  #include <arm_neon.h>
  #define VIBE_PC_NEON 1
#elif (defined(__x86_64__) || defined(_M_X64) || defined(__SSE2__)) && !defined(VIBE_FORCE_SCALAR)
  #include <emmintrin.h>
  #define VIBE_PC_SSE 1
#endif

namespace vibe {

namespace pcsimd {
// ── four float lanes: NEON, SSE2 or plain C — the same arithmetic in the same order on each, so the scalar path is the
//    reference the vector ones are checked against (VIBE_FORCE_SCALAR builds it anywhere) ──
#if VIBE_PC_NEON
typedef float32x4_t V;
static inline V ld(const float* p) { return vld1q_f32(p); }
static inline void st(float* p, V v) { vst1q_f32(p, v); }
static inline V set1(float a) { return vdupq_n_f32(a); }
static inline V add(V a, V b) { return vaddq_f32(a, b); }
static inline V sub(V a, V b) { return vsubq_f32(a, b); }
static inline V mul(V a, V b) { return vmulq_f32(a, b); }
static inline V mla(V acc, V a, V b) { return vmlaq_f32(acc, a, b); }   // acc + a·b (not fused: same rounding as scalar)
static inline float hsum(V v) { float t[4]; vst1q_f32(t, v); return (t[0] + t[1]) + (t[2] + t[3]); }
#elif VIBE_PC_SSE
typedef __m128 V;
static inline V ld(const float* p) { return _mm_loadu_ps(p); }
static inline void st(float* p, V v) { _mm_storeu_ps(p, v); }
static inline V set1(float a) { return _mm_set1_ps(a); }
static inline V add(V a, V b) { return _mm_add_ps(a, b); }
static inline V sub(V a, V b) { return _mm_sub_ps(a, b); }
static inline V mul(V a, V b) { return _mm_mul_ps(a, b); }
static inline V mla(V acc, V a, V b) { return _mm_add_ps(acc, _mm_mul_ps(a, b)); }
static inline float hsum(V v) { float t[4]; _mm_storeu_ps(t, v); return (t[0] + t[1]) + (t[2] + t[3]); }
#else
struct V { float v[4]; };
static inline V ld(const float* p) { V r; for (int i = 0; i < 4; ++i) r.v[i] = p[i]; return r; }
static inline void st(float* p, V a) { for (int i = 0; i < 4; ++i) p[i] = a.v[i]; }
static inline V set1(float a) { V r; for (int i = 0; i < 4; ++i) r.v[i] = a; return r; }
static inline V add(V a, V b) { V r; for (int i = 0; i < 4; ++i) r.v[i] = a.v[i] + b.v[i]; return r; }
static inline V sub(V a, V b) { V r; for (int i = 0; i < 4; ++i) r.v[i] = a.v[i] - b.v[i]; return r; }
static inline V mul(V a, V b) { V r; for (int i = 0; i < 4; ++i) r.v[i] = a.v[i] * b.v[i]; return r; }
static inline V mla(V acc, V a, V b) { V r; for (int i = 0; i < 4; ++i) r.v[i] = acc.v[i] + a.v[i] * b.v[i]; return r; }
static inline float hsum(V a) { return (a.v[0] + a.v[1]) + (a.v[2] + a.v[3]); }
#endif

/** Interleaved complex → split re / im. */
static inline void split(const std::complex<float>* in, float* re, float* im, int n) {
    const float* f = reinterpret_cast<const float*>(in);
    int i = 0;
#if VIBE_PC_NEON
    for (; i + 4 <= n; i += 4) { const float32x4x2_t v = vld2q_f32(f + 2 * i); vst1q_f32(re + i, v.val[0]); vst1q_f32(im + i, v.val[1]); }
#elif VIBE_PC_SSE
    for (; i + 4 <= n; i += 4) {
        const __m128 a = _mm_loadu_ps(f + 2 * i), b = _mm_loadu_ps(f + 2 * i + 4);
        _mm_storeu_ps(re + i, _mm_shuffle_ps(a, b, _MM_SHUFFLE(2, 0, 2, 0)));
        _mm_storeu_ps(im + i, _mm_shuffle_ps(a, b, _MM_SHUFFLE(3, 1, 3, 1)));
    }
#endif
    for (; i < n; ++i) { re[i] = f[2 * i]; im[i] = f[2 * i + 1]; }
}
/** Split re / im → interleaved complex. */
static inline void join(const float* re, const float* im, std::complex<float>* out, int n) {
    float* f = reinterpret_cast<float*>(out);
    int i = 0;
#if VIBE_PC_NEON
    for (; i + 4 <= n; i += 4) { float32x4x2_t v; v.val[0] = vld1q_f32(re + i); v.val[1] = vld1q_f32(im + i); vst2q_f32(f + 2 * i, v); }
#elif VIBE_PC_SSE
    for (; i + 4 <= n; i += 4) {
        const __m128 r = _mm_loadu_ps(re + i), m = _mm_loadu_ps(im + i);
        _mm_storeu_ps(f + 2 * i, _mm_unpacklo_ps(r, m));
        _mm_storeu_ps(f + 2 * i + 4, _mm_unpackhi_ps(r, m));
    }
#endif
    for (; i < n; ++i) { f[2 * i] = re[i]; f[2 * i + 1] = im[i]; }
}
} // namespace pcsimd

class PeriodicCanceller {
public:
    using cf32 = std::complex<float>;
    enum State { Off = 0, Idle, Candidate, Engaged };

    // ── the rules (named, so the tests and the notes can quote them) ──
    static constexpr double kMinHz = 5.0, kMaxHz = 100.0;      ///< repetition rates searched
    static constexpr double kWinSec = 0.6;                     ///< the detection window
    static constexpr double kIdleEverySec = 5.0;               ///< STANDING BY: a cheap decimated check this often
    static constexpr double kCoarseRate = 1500.0;             ///< …on the IQ boxcar-averaged down to ≥ this rate
    static constexpr double kCoarseRho = 0.35, kCoarseContrast = 0.25;   ///< …that wakes the full-rate check
    static constexpr double kCandEverySec = 1.0;               ///< …while a find is being confirmed
    static constexpr double kEngEverySec = 2.0;                ///< …while engaged (drift, release)
    static constexpr double kOnRho = 0.45, kOnContrast = 0.30; ///< engage: |R(P)| and its excess over the median lag
    static constexpr double kOffRho = 0.25, kOffContrast = 0.15; ///< stay engaged down to these (hysteresis)
    // ★★★ A RADAR IS ADDED TO THE SIGNAL — A PICTURE IS IN IT (RX888 12-04: "radar" just under 100 Hz following WEFAX stations
    //     about — Pinneberg 7880 / 13882.5, Northwood 4610 — and smearing the chart's dashed rules where it engaged). A dashed
    //     rule repeats every ~36 px = 10 ms, so the fax's FM repeats too: periodic IQ, and a template that "removes" it removes
    //     the picture. Two tests that only an ADDED interferer passes, both on the confirming (full-rate) checks:
    //     • THE ENVELOPE (Stuart 12-04): a radar adds pulses, so the IQ's POWER |x|² repeats at its period; WEFAX / SSTV are
    //       constant-envelope FM, the picture is in the phase. The power's correlation at P (mean removed) ≥ kOnEnv.
    //       ★ Not enough alone: on real HF the path's multipath turns FM into AM (Northwood 4610 12-04: the envelope's
    //       std/mean 0.8, its spectrum carrying the 450 Hz stop tone 26 dB up), so a dashed rule's envelope repeats too —
    //       0.0–0.90 at Pinneberg 13882.5's false finds, 0.93–0.99 on Boston's radar.
    //     • OUTSIDE THE SIGNAL'S BAND (setSignalBand): no channel — multipath, fading, a filter — moves a signal's energy to
    //       frequencies it does not have, so content repeats only where the fax is; a radar sweeps the whole block. The
    //       complex periodicity of the bins OUTSIDE the band ≥ kOnOut. The captures: Boston's radar 0.97–0.99 below the
    //       dial; Pinneberg 13882.5's and Northwood 4610's false finds 0.02–0.11 (the noise's own).
    static constexpr double kOnEnv = 0.35, kOffEnv = 0.20;     ///< the power's correlation at P: engage / stay engaged
    static constexpr double kOnOut = 0.50;                     ///< the periodicity outside the signal's band, to engage
    // ★★★ …AND IT MUST BE WHERE THE PICTURE IS (RX888 12-04, "9.375 Hz" on XSQ 8412.5, NMG, NOJ, RBW, VCO …): a STANAG 4285
    //     modem — 2400 Bd PSK, a 256-symbol frame of which the 80-symbol preamble and the probes repeat exactly, so its IQ is
    //     periodic at 2400/256 = 9.375 Hz with |R| ≈ 0.5 — sat at 8408.6–8411.2 kHz, beside Guangzhou's 8412.5 (IQ recorded
    //     15:36, the 2400 Hz symbol line 23 dB up, |R(106.667 ms)| 0.44 there and 0.006 in the fax's tones). Periodic, added,
    //     outside the fax: every test above passed it, and the canceller "removed" a neighbour the demodulator filters out
    //     anyway — and its template, the mean of ±10 periods of fax and noise in the tones, ADDS a twentieth of them there.
    //     So engaging now also needs the shadow to lower the power IN THE PICTURE'S TONES (setToneBand: 1100–2500 Hz) by
    //     kEngageTonesDb: the subtraction must help where the decoder reads. A radar over the fax does, a neighbour cannot.
    //     (A share-of-the-tones' periodicity test was tried first: over a 0.6 s window and 1.4 kHz its own noise is ~0.1, and
    //     Boston's radar read 0.16–0.71 there — no margin.)
    static constexpr double kEngageTonesDb = 0.5;              ///< the shadow must lower the tones' power this much, to engage
    static constexpr double kRefuseSec = 600.0;                ///< …refused: that period is not a candidate again for this long
    static constexpr int kSustain = 3, kRelease = 5;           ///< checks in a row to engage / to release (5 × 2 s)
    static constexpr double kMinHoldSec = 60.0;                ///< once engaged, at least this long (unless it hurts)
    static constexpr double kReArmSec = 20.0;                  ///< after a release, not again for this long
    static constexpr double kEngageDb = 2.0, kKeepDb = 0.5;    ///< the shadow must lower the IQ's power this much (Boston: 6–8 dB;
                                                               ///< Northwood's false 100 Hz finds: ≈ 1 dB)
    static constexpr float kAlpha = 0.8f;                      ///< the template's memory (mean age 1/(1−α) = 5 periods)
    static constexpr double kGainPeriods = 2.0;                ///< the LS gain's memory, in periods
    static constexpr double kRampSec = 0.1;                    ///< engage / release ramp
    static constexpr int kTaps = 16;                           ///< fractional delay taps (1 when P is a whole number)
    static constexpr int kMaxChunk = 512;
    // ── the CENTRED template (Stuart 12-03: "a slight delay is tolerable" for WEFAX) ──
    static constexpr double kCentreSec = 0.3;                  ///< the fixed latency (W periods either side fit in it)
    static constexpr int kCentreW = 10;                        ///< neighbours either side at most (the prototype's best)
    static constexpr int kCTaps = 4;                           ///< fractional taps per neighbour (1 when P is whole): 4 = 8 on the
                                                               ///< synthetic fractional radar (−18.0 dB either way: the 20 neighbours'
                                                               ///< different fractions average the reads' errors), half the cost

    /** CENTRED (true): the template is the mean of the W periods BEFORE and the W AFTER each sample (W = min(10, what
     *  fits in kCentreSec)), each turned by its own phase advance — the prototype's best — at a FIXED latency of
     *  kCentreSec: the output is always the input delayed by latencySamples(), bit for bit when nothing is removed.
     *  CAUSAL (false, the default): the exponential comb on past periods only — zero latency. Set before enabling. */
    void setCentred(bool c) { if (c == centred_) return; centred_ = c; reset(); }
    bool centred() const { return centred_; }
    /** HELD (a background decoder while the box is loaded — Network > Audio > Spectrum > Decoders): no checks at all, and
     *  an engaged canceller ramps out to pass-through. Released when the load goes; the radar, if still there, is re-found. */
    void setHold(bool h) {
        if (h == hold_) return;
        hold_ = h;
        if (h && (state_ == Candidate || state_ == Engaged)) { state_ = Idle; acq_ = false; hits_ = misses_ = 0; }
    }
    bool held() const { return hold_; }
    /** The samples the output lags the input by (0 causal; centred: known once a block has set the rate). */
    int latencySamples() const { return centred_ ? delay_ : 0; }
    double latencySec() const { return centred_ && rate_ > 0 ? (double)delay_ / rate_ : 0.0; }

    /** On / off. Off = pass-through (and the state freed); on = auto (detects, engages only on a radar). */
    void setEnabled(bool on) {
        if (on == enabled_) return;
        enabled_ = on;
        reset();
    }
    bool enabled() const { return enabled_; }
    /** The WANTED signal's band in the block's own frequencies (Hz from DC, lo < hi) — a USB dial at d with WEFAX / SSTV on
     *  it: d − 1000 … d + 3800 (signalBandUsb). Engaging then needs the period OUTSIDE it too: what repeats only inside it
     *  is the picture, never taken off. lo ≥ hi: no band (only the envelope test). Cheap: a change only sets two numbers. */
    void setSignalBand(double lo, double hi) { bandLo_ = lo; bandHi_ = hi; }
    /** The picture's TONES in the block's own frequencies (Hz from DC, lo < hi) — what the decoder reads (signalBandUsb:
     *  d + 1100 … d + 2500). Engaging needs the shadow to lower the power there by kEngageTonesDb: a periodic neighbour
     *  beside the fax (a STANAG 4285 modem, 9.375 Hz) is left alone. lo ≥ hi: no such test. */
    void setToneBand(double lo, double hi) { toneLo_ = lo; toneHi_ = hi; }
    /** ★ A BACKSTOP: the caller's own block rhythm. `samples`: the caller's block length at the canceller's rate when every
     *  block is the same length (a background slice: one channeliser block a call). A period at that rate or a harmonic of
     *  it (P = samples / m within half a sample) is the chain's, never a radar. 0 = none (DecoderHost's tap).
     *  ★★ (12-04: this was added for the "9.375 Hz on seven stations" finds, taken then for a block of the chain at 12 kS/s.
     *     They were not the chain's: the RX888's background slices run at 63 281.25 S/s, 48-sample blocks (1318 Hz, outside
     *     the search), and the 9.375 Hz is a STANAG 4285 modem's frame on the air — kEngageTonesDb. A synthetic tone through the
     *     slice path: the 9.375 Hz lines at −122 dBc, the block rate (1318 Hz) at −70 dBc — test-periodic-cancel sliceClean.) */
    void setBlockRhythm(int samples) { blockRhythm_ = samples > 0 ? samples : 0; }
    /** WEFAX / SSTV on a USB (or LSB: mirrored) dial `dialHz` from DC: the tones (1200–2300 Hz) and their sidebands —
     *  ★★ wide (Northwood 4610 12-04 11:22, ~40 dB over the floor: the dashes' periodicity still 0.47 at −300…+500 Hz and
     *  0.62 at 3.3–3.8 kHz — the strong fax's own skirts; 0.02–0.06 at −1000…−300 and 3.8–4.5 kHz). */
    static constexpr double kBandLo = -1000.0, kBandHi = 3800.0;
    /** …and the tones themselves (SSTV's VIS 1100 / sync 1200 … white 2300, WEFAX 1500–2300 and their FM sidebands). */
    static constexpr double kToneLo = 1100.0, kToneHi = 2500.0;
    void signalBandUsb(double dialHz, bool lsb = false) {
        if (lsb) { setSignalBand(dialHz - kBandHi, dialHz - kBandLo); setToneBand(dialHz - kToneHi, dialHz - kToneLo); }
        else { setSignalBand(dialHz + kBandLo, dialHz + kBandHi); setToneBand(dialHz + kToneLo, dialHz + kToneHi); }
    }
    /** Forget everything (a retune: the radar, if any, is re-found). */
    void reset() {
        rate_ = 0; state_ = enabled_ ? Idle : Off; written_ = 0;
        xr_.clear(); xi_.clear(); tr_.clear(); ti_.clear(); yr_.clear(); yi_.clear();
        fwd_.reset(); inv_.reset(); fa_.clear(); fb_.clear();
        mix_ = 0; hits_ = misses_ = 0; noGain_ = 0; nextCheck_ = 0; refusedP_ = 0; refusedAt_ = 0;
        info_ = Info();
    }

    /** One block of IQ at `rate`, IN PLACE. Returns true when the block was changed (engaged, or ramping). When it returns
     *  false the block was not written at all. */
    bool process(cf32* x, int n, double rate) {
        if (!enabled_ || n <= 0 || !(rate > 0)) return false;
        if (rate != rate_) configure_(rate);
        if (centred_) return processCentred_(x, n, nullptr);
        bool changed = false;
        int done = 0;
        while (done < n) {
            const bool comb = combOn_();
            int c = std::min(n - done, kMaxChunk);
            if (comb) c = std::min(c, combChunk_);
            if (comb) changed |= runComb_(x + done, c);
            else if (state_ == Idle) standby_(x + done, c);    // ★ STANDING BY: the block is only read (zero copy)
            else writeX_(x + done, c);                         // acquiring: the full-rate history for the confirming check
            done += c;
            written_ += (uint64_t)c;
            if (written_ >= nextCheck_) check_();
        }
        return changed;
    }

    /** ★★★ b101 THE PICTURE IS CLEANED, NEVER THE CONTROL SIGNALS (Northwood GYA 8040 12-04 14:12: two charts saved as one —
     *  engaged on a real 40 Hz radar over the chart boundary, the canceller took part of the 300 Hz start tone, the 450 Hz
     *  stop tone and the phasing with it; they are periodic themselves). As process(), and `raw` (n samples, the caller's)
     *  receives the SAME instants UNCANCELLED — the input delayed by latencySamples(), exactly as the output is — for the
     *  detectors that must not read the cleaned copy (radiofax.h processControl). Returns true when this block had anything
     *  taken off (x then differs from raw); false: x and raw are the same samples (standing by, confirming, off). */
    bool processRaw(cf32* x, int n, double rate, cf32* raw) {
        if (!raw) return process(x, n, rate) && centredTook_();
        if (!enabled_ || n <= 0 || !(rate > 0)) { if (n > 0) std::memcpy(raw, x, sizeof(cf32) * (size_t)n); return false; }
        if (rate != rate_) configure_(rate);
        if (centred_) { processCentred_(x, n, raw); return tookOff_; }
        std::memcpy(raw, x, sizeof(cf32) * (size_t)n);   // causal: no delay — the raw is the input as it came
        return process(x, n, rate);
    }

    struct Info {
        State state = Off;
        double periodSamples = 0, hz = 0;   ///< the period found (0 = none yet)
        double rho = 0, contrast = 0;       ///< the last check: |R(P)| and its excess over the median lag
        double env = 0;                     ///< …and the POWER's correlation at P (mean removed): a radar's pulses
        double out = -1;                    ///< …and |R(P)| of the bins outside the signal's band (−1: not measured)
        double tonesDb = NAN;               ///< what the shadow takes off the picture's tones at the engage decision (dB; NaN: none)
        int refused = 0;                    ///< finds refused by the tones test (a periodic neighbour beside the picture)
        double lastP = 0;                   ///< the period the last full-rate check measured (samples; 0 = none)
        double phase = 0;                   ///< φ, rad per period
        double shadowDb = 0;                ///< what the subtraction takes off the IQ's whole power (out of sample)
        double radarDb = 0;                 ///< the periodic power before / after (dB, positive = removed)
        double gainMag = 0;
        int checks = 0;
    };
    Info info() const { Info i = info_; i.state = state_; return i; }
    bool engaged() const { return state_ == Engaged; }
    /** The note for the status strip (Stuart 12-04: "Auto Interference Removal Active · radar 40 Hz −16 dB"): while engaged
     *  "radar 40 Hz −16 dB"; while a find is being confirmed "radar detected — locking…"; standing by "". */
    std::string note() const {
        // ★★ 12-13 only once a full-rate check has confirmed the find and the template runs (not acq_): a standby find that the
        //    full-rate check throws out again every few seconds — a weak radar under a strong fax — no longer blinks the strip
        //    to "locking…" and back (Boston 6340.5 live 04:19, Stuart: "locking…" for good, never engaging)
        if (state_ == Candidate) return acq_ ? std::string() : "radar detected \xE2\x80\x94 locking\xE2\x80\xA6";
        if (state_ != Engaged || !(info_.hz > 0)) return std::string();
        char b[96];
        const double hz = info_.hz;
        const int db = (int)std::lround(std::min(40.0, std::max(0.0, info_.radarDb)));
        if (hz >= 9.95) std::snprintf(b, sizeof b, "radar %.0f Hz \xE2\x88\x92%d dB", hz, db);
        else std::snprintf(b, sizeof b, "radar %.1f Hz \xE2\x88\x92%d dB", hz, db);
        return b;
    }

private:
    // ── set-up ──
    void configure_(double rate) {
        rate_ = rate;
        lmin_ = std::max(8, (int)std::ceil(rate / kMaxHz));
        lmax_ = (int)std::floor(rate / kMinHz);
        win_ = (int)std::lround(rate * kWinSec);
        if (lmax_ > win_ / 2) lmax_ = win_ / 2;
        delay_ = centred_ ? (int)std::lround(kCentreSec * rate) : 0;
        dlN_ = 1; while (dlN_ < delay_ + kMaxChunk + 1) dlN_ <<= 1;
        if (centred_) dl_.assign((size_t)dlN_, cf32(0, 0)); else dl_.clear();
        fftN_ = 1; while (fftN_ < win_ + std::max(lmax_, win_ / 2) + 2) fftN_ <<= 1;   // linear (no wrap) out to the refinement's lags
        int need = std::max(win_ + 16, 2 * (lmax_ + kTaps) + kMaxChunk + 64);
        if (centred_) need = std::max(need, 2 * delay_ + 2 * kCTaps + 2 * kMaxChunk + 64);
        ringN_ = 1; while (ringN_ < need) ringN_ <<= 1;
        xr_.assign((size_t)ringN_ * 2, 0.0f); xi_.assign((size_t)ringN_ * 2, 0.0f);
        tr_.clear(); ti_.clear(); yr_.clear(); yi_.clear();
        written_ = 0; state_ = Idle; mix_ = 0; hits_ = misses_ = 0; acq_ = false; engagedAt_ = releasedAt_ = 0;
        // the standby detector: a boxcar average of dD_ samples (≥ kCoarseRate), 0.6 s of it, every kIdleEverySec
        dD_ = std::max(1, (int)std::floor(rate / kCoarseRate));
        const double rd = rate / dD_;
        dWin_ = (int)std::lround(kWinSec * rd);
        dLmin_ = std::max(2, (int)std::ceil(rd / kMaxHz)); dLmax_ = std::min(dWin_ / 2, (int)std::floor(rd / kMinHz));
        dFft_ = 1; while (dFft_ < dWin_ + dLmax_ + 2) dFft_ <<= 1;
        dRing_.assign((size_t)dWin_, cf32(0, 0)); dPos_ = 0; dCount_ = 0; dAcc_ = std::complex<double>(0, 0); dIn_ = 0;
        dfwd_.reset(); dinv_.reset();
        nextCheck_ = (uint64_t)std::lround(kWinSec * rate) + (uint64_t)dD_;   // the first check once a window is in
        info_ = Info();
    }
    // ── the ring: each sample at i and i + N, so any span of ≤ N reads contiguously ──
    void ringPut_(std::vector<float>& r, std::vector<float>& im, const float* sr, const float* si, int c) { ringPutAt_(r, im, sr, si, c, written_); }
    void ringPutAt_(std::vector<float>& r, std::vector<float>& im, const float* sr, const float* si, int c, uint64_t at) {
        int w = (int)(at & (uint64_t)(ringN_ - 1));
        int a = std::min(c, ringN_ - w);
        std::memcpy(&r[(size_t)w], sr, sizeof(float) * (size_t)a);              std::memcpy(&im[(size_t)w], si, sizeof(float) * (size_t)a);
        std::memcpy(&r[(size_t)w + ringN_], sr, sizeof(float) * (size_t)a);     std::memcpy(&im[(size_t)w + ringN_], si, sizeof(float) * (size_t)a);
        if (a < c) {
            const int b = c - a;
            std::memcpy(&r[0], sr + a, sizeof(float) * (size_t)b);              std::memcpy(&im[0], si + a, sizeof(float) * (size_t)b);
            std::memcpy(&r[(size_t)ringN_], sr + a, sizeof(float) * (size_t)b); std::memcpy(&im[(size_t)ringN_], si + a, sizeof(float) * (size_t)b);
        }
    }
    bool combOn_() const { return (state_ == Candidate && !acq_) || state_ == Engaged || mix_ > 0; }
    /** STANDING BY: the only per-sample work — a running sum, one complex value kept every dD_ samples. */
    void standby_(const cf32* x, int c) {
        const float* f = reinterpret_cast<const float*>(x);
        float ar = (float)dAcc_.real(), ai = (float)dAcc_.imag();
        int k = dIn_, i = 0;
        while (i < c) {   // whole runs up to the next kept value: a plain sum, no per-sample test
            const int run = std::min(c - i, dD_ - k);
            for (int j = 0; j < run; ++j) { ar += f[2 * (i + j)]; ai += f[2 * (i + j) + 1]; }
            i += run; k += run;
            if (k == dD_) { dRing_[(size_t)dPos_] = cf32(ar, ai); if (++dPos_ == dWin_) dPos_ = 0; ++dCount_; ar = ai = 0; k = 0; }
        }
        dAcc_ = std::complex<double>(ar, ai); dIn_ = k;
    }
    /** The standby check: the decimated window's complex autocorrelation (small FFTs), a peak with contrast at a radar's
     *  repetition rate wakes the full-rate check. A boxcar keeps any periodicity (at a fractional decimated lag). */
    bool coarse_() {
        if (dCount_ < (uint64_t)dWin_) return false;
        if (!dfwd_) { dfwd_.reset(new vibedsp::ComplexFFT(dFft_)); dinv_.reset(new vibedsp::ComplexFFT(dFft_, true)); }
        fa_.assign((size_t)dFft_, cf32(0, 0)); fb_.resize((size_t)dFft_);
        for (int i = 0; i < dWin_; ++i) fa_[(size_t)i] = dRing_[(size_t)((dPos_ + i) % dWin_)];
        dfwd_->forward(fa_.data(), fb_.data());
        for (auto& v : fb_) v = cf32(std::norm(v), 0.0f);
        dinv_->forward(fb_.data(), fa_.data());
        const double r0 = fa_[0].real();
        if (!(r0 > 0)) return false;
        med_.clear(); double best = 0;
        for (int L = dLmin_; L <= dLmax_; ++L) {
            const double v = std::abs(fa_[(size_t)L]) / (r0 * (double)(dWin_ - L) / dWin_);
            med_.push_back((float)v); best = std::max(best, v);
        }
        if (med_.empty()) return false;
        std::nth_element(med_.begin(), med_.begin() + med_.size() / 2, med_.end());
        info_.rho = best; info_.contrast = best - med_[med_.size() / 2];
        // the full-rate FFT buffers are not needed while standing by
        // (★ the wake stays on the complex periodicity alone: the envelope and outside-the-signal tests below cost nothing
        //  while standing by, and a wake on a fax's dashed rule costs one 0.6 s confirming window, then back to standby)
        return best >= kCoarseRho && info_.contrast >= kCoarseContrast;
    }
    void writeX_(const cf32* x, int c) {
        sr_.resize((size_t)c); si_.resize((size_t)c);
        pcsimd::split(x, sr_.data(), si_.data(), c);
        ringPut_(xr_, xi_, sr_.data(), si_.data(), c);
    }

    // ── the fractional delay for the period P = pint_ + mu ──
    void designDelay_(double P) {
        pint_ = (int)std::floor(P);
        double mu = P - pint_;
        // a whole-sample read while the mean age (1/(1−α) periods) is ≤ 0.1 rad out at the tap's edge (3.2 kHz)
        const double snap = rate_ > 0 ? 0.1 * rate_ / (2.0 * M_PI * 3200.0) * (1.0 - kAlpha) : 1e-4;
        if (mu < snap) mu = 0;
        if (mu > 1 - snap) { mu = 0; pint_ += 1; }
        if (mu == 0) { taps_ = 1; half_ = 0; h_.assign(1, 1.0f); }
        else {
            taps_ = kTaps; half_ = kTaps / 2;
            h_.assign((size_t)taps_, 0.0f);
            double s = 0; std::vector<double> hd((size_t)taps_);
            for (int k = 0; k < taps_; ++k) {
                // memory index base + k = n − pint − half + k ↔ offset from the wanted instant n − P: (half − k) − mu … negated
                const double t = mu - (double)(half_ - k);          // distance (samples) of tap k from the wanted instant
                const double sinc = std::fabs(t) < 1e-9 ? 1.0 : std::sin(M_PI * t) / (M_PI * t);
                const double u = t / (half_ + 1.0);                  // Blackman over ±(half+1)
                const double w = std::fabs(u) >= 1 ? 0.0 : 0.42 + 0.5 * std::cos(M_PI * u) + 0.08 * std::cos(2 * M_PI * u);
                hd[(size_t)k] = sinc * w; s += hd[(size_t)k];
            }
            for (int k = 0; k < taps_; ++k) h_[(size_t)k] = (float)(hd[(size_t)k] / s);
        }
        // the longest chunk whose reads are all of samples already in the ring
        combChunk_ = std::max(1, std::min(kMaxChunk, pint_ - half_ - 1));
        period_ = P;
    }
    /** out[i] = Σ_k h[k]·buf[base + i + k], i < c, for two split streams at once — four outputs a step. */
    void interp_(const float* ar, const float* ai, const float* br, const float* bi, int c, float* oar, float* oai, float* obr, float* obi) const {
        using namespace pcsimd;
        const float* h = h_.data();
        const int K = taps_;
        int i = 0;
        for (; i + 4 <= c; i += 4) {
            V a0 = set1(0), a1 = set1(0), b0 = set1(0), b1 = set1(0);
            for (int k = 0; k < K; ++k) {
                const V hk = set1(h[k]);
                a0 = mla(a0, hk, ld(ar + i + k)); a1 = mla(a1, hk, ld(ai + i + k));
                b0 = mla(b0, hk, ld(br + i + k)); b1 = mla(b1, hk, ld(bi + i + k));
            }
            st(oar + i, a0); st(oai + i, a1); st(obr + i, b0); st(obi + i, b1);
        }
        for (; i < c; ++i) {
            float a0 = 0, a1 = 0, b0 = 0, b1 = 0;
            for (int k = 0; k < K; ++k) { a0 += h[k] * ar[i + k]; a1 += h[k] * ai[i + k]; b0 += h[k] * br[i + k]; b1 += h[k] * bi[i + k]; }
            oar[i] = a0; oai[i] = a1; obr[i] = b0; obi[i] = b1;
        }
    }

    // ── one chunk with the comb running (c ≤ combChunk_) ──
    bool runComb_(cf32* x, int c) {
        using namespace pcsimd;
        const size_t cc = (size_t)c;
        sr_.resize(cc); si_.resize(cc); xdr_.resize(cc); xdi_.resize(cc); tdr_.resize(cc); tdi_.resize(cc);
        tnr_.resize(cc); tni_.resize(cc); yr2_.resize(cc); yi2_.resize(cc);
        pcsimd::split(x, sr_.data(), si_.data(), c);
        const int base = (int)((written_ + (uint64_t)ringN_ * 4 - (uint64_t)pint_ - (uint64_t)half_) & (uint64_t)(ringN_ - 1));
        interp_(&xr_[(size_t)base], &xi_[(size_t)base], &tr_[(size_t)base], &ti_[(size_t)base], c,
                xdr_.data(), xdi_.data(), tdr_.data(), tdi_.data());
        // template, output and the block's sums
        const float a = kAlpha, b = 1.0f - kAlpha;
        const float rr = (float)std::cos(phi_), ri = (float)std::sin(phi_);
        const float gr = (float)g_.real(), gi = (float)g_.imag();
        const float m0 = (float)mix_;
        const double mTarget = state_ == Engaged ? 1.0 : 0.0;
        const double step = (double)c / (kRampSec * rate_);
        const double m1d = mTarget > mix_ ? std::min(mTarget, mix_ + step) : std::max(mTarget, mix_ - step);
        const float m1 = (float)m1d;
        const bool write = m0 > 0 || m1 > 0;
        V sNr = set1(0), sNi = set1(0), sD = set1(0), sIn = set1(0), sOut = set1(0);
        const V A = set1(a), B = set1(b), RR = set1(rr), RI = set1(ri), GR = set1(gr), GI = set1(gi);
        int i = 0;
        for (; i + 4 <= c; i += 4) {
            const V ur = add(mul(A, ld(&tdr_[(size_t)i])), mul(B, ld(&xdr_[(size_t)i])));
            const V ui = add(mul(A, ld(&tdi_[(size_t)i])), mul(B, ld(&xdi_[(size_t)i])));
            const V tr = sub(mul(RR, ur), mul(RI, ui)), ti = add(mul(RR, ui), mul(RI, ur));
            st(&tnr_[(size_t)i], tr); st(&tni_[(size_t)i], ti);
            const V xr = ld(&sr_[(size_t)i]), xi = ld(&si_[(size_t)i]);
            // g·t, and the residual with the gain from before this block (out of sample)
            const V gtr = sub(mul(GR, tr), mul(GI, ti)), gti = add(mul(GR, ti), mul(GI, tr));
            const V er = sub(xr, gtr), ei = sub(xi, gti);
            sNr = add(sNr, add(mul(xr, tr), mul(xi, ti)));   // x·conj(t)
            sNi = add(sNi, sub(mul(xi, tr), mul(xr, ti)));
            sD = add(sD, add(mul(tr, tr), mul(ti, ti)));
            sIn = add(sIn, add(mul(xr, xr), mul(xi, xi)));
            sOut = add(sOut, add(mul(er, er), mul(ei, ei)));
            st(&yr2_[(size_t)i], er); st(&yi2_[(size_t)i], ei);   // the shadow residual (what full engagement leaves)
            if (write) {   // the output, into td (read above at this index, not needed again)
                float mm[4];
                for (int k = 0; k < 4; ++k) mm[k] = m0 + (m1 - m0) * (float)(i + k + 1) / (float)c;
                const V M = ld(mm);
                st(&tdr_[(size_t)i], sub(xr, mul(M, gtr))); st(&tdi_[(size_t)i], sub(xi, mul(M, gti)));
            }
        }
        double nr = hsum(sNr), ni = hsum(sNi), den = hsum(sD), pin = hsum(sIn), pout = hsum(sOut);
        for (; i < c; ++i) {
            const float ur = a * tdr_[(size_t)i] + b * xdr_[(size_t)i], ui = a * tdi_[(size_t)i] + b * xdi_[(size_t)i];
            const float tr = rr * ur - ri * ui, ti = rr * ui + ri * ur;
            tnr_[(size_t)i] = tr; tni_[(size_t)i] = ti;
            const float xr = sr_[(size_t)i], xi = si_[(size_t)i];
            const float gtr = gr * tr - gi * ti, gti = gr * ti + gi * tr;
            const float er = xr - gtr, ei = xi - gti;
            nr += xr * tr + xi * ti; ni += xi * tr - xr * ti; den += tr * tr + ti * ti;
            pin += xr * xr + xi * xi; pout += er * er + ei * ei;
            yr2_[(size_t)i] = er; yi2_[(size_t)i] = ei;
            if (write) { const float M = m0 + (m1 - m0) * (float)(i + 1) / (float)c; tdr_[(size_t)i] = xr - M * gtr; tdi_[(size_t)i] = xi - M * gti; }
        }
        ringPut_(xr_, xi_, sr_.data(), si_.data(), c);
        ringPut_(tr_, ti_, tnr_.data(), tni_.data(), c);
        ringPut_(yr_, yi_, yr2_.data(), yi2_.data(), c);
        mix_ = m1d;
        if (write) pcsimd::join(tdr_.data(), tdi_.data(), x, c);
        // the LS gain (exponential memory of kGainPeriods), φ's loop, and the shadow's power figures (≈ 1 s)
        const double bg = std::exp(-(double)c / (kGainPeriods * period_));
        gn_ = bg * gn_ + std::complex<double>(nr, ni); gd_ = bg * gd_ + den;
        if (gd_ > 1e-30) g_ = gn_ / gd_;
        if (std::abs(g_) > 1e-9) {
            const double eps = std::arg(g_) * (1.0 - kAlpha);   // ≈ the φ error per period
            phi_ += 0.3 * eps * std::min(1.0, (double)c / period_);
            if (phi_ > M_PI) phi_ -= 2 * M_PI; else if (phi_ < -M_PI) phi_ += 2 * M_PI;
        }
        const double bp = std::exp(-(double)c / (1.0 * rate_));
        pinE_ = bp * pinE_ + pin; poutE_ = bp * poutE_ + pout;
        if (mix_ <= 0 && state_ == Idle) dropComb_();
        return write;
    }
    void setPeriod_(double P) { if (centred_) designCentred_(P); else designDelay_(P); }
    void startComb_(double P, double phi) {
        if (!centred_) { tr_.assign((size_t)ringN_ * 2, 0.0f); ti_.assign((size_t)ringN_ * 2, 0.0f); }
        gfn_ = 0; gpn_ = 0;
        yr_ = xr_; yi_ = xi_;   // the shadow residual's history: the input (nothing taken off yet)
        setPeriod_(P);
        phi_ = phi; g_ = 0; gn_ = 0; gd_ = 0; pinE_ = poutE_ = 0; noGain_ = 0;
    }
    void dropComb_() { tr_.clear(); ti_.clear(); yr_.clear(); yi_.clear(); tr_.shrink_to_fit(); ti_.shrink_to_fit(); yr_.shrink_to_fit(); yi_.shrink_to_fit(); }

    // ── the CENTRED template ──
    /** The neighbours' taps for the period P: W periods either side, each a whole-sample read when P is (near enough) a
     *  whole number of samples, else a kCTaps windowed-sinc read; offsets relative to the output instant, future first. */
    void designCentred_(double P) {
        period_ = P;
        cW_ = std::max(1, std::min(kCentreW, (int)std::floor((delay_ - kCTaps / 2 - 2) / P)));
        const double Pr = std::round(P);
        // whole-sample reads while the farthest neighbour is ≤ 0.1 rad out at the tap's edge (3.2 kHz): 0.06 sample at 12 kS/s
        cWhole_ = std::fabs(P - Pr) * cW_ < 0.1 * rate_ / (2.0 * M_PI * 3200.0);
        cOff_.clear(); cH_.clear(); cJ_.clear();
        for (int side = 0; side < 2; ++side)        // 0 = the future (+jP), 1 = the past (−jP)
            for (int j = 1; j <= cW_; ++j) {
                const double pos = (side == 0 ? 1.0 : -1.0) * j * (cWhole_ ? Pr : P);
                if (cWhole_) { cOff_.push_back((int)std::lround(pos)); cH_.push_back(1.0f); cJ_.push_back(side == 0 ? j : -j); continue; }
                const int fl = (int)std::floor(pos); const double mu = pos - fl;
                double s = 0; float h[kCTaps]; double hd[kCTaps];
                for (int k = 0; k < kCTaps; ++k) {
                    const int off = fl - kCTaps / 2 + 1 + k;      // taps fl−3 … fl+4 round the instant fl + mu
                    const double t = (double)off - pos;
                    const double sinc = std::fabs(t) < 1e-9 ? 1.0 : std::sin(M_PI * t) / (M_PI * t);
                    const double u = t / (kCTaps / 2 + 1.0);
                    const double w = std::fabs(u) >= 1 ? 0.0 : 0.42 + 0.5 * std::cos(M_PI * u) + 0.08 * std::cos(2 * M_PI * u);
                    hd[k] = sinc * w; s += hd[k];
                }
                for (int k = 0; k < kCTaps; ++k) { h[k] = (float)(hd[k] / s); cOff_.push_back(fl - kCTaps / 2 + 1 + k); cH_.push_back(h[k]); cJ_.push_back(side == 0 ? j : -j); }
                (void)mu;
            }
        cNf_ = (int)cOff_.size() / 2;
        cCr_.resize(cOff_.size()); cCi_.resize(cOff_.size());
    }
    /** The taps' complex weights for φ now: neighbour j turned back by j·φ, all of them averaged. */
    void weightsCentred_() {
        const double inv = 1.0 / (2.0 * cW_);
        for (size_t t = 0; t < cOff_.size(); ++t) {
            const double a = -cJ_[t] * phi_;
            cCr_[t] = (float)(cH_[t] * inv * std::cos(a)); cCi_[t] = (float)(cH_[t] * inv * std::sin(a));
        }
    }
    /** Centred: the chunk goes into the ring, and the output is the sample delay_ older — copied (bit-identical) or with
     *  the template taken off. */
    bool centredTook_() const { return !centred_ || tookOff_; }
    bool processCentred_(cf32* x, int n, cf32* raw) {
        int done = 0;
        tookOff_ = false;
        while (done < n) {
            const int c = std::min(n - done, kMaxChunk);
            const bool standby = state_ == Idle && mix_ <= 0;
            if (standby) standby_(x + done, c);
            else writeX_(x + done, c);                         // the full-rate split history: only while finding / removing
            const int64_t m0 = (int64_t)written_ - delay_;     // the output's first instant
            const bool comb = !standby && combOn_() && !cOff_.empty() && m0 - (int64_t)std::ceil(cW_ * period_) - kCTaps >= 0;
            // ★★ STANDING BY (Pi 2 12-04: 0.14 % of a core with the split ring written and read back): the delay line is a
            //    plain ring of the samples as they came — one copy in, one copy out, nothing split or doubled
            delayLine_(x + done, c, comb);
            written_ += (uint64_t)c;
            if (comb) tookOff_ |= runCentred_(x + done, c, (uint64_t)m0, raw ? raw + done : nullptr);
            else if (raw) std::memcpy(raw + done, x + done, sizeof(cf32) * (size_t)c);   // the delayed input, as x now holds
            done += c;
            if (written_ >= nextCheck_) check_();
        }
        return true;   // ★ the block always holds the (delayed) output in centred mode
    }
    /** The delay line: `x` goes in at written_, and (unless the comb writes the output itself) out comes the sample delay_
     *  older — zeros until the line has filled. Two memcpys (each in at most two pieces round the ring). */
    void delayLine_(cf32* x, int c, bool combWrites) {
        const uint64_t w = written_, M = (uint64_t)(dlN_ - 1);
        if (!combWrites) {   // out first: what comes out is delay_ (> kMaxChunk) older, never what goes in now
            tmp_.resize((size_t)c);
            for (int i = 0; i < c; ) {
                const int64_t m = (int64_t)(w + (uint64_t)i) - delay_;
                if (m < 0) { const int z = (int)std::min<int64_t>(c - i, -m); for (int k = 0; k < z; ++k) tmp_[(size_t)(i + k)] = cf32(0, 0); i += z; continue; }
                const int b = (int)((uint64_t)m & M), run = std::min(c - i, dlN_ - b);
                std::memcpy(&tmp_[(size_t)i], &dl_[(size_t)b], sizeof(cf32) * (size_t)run); i += run;
            }
        }
        for (int i = 0; i < c; ) {
            const int b = (int)((w + (uint64_t)i) & M), run = std::min(c - i, dlN_ - b);
            std::memcpy(&dl_[(size_t)b], x + i, sizeof(cf32) * (size_t)run); i += run;
        }
        if (!combWrites) std::memcpy(x, tmp_.data(), sizeof(cf32) * (size_t)c);
    }
    bool runCentred_(cf32* x, int c, uint64_t m0, cf32* raw = nullptr) {
        using namespace pcsimd;
        const size_t cc = (size_t)c;
        tnr_.resize(cc); tni_.resize(cc); xdr_.resize(cc); xdi_.resize(cc); yr2_.resize(cc); yi2_.resize(cc); tdr_.resize(cc); tdi_.resize(cc);
        weightsCentred_();
        const int N = ringN_;
        const int nt = (int)cOff_.size();
        // the future half into (tnr, tni), the past half into (xdr, xdi)
        for (int half = 0; half < 2; ++half) {
            float* orr = half == 0 ? tnr_.data() : xdr_.data();
            float* oii = half == 0 ? tni_.data() : xdi_.data();
            const int t0 = half == 0 ? 0 : cNf_, t1 = half == 0 ? cNf_ : nt;
            int i = 0;
            for (; i + 4 <= c; i += 4) {
                V ar = set1(0), ai = set1(0);
                for (int t = t0; t < t1; ++t) {
                    const size_t b = (size_t)((m0 + (uint64_t)(int64_t)cOff_[(size_t)t] + (uint64_t)i) & (uint64_t)(N - 1));
                    const V xr = ld(&xr_[b]), xi = ld(&xi_[b]), cr = set1(cCr_[(size_t)t]), ci = set1(cCi_[(size_t)t]);
                    ar = add(ar, sub(mul(cr, xr), mul(ci, xi)));
                    ai = add(ai, add(mul(cr, xi), mul(ci, xr)));
                }
                st(orr + i, ar); st(oii + i, ai);
            }
            for (; i < c; ++i) {
                float ar = 0, ai = 0;
                for (int t = t0; t < t1; ++t) {
                    const size_t b = (size_t)((m0 + (uint64_t)(int64_t)cOff_[(size_t)t] + (uint64_t)i) & (uint64_t)(N - 1));
                    const float xr = xr_[b], xi = xi_[b], cr = cCr_[(size_t)t], ci = cCi_[(size_t)t];
                    ar += cr * xr - ci * xi; ai += cr * xi + ci * xr;
                }
                orr[i] = ar; oii[i] = ai;
            }
        }
        const size_t b0 = (size_t)(m0 & (uint64_t)(N - 1));
        const float* sxr = &xr_[b0]; const float* sxi = &xi_[b0];   // the output instants' own samples (contiguous: doubled ring)
        const float gr = (float)g_.real(), gi = (float)g_.imag();
        const float m0f = (float)mix_;
        const double mTarget = state_ == Engaged ? 1.0 : 0.0;
        const double step = (double)c / (kRampSec * rate_);
        const double m1d = mTarget > mix_ ? std::min(mTarget, mix_ + step) : std::max(mTarget, mix_ - step);
        const float m1 = (float)m1d;
        const bool write = m0f > 0 || m1 > 0;
        V sNr = set1(0), sNi = set1(0), sD = set1(0), sIn = set1(0), sOut = set1(0), sFr = set1(0), sFi = set1(0), sPr = set1(0), sPi = set1(0);
        const V GR = set1(gr), GI = set1(gi);
        int i = 0;
        for (; i + 4 <= c; i += 4) {
            const V fr = ld(&tnr_[(size_t)i]), fi = ld(&tni_[(size_t)i]), pr = ld(&xdr_[(size_t)i]), pi = ld(&xdi_[(size_t)i]);
            const V tr = add(fr, pr), ti = add(fi, pi);
            const V xr = ld(sxr + i), xi = ld(sxi + i);
            const V gtr = sub(mul(GR, tr), mul(GI, ti)), gti = add(mul(GR, ti), mul(GI, tr));
            const V er = sub(xr, gtr), ei = sub(xi, gti);
            sNr = add(sNr, add(mul(xr, tr), mul(xi, ti))); sNi = add(sNi, sub(mul(xi, tr), mul(xr, ti)));
            sFr = add(sFr, add(mul(xr, fr), mul(xi, fi))); sFi = add(sFi, sub(mul(xi, fr), mul(xr, fi)));
            sPr = add(sPr, add(mul(xr, pr), mul(xi, pi))); sPi = add(sPi, sub(mul(xi, pr), mul(xr, pi)));
            sD = add(sD, add(mul(tr, tr), mul(ti, ti)));
            sIn = add(sIn, add(mul(xr, xr), mul(xi, xi)));
            sOut = add(sOut, add(mul(er, er), mul(ei, ei)));
            st(&yr2_[(size_t)i], er); st(&yi2_[(size_t)i], ei);
            if (write) {
                float mm[4];
                for (int k = 0; k < 4; ++k) mm[k] = m0f + (m1 - m0f) * (float)(i + k + 1) / (float)c;
                const V M = ld(mm);
                st(&tdr_[(size_t)i], sub(xr, mul(M, gtr))); st(&tdi_[(size_t)i], sub(xi, mul(M, gti)));
            }
        }
        double nr = hsum(sNr), ni = hsum(sNi), den = hsum(sD), pin = hsum(sIn), pout = hsum(sOut);
        double fnr = hsum(sFr), fni = hsum(sFi), pnr = hsum(sPr), pni = hsum(sPi);
        for (; i < c; ++i) {
            const float fr = tnr_[(size_t)i], fi = tni_[(size_t)i], pr = xdr_[(size_t)i], pi = xdi_[(size_t)i];
            const float tr = fr + pr, ti = fi + pi, xr = sxr[i], xi = sxi[i];
            const float gtr = gr * tr - gi * ti, gti = gr * ti + gi * tr, er = xr - gtr, ei = xi - gti;
            nr += xr * tr + xi * ti; ni += xi * tr - xr * ti;
            fnr += xr * fr + xi * fi; fni += xi * fr - xr * fi; pnr += xr * pr + xi * pi; pni += xi * pr - xr * pi;
            den += tr * tr + ti * ti; pin += xr * xr + xi * xi; pout += er * er + ei * ei;
            yr2_[(size_t)i] = er; yi2_[(size_t)i] = ei;
            if (write) { const float M = m0f + (m1 - m0f) * (float)(i + 1) / (float)c; tdr_[(size_t)i] = xr - M * gtr; tdi_[(size_t)i] = xi - M * gti; }
        }
        ringPutAt_(yr_, yi_, yr2_.data(), yi2_.data(), c, m0);   // the shadow residual at the output's instants
        mix_ = m1d;
        if (write) pcsimd::join(tdr_.data(), tdi_.data(), x, c);
        else pcsimd::join(sxr, sxi, x, c);                        // bit-identical (delayed) while nothing is taken off
        if (raw) { if (write) pcsimd::join(sxr, sxi, raw, c); else std::memcpy(raw, x, sizeof(cf32) * (size_t)c); }
        const double bg = std::exp(-(double)c / (kGainPeriods * period_));
        gn_ = bg * gn_ + std::complex<double>(nr, ni); gd_ = bg * gd_ + den;
        gfn_ = bg * gfn_ + std::complex<double>(fnr, fni); gpn_ = bg * gpn_ + std::complex<double>(pnr, pni);
        if (gd_ > 1e-30) g_ = gn_ / gd_;
        // φ's loop: a φ error ε turns the future half by +j̄ε and the past by −j̄ε (j̄ = (W+1)/2), so ⟨x,F⟩·conj⟨x,P⟩ turns
        // by −(W+1)ε — the symmetric template's gain alone cannot see it
        if (std::abs(gfn_) > 1e-20 && std::abs(gpn_) > 1e-20) {
            const double eps = -std::arg(gfn_ * std::conj(gpn_)) / (cW_ + 1.0);
            phi_ += 0.3 * eps * std::min(1.0, (double)c / period_);
            if (phi_ > M_PI) phi_ -= 2 * M_PI; else if (phi_ < -M_PI) phi_ += 2 * M_PI;
        }
        const double bp = std::exp(-(double)c / (1.0 * rate_));
        pinE_ = bp * pinE_ + pin; poutE_ = bp * poutE_ + pout;
        if (mix_ <= 0 && state_ == Idle) dropComb_();
        return write;
    }

    // ── detection ──
    struct Found { bool ok = false, fast = false, precise = true; double P = 0, rho = 0, contrast = 0, phase = 0, env = 0, out = -1; };
    /** The complex autocorrelation r[L] = Σ x[n+L]·conj(x[n]) of the last win_ samples, by FFT (zero-padded: linear). */
    void autocorr_() {
        if (!fwd_) { fwd_.reset(new vibedsp::ComplexFFT(fftN_)); inv_.reset(new vibedsp::ComplexFFT(fftN_, true)); }
        fa_.assign((size_t)fftN_, cf32(0, 0)); fb_.resize((size_t)fftN_);
        const int s = (int)((written_ - (uint64_t)win_) & (uint64_t)(ringN_ - 1));
        for (int i = 0; i < win_; ++i) fa_[(size_t)i] = cf32(xr_[(size_t)(s + i)], xi_[(size_t)(s + i)]);
        fwd_->forward(fa_.data(), fb_.data());
        for (auto& v : fb_) v = cf32(std::norm(v), 0.0f);
        inv_->forward(fb_.data(), fa_.data());   // fa_[L] = N·Σ x[n+L]·conj(x[n]) (unnormalised inverse)
    }
    /** r at a fractional lag (windowed-sinc interpolation of the integer lags — the correlation is band-limited). */
    cf32 rAt_(double tau) const {
        const int l0 = (int)std::floor(tau);
        std::complex<double> acc = 0;
        for (int j = -7; j <= 8; ++j) {
            const int L = l0 + j;
            if (L < 0 || L >= fftN_) continue;
            const double t = tau - L;
            const double sinc = std::fabs(t) < 1e-9 ? 1.0 : std::sin(M_PI * t) / (M_PI * t);
            const double u = t / 9.0;
            const double w = std::fabs(u) >= 1 ? 0.0 : 0.42 + 0.5 * std::cos(M_PI * u) + 0.08 * std::cos(2 * M_PI * u);
            acc += std::complex<double>(fa_[(size_t)L]) * (sinc * w);
        }
        return cf32((float)acc.real(), (float)acc.imag());
    }
    /** The fractional lag of the |r| peak within [lo, hi] (golden section — the peak is one lobe there). */
    double peakIn_(double lo, double hi) const {
        const double gr = 0.6180339887;
        double a = lo, b = hi, c = b - gr * (b - a), d = a + gr * (b - a);
        double fc = std::abs(rAt_(c)), fd = std::abs(rAt_(d));
        for (int it = 0; it < 28; ++it) {
            if (fc > fd) { b = d; d = c; fd = fc; c = b - gr * (b - a); fc = std::abs(rAt_(c)); }
            else { a = c; c = d; fc = fd; d = a + gr * (b - a); fd = std::abs(rAt_(d)); }
        }
        return 0.5 * (a + b);
    }
    Found detect_() {
        Found f;
        autocorr_();
        const double r0 = fa_[0].real();
        if (!(r0 > 0)) return f;
        rho_.resize((size_t)(lmax_ + 2));
        for (int L = 1; L <= lmax_ + 1; ++L)
            rho_[(size_t)L] = (float)(std::abs(fa_[(size_t)L]) / (r0 * (double)(win_ - L) / win_));
        int best = lmin_;
        for (int L = lmin_; L <= lmax_; ++L) if (rho_[(size_t)L] > rho_[(size_t)best]) best = L;
        const float top = rho_[(size_t)best];
        // the FUNDAMENTAL: the shortest lag that is a local peak nearly as high as the best (2P, 3P … are peaks too)
        // (on real IQ the decoder's own signal can make 2P score a little above P — Boston 12-03 — so a sub-multiple of the
        //  best lag that is a clear peak in its own right is taken: the shortest k with best/k a local peak ≥ 0.5·top)
        int P0 = best;
        for (int k = best / lmin_; k >= 2; --k) {
            const int c = (int)std::lround((double)best / k);
            int L = c;
            for (int d = -2; d <= 2; ++d) if (c + d >= lmin_ && c + d <= lmax_ && rho_[(size_t)(c + d)] > rho_[(size_t)L]) L = c + d;
            if (L >= lmin_ && rho_[(size_t)L] >= 0.5f * top && rho_[(size_t)L] >= rho_[(size_t)(L - 1)] && rho_[(size_t)L] >= rho_[(size_t)(L + 1)]) { P0 = L; break; }
        }
        // the median lag (a carrier is high everywhere; a period is a peak)
        med_.assign(rho_.begin() + lmin_, rho_.begin() + lmax_ + 1);
        std::nth_element(med_.begin(), med_.begin() + med_.size() / 2, med_.end());
        const double med = med_[med_.size() / 2];
        f.rho = rho_[(size_t)P0]; f.contrast = f.rho - med;
        // ★★ A PEAK ON THE SEARCH RANGE'S EDGE IS NO PERIOD (Northwood 12-04: a 100.0 Hz "radar" at exactly rate/kMaxHz —
        //    something on the fax repeating at 100 Hz or faster — engaged and released five times over a clean chart and
        //    cost it). The period must be a true local peak strictly inside the range.
        if (P0 <= lmin_ + 1 || P0 >= lmax_ - 1 || !(rho_[(size_t)P0] > rho_[(size_t)(P0 - 1)] && rho_[(size_t)P0] > rho_[(size_t)(P0 + 1)])) f.fast = true;
        // ★★★ NOT A RADAR IF IT REPEATS FASTER THAN kMaxHz (Northwood 12-04: the WEFAX START TONE — black / white at 300 Hz,
        //     every 40 samples at 12 kS/s — is periodic at every multiple of its cycle, so it read as a 100 Hz "radar" and
        //     was taken off; the stop tone, 450 Hz, the same). A signal that is just as periodic at a sub-multiple of P
        //     below the searched range is a tone or a keyed pattern, never an OTH radar's sweep: left alone.
        //     (Lags inside the zero-lag lobe — every band-limited signal is like itself a few samples on — do not count:
        //     only a LOCAL PEAK beyond where |R| first falls under 0.3.)
        int lobe = 1;
        while (lobe < lmin_ && rho_[(size_t)lobe] >= 0.3f) ++lobe;
        for (int k = 2; P0 / k > lobe + 1; ++k) {
            const int c = (int)std::lround((double)P0 / k);
            if (c >= lmin_) continue;
            for (int L = std::max(lobe + 1, c - 2); L <= std::min(lmin_ - 1, c + 2); ++L)
                if (rho_[(size_t)L] >= 0.5f * f.rho && rho_[(size_t)L] >= rho_[(size_t)(L - 1)] && rho_[(size_t)L] >= rho_[(size_t)(L + 1)]) { f.fast = true; break; }
            if (f.fast) break;
        }
        // refine: fractional at P, then at 2P, 4P … as far as the window allows — the error divides by k
        double P = peakIn_(P0 - 1.0, P0 + 1.0);
        const cf32 r1 = rAt_(P);
        f.phase = std::arg(r1);
        const double lagRef = 0.5 * win_;   // half the window still overlaps (the FFT is long enough: fftN_ ≥ 1.5·win_)
        int last = 1;
        for (int k = 2; ; k = std::min(2 * k, (int)((lagRef - 2) / P))) {
            if (k <= last || k * P + 2 > lagRef) break;
            const double c = k * P;
            const double tk = peakIn_(c - 1.5, c + 1.5);
            const double rk = std::abs(rAt_(tk)) / (r0 * (double)(win_ - tk) / win_);
            if (rk < 0.5 * f.rho) break;   // too little coherence that far: stay with what we have
            P = tk / k; last = k;
        }
        f.P = P;
        f.env = envAt_(P);
        f.out = outsideAt_(P);
        f.ok = true;
        return f;
    }
    /** |R(τ)| of the bins OUTSIDE the signal's band, normalised by their power: Σ |X_k|²·e^{j2πf_kτ/rate} over k outside
     *  [bandLo_, bandHi_] — the window's spectrum fb_ (|X|², left by autocorr_) read once more, at the fractional lag τ.
     *  −1 when no band is set. */
    double outsideAt_(double tau) const {
        if (!(bandHi_ > bandLo_) || fb_.size() != (size_t)fftN_) return -1;
        const int N = fftN_;
        const double df = rate_ / N;
        // e^{j2πkτ/N}, stepped by a rotation (renormalised every 1024 bins)
        const std::complex<double> step = std::polar(1.0, 2.0 * M_PI * tau / N);
        std::complex<double> w = 1.0, acc = 0.0; double p = 0;
        for (int k = 0; k < N; ++k) {
            if ((k & 1023) == 0) w = std::polar(1.0, 2.0 * M_PI * tau * k / N);
            const double fk = (k < N / 2 ? k : k - N) * df;
            if (fk < bandLo_ || fk > bandHi_) { const double s = fb_[(size_t)k].real(); acc += s * w; p += s; }
            w *= step;
        }
        if (!(p > 0)) return 0;
        return std::abs(acc) / (p * (double)(win_ - tau) / win_);
    }
    /** ★★★ WHAT THE SHADOW TAKES OFF THE PICTURE'S TONES (dB, positive = lower): the last win_ samples of the input and of
     *  the shadow residual (yr_, at the output's instants — as periodicShare_ reads them), each Hann-windowed and
     *  transformed, their power summed over the bins in [toneLo_, toneHi_]. NaN when no tones band is set or there is no
     *  shadow yet. Uses fa_ / fb_ (scratch by now) and fwd_; only at the engage decision (a few times a candidate). */
    double tonesShadowDb_() {
        if (!(toneHi_ > toneLo_) || yr_.empty() || written_ < (uint64_t)(win_ + delay_)) return NAN;
        if (!fwd_) { fwd_.reset(new vibedsp::ComplexFFT(fftN_)); inv_.reset(new vibedsp::ComplexFFT(fftN_, true)); }
        const int s = (int)((written_ - (uint64_t)delay_ - (uint64_t)win_) & (uint64_t)(ringN_ - 1));
        const double df = rate_ / fftN_;
        auto bandPower = [&](const std::vector<float>& r, const std::vector<float>& im) {
            fa_.assign((size_t)fftN_, cf32(0, 0)); fb_.resize((size_t)fftN_);
            for (int i = 0; i < win_; ++i) {
                const float w = (float)(0.5 - 0.5 * std::cos(2.0 * M_PI * (i + 0.5) / win_));
                fa_[(size_t)i] = cf32(r[(size_t)(s + i)] * w, im[(size_t)(s + i)] * w);
            }
            fwd_->forward(fa_.data(), fb_.data());
            double p = 0;
            for (int k = 0; k < fftN_; ++k) {
                const double fk = (k < fftN_ / 2 ? k : k - fftN_) * df;
                if (fk >= toneLo_ && fk <= toneHi_) p += std::norm(fb_[(size_t)k]);
            }
            return p;
        };
        const double pin = bandPower(xr_, xi_), pout = bandPower(yr_, yi_);
        if (!(pin > 0) || !(pout > 0)) return NAN;
        return 10.0 * std::log10(pin / pout);
    }
    /** r[L] = Σ x[n+L]·conj(x[n]) over the newest win_ samples (n < win_ − L), four lanes wide; into fa_[L]. */
    void lagInto_(int L) {
        const int s = (int)((written_ - (uint64_t)win_) & (uint64_t)(ringN_ - 1));
        double re = 0, im = 0;
        corr_(&xr_[(size_t)s], &xi_[(size_t)s], win_, L, re, im);
        fa_[(size_t)L] = cf32((float)re, (float)im);
    }
    /** Σ v[n+L]·conj(v[n]), n < len − L, on split arrays — four lanes, float within 1024, double across. */
    static void corr_(const float* ar, const float* ai, int len, int L, double& re, double& im) {
        using namespace pcsimd;
        const int n = len - L;
        re = 0; im = 0;
        for (int b0 = 0; b0 < n; b0 += 1024) {   // float lanes over 1024, double across: no loss on a long window
            const int b1 = std::min(n, b0 + 1024);
            V vr = set1(0), vi = set1(0);
            int i = b0;
            for (; i + 4 <= b1; i += 4) {
                const V xr = ld(ar + i + L), xi = ld(ai + i + L), yr = ld(ar + i), yi = ld(ai + i);
                vr = add(vr, add(mul(xr, yr), mul(xi, yi)));
                vi = add(vi, sub(mul(xi, yr), mul(xr, yi)));
            }
            float er = 0, ei = 0;
            for (; i < b1; ++i) { er += ar[i + L] * ar[i] + ai[i + L] * ai[i]; ei += ai[i + L] * ar[i] - ar[i + L] * ai[i]; }
            re += (double)hsum(vr) + er; im += (double)hsum(vi) + ei;
        }
    }
    /** The POWER's normalised correlation, mean removed: max over the lags lo … hi of Σ ẽ[n+L]·ẽ[n] / (Σ ẽ² · (len−L)/len),
     *  ẽ = e − mean(e) (signed: a pulse train is positively correlated with itself one period on). e is overwritten. */
    double envCorr_(float* e, int len, int lo, int hi) {
        if (len < 8) return 0;
        double m = 0; for (int i = 0; i < len; ++i) m += e[i];
        const float mf = (float)(m / len);
        for (int i = 0; i < len; ++i) e[i] -= mf;
        zero_.assign((size_t)len, 0.0f);
        double v0 = 0, q = 0; corr_(e, zero_.data(), len, 0, v0, q);
        if (!(v0 > 0)) return 0;
        double best = -1;
        for (int L = std::max(1, lo); L <= std::min(len / 2, hi); ++L) {
            double a = 0; corr_(e, zero_.data(), len, L, a, q);
            best = std::max(best, a / (v0 * (double)(len - L) / len));
        }
        return std::max(0.0, best);
    }
    /** The full-rate POWER |x|² of the last win_ samples, its correlation round the period P (±1 sample). */
    double envAt_(double P) {
        const int s = (int)((written_ - (uint64_t)win_) & (uint64_t)(ringN_ - 1));
        env_.resize((size_t)win_);
        const float* a = &xr_[(size_t)s]; const float* b = &xi_[(size_t)s];
        for (int i = 0; i < win_; ++i) env_[(size_t)i] = a[i] * a[i] + b[i] * b[i];
        return envCorr_(env_.data(), win_, (int)std::floor(P) - 1, (int)std::ceil(P) + 1);
    }
    /** ENGAGED: the known period re-measured from the lags round P and round the farthest k·P in the window (the sinc
     *  interpolation reads ±8 lags), and its contrast against four lags that are no multiple of it. */
    Found track_() {
        Found f;
        const int need = (int)std::ceil(0.5 * win_) + 12;
        if ((int)fa_.size() < need) fa_.resize((size_t)need);
        std::fill(fa_.begin(), fa_.end(), cf32(0, 0));
        lagInto_(0);
        const double r0 = fa_[0].real();
        if (!(r0 > 0)) return f;
        auto rhoAt = [&](int L) { lagInto_(L); return std::abs(fa_[(size_t)L]) / (r0 * (double)(win_ - L) / win_); };
        const int p0 = (int)std::lround(period_);
        for (int L = std::max(1, p0 - 10); L <= p0 + 10; ++L) lagInto_(L);
        double P = peakIn_(period_ - 1.0, period_ + 1.0);
        f.rho = std::abs(rAt_(P)) / (r0 * (double)(win_ - P) / win_);
        f.phase = std::arg(rAt_(P));
        // ★★ 12-13 the k·P search is round k × the period ALREADY FOLLOWED, not k × this check's own first guess (Boston 6340.5
        //    12-13 02:58, a radar much less coherent sweep to sweep, |R| 0.4–0.6): the ±1 peak often sat at its edge — 299.2–299.4
        //    for a period of exactly 300 — k × that missed the true k·P peak by 7–9 samples, the refinement was skipped, and the
        //    bad guess was followed or restarted the template, which then took next to nothing off until "not helping"
        //    released it. Only a refined figure (f.precise) moves the period now; an unrefined one still counts for the hold.
        const int k = std::max(1, (int)((0.5 * win_ - 12) / period_));
        f.precise = false;
        if (k >= 2) {
            const int c = (int)std::lround(k * period_);
            for (int L = c - 10; L <= c + 10; ++L) lagInto_(L);
            const double tk = peakIn_(k * period_ - 1.5, k * period_ + 1.5);
            const double rk = std::abs(rAt_(tk)) / (r0 * (double)(win_ - tk) / win_);
            if (rk >= 0.5 * f.rho) { P = tk / k; f.precise = true; }
        }
        double base = 0; int nb = 0;
        for (double q : { 0.37, 0.63, 1.41, 1.59 }) { const int L = (int)std::lround(q * period_); if (L > 12 && L < need - 12) { base += rhoAt(L); ++nb; } }
        f.contrast = f.rho - (nb ? base / nb : 0.0);
        f.P = P; f.env = envAt_(P); f.ok = true;
        return f;
    }
    /** The coherent (periodic) share of a stream's last win_ samples at the period: max |Σ v[n]·conj(v[n−L])| / Σ |v|² over
     *  the whole lags round P — measured the same way on the input and on the output. */
    double periodicShare_(const std::vector<float>& r, const std::vector<float>& im, double& power) const {
        // centred: the residual exists up to the output's instant, delay_ behind the newest input — both measured there
        const int s = (int)((written_ - (uint64_t)delay_ - (uint64_t)win_) & (uint64_t)(ringN_ - 1));
        double best = 0, p = 0, q = 0;
        corr_(&r[(size_t)s], &im[(size_t)s], win_, 0, p, q);
        for (int L = (int)std::floor(period_) - 1; L <= (int)std::ceil(period_) + 1; ++L) {
            if (L <= 0 || L >= win_) continue;
            double a = 0, bq = 0;
            corr_(&r[(size_t)s], &im[(size_t)s], win_, L, a, bq);
            best = std::max(best, std::sqrt(a * a + bq * bq));
        }
        power = p;
        return p > 0 ? best / (p * (double)(win_ - period_) / win_) : 0.0;
    }
    void check_() {
        const double every = state_ == Candidate ? kCandEverySec : state_ == Engaged ? kEngEverySec : kIdleEverySec;
        nextCheck_ = written_ + (uint64_t)std::lround(every * rate_);
        if (hold_) return;
        if (state_ == Idle) {
            info_.checks++;
            if (coarse_()) {   // ★ something periodic: fill a fresh full-rate window, then confirm it there
                state_ = Candidate; acq_ = true; hits_ = 0; misses_ = 0; dCount_ = 0; dPos_ = 0;
                nextCheck_ = written_ + (uint64_t)win_ + (uint64_t)delay_;
                fwd_.reset(); inv_.reset();
            }
            return;
        }
        if (written_ < (uint64_t)win_) return;
        // ★★ ENGAGED: the period is known — only the lags round P and k·P are measured, directly (no FFT; Pi 2 12-04: the
        //    full search every 2 s was over half of the engaged cost)
        Found f = state_ == Engaged && period_ > 0 ? track_() : detect_();
        info_.checks++;
        info_.rho = f.rho; info_.contrast = f.contrast; info_.env = f.env; info_.out = f.out; info_.lastP = f.ok ? f.P : 0;
        const bool comb = state_ == Candidate || state_ == Engaged;
        // a multiple of the period we already follow is the same radar (belt and braces beside detect_'s sub-multiple rule)
        if (f.ok && comb && period_ > 0) {
            const double m = std::round(f.P / period_);
            if (m >= 2 && std::fabs(f.P / m - period_) < 0.5) f.P /= m;
        }
        // ★★★ engaging needs the ENVELOPE and (a band set) the periodicity OUTSIDE the signal's band too — content never engages
        if (f.ok && blockRhythm_ > 0 && f.P > 0) {
            const double m = std::round((double)blockRhythm_ / f.P);
            if (m >= 1 && std::fabs(f.P - (double)blockRhythm_ / m) < 0.5) f.fast = true;   // the chain's rhythm (setBlockRhythm)
        }
        // ★★ a period the tones test refused lately is the same neighbour: not a candidate again (no shadow comb running for it)
        if (f.ok && refusedP_ > 0 && (double)(written_ - refusedAt_) < kRefuseSec * rate_ && std::fabs(f.P - refusedP_) < std::max(1.0, 0.002 * refusedP_))
            f.fast = true;
        const bool on = f.ok && !f.fast && f.rho >= kOnRho && f.contrast >= kOnContrast && f.env >= kOnEnv && (f.out < 0 || f.out >= kOnOut);
        const bool hold = f.ok && !f.fast && f.rho >= kOffRho && f.contrast >= kOffContrast && f.env >= kOffEnv;
        // the shadow's figures
        if (comb && pinE_ > 0 && poutE_ > 0) info_.shadowDb = 10.0 * std::log10(pinE_ / poutE_);
        info_.gainMag = std::abs(g_);
        info_.phase = phi_;
        switch (state_) {
            case Idle: break;   // (handled above: the standby check)
            case Candidate:
                if (acq_) {   // the full-rate confirmation of the standby check
                    if (on) { acq_ = false; startComb_(f.P, f.phase); hits_ = 1; misses_ = 0; noteFound_(f); }
                    else if (++misses_ >= 2) { state_ = Idle; acq_ = false; hits_ = 0; releaseFull_(); }
                    break;
                }
                if (on) {
                    if (std::fabs(f.P - period_) > 0.5) { startComb_(f.P, f.phase); hits_ = 1; noteFound_(f); break; }
                    follow_(f.P);
                    ++hits_; misses_ = 0;
                    // ★★ …and not again within kReArmSec of a release (the strip and the gallery bar do not blink)
                    if (hits_ >= kSustain && info_.shadowDb >= kEngageDb && (releasedAt_ == 0 || (double)(written_ - releasedAt_) >= kReArmSec * rate_)) {
                        // ★★★ …and only if it helps WHERE THE PICTURE IS (a periodic neighbour beside the fax: never)
                        info_.tonesDb = tonesShadowDb_();
                        if (!(info_.tonesDb < kEngageTonesDb)) { state_ = Engaged; noGain_ = 0; hurt_ = 0; newP_ = 0; engagedAt_ = written_; }
                        else { state_ = Idle; hits_ = 0; refusedP_ = period_; refusedAt_ = written_; ++info_.refused; }   // standing by again
                    }
                } else if (++misses_ >= 2) { state_ = Idle; hits_ = 0; }
                break;
            case Engaged: {
                // ★★ NO FLAPPING (RX888 12-04, Wiluna VMW 5755.0: 7 engage / release cycles in 40 min, back every 3–60 s on
                //    a radar that dwells and pauses): once engaged it stays at least kMinHoldSec, and leaves only after
                //    kRelease misses in a row (≈ 10 s) — except when the subtraction is actively HURTING (the shadow raises
                //    the IQ's power), which backs it out at once. A radar that pauses costs nothing meanwhile: the LS gain
                //    falls to ~0 within two periods, so the output is the input.
                const bool held = (double)(written_ - engagedAt_) < kMinHoldSec * rate_;
                if (hold) {
                    misses_ = 0;
                    // a new period while engaged: the template starts afresh, the strip stays (no release / re-engage blink)
                    // ★★ 12-13 …only on a REFINED figure, and the same new period on two checks running: one check's stray
                    //    peak no longer throws away a template that is working (Boston 12-13 02:58: 9 restarts in 300 s, each
                    //    several seconds of next to nothing taken off, the last ending in a release). Unrefined: period kept.
                    if (f.precise) {
                        if (std::fabs(f.P - period_) > 0.5) {
                            if (newP_ > 0 && std::fabs(f.P - newP_) < 0.25) { newP_ = 0; startComb_(f.P, f.phase); noteFound_(f); break; }
                            newP_ = f.P;
                        } else { newP_ = 0; follow_(f.P); }
                    }
                } else if (++misses_ >= kRelease && !held) { state_ = Idle; hits_ = 0; releasedAt_ = written_; }
                // ★★ SELF-PROTECT: hurting → out now; merely not helping (kKeepDb) three checks running → out after the hold
                //    — judged only while the radar is THERE (in its pauses the shadow measures nothing: there is nothing to take
                //    off, and the gain has already gone to ~0)
                if (state_ == Engaged) {
                    if (info_.shadowDb < -0.5) { if (++hurt_ >= 2) { state_ = Candidate; hits_ = kSustain - 1; releasedAt_ = written_; } }
                    else hurt_ = 0;
                    if (state_ == Engaged && hold) {
                        if (info_.shadowDb < kKeepDb) { if (++noGain_ >= 3 && !held) { state_ = Candidate; hits_ = kSustain - 1; releasedAt_ = written_; } }
                        else noGain_ = 0;
                    }
                }
                break; }
            default: break;
        }
        // the periodic power before / after, while engaged
        if (state_ == Engaged && !yr_.empty() && written_ >= (uint64_t)(win_ + delay_)) {
            double pi = 0, po = 0;
            const double ri = periodicShare_(xr_, xi_, pi), ro = periodicShare_(yr_, yi_, po);
            const double floorRho = 1.0 / std::sqrt((double)win_);   // the estimate's own noise: no deeper than this
            if (ri > 0 && pi > 0 && po > 0) info_.radarDb = 10.0 * std::log10((ri * pi) / (std::max(ro, floorRho) * po));
        }
        if (state_ == Idle && mix_ <= 0) { dropComb_(); releaseFull_(); }
    }
    /** Standing by again: the full-rate FFTs and their buffers are freed (the standby check has its own small ones). */
    void releaseFull_() { fwd_.reset(); inv_.reset(); }
    /** Slow drift: the period re-measured (within half a sample) is followed, smoothed. */
    void follow_(double P) {
        const double np = period_ + 0.5 * (P - period_);
        if (std::fabs(np - period_) > 1.0 / 512) setPeriod_(np);
        info_.periodSamples = period_; info_.hz = rate_ / period_;
    }
    void noteFound_(const Found& f) { info_.periodSamples = period_; info_.hz = rate_ / period_; (void)f; }

    bool enabled_ = false, centred_ = false, acq_ = false, hold_ = false;
    bool tookOff_ = false;   // ★★★ b101 the last centred block had something taken off (processRaw)
    uint64_t engagedAt_ = 0, releasedAt_ = 0;   // samples: the hold and the re-arm
    int hurt_ = 0;
    double newP_ = 0;   // ★★ 12-13 a new period seen once while engaged (the template restarts on the second)
    std::vector<cf32> dl_, tmp_;   // the centred delay line (interleaved, single) and the out-copy
    int dlN_ = 1;
    // the standby detector
    int dD_ = 1, dWin_ = 0, dLmin_ = 2, dLmax_ = 2, dFft_ = 0, dPos_ = 0, dIn_ = 0;
    uint64_t dCount_ = 0;
    std::complex<double> dAcc_ = 0;
    std::vector<cf32> dRing_;
    std::vector<float> env_, zero_;   // scratch for the power's correlation
    double bandLo_ = 0, bandHi_ = 0;  // the wanted signal's band (Hz from DC; lo >= hi: none)
    double toneLo_ = 0, toneHi_ = 0;  // the picture's tones (Hz from DC; lo >= hi: none)
    double refusedP_ = 0;             // the period the tones test last refused (0 = none) …
    uint64_t refusedAt_ = 0;          // …and when (written_)
    int blockRhythm_ = 0;             // the caller's fixed block length (setBlockRhythm; 0 = none)
    std::unique_ptr<vibedsp::ComplexFFT> dfwd_, dinv_;
    int delay_ = 0;
    // the centred template: W, whole-sample reads?, the taps (offset, real weight, neighbour index) and their complex weights
    int cW_ = 0, cNf_ = 0; bool cWhole_ = true;
    std::vector<int> cOff_, cJ_; std::vector<float> cH_, cCr_, cCi_;
    std::complex<double> gfn_ = 0, gpn_ = 0;
    State state_ = Off;
    double rate_ = 0;
    int lmin_ = 0, lmax_ = 0, win_ = 0, fftN_ = 0, ringN_ = 0;
    uint64_t written_ = 0, nextCheck_ = 0;
    // the rings (split re / im, doubled)
    std::vector<float> xr_, xi_, tr_, ti_, yr_, yi_;
    // the comb
    int pint_ = 0, half_ = 0, taps_ = 1, combChunk_ = 1;
    double period_ = 0, phi_ = 0, mix_ = 0;
    std::vector<float> h_;
    std::complex<double> g_ = 0, gn_ = 0;
    double gd_ = 0, pinE_ = 0, poutE_ = 0;
    int hits_ = 0, misses_ = 0, noGain_ = 0;
    // scratch
    std::vector<float> sr_, si_, xdr_, xdi_, tdr_, tdi_, tnr_, tni_, yr2_, yi2_, rho_, med_;
    std::unique_ptr<vibedsp::ComplexFFT> fwd_, inv_;
    std::vector<cf32> fa_, fb_;
    Info info_;
};

} // namespace vibe
