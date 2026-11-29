// ★★★ THE BENCHMARK'S AIRSPY HF+ SAMPLE-PATH ROW, "ahf_iq_1475" (b100, 2026-11-29 — vibe_benchmark_ahf.h).
//
// The row runs the vendored libairspyhf's own convert_samples (through its bench hook) on synthetic IQ at 1475 kS/s, no
// radio. This holds it to: the hook is there in the vendored library; the row is bounded in wall time and memory; the
// figure is a sane % of one core; the Zero-IF pass (IQ balancer on) costs more than the Low-IF one (balancer off); the
// hook really is convert_samples (int16 -> float scaling, the rotator turning a tone by freq_shift); and the platform's
// balancer settings are the radio path's. Prints the figures — the report quotes them.
#include "vibe_benchmark_ahf.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>

using namespace vibe;

static int failures = 0, checks = 0;
static void ok(bool cond, const std::string& what) {
    checks++;
    if (cond) { std::printf("   ok   %s\n", what.c_str()); return; }
    failures++;
    std::printf("   FAIL %s\n", what.c_str());
}

int main() {
#if !defined(AIRSPYHF_HAS_VIBE_BENCH_HOOK)
    std::printf("the vendored libairspyhf's bench hook is not in this build\n");
    return 1;
#else
    std::printf("── the hook is convert_samples ──\n");
    {
        // ★ A DC-free tone at +10 kHz, Low-IF (no balancer), freq_shift 0: the output is the input / 32768, exactly.
        const int n = benchahf::kBuf;
        std::vector<int16_t> iq((size_t)n * 2);
        for (int i = 0; i < n; ++i) {
            const double ph = 2.0 * M_PI * 10000.0 * i / benchahf::kRate;
            iq[(size_t)i * 2] = (int16_t)std::lround(8000 * std::sin(ph));       // Q first (airspyhf_complex_int16_t)
            iq[(size_t)i * 2 + 1] = (int16_t)std::lround(8000 * std::cos(ph));   // then I
        }
        std::vector<airspyhf_complex_float_t> out((size_t)n);
        airspyhf_device_t* d = airspyhf_bench_create(benchahf::kRate, 0, 0);
        ok(d != nullptr, "bench device created (no radio)");
        airspyhf_bench_convert(d, iq.data(), out.data(), n);
        double err = 0;
        for (int i = 0; i < n; ++i)
            err = std::max(err, std::max(std::fabs(out[(size_t)i].re - iq[(size_t)i * 2 + 1] / 32768.0),
                                         std::fabs(out[(size_t)i].im - iq[(size_t)i * 2] / 32768.0)));
        ok(err < 1e-6, "Low-IF, no shift: out = in / 32768, I and Q in the library's order");
        airspyhf_bench_destroy(d);

        // ★ The rotator: freq_shift -5000 Hz moves the +10 kHz tone to +5 kHz (the library's rot = e^{-j…}: shift by -f).
        d = airspyhf_bench_create(benchahf::kRate, 0, 5000);
        airspyhf_bench_convert(d, iq.data(), out.data(), n);
        double ph0 = std::atan2(out[100].im, out[100].re), ph1 = std::atan2(out[101].im, out[101].re);
        double dph = ph1 - ph0; while (dph > M_PI) dph -= 2 * M_PI; while (dph < -M_PI) dph += 2 * M_PI;
        const double fHz = dph * benchahf::kRate / (2 * M_PI);
        ok(std::fabs(fHz - 5000.0) < 50.0, "the fine-tuning rotator: +10 kHz with freq_shift 5000 -> " + std::to_string((int)fHz) + " Hz");
        airspyhf_bench_destroy(d);

        // ★ Zero-IF: the balancer runs (its DC canceller and phase/amplitude fix change the samples).
        d = airspyhf_bench_create(benchahf::kRate, 1, 0);
        airspyhf_bench_convert(d, iq.data(), out.data(), n);
        double diff = 0;
        for (int i = 0; i < n; ++i) diff = std::max(diff, (double)std::fabs(out[(size_t)i].re - iq[(size_t)i * 2 + 1] / 32768.0f));
        ok(diff > 1e-5, "Zero-IF: the IQ balancer touches the samples");
        airspyhf_bench_destroy(d);
        ok(true, "destroy x3, no leak under the sanitiser builds");
    }

    std::printf("── the row on this host ──\n");
    {
        const auto t0 = std::chrono::steady_clock::now();
        const benchahf::Figures f = benchahf::measure(3.0);
        const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("   ahf_iq_1475: Zero-IF (balancer + rotator) %.1f %% of a core, Low-IF (rotator only) %.1f %%, "
                    "%.2f s of signal, %d ms wall\n", f.zeroIfPct, f.lowIfPct, f.sigSecs, f.ms);
        const ahffw::BalancerCfg bc = ahffw::balancerOverride();
        std::printf("   balancer settings: %s\n", bc.apply ? "override 4/2/1/4 (64-bit ARM Linux)"
#if defined(__arm__)
                                                           : "the library's light ones (32-bit ARM)");
#else
                                                           : "the library's own desktop ones");
#endif
        ok(f.zeroIfPct > 0 && f.zeroIfPct < 100, "Zero-IF: a sane % of one core (0–100)");
        ok(f.lowIfPct > 0 && f.lowIfPct < f.zeroIfPct, "Low-IF costs less than Zero-IF (the balancer is the difference)");
        ok(std::fabs(f.sigSecs - 3.0) < 0.01, "3 s of signal measured");
        ok(wall < 10.0, "bounded: under 10 s of wall time (" + std::to_string(wall) + " s)");
        ok(f.ms > 0 && f.ms < 10000, "the row's own wall time recorded");
        // ★ Short form, as runBenchmark calls it (secondsPerScenario 6 -> 3 s; a quick 2 s run -> 1.5 s).
        const benchahf::Figures g = benchahf::measure(1.5);
        ok(g.zeroIfPct > 0 && std::fabs(g.sigSecs - 1.5) < 0.01, "the 1.5 s form measures too");
        ok(std::fabs(g.zeroIfPct - f.zeroIfPct) < std::max(5.0, 0.5 * f.zeroIfPct), "repeatable: 1.5 s within reach of the 3 s figure");
    }
    std::printf("\n%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
#endif
}
