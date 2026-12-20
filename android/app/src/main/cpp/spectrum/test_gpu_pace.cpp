// test_gpu_pace.cpp — replays scripts/test_gpu_pace.ts's log through gpu_pace.h: the C++ pacer must give the TS pacer's
// head, fraction, quant and ease on every frame (to 1e-9).
#include "gpu_pace.h"
#include <cstdio>
#include <cmath>
/** ★ 12-20 the row clock against the display, drifting (Moto G35): 30 rows a second must be ~30 draws a second whatever the phase, and no
 *  row the picture shows may be one that arrived since the last draw (rowsRedraw: an arrival alone draws nothing). */
static int driftCheck() {
    int fails = 0;
    for (double vs : { 1000 / 60.0, 1000 / 62.5, 1000 / 120.0 }) for (double want : { 30.0, 60.0, 15.0, 10.0 }) {
        vibegpu::Pacer P;
        double avail = 0, nextRow = 0, drawnHead = -1, drawnAvail = 0; int draws = 0, old = 0, hidden = 0, worst = 0, sec = 0; double secAt = 5000;
        for (double t = 0; t < 120000; t += vs) {
            bool arrived = false;
            while (nextRow <= t) { avail++; arrived = true; nextRow += 1000 / want * 1.0007; }
            P.tick(avail, t, vs, false, 1, want / 1000, true);
            const bool moved = P.uHead != drawnHead, draw = moved || (arrived && vibegpu::rowsRedraw(false));
            if (t > 5000) { draws += draw; old += moved || arrived; sec += draw; }
            if (t >= secAt + 1000) { if (sec > worst) worst = sec; sec = 0; secAt = t; }
            if (draw) { drawnHead = P.uHead; drawnAvail = avail; }
            else if (P.uHead > drawnAvail) hidden++;     // the shown part reaches a row this picture was drawn without
        }
        const bool bad = hidden || worst > want + 2 || draws > 115 * want * 1.02 || draws < 115 * want * 0.95;
        std::printf("  %5.1f Hz, %2.0f rows/s: %.1f draws/s (worst second %d; drawing on arrival too: %.1f)%s\n", 1000 / vs, want, draws / 115.0, worst, old / 115.0, bad ? "  FAIL" : "");
        fails += bad;
    }
    return fails;
}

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
    bad += driftCheck();
    std::printf("gpu pace: %d frames, %d differ from the TS pacer — %s\n", frames, bad, bad || frames < 5000 ? "FAIL" : "PASS");
    return bad || frames < 5000 ? 1 : 0;
}
