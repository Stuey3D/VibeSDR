// bench-nb-twin.cpp — ★★ b101 what the NB TWIN costs (local_sdr_shim.cpp NbTwin): the shared pipeline at an RTL's rate
// (2.4 MS/s and 2.048 MS/s, noise + clicks), and the twin fed its CHANNEL (setChannelInput, the shared pipeline's cb.iq)
// with the listener's blanker flipped. Prints % of one core for each, per mode, and that the twin is doing its job (its
// blank rate, and how far its audio differs from the shared pipeline's). The Opus encode of the twin's
// stream is extra (see the shim's silence-stream note: ~0.4 % of an M-series core for programme). Silent.
#include "vibedsp.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>
using namespace vibedsp;
using M = RxPipeline::Mode;
struct Ctx { RxPipeline* twin = nullptr; bool started = false; M mode = M::SSB_USB; double bw = 0; double twinSec = 0; std::vector<float> a, b; };
static void audioA(void* c, const float* p, int n, int ch, int) { auto* x = (Ctx*)c; for (int i = 0; i < n; i++) x->a.push_back(p[ch == 2 ? 2 * i : i]); }
static void audioB(void* c, const float* p, int n, int ch, int) { auto* x = (Ctx*)c; for (int i = 0; i < n; i++) x->b.push_back(p[ch == 2 ? 2 * i : i]); }
static void iqTap(void* c, const cf32* z, int n, double fs) {
    auto* x = (Ctx*)c;
    if (!x->twin) return;
    if (!x->started) { RxPipeline::Callbacks cb; cb.ctx = c; cb.audio = audioB; x->twin->start(fs, 256, 1.0, 48000, cb); x->started = true;
                       x->twin->setTune(0, x->mode, x->bw); }
    const auto t0 = std::chrono::steady_clock::now();
    x->twin->feed(z, n);
    x->twinSec += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}
int main() {
    for (double rate : { 2400000.0, 2048000.0 })
    for (M mode : { M::SSB_USB, M::AM, M::NFM, M::WFM }) {
        const double bw = mode == M::WFM ? 200000 : mode == M::SSB_USB ? 2700 : mode == M::AM ? 10000 : 12500;
        const double secs = 6.0;
        std::mt19937 rng(1); std::normal_distribution<float> g(0.0f, 0.02f);
        std::vector<cf32> iq((size_t)(rate * secs));
        std::vector<char> hit(iq.size(), 0);
        for (size_t i = 0; i < iq.size(); i++) {
            iq[i] = cf32(g(rng), g(rng));
            if (i % (size_t)(rate / 40) < 2) { iq[i] += cf32(0.9f, -0.9f); hit[i] = 1; }   // 40 clicks a second
        }
        Ctx c;
        RxPipeline base; base.setMeasureThread(false);
        RxPipeline* twin = new RxPipeline(); twin->setChannelInput(true); twin->setMeasureThread(false); twin->setRdsEnabled(false);
        c.twin = twin; c.mode = mode; c.bw = bw;
        RxPipeline::Callbacks cb; cb.ctx = &c; cb.audio = audioA; cb.iq = iqTap;
        base.start(rate, 1024, 10.0, 48000, cb);
        base.setTune(50000, mode, bw);
        base.setNoiseBlanker(false); base.setNoiseBlankerHf(false);
        if (mode == M::WFM) twin->setNoiseBlanker(true); else twin->setNoiseBlankerHf(true);
        const int blk = (int)(rate / 50);
        const auto t0 = std::chrono::steady_clock::now();
        for (size_t i = 0; i + blk <= iq.size(); i += blk) { twin->copyListenerSettings(base); if (mode == M::WFM) twin->setNoiseBlanker(true); else twin->setNoiseBlankerHf(true); base.feed(iq.data() + i, blk); }
        const double all = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const double baseSec = all - c.twinSec;
        auto e = [](const std::vector<float>& v) { double s = 0; for (size_t i = v.size() / 4; i < v.size(); i++) s += (double)v[i] * v[i]; return s / std::max<size_t>(1, v.size() * 3 / 4); };
        double d2 = 0, b2 = 0; const size_t nn = std::min(c.a.size(), c.b.size());
        for (size_t i = nn / 4; i < nn; i++) { const double d = c.b[i] - c.a[i]; d2 += d * d; b2 += (double)c.a[i] * c.a[i]; }
        std::printf("   (twin blanking %.1f %% of its samples; twin−shared difference %.1f dB of the shared audio)\n", twin->noiseBlankRate() * 100, 10 * std::log10(d2 / std::max(b2, 1e-30)));
        std::printf("%.3f MS/s %-4s  shared pipeline %5.2f %%  twin %5.2f %% of one core   audio twin−shared level %+.1f dB (the AGC no longer pumped by clicks)\n",
                    rate / 1e6, mode == M::WFM ? "WFM" : mode == M::SSB_USB ? "USB" : mode == M::AM ? "AM" : "NFM",
                    baseSec / secs * 100, c.twinSec / secs * 100, 10 * std::log10(e(c.b) / std::max(e(c.a), 1e-30)));
        base.stop(); twin->stop(); delete twin;
    }
    return 0;
}
