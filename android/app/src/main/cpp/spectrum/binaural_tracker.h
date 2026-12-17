// VibeSDR — BINAURAL TUNING's per-frame driver, native. The JS it replaces, step for step:
//   · src/services/binauralOffset.ts — binauralPlan, spreadKindFor, spectrumOffset, SsbCoarse, coarseVoiceOverlap,
//     BinauralTracker (+ the 12-17 scratch/sortedHead: one reused buffer, same values, same order);
//   · src/services/binauralModes.ts — sigFamily, OnSignalGate (the hand-over to the server's Binaural AM / I/Q);
//   · src/screens/SDRScreen.tsx onSpectrum's binaural block (12-17: L10741–10754) — BinauralFrameDriver below.
//
// ★★★ Stuart uses binaural tuning daily ("the main things to keep an eye on", 12-17): the audio engine must receive the
//   SAME calls with the SAME values in the SAME order as from the JS. scripts/parity_trackers_dump.ts drives the REAL TS;
//   test_binaural_tracker.cpp replays it here and demands identical sink calls (exact doubles). Every rule's reason is
//   written beside the TS original — read it there before changing anything here, and change both.
//
// ★ The sink is what the audio engine exposes (vibedsp/binaural.h's C API on a BinauralTuning handle) — binaural_sink.h
//   holds the concrete one (CBinauralSink). The interface takes the values AS THE JS PASSED THEM (doubles); the bridge's
//   own conversions (float for offset / dead / full / spread edges, int for source / hint / kind) are the sink's job,
//   exactly as VibePowerModule.swift / VibeStreamModule.kt do them today.
//
// Not thread-safe: one thread steps it (the meter core's, once per spectrum frame); reset() / setStereo() on that thread.
// No allocation per frame once warm (SsbCoarse's cells reallocate on a retune / zoom, as the JS's typed arrays did).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace vibespec {

// ── binauralOffset.ts constants ──
constexpr int kBinSrcNone = 0, kBinSrcGiven = 1, kBinSrcSsbUsb = 2, kBinSrcSsbLsb = 3;            // BIN_SRC_*
constexpr int kBinStereoMono = 0, kBinStereoLocked = 1, kBinStereoUnknown = 2, kBinStereoBinFoldAm = 3;   // BIN_STEREO_*
constexpr int kBinSpreadOff = 0, kBinSpreadUsb = 1, kBinSpreadLsb = 2, kBinSpreadCwUpper = 3, kBinSpreadCwLower = 4;
constexpr double kBinSpreadEdgeLo = 50, kBinSpreadEdgeHi = 2700;   // BIN_SPREAD_EDGES = sdrProtocol MODE_BANDWIDTHS.usb
constexpr double kBinDialMoveHz = 2, kBinDeadHz = 15, kBinDeadSsbHz = 50, kBinFullSsbHz = 1000, kBinFullNarrowHz = 300;

/** binauralStereoHint(iq, onSignal). */
inline int binauralStereoHint(bool iq, bool onSignal) { return kBinStereoBinFoldAm + (iq ? 1 : 0) + (onSignal ? 2 : 0); }

enum class BinauralKind : uint8_t { None, Ssb, Peak, Centroid };
struct BinauralPlan { BinauralKind kind; int source; double deadHz, fullHz, refHz; };
BinauralPlan binauralPlan(std::string_view mode, double lo, double hi, double binHz);
int spreadKindFor(std::string_view mode, double lo, double hi);

/** binauralOffset.ts SpecGeom: the bins' ACTUAL centre (trueCenterHz ?? centerHz) and span (trueBwHz ?? bwHz), the dial,
 *  the passband edges relative to the dial (Hz). */
struct SpecGeom { double centerHz = 0, bwHz = 0, tuneHz = 0, lo = 0, hi = 0; };
struct OffsetReading { bool ok = false; double hz = 0; };

/** spectrumOffset(bins, g, kind, refHz) — `kind` Peak or Centroid (others → no reading). */
OffsetReading spectrumOffset(const float* bins, size_t n, const SpecGeom& g, BinauralKind kind, double refHz = 0);
/** coarseVoiceOverlap(carrierHz, lsb, g). */
double coarseVoiceOverlap(double carrierHz, bool lsb, const SpecGeom& g);

struct CoarseReading { bool ok = false; double carrierHz = 0; bool bound = false; double secondHz = 0; /* NaN = none */ };

/** binauralOffset.ts SsbCoarse — the SSB voice's carrier from the waterfall. */
class SsbCoarse {
public:
    static constexpr double kMaxBinHz = 250;   // SsbCoarse.maxBinHz = COARSE_CROWD_MAX_BIN_HZ
    void reset();
    CoarseReading onFrame(const float* bins, size_t n, const SpecGeom& g, bool lsb);
    bool separate(double c1, double c2, bool lsb) const;
private:
    double gridHz_ = 0, startHz_ = 0;
    std::vector<double> pow_, hold_, npow_, nhold_;
    std::vector<uint16_t> cnt_, ncnt_;
    double floorNow_ = 0;
    bool hasLastG_ = false;
    SpecGeom lastG_;
    std::vector<double> found_ov_, found_c_;
    std::vector<int> edges_;
};

/** binauralOffset.ts BinauralSink — the audio engine's binaural setters, values as the JS passed them. */
struct BinauralSink {
    virtual ~BinauralSink() = default;
    virtual void setBinauralSource(int source, double deadHz, double fullHz) = 0;
    virtual void setBinauralOffset(double hz, bool valid) = 0;
    virtual void setBinauralStereo(int hint) = 0;
    virtual void setBinauralDial(double hz) = 0;
    virtual void setBinauralSsbHint(double carrierHz, bool valid) = 0;
    virtual void setBinauralSsbHint2(double carrierHz, bool valid) = 0;
    virtual void setBinauralSpread(int kind, double edgeLoHz, double edgeHiHz) = 0;
};

/** binauralOffset.ts BinauralTracker. */
class BinauralTracker {
public:
    static constexpr double kHoldMs = 1500, kAmHoldMs = 8000, kPeakJumpBins = 3, kPeakJumpMinHz = 60, kPushMs = 100;
    static constexpr int kPeakPersist = 10, kSecondMinFrames = 5;
    static constexpr double kCoarseHoldMs = 4000, kSecondMinOverlapHz = 600;

    explicit BinauralTracker(BinauralSink* sink) : sink_(sink) { reset(); }
    void setSink(BinauralSink* sink) { sink_ = sink; }
    /** Forget everything (the setting switched off / on, a new connection): the next frame states it all afresh. */
    void reset();
    void setStereo(int hint);
    /** One spectrum frame; `mode` = the demod's ('dab' while DAB is on — SDRScreen passes that), `now` ms. */
    OffsetReading onFrame(const float* bins, size_t n, const SpecGeom& g, std::string_view mode, double now);

    /** A signal in the passband on the last frame — OnSignalGate's "present". */
    bool present = false;
    /** Test instruments (the JS's firstHz / secondHz): the waterfall's voices as last judged, NaN = none. */
    double firstHz = 0, secondHz = 0;

private:
    void coarseFrame(const float* bins, size_t n, const SpecGeom& g, bool lsb, double now);
    struct Seen { double hz, at; int n; };
    BinauralSink* sink_;
    double peakAbs_, peakCand_; int peakCandN_;
    int spreadSent_;
    SsbCoarse coarse_;
    int coarseKey_;   // -1 = '' · 0 = 'usb' · 1 = 'lsb'
    double coarseHz_, coarseAt_, coarseSentHz_; bool coarseSentOk_; double coarseSentAt_;
    std::vector<Seen> seen_;
    double secondSentHz_; bool secondSentOk_; double secondSentAt_;
    bool srcHas_; int srcSource_; double srcDead_, srcFull_;   // srcKey `${source}|${round(dead)}|${round(full)}` ('' = !srcHas_)
    double dial_; int stereo_;
    double smooth_, lastOkAt_, sentHz_; bool sentOk_; double sentAt_;
};

// ── binauralModes.ts ──
enum class SigFamily : uint8_t { None, Am, Iq };
SigFamily sigFamily(std::string_view mode);
struct SigView { double binHz = 0, passHz = 0; };

/** binauralModes.ts OnSignalGate — when Binaural Tuning hands the ears to the server's Binaural AM / I/Q. */
class OnSignalGate {
public:
    static constexpr double kAmEnterHz = 30, kAmExitHz = 80, kAmEnterMs = 300, kAmEnterBins = 0.6, kAmMinBins = 4,
                            kAmCoarseRestMs = 500, kRestMs = 1000, kMoveHz = 2;   // ON_SIGNAL
    bool on = false;
    OnSignalGate() { reset(); }
    void reset();
    bool step(SigFamily fam, double dialHz, OffsetReading carrier, bool present, double now, const SigView* view);
private:
    bool lock(double dial) { on = true; lockDial_ = dial; candAt_ = __builtin_nan(""); return true; }
    SigFamily fam_;
    double dial_, restAt_, candAt_, lockDial_;
};

/**
 * SDRScreen onSpectrum's binaural block (L10741–10754), whole: the tracker's frame, then — while the server makes binaural
 * audio (binServerRef.live) — the on-signal gate and the stereo hint it implies. Call only while binaural tuning is LIVE
 * (`binauralRef.current`) and the frame has bins (`hasBins`).
 *  ★ The JS read Date.now() twice (inside onFrame, then for the gate) — here one `nowMs` serves both (≤ 1 ms apart there).
 *  The rest of SDRScreen's binaural wiring stays where it is and calls in: on `binauralLive` changing → gate.reset() +
 *  tracker.reset() (and, when going off, the sink's setBinauralSource(0, 15, 300) + setBinauralSpread(0, 50, 2700));
 *  the stereo-hint effect → tracker.setStereo(hint) (binauralStereoHint(iq, gate.on) while the server's pair is live).
 */
struct BinauralFrameIn {
    const float* bins = nullptr; size_t nBins = 0;
    SpecGeom geom;                 // centre/span = s.trueCenterHz ?? s.centerHz / s.trueBwHz ?? s.bwHz; tune = s.frequency;
                                   // lo/hi = s.bandwidthLow / s.bandwidthHigh
    std::string_view trackerMode;  // dabOnRef.current ? 'dab' : s.mode
    std::string_view statusMode;   // s.mode (sigFamily reads it — NOT the 'dab' substitute)
    double dialHz = 0;             // Number(s.frequency)
    bool serverLive = false;       // binServerRef.current.live
    bool serverIq = false;         // binServerRef.current.iq
    double nowMs = 0;
};
struct BinauralFrameDriver {
    BinauralTracker tracker;
    OnSignalGate gate;
    explicit BinauralFrameDriver(BinauralSink* sink) : tracker(sink) {}
    /** Returns the tracker's reading (`r`); gate.on is the hand-over state after the frame. */
    OffsetReading step(const BinauralFrameIn& in);
};

}  // namespace vibespec
