// vibe_rx888_fx3.h — our own Cypress FX3 RAM loader: the boot image parser and the 0xA0 download framing.
// EXPERIMENTAL (V12, 2026-11-30) — docs/v12/RX888.md.
//
// ★★★ WRITTEN FROM CYPRESS's PUBLISHED DOCUMENTS (AN76405 "EZ-USB FX3 Boot Options", the FX3 Programmer's Manual),
//     not from any loader's source. The image format:
//       "CY" · bImageCTL · bImageType (0xB0 = normal firmware with checksum)
//       then sections { dLength (32-bit WORDS), dAddress, dLength × 4 bytes }
//       a section of length 0 ends the list: its dAddress is the ENTRY point, followed by one 32-bit CHECKSUM —
//       the 32-bit sum of every data word of every section.
//     bImageCTL bit 0 set = "data image, do not execute" — refused here (we only ever want firmware that runs).
//     The ROM bootloader takes each section in RAM through vendor request 0xA0 (OUT), the address split over
//     wValue (low 16) and wIndex (high 16), in pieces of at most 4 KB; a final 0xA0 with no data at the entry
//     address starts it, and the device drops off the bus and comes back under its own VID:PID.
//
// ★ HEADER-ONLY AND HARDWARE-FREE: the control transfer is a function the caller passes in, so the tests run the
//   whole framing against a synthetic image and a fake device (vibeserver/test-rx888.cpp).
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace vibe {
namespace fx3 {

struct Section { uint32_t addr = 0; size_t offset = 0; size_t bytes = 0; };   // offset/bytes into the image buffer
struct Image {
    bool ok = false; std::string err;
    uint8_t ctl = 0, type = 0;
    std::vector<Section> sections;
    uint32_t entry = 0, checksum = 0, computed = 0;
    size_t totalBytes = 0;
};

inline std::string hex32(uint32_t v) { char b[16]; std::snprintf(b, sizeof b, "0x%08x", v); return b; }
inline uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

/** Where a section may load: the FX3's I-TCM (0x0000_0000 – 0x0000_4000) or its SYSMEM (0x4000_0000 – 0x4008_0000,
 *  512 KB). Anything else is not an FX3 RAM image. */
inline bool inFx3Ram(uint32_t addr, size_t bytes) {
    const uint64_t a = addr, e = a + bytes;
    if (e <= 0x4000ull) return true;
    if (a >= 0x40000000ull && e <= 0x40080000ull) return true;
    return false;
}

/** Parse and check an image. Nothing is trusted: lengths are bounded by the buffer, addresses by the FX3's RAM, and
 *  the checksum must match — a truncated download or a wrong file is refused here, before anything reaches a radio. */
inline Image parse(const uint8_t* d, size_t n) {
    Image im;
    if (n < 4 + 12 || d[0] != 'C' || d[1] != 'Y') { im.err = "not an FX3 boot image (no \"CY\" signature)"; return im; }
    im.ctl = d[2]; im.type = d[3];
    if (im.ctl & 0x01) { im.err = "a data image (bImageCTL bit 0), not firmware"; return im; }
    if (im.type != 0xB0) { im.err = "unsupported image type 0x" + std::to_string(im.type) + " (expected 0xB0)"; return im; }
    size_t p = 4;
    uint32_t sum = 0;
    for (int guard = 0; guard < 4096; ++guard) {
        if (p + 8 > n) { im.err = "image truncated in a section header"; return im; }
        const uint32_t words = le32(d + p), addr = le32(d + p + 4);
        p += 8;
        if (words == 0) {
            im.entry = addr;
            if (p + 4 > n) { im.err = "image truncated before its checksum"; return im; }
            im.checksum = le32(d + p);
            p += 4;
            im.computed = sum;
            if (im.checksum != sum) { im.err = "checksum mismatch — the image is damaged"; return im; }
            if (im.sections.empty()) { im.err = "image has no sections"; return im; }
            if (!inFx3Ram(im.entry, 4)) { im.err = "entry point outside the FX3's RAM"; return im; }
            if (p != n) {
                // ★ Trailing bytes are not part of the format; a file that has them is not the file we expect.
                im.err = "unexpected bytes after the checksum"; return im;
            }
            im.ok = true;
            return im;
        }
        const size_t bytes = (size_t)words * 4;
        if (words > (512u * 1024u) / 4 || p + bytes > n) { im.err = "section length runs past the end of the image"; return im; }
        if (!inFx3Ram(addr, bytes)) { im.err = "a section loads outside the FX3's RAM"; return im; }
        for (size_t k = 0; k < bytes; k += 4) sum += le32(d + p + k);
        im.sections.push_back({ addr, p, bytes });
        im.totalBytes += bytes;
        p += bytes;
    }
    im.err = "too many sections";
    return im;
}

/** The control transfer the loader needs: (bRequest, wValue, wIndex, data, len, in) → bytes moved, or < 0. */
using ControlFn = std::function<int(uint8_t req, uint16_t wValue, uint16_t wIndex, uint8_t* data, uint16_t len, bool in)>;
constexpr uint8_t kLoadReq = 0xA0;
constexpr size_t  kChunk   = 4096;

struct LoadResult { bool ok = false; std::string err; size_t written = 0; int chunks = 0; int verified = 0; bool verifySkipped = false; };

/** ★ Write every section (≤ 4 KB a request), optionally read each piece back (the ROM answers 0xA0 IN with RAM
 *  contents; if it STALLs instead, verification is skipped and said so — never a silent pass), then jump to the
 *  entry point. The jump's own transfer may fail as the device drops off the bus: that is expected, not an error. */
inline LoadResult load(const uint8_t* d, const Image& im, const ControlFn& ctl, bool verify = true) {
    LoadResult r;
    if (!im.ok) { r.err = "refusing to load a bad image: " + im.err; return r; }
    std::vector<uint8_t> buf(kChunk), back(kChunk);
    for (const auto& s : im.sections) {
        for (size_t off = 0; off < s.bytes; off += kChunk) {
            const size_t len = std::min(kChunk, s.bytes - off);
            const uint32_t a = s.addr + (uint32_t)off;
            std::memcpy(buf.data(), d + s.offset + off, len);
            const int w = ctl(kLoadReq, (uint16_t)(a & 0xFFFF), (uint16_t)(a >> 16), buf.data(), (uint16_t)len, false);
            if (w != (int)len) { r.err = "RAM write failed at " + hex32(a) + " (" + std::to_string(w) + ")"; return r; }
            r.written += len; r.chunks++;
            if (verify && !r.verifySkipped) {
                const int g = ctl(kLoadReq, (uint16_t)(a & 0xFFFF), (uint16_t)(a >> 16), back.data(), (uint16_t)len, true);
                if (g < 0) r.verifySkipped = true;
                else if (g != (int)len || std::memcmp(back.data(), buf.data(), len) != 0) {
                    r.err = "read-back mismatch at " + hex32(a); return r;
                } else r.verified++;
            }
        }
    }
    (void)ctl(kLoadReq, (uint16_t)(im.entry & 0xFFFF), (uint16_t)(im.entry >> 16), nullptr, 0, false);
    r.ok = true;
    return r;
}

/** A synthetic image for the tests (and nothing else): sections of the given words at the given addresses. */
inline std::vector<uint8_t> build(const std::vector<std::pair<uint32_t, std::vector<uint32_t>>>& secs, uint32_t entry,
                                  uint8_t ctl = 0x1C, bool corruptSum = false) {
    std::vector<uint8_t> o = { 'C', 'Y', ctl, 0xB0 };
    auto put = [&](uint32_t v) { for (int i = 0; i < 4; ++i) o.push_back((uint8_t)(v >> (8 * i))); };
    uint32_t sum = 0;
    for (const auto& s : secs) {
        put((uint32_t)s.second.size()); put(s.first);
        for (uint32_t w : s.second) { put(w); sum += w; }
    }
    put(0); put(entry); put(corruptSum ? sum + 1 : sum);
    return o;
}

}  // namespace fx3
}  // namespace vibe
