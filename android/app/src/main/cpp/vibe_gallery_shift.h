// vibe_gallery_shift.h — ★★ b101 a WEFAX chart SHIFTED and STRAIGHTENED on request (Stuart 12-04: a weak chart the server
// could not align is saved split round its margin bar, or leaning — the viewer's SHIFT and SLANT keys put it right).
//
// ★ /vibeserver/gallery/file/<chart>.png?shift=<px>&slant=<px per 1000 lines> — line y is read from
//   x + shift + round(slant · y / 1000), wrapping round the line (as the finisher's own shift + slant, vibe_wefax_finish.h).
//   Applied FIRST (before ?strip=1 and ?rot=, so a strip or a turn carries it). Nothing is stored: the original is never
//   changed. Only on a WEFAX item (the clients offer it there alone; the server checks the kind too). A grey chart stays grey.
// ★ Bounded as the other burns: decodeRgb refuses past vibelrpt::burn::kMaxPixels; shift / slant are clamped.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "vibe_lrpt_burn.h"
#include "vibe_png.h"

namespace vibe {
namespace galshift {

constexpr int kShiftMax = 8000, kSlantMax = 300;   // src/utils/galleryAlign.ts GALLERY_SHIFT_MAX / GALLERY_SLANT_MAX

/** "120" → 120, clamped to ±max; junk → 0. */
inline int intOf(const std::string& q, int max) {
    if (q.empty()) return 0;
    char* e = nullptr;
    const long v = std::strtol(q.c_str(), &e, 10);
    if (!e || *e) return 0;
    return (int)std::max<long>(-max, std::min<long>(max, v));
}

/** Grey pixels (w × h, 1 byte each) moved in place: line y from x + shift + round(slant·y/1000), wrapping. */
inline void apply(uint8_t* px, int w, int h, int shift, int slant) {
    if (!px || w <= 0) return;
    std::vector<uint8_t> tmp((size_t)w);
    for (int y = 0; y < h; y++) {
        const long long a = (long long)shift + std::llround((double)slant * y / 1000.0);
        const int off = (int)(((a % w) + w) % w);
        if (!off) continue;
        uint8_t* r = px + (size_t)y * w;
        std::copy(r, r + w, tmp.begin());
        for (int x = 0; x < w; x++) r[x] = tmp[(size_t)((x + off) % w)];
    }
}

/** `png` shifted / straightened; "" + `err` when nothing to do or it cannot be made (the caller serves the original). */
inline std::string shifted(const std::string& png, int shift, int slant, std::string& err) {
    if (!shift && !slant) { err = "no shift"; return {}; }
    int w = 0, h = 0; std::vector<uint8_t> rgb;
    err = vibelrpt::burn::decodeRgb(png, w, h, rgb);
    if (!err.empty()) return {};
    if (w <= 0 || h <= 0) { err = "empty picture"; return {}; }
    bool grey = true;
    for (size_t i = 0; grey && i < rgb.size(); i += 3) grey = rgb[i] == rgb[i + 1] && rgb[i] == rgb[i + 2];
    char note[120];
    std::snprintf(note, sizeof note, "VibeSDR: shifted %d px, straightened %d px per 1000 lines for viewing", shift, slant);
    std::string o;
    if (grey) {
        std::vector<uint8_t> g((size_t)w * h);
        for (size_t i = 0; i < g.size(); i++) g[i] = rgb[i * 3];
        rgb.clear(); rgb.shrink_to_fit();
        apply(g.data(), w, h, shift, slant);
        o = vibe::png::encode(w, h, 1, g.data(), note);
    } else {
        for (int c = 0; c < 3; c++) {   // a colour chart (none today): each channel the same way
            std::vector<uint8_t> g((size_t)w * h);
            for (size_t i = 0; i < g.size(); i++) g[i] = rgb[i * 3 + c];
            apply(g.data(), w, h, shift, slant);
            for (size_t i = 0; i < g.size(); i++) rgb[i * 3 + c] = g[i];
        }
        o = vibe::png::encode(w, h, 3, rgb.data(), note);
    }
    if (o.empty()) err = "could not encode";
    return o;
}

} // namespace galshift
} // namespace vibe
