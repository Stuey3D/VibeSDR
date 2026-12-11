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
    // 7. ★★★ THE CHANNEL SNR ON A CROWDED BAND (sig.snr). A tone in a USB passband at a known S/N in 2.7 kHz, and the band
    //    either side packed with 300 Hz-wide signals every 2 kHz out to ±50 kHz. The waterfall-window estimate (the
    //    server's chanSnrDb, emulated: 1 kHz bins, 4 dB-averaged rows, the 10th percentile of ±50 kHz, +4.5 dB) has no gaps
    //    left at 1 kHz and reads low; the meter's floor finds them at 100 Hz and must land within 1 dB of the truth.
    {
        const double fs = 256000, want = 15.0, B = 2700.0;
        std::mt19937 rng(11); std::normal_distribution<float> g(0.0f, 1.0f);
        std::uniform_real_distribution<double> u(0.0, 2.0 * M_PI);
        const double n0 = 1.0 / fs;
        const double a = std::sqrt(n0 * B * std::pow(10.0, want / 10.0));
        std::vector<cf32> rot, ph;   // the crowd: each 300 Hz wide (tones every 25 Hz), 25 dB over N0 per 100 Hz
        for (double c = -50000; c <= 50000; c += 2000) {
            if (c > -4000 && c < 6000) continue;   // the channel [0, 2.7 kHz] and a little either side stay clear
            for (double f = c - 150; f <= c + 150; f += 25) {
                const double pt = n0 * 100.0 * std::pow(10.0, 2.5) * 25.0 / 100.0;
                rot.push_back(cf32((float)std::cos(2 * M_PI * f / fs), (float)std::sin(2 * M_PI * f / fs)));
                const double p0 = u(rng); ph.push_back(cf32((float)(std::sqrt(pt) * std::cos(p0)), (float)(std::sqrt(pt) * std::sin(p0))));
            }
        }
        SnrPeakMeter m; m.setup(fs, 0.0, B, 0.45 * fs);
        const int NW = 256;   // the waterfall: 1 kHz bins
        ComplexFFT wf(NW); std::vector<cf32> wi(NW), wo(NW); std::vector<float> row(NW, 0.0f), win(NW);
        for (int i = 0; i < NW; ++i) win[(size_t)i] = (float)(0.5 - 0.5 * std::cos(2 * M_PI * i / NW));
        int rows = 0; float oldFloor = NAN; std::vector<double> oldR, newR;
        const double w = 2.0 * M_PI * 1234.5 / fs; double phs = 0.0;
        const int B0 = 4096; std::vector<cf32> x(B0);
        for (long t = 0; t < (long)(8 * fs); t += B0) {
            for (int i = 0; i < B0; ++i) {
                cf32 v{g(rng) * 0.70710678f, g(rng) * 0.70710678f};
                v += cf32((float)(a * std::cos(phs)), (float)(a * std::sin(phs))); phs += w;
                for (size_t j = 0; j < rot.size(); ++j) { v += ph[j]; ph[j] *= rot[j]; }
                x[(size_t)i] = v;
            }
            m.feed(x.data(), B0);
            for (int o = 0; o + NW <= B0; o += NW * 4) {   // one waterfall frame in four, like a 20 fps engine row
                for (int i = 0; i < NW; ++i) wi[(size_t)i] = x[(size_t)(o + i)] * win[(size_t)i];
                wf.forward(wi.data(), wo.data());
                for (int i = 0; i < NW; ++i) row[(size_t)i] += 10.0f * std::log10(std::norm(wo[(size_t)((i + NW / 2) % NW)]) + 1e-30f);
                if (++rows < 4) continue;
                std::vector<float> db(NW); for (int i = 0; i < NW; ++i) { db[(size_t)i] = row[(size_t)i] / 4.0f; row[(size_t)i] = 0.0f; }
                rows = 0;
                const double bin = fs / NW; const int cb = NW / 2 + (int)std::lround(1350.0 / bin), hw = std::max(1, (int)(B / 2 / bin));
                double lin = 0; for (int k = -hw; k <= hw; ++k) lin += std::pow(10.0, db[(size_t)(cb + k)] / 10.0);
                std::vector<float> ws; const int wb = std::max(hw * 8, (int)std::lround(50e3 / bin));
                for (int k = cb - wb; k <= cb + wb; ++k) if ((k < cb - hw || k > cb + hw) && k >= 0 && k < NW) ws.push_back(db[(size_t)k]);
                std::nth_element(ws.begin(), ws.begin() + ws.size() / 10, ws.end());
                const float fNow = ws[ws.size() / 10];
                oldFloor = std::isfinite(oldFloor) ? std::min(fNow, oldFloor + 0.05f) : fNow;
                const double r = lin / ((2 * hw + 1) * std::pow(10.0, (oldFloor + 4.5) / 10.0));
                if ((double)t / fs > 2.0) oldR.push_back(std::max(0.0, 10.0 * std::log10(r)));
            }
            if ((double)t / fs > 2.0 && std::isfinite(m.chanSnrDb())) newR.push_back(m.chanSnrDb());
        }
        std::sort(oldR.begin(), oldR.end()); std::sort(newR.begin(), newR.end());
        const double o = oldR[oldR.size() / 2], nw = newR[newR.size() / 2];
        // the truth in the old field's own terms is (S+N)/N = 16.1 dB; the new one reports S/N = 15
        check(o < want - 3.0, "crowded band: the waterfall-window estimate reads LOW", o, want);
        check(std::fabs(nw - want) <= 1.0, "crowded band: the meter's channel SNR (S/N in 2.7 kHz)", nw, want);
    }
    // 8. the channel SNR on a clean band, three levels (tone over white noise, S/N in the 2.7 kHz passband)
    for (double want : {6.0, 20.0, 40.0}) {
        SnrPeakMeter m; m.setup(48000, 0.0, 2700.0, 0.45 * 48000);
        std::mt19937 rng(5); std::normal_distribution<float> g(0.0f, 1.0f);
        const double a = std::sqrt(1.0 / 48000 * 2700.0 * std::pow(10.0, want / 10.0)), w = 2 * M_PI * 777.7 / 48000;
        std::vector<cf32> x(4096); std::vector<double> r; double phs = 0;
        for (long t = 0; t < 8 * 48000; t += 4096) {
            for (auto& v : x) { v = cf32(g(rng) * 0.70710678f, g(rng) * 0.70710678f) + cf32((float)(a * std::cos(phs)), (float)(a * std::sin(phs))); phs += w; }
            m.feed(x.data(), 4096);
            if (t > 2 * 48000 && std::isfinite(m.chanSnrDb())) r.push_back(m.chanSnrDb());
        }
        std::sort(r.begin(), r.end());
        char t[96]; std::snprintf(t, sizeof t, "clean band: channel SNR %g dB (S/N in 2.7 kHz)", want);
        check(std::fabs(r[r.size() / 2] - want) <= 1.0, t, r[r.size() / 2], want);
    }
    // 10. ★ 12-11 the WFM resolution (kWfmRbwHz, guard kWfmGuardX × 200 kHz — the RF comparison in test-wfm-chan-snr):
    //     a 180 kHz-wide noise-like channel at a known C/N in 200 kHz, at two capture rates. The figure must not depend on
    //     the rate (the decimation, the FFT size it forced) — nothing about a waterfall reaches it.
    {
        double got[2]; int gi = 0;
        for (double fs : {1.2e6, 2.4e6}) {
            const double want = 20.0, B = 200000.0;
            SnrPeakMeter m; m.setup(fs, -B / 2, B / 2, 0.45 * fs, SnrPeakMeter::kWfmRbwHz, SnrPeakMeter::kWfmGuardX * B);
            std::mt19937 rng(23); std::normal_distribution<float> g(0.0f, 1.0f); std::uniform_real_distribution<double> u(0.0, 2 * M_PI);
            // the channel: tones every 1 kHz across ±90 kHz, together C/N `want` over N0 · 200 kHz (N0 = 1/fs)
            std::vector<cf32> rot, ph;
            const double pt = 1.0 / fs * B * std::pow(10.0, want / 10.0) / 181.0;
            for (double f = -90000; f <= 90000; f += 1000) {
                rot.push_back(cf32((float)std::cos(2 * M_PI * f / fs), (float)std::sin(2 * M_PI * f / fs)));
                const double p0 = u(rng); ph.push_back(cf32((float)(std::sqrt(pt) * std::cos(p0)), (float)(std::sqrt(pt) * std::sin(p0))));
            }
            std::vector<cf32> x(8192); std::vector<double> r;
            for (long t = 0; t < (long)(4 * fs); t += 8192) {
                for (auto& v : x) {
                    v = cf32(g(rng) * 0.70710678f, g(rng) * 0.70710678f);
                    for (size_t j = 0; j < rot.size(); ++j) { v += ph[j]; ph[j] *= rot[j]; }
                }
                m.feed(x.data(), 8192);
                if (t > 2 * fs && std::isfinite(m.chanSnrDb())) r.push_back(m.chanSnrDb());
            }
            std::sort(r.begin(), r.end());
            got[gi++] = r.empty() ? NAN : r[r.size() / 2];
            char t[96]; std::snprintf(t, sizeof t, "WFM resolution, %.1f MS/s: channel SNR (C/N in 200 kHz)", fs / 1e6);
            check(std::fabs(got[gi - 1] - want) <= 1.0, t, got[gi - 1], want);
            std::printf("       (rate %.0f Hz, N %d, ENBW %.0f Hz, usable ±%.0f Hz, %d half-bands)\n", m.rateHz(), m.fftN(), m.enbwHz(), m.usableHz(), m.stages());
        }
        check(std::fabs(got[0] - got[1]) <= 1.0, "WFM resolution: 1.2 vs 2.4 MS/s within 1 dB", std::fabs(got[0] - got[1]), 1.0);
    }
    // 9. CPU: what it costs per second of input (this machine), at a capture rate and a slice rate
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
    {   // ★ 12-11 the same at WFM resolution (not wired — the comparison's cost)
        const double fs = 2.4e6;
        SnrPeakMeter m; m.setup(fs, -100000, 100000, 0.45 * fs, SnrPeakMeter::kWfmRbwHz, SnrPeakMeter::kWfmGuardX * 200000);
        std::vector<cf32> x(8192); std::mt19937 rng(3); std::normal_distribution<float> g(0.0f, 1.0f);
        for (auto& v : x) v = cf32(g(rng), g(rng));
        const auto t0 = std::chrono::steady_clock::now();
        for (long t = 0; t < (long)(20.0 * fs); t += (long)x.size()) m.feed(x.data(), (int)x.size());
        const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 20.0;
        std::printf("  cost %-10.0f Hz input, WFM resolution: %.0f us per second of input (%.3f %% of one core)\n", fs, us, us / 1e4);
    }
    std::printf(failures ? "\n%d FAILED\n" : "\nall passed\n", failures);
    return failures ? 1 : 0;
}
