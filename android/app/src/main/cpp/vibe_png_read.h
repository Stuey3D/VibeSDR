// vibe_png_read.h — ★★ 12-16 a SMALL, BOUNDED PNG READER, for one question: is this "square" DAB logo really square art,
// or a wider picture shrunk and padded with flat bars? (Stuart 12-16, NNDAB 7D: every station's 128×128 is its 320×240
// artwork shrunk to 128 wide with black or white bars above and below — soft and letterboxed in the station list, while
// the 320×240 of the same art drawn in the same square tile is sharp. BBC 12B's 128×128 are real full-bleed squares.)
//
// ★ NO NEW LIBRARY. A puff-style inflate (RFC 1951: stored, fixed and dynamic Huffman blocks) and the five PNG row
//   filters; grey, RGB, palette, grey+alpha, RGBA; 8-bit (and 1/2/4-bit palette/grey); NOT interlaced (refused).
// ★ BOUNDED: at most kMaxSide² pixels and kMaxOut bytes inflated; every read is range-checked; anything odd returns false
//   and the caller simply keeps its old choice. Runs once per logo object (the caller remembers the verdict).
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace vibe { namespace pngread {

constexpr int kMaxSide = 1024;
constexpr size_t kMaxOut = 8u << 20;

/* ── inflate (after Mark Adler's puff.c, zlib licence) ─────────────────────────────────────────────────────────────── */
struct Inflate {
    const uint8_t* in; size_t inLen, inPos = 0; uint32_t bitBuf = 0; int bitCnt = 0; bool err = false;
    std::vector<uint8_t>& out;
    Inflate(const uint8_t* p, size_t n, std::vector<uint8_t>& o) : in(p), inLen(n), out(o) {}
    int bits(int need) {
        uint32_t v = bitBuf;
        while (bitCnt < need) {
            if (inPos >= inLen) { err = true; return 0; }
            v |= uint32_t(in[inPos++]) << bitCnt; bitCnt += 8;
        }
        bitBuf = v >> need; bitCnt -= need;
        return int(v & ((1u << need) - 1));
    }
    struct Huff { short count[16]; short symbol[320]; };
    int decode(const Huff& h) {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            code |= bits(1); if (err) return -1;
            const int count = h.count[len];
            if (code - count < first) return h.symbol[index + (code - first)];
            index += count; first += count; first <<= 1; code <<= 1;
        }
        return -1;
    }
    static int construct(Huff& h, const short* length, int n) {
        for (int len = 0; len < 16; ++len) h.count[len] = 0;
        for (int s = 0; s < n; ++s) h.count[length[s]]++;
        if (h.count[0] == n) return 0;
        int left = 1;
        for (int len = 1; len < 16; ++len) { left <<= 1; left -= h.count[len]; if (left < 0) return left; }
        short offs[16]; offs[1] = 0;
        for (int len = 1; len < 15; ++len) offs[len + 1] = short(offs[len] + h.count[len]);
        for (int s = 0; s < n; ++s) if (length[s]) h.symbol[offs[length[s]]++] = short(s);
        return left;
    }
    bool codes(const Huff& lencode, const Huff& distcode) {
        static const short lbase[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
        static const short lext[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
        static const short dbase[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
        static const short dext[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
        for (;;) {
            int sym = decode(lencode);
            if (sym < 0 || err) return false;
            if (sym < 256) { if (out.size() >= kMaxOut) return false; out.push_back(uint8_t(sym)); continue; }
            if (sym == 256) return true;
            sym -= 257; if (sym >= 29) return false;
            const int len = lbase[sym] + bits(lext[sym]);
            const int ds = decode(distcode); if (ds < 0 || ds >= 30 || err) return false;
            const size_t dist = size_t(dbase[ds] + bits(dext[ds]));
            if (err || dist > out.size() || out.size() + len > kMaxOut) return false;
            for (int i = 0; i < len; ++i) out.push_back(out[out.size() - dist]);
        }
    }
    bool run() {
        int last;
        do {
            last = bits(1); const int type = bits(2); if (err) return false;
            if (type == 0) {
                bitBuf = 0; bitCnt = 0;
                if (inPos + 4 > inLen) return false;
                const unsigned len = in[inPos] | (in[inPos + 1] << 8), nlen = in[inPos + 2] | (in[inPos + 3] << 8);
                inPos += 4;
                if (len != (~nlen & 0xffff) || inPos + len > inLen || out.size() + len > kMaxOut) return false;
                out.insert(out.end(), in + inPos, in + inPos + len); inPos += len;
            } else if (type == 1) {
                struct Fixed { Huff lc, dc; Fixed() {
                    short l[320]; int s = 0;
                    for (; s < 144; ++s) l[s] = 8; for (; s < 256; ++s) l[s] = 9; for (; s < 280; ++s) l[s] = 7; for (; s < 288; ++s) l[s] = 8;
                    construct(lc, l, 288);
                    for (s = 0; s < 30; ++s) l[s] = 5;
                    construct(dc, l, 30); } };
                static const Fixed fx;   // ★ a function-local static: built once, thread-safe (C++11)
                if (!codes(fx.lc, fx.dc)) return false;
            } else if (type == 2) {
                static const short order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
                const int nlen = bits(5) + 257, ndist = bits(5) + 1, ncode = bits(4) + 4;
                if (err || nlen > 286 || ndist > 30) return false;
                short lengths[320]; int idx;
                for (idx = 0; idx < ncode; ++idx) lengths[order[idx]] = short(bits(3));
                for (; idx < 19; ++idx) lengths[order[idx]] = 0;
                Huff lc, dc;
                if (err || construct(lc, lengths, 19) != 0) return false;
                idx = 0;
                while (idx < nlen + ndist) {
                    int sym = decode(lc); if (sym < 0 || err) return false;
                    if (sym < 16) { lengths[idx++] = short(sym); continue; }
                    short len = 0; int rep;
                    if (sym == 16) { if (idx == 0) return false; len = lengths[idx - 1]; rep = 3 + bits(2); }
                    else if (sym == 17) rep = 3 + bits(3);
                    else rep = 11 + bits(7);
                    if (err || idx + rep > nlen + ndist) return false;
                    while (rep--) lengths[idx++] = len;
                }
                if (lengths[256] == 0) return false;
                const int e1 = construct(lc, lengths, nlen); if (e1 < 0 || (e1 > 0 && nlen - lc.count[0] != 1)) return false;
                const int e2 = construct(dc, lengths + nlen, ndist); if (e2 < 0 || (e2 > 0 && ndist - dc.count[0] != 1)) return false;
                if (!codes(lc, dc)) return false;
            } else return false;
        } while (!last);
        return true;
    }
};

/** Decoded to RGB, 8 bits a channel (alpha composited over black — only flatness is asked of it). */
struct Image { int w = 0, h = 0; std::vector<uint8_t> rgb; };

inline uint32_t be32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }

inline bool decode(const uint8_t* p, size_t n, Image& img) {
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (n < 8 || memcmp(p, sig, 8) != 0) return false;
    size_t pos = 8; int w = 0, h = 0, depth = 0, ctype = -1, interlace = 0;
    std::vector<uint8_t> idat, pal;
    while (pos + 12 <= n) {
        const uint32_t len = be32(p + pos); const uint8_t* type = p + pos + 4; const uint8_t* d = p + pos + 8;
        if (len > n - pos - 12) return false;
        if (!memcmp(type, "IHDR", 4) && len >= 13) {
            w = int(be32(d)); h = int(be32(d + 4)); depth = d[8]; ctype = d[9]; interlace = d[12];
        } else if (!memcmp(type, "PLTE", 4)) pal.assign(d, d + len);
        else if (!memcmp(type, "IDAT", 4)) { if (idat.size() + len > kMaxOut) return false; idat.insert(idat.end(), d, d + len); }
        else if (!memcmp(type, "IEND", 4)) break;
        pos += 12 + len;
    }
    if (w <= 0 || h <= 0 || w > kMaxSide || h > kMaxSide || interlace != 0 || idat.size() < 2) return false;
    int ch;
    switch (ctype) { case 0: ch = 1; break; case 2: ch = 3; break; case 3: ch = 1; break; case 4: ch = 2; break; case 6: ch = 4; break; default: return false; }
    if (!(depth == 8 || ((ctype == 0 || ctype == 3) && (depth == 1 || depth == 2 || depth == 4)))) return false;
    if (ctype == 3 && pal.size() < 3) return false;
    std::vector<uint8_t> raw; raw.reserve(size_t(h) * (size_t(w) * ch + 1));
    Inflate inf(idat.data() + 2, idat.size() - 2, raw);   // past the zlib header
    if ((idat[0] & 0x0f) != 8 || !inf.run()) return false;
    const size_t stride = (size_t(w) * ch * depth + 7) / 8, bpp = std::max<size_t>(1, size_t(ch) * depth / 8);
    if (raw.size() < size_t(h) * (stride + 1)) return false;
    std::vector<uint8_t> cur(stride), prev(stride, 0);
    img.w = w; img.h = h; img.rgb.assign(size_t(w) * h * 3, 0);
    for (int y = 0; y < h; ++y) {
        const uint8_t f = raw[size_t(y) * (stride + 1)]; const uint8_t* s = &raw[size_t(y) * (stride + 1) + 1];
        for (size_t i = 0; i < stride; ++i) {
            const int a = i >= bpp ? cur[i - bpp] : 0, b = prev[i], c = i >= bpp ? prev[i - bpp] : 0;
            int v = s[i];
            switch (f) {
                case 0: break; case 1: v += a; break; case 2: v += b; break; case 3: v += (a + b) / 2; break;
                case 4: { const int pp = a + b - c, pa = std::abs(pp - a), pb = std::abs(pp - b), pc = std::abs(pp - c);
                          v += (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c); break; }
                default: return false;
            }
            cur[i] = uint8_t(v);
        }
        for (int x = 0; x < w; ++x) {
            uint8_t r, g, bl;
            if (depth < 8) {
                const int per = 8 / depth, sh = 8 - depth * (1 + x % per);
                const int v = (cur[x / per] >> sh) & ((1 << depth) - 1);
                if (ctype == 3) { if (size_t(v) * 3 + 2 >= pal.size()) return false; r = pal[v * 3]; g = pal[v * 3 + 1]; bl = pal[v * 3 + 2]; }
                else { r = g = bl = uint8_t(v * 255 / ((1 << depth) - 1)); }
            } else {
                const uint8_t* q = &cur[size_t(x) * ch];
                if (ctype == 3) { if (size_t(q[0]) * 3 + 2 >= pal.size()) return false; r = pal[q[0] * 3]; g = pal[q[0] * 3 + 1]; bl = pal[q[0] * 3 + 2]; }
                else if (ch <= 2) { const int al = ch == 2 ? q[1] : 255; r = g = bl = uint8_t(q[0] * al / 255); }
                else { const int al = ch == 4 ? q[3] : 255; r = uint8_t(q[0] * al / 255); g = uint8_t(q[1] * al / 255); bl = uint8_t(q[2] * al / 255); }
            }
            uint8_t* o = &img.rgb[(size_t(y) * w + x) * 3]; o[0] = r; o[1] = g; o[2] = bl;
        }
        std::swap(cur, prev);
    }
    return true;
}

/** ★ PADDED: the top and the bottom kPad of the rows are each one flat colour (all within ±tol of the corner pixel),
 *  and the middle is not — a wider picture shrunk into a square with bars. Only the decode's verdict; false when the
 *  file cannot be read (the caller keeps the square). */
inline bool letterboxed(const uint8_t* p, size_t n) {
    Image im;
    if (!decode(p, n, im) || im.h < 16) return false;
    const int band = std::max(2, im.h / 10), tol = 10;
    auto flat = [&](int y0, int y1, const uint8_t* ref) {
        for (int y = y0; y < y1; ++y) for (int x = 0; x < im.w; ++x) {
            const uint8_t* q = &im.rgb[(size_t(y) * im.w + x) * 3];
            for (int k = 0; k < 3; ++k) if (std::abs(int(q[k]) - int(ref[k])) > tol) return false;
        }
        return true;
    };
    const uint8_t* top = &im.rgb[0]; const uint8_t* bot = &im.rgb[(size_t(im.h - 1) * im.w) * 3];
    if (!flat(0, band, top) || !flat(im.h - band, im.h, bot)) return false;
    return !flat(im.h / 2 - 1, im.h / 2 + 1, top);   // a blank square is not "letterboxed"
}

}}  // namespace vibe::pngread
