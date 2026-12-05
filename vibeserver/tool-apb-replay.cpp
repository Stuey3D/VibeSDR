// tool-apb-replay — SSB auto bandwidth (AutoPassband) on a recording, the applied edges printed every 10 ms. SILENT.
//
//   tool-apb-replay wav FILE.wav USERHI [START_S]      a 48 kHz demodulated USB recording (channel 0), straight into
//                                                      AutoPassband (SSB) with the listener's top at USERHI Hz
//   tool-apb-replay iq  FILE.cu8 USERHI [OFFSET_HZ]    rtl_tcp-style u8 IQ at 48 kHz through the REAL RxPipeline, USB,
//                                                      the dial OFFSET_HZ from the centre (default 0), auto on (APB_LSB=1: LSB)
//
// Output: "t loHz hiHz cut fade coreDb" per 10 ms. APB_OUT=FILE also writes the audio that came out (float32, 48 kHz) so
// two builds can be compared sample for sample. ★★★ b101 APB_OPEN=HZ (not with -DAPB_OLD): SSB AUTO opened to HZ as in a
// broadcast band — iq: RxPipeline::setAutoPassbandOpen; wav: AutoPassband measured to HZ with USERHI as its base. Built against an older vibedsp.h (no fade fields) with -DAPB_OLD so
// the same tool A/Bs the old code against the new (b101 fade hold, Stuart 12-04).
#include "vibedsp/vibedsp.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace vibedsp;

static FILE* g_out = nullptr;
static void row(double t, const AutoPassband::Status& s) {
#ifdef APB_OLD
    std::printf("%.2f %.0f %.0f %d 0 nan\n", t, s.loHz, s.hiHz, s.cut ? 1 : 0);
#else
    std::printf("%.2f %.0f %.0f %d %d %.1f\n", t, s.loHz, s.hiHz, s.cut ? 1 : 0, s.fadeHold ? 1 : 0, s.coreDb);
#endif
}

int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: %s wav|iq FILE USERHI [START_S|OFFSET_HZ]\n", argv[0]); return 2; }
    const std::string kind = argv[1];
    if (const char* o = std::getenv("APB_OUT")) g_out = std::fopen(o, "wb");
    const double userHi = std::atof(argv[3]);
    FILE* f = std::fopen(argv[2], "rb");
    if (!f) { std::perror(argv[2]); return 2; }
    std::vector<unsigned char> raw;
    { unsigned char b[1 << 16]; size_t r; while ((r = std::fread(b, 1, sizeof b, f)) > 0) raw.insert(raw.end(), b, b + r); }
    std::fclose(f);
    const int blk = 480;   // 10 ms at 48 kHz
    if (kind == "wav") {
        // a plain PCM16 WAV: find "fmt " and "data"
        size_t p = 12; int ch = 1, rate = 48000; size_t d0 = 0, dn = 0;
        while (p + 8 <= raw.size()) {
            const std::string id((const char*)&raw[p], 4); uint32_t len; std::memcpy(&len, &raw[p + 4], 4);
            if (id == "fmt ") { uint16_t c; uint32_t r; std::memcpy(&c, &raw[p + 10], 2); std::memcpy(&r, &raw[p + 12], 4); ch = c; rate = (int)r; }
            if (id == "data") { d0 = p + 8; dn = std::min<size_t>(len, raw.size() - d0); break; }
            p += 8 + len + (len & 1);
        }
        if (!d0 || rate != 48000) { std::fprintf(stderr, "need a 48 kHz PCM16 WAV\n"); return 2; }
        const double start = argc > 4 ? std::atof(argv[4]) : 0.0;
        const size_t frames = dn / (2 * (size_t)ch);
        std::vector<float> x;
        for (size_t i = (size_t)(start * rate); i < frames; ++i) { int16_t v; std::memcpy(&v, &raw[d0 + 2 * ch * i], 2); x.push_back(v / 32768.0f); }
        AutoPassband a;
#ifndef APB_OLD
        const double open = std::getenv("APB_OPEN") ? std::atof(std::getenv("APB_OPEN")) : 0.0;
        if (open > userHi) { a.configure(AutoPassband::Kind::SSB, rate, open); a.setBase(userHi); }
        else
#endif
        a.configure(AutoPassband::Kind::SSB, rate, userHi);
        for (size_t i = 0; i + blk <= x.size(); i += blk) { a.process(x.data() + i, blk); if (g_out) std::fwrite(x.data() + i, sizeof(float), blk, g_out); row(start + (i + blk) / (double)rate, a.status()); }
        return 0;
    }
#ifdef APB_WAV_ONLY
    return 2;
#else
    const double off = argc > 4 ? std::atof(argv[4]) : 0.0;
    std::vector<cf32> iq(raw.size() / 2);
    for (size_t i = 0; i < iq.size(); ++i) iq[i] = cf32((raw[2 * i] - 127.5f) / 128.0f, (raw[2 * i + 1] - 127.5f) / 128.0f);
    RxPipeline::Callbacks cb; cb.ctx = nullptr;
    cb.audio = [](void*, const float* pcm, int frames, int ch, int) {   // never played; only written with APB_OUT
        if (g_out) std::fwrite(pcm, sizeof(float), (size_t)frames * (size_t)ch, g_out); };
    RxPipeline pl; pl.setMeasureThread(false);
    pl.start(48000.0, 1024, 20.0, 48000, cb);
    pl.setAmAutoBandwidth(true);
#ifndef APB_OLD
    if (const char* o = std::getenv("APB_OPEN")) pl.setAutoPassbandOpen(std::atof(o));
#endif
    pl.setTune(off, std::getenv("APB_LSB") ? RxPipeline::Mode::SSB_LSB : RxPipeline::Mode::SSB_USB, userHi);   // APB_LSB=1: LSB
    for (size_t i = 0; i + blk <= iq.size(); i += blk) { pl.feed(iq.data() + i, blk); row((i + blk) / 48000.0, pl.autoPassbandStatus()); }
    pl.stop();
    return 0;
#endif
}
