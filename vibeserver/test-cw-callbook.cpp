// test-cw-callbook.cpp — b100 THE CW CALL BOOK (decoders/cw_callbook.h): copies by how likely the call is (CW Skimmer's
// 2 / 3 / 4) and the busted rule (CT1BOH's one-edit rule), then both through the skimmer on synthetic Morse.
//
// ★★★ WHY (Stuart, 2026-11-29): "we dont want to fake it with duff readings on cw" … "do what the other skimmers do".
//   Pinned here: the RBN three-character pattern; one edit (insert / delete / substitute); the built-in starter table
//   (sorted, present); the 2 / 3 / 4 decision and how a known call and a common pattern move it; the known set's 30-day
//   life, its CAP (the 256 MB floor) with the oldest dropped first, and its file (written whole, read back, MERGED with
//   another radio process's file); the busted rule's frequency, time, scope, copies and known exceptions; and end to
//   end: one "CQ CQ DE G4ABC G4ABC K" (two copies) is not a spot for an unknown call, two CQs are, one is for a call an
//   FT8 decode made known, and a call one edit from a spotted call with more copies is held, counted in bustsHeld.
// ★ Silent: nothing is played. Deterministic: fixed seeds.
#include "decoders/cw_callbook.h"
#include "decoders/cw_skimmer.h"
#include "benchsynth/cw_synth.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <unistd.h>

using namespace vibe;
using namespace vibe::cw;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }

static const int64_t kT0 = 1764400000000LL;   // 2025-11-29, a fixed UTC ms
static const int64_t kDay = 86400000LL;

/** Every spot a skimmer made on `text` keyed `times` times (a gap between), at `hz` in a 48 kHz IQ segment. */
static std::vector<Spot> spotsOf(const std::string& text, int times, double hz, uint64_t seed,
                                 std::function<double(int, double)> rfOf = nullptr, uint64_t* busts = nullptr) {
    using namespace cwsynth;
    const double rate = 48000;
    Rng rng(seed);
    Keying k; k.wpm = 24;
    std::string sent;
    for (int i = 0; i < times; ++i) sent += text + "     ";
    Tone t; t.hz = hz; t.snrDb = 10; t.env = keyEnvelope("VVV VVV TEST TEST  " + sent, k, rate, rng, 2.0);
    std::vector<Tone> ts{ t }; std::vector<cf> iq; std::vector<float> re;
    synth(ts, rate, true, t.env.size() / rate, rng, iq, re);
    Skimmer::Config c; c.rate = rate; c.complexIn = true; c.loHz = -20000; c.hiHz = 20000;
    Skimmer sk(c);
    sk.setStartUtcMs(kT0);
    std::vector<Spot> out;
    sk.onSpot = [&](const Spot& s) { out.push_back(s); };
    sk.rfOf = std::move(rfOf);
    for (size_t i = 0; i < iq.size(); i += 512) sk.feedIq(iq.data() + i, (int)std::min<size_t>(512, iq.size() - i));
    if (busts) *busts = sk.bustsHeld();
    return out;
}
static bool has(const std::vector<Spot>& v, const std::string& call) { for (auto& s : v) if (s.call == call) return true; return false; }

int main() {
    std::printf("── the RBN three-character pattern ──\n");
    ok(callPattern("DL1ABC") == "DL1@@@", "DL1ABC → DL1@@@");
    ok(callPattern("EA5AB") == "EA5@@", "EA5AB → EA5@@");
    ok(callPattern("9A1AA") == "9A1@@", "9A1AA → 9A1@@");
    ok(callPattern("3DA0AB") == "3DA#@@", "3DA0AB → 3DA#@@ (a digit after the first three is #)");
    ok(callPattern("G4ABC/P") == "G4A@@" && callPattern("EA8/G4ABC") == "G4A@@", "a portable form is judged by its call (G4ABC/P, EA8/G4ABC → G4A@@)");
    ok(callPattern("K1A") == "K1A", "a three-character call is its own pattern");

    std::printf("── one edit (CT1BOH's \"similar\") ──\n");
    ok(oneEdit("SP1DSP", "SP1DS") && oneEdit("SP1DS", "SP1DSP"), "SP1DS ↔ SP1DSP (a letter dropped / added)");
    ok(oneEdit("UR5UE", "UR5U"), "UR5U ↔ UR5UE");
    ok(oneEdit("G4ABC", "G4ABD") && oneEdit("G4ABC", "G4XBC"), "one letter substituted");
    ok(oneEdit("G4ABC", "GG4ABC"), "one letter inserted at the front");
    ok(!oneEdit("G4ABC", "G4ABC"), "equal is not one edit");
    ok(!oneEdit("G4ABC", "G4BAC"), "a transposition is two edits");
    ok(oneEdit("G4ABC", "G4AB") && !oneEdit("G4ABC", "G4A"), "one letter dropped is one edit, two is not");

    std::printf("── the built-in starter table ──\n");
    {
        unsigned n = 0; const BuiltinPattern* t = builtinPatterns(n);
        bool sorted = n > 100;
        for (unsigned i = 1; i < n; ++i) sorted &= std::strcmp(t[i - 1].p, t[i].p) < 0;
        ok(sorted, "the table is sorted (binary search) and not empty: " + std::to_string(n) + " patterns");
        ok(builtinPatternCount("DL1@@@") >= CallBook::kCommonAt && builtinPatternCount("G4R@@") >= 1, "DL1@@@ is common; G4R@@ is in it");
        ok(builtinPatternCount("VK0@@@@") == 0 && builtinPatternCount("") == 0, "an unseen pattern counts 0");
    }

    std::printf("── 2 / 3 / 4 ──\n");
    CallBook& b = CallBook::shared();
    b.resetForTest();
    ok(b.copiesNeeded("DL1XYZ", kT0) == 3, "an unknown call with a COMMON pattern needs 3 (DL1XYZ)");
    ok(b.copiesNeeded("VK0ZZZZ", kT0) == 4, "an unknown call with an unseen pattern needs 4 (VK0ZZZZ)");
    b.noteKnown("DL1XYZ", kT0);
    ok(b.copiesNeeded("DL1XYZ", kT0 + 1000) == 2, "…and a KNOWN call needs 2 (DL1XYZ after an FT8 decode)");
    ok(b.copiesNeeded("DL1XYZ/P", kT0 + 1000) == 2, "its portable form is known too");
    ok(b.copiesNeeded("DL1XYZ", kT0 + 31 * kDay) == 3, "a known call is forgotten after 30 days");
    ok(b.copiesNeeded("VK0ZZZZ", kT0, 3) == 5, "the base is the skimmer's spotRepeats (3 → 3 / 4 / 5)");
    b.noteKnown("VK0AAAA", kT0); b.noteKnown("VK0BBBB", kT0);
    ok(b.copiesNeeded("VK0ZZZZ", kT0) == 4, "two known calls do not make a pattern common");
    b.noteKnown("VK0CCCC", kT0);
    ok(b.copiesNeeded("VK0ZZZZ", kT0) == 3, "three do: the server's own calls grow the table");
    ok(CallBook::pack("G4ABC") != 0 && CallBook::pack("G4ABC") != CallBook::pack("G4ABD") && CallBook::pack("ABCDEFGHIJKLM") == 0,
       "a call packs into 8 bytes (12 characters at most)");

    std::printf("── the known set's cap (the 256 MB floor) ──\n");
    {
        b.resetForTest();
        const size_t total = CallBook::kMaxKnown + 5000;
        char c[16];
        for (size_t i = 0; i < total; ++i) {
            size_t x = i;
            std::snprintf(c, sizeof c, "K%d%c%c%c%c", (int)(x % 9) + 1, 'A' + (int)(x / 9 % 26), 'A' + (int)(x / 234 % 26),
                          'A' + (int)(x / 6084 % 26), 'A' + (int)(x / 158184 % 26));
            b.noteKnown(c, kT0 + (int64_t)i * 1000);   // ★ each a second newer than the last
        }
        ok(b.knownSize() <= CallBook::kMaxKnown, "never more than kMaxKnown calls held: " + std::to_string(b.knownSize()));
        std::snprintf(c, sizeof c, "K%d%c%c%c%c", 1, 'A', 'A', 'A', 'A');
        ok(!b.known(c, kT0 + (int64_t)total * 1000), "the OLDEST call went first");
        size_t x = total - 1;
        std::snprintf(c, sizeof c, "K%d%c%c%c%c", (int)(x % 9) + 1, 'A' + (int)(x / 9 % 26), 'A' + (int)(x / 234 % 26),
                      'A' + (int)(x / 6084 % 26), 'A' + (int)(x / 158184 % 26));
        ok(b.known(c, kT0 + (int64_t)total * 1000), "the newest is kept");
    }

    std::printf("── the file ──\n");
    {
        char dir[256]; std::snprintf(dir, sizeof dir, "%s/cwbook-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp");
        ok(::mkdtemp(dir) != nullptr, "a scratch directory");
        const std::string path = std::string(dir) + "/cw-known-calls.txt";
        b.resetForTest();
        b.setFile(path);
        b.noteKnown("G4ABC", kT0); b.noteKnown("EA8/G4ABC", kT0); b.noteKnown("JA1XYZ", kT0 + 5000);
        ok(b.saveNow(), "written");
        { std::ifstream f(path); std::string first; std::getline(f, first); ok(first.rfind("# VibeServer CW known calls", 0) == 0, "with its header"); }
        // ★ another radio process of the same server writes ITS calls into the same file
        { std::ofstream f(path, std::ios::app); f << "OH2BH " << (kT0 / 1000) << "\n" << "garbage line\n" << "Q1 0\n"; }
        b.resetForTest();
        b.setFile(path);
        ok(b.known("G4ABC", kT0) && b.known("EA8/G4ABC", kT0) && b.known("JA1XYZ", kT0) && b.known("OH2BH", kT0),
           "read back after a restart, the other process's call too; junk lines ignored");
        ok(b.knownSize() == 4, "nothing invented: " + std::to_string(b.knownSize()));
        b.noteKnown("W1AW", kT0);
        { std::ofstream f(path, std::ios::app); f << "VE3ABC " << (kT0 / 1000) << "\n"; }   // ★ written while we ran
        ok(b.saveNow(), "saved again");
        b.resetForTest(); b.setFile(path);
        ok(b.known("W1AW", kT0) && b.known("VE3ABC", kT0) && b.known("OH2BH", kT0), "a save MERGES what is on disk (neither process loses the other's)");
        b.resetForTest();
        std::remove(path.c_str()); ::rmdir(dir);
    }

    std::printf("── busted (one edit, ±150 Hz, 15 min, more copies) ──\n");
    {
        b.resetForTest();
        b.noteSpotted(0, 7012000, "SP1DSP", 6, kT0);
        ok(b.busted(0, 7012080, "SP1DS", 4, kT0 + 60000), "SP1DS 80 Hz from SP1DSP (6 copies to its 4) is a bust");
        ok(!b.busted(0, 7012200, "SP1DS", 4, kT0 + 60000), "…not 200 Hz away (another station)");
        ok(!b.busted(0, 7012080, "SP1DS", 4, kT0 + 16 * 60000), "…not 16 minutes later");
        ok(!b.busted(7, 7012080, "SP1DS", 4, kT0 + 60000), "…not in another engine's scope");
        ok(!b.busted(0, 7012080, "SP1DS", 7, kT0 + 60000), "…not with MORE copies than the reference (the real call overtakes)");
        ok(!b.busted(0, 7012080, "SP1XYZ", 2, kT0 + 60000), "a call two edits away is not a bust");
        b.noteSpotted(0, 7012010, "SP1DSP", 9, kT0 + 120000);
        ok(b.busted(0, 7012080, "SP1DS", 7, kT0 + 130000), "a refreshed reference carries its new copies (9)");
        b.noteKnown("SP1DS", kT0);
        ok(!b.busted(0, 7012080, "SP1DS", 2, kT0 + 130000), "a KNOWN call is never a bust");
        b.noteKnown("UR5UE", kT0);
        b.noteSpotted(0, 3520000, "UR5UE", 2, kT0);
        ok(b.busted(0, 3520040, "UR5U", 3, kT0 + 1000), "one edit from a KNOWN reference is a bust even with more copies");
        for (int i = 0; i < (int)CallBook::kMaxRecent + 50; ++i) b.noteSpotted(0, 14000000 + i * 500.0, "W" + std::to_string(i % 9 + 1) + "X", 3, kT0 + 200000);
        ok(b.recentSize() <= CallBook::kMaxRecent, "the recent list stays bounded (kMaxRecent): " + std::to_string(b.recentSize()));
        b.resetForTest();
    }

    std::printf("── end to end: the skimmer ──\n");
    {
        b.resetForTest();
        const std::string cq = "CQ CQ DE G4ABC G4ABC K";
        auto once = spotsOf(cq, 1, 3130, 11);
        ok(!has(once, "G4ABC"), "one CQ (two copies) of an UNKNOWN G4ABC is not a spot (G4A@@ is unseen: 4 needed)");
        const int need = b.copiesNeeded("G4ABC", kT0);
        auto twice = spotsOf(cq, 2, 3130, 12);
        ok(need == 4 && has(twice, "G4ABC"), "two CQs (four copies) are");
        b.resetForTest();
        b.noteKnown("G4ABC", kT0);
        auto knownOnce = spotsOf(cq, 1, 3130, 13);
        ok(has(knownOnce, "G4ABC"), "one CQ is enough for a call an FT8 decode made known");
        // ★ the reference: G4ABD spotted with many copies at the same RF a minute ago; G4ABC there is held as its bust
        b.resetForTest();
        b.noteSpotted(0, 7003130, "G4ABD", 40, kT0);
        uint64_t busts = 0;
        auto held = spotsOf(cq, 3, 3130, 14, [](int, double off) { return 7000000 + off; }, &busts);
        ok(!has(held, "G4ABC") && busts >= 1, "a call one edit from a spotted call with more copies is HELD (bustsHeld " + std::to_string(busts) + ")");
        busts = 0;
        auto elsewhere = spotsOf(cq, 3, 3130, 15, [](int, double off) { return 7100000 + off; }, &busts);
        ok(has(elsewhere, "G4ABC") && busts == 0, "…and spotted when the reference is on another frequency");
        b.resetForTest();
        auto noRf = spotsOf(cq, 3, 3130, 16);
        ok(has(noRf, "G4ABC") && b.known("G4ABC", kT0 + 600000), "a clean spot (≥ 3 copies) makes the call KNOWN");
        b.resetForTest();
    }

    // ── ★★ V12 11-30 copies per frequency, the run-on evidence ──
    {
        CallBook& b = CallBook::shared();
        b.resetForTest();
        ok(b.noteCopy(0, 7025000, "F6FLH", kT0) == 1, "copies per frequency: the first copy is 1");
        ok(b.noteCopy(0, 7025060, "F6FLH", kT0 + 40000) == 2, "…a copy 40 s later, 60 Hz away (a NEW signal after a pause), is the 2nd");
        ok(b.noteCopy(0, 7025500, "F6FLH", kT0 + 50000) == 1, "…500 Hz away is another place (1)");
        ok(b.noteCopy(0, 7025000, "F6FLH", kT0 + 20 * 60000) == 1, "…20 minutes later the count has started again");
        ok(b.heardAt(0, 7025100, "F6FLH", kT0 + 20 * 60000), "heardAt within ±150 Hz");
        b.noteSpotted(0, 7017500, "SD6M", 3, kT0);
        ok(b.spottedAt(0, 7017540, "SD6M", kT0 + 60000) && !b.spottedAt(0, 7017540, "SD6MMWC", kT0 + 60000),
           "spottedAt: SD6M spotted there is evidence for trimming SD6MMWC; SD6MMWC itself is not");
        ok(!b.spottedAt(0, 7019000, "SD6M", kT0 + 60000), "…and 1.5 kHz away it is not");
        b.resetForTest();
    }

    // ── ★★ V12 11-30 (late) copies by context, the contest detector, MASTER.SCP ──
    {
        CallBook& b = CallBook::shared();
        b.resetForTest();
        ok(b.copiesNeededCtx("ZZ9ZZZ", "CQ", 0, 7025000, kT0, 2) == 2, "normal CQ, an unknown call: 2 copies (was 4)");
        ok(b.copiesNeededCtx("ZZ9ZZZ", "TEST", 0, 7025000, kT0, 2) == 4, "a TEST call, unknown and uncommon: b100's 4");
        for (int i = 0; i < 5; ++i) b.noteTest(0, 7010000 + i * 1000, "DL" + std::to_string(i) + "ABC", kT0);
        ok(b.contestBand(0, 7030000, kT0 + 60000), "five calls read with TEST on 40 m: a contest on 40 m");
        ok(!b.contestBand(0, 14030000, kT0 + 60000), "…not on 20 m");
        ok(b.copiesNeededCtx("ZZ9ZZZ", "CQ", 0, 7025000, kT0 + 60000, 2) == 4, "…so a CQ on 40 m during it gets b100's rules (4)");
        ok(!b.contestBand(0, 7030000, kT0 + 11 * 60000), "…and 11 minutes later the contest has gone quiet");
        const std::string scp = "/tmp/vibe-test-master.scp";
        if (FILE* f = std::fopen(scp.c_str(), "w")) { std::fputs("!!Order,1,1\n#\n# test\nZZ9ZZZ\nG4ABC\n", f); std::fclose(f); }
        ok(b.loadScp(scp) == 2, "MASTER.SCP: 2 calls loaded, the '!' and '#' lines skipped");
        ok(b.copiesNeededCtx("ZZ9ZZZ", "TEST", 0, 7025000, kT0 + 60000, 2) == 3,
           "…an SCP call in a contest: 3 (the contest replay: SCP at 2 let K9NS for K9RS through — 96.1 %; at 3, 99.1 %)");
        ok(b.copiesNeededCtx("W1T", "CQ", 0, 14025000, kT0, 2) == 3, "a one-letter suffix, unknown, not on SCP (W1T for W1TO): one copy more");
        ok(b.scp("ZZ9ZZZ/P"), "…and portable (ZZ9ZZZ/P) is ZZ9ZZZ");
        b.noteSpotted(0, 7025000, "G4ABD", 5, kT0);
        ok(b.busted(0, 7025000, "G4ABC", 2, kT0 + 1000), "…an SCP call IS still held as a bust of a stronger neighbour (contests: real-call busts)");
        for (int i = 0; i < 4; ++i) b.noteCopy(0, 7030000, "K9RS", kT0 + i);
        ok(b.busted(0, 7030050, "K9NS", 2, kT0 + 5000), "a call one edit from a call READ here with more copies (never spotted) is a bust");
        for (int i = 0; i < 3; ++i) b.noteCopy(0, 14025000, "K8MP", kT0 + i);
        ok(b.partialOf(0, 14025040, "K8M", 2, kT0 + 5000) && !b.partialOf(0, 14025040, "K8M", 4, kT0 + 5000),
           "partial: K8M beside K8MP read 3 times is held (2 copies), not when it has more copies than the long call");
        std::remove(scp.c_str());
        b.resetForTest();
    }

    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
