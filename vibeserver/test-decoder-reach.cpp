// ★★★ WHICH DECODERS A RADIO CAN USE, AND WHICH ARE OFF HERE BY DEFAULT (V12, 2026-11-03) — vibe_decoder_reach.h held to
// fake radios and regions. No radio, no DSP: the decisions only.
//   Stuart, on a Dutch server whose USRP is locked to 88–96 MHz offering SAME: "what is SAME?" … "dont grey it out let a
//   user enable it if they want but disable it by default".
//   build: c++ -std=c++17 -I android/app/src/main/cpp -o /tmp/t vibeserver/test-decoder-reach.cpp && /tmp/t
#include "vibe_decoder_reach.h"
#include <cstdio>

using namespace vibereach;
static int fails = 0, passes = 0;
static void ok(bool c, const char* what) {
    if (c) ++passes; else { ++fails; std::printf("FAIL  %s\n", what); }
}
static bool live(const char* id, const Reach& r) { return whyNot(id, r).empty(); }
static bool has(const std::string& s, const char* sub) { return s.find(sub) != std::string::npos; }

int main() {
    // ── REGION DEFAULTS ──────────────────────────────────────────────────────────────────────────────────────────
    {
        ok(regionOff("same", 2) == nullptr, "Region 2: SAME is on by default");
        ok(regionOff("same", 1) != nullptr && regionOff("same", 3) != nullptr, "Regions 1 and 3: SAME is off by default");
        ok(regionOff("dab", 2) != nullptr, "Region 2: DAB is off by default");
        ok(regionOff("dab", 1) == nullptr && regionOff("dab", 3) == nullptr, "Regions 1 and 3: DAB is on by default");
        ok(regionOff("same", 0) == nullptr && regionOff("dab", 0) == nullptr, "region unknown: no region default at all");
        ok(regionOff("rtty", 1) == nullptr && regionOff("rtty", 2) == nullptr, "a decoder not in the table is never region-off");
        ok(has(regionOff("same", 1)->why, "North America"), "SAME's words name North America");
        ok(has(regionOff("dab", 2)->why, "Americas"), "DAB's words name the Americas");

        ok(effectiveBlocked("", 1) == "same", "Region 1, a fresh config: SAME off");
        ok(effectiveBlocked("", 2) == "dab", "Region 2, a fresh config: DAB off");
        ok(effectiveBlocked("", 0) == "", "region unknown, a fresh config: nothing off");
        ok(effectiveBlocked("", 3) == "same", "Region 3, a fresh config: SAME off");
        ok(effectiveBlocked("+same", 1) == "", "Region 1, the owner switched SAME ON: on, and the + token is not published");
        ok(effectiveBlocked("same,seen@101", 2) == "same,dab", "Region 2, the owner switched SAME OFF: off (and DAB's default)");
        ok(effectiveBlocked("+dab,rtty,seen@101", 2) == "rtty", "Region 2, the owner switched DAB ON: on; their own list kept");
        ok(effectiveBlocked("dab,seen@101", 1) == "dab,same", "Region 1, the owner switched DAB off: off — never overwritten");
        ok(effectiveBlocked("lora+all,wefax,seen@101", 1) == "lora+all,wefax,same", "a mid-token + (lora+all) is the owner's option, kept");
        ok(effectiveBlocked("SAME,SEEN@101", 1) == "same", "case-insensitive, no doubled entry");
        // ★★ b101 DSC's per-band switches (splitBands): a plain "dsc" still means BOTH bands; both bands mean "dsc" too
        ok(effectiveBlocked("dsc,seen@101", 0) == "dsc,dsc-hf,dsc-vhf", "★ an old config's plain \"dsc\": both bands off, as before");
        ok(effectiveBlocked("dsc-vhf,seen@101", 0) == "dsc-vhf", "DSC – VHF off alone: HF DSC stays on (no plain dsc)");
        ok(effectiveBlocked("dsc-hf,seen@101", 0) == "dsc-hf", "DSC – HF off alone: VHF DSC stays on");
        ok(effectiveBlocked("dsc-hf,dsc-vhf,seen@101", 0) == "dsc-hf,dsc-vhf,dsc", "both bands off: the plain id too (every 'DSC at all?' reader)");
        ok(effectiveBlocked("dsc,dsc-vhf,seen@101", 0) == "dsc,dsc-vhf,dsc-hf", "a list naming both forms: nothing unblocked, nothing doubled");
        ok(effectiveBlocked("rtty,seen@101", 0) == "rtty", "no DSC token: nothing added");
        ok(withSplits(withSplits("dsc")) == "dsc,dsc-hf,dsc-vhf", "withSplits is idempotent");
        // ★★ b101 APRS and SELCAL per band, the same way
        ok(effectiveBlocked("aprs,selcal,seen@101", 0) == "aprs,selcal,aprs-hf,aprs-vhf,selcal-hf,selcal-vhf", "old plain aprs / selcal: both bands each");
        ok(effectiveBlocked("selcal-vhf,aprs-hf,seen@101", 0) == "selcal-vhf,aprs-hf", "one band each: nothing else");
        ok(splitOf("selcal") && splitOf("selcal")->byDial && splitOf("aprs") && !splitOf("aprs")->byDial, "SELCAL judged by the dial, APRS by its attach");
        ok(std::string(dialBand(8.9e6)) == "hf" && std::string(dialBand(127.4e6)) == "vhf", "dialBand: HF below 30 MHz, VHF above");
        {   Reach air; air.ranges = { { 108e6, 137e6 } };
            ok(live("selcal-vhf", air) && !live("selcal-hf", air) && live("selcal", air), "an airband-only radio: SELCAL – VHF only");
            Reach hf; hf.ranges = { { 0, 30e6 } };
            ok(live("aprs-hf", hf) && !live("aprs-vhf", hf), "an HF radio: APRS – HF only"); }
        {   // a list that has seen nothing past 11.x and says "leave new modes off": DSC's bands are new and off …
            const std::string e = effectiveBlocked("seen@0,newmodes@off", 0) + ",";
            ok(e.find("dsc-hf,") != std::string::npos && e.find("dsc-vhf,") != std::string::npos && e.find("dsc,") != std::string::npos,
               "new + off: both DSC bands off (and so the plain id)");
            // … and the owner ticking DSC – HF on keeps it on — the plain id is never new on its own
            const std::string f = "," + effectiveBlocked("seen@0,newmodes@off,+dsc-hf", 0) + ",";
            ok(f.find(",dsc-vhf,") != std::string::npos && f.find(",dsc-hf,") == std::string::npos && f.find(",dsc,") == std::string::npos,
               "…the owner ticked DSC – HF on: HF on, VHF still new-off, no plain \"dsc\" undoing the tick");
            ok(!newModeOff("dsc", tokens("seen@0,newmodes@off")), "the plain dsc is never NEW on its own (its bands are)");
        }
        {   // the halves' reach: a radio locked to 150–163 MHz has VHF DSC only; an HF radio HF DSC only
            Reach v; v.ranges = { { 150e6, 163e6 } }; v.locked = true;
            Reach h; h.ranges = { { 0, 30e6 } };
            ok(live("dsc-vhf", v) && !live("dsc-hf", v) && live("dsc", v), "locked 150–163 MHz: DSC – VHF reachable, DSC – HF not");
            ok(live("dsc-hf", h) && !live("dsc-vhf", h) && live("dsc", h), "an HF radio: DSC – HF reachable, DSC – VHF not");
            ok(splitOf("dsc") && splitOf("dsc")->bands.size() == 2 && !splitOf("navtex"), "DSC is split by band; NAVTEX is not");
        }
        // ★ beta96: the lists above carry "seen@<now>" (101 since b101 DSB) — without it a restricted list from before beta96 also turns its new switches off (test-new-modes.cpp)

        {   // ★★ beta93 → ★★★ beta96 the NEW-MODE rule (newModesState; test-new-modes.cpp has the full set). The list below
            //    names dvsig (generation 87), so the 90+ switches are new on it and — the radio being single-mode — off.
            const std::string D = "wfm,nfm,am,sam,sau,sal,ecssu,ecssl,amst,usb,lsb,cwu,cwl,drm,freedv,m17,dvsig";
            const std::string adsbOnly = D + ",dab,ism,ndb,ais,avdata,sondes";
            const std::string NEW = ",fctlm,satlabels,orbcomm,vormap,sat,dsb,voiceskim";   // ★ b101: DSB (101) too
            ok(effectiveBlocked(adsbOnly, 0) == adsbOnly + NEW, "★ an ADS-B-only list saved before VOR MAP: VOR MAP (and the 90+ switches) off, still ADS-B only");
            ok(effectiveBlocked(adsbOnly + ",+vormap", 0) == adsbOnly + ",sat,dsb,voiceskim", "…the owner ticked VOR MAP on (beta93's word, so the list is from 93+: nothing newer is new): on, and the + token is not published");
            ok(effectiveBlocked(adsbOnly + ",vormap", 0) == adsbOnly + ",vormap,sat,dsb,voiceskim", "…the owner switched it off themselves: off once, not doubled");
            ok(effectiveBlocked("", 0) == "", "a fresh config: nothing off");
            ok(effectiveBlocked(D, 1) == D + ",same,sat,dsb,voiceskim", "every demodulator off but every whole-radio mode on (not single-mode), Region 1: SAME's default and only this update's switch");
            const std::string vorOnly = adsbOnly + ",adsb";
            // ★★★ beta96 (926ba8f56) a list that names every whole-radio mode but VOR MAP is dated by the mode it LEFT ON (VOR MAP, 93):
            //     VOR MAP stays on (its only mode — test-server-vormap's owner list), only the switches newer than 93 come in off
            ok(effectiveBlocked(vorOnly, 0) == vorOnly + ",sat,dsb,voiceskim", "★ every whole-radio mode it names off but VOR MAP: dated by VOR MAP (93), so VOR MAP stays on and only SATELLITE (96) is new");
        }

        ok(regionJson(0).empty(), "region unknown: no region JSON at all");
        const std::string j1 = regionJson(1), j2 = regionJson(2);
        ok(has(j1, "\"region\":1") && has(j1, "\"id\":\"same\"") && !has(j1, "\"id\":\"dab\""), "Region 1 JSON: SAME's default only");
        ok(has(j2, "\"region\":2") && has(j2, "\"id\":\"dab\"") && !has(j2, "\"id\":\"same\""), "Region 2 JSON: DAB's default only");
    }

    // ── REACH ────────────────────────────────────────────────────────────────────────────────────────────────────
    const char* fixed[] = { "same", "dsc", "aprs", "navtex", "selcal", "cw", "psk", "jtty" };
    // A full-coverage radio (an SDRplay RSP: 1 kHz – 2 GHz)
    {
        Reach r{ reachRanges("sdrplay"), false };
        for (const char* id : fixed) ok(live(id, r), "RSP (1 kHz – 2 GHz): every fixed-frequency decoder is live");
        ok(live("rtty", r) && live("wefax", r), "decoders not in the table are never greyed");
    }
    // Airspy HF+ (500 Hz – 31 MHz, 60 – 260 MHz): reaches 162 MHz and HF — all live
    {
        Reach r{ reachRanges("airspyhf"), false };
        for (const char* id : fixed) ok(live(id, r), "HF+: every fixed-frequency decoder is live (HF, and 60–260 MHz)");
    }
    // USRP (50 MHz – 6 GHz): no HF
    {
        Reach r{ reachRanges("usrp"), false };
        ok(live("same", r) && live("aprs", r) && live("dsc", r) && live("selcal", r), "USRP: SAME, APRS, DSC (ch 70), SELCAL (airband) live");
        ok(!live("navtex", r), "USRP: NAVTEX greyed (no HF)");
        ok(has(whyNot("navtex", r), "Out of this radio's reach (50.0 MHz\xe2\x80\x93" "6.00 GHz)") && has(whyNot("navtex", r), "518"),
           "USRP: NAVTEX's reason gives the radio's range and NAVTEX's frequencies");
        ok(live("cw", r), "USRP: CW live (6 m and up)");
    }
    // An RTL without direct sampling (no HF): tuner from 24 MHz
    {
        Reach r{ reachRanges("rtl", 0, 0, 0, 0), false };
        ok(!live("navtex", r), "RTL, no direct sampling: NAVTEX greyed");
        ok(live("dsc", r) && live("same", r) && live("aprs", r) && live("selcal", r), "RTL, no DS: DSC (ch 70), SAME, APRS, SELCAL (airband) live");
        ok(live("cw", r) && live("psk", r), "RTL, no DS: CW / PSK live (10 m and up)");
        Reach ds{ reachRanges("rtl", 0, 0, 0, 2), false };
        ok(live("navtex", ds), "RTL with direct sampling: NAVTEX live (0–14.4 MHz)");
        Reach v4{ reachRanges("rtl", 0, 0, 0, 1), false };
        ok(live("navtex", v4), "RTL Blog V4 (its own upconverter): NAVTEX live");
    }
    // A LOCKED RANGE 88–96 MHz (the Dutch USRP)
    {
        Reach r{ { { 88e6, 96e6 } }, true };
        for (const char* id : fixed) ok(!live(id, r), "locked 88–96 MHz: every fixed-frequency decoder is greyed");
        const std::string w = whyNot("same", r);
        ok(w == "Outside this radio's locked range (88.0\xe2\x80\x93" "96.0 MHz) \xe2\x80\x94 SAME is at 162.400\xe2\x80\x93" "162.550 MHz",
           "locked 88–96 MHz: SAME's reason, word for word");
        ok(live("rtty", r), "locked 88–96 MHz: RTTY (not in the table) is not greyed by reach");
    }
    // A locked window that holds ONE SAME channel only (162.475 ± 0.1 MHz): live
    {
        Reach r{ { { 162.375e6, 162.475e6 + 6.25e3 } }, true };
        ok(live("same", r), "a locked window holding one SAME channel: live");
        Reach part{ { { 162.400e6 + 1e3, 162.4e6 + 20e3 } }, true };
        ok(!live("same", part), "a window cutting a SAME channel in half: greyed (a channel must fit whole)");
    }
    // SELCAL's airband is a BAND: any part of it will do
    {
        Reach r{ { { 125e6, 127e6 } }, true };
        ok(live("selcal", r), "locked 125–127 MHz: SELCAL live (part of the airband)");
        ok(!live("dsc", r), "locked 125–127 MHz: DSC greyed");
    }
    // An upconverter: an RTL behind a Ham It Up (LO 125 MHz, signed −125 MHz, passing 0–65 MHz)
    {
        Reach r{ reachRanges("rtl", -125e6, 0, 65e6, 0), false };
        ok(live("navtex", r), "RTL + Ham It Up: NAVTEX live (HF through the converter)");
        ok(!live("same", r), "RTL + Ham It Up: SAME greyed");
        ok(live("aprs", r), "RTL + Ham It Up: APRS live (HF APRS on 10.1476 MHz)");
        ok(live("dsc", r), "RTL + Ham It Up: DSC live (MF/HF channels)");
    }
    // The owner's allow list: FM broadcast only
    {
        Reach r{ reachRanges("rtl", 0, 0, 0, 1, "87.5-108MHz"), false };
        ok(!live("same", r) && !live("navtex", r) && !live("cw", r), "allow list FM only: SAME, NAVTEX, CW greyed");
        ok(has(whyNot("same", r), "87.5\xe2\x80\x93" "108.0 MHz"), "allow list FM only: the reason gives the range");
    }
    // ★ V12 9600 packet: 2 m or 70 cm; APRS (the packet decoder) also on 70 cm alone
    {
        Reach hf{ reachRanges("airspyhf"), false };
        ok(live("pkt9600", hf), "HF+: 9600 packet live (2 m is inside 60–260 MHz)");
        Reach l70{ { { 432e6, 438e6 } }, true };
        ok(live("pkt9600", l70) && live("aprs", l70), "locked 432–438 MHz: 9600 packet and the packet decoder live (70 cm)");
        Reach fm{ { { 88e6, 96e6 } }, true };
        ok(!live("pkt9600", fm) && has(whyNot("pkt9600", fm), "70 cm (420"), "locked 88–96 MHz: 9600 packet greyed with its bands");
        Reach hfOnly{ { { 30e3, 30e6 } }, false };
        ok(!live("pkt9600", hfOnly) && live("aprs", hfOnly), "HF only: 9600 greyed, APRS live (30 m HF packet)");
    }
    // Unknown reach: never grey
    {
        Reach r;
        for (const char* id : fixed) ok(live(id, r), "reach unknown: nothing greyed");
    }
    // DSC is available if ANY of its channels is reachable (an HF-only Icom range)
    {
        Reach r{ { { 30e3, 30e6 } }, false };
        ok(live("dsc", r) && live("navtex", r) && !live("same", r), "HF only: DSC (MF/HF) and NAVTEX live, SAME greyed");
    }

    std::printf("%s  %d passed, %d failed\n", fails ? "FAIL" : "ok", passes, fails);
    return fails ? 1 : 0;
}
