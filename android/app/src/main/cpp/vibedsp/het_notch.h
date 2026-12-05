// het_notch.h — ★★ b101 THE WHISTLE NOTCH: a carrier-aware heterodyne canceller for the AM family (Stuart, 2026-12-04).
//
// ★★★ WHAT. On short wave a broadcast station's neighbours sit 5 kHz either side (6135 / 6145 beside 6140), and in a wide
//     AM passband each neighbour's CARRIER beats with ours: a thin whistle at |f_neighbour − f_carrier| — ~5 kHz — that
//     fades in and out with the neighbour's QSB and drifts a few to ~30 Hz as the transmitters (and SAM's lock) wander.
//     Measured on Stuart's 6140 kHz SAM recording (12-04): 35–43 dB above its neighbourhood, at 5015–5022 / 4978–4985 Hz.
//     The old Auto Notch (decoders/auto_notch.cpp, an LMS line enhancer) removes it, but it hunts ANY steady tone — a held
//     note of music included — so on AM music it does damage. It stays exactly as it is for SSB voice, where it is excellent.
// ★★★ CARRIER-AWARE: IT ONLY ACTS WHERE A CARRIER EXPLAINS THE TONE. The receiver has what the audio alone does not: the
//     channel IQ, where a neighbour's carrier is a strong narrow line on ONE side of ours. Two gates, both required:
//       (1) the IQ shows a neighbour carrier — a line ≥ kIqLineDb over its ±300 Hz neighbourhood, NOT mirrored by an equal
//           line the other side of our carrier (our own programme is double-sideband: a held note appears on both sides,
//           a neighbour's carrier on one), persisting ≥ kConfirmS. Two neighbours CAN sit symmetric (both on the 5 kHz
//           grid); a mirrored pair is believed only after kMirrorConfirmS and only if it is INCOHERENT — a held note of our
//           own programme keeps a fixed phase against our carrier (U·L·conj(C)² holds still), two independent carriers
//           do not (kMaxCoherence);
//       (2) the tone it predicts — |f_neighbour − f_carrier|, on the sideband(s) the detector reproduces (SAM-U / ECSS-U
//           hear only neighbours above, -L only below) — is really in the AUDIO, standing ≥ kEngageDb over its ±300 Hz
//           neighbourhood (released below kReleaseDb: QSB).
//     No carrier → nothing. Music without a carrier behind it is never touched.
// ★★ THE CANCELLER, NOT A STATIC NOTCH. A drifting tone escapes a fixed 20 Hz notch (3 Hz off centre is only ~12 dB). Each
//    tone gets a phase-locked canceller: an oscillator at the tone, the tone's complex amplitude estimated through a 10 Hz
//    low-pass (≈ a 25 Hz-wide notch), subtracted; a frequency-locked loop on the amplitude's rotation follows the drift, and
//    the audio measurement snaps it back if it ever strays. Up to kMaxTones in cascade (one per neighbour). Engage / release
//    are 40 / 100 ms gain ramps — never a click.
// ★★★ BIT-IDENTICAL WHEN IT DOES NOTHING. With no engaged canceller the samples are not written at all (a canceller still
//     converging runs in the shadow and touches nothing). A clean signal, a station without a neighbour, and music with no
//     carrier behind it are exactly the audio they were before — test-het-notch proves it through the real RxPipeline.
// ★ COST. One complex FFT of the channel (≈3 Hz bins) every ~0.15–0.3 s; one 16k real FFT of the audio every 0.17 s ONLY
//   while a neighbour carrier is confirmed; ~25 flops a sample per engaged canceller. No allocation on the audio path.
// ★ estimate(): what the last process() subtracted from the left/mono channel (nullptr when nothing was) — the shared dial
//   adds it back for a listener who switched the notch off (local_sdr_shim.cpp onAudioFxPerListener).
#pragma once
#include "vibedsp.h"
#include <array>
#include <memory>
#include <vector>

namespace vibedsp {

class HetNotch {
public:
    enum class Sides : uint8_t { Both, Upper, Lower };
    static constexpr int   kMaxTones = 4;
    static constexpr int   kMaxCarriers = 16;
    static constexpr float kIqLineDb = 15.0f;        // a neighbour carrier's prominence in the channel IQ
    /* ★★ b102 13 dB, not 10 (Stuart 12-05, 1368 kHz "NOTCH 2016 Hz" mid-song): under SELECTIVE FADING one sideband of our
     *  own programme sits up to ~12 dB under the other, and a held note read as one-sided. A neighbour's carrier stands
     *  35–43 dB over its mirror (6140 kHz, 12-04): 13 dB keeps every real one. */
    static constexpr float kMirrorDb = 13.0f;        // stronger than its mirror by this = one-sided = not our programme
    /* ★★ b102 A CARRIER MOVES SMOOTHLY: a line is believed only after kStableS, and only if, from its birth until then, it
     *  never stepped more than kMaxStepHz from one IQ frame to the next (~0.15–0.3 s) nor spread more than kMaxWanderHz
     *  in all. A transmitter / SAM's lock drift smoothly (the test's ±15 Hz over 20 s is ≤ 1.5 Hz a frame); a sequence of
     *  programme notes steps. Stuart's ask was "~6 Hz over seconds": a smooth 6 Hz/s drift passes, a 6 Hz jump does not. */
    static constexpr float kMaxStepHz = 3.0f, kMaxWanderHz = 20.0f, kStableS = 2.0f;
    static constexpr float kConfirmS = 1.2f;         // a one-sided line must persist this long (a note rarely holds)
    static constexpr float kDomHz = 1500.0f;         // …and stand kDomDb over every other one-sided line this close
    static constexpr float kDomRatio = 0.25f;        //    (6 dB: the notes of the neighbour's own programme)
    static constexpr float kMirrorConfirmS = 2.5f;   // a mirrored pair: only after this long…
    static constexpr float kMaxCoherence = 0.4f;     // …and only while it is incoherent (not our own double sideband)
    /* ★★ b102 …and only as far out as two neighbours can really sit symmetric (the 5 / 9 / 10 kHz grids): a balanced pair at
     *  ±699 / ±437 / ±3138 Hz on Caroline 648 (held notes — the selective-fade phase made them read incoherent) engaged
     *  the notch on clean programme. */
    static constexpr float kMirrorMinHz = 4000.0f;
    static constexpr float kEngageDb = 15.0f;        // the predicted tone over its ±300 Hz neighbourhood, in the audio
    static constexpr float kReleaseDb = 9.0f;
    static constexpr float kMinHz = 400.0f, kMaxOffHz = 10500.0f;
    static constexpr float kSearchHz = 45.0f;        // the audio peak may sit this far from the IQ's prediction
    // the canceller's amplitude low-pass (≈ half the notch's width: 25 Hz), and the FLL's gain per 32-sample block — chosen
    // on Stuart's 6140 kHz IQ (12-04): 6 / 10 / 12.5 / 15 / 20 Hz gave a median −23 / −28 / −31 / −32 / −35 dB whistle for
    // 4–6 kHz music −0.03 / −0.06 / −0.07 / −0.13 / −0.22 dB; 12.5 Hz is the 20–30 Hz-wide notch asked for
    static constexpr float kLpHz = 12.5f;
    static constexpr double kFll = 0.05;

    HetNotch();
    ~HetNotch();
    /** The audio rate process() runs at. Resets everything. */
    void configure(double audioFs);
    /** Forget every carrier and tone (a retune, a mode change). The next process() is untouched until evidence returns. */
    void reset();
    void setSides(Sides s) { sides_ = s; }
    /** The listener's audio edge (Hz; 0 = none): a beat above it is outside what they hear — left alone. */
    void setAudioEdgeHz(float hz) { edgeHz_ = hz; }
    /** The demodulator's channel IQ, its carrier near 0 Hz (the AM family's channel before demodulation). */
    void feedIq(const cf32* iq, int n, double chFs);
    /** In place on the demodulated audio (r = nullptr for mono). Returns true when any sample was changed. */
    bool process(float* l, float* r, int n);
    /** What the last process() subtracted from l (n samples), or nullptr when it changed nothing. */
    const float* estimate() const { return estValid_ ? est_.data() : nullptr; }

    /** Tones being cancelled now (gain > 0). */
    int activeTones() const;
    /** The most prominent active tone's audio Hz, negative when its neighbour is BELOW our carrier; 0 = none. */
    float strongestHz() const;
    /** Confirmed neighbour carriers (IQ gate open), for tests / logs. */
    int confirmedCarriers() const;

    /** EVALUATION ONLY (tools on audio recordings, which have no IQ): the IQ gate is replaced by these predicted audio
     *  frequencies (signed: <0 = a neighbour below). Empty + forced=false = the IQ, as in the receiver. */
    void setForcedPredictions(const std::vector<float>& hz, bool forced = true) { forced_ = forced; forcedHz_ = hz; }

private:
    /** A line in the channel IQ. asym: how often it stood kMirrorDb over its mirror. q / qAbs: the running mean of
     *  U·L·conj(C)² (the line, its mirror, our carrier) and of its magnitude — our own programme is double-sideband, so
     *  for a held note that product holds still (coherence → 1); two independent neighbours make it spin (→ 0). */
    struct Carrier { float off = 0; float age = 0; float asym = 0; float p = 0; int miss = 0; bool live = false; bool believed = false;
                     float offLo = 0, offHi = 0, maxStep = 0;   // ★★ b102 before belief: range, largest frame step
                     std::complex<double> q{}; double qAbs = 0; bool confirmed() const; };
    struct Canc {
        bool live = false;
        int state = 0;                 // 0 shadow (converging, untouched), 1 on, 2 releasing
        double pr = 1, pi = 0, wr = 1, wi = 0, omega = 0;
        double fMeas = 0;
        float aLr = 0, aLi = 0, aRr = 0, aRi = 0, prevR = 0, prevI = 0;
        float g = 0, promDb = 0;
        int preroll = 0, low = 0, miss = 0, side = 1, blk = 0;
        bool seen = false;
    };
    double fs_ = 48000.0;
    Sides sides_ = Sides::Both;
    float edgeHz_ = 0.0f;
    // ── IQ analysis
    double iqFs_ = 0.0;
    int nIq_ = 0, hopIq_ = 0, iqFill_ = 0;
    std::vector<cf32> iqBuf_, iqIn_, iqOut_;
    std::vector<float> iqWin_, iqP_, tmp_;
    std::vector<double> lnSum_;
    std::unique_ptr<ComplexFFT> iqFft_;
    std::array<Carrier, kMaxCarriers> car_{};
    void initIq_(double chFs);
    void analyseIq_();
    // ── audio analysis
    static constexpr int kNa = 16384, kHopA = 8192;
    std::vector<float> aRing_, aLin_, aWin_, aP_;
    std::vector<cf32> aOut_;
    std::unique_ptr<RealFFT> aFft_;
    int aPos_ = 0, aSince_ = 0, aFilled_ = 0;
    void analyseAudio_();
    // ── cancellers
    std::array<Canc, kMaxTones> canc_{};
    float alpha_ = 0.0f, dgOn_ = 0.0f, dgOff_ = 0.0f;
    int prerollN_ = 0;
    std::vector<float> est_;
    bool estValid_ = false;
    bool forced_ = false;
    std::vector<float> forcedHz_;
    void startCanc_(Canc& c, double hz, int side, float prom);
};

} // namespace vibedsp
