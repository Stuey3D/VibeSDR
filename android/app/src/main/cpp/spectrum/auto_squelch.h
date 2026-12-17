// VibeSDR — AUTO SQUELCH (VFO A), native. The JS it replaces, line for line: src/screens/SDRScreen.tsx onSpectrum's
// "AUTO SQUELCH" block (12-17: L10949–11059), its tracker ref `sqlAutoTrk` (L5405) and reset (setSquelchAuto, L13144);
// the constants are SDRScreen's own (L501–519, equal to src/utils/sqlAutoTrack.ts's) + src/services/squelchNeighbours.ts
// (channelExcessDb, SQL_NEAR_*, SQL_AUTO_SEED_RISE) + sqlAutoTrack.ts's SQL_AUTO_SNR_*.
//
// ★★★ Stuart uses auto squelch daily ("the main things to keep an eye on", 12-17): this must open and shut at the same
//   moments and send the same thresholds as the JS. scripts/parity_trackers_dump.ts drives the REAL TS over generated
//   frames; test_auto_squelch.cpp replays them here and demands identical doubles. Every rule's reason is written beside
//   the JS original (a real bug each) — read it there before changing anything here, and change both.
//
// ★ ONE algorithm for every backend: `autoChan` is the quantity that backend's own gate judges (the caller lifts it off
//   the same expression as its gate verdict — SDRScreen L10964): Kiwi = raw S-meter dBm (level minus the display trim),
//   VibeServer = the channel dBFS (chA), UberSDR = the channel SNR (snrDb); anything else (OpenWebRX gates server-side,
//   an Icom squelches itself) = NaN, and auto is unavailable (autoOk false — the JS's setSqlAutoOk).
//
// Pure: no I/O, no clock (nowMs is passed in — the JS's Date.now()), no allocation. Not thread-safe: one thread steps it
// (the meter core's, once per spectrum frame), and reset() must be called on that thread too.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace vibespec {

// ── constants (SDRScreen L501–519 · squelchNeighbours.ts · sqlAutoTrack.ts) ──
constexpr double kSqlAutoMarginDefault = 12;   // SQL_AUTO_MARGIN_DEFAULT (the slider is 4–20, rounded)
constexpr double kSqlAutoHystDb = 3;           // SQL_AUTO_HYST_DB
constexpr double kSqlAutoHangMs = 700;         // SQL_AUTO_HANG_MS
constexpr double kSqlAutoFall = 0.20;          // SQL_AUTO_FALL
constexpr double kSqlAutoRise = 0.002;         // SQL_AUTO_RISE
constexpr double kSqlAutoSeedRise = 0.05;      // squelchNeighbours.ts SQL_AUTO_SEED_RISE
constexpr double kSqlAutoSnrOpen = 10;         // sqlAutoTrack.ts SQL_AUTO_SNR_OPEN
constexpr double kSqlAutoSnrSignal = 6;        // sqlAutoTrack.ts SQL_AUTO_SNR_SIGNAL
constexpr double kSqlNearCeilDb = 3;           // squelchNeighbours.ts SQL_NEAR_CEIL_DB
constexpr double kSqlNearFloorDb = 3;          // squelchNeighbours.ts SQL_NEAR_FLOOR_DB
constexpr double kSqlNearSmooth = 0.1;         // squelchNeighbours.ts SQL_NEAR_SMOOTH

/** squelchNeighbours.ts channelExcessDb — how far the channel stands above its empty neighbours on the view (dB), NaN =
 *  the view cannot say. `bins` = the frame's dB bins (the app's Float32Array). */
double channelExcessDb(const float* bins, size_t n, double centerHz, double spanHz, double vfoHz, double lowHz, double highHz);

/** A channel as the status / VFO A/B slot carries it (SDRStatus / abNow.other): what the key and the excess read. */
struct SqlChannel {
    double frequency = 0;          // Hz (the key uses Math.round of it)
    std::string_view mode;         // the demod's name, as the status has it (`${mode}` — not lower-cased)
    double bandwidthLow = 0;       // Hz, relative to the dial
    double bandwidthHigh = 0;
};

/** One spectrum frame's inputs — everything the JS block reads. */
struct AutoSquelchFrame {
    bool enabled = false;          // sqlAutoRef.current (the listener's AUTO switch)
    double autoChan = 0;           // the backend's gate quantity (see the top); NaN = auto unavailable
    const float* bins = nullptr;   // newBins (this frame's dB bins)
    size_t nBins = 0;
    // The status this frame carries (`s`):
    SqlChannel status;             // s.frequency, s.mode, s.bandwidthLow, s.bandwidthHigh
    double bwHz = 0;               // s.bwHz                         (the normal path's excess span)
    double viewCenterHz = 0;       // s.trueCenterHz ?? s.centerHz   (the VFO A/B path's excess centre — resolve the ?? first)
    double viewBwHz = 0;           // s.trueBwHz ?? s.bwHz           (the VFO A/B path's excess span)
    // VFO A/B round 3 (L10981): A's slot while B is the active VFO — `abRows && abActiveRef.current === 'B' && abNow?.other`.
    // nullptr = the normal path. (★ The normal path's excess is centred on s.frequency with s.bwHz, exactly as the JS.)
    const SqlChannel* other = nullptr;
    double sqlSnr = 0;             // a VibeServer's channel SNR (client.channelSnrDb(), isLocal only); NaN otherwise
    double margin = kSqlAutoMarginDefault;   // sqlAutoMarginRef.current (ABOVE NOISE, dB)
    double nowMs = 0;              // Date.now()
};

enum class SqlSend : uint8_t {
    None = 0,        // nothing to send this frame
    Open = 1,        // sqlApplyRef.current(meterBk, null) — the hang holds the gate GENUINELY open (each backend's own off)
    Threshold = 2,   // sqlApplyRef.current(meterBk, decide) — `sendDb` (decide, unrounded; the sender rounds per backend)
};

struct AutoSquelchOut {
    bool autoOk = false;   // Number.isFinite(autoChan) — the JS mirrors it into setSqlAutoOk on a change
    bool ran = false;      // the tracker stepped (enabled && autoOk); else nothing below is meaningful
    double decide = 0;     // the threshold to DRAW (sqlThr = decide; the red line / LED ring: sqlPos / sqlReadout)
    bool gateOpen = false; // the hang's verdict (open = the audio passes)
    SqlSend send = SqlSend::None;
    double sendDb = 0;     // send == Threshold: the threshold, in the gate's own units
};

class AutoSquelch {
public:
    // The tracker state — SDRScreen's sqlAutoTrk ref, the same fields and the same initial values.
    // (`key` = `${Math.round(freq)}|${mode}|${bwLow}|${bwHigh}` is kept as its parts below, compared as the strings would be.)
    double base;
    double openAt;
    double shown;
    bool sentOpen;
    double sentDb;
    double near;
    bool everShut;

    AutoSquelch() { reset(); }
    /** setSquelchAuto(true) (L13144): base NaN, blank key, openAt 0 … — the next frame seeds from the channel. Also the
     *  ref's initial state (useRef, L5405). */
    void reset();
    /** One spectrum frame (the JS block, in order). */
    AutoSquelchOut step(const AutoSquelchFrame& f);
    /** The same, with the channel and its excess geometry already chosen (the meter core does: A's slot while B is
     *  active → the bins' true centre/span; else the VFO's own frequency and s.bwHz). `enabled` is implied. */
    AutoSquelchOut stepResolved(double autoChan, const SqlChannel& ch, const float* bins, size_t nBins,
                                double excessCenterHz, double excessSpanHz, double sqlSnr, double margin, double nowMs);

private:
    bool hasKey_ = false;
    double keyFreq_ = 0, keyLo_ = 0, keyHi_ = 0;
    std::string keyMode_;
};

/**
 * src/utils/sqlAutoTrack.ts SqlAutoTrack — VFO B's AUTO SQUELCH (A's algorithm on B's own level; SDRScreen L4735 the ref,
 * L4744 reset() when B's auto goes on, L11119–11125 the per-frame tick and send). Step for step the TS class; the
 * differences from A's block are the TS's own: openAt starts at −∞, the threshold to SEND is computed here (VS_SQL_OFF
 * during the hang, else round(min(maxDb, decide))), and only a CHANGE is returned.
 */
constexpr double kVsSqlOff = -999;   // vibeSquelch.ts VS_SQL_OFF

class SqlAutoTrack {
public:
    double base, near, openAt, shown;
    bool hasSent; double sent;   // `sent` (null = !hasSent)
    bool everShut;
    SqlAutoTrack() { reset(); }
    /** reset(key = '') */
    void reset();
    /** tick(chan, key, nearExcess, margin, nowMs, maxDb, snr): true + `want` = the threshold to send (VS_SQL_OFF = held
     *  open by the hang); false = null (no change, or no reading). `key` = the channel (its `${round(f)}|${mode}|${lo}|${hi}`). */
    bool tick(double chan, const SqlChannel& key, double nearExcess, double margin, double nowMs, double maxDb, double snr,
              double& want);
private:
    bool hasKey_ = false;
    double keyFreq_ = 0, keyLo_ = 0, keyHi_ = 0;
    std::string keyMode_;
};

}  // namespace vibespec
