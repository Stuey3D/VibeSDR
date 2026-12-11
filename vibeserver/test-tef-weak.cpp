// test-tef-weak.cpp — the TEF DX Log's weak-signal path (tef_weak.h): programme in the noise, the spillover hop, the
// channel's own floor, repeats, and the rules together — fail closed beside a strong station.
#include "tef_weak.h"
#include <cstdio>
#include <random>

using namespace tefweak;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { ++fails; std::printf("  FAIL %s:%d  ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } \
                           else { std::printf("  ok   "); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static const int FS = 48000;
static std::mt19937 rng(7);
static double white() { static std::normal_distribution<double> n(0, 1); return n(rng); }

/** FM hiss at `dbfs` RMS: white noise shaped as an FM receiver's (rising with frequency — a differentiator — then the
 *  50 µs de-emphasis), or plain white (the harder case for the programme test: more hiss in the speech band). */
static std::vector<float> hiss(double secs, double dbfs, bool fm = true) {
    std::vector<float> x((size_t)(secs * FS));
    double prev = 0, y = 0; const double al = 1 - std::exp(-1.0 / (50e-6 * FS));
    for (auto& v : x) { const double w = white(); double z = w;
        if (fm) { z = w - prev; prev = w; y += al * (z - y); z = y; }
        v = (float)z; }
    double e = 0; for (float v : x) e += v * v; const double g = std::pow(10, dbfs / 20) / std::sqrt(e / x.size() + 1e-20);
    for (auto& v : x) v = (float)(v * g);
    return x;
}
static void add(std::vector<float>& x, const std::vector<float>& y) { for (size_t i = 0; i < x.size() && i < y.size(); ++i) x[i] += y[i]; }
/** Speech-ish: voiced syllables (a 140 Hz buzz with 500 / 1100 Hz formants as tones) ~4 per second, with pauses. */
static std::vector<float> speech(double secs, double dbfs, double t0 = 0, unsigned seed = 3) {
    std::mt19937 r(seed); std::uniform_real_distribution<double> u(0, 1);
    std::vector<float> x((size_t)(secs * FS)); const double a = std::pow(10, dbfs / 20) * 1.4;
    double t = 0.1;
    while (t < secs) {
        const double len = 0.12 + 0.15 * u(r), f0 = 110 + 60 * u(r);
        for (int i = 0; i < (int)(len * FS) && (size_t)(t * FS) + i < x.size(); ++i) {
            const double tt = i / (double)FS, env = std::sin(M_PI * tt / len);
            const double s = 0.5 * std::sin(2 * M_PI * f0 * (t0 + t + tt)) + 0.4 * std::sin(2 * M_PI * 500 * tt) + 0.3 * std::sin(2 * M_PI * 1100 * tt);
            x[(size_t)(t * FS) + i] += (float)(a * env * s);
        }
        t += len + 0.05 + (u(r) < 0.25 ? 0.4 : 0.08 * u(r));   // syllable gaps, and now and then a pause
    }
    return x;
}
/** Music-ish on an ABSOLUTE clock: a kick on every beat of `bpm` from `phase` (s), a bass + chord bed between. */
static std::vector<float> music(double t0, double secs, double dbfs, double bpm, double phase) {
    std::vector<float> x((size_t)(secs * FS)); const double a = std::pow(10, dbfs / 20), p = 60 / bpm;
    for (size_t i = 0; i < x.size(); ++i) {
        const double t = t0 + i / (double)FS;
        double r = std::fmod(t - phase, p); if (r < 0) r += p;
        const double kick = std::exp(-r / 0.05) * std::sin(2 * M_PI * (60 + 120 * std::exp(-r / 0.02)) * r);
        // a hat / snare on the beat: noise that is a function of the ABSOLUTE sample, so splatter carries the same programme
        uint32_t hsh = (uint32_t)std::llround(t * FS) * 2654435761u; hsh ^= hsh >> 13; hsh *= 0x5bd1e995u; hsh ^= hsh >> 15;
        const double snare = 0.8 * std::exp(-r / 0.03) * ((hsh & 0xffff) / 32768.0 - 1.0);
        // a chord bed that moves with the music: each eighth note struck and decaying
        const double r8 = std::fmod(r, p / 2);
        const double bed = 0.35 * (0.35 + 0.65 * std::exp(-r8 / 0.12)) * (std::sin(2 * M_PI * 220 * t) + std::sin(2 * M_PI * 277 * t) + std::sin(2 * M_PI * 330 * t));
        x[i] = (float)(a * (1.2 * kick + bed + snare));
    }
    return x;
}
/** Splatter of `strong` heard on the candidate: the same programme, far down, in hiss. */
static std::vector<float> scaled(const std::vector<float>& x, double db) { std::vector<float> y(x); const double g = std::pow(10, db / 20); for (auto& v : y) v *= (float)g; return y; }

int main() {
    std::printf("── programme in the noise ──\n");
    {
        auto h = hiss(4, -40);
        Programme p = programmeIn(h, FS);
        CHECK(!p.programme, "FM hiss alone is not programme (%s)", p.why.c_str());
        p = programmeIn(hiss(4, -40, false), FS);
        CHECK(!p.programme, "white hiss alone is not either (%s)", p.why.c_str());
        auto wsp = hiss(4, -40, false); add(wsp, speech(4, -38));
        p = programmeIn(wsp, FS);
        CHECK(p.programme, "speech in WHITE hiss is programme (%s)", p.why.c_str());
        auto sp = hiss(4, -40); add(sp, speech(4, -38));
        p = programmeIn(sp, FS);
        CHECK(p.programme, "speech in the hiss is (%s)", p.why.c_str());
        auto lab = hiss(4, -40); add(lab, speech(4, -32));
        p = programmeIn(lab, FS);
        CHECK(p.programme && p.ratioDb >= 6, "Radio LaB's shape (speech band 9–13 dB over the hiss, Stuart's 97.1 clip): %s", p.why.c_str());
        auto mu = hiss(4, -40); add(mu, music(0, 4, -33, 120, 0.13));   // steady music swings less than speech: it is heard by the band ratio
        p = programmeIn(mu, FS);
        CHECK(p.programme, "music in the hiss is (%s)", p.why.c_str());
        auto faint = hiss(4, -40); add(faint, speech(4, -48));
        p = programmeIn(faint, FS);
        CHECK(p.programme, "faint speech 8 dB under the hiss's level is still heard — the band ratio (%s)", p.why.c_str());
        auto silent = hiss(4, -90);
        p = programmeIn(silent, FS);
        CHECK(!p.programme, "a muted channel is not programme (%s)", p.why.c_str());
        std::vector<float> shortA(FS / 2, 0.f);
        CHECK(!programmeIn(shortA, FS).programme, "half a second is too little to judge");
    }

    std::printf("── 12-11 THE TEF's OWN HISS (its weak-signal high cut tilts it like programme): never programme ──\n");
    {
        // the rig's dead 72.50 MHz read "+6.9 dB speech band over the hiss" — white noise through a 2-pole 2.2 kHz low-pass
        // gives that tilt. The band test alone passes it; the spectral lines never do.
        int oldPass = 0, newPass = 0, maxLines = 0; const int W = 120;
        for (int w = 0; w < W; ++w) {
            auto x = hiss(3.0, -32, false);
            Biquad l1 = Biquad::lp(2200, FS), l2 = Biquad::lp(2200, FS);
            for (auto& v : x) v = (float)l2.run(l1.run(v));
            const Programme p = programmeIn(x, FS);
            if (p.ratioDb >= kProgClearDb || (p.ratioDb >= kProgMinDb && p.swingLow - p.swingHigh >= kProgSwingDb)) ++oldPass;
            if (p.programme) ++newPass;
            maxLines = std::max(maxLines, p.lines);
        }
        CHECK(oldPass > W / 2, "tilted hiss passes the band test alone (%d of %d windows) — the bug", oldPass, W);
        CHECK(newPass == 0 && maxLines < kLineBins / 3, "…and the lines test never: %d of %d programme, at most %d lines (needs %d)", newPass, W, maxLines, kLineBins);
        // ★★★ 18:40 …and a WHISTLE on it (the rig's 70.10 MHz: a 2.56 kHz beat, fading in and out) — lines, but one pitch
        int toneLines = 0, toneProg = 0, maxPitches = 0;
        for (int w = 0; w < 20; ++w) {
            auto z = hiss(3.0, -32, false);
            Biquad l1 = Biquad::lp(2200, FS), l2 = Biquad::lp(2200, FS);
            for (auto& v : z) v = (float)l2.run(l1.run(v));
            for (size_t i = 0; i < z.size(); ++i) {
                const double t = (double)i / FS, fade = 0.5 + 0.5 * std::sin(2 * M_PI * 0.4 * t + w);
                z[i] += (float)(0.004 * fade * std::sin(2 * M_PI * 2555.0 * t));
            }
            const Programme p = programmeIn(z, FS);
            toneLines = std::max(toneLines, p.lines); maxPitches = std::max(maxPitches, p.pitches); toneProg += p.programme;
        }
        CHECK(toneLines >= kLineBins, "a whistle in the hiss makes lines (%d — the sum alone would pass it)", toneLines);
        CHECK(toneProg == 0 && maxPitches < kLinePitches, "…at one pitch, so never programme: %d of 20, at most %d pitches (needs %d)", toneProg, maxPitches, kLinePitches);
        // speech buried in that hiss still passes
        auto y = hiss(3.0, -32, false);
        { Biquad l1 = Biquad::lp(2200, FS), l2 = Biquad::lp(2200, FS); for (auto& v : y) v = (float)l2.run(l1.run(v)); }
        add(y, speech(3.0, -36));
        const Programme q = programmeIn(y, FS);
        CHECK(q.programme, "speech at -36 dBFS in that -32 dBFS hiss is programme (%s)", q.why.c_str());
    }
    std::printf("── the spillover hop: strong 96.6 ↔ candidate 96.7, ~0.5 s each ──\n");
    auto hopRun = [](double bpmS, double phS, bool splatter, bool candSpeech, double bpmC, double phC) {
        // learn the strong station 3 s, then 5 × (strong 0.5 s, candidate 0.5 s) with 0.15 s settle each
        Segment learn{ 0.0, music(0.0, 3.0, -12, bpmS, phS) };
        std::vector<Segment> s, c;
        double t = 3.15;
        for (int k = 0; k < 5; ++k) {
            s.push_back({ t, music(t, 0.5, -12, bpmS, phS) }); t += 0.65;
            std::vector<float> x = hiss(0.5, -40);
            if (splatter) add(x, scaled(music(t, 0.5, -12, bpmS, phS), -24));
            else if (candSpeech) add(x, speech(0.5, -36, t, 11 + k));
            else add(x, music(t, 0.5, -34, bpmC, phC));
            c.push_back({ t, x }); t += 0.65;
        }
        return spillCheck(learn, s, c, FS);
    };
    {
        SpillCheck r = hopRun(120, 0.10, true, false, 0, 0);
        CHECK(r.verdict == Spill::Splatter, "the strong one's beats on the candidate, on its grid = SPLATTER (%s)", r.why.c_str());
        r = hopRun(128, 0.05, true, false, 0, 0);
        CHECK(r.verdict == Spill::Splatter, "  …at another tempo too (%s)", r.why.c_str());
        r = hopRun(120, 0.10, false, false, 120, 0.27);   // a third of a beat off (half a beat is the off-beat: ambiguous)
        CHECK(r.verdict == Spill::Different, "same tempo, its OWN phase = a different station (%s)", r.why.c_str());
        r = hopRun(120, 0.10, false, false, 93, 0.20);
        CHECK(r.verdict != Spill::Splatter, "its own tempo is never splatter (%s → %s)", r.why.c_str(), spillWord(r.verdict));
        r = hopRun(120, 0.10, false, true, 0, 0);
        CHECK(r.verdict == Spill::Different, "speech on the candidate while the strong one plays music = different (%s)", r.why.c_str());
        // nothing to follow: the strong station is talking, the candidate hiss → inconclusive, never "different"
        Segment learn{ 0.0, speech(3.0, -12) };
        std::vector<Segment> s, c;
        double t = 3.15;
        for (int k = 0; k < 5; ++k) { s.push_back({ t, speech(0.5, -12, t, 20 + k) }); t += 0.65; c.push_back({ t, hiss(0.5, -40) }); t += 0.65; }
        r = spillCheck(learn, s, c, FS);
        CHECK(r.verdict == Spill::Inconclusive, "a talking strong station and hiss on the candidate = INCONCLUSIVE (%s)", r.why.c_str());
    }

    std::printf("── the channel's own floor ──\n");
    {
        FloorTable f;
        CHECK(!std::isfinite(f.floorOf(97100)), "no readings = no floor");
        for (int k = 0; k < 6; ++k) for (int ch = 87500; ch <= 108000; ch += 100) f.add(ch, ch == 97200 ? 27 : 1.5 + (ch % 300) / 300.0);
        CHECK(std::fabs(f.floorOf(97100) - 1.5 - (97100 % 300) / 300.0) < 0.01, "a channel's floor = its usual reading (%.1f dBf)", f.floorOf(97100));
        CHECK(std::isfinite(f.bandFloor()) && f.bandFloor() < 3, "the band's floor stands in for a channel not yet read (%.1f)", f.bandFloor());
        CHECK(std::fabs(f.floorOrBand(65000) - f.bandFloor()) < 1e-9, "  …as floorOrBand");
        // Radio LaB 97.1 at 5.8 dBf: under the old flat 10 dBf floor, ~4 dB over its own
        Programme prog; prog.programme = true; prog.why = "test";
        Neighbour smooth{ 97200, 27, true };
        Decision d = decide(5.8, f.floorOf(97100), prog, smooth, 1.9, Spill::NotRun);
        CHECK(d.log, "Radio LaB 97.1 at 5.8 dBf beside Smooth 97.2 (27 dBf, MODERATE): logged without the hop (%s)", d.why.c_str());
    }

    std::printf("── the rules together (fail closed) ──\n");
    {
        Programme yes; yes.programme = true; Programme no; no.programme = false; no.why = "hiss";
        Neighbour none; Neighbour heart{ 96600, 62, true }; Neighbour mid{ 96600, 25, true };
        CHECK(decide(9, 2, yes, none, NAN, Spill::NotRun).log, "a clean rise + programme, nothing near = logged");
        CHECK(!decide(4, 2, yes, none, NAN, Spill::NotRun).log, "too small a rise = not");
        CHECK(!decide(9, 2, no, none, NAN, Spill::NotRun).log, "no programme = not");
        CHECK(!decide(9, NAN, yes, none, NAN, Spill::NotRun).log, "no floor known = not");
        CHECK(needFor(9, heart) == Need::Hop, "beside Heart 96.6 at 62 dBf: the hop is needed");
        CHECK(needFor(9, mid) == Need::Symmetry, "beside a 25 dBf station 16 dB up: symmetry is");
        CHECK(needFor(15, mid) == Need::None, "beside one only 10 dB up: neither");
        CHECK(!decide(20, 2, yes, heart, NAN, Spill::Different).log, "beside Heart: mirror never read = NOT logged");
        CHECK(!decide(20, 2, yes, heart, 19, Spill::Different).log, "beside Heart: symmetric with its mirror (20 vs 19) = NOT logged (its skirt)");
        CHECK(!decide(20, 2, yes, heart, 8, Spill::NotRun).log, "beside Heart: hop NOT RUN = NOT logged");
        CHECK(!decide(20, 2, yes, heart, 8, Spill::Inconclusive).log, "beside Heart: hop INCONCLUSIVE = NOT logged");
        CHECK(!decide(20, 2, yes, heart, 8, Spill::Splatter).log, "beside Heart: SPLATTER = NOT logged");
        Decision d = decide(20, 2, yes, heart, 8, Spill::Different);
        CHECK(d.log, "beside Heart: clear of the mirror AND a different station = logged (%s)", d.why.c_str());
        CHECK(decide(9, 2, yes, mid, 3, Spill::NotRun).log, "beside a moderate station: symmetry alone clears it");
        CHECK(!decide(9, 2, yes, mid, 8, Spill::NotRun).log, "  …but not when its mirror reads the same");
        // ★★ 12-11 Radio LaB 97.1 (7 dBf) beside Smooth 97.2 (27.5), its mirror 97.3 a weak station of its own (4–8 dBf)
        Neighbour smooth{ 97200, 27.5, true };
        CHECK(!decide(7, -4, yes, smooth, 6, Spill::NotRun).log, "mirror alike, hop not run = NOT logged");
        CHECK(!decide(7, -4, yes, smooth, 6, Spill::Inconclusive).log, "mirror alike, hop INCONCLUSIVE = NOT logged");
        CHECK(!decide(7, -4, yes, smooth, 6, Spill::Splatter).log, "mirror alike, hop SPLATTER = NOT logged");
        CHECK(!decide(7, -4, yes, smooth, NAN, Spill::Different).log, "mirror never read = NOT logged, whatever the hop");
        Decision lab = decide(7, -4, yes, smooth, 6, Spill::Different);
        CHECK(lab.log, "mirror alike but the hop heard a DIFFERENT programme = logged (%s)", lab.why.c_str());
        CHECK(!decide(20, 2, yes, heart, 19, Spill::Different).log, "  …beside a STRONG one a mirror alike stays a hard no");
        std::map<int, double> lv{ { 96500, 20 }, { 96600, 62 }, { 96700, 20 }, { 96800, 8 }, { 97000, 70 } };
        Neighbour n = strongest(96700, lv);
        CHECK(n.known && n.khz == 96600, "the strongest within 200 kHz of 96.7 is 96.6 (not 97.0, 300 away)");
    }

    std::printf("── repeats across sweeps ──\n");
    {
        Sightings s;
        const int64_t t0 = 1'800'000'000;
        CHECK(s.see(97100, 1, t0) == 1, "first sweep: 1");
        CHECK(s.see(97100, 1, t0 + 5) == 1, "the same sweep again: still 1");
        CHECK(s.see(97100, 2, t0 + 300) == 1, "a sweep 5 min later: still 1 (needs %lld min apart)", (long long)kRepeatGapSec / 60);
        CHECK(s.see(97100, 3, t0 + 1500) == kRepeatSweeps, "25 min later: %d — logged", kRepeatSweeps);
        CHECK(s.see(97100, 9, t0 + 8 * 24 * 3600) == 1, "a week and more later: the old sightings have gone");
        CHECK(s.seen(96700) == 0, "another channel: none");
    }

    std::printf(fails ? "%d FAILED\n" : "all passed (0 failures)\n", fails);
    return fails ? 1 : 0;
}
