// tool-amauto-trace — ★★ b102 AM AUTO bandwidth (SyncAm::decideWide_) through a recording: the edges over time, and why.
//
//   tool-amauto-trace <iq.cu8> [sam|bin|ssb-usb|ssb-lsb] [bwHz] [dialOffsetHz] [ssbOpenHz]
//
// The REAL RxPipeline on raw u8 IQ (48 kS/s, the dial at 0 Hz unless dialOffsetHz), the live AM chain (SAM, AUTO NOTCH,
// hiss ease, AUTO bandwidth on; VIBE_BC_LIVE words "nb" / "en" add the blanker / electric notch), fed in 0.1 s blocks.
// stdout, one line per 0.5 s of FILE time: "E t lo hi appLo appHi" (AUTO's verdict and the cut actually applied, Hz).
// For SSB the AutoPassband status is printed instead ("E t lo hi" = its low / high edge).
// With VIBE_AMAUTO_TRACE=1 SyncAm's per-decision trace goes to stderr; this tool prints "@ t" markers there every 0.1 s so
// each decision line can be placed in file time. ★ SILENT: nothing is played or written.
#include "vibedsp/vibedsp.h"

#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace vibedsp;
using M = RxPipeline::Mode;

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s iq.cu8 [sam|bin|ssb-usb|ssb-lsb] [bwHz] [dialOffsetHz]\n", argv[0]); return 2; }
    const std::string mode = argc > 2 ? argv[2] : "sam";
    const double bw = argc > 3 ? std::atof(argv[3]) : 9000.0, dial = argc > 4 ? std::atof(argv[4]) : 0.0;
    FILE* f = std::fopen(argv[1], "rb");
    if (!f) { std::perror(argv[1]); return 1; }
    std::vector<uint8_t> raw;
    { uint8_t buf[65536]; size_t g; while ((g = std::fread(buf, 1, sizeof buf, f)) > 0) raw.insert(raw.end(), buf, buf + g); }
    std::fclose(f);
    std::vector<std::complex<float>> iq(raw.size() / 2);
    for (size_t i = 0; i < iq.size(); ++i) iq[i] = { (raw[2 * i] - 127.5f) / 128.0f, (raw[2 * i + 1] - 127.5f) / 128.0f };
    std::string live = "an"; if (const char* e = std::getenv("VIBE_BC_LIVE")) live = e;
    auto has = [&](const char* w) { return (std::string(",") + live + ",").find(std::string(",") + w + ",") != std::string::npos; };
    const bool ssb = mode.rfind("ssb", 0) == 0;
    RxPipeline::Callbacks cb; cb.ctx = nullptr;
    cb.audio = [](void*, const float*, int, int, int) {};
    RxPipeline p; p.setMeasureThread(false);
    p.setHissEase(true);
    p.setHetNotch(has("an")); p.setNoiseBlankerHf(has("nb")); p.setMainsNotch(has("en"), 50);
    p.setAmAutoBandwidth(true);
    p.setBinauralAm(mode == "bin");
    p.setBinauralCoherenceBench(false);
    if (ssb && argc > 5) p.setAutoPassbandOpen(std::atof(argv[5]));   // SSB: AUTO's open ceiling (a broadcast band)
    p.start(48000.0, 1024, 20.0, 48000, cb);
    p.setTune(dial, ssb ? (mode == "ssb-lsb" ? M::SSB_LSB : M::SSB_USB) : M::SAM, ssb ? 2700.0 : bw);
    for (size_t i = 0, k = 0; i < iq.size(); i += 4800, ++k) {
        p.feed(reinterpret_cast<const cf32*>(iq.data() + i), (int)std::min<size_t>(4800, iq.size() - i));
        const double t = (i + 4800) / 48000.0;
        std::fprintf(stderr, "@ %.1f\n", t);
        if (k % 5 == 4) {
            if (ssb) {
                const AutoPassband::Status s = p.autoPassbandStatus();
                std::printf("E %.1f %.0f %.0f\n", t, s.loHz, s.hiHz);
            } else {
                const SyncAm::Status s = p.amSyncStatus();
                std::printf("E %.1f %.0f %.0f %.0f %.0f\n", t, s.edgeLoHz, s.edgeHiHz, s.appLoHz, s.appHiHz);
            }
        }
    }
    p.stop();
    return 0;
}
