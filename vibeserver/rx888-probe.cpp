// rx888-probe — the first radio session's tool (V12, 2026-11-30 — docs/v12/RX888.md "First radio session").
//
// Runs the RX888 driver end to end WITHOUT the server: list → firmware (load if the board is cold) → TESTFX3 →
// clock → gain → stream N seconds through our real→complex front end → report throughput, drops, clips, peak, CPU
// per thread, and (with --tone) the measured frequency of a known carrier, which gives the crystal's ppm.
// Built with the normal vibeserver build on Linux (VIBE_HAVE_RX888), so the Docker image carries it.
//
//   rx888-probe --list                       what is on the bus (no claim, nothing loaded)
//   rx888-probe --fetch-firmware             download + sha256-check the pinned image into the cache
//   rx888-probe --load-firmware              load it into every board in the ROM bootloader, wait for 04b4:00f1
//   rx888-probe [--serial S] [--rate 64.8|129.6|16.2|8.1] [--seconds N] [--gain DB|auto] [--ppm X]
//               [--dither] [--no-randomiser] [--bias-hf] [--gpio-extra HEX] [--tone HZ] [--stats]
//   rx888-probe --hand-back [--serial S]      ★ STOPFX3 + RESETFX3: back to the ROM bootloader for UberSDR's radiod
//
// Exit status 0 = streamed with no drop and the throughput within 0.1 % of the rate; 1 otherwise.
#include "rx888_source.h"
#include "vibe_rx888_caps.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace vibe;

static void usage() {
    std::printf("rx888-probe — RX888 MkII driver check (no server)\n"
                "  --list | --fetch-firmware | --load-firmware | --hand-back\n"
                "  --serial S  --rate 64.8|129.6|16.2|8.1 (16.2 / 8.1: USB 2 only)  --seconds N (default 10)  --gain DB|auto  --ppm X\n"
                "  --dither  --no-randomiser  --bias-hf  --gpio-extra HEX  --tone HZ  --stats\n");
}

#if defined(VIBE_HAVE_RX888)
/** ★ A carrier's exact frequency: mix it to ~0 Hz (double-precision oscillator), average 32.4k-sample blocks (≈ 1 kHz
 *  complex), and FFT the whole run with zero padding — 10 s gives ~0.06 Hz bins, interpolated. */
struct ToneMeter {
    double fOut = 0, rate = 0;        // the carrier's offset in the complex stream, and that stream's rate
    int decim = 1; long acc = 0;
    std::complex<double> osc{1, 0}, step{1, 0}, sum{0, 0};
    std::vector<std::complex<double>> slow;
    std::mutex m;
    void configure(double carrierHz, double centreHz, double outRate) {
        fOut = carrierHz - centreHz; rate = outRate;
        decim = std::max(1, (int)std::lround(outRate / 1000.0));
        const double w = -2.0 * M_PI * fOut / outRate;
        step = { std::cos(w), std::sin(w) };
    }
    void feed(const float* iq, int n) {
        std::lock_guard<std::mutex> lk(m);
        for (int i = 0; i < n; ++i) {
            sum += std::complex<double>(iq[2 * i], iq[2 * i + 1]) * osc;
            osc *= step;
            if (++acc == decim) {
                slow.push_back(sum / (double)decim); sum = 0; acc = 0;
                osc /= std::abs(osc);
                if (slow.size() > 600000) slow.erase(slow.begin());   // ★ bounded: 10 min at 1 kHz
            }
        }
    }
    /** The measured carrier in Hz (absolute), or NaN. */
    double measure(double centreHz) {
        std::lock_guard<std::mutex> lk(m);
        if (slow.size() < 1024) return NAN;
        size_t n = 1; while (n < slow.size() * 4) n <<= 1;
        std::vector<std::complex<double>> a(n);
        for (size_t i = 0; i < slow.size(); ++i) {
            const double w = 0.5 - 0.5 * std::cos(2 * M_PI * (double)i / (double)(slow.size() - 1));
            a[i] = slow[i] * w;
        }
        for (size_t i = 1, j = 0; i < n; ++i) { size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap(a[i], a[j]); }
        for (size_t len = 2; len <= n; len <<= 1) {
            const double ang = -2.0 * M_PI / (double)len; const std::complex<double> wl(std::cos(ang), std::sin(ang));
            for (size_t i = 0; i < n; i += len) { std::complex<double> w(1, 0);
                for (size_t k = 0; k < len / 2; ++k) { const auto u = a[i + k], v = a[i + k + len / 2] * w; a[i + k] = u + v; a[i + k + len / 2] = u - v; w *= wl; } }
        }
        const double slowRate = rate / decim;
        // search ±50 Hz around 0
        const long span = (long)std::ceil(50.0 / (slowRate / n));
        long best = 0; double bm = -1;
        for (long k = -span; k <= span; ++k) { const double p = std::norm(a[(size_t)((k + (long)n) % (long)n)]); if (p > bm) { bm = p; best = k; } }
        auto P = [&](long k) { return std::log(std::norm(a[(size_t)((k + (long)n) % (long)n)]) + 1e-300); };
        const double y0 = P(best - 1), y1 = P(best), y2 = P(best + 1);
        const double d = (y0 - 2 * y1 + y2) != 0 ? 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2) : 0.0;
        return centreHz + fOut + (best + d) * slowRate / (double)n;
    }
};
#endif

int main(int argc, char** argv) {
    bool list = false, fetch = false, load = false, handBack = false, stats = false;
    std::string serial;
    double rate = rx888::kRateDefault, seconds = 10, ppm = 0, tone = 0;
    int gain = -1;
    Rx888Options opt;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) { usage(); std::exit(2); } return argv[++i]; };
        if (a == "--list") list = true;
        else if (a == "--fetch-firmware") fetch = true;
        else if (a == "--load-firmware") load = true;
        else if (a == "--hand-back") handBack = true;
        else if (a == "--stats") stats = true;
        else if (a == "--serial") serial = next();
        else if (a == "--rate") {   // ★ the ADC rate here (64.8 or 129.6), not the server's complex one
            const double r = std::atof(next().c_str()); const double hz = r < 1000 ? r * 1e6 : r;
            rate = rx888::kRateDefault;   // ★ b101 + the reduced USB 2 rates (16.2 / 8.1) — the nearest of the four
            for (double c : { rx888::kRateWide, rx888::kRateDefault, rx888::kRateUsb2, rx888::kRateUsb2Low })
                if (std::fabs(hz - c) < 1e6) rate = c;
        }
        else if (a == "--seconds") seconds = std::max(1.0, std::atof(next().c_str()));
        else if (a == "--gain") { const std::string g = next(); gain = g == "auto" ? -1 : (int)std::lround(std::atof(g.c_str()) * 10); }
        else if (a == "--ppm") ppm = std::atof(next().c_str());
        else if (a == "--dither") opt.dither = true;
        else if (a == "--no-randomiser") opt.randomiser = false;
        else if (a == "--bias-hf") opt.biasHf = true;
        else if (a == "--gpio-extra") ::setenv("VIBE_RX888_GPIO_EXTRA", next().c_str(), 1);
        else if (a == "--tone") tone = std::atof(next().c_str());
        else { usage(); return 2; }
    }
    opt.ppm = ppm;
#if !defined(VIBE_HAVE_RX888)
    (void)list; (void)fetch; (void)load; (void)handBack; (void)stats; (void)seconds; (void)gain; (void)tone; (void)rate;
    std::printf("this build has no RX888 support (Linux amd64 / arm64 only)\n");
    return 1;
#else
    std::string err;
    if (fetch) {
        if (!Rx888Source::fetchFirmware(err)) { std::printf("FAIL %s\n", err.c_str()); return 1; }
        std::printf("firmware %s cached in %s (sha256 %s)\n%s\n", rx888::kFwVersion, rx888::firmwareCacheDir().c_str(), rx888::kFwSha256, rx888::kFwLicence);
        return 0;
    }
    if (handBack) {
        if (!Rx888Source::resetToBootloader(serial, err)) { std::printf("FAIL %s\n", err.c_str()); return 1; }
        std::this_thread::sleep_for(std::chrono::seconds(2));
        for (const auto& d : Rx888Source::list())
            std::printf("now: %s bus %u%s\n", d.boot ? "04b4:00f3 (ROM bootloader — ready for UberSDR's own firmware load)" : ("04b4:00f1 " + d.serial).c_str(), d.bus,
                        d.boot ? "" : "  ★ still has firmware — power-cycle it");
        return 0;
    }
    const auto devs = Rx888Source::list();
    std::printf("== %zu RX888 on the bus\n", devs.size());
    for (size_t i = 0; i < devs.size(); ++i) {
        std::string ports; for (auto p : devs[i].ports) ports += (ports.empty() ? "" : ".") + std::to_string(p);
        std::printf("  [%zu] %s  bus %u port %s  %s\n", i, devs[i].boot ? "04b4:00f3 ROM bootloader (no firmware)" : "04b4:00f1 firmware running",
                    devs[i].bus, ports.c_str(), devs[i].boot ? "" : (devs[i].product + " serial " + devs[i].serial).c_str());
    }
    if (list) return 0;
    if (load) {
        std::string log;
        const bool ok = Rx888Source::primeColdDevices(log, err);
        std::printf("%s%s\n", log.c_str(), ok ? "" : ("FAIL " + err).c_str());
        return ok ? 0 : 1;
    }
    if (devs.empty()) { std::printf("FAIL no RX888 on the bus\n"); return 1; }

    Rx888Source rx;
    rx.setOptions(opt);
    const auto t0 = std::chrono::steady_clock::now();
    bool ok = serial.empty() ? rx.open(0, rate, gain, err) : rx.openSerial(serial, rate, gain, err);
    if (!ok) { std::printf("FAIL open: %s\n", err.c_str()); return 1; }
    std::printf("== open in %.1f s: serial %s, hardware 0x%02x, firmware %d.%d (%s)\n",
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), rx.serial().c_str(), rx.hwModel(),
                rx.fwMajor(), rx.fwMinor(), rx.fwSource().c_str());
    std::printf("   clock: %s, %.3f Hz for %.1f MS/s (ppm %+.3f)\n", rx.clockByHost() ? "Si5351 programmed by the host" : "STARTADC (firmware)",
                rx.clockHz(), rx.adcRate() / 1e6, ppm);
    std::printf("   output: complex %.1f MS/s centred on %.3f MHz (0 - %.1f MHz)\n", rx.outputRate() / 1e6, rx.centreHz() / 1e6, rx.adcRate() / 2e6);
    if (stats) std::printf("   GETSTATS: %s\n", [&] { auto s = rx.firmwareStatsHex(); return s.empty() ? std::string("(not answered — not the ringof firmware?)") : s; }().c_str());

    std::atomic<uint64_t> outSamples{0};
    ToneMeter meter;
    if (tone > 0) meter.configure(tone, rx.centreHz(), rx.outputRate());
    rx.setSink([&](const float* iq, int n) { outSamples.fetch_add((uint64_t)n); if (tone > 0) meter.feed(iq, n); });
    if (!rx.start(err)) { std::printf("FAIL start: %s\n", err.c_str()); return 1; }
    const auto s0 = std::chrono::steady_clock::now();
    uint64_t lastIn = 0; double worstDev = 0; uint64_t drops = 0;
    std::printf("== streaming %.0f s\n   %5s %10s %8s %6s %8s %8s %6s\n", seconds, "t", "MS/s", "dev %", "drops", "clips", "peak", "gain");
    for (int sec = 1; sec <= (int)seconds; ++sec) {
        std::this_thread::sleep_until(s0 + std::chrono::seconds(sec));
        const uint64_t in = rx.samplesIn();
        const double msps = (double)(in - lastIn) / 1e6;
        lastIn = in;
        const double dev = 100.0 * (msps * 1e6 - rx.adcRate()) / rx.adcRate();
        if (sec > 1) worstDev = std::max(worstDev, std::fabs(dev));
        const uint64_t d = rx.takeOverflows(); drops += d;
        std::printf("   %5d %10.3f %+8.3f %6llu %8llu %8.1f %6.1f\n", sec, msps, dev, (unsigned long long)d,
                    (unsigned long long)rx.clipsTotal(), rx.peakDbfs(), rx.gainTenthDb() / 10.0);
        std::fflush(stdout);
        if (rx.secondsSinceLastRx() > 3.0) { std::printf("FAIL no samples for 3 s\n"); break; }
    }
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - s0).count();
    const double conv = rx.converterCpuSeconds(), reap = rx.reaperCpuSeconds();
    if (stats) std::printf("   GETSTATS: %s\n", rx.firmwareStatsHex().c_str());
    rx.stop();
    const double avg = (double)rx.samplesIn() / wall;
    std::printf("== result\n   %.3f MS/s average over %.1f s (%+.4f %% of %.1f), worst second %.3f %% off (after the first)\n",
                avg / 1e6, wall, 100.0 * (avg - rx.adcRate()) / rx.adcRate(), rx.adcRate() / 1e6, worstDev);
    std::printf("   drops %llu, USB errors %llu, clips %llu, complex out %.1f M samples\n", (unsigned long long)drops,
                (unsigned long long)rx.usbErrors(), (unsigned long long)rx.clipsTotal(), outSamples.load() / 1e6);
    std::printf("   CPU (%% of one core): converter (vibe-rx888) %.1f %%, USB reaper (vibe-rx888-usb) %.1f %%\n", 100 * conv / wall, 100 * reap / wall);
    if (tone > 0) {
        const double f = meter.measure(rx.centreHz());
        if (std::isnan(f)) std::printf("   tone: not enough samples\n");
        else {
            const double errPpm = (f - tone) / tone * 1e6;
            // a carrier reading HIGH means the sample clock runs SLOW → the crystal is slow → ppm negative
            std::printf("   tone %.3f Hz measured at %.3f Hz (%+.3f Hz, %+.4f ppm) → try --ppm %.3f (with the current %+.3f)\n",
                        tone, f, f - tone, errPpm, ppm - errPpm, ppm);
        }
    }
    const uint64_t usbErr = rx.usbErrors();
    rx.close();
    const bool pass = drops == 0 && usbErr == 0 && std::fabs(100.0 * (avg - rx.adcRate()) / rx.adcRate()) < 0.1;
    std::printf("%s\n", pass ? "PASS" : "FAIL");
    return pass ? 0 : 1;
#endif
}
