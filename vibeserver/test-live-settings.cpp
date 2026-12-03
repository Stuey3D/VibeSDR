// test-live-settings.cpp — WHICH SAVES RESTART THE RADIO (live_settings.h, b101, Stuart 2026-12-03). Pure logic: no
// radio, no sockets, nothing played.
//
// ★ The case that started it: an antenna description edited and saved on the RX888 Docker box restarted the radio,
//   dropped every listener and moved its quick tunnel. That save must now be live; a sample-rate change must still
//   restart, and must say so by name.

#include "live_settings.h"

#include <cstdio>
#include <string>

static int failures = 0;
static void ok(bool cond, const std::string& what) {
    std::printf("   %s %s\n", cond ? "ok  " : "FAIL", what.c_str());
    if (!cond) ++failures;
}
static std::string list(const vslive::Verdict& v) {
    std::string s;
    for (const auto& w : v.why) s += (s.empty() ? "" : ", ") + w;
    return s.empty() ? "(nothing)" : s;
}
static bool says(const vslive::Verdict& v, const std::string& k) {
    for (const auto& w : v.why) if (w == k || w.rfind(k + " ", 0) == 0) return true;
    return false;
}

int main() {
    vsconfig::ServerConfig base;
    base.configured = true; base.fullMode = true; base.name = "Stuart RX888"; base.locator = "IO83qm";
    base.dirList = true; base.mdnsAdvertise = true;
    vsconfig::RadioConfig r;
    r.serial = "0009"; r.driver = "rx888"; r.label = "RX888 MkII"; r.enabled = r.configured = true;
    r.rate = 64'800'000; r.antenna = "Mini-Whip"; r.users = 8;
    base.radios.push_back(r);
    vsconfig::RadioConfig r2 = r; r2.serial = "00000001"; r2.driver = "rtlsdr"; r2.label = "V4"; r2.rate = 2'400'000;
    base.radios.push_back(r2);

    std::printf("nothing changed\n");
    ok(!vslive::classify(base, base).restart, "an identical save does not restart");

    std::printf("the antenna (the RX888 box, 2026-12-03)\n");
    {
        auto n = base; n.radios[0].antenna = "Wellbrook ALA1530 loop, 10 m up"; n.radios[0].antennaIcon = "loop";
        n.radios[0].antennaRanges = "0.1-30"; n.radios[0].antennaFilters = "88-108";
        const auto v = vslive::classify(base, n);
        ok(!v.restart, "the antenna description, picture, ranges and filters are live: " + list(v));
    }
    std::printf("the server's own details\n");
    {
        auto n = base; n.dirName = "Stuart's RX888"; n.locator = "IO83qn"; n.lat = "53.5"; n.lon = "-2.6"; n.place = "Wigan";
        n.landingMessage = "Back on the loop tonight"; n.landingLinkUrl = "https://example.org"; n.pskrOn = true; n.pskrCall = "M0XYZ";
        n.galleryMb = 200; n.communityMap = true; n.dirShareSec = 3600; n.locFollow = true;
        const auto v = vslive::classify(base, n);
        ok(!v.restart, "listing name, location, landing message, PSK Reporter, gallery, community map are live: " + list(v));
    }
    std::printf("the name and the .local name\n");
    {
        auto n = base; n.name = "Stuart rx888";   // same .local label (case only)
        ok(!vslive::classify(base, n).restart, "a rename that keeps the .local name is live");
        n.name = "Wigan HF";
        const auto v = vslive::classify(base, n);
        ok(v.restart && says(v, "name"), "a rename that changes the advertised .local name restarts, and says 'name': " + list(v));
        auto p = base; p.mdnsName = p.name;   // ★ the page mirrors the name into mdnsName on every save
        ok(!vslive::classify(base, p).restart, "the page writing mdnsName = the name (same .local name) is not a change");
        auto m = base; m.mdnsName = "rx888"; auto m2 = m; m2.name = "Wigan HF";
        ok(!vslive::classify(m, m2).restart, "…but not when a separate mDNS name is set");
        auto o = base; o.mdnsAdvertise = false; auto o2 = o; o2.name = "Wigan HF";
        ok(!vslive::classify(o, o2).restart, "…nor when advertising is off");
    }
    std::printf("the owner's per-radio rules\n");
    {
        auto n = base;
        auto& x = n.radios[1];
        x.gainLimits = "88-108:250"; x.restGain = 87; x.agcLock = 1; x.bgDecode = "ft8:14074000"; x.dxScan = "on";
        x.landingFreq = 96'100'000; x.landingMap = "adsb"; x.antennaNames = "{\"A\":\"Discone\"}"; x.sessionLimitSoft = true;
        x.askBeforeTuning = true; x.idleKickMin = 30; x.allowRanges = "0.5-30";
        n.radios[0].rx888Dither = true; n.radios[0].rx888Ppm = 1.5;
        x.agcSet = -30; x.agcSetLock = true; x.blockedModes = "dab,adsb";   // ★ what the real page writes on its first save
        const auto v = vslive::classify(base, n);
        ok(!v.restart, "gain rules, background decoding, landing, port names, etiquette, RX888 switches are live: " + list(v));
    }
    {
        // ★ b101 the Antenna ports group (in use, default, auto rows, return to default) and "Allow users to manually
        //   change antenna" (antennaPortLocked) — the owner's aerial options are HOT, never a restart.
        auto n = base;
        n.radios[1].antennaPorts = "{\"inUse\":[\"A\"],\"default\":\"A\",\"auto\":true,\"returnDefault\":true,\"rows\":[]}";
        n.radios[1].antennaPortLocked = !base.radios[1].antennaPortLocked;
        const auto v = vslive::classify(base, n);
        ok(!v.restart, "antenna ports, default, auto switching, return to default and the listener lock are live: " + list(v));
    }
    std::printf("runtime state the radio writes itself\n");
    {
        auto n = base; n.radios[1].freq = 145'800'000; n.radios[1].gain = 400; n.radios[1].demodMode = "nfm";
        n.radios[1].dabChannel = 12; n.radios[1].dabSid = 0xC0DE;
        ok(!vslive::classify(base, n).restart, "where the radio was left (freq, gain, mode, DAB block) never restarts on its own");
    }
    std::printf("what needs the radio reopened\n");
    {
        auto n = base; n.radios[0].rate = 129'600'000;
        const auto v = vslive::classify(base, n);
        ok(v.restart, "a sample-rate change restarts");
        ok(says(v, "rate") && v.why.size() == 1 && v.why[0] == "rate (RX888 MkII)", "…and names it with the radio: " + list(v));
        auto p = base; p.port = 48100;
        const auto vp = vslive::classify(base, p);
        ok(vp.restart && says(vp, "port"), "the server's port restarts: " + list(vp));
        auto m = base; m.radios[1].mode = vsconfig::Mode::LockedRange; m.radios[1].lockFreq = 100e6;
        ok(vslive::classify(base, m).restart, "the channel method (locked range) restarts — never switched live");
        auto c = base; c.radios[1].configured = false; auto c2 = base;
        ok(vslive::classify(c, c2).restart, "a radio going on air for the first time (configured) restarts");
        auto u = base; u.radios[1].users = 3;
        ok(vslive::classify(base, u).restart, "the listener cap (read at start) restarts");
        auto pin = base; pin.pin = "1234";
        ok(vslive::classify(base, pin).restart, "a PIN (applied at start) restarts");
    }
    std::printf("radios added, removed, re-pointed\n");
    {
        auto n = base; n.radios.pop_back();
        const auto v = vslive::classify(base, n);
        ok(v.restart && v.why.size() == 1, "a radio removed restarts: " + list(v));
        auto m = base; m.radios[1].serial = "00000002";
        ok(vslive::classify(base, m).restart, "a radio re-pointed at another serial restarts");
    }
    std::printf("a live edit beside a restart edit\n");
    {
        auto n = base; n.radios[0].antenna = "Loop"; n.dirName = "X"; n.radios[1].rate = 2'048'000;
        const auto v = vslive::classify(base, n);
        ok(v.restart && v.why.size() == 1 && v.why[0] == "rate (V4)", "only the restart edit is named: " + list(v));
    }
    std::printf("keys this version does not know (the config GET's extras posted back, the stray \"restart\")\n");
    {
        auto n = base;
        n.unknownKeys.push_back({"restart", "true"}); n.unknownKeys.push_back({"dirStatus", "{\"listed\":true}"});
        n.radios[0].unknownKeys.push_back({"futureKnob", "3"});
        ok(!vslive::classify(base, n).restart, "unknown keys never restart — this version never reads them");
    }
    std::printf("b101 the SERVER tab's own save (Mac Ha 12-03)\n");
    {
        auto n = base; n.serverSetUp = true;
        ok(!vslive::classify(base, n).restart, "\"Save server settings\" marking the server tab done never restarts");
        vsconfig::ServerConfig back; std::string e;
        ok(vsconfig::fromJson(vsconfig::toJson(n), back, e) && back.serverSetUp, "…and the mark survives the file (toJson/fromJson)");
        vsconfig::ServerConfig old; std::string e2;
        ok(vsconfig::fromJson(vsconfig::toJson(base), old, e2) && !old.serverSetUp, "…a file without it reads as not yet saved");
    }
    std::printf("b101 Reduce Decoder Load when system gets warm (Setup \xe2\x80\xba CPU)\n");
    {
        ok(!base.heatShed && base.heatShedC == 90, "defaults: off, 90 \xc2\xb0" "C");
        auto n = base; n.heatShed = true; n.heatShedC = 85;
        ok(!vslive::classify(base, n).restart, "ticking it or changing its temperature applies live \xe2\x80\x94 no restart");
        vsconfig::ServerConfig back; std::string e;
        ok(vsconfig::fromJson(vsconfig::toJson(n), back, e) && back.heatShed && back.heatShedC == 85, "…and both survive the file");
        auto w = n; w.heatShedC = 300;
        vsconfig::ServerConfig clamp; std::string e3;
        ok(vsconfig::fromJson(vsconfig::toJson(w), clamp, e3) && clamp.heatShedC == 125, "…a wild number is kept to 40–125 °C");
        vsconfig::ServerConfig old; std::string e2;
        ok(vsconfig::fromJson(vsconfig::toJson(base), old, e2) && !old.heatShed && old.heatShedC == 90, "…a file without them reads as off, 90");
    }
    std::printf("b101 Hide DC spike (dcRepair): ON by default, live, and kept by the file\n");
    {
        ok(base.radios[0].dcRepair && base.radios[1].dcRepair, "a radio is ON unless the owner unticked it");
        auto n = base; n.radios[1].dcRepair = false;
        const auto v = vslive::classify(base, n);
        ok(!v.restart, "unticking it is live (display only) — no restart: " + list(v));
        vsconfig::ServerConfig back; std::string e;
        ok(vsconfig::fromJson(vsconfig::toJson(n), back, e) && back.radios.size() == 2 && back.radios[0].dcRepair && !back.radios[1].dcRepair,
           "…and the OFF survives the file (toJson/fromJson), the other radio still ON");
        ok(!vsconfig::effectiveFor(back, back.radios[1]).dcRepair && vsconfig::effectiveFor(back, back.radios[0]).dcRepair,
           "…and reaches each radio's effective config");
        vsconfig::ServerConfig old; std::string e2;
        ok(vsconfig::fromJson("{\"radios\":[{\"serial\":\"X1\",\"driver\":\"sdrplay\"}]}", old, e2) && !old.radios.empty() && old.radios[0].dcRepair,
           "…a file written before it existed reads as ON");
    }
    std::printf("b101 EXPERIMENTAL DAB tight IF (dabTightIf): off by default, live, kept; the retired burst keys dropped\n");
    {
        ok(!base.radios[0].dabTightIf, "a radio is today's (off)");
        auto n = base; n.radios[0].dabTightIf = true;
        const auto v = vslive::classify(base, n);
        ok(!v.restart, "switching it on is live — no restart: " + list(v));
        vsconfig::ServerConfig back; std::string e;
        ok(vsconfig::fromJson(vsconfig::toJson(n), back, e) && back.radios[0].dabTightIf && !back.radios[1].dabTightIf, "…kept by the file, the other radio untouched");
        ok(vsconfig::effectiveFor(back, back.radios[0]).dabTightIf, "…and reaches the radio's effective config");
        vsconfig::ServerConfig old; std::string e2;
        ok(vsconfig::fromJson("{\"radios\":[{\"serial\":\"X1\",\"driver\":\"rtlsdr\",\"agcStyle\":\"burst\",\"agcBurstListen\":true,\"dabTightIf\":true}]}", old, e2)
           && !old.radios.empty() && old.radios[0].dabTightIf, "a file with the retired agcStyle / agcBurstListen still reads (they are ignored)");
        const std::string out = vsconfig::toJson(old);
        ok(out.find("agcStyle") == std::string::npos && out.find("agcBurstListen") == std::string::npos, "…and they are dropped on the next save, not carried");
        auto o2 = old; o2.radios[0].dabTightIf = false;
        ok(!vslive::classify(old, o2).restart, "…and a save over such a file is still live");
    }
    std::printf("a key this version never listed\n");
    {
        auto n = base; n.radios[1].biasT = true; n.cpuGovernor = "ondemand";
        const auto v = vslive::classify(base, n);
        ok(v.restart && says(v, "biasT") && says(v, "cpuGovernor"), "an unlisted field restarts (whitelist, not blacklist): " + list(v));
    }

    std::printf(failures ? "\nFAILED: %d\n" : "\nall passed\n", failures);
    return failures ? 1 : 0;
}
