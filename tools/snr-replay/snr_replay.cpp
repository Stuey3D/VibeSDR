// snr_replay — off-air IQ through the REAL RxPipeline, printing the meter's DISPLAY SNR (RxPipeline::snrPkDb — SnrPeakMeter,
// `sig.snrPk`) and the CHANNEL SNR (chanSnrDb — `sig.snr`) as the server computes them, per segment.
//
//   snr_replay <iq.u8> <am|usb|lsb|cw> <bw Hz> [seg byte offsets: b0 b1 b2 …]
//
// Input: rtl_tcp-style unsigned 8-bit I,Q at 48 000 pairs/s (IQRATE=… for another) with the dial at 0 Hz — what a VibeServer's RAW IQ OUT
// sends a listener (the 12-byte "RTL0" header already stripped). Segments: the byte offsets where each zoom began
// (the capture script's marks), so the reading can be shown to be the same at every zoom. ★ SILENT: no audio out.
// Build: c++ -O2 -std=c++17 -I<vibedsp> snr_replay.cpp <vibedsp sources> (see the report in the b101-snr-display commit).
#include "vibedsp.h"
#include "voice_clean.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
using namespace vibedsp;
using M = RxPipeline::Mode;
static void audioCb(void*, const float*, int, int, int) {}
int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: snr_replay <iq.u8> <am|usb|lsb|cw> <bw> [segment byte offsets…]\n"); return 2; }
    FILE* f = std::fopen(argv[1], "rb"); if (!f) { std::perror(argv[1]); return 1; }
    std::vector<unsigned char> raw;
    { unsigned char b[1 << 16]; size_t r; while ((r = std::fread(b, 1, sizeof b, f)) > 0) raw.insert(raw.end(), b, b + r); }
    std::fclose(f);
    const std::string mode = argv[2];
    const double bw = std::atof(argv[3]);
    std::vector<long> seg; for (int i = 4; i < argc; ++i) seg.push_back(std::atol(argv[i]) / 2);
    if (seg.empty()) seg.push_back(0);
    const int rate = std::getenv("IQRATE") ? std::atoi(std::getenv("IQRATE")) : 48000;   // ★ the stream's rate (48 k default)
    std::vector<cf32> z(raw.size() / 2);
    for (size_t i = 0; i < z.size(); ++i) z[i] = cf32((raw[2 * i] - 127.5f) / 127.5f, (raw[2 * i + 1] - 127.5f) / 127.5f);
    M m = M::AM;
    if (mode == "usb") m = M::SSB_USB; else if (mode == "lsb") m = M::SSB_LSB; else if (mode == "cw") m = M::CW;
    RxPipeline::Callbacks cb; cb.audio = audioCb;
    RxPipeline p; p.setMeasureThread(false);
    p.start(rate, 1024, 10.0, 48000, cb);
    p.setAmAutoBandwidth(false);
    p.setSnrFlatFrac(0.45);
    // ★ DIALOFF=Hz: the dial's offset from the IQ centre (an IQ grabbed with its centre off the dial)
    p.setTune(std::getenv("DIALOFF") ? std::atof(std::getenv("DIALOFF")) : 0.0, m, bw);
    std::vector<std::vector<float>> per(seg.size()), perCh(seg.size());
    float last = NAN, lastCh = NAN;
    const size_t step = rate / 50;
    for (size_t i = 0; i < z.size(); i += step) {
        p.feed(z.data() + i, (int)std::min(step, z.size() - i));
        const float ch = p.chanSnrDb();
        if (std::isfinite(ch) && ch != lastCh) {
            lastCh = ch;
            size_t s = 0; while (s + 1 < seg.size() && (long)i >= seg[s + 1]) ++s;
            if ((double)(i - seg[s]) / rate > 1.5) perCh[s].push_back(ch);
            std::printf("t=%6.2f s  seg %zu  chanSnr %.1f  (Adaptive NR at slider 75: %.0f %%)\n", (double)i / rate, s, ch,
                        75.0 * VoiceNR::autoFactor(ch));
        }
        const float v = p.snrPkDb();
        if (std::isfinite(v) && v != last) {
            last = v;
            size_t s = 0; while (s + 1 < seg.size() && (long)i >= seg[s + 1]) ++s;
            if ((double)(i - seg[s]) / rate > 1.5) per[s].push_back(v);   // the first 1.5 s of a segment settles
            std::printf("t=%6.2f s  seg %zu  snrPk %.1f\n", (double)i / rate, s, v);
        }
    }
    p.stop();
    for (size_t s = 0; s < per.size(); ++s) {
        auto v = per[s]; if (v.empty()) continue;
        std::sort(v.begin(), v.end());
        std::printf("SEGMENT %zu: n=%zu  median %.1f  p10 %.1f  p90 %.1f\n", s, v.size(), v[v.size() / 2], v[v.size() / 10], v[v.size() * 9 / 10]);
    }
    for (size_t s = 0; s < perCh.size(); ++s) {
        auto v = perCh[s]; if (v.empty()) continue;
        std::sort(v.begin(), v.end());
        const float m = v[v.size() / 2];
        std::printf("CHAN %zu: n=%zu  median %.1f  p10 %.1f  p90 %.1f  NR@75 %.0f %%\n", s, v.size(), m, v[v.size() / 10], v[v.size() * 9 / 10],
                    75.0 * VoiceNR::autoFactor(m));
    }
    return 0;
}
