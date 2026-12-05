// test-programme-snr — ★★★ b102 ProgrammeSnrMeter (vibedsp.h): the AM programme SNR, on synthetic AM.
//
//  1. Programme (band-limited noise, 150–4500 Hz) on a carrier in circular white noise at 0 / 10 / 20 / 30 dB programme
//     SNR (in the same band), the carrier 37 Hz off the dial: the reading within ±1.5 dB.
//  2. A carrier in noise, no programme: reads ≤ −10 dB.  3. No carrier: no reading (NaN).
//  4. Programme-proportional QUADRATURE junk (a skywave path / synchronous network): with the receiver's floor handed in
//     (setFloorHint) the 30 dB station still reads ≥ 26 dB; without it, lower (the cap is what saves it).
//  5. reset(): NaN at once, a reading again 1.5 s later.
//  6. RxPipeline: SAM → a reading; USB → NaN; nrSnrDb = the channel SNR while sProgSnrNr is off (the default).
#include "vibedsp/vibedsp.h"
#include <cmath>
#include <complex>
#include <cstdio>
#include <random>
#include <vector>

using namespace vibedsp;
static int pass = 0, fail = 0;
static void check(bool ok, const char* what, double v) { std::printf("  %s %-64s (%.2f)\n", ok ? "ok  " : "FAIL", what, v); (ok ? pass : fail)++; }

static const double fs = 48000.0;
static std::vector<float> programme(size_t n, unsigned seed) {   // band-limited (150–4500 Hz) noise, unit power
    std::mt19937 g(seed); std::normal_distribution<float> d;
    std::vector<float> w(n + 400); for (auto& x : w) x = d(g);
    const int T = 201; std::vector<double> h(T);
    for (int i = 0; i < T; ++i) {
        const double t = i - (T - 1) / 2.0, win = 0.5 - 0.5 * std::cos(2 * M_PI * i / (T - 1));
        auto lp = [&](double fc) { return t == 0 ? 2 * fc / fs : std::sin(2 * M_PI * fc / fs * t) / (M_PI * t); };
        h[i] = (lp(4500) - lp(150)) * win;
    }
    std::vector<float> o(n); double p = 0;
    for (size_t i = 0; i < n; ++i) { double a = 0; for (int k = 0; k < T; ++k) a += h[k] * w[i + k]; o[i] = (float)a; p += a * a; }
    const float s = (float)(1.0 / std::sqrt(p / n)); for (auto& x : o) x *= s;
    return o;
}
/** carrier 1 at offHz, programme at `mod` rms (both sidebands), circular noise so the programme SNR in 150–4500 is snrDb;
 *  quad = programme-proportional quadrature junk (relative amplitude), delayed 40 samples */
static std::vector<cf32> am(size_t n, double snrDb, double offHz, bool carrier, bool prog, double quad, double* densOut) {
    const std::vector<float> m = programme(n, 1);
    std::mt19937 g(2); std::normal_distribution<float> d;
    const double mod = 0.3, pm = mod * mod;                        // programme power
    const double dens = pm / std::pow(10.0, snrDb / 10.0) / (2 * 4350.0);   // noise power per Hz (complex)
    const double sd = std::sqrt(dens * fs / 2.0);
    if (densOut) *densOut = dens;
    std::vector<cf32> x(n);
    for (size_t i = 0; i < n; ++i) {
        const double ph = 2 * M_PI * offHz * i / fs;
        const double I = (carrier ? 1.0 : 0.0) + (prog ? mod * m[i] : 0.0);
        const double Q = quad > 0.0 && i >= 40 ? quad * mod * m[i - 40] : 0.0;
        const std::complex<double> z = std::complex<double>(I, Q) * std::polar(1.0, ph) + std::complex<double>(sd * d(g), sd * d(g));
        x[i] = cf32((float)z.real(), (float)z.imag());
    }
    return x;
}
static float runMeter(const std::vector<cf32>& x, double floorDens = 0.0) {
    ProgrammeSnrMeter m; m.setup(fs, 4500.0); if (floorDens > 0.0) m.setFloorHint(floorDens);
    for (size_t i = 0; i < x.size(); i += 960) m.feed(x.data() + i, (int)std::min<size_t>(960, x.size() - i));
    return m.snrDb();
}

int main() {
    const size_t n = (size_t)(fs * 20);
    std::printf("1. programme SNR on synthetic AM, carrier 37 Hz off\n");
    for (double s : { 0.0, 10.0, 20.0, 30.0 }) {
        const float r = runMeter(am(n, s, 37.0, true, true, 0.0, nullptr));
        char t[96]; std::snprintf(t, sizeof t, "%.0f dB programme SNR reads within 1.5 dB", s);
        check(std::isfinite(r) && std::fabs(r - s) <= 1.5, t, r);
    }
    std::printf("2./3. no programme, no carrier\n");
    { const float r = runMeter(am(n, 20.0, 0.0, true, false, 0.0, nullptr)); check(std::isfinite(r) && r <= -10.0f, "carrier + noise, no programme: <= -10 dB", r); }
    { const float r = runMeter(am(n, 20.0, 0.0, false, true, 0.0, nullptr)); check(!std::isfinite(r), "no carrier (DSB-SC / dead channel): no reading", r); }
    std::printf("4. programme-proportional quadrature junk (-10 dB), 30 dB station\n");
    {
        double dens = 0; const auto x = am(n, 30.0, 0.0, true, true, 0.3, &dens);
        const float without = runMeter(x), with = runMeter(x, dens);
        check(std::isfinite(with) && with >= 26.0f, "with the receiver floor handed in: >= 26 dB", with);
        check(std::isfinite(without) && without < with - 3.0f, "without it the junk reads as noise (the cap matters)", without);
        const float clean = runMeter(am(n, 30.0, 0.0, true, true, 0.0, nullptr), dens);
        check(std::fabs(clean - 30.0f) <= 1.5f, "clean station + floor hint: still within 1.5 dB", clean);
    }
    std::printf("5. reset\n");
    {
        const auto x = am(n, 20.0, 0.0, true, true, 0.0, nullptr);
        ProgrammeSnrMeter m; m.setup(fs, 4500.0);
        for (size_t i = 0; i < (size_t)(fs * 5); i += 960) m.feed(x.data() + i, 960);
        const float before = m.snrDb();
        m.reset(); m.feed(x.data(), 960);
        const float after = m.snrDb();
        for (size_t i = 960; i < (size_t)(fs * 2); i += 960) m.feed(x.data() + i, 960);
        check(std::isfinite(before) && !std::isfinite(after) && std::isfinite(m.snrDb()), "a reading, NaN after reset, a reading 2 s later", m.snrDb());
    }
    std::printf("6. RxPipeline\n");
    {
        const auto x = am(n, 20.0, 0.0, true, true, 0.0, nullptr);
        for (int k = 0; k < 2; ++k) {
            RxPipeline::Callbacks cb; cb.audio = [](void*, const float*, int, int, int) {};
            RxPipeline p; p.setMeasureThread(false);
            p.start(fs, 1024, 20.0, 48000, cb);
            p.setTune(0.0, k ? RxPipeline::Mode::SSB_USB : RxPipeline::Mode::SAM, k ? 2700.0 : 9000.0);
            for (size_t i = 0; i < (size_t)(fs * 6); i += 4800) p.feed(x.data() + i, 4800);
            if (k == 0) {
                check(std::isfinite(p.programmeSnrDb()) && std::fabs(p.programmeSnrDb() - 20.0f) <= 2.5f, "SAM: a programme reading near 20 dB", p.programmeSnrDb());
                check(!RxPipeline::sProgSnrNr.load() && p.nrSnrDb(17.0f) == 17.0f, "NR switch off by default: nrSnrDb = the channel SNR", p.nrSnrDb(17.0f));
                RxPipeline::sProgSnrNr.store(true);
                check(std::fabs(p.nrSnrDb(17.0f) - (p.programmeSnrDb() + RxPipeline::kProgNrOffDb)) < 1e-4f, "switch on: programme + kProgNrOffDb", p.nrSnrDb(17.0f));
                RxPipeline::sProgSnrNr.store(false);
            } else {
                check(!std::isfinite(p.programmeSnrDb()), "USB: no programme reading", p.programmeSnrDb());
            }
            p.stop();
        }
    }
    std::printf("test-programme-snr: %d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
