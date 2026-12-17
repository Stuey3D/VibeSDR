// VibeSDR — BINAURAL TUNING's per-frame driver, native (binaural_tracker.h). Each step mirrors binauralOffset.ts /
// binauralModes.ts in the same order with the same expressions; the reasons are written beside the TS.
#ifdef __clang__
#pragma clang fp contract(off)   // JS never fuses a multiply-add: bit parity (js_num.h)
#endif
#include "binaural_tracker.h"

#include <algorithm>
#include <cmath>

#include "js_num.h"

// ★★ Math.pow. The app's JS engine is Hermes, whose Math.pow is the platform's std::pow — so std::pow here gives on the
//    device exactly what the JS gave there. Node's V8 has its own pow (last-bit differences on ~0.2 % of arguments), so the
//    parity test builds this file with -DVIBE_JS_POW=vibe_fdlibm_pow and gives the TS the same pow (test_fdlibm_pow.h).
#ifndef VIBE_JS_POW
#define VIBE_JS_POW std::pow
#endif

namespace vibespec {

namespace {
using jsnum::kNaN;
using jsnum::kInf;

// String(mode ?? '').toLowerCase() into a small buffer (mode names are short ASCII). Longer → truncated: no mode matches.
struct Lower {
    char b[24]; size_t n = 0;
    explicit Lower(std::string_view s) {
        if (s.size() >= sizeof b) { n = 0; b[0] = 0; tooLong = true; return; }
        for (char c : s) b[n++] = (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c;
    }
    bool tooLong = false;
    bool is(std::string_view x) const { return !tooLong && std::string_view(b, n) == x; }
    template <typename... T> bool any(T... xs) const { return (is(xs) || ...); }
};
bool isAmFamily(const Lower& m) { return m.any("am", "sam", "amn", "amw", "sau", "sal", "ecssu", "ecssl", "dsb"); }

// ★ binauralOffset.ts's ONE SCRATCH (12-17): reused, never shrunk; each use fills its head and sorts it before the next.
std::vector<double>& scratch(size_t n) {
    static thread_local std::vector<double> buf(1024);
    if (buf.size() < n) buf.resize(std::max(n, buf.size() * 2));
    return buf;
}
inline double lin(double db) { return VIBE_JS_POW(10.0, db / 10); }
}  // namespace

// ── binauralPlan / spreadKindFor ────────────────────────────────────────────────────────────────

BinauralPlan binauralPlan(std::string_view mode, double lo, double hi, double binHz) {
    const Lower m(mode);
    const double half = jsnum::max(1, (std::fabs(hi - lo)) / 2);
    const double res = std::isfinite(binHz) && binHz > 0 ? 0.6 * binHz : 0;
    auto plan = [](BinauralKind kind, int source, double dead, double full, double refHz = 0) {
        const double d = jsnum::max(kBinDeadHz, dead);
        return BinauralPlan{kind, source, d, jsnum::max(full, 3 * d), refHz};
    };
    if (m.is("usb")) return plan(BinauralKind::Ssb, kBinSrcSsbUsb, kBinDeadSsbHz, kBinFullSsbHz);
    if (m.is("lsb")) return plan(BinauralKind::Ssb, kBinSrcSsbLsb, kBinDeadSsbHz, kBinFullSsbHz);
    if (m.any("cw", "cwu", "cwl")) return plan(BinauralKind::Peak, kBinSrcGiven, res, kBinFullNarrowHz, (lo + hi) / 2);
    if (isAmFamily(m)) return plan(BinauralKind::Peak, kBinSrcGiven, res, jsnum::max(kBinFullNarrowHz, 0.2 * half));
    if (m.any("fm", "nfm", "wfm")) return plan(BinauralKind::Centroid, kBinSrcGiven, jsnum::max(res, 0.04 * half), 0.5 * half);
    return BinauralPlan{BinauralKind::None, kBinSrcNone, kBinDeadHz, kBinFullNarrowHz, 0};
}

int spreadKindFor(std::string_view mode, double lo, double hi) {
    const Lower m(mode);
    if (m.is("usb")) return kBinSpreadUsb;
    if (m.is("lsb")) return kBinSpreadLsb;
    if (m.any("cw", "cwu", "cwl")) {
        const double mid = (lo + hi) / 2;
        if (std::isfinite(mid) && mid < -50) return kBinSpreadCwLower;
        if (std::isfinite(mid) && mid > 50) return kBinSpreadCwUpper;
        return m.is("cwl") ? kBinSpreadCwLower : kBinSpreadCwUpper;
    }
    return kBinSpreadOff;
}

// ── spectrumOffset ──────────────────────────────────────────────────────────────────────────────

OffsetReading spectrumOffset(const float* bins, size_t nb, const SpecGeom& g, BinauralKind kind, double refHz) {
    const OffsetReading none{false, 0};
    const double n = (double)nb;
    if (nb < 8 || !(g.bwHz > 0) || (kind != BinauralKind::Peak && kind != BinauralKind::Centroid)) return none;
    const double binHz = g.bwHz / n;
    auto toBin = [&](double f) { return (f - g.centerHz) / binHz + n / 2; };
    double a = std::ceil(toBin(g.tuneHz + jsnum::min(g.lo, g.hi)));
    double b = std::floor(toBin(g.tuneHz + jsnum::max(g.lo, g.hi)));
    a = jsnum::max(1, a); b = jsnum::min(n - 2, b);
    if (b - a < 2) return none;
    // ★ NaN a or b: `b - a < 2` is false in JS, every loop then runs zero times, and both kinds end in no reading.
    if (a != a || b != b) return none;
    auto freqOf = [&](double k) { return g.centerHz + (k - n / 2) * binHz; };
    const long ia = (long)a, ib = (long)b;

    if (kind == BinauralKind::Peak) {
        long pk = ia;
        for (long k = ia; k <= ib; k++) if (bins[k] > bins[pk]) pk = k;
        size_t m = 0;
        std::vector<double>& vals = scratch((size_t)(ib - ia + 1));
        for (long k = ia; k <= ib; k++) vals[m++] = bins[k];
        jsnum::sortNanLast(vals.data(), m);
        const double med = vals[m >> 1];
        if (!((double)bins[pk] - med >= 10)) return none;
        const double y0 = bins[pk - 1], y1 = bins[pk], y2 = bins[pk + 1];
        const double den = y0 - 2 * y1 + y2;
        double d = den < 0 ? 0.5 * (y0 - y2) / den : 0;
        if (!std::isfinite(d)) d = 0;
        d = jsnum::max(-0.5, jsnum::min(0.5, d));
        const double hz = freqOf((double)pk + d) - (g.tuneHz + refHz);
        return std::isfinite(hz) ? OffsetReading{true, hz} : none;
    }

    std::vector<double>& allBuf = scratch(nb);
    size_t nf = 0;
    for (size_t k = 0; k < nb; k++) { const double v = bins[k]; if (std::isfinite(v)) allBuf[nf++] = v; }
    if (nf < 8) return none;
    jsnum::sortNanLast(allBuf.data(), nf);
    const double floorLin = lin(allBuf[(size_t)std::floor((double)nf / 4)]);
    double w = 0, wf = 0, pkDb = -kInf;
    for (long k = ia; k <= ib; k++) {
        const double v = bins[k];
        if (!std::isfinite(v)) continue;
        if (v > pkDb) pkDb = v;
        const double e = lin(v) - 2 * floorLin;
        if (e > 0) { w += e; wf += e * freqOf((double)k); }
    }
    if (!(pkDb - 10 * std::log10(floorLin) >= 10) || !(w > 4 * floorLin)) return none;
    const double hz = wf / w - (g.tuneHz + refHz);
    return std::isfinite(hz) ? OffsetReading{true, hz} : none;
}

// ── SsbCoarse ───────────────────────────────────────────────────────────────────────────────────

namespace {
constexpr double kCoarseMaxBinHz = 100, kCoarseVoiceLowHz = 180, kCoarseMarginHz = 3000, kCoarseMinOverlapHz = 300,
                 kCoarseOverDb = 6, kCoarseQuietDb = 3, kCoarseQuietHz = 150, kCoarseSkirtHz = 80, kCoarseTopHz = 600,
                 kCoarseTopDb = 9, kCoarseTopMarginDb = 3, kCoarseAlpha = 0.1, kCoarseVoiceTopHz = 3000,
                 kCoarseSecondMinHz = 300, kCoarseSecondApartHz = 300, kCoarseSeparateMarginHz = 150,
                 kCoarseHoldDecay = 0.983, kCoarseSeparateMinHz = 200;
constexpr int kCoarseMinFrames = 8;
}  // namespace

double coarseVoiceOverlap(double carrierHz, bool lsb, const SpecGeom& g) {
    const double vLo = lsb ? carrierHz - 2700 : carrierHz + kCoarseVoiceLowHz;
    const double vHi = lsb ? carrierHz - kCoarseVoiceLowHz : carrierHz + 2700;
    const double pLo = g.tuneHz + jsnum::min(g.lo, g.hi), pHi = g.tuneHz + jsnum::max(g.lo, g.hi);
    return jsnum::min(vHi, pHi) - jsnum::max(vLo, pLo);
}

void SsbCoarse::reset() {
    // ★ As the TS: startHz is NOT reset (the empty arrays force the next frame's slide anyway).
    gridHz_ = 0; pow_.clear(); cnt_.clear(); hold_.clear(); floorNow_ = 0; hasLastG_ = false;
}

CoarseReading SsbCoarse::onFrame(const float* bins, size_t nb, const SpecGeom& g, bool lsb) {
    const CoarseReading none{false, 0, false, kNaN};
    const double n = (double)nb;
    if (nb < 8 || !(g.bwHz > 0) || !std::isfinite(g.tuneHz)) return none;
    const double binHz = g.bwHz / n;
    if (binHz > kMaxBinHz) { reset(); return none; }
    if (!(std::fabs(binHz - gridHz_) <= 0.01 * binHz)) {
        gridHz_ = binHz; pow_.clear(); cnt_.clear(); hold_.clear();
    }
    const double lo = jsnum::min(g.lo, g.hi), hi = jsnum::max(g.lo, g.hi);
    const double grid = gridHz_;
    const double start = std::floor((g.tuneHz + lo - kCoarseMarginHz) / grid) * grid;
    const double cellsD = std::ceil((hi - lo + 2 * kCoarseMarginHz) / grid) + 1;
    // ★ A NaN / non-positive cell count: the TS's typed arrays come out empty (ToIndex), its loops never run, and it ends
    //   with no reading — the same here.
    const size_t cells = (cellsD >= 1 && std::isfinite(cellsD)) ? (size_t)cellsD : 0;
    if (pow_.size() != cells || !(start == startHz_)) {
        npow_.assign(cells, 0); ncnt_.assign(cells, 0); nhold_.assign(cells, 0);
        const double shift = jsnum::round((start - startHz_) / grid);
        for (size_t i = 0; i < cells; i++) {
            const double j = (double)i + shift;
            if (j >= 0 && j < (double)pow_.size()) { const size_t jj = (size_t)j; npow_[i] = pow_[jj]; ncnt_[i] = cnt_[jj]; nhold_[i] = hold_[jj]; }
        }
        pow_.swap(npow_); cnt_.swap(ncnt_); hold_.swap(nhold_); startHz_ = start;
    }
    if (cells == 0) return none;
    for (size_t i = 0; i < cells; i++) {
        const double k = jsnum::round((start + (double)i * grid - g.centerHz) / binHz + n / 2);
        if (k < 0 || k >= n) continue;
        if (k != k) continue;   // NaN index → bins[NaN] is undefined → not finite
        const double v = bins[(size_t)k];
        if (!std::isfinite(v)) continue;
        const double p = VIBE_JS_POW(10.0, v / 10);
        pow_[i] = cnt_[i] == 0 ? p : pow_[i] + kCoarseAlpha * (p - pow_[i]);
        if (cnt_[i] < 60000) cnt_[i]++;
    }
    for (size_t i = 0; i < cells; i++) hold_[i] = jsnum::max(pow_[i], hold_[i] * kCoarseHoldDecay);
    std::vector<double>& ripe = scratch(cells);
    size_t nr = 0;
    for (size_t i = 0; i < cells; i++) if (cnt_[i] >= kCoarseMinFrames) ripe[nr++] = pow_[i];
    if ((double)nr < (double)cells / 2) return none;
    jsnum::sortNanLast(ripe.data(), nr);
    const double floor = ripe[(size_t)std::floor((double)nr / 10)];
    if (!(floor > 0)) return none;
    floorNow_ = floor; lastG_ = g; hasLastG_ = true;

    const long C = (long)cells;
    auto dbOver = [&](long i) -> double {
        if (i < 0 || i >= C) return kNaN;
        return cnt_[(size_t)i] >= kCoarseMinFrames ? 10 * std::log10(jsnum::max(pow_[(size_t)i], 1e-30) / floor) : kNaN;
    };
    auto at = [&](long j) { return dbOver(lsb ? C - 1 - j : j); };
    const long kq = (long)jsnum::max(1, jsnum::round(kCoarseQuietHz / grid));
    const long kTop = (long)jsnum::max(1, jsnum::round(kCoarseTopHz / grid));
    const long kVoice = (long)jsnum::max((double)(kTop + 1), jsnum::round(2700 / grid));
    double best = -1, bestCarrier = 0; long bestE = -1;
    found_ov_.clear(); found_c_.clear(); edges_.clear();
    const long ks = (long)jsnum::round(kCoarseSkirtHz / grid);
    for (long e = kq + ks; e < C; e++) {
        const double de = at(e);
        if (!(de >= kCoarseOverDb) || at(e - 1) >= kCoarseOverDb) continue;
        double qs = 0, qmax = -kInf; long qn = 0;
        for (long j = e - ks - kq; j < e - ks; j++) {
            const double d = at(j);
            if (!std::isfinite(d)) { qn = -1; break; }
            qs += d; qn++; qmax = jsnum::max(qmax, d);
        }
        if (qn <= 0 || qs / (double)qn > kCoarseQuietDb || qmax >= kCoarseOverDb) continue;
        double top = -kInf, rest = -kInf; long cover = 0;
        const long jEnd = std::min(C, e + kVoice);
        for (long j = e; j < jEnd; j++) {
            const double d = at(j);
            if (!std::isfinite(d)) continue;
            if (j < e + kTop) top = jsnum::max(top, d); else rest = jsnum::max(rest, d);
            if (d >= kCoarseOverDb) cover++;
        }
        if (!(top >= kCoarseTopDb) || top < rest - kCoarseTopMarginDb || (double)cover * grid < 500) continue;
        edges_.push_back((int)e);
        const double dq = at(e - 1);
        const double t = de > dq ? (de - kCoarseOverDb) / (de - dq) : 0.5;
        const double iIn = lsb ? (double)(C - 1 - e) : (double)e, iOut = lsb ? (double)(C - e) : (double)(e - 1);
        const double edgeHz = start + (iIn + (iOut - iIn) * jsnum::max(0, jsnum::min(1, t))) * grid;
        const double binComp = 0.5 * jsnum::max(0, grid - 50);
        const double carrier = lsb ? edgeHz + kCoarseVoiceLowHz - binComp : edgeHz - kCoarseVoiceLowHz + binComp;
        const double ov = coarseVoiceOverlap(carrier, lsb, g);
        if (ov >= kCoarseMinOverlapHz) { found_ov_.push_back(ov); found_c_.push_back(carrier); }
        if (ov >= kCoarseMinOverlapHz && ov > best) { best = ov; bestCarrier = carrier; bestE = e; }
    }
    if (best < 0) return none;
    double second = kNaN, secondOv = -1;
    for (size_t i = 0; i < found_ov_.size(); i++) {
        const double ov = found_ov_[i], c = found_c_[i];
        if (std::fabs(c - bestCarrier) >= kCoarseSecondApartHz && ov > secondOv) { secondOv = ov; second = c; }
    }
    if (!std::isfinite(second) && bestE >= 0) {
        const long k0 = bestE + (long)jsnum::round((kCoarseVoiceTopHz + kCoarseSkirtHz - kCoarseVoiceLowHz) / grid);
        const long kLen = (long)jsnum::round(2700 / grid);
        long occ = 0, top = -1, run = 0;
        const long jEnd = std::min(C, k0 + kLen);
        for (long j = k0; j < jEnd; j++) {
            const double d = at(j);
            if (d >= kCoarseOverDb) { occ++; run = 0; top = j; }
            else if (std::isfinite(d) && (double)(++run) * grid > 300) break;
        }
        const long ownLo = bestE + (long)jsnum::round(1000 / grid);
        bool own = false;
        for (int e2 : edges_) if (e2 > ownLo && e2 <= top) { own = true; break; }
        if ((double)occ * grid >= kCoarseSecondMinHz && top >= 0 && !own) {
            const double topHz = start + (double)(lsb ? C - 1 - top : top) * grid;
            const double c2 = lsb ? topHz + 2700 : topHz - 2700;
            if (std::fabs(c2 - bestCarrier) >= kCoarseSecondApartHz && coarseVoiceOverlap(c2, lsb, g) >= kCoarseMinOverlapHz) second = c2;
        }
    }
    if (std::isfinite(second) && !separate(bestCarrier, second, lsb)) second = kNaN;
    return CoarseReading{true, bestCarrier, false, second};
}

bool SsbCoarse::separate(double c1, double c2, bool lsb) const {
    if (!hasLastG_ || !(floorNow_ > 0) || !(gridHz_ > 0) || !std::isfinite(c1) || !std::isfinite(c2)) return false;
    const SpecGeom& g = lastG_;
    const double grid = gridHz_;
    const double m = kCoarseSeparateMarginHz + grid;
    const double pLo = g.tuneHz + jsnum::min(g.lo, g.hi), pHi = g.tuneHz + jsnum::max(g.lo, g.hi);
    auto band = [&](double c, double w, double& lo, double& hi) {
        if (lsb) { lo = c - 2700 - w; hi = c - kCoarseVoiceLowHz + w; } else { lo = c + kCoarseVoiceLowHz - w; hi = c + 2700 + w; }
    };
    const double thr = floorNow_ * VIBE_JS_POW(10.0, kCoarseOverDb / 10);
    auto own = [&](double a, double b) {
        double aLo, aHi, bLo, bHi;
        band(a, 0, aLo, aHi); band(b, m, bLo, bHi);
        long cnt = 0;
        for (size_t i = 0; i < hold_.size(); i++) {
            if (cnt_[i] < kCoarseMinFrames) continue;
            const double f = startHz_ + (double)i * grid;
            if (f < pLo || f > pHi || f < aLo || f > aHi || (f >= bLo && f <= bHi)) continue;
            if (hold_[i] >= thr) cnt++;
        }
        return (double)cnt * grid >= kCoarseSeparateMinHz;
    };
    return own(c1, c2) && own(c2, c1);
}

// ── BinauralTracker ─────────────────────────────────────────────────────────────────────────────

void BinauralTracker::reset() {
    present = false; srcHas_ = false; srcSource_ = 0; srcDead_ = 0; srcFull_ = 0; dial_ = kNaN; stereo_ = -1; smooth_ = kNaN;
    peakAbs_ = kNaN; peakCand_ = kNaN; peakCandN_ = 0;
    lastOkAt_ = -kInf; sentHz_ = kNaN; sentOk_ = false; sentAt_ = -kInf;
    spreadSent_ = -1; coarse_.reset(); coarseKey_ = -1; coarseHz_ = kNaN; coarseAt_ = -kInf;
    coarseSentHz_ = kNaN; coarseSentOk_ = false; coarseSentAt_ = -kInf;
    seen_.clear(); firstHz = kNaN; secondHz = kNaN; secondSentHz_ = kNaN; secondSentOk_ = false; secondSentAt_ = -kInf;
}

void BinauralTracker::setStereo(int hint) {
    if (hint == stereo_) return;
    stereo_ = hint;
    if (sink_) sink_->setBinauralStereo(hint);
}

OffsetReading BinauralTracker::onFrame(const float* bins, size_t nb, const SpecGeom& g, std::string_view mode, double now) {
    const double binHz = nb > 0 ? g.bwHz / (double)nb : 0;
    const BinauralPlan p = binauralPlan(mode, g.lo, g.hi, binHz);
    const double rDead = jsnum::round(p.deadHz), rFull = jsnum::round(p.fullHz);
    if (!(srcHas_ && srcSource_ == p.source && jsnum::sameKeyNum(srcDead_, rDead) && jsnum::sameKeyNum(srcFull_, rFull))) {
        const bool kindChanged = !srcHas_ || srcSource_ != p.source;
        srcHas_ = true; srcSource_ = p.source; srcDead_ = rDead; srcFull_ = rFull;
        if (sink_) sink_->setBinauralSource(p.source, p.deadHz, p.fullHz);
        if (kindChanged) {
            smooth_ = kNaN; lastOkAt_ = -kInf; sentHz_ = kNaN; sentOk_ = false;
            coarseKey_ = -1; coarseSentHz_ = kNaN; coarseSentOk_ = false; coarseSentAt_ = -kInf;
            seen_.clear(); secondSentHz_ = kNaN; secondSentOk_ = false; secondSentAt_ = -kInf;
        }
    }
    if (std::isfinite(g.tuneHz) && !(std::fabs(g.tuneHz - dial_) < kBinDialMoveHz)) {
        if (std::isfinite(dial_)) smooth_ = kNaN;
        peakAbs_ = kNaN; peakCand_ = kNaN; peakCandN_ = 0;
        dial_ = g.tuneHz;
        if (sink_) sink_->setBinauralDial(g.tuneHz);
    }
    const int kind = spreadKindFor(mode, g.lo, g.hi);
    if (kind != spreadSent_) {
        spreadSent_ = kind;
        if (sink_) sink_->setBinauralSpread(kind, kBinSpreadEdgeLo, kBinSpreadEdgeHi);
    }
    if (p.kind == BinauralKind::Ssb) {
        coarseFrame(bins, nb, g, p.source == kBinSrcSsbLsb, now);
        present = !seen_.empty();
        return OffsetReading{false, 0};
    }
    present = false;
    if (p.kind != BinauralKind::Peak && p.kind != BinauralKind::Centroid) return OffsetReading{false, 0};

    OffsetReading r = spectrumOffset(bins, nb, g, p.kind, p.refHz);
    if (r.ok && p.kind == BinauralKind::Peak) {
        const double abs = g.tuneHz + p.refHz + r.hz;
        const double jump = jsnum::max(kPeakJumpBins * binHz, kPeakJumpMinHz);
        if (!std::isfinite(peakAbs_) || std::fabs(abs - peakAbs_) <= jump) {
            peakAbs_ = abs; peakCandN_ = 0;
        } else {
            if (std::isfinite(peakCand_) && std::fabs(abs - peakCand_) <= jump) peakCandN_++;
            else { peakCand_ = abs; peakCandN_ = 1; }
            if (peakCandN_ >= kPeakPersist) { peakAbs_ = abs; peakCandN_ = 0; smooth_ = kNaN; }
            else r.ok = false;
        }
    }
    if (r.ok) {
        const double a = p.kind == BinauralKind::Peak ? 0.5 : 0.25;
        smooth_ = std::isfinite(smooth_) ? smooth_ + a * (r.hz - smooth_) : r.hz;
        lastOkAt_ = now;
    }
    const bool am = isAmFamily(Lower(mode));
    const bool ok = std::isfinite(smooth_) && now - lastOkAt_ <= (am ? kAmHoldMs : kHoldMs);
    const double hz = ok ? smooth_ : 0;
    present = ok;
    const bool changed = ok != sentOk_ || (ok && !(std::fabs(hz - sentHz_) < 1));
    if (changed && now - sentAt_ >= kPushMs) {
        if (sink_) sink_->setBinauralOffset(hz, ok);
        sentHz_ = hz; sentOk_ = ok; sentAt_ = now;
    }
    return OffsetReading{ok, hz};
}

void BinauralTracker::coarseFrame(const float* bins, size_t nb, const SpecGeom& g, bool lsb, double now) {
    const int key = lsb ? 1 : 0;
    if (key != coarseKey_) { coarseKey_ = key; coarse_.reset(); coarseHz_ = kNaN; coarseAt_ = -kInf; seen_.clear(); }
    const CoarseReading r = coarse_.onFrame(bins, nb, g, lsb);
    if (r.ok) { coarseHz_ = r.carrierHz; coarseAt_ = now; }
    if (r.ok) {
        const double hzs[2] = {r.carrierHz, r.secondHz};
        for (double hz : hzs) {
            if (!std::isfinite(hz)) continue;
            Seen* v = nullptr;
            for (Seen& x : seen_) if (std::fabs(x.hz - hz) < kCoarseSecondApartHz) { v = &x; break; }
            if (v) { v->hz = hz; v->at = now; v->n++; } else seen_.push_back(Seen{hz, now, 1});
        }
    }
    seen_.erase(std::remove_if(seen_.begin(), seen_.end(), [&](const Seen& x) {
        return !(now - x.at <= kCoarseHoldMs && coarseVoiceOverlap(x.hz, lsb, g) >= kCoarseMinOverlapHz);
    }), seen_.end());
    const bool okFirst = std::isfinite(coarseHz_) && now - coarseAt_ <= kCoarseHoldMs
        && (r.ok || coarseVoiceOverlap(coarseHz_, lsb, g) >= kCoarseMinOverlapHz);
    const double binHz = nb > 0 ? g.bwHz / (double)nb : kInf;
    const bool fine = binHz <= kCoarseMaxBinHz;
    firstHz = okFirst ? coarseHz_ : kNaN;
    {
        const Seen* other = nullptr;
        if (std::isfinite(coarseHz_))
            for (const Seen& x : seen_)
                if (x.n >= kSecondMinFrames && std::fabs(x.hz - coarseHz_) >= kCoarseSecondApartHz
                    && coarseVoiceOverlap(x.hz, lsb, g) >= kSecondMinOverlapHz && (!other || x.at > other->at)
                    && coarse_.separate(coarseHz_, x.hz, lsb)) other = &x;
        const bool ok2 = other != nullptr && okFirst;
        const double hz2 = ok2 ? other->hz : 0;
        secondHz = ok2 ? hz2 : kNaN;
        const bool changed2 = ok2 != secondSentOk_ || (ok2 && !(std::fabs(hz2 - secondSentHz_) < 10));
        if (changed2 && now - secondSentAt_ >= kPushMs) {
            if (sink_) sink_->setBinauralSsbHint2(hz2, ok2);
            secondSentHz_ = hz2; secondSentOk_ = ok2; secondSentAt_ = now;
        }
    }
    const bool ok = okFirst && fine;
    const double hz = ok ? coarseHz_ : 0;
    const bool changed = ok != coarseSentOk_ || (ok && !(std::fabs(hz - coarseSentHz_) < 10));
    if (changed && now - coarseSentAt_ >= kPushMs) {
        if (sink_) sink_->setBinauralSsbHint(hz, ok);
        coarseSentHz_ = hz; coarseSentOk_ = ok; coarseSentAt_ = now;
    }
}

// ── binauralModes.ts: sigFamily / OnSignalGate ──────────────────────────────────────────────────

SigFamily sigFamily(std::string_view mode) {
    const Lower m(mode);
    if (m.any("am", "sam", "sau", "sal", "ecssu", "ecssl", "dsb", "amn", "amw")) return SigFamily::Am;
    if (m.any("usb", "lsb", "cw", "cwu", "cwl")) return SigFamily::Iq;
    return SigFamily::None;
}

void OnSignalGate::reset() { on = false; fam_ = SigFamily::None; dial_ = kNaN; restAt_ = -kInf; candAt_ = kNaN; lockDial_ = kNaN; }

bool OnSignalGate::step(SigFamily fam, double dialHz, OffsetReading carrier, bool present, double now, const SigView* view) {
    if (fam != fam_) { reset(); fam_ = fam; }
    if (fam == SigFamily::None) return (on = false);
    const bool moved = std::isfinite(dialHz) && !(std::fabs(dialHz - dial_) < kMoveHz);
    if (moved) { dial_ = dialHz; restAt_ = now; }
    if (on) {
        if (fam == SigFamily::Am ? !(std::fabs(dial_ - lockDial_) <= kAmExitHz) : moved) { on = false; candAt_ = kNaN; }
        if (on || fam != SigFamily::Am) return on;
    }
    const double binHz = view && view->binHz > 0 ? view->binHz : 0;
    if (fam == SigFamily::Am && binHz > 0 && view->passHz < kAmMinBins * binHz) {
        return now - restAt_ >= kAmCoarseRestMs ? lock(dial_) : false;
    }
    if (fam == SigFamily::Am) {
        const bool sig = carrier.ok && std::isfinite(carrier.hz);
        const double enter = jsnum::max(kAmEnterHz, kAmEnterBins * binHz);
        if (sig && std::fabs(carrier.hz) <= enter) {
            if (candAt_ != candAt_) candAt_ = now;
            if (now - candAt_ >= kAmEnterMs) return lock(dial_);
        } else if (sig) candAt_ = kNaN;
        return false;
    }
    if (present && now - restAt_ >= kRestMs) on = true;
    return on;
}

// ── SDRScreen L10741–10754 ──────────────────────────────────────────────────────────────────────

OffsetReading BinauralFrameDriver::step(const BinauralFrameIn& in) {
    const OffsetReading r = tracker.onFrame(in.bins, in.nBins, in.geom, in.trackerMode, in.nowMs);
    if (in.serverLive) {
        SigView v;
        v.binHz = in.nBins > 0 ? in.geom.bwHz / (double)in.nBins : 0;
        v.passHz = std::fabs(in.geom.hi - in.geom.lo);
        const bool on = gate.step(sigFamily(in.statusMode), in.dialHz, r, tracker.present, in.nowMs, &v);
        tracker.setStereo(binauralStereoHint(in.serverIq, on));
    }
    return r;
}

}  // namespace vibespec
