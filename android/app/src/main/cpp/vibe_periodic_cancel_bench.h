// vibe_periodic_cancel_bench.h — what the OTH-radar canceller (vibe_periodic_cancel.h) costs on THIS box: one synthetic
// scene and one measurement, shared by the benchmark's "dec_airm" row, the server's own once-at-idle probe (no benchmark
// yet) and tools/radar-bench/radar_cpu. Silent; no files.
//
// THE FIGURE: % of one core for a CENTRED canceller REMOVING a radar at a FRACTIONAL period (39.95 Hz at 12 kS/s — the
// dearest case a decoder's tap meets), counted only while it is engaged. Standing by costs a small fraction of that.
#pragma once
#include "vibe_periodic_cancel.h"

#include <chrono>
#include <cmath>
#include <complex>
#include <ctime>
#include <random>
#include <vector>

namespace vibe {
namespace pcbench {

/** A decoder tap's worth: fax-like FM 1500–2300 Hz + noise, and (radar) a 9 ms chirp −2.8…+2.8 kHz every `P` samples with
 *  a constant phase advance — the Boston shape. */
inline std::vector<std::complex<float>> scene(double rate, double P, bool radar, double secs, unsigned seed = 5) {
    const size_t N = (size_t)(rate * secs);
    std::vector<std::complex<float>> x(N);
    std::mt19937 rng(seed); std::normal_distribution<double> g(0, 1);
    double tin = 0, k = 0, fph = 0;
    for (size_t n = 0; n < N; ++n) {
        std::complex<float> r(0, 0);
        const double tau = tin / rate;
        if (radar && tau < 0.009) {
            const double ph = 2 * M_PI * (-2800 * tau + 0.5 * 5600 / 0.009 * tau * tau) - 0.373 * k;
            const double a = 0.4 * std::sin(M_PI * tau / 0.009);
            r = std::complex<float>((float)(a * std::cos(ph)), (float)(a * std::sin(ph)));
        }
        tin += 1; if (tin >= P) { tin -= P; k++; }
        fph += 2 * M_PI * (1900 + 400 * std::sin((double)n * 0.0007)) / rate;
        x[n] = r + std::complex<float>((float)(0.1 * std::cos(fph)), (float)(0.1 * std::sin(fph)))
                 + std::complex<float>((float)(0.02 * g(rng)), (float)(0.02 * g(rng)));
    }
    return x;
}
inline double threadCpu() { timespec t{}; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return (double)t.tv_sec + (double)t.tv_nsec * 1e-9; }

/** The canceller's % of one core on `x` at `rate` in 20 ms blocks: while ENGAGED (active) and over the whole run. */
struct Cost { double activePct = -1, wholePct = 0; bool engaged = false; };
inline Cost measure(const std::vector<std::complex<float>>& in, double rate, bool centred) {
    Cost c;
    PeriodicCanceller pc; pc.setCentred(centred); pc.setEnabled(true); pc.signalBandUsb(0);   // the fax on a USB dial at DC
    std::vector<std::complex<float>> y = in;
    const int B = (int)(rate / 50);
    double all = 0, act = 0; size_t actN = 0;
    for (size_t i = 0; i < y.size(); i += (size_t)B) {
        const int n = (int)std::min<size_t>((size_t)B, y.size() - i);
        const double t0 = threadCpu(); pc.process(y.data() + i, n, rate); const double d = threadCpu() - t0;
        all += d;
        if (pc.engaged()) { act += d; actN += (size_t)n; c.engaged = true; }
    }
    c.wholePct = 100.0 * all / ((double)y.size() / rate);
    if (actN) c.activePct = 100.0 * act / ((double)actN / rate);
    return c;
}
/** THE figure (the benchmark row, the probe): centred, removing a 39.95 Hz radar on a 12 kS/s tap, 20 s of it. */
inline double activePct() {
    const double rate = 12000.0;
    const Cost c = measure(scene(rate, rate / 39.95, true, 20.0), rate, true);
    return c.activePct;
}

} // namespace pcbench
} // namespace vibe
