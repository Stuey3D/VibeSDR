// VibeSDR — meter_text.h: what the mode box's READING and the status cells SHOW, cell by cell, for a native renderer
// (Apple: modules/vibe-spectrum/VibeGpuMeterCore.mm; Android later). Pure C++, no allocation, ASCII in.
//
// Ports, rule for rule (scripts/test_meter_ballistics.ts checks them against the TS over a corpus):
//   src/constants/segField.ts   segReadingCells, SEG_READ_GHOST / SEG_READ_OVER, ControlsBar SEG_READ_SQL
//   src/constants/dotField.ts   dotReadingCells, DOT_READ_SQL / DOT_READ_OVER, DOTO_GLYPHS + DOT_EXTRA_GLYPHS (generated)
//   src/constants/modeBox.ts    segReadingGeometry, SEG14_ADV / SEG14_GAP, SEG_LEGEND
//   src/constants/statusField.ts statusSegFs / statusDotPitch / statusLineH, the run's cells (digits, letters, / and space)
//   src/constants/nrBadge.ts    nrGlassTag
//   src/components/AnnunciatorLegend.tsx  the d / B / F / S legend strokes (10 × 14 cell, stroke 2.5, butt / miter)
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace vibemeter {

/** One display cell: up to three overlaid glyphs ("-1", "J-", "8"), NUL-terminated; "" = dark. */
struct Cell { char s[4] = {0}; bool empty() const { return !s[0]; } void set(const char* v) { std::strncpy(s, v, 3); s[3] = 0; } };

// ── 14-segment (VCR) ─────────────────────────────────────────────────────────────────────────────────────────────────
constexpr double SEG14_ADV = 0.816, SEG14_GAP = 0.08, SEG14_PITCH = SEG14_ADV + SEG14_GAP;
constexpr double SEG_READ_FONT_K = 0.8;
constexpr int SEG_READ_CELLS = 6;
inline const char* segReadGhost(int i) { static const char* g[6] = { "8", "8", "8", "+", "8", "8" }; return g[i]; }   // ★★ 12-22 a full 8 first (segField.ts)
inline const char* segReadOver(int i) { static const char* g[6] = { "", "", "O", "V", "E", "R" }; return g[i]; }
inline const char* segReadSql(int i) { static const char* g[6] = { "", "S", "Q", "L", "", "" }; return g[i]; }
inline double segCellX(int i, double fs) { return i * SEG14_PITCH * fs; }
inline double segCellsWidth(int n, double fs) { return n > 0 ? ((n - 1) * SEG14_PITCH + SEG14_ADV) * fs : 0; }

struct SegReading { Cell cells[SEG_READ_CELLS]; bool dB = false, F = false, S = false; };
struct SegGeom { double fs, cellsW, lh, dBx, dBw, Fx, Fw, Sx, Sw, width; };
/** modeBox.ts segReadingGeometry. */
inline SegGeom segReadingGeometry(double readingFont) {
    SegGeom g{};
    g.fs = std::max(5.0, readingFont * SEG_READ_FONT_K);
    g.cellsW = segCellsWidth(6, g.fs);
    g.lh = g.fs * 0.62;
    const double k = g.lh / 14.0, one = 10 * k, gapL = 2.2 * k;
    g.dBx = g.cellsW + 0.3 * g.fs; g.dBw = 2 * one + gapL;
    g.Fx = g.dBx + g.dBw + 0.3 * g.fs; g.Fw = one;
    g.Sx = g.Fx + one + gapL; g.Sw = one;
    g.width = g.Sx + one;
    return g;
}

enum : int { kUSnr = 0, kUSmeter = 1, kUDbfs = 2, kUDbf = 3 };   // = meter_ballistics.h Unit

namespace detail {
inline void trim(const char* in, char* out, size_t cap) {
    while (*in && std::isspace((unsigned char)*in)) in++;
    size_t n = std::strlen(in);
    while (n && std::isspace((unsigned char)in[n - 1])) n--;
    n = std::min(n, cap - 1); std::memcpy(out, in, n); out[n] = 0;
}
/** /^S(\d)(?:\+(\d+))?$/i → digit, over (−1 = no "+N"); false = no match. */
inline bool matchS(const char* t, int& digit, long& over) {
    if (!(t[0] == 'S' || t[0] == 's') || !std::isdigit((unsigned char)t[1])) return false;
    digit = t[1] - '0'; over = -1;
    if (!t[2]) return true;
    if (t[2] != '+' || !std::isdigit((unsigned char)t[3])) return false;
    long v = 0; const char* p = t + 3;
    while (std::isdigit((unsigned char)*p)) { v = std::min(1000000000L, v * 10 + (*p - '0')); p++; }
    if (*p) return false;
    over = v; return true;
}
/** /^(-?\d+)\s*(dBf|dB)?$/i → value, unitTag 0 none / 1 dB (any case) / 2 exactly "dBf"; false = no match. */
inline bool matchNum(const char* t, long& v, int& tag) {
    const char* p = t; bool neg = false;
    if (*p == '-') { neg = true; p++; }
    if (!std::isdigit((unsigned char)*p)) return false;
    long a = 0;
    while (std::isdigit((unsigned char)*p)) { a = std::min(1000000000L, a * 10 + (*p - '0')); p++; }
    v = neg ? -a : a;
    while (*p && std::isspace((unsigned char)*p)) p++;
    tag = 0;
    if (!*p) return true;
    auto ieq = [](char a, char b) { return std::tolower((unsigned char)a) == std::tolower((unsigned char)b); };
    if (ieq(p[0], 'd') && ieq(p[1], 'b')) {
        if (!p[2]) { tag = 1; return true; }
        if (ieq(p[2], 'f') && !p[3]) { tag = (p[0] == 'd' && p[1] == 'B' && p[2] == 'f') ? 2 : 1; return true; }
    }
    return false;
}
}  // namespace detail

/** segField.ts segReadingCells. */
inline SegReading segReadingCells(const char* text, int unit) {
    SegReading r; char t[32]; detail::trim(text, t, sizeof t);
    int d; long over;
    if (detail::matchS(t, d, over)) {
        const long o = over > 0 ? std::min(99L, over) : 0;
        r.cells[0].set("5"); r.cells[1].set("-");   // ★★ 12-22 "S-8" (segField.ts — the S is a 5 on 14 segments)
        char dg[2] = { char('0' + d), 0 }; r.cells[2].set(dg);
        if (o > 0) {
            r.cells[3].set("+");
            if (o >= 10) { char x[2] = { char('0' + o / 10), 0 }; r.cells[4].set(x); }
            char y[2] = { char('0' + o % 10), 0 }; r.cells[5].set(y);
        }
        r.dB = o > 0;
        return r;
    }
    long v; int tag;
    if (!detail::matchNum(t, v, tag)) return r;
    const int u = tag == 2 ? kUDbf : unit == kUSmeter ? kUDbfs : unit;
    const bool neg = v < 0;
    const long a = std::min(199L, std::labs(v));
    { char x[2] = { char('0' + a % 10), 0 }; r.cells[2].set(x); }
    if (a >= 10) { char x[2] = { char('0' + (a / 10) % 10), 0 }; r.cells[1].set(x); }
    if (a >= 100) r.cells[0].set(neg ? "-1" : "1");
    else if (neg) { if (a >= 10) r.cells[0].set("-"); else r.cells[1].set("-"); }
    r.dB = true; r.F = u == kUDbfs || u == kUDbf; r.S = u == kUDbfs;
    return r;
}

// ── dot matrix (DOT) ─────────────────────────────────────────────────────────────────────────────────────────────────
constexpr double DOT_PITCH_EM = 0.1, DOT_SIZE = 0.9;
constexpr int DOT_COLS = 5, DOT_ROWS = 7, DOT_ADV = 6, DOT_READ_CELLS = 10;
constexpr int DOT_READ_COLS = DOT_READ_CELLS * DOT_ADV - 1;
inline double dotPitch(double fontSize) { return fontSize * DOT_PITCH_EM; }
inline const char* dotReadSql(int i) { static const char* g[10] = { "", "", "S", "Q", "L", "", "", "", "", "" }; return g[i]; }
inline const char* dotReadOver(int i) { static const char* g[10] = { "", "O", "V", "E", "R", "", "", "", "", "" }; return g[i]; }

struct DotGlyph { uint32_t cp; const char* rows; };
/** DOTO_GLYPHS + DOT_EXTRA_GLYPHS — GENERATED from src/constants/dotField.ts (Doto-Black.ttf's own dots). */
inline const DotGlyph* dotGlyphTable(int& n) {
    static const DotGlyph T[] = {
    { 0x30, "..#.. .#.#. #...# #...# #...# .#.#. ..#.." },
    { 0x31, "..#.. .##.. #.#.. ..#.. ..#.. ..#.. #####" },
    { 0x32, ".###. #...# ....# ..##. .#... #.... #####" },
    { 0x33, "##### ....# ...#. ..##. ....# #...# .###." },
    { 0x34, "...#. ..##. .#.#. #..#. ##### ...#. ...#." },
    { 0x35, "##### #.... #.##. ##..# ....# #...# .###." },
    { 0x36, "..##. .#... #.... #.##. ##..# #...# .###." },
    { 0x37, "##### ....# ...#. ...#. ..#.. .#... .#..." },
    { 0x38, ".###. #...# #...# .###. #...# #...# .###." },
    { 0x39, ".###. #...# #..## .##.# ....# ...#. .##.." },
    { 0x21, "..#.. ..#.. ..#.. ..#.. ..#.. ..... ..#.." },
    { 0x22, ".#.#. .#.#. .#.#. ..... ..... ..... ....." },
    { 0x23, ".#.#. .#.#. ##### .#.#. ##### .#.#. .#.#." },
    { 0x24, "..#.. .###. #.#.. .###. ..#.# .###. ..#.." },
    { 0x25, ".#..# #.#.# .#.#. ..#.. .#.#. #.#.# #..#." },
    { 0x26, ".#... #.#.. #.#.. .#... #.#.# #..#. .##.#" },
    { 0x27, "..#.. ..#.. ..#.. ..... ..... ..... ....." },
    { 0x28, "...#. ..#.. .#... .#... .#... ..#.. ...#." },
    { 0x29, ".#... ..#.. ...#. ...#. ...#. ..#.. .#..." },
    { 0x2a, "..... #...# .#.#. ##### .#.#. #...# ....." },
    { 0x2b, "..... ..#.. ..#.. ##### ..#.. ..#.. ....." },
    { 0x2d, "..... ..... ..... ##### ..... ..... ....." },
    { 0x2f, "....# ....# ...#. ..#.. .#... #.... #...." },
    { 0x3c, "....# ...#. ..#.. .#... ..#.. ...#. ....#" },
    { 0x3d, "..... ..... ##### ..... ##### ..... ....." },
    { 0x3e, ".#... ..#.. ...#. ....# ...#. ..#.. .#..." },
    { 0x3f, ".###. #...# ...#. ..#.. ..#.. ..... ..#.." },
    { 0x40, ".###. #...# #..## #.#.# #.##. #.... .###." },
    { 0x41, "..#.. .#.#. #...# #...# ##### #...# #...#" },
    { 0x42, "####. .#..# .#..# .###. .#..# .#..# ####." },
    { 0x43, ".###. #...# #.... #.... #.... #...# .###." },
    { 0x44, "####. .#..# .#..# .#..# .#..# .#..# ####." },
    { 0x45, "##### #.... #.... ####. #.... #.... #####" },
    { 0x46, "##### #.... #.... ####. #.... #.... #...." },
    { 0x47, ".###. #...# #.... #.... #..## #...# .###." },
    { 0x48, "#...# #...# #...# ##### #...# #...# #...#" },
    { 0x49, ".###. ..#.. ..#.. ..#.. ..#.. ..#.. .###." },
    { 0x4a, "..### ...#. ...#. ...#. ...#. #..#. .##.." },
    { 0x4b, "#...# #..#. #.#.. ##... #.#.. #..#. #...#" },
    { 0x4c, "#.... #.... #.... #.... #.... #.... #####" },
    { 0x4d, "#...# #...# ##.## #.#.# #...# #...# #...#" },
    { 0x4e, "#...# #...# ##..# #.#.# #..## #...# #...#" },
    { 0x4f, ".###. #...# #...# #...# #...# #...# .###." },
    { 0x50, "####. #...# #...# ####. #.... #.... #...." },
    { 0x52, "####. #...# #...# ####. #.#.. #..#. #...#" },
    { 0x53, ".###. #...# #.... .###. ....# #...# .###." },
    { 0x54, "##### ..#.. ..#.. ..#.. ..#.. ..#.. ..#.." },
    { 0x55, "#...# #...# #...# #...# #...# #...# .###." },
    { 0x56, "#...# #...# #...# .#.#. .#.#. .#.#. ..#.." },
    { 0x57, "#...# #...# #...# #.#.# #.#.# ##.## #...#" },
    { 0x58, "#...# #...# .#.#. ..#.. .#.#. #...# #...#" },
    { 0x59, "#...# #...# .#.#. ..#.. ..#.. ..#.. ..#.." },
    { 0x5a, "##### ....# ...#. ..#.. .#... #.... #####" },
    { 0x5b, ".###. .#... .#... .#... .#... .#... .###." },
    { 0x5c, "#.... #.... .#... ..#.. ...#. ....# ....#" },
    { 0x5d, ".###. ...#. ...#. ...#. ...#. ...#. .###." },
    { 0x5e, "..#.. .#.#. #...# ..... ..... ..... ....." },
    { 0x61, "..... ..... .###. ....# .#### #...# .####" },
    { 0x62, "#.... #.... #.##. ##..# #...# ##..# #.##." },
    { 0x63, "..... ..... .###. #...# #.... #...# .###." },
    { 0x64, "....# ....# .##.# #..## #...# #..## .##.#" },
    { 0x65, "..... ..... .###. #...# ##### #.... .###." },
    { 0x66, "..##. .#..# .#... ####. .#... .#... .#..." },
    { 0x68, "#.... #.... #.##. ##..# #...# #...# #...#" },
    { 0x69, "..#.. ..... .##.. ..#.. ..#.. ..#.. .###." },
    { 0x6b, "#.... #.... #...# #..#. ###.. #..#. #...#" },
    { 0x6c, ".##.. ..#.. ..#.. ..#.. ..#.. ..#.. .###." },
    { 0x6d, "..... ..... ##.#. #.#.# #.#.# #.#.# #...#" },
    { 0x6e, "..... ..... #.##. ##..# #...# #...# #...#" },
    { 0x6f, "..... ..... .###. #...# #...# #...# .###." },
    { 0x72, "..... ..... #.##. ##..# #.... #.... #...." },
    { 0x73, "..... ..... .###. #.... .###. ....# ####." },
    { 0x74, ".#... .#... ####. .#... .#... .#..# ..##." },
    { 0x75, "..... ..... #...# #...# #...# #..## .##.#" },
    { 0x76, "..... ..... #...# #...# .#.#. .#.#. ..#.." },
    { 0x77, "..... ..... #...# #...# #.#.# #.#.# .#.#." },
    { 0x78, "..... ..... #...# .#.#. ..#.. .#.#. #...#" },
    { 0x7a, "..... ..... ##### ...#. ..#.. .#... #####" },
    { 0x7b, "...## ..#.. ...#. .##.. ...#. ..#.. ...##" },
    { 0x7c, "..#.. ..#.. ..#.. ..#.. ..#.. ..#.. ..#.." },
    { 0x7d, ".##.. ...#. ..#.. ...## ..#.. ...#. .##.." },
    { 0x7e, ".#..# #.#.# #..#. ..... ..... ..... ....." },
    { 0x3a, "..... .##.. .##.. ..... .##.. .##.. ....." },
    { 0x2e, "..... ..... ..... ..... ..... .##.. .##.." },
    { 0x51, ".###. #...# #...# #...# #.#.# #..#. .##.#" },
    { 0x67, "..... ..... .#### #...# .#### ....# .###." },
    { 0x6a, "...#. ..... ..##. ...#. ...#. #..#. .##.." },
    { 0x70, "..... ..... ####. #...# ####. #.... #...." },
    { 0x71, "..... ..... .#### #...# .#### ....# ....#" },
    { 0x79, "..... ..... #...# #...# .#### ....# .###." },
    { 0xb7, "..... ..... ..... ..#.. ..... ..... ....." },
    { 0x2191, "..#.. .###. #.#.# ..#.. ..#.. ..#.. ..#.." },
    { 0x2193, "..#.. ..#.. ..#.. ..#.. #.#.# .###. ..#.." },
    { 0x26a1, "...## ..##. .##.. ##### ..##. .##.. ##..." },
    { 0x26bf, ".###. #...# .###. ..#.. ..##. ..#.. ..##." },
    { 0x25cf, "..... .###. ##### ##### ##### .###. ....." },
    { 0x1f464, ".###. .###. .###. ..... .###. ##### #####" },
    };
    n = (int)(sizeof T / sizeof T[0]);
    return T;
}
inline const char* dotGlyph(uint32_t cp) {
    int n; const DotGlyph* T = dotGlyphTable(n);
    for (int i = 0; i < n; i++) if (T[i].cp == cp) return T[i].rows;
    return nullptr;
}
/** dotField.ts dotChar (ASCII): itself, else its capital, else '?'; a space is dark (0). */
inline char dotChar(char ch) {
    if (ch == ' ' || !ch) return 0;
    if (dotGlyph((unsigned char)ch)) return ch;
    const char up = (char)std::toupper((unsigned char)ch);
    return dotGlyph((unsigned char)up) ? up : '?';
}
struct DotReading { char cells[DOT_READ_CELLS] = {0}; };
/** dotField.ts dotReadingCells. */
inline DotReading dotReadingCells(const char* text, int unit) {
    DotReading r; char t[32]; detail::trim(text, t, sizeof t);
    int d; long over;
    if (detail::matchS(t, d, over)) {
        const long o = over > 0 ? std::min(99L, over) : 0;
        r.cells[0] = 'S'; r.cells[1] = char('0' + d);
        if (o > 0) {
            r.cells[2] = '+';
            if (o >= 10) r.cells[3] = char('0' + o / 10);
            r.cells[4] = char('0' + o % 10);
            r.cells[6] = 'd'; r.cells[7] = 'B';
        }
        return r;
    }
    long v; int tag;
    if (!detail::matchNum(t, v, tag)) return r;
    const int u = tag == 2 ? kUDbf : unit == kUSmeter ? kUDbfs : unit;
    v = std::max(-999L, std::min(9999L, v));
    char digits[8]; std::snprintf(digits, sizeof digits, "%ld", v);
    const int n = (int)std::strlen(digits);
    for (int k = 0; k < n; k++) r.cells[5 - n + k] = digits[k];
    r.cells[6] = 'd'; r.cells[7] = 'B';
    if (u == kUDbfs) { r.cells[8] = 'F'; r.cells[9] = 'S'; }
    if (u == kUDbf) r.cells[8] = 'f';
    return r;
}

// ── the status row's cells (statusField.ts) ──────────────────────────────────────────────────────────────────────────
inline double statusSegFs(double size) { return std::max(5.0, std::round(size * 0.75 * 2) / 2); }
inline double statusDotPitch(double size) { return size * 0.1; }
inline double statusLineH(double size) { return std::ceil(size * 1.2); }
constexpr int STATUS_MAX_CELLS = 24;
struct StatusRunCells { int n = 0; Cell cells[STATUS_MAX_CELLS]; Cell ghost[STATUS_MAX_CELLS]; };
/** statusSegSlots for a plain ASCII run (the rate, the NR tag): upper-cased; a space a dark cell with its ghost. */
inline StatusRunCells statusSegRun(const char* text) {
    StatusRunCells r;
    for (const char* p = text; *p && r.n < STATUS_MAX_CELLS; p++) {
        char c = (char)std::toupper((unsigned char)*p);
        if (c == ' ') { r.cells[r.n].set(""); r.ghost[r.n++].set("~"); continue; }
        const bool ok = std::isalnum((unsigned char)c) || std::strchr("?@&$%'\"()*+,-/<=>^_\\|`", c);
        char v[2] = { ok ? c : char(0), 0 };
        r.cells[r.n].set(v); r.ghost[r.n++].set("~");
    }
    return r;
}
/** statusDotSlots for a plain ASCII run. */
inline StatusRunCells statusDotRun(const char* text) {
    StatusRunCells r;
    for (const char* p = text; *p && r.n < STATUS_MAX_CELLS; p++) {
        char v[2] = { dotChar(*p), 0 };
        r.cells[r.n].set(v); r.ghost[r.n++].set("#");
    }
    return r;
}
/** nrBadge.ts nrGlassTag: "NR" and three digit cells, the level right-aligned ("NR 72"). */
inline void nrGlassTag(const char* t, char out[6]) {
    int lv = -1; char digits[4] = {0};
    if (t[0] == 'N' && t[1] == 'R') {
        int n = 0; const char* p = t + 2;
        while (std::isdigit((unsigned char)*p) && n < 4) digits[n++] = *p++;
        if (!*p && n >= 1 && n <= 3) lv = n; else digits[0] = 0;
    }
    std::snprintf(out, 6, "NR%3s", lv > 0 ? digits : "");
}

// ── the readout's legends: AnnunciatorLegend.tsx's strokes, in its 10 × 14 cell ─────────────────────────────────────
constexpr double LEGEND_CELL_W = 10, LEGEND_CELL_H = 14, LEGEND_GAP = 2.2, LEGEND_STROKE = 2.5;
/** One centre-line command: 'M' move, 'L' line, 'Q' quad (x1,y1 control, x2,y2 end). Stroked 2.5, butt caps, miter. */
struct LegendCmd { char op; double x1, y1, x2, y2; };
/** The letter's centre-lines (cell units, origin at the cell's left); returns the count written (≤ 16). */
inline int legendLetter(char ch, double ox, LegendCmd* o) {
    const double W = LEGEND_CELL_W, H = LEGEND_CELL_H, h = LEGEND_STROKE / 2;
    int n = 0;
    auto M = [&](double x, double y) { o[n++] = { 'M', ox + x, y, 0, 0 }; };
    auto L = [&](double x, double y) { o[n++] = { 'L', ox + x, y, 0, 0 }; };
    auto Q = [&](double cx, double cy, double x, double y) { o[n++] = { 'Q', ox + cx, cy, ox + x, y }; };
    auto seg = [&](double x1, double y1, double x2, double y2) { M(x1, y1); L(x2, y2); };
    switch (ch) {
        case 'd': { const double st = W - 1 - h; seg(st, 0, st, H); M(st, 5 + h); L(4.6, 5 + h); Q(h, 5 + h, h, 9.5); Q(h, H - h, 4.6, H - h); L(st, H - h); break; }
        case 'B': seg(1 + h, 0, 1 + h, H); M(1 + h, h); L(5.4, h); Q(W - 1 - h, h, W - 1 - h, 3.8); Q(W - 1 - h, 6.8, 5.4, 6.8); L(1 + h, 6.8);
                  M(5.4, 6.8); L(5.8, 6.8); Q(W - h, 6.8, W - h, 10.3); Q(W - h, H - h, 5.8, H - h); L(1 + h, H - h); break;
        case 'F': seg(1 + h, 0, 1 + h, H); seg(1 + h, h, W, h); seg(1 + h, 7, W - 2, 7); break;
        case 'S': M(W - h, 3); Q(W - h, h, 5, h); Q(h, h, h, 3.6); Q(h, 6.6, 5, 6.9); Q(W - h, 7.2, W - h, 10.3); Q(W - h, H - h, 5, H - h); Q(h, H - h, h, 11); break;
        default: break;
    }
    return n;
}

}  // namespace vibemeter
