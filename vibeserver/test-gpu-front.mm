// test-gpu-front — gpu-front-proto's correctness gate (Mac only). The GPU path against the CPU path it replaces:
//   A. the RX888 half-band (vibe_rx888_dsp.h RealToComplex vs gpufront::R2C): output error, and the gain loop's Stats
//      EXACTLY equal; randomiser off and on; odd-sized buffers (the carried sample).
//   B. the channelizer (Channelizer::feed on the CPU, 3 workers, vs the GPU BatchFft): the bins, and channels cut from
//      them with extract() (causal, as every channel since 60495ce81) — 32-bin at 819 kHz (the comb harness's channel),
//      64-bin and 512-bin channels across the band. A realistic MW band (a carrier on every 9 kHz channel 531–1602 kHz
//      but 819, AM, random levels — scratchpad comb/harness2.cpp). Writes the 819 kHz channel from both paths for the
//      1318 Hz comb check (an2.py).
//   C. end to end: int16 → R2C → channelizer → channels, CPU vs GPU.
// Usage: test-gpu-front [outdir] [seconds]   (pass/fail on −100 dB; prints the figures)
//        test-gpu-front --pace gpu|cpu SECONDS — the live ARRANGEMENT at real time, for a per-thread CPU look (thtop):
//        a "vibe-rx888" converter (CPU: + 3 vibe-rx888-wN slice workers) handing each 4.05 ms transfer to a "vibe-dsp"
//        thread running the channelizer (CPU: + 3 vibe-dsp-fftN workers), as the server does with VIBE_GPU_FRONT unset / =1.
#include "vibedsp/gpu_front.h"
#include "vibe_rx888_dsp.h"
#include "vibe_wide_window.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <pthread.h>
#include <thread>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>
using namespace vibedsp;
// ★ 12-19 Linux too (the Vulkan path): pthread_setname_np takes the thread there, and a name of ≤ 15 characters
static void tname(const char* n) {
#if defined(__APPLE__)
    pthread_setname_np(n);
#else
    char b[16]; std::snprintf(b, sizeof b, "%s", n); pthread_setname_np(pthread_self(), b);
#endif
}
namespace rx = vibe::rx888dsp;

static double db(double e, double p) { return 20.0 * std::log10(std::max(e, 1e-30) / std::max(p, 1e-30)); }
static bool g_ok = true;
static void verdict(const char* what, double e, double p, double lim = -100.0) {
    const double d = db(e, p);
    std::printf("  %-44s max |gpu-cpu| %.3g of peak %.3g = %7.1f dB  %s\n", what, e, p, d, d <= lim ? "ok" : "FAIL");
    if (!(d <= lim)) g_ok = false;
}

struct ChanSpec { int centre, bins, taperDiv; };

static int pace(bool gpu, double secs) {
    if (gpu && !gpufront::enabled()) { std::printf("GPU front not enabled\n"); return 2; }
    const int xfer = 262144;
    std::vector<int16_t> adc((size_t)xfer * 16);
    std::mt19937 rng(3); std::normal_distribution<float> g(0, 1);
    for (size_t i = 0; i < adc.size(); ++i) adc[i] = (int16_t)(9000 * std::sin(i * 0.0313) + 800 * g(rng));
    std::mutex m; std::condition_variable cv; std::deque<std::vector<cf32>> q; bool done = false;
    long long blocks = 0;
    std::thread dsp([&] {
        tname("vibe-dsp");
        Channelizer ch(32768);
        if (gpu) ch.setBatchFft(gpufront::makeBatchFft(32768));
        else ch.setParallel(3, [](int i, void*) { char nm[16]; std::snprintf(nm, sizeof nm, "vibe-dsp-fft%d", i); tname(nm); }, nullptr);
        for (;;) {
            std::vector<cf32> v;
            { std::unique_lock<std::mutex> lk(m); cv.wait(lk, [&] { return !q.empty() || done; }); if (q.empty()) break; v = std::move(q.front()); q.pop_front(); }
            ch.feed(v.data(), (int)v.size(), [&](const cf32* b, int) { ++blocks; (void)b; });
        }
    });
    std::thread conv([&] {
        tname("vibe-rx888");
        rx::RealToComplex r2c; std::unique_ptr<gpufront::R2C> gr;
        if (gpu) gr = gpufront::makeR2C();
        else r2c.setThreads(3, [](int i, void*) { char nm[16]; std::snprintf(nm, sizeof nm, "vibe-rx888-w%d", i); tname(nm); }, nullptr);
        std::vector<float> out((size_t)xfer + 64); rx::Stats st;
        const auto t0 = std::chrono::steady_clock::now();
        const double per = xfer / 64.8e6;
        for (long long i = 0; i < (long long)(secs / per); ++i) {
            std::this_thread::sleep_until(t0 + std::chrono::duration<double>((i + 1) * per));
            const int16_t* in = adc.data() + (size_t)(i % 16) * xfer;
            const float* o = out.data(); int n;
            if (gr) n = gr->process(in, xfer, false, &o, st); else n = r2c.process(in, xfer, out.data(), st);
            std::vector<cf32> v((const cf32*)o, (const cf32*)o + n);
            { std::lock_guard<std::mutex> lk(m); q.push_back(std::move(v)); } cv.notify_one();
        }
        { std::lock_guard<std::mutex> lk(m); done = true; } cv.notify_one();
    });
    conv.join(); dsp.join();
    std::printf("paced %s: %.0f s, %lld blocks (%.1f/s)\n", gpu ? "GPU" : "CPU", secs, blocks, blocks / secs);
    return 0;
}

int main(int argc, char** argv) {
    if (argc > 3 && !std::strcmp(argv[1], "--pace")) {
        const bool gpu = !std::strcmp(argv[2], "gpu");
        if (gpu) setenv("VIBE_GPU_FRONT", "1", 1);
        return pace(gpu, std::atof(argv[3]));
    }
    setenv("VIBE_GPU_FRONT", "1", 1);
    const std::string outdir = argc > 1 ? argv[1] : ".";
    const double secs = argc > 2 ? std::atof(argv[2]) : 2.0;
    if (!gpufront::enabled()) { std::printf("GPU front not enabled\n"); return 2; }

    // ── A + C: the half-band, int16 ADC at 64.8 MS/s ───────────────────────────────────────────────────────────
    {
        const int xfer = 262144, nX = 40;   // 40 RX888 transfers = 162 ms
        std::vector<int16_t> adc((size_t)xfer * nX);
        std::mt19937 rng(3); std::normal_distribution<float> g(0, 1);
        for (size_t i = 0; i < adc.size(); ++i) {
            double v = 9000 * std::sin(i * 0.0313) + 4000 * std::sin(i * 1.4142) + 2500 * std::sin(i * 0.25 * M_PI + 0.3) + 800 * g(rng);
            if (i % 50000 == 7) v = 40000;   // over-range now and then (the Stats' clips)
            adc[i] = (int16_t)std::max(-32768.0, std::min(32767.0, v));
        }
        for (int rnd = 0; rnd <= 1; ++rnd) {
            std::vector<int16_t> in = adc;
            if (rnd) for (auto& x : in) x = rx::derand(x);   // derand is its own inverse: the converter recovers adc
            rx::RealToComplex cpu; cpu.setRandomiser(rnd);
            auto gpu = gpufront::makeR2C();
            if (!gpu) { std::printf("makeR2C failed\n"); return 2; }
            rx::Stats sc, sg;
            std::vector<float> oc((size_t)xfer + 64);
            double e = 0, p = 0; long long nc = 0, ng = 0;
            Channelizer cc(32768), cg(32768); cc.setParallel(3); cg.setBatchFft(gpufront::makeBatchFft(32768));
            const ChanSpec ch[3] = {{-9000, 64, 4}, {1234, 512, 16}, {4097, 64, 4}};
            Channelizer::ExtractCtx xc[3], xg[3];
            std::vector<std::vector<cf32>> refOut(3), gOut(3);
            std::vector<cf32> tmp(512);
            size_t at = 0; int call = 0;
            while (at < in.size()) {
                int n = xfer;
                if (call == 5) n = xfer - 1;                    // odd: one sample carried into the next call
                if (call == 6) n = xfer + 1;
                n = (int)std::min<size_t>((size_t)n, in.size() - at);
                ++call;
                const int a = cpu.process(in.data() + at, n, oc.data(), sc);
                const float* go = nullptr;
                const int b = gpu->process(in.data() + at, n, rnd, &go, sg);
                if (a != b) { std::printf("count mismatch %d vs %d\n", a, b); return 1; }
                for (int i = 0; i < 2 * a; ++i) { e = std::max(e, (double)std::fabs(go[i] - oc[i])); p = std::max(p, (double)std::fabs(oc[i])); }
                nc += a; ng += b;
                cc.feed((const cf32*)oc.data(), a, [&](const cf32* bins, int) {
                    for (int c = 0; c < 3; ++c) { const int k = cc.extract(bins, ch[c].centre, ch[c].bins, tmp.data(), xc[c], cc.blockIndex(), ch[c].taperDiv);
                        refOut[c].insert(refOut[c].end(), tmp.begin(), tmp.begin() + k); } });
                cg.feed((const cf32*)go, b, [&](const cf32* bins, int) {
                    for (int c = 0; c < 3; ++c) { const int k = cg.extract(bins, ch[c].centre, ch[c].bins, tmp.data(), xg[c], cg.blockIndex(), ch[c].taperDiv);
                        gOut[c].insert(gOut[c].end(), tmp.begin(), tmp.begin() + k); } });
                at += (size_t)n;
            }
            std::printf("A. half-band, randomiser %s: %lld complex out\n", rnd ? "ON" : "off", nc);
            verdict("half-band output", e, p);
            const bool st = sc.clips == sg.clips && sc.samples == sg.samples && sc.peak == sg.peak && sc.sum == sg.sum && sc.sumSq == sg.sumSq;
            std::printf("  Stats: clips %llu/%llu samples %llu/%llu peak %d/%d sum %lld/%lld sumSq %llu/%llu  %s\n",
                        (unsigned long long)sc.clips, (unsigned long long)sg.clips, (unsigned long long)sc.samples, (unsigned long long)sg.samples,
                        sc.peak, sg.peak, (long long)sc.sum, (long long)sg.sum, (unsigned long long)sc.sumSq, (unsigned long long)sg.sumSq,
                        st ? "EXACT" : "FAIL");
            if (!st) g_ok = false;
            if (!cg.hasBatchFft()) { std::printf("  GPU FFT dropped!\n"); g_ok = false; }
            std::printf("C. end to end (int16 → half-band → FFT → channel), randomiser %s:\n", rnd ? "ON" : "off");
            for (int c = 0; c < 3; ++c) {
                double ee = 0, pp = 0; const size_t m = std::min(refOut[c].size(), gOut[c].size());
                for (size_t i = 0; i < m; ++i) { ee = std::max(ee, (double)std::abs(gOut[c][i] - refOut[c][i])); pp = std::max(pp, (double)std::abs(refOut[c][i])); }
                char w[96]; std::snprintf(w, sizeof w, "%d-bin channel at bin %d (%zu samples)", ch[c].bins, ch[c].centre, m);
                verdict(w, ee, pp);
            }
        }
    }

    // ── B: the channelizer on a realistic MW band (complex 32.4 MS/s) ─────────────────────────────────────────────
    {
        const double fs = 32.4e6, rf = 16.2e6, tune = 819e3; const int N = 32768; const double bin = fs / N;
        const int cb819 = (int)std::lround((tune - rf) / bin);
        std::vector<ChanSpec> ch = {{cb819, 32, 4}};
        for (int c = 0; c < 8; ++c) ch.push_back({-15000 + c * 517 * 7 + 3, 64, 4});
        for (int c = 0; c < 3; ++c) ch.push_back({-12000 + c * 4001 * 3, 512, 16});
        Channelizer cc(N), cg(N); cc.setParallel(3); cg.setBatchFft(gpufront::makeBatchFft(N));
        // ★★ 12-16 the wide row's dB on the GPU (BatchFft::setRowDb) against vibe_wide_window.h bhPower on the CPU's bins
        const float wScale = 1.0f / ((float)N * (float)N), wCal = -8.0f + vibe::widewin::kCoherentDb;
        cg.setBatchRowDb(true, wScale, wCal);
        double rowDbErr = 0, rowDbOverLvl = -1e9, rowDbTop = -1e9; long long rowDbBlocks = 0, rowDbMissing = 0, rowDbBins = 0, rowDbOver = 0, rowDbDeep = 0;
        std::vector<Channelizer::ExtractCtx> xc(ch.size()), xg(ch.size());
        std::vector<double> ee(ch.size(), 0), pp(ch.size(), 0);
        double eb = 0, pb = 0;
        FILE* fc = std::fopen((outdir + "/cpu_819.cf32").c_str(), "wb");
        FILE* fg = std::fopen((outdir + "/gpu_819.cf32").c_str(), "wb");
        std::mt19937 rng(1); std::normal_distribution<float> g(0, 1);
        struct St { cf32 ph, step; float a; double mf, mph; };
        std::vector<St> st; std::mt19937 r2(7); std::uniform_real_distribution<float> U(0, 1);
        for (int k = 531; k <= 1602; k += 9) { if (std::abs(k * 1e3 - tune) < 1) continue;
            const double fr = (k * 1e3 - rf) / fs * 2 * M_PI; St x; x.ph = cf32(1, 0); x.step = cf32((float)std::cos(fr), (float)std::sin(fr));
            x.a = std::pow(10.0f, (10 + 40 * U(r2)) / 20.0f) / 10.0f; x.mf = 2 * M_PI * (300 + 3000 * U(r2)) / fs; x.mph = 0; st.push_back(x); }
        const int chunk = 131072;   // one RX888 transfer's output
        std::vector<cf32> buf(chunk);
        std::vector<std::vector<cf32>> blocks; std::vector<std::vector<std::vector<cf32>>> outs;
        std::vector<cf32> tmp(512);
        const long long total = (long long)(fs * secs);
        long long nBlocks = 0;
        for (long long t = 0; t < total;) {
            for (int i = 0; i < chunk; ++i, ++t) {
                cf32 s(g(rng), g(rng));
                for (auto& x : st) { s += x.ph * (x.a * (1.0f + 0.5f * (float)std::sin(x.mph))); x.ph *= x.step; x.mph += x.mf; }
                if ((t & 4095) == 0) for (auto& x : st) x.ph /= std::abs(x.ph);
                buf[i] = s;
            }
            // ★★ 12-19 a PIPELINED offload (Vulkan) hands back the PREVIOUS feed's blocks: its reference is the CPU's last feed
            static std::vector<std::vector<cf32>> pB; static std::vector<std::vector<std::vector<cf32>>> pO;
            pB.swap(blocks); pO.swap(outs); blocks.clear(); outs.clear();
            cc.feed(buf.data(), chunk, [&](const cf32* b, int n) {
                blocks.emplace_back(b, b + n);
                outs.emplace_back(ch.size());
                for (size_t c = 0; c < ch.size(); ++c) { const int k = cc.extract(b, ch[c].centre, ch[c].bins, tmp.data(), xc[c], cc.blockIndex(), ch[c].taperDiv);
                    outs.back()[c].assign(tmp.begin(), tmp.begin() + k); }
                std::fwrite(outs.back()[0].data(), sizeof(cf32), outs.back()[0].size(), fc);
            });
            size_t j = 0;
            const bool pipe = cg.batchPipelined();
            const auto& RB = pipe ? pB : blocks; const auto& RO = pipe ? pO : outs;
            cg.feed(buf.data(), chunk, [&](const cf32* b, int n) {
                if (j < RB.size()) for (int k = 0; k < n; ++k) { eb = std::max(eb, (double)std::abs(b[k] - RB[j][k])); pb = std::max(pb, (double)std::abs(RB[j][k])); }
                if (const float* rd = cg.blockRowDb()) {
                    if (j < RB.size()) {
                        // ★ judged down to 10 dB under this block's noise floor (its median): below that the window has
                        //   cancelled nearly everything and the last bit of float rounding is all a dB figure can show
                        static std::vector<float> cpuRow; cpuRow.resize((size_t)n);
                        for (int i = 0; i < n; ++i) cpuRow[(size_t)i] = 10.0f * std::log10(vibe::widewin::bhPower(RB[j].data(), n, (i + n / 2) % n) * wScale + 1e-30f) + wCal;
                        std::vector<float> srt(cpuRow); std::nth_element(srt.begin(), srt.begin() + n / 2, srt.end());
                        const float judgeFrom = srt[(size_t)n / 2] - 10.0f;
                        for (int i = 0; i < n; ++i) {   // the row is fftshifted: row index i = bin (i + n/2) mod n
                            const int k = (i + n / 2) % n;
                            (void)k; const float want = cpuRow[(size_t)i];
                            const double e = std::fabs(rd[i] - want);
                            if (want >= judgeFrom) rowDbErr = std::max(rowDbErr, e); else ++rowDbDeep;
                            ++rowDbBins; if (e > 0.01) { ++rowDbOver; rowDbOverLvl = std::max(rowDbOverLvl, (double)want); }
                            rowDbTop = std::max(rowDbTop, (double)want);
                        }
                        ++rowDbBlocks;
                    }
                } else ++rowDbMissing;
                for (size_t c = 0; c < ch.size(); ++c) {
                    const int k = cg.extract(b, ch[c].centre, ch[c].bins, tmp.data(), xg[c], cg.blockIndex(), ch[c].taperDiv);
                    if (c == 0) std::fwrite(tmp.data(), sizeof(cf32), (size_t)k, fg);
                    if (j < RO.size()) for (int i = 0; i < k && i < (int)RO[j][c].size(); ++i) {
                        ee[c] = std::max(ee[c], (double)std::abs(tmp[(size_t)i] - RO[j][c][(size_t)i])); pp[c] = std::max(pp[c], (double)std::abs(RO[j][c][(size_t)i])); }
                }
                ++j; ++nBlocks;
            });
            if (j != RB.size()) { std::printf("block count mismatch\n"); g_ok = false; }
        }
        std::fclose(fc); std::fclose(fg);
        std::printf("B. channelizer, MW band, %.1f s, %lld blocks (GPU FFT %s)\n", secs, nBlocks, cg.hasBatchFft() ? "on throughout" : "DROPPED");
        if (!cg.hasBatchFft()) g_ok = false;
        verdict("forward FFT bins", eb, pb);
        {   // ★★ 12-16 the wide row's dB: every block, within 0.01 dB of the CPU's window on the CPU's bins
            const bool ok = rowDbMissing == 0 && rowDbBlocks > 0 && rowDbErr <= 0.01;
            std::printf("  %-44s max |gpu-cpu| %.4f dB over %lld blocks (%lld without)  %s\n", "wide row dB (to 10 dB under the floor)",
                        rowDbErr, rowDbBlocks, rowDbMissing, ok ? "ok" : "FAIL");
            std::printf("    bins off by > 0.01 dB: %lld of %lld, the loudest %.1f dB (row peak %.1f); %lld bins > 10 dB under the floor not judged\n",
                        rowDbOver, rowDbBins, rowDbOverLvl, rowDbTop, rowDbDeep);
            if (!ok) g_ok = false;
        }
        for (size_t c = 0; c < ch.size(); ++c) {
            char w[96]; std::snprintf(w, sizeof w, "%d-bin channel at bin %d%s", ch[c].bins, ch[c].centre, c == 0 ? " (819 kHz)" : "");
            verdict(w, ee[c], pp[c]);
        }
    }
    std::printf("%s\n", g_ok ? "PASS" : "FAIL");
    return g_ok ? 0 : 1;
}
