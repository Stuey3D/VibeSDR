// ★★ b101 THE EXPERIMENTAL BURST AGC (vibe_agc_experimental.h) — Stuart 12-03.
//   1. With ISM's numbers, BurstLoop takes EXACTLY vibeism::GainRule's decisions, driven the way ismTick drives it — so the
//      rule is ISM's generalised, not a fork (and ISM itself never calls it: its code is unchanged).
//   2. Each mode's numbers do what they are there for: a close ship / aircraft does not pull the gain down; a pile-up or a
//      carrier does; a gross overload is shed at once; quiet climbs back, never past the ceiling.
//   3. The guards: with the owner's switches off, nothing here is reached (scripts/test-agc-experimental-guard.mjs holds the
//      shim's diff to the guard lines; vibe_agc_rules.h and DAB's sources are byte-identical to b101-local28).
//   build: c++ -std=c++17 -O2 -I ../android/app/src/main/cpp -o /tmp/tae test-agc-experimental.cpp -lpthread
#include "vibe_agc_experimental.h"
#include "vibe_ism_service.h"
#include <cstdio>
#include <random>
#include <string>
#include <utility>
#include <vector>

static int fails = 0, passes = 0;
static void ok(bool c, const char* what) { if (c) { ++passes; std::printf("   ok   %s\n", what); } else { ++fails; std::printf("   FAIL %s\n", what); } }

/** ismTick's gain half, verbatim in shape (local_sdr_shim.cpp ismTick): the reference. */
struct IsmRef {
    int idx, start; double quietSince;
    IsmRef(int n, double t) : idx(n * 6 / 10), start(n * 6 / 10), quietSince(t) {}
    int tick(double t, const vibeism::Health& h, int n) {
        if (h.clipFrac > 0) quietSince = t;
        const int d = vibeism::GainRule().decide(h, idx, start, t - quietSince);
        if (d != 0) { idx = std::max(0, std::min(n - 1, idx + d)); quietSince = t; }
        return idx;
    }
};
/** The shim's use of BurstLoop (expModeGain), on the same inputs. */
struct Exp {
    vibeexpagc::BurstLoop L; int idx;
    Exp(const vibeexpagc::Params& p, int n, double t) { idx = L.begin(p, n, t); }
    int tick(double t, bool valid, double clip, int n) {
        const auto s = L.tick(t, valid, clip, idx);
        if (s.d != 0) { idx = std::max(0, std::min(n - 1, idx + s.d)); L.stepped(t); }
        return idx;
    }
};

int main() {
    using namespace vibeexpagc;
    std::printf("\n1. ISM's numbers = ISM's decisions (vibeism::GainRule via ismTick), step for step\n");
    {
        std::mt19937 rng(20261203);
        long steps = 0, moves = 0; bool same = true;
        for (int trial = 0; trial < 4000 && same; ++trial) {
            const int n = 2 + int(rng() % 40);
            double t = 1000.0 + trial;
            IsmRef ref(n, t); Exp ex(ismEquivalentParams(), n, t);
            if (ex.idx != ref.idx) { same = false; break; }
            // ★ clip shares: mostly 0 (quiet), sometimes small, sometimes over 2 %, sometimes huge; sometimes invalid
            const int len = 50 + int(rng() % 400);
            for (int k = 0; k < len; ++k) {
                t += 2.0;
                vibeism::Health h;
                const unsigned r = rng() % 100;
                h.clipFrac = r < 60 ? 0.0 : r < 80 ? 0.001 * (rng() % 20) : r < 95 ? 0.02 : 0.02 + 0.001 * (rng() % 500);
                h.valid = (rng() % 50) != 0;
                if (!h.valid && (rng() % 2)) h.clipFrac = 0;
                const int a = ref.tick(t, h, n), b = ex.tick(t, h.valid, h.clipFrac, n);
                ++steps;
                if (a != b) { same = false; std::printf("      diverged: n=%d k=%d ref=%d exp=%d clip=%.4f valid=%d\n", n, k, a, b, h.clipFrac, h.valid); break; }
                if (k && a != ref.idx) ++moves;
            }
        }
        char b[160]; std::snprintf(b, sizeof b, "4000 random runs, %ld ticks: identical rung every tick", steps);
        ok(same, b);
        // ★ and the pinned cases
        Exp e(ismEquivalentParams(), 29, 0); IsmRef r(29, 0);
        ok(e.idx == 17 && r.idx == 17, "R820T list (29 rungs): both start at rung 17 (60 %)");
        vibeism::Health exactly; exactly.valid = true; exactly.clipFrac = 0.02;
        ok(r.tick(2, exactly, 29) == 17 && e.tick(2, true, 0.02, 29) == 17, "exactly 2 %: neither steps (over, not at)");
        vibeism::Health over; over.valid = true; over.clipFrac = 0.0201;
        ok(r.tick(4, over, 29) == 16 && e.tick(4, true, 0.0201, 29) == 16, "2.01 %: both one rung down at once");
        vibeism::Health quiet; quiet.valid = true;
        int ri = 16, ei = 16;
        for (double t = 6; t <= 124; t += 2) { ri = r.tick(t, quiet, 29); ei = e.tick(t, true, 0, 29); }
        ok(ri == 16 && ei == 16, "quiet 120 s: not yet (more than 120)");
        ri = r.tick(126, quiet, 29); ei = e.tick(126, true, 0, 29);
        ok(ri == 17 && ei == 17, "quiet 122 s: both back to the start");
        for (double t = 128; t <= 1000; t += 2) { ri = r.tick(t, quiet, 29); ei = e.tick(t, true, 0, 29); }
        ok(ri == 17 && ei == 17, "…and never past it");
    }

    std::printf("\n2a. AIS: one close ship does not pull the gain down; a crowd or a carrier does\n");
    {
        const int n = 29;
        // one close ship, every 4 s, its 26.7 ms burst clipped: 2.7 % of THAT second's samples, 0 otherwise
        Exp ais(aisParams(), n, 0);
        IsmRef today(n, 0); today.idx = today.start = std::min(n - 1, n * 85 / 100);   // ★ AIS today: ISM's rule from 85 %
        int todayMin = today.idx;
        for (int k = 1; k <= 300; ++k) {
            const double t = 2.0 * k, clip = (k % 2 == 0) ? 0.027 : 0.0;
            vibeism::Health h; h.valid = true; h.clipFrac = clip;
            ais.tick(t, true, clip, n);
            todayMin = std::min(todayMin, today.tick(t, h, n));
        }
        ok(ais.idx == n - 1, "burst: 10 minutes of one close ship (2.7 % in alternate seconds) — still at the top");
        char b[120]; std::snprintf(b, sizeof b, "(today's 2 %%-in-one-second rule walked it down to rung %d of %d for the same ship)", todayMin, n - 1);
        ok(todayMin < n - 1, b);
        Exp crowd(aisParams(), n, 0);
        int k = 1; for (; k <= 60 && crowd.idx == n - 1; ++k) crowd.tick(2.0 * k, true, 0.05, n);
        ok(crowd.idx == n - 2 && 2.0 * (k - 1) >= 30.0, "5 % sustained: one rung down once the 30 s window has filled");
        Exp carrier(aisParams(), n, 0);
        carrier.tick(2, true, 0.40, n);
        ok(carrier.idx == n - 2, "a carrier (40 % in one second): down at once");
    }

    // ★ 2b (ADS-B) removed 12-03: ADS-B is not in the burst rule (vibe_agc_experimental.h — the Pi 500 V4L result)
    std::printf("\n2c. VDL2: less tolerant than AIS (D8PSK has an envelope)\n");
    {
        const int n = 29;
        Exp v(vdl2Params(), n, 0);
        for (int k = 1; k <= 300; ++k) v.tick(2.0 * k, true, (k % 3 == 0) ? 0.03 : 0.0, n);
        ok(v.idx == n - 1, "a ground station clipping 3 % one second in three (1 % average): stays");
        Exp w(vdl2Params(), n, 0);
        int k = 1; for (; k <= 40 && w.idx == n - 1; ++k) w.tick(2.0 * k, true, 0.03, n);
        ok(w.idx == n - 2 && 2.0 * (k - 1) >= 20.0, "3 % sustained: one rung down once its 20 s window has filled");
        ok(vdl2Params().clipMax < aisParams().clipMax && vdl2Params().grossMax < aisParams().grossMax, "its limits are tighter than AIS's");
    }

    std::printf("\n2d. Listening (airband / FM): starts where the gain is, under the owner's ceiling\n");
    {
        ok(listenParamsFor(125.0e6) && std::string(listenParamsFor(125.0e6)->mode) == "airband", "125 MHz = airband");
        ok(listenParamsFor(96.6e6) && std::string(listenParamsFor(96.6e6)->mode) == "fm", "96.6 MHz = FM");
        ok(!listenParamsFor(225.648e6) && !listenParamsFor(7.074e6) && !listenParamsFor(145.5e6), "DAB 12B, 40 m, 2 m: not covered");
        vibeexpagc::BurstLoop L;
        const int start = L.begin(airbandParams(), 29, 0, 20, 25);
        ok(start == 20 && L.ceil() == 25, "begins at the rung it is given (where VibeAGC left it), ceiling the owner's");
        auto s = L.tick(2, true, 0.02, 20);
        ok(s.d == -3, "2 % of samples on the rail in one second: three rungs down at once");
        L.stepped(2);
        int idx = 17;
        double reached = -1;
        for (int k = 2; k <= 600; ++k) { auto st = L.tick(2.0 * k, true, 0.0, idx); if (st.d) { idx += st.d; L.stepped(2.0 * k); if (idx == 25 && reached < 0) reached = 2.0 * k; } }
        char b[120]; std::snprintf(b, sizeof b, "quiet: back up a rung a minute to the owner's ceiling (%.0f s for 8 rungs), and no further", reached);
        ok(idx == 25 && reached > 0, b);
    }

    std::printf("\n2e. DAB climb (tight IF only): one rung at a time on headroom, judged on MER / BER, back and stop when worse\n");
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

    std::printf("\n3. DAB tight IF\n");
    ok(kDabTightIfHz > 1536000 && kDabTightIfHz < 2048000, "1.6 MHz: wider than the 1.536 MHz ensemble, narrower than today's 2.048");
    ok(parseStyle("burst") == Style::Burst && parseStyle("peak") == Style::Peak && parseStyle("") == Style::Peak && parseStyle("BURST") == Style::Peak,
       "agcStyle: only \"burst\" turns it on; anything else is today's");

    std::printf("\ntest-agc-experimental: %d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
