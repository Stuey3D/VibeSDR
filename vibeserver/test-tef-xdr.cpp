// test-tef-xdr.cpp — the TEF6686 XDR codec (tef_xdr.h): every line shape seen on the real receiver (the RX888 Beast,
// 2026-12-06), the command builders, and RDS groups re-encoded into bits and decoded by our own RdsDecoder.
// Build: see scripts/run-tests.sh (test-tef-xdr: vibedsp/rds.cpp beside it).
#include "tef_xdr.h"
#include "vibedsp.h"
#include <cstdio>
#include <string>
#include <vector>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

struct Got { std::string ps, rt; int pi = -1; int ecc = -1; };
static void cbPs(void* ctx, uint16_t, const char* s) { static_cast<Got*>(ctx)->ps = s; }
static void cbRt(void* ctx, const char* s) { static_cast<Got*>(ctx)->rt = s; }
static void cbPi(void* ctx, uint16_t pi) { static_cast<Got*>(ctx)->pi = pi; }
static void cbEcc(void* ctx, uint16_t, uint8_t e) { static_cast<Got*>(ctx)->ecc = e; }

int main() {
    using namespace tef;
    Line L;
    // ── lines exactly as the Beast's TEF sent them ──
    CHECK(parseLine("OK", L) && L.kind == Kind::Ok);
    CHECK(parseLine("T96100", L) && L.kind == Kind::Freq && L.value == 96100);
    CHECK(parseLine("T639\r", L) && L.kind == Kind::Freq && L.value == 639);
    CHECK(parseLine("G11", L) && L.kind == Kind::EqIms && L.eq && L.ims);
    CHECK(parseLine("G10", L) && L.kind == Kind::EqIms && L.eq && !L.ims);
    CHECK(parseLine("M1", L) && L.kind == Kind::Mode && L.value == 1);
    CHECK(parseLine("Ss37.7,2,4,236", L) && L.kind == Kind::Signal && L.stereo && !L.forcedMono
          && L.level > 37.69 && L.level < 37.71 && L.wam == 2 && L.usn == 4 && L.bwKhz == 236);
    CHECK(parseLine("Sm12.3,0,15,8", L) && L.kind == Kind::Signal && !L.stereo && L.bwKhz == 8);
    CHECK(parseLine("SM40.0,1,1,311", L) && L.kind == Kind::Signal && !L.stereo && L.forcedMono);
    CHECK(parseLine("Ss-3.5,9,9,56", L) && L.kind == Kind::Signal && L.level < -3.4);
    // ★★★ the firmware's own negative format (each part truncated with its own sign) — seen on empty channels
    CHECK(parseLine("Sm-9.-1,0,40,236", L) && L.kind == Kind::Signal && L.level < -9.09 && L.level > -9.11 && L.usn == 40 && L.bwKhz == 236);
    CHECK(parseLine("Sm0.-5,1,2,3", L) && L.level < -0.49 && L.level > -0.51 && L.wam == 1);
    CHECK(parseLine("Ss12.0,1,2,3", L) && L.level > 11.99 && L.level < 12.01);
    CHECK(parseLine("PCF9F", L) && L.kind == Kind::Pi && L.pi == 0xCF9F && L.piDoubt == 0);
    CHECK(parseLine("PCF9F??", L) && L.kind == Kind::Pi && L.piDoubt == 2);
    CHECK(!parseLine("PCF9X", L));
    CHECK(parseLine("R00EAE0CD204600", L) && L.kind == Kind::Rds && L.b == 0x00EA && L.c == 0xE0CD && L.d == 0x2046
          && L.errB == 0 && L.errC == 0 && L.errD == 0);
    CHECK(parseLine("R00EAE0CD204636", L) && L.errB == 2 && L.errC == 1 && L.errD == 3);   // 0x36 = D3 C1 B2
    CHECK(!parseLine("R00EAE0CD2046", L));
    CHECK(parseLine("W0", L) && L.kind == Kind::Bw && L.value == 0);
    CHECK(parseLine("W236000", L) && L.kind == Kind::Bw && L.value == 236000);
    CHECK(!parseLine("", L));
    // ── commands ──
    CHECK(cmdTune(96100) == "T96100\n");
    CHECK(cmdEqIms(true, false) == "G10\n");
    CHECK(cmdBandwidth(true, 0) == "W0\n");
    CHECK(cmdBandwidth(true, 236000) == "W236000\n");
    CHECK(cmdBandwidth(true, 230000).empty());
    CHECK(cmdBandwidth(false, 6000) == "W72000\n");
    CHECK(cmdBandwidth(false, 0).empty());          // no AM auto on this firmware
    CHECK(cmdDeemph(50) == "D0\n" && cmdDeemph(75) == "D1\n" && cmdDeemph(0) == "D2\n");
    bool fm = false;
    CHECK(khzTunable(96100, &fm) && fm);
    CHECK(khzTunable(639, &fm) && !fm);
    CHECK(!khzTunable(118000));                     // airband: not reachable over XDR
    CHECK(!khzTunable(50000));
    // ── checkword: known value — 0x0000 has checkword 0; a single-bit data word gives a row of the generator ──
    CHECK(rdsCheck(0) == 0);
    CHECK(rdsCheck(0x0001) == 0x1B9);   // x^10 mod g(x) = x^8+x^7+x^5+x^4+x^3+1
    // ── groups → bits → our RdsDecoder: "FLEX FM " as the Beast decoded it (PI CF9F, 0A, PTY 7) ──
    vibedsp::RdsDecoder dec;
    Got got;
    vibedsp::RdsDecoder::Callbacks cb; cb.ctx = &got; cb.ps = cbPs; cb.radiotext = cbRt; cb.pi = cbPi; cb.ecc = cbEcc;
    dec.setCallbacks(cb);
    const char* ps = "FLEX FM ";
    std::vector<int> bits;
    auto push = [&](int b) { dec.pushBit(b); };
    for (int rep = 0; rep < 6; rep++) {
        for (int seg = 0; seg < 4; seg++) {
            const uint16_t b = (uint16_t)((0 << 12) | (0 << 11) | (7 << 5) | seg);
            const uint16_t d = (uint16_t)(((uint8_t)ps[seg * 2] << 8) | (uint8_t)ps[seg * 2 + 1]);
            groupBits(0xCF9F, b, 0xE0CD, d, push);
        }
        // 1A, variant 0: ECC 0xE1 (UK) in block C
        groupBits(0xCF9F, (uint16_t)((1 << 12) | (7 << 5)), (uint16_t)(0x0000 | 0xE1), 0x0000, push);
    }
    CHECK(got.pi == 0xCF9F);
    CHECK(got.ps.rfind("FLEX FM", 0) == 0);
    CHECK(got.ecc == 0xE1);
    CHECK(dec.pty() == 7);
    std::printf("ps='%s' pi=%04X ecc=%02X pty=%d\n", got.ps.c_str(), got.pi, got.ecc, dec.pty());
    // ── ★★ REAL R LINES, PER-BLOCK ERRORS (the Beast 2026-12-06: "FLEX F", 71 % of groups dropped). The error byte is
    //    PE5PVB rds.cpp's: bits 1-0 = B, 3-2 = C, 5-4 = D. Every group here has block C uncorrectable (0x0C) and every
    //    other one D too (0x3C): the old group-level drop kept NOTHING; per block, the PS still completes from B + D. ──
    {
        CHECK(parseLine("R00EAE0CD204600", L) && L.kind == Kind::Rds && L.b == 0x00EA && L.c == 0xE0CD && L.d == 0x2046
              && L.errB == 0 && L.errC == 0 && L.errD == 0);
        CHECK(parseLine("R00EAE0CD20460C", L) && L.errB == 0 && L.errC == 3 && L.errD == 0);
        CHECK(parseLine("R00EAE0CD204630", L) && L.errB == 0 && L.errC == 0 && L.errD == 3);
        CHECK(parseLine("R00EAE0CD204603", L) && L.errB == 3);
        CHECK(groupBadMask(L, 0, true) == 2u && groupBadMask(L, 2, true) == 3u && groupBadMask(L, 0, false) == 3u);
        CHECK(parseLine("R00EAE0CD204620", L) && L.errD == 2 && groupBadMask(L, 0, true) == 8u);          // large = bad
        CHECK(parseLine("R00EAE0CD204610", L) && L.errD == 1 && groupBadMask(L, 0, true) == 0x80u);       // small = repaired
        CHECK(groupBadMask(L, 1, true) == 0x81u);   // ★★ 12-09 a doubtful PI is BAD (the firmware repeats it — it cannot confirm itself)
        vibedsp::RdsDecoder d2; Got g2; vibedsp::RdsDecoder::Callbacks c2 = cb; c2.ctx = &g2; d2.setCallbacks(c2);
        auto push2 = [&](int b) { d2.pushBit(b); };
        int n = 0;
        for (int rep = 0; rep < 8; rep++)
            for (int seg = 0; seg < 4; seg++) {
                char line[24];
                const uint16_t b = (uint16_t)((7 << 5) | seg);
                const uint16_t d = (uint16_t)(((uint8_t)ps[seg * 2] << 8) | (uint8_t)ps[seg * 2 + 1]);
                const bool dBad = (n++ % 3) == 1;   // every segment loses D sometimes, never always
                std::snprintf(line, sizeof line, "R%04X%04X%04X%s", b, 0xBEEF, dBad ? 0x5A5A : d, dBad ? "3C" : "0C");
                Line r;
                CHECK(parseLine(line, r) && r.kind == Kind::Rds);
                groupBits(0xCF9F, r.b, r.c, r.d, push2, groupBadMask(r, 0, true));
            }
        CHECK(g2.ps.rfind("FLEX FM", 0) == 0);
        CHECK(rdsBadSyndrome() != 0);
        std::printf("per-block: ps='%s'\n", g2.ps.c_str());
        // ── ★★★ AN ERRORED BLOCK MUST NOT CHANGE THE PS (BBC R3 read "BBO \xC3\x8A5AG", Stuart 12-06). Clean "BBC R3  "
        //    first; then the same groups with D replaced by garbage flagged 2 (large, "corrected") and 1 (small) once each:
        //    level 2 is dropped, level 1 needs a repeat it never gets — the PS stays "BBC R3". ──
        vibedsp::RdsDecoder d3; Got g3; vibedsp::RdsDecoder::Callbacks c3 = cb; c3.ctx = &g3; d3.setCallbacks(c3);
        auto push3 = [&](int b) { d3.pushBit(b); };
        const char* bbc = "BBC R3  ";
        auto send = [&](int seg, uint16_t dv, const char* err) {
            char line[24];
            std::snprintf(line, sizeof line, "R%04X%04X%04X%s", (unsigned)((10 << 5) | seg), 0xBEEFu, (unsigned)dv, err);
            Line r; CHECK(parseLine(line, r));
            groupBits(0xC203, r.b, r.c, r.d, push3, groupBadMask(r, 0, true));
        };
        for (int rep = 0; rep < 6; rep++)
            for (int seg = 0; seg < 4; seg++) send(seg, (uint16_t)(((uint8_t)bbc[seg * 2] << 8) | (uint8_t)bbc[seg * 2 + 1]), "00");
        CHECK(g3.ps.rfind("BBC R3", 0) == 0);
        for (int rep = 0; rep < 3; rep++) {
            send(0, (uint16_t)(('B' << 8) | 'O'), "20");     // the "BBO" corruption, flagged large-corrected
            send(1, (uint16_t)((0xCA << 8) | '5'), "20");
            send(2, (uint16_t)(('A' << 8) | 'G'), rep ? "20" : "10");   // once small-corrected: never repeated, never taken
            for (int seg = 0; seg < 4; seg++) send(seg, (uint16_t)(((uint8_t)bbc[seg * 2] << 8) | (uint8_t)bbc[seg * 2 + 1]), "00");
        }
        CHECK(g3.ps.rfind("BBC R3", 0) == 0);
        std::printf("errored blocks: ps='%s'\n", g3.ps.c_str());
    }
    if (fails) { std::printf("%d FAILED\n", fails); return 1; }
    std::printf("test-tef-xdr: all passed\n");
    return 0;
}
