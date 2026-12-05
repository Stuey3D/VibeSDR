// binaural_coherence.h — ★★ b102 BINAURAL AM HISS FILTER: inter-sideband COHERENCE gain (Stuart 12-05).
//
// ★★★★ SHIPS AS THE SIDE BLEND (Stuart 12-05, 630 kHz on local5: "the underwater sound has come back … its the binaural that
//     is doing too much"; "coherence should only work on the hiss like the FM L+R blend"; "lower frequency hiss is easier
//     on the ears … aiming to remove the harsher stuff"). Mode::SideBlend (sShipMode): the MIDDLE (L+R) is never touched,
//     only the side (L−R) is blended toward mono, per bin, by how incoherent the bin is — none under 1 kHz, fully from
//     2 kHz — slowly and smoothly (see sideBlend_). Stronger (the gain on both ears, below) stays for benches: on a weak
//     station its gain wandered with a noisy estimate (swirl) and cut the programme with the hiss.
// ★★★ WIRED IN (Stuart 12-05, after listening: "its very subtle so I'd say go for stronger"): STRONGER, ALWAYS ON as part of
//     Binaural AM — RxPipeline builds one for the own pipeline's Binaural AM (setBinauralAm) and one for the shared dial's
//     side pair (setBinauralPair), runs it LAST on the two ears (after the hiss ease, before the host's NR), and no other
//     chain has one. No listener control; RxPipeline::setBinauralCoherenceBench is for benches only.
//     ★ The pair is one frame (21 ms) behind the shared dial's mono beside it.
// ★★★ BINAURAL AM ONLY. Stuart 12-05: "this extra NR should only activate in Binaural mode". It needs the two ears to be
//     the two SIDEBANDS of one AM signal (RxPipeline::binauralAmActive(): L = lower, R = upper, SyncAm::setBinaural) —
//     that is the only place where "the same programme twice, with independent noise" holds. On SAM / AM mono the ears
//     are one channel copied (coherence 1 everywhere: it would do nothing), on AM stereo L and R are DIFFERENT programme
//     (it would cut the stereo), on WFM / SSB / anything else it means nothing. So the object is a PASS-THROUGH until the
//     host says, every time it builds the chain, that the chain IS Binaural AM (setBinauralAmChain(true)). Nothing else
//     turns it on; a mode change must call setBinauralAmChain(false).
//
// ★★ THE IDEA (Stuart: "the stereo width is where the hiss is and the mono signal which you want is in the middle").
//    Each sideband carries the programme; each has its OWN noise. Per STFT bin, the short-time magnitude-squared
//    coherence  C = |<L R*>|² / (<|L|²> <|R|²>)  (smoothed over ~0.1–0.15 s and a few adjacent bins) is ~1 where the
//    programme dominates and ~0 where hiss — or interference sitting on ONE sideband only — does. With equal noise in
//    the two ears, √C = S / (S + N): exactly the per-ear Wiener gain, from the data alone, no noise-floor tracker.
//    The SAME gain goes to both ears, so the image is untouched; it takes hiss out of the MIDDLE too, which reducing
//    the side (L − R) cannot.
//    ★ |<L R*>|, not Re<L R*>: a selective fade puts a different (slowly varying) complex gain on each sideband — a
//      magnitude coherence does not see a fixed per-bin amplitude / phase difference between the ears.
//
// ★★★ STABLE > DEEP (Stuart's NR rule: a steady natural floor, never gating, pumping or musical noise):
//      • a gain FLOOR (Gentle −9 dB, Stronger −12 dB): the hiss is lowered, never removed;
//      • the gain opens fast (~30 ms, so onsets are not clipped) and closes slowly (0.5 s, so it never chops);
//      • widened by a bin (max of neighbours) then smoothed [1 2 1] across frequency — a programme line keeps its own gain,
//        and no isolated bin flickers (musical noise);
//      • the estimate itself is smoothed over time (0.15 s) AND ±1 bin and de-biased for its averaging depth.
// ★★★ FADES ARE NEVER THINNED (Stuart 12-05: "dont want to loose fading stations so need to preserve that"). A fade is
//     when the filter would cut HARDEST (the noise rises, the sidebands decorrelate) — so a FADE GUARD backs the whole
//     filter off toward unity (relax 0..1, the gain in dB × (1 − relax)), fast in (~20 ms), slow out (~1.2 s), from any
//     of two signs:
//       (1) the CARRIER below its own recent level (setCarrierDb — the host's carrier magnitude, pre-AGC) by > 2 dB
//           (fully off by 6 dB down) — a flat fade, the one that lifts the hiss under the programme. ★ The host MUST feed
//           it — RxPipeline feeds SyncAm::carrierEnvelope() (mean |z|, 20 Hz) every block; without it only (2) guards;
//       (2) the two sidebands' PROGRAMME balance (each ear's power weighted by the bin's coherence, so hiss and one-sided
//           interference do not count) moving > 1 dB from its own recent balance (fully off by 3 dB) while programme is present
//           (de-biased band coherence > 0.3) — a selective fade.
//     Learned references (≈4 s; ≈20 s while relaxed, so a fade does not become the norm but a lasting change does);
//     no vote for 1.5 s after a reset. relax() reports it. setFadeGuard(false) is for benches only.
// ★ Also here: SideReduce — the simpler variant: the side (L − R) turned down 10 dB, the middle untouched. Zero cost,
//   ~2.6 dB less hiss per ear at most (half the independent noise is in the side), none from the middle.
// ★ Fixed latency = one frame (latency(): 1024 samples at 48 kHz, 21 ms) in the coherence modes, the same frame as
//   VoiceNR; SideReduce has none. process() is IN PLACE on the two ears. Off / not Binaural AM: bit-identical.
// ★ Not thread-safe: one object per listener, called from the audio thread. No allocation after configure().
#pragma once
#include <cmath>
#include <cstdint>

namespace vibedsp {

class BinauralCoherence {
public:
    enum class Mode { Off, SideReduce, Gentle, Stronger, SideBlend, Comparator, ComparatorBlend };
    struct Params {
        float floorDb;     ///< the deepest cut (dB, negative)
        float beta;        ///< target gain = (de-biased √C)^beta — 0.5 = half the Wiener cut in dB, 1 = Wiener
        float tauS;        ///< the coherence estimate's time smoothing (s)
        int   halfBins;    ///< …and its frequency smoothing: ±halfBins
        float upS;         ///< gain opening time constant (s)
        float downS;       ///< gain closing time constant (s)
    };
    // ★ Chosen on Caroline 648 (12-05, coherence/sweep.sh): Gentle = the per-ear Wiener gain; Stronger = its square (a
    //   noise-dominated bin goes to the floor sooner), the same smoothing — the slower of the two tried (0.15 s / ±3 bins /
    //   0.5 s close: less gain movement than 0.10 / ±2 / 0.3 at the same depth). β 0.5 did < 1 dB: not worth a button.
    //   ±1 bin, not ±3: a wider average let a steady tone's hissy neighbours dilute its own coherence (−1.4 dB on the
    //   test's tones at ~16 dB SNR per bin).
    static constexpr Params kGentle  { -9.0f, 1.0f, 0.15f, 1, 0.03f, 0.50f };
    static constexpr Params kStronger{ -12.0f, 2.0f, 0.15f, 1, 0.03f, 0.50f };
    static constexpr float kSideReduceDb = -10.0f;

    explicit BinauralCoherence(int sampleRate = 48000);
    ~BinauralCoherence();
    BinauralCoherence(const BinauralCoherence&) = delete;
    BinauralCoherence& operator=(const BinauralCoherence&) = delete;

    void configure(int sampleRate);
    /** ★★★ The ONLY switch that lets it act: true only while the chain built is Binaural AM (L = lower sideband, R = upper).
     *  False (the default) = pass-through, whatever setMode says. */
    void setBinauralAmChain(bool on);
    bool binauralAmChain() const { return chain_; }
    void setMode(Mode m);
    Mode mode() const { return mode_; }
    /** Bench / calibration: replace the mode's preset (Gentle / Stronger). */
    void setParams(const Params& p);
    /** The carrier's level, dB (any reference, pre-AGC), as often as the host has it; NAN = unknown (guard (1) idle). */
    void setCarrierDb(float db) { carrierDb_ = db; }
    /** Bench only: the fade guard off (shows what it saves). */
    void setFadeGuard(bool on) { guard_ = on; }
    /** ★★ b102 Comparator: the cut each ear's detector applies NOW (SyncAm::Status appLoHz / appHiHz, Hz; ≤ 0 = unknown /
     *  the same both sides). Above an ear's edge that ear is empty, not clean: the comparator takes the open ear there. */
    void setEarEdgesHz(float loHz, float hiHz) { edgeLo_ = loHz; edgeHi_ = hiHz; }
    /** ★★ Comparator: each ear's own residual (hiss, splatter leftovers) kept in that ear: 1 = all of it (default — the
     *  programme centred, the hiss binaural), 0 = the combined bin alone in both ears (mono). */
    void setWidth(float w) { width_ = w < 0.0f ? 0.0f : (w > 1.0f ? 1.0f : w); }
    /** Forget everything (retune): gains back to 0 dB, statistics rebuilt. */
    void reset();
    /** In place, two ears. Same count out as in. */
    void process(float* l, float* r, int n);

    /** True when the coherence stage is running (chain is Binaural AM and mode is Gentle / Stronger). */
    bool active() const { return chain_ && (mode_ == Mode::Gentle || mode_ == Mode::Stronger || mode_ == Mode::SideBlend || isComparator()); }
    int latency() const { return active() ? n_ : 0; }
    int rate() const { return rate_; }
    /** ★★ b102 The per-bin gain applied by the LAST frame (k = bins, the 1024-point grid at 48 kHz), fade guard included —
     *  the listener's NR reads it to cap the combined cut (VoiceNR::setPriorGain). nullptr when not active. */
    const float* gains(int& k) const { k = k_; return active() ? ga_ : nullptr; }
    /** ★★ True in SideBlend: gains() is then the HISS power the blend takes off each ear per bin, as an amplitude
     *  (√((1 + b²) / 2): −3 dB at full mono) — no programme is cut, so the NR uses it for Adaptive's credit only, never
     *  for the stack cap (VoiceNR::setPriorGain capIt = false). */
    bool gainsHissOnly() const { return mode_ == Mode::SideBlend || isComparator(); }
    /** ★★ The sideband comparator, alone or with the side blend on its residual (ComparatorBlend: the residual's L−R
     *  blended to mono from kBlendFLoHz to kBlendFHiHz up — the harsh hiss's width thinned; the centred programme untouched). */
    bool isComparator() const { return mode_ == Mode::Comparator || mode_ == Mode::ComparatorBlend; }
    // ── diagnostics (last frame) ──
    float relax() const { return relax_; }          ///< fade guard 0 (filter fully on) .. 1 (unity)
    float meanGainDb() const { return meanGainDb_; } ///< the applied gain, power-mean over 300–3500 Hz
    float progGainDb() const { return progGainDb_; } ///< …weighted by the PROGRAMME (coherent) power: should sit ~0 dB
    float bandCoh() const { return cohNow_; }        ///< power-weighted √C over 300–3500 Hz, de-biased (noise ≈ 0)
    float binCoh() const { return cohBins_; }        ///< ★★ the bins' mean de-biased √C over 300–3500 Hz, ~2 s (weakness)
    float weakness() const { return weak_; }         ///< ★★ 0 = programme the filter can read .. 1 = too weak (blend: all mono)
    float blendMean() const { return blendMean_; }
    float compRight() const { return compR_; }       ///< ★★ Comparator: mean weight of the UPPER sideband (R), 300–3500 Hz (0.5 = equal)
    float fracReject() const { return fracRej_; }  ///< ★★ Comparator: share of 300–3500 Hz bins taking the CLEAN sideband (splatter)
    float fracMrc() const { return fracMrc_; }     ///< ★★ …and leaning to the STRONGER sideband (a selective fade)
    float crossPhaseDeg() const { return xPh_; }     ///< ★★ the programme's L·R* phase over 300–3500 Hz (in phase = 0)   ///< ★★ SideBlend: the mean side kept over 300–3500 Hz (1 = as received)
    /** ★★ What RxPipeline builds for Binaural AM (SideBlend); a bench may set Stronger to hear b102's first filter. */
    static inline Mode sShipMode = Mode::ComparatorBlend;   // ★★ Stuart 12-05: comparator (programme centred, soft sideband weights) + side blend on the residual

private:
    void freeAll_();
    void frame_();
    void guardStep_(int b0, int b1);
    void weakStep_(float cBins);
    void sideBlend_(int b0, int b1, float cBins);
    void synth_();
    void comparator_(int b0, int b1);
public:
    // ★★ the programme's weakness (weakStep_): band mean de-biased √C at / above kWeakHi = 0; at / below kWeakLo = 1
    static constexpr float kWeakHi = 0.30f, kWeakLo = 0.10f, kWeakTauS = 2.0f;
    // ★★ the side blend: per-bin √C kBlendLo → mono … kBlendHi → as received; kBlendS slow both ways, ±kBlendBins wide
    static constexpr float kBlendLo = 0.10f, kBlendHi = 0.50f, kBlendS = 0.50f, kBlendFLoHz = 1000.0f, kBlendFHiHz = 2000.0f;
    static constexpr int kBlendBins = 3;
    // ★★ the sideband comparator: incoherence gate (de-biased √C: one-sided power fully believed below Lo, not at all above
    //   Hi), toward-an-extreme / back time constants (s), the weight's floor, the hiss floor's rise (dB/s), smoothing (± bins)
    static constexpr float kCompIncLo = 0.80f, kCompIncHi = 0.97f, kCompFloorK = 1.5f, kCompFloorMinFrac = 0.1f;
    static constexpr float kCompAttS = 0.05f, kCompRelS = 0.40f, kCompWMin = 0.03f, kCompFloorRiseDbS = 2.0f;
    static constexpr int kCompRatioBins = 3, kCompWBins = 2, kCompFloorBins = 6;
private:

    int rate_ = 48000, n_ = 1024, h_ = 512, k_ = 513, kp_ = 516;
    bool chain_ = false, guard_ = true;
    Mode mode_ = Mode::Off;
    Params p_ = kGentle;
    bool custom_ = false;
    void* fft_ = nullptr;
    float* mem_ = nullptr;
    float *win_ = nullptr, *inL_ = nullptr, *inR_ = nullptr, *olaL_ = nullptr, *olaR_ = nullptr, *outL_ = nullptr, *outR_ = nullptr;
    float *fr_ = nullptr, *spL_ = nullptr, *spR_ = nullptr, *work_ = nullptr;
    float *lRe_ = nullptr, *lIm_ = nullptr, *rRe_ = nullptr, *rIm_ = nullptr;
    float *pLL_ = nullptr, *pRR_ = nullptr, *xRe_ = nullptr, *xIm_ = nullptr;     // time-smoothed auto / cross spectra
    float *sLL_ = nullptr, *sRR_ = nullptr, *sRe_ = nullptr, *sIm_ = nullptr;     // …and frequency-smoothed
    float *c_ = nullptr, *g_ = nullptr, *gt_ = nullptr, *ga_ = nullptr;
    int pos_ = 0;
    float aT_ = 0, aUp_ = 0, aDn_ = 0, aRelIn_ = 0, aRelOut_ = 0, aRef_ = 0, aRefUp_ = 0, aRefSlow_ = 0, aWarm_ = 0, biasT_ = 0, bias_ = 0, floorLin_ = 1;
    // fade guard state
    float carrierDb_ = NAN, carRef_ = NAN, balRef_ = NAN;
    float relax_ = 0, meanGainDb_ = 0, progGainDb_ = 0, cohNow_ = 0;
    float *gs_ = nullptr, *gw_ = nullptr;
    float *flL_ = nullptr, *flR_ = nullptr, *nf_ = nullptr;   // ★★ Comparator: each ear's hiss floor, the common one
    float floorRise_ = 1.0f;          // ★★ SideBlend: the side gain b (slow), scratch
    float cohBins_ = NAN, weak_ = 0, aWeak_ = 0, aGs_ = 0, blendMean_ = 1.0f;
    int frames_ = 0;
    float sideK_ = 1.0f;
    float edgeLo_ = 0.0f, edgeHi_ = 0.0f, width_ = 1.0f, compR_ = 0.5f, xPh_ = 0.0f, fracRej_ = 0.0f, fracMrc_ = 0.0f, aCAtt_ = 0.0f, aCRel_ = 0.0f;
};

} // namespace vibedsp
