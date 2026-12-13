// vibe_decoder_reach.h — WHICH DECODERS THIS RADIO CAN USE, AND WHICH ARE OFF HERE BY DEFAULT (V12, 2026-11-03).
//
// Two different questions, kept apart on purpose (Stuart, 2026-11-03, a Dutch server whose USRP is locked to 88–96 MHz
// offering SAME: "what is SAME?" … "dont grey it out let a user enable it if they want but disable it by default"):
//
// ★★★ REACH — "can this radio tune the frequencies at all?" A decoder tied to fixed frequencies (SAME on 162.4 MHz,
//     NAVTEX on 518 kHz, DSC on channel 70 …) cannot work on a radio that cannot get there: a locked range that does not
//     hold them, the owner's allow / block lists, a driver whose coverage stops short, an RTL with no HF path.
//     ★★★ SUCH A KEY IS NOT DRAWN AT ALL, whatever the reason (Stuart, 2026-11-20 — BALLOONS greyed on an Airspy HF+:
//     "this button shouldnt be present at all it cannot reach the frequency", then "we also need to hide the buttons where
//     a user has restricted the sdr range or locked it too"). It replaces 2026-11-03's "greyed with the reason": the
//     server sends it as plain false, the owner-blocked shape every client hides (local_sdr_shim.cpp vsDecoderCapJson).
//     whyNot() still words the reason — for the log, and for refusing an attach that arrives anyway from an old client.
//     Decoders that work on whatever the listener tunes (RTTY, SSTV, WEFAX, Advanced RDS …) are not in the table.
//     CW, PSK and JTTY are, by the amateur bands — and only if NOT ONE band is reachable.
//
// ★★★ REGION DEFAULT — "is it worth having on, here?" SAME is North America's; DAB is not broadcast in the Americas.
//     That is not a reach question (a European radio CAN tune 162.4 MHz), so it never greys a key. It sets the DEFAULT
//     of the owner's own switch (Setup → Modes and decoders, the blocked-modes list): off by default where it is not
//     used, for a config that has never said. The owner's explicit choice always wins and is never overwritten —
//     off is the id in the list, as ever ("same"); ON against a region default is "+same", the owner saying so.
//     With the default applied it behaves exactly like any owner-blocked decoder. Region unknown (no position given):
//     no region default at all.
//
// ★ Pure and header-only: (ranges, region, CSV) → (answers) — vibeserver/test-decoder-reach.cpp holds it to fake radios.
#pragma once
#include "vibe_bands.h"
#include "decoders/digi_bands.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace vibereach {

// ── REACH ─────────────────────────────────────────────────────────────────────────────────────────────────────────

/** One place a decoder listens: [lo, hi] RF Hz. `part` = a BAND, reachable when any of it is (the airband, an amateur
 *  band); otherwise a CHANNEL, reachable only when the whole of it is. */
struct Chan { double lo, hi; bool part = false; };

/** A fixed-frequency decoder: its key id (the hwinfo / blocked-modes id), its name in words, where it lives in words,
 *  and its channels — available if ANY of them is reachable. */
struct Entry {
    const char* id;
    const char* name;
    const char* where;      // "is at …" / "is on …" — completes "<name> <where>"
    std::vector<Chan> chans;
};

inline Chan ch(double hz, double halfHz) { return { hz - halfHz, hz + halfHz, false }; }
inline Chan band(double lo, double hi) { return { lo, hi, true }; }

/** The amateur bands (digital spots' own list, decoders/digi_bands.h) as bands. */
inline std::vector<Chan> amateurBands() {
    std::vector<Chan> v;
    for (const auto& b : vibe::digi::bands()) v.push_back(band(b.loHz, b.hiHz));
    return v;
}

/** ★★ THE TABLE. A new fixed-frequency decoder joins here and every client greys it with no change of its own. */
inline const std::vector<Entry>& table() {
    static const std::vector<Entry> t = [] {
        std::vector<Entry> v;
        // EAS / SAME: NOAA Weather Radio and Weatheradio Canada, seven NFM channels 162.400–162.550 MHz (25 kHz apart).
        { Entry e{ "same", "SAME", "is at 162.400\xe2\x80\x93" "162.550 MHz", {} };
          for (int k = 0; k < 7; ++k) e.chans.push_back(ch(162.400e6 + 25e3 * k, 6.25e3));
          v.push_back(e); }
        // DSC: VHF channel 70, and the MF/HF distress and safety channels (ITU-R M.541) — any one of them will do.
        v.push_back({ "dsc", "DSC",
            "is on 156.525 MHz (VHF channel 70) and 2187.5, 4207.5, 6312, 8414.5, 12577 and 16804.5 kHz",
            { ch(156.525e6, 12.5e3), ch(2187.5e3, 1.5e3), ch(4207.5e3, 1.5e3), ch(6312.0e3, 1.5e3),
              ch(8414.5e3, 1.5e3), ch(12577.0e3, 1.5e3), ch(16804.5e3, 1.5e3) } });
        /* ★★ b101 THE SAME DECODER, ONE SWITCH PER BAND (Stuart 12-01: "DSC – HF" and "DSC – VHF", so an owner can block
         *  channel 70 and keep the HF watch). Each half is its own fixed-frequency entry, so reach greys / hides it alone
         *  (a radio locked to 150–163 MHz has DSC – VHF only). The plain "dsc" entry above stays: it is the decoder as a
         *  whole (any band will do) and the id every client and older config already uses. See splitBands() below. */
        v.push_back({ "dsc-hf", "DSC (MF/HF)", "is on 2187.5, 4207.5, 6312, 8414.5, 12577 and 16804.5 kHz",
            { ch(2187.5e3, 1.5e3), ch(4207.5e3, 1.5e3), ch(6312.0e3, 1.5e3), ch(8414.5e3, 1.5e3), ch(12577.0e3, 1.5e3),
              ch(16804.5e3, 1.5e3) } });
        v.push_back({ "dsc-vhf", "DSC (VHF channel 70)", "is on 156.525 MHz (VHF channel 70)", { ch(156.525e6, 12.5e3) } });
        // APRS: every national 2 m channel vibeaprs::regionalHz knows, and HF APRS at 300 Bd on 30 m (the server reads
        // a baud below 600 as HF). ★ V12 (docs/v12/AX25-9600-FX25-IL2P.md): the key is the PACKET decoder now — 9600
        // packet and cubesat telemetry live on 70 cm as well (435–438 MHz), so a radio that reaches only 70 cm has it too.
        v.push_back({ "aprs", "APRS",
            "is on 2 m (144.390\xe2\x80\x93" "145.570 MHz), 70 cm (430\xe2\x80\x93" "440 MHz) and 10.1476 MHz",
            { ch(144.390e6, 8e3), ch(144.575e6, 8e3), ch(144.620e6, 8e3), ch(144.640e6, 8e3), ch(144.800e6, 8e3),
              ch(144.930e6, 8e3), ch(145.175e6, 8e3), ch(145.525e6, 8e3), ch(145.570e6, 8e3), ch(10.1476e6, 2e3),
              band(430e6, 440e6) } });
        /* ★★ b101 APRS per band (splitBands): HF packet at 300 Bd on 30 m, and the VHF / UHF packet decoder (1200 Bd on the 2 m
         *  channels, 9600 and the cubesats on 70 cm) — one switch for 2 m and 70 cm: the same decoder, judged by its attach. */
        v.push_back({ "aprs-hf", "APRS (HF, 300 Bd)", "is on 10.1476 MHz (30 m)", { ch(10.1476e6, 2e3) } });
        v.push_back({ "aprs-vhf", "APRS / packet (VHF / UHF)",
            "is on 2 m (144.390\xe2\x80\x93" "145.570 MHz) and 70 cm (430\xe2\x80\x93" "440 MHz)",
            { ch(144.390e6, 8e3), ch(144.575e6, 8e3), ch(144.620e6, 8e3), ch(144.640e6, 8e3), ch(144.800e6, 8e3),
              ch(144.930e6, 8e3), ch(145.175e6, 8e3), ch(145.525e6, 8e3), ch(145.570e6, 8e3), band(430e6, 440e6) } });
        // ★ V12 9600 PACKET (G3RUH) and its FEC: terrestrial 9k6 on 2 m and 70 cm, and the cubesats' 70 cm downlinks. The
        //   PACKET decoder's 9600 option (and its AUTO) is greyed with this where the radio reaches neither.
        v.push_back({ "pkt9600", "9600 packet", "is on 2 m (144\xe2\x80\x93" "148 MHz) and 70 cm (420\xe2\x80\x93" "450 MHz)",
            { band(144e6, 148e6), band(420e6, 450e6) } });
        // NAVTEX: the international 518 kHz, the national 490 kHz and the HF 4209.5 kHz.
        v.push_back({ "navtex", "NAVTEX", "is on 518, 490 and 4209.5 kHz",
            { ch(518e3, 1e3), ch(490e3, 1e3), ch(4209.5e3, 1e3) } });
        // SELCAL: the HF aeronautical mobile (R) bands (ITU RR Appendix 27) and the VHF airband.
        v.push_back({ "selcal", "SELCAL",
            "is on the HF aeronautical bands (2.85\xe2\x80\x93" "22 MHz) and the VHF airband (118\xe2\x80\x93" "137 MHz)",
            { band(2850e3, 3155e3), band(3400e3, 3500e3), band(4650e3, 4750e3), band(5450e3, 5730e3),
              band(6525e3, 6765e3), band(8815e3, 9040e3), band(10005e3, 10100e3), band(11275e3, 11400e3),
              band(13260e3, 13360e3), band(17900e3, 18030e3), band(21924e3, 22000e3), band(118e6, 137e6) } });
        // ★★ b101 SELCAL per band (splitBands): the HF aeronautical bands, and the VHF airband — judged by the listener's dial
        v.push_back({ "selcal-hf", "SELCAL (HF)", "is on the HF aeronautical bands (2.85\xe2\x80\x93" "22 MHz)",
            { band(2850e3, 3155e3), band(3400e3, 3500e3), band(4650e3, 4750e3), band(5450e3, 5730e3),
              band(6525e3, 6765e3), band(8815e3, 9040e3), band(10005e3, 10100e3), band(11275e3, 11400e3),
              band(13260e3, 13360e3), band(17900e3, 18030e3), band(21924e3, 22000e3) } });
        v.push_back({ "selcal-vhf", "SELCAL (VHF airband)", "is on the VHF airband (118\xe2\x80\x93" "137 MHz)", { band(118e6, 137e6) } });
        // HFDL (V12, 2026-11-16): the same HF aeronautical mobile (R) bands — its ground stations' frequencies are in them.
        v.push_back({ "hfdl", "HFDL", "is on the HF aeronautical bands (2.9\xe2\x80\x93" "22 MHz)",
            { band(2850e3, 3155e3), band(3400e3, 3500e3), band(4650e3, 4750e3), band(5450e3, 5730e3),
              band(6525e3, 6765e3), band(8815e3, 9040e3), band(10005e3, 10100e3), band(11275e3, 11400e3),
              band(13260e3, 13360e3), band(17900e3, 18030e3), band(21924e3, 22000e3) } });
        // CW, PSK, JTTY: the amateur bands — greyed only when NOT ONE of them is reachable.
        v.push_back({ "cw",   "CW",   "is on the amateur bands (136 kHz to 1.3 GHz)", amateurBands() });
        v.push_back({ "psk",  "PSK",  "is on the amateur bands (136 kHz to 1.3 GHz)", amateurBands() });
        v.push_back({ "jtty", "JTTY", "is on the amateur bands (136 kHz to 1.3 GHz)", amateurBands() });
        // ★ V12 2026-11-16 NCDXF / IARU beacons: 14.100, 18.110, 21.150, 24.930, 28.200 MHz — any one of them will do.
        v.push_back({ "ncdxf", "NCDXF beacons", "is on 14.100, 18.110, 21.150, 24.930 and 28.200 MHz",
            { ch(14.100e6, 2e3), ch(18.110e6, 2e3), ch(21.150e6, 2e3), ch(24.930e6, 2e3), ch(28.200e6, 2e3) } });
        // ★ V12 balloons (UKHAS RTTY, Horus Binary, SSDV): amateur payloads on 70 cm — the 434 MHz licence-exempt band and the
        //   amateur allocation round it. Any part of it will do (payloads are anywhere in it).
        // ★ V12 2026-11-19 2G HF ALE (docs/v12/HF-DATA.md): military, government and amateur (HFLink) nets scan channels across
        //   HF — any of 2–30 MHz will do (the decoder reads whatever lands on the dial).
        v.push_back({ "ale", "ALE", "is on HF (2\xe2\x80\x93" "30 MHz)", { band(2e6, 30e6) } });
        v.push_back({ "balloon", "Balloons", "is on 70 cm (430\xe2\x80\x93" "440 MHz, the 434 MHz payload band)", { band(430e6, 440e6) } });
        // ★ V12 METEOR-M LRPT (docs/v12/LRPT.md): the two downlinks the METEOR-M satellites have used, 137.100 and 137.900
        //   MHz, each the 115 kHz signal plus ±3.1 kHz of Doppler — either will do (the satellite's entry says which is live).
        v.push_back({ "lrpt", "METEOR LRPT", "is on 137.100 and 137.900 MHz (the METEOR-M weather satellites)",
            { ch(137.100e6, 62e3), ch(137.900e6, 62e3) } });
        // ★ V12 VOR / ILS (docs/v12/VOR-ILS.md): VORs and localisers on 108–117.975 MHz, glideslopes on 328.6–335.4 MHz.
        v.push_back({ "vor", "VOR / ILS", "is on 108\xe2\x80\x93" "118 MHz (VOR, ILS localiser) and 328.6\xe2\x80\x93" "335.4 MHz (glideslope)",
            { band(108.0e6, 117.975e6), band(328.6e6, 335.4e6) } });
        // ★ V12 beta90 FUNcube telemetry (vibe_fctlm.h): AO-73's BPSK 1200 on 145.935 MHz, ±4 kHz of Doppler
        v.push_back({ "fctlm", "FUNcube telemetry", "is on 145.935 MHz (AO-73, FUNcube-1)", { ch(145.935e6, 5e3) } });
        // ★ V12 2026-11-24 ORBCOMM (docs/v12/ORBCOMM.md): the subscriber downlinks in use, 137.2–137.8 MHz
        v.push_back({ "orbcomm", "ORBCOMM", "is on 137.2\xe2\x80\x93" "137.8 MHz (the ORBCOMM satellites)", { band(137.19e6, 137.81e6) } });
        // ★ V12 COSPAS-SARSAT (docs/v12/SARSAT.md): first-generation distress beacons, 406.0–406.1 MHz.
        v.push_back({ "sarsat", "406 MHz beacons", "is on 406.0\xe2\x80\x93" "406.1 MHz", { band(406.0e6, 406.1e6) } });
        return v;
    }();
    return t;
}

inline const Entry* entry(const std::string& id) {
    for (const auto& e : table()) if (id == e.id) return &e;
    return nullptr;
}

/** What the radio can tune, for this question: the ranges, and whether they are an owner's LOCKED window (the words
 *  differ: "outside this radio's locked range" vs "out of this radio's reach"). Empty ranges = unknown: never grey. */
struct Reach {
    vibebands::Ranges ranges;
    bool locked = false;
};

/** ★★ A radio's RF reach from its driver (vibebands::driverCoverage — the table hwinfo and the directory publish), the
 *  converter in front of it (hardware = wanted − offset, clipped to what the converter passes — the benchmark's rule,
 *  vibe_benchmark_hw.h radioFor), the RTL's HF path, and the owner's allow / block lists.
 *  ★ `rtlHf`: an RTL reaches below 24 MHz only through direct sampling (auto or on: the Q branch, 0–14.4 MHz) or a
 *    V4's own upconverter. Without either its R820T tuner starts at 24 MHz (as vsNdbReach says for LF). */
inline vibebands::Ranges reachRanges(const std::string& driverIn, double convOffsetHz = 0, double convLo = 0,
                                     double convHi = 0, int rtlHf = 1, const std::string& allowCsv = "",
                                     const std::string& blockCsv = "") {
    const std::string driver = driverIn == "rtlsdr" ? "rtl" : driverIn;
    vibebands::Ranges hw;
    for (const auto& x : vibebands::driverCoverage(driver)) {
        double lo = x.lo, hi = x.hi;
        if (driver == "rtl" && convOffsetHz == 0) {
            if (rtlHf == 0) lo = std::max(lo, 24e6);                       // tuner only
            else if (rtlHf == 2) { hw.push_back({ 0.0, 14.4e6 }); lo = std::max(lo, 24e6); }   // direct sampling
        }
        lo += convOffsetHz; hi += convOffsetHz;
        if (convOffsetHz != 0 && convHi > convLo) { lo = std::max(lo, convLo); hi = std::min(hi, convHi); }
        if (lo < 0) lo = 0;
        if (hi > lo) hw.push_back({ lo, hi });
    }
    hw = vibebands::normalise(hw);
    if (allowCsv.empty() && blockCsv.empty()) return hw;
    return vibebands::permitted(hw, allowCsv, blockCsv);
}

inline bool reachable(const Chan& c, const vibebands::Ranges& r) {
    for (const auto& x : r) {
        if (c.part ? (x.lo < c.hi && x.hi > c.lo) : (x.lo <= c.lo && x.hi >= c.hi)) return true;
    }
    return false;
}

/** "88.0–96.0 MHz", "500 kHz–31.0 MHz" — a range as a person reads it. */
inline std::string fmtHz(double hz) {
    char b[40];
    if (hz >= 1e9) std::snprintf(b, sizeof b, "%.2f GHz", hz / 1e9);
    else if (hz >= 1e6) std::snprintf(b, sizeof b, "%.1f MHz", hz / 1e6);
    else std::snprintf(b, sizeof b, "%.0f kHz", hz / 1e3);
    return b;
}
inline std::string fmtRange(const vibebands::Range& x) {
    char b[80];
    if (x.lo >= 1e6 && x.hi < 1e9) std::snprintf(b, sizeof b, "%.1f\xe2\x80\x93%.1f MHz", x.lo / 1e6, x.hi / 1e6);
    else std::snprintf(b, sizeof b, "%s\xe2\x80\x93%s", fmtHz(x.lo).c_str(), fmtHz(x.hi).c_str());
    return b;
}
inline std::string fmtRanges(const vibebands::Ranges& r) {
    std::string s;
    for (size_t i = 0; i < r.size(); ++i) s += (i ? (i + 1 == r.size() ? " and " : ", ") : "") + fmtRange(r[i]);
    return s;
}

/** ★★ WHY decoder `id` cannot run on this radio, in words with the numbers — or "" when it can (or is not a
 *  fixed-frequency decoder, or the reach is unknown). The owner's block is NOT asked here: the caller asks it first,
 *  and it wins with its own wording. */
inline std::string whyNot(const std::string& id, const Reach& reach) {
    const Entry* e = entry(id);
    if (!e || reach.ranges.empty()) return {};
    for (const auto& c : e->chans) if (reachable(c, reach.ranges)) return {};
    std::string s;
    if (reach.locked) s = "Outside this radio's locked range (" + fmtRanges(reach.ranges) + ")";
    else if (reach.ranges.size() <= 3) s = "Out of this radio's reach (" + fmtRanges(reach.ranges) + ")";
    else s = "Out of this radio's reach";
    return s + " \xe2\x80\x94 " + e->name + " " + e->where;
}

// ── ONE DECODER, SEVERAL BANDS (b101) ────────────────────────────────────────────────────────────────────────────

/* ★★★ b101 PER-BAND SWITCHES (Stuart 12-01). A decoder that works on more than one band is listed once per band on the
 *  Setup page ("DSC – HF", "DSC – VHF") and its owner can block one band and keep the other. The ids are the decoder's
 *  own with the band after a dash: "dsc-hf", "dsc-vhf".
 *  ★★ BACKWARD COMPATIBLE, BOTH WAYS. A config's plain "dsc" (every list written before b101) keeps meaning EVERY band:
 *     the enforced list (effectiveBlocked) adds each band's id beside it. And when every band's id is blocked, the plain
 *     id is added too — so every reader that asks "is DSC off altogether?" (the map layer, the published modes list,
 *     the clients' key, an older client) gets the answer it always got. Nothing an owner blocked is ever unblocked by a
 *     new id: a reader asking about one band asks that band's id, and "dsc" has already put it in the list.
 *  ★ How the server knows the band: by what the decoder was ASKED to decode, never the dial — DSC's attach says
 *     "band":"vhf" for channel 70 (1200 Bd FSK on FM audio) and anything else is MF/HF (100 Bd, 170 Hz on SSB); the two
 *     are different demodulators, so a listener retuning after the attach cannot carry one band's decoder onto the other. */
/*  ★★ b101 (Stuart 12-01: "yes put the options in each section") APRS and SELCAL too. APRS's band is its attach (300 Bd =
 *  HF; 1200 / 9600 / AUTO = VHF / UHF), as DSC's. SELCAL reads whatever AM audio the listener tunes, so its band is the
 *  DIAL (`byDial`): judged at the attach AND re-judged while it runs (local_sdr_shim.cpp's decoder socket) — a retune into
 *  a band switched off stops it with the same words, so a retune cannot carry it across. */
struct Split { const char* id; std::vector<const char*> bands; bool byDial = false; };
inline const std::vector<Split>& splitBands() {
    static const std::vector<Split> t = { { "dsc", { "hf", "vhf" } }, { "aprs", { "hf", "vhf" } }, { "selcal", { "hf", "vhf", }, true } };
    return t;
}
/** The band word of an RF frequency, for a split judged by the dial: below 30 MHz "hf", else "vhf". */
inline const char* dialBand(double hz) { return hz < 30e6 ? "hf" : "vhf"; }
inline const Split* splitOf(const std::string& id) {
    for (const auto& s : splitBands()) if (id == s.id) return &s;
    return nullptr;
}

// ── REGION DEFAULT ────────────────────────────────────────────────────────────────────────────────────────────────

/** A decoder that is OFF BY DEFAULT outside the ITU regions in `onIn` (bit 1 = Region 1, 2 = Region 2, 4 = Region 3),
 *  with the words the Setup page shows beside its switch. */
struct RegionDefault { const char* id; unsigned onIn; const char* why; };

inline const std::vector<RegionDefault>& regionDefaults() {
    static const std::vector<RegionDefault> t = {
        { "same", 2u,
          "Off by default here: SAME is North America's weather-alert system \xe2\x80\x94 nothing broadcasts it in this region" },
        { "dab", 1u | 4u,
          "Off by default in the Americas: there is no DAB broadcasting there" },
    };
    return t;
}

/** The region default that switches `id` off here, or nullptr. Region 0 / unknown = none. */
inline const RegionDefault* regionOff(const std::string& id, int region) {
    if (region < 1 || region > 3) return nullptr;
    for (const auto& d : regionDefaults())
        if (id == d.id && !(d.onIn & (1u << (region - 1)))) return &d;
    return nullptr;
}

inline std::vector<std::string> tokens(const std::string& csv) {
    std::vector<std::string> out;
    std::string tok;
    for (size_t i = 0; i <= csv.size(); ++i) {
        const char c = i < csv.size() ? csv[i] : ',';
        if (c == ',' || c == ' ' || c == ';' || c == '\t' || c == '\n') { if (!tok.empty()) out.push_back(tok); tok.clear(); }
        else tok += char(std::tolower((unsigned char)c));
    }
    return out;
}

// ── NEW MODES (beta96) ────────────────────────────────────────────────────────────────────────────────────────────

/* ★★★ beta96 A MODE AN UPDATE ADDS IS NOT SWITCHED ON BEHIND A RESTRICTED OWNER'S BACK (Stuart 11-26, docs/v12/NEW-MODES-OFF.md).
 *  The owner's list is a BLOCKED list, so any mode it does not name is on — including every mode a later release adds.
 *  Paul's Almere radio was set up ADS-B only (every other mode off, the only-mode exit lock on); later betas added
 *  modes his list could not name (DV signalling, VOR MAP …), they came in ON, and listeners could leave ADS-B again.
 *  (beta93's fix covered VOR MAP only, and only where the list named EVERY demodulator — his did not name dvsig.)
 *
 *  THE RULE. Each switch on the Setup page's Modes and decoders card has the GENERATION it first appeared in (the table
 *  below = the per-release mode lists). The owner's list carries two words of its own, beside the ids:
 *    • "seen@N"        — the owner has seen every switch up to generation N (written by every save of the card);
 *    • "newmodes@on" / "newmodes@off" — the owner's answer to "when an update adds new modes" (absent = automatic).
 *  A switch newer than what the owner has seen is NEW. A new switch is OFF unless the owner ticked it ("+id") when:
 *    • the radio is SINGLE-MODE by the owner's own ticks (every listening demodulator they saw is off, and at most one
 *      whole-radio mode they saw is on) — ALWAYS, whatever the answer above: the exit lock must hold; or
 *    • the owner said "newmodes@off"; or
 *    • automatic, and the owner blocked ANY switch (a restricted receiver). Nothing blocked = new modes ON, as ever.
 *  MIGRATION: a list written before beta96 has no "seen@". Unrestricted: everything counts as seen (no change). Restricted:
 *  the newest switch the list NAMES is the oldest release that can have written it, so everything after that one is new
 *  — an ADS-B-only list from beta81 names nothing newer than generation 80, so DV signalling (87), VOR MAP (93) … are
 *  new and, the radio being single-mode, off. ONE RULE, THREE READERS: the Setup page (MODE_GENS … in
 *  vibe_setup_page.h, a copy test-new-modes.cpp holds to this table) and the app (src/lib/newModes.ts, which reads the
 *  table from its own engine: LocalSdrShim::regionDefaultsJson → modeGensJson). */
struct ModeGen { const char* id; int gen; bool option; };
/** ★ The generation of THIS build's list. Adding a switch to BLOCKABLE (vibe_setup_page.h, ServerModeScreen.tsx)? Add it
 *  below with the release it ships in and raise this to match — test-new-modes.cpp fails on a switch missing here. */
constexpr int kModeGenNow = 101;
/** ★★ An old restricted list that is NOT single-mode counts as having seen this generation (see newModesState). */
constexpr int kUnstampedRestrictedSeen = 95;
inline const std::vector<ModeGen>& modeGens() {
    static const std::vector<ModeGen> t = {
        // 0 — the list as 11.x shipped it (vibeserver-mac-v11.0.16)
        {"wfm",0,false},{"nfm",0,false},{"am",0,false},{"usb",0,false},{"lsb",0,false},{"cwu",0,false},{"cwl",0,false},
        {"dab",0,false},{"rds",0,false},{"rtty",0,false},{"navtex",0,false},{"wefax",0,false},{"sstv",0,false},
        {"ft8",0,false},{"time",0,false},{"spots",0,false},
        // 63 — V12 up to beta63 (lite-v12.0.0-beta63)
        {"tone",63,false},{"sam",63,false},{"sau",63,false},{"sal",63,false},{"ecssu",63,false},{"ecssl",63,false},
        {"amst",63,false},{"drm",63,false},{"spotsband",63,false},{"ism",63,false},{"lora",63,false},{"cw",63,false},
        {"psk",63,false},{"dsc",63,false},
        // ★★ b101 DSC's two bands (splitBands) — DSC's own generation: they are DSC's switch in two halves, never a new mode
        //   (a list that has seen DSC has seen them; a list from before DSC has them off exactly when "dsc" is)
        {"dsc-hf",63,false},{"dsc-vhf",63,false},
        // ★★ b101 APRS's and SELCAL's bands likewise (their own generation, 63)
        {"aprs-hf",63,false},{"aprs-vhf",63,false},{"selcal-hf",63,false},{"selcal-vhf",63,false},{"sitora",63,false},{"same",63,false},{"selcal",63,false},{"mfsk",63,false},
        {"hell",63,false},{"ndb",63,false},{"jtty",63,false},{"ais",63,false},{"aisstore",63,false},{"aprs",63,false},
        {"adsb",63,false},{"lora+all",63,true},
        // 80 — FreeDV, M17, LoRa APRS / MeshCom / FANET, HFDL, NCDXF, balloons, tones, Comm-B, datalink, sondes
        {"freedv",80,false},{"rade",80,false},{"m17",80,false},{"loraaprs",80,false},{"meshcom",80,false},
        {"fanet",80,false},{"hfdl",80,false},{"ncdxf",80,false},{"balloon",80,false},{"tones",80,false},
        {"commb",80,false},{"avdata",80,false},{"sondes",80,false},{"tones+digits",80,true},{"avdata+text",80,true},
        // 87 — DV signalling, VARA tag, LRPT, VOR / ILS, SARSAT, ALE
        {"dvsig",87,false},{"varatag",87,false},{"lrpt",87,false},{"vor",87,false},{"sarsat",87,false},{"ale",87,false},
        {"dvsig+ids",87,true},{"ale+amd",87,true},
        // 90 — FUNcube telemetry · 91 — satellite labels, FT8 dig deeper
        {"fctlm",90,false},{"satlabels",91,false},{"ft8+deep",91,true},{"ft8-deep",91,true},
        // 93 — ORBCOMM, VOR MAP, the datalink's 8 MS/s
        {"orbcomm",93,false},{"vormap",93,false},{"avdata+8m",93,true},
        // 96 — MARITIME's 8 MS/s (AIS + DSC channel 70)
        {"ais+8m",96,true},
        // 96 — SATELLITE mode as its own switch (it ran from beta90, with no switch)
        {"sat",96,false},
        // ★★ b98 "Keep public mesh messages in the gallery" (vibe_mesh_gallery.h) — IN the list when OFF, as "ft8-deep": an
        //   option, never a new mode. Dated 96 (the newest generation this table has): a list naming it was written by a
        //   b98 page, so it has seen 96 at least — evidence that is never wrong.
        {"lora-meshlog",96,true},
        // 101 — DSB (the carrier recovered from the sidebands, SyncAm Det::DSB)
        {"dsb",101,false},
        // 101 — ★★★ b101 the HF VOICE SKIMMER (vibe_voice_skim.h): voice markers on the waterfall + the scanner's live list
        {"voiceskim",101,false},
        // 101 — ★★ b101 WEFAX auto interference removal (vibe_airm_auto.h): an OPTION ("wefax+airm" on / "wefax-airm" off, the
        //   owner's word over automatic) — never a new mode
        {"wefax+airm",101,true},
        // ★★★ b104 WHO SEES THE MESSAGE TEXT, per type (Stuart 12-13: "Off / Admin only / Everybody" — local_sdr_shim.cpp
        //   vsTextReach): "<src>+text" the owner only, "<src>+public" every listener. Options, never new modes; dated 101 (the
        //   newest generation this table has), as lora-meshlog: a list naming one was written by a b104 page — evidence never wrong.
        {"acars+text",101,true},{"acars+public",101,true},{"vdl2+text",101,true},{"vdl2+public",101,true},
        {"hfdl+text",101,true},{"hfdl+public",101,true},
        //   …and Everybody for the three off-amateur-band opt-ins (their old tokens — ale+amd, tones+digits, dvsig+ids — are Admin only)
        {"ale+public",101,true},{"tones+public",101,true},{"dvsig+public",101,true},
        //   …and ★★★ b104 the PAGING decoder itself (Off / Admin only "paging+owner" / Everybody "paging+public" — vsPagingRunGroup)
        {"paging+owner",101,true},{"paging+public",101,true},
    };
    return t;
}
/** The listening demodulators and the whole-radio modes — the only-mode rule's two lists (local_sdr_shim.cpp onlyModeNow). */
inline const std::vector<const char*>& listeningDemods() {
    static const std::vector<const char*> t = { "wfm", "nfm", "am", "sam", "sau", "sal", "ecssu", "ecssl", "amst", "dsb",
                                                "usb", "lsb", "cwu", "cwl", "drm", "freedv", "m17", "dvsig" };
    return t;
}
inline const std::vector<const char*>& wholeRadioModes() {
    static const std::vector<const char*> t = { "dab", "adsb", "ism", "ndb", "ais", "avdata", "sondes", "vormap" };
    return t;
}
inline const ModeGen* modeGen(const std::string& id) {
    for (const auto& m : modeGens()) if (id == m.id) return &m;
    return nullptr;
}
/** ★★ THE ONLY MODE's list half (local_sdr_shim.cpp onlyModeNow asks this, then whether that mode can run here): the
 *  one whole-radio mode left on when every listening demodulator is off, or "" — `blocked(id)` is the ENFORCED list. */
template <class Blocked> inline std::string onlyModeLeft(Blocked blocked) {
    for (const char* m : listeningDemods()) if (!blocked(m)) return {};
    const char* left = nullptr;
    for (const char* m : wholeRadioModes()) if (!blocked(m)) { if (left) return {}; left = m; }
    return left ? std::string(left) : std::string();
}
/** The owner's own words about new modes ("seen@N", "newmodes@…") — never a mode, never enforced, never published. */
inline bool isNewModesWord(const std::string& tok) {
    return tok.compare(0, 5, "seen@") == 0 || tok.compare(0, 9, "newmodes@") == 0;
}
struct NewModesState {
    int  seen = kModeGenNow;   // generation the owner has seen
    bool stamped = false;      // "seen@N" present (else derived)
    bool restricted = false;   // the owner blocked any switch of the table
    bool single = false;       // single-mode by the owner's ticks (the exit lock)
    int  policy = 0;           // +1 "newmodes@on", -1 "newmodes@off", 0 automatic
    bool off = false;          // new switches start OFF on this radio
};
inline NewModesState newModesState(const std::vector<std::string>& t) {
    auto has = [&](const std::string& k) { for (const auto& x : t) if (x == k) return true; return false; };
    NewModesState s;
    int evidence = 0;
    for (const auto& x : t) {
        if (x.compare(0, 5, "seen@") == 0) {
            const int n = std::atoi(x.c_str() + 5);
            s.seen = n < 0 ? 0 : n > kModeGenNow ? kModeGenNow : n;
            s.stamped = true;
        } else if (x == "newmodes@on") s.policy = 1;
        else if (x == "newmodes@off") s.policy = -1;
        else if (const ModeGen* g = modeGen(x[0] == '+' ? x.substr(1) : x)) {
            if (g->gen > evidence) evidence = g->gen;
            if (x[0] != '+' && !g->option) s.restricted = true;
        }
    }
    auto singleAt = [&](int seen) {
        auto seenOff = [&](const char* id) { const ModeGen* g = modeGen(id); return !g || g->gen > seen || has(id); };
        for (const char* d : listeningDemods()) if (!seenOff(d)) return false;
        int left = 0;
        for (const char* w : wholeRadioModes()) if (!seenOff(w)) ++left;
        return left <= 1;
    };
    /* ★★ MIGRATION (no "seen@"). A single-mode list names everything of its era, so its newest token dates it. A list that
     *  restricts only a few switches does not ("dab" alone could be from 11.x or beta95) — dating it from its newest token
     *  would switch OFF every mode since (ADS-B, ISM, SAM … for a "dab" list), on servers whose owners chose none of that.
     *  So such a list counts as having seen this build's predecessor's list (kUnstampedRestrictedSeen): only switches new
     *  in THIS update come in off. One constant, three copies (vibe_setup_page.h, src/utils/newModes.ts). */
    /* ★★ …AND A SINGLE-MODE LIST IS ALSO DATED BY THE MODE IT LEFT ON (b96 integrate, test-server-vormap): an owner who
     *  blocked every demodulator and every whole-radio mode but the VOR MAP (93) names nothing newer than 87 (dvsig), so
     *  dating it by its newest BLOCKED token made the VOR map itself "new" and switched it off — a receiver with no modes
     *  and no only-mode lock. A list leaves at least one mode on, so when none of its newest token's era is left, the one
     *  left on is newer: the list is dated by the oldest whole-radio mode it did not block. One rule, three copies. */
    if (!s.stamped && s.restricted && singleAt(evidence)) {
        int leftOfEra = 0, lo = 0;
        for (const char* w : wholeRadioModes()) {
            const ModeGen* g = modeGen(w);
            if (!g || has(w)) continue;
            if (g->gen <= evidence) ++leftOfEra;
            else if (!lo || g->gen < lo) lo = g->gen;
        }
        if (!leftOfEra && lo) evidence = lo;
    }
    if (!s.stamped) s.seen = !s.restricted ? kModeGenNow : singleAt(evidence) ? evidence : std::max(evidence, kUnstampedRestrictedSeen);
    s.single = singleAt(s.seen);
    s.off = s.single || s.policy < 0 || (s.policy == 0 && s.restricted);
    return s;
}
/** Is `id` a NEW switch here (newer than the owner has seen, not an option)? */
inline bool isNewMode(const std::string& id, const NewModesState& s) {
    const ModeGen* g = modeGen(id);
    return g && !g->option && g->gen > s.seen;
}
/** True when new switch `id` is off on this radio by the rule above (the owner has not ticked it). */
inline bool newModeOff(const std::string& id, const std::vector<std::string>& t) {
    // ★★ b101 a decoder switched per band is never new on its own: its bands are (same generation), and withSplits puts the
    //   plain id back when both are off — so an owner's tick on one band ("+dsc-hf") is never undone by the plain id
    if (splitOf(id)) return false;
    const NewModesState s = newModesState(t);
    if (!isNewMode(id, s) || !s.off) return false;
    for (const auto& x : t) if (x == id || x == "+" + id) return false;
    return true;
}
/** `,"modeGen":96,"modeGens":{"wfm":0,…}` — the table, for the Setup page and the app (one table, three readers). */
inline std::string modeGensJson() {
    std::string j = ",\"modeGen\":" + std::to_string(kModeGenNow) + ",\"modeGenUnstamped\":" + std::to_string(kUnstampedRestrictedSeen)
                  + ",\"modeGens\":{";
    bool first = true;
    for (const auto& m : modeGens()) {
        if (m.option) continue;
        j += std::string(first ? "" : ",") + "\"" + m.id + "\":" + std::to_string(m.gen);
        first = false;
    }
    return j + "}";
}

/** ★★★ b101 the per-band ids, both ways (splitBands): a plain "dsc" adds "dsc-hf,dsc-vhf"; every band's id adds "dsc".
 *  Idempotent; the order of what was there is kept, additions go on the end. */
inline std::string withSplits(const std::string& csv) {
    std::vector<std::string> t = tokens(csv);
    auto has = [&](const std::string& k) { for (const auto& x : t) if (x == k) return true; return false; };
    std::string out = csv;
    auto add = [&](const std::string& k) { if (has(k)) return; t.push_back(k); out += (out.empty() ? "" : ",") + k; };
    for (const auto& s : splitBands()) {
        if (has(s.id)) { for (const char* b : s.bands) add(std::string(s.id) + "-" + b); continue; }
        bool all = true;
        for (const char* b : s.bands) if (!has(std::string(s.id) + "-" + b)) { all = false; break; }
        if (all) add(s.id);
    }
    return out;
}

/** ★★★ THE LIST THE SERVER ENFORCES: the owner's own CSV, plus each region default that is off here and that the owner
 *  has said nothing about (neither "same" nor "+same"). The "+id" tokens are the owner's word and are dropped from the
 *  result — they mean only "not off", and no reader of the effective list (hwinfo's `blocked`, every vsModeBlocked
 *  caller) has any use for them. */
inline std::string effectiveBlocked(const std::string& ownerCsv, int region) {
    const std::vector<std::string> t = tokens(ownerCsv);
    auto has = [&](const std::string& k) { for (const auto& x : t) if (x == k) return true; return false; };
    std::string out;
    for (const auto& x : t) {
        if (x[0] == '+' || isNewModesWord(x)) continue;   // ★ beta96 "seen@N" / "newmodes@…" are the owner's words, not modes
        out += (out.empty() ? "" : ",") + x;
    }
    for (const auto& d : regionDefaults()) {
        if (!regionOff(d.id, region)) continue;
        if (has(d.id) || has(std::string("+") + d.id)) continue;
        out += (out.empty() ? "" : ",") + std::string(d.id);
    }
    // ★★★ beta96 a switch added after the owner restricted this radio (newModesState) — off until they tick it
    for (const auto& m : modeGens())
        if (!m.option && newModeOff(m.id, t)) out += (out.empty() ? "" : ",") + std::string(m.id);
    return withSplits(out);
}

inline std::string jsonEsc(const std::string& s) {
    std::string o;
    for (char c : s) { if (c == '"' || c == '\\') o += '\\'; o += c; }
    return o;
}

/** `,"region":N,"regionDefaults":[{"id":"same","why":"…"}]` — the defaults that are OFF here, for the Setup page's
 *  switches. Nothing at all when the region is unknown. */
inline std::string regionJson(int region) {
    if (region < 1 || region > 3) return {};
    std::string j = ",\"region\":" + std::to_string(region) + ",\"regionDefaults\":[";
    bool first = true;
    for (const auto& d : regionDefaults()) {
        if (!regionOff(d.id, region)) continue;
        j += std::string(first ? "" : ",") + "{\"id\":\"" + d.id + "\",\"why\":\"" + jsonEsc(d.why) + "\"}";
        first = false;
    }
    return j + "]";
}

} // namespace vibereach
