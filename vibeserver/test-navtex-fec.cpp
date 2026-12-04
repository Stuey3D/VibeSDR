// test-navtex-fec.cpp — the NAVTEX (CCIR 476 / SITOR-B FEC) receiver's character layer, bit by bit (audit 2026-10-04,
// rows 11-13; rewritten 2026-10-05; b101 12-02 for the clean-room NavtexRx, decoders/navtex_rx.h).
//
// ★★ WHY. SITOR-B sends every character twice — the DX copy, then the RX copy five slots later — and the decoder's
//    whole job is to find which slots are which and use one copy to repair the other. These drive NavtexRx::pushBit
//    with exact bit streams built the way a transmitter builds them (ITU-R M.476: DX of character i in slot 2i, its RX
//    copy five character positions later, phasing 1 / α in the DX / RX positions), each bit a SOFT value
//    (+1 mark, -1 space, smaller = less sure), so every failure is one corrupted word and the expected text is known
//    to the character. Covered:
//     · the lock: from phasing, one slot late, MID-MESSAGE with no phasing at all, inverted tones, and never on noise
//       (the old rule — four valid words in a row — locks on random bits: 27 % of 7-bit words are valid);
//     · a phasing code misread in either copy does not swap DX and RX (row 12); a real phasing run in the other
//       parity (after a slip) is followed;
//     · FEC: either copy lost; both lost → '_' (and only in text); the most likely word over the two copies' summed soft
//       values (a 5-mark or a 3-mark word repaired either way, two weak wrong bits in both copies), and two valid
//       copies that disagree settled by their soft bits; with the ML step switched off, those print '_';
//     · FIGS BEL prints an apostrophe (row 13); the per-message clean / repaired / lost counts.
//     · ★★ 12-04 THE END OF A TRANSMISSION (Istanbul, 4209 kHz: every message PARTIAL at 20 dB, "NNN" + "[end lost]"):
//       back to back into the next message's phasing — the whole NNNN kept, each message ended once; a station that
//       sends only NNN before the next phasing — ended all the same, nothing invented; NNN inside the text — not an end;
//       on AUDIO, the carrier dropping straight after the last character's DX copy into silence — the last characters
//       printed from that single copy (NNNN whole), while a transmission cut off mid-text is still not ended.
#include "decoders/navtex_rx.h"
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace vibe;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }

// code -> char, from the ITU-R M.476 table (rows of 16) — the test's own copy, independent of the decoder's
static const char* LT = "________________" "_______J___F_CK_" "_______W___Y_PQ_" "_____G___MX_V___"
                        "_______A___S_IU_" "___D_RE__N__ ___" "___Z_L___H__\n___" "_OB_T___\r_______";
static const char* FG = "________________" "_______'___!_:(_" "_______2___6_01_" "_____&___./_;___"
                        "_______-___\x07_87_" "___$_43__,__ ___" "___\"_)___#__\n___" "_9?_5___\r_______";
static const uint8_t LTRS = 0x5A, FIGS = 0x36, ALPHA = 0x0F, REP = 0x66, CHAR32 = 0x6A;

static int find(const char* t, char c) { for (int i = 0; i < 128; i++) if (t[i] == c && c != '_') return i; return -1; }
static std::vector<uint8_t> encode(const std::string& text) {
    std::vector<uint8_t> v{LTRS}; bool fig = false;
    for (char c : text) {
        const int l = find(LT, c), f = find(FG, c);
        if (c == ' ' || c == '\r' || c == '\n') v.push_back((uint8_t)l);
        else if (l >= 0 && !fig) v.push_back((uint8_t)l);
        else if (f >= 0 && fig) v.push_back((uint8_t)f);
        else if (f >= 0) { v.push_back(FIGS); v.push_back((uint8_t)f); fig = true; }
        else { v.push_back(LTRS); v.push_back((uint8_t)l); fig = false; }
    }
    return v;
}
/** As a transmitter sends it: phasing pairs (DX 0x66, RX 0x0F), then DX of code i in slot 2i, its RX in slot 2i + 5. */
static std::vector<uint8_t> fec(const std::vector<uint8_t>& c, int phasing) {
    std::vector<uint8_t> s;
    for (int i = 0; i < phasing; i++) { s.push_back(REP); s.push_back(ALPHA); }
    for (size_t i = 0; i < c.size(); i++) { s.push_back(c[i]); s.push_back(i >= 2 ? c[i - 2] : ALPHA); }
    s.push_back(CHAR32); s.push_back(c[c.size() - 2]); s.push_back(CHAR32); s.push_back(c.back());
    return s;
}
static size_t dxSlot(int phasing, size_t i) { return 2 * phasing + 2 * i; }
static size_t rxSlot(int phasing, size_t i) { return 2 * phasing + 2 * i + 5; }

/** Slots → soft bits, least significant bit first (+1 mark). Then phasing after, so the last characters flush. */
static std::vector<double> bits(const std::vector<uint8_t>& slots, int tail = 20) {
    std::vector<double> b;
    auto put = [&](uint8_t c) { for (int i = 0; i < 7; i++) b.push_back((c >> i & 1) ? 1.0 : -1.0); };
    for (uint8_t c : slots) put(c);
    for (int i = 0; i < tail; i++) { put(REP); put(ALPHA); }
    return b;
}
/** Overwrite the soft bits of one slot (7 values). */
static void setSlot(std::vector<double>& b, size_t slot, const double (&v)[7]) { for (int i = 0; i < 7; i++) b[slot * 7 + i] = v[i]; }
static void softWord(uint8_t code, double mag, double (&out)[7]) { for (int i = 0; i < 7; i++) out[i] = (code >> i & 1) ? mag : -mag; }

struct Run { std::string text; NavtexRx::Counts total, last; bool inverted = false; int lockedAt = -1;
             int ends = 0; NavtexRx::Counts ended; std::string textAtEnd; };
static Run decode(const std::vector<double>& b, size_t from = 0, const NavtexOptions& o = NavtexOptions()) {
    NavtexRx rx(48000, 500, 170, 100, false, o);
    Run r;
    rx.onChar = [&](char32_t c) { r.text += (char)c; };
    // ★ 2026-10-05: what the host sends as op 0x07 — once per NNNN, after its last N has been printed.
    rx.onMessageEnd = [&](const NavtexRx::Counts& c) { r.ends++; r.ended = c; r.textAtEnd = r.text; };
    for (size_t i = from; i < b.size(); i++) {
        rx.pushBit(b[i]);
        if (r.lockedAt < 0 && rx.stateNow() == NavtexRx::ReadData) r.lockedAt = (int)(i - from);
    }
    r.total = rx.total; r.last = rx.lastMessage; r.inverted = rx.invertedNow();
    return r;
}
static std::string show(std::string s) {
    std::string o; for (char c : s) { if (c == '\r') o += "\\r"; else if (c == '\n') o += "\\n"; else if (c == 7) o += "<BEL>"; else o += c; }
    return o;
}

int main() {
    const std::string msg = "ZCZC GA42\r\nWIND SW 6 TO 8, GUSTS 45KT (ROUGH)\r\nPOSN 51-23.4N 001-45.2E\r\nNNNN\r\n";
    const int P = 20;
    const auto codes = encode(msg);
    const auto slots = fec(codes, P);
    const auto clean = bits(slots);
    // the code that prints the 'S' of "SW" — the message's first S, a letter in the middle of a line
    size_t iS = 0;
    for (size_t i = 0; i < codes.size(); i++) if (codes[i] == find(LT, 'S')) { iS = i; break; }
    double w[7], w2[7];

    std::printf("── 1. the lock ──\n");
    { const Run r = decode(clean); ok(r.text == msg, "clean stream decodes exactly: " + show(r.text.substr(0, 40)) + "…");
      ok(r.last.clean > 60 && r.last.repaired == 0 && r.last.failed == 0, "...the message counted all clean (" + std::to_string(r.last.clean) + ")");
      ok(r.ends == 1 && r.ended.clean == r.last.clean && r.ended.repaired == 0 && r.ended.failed == 0,
         "...onMessageEnd fired once, with the message's counts (the host's 0x07)");
      ok(r.textAtEnd.size() >= 4 && r.textAtEnd.compare(r.textAtEnd.size() - 4, 4, "NNNN") == 0,
         "...AFTER the NNNN reached onChar, so the box has closed the message it belongs to"); }
    { const Run r = decode(clean, 7);   // one slot late: the first slot seen is an RX slot
      ok(r.text == msg, "starting one slot late (an RX slot first): exact"); }
    { const Run r = decode(clean, 3);   // and mid-word
      ok(r.text == msg, "starting three bits into a word: exact"); }
    { // ★ MID-MESSAGE, no phasing at all: join at the DX copy of character 20
      const size_t from = dxSlot(P, 20) * 7; const Run r = decode(clean, from);
      const bool suffix = r.text.size() <= msg.size() && msg.compare(msg.size() - r.text.size(), r.text.size(), r.text) == 0;
      ok(suffix && r.text.size() + 30 >= msg.size() - 18,
         "joining mid-message (no phasing) prints the rest exactly, phase and all: …" + show(r.text.substr(0, 24)));
      ok(r.lockedAt >= 0 && r.lockedAt <= 110, "...locked " + std::to_string(r.lockedAt) + " bits in (one second is 100)"); }
    { auto inv = clean; for (double& v : inv) v = -v;
      const Run r = decode(inv); ok(r.text == msg && r.inverted, "inverted tones: found the polarity itself, exact"); }
    { // ★ NOISE NEVER LOCKS: 10 minutes of random soft bits
      std::mt19937 g(5); std::normal_distribution<double> n(0, 1);
      std::vector<double> noise(60000); for (double& v : noise) v = n(g);
      const Run r = decode(noise); ok(r.lockedAt < 0 && r.text.empty(), "10 minutes of noise: no lock, nothing printed ("
                                      + std::to_string(r.text.size()) + " chars)"); }

    std::printf("── 2. one copy lost: the other repairs it ──\n");
    { auto b = clean; softWord(0x00, 1, w); setSlot(b, rxSlot(P, iS), w);
      const Run r = decode(b); ok(r.text == msg, "RX copy unreadable → repaired from the DX copy");
      ok(r.last.repaired == 1 && r.last.failed == 0, "...counted as repaired");
      ok(r.ends == 1 && r.ended.repaired == 1, "...and onMessageEnd carries the repair"); }
    { auto b = clean; softWord(0x00, 1, w); setSlot(b, dxSlot(P, iS), w);
      const Run r = decode(b); ok(r.text == msg, "DX copy unreadable → the RX copy prints");
      ok(r.last.repaired == 0, "...and the DX slot is not counted at all"); }

    std::printf("── 3. row 12: one misread word that is a PHASING code does not swap DX and RX ──\n");
    for (uint8_t bad : { REP, ALPHA })
        for (bool rxCopy : { true, false }) {
            auto b = clean; softWord(bad, 1, w); setSlot(b, rxCopy ? rxSlot(P, iS) : dxSlot(P, iS), w);
            const Run r = decode(b);
            ok(r.text == msg, std::string(rxCopy ? "RX" : "DX") + " copy misread as " + (bad == REP ? "0x66" : "0x0F") + " → still exact");
        }
    { // a message, then a second one whose phasing arrives in the OPPOSITE slot parity (as after a slip)
      auto s = slots; s.push_back(CHAR32); const auto two = fec(encode("ZCZC GB17\r\nNNNN\r\n"), P);
      s.insert(s.end(), two.begin(), two.end());
      const Run r = decode(bits(s)); ok(r.text == msg + "ZCZC GB17\r\nNNNN\r\n", "a later phasing run in the other parity re-phases");
    }

    std::printf("── 4. both copies lost → '_' (ITU-R M.476), in text only ──\n");
    { auto b = clean; softWord(0x00, 1, w); setSlot(b, rxSlot(P, iS), w); setSlot(b, dxSlot(P, iS), w);
      std::string want = msg; want[want.find("SW")] = '_';
      const Run r = decode(b); ok(r.text == want, "prints " + show(r.text.substr(10, 12)));
      ok(r.last.failed == 1, "...and counts one lost"); }
    { auto b = clean; softWord(0x00, 1, w); setSlot(b, rxSlot(P, 0) - 4, w); setSlot(b, rxSlot(P, 0) - 9, w);   // an RX slot and its DX
      const Run r = decode(b); ok(r.text == msg, "...but a lost word in PHASING prints nothing"); }

    std::printf("── 5. soft FEC ──\n");
    const uint8_t S = codes[iS];
    for (bool ml : { true, false }) {   // the most likely word over both copies — and, switched off, '_' for each
      NavtexOptions o; o.mlFec = ml; const std::string tag = ml ? "  [ML]" : "  [ML off]";
      auto want = [&](bool repairable) { std::string t = msg; if (!ml && repairable) t[t.find("SW")] = '_'; return t; };
      { // both copies one bit wrong, different bits, weakly: the sum is right
        auto b = clean; softWord(S, 1, w); softWord(S, 1, w2);
        w[0] = -w[0] * 0.3; w2[3] = -w2[3] * 0.3;                 // RX: bit 0 flipped weakly; DX: bit 3 flipped weakly
        setSlot(b, rxSlot(P, iS), w); setSlot(b, dxSlot(P, iS), w2);
        const Run r = decode(b, 0, o); ok(r.text == want(true), "both copies one bit wrong (different bits): the two summed are right" + tag); }
      { // RX with a SPACE read weakly as MARK (5 marks), DX lost
        auto b = clean; softWord(S, 1, w);
        int sp = -1; for (int i = 0; i < 7; i++) if (!(S >> i & 1)) { sp = i; break; }
        w[sp] = 0.2;                                               // a weak mark where a space was sent
        setSlot(b, rxSlot(P, iS), w); softWord(0x00, 1, w2); setSlot(b, dxSlot(P, iS), w2);
        const Run r = decode(b, 0, o); ok(r.text == want(true), "5 marks (a weak extra mark), DX lost: the weakest mark flipped back" + tag); }
      { // RX with a MARK read weakly as SPACE (3 marks), DX lost
        auto b = clean; softWord(S, 1, w);
        int mk = -1; for (int i = 0; i < 7; i++) if (S >> i & 1) { mk = i; break; }
        w[mk] = -0.2;
        setSlot(b, rxSlot(P, iS), w); softWord(0x00, 1, w2); setSlot(b, dxSlot(P, iS), w2);
        const Run r = decode(b, 0, o); ok(r.text == want(true), "3 marks (a weak missing mark), DX lost: the weakest space flipped back" + tag); }
      { // two mark bits weak and wrong in BOTH copies: 2 marks each; the best word is still S
        auto b = clean; softWord(S, 1, w); softWord(S, 1, w2);
        int m1 = -1, m2 = -1; for (int i = 0; i < 7; i++) if (S >> i & 1) { if (m1 < 0) m1 = i; else if (m2 < 0) m2 = i; }
        w[m1] = w[m2] = -0.2; w2[m1] = w2[m2] = -0.3;
        setSlot(b, rxSlot(P, iS), w); setSlot(b, dxSlot(P, iS), w2);
        const Run r = decode(b, 0, o);
        ok(r.text == want(true), std::string(ml ? "two weak wrong bits in both copies: recovered" : "two weak wrong bits in both copies: '_'") + tag); }
    }
    { // ★ two VALID copies that disagree: a burst turned the RX copy into another letter (two weak bits); DX is sure
      auto b = clean; softWord(S, 1, w);
      int mk = -1, sp = -1; for (int i = 0; i < 7; i++) { if ((S >> i & 1) && mk < 0) mk = i; if (!(S >> i & 1) && sp < 0) sp = i; }
      w[mk] = -0.3; w[sp] = 0.3;                                 // still 4 marks: a valid, WRONG word
      setSlot(b, rxSlot(P, iS), w);
      const Run r = decode(b); ok(r.text == msg, "RX copy a different VALID letter (weak bits), DX sure: the DX copy wins"); }

    std::printf("── 6. row 13: BEL ──\n");
    { const std::string m = "ZCZC GA43\r\n\x07NNNN\r\n";
      const Run r = decode(bits(fec(encode(m), P)));
      ok(r.text.find('\x07') == std::string::npos, "no BEL (0x07) in the output: " + show(r.text));
      ok(r.text == "ZCZC GA43\r\n'NNNN\r\n", "printed as an apostrophe (French NAVTEX uses it so)"); }

    std::printf("── 7. beta96: the decode-quality split (clean / FEC / lost + copies disagreed) — display only ──\n");
    {
      auto split = [](const NavtexRx::Counts& c) {
          const unsigned long n = c.clean + c.repaired + c.failed;
          return std::to_string(c.agreed) + " clean · " + std::to_string(c.clean + c.repaired - c.agreed) + " FEC · "
               + std::to_string(c.failed) + " lost · " + std::to_string(c.disagreed) + " disagreed (of " + std::to_string(n) + ")"; };
      const Run r0 = decode(clean);
      const unsigned long n0 = r0.last.clean + r0.last.repaired + r0.last.failed;
      ok(r0.last.agreed == n0 && r0.last.disagreed == 0, "clean stream: every character both copies agreeing — " + split(r0.last));
      // single-copy errors: RX lost on one character, DX lost on another → 2 FEC, the rest clean
      size_t iW = 0; for (size_t i = iS + 1; i < codes.size(); i++) if (codes[i] == find(LT, 'W')) { iW = i; break; }
      { auto b = clean; softWord(0x00, 1, w); setSlot(b, rxSlot(P, iS), w); setSlot(b, dxSlot(P, iW), w);
        const Run r = decode(b);
        ok(r.text == msg, "one RX copy and one DX copy unreadable: text exact");
        ok(r.last.agreed == n0 - 2 && r.last.clean + r.last.repaired - r.last.agreed == 2 && r.last.failed == 0 && r.last.disagreed == 0,
           "...2 FEC, 0 lost, 0 disagreed — " + split(r.last));
        ok(r.ended.agreed == r.last.agreed, "...and onMessageEnd carries the split (the host's 0x07)"); }
      // both copies lost → 1 lost
      { auto b = clean; softWord(0x00, 1, w); setSlot(b, rxSlot(P, iS), w); setSlot(b, dxSlot(P, iS), w);
        const Run r = decode(b);
        ok(r.last.failed == 1 && r.last.agreed == n0 - 1 && r.last.clean + r.last.repaired - r.last.agreed == 0,
           "both copies lost: 1 lost, nothing FEC — " + split(r.last)); }
      // ★ disagreement: RX a different VALID word, weakly; DX sure → printed from DX: FEC, and counted disagreed
      { auto b = clean; softWord(S, 1, w);
        int mk = -1, sp = -1; for (int i = 0; i < 7; i++) { if ((S >> i & 1) && mk < 0) mk = i; if (!(S >> i & 1) && sp < 0) sp = i; }
        w[mk] = -0.3; w[sp] = 0.3; setSlot(b, rxSlot(P, iS), w);
        const Run r = decode(b);
        ok(r.text == msg && r.last.disagreed == 1 && r.last.agreed == n0 - 1 && r.last.failed == 0,
           "copies disagree (RX valid but wrong, weak): DX printed, 1 disagreed, counted FEC — " + split(r.last)); }
      // ★ disagreement the other way: DX a different valid word, weakly; RX sure → RX printed, still 1 disagreed + FEC
      { auto b = clean; softWord(S, 1, w);
        int mk = -1, sp = -1; for (int i = 0; i < 7; i++) { if ((S >> i & 1) && mk < 0) mk = i; if (!(S >> i & 1) && sp < 0) sp = i; }
        w[mk] = -0.3; w[sp] = 0.3; setSlot(b, dxSlot(P, iS), w);
        const Run r = decode(b);
        ok(r.text == msg && r.last.disagreed == 1 && r.last.agreed == n0 - 1 && r.last.clean == n0,
           "copies disagree (DX valid but wrong): RX printed (still 'clean' to the lock), split says 1 FEC + 1 disagreed — " + split(r.last)); }
      // ★ the split is DISPLAY ONLY: text and the old counts identical with it (nothing reads it back)
      { auto b = clean; softWord(0x00, 1, w); setSlot(b, rxSlot(P, iS), w);
        const Run r = decode(b);
        ok(r.last.repaired == 1 && r.last.failed == 0 && r.last.clean == n0 - 1, "the old clean/repaired/lost counts are unchanged"); }
    }

    std::printf("── 8. ★★ 12-04 the end of a transmission (Istanbul 4209 kHz: \"NNN\" + [end lost] on every message) ──\n");
    {
      // the slots of a message WITHOUT the RX tail: the last DX copy is the last slot (its RX copy, and the two before
      // it, never sent) — what follows takes the RX positions from here on
      auto bare = [&](const std::string& m) {
          const auto c = encode(m); std::vector<uint8_t> s;
          for (int i = 0; i < P; i++) { s.push_back(REP); s.push_back(ALPHA); }
          for (size_t i = 0; i < c.size(); i++) { s.push_back(c[i]); s.push_back(i >= 2 ? c[i - 2] : ALPHA); }
          s.pop_back();                                   // ends on the last character's DX copy
          return s; };
      const std::string m1 = "ZCZC MA66\r\nDENIZCILERE DUYURULUR\r\nNNNN\r\n", m2 = "ZCZC MA58\r\nKARADENIZ\r\nNNNN\r\n";
      { // back to back: the next message's phasing straight after the last DX copy, in step (its RX tail never sent)
        auto s = bare(m1); s.push_back(ALPHA); const auto two = fec(encode(m2), P); s.insert(s.end(), two.begin(), two.end());
        const Run r = decode(bits(s));
        ok(r.text == m1 + m2, "back to back into the next phasing: both messages whole, NNNN kept — " + show(r.text.substr(30, 30)));
        ok(r.ends == 2, "...each ended once (" + std::to_string(r.ends) + " ends)"); }
      { // ★ ISTANBUL: only NNN before the next message's phasing — the fourth N is not on the air
        const std::string a = "ZCZC MA66\r\nDENIZCILERE DUYURULUR\r\nNNN\r\n";
        auto s = bare(a); s.push_back(ALPHA); const auto two = fec(encode(m2), P); s.insert(s.end(), two.begin(), two.end());
        const Run r = decode(bits(s));
        ok(r.text == a + m2, "a station that sends only NNN: the text as received, no N invented — " + show(r.text.substr(30, 24)));
        ok(r.ends == 2, "...yet each message ended once — the NNN one when the phasing came (" + std::to_string(r.ends) + ")");
        // the end arrived before the second message began: its counts are the first message's
        NavtexRx rx(48000, 500, 170, 100, false); std::string t; int ends = 0; size_t atEnd = 0;
        rx.onChar = [&](char32_t c) { t += (char)c; };
        rx.onMessageEnd = [&](const NavtexRx::Counts& c) { if (!ends++) atEnd = t.size(); ok(ends > 1 || (c.clean > 20 && c.failed == 0), "...the NNN message's own counts (" + std::to_string(c.clean) + " clean)"); };
        for (double v : bits(s)) rx.pushBit(v);
        ok(atEnd == a.size(), "...and it ended before anything of the next message printed (at " + std::to_string(atEnd) + " of " + std::to_string(a.size()) + ")"); }
      { // NNN that is not a line of its own, or more text after it: no end
        const std::string a = "ZCZC MA67\r\nANNN BIR\r\nNNN X\r\nY\r\n";
        auto s = bare(a); s.push_back(ALPHA); for (int i = 0; i < 20; i++) { s.push_back(REP); s.push_back(ALPHA); }
        const Run r = decode(bits(s));
        ok(r.text == a && r.ends == 0, "NNN inside a line, or with text after it, then phasing: no end (" + std::to_string(r.ends) + ")"); }

      // ── on AUDIO: the carrier drops straight after the last character's DX copy, into silence ──
      auto audio = [](const std::vector<uint8_t>& slots, double silenceSec) {
          const double FS = 48000, A = 0.02, sd = 2 * A * std::pow(10, -30.0 / 20);
          std::mt19937 g(7); std::normal_distribution<double> n(0, 1);
          std::vector<int16_t> out; double ph = 0, acc = 0;
          for (int i = 0; i < 4800; i++) out.push_back((int16_t)std::lround(sd * n(g) * 32767));   // 0.1 s of band noise first
          for (size_t k = 0; k < slots.size() * 7; k++) {
              const bool mark = slots[k / 7] >> (k % 7) & 1;
              acc += FS / 100; const int ns = (int)acc; acc -= ns;
              for (int i = 0; i < ns; i++) {
                  ph += 2 * M_PI * (mark ? 585.0 : 415.0) / FS; if (ph > 2 * M_PI) ph -= 2 * M_PI;
                  out.push_back((int16_t)std::lround(std::max(-1.0, std::min(1.0, A * std::sin(ph) + sd * n(g))) * 32767));
              }
          }
          out.resize(out.size() + (size_t)(silenceSec * FS), 0);   // ★ the input falls SILENT: no carrier, no noise
          return out; };
      auto run = [](const std::vector<int16_t>& a, int& ends, NavtexRx::Counts& last) {
          NavtexRx rx(48000, 500, 170, 100, false); std::string t; ends = 0;
          rx.onChar = [&](char32_t c) { t += (char)c; };
          rx.onMessageEnd = [&](const NavtexRx::Counts& c) { ends++; last = c; };
          for (size_t i = 0; i < a.size(); i += 960) rx.process(&a[i], (int)std::min<size_t>(960, a.size() - i));
          return t; };
      { int ends = 0; NavtexRx::Counts last;
        const std::string t = run(audio(bare(m1), 1.0), ends, last);
        ok(t.size() >= 12 && t.compare(t.size() - 8, 8, "\r\nNNNN\r\n") == 0, "audio, carrier gone after the last DX copy: the end prints from its single copy — …" + show(t.substr(t.size() > 16 ? t.size() - 16 : 0)));
        ok(ends == 1 && last.repaired >= 1 && last.failed == 0, "...the message ended once, its last N counted repaired (one copy) (" + std::to_string(last.repaired) + ")"); }
      { // a GENUINE cut-off: the carrier gone in mid-text — what came prints, but the message is NOT ended
        const auto full = bare(m1); std::vector<uint8_t> cut(full.begin(), full.begin() + (long)(2 * P + 2 * 20));
        int ends = 0; NavtexRx::Counts last;
        const std::string t = run(audio(cut, 1.0), ends, last);
        ok(t.find("NNN") == std::string::npos && ends == 0 && t.size() > 14 && m1.compare(0, t.size(), t) == 0,
           "audio, carrier gone mid-text: printed as far as it came, once (no relock reprint in the silence), never ended (" + show(t) + ")"); }
    }

    if (fails) { std::printf("  %d FAILED\n", fails); return 1; }
    std::printf("  all passed\n");
    return 0;
}
