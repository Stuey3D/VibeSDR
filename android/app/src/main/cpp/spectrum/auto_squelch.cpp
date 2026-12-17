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
    const double autoChan = f.autoChan;
    out.autoOk = std::isfinite(autoChan);                       // L10967
    if (!(f.enabled && out.autoOk)) return out;                 // L10969
    out.ran = true;
    // L10980–10983 the channel's identity (A's slot while B is active) — any change reseeds.
    const SqlChannel& ch = f.other ? *f.other : f.status;
    const double kf = jsnum::round(ch.frequency);
    if (!(hasKey_ && jsnum::sameKeyNum(kf, keyFreq_) && ch.mode == keyMode_ && jsnum::sameKeyNum(ch.bandwidthLow, keyLo_)
          && jsnum::sameKeyNum(ch.bandwidthHigh, keyHi_))) {
        hasKey_ = true; keyFreq_ = kf; keyMode_.assign(ch.mode.data(), ch.mode.size()); keyLo_ = ch.bandwidthLow; keyHi_ = ch.bandwidthHigh;
        base = jsnum::kNaN; near = jsnum::kNaN; everShut = false;
    }
    // L10990–10992 the neighbour reference
    const double excess = f.other
        ? channelExcessDb(f.bins, f.nBins, f.viewCenterHz, f.viewBwHz, f.other->frequency, f.other->bandwidthLow, f.other->bandwidthHigh)
        : channelExcessDb(f.bins, f.nBins, f.status.frequency, f.bwHz, f.status.frequency, f.status.bandwidthLow, f.status.bandwidthHigh);
    const double nearInst = std::isfinite(excess) ? autoChan - excess : jsnum::kNaN;   // L10993
    if (std::isfinite(nearInst)) {                                                       // L10994–10997
        near = std::isfinite(near) ? near + (nearInst - near) * kSqlNearSmooth : nearInst;
        if (!std::isfinite(base)) base = nearInst;
    }
    const double nowMs = f.nowMs;                                                        // L10998
    const bool openish = (nowMs - openAt) < kSqlAutoHangMs;                              // L11005
    const double sqlSnr = f.sqlSnr;                                                      // L11009
    const double a = autoChan < base ? kSqlAutoFall : sqlSnr >= kSqlAutoSnrSignal ? 0     // L11011–11012
        : (openish ? (everShut ? 0 : kSqlAutoSeedRise) : kSqlAutoRise);
    base = std::isfinite(base) ? base + (autoChan - base) * a : autoChan;                // L11018
    if (std::isfinite(near) && base > near + kSqlNearCeilDb) base = near + kSqlNearCeilDb;      // L11021
    if (std::isfinite(near) && base < near - kSqlNearFloorDb) base = near - kSqlNearFloorDb;    // L11023
    const double decide = base + f.margin - (openish ? kSqlAutoHystDb : 0);              // L11024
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

}  // namespace vibespec
