// SPDX-License-Identifier: GPL-3.0-or-later
// ★★ 12-10 a TEF's line-in level (tef_level.h): the AUTO SETUP's sum — the average station at the −6 dBFS target, the
//    loudest under the ceiling, the ceiling winning a conflict, the card's steps and limits, Stuart's FLEX FM band (one very
//    loud flat station + quieter dynamic ones: the level must RISE from where the loudest put it), the words of the result —
//    and the AUDIO CLIPPING PROTECTION's state machine on simulated peak sequences: down one step at once, hold while loud
//    (no creeping back mid-song), back up in small steps after a quiet minute, a retune resets it, the repeat-offender note.
#include "tef_level.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
using namespace teflevel;
static int fails = 0;
#define CHECK(c, m) do { if (!(c)) { std::printf("FAIL %s\n", m); ++fails; } else std::printf("ok   %s\n", m); } while (0)
static bool near(double a, double b, double tol = 1e-6) { return std::fabs(a - b) <= tol; }
static StationPeak S(int khz, const char* ps, double pk, double g = 0) { StationPeak s; s.khz = khz; s.ps = ps; s.peakDbfs = pk; s.gainDb = g; return s; }

/** A song's block peaks (20 ms blocks): a dynamic one wanders `range` dB under its top; a flat (compressed) one sits within 1 dB. */
static std::vector<double> song(double top, double range, int blocks, unsigned seed) {
    std::mt19937 r(seed); std::uniform_real_distribution<double> u(0, 1);
    std::vector<double> v;
    for (int i = 0; i < blocks; ++i) v.push_back(top - range * u(r));
    return v;
}

int main() {
    // ══ THE SUM ══
    std::printf("\nthe auto setup's sum\n");
    {   // ★ the average at the target when the loudest has room: −12, −10, −8 at 0 dB → avg −10 → +4 dB; loudest −4 (= ceiling)
        std::vector<StationPeak> st{S(88100, "A", -12), S(90200, "B", -10), S(97000, "C", -8)};
        Plan p = solve(st, 0, -20, 20, 0.5);
        CHECK(p.ok && p.used == 3, "three stations used");
        CHECK(near(p.avgSrc, -10), "average of the station peaks (dB)");
        CHECK(near(p.gainDb, 4.0) && near(p.avgAfter, -6.0), "the AVERAGE station lands on the -6 dBFS target");
        CHECK(!p.ceilingWon && p.loudestAfter <= kCeilingDbfs + 1e-9, "loudest above the target, at or under the ceiling");
    }
    {   // ★ CEILING WINS: one station far louder — the average would put it over the ceiling
        std::vector<StationPeak> st{S(88100, "A", -20), S(90200, "B", -20), S(96100, "LOUD", -3)};
        Plan p = solve(st, 0, -20, 20, 0.5);
        const double avgWant = kTargetDbfs - p.avgSrc;   // +8.3
        CHECK(p.ok && p.ceilingWon, "the ceiling wins the conflict");
        CHECK(p.gainDb < avgWant && p.loudestAfter <= kCeilingDbfs + 1e-9, "the loudest station is held at/under the ceiling, the average below target");
        CHECK(near(p.gainDb, -1.0), "-3 dBFS loudest, ceiling -4 → -1 dB");
    }
    {   // ★ the measurement level does not matter: the same band heard at +6 dB (some stations after a clip drop at 0 dB)
        std::vector<StationPeak> a{S(1, "", -12, 0), S(2, "", -10, 0), S(3, "", -8, 0)};
        std::vector<StationPeak> b{S(1, "", -6, 6), S(2, "", -4, 6), S(3, "", -8, 0)};
        Plan pa = solve(a, 0, -20, 20, 0.5), pb = solve(b, 6, -20, 20, 0.5);
        CHECK(near(pa.gainDb, pb.gainDb), "stations measured at different levels count on one scale (peak - gain)");
        CHECK(near(pb.deltaDb(), pa.gainDb - 6), "the change is measured from the level before");
    }
    {   // ★ the card's steps: 1.5 dB per step, and never over the ceiling by rounding up
        std::vector<StationPeak> st{S(1, "", -10.2), S(2, "", -9.0), S(3, "", -4.7)};   // ceiling → +0.7; nearest step 0 or 1.5
        Plan p = solve(st, 0, -12, 22.5, 1.5);
        CHECK(std::fabs(std::fmod(p.gainDb + 12, 1.5)) < 1e-9, "on the card's own step");
        CHECK(p.loudestAfter <= kCeilingDbfs + 1e-9, "rounding never lifts the loudest over the ceiling");
    }
    {   // ★ range limits, silent stations, nothing heard, no dB scale
        Plan top = solve({S(1, "", -40), S(2, "", -38)}, 0, -10, 10, 1);
        CHECK(top.ok && top.atTop && near(top.gainDb, 10), "a quiet input stops at the card's top (and says so)");
        CHECK(summary(top, {S(1, "", -40), S(2, "", -38)}).find("volume up") != std::string::npos, "…and tells the owner to turn the receiver up");
        Plan bot = solve({S(1, "", -1), S(2, "", -2)}, 0, -3, 10, 1);
        CHECK(bot.ok && bot.atBottom && near(bot.gainDb, -3), "a hot input stops at the card's bottom");
        Plan sil = solve({S(1, "", -70), S(2, "", -12), S(3, "", -10)}, 0, -20, 20, 0.5);
        CHECK(sil.used == 2 && near(sil.avgSrc, -11), "a silent carrier is left out of the average");
        Plan none = solve({S(1, "", -80)}, 0, -20, 20, 0.5);
        CHECK(!none.ok && !none.why.empty(), "nothing heard: not ok, in words");
        Plan nodb = solve({S(1, "", -10)}, 0, 0, 0, 0);
        CHECK(!nodb.ok, "no dB scale: not ok");
        Plan clip = solve({S(1, "", -0.1), S(2, "", -10)}, 0, -20, 20, 0.5);
        CHECK(clip.clipped == 1 && summary(clip, {S(1, "", -0.1), S(2, "", -10)}).find("still clipping") != std::string::npos, "a station still clipped is flagged");
    }
    // ══ ★★★ STUART'S BAND (12-10): the level set by hand from FLEX FM — the loudest, flattest audio on the band — so every
    //    other station sat too quiet. Block peaks from simulated songs: Flex compressed (within 1 dB of its top), the others
    //    dynamic. Each station's measured peak = its loudest block in the dwell, as the scan takes it.
    std::printf("\nStuart's band: the level was set from FLEX FM\n");
    {
        struct Stn { int khz; const char* ps; double top, range; };
        // the hand-set level put Flex's peaks at −6 dBFS (in his green zone); the rest 4–9 dB under it
        const Stn band[] = {{96100, "FLEX FM", -6.0, 1.0}, {96600, "HEART", -10.5, 8}, {97700, "BBC R2", -13.0, 12}, {99700, "BBC R1", -11.0, 10},
                            {100400, "CLASSIC", -15.0, 14}, {102300, "HFM", -11.5, 9}, {103300, "HEART", -10.0, 8}};
        std::vector<StationPeak> st;
        unsigned seed = 7;
        for (const Stn& s : band) {
            const auto blocks = song(s.top, s.range, 150, seed++);   // a 3 s window
            double pk = -140; for (double b : blocks) pk = std::max(pk, b);
            st.push_back(S(s.khz, s.ps, pk, 0));
        }
        Plan p = solve(st, 0, -17.25, 30, 0.75);   // an HDA codec's Capture: −17.25…+30 dB in 0.75 dB steps
        CHECK(p.ok && p.used == 7, "seven stations measured");
        CHECK(p.loudest == 0, "FLEX FM is the loudest AUDIO");
        CHECK(p.deltaDb() > 1.0, "the level RISES from where the loudest put it");
        CHECK(p.loudestAfter <= kCeilingDbfs + 1e-9 && p.loudestAfter > kTargetDbfs, "Flex sits ABOVE the target and under the ceiling");
        CHECK(p.avgAfter > p.avgSrc && p.avgAfter <= kTargetDbfs + 1e-9, "the rest come up toward the target");
        const std::string s = summary(p, st);
        std::printf("     summary: %s\n", s.c_str());
        CHECK(s.find("was set from the loudest station, FLEX FM") != std::string::npos, "the summary says why it moved (set from FLEX FM)");
        CHECK(s.rfind("Level +", 0) == 0, "the summary leads with the change");
    }
    {   // ★ AUDIO ≠ SIGNAL: the sum never reads dBf — HEART (strongest signal) at −8, FLEX (2 dB hotter audio) at −6
        std::vector<StationPeak> st{S(96600, "HEART", -8), S(96100, "FLEX", -6)};
        Plan p = solve(st, 0, -20, 20, 0.5);
        CHECK(p.loudest == 1, "the loudest is the hotter AUDIO (Flex), not the stronger signal");
    }
    CHECK(stationName(96100, "") == "96.1 MHz" && stationName(909, "") == "909 kHz" && stationName(96100, " FLEX FM ") == "FLEX FM", "station names");

    // ══ THE PROTECTION ══
    std::printf("\nthe audio clipping protection\n");
    {
        ClipGuard g; g.configure(true, 0.75);
        g.retune(96100, "FLEX FM");
        double t = 0; int64_t utc = 1000;
        // quiet programme: nothing
        bool any = false;
        for (int i = 0; i < 500; ++i) { any |= g.feed(t, -8.0, utc); t += 0.02; }
        CHECK(!any && g.cutDb() == 0, "programme under the trigger: nothing moves");
        // ★ a near-clip: down ONE step at once
        CHECK(g.feed(t, -2.0, utc) && near(g.cutDb(), 3.0), "near-clip (> -3 dBFS): down one 3 dB step at once");
        CHECK(g.events().size() == 1 && g.events().back().khz == 96100 && g.events().back().ps == "FLEX FM", "the event is logged with the station");
        // ★ HOLD while still loud: the song carries on at the lower level (peaks −4.5 = −1.5 at the set level) for 3 minutes
        double maxCut = 3.0, minCut = 3.0; bool rose = false;
        double loudAt = t;
        for (int i = 0; i < 9000; ++i) {   // 180 s
            t += 0.02;
            const double atSet = (i % 50 == 0) ? -1.8 : -7.0;   // a loud peak each second, at the set level
            if (atSet > kGuardTriggerDbfs) loudAt = t;
            if (g.feed(t, atSet - g.cutDb(), utc)) { if (g.cutDb() < maxCut) rose = true; }
            maxCut = std::max(maxCut, g.cutDb()); minCut = std::min(minCut, g.cutDb());
        }
        CHECK(!rose && near(g.cutDb(), 3.0) && near(minCut, 3.0), "HOLDS while still loud — no creeping back mid-song (no pumping)");
        CHECK(near(maxCut, 3.0), "the lower level is not cut again while it stays under the trigger");
        // ★ quiet: nothing for ~60 s, then small steps a few seconds apart
        const double quietFrom = loudAt;   // the last loud peak
        std::vector<std::pair<double, double>> steps;
        for (int i = 0; i < 6000; ++i) {   // 120 s of quiet programme
            t += 0.02;
            if (g.feed(t, -12.0 - g.cutDb(), utc)) steps.push_back({t - quietFrom, g.cutDb()});
        }
        CHECK(!steps.empty() && steps.front().first >= kGuardQuietSecs - 0.1 && steps.front().first <= kGuardQuietSecs + 1.1, "climbs back only after ~1 min with no near-clip");
        bool small = true, spaced = true;
        for (size_t i = 0; i < steps.size(); ++i) {
            const double prev = i ? steps[i - 1].second : 3.0;
            if (prev - steps[i].second > 1.0 + 1e-9) small = false;
            if (i && steps[i].first - steps[i - 1].first < kGuardUpEverySecs - 0.05) spaced = false;
        }
        CHECK(small && spaced, "in small steps (≤ 1 dB), a few seconds apart");
        CHECK(near(g.cutDb(), 0.0), "back to the set level");
    }
    {   // ★ a still-louder burst goes down again (one more step), never past the cap; a RETUNE resets at once
        ClipGuard g; g.configure(true, 1.0);
        g.retune(100400, "CLASSIC");
        double t = 0;
        g.feed(t, -1.0, 1);
        t += 0.1; CHECK(!g.feed(t, -0.5, 1) && near(g.cutDb(), 3.0), "no second step inside the settle time");
        t += 0.5; CHECK(g.feed(t, -1.0, 1) && near(g.cutDb(), 6.0), "still clipping at the lower level: one more step");
        for (int i = 0; i < 50; ++i) { t += 0.6; g.feed(t, -0.1, 1); }
        CHECK(g.cutDb() <= kGuardMaxCutDb + 1e-9, "never deeper than the cap");
        CHECK(g.events().size() == 1, "one loud passage = one event");
        CHECK(g.retune(96600) && g.cutDb() == 0, "a RETUNE returns to the set level at once");
        t += 0.6; g.feed(t, -8, 1);
        CHECK(g.cutDb() == 0, "and the new station starts from it");
    }
    {   // ★ the hardware step: a card with 1.5 dB steps cuts 3 dB (2 steps) down, 1.5 dB up
        ClipGuard g; g.configure(true, 1.5);
        g.feed(0, -2, 1);
        CHECK(near(g.cutDb(), 3.0), "3 dB down on a 1.5 dB-step card");
        double t = 0; bool up = false;
        for (int i = 0; i < 4000 && !up; ++i) { t += 0.02; up = g.feed(t, -20, 1); }
        CHECK(up && near(g.cutDb(), 1.5), "back up one card step at a time");
    }
    {   // ★ off = nothing; paused (the auto scan) = the set level
        ClipGuard g; g.configure(false, 1.0);
        CHECK(!g.feed(0, 0.0, 1) && g.cutDb() == 0, "off: never moves");
        g.configure(true, 1.0);
        g.feed(1, -1, 1);
        CHECK(g.pause(true) && g.cutDb() == 0, "pausing for the auto scan returns to the set level");
        CHECK(!g.feed(2, 0.0, 1) && g.cutDb() == 0, "paused: never moves");
        g.pause(false);
        g.configure(false, 1.0);
        CHECK(g.cutDb() == 0, "turning it off returns to the set level");
    }
    {   // ★ THE REPEAT OFFENDER: one station triggering it on most visits earns the admin note; a one-off does not
        ClipGuard g; g.configure(true, 1.0);
        double t = 0; int64_t utc = 100000;
        auto visit = [&](int khz, const char* ps, bool loud) {
            g.retune(khz); g.station(khz, ps);
            for (int i = 0; i < 300; ++i) { t += 0.02; g.feed(t, (loud && i == 100 ? -1.0 : -9.0) - g.cutDb(), utc); }
            utc += 1800;
        };
        visit(96100, "FLEX FM", true); visit(96600, "HEART", false); visit(96100, "FLEX FM", true);
        visit(97700, "BBC R2", true); visit(96100, "FLEX FM", true); visit(96600, "HEART", false);
        auto off = g.offenders(utc);
        CHECK(off.size() == 1 && off[0].khz == 96100 && off[0].count == 3, "FLEX FM, 3 times: an offender; BBC R2 once: not");
        const std::string n = ClipGuard::note(off[0], true);
        CHECK(n == "FLEX FM keeps hitting the ceiling \xE2\x80\x94 run the FM scan again?", "the admin note, Stuart's words");
        CHECK(ClipGuard::note(off[0], false).find("lower") != std::string::npos, "manual level: the note asks for a lower level");
        CHECK(g.offenders(utc + kOffenderWindow + 7200).empty(), "a day later the note is gone");
        // the PS that arrives after the event names it
        ClipGuard h; h.configure(true, 1.0); h.retune(102300); h.feed(0, -1, 5); h.station(102300, "HFM");
        CHECK(h.events().back().ps == "HFM", "a PS arriving after the event names it");
    }
    std::printf("\n%s (%d failure%s)\n", fails ? "FAILED" : "all passed", fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
