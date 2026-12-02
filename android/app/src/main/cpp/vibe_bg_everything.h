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

/** HFDL ground-station frequencies, kHz (dumphfdl etc/systable.conf v52 — see the file note), every station's. */
inline const std::vector<double>& hfdlKhz() {
    static const std::vector<double> v = {
        21934, 17919, 13276, 11327, 10081, 8927, 6559, 5508,                                              // 1 San Francisco
        21937, 17919, 13324, 13312, 13276, 11348, 11312, 10027, 8936, 8912, 6565, 5514,                   // 2 Molokai
        17985, 15025, 11184, 8977, 6712, 5720, 3900,                                                       // 3 Reykjavik
        21931, 17919, 13276, 11387, 8912, 6661, 5652,                                                      // 4 Riverhead
        17916, 13351, 10084, 8921, 6535, 5583,                                                             // 5 Auckland
        21949, 17928, 13270, 10066, 8825, 6535, 5655,                                                      // 6 Hat Yai
        11384, 10081, 8942, 8843, 6532, 5547, 3455, 2998,                                                  // 7 Shannon
        21949, 17922, 13321, 11321, 8834, 5529, 4681, 3016,                                                // 8 Johannesburg
        21937, 21928, 17934, 17919, 11354, 10093, 10027, 8936, 8927, 6646, 5544, 5538, 5529, 4687, 4654,
        3497, 3007, 2992, 2944,                                                                            // 9 Barrow
        21931, 17958, 13342, 10060, 8939, 6619, 5502, 2941,                                                // 10 Muan
        17901, 13264, 10063, 8894, 6589, 5589,                                                             // 11 Albrook
        21997, 17916, 13315, 11318, 8957, 6628, 4660,                                                      // 13 Santa Cruz
        21990, 17912, 13321, 10087, 8886, 6596, 5622,                                                      // 14 Krasnoyarsk
        21982, 17967, 13312, 10030, 8885, 6646, 5544, 2986,                                                // 15 Al Muharraq
        21928, 17919, 13312, 11306, 8927, 6652, 5451,                                                      // 16 Agana
        21955, 17928, 13303, 11348, 8948, 6529,                                                            // 17 Canarias
    };
    return v;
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
    static const std::vector<const char*> v = { "20m", "40m", "80m", "30m", "17m", "15m", "160m", "60m", "12m", "10m", "630m", "2200m" };
    return v;
}

/** ★★★ b101 (Stuart 12-02: "make the background decoding profiles better suited for a wideband SDR") ONE STATION OR BAND
 *  the owner can switch off — `key` is stable ("dsc:2187.5", "band:20m", "hfdl:21934", "wefax:4610", "rtty:4583", "ndb",
 *  "sstv:14230"), `in` = inside the window (else the page greys it "outside range"), `off` = the owner switched it off. */
struct Item { std::string key, label; bool in = false, off = false; };
/** One line of the plan for the Setup card / admin page: a category (a FAMILY), how many VFO rows (= decoder slots) and
 *  decoders, and every station/band of it with where it stands. `chosen` = the owner picked this family (or everything). */
struct Cat { std::string id, name; int vfos = 0, decoders = 0; std::string detail; bool chosen = true; std::vector<Item> items; };
struct Left { std::string what, why; };
struct Plan {
    Profile profile;
    std::vector<Cat> cats;
    std::vector<Left> left;
    int vfos() const { return (int)profile.vfos.size(); }
    int decoders() const { int n = 0; for (const auto& c : cats) n += c.decoders; return n; }
};
/** ★★★ b101 WHAT TO DECODE — everything, or the families the owner picked; minus the stations/bands switched off. */
struct Select {
    bool all = true;                     ///< Decode everything (the families list is then ignored)
    std::vector<std::string> families;   ///< "dsc" "navtex" "band" "hfdl" "wefax" "rtty" "ndb" "sstv"
    std::vector<std::string> skip;       ///< Item keys switched off
    bool wants(const std::string& cat) const { return all || std::find(families.begin(), families.end(), cat) != families.end(); }
    bool skips(const std::string& key) const { return std::find(skip.begin(), skip.end(), key) != skip.end(); }
};
/** The families, in the plan's order (= the runner's priority). */
inline const std::vector<std::string>& familyIds() {
    static const std::vector<std::string> v = { "dsc", "navtex", "band", "hfdl", "wefax", "rtty", "ndb", "sstv" };
    return v;
}
inline bool isFamily(const std::string& id) { const auto& f = familyIds(); return std::find(f.begin(), f.end(), id) != f.end(); }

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

/** ★★ THE PLAN for a window at `centre` / `rate` (the radio's locked one, or the RF centre the owner chose for an unlocked
 *  radio) and the owner's choice `sel` (default: everything). Every station of every family is listed in its Cat's items
 *  (inside the window or not, chosen or not) so the Setup page can draw the choice; only the chosen ones inside the window
 *  that are not switched off become VFOs. Everything chosen but outside the window is listed in `left`. */
inline Plan build(double centre, double rate, const Select& sel = Select{}) {
    installBandSpan();
    Plan pl;
    Profile& p = pl.profile;
    p.centreHz = centre; p.fromMin = p.toMin = 0;
    const double half = halfWindowHz(rate);
    // ★ the runner's own rule (place): a VFO's dial inside halfWindowHz; a Band VFO's whole span inside it + 3 kHz
    auto inWin = [&](double hz, double w = 0) { return rate <= 0 || std::fabs(hz - centre) + w <= half + (w > 0 ? 3000.0 : 0.0); };
    auto add = [&](double hz, const char* mode, const char* dec) { Vfo v; v.hz = hz; v.mode = mode; v.dec = dec; p.vfos.push_back(v); };
    /* One station: listed; a VFO (via `use`) only when its family is chosen, it is inside and not switched off. */
    auto item = [&](Cat& c, const std::string& key, const std::string& label, bool in) {
        Item it; it.key = key; it.label = label; it.in = in; it.off = sel.skips(key);
        c.items.push_back(it);
        if (c.chosen && !in) pl.left.push_back({ label, "outside this radio's window" });
        return c.chosen && in && !it.off;
    };
    auto cat = [&](const char* id, const char* name) { Cat c{ id, name }; c.chosen = sel.wants(id); return c; };

    // 1. DSC
    { Cat c = cat("dsc", "DSC (MF/HF distress and safety)");
      for (double k : dscKhz()) if (item(c, "dsc:" + khzS(k), "DSC " + khzS(k) + " kHz", inWin(k * 1e3))) {
          add(k * 1e3 - 1700.0, "usb", "dsc"); c.vfos++; c.decoders++; c.detail += (c.detail.empty() ? "" : ", ") + khzS(k); }
      pl.cats.push_back(c); }
    // 2. NAVTEX
    { Cat c = cat("navtex", "NAVTEX");
      for (double k : navtexKhz()) if (item(c, "navtex:" + khzS(k), "NAVTEX " + khzS(k) + " kHz", inWin(k * 1e3))) {
          add(k * 1e3 - 500.0, "usb", "navtex"); c.vfos++; c.decoders++; c.detail += (c.detail.empty() ? "" : ", ") + khzS(k); }
      pl.cats.push_back(c); }
    // 3. Band skimmers — every amateur band in the window (FT8/FT4/WSPR/FST4/JS8/FT2/JTTY/PSK + CW/RTTY/wide-PSK chips)
    { Cat c = cat("band", "Band skimmers (FT8, FT4, WSPR, FST4/FST4W, JS8, FT2, JTTY, PSK + CW, RTTY, wide PSK)");
      for (const char* id : bandOrder()) {
          const digi::Band* b = digi::bandById(id);
          if (!b) continue;
          BandSpan sp;
          if (!bandSpan(b->loHz + 1, sp)) { if (c.chosen) pl.left.push_back({ std::string("Band ") + b->name, "no registered digital mode on it" }); continue; }
          // ★ the band's span names it; any frequency inside it does — the span's centre, as the Setup page stores
          const bool in = inWin(sp.centreHz, std::max(sp.centreHz - sp.loHz, sp.hiHz - sp.centreHz));
          if (!item(c, std::string("band:") + id, std::string("Band ") + b->name, in)) continue;
          add(sp.centreHz, "usb", "spots-band"); c.vfos++; c.decoders++;
          c.detail += (c.detail.empty() ? "" : ", ") + std::string(b->name);
      }
      pl.cats.push_back(c); }
    // 4. HFDL — one "HFDL stations" VFO per aeronautical band (frequencies within 400 kHz of the last), ≤ kMaxHfdlFreqs each
    { Cat c = cat("hfdl", "HFDL (every ground station's frequency)");
      std::vector<double> f;
      for (double k : hfdlKhz()) { const double hz = k * 1e3; if (std::find(f.begin(), f.end(), hz) == f.end()) f.push_back(hz); }
      std::sort(f.begin(), f.end());
      std::vector<double> grp;
      auto flush = [&] {
          if (grp.empty()) return;
          Vfo v; v.hz = 0; v.mode = "usb"; v.dec = "hfdl-stations"; v.fax = grp; p.vfos.push_back(v);
          c.vfos++; c.decoders += (int)grp.size();
          char b[64]; std::snprintf(b, sizeof b, "%.0f\xe2\x80\x93%.0f kHz (%zu)", grp.front() / 1e3, grp.back() / 1e3, grp.size());
          c.detail += (c.detail.empty() ? "" : ", ") + std::string(b);
          grp.clear();
      };
      for (double hz : f) {
          if (!item(c, "hfdl:" + khzS(hz / 1e3), "HFDL " + khzS(hz / 1e3) + " kHz", inWin(hz))) continue;
          if (!grp.empty() && (hz - grp.back() > 400e3 || grp.size() >= kMaxHfdlFreqs)) flush();
          grp.push_back(hz);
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
          if (item(c, "wefax:" + khzS(hz / 1e3), "WEFAX " + wefaxst::label(hz), faxInWindow(hz, centre, rate))) f.push_back(hz);
      for (size_t i = 0; i < f.size(); i += kMaxFaxFreqs) {
          Vfo v; v.hz = 0; v.mode = "usb"; v.dec = "wefax-stations";
          v.fax.assign(f.begin() + (long)i, f.begin() + (long)std::min(f.size(), i + kMaxFaxFreqs));
          p.vfos.push_back(v); c.vfos++; c.decoders += (int)v.fax.size();
      }
      c.detail = std::to_string(f.size()) + " frequencies";
      pl.cats.push_back(c); }
    // 6. Weather RTTY (non-amateur): DWD, 50 Bd / 450 Hz
    { Cat c = cat("rtty", "Weather RTTY (DWD Pinneberg, 50 Bd / 450 Hz)");
      for (double k : dwdRttyKhz()) if (item(c, "rtty:" + khzS(k), "DWD RTTY " + khzS(k) + " kHz", inWin(k * 1e3))) {
          add(k * 1e3 - 1000.0, "usb", "rtty-weather"); c.vfos++; c.decoders++; c.detail += (c.detail.empty() ? "" : ", ") + khzS(k); }
      pl.cats.push_back(c); }
    // 7. NDB — the skimmer over as much of 190–535 kHz as the window holds
    { Cat c = cat("ndb", "NDB skimmer (190\xe2\x80\x93" "535 kHz)");
      double lo = 0, hi = 0;
      const bool in = ndbSegment(centre, rate, lo, hi);
      if (in) { char b[64]; std::snprintf(b, sizeof b, "%.0f\xe2\x80\x93%.0f kHz", lo / 1e3, hi / 1e3); c.detail = b; }
      Item it; it.key = "ndb"; it.label = in ? "NDB skimmer, " + c.detail : std::string("NDB skimmer"); it.in = in; it.off = sel.skips("ndb");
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
          add(s.khz * 1e3, s.mode, "sstv"); c.vfos++; c.decoders++; c.detail += (c.detail.empty() ? "" : ", ") + khzS(s.khz) + " " + sb; }
      pl.cats.push_back(c); }

    // ── left out, and why (the Setup card and the admin page say so) ──
    pl.left.push_back({ "Separate CW / RTTY / PSK skimmer VFOs", "each Band skimmer already reads its band's CW segment, RTTY/digimode segment and wide PSK (its chips) \xe2\x80\x94 a second skimmer would spot every signal twice" });
    pl.left.push_back({ "Q65, MSK144, VHF/UHF dials", "their dials are all on 6 m and above \xe2\x80\x94 outside 0\xe2\x80\x93" "32.4 MHz" });
    pl.left.push_back({ "Satellites", "only through the SATELLITES mode (pass schedule + Doppler)" });
    pl.left.push_back({ "Time signals (MSF, DCF77, RWM, WWV/WWVH)", "the time decoders need an AM/CW demodulator a background VFO does not have, and their output (the clock) is nothing the gallery keeps" });
    pl.left.push_back({ "ALE, SELCAL", "the decoders exist for listeners, but the server has no list of their frequencies and background keeps no record of their output" });
    pl.left.push_back({ "SITOR-A, HF APRS", "background decoders exist, but the server has no list of where they are on air" });
    pl.left.push_back({ "VOLMET", "speech \xe2\x80\x94 nothing to decode" });
    pl.left.push_back({ "DRM", "not a background decoder (a listener's mode)" });
    pl.left.push_back({ "Lightning", "no decoder on this server" });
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
               + (it.in ? ",\"in\":true" : "") + (it.off ? ",\"off\":true" : "") + "}";
        }
        j += "]}";
    }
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
inline std::string planFromQuery(const std::string& reqLine) {
    const double centre = std::atof(queryParam(reqLine, "centre").c_str()), rate = std::atof(queryParam(reqLine, "rate").c_str());
    if (!(centre > 0 && centre < 6e9 && rate > 0 && rate < 200e6)) return "{\"error\":\"centre and rate (Hz) needed\"}";
    Select sel;
    sel.all = queryParam(reqLine, "all") == "1";
    for (const auto& f : splitList(queryParam(reqLine, "fam"), 16)) if (isFamily(f)) sel.families.push_back(f);
    sel.skip = splitList(queryParam(reqLine, "skip"), 400);
    std::string why;
    const bool whole = offered(rate, centre, why);
    char b[96]; std::snprintf(b, sizeof b, "{\"centre\":%.0f,\"rate\":%.0f,\"wholeHf\":%s,\"plan\":", centre, rate, whole ? "true" : "false");
    return std::string(b) + planJson(build(centre, rate, sel)) + "}";
}

} // namespace everything
} // namespace bg
} // namespace vibe
