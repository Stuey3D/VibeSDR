// ★★★ b101 THE ADC-OVERLOAD WARNING'S DEBOUNCE + HOLD (vibe_adc_ovl_gate.h), TESTED WITHOUT A RADIO (Stuart 12-02).
//   build:  c++ -O2 -std=c++17 -I android/app/src/main/cpp vibeserver/test-adc-ovl-gate.cpp -o test-adc-ovl-gate
//   run:    ./test-adc-ovl-gate      (silent, instant)
// Synthetic clip sequences per mode, driven at a 20 Hz meter frame (a 10 Hz caller gives the same answers — time is
// bucketed), and a replay of the RX888's night on 2026-12-02 (docker logs on the RX888 box, 19:34–20:52 UTC): every
// "gain step −x dB (found after our own write)" is one clipped window the headroom loop cut for. Expect 0 flags.
#include "vibe_adc_ovl_gate.h"

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

using namespace vibe::adcovl;
static int failures = 0, checks = 0;
static void ok(bool cond, const char* what, const std::string& extra = "") {
    checks++;
    if (cond) { std::printf("   ok   %s %s\n", what, extra.c_str()); return; }
    failures++;
    std::printf("   FAIL %s %s\n", what, extra.c_str());
}

struct Run {
    unsigned raises = 0, toggles = 0;
    double firstOn = -1, onTime = 0, longestOn = 0, longestOff = 1e9;
    std::vector<double> onSpans;
};
/** Drive a gate from t0 to t1 at `hz` with clip(t), autoGain, atFloor(t). Reports raises, edges and on-spans. */
static Run drive(const Profile& p, double t1, std::function<bool(double)> clip, bool autoGain,
                 std::function<bool(double)> floor = [](double) { return false; }, double hz = 20.0) {
    Gate g; Run r; bool was = false; double since = 0;
    const double dt = 1.0 / hz;
    for (double t = 100.0; t < 100.0 + t1; t += dt) {
        const bool on = g.update(t, clip(t - 100.0), autoGain, floor(t - 100.0), p);
        if (on && r.firstOn < 0) r.firstOn = t - 100.0;
        if (on) r.onTime += dt;
        if (on != was) {
            r.toggles++;
            if (!on) { r.onSpans.push_back(t - since); }
            since = t; was = on;
        }
    }
    if (was) r.onSpans.push_back(100.0 + t1 - since);
    r.raises = g.raises();
    for (double s : r.onSpans) r.longestOn = std::max(r.longestOn, s);
    return r;
}
static std::string fmt(const char* f, double v) { char b[64]; std::snprintf(b, sizeof b, f, v); return b; }

int main() {
    std::printf("adc overload gate — bucket %.2f s, hold %.1f s, clear %.1f s\n", kBucketS, kHoldS, kClearS);
    const struct { const char* name; Profile p; double evid; } radios[] = {
        // evid = how long one clip event's evidence lasts at the caller (RX888: one 100 ms window; RSP: a ~100 ms
        //        corroborated latch; RTL: the 1 s window that counted it)
        { "RX888", kRx888, 0.1 }, { "RSP", kRsp, 0.1 }, { "RTL", kRtl, 1.0 },
    };
    for (const auto& R : radios) {
        std::printf("── %s\n", R.name);
        const double e = R.evid;
        // AGC: one clip the loop handles (one evidence lump; two for the fast loops — a straddle) → nothing
        {
            auto r = drive(R.p, 20, [&](double t) { return t >= 5 && t < 5 + 2 * e; }, true);
            ok(r.raises == 0, "AGC: a handled clip burst → no flag", std::to_string(r.raises) + " raises");
        }
        // AGC: a handled clip every 10 s for 5 minutes (the loop's own hold) → nothing
        {
            auto r = drive(R.p, 300, [&](double t) { const double ph = t - 10 * (int)(t / 10); return ph >= 3 && ph < 3 + e; }, true);
            ok(r.raises == 0, "AGC: a handled clip every 10 s for 5 min → no flag", std::to_string(r.raises) + " raises");
        }
        // AGC: clipping that the loop cannot cure (6 s continuous, gain left) → flag, held
        {
            auto r = drive(R.p, 20, [&](double t) { return t >= 2 && t < 8; }, true);
            ok(r.raises == 1 && r.firstOn + r.longestOn >= 8.0 + kClearS - 0.06, "AGC: 6 s of unbroken clipping → one flag, held to 3 s after",
               fmt("first at %.2f s, ", r.firstOn) + fmt("on %.1f s", r.longestOn));
        }
        // AGC at its floor: still clipping → the manual rule (fast)
        {
            auto r = drive(R.p, 20, [&](double t) { return t >= 2 && t < 6; }, true, [](double) { return true; });
            ok(r.raises == 1 && r.firstOn < 2 + (R.p.manualHot + 1) * kBucketS + 0.05,
               "AGC at min gain, persistent clipping → flag (manual timing)", fmt("first at %.2f s", r.firstOn));
        }
        // MANUAL: a 100 ms burst → nothing (on the RTL the evidence is a 1 s window: one spark second)
        {
            auto r = drive(R.p, 20, [&](double t) { return t >= 5 && t < 5 + e; }, false);
            ok(r.raises == 0, "manual: a single burst → no flag", std::to_string(r.raises) + " raises");
        }
        // MANUAL: 1 s of clipping (2 s on the RTL: two spark-proof seconds) → flag, held ≥ kHoldS, one edge up one down
        {
            const double len = R.evid >= 1.0 ? 2.0 : 1.0;
            auto r = drive(R.p, 20, [&](double t) { return t >= 5 && t < 5 + len; }, false);
            ok(r.raises == 1 && r.longestOn >= kHoldS - 1e-6 && r.toggles == 2,
               "manual: sustained clipping → flag held ≥ 2.5 s, no flicker",
               fmt("%.1f s of clipping, ", len) + fmt("on %.2f s", r.longestOn));
        }
        // MANUAL: intermittent clipping (on 150 ms / off 350 ms) for 8 s → raised once, held steadily, dropped once
        {
            auto r = drive(R.p, 20, [&](double t) {
                if (t < 3 || t >= 11) return false;
                if (R.evid >= 1.0) return ((int)(t - 3)) % 3 != 2;   // RTL: two clipping seconds of every three
                const double ph = (t - 3) - 0.5 * (int)((t - 3) / 0.5); return ph < 0.15; }, false);
            ok(r.raises == 1 && r.toggles == 2, "manual: intermittent clipping → one steady flag",
               std::to_string(r.toggles) + " edges, " + fmt("on %.1f s", r.longestOn));
        }
        // the frame rate does not matter: 10 Hz gives the same manual answer as 20 Hz
        {
            auto a = drive(R.p, 20, [&](double t) { return t >= 5 && t < 6.5; }, false, [](double) { return false; }, 10.0);
            auto b = drive(R.p, 20, [&](double t) { return t >= 5 && t < 6.5; }, false, [](double) { return false; }, 20.0);
            ok(a.raises == b.raises, "10 Hz and 20 Hz callers agree", std::to_string(a.raises) + " / " + std::to_string(b.raises));
        }
    }

    // ── REPLAY: the RX888, 2026-12-02 19:34:41 → 20:52:06 UTC, gain AUTO (the headroom loop) ──
    // Each down step = the loop's cut for one clipped 100 ms window (−3 dB light, −6 dB heavy; the logged figure is the
    // smoother's measured step). Up steps are climbs (no clip). Under the OLD rule (any clip → 0.5 s server + 1 s client)
    // each of these was a red flash.
    {
        std::printf("── RX888 replay, 2026-12-02 night\n");
        const double start = 19 * 3600 + 34 * 60 + 41;
        const double downs[] = {   // UTC seconds of day of each "gain step −x dB (found after our own write)"
            19 * 3600 + 50 * 60 + 10, 19 * 3600 + 51 * 60 + 27, 19 * 3600 + 51 * 60 + 53, 20 * 3600 + 5 * 60 + 58,
            20 * 3600 + 26 * 60 + 22, 20 * 3600 + 43 * 60 + 18, 20 * 3600 + 45 * 60 + 5,
        };
        const double end = 20 * 3600 + 52 * 60 + 6;
        int oldFlashes = 0;
        for (double d : downs) (void)d, oldFlashes++;
        // worst case: each event's clip evidence spans two consecutive windows (a heavy cut, a straddle)
        Gate g; unsigned raisedAt20431845 = 0;
        for (double t = start; t < end; t += 0.05) {
            bool clip = false;
            for (double d : downs) if (t >= d - 0.2 && t < d) clip = true;
            g.update(t, clip, true, false, kRx888);
            if (t >= 20 * 3600 + 43 * 60 + 10 && t < 20 * 3600 + 45 * 60 + 15) raisedAt20431845 = g.raises();
        }
        ok(g.raises() == 0, "tonight's 7 handled clips (incl. 20:43:18, 20:45:05) → 0 flags",
           "(old rule: " + std::to_string(oldFlashes) + " red flashes)");
        ok(raisedAt20431845 == 0, "20:43:18 and 20:45:05 specifically → no flag");
        // and the same night with the gain in MANUAL would flag none either: each was a single burst
        Gate m;
        for (double t = start; t < end; t += 0.05) {
            bool clip = false;
            for (double d : downs) if (t >= d - 0.1 && t < d) clip = true;
            m.update(t, clip, false, false, kRx888);
        }
        ok(m.raises() == 0, "the same bursts under manual gain → 0 flags (each a single 100 ms burst)");
    }

    std::printf("%d/%d checks passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
