// test-cw-gate — the CW / RTTY send gate (decoders/cw_send_gate.h), 12-21: the 12-11 truncation busts held back,
// real stations let through, the rules each on their own. Nothing here sends anything.
#include "decoders/cw_send_gate.h"
#include <cstdio>
#include <set>
#include <string>
#include <vector>

static int fails = 0;
static void ok(bool c, const char* what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what); if (!c) ++fails; }

using vibe::cwgate::Gate;
using vibe::cwgate::Spot;

static Spot sp(const char* call, const char* how, double hz, double t, const char* mode = "CW") {
    Spot s; s.mode = mode; s.call = call; s.how = how; s.rfHz = hz; s.utc = t; return s;
}

int main() {
    std::printf("— the callsign shape —\n");
    using vibe::cwgate::callShaped; using vibe::cwgate::suffixLetters;
    ok(callShaped("OK1DOL") && callShaped("M0P") && callShaped("9A1OO") && callShaped("IK3/UY7LA") && callShaped("G4ABC/P"), "calls are call-shaped");
    ok(!callShaped("5NN") && !callShaped("TEST") && !callShaped("CQ") && !callShaped("599") && !callShaped("ok1dol"), "words are not");
    ok(suffixLetters("M0P") == 1 && suffixLetters("OK1DOL") == 3 && suffixLetters("IK3/UY7LA") == 2, "suffix letters");

    const std::set<std::string> scp = {"OK1DOL", "M0PKD", "PA3BYW", "DL1ABC", "M0P", "F5NZ"};
    const std::set<std::string> checked = {"F5NZ", "EA3I"};
    auto make = [&](std::vector<Spot>& sent, Gate& g) {
        g.setLists([&](const std::string& c) { return scp.count(c) > 0; }, [&](const std::string& c) { return checked.count(c) > 0; });
        g.setRelease([&](const Spot& s) { sent.push_back(s); });
    };

    std::printf("\n— what is held back —\n");
    {
        Gate g; std::vector<Spot> sent; make(sent, g);
        // OK1D read on 7012.0 while OK1DOL was read on the same signal a few seconds before: the cut-short call
        g.noteText("CQ CQ DE OK1DOL OK1DOL K", 7012000, 1000);
        g.offer(sp("OK1D", "CQ", 7012050, 1005));
        g.offer(sp("OK1D", "CQ", 7012050, 1030));   // a second copy makes it "trusted" by repeats, the truncation rule still holds
        g.drain(1200);
        ok(sent.empty(), "OK1D beside OK1DOL (±1 kHz, read before) is never sent, even twice");
    }
    {
        Gate g; std::vector<Spot> sent; make(sent, g);
        g.offer(sp("PA3B", "DE", 3530000, 2000));
        g.offer(sp("PA3B", "DE", 3530010, 2020));
        g.noteText("PA3BYW", 3530100, 2040);          // the longer read comes AFTER — within the hold
        g.drain(2200);
        ok(sent.empty(), "PA3B with PA3BYW read 40 s later (inside the 60 s hold) is not sent");
    }
    {
        Gate g; std::vector<Spot> sent; make(sent, g);
        g.offer(sp("DK9ZZ", "CQ", 14020000, 100));    // not in SCP, never checked, one copy
        g.drain(400);
        ok(sent.empty(), "an unknown call heard once is not sent");
        g.offer(sp("DK9ZZ", "RPT", 14020000, 500));
        g.drain(700);
        ok(sent.empty(), "RPT (the runner echoing a caller) is never sent");
    }
    {
        Gate g; std::vector<Spot> sent; make(sent, g);
        g.offer(sp("S5E", "CQ", 7020000, 100)); g.offer(sp("S5E", "CQ", 7020000, 130));
        g.drain(2000);
        ok(sent.empty(), "a one-letter-suffix call on repeats alone (no list) is not sent");
        g.offer(sp("CQE2ERW", "DE", 7021000, 3000)); g.offer(sp("CQE2ERW", "DE", 7021000, 3020));
        g.drain(4000);
        ok(sent.empty(), "a keyword run into a call (CQE2ERW) is not sent");
    }

    std::printf("\n— what goes —\n");
    {
        Gate g; std::vector<Spot> sent; make(sent, g);
        g.offer(sp("DL1ABC", "CQ", 7025000, 100));
        g.drain(159);
        ok(sent.empty(), "an SCP call waits its 60 s");
        g.drain(161);
        ok(sent.size() == 1 && sent[0].call == "DL1ABC", "then goes");
    }
    {
        Gate g; std::vector<Spot> sent; make(sent, g);
        g.offer(sp("F5NZ", "CQ", 7030000, 100));   // a real short call, heard on FT8 (the first look took it for a bust)
        g.drain(161);
        ok(sent.size() == 1, "F5NZ, known from FT8, goes after 60 s");
        g.offer(sp("M0P", "CQ", 7031000, 1000));   // in SCP, but a one-letter suffix nothing checked vouches for
        g.drain(1061);
        ok(sent.size() == 1, "M0P (SCP, one letter, not checked) waits 10 minutes …");
        g.drain(1601);
        ok(sent.size() == 2, "… and goes when nothing longer was read");
    }
    {
        Gate g; std::vector<Spot> sent; make(sent, g);
        g.offer(sp("DK9ZZ", "TEST", 21020000, 100)); g.offer(sp("DK9ZZ", "TEST", 21020100, 400));
        g.drain(500);
        ok(sent.size() == 1, "an unlisted call copied twice within ±200 Hz in 15 min goes (the second copy)");
        g.noteText("OK1DOL", 7012000, 5000);
        g.offer(sp("OK1D", "CQ", 14012000, 5005));   // same call cut short, but on ANOTHER band (7 MHz away)
        g.drain(5100);
        ok(sent.size() == 1, "(OK1D unlisted, one copy: held anyway)");
        g.offer(sp("OK1DOL", "CQ", 7012000, 6000));
        g.drain(6100);
        ok(sent.size() == 2 && sent[1].call == "OK1DOL", "the full call itself is never held back by its own reads");
    }
    {
        // ★★ 12-22 the Air's log: F5IN held 21 times beside "F5INK" — the over's K read without the gap, not a longer call
        Gate g; std::vector<Spot> sent; make(sent, g);
        g.noteText("CQ DE F5IN F5IN K F5INK DEF5IN ON7PQDX", 7021000, 100);
        g.offer(sp("F5IN", "CQ", 7021000, 110)); g.offer(sp("F5IN", "CQ", 7021000, 130));
        g.drain(300);
        ok(sent.size() == 1 && sent[0].call == "F5IN", "F5IN (second copy) beside \"F5INK\" / \"DEF5IN\" (a prosign run on) is sent");
        g.noteText("CQ M0PK", 3530000, 400);
        g.offer(sp("M0P", "CQ", 3530000, 410));
        g.drain(1100);
        ok(sent.size() == 1, "M0P beside \"M0PK\" stays held (one-letter suffix: the classic cut-short call)");
        g.noteText("CQ OK1DOLK", 10110000, 1200);
        g.offer(sp("OK1DO", "CQ", 10110000, 1210)); g.offer(sp("OK1DO", "CQ", 10110000, 1230));
        g.drain(1400);
        ok(sent.size() == 1, "OK1DO beside \"OK1DOLK\" is still a cut-short call");
    }
    {
        Gate g; std::vector<Spot> sent; make(sent, g);
        g.offer(sp("PA3BYW", "CQ", 3530000, 100, "RTTY"));
        g.drain(200);
        ok(sent.size() == 1 && sent[0].mode == "RTTY", "RTTY through the same rules");
    }
    std::printf("\n%s (%d failure%s)\n", fails ? "FAILED" : "ALL PASSED", fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
