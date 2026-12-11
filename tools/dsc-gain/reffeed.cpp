// reffeed — 48 kS/s rtl_tcp u8 IQ (centred on the DSC frequency) → 12 kS/s complex float32 on stdout, ±400 Hz, still
// centred: the input of the reference chain (OpenWebRX+'s csdr DSC chain, run as a black box; docs/v12/DSC-GAIN.md).
#include <cmath>
#include <complex>
#include <cstdio>
#include <vector>
int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: reffeed file.cu8 > out.cf32\n"); return 2; }
    FILE* f = std::fopen(argv[1], "rb"); if (!f) return 1;
    std::fseek(f, 12, SEEK_SET);
    const int L = 255; std::vector<float> h(L); double s = 0;
    for (int i = 0; i < L; ++i) { const double m = i - (L - 1) / 2.0, x = 2 * 400.0 / 48000 * m;
        const double si = std::fabs(m) < 1e-9 ? 1 : std::sin(M_PI * x) / (M_PI * x);
        const double w = 0.42 - 0.5 * std::cos(2 * M_PI * i / (L - 1)) + 0.08 * std::cos(4 * M_PI * i / (L - 1));
        h[i] = (float)(si * w); s += si * w; }
    for (auto& v : h) v = (float)(v / s);
    std::vector<std::complex<float>> dl(2 * L); int p = 0, ph = 0;
    std::vector<unsigned char> b(1 << 16); std::vector<std::complex<float>> o; o.reserve(1 << 14);
    size_t n;
    while ((n = std::fread(b.data(), 1, b.size(), f)) >= 2) {
        o.clear();
        for (size_t i = 0; i + 1 < n; i += 2) {
            const std::complex<float> x((b[i] - 127.5f) / 128.f, (b[i + 1] - 127.5f) / 128.f);
            p = p + 1 == L ? 0 : p + 1; dl[p] = dl[p + L] = x;
            if (++ph < 4) continue; ph = 0;
            std::complex<float> y(0, 0); for (int k = 0; k < L; ++k) y += h[k] * dl[p + 1 + k];
            o.push_back(y);
        }
        std::fwrite(o.data(), sizeof(o[0]), o.size(), stdout);
    }
    return 0;
}
