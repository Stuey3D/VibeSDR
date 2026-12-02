// SnrPeakMeter — host tests (b101, the meter's display SNR: peak over floor at a fixed 100 Hz RBW).
//
// ★★★ THE ASSERTION THAT EARNS ITS KEEP: a tone A over white noise of density N0 must read 10·log10(A² / (N0 · 100 Hz))
//     — the textbook carrier-to-noise in 100 Hz — whatever the input rate, the decimation, the FFT size the rate forced,
//     the tone's place between two bins, and whether the passband around it is full of modulation. That is what makes
//     the figure zoom- and radio-independent; anything else would be a new number that moves with the receiver.
#include "vibedsp.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

using namespace vibedsp;

static int failures = 0;
static void check(bool ok, const char* what, double got = 0, double want = 0) {
    if (ok) { std::printf("  ok   %-62s (got %.2f, want %.2f)\n", what, got, want); return; }
    std::printf("  FAIL %-62s (got %.2f, want %.2f)\n", what, got, want);
    ++failures;
}

struct Sig {
    double fs = 48000, toneHz = 0, snr100 = 40;   // the tone's C/N in 100 Hz
    bool tone = true;
    double modDb = -999;                           // band-limited "modulation" filling ±modHz, dB over N0·100 per 100 Hz
    double modHz = 4500;
};

/** Feed `secs` of the signal to a meter set for [lo, hi] (flat ±flatFrac·fs); the median of its readings after 2 s. */
static double run(const Sig& s, double lo, double hi, double flatFrac, double secs, unsigned seed = 1, SnrPeakMeter* keep = nullptr) {
    SnrPeakMeter local; SnrPeakMeter& m = keep ? *keep : local;
    m.setup(s.fs, lo, hi, flatFrac * s.fs);
    std::mt19937 rng(seed);
    std::normal_distribution<float> g(0.0f, 1.0f);
    const double n0 = 1.0 / s.fs;                         // complex noise E|n|² = 1 → density 1/fs per Hz
    const double a = std::sqrt(n0 * 100.0 * std::pow(10.0, s.snr100 / 10.0));
    const float sc = (float)std::sqrt(0.5);
    // modulation: tones every 37 Hz across ±modHz, random phases, together modDb over N0·100 in every 100 Hz
    std::vector<cf32> rot, ph0;
    if (s.modDb > -900) {
        const double pt = n0 * 100.0 * std::pow(10.0, s.modDb / 10.0) * 37.0 / 100.0;
        std::uniform_real_distribution<double> u(0.0, 2.0 * M_PI);
        for (double f = -s.modHz; f <= s.modHz; f += 37.0) {
            if (std::fabs(f) < 30.0) continue;
            rot.push_back(cf32((float)std::cos(2.0 * M_PI * f / s.fs), (float)std::sin(2.0 * M_PI * f / s.fs)));
            const double p0 = u(rng);
            ph0.push_back(cf32((float)(std::sqrt(pt) * std::cos(p0)), (float)(std::sqrt(pt) * std::sin(p0))));
        }
    }
    const int B = 4096;
    std::vector<cf32> x(B);
    std::vector<double> rd;
    double ph = 0.0;
    const double w = 2.0 * M_PI * s.toneHz / s.fs;
    const long total = (long)(secs * s.fs);
    for (long t = 0; t < total; t += B) {
        for (int i = 0; i < B; ++i) {
            cf32 v{g(rng) * sc, g(rng) * sc};
            if (s.tone) { v += cf32((float)(a * std::cos(ph)), (float)(a * std::sin(ph))); ph += w; if (ph > M_PI) ph -= 2.0 * M_PI; }
            for (size_t j = 0; j < rot.size(); ++j) { v += ph0[j]; ph0[j] *= rot[j]; }
            x[(size_t)i] = v;
        }
        m.feed(x.data(), B);
        if ((double)t / s.fs > 2.0 && std::isfinite(m.snrDb())) rd.push_back(m.snrDb());
    }
    if (rd.empty()) return NAN;
    std::sort(rd.begin(), rd.end());
    return rd[rd.size() / 2];
}

int main() {
    std::printf("SnrPeakMeter — a tone over white noise, C/N in 100 Hz\n");
    // 1. per-listener slice rate (no decimation, the channelizer's taper: flat to 0.3), AM ±5 kHz, carrier at DC
    for (double want : {10.0, 20.0, 40.0, 60.0}) {
        Sig s; s.fs = 31250; s.toneHz = 0; s.snr100 = want;
        char t[96]; std::snprintf(t, sizeof t, "slice 31.25 kHz, AM, carrier at DC, %g dB", want);
        const double got = run(s, -5000, 5000, 0.3, 12);
        check(std::fabs(got - want) <= 1.0, t, got, want);
    }
    // 2. a whole capture (direct): 2.4 MS/s, decimated by half-bands; USB with the tone BETWEEN bins
    for (double want : {15.0, 45.0}) {
        Sig s; s.fs = 2.4e6; s.toneHz = 1234.5; s.snr100 = want;
        char t[96]; std::snprintf(t, sizeof t, "capture 2.4 MS/s, USB, tone at +1234.5 Hz, %g dB", want);
        const double got = run(s, 0, 2800, 0.45, 8);
        check(std::fabs(got - want) <= 1.0, t, got, want);
    }
    // 3. rate independence: the same 50 dB carrier at five input rates (different decimation and FFT sizes)
    {
        double lo = 1e9, hi = -1e9;
        for (double fs : {24000.0, 48000.0, 96000.0, 250000.0, 1.024e6}) {
            Sig s; s.fs = fs; s.toneHz = 0; s.snr100 = 50;
            const double got = run(s, -5000, 5000, 0.45, 8);
            lo = std::min(lo, got); hi = std::max(hi, got);
        }
        check(hi - lo <= 1.0, "50 dB carrier at 24k…1.024M input rates: spread ≤ 1 dB", hi - lo, 1.0);
    }
    // 4. AM: the passband FULL of modulation 25 dB over the noise (per 100 Hz) — the guard band must still find the floor
    {
        Sig s; s.fs = 31250; s.toneHz = 0; s.snr100 = 55; s.modDb = 25; s.modHz = 4500;
        const double got = run(s, -5000, 5000, 0.3, 12);
        check(std::fabs(got - 55.0) <= 1.5, "AM 55 dB, sidebands +25 dB filling ±4.5 kHz", got, 55.0);
    }
    // 5. noise only: the strongest noise bin over the floor — small, never a 'signal'
    {
        Sig s; s.fs = 48000; s.tone = false;
        const double got = run(s, 0, 2800, 0.45, 8);
        check(got >= 0.0 && got <= 8.0, "noise only, USB: reads ≤ 8 dB", got, 8.0);
    }
    // 6. the floor's bias correction: the noise MEAN per bin, against the truth (density × ENBW, amplitude² units)
    {
        SnrPeakMeter m;
        Sig s; s.fs = 48000; s.toneHz = 0; s.snr100 = 30;
        run(s, -5000, 5000, 0.45, 10, 7, &m);
        const double truth = 10.0 * std::log10(1.0 / s.fs * m.enbwHz());
        check(std::fabs(m.lastFloorDb() - truth) <= 0.6, "floor = the noise mean per bin (bias corrected)", m.lastFloorDb(), truth);
        std::printf("       (rate %.0f Hz, N %d, ENBW %.1f Hz, usable ±%.0f Hz, %d half-bands)\n",
                    m.rateHz(), m.fftN(), m.enbwHz(), m.usableHz(), m.stages());
    }
    // 7. CPU: what it costs per second of input (this machine), at a capture rate and a slice rate
    for (double fs : {2.4e6, 31250.0}) {
        SnrPeakMeter m; m.setup(fs, -5000, 5000, 0.45 * fs);
        std::vector<cf32> x(8192);
        std::mt19937 rng(3); std::normal_distribution<float> g(0.0f, 1.0f);
        for (auto& v : x) v = cf32(g(rng), g(rng));
        const long total = (long)(20.0 * fs);
        const auto t0 = std::chrono::steady_clock::now();
        for (long t = 0; t < total; t += (long)x.size()) m.feed(x.data(), (int)x.size());
        const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 20.0;
        std::printf("  cost %-10.0f Hz input: %.0f us per second of input (%.3f %% of one core)\n", fs, us, us / 1e4);
    }
    std::printf(failures ? "\n%d FAILED\n" : "\nall passed\n", failures);
    return failures ? 1 : 0;
}
