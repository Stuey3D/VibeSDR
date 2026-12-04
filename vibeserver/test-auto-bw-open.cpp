// ★★★ b101 SSB AUTO MAY OPEN PAST THE LISTENER'S TOP — BUT ONLY IN A BROADCAST BAND (Stuart 12-04: a wide-audio station
//     on 6190 kHz; "SSB stops at 2.7 kHz in the amateur, air and marine bands"). vibe_bands.h ssbAutoMayOpen decides
//     where (the server's band plan); RxPipeline::setAutoPassbandOpen widens the SSB chain while AUTO is on there, and
//     AutoPassband::setBase keeps the listener's top until the voice's own correlation shows more.
//
//   • WHERE: broadcast bands open (49 m, 41 m in R1, 31 m, MW, LW, tropical); amateur (40 m, 60 m, 20 m, 80 m), the HF
//     aeronautical and maritime allocations (VOLMET 5450/5505, HFDL 8977, maritime 6215/8291), utility (NAVTEX 518,
//     DWD 7646), the gap just above 49 m (6200–6525 kHz is the maritime band) and anything ≥ 30 MHz stay capped; and
//     region 2's 75 m / 40 m overlaps (3.95, 7.25 MHz) are amateur there, so capped.
//   • THE CEILING, through the REAL RxPipeline (USB, listener top 2.7 kHz, AUTO on, opened to 4.5 kHz): a WIDE voice
//     (100–4200 Hz) gets its top (≥ 4 kHz most of the time); noise only never goes past the listener's 2.7 kHz (it did,
//     for 12 s, before the 2 s confirmation above the listener's top — a chance correlation in the first seconds); until
//     the evidence (the first 3 s) it sits at 2.7 kHz.
//   • NOTHING CHANGES WHERE IT IS NOT OPEN: open = 0, open with AUTO OFF, open no wider than the listener, CW, LSB/USB
//     capped — the audio bit for bit the pipeline without the call.
//   • The listener's own wider top wins (a drag to 5 kHz: the chain is theirs, 5 kHz).
// ★ SILENT: every signal is generated and measured in memory, never played.
#include "vibedsp/vibedsp.h"
#include "vibe_bands.h"

#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <random>
#include <vector>

using namespace vibedsp;
using M = RxPipeline::Mode;
static int pass = 0, fail = 0;
static void ok(bool c, const char* what) { (c ? pass : fail)++; std::printf("   %s %s\n", c ? "ok  " : "FAIL", what); }
static const double FS = 48000.0, FC = 6000.0;

// test-auto-bw's pseudo-voice (complex, one-sided: already single sideband)
static std::vector<std::complex<double>> voice(double secs, unsigned seed, double txLo, double txHi) {
    std::mt19937 rng(seed); std::uniform_real_distribution<double> U(0, 1);
    const size_t n = (size_t)(secs * FS);
    std::vector<std::complex<double>> z(n);
    const int H = 48; std::vector<double> ph(H, 0.0);
    double f0 = 120, f0T = 120, F1 = 600, F1T = 600, F2 = 1500, F2T = 1500, g = 0, gT = 1, nextSyl = 0, nextPitch = 0;
    for (size_t i = 0; i < n; ++i) {
        const double t = i / FS;
        if (t >= nextSyl) { const bool pause = U(rng) < 0.28; gT = pause ? 0.0 : 0.4 + 0.6 * U(rng);
                            F1T = 300 + 600 * U(rng); F2T = 900 + 1700 * U(rng);
                            nextSyl = t + (pause ? 0.15 + 0.35 * U(rng) : 0.12 + 0.18 * U(rng)); }
        if (t >= nextPitch) { f0T = 95 + 95 * U(rng); nextPitch = t + 0.08 + 0.2 * U(rng); }
        const double a = 1.0 / (0.03 * FS);
        g += (gT - g) * a; f0 += (f0T - f0) * a; F1 += (F1T - F1) * a; F2 += (F2T - F2) * a;
        std::complex<double> acc(0, 0);
        for (int h = 1; h <= H; ++h) {
            const double f = f0 * h; ph[h - 1] += 2 * M_PI * f / FS;
            if (f > txHi + 50) continue;
            const double r1 = 1.0 / (1.0 + std::pow((f - F1) / 180.0, 2)), r2 = 0.6 / (1.0 + std::pow((f - F2) / 250.0, 2));
            double amp = (0.25 + r1 + r2) / std::sqrt((double)h);
            amp *= std::min(1.0, std::max(0.0, (f - txLo + 50) / 100.0)) * std::min(1.0, std::max(0.0, (txHi + 50 - f) / 100.0));
            if (amp > 0) acc += amp * std::polar(1.0, ph[h - 1]);
        }
        z[i] = g * acc;
    }
    double p = 0; for (auto& v : z) p += std::norm(v); p /= (double)n;
    for (auto& v : z) v /= std::sqrt(p);
    return z;
}
/** The voice FC above the IQ centre (LSB: mirrored, FC below) in white noise at `snrDb` (voice over noise in 2.4 kHz). */
static std::vector<cf32> iqOf(const std::vector<std::complex<double>>& z, double snrDb, unsigned seed, bool silent = false, bool lsb = false) {
    std::mt19937 rng(seed); std::normal_distribution<double> N(0, 1);
    const double nr = std::sqrt(std::pow(10.0, -snrDb / 10.0) * FS / 2400.0 / 2.0);
    std::vector<cf32> o(z.size());
    for (size_t i = 0; i < z.size(); ++i) {
        const std::complex<double> v = silent ? std::complex<double>(0, 0) : (lsb ? std::conj(z[i]) * std::polar(1.0, -2 * M_PI * FC * i / FS) : z[i] * std::polar(1.0, 2 * M_PI * FC * i / FS));
        o[i] = cf32((float)(v.real() + nr * N(rng)), (float)(v.imag() + nr * N(rng)));
    }
    return o;
}
struct Run { std::vector<float> y; std::vector<float> hi; };
/** open < 0: never call setAutoPassbandOpen (the pipeline as it was). */
static Run run(const std::vector<cf32>& iq, M mode, double bw, bool autoOn, double open) {
    Run r;
    RxPipeline::Callbacks cb; cb.ctx = &r;
    cb.audio = [](void* c, const float* pcm, int frames, int ch, int) {
        auto* rr = (Run*)c; for (int i = 0; i < frames * ch; ++i) rr->y.push_back(pcm[i]); };
    RxPipeline p; p.setMeasureThread(false);
    p.start(FS, 1024, 20.0, 48000, cb);
    p.setAmAutoBandwidth(autoOn);
    if (open >= 0) p.setAutoPassbandOpen(open);
    p.setTune(mode == M::SSB_LSB ? -FC : FC, mode, bw);
    const int blk = 480;
    for (size_t i = 0; i + blk <= iq.size(); i += blk) {
        p.feed(iq.data() + i, blk);
        const auto s = p.autoPassbandStatus();
        r.hi.push_back(s.cut || s.hiHz > 0 ? s.hiHz : (float)bw);
    }
    p.stop();
    return r;
}
static double frac(const std::vector<float>& v, double from, bool (*pred)(float)) {
    int n = 0, k = 0; for (size_t i = (size_t)(from * 100); i < v.size(); ++i) { ++k; n += pred(v[i]); } return k ? (double)n / k : 0; }

int main() {
    std::printf("── where SSB AUTO may open (vibebands::ssbAutoMayOpen, the server's band plan) ──\n");
    {
        using vibebands::ssbAutoMayOpen;
        struct C { double hz; int region; bool open; const char* what; };
        const C cs[] = {
            { 6190e3, 1, true,  "6190 kHz — 49 m broadcast (the pirate)" },  { 5900e3, 1, true, "5900 kHz — 49 m's bottom edge" },
            { 6200e3, 1, true,  "6200 kHz — 49 m's top edge" },             { 6215e3, 1, false, "6215 kHz — maritime mobile (6200–6525), just above 49 m" },
            { 6300e3, 1, false, "6300 kHz — the stretch above 49 m (maritime in the ITU table): capped" },
            { 7300e3, 1, true,  "7300 kHz — 41 m broadcast (R1)" },          { 7250e3, 2, false, "7250 kHz in Region 2 — 40 m amateur there" },
            { 3950e3, 1, true,  "3950 kHz — 75 m broadcast (R1)" },          { 3950e3, 2, false, "3950 kHz in Region 2 — 80 m amateur there" },
            { 9500e3, 1, true,  "9500 kHz — 31 m broadcast" },               { 1215e3, 1, true, "1215 kHz — medium wave" },
            { 198e3,  1, true,  "198 kHz — long wave" },                    { 4800e3, 1, true, "4800 kHz — 60 m tropical broadcast" },
            { 7100e3, 1, false, "7100 kHz — 40 m amateur" },                { 14200e3, 1, false, "14200 kHz — 20 m amateur" },
            { 5398.5e3, 1, false, "5398.5 kHz — 60 m amateur" },            { 3700e3, 1, false, "3700 kHz — 80 m amateur" },
            { 5450e3, 1, false, "5450 kHz — RAF VOLMET (aeronautical)" },  { 5505e3, 1, false, "5505 kHz — Shannon VOLMET (aeronautical)" },
            { 8977e3, 1, false, "8977 kHz — HFDL (aeronautical)" },          { 8291e3, 1, false, "8291 kHz — maritime HF voice" },
            { 518e3,  1, false, "518 kHz — NAVTEX (utility)" },              { 7646e3, 1, false, "7646 kHz — DWD RTTY (utility)" },
            { 27155e3, 1, false, "27155 kHz — CB" },                         { 50e6, 1, false, "50 MHz — 6 m (and nothing ≥ 30 MHz opens)" },
            { 100e6, 1, false, "100 MHz — FM broadcast, but ≥ 30 MHz: never" },
        };
        bool all = true;
        for (const auto& c : cs) {
            const bool got = ssbAutoMayOpen(c.hz, c.region);
            if (got != c.open) { all = false; std::printf("      wrong: %s → %s\n", c.what, got ? "open" : "capped"); }
        }
        std::printf("   %zu frequencies checked\n", sizeof cs / sizeof cs[0]);
        ok(all, "broadcast bands open; amateur, aero, marine, utility, CB, the gap above 49 m and ≥ 30 MHz capped; R2's overlaps capped");
    }

    std::printf("── the ceiling through the real pipeline: USB, listener top 2.7 kHz, AUTO on, opened to 4.5 kHz ──\n");
    const auto wide = voice(40, 5, 100, 4200), narrow = voice(40, 6, 300, 2700);
    {
        const Run cap = run(iqOf(wide, 25, 1), M::SSB_USB, 2700, true, 0), open = run(iqOf(wide, 25, 1), M::SSB_USB, 2700, true, 4500);
        const double up = frac(open.hi, 8, [](float h) { return h >= 4000.0f; });
        float early = 0; for (size_t i = 0; i < 250 && i < open.hi.size(); ++i) early = std::max(early, open.hi[i]);
        float capMax = 0; for (float h : cap.hi) capMax = std::max(capMax, h);
        std::printf("   wide voice 100–4200 Hz, S/N 25: top ≥ 4 kHz %.0f %% of the time (capped: never above %.0f Hz); first 2.5 s at most %.0f Hz\n",
                    up * 100, capMax, early);
        ok(up >= 0.8, "a wide voice in a broadcast band: AUTO opens to its top (≥ 4 kHz ≥ 80 % of the time)");
        ok(capMax <= 2700.5f, "capped (open 0): never past the listener's 2.7 kHz, as before");
        ok(early <= 2700.5f, "before its evidence (3 s) AUTO sits at the listener's top, not the open ceiling");
    }
    {
        const Run open = run(iqOf(narrow, 25, 2), M::SSB_USB, 2700, true, 4500);
        const double over = frac(open.hi, 8, [](float h) { return h > 3200.0f; });
        std::printf("   a 300–2700 Hz voice, opened: top over 3.2 kHz %.0f %% of the time\n", over * 100);
        ok(over <= 0.15, "a normal-width voice, opened: stays near its own top (over 3.2 kHz ≤ 15 % of the time)");
    }
    {
        const Run open = run(iqOf(wide, 0, 3, true), M::SSB_USB, 2700, true, 4500);
        float mx = 0; for (float h : open.hi) mx = std::max(mx, h);
        std::printf("   noise only, opened: top at most %.0f Hz\n", mx);
        ok(mx <= 2700.5f, "noise only, opened: never past the listener's top");
    }
    {
        const Run open = run(iqOf(wide, 25, 4, false, true), M::SSB_LSB, 2700, true, 4500);
        ok(frac(open.hi, 8, [](float h) { return h >= 4000.0f; }) >= 0.8, "LSB opens the same way");
    }

    std::printf("── nothing changes where it is not open ──\n");
    {
        const auto iq = iqOf(wide, 15, 9);
        const Run ref = run(iq, M::SSB_USB, 2700, true, -1);
        auto same = [&](const Run& r) { return r.y.size() == ref.y.size() && std::memcmp(r.y.data(), ref.y.data(), r.y.size() * sizeof(float)) == 0; };
        ok(same(run(iq, M::SSB_USB, 2700, true, 0)), "open 0 (amateur, aero, marine, utility): the audio bit for bit the pipeline without it");
        ok(same(run(iq, M::SSB_USB, 2700, true, 2700)), "open no wider than the listener: bit for bit");
        const Run offRef = run(iq, M::SSB_USB, 2700, false, -1);
        const Run offOpen = run(iq, M::SSB_USB, 2700, false, 4500);
        ok(offOpen.y.size() == offRef.y.size() && std::memcmp(offOpen.y.data(), offRef.y.data(), offRef.y.size() * sizeof(float)) == 0,
           "AUTO off in a broadcast band: bit for bit (the chain is the listener's)");
        const Run cwRef = run(iq, M::CW, 1200, true, -1), cwOpen = run(iq, M::CW, 1200, true, 4500);
        ok(cwOpen.y.size() == cwRef.y.size() && std::memcmp(cwOpen.y.data(), cwRef.y.data(), cwRef.y.size() * sizeof(float)) == 0,
           "CW: never opened (bit for bit)");
    }
    {
        const Run own = run(iqOf(wide, 25, 7), M::SSB_USB, 5000, true, 4500);
        float mx = 0; for (float h : own.hi) mx = std::max(mx, h);
        std::printf("   listener's own top 5 kHz, opened to 4.5 kHz: top up to %.0f Hz\n", mx);
        ok(mx >= 4500.0f && mx <= 5000.5f, "the listener's own wider top wins (their 5 kHz is the ceiling)");
    }
    std::printf("\n%d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
