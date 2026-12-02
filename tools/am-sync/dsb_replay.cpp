// dsb_replay — REAL AM recordings through the real RxPipeline: DSB vs SAM vs AM, on the capture as received and with
// the carrier digitally DAMAGED (removed, or 20 dB down) — the case DSB exists for (Stuart 12-02).
//
//   dsb_replay <iq.u8> <seconds> <outdir> [tag]
//
// <iq.u8>: rtl_tcp-style unsigned 8-bit I,Q at 48 000 pairs/s, the carrier at 0 Hz (~/VibeSDR-test-audio/offair-2026-12-02).
// Carrier damage, on the IQ before the receiver sees it (a two-pole complex low-pass at 20 Hz = the carrier ±20 Hz):
//   asis   — as received
//   att20  — z − 0.9·LP(z): the carrier 20 dB down (programme untouched above ~20 Hz)
//   notch  — z − LP(z): the carrier gone (a DSB-SC signal)
// Score — there is no clean original, so the REFERENCE is SAM on the intact capture (the best this receiver does with
// a healthy carrier). Each run's audio is compared with it by magnitude-squared coherence over 300–3500 Hz in 2 s
// windows, as γ²/(1−γ²) dB: "how much of the intact-carrier programme survives". ★ The noise is shared with the
// reference, so the absolute figure flatters every run equally — read it as a ranking, not an S/N. Also printed: how
// much of the time each synchronous detector says it is locked, and DSB's offset readout range.
// WAVs: <outdir>/<tag>_<variant>_<mode>.wav, 48 kHz mono 16-bit, RMS-matched (−20 dBFS), 5–95 s. ★ SILENT: nothing is played.
#include "vibedsp.h"
#include <algorithm>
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
    std::vector<unsigned char> b((size_t)(secs * 48000) * 2);
    const size_t got = std::fread(b.data(), 2, b.size() / 2, f);
    std::fclose(f);
    std::vector<cf32> z(got);
    for (size_t i = 0; i < got; ++i) z[i] = cf32((b[2 * i] - 127.5f) / 127.5f, (b[2 * i + 1] - 127.5f) / 127.5f);
    return z;
}
/** z − (1 − keep)·(the carrier ±20 Hz): the carrier's frequency is found first (an FFT of the first 20 s), the signal
 *  rotated so it sits at 0 Hz, low-passed forwards and backwards (two-pole each way, 20 Hz: zero phase), rotated back. */
static double carrierHz(const std::vector<cf32>& z) {
    const int N = 1 << 20; ComplexFFT fft(N); std::vector<cf32> in(N, cf32(0, 0)), X(N);
    for (int i = 0; i < N && i < (int)z.size(); ++i) in[i] = z[i] * (float)(0.5 - 0.5 * std::cos(2 * M_PI * i / N));
    fft.forward(in.data(), X.data());
    int best = 0; double bp = -1; const int kmax = (int)(200.0 / (48000.0 / N));
    for (int k = -kmax; k <= kmax; ++k) { const double p = std::norm(X[(size_t)((k + N) % N)]); if (p > bp) { bp = p; best = k; } }
    return best * 48000.0 / N;
}
static std::vector<cf32> damage(const std::vector<cf32>& z, float keep, double fc) {
    const float a = (float)(1 - std::exp(-2 * M_PI * 20.0 / 48000.0));
    const double w = 2 * M_PI * fc / 48000.0;
    std::vector<cf32> lp(z.size());
    cf32 s1(0, 0), s2(0, 0);
    for (size_t i = 0; i < z.size(); ++i) {
        const cf32 v = z[i] * cf32((float)std::cos(-w * (double)i), (float)std::sin(-w * (double)i));
        s1 += a * (v - s1); s2 += a * (s1 - s2); lp[i] = s2;
    }
    s1 = s2 = lp.back();
    for (size_t i = z.size(); i-- > 0;) { s1 += a * (lp[i] - s1); s2 += a * (s1 - s2); lp[i] = s2; }
    std::vector<cf32> y(z.size());
    for (size_t i = 0; i < z.size(); ++i) y[i] = z[i] - (1.0f - keep) * lp[i] * cf32((float)std::cos(w * (double)i), (float)std::sin(w * (double)i));
    return y;
}
struct Sink { std::vector<float> mono; };
static void audioCb(void* c, const float* pcm, int frames, int ch, int) {
    auto* s = (Sink*)c;
    for (int i = 0; i < frames; ++i) s->mono.push_back(ch == 2 ? 0.5f * (pcm[2 * i] + pcm[2 * i + 1]) : pcm[i]);
}
struct Lock { double lockedFrac = 0, offMin = 1e9, offMax = -1e9; };
static std::vector<float> run(const std::vector<cf32>& z, M mode, Lock* lk) {
    Sink s; RxPipeline::Callbacks cb; cb.ctx = &s; cb.audio = audioCb;
    RxPipeline p; p.setMeasureThread(false);
    p.start(48000, 1024, 20.0, 48000, cb);
    p.setAmAutoBandwidth(false);
    p.setTune(0.0, mode, 10000);
    const int blk = 960;
    long n = 0, locked = 0;
    for (size_t i = 0; i < z.size(); i += blk) {
        p.feed(z.data() + i, (int)std::min<size_t>(blk, z.size() - i));
        if (i < 3 * 48000) continue;
        const auto st = p.amSyncStatus(); ++n;
        if (getenv("DSB_TRACE") && (i / blk) % 50 == 0)
            std::fprintf(stderr, "    t %5.1f %s lockQ %.2f blend %.2f off %+.2f\n", i / 48000.0, mode == M::DSB ? "dsb" : "sam", st.lockQ, st.blend, st.offsetHz);
        if (st.locked) { ++locked; lk->offMin = std::min<double>(lk->offMin, st.offsetHz); lk->offMax = std::max<double>(lk->offMax, st.offsetHz); }
    }
    lk->lockedFrac = n ? (double)locked / n : 0;
    p.stop();
    return s.mono;
}
static void writeWav(const std::string& path, const std::vector<float>& xin) {
    const size_t s0 = std::min(xin.size(), (size_t)(5 * 48000)), s1 = std::min(xin.size(), (size_t)(95 * 48000));
    std::vector<float> x(xin.begin() + s0, xin.begin() + s1);
    double e = 0; for (float v : x) e += (double)v * v;
    const double rms = std::sqrt(e / std::max<size_t>(1, x.size()));
    const float g = rms > 0 ? (float)(0.1 / rms) : 1.0f;
    FILE* f = std::fopen(path.c_str(), "wb"); if (!f) { std::perror(path.c_str()); return; }
    const unsigned n = (unsigned)x.size(), bytes = n * 2, rate = 48000;
    auto u32 = [&](unsigned v) { std::fwrite(&v, 4, 1, f); }; auto u16 = [&](unsigned short v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, f); u32(16); u16(1); u16(1);
    u32(rate); u32(rate * 2); u16(2); u16(16); std::fwrite("data", 1, 4, f); u32(bytes);
    for (float v : x) { const float c = std::max(-1.f, std::min(1.f, v * g)); const short s = (short)std::lrint(c * 32767.f); std::fwrite(&s, 2, 1, f); }
    std::fclose(f);
}
static std::vector<float> to8k(const std::vector<float>& x) {
    RealFir lp(designLowpass(3800.0 / 48000.0, 400.0 / 48000.0, true), 6);
    std::vector<float> y(x.size() / 6 + 2);
    const int n = lp.process(x.data(), (int)x.size(), y.data());
    y.resize(n); return y;
}
static double coherence(const std::vector<float>& a, const std::vector<float>& b, size_t i0, size_t len, int lag) {
    const int N = 512; static ComplexFFT fft(N); static std::vector<cf32> in(N), A(N), B(N);
    std::vector<cf32> sab(N / 2, cf32(0, 0)); std::vector<double> saa(N / 2, 0), sbb(N / 2, 0);
    for (size_t s = i0; s + N <= i0 + len; s += N / 2) {
        if ((long)s + lag < 0 || s + lag + N > b.size() || s + N > a.size()) break;
        for (int k = 0; k < N; ++k) in[k] = cf32(a[s + k] * (float)(0.5 - 0.5 * std::cos(2 * M_PI * k / N)), 0);
        fft.forward(in.data(), A.data());
        for (int k = 0; k < N; ++k) in[k] = cf32(b[s + lag + k] * (float)(0.5 - 0.5 * std::cos(2 * M_PI * k / N)), 0);
        fft.forward(in.data(), B.data());
        for (int k = 0; k < N / 2; ++k) { sab[k] += A[k] * std::conj(B[k]); saa[k] += std::norm(A[k]); sbb[k] += std::norm(B[k]); }
    }
    double g = 0; int c = 0;
    for (int k = (int)(300.0 / (8000.0 / N)); k <= (int)(3500.0 / (8000.0 / N)); ++k) { g += std::norm(sab[k]) / (saa[k] * sbb[k] + 1e-30); ++c; }
    return g / std::max(1, c);
}

/** ★ The lag that maximises COHERENCE over the first 30 s, among the 6 strongest correlation peaks within ±50 ms.
 *  Correlation alone is fooled by music: on 6130 a beat 18 ms the other way out-correlated the true lag over 180 s and
 *  scored a perfect DSB at −3 dB. (DSB has no Hilbert, so it leads SAM by the Hilbert's ~10 ms.) */
static int bestLag(const std::vector<float>& a, const std::vector<float>& b, int maxLag) {
    const size_t n = std::min(std::min(a.size(), b.size()), (size_t)(30 * 8000)) - maxLag - 1;
    std::vector<std::pair<double, int>> c;
    for (int L = -maxLag; L <= maxLag; ++L) {
        double s = 0, ea = 0, eb = 0;
        for (size_t i = maxLag; i < n; ++i) { const float x = a[i], y = b[i + L]; s += x * y; ea += x * x; eb += y * y; }
        c.push_back({ std::fabs(s) / std::sqrt(ea * eb + 1e-30), L });
    }
    std::vector<std::pair<double, int>> peaks;
    for (size_t k = 1; k + 1 < c.size(); ++k) if (c[k].first >= c[k - 1].first && c[k].first >= c[k + 1].first) peaks.push_back(c[k]);
    std::sort(peaks.rbegin(), peaks.rend());
    double best = -1; int bl = 0;
    for (size_t k = 0; k < peaks.size() && k < 6; ++k) {
        const double g = coherence(a, b, (size_t)(maxLag + 8), n - maxLag - 16, peaks[k].second);
        if (g > best) { best = g; bl = peaks[k].second; }
    }
    return bl;
}

int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: dsb_replay <iq.u8> <seconds> <outdir> [tag]\n"); return 2; }
    const double secs = std::atof(argv[2]);
    const std::string out = argv[3], tag = argc > 4 ? argv[4] : "rec";
    const auto z0 = readU8(argv[1], secs);
    struct Var { const char* name; std::vector<cf32> z; };
    std::vector<Var> vars;
    vars.push_back({ "asis", z0 });
    const double fc = carrierHz(z0);
    std::printf("carrier at %+.2f Hz\n", fc);
    vars.push_back({ "att20", damage(z0, 0.1f, fc) });
    vars.push_back({ "notch", damage(z0, 0.0f, fc) });
    struct Md { const char* id; M m; };
    const Md modes[] = { { "am", M::AM }, { "sam", M::SAM }, { "dsb", M::DSB } };
    Lock lref;
    const auto ref = to8k(run(z0, M::SAM, &lref));
    const double t0 = 3.0, win = 2.0;
    const int nWin = (int)((z0.size() / 48000.0 - t0 - 1.0) / win);
    auto snr = [](double g) { g = std::min(g, 0.9999); return 10 * std::log10(g / (1 - g)); };
    std::printf("%s: %.0f s, reference = SAM on the intact capture (locked %.0f %% of the time)\n", tag.c_str(), z0.size() / 48000.0, 100 * lref.lockedFrac);
    std::printf("  %-6s %-4s %8s %8s %8s   %s\n", "carrier", "mode", "median", "worst10%", "worst", "lock");
    for (auto& v : vars) for (const Md& m : modes) {
        Lock lk;
        const auto y48 = run(v.z, m.m, &lk);
        writeWav(out + "/" + tag + "_" + v.name + "_" + m.id + ".wav", y48);
        const auto y = to8k(y48);
        const int lag = bestLag(y, ref, 400);
        std::vector<double> s;
        for (int k = 0; k < nWin; ++k) s.push_back(snr(coherence(y, ref, (size_t)((t0 + k * win) * 8000), (size_t)(win * 8000), lag)));
        if (getenv("DSB_TRACE")) { std::fprintf(stderr, "  %s %s lag %d:", v.name, m.id, lag); for (double d : s) std::fprintf(stderr, " %.0f", d); std::fprintf(stderr, "\n"); }
        std::sort(s.begin(), s.end());
        char lock[96] = "";
        if (m.m != M::AM) std::snprintf(lock, sizeof lock, "locked %5.1f %%", 100 * lk.lockedFrac);
        if (m.m == M::DSB && lk.offMax >= lk.offMin) { const size_t l = std::strlen(lock); std::snprintf(lock + l, sizeof lock - l, ", offset %+.2f … %+.2f Hz", lk.offMin, lk.offMax); }
        std::printf("  %-6s %-4s %8.2f %8.2f %8.2f   %s\n", v.name, m.id, s[s.size() / 2], s[s.size() / 10], s.front(), lock);
        std::fflush(stdout);
    }
    return 0;
}
