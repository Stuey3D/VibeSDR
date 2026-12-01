// IQ REPLAY — a captured rtl_tcp (u8) IQ file through the real RxPipeline in WFM, with the stereo
// decoder's state printed twice a second and the stereo audio written to a WAV.
//
// ★ Made for the RSP1A's "mud in the width" on 96.1 (2026-10-30): the captures come off the server's
//   full-rate raw IQ tap (after the capture cleaner and the gain-step smoother, rotated to the VFO),
//   so the station is at 0 Hz.
//
//   vibedsp_iq_replay <file.u8> <rate> [offset Hz] [out.wav] [autoBw Hz, 0 = wide] [chanBins] [fftSize] [bw Hz] [chan.cf32]
//   env: VIBE_REPLAY_BLK=<samples per feed()> (default 65536) · VIBE_REPLAY_NOCEQ=1 · VIBE_REPLAY_NOIMS=1
//
// ★★ b101 (RSP FM, 12-01): STREAMED (an 8 MS/s capture is not loaded whole), the constellation SCATTER printed
//   (the web panel's figure), a SUMMARY line, the listener's channel IQ dumpable for an independent decode, and the
//   FEED SIZE settable — an RSP hands the pipeline one USB packet per call (~0.2-2 ms), an RTL 32 ms, and that
//   difference is what the RSP's strong-station stereo/RDS fault turned out to be (see MultipathMeter).
//
// ★ Taken from v12-rsp-spur (5779e9cab) WITHOUT the spur canceller's argument — that stage is not on this branch.
//
// ★ chanBins > 0 runs the SERVER'S LISTENER PATH: a Channelizer of fftSize over the capture, extract()
//   at the station, and the RxPipeline at chanRate = rate x chanBins / fftSize — what a listener on a
//   shared dial actually hears. chanBins 0 feeds the pipeline the raw capture (the direct path).
#include "../vibedsp.h"
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <vector>
#include <string>

using namespace vibedsp;

struct Cap { std::vector<float> lr; int rate = 48000;
             // ★ The Advanced RDS instrument's own figures (MpxMeasure) — what the web panel shows live.
             //   blendSnrDb() is the LISTENER's pilot-to-guard figure, a different meter: compare like with like.
             float snr = -1, devAvg = -1, devNoise = -1, rdsDev = -1; int snrOk = 0, ber = -1, measured = 0;
             // ★ The constellation's SCATTER — the web panel's constellationVerdict() (main.ts), the same
             //   de-rotate-then-EVM figure, so a replay reads like the live panel.
             float scatter = -1;
             // ★ The channel IQ (cb_.iq) — the listener's DDC output, for an independent decode (cf32 file).
             FILE* chDump = nullptr; double chRate = 0; };
static float scatterOf(const float* xy, int n) {
    double sx = 0, sy = 0;
    for (int i = 0; i < n; ++i) { const double a = std::atan2(xy[2 * i + 1], xy[2 * i]), r2 = xy[2 * i] * xy[2 * i] + xy[2 * i + 1] * xy[2 * i + 1];
                                  sx += r2 * std::cos(2 * a); sy += r2 * std::sin(2 * a); }
    const double rot = (sx || sy) ? -0.5 * std::atan2(sy, sx) : 0, cr = std::cos(rot), sr = std::sin(rot);
    std::vector<double> rx; double sumAbsX = 0, sumY2 = 0;
    for (int i = 0; i < n; ++i) {
        // the wire: ×100, rounded to a signed byte (local_sdr_shim.cpp) — the client sees these
        const double x0 = std::max(-127.0, std::min(127.0, (double)std::lrint(xy[2 * i] * 100.0))), y0 = std::max(-127.0, std::min(127.0, (double)std::lrint(xy[2 * i + 1] * 100.0)));
        if (x0 * x0 + y0 * y0 < 1) continue;
        const double x = x0 * cr - y0 * sr, y = x0 * sr + y0 * cr;
        rx.push_back(x); sumAbsX += std::fabs(x); sumY2 += y * y;
    }
    if (rx.size() < 8) return -1;
    const double m = sumAbsX / rx.size(); double e2 = 0;
    for (double x : rx) e2 += (std::fabs(x) - m) * (std::fabs(x) - m);
    return m < 1 ? -1 : (float)(100.0 * std::sqrt((sumY2 + e2) / rx.size()) / m);
}
static void chIqCb(void* ctx, const cf32* x, int n, double rate) {
    auto* c = (Cap*)ctx; c->chRate = rate; if (c->chDump) std::fwrite(x, sizeof(cf32), (size_t)n, c->chDump);
}
static void extCb(void* ctx, const RxPipeline::Callbacks::RdsExt& x) {
    auto* c = (Cap*)ctx; c->snr = x.mpxSnrDb; c->snrOk = x.snrOk; c->devAvg = x.mpxDevAvgKHz;
    c->devNoise = x.mpxDevNoiseKHz; c->rdsDev = x.rdsDevKHz; c->measured = x.measured;
    if (x.constXY && x.nPts > 0) c->scatter = scatterOf(x.constXY, x.nPts);
}
static void berCb(void* ctx, int pct) { ((Cap*)ctx)->ber = pct; }
static void psCb(void*, uint16_t, const char*) {}
static void audioCb(void* ctx, const float* pcm, int frames, int ch, int rate) {
    auto* c = (Cap*)ctx; c->rate = rate;
    for (int i = 0; i < frames; ++i) { c->lr.push_back(pcm[i * ch]); c->lr.push_back(pcm[i * ch + (ch > 1 ? 1 : 0)]); }
}

static void writeWav(const char* path, const std::vector<float>& lr, int rate) {
    FILE* f = std::fopen(path, "wb"); if (!f) return;
    const unsigned n = (unsigned)lr.size(), bytes = n * 2;
    auto u32 = [&](unsigned v) { std::fwrite(&v, 4, 1, f); }; auto u16 = [&](unsigned short v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, f); u32(16); u16(1); u16(2);
    u32((unsigned)rate); u32((unsigned)rate * 4); u16(4); u16(16); std::fwrite("data", 1, 4, f); u32(bytes);
    for (float v : lr) { const float c = std::max(-1.f, std::min(1.f, v)); const short s = (short)std::lrint(c * 32767.f); std::fwrite(&s, 2, 1, f); }
    std::fclose(f);
}

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: %s file.u8 rate [offset] [out.wav] [autoBw]\n", argv[0]); return 2; }
    const double fs = std::atof(argv[2]), off = argc > 3 ? std::atof(argv[3]) : 0.0;
    const char* wav = argc > 4 ? argv[4] : nullptr;
    const double autoBw = argc > 5 ? std::atof(argv[5]) : 0.0;
    const int chanBins = argc > 6 ? std::atoi(argv[6]) : 0, fftN = argc > 7 ? std::atoi(argv[7]) : 32768;
    const double bwHz = argc > 8 ? std::atof(argv[8]) : 200000.0;
    // ★ STREAMED, half a second at a time: a 20 s capture at 8 MS/s is 320 MB of u8 and 1.3 GB as cf32 —
    //   loading it whole (as this did) is not something to do on a machine someone is working on.
    FILE* f = std::fopen(argv[1], "rb"); if (!f) { std::perror(argv[1]); return 1; }
    const char* chDumpPath = argc > 9 ? argv[9] : nullptr;
    Cap cap; RxPipeline::Callbacks cb; cb.ctx = &cap; cb.audio = audioCb;
    cb.rdsExt = extCb; cb.rdsBer = berCb; cb.rdsPs = psCb; cb.iq = chIqCb;
    if (chDumpPath && *chDumpPath) cap.chDump = std::fopen(chDumpPath, "wb");
    RxPipeline pipe;
    const double rate = chanBins > 0 ? fs * chanBins / fftN : fs;
    const int centreBin = (int)std::lround(off / (fs / fftN));
    const double resid = chanBins > 0 ? off - centreBin * (fs / fftN) : off;
    pipe.setMeasureThread(false);   // ★ inline: every block measured, nothing dropped
    pipe.start(rate, 1024, 20.0, 48000, cb);
    pipe.setDeemphasis(50e-6);
    pipe.setTune(resid, RxPipeline::Mode::WFM, bwHz);
    pipe.setAutoBandwidth(autoBw);
    if (std::getenv("VIBE_REPLAY_NOCEQ")) pipe.setCeq(false);   // ★ A/B the channel equaliser
    if (std::getenv("VIBE_REPLAY_NOIMS")) pipe.setIms(false);
    Channelizer chz(chanBins > 0 ? fftN : 4096);
    Channelizer::ExtractCtx ectx;
    std::vector<cf32> slice((size_t)std::max(chanBins, 1));
    if (chanBins > 0) std::printf("server path: fft %d, chanBins %d -> channel %.0f Hz, bw %.0f\n", fftN, chanBins, rate, bwHz);
    const int blk = (int)(fs * 0.5);
    // ★ VIBE_REPLAY_BLK: the size of each feed() — a radio's own delivery size (an RSP hands over ~1-2 k samples a
    //   callback, an RTL 16-256 k), because per-block work in the chain can behave differently at different sizes.
    const int feedBlk = std::getenv("VIBE_REPLAY_BLK") ? std::max(1, std::atoi(std::getenv("VIBE_REPLAY_BLK"))) : 65536;
    std::vector<unsigned char> u((size_t)blk * 2);
    std::vector<cf32> iq((size_t)blk);
    double sumScat = 0, sumBer = 0, sumBlend = 0; int nStat = 0;
    for (long long o = 0;; o += blk) {
        const int n = (int)(std::fread(u.data(), 2, (size_t)blk, f));
        if (n <= 0) break;
        for (int i = 0; i < n; ++i) iq[i] = cf32((u[2 * i] - 127.5f) / 127.5f, (u[2 * i + 1] - 127.5f) / 127.5f);
        if (chanBins > 0) {
            chz.feed(iq.data(), n, [&](const cf32* bins, int) {
                const int got = chz.extract(bins, centreBin, chanBins, slice.data(), ectx, chz.blockIndex());
                if (got > 0) pipe.feed(slice.data(), got);
            });
        } else
            for (int s = 0; s < n; s += feedBlk) pipe.feed(iq.data() + s, std::min(feedBlk, n - s));
        const double t = (o + n) / fs;
        std::printf("%5.1f s  pilot %s  dev %.2f kHz  blend %.2f  S/N %5.1f  lmrCut %5.0f Hz  wideCost %.1f | INSTR S/N %5.1f%s dev %.1f (noise %.1f) rds %.1f BER %d%% scatter %.0f%% ceq %d mp %.3f/%.3f%s ifBw %.0f\n", t,
                    pipe.pilotLocked() ? "LOCK" : "----", std::fabs(pipe.pilotLockAmp()) * 75.f,
                    pipe.stereoBlend(), pipe.blendSnrDb(), pipe.lmrHiCutHz(), pipe.ifGainDb(),
                    cap.snr, cap.snrOk ? "" : "?", cap.devAvg, cap.devNoise, cap.rdsDev, cap.ber, cap.scatter, pipe.ceqEngaged() ? 1 : 0, pipe.multipathRaw(), pipe.multipathDepth(), pipe.multipathValid() ? "" : "?", pipe.ifBandwidth());
        if (t > 4.0) { sumScat += cap.scatter; sumBer += cap.ber; sumBlend += pipe.lmrHiCutHz(); ++nStat; }
    }
    std::fclose(f);
    if (nStat) std::printf("SUMMARY (after 4 s, %d reads): chFs %.0f  scatter %.1f %%  BER %.1f %%  lmrCut %.0f Hz\n",
                           nStat, cap.chRate, sumScat / nStat, sumBer / nStat, sumBlend / nStat);
    if (cap.chDump) std::fclose(cap.chDump);
    pipe.stop();
    if (wav) writeWav(wav, cap.lr, cap.rate);
    return 0;
}
