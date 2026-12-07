// mains_notch.h — ★★ b101 ELECTRIC NOTCH: mains hum and buzz (50 / 60 Hz and its harmonics) taken out of the audio
// (Stuart, 2026-12-04: "Notches out the mains electrical noise, 50Hz/60Hz and its harmonics … it should avoid damaging the
// audio as much as possible").
//
// ★★★ WHAT. Hum rides a broadcast in two ways: the TRANSMITTER's (its modulator's supply — Stuart's 7.335 MHz SAM recording,
//     12-04: a pure 50.00 Hz line +16…+21 dB over its neighbours, fading WITH the station, no harmonics at all) and the
//     LISTENER's or the SERVER's own (a switch-mode supply, a dimmer: a 100 Hz-rate buzz rich in harmonics). Both are
//     lines at exact multiples of the grid's frequency, which drifts a fraction of a hertz (±0.2 Hz) and is the same for
//     every harmonic. The listener picks the grid (50 | 60): it is the grid where the hum was MADE — a station abroad may
//     be on the other one — so no server setting could know it.
// ★★★ SUBTRACT THE HUM, DO NOT FILTER THE AUDIO. Each harmonic present gets a synchronous canceller: the harmonic's complex
//     amplitude is measured against a reference oscillator at k × f0 through a 0.3 Hz low-pass, and that one sinusoid is
//     rebuilt and subtracted. Seen from the audio it is a notch 0.6 Hz wide (−3 dB) — at ±2 Hz the audio moves −0.1 dB,
//     at ±10 Hz −0.004 dB — so bass, a held note and speech are not touched. All harmonics share ONE reference phase
//     (k·φ), so they stay phase-coherent; f0 is TRACKED: the analysis spectrum finds it (each
//     line found votes for f0 = f_k / k, the higher harmonics weighted by k²), and a phase-locked loop on the cancellers' own estimates
//     FOLLOWS it — including the wander multipath puts on a received hum's phase (see pll_), so the notch can stay narrow
//     and still sit on a line that moves.
// ★★★ v2 (Stuart 12-04 on v1: "still audible in that recording but some of the harshness is dialled back"). The 7.335
//     line is not a line at all once received: multipath makes its phase wander and its level fade (±0.6 Hz of skirt),
//     and no canceller a fraction of a hertz wide can hold it (v1: −11 dB). So there are TWO widths, by mode (setWide):
//       · NARROW (SSB; steady lines — local buzz): the synchronous canceller above, 0.6 Hz wide, almost no phase shift;
//       · WIDE (the AM family, where the hum rides the carrier): a real 8th-order Butterworth band-stop per line, edges
//         ±kNotchHz, in series — a real filter, so its response is exactly its design (a baseband estimate this wide
//         would put the line's image back: −30 dB at best). 7.335: the line −42 dB (L) / −39 dB (R) over its background,
//         ±2 Hz away ≤ 0.09 dB. Its centre follows the grid in kRedesignHz steps, each new band-stop settled beside the
//         heard one and swapped where they agree.
//     Either is switched in and out AT A ZERO CROSSING of what it removes, never faded (a fade beside a band-stop's edge
//     phase dips the audio there for as long as it lasts).
// ★★★ ONLY THE LINES THAT ARE THERE (Stuart 12-04: "if in the case of this recording its 50Hz only but no 100 150 200 dont
//     notch where not needed"). The fundamental and every harmonic up to 3 kHz are judged INDEPENDENTLY, each against its
//     OWN ±22 Hz background, on a ~6 s running average of ~2 s spectra of the input, every ~1 s: a harmonic standing ≥ kEngageDb over it for
//     kEngageHits analyses in a row starts estimating (shadow: nothing subtracted) and is switched in on the next; it is
//     switched out after kReleaseMiss analyses below kReleaseDb. Each one in and out on its own, with 0.3 s gain ramps —
//     never a click. A harmonic that is not switched in is not in the sum at all: its frequency is exactly the input.
// ★★★ BIT-IDENTICAL WHEN NOTHING IS MEASURED. With no harmonic switched in, process() does not write one sample (it only
//     decimates and, every second, analyses). Off, or out of the modes it serves, the host never calls it.
// ★★ STACKS WITH EVERYTHING. The receivers run it EARLY — after the AGC and the whistle notch, before the hiss ease, the
//    LMS auto notch and any NR — so the LMS notch does not spend its taps on a mains line and NR learns a floor without
//    the hum in it. The LMS notch cannot fight it: once a line is subtracted there is no line left for the LMS to lock to.
// ★ LIMIT: hum on an SSB transmitter's own audio, heard off-tune, is shifted by the tuning error (50 Hz → 50 + Δ): not
//   harmonic any more and not ours to find. Hum in the RECEIVER's audio (local buzz) and on AM / SAM is exact.
// ★ COST: always, a 63-tap FIR decimating the left channel to ~8 kHz (≈ 0.5 M multiply-adds a second) and a 16k real FFT
//   once a second; per harmonic being estimated, ~20 flops a sample (~30 in stereo), four harmonics abreast. The canceller
//   runs at the full rate on purpose: an estimate made at a decimated rate arrives late, and a late estimate turns the
//   notch's tiny leakage 50 Hz away (|L| ≈ 0.006, harmless in quadrature) into a real −0.05 dB dent at the next harmonic.
//   No allocation on the audio path.
#pragma once
#include "vibedsp.h"
#include <array>
#include <memory>
#include <vector>

namespace vibedsp {

class MainsNotch {
public:
    static constexpr int   kMaxHarm = 64;          // 60 harmonics of 50 Hz to 3 kHz (50 of 60 Hz)
    static constexpr float kTopHz = 3000.0f;       // highest harmonic considered
    static constexpr float kEngageDb = 12.0f;      // a harmonic's line over its own ±22 Hz background (averaged spectrum)…
    static constexpr int   kEngageHits = 3;        // …for this many analyses in a row (shadow from the first: the band-stop settles before it is heard)
    static constexpr int   kLowK = 6;              // harmonics above this need a low one on (see analyse_)
    static constexpr float kReleaseDb = 5.0f;      // switched out after kReleaseMiss analyses below this
    static constexpr int   kReleaseMiss = 20;      //   (a fading station's hum fades with it: hold through the fade — ~20 s)
    static constexpr float kAvgS = 6.0f;           // the analysis spectrum's running average (s)
    static constexpr float kRedesignHz = 0.3f;    // a heard band-stop is re-centred only once its line has moved this far (it is ±1.1 Hz wide)
    static constexpr int   kOrder = 4;             // the notch: an order-4 Butterworth prototype → an 8th-order band-stop (kSec = 4 biquads)
    static constexpr float kJudgeHz = 0.3f;        // the narrow estimate that JUDGES a line (coherence, release, the loop)
    static constexpr float kNotchHz = 1.1f;        // …its edges: ±1.1 Hz; ≈ −0.04 dB at ±2 Hz, < −20 dB over ±0.6 Hz
    static constexpr float kRampS = 2.0f;          // (unused by the band-stop, which switches at a zero crossing — see process)
    static constexpr float kPdHz = 5.0f;           // the loop's phase detector low-pass
    static constexpr float kPllHz = 0.4f;          // the loop's natural frequency (phase) — chosen on the 7.335 file: 0.4–0.7 Hz all take ~12 dB off its line; above 0.5 the loop's jitter dents ±2 Hz by > 0.1 dB
    static constexpr float kMaxDevHz = 0.25f;      // f0 is searched within the grid ± this (grids hold ±0.2 Hz)

    MainsNotch();
    ~MainsNotch();
    /** The audio rate process() runs at (≥ 8 kHz). Resets everything. */
    void configure(double audioFs);
    /** Forget every line (a retune, a mode change). Nothing is subtracted until the evidence returns. */
    void reset();
    /** ★★ THE WIDTH (b101 v2, Stuart 12-04 on 7.335: "still audible … some of the harshness dialled back"). false = the
     *  NARROW canceller: a fraction of a hertz, almost no phase shift around the line — for a steady line (local buzz,
     *  hum in SSB audio). true = the WIDE band-stop (±kNotchHz, an 8th-order Butterworth): it holds a hum that wanders
     *  and fades with multipath, as a transmitter's hum riding an AM carrier does — 7.335: −11 dB narrow, −40 wide. The
     *  receivers choose by mode (the AM family: wide). A change resets. */
    void setWide(bool wide);
    bool wide() const { return wideAll_; }
    /** 50 or 60 (anything else = 50). A change resets. */
    void setGridHz(int hz);
    int gridHz() const { return grid_; }
    /** In place (r = nullptr for mono). Returns true when any sample was changed. */
    bool process(float* l, float* r, int n);

    /** Harmonics being subtracted now (gain > 0). */
    int activeHarmonics() const;
    /** Is harmonic k (1 = the fundamental) switched in? */
    bool harmonicOn(int k) const { return k >= 1 && k <= kMaxHarm && h_[k - 1].state == 2; }
    /** The tracked fundamental (Hz): the grid's, plus the loop's offset of the moment. */
    double fundamentalHz() const { return f0_ + fl_; }
    /** The last analysis' prominence of harmonic k over its background (dB), for tests / logs. */
    float prominenceDb(int k) const { return k >= 1 && k <= kMaxHarm ? h_[k - 1].promDb : 0.0f; }

private:
    struct Harm {
        int state = 0;            // 0 idle, 1 shadow (estimating, nothing subtracted), 2 on, 3 releasing
        int hits = 0, miss = 0;
        float promDb = 0.0f;
        float aLr = 0, aLi = 0, aRr = 0, aRi = 0;   // the estimate (half the line's amplitude), per channel — while unpacked
        float nLr = 0, nLi = 0;                     // the narrow (kJudgeHz) estimate (left): what judges the line
        float bLr = 0, bLi = 0, bRr = 0, bRi = 0;   // the fast (kPdHz) estimates: the loop's detector + the fade clamp
        float noise = 0.0f;                         // the background's power in |A|² units (from the analysis)
        float g = 0.0f;                             // switch-in gain 0…1 — while unpacked
        double bqL[4][2] = {}, bqR[4][2] = {};       // the band-stop's biquad states, per channel — while unpacked
        double bqF = 0.0;                           // …and the centre it was designed for (0 = none yet)
        long pN = -1; double pF = 0, pPrev = 0;     // a re-centring under way (designBs_) — while unpacked
        double pq[4][4] = {}, pL[4][2] = {}, pR[4][2] = {};
    };
    double fs_ = 48000.0, fsd_ = 8000.0;
    int D_ = 6, grid_ = 50, K_ = 60;
    double f0_ = 50.0, phi_ = 0.0;    // the grid's tracked frequency; the reference phase at the next sample (wrapped)
    int bootN_ = 0;                   // analyses that have measured f0 before anything locked (they are averaged)
    double fl_ = 0.0;                 // the phase-locked loop's own frequency offset (the wander), Hz
    float alpha_ = 0.0f, beta_ = 0.0f;
    bool wideAll_ = false;            // setWide   // each canceller's amplitude low-pass, and the loop detector's, per sample
    float dg_ = 0.0f;                 // gain ramp per sample
    std::array<Harm, kMaxHarm> h_{};
    // ── the cancellers being run (estimating or subtracting), PACKED structure-of-arrays, padded to a multiple of 4 so
    //    the per-sample loop runs four harmonics abreast (NEON / SSE by the compiler; scalar where there is neither)
    alignas(16) float zr_[kMaxHarm], zi_[kMaxHarm], wr_[kMaxHarm], wi_[kMaxHarm];
    alignas(16) float aLr_[kMaxHarm], aLi_[kMaxHarm], aRr_[kMaxHarm], aRi_[kMaxHarm];
    alignas(16) float nLr_[kMaxHarm], nLi_[kMaxHarm];
    alignas(16) float bLr_[kMaxHarm], bLi_[kMaxHarm], bRr_[kMaxHarm], bRi_[kMaxHarm];
    alignas(16) float g_[kMaxHarm], step_[kMaxHarm];
    // each lane's band-stop: kSec biquads (b0 = b2, b1; a1, a2), its centre (Hz) and its states per channel
    static constexpr int kSec = 4;
    double bq0_[kMaxHarm][kSec], bq1_[kMaxHarm][kSec], bqA1_[kMaxHarm][kSec], bqA2_[kMaxHarm][kSec], bqF_[kMaxHarm];
    double bqL_[kMaxHarm][kSec][2], bqR_[kMaxHarm][kSec][2];
    double bqPrev_[kMaxHarm] = {};
    unsigned char wide_[kMaxHarm] = {}, wideWant_[kMaxHarm] = {};
    alignas(16) float enL_[kMaxHarm] = {}, enR_[kMaxHarm] = {};   // the narrow canceller's rebuilt line, this sample   // what each band-stop removed at the last sample (the switch waits for its zero crossing)
    void designBs_(int q, double fHz);
    void designInto_(double fHz, double* b0, double* b1, double* a1, double* a2) const;
    // a re-centred band-stop settling beside the heard one (designBs_): coefficients, states, centre, samples run (-1 none)
    double pq0_[kMaxHarm][kSec], pq1_[kMaxHarm][kSec], pA1_[kMaxHarm][kSec], pA2_[kMaxHarm][kSec], pF_[kMaxHarm];
    double pL_[kMaxHarm][kSec][2], pR_[kMaxHarm][kSec][2], pPrev_[kMaxHarm] = {};
    long pN_[kMaxHarm] = {}, pSettle_ = 72000;
    unsigned char swapR_[kMaxHarm] = {};
    int pk_[kMaxHarm] = {};           // which harmonic (index into h_) each lane is; -1 = padding
    int nP_ = 0;                      // lanes in use (a multiple of 4)
    void unpack_();
    void pack_(bool fromLanes = true);
    // ── the analysis on the input, decimated to ~8 kHz (linear-phase FIR)
    static constexpr int kTaps = 63;
    std::vector<float> fir_, hl_;     // taps; history 2 × kTaps (linear buffer, no modulo in the dot product)
    int hPos_ = 0, dPhase_ = 0;
    int nA_ = 16384, hopA_ = 8192;
    std::vector<float> ring_, lin_, win_, pw_, tmp_;
    std::vector<cf32> spec_;
    std::unique_ptr<RealFFT> fft_;
    int rPos_ = 0, rSince_ = 0, rFill_ = 0;
    bool pwFresh_ = true;             // pw_ (the averaged spectrum) has no history yet
    // ── the phase-locked loop
    int pllN_ = 480, pllCount_ = 0;
    void analyse_();
    void pll_(double T);
};

} // namespace vibedsp

// ★★★ b103 C API (mains_notch.cpp): the apps' ELECTRIC NOTCH on plain audio
extern "C" {
void* vibe_mainsnotch_create(int sr);
void  vibe_mainsnotch_destroy(void* h);
void  vibe_mainsnotch_process(void* h, float* l, float* r, int n, int hz, int wide);
}

