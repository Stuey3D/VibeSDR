// vibe_strip_burn.h — a gallery picture WITH its SNR strip down the left, made on request (beta98, Stuart 2026-11-28:
// "Downloads: offer the picture with and without the strip").
//
// ★ /vibeserver/gallery/file/<picture>.png?strip=1 — the saved PNG is decoded (vibe_lrpt_burn.h decodeRgb: our own PNGs,
//   8-bit grey or RGB), widened by a strip of kStripPx (or 1/48 of the width, whichever is more) on the LEFT, the record's
//   line groups painted top to bottom in the same colours the clients draw (src/utils/snrColour.ts — the margin over the
//   mode's threshold: red under +3, amber to +6, green from +6), a group with no measure in grey, and a group where OUR
//   side lost capture STRIPED with black (the clients' "ours" marking). Nothing is stored; the plain picture is untouched.
// ★ Bounded as the outline burn: our PNGs only, ≤ vibelrpt::burn::kMaxPixels, one request at a time per connection thread.
#pragma once

#include <string>
#include <vector>

#include "vibe_capture_quality.h"
#include "vibe_lrpt_burn.h"
#include "vibe_png.h"

namespace vibe {
namespace stripburn {

constexpr int kStripPx = 12, kGapPx = 3;

/** The colour (RGB) of one strip byte on scale `sm` — what src/utils/captureQuality.ts stripColour gives. */
inline void colourOf(uint8_t b, const std::string& sm, uint8_t rgb[3]) {
    static const uint8_t red[3] = { 0xe5, 0x48, 0x4d }, amber[3] = { 0xf0, 0xa0, 0x20 }, green[3] = { 0x3d, 0xbb, 0x5f }, grey[3] = { 0x5a, 0x5a, 0x5a };
    const uint8_t* c = grey;
    double thr = 0;
    if (capq::packedHave(b) && capq::scaleThr(sm, thr)) {
        const double m = capq::packedDb(b) - thr;
        c = m < 3 ? red : m < 6 ? amber : green;
    }
    rgb[0] = c[0]; rgb[1] = c[1]; rgb[2] = c[2];
}

/** `png` with the strip `st` (base64url, the record's "st") over its full height. "" + `err` when it cannot be made. */
inline std::string withStrip(const std::string& png, const std::string& st, const std::string& sm, std::string& err) {
    const std::vector<uint8_t> strip = capq::unb64(st);
    if (strip.empty() || strip.size() > capq::kMaxStrip) { err = "no strip"; return {}; }
    int w = 0, h = 0; std::vector<uint8_t> rgb;
    err = vibelrpt::burn::decodeRgb(png, w, h, rgb);
    if (!err.empty()) return {};
    if (w <= 0 || h <= 0) { err = "empty picture"; return {}; }
    const int sw = std::max(kStripPx, w / 48), W = w + sw + kGapPx;
    if ((size_t)W * (size_t)h > vibelrpt::burn::kMaxPixels + (size_t)h * 200) { err = "too big"; return {}; }
    std::vector<uint8_t> out((size_t)W * h * 3, 0x20);   // the gap: a dark rule between strip and picture
    const size_t n = strip.size();
    for (int y = 0; y < h; y++) {
        const size_t g = std::min(n - 1, (size_t)((double)y * n / h));
        uint8_t c[3]; colourOf(strip[g], sm, c);
        // ★ one lost line in a tall picture is still seen: a pixel row either side of a lost group is striped too
        auto lostAt = [&](int yy) { if (yy < 0 || yy >= h) return false; return capq::packedLost(strip[std::min(n - 1, (size_t)((double)yy * n / h))]); };
        const bool lost = lostAt(y) || lostAt(y - 1) || lostAt(y + 1);
        uint8_t* row = &out[(size_t)y * W * 3];
        for (int x = 0; x < sw; x++) {
            // ★ OURS: black diagonal stripes, 3 px wide every 6 — readable on red, amber, green and grey alike
            const bool hatch = lost && ((x + y) % 6) < 3;
            row[x * 3] = hatch ? 0 : c[0]; row[x * 3 + 1] = hatch ? 0 : c[1]; row[x * 3 + 2] = hatch ? 0 : c[2];
        }
        std::memcpy(row + (size_t)(sw + kGapPx) * 3, &rgb[(size_t)y * w * 3], (size_t)w * 3);
    }
    std::string o = vibe::png::encode(W, h, 3, out.data(), "VibeSDR: SNR strip on the left (red weak, amber marginal, green good; striped = capture lost on our side)");
    if (o.empty()) err = "could not encode";
    return o;
}

} // namespace stripburn
} // namespace vibe
