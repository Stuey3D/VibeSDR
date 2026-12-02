// VibeSDR V12 — JS8 frames. See js8_message.h.
#include "js8_message.h"
#include "js8_groups.h"
#include <cmath>
#include <cstdio>
#include <cstring>

namespace vibe {
namespace js8 {
namespace {

// ★ The call/grid alphabet of JS8's packers: digits, letters, space, '/', '@' (indices 0-35, 36, 37, 38).
const char kAlnum[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ /@";
int alnumIndex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'Z') return 10 + (c - 'A');
    if (c == ' ') return 36;
    if (c == '/') return 37;
    if (c == '@') return 38;
    return -1;
}

uint64_t getBits(const uint8_t* b, int at, int n) {
    uint64_t v = 0;
    for (int i = 0; i < n; ++i) v = (v << 1) | (b[at + i] & 1u);
    return v;
}
void putBits(uint8_t* b, int at, int n, uint64_t v) {
    for (int i = n - 1; i >= 0; --i) { b[at + i] = (uint8_t)(v & 1u); v >>= 1; }
}

// ★ A 28-bit call is 37·36·10·27·27·27 = 262,177,560 ordinary calls; the values just above are the JS8 groups
//  (js8_groups.h, protocol data), entry k at kBaseCall + k.
constexpr uint32_t kBaseCall = 37u * 36u * 10u * 27u * 27u * 27u;

/* The 32 directed commands by index, as they read after the addressee (protocol facts). */
const char* const kCommands[32] = {
    " SNR?", " DIT DIT", " NACK", " HEARING?", " GRID?", ">", " STATUS?", " STATUS",
    " HEARING", " MSG", " MSG TO:", " QUERY", " QUERY MSGS", " QUERY CALL", " ACK", " GRID",
    " INFO?", " INFO", " FB", " HW CPY?", " SK", " RR", " QSL?", " QSL",
    " CMD", " SNR", " NO", " YES", " 73", " HEARTBEAT SNR", " AGN?", " ",
};
bool isSnrCommand(int i) { return i == 25 || i == 29; }

/* CQ wordings by their 3-bit index (protocol facts). */
const char* const kCq[8] = { "CQ CQ CQ", "CQ DX", "CQ QRP", "CQ CONTEST", "CQ FIELD", "CQ FD", "CQ CQ", "CQ" };

/* ★ The uncompressed text code: a complete prefix code over 44 characters, shortest for the commonest (space,
 *  E, T, A, O …). Protocol facts, typed in; test-js8 checks it is prefix-free and complete (Kraft sum exactly 1). */
struct HuffCode { char ch; const char* bits; };
const HuffCode kHuff[] = {
    {' ', "01"}, {'E', "100"}, {'T', "1101"}, {'A', "0011"}, {'O', "11111"}, {'I', "11100"}, {'N', "10111"},
    {'S', "10100"}, {'H', "00011"}, {'R', "00000"}, {'D', "111011"}, {'L', "110011"}, {'C', "110001"},
    {'U', "101101"}, {'M', "101011"}, {'W', "001011"}, {'F', "001001"}, {'G', "000101"}, {'Y', "000011"},
    {'P', "1111011"}, {'B', "1111001"}, {'.', "1110100"}, {'V', "1100101"}, {'K', "1100100"}, {'-', "1100001"},
    {'+', "1100000"}, {'?', "1011001"}, {'!', "1011000"}, {'"', "1010101"}, {'X', "1010100"}, {'0', "0010101"},
    {'J', "0010100"}, {'1', "0010001"}, {'Q', "0010000"}, {'2', "0001001"}, {'Z', "0001000"}, {'3', "0000101"},
    {'5', "0000100"}, {'4', "11110101"}, {'9', "11110100"}, {'8', "11110001"}, {'6', "11110000"},
    {'7', "11101011"}, {'/', "11101010"},
};
constexpr int kNumHuff = (int)(sizeof kHuff / sizeof kHuff[0]);

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && s[a] == ' ') ++a;
    while (b > a && s[b - 1] == ' ') --b;
    return s.substr(a, b - a);
}

std::string formatSnr(int snr) {
    if (snr < -60 || snr > 60) return "";
    char buf[8];
    std::snprintf(buf, sizeof buf, snr >= 0 ? "+%02d" : "-%02d", snr >= 0 ? snr : -snr);
    return buf;
}

/* ★ Maidenhead from degrees (IARU Region 1 locator definition) with longitude counted WEST-positive, as the
 *  JT65 15-bit field counts it: column = floor((180 - west-lon) / 2), row = floor(lat + 90); field = ÷10, square = mod 10. */
std::string deg2grid4(double westLon, double lat) {
    while (westLon < -180) westLon += 360;
    while (westLon > 180) westLon -= 360;
    int col = (int)std::floor((180.0 - westLon) / 2.0), row = (int)std::floor(lat + 90.0);
    col = col < 0 ? 0 : col > 179 ? 179 : col;
    row = row < 0 ? 0 : row > 179 ? 179 : row;
    const char g[5] = { (char)('A' + col / 10), (char)('A' + row / 10), (char)('0' + col % 10), (char)('0' + row % 10), 0 };
    return g;
}

bool isGrid4(const std::string& g) {
    return g.size() == 4 && g[0] >= 'A' && g[0] <= 'R' && g[1] >= 'A' && g[1] <= 'R'
        && g[2] >= '0' && g[2] <= '9' && g[3] >= '0' && g[3] <= '9';
}
} // namespace

const char* frameKindName(FrameKind k) {
    switch (k) {
        case FrameKind::Heartbeat: return "heartbeat";
        case FrameKind::Cq: return "cq";
        case FrameKind::Compound: return "compound";
        case FrameKind::CompoundDirected: return "compound-directed";
        case FrameKind::Directed: return "directed";
        case FrameKind::Data: return "data";
        case FrameKind::DataCompressed: return "data-compressed";
    }
    return "?";
}

const char* commandWord(int i) { return (i >= 0 && i < 32) ? kCommands[i] : ""; }

// ── calls ──
/* ★ The 28-bit standard call (JT65 field, K1JT QEX 2005): six places from the sets
 *  [0-9A-Z ] [0-9A-Z] [0-9] [A-Z ] [A-Z ] [A-Z ], a mixed-radix number 37·36·10·27·27·27. "3DA0…" and "3X<letter>…"
 *  cannot sit in those places, so they travel as "3D0…" and "Q<letter>…" (the JT65 convention). */
namespace {
int setA(char c) { return (c >= '0' && c <= '9') ? c - '0' : (c >= 'A' && c <= 'Z') ? 10 + c - 'A' : c == ' ' ? 36 : -1; }
int setB(char c) { const int i = setA(c); return i == 36 ? -1 : i; }
int setD(char c) { return (c >= 'A' && c <= 'Z') ? c - 'A' : c == ' ' ? 26 : -1; }
bool isLetter(char c) { return c >= 'A' && c <= 'Z'; }

// The six places as one number, or -1 when a character does not belong to its place's set.
int64_t placeValue(const std::string& w) {
    const int a = setA(w[0]), b = setB(w[1]), c = (w[2] >= '0' && w[2] <= '9') ? w[2] - '0' : -1;
    const int d1 = setD(w[3]), d2 = setD(w[4]), d3 = setD(w[5]);
    if (a < 0 || b < 0 || c < 0 || d1 < 0 || d2 < 0 || d3 < 0) return -1;
    int64_t v = a;
    v = v * 36 + b; v = v * 10 + c; v = v * 27 + d1; v = v * 27 + d2; v = v * 27 + d3;
    return v;
}
} // namespace

uint32_t packCall28(const std::string& in, bool* portable) {
    std::string s;
    for (char ch : in) s += (ch >= 'a' && ch <= 'z') ? (char)(ch - 32) : ch;
    s = trim(s);
    for (int k = 0; k < kGroupCount; ++k)
        if (s == kGroupNames[k]) return kBaseCall + (uint32_t)(k + 1);
    if (s.size() > 2 && s.compare(s.size() - 2, 2, "/P") == 0) {          // "/P" alone is not a suffix
        s.erase(s.size() - 2);
        if (portable) *portable = true;                      // set even when what is left cannot be packed
    }
    if (s.compare(0, 4, "3DA0") == 0) s = "3D0" + s.substr(4);
    else if (s.size() >= 3 && s[0] == '3' && s[1] == 'X' && isLetter(s[2])) s = "Q" + s.substr(2);
    if (s.size() < 2 || s.size() > 6) return 0;
    std::string left = s;  left.resize(6, ' ');              // the call from place 1
    int64_t v = placeValue(left);
    if (v < 0) {
        std::string right = " " + s; right.resize(6, ' ');   // from place 2 (a 6-character call loses its last)
        v = placeValue(right);
    }
    return v < 0 ? 0 : (uint32_t)v;
}

std::string unpackCall28(uint32_t v, bool portable) {
    if (v > kBaseCall && v <= kBaseCall + (uint32_t)kGroupCount) return kGroupNames[v - kBaseCall - 1];
    if (v >= kBaseCall) return "";
    static const char kD[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ ";
    char w[7]; w[6] = 0;
    w[5] = kD[v % 27]; v /= 27;
    w[4] = kD[v % 27]; v /= 27;
    w[3] = kD[v % 27]; v /= 27;
    w[2] = (char)('0' + v % 10); v /= 10;
    w[1] = kAlnum[v % 36]; v /= 36;
    w[0] = kAlnum[v];                                        // 0-36: digit, letter or space
    std::string s = trim(w);
    if (s.compare(0, 3, "3D0") == 0) s = "3DA0" + s.substr(3);
    else if (s.size() >= 2 && s[0] == 'Q' && isLetter(s[1])) s = "3X" + s.substr(1);
    if (portable) s += "/P";
    return s;
}

/* ★ The 50-bit call: eleven places, radix 39 · 38 · 38 · 2 · 38 · 38 · 38 · 2 · 38 · 38 · 38 — the 2s are "a '/'
 *  here or not" at places 3 and 7, where a space is put when the call has no '/' there. */
uint64_t packCall50(const std::string& in) {
    std::string w;
    for (char ch : in) { char u = (ch >= 'a' && ch <= 'z') ? (char)(ch - 32) : ch; if (alnumIndex(u) >= 0) w += u; }
    if (w.size() > 3 && w[3] != '/') w.insert(3, " ");
    if (w.size() > 7 && w[7] != '/') w.insert(7, " ");
    if (w.size() > 11) return 0;
    w.resize(11, ' ');
    static const int radix[11] = { 39, 38, 38, 2, 38, 38, 38, 2, 38, 38, 38 };
    uint64_t v = 0;
    for (int k = 0; k < 11; ++k) {
        int d;
        if (radix[k] == 2) d = w[k] == '/' ? 1 : 0;
        else { d = alnumIndex(w[k]); if (d < 0 || d >= radix[k]) return 0; }
        v = v * (uint64_t)radix[k] + (uint64_t)d;
    }
    return v;
}

std::string unpackCall50(uint64_t v) {
    static const int radix[11] = { 39, 38, 38, 2, 38, 38, 38, 2, 38, 38, 38 };
    char w[12]; w[11] = 0;
    for (int k = 10; k >= 0; --k) {
        const int d = (int)(v % (uint64_t)radix[k]); v /= (uint64_t)radix[k];
        w[k] = radix[k] == 2 ? (d ? '/' : ' ') : kAlnum[d];
    }
    std::string out;
    for (int k = 0; k < 11; ++k) if (w[k] != ' ') out += w[k];
    return out;
}

// ── grids ──
/* ★ The 15-bit locator (JT65 field, K1JT QEX 2005): a 2°×1° square numbered V = 180·X + Y, where X is its
 *  longitude column counted WEST from 180° E (0-179) and Y its latitude row counted north from 90° S (0-179).
 *  32,767 = no locator. 32,400 sits one column past the end and wraps back to column 0 (the date line). */
uint16_t packGrid15(const std::string& g) {
    if (!isGrid4(g)) return 32767;
    const int col = 10 * (g[0] - 'A') + (g[2] - '0');        // west→east 2° column from 180° W
    const int row = 10 * (g[1] - 'A') + (g[3] - '0');        // 1° row from 90° S
    return (uint16_t)(180 * (179 - col) + row);
}

std::string unpackGrid15(uint16_t v) {
    if (v > 180 * 180) return "";
    const int x = v / 180, row = v % 180;
    const int col = (179 - x + 180) % 180;                   // x = 180 (v = 32,400) wraps to column 179
    return deg2grid4(180.0 - 2.0 * col - 1.0, row - 90 + 0.5);
}

bool isSpotCall(const std::string& c) {
    if (c.size() < 3 || c.size() > 11 || c[0] == '@' || c[0] == '<') return false;
    bool digit = false, letter = false;
    for (char ch : c) {
        if (ch >= '0' && ch <= '9') digit = true;
        else if (ch >= 'A' && ch <= 'Z') letter = true;
        else if (ch != '/') return false;
    }
    return digit && letter;
}

// ── frames ──
bool unpack(const uint8_t* b, int flags, Frame& f) {
    f = Frame{};
    f.flags = flags & 7;
    // the last zero bit: data frames end [0][1 … 1]
    int lastZero = -1;
    for (int i = 71; i >= 0; --i) if (!(b[i] & 1)) { lastZero = i; break; }
    if (flags & kFlagData) {
        // ★ a "fast data" frame: all 72 bits are dictionary-compressed text — not decodable here (header)
        if (lastZero <= 0) return false;
        f.kind = FrameKind::DataCompressed; f.textKnown = false;
        return true;
    }
    if (b[0] & 1) {                                          // 1xx: data
        const bool compressed = b[1] & 1;
        if (lastZero <= 2) return false;
        if (compressed) { f.kind = FrameKind::DataCompressed; f.textKnown = false; return true; }
        f.kind = FrameKind::Data;
        // Huffman over bits 2 .. lastZero-1
        std::string text; int i = 2;
        while (i < lastZero) {
            bool hit = false;
            for (int h = 0; h < kNumHuff && !hit; ++h) {
                const char* code = kHuff[h].bits; const int n = (int)std::strlen(code);
                if (i + n > lastZero) continue;
                bool same = true;
                for (int k = 0; k < n && same; ++k) same = (b[i + k] & 1) == (code[k] == '1');
                if (same) { text += kHuff[h].ch; i += n; hit = true; }
            }
            if (!hit) break;
        }
        if (text.empty()) return false;
        f.text = text;
        return true;
    }
    const int type = (int)getBits(b, 0, 3);
    if (type == 3) {                                         // directed
        const uint32_t from = (uint32_t)getBits(b, 3, 28), to = (uint32_t)getBits(b, 31, 28);
        const int cmd = (int)getBits(b, 59, 5);
        const bool pFrom = b[64] & 1, pTo = b[65] & 1;
        const int extra = (int)getBits(b, 66, 6);
        f.kind = FrameKind::Directed;
        f.from = unpackCall28(from, pFrom);
        f.to = unpackCall28(to, pTo);
        if (f.from.empty() || f.to.empty()) return false;
        f.cmd = kCommands[cmd];
        if (extra) f.num = isSnrCommand(cmd) ? formatSnr(extra - 31) : std::to_string(extra - 31);
        f.text = f.from + ": " + f.to + f.cmd + (f.num.empty() ? "" : " " + f.num);
        return true;
    }
    // heartbeat / compound: [3][50 call][11 extra-high] … [5 extra-low][3 kind]
    const uint64_t call50 = getBits(b, 3, 50);
    const uint16_t extra = (uint16_t)((getBits(b, 53, 11) << 5) | getBits(b, 64, 5));
    const int bits3 = (int)getBits(b, 69, 3);
    f.from = unpackCall50(call50);
    if (f.from.empty()) return false;
    if (type == 0) {
        const bool cq = extra & 0x8000;
        f.grid = unpackGrid15((uint16_t)(extra & 0x7FFF));
        f.kind = cq ? FrameKind::Cq : FrameKind::Heartbeat;
        f.text = f.from + ": " + (cq ? std::string("@ALLCALL ") + kCq[bits3] : std::string("@HB HEARTBEAT"))
               + (f.grid.empty() ? "" : " " + f.grid);
        return true;
    }
    if (type == 1 || type == 2) {
        f.kind = type == 1 ? FrameKind::Compound : FrameKind::CompoundDirected;
        constexpr int kBaseGrid = 180 * 180, kUserGrid = kBaseGrid + 10, kMaxGrid = 32767;
        if (extra <= kBaseGrid) f.grid = unpackGrid15(extra);
        else if (extra >= kUserGrid && extra < kMaxGrid) {
            const int v = extra - kUserGrid;
            if (v & 0x80) { f.cmd = kCommands[(v & 0x40) ? 29 : 25]; f.num = formatSnr((v & 0x3F) - 31); }
            else if ((v & 0x7F) < 32) f.cmd = kCommands[v & 0x7F];
        }
        if (type == 1) f.text = f.from + ":" + (f.grid.empty() ? "" : " " + f.grid);
        else f.text = f.from + f.cmd + (f.num.empty() ? "" : " " + f.num);
        return true;
    }
    return false;
}

bool packHeartbeat(const std::string& call, const std::string& grid, int cqIndex, uint8_t* b) {
    const uint64_t c = packCall50(call);
    if (!c) return false;
    uint16_t extra = isGrid4(grid) ? packGrid15(grid) : 32767;
    int bits3 = 0;
    if (cqIndex >= 0) { extra |= 0x8000; bits3 = cqIndex & 7; }
    std::memset(b, 0, 72);
    putBits(b, 0, 3, 0);
    putBits(b, 3, 50, c);
    putBits(b, 53, 11, extra >> 5);
    putBits(b, 64, 5, extra & 31);
    putBits(b, 69, 3, (uint64_t)bits3);
    return true;
}

bool packDirected(const std::string& from, const std::string& to, int cmd, int num, uint8_t* b) {
    bool pf = false, pt = false;
    const uint32_t f = packCall28(from, &pf), t = packCall28(to, &pt);
    if (!f || !t || cmd < 0 || cmd > 31) return false;
    std::memset(b, 0, 72);
    putBits(b, 0, 3, 3);
    putBits(b, 3, 28, f);
    putBits(b, 31, 28, t);
    putBits(b, 59, 5, (uint64_t)cmd);
    b[64] = pf; b[65] = pt;
    const int extra = (num >= -30 && num <= 31) ? num + 31 : 0;
    putBits(b, 66, 6, (uint64_t)extra);
    return true;
}

int packHuffText(const std::string& text, uint8_t* b) {
    std::memset(b, 0, 72);
    b[0] = 1; b[1] = 0;
    int at = 2, used = 0;
    for (char ch : text) {
        const char u = (ch >= 'a' && ch <= 'z') ? (char)(ch - 32) : ch;
        const HuffCode* hc = nullptr;
        for (int h = 0; h < kNumHuff; ++h) if (kHuff[h].ch == u) hc = &kHuff[h];
        if (!hc) break;
        const int n = (int)std::strlen(hc->bits);
        if (at + n + 1 > 72) break;                          // room for the closing 0
        for (int k = 0; k < n; ++k) b[at + k] = hc->bits[k] == '1';
        at += n; ++used;
    }
    b[at++] = 0;
    while (at < 72) b[at++] = 1;
    return used;
}

} // namespace js8
} // namespace vibe
