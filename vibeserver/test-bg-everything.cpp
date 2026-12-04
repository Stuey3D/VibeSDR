// test-bg-everything.cpp — DECODE EVERYTHING (TEST BUILD, branch rx888-everything, Stuart 2026-11-30): the plan, and
// what running it costs.
//
// Part 1 (always): the plan vibe_bg_everything.h writes for an RX888 (a locked range of 32.4 MS/s on 16.2 MHz) — every
// category present, nothing above 32.4 MHz, HFDL split into ≤ kMaxHfdlFreqs per VFO, the owner's own profiles kept
// byte for byte through parse/toJson with the tick on, the save refusing a hand-made HFDL stations VFO, and the switch
// not offered on a narrow lock or an unlocked radio.
//
// Part 2 (VIBE_EV_BENCH=<seconds>): the plan run through a REAL BgRunner exactly as the shim runs it on the RX888 —
// sharedFront (the radio's own bank hands it blocks: fftSizeForRate = 32768 points, 1318 blocks a second), 128 decoder
// slots (16 GB: the RAM ceiling), real decoders — in real time for N seconds on a synthetic capture (white noise ~40 dB
// under full scale with a carrier on every HFDL/DSC/NAVTEX/WEFAX/RTTY frequency). The bank's forward FFT is the RADIO's
// cost (bench-rx888 rx-front) and is NOT counted: the blocks are made once, before the clock starts, and cycled.
// Reports the process's CPU (getrusage) over the measured stretch and the runner's own per-VFO figures.
// ★ A quiet capture: the Band engines' activity gate decodes almost nothing on noise, so the Band figure is the floor —
//   a busy band costs what a listener's Band does (docs/v12/DIGITAL-SPOTS.md). Silent; bounded (~70 MB of blocks).
#include "vibe_bgdecode_ndb.h"
#include "vibe_bg_everything.h"
#include "vibe_avi_tx.h"   // ★ a synthetic HFDL burst (the test-hfdl modulator)

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <sys/resource.h>

using namespace vibe;
using cf32 = std::complex<float>;
static int fails = 0, passes = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); c ? passes++ : fails++; }

static constexpr double kRate = 32400000, kLock = 16200000;   // ★ the RX888's locked range at 64.8 MS/s ADC

static std::string tmpDir(const char* tag) {
    char t[256]; std::snprintf(t, sizeof t, "%s/bgev-%s-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp", tag);
    return mkdtemp(t) ? std::string(t) : std::string("/tmp");
}

static void planChecks() {
    std::printf("── the plan (RX888, 0–32.4 MHz) ──\n");
    std::string why;
    ok(bg::everything::offered(kRate, kLock, why), "offered on the RX888's lock");
    ok(!bg::everything::offered(kRate, 0, why) && !why.empty(), "not offered unlocked: " + why);
    ok(!bg::everything::offered(8000000, 6800000, why) && why.find("does not hold") != std::string::npos, "not offered on the Pi 500's 8 MS/s lock: " + why);
    const auto pl = bg::everything::build(kLock, kRate);
    std::map<std::string, int> dec, vfo;
    for (const auto& c : pl.cats) { dec[c.id] = c.decoders; vfo[c.id] = c.vfos; std::printf("    %-7s %3d decoder(s) in %2d VFO(s)  %s\n", c.id.c_str(), c.decoders, c.vfos, c.detail.c_str()); }
    std::printf("    total %d decoders in %d VFOs (= decoder slots)\n", pl.decoders(), pl.vfos());
    for (const auto& l : pl.left) std::printf("    left out: %s — %s\n", l.what.c_str(), l.why.c_str());
    ok(dec["dsc"] == 6, "DSC: all six MF/HF channels");
    ok(dec["navtex"] == 4, "NAVTEX: 424, 490, 518, 4209.5");
    { int bandVfos = 0; for (const auto& v : pl.profile.vfos) if (v.dec == "spots-band") bandVfos++;
      ok(bandVfos == 12 && dec["ft8"] == 10, "Band skimmers: all twelve bands 2200 m – 10 m (FT8 on the ten that have it)"); }
    ok(dec["hfdl"] >= 90, "HFDL: every listed frequency (" + std::to_string(dec["hfdl"]) + ")");
    ok(dec["wefax"] >= 60, "WEFAX: every station frequency in range (" + std::to_string(dec["wefax"]) + ")");
    ok(dec["rtty"] == 6 && dec["ndb"] == 1 && dec["sstv"] == 5, "DWD RTTY 6, NDB 1, SSTV 5");
    bool vhf = false, capOk = true, order = true;
    bg::installBandSpan();
    for (const auto& v : pl.profile.vfos) {
        if (v.hz > 32.4e6) vhf = true;
        for (double f : v.fax) if (f > 32.4e6) vhf = true;
        if (bg::isHfdlStations(v) && (v.fax.size() > bg::kMaxHfdlFreqs || v.fax.empty())) capOk = false;
        if (bg::isFaxStations(v) && (v.fax.size() > bg::kMaxFaxFreqs || v.fax.empty())) capOk = false;
        if (!bg::decoderDef(v.dec)) order = false;
    }
    ok(!vhf, "nothing above 32.4 MHz");
    ok(capOk, "HFDL ≤ 24 and WEFAX ≤ 8 frequencies a VFO");
    ok(order && pl.profile.vfos.front().dec == "dsc" && pl.profile.vfos.back().dec == "aprs-hf", "every row a known decoder; DSC first, APRS last (the shed order)");
    // ★ a VFO inside the window by the runner's own rule (place)
    bool inWin = true;
    for (const auto& v : pl.profile.vfos) {
        if (bg::isMultiStations(v) || bg::isNdbSkim(v)) continue;
        bg::BandSpan sp;
        const double at = bg::isBandSpots(v) && bg::bandSpan(v.hz, sp) ? sp.centreHz : v.hz;
        const double w = bg::isBandSpots(v) ? std::max(sp.centreHz - sp.loHz, sp.hiHz - sp.centreHz) : 0;
        if (std::fabs(at - kLock) + w > bg::halfWindowHz(kRate) + (w > 0 ? 3000 : 0)) inWin = false;
    }
    ok(inWin, "every VFO inside the locked window (the runner's rule)");

    std::printf("── the owner's setting ──\n");
    const std::string own = "{\"on\":true,\"waitMin\":5,\"profiles\":[{\"centre\":0,\"from\":\"00:00\",\"to\":\"00:00\",\"vfos\":[{\"hz\":7074000,\"mode\":\"usb\",\"dec\":\"spots-band\"}]}]}";
    bg::Config c; std::string err;
    ok(bg::parse(own, c, err) && !c.everything, "an older setting reads back with the tick off");
    ok(bg::toJson(c).find("everything") == std::string::npos, "…and saves back without it (byte for byte)");
    c.everything = true;
    const std::string with = bg::toJson(c);
    bg::Config d;
    ok(bg::parse(with, d, err) && d.everything && d.profiles.size() == 1 && d.profiles[0].vfos[0].hz == 7074000, "ticked: the owner's profile kept as it was");
    bg::Config off; off.everything = true; off.on = false;
    ok(bg::validate(off, kRate, err, 0, kLock), "ticked with background decoding itself off: the save accepts it");
    bg::Config hand; hand.on = true; bg::Profile p; bg::Vfo v; v.dec = "hfdl-stations"; v.fax = { 8977000 }; p.vfos.push_back(v); hand.profiles.push_back(p);
    ok(!bg::validate(hand, kRate, err, 0, kLock) && err.find("Decode everything") != std::string::npos, "a hand-made HFDL stations VFO is refused: " + err);
}

/** ★★★ b101 DECODE BY FAMILY (Stuart 12-02): the owner picks WHAT, the server makes the VFOs — selection → VFOs, the window
 *  clipping (an unlocked radio's chosen centre), single stations switched off, the setting's round trip, the page's query. */
static void familyChecks() {
    std::printf("── decode by family ──\n");
    namespace ev = bg::everything;
    const auto all = ev::build(kLock, kRate);
    ev::Select none; none.all = false;
    const auto empty = ev::build(kLock, kRate, none);
    ok(empty.vfos() == 0 && empty.decoders() == 0, "no family chosen: no VFOs");
    bool listed = true;
    for (const auto& c : empty.cats) if (c.items.empty() || c.chosen) listed = false;
    ok(listed && empty.cats.size() == ev::familyIds().size(), "…but every family still lists its stations (for the page): " + std::to_string(empty.cats.size()));
    ev::Select dsc; dsc.all = false; dsc.families = { "dsc", "hfdl" };
    const auto two = ev::build(kLock, kRate, dsc);
    int d = 0, h = 0, other = 0;
    for (const auto& c : two.cats) { if (c.id == "dsc") d = c.decoders; else if (c.id == "hfdl") h = c.decoders; else other += c.decoders; }
    int allH = 0; for (const auto& c : all.cats) if (c.id == "hfdl") allH = c.decoders;
    ok(d == 6 && h == allH && other == 0, "DSC + HFDL chosen: exactly those (" + std::to_string(d) + " + " + std::to_string(h) + ")");
    bool onlyThose = true;
    for (const auto& v : two.profile.vfos) if (v.dec != "dsc" && v.dec != "hfdl-stations") onlyThose = false;
    ok(onlyThose && two.vfos() < two.decoders(), "the server packs them: " + std::to_string(two.decoders()) + " decoders in " + std::to_string(two.vfos()) + " VFOs");
    // ★ a station switched off
    ev::Select sk = dsc; sk.skip = { "dsc:2187.5", "hfdl:21934" };
    const auto less = ev::build(kLock, kRate, sk);
    int d2 = 0, h2 = 0; bool offSeen = false;
    for (const auto& c : less.cats) { if (c.id == "dsc") d2 = c.decoders; if (c.id == "hfdl") h2 = c.decoders;
                                      for (const auto& it : c.items) if (it.key == "dsc:2187.5" && it.off && it.in) offSeen = true; }
    bool no2187 = true; for (const auto& v : less.profile.vfos) if (v.dec == "dsc" && std::fabs(v.hz - (2187500 - 1700)) < 1) no2187 = false;
    ok(d2 == 5 && h2 == allH - 1 && offSeen && no2187, "single stations switched off: DSC 2187.5 and HFDL 21934 gone, listed as off");
    // ★ an UNLOCKED radio's window: an RSP at 8 MS/s around 7 MHz
    ev::Select w; w.all = false; w.families = { "dsc", "navtex", "band", "wefax" };
    const auto win = ev::build(7000000, 8000000, w);
    bool inside = true, outsideListed = false, bandOk = false;
    for (const auto& v : win.profile.vfos) { if (v.hz > 0 && std::fabs(v.hz - 7e6) > bg::halfWindowHz(8e6) + 3000) inside = false;
                                             for (double f : v.fax) if (std::fabs(f - 7e6) > bg::halfWindowHz(8e6) + 3000) inside = false; }
    for (const auto& c : win.cats) for (const auto& it : c.items) {
        if (it.key == "dsc:16804.5" && !it.in) outsideListed = true;
        if (it.key == "ft8:40m" && it.in) bandOk = true;   // ★ b101's one "band" family still means every band mode
    }
    ok(inside && outsideListed && bandOk && win.profile.centreHz == 7000000, "a chosen centre (7 MHz, 8 MS/s): only what fits, 40 m in, DSC 16804.5 'outside range'");
    // ★ the setting round trip, and an older one unchanged
    bg::Config c; std::string err;
    ok(bg::parse("{\"on\":true,\"waitMin\":5,\"families\":[\"dsc\",\"hfdl\",\"bogus\",\"dsc\"],\"skip\":[\"hfdl:21934\"],\"famCentre\":7000000,\"profiles\":[]}", c, err)
       && c.families.size() == 2 && c.skip.size() == 1 && c.famCentreHz == 7000000, "families read (unknown + duplicate dropped), skip, famCentre");
    bg::Config c2;
    ok(bg::parse(bg::toJson(c), c2, err) && c2.families == c.families && c2.skip == c.skip && c2.famCentreHz == 7000000, "…and written back the same");
    bg::Config old;
    ok(bg::parse("{\"on\":true,\"waitMin\":5,\"profiles\":[]}", old, err) && bg::toJson(old).find("families") == std::string::npos
       && bg::toJson(old).find("famCentre") == std::string::npos, "an older setting: no family keys appear");
    // ★ the page's query (GET /vibeserver/bgplan)
    const std::string q = ev::planFromQuery("GET /vibeserver/bgplan?centre=16200000&rate=32400000&fam=dsc%2Cnavtex&skip=navtex%3A424 HTTP/1.1");
    ok(q.find("\"wholeHf\":true") != std::string::npos && q.find("\"k\":\"navtex:424\",\"l\":\"NAVTEX 424 kHz\",\"in\":true,\"off\":true") != std::string::npos,
       "the query: families + an escaped skip, every item keyed");
    ok(q.find("\"decoders\":9,") != std::string::npos, "…DSC 6 + NAVTEX 3 = 9 decoders");
    ok(ev::planFromQuery("GET /vibeserver/bgplan?rate=1 HTTP/1.1").find("error") != std::string::npos, "no centre: refused in words");
}

/** ★★★ b101-bg-in-range (Stuart 12-02) DECODE EVERYTHING IN RANGE on ANY radio: the list is whatever is decodable inside
 *  centre ± usable span / 2 — an RTL at 2.4 MS/s on 6 MHz, an RTL on 2 m, 162 MHz, 1090 MHz; the groups' "Enable all" (a
 *  whole group off = one "<family>:*" key) and single members; a band's unticked modes switched off in its Band VFO. */
static void inRangeChecks() {
    std::printf("── decode everything in range (any radio) ──\n");
    namespace ev = bg::everything;
    auto itemOf = [](const ev::Plan& p, const std::string& k) -> const ev::Item* {
        for (const auto& c : p.cats) for (const auto& it : c.items) if (it.key == k) return &it;
        return nullptr; };
    auto inR = [&](const ev::Plan& p, const std::string& k) { const auto* it = itemOf(p, k); return it && it->in; };
    auto catOf = [](const ev::Plan& p, const std::string& id) -> const ev::Cat* { for (const auto& c : p.cats) if (c.id == id) return &c; return nullptr; };
    // 1. an RTL at 2.4 MS/s, RF centre 6 MHz (4.85–7.15 MHz usable)
    const auto rtl = ev::build(6e6, 2.4e6);
    std::string lst;
    for (const auto& c : rtl.cats) for (const auto& it : c.items) if (it.in) lst += " " + it.key;
    std::printf("    in range:%s\n", lst.c_str());
    ok(inR(rtl, "ft8:40m") && inR(rtl, "ft4:40m") && inR(rtl, "js8:40m") && inR(rtl, "wspr:40m") && inR(rtl, "cw:40m") && inR(rtl, "rttyham:40m"),
       "RTL 2.4 MS/s @ 6 MHz: 40 m FT8, FT4, JS8, WSPR, CW, RTTY all in range");
    ok(inR(rtl, "ft8:60m") && inR(rtl, "dsc:6312") && inR(rtl, "hfdl:6559") && inR(rtl, "hfdl:5508"), "…and 60 m, DSC 6312, HFDL 5508 / 6559");
    ok(!inR(rtl, "ft8:20m") && !inR(rtl, "navtex:518") && !inR(rtl, "dsc:8414.5") && !inR(rtl, "aprs:144800"), "…not 20 m, NAVTEX 518, DSC 8414.5 or 2 m APRS");
    ok(rtl.whole.empty(), "…and no whole-radio mode in a 6 MHz window");
    int bv = 0; for (const auto& v : rtl.profile.vfos) if (v.dec == "spots-band") { bv++; if (std::fabs(v.hz - 6e6) > bg::halfWindowHz(2.4e6)) bv = -99; }
    ok(bv == 2, "one Band VFO each for 40 m and 60 m, inside the window");
    { const auto* h = itemOf(rtl, "hfdl:8977"); ok(h && h->label.find("Reykjavik") != std::string::npos, "an HFDL member is named by its station: " + (h ? h->label : std::string("?"))); }
    // ★ the station layout: station-table families carry their stations, band families do not
    { const auto* h = itemOf(rtl, "hfdl:17919"); const auto* w = itemOf(rtl, "wefax:4610"); const auto* f8 = itemOf(rtl, "ft8:40m");
      const auto* d = itemOf(rtl, "rtty:4583");
      ok(h && h->st.size() >= 4 && h->f == "17919 kHz" && std::find(h->st.begin(), h->st.end(), std::string("Agana (Guam)")) != h->st.end(),
         "HFDL 17919: every station that uses it (San Francisco, Molokai, Riverhead, Barrow, Guam), frequency alone '17919 kHz'");
      ok(w && !w->st.empty() && w->f == "4610 kHz", "WEFAX 4610: its station from the NWS table (" + (w && !w->st.empty() ? w->st[0] : std::string("?")) + ")");
      ok(d && d->st.size() == 1 && d->st[0] == "DWD Pinneberg", "weather RTTY: DWD Pinneberg");
      ok(f8 && f8->st.empty(), "FT8 40 m: a band item, no station");
      const auto nx = ev::build(1e6, 2.4e6);
      const auto* n518 = itemOf(nx, "navtex:518"); const auto* d2 = itemOf(nx, "dsc:2187.5");
      ok(n518 && n518->st.empty() && n518->f == "518 kHz \xc2\xb7 International" && itemOf(nx, "navtex:490")->f == "490 kHz \xc2\xb7 National",
         "NAVTEX: shared channels by NOMINAL frequency with their role (518 International, 490 National), no stations");
      ok(d2 && d2->st.empty() && d2->f == "2187.5 kHz \xc2\xb7 Distress & safety" && d2->sos, "DSC: by frequency, named and marked Distress & safety, no stations");
      { const auto p70 = ev::build(157e6, 2.4e6); const auto* c70 = itemOf(p70, "dsc:156525");   // ★ the plan outlives the pointer
        ok(c70 && c70->sos && c70->f.find("Ch 70 \xc2\xb7 Distress & safety") != std::string::npos, "VHF channel 70: Ch 70 · Distress & safety"); }
      // ★ the PUBLISHED frequency is what is shown — never the dial a decoder tunes (WEFAX dial = assigned − 1.9 kHz)
      bool pub = true; int nfax = 0;
      const auto wide = ev::build(16.2e6, 32.4e6);
      for (const auto& st : wefaxst::stations()) for (double k : st.khz) {
          const auto* it = itemOf(wide, "wefax:" + ev::khzS(k));
          if (!it) continue; nfax++;
          if (it->f != ev::khzS(k) + " kHz") pub = false; }
      for (double k : { 518.0, 490.0, 4209.5 }) { const auto* it = itemOf(wide, "navtex:" + ev::khzS(k)); if (!it || it->f.rfind(ev::khzS(k) + " kHz", 0) != 0) pub = false; }
      ok(pub && nfax > 50, "WEFAX (" + std::to_string(nfax) + ") and NAVTEX show the published / assigned frequency, not the dial");
      const std::string j = ev::planJson(rtl);
      ok(j.find("\"k\":\"hfdl:8977\"") != std::string::npos && j.find("\"s\":[\"Reykjavik\"],\"f\":\"8977 kHz\"") != std::string::npos,
         "…in the plan's JSON as s / f"); }
    // ★ only what THIS radio can tune: an RTL's 500 kHz floor, an Airspy R2's 24 MHz (vsTunableRanges in the shim)
    { ev::Select rtlR; rtlR.reach = { { 500e3, 1.766e9 } };
      const auto lo = ev::build(1e6, 2.4e6, rtlR);
      ok(inR(lo, "navtex:518") && !inR(lo, "navtex:490") && !inR(lo, "ndb"), "RTL reach at 1 MHz: NAVTEX 518 in, 490 and the NDB band (below 500 kHz) not");
      ev::Select r2; r2.reach = { { 24e6, 1.8e9 } };
      int n = 0; for (const auto& c : ev::build(6e6, 2.4e6, r2).cats) for (const auto& it : c.items) if (it.in) n++;
      ok(n == 0, "an Airspy R2 (24 MHz up) at 6 MHz: nothing in range"); }
    // 2. VHF / UHF windows
    const auto two = ev::build(144.8e6, 2.4e6);
    ok(inR(two, "aprs:144800") && inR(two, "ft8:2m") && inR(two, "ft4:2m") && !inR(two, "ft8:40m"), "RTL on 2 m: APRS 144.800, 2 m FT8 / FT4 — no HF");
    ev::Select us; us.aprsHz = 144.390e6;
    ok(inR(ev::build(144.8e6, 2.4e6, us), "aprs:144390"), "…APRS on the region's channel (144.390 in the Americas)");
    const auto ais = ev::build(162e6, 2.4e6);
    bool aisW = false, dscV = inR(ais, "dsc:156525"); for (const auto& w : ais.whole) if (w.id == "ais") aisW = true;
    ok(aisW && !dscV, "162 MHz: AIS listed as a whole-radio mode (DSC ch 70 at 156.525 is outside 160.85–163.15)");
    ok(inR(ev::build(157e6, 2.4e6), "dsc:156525"), "157 MHz: DSC channel 70 is a VFO");
    bool adsb = false; for (const auto& w : ev::build(1090e6, 2.4e6).whole) if (w.id == "adsb") adsb = true;
    ok(adsb, "1090 MHz: ADS-B listed as a whole-radio mode");
    // 3. "Enable all": a group off is one key; re-ticked it is all back — a single member's own tick survives either way
    ev::Select g; g.skip = { "hfdl:*" };
    const auto off = ev::build(6e6, 2.4e6, g);
    bool allOff = true; for (const auto& it : catOf(off, "hfdl")->items) if (!it.off) allOff = false;
    bool noHfdl = true; for (const auto& v : off.profile.vfos) if (v.dec == "hfdl-stations") noHfdl = false;
    ok(allOff && noHfdl && catOf(off, "hfdl")->decoders == 0, "group untick (hfdl:*): every HFDL member off, no HFDL VFO");
    ok(catOf(off, "dsc")->decoders == catOf(rtl, "dsc")->decoders, "…the other groups untouched");
    ev::Select g2; g2.skip = { "hfdl:5508" };
    const auto one = ev::build(6e6, 2.4e6, g2);
    ok(catOf(one, "hfdl")->decoders == catOf(rtl, "hfdl")->decoders - 1 && itemOf(one, "hfdl:5508")->off && !itemOf(one, "hfdl:6559")->off,
       "a single member off (Stuart's Guam case): that one only, the rest keep running");
    ok(catOf(ev::build(6e6, 2.4e6, ev::Select{}), "hfdl")->decoders == catOf(rtl, "hfdl")->decoders, "group re-ticked (key removed): all back");
    // 4. a band MODE unticked: the band's VFO keeps running, that mode switched off in it
    ev::Select ws; ws.skip = { "wspr:40m", "cw:*" };
    const auto wp = ev::build(6e6, 2.4e6, ws);
    bool fine = false;
    for (const auto& v : wp.profile.vfos) if (v.dec == "spots-band" && std::fabs(v.hz - 7.06e6) < 60e3) {
        auto has = [&](const char* m) { return std::find(v.off.begin(), v.off.end(), std::string(m)) != v.off.end(); };
        fine = has("WSPR") && has("CW") && !has("FT8") && !has("JS8"); }
    ok(fine, "WSPR 40 m + all CW unticked: the 40 m Band VFO runs with WSPR and CW off, FT8 / JS8 on");
    ev::Select ws2; ws2.skip = { "ft8:60m", "ft4:60m", "wspr:60m", "fst4:60m", "js8:60m", "ft2:60m", "jtty:60m", "psk:60m", "cw:60m", "rttyham:60m",
                                  "q65:60m", "msk144:60m" };
    int bv2 = 0; for (const auto& v : ev::build(6e6, 2.4e6, ws2).profile.vfos) if (v.dec == "spots-band") bv2++;
    ok(bv2 == 1, "every mode of 60 m unticked: no 60 m Band VFO at all");
    // ★ older b101 keys still mean what they meant
    ev::Select leg; leg.all = false; leg.families = { "band" }; leg.skip = { "band:40m" };
    const auto lp = ev::build(6e6, 2.4e6, leg);
    ok(!itemOf(lp, "ft8:60m")->off && itemOf(lp, "ft8:40m")->off && catOf(lp, "ft8")->chosen, "b101's \"band\" family and \"band:40m\" skip still read");
    // 5. the setting: the new keys round trip, absent when unset; Vfo::off kept through toJson
    bg::Config c; std::string err;
    ok(bg::parse("{\"on\":true,\"waitMin\":5,\"everything\":true,\"skip\":[\"hfdl:*\",\"wspr:40m\"],\"famCentre\":6000000,\"famRate\":2400000,\"lockedWait\":true,\"profiles\":[]}", c, err)
       && c.famRateHz == 2400000 && c.lockedWait && c.skip.size() == 2, "famRate, lockedWait and a group key read");
    bg::Config c2;
    ok(bg::parse(bg::toJson(c), c2, err) && c2.famRateHz == 2400000 && c2.lockedWait && c2.skip == c.skip, "…and written back the same (persisted across a restart)");
    bg::Config o2; ok(bg::parse("{\"on\":true,\"waitMin\":5,\"profiles\":[]}", o2, err) && bg::toJson(o2).find("famRate") == std::string::npos
                      && bg::toJson(o2).find("lockedWait") == std::string::npos, "an older setting: neither key appears");
    bg::Config pc; pc.profiles = { wp.profile };
    bg::Config pc2; ok(bg::parse(bg::toJson(pc), pc2, err) && bg::toJson(pc2) == bg::toJson(pc) && bg::toJson(pc).find("\"off\":[") != std::string::npos,
                       "a Band VFO's switched-off modes survive toJson / parse");
    // 5b. ★ the MASTER switch: nothing of the plan runs with Background Decoding off; a b101 setting is migrated ON
    { bg::Config m;
      ok(bg::parse("{\"on\":false,\"waitMin\":5,\"everything\":true,\"master\":true,\"profiles\":[]}", m, err) && !m.on && !m.migratedOn && !bg::planRuns(m),
         "master OFF (a new setting): the plan does not run — no VFOs planned or started");
      bg::Config m2;
      ok(bg::parse("{\"on\":true,\"waitMin\":5,\"everything\":true,\"master\":true,\"profiles\":[]}", m2, err) && bg::planRuns(m2), "master ON: it runs");
      bg::Config b1;
      ok(bg::parse("{\"on\":false,\"waitMin\":5,\"families\":[\"dsc\"],\"profiles\":[]}", b1, err) && b1.on && b1.migratedOn && bg::planRuns(b1),
         "a b101 setting (families, switch off, no master key) is migrated ON, so it does not silently stop");
      bg::Config b2;
      ok(bg::parse(bg::toJson(b1), b2, err) && b2.on && !b2.migratedOn && bg::toJson(b1).find("\"master\":true") != std::string::npos, "…and saves back in the new shape");
      bg::Config p0;
      ok(bg::parse("{\"on\":false,\"waitMin\":5,\"profiles\":[]}", p0, err) && !p0.on && !p0.migratedOn && bg::toJson(p0).find("master") == std::string::npos,
         "an older setting without everything / families: untouched"); }
    // 6. the query carries the region's APRS channel
    ok(ev::planFromQuery("GET /vibeserver/bgplan?centre=144800000&rate=2400000&all=1 HTTP/1.1", 144.390e6).find("\"k\":\"aprs:144390\"") != std::string::npos,
       "the page's query: the server's own APRS channel");
}

/** ★★ The HFDL stations VFO DECODES: a real BgRunner (its own channeliser, 1.152 MS/s on 8.93 MHz), one VFO with four
 *  ground-station frequencies, and synthetic HFDL bursts (the test-hfdl modulator, 20 dB SNR) on one of them, interpolated
 *  up to the capture and put on that channel's carrier (dial + 1440 Hz) — fed in real time. The group decoder must report
 *  the messages, and the radio's aircraft table must hold the flight. */
static void hfdlDecodes() {
    std::printf("── an HFDL stations VFO decodes (one slice, four frequencies) ──\n");
    const double L = 160, fs = vibehfdl::kWorkRate * L, centre = 8930000;
    const double dial = 8942000;
    bg::BgRunner r;
    FileSlots slots("", [] { return 4; });
    bg::BgRunner::Params p;
    p.profileIdx = 0; p.sampleRate = fs; p.centreHz = centre; p.slots = &slots;
    { int n = 4096; while (n < 65536 && n < fs / 40.0) n <<= 1; p.fftSize = n; }   // ★ the shim's bgParams
    bg::Vfo v; v.hz = 0; v.mode = "usb"; v.dec = "hfdl-stations"; v.fax = { 8885000, 8927000, dial, 8977000 };
    p.profile.vfos.push_back(v);
    std::vector<std::string> logs; std::mutex lm;
    p.log = [&](const std::string& l) { std::lock_guard<std::mutex> lk(lm); logs.push_back(l); };
    setenv("VIBE_DSP_THREADS", "1", 1);
    r.start(p);
    ok(r.decodersRunning() == 1 && slots.inUse() == 1, "one VFO, one decoder slot for its four frequencies");
    // three bursts, each its own flight, 3 s of quiet between
    std::mt19937 rng(11);
    std::vector<cf32> base;
    const char* flights[3] = { "EVA101", "EVB202", "EVC303" };
    for (int b = 0; b < 3; ++b) {
        auto mp = vibeavitx::hfdlPerfMpdu(40 + b, 7, flights[b], 53.1 + b, -10.2);
        std::vector<cf32> sym, x;
        vibeavitx::hfdlSymbols(1, mp, sym);
        vibeavitx::hfdlModulate(sym, x, 0.0, 20.0, -99.0, 0, rng);
        base.insert(base.end(), x.begin(), x.end());
        base.insert(base.end(), (size_t)(vibehfdl::kWorkRate * 3), cf32(0, 0));   // ★ 3 s apart (back to back, one Demod holds the first)
    }
    base.insert(base.end(), (size_t)(vibehfdl::kWorkRate * 2), cf32(0, 0));   // ★ the decoder holds a burst until its longest end
    {   // ★ the reference: the same baseband straight into one Demod (what a single HFDL VFO's decoder hears)
        vibehfdl::Demod d(vibehfdl::kWorkRate); int n = 0;
        for (size_t o = 0; o < base.size(); o += 4096) d.feed(base.data() + o, int(std::min<size_t>(4096, base.size() - o)), [&](const vibehfdl::Message&) { ++n; });
        std::printf("    reference: one Demod on the baseband hears %d of 3\n", n);
    }
    const double w = 2 * M_PI * (dial + vibehfdl::kCarrierOffsetHz - centre) / fs;
    std::complex<double> ph(1, 0); const std::complex<double> rot = std::polar(1.0, w);
    std::mt19937 g(3); std::normal_distribution<float> nd(0, 0.002f);
    const size_t total = (size_t)((base.size() - 1) * L);
    const size_t chunk = (size_t)(fs / 50);   // 20 ms
    std::vector<cf32> out(chunk);
    const auto t0 = std::chrono::steady_clock::now();
    for (size_t o = 0; o < total; o += chunk) {
        const size_t n = std::min(chunk, total - o);
        for (size_t i = 0; i < n; ++i) {
            const double t = (double)(o + i) / L; const size_t k = (size_t)t; const float f = (float)(t - k);
            const cf32 s = base[k] * (1.0f - f) + base[std::min(k + 1, base.size() - 1)] * f;
            out[i] = s * cf32((float)ph.real(), (float)ph.imag()) + cf32(nd(g), nd(g));
            ph *= rot;
        }
        ph /= std::abs(ph);
        r.feedIq(out.data(), (int)n);
        const double due = (double)(o + n) / fs;   // ★ real time — the runner's queue holds half a second
        std::this_thread::sleep_until(t0 + std::chrono::duration<double>(due));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    const std::string sj = r.statusJson();
    const size_t q = sj.find("\"msgs\":");
    const long msgs = q == std::string::npos ? -1 : std::atol(sj.c_str() + q + 7);
    ok(msgs >= 3, "the group decoder reports the bursts (" + std::to_string(msgs) + " messages)");
    ok(sj.find("HFDL 8942 kHz") != std::string::npos && sj.find("\"state\":\"running\"") != std::string::npos, "its frequencies listed, running, on the admin line");
    const std::string aj = vibeavi::sharedTracker().json(vibeUtcNow());
    for (const char* f : flights) std::printf("    %s %s\n", f, aj.find(f) != std::string::npos ? "in the table" : "not heard");
    if (std::getenv("VIBE_EV_LOG")) std::printf("%s\n", aj.c_str());
    ok(aj.find("EVB202") != std::string::npos, "the flight is in the radio's aircraft table (the HFDL map)");
    ok(r.droppedSamples() == 0, "no IQ dropped");
    r.stop();
    ok(slots.inUse() == 0, "stopped — the slot is back");
}

static double cpuSec(double* sys = nullptr) {
    rusage u{}; getrusage(RUSAGE_SELF, &u);
    if (sys) *sys = u.ru_stime.tv_sec + u.ru_stime.tv_usec / 1e6;
    return u.ru_utime.tv_sec + u.ru_utime.tv_usec / 1e6 + u.ru_stime.tv_sec + u.ru_stime.tv_usec / 1e6;
}

static void bench(double seconds) {
    std::printf("── the plan running (real time, %.0f s measured) ──\n", seconds);
    const int fft = 32768;   // ★ fftSizeForRate(32.4 MS/s) — the shared bank's
    auto pl = bg::everything::build(kLock, kRate);
    // ★ VIBE_EV_ONLY=dsc,hfdl,…: only those categories' rows (each one's own cost)
    if (const char* only = std::getenv("VIBE_EV_ONLY")) {
        const std::string o = std::string(",") + only + ",";
        auto catOf = [](const bg::Vfo& v) -> std::string {
            if (v.dec == "dsc") return "dsc"; if (v.dec == "navtex") return "navtex"; if (v.dec == "spots-band") return "band";
            if (v.dec == "hfdl-stations") return "hfdl"; if (v.dec == "wefax-stations") return "wefax"; if (v.dec == "rtty-weather") return "rtty";
            if (v.dec == "ndb-skim") return "ndb"; return "sstv"; };
        std::vector<bg::Vfo> keep;
        for (const auto& v : pl.profile.vfos) if (o.find("," + catOf(v) + ",") != std::string::npos) keep.push_back(v);
        pl.profile.vfos = keep;
        std::printf("  only %s: %zu VFOs\n", only, keep.size());
    }
    // ★ the capture: noise + a carrier ~20 dB over it on every fixed frequency of the plan (each decoder's demodulator and
    //   detector sees signal, not silence), made into the bank's blocks once — never timed
    std::vector<double> car;
    for (const auto& v : pl.profile.vfos) { if (v.hz > 0) car.push_back(v.hz + 1500); for (double f : v.fax) car.push_back(f + 1000); }
    const int nBlocks = 256;
    vibedsp::Channelizer ch(fft);
    const int hop = ch.hop();
    std::vector<cf32> blocks; blocks.reserve((size_t)nBlocks * fft);
    {
        std::mt19937 g(7); std::normal_distribution<float> nd(0, 0.01f);
        std::vector<cf32> x((size_t)hop);
        // ★ each carrier a unit phasor turned by its own step every sample (renormalised once a block)
        std::vector<std::complex<double>> ph(car.size(), std::complex<double>(0.001, 0.0)), rot(car.size());
        for (size_t k = 0; k < car.size(); ++k) rot[k] = std::polar(1.0, 2 * M_PI * (car[k] - kLock) / kRate);
        long long made = 0;
        while ((int)(blocks.size() / fft) < nBlocks) {
            for (int i = 0; i < hop; ++i) x[(size_t)i] = cf32(nd(g), nd(g));
            for (size_t k = 0; k < car.size(); ++k) {
                std::complex<double> z = ph[k]; const std::complex<double> w = rot[k];
                for (int i = 0; i < hop; ++i) { x[(size_t)i] += cf32((float)z.real(), (float)z.imag()); z *= w; }
                ph[k] = z * (0.001 / std::abs(z));
            }
            ch.feed(x.data(), hop, [&](const cf32* bins, int n) { if ((int)(blocks.size() / fft) < nBlocks) blocks.insert(blocks.end(), bins, bins + n); });
            if (++made > nBlocks * 4) break;
        }
    }
    std::printf("  %d blocks of %d bins made (%.0f ms of capture, cycled); %zu carriers\n", (int)(blocks.size() / fft), fft, 1000.0 * nBlocks * hop / kRate, car.size());

    gallery::Store gs; gs.setDir(tmpDir("gal")); gs.setLimitBytes(200ull << 20);
    vibestations::Store st(nullptr, false);
    FileSlots slots("", [] { return 128; });
    bg::BgRunner r;
    bg::BgRunner::Params p;
    p.profileIdx = 0; p.profile = pl.profile; p.sampleRate = kRate; p.centreHz = kLock; p.fftSize = fft; p.sharedFront = true;
    p.slots = &slots; p.store = &gs; p.stations = &st; p.lat = 52.29; p.lon = -0.85;
    p.ndbMake = bg::makeNdbFeedFactory(&gs);
    std::mutex lm; std::vector<std::string> logs;
    p.log = [&](const std::string& l) { std::lock_guard<std::mutex> lk(lm); logs.push_back(l); };
    // ★ every multi-core server splits each RxPipeline's demodulator onto its own thread (vibe_thread_layout.h)
    setenv("VIBE_DSP_THREADS", "1", 1);
    r.start(p);
    std::printf("  started: %d decoders running, %d slots in use\n", r.decodersRunning(), slots.inUse());

    const double blockSec = hop / kRate;
    const auto t0 = std::chrono::steady_clock::now();
    const double warm = 10.0;
    double c0 = -1, s0 = 0; std::chrono::steady_clock::time_point m0;
    long long bi = 0;
    double lastStat = 0;
    for (;;) {
        const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (c0 < 0 && el >= warm) { c0 = cpuSec(&s0); m0 = std::chrono::steady_clock::now(); }
        if (el >= warm + seconds) break;
        if (el - lastStat >= 2.0) { lastStat = el; (void)r.statusJson(); }   // ★ the runner keeps a ~10 s CPU window from these
        // ★ real time: feed the blocks due by now (the radio's pace), then sleep a little
        while (bi * blockSec < el) {
            const cf32* b = blocks.data() + (size_t)(bi % nBlocks) * fft;
            r.feedBlock(b, fft, bi, NAN, false);
            ++bi;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - m0).count();
    double s1 = 0;
    const double used = cpuSec(&s1) - c0;
    const std::string sj = r.statusJson();
    std::printf("  process CPU over %.1f s: %.1f %% of one core (%.2f cores) — includes this bench's block hand-over (the shim's copy into the runner's queue)\n",
                wall, 100.0 * used / wall, used / wall);
    std::printf("  of which the kernel (system time: thread wake-ups, locks): %.1f %% of one core\n", 100.0 * (s1 - s0) / wall);
    std::printf("  dropped samples: %llu\n", (unsigned long long)r.droppedSamples());
    std::printf("  worker: its cuts %.1f %% of one core; longest stretch %.0f ms, %llu over 200 ms; longest other hold of the channel lock %.0f ms\n",
                100.0 * (r.workerCpuNs() / 1e9) / std::max(1.0, wall + warm), r.stallMaxMs(), (unsigned long long)r.stallsOver(), r.chanHoldMaxMs());
    // ★ the runner's own figures per category (its accounting: each VFO's cut + demodulator + decoder)
    {
        std::map<std::string, double> cat;
        size_t at = sj.find("\"vfos\":[");
        double chanPct = 0;
        { const size_t q = sj.find("\"channelsCpuPct\":"); if (q != std::string::npos) chanPct = std::atof(sj.c_str() + q + 17); }
        while (at != std::string::npos) {
            const size_t d = sj.find("\"dec\":\"", at); if (d == std::string::npos) break;
            const size_t de = sj.find('"', d + 7);
            const std::string dec = sj.substr(d + 7, de - d - 7);
            const size_t c = sj.find("\"cpuPct\":", de); if (c == std::string::npos) break;
            cat[dec] += std::atof(sj.c_str() + c + 9);
            at = sj.find("{\"hz\":", c);
        }
        std::printf("  runner's own accounting (%% of one core): channels/shared %.1f", chanPct);
        for (const auto& kv : cat) std::printf(" · %s %.1f", kv.first.c_str(), kv.second);
        std::printf("\n");
    }
    int waiting = 0;
    { size_t q = 0; while ((q = sj.find("\"state\":\"paused\"", q)) != std::string::npos) { ++waiting; ++q; } }
    ok(waiting == 0, "every VFO decoding (none waiting for a slot) — " + std::to_string(waiting) + " paused");
    ok(r.droppedSamples() == 0, "no IQ dropped by the runner");
    r.stop();
    if (std::getenv("VIBE_EV_LOG")) for (const auto& l : logs) std::printf("    log: %s\n", l.c_str());
}

int main() {
    /* ★ b101 VIBE_EV_PLANQ="GET /vibeserver/bgplan?…": print the planner's answer to that request line and stop — the stub
     *  server behind scripts/test-setup-rx888-shots.mjs answers the Setup page's family plan with the REAL planner this way. */
    if (const char* q = std::getenv("VIBE_EV_PLANQ")) { std::printf("%s\n", bg::everything::planFromQuery(q).c_str()); return 0; }
    planChecks();
    familyChecks();
    inRangeChecks();
    hfdlDecodes();
    if (const char* e = std::getenv("VIBE_EV_BENCH")) bench(std::max(5.0, std::atof(e)));
    std::printf("\n%d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
