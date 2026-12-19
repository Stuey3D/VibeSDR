// test-dab-pad-dlplus.cpp — X-PAD through PadReader as it is transmitted (EN 300 401 7.4, TS 102 980): the dynamic label and its
// DL Plus tags, over variable X-PAD in DAB+ access units.
// ★★★ WHY (12-19, Almere 8B): every command group was cut at 4 bytes, the length of "clear display". DL Plus is longer, so each
//     failed its CRC: a quarter of the text groups "bad" with no audio lost, and no tags ever. Feeding DlsAssembler directly
//     would not have shown it — the length is decided in the reader — so this goes in by the access unit.
#include "vibe_dab_pad.h"
#include <cstdio>
using namespace vibedab;
typedef std::vector<uint8_t> V;
static int pass = 0, fail = 0;
static void ok(bool c, const char* w) { c ? ++pass : ++fail; std::printf("   %s %s\n", c ? "ok  " : "FAIL", w); }
static V crc(V g) { const uint16_t c = dlsCrc16(g.data(), g.size()); g.push_back(c >> 8); g.push_back(c & 255); return g; }
/** One access unit: a DSE holding [X-PAD reversed][F-PAD], one indicator of `len` bytes (or none: CI flag off). */
static void au(PadReader& r, int app, const V& d, int lenIdx, bool ci) {
    V logical; if (ci) { logical.push_back(uint8_t((lenIdx << 5) | app)); logical.push_back(0); }
    V sub = d; sub.resize(size_t(xpadSubFieldLen(lenIdx)), 0);
    logical.insert(logical.end(), sub.begin(), sub.end());
    V a = { uint8_t(4 << 5), uint8_t(logical.size() + 2) };
    a.insert(a.end(), logical.rbegin(), logical.rend());
    a.push_back(0x20); a.push_back(ci ? 0x02 : 0x00); a.push_back(0); a.push_back(0);
    r.feedAccessUnit(a.data(), a.size());
}
/** A data group in sub-fields of xpadSubFieldLen(lenIdx): start, then continuations. */
static void group(PadReader& r, const V& g, int lenIdx) {
    const size_t L = size_t(xpadSubFieldLen(lenIdx));
    for (size_t p = 0; p < g.size(); p += L)
        au(r, p ? kXpadDlsCont : kXpadDlsStart, V(g.begin() + long(p), g.begin() + long(std::min(g.size(), p + L))), lenIdx, true);
}
int main() {
    const std::string text = "2Pac - California Love";                    // 22 characters: two segments
    for (int li : { 0, 1, 2, 3, 4 }) {
        PadReader r;
        V s1 = { 0x40 | 15, 0xF0 }, s2 = { uint8_t(0x20 | (text.size() - 17)), 0x10 };
        s1.insert(s1.end(), text.begin(), text.begin() + 16); s2.insert(s2.end(), text.begin() + 16, text.end());
        group(r, crc(s1), li); group(r, crc(s2), li);
        // command 2, first + last; CId 0, IT 1 IR 1, two tags: artist (4) 0..3, title (1) 7..21
        V tags = { 0x0C | 1, 4, 0, 3, 1, 7, 14 };
        V c = { 0x60 | 0x10 | 2, uint8_t(tags.size() - 1) }; c.insert(c.end(), tags.begin(), tags.end());
        group(r, crc(c), li);
        const DynamicLabel& l = r.dls().label();
        char w[120]; std::snprintf(w, sizeof w, "sub-fields of %d: the label, and no group bad (%u ok, %u bad)", xpadSubFieldLen(li), r.dls().crcOk(), r.dls().crcFail());
        ok(l.text == text && r.dls().crcOk() == 3 && r.dls().crcFail() == 0, w);
        ok(l.hasDlPlus && l.tag(4) && *l.tag(4) == "2Pac" && l.tag(1) && *l.tag(1) == "California Love", "★ DL Plus: artist and title");
        group(r, crc(V{ 0x60 | 0x10 | 1, 0 }), li);                         // clear display: still 4 bytes
        ok(r.dls().label().text.empty() && r.dls().crcFail() == 0, "command 1 clears the label");
    }
    { PadReader r; V tags = { 0x0C, 4, 0, 3 }; V c = { 0x72, 3 }; c.insert(c.end(), tags.begin(), tags.end()); V g = crc(c); g[4] ^= 1;
      group(r, g, 3); ok(r.dls().crcFail() == 1 && !r.dls().label().hasDlPlus, "a damaged DL Plus group is still refused"); }
    std::printf("\n   %d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
