// decoders/cw_skimmer.cpp — see cw_skimmer.h for the design. Original VibeSDR code, from first principles: textbook
// short-time Fourier analysis, a two-means classifier, and the Morse code as ITU-R M.1677 defines it.
#include "cw_skimmer.h"
#include "../vibedsp/simd_internal.h"     // ★ VIBE_NEON / VIBE_SSE (and VIBE_FORCE_SCALAR) — the project's one SIMD switch
#include "../vibedsp/third_party/pffft/pffft.h"
#include "cw_reader.h"                    // ★ the reader: soft decisions, a beam, the small ham-CW model (V12, 2026-10-29)
#include "cw_callbook.h"                  // ★★ b100 copies by how likely the call is, and the busted rule
#include "cw_nn.h"                        // ★★ V12 12-02 the neural reader's engine (a second reader, off unless weights are given)
namespace vibe { namespace cw { namespace {
// ★★ V12 11-30 the reader's "a call that exists" (cw_reader.h scpBonus): on MASTER.SCP
bool Reader::callExists(const char* w, int n) { return CallBook::shared().scp(std::string(w, (size_t)n)); }
} } }

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#ifdef CW_DEBUG
#include <cstdio>
#include <cstdlib>
#endif

namespace vibe {
namespace cw {

// ── Morse (ITU-R M.1677-1) ─────────────────────────────────────────────────────────────────────────────────────────
namespace {
struct Code { const char* morse; const char* text; };
// ★ Letters, figures, punctuation, then the prosigns M.1677 gives a sequence but no character. AR (.-.-.) is '+' and
//   BT (-...-) is '=' — the same sequences — and KN (-.--.) is '(' exactly as the Recommendation lists it.
const Code kCodes[] = {
    {".-","A"},{"-...","B"},{"-.-.","C"},{"-..","D"},{".","E"},{"..-.","F"},{"--.","G"},{"....","H"},{"..","I"},
    {".---","J"},{"-.-","K"},{".-..","L"},{"--","M"},{"-.","N"},{"---","O"},{".--.","P"},{"--.-","Q"},{".-.","R"},
    {"...","S"},{"-","T"},{"..-","U"},{"...-","V"},{".--","W"},{"-..-","X"},{"-.--","Y"},{"--..","Z"},
    {".----","1"},{"..---","2"},{"...--","3"},{"....-","4"},{".....","5"},{"-....","6"},{"--...","7"},{"---..","8"},
    {"----.","9"},{"-----","0"},
    {".-.-.-","."},{"--..--",","},{"---...",":"},{"..--..","?"},{".----.","'"},{"-....-","-"},{"-..-.","/"},
    {"-.--.","("},{"-.--.-",")"},{".-..-.","\""},{"-...-","="},{".-.-.","+"},{".--.-.","@"},
    {"...-.","<SN>"},{".-...","<AS>"},{"...-.-","<SK>"},{"-.-.-","<KA>"},{"........","<HH>"},
};
struct Table {
    const char* t[512] = {};
    Table() {
        for (const auto& c : kCodes) {
            unsigned idx = 1;
            for (const char* p = c.morse; *p; ++p) idx = idx * 2 + (*p == '-' ? 1u : 0u);
            if (idx < 512) t[idx] = c.text;
        }
    }
};
const Table& table() { static const Table t; return t; }
} // namespace

const char* morseText(unsigned code) { return code < 512 ? table().t[code] : nullptr; }
std::string morseCode(const std::string& ch) {
    for (const auto& c : kCodes) if (ch == c.text) return c.morse;
    return "";
}
const char* qualityWord(float q) { return q >= 0.75f ? "high" : q >= 0.5f ? "medium" : q >= 0.3f ? "low" : "poor"; }

// ── Callsigns ──────────────────────────────────────────────────────────────────────────────────────────────────────
namespace {
bool isLetter(char c) { return c >= 'A' && c <= 'Z'; }
bool isDigit(char c) { return c >= '0' && c <= '9'; }
/** ★★ THE ITU SERIES (V12, 2026-10-29: "a callsign must make sense before it is spotted"). The Radio Regulations'
 *  table of allocations (Appendix 42) gives every nation its blocks of the first two characters. Of those:
 *    • letter + letter: every pair is allocated except the Q series (Q-codes);
 *    • figure + letter: 2–9 are allocated (2E, 3DA, 4X, 9A …); 0 and 1 are not;
 *    • ONE letter alone before the call-area figure: only the nations with a whole letter — B, F, G, I, K, M, N, R, W;
 *    • letter + figure (A6, C3, E7, S5, T7, V5, Z3 …): the blocks below, as allocated. */
bool ituSeriesOk(const std::string& pre, const std::string& afterPre) {
    if (pre.empty()) return false;
    const char a = pre[0];
    if (a == 'Q' || a == '0' || a == '1') return false;
    if (pre.size() >= 2) {
        if (isDigit(a)) return isLetter(pre[1]);
        return isLetter(pre[1]) || isDigit(pre[1]);
    }
    if (std::strchr("BFGIKMNRW", a)) return true;
    // ★ A letter-and-figure block: the figure is the first of the call's figures ("A65BR" = A6 + 5)
    if (afterPre.empty() || !isDigit(afterPre[0])) return false;
    const char d = afterPre[0];
    static const struct { char l, lo, hi; } kLd[] = {
        { 'A', '2', '9' }, { 'C', '2', '9' }, { 'D', '2', '9' }, { 'E', '2', '7' }, { 'H', '2', '9' }, { 'J', '2', '8' },
        { 'L', '2', '9' }, { 'P', '2', '9' }, { 'S', '2', '9' }, { 'T', '2', '8' }, { 'V', '2', '8' }, { 'Y', '2', '9' },
        { 'Z', '2', '8' } };
    for (const auto& x : kLd) if (x.l == a) return d >= x.lo && d <= x.hi;
    return false;
}
/** The core of a call — PREFIX DIGIT SUFFIX — with no '/'. */
bool isCallCore(const std::string& s) {
    if (s.size() < 3 || s.size() > 8) return false;
    for (char c : s) if (!isLetter(c) && !isDigit(c)) return false;
    // ★ The suffix: 1–4 letters at the end, after the LAST digit.
    size_t d = std::string::npos;
    for (size_t i = 0; i < s.size(); ++i) if (isDigit(s[i])) d = i;
    if (d == std::string::npos || d == s.size() - 1) return false;
    const size_t suffix = s.size() - 1 - d;
    if (suffix < 1 || suffix > 4) return false;
    // ★ The prefix: everything before the call-area digit run — 1 to 3 characters with at least one letter.
    size_t a = d; while (a > 0 && isDigit(s[a - 1])) --a;   // "9A1A": prefix "9A", digit "1" — the run is the digit
    if (d - a > 1) return false;                              // ★ at most two digits in a row (4X4ABC, 3DA0AB)
    const std::string pre = s.substr(0, a);         // "2E0ABC" → "2E", "3DA0AB" → "3DA", "4ABC" → "" (no prefix)
    if (pre.empty() || pre.size() > 3) return false;
    bool letter = false; for (char c : pre) letter |= isLetter(c);
    return letter && ituSeriesOk(pre, s.substr(a));
}
/** Letters after the call's last figure (G4ABC → 3). */
int suffixLetters(const std::string& call) {
    std::string core = call; size_t best = 0, st = 0;
    for (size_t i = 0; i <= call.size(); ++i) if (i == call.size() || call[i] == '/') { if (i - st > best) { best = i - st; core = call.substr(st, i - st); } st = i + 1; }
    int n = 0; for (size_t i = core.size(); i > 0 && isLetter(core[i - 1]); --i) ++n;
    return n;
}
const char* const kWords[] = { "CQ","DE","TEST","TU","TNX","QRZ","QSL","QRL","QRS","QRQ","QTH","NAME","RST","UR","FB","OM",
                               "GM","GA","GE","GN","PSE","AGN","HW","CPY","ES","73","88","5NN","599","K","KN","BK","R","RR",
                               "POTA","SOTA","WWFF","IOTA","DX","NA","EU","AS","AF","OC","SA","JA" };
bool isWord(const std::string& s) { for (const char* w : kWords) if (s == w) return true; return false; }
} // namespace

bool isCallsign(const std::string& in) {
    if (in.size() < 3 || in.size() > 14 || isWord(in)) return false;
    // ★ Portable forms: G4ABC/P, EA8/G4ABC, G4ABC/MM — the longest part is the call, the rest is short.
    std::vector<std::string> parts; std::string cur;
    for (char c : in) { if (c == '/') { parts.push_back(cur); cur.clear(); } else cur += c; }
    parts.push_back(cur);
    if (parts.size() > 3) return false;
    size_t best = 0;
    for (size_t i = 1; i < parts.size(); ++i) if (parts[i].size() > parts[best].size()) best = i;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (parts[i].empty() || (parts[i].size() > 4 && i != best)) return false;
        for (char c : parts[i]) if (!isLetter(c) && !isDigit(c)) return false;
    }
    if (!isCallCore(parts[best])) return false;
    // ★ V12 12-03 (CW net v9) a part AFTER the call is a portable MODIFIER — /P /M /MM /AM /QRP /A /LH, a call-area figure
    // (/4), or a prefix ending in its figure (/KH6, /VE3) — never a word glued on: the neural reader faithfully reads a
    // runner's CQ macro sent with no gap ("CQ CWT W1AW/4CQ CWT…", "SP5DU/MCQ"), and "/4CQ" or "/MCQ" passed as a call.
    for (size_t i = best + 1; i < parts.size(); ++i) {
        const std::string& m = parts[i];
        static const char* const kMod[] = { "P", "M", "MM", "AM", "QRP", "A", "LH" };
        bool ok = false; for (const char* k : kMod) ok |= m == k;
        if (!ok && isDigit(m.back()) && m.size() <= 3) {
            ok = true; for (size_t j = 0; j + 1 < m.size(); ++j) ok &= isLetter(m[j]) || (j == 0 && isDigit(m[j]));
        }
        if (!ok) return false;
    }
    // ★ Strings noise likes to make: a call is not all one letter repeated around a digit ("EEE5E", "TTT0T").
    std::string letters; for (char c : parts[best]) if (isLetter(c)) letters += c;
    bool same = letters.size() >= 3; for (char c : letters) same &= c == letters[0];
    return !same;
}

bool identify(const std::vector<std::string>& w, std::string& call, std::string& how) {
    call.clear(); how.clear();
    const size_t n = w.size();
    if (n < 2) return false;
    std::string c = w[n - 1], p = w[n - 2];
    auto ctx = [&](const char* word, size_t back) {
        for (size_t i = n > back ? n - back : 0; i < n; ++i) if (w[i] == word) return true;
        return false;
    };
    auto howFor = [&]() -> std::string { return ctx("TEST", 6) ? "TEST" : ctx("CQ", 6) ? "CQ" : "DE"; };
    // ★ "CALL TEST" — a contest CQ sent call first.
    if (c == "TEST" && isCallsign(p)) { call = p; how = "TEST"; return true; }
    // ★ A word glued to its context by a missed gap: "DEG4ABC", "CQG4ABC".
    for (const char* g : { "CQ", "DE" }) {
        const size_t gl = std::strlen(g);
        if (c.size() > gl + 2 && c.compare(0, gl, g) == 0 && isCallsign(c.substr(gl))) { p = g; c = c.substr(gl); break; }
    }
    // ★★ A call broken by a gap read as a word space ("DE IU 5R DL"): up to three short pieces after DE/CQ/TEST/TU
    //    joined, the longest that is a call. Two different readings of one call never make a spot by themselves — a spot
    //    needs the SAME call twice.
    for (size_t k = std::min<size_t>(3, n - 1); k >= 2; --k) {
        const std::string& ctxw = w[n - 1 - k];
        if (ctxw != "DE" && ctxw != "CQ" && ctxw != "TEST" && ctxw != "TU") continue;
        std::string j; bool shortParts = true;
        for (size_t i = n - k; i < n; ++i) { if (w[i].size() > 4 || isWord(w[i])) shortParts = false; j += w[i]; }
        if (shortParts && isCallsign(j)) { call = j; how = ctxw == "TEST" ? "TEST" : howFor(); return true; }
    }
    /* ★★ 12-01 MORE OF HOW A STATION SIGNS (M9PSY's own IQ, 15 min of weekday 20 m: he spotted 41, we 12 — and we had READ
     *  most of the rest, in places identify() did not look). VIBE_CW_ID2=0 turns all three off. Each is still one COPY:
     *  the copies rule decides the spot, exactly as for CQ / DE. */
    static const bool id2 = [] { const char* e = std::getenv("VIBE_CW_ID2"); return !(e && std::string(e) == "0"); }();
    if (id2) {
        // (a) THE SIGN-OFF: "… CQ … OK2JIQ K" / "OK2JIQ PSE K" / "OK2JIQ KN" — a call closing a CQ over is the caller.
        //     Only with a CQ in the over: "TNX G4ABC K" in a QSO names the OTHER station.
        {
            size_t j = n - 1;
            const std::string& e = w[j];
            if ((e == "K" || e == "KN" || e == "BK" || e == "<KN>") && j >= 1) {
                --j;
                if (w[j] == "PSE" && j >= 1) --j;
                bool cq = false;
                for (size_t i = j > 6 ? j - 6 : 0; i < j; ++i) cq |= w[i] == "CQ";
                // ★ never the SAME reading twice: "DE BEA4BB PSE K" was counted at DE and again at K (one misread, two copies)
                const bool already = j >= 1 && (w[j - 1] == "DE" || w[j - 1] == "CQ" || w[j - 1] == "TEST" || w[j - 1] == "TU" || w[j - 1] == w[j]);
                if (cq && !already && isCallsign(w[j])) { call = w[j]; how = ctx("TEST", 8) ? "TEST" : "CQ"; return true; }
            }
        }
    }
    if (!isCallsign(c)) return false;
    if (id2) {
        // (b) "CQ MWC SE5V", "CQ SOTA G4ABC": ANY short tag between CQ and the call (letters only, not itself a call) —
        //     the word list knew DX / POTA but not the contest and award tags.
        if (n >= 3 && w[n - 3] == "CQ" && p.size() >= 2 && p.size() <= 5 && !isCallsign(p)) {
            bool letters = true; for (char ch : p) letters &= isLetter(ch);
            if (letters) { call = c; how = howFor(); return true; }
        }
        // (c) "DL8KUD DLSKUD DL8KUD": the call sent twice with a garbled copy (or any non-call) between.
        if (n >= 3 && w[n - 3] == c && (!isCallsign(p) || oneEdit(p, c))) { call = c; how = howFor(); return true; }
    }
    if (p == "DE" || p == "TU") { call = c; how = howFor(); return true; }
    if (p == "CQ" || p == "TEST") { call = c; how = p == "TEST" || ctx("TEST", 6) ? "TEST" : "CQ"; return true; }
    // ★ "CQ DX G4ABC", "CQ POTA G4ABC", "CQ CQ TEST G4ABC" — a modifier between CQ and the call.
    if (n >= 3 && (w[n - 3] == "CQ" || w[n - 3] == "TEST") && isWord(p)) { call = c; how = howFor(); return true; }
    // ★ The call sent twice — "G4ABC G4ABC" — how every station signs.
    if (p == c) { call = c; how = howFor(); return true; }
    return false;
}

/** ★★ 12-01 A SENTENCE READ AS ONE WORD (M9PSY's IQ, weekday 20 m: "4OE8CWGDER3ZBI" = OE8CWG DE R3ZBI, "IXR3ZBIDEHA6OZK" =
 *  R3ZBI DE HA6OZ K — a fast exchange whose word gaps the reader took for letter gaps). Split at a "DE" whose RIGHT part is a
 *  call (a trailing K dropped when the call without it is on MASTER.SCP and the call with it is not); the left part stays
 *  a word of its own. Never for a word that is itself a call on MASTER.SCP. VIBE_CW_DEGLUE=0 off. Each piece is still one
 *  reading — the copies rule decides the spot. */
std::vector<std::string> deglue(const std::string& w) {
    static const bool on = [] { const char* e = std::getenv("VIBE_CW_DEGLUE"); return !(e && std::string(e) == "0"); }();
    if (!on || w.size() < 5 || CallBook::shared().scp(w)) return { w };
    /* ★ "CQCQCQDEM9PSY", "CQCQM9PSY", "CQCQCQ" + "DEM9PSY": the CQs peeled off the front one by one (only when what is left
     *  is a call, or a DE + call further on) — then the DE split below. */
    {
        size_t at = 0; int cqs = 0;
        while (w.compare(at, 2, "CQ") == 0 && w.size() - at > 2) { at += 2; ++cqs; }
        if (cqs > 0) {
            const std::string rest = w.substr(at);
            std::vector<std::string> out(cqs, "CQ");
            if (rest.size() > 4 && rest.compare(0, 2, "DE") == 0 && isCallsign(rest.substr(2))) { out.push_back("DE"); out.push_back(rest.substr(2)); return out; }
            if (isCallsign(rest) && !isWord(rest)) { out.push_back(rest); return out; }
        }
    }
    /* ★★ 12-01 MORE GLUE, from the published decoders (sdrainer's parseCallsign; CW Skimmer's band map) — each only when what
     *  is left is a call. VIBE_CW_GLUE2=0 off. */
    static const bool g2 = [] { const char* e = std::getenv("VIBE_CW_GLUE2"); return !(e && std::string(e) == "0"); }();
    if (g2) {
        CallBook& cb = CallBook::shared();
        // the call sent twice with no gap: "DL1ABCDL1ABC"
        if (w.size() % 2 == 0 && w.size() >= 6 && w.compare(0, w.size() / 2, w, w.size() / 2, std::string::npos) == 0
            && isCallsign(w.substr(0, w.size() / 2))) { const std::string h = w.substr(0, w.size() / 2); return { h, h }; }
        // a contest word stuck on the end: "K3ATCQ", "DL1ABCTEST", "DK8QY5NN"
        for (const char* g : { "TEST", "CQ", "TU", "5NN", "599" }) {
            const size_t gl = std::strlen(g);
            if (w.size() > gl + 2 && w.compare(w.size() - gl, gl, g) == 0 && isCallsign(w.substr(0, w.size() - gl)) && !cb.scp(w)) {
                // ★ calls END in TU and CQ (EA4ETU — split once into the bust EA4E): those two only onto a MASTER.SCP call
                const bool letters = std::strcmp(g, "TU") == 0 || std::strcmp(g, "CQ") == 0;
                if (!letters || cb.scp(w.substr(0, w.size() - gl))) return { w.substr(0, w.size() - gl), g };
            }
        }
        // "…CQDE" / "RQCQDE": the keywords at the end of a word of junk
        if (w.size() >= 5 && w.compare(w.size() - 4, 4, "CQDE") == 0) {
            std::vector<std::string> out;
            if (w.size() > 4) out.push_back(w.substr(0, w.size() - 4));
            out.push_back("CQ"); out.push_back("DE");
            return out;
        }
        // ✗ MEASURED AND DROPPED: one stray character off either end when the rest is on MASTER.SCP — R1TEI → R1TE, but also
        //   the real OK1TPI → OK1TP (a bust). The run-on trim (only onto a call already spotted here) covers the safe half.
    }
    if (w.size() < 6) return { w };
    for (size_t i = 1; i + 2 < w.size(); ++i) {
        if (w[i] != 'D' || w[i + 1] != 'E') continue;
        std::string right = w.substr(i + 2), left = w.substr(0, i);
        bool k = false;
        if (right.size() > 3 && right.back() == 'K' && isCallsign(right.substr(0, right.size() - 1))
            && CallBook::shared().scp(right.substr(0, right.size() - 1)) && !CallBook::shared().scp(right)) { right.pop_back(); k = true; }
        if (!isCallsign(right)) continue;
        std::vector<std::string> out;
        if (!left.empty()) out.push_back(left);
        out.push_back("DE"); out.push_back(right);
        if (k) out.push_back("K");
        return out;
    }
    return { w };
}

/** ★★ V12 12-01 a CALLER, echoed by the runner with the report — "DK8QY 5NN". The neural evaluator found M9PSY's coverage
 *  lead is mostly callers, which identify() never names. MASTER.SCP calls only. ON (2 copies) since 12-01: 42 min of CQ WW
 *  115 → 139 calls, every one right; 40 m unchanged. VIBE_CW_RPT=0 turns it off, =N asks N copies. */
static int rptCopies() { static const int n = [] { const char* e = std::getenv("VIBE_CW_RPT"); return e ? std::max(0, std::atoi(e)) : 2; }(); return n; }
/** ★★ V12 12-01 BOTH SIDES OF THE EXCHANGE (VIBE_CW_RPTX=0 off): the caller's own bare call, read on ANOTHER signal close by
 *  shortly before or after, is a second, independent copy of the runner's "CALL 5NN" — two transmitters, two readings. */
static bool rptCross() { static const bool on = [] { const char* e = std::getenv("VIBE_CW_RPTX"); return !(e && std::string(e) == "0"); }(); return on; }
bool identifyCaller(const std::vector<std::string>& w, std::string& call) {
    const size_t n = w.size();
    if (n < 2 || !rptCopies()) return false;
    const std::string& c = w[n - 1];
    if (c != "5NN" && c != "599" && c != "ENN") return false;
    if (!isCallsign(w[n - 2])) return false;
    call = w[n - 2];
    return true;
}

// ── The kernels ───────────────────────────────────────────────────────────────────────────────────────────────────
// ★★ Every loop the skimmer runs over ALL bins is here, as a NEON body, an SSE2 body and the scalar reference.
//    NEON: only ARMv7-safe intrinsics (no vaddvq / vmaxvq — those are AArch64-only), so the Pi 2 runs the same code
//    as arm64. SSE2: nothing newer (no blendv, no hadd), so a 32-bit Atom runs it.
namespace {
/** out = in · w, complex (interleaved re/im) — the window on IQ. */
void windowCplx(const float* in, const float* w, float* out, int n) {
    int i = 0;
#if VIBE_NEON
    for (; i + 4 <= n; i += 4) {
        float32x4x2_t z = vld2q_f32(in + 2 * i);
        const float32x4_t ww = vld1q_f32(w + i);
        z.val[0] = vmulq_f32(z.val[0], ww); z.val[1] = vmulq_f32(z.val[1], ww);
        vst2q_f32(out + 2 * i, z);
    }
#elif VIBE_SSE
    for (; i + 4 <= n; i += 4) {
        const __m128 ww = _mm_loadu_ps(w + i);
        // ★ interleaved: lanes r0 i0 r1 i1 take w0 w0 w1 w1
        const __m128 lo = _mm_unpacklo_ps(ww, ww), hi = _mm_unpackhi_ps(ww, ww);
        _mm_storeu_ps(out + 2 * i,     _mm_mul_ps(_mm_loadu_ps(in + 2 * i), lo));
        _mm_storeu_ps(out + 2 * i + 4, _mm_mul_ps(_mm_loadu_ps(in + 2 * i + 4), hi));
    }
#endif
    for (; i < n; ++i) { out[2 * i] = in[2 * i] * w[i]; out[2 * i + 1] = in[2 * i + 1] * w[i]; }
}
void windowReal(const float* in, const float* w, float* out, int n) {
    int i = 0;
#if VIBE_NEON
    for (; i + 4 <= n; i += 4) vst1q_f32(out + i, vmulq_f32(vld1q_f32(in + i), vld1q_f32(w + i)));
#elif VIBE_SSE
    for (; i + 4 <= n; i += 4) _mm_storeu_ps(out + i, _mm_mul_ps(_mm_loadu_ps(in + i), _mm_loadu_ps(w + i)));
#endif
    for (; i < n; ++i) out[i] = in[i] * w[i];
}
/** p[i] = |z[i]|² over interleaved complex bins. */
void power(const float* z, float* p, int n) {
    int i = 0;
#if VIBE_NEON
    for (; i + 4 <= n; i += 4) {
        const float32x4x2_t v = vld2q_f32(z + 2 * i);
        vst1q_f32(p + i, vmlaq_f32(vmulq_f32(v.val[0], v.val[0]), v.val[1], v.val[1]));
    }
#elif VIBE_SSE
    for (; i + 4 <= n; i += 4) {
        __m128 re, im; vibedsp::sseLoad2(z + 2 * i, re, im);
        _mm_storeu_ps(p + i, _mm_add_ps(_mm_mul_ps(re, re), _mm_mul_ps(im, im)));
    }
#endif
    for (; i < n; ++i) p[i] = z[2 * i] * z[2 * i] + z[2 * i + 1] * z[2 * i + 1];
}
/** ★★ THE PER-BIN STATE, ONE PASS: the short average S, the long average M, and the floor F, which falls at aD toward
 *  S and rises at aU — but never by more than cU·F a hop, so a strong keyed carrier cannot drag its own floor up. */
struct Rates { float aS, aM, aD, aU, cU, tiny; };
void track(const float* P, float* S, float* M, float* F, int n, const Rates& r) {
    int i = 0;
#if VIBE_NEON
    const float32x4_t aS = vdupq_n_f32(r.aS), aM = vdupq_n_f32(r.aM), aD = vdupq_n_f32(r.aD), aU = vdupq_n_f32(r.aU),
                      cU = vdupq_n_f32(r.cU), tiny = vdupq_n_f32(r.tiny);
    for (; i + 4 <= n; i += 4) {
        const float32x4_t p = vld1q_f32(P + i);
        float32x4_t s = vld1q_f32(S + i), m = vld1q_f32(M + i), f = vld1q_f32(F + i);
        s = vmlaq_f32(s, vsubq_f32(p, s), aS);
        m = vmlaq_f32(m, vsubq_f32(p, m), aM);
        const float32x4_t d = vsubq_f32(s, f);
        const float32x4_t down = vmulq_f32(d, aD);
        const float32x4_t up = vminq_f32(vmulq_f32(d, aU), vmulq_f32(f, cU));
        f = vmaxq_f32(vaddq_f32(f, vbslq_f32(vcltq_f32(s, f), down, up)), tiny);
        vst1q_f32(S + i, s); vst1q_f32(M + i, m); vst1q_f32(F + i, f);
    }
#elif VIBE_SSE
    const __m128 aS = _mm_set1_ps(r.aS), aM = _mm_set1_ps(r.aM), aD = _mm_set1_ps(r.aD), aU = _mm_set1_ps(r.aU),
                 cU = _mm_set1_ps(r.cU), tiny = _mm_set1_ps(r.tiny);
    for (; i + 4 <= n; i += 4) {
        const __m128 p = _mm_loadu_ps(P + i);
        __m128 s = _mm_loadu_ps(S + i), m = _mm_loadu_ps(M + i), f = _mm_loadu_ps(F + i);
        s = _mm_add_ps(s, _mm_mul_ps(_mm_sub_ps(p, s), aS));
        m = _mm_add_ps(m, _mm_mul_ps(_mm_sub_ps(p, m), aM));
        const __m128 d = _mm_sub_ps(s, f);
        const __m128 down = _mm_mul_ps(d, aD);
        const __m128 up = _mm_min_ps(_mm_mul_ps(d, aU), _mm_mul_ps(f, cU));
        const __m128 lt = _mm_cmplt_ps(s, f);
        const __m128 step = _mm_or_ps(_mm_and_ps(lt, down), _mm_andnot_ps(lt, up));   // ★ SSE2's select
        f = _mm_max_ps(_mm_add_ps(f, step), tiny);
        _mm_storeu_ps(S + i, s); _mm_storeu_ps(M + i, m); _mm_storeu_ps(F + i, f);
    }
#endif
    for (; i < n; ++i) {
        S[i] += (P[i] - S[i]) * r.aS;
        M[i] += (P[i] - M[i]) * r.aM;
        const float d = S[i] - F[i];
        const float step = S[i] < F[i] ? d * r.aD : std::min(d * r.aU, F[i] * r.cU);
        F[i] = std::max(F[i] + step, r.tiny);
    }
}
/** Indices i in [0, n) where M[i] > k·F[i] — the scan for carriers. Four bins tested per instruction; only a group
 *  with something in it is looked at one by one. */
int above(const float* M, const float* F, float k, int n, int* idx, int maxIdx) {
    int c = 0, i = 0;
#if VIBE_NEON
    const float32x4_t kk = vdupq_n_f32(k);
    for (; i + 4 <= n && c + 4 <= maxIdx; i += 4) {
        const uint32x4_t g = vcgtq_f32(vld1q_f32(M + i), vmulq_f32(vld1q_f32(F + i), kk));
        const uint32x2_t o = vorr_u32(vget_low_u32(g), vget_high_u32(g));
        if ((vget_lane_u32(o, 0) | vget_lane_u32(o, 1)) == 0) continue;
        for (int j = 0; j < 4; ++j) if (M[i + j] > k * F[i + j]) idx[c++] = i + j;
    }
#elif VIBE_SSE
    const __m128 kk = _mm_set1_ps(k);
    for (; i + 4 <= n && c + 4 <= maxIdx; i += 4) {
        const int mask = _mm_movemask_ps(_mm_cmpgt_ps(_mm_loadu_ps(M + i), _mm_mul_ps(_mm_loadu_ps(F + i), kk)));
        if (!mask) continue;
        for (int j = 0; j < 4; ++j) if (mask & (1 << j)) idx[c++] = i + j;
    }
#endif
    for (; i < n && c < maxIdx; ++i) if (M[i] > k * F[i]) idx[c++] = i;
    return c;
}

/** PFFFT's sizes: a multiple of 32 whose only factors are 2, 3 and 5 (the stricter real-transform rule, so one rule
 *  serves both). */
bool pffftSize(int n) {
    if (n < 32 || n % 32) return false;
    while (n % 2 == 0) n /= 2;
    while (n % 3 == 0) n /= 3;
    while (n % 5 == 0) n /= 5;
    return n == 1;
}
int nearestPffftSize(double target) {
    int best = 32; double bd = 1e9;
    for (int n = 32; n <= 65536; n += 32) {
        if (!pffftSize(n)) continue;
        const double d = std::fabs(std::log((double)n / target));
        if (d < bd) { bd = d; best = n; }
    }
    return best;
}
} // namespace

const char* Skimmer::simdName() {
#if VIBE_NEON
    return "neon";
#elif VIBE_SSE
    return "sse2";
#else
    return "scalar";
#endif
}

// ── The engine ─────────────────────────────────────────────────────────────────────────────────────────────────────
namespace {
constexpr int kGuard = 5;          // bins either side of the searched band, so a signal's neighbours always exist
constexpr int kHist = 192;         // ≈ 1 s of a signal's power, for the ghost test
constexpr int kRing = 24;          // marks kept for the two-means
constexpr int kGapRing = 40;       // gaps kept for the three-means (word gaps are rarer)
#ifdef VIBE_CW_LANE35
constexpr int kLanes = 5;   // ★★ 11-30 A/B: a fifth lane at contest speed (see kLaneSpec)
#else
constexpr int kLanes = 4;
#endif
constexpr size_t kRunLog = 4096;   // a tentative signal's on/off runs, re-decoded when it is confirmed
/** ★★ THE FLOOR'S BIAS, MEASURED (cw_bench bias, pure noise, IQ and audio): the floor settles at a low quantile of the
 *  short average, this many times below the noise's mean. scripts/test-cw.sh checks it stays within ±0.5 dB. */
constexpr float kFloorBias = 1.53f;
/** ★★★ FOUR SPEED LANES, each a whole decoder with a FIXED smoothing (see Lane). Target WPM and the range each serves —
 *  they overlap, so a signal is always well inside one. */
struct LaneSpec { float wpm, lo, hi; };
#ifdef VIBE_CW_LANE35
// ★★ 11-30 contest CW runs at 31–36 WPM — the EDGE of both the 45 and 25 lanes; a lane centred there (appended, so the
//    indices above keep their meaning — a new signal starts on lane 1)
constexpr LaneSpec kLaneSpec[kLanes] = { { 45, 30, 60 }, { 25, 16, 40 }, { 13, 8.5f, 21 }, { 7, 5, 11 }, { 35, 24, 48 } };
#else
constexpr LaneSpec kLaneSpec[kLanes] = { { 45, 30, 60 }, { 25, 16, 40 }, { 13, 8.5f, 21 }, { 7, 5, 11 } };
#endif

/** ★ The character assembler — the same rules live and when a tentative signal's runs are re-decoded. */
struct Assembler {
    unsigned code = 1; int nel = 0; bool overflow = false; float conf = 1.f;
    // ★ The character's own speed (V12, 2026-10-29: the SPEED RANGE): its marks and inner gaps, against PARIS units
    float dur = 0; int units = 0, gaps = 0; float lastDur = 0; int lastUnits = 0;
    void element(bool dash, float len = 0) {
        if (nel < 9) { code = code * 2 + (dash ? 1u : 0u); ++nel; } else overflow = true;
        dur += len; units += dash ? 3 : 1;
    }
    void innerGap(float len) { dur += len; ++units; ++gaps; }
    /** The character so far, or nullptr when it is not one (and the state is cleared either way). */
    const char* take() {
        const char* t = (!overflow && nel > 0) ? morseText(code) : nullptr;
        lastDur = gaps == nel - 1 ? dur : 0; lastUnits = units;   // ★ only when every inner gap was seen
        code = 1; nel = 0; overflow = false; conf = 1.f; dur = 0; units = 0; gaps = 0;
        return t;
    }
};
}

struct Skimmer::Impl {
    Skimmer* owner = nullptr;     // ★ for its callbacks
    Config cfg;
    int N = 0, H = 0;             // FFT size, hop
    double binHz = 0, hopSec = 0;
    PFFFT_Setup* setup = nullptr;
    float *fin = nullptr, *fout = nullptr, *work = nullptr;
    std::vector<float> win;
    std::vector<float> in;        // the last N samples (complex: 2N floats)
    std::vector<float> stage;     // the next hop, filling
    int staged = 0;
    // ★ The work bins: shifted-spectrum indices [w0, w1); the searched ones are [w0+kGuard, w1-kGuard).
    int w0 = 0, w1 = 0, nw = 0;
    std::vector<float> P, S, M, F;
    std::vector<int> cand;
    Rates rates{};
    uint64_t hopN = 0;
    int64_t startMs = 0;
    int nextId = 1;
    uint64_t ghosts = 0, tentDropped = 0, broadband = 0, bustsHeld = 0;
    /** ★★ b100 this engine's own scope in the busted rule when its host gives no RF (cw_callbook.h: 0 = RF, shared). */
    const uint64_t bookScope = [] { static std::atomic<uint64_t> n{0}; return ++n; }();
    /* ★★ V12 12-02 the neural reader's model (shared by every skimmer of the process that names the same file) */
    std::shared_ptr<const nn::Model> nnModel;
    int nnActive = 0;
    bool primed = false;           // ★ the trackers are seeded from the first full window's power, not from zero
    uint64_t warmEnd = 0;

    struct HoldOff { int bin; uint64_t until; };
    std::vector<HoldOff> hold;

    struct Run { uint16_t len; bool mark; };
    /** ★★★ ONE LANE = ONE COMPLETE DECODER AT ONE FIXED SMOOTHING. The smoothing that suits a signal depends on its
     *  speed, and the speed is learnt from what the smoothing lets through — so a single decoder that adapts its own
     *  smoothing has a trap either way: a weak signal's marks break up, the speed reads fast, the smoothing shortens, the
     *  marks break up more ("146 WPM"); a fast signal's gaps fill in, the speed reads slow, the smoothing lengthens, the
     *  gaps vanish. Fixed smoothing has no loop. Four lanes (45, 25, 13 and 7 WPM) each learn the speed inside their
     *  own range; the lane whose keying looks most like Morse is the one shown. A lane is a few dozen operations a hop,
     *  so four of them for each signal cost less than a twentieth of the FFT. */
    struct Lane {
        int L = 1, minRun = 1; float uLo = 1, uHi = 100, dotLane = 11.25f;   // ★ dotLane: the dot at the lane's own speed
        float floorK = 1;              // ★ stepLane's noise floor factor for this L (a square root — once, not every hop)
        float sm[24] = {}; int smPos = 0; float smSum = 0;
        float markLvl = 0, mu = 1;     // ★ mu: the noise under it, this hop
        float eh[256] = {}; uint8_t ehPos = 0;
        uint32_t altSeen = 0;   // ★★ 11-30 the reader's alternatives already looked at (rd.altSeq)   // ★★ 11-30 the last 256 hops of this lane's level (the faint-element search)
        bool on = false; int run = 0, pend = 0;
        double onSum = 0, offSum = 0; uint32_t onN = 0, offN = 0;
        float unit = 11.25f, markSplit = 22.5f, charSplit = 22.5f, wordSplit = 56.f;
        float marks[kRing] = {}; int nMarks = 0, mPos = 0;
        float gaps[kGapRing] = {}; int nGaps = 0, gPos = 0;
        float dotC = 0, dashC = 0, markSpread = 1.f, gapRatio = 0; bool markSep = false;   // ★ the ring's clusters: STATS
        // ★★★ THE LIVE TIMING (human fists, 2026-10-25): five running centres, each followed element by element — the dot,
        //     the dash, and the element / character / word gaps — so the dash:dot ratio (2.5–4:1), the weighting and the
        //     spacing are each the sender's own, not 1:3:7 assumed. One odd element moves its centre at most 6 % (a
        //     clipped step), so a speed CHANGE is followed within a few characters and a fumble is not.
        float cDot = 11.25f, cDash = 33.75f, cG1 = 11.25f, cG3 = 33.75f, cG7 = 78.75f;
        bool seedM = false, seedG = false;
        int gapTick = 0, markTick = 0;
        // ★★ A NEW OVER RE-SYNCS: after a pause the first marks are held (not decoded) until there are enough to say the
        //    new speed, then decoded with it — an operator back at 30 WPM after 15 was read as all dots for a word.
        bool buffering = false; std::vector<Run> ov;
        Assembler as;
        bool wordOpen = false;         // a character has been emitted since the last word space
        std::vector<Run> runs;         // ★ while tentative: every committed run, for the re-decode
        std::string text, word;
        std::vector<std::string> words;
        unsigned chars = 0, valid = 0, elems = 0;   // ★ elems: in the valid characters — noise makes E and T, text ≈ 3
        float quality = 0, validRate = 0;
        float recentEpc = 2.5f;        // ★ elements per valid character, recently (a moving mean) — noise sinks to ≈ 1.5
        int etRun = 0;                 // ★ one-element characters (E, T) in a row — three is how a station's tail starts
        // ★ This OVER's characters (since the last pause), held while the signal is on hold (Sig::overHold)
        unsigned overChars = 0, overValid = 0, overElems = 0;
        std::string overText; std::vector<std::string> overWords;
        // ★★★ THE READER (V12, 2026-10-29): what is SHOWN comes from here — soft decisions over the elements, a beam,
        //     the small model breaking ties (cw_reader.h). The hard decisions above still drive every statistic (quality,
        //     holds, lanes, confirmation), so what was tuned there is unchanged. Fed only once the signal is confirmed.
        Reader rd;
        // ★ The reader's own letter / word gap centres: two clusters of the gaps longer than an element gap — a fist
        //   whose word gaps are only ≈ 1.2 of its letter gaps (G4TPJ, 3555.30) has them, where the lane's centres are
        //   held 2:1 apart (as they must be for its own hard decisions).
        float rG3 = 0, rG7 = 0, rS3 = 0.18f, rS7 = 0.25f, rSe = 0.2f; bool rOwn = false;   // ★ rG3/rG7 in UNITS (× unit)
        float rg[kGapRing] = {}; int nRg = 0, rgPos = 0;   // ★ letter/word-sized gaps, log(gap ÷ the unit at the time)
        // ★ The speed of each recent character (PARIS units), for the SPEED RANGE shown
        float spd[32] = {}; int nSpd = 0, spdPos = 0;
        // ★ How well this lane's own (hard) reading fits the ham-CW model: −ln P a symbol, a moving mean. Real CW reads
        //   ≈ 1.5–2.5; a fast lane keyed by noise or a data mode ("NEISREIS8NEIS…") reads far worse (the fast gate).
        uint32_t lmCtx = 0; float lmAvg = 3.0f; unsigned lmN = 0;
        double contrast() const { return onN && offN ? (onSum / onN) / std::max(1e-9, offSum / offN) : 0.0; }
    };
    struct Sig {
        int id = 0, bin = 0, best = 1;
        bool confirmed = false;
        uint64_t born = 0, lastMark = 0, lastGhostCheck = 0;
        bool ghostChecked = false;
        float hist[kHist] = {}; int hpos = 0, hfill = 0;
        // ★ The power ±190 and ±375 Hz either side, over the same second — the broadband test (isNotCw).
        float probe[4][kHist] = {};
        float noise = 0;
        Lane lane[kLanes];
        std::map<std::string, int> callCount;
        /** ★★ 12-01 calls this signal SIGNED (identified at CQ / DE / TEST — never a caller's echo): how, and when — the
         *  CW Skimmer rule's window. A later bare repeat of the same call counts as a copy (checkCall). */
        std::map<std::string, std::pair<std::string, uint64_t>> owned;
        /* ★★ V12 11-30 LANE AGREEMENT (the contest replay: two lanes reading the SAME call within 3 s were right 913 times in
         *  1,093 — a single read 5–7 %): each lane's last identified call, and whether this word was credited already */
        std::string laneRaw[kLanes]; uint64_t laneRawHop[kLanes] = {};
        std::string bestRaw; uint64_t bestRawHop = 0; bool agreeCredited = false, agreeRecount = false;
        std::map<std::string, uint64_t> callSpotted;
        std::string call, shown;        // ★ shown: the text sent to the listener (show), for the signals list
        float shownWpm = 0;             // ★ …and the speed it was read at
        float wpmEst = 0; unsigned estN = 0;   // ★ the station's ESTABLISHED speed (the speed sanity check)
        int64_t firstMs = 0, lastMs = 0;
        uint64_t noisySince = 0;
        int pendingBest = -1;          // ★ a better lane, waiting for a word boundary to take over (chooseLane)
        /** ★★★ AN OVER STARTS ON HOLD (human fists: the reply is another operator, another speed). After a pause every lane
         *  decodes the new over but none is shown; once one lane has read it clearly (or after a few seconds) the BEST LANE
         *  FOR THIS OVER is chosen and its text so far shown in one piece — so a change of speed between overs, which can
         *  move a signal to another lane, never loses the start of the over to the lane that suited the last one. */
        /* ★★ V12 12-02 THE NEURAL READER on this signal (null = not running on it): its stream, its word being read, its last
         *  words, and its OWN copy counts and signed calls — the two readers hear the same audio, so one reader's copy is
         *  never counted again as the other's (VIBE_CW_NN_SHARE=1 merges them, an experiment). */
        std::unique_ptr<nn::Stream> nn;
        std::string nnWord; std::vector<std::string> nnWords;
        std::vector<float> nnConf;   ///< ★ 12-03 the net's confidence in each of nnWords (cw_nn.h takeWordConf)
        std::map<std::string, int> nnCount;
        std::map<std::string, std::pair<std::string, uint64_t>> nnOwned;
        bool overHold = false; uint64_t holdSince = 0;       // ★ a confirmed signal whose keying stopped looking like Morse, since when (0 = it does)
        const Lane& bestLane() const { return lane[best]; }
    };
    std::vector<std::unique_ptr<Sig>> sigs;
    std::deque<SignalView> gone;

    // ── geometry ──
    double offsetOf(double shiftedBin) const {
        return cfg.complexIn ? (shiftedBin - N / 2) * binHz : shiftedBin * binHz;
    }
    int64_t now() const { return startMs + (int64_t)std::llround((double)hopN * hopSec * 1000.0); }
    uint64_t hopsFor(double sec) const { return (uint64_t)std::max(1.0, sec / hopSec); }
    float dotHops(float wpm) const { return (float)(1.2 / wpm / hopSec); }

    void init(const Config& c) {
        cfg = c;
        N = nearestPffftSize(c.rate / c.binHz);
        H = N / 4;
        binHz = c.rate / N;
        hopSec = H / c.rate;
        setup = pffft_new_setup(N, c.complexIn ? PFFFT_COMPLEX : PFFFT_REAL);
        const size_t fl = (size_t)N * (c.complexIn ? 2 : 1);
        fin = (float*)pffft_aligned_malloc(fl * sizeof(float));
        fout = (float*)pffft_aligned_malloc(fl * sizeof(float));
        work = (float*)pffft_aligned_malloc(fl * sizeof(float));
        win.resize((size_t)N);
        // ★ Hann (periodic): sidelobes −31 dB falling 18 dB an octave — a 47 Hz bin with a main lobe of ±2 bins, so two
        //   signals 100 Hz apart are two peaks. Leakage further out is the ghost test's job, not the window's.
        for (int i = 0; i < N; ++i) win[(size_t)i] = 0.5f - 0.5f * (float)std::cos(2.0 * M_PI * i / N);
        in.assign(fl, 0.0f);
        stage.assign((size_t)H * (c.complexIn ? 2 : 1), 0.0f);
        // ★ The searched band, in shifted-spectrum bins (complex: bin N/2 is 0 Hz; real: bin k is k·binHz).
        int s0, s1;
        if (c.complexIn) {
            s0 = (int)std::floor(c.loHz / binHz) + N / 2;
            s1 = (int)std::ceil(c.hiHz / binHz) + N / 2 + 1;
            const int edge = std::max(kGuard, N / 32);   // ★ never the outermost 3 % — the channel filter's roll-off
            s0 = std::max(s0, edge + kGuard); s1 = std::min(s1, N - edge - kGuard);
        } else {
            s0 = (int)std::floor(c.loHz / binHz);
            s1 = (int)std::ceil(c.hiHz / binHz) + 1;
            s0 = std::max(s0, 1 + kGuard); s1 = std::min(s1, N / 2 - kGuard);
        }
        if (s1 <= s0) s1 = s0 + 1;
        w0 = s0 - kGuard; w1 = s1 + kGuard; nw = w1 - w0;
        P.assign((size_t)nw, 0.0f); S = P; M = P; F = P;
        cand.assign((size_t)nw, 0);
        const double hz = 1.0 / hopSec;
        auto a = [&](double tauSec) { return (float)(1.0 - std::exp(-1.0 / (tauSec * hz))); };
        // ★ S ≈ 50 ms, M ≈ 0.4 s; the floor falls toward S over ≈ 0.6 s and rises over ≈ 20 s, never faster than 1 dB/s.
        rates.aS = a(0.05); rates.aM = a(0.4); rates.aD = a(0.6); rates.aU = a(20.0);
        rates.cU = (float)(std::pow(10.0, 1.0 / 10.0 / hz) - 1.0);
        rates.tiny = 1e-30f;
        startMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        {   // ★★ V12 12-02 the neural reader: Config::nnWeights, else VIBE_CW_NN (the scoring tools); one load per file per process
            std::string path = c.nnWeights;
            if (path.empty()) { const char* e = std::getenv("VIBE_CW_NN"); if (e && *e) path = e; }
#ifdef __APPLE__
            /* ★ 12-10 Mac server: a weights file beside the config switches it on (launchctl setenv from ssh never reaches
             *  the app — same route as gpu-front.on). Test-build switch until the Setup setting exists. */
            if (path.empty()) {
                if (const char* h = std::getenv("HOME")) {
                    const std::string f = std::string(h) + "/Library/Application Support/VibeServer/cw-nn.vcwn";
                    if (FILE* t = std::fopen(f.c_str(), "rb")) { std::fclose(t); path = f; }
                }
            }
#endif
            if (!path.empty()) {
                static std::mutex mx; static std::map<std::string, std::shared_ptr<const nn::Model>> cache;
                std::lock_guard<std::mutex> l(mx);
                auto it = cache.find(path);
                if (it == cache.end()) {
                    std::string err; auto m = nn::loadShared(path, &err);
                    if (!m) std::fprintf(stderr, "[cw] neural reader OFF: %s\n", err.c_str());
                    else std::fprintf(stderr, "[cw] neural reader ON: %s (version %s, %s kernels)\n", path.c_str(), m->version.c_str(), nn::simdName());
                    it = cache.emplace(path, m).first;
                }
                nnModel = it->second;
            }
        }
    }
    ~Impl() {
        if (setup) pffft_destroy_setup(setup);
        if (fin) pffft_aligned_free(fin);
        if (fout) pffft_aligned_free(fout);
        if (work) pffft_aligned_free(work);
    }
    void initLane(Lane& l, const LaneSpec& sp, float markLvl) {
        const float dot = dotHops(sp.wpm);
        // ★★ THE MATCHED FILTER, ROUGHLY: the window already integrates ≈ 10 ms; the moving sum brings the total to about
        //    three quarters of the lane's dot — most of the noise out, the gaps left their depth.
        l.L = std::max(1, std::min(24, (int)std::lround((0.75 * dot * hopSec * 1000.0 - 10.0) / (hopSec * 1000.0))));
        l.floorK = 1.0f + 3.0f / std::sqrt(std::max(1.0f, 0.5f * (float)l.L));   // ★ see stepLane
        l.minRun = std::max(1, (int)std::lround(0.35f * dot));   // ★ a run shorter than a third of a dot is a flicker
        l.uLo = dotHops(sp.hi); l.uHi = dotHops(sp.lo); l.dotLane = dot;
        l.unit = dot; l.markSplit = 2.0f * dot; l.charSplit = 2.0f * dot; l.wordSplit = 5.0f * dot;
        l.cDot = dot; l.cDash = 3 * dot; l.cG1 = dot; l.cG3 = 3 * dot; l.cG7 = 7 * dot;
        l.markLvl = markLvl;
        l.runs.reserve(128);
    }

    // ── the hop ──
    void doHop() {
        if (cfg.complexIn) {
            windowCplx(in.data(), win.data(), fin, N);
            pffft_transform_ordered(setup, fin, fout, work, PFFFT_FORWARD);
            // ★ Shifted bin s ↔ natural bin (s + N/2) mod N: two contiguous runs, two calls of the kernel.
            const int half = N / 2;
            const int a1 = std::min(w1, half);
            if (w0 < a1) power(fout + 2 * (w0 + half), P.data(), a1 - w0);
            const int b0 = std::max(w0, half);
            if (b0 < w1) power(fout + 2 * (b0 - half), P.data() + (b0 - w0), w1 - b0);
        } else {
            windowReal(in.data(), win.data(), fin, N);
            pffft_transform_ordered(setup, fin, fout, work, PFFFT_FORWARD);
            power(fout + 2 * w0, P.data(), nw);   // ★ w0 ≥ 1: bin 0's slot holds DC and Nyquist, never read
        }
        ++hopN;
        // ★★ WARM-UP. The first windows are mostly the zeros the buffer started with, so nothing is seeded from them: the
        //    trackers start at the first FULL window, and for the first second the floor follows the noise both ways at
        //    the same rate (its +1 dB a second cap is for keyed carriers, which there is no knowing yet). Seeded from a
        //    part-empty window, the floor began 20 dB low and every bin was a "signal" for half a minute.
        if (hopN < 4) return;
        if (!primed) {
            for (int i = 0; i < nw; ++i) { const float p = std::max(P[(size_t)i], 1e-30f); S[(size_t)i] = M[(size_t)i] = p; F[(size_t)i] = p / kFloorBias; }
            primed = true; warmEnd = hopN + hopsFor(1.0);
        }
        if (hopN < warmEnd) {
            Rates w = rates; w.aU = w.aD = rates.aD * 4.0f; w.cU = 1e9f; w.aM = std::max(rates.aM, 0.05f);
            track(P.data(), S.data(), M.data(), F.data(), nw, w);
            return;
        }
        track(P.data(), S.data(), M.data(), F.data(), nw, rates);
        for (auto& s : sigs) stepSignal(*s);
        if ((hopN & 7) == 0) scan();
        if ((hopN & 31) == 0) housekeeping();
    }

    /** μ: the noise's mean at bin b. ★ From the floor BESIDE it (±3–4 bins, outside a carrier's main lobe), averaged —
     *  its own floor is lifted a little by the signal, and one bin's floor alone is a noisy estimate. */
    float noiseAt(int b) const {
        const float own = F[(size_t)b];
        const float side = 0.25f * (F[(size_t)(b - 4)] + F[(size_t)(b - 3)] + F[(size_t)(b + 3)] + F[(size_t)(b + 4)]);
        return std::max(1e-30f, std::min(own, side) * kFloorBias);
    }
    bool nearSignal(int b, int within) const {
        for (auto& s : sigs) if (std::abs(s->bin - b) <= within) return true;
        return false;
    }
    void scan() {
        const int lo = kGuard, hi = nw - kGuard;
        // ★ The vector pre-test over every bin: long average over 1.6·(own floor·bias) — deliberately looser than the
        //   real test below (2.5·μ, ≈ 4 dB), because a carrier's own floor is lifted a little and μ is taken beside it.
        //   Only the few bins it passes are looked at one by one.
        const int nc = above(M.data() + lo, F.data() + lo, 1.3f * kFloorBias, hi - lo, cand.data(), (int)cand.size());
        for (int k = 0; k < nc; ++k) {
            const int b = cand[(size_t)k] + lo;
            const float m = M[(size_t)b];
            // ★ A local peak of the long average over ±2 bins: one carrier, one candidate (its main lobe merges).
            if (!(m >= M[(size_t)(b - 1)] && m > M[(size_t)(b + 1)] && m >= M[(size_t)(b - 2)] && m > M[(size_t)(b + 2)])) continue;
            if (m < 2.0f * noiseAt(b)) continue;
            if (nearSignal(b, 2)) continue;
            bool held = false;
            for (auto& h : hold) if (std::abs(h.bin - b) <= 1 && h.until > hopN) { held = true; break; }
            if (held) continue;
            if ((int)sigs.size() >= cfg.maxSignals) {
                // ★ Full: a clearly stronger newcomer takes the weakest TENTATIVE's place; confirmed signals stay.
                size_t weak = sigs.size(); float wm = 0;
                for (size_t i = 0; i < sigs.size(); ++i)
                    if (!sigs[i]->confirmed && (weak == sigs.size() || M[(size_t)sigs[i]->bin] < wm)) { weak = i; wm = M[(size_t)sigs[i]->bin]; }
                if (weak == sigs.size() || m < 2.0f * wm) continue;
                ++tentDropped; dropSig(weak, false);
            }
            auto s = std::make_unique<Sig>();
            s->id = nextId++; s->bin = b; s->born = hopN; s->lastMark = hopN;
            s->noise = noiseAt(b);
            s->firstMs = s->lastMs = now();
            for (int i = 0; i < kLanes; ++i) initLane(s->lane[i], kLaneSpec[i], 2.0f * m);
            sigs.push_back(std::move(s));
            sigLog(*sigs.back(), 'B');
        }
    }

    // ── one signal, one hop ──
    /** ★ V12 12-01 THE NEURAL DECODER'S VIEW, exported (VIBE_CW_PATCHDUMP=<file>, the scoring tools only — off: one cached
     *  pointer): every confirmed signal, every hop — UTC ms (i64), skimmer scope (i32), signal id (i32), RF Hz (f32), then 17 bytes: the bins
     *  bin−8 … bin+8 as round(40 · log10(P / (noise · ln 2))) clamped to int8 (cwgen.py's normalisation: the patch's median
     *  power, which is ln 2 × the noise mean the skimmer tracks). tools/cw-nn reads it to score a trained net on real IQ. */
    /** ★ The 17 bins around a signal as the neural reader sees them (and the patch dump writes them). */
    void patchRow(const Sig& s, int8_t v[17]) const {
        const float mu = noiseAt(s.bin) * 0.6931f;
        for (int k = -8; k <= 8; ++k) {
            const int b = std::max(0, std::min(nw - 1, s.bin + k));
            const float x = 40.0f * std::log10(std::max(P[(size_t)b], 1e-30f) / mu + 1e-3f);
            v[k + 8] = (int8_t)std::max(-128.0f, std::min(127.0f, std::round(x)));
        }
    }
    /** ★★ V12 12-02 THE NEURAL READER, one hop of a confirmed signal: its patch row into the stream; each word it finishes
     *  goes through the same de-glue and the same rules as the classical reader's (checkCall, reader 1). */
    std::vector<nn::Stream::Char> nnOut;
    void nnStep(Sig& s) {
        if (!s.nn) {
            if (nnActive >= cfg.nnMaxSignals) return;
            s.nn.reset(new nn::Stream(nnModel.get())); ++nnActive;
        }
        int8_t v[17]; patchRow(s, v);
        nnOut.clear();
        s.nn->push(v, nnOut);
        for (const auto& ch : nnOut) {
            if (ch.c != ' ') { if (s.nnWord.size() < 24) s.nnWord += ch.c; continue; }
            nnEndWord(s);
        }
    }
    /** ★ A report glued onto a MASTER.SCP call (the neural reader runs words together where the classical one splits them:
     *  "N1URNN", "K3LRENN") — split before the classical de-glue (which already splits 5NN / 599 / TEST / CQ / TU tails). */
    static std::vector<std::string> nnUnglue(const std::string& w) {
        CallBook& cb = CallBook::shared();
        if (cb.scp(w)) return { w };
        for (const char* g : { "5NN", "ENN", "599", "NN" }) {
            const size_t gl = std::strlen(g);
            if (w.size() > gl + 2 && w.compare(w.size() - gl, gl, g) == 0 && cb.scp(w.substr(0, w.size() - gl))) return { w.substr(0, w.size() - gl), g };
        }
        return { w };
    }
    void nnEndWord(Sig& s) {
        if (s.nnWord.empty()) return;
        const std::string w = s.nnWord; s.nnWord.clear();
        const float wc = s.nn ? s.nn->takeWordConf() : 1.0f;
        for (const auto& piece : nnUnglue(w))
            for (const auto& p : deglue(piece)) {
                s.nnWords.push_back(p); s.nnConf.push_back(wc);
                if (s.nnWords.size() > 8) { s.nnWords.erase(s.nnWords.begin()); s.nnConf.erase(s.nnConf.begin()); }
                static const bool wl = std::getenv("VIBE_CW_WORDLOG") != nullptr;
                if (wl) std::fprintf(stderr, "WN,%lld,%d,%.0f,%s\n", (long long)now(), s.id, rfNow(s), p.c_str());
                checkCall(s, 1);
            }
    }
    void patchDump(const Sig& s) {
        static FILE* f = [] { const char* e = std::getenv("VIBE_CW_PATCHDUMP"); return e ? std::fopen(e, "wb") : nullptr; }();
        if (!f || !s.confirmed) return;
        int8_t v[17]; patchRow(s, v);
        // ★ ONE fwrite per record (a server runs many skimmers on many threads; stdio locks per call, so whole records never
        //   interleave), and the skimmer's own scope in it (each numbers its signals from 1). v2 record: 37 bytes.
        unsigned char rec[37];
        const int64_t t = now(); const int32_t sc = (int32_t)bookScope, id = s.id;
        const double off = preciseOffset(s); const float rf = (float)(owner->rfOf ? owner->rfOf(s.id, off) : off);
        std::memcpy(rec, &t, 8); std::memcpy(rec + 8, &sc, 4); std::memcpy(rec + 12, &id, 4); std::memcpy(rec + 16, &rf, 4); std::memcpy(rec + 20, v, 17);
        std::fwrite(rec, 1, sizeof rec, f);
    }
    void stepSignal(Sig& s) {
        patchDump(s);
        if (nnModel && s.confirmed) nnStep(s);
        const float p = P[(size_t)s.bin];
        s.hist[s.hpos] = p;
        for (int k = 0; k < 4; ++k) s.probe[k][s.hpos] = P[(size_t)probeBin(s.bin, k)];
        s.hpos = (s.hpos + 1) % kHist; if (s.hfill < kHist) ++s.hfill;
        const float mu = noiseAt(s.bin);
        s.noise = mu;
        bool anyOn = false;
        for (int i = 0; i < kLanes; ++i) { stepLane(s, i, p, mu); anyOn |= s.lane[i].on; }
        if (anyOn) {
            if (s.overHold && !s.holdSince) s.holdSince = hopN;
            s.lastMark = hopN;
        } else if (s.confirmed && !s.overHold && hopN - s.lastMark == hopsFor(1.2)) beginHold(s);
        // ★★ A SHOWN SIGNAL THAT STARTS TO READ LIKE NOISE IS HELD TOO: when its station stops, what is left in the bin
        //    still "keys" (noise crosses the threshold now and then) and printed "E E T E E" for the 8 s it took to be
        //    dropped — on a real band every station left that tail. Held, it is shown only if it turns back into Morse.
        //    ★ Three E/T in a row starts it (text almost never has them; the moving mean took 5–8 characters).
        //    ★ …or the lane shown reading a speed outside its own range (noise in the 45 WPM lane reads "107 WPM").
        if (s.confirmed && !s.overHold && (s.bestLane().recentEpc < 2.0f || s.bestLane().etRun >= 3 || outOfRange(s.bestLane()))
            && atWordBoundary(s.bestLane())) beginHold(s);
        if (s.overHold && s.holdSince) {
            unsigned best = 0; for (const Lane& l : s.lane) best = std::max(best, l.overValid);
            if (best >= 10 || hopN - s.holdSince > hopsFor(4.0)) endHold(s);
        }
        if (s.pendingBest >= 0 && atWordBoundary(s.lane[s.best]) && atWordBoundary(s.lane[s.pendingBest])) {
            // ★ The readings both lanes still hold cover the same keying: the old lane's best is committed (shown), the
            //   new lane's dropped — so nothing is lost and nothing is shown twice.
#ifdef CW_DEBUG
            if (std::getenv("CW_HOLD")) std::fprintf(stderr, "HANDOVER t=%.1f %d -> %d\n", hopN * hopSec, s.best, s.pendingBest);
#endif
            if (s.confirmed) { finish(s, s.best); s.lane[s.pendingBest].rd.discard(); }
            s.best = s.pendingBest; s.pendingBest = -1;
        }
    }
    void stepLane(Sig& s, int li, float p, float mu) {
        Lane& l = s.lane[li];
        // ★ No `% l.L`: 32-bit ARMv7-A has no divide instruction, and a library divide per lane per hop was a visible
        //   share of the skimmer on the Pi 2 (decoder audit 2026-10-31). The same wrap.
        l.smSum += p - l.sm[l.smPos]; l.sm[l.smPos] = p; if (++l.smPos >= l.L) l.smPos = 0;
        const float e = std::max(0.0f, l.smSum / (float)l.L);
        l.eh[l.ehPos++] = e;   // ★★ 11-30 (uint8_t wraps at 256)
        // ★★ THE MARK LEVEL IS THE MARKS' MEAN, NOT THEIR PEAKS: while keyed it follows the envelope over ≈ 0.25 s (so QSB
        //    is followed, up and down, mark by mark); a mark clearly stronger than it lifts it at once (a new signal, a
        //    fade coming back); between overs it sinks toward the noise over ≈ 4 s. Tracking the PEAKS put the threshold
        //    high in the noise on the mark, and a dash split in two at +15 dB.
        if (l.on) l.markLvl += (float)(hopSec / 0.25) * (e - l.markLvl);
        else if (e > 1.5f * l.markLvl) l.markLvl += 0.3f * (e - l.markLvl);
        else {
            l.markLvl -= (l.markLvl - mu) * (float)(hopSec / 4.0);
            /* ★★ V12 11-30 A FADE, OR A WEAKER STATION AFTER A STRONG ONE (the forensic trace, WS9M on 14013.7 in the CQ WW
             *  recording: the keying dropped ~9 dB for 1.5 s, every mark still 15 dB over the noise — and the threshold, held up
             *  by the strong marks and sinking over 4 s, sat above all of them: every element lost). Below the threshold but
             *  clearly KEYED (more than VIBE_CW_FADE × the noise — noise alone never gets there; unset or 0 = off): the mark
             *  level comes down to these marks in ~0.3 s, not 4. The 4 s sink stays for noise (no "E E T" tails). */
            // ★ ON by default (scored on the contest recording: 5 × the noise, 0.08 s → 144 calls, 30 % of M9PSY's (was 25 %),
            //   no busts; 3 × / 4 × / 6 × and 0.15 / 0.05 s measured too). VIBE_CW_FADE=0 turns it off (the A/B).
            static const float kFade = [] { const char* v = std::getenv("VIBE_CW_FADE"); return v ? (float)std::atof(v) : 0.0f; }();
            static const float kFadeTau = [] { const char* v = std::getenv("VIBE_CW_FADETAU"); return v ? (float)std::atof(v) : 0.08f; }();
            if (kFade > 0 && e > kFade * mu && e < l.markLvl) l.markLvl -= (l.markLvl - e) * std::min(1.0f, (float)(hopSec / kFadeTau));
        }
        if (l.markLvl < mu) l.markLvl = mu;
        l.mu = mu;
        // ★★★ THE THRESHOLD IS HALF THE MARK'S OWN POWER above the noise (μ + (mark − μ)/2) — where a smoothed rectangular
        //     mark crosses at its TRUE length. A threshold at the dB midpoint sits far lower on a strong signal and reads
        //     every mark long and every gap short — which at 40 WPM eats the gaps entirely.
        // ★★ …and never below what the NOISE alone reaches at this lane's smoothing (≈ 3σ of an L-hop average, its hops
        //    half-overlapped): when a station stops, its mark level takes seconds to sink and the threshold with it — which
        //    used to print a tail of noise ("E E T E E") after every over.
        const float floorK = l.floorK;   // 1 + 3/√(max(1, L/2)), kept by initLane
        bool raw = false;
        // ★ (11-30 experiment knobs, the scoring tools only: VIBE_CW_THR = the threshold's share of the mark above the noise,
        //   VIBE_CW_GATE = the mark level a lane needs before it reads at all; unset = the defaults, 0.5 and 1.4)
        static const float kThr = [] { const char* e = std::getenv("VIBE_CW_THR"); return e ? (float)std::atof(e) : 0.5f; }();
        static const float kGate = [] { const char* e = std::getenv("VIBE_CW_GATE"); return e ? (float)std::atof(e) : 1.4f; }();
        if (l.markLvl > kGate * floorK * mu) {
            const float thr = std::max(mu + kThr * (l.markLvl - mu), floorK * mu);
            raw = l.on ? e > thr * 0.92f : e > thr * 1.08f;     // ★ hysteresis, ±0.35 dB — the debounce does the rest
        }
        // ★ V12 11-30 THE FORENSIC TRACE (VIBE_CW_TRACE=<RF Hz>, the scoring tools only — off, one cached double): every hop
        //   of every lane of the signal within ±40 Hz of that RF: its level, noise, mark level, the threshold and the decision
        {
            static const double kTrace = [] { const char* e = std::getenv("VIBE_CW_TRACE"); return e ? std::atof(e) : 0.0; }();
            if (kTrace > 0) {
                const double off = preciseOffset(s), rfh = owner->rfOf ? owner->rfOf(s.id, off) : off;
                if (std::fabs(rfh - kTrace) <= 40) {
                    const float thr = l.markLvl > 1.4f * l.floorK * mu ? std::max(mu + 0.5f * (l.markLvl - mu), l.floorK * mu) : -1.0f;
                    std::fprintf(stderr, "TR,%lld,%d,%d,%d,%.0f,%.4g,%.4g,%.4g,%.4g,%d,%d\n", (long long)now(), s.id, li, s.best, rfh, e, mu, l.markLvl, thr, raw ? 1 : 0, l.on ? 1 : 0);
                }
            }
        }
        if (l.on) { l.onSum += e / mu; ++l.onN; } else { l.offSum += e / mu; ++l.offN; }
        if (l.onN + l.offN > 6000) { l.onSum *= 0.5; l.offSum *= 0.5; l.onN /= 2; l.offN /= 2; }   // ★ a ~30 s memory
        // ★ Debounce: a run shorter than ≈ a third of the lane's dot is absorbed into the one around it.
        if (raw == l.on) { l.run += l.pend + 1; l.pend = 0; }
        else if (++l.pend >= l.minRun) {
            if (l.on) onMark(s, li, l.run); else onGap(s, li, l.run);
            l.on = raw; l.run = l.pend; l.pend = 0;
        }
        if (!l.on) {
            // ★ A held over-start ends at its first word gap (or a pause): decode it with the speed it showed.
            //   ★ Not at the first long-looking gap with a handful of marks: at the OLD speed's word split, a slower
            //     operator's character gap already looks like a word — six marks first, or a real pause.
            if (l.buffering && !l.ov.empty() && ((l.run > l.wordSplit && countMarks(l.ov) >= 6) || l.run > (int)hopsFor(1.2)))
                flushOver(s, li);
            // ★★ V12 11-30 A FAINT ELEMENT INSIDE THE GAP (the contest replay: most misreadings lost ONE dit or dah under
            //    QRM — a dit lost between two others makes 1+1+1 units of gap, a letter gap's length, and the character
            //    splits). Just before this gap is taken for a letter gap: is there a mark of dit (or dah) length in it,
            //    below the threshold but clearly above the gap's own flanks? Then it was an element — put it back.
            if (l.as.nel > 0 && l.run > l.charSplit && !l.buffering && s.confirmed && faintElement(s, li)) { /* the gap continues after it */ }
            // ★ Characters and word spaces are decided WHILE the gap runs, so text arrives without waiting for a mark.
            if (l.as.nel > 0 && l.run > l.charSplit) endChar(s, li, (float)l.run);
            if (l.wordOpen && l.run > l.wordSplit) endWord(s, li);
            // ★ The reader commits at a gap no reading could take for anything but a word end (or a pause).
            if (s.confirmed && !l.rd.idle() && (float)l.run > readerFlushLen(l)) { l.rd.flush(); drain(s, li); }
        }
    }
    /** ★★ 11-30 the faint-element search (VIBE_CW_BUMP = the level, as a share of the mark above the noise, a faint element
     *  must reach; unset or 0 = off). Looks back over the running gap for a window of dot (or dash) length whose mean is at
     *  least that share, with flanks of ≥ 0.6 dot either side that stay low. Found: the gap before it, the element, and the
     *  gap continues from after it. Only while a character is open. A few dozen float adds, on a letter-gap-length gap. */
    bool faintElement(Sig& s, int li) {
        static const float kBump = [] { const char* e = std::getenv("VIBE_CW_BUMP"); return e ? (float)std::atof(e) : 0.0f; }();
        if (!(kBump > 0)) return false;
        Lane& l = s.lane[li];
        const int g = l.run;
        if (g < 3 || g > 255) return false;
        const float span = l.markLvl - l.mu;
        if (!(span > 0)) return false;
        const int dot = std::max(1, (int)std::lround(l.cDot)), dash = std::max(dot + 1, (int)std::lround(l.cDash));
        const int flank = std::max(1, (int)std::lround(0.6f * l.cDot));
        auto at = [&](int k) { return (l.eh[(uint8_t)(l.ehPos - g + k)] - l.mu) / span; };   // k = 0 … g-1, the gap's hops
        float best = 0; int bStart = -1, bLen = 0;
        for (int w : { dot, dash }) {
            if (flank + w + flank > g) continue;
            for (int a = flank; a + w + flank <= g; ++a) {
                float m = 0; for (int k = 0; k < w; ++k) m += at(a + k); m /= (float)w;
                float fl = 0; for (int k = a - flank; k < a; ++k) fl += at(k); for (int k = a + w; k < a + w + flank; ++k) fl += at(k); fl /= (float)(2 * flank);
                const float score = m - fl;
                if (m >= kBump && fl < 0.5f * m && score > best) { best = score; bStart = a; bLen = w; }
            }
        }
        if (bStart < 0) return false;
        const int left = bStart, right = g - bStart - bLen;
        // the gap before it (inside the character), the element, then the gap carries on from after it
        l.as.innerGap((float)left); readerGap(s, li, (float)left); gapElement(l, (float)left);
        markElement(s, li, (float)bLen);
        l.run = right;
        return true;
    }
    static float margin(float len, float split, float spread) {
        // 0 at the split, 1 at a cluster centre — how sure the classification was
        return std::min(1.0f, std::fabs(std::log(std::max(len, 0.5f) / split)) / std::max(0.2f, spread));
    }
    static void twoMeans(const float* v, int n, float& lo, float& hi, int& nLo, int& nHi, float* rms = nullptr) {
        lo = 1e9f; hi = -1e9f;
        for (int i = 0; i < n; ++i) { lo = std::min(lo, v[i]); hi = std::max(hi, v[i]); }
        nLo = nHi = 0;
        for (int it = 0; it < 8; ++it) {
            const float t = 0.5f * (lo + hi);
            float sl = 0, sh = 0; nLo = nHi = 0;
            for (int i = 0; i < n; ++i) { if (v[i] < t) { sl += v[i]; ++nLo; } else { sh += v[i]; ++nHi; } }
            const float nl = nLo ? sl / nLo : lo, nh = nHi ? sh / nHi : hi;
            if (nl == lo && nh == hi) break;
            lo = nl; hi = nh;
        }
        if (rms) {
            const float t = 0.5f * (lo + hi); double q = 0;
            for (int i = 0; i < n; ++i) { const float d = v[i] - (v[i] < t ? lo : hi); q += d * d; }
            *rms = n ? (float)std::sqrt(q / n) : 1.f;
        }
    }
    /** Three clusters of log gap length, started at 1, 3 and 7 units (or at `init`, the live centres). Returns the
     *  clusters' squared spread (log units), so two starts can be compared. */
    static float threeMeans(const float* v, int n, float logUnit, float c[3], int cnt[3], const float* init = nullptr) {
        c[0] = logUnit; c[1] = logUnit + std::log(3.0f); c[2] = logUnit + std::log(7.0f);
        if (init) { c[0] = init[0]; c[1] = init[1]; c[2] = init[2]; }
        for (int it = 0; it < 8; ++it) {
            float sum[3] = { 0, 0, 0 }; cnt[0] = cnt[1] = cnt[2] = 0;
            const float t01 = 0.5f * (c[0] + c[1]), t12 = 0.5f * (c[1] + c[2]);
            for (int i = 0; i < n; ++i) { const int k = v[i] < t01 ? 0 : v[i] < t12 ? 1 : 2; sum[k] += v[i]; ++cnt[k]; }
            bool moved = false;
            for (int k = 0; k < 3; ++k) if (cnt[k]) { const float nc = sum[k] / cnt[k]; moved |= nc != c[k]; c[k] = nc; }
            if (!moved) break;
        }
        const float t01 = 0.5f * (c[0] + c[1]), t12 = 0.5f * (c[1] + c[2]);
        float q = 0;
        for (int i = 0; i < n; ++i) { const float d = v[i] - c[v[i] < t01 ? 0 : v[i] < t12 ? 1 : 2]; q += d * d; }
        return q;
    }
    /** ★★★ THE GAP CLUSTERS, FROM TWO STARTS: the live centres, and 1 / 3 / 7 of the MARKS' dot. Started only from the
     *  live centres, a wrong start is a trap that holds — a lane that once took its element gaps for character gaps
     *  (seeded from a debounce sliver and a pause fragment) printed every element as a letter for the rest of the QSO
     *  ("G4ABC" → "TTE EIET"). The dot comes from the marks, which the gaps cannot corrupt. The live result is kept
     *  unless it is IMPOSSIBLE — an element-gap centre outside 0.4–2.2 dots, or a character-gap centre under 1.7 dots
     *  (a 30 % heavy fist still leaves 2.1) — or the dot-anchored one is clearly tighter. (Tightness alone cannot judge
     *  them: k-means always prefers using all three clusters, so splitting the element gaps in two "wins".) Only gaps the keying could have made are used: none shorter than a third of a dot (a
     *  sliver the debounce let through) and none past the cap (a pause, or a fragment of one cut by a noise blip). */
    float gapClusters(const Lane& l, float cap, const float* live, float c[3], int k[3]) const {
        float v[kGapRing]; int n = 0;
        const float lo = std::log(0.35f * l.cDot), hi = std::log(cap);
        for (int i = 0; i < std::min(l.nGaps, kGapRing); ++i) if (l.gaps[i] >= lo && l.gaps[i] < hi) v[n++] = l.gaps[i];
        if (n < 6) { k[0] = k[1] = k[2] = 0; return -1; }
        float ca[3]; int ka[3];
        const float qa = threeMeans(v, n, std::log(l.cDot), ca, ka);
        if (!live) { std::memcpy(c, ca, sizeof ca); std::memcpy(k, ka, sizeof ka); return qa; }
        const float ql = threeMeans(v, n, 0, c, k, live);
        const float d = std::log(l.cDot);
        auto bad = [&](const float* cc, const int* kk) {
            return (kk[0] && (cc[0] < d + std::log(0.4f) || cc[0] > d + std::log(2.2f))) || (kk[1] && cc[1] < d + std::log(1.7f));
        };
        const bool impossible = bad(c, k), anchoredBad = bad(ca, ka);
        // ★ Both impossible (the element gaps split in two either way): no update — splits() holds the centres apart.
        if (impossible && anchoredBad) { k[0] = k[1] = k[2] = 0; return ql; }
        // ★ A tie keeps the live centres (they carry Farnsworth and a fist's own spacing, which a 1:3:7 start can miss)
        if (impossible || (qa < 0.8f * ql && !anchoredBad)) { std::memcpy(c, ca, sizeof ca); std::memcpy(k, ka, sizeof ka); return qa; }
        return ql;
    }
    /** ★ The ring's statistics (what morseLike and laneScore judge), and the live centres' first values from them. */
    void retime(Lane& l) {
        if (l.nMarks >= 4) {
            float lo, hi; int nl, nh;
            twoMeans(l.marks, std::min(l.nMarks, kRing), lo, hi, nl, nh, &l.markSpread);
            const float ratio = std::exp(hi - lo);
            // ★ Noise thresholded at its median clusters too — at about 2.3:1. Morse is 2.5–4:1, more as measured.
            l.markSep = nl > 0 && nh > 0 && ratio >= 2.4f && ratio <= 6.0f && l.markSpread <= 0.45f;
            if (l.markSep) { l.dotC = std::exp(lo); l.dashC = std::exp(hi); }
            if (!l.seedM && l.markSep && l.nMarks >= 6) { l.cDot = l.dotC; l.cDash = l.dashC; l.seedM = true; }
        }
        if (l.nGaps >= 4) {
            float a, b; int na, nb; twoMeans(l.gaps, std::min(l.nGaps, kGapRing), a, b, na, nb);
            l.gapRatio = std::exp(b - a);
        }
        if (!l.seedG && l.seedM && l.nGaps >= 10) {
            float c[3]; int n[3];
            if (gapClusters(l, 40.0f * l.cDot, nullptr, c, n) < 0) { splits(l); return; }
            if (n[0]) l.cG1 = std::exp(c[0]);
            // ★ Text has more character gaps than word gaps. A "character" cluster left EMPTY is the character gaps
            //   stretched into the word one (Farnsworth: 25 WPM letters with 12 WPM spacing leaves 11-dot character gaps).
            //   ★ Empty, not merely outnumbered: one stray pause fragment outnumbering one character gap is not Farnsworth.
            if (n[1] == 0 && n[2] > 0) { l.cG3 = std::exp(c[2]); l.cG7 = 2.33f * l.cG3; }
            else {
                if (n[1]) l.cG3 = std::exp(c[1]);
                l.cG7 = n[2] ? std::exp(c[2]) : std::max(2.33f * l.cG3, 6.0f * l.cG1);
            }
            l.seedG = true;
        }
        splits(l);
    }
    /** ★ The decisions from the live centres: each split the geometric mean of its two neighbours (so a 4:1 fist and a
     *  2.5:1 fist are each split between their OWN dot and dash), the centres kept in order. */
    void splits(Lane& l) {
        const double hz = 1.0 / hopSec;
        const float dMin = (float)(1.2 / 70.0 * hz) * 0.7f, dMax = (float)(1.2 / 4.0 * hz) * 1.5f;
        l.cDot = std::max(dMin, std::min(dMax, l.cDot));
        l.cDash = std::max(1.8f * l.cDot, std::min(6.0f * l.cDot, l.cDash));
        l.cG1 = std::max(0.4f * l.cDot, std::min(2.5f * l.cDot, l.cG1));
        l.cG3 = std::max(std::max(1.6f * l.cG1, 1.7f * l.cDot), std::min(12.0f * l.cDot, l.cG3));
        // ★ A word gap is at least twice a character gap (7:3 by the book; Farnsworth stretches both alike) — without this
        //   floor, character gaps read as word gaps taught the word centre to be one, and every letter became a word.
        // ★★ …and at most 3.5 times one. The book says 7:3 and Farnsworth stretches both alike; a centre far above that
        //    has been pulled by pieces of the pauses between overs (a noise blip cuts a 1.5 s pause into word-sized parts),
        //    and its split then swallows every real word gap ("CQCQDEG4ABC"). An operator who pauses longer between words
        //    is still read: the split is only ≈ 1.9 character gaps.
        l.cG7 = std::max(2.0f * l.cG3, std::min(std::min(30.0f * l.cDot, 3.5f * l.cG3), l.cG7));
        l.markSplit = std::sqrt(l.cDot * l.cDash);
        l.charSplit = std::sqrt(l.cG1 * l.cG3);
        l.wordSplit = std::sqrt(l.cG3 * l.cG7);
        // ★★ THE UNIT (the speed shown, and the lane's range): the mean of the dot and the element gap — a threshold that
        //    ends a mark early starts its gap early by the same time, and a heavy or light fist moves them oppositely,
        //    so the mean is the sender's own unit whatever either does alone.
        l.unit = 0.5f * (l.cDot + l.cG1);
    }
    /** One element's step toward its centre, clipped to 30 % of the centre (× the rate) — at most 6 % a time. */
    static void follow(float& c, float len, float a) { c += a * std::max(-0.3f * c, std::min(0.3f * c, len - c)); }
    /** ★★★ HOW FAST THE CENTRES MOVE, BY HOW STEADY THE FIST IS. A keyer's elements (spread ≈ 0.05) are each a true
     *  sample of its speed, so the centres can chase them; a straight key at ±30 % puts one element in ten across the
     *  split, and every misread one drags its class the wrong way — followed at full rate, the centres wandered ±30 %
     *  over an over and doubled the errors the fist itself causes (cw_bench fists: the timing floor beside the CER).
     *  So the steps — and the re-centrings — shrink as the marks' spread grows, to a quarter at ±30 %. A real change
     *  of speed is still followed: the marks' re-centring and an over's re-sync see it in a dozen elements. */
    static float steady(const Lane& l) { return std::max(0.25f, std::min(1.0f, 0.10f / std::max(1e-3f, l.markSpread))); }
    static void blend(float& c, float target, float w) { c = std::exp(std::log(c) + w * (std::log(target) - std::log(c))); }
    void logRun(const Sig& s, Lane& l, int len, bool mark) {
        if (s.confirmed || l.runs.size() >= kRunLog) return;
        l.runs.push_back({ (uint16_t)std::min(len, 65535), mark });
    }
    void onMark(Sig& s, int li, int len) {
        Lane& l = s.lane[li];
        if (len <= 0) return;
        logRun(s, l, len, true);
        const float L = (float)len;
        l.marks[l.mPos] = std::log(L); l.mPos = (l.mPos + 1) % kRing; ++l.nMarks;
        retime(l);
        if (l.buffering) { l.ov.push_back({ (uint16_t)std::min(len, 65535), true }); if (countMarks(l.ov) >= 10) flushOver(s, li); return; }
        if (s.confirmed && mergedMark(s, li, len)) return;   // ★★ 11-30 two elements run together, split again
        markElement(s, li, L);
    }
    /** ★★ 11-30 TWO ELEMENTS RUN TOGETHER (VIBE_CW_SPLIT = how far the level must dip, as a share of the mark above the
     *  noise, for a split; unset or 0 = off). A mark too long for a dash (> 1.25 × the dash centre) whose level DIPS at a
     *  point where an element gap would sit — one dot or one dash from either end — is two elements and a gap: the gap
     *  filled in under QRM or the smoothing (W read as M, A as T). The ring holds the last 256 hops; `len` hops of mark
     *  ended `pend` hops ago. */
    bool mergedMark(Sig& s, int li, int len) {
        static const float kSplit = [] { const char* e = std::getenv("VIBE_CW_SPLIT"); return e ? (float)std::atof(e) : 0.0f; }();
        if (!(kSplit > 0)) return false;
        Lane& l = s.lane[li];
        if (!l.seedM || (float)len < 1.25f * l.cDash || (float)len > 2.6f * l.cDash) return false;
        const int back = len + l.pend;
        if (back > 255) return false;
        const float span = l.markLvl - l.mu;
        if (!(span > 0)) return false;
        auto at = [&](int k) { return (l.eh[(uint8_t)(l.ehPos - back + k)] - l.mu) / span; };   // k = 0 … len-1
        const int dot = std::max(1, (int)std::lround(l.cDot)), dash = std::max(dot + 1, (int)std::lround(l.cDash));
        const int gw = std::max(1, (int)std::lround(l.cG1));
        float bestDip = 1e9f; int bAt = -1;
        for (int first : { dot, dash, len - dot - gw, len - dash - gw }) {
            if (first < 1 || first + gw >= len) continue;
            float m = 0; for (int k = first; k < first + gw; ++k) m += at(k); m /= (float)gw;
            if (m < bestDip) { bestDip = m; bAt = first; }
        }
        if (bAt < 0 || bestDip > kSplit) return false;
        markElement(s, li, (float)bAt);
        if (l.as.nel > 0) l.as.innerGap((float)gw);
        readerGap(s, li, (float)gw); gapElement(l, (float)gw);
        markElement(s, li, (float)(len - bAt - gw));
        return true;
    }
    void markElement(Sig& s, int li, float L) {
        Lane& l = s.lane[li];
        // ★ The reader first, with the timing as it stood BEFORE this mark moves it (as the hard split below)
        if (s.confirmed) { l.rd.mark(pDashOf(l, L)); if (L > 2.5f * l.cDash) l.rd.spoil(); }
        const bool dash = L > l.markSplit;
        const float spread = 0.5f * std::log(l.cDash / l.cDot);
        l.as.conf = std::min(l.as.conf, margin(L, l.markSplit, spread));
        // ★ A mark far longer than a dash is not Morse (a carrier, a tune-up): the character is spoilt.
        if (L > 2.5f * l.cDash) l.as.overflow = true;
        else if (l.seedM) {
            // ★★ A SPEED CHANGE MOVES EVERYTHING: the gaps are scaled by half the mark's own move (√f), so an operator
            //    speeding up has their spacing followed at once — not only after each gap has been misread once. (The
            //    gaps' own steps still set their RATIOS: Farnsworth, long character gaps, a fist's own spacing.)
            float& c = dash ? l.cDash : l.cDot;
            const float before = c;
            follow(c, L, 0.2f * steady(l));
            // ★ …and the marks re-centred every 8 the same way (two-means over the last 24, from the live centres).
            if (++l.markTick % 8 == 0 && l.nMarks >= 12) {
                const int n = std::min(l.nMarks, kRing);
                float lo = std::log(l.cDot), hi = std::log(l.cDash);
                for (int it = 0; it < 6; ++it) {
                    const float t = 0.5f * (lo + hi); float sl = 0, sh = 0; int nl = 0, nh = 0;
                    for (int i = 0; i < n; ++i) { if (l.marks[i] < t) { sl += l.marks[i]; ++nl; } else { sh += l.marks[i]; ++nh; } }
                    if (nl) lo = sl / nl;
                    if (nh) hi = sh / nh;
                }
                if (hi - lo > std::log(1.8f)) { const float w = 0.3f + 0.7f * steady(l); blend(l.cDot, std::exp(lo), w); blend(l.cDash, std::exp(hi), w); }
            }
            const float f = std::sqrt(c / before);
            l.cG1 *= f; l.cG3 *= f; l.cG7 *= f;
            splits(l);
        }
        l.as.element(dash, L);
    }
    void onGap(Sig& s, int li, int len) {
        Lane& l = s.lane[li];
        if (len <= 0) return;
        logRun(s, l, len, false);
        const float L = (float)len;
        // ★ Long pauses (between overs) would drag the gap clusters away from the keying; only gaps up to 30 units count (Farnsworth word gaps reach 27).
        if (L >= 0.35f * l.cDot && (l.seedG ? L < 1.5f * l.cG7 : L < 30.0f * l.unit)) { l.gaps[l.gPos] = std::log(L); l.gPos = (l.gPos + 1) % kGapRing; ++l.nGaps; }
        if (l.buffering) { l.ov.push_back({ (uint16_t)std::min(len, 65535), false }); return; }
        if (l.as.nel > 0) l.as.innerGap(L);   // ★ the character is still open: this was a gap inside it
        readerGap(s, li, L);
        gapElement(l, L);
        // ★ A PAUSE — the end of an over: what follows may be another speed (a reply, a different fist). Hold it.
        if (l.seedM && L > std::max(2.5f * l.cG7, (float)(1.2 / hopSec))) { l.buffering = true; l.ov.clear(); }
        // the character itself ended inside stepLane (the gap passed charSplit while running)
    }
    void gapElement(Lane& l, float L) {
        if (!l.seedG) return;
        // ★★ RE-CENTRED FROM THE RECENT GAPS every 8: three-means over the last 40, started at the live centres — so a
        //    centre a run of misread gaps has dragged (a long character gap read as a word, a word as a pause) is put back
        //    where the sender's gaps really are. Between re-centrings each gap nudges its own class (below).
        if (++l.gapTick % 8 == 0 && l.nGaps >= 12) {
            float init[3] = { std::log(l.cG1), std::log(l.cG3), std::log(l.cG7) }, c[3]; int k[3];
            gapClusters(l, 1.5f * l.cG7, init, c, k);
            const float w = 0.3f + 0.7f * steady(l);
            if (k[0] >= 2) blend(l.cG1, std::exp(c[0]), w);
            // ★ The middle cluster EMPTY and the top one not: those are the character gaps (long, or Farnsworth) and the
            //   word gaps are beyond the cap — make room for them, and the next re-centring sees all three.
            if (k[1] == 0 && k[2] >= 3) { l.cG3 = std::exp(c[2]); l.cG7 = std::max(l.cG7, 2.33f * l.cG3); k[2] = 0; }
            if (k[1] >= 2) blend(l.cG3, std::exp(c[1]), w);
            // ★ The word centre only from three or more word gaps — fewer, and a run of long character gaps could take it
            //   over. Left stale, though, it lets word gaps join the character cluster and drag it up.
            if (k[2] >= 3) blend(l.cG7, std::exp(c[2]), w);
            readerCentres(l);
        }
        const float r = steady(l);
        if (L < l.charSplit) follow(l.cG1, L, 0.2f * r);
        else if (L < l.wordSplit) follow(l.cG3, L, 0.15f * r);
        else if (L > 1.8f * l.cG3 && L < 2.0f * l.cG7) follow(l.cG7, L, 0.1f * r);   // ★ never pulled down by a long character gap
        splits(l);
    }
    static int countMarks(const std::vector<Run>& v) { int n = 0; for (auto& r : v) n += r.mark; return n; }
    /** ★★ Decode a held over-start: its marks say its speed (two clusters → the new dot and dash; the gaps scale with
     *  them), then every held run is decoded with it, exactly as live. */
    void flushOver(Sig& s, int li) {
        Lane& l = s.lane[li];
        l.buffering = false;
        std::vector<Run> ov; ov.swap(l.ov);
        float v[64]; int n = 0;
        for (auto& r : ov) if (r.mark && n < 64) v[n++] = std::log((float)r.len);
        if (n >= 4) {
            float lo, hi; int nl, nh, dummy; float rms; (void)dummy;
            twoMeans(v, n, lo, hi, nl, nh, &rms);
            const float ratio = std::exp(hi - lo);
            if (nl > 0 && nh > 0 && ratio >= 2.2f && ratio <= 6.0f && rms <= 0.4f) {
                const float k = std::exp(lo) / l.cDot;
                // ★ A real change of speed — not this fist's ordinary scatter: beyond ±15 %, and beyond what ten marks of
                //   THIS spread could show by chance (a ±30 % straight key's over-start reads ±12 % from its own jitter).
                const float need = std::max(0.15f, 2.5f * rms / std::sqrt((float)std::max(1, std::min(nl, nh))));
                if (std::fabs(std::log(k)) > need) {
                    l.cDot = std::exp(lo); l.cDash = std::exp(hi);
                    l.cG1 *= k; l.cG3 *= k; l.cG7 *= k;
                    // ★ …and the history with it, or the next re-centring would drag the centres back to the last over's speed
                    //   — the OLDER entries only: this over's own marks and gaps are already in the rings at their true length.
                    const float lk = std::log(k);
                    int ovGaps = 0; for (auto& r : ov) ovGaps += !r.mark;
                    for (int i = 0, m = std::min(l.nGaps, kGapRing), keep = std::min(ovGaps, m); i < m - keep; ++i)
                        l.gaps[((l.gPos - keep - 1 - i) % kGapRing + kGapRing) % kGapRing] += lk;
                    for (int i = 0, m = std::min(l.nMarks, kRing), keep = std::min(n, m); i < m - keep; ++i)
                        l.marks[((l.mPos - keep - 1 - i) % kRing + kRing) % kRing] += lk;
                    splits(l);
                }
            }
        }
        for (const Run& r : ov) {
            if (r.mark) { markElement(s, li, (float)r.len); continue; }
            const float L = (float)r.len;
            if (l.as.nel > 0 && L > l.charSplit) endChar(s, li, L);
            if (l.wordOpen && L > l.wordSplit) endWord(s, li);
            if (l.as.nel > 0) l.as.innerGap(L);
            readerGap(s, li, L);
            gapElement(l, L);
        }
    }
    void endChar(Sig& s, int li, float gapLen) {
        Lane& l = s.lane[li];
        const float c = std::min(l.as.conf, margin(gapLen, l.charSplit, 0.5f));
        const int nel = l.as.nel;
        const char* t = l.as.take();
        ++l.chars; ++l.overChars;
        // ★★ QUALITY = how many characters are real codes (a running mean over the first 16, then a moving one) × how
        //    tight the timing is (the marks' spread about their dot and dash: a keyer ≈ 0.05, a good fist 0.15–0.25, noise
        //    ≥ 0.35). High / medium / low / poor at 0.75 / 0.5 / 0.3.
        (void)c;
        l.validRate += (l.chars <= 16 ? 1.0f / (float)l.chars : 0.06f) * ((t ? 1.0f : 0.0f) - l.validRate);
        const float tight = std::max(0.4f, std::min(1.0f, 1.0f - (l.markSpread - 0.12f) * 1.5f));
        l.quality = l.validRate * tight;
        if (!t) return;
        lmNote(l, symbolOf(t));
        ++l.valid; l.elems += (unsigned)nel;
        ++l.overValid; l.overElems += (unsigned)nel;
        l.recentEpc += 0.1f * ((float)nel - l.recentEpc);
        l.etRun = nel == 1 ? l.etRun + 1 : 0;
        if (li == s.best) s.lastMs = now();
        l.wordOpen = true;
        // ★ This character's own speed: its marks and inner gaps over its PARIS units (a dash 3, a gap 1). Single-element
        //   characters say little (one mark's threshold error is the whole of it), so only two elements or more.
        if (nel >= 2 && l.as.lastDur > 0 && l.as.lastUnits > 0) {
            l.spd[l.spdPos] = l.as.lastDur / (float)l.as.lastUnits; l.spdPos = (l.spdPos + 1) % 32; if (l.nSpd < 32) ++l.nSpd;
        }
        // ★★ The text itself comes from the READER (drain) — the hard decision here is the statistics' only.
    }
    void endWord(Sig& s, int li) {
        Lane& l = s.lane[li];
        if (l.wordOpen) lmNote(l, 0);
        l.wordOpen = false;
    }
    /** One symbol of the lane's hard reading into its model fit (lmAvg). */
    static void lmNote(Lane& l, int sym) {
        if (sym < 0) return;
        const float c = lmCost(l.lmCtx, sym);
        l.lmCtx = pushCtx(l.lmCtx, sym);
        if (l.lmN < 1000) ++l.lmN;
        l.lmAvg += std::max(0.1f, 1.0f / (float)l.lmN) * (c - l.lmAvg);   // ★ ≈ the last ten symbols: the reading NOW, not its first guesses
    }
    /** ★★ The reader's committed text → the lane's text (emit: shown, held, or kept) and its words (spots). */
    void drain(Sig& s, int li) {
        Lane& l = s.lane[li];
        if (l.rd.out.empty()) return;
        const std::string t = l.rd.take();
        emit(s, li, t.c_str());
        for (char c : t) {
            if (c != ' ') { if (l.word.size() < 24) l.word += c; continue; }
            if (l.word.empty()) continue;
            const std::vector<std::string> pieces = deglue(l.word);   // ★★ 12-01 "OE8CWGDER3ZBI" → OE8CWG DE R3ZBI
            l.word.clear();
            for (size_t pi = 0; pi < pieces.size(); ++pi) {
            l.words.push_back(pieces[pi]);
            if (l.words.size() > 8) l.words.erase(l.words.begin());
            {   // ★ 12-01 WORD LOG (VIBE_CW_WORDLOG=1, the scoring tools only): every word every lane reads
                static const bool wl = std::getenv("VIBE_CW_WORDLOG") != nullptr;
                if (wl) std::fprintf(stderr, "W,%lld,%d,%d,%.0f,%d,%d,%s\n", (long long)now(), s.id, li, rfNow(s), li == s.best ? 1 : 0, s.confirmed ? 1 : 0, l.words.back().c_str());
            }
            if (s.overHold) l.overWords.push_back(l.words.back());
            else if (li == s.best) checkCall(s);
            else {
                std::string call, how;
                if (identify(l.words, call, how)) {
                    s.laneRaw[li] = call; s.laneRawHop[li] = hopN;
                    // ★★ 11-30 this lane read what the best lane read moments ago: one more copy for it (once a word)
                    if (CallBookRules::fresh() && cfg.callBook && call == s.bestRaw && !s.agreeCredited && hopN - s.bestRawHop <= hopsFor(3.0)
                        && CallBook::shared().scp(call)) {   // ★ SCP calls only: lanes share the audio and repeat each other's misreadings
                        s.agreeCredited = true; s.agreeRecount = true; checkCall(s); s.agreeRecount = false;
                    }
                }
                if (laneLog_() && !call.empty()) {
                    const double off = preciseOffset(s);
                    const double r = owner->rfOf ? owner->rfOf(s.id, off) : off;
                    std::fprintf(stderr, "LN,%lld,%s,%.0f,%d,%d,%s\n", (long long)now(), call.c_str(), r, li, s.best, how.c_str());
                }
            }
            }   // ★ each piece of a de-glued word
        }
    }
    /** The reader's last word out (the signal is going): its letter and word end, and everything committed. */
    void finish(Sig& s, int li) {
        Lane& l = s.lane[li];
        if (l.wordOpen) endWord(s, li);
        if (s.confirmed && !l.rd.idle()) { l.rd.flush(); drain(s, li); }
    }
    // ── the reader's timing: soft decisions from the station's own centres and spread ──
    /** P(this mark is a dash): two log-normal classes at the live dot and dash, the fist's own spread. */
    static float pDashOf(const Lane& l, float L) {
        const float x = std::log(std::max(L, 0.5f)), ld = std::log(l.cDot), lh = std::log(l.cDash);
        if (x <= ld) return 0.0f;
        if (x >= lh) return 1.0f;
        const float sg = std::max(0.10f, std::min(0.35f, l.markSpread));
        const float a = (x - ld) / sg, b = (x - lh) / sg;
        const float z = 0.5f * (a * a - b * b) + std::log(0.45f / 0.55f);
        return 1.0f / (1.0f + std::exp(-z));
    }
    /** P(element gap), P(letter gap), P(word gap) for a gap of L hops. */
    static void gapProbs(const Lane& l, float L, float& pE, float& pC, float& pW) {
        const float x = std::log(std::max(L, 0.5f));
        const float g1 = l.cG1, g3 = l.rOwn ? l.rG3 * l.unit : l.cG3, g7 = l.rOwn ? l.rG7 * l.unit : l.cG7;
        const float s1 = l.rSe, s3 = l.rOwn ? l.rS3 : 0.18f, s7 = l.rOwn ? l.rS7 : 0.25f;
        auto ll = [&](float c, float sg) { const float d = (x - std::log(c)) / sg; return -0.5f * d * d - std::log(sg); };
        float le = ll(g1, s1) + std::log(0.6f), lc = ll(g3, s3) + std::log(0.3f), lw = ll(g7, s7) + std::log(0.1f);
        // ★ Monotone at the ends: past the word centre a gap is a word gap, below the element centre an element gap —
        //   whatever the classes' spreads would say far out in their tails.
        if (x >= std::log(g7)) { lw = std::max(lw, std::max(le, lc) + 6.0f); }
        else if (x >= std::log(g3)) { le = std::min(le, lc - 6.0f); }
        if (x <= std::log(g1)) { le = std::max(le, std::max(lc, lw) + 6.0f); }
        else if (x <= std::log(g3)) { lw = std::min(lw, lc - 6.0f); }
        const float m = std::max(le, std::max(lc, lw));
        pE = std::exp(le - m); pC = std::exp(lc - m); pW = std::exp(lw - m);
    }
    /** Past this, every reading agrees the word has ended: the reader commits without waiting for the next mark. */
    float readerFlushLen(const Lane& l) const {
        const float g3 = l.rOwn ? l.rG3 * l.unit : l.cG3, g7 = l.rOwn ? l.rG7 * l.unit : l.cG7;
        return std::min((float)hopsFor(1.1), std::max(1.6f * g7, 2.4f * g3));
    }
    void readerGap(Sig& s, int li, float L) {
        Lane& l = s.lane[li];
        // ★ Every gap that could end a letter or a word, in the station's own units as they stood — so the centres below
        //   follow a fist that speeds up or slows down (a raw ring mixes the speeds, and a ramp's slow start read its
        //   letter gaps as words: "G 4ABC").
        if (L > l.charSplit && L < 1.5f * l.cG7) { l.rg[l.rgPos] = std::log(L / l.unit); l.rgPos = (l.rgPos + 1) % kGapRing; ++l.nRg; }
        if (!s.confirmed) return;
        float pE, pC, pW; gapProbs(l, L, pE, pC, pW);
        l.rd.gap(pE, pC, pW);
        drain(s, li);
    }
    /** ★★ THE READER'S OWN LETTER AND WORD CENTRES: two clusters of the recent gaps longer than an element gap. Where the
     *  two are clearly apart (an ordinary fist: words ≈ 2.3 × letters) their own spreads make the decision sharp; where
     *  they are barely apart (G4TPJ: word gaps ≈ 1.2 × letter gaps — no timing can tell them) the spreads are WIDENED, so
     *  the timing only leans and the model decides where the words end. */
    void readerCentres(Lane& l) const {
        float v[kGapRing]; int n = 0;
        float se = 0; int ne = 0;
        const float lo = std::log(l.charSplit), le = std::log(l.cG1), lmin = std::log(0.35f * l.cDot);
        for (int i = 0; i < std::min(l.nGaps, kGapRing); ++i) {
            const float g = l.gaps[i];
            if (g < lo && g >= lmin) { se += (g - le) * (g - le); ++ne; }
        }
        for (int i = 0; i < std::min(l.nRg, kGapRing); ++i) v[n++] = l.rg[i];
        Lane& m = const_cast<Lane&>(l);
        if (ne >= 4) m.rSe = std::max(0.10f, std::min(0.35f, std::sqrt(se / ne)));
        m.rOwn = false;
        if (n < 6) return;
        float a, b; int na, nb; twoMeans(v, n, a, b, na, nb);
        if (na < 3 || nb < 2) return;
        const float frac = (float)nb / (float)n;
        if (b - a < std::log(1.10f) || frac < 0.06f || frac > 0.6f) return;
        double qa = 0, qb = 0; const float t = 0.5f * (a + b);
        for (int i = 0; i < n; ++i) { if (v[i] < t) qa += (v[i] - a) * (v[i] - a); else qb += (v[i] - b) * (v[i] - b); }
        float sa = (float)std::sqrt(qa / na), sb = (float)std::sqrt(qb / nb);
        // ★ How clearly two (Ashman's D): ≈ 2.7 for one hump cut in half, ≈ 5 for an ordinary fist's letters and words.
        const float D = 1.4142f * (b - a) / std::max(1e-3f, std::sqrt(sa * sa + sb * sb));
        const float widen = std::max(0.0f, std::min(1.0f, (4.5f - D) / 1.0f));   // 1 below D 3.5, 0 above 4.5
        const float wide = 0.6f * (b - a);
        sa = std::max(0.08f, sa + widen * std::max(0.0f, wide - sa));
        sb = std::max(0.10f, sb + widen * std::max(0.0f, wide - sb));
        m.rG3 = std::exp(a); m.rG7 = std::exp(b); m.rS3 = std::min(0.35f, sa); m.rS7 = std::min(0.45f, sb); m.rOwn = true;
        // ★ …and never on the wrong side of the lane's own letter centre by much (the ring can hold a stale over)
        if (m.rG3 * l.unit < 0.6f * l.cG3 || m.rG3 * l.unit > 1.6f * l.cG3) m.rOwn = false;
    }
    static void appendText(Lane& l, const std::string& t) {
        l.text += t;
        if (l.text.size() > 400) l.text.erase(0, l.text.size() - 300);
    }
    /** ★★ What the listener SAW: the text sent, kept for the signals list. It used to be the shown lane's own history —
     *  so after a hand-over, or a hold won by another lane, the list showed that lane's past (often its noise), not the
     *  text that had been on the screen. */
    void show(Sig& s, const std::string& t) {
        s.shown += t;
        // ★ The speed shown follows the characters READ — not a space or the last flush as a station goes (its lane then
        //   reads the noise: G0ORC at 23 WPM was left showing "7–8 WPM"), and not a halving or doubling of the station's
        //   established speed (the speed sanity check).
        const float w = (float)(1.2 / (s.bestLane().unit * hopSec));
        const bool text = t.find_first_not_of(' ') != std::string::npos;
        const bool sane = s.estN < 12 || (w < 2.0f * s.wpmEst && w > 0.5f * s.wpmEst);
        if (text && !s.noisySince && (sane || s.shownWpm <= 0)) {
            s.shownWpm = w;
            if (s.estN < 64) ++s.estN;
            s.wpmEst += (s.wpmEst > 0 ? 1.0f / (float)s.estN : 1.0f) * (w - s.wpmEst);
        }
        if (s.shown.size() > 400) s.shown.erase(0, s.shown.size() - 300);
        if (owner->onText) owner->onText(s.id, preciseOffset(s), t);
    }
    void emit(Sig& s, int li, const char* t) {
        Lane& l = s.lane[li];
        // ★ Held text is in nobody's view until the hold ends and keeps it (endHold) — the signals list shows l.text,
        //   and a held noise tail must not reach it either.
        if (s.overHold) { l.overText += t; return; }
        appendText(l, t);
        if (s.confirmed && li == s.best) show(s, t);
    }
    /** ★★ CONFIRMED — and the best lane's text so far DECODED AGAIN from its runs with the timing learnt since: the first
     *  seconds of a signal were read while its speed was still a guess, and they are usually the CQ and the call. */
    void confirm(Sig& s) {
#ifdef CW_DEBUG
        if (std::getenv("CW_CONF")) { const Lane& q = s.bestLane(); std::fprintf(stderr, "CONF %+.0f Hz %.0f WPM epc %.2f lm %.2f (%u)\n", offsetOf(w0 + s.bin), 1.2 / (q.unit * hopSec), q.recentEpc, q.lmAvg, q.lmN); }
#endif
        s.confirmed = true;
        sigLog(s, 'C');
        Lane& l = s.lane[s.best];
        s.callCount.clear();
        for (Lane& x : s.lane) { x.rd.reset(); x.word.clear(); x.words.clear(); readerCentres(x); }
        // ★ The hard decoder's own state (the statistics' — the character open, a word open) re-decoded as before; the
        //   TEXT is the reader's, replaying the same runs with the same timing.
        Assembler as; bool open = false;
        for (const Run& r : l.runs) {
            const float L = (float)r.len;
            if (r.mark) {
                l.rd.mark(pDashOf(l, L));
                if (L > 2.5f * l.cDash) { as.overflow = true; l.rd.spoil(); }
                as.element(L > l.markSplit);
                continue;
            }
            if (as.nel > 0 && L > l.charSplit) { if (as.take()) open = true; }
            if (open && L > l.wordSplit) open = false;
            float pE, pC, pW; gapProbs(l, L, pE, pC, pW);
            l.rd.gap(pE, pC, pW);
            if (L > readerFlushLen(l) && !l.rd.idle()) l.rd.flush();
        }
        // ★ What follows is decoded live from the state at the end of the log: the character in progress (if the current
        //   gap or mark is still running) is the re-decoder's.
        l.as = as; l.wordOpen = open;
        l.buffering = false; l.ov.clear();
        for (auto& x : s.lane) { x.runs.clear(); x.runs.shrink_to_fit(); }
        drain(s, s.best);   // ★ shown in one piece, its words counted toward a spot
    }
    /** ★★ V12 12-03 A TENTATIVE'S TEXT, READ AS IT GOES. A signal that never confirmed was never read: its runs were
     *  kept only for confirm()'s re-decode. In a contest that is most WEAK CALLERS — a station sends its call once or twice
     *  (2–5 s) and stops, never the 20 marks / 8 characters confirmation asks for (the CQ WW recording: 38 % of M9PSY's
     *  ≤ 3 dB calls had only a tentative signal under them, 10 % above 12 dB). Here its best lane's runs are decoded once,
     *  with the timing it learnt, into words that are NEVER shown and never spotted. ★ MEASUREMENT ONLY (the WT lines of
     *  VIBE_CW_WORDLOG, at a tentative's drop): on the CQ WW recording only 26 of M9PSY's lost calls were read there, the
     *  SCP calls read were 87 % right (92 % on two tentatives), and a tentative almost never coincided with a runner's
     *  echo of the same call — not a spotting path. Returns the words. A few hundred runs, once, logging only. */
    std::vector<std::string> readTentative(Sig& s) {
        std::vector<std::string> out;
        Lane& l = s.lane[s.best];
        if (l.runs.size() < 6) return out;
        l.rd.reset(); l.word.clear(); readerCentres(l);
        for (const Run& r : l.runs) {
            const float L = (float)r.len;
            if (r.mark) { l.rd.mark(pDashOf(l, L)); if (L > 2.5f * l.cDash) l.rd.spoil(); continue; }
            float pE, pC, pW; gapProbs(l, L, pE, pC, pW);
            l.rd.gap(pE, pC, pW);
            if (L > readerFlushLen(l) && !l.rd.idle()) l.rd.flush();
        }
        l.rd.flush();
        std::string w;
        for (char c : l.rd.take() + " ") {
            if (c != ' ') { if (w.size() < 24) w += c; continue; }
            if (w.empty()) continue;
            for (const auto& p : deglue(w)) out.push_back(p);
            w.clear();
        }
        return out;
    }
    /** How much a lane's keying looks like Morse at its speed — what chooses the lane shown. */
    float laneScore(const Lane& l) const {
        if (l.valid < 3) return 0.0f;
        float sc = l.quality * ((float)l.valid / (float)std::max(1u, l.chars));
        if (!l.markSep) sc *= 0.6f;
        sc *= std::min(1.0f, (float)l.elems / (2.5f * (float)l.valid));
        if (l.unit < l.uLo * 0.8f || l.unit > l.uHi * 1.25f) sc *= 0.5f;   // ★ outside its range: the wrong lane
        return sc * smoothingFit(l);
    }
    /** ★★ A LANE SLOWER THAN THE SIGNAL IS MARKED DOWN. Its smoothing (three quarters of ITS dot) is then longer than the
     *  sender's shortest gaps, and a straight key's short element gap (0.6 of a dot at ±20 %) fills in: two dots merge into
     *  a dash and every character holding them is still a valid code (D → M), so nothing else in the score sees it. At
     *  18 WPM the 13 and 25 WPM lanes both read the speed right; the slower one doubled the errors. A faster lane only
     *  lets more noise through, which its own score does see. */
    static float smoothingFit(const Lane& l) {
        // ★ …in proportion to how ragged the fist is: a keyer's gaps are all a full dot, so a slower lane's extra
        //   smoothing costs it nothing.
        if (l.unit >= 0.85f * l.dotLane) return 1.0f;
        // ★ …and only on a signal well clear of the noise (its marks 12 → 18 dB over the bin's noise, ≈ −5 → +1 dB in
        //   2.5 kHz): on a weak one the spread is the NOISE's, and there the slower lane's smoothing is the whole point
        //   (20 WPM at −8 dB: 7 % CER against 30 % with the penalty).
        const float clear = std::max(0.0f, std::min(1.0f, (l.markLvl / std::max(1e-12f, l.mu) - 16.0f) / 47.0f));
        return 1.0f - 0.15f * clear * std::max(0.0f, std::min(1.0f, (l.markSpread - 0.10f) / 0.08f));
    }
    /** ★★ IS IT MORSE? Noise thresholded at its own median makes "marks" too — so a tentative signal is shown only when
     *  its keying has Morse's shape: two tight clusters of mark length about three to one, a speed well inside the lane,
     *  a clear on/off contrast, characters that are real codes and not just E and T. */
    bool morseLike(const Lane& l) const {
        if (l.nMarks < 20 || l.valid < 8 || !l.markSep) return false;
        const float ratio = l.dashC / l.dotC;
        if (ratio < 2.4f || ratio > 6.0f || l.markSpread > 0.45f) return false;
        if (l.unit < l.uLo * 0.8f || l.unit > l.uHi * 1.25f) return false;
        if ((float)l.elems < 2.2f * (float)l.valid || l.recentEpc < 2.2f) return false;   // ★ noise decodes as E and T; text ≈ 3
        // ★★ FAST LOCKS NEED REAL TEXT (V12, 2026-10-29: 80 m rows at "44 WPM", "52 WPM", "62 WPM" reading
        //    "TMEMNNTTATT…", "YEEYEEYEIS…"): above 35 WPM a lane's short smoothing lets noise and other modes key it, and
        //    what it reads is mostly one- and two-element letters. Fast real CW is calls, reports and CQs — ≈ 2.7–3.5
        //    elements a letter — so a fast reading must look like that, not merely better than noise.
        if (fastLane(l) && ((float)l.elems < 2.5f * (float)l.valid || l.recentEpc < 2.5f)) return false;
        // ★ …and it must READ like CW: the model's cost of its own reading under 5 nats a symbol (calls, CQs and reports
        //   ≈ 1.4–2.5; the 80 m locks at 52–69 WPM measured 5.9–10, every one of them; real CW at 23–43 WPM 0.4–2.2). 5.5,
        //   not lower: a weak 40 WPM signal's own misreadings cost ≈ 5.
        if (fastLane(l) && (l.lmN < 8 || l.lmAvg > 5.5f)) return false;
        if (l.contrast() < 3.0) return false;     // ★ PSK31 and other narrow data modes key softly; CW goes to the noise
        return (float)l.valid >= 0.8f * (float)l.chars;
    }
    static bool laneLog_() { static const bool on = [] { const char* e = std::getenv("VIBE_CW_IDLOG"); return e && std::string(e) == "2"; }(); return on; }
    /** ★★ 12-01 the bare calls read lately (SCP calls only), any signal — the caller's side of "CALL 5NN" */
    struct Heard { std::string call; double hz; int64_t t; int id; };
    std::deque<Heard> heard_;
    /** ★★ 12-01 every caller echo (call → where, when): a caller works many runners, a misreading rarely repeats on another */
    std::map<std::string, std::vector<std::pair<double, int64_t>>> echoes_;
    static bool rptRunners() { static const bool on = [] { const char* e = std::getenv("VIBE_CW_RPT2R"); return !(e && std::string(e) == "0"); }(); return on; }
    double rfNow(Sig& s) {
        const double off = preciseOffset(s);
        if (!cfg.callBook) return off;
        const double r = owner->rfOf ? owner->rfOf(s.id, off) : 0.0;
        return std::isfinite(r) && r > 0 ? r : off;
    }
    /** ★ V12 12-03 THE SIGNAL LOG (VIBE_CW_SIGLOG=1, the scoring tools only — off, one cached bool): each signal's birth
     *  (tentative), confirmation and drop, with where it is and its SNR — so the bench can say at WHICH stage a weak station
     *  is lost (never detected, never confirmed, read but not spotted). SG,utc ms,id,RF Hz,event (B/C/D),SNR (cluster scale). */
    static bool sigLogOn() { static const bool on = std::getenv("VIBE_CW_SIGLOG") != nullptr; return on; }
    void sigLog(Sig& s, char ev, unsigned why = 0) {
        if (!sigLogOn()) return;
        const double off = preciseOffset(s), rf = owner->rfOf ? owner->rfOf(s.id, off) : off;
        const Lane& l = s.bestLane();
        std::fprintf(stderr, "SG,%lld,%d,%.0f,%c,%.1f,%d,%u,%d,%u,%u,%.2f,%.2f,%.2f,%.1f\n", (long long)now(), s.id, rf, ev,
                     ev == 'B' ? (float)(10.0 * std::log10(std::max(1e-3, (double)M[(size_t)s.bin] / std::max(1e-30f, noiseAt(s.bin)))) - kReportRefDb) : snrOf(s),
                     s.confirmed ? 1 : 0, why, l.nMarks, l.valid, l.chars, l.valid ? (double)l.elems / l.valid : 0.0, l.recentEpc, l.contrast(), wpmOf(s));
    }
    /** ★ (the signal log only) which of morseLike's tests the lane fails, as bits — the same tests, in the same order */
    unsigned morseWhy(const Lane& l) const {
        unsigned m = 0;
        if (l.nMarks < 20) m |= 1; if (l.valid < 8) m |= 2; if (!l.markSep) m |= 4;
        const float ratio = l.dashC / std::max(1e-6f, l.dotC);
        if (ratio < 2.4f || ratio > 6.0f) m |= 8; if (l.markSpread > 0.45f) m |= 16;
        if (l.unit < l.uLo * 0.8f || l.unit > l.uHi * 1.25f) m |= 32;
        if ((float)l.elems < 2.2f * (float)l.valid || l.recentEpc < 2.2f) m |= 64;
        if (fastLane(l) && ((float)l.elems < 2.5f * (float)l.valid || l.recentEpc < 2.5f)) m |= 128;
        if (fastLane(l) && (l.lmN < 8 || l.lmAvg > 5.5f)) m |= 256;
        if (l.contrast() < 3.0) m |= 512;
        if (!((float)l.valid >= 0.8f * (float)l.chars)) m |= 1024;
        return m;
    }
    /** `reader` 0 = the classical reader (the best lane's words), 1 = the neural reader (s.nnWords) — the same rules; the
     *  neural one has its own copy counts and signed calls, and none of the lanes' own evidence (agreement, alternatives). */
    void checkCall(Sig& s, int reader = 0) {
        std::string call, how;
        static const bool nnOnly = [] { const char* e = std::getenv("VIBE_CW_NN_ONLY"); return e && std::string(e) == "1"; }();
        static const bool nnShare = [] { const char* e = std::getenv("VIBE_CW_NN_SHARE"); return e && std::string(e) == "1"; }();
        if (nnOnly && reader == 0 && nnModel) return;   // ★ scoring only: the neural reader alone through the rules
        const auto& words = reader ? s.nnWords : s.lane[s.best].words;
        auto& count = (reader && !nnShare) ? s.nnCount : s.callCount;
        auto& owned = (reader && !nnShare) ? s.nnOwned : s.owned;
        const bool cross = rptCopies() > 0 && rptCross() && cfg.callBook && !s.agreeRecount && !words.empty();
        if (cross && isCallsign(words.back()) && CallBook::shared().scp(words.back())) {
            const int64_t tn = now();
            while (!heard_.empty() && (tn - heard_.front().t > 60000 || heard_.size() > 256)) heard_.pop_front();
            heard_.push_back({ words.back(), rfNow(s), tn, s.id });
        }
        int crossBonus = 0; bool oneEcho = false;
        /* ★★ 12-01 CW SKIMMER'S COUNTING (RBN, "How Skimmer Server decides what to spot"; CwSkimmer.pdf): a call counts
         *  wherever it appears in the signal's recent text — a keyword is needed once in the window, not beside every
         *  copy. Ours, in its safest form: a BARE repeat of a call this signal has already SIGNED at CQ / DE / TEST in the
         *  last 2 minutes is one more copy of it. Weekday operators send their call inside a ragchew with no keyword
         *  beside it (M9PSY's IQ: LZ1PJ, SA6BZZ read twice, never counted). VIBE_CW_WIN=0 off. */
        static const bool winCopies = [] { const char* e = std::getenv("VIBE_CW_WIN"); return !(e && std::string(e) == "0"); }();
        bool bare = false;
        if (winCopies && !s.agreeRecount && !words.empty() && !identify(words, call, how)) {
            const std::string& c = words.back();
            auto it = owned.find(c);
            if (it != owned.end() && hopN - it->second.second <= hopsFor(120.0) && (words.size() < 2 || words[words.size() - 2] != c)) {
                call = c; how = it->second.first; bare = true;
            }
        }
        if (!bare && !identify(words, call, how)) {
            if (!identifyCaller(words, call) || !CallBook::shared().scp(call)) return;
            how = "RPT";
            /* ★★ 12-01 ONE ECHO IS ENOUGH when the reading was not in doubt (VIBE_CW_RPTALT=<nats>): no near-best reading of
             *  the word turned out to be a DIFFERENT real call of about the same length (OK1UKC vs OK1UKY, TM5G vs TM5P) */
            if (reader == 0 && Reader::rptAltNats() > 0) {
                const Lane& bl = s.lane[s.best];
                oneEcho = true;
                for (const auto& al : bl.rd.alts)
                    if (al.seq > bl.altSeen && al.w[0] && call != al.w && -al.d <= Reader::rptAltNats()
                        && std::abs((int)std::strlen(al.w) - (int)call.size()) <= 1) { oneEcho = false; break; }
            }
            if (cross) {
                const double hz = rfNow(s); const int64_t tn = now();
                for (const auto& h : heard_)
                    if (h.id != s.id && h.call == call && std::fabs(h.hz - hz) <= 600 && std::llabs(tn - h.t) <= 30000) { crossBonus = 1; break; }
                /* ★★ 12-01 TWO RUNNERS (VIBE_CW_RPT2R=0 off): this call was echoed lately by another runner (> 300 Hz away) —
                 *  42 min of CQ WW: 102 callers, every one real (none of the doubtful one-echo reads repeated on a 2nd runner) */
                if (rptRunners()) {
                    if (echoes_.size() > 4000)
                        for (auto it = echoes_.begin(); it != echoes_.end();) it = tn - it->second.back().second > 1800000 ? echoes_.erase(it) : std::next(it);
                    auto& v = echoes_[call];
                    for (const auto& e : v) if (std::fabs(e.first - hz) > 300 && tn - e.second <= 1800000) { crossBonus = 1; break; }
                    if (v.size() >= 8) v.erase(v.begin());
                    v.emplace_back(hz, tn);
                }
            }
        }
        /* ★★ V12 12-03 A CONFIDENT NEURAL READ (cw_nn.h takeWordConf): the net's least sure character of the call word, as
         *  read. Scored on the CQ WW recording (v8c, distinct calls, every rule's state as live): an SCP call the net read in
         *  CQ / TEST / DE at ≥ 0.9 was right 112/113 (TEST), 106/108 (DE), 17/17 (CQ) on ONE read and 167/167 on two — where
         *  all its reads of SCP calls were 91–92 % on one. So a confident read of an SCP call counts ONE COPY MORE (two
         *  confident reads reach the contest's three). ★ Only the exact word read (a call the rules then trim or repair
         *  gets no bonus); never a non-SCP call (5–20 % right however sure the net was — it is confidently wrong about word
         *  ends). ON at 0.9 (gate, v8c): CQ WW 421 calls 99.0 % → 424 at 99.3 %, M9PSY's 184 → 188 (a bust gone: the real
         *  call got in first); the HELD-OUT 20 m day (12-02, 170 min, never trained or tuned on) 160 → 179 of M9PSY's 445,
         *  no new bust or unverified call. 0.95 / 0.98 measured: fewer calls, no cleaner. The classical reader alone is
         *  byte-identical (no NN, no bonus). VIBE_CW_NNCONF=0 = the old rules.
         *  ✗ MEASURED AND REJECTED, OFF: VIBE_CW_NNRPT=<p> one caller echo enough at ≥ p (0.995: 98.7 %, YU7FY / SP9BRP);
         *  VIBE_CW_NNONE=<p> one confident read is a spot (CQ WW +1 call; held-out 0.99: +7 calls but 2 busts + 2 unverified,
         *  98.5 → 97.1 %). */
        static const float kNnConf = [] { const char* e = std::getenv("VIBE_CW_NNCONF"); return e ? (float)std::atof(e) : 0.9f; }();
        static const float kNnRpt = [] { const char* e = std::getenv("VIBE_CW_NNRPT"); return e ? (float)std::atof(e) : 0.0f; }();
        static const float kNnOne = [] { const char* e = std::getenv("VIBE_CW_NNONE"); return e ? (float)std::atof(e) : 0.0f; }();
        std::string confCall; bool confOne = false;
        if (reader == 1 && cfg.callBook && CallBookRules::fresh() && (kNnConf > 0 || kNnRpt > 0 || kNnOne > 0) && CallBook::shared().scp(call)) {
            float wc = -1.0f;
            const size_t nw = std::min(s.nnWords.size(), s.nnConf.size());
            if (how == "RPT") { if (nw >= 2 && s.nnWords[nw - 2] == call) wc = s.nnConf[nw - 2]; }
            else for (size_t i = nw; i-- > 0;) if (s.nnWords[i] == call) { wc = s.nnConf[i]; break; }
            if (how == "RPT") { if (kNnRpt > 0 && wc >= kNnRpt) oneEcho = true; }
            else {
                if (kNnConf > 0 && wc >= kNnConf) confCall = call;
                if (kNnOne > 0 && wc >= kNnOne) { confCall = call; confOne = true; }   // ★ (experiment) one read is a spot
            }
        }
        // ★★ 11-30 LANE AGREEMENT: another lane read this same call within 3 s (before this one) → one more copy, once a word
        int agreeBonus = crossBonus;
        if (reader == 0 && !s.agreeRecount) {
            s.bestRaw = call; s.bestRawHop = hopN; s.agreeCredited = false;
            if (CallBookRules::fresh() && cfg.callBook)
                for (int j = 0; j < kLanes; ++j)
                    if (j != s.best && s.laneRaw[j] == call && hopN - s.laneRawHop[j] <= hopsFor(3.0) && CallBook::shared().scp(call)) { agreeBonus = 1; s.agreeCredited = true; break; }
        }
        /* ★★ V12 11-30 where this signal is, worked out FIRST (the per-frequency copies and the run-on trim need it; the
         *  bust rule below used it already) */
        const bool fresh = CallBookRules::fresh();
        double hz = 0; uint64_t scope = bookScope;
        const double off = preciseOffset(s);
        if (cfg.callBook) {
            const double r = owner->rfOf ? owner->rfOf(s.id, off) : 0.0;
            if (std::isfinite(r) && r > 0) { hz = r; scope = 0; } else hz = off;
        }
        CallBook& book = CallBook::shared();
        const int64_t t0 = now();
        /* ★★ V12 11-30 RUN-ON CALLS ("SD6MMWC" for SD6M, "SN2WSN" for SN2W — the M9PSY comparison): a call made of a call
         *  already SPOTTED here (it passed every rule at this frequency) or KNOWN, plus more letters, is that call — the word
         *  gap after it was misjudged. Never on a mere earlier copy: a one-off partial read ("G4A") would then cut the real
         *  call down to it (test-cw caught exactly that). Never when the long call is itself known. Longest prefix wins. */
        if (fresh && cfg.callBook && call.find('/') == std::string::npos && suffixLetters(call) >= 2 && !book.known(call, t0)) {
            for (size_t k = call.size() - 1; k >= 3; --k) {
                const std::string pre = call.substr(0, k);
                if (!isCallsign(pre)) continue;
                if (book.spottedAt(scope, hz, pre, t0) || book.known(pre, t0)) {
                    call = pre; CwStats::shared().runOn(); break;
                }
            }
        }
        // ★★ V12 11-30 THE READER'S ALTERNATIVES (cw_reader.h, VIBE_CW_ALT): the best reading's call is not trusted, but a
        //    near-best reading of the word just read was a real call (MASTER.SCP) of about the same length → that call
        if (reader == 0) {
            Lane& bl = s.lane[s.best];
            if (fresh && cfg.callBook && Reader::altNats() > 0 && !book.known(call, t0) && !book.scp(call)) {
                const Reader::Alt* pick = nullptr;
                for (const auto& al : bl.rd.alts)
                    if (al.seq > bl.altSeen && -al.d <= Reader::altNats() && al.w[0] && call != al.w
                        && std::abs((int)std::strlen(al.w) - (int)call.size()) <= 1 && (!pick || al.d > pick->d)) pick = &al;
                if (pick) call = pick->w;
            }
            bl.altSeen = bl.rd.altSeq;
        }
        // ★★ V12 11-30 one lost element put back (CallBook::repairOne) — only for a read that is not trusted as it stands
        if (fresh && cfg.callBook && !book.known(call, t0) && !book.scp(call)) {
            const std::string r = book.repairOne(scope, hz, call, t0);
            if (!r.empty()) call = r;
        }
        /* ★★ V12 11-30 SELF-CONSISTENCY ON ONE SIGNAL (the contest replay's word context: "DR1A TEST DR1E TEST",
         *  "IP9M TEST N Q I9M", "MS9M WS9M CQ ES9M" — one station sending its call over and over, read right once and wrong
         *  the next time). A read that is not trusted, ONE EDIT from a call THIS signal sent lately that IS trusted (on
         *  MASTER.SCP or known), is that call again: a copy of it. ★ MEASURED AND REJECTED — OFF unless VIBE_CW_SELF=1: 119 calls
         *  but 98.3 % (OK7M~OK7O, M8M~M4M: the trusted call it merges into can itself be a real-call misreading), no more coverage. */
        static const bool selfMerge = [] { const char* e = std::getenv("VIBE_CW_SELF"); return e && std::string(e) == "1"; }();
        if (selfMerge && fresh && cfg.callBook && !book.known(call, t0) && !book.scp(call)) {
            std::string hit;
            for (const auto& kv : count)
                if (kv.first != call && oneEdit(kv.first, call) && (book.scp(kv.first) || book.known(kv.first, t0))) {
                    if (!hit.empty() && hit != kv.first) { hit.clear(); break; }   // ★ two candidates: not sure
                    hit = kv.first;
                }
            if (!hit.empty()) call = hit;
        }
        /* ★★ V12 11-30 A CONTEST WORD GLUED ON (the contest replay: "WY3CQ" for WY3, "K3ATCQ" for K3AT — "… K3AT CQ" with the gap
         *  before CQ missed): a call ending in CQ / TU / DE / TEST whose part before is itself a call, is that part. */
        static const bool glued = [] { const char* e = std::getenv("VIBE_CW_GLUED"); return e && std::string(e) == "1"; }();   // ★ A/B, off
        if (glued && fresh && call.find('/') == std::string::npos)
            for (const char* g : { "TEST", "CQ", "TU", "DE" }) {
                const size_t gl = std::strlen(g);
                if (call.size() > gl + 2 && call.compare(call.size() - gl, gl, g) == 0 && isCallsign(call.substr(0, call.size() - gl))) {
                    call = call.substr(0, call.size() - gl); CwStats::shared().runOn(); break;
                }
            }
        CwStats::shared().identified(call, hz, t0);
        CwStats::shared().maybeLog(t0);
        // ★★ A STRAY LETTER ON THE END (V12, 2026-10-29: "DB70DLRS" on 80 m — a special call and the next word's first
        //    letter run together). A four-letter suffix is rare; when the call without its last letter is a call this
        //    signal has also sent, that is the call. Otherwise a four-letter suffix needs one more hearing to be spotted.
        int need = cfg.spotRepeats;
        if (suffixLetters(call) >= 4 && call.find('/') == std::string::npos) {
            const std::string shorter = call.substr(0, call.size() - 1);
            bool seen = count.count(shorter) > 0;
            for (const auto& w : words) seen |= w == shorter;
            if (isCallsign(shorter) && seen) call = shorter;
            else need = cfg.spotRepeats + 1;
        }
        const int64_t t = t0;
        /* ★★★ b100 COPIES BY HOW LIKELY THE CALL IS (Stuart 11-29: "we dont want to fake it with duff readings on cw" …
         *  "do what the other skimmers do"). CW Skimmer's rule, from our own data (cw_callbook.h): 2 copies of a call this
         *  server KNOWS (heard in FT8/FT4/WSPR/JS8…, or spotted cleanly on CW before), 3 when its three-character pattern
         *  is common, 4 otherwise. The Pi's CQ WW weekend had 2,466 CW calls the RX888 beside it never heard — most were a
         *  misreading copied twice. The stray-letter rule above still applies on top. */
        if (cfg.callBook) {
            /* ★★ 12-01 one echo is enough for a call this server already KNOWS (heard on FT8/FT4/WSPR/JS8 or spotted cleanly
             *  on CW): a misreading is rarely also a station we have heard. VIBE_CW_RPTKNOWN=0 turns it off. */
            static const bool knownOne = [] { const char* e = std::getenv("VIBE_CW_RPTKNOWN"); return !(e && std::string(e) == "0"); }();
            if (how == "RPT") need = ((oneEcho || (knownOne && fresh && book.known(call, t))) ? 1 : rptCopies()) + (need > cfg.spotRepeats ? 1 : 0);   // ★★ 12-01 a caller (SCP only): its own count (+1 for a 4-letter suffix)
            else if (fresh) {
                if (how == "TEST") book.noteTest(scope, hz, call, t);   // ★★ 11-30 the contest detector's evidence
                need = std::max(need, book.copiesNeededCtx(call, how, scope, hz, t, cfg.spotRepeats));
            } else need = std::max(need, book.copiesNeeded(call, t, cfg.spotRepeats));
        }
        if (how == "CQ" || how == "DE" || how == "TEST") { auto& o = owned[call]; o.first = how; o.second = hopN; if (owned.size() > 16) owned.erase(owned.begin()); }
        if (!confCall.empty() && confCall == call) agreeBonus = 1;   // ★★ 12-03 a confident neural read (above)
        int n = ++count[call];
        if (agreeBonus) n = ++count[call];
        if (confOne && confCall == call && n < need) n = need;
        // ★★ V12 11-30 copies at this FREQUENCY count too (a signal dropped between CQs loses its own count)
        // ★★ V12 12-02 the neural reader's per-frequency copies in their own scope (top bit set): never the classical reader's
        const uint64_t copyScope = (reader && !nnShare) ? (scope | (1ULL << 63)) : scope;
        if (fresh && cfg.callBook) { n = std::max(n, book.noteCopy(copyScope, hz, call, t)); if (agreeBonus) n = std::max(n, book.noteCopy(copyScope, hz, call, t)); }
        if (count.size() > 16) {   // ★ bounded; never the call just counted (a reference into the map would dangle)
            auto victim = count.begin();
            if (victim->first == call) ++victim;
            count.erase(victim);
        }
        /* ★ V12 11-30 THE READ LOG (VIBE_CW_IDLOG=1, the scoring tools only — off, it costs one cached bool): every identified
         *  copy with what the rules knew of it, so kiq-cw-score can measure how often a READ is right by its evidence */
        static const bool idlog = std::getenv("VIBE_CW_IDLOG") != nullptr;
        if (idlog && cfg.callBook) {
            std::string ctx;   // ★ the best lane's last words (the context the call was read in), '|'-joined
            for (const auto& w : words) { if (!ctx.empty()) ctx += '|'; ctx += w; }
            std::string cc;   // ★ 12-03 the neural reader's confidence in each of those words, '|'-joined
            if (reader) for (float c : s.nnConf) { char b[16]; std::snprintf(b, sizeof b, "%s%.3f", cc.empty() ? "" : "|", c); cc += b; }
            std::fprintf(stderr, "ID%s,%lld,%s,%.0f,%d,%d,%s,%d,%d,%d,%d,%.1f,%s,%.0f,%s\n", reader ? "N" : "", (long long)t, call.c_str(), hz, n, need, how.c_str(),
                         book.known(call, t) ? 1 : 0, book.scp(call) ? 1 : 0, book.contestBand(scope, hz, t) ? 1 : 0,
                         s.confirmed ? 1 : 0, snrOf(s), ctx.c_str(), wpmOf(s), cc.c_str());
        }
        if (n < need || !s.confirmed) return;
        auto it = s.callSpotted.find(call);
        if (it != s.callSpotted.end()) {
            // ★ a copy of a call already spotted on this signal: it stays the reference its busts are judged against, with
            //   the copies it has now (so the real call keeps ahead of a misreading of it), and three clean copies make it known
            if (cfg.callBook) { book.noteSpotted(scope, hz, call, n, t); if (n >= CallBook::kCleanCopies) book.noteKnown(call, t); }
            if (hopN - it->second < hopsFor(cfg.respotSec)) return;
        }
        /* ★★★ b100 BUSTED (CT1BOH's cluster rule, one receiver): one edit from a call already spotted within ±150 Hz in the
         *  last 15 minutes that has MORE copies (or is known and this is not) — SP1DS beside SP1DSP, UR5U beside UR5UE — is
         *  a misreading of it, not a station. Held, not forgotten: its copies keep counting, so if it is the real one (the
         *  bust got in first) it is spotted the moment it has more copies than the bust. */
        if (cfg.callBook && (book.busted(scope, hz, call, n, t) || (fresh && book.partialOf(scope, hz, call, n, t)))) {
            ++bustsHeld; CwStats::shared().bust(call, hz, t); return;
        }
        s.callSpotted[call] = hopN;
        s.call = call;
        CwStats::shared().spotted(call, hz, t);
        if (cfg.callBook) { book.noteSpotted(scope, hz, call, n, t); if (n >= CallBook::kCleanCopies) book.noteKnown(call, t); }
        if (owner->onSpot) {
            Spot sp; sp.call = call; sp.offsetHz = off; sp.wpm = wpmOf(s); sp.snrDb = snrOf(s);
            wpmRange(s, sp.wpm, sp.wpmLo, sp.wpmHi);
            sp.how = how; sp.utcMs = t; sp.signalId = s.id; sp.reader = reader;
            owner->onSpot(sp);
        }
    }
    /** ★ The speed shown: PARIS, 1.2 s ÷ the unit — the mean of the live dot and element gap (splits). */
    /** ★ The speed of the text SHOWN (taken as it is sent), not of whatever the shown lane reads now: after a station
     *  stops, its fastest lane reads the noise as 90+ WPM, and the list said so. */
    float wpmOf(const Sig& s) const { return s.shownWpm > 0 ? s.shownWpm : (float)(1.2 / (s.bestLane().unit * hopSec)); }
    /** ★★ THE SPEED AS A RANGE (Stuart, 2026-10-29 21:26: "17–21 wpm", a single figure only when steady): the spread of
     *  the shown lane's last 24 characters' own speeds (20th–80th percentile), placed around the figure shown (so the
     *  figure is always inside it). A keyer, or a steady hand, is one figure: the spread under ±6 %. */
    void wpmRange(const Sig& s, float wpm, int& lo, int& hi) const {
        const Lane& l = s.bestLane();
        lo = hi = (int)std::lround(wpm);
        const int n = std::min(l.nSpd, 24);
        if (n < 8 || wpm <= 0) return;
        float v[24];
        for (int i = 0; i < n; ++i) v[i] = l.spd[((l.spdPos - 1 - i) % 32 + 32) % 32];   // ★ unit per character, newest first
        std::sort(v, v + n);
#ifdef CW_DEBUG
        if (std::getenv("CW_SPD")) { std::fprintf(stderr, "spd n=%d wpm %.1f:", n, wpm); for (int i = 0; i < n; ++i) std::fprintf(stderr, " %.1f", 1.2 / (v[i] * hopSec)); std::fprintf(stderr, "\n"); }
#endif
        const float p20 = v[(n - 1) / 5], p50 = v[(n - 1) / 2], p80 = v[(4 * (n - 1) + 4) / 5 > n - 1 ? n - 1 : (4 * (n - 1) + 4) / 5];
        if (p20 <= 0 || p50 <= 0) return;
        // ★ a long unit is a SLOW speed: the fast end is the short unit
        // ★ A real fist moves its speed by a third at most; beyond that the per-letter figures are misreadings, and a
        //   row of poor text has no speed worth a range at all.
        if (l.quality < 0.5f) return;
        const float fast = std::min(1.45f * wpm, wpm * p50 / p20), slow = std::max(0.7f * wpm, wpm * p50 / p80);
        if (fast / slow <= 1.12f) return;
        lo = (int)std::lround(slow); hi = (int)std::lround(fast);
        if (lo == hi) { lo = hi = (int)std::lround(wpm); }
    }
    /** ★★ 12-01 THE REPORTED SNR ON THE CLUSTER'S SCALE. Measured in our own ≈ 47 Hz bin it read a median 6 dB HIGHER than
     *  M9PSY's (UberSDR) for the same station at the same time — 549 shared spots on the RX888, 30 Nov – 1 Dec, IQR −1…+10:
     *  the cluster convention counts the noise in a wider bandwidth (≈ 10·log10(190 / 47)). Only the REPORTED figure moves —
     *  no rule reads it (vibe_cw_run.h compares signals relatively), so spotting is unchanged; PSK Reporter, the cluster
     *  and the CW panel now read like everyone else's. */
    static constexpr double kReportRefDb = 6.0;
    float snrOf(const Sig& s) const {
        return (float)(10.0 * std::log10(std::max(1e-3, (double)s.bestLane().markLvl / std::max(1e-30f, s.noise) - 1.0)) - kReportRefDb);
    }
    double preciseOffset(const Sig& s) const {
        // ★ Parabolic interpolation of the long average's log over the peak and its neighbours: ≈ 5 Hz, not ±23.
        const double a = std::log(std::max(1e-30f, M[(size_t)(s.bin - 1)])), b = std::log(std::max(1e-30f, M[(size_t)s.bin])),
                     c = std::log(std::max(1e-30f, M[(size_t)(s.bin + 1)]));
        const double den = a - 2 * b + c;
        double d = den < 0 ? 0.5 * (a - c) / den : 0.0;
        d = std::max(-0.5, std::min(0.5, d));
        return offsetOf(w0 + s.bin + d);
    }

    // ── housekeeping: drift, lanes, merges, ghosts, endings — every 32 hops ──
    static float corr(const float* a, const float* b, int n) {
        double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
        for (int i = 0; i < n; ++i) { sa += a[i]; sb += b[i]; saa += a[i] * (double)a[i]; sbb += b[i] * (double)b[i]; sab += a[i] * (double)b[i]; }
        const double va = saa - sa * sa / n, vb = sbb - sb * sb / n;
        if (va <= 0 || vb <= 0) return 0;
        return (float)((sab - sa * sb / n) / std::sqrt(va * vb));
    }
    void ordered(const Sig& s, float* out) const {
        for (int i = 0; i < kHist; ++i) out[i] = s.hist[(s.hpos + i) % kHist];
    }
    int probeBin(int b, int k) const {
        static const int off[4] = { -8, -4, 4, 8 };
        return std::max(0, std::min(nw - 1, b + off[k]));
    }
    /** ★★ NOT A CW SIGNAL, AND WHY: a ghost (keyed by a much stronger neighbour — a sidelobe, splatter, key clicks), or
     *  BROADBAND — speech on SSB, a data mode, a carrier sweeping — whose envelope is the same 200–400 Hz away on both
     *  sides. A CW carrier is narrow: its neighbours are noise, or other stations keyed by other hands. (On a contest
     *  weekend the SSB half of the band made dozens of "signals" decoding syllables as E and T.) */
    bool isNotCw(const Sig& s) {
        float a[kHist], b[kHist], db[kHist];
        ordered(s, a);
        int wide = 0;
        for (int k = 0; k < 4; ++k) {
            const int pb = probeBin(s.bin, k);
            if (M[(size_t)pb] < 1.6f * noiseAt(std::max(kGuard, std::min(nw - 1 - kGuard, pb)))) continue;   // ★ only where something is
            for (int i = 0; i < kHist; ++i) b[i] = s.probe[k][(s.hpos + i) % kHist];
            if (std::fabs(corr(a, b, kHist)) > 0.35f) ++wide;
        }
        if (wide >= 2) { ++broadband; return true; }
        return isGhost(s, a, b, db);
    }
    bool isGhost(const Sig& s, float* a, float* b, float* db) {
        bool have = true;
        for (auto& o : sigs) {
            if (o.get() == &s || std::abs(o->bin - s.bin) > 12 || o->hfill < kHist) continue;
            // ★ Only a MUCH stronger neighbour can cast a ghost: 10 dB on the long average.
            if (M[(size_t)o->bin] < 10.0f * M[(size_t)s.bin]) continue;
            if (!have) { ordered(s, a); have = true; }
            ordered(*o, b);
            for (int i = 0; i < kHist; ++i) db[i] = i ? std::fabs(b[i] - b[i - 1]) : 0.0f;
            // ★ Keyed BY the strong signal: its level (a sidelobe, splatter) or its edges (key clicks).
            if (corr(a, b, kHist) > 0.5f || corr(a, db, kHist) > 0.5f) return true;
        }
        return false;
    }
    void dropSig(size_t i, bool keep) {
        Sig& s = *sigs[i];
#ifdef CW_DEBUG
        if (std::getenv("CW_DROPS") && s.confirmed) {
            const Lane& l = s.bestLane();
            std::fprintf(stderr, "DROP id %d t=%.1fs lane %d epc %.2f contrast %.2f oor %d noisy %llu lastMark %.1fs ago hold %d [%s]\n", s.id, hopN * hopSec, s.best,
                         l.recentEpc, l.contrast(), outOfRange(l), (unsigned long long)s.noisySince, (hopN - s.lastMark) * hopSec, s.overHold, s.shown.c_str());
        }
#endif
        // ★ The "heard" list keeps what was worth reading: a callsign, or text that decoded cleanly.
        if (keep && s.confirmed && (!s.call.empty() || s.bestLane().quality >= 0.5f)) {
            gone.push_front(view(s, false));
            if (gone.size() > 300) gone.pop_back();
        }
        if (s.nn) { nnEndWord(s); --nnActive; }   // ★ its last word, then its place for another signal
        sigLog(s, 'D');
        sigs.erase(sigs.begin() + (long)i);
    }
    /** ★★ WHICH LANE IS SHOWN — and the hand-over happens only at a WORD BOUNDARY in both lanes (neither has a character
     *  or a word open, neither is keyed nor holding an over-start), so a speed change that moves a signal from one lane to
     *  another mid-over loses no character and repeats none: the old lane has shown every word up to here, the new one
     *  shows every word from here. Asked every 32 hops; the hand-over itself waits in stepSignal for the boundary. */
    void chooseLane(Sig& s) {
        int b = s.best; float bs = laneScore(s.lane[b]);
        for (int i = 0; i < kLanes; ++i) {
            const float sc = laneScore(s.lane[i]);
            // ★★ THE SPEED SANITY CHECK (V12, 2026-10-29: "52 WPM" and "62 WPM" locks on 80 m): a station with an
            //    established speed does not double or halve it from one word to the next — a lane reading that needs a
            //    much clearer win. (A reply at another speed after a pause is the over's hold, endHold, not this.)
            const float need = jump(s, s.lane[i]) ? 0.25f : 0.08f;
            if (i != s.best && sc > bs + need) { b = i; bs = sc; }    // ★ hysteresis: clearly better
        }
        if (!s.confirmed) { s.best = b; s.pendingBest = -1; return; }
        if (s.overHold) return;
        s.pendingBest = b != s.best ? b : -1;
    }
    /** A lane whose speed is more than twice (or under half) the station's established one. */
    bool jump(const Sig& s, const Lane& l) const {
        if (s.estN < 12 || s.wpmEst <= 0) return false;
        const float w = (float)(1.2 / (l.unit * hopSec)), r = w / s.wpmEst;
        return r > 2.0f || r < 0.5f;
    }
    void beginHold(Sig& s) {
        s.overHold = true; s.holdSince = 0; s.pendingBest = -1;
        for (Lane& l : s.lane) { l.overChars = l.overValid = l.overElems = 0; l.overText.clear(); l.overWords.clear(); }
    }
    void endHold(Sig& s) {
        s.overHold = false;
        int b = s.best; float bs = -1;
        for (int i = 0; i < kLanes; ++i) {
            const Lane& l = s.lane[i];
            if (!l.overChars) continue;
            // ★ This over's own score: real codes, not just E and T, and the lane's timing tight
            float sc = (float)l.overValid / (float)l.overChars * std::min(1.0f, (float)l.overElems / (2.4f * (float)std::max(1u, l.overValid)));
            sc *= std::max(0.4f, std::min(1.0f, 1.0f - (l.markSpread - 0.12f) * 1.5f));
            sc *= smoothingFit(l);
            if (jump(s, l)) sc *= 0.8f;          // ★ the speed sanity check: a doubled speed must win clearly
            if (i == s.best) sc += 0.05f;       // ★ a tie keeps the lane that was shown
            if (sc > bs) { bs = sc; b = i; }
        }
#ifdef CW_DEBUG
        if (std::getenv("CW_HOLD")) for (int i = 0; i < kLanes; ++i) std::fprintf(stderr, "ENDHOLD t=%.1f lane %d%s wpm %.0f over %u/%u/%u [%s]\n", hopN * hopSec, i, i == b ? "*" : " ",
            1.2 / (s.lane[i].unit * hopSec), s.lane[i].overValid, s.lane[i].overChars, s.lane[i].overElems, s.lane[i].overText.c_str());
#endif
        s.best = b;
        Lane& l = s.lane[b];
        // ★ …and what was held is DROPPED if it reads as noise does: mostly E and T (under two elements a character —
        //   text is ≈ 3), or few real codes. Still noisy, the signal stays on hold; the housekeeping drops it in 8 s.
        const bool noise = l.overChars && ((float)l.overElems < 2.0f * (float)std::max(1u, l.overValid) || l.overValid * 10 < l.overChars * 6);
        if (noise) {
            beginHold(s);
            return;
        }
        for (Lane& m : s.lane) appendText(m, m.overText);   // ★ every lane keeps its own whole history
        if (!l.overText.empty()) show(s, l.overText);
        // ★ The over's words count toward spots as they would have live
        std::vector<std::string> keep = l.words;
        std::vector<std::string> w;
        for (auto& x : l.overWords) { w.push_back(x); if (w.size() > 8) w.erase(w.begin()); l.words = w; checkCall(s); }
        l.words = keep;
    }
    bool fastLane(const Lane& l) const { return 1.2 / (l.unit * hopSec) > 35.0; }
    static bool outOfRange(const Lane& l) { return l.unit < l.uLo * 0.8f || l.unit > l.uHi * 1.25f; }
    static bool atWordBoundary(const Lane& l) { return !l.on && !l.wordOpen && l.as.nel == 0 && !l.buffering; }
    void housekeeping() {
        const uint64_t endHops = hopsFor(20.0), tentHops = hopsFor(10.0);
        for (size_t i = 0; i < sigs.size();) {
            Sig& s = *sigs[i];
            // ★ Drift: follow the long average's peak, one bin at a time — ★ only while the signal stands clear of the
            //   noise: in a pause the long average is noise in every bin, and following ITS peaks walked a station two
            //   bins off its own carrier, where it was lost and found again as another signal.
            const float m = M[(size_t)s.bin];
            if (m > 3.0f * noiseAt(s.bin) && s.bin - 1 >= kGuard && M[(size_t)(s.bin - 1)] > 1.15f * m && !nearSignalExcept(s.bin - 1, &s)) --s.bin;
            else if (m > 3.0f * noiseAt(s.bin) && s.bin + 1 < nw - kGuard && M[(size_t)(s.bin + 1)] > 1.15f * m && !nearSignalExcept(s.bin + 1, &s)) ++s.bin;
            chooseLane(s);
            // ★ Ghosts: checked once a signal has a second of history, and every two seconds after.
            if (s.hfill >= kHist && (!s.ghostChecked || hopN - s.lastGhostCheck >= hopsFor(2.0))) {
                s.lastGhostCheck = hopN;
                if (isNotCw(s)) {
                    sigLog(s, 'G');
                    ++ghosts; hold.push_back({ s.bin, hopN + hopsFor(10.0) });
                    dropSig(i, false); continue;
                }
                s.ghostChecked = true;
            }
            // ★★ CONFIRMED: Morse-shaped keying, keyed by nobody stronger. Until then nothing is shown.
            if (!s.confirmed && s.ghostChecked && morseLike(s.bestLane())) confirm(s);
            // ★ A tentative that is plainly not keyed (no lane with contrast after 3 s) goes early, freeing its place.
            bool flat = !s.confirmed && hopN - s.born > hopsFor(3.0);
            if (flat) for (const Lane& l : s.lane) if (!l.onN || !l.offN || l.contrast() >= 2.2) { flat = false; break; }
            // ★★ A SLOW station gets longer to show it is Morse (V12, 2026-10-29: 3554 kHz, 6–10 WPM hand-sent): at 8 WPM with
            //    a straight key's long gaps, ten seconds is 13–16 marks — never the 20 that confirmation asks for, so the
            //    slowest operators on the band were never shown at all. Its keying already looks keyed (two mark
            //    clusters, a clear on/off contrast), so the longer wait costs a few lanes for a few more seconds.
            const Lane& bl = s.bestLane();
            const bool slowKeyed = bl.markSep && bl.contrast() >= 3.0 && bl.unit > dotHops(14.0f);
            if (!s.confirmed && (flat || hopN - s.born > (slowKeyed ? hopsFor(24.0) : tentHops))) {
#ifdef CW_DEBUG
                if (std::getenv("CW_RUNS") && std::abs(offsetOf(w0 + s.bin) - std::atof(std::getenv("CW_RUNS"))) < 30)
                    for (int q = 0; q < kLanes; ++q) {
                        const Lane& l = s.lane[q];
                        std::fprintf(stderr, "drop %d lane %d%s: marks %d valid %u/%u epc %.2f sep %d ratio %.2f spread %.2f wpm %.1f contrast %.2f q %.2f score %.2f [%.60s]\n",
                            s.id, q, q == s.best ? "*" : " ", l.nMarks, l.valid, l.chars, l.valid ? (double)l.elems / l.valid : 0.0, l.markSep,
                            l.dashC / std::max(1e-3f, l.dotC), l.markSpread, 1.2 / (l.unit * hopSec), l.contrast(), l.quality, laneScore(l), l.text.c_str());
                    }
#endif
                if (sigLogOn()) sigLog(s, flat ? 'F' : 'T', morseWhy(s.bestLane()) | (s.ghostChecked ? 0u : 0x8000u));
                {
                    static const bool wl = std::getenv("VIBE_CW_WORDLOG") != nullptr;
                    if (wl && !flat) for (const auto& w : readTentative(s)) std::fprintf(stderr, "WT,%lld,%d,%.0f,%lld,%s\n", (long long)now(), s.id, rfNow(s), (long long)(s.firstMs), w.c_str());
                }
                ++tentDropped; hold.push_back({ s.bin, hopN + hopsFor(3.0) }); dropSig(i, false); continue;
            }
            // ★★ A confirmed signal that has STOPPED looking like Morse — its station went, and what is left in the bin is
            //    noise making E and T — is gone after 8 s of it, not kept decoding noise for ever (noise always "keys").
            if (s.confirmed) {
                const Lane& l = s.bestLane();
                const bool noisy = l.recentEpc < (fastLane(l) ? 2.2f : 1.9f) || l.contrast() < 2.0 || outOfRange(l)
                                 || (fastLane(l) && l.lmAvg > 6.0f);
                if (!noisy) s.noisySince = 0;
                else if (!s.noisySince) s.noisySince = hopN;
                else if (hopN - s.noisySince > hopsFor(8.0)) { finish(s, s.best); dropSig(i, true); continue; }
            }
            if (hopN - s.lastMark > endHops) {
                finish(s, s.best);
                dropSig(i, true); continue;
            }
            ++i;
        }
        // ★ Two signals on one carrier (one drifted onto the other, or both sides of its peak): the weaker goes. One bin
        //   apart is always one carrier; two bins apart is one only if they are keyed alike — two real signals 94 Hz apart
        //   are two peaks and are kept.
        for (size_t i = 0; i < sigs.size(); ++i)
            for (size_t k = i + 1; k < sigs.size(); ++k)
                if (sameCarrier(*sigs[i], *sigs[k])) {
                    const bool iWins = sigs[i]->confirmed != sigs[k]->confirmed ? sigs[i]->confirmed
                                     : M[(size_t)sigs[i]->bin] >= M[(size_t)sigs[k]->bin];
                    finish(*sigs[iWins ? k : i], sigs[iWins ? k : i]->best);
                    dropSig(iWins ? k : i, true);
                    --k; if (!iWins) { --i; break; }
                }
        hold.erase(std::remove_if(hold.begin(), hold.end(), [&](const HoldOff& h) { return h.until <= hopN; }), hold.end());
        const int64_t t = now();
        while (!gone.empty() && t - gone.back().lastMs > (int64_t)cfg.keepGoneSec * 1000) gone.pop_back();
    }
    bool sameCarrier(const Sig& a, const Sig& b) const {
        const int d = std::abs(a.bin - b.bin);
        if (d <= 1) return true;
        if (d > 2 || a.hfill < kHist || b.hfill < kHist) return false;
        float x[kHist], y[kHist]; ordered(a, x); ordered(b, y);
        return corr(x, y, kHist) > 0.8f;
    }
    bool nearSignalExcept(int b, const Sig* me) const {
        for (auto& s : sigs) if (s.get() != me && std::abs(s->bin - b) <= 1) return true;
        return false;
    }
    SignalView view(const Sig& s, bool active) const {
        SignalView v;
        const Lane& l = s.bestLane();
        v.id = s.id; v.offsetHz = preciseOffset(s); v.wpm = wpmOf(s); v.snrDb = snrOf(s); v.quality = l.quality;
        wpmRange(s, v.wpm, v.wpmLo, v.wpmHi);
        v.firstMs = s.firstMs; v.lastMs = s.lastMs; v.call = s.call; v.text = s.shown; v.active = active; v.chars = l.valid;
        return v;
    }
};

Skimmer::Skimmer(const Config& c) : d_(new Impl) { d_->owner = this; d_->init(c); }
Skimmer::~Skimmer() = default;

void Skimmer::feedReal(const float* x, int n) {
    Impl& d = *d_;
    if (d.cfg.complexIn) return;
    for (int i = 0; i < n;) {
        const int take = std::min(n - i, d.H - d.staged);
        std::memcpy(d.stage.data() + d.staged, x + i, (size_t)take * sizeof(float));
        d.staged += take; i += take;
        if (d.staged == d.H) {
            std::memmove(d.in.data(), d.in.data() + d.H, (size_t)(d.N - d.H) * sizeof(float));
            std::memcpy(d.in.data() + (d.N - d.H), d.stage.data(), (size_t)d.H * sizeof(float));
            d.staged = 0;
            d.doHop();
        }
    }
}
void Skimmer::feedIq(const std::complex<float>* x, int n) {
    Impl& d = *d_;
    if (!d.cfg.complexIn) return;
    const float* f = reinterpret_cast<const float*>(x);
    for (int i = 0; i < n;) {
        const int take = std::min(n - i, d.H - d.staged);
        std::memcpy(d.stage.data() + 2 * d.staged, f + 2 * i, (size_t)take * 2 * sizeof(float));
        d.staged += take; i += take;
        if (d.staged == d.H) {
            std::memmove(d.in.data(), d.in.data() + 2 * d.H, (size_t)(d.N - d.H) * 2 * sizeof(float));
            std::memcpy(d.in.data() + 2 * (d.N - d.H), d.stage.data(), (size_t)d.H * 2 * sizeof(float));
            d.staged = 0;
            d.doHop();
        }
    }
}

std::vector<SignalView> Skimmer::signals(bool includeGone) const {
    std::vector<SignalView> v;
    for (auto& s : d_->sigs) if (s->confirmed) v.push_back(d_->view(*s, true));
    std::sort(v.begin(), v.end(), [](const SignalView& a, const SignalView& b) { return a.snrDb > b.snrDb; });
    if (includeGone) for (auto& g : d_->gone) v.push_back(g);
    return v;
}
bool Skimmer::signal(int id, SignalView& out) const {
    for (auto& s : d_->sigs) if (s->id == id && s->confirmed) { out = d_->view(*s, true); return true; }
    return false;
}
void Skimmer::setStartUtcMs(int64_t ms) { d_->startMs = ms - (int64_t)std::llround((double)d_->hopN * d_->hopSec * 1000.0); }
int64_t Skimmer::nowMs() const { return d_->now(); }
int Skimmer::fftSize() const { return d_->N; }
int Skimmer::hop() const { return d_->H; }
double Skimmer::binHzActual() const { return d_->binHz; }
double Skimmer::hopSec() const { return d_->hopSec; }
int Skimmer::binsSearched() const { return d_->nw - 2 * kGuard; }
uint64_t Skimmer::hops() const { return d_->hopN; }
int Skimmer::tracked() const { return (int)d_->sigs.size(); }
int Skimmer::confirmed() const { int n = 0; for (auto& s : d_->sigs) n += s->confirmed; return n; }
uint64_t Skimmer::ghostsDropped() const { return d_->ghosts; }
uint64_t Skimmer::broadbandDropped() const { return d_->broadband; }
uint64_t Skimmer::tentativesDropped() const { return d_->tentDropped; }
uint64_t Skimmer::bustsHeld() const { return d_->bustsHeld; }
double Skimmer::noiseCalibration() const {
    double sum = 0; int n = 0;
    for (int i = kGuard; i < d_->nw - kGuard; ++i) { sum += d_->M[(size_t)i] / (d_->F[(size_t)i] * kFloorBias); ++n; }
    return n ? sum / n : 0.0;
}

} // namespace cw
} // namespace vibe
