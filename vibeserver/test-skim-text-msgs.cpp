// test-skim-text-msgs.cpp — ★★ V12 2026-11-30 the CW / RTTY skimmers' text as messages (vibe_skim_text_msgs.h) and the
// message log taking them (vibe_digi_msglog.h: TEXT under a call, UNCONF without one, the "@C" confirmed key).
#include "vibe_skim_text_msgs.h"
#include "vibe_digi_msglog.h"
#include "vibe_skim_live.h"
#include <cstdio>
#include <string>
#include <vector>

static int pass = 0, fail = 0;
static void ok(bool c, const char* what) { (c ? pass : fail)++; std::printf("   %s %s\n", c ? "ok  " : "FAIL", what); }
struct Got { std::string call, text; double hz; };

int main() {
    using vibe::SkimTextMsgs;
    // ── fresh(): overlap ──
    ok(SkimTextMsgs::fresh("", "CQ DE G4ABC") == "CQ DE G4ABC", "fresh: nothing before → all of it");
    ok(SkimTextMsgs::fresh("CQ DE G4ABC", "CQ DE G4ABC G4ABC K") == " G4ABC K", "fresh: the added tail");
    ok(SkimTextMsgs::fresh("XXXXXXXXXXXXXXXXXXXXXXXXXXXXCQ DE G4ABC", "XXXXXXXXXXXXXXCQ DE G4ABC PSE K") == " PSE K", "fresh: the head scrolled off");
    ok(SkimTextMsgs::fresh("SAME", "SAME").empty(), "fresh: unchanged → nothing");

    std::vector<Got> got;
    auto emit = [&](const std::string& c, double hz, float, const std::string& t) { got.push_back({ c, t, hz }); };
    SkimTextMsgs m;
    int64_t t = 1000000;
    // a signal first seen with history: the history is not a message
    m.see(1, true, "", "OLD TEXT BEFORE WE LOOKED", 7025000, 10, t, emit);
    m.see(1, true, "G4ABC", "OLD TEXT BEFORE WE LOOKED CQ CQ DE G4ABC G4ABC", 7025000, 10, t += 1000, emit);
    ok(got.empty(), "still sending → nothing yet");
    m.see(1, true, "G4ABC", "OLD TEXT BEFORE WE LOOKED CQ CQ DE G4ABC G4ABC K", 7025000, 10, t += 1000, emit);
    m.see(1, true, "G4ABC", "OLD TEXT BEFORE WE LOOKED CQ CQ DE G4ABC G4ABC K", 7025000, 10, t += 5000, emit);   // a 5 s pause
    ok(got.size() == 1 && got[0].call == "G4ABC" && got[0].text == "CQ CQ DE G4ABC G4ABC K", "a pause ends the over, under its call, without the history");
    // a long over is cut at a space, ≤ 120
    got.clear();
    std::string txt;
    for (int i = 0; i < 40; ++i) txt += "RST 599 ";
    m.see(2, true, "", "", 14025000, 8, t, emit);
    m.see(2, true, "DL1XYZ", txt, 14025000, 8, t += 250, emit);
    ok(!got.empty() && got[0].text.size() <= SkimTextMsgs::kMsgChars && got[0].text.back() != ' ', "a long over cut at a space, at most 120");
    // unconfirmed: no call, enough text → emitted with an empty call; noise (E T) → nothing
    got.clear();
    m.see(3, true, "", "", 3525000, 3, t, emit);
    m.see(3, true, "", "QRL? QRZ? PSE AGN UR RST", 3525000, 3, t += 250, emit);
    m.see(3, false, "", "QRL? QRZ? PSE AGN UR RST", 3525000, 3, t += 250, emit);   // gone
    ok(got.size() == 1 && got[0].call.empty(), "unconfirmed: no call, kept with an empty call when it goes");
    got.clear();
    m.see(4, true, "", "", 3530000, 1, t, emit);
    m.see(4, true, "", "E T E E T I", 3530000, 1, t += 250, emit);
    m.see(4, false, "", "E T E E T I", 3530000, 1, t += 250, emit);
    ok(got.empty(), "noise (E and T) is never a message");
    // RTTY settings marks taken out
    got.clear();
    m.see(5, true, "", "", 14080000, 12, t, emit);
    m.see(5, true, "OK1AB", "[45 baud / 170 Hz] CQ TEST OK1AB OK1AB", 14080000, 12, t += 1000, emit);
    m.see(5, false, "OK1AB", "[45 baud / 170 Hz] CQ TEST OK1AB OK1AB", 14080000, 12, t += 1000, emit);
    ok(got.size() == 1 && got[0].text == "CQ TEST OK1AB OK1AB", "RTTY's settings mark is not the station's text");
    // forgotten after a minute unseen
    m.sweep(t + SkimTextMsgs::kForgetMs + 1, emit);
    ok(m.tracked() == 0, "signals unseen for a minute are forgotten");

    // ── the log: TEXT ≤ 120, UNCONF without a call, @C on confirmed only ──
    vibe::msglog::Opts o; o.thread = false;
    vibedigi::DigiLog L(o);
    const double now = 1796000000;
    std::string longer(110, 'A'); for (size_t i = 10; i < 100; i += 11) longer[i] = ' ';
    ok(L.note("CW", "G4ABC", "", "40m", 10, 7025000, now, NAN, longer, "TEXT"), "a CW over under its call is kept");
    ok(L.note("CW", "", "", "40m", 3, 7026000, now + 1, NAN, "QRL? QRZ? PSE AGN", "UNCONF"), "an unconfirmed over is kept without a call");
    ok(!L.note("CW", "", "", "40m", 3, 7026000, now + 2, NAN, "QRL?", "CQ"), "a spot without a call is still refused");
    ok(L.note("FT8", "DL7ARV", "JO62", "20m", -12, 14074000, now + 3, 0.1f, "CQ DL7ARV JO62"), "FT8 as before");
    vibe::msglog::Query q; q.windowS = 3600; q.max = 50;
    const std::string all = L.json(now + 10, q);
    q.key = "@C";
    const std::string conf = L.json(now + 10, q);
    ok(all.find("\"total\":3") != std::string::npos, "every message: 3");
    ok(conf.find("\"total\":2") != std::string::npos && conf.find("UNCONF") == std::string::npos, "key=@C: the 2 confirmed, no unconfirmed");
    ok(all.find(longer) != std::string::npos, "a CW over keeps its 110 characters (TEXT up to 120)");
    // ── the LIVE view's registry (vibe_skim_live.h) ──
    {
        vibe::skimlive::Registry R;
        int a = 0, b = 0;
        R.put(&a, "cw", "40m", "{\"type\":\"cw_signals\",\"data\":{\"skimmer\":true,\"centre\":7030000,\"signals\":[{\"id\":1,\"call\":\"\",\"text\":\"CQ\"}]}}", 1000);
        R.put(&b, "rtty", "20m", "{\"type\":\"rtty_signals\",\"data\":{\"skimmer\":true,\"centre\":14085000,\"signals\":[]}}", 1000);
        const std::string j = R.json(2000);
        ok(j.find("{\"kind\":\"cw\",\"band\":\"40m\",\"skimmer\":true,\"centre\":7030000,\"signals\":[{\"id\":1") != std::string::npos, "live: a CW list with its kind and band, unconfirmed signal included");
        ok(j.find("\"kind\":\"rtty\"") != std::string::npos && j.back() == '}', "live: the RTTY list too, well formed");
        ok(R.json(1000 + vibe::skimlive::kFreshMs + 1).find("\"kind\"") == std::string::npos, "live: a stale list is not answered");
        R.put(&a, "cw", "40m", "{\"type\":\"cw_signals\",\"data\":{\"signals\":[]}}", 5000);
        R.drop(&a);
        ok(R.json(5001).find("\"cw\"") == std::string::npos, "live: a run's lists go with it");
    }
    std::printf("skim-text-msgs: %d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
