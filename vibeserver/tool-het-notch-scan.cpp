// tool-het-notch-scan — ★★ b102 SILENT offline check of the whistle notch on a real capture: RxPipeline in SAM (9 kHz,
// AUTO BW on, whistle notch on — Stuart's live chain), every second the notch's reading (hetNotchHz / tones).
// usage: tool-het-notch-scan iq.cu8 [t0 t1]     (cu8, 48 kS/s, the station at the centre)
#include "vibedsp/vibedsp.h"

#include <complex>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace vibedsp;
using M = RxPipeline::Mode;

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s iq.cu8 [t0 t1]\n", argv[0]); return 2; }
    FILE* f = std::fopen(argv[1], "rb");
    if (!f) { std::perror(argv[1]); return 1; }
    std::vector<uint8_t> raw; { uint8_t b[65536]; size_t g; while ((g = std::fread(b, 1, sizeof b, f)) > 0) raw.insert(raw.end(), b, b + g); }
    std::fclose(f);
    std::vector<std::complex<float>> iq(raw.size() / 2);
    for (size_t i = 0; i < iq.size(); ++i) iq[i] = { (raw[2 * i] - 127.5f) / 128.0f, (raw[2 * i + 1] - 127.5f) / 128.0f };
    const double t0 = argc > 2 ? std::atof(argv[2]) : 0.0, t1 = argc > 3 ? std::atof(argv[3]) : iq.size() / 48000.0;
    RxPipeline p; p.setMeasureThread(false);
    p.setHetNotch(true); p.setAmAutoBandwidth(true);
    RxPipeline::Callbacks cb; cb.audio = [](void*, const float*, int, int, int) {};
    p.start(48000.0, 1024, 20.0, 48000, cb);
    p.setTune(0.0, M::SAM, 9000.0);
    int on = 0, secs = 0;
    for (size_t i = 0; i < iq.size(); i += 4800) {
        p.feed(reinterpret_cast<const cf32*>(iq.data() + i), (int)std::min<size_t>(4800, iq.size() - i));
        const double t = (i + 4800) / 48000.0;
        if ((i / 4800) % 10 == 9 && t >= t0 && t <= t1) {
            ++secs; const float hz = p.hetNotchHz(); const int k = p.hetNotchTones();
            if (k > 0) ++on;
            std::printf("%6.1f s  notch %7.1f Hz  tones %d\n", t, hz, k);
        }
    }
    std::printf("notch engaged %d of %d s\n", on, secs);
    return 0;
}
