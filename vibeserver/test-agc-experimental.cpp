// ★★ b101 THE EXPERIMENTAL DAB TIGHT IF + GAIN CLIMB (vibe_agc_experimental.h) — Stuart 12-03.
//   The climb (vibeexpagc::DabClimb): one rung at a time while the converter has room, each judged on MER / BER, back and stop
//   when worse; never on the rail, never past the owner's ceiling, nothing before a settled lock. The separation (with the
//   switch off nothing here is reached; VibeAGC and DAB untouched) is scripts/test-agc-experimental-guard.mjs.
//   ★ The burst AGC for ADS-B / AIS / VDL2 / airband / FM and its tests were retired 12-03 (vibe_agc_experimental.h says why).
//   build: c++ -std=c++17 -O2 -I ../android/app/src/main/cpp -o /tmp/tae test-agc-experimental.cpp
#include "vibe_agc_experimental.h"
#include <algorithm>
#include <cstdio>
#include <random>
#include <string>
#include <utility>
#include <vector>

static int fails = 0, passes = 0;
static void ok(bool c, const char* what) { if (c) { ++passes; std::printf("   ok   %s\n", what); } else { ++fails; std::printf("   FAIL %s\n", what); } }

int main() {
    using namespace vibeexpagc;
    std::printf("\n1. DAB climb (tight IF only): one rung at a time on headroom, judged on MER / BER, back and stop when worse\n");
    {
        // ★ a model of 10D on the Pi 500's V4L: MER rises 0.6 dB a rung until rung `peakAt`, then falls 1 dB a rung; the ADC
        //   peak −16.6 dBFS at rung 10 (8.7 dB), +2 dB a rung
        auto run = [](int start, int peakAt, int ceil, double noise, std::vector<std::string>* logs, int* steps) {
            DabClimb c; c.reset();
            int idx = start; std::mt19937 rng(7); std::normal_distribution<double> nz(0, noise);
            *steps = 0;
            for (double t = 0; t < 300; t += 0.4) {
                DabClimb::In in; in.t = t; in.locked = true; in.fib = 1.0; in.idx = idx; in.ceil = ceil;
                const double merTrue = 11.8 + (idx <= peakAt ? 0.6 * (idx - start) : 0.6 * (peakAt - start) - 1.0 * (idx - peakAt));
                in.mer = merTrue + nz(rng); in.ber = std::max(0.0, 0.03 - 0.002 * (merTrue - 11.8)) ;
                in.peakDbfs = -16.6 + 2.0 * (idx - 10); in.clipPct = in.peakDbfs > -1 ? 0.5 : 0;
                const auto o = c.tick(in);
                if (!o.log.empty() && logs) logs->push_back(o.log);
                if (o.idx >= 0 && o.idx != idx) { idx = o.idx; ++*steps; }
            }
            return std::make_pair(idx, c.phase());
        };
        std::vector<std::string> L; int steps = 0;
        auto r = run(10, 13, 28, 0.05, &L, &steps);
        ok(r.first == 13 && r.second == DabClimb::Phase::Done, "MER peaks 3 rungs up: climbs 10→13, tries 14, steps back to 13 and stops");
        ok(steps == 5, "…in 5 writes (up ×4, back ×1) — never more than one rung at a time");
        bool sawBack = false; for (auto& l : L) sawBack = sawBack || l.find("worse: back") != std::string::npos;
        ok(sawBack, "…the step back is logged with MER / BER before and after");
        auto h = run(10, 40, 28, 0.05, nullptr, &steps);
        ok(h.first == 15 && h.second == DabClimb::Phase::Done, "MER keeps rising: the last step is taken from under −8 dBFS (rung 14, −8.6) and it holds at rung 15 (−6.6 dBFS), off the rail");
        auto c2 = run(10, 40, 12, 0.05, nullptr, &steps);
        ok(c2.first == 12, "never above the owner's ceiling");
        // a step that loses the lock: back at once
        DabClimb c; c.reset(); int idx = 10; double t = 0;
        auto feed = [&](bool locked, double fib) { DabClimb::In in; in.t = t; in.locked = locked; in.fib = fib; in.idx = idx; in.ceil = 28;
                                                   in.mer = 11.8; in.ber = 0.03; in.peakDbfs = -16.6; auto o = c.tick(in); if (o.idx >= 0) idx = o.idx; t += 0.4; return o; };
        while (c.phase() != DabClimb::Phase::Trial && t < 30) feed(true, 1.0);
        ok(idx == 11, "after 3 s locked and a 4 s baseline: one rung up");
        feed(false, 0.0);
        ok(idx == 10 && c.phase() == DabClimb::Phase::Done, "lock lost after the step: back at once, stopped");
        // not locked: nothing moves
        DabClimb w; w.reset(); int moved = 0;
        for (double tt = 0; tt < 60; tt += 0.4) { DabClimb::In in; in.t = tt; in.locked = tt > 1 && tt < 2; in.fib = 0.95; in.idx = 10; in.ceil = 28; in.peakDbfs = -20; if (w.tick(in).idx >= 0) ++moved; }
        ok(moved == 0 && !w.engaged(), "a lock shorter than 3 s: never engages, nothing written (VibeAGC keeps the block)");
        // the rail at any time once engaged: down one, stop
        DabClimb hot; hot.reset(); int hi = 10;
        for (double tt = 0; tt < 4; tt += 0.4) { DabClimb::In in; in.t = tt; in.locked = true; in.fib = 1; in.idx = hi; in.ceil = 28; in.peakDbfs = -20; hot.tick(in); }
        DabClimb::In in; in.t = 4.4; in.locked = true; in.fib = 1; in.idx = hi; in.ceil = 28; in.peakDbfs = -0.5; in.clipPct = 0.2;
        ok(hot.tick(in).idx == 9 && hot.phase() == DabClimb::Phase::Done, "the rail once engaged: one rung down and stop");
    }

    std::printf("\n1b. Pre-lock hot (11A on the Pi 500: locked at a −2.9 dBFS peak): down at once, then held until the lock\n");
    {
        // ★ peak −2.9 dBFS at rung 10, 2 dB a rung; no lock for the first 3 s, then locked
        DabClimb c; c.reset(); int idx = 10, steps = 0, idxAtLock = -1; double firstAt = -1, underAt = -1; bool heldBeforeLock = true;
        std::vector<std::string> L;
        for (double t = 0; t < 20; t += 0.4) {
            DabClimb::In in; in.t = t; in.idx = idx; in.ceil = 28; in.locked = t >= 3.0; in.fib = in.locked ? 1.0 : 0.0;
            in.peakDbfs = -2.9 + 2.0 * (idx - 10); in.mer = 23.5; in.ber = 0.001;
            const auto o = c.tick(in);
            if (!o.log.empty()) L.push_back(o.log);
            if (o.idx >= 0 && o.idx != idx) { if (firstAt < 0) firstAt = t; idx = o.idx; ++steps; }
            if (underAt < 0 && -2.9 + 2.0 * (idx - 10) < DabClimb::kPeakRoomDbfs) underAt = t;
            if (t < 3.0 && !c.preHeld() && firstAt >= 0) heldBeforeLock = false;
            if (idxAtLock < 0 && t >= 3.0) idxAtLock = idx;
        }
        ok(firstAt == 0.0, "hot at the first reading (before any lock): one rung down at once");
        ok(underAt >= 0 && underAt <= 1.6 && idxAtLock == 7, "a rung per 0.5 s (the 0.4 s tick) until the peak is under −8 dBFS (rung 7, −8.9 dBFS) — under 2 s, before the lock");
        ok(heldBeforeLock, "…and held (the shim owns it) until the lock, so VibeAGC's acquisition cannot climb back into it");
        bool logged = false; for (auto& l : L) logged = logged || l.find("pre-lock hot") != std::string::npos;
        ok(logged, "logged as \"pre-lock hot\"");
        ok(c.engaged() && !c.preHeld(), "after the 3 s lock the climb takes over as before");
        // cool from the start: nothing moves, nothing held — VibeAGC's acquisition as before
        DabClimb q; q.reset(); int moved = 0;
        for (double t = 0; t < 3; t += 0.4) { DabClimb::In in; in.t = t; in.idx = 10; in.ceil = 28; in.peakDbfs = -12; if (q.tick(in).idx >= 0) ++moved; }
        ok(moved == 0 && !q.preHeld(), "a cool converter before the lock: nothing written, nothing held");
        // −7 dBFS: not hot enough to start (over −6 starts it), so nothing
        DabClimb w; w.reset(); DabClimb::In wi; wi.t = 0; wi.idx = 10; wi.ceil = 28; wi.peakDbfs = -7.0;
        ok(w.tick(wi).idx < 0, "−7 dBFS before the lock: left alone (only over −6 starts the trim)");
        // never locks: the hold lets go after 15 s
        DabClimb n; n.reset(); int ni = 10; std::string last;
        for (double t = 0; t < 30; t += 0.4) { DabClimb::In in; in.t = t; in.idx = ni; in.ceil = 28; in.peakDbfs = -2.9 + 2.0 * (ni - 10); auto o = n.tick(in); if (o.idx >= 0) ni = o.idx; if (!o.log.empty()) last = o.log; }
        ok(!n.preHeld() && last.find("no lock in 15 s") != std::string::npos, "no lock in 15 s: the gain goes back to VibeAGC");
    }

    std::printf("\n2. DAB tight IF\n");
    ok(kDabTightIfHz > 1536000 && kDabTightIfHz < 2048000, "1.6 MHz: wider than the 1.536 MHz ensemble, narrower than today's 2.048");

    std::printf("\ntest-agc-experimental: %d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
