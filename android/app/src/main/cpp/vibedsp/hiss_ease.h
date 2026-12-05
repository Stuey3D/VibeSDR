// hiss_ease.h — ★★ b101 HISS EASE: an SNR-driven treble ease for listener audio (Stuart's idea, 2026-12-04).
//
// ★★★ WHAT. As a station fades and the AGC lifts it back up, most of what the lift brings up is HISS — a voice's
//     energy sits below ~2 kHz, the receiver's noise is flat. An operator rides the tone control; this does the same:
//     a gentle high shelf whose cut follows the measured SNR (the display SNR the listener sees, SnrPeakMeter), 0 dB on
//     a good signal, down a few dB on a weak one.
//       • VOICE (USB / LSB): corner 2 kHz, cut from 0 dB at kVoice.snrHi down to kVoice.maxCutDb at kVoice.snrLo.
//       • MUSIC (the AM family: AM, SAM, SAM-U/L, AM stereo, DSB, ECSS): Stuart — "as music you want to try and keep as
//         much as you can, plus music tends to have more top end too" — a higher corner (3.3 kHz, so the presence
//         region survives), a smaller cut, only at genuinely poor SNR, slower to move.
//       • NFM VOICE (Stuart 12-04: "NFM Voice only as RAW needs to be accurate for any downstream data decoders"). FM's
//         discriminator noise rises with audio frequency (triangular), so a weak NFM station turns harsh in the treble
//         well before it breaks into clicks. Corner 2 kHz (the Voice filter already stops at 3 kHz), at most 6 dB, from
//         0 dB on a fully quieted signal to the full cut just above the FM threshold — driven by the CHANNEL SNR (the
//         carrier-to-noise in the listener's bandwidth, referred to 12.5 kHz: see kNfmRefBwHz), not the display SNR, whose
//         peak bin sinks as the deviation spreads the carrier. NFM RAW: never (the pipeline gives it no family).
//         Two more data guards for NFM only, FAST (~0.1 s): AFSK (APRS / packet 1200 / 2200 Hz) and short steady tones
//         (DTMF, a 1750 Hz tone burst, sequential paging tones) — see the NFM guard below.
//       • Nothing else (WFM, NFM RAW, CW, and anything that is not the demodulator's audio: DRM, FreeDV, DAB …).
// ★★★ DRIVEN BY SNR, NEVER BY THE AGC GAIN. A weak signal on a quiet band has a high AGC gain and little hiss; a strong
//     one on a noisy band the reverse. The display SNR is already smoothed (~0.75 s readings); this follows it with a
//     ~0.8 s (voice) / 1.2 s (music) time constant, a deadband on the target and a slew limit on the shelf, so it tracks
//     QSB within about a second (Stuart: "fairly reactive") but never flutters on the meter's own noise.
// ★★★ NEVER ON DATA TONES (Stuart 12-04). Bypassed (0 dB, bit-identical) while
//       (a) a decoder runs on this receiver (setHold — the host's call; server-side decoders read IQ, but a listener can
//           have one open on the channel they are hearing), or
//       (b) the passband holds steady tones — SSB and NFM VOICE (music holds notes): one 1024-point FFT
//           every 2048 samples, only while the SNR is near the range the ease acts in, and two tests —
//             (1) a bin standing kPeakDb over its neighbourhood in a 1.5 s average AT THE SAME FREQUENCY for kPersistS
//                 (RTTY / NAVTEX mark and space, PSK, a carrier or heterodyne, FT8's 12.6 s tones);
//             (2) one frequency holding the loudest place in 1–3 kHz for kOccShare of the last 2 s (fax white / black,
//                 SSTV, MFSK) — a voice's formants and a tune's notes move on;
//             NFM adds (3) AFSK and (4) short tones, which answer within ~0.1 s (bursts — see the NFM guard).
//           Conservative toward bypassing: kClearS of clean evidence before the ease may engage, and any verdict
//           releases the shelf and holds it off for kHoldOffS.
// ★★ BIT-IDENTICAL WHEN IT DOES NOTHING. At 0 dB the samples are not touched at all (no filter runs, no state kept), so
//     a clean signal — and every strong AM music station — is exactly today's audio.
// ★ The shelf: RBJ (Audio EQ Cookbook) high shelf, shelf slope S = 1, f0 = the corner (the half-gain point). Coefficients
//   are recomputed only when the gain moves (every kSub samples at most) — trivial on a Pi 2.
// ★ The ADVISORY gain (gainDb / cornerHz) is computed whether or not this object applies it: on a SHARED dial the stream
//   goes out WITHOUT the ease and each listener's client applies it from the per-frame side info (vibe_nr_side.h).
// ★ Self-contained (no vibedsp.h, no FFT library) so every build that has vibedsp gets it for free. Not thread-safe: one
//   object per audio stream; setters from other threads go through the owner's atomics.
#pragma once
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <vector>

namespace vibedsp {

class HissEase {
public:
    enum class Family { Off = 0, Voice = 1, Music = 2, Nfm = 3 };
    struct Curve {
        float snrHi;      ///< display SNR (dB) at and above which the shelf is 0 dB
        float snrLo;      ///< … at and below which it is the full cut
        float maxCutDb;   ///< the deepest cut (positive dB)
        float cornerHz;   ///< RBJ shelf f0 (the half-gain point)
        float tauS;       ///< the SNR follower's time constant
        float slewDbS;    ///< the shelf's slew limit, dB/s (cutting); releasing is 2× faster
        float deadbandDb; ///< the shelf's target moves only when the curve has moved this far (or reaches 0 / the floor) —
                          ///< the meter's own reading-to-reading spread must not make the treble breathe
    };
    // ★★ The curves (calibrated on the display SNR — SnrPeakMeter, 100 Hz RBW — of the
    //    recordings in tools/hiss-ease/replay-all.sh — report.py prints the table). Raised-cosine between snrHi and snrLo.
    //    ★ The AM family's figures are HIGHER, not lower: the display SNR of an AM station is its CARRIER over the floor in
    //      100 Hz, and the programme rides tens of dB below a carrier — the 540 kHz daytime station whose programme is at the
    //      noise reads 23–25 dB; medium SW music (6130 / 6150) reads 31–49 and must be untouched.
    // ★ Voice τ 0.8 s + a 2 dB deadband: on the 6190 recording the shelf moves 0.5 dB/s on average and turns round ~9
    //   times a minute (τ 0.6 s with none: 1.3 dB/s, 34 a minute — the treble breathing with the meter), yet a real fade
    //   is still followed within about a second.
    static constexpr Curve kVoice{ 24.0f, 10.0f, 8.0f, 2000.0f, 0.8f, 8.0f, 2.0f };
    // ★★ (Stuart 12-04 15:00, SAM on a hissy 6095 station reading 33 dB: "maybe needs the SNR level set slightly higher")
    //    27→36 / 21→28: a carrier at 33 dB whose audio is still hissy now gets ~−1.3 dB; only very strong stations (≥ 36)
    //    are untouched. Still at most −3.5 dB, above 3.3 kHz.
#ifdef VIBE_HISS_MUSIC_CURVE   // ★ calibration sweeps only (tool-hiss-replay): -DVIBE_HISS_MUSIC_CURVE="hi,lo,cut,corner,…"
    static constexpr Curve kMusic{ VIBE_HISS_MUSIC_CURVE };
#else
    // ★★★ (Stuart 12-05, Radio Caroline 648 kHz reading a steady 41–42 dB, still hissy with NR at 75 %: "I'd rather have
    //     it start to cut sooner"; of five curves rendered from the same IQ, D "sounds the best … we've been too
    //     conservative") 36→50 / 28→38, max 3.5→5 dB: Caroline now gets −3.9 dB above 3.3 kHz (4.5–7 kHz hiss −3.1 dB,
    //     300 Hz–2 kHz unchanged). Evidence: ~/VibeSDR-test-audio/am-hiss-caroline-648 (sweep/ = base, A–E).
    static constexpr Curve kMusic{ 50.0f, 38.0f, 5.0f, 3300.0f, 1.2f, 3.0f, 1.0f };
#endif
    // ★★ NFM VOICE (b101 12-04): on the CHANNEL SNR referred to 12.5 kHz (= the CNR of a 12.5 kHz channel). Through the real
    //    pipeline (vibeserver/tool-hiss-nfm.cpp — FM-modulated speech, ±2.5 and ±5 kHz deviation): the channel SNR reads the
    //    CNR within 1 dB whatever the deviation, the discriminator's threshold (clicks) is at ~8–10 dB, quieting is
    //    ~CNR + 12 dB above it, and the 2–3 kHz hiss sits ~10 dB over the 300 Hz–1 kHz hiss (the triangle). 0 dB at ≥ 26
    //    (≥ 37 dB of quieting: a full-quieting signal is bit-identical), the full 6 dB at ≤ 12 (just above the threshold).
    //    Same follower, deadband and slew as SSB voice.
    static constexpr Curve kNfm{ 26.0f, 12.0f, 6.0f, 2000.0f, 0.8f, 8.0f, 2.0f };
    static constexpr double kNfmRefBwHz = 12500.0;   ///< the NFM SNR's reference bandwidth (the host: chanSnr + 10·log10(bw / this))
    static constexpr float kClearS = 5.0f;     ///< clean (non-tonal) evidence before the shelf may engage, s — longer
                                               ///< than the guard takes to find a tone (≈ 0.7 s warm-up + kPersistS)
    static constexpr float kHoldOffS = 8.0f;   ///< after a tonal verdict, s
    static constexpr float kGuardMarginDb = 6.0f;   ///< the guard runs below snrHi + this
    static constexpr int   kSub = 64;          ///< gain / coefficient update granularity, samples

    static const Curve* curveOf(Family f) {
        return f == Family::Voice ? &kVoice : f == Family::Music ? &kMusic : f == Family::Nfm ? &kNfm : nullptr;
    }
    /** The steady-state cut (≤ 0 dB) for a display SNR — a pure function (tests, plots). NaN SNR → 0. */
    static float targetDb(Family f, float snrDb) {
        const Curve* c = curveOf(f);
        if (!c || !std::isfinite(snrDb) || snrDb >= c->snrHi) return 0.0f;
        if (snrDb <= c->snrLo) return -c->maxCutDb;
        const float t = (c->snrHi - snrDb) / (c->snrHi - c->snrLo);     // 0 at snrHi … 1 at snrLo
        return -c->maxCutDb * 0.5f * (1.0f - std::cos((float)M_PI * t));
    }
    /** The RBJ high shelf's magnitude (dB) at f — the same filter process() runs (tests, plots, the clients' parity). */
    static float shelfResponseDb(double fs, float cornerHz, float gainDb, double f) {
        double b[3], a[3];
        designShelf(fs, cornerHz, gainDb, b, a);
        const std::complex<double> z1 = std::polar(1.0, -2.0 * M_PI * f / fs), z2 = z1 * z1;
        const std::complex<double> h = (b[0] + b[1] * z1 + b[2] * z2) / (a[0] + a[1] * z1 + a[2] * z2);
        return (float)(20.0 * std::log10(std::abs(h)));
    }
    /** RBJ cookbook high shelf, S = 1; a[0] normalised to 1. */
    static void designShelf(double fs, float cornerHz, float gainDb, double b[3], double a[3]) {
        const double A = std::pow(10.0, gainDb / 40.0);
        const double w0 = 2.0 * M_PI * std::min<double>(cornerHz, 0.45 * fs) / fs;
        const double cw = std::cos(w0), sw = std::sin(w0);
        const double alpha = sw / 2.0 * std::sqrt(2.0);   // S = 1: sqrt((A + 1/A)(1/S − 1) + 2) = √2
        const double sA = 2.0 * std::sqrt(A) * alpha;
        const double b0 = A * ((A + 1) + (A - 1) * cw + sA);
        const double b1 = -2 * A * ((A - 1) + (A + 1) * cw);
        const double b2 = A * ((A + 1) + (A - 1) * cw - sA);
        const double a0 = (A + 1) - (A - 1) * cw + sA;
        const double a1 = 2 * ((A - 1) - (A + 1) * cw);
        const double a2 = (A + 1) - (A - 1) * cw - sA;
        b[0] = b0 / a0; b[1] = b1 / a0; b[2] = b2 / a0; a[0] = 1.0; a[1] = a1 / a0; a[2] = a2 / a0;
    }

    HissEase() { configure(48000.0); }
    /** (Re)build for an audio rate. Resets. */
    void configure(double fs) {
        fs_ = fs > 0 ? fs : 48000.0;
        buildFft_();
        reset();
    }
    double rate() const { return fs_; }
    /** The mode's family. A change resets (a new mode is a new signal). */
    void setFamily(Family f) { if (f != fam_) { fam_ = f; reset(); } }
    Family family() const { return fam_; }
    /** A retune: the shelf back to 0 dB at once, the evidence forgotten. */
    void reset() {
        gDb_ = 0.0f; heldDb_ = 0.0f; snrS_ = NAN; snrIn_ = NAN; appliedDb_ = 0.0f;
        z1_ = z2_ = r1_ = r2_ = 0.0;
        clearS_ = 0.0f; holdS_ = 0.0f; tonal_ = false; tonalWhy_ = 0;
        clearGuard_();
    }
    /** The latest display SNR (dB; NaN = none — the shelf releases). Per block. */
    void setSnrDb(float db) { snrIn_ = db; }
    /** A decoder runs on this receiver: bypassed at once (0 dB, nothing applied while held). */
    void setHold(bool on) { hold_ = on; }
    bool hold() const { return hold_; }

    /** Track n samples and, if `apply`, shape them in place (and `x2`, a second channel — AM stereo — with the same
     *  shelf). The tracker runs either way (the advisory gain); the guard reads `x` only. */
    void process(float* x, int n, bool apply, float* x2 = nullptr) {
        const Curve* c = curveOf(fam_);
        if (!c || n <= 0) {
            if (gDb_ != 0.0f || appliedDb_ != 0.0f) reset();
            return;
        }
        const double dt = (double)n / fs_;
        // 1) the SNR follower (one pole in dB; a NaN reading releases toward "unknown" = 0 dB)
        if (std::isfinite(snrIn_)) {
            if (!std::isfinite(snrS_)) snrS_ = snrIn_;
            else snrS_ += (float)(1.0 - std::exp(-dt / c->tauS)) * (snrIn_ - snrS_);
        } else snrS_ = NAN;
        float want = targetDb(fam_, snrS_);
        // 2) the data-tone guard (voice only), run only while the SNR is near or inside the range the ease acts in — a
        //    margin above it, so a station swinging across snrHi on QSB keeps its evidence
        const bool near = std::isfinite(snrS_) && snrS_ < c->snrHi + kGuardMarginDb;
        const bool guarded = fam_ == Family::Voice || fam_ == Family::Nfm;   // the tone guard: SSB voice and NFM voice
        if (guarded && near && !hold_) detect_(x, n, dt);
        else if (guarded && (avgN_ > 0 || fill_ > 0 || clearS_ > 0.0f || tonal_)) { clearS_ = 0.0f; tonal_ = false; clearGuard_(); }
        if (fam_ == Family::Music) clearS_ = kClearS;   // ★ no tone guard on the AM family (music holds notes; data is SSB)
        if (holdS_ > 0.0f) holdS_ = std::max(0.0f, holdS_ - (float)dt);
        if (hold_ || holdS_ > 0.0f || tonal_ || clearS_ < kClearS) want = 0.0f;
        if (hold_ && gDb_ != 0.0f) gDb_ = 0.0f;   // ★ a decoder: out of the way AT ONCE (it may read this very audio)
        if (snap_) { snap_ = false; gDb_ = 0.0f; heldDb_ = 0.0f; }   // ★ NFM data burst: the same, the frame it is found
        // the deadband: the target steps only on a real move of the curve; 0 (release) and the floor always land
        if (want == 0.0f || want <= -c->maxCutDb + 1e-3f || std::fabs(want - heldDb_) >= c->deadbandDb) heldDb_ = want;
        want = heldDb_;
        // 3) slew, sub-block by sub-block, applying where asked
        const float upPerSub = 2.0f * c->slewDbS * kSub / (float)fs_, dnPerSub = c->slewDbS * kSub / (float)fs_;
        for (int i0 = 0; i0 < n; i0 += kSub) {
            const int m = std::min(kSub, n - i0);
            const float s = (float)m / (float)kSub;
            if (gDb_ < want) gDb_ = std::min(want, gDb_ + upPerSub * s);
            else if (gDb_ > want) gDb_ = std::max(want, gDb_ - dnPerSub * s);
            if (want == 0.0f && gDb_ > -0.02f) gDb_ = 0.0f;   // ★ snap: exactly 0 = exactly bypassed
            if (!apply) continue;
            if (gDb_ == 0.0f) { z1_ = z2_ = r1_ = r2_ = 0.0; appliedDb_ = 0.0f; continue; }   // ★ untouched samples
            if (gDb_ != appliedDb_ || appliedCorner_ != c->cornerHz) {
                double b[3], a[3];
                designShelf(fs_, c->cornerHz, gDb_, b, a);
                b0_ = b[0]; b1_ = b[1]; b2_ = b[2]; a1_ = a[1]; a2_ = a[2];
                appliedDb_ = gDb_; appliedCorner_ = c->cornerHz;
            }
            biquad_(x + i0, m, z1_, z2_);
            if (x2) biquad_(x2 + i0, m, r1_, r2_);
        }
    }

    /** The shelf gain now (≤ 0 dB; 0 = bypassed) — the advisory value too. */
    float gainDb() const { return gDb_; }
    /** The corner of the current family (Hz; 0 = no family). */
    float cornerHz() const { const Curve* c = curveOf(fam_); return c ? c->cornerHz : 0.0f; }
    float smoothedSnrDb() const { return snrS_; }
    /** The data-tone guard's verdict (diagnostics): tonal now / held off / why (1 a steady peak, 2 a tone holding the top). */
    bool tonal() const { return tonal_; }
    bool heldOff() const { return holdS_ > 0.0f; }
    int tonalWhy() const { return tonalWhy_; }   // 1 steady peak · 2 a tone holding the top · 3 AFSK · 4 short tones (NFM)
    float lastPeakDb() const { return lastPeak_; }
    float lastPersistS() const { return lastPersist_; }
    float lastOccupancy() const { return lastOcc_; }
    float lastAfskShare() const { return lastAfsk_; }   ///< the NFM guard's last frame: AFSK share, envelope spread, top-2 share
    float lastEnvCv() const { return lastCv_; }
    float lastTop2() const { return lastTop2_; }

    // The guard's thresholds (public for the tests' documentation).
    static constexpr float kPeakDb = 5.0f;      ///< (1) a bin this far over its neighbourhood (1.5 s average) …
    static constexpr float kPersistS = 2.5f;    ///< … at the same frequency (±1 bin, 47 Hz) this long = a steady tone. Data
                                                ///< tones sit still for seconds (RTTY / NAVTEX / PSK / a carrier / FT8's
                                                ///< 12.6 s); a voice's or a tune's harmonics wander off within a second
    static constexpr float kTestLoHz = 400.0f;  ///< the lowest tone (1) looks for (below: a residual carrier, never data)
    static constexpr float kOccLoHz = 1000.0f, kOccHiHz = 3000.0f;   ///< (2) the band — fax, SSTV, MFSK, most data tones
    static constexpr float kOccRatio = 4.0f;    ///< (2) a frame votes when its loudest bin there is 6 dB over the median …
    static constexpr int   kOccLen = 47;        ///< … over the last 2 s of frames, and
    static constexpr float kOccShare = 0.45f;   ///< … one ±1-bin slot holding this share of them = a tone holding the top
                                                ///< (WEFAX white ≈ 0.5–0.95; voice p99 ≈ 0.3–0.43 on the recordings)
    // ★★ The NFM guard (NFM voice only) — FAST, because NFM data comes in BURSTS: an APRS packet is ~0.3–1 s, a DTMF digit
    //    ~100 ms; (1) and (2) need seconds. Per frame, over 300 Hz–3 kHz of the audio:
    //      (3) AFSK: ≥ kAfskShare of the power within ±150 Hz of 1200 and 2200 Hz (≥ kAfskEach at EACH — a lone whistle
    //          at 1200 Hz is (1)'s business), ≥ kAfskInband in 900–2600 Hz, and a
    //          FLAT envelope (the spread of 2.7 ms RMS readings ≤ kAfskCv of their mean — FSK is constant-amplitude, a
    //          voice is not) — in kAfskFrames frames running (~130 ms: inside an APRS packet's flag preamble);
    //      (4) short tones: the two strongest ±2-bin peaks hold ≥ kToneShare, in the SAME two bins (or one, when the second
    //          is under 15 % of the first: a lone tone) in consecutive frames
    //          (DTMF, a 1750 Hz burst, two-tone paging) — twice inside kToneWinS (one 100 ms digit alone gets only a
    //          ~2 dB tilt, inside any DTMF decoder's twist allowance; a string of them is bypassed).
    //    Calibrated on FM-modulated speech (two synthetic voices and a 60 m QSO off air, ±2.5 / ±5 kHz) at CNR 7–40 dB:
    //    speech held (3) for at most two frames running — once, a whistle in the QSO (AFSK: every frame from the first) —
    //    and (4)'s pairs came ≤ 2 in 20 s, never two within kToneWinS below 26 dB.
    //    A verdict drops the shelf to 0 dB AT ONCE (as a decoder's hold) and holds it off kHoldOffS.
    static constexpr float kAfskShare = 0.45f, kAfskEach = 0.08f, kAfskInband = 0.85f, kAfskCv = 0.15f;
    static constexpr int   kAfskFrames = 3;
    static constexpr float kToneShare = 0.85f, kToneCv = 0.25f, kToneWinS = 2.0f;

private:
    static constexpr int kN = 1024, kHop = 2048;   // one 21 ms frame every 43 ms at 48 kHz
    void biquad_(float* p, int m, double& s1, double& s2) const {
        double z1 = s1, z2 = s2;
        for (int i = 0; i < m; ++i) {           // transposed direct form II
            const double in = p[i];
            const double y = b0_ * in + z1;
            z1 = b1_ * in - a1_ * y + z2;
            z2 = b2_ * in - a2_ * y;
            p[i] = (float)y;
        }
        s1 = std::isfinite(z1) ? z1 : 0.0; s2 = std::isfinite(z2) ? z2 : 0.0;
    }
    void buildFft_() {
        win_.resize(kN); tw_.resize(kN / 2); buf_.assign(kN, 0.0f); fr_.resize(kN);
        for (int i = 0; i < kN; ++i) win_[(size_t)i] = (float)(0.5 - 0.5 * std::cos(2.0 * M_PI * i / kN));
        for (int k = 0; k < kN / 2; ++k) tw_[(size_t)k] = std::polar(1.0f, (float)(-2.0 * M_PI * k / kN));
        const double binHz = fs_ / kN;
        k0_ = std::max(2, (int)std::lround(300.0 / binHz));
        k1_ = std::min(kN / 2 - 8, (int)std::lround(3200.0 / binHz));
        kTest0_ = std::max(k0_ + 6, (int)std::lround(kTestLoHz / binHz));
        kO0_ = std::max(2, (int)std::lround(kOccLoHz / binHz)); kO1_ = std::min(k1_, (int)std::lround(kOccHiHz / binHz));
        avg_.assign((size_t)(k1_ + 8), 0.0f); frameP_.assign((size_t)(k1_ + 8), 0.0f);
        pers_.assign((size_t)(k1_ + 8), 0.0f); persN_.assign((size_t)(k1_ + 8), 0.0f);
        med_.assign((size_t)(kO1_ - kO0_ + 1), 0.0f); vote_.assign((size_t)(k1_ + 8), 0);
        occ_.assign(kOccLen, -1);
        // the NFM guard's bands and envelope window
        auto kb = [&](double hz) { return std::max(1, std::min(k1_ + 7, (int)std::lround(hz / binHz))); };
        kA0_ = kb(300.0); kA1_ = kb(3000.0); kM0_ = kb(1050.0); kM1_ = kb(1350.0); kS0_ = kb(2050.0); kS1_ = kb(2350.0);
        kI0_ = kb(900.0); kI1_ = kb(2600.0);
        envL_ = std::max(8, std::min(kN / 5, (int)std::lround(fs_ * 128.0 / 48000.0)));
        envAt_ = (kN - (envL_ / 2) * 9) / 2;
    }
    void fft_() {   // in-place iterative radix-2 on fr_
        const int n = kN;
        for (int i = 1, j = 0; i < n; ++i) {
            int bit = n >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap(fr_[(size_t)i], fr_[(size_t)j]);
        }
        for (int len = 2; len <= n; len <<= 1) {
            const int step = n / len;
            for (int i = 0; i < n; i += len)
                for (int k = 0; k < len / 2; ++k) {
                    const std::complex<float> u = fr_[(size_t)(i + k)], v = fr_[(size_t)(i + k + len / 2)] * tw_[(size_t)(k * step)];
                    fr_[(size_t)(i + k)] = u + v; fr_[(size_t)(i + k + len / 2)] = u - v;
                }
        }
    }
    /** Feed the guard; updates tonal_ / clearS_ / holdS_. One frame of kN samples every kHop. */
    void detect_(const float* x, int n, double dt) {
        for (int i = 0; i < n; ++i) {
            if (skip_ > 0) { --skip_; continue; }
            buf_[(size_t)fill_++] = x[i];
            if (fill_ < kN) continue;
            fill_ = 0; skip_ = kHop - kN;
            frame_();
        }
        if (!tonal_) clearS_ = std::min(clearS_ + (float)dt, 60.0f);
    }
    void clearGuard_() {
        fill_ = 0; skip_ = 0; avgN_ = 0; occN_ = 0; occPos_ = 0;
        afskRun_ = 0; prevTone_ = false; prevLo_ = prevHi_ = -1; toneAgeS_ = 1e9f; snap_ = false;
        std::fill(avg_.begin(), avg_.end(), 0.0f);
        std::fill(pers_.begin(), pers_.end(), 0.0f);
        std::fill(occ_.begin(), occ_.end(), -1);
    }
    void frame_() {
        for (int i = 0; i < kN; ++i) fr_[(size_t)i] = std::complex<float>(buf_[(size_t)i] * win_[(size_t)i], 0.0f);
        fft_();
        const float a = avgN_ < 8 ? 1.0f / (float)(avgN_ + 1) : 1.0f - std::exp(-(float)(kHop / fs_) / 1.5f);
        for (int k = 0; k < k1_ + 8 && k < kN / 2; ++k) {
            const float p = std::norm(fr_[(size_t)k]) + 1e-20f;
            frameP_[(size_t)k] = p;
            avg_[(size_t)k] += a * (p - avg_[(size_t)k]);
        }
        ++avgN_;
        // (2)'s vote for this frame: the loudest bin of 1–3 kHz, if it stands kOccRatio over that band's median
        int best = -1; float bp = 0.0f;
        { int m = 0;
          for (int k = kO0_; k <= kO1_; ++k) { const float p = frameP_[(size_t)k]; med_[(size_t)m++] = p; if (p > bp) { bp = p; best = k; } }
          std::nth_element(med_.begin(), med_.begin() + m / 2, med_.begin() + m);
          if (!(bp > med_[(size_t)(m / 2)] * kOccRatio)) best = -1; }
        occ_[(size_t)occPos_] = best; occPos_ = (occPos_ + 1) % kOccLen; if (occN_ < kOccLen) ++occN_;
        if (fam_ == Family::Nfm && nfmFrame_()) return;   // ★ the NFM guard's fast verdict (no warm-up: bursts are short)
        if (avgN_ < 16) return;   // ~0.7 s before any verdict (clearS_ cannot reach kClearS sooner anyway)
        // (1) a steady narrow peak: a bin over the mean of its neighbourhood 3–6 bins either side, at the same frequency
        //     (±1 bin) for kPersistS
        float pk = -100.0f, persMax = 0.0f;
        const float fdt = (float)(kHop / fs_);
        for (int k = kTest0_; k <= k1_; ++k) {
            double s = 0.0; int m = 0;
            for (int d = 3; d <= 6; ++d) { s += avg_[(size_t)(k - d)] + avg_[(size_t)(k + d)]; m += 2; }
            const float r = 10.0f * std::log10(avg_[(size_t)k] / (float)(s / m));
            if (r > pk) pk = r;
            persN_[(size_t)k] = r >= kPeakDb
                ? std::max(pers_[(size_t)k], std::max(pers_[(size_t)(k - 1)], pers_[(size_t)(k + 1)])) + fdt : 0.0f;
        }
        for (int k = kTest0_; k <= k1_; ++k) { pers_[(size_t)k] = persN_[(size_t)k]; persMax = std::max(persMax, pers_[(size_t)k]); }
        // (2) a tone holding the top of 1–3 kHz: the most-voted ±1-bin slot's share of the last kOccLen frames
        int vmax = 0;
        if (occN_ >= kOccLen) {
            std::fill(vote_.begin(), vote_.end(), 0);
            for (int i = 0; i < kOccLen; ++i) if (occ_[(size_t)i] >= 0) vote_[(size_t)occ_[(size_t)i]]++;
            for (int k = kO0_; k <= kO1_; ++k) vmax = std::max(vmax, vote_[(size_t)(k - 1)] + vote_[(size_t)k] + vote_[(size_t)(k + 1)]);
        }
        const float occ = (float)vmax / (float)kOccLen;
        lastPeak_ = pk; lastPersist_ = persMax; lastOcc_ = occ;
        const bool narrow = persMax >= kPersistS;
        const bool top = occ >= kOccShare;
        tonalWhy_ = narrow ? 1 : top ? 2 : 0;
        if (narrow || top) { tonal_ = true; holdS_ = kHoldOffS; clearS_ = 0.0f; }
        else tonal_ = false;
    }
    /** (3) AFSK and (4) short tones on the frame in frameP_ / buf_ (NFM voice). True = a verdict (tonal_, held off, the
     *  shelf snapped to 0 dB by process()). */
    bool nfmFrame_() {
        auto band = [&](int a, int b) { double s = 0.0; for (int k = a; k <= b; ++k) s += frameP_[(size_t)k]; return s; };
        const double tot = band(kA0_, kA1_) + 1e-30;
        const double pm = band(kM0_, kM1_) / tot, ps = band(kS0_, kS1_) / tot, afsk = pm + ps, inb = band(kI0_, kI1_) / tot;
        // the envelope: 8 RMS readings of L samples (2.7 ms), hop L/2, from the middle of the frame (raw samples)
        double e[8], mu = 0.0, sd = 0.0;
        for (int j = 0; j < 8; ++j) {
            double a = 0.0;
            for (int i = 0; i < envL_; ++i) { const double v = buf_[(size_t)(envAt_ + j * envL_ / 2 + i)]; a += v * v; }
            e[j] = std::sqrt(a / envL_); mu += e[j];
        }
        mu /= 8.0; for (double v : e) sd += (v - mu) * (v - mu);
        const double cv = std::sqrt(sd / 8.0) / (mu + 1e-20);
        // the two strongest ±2-bin peaks of 300 Hz–3 kHz
        double shr[2] = { 0.0, 0.0 }; int pb[2] = { -1, -1 };
        for (int r = 0; r < 2; ++r) {
            int b = -1; float bp = -1.0f;
            for (int k = kA0_; k <= kA1_; ++k) {
                if (r == 1 && std::abs(k - pb[0]) <= 2) continue;
                if (frameP_[(size_t)k] > bp) { bp = frameP_[(size_t)k]; b = k; }
            }
            pb[r] = b;
            for (int d = -2; d <= 2; ++d) if (r == 0 || std::abs(b + d - pb[0]) > 2) shr[r] += frameP_[(size_t)(b + d)];
        }
        const double top2 = (shr[0] + shr[1]) / tot;
        if (shr[1] < 0.15 * shr[0]) pb[1] = pb[0];   // ★ ONE tone (a 1750 Hz burst): the second "peak" is only noise
        const int lo = std::min(pb[0], pb[1]), hi = std::max(pb[0], pb[1]);
        lastAfsk_ = (float)afsk; lastCv_ = (float)cv; lastTop2_ = (float)top2;
        // (3)
        afskRun_ = (afsk >= kAfskShare && std::min(pm, ps) >= kAfskEach && inb >= kAfskInband && cv <= kAfskCv) ? afskRun_ + 1 : 0;
        // (4)
        const bool toneNow = top2 >= kToneShare && cv <= kToneCv;
        const bool pair = toneNow && prevTone_ && lo == prevLo_ && hi == prevHi_;
        prevTone_ = toneNow; prevLo_ = lo; prevHi_ = hi;
        const float fdt = (float)(kHop / fs_);
        toneAgeS_ += fdt;
        bool tones = false;
        if (pair) { tones = toneAgeS_ <= kToneWinS; toneAgeS_ = 0.0f; }
        if (afskRun_ >= kAfskFrames || tones) {
            tonalWhy_ = afskRun_ >= kAfskFrames ? 3 : 4;
            tonal_ = true; holdS_ = kHoldOffS; clearS_ = 0.0f; snap_ = true;
            return true;
        }
        return false;
    }

    double fs_ = 48000.0;
    Family fam_ = Family::Off;
    bool hold_ = false;
    float snrIn_ = NAN, snrS_ = NAN, gDb_ = 0.0f, heldDb_ = 0.0f, appliedDb_ = 0.0f, appliedCorner_ = 0.0f;
    double b0_ = 1, b1_ = 0, b2_ = 0, a1_ = 0, a2_ = 0, z1_ = 0, z2_ = 0, r1_ = 0, r2_ = 0;
    // the guard
    float clearS_ = 0.0f, holdS_ = 0.0f; bool tonal_ = false; int tonalWhy_ = 0;
    float lastPeak_ = NAN, lastPersist_ = 0.0f, lastOcc_ = 0.0f;
    int fill_ = 0, skip_ = 0, avgN_ = 0, occN_ = 0, occPos_ = 0;
    int k0_ = 0, k1_ = 0, kTest0_ = 0, kO0_ = 0, kO1_ = 0;
    // the NFM guard
    int kA0_ = 0, kA1_ = 0, kM0_ = 0, kM1_ = 0, kS0_ = 0, kS1_ = 0, kI0_ = 0, kI1_ = 0, envL_ = 128, envAt_ = 0;
    int afskRun_ = 0, prevLo_ = -1, prevHi_ = -1; bool prevTone_ = false, snap_ = false; float toneAgeS_ = 1e9f;
    float lastAfsk_ = 0.0f, lastCv_ = 0.0f, lastTop2_ = 0.0f;
    std::vector<float> win_, buf_, avg_, frameP_, pers_, persN_, med_;
    std::vector<int> occ_, vote_;
    std::vector<std::complex<float>> tw_, fr_;
};

/** ★★ b101 THE SHELF ALONE, at a gain someone else decided — a shared dial's listener (the server's FxStream; the web,
 *  Android and iOS clients carry ports of exactly this) applying the per-frame shelf from the side info (vibe_nr_side.h
 *  v2). Coefficients follow each call's gain (the server's slew keeps a 20 ms step ≤ 0.2 dB); at 0 dB the samples are
 *  not touched and the state is cleared, as in HissEase. */
class HissShelf {
public:
    void reset() { s1_ = s2_ = r1_ = r2_ = 0.0; dB_ = 0.0f; }
    void apply(float* x, int n, double fs, float gainDb, float cornerHz, float* x2 = nullptr) {
        if (!(gainDb < 0.0f) || !(cornerHz > 0.0f) || n <= 0) { reset(); return; }
        if (gainDb != dB_ || cornerHz != hz_ || fs != fs_) {
            double b[3], a[3];
            HissEase::designShelf(fs, cornerHz, gainDb, b, a);
            b0_ = b[0]; b1_ = b[1]; b2_ = b[2]; a1_ = a[1]; a2_ = a[2]; dB_ = gainDb; hz_ = cornerHz; fs_ = fs;
        }
        run_(x, n, s1_, s2_);
        if (x2) run_(x2, n, r1_, r2_);
    }
private:
    void run_(float* p, int m, double& s1, double& s2) const {
        double z1 = s1, z2 = s2;
        for (int i = 0; i < m; ++i) {
            const double in = p[i], y = b0_ * in + z1;
            z1 = b1_ * in - a1_ * y + z2;
            z2 = b2_ * in - a2_ * y;
            p[i] = (float)y;
        }
        s1 = std::isfinite(z1) ? z1 : 0.0; s2 = std::isfinite(z2) ? z2 : 0.0;
    }
    double b0_ = 1, b1_ = 0, b2_ = 0, a1_ = 0, a2_ = 0, s1_ = 0, s2_ = 0, r1_ = 0, r2_ = 0, fs_ = 0;
    float dB_ = 0.0f, hz_ = 0.0f;
};

}  // namespace vibedsp
