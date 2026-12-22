// VibeSDR — MeterCore. See meter_core.h. Every block cites the JS it is (SDRScreen.tsx unless named).
#include "meter_core.h"
// ★★ NO FUSED MULTIPLY-ADD: clang contracts `a += k * (b − a)` into one fma by default (arm64), which rounds once where
//   the JS rounds twice — a last-bit difference that the smoothing then carries. Off, the doubles here are the JS's bits.
#if defined(__clang__)
#pragma clang fp contract(off)
#endif
#pragma STDC FP_CONTRACT OFF
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace vibespec {

MeterBoard& meterBoard() { static MeterBoard b; return b; }
MeterHub& meterHub() { static MeterHub h; return h; }
double meterNowMs() {
    return (double)std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

namespace {
inline bool fin(double v) { return std::isfinite(v); }
// Math.max / Math.min: NaN in → NaN out (std::max would quietly pick a side)
inline double jmax(double a, double b) { return (std::isnan(a) || std::isnan(b)) ? NAN : (a > b ? a : b); }
inline double jmin(double a, double b) { return (std::isnan(a) || std::isnan(b)) ? NAN : (a < b ? a : b); }
inline double clamp01(double v) { return jmax(0, jmin(1, v)); }

// meters.ts METER_SCALES (L377–388): S9 = −73, 6 dB per S-unit (sVal)
const double kSmeter[10] = {-121, -109, -97, -85, -73, -63, -53, -43, -33, -13};
const double kDbfs[10]   = {-120, -110, -100, -90, -80, -70, -60, -50, -40, -20};
const double kSnr[10]    = {3, 6, 10, 15, 20, 25, 30, 40, 50, 60};
constexpr int kVuSegments = 10;                      // meters.ts VU_SEGMENTS
constexpr double kS9 = -73, kDbPerS = 6;             // meters.ts S9_DB, DB_PER_S_UNIT
const double* valsOf(uint8_t u) { return u == kModeSmeter ? kSmeter : u == kModeDbfs ? kDbfs : kSnr; }

bool isSnrMap(uint8_t m) { return m == kBarMapSnr || m == kBarMapSnrPk; }   // sigMeterModel.ts L132
bool known(double f) { return fin(f) && f > -900; }                         // sigMeterModel.ts L133

// JS number → text as `${n}` would print an integer-valued double (every caller rounds first)
std::string intText(double v) {
    if (std::isnan(v)) return "NaN";
    if (std::isinf(v)) return v > 0 ? "Infinity" : "-Infinity";
    if (v == 0) v = 0;                                // -0 prints "0"
    char b[40]; std::snprintf(b, sizeof b, "%.0f", v);
    return b;
}
}  // namespace

namespace meter {
// Math.round: the nearest integer, halves toward +∞ (−2.5 → −2)
double jsRound(double x) {
    if (!fin(x)) return x;
    const double r = std::floor(x);
    return (x - r >= 0.5) ? r + 1 : r;
}

// meters.ts meterPos (L428–442)
double meterPos(uint8_t unit, double v) {
    const double* vals = valsOf(unit);
    const int n = 10;
    if (!(v == v)) return 0;
    double p;
    if (v <= vals[0]) p = 0.5 + (v - vals[0]) / (vals[1] - vals[0]);
    else if (v >= vals[n - 1]) p = n - 0.5 + (v - vals[n - 1]) / (vals[n - 1] - vals[n - 2]);
    else {
        int i = 0;
        while (v > vals[i + 1]) i++;
        p = i + 0.5 + (v - vals[i]) / (vals[i + 1] - vals[i]);
    }
    return jmax(0, jmin(n, p));
}

// meters.ts sMeterText (L405–411)
static std::string sMeterText(double db) {
    if (db >= kS9) {
        const double over = jsRound(db - kS9);
        return over > 0 ? "S9+" + intText(over) : std::string("S9");
    }
    return "S" + intText(jmax(1, 9 - std::ceil((kS9 - db) / kDbPerS)));
}
// meters.ts formatReading (L414–419) — byte for byte (ASCII '-', SNR as lower-case "db", as the JS)
std::string formatReading(uint8_t unit, double v) {
    if (unit == kModeSmeter) return sMeterText(v);
    if (unit == kModeDbfs)   return intText(jsRound(v)) + "dB";
    return fin(v) ? intText(jsRound(v)) + "db" : std::string();
}

// sigBar.ts sigNorm (L190–198): 5 / 35 @ 0.8 / 55
double sigNorm(double v) {
    if (v <= 5) return 0;
    if (v >= 55) return 1;
    if (v <= 35) return 0.8 * (v - 5) / (35 - 5);
    return 0.8 + (1 - 0.8) * (v - 35) / (55 - 35);
}
static double sPos(double db) { return meterPos(kModeSmeter, db) / kVuSegments; }   // sigMeterModel.ts sPos
// sigMeterModel.ts sDb (L57–64)
double sDb(double x) {
    const double* vals = kSmeter; const int n = 10;
    const double p = jmax(0, jmin(1, x)) * kVuSegments;
    if (p <= 0.5) return vals[0] + (p - 0.5) * (vals[1] - vals[0]);
    if (p >= n - 0.5) return vals[n - 1] + (p - (n - 0.5)) * (vals[n - 1] - vals[n - 2]);
    const int i = (int)jmin(n - 2, std::floor(p - 0.5));
    return vals[i] + (p - 0.5 - i) * (vals[i + 1] - vals[i]);
}
// sigMeterModel.ts barPos (L70–77)
double barPos(uint8_t map, double v) {
    if (!fin(v)) return 0;
    switch (map) {
        case kBarMapLevel: return clamp01(sPos(v));
        case kBarMapDbf:   return clamp01(v / 70);
        default:           return sigNorm(v);
    }
}
}  // namespace meter

using namespace meter;

namespace {
struct Frame { uint8_t map; double vg, floor; };   // sigMeterModel.ts MeterFrame

uint8_t backendOf(const MeterConfig& c) {           // meterBackendOf (sigMeterModel.ts L95)
    return c.icom ? kBkIcom : c.isKiwi ? kBkKiwi : c.isOwrx ? kBkOwrx : c.isLocal ? kBkVibe : kBkUber;
}
bool backendHasSnr(uint8_t b) { return b == kBkVibe || b == kBkUber; }
uint8_t barMapFor(uint8_t b, uint8_t mode, bool snrIsPk) {
    if (mode != kModeSnr || !backendHasSnr(b)) return kBarMapLevel;
    return snrIsPk ? kBarMapSnrPk : kBarMapSnr;
}
uint8_t sqlGateOf(uint8_t b) { return b == kBkUber ? kGateSnr : b == kBkIcom ? kGateNone : kGateLevel; }
bool vsSqlOn(double db) { return fin(db) && db > -999; }   // vibeSquelch.ts vsSqlOn (VS_SQL_OFF = −999)
bool sqlIsOn(uint8_t b, double thr) {                      // sigMeterModel.ts sqlIsOn
    if (!fin(thr)) return false;
    switch (b) {
        case kBkVibe: return vsSqlOn(thr);
        case kBkKiwi: return thr > -130;
        case kBkOwrx: return thr > -130;
        case kBkUber: return thr > -999;
        default:      return false;
    }
}
double levelPos(const Frame& fr, double levelRaw, double snrShow) {   // sigMeterModel.ts levelPos
    return isSnrMap(fr.map) ? barPos(fr.map, snrShow) : barPos(fr.map, levelRaw + fr.vg);
}
double sqlPos(uint8_t gate, const Frame& fr, double thr) {           // sigMeterModel.ts sqlPos
    if (gate == kGateNone || !fin(thr) || fr.map == kBarMapDbf) return -1;
    if (gate == kGateLevel) {
        if (!isSnrMap(fr.map)) return barPos(kBarMapLevel, thr + fr.vg);
        return known(fr.floor) ? barPos(fr.map, thr - fr.floor) : -1;
    }
    if (isSnrMap(fr.map)) return barPos(fr.map, thr);
    return known(fr.floor) ? barPos(kBarMapLevel, thr + fr.floor + fr.vg) : -1;
}
double sqlReadout(uint8_t gate, const Frame& fr, bool snrReadout, double thr) {   // sigMeterModel.ts sqlReadout
    if (gate == kGateNone || !fin(thr)) return NAN;
    if (gate == kGateLevel) return snrReadout ? (known(fr.floor) ? thr - fr.floor : NAN) : thr + fr.vg;
    return snrReadout ? thr : (known(fr.floor) ? thr + fr.floor + fr.vg : NAN);
}
bool sqlClosed(uint8_t b, double thr, double reading) {               // sigMeterModel.ts sqlClosed
    return sqlIsOn(b, thr) && fin(reading) && reading < thr;
}
// sigBar.ts ovlEdgeDb (L105–109) with (ovlRaw, vg) as SDRScreen L11161 calls it
double ovlEdgeDb(double ovl, double cal) {
    if (!fin(ovl)) return NAN;
    const double e = ovl + (fin(cal) ? cal : 0) + 0;
    return jsRound(e * 2) / 2;
}
// sigBar.ts snrOvlEdge (L238–241)
double snrOvlEdge(double ovl, double chan, double snr) {
    if (!fin(ovl) || !fin(chan) || !fin(snr)) return NAN;
    return jsRound((snr + ovl - chan) / 2) * 2;
}
// vfoAB.ts nrLevelOfReport (L71–76)
double nrLevelOfReport(bool on, double strength) {
    if (!on) return 0;
    const double s = fin(strength) ? jmax(0, jmin(2.0, strength)) : 0.5;
    const double pct = jsRound(s <= 1 ? s * 80 : 80 + (s - 1) * 20);
    return jmax(1, jmin(100, pct)) / 5;
}
std::string intStr(double v) { if (v == 0) v = 0; char b[40]; std::snprintf(b, sizeof b, "%.0f", v); return b; }
// nrBadge.ts nrBadgeText (L22–26)
std::string nrBadgeText(bool serverNr, double level, bool adaptive, int live) {
    if (serverNr) return "S:NR";
    if (level <= 0) return "";
    return adaptive && live >= 0 ? "NR" + intStr(live) : "NR" + intStr(jsRound(level * 5));
}
}  // namespace

void MeterCore::reset() {   // the settings and the auto-squelch hook stay; every feed and smoothing state starts again
    const MeterConfig c = cfg;
    AutoSqlHook* h = hook_;
    *this = MeterCore();
    cfg = c; hook_ = h;
}

void MeterCore::setConfig(const MeterConfig& c) {
    // ★ The NR badge's effect re-runs on [hwNrAuto, hwNrLevel, hwClient] (L2654–2668): its closure starts again with
    //   shown = −1, and off it says −1 at once. (The JS's last shown value stays up until the first tick — so here.)
    const bool nrChanged = c.hwNrAuto != cfg.hwNrAuto || c.hwNrLevel != cfg.hwNrLevel || c.hwClientNr != cfg.hwClientNr;
    cfg = c;
    if (nrChanged) {
        nrShown_ = -1; nrPend_ = -1; nrPendAt_ = 0;
        if (!cfg.hwNrAuto || cfg.hwNrLevel <= 0) nrLiveShown_ = -1;
    }
}

// VibeServerWsClient._handleSpectrumMessage, the `sig` branch (L2944–2967). abActive = cfg.abOn && cfg.abActiveB.
void MeterCore::onSig(const SigMsg& m, double nowMs) {
    MeterFeeds& F = feeds;
    const bool abB = cfg.abOn && cfg.abActiveB;
    const double c = m.chan;
    F.sigCalDb = m.calNum && fin(m.cal) ? m.cal : 0;
    F.sigOvlDbfs = m.ovlNum && fin(m.ovlDbfs) ? m.ovlDbfs : NAN;
    if (m.adcOvl) F.sigAdcOvlAt = nowMs;
    { const double f = m.floor; if (fin(f) && f > -500) F.sigFloorDb = f; }
    F.sigSnrDb = !abB && m.snrNum && fin(m.snr) ? m.snr : NAN;
    F.sigSnrPkDb = !abB && m.snrPkNum && fin(m.snrPk) ? m.snrPk : NAN;
    F.sigNrLive = m.nrLiveNum && fin(m.nrLive) ? m.nrLive : NAN;
    const double cb = m.chanBNum && fin(m.chanB) ? m.chanB : NAN;
    if (fin(c) && c > -500) { F.sigChanADb = c; F.sigChanBDb = cb; F.sigVfoAt = nowMs; }
    if (abB) {
        if (fin(cb)) { F.sigChanDb = cb; F.sigAt = nowMs; }
        return;
    }
    if (fin(c) && c > -500) { F.sigChanDb = c; F.sigAt = nowMs; }
}

void MeterCore::stepNrBadge(double now) {
    // SDRScreen L2654–2667 — per FRAME here, the 250 ms interval's rule in TIME: a change of ≥ 5 points shows at once,
    // a smaller one once it has held 1000 ms. (The JS sampled every 250 ms; a level that wobbles between two values
    // inside 250 ms restarts the hold here where the JS might not have seen it — same rule, finer eyes.)
    if (!cfg.hwNrAuto || cfg.hwNrLevel <= 0) { nrLiveShown_ = -1; nrShown_ = -1; nrPend_ = -1; return; }
    double live = NAN;
    if (cfg.hwClientNr) {
        // VibeServerAdapter.nrLive (L245–251) + clientNrMode.ts nrLiveShown (L144–147), maxAgeMs 1500
        const MeterFeeds& F = feeds;
        const double srv = fin(F.sigNrLive) && now - F.sigAt <= 1500 ? F.sigNrLive : NAN;
        if (cfg.nrRouteClient && fin(F.clientNrLive) && F.clientNrLive >= 0 && now - F.clientNrAt <= 1500) live = F.clientNrLive;
        else live = fin(srv) ? srv : NAN;
    }
    if (!fin(live)) { if (nrShown_ != -1) { nrShown_ = -1; nrLiveShown_ = -1; } return; }
    const int pct = (int)jsRound(jmin(nrLevelOfReport(true, live), cfg.hwNrLevel) * 5);
    if (nrShown_ < 0 || std::abs(pct - nrShown_) >= 5) { nrShown_ = pct; nrPend_ = -1; nrLiveShown_ = pct; return; }
    if (pct == nrShown_) { nrPend_ = -1; return; }
    if (pct != nrPend_) { nrPend_ = pct; nrPendAt_ = now; return; }
    if (now - nrPendAt_ >= 1000) { nrShown_ = pct; nrPend_ = -1; nrLiveShown_ = pct; }
}

bool MeterCore::step(const MeterFrameIn& f, MeterOut& out) {
    const MeterConfig& C = cfg;
    const MeterFeeds& F = feeds;
    const double now = f.nowMs;
    const bool isLocal = C.isLocal, isKiwi = C.isKiwi;
    // The VibeServerAdapter's readers (VibeServerAdapter.ts L258–282), maxAgeMs 1000 — NaN when stale
    const auto fresh = [&](double v) { return fin(v) && now - F.sigAt <= 1000 ? v : NAN; };
    const double sc = isLocal ? fresh(F.sigChanDb) : NAN;       // channelLevelDb
    const double ss = isLocal ? fresh(F.sigSnrDb) : NAN;        // channelSnrDb
    // L10724–10731 the light-frame rule: a frame without bins runs the meter only on a VibeServer whose `sig` is live
    const bool hasBins = f.bins != nullptr && f.n > 0;
    const bool sigOk = isLocal && fin(sc) && fin(ss);
    stepNrBadge(now);   // (its own clock in the JS; here with the frame — see stepNrBadge)
    if (!(hasBins || (sigOk && f.binCount > 0))) { o_.emitted = false; out = o_; return false; }   // L10790

    const int len = hasBins ? f.n : 0;
    const float* bins = f.bins;
    // L10793–10799 the passband peak (the VFO at the middle of the frame, spanning s.bwHz)
    const double bwFrac = jmin(1, (C.chan.hi - C.chan.lo) / jmax(1, f.bwHz));
    const double half = std::floor((bwFrac * len) / 2);
    const double mid = std::floor((double)len / 2);
    double peak = -200;
    {
        const double i0 = jmax(0, mid - half), i1 = jmin(len - 1, mid + half);
        if (!std::isnan(i0) && !std::isnan(i1))
            for (double i = i0; i <= i1; i++) { const double b = bins[(int)i]; if (b > peak) peak = b; }
    }
    // L10804–10806 UberSDR: radiod's SNR (bb − N0) over the filter width
    double snrDb = F.hasAudioSnr ? F.audioSnr - 10 * std::log10(jmax(100, std::fabs(C.chan.hi - C.chan.lo))) : 0;
    // L10819–10833 a VibeServer: sig.snr, else chan − floor, else the frame's peak − mean
    if (isLocal) {
        const double sf = fresh(F.sigFloorDb);   // channelFloorDb
        if (fin(ss)) snrDb = ss;
        else if (fin(sc) && fin(sf)) snrDb = jmax(0, sc - sf);
        else {
            double sum = 0;
            for (int i = 0; i < len; i++) sum += bins[i];
            const double floorM = sum / len;
            snrDb = jmax(0, peak - floorM);
        }
    }
    // L10840–10844 the DISPLAY SNR (sig.snrPk)
    double snrShowDb = snrDb; bool snrIsPk = false;
    if (isLocal) {
        const double pk = fresh(F.sigSnrPkDb);   // displaySnrDb
        if (fin(pk)) { snrShowDb = pk; snrIsPk = true; }
    }
    // L10849 an S-meter in dBm: OWRX / Kiwi, else an Icom's own
    const bool hasOwrx = F.hasSmeter || (C.icom && F.hasIcomDbm);
    const double owrxDbm = F.hasSmeter ? F.smeterDbm : (C.icom && F.hasIcomDbm ? F.icomDbm : 0);
    // L10860–10864
    const double vsChan = sc;
    const double chDbfs = (!hasOwrx && !isKiwi && !isLocal && F.hasAudioDbfs) ? F.audioDbfs
                        : fin(vsChan) ? vsChan : peak;
    // L10872–10875 trim + a VibeServer's calibration (meterCalDb = sigCalDb || 0)
    const double calDb = isLocal ? (fin(F.sigCalDb) && F.sigCalDb != 0 ? F.sigCalDb : 0) : 0;
    const double vg = C.visualGain + calDb;
    const double levelDbm = (hasOwrx ? owrxDbm : chDbfs) + vg;
    // L10879–10884 VFO A/B: each VFO's own level (channelLevelVfoDb, VibeServerWsClient L1101–1107)
    const bool abRows = isLocal && C.abOn;
    const bool vfoFresh = now - F.sigVfoAt <= 1000;
    const double chA0 = abRows ? (vfoFresh && fin(F.sigChanADb) ? F.sigChanADb : NAN) : NAN;
    const double chA = fin(chA0) ? chA0 : chDbfs;
    const double chB = abRows ? ((vfoFresh && fin(F.sigChanBDb)) ? F.sigChanBDb
                                 : (fin(F.vfoBWatchLvl) && F.vfoBWatchLvl > -150 ? F.vfoBWatchLvl : NAN)) : NAN;
    // L10891–10893 the one model
    const uint8_t meterBk = backendOf(C);
    const uint8_t sqlGate = sqlGateOf(meterBk);
    const uint8_t barMap = barMapFor(meterBk, C.signalMode, snrIsPk);
    const double levelRaw = hasOwrx ? owrxDbm : chDbfs;
    // L10895–10900 the noise floor EMA, frozen under a finger
    if (backendHasSnr(meterBk) && !C.sqlDragging && fin(levelRaw) && fin(snrShowDb)) {
        const double floorInst = levelRaw - snrShowDb;
        const double fl = floorEma_;
        floorEma_ = fl <= -900 ? floorInst : fl + 0.1 * (floorInst - fl);
    }
    const Frame frame{barMap, vg, floorEma_};
    const double norm = levelPos(frame, levelRaw, snrShowDb);
    // L10905–10907 the bar's ballistics + the peak tick (sigBar.ts peakStep: 15 frames hold, then 0.02 / frame)
    smLevel_ += (norm > smLevel_ ? 0.85 : 0.35) * (norm - smLevel_);
    if (smLevel_ >= smPeak_) { smPeak_ = smLevel_; smHold_ = 15; }
    else if (smHold_ > 0) smHold_--;
    else smPeak_ = jmax(0, smPeak_ - 0.02);
    // L10931–10932 the line (sqlThrOf, L6399)
    const double thrOf = meterBk == kBkVibe ? C.hwSquelch : meterBk == kBkKiwi ? C.kiwiSq
                       : meterBk == kBkOwrx ? C.owrxSq : meterBk == kBkUber ? C.snrSq : NAN;
    double sqlThr = sqlIsOn(meterBk, thrOf) ? thrOf : NAN;
    double sqlN = fin(sqlThr) ? sqlPos(sqlGate, frame, sqlThr) : -1;
    // L10943–10948 the gate, on raw levels
    const double rawLevelDbm = levelDbm - vg;
    const int8_t gate = meterBk == kBkKiwi ? (int8_t)sqlClosed(kBkKiwi, C.kiwiSq, rawLevelDbm)
                      : meterBk == kBkVibe ? (int8_t)sqlClosed(kBkVibe, C.hwSquelch, chA)
                      : meterBk == kBkUber ? (int8_t)sqlClosed(kBkUber, C.snrSq, snrDb)
                      : meterBk == kBkIcom ? (int8_t)0
                      : (int8_t)-1;
    // L10964–10969 the auto squelch's channel figure
    const double autoChan = meterBk == kBkKiwi ? rawLevelDbm : meterBk == kBkVibe ? chA
                          : meterBk == kBkUber ? snrDb : NAN;
    sqlAutoOk_ = fin(autoChan);
    // L10970–11059 AUTO SQUELCH — the tracker is the hook's (null hook = auto off)
    if (C.sqlAuto && sqlAutoOk_ && hook_) {
        AutoSqlIn in;
        in.backend = meterBk; in.chan = autoChan; in.margin = C.autoMargin; in.nowMs = now;
        in.sqlSnr = isLocal ? ss : NAN;   // L11009
        in.bins = hasBins ? bins : nullptr; in.n = len;
        in.binsCenterHz = fin(f.trueCenterHz) ? f.trueCenterHz : f.centerHz;
        in.binsBwHz = fin(f.trueBwHz) ? f.trueBwHz : f.bwHz;
        // L10979–10990 A's channel even while B is tuned (`other`), with the frame's true geometry; else the VFO's own
        const bool aSl = abRows && C.abActiveB && C.abOtherValid;
        if (aSl) { in.chanSlot = C.abOther; in.excessCenterHz = in.binsCenterHz; in.excessBwHz = in.binsBwHz; }
        else { in.chanSlot = C.chan; in.excessCenterHz = C.chan.frequency; in.excessBwHz = f.bwHz; }
        const double decide = hook_->stepA(in);
        if (fin(decide)) {   // L11044–11045 the line draws the SETTING
            sqlThr = decide;
            sqlN = sqlPos(sqlGate, frame, decide);
        }
    }
    // L11065–11066
    const bool snrReadout = C.signalMode == kModeSnr;
    const double sqlVal = sqlN >= 0 ? sqlReadout(sqlGate, frame, snrReadout, sqlThr) : NAN;
    // L11115–11150 VFO A/B rows (computed — and B's row smoothed — every frame; reaching the bus only with the emit)
    double mSql = sqlN, mSqlVal = sqlVal; int8_t mGate = gate;
    bool abEmit = false;
    double aLevel = 0, aRaw = 0, aSql = -1, bLevel = 0, bRaw = 0, bSql = -1; bool aGate = false, bGate = false;
    if (abRows) {
        const bool bSlOk = C.abActiveB || C.abOtherValid;
        const MeterChan& bSl = C.abActiveB ? C.chan : C.abOther;
        if (C.sqlBAuto && fin(chB) && bSlOk && hook_) {
            AutoSqlIn in;
            in.backend = kBkVibe; in.chan = chB; in.margin = C.autoMargin; in.nowMs = now;
            in.topRaw = sDb(1) - vg;   // S_BAR_TOP_DB − vg
            in.chanSlot = bSl; in.bins = hasBins ? bins : nullptr; in.n = len;
            in.binsCenterHz = fin(f.trueCenterHz) ? f.trueCenterHz : f.centerHz;
            in.binsBwHz = fin(f.trueBwHz) ? f.trueBwHz : f.bwHz;
            in.excessCenterHz = in.binsCenterHz; in.excessBwHz = in.binsBwHz;
            in.vsSquelchB = C.squelchB;
            hook_->stepB(in);
        }
        const double sqB = C.squelchB;
        const Frame rowFrame{kBarMapLevel, vg, NAN};
        const double nB = fin(chB) ? barPos(kBarMapLevel, chB + vg) : 0;
        const double nA = barPos(kBarMapLevel, chA + vg);
        abA_ += (nA > abA_ ? 0.85 : 0.35) * (nA - abA_);
        abB_ += (nB > abB_ ? 0.85 : 0.35) * (nB - abB_);
        const double shownB = hook_ ? hook_->shownB() : NAN;
        const double bThr = C.sqlBAuto && fin(shownB) ? shownB : vsSqlOn(sqB) ? sqB : NAN;
        const double bSqlN = fin(bThr) ? sqlPos(kGateLevel, rowFrame, bThr) : -1;
        const double aSqlRow = fin(sqlThr) ? sqlPos(kGateLevel, rowFrame, sqlThr) : -1;
        bGate = sqlClosed(kBkVibe, sqB, chB);
        abEmit = true;
        aLevel = abA_; aRaw = nA; aSql = aSqlRow; aGate = gate == 1;
        bLevel = abB_; bRaw = nB; bSql = bSqlN;
        if (C.abActiveB) {
            mSql = fin(bThr) ? sqlPos(kGateLevel, frame, bThr) : -1; mGate = bGate ? 1 : 0;
            mSqlVal = mSql < 0 ? NAN : sqlReadout(kGateLevel, frame, snrReadout, bThr);
        }
    }
    // L11155–11163 the overload edge + the converter's own overload (VibeServer only; otherwise the bus keeps its last)
    const bool ovlSet = isLocal && !hasOwrx;
    double ovlEdge = NAN; bool adcOvl = false;
    if (ovlSet) {
        const double ovlRaw = F.sigOvlDbfs, at = F.sigAdcOvlAt;
        ovlEdge = snrReadout ? (snrIsPk ? NAN : snrOvlEdge(ovlRaw, vsChan, snrDb)) : ovlEdgeDb(ovlRaw, vg);
        adcOvl = at > 0 && now - at < 1000;   // SIG_BAR_ADC_OVL_HOLD_MS
    }
    out = o_;
    // the refs the drags read (meterCalRef, floorEmaRef, sqlNormRef, meterMapRef) — every frame, emitted or not
    out.cal = calDb; out.floorEma = floorEma_; out.sqlN = sqlN; out.vg = vg; out.mapNow = barMap;
    out.snrDb = snrDb; out.snrShowDb = snrShowDb; out.norm = norm; out.levelDbm = levelDbm;
    out.sqlAutoOk = sqlAutoOk_;
    out.nrLive = nrLiveShown_;
    out.nrBadge = nrBadgeText(C.serverNrOn, C.hwNrLevel, C.hwNrAuto, nrLiveShown_);
    // L11166–11177 the emit — only while the app is in front (as the JS: backgrounded frames step, never emit)
    out.emitted = C.appActive;
    if (out.emitted) {
        out.level = smLevel_; out.peak = smPeak_; out.snr = snrShowDb; out.dbfs = levelDbm; out.raw = norm;
        out.barMap = barMap;
        if (ovlSet) { out.ovlEdge = ovlEdge; out.adcOvl = adcOvl; }
        out.active = hasOwrx ? owrxDbm > -110 : snrDb > 6;
        out.sql = mSql; out.sqlVal = mSqlVal; out.gate = mGate;
        // the bus's `ab` is only ever replaced (a step without rows leaves the last one in the JS bus — never read then,
        // the rows draw from vfoRows): abOn says whether THIS step had rows, the row values persist
        out.abOn = abEmit;
        if (abEmit) {
            out.aLevel = aLevel; out.aRaw = aRaw; out.aSql = aSql; out.aGate = aGate;
            out.bLevel = bLevel; out.bRaw = bRaw; out.bSql = bSql; out.bGate = bGate;
        }
        busEmit(out, now);
        ++seq_;
    }
    o_ = out;
    return out.emitted;
}

// One emit on the bus as its subscribers see it: the scaled bus (ControlsBar useScaledMeterBus L1950–1963 →
// meters.ts scaleMeterValues L463–470) steps once, and the mode box re-selects its text (useModeReading L1396–1431).
void MeterCore::busEmit(MeterOut& out, double now) {
    const uint8_t unit = cfg.signalMode;
    const double p = meterPos(unit, unit == kModeSnr ? out.snr : out.dbfs);
    if (!scInit_) { scLvl_ = p; scInit_ = true; }
    else scLvl_ += (p > scLvl_ ? 0.85 : 0.35) * (p - scLvl_);
    const bool on = out.sql >= 0 && fin(out.sqlVal);
    out.sRaw = p / 10; out.sLevel = scLvl_ / 10; out.sPeak = jmax(p, scLvl_) / 10;
    out.sSql = on ? meterPos(unit, out.sqlVal) / 10 : -1;
    // meterText, at most one change per 100 ms (READING_TEXT_MIN_MS). ★ The JS shows a held change with a trailing
    // timer at last + 100 ms; here it shows at the first emit at or after that — the same ≤ 10 changes a second.
    out.text = formatReading(unit, unit == kModeSnr ? out.snr : out.dbfs);
    if (out.text != out.reading && now - readLastMs_ >= 100) { out.reading = out.text; readLastMs_ = now; }
    const bool ovl = cfg.noBar && out.adcOvl;
    const bool closed = out.sql >= 0 && (out.gate >= 0 ? out.gate == 1 : out.level < out.sql);   // meters.ts sqlClosedOf
    out.readingOver = ovl;
    out.readingSql = closed && !ovl;
}

bool MeterCore::emitAgain(double now) {
    if (!o_.emitted && !scInit_) return false;
    busEmit(o_, now);
    return true;
}

void MeterCore::fill(const MeterOut& o, MeterState& st) {
    st.on = true;
    st.level = (float)o.level; st.raw = (float)o.raw; st.peak = (float)o.peak;
    st.snr = (float)o.snr; st.dbfs = (float)o.dbfs; st.active = o.active;
    st.sql = (float)o.sql; st.sqlVal = (float)o.sqlVal; st.gate = o.gate; st.barMap = o.barMap;
    st.ovlEdge = (float)o.ovlEdge; st.adcOvl = o.adcOvl;
    st.abOn = o.abOn;
    st.a = MeterAbRow{(float)o.aLevel, (float)o.aRaw, (float)o.aSql, o.aGate};
    st.b = MeterAbRow{(float)o.bLevel, (float)o.bRaw, (float)o.bSql, o.bGate};
    st.sLevel = (float)o.sLevel; st.sRaw = (float)o.sRaw; st.sPeak = (float)o.sPeak; st.sSql = (float)o.sSql;
    std::snprintf(st.reading, sizeof st.reading, "%s", o.reading.c_str());
    st.readingOver = o.readingOver; st.readingSql = o.readingSql;
    std::snprintf(st.nrBadge, sizeof st.nrBadge, "%s", o.nrBadge.c_str());
    st.sqlAutoOk = o.sqlAutoOk;
}

// ── the `sig` parser ────────────────────────────────────────────────────────────────────────────────────────────────
namespace {
// The value after "key": — 0 absent, 1 number (v), 2 null, 3 true, 4 false, 5 other (string/object), −1 malformed
int jsonValue(const char* s, size_t n, const char* key, double& v) {
    const std::string k = std::string("\"") + key + "\"";
    const char* end = s + n;
    const char* at = nullptr;
    for (const char* p = s; p + k.size() <= end; ++p) {
        if (std::memcmp(p, k.data(), k.size()) != 0) continue;
        const char* q = p + k.size();
        while (q < end && (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r')) q++;
        if (q < end && *q == ':') { at = q + 1; break; }
    }
    if (!at) return 0;
    while (at < end && (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r')) at++;
    if (at >= end) return -1;
    if (*at == '-' || (*at >= '0' && *at <= '9')) {
        const char* d = *at == '-' ? at + 1 : at;
        if (d >= end || *d < '0' || *d > '9') return -1;   // "-nan", "-inf": not JSON — JSON.parse would throw
        char buf[64]; size_t m = 0;
        while (at + m < end && m < sizeof buf - 1 && std::strchr("+-.eE0123456789", at[m])) { buf[m] = at[m]; m++; }
        buf[m] = 0;
        char* e = nullptr;
        v = std::strtod(buf, &e);
        return e == buf ? -1 : 1;
    }
    if (end - at >= 4 && std::memcmp(at, "null", 4) == 0) return 2;
    if (end - at >= 4 && std::memcmp(at, "true", 4) == 0) return 3;
    if (end - at >= 5 && std::memcmp(at, "false", 5) == 0) return 4;
    if (*at == '"' || *at == '{' || *at == '[') return 5;
    return -1;   // nan / inf / garbage (the server's %.1f of a NaN): JSON.parse throws, the message is dropped
}
bool isSigType(const char* s, size_t n) {
    const std::string str(s, n < 64 ? n : 64);   // `type` leads every message the server builds
    size_t at = str.find("\"type\"");
    if (at == std::string::npos) return false;
    at = str.find(':', at);
    if (at == std::string::npos) return false;
    at = str.find('"', at);
    return at != std::string::npos && str.compare(at, 5, "\"sig\"") == 0;
}
}  // namespace

bool parseSigJson(const char* s, size_t n, SigMsg& o) {
    if (!s || n < 2 || !isSigType(s, n)) return false;
    o = SigMsg();
    double v = 0; int t;
    // Number(x): a number → itself, null → 0, true → 1, false → 0, absent → NaN (a string: NaN unless numeric — not sent)
    auto num = [&](const char* key, double& dst) -> bool {
        t = jsonValue(s, n, key, v);
        if (t < 0) return false;
        dst = t == 1 ? v : t == 2 ? 0 : t == 3 ? 1 : t == 4 ? 0 : NAN;
        return true;
    };
    auto typed = [&](const char* key, bool& isNum, double& dst) -> bool {   // typeof x === 'number'
        t = jsonValue(s, n, key, v);
        if (t < 0) return false;
        isNum = t == 1; dst = t == 1 ? v : 0;
        return true;
    };
    if (!num("chan", o.chan) || !num("floor", o.floor)) return false;
    if (!typed("cal", o.calNum, o.cal) || !typed("ovlDbfs", o.ovlNum, o.ovlDbfs) || !typed("snr", o.snrNum, o.snr)
        || !typed("snrPk", o.snrPkNum, o.snrPk) || !typed("nrLive", o.nrLiveNum, o.nrLive)
        || !typed("chanB", o.chanBNum, o.chanB)) return false;
    t = jsonValue(s, n, "adcOvl", v);
    if (t < 0) return false;
    o.adcOvl = (t == 1 && v == 1) || t == 3;
    return true;
}

/** The engine's direct "look again" (spectrum_engine.cpp) — weak here so the meter's own tests link without the engine. */
__attribute__((weak)) void notifyUiNow(int) {}

// ── the hub ─────────────────────────────────────────────────────────────────────────────────────────────────────────
void MeterHub::stepFrame(int sinkId, const MeterFrameIn& f) {
    std::lock_guard<std::mutex> lk(mx);
    if (sinkId != -2 && core.cfg.sinkId != -1 && sinkId != core.cfg.sinkId) return;
    MeterOut o;
    const bool emitted = core.step(f, o);
    // ★ 12-17 the Adaptive NR badge's level moved — JS shows it (it no longer polls every 250 ms); a post, nothing more
    if (core.last().nrLive != lastNrLive_) { lastNrLive_ = core.last().nrLive; notifyUiNow(8); }
    if (emitted) {
        MeterState st;
        meterBoard().read(st);   // keep what other writers set (link, kbps, fps — set under this same mutex)
        MeterCore::fill(o, st);
        st.seq++;
        st.atMs = f.nowMs;
        meterBoard().publish(st);
    }
}

void MeterHub::onSigText(int sinkId, const char* s, size_t n, double nowMs) {
    SigMsg m;
    if (!parseSigJson(s, n, m)) return;
    std::lock_guard<std::mutex> lk(mx);
    if (core.cfg.sinkId != -1 && sinkId != core.cfg.sinkId) return;
    core.onSig(m, nowMs);
}

void MeterHub::setConfig(const MeterConfig& c) {
    std::lock_guard<std::mutex> lk(mx);
    core.setConfig(c);
}

// __vibeMeterExternal(kind, a, b):
//   'uber'     a = radiod SNR (raw bb − N0), b = baseband dBFS (NaN = not sent)   — SDRScreen L8965–8974
//   'smeter'   a = a Kiwi / OWRX S-meter, dBm                                       — L10168
//   'icom'     a = the Icom's level dBm (NaN = null)                                — L10120
//   'meterDb'  a = the meter's figure from `watch` / abSelect('B')                  — VibeServerWsClient L1139, L1180
//   'vfoBLvl'  a = vfoB(ab.state).lvl (NaN = none)                                 — L1105
//   'clientNr' a = the phone's own VoiceNR live level (sets liveAt = now when finite) — clientNrMode.ts setClientNrState
//   'link'     a = link (0..3), 'rate' a = kbps, b = fps                            — the ~1/s rate emit (L9837)
//   'busEmit'  any other emit on the bus (agcText …): the scaled bus steps once more, as useScaledMeterBus does
//   'reset'    a new connection: every smoothing state back to its mount value
void MeterHub::external(const std::string& kind, double a, double b, double nowMs) {
    std::lock_guard<std::mutex> lk(mx);
    MeterFeeds& F = core.feeds;
    if (kind == "uber") { F.hasAudioSnr = true; F.audioSnr = a; if (fin(b)) { F.hasAudioDbfs = true; F.audioDbfs = b; } return; }
    if (kind == "smeter") { F.hasSmeter = true; F.smeterDbm = a; return; }
    if (kind == "icom") { F.hasIcomDbm = fin(a); F.icomDbm = fin(a) ? a : 0; return; }
    if (kind == "meterDb") { core.onMeterDb(a, nowMs); return; }
    if (kind == "vfoBLvl") { F.vfoBWatchLvl = a; return; }
    if (kind == "clientNr") { F.clientNrLive = a; if (fin(a)) F.clientNrAt = nowMs; return; }
    if (kind == "reset") { core.reset(); return; }
    if (kind == "link" || kind == "rate" || kind == "busEmit") {
        MeterState st;
        meterBoard().read(st);
        if (kind == "link") st.link = (uint8_t)(fin(a) ? a : 0);
        if (kind == "rate") { st.kbps = (float)a; st.fps = (float)b; }
        // ★ every emit on the JS bus re-ran scaleMeterValues (one more 0.85 / 0.35 step towards the same reading)
        if (core.emitAgain(nowMs)) MeterCore::fill(core.last(), st);
        st.seq++;
        meterBoard().publish(st);
    }
}

}  // namespace vibespec

extern "C" void vibeMeterUberSignal(double snr, double dbfs) {
    vibespec::meterHub().external("uber", snr, dbfs, vibespec::meterNowMs());
}

/* ★★ 12-22 the native SNR history card (ios VibeLevelHistory) samples the meter twice a second without JS: the reading the
 *  JS card took (snrShowDb) and the bar's map (1 snr, 2 snrpk — its zones). 0 = nothing to read. */
extern "C" int vibeMeterSnrNow(double* snr, int* map) {
    vibespec::MeterHub& h = vibespec::meterHub();
    std::lock_guard<std::mutex> lk(h.mx);
    const vibespec::MeterOut& m = h.core.last();
    const double v = m.snrShowDb;   // = snrDb unless the server sends a display SNR
    if (!std::isfinite(v)) return 0;
    *snr = v; *map = m.mapNow & 3;
    return 1;
}

/* ★★ 12-22 the native cards' meter read (ios VibeCardView — peak hold, squelch bar): out[0] level (bar 0..1), [1] raw,
 *  [2] sql (0..1, −1 off), [3] gate (−1 / 0 / 1), [4] levelDbm, [5] snrShowDb, [6] bar map, [7] active, [8] sqlAutoOk.
 *  Returns how many it filled (0 = n too small). */
extern "C" int vibeMeterNowRead(double* out, int n) {
    if (n < 9) return 0;
    vibespec::MeterHub& h = vibespec::meterHub();
    std::lock_guard<std::mutex> lk(h.mx);
    const vibespec::MeterOut& m = h.core.last();
    out[0] = m.level; out[1] = m.raw; out[2] = m.sql; out[3] = m.gate; out[4] = m.levelDbm; out[5] = m.snrShowDb;
    out[6] = m.mapNow & 3; out[7] = m.active ? 1 : 0; out[8] = m.sqlAutoOk ? 1 : 0;
    return 9;
}
