// tool-het-notch — ★★ b101 the whistle notch (vibedsp/het_notch.h) on REAL recordings. Writes files only; plays nothing.
//
//   tool-het-notch lines FILE.cu8 [RATE]                  — the channel's strongest lines near ±5 / ±9 / ±10 kHz, every 5 s
//   tool-het-notch iq FILE.cu8 MODE BW OUTDIR [RATE]      — the REAL RxPipeline on raw IQ (u8 I/Q, (u−127.5)/128, the carrier
//                                                          at 0 Hz), notch off and on: OUTDIR/<name>_off.wav / _on.wav, a
//                                                          per-frame CSV for the plot, and the figures (below)
//   tool-het-notch wav FILE.wav OUTDIR                    — AUDIO ONLY (no IQ, so no carrier gate): the canceller given the
//                                                          tone tracks a strong-line detector finds within 5000 ± 60 Hz —
//                                                          what the notch does to a whistle and to the music around it
// MODE: am sam samu saml ecssu ecssl amst dsb. The figures, on 16384-point Hann frames (2.9 Hz):
//   · whistle — on frames where the BEFORE audio holds a line within ±100 Hz of where the notch acted (iq; the wav mode:
//     4.9–5.1 kHz, 8.9–9.1, 9.9–10.1) standing ≥ 15 dB over
//     its ±300 Hz neighbourhood: its power (±2 bins) before vs after, as a power mean and as the median frame;
//   · music — 4–6 kHz and 100 Hz–8 kHz band power, after vs before, excluding ±60 Hz around every such line;
//   · identical — whether every output sample is equal (the no-neighbour proof).
#include "vibedsp/vibedsp.h"
#include "vibedsp/het_notch.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace vibedsp;
using M = RxPipeline::Mode;

static std::vector<std::complex<float>> readCu8(const char* path) {
    std::vector<std::complex<float>> x;
    FILE* f = std::fopen(path, "rb"); if (!f) { std::perror(path); std::exit(2); }
    std::vector<uint8_t> b(1 << 20);
    size_t n;
    while ((n = std::fread(b.data(), 1, b.size(), f)) > 0)
        for (size_t i = 0; i + 1 < n; i += 2) x.emplace_back((b[i] - 127.5f) / 128.0f, (b[i + 1] - 127.5f) / 128.0f);
    std::fclose(f);
    return x;
}
static std::vector<float> readWavMono(const char* path, int& rate) {
    FILE* f = std::fopen(path, "rb"); if (!f) { std::perror(path); std::exit(2); }
    std::vector<uint8_t> d; uint8_t buf[65536]; size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) d.insert(d.end(), buf, buf + n);
    std::fclose(f);
    int ch = 1, bits = 16; rate = 48000; size_t p = 12; std::vector<float> y;
    while (p + 8 <= d.size()) {
        const uint32_t len = d[p + 4] | d[p + 5] << 8 | d[p + 6] << 16 | (uint32_t)d[p + 7] << 24;
        if (!std::memcmp(&d[p], "fmt ", 4)) { ch = d[p + 10] | d[p + 11] << 8; rate = d[p + 12] | d[p + 13] << 8 | d[p + 14] << 16; bits = d[p + 22]; }
        if (!std::memcmp(&d[p], "data", 4)) {
            if (bits != 16) { std::fprintf(stderr, "16-bit PCM only\n"); std::exit(2); }
            const size_t fr = std::min<size_t>(len, d.size() - p - 8) / (2 * ch);
            for (size_t i = 0; i < fr; ++i) { const uint8_t* s = &d[p + 8 + i * 2 * ch]; y.push_back((int16_t)(s[0] | s[1] << 8) / 32768.0f); }
            break;
        }
        p += 8 + len + (len & 1);
    }
    return y;
}
static void writeWav(const std::string& path, const std::vector<float>& y, int rate) {
    FILE* f = std::fopen(path.c_str(), "wb"); if (!f) { std::perror(path.c_str()); return; }
    const uint32_t data = (uint32_t)y.size() * 2;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); }; auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + data); std::fwrite("WAVEfmt ", 1, 8, f); u32(16); u16(1); u16(1); u32(rate); u32(rate * 2); u16(2); u16(16);
    std::fwrite("data", 1, 4, f); u32(data);
    for (float v : y) { const int s = (int)std::lround(std::max(-1.0f, std::min(1.0f, v)) * 32767.0f); const int16_t q = (int16_t)s; std::fwrite(&q, 2, 1, f); }
    std::fclose(f);
}
static bool modeOf(const char* s, M& m) {
    const struct { const char* n; M m; } t[] = { { "am", M::AM }, { "sam", M::SAM }, { "samu", M::SAM_U }, { "saml", M::SAM_L },
        { "ecssu", M::ECSS_U }, { "ecssl", M::ECSS_L }, { "amst", M::AM_STEREO }, { "dsb", M::DSB } };
    for (auto& e : t) if (!std::strcmp(s, e.n)) { m = e.m; return true; }
    return false;
}
static double dB(double r) { return 10 * std::log10(std::max(r, 1e-30)); }

/** Per-frame comparison of before (a) and after (b). */
struct Figures { int frames = 0, whistleFrames = 0; double wA = 0, wB = 0, b46A = 0, b46B = 0, bAllA = 0, bAllB = 0; std::vector<double> remPerFrame; };
static Figures compare(const std::vector<float>& a, const std::vector<float>& b, int rate, FILE* csv, double maxHz = 8000.0,
                       std::vector<double> centres = { 5000.0, 9000.0, 10000.0 }, FILE* spec = nullptr) {
    const int N = 16384; RealFFT f(N); std::vector<float> in(N), w(N); std::vector<cf32> A(N / 2 + 1), B(N / 2 + 1);
    for (int i = 0; i < N; ++i) w[i] = (float)(0.5 - 0.5 * std::cos(2 * M_PI * i / N));
    const double bin = (double)rate / N;
    Figures F; std::vector<float> tmp;
    if (csv) std::fprintf(csv, "t_s,line_hz,line_prom_db,before_db,after_db,band46_before_db,band46_after_db\n");
    for (size_t s = 0; s + N <= std::min(a.size(), b.size()); s += N / 2) {
        for (int i = 0; i < N; ++i) in[i] = a[s + i] * w[i];
        f.forward(in.data(), A.data());
        for (int i = 0; i < N; ++i) in[i] = b[s + i] * w[i];
        f.forward(in.data(), B.data());
        std::vector<char> ex(N / 2 + 1, 0);
        double lineHz = 0, lineProm = 0, la = 0, lb = 0;
        for (double c : centres) {
            const int k0 = (int)((c - 100) / bin), k1 = (int)((c + 100) / bin);
            if (k1 + 110 >= N / 2 || c > maxHz) continue;   // ★ only lines inside the listener's passband
            int kp = k0; for (int k = k0; k <= k1; ++k) if (std::norm(A[k]) > std::norm(A[kp])) kp = k;
            tmp.clear();
            for (int k = kp - 103; k <= kp + 103; ++k) if (std::abs(k - kp) > 7) tmp.push_back(std::norm(A[k]));
            std::nth_element(tmp.begin(), tmp.begin() + tmp.size() / 2, tmp.end());
            const double prom = dB(std::norm(A[kp]) / std::max(1e-30f, tmp[tmp.size() / 2]));
            if (prom < 15) continue;
            double pa = 0, pb = 0; for (int k = kp - 2; k <= kp + 2; ++k) { pa += std::norm(A[k]); pb += std::norm(B[k]); }
            F.wA += pa; F.wB += pb; F.remPerFrame.push_back(dB(pa / std::max(pb, 1e-30)));
            for (int k = kp - (int)(60 / bin); k <= kp + (int)(60 / bin); ++k) ex[k] = 1;
            if (prom > lineProm) { lineProm = prom; lineHz = kp * bin; la = pa; lb = pb; }
        }
        if (lineProm > 0) ++F.whistleFrames;
        double a46 = 0, b46 = 0;
        for (int k = (int)(100 / bin); k <= (int)(8000 / bin); ++k) {
            if (ex[k]) continue;
            const double pa = std::norm(A[k]), pb = std::norm(B[k]);
            F.bAllA += pa; F.bAllB += pb;
            if (k >= (int)(4000 / bin) && k <= (int)(6000 / bin)) { a46 += pa; b46 += pb; }
        }
        F.b46A += a46; F.b46B += b46; ++F.frames;
        if (spec) {   // the plot's spectrogram: 4.6–5.4 kHz, before then after, dB, one row a frame
            for (int k = (int)(4600 / bin); k <= (int)(5400 / bin); ++k) std::fprintf(spec, "%s%.1f", k == (int)(4600 / bin) ? "" : ",", dB(std::norm(A[k])));
            for (int k = (int)(4600 / bin); k <= (int)(5400 / bin); ++k) std::fprintf(spec, ",%.1f", dB(std::norm(B[k])));
            std::fprintf(spec, "\n");
        }
        if (csv) std::fprintf(csv, "%.3f,%.1f,%.1f,%.2f,%.2f,%.2f,%.2f\n", (s + N / 2) / (double)rate, lineHz, lineProm,
                              lineProm > 0 ? dB(la) : NAN, lineProm > 0 ? dB(lb) : NAN, dB(a46), dB(b46));
    }
    return F;
}
static void report(const Figures& F, const std::vector<float>& a, const std::vector<float>& b) {
    std::vector<double> r = F.remPerFrame; std::sort(r.begin(), r.end());
    const bool same = a.size() == b.size() && !std::memcmp(a.data(), b.data(), a.size() * sizeof(float));
    std::printf("frames %d, with a whistle %d (%.0f %%)\n", F.frames, F.whistleFrames, 100.0 * F.whistleFrames / std::max(1, F.frames));
    if (!r.empty())
        std::printf("whistle: −%.1f dB (power mean) · median frame −%.1f dB · 10th pct −%.1f dB\n", dB(F.wA / std::max(F.wB, 1e-30)),
                    r[r.size() / 2], r[r.size() / 10]);
    std::printf("music 4–6 kHz (excl. ±60 Hz of the lines): %+.3f dB · 100 Hz–8 kHz: %+.3f dB\n", dB(F.b46B / F.b46A), dB(F.bAllB / F.bAllA));
    std::printf("identical: %s (%zu samples)\n", same ? "YES — every sample" : "no", a.size());
}
static std::string stem(const char* path) {
    std::string s = path; const size_t sl = s.find_last_of('/'); if (sl != std::string::npos) s = s.substr(sl + 1);
    const size_t d = s.find_last_of('.'); if (d != std::string::npos) s = s.substr(0, d);
    return s;
}

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "see the header\n"); return 2; }
    const std::string cmd = argv[1];
    if (cmd == "lines") {
        const double rate = argc > 3 ? std::atof(argv[3]) : 48000.0;
        const auto x = readCu8(argv[2]);
        const int N = 16384; ComplexFFT f(N); std::vector<cf32> in(N), out(N);
        for (size_t s = 0; s + N <= x.size(); s += (size_t)(5 * rate)) {
            for (int i = 0; i < N; ++i) in[i] = x[s + i] * (float)(0.5 - 0.5 * std::cos(2 * M_PI * i / N));
            f.forward(in.data(), out.data());
            std::vector<float> P(N); for (int k = 0; k < N; ++k) P[k] = std::norm(out[k]);
            std::vector<float> t = P; std::nth_element(t.begin(), t.begin() + N / 2, t.end()); const double med = t[N / 2];
            std::printf("%5.0f s:", s / rate);
            for (double c : { 0.0, -10000.0, -9000.0, -5000.0, 5000.0, 9000.0, 10000.0 }) {
                int kp = 0; double bp = -1;
                for (double fq = c - 120; fq <= c + 120; fq += rate / N) { int k = (int)std::lround(fq / rate * N); k = (k % N + N) % N; if (P[k] > bp) { bp = P[k]; kp = k; } }
                const double hz = (kp > N / 2 ? kp - N : kp) * rate / N;
                std::printf("  %+6.0f:%+8.1f Hz %3.0f dB", c, hz, dB(bp / med));
            }
            std::printf("\n");
        }
        return 0;
    }
    if (cmd == "iq" && argc >= 6) {
        M mode; if (!modeOf(argv[3], mode)) { std::fprintf(stderr, "mode?\n"); return 2; }
        const double bw = std::atof(argv[4]); const std::string od = argv[5]; const double rate = argc > 6 ? std::atof(argv[6]) : 48000.0;
        const auto x = readCu8(argv[2]);
        std::vector<float> y[2]; std::vector<float> hz;
        for (int on = 0; on < 2; ++on) {
            struct Ctx { std::vector<float>* y; std::vector<float>* hz; RxPipeline* p; bool on; } ctx{ &y[on], &hz, nullptr, on == 1 };
            RxPipeline::Callbacks cb; cb.ctx = &ctx;
            cb.audio = [](void* c, const float* pcm, int frames, int ch, int) {
                auto* k = (Ctx*)c;
                for (int i = 0; i < frames; ++i) k->y->push_back(ch == 2 ? 0.5f * (pcm[2 * i] + pcm[2 * i + 1]) : pcm[i]);
                if (k->on) k->hz->push_back(k->p->hetNotchHz());
            };
            RxPipeline p; p.setMeasureThread(false); ctx.p = &p;
            p.start(rate, 1024, 20.0, 48000, cb);
            p.setHetNotch(on == 1);
            p.setTune(0.0, mode, bw);
            for (size_t i = 0; i < x.size(); i += 960) p.feed(reinterpret_cast<const cf32*>(x.data() + i), (int)std::min<size_t>(960, x.size() - i));
            p.stop();
        }
        const std::string base = od + "/" + stem(argv[2]) + "_" + argv[3];
        writeWav(base + "_notch_off.wav", y[0], 48000); writeWav(base + "_notch_on.wav", y[1], 48000);
        FILE* csv = std::fopen((base + ".csv").c_str(), "w");
        // the whistles: wherever the notch said it acted (to the nearest 100 Hz), else the 5 / 9 / 10 kHz grid
        std::vector<double> cs;
        for (float h : hz) if (h != 0.0f) { const double c = std::round(std::fabs(h) / 100.0) * 100.0; if (std::find(cs.begin(), cs.end(), c) == cs.end()) cs.push_back(c); }
        if (cs.empty()) cs = { 5000.0, 9000.0, 10000.0 };
        FILE* spec = std::fopen((base + "_spec.csv").c_str(), "w");
        const Figures F = compare(y[0], y[1], 48000, csv, (mode == M::ECSS_U || mode == M::ECSS_L) ? bw : bw / 2, cs, spec);
        if (spec) std::fclose(spec);
        std::printf("whistle centres:"); for (double c : cs) std::printf(" %.0f", c); std::printf(" Hz\n");
        if (csv) std::fclose(csv);
        FILE* hc = std::fopen((base + "_notchhz.csv").c_str(), "w");
        if (hc) { std::fprintf(hc, "block,notch_hz\n"); for (size_t i = 0; i < hz.size(); ++i) std::fprintf(hc, "%zu,%.1f\n", i, hz[i]); std::fclose(hc); }
        int eng = 0; for (float h : hz) eng += h != 0.0f;
        std::printf("%s %s bw %.0f: %.1f s of audio · notch reported on %.0f %% of blocks\n", argv[2], argv[3], bw, y[1].size() / 48000.0,
                    100.0 * eng / std::max<size_t>(1, hz.size()));
        report(F, y[0], y[1]);
        return 0;
    }
    if (cmd == "wav" && argc >= 4) {
        int rate = 48000; const auto a = readWavMono(argv[2], rate);
        const std::string od = argv[3];
        // the "known tone tracks": a strong-line detector on the audio within 5000 ± 60 Hz (16384-point frames, ≥ 15 dB)
        const int N = 16384, hop = 8192; RealFFT f(N); std::vector<float> in(N); std::vector<cf32> X(N / 2 + 1); std::vector<float> tmp;
        const double bin = (double)rate / N;
        std::vector<std::vector<float>> tracks;
        for (size_t s = 0; s + N <= a.size(); s += hop) {
            for (int i = 0; i < N; ++i) in[i] = a[s + i] * (float)(0.5 - 0.5 * std::cos(2 * M_PI * i / N));
            f.forward(in.data(), X.data());
            std::vector<float> hz;
            for (int pass = 0; pass < 2; ++pass) {   // up to two lines (4978 + 5022 at once)
                int kp = -1; double bp = 0;
                for (int k = (int)(4940 / bin); k <= (int)(5060 / bin); ++k) {
                    bool near = false; for (float h : hz) near |= std::fabs(k * bin - h) < 15;
                    if (!near && std::norm(X[k]) > bp) { bp = std::norm(X[k]); kp = k; }
                }
                if (kp < 0) break;
                tmp.clear(); for (int k = kp - 103; k <= kp + 103; ++k) if (std::abs(k - kp) > 7) tmp.push_back(std::norm(X[k]));
                std::nth_element(tmp.begin(), tmp.begin() + tmp.size() / 2, tmp.end());
                if (dB(bp / tmp[tmp.size() / 2]) >= 15) hz.push_back((float)(kp * bin));
            }
            tracks.push_back(hz);
        }
        HetNotch h; h.configure(rate);
        std::vector<float> b = a;
        // the frame analysed at a block boundary ends there: give it the detector's verdict on the frame that ends there
        for (size_t s = 0; s < b.size(); s += hop) {
            // process() files this block, then analyses the 16384 samples ending at its end: that frame's lines
            const bool have = s + hop >= (size_t)N;
            const size_t fi = have ? (s + hop - N) / hop : 0;
            h.setForcedPredictions(have && fi < tracks.size() ? tracks[fi] : std::vector<float>{});
            h.process(b.data() + s, nullptr, (int)std::min<size_t>(hop, b.size() - s));
        }
        const std::string base = od + "/" + stem(argv[2]);
        writeWav(base + "_before.wav", a, rate); writeWav(base + "_after.wav", b, rate);
        FILE* csv = std::fopen((base + ".csv").c_str(), "w");
        const Figures F = compare(a, b, rate, csv);
        if (csv) std::fclose(csv);
        std::printf("%s: %.1f s, audio-only evaluator (tone tracks from a strong-line detector, 5000 ± 60 Hz)\n", argv[2], a.size() / (double)rate);
        report(F, a, b);
        return 0;
    }
    std::fprintf(stderr, "see the header\n");
    return 2;
}
