// gpu_pace.h — ★★★ 12-17 THE NATIVE GPU RENDERER's display driver (docs/v12/NATIVE-GPU-RENDERER.md): WHICH ROWS SHOW on
// each display frame, the screen ease of a fan, and the trace's glide — run by the renderer's own display link instead of
// the Reanimated worklets on the UI thread (enginePoll / paceTick / specTweenTick in WaterfallView.tsx).
//
// A LINE-FOR-LINE PORT of src/utils/wfPace.ts (rowRate, clockPace, rowPace, contPace, paceToCont, shownRate,
// contAtWholeRow, paceToSettled, easeAt, easeCompose), WaterfallView's paceTick + easeStep, and specTweenTick's motion.
// Change one, change both: scripts/test_gpu_pace.ts replays the TS pacer and checks this one gives the same rows,
// fraction and ease, frame for frame (test_gpu_pace.cpp reads its log).
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

namespace vibegpu {

constexpr double PLAYOUT_MS = 40;

struct Pacer {
    // wfPace state (the shared values of WaterfallView, same names without the Sv)
    double pRate = 0.03, pRateN = 0, pRateT = 0;
    double pShown = 0, pAcc = 0, pLead = 0, pCool = 0, pMode = 0;
    double pPos = 0, pCLead = 0, pCTgt = 1, pSRate = 0, pSN = 0, pST = 0, pWrote = 0;
    bool   pCont = false;
    // the screen ease
    double zA0 = 1, zB0 = 0, zT0 = 0, zDur = 0; bool zOn = false;
    // outputs (the shader's uniforms)
    double uHead = 0, scrollFrac = 1, uQuantDraw = 1, uZA = 1, uZB = 0;

    static double jsRound(double x) { return std::floor(x + 0.5); }

    void rowRate(double avail, double t, bool frozen) {
        const double dt = t - pRateT;
        if (frozen || pRateT <= 0 || dt > 2000 || avail < pRateN) { pRateN = avail; pRateT = t; return; }
        if (dt < 500) return;
        const double inst = (avail - pRateN) / dt;
        if (inst > 0) pRate = std::fabs(inst / pRate - 1) > 0.25 ? inst : pRate * 0.6 + inst * 0.4;
        pRateN = avail; pRateT = t;
    }

    double clockPace(double avail, double rate, double gap, bool settled) {
        double shown = pShown;
        const double target = std::max(1.0, rate * PLAYOUT_MS);
        const double expect = rate * gap;
        if (!settled || shown <= 0 || shown > avail || avail - shown > target + 6) {
            shown = avail; pAcc = std::min(0.5, expect / 2); pLead = 0; pCool = 0; pMode = 0;
        } else {
            const double lead0 = avail - shown;
            double lead = pLead;
            const double cool = pCool + 1;
            const bool far = std::fabs(lead - target) > 1.5;
            const bool slipOk = cool >= (far ? 6 : 30);
            const bool filling = pMode == 0;
            if (filling && lead >= target - 0.1) pMode = 1;
            const double shortBy = filling ? 0.1 : 0.7;
            if (!filling && lead < target - shortBy) pMode = 0;
            double inc = expect;
            if ((filling ? cool >= 6 : slipOk) && lead < target - shortBy) { inc = 0; pCool = 0; lead += expect; }
            else if (slipOk && lead > target + 0.7 && lead0 >= 2) { inc = 2 * expect; pCool = 0; lead -= expect; }
            else pCool = cool;
            double acc = pAcc + inc;
            const double maxPer = std::max(1.0, jsRound(expect));
            double n = 0;
            while (acc >= 1 && shown < avail && n < maxPer) { shown++; acc -= 1; n++; }
            if (acc >= 1) acc = std::min(acc, 1 + expect / 2);
            pAcc = acc;
            const double a = std::min(1.0, gap / 500);
            pLead = lead + (avail - shown - lead) * a;
        }
        pShown = shown;
        return shown;
    }

    double rowPace(double avail, double rate, double gap, bool settled, bool clocked) {
        if (clocked) return clockPace(avail, rate, gap, settled);
        double shown = pShown;
        const double target = std::max(1.0, rate * PLAYOUT_MS);
        if (!settled || shown <= 0 || shown > avail || avail - shown > target + 6) {
            shown = avail; pAcc = 0; pLead = 0; pCool = 0; pMode = 0;
        } else {
            const double lead0 = avail - shown;
            double lead = pLead;
            const double expect = rate * gap;
            const double whole = jsRound(expect);
            const double m = expect > 0 ? jsRound(1 / expect) : 0;
            const double cool = pCool + 1;
            const double prevMode = pMode;
            double mode = 0;
            if (expect >= 0.75) { const double e = std::fabs(expect - whole); if (e < 0.15 || (prevMode == whole && e < 0.3)) mode = whole; }
            else if (m >= 2) { const double e = std::fabs(expect * m - 1); if (e < 0.15 || (prevMode == -m && e < 0.3)) mode = -m; }
            if (mode != prevMode) { pMode = mode; pAcc = 0; }
            const bool far = std::fabs(lead - target) > 1.5;
            const bool slipOk = cool >= (far ? 6 : 30);
            if (mode > 0) {
                double step = mode;
                if (slipOk && lead > target + 0.6 && lead0 >= mode + 1) { step = mode + 1; pCool = 0; lead -= 1; }
                else if (slipOk && lead < target - 0.6) { step = 0; pCool = 0; lead += mode; }
                else pCool = cool;
                if (lead0 >= step) shown += step;
                pAcc = 0;
            } else if (mode < 0) {
                const double mm = -mode;
                const double n = pAcc + 1;
                double due = mm, slip = 0;
                if (slipOk && lead > target + 0.6 && lead0 >= 2) { due = mm - 1; slip = -1; }
                else if (slipOk && lead < target - 0.6) { due = mm + 1; slip = 1; }
                if (n >= due && lead0 >= 1) {
                    shown++; pAcc = 0;
                    if (slip != 0) { pCool = 0; lead += slip / mm; } else pCool = cool;
                } else { pAcc = std::min(n, 2 * mm); pCool = cool; }
            } else {
                const double k = std::max(0.85, std::min(1.25, 1 + 0.15 * (lead - target)));
                double acc = pAcc + expect * k;
                while (acc >= 1 && shown < avail) { shown++; acc -= 1; }
                pAcc = std::min(acc, shown == avail ? 1.0 : 2.0);
                pCool = cool;
            }
            const double a = std::min(1.0, gap / 500);
            pLead = lead + (avail - shown - lead) * a;
        }
        pShown = shown;
        return shown;
    }

    double contPace(double avail, double rate, double gap, double target) {
        const double tgt = std::max(0.75, target);
        double pos = pPos;
        if (!(pos > 0) || pos > avail || avail - pos > tgt + 6) {
            pos = std::max(avail > 0 ? 1.0 : 0.0, avail - tgt);
            pCLead = avail - pos;
        } else {
            const double lead = pCLead;
            const double k = std::max(0.97, std::min(1.03, 1 + 0.02 * (lead - tgt)));
            pos = std::min(avail, pos + rate * gap * k);
            const double a = std::min(1.0, gap / 500);
            pCLead = lead + (avail - pos - lead) * a;
        }
        pPos = pos;
        return pos;
    }
    void paceToCont() { pPos = pShown; pCLead = pLead; pCTgt = pLead; }
    void shownRate(double shown, double t) {
        if (pST <= 0 || shown < pSN || t - pST > 3000) { pSN = shown; pST = t; return; }
        const double d = shown - pSN;
        if (d <= 0) return;
        const double per = (t - pST) / d;
        const double r = 1 / per;
        pSRate = pSRate > 0 && std::fabs(r / pSRate - 1) < 0.5 ? pSRate * 0.9 + r * 0.1 : r;
        pSN = shown; pST = t;
    }
    static bool contAtWholeRow(double pos, double rate, double gap) {
        const double frac = pos - std::floor(pos);
        return frac < 1e-6 || 1 - frac <= rate * gap * 1.05;
    }
    void paceToSettled(double avail) {
        pShown = std::min(avail, jsRound(pPos));
        pAcc = 0; pMode = 0;
        pLead = pCLead;
    }
    static void easeAt(double a0, double b0, double t0, double dur, double ts, double& a, double& b) {
        const double p = dur > 0 ? std::min(1.0, std::max(0.0, (ts - t0) / dur)) : 1;
        a = 1 + (a0 - 1) * (1 - p); b = b0 * (1 - p);
    }
    static void easeCompose(double a, double b, double k, double c, double& na, double& nb) {
        if (!(k > 0) || !std::isfinite(c)) { na = 1; nb = 0; return; }
        na = a / k; nb = (b - c) / k;
    }

    /** A new image's screen move (x_old = c + k·x_new): start (or extend) the ease — WaterfallView easeStep. */
    void easeStep(double k, double c, double ts) {
        if (k == 1 && c == 0) return;
        double a = 1, b = 0;
        if (zOn) easeAt(zA0, zB0, zT0, zDur, ts, a, b);
        double na, nb; easeCompose(a, b, k, c, na, nb);
        zA0 = na; zB0 = nb; zT0 = ts;
        zDur = std::max(40.0, std::min(250.0, 1 / std::max(1e-4, pRate)));
        zOn = true;
    }

    /** One display frame — WaterfallView paceTick. `quantAsked` = the engine's quant (0 = continuous), `tgt` = its rate in
     *  rows/ms (0 = none), `clocked` = rowRate > 0. Returns the rows advanced. */
    double tick(double avail, double ts, double gap, bool interacting, double quantAsked, double tgt, bool clocked) {
        rowRate(avail, ts, interacting);
        const double before = uHead;
        const bool wantCont = quantAsked < 0.5;
        const double cRate = clocked && tgt > 0 ? tgt : (pSRate > 0 ? pSRate : pRate);
        if (wantCont && !pCont) { paceToCont(); pCont = true; uQuantDraw = 0; }
        if (pCont) {
            const bool land = !wantCont && contAtWholeRow(pPos, cRate, gap);
            const double pos = contPace(avail, cRate, gap, pCTgt);
            if (land) {
                paceToSettled(avail);
                if (clocked && tgt > 0) pAcc = std::min(0.5, tgt * gap / 2);
                pCont = false;
                uQuantDraw = 1;
                uHead = pShown;
                scrollFrac = 1;
            } else if (interacting || ts - pWrote >= 12) {
                pWrote = ts;
                const double w = std::floor(pos);
                uHead = w + 1;
                scrollFrac = pos - w;
            }
        } else {
            const double shown = rowPace(avail, tgt > 0 ? tgt : pRate, gap, true, clocked && tgt > 0);
            shownRate(shown, ts);
            uHead = shown;
            scrollFrac = 1;
        }
        if (zOn) {
            double a, b; easeAt(zA0, zB0, zT0, zDur, ts, a, b);
            uZA = a; uZB = b;
            if (a == 1 && b == 0) zOn = false;
        }
        return uHead - before;
    }
    /** Anything still moving on screen (a glide, an ease) — the display link must keep running. */
    bool moving() const { return pCont || zOn; }
};

/** The trace's glide — specTweenTick's motion (the web's: a straight line from what is shown to the newest target,
 *  over the gap the targets come at). Ticks every SPEC_TWEEN_MS of display time; `true` = arrived (nothing to redraw). */
struct TraceGlide {
    static constexpr double SPEC_TWEEN_MS = 16;
    std::vector<float> to, disp, from;
    double acc = 0, t0 = 0, span = 100, lastAt = 0;
    bool fresh = false, settled = true;

    void target(const std::vector<float>& v) {
        to = v;
        if (disp.size() != to.size()) disp = to;
        fresh = true; settled = false;
    }
    void clear() { to.clear(); disp.clear(); from.clear(); settled = true; }
    /** Returns true when `disp` changed (redraw). */
    bool tick(double gapMs, double nowMs) {
        if (settled) return false;
        acc += gapMs;
        if (acc < SPEC_TWEEN_MS) return false;
        acc = 0;
        const size_t n = to.size();
        if (!n || disp.size() != n) return false;
        if (fresh) {
            fresh = false;
            if (lastAt > 0) { const double g = nowMs - lastAt; if (g > 20 && g < 1000) span = span * 0.7 + g * 0.3; }
            lastAt = nowMs;
            from = disp;
            t0 = nowMs;
        }
        const double sp = std::max(40.0, std::min(600.0, span * 1.1));
        const double t = std::max(0.0, std::min(1.0, (nowMs - t0) / sp));
        const bool glide = from.size() == n;
        float maxDelta = 0;
        for (size_t i = 0; i < n; i++) {
            const float nd = glide ? (float)(from[i] + (to[i] - from[i]) * t) : to[i];
            disp[i] = nd;
            const float r = std::fabs(to[i] - nd);
            if (r > maxDelta) maxDelta = r;
        }
        if (maxDelta < 0.002f) { acc = 0; settled = true; }
        return true;
    }
};

/** ★★★ 12-20 DOES A ROW UPDATE CHANGE THE PICTURE BY ITSELF? Only a whole image (or the first). A delta's rows are newer than any row
 *  shown — the pacer's head never passes the rows it was given — and they come into view when the head moves, which redraws anyway; so
 *  does motion (uMoLo / uMoHi). Drawing on arrival as well drew the waterfall twice a row whenever the row clock and the display
 *  drifted out of step: 30 rows a second flipped between 30 and 60 draws every ~10 s (Moto G35, nobody touching it). */
inline bool rowsRedraw(bool whole) { return whole; }

}  // namespace vibegpu
