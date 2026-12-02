// test-wefax-demod.cpp — the WEFAX receiver's demodulator (decoders/radiofax.{h,cpp}, clean-room 2026-12-02):
//
//   1. its vector kernels (radiofax_kernels.h) against their scalar references — NEON on ARM, SSE2 on x86;
//   2. the grey scale at 48 kHz: black 1500 Hz reads black, white 2300 Hz white, mid grey mid — and EVEN. The b101 fix
//      this must keep (4c196a775): a channel filter designed for 48 kHz, so the mixer's 2f image does not pass and the
//      discriminator does not clip rail to rail (black/white had read ~10/~45 of 255, a diagonal moiré over everything);
//   3. any input rate (8, 12, 44.1, 48 kHz) and every line rate (60, 90, 120, 240 lpm);
//   4. detail: strokes 2 and 3 pixels wide still read as strokes (the band-pass is not too narrow);
//   5. a whole transmission at 10 dB SNR (start tone, phasing, a chart of strokes, stop tone): one START, phasing used,
//      the chart lands where it was sent (column 0 at the pulse's centre), close to the truth, without the stop tone;
//   6. the IOC 288 start tone (675 Hz) starts a chart too;
//   7. --dump <file>: the decoded pictures of a fixed transmission, for scripts/test-wefax-simd.sh (SIMD vs scalar).
// ★ SILENT: audio is generated and decoded, never played.
#include "decoders/radiofax.h"
#include "decoders/radiofax_kernels.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using vibe::WefaxDecoder;

static int g_pass = 0, g_fail = 0;
static void ok(bool c, const std::string& what) {
    std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str());
    (c ? g_pass : g_fail)++;
}

// ── a transmitter: grey 0 (black, 1500 Hz) … 1 (white, 2300 Hz) a sample, FM, optional SSB-band noise ──
struct Tx {
    int fs; double ph = 0; std::vector<int16_t> out; std::mt19937 rng{5};
    double amp = 0.25, noiseK = 0;           // noise: unit-power 300–2700 Hz noise × noiseK
    std::vector<float> nz; size_t nzAt = 0;
    explicit Tx(int rate) : fs(rate) {}
    void setSnr(double db) {                 // SNR in 2500 Hz, as the gallery's tone meter measures it
        const int n = 1 << 18, taps = 255;
        std::normal_distribution<double> g(0, 1);
        std::vector<double> w(n + taps), h(taps), y(n);
        const double f1 = 300.0 / fs, f2 = 2700.0 / fs;
        for (int i = 0; i < taps; i++) { const double k = i - (taps - 1) / 2.0;
            h[i] = (k == 0 ? 2 * (f2 - f1) : (std::sin(2 * M_PI * f2 * k) - std::sin(2 * M_PI * f1 * k)) / (M_PI * k)) * (0.54 - 0.46 * std::cos(2 * M_PI * i / (taps - 1))); }
        for (auto& v : w) v = g(rng);
        double p = 0; for (int i = 0; i < n; i++) { double s = 0; for (int q = 0; q < taps; q++) s += h[q] * w[i + q]; y[i] = s; p += s * s; }
        nz.resize(n); for (int i = 0; i < n; i++) nz[i] = (float)(y[i] / std::sqrt(p / n));
        noiseK = std::sqrt(amp * amp / 2 / std::pow(10.0, db / 10.0) / (2500.0 / 2400.0));
    }
    void v(double grey, double hzOffset = 0) {
        ph += 2 * M_PI * (1500.0 + 800.0 * grey + hzOffset) / fs;
        if (ph > 1e4) ph = std::fmod(ph, 2 * M_PI);
        double s = amp * std::cos(ph);
        if (noiseK > 0) { s += noiseK * nz[nzAt]; nzAt = (nzAt + 1) % nz.size(); }
        out.push_back((int16_t)std::lrint(std::max(-1.0, std::min(1.0, s)) * 32767.0));
    }
    void hold(double grey, double sec) { for (int k = 0; k < (int)(sec * fs); k++) v(grey); }
    void tone(double hz, double sec) { for (int k = 0; k < (int)(sec * fs); k++) v(std::fmod((double)k * 2 * hz / fs, 2.0) < 1.0 ? 1.0 : 0.0); }
};

struct Run {
    std::vector<std::vector<uint8_t>> lines; int starts = 0, stops = 0; std::string diag; int W = 0;
    std::vector<std::vector<std::vector<uint8_t>>> pics;   // one per START (pics[0]: before any)
};
static Run decode(const std::vector<int16_t>& a, int fs, WefaxDecoder::Config c, int block = 4096) {
    WefaxDecoder d(fs, c);
    Run r; r.W = d.width(); r.pics.emplace_back();
    d.onLine = [&](uint32_t, uint32_t w, const uint8_t* px) { r.lines.emplace_back(px, px + w); r.pics.back().emplace_back(px, px + w); };
    d.onStart = [&] { r.starts++; r.pics.emplace_back(); };
    d.onStop = [&] { r.stops++; };
    d.onDiag = [&](const std::string& m) { r.diag += m + " | "; };
    for (size_t i = 0; i < a.size(); i += (size_t)block) d.process(&a[i], (int)std::min<size_t>((size_t)block, a.size() - i));
    return r;
}
static double meanOf(const std::vector<std::vector<uint8_t>>& L, size_t from, size_t to) {
    double s = 0; size_t n = 0;
    for (size_t y = from; y < std::min(to, L.size()); y++) for (uint8_t v : L[y]) { s += v; n++; }
    return n ? s / n : -1;
}
static double stdOf(const std::vector<std::vector<uint8_t>>& L, size_t from, size_t to) {
    const double m = meanOf(L, from, to); double s = 0; size_t n = 0;
    for (size_t y = from; y < std::min(to, L.size()); y++) for (uint8_t v : L[y]) { s += (v - m) * (v - m); n++; }
    return n ? std::sqrt(s / n) : -1;
}

// a chart of strokes the truth knows: vertical bars of widths 2…12 px at known columns, 2-line rules every 40 lines
static double truthPx(int x, int y, int W) {
    if (y % 40 == 20 || y % 40 == 21) return 0.0;
    static const int at[] = { 100, 300, 500, 700, 900, 1100, 1300, 1500 }, wd[] = { 2, 3, 4, 6, 8, 10, 12, 3 };
    for (int i = 0; i < 8; i++) if (x >= at[i] * W / 1809 && x < at[i] * W / 1809 + wd[i]) return 0.0;
    return 1.0;
}
static std::vector<int16_t> transmission(int fs, int lpm, int W, double snr, int chartLines, double pulse, double lead = 2.0) {
    Tx t(fs); if (snr < 90) t.setSnr(snr);
    const double T = 60.0 / lpm; const int spl = (int)std::lround(T * fs);
    t.hold(0.5, lead);                                           // a carrier at mid grey first (the dial is on it)
    t.tone(300, 5.0);                                            // START
    for (int l = 0; l < (int)(30.0 / T); l++)                    // PHASING: white pulse 5 % wide, centred on `pulse`
        for (int i = 0; i < spl; i++) { double d = (double)i / spl - (pulse - 0.025); d -= std::floor(d); t.v(d < 0.05 ? 1 : 0); }
    for (int l = 0; l < chartLines; l++)                         // the chart: pixel 0 at the pulse's centre
        for (int i = 0; i < spl; i++) {
            double pos = (double)i / spl - pulse; int y = l; if (pos < 0) { pos += 1; y = l - 1; }
            t.v(y < 0 ? 0.0 : truthPx((int)(pos * W), y, W));
        }
    t.tone(450, 5.0); t.hold(0.0, 10.0);                         // STOP, then black
    t.hold(0.5, 1.0);
    return t.out;
}
/** Best circular column shift of a decoded picture against the truth, and the PSNR there (grey fitted by gain+offset). */
static void score(const std::vector<std::vector<uint8_t>>& P, int W, int sent, int& bestDx, double& psnr, int& dy) {
    bestDx = 0; dy = 0; double bestC = -1e300;
    const int H = std::min((int)P.size(), sent);
    for (int oy = -4; oy <= 4; oy++) for (int dx = -40; dx <= 40; dx++) {
        double c = 0;
        for (int y = 5; y + oy < H && y < 200; y += 3)
            for (int x = 0; x < W; x += 2) c += (P[y + oy][((x + dx) % W + W) % W] / 255.0 - 0.5) * (truthPx(x, y, W) - 0.5);
        if (c > bestC) { bestC = c; bestDx = dx; dy = oy; }
    }
    double sx = 0, sy = 0, sxx = 0, sxy = 0; size_t n = 0;
    for (int y = 5; y + dy < H; y++) for (int x = 0; x < W; x++) {
        const double a = P[y + dy][((x + bestDx) % W + W) % W] / 255.0, b = truthPx(x, y, W);
        sx += a; sy += b; sxx += a * a; sxy += a * b; n++; }
    const double g = (n * sxy - sx * sy) / std::max(1e-12, n * sxx - sx * sx), o = (sy - g * sx) / n;
    double se = 0;
    for (int y = 5; y + dy < H; y++) for (int x = 0; x < W; x++) {
        const double a = std::max(0.0, std::min(1.0, g * P[y + dy][((x + bestDx) % W + W) % W] / 255.0 + o)) - truthPx(x, y, W); se += a * a; }
    psnr = 10 * std::log10(1.0 / std::max(1e-12, se / n));
}

int main(int argc, char** argv) {
    if (argc == 3 && !std::strcmp(argv[1], "--dump")) {
        // ★ scripts/test-wefax-simd.sh: a fixed transmission at 8 dB, every picture line and every event, to a file
        WefaxDecoder::Config c;
        const auto a = transmission(48000, 120, 1809, 8.0, 160, 0.61);
        const Run r = decode(a, 48000, c);
        FILE* f = std::fopen(argv[2], "wb"); if (!f) return 1;
        std::fprintf(f, "starts %d stops %d lines %zu\n%s\n", r.starts, r.stops, r.lines.size(), r.diag.c_str());
        for (auto& l : r.lines) std::fwrite(l.data(), 1, l.size(), f);
        std::fclose(f);
        std::printf("dumped %zu lines, %d start(s), %d stop(s)\n", r.lines.size(), r.starts, r.stops);
        return 0;
    }
#if VIBE_NEON
    std::printf("── test-wefax-demod (NEON) ──\n");
#elif VIBE_SSE
    std::printf("── test-wefax-demod (SSE2) ──\n");
#else
    std::printf("── test-wefax-demod (scalar) ──\n");
#endif
    std::printf("── 1. the vector kernels against their scalar references ──\n");
    {
        std::mt19937 rng(11); std::uniform_real_distribution<float> u(-1, 1);
        for (int n : { 0, 1, 3, 4, 5, 8, 31, 1000, 1023 }) {
            std::vector<float> z(2 * (n + 1)), a((size_t)n + 1), b((size_t)n + 1);
            for (auto& v : z) v = u(rng);
            vibe::rfx::phaseSteps(z.data(), a.data(), n); vibe::rfx::phaseStepsRef(z.data(), b.data(), n);
            float mx = 0; for (int i = 0; i < n; i++) mx = std::max(mx, std::fabs(a[i] - b[i]));
            ok(mx < 2e-5f, "phaseSteps n=" + std::to_string(n) + ": max error " + std::to_string(mx) + " rad");
        }
        std::vector<float> s(1001), g1(1001), w(1001), c1(1001);
        for (auto& v : s) v = u(rng) * 3; for (auto& v : w) v = u(rng);
        vibe::rfx::stepsToGrey(s.data(), g1.data(), 1001, 0.7f, 0.1f, -0.25f, 1.25f);
        float mx = 0; for (int i = 0; i < 1001; i++) { float r = std::max(-0.25f, std::min(1.25f, 0.1f + s[i] * 0.7f)); mx = std::max(mx, std::fabs(r - g1[i])); }
        ok(mx < 1e-6f, "stepsToGrey: max error " + std::to_string(mx));
        vibe::rfx::centreWindow(s.data(), w.data(), 0.3f, c1.data(), 1001);
        mx = 0; for (int i = 0; i < 1001; i++) mx = std::max(mx, std::fabs((s[i] - 0.3f) * w[i] - c1[i]));
        ok(mx < 1e-6f, "centreWindow: max error " + std::to_string(mx));
        double ref = 0; for (float v : s) ref += v;
        ok(std::fabs(vibe::rfx::sum(s.data(), 1001) - ref) < 1e-3, "sum: " + std::to_string(vibe::rfx::sum(s.data(), 1001)) + " vs " + std::to_string(ref));
    }

    std::printf("── 2. the grey scale at 48 kHz: black, white, mid grey — and even (no mixer image, no moiré) ──\n");
    {
        WefaxDecoder::Config c; c.usePhasing = false;
        for (double gr : { 0.0, 0.5, 1.0 }) {
            Tx t(48000); t.hold(gr, 12.0);
            const Run r = decode(t.out, 48000, c);
            const double m = meanOf(r.lines, 4, r.lines.size()), sd = stdOf(r.lines, 4, r.lines.size());
            const double want = gr * 255;
            ok(r.lines.size() >= 22 && std::fabs(m - want) <= 3 && sd <= 1.5,
               "a steady " + std::to_string((int)(1500 + 800 * gr)) + " Hz reads " + std::to_string(m).substr(0, 6) + " (want " + std::to_string((int)want)
               + "), spread " + std::to_string(sd).substr(0, 5) + " grey (" + std::to_string(r.lines.size()) + " lines)");
        }
        // ★ the ramp: every grey in between reads in order, within 4 of where it should
        Tx t(48000); for (int l = 0; l < 40; l++) for (int i = 0; i < 24000; i++) t.v((double)i / 24000.0);
        const Run r = decode(t.out, 48000, c);
        double worst = 0; int n = 0;
        for (size_t y = 4; y < r.lines.size(); y++) for (int x = 60; x < 1749; x += 7) {   // away from the line's wrap
            // the decoder's line starts where the audio started: grey ramps 0…1 along each line
            worst = std::max(worst, std::fabs(r.lines[y][x] - 255.0 * (x + 0.5) / 1809)); n++; }
        ok(n > 1000 && worst <= 6, "a grey ramp reads linear: worst error " + std::to_string(worst).substr(0, 5) + " of 255");
    }

    std::printf("── 3. any input rate, every line rate ──\n");
    for (int fs : { 8000, 12000, 44100, 48000 }) for (int lpm : { 60, 90, 120, 240 }) {
        WefaxDecoder::Config c; c.lpm = lpm; c.usePhasing = false;
        Tx t(fs); t.hold(0.0, 8.0); t.hold(1.0, 8.0);
        const Run r = decode(t.out, fs, c, 1000);
        const size_t per = (size_t)(lpm * 8 / 60);
        const double b = meanOf(r.lines, 2, per - 1), w = meanOf(r.lines, per + 2, 2 * per - 1);
        ok(r.lines.size() + 1 >= 2 * per && b <= 4 && w >= 251, std::to_string(fs) + " Hz, " + std::to_string(lpm) + " lpm: " + std::to_string(r.lines.size())
           + " lines in 16 s, black " + std::to_string(b).substr(0, 5) + ", white " + std::to_string(w).substr(0, 5));
    }

    std::printf("── 4. detail: 2- and 3-pixel strokes still read as strokes ──\n");
    for (int wd : { 2, 3, 4 }) {
        WefaxDecoder::Config c; c.usePhasing = false;
        Tx t(48000);
        for (int l = 0; l < 30; l++) for (int i = 0; i < 24000; i++) t.v((((int)((double)i / 24000 * 1809)) / wd) % 2 ? 1.0 : 0.0);
        const Run r = decode(t.out, 48000, c);
        // the contrast: the mean profile across one stroke period (the decoder's pixels need not line up with the sent
        // ones, so every phase is measured), its darkest against its lightest, as a fraction of black…white
        std::vector<double> prof((size_t)(2 * wd), 0.0); std::vector<int> cnt((size_t)(2 * wd), 0);
        for (size_t y = 4; y < r.lines.size(); y++) for (int x = 100; x < 1700; x++) { prof[(size_t)(x % (2 * wd))] += r.lines[y][x]; cnt[(size_t)(x % (2 * wd))]++; }
        for (size_t i = 0; i < prof.size(); i++) prof[i] /= std::max(1, cnt[i]);
        const double depth = (*std::max_element(prof.begin(), prof.end()) - *std::min_element(prof.begin(), prof.end())) / 255.0;
        const double want = wd == 2 ? 0.20 : wd == 3 ? 0.65 : 0.85;
        ok(depth >= want, std::to_string(wd) + "-pixel strokes: contrast " + std::to_string((int)std::lround(depth * 100)) + " % (want ≥ "
           + std::to_string((int)(want * 100)) + " %)");
    }

    std::printf("── 5. a whole transmission at 10 dB: one START, phased, where it was sent, close to the truth ──\n");
    for (double pulse : { 0.20, 0.61, 0.985 }) {
        WefaxDecoder::Config c; c.autoStart = true; c.autoStop = true;   // as a background VFO runs it
        const auto a = transmission(48000, 120, 1809, 10.0, 220, pulse);
        const Run r = decode(a, 48000, c);
        int dx, dy; double psnr;
        score(r.pics.back(), r.W, 220, dx, psnr, dy);
        ok(r.starts == 1 && r.stops == 1 && r.diag.find("used") != std::string::npos,
           "pulse at " + std::to_string(pulse).substr(0, 5) + ": " + std::to_string(r.starts) + " START, " + std::to_string(r.stops) + " STOP, " + r.diag.substr(0, 180));
        ok(std::abs(dx) <= 1 && std::abs(dy) <= 1, "…the chart where it was sent: column shift " + std::to_string(dx) + " px, line shift " + std::to_string(dy));
        ok(psnr >= 17.0, "…and close to the truth: PSNR " + std::to_string(psnr).substr(0, 5) + " dB (≥ 17 at 10 dB SNR)");
        // ★ the stop tone's own lines are held back until it fires, then dropped: no 450 Hz stripes under the chart
        ok(r.pics.back().size() >= 216 && r.pics.back().size() <= 222, "…" + std::to_string(r.pics.back().size()) + " picture lines for 220 sent, none of them the stop tone");
    }

    std::printf("── 6. the IOC 288 start tone (675 Hz) ──\n");
    {
        Tx t(48000); t.hold(0.5, 2); t.tone(675, 5); t.hold(1.0, 20);
        WefaxDecoder::Config c; c.autoStart = true;
        const Run r = decode(t.out, 48000, c);
        ok(r.starts == 1 && r.diag.find("IOC 288") != std::string::npos, "a 675 Hz start tone begins a chart and says IOC 288: " + r.diag.substr(0, 120));
    }

    std::printf("\ntest-wefax-demod: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
