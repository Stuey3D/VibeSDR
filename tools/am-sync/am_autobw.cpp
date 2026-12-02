// am_autobw — b101 AM-family AUTO bandwidth on a REAL capture, through the real RxPipeline (docs/v12/AM-SYNC.md §13).
//
//   am_autobw <iq.u8> <seconds> <outdir> <tag> [mode=sam|am|sau|sal|amst] [startEdgeHz=7000]
//
// <iq.u8>: rtl_tcp-style unsigned 8-bit I,Q at 48 kHz, the station's carrier at 0 Hz (iqgrab.py captures). Runs the
// mode at FIXED audio edges 4 / 5 / 7 / 9 kHz (AUTO off) and with AUTO on (starting from startEdgeHz, as a listener who
// had set it by hand), prints the width AUTO chose once a second, and scores every run two ways:
//
//  1. FROM THE AUDIO (what came out): per 1 s, the audio power in 5.5–9 kHz and in 3–5 kHz against 300–3000 Hz.
//     On a short-wave broadcaster whose audio stops near 5 kHz, everything in 5.5–9 kHz is noise and the neighbour's
//     splatter — "what the width let in"; 3–5 kHz is the top of the programme — "what the width kept".
//  2. FROM THE IQ (independent of SyncAm's own estimate): over the WHOLE capture, per 250 Hz band and sideband, the
//     long-term power and the noise floor (the quietest band's long-term power, 1.5–9.5 kHz, either side: white);
//     programme S = what stands above it (mirror-checked), noise + interference = the rest. For each run, per second,
//     the width it played: in-passband S/N = Σ 4S ÷ Σ (N+I both sides) under the edge, and the programme kept
//     (Σ S under the edge ÷ Σ S under 9 kHz). Narrower always wins the first and loses the second; the point of AUTO
//     is to sit at the knee.
// WAVs: <outdir>/<tag>_<mode>_<run>.wav, 48 kHz mono 16-bit, RMS-matched (−20 dBFS). ★ SILENT: nothing is played.
#include "vibedsp.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
using namespace vibedsp;
using M = RxPipeline::Mode;

static std::vector<cf32> readU8(const char* path, double secs) {
    FILE* f = std::fopen(path, "rb"); if (!f) { std::perror(path); std::exit(1); }
    const size_t n = (size_t)(secs * 48000);
    std::vector<unsigned char> b(2 * n);
    const size_t got = std::fread(b.data(), 2, n, f);
    std::fclose(f);
    std::vector<cf32> z(got);
    for (size_t i = 0; i < got; ++i) z[i] = cf32((b[2 * i] - 127.5f) / 128.f, (b[2 * i + 1] - 127.5f) / 128.f);
    return z;
}
struct Sink { std::vector<float> mono; };
static void audioCb(void* c, const float* pcm, int frames, int ch, int) {
    auto* s = (Sink*)c;
    for (int i = 0; i < frames; ++i) s->mono.push_back(ch == 2 ? 0.5f * (pcm[2 * i] + pcm[2 * i + 1]) : pcm[i]);
}
static bool isEcssM(M m) { return m == M::ECSS_U || m == M::ECSS_L; }
// one run: fixed edge (auto off) or auto; edges[] = the edge played each second (auto: AUTO's verdict)
static std::vector<float> run(const std::vector<cf32>& z, M mode, double edge, bool autoOn, std::vector<float>& edges) {
    Sink s; RxPipeline::Callbacks cb; cb.ctx = &s; cb.audio = audioCb;
    RxPipeline p; p.setMeasureThread(false);
    p.start(48000, 1024, 20.0, 48000, cb);
    p.setAmAutoBandwidth(autoOn);
    if (const char* k = getenv("AMA_KEEPDB")) p.setAmAutoKeepDb((float)std::atof(k));
    p.setTune(0.0, mode, isEcssM(mode) ? edge : 2.0 * edge);
    const int blk = 48000 / 50;
    for (size_t i = 0; i < z.size(); i += blk) {
        p.feed(z.data() + i, (int)std::min<size_t>(blk, z.size() - i));
        if ((i / blk) % 50 == 49) {
            const auto t = p.amSyncStatus();
            const float e = !autoOn ? (float)edge : std::max(t.edgeLoHz, t.edgeHiHz);
            edges.push_back(e);
        }
    }
    p.stop();
    return s.mono;
}
static void writeWav(const std::string& path, const std::vector<float>& x) {
    double e = 0; for (float v : x) e += (double)v * v;
    const double rms = std::sqrt(e / std::max<size_t>(1, x.size()));
    const float g = rms > 0 ? (float)(0.1 / rms) : 1.0f;
    FILE* f = std::fopen(path.c_str(), "wb"); if (!f) return;
    const unsigned n = (unsigned)x.size(), bytes = n * 2, rate = 48000;
    auto u32 = [&](unsigned v) { std::fwrite(&v, 4, 1, f); }; auto u16 = [&](unsigned short v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, f); u32(16); u16(1); u16(1);
    u32(rate); u32(rate * 2); u16(2); u16(16); std::fwrite("data", 1, 4, f); u32(bytes);
    for (float v : x) { const float c = std::max(-1.f, std::min(1.f, v * g)); const short q = (short)std::lrint(c * 32767.f); std::fwrite(&q, 2, 1, f); }
    std::fclose(f);
}
// audio band powers per second: [0] 300–3000, [1] 3000–5000, [2] 5500–9000
static std::vector<std::array<double, 3>> audioBands(const std::vector<float>& y) {
    const int N = 4096; ComplexFFT fft(N); std::vector<cf32> in(N), out(N);
    std::vector<std::array<double, 3>> r;
    for (size_t s0 = 0; s0 + 48000 <= y.size(); s0 += 48000) {
        std::array<double, 3> a{0, 0, 0};
        for (size_t s = s0; s + N <= s0 + 48000; s += N / 2) {
            for (int k = 0; k < N; ++k) in[k] = cf32(y[s + k] * (float)(0.5 - 0.5 * std::cos(2 * M_PI * k / N)), 0);
            fft.forward(in.data(), out.data());
            for (int k = 1; k < N / 2; ++k) {
                const double f = k * 48000.0 / N, p = std::norm(out[k]);
                if (f >= 300 && f < 3000) a[0] += p; else if (f >= 3000 && f < 5000) a[1] += p; else if (f >= 5500 && f < 9000) a[2] += p;
            }
        }
        r.push_back(a);
    }
    return r;
}
// the IQ's own per-band truth over the whole capture: S, N+I per side (250 Hz bands from 150 Hz)
struct Truth { std::vector<double> S, Nl, Nu; };
static Truth truthOf(const std::vector<cf32>& z) {
    const int N = 2048; ComplexFFT fft(N); std::vector<cf32> in(N), out(N);
    const double bin = 48000.0 / N; const int nb = 40;   // 150 Hz … 10.15 kHz
    std::vector<std::vector<double>> secL, secU;          // per second, per band
    std::vector<double> accL(nb, 0), accU(nb, 0); int frames = 0;
    for (size_t s = 0; s + N <= z.size(); s += N / 2) {
        for (int k = 0; k < N; ++k) in[k] = z[s + k] * (float)(0.5 - 0.5 * std::cos(2 * M_PI * k / N));
        fft.forward(in.data(), out.data());
        for (int k = 1; k < N / 2; ++k) {
            const double f = k * bin; if (f < 150) continue;
            const int b = (int)((f - 150) / 250); if (b >= nb) break;
            accU[b] += std::norm(out[k]); accL[b] += std::norm(out[N - k]);
        }
        if (++frames == 47) { secL.push_back(accL); secU.push_back(accU); std::fill(accL.begin(), accL.end(), 0); std::fill(accU.begin(), accU.end(), 0); frames = 0; }
    }
    Truth t; t.S.assign(nb, 0); t.Nl.assign(nb, 0); t.Nu.assign(nb, 0);
    std::vector<double> Pl(nb, 0), Pu(nb, 0), Fl(nb), Fu(nb);
    for (int b = 0; b < nb; ++b) {
        std::vector<double> l, u;
        for (size_t i = 0; i < secL.size(); ++i) { l.push_back(secL[i][b]); u.push_back(secU[i][b]); Pl[b] += secL[i][b]; Pu[b] += secU[i][b]; }
        Pl[b] /= secL.size(); Pu[b] /= secU.size();
        std::sort(l.begin(), l.end()); std::sort(u.begin(), u.end());
        Fl[b] = l[l.size() / 20] * 1.3; Fu[b] = u[u.size() / 20] * 1.3;   // p5 of 1 s averages, its bias (~100 dof)
    }
    double cap = 1e300;
    for (int b = 0; b < nb; ++b) { const double f0 = 150 + 250.0 * b; if (f0 >= 1500 && f0 + 250 <= 9500) cap = std::min(cap, std::min(Pl[b], Pu[b])); }
    std::printf("  IQ truth per band (dB over the noise floor; programme S | interference on L / U):\n   ");
    for (int b = 0; b < nb; ++b) {
        // ★ the floor is the quietest band's long-term power (white): a percentile of 1 s averages reads far under it on
        //   these captures, whose noise fades with the carrier (the transmitter's own and reciprocal mixing)
        (void)Fl; (void)Fu;
        const double nl = cap, nu = cap;
        const double a = std::max(0.0, Pl[b] - nl), c = std::max(0.0, Pu[b] - nu);
        const double hi = std::max(a, c), lo = std::min(a, c);
        double S, il = 0, iu = 0;
        if (hi <= 4 * lo) S = 0.5 * (a + c); else { S = lo; (a > c ? il : iu) = hi - lo; }
        t.S[b] = S; t.Nl[b] = nl + il; t.Nu[b] = nu + iu;
        if (b % 2 == 1) std::printf(" %.2gk:%+.0f|%+.0f/%+.0f", (150 + 250.0 * b) / 1000.0, 10 * std::log10(S / nl + 1e-9),
                                    10 * std::log10(il / nl + 1e-9), 10 * std::log10(iu / nu + 1e-9));
    }
    std::printf("\n");
    return t;
}

int main(int argc, char** argv) {
    if (argc < 5) { std::fprintf(stderr, "usage: am_autobw <iq.u8> <seconds> <outdir> <tag> [mode] [startEdge]\n"); return 2; }
    const double secs = std::atof(argv[2]);
    const std::string outdir = argv[3], tag = argv[4], mname = argc > 5 ? argv[5] : "sam";
    const double start = argc > 6 ? std::atof(argv[6]) : 7000.0;
    M mode = M::SAM;
    if (mname == "am") mode = M::AM; else if (mname == "sau") mode = M::SAM_U; else if (mname == "sal") mode = M::SAM_L;
    else if (mname == "amst") mode = M::AM_STEREO; else if (mname == "ecssu") mode = M::ECSS_U; else if (mname == "ecssl") mode = M::ECSS_L;
    const auto z = readU8(argv[1], secs);
    std::printf("%s — %s, %.0f s\n", tag.c_str(), mname.c_str(), z.size() / 48000.0);
    const Truth T = truthOf(z);
    struct R { std::string name; std::vector<float> edges; std::vector<std::array<double, 3>> ab; };
    std::vector<R> runs;
    const double fixed[] = { 4000, 5000, 7000, 9000 };
    for (double e : fixed) {
        if (isEcssM(mode) && e > 6000) continue;
        R r; char nm[32]; std::snprintf(nm, sizeof nm, "fixed%.0fk", e / 1000); r.name = nm;
        const auto y = run(z, mode, e, false, r.edges);
        r.ab = audioBands(y);
        if (e == 7000 || e == 5000) writeWav(outdir + "/" + tag + "_" + mname + "_" + r.name + ".wav", y);
        runs.push_back(r);
    }
    { R r; r.name = "AUTO"; const auto y = run(z, mode, start, true, r.edges); r.ab = audioBands(y);
      writeWav(outdir + "/" + tag + "_" + mname + "_auto.wav", y); runs.push_back(r);
      std::printf("  AUTO's width, once a second (from %.1f kHz):\n   ", start / 1000);
      for (size_t i = 0; i < r.edges.size(); ++i) { std::printf(" %.2g", r.edges[i] / 1000.0); if (i % 30 == 29) std::printf("\n   "); }
      std::printf("\n");
      std::vector<float> s(r.edges.begin() + std::min<size_t>(5, r.edges.size()), r.edges.end()); std::sort(s.begin(), s.end());
      int moves = 0; for (size_t i = 1; i < r.edges.size(); ++i) moves += r.edges[i] != r.edges[i - 1];
      if (!s.empty()) std::printf("  AUTO: median %.2f kHz, range %.2f–%.2f kHz, %d changes in %zu s\n", s[s.size() / 2] / 1000, s.front() / 1000, s.back() / 1000, moves, r.edges.size()); }
    // scores (seconds 5… to skip the start)
    std::printf("  %-9s %9s %9s %10s %10s %9s\n", "run", "edge kHz", "5.5-9k dB", "3-5k dB", "IQ S/N dB", "kept %");
    for (const auto& r : runs) {
        double hiN = 0, top = 0, snr = 0, kept = 0, ed = 0; int n = 0;
        for (size_t i = 5; i < r.ab.size() && i < r.edges.size(); ++i) {
            const auto& a = r.ab[i]; hiN += 10 * std::log10(a[2] / a[0] + 1e-30); top += 10 * std::log10(a[1] / a[0] + 1e-30);
            const double e = r.edges[i]; ed += e;
            double s = 0, nn = 0, sAll = 0;
            for (size_t b = 0; b < T.S.size(); ++b) {
                const double f0 = 150 + 250.0 * b, f1 = f0 + 250;
                if (f1 <= 9000) sAll += T.S[b];
                const double w = f1 <= e ? 1.0 : (f0 < e ? (e - f0) / 250.0 : 0.0);
                const bool one = mode == M::SAM_U || mode == M::ECSS_U || mode == M::SAM_L || mode == M::ECSS_L;
                const double nb = one ? (mode == M::SAM_U || mode == M::ECSS_U ? T.Nu[b] : T.Nl[b]) : 0.25 * (T.Nl[b] + T.Nu[b]);
                s += w * T.S[b]; nn += w * nb;
            }
            snr += 10 * std::log10(s / nn + 1e-30); kept += 100.0 * s / (sAll + 1e-30); ++n;
        }
        if (!n) continue;
        std::printf("  %-9s %9.2f %9.1f %10.1f %10.2f %9.1f\n", r.name.c_str(), ed / n / 1000, hiN / n, top / n, snr / n, kept / n);
    }
}
