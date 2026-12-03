// am_autobw_edges — the AM family's AUTO bandwidth on a REAL capture: BOTH edges, once a second (docs/v12/AM-SYNC.md).
//
//   am_autobw_edges <iq.u8> <seconds> [mode=sam|am|sau|sal|amst] [startEdgeHz=7000]
//
// <iq.u8>: rtl_tcp-style unsigned 8-bit I,Q at 48 kHz, the station's carrier at 0 Hz (iqgrab captures). Runs the real
// RxPipeline with AUTO on (the listener's edge = startEdgeHz) and prints, once a second, "t lower upper" in Hz as
// amSyncStatus reports them — the edges the readout shows. Lean (no WAVs, no fixed runs): for byte-for-byte A/B of the
// per-second widths between two builds. ★ SILENT: nothing is played. VIBE_AMAUTO_TRACE=1 adds SyncAm's per-decision trace
// on stderr.
#include "vibedsp.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
using namespace vibedsp;
using M = RxPipeline::Mode;

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: am_autobw_edges <iq.u8> <seconds> [mode] [startEdge]\n"); return 2; }
    const double secs = std::atof(argv[2]);
    const std::string mname = argc > 3 ? argv[3] : "sam";
    const double edge = argc > 4 ? std::atof(argv[4]) : 7000.0;
    const M mode = mname == "am" ? M::AM : mname == "sau" ? M::SAM_U : mname == "sal" ? M::SAM_L : mname == "amst" ? M::AM_STEREO : M::SAM;
    FILE* f = std::fopen(argv[1], "rb"); if (!f) { std::perror(argv[1]); return 1; }
    const size_t n = (size_t)(secs * 48000);
    std::vector<unsigned char> b(2 * n);
    const size_t got = std::fread(b.data(), 2, n, f);
    std::fclose(f);
    std::vector<cf32> z(got);
    for (size_t i = 0; i < got; ++i) z[i] = cf32((b[2 * i] - 127.5f) / 128.f, (b[2 * i + 1] - 127.5f) / 128.f);
    RxPipeline::Callbacks cb; cb.ctx = nullptr; cb.audio = [](void*, const float*, int, int, int) {};
    RxPipeline p; p.setMeasureThread(false);
    p.start(48000, 1024, 20.0, 48000, cb);
    p.setAmAutoBandwidth(true);
    p.setTune(0.0, mode, 2.0 * edge);
    const int blk = 48000 / 50;
    for (size_t i = 0; i < z.size(); i += blk) {
        p.feed(z.data() + i, (int)std::min<size_t>(blk, z.size() - i));
        if ((i / blk) % 50 == 49) {
            const auto t = p.amSyncStatus();
            std::printf("%zu %.0f %.0f\n", i / 48000 + 1, t.edgeLoHz, t.edgeHiHz);
        }
    }
    p.stop();
    return 0;
}
