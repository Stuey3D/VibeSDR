// ★★ b101 THE WHISTLE NOTCH (vibedsp/het_notch.h) — through the REAL RxPipeline (SyncAm, AGC, resampler).
//
//   1. a neighbour carrier 5 kHz ABOVE (drifting ±15 Hz) on SAM — the whistle falls ≥ 25 dB, 4–6 kHz music (outside
//      ±60 Hz of it) moves < 0.5 dB; the same 5 kHz BELOW; envelope AM;
//   2. ±9 / ±10 kHz neighbours in a wide passband; two neighbours at once (one each side);
//   3. sideband choice: SAM-U does not hear (and so never notches) a neighbour below, SAM-L does;
//   4. NO NEIGHBOUR = BIT-IDENTICAL: the same AM music with the notch on and off, every sample equal (SAM, AM, AM stereo);
//   5. A HELD NOTE WITHOUT A CARRIER BEHIND IT: a 5 kHz note held 20 s in our own programme (a line each side in the IQ,
//      coherent with our carrier) — bit-identical; and two neighbours BOTH on the 5 kHz grid (symmetric, drifting ±3 Hz
//      independently) ARE notched. Two neighbours frequency-locked to < ~0.5 Hz of each other would look like our own
//      programme (coherent) and are left alone — a known limit;
//   6. QSB: the neighbour fades out — the notch lets go; switched off mid-stream — bit-identical from the next block;
//   7. the estimate: output + estimate = the un-notched audio (the shared dial's per-listener "off");
//   8. cost per second of audio.
// ★ SILENT: everything is generated and measured in memory.
#include "vibedsp/vibedsp.h"
#include "vibedsp/het_notch.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <random>
#include <vector>

using namespace vibedsp;
using M = RxPipeline::Mode;
using C = std::complex<double>;
static int pass = 0, fail = 0;
static void ok(bool c, const char* what) { (c ? pass : fail)++; std::printf("   %s %s\n", c ? "ok  " : "FAIL", what); }
static const double FS = 96000.0, FC = 12000.0, AFS = 48000.0;

/** Music-like programme at FS: chords of harmonic notes (to ~7 kHz) changing every 0.25–1.2 s, a little noise; |m| ≤ 1.
 *  `held` > 0 adds a pure note at that frequency for the whole time (a held note / interval signal). */
static std::vector<float> music(double secs, unsigned seed, double held = 0.0, double heldAmp = 0.35) {
    std::mt19937 rng(seed); std::uniform_real_distribution<double> U(0, 1); std::normal_distribution<double> N(0, 1);
    const size_t n = (size_t)(secs * FS);
    std::vector<float> m(n);
    struct Note { double f, ph, a, env, envT; };
    std::vector<Note> notes(4);
    double next = 0; double hp = 0, lpN = 0;
    for (size_t i = 0; i < n; ++i) {
        const double t = i / FS;
        if (t >= next) {
            const double root = 110.0 * std::pow(2.0, std::floor(U(rng) * 24) / 12.0);
            const double iv[4] = { 1.0, 1.2599, 1.4983, 2.0 };
            for (int k = 0; k < 4; ++k) { notes[k].f = root * iv[k] * (U(rng) < 0.3 ? 2 : 1); notes[k].envT = 0.4 + 0.6 * U(rng); notes[k].a = 1.0; }
            next = t + 0.25 + 0.95 * U(rng);
        }
        double v = 0;
        for (auto& nt : notes) {
            nt.env += (nt.envT - nt.env) * (1.0 / (0.02 * FS));
            nt.envT *= 1.0 - 1.0 / (1.5 * FS);   // decay
            nt.ph += 2 * M_PI * nt.f / FS;
            for (int h = 1; h <= 10; ++h) { const double f = nt.f * h; if (f > 7000) break; v += nt.env * std::sin(h * nt.ph) / std::pow(h, 1.1); }
        }
        lpN += 0.3 * (N(rng) - lpN);
        v = 0.12 * v + 0.02 * lpN;
        if (held > 0) { hp += 2 * M_PI * held / FS; v += heldAmp * std::sin(hp); }
        m[i] = (float)v;
    }
    float pk = 0; for (float v : m) pk = std::max(pk, std::fabs(v));
    for (auto& v : m) v *= 0.95f / pk;
    return m;
}
struct Nb { double off, amp, driftHz, driftS; unsigned seed; double fadeAt = -1; };
/** AM at FC (index 0.7) + neighbours (their own programme, index 0.5) + white noise; drift = off + d·sin(2πt/T). */
static std::vector<std::complex<float>> amIq(const std::vector<float>& m, const std::vector<Nb>& nbs, double np = 1e-6) {
    std::mt19937 rng(99); std::normal_distribution<double> N(0, std::sqrt(np / 2));
    std::vector<std::complex<float>> iq(m.size());
    std::vector<std::vector<float>> nm; for (auto& b : nbs) nm.push_back(music(m.size() / FS, b.seed));
    std::vector<double> ph(nbs.size(), 0.0);
    double pc = 0;
    for (size_t i = 0; i < m.size(); ++i) {
        const double t = i / FS;
        pc += 2 * M_PI * FC / FS;
        C v = (1.0 + 0.7 * m[i]) * std::polar(1.0, pc);
        for (size_t k = 0; k < nbs.size(); ++k) {
            const Nb& b = nbs[k];
            const double f = FC + b.off + b.driftHz * std::sin(2 * M_PI * t / b.driftS);
            ph[k] += 2 * M_PI * f / FS;
            double a = b.amp;
            if (b.fadeAt >= 0 && t > b.fadeAt) a *= std::max(0.0, 1.0 - (t - b.fadeAt) / 1.0);
            v += a * (1.0 + 0.5 * nm[k][i]) * std::polar(1.0, ph[k] + 0.3 * k);
        }
        v += C(N(rng), N(rng));
        iq[i] = { (float)v.real(), (float)v.imag() };
    }
    return iq;
}
struct Run { std::vector<float> y; std::vector<float> yr; std::vector<float> est; std::vector<float> notchHz; double cpuS = 0; };
static Run runPipe(const std::vector<std::complex<float>>& iq, M mode, double bw, bool het, double offAtS = -1) {
    Run r;
    struct Ctx { Run* r; RxPipeline* p; } ctx{ &r, nullptr };
    RxPipeline::Callbacks cb; cb.ctx = &ctx;
    cb.audio = [](void* c, const float* pcm, int frames, int ch, int) {
        auto* k = (Ctx*)c;
        int en = 0; const float* e = k->p->hetEstimate(en);
        for (int i = 0; i < frames; ++i) {
            k->r->y.push_back(ch == 2 ? pcm[2 * i] : pcm[i]);
            if (ch == 2) k->r->yr.push_back(pcm[2 * i + 1]);
            k->r->est.push_back(e && i < en ? e[i] : 0.0f);
        }
        k->r->notchHz.push_back(k->p->hetNotchHz());
    };
    RxPipeline p; p.setMeasureThread(false); ctx.p = &p;
    p.start(FS, 1024, 20.0, 48000, cb);
    p.setHetNotch(het);
    p.setLoudnessLevellerBench(true);   // ★ b102 the notch is measured against un-notched runs sample for sample: the loudness
                                        //   leveller (it learns the whistle as programme, so its gain differs by run) stands aside
    p.setTune(FC, mode, bw);
    const auto t0 = std::chrono::steady_clock::now();
    for (size_t i = 0; i < iq.size(); i += 960) {
        if (offAtS > 0 && i >= (size_t)(offAtS * FS) && i < (size_t)(offAtS * FS) + 960) p.setHetNotch(false);
        p.feed(reinterpret_cast<const cf32*>(iq.data() + i), (int)std::min<size_t>(960, iq.size() - i));
    }
    p.stop();
    r.cpuS = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return r;
}
/** Tone and music measures on 16384-point Hann frames from fromS: the strongest line within ±40 Hz of `hz` in A, its power
 *  in A and B (±2 bins), and the 4–6 kHz band power of A and B excluding ±60 Hz around it. */
struct Meas { double toneA = 0, toneB = 0, bandA = 0, bandB = 0; };
static Meas measure(const std::vector<float>& a, const std::vector<float>& b, double fromS, double toS, std::vector<double> hz) {
    const int N = 16384; RealFFT f(N); std::vector<float> in(N); std::vector<cf32> A(N / 2 + 1), Bx(N / 2 + 1);
    Meas m; int frames = 0;
    const double bin = AFS / N;
    for (size_t s = (size_t)(fromS * AFS); s + N <= std::min({ a.size(), b.size(), (size_t)(toS * AFS) }); s += N / 2) {
        for (int i = 0; i < N; ++i) in[i] = a[s + i] * (float)(0.5 - 0.5 * std::cos(2 * M_PI * i / N));
        f.forward(in.data(), A.data());
        for (int i = 0; i < N; ++i) in[i] = b[s + i] * (float)(0.5 - 0.5 * std::cos(2 * M_PI * i / N));
        f.forward(in.data(), Bx.data());
        std::vector<char> ex(N / 2 + 1, 0);
        for (double h : hz) {
            int k0 = (int)((h - 40) / bin), k1 = (int)((h + 40) / bin), kp = k0;
            for (int k = k0; k <= k1; ++k) if (std::norm(A[k]) > std::norm(A[kp])) kp = k;
            for (int k = kp - 2; k <= kp + 2; ++k) { m.toneA += std::norm(A[k]); m.toneB += std::norm(Bx[k]); }
            for (int k = (int)((h - 60) / bin); k <= (int)((h + 60) / bin); ++k) ex[k] = 1;
        }
        for (int k = (int)(4000 / bin); k <= (int)(6000 / bin); ++k) if (!ex[k]) { m.bandA += std::norm(A[k]); m.bandB += std::norm(Bx[k]); }
        ++frames;
    }
    return m;
}
static double dB(double r) { return 10 * std::log10(std::max(r, 1e-30)); }
static bool same(const std::vector<float>& a, const std::vector<float>& b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0);
}
/** One neighbour case: whistle removal and 4–6 kHz music change between 6 s and the end. */
static void caseNb(const char* name, M mode, double bw, const std::vector<Nb>& nbs, std::vector<double> toneHz, double needDb = 25.0) {
    if (const char* only = std::getenv("HET_ONLY")) if (!std::strstr(name, only)) return;   // ★ a bench filter
    const auto m = music(30, 7);
    const auto iq = amIq(m, nbs);
    const Run off = runPipe(iq, mode, bw, false), on = runPipe(iq, mode, bw, true);
    const Meas x = measure(off.y, on.y, 6, 30, toneHz);
    const double rem = dB(x.toneA / x.toneB), mus = dB(x.bandB / x.bandA);
    int engaged = 0; for (float h : on.notchHz) engaged += h != 0.0f;
    if (std::getenv("HET_DEBUG")) {
        const size_t per = on.notchHz.size() / 30;
        for (int sec = 0; sec < 30; ++sec) std::printf("%s%.0f", sec ? " " : "      t/s→Hz: ", on.notchHz[std::min(on.notchHz.size() - 1, sec * per)]);
        std::printf("\n");
    }
    std::printf("      %-34s whistle −%.1f dB · 4–6 kHz music %+.2f dB · notch on %.0f %% of blocks\n", name, rem, mus,
                100.0 * engaged / std::max<size_t>(1, on.notchHz.size()));
    char b[160];
    std::snprintf(b, sizeof b, "%s: the whistle falls ≥ %.0f dB, the music within 0.5 dB", name, needDb);
    ok(rem >= needDb && std::fabs(mus) < 0.5, b);
}

int main() {
    std::printf("── 1. a neighbour 5 kHz away (drifting ±15 Hz over 20 s) ──\n");
    caseNb("SAM, neighbour +5 kHz (−8 dB)", M::SAM, 12000, { { 5000, 0.4, 15, 20, 11 } }, { 5000 });
    caseNb("SAM, neighbour −5 kHz (−8 dB)", M::SAM, 12000, { { -5000, 0.4, 15, 20, 12 } }, { 5000 });
    caseNb("AM (envelope), neighbour +5 kHz", M::AM, 12000, { { 5000, 0.3, 15, 20, 13 } }, { 5000 });
    caseNb("SAM, neighbour +5 kHz weak (−26 dB)", M::SAM, 12000, { { 5000, 0.05, 15, 20, 14 } }, { 5000 }, 20.0);
    std::printf("── 2. ±9 / ±10 kHz, and one each side ──\n");
    caseNb("AM wide, neighbour +9 kHz", M::AM, 20000, { { 9000, 0.3, 10, 15, 15 } }, { 9000 });
    caseNb("SAM wide, neighbour −10 kHz", M::SAM, 22000, { { -10000, 0.3, 10, 15, 16 } }, { 10000 });
    caseNb("SAM, +5015 and −4985 Hz at once", M::SAM, 12000, { { 5015, 0.3, 5, 25, 17 }, { -4985, 0.2, 5, 30, 18 } }, { 5015, 4985 });
    caseNb("AM stereo, neighbour +5 kHz", M::AM_STEREO, 12000, { { 5000, 0.3, 15, 20, 19 } }, { 5000 });
    std::printf("── 3. the detector's sideband ──\n");
    {
        const auto m = music(20, 7);
        const auto iq = amIq(m, { { -5000, 0.4, 15, 20, 21 } });
        const Run offU = runPipe(iq, M::SAM_U, 12000, false), onU = runPipe(iq, M::SAM_U, 12000, true);
        ok(same(offU.y, onU.y), "SAM-U, a neighbour BELOW (not in the reproduced sideband): untouched, bit-identical");
        caseNb("SAM-L, neighbour −5 kHz", M::SAM_L, 12000, { { -5000, 0.4, 15, 20, 21 } }, { 5000 });
        caseNb("SAM-U, neighbour +5 kHz", M::SAM_U, 12000, { { 5000, 0.4, 15, 20, 22 } }, { 5000 });
    }
    std::printf("── 4. no neighbour = bit-identical ──\n");
    {
        const auto m = music(20, 31);
        const auto iq = amIq(m, {});
        for (M md : { M::SAM, M::AM, M::AM_STEREO, M::SAM_U, M::ECSS_L, M::DSB }) {
            const Run a = runPipe(iq, md, 10000, false), b = runPipe(iq, md, 10000, true);
            char t[96]; std::snprintf(t, sizeof t, "mode %d, AM music alone: on = off, every sample (%zu)", (int)md, a.y.size());
            ok(!a.y.empty() && same(a.y, b.y) && same(a.yr, b.yr), t);
        }
    }
    std::printf("── 5. a held note without a carrier behind it ──\n");
    {
        const auto m = music(25, 41, 5000.0, 0.35);   // a 5 kHz note held throughout, ~-12 dB under the carrier per side
        const auto iq = amIq(m, {});
        for (M md : { M::SAM, M::AM }) {
            const Run a = runPipe(iq, md, 12000, false), b = runPipe(iq, md, 12000, true);
            ok(same(a.y, b.y), md == M::SAM ? "SAM: a 5 kHz note held 25 s — untouched (coherent with our carrier)"
                                            : "AM: the same held note — untouched");
        }
        const auto m2 = music(25, 42, 1000.0, 0.5);
        const auto iq2 = amIq(m2, {});
        const Run a = runPipe(iq2, M::SAM, 12000, false), b = runPipe(iq2, M::SAM, 12000, true);
        ok(same(a.y, b.y), "SAM: a loud 1 kHz interval-signal tone held 25 s — untouched");
        caseNb("SAM, two neighbours ON the 5 kHz grid (±3 Hz)", M::SAM, 12000, { { 5000, 0.3, 3, 20, 43 }, { -5000, 0.25, 3, 13, 44 } }, { 5000 }, 20.0);
    }
    std::printf("── 6. QSB and switching off ──\n");
    {
        const auto m = music(24, 51);
        Nb nb{ 5000, 0.4, 10, 20, 52 }; nb.fadeAt = 12.0;   // gone by 13 s
        const auto iq = amIq(m, { nb });
        const Run off = runPipe(iq, M::SAM, 12000, false), on = runPipe(iq, M::SAM, 12000, true);
        // from 15 s the notch must have let go: identical samples
        const size_t from = (size_t)(15.0 * AFS);
        bool eq = on.y.size() == off.y.size() && on.y.size() > from
               && std::memcmp(on.y.data() + from, off.y.data() + from, (on.y.size() - from) * sizeof(float)) == 0;
        ok(eq, "the neighbour fades out (12–13 s): by 15 s the audio is bit-identical again");
        const Run sw = runPipe(iq, M::SAM, 12000, true, 8.0);
        const size_t f2 = (size_t)(8.2 * AFS);
        eq = sw.y.size() == off.y.size() && std::memcmp(sw.y.data() + f2, off.y.data() + f2, (sw.y.size() - f2) * sizeof(float)) == 0;
        ok(eq, "switched off at 8 s: bit-identical from the next block");
        // ★ 7. the estimate: what was subtracted, so out + est = the un-notched audio
        double maxd = 0; size_t nEst = 0;
        for (size_t i = 0; i < std::min(on.y.size(), off.y.size()); ++i) { maxd = std::max(maxd, (double)std::fabs(on.y[i] + on.est[i] - off.y[i])); nEst += on.est[i] != 0.0f; }
        std::printf("      estimate: %zu samples carried one; |out + est − un-notched| ≤ %.2e\n", nEst, maxd);
        ok(nEst > 0 && maxd < 1e-5, "output + estimate = the un-notched audio (the shared dial's per-listener OFF)");
    }
    std::printf("── 8. cost ──\n");
    {
        const auto m = music(20, 61);
        const auto iqN = amIq(m, { { 5000, 0.4, 15, 20, 62 }, { -5020, 0.3, 15, 20, 63 } });
        const auto iqC = amIq(m, {});
        // the whistle notch alone, on the audio + IQ it would see (excludes the pipeline itself)
        HetNotch h; h.configure(AFS);
        std::vector<float> a(960);
        std::vector<cf32> ch(480);
        std::mt19937 rng(5); std::normal_distribution<float> N(0, 0.1f);
        double ph1 = 0, ph2 = 0;
        const auto t0 = std::chrono::steady_clock::now();
        const int blocks = (int)(60.0 * AFS / 960);
        for (int b = 0; b < blocks; ++b) {
            for (int i = 0; i < 480; ++i) {   // a 24 kHz channel: our carrier + two neighbours
                ph1 += 2 * M_PI * 5003 / 24000.0; ph2 -= 2 * M_PI * 4991 / 24000.0;
                ch[i] = cf32(1.0f, 0.0f) + 0.3f * cf32((float)std::cos(ph1), (float)std::sin(ph1)) + 0.2f * cf32((float)std::cos(ph2), (float)std::sin(ph2)) + cf32(N(rng), N(rng)) * 0.01f;
            }
            h.feedIq(ch.data(), 480, 24000.0);
            for (int i = 0; i < 960; ++i) a[i] = N(rng) + 0.3f * (float)std::sin(2 * M_PI * 5003 * (b * 960 + i) / AFS) + 0.2f * (float)std::sin(2 * M_PI * 4991 * (b * 960 + i) / AFS);
            h.process(a.data(), nullptr, 960);
        }
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("      HetNotch with two tones engaged (%d): %.2f ms per second of audio (%.3f %% of a core here)\n", h.activeTones(), s / 60.0 * 1e3, s / 60.0 * 100);
        ok(h.activeTones() == 2, "two neighbours → two cancellers");
        const Run c0 = runPipe(iqC, M::SAM, 10000, false), c1 = runPipe(iqC, M::SAM, 10000, true);
        const Run n0 = runPipe(iqN, M::SAM, 10000, false), n1 = runPipe(iqN, M::SAM, 10000, true);
        std::printf("      SAM pipeline, 20 s: clean off %.3f s / on %.3f s · two neighbours off %.3f s / on %.3f s\n", c0.cpuS, c1.cpuS, n0.cpuS, n1.cpuS);
    }
    std::printf("\n%d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
