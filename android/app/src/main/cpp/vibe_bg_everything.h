// vibe_bg_everything.h — DECODE EVERYTHING (TEST BUILD, branch rx888-everything, Stuart 2026-11-30).
//
// Stuart, watching the RX888 live: "i would love just for this test build a single button to enable everything. I want to
// decode everything simultaneously. All band skimming, all wefax, all non amateur rtty, all hfdl, all dsc, all ndb, all
// navtex, all sstv and anything else we can decode that I've forgotten".
//
// ★★★ NOT A SECOND DECODING SYSTEM. This only WRITES A PROFILE — the same vibe::bg::Profile an owner builds by hand — for
//     the radio's locked window, and the shim's bgTick runs it through the ordinary BgRunner (one channel per VFO off the
//     radio's shared bank, decoder slots, the box's CPU budget, the load ladder, easing for listeners, the registry). The
//     owner's own profiles are never touched: Config::everything off = they run again exactly as they were.
//
// ★★ OFFERED ONLY WHERE IT CAN WORK (AGENTS.md: no dead control): a LOCKED radio whose window holds every amateur HF band
//    160–10 m (an RX888 at 64.8 MS/s: 0–32.4 MHz). Anywhere else offered() says why and the Setup tick is not drawn.
//
// ★★ THE ORDER IS THE PRIORITY (the runner's rank: under a slot or CPU shortage the LAST row gives way first): the safety
//    channels (DSC, NAVTEX — cheap), then the band skimmers (Stuart's PSK Reporter goal), HFDL, WEFAX, weather RTTY, NDB,
//    SSTV. Depth drops before bands (digi_load_ladder.h) and the box's budget sheds in its own order (vibe_bg_budget.h);
//    every VFO that waits says why on the admin page and in the log — nothing is cut silently.
//
// ★ WHERE THE FREQUENCIES COME FROM — the server's own tables wherever they exist:
//    · Band skimming: decoders/digi_bands.h bands() + the registered modes' span (FT8, FT4, WSPR, FST4/FST4W, JS8, FT2, JTTY,
//      PSK; the Band VFO's own CW / RTTY / wide-PSK chips read each band's CW and digimode segments, vibe_skim_bands.h).
//    · WEFAX: vibe_wefax_stations.h (NWS "Worldwide Marine Radiofacsimile Broadcast Schedules", 2025) — every frequency.
//    · NAVTEX: vibe_navtex_stations.h's frequencies (NGA Pub. 117): 424, 490, 518, 4209.5 kHz.
//    · DSC: the GMDSS distress and safety channels of vibe_decoder_reach.h (ITU RR Appendix 15): 2187.5, 4207.5, 6312,
//      8414.5, 12577, 16804.5 kHz.
//    · NDB: the NDB skimmer's own band (190–535 kHz, kNdbBandLoHz/HiHz).
//    ADDED HERE (the server had no list):
//    · HFDL — the ground stations' frequencies (kHz), as published in dumphfdl's etc/systable.conf (version 52,
//      github.com/szpajder/dumphfdl — READ for the facts, a frequency table; no code taken). The live system table each
//      ground station squitters can change them; this is the published snapshot.
//    · Weather RTTY — DWD Pinneberg (50 Bd / 450 Hz): 147.3, 4583, 7646, 10100.8, 11039, 14467.3 kHz — the client's curated
//      table (src/utils/knownSignals.ts DWD_RTTY, DWD's published Sendeplan).
//    · SSTV — the amateur SSTV calling frequencies: 3.735 and 7.171 MHz LSB (7171 is already this server's own note,
//      vibe_bgdecode_config.h), 14.230, 21.340, 28.680 MHz USB.
#pragma once
#include "vibe_bgdecode_band.h"     // ★ bandSpan (the registry of modes) for the Band VFOs
#include "vibe_bgdecode_config.h"
#include "vibe_wefax_stations.h"
#include "decoders/digi_bands.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace vibe {
namespace bg {
namespace everything {

/** HFDL ground stations and their frequencies, kHz (dumphfdl etc/systable.conf v52 — see the file note). ★★★ b101-bg-in-range:
 *  named, so Decode everything in range can say whose frequency it is ("8977 kHz · Reykjavik") — Stuart unticks a station he
 *  cannot hear. A frequency several stations share is one decoder, named after all of them. */
struct HfdlStation { const char* name; std::vector<double> khz; };
inline const std::vector<HfdlStation>& hfdlStations() {
    static const std::vector<HfdlStation> v = {
        { "San Francisco", { 21934, 17919, 13276, 11327, 10081, 8927, 6559, 5508 } },
        { "Molokai",       { 21937, 17919, 13324, 13312, 13276, 11348, 11312, 10027, 8936, 8912, 6565, 5514 } },
        { "Reykjavik",     { 17985, 15025, 11184, 8977, 6712, 5720, 3900 } },
        { "Riverhead",     { 21931, 17919, 13276, 11387, 8912, 6661, 5652 } },
        { "Auckland",      { 17916, 13351, 10084, 8921, 6535, 5583 } },
        { "Hat Yai",       { 21949, 17928, 13270, 10066, 8825, 6535, 5655 } },
        { "Shannon",       { 11384, 10081, 8942, 8843, 6532, 5547, 3455, 2998 } },
        { "Johannesburg",  { 21949, 17922, 13321, 11321, 8834, 5529, 4681, 3016 } },
        { "Barrow",        { 21937, 21928, 17934, 17919, 11354, 10093, 10027, 8936, 8927, 6646, 5544, 5538, 5529, 4687, 4654,
                             3497, 3007, 2992, 2944 } },
        { "Muan",          { 21931, 17958, 13342, 10060, 8939, 6619, 5502, 2941 } },
        { "Albrook",       { 17901, 13264, 10063, 8894, 6589, 5589 } },
        { "Santa Cruz",    { 21997, 17916, 13315, 11318, 8957, 6628, 4660 } },
        { "Krasnoyarsk",   { 21990, 17912, 13321, 10087, 8886, 6596, 5622 } },
        { "Al Muharraq",   { 21982, 17967, 13312, 10030, 8885, 6646, 5544, 2986 } },
        { "Agana (Guam)",  { 21928, 17919, 13312, 11306, 8927, 6652, 5451 } },
        { "Canarias",      { 21955, 17928, 13303, 11348, 8948, 6529 } },
    };
    return v;
}
/** Every HFDL frequency, kHz, each once (the table's order). */
inline const std::vector<double>& hfdlKhz() {
    static const std::vector<double> v = [] {
        std::vector<double> o;
        for (const auto& st : hfdlStations()) for (double k : st.khz) if (std::find(o.begin(), o.end(), k) == o.end()) o.push_back(k);
        return o;
    }();
    return v;
}
/** The stations that use an HFDL frequency, for its label: "Reykjavik", "San Francisco, Molokai +3". */
inline std::string hfdlWho(double khz) {
    std::vector<const char*> n;
    for (const auto& st : hfdlStations()) if (std::find(st.khz.begin(), st.khz.end(), khz) != st.khz.end()) n.push_back(st.name);
    std::string o;
    for (size_t i = 0; i < n.size() && i < 2; i++) o += std::string(i ? ", " : "") + n[i];
    if (n.size() > 2) o += " +" + std::to_string(n.size() - 2);
    return o;
}
/** DWD Pinneberg's RTTY (centre frequencies, kHz — knownSignals.ts DWD_RTTY). */
inline const std::vector<double>& dwdRttyKhz() { static const std::vector<double> v = { 147.3, 4583, 7646, 10100.8, 11039, 14467.3 }; return v; }
/** GMDSS MF/HF DSC (ITU RR Appendix 15 — the channels vibe_decoder_reach.h gates), kHz. */
inline const std::vector<double>& dscKhz() { static const std::vector<double> v = { 2187.5, 4207.5, 6312, 8414.5, 12577, 16804.5 }; return v; }
/** NAVTEX (vibe_navtex_stations.h's frequencies), kHz — 518 (international) first. */
inline const std::vector<double>& navtexKhz() { static const std::vector<double> v = { 518, 490, 4209.5, 424 }; return v; }
/** SSTV calling frequencies (dial, kHz) and their sideband. */
struct SstvDial { double khz; const char* mode; };
inline const std::vector<SstvDial>& sstvDials() {
    static const std::vector<SstvDial> v = { { 3735, "lsb" }, { 7171, "lsb" }, { 14230, "usb" }, { 21340, "usb" }, { 28680, "usb" } };
    return v;
}
/** The band skimmers' order (the busiest bands first, so a shortage takes the quietest last-ranked ones). */
inline const std::vector<const char*>& bandOrder() {
    // ★★★ b101-bg-in-range: VHF/UHF after HF (an RTL on 2 m lists its FT8 / FT4 / Q65 / MSK144 too)
    static const std::vector<const char*> v = { "20m", "40m", "80m", "30m", "17m", "15m", "160m", "60m", "12m", "10m", "630m", "2200m",
                                                "6m", "4m", "2m", "70cm", "23cm" };
    return v;
}

/** ★★★ b101 (Stuart 12-02: "make the background decoding profiles better suited for a wideband SDR") ONE STATION OR BAND
 *  the owner can switch off — `key` is stable ("dsc:2187.5", "ft8:20m", "hfdl:21934", "wefax:4610", "rtty:4583", "ndb",
 *  "sstv:14230", "aprs:144800"), `in` = inside the window (else the page greys it "outside range"), `off` = the owner
 *  switched it off. ★★★ b101-bg-in-range: a band skimmer is one item per MODE and band ("ft8:40m", "cw:40m") — the groups
 *  are the modes (Stuart: "HFDL, DSC, NAVTEX, WEFAX, FT8, FT4, WSPR, JS8, CW, RTTY …"); the server still makes ONE Band VFO a
 *  band and switches the unticked modes off in it (Vfo::off). */
struct Item {
    std::string key, label; bool in = false, off = false;
    /** ★★★ b101-bg-in-range THE STATION LAYOUT (Stuart 12-02: "every mode whose transmitters are ground/coast stations"):
     *  the stations the planner's own table says use this frequency (HFDL ground stations, WEFAX stations, DWD) and the
     *  frequency alone (`f`, "8977 kHz"). Any family whose items carry a station is drawn station by station on the page —
     *  a generic rule, so a new station table needs nothing more. Empty = a band/frequency item (FT8 40 m, NAVTEX 518). */
    std::vector<std::string> st;
    std::string f;
    /** ★★★ b101-bg-in-range a DISTRESS AND SAFETY channel (the GMDSS DSC channels, ITU RR Appendix 15) — the page marks it
     *  (Stuart 12-02: "mark the distress/safety channels clearly as emergency"). JSON "sos":true. */
    bool sos = false;
};
/** One line of the plan for the Setup card / admin page: a category (a FAMILY = a group on the page), how many VFO rows
 *  (= decoder slots) and decoders, and every station/band of it with where it stands. `chosen` = the owner picked this family
 *  (or everything). A band-mode family's `vfos` counts the Band VFOs it rides on — shared with the other band modes, so the
 *  plan's own total (Plan::vfos) is what the slots are measured against, never a sum of the rows. */
struct Cat { std::string id, name; int vfos = 0, decoders = 0; std::string detail; bool chosen = true; std::vector<Item> items; };
struct Left { std::string what, why; };
/** ★★★ b101-bg-in-range A WHOLE-RADIO MODE INSIDE THE WINDOW (AIS, ADS-B, VDL2, ACARS, VOR, ISM): decodable here, but not as a
 *  background VFO — it takes the whole radio, so it is chosen under "A whole-radio mode". Listed so the page never hides it. */
struct Whole { std::string id, name; };
struct Plan {
    Profile profile;
    std::vector<Cat> cats;
    std::vector<Left> left;
    std::vector<Whole> whole;
    int vfos() const { return (int)profile.vfos.size(); }
    int decoders() const { int n = 0; for (const auto& c : cats) n += c.decoders; return n; }
};
/** ★★★ b101-bg-in-range THE BAND-SKIMMER MODES AS GROUPS: the family id, its name on the page, the registry's mode names
 *  (decoders/digi_mode.h — what Vfo::off and the Band VFO's bandOverride speak). */
struct ModeFam { const char* id; const char* name; std::vector<const char*> modes; };
inline const std::vector<ModeFam>& modeFams() {
    static const std::vector<ModeFam> v = {
        { "ft8", "FT8", { "FT8" } }, { "ft4", "FT4", { "FT4" } }, { "wspr", "WSPR", { "WSPR" } },
        { "fst4", "FST4 / FST4W", { "FST4", "FST4W" } }, { "js8", "JS8", { "JS8" } }, { "ft2", "FT2", { "FT2" } },
        { "jtty", "JTTY", { "JTTY" } }, { "psk", "PSK (PSK31/63, wide PSK)", { "PSK", "PSKW" } }, { "q65", "Q65", { "Q65" } },
        { "msk144", "MSK144", { "MSK144" } }, { "cw", "CW skimmer", { "CW" } }, { "rttyham", "RTTY skimmer (amateur)", { "RTTY" } },
    };
    return v;
}
inline const ModeFam* modeFamOf(const std::string& modeName) {
    for (const auto& f : modeFams()) for (const char* m : f.modes) if (digi::sameName(modeName, m)) return &f;
    return nullptr;
}
inline bool isModeFam(const std::string& id) { for (const auto& f : modeFams()) if (id == f.id) return true; return false; }
/** ★★★ b101 WHAT TO DECODE — everything, or the families the owner picked; minus the stations/bands switched off.
 *  ★★★ b101-bg-in-range: a whole group switched off is ONE skip key, "<family>:*". "band" (b101's one family for every band
 *  mode) still means all of them, and an older "band:40m" skip still switches the whole band off. */
struct Select {
    bool all = true;                     ///< Decode everything in range (the families list is then ignored)
    std::vector<std::string> families;   ///< familyIds() (vibe_bgdecode_config.h)
    std::vector<std::string> skip;       ///< Item keys switched off, or "<family>:*"
    double aprsHz = 144.800e6;           ///< the region's 2 m APRS channel (the shim: vibeaprs::regionalHz of the server)
    /** ★★★ b101-bg-in-range WHAT THIS RADIO CAN TUNE (the shim's vsTunableRanges: the driver's coverage — an HF+'s gap, an
     *  RTL's 500 kHz floor, an Airspy R2's 24 MHz — and the owner's allow / block lists). Empty = not limited. Something
     *  inside the window but outside these is not in range (Stuart: "only what is actually in range on THAT SDR"). */
    std::vector<std::pair<double, double>> reach;
    bool reaches(double lo, double hi) const {
        if (reach.empty()) return true;
        for (const auto& r : reach) if (lo >= r.first && hi <= r.second) return true;
        return false;
    }
    bool has(const std::string& k) const { return std::find(skip.begin(), skip.end(), k) != skip.end(); }
    bool wants(const std::string& cat) const {
        if (all) return true;
        auto in = [&](const std::string& f) { return std::find(families.begin(), families.end(), f) != families.end(); };
        return in(cat) || (isModeFam(cat) && in("band"));
    }
    bool skips(const std::string& key) const { return has(key); }
    bool skips(const std::string& key, const std::string& fam, const char* bandId = nullptr) const {
        if (has(key) || has(fam + ":*")) return true;
        return bandId && isModeFam(fam) && (has(std::string("band:") + bandId) || has("band:*"));
    }
};
/** The families, in the plan's order (= the runner's priority) — vibe_bgdecode_config.h, which the save path reads too. */
inline const std::vector<std::string>& familyIds() { return bg::familyIds(); }
inline bool isFamily(const std::string& id) { return isFamilyId(id); }

/** ★ Is Decode everything offered on this radio? A locked window holding every amateur HF band 160–10 m. */
inline bool offered(double rate, double lockCentre, std::string& why) {
    if (!(lockCentre > 0)) { why = "only on a radio with a locked range (an RX888 runs 0\xe2\x80\x93" "32.4 MHz locked)"; return false; }
    if (!(rate > 0)) { why = "the radio's rate is not known yet"; return false; }
    const double half = halfWindowHz(rate);
    if (lockCentre - half > 1.8e6 || lockCentre + half < 29.7e6) {
        char b[200];
        std::snprintf(b, sizeof b, "this radio's locked range (%.3f\xe2\x80\x93%.3f MHz) does not hold all of HF 1.8\xe2\x80\x93" "29.7 MHz",
                      std::max(0.0, lockCentre - half) / 1e6, (lockCentre + half) / 1e6);
        why = b; return false;
    }
    why.clear();
    return true;
}

inline std::string khzS(double khz) { char b[32]; std::snprintf(b, sizeof b, "%g", khz); return b; }

/* ★★★ b101-bg-in-range (Stuart 12-02) WHAT THE OWNER SEES IS THE PUBLISHED FREQUENCY — the one in the service's own schedule:
 *  WEFAX's assigned frequency (vibe_wefax_stations.h stores it; the decoder's USB dial is 1.9 kHz below, wefaxst::dialOf),
 *  NAVTEX 490 / 518 / 4209.5 (the VFO's dial is 0.5 kHz below), DSC 2187.5 … (dial 1.7 kHz below), DWD's RTTY centre
 *  (dial 1 kHz below), HFDL's published frequency. Every offset a decoder needs is applied in add() and never shown. */
inline std::string mhzS(double hz) {
    char b[32]; std::snprintf(b, sizeof b, "%.4f", hz / 1e6);
    std::string s = b; while (s.size() > 1 && s.back() == '0') s.pop_back(); if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

/** ★★ THE PLAN for a window at `centre` / `rate` (the radio's locked one, or the RF centre and rate the owner chose for an
 *  unlocked radio) and the owner's choice `sel` (default: everything). Every station of every family is listed in its Cat's
 *  items (inside the window or not, chosen or not) so the Setup page can draw the choice; only the chosen ones inside the
 *  window that are not switched off become VFOs. Everything chosen but outside the window is listed in `left`.
 *  ★★★ b101-bg-in-range (Stuart 12-02): ANY radio, ANY window — an RTL at 2.4 MS/s on 6 MHz gets 40 m's modes, 60 m, the
 *  DSC and HFDL inside 4.85–7.15 MHz; one on 2 m gets 2 m's modes, APRS and DSC channel 70 — and the whole-radio modes the
 *  window holds (AIS, ADS-B …) are listed in `whole`. */
inline Plan build(double centre, double rate, const Select& sel = Select{}) {
    installBandSpan();
    Plan pl;
    Profile& p = pl.profile;
    p.centreHz = centre; p.fromMin = p.toMin = 0;
    const double half = halfWindowHz(rate);
    // ★ the runner's own rule (place): a VFO's dial inside halfWindowHz; a Band VFO's whole span inside it + 3 kHz
    auto inWin = [&](double hz, double w = 0) {
        return (rate <= 0 || std::fabs(hz - centre) + w <= half + (w > 0 ? 3000.0 : 0.0)) && sel.reaches(hz - w, hz + w); };
    auto add = [&](double hz, const char* mode, const char* dec) { Vfo v; v.hz = hz; v.mode = mode; v.dec = dec; p.vfos.push_back(v); };
    /* One station: listed; a VFO (via `use`) only when its family is chosen, it is inside and not switched off. */
    auto item = [&](Cat& c, const std::string& key, const std::string& label, bool in, const char* bandId = nullptr,
                    std::vector<std::string> st = {}, const std::string& f = std::string()) {
        Item it; it.key = key; it.label = label; it.in = in; it.off = sel.skips(key, c.id, bandId); it.st = std::move(st); it.f = f;
        c.items.push_back(it);
        if (c.chosen && !in) pl.left.push_back({ label, "outside this radio's window" });
        return c.chosen && in && !it.off;
    };
    auto cat = [&](const char* id, const char* name) { Cat c{ id, name }; c.chosen = sel.wants(id); return c; };
    auto note = [](Cat& c, const std::string& t) { c.detail += (c.detail.empty() ? "" : ", ") + t; };

    // 1. DSC — the MF/HF channels, then VHF channel 70 (NFM)
    { Cat c = cat("dsc", "DSC (distress and safety)");
      // ★★★ b101-bg-in-range a SHARED channel (every coast station on it): listed by frequency, never by station
      //   Every channel the planner has is a GMDSS distress and safety channel (ITU RR Appendix 15) — named so, and marked
      //   (sos). It has no routine / calling channels (Appendix 17), so none is listed or guessed at.
      for (double k : dscKhz()) {
          const bool u = item(c, "dsc:" + khzS(k), "DSC " + khzS(k) + " kHz \xc2\xb7 Distress & safety", inWin(k * 1e3), nullptr, {}, khzS(k) + " kHz \xc2\xb7 Distress & safety");
          c.items.back().sos = true;
          if (u) { add(k * 1e3 - 1700.0, "usb", "dsc"); c.vfos++; c.decoders++; note(c, khzS(k)); } }
      { const bool u = item(c, "dsc:156525", "DSC 156.525 MHz \xc2\xb7 Ch 70 \xc2\xb7 Distress & safety", inWin(156.525e6), nullptr, {}, "156.525 MHz \xc2\xb7 Ch 70 \xc2\xb7 Distress & safety");
        c.items.back().sos = true;
        if (u) { add(156.525e6, "nfm", "dsc-vhf"); c.vfos++; c.decoders++; note(c, "ch 70"); } }
      pl.cats.push_back(c); }
    // 2. NAVTEX
    { Cat c = cat("navtex", "NAVTEX");
      // ★★★ b101-bg-in-range time-shared channels: the NOMINAL frequency (the dial is 0.5 kHz below) with its role
      auto role = [](double k) { return k == 518 ? " \xc2\xb7 International" : k == 490 ? " \xc2\xb7 National" : k == 4209.5 ? " \xc2\xb7 Tropical / HF"
                                       : k == 424 ? " \xc2\xb7 National (Japan)" : ""; };
      for (double k : navtexKhz()) if (item(c, "navtex:" + khzS(k), "NAVTEX " + khzS(k) + " kHz", inWin(k * 1e3), nullptr, {}, khzS(k) + " kHz" + role(k))) {
          add(k * 1e3 - 500.0, "usb", "navtex"); c.vfos++; c.decoders++; note(c, khzS(k)); }
      pl.cats.push_back(c); }
    // 3. The band skimmers — ONE Band VFO a band in the window, its modes the groups the owner ticked (the rest Vfo::off)
    { std::vector<Cat> mc;
      for (const auto& f : modeFams()) mc.push_back(cat(f.id, f.name));
      auto mcOf = [&](const char* id) -> Cat& { for (auto& c : mc) if (c.id == id) return c; return mc.front(); };
      for (const char* id : bandOrder()) {
          const digi::Band* b = digi::bandById(id);
          if (!b) continue;
          BandSpan sp;
          if (!bandSpan(b->loHz + 1, sp)) continue;   // ★ no registered mode on the band: nothing to list
          // ★ the band's span names it; any frequency inside it does — the span's centre, as the Setup page stores
          const bool in = inWin(sp.centreHz, std::max(sp.centreHz - sp.loHz, sp.hiHz - sp.centreHz));
          std::vector<std::string> run, off;
          for (const auto& m : digi::allModes()) {
              const auto w = digi::windowsOf(m, id);
              if (w.empty()) continue;
              const ModeFam* f = modeFamOf(m.name);
              if (!f) { off.push_back(m.name); continue; }   // ★ a mode no group names is never run unasked
              Cat& c = mcOf(f->id);
              const std::string key = std::string(f->id) + ":" + id;
              // ★ one item a family and band (FST4 + FST4W share one; PSK + wide PSK share one)
              bool listed = false; for (const auto& it : c.items) if (it.key == key) listed = true;
              bool use = false;
              if (!listed) {
                  const std::string where = m.iq ? mhzS(w.front().loHz) + "\xe2\x80\x93" + mhzS(w.back().hiHz) : mhzS(w.front().dial);
                  use = item(c, key, std::string(f->name) + " " + b->name + " \xc2\xb7 " + where + " MHz", in, id, {}, std::string(b->name) + " \xc2\xb7 " + where + " MHz");
                  if (use) { c.vfos++; c.decoders++; note(c, b->name); }
              } else {
                  for (const auto& it : c.items) if (it.key == key) use = c.chosen && it.in && !it.off;
              }
              (use ? run : off).push_back(m.name);
          }
          if (!in || run.empty()) continue;
          Vfo v; v.hz = sp.centreHz; v.mode = "usb"; v.dec = "spots-band"; v.off = off;
          p.vfos.push_back(v);
      }
      for (auto& c : mc) pl.cats.push_back(c); }
    // 4. HFDL — one "HFDL stations" VFO per aeronautical band (frequencies within 400 kHz of the last), ≤ kMaxHfdlFreqs each
    { Cat c = cat("hfdl", "HFDL (every ground station's frequency)");
      std::vector<double> f = hfdlKhz();
      std::sort(f.begin(), f.end());
      std::vector<double> grp;
      auto flush = [&] {
          if (grp.empty()) return;
          Vfo v; v.hz = 0; v.mode = "usb"; v.dec = "hfdl-stations";
          for (double k : grp) v.fax.push_back(k * 1e3);
          p.vfos.push_back(v);
          c.vfos++; c.decoders += (int)grp.size();
          char b[64]; std::snprintf(b, sizeof b, "%.0f\xe2\x80\x93%.0f kHz (%zu)", grp.front(), grp.back(), grp.size());
          note(c, b);
          grp.clear();
      };
      for (double k : f) {
          std::vector<std::string> who;
          for (const auto& st : hfdlStations()) if (std::find(st.khz.begin(), st.khz.end(), k) != st.khz.end()) who.push_back(st.name);
          if (!item(c, "hfdl:" + khzS(k), "HFDL " + khzS(k) + " kHz \xc2\xb7 " + hfdlWho(k), inWin(k * 1e3), nullptr, who, khzS(k) + " kHz")) continue;
          if (!grp.empty() && ((k - grp.back()) * 1e3 > 400e3 || grp.size() >= kMaxHfdlFreqs)) flush();
          grp.push_back(k);
      }
      flush();
      pl.cats.push_back(c); }
    // 5. WEFAX — every station frequency in the window, ≤ kMaxFaxFreqs a VFO, lowest first
    { Cat c = cat("wefax", "WEFAX (every station in the NWS worldwide schedule)");
      std::vector<double> all, f;
      for (const auto& st : wefaxst::stations()) for (double k : st.khz) {
          const double hz = k * 1e3;
          bool dup = false; for (double x : all) if (wefaxst::sameHz(x, hz)) dup = true;
          if (!dup) all.push_back(hz);
      }
      std::sort(all.begin(), all.end());
      for (double hz : all)
      {
          std::vector<std::string> who;
          for (const wefaxst::Station* st : wefaxst::stationsOn(hz)) who.push_back(st->name);
          const bool in = faxInWindow(hz, centre, rate) && sel.reaches(wefaxst::dialOf(hz), hz + 1000.0);
          if (item(c, "wefax:" + khzS(hz / 1e3), "WEFAX " + wefaxst::label(hz), in, nullptr, who, khzS(hz / 1e3) + " kHz")) f.push_back(hz);
      }
      for (size_t i = 0; i < f.size(); i += kMaxFaxFreqs) {
          Vfo v; v.hz = 0; v.mode = "usb"; v.dec = "wefax-stations";
          v.fax.assign(f.begin() + (long)i, f.begin() + (long)std::min(f.size(), i + kMaxFaxFreqs));
          p.vfos.push_back(v); c.vfos++; c.decoders += (int)v.fax.size();
      }
      if (!f.empty()) c.detail = std::to_string(f.size()) + " frequencies";
      pl.cats.push_back(c); }
    // 6. Weather RTTY (non-amateur): DWD, 50 Bd / 450 Hz
    { Cat c = cat("rtty", "Weather RTTY (DWD Pinneberg, 50 Bd / 450 Hz)");
      for (double k : dwdRttyKhz()) if (item(c, "rtty:" + khzS(k), "DWD RTTY " + khzS(k) + " kHz", inWin(k * 1e3), nullptr, { "DWD Pinneberg" }, khzS(k) + " kHz")) {
          add(k * 1e3 - 1000.0, "usb", "rtty-weather"); c.vfos++; c.decoders++; note(c, khzS(k)); }
      pl.cats.push_back(c); }
    // 7. NDB — the skimmer over as much of 190–535 kHz as the window holds
    { Cat c = cat("ndb", "NDB skimmer (190\xe2\x80\x93" "535 kHz)");
      double lo = 0, hi = 0, rLo = 0, rHi = 0;
      for (const auto& r : sel.reach) if (r.first < kNdbBandHiHz && r.second > kNdbBandLoHz) {   // ★ the part of the band this radio reaches
          rLo = rLo > 0 ? std::min(rLo, r.first) : std::max(1.0, r.first); rHi = std::max(rHi, r.second); }
      const bool in = (sel.reach.empty() || rHi > 0) && ndbSegment(centre, rate, lo, hi, rLo, rHi);
      if (in) { char b[64]; std::snprintf(b, sizeof b, "%.0f\xe2\x80\x93%.0f kHz", lo / 1e3, hi / 1e3); c.detail = b; }
      Item it; it.key = "ndb"; it.label = in ? "NDB skimmer, " + c.detail : std::string("NDB skimmer"); it.in = in; it.off = sel.skips("ndb", "ndb");
      c.items.push_back(it);
      if (c.chosen && !in) pl.left.push_back({ "NDB skimmer", "under 100 kHz of the NDB band is inside this radio's window" });
      if (c.chosen && in && !it.off) { add(0, "usb", "ndb-skim"); c.vfos = c.decoders = 1; }
      else if (!(c.chosen && in)) c.detail.clear();
      pl.cats.push_back(c); }
    // 8. SSTV
    { Cat c = cat("sstv", "SSTV calling frequencies");
      for (const auto& s : sstvDials()) {
          const std::string sb = std::string(s.mode) == "lsb" ? "LSB" : "USB";
          if (!item(c, "sstv:" + khzS(s.khz), "SSTV " + khzS(s.khz) + " kHz " + sb, inWin(s.khz * 1e3))) continue;
          add(s.khz * 1e3, s.mode, "sstv"); c.vfos++; c.decoders++; note(c, khzS(s.khz) + " " + sb); }
      pl.cats.push_back(c); }
    // 9. ★★★ b101-bg-in-range APRS — the region's 2 m channel (1200 Bd, NFM) and HF APRS on 30 m (300 Bd, the server's own
    //    10.1476 MHz USB dial, vibe_setup_page.h's APRS HF row)
    { Cat c = cat("aprs", "APRS");
      const double v = sel.aprsHz > 0 ? sel.aprsHz : 144.800e6;
      if (item(c, "aprs:" + khzS(v / 1e3), "APRS " + mhzS(v) + " MHz \xc2\xb7 1200 Bd (your region's channel)", inWin(v))) {
          add(v, "nfm", "aprs"); c.vfos++; c.decoders++; note(c, mhzS(v) + " MHz"); }
      if (item(c, "aprs:10147.6", "APRS HF 10.1476 MHz \xc2\xb7 300 Bd", inWin(10147600))) {
          add(10147600, "usb", "aprs-hf"); c.vfos++; c.decoders++; note(c, "10.1476 MHz"); }
      pl.cats.push_back(c); }

    // ── ★★★ b101-bg-in-range the whole-radio modes the window holds (chosen under "A whole-radio mode", not here) ──
    { auto overlaps = [&](double lo, double hi) { return rate <= 0 ? false : hi >= centre - half && lo <= centre + half; };
      if (inWin(1090e6)) pl.whole.push_back({ "adsb", "ADS-B (1090 MHz)" });
      if (inWin(136.975e6) && inWin(136.650e6)) pl.whole.push_back({ "vdl2", "VDL2 (136.650\xe2\x80\x93" "136.975 MHz)" });
      if (inWin(131.550e6)) pl.whole.push_back({ "acars", "ACARS (131.550 MHz)" });
      if (overlaps(108e6, 117.975e6)) pl.whole.push_back({ "vor", "VOR / ILS map (108\xe2\x80\x93" "118 MHz)" });
      if (inWin(161.975e6) && inWin(162.025e6)) pl.whole.push_back({ "ais", "AIS (161.975 + 162.025 MHz)" });
      for (const auto& b : vibeism::bands())
          if (inWin(b.centreHz)) pl.whole.push_back({ std::string("ism:") + b.id, std::string("ISM ") + b.name }); }

    // ── left out, and why (the Setup card and the admin page say so) ──
    pl.left.push_back({ "Separate CW / RTTY / PSK skimmer VFOs", "each Band VFO already reads its band's CW segment, RTTY/digimode segment and wide PSK \xe2\x80\x94 a second skimmer would spot every signal twice" });
    pl.left.push_back({ "Satellites", "only through the SATELLITES mode (pass schedule + Doppler)" });
    pl.left.push_back({ "Time signals (MSF, DCF77, RWM, WWV/WWVH)", "the time decoders need an AM/CW demodulator a background VFO does not have, and their output (the clock) is nothing the gallery keeps" });
    pl.left.push_back({ "ALE, SELCAL", "the decoders exist for listeners, but the server has no list of their frequencies and background keeps no record of their output" });
    pl.left.push_back({ "SITOR-A", "a background decoder exists, but the server has no list of where it is on air" });
    if (centre + half > 30e6) pl.left.push_back({ "POCSAG / FLEX paging", "a listener's decoder where you switched it on in Setup (Paging decoder: Admin only / Everybody); paging frequencies differ by country and the server has no list of them" });
    pl.left.push_back({ "VOLMET", "speech \xe2\x80\x94 nothing to decode" });
    pl.left.push_back({ "DRM", "not a background decoder (a listener's mode)" });
    return pl;
}

inline std::string planJson(const Plan& pl) {
    std::string j = "{\"vfos\":" + std::to_string(pl.vfos()) + ",\"decoders\":" + std::to_string(pl.decoders()) + ",\"cats\":[";
    for (size_t i = 0; i < pl.cats.size(); i++) {
        const auto& c = pl.cats[i];
        j += std::string(i ? "," : "") + "{\"id\":\"" + gallery::jsonEsc(c.id) + "\",\"name\":\"" + gallery::jsonEsc(c.name) + "\",\"vfos\":"
           + std::to_string(c.vfos) + ",\"decoders\":" + std::to_string(c.decoders) + ",\"detail\":\"" + gallery::jsonEsc(c.detail) + "\""
           + ",\"chosen\":" + (c.chosen ? "true" : "false") + ",\"items\":[";
        // ★★★ b101 every station / band of the family: k(ey), l(abel), in (the window), off (switched off by the owner)
        for (size_t k = 0; k < c.items.size(); k++) {
            const auto& it = c.items[k];
            j += std::string(k ? "," : "") + "{\"k\":\"" + gallery::jsonEsc(it.key) + "\",\"l\":\"" + gallery::jsonEsc(it.label) + "\""
               + (it.in ? ",\"in\":true" : "") + (it.off ? ",\"off\":true" : "");
            if (!it.st.empty()) {   // ★★★ b101-bg-in-range the station layout: s(tations)
                j += ",\"s\":[";
                for (size_t q = 0; q < it.st.size(); q++) j += std::string(q ? "," : "") + "\"" + gallery::jsonEsc(it.st[q]) + "\"";
                j += "]";
            }
            if (!it.f.empty()) j += ",\"f\":\"" + gallery::jsonEsc(it.f) + "\"";   // ★ the short text under its group
            if (it.sos) j += ",\"sos\":true";
            j += "}";
        }
        j += "]}";
    }
    j += "],\"whole\":[";   // ★★★ b101-bg-in-range the whole-radio modes inside the window
    for (size_t i = 0; i < pl.whole.size(); i++)
        j += std::string(i ? "," : "") + "{\"id\":\"" + gallery::jsonEsc(pl.whole[i].id) + "\",\"name\":\"" + gallery::jsonEsc(pl.whole[i].name) + "\"}";
    j += "],\"left\":[";
    for (size_t i = 0; i < pl.left.size(); i++)
        j += std::string(i ? "," : "") + "{\"what\":\"" + gallery::jsonEsc(pl.left[i].what) + "\",\"why\":\"" + gallery::jsonEsc(pl.left[i].why) + "\"}";
    return j + "]}";
}

/** ★★★ b101 GET /vibeserver/bgplan?centre=<Hz>&rate=<Hz>[&all=1][&fam=dsc,hfdl][&skip=hfdl:21934,...] — the Setup page's
 *  live plan while the owner picks (before anything is saved): the same build() the runner uses, so the page can never
 *  show a plan the server would not run. Pure: the request line in, the JSON out. Bounded: at most 400 skip keys. */
inline std::string queryParam(const std::string& reqLine, const char* key) {
    const size_t q = reqLine.find('?');
    if (q == std::string::npos) return "";
    const size_t end = reqLine.find(' ', q);
    const std::string qs = reqLine.substr(q + 1, end == std::string::npos ? std::string::npos : end - q - 1);
    const std::string k = std::string(key) + "=";
    size_t at = 0;
    while (at < qs.size()) {
        const size_t amp = qs.find('&', at);
        const std::string kv = qs.substr(at, amp == std::string::npos ? std::string::npos : amp - at);
        if (kv.compare(0, k.size(), k) == 0) {
            std::string v, raw = kv.substr(k.size());
            for (size_t i = 0; i < raw.size(); i++) {   // ★ %XX (the page sends "%2C" and "%3A" as often as , and :)
                if (raw[i] == '%' && i + 2 < raw.size() && std::isxdigit((unsigned char)raw[i + 1]) && std::isxdigit((unsigned char)raw[i + 2])) {
                    v += (char)std::stoi(raw.substr(i + 1, 2), nullptr, 16); i += 2;
                } else v += raw[i] == '+' ? ' ' : raw[i];
            }
            return v;
        }
        if (amp == std::string::npos) break;
        at = amp + 1;
    }
    return "";
}
inline std::vector<std::string> splitList(const std::string& s, size_t max) {
    std::vector<std::string> o;
    size_t at = 0;
    while (at <= s.size() && o.size() < max) {
        const size_t c = s.find(',', at);
        std::string t = s.substr(at, c == std::string::npos ? std::string::npos : c - at);
        if (!t.empty() && t.size() <= 32) o.push_back(t);
        if (c == std::string::npos) break;
        at = c + 1;
    }
    return o;
}
inline std::string planFromQuery(const std::string& reqLine, double aprsHz = 144.800e6,
                                 const std::vector<std::pair<double, double>>& reach = {}) {
    const double centre = std::atof(queryParam(reqLine, "centre").c_str()), rate = std::atof(queryParam(reqLine, "rate").c_str());
    if (!(centre > 0 && centre < 6e9 && rate > 0 && rate < 200e6)) return "{\"error\":\"centre and rate (Hz) needed\"}";
    Select sel;
    sel.all = queryParam(reqLine, "all") == "1";
    for (const auto& f : splitList(queryParam(reqLine, "fam"), 32)) if (isFamily(f)) sel.families.push_back(f);
    sel.aprsHz = aprsHz;
    sel.reach = reach;
    sel.skip = splitList(queryParam(reqLine, "skip"), 400);
    std::string why;
    const bool whole = offered(rate, centre, why);
    char b[96]; std::snprintf(b, sizeof b, "{\"centre\":%.0f,\"rate\":%.0f,\"wholeHf\":%s,\"plan\":", centre, rate, whole ? "true" : "false");
    return std::string(b) + planJson(build(centre, rate, sel)) + "}";
}

} // namespace everything
} // namespace bg
} // namespace vibe
