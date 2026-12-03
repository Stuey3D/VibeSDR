// cu8_usb — a raw IQ capture (u8 interleaved I,Q, rtl_tcp style; iqgrab.mjs) → USB audio as a 48 kHz mono s16 WAV, in a
// streaming pass (the numpy iq2usb.py needs several GB for a 30-minute capture; this needs a few MB).
//
//   c++ -O2 -std=c++17 tools/wefax-bench/cu8_usb.cpp -o cu8_usb
//   ./cu8_usb in.cu8 rate out.wav [dialOffsetHz=0]
//
// Keeps +250 … +2850 Hz of the analytic signal (a 511-tap Blackman-windowed complex band-pass), takes the real part,
// and holds the audio at about −20 dBFS rms with a slow AGC (2 s), as the server's USB chain does roughly. The rate
// must be 48000 (the captures are). dialOffsetHz: the wanted dial relative to the IQ centre.
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: cu8_usb in.cu8 rate out.wav [dialOffsetHz]\n"); return 2; }
    const int rate = std::atoi(argv[2]);
    const double dial = argc > 4 ? std::atof(argv[4]) : 0.0;
    if (rate != 48000) { std::fprintf(stderr, "need 48000\n"); return 1; }
    FILE* in = std::fopen(argv[1], "rb"); if (!in) { std::perror("in"); return 1; }
    FILE* out = std::fopen(argv[3], "wb"); if (!out) { std::perror("out"); return 1; }
    const int NT = 511; const double lo = 250, hi = 2850, mid = (lo + hi) / 2, half = (hi - lo) / 2;
    std::vector<std::complex<float>> taps(NT);
    double s = 0; std::vector<double> h(NT);
    for (int i = 0; i < NT; ++i) {
        const double m = i - (NT - 1) / 2.0, fc = half / rate;
        const double w = 0.42 - 0.5 * std::cos(2 * M_PI * i / (NT - 1)) + 0.08 * std::cos(4 * M_PI * i / (NT - 1));
        h[i] = (m == 0 ? 2 * fc : std::sin(2 * M_PI * fc * m) / (M_PI * m)) * w; s += h[i];
    }
    for (int i = 0; i < NT; ++i) {
        const double m = i - (NT - 1) / 2.0;
        const double a = 2 * M_PI * mid * m / rate;   // (not std::polar: a negative magnitude is undefined there)
        taps[i] = std::complex<float>((float)(h[i] / s * std::cos(a)), (float)(h[i] / s * std::sin(a)));
    }
    // header placeholder
    uint8_t hdr[44] = {0}; std::fwrite(hdr, 1, 44, out);
    std::vector<std::complex<float>> hist(NT, 0.0f);
    size_t hp = 0; uint64_t n = 0; double agc = 0, dcI = 127.5, dcQ = 127.5;
    std::vector<uint8_t> buf(1 << 16); std::vector<int16_t> ob;
    double ph = 0; const double dph = -2 * M_PI * dial / rate;
    size_t got;
    while ((got = std::fread(buf.data(), 1, buf.size(), in)) >= 2) {
        ob.clear();
        for (size_t k = 0; k + 1 < got; k += 2) {
            dcI += 1e-5 * (buf[k] - dcI); dcQ += 1e-5 * (buf[k + 1] - dcQ);
            std::complex<float> z((float)((buf[k] - dcI) / 127.5), (float)((buf[k + 1] - dcQ) / 127.5));
            if (dial != 0) { z *= std::complex<float>((float)std::cos(ph), (float)std::sin(ph)); ph += dph; if (ph < -M_PI) ph += 2 * M_PI; if (ph > M_PI) ph -= 2 * M_PI; }
            hist[hp] = z; hp = (hp + 1) % NT;
            float acc = 0;   // real part of Σ taps[i]·x[n−i] (taps symmetric in magnitude; the newest sample is taps[0])
            for (int i = 0; i < NT; ++i) {
                const std::complex<float>& x = hist[(hp + NT - 1 - i) % NT];
                acc += taps[i].real() * x.real() - taps[i].imag() * x.imag();
            }
            const double a2 = (double)acc * acc;
            agc = n == 0 ? a2 : agc + (a2 - agc) / (2.0 * rate);
            ++n;
            const double g = 0.1 / std::sqrt(agc + 1e-20);
            double v = acc * g * 32767.0;
            v = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
            ob.push_back((int16_t)std::lround(v));
        }
        std::fwrite(ob.data(), 2, ob.size(), out);
    }
    const uint32_t data = (uint32_t)(n * 2);
    auto le32 = [&](uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; };
    std::memcpy(hdr, "RIFF", 4); le32(hdr + 4, 36 + data); std::memcpy(hdr + 8, "WAVEfmt ", 8); le32(hdr + 16, 16);
    hdr[20] = 1; hdr[22] = 1; le32(hdr + 24, rate); le32(hdr + 28, rate * 2); hdr[32] = 2; hdr[34] = 16;
    std::memcpy(hdr + 36, "data", 4); le32(hdr + 40, data);
    std::fseek(out, 0, SEEK_SET); std::fwrite(hdr, 1, 44, out); std::fclose(out); std::fclose(in);
    std::fprintf(stderr, "%s: %.1f s\n", argv[3], n / (double)rate);
    return 0;
}
