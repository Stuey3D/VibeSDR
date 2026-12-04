// vibe_bands.h — what an owner will let listeners tune to, as a set of ranges.
//
// ★★★ ONE EFFECTIVE SET, COMPUTED ONCE. The owner writes two lists — allow and block — and the
//     question every other part of the server asks is the same one: "may this frequency be tuned?"
//     Answering it from two lists at each call site is how the client and the server end up
//     disagreeing about where the radio may go, which is the worst outcome: the readout says one
//     thing and the hardware does another. So both lists collapse HERE into a single ordered,
//     non-overlapping set of permitted ranges, and everything downstream reads only that.
//
// ★★ THE HARDWARE ALWAYS WINS. Coverage is intersected first: an owner may allow 0–2 GHz, but an
//    Airspy HF+ still cannot hear 40 MHz, and offering it is how a listener ends up parked on dead
//    air blaming the receiver. Same reasoning as the published 31–60 MHz hole.
//
// ★ Empty allow list = "everything the hardware can reach". It must not mean "nothing", or an
//   owner who only wanted to block the airband would take their receiver off the air.
#pragma once

#include <algorithm>
#include <cctype>
// ★ <cmath> for std::fabs in bandLabel(). It arrives transitively on clang/macOS and NOT on
//   Debian's gcc, so leaving it out builds clean here and fails on the machine that ships —
//   see mac_only_compile_is_not_a_build. Named includes only.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <cstring>     // ★ strlen — the "Antenna C" noun strip in parseAntennaList
#include <mutex>

namespace vibebands {

struct Range {
    double lo = 0, hi = 0;
    bool valid() const { return hi > lo && lo >= 0; }
};
using Ranges = std::vector<Range>;

/** ★★★ THE BAND PLAN DEPENDS ON WHERE THE RECEIVER IS. A server in the US is in ITU Region 2 and
 *  its allocations genuinely differ — 40 m runs to 7.300 not 7.200, 2 m to 148 not 146, medium
 *  wave to 1705 not 1606.5 — so shipping one continent's edges everywhere would block slices an
 *  American owner is entitled to and offer slices a European one is not (Stuart, 2026-08-08: "the
 *  bandplan needs to be ITU related so a server setup in the US gets its correct bandplan rather
 *  than our European one").
 *  ★ Only the differences are encoded. Where all three regions agree — the shortwave broadcast
 *    bands, the airband, DAB — there is one entry and no room for a transcription error. */
struct NamedBand { const char* id; const char* label; double lo, hi; };

/**
 * ITU region from a position. 1 = Europe/Africa/Middle East, 2 = the Americas, 3 = Asia-Pacific.
 *
 * ★★ SIMPLIFIED ON PURPOSE, and here is the seam: the real boundary runs along political borders,
 *    so longitude alone puts SIBERIA in Region 3 when Russia is Region 1 throughout. The carve-out
 *    below handles that case because it is the large one; the remaining error is at borders where
 *    the amateur allocations are the same anyway. A receiver's own operator can always type an
 *    explicit range, which is the escape hatch that makes an approximation acceptable here.
 * ★ Unknown position ⇒ Region 1: this server is written and mostly run in Europe, and a default
 *   that is right most of the time beats refusing to offer any presets at all.
 */
inline int ituRegion(double lat, double lon, bool havePos) {
    if (!havePos) return 1;
    while (lon >  180.0) lon -= 360.0;
    while (lon < -180.0) lon += 360.0;
    if (lon >= -170.0 && lon < -20.0) return 2;             // the Americas
    if (lon >= -20.0  && lon <  40.0) return 1;             // Europe, Africa, the Middle East
    if (lon >= 40.0 && lat >= 41.0)   return 1;             // ★ Russia is Region 1 to the Pacific
    return 3;                                                // Asia-Pacific
}

inline const std::vector<NamedBand>& namedBands(int region = 1) {
    // ★ Built once per region and handed out by reference — the caller iterates it on every
    //   hardware request and every parse.
    static const std::vector<NamedBand> kCommon = {
        { "lw",       "Long wave broadcast",   148500.0,     283500.0 },
        { "120m",     "120 m broadcast",      2300000.0,    2495000.0 },
        { "90m",      "90 m broadcast",       3200000.0,    3400000.0 },
        { "75m",      "75 m broadcast",       3900000.0,    4000000.0 },
        { "60mb",     "60 m broadcast",       4750000.0,    5060000.0 },
        { "60m",      "60 m amateur",         5258500.0,    5406500.0 },
        { "49m",      "49 m broadcast",       5900000.0,    6200000.0 },
        { "41m",      "41 m broadcast",       7200000.0,    7450000.0 },
        { "31m",      "31 m broadcast",       9400000.0,    9900000.0 },
        { "30m",      "30 m amateur",        10100000.0,   10150000.0 },
        { "25m",      "25 m broadcast",      11600000.0,   12100000.0 },
        { "22m",      "22 m broadcast",      13570000.0,   13870000.0 },
        { "20m",      "20 m amateur",        14000000.0,   14350000.0 },
        { "17m",      "17 m amateur",        18068000.0,   18168000.0 },
        { "16m",      "16 m broadcast",      17480000.0,   17900000.0 },
        { "15m",      "15 m amateur",        21000000.0,   21450000.0 },
        { "13m",      "13 m broadcast",      21450000.0,   21850000.0 },
        { "12m",      "12 m amateur",        24890000.0,   24990000.0 },
        { "11m",      "11 m broadcast",      25670000.0,   26100000.0 },
        { "cb",       "CB (27 MHz)",         26965000.0,   27405000.0 },
        { "10m",      "10 m amateur",        28000000.0,   29700000.0 },
        { "air",      "VHF airband",        108000000.0,  137000000.0 },
        { "marine",   "Marine VHF",         156000000.0,  162050000.0 },
        { "dab",      "DAB (Band III)",     174000000.0,  240000000.0 },
        /* ── ABOVE 70cm: WHAT IS UP THERE ─────────────────────────────────────────────────────
         * ★★★ THIS TABLE STOPPED AT DAB, AND THE DIRECTORY'S DIAL SHOWED IT — everything past
         *   70 cm was bare, so a receiver advertising 1.7 GHz of coverage drew a ruler with no
         *   marks on the top two thirds of it (Stuart, 2026-09-01: "that looks pretty bare above
         *   70cm band at the moment").
         * ★★★ MIRRORS src/constants/bandPlan.ts, BUT IT IS NOT A COPY OF IT AND MUST NOT BECOME
         *   ONE. These two tables answer different questions: the app's plan drives TUNING (it
         *   carries mode and step and splits bands wherever those differ), while this one is a
         *   NAMED VOCABULARY — the ids are what an owner writes in allowRanges/blockRanges and
         *   what the directory dial labels. So this list is the coarser of the two on purpose:
         *   one entry per thing worth naming, no mode, no step, no sub-splits.
         * ★★ THE TYPE IS DERIVED FROM THE LABEL by gen-bandplan.cpp — "amateur" gives ham,
         *   "broadcast"/"DAB" gives broadcast, everything else utility. So the word "amateur" in
         *   these labels is load-bearing, not decoration: drop it and the dial colours the band
         *   as a utility allocation.
         * ★ Most of this needs no converter — an ordinary dongle reaches everything up to
         *   Iridium, which is what makes it worth drawing. */
        { "wxsat",    "Weather satellites",  137000000.0,  138000000.0 },
        { "milsat",   "UHF military satcom", 240000000.0,  270000000.0 },
        { "milsatup", "UHF military satcom uplink", 292000000.0, 318000000.0 },
        { "sonde",    "Radiosondes",        400150000.0,  406000000.0 },
        { "adsb",     "ADS-B (Mode S)",    1089000000.0, 1091000000.0 },
        { "inmarsat", "Inmarsat",          1525000000.0, 1559000000.0 },
        { "gps",      "GPS L1",            1574000000.0, 1577000000.0 },
        { "iridium",  "Iridium",           1616000000.0, 1626500000.0 },
        { "23cm",     "23 cm amateur",     1240000000.0, 1300000000.0 },
        { "13cm",     "13 cm amateur",     2300000000.0, 2450000000.0 },
        { "6cm",      "6 cm amateur",      5650000000.0, 5850000000.0 },
        { "3cm",      "3 cm amateur",     10000000000.0, 10500000000.0 },
        /* ★ "amateur" IS LOAD-BEARING HERE, not phrasing. gen-bandplan.cpp derives the band's
         *   TYPE from this label, so "QO-100 narrowband" alone came out coloured as a utility
         *   allocation on the directory dial when it is an amateur satellite transponder. */
        { "qo100",    "QO-100 amateur satellite", 10489500000.0, 10490000000.0 },
        { "1.2cm",    "1.2 cm amateur",   24000000000.0, 24250000000.0 },
    };
    // Where the regions differ. Sources: ITU Radio Regulations Article 5 allocations.
    // ★★★ "FM Broadcast Band", NOT "FM broadcast". A restriction shown as "FM" is ambiguous in a
    //     way that matters here: it reads as easily as "this receiver is locked to the FM
    //     DEMODULATOR" as it does "locked to the FM broadcast band", and those are completely
    //     different limitations (Stuart, 2026-08-22). Naming the BAND removes the reading that is
    //     not true.
    //  ★ Changed in the table rather than at either call site, because this is the one vocabulary
    //    the receiver's landing page and the public directory both draw on — a second copy is how
    //    they end up disagreeing about what a server offers.
    static const std::vector<NamedBand> kR1 = {
        { "mw",   "AM (medium wave) broadcast", 526500.0, 1606500.0 },
        { "160m", "160 m amateur",   1810000.0,    2000000.0 },
        { "80m",  "80 m amateur",    3500000.0,    3800000.0 },
        { "40m",  "40 m amateur",    7000000.0,    7200000.0 },
        { "6m",   "6 m amateur",    50000000.0,   52000000.0 },
        { "fm",   "FM Broadcast Band",   87500000.0,  108000000.0 },
        { "2m",   "2 m amateur",   144000000.0,  146000000.0 },
        { "70cm", "70 cm amateur", 430000000.0,  440000000.0 },
        { "pmr",  "PMR446",        446000000.0,  446200000.0 },
        // ★ 9cm is the one microwave band the regions genuinely disagree about, so it sits here
        //   with 2m and 70cm rather than being averaged into a span wrong in every region.
        { "9cm",  "9 cm amateur", 3400000000.0, 3475000000.0 },
    };
    static const std::vector<NamedBand> kR2 = {
        { "mw",   "AM (medium wave) broadcast", 525000.0, 1705000.0 },
        { "160m", "160 m amateur",   1800000.0,    2000000.0 },
        { "80m",  "80 m amateur",    3500000.0,    4000000.0 },
        { "40m",  "40 m amateur",    7000000.0,    7300000.0 },
        { "6m",   "6 m amateur",    50000000.0,   54000000.0 },
        { "fm",   "FM Broadcast Band",   88000000.0,  108000000.0 },
        { "2m",   "2 m amateur",   144000000.0,  148000000.0 },
        { "70cm", "70 cm amateur", 420000000.0,  450000000.0 },
        { "frs",  "FRS/GMRS",      462550000.0,  467725000.0 },
        { "uat",  "ADS-B UAT",      978000000.0,  978000000.0 + 2000000.0 },
        { "9cm",  "9 cm amateur", 3300000000.0, 3500000000.0 },
    };
    static const std::vector<NamedBand> kR3 = {
        { "mw",   "AM (medium wave) broadcast", 526500.0, 1606500.0 },
        { "160m", "160 m amateur",   1800000.0,    2000000.0 },
        { "80m",  "80 m amateur",    3500000.0,    3900000.0 },
        { "40m",  "40 m amateur",    7000000.0,    7200000.0 },
        { "6m",   "6 m amateur",    50000000.0,   54000000.0 },
        { "fm",   "FM Broadcast Band",   87500000.0,  108000000.0 },
        { "2m",   "2 m amateur",   144000000.0,  148000000.0 },
        { "70cm", "70 cm amateur", 430000000.0,  450000000.0 },
        { "9cm",  "9 cm amateur", 3300000000.0, 3500000000.0 },
    };
    /* ★★★ BUILT EXACTLY ONCE, UNDER std::call_once. This was a bare `if (!done[r])` — two threads
     *   could both see it false and both assign the vector, and the front door hands a listener's
     *   spectrum and audio sockets to the radio child on two connection threads within the same
     *   millisecond. The second assignment freed the buffer the first was still copying from:
     *   AddressSanitizer, 2026-09-14, heap-use-after-free in namedBands() from vsTunableJson on
     *   thread T34 while T35 freed it — "malloc(): unsorted double linked list corrupted" and
     *   "double free or corruption (out)" on three dev children in one afternoon, always right
     *   after "adopted a handed-over connection". Direct connections open their sockets one after
     *   another and never raced it, which is why the bench, the probes and the apt boxes' own
     *   uptime hid it. Almost certainly the front door's long-open "double free" too. */
    static std::vector<NamedBand> built[4];
    static std::once_flag once[4];
    const int r = (region >= 1 && region <= 3) ? region : 1;
    std::call_once(once[r], [r] {
        const auto& extra = r == 2 ? kR2 : r == 3 ? kR3 : kR1;
        built[r] = kCommon;
        built[r].insert(built[r].end(), extra.begin(), extra.end());
    });
    return built[r];
}

/** The region every lookup uses when none is given. Set once from the owner's own position. */
inline int& defaultRegion() { static int r = 1; return r; }

/** ★★ MUSIC IS LIKELY HERE (Stuart 12-02: the NR's music behaviour by MODE + BAND, no audio classifier). True for a
 *  frequency inside one of THIS table's broadcast bands below 30 MHz — long wave, medium wave (this region's edges:
 *  1705 kHz in Region 2), the shortwave broadcast bands of Article 5 — so there is one list for the server, the apps
 *  (vibe_nr_broadcast_music in local_sdr_shim.cpp) and, through bandplan.json, the web. */
inline bool inAmBroadcastBand(double hz, int region = defaultRegion()) {
    if (!(hz > 0) || hz >= 30e6) return false;
    for (const auto& b : namedBands(region)) {
        if (hz < b.lo || hz > b.hi) continue;
        const char* l = b.label;
        if (std::strstr(l, "broadcast") || std::strstr(l, "Broadcast")) return true;
    }
    return false;
}
/** ★★★ b101 (Stuart 12-04, revised ~12:00) MAY SSB AUTO OPEN PAST THE LISTENER'S TOP HERE? EVERYWHERE EXCEPT THE AMATEUR
 *  BANDS. Stuart: the amateur bands get the congested wall of SSB (contest weekends) where a wider top only lets the
 *  neighbour in; broadcast, maritime (6.2–6.4 MHz, where Europe's pirates sit), aeronautical (VOLMET opening to
 *  3.5–3.8 kHz is accepted), utility and unallocated may open. Amateur = an "amateur" band of THIS table in this region
 *  (so R2's 3.9–4.0 and 7.2–7.3 MHz are amateur there, R1's are broadcast), plus the LF / MF amateur bands the table
 *  does not name (2200 m 135.7–137.8 kHz, 630 m 472–479 kHz — as the dial's band strip, src/constants/bandPlan.ts).
 *  ★ 60 m is the table's 5258.5–5406.5 kHz: RAF VOLMET on 5450 opens. */
inline bool ssbAutoMayOpen(double hz, int region = defaultRegion()) {
    if (!(hz > 0)) return false;
    if ((hz >= 135700.0 && hz <= 137800.0) || (hz >= 472000.0 && hz <= 479000.0)) return false;
    for (const auto& b : namedBands(region))
        if (hz >= b.lo && hz <= b.hi && std::strstr(b.label, "amateur")) return false;
    return true;
}
/** The AM family's wire names: AM, synchronous AM (both sidebands, upper, lower), ECSS (either side), AM stereo. */
inline bool amFamilyMode(const std::string& m) {
    return m == "am" || m == "sam" || m == "sau" || m == "sal" || m == "ecssu" || m == "ecssl" || m == "amst" || m == "dsb";
}
/** The NR's broadcast-music hint: an AM-family mode inside an AM broadcast band. */
inline bool amBroadcastMusic(double hz, const std::string& mode, int region = defaultRegion()) {
    return amFamilyMode(mode) && inAmBroadcastBand(hz, region);
}

namespace detail {

inline std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    const size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

/** "87.5MHz", "7074k", "530000" → Hz. Returns <0 when it is not a number at all. */
inline double parseHz(const std::string& raw) {
    const std::string t = trim(raw);
    if (t.empty()) return -1;
    char* end = nullptr;
    const double v = strtod(t.c_str(), &end);
    if (end == t.c_str() || v < 0) return -1;
    std::string suffix;
    for (const char* q = end; *q; ++q) if (!isspace((unsigned char)*q)) suffix += (char)tolower(*q);
    // ★ A BARE NUMBER IS HERTZ. Guessing "probably kHz because it is small" would make 7074 mean
    //   one thing in one box and another elsewhere; the UI writes units, so ambiguity here is a
    //   choice we do not have to make.
    if (suffix.empty()) return v;
    if (suffix == "hz")  return v;
    if (suffix == "k" || suffix == "khz") return v * 1e3;
    if (suffix == "m" || suffix == "mhz") return v * 1e6;
    if (suffix == "g" || suffix == "ghz") return v * 1e9;
    return -1;
}

/** The multiplier a written figure carried, or 0 when it named no unit at all.
 *  ★ Split out so a RANGE can lend the unit from one end to the other — see parseEntry. */
inline double unitFactor(const std::string& raw) {
    const std::string t = trim(raw);
    char* end = nullptr;
    strtod(t.c_str(), &end);
    if (end == t.c_str()) return 0;
    std::string suffix;
    for (const char* q = end; *q; ++q) if (!isspace((unsigned char)*q)) suffix += (char)tolower(*q);
    if (suffix.empty()) return 0;
    if (suffix == "hz") return 1;
    if (suffix == "k" || suffix == "khz") return 1e3;
    if (suffix == "m" || suffix == "mhz") return 1e6;
    if (suffix == "g" || suffix == "ghz") return 1e9;
    return 0;
}

}  // namespace detail

/** Parse one entry: a named band id, or "lo-hi" in any unit. Invalid → !valid(). */
inline Range parseEntry(const std::string& raw) {
    const std::string t = detail::trim(raw);
    Range r;
    if (t.empty()) return r;
    // A name first — names cannot contain '-', so there is no ambiguity to resolve.
    std::string lower;
    for (char c : t) lower += (char)tolower((unsigned char)c);
    // ★★ "all" — EVERYWHERE THIS RADIO CAN HEAR. A per-band list with no way to say "everywhere"
    //    forces an owner who wants one overall ceiling to add a rule for every band and to come
    //    back whenever a band is added (Stuart, 2026-08-12). A name rather than "0-4000M" so the
    //    saved config still reads as what was meant, and so no radio can ever out-range it.
    //    ★ It is an ordinary rule, so the LOWEST-WINS merge already does the right thing: an
    //      overall ceiling with a tighter FM rule leaves FM tighter, which is what both mean.
    if (lower == "all") { r.lo = 0.0; r.hi = 1e12; return r; }
    for (const auto& b : namedBands(defaultRegion()))
        if (lower == b.id) { r.lo = b.lo; r.hi = b.hi; return r; }

    const size_t dash = t.find('-');
    if (dash == std::string::npos || dash == 0) return r;
    const std::string loTxt = t.substr(0, dash), hiTxt = t.substr(dash + 1);
    double lo = detail::parseHz(loTxt);
    const double hi = detail::parseHz(hiTxt);
    if (lo < 0 || hi < 0) return r;
    /* ★★★ THE UNIT AT ONE END GOVERNS BOTH. "30-150MHz" meant 30 HERTZ to 150 MHz, because a bare
     *  number is hertz and the suffix only ever bound to the half it was written on. Nobody has
     *  ever meant that: a person writing a range puts the unit once, at the end, and means it for
     *  the pair. Found 2026-09-24 while testing the per-band aerial list — where "0-30MHz C,
     *  30-150MHz A" silently became "0-30MHz C, 30Hz-150MHz A", two rules covering HF, and only
     *  first-match-wins hid it.
     *  ★★ IT IS NOT NEW TO THAT LIST. parseEntry is also how ALLOWED/BLOCKED bands and per-band
     *     GAIN CEILINGS are read, so every owner who typed "144-146MHz" in those boxes has had a
     *     rule starting at 144 Hz. It looked like it worked because the upper end was right and
     *     the lower end is below anything the radio can tune.
     *  ★ Only ever LENT UPWARDS, from the half that named a unit to the half that did not — if
     *    both name one they are both obeyed, including a deliberately mixed "1000-30M". */
    if (lo > 0) {
        const double loUnit = detail::unitFactor(loTxt), hiUnit = detail::unitFactor(hiTxt);
        if (loUnit == 0 && hiUnit > 0) lo *= hiUnit;
    }
    r.lo = std::min(lo, hi);        // ★ tolerate a reversed pair rather than discarding it
    r.hi = std::max(lo, hi);
    return r;
}

/** Parse a comma/newline separated list. Bad entries are skipped, not fatal. */
inline Ranges parseList(const std::string& csv) {
    Ranges out;
    std::string cur;
    for (size_t i = 0; i <= csv.size(); ++i) {
        const char c = i < csv.size() ? csv[i] : ',';
        if (c == ',' || c == '\n' || c == ';') {
            const Range r = parseEntry(cur);
            if (r.valid()) out.push_back(r);
            cur.clear();
        } else cur += c;
    }
    return out;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────
//  ★★★ PER-BAND GAIN CEILINGS
// ─────────────────────────────────────────────────────────────────────────────────────────────
//
// ★★★ THE VALUE IS IN THE RADIO'S OWN CONTROL UNITS and this parser does not care what they are.
//     The three radios do not share a gain model — an RTL tuner gain is tenths of a dB from a
//     discrete list, an RSP's is an RF slider POSITION, an Airspy HF+ has no variable gain at all
//     — so nothing here converts or validates the number beyond "it is a number". The config is
//     per radio, a radio has one driver, and the admin sets it while looking at that radio's own
//     control. See briefs/BRIEF-admin-gain-limits.md.
//
// ★★ The BAND half reuses parseEntry, so an owner may write a named band — "fm:250" — as well as
//    "88-108:250". Named bands are already ITU-region aware, which a hand-typed pair is not.

struct GainRule {
    Range band;
    int   max = -1;     ///< ceiling in the radio's units; -1 = parsed nothing useful
    bool valid() const { return band.valid() && max >= 0; }
};
using GainRules = std::vector<GainRule>;

/** Parse "fm:250, 0-30M:400" — comma/newline separated, bad entries skipped rather than fatal. */
inline GainRules parseGainList(const std::string& csv) {
    GainRules out;
    std::string cur;
    for (size_t i = 0; i <= csv.size(); ++i) {
        const char c = i < csv.size() ? csv[i] : ',';
        if (c == ',' || c == '\n' || c == ';') {
            // ★ Split on the LAST colon: a band name has none, but "88-108" written as a frequency
            //   pair never contains one either, so the last is unambiguous and tolerates spaces.
            const size_t colon = cur.rfind(':');
            if (colon != std::string::npos) {
                GainRule g;
                g.band = parseEntry(cur.substr(0, colon));
                const std::string v = detail::trim(cur.substr(colon + 1));
                /* ★★★ "25dB" IS TENTHS, AND IT WAS BEING READ AS 25 — a tenth of what was asked.
                 *
                 *  Two writers, one rule. The web setup page converts before storing and writes
                 *  "fm:250"; the APP's BandLimitEditor writes what it shows the owner, "fm:25.0dB",
                 *  and `atoi` stopped at the 5. So every per-band ceiling ever set from the phone
                 *  has been TEN TIMES TIGHTER than the figure on screen — and it looked like it was
                 *  working, because a number went in and a ceiling came out (Stuart, 2026-08-28,
                 *  found while wiring the HackRF limiters into the app).
                 *  ★★ FIXED HERE RATHER THAN IN THE APP, because a config file is hand-edited too:
                 *     an owner who reads "max, e.g. 25 dB" on one screen and types that into
                 *     vibeserver.conf deserves the same answer. A bare number keeps its exact
                 *     meaning, so every existing config — and everything the setup page has ever
                 *     written — is untouched.
                 *  ★ dB means tenths of a dB on the radios whose ceiling IS a dB (RTL, HackRF).
                 *    On an RSP the ceiling is an RF POSITION and carries no unit; a suffix there
                 *    would be the owner describing the wrong quantity, and the page's placeholder
                 *    says "max RF position" for exactly that reason. */
                if (!v.empty()) {
                    const bool isDb = v.find('d') != std::string::npos
                                   || v.find('D') != std::string::npos;
                    g.max = isDb ? (int)llround(atof(v.c_str()) * 10.0) : atoi(v.c_str());
                }
                if (g.valid()) out.push_back(g);
            }
            cur.clear();
        } else cur += c;
    }
    return out;
}

/**
 * The ceiling that applies at a frequency, or -1 for none.
 *
 * ★★ THE LOWEST WINS WHERE RULES OVERLAP. An owner who writes both "fm:250" and a wider
 *    "0-2000M:400" means the tighter one on FM — reading it the other way would let a broad
 *    catch-all silently undo the specific limit they wrote for the band that was overloading.
 */
inline int gainCapAt(const GainRules& rules, double hz) {
    int cap = -1;
    for (const auto& g : rules)
        if (hz >= g.band.lo && hz <= g.band.hi && (cap < 0 || g.max < cap)) cap = g.max;
    return cap;
}

/**
 * The value written for a frequency, FIRST match wins, or -1 for none.
 *
 * ★★ NOT gainCapAt's "lowest wins" rule, and deliberately. That rule is about SAFETY: where two
 *    ceilings overlap the tighter one is the one the owner meant. A HackRF LNA/VGA split is not a
 *    limit at all — it is a preference, and "the lowest share of LNA" is not a safer answer, just
 *    an arbitrary one. The owner's own order is the least surprising tie-break, and overlapping
 *    split rules are a thing nobody sensible writes.
 */
inline int valueAt(const GainRules& rules, double hz) {
    for (const auto& g : rules)
        if (hz >= g.band.lo && hz <= g.band.hi) return g.max;
    return -1;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────
//  ★★★ PER-BAND ANTENNA — AN AUTOMATIC AERIAL SWITCH
// ─────────────────────────────────────────────────────────────────────────────────────────────
//
//  Stuart, 2026-09-24: "if a user sets it so antanna A could be for HF and below and antenna be
//  could be for VHF and antenna C could be for UHF … or simply leave the gain at maximum and use
//  the per band options as simply an automatic antenna selector", and on the syntax: "Owner may
//  type in 0-30MHz Antenna C  30-150MHz Antenna A  150MHz+ antenna B".
//
//  ★★★ IT PARSES WHAT AN OWNER ACTUALLY TYPES, which is the whole reason this is not parseGainList
//      with a string value. That one demands "band:value"; the examples above have no colon, put
//      the word "Antenna" in the middle, and use a trailing "+" for "and upwards". A parser that
//      rejected any of those would be right by its own rules and useless at the only job it has.
//  ★★ THE VALUE IS A PORT NAME, matched case-insensitively against what the RADIO publishes, never
//     an index — an index would be this file and the hardware agreeing on an ordering, and that
//     pact survives exactly until a model with four sockets. An unknown name is dropped at apply
//     time by SdrplaySource, which knows the ports; nothing here can validate it and nothing here
//     pretends to.
//  ★ FIRST MATCH WINS, like valueAt: overlapping rules are the owner's own order, and "the lowest
//    antenna" is not a safer answer, just an arbitrary one.

struct AntennaRule {
    Range       band;
    std::string port;
    bool valid() const { return band.valid() && !port.empty(); }
};
using AntennaRules = std::vector<AntennaRule>;

/** "0-30MHz Antenna C, 30-150MHz A, 150MHz+ antenna B" — also "hf: A" and "all: B". */
inline AntennaRules parseAntennaList(const std::string& csv) {
    AntennaRules out;
    std::string cur;
    for (size_t i = 0; i <= csv.size(); ++i) {
        const char c = i < csv.size() ? csv[i] : ',';
        if (c != ',' && c != '\n' && c != ';') { cur += c; continue; }
        std::string e = detail::trim(cur);
        cur.clear();
        if (e.empty()) continue;

        std::string bandPart, portPart;
        const size_t colon = e.rfind(':');
        if (colon != std::string::npos) {
            bandPart = detail::trim(e.substr(0, colon));
            portPart = detail::trim(e.substr(colon + 1));
        } else {
            // ★ No colon: the RANGE is the first token, the aerial is everything after it — a port
            //   name may itself contain spaces ("Tuner 1 Hi-Z"), so the remainder is kept whole.
            const size_t sp = e.find_first_of(" \t");
            if (sp == std::string::npos) continue;          // a range with no aerial says nothing
            bandPart = detail::trim(e.substr(0, sp));
            portPart = detail::trim(e.substr(sp + 1));
            /* ★★ "0-30 MHz C" — a space before the unit. Without this the range parses as 0-30 Hz
             *  and the rule silently covers nothing, which is the worst possible outcome: the
             *  owner's list looks accepted and the aerial never moves. Fold a leading unit back. */
            std::string firstTok = portPart.substr(0, portPart.find_first_of(" \t"));
            std::string lowTok;
            for (char ch : firstTok) lowTok += (char)tolower((unsigned char)ch);
            if (lowTok == "mhz" || lowTok == "khz" || lowTok == "hz" || lowTok == "ghz") {
                bandPart += firstTok;
                const size_t sp2 = portPart.find_first_of(" \t");
                portPart = sp2 == std::string::npos ? std::string() : detail::trim(portPart.substr(sp2 + 1));
            }
        }
        // ★ "Antenna C" / "ant C" / "port C" — the noun is how a person writes it, not part of the name.
        for (const char* noun : { "antenna", "aerial", "ant", "port" }) {
            const size_t n = std::strlen(noun);
            if (portPart.size() > n) {
                std::string head;
                for (size_t k = 0; k < n; k++) head += (char)tolower((unsigned char)portPart[k]);
                if (head == noun && (portPart[n] == ' ' || portPart[n] == '\t' || portPart[n] == ':')) {
                    portPart = detail::trim(portPart.substr(n + 1));
                    break;
                }
            }
        }
        if (portPart.empty()) continue;

        AntennaRule a;
        /* ★★ "150MHz+" — AND UPWARDS, which an owner writes far more naturally than naming a top
         *  end they would have to look up. 1e12 is the same "everything above here" sentinel the
         *  "all" band uses, so no radio can out-range it. */
        if (!bandPart.empty() && bandPart.back() == '+') {
            const double lo = detail::parseHz(bandPart.substr(0, bandPart.size() - 1));
            if (lo < 0) continue;
            a.band.lo = lo; a.band.hi = 1e12;
        } else {
            a.band = parseEntry(bandPart);
        }
        a.port = portPart;
        if (a.valid()) out.push_back(a);
    }
    return out;
}

/** The aerial for a frequency, or "" when no rule covers it — FIRST match wins. */
inline std::string antennaAt(const AntennaRules& rules, double hz) {
    for (const auto& a : rules)
        if (hz >= a.band.lo && hz <= a.band.hi) return a.port;
    return std::string();
}

/** Sort and merge touching/overlapping ranges into a canonical set. */
inline Ranges normalise(Ranges in) {
    if (in.empty()) return in;
    std::sort(in.begin(), in.end(), [](const Range& a, const Range& b) { return a.lo < b.lo; });
    Ranges out;
    for (const auto& r : in) {
        if (!r.valid()) continue;
        if (!out.empty() && r.lo <= out.back().hi) out.back().hi = std::max(out.back().hi, r.hi);
        else out.push_back(r);
    }
    return out;
}

inline Ranges intersect(const Ranges& a, const Ranges& b) {
    Ranges out;
    for (const auto& x : a)
        for (const auto& y : b) {
            const double lo = std::max(x.lo, y.lo), hi = std::min(x.hi, y.hi);
            if (hi > lo) out.push_back({ lo, hi });
        }
    return normalise(out);
}

inline Ranges subtract(const Ranges& from, const Ranges& cut) {
    Ranges out = normalise(from);
    for (const auto& c : normalise(cut)) {
        Ranges next;
        for (const auto& r : out) {
            if (c.hi <= r.lo || c.lo >= r.hi) { next.push_back(r); continue; }  // no overlap
            if (c.lo > r.lo) next.push_back({ r.lo, c.lo });                    // left remainder
            if (c.hi < r.hi) next.push_back({ c.hi, r.hi });                    // right remainder
        }
        out = next;
    }
    return normalise(out);
}

/**
 * What listeners may tune, given the hardware's coverage and the owner's two lists.
 *
 * ★ An EMPTY allow list means "everything the hardware can reach" — see the header note. An allow
 *   list that ends up empty after intersection is a mistake the owner can see (the receiver has no
 *   tunable range at all), and is returned as such rather than silently ignored: quietly serving
 *   the whole band because their entry was wrong is the opposite of what they asked for.
 */
/** ★★★ WHAT A RADIO CAN HEAR AT ALL, by driver. A listener deciding whether a receiver is worth
 *      opening wants its COVERAGE — "500 kHz to 1.7 GHz" — not the one frequency it happens to be
 *      parked on. The directory only ever published the latter, so three very different radios
 *      looked interchangeable (Stuart, 2026-08-09).
 *  ★★ These are the same figures the sources enforce, kept here so the FRONT DOOR can answer for a
 *     radio owned by another process — it has the config but never the device.
 *  ★ The HF+'s gap is real hardware, not a limitation we invented: 31-60 MHz does not exist on it,
 *    and a listener who is not told will park there and conclude the receiver is broken. */
inline Ranges driverCoverage(const std::string& driver) {
    if (driver == "airspyhf") return { {500.0, 31.0e6}, {60.0e6, 260.0e6} };
    if (driver == "sdrplay")  return { {1000.0, 2.0e9} };
    if (driver == "rtl" || driver == "rtlsdr") return { {500.0e3, 1.766e9} };
    // ★ HackRF One: 1 MHz - 6 GHz. The bottom end is a REAL limit, not a rounding — it cannot
    //   hear medium or long wave at all without an upconverter, and a directory entry claiming
    //   it could would send listeners to silence. (Experimental driver; see hackrf_source.h.)
    if (driver == "hackrf")   return { {1.0e6, 6.0e9} };
    // ★ Airspy R2 / Mini: 24 - 1800 MHz (R820T2 tuner, no HF without an upconverter). Until
    //   2026-09-28 it reached here as "rtl" and claimed medium wave it cannot hear.
    if (driver == "airspy")   return { {24.0e6, 1.8e9} };
    // ★ V12 Ettus USRP B2xx: 50 MHz - 6 GHz — UHD 4.9.0.1's AD9361 range (ad9361_ctrl.hpp get_rf_freq_range). No HF,
    //   no FM-below-50 without an upconverter. A running radio publishes the range IT reports (radioCapsJson).
    if (driver == "usrp")     return { {50.0e6, 6.0e9} };
    // ★ V12 RX888 MkII (HF only, direct sampling): 0 - 32.4 MHz at the default 64.8 MS/s. The advanced 129.6 MS/s reaches
    //   64.8 MHz; a running radio publishes what it actually covers (its locked range — vsTunableRanges).
    if (driver == "rx888")    return { {1.0e3, 32.4e6} };
    // ★ An Icom (receive only): the IC-7300's receive range — the only model served so far (icom_models.h;
    //   every other Icom is refused at open). A running radio publishes its own model's ranges.
    if (driver == "icom")     return { {30.0e3, 74.8e6} };
    return {};                                   // unknown: say nothing rather than guess
}

inline Ranges permitted(const Ranges& hardware, const std::string& allowCsv,
                        const std::string& blockCsv) {
    const Ranges hw = normalise(hardware);
    const Ranges allow = parseList(allowCsv);
    const Ranges block = parseList(blockCsv);
    Ranges base = allow.empty() ? hw : intersect(hw, allow);
    return subtract(base, block);
}

/** Serialise as the client's `ranges` wire format: [[lo,hi],[lo,hi]] in Hz. */
inline std::string toJson(const Ranges& r) {
    std::string j = "[";
    for (size_t i = 0; i < r.size(); ++i) {
        char b[96];
        snprintf(b, sizeof b, "%s[%lld,%lld]", i ? "," : "",
                 (long long)(r[i].lo + 0.5), (long long)(r[i].hi + 0.5));
        j += b;
    }
    return j + "]";
}

/** ★★★ NAME THE BANDS A LISTENER IS ACTUALLY ALLOWED INTO, rather than reciting the hardware's
 *  reach. A card reading "1 kHz – 31 MHz, 60 MHz – 260 MHz · RESTRICTIONS IN PLACE" describes a
 *  receiver nobody can use as advertised; "AM (medium wave) broadcast, FM broadcast" describes the
 *  one that is actually there (Stuart, 2026-08-20).
 *
 *  ★★ A range is named when it MATCHES a band in the plan closely enough to be that band — within
 *     `tol` at each edge, so an owner who typed 87.5–108.0 and one who typed the band id `fm` get
 *     the same words. An owner's arbitrary slice has no name and keeps its numbers, which is the
 *     honest answer: inventing "part of FM broadcast" would be worse than the figures.
 *  ★ Region-aware, because the plan is: medium wave stops at 1606.5 kHz in Region 1 and 1705 in
 *    Region 2, and the label follows whichever this server is in. */
inline std::string bandLabel(const Range& r, int region, double tol = 50000.0) {
    for (const auto& b : namedBands(region))
        if (std::fabs(r.lo - b.lo) <= tol && std::fabs(r.hi - b.hi) <= tol) return b.label;
    return std::string();
}

/** Labels for a permitted set, as a JSON array. Unnamed ranges are omitted — the caller still has
 *  the numbers, and a half-named list ("FM broadcast, 4.1–4.9 MHz") is for the caller to compose. */
inline std::string labelsJson(const Ranges& rs, int region) {
    std::string j = "[";
    bool first = true;
    for (const auto& r : rs) {
        const std::string l = bandLabel(r, region);
        if (l.empty()) continue;
        if (!first) j += ',';
        first = false;
        j += '"';
        for (char c : l) { if (c == '"' || c == '\\') j += '\\'; j += c; }
        j += '"';
    }
    return j + "]";
}

/** True when `hz` falls inside the permitted set (empty set = nothing is permitted). */
inline bool allows(const Ranges& r, double hz) {
    for (const auto& x : r) if (hz >= x.lo && hz <= x.hi) return true;
    return false;
}

/**
 * Nearest permitted frequency to `hz`, preferring the direction of travel.
 * ★ The SERVER's job is to land somewhere legal, not to be clever: the CLIENT does the
 *   bounce-then-jump that makes tuning feel right (clampTune). This exists so a hand-rolled client
 *   cannot simply ask for a blocked frequency and be given it.
 */
inline double clamp(const Ranges& r, double hz) {
    if (r.empty()) return hz;
    if (allows(r, hz)) return hz;
    double best = r[0].lo, bestD = 1e18;
    for (const auto& x : r) {
        for (const double edge : { x.lo, x.hi }) {
            const double d = std::abs(edge - hz);
            if (d < bestD) { bestD = d; best = edge; }
        }
    }
    return best;
}

}  // namespace vibebands
