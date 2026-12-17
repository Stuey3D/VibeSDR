// VibeSDR — AUTO SQUELCH, native (auto_squelch.h). Each step below cites the JS line it is; the reasons live there.
#ifdef __clang__
#pragma clang fp contract(off)   // JS never fuses a multiply-add: bit parity (js_num.h)
#endif
#include "auto_squelch.h"

#include <cmath>

#include "js_num.h"

namespace vibespec {

double channelExcessDb(const float* bins, size_t nb, double centerHz, double spanHz, double vfoHz, double lowHz, double highHz) {
    const double n = (double)nb;
    if (nb < 16 || !(spanHz > 0)) return jsnum::kNaN;
    const double binHz = spanHz / n;
    const double widthHz = highHz - lowHz;
    if (!(widthHz > 0) || widthHz / binHz < 4) return jsnum::kNaN;
    const double startHz = centerHz - spanHz / 2;
    const double edge = std::ceil(n * 0.02);
    auto peakIn = [&](double loHz) -> double {
        const double a = std::floor((loHz - startHz) / binHz);
        const double b = std::ceil((loHz + widthHz - startHz) / binHz);
        if (a < edge || b > n - edge) return jsnum::kNaN;
        // ★ NaN a/b: both tests are false in JS too, and its loop `i < b` then never runs → -Infinity.
        if (!(a < b)) return -jsnum::kInf;
        double pk = -jsnum::kInf;
        for (double i = a; i < b; i++) { const double v = bins[(size_t)i]; if (v > pk) pk = v; }
        return pk;
    };
    const double chan = peakIn(vfoHz + lowHz);
    if (!std::isfinite(chan)) return jsnum::kNaN;
    double nbv[10];
    int cnt = 0;
    for (int m = 2; m <= 6; m++) {
        for (int s : {-1, 1}) {
            const double v = peakIn(vfoHz + lowHz + s * m * widthHz);
            if (std::isfinite(v)) nbv[cnt++] = v;
        }
    }
    if (cnt < 3) return jsnum::kNaN;
    jsnum::sortNanLast(nbv, (size_t)cnt);
    return chan - nbv[(int)std::floor((cnt - 1) * 0.25)];
}

void AutoSquelch::reset() {
    // L13145: t.base = NaN; t.key = ''; t.openAt = 0; t.shown = NaN; t.sentOpen = false; t.sentDb = NaN; t.near = NaN; t.everShut = false;
    base = jsnum::kNaN; hasKey_ = false; keyMode_.clear(); openAt = 0; shown = jsnum::kNaN; sentOpen = false; sentDb = jsnum::kNaN;
    near = jsnum::kNaN; everShut = false;
}

AutoSquelchOut AutoSquelch::step(const AutoSquelchFrame& f) {
    AutoSquelchOut out;
    out.autoOk = std::isfinite(f.autoChan);                     // L10967
    if (!(f.enabled && out.autoOk)) return out;                 // L10969
    // L10981 A's slot while B is active, with the frame's true geometry (L10991); else the VFO's own (L10992)
    if (f.other) return stepResolved(f.autoChan, *f.other, f.bins, f.nBins, f.viewCenterHz, f.viewBwHz, f.sqlSnr, f.margin, f.nowMs);
    return stepResolved(f.autoChan, f.status, f.bins, f.nBins, f.status.frequency, f.bwHz, f.sqlSnr, f.margin, f.nowMs);
}

namespace {
// `${Math.round(f)}|${mode}|${lo}|${hi}` compared as the strings would be
bool sameKey(bool has, double kf, const std::string& km, double klo, double khi, const SqlChannel& ch, double rf) {
    return has && jsnum::sameKeyNum(rf, kf) && ch.mode == km && jsnum::sameKeyNum(ch.bandwidthLow, klo)
        && jsnum::sameKeyNum(ch.bandwidthHigh, khi);
}
}  // namespace

AutoSquelchOut AutoSquelch::stepResolved(double autoChan, const SqlChannel& ch, const float* bins, size_t nBins,
                                         double excessCenterHz, double excessSpanHz, double sqlSnr, double margin, double nowMs) {
    AutoSquelchOut out;
    out.autoOk = std::isfinite(autoChan);
    if (!out.autoOk) return out;
    out.ran = true;
    // L10980–10983 the channel's identity — any change reseeds.
    const double kf = jsnum::round(ch.frequency);
    if (!sameKey(hasKey_, keyFreq_, keyMode_, keyLo_, keyHi_, ch, kf)) {
        hasKey_ = true; keyFreq_ = kf; keyMode_.assign(ch.mode.data(), ch.mode.size()); keyLo_ = ch.bandwidthLow; keyHi_ = ch.bandwidthHigh;
        base = jsnum::kNaN; near = jsnum::kNaN; everShut = false;
    }
    // L10990–10992 the neighbour reference
    const double excess = channelExcessDb(bins, nBins, excessCenterHz, excessSpanHz, ch.frequency, ch.bandwidthLow, ch.bandwidthHigh);
    const double nearInst = std::isfinite(excess) ? autoChan - excess : jsnum::kNaN;   // L10993
    if (std::isfinite(nearInst)) {                                                       // L10994–10997
        near = std::isfinite(near) ? near + (nearInst - near) * kSqlNearSmooth : nearInst;
        if (!std::isfinite(base)) base = nearInst;
    }
    const bool openish = (nowMs - openAt) < kSqlAutoHangMs;                              // L11005
    const double a = autoChan < base ? kSqlAutoFall : sqlSnr >= kSqlAutoSnrSignal ? 0     // L11011–11012
        : (openish ? (everShut ? 0 : kSqlAutoSeedRise) : kSqlAutoRise);
    base = std::isfinite(base) ? base + (autoChan - base) * a : autoChan;                // L11018
    if (std::isfinite(near) && base > near + kSqlNearCeilDb) base = near + kSqlNearCeilDb;      // L11021
    if (std::isfinite(near) && base < near - kSqlNearFloorDb) base = near - kSqlNearFloorDb;    // L11023
    const double decide = base + margin - (openish ? kSqlAutoHystDb : 0);              // L11024
    if (autoChan >= decide || sqlSnr >= kSqlAutoSnrOpen) openAt = nowMs;                 // L11025
    const bool gateOpen = (nowMs - openAt) < kSqlAutoHangMs;                             // L11026
    if (!gateOpen) everShut = true;                                                      // L11027
    shown = decide;                                                                      // L11028
    out.decide = decide;                                                                 // L11047 sqlThr = decide
    out.gateOpen = gateOpen;
    const double wantDb = jsnum::round(decide);                                          // L11051
    // L11055–11059 — NaN !== NaN: `wantDb !== trk.sentDb` is true when either is NaN, as here.
    if (gateOpen ? !sentOpen : (sentOpen || !(wantDb == sentDb))) {
        sentOpen = gateOpen;
        if (!gateOpen) sentDb = wantDb;
        out.send = gateOpen ? SqlSend::Open : SqlSend::Threshold;
        out.sendDb = gateOpen ? 0 : decide;
    }
    return out;
}

// ── sqlAutoTrack.ts SqlAutoTrack ─────────────────────────────────────────────────────────────────────────────────
void SqlAutoTrack::reset() {
    base = jsnum::kNaN; near = jsnum::kNaN; openAt = -jsnum::kInf; hasKey_ = false; keyMode_.clear(); shown = jsnum::kNaN;
    hasSent = false; sent = 0; everShut = false;
}

bool SqlAutoTrack::tick(double chan, const SqlChannel& key, double nearExcess, double margin, double nowMs, double maxDb,
                        double snr, double& want) {
    if (!std::isfinite(chan)) return false;
    const double kf = jsnum::round(key.frequency);
    if (!sameKey(hasKey_, keyFreq_, keyMode_, keyLo_, keyHi_, key, kf)) {
        hasKey_ = true; keyFreq_ = kf; keyMode_.assign(key.mode.data(), key.mode.size()); keyLo_ = key.bandwidthLow; keyHi_ = key.bandwidthHigh;
        base = jsnum::kNaN; near = jsnum::kNaN; everShut = false;
    }
    const double nearInst = std::isfinite(nearExcess) ? chan - nearExcess : jsnum::kNaN;
    if (std::isfinite(nearInst)) {
        near = std::isfinite(near) ? near + (nearInst - near) * kSqlNearSmooth : nearInst;
        if (!std::isfinite(base)) base = nearInst;
    }
    const bool openish = (nowMs - openAt) < kSqlAutoHangMs;
    const bool sig = snr >= kSqlAutoSnrSignal;
    const double a = chan < base ? kSqlAutoFall : sig ? 0 : (openish ? (everShut ? 0 : kSqlAutoSeedRise) : kSqlAutoRise);
    base = std::isfinite(base) ? base + (chan - base) * a : chan;
    if (std::isfinite(near) && base > near + kSqlNearCeilDb) base = near + kSqlNearCeilDb;
    if (std::isfinite(near) && base < near - kSqlNearFloorDb) base = near - kSqlNearFloorDb;
    const double decide = base + margin - (openish ? kSqlAutoHystDb : 0);
    if (chan >= decide || snr >= kSqlAutoSnrOpen) openAt = nowMs;
    const bool gateOpen = (nowMs - openAt) < kSqlAutoHangMs;
    if (!gateOpen) everShut = true;
    shown = decide;
    const double w = gateOpen ? kVsSqlOff : jsnum::round(jsnum::min(maxDb, decide));
    if (!std::isfinite(w) || (hasSent && w == sent)) return false;
    hasSent = true; sent = w; want = w;
    return true;
}

}  // namespace vibespec
