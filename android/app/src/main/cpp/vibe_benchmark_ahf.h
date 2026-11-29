// VibeSDR — the benchmark's AIRSPY HF+ SAMPLE PATH row, "ahf_iq_1475" (b100, 2026-11-29).
//
// ★★★ WHY. An HF+ on firmware R6 runs at 1475 or 1024 kS/s, chosen from the saved benchmark (vibe_airspyhf_fw.h
//     benchFromJson). The demod rows measure vibe-dsp and its workers — but the HF+'s own sample thread, vibe-ahf-iq, is a
//     SEPARATE thread: libairspyhf's consumer, which runs convert_samples on every USB buffer (int16 -> float, the IQ
//     balancer on a Zero-IF rate, the fine-tuning rotator) and then hands the buffer to the shim. No other row measures
//     it. On the owner's Samsung XCover (Cortex-A53 @ 1.59 GHz, R6.0.0-CD, 1475 kS/s, 2026-11-29) top -H showed it at 53 %
//     of a core while the demod rows projected 15 % — so the projection could pick 1475 on a host that cannot carry it.
// ★★★ THE LIBRARY'S OWN CODE, NOT A COPY. The row calls the vendored airspyhf.c's bench hook (airspyhf_bench_create /
//     _convert), which is convert_samples itself, compiled for this platform: the balancer's compile-time settings
//     (iqbalancer.h — light on 32-bit ARM) and the override AirspyHfSource applies (vibe::ahffw::balancerOverride — light
//     on 64-bit ARM Linux) are both the radio path's. Then the shim's own step on that thread: one copy of the buffer into
//     the IQ queue (enqueueIqFloat's memcpy).
// ★★ THE WORST CASE A RADIO RUNS: a Zero-IF rate (the balancer on — Low-IF rates skip it) with the rotator turning (on a
//    Zero-IF rate the 5 kHz IF shift makes freq_shift nonzero at every dial), on band noise loud enough that every FFT
//    block passes the balancer's power gate. A Low-IF pass (balancer off) is measured too, as a second figure in
//    `threads`, so a log can say which of the two a radio was paying for.
// ★ Short and bounded: ~3 s of signal at 1475 kS/s (a fraction of that in wall time on anything that can carry it), from
//   a 64-buffer loop of synthetic IQ — 512 KB of int16 in, 1 MB of float queue, nothing else.
#pragma once
#if defined(VIBE_AIRSPYHF_HAS_FD)
#include "airspyhf.h"
#endif
#include "vibe_airspyhf_fw.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

namespace vibe {
namespace benchahf {

#if defined(AIRSPYHF_HAS_VIBE_BENCH_HOOK)
constexpr bool kHaveRow = true;
#else
constexpr bool kHaveRow = false;
#endif

constexpr uint32_t kRate = 1475000;   // ★ R6's widest — the rate the verdict is about
constexpr int kBuf = 2048;            // ★ libairspyhf's SAMPLES_TO_TRANSFER: one USB buffer
constexpr int kLoopBufs = 64;         // ★ = its RAW_BUFFER_COUNT; the synthetic loop and the queue copy's ring

struct Figures {
    double zeroIfPct = -1;   ///< % of one core: Zero-IF (balancer + rotator) — the row's figure
    double lowIfPct = -1;    ///< % of one core: Low-IF (rotator only)
    double sigSecs = 0;      ///< signal measured in the Zero-IF pass
    int ms = 0;              ///< wall time of both passes
};

inline double threadCpuSecs() { timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec / 1e9; }
inline double wallSecs() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

/** HF band noise and a few carriers, int16 pairs in the radio's wire order (Q, I). ~-30 dBFS of noise: every 4096-sample
 *  FFT block is far above the balancer's MinimumPower gate (0.01 of summed power), as a real antenna is. Deterministic. */
inline std::vector<int16_t> synthIq() {
    std::vector<int16_t> v((size_t)kBuf * kLoopBufs * 2);
    uint32_t s = 0x2545F491u;
    auto rnd = [&]() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (int)(s & 0xffff) - 32768; };
    const double f[3] = { 0.0371, -0.1213, 0.2602 };   // cycles per sample: carriers across the span
    const double a[3] = { 3000, 1200, 500 };
    for (int n = 0; n < kBuf * kLoopBufs; ++n) {
        double i = 0, q = 0;
        for (int k = 0; k < 4; ++k) { i += rnd(); q += rnd(); }   // ~Gaussian: the sum of four uniforms, rms ~37 800
        i *= 0.03; q *= 0.03;                                     // -> rms ~1 100 counts
        for (int k = 0; k < 3; ++k) {
            const double ph = 2.0 * 3.14159265358979 * f[k] * n;
            i += a[k] * std::cos(ph); q += a[k] * 1.02 * std::sin(ph + 0.01);   // a small imbalance, as the radio has
        }
        auto c = [](double x) { return (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x); };
        v[(size_t)n * 2] = c(q);       // airspyhf_complex_int16_t: im first
        v[(size_t)n * 2 + 1] = c(i);
    }
    return v;
}

#if defined(AIRSPYHF_HAS_VIBE_BENCH_HOOK)
/** One pass: `seconds` of signal through the library's convert_samples and the queue copy, timed on this thread's CPU.
 *  Returns % of one core in real time; -1 if the hook could not make its state. */
inline double runPass(const std::vector<int16_t>& iq, bool zeroIf, double seconds, double* sigOut = nullptr) {
    // ★ freq_shift as airspyhf_set_freq leaves it: Zero-IF = the dial + 5 kHz IF shift rounded to 1 kHz, minus that — about
    //   -5 kHz on any dial (7.0743 MHz: -4700); Low-IF = the sub-kHz remainder (+300). Nonzero either way: the rotator runs.
    airspyhf_device_t* d = airspyhf_bench_create(kRate, zeroIf ? 1 : 0, zeroIf ? -4700 : 300);
    if (!d) return -1;
    const ahffw::BalancerCfg bc = ahffw::balancerOverride();
    if (bc.apply) airspyhf_iq_balancer_configure(d, bc.buffersToSkip, bc.fftIntegration, bc.fftOverlap, bc.corrIntegration);
    std::vector<airspyhf_complex_float_t> out(kBuf);
    std::vector<float> queue((size_t)kBuf * 2 * kLoopBufs);   // ★ the shim's IQ queue, as a ring
    volatile float sink = 0;
    auto one = [&](long b) {
        const int k = (int)(b % kLoopBufs);
        airspyhf_bench_convert(d, iq.data() + (size_t)k * kBuf * 2, out.data(), kBuf);
        std::memcpy(queue.data() + (size_t)k * kBuf * 2, out.data(), sizeof(float) * 2 * kBuf);
    };
    // Warm up: the balancer skips its first buffers after a reset (BuffersToSkipOnReset) and faults its buffers in.
    const long warm = (long)(0.25 * kRate / kBuf);
    for (long b = 0; b < warm; ++b) one(b);
    const long bufs = std::max(1L, (long)(seconds * kRate / kBuf));
    const double c0 = threadCpuSecs();
    for (long b = 0; b < bufs; ++b) one(warm + b);
    const double used = threadCpuSecs() - c0;
    sink = sink + queue[(size_t)(bufs % kLoopBufs) * kBuf];
    (void)sink;
    airspyhf_bench_destroy(d);
    const double sig = (double)bufs * kBuf / kRate;
    if (sigOut) *sigOut = sig;
    return 100.0 * used / sig;
}
#endif

/** ★ Both passes: Zero-IF for `seconds` (the row), Low-IF for a third of it. All -1 on a build without the vendored
 *  library (the iOS lib, a desktop linking Homebrew's stock libairspyhf). */
inline Figures measure(double seconds = 3.0) {
    Figures f;
#if defined(AIRSPYHF_HAS_VIBE_BENCH_HOOK)
    const double w0 = wallSecs();
    const std::vector<int16_t> iq = synthIq();
    f.zeroIfPct = runPass(iq, true, seconds, &f.sigSecs);
    f.lowIfPct = runPass(iq, false, std::max(0.5, seconds / 3.0));
    f.ms = (int)(1000.0 * (wallSecs() - w0));
#else
    (void)seconds;
#endif
    return f;
}

}  // namespace benchahf
}  // namespace vibe
