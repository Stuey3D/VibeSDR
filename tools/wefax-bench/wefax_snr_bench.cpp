// wefax_snr_bench — a quick WEFAX SNR bench (beta98 b98-gallery-snr, 2026-11-28): a chart-like picture (black text blocks and
// rules on white) at 120 LPM through SSB noise (300–2700 Hz) at a known SNR in 2500 Hz, decoded by the shipping WefaxDecoder
// (app options, no phasing); prints the lines decoded, a rough ink/paper agreement after the best shift, and the gallery's
// tone meter (vibe_capture_quality.h ToneMeter::wefax) on the same audio.
//   c++ -O2 -std=c++17 -I android/app/src/main/cpp tools/wefax-bench/wefax_snr_bench.cpp android/app/src/main/cpp/decoders/wefax_decoder.cpp -o wefax_snr_bench
// ★ Result on the M5, 11-28: meter 16.5 / 9.6 / 6.0 / 3.2 / 0.4 / −2.3 for 20 / 10 / 6 / 3 / 0 / −3 dB; lines 119 / 119 / 118 /
//   117 / 91 / 0 of 120; agreement 57 / 56 / 53 / 36 / 33 / 0 %. The agreement is ROUGH (the raw decoder's grey levels, before
//   the gallery's crisp finish, against a binary truth — ~57 % is its ceiling here), but the shape is the SSTV bench's: flat
//   to 6 dB, worse from 3, lines lost at 0, nothing at −3 — so WEFAX's threshold is 0 dB in 2500 Hz, as SSTV's.
#include "decoders/wefax_decoder.h"
#include "vibe_capture_quality.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>
using namespace vibe;
int main() {
    const double fs = 48000; const int W = 1809, L = 120; const double lineSec = 0.5;
    // truth: text-like rows (blocks 6 px wide) and some lines
    std::mt19937 rr(5); std::uniform_real_distribution<double> u(0, 1);
    std::vector<uint8_t> truth((size_t)W * L, 255);
    for (int y = 0; y < L; y++) for (int x = 0; x < W; x++) {
        const bool text = (y % 12) < 7 && ((x / 6) % 3 != 0) && u(rr) < 0.6 && (x / 300) % 2 == 0;
        const bool rule = (y % 40) == 20 || (x % 400) < 3;
        if (text || rule) truth[(size_t)y * W + x] = 0;
    }
    // band noise 300–2700, unit power
    const size_t n = (size_t)(fs * lineSec * (L + 4));
    std::mt19937 rng(9); std::normal_distribution<double> g(0, 1);
    const int taps = 401; std::vector<double> hh(taps); const double f1 = 300 / fs, f2 = 2700 / fs;
    for (int i = 0; i < taps; i++) { const double k = i - (taps - 1) / 2.0;
        hh[(size_t)i] = (k == 0 ? 2 * (f2 - f1) : (std::sin(2 * M_PI * f2 * k) - std::sin(2 * M_PI * f1 * k)) / (M_PI * k)) * (0.42 - 0.5 * std::cos(2 * M_PI * i / (taps - 1)) + 0.08 * std::cos(4 * M_PI * i / (taps - 1))); }
    std::vector<double> w(n + taps); for (auto& v : w) v = g(rng);
    std::vector<double> nz(n); double p = 0;
    for (size_t i = 0; i < n; i++) { double s = 0; for (int q = 0; q < taps; q++) s += hh[(size_t)q] * w[i + (size_t)q]; nz[i] = s; p += s * s; }
    for (auto& v : nz) v /= std::sqrt(p / n);
    std::printf("snr\tmeter\tlines\tmatch%%\n");
    for (double snr : { 20.0, 10.0, 6.0, 3.0, 0.0, -3.0, -6.0 }) {
        const double k = std::sqrt(0.5 / std::pow(10, snr / 10) / (2500.0 / 2400.0));
        std::vector<int16_t> pcm(n); std::vector<float> fl(n);
        double ph = 0;
        for (size_t i = 0; i < n; i++) {
            const double t = i / fs; const int y = (int)(t / lineSec) - 2; const int x = (int)std::fmod(t, lineSec) * 0 + (int)((std::fmod(t, lineSec) / lineSec) * W);
            const double v = (y >= 0 && y < L) ? truth[(size_t)y * W + std::min(W - 1, x)] / 255.0 : 1.0;
            ph += 2 * M_PI * (1500 + 800 * v) / fs;
            const double s = 0.25 * (std::cos(ph) + k * nz[i]);
            fl[i] = (float)s; pcm[i] = (int16_t)std::lround(std::max(-1.0, std::min(1.0, s)) * 32767);
        }
        capq::ToneMeter m = capq::ToneMeter::wefax();
        for (size_t o = 0; o + 960 <= n; o += 960) m.feed48k(fl.data() + o, 960);
        double ss, nn; m.take(ss, nn);
        WefaxDecoder::Config c; c.usePhasing = false;
        WefaxDecoder d(48000, c);
        std::vector<std::vector<uint8_t>> lines;
        d.onLine = [&](uint32_t no, uint32_t ww, const uint8_t* px) { if (no >= lines.size()) lines.resize(no + 1); lines[no].assign(px, px + ww); };
        d.process(pcm.data(), (int)pcm.size());
        // score: best shift per whole picture, over lines 3..L-3 aligned by best vertical offset
        double best = 0;
        for (int dy = -3; dy <= 3; dy++) for (int dx = -W / 2; dx < W / 2; dx += 3) {
            long okc = 0, all = 0;
            for (int y = 3; y < L - 3; y += 2) {
                const int ly = y + 2 + dy; if (ly < 0 || ly >= (int)lines.size()) continue;
                const auto& ln = lines[(size_t)ly]; if ((int)ln.size() != W) continue;
                for (int x = 0; x < W; x += 7) { const int sx = ((x + dx) % W + W) % W; okc += ((ln[(size_t)sx] > 128) == (truth[(size_t)y * W + x] > 128)); all++; }
            }
            if (all) best = std::max(best, 100.0 * okc / all);
        }
        std::printf("%.0f\t%.1f\t%zu\t%.1f\n", snr, capq::ToneMeter::db(ss, nn), lines.size(), best);
    }
}
