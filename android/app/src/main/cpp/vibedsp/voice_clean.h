// voice_clean.h — VibeSDR's own NOISE REDUCTION and AUDIO NOISE BLANKER for demodulated voice.
//
// ★★★ ONE CORE, EVERY CALLER. The iOS app (UberSDR audio, through the C API below and libvibelocalsdr_ios.a), the
//     Android app (the same, through vibe_voice_clean_jni.cpp) and VibeServer's per-listener / per-VFO "Noise
//     reduction" (local_sdr_shim.cpp) all run THIS code. Written 2026-12-02 from the published literature only
//     (clean-room; see docs/v12/CLEAN-NR.md for the design, the sources and the measurements).
//
// ★★ VoiceNR — short-time spectral noise reduction:
//      • STFT, √Hann analysis + synthesis, 50 % overlap (perfect reconstruction), frame ≈ 21 ms at any rate.
//      • Noise PSD: the unbiased MMSE / speech-presence-probability tracker of Gerkmann & Hendriks, "Unbiased
//        MMSE-based noise power estimation with low complexity and low tracking delay", IEEE TASLP 20(4), 2012, with a
//        minimum-statistics floor after R. Martin, "Noise power spectral density estimation based on optimal smoothing
//        and minimum statistics", IEEE TSAP 9(5), 2001 — so a noise floor that JUMPS is followed.
//      • Gain: the MMSE log-spectral-amplitude estimator of Ephraim & Malah, IEEE TASSP 33(2), 1985, with the
//        decision-directed a-priori SNR (TASSP 32(6), 1984), a lower bound on it (Cappé, IEEE TSAP 2(2), 1994) and a
//        gain floor.
//      • Strength 0..1.4 BEHAVES LIKE VIBESERVER'S PREVIOUS NR (measured from its output, never its code): the same
//        noise removed between words and under speech at every slider position (0 = untouched … 1.4 ≈ −10 dB).
//      • Automatic music protection: steady, prominent spectral lines (held notes) keep their level — one slider for
//        voice and music, no switch; speech is unaffected.
//      • Fixed latency = one frame (latency()); process() is IN PLACE, same count out as in, zero-primed.
//
// ★★ AudioImpulseBlanker — impulse (click / crash / power-line buzz) removal on demodulated audio:
//      • Detection on the linear-prediction residual against a robust running scale (Vaseghi & Rayner, "Detection
//        and suppression of impulsive noise in speech communication systems", IEE Proc. I 137(1), 1990): an impulse
//        is unpredictable from the voice that precedes it, so it stands out of the residual even inside speech.
//      • …AND far above the signal's running level, AND isolated: its peak 3× anything 3–8 ms either side of it (a
//        glottal pulse or a plosive is as brief and unpredictable, but the voice puts another like it nearby).
//      • A run longer than 6 ms is NOT an impulse (it is the signal) and is left alone — fails safe, never mutes.
//      • Repair by autoregressive interpolation: forward prediction from before the gap, backward prediction from
//        after it, raised-cosine cross-fade (after Janssen, Veldhuis & Vries, IEEE TASSP 34(2), 1986, and Vaseghi
//        & Rayner 1990) — no hole, no step, so no new click.
//      • Fixed look-ahead latency ≈ 20 ms (latency()).
//
// ★★ SIMD in every hot loop — NEON (armv7 + aarch64), SSE2 (x86-64 / i386 with -msse2), scalar fallback
//    (VIBE_FORCE_SCALAR builds it anywhere) — via simd_internal.h's switches. The special functions the gain rule
//    needs (exp, log, the exponential integral E1) are polynomial / rational approximations evaluated four bins at
//    a time — no per-bin libm call. The FFT is PFFFT (vectorised, BSD, vendored).
// ★ Not thread-safe: one object per audio stream, called from one thread at a time. No allocation after configure().
#pragma once
#include <cstdint>
#include <cmath>

#ifdef __cplusplus
namespace vibedsp {

class VoiceNR {
public:
    explicit VoiceNR(int sampleRate = 48000);
    ~VoiceNR();
    VoiceNR(const VoiceNR&) = delete;
    VoiceNR& operator=(const VoiceNR&) = delete;

    /** (Re)build for a sample rate (8 k .. 192 k). Resets state. */
    void configure(int sampleRate);
    /** 0 .. 2.0 (clamped): 0 = untouched, 0.5 ≈ 5.5 dB, 0.75–1.0 ≈ 8.4 dB, 1.4 ≈ 10 dB (the old engine's top), 2.0 deeper. */
    void setStrength(float s);
    float strength() const { return userStrength_; }
    /** The strength actually in use (= strength() unless AUTO has backed it off). */
    float strengthInUse() const { return strength_; }
    /** ★★★ NR AUTO: the slider becomes the maximum; the strength in use follows the channel SNR (setChannelSnrDb). Off by
     *  default — off is today's behaviour exactly.
     *  ★★★ b102 with AUTO on and an AM carrier (setCarrierDb), the FADE GUARD: in a fade the hiss still goes down, but a
     *  bin clearly over the noise keeps its programme, and the carrier-aware fade acts on the hiss bins, not the output
     *  (voice_clean.cpp guardStep_). AUTO off — standard NR — stays a fixed level, bit-identical. */
    void setAuto(bool on) { auto_ = on; }
    bool autoOn() const { return auto_; }
    /** The channel's SNR in dB (VibeServer's sig.snr: passband power over the noise in the same bandwidth); NaN = unknown.
     *  Call per block (or whenever it is measured). */
    void setChannelSnrDb(float db) { snrDb_ = db; }
    /** AUTO's strength curve (a pure function — tests): the fraction of the slider used at this SNR. */
    static float autoFactor(float snrDb);
    static constexpr float kAutoLoDb = 12.0f, kAutoHiDb = 32.0f, kAutoFloor = 0.2f;
    /** Forget the noise estimate and the audio in flight (on/off, retune). */
    void reset();
    /** In place: n samples in, the same n out, delayed by latency(). */
    void process(float* io, int n);
    /** ★★★ b101 LINKED STEREO NR (Stuart 12-04, local49: "the badge lights up like its working but nothing" — Binaural AM
     *  gave the NR two channels and the mono-only NR stood aside). For audio whose two channels MUST keep their relation —
     *  Binaural AM (LSB left / USB right), Binaural I/Q, AM stereo: ONE gain per bin, worked out from the two ears' MEAN
     *  POWER per bin, (|L|² + |R|²)/2 (not the power of the mid (L+R)/2: two ears' independent hiss halves in the mid, so
     *  its SNR reads 3 dB high and NR would take ~1.5 dB less hiss off than on one ear) by exactly the mono engine (the same noise tracker, Adaptive NR, AGC compensation, carrier-aware fade, music
     *  protection), and that same REAL gain applied to the L and the R frames — so the inter-ear phase and level are
     *  untouched. Same frame, hop and latency() as mono, on both channels. In place, n samples per channel.
     *  ★ Mono and linked may alternate on one object (a listener switching Binaural on / off): the audio in flight and the
     *    noise estimate carry across the switch — no gap, no relearn. process() is BIT-IDENTICAL to before while this
     *    has never been called (nothing below is even allocated). Not for WFM stereo (left alone, as ever). */
    void processLinked(float* l, float* r, int n);
    /** processLinked on interleaved L,R (n frames). */
    void processLinkedInterleaved(float* lr, int n);
    /** ★★ b102 BINAURAL AM + ADAPTIVE NR: NEVER STACK WITH THE COHERENCE FILTER (Stuart 12-05, on local4: "together they are
     *  doing too much … set a max cut level"; "the NR should be last so it only has to clean up what the rest of the
     *  processing cannot do"). The per-bin gain the Binaural AM coherence filter has ALREADY applied to this audio
     *  (BinauralCoherence::gains — RxPipeline::binauralCoherenceGain / binauralPairCoherenceGain), k bins on this NR's own
     *  grid (same rate, same 1024-point frame at 48 kHz), or nullptr = none. Call before each processLinked* block; it holds
     *  for that block only (none = as before: AM stereo, Binaural I/Q and every mono are untouched).
     *  ★★★ ADAPTIVE ONLY — standard NR (Adaptive off) ignores it: a fixed level, BIT-IDENTICAL (Stuart 12-05; tested). With
     *  Adaptive on, two things:
     *   1. THE SNR CREDIT (autoStep_): Adaptive's strength follows the SNR of the audio it actually gets — the channel SNR
     *      plus the coherence filter's own hiss cut (its power-mean gain over 1–4.5 kHz, ~1 s) — not the raw channel's.
     *   2. THE CAP (capStack_): per bin, coherence (gc) × NR (gn) may cut no deeper than the DEEPER OF THE TWO ALONE — the
     *      NR's gain there is raised (never above 1; coherence is never undone). Its own tracking is untouched (only the gain
     *      applied this frame). Measured 12-05 on a weak Caroline 648 (+8 dB floor): today 1–2.5 kHz −13.7 dB / 2.5–4.5 kHz
     *      −15.0 / hiss −16; capped −8.5 / −9.2 / −10 = Binaural alone's.
     *  setStackCap: bench / test variants (allowDb over the cap; ceilDb a fixed total; reNr = re NR alone, may undo coherence;
     *  presenceSpanDb = stack fully at NR's floor, cap where NR sees programme). The shipping cap = the defaults. */
    void setPriorGain(const float* g, int k, bool capIt = true) { priorG_ = g; priorK_ = k; priorCap_ = capIt; }
    void setStackCap(float allowDb, float ceilDb, bool reNr = false, float presenceSpanDb = 0.0f) {
        stackAllow_ = std::pow(10.0f, allowDb / 20.0f); stackCeil_ = ceilDb < 0.0f ? std::pow(10.0f, ceilDb / 20.0f) : 0.0f; stackReNr_ = reNr;
        stackSpanDb_ = presenceSpanDb; }
    static constexpr float kStackAllowDb = 0.0f;   // the shipping cap: the deeper of the two alone, +0 (12-05)
    /** Test hooks: the cap and the SNR credit on/off (both default on — Adaptive only either way), and the credit now (dB). */
    void setStackTest(bool cap, bool credit) { capOn_ = cap; creditOn_ = credit; }
    float cohCreditDb() const { return cohCut_; }
    /** Test hook: frames in which the cap raised at least one bin. */
    long stackCapped() const { return capFrames_; }
    /** True while the last call was processLinked (test hook). */
    bool linkedActive() const { return st_; }
    int latency() const { return n_; }
    int sampleRate() const { return rate_; }
    /** ★ Test hook: frame length override in samples (power of two, ≥ 64); 0 = the default for the rate. */
    void setFrameOverride(int n) { frameOverride_ = n; configure(rate_); }
    /** ★ Test hook: the automatic tonal (music) protection on/off (default on). Not a user setting. */
    void setTonalProtect(bool on) { tonalOn_ = on; minGuard_ = on; }
    void setMinGuard(bool on) { minGuard_ = on; }   // ★ test hook
    /** ★ Test hook: Adaptive NR's FADE GUARD on/off (default on; see guardStep_ in voice_clean.cpp). Not a user setting. */
    void setFadeGuardTest(bool on) { fadeGuardOn_ = on; }
    /** Test hook: the fade guard's weight now (0 = not in a fade … 1 = fully guarding). */
    float fadeGuard() const { return guard_; }
    /** ★★ THE MODE + BAND HINT (Stuart 12-02): true while the listener is on an AM-family mode inside a broadcast band
     *  (vibebands::amBroadcastMusic) — music is likely, so mid-level content among other content is kept and every
     *  gain releases slowly. Blended over ~0.5 s either way. Any thread that owns the object; takes effect next frame. */
    void setBroadcastHint(bool on) { bcastTarget_ = on; }
    /** ★★★ The gain (dB) the receiver's AGC — and synchronous AM's carrier levelling — applied to the audio about to be
     *  processed (RxPipeline::audioGainDb): the noise estimate is moved by every change, so the hiss stays removed at
     *  the slider's depth through any AGC move. Call before process() for each block; 0 forever = no compensation. */
    void setInputGainDb(float db) { inGainDb_ = db; }
    /** ★★★ The AM family's carrier level (dB, any fixed reference; RxPipeline::carrierDb), NaN for other modes: drives
     *  the carrier-aware fade (fades into hiss go quietly, by the slider's depth). */
    void setCarrierDb(float db) { carDb_ = db; }
    /** Test hook: the last carrier-to-noise estimate (dB) and the fade applied (dB, ≤ 0). */
    float cnrDb() const { return lastCnr_; }
    float fadeDb() const { return fadeDb_; }
    bool broadcastHint() const { return bcastTarget_; }

private:
    void freeAll();
    void runFrame();
    void applyStrength();
    // ★★★ b101 linked stereo (processLinked): the two ears' own input, overlap-add and output, from their own block
    float* memS_ = nullptr;
    float *inL_ = nullptr, *inR_ = nullptr, *olaL_ = nullptr, *olaR_ = nullptr, *outqL_ = nullptr, *outqR_ = nullptr,
          *frameS_ = nullptr, *specL_ = nullptr, *specR_ = nullptr;
    bool st_ = false;
    const float* priorG_ = nullptr; int priorK_ = 0; bool priorCap_ = true;   // ★★ b102 the coherence filter's gain for this block (setPriorGain)
    float stackAllow_ = 1.0f, stackCeil_ = 0.0f;  // 10^(kStackAllowDb/20)
    bool stackReNr_ = false;
    float stackSpanDb_ = 0.0f, cohCut_ = 0.0f;
    bool capOn_ = true, creditOn_ = true;
    long capFrames_ = 0;
    void capStack_();
    void enterLinked_();
    void leaveLinked_();
    void anaEar_(float* in, float* spec);
    void synthEar_(float* spec, float* ola, float* outq);

    int rate_ = 0, n_ = 0, h_ = 0, k_ = 0, kp_ = 0;   // frame, hop, bins, bins padded to 4
    int frameOverride_ = 0;
    int pos_ = 0, frames_ = 0, subLen_ = 0, subCount_ = 0, subFilled_ = 0;
    float strength_ = 0.5f, userStrength_ = 0.5f, snrDb_ = NAN;
    bool auto_ = false;
    void autoStep_();
    float gmin_ = 0.0f, extraDb_ = 0.0f, xiMin_ = 0.0f, q_ = 0.0f, aRel_ = 0.0f;
    float aNoise_ = 0, aPbar_ = 0, aDD_ = 0, aPs_ = 0;
    void* fft_ = nullptr;                 // PFFFT_Setup*
    // all 16-byte aligned, from one block
    float* mem_ = nullptr;
    float *win_, *in_, *frame_, *spec_, *work_, *ola_, *outq_;
    float *re_, *im_, *pow_, *lam_, *pbar_, *s2_, *gain_, *ps_, *smin_, *mins_[4];
    float *pk1_, *pkNow_, *stab_, *tonal_, *gprev_, *tage_, *xi_;
    bool bcastTarget_ = false;
    float inGainDb_ = 0.0f, refGainDb_ = 0.0f, carDb_ = NAN, cnrMed_ = NAN, fadeDb_ = 0.0f, fadeG_ = 1.0f, lastCnr_ = NAN;
    static constexpr int kCarHist = 118;
    float carHist_[kCarHist] = {};
    int carFill_ = 0, carPos_ = 0, carTick_ = 0, carEvery_ = 8;
    void compensateGain_();
    void fadeFrame_();
    // ★★ b102 Adaptive NR's FADE GUARD (guardStep_): active this frame (Adaptive on, AM carrier known), and its weight
    bool guardLive_ = false;
    float guard_ = 0.0f, fadeOutG_ = 1.0f;
    void guardStep_();
    float bm_ = 0.0f;   // tonal protection: previous P, steady mask (padded ±4), ln-P change, mask, last gain
    bool tonalOn_ = true, minGuard_ = true, fadeGuardOn_ = false;   // ★ OFF (12-05): its per-bin programme floor made Adaptive NR swirl (musical noise) on weak MW — b101 SAM+NR75 restored; redo with smoothed P + a real fade threshold before re-enabling
    float music_ = 0.0f, aMusic_ = 0.0f, flux_ = 0.0f;
    int broadRun_ = 0;
};

class AudioImpulseBlanker {
public:
    explicit AudioImpulseBlanker(int sampleRate = 48000);
    AudioImpulseBlanker(const AudioImpulseBlanker&) = delete;
    AudioImpulseBlanker& operator=(const AudioImpulseBlanker&) = delete;

    void configure(int sampleRate);
    void reset();
    /** In place: n samples in, the same n out, delayed by latency(). */
    void process(float* io, int n);
    int latency() const { return d_; }
    int sampleRate() const { return rate_; }
    /** Samples repaired since configure/reset (tests and the benchmark). */
    uint64_t repairedSamples() const { return repaired_; }
    uint64_t repairedEvents() const { return events_; }
    /** The fraction of the audio being repaired, smoothed over ~1 s (0.03 = 3 %) — the same readout the IQ blanker
     *  gives the Advanced RDS panel (nbRate), so a listener can SEE that NB is working. */
    float blankedFraction() const { return blankRate_; }

private:
    struct Region { int64_t s, e; float peak; bool open, rejected, strong; };
    void detectBlock(int64_t b0);
    void closeRegion(Region& r);
    void repair(int64_t s, int64_t e);
    bool fitAR(const float* x, int len, float* aFwd);
    void refreshModel();
    void maybeRepairPending();
    float* at(int64_t abs) { return buf_ + (abs - base_); }

    int rate_ = 0;
    int p_ = 0, b_ = 0, lmax_ = 0, guard_ = 0, gap_ = 0, bfit_ = 0, iso_ = 0, clear_ = 0, w_ = 0, d_ = 0, refreshEvery_ = 0;
    int cap_ = 0, keep_ = 0;
    float thresh_ = 0, aSigma_ = 0;
    float sigma_ = 0, env2_ = 0, prom_ = 0, isoRatio_ = 0, tailRel_ = 0, blankRate_ = 0, aRate_ = 0;
    int pendingRep_ = 0;
    bool sigmaInit_ = false, haveModel_ = false;
    int64_t base_ = 0, wAbs_ = 0, nextBlock_ = 0, lastRefresh_ = 0;
    uint64_t repaired_ = 0, events_ = 0;
    static constexpr int kMaxRegions = 8;
    Region reg_[kMaxRegions];
    int nReg_ = 0;
    // storage (vectors would allocate on resize only in configure)
    float* buf_ = nullptr;
    float* mem_ = nullptr;
    float *aRev_, *aFwd_, *tmpA_, *tmpB_, *hist_, *res_, *r_;
    void freeAll();
public:
    ~AudioImpulseBlanker() { freeAll(); }
};

} // namespace vibedsp
#endif

// ── C API (Swift: ios/VibeSDR/VibeVoiceClean.h mirrors this block — change both or neither) ──────────────────────
#ifdef __cplusplus
extern "C" {
#endif
void* vibe_voicenr_create(int sampleRate);
void  vibe_voicenr_destroy(void* h);
void  vibe_voicenr_configure(void* h, int sampleRate);
void  vibe_voicenr_set_strength(void* h, float s);
void  vibe_voicenr_reset(void* h);
/** 1 = AM-family mode inside a broadcast band (music likely): see VoiceNR::setBroadcastHint. */
void  vibe_voicenr_set_broadcast_hint(void* h, int on);
/** NR AUTO on/off, and the channel SNR (dB, NaN = unknown) it follows. */
void  vibe_voicenr_set_auto(void* h, int on);
void  vibe_voicenr_set_channel_snr(void* h, float db);
/** The receive chain's levels for the next block: AGC gain (dB) and the AM carrier (dB, NaN = not AM). */
void  vibe_voicenr_set_levels(void* h, float gainDb, float carrierDb);
void  vibe_voicenr_process(void* h, float* io, int n);
int   vibe_voicenr_latency(void* h);
/** The strength in use (= the set strength unless Adaptive backed it off) — the status badge's live level. */
float vibe_voicenr_strength_in_use(void* h);

void* vibe_audionb_create(int sampleRate);
void  vibe_audionb_destroy(void* h);
void  vibe_audionb_configure(void* h, int sampleRate);
void  vibe_audionb_reset(void* h);
void  vibe_audionb_process(void* h, float* io, int n);
int   vibe_audionb_latency(void* h);
/** Fraction of the audio repaired, smoothed over ~1 s (0..1). */
float vibe_audionb_blanked_fraction(void* h);
#ifdef __cplusplus
}
#endif
