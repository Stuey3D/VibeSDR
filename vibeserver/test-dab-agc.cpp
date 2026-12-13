#include <cmath>
// ★★★ b101 THE RTL DAB AGC (vibe_dab_agc.h) — the standard for an RTL whose tuner can narrow its IF filter (Stuart 12-03).
//   The climb (vibedabagc::DabClimb): one rung at a time while the converter has room, each judged on MER / BER, back and stop
//   when worse; never on the rail, never past the owner's ceiling, nothing before a settled lock and a real BER; a hot converter
//   trimmed at once before or after the lock; a block entered at its own gain and held; only a settled gain remembered; the
//   band scan (hold + trim, no climb) and the DX sweep (the whole AGC, waiting on a weak block's climb).
//   Which radios run it, and that every other one runs the previous path unchanged: scripts/test-dab-agc-guard.mjs.
//   build: c++ -std=c++17 -O2 -I ../android/app/src/main/cpp -o /tmp/tda test-dab-agc.cpp
#include "vibe_dab_agc.h"
#include <algorithm>
#include <cstdio>
#include <random>
#include <string>
#include <utility>
#include <vector>

static int fails = 0, passes = 0;
static void ok(bool c, const char* what) { if (c) { ++passes; std::printf("   ok   %s\n", what); } else { ++fails; std::printf("   FAIL %s\n", what); } }

int main() {
    using namespace vibedabagc;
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
        ok(steps == 4, "…in 4 writes (12-12: 10→12 two rungs while the converter is quiet, 13, 14, back to 13)");
        bool sawBack = false; for (auto& l : L) sawBack = sawBack || l.find("worse: back") != std::string::npos;
        ok(sawBack, "…the step back is logged with MER / BER before and after");
        auto h = run(10, 40, 28, 0.05, nullptr, &steps);
        // ★ 12-13: was "holds at rung 15 (−6.6)" — the trial to 17 ran hot and cooling took TWO rungs, off rung 16 too, the rung
        //   it had just kept for better MER (Stuart's 7D on the V4L). Now back to 16 and held there (see 1c10).
        ok(h.first == 16 && h.second == DabClimb::Phase::Done, "MER keeps rising: up to rung 16 (−4.6 dBFS, kept), 17 runs hot, back to 16 and held — not on down to 15");
        auto c2 = run(10, 40, 12, 0.05, nullptr, &steps);
        ok(c2.first == 12, "never above the owner's ceiling");
        // a step that loses the lock: back at once
        DabClimb c; c.reset(); int idx = 10; double t = 0;
        auto feed = [&](bool locked, double fib) { DabClimb::In in; in.t = t; in.locked = locked; in.fib = fib; in.idx = idx; in.ceil = 28;
                                                   in.mer = 11.8; in.ber = 0.03; in.peakDbfs = -16.6; auto o = c.tick(in); if (o.idx >= 0) idx = o.idx; t += 0.4; return o; };
        while (c.phase() != DabClimb::Phase::Trial && t < 30) feed(true, 1.0);
        ok(idx == 12, "after 3 s locked and a 4 s baseline: two rungs up (12-12: the converter quiet, −16.6 dBFS)");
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
            if (underAt < 0 && -2.9 + 2.0 * (idx - 10) < DabClimb::kTrimToDbfs) underAt = t;
            if (t < 3.0 && !c.preHeld() && firstAt >= 0) heldBeforeLock = false;
            if (idxAtLock < 0 && t >= 3.0) idxAtLock = idx;
        }
        ok(firstAt == 0.0, "hot at the first reading (before any lock): one rung down at once");
        ok(underAt >= 0 && underAt <= 1.6 && idxAtLock == 8, "a rung per 0.5 s (the 0.4 s tick) until the peak is under −6 dBFS (rung 8, −6.9 dBFS; 12-12: was −8) — under 2 s, before the lock");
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

    std::printf("\n1c. Hot after the lock (11D on the Pi 500: −2.2 dBFS at 2.7 dB): down every 0.5 s until under −8, then held; again if it strengthens\n");
    {
        // ★ peak −2.2 dBFS at rung 10, 2.5 dB a rung (2.7 → 1.4 dB moved it −1.8 → −4.3); locked from the start; at 60 s the
        //   signal strengthens by 5 dB. Ticks every 0.5 s (the shim's fast call while hot).
        DabClimb c; c.reset(); int idx = 10, firstDown = -1; double boost = 0, underAt = -1, firstAt = -1; int idxAt40 = -1, steps = 0;
        std::vector<std::string> L;
        for (double t = 0; t < 120; t += 0.5) {
            if (t >= 60) boost = 5.0;
            DabClimb::In in; in.t = t; in.idx = idx; in.ceil = 28; in.locked = true; in.fib = 1.0; in.mer = 23; in.ber = 0.001;
            in.peakDbfs = -2.2 + 2.5 * (idx - 10) + boost;
            const auto o = c.tick(in);
            if (!o.log.empty()) L.push_back(o.log);
            if (o.idx >= 0 && o.idx != idx) { if (firstAt < 0) { firstAt = t; firstDown = o.idx; } idx = o.idx; ++steps; }
            if (t < 60 && underAt < 0 && firstAt >= 0 && -2.2 + 2.5 * (idx - 10) < DabClimb::kTrimToDbfs) underAt = t;
            if (idxAt40 < 0 && t >= 40) idxAt40 = idx;
        }
        // the pre-lock trim takes it first (locked but not yet settled = still before the climb holds it) — either way:
        ok(firstDown == 9, "hot: one rung down at once");
        char b[200]; std::snprintf(b, sizeof b, "…and on, a rung per 0.5 s, until under −6 dBFS (by %.1f s) — not stopped after one rung at −4.3; settled at rung %d (%.1f dBFS, under −6)",
                                   underAt, idxAt40, -2.2 + 2.5 * (idxAt40 - 10));
        ok(underAt >= 0 && underAt <= 1.5 && idxAt40 >= 7 && -2.2 + 2.5 * (idxAt40 - 10) < DabClimb::kPreHotDbfs, b);
        ok(idx == 6, "+5 dB at 60 s (the signal strengthens past −6): stepped down again until under −6 (rung 6)");
        bool held = false; for (auto& l : L) held = held || l.find("holding here") != std::string::npos || l.find("pre-lock hot") != std::string::npos;
        ok(held, "logged");
        // after the lock, engaged: the same rule (not the old one-rung stop)
        DabClimb e; e.reset(); int ei = 10;
        for (double t = 0; t < 8; t += 0.5) { DabClimb::In in; in.t = t; in.idx = ei; in.ceil = 28; in.locked = true; in.fib = 1; in.mer = 23; in.ber = 0.001; in.peakDbfs = -12 + 2.5 * (ei - 10); auto o = e.tick(in); if (o.idx >= 0) ei = o.idx; }
        const int before = ei;   // engaged and climbing (cool); now the signal jumps 10 dB
        for (double t = 8; t < 14; t += 0.5) { DabClimb::In in; in.t = t; in.idx = ei; in.ceil = 28; in.locked = true; in.fib = 1; in.mer = 23; in.ber = 0.001; in.peakDbfs = -2 + 2.5 * (ei - before); auto o = e.tick(in); if (o.idx >= 0) ei = o.idx; }
        ok(e.engaged() && -2 + 2.5 * (ei - before) < DabClimb::kTrimToDbfs && ei == before - 2,
           "engaged, then 10 dB stronger (−2 dBFS): two rungs down, to under −6 dBFS, climb stopped");
    }

    std::printf("\n1c2. 12-12 (Pi 500 10D): a ONE-SECOND peak is not judged twice, and a peak that does not follow the gain is not the multiplex\n");
    {
        // ★ the shim's peak is a 1 s maximum: model it — the reading at t is the worst of the last second's instantaneous peaks
        auto run = [](bool follows, int& idxOut, std::vector<std::string>& L) {
            DabClimb c; c.reset(); int idx = 10; std::vector<std::pair<double,double>> hist;
            for (double t = 0; t < 40; t += 0.5) {
                // ★ cool (−12) until the climb has engaged, as on the Pi 500 (it climbed, then the peak came); from 20 s: −5.9 at rung 10
                // ★ 12-12 night: after the lock the hot line is −3 (kHotAfterDbfs) — the burst is −2.9 here (was −3.9 against −4)
                const double inst = t < 20 ? -12.0 - 1.0 * (10 - idx) : (follows ? -2.9 + 1.0 * (idx - 10) : -2.9);
                hist.push_back({t, inst});
                double held = -99; for (auto& h : hist) if (t - h.first < 1.0) held = std::max(held, h.second);
                DabClimb::In in; in.t = t; in.idx = idx; in.ceil = 10; in.locked = true; in.fib = 1; in.mer = 13.6; in.ber = 0.012; in.peakDbfs = held;   // ★ ceil: the climb tops out at rung 10
                const auto o = c.tick(in);
                if (!o.log.empty()) L.push_back(o.log);
                if (o.idx >= 0 && o.idx != idx) { idx = o.idx; }
            }
            idxOut = idx;
        };
        int a = -1, n = -1; std::vector<std::string> La, Ln;
        run(true, a, La);
        if (std::getenv("V")) { for (auto& l : La) std::printf("      A %s\n", l.c_str()); std::printf("      A idx %d\n", a); }
        ok(a == 6, "a peak that follows (1 dB a rung, −2.9 at rung 10): down to rung 6 (−6.9 dBFS) — no overshoot past it on a stale reading");
        run(false, n, Ln);
        if (std::getenv("V")) { for (auto& l : Ln) std::printf("      N %s\n", l.c_str()); std::printf("      N idx %d\n", n); }
        bool said = false; for (auto& l : Ln) said = said || l.find("did not come down") != std::string::npos;
        ok(n == 9 && said, "a peak that does not follow (a −2.9 burst at every gain): ONE rung down, then held and said — not 16.6 → 8.7");
        // the rail still wins
        DabClimb c; c.reset(); int idx = 10;
        for (double t = 0; t < 4; t += 0.5) { DabClimb::In in; in.t = t; in.idx = idx; in.ceil = 28; in.locked = true; in.fib = 1; in.mer = 13; in.ber = 0.01; in.peakDbfs = -3.9; in.clipPct = t >= 2.5 ? 0.5 : 0; auto o = c.tick(in); if (o.idx >= 0) idx = o.idx; }
        ok(idx < 9, "…but samples on the rail still step it down, peak rule aside or not");
    }

    std::printf("\n1c3. 12-12 the same before the lock (Pi 500 10D: 16.6 -> 12.5 dB pre-lock on -6.9, -6.6, -6.6)\n");
    {
        auto run = [](bool follows, int& idxOut, std::vector<std::string>& L) {
            DabClimb c; c.reset(); c.hold(0); int idx = 10; std::vector<std::pair<double,double>> hist;
            for (double t = 0; t < 8; t += 0.5) {
                const double inst = follows ? -3.6 + 1.0 * (idx - 10) : -3.6;
                hist.push_back({t, inst});
                double held = -99; for (auto& h : hist) if (t - h.first < 1.0) held = std::max(held, h.second);
                DabClimb::In in; in.t = t; in.idx = idx; in.ceil = 28; in.locked = false; in.peakDbfs = held;
                const auto o = c.tick(in);
                if (!o.log.empty()) L.push_back(o.log);
                if (o.idx >= 0 && o.idx != idx) idx = o.idx;
            }
            idxOut = idx;
        };
        int a = -1, n = -1; std::vector<std::string> La, Ln;
        run(true, a, La);
        if (std::getenv("V")) { for (auto& l : La) std::printf("      A %s\n", l.c_str()); std::printf("      A idx %d\n", a); }
        ok(a == 7, "pre-lock, a peak that follows (1 dB a rung, -3.6 at rung 10): down to rung 7 (-6.6 dBFS) — no overshoot");
        run(false, n, Ln);
        if (std::getenv("V")) { for (auto& l : Ln) std::printf("      N %s\n", l.c_str()); std::printf("      N idx %d\n", n); }
        bool said = false; for (auto& l : Ln) said = said || l.find("did not come down") != std::string::npos;
        ok(n == 9 && said, "pre-lock, a peak that does not follow: ONE rung down, then held and said");
    }

    std::printf("\n1c4. 12-12 the hot line is -4 dBFS: tonight's 10D (16.6 dB, MER 13.6, peaks -6.9 .. -5.8, nothing on the rail) stays put\n");
    {
        DabClimb c; c.reset(); int idx = 10; int downs = 0;
        for (double t = 0; t < 60; t += 0.5) {
            const double pk = -6.4 + 0.6 * std::sin(t * 0.7);   // a fading multiplex's one-second peak: -7.0 .. -5.8
            DabClimb::In in; in.t = t; in.idx = idx; in.ceil = 28; in.locked = true; in.fib = 1; in.mer = 13.6; in.ber = 0.013; in.peakDbfs = pk;
            const auto o = c.tick(in); if (o.idx >= 0 && o.idx < 10 && o.idx < idx) ++downs; if (o.idx >= 0) idx = o.idx;   // ★ below the start only (the up trial's undo is not a step down)
        }
        ok(downs <= 1 && idx == 10, "peaks wandering -7.0 .. -5.8 dBFS with nothing on the rail: held at rung 10 (was 16.6 -> 14.4) — at most one MER trial down, undone");
        DabClimb h; h.reset(); h.hold(0); int hi = 10, hd = 0;
        for (double t = 0; t < 10; t += 0.5) { DabClimb::In in; in.t = t; in.idx = hi; in.ceil = 28; in.locked = false; in.peakDbfs = -6.9; auto o = h.tick(in); if (o.idx >= 0 && o.idx < hi) ++hd; if (o.idx >= 0) hi = o.idx; }
        ok(hd == 0, "a held block before the lock at -6.9 dBFS: not trimmed (was 16.6 -> 12.5 pre-lock)");
    }

    std::printf("\n1c5. 12-12 a quiet converter before the lock climbs (9B: 16.6 dB, peak -22 dBFS, held 15 s then a slow climb)\n");
    {
        DabClimb c; c.reset(); c.hold(0); int idx = 10; double firstUp = -1;
        for (double t = 0; t < 20; t += 0.5) {
            DabClimb::In in; in.t = t; in.idx = idx; in.ceil = 28; in.locked = false; in.peakDbfs = -22.0 + 1.0 * (idx - 10);
            const auto o = c.tick(in); if (o.idx > idx && firstUp < 0) firstUp = t; if (o.idx >= 0) idx = o.idx;
        }
        ok(firstUp >= 3.0 && firstUp <= 3.5, "no lock: the first rung up after 3 s, not 15");
        ok(idx == 16, "…a rung a second until the peak reaches -16 dBFS (rung 16), then held");
        DabClimb h; h.reset(); h.hold(0); int hi = 10, ups = 0;
        for (double t = 0; t < 10; t += 0.5) { DabClimb::In in; in.t = t; in.idx = hi; in.ceil = 28; in.locked = false; in.peakDbfs = t < 3.5 ? -3.0 : -22.0; auto o = h.tick(in); if (o.idx > hi) ++ups; if (o.idx >= 0) hi = o.idx; }
        ok(ups == 0, "a block the trim cooled (hot at first) does not climb back before the lock");
        DabClimb s; s.reset(); s.hold(0); int si = 10, sups = 0;
        for (double t = 0; t < 10; t += 0.5) { DabClimb::In in; in.t = t; in.idx = si; in.ceil = 28; in.locked = false; in.peakDbfs = -22; in.climbOk = false; auto o = s.tick(in); if (o.idx > si) ++sups; if (o.idx >= 0) si = o.idx; }
        ok(sups == 0, "not in the band scan's dwell");
    }

    std::printf("\n1c7. 12-12 pre-lock QUIET JUMP (the V4 on 9A: −28 dBFS, 16.6 → 28.0 dB a rung at a time, FIC lock at 42 s)\n");
    {
        DabClimb c; c.hold(0); int idx = 10, firstJump = 0; double reachAt = -1; std::vector<std::string> L;
        for (double t = 0; t < 30; t += 0.4) {
            DabClimb::In in; in.t = t; in.idx = idx; in.ceil = 28; in.locked = false; in.fib = 0; in.peakDbfs = -28.2 + 2.0 * (idx - 10);
            const auto o = c.tick(in); if (!o.log.empty()) L.push_back(o.log);
            if (o.idx >= 0) { if (!firstJump) firstJump = o.idx - idx; idx = o.idx; }
            if (reachAt < 0 && -28.2 + 2.0 * (idx - 10) >= -16.5) reachAt = t;
        }
        if (std::getenv("V")) for (auto& l : L) std::printf("      %s\n", l.c_str());
        ok(firstJump >= 3, "−28 dBFS before the lock: the first step is several rungs (room for 12 dB at ≤3.3 dB a rung)");
        ok(reachAt >= 0 && reachAt < 8, "…the peak reaches the −16 room line within 8 s of the tune (was ~45 s)");
        ok(-28.2 + 2.0 * (idx - 10) < -12.0, "…and never overshoots past −12 dBFS");
    }

    std::printf("\n1c9. 12-12 night: PAST −8 WHILE MER IMPROVES, heavy clipping only (Stuart: \"yes that sounds good\")\n");
    {
        // the V4 on 10C, fixed-gain 12-12: MER by rung — rises to a knee at rung 12, then falls; peak 1.5 dB a rung, −8 at rung 10
        auto merAt = [](int i) { const double m[] = {12,13,14,15,15.5,16,16.4,16.8,17.1,17.4,17.6,17.9,18.3,16.0,13.0,11.0}; return m[std::clamp(i, 0, 15)]; };
        DabClimb c; c.reset(); int idx = 10; std::vector<std::string> L;
        for (double t = 0; t < 120; t += 0.25) {
            DabClimb::In in; in.t = t; in.idx = idx; in.ceil = 15; in.locked = true; in.fib = 1; in.mer = merAt(idx); in.ber = 0.004; in.berValid = true;
            in.peakDbfs = -8.0 + 1.5 * (idx - 10);
            const auto o = c.tick(in); if (!o.log.empty()) L.push_back(o.log); if (o.idx >= 0) idx = o.idx;
        }
        if (std::getenv("V")) for (auto& l : L) std::printf("      %s\n", l.c_str());
        ok(idx == 12, "at −8 dBFS with MER climbing 17.6 → 17.9 → 18.3: on up past the line to the knee (rung 12), not past it");
        // a flat MER past −8: no climb (\"no worse\" is not enough up there)
        DabClimb f; f.reset(); int fi = 10;
        for (double t = 0; t < 90; t += 0.25) {
            DabClimb::In in; in.t = t; in.idx = fi; in.ceil = 15; in.locked = true; in.fib = 1; in.mer = 22.0; in.ber = 0.001; in.berValid = true; in.peakDbfs = -8.0 + 1.5 * (fi - 10);
            const auto o = f.tick(in); if (o.idx >= 0) fi = o.idx;
        }
        ok(fi == 10, "MER flat at 22 past −8: one trial, no better, back — held at rung 10");
        // light clipping does not step down after the lock; heavy does
        DabClimb l; l.reset(); int li = 10;
        for (double t = 0; t < 30; t += 0.25) {
            DabClimb::In in; in.t = t; in.idx = li; in.ceil = 10; in.locked = true; in.fib = 1; in.mer = 21; in.ber = 0.001; in.berValid = true; in.peakDbfs = -5.0; in.clipPct = t > 12 ? 0.05 : 0;
            const auto o = l.tick(in); if (o.idx >= 0) li = o.idx;
        }
        ok(li == 10, "0.05 % on the rail at −5 dBFS after the lock: held (light clipping is not hot)");
        DabClimb h; h.reset(); int hi = 10;
        for (double t = 0; t < 30; t += 0.25) {
            DabClimb::In in; in.t = t; in.idx = hi; in.ceil = 10; in.locked = true; in.fib = 1; in.mer = 21; in.ber = 0.001; in.berValid = true; in.peakDbfs = -5.0; in.clipPct = t > 12 ? 0.3 : 0;
            const auto o = h.tick(in); if (o.idx >= 0) hi = o.idx;
        }
        ok(hi < 10, "0.3 % on the rail: steps down");
    }

    std::printf("\n1c10. 12-13 COOLING STOPS ON THE RUNG IT KEPT (Pi 500 V4L on 7D: 14.4 kept at -4.6, 15.7 hot at -2.3, then 14.4 -> 12.5)\n");
    {
        // 7D's readings: 12.5 dB (rung 10) -6.6 dBFS, 14.4 dB (rung 11) -4.45, 15.7 dB (rung 12) -2.3; MER better each rung up
        auto peakAt = [](int i) { return -6.6 + 2.15 * (i - 10); };
        auto merAt  = [](int i) { return i <= 10 ? 22.9 : i == 11 ? 23.8 : 24.4; };
        DabClimb c; c.reset(); int idx = 10, minAfter = 99; bool reached12 = false; std::vector<std::string> L;
        for (double t = 0; t < 120; t += 0.25) {
            DabClimb::In in; in.t = t; in.idx = idx; in.ceil = 15; in.locked = true; in.fib = 1; in.mer = merAt(idx); in.ber = 0.0006; in.berValid = true;
            in.peakDbfs = peakAt(idx);
            const auto o = c.tick(in); if (!o.log.empty()) L.push_back(o.log);
            if (o.idx >= 0) idx = o.idx;
            if (idx == 12) reached12 = true; else if (reached12) minAfter = std::min(minAfter, idx);
        }
        if (std::getenv("V")) for (auto& l : L) std::printf("      %s\n", l.c_str());
        ok(reached12, "the trial to rung 12 (15.7 dB) is made — MER says better");
        ok(idx == 11 && minAfter == 11, "…it runs hot (-2.3): back to rung 11, which it had kept at -4.45 — and held there (was a second rung, to 12.5 dB)");
        // ★ a block that SWELLS hot under its settled gain is the "engaged, then 10 dB stronger" case above: still cooled under -6
    }

    std::printf("\n1c8. 12-12 SYNCED BUT UNUSABLE (the V4L on 9A: locked, FIB 9–11 %%, −17.5 dBFS — stuck at 22.9 dB)\n");
    {
        DabClimb c; c.hold(0); int idx = 10; int ups = 0;
        for (double t = 0; t < 20; t += 0.4) {
            DabClimb::In in; in.t = t; in.idx = idx; in.ceil = 28; in.locked = t > 1.0; in.fib = 0.1; in.peakDbfs = -24.0 + 1.5 * (idx - 10);
            const auto o = c.tick(in); if (o.idx > idx) ++ups; if (o.idx >= 0) idx = o.idx;
        }
        ok(ups >= 1 && -24.0 + 1.5 * (idx - 10) >= -17.0, "a sync with 10 % FIBs is not a lock: the quiet climb carries on to the room line");
        DabClimb g; g.hold(0); int gi = 10; int gup = 0;
        for (double t = 0; t < 6; t += 0.4) {
            DabClimb::In in; in.t = t; in.idx = gi; in.ceil = 28; in.locked = true; in.fib = 1.0; in.peakDbfs = -24.0;
            const auto o = g.tick(in); if (o.idx > gi) ++gup; if (o.idx >= 0) gi = o.idx;
        }
        ok(gup == 0, "…a GOOD lock (FIB 100 %) still holds for the MER-judged climb, no pre-lock jump");
    }

    std::printf("\n1c6. 12-12 MER-judged steps DOWN (12B: 16.6 dB, converter -4.5 dBFS, MER 9.4; 0.0 dB gave 24.5)\n");
    {
        // the tuner compresses before the converter: the peak barely moves, MER is best low (1 dB of MER a rung down, best at rung 2)
        auto run = [](double (*merAt)(int), double peakAt10, int startIdx, std::vector<std::string>& L) {
            DabClimb c; c.reset(); int idx = startIdx;
            for (double t = 0; t < 200; t += 0.5) {
                DabClimb::In in; in.t = t; in.idx = idx; in.ceil = 28; in.locked = true; in.fib = 1; in.mer = merAt(idx); in.ber = 0.001;
                in.peakDbfs = peakAt10 + 0.2 * (idx - 10);
                const auto o = c.tick(in); if (!o.log.empty()) L.push_back(o.log); if (o.idx >= 0) idx = o.idx;
            }
            return idx;
        };
        std::vector<std::string> L;
        const int a = run([](int i) { return 24.5 - 1.0 * std::abs(i - 2) * 1.0; }, -4.5, 10, L);
        if (std::getenv("V")) for (auto& l : L) std::printf("      %s\n", l.c_str());
        ok(a == 2, "MER best at rung 2, the converter saying nothing: stepped DOWN on trial to rung 2 and held");
        std::vector<std::string> M;
        const int g = run([](int i) { return 26.0 + 0.0 * i; }, -7.0, 10, M);
        ok(g >= 10, "MER 26 at the headroom limit: no step down (only under 20 dB MER)");
        std::vector<std::string> N;
        const int f = run([](int i) { return 12.0 + 0.0 * i; }, -7.5, 10, N);
        ok(f == 10, "MER 12 that a step down does not improve: one trial, back, held");
    }

    std::printf("\n1d. A block is entered at its own gain, held until the lock; only a settled gain is remembered\n");
    {
        // ★ safe low-middle start for a block with no memory (never the last block's)
        ok(dabSafeStartIdx(29) == 10, "no memory: 35 % up an R820T's 29 rungs = rung 10 (16.6 dB), not the 32.8 dB 9A left behind");
        ok(dabSafeStartIdx(1) == 0 && dabSafeStartIdx(0) == -1, "…bounded on a short list");
        // ★ hold(): held from the tune, not judged on the last block's peak for 1.2 s, then the trim guards it
        DabClimb c; c.reset(); c.hold(100.0);
        DabClimb::In in; in.t = 100.4; in.idx = 10; in.ceil = 28; in.peakDbfs = -2.0;   // the 1 s peak still reads 9A
        ok(c.preHeld() && c.tick(in).idx < 0, "tuned: held at once; the stale peak of the last block (−2 dBFS at 0.4 s) is not acted on");
        in.t = 101.3; in.peakDbfs = 0.0; in.clipPct = 0.5;   // ★ 12-12 the retune second, at the last block's gain: on the rail
        ok(c.tick(in).idx < 0, "…nor the retune's second (1.3 s: on the rail at the LAST block's gain — 10C/7D stepped down on it)");
        in.t = 102.3; in.peakDbfs = -2.0; in.clipPct = 0;
        ok(c.tick(in).idx == 9, "…from 2.2 s (a whole second at its own gain) the pre-lock trim guards it: really hot → one rung down");
        DabClimb h; h.reset(); h.hold(0); int moved = 0;
        for (double t = 0; t < 3; t += 0.4) { DabClimb::In x; x.t = t; x.idx = 10; x.ceil = 28; x.peakDbfs = -14; if (h.tick(x).idx >= 0) ++moved; }
        ok(moved == 0 && h.preHeld(), "a cool block: held exactly where it was tuned — no climb-and-drop before the lock");
        for (double t = 3; t < 8; t += 0.4) { DabClimb::In x; x.t = t; x.idx = 10; x.ceil = 28; x.peakDbfs = -14; x.locked = true; x.fib = 1; x.mer = 12; x.ber = 0.03; h.tick(x); }
        ok(h.engaged() && !h.preHeld(), "…and the lock (3 s) hands it to the climb as before");
        // ★ SettledGain: only a settled gain is stored
        SettledGain g; g.reset();
        int stored = -1;
        for (double t = 0; t < 30; t += 0.5) { const int r = g.feed(t, 14, -3.5, 0, true); if (r >= 0) stored = r; }
        ok(stored < 0, "11D at 1.4 dB, peak −3.5 dBFS (over the −4 hot line) for 30 s: never stored (hot)");
        // ★ 12-12 evening: a strong block HOLDS between −8 and −4 now — that is settled, and remembered
        { SettledGain s; s.reset(); int st = -1;
          for (double t = 0; t < 30; t += 0.5) { const int r = s.feed(t, 14, -6.7, 0, true); if (r >= 0) st = r; }
          ok(st == 14, "7D at 1.4 dB, peak −6.7 dBFS (held, under the hot line) for 30 s: remembered (was never — every visit stepped down again)"); }
        // ★ …and the lowest rung is remembered even over the line: nothing lower to go to (12B −1.9 dBFS at 0.0 dB)
        { SettledGain s; s.reset(); int st = -1;
          for (double t = 0; t < 30; t += 0.5) { const int r = s.feed(t, 0, -1.9, 0, true, true); if (r >= 0) st = r; }
          ok(st == 0, "12B at the lowest rung (0.0 dB), peak −1.9 dBFS, nothing on the rail: remembered");
          SettledGain c; c.reset(); int sc = -1;
          for (double t = 0; t < 30; t += 0.5) { const int r = c.feed(t, 0, -0.1, 0.5, true, true); if (r >= 0) sc = r; }
          ok(sc < 0, "…but not while samples are on the rail"); }
        g.reset(); stored = -1; double at = -1;
        for (double t = 0; t < 30; t += 0.5) { const int r = g.feed(t, 197, -9.5, 0, true); if (r >= 0 && at < 0) { stored = r; at = t; } }
        ok(stored == 197 && at >= 10.0 && at <= 10.5, "10D at 19.7 dB, peak −9.5 dBFS: stored once it has held 10 s");
        g.reset(); stored = -1;
        for (double t = 0; t < 30; t += 0.5) { const int r = g.feed(t, t < 5 ? 187 : 197, -9.5, 0, t >= 8 && t < 9 ? false : true); if (r >= 0) stored = r; }
        ok(stored == 197, "a step or a trial in between restarts the 10 s — the gain it settled on is the one stored");
        g.reset(); stored = -1;
        for (double t = 0; t < 30; t += 0.5) { const int r = g.feed(t, 197, -9.5, t > 4 && t < 4.6 ? 0.02 : 0, true); if (r >= 0) stored = r; }
        ok(stored == 197, "a moment on the rail restarts it too");
        g.reset(); g.setStored(197); int again = 0;
        for (double t = 0; t < 60; t += 0.5) if (g.feed(t, 197, -9.5, 0, true) >= 0) ++again;
        ok(again == 0, "the same gain as remembered: not written again");
        g.reset(); stored = -1;
        for (double t = 0; t < 30; t += 0.5) { const int r = g.feed(t, 197, -9.5, 0, false); if (r >= 0) stored = r; }
        ok(stored < 0, "cooling or on trial (not steady) for 30 s: never stored");
    }

    std::printf("\n1e. The BER must be real (12D Coventry: \"BER 0.00 -> 8.80 %%\" while the MSC was not decoding yet)\n");
    {
        // ★ 12D: locked at once; the audio (and so a real BER) only from 13.3 s; BER reads 0.0 until then, 8.8 % after at both
        //   gains; MER 8.7 at rung 10, 8.8 at 11, 8.0 at 12 (so 11 is the keeper)
        auto run12d = [](double audioAt, bool everValid, std::vector<std::string>* L) {
            DabClimb c; c.reset(); int idx = 10; double firstStep = -1;
            for (double t = 0; t < 120; t += 0.5) {
                DabClimb::In in; in.t = t; in.idx = idx; in.ceil = 28; in.locked = true; in.fib = 1.0; in.peakDbfs = -20;
                in.berValid = everValid && t >= audioAt;
                in.ber = in.berValid ? 0.088 : 0.0;
                in.mer = idx == 10 ? 8.7 : idx == 11 ? 8.8 : 8.0;   // ★ rung 12 clearly worse (0.8 dB, past the 0.3 dB noise)
                const auto o = c.tick(in);
                if (L && !o.log.empty()) L->push_back(o.log);
                if (o.idx >= 0 && o.idx != idx) { if (firstStep < 0) firstStep = t; idx = o.idx; }
            }
            return std::make_pair(idx, firstStep);
        };
        std::vector<std::string> L;
        auto r = run12d(13.3, true, &L);
        ok(r.second >= 13.3, "no climb before the audio (a valid BER) — the first step comes after 13.3 s");
        ok(r.first == 11, "then judged on real BER both sides: 19.7 kept (MER 8.7 → 8.8, BER 8.8 → 8.8 %), the next rung back");
        bool bogus = false; for (auto& l : L) bogus = bogus || l.find("0.00 -> ") != std::string::npos;
        ok(!bogus, "no verdict ever compares a 0.00 % non-BER with a real one");
        // ★ the BER goes invalid in the middle of a trial window: measured again, not decided
        {
            DabClimb c; c.reset(); int idx = 10, verdicts = 0; bool sawRemeasure = false;
            for (double t = 0; t < 40; t += 0.5) {
                DabClimb::In in; in.t = t; in.idx = idx; in.ceil = 28; in.locked = true; in.fib = 1.0; in.peakDbfs = -20; in.mer = 12; in.ber = 0.02;
                in.berValid = !(t >= 9.5 && t < 11.0);   // a gap inside the first trial window
                const auto o = c.tick(in);
                if (o.log.find("kept") != std::string::npos || o.log.find("worse") != std::string::npos) {
                    ++verdicts; if (verdicts == 1) sawRemeasure = t > 13.0;
                }
                if (o.idx >= 0) idx = o.idx;
            }
            ok(sawRemeasure, "a trial window with a gap in the BER is measured again — its verdict comes later, on a whole window");
        }
        // ★ a data-only service: the BER never becomes valid — after 20 s locked it is judged on MER alone
        std::vector<std::string> D;
        auto d = run12d(1e9, false, &D);
        bool merAlone = false; for (auto& l : D) merAlone = merAlone || l.find("judged on MER alone") != std::string::npos;
        ok(d.second >= 20.0 && merAlone && d.first == 11, "no valid BER ever (data only): from 20 s judged on MER alone — climbs to the MER peak, steps back");
    }

    std::printf("\n1f. The band scan: the block's own gain + the trim, no climb in the dwell; the DX sweep: the whole AGC\n");
    {
        ok(dabClimbAllowed(false, false) && !dabClimbAllowed(true, false) && dabClimbAllowed(true, true),
           "climb: listening yes · owner's band scan no · DX sweep (the DX log) yes");
        // ★ a scan dwell on a block that locks normally: held at its own gain, never engaged, nothing written — so the dwell
        //   (which ends on the FIC's list) is not lengthened by anything of the AGC's
        DabClimb c; c.reset(); c.hold(0); int writes = 0;
        for (double t = 0; t < 16; t += 0.1) {
            DabClimb::In in; in.t = t; in.idx = 10; in.ceil = 28; in.locked = t > 0.6; in.fib = in.locked ? 1.0 : 0; in.mer = 9; in.ber = 0.03;
            in.berValid = t > 2.0; in.peakDbfs = -14; in.climbOk = false;
            if (c.tick(in).idx >= 0) ++writes;
        }
        ok(writes == 0 && !c.engaged() && c.preHeld(), "band scan, a normal block (locks at 0.6 s): held at its own gain, no climb, no write");
        // ★ …but a hot block in the scan is still trimmed at once
        DabClimb h; h.reset(); h.hold(0); int hi = 10;
        for (double t = 0; t < 4; t += 0.1) {
            DabClimb::In in; in.t = t; in.idx = hi; in.ceil = 28; in.locked = t > 0.5; in.fib = in.locked ? 1 : 0; in.peakDbfs = -2.0 + 2.5 * (hi - 10); in.climbOk = false;
            const auto o = h.tick(in); if (o.idx >= 0) hi = o.idx;
        }
        ok(hi == 8 && !h.engaged(), "band scan, a hot block: trimmed a rung per 0.5 s to under −6 dBFS (rung 8), still no climb");
        // ★ DX sweep: waits for a WEAK block's climb, not a strong one's, and never past its limit
        ok(dabDxWaitForClimb(true, true, 9.0, 12.0, 30.0), "DX sweep, 12D-like (MER 9) still climbing at 12 s: the log waits");
        ok(!dabDxWaitForClimb(true, true, 22.0, 12.0, 30.0), "…a strong block (MER 22) climbing: logged as before, no wait");
        ok(!dabDxWaitForClimb(true, false, 9.0, 12.0, 30.0), "…a weak block whose climb is done (or never started): no wait");
        ok(!dabDxWaitForClimb(true, true, 9.0, 30.0, 30.0), "…never past the sweep's own per-block limit (30 s)");
        ok(!dabDxWaitForClimb(false, true, 9.0, 12.0, 30.0), "…and never in the owner's band scan");
    }

    std::printf("\n2. DAB tight IF\n");
    ok(kDabTightIfHz > 1536000 && kDabTightIfHz < 2048000, "1.6 MHz: wider than the 1.536 MHz ensemble, narrower than today's 2.048");

    std::printf("\ntest-dab-agc: %d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
