// test-png-read.cpp — ★★ 12-16 vibe_png_read.h: the small PNG reader that tells a real square DAB logo from a wider
// picture padded into a square (NNDAB 7D's 128×128s — soft and letterboxed in the station list; BBC 12B's are real).
// Proven on the real files too (12-16, off the Lenovo's cache): all five 7D squares padded, none of BBC 12B's 14 squares.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "../android/app/src/main/cpp/vibe_png.h"
#include "../android/app/src/main/cpp/vibe_png_read.h"
using namespace vibe;
static int pass = 0, fail = 0;
static void ok(bool c, const char* what) { c ? ++pass : ++fail; std::printf("   %s %s\n", c ? "ok  " : "FAIL", what); }
static std::string pic(int w, int h, int bar, bool art = true) {
    std::vector<uint8_t> px(size_t(w) * h * 3);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        uint8_t* p = &px[(size_t(y) * w + x) * 3];
        const bool inBar = y < bar || y >= h - bar;
        p[0] = inBar || !art ? 0 : uint8_t(x * 7 + y * 3); p[1] = inBar || !art ? 0 : uint8_t(200 - x); p[2] = inBar || !art ? 0 : uint8_t(y * 5);
    }
    return png::encode(w, h, 3, px.data());
}
int main() {
    { // round trip: what the encoder wrote, the reader reads back exactly
        const std::string f = pic(128, 128, 0);
        pngread::Image im;
        bool same = pngread::decode((const uint8_t*)f.data(), f.size(), im) && im.w == 128 && im.h == 128;
        for (int y = 0; same && y < 128; ++y) for (int x = 0; x < 128; ++x)
            if (im.rgb[(size_t(y) * 128 + x) * 3] != uint8_t(x * 7 + y * 3) || im.rgb[(size_t(y) * 128 + x) * 3 + 2] != uint8_t(y * 5)) { same = false; break; }
        ok(same, "round trip: 128×128 RGB read back pixel for pixel");
    }
    const std::string padded = pic(128, 128, 16), full = pic(128, 128, 0), blank = pic(128, 128, 0, false), wide = pic(320, 240, 0);
    auto lb = [](const std::string& f) { return pngread::letterboxed((const uint8_t*)f.data(), f.size()); };
    ok(lb(padded), "a 4:3 picture padded into a square (16-row bars): letterboxed");
    ok(!lb(full), "full-bleed square art: not letterboxed (BBC 12B)");
    ok(!lb(blank), "a blank square: not called letterboxed");
    ok(!lb(wide), "a full 320×240: not letterboxed");
    ok(!lb(pic(128, 128, 4)), "thin 4-row bars: not enough to call it padded");
    // anything odd: false, never a crash
    std::string cut = padded.substr(0, padded.size() / 2), junk(300, '\x55'), bad = padded; bad[40] ^= 0x5a;
    ok(!lb(cut) && !lb(junk) && !lb(std::string()), "truncated, junk, empty: false (the caller keeps the square)");
    pngread::Image im; (void)pngread::decode((const uint8_t*)bad.data(), bad.size(), im); ok(true, "a corrupted stream decodes or refuses without a crash");
    std::string huge = full; huge[16] = 0x7f;   // width 2 billion
    ok(!pngread::decode((const uint8_t*)huge.data(), huge.size(), im), "a 2-billion-pixel header is refused before any work");
    std::printf("\ntest-png-read: %d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
