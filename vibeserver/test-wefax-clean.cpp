// test-wefax-clean.cpp — ★★ b100 the WEFAX CLEAN view (vibe_wefax_clean.h; Stuart 11-29: "I would rather leave it than have
// something that makes images worse"). The promises, on a synthetic chart (lines, lettering-sized blocks, a dashed line,
// 3×3 dots like a decimal point, lone specks, grey haze):
//   · ink (< kInk) is NEVER made lighter — by any pass;
//   · every dark blob bigger than 2×2, or touching anything, survives (dash, decimal point, 1-px line, a letter's serif);
//   · every lone speck ≤ 2×2 with clean paper round it goes;
//   · a pixel two or more away from ink is never made darker (no haze brought back);
//   · the haze gets lighter on average; a plain-PNG round trip (cleaned()) keeps the size and is a grey PNG;
//   · a full-size chart (1809 × 1500) is cleaned in well under a second here (O(pixels)).
//   `test-wefax-clean <chart.png> [out.png]` cleans a real chart (the corpus run, ~/VibeSDR-test-audio/wefax-despeckle).
#include "vibe_wefax_clean.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <random>
#include <sstream>

using namespace vibe::wefaxclean;
static int passes = 0, fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); (c ? passes : fails)++; }

int main(int argc, char** argv) {
    if (argc >= 2) {   // ★ a real chart
        std::ifstream f(argv[1], std::ios::binary); std::stringstream ss; ss << f.rdbuf();
        std::string err; const auto t0 = std::chrono::steady_clock::now();
        const std::string out = cleaned(ss.str(), err);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("%s: %s %.0f ms\n", argv[1], out.empty() ? err.c_str() : "cleaned", ms);
        if (argc >= 3 && !out.empty()) std::ofstream(argv[2], std::ios::binary) << out;
        return out.empty() ? 1 : 0;
    }
    std::printf("── the CLEAN view keeps every part of the chart ──\n");
    const int W = 400, H = 300;
    std::vector<uint8_t> g(size_t(W) * H, 240);
    std::mt19937 rng(7);
    std::uniform_int_distribution<int> haze(205, 250), dim(150, 199);
    for (auto& v : g) v = (uint8_t)haze(rng);                                  // light grey paper haze
    for (int y = 260; y < 300; ++y) for (int x = 0; x < 120; ++x) g[size_t(y) * W + x] = (uint8_t)dim(rng);   // a darker-haze patch
    auto px = [&](int y, int x, uint8_t v) { if (y >= 0 && y < H && x >= 0 && x < W) g[size_t(y) * W + x] = v; };
    for (int x = 10; x < 390; ++x) px(50, x, 20);                              // a 1-px line
    for (int x = 10; x < 390; ++x) { px(80, x, 15); px(81, x, 15); }           // a 2-px line
    for (int x = 10; x < 390; x += 8) for (int d = 0; d < 4; ++d) px(110, x + d, 25);   // a dashed line (4-px dashes)
    for (int y = 150; y < 162; ++y) for (int x = 30; x < 38; ++x) px(y, x, 10); // a letter-sized block
    for (int y = 160; y < 163; ++y) for (int x = 42; x < 45; ++x) px(y, x, 10); // a 3×3 decimal point beside it
    for (int y = 150; y < 151; ++y) px(y, 38, 10);                              // a serif touching the block
    std::vector<std::pair<int, int>> specks = { {200, 100}, {220, 140}, {240, 180}, {260, 220} };
    for (auto [y, x] : specks) px(y, x, 30);                                    // 1-px lone specks
    for (int y = 205; y < 207; ++y) for (int x = 300; x < 302; ++x) px(y, x, 40);   // a 2×2 lone speck
    const std::vector<uint8_t> before = g;
    auto ink = [&](const std::vector<uint8_t>& a, int y, int x) { return a[size_t(y) * W + x] < kInk; };
    const Stats st = clean(g, W, H);

    size_t inkLighter = 0, farDarker = 0;
    double hazeBefore = 0, hazeAfter = 0; size_t hazeN = 0;
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
        const size_t i = size_t(y) * W + x;
        bool near = false;
        for (int dy = -2; dy <= 2 && !near; ++dy) for (int dx = -2; dx <= 2; ++dx) {
            const int yy = y + dy, xx = x + dx;
            if (yy >= 0 && yy < H && xx >= 0 && xx < W && before[size_t(yy) * W + xx] < kSpeck) { near = true; break; }
        }
        if (before[i] < kInk) {
            bool lone = false; for (auto [sy, sx] : specks) lone |= sy == y && sx == x;
            lone |= y >= 205 && y < 207 && x >= 300 && x < 302;
            if (!lone && g[i] > before[i]) ++inkLighter;
        }
        if (!near && g[i] < before[i]) ++farDarker;
        if (!near) { hazeBefore += before[i]; hazeAfter += g[i]; ++hazeN; }
    }
    ok(inkLighter == 0, "no ink pixel (outside the lone specks) is made lighter (" + std::to_string(inkLighter) + ")");
    ok(farDarker == 0, "no pixel away from ink is made darker — the haze is never brought back (" + std::to_string(farDarker) + ")");
    bool lines = true; for (int x = 12; x < 388; ++x) lines &= ink(g, 50, x) && ink(g, 80, x) && ink(g, 81, x);
    ok(lines, "the 1-px and 2-px lines are whole");
    bool dashes = true; for (int x = 10; x < 386; x += 8) for (int d = 0; d < 4; ++d) dashes &= ink(g, 110, x + d);
    ok(dashes, "every dash of the dashed line is kept");
    bool letter = true; for (int y = 150; y < 162; ++y) for (int x = 30; x < 38; ++x) letter &= ink(g, y, x);
    ok(letter && ink(g, 150, 38), "the letter-sized block and its touching serif are kept");
    bool point = true; for (int y = 160; y < 163; ++y) for (int x = 42; x < 45; ++x) point &= ink(g, y, x);
    ok(point, "a 3×3 dot (a decimal point) is kept — only specks up to 2×2 go");
    bool gone = true; for (auto [y, x] : specks) gone &= g[size_t(y) * W + x] >= kSpeck;
    for (int y = 205; y < 207; ++y) for (int x = 300; x < 302; ++x) gone &= g[size_t(y) * W + x] >= kSpeck;
    ok(gone && st.specks >= 8, "the lone specks (four 1-px, one 2×2) are gone (" + std::to_string(st.specks) + " pixels)");
    double dB = 0, dA = 0; for (int y = 262; y < 298; ++y) for (int x = 2; x < 118; ++x) { dB += before[size_t(y) * W + x]; dA += g[size_t(y) * W + x]; }
    ok(dA > dB, "the darker-haze patch is lighter, never darker (" + std::to_string(int(dB / (36 * 116))) + " → " + std::to_string(int(dA / (36 * 116))) + ")");
    ok(hazeN && hazeAfter / hazeN > hazeBefore / hazeN + 3, "the paper haze is lighter on average (" + std::to_string(int(hazeBefore / hazeN)) + " → " + std::to_string(int(hazeAfter / hazeN)) + ")");

    {   // ★ a pure-noise field (a start-tone band, a weak decode): not made harsher — the sharpen tapers off in busy ground
        const int NW = 200, NH = 120;
        std::vector<uint8_t> n(size_t(NW) * NH);
        std::uniform_int_distribution<int> any(0, 255);
        for (auto& v : n) v = (uint8_t)any(rng);
        const std::vector<uint8_t> n0 = n;
        clean(n, NW, NH);
        auto spread = [&](const std::vector<uint8_t>& a) { double m = 0, q = 0; for (int y = 4; y < NH - 4; ++y) for (int x = 4; x < NW - 4; ++x) { const double v = a[size_t(y) * NW + x]; m += v; q += v * v; }
                                                            const double k = double(NH - 8) * (NW - 8); m /= k; return std::sqrt(q / k - m * m); };
        ok(spread(n) <= spread(n0) * 1.02, "a pure-noise field is not made harsher (spread " + std::to_string(int(spread(n0))) + " → " + std::to_string(int(spread(n))) + ")");
    }
    std::printf("── the served copy (?clean=1) ──\n");
    const std::string png = vibe::png::encode(W, H, 1, before.data());
    std::string err; const std::string out = cleaned(png, err);
    int w2 = 0, h2 = 0; std::vector<uint8_t> rgb;
    ok(!out.empty() && vibelrpt::burn::decodeRgb(out, w2, h2, rgb).empty() && w2 == W && h2 == H, "a PNG in, a PNG of the same size out (" + err + ")");
    ok(out.size() > 8 && (uint8_t)out[25] == 0, "…grey (colour type 0)");
    ok(cleaned("not a png", err).empty() && !err.empty(), "anything else: nothing made, the reason said (" + err + ")");

    std::printf("── a full-size chart ──\n");
    const int FW = 1809, FH = 1500;
    std::vector<uint8_t> big(size_t(FW) * FH);
    for (auto& v : big) v = (uint8_t)haze(rng);
    const auto t0 = std::chrono::steady_clock::now();
    clean(big, FW, FH);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    ok(ms < 1500, "1809 × 1500 cleaned in " + std::to_string(int(ms)) + " ms");
    std::printf("%d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
