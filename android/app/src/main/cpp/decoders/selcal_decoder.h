// decoders/selcal_decoder.h — SELCAL, the aeronautical selective call (V12, 2026-10-31).
//
// ★★★ THE STANDARD: ICAO Annex 10, Volume III, Part II, Chapter 3 as amended by Amendment 91 (adopted 6 November 2020,
//     applicable 3 November 2022) — its text reproduced in ICAO's own, freely published working paper "Amendment 91 to
//     Annex 10 Volume III on Selective Calling Codes" (APAC CNS SG/28, WP/21, 2024, icao.int), read 2026-10-31:
//       • "two consecutive tone pulses, with each pulse containing two simultaneously transmitted tones";
//       • pulses "1.0 plus or minus 0.25 seconds", "separated by an interval of 0.2 plus or minus 0.1 second";
//       • tones held to ±0.15 %; the two tones within 3 dB;
//       • Table 3-1: 32 tones, Red A–S (A–H, J–M, P–S — 312.6 … 1479.1 Hz) and, from 3 November 2022 ("SELCAL32"),
//         Red T–Z and 1–9 (329.2 … 1557.8 Hz), spaced by log⁻¹ 0.0225 (5.3 %) "to avoid … harmonic combinations".
//     The code is written as the two pulses' designations, "AB-CD". Within a pulse the order is ours: by Table 3-1's
//     order (A…S, then T…9). A designation does not repeat within a code (assignment practice; a pair with the same
//     tone twice cannot be a pulse anyway).
//
// ★★ THE RECEIVER (rewritten b101, 2026-12-02 — the old one missed both calls of a clean Shannon recording, see below):
//    audio at any rate (the host gives 48 kHz) is box-averaged to 8 kHz; every 50 ms a 200 ms Hann window goes through
//    one 4096-point real FFT (PFFFT, SIMD; 1.95 Hz bins). Each tone's level is the bin nearest (its frequency + a DIAL
//    OFFSET), the dial searched −20 … +20 Hz in 2 Hz steps (a mistuned SSB dial moves every tone by the same Hz). A tone
//    off on its own (the transmitter: ±0.15 %) is read on the window's main lobe (−3 dB at ±3.6 Hz).
//    • A STRICT window: at some dial offset, the two strongest tones ≥ 9 dB over the floor (the median of the 32), within
//      15 dB of each other, the third ≥ 8 dB under the weaker, and the pair ≥ 30 % of the energy ABOVE THE NOISE in 250–2700 Hz (PURITY:
//      a call is two tones and nothing else; WEFAX, AM music and voice spread theirs). Offsets compared by the weaker
//      tone's level; within 1 dB of each other → the pair whose two tones are off by the same Hz (one dial), then the
//      offset nearest the last code's dial.
//    • A PULSE = a run that starts on a strict window, KEYED (both tones ≥ 6 dB lower just before: steady carriers on two
//      tones are no pulse), and goes on while its pair is still the two strongest near its offset (the weaker ≥ 6 dB over
//      the floor, whatever the balance) or one of its tones is still the strongest (≥ 9 dB: the other in a fade under
//      the noise), up to two windows bridged. Each strict window inside it VOTES for its reading — a low pair and its
//      SELCAL32 neighbours read through another offset are the same tones — and the pulse is labelled by the most-chosen.
//      Measured 0.7–1.6 s (ICAO 1.0 ± 0.25, and a little), ≥ 60 % of its windows reading its pair and ≥ 40 % strict
//      (a call: 85–100 %; music on AM: ≤ 35 %).
//    • A CODE = two pulses with four different tones, their dial offsets within 6 Hz, ≤ 0.65 s between the two pulses'
//      windows' centres (≈ the gap ± 0.1 s: ICAO's 0.2 ± 0.1 s, and real ground stations' ≲ 0.05 s). While the first
//      waits for its second, ITS tones are left out of every reading — a tone that rings on into the second pulse (a
//      tail: Stuart's 17:38 waterfall) is neither half of a pair nor a "third tone". One report per code per 20 s.
// ★★ WHY THE OLD RECEIVER MISSED REAL CALLS (Stuart, 12-02, Shannon Aeradio 4651 kHz, HR-MQ and GJ-DS, 95 % of the energy
//    in the pair, the web panel showing "tones…" and no code): it asked EVERY window for the two tones within 6 dB of each
//    other and the third 8 dB down. Over HF the pair was 3–12 dB apart for most of each pulse and 15–32 dB apart in a
//    selective fade, so each pulse broke into runs of 0.1–0.4 s — too short to be pulses (the "tones…" state is any one
//    window). JR-AQ at 17:37 decoded: a better-balanced pair. Balance is now asked of the windows that make a pulse
//    strict (15 dB), and a pulse holds through its fades.
// ★★ THE DIAL: every code right to ±10 Hz; beyond, a pulse of two LOW tones (below ≈ 530 Hz) mistuned 12–20 Hz is all but
//    the pulse of their SELCAL32 neighbours tuned right (A+16.6 = T) — measured, those few are missed, never misread.
// ★ COST: one 4096-point real FFT 20 times a second + 2 × 21 × 32 reads a window: ≈ 0.5 ms per second of 48 kHz audio on
//   an M-series Mac (incl. the test's noise generator) — under the old 96 Goertzels.
#pragma once
#include <complex>
#include <functional>
#include <string>
#include <vector>

namespace vibe {

class SelcalDecoder {
public:
    struct Code { std::string code; float pulse1 = 0, pulse2 = 0, gap = 0; float snrDb = 0; };
    explicit SelcalDecoder(double rateHz);
    ~SelcalDecoder();
    SelcalDecoder(const SelcalDecoder&) = delete;
    SelcalDecoder& operator=(const SelcalDecoder&) = delete;
    /** The demodulated audio (real), any rate. */
    void feed(const float* x, int n);
    /** ★★ The decoder tap's ANALYTIC audio (vibe_hf_iq.h HfIqFront: a tone heard at a Hz sits at +a Hz; 12 kS/s): only the
     *  positive frequencies are read, so nothing of the other sideband is folded in. Feeding one or the other resets. */
    void feedAnalytic(const std::complex<float>* z, int n, double rateHz);
    std::function<void(const Code&)> onCode;
    std::function<void(int)> onState;   ///< 0 listening · 1 a pulse is sounding

    static constexpr int kTones = 32;
    static constexpr int kDials = 21;   ///< dial offsets −20 … +20 Hz, 2 Hz apart
    /** The dial offset (Hz) of the last code (diagnostics + tests). */
    double dialHz() const { return dialEst_; }
    static const double kHz[kTones];
    static const char kName[kTones];    ///< 'A' … 'S', 'T' … 'Z', '1' … '9'
    /** Table 3-1's index of a designation, or −1. */
    static int indexOf(char c);

private:
    void window();
    void setup_(double rateHz, bool cplx);
    bool cplx_ = false; double inRate_ = 0;
    struct Pick { int x1[kDials], x2[kDials]; float q1s[kDials], q2s[kDials], weak[kDials]; bool strict[kDials]; int bestD = -1; };
    struct Cand { int a = -1, b = -1, d = 0; float snr = 0, weak = 0; };
    Pick pick_(int m0, int m1, int m2, int m3) const;   ///< the tones m0…m3 (−1 = none) left out
    void step(const Cand& same, const Cand& next, int cont);
    void vote(const Cand& c);
    void lead_();
    float purity_(int d, int a, int b) const;
    float band_ = 1.f;                  // this window's energy in 250–2700 Hz
    float noiseBin_ = 0.f; int bandBins_ = 1;   // ★ its noise per bin (the 20th percentile / 0.223) and its bins — purity_
    std::vector<float> noiseSort_;
    struct Vote { int a, b, d, n; float snr, best; };
    static constexpr int kVotes = 6;
    Vote votes_[kVotes]; int nVotes_ = 0; int curPair_ = 0;   // + windows where its pair was the two strongest, not strict   // ★ the readings of the run's strict windows (its label = the most chosen)
    bool onsetOk(int a, int b, int d) const;
    double fs_;
    int dec_ = 6, decN_ = 0; float decAcc_ = 0;
    int N_ = 1600, hop_ = 400;
    std::vector<float> hann_, ring_; int rPos_ = 0, filled_ = 0, sinceHop_ = 0;
    // the FFT (PFFFT; aligned buffers owned here)
    void* fft_ = nullptr; float* fin_ = nullptr; float* fout_ = nullptr; float* work_ = nullptr;
    std::vector<float> pow_;            // |X|² per bin (kFft / 2)
    std::vector<int> bin_;              // per (dial offset, tone): the bin read
    float tone_[32 * 21];               // per (dial offset, tone): the strongest bin in its range
    std::vector<float> hist_; int histPos_ = 0, histN_ = 0;   // the last windows' tone_ (a pulse's onset)
    double t_ = 0;
    double dialEst_ = 0;                // ★ the dial offset (Hz) the last code was heard on — breaks ties
    // pulse tracking (the run being followed)
    int curA_ = -1, curB_ = -1, curD_ = 0; double curStart_ = 0, curEnd_ = 0, curSeen_ = 0; int curStrict_ = 0;
    float snrAcc_ = 0, curBest_ = 0;
    // the last complete pulse, waiting for a second
    int pA_ = -1, pB_ = -1, pD_ = 0; double pStart_ = 0, pEnd_ = 0; bool havePulse_ = false; float pSnr_ = 0;
    std::string last_; double lastT_ = -1e9;
    int state_ = 0;
};

} // namespace vibe
