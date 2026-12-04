// test-wefax-clean.cpp — b101 WEFAX's chart clean-up (vibe_wefax_clean.h): BAD-LINE REPAIR, chart mode (Stuart 12-04).
// Silent. (The FM tracking filter this also covered was removed 12-04 — no measurable benefit on real weak charts.)
//
//   test-wefax-clean              synthetic: noise bursts across a test chart repaired from the lines either side, every
//                                 good line and a long run untouched, a clean chart untouched
//   test-wefax-clean --repair IN.pgm OUT.pgm   bad-line repair on a saved chart (the gallery's weak charts)
#include "vibe_wefax_clean.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace vibe;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }

static const int W = 1809;
/** The test chart, grey 0 … 1 (row-major, H × W). */
static std::vector<float> testChart(int H, bool grey = false) {
    std::vector<float> g((size_t)H * W, 1.0f);
    for (int y = 0; y < H; ++y) {
        float* r = &g[(size_t)y * W];
        if (grey) {   // imagery: smooth blobs of every shade
            for (int x = 0; x < W; ++x) r[x] = 0.5f + 0.45f * std::sin(x * 0.006f + y * 0.05f) * std::cos(x * 0.0021f - y * 0.031f);
            continue;
        }
        for (int c = 40, k = 0; c < 1150; c += 70, ++k) { const int wd = 1 + k % 4; for (int x = c; x < c + wd; ++x) r[x] = 0.0f; }   // strokes
        for (int x = 1200; x < 1400; ++x) r[x] = ((x - 1200) & 1) ? 1.0f : 0.0f;                           // 1-px pairs
        for (int x = 1400; x < 1600; ++x) r[x] = (((x - 1400) >> 1) & 1) ? 1.0f : 0.0f;                    // 2-px pairs
        for (int x = 1620; x < 1800; ++x) r[x] = (float)(x - 1620) / 180.0f;                               // grey wedge
        if (y % 25 == 12) for (int x = 0; x < 1150; ++x) r[x] = 0.0f;                                     // rules
        if (y % 25 >= 16 && y % 25 <= 22) for (int x = 1000; x < 1040; ++x) r[x] = 0.0f;                  // a black block: two edges
        const int cx = 600, cy = 60; const double rad = 40 + (y % 200 > 100 ? 0 : 0);
        for (int x = 0; x < 1150; ++x) { const double d = std::hypot(x - cx, (y - cy) * 3.0); if (std::fabs(d - rad * 4) < 1.2) r[x] = 0.0f; }   // a curve
    }
    return g;
}

static void badLineRepair() {
    std::printf("── bad-line repair (chart mode): noise bursts of 1–6 lines and one of 15 across a test chart\n");
    const int H = 240;
    const auto g = testChart(H);
    std::vector<uint8_t> truth((size_t)H * W);
    for (size_t i = 0; i < truth.size(); ++i) truth[i] = (uint8_t)std::lround(g[i] * 255);
    { std::vector<uint8_t> t = truth; const int n = repairBadLines(t.data(), W, H);
      ok(n == 0 && t == truth, "a clean chart: nothing repaired, every line bit-identical (" + std::to_string(n) + ")"); }
    std::vector<uint8_t> img = truth; std::vector<uint8_t> isBad(H, 0);
    std::mt19937 rng(4); std::uniform_int_distribution<int> u(0, 255);
    const int bursts[][2] = { { 30, 1 }, { 61, 2 }, { 95, 4 }, { 140, 6 }, { 200, 15 } };
    for (auto& b : bursts) for (int y = b[0]; y < b[0] + b[1]; ++y) { isBad[y] = 1; for (int x = 0; x < W; ++x) img[(size_t)y * W + x] = (uint8_t)u(rng); }
    const std::vector<uint8_t> before = img;
    const int n = repairBadLines(img.data(), W, H);
    int goodChanged = 0, longChanged = 0; double eB = 0, eA = 0; int nb = 0;
    for (int y = 0; y < H; ++y) {
        const bool same = std::memcmp(&img[(size_t)y * W], &before[(size_t)y * W], W) == 0;
        if (!isBad[y] && !same) ++goodChanged;
        if (y >= 200 && y < 215 && !same) ++longChanged;
        if (isBad[y] && y < 200) { ++nb; for (int x = 0; x < W; ++x) { const double d0 = (double)before[(size_t)y * W + x] - truth[(size_t)y * W + x], d1 = (double)img[(size_t)y * W + x] - truth[(size_t)y * W + x]; eB += d0 * d0; eA += d1 * d1; } }
    }
    std::printf("   %d lines repaired (13 short-burst lines); the burst lines' error %.1f → %.1f dB\n", n,
                10 * std::log10(eB / (nb * (double)W) / 65025.0), 10 * std::log10(eA / (nb * (double)W) / 65025.0));
    ok(n == 13 && goodChanged == 0, "the 13 short-burst lines repaired, every good line bit-identical");
    ok(longChanged == 0, "the 15-line run left alone (too long to invent)");
    ok(eA < eB / 4, "the repaired lines are close to the chart (error down ≥ 6 dB)");
}

static bool readPgm(const char* p, std::vector<uint8_t>& px, int& w, int& h) {
    FILE* f = std::fopen(p, "rb"); if (!f) return false;
    char m[3] = {0}; int mx = 0;
    if (std::fscanf(f, "%2s %d %d %d", m, &w, &h, &mx) != 4 || std::strcmp(m, "P5")) { std::fclose(f); return false; }
    std::fgetc(f); px.resize((size_t)w * h);
    const size_t r = std::fread(px.data(), 1, px.size(), f); std::fclose(f); return r == px.size();
}

int main(int argc, char** argv) {
    if (argc >= 4 && !std::strcmp(argv[1], "--repair")) {   // bad-line repair on a saved chart (image domain)
        std::vector<uint8_t> px; int w = 0, h = 0;
        if (!readPgm(argv[2], px, w, h)) { std::printf("cannot read %s\n", argv[2]); return 3; }
        const std::vector<uint8_t> orig = px;
        const int n = repairBadLines(px.data(), (uint32_t)w, (uint32_t)h);
        size_t changed = 0; for (size_t i = 0; i < px.size(); i += (size_t)w) changed += std::memcmp(&px[i], &orig[i], (size_t)w) != 0;
        std::printf("%s: %d of %d lines repaired (%zu lines differ; every other line bit-identical)\n", argv[2], n, h, changed);
        FILE* o = std::fopen(argv[3], "wb"); std::fprintf(o, "P5\n%d %d\n255\n", w, h); std::fwrite(px.data(), 1, px.size(), o); std::fclose(o);
        return 0;
    }
    badLineRepair();
    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
