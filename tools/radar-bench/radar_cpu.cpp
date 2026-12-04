// radar_cpu — the OTH-radar canceller's CPU (android/app/src/main/cpp/vibe_periodic_cancel.h), standalone, silent, no
// arguments, no files: a synthetic tap (fax-like FM + noise, with and without a chirped radar) through the canceller at
// a decoder tap's rates, printing % of ONE core: STANDING BY (no radar) and ACTIVE (engaged), causal and centred, for a
// whole-sample period (40.000 Hz — Boston) and a fractional one (39.950 Hz).
//   build (host):  c++ -std=c++17 -O2 -I android/app/src/main/cpp -I android/app/src/main/cpp/vibedsp tools/radar-bench/radar_cpu.cpp \
//                  android/app/src/main/cpp/vibedsp/fft.cpp pffft.o kiss_fft.o kiss_fftr.o -o radar_cpu
//   armhf (Pi 2):  the same in vibeserver-cross:bookworm-armhf with arm-linux-gnueabihf-g++ -marm -mcpu=cortex-a7 -mfpu=neon-vfpv4
//                  -mfloat-abi=hard -static (tools/radar-bench/build-armhf.sh). Copy to /tmp, run, delete.
#include "vibe_periodic_cancel_bench.h"   // the benchmark's own dec_airm figure too
#include "vibe_wefax_clean.h"             // …and WEFAX's FM tracking filter
#include <cmath>
#include <cstdio>
#include <ctime>
#include <random>
#include <vector>
using cf = std::complex<float>;
static double cpuNow() { timespec t{}; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static std::vector<cf> scene(double rate, double P, bool radar, double secs) {
    const size_t N = (size_t)(rate * secs); std::vector<cf> x(N);
    std::mt19937 rng(5); std::normal_distribution<double> g(0, 1);
    double tin = 0, k = 0, fph = 0;
    for (size_t n = 0; n < N; ++n) {
        cf r(0, 0); const double tau = tin / rate;
        if (radar && tau < 0.009) { const double ph = 2 * M_PI * (-2800 * tau + 0.5 * 5600 / 0.009 * tau * tau) - 0.373 * k; const double a = 0.4 * std::sin(M_PI * tau / 0.009); r = cf((float)(a * std::cos(ph)), (float)(a * std::sin(ph))); }
        tin += 1; if (tin >= P) { tin -= P; k++; }
        fph += 2 * M_PI * (1900 + 400 * std::sin(n * 0.0007)) / rate;
        x[n] = r + cf((float)(0.1 * std::cos(fph)), (float)(0.1 * std::sin(fph))) + cf((float)(0.02 * g(rng)), (float)(0.02 * g(rng)));
    }
    return x;
}
int main() {
    std::printf("radar_cpu — %% of one core per canceller (the tap in 20 ms blocks)\n");
#if VIBE_PC_NEON
    std::printf("SIMD: NEON\n");
#elif VIBE_PC_SSE
    std::printf("SIMD: SSE2\n");
#else
    std::printf("SIMD: scalar\n");
#endif
    const double secs = 60;
    for (double rate : { 12000.0, 24000.0 }) {
        for (double hz : { 40.0, 39.95 }) {
            const double P = rate / hz;
            const auto quiet = scene(rate, P, false, secs), loud = scene(rate, P, true, secs);
            for (int centred = 0; centred < 2; ++centred) {
                double sb = 0, act = 0; size_t actN = 0;
                { vibe::PeriodicCanceller c; c.setCentred(centred); c.setEnabled(true); std::vector<cf> y = quiet; const int B = (int)(rate / 50);
                  const double t0 = cpuNow(); for (size_t i = 0; i < y.size(); i += B) c.process(y.data() + i, (int)std::min<size_t>(B, y.size() - i), rate); sb = cpuNow() - t0; }
                { vibe::PeriodicCanceller c; c.setCentred(centred); c.setEnabled(true); std::vector<cf> y = loud; const int B = (int)(rate / 50);
                  for (size_t i = 0; i < y.size(); i += B) { const int n = (int)std::min<size_t>(B, y.size() - i); const double t0 = cpuNow(); c.process(y.data() + i, n, rate);
                      const double d = cpuNow() - t0; if (c.engaged()) { act += d; actN += (size_t)n; } } }
                std::printf("  %5.0f S/s  %6.3f Hz  %-8s standing by %.4f %%   active %.4f %%%s\n", rate, hz, centred ? "centred" : "causal",
                            100 * sb / secs, actN ? 100 * act / ((double)actN / rate) : 0.0, actN ? "" : " (never engaged!)");
            }
        }
    }
    {   // WEFAX's FM tracking filter on 12 kS/s analytic audio: standing by (a clean chart) and engaged (forced on, a noisy one)
        const double fs = 12000, secs = 60; const size_t N = (size_t)(fs * secs);
        std::vector<cf> z(N); std::mt19937 r(3); std::normal_distribution<float> g(0, 1); double ph = 0;
        for (size_t n = 0; n < N; ++n) { ph += 2 * M_PI * (1900 + 400 * std::sin(n * 0.003)) / fs; z[n] = std::polar(0.25f, (float)ph); }
        auto run = [&](vibe::FmTracker::Mode m, float noise) { std::vector<cf> y = z; for (auto& v : y) v += cf(noise * g(r), noise * g(r));
            vibe::FmTracker t; t.setMode(m); const double t0 = vibe::pcbench::threadCpu();
            for (size_t i = 0; i < y.size(); i += 240) t.process(y.data() + i, (int)std::min<size_t>(240, y.size() - i), fs);
            return 100.0 * (vibe::pcbench::threadCpu() - t0) / secs; };
        std::printf("  WEFAX tracking filter, 12 kS/s: standing by %.4f %%   engaged %.4f %%\n", run(vibe::FmTracker::Auto, 0.0005f), run(vibe::FmTracker::On, 0.1f));
    }
    std::printf("  dec_airm (the benchmark row: centred, removing a 39.95 Hz radar at 12 kS/s): %.4f %% — on below %.1f %%\n",
                vibe::pcbench::activePct(), 1.5);
    return 0;
}
