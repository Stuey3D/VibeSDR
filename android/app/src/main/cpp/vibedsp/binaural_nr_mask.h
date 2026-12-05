// binaural_nr_mask.h — ★★ b102 BINAURAL AM + NR: the NR's leftovers CENTRED, so the programme masks them (Stuart 12-05).
//
// ★★★ THE FAULT (Stuart 12-05, 1368 kHz, Binaural AM + Adaptive NR 75 %: "when both stacked at higher NR levels the
//     underwater low quality MP3 effect really kicks in … in stereo its expanding it into the width which is where the ears
//     are able to hear it easier. I suspect in mono the underwater effect is masked by the music"). He is right: the
//     BINAURAL MASKING LEVEL DIFFERENCE. The listener's NR runs LINKED on Binaural AM's two ears (one gain per bin on both,
//     VoiceNR::processLinked) — but the hiss it leaves behind in each ear is the OTHER sideband's hiss (LSB and USB noise are
//     independent), so its musical-noise "twinkles" arrive DECORRELATED across the ears, against a centred (diotic)
//     programme. Decorrelated sound against a centred masker is heard ~10+ dB more easily than the same sound in mono.
//
// ★★★★ THE FIX THAT SHIPS — MID NR (processMid): Binaural AM's NR runs MONO on the MIDDLE M = (L + R) / 2 (VoiceNR::process,
//     untouched: the same decisions it makes on SAM mono, on the middle's 3 dB better SNR — the linked NR judged each ear's
//     full hiss and cut the PROGRAMME ~0.5–1.5 dB harder than on mono), and the SIDE S = (L − R) / 2 gets that NR's gain
//     SMOOTHED (0.15 s, ±2 bins) — so no twinkle can ever reach the side: whatever musical noise is left is in the middle,
//     masked by the programme exactly as on SAM mono + NR, and the side's hiss is lowered as smoothly as a fader.
//     Measured 12-05 (1368 fresh, Stuart's "underwater" 130–155 s): side lone peaks 2.44 → 1.65 % (no NR: 1.59), per-ear
//     lone peaks 2.36 → 1.83 % (SAM + NR 2.10), the middle's programme 0.15–1 kHz −4.1 → −2.7 dB (= SAM + NR); hiss
//     reduction ~0.3–0.5 dB (A-wt) less than the linked NR's.
// ★★★ THE FIRST TRY (kFold, processInterleaved; bench only): after the LINKED NR, per bin, the side S = (L − R) / 2 is folded toward mono by HOW HARD THE NR IS CUTTING that bin:
//       g   = the NR's effective gain, √(Σ|out|² / Σ|in|²) of both ears, smoothed over time and ±kBins (measured HERE, from
//             the NR's input and output — VoiceNR itself is not touched and exposes nothing new);
//       s   = the side kept: kSideMin where g ≤ kLoDb (the NR is working: the bin is noise), 1 where g ≥ kHiDb (programme,
//             the NR leaves it alone), a ramp in dB between; slow (kSideS) and ±kBins wide so the image never flickers.
//     The MIDDLE M = (L + R) / 2 is NEVER touched (no programme can be cut or muffled); where the NR passes the programme
//     the ears are exactly as the NR left them (s = 1: binaural's spread hiss, its benefit, kept); where the NR is cutting,
//     what it leaves is put in the middle, where the programme masks it — as on SAM mono + NR. A bin fully folded also loses
//     up to 3 dB more hiss per ear (its side).
// ★★★ BINAURAL AM + NR ONLY: a PASS-THROUGH (bit-identical, no latency) unless the host says the chain is Binaural AM AND
//     its NR ran on this block (setActive(true)). On AM stereo L / R are different programme — never fold that.
// ★ Fixed latency = one frame (latency(): 512 samples at 48 kHz, 10.7 ms) while active, on top of the NR's own frame.
// ★ process() takes the NR's INPUT (what went into VoiceNR this block) and its OUTPUT (in place): the input is delayed here
//   by the NR's latency so the two line up. Not thread-safe: one per listener (per NR), audio thread. No allocation after
//   configure().
#pragma once
#include <cmath>

namespace vibedsp {

class BinauralNrMask {
public:
    struct Params {
        float loDb;      ///< NR gain at / below this (dB) → the side kept = sideMin (the bin is noise)
        float hiDb;      ///< …at / above this → the side as the NR left it (programme)
        float sideMin;   ///< the side kept in a bin the NR is working on (0 = mono)
        float gainS;     ///< the NR-gain estimate's time smoothing (s)
        float sideS;     ///< the side gain's time smoothing (s)
        int   bins;      ///< ±bins of frequency smoothing (both)
    };
    /** ★★ What ships (processMid, MID NR): the side × the NR's gain smoothed 0.15 s / ±2 bins, followed in 0.10 s; no fold
     *  (lo / hi far below any gain → s = 1). Chosen on 1368 ×3 / 648 / 630 (12-05, tool-binaural-nr-mask). */
    static constexpr Params kDefault{ -100.0f, -99.0f, 1.0f, 0.15f, 0.10f, 2 };
    /** Bench: the post-LINKED-NR fold (processInterleaved) — measured, not shipped: it centred the side but left the twinkles
     *  in each ear (and the linked NR's extra cut on the programme). */
    static constexpr Params kFold{ -9.0f, -2.0f, 0.0f, 0.25f, 0.25f, 2 };

    explicit BinauralNrMask(int sampleRate = 48000, int nrLatency = 1024, int frame = 0);
    ~BinauralNrMask();
    BinauralNrMask(const BinauralNrMask&) = delete;
    BinauralNrMask& operator=(const BinauralNrMask&) = delete;

    /** frame: the STFT length (0 = ≈ 10.7 ms: 512 at 48 kHz; benches only otherwise). */
    void configure(int sampleRate, int nrLatency, int frame = 0);
    void setParams(const Params& p);
    const Params& params() const { return p_; }
    /** ★★★ True only while the chain is Binaural AM AND the NR runs. Off = pass-through; turning it on starts clean. */
    void setActive(bool on);
    bool active() const { return on_; }
    void reset();
    /** pre = the NR's input this block (interleaved L R), post = the NR's output (interleaved, IN PLACE), n frames. */
    void processInterleaved(const float* pre, float* post, int n);
    /** ★★ MID NR: the NR ran MONO on the middle (L + R) / 2 (VoiceNR::process — the SAME decisions as SAM mono + NR, on the
     *  middle's 3 dB better SNR); here the side (L − R) / 2 of pre gets that NR's gain SMOOTHED (no twinkles can reach the
     *  side), × the fold above, and out = M_nr ± S'. pre: interleaved L R (the NR's input ears), mid: the NR's mono output,
     *  out: interleaved L R. n frames. Inactive: out = mid on both ears (never happens in a host that checks active()). */
    void processMid(const float* pre, const float* mid, float* out, int n);
    int latency() const { return on_ ? n_ : 0; }
    // ── diagnostics (last frame, 300–3500 Hz) ──
    float sideMean() const { return sideMean_; }   ///< the mean side kept (1 = as the NR left it)
    float nrGainDb() const { return gMeanDb_; }    ///< the NR's mean smoothed gain the mask reads (dB)

private:
    void freeAll_();
    void frame_();
    void frameMid_();
    bool mid_ = false;
    int rate_ = 48000, n_ = 512, h_ = 256, k_ = 257, kp_ = 260, d_ = 1024;
    bool on_ = false;
    Params p_ = kDefault;
    void* fft_ = nullptr;
    float* mem_ = nullptr;
    float *win_ = nullptr, *dl_ = nullptr;        // the NR input's delay line (2 × d_, interleaved), ring
    float *iL_ = nullptr, *iR_ = nullptr, *oL_ = nullptr, *oR_ = nullptr;   // frame buffers: NR input, NR output
    float *olaL_ = nullptr, *olaR_ = nullptr, *qL_ = nullptr, *qR_ = nullptr;
    float *fr_ = nullptr, *sA_ = nullptr, *sB_ = nullptr, *sL_ = nullptr, *sR_ = nullptr, *work_ = nullptr;
    float *pin_ = nullptr, *pout_ = nullptr, *bin_ = nullptr, *bout_ = nullptr, *st_ = nullptr, *sw_ = nullptr;
    int pos_ = 0, dpos_ = 0, frames_ = 0;
    float aG_ = 0, aS_ = 0, sideMean_ = 1.0f, gMeanDb_ = 0.0f;
};

} // namespace vibedsp
