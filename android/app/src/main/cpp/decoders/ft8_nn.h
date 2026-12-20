// decoders/ft8_nn.h — THE FT8 SOFT-SYMBOL NET, in plain C++ (V12 12-20, branch ft8-boost; docs/v12/FT8-NN.md).
//
// ★★★ WHAT IT IS, AND IS NOT. The second look's matched filter gives 79 symbols × 8 tones of complex numbers. The classical
//     detector turns each symbol (or two, three together) into bit likelihoods on its own; this net reads all 79 at once, so
//     it sees fading, drift and a neighbour lying across some of the symbols. It gives LIKELIHOODS ONLY: our LDPC, CRC-14,
//     unpack check and plausibility guard stay exactly as they are after it, so a wrong guess is not a spot. Never a
//     denoiser in front. Ours: trained on our own recordings (tools/ft8-nn); no other program's weights or code.
// ★ Dilated 1-D convolutions over the symbols, kernel 5, ReLU, then 8 tone scores a symbol. Thread-safe once loaded (the
//   caller owns the scratch). Cost: run() is macs() multiply-adds, one candidate at a time.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace vibe {

class Ft8Nn {
public:
    static constexpr int kSym = 79, kTones = 8, kIn = 24, kTaps = 5;
    struct Layer { int in = 0, out = 0, taps = 1, dil = 1; std::vector<float> w, b; };   // w[tap][in][out]
    struct Scratch { std::vector<float> a, b; };

    bool ok() const { return !layers_.empty(); }
    long macs() const { long m = 0; for (const Layer& l : layers_) m += (long)l.in * l.out * l.taps * kSym; return m; }

    /** The exporter's format: "VFT8NN1\0", int32 layers, then per layer int32 in,out,taps,dil, float32 w[taps][in][out], b[out].
     *  ★ "VFT8NQ1\0" (tools/ft8-nn/embed.py) = the same with the weights a byte each: float32 scale[out], int8 w[taps][in][out],
     *  float32 b[out] — a quarter of the size, what the server carries. */
    bool load(const uint8_t* d, size_t n) {
        layers_.clear();
        size_t p = 8; int32_t nl = 0;
        if (n < 12) return false;
        const bool q8 = !std::memcmp(d, "VFT8NQ1", 8);
        if (!q8 && std::memcmp(d, "VFT8NN1", 8)) return false;
        auto rd = [&](void* to, size_t k) { if (k > n - p) return false; std::memcpy(to, d + p, k); p += k; return true; };
        if (!rd(&nl, 4) || nl < 1 || nl > 16) return false;
        std::vector<Layer> ls; int ch = kIn;
        for (int i = 0; i < nl; ++i) {
            int32_t h[4]; if (!rd(h, sizeof h)) return false;
            if (h[0] != ch || h[1] < 1 || h[1] > 512 || h[2] < 1 || h[2] > 9 || !(h[2] & 1) || h[3] < 1 || h[3] > 64) return false;
            Layer l; l.in = h[0]; l.out = h[1]; l.taps = h[2]; l.dil = h[3];
            l.w.resize((size_t)l.in * l.out * l.taps); l.b.resize((size_t)l.out);
            if (q8) {
                std::vector<float> sc((size_t)l.out); std::vector<int8_t> w8(l.w.size());
                if (!rd(sc.data(), sc.size() * 4) || !rd(w8.data(), w8.size())) return false;
                for (size_t j = 0; j < w8.size(); ++j) l.w[j] = (float)w8[j] * sc[j % (size_t)l.out];
            } else if (!rd(l.w.data(), l.w.size() * 4)) return false;
            if (!rd(l.b.data(), l.b.size() * 4)) return false;
            ch = l.out; ls.push_back(std::move(l));
        }
        if (ch != kTones || p != n) return false;
        layers_.swap(ls); return true;
    }
    bool loadFile(const char* path) {
        FILE* f = std::fopen(path, "rb"); if (!f) return false;
        std::vector<uint8_t> v; uint8_t buf[65536]; size_t g;
        while ((g = std::fread(buf, 1, sizeof buf, f)) > 0 && v.size() < (32u << 20)) v.insert(v.end(), buf, buf + g);
        std::fclose(f); return load(v.data(), v.size());
    }

    /** The matched filter [79][8] (re, im) → the 174 bit log-likelihoods log p(1)/p(0), codeword order, on ft8_lib's scale
     *  (variance 24) — what BP, OSD and the a-priori trials take. */
    void run(const float* re, const float* im, float llr[174], Scratch& s) const {
        // the noise: the median bin power (7 of a symbol's 8 bins hold none)
        float p[kSym * kTones];
        for (int i = 0; i < kSym * kTones; ++i) p[i] = re[i] * re[i] + im[i] * im[i];
        float q[kSym * kTones]; std::memcpy(q, p, sizeof p);
        const int h = kSym * kTones / 2;
        std::nth_element(q, q + h, q + kSym * kTones);
        const float hi = q[h], lo = *std::max_element(q, q + h);
        const float g2 = 1.0f / std::max(0.5f * (hi + lo), 1e-12f), g = std::sqrt(g2);
        s.a.resize((size_t)kSym * 512); s.b.resize((size_t)kSym * 512);
        float* x = s.a.data(); float* y = s.b.data();
        for (int t = 0; t < kSym; ++t)
            for (int k = 0; k < kTones; ++k) {
                const int i = t * kTones + k;
                x[t * kIn + k] = re[i] * g; x[t * kIn + 8 + k] = im[i] * g; x[t * kIn + 16 + k] = std::log1p(p[i] * g2);
            }
        for (size_t li = 0; li < layers_.size(); ++li) {
            const Layer& L = layers_[li];
            const bool last = li + 1 == layers_.size();
            for (int t = 0; t < kSym; ++t) {
                float* o = y + t * L.out;
                for (int c = 0; c < L.out; ++c) o[c] = L.b[(size_t)c];
                for (int k = 0; k < L.taps; ++k) {
                    const int u = t + (k - L.taps / 2) * L.dil;
                    if (u < 0 || u >= kSym) continue;
                    const float* xi = x + u * L.in; const float* w = L.w.data() + (size_t)k * L.in * L.out;
                    for (int i = 0; i < L.in; ++i) {
                        const float v = xi[i];
                        if (v == 0.0f) continue;                     // ★ ReLU: about half of them
                        const float* wi = w + (size_t)i * L.out;
                        for (int c = 0; c < L.out; ++c) o[c] += v * wi[c];
                    }
                }
                if (!last) for (int c = 0; c < L.out; ++c) o[c] = o[c] > 0.0f ? o[c] : 0.0f;
            }
            std::swap(x, y);
        }
        // tone scores → bits: FT8's Gray map (3 codeword bits, first = most significant → tone), log-sum-exp
        static const int kGray[8] = { 0, 1, 3, 2, 5, 6, 4, 7 };
        double m = 0, v = 0; int n = 0;
        for (int t = 0; t < kSym; ++t) {
            if (t < 7 || (t >= 36 && t < 43) || t >= 72) continue;   // the Costas symbols
            const float* z = x + t * kTones;
            const float mx = *std::max_element(z, z + kTones);
            for (int b = 2; b >= 0; --b) {
                float one = 0, zero = 0;
                for (int c = 0; c < 8; ++c) { const float e = std::exp(z[kGray[c]] - mx); if ((c >> b) & 1) one += e; else zero += e; }
                llr[n] = std::log(std::max(one, 1e-12f)) - std::log(std::max(zero, 1e-12f));
                m += llr[n]; v += (double)llr[n] * llr[n]; ++n;
            }
        }
        m /= n; v = v / n - m * m;
        const float sc = (float)std::sqrt(24.0 / std::max(v, 1e-9));
        for (int i = 0; i < n; ++i) llr[i] *= sc;
    }

private:
    std::vector<Layer> layers_;
};

} // namespace vibe
