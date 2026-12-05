// test-binaural-coherence — ★★ b102 the Binaural AM coherence hiss filter (vibedsp/binaural_coherence.h). SILENT, synthetic.
//
// Two "sideband" ears at 48 kHz: the SAME programme (eight steady tones) + INDEPENDENT noise per ear, then:
//   1. BINAURAL AM ONLY: not a Binaural AM chain → bit-identical, whatever the mode; Off → bit-identical.
//   2. SideReduce: a mono pair passes unchanged; the side comes out 10 dB down.
//   3. Noise alone → each preset sits at its floor (−9 / −12 dB), steady.
//   4. Steady programme in noise: the programme's level within 0.5 / 1 dB, the hiss between the tones cut, and the
//      programme's level STEADY (no pumping) and the hiss floor no less steady than it came in (no musical noise).
//   5. An interferer on ONE ear only (a neighbour on one sideband) is cut, the programme is not.
//   6. FADES (Stuart 12-05: "dont want to loose fading stations"): a flat fade (carrier −14 dB, the AGC lifts the noise
//      14 dB under a steady programme) and a selective fade (one sideband's programme 12 dB down, the other steady) —
//      the programme through each within 1 dB of no filter. And the same with the guard OFF must fail that (the test
//      can see a thinned fade).
//   7. CPU per listener.
#include "vibedsp/binaural_coherence.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

using namespace vibedsp;
using BM = BinauralCoherence::Mode;
static int pass = 0, fail = 0;
static void ok(bool c, const char* what) { (c ? pass : fail)++; std::printf("   %s %s\n", c ? "ok  " : "FAIL", what); }

static const double FS = 48000.0;
static const double kTones[] = { 300, 520, 810, 1170, 1630, 2210, 2950, 3700 };

struct Pair { std::vector<float> l, r, pl, pr; };   // ears, and each ear's clean programme (the reference)

// programme × gl / gr (per sample), noise σ × nk (per sample), plus an optional one-ear interferer on R
static Pair make(double secs, double amp, double sigma, unsigned seed,
                 double (*gl)(double), double (*gr)(double), double (*nk)(double), double interfHz = 0, double interfAmp = 0) {
    const size_t n = (size_t)(secs * FS);
    Pair p; p.l.resize(n); p.r.resize(n); p.pl.resize(n); p.pr.resize(n);
    std::mt19937 rng(seed); std::normal_distribution<double> g(0.0, 1.0);
    for (size_t i = 0; i < n; ++i) {
        const double t = i / FS;
        double s = 0; for (double f : kTones) s += amp * std::sin(2 * M_PI * f * t + f);
        const double a = gl ? gl(t) : 1.0, b = gr ? gr(t) : 1.0, k = nk ? nk(t) : 1.0;
        p.pl[i] = (float)(s * a); p.pr[i] = (float)(s * b);
        p.l[i] = (float)(s * a + sigma * k * g(rng));
        p.r[i] = (float)(s * b + sigma * k * g(rng) + interfAmp * std::sin(2 * M_PI * interfHz * t));
    }
    return p;
}

// run the stage over a copy (960-sample blocks, the carrier fed per block), latency removed
static Pair run(const Pair& in, BM mode, bool chain = true, bool guard = true, double (*carDb)(double) = nullptr) {
    Pair o = in;
    BinauralCoherence bc(48000);
    bc.setMode(mode); bc.setBinauralAmChain(chain); bc.setFadeGuard(guard);
    for (size_t i = 0; i < o.l.size(); i += 960) {
        const int m = (int)std::min<size_t>(960, o.l.size() - i);
        bc.setCarrierDb(carDb ? (float)carDb(i / FS) : NAN);
        bc.process(o.l.data() + i, o.r.data() + i, m);
    }
    const int lat = bc.latency();
    if (lat) {
        o.l.erase(o.l.begin(), o.l.begin() + lat); o.l.resize(in.l.size(), 0.0f);
        o.r.erase(o.r.begin(), o.r.begin() + lat); o.r.resize(in.r.size(), 0.0f);
    }
    return o;
}

static double db(double x) { return 10.0 * std::log10(x + 1e-30); }
// the programme's level in y (dB re the reference): the projection of y onto the clean programme over [a, b) seconds
static double progDb(const std::vector<float>& y, const std::vector<float>& ref, double a, double b) {
    double yr = 0, rr = 0;
    for (size_t i = (size_t)(a * FS); i < (size_t)(b * FS) && i < y.size(); ++i) { yr += (double)y[i] * ref[i]; rr += (double)ref[i] * ref[i]; }
    return 20.0 * std::log10(std::max(1e-9, yr / rr));
}
// band power (dB) away from the tones: a 1024-point Hann DFT per 1024 samples, bins > 250 Hz from any tone, 400–3500 Hz
static std::vector<double> hissDb(const std::vector<float>& y, double a, double b) {
    std::vector<double> out;
    const int N = 1024;
    std::vector<int> bins;
    for (int k = (int)(400 * N / FS); k < (int)(3500 * N / FS); ++k) {
        bool near = false; for (double f : kTones) near |= std::fabs(k * FS / N - f) < 250; if (!near) bins.push_back(k);
    }
    for (size_t s = (size_t)(a * FS); s + N <= (size_t)(b * FS) && s + N <= y.size(); s += N) {
        double acc = 0;
        for (int k : bins) {
            double re = 0, im = 0;
            for (int i = 0; i < N; ++i) {
                const double w = 0.5 - 0.5 * std::cos(2 * M_PI * i / N);
                re += w * y[s + i] * std::cos(2 * M_PI * k * i / N); im -= w * y[s + i] * std::sin(2 * M_PI * k * i / N);
            }
            acc += re * re + im * im;
        }
        out.push_back(db(acc));
    }
    return out;
}
static double mean(const std::vector<double>& v) { double s = 0; for (double x : v) s += x; return v.empty() ? 0 : s / v.size(); }
static double sd(const std::vector<double>& v) { const double m = mean(v); double s = 0; for (double x : v) s += (x - m) * (x - m); return v.empty() ? 0 : std::sqrt(s / v.size()); }
static double powDb(const std::vector<float>& y, double a, double b) {
    double s = 0; size_t n = 0; for (size_t i = (size_t)(a * FS); i < (size_t)(b * FS) && i < y.size(); ++i, ++n) s += (double)y[i] * y[i];
    return db(s / std::max<size_t>(1, n));
}
// a single-bin level (dB) at f over [a, b)
static double toneDb(const std::vector<float>& y, double f, double a, double b) {
    double re = 0, im = 0; size_t n = 0;
    for (size_t i = (size_t)(a * FS); i < (size_t)(b * FS) && i < y.size(); ++i, ++n) {
        re += y[i] * std::cos(2 * M_PI * f * i / FS); im -= y[i] * std::sin(2 * M_PI * f * i / FS);
    }
    return db((re * re + im * im) / ((double)n * n));
}

// fades: a raised-cosine bump 0..1 from 6 s to 10 s (peak at 8 s)
static double bump(double t) { return (t < 6 || t > 10) ? 0.0 : 0.5 - 0.5 * std::cos(2 * M_PI * (t - 6) / 4.0); }
static double flatNoise(double t) { return std::pow(10.0, 14.0 * bump(t) / 20.0); }   // the AGC lifts the noise 14 dB
static double flatCar(double t) { return -20.0 - 14.0 * bump(t); }                       // …because the carrier fell 14 dB
static double steadyCar(double) { return -20.0; }
static double selL(double t) { return std::pow(10.0, -12.0 * bump(t) / 20.0); }          // the LOWER sideband fades 12 dB

int main() {
    std::printf("── test-binaural-coherence (b102: Binaural AM coherence hiss filter) ──\n");
    // 1. Binaural AM only
    std::printf(" 1. Binaural AM only\n");
    {
        const Pair in = make(3, 0.05, 0.05, 1, nullptr, nullptr, nullptr);
        bool same = true;
        for (BM m : { BM::Off, BM::SideReduce, BM::Gentle, BM::Stronger }) {
            const Pair o = run(in, m, false);
            for (size_t i = 0; i < in.l.size(); ++i) same &= o.l[i] == in.l[i] && o.r[i] == in.r[i];
        }
        ok(same, "not a Binaural AM chain: bit-identical in every mode (never on SAM / AM mono / anything else)");
        const Pair o = run(in, BM::Off, true);
        bool same2 = true; for (size_t i = 0; i < in.l.size(); ++i) same2 &= o.l[i] == in.l[i] && o.r[i] == in.r[i];
        ok(same2, "Binaural AM, mode Off: bit-identical");
    }
    // 2. SideReduce
    std::printf(" 2. SideReduce\n");
    {
        Pair in = make(2, 0.05, 0.05, 2, nullptr, nullptr, nullptr);
        Pair mono = in; mono.r = mono.l;
        const Pair o = run(mono, BM::SideReduce);
        double e = 0; for (size_t i = 0; i < o.l.size(); ++i) e = std::max(e, (double)std::fabs(o.l[i] - mono.l[i]) + std::fabs(o.r[i] - mono.r[i]));
        ok(e < 1e-6, "a mono pair passes unchanged");
        const Pair s = run(in, BM::SideReduce);
        std::vector<float> sIn(in.l.size()), sOut(in.l.size());
        for (size_t i = 0; i < sIn.size(); ++i) { sIn[i] = in.l[i] - in.r[i]; sOut[i] = s.l[i] - s.r[i]; }
        const double d = powDb(sOut, 0, 2) - powDb(sIn, 0, 2);
        std::printf("      side %+.2f dB\n", d);
        ok(std::fabs(d + 10.0) < 0.05, "the side (L − R) 10 dB down");
    }
    // 3. noise alone
    std::printf(" 3. Noise alone (no programme)\n");
    {
        const Pair in = make(8, 0.0, 0.05, 3, nullptr, nullptr, nullptr);
        for (BM m : { BM::Gentle, BM::Stronger }) {
            const Pair o = run(in, m, true, true, steadyCar);
            const double d = powDb(o.l, 3, 8) - powDb(in.l, 3, 8);
            const double fl = m == BM::Gentle ? BinauralCoherence::kGentle.floorDb : BinauralCoherence::kStronger.floorDb;
            const std::vector<double> h = hissDb(o.l, 3, 8);
            std::printf("      %s: %+.2f dB (floor %.0f), level s.d. per 21 ms %.2f dB\n", m == BM::Gentle ? "gentle" : "stronger", d, fl, sd(h));
            ok(std::fabs(d - fl) < 1.0, "noise alone sits at the floor (± 1 dB)");
        }
    }
    // 4. steady programme in noise
    std::printf(" 4. Steady programme in noise\n");
    {
        const Pair in = make(12, 0.05, 0.1, 4, nullptr, nullptr, nullptr);
        const std::vector<double> hIn = hissDb(in.l, 3, 12);
        for (BM m : { BM::Gentle, BM::Stronger }) {
            const bool gen = m == BM::Gentle;
            const Pair o = run(in, m, true, true, steadyCar);
            const double pl = progDb(o.l, in.pl, 3, 12), pr = progDb(o.r, in.pr, 3, 12);
            std::vector<double> seg; for (double t = 3; t < 11.5; t += 0.1) seg.push_back(progDb(o.l, in.pl, t, t + 0.1));
            std::vector<double> segIn; for (double t = 3; t < 11.5; t += 0.1) segIn.push_back(progDb(in.l, in.pl, t, t + 0.1));
            const std::vector<double> hOut = hissDb(o.l, 3, 12);
            std::printf("      %s: programme L %+.2f R %+.2f dB; hiss between the tones %+.1f dB; programme s.d. per 100 ms %.2f dB "
                        "(in %.2f); hiss s.d. per 21 ms %.2f dB (in %.2f)\n", gen ? "gentle" : "stronger", pl, pr,
                        mean(hOut) - mean(hIn), sd(seg), sd(segIn), sd(hOut), sd(hIn));
            ok(std::fabs(pl) < (gen ? 0.5 : 1.0) && std::fabs(pr) < (gen ? 0.5 : 1.0), "programme level kept (gentle ±0.5 dB, stronger ±1 dB)");
            ok(mean(hOut) - mean(hIn) < (gen ? -4.0 : -6.0), "the hiss between the tones is cut (gentle ≥ 4 dB, stronger ≥ 6 dB)");
            ok(sd(seg) < sd(segIn) + 0.2, "a steady programme stays steady (no pumping)");
            ok(sd(hOut) < sd(hIn) + 0.5, "the hiss floor no less steady than it came in (no musical noise)");
        }
    }
    // 5. one-sided interferer
    std::printf(" 5. An interferer on ONE sideband\n");
    {
        const Pair in = make(10, 0.05, 0.03, 5, nullptr, nullptr, nullptr, 2600.0, 0.08);
        const Pair o = run(in, BM::Stronger, true, true, steadyCar);
        const double di = toneDb(o.r, 2600, 3, 10) - toneDb(in.r, 2600, 3, 10);
        const double dp = progDb(o.l, in.pl, 3, 10);
        std::printf("      stronger: interferer %+.1f dB, programme %+.2f dB\n", di, dp);
        ok(di < -8.0, "the one-sided interferer is cut ≥ 8 dB");
        ok(std::fabs(dp) < 1.0, "…the programme is not (± 1 dB)");
    }
    // 6. fades
    std::printf(" 6. Fades — never thinned\n");
    {
        const Pair flat = make(14, 0.05, 0.05, 6, nullptr, nullptr, flatNoise);
        const Pair sel = make(14, 0.05, 0.08, 7, selL, nullptr, nullptr);
        for (BM m : { BM::Gentle, BM::Stronger }) {
            const char* nm = m == BM::Gentle ? "gentle" : "stronger";
            for (bool guard : { true, false }) {
                const Pair f = run(flat, m, true, guard, flatCar);
                const Pair s = run(sel, m, true, guard, steadyCar);
                double wf = 0, ws = 0;   // the worst programme dip through the fade (dB, 0.25 s steps, 6.5–9.5 s)
                for (double t = 6.5; t < 9.5; t += 0.25) {
                    wf = std::min(wf, std::min(progDb(f.l, flat.pl, t, t + 0.25), progDb(f.r, flat.pr, t, t + 0.25)));
                    ws = std::min(ws, std::min(progDb(s.l, sel.pl, t, t + 0.25), progDb(s.r, sel.pr, t, t + 0.25)));
                }
                std::printf("      %s, guard %s: flat fade worst %+.2f dB, selective fade worst %+.2f dB\n", nm, guard ? "ON " : "off", wf, ws);
                if (guard) {
                    ok(wf > -1.0, "flat fade (carrier −14 dB, noise +14 dB): programme within 1 dB of no filter");
                    ok(ws > -1.0, "selective fade (one sideband −12 dB): programme within 1 dB of no filter");
                } else {
                    ok(std::min(wf, ws) < -1.0, "(guard off: the fade IS thinned — the test can see it)");
                }
            }
        }
    }
    // 7. CPU
    std::printf(" 7. CPU\n");
    {
        const Pair in = make(60, 0.05, 0.1, 8, nullptr, nullptr, nullptr);
        for (BM m : { BM::Gentle, BM::Stronger }) {
            Pair o = in;
            BinauralCoherence bc(48000); bc.setMode(m); bc.setBinauralAmChain(true); bc.setCarrierDb(-20);
            const auto t0 = std::chrono::steady_clock::now();
            for (size_t i = 0; i < o.l.size(); i += 960) bc.process(o.l.data() + i, o.r.data() + i, (int)std::min<size_t>(960, o.l.size() - i));
            const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::printf("      %s: %.3f %% of one core (48 kHz stereo)\n", m == BM::Gentle ? "gentle" : "stronger", 100.0 * s / 60.0);
            ok(s / 60.0 < 0.01, "under 1 % of a core here (a Pi 2 is ~15–20× slower)");
        }
    }
    {   // ★★ b102 THE SIDE BLEND (the shipping mode): the MIDDLE is never touched; the side of the hiss is blended to mono
        //    from 2 kHz up (none under 1 kHz); a very weak programme blends the whole top to mono; nothing flickers
        std::printf("§ side blend (Stuart: \"only work on the hiss like the FM L+R blend\")\n");
        Pair in = make(12.0, 0.02, 0.05, 41, nullptr, nullptr, nullptr);   // weak tones in hiss
        Pair o = run(in, BM::SideBlend);
        const size_t a = (size_t)(3 * FS), b = in.l.size() - 2048;
        double em = 0, pm = 0;
        for (size_t i = a; i < b; ++i) {
            const double mi = 0.5 * (in.l[i] + in.r[i]), mo = 0.5 * (o.l[i] + o.r[i]);
            em += (mo - mi) * (mo - mi); pm += mi * mi;
        }
        char buf[200];
        std::snprintf(buf, sizeof buf, "the middle (L+R) is untouched: residual %.1f dB under it", db(em / pm));
        ok(db(em / pm) < -60.0, buf);
        // the side, by band: under 1 kHz kept, above 2 kHz blended down
        auto sideBand = [&](const Pair& p, double lo, double hi) {
            std::vector<float> s(p.l.size()); for (size_t i = 0; i < s.size(); ++i) s[i] = 0.5f * (p.l[i] - p.r[i]);
            double acc = 0; const int N = 4096; int frames = 0;
            for (size_t st = a; st + N < b; st += N) {
                for (int k = (int)(lo * N / FS); k <= (int)(hi * N / FS); ++k) {
                    double re = 0, im = 0;
                    for (int j = 0; j < N; ++j) { const double w = 2 * M_PI * k * j / N; re += s[st + j] * std::cos(w); im += s[st + j] * std::sin(w); }
                    acc += re * re + im * im;
                }
                if (++frames >= 6) break;
            }
            return acc;
        };
        const double lo = db(sideBand(o, 300, 900) / sideBand(in, 300, 900)), hi = db(sideBand(o, 2500, 4500) / sideBand(in, 2500, 4500));
        std::snprintf(buf, sizeof buf, "side under 1 kHz kept (%.1f dB), side 2.5–4.5 kHz blended down (%.1f dB)", lo, hi);
        ok(std::fabs(lo) < 1.0 && hi < -6.0, buf);
        BinauralCoherence off(48000); off.setMode(BM::SideBlend);   // not a Binaural AM chain: bit-identical
        Pair z = in; for (size_t i = 0; i < z.l.size(); i += 960) off.process(z.l.data() + i, z.r.data() + i, (int)std::min<size_t>(960, z.l.size() - i));
        ok(z.l == in.l && z.r == in.r, "side blend, not a Binaural AM chain: bit-identical");
        int gk = 0; ok(off.gains(gk) == nullptr, "side blend exports no gain (the NR's stack cap / credit have nothing to act on)");
    }
    {   // ★★ b102 THE SIDEBAND COMPARATOR (Stuart 12-05): programme centred in both ears; a one-sided interferer turned down
        //    in its own ear and kept out of the other; a selective fade stays centred and is never thinned
        std::printf("§ sideband comparator (\"enhance the same thing in both sidebands, discard the splatter\")\n");
        char buf[200];
        Pair in = make(12.0, 0.05, 0.01, 51, nullptr, nullptr, nullptr, 2600.0, 0.05);   // tones + hiss, a 2.6 kHz line on R only
        Pair o = run(in, BM::Comparator, true, true, steadyCar);
        const double iR = toneDb(in.r, 2600, 4, 11), oR = toneDb(o.r, 2600, 4, 11), oL = toneDb(o.l, 2600, 4, 11);
        std::snprintf(buf, sizeof buf, "one-sided line: its ear %.1f dB, the other ear %.1f dB (vs as received)", oR - iR, oL - iR);
        ok(oR - iR < -6.0 && oL - iR < -10.0, buf);
        const double pl = progDb(o.l, in.pl, 4, 11), pr = progDb(o.r, in.pr, 4, 11);
        std::snprintf(buf, sizeof buf, "programme kept: L %+.2f dB, R %+.2f dB", pl, pr);
        ok(std::fabs(pl) < 0.5 && std::fabs(pr) < 0.5, buf);
        // a selective fade: the LOWER sideband's programme 12 dB down at 8 s, the carrier steady
        Pair f = make(14.0, 0.05, 0.01, 52, selL, nullptr, nullptr);
        Pair of = run(f, BM::Comparator, true, true, steadyCar);
        const double l1 = toneDb(of.l, 1170, 7.5, 8.5), r1 = toneDb(of.r, 1170, 7.5, 8.5), up = toneDb(f.r, 1170, 7.5, 8.5);
        const double asL = toneDb(f.l, 1170, 7.5, 8.5);
        std::snprintf(buf, sizeof buf, "selective fade: image centred (L−R %+.2f dB; as received %+.1f), level vs the strong side %+.1f dB",
                      l1 - r1, asL - up, 0.5 * (l1 + r1) - up);
        ok(std::fabs(l1 - r1) < 1.0 && 0.5 * (l1 + r1) - up > -4.0, buf);
        BinauralCoherence off(48000); off.setMode(BM::Comparator);   // not a Binaural AM chain: bit-identical
        Pair z = in; for (size_t i = 0; i < z.l.size(); i += 960) off.process(z.l.data() + i, z.r.data() + i, (int)std::min<size_t>(960, z.l.size() - i));
        ok(z.l == in.l && z.r == in.r, "comparator, not a Binaural AM chain: bit-identical");
    }
    std::printf("── %d passed, %d failed ──\n", pass, fail);
    return fail ? 1 : 0;
}
