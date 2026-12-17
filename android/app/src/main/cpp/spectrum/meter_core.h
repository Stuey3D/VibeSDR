// VibeSDR — MeterCore: the SIGNAL METER, native (12-17, Stuart: "make EVERYTHING native … the SNR bar can remain fluid").
//
// ★★★ WHAT THIS IS: SDRScreen.tsx's per-frame meter block (onSpectrum, L10794–11178), the scaled bus (ControlsBar.tsx
//   useScaledMeterBus L1950–1963 + constants/meters.ts scaleMeterValues L463–470), the mode box's reading (ControlsBar
//   meterText L397 → meters.ts formatReading / sMeterText L405–419, useModeReading L1396–1431) and the NR badge
//   (SDRScreen L2652–2668 + constants/nrBadge.ts nrBadgeText) — ported line for line, in DOUBLES (JS numbers are
//   doubles), every constant the JS's. scripts/parity_meter_dump.ts runs the REAL TS modules over thousands of frames
//   and test_meter_core.cpp replays them here, field by field.
// ★★★ FEEL IS SACRED: one step per spectrum frame, as the JS (never throttled, never coalesced). The JS's
//   pacedSignalEmit (SDRScreen L5859–5887) is NOT ported: it held a reading that arrived < ¾ of the usual gap after the
//   last one, because RN delivered bunched frames to JS together and the bus re-rendered React per emit. Natively each
//   frame is stepped on the socket thread AS IT ARRIVES and the renderer samples the board on its own display link —
//   a bunched pair simply means the renderer sees the newer one; nothing leaps, nothing is held.
// ★★ AUTO SQUELCH is another module (a pure class ported by the auto-squelch work): the core calls an injected
//   AutoSqlHook exactly where the JS ran its tracker (L10949–11059) and draws the threshold it returns.
//
// Threading: MeterCore itself is single-threaded and pure (the parity test drives it directly). MeterHub (bottom) is
// the process's one instance behind a mutex: the socket thread steps it, JS pushes settings, audio threads push levels.
#pragma once
#include "meter_state.h"
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>

namespace vibespec {

// sigMeterModel.ts MeterBackend (meterBackendOf order: icom > kiwi > owrx > vibe(isLocal) > ubersdr)
enum : uint8_t { kBkVibe = 0, kBkKiwi = 1, kBkOwrx = 2, kBkIcom = 3, kBkUber = 4 };
// sigMeterModel.ts SignalMode / meters.ts MeterUnit (the SDR screen: no 'dbf')
enum : uint8_t { kModeSnr = 0, kModeSmeter = 1, kModeDbfs = 2 };
// sigMeterModel.ts SqlGate
enum : uint8_t { kGateLevel = 0, kGateSnr = 1, kGateNone = 2 };

/** A channel slot: SDRStatus's frequency / mode / bandwidthLow / bandwidthHigh (or VfoABInfo.other). */
struct MeterChan {
    double frequency = 0, lo = 0, hi = 0;
    char mode[12] = {0};
};

/** What only changes on a user action — pushed by JS (__vibeMeterConfig). Names = the SDRScreen refs they mirror. */
struct MeterConfig {
    // which backend (SDRScreen isLocal / isKiwi / isOwrx / !!icomRef.current)
    bool isLocal = false, isKiwi = false, isOwrx = false, icom = false;
    uint8_t signalMode = kModeSnr;      // signalModeRef
    double visualGain = 0;              // visualGainRef (the trim, dB)
    // each backend's squelch threshold, its own units and off sentinel (sqlThrOf, SDRScreen L6399)
    double hwSquelch = -999;            // hwSquelchRef (VibeServer, raw dBFS; VS_SQL_OFF = −999)
    double kiwiSq = -130;               // kiwiSqDbmRef
    double owrxSq = -150;               // owrxSquelchRef
    double snrSq = -999;                // snrSquelchRef (UberSDR)
    bool sqlDragging = false;           // sqlDraggingRef (freezes the floor EMA)
    bool sqlAuto = false;               // sqlAutoRef (VFO A / the one VFO)
    bool sqlBAuto = false;              // sqlBAutoRef
    double autoMargin = 0;              // sqlAutoMarginRef (handed to the hook)
    // VFO A/B (abInfoRef / abActiveRef) — only read on a VibeServer
    bool abOn = false, abActiveB = false;
    double squelchB = -999;             // abNow.squelchB
    bool abOtherValid = false; MeterChan abOther;   // abNow.other
    bool appActive = true;              // appActiveRef: backgrounded frames step but do not publish (L11166)
    // the NR badge (SDRScreen L2652–2668, L5424)
    double hwNrLevel = 0;               // 0..20 (the app's unit; ×5 = %)
    bool hwNrAuto = false;              // Adaptive NR on
    bool serverNrOn = false;            // a server's own NR (UberSDR / Kiwi) → "S:NR"
    bool hwClientNr = false;            // hwClient() has nrLive (a VibeServer adapter)
    bool nrRouteClient = false;         // nrRouteNow() === 'client' (the phone's own VoiceNR adapts)
    bool noBar = false;                 // the meter face has no bar (LED VU / ANALOGUE): ADC overload shows "OVER"
    MeterChan chan;                     // the tuned channel (status.frequency, mode, bandwidthLow/High)
    int sinkId = -1;                    // which native spectrum socket steps the meter (−1 = any)
};

/** The time-varying feeds that are not the frame: a VibeServer's `sig` (VibeServerWsClient fields, L2944–2967 + L1101,
 *  L1139, L1180), UberSDR's audio signal (SDRScreen L8965–8974), a Kiwi/OWRX S-meter (L10168), an Icom (L10120). */
struct MeterFeeds {
    // VibeServerWsClient
    double sigChanDb = NAN, sigAt = 0, sigCalDb = 0, sigOvlDbfs = NAN, sigAdcOvlAt = 0, sigFloorDb = NAN;
    double sigSnrDb = NAN, sigSnrPkDb = NAN, sigNrLive = NAN;
    double sigChanADb = NAN, sigChanBDb = NAN, sigVfoAt = 0;
    double vfoBWatchLvl = NAN;          // vfoB(ab.state).lvl (the `watch` message's B level; NaN = none)
    double clientNrLive = NAN, clientNrAt = 0;   // clientNrState(uuid).live / liveAt
    // SDRScreen refs (null = has* false)
    bool hasAudioSnr = false; double audioSnr = 0;     // audioSnrRef
    bool hasAudioDbfs = false; double audioDbfs = 0;   // audioDbfsRef
    bool hasSmeter = false; double smeterDbm = 0;      // owrxSmeterRef
    bool hasIcomDbm = false; double icomDbm = 0;       // icomDbmRef
};

/** One parsed `sig` message (VibeServerWsClient._handleSpectrumMessage L2944). JSON-typed: has* = the key was a number. */
struct SigMsg {
    double chan = NAN;                  // Number(msg.chan): number, or NaN when absent (null → 0, as Number(null))
    double floor = NAN;                 // Number(msg.floor)
    bool calNum = false; double cal = 0;
    bool ovlNum = false; double ovlDbfs = 0;
    bool adcOvl = false;                // msg.adcOvl === 1 || === true
    bool snrNum = false; double snr = 0;
    bool snrPkNum = false; double snrPk = 0;
    bool nrLiveNum = false; double nrLive = 0;
    bool chanBNum = false; double chanB = 0;
};
/** Parse a text message; true only for a valid `{"type":"sig",…}` (a malformed one is dropped, as JSON.parse would). */
bool parseSigJson(const char* s, size_t n, SigMsg& out);

/** One spectrum frame, as onSpectrum's (newBins, s) — bins in DISPLAY order (the client's `unwrapped`). */
struct MeterFrameIn {
    const float* bins = nullptr;        // null / n == 0 = a light frame (no bins)
    int n = 0;
    int binCount = 0;                   // s.binCount
    double centerHz = 0, bwHz = 0;      // s.centerHz / s.bwHz (the emitted, possibly predicted, view)
    double trueCenterHz = NAN, trueBwHz = NAN;   // s.trueCenterHz / s.trueBwHz (NaN = absent → centerHz / bwHz)
    double nowMs = 0;                   // Date.now() at this frame
};

// ── the AUTO SQUELCH hook (the tracker lives elsewhere) ────────────────────────────────────────────────────────────
/** Everything SDRScreen L10964–11059 (A) / L11119–11126 (B) hands its tracker this frame. */
struct AutoSqlIn {
    uint8_t backend = kBkVibe;
    double chan = NAN;                  // A: autoChan (the gate's own quantity) · B: chB
    double sqlSnr = NAN;                // A: VFO A's sig.snr (channelSnrDb) — NaN off a VibeServer · B: unused (NaN)
    double margin = 0;                  // sqlAutoMarginRef
    double nowMs = 0;
    double topRaw = NAN;                // B: S_BAR_TOP_DB − vg (the bar's top, raw) · A: unused
    // the channel judged — its key (`${round(f)}|${mode}|${lo}|${hi}`) and its place on this frame's bins for
    // channelExcessDb(bins, excessCenterHz, excessBwHz, chan.frequency, chan.lo, chan.hi)
    MeterChan chanSlot;
    const float* bins = nullptr; int n = 0;
    double excessCenterHz = 0, excessBwHz = 0;
    double binsCenterHz = 0, binsBwHz = 0;   // s.trueCenterHz ?? s.centerHz, s.trueBwHz ?? s.bwHz (for a scanner-style reuse)
    double vsSquelchB = NAN;            // B: abNow.squelchB (the hook compares `want` to it before sending)
};
struct AutoSqlHook {
    virtual ~AutoSqlHook() = default;
    /** VFO A: run the tracker one frame (and send to the server as it does); return `decide` — the threshold to DRAW,
     *  in the gate's own units — or NaN for none. Called only while auto is on AND the backend has a channel figure. */
    virtual double stepA(const AutoSqlIn& in) = 0;
    /** VFO B: sqlBTrack.tick(chB, bKey, bEx, margin, now, topRaw) — sends B's threshold itself when it changes. */
    virtual void stepB(const AutoSqlIn& in) = 0;
    /** sqlBTrack.current.shown — B's threshold to draw (NaN none). Read every A/B frame while B's auto is on. */
    virtual double shownB() const = 0;
};

/** Everything one step produced, in doubles — MeterState is filled from this (floats + text). */
struct MeterOut {
    bool emitted = false;               // appActive: this step reached the bus (else MeterState untouched)
    // the bus (MeterValues) — JS initial value: createMeterBus (ControlsBar L334)
    double level = 0, peak = 0, snr = 0, dbfs = -120, raw = 0;
    bool active = false;
    uint8_t barMap = kBarMapLevel;
    double sql = -1, sqlVal = NAN;
    int8_t gate = -1;                   // undefined / false / true
    double ovlEdge = NAN; bool adcOvl = false;   // ★ persist while a step leaves them out (the bus's spread, L11167)
    bool abOn = false;
    double aLevel = 0, aRaw = 0, aSql = -1; bool aGate = false;
    double bLevel = 0, bRaw = 0, bSql = -1; bool bGate = false;
    // the scaled bus (scaleMeterValues)
    double sLevel = 0, sRaw = 0, sPeak = 0, sSql = -1;
    // text
    std::string text;                   // meterText(unit, m) this step (the watch's / un-paced reading)
    std::string reading;                // the mode box's text — ≤ one change per READING_TEXT_MIN_MS (100 ms)
    bool readingOver = false, readingSql = false;
    std::string nrBadge;
    int nrLive = -1;                    // hwNrLive (the badge's shown level, −1 none)
    bool sqlAutoOk = false;
    // what the drags / controllers read back (SDRScreen refs): meterMapRef, meterCalRef, floorEmaRef, sqlNormRef
    double cal = 0, floorEma = -1000, sqlN = -1, vg = 0; uint8_t mapNow = kBarMapLevel;
    // internals worth checking in the parity test
    double snrDb = 0, snrShowDb = 0, norm = 0, levelDbm = 0;
};

class MeterCore {
public:
    MeterConfig cfg;
    MeterFeeds feeds;

    void setConfig(const MeterConfig& c);
    /** A new connection / screen: every feed and smoothing state back to the screen's mount values (settings + hook kept). */
    void reset();
    void setAutoSqlHook(AutoSqlHook* h) { hook_ = h; }

    // ── feeds ──
    /** A `sig` arrived at `nowMs` (VibeServerWsClient._handleSpectrumMessage, with the client's abActive). */
    void onSig(const SigMsg& m, double nowMs);
    /** abSelect('B') with a `watch` B level (L1139) or a `watch` message's meterDb (L1180): the meter's figure now. */
    void onMeterDb(double db, double nowMs) { feeds.sigChanDb = db; feeds.sigAt = nowMs; }

    /** ONE FRAME — SDRScreen onSpectrum's meter block. Returns out.emitted. */
    bool step(const MeterFrameIn& f, MeterOut& out);
    /** The last step's output (what the board holds), and MeterState from it. */
    const MeterOut& last() const { return o_; }
    static void fill(const MeterOut& o, MeterState& st);
    /** Another emit on the JS bus (link / rate / agcText …): the scaled bus and the reading re-run on the last values.
     *  False before the first emit. */
    bool emitAgain(double nowMs);

private:
    MeterOut o_;
    // SDRScreen refs
    double floorEma_ = -1000;                         // floorEmaRef (L6386)
    double smLevel_ = 0, smPeak_ = 0; int smHold_ = 0; // meterSmooth (L5850) — peakStep state
    double abA_ = 0, abB_ = 0;                        // abRowSmooth (L5852)
    bool sqlAutoOk_ = false;                          // sqlAutoOkRef
    // useScaledMeterBus
    double scLvl_ = 0; bool scInit_ = false;
    // useModeReading's text pacing (useMeterSelect minIntervalMs = 100)
    double readLastMs_ = 0;
    // the NR badge's hysteresis (L2655–2667)
    int nrShown_ = -1, nrPend_ = -1; double nrPendAt_ = 0; int nrLiveShown_ = -1;
    AutoSqlHook* hook_ = nullptr;
    uint32_t seq_ = 0;
    void stepNrBadge(double nowMs);
    void busEmit(MeterOut& out, double nowMs);
};

// ── the pure model (exposed for the parity test) ─────────────────────────────────────────────────────────────────
namespace meter {
double jsRound(double x);                                  // Math.round
double meterPos(uint8_t unit, double v);                   // meters.ts meterPos (unit: kModeSnr/Smeter/Dbfs)
std::string formatReading(uint8_t unit, double v);         // meters.ts formatReading
double sigNorm(double v);                                  // sigBar.ts sigNorm
double barPos(uint8_t map, double v);                      // sigMeterModel.ts barPos
double sDb(double x);                                      // sigMeterModel.ts sDb
}  // namespace meter

/** The process's meter: MeterCore behind a mutex, publishing to meterBoard(). */
class MeterHub {
public:
    std::mutex mx;
    MeterCore core;
    /** Step one frame and publish (socket thread, or JS for Kiwi / OWRX). `sinkId` −2 = a JS step (always accepted). */
    void stepFrame(int sinkId, const MeterFrameIn& f);
    void onSigText(int sinkId, const char* s, size_t n, double nowMs);
    void setConfig(const MeterConfig& c);
    /** __vibeMeterExternal(kind, a, b) — see meter_core.cpp for the kinds. */
    void external(const std::string& kind, double a, double b, double nowMs);
private:
    int lastNrLive_ = -1;
};
MeterHub& meterHub();
double meterNowMs();   // Date.now()'s clock (epoch ms)

}  // namespace vibespec

/** UberSDR's audio module (iOS VibePowerModule / Android VibeStreamService): radiod's channel SNR (raw bb − N0) and
 *  baseband power per audio packet — what SDRScreen's 'VibeSignal' listener stored (L8965). dbfs NaN = not sent. */
extern "C" void vibeMeterUberSignal(double snr, double dbfs);
