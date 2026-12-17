// test_gpu_pace.cpp — replays scripts/test_gpu_pace.ts's log through gpu_pace.h: the C++ pacer must give the TS pacer's
// head, fraction, quant and ease on every frame (to 1e-9).
#include "gpu_pace.h"
#include <cstdio>
#include <cmath>
int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: test_gpu_pace <log>\n"); return 2; }
    FILE* f = std::fopen(argv[1], "r");
    if (!f) { std::printf("cannot open %s\n", argv[1]); return 2; }
    vibegpu::Pacer P;
    double v[14]; int frames = 0, bad = 0;
    while (true) {
        int got = 0;
        for (int i = 0; i < 14; i++) got += std::fscanf(f, "%lf", &v[i]);
        if (got != 14) break;
        const double ts = v[0], gap = v[1], avail = v[2], k = v[7], c = v[8];
        if (!(k == 1 && c == 0)) P.easeStep(k, c, ts);
        if (avail > 0) P.tick(avail, ts, gap, v[3] != 0, v[4], v[5], v[6] != 0);
        const double got5[5] = { P.uHead, P.scrollFrac, P.uQuantDraw, P.uZA, P.uZB };
        for (int i = 0; i < 5; i++) if (std::fabs(got5[i] - v[9 + i]) > 1e-9) {
            if (bad < 5) std::printf("  frame %d field %d: C++ %.12g TS %.12g\n", frames, i, got5[i], v[9 + i]);
            bad++; break;
        }
        frames++;
    }
    std::fclose(f);
    std::printf("gpu pace: %d frames, %d differ from the TS pacer — %s\n", frames, bad, bad || frames < 5000 ? "FAIL" : "PASS");
    return bad || frames < 5000 ? 1 : 0;
}
