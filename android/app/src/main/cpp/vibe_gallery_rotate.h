// vibe_gallery_rotate.h — ★★ b101 a gallery picture TURNED, made on request (Stuart 12-04: the DWD Pinneberg schedule on
// 7880 kHz is sent turned 90°, so its text runs sideways — "a rotate button" in the item viewer).
//
// ★ /vibeserver/gallery/file/<picture>.png?rot=90|180|270 — clockwise. The saved PNG is decoded (vibe_lrpt_burn.h decodeRgb:
//   our own PNGs, 8-bit grey or RGB), turned and encoded again; applied LAST, so ?strip=1 / ?outline=1 turn with the
//   picture. Nothing is stored: the original is never changed. A grey picture (every WEFAX chart) stays grey (1 channel).
// ★ Bounded as the other burns: decodeRgb refuses past vibelrpt::burn::kMaxPixels.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "vibe_lrpt_burn.h"
#include "vibe_png.h"

namespace vibe {
namespace galrot {

/** "90" → 90; anything but 90 / 180 / 270 → 0 (served as saved). */
inline int degOf(const std::string& q) {
    const int d = std::atoi(q.c_str());
    return d == 90 || d == 180 || d == 270 ? d : 0;
}

/** RGB pixels (w × h) turned `deg` clockwise → `out` (W × H). */
inline void turn(const std::vector<uint8_t>& in, int w, int h, int deg, std::vector<uint8_t>& out, int& W, int& H) {
    W = deg == 180 ? w : h; H = deg == 180 ? h : w;
    out.assign((size_t)W * H * 3, 0);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int X, Y;
            if (deg == 90) { X = h - 1 - y; Y = x; }          // clockwise: the left edge becomes the top
            else if (deg == 180) { X = w - 1 - x; Y = h - 1 - y; }
            else { X = y; Y = w - 1 - x; }                    // 270
            const uint8_t* s = &in[((size_t)y * w + x) * 3];
            uint8_t* d = &out[((size_t)Y * W + X) * 3];
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2];
        }
}

/** `png` turned `deg` clockwise; "" + `err` when it cannot be made (the caller serves the original). */
inline std::string rotated(const std::string& png, int deg, std::string& err) {
    if (deg != 90 && deg != 180 && deg != 270) { err = "no turn"; return {}; }
    int w = 0, h = 0; std::vector<uint8_t> rgb;
    err = vibelrpt::burn::decodeRgb(png, w, h, rgb);
    if (!err.empty()) return {};
    if (w <= 0 || h <= 0) { err = "empty picture"; return {}; }
    std::vector<uint8_t> out; int W = 0, H = 0;
    turn(rgb, w, h, deg, out, W, H);
    rgb.clear(); rgb.shrink_to_fit();
    bool grey = true;
    for (size_t i = 0; grey && i < out.size(); i += 3) grey = out[i] == out[i + 1] && out[i] == out[i + 2];
    std::string o;
    if (grey) {
        std::vector<uint8_t> g((size_t)W * H);
        for (size_t i = 0; i < g.size(); i++) g[i] = out[i * 3];
        o = vibe::png::encode(W, H, 1, g.data(), "VibeSDR: turned " + std::to_string(deg) + " degrees clockwise for viewing");
    } else o = vibe::png::encode(W, H, 3, out.data(), "VibeSDR: turned " + std::to_string(deg) + " degrees clockwise for viewing");
    if (o.empty()) err = "could not encode";
    return o;
}

} // namespace galrot
} // namespace vibe
