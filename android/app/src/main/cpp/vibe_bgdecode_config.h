// vibe_bgdecode_config.h — BACKGROUND DECODING's settings: the profiles, what the save refuses, which profile runs when.
// Split from vibe_bgdecode.h so the daemon's save path (vibeserver/main.cpp) can validate without pulling in the DSP and
// the decoders. See vibe_bgdecode.h for the design.
#pragma once
#include "vibe_antswitch.h"      // ★ the strict little JSON reader — reused, not re-written
#include "vibe_gallery.h"        // jsonEsc
#include "vibe_ism_bands.h"      // ★ an ISM profile names one of these bands
#include "vibe_wefax_stations.h" // ★ a "WEFAX stations" VFO ticks frequencies from this list

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace vibe {
namespace bg {

// ── Config ──────────────────────────────────────────────────────────────────────────────────────────────────────
struct Vfo {
    double      hz = 0;            ///< the DIAL (carrier) — what a listener would type
    std::string mode = "usb";      ///< "usb" | "lsb"
    std::string dec = "navtex";    ///< see kDecoders
    /** ★★ V12 2026-11-22 — a "WEFAX stations" VFO (dec "wefax-stations"): the stations' frequencies the owner ticked
     *  (centre Hz, vibe_wefax_stations.h). Its `hz` means nothing (0); every ticked frequency inside the capture runs a
     *  WEFAX decoder of its own, all in the VFO's ONE decoder slot. Stored as "fax":[4610000,7880000]; absent otherwise. */
    std::vector<double> fax;
    /** ★★★ b101-bg-in-range (Stuart 12-02: "untick all HFDL or all DSC with a single click") — a BAND VFO's modes the owner
     *  switched off (registry names: "WSPR", "JS8", "CW" …). Only DECODE EVERYTHING IN RANGE (vibe_bg_everything.h build)
     *  writes it: the band's other modes run, these do not (BgRunner's bandOverride says -1 for them). Stored as
     *  "off":["WSPR"]; absent on every other row. */
    std::vector<std::string> off;
};
/** ★ At most this many frequencies on one "WEFAX stations" VFO: each is a demodulator and a WEFAX decoder (bounded: a
 *  chart in progress is ≤ 5.4 MB in its gallery copy), so 8 is ≤ ~50 MB in the worst case of eight charts at once. */
constexpr size_t kMaxFaxFreqs = 8;
/** ★★★ rx888-everything (TEST BUILD, Stuart 2026-11-30) — at most this many HFDL frequencies on one "HFDL stations" VFO
 *  (dec "hfdl-stations"): each is a USB demodulator + the listener's HFDL decoder (vibe_hfdl_run.h, ~3 % of a Pi 2 core),
 *  all in the VFO's ONE decoder slot. Only DECODE EVERYTHING (vibe_bg_everything.h) makes such a VFO — one per HF
 *  aeronautical band, so the ~100 ground-station frequencies spread over a dozen slots and their own threads. */
constexpr size_t kMaxHfdlFreqs = 24;
struct Profile {
    double centreHz = 500000;
    int    fromMin = 0, toMin = 0; ///< UTC minutes of the day; equal = all day
    std::vector<Vfo> vfos;
    /** ★★ V12 2026-10-25 — AN ISM PROFILE (Stuart: ISM "selectable as a decoder in a background-decoding profile"). ISM
     *  is a WHOLE-CAPTURE decoder: every sensor in a sub-band at once, with the radio centred for the band
     *  (local_sdr_shim.cpp ismHwCentre) — so such a profile picks a BAND ("315" / "433" / "868" / "915",
     *  vibe_ism_bands.h) instead of an RF centre and VFOs, and runs the listener's own ISM mode with nobody here.
     *  Empty = an ordinary profile. Stored as "ism":"433"; its "centre" and "vfos" are ignored. */
    std::string ism;
    /* ★ V12 2026-10-27 — there is no whole-radio NDB profile any more (Stuart chose the VFO list: the NDB skimmer is a VFO
     *  decoder, "ndb-skim", running beside NAVTEX and FT8 on the same capture). An older saved "ndb":true profile is
     *  CONVERTED on parse into a VFO profile with that one entry, centred on the band (kNdbLegacyCentreHz) — see parse(). */
    /** ★★ V12 2026-11-02 — AN AIS PROFILE (Stuart: "one set for Navtex and another for AIS … all ships and forecasts etc on
     *  one map"). AIS is a whole-radio mode on 162.000 MHz (both channels at once, vibe_ais.h): such a profile has no RF
     *  centre or VFOs; with nobody here it enters the listener's own AIS mode, and the ships go to the gallery's ship
     *  store (vibe_ais_store.h) and the day's AIS log, labelled background. Stored as "ais":true. */
    bool ais = false;
    bool allDay() const { return fromMin == toMin; }
    bool isIsm() const { return !ism.empty(); }
    bool isAis() const { return ais && ism.empty(); }
    bool isWhole() const { return isIsm() || isAis(); }   ///< a whole-radio mode (ISM, AIS), not VFOs
};
/** ★★ V12 beta90 UNATTENDED SATELLITE PASSES (Stuart 2026-11-21, docs/v12/SATELLITE-BEST.md "Decided 3"): its OWN switch,
 *  beside Background Decoding and carried in the same JSON (so every save path carries it). The owner picks the downlinks
 *  (by catalogue number + the downlink's label — an index would shift when the catalogue grows); when one rises above
 *  `minEl` with nobody here, the current background decode PAUSES, the pass is picked (tune + Doppler + its decoder, into
 *  the gallery) and at LOS exactly the paused decode RESUMES. A listener arriving takes the radio, as ever. */
struct SatPassBird { long long norad = 0; std::string label; };
/* ★★★ beta94 THE TWO GROUPS + THEIR PRIORITY (Stuart 11-25: "for satellite passes group meteor and orbcomm then allow the
 *  user to choose a priority. so meteor first for images and orbcomm 2nd for antenna plotting"):
 *   · meteor — EVERY Meteor-M LRPT downlink in the catalogue (the owner no longer ticks each bird; a bird ticked in
 *     `birds` before beta94 still counts — the pages turn such ticks into this switch).
 *   · orbcomm — ORBCOMM SKY-PLOT MONITORING whenever an ORBCOMM bird is above the horizon (the light watcher,
 *     vibe_orbcomm_sky.h: positions + SNR into skyplot.json, no packets).
 *   · orbcommFirst — the priority, which matters ONLY where one capture cannot hold both (vibe_sat_pass_sched.h — an
 *     Airspy HF+); everywhere else both run together. Default Meteor first.
 *  Absent in the JSON = false (every setting before beta94 reads back exactly as it was). */
struct SatPasses {
    bool on = false;
    int minEl = 20;                       ///< degrees; a pass that peaks lower is not taken
    std::vector<SatPassBird> birds;       ///< ≤ kMaxSatPassBirds — the other downlinks (ISS SSTV, APRS, FUNcube …)
    bool meteor = false;                  ///< ★ beta94 every Meteor LRPT pass
    bool orbcomm = false;                 ///< ★ beta94 ORBCOMM sky-plot monitoring
    bool orbcommFirst = false;            ///< ★ beta94 the priority where both cannot run together
    /** ★★★ beta97 THE SATELLITE DIGITAL-MODE SKIMMER (decoders/sat_skim.h, docs/v12/SAT-SKIM.md):
     *   · skim — a ticked LINEAR TRANSPONDER's pass is taken unattended too, and its FT8 / FT4 skimmed over the whole
     *     passband (spots tagged via the bird and the pass, held back from PSK Reporter) — not only on a SATELLITES radio;
     *   · skimMode — the skimmer's speed for listeners and passes alike: "auto" (the benchmark decides live or catch-up),
     *     "live", "catchup";
     *   · skimIq — keep the Doppler-corrected IQ of each skimmed pass in the gallery (bounded). Off by default.
     *  Absent in the JSON = off / "auto" (an older setting reads back byte for byte). */
    bool skim = false;
    std::string skimMode = "auto";
    bool skimIq = false;
    bool anyPicked() const { return meteor || orbcomm || !birds.empty(); }
    bool any() const { return on && anyPicked(); }
};
constexpr size_t kMaxSatPassBirds = 8;
/** ★★★ b101-bg-in-range THE GROUPS of Decode everything in range — the planner's families, in its order (= the runner's
 *  priority). "band" is the b101 family that meant every band-skimmer mode at once; it is still read (and means all the
 *  band modes) so a setting saved by the RX888 onboarding build reads back the same. */
inline const std::vector<std::string>& familyIds() {
    static const std::vector<std::string> v = { "dsc", "navtex", "ft8", "ft4", "wspr", "fst4", "js8", "ft2", "jtty", "psk",
                                                "q65", "msk144", "cw", "rttyham", "hfdl", "wefax", "rtty", "ndb", "sstv", "aprs" };
    return v;
}
inline bool isFamilyId(const std::string& id) {
    if (id == "band") return true;
    const auto& f = familyIds(); return std::find(f.begin(), f.end(), id) != f.end();
}
struct Config {
    SatPasses sat;                 ///< ★ V12 beta90 — independent of `on` below
    bool on = false;
    int  waitSec = 300;            ///< after the last listener leaves (the owner's, default 5 minutes)
    /** ★★ "Keep decoding stations still in range while listeners are on" (Stuart, 2026-10-22, default ON): when a listener
     *  arrives the radio goes back to its own dial as ever, and every VFO still inside the window it now captures keeps
     *  decoding — the radio is never moved for them. Off: background decoding stops entirely while anyone is here. */
    bool keepInRange = true;
    std::vector<Profile> profiles;
    /** ★★★ rx888-everything (TEST BUILD, Stuart 2026-11-30: "a single button to enable everything"): DECODE EVERYTHING.
     *  On a radio wide enough (vibe_bg_everything.h offered()), the server generates the whole HF plan and runs IT instead
     *  of `profiles` — which are kept exactly as the owner left them and run again the moment this is off. Stored as
     *  "everything":true inside the same setting (every save path carries it); absent = off. */
    bool everything = false;
    /** ★★★ b101 (Stuart 12-02: "make the background decoding profiles better suited for a wideband SDR") DECODE BY FAMILY:
     *  the owner picks WHAT to decode — families ("dsc" "navtex" "band" "hfdl" "wefax" "rtty" "ndb" "sstv") minus single
     *  stations/bands switched off (`skip`, vibe_bg_everything.h Item keys) — and the server works out the VFOs itself
     *  (vibe_bg_everything.h build). Like `everything` it runs INSTEAD of `profiles`, which are kept. `centre`: the RF
     *  centre for an UNLOCKED radio (Hz; the radio is tuned there while nobody listens) — a locked radio uses its own
     *  window and ignores it. All absent = off: every older setting reads back unchanged. */
    std::vector<std::string> families;
    std::vector<std::string> skip;
    double famCentreHz = 0;
    /** ★★★ b101-bg-in-range (Stuart 12-02) DECODE EVERYTHING IN RANGE, on every radio. Its groups' "Enable all" boxes are
     *  the members' own ticks (`skip`); a whole group unticked is stored as ONE key, "<family>:*" (e.g. "hfdl:*"), so 105
     *  HFDL frequencies off is one entry, not 105.
     *   · famRateHz — an UNLOCKED radio's sample rate while background decoding has it (the span the plan is made for).
     *     0 = the radio's own rate. Ignored on a locked range (its span is the lock's), where the hardware rate is locked,
     *     and on an Airspy HF+ (a rate change there is refused — see the shim's lockedRate note).
     *   · lockedWait — a LOCKED radio's answer to "run them while people are listening, or wait until listeners leave and use
     *     their slots?": true = wait. Absent = run alongside (what every locked radio did before).
     *  All absent = off: every older setting reads back unchanged. */
    double famRateHz = 0;
    bool lockedWait = false;
    /** ★★★ b101-bg-in-range THE MASTER SWITCH (Stuart 12-02): `on` ("Background Decoding" at the top of the card) now governs
     *  Decode everything in range too — b101 ran it with the switch off, a bug. A setting saved by the new flow says so
     *  ("master":true beside everything / families); one from b101 that chose everything or families with the switch off
     *  is read as ON (`migratedOn`, logged), so an existing set-up does not silently stop. */
    bool migratedOn = false;
};

/** ★★★ b101-bg-in-range Does Decode everything in range (or a b101 family pick) run? Only under the master switch. The shim's
 *  bgEffectiveCfg asks exactly this; nothing of the plan is built, tuned or started otherwise. */
inline bool planRuns(const Config& c) { return c.on && (c.everything || !c.families.empty()); }

constexpr size_t kMaxProfiles = 4;
constexpr size_t kMaxVfos = 16;   // ★ a sensible ceiling; a SINGLE-radio server is capped lower, at its decoder slots

/** ★ What a background VFO may decode, which demodulators it works on, and what it is told. `toneHz` is where the
 *  signal sits in the AUDIO (USB: RF = dial + tone; LSB: RF = dial − tone): NAVTEX on 518 kHz is dial 517.5 USB or
 *  518.5 LSB; a WEFAX carrier is the dial + 1.9 kHz; SSTV and FT8 frequencies are quoted as the dial itself (tone 0).
 *  `inverted` is the preset's polarity on USB — LSB mirrors the audio, so the decoder is told the OPPOSITE there
 *  (★★ NickB, 2026-10-22: LSB to dodge local interference; the mark/space swap is ours to make).
 *  ★ `modes` lists only what works. The rule is whether the PROTOCOL cares which sideband the receiver demodulates:
 *    · SSTV on USB, LSB and NFM (★★ beta98, Stuart 11-28: 7171 kHz is 40 m's SSTV calling frequency and it is LSB) —
 *      plain audio tones (1100–2300 Hz) sent on whichever sideband the station chose; an LSB VFO demodulates an LSB
 *      transmission the right way round, so the decoder hears the same audio as USB on a USB one. NFM is the ISS on 145.800.
 *    · NAVTEX / RTTY / DSC / SITOR-A / HF APRS on both: the decoders are told the sense (or find it themselves).
 *    · WEFAX: USB only — the stations send on the USB convention, and LSB mirrors the 1500–2300 Hz grey scale into a
 *      negative chart the decoder cannot be told to invert.
 *    · FT8 / FT4 (and the Band skimmer's WSPR / JS8 …): USB only — the whole world transmits them on USB and the tones'
 *      order IS the data; LSB reverses it.
 *    · The skimmers (CW / PSK / RTTY / NDB / Band / WEFAX stations): fed the radio's IQ, no demodulator — "usb" is a
 *      placeholder for the row's demodulator, which the page greys out.
 *    On an LSB row the page and the app list the USB-only ones greyed, "USB only" — never silently missing.
 *  ★ `ext` "" = the FT8/FT4 spotter (DecoderHost::startSpots), kept as a run's SUMMARY, not as spots. */
struct DecoderDef { const char* id; const char* label; const char* ext; const char* kind; const char* modes;
                    double toneHz; double shift; double baud; bool inverted; bool autoRtty;
                    /** ★ V12 2026-10-25: a CW SKIMMER's segment, Hz (0 = an ordinary audio decoder). Its VFO frequency is
                     *  the segment's CENTRE, and it is fed the channel's IQ, not a demodulator's audio. */
                    double widthHz; };
inline const std::vector<DecoderDef>& decoders() {
    static const std::vector<DecoderDef> d = {
        { "navtex",       "NAVTEX",                      "navtex", "navtex", "usb,lsb", 500,  170, 100,   false, false, 0 },
        { "rtty",         "RTTY (auto)",                 "fsk",    "rtty",   "usb,lsb", 1000, 170, 45.45, false, true,  0 },
        { "rtty-ham",     "RTTY 45.45 Bd 170 Hz",        "fsk",    "rtty",   "usb,lsb", 1000, 170, 45.45, false, false, 0 },
        { "rtty-weather", "RTTY 50 Bd 450 Hz (weather)", "fsk",    "rtty",   "usb,lsb", 1000, 450, 50,    true,  false, 0 },
        { "wefax",        "WEFAX (120 LPM)",             "wefax",  "wefax",  "usb",     1900, 0,   0,     false, false, 0 },
        { "sstv",         "SSTV",                        "sstv",   "sstv",   "usb,lsb,nfm", 0,    0,   0,     false, false, 0 },
        { "ft8",          "FT8 / FT4 (summary)",         "",       "ft8",    "usb",     0,    0,   0,     false, false, 0 },
        // ★★ CW SKIMMERS (Stuart, 2026-10-25: "CW skimming … lightweight") — one FFT over the segment, a decoder per signal
        //    found; kept as a SUMMARY of the spots, as FT8 is. The VFO is the segment's centre (e.g. 7.020 MHz for
        //    7.008–7.032 at 24 kHz). "usb" only because a VFO row has a demodulator — none runs for a skimmer.
        { "cw-skim-24",   "CW skimmer, 24 kHz (summary)", "cwskim", "cw",    "usb",     0,    0,   0,     false, false, 24000 },
        { "cw-skim-48",   "CW skimmer, 48 kHz (summary)", "cwskim", "cw",    "usb",     0,    0,   0,     false, false, 48000 },
        { "cw-skim-96",   "CW skimmer, 96 kHz (summary)", "cwskim", "cw",    "usb",     0,    0,   0,     false, false, 96000 },
        // ★★ PSK SKIMMERS (V12 2026-10-26) — the same shape: the VFO is the segment's centre (e.g. 14.0715 MHz for
        //    14.0655–14.0775 at 12 kHz — the PSK segment and its neighbours), a summary of the spots.
        { "psk-skim-6",   "PSK skimmer, 6 kHz (summary)",  "pskskim", "psk", "usb",     0,    0,   0,     false, false, 6000 },
        { "psk-skim-12",  "PSK skimmer, 12 kHz (summary)", "pskskim", "psk", "usb",     0,    0,   0,     false, false, 12000 },
        // ★★ V12 beta90 RTTY SKIMMERS (Stuart 2026-11-21: per band, as CW's) — the listener's RTTY skimmer ("rttyskim",
        //    vibe_rtty_skim_run.h: every RTTY signal in the window, each with its own settings) at the widths its VIEW
        //    offers a listener (24 / 48 / 96 kHz; the host takes 12–96). The VFO is the window's centre, placed by band
        //    (vibe_skim_bands.h: the band's digimode segment's bottom + width / 2 — 40 m R1 at 48 kHz = 7064).
        { "rtty-skim-24", "RTTY skimmer, 24 kHz (summary)", "rttyskim", "rttyskim", "usb", 0,  0,   0,     false, false, 24000 },
        { "rtty-skim-48", "RTTY skimmer, 48 kHz (summary)", "rttyskim", "rttyskim", "usb", 0,  0,   0,     false, false, 48000 },
        { "rtty-skim-96", "RTTY skimmer, 96 kHz (summary)", "rttyskim", "rttyskim", "usb", 0,  0,   0,     false, false, 96000 },
        // ★★ V12 APRS (docs/v12/AIS-APRS.md): 1200 Bd on an NFM VFO (the region's channel), or HF 300 Bd on USB/LSB —
        //    kept as the day's packets + a station card. NRZI does not care which way round the tones are, so LSB is fine.
        { "aprs",         "APRS (1200 Bd, VHF)",          "aprs",   "aprs",  "nfm",     0,    0,   1200,  false, false, 0 },
        { "aprs-hf",      "APRS HF (300 Bd)",             "aprs",   "aprs",  "usb,lsb", 0,    0,   300,   false, false, 0 },
        // ★★ DSC (V12, 2026-10-26): MF/HF on SSB, the tones 1.7 kHz from the dial (2185.8 USB for 2187.5), either sense
        //    found by the decoder; VHF channel 70 on NFM. Kept as the day's log + an item per distress/urgency call.
        { "dsc",          "DSC (MF/HF)",                  "dsc",    "dsc",   "usb,lsb", 1700, 170, 100,   false, false, 0 },
        { "dsc-vhf",      "DSC (VHF channel 70)",         "dsc",    "dsc",   "nfm",     0,    0,   1200,  false, false, 0 },
        // ★★ V12 2026-10-29: SITOR-A (AMTOR mode A, ARQ) — both stations of a link, the tones 1 kHz from the dial as for
        //    RTTY; either sense is found by the decoder. Kept as an RTTY-style run of text.
        { "sitora",       "SITOR-A (ARQ)",                "sitora", "sitora", "usb,lsb", 1000, 170, 100,  false, false, 0 },
        // ★★ beta98 HFDL (Stuart 11-28: "the background VFO decoder list has NO HFDL") — the listener's own decoder
        //    (vibe_hfdl_run.h, ext "hfdl", ~3 % of a Pi 2 core) on a USB VFO at the PUBLISHED HFDL frequency (the dial; the
        //    carrier is 1440 Hz above it, which the decoder mixes down itself — tone 0). Every message goes into the radio's
        //    aircraft table, exactly as a listener's: the HFDL map and /addon/hfdl/*, the server-wide message log
        //    (/vibeserver/avmsgs.json; bodies on its own owner-only rule) and the community map's HFDL layer. Never a
        //    message body anywhere else, and nothing in the gallery (a listener's HFDL keeps none either). USB only: the
        //    burst is 8-PSK on the USB convention, and LSB mirrors its constellation. ONE frequency a VFO; several
        //    ground-station frequencies = several VFOs, each its own decoder slot (one HfdlRun per audio channel).
        { "hfdl",         "HFDL",                         "hfdl",   "hfdl",  "usb",     0,    0,   0,     false, false, 0 },
        // ★★ V12 2026-10-27 — DIGITAL SPOTS: BAND (Stuart: "Also full band digital modes too"). Every digital mode on the
        //    band the VFO's frequency is in — FT8, FT4, WSPR, JS8, FT2, JTTY, PSK on their own dials, the listener's own
        //    Band mode (decoders/digi_spotter.h) with its CPU governor — kept as ONE summary for the band, as FT8's is.
        //    The frequency only NAMES the band (7074 = 40 m): the slice is cut where the band's modes are (bandSpan).
        //    "usb" only because a VFO row has a demodulator — none runs (it is fed IQ, as a skimmer is).
        { "spots-band",   "Band skimmer (summary)", "",      "ft8",   "usb",     0,    0,   0,     false, false, 0 },
        // ★★ V12 2026-10-27 — THE NDB SKIMMER (Stuart: NDB "must just run beside them" — the Lenovo's RSP at 1200 kHz,
        //    3 MS/s, with NAVTEX 489.5 + 517.5 and 160 m FT8). Every beacon in as much of the LF beacon band (190–535 kHz)
        //    as the profile's capture holds: the listener's own NDB skimmer on ONE IQ slice of the runner's channeliser,
        //    into the same gallery cards a listener's NDB mode writes (the day's heard log and map, last 10 min, hourly).
        //    ★ ITS FREQUENCY MEANS NOTHING — the decoder sets it (ndbSegment): the setup page greys the box out and the row
        //      stores hz 0. "usb" only because a VFO row has a demodulator — none runs (it is fed IQ).
        { "ndb-skim",     "NDB skimmer (summary)",        "",       "ndb",   "usb",     0,    0,   0,     false, false, 0 },
        // ★★ V12 2026-11-22 — WEFAX STATIONS (Stuart: "i'd also like the other wefax frequencies covered"): the owner ticks
        //    stations' frequencies (vibe_wefax_stations.h, the NWS worldwide schedule) and every ticked one inside the
        //    capture runs its own WEFAX demodulator and decoder — all in ONE decoder slot, each chart its own gallery item
        //    named by station and frequency. Its row's frequency means nothing (hz 0); the dial of each is 1.9 kHz below.
        { "wefax-stations", "WEFAX stations (several in one slot)", "wefax", "wefax", "usb", 1900, 0, 0,  false, false, 0 },
        // ★★★ rx888-everything (TEST BUILD) — HFDL STATIONS: an HFDL decoder on each listed ground-station frequency (the
        //    USB dial, Vfo::fax) inside the capture, all in ONE decoder slot — the "WEFAX stations" shape. Made only by
        //    DECODE EVERYTHING (vibe_bg_everything.h); the Setup page never offers it and the save refuses it.
        { "hfdl-stations", "HFDL ground stations (several in one slot)", "hfdl", "hfdl", "usb", 0, 0, 0,  false, false, 0 },
    };
    return d;
}
inline const DecoderDef* decoderDef(const std::string& id) {
    for (const auto& d : decoders()) if (id == d.id) return &d;
    return nullptr;
}
/** The demodulators a background VFO offers — only those some decoder works on (AGENTS.md: no control whose every use
 *  is a no-op). */
inline bool demodOk(const std::string& m) { return m == "usb" || m == "lsb" || m == "nfm"; }
inline bool decoderFitsDemod(const std::string& dec, const std::string& mode) {
    const DecoderDef* d = decoderDef(dec);
    if (!d || !demodOk(mode)) return false;
    const std::string ms = std::string(",") + d->modes + ",";
    return ms.find("," + mode + ",") != std::string::npos;
}
/** The demodulator's passband for a background channel: SSB 2.7 kHz (FT8 3 kHz — its sub-band is 200-3000 Hz),
 *  NFM 12.5 kHz. */
inline double passbandHz(const Vfo& v) {
    const DecoderDef* d = decoderDef(v.dec);
    if (d && d->widthHz > 0) return d->widthHz;     // ★ a skimmer's whole segment
    // ★ beta98 HFDL: the burst is the carrier (dial + 1440 Hz) ± 1.2 kHz, so 240–2640 Hz of audio — 3 kHz, as FT8's
    return v.mode == "nfm" ? 12500.0 : (v.dec == "ft8" || v.dec == "hfdl" || v.dec == "hfdl-stations") ? 3000.0 : 2700.0;
}
/** ★ A skimmer VFO — CW, PSK or (V12 beta90) RTTY: fed IQ, no demodulator. */
inline bool isSkimmer(const Vfo& v) { const DecoderDef* d = decoderDef(v.dec); return d && d->widthHz > 0; }
/** ★★ V12 beta90 — which skimmer a VFO is, by its decoder (vibe_skim_bands.h Kind: "cw" / "rtty" / "psk"), or "" for
 *  any other decoder. The band picker and its segments are chosen by this. */
inline std::string skimKindOf(const std::string& dec) {
    const DecoderDef* d = decoderDef(dec);
    if (!d || !(d->widthHz > 0)) return "";
    const std::string e = d->ext;
    return e == "cwskim" ? "cw" : e == "rttyskim" ? "rtty" : e == "pskskim" ? "psk" : "";
}
/** ★ A Band digital-spots VFO (V12 2026-10-27): fed the band's IQ slices, no demodulator. */
inline bool isBandSpots(const Vfo& v) { return v.dec == "spots-band"; }
/** ★ An NDB skimmer VFO (V12 2026-10-27): fed one IQ slice over the NDB band, no demodulator, its frequency ignored. */
inline bool isNdbSkim(const Vfo& v) { return v.dec == "ndb-skim"; }
/** ★★ A "WEFAX stations" VFO (V12 2026-11-22): a WEFAX decoder per ticked frequency (Vfo::fax), one slot, hz ignored. */
inline bool isFaxStations(const Vfo& v) { return v.dec == "wefax-stations"; }
/** ★★★ rx888-everything: an "HFDL stations" VFO — an HFDL decoder per listed dial (Vfo::fax), one slot, hz ignored. */
inline bool isHfdlStations(const Vfo& v) { return v.dec == "hfdl-stations"; }
/** ★ Either several-frequencies-in-one-slot VFO (WEFAX stations, HFDL stations): the runner's FaxSub channels. */
inline bool isMultiStations(const Vfo& v) { return isFaxStations(v) || isHfdlStations(v); }
/** ★★ THE NDB BAND, as the listener's NDB mode has it (vibe_ndb_service.h kBandLoHz / kBandHiHz / kMinSpanHz — the runner
 *  static_asserts they agree; this header is read by the daemon's save path without the decoder). */
constexpr double kNdbBandLoHz = 190e3, kNdbBandHiHz = 535e3, kNdbMinSpanHz = 100e3;
/** ★ Where an older whole-radio NDB profile's capture is put when it is converted to a VFO profile: the band's middle,
 *  a quarter-kHz off the 0.5 kHz raster so the DC remnant lands between beacons (vibendb::plan's rule). */
constexpr double kNdbLegacyCentreHz = 362750;

/** ★★ WHERE A BAND VFO'S SLICE GOES — the registered modes' span of the band `hz` is in (digi::spanOf: its RF edges and
 *  centre — the main slice's; the extra slices are the host's to cut where the capture holds them). The registry of
 *  modes lives with the decoders (decoders/digi_modes.cpp), and this header is read by the daemon's save path without
 *  them — so the span comes through this hook, installed by vibe_bgdecode.h wherever the decoders are linked (the
 *  server, the tests that run the runner). Unset (a test of the config alone): a band VFO is checked by its frequency
 *  only. Returns false when `hz` is on no band a registered mode uses. */
struct BandSpan { double loHz = 0, hiHz = 0, centreHz = 0; std::string name; };
inline std::function<bool(double hz, BandSpan& out)>& bandSpanHook() { static std::function<bool(double, BandSpan&)> f; return f; }
inline bool bandSpan(double hz, BandSpan& out) { auto& f = bandSpanHook(); return f && f(hz, out); }

/** The signal frequency a VFO is listening for (NAVTEX at 517.5 USB → 518.0). */
inline double signalHz(const Vfo& v) {
    const DecoderDef* d = decoderDef(v.dec);
    const double tone = d && v.mode != "nfm" ? d->toneHz : 0;
    return v.mode == "lsb" ? v.hz - tone : v.hz + tone;
}

/** What DecoderHost::start is given for this VFO — the same shapes the web client's decParams() sends. */
inline std::string attachMsg(const Vfo& v) {
    const DecoderDef* d = decoderDef(v.dec);
    if (!d) return "{}";
    const std::string id = d->id;
    const bool inv = d->inverted != (v.mode == "lsb");      // ★ LSB mirrors the tones — tell the decoder
    char b[320];
    if (id == "navtex")
        std::snprintf(b, sizeof b, "{\"center_frequency\":%.0f,\"shift\":%.0f,\"baud_rate\":%.0f,\"inverted\":%s}",
                      d->toneHz, d->shift, d->baud, inv ? "true" : "false");
    // ★ WEFAX unattended: wait for the START TONE and end on the STOP TONE, so every chart is one item with its
    //   phasing and header bar — never a run-on strip (the UberSDR lesson, docs/v12/DECODERS-GALLERY.md).
    else if (id == "wefax" || id == "wefax-stations")
        std::snprintf(b, sizeof b, "{\"lpm\":120,\"image_width\":1809,\"carrier\":%.0f,\"deviation\":400,"
                      "\"auto_start\":true,\"auto_stop\":true}", d->toneHz);
    else if (id == "sstv" || id == "ft8" || id == "hfdl" || id == "hfdl-stations") std::snprintf(b, sizeof b, "{}");
    else if (id == "aprs" || id == "aprs-hf") std::snprintf(b, sizeof b, "{\"baud_rate\":%.0f}", d->baud);
    else if (id == "dsc") std::snprintf(b, sizeof b, "{\"band\":\"hf\",\"center_frequency\":%.0f}", d->toneHz);
    else if (id == "dsc-vhf") std::snprintf(b, sizeof b, "{\"band\":\"vhf\"}");
    else if (id == "sitora") std::snprintf(b, sizeof b, "{\"center_frequency\":%.0f}", d->toneHz);
    else if (d->widthHz > 0) std::snprintf(b, sizeof b, "{\"width\":%.0f}", d->widthHz);
    else
        std::snprintf(b, sizeof b, "{\"center_frequency\":%.0f,\"shift\":%.0f,\"baud_rate\":%.2f,\"encoding\":\"ITA2\","
                      "\"framing\":\"5N1.5\",\"inverted\":%s%s}",
                      d->toneHz, d->shift, d->baud, inv ? "true" : "false", d->autoRtty ? ",\"auto\":true" : "");
    return b;
}

inline int parseHhMm(const std::string& s) {
    int h = -1, m = -1;
    if (std::sscanf(s.c_str(), "%d:%d", &h, &m) != 2 || h < 0 || h > 24 || m < 0 || m > 59) return -1;
    const int v = h * 60 + m;
    return v == 1440 ? 0 : (v > 1440 ? -1 : v);
}
inline std::string hhmm(int min) { char b[8]; std::snprintf(b, sizeof b, "%02d:%02d", (min / 60) % 24, min % 60); return b; }

/** Parse the stored JSON. Missing or empty = off, which is every radio before this existed. */
inline bool parse(const std::string& json, Config& out, std::string& err) {
    out = Config{};
    if (json.find_first_not_of(" \t\r\n") == std::string::npos) return true;
    antswitch::Json j;
    if (!antswitch::Parser(json).parse(j) || j.kind != antswitch::Json::Obj) { err = "background decoding: not valid JSON"; return false; }
    if (const auto* v = j.get("on")) out.on = v->kind == antswitch::Json::Bool && v->b;
    if (const auto* v = j.get("waitMin")) if (v->kind == antswitch::Json::Num) out.waitSec = (int)std::lround(v->n * 60.0);
    if (const auto* v = j.get("keepInRange")) if (v->kind == antswitch::Json::Bool) out.keepInRange = v->b;
    if (const auto* v = j.get("everything")) out.everything = v->kind == antswitch::Json::Bool && v->b;   // ★★★ rx888-everything
    bool master = false;
    if (const auto* v = j.get("master")) master = v->kind == antswitch::Json::Bool && v->b;   // ★★★ b101-bg-in-range
    {   // ★★★ b101 decode by family (bounded: 16 families, 400 skips, 32 characters a key)
        auto famList = [&](const char* key, std::vector<std::string>& to) {
            if (const auto* a = j.get(key); a && a->kind == antswitch::Json::Arr)
                for (const auto& f : a->a) {
                    if (f.kind != antswitch::Json::Str || to.size() >= 32) continue;
                    if (isFamilyId(f.s) && std::find(to.begin(), to.end(), f.s) == to.end()) to.push_back(f.s);
                }
        };
        famList("families", out.families);
        if (const auto* v = j.get("famRate")) if (v->kind == antswitch::Json::Num && v->n > 0 && v->n < 200e6) out.famRateHz = v->n;
        if (const auto* v = j.get("lockedWait")) out.lockedWait = v->kind == antswitch::Json::Bool && v->b;
        if (const auto* a = j.get("skip"); a && a->kind == antswitch::Json::Arr)
            for (const auto& f : a->a)
                if (f.kind == antswitch::Json::Str && !f.s.empty() && f.s.size() <= 32 && out.skip.size() < 400) out.skip.push_back(f.s);
        if (const auto* v = j.get("famCentre")) if (v->kind == antswitch::Json::Num && v->n > 0 && v->n < 6e9) out.famCentreHz = v->n;
    }
    if (const auto* sp = j.get("satPasses"); sp && sp->kind == antswitch::Json::Obj) {
        if (const auto* v = sp->get("on")) out.sat.on = v->kind == antswitch::Json::Bool && v->b;
        if (const auto* v = sp->get("minEl")) if (v->kind == antswitch::Json::Num) out.sat.minEl = std::max(0, std::min(90, (int)std::lround(v->n)));
        if (const auto* bs = sp->get("birds"); bs && bs->kind == antswitch::Json::Arr)
            for (const auto& bj : bs->a) {
                if (bj.kind != antswitch::Json::Obj || out.sat.birds.size() >= kMaxSatPassBirds) continue;
                SatPassBird b;
                if (const auto* n = bj.get("norad")) if (n->kind == antswitch::Json::Num && n->n >= 1 && n->n <= 999999999.0) b.norad = (long long)n->n;
                b.label = bj.str("label", "").substr(0, 48);
                if (b.norad > 0 && !b.label.empty()) out.sat.birds.push_back(b);
            }
        if (const auto* v = sp->get("meteor")) out.sat.meteor = v->kind == antswitch::Json::Bool && v->b;
        if (const auto* v = sp->get("orbcomm")) out.sat.orbcomm = v->kind == antswitch::Json::Bool && v->b;
        out.sat.orbcommFirst = sp->str("first", "meteor") == "orbcomm";
        if (const auto* v = sp->get("skim")) out.sat.skim = v->kind == antswitch::Json::Bool && v->b;   // ★★★ beta97
        { const std::string m = sp->str("skimMode", "auto"); out.sat.skimMode = (m == "live" || m == "catchup") ? m : "auto"; }
        if (const auto* v = sp->get("skimIq")) out.sat.skimIq = v->kind == antswitch::Json::Bool && v->b;
    }
    // ★★★ b101-bg-in-range a b101 setting (no "master" key) that chose everything / families with the switch off ran
    //     anyway; it is read as ON so it does not silently stop — and saves back in the new shape
    if ((out.everything || !out.families.empty()) && !out.on && !master) { out.on = true; out.migratedOn = true; }
    if (out.waitSec < 0) out.waitSec = 0;
    if (out.waitSec > 24 * 3600) out.waitSec = 24 * 3600;
    const auto* ps = j.get("profiles");
    if (ps && ps->kind == antswitch::Json::Arr) {
        for (const auto& pj : ps->a) {
            if (pj.kind != antswitch::Json::Obj) continue;
            Profile p;
            if (const auto* c = pj.get("centre")) if (c->kind == antswitch::Json::Num) p.centreHz = c->n;
            const int f = parseHhMm(pj.str("from", "00:00")), t = parseHhMm(pj.str("to", "00:00"));
            if (f < 0 || t < 0) { err = "background decoding: a profile time is not HH:MM"; return false; }
            p.fromMin = f; p.toMin = t;
            p.ism = pj.str("ism", "");
            if (const auto* ai = pj.get("ais")) p.ais = ai->kind == antswitch::Json::Bool && ai->b && p.ism.empty();
            bool legacyNdb = false;
            if (const auto* nd = pj.get("ndb")) legacyNdb = nd->kind == antswitch::Json::Bool && nd->b;
            if (const auto* vs = pj.get("vfos"); vs && vs->kind == antswitch::Json::Arr)
                for (const auto& vj : vs->a) {
                    if (vj.kind != antswitch::Json::Obj) continue;
                    Vfo v;
                    if (const auto* h = vj.get("hz")) if (h->kind == antswitch::Json::Num) v.hz = h->n;
                    v.mode = vj.str("mode", "usb");
                    v.dec  = vj.str("dec", "navtex");
                    if (const auto* fx = vj.get("fax"); fx && fx->kind == antswitch::Json::Arr)
                        for (const auto& fj : fx->a)
                            if (fj.kind == antswitch::Json::Num && std::isfinite(fj.n) && fj.n > 0 && v.fax.size() < 64) v.fax.push_back(fj.n);
                    if (const auto* of = vj.get("off"); of && of->kind == antswitch::Json::Arr)   // ★★★ b101-bg-in-range
                        for (const auto& oj : of->a)
                            if (oj.kind == antswitch::Json::Str && !oj.s.empty() && oj.s.size() <= 16 && v.off.size() < 16) v.off.push_back(oj.s);
                    p.vfos.push_back(v);
                }
            /* ★★ BACKWARD COMPATIBILITY (V12 2026-10-27): a profile saved while NDB was a whole-radio profile kind
             *  ("ndb":true, its centre and VFOs ignored) becomes the VFO profile it now is — the band's middle as its RF
             *  centre and ONE NDB skimmer VFO. It decodes what it did (every beacon), and saves back in the new shape. */
            if (legacyNdb && p.ism.empty()) {
                p.centreHz = kNdbLegacyCentreHz;
                Vfo v; v.hz = 0; v.mode = "usb"; v.dec = "ndb-skim";
                p.vfos.assign(1, v);
            }
            out.profiles.push_back(p);
        }
    }
    return true;
}
inline std::string toJson(const Config& c) {
    std::string o = std::string("{\"on\":") + (c.on ? "true" : "false") + ",\"waitMin\":";
    char b[64]; std::snprintf(b, sizeof b, "%g", c.waitSec / 60.0); o += b;
    if (!c.keepInRange) o += ",\"keepInRange\":false";
    if (c.everything) o += ",\"everything\":true";
    if (c.everything || !c.families.empty()) o += ",\"master\":true";   // ★★★ b101-bg-in-range `on` is the master for these
    if (!c.families.empty()) {   // ★★★ b101 decode by family — absent = off
        o += ",\"families\":[";
        for (size_t i = 0; i < c.families.size(); i++) o += std::string(i ? "," : "") + "\"" + c.families[i] + "\"";
        o += "]";
    }
    if (!c.skip.empty()) {
        o += ",\"skip\":[";
        for (size_t i = 0; i < c.skip.size(); i++) {
            std::string e; for (char ch : c.skip[i]) { if (ch == '"' || ch == '\\') e += '\\'; if ((unsigned char)ch >= 0x20) e += ch; }
            o += std::string(i ? "," : "") + "\"" + e + "\"";
        }
        o += "]";
    }
    if (c.famCentreHz > 0) { char fc[48]; std::snprintf(fc, sizeof fc, ",\"famCentre\":%.0f", c.famCentreHz); o += fc; }
    // ★★★ b101-bg-in-range — absent unless set (an older setting reads back byte for byte)
    if (c.famRateHz > 0) { char fr[48]; std::snprintf(fr, sizeof fr, ",\"famRate\":%.0f", c.famRateHz); o += fr; }
    if (c.lockedWait) o += ",\"lockedWait\":true";   // ★★★ rx888-everything: absent = off (older settings read back unchanged)   // ★ absent = on (the default), so older settings read back unchanged
    o += ",\"profiles\":[";
    for (size_t i = 0; i < c.profiles.size(); i++) {
        const auto& p = c.profiles[i];
        if (i) o += ',';
        std::snprintf(b, sizeof b, "%.0f", p.centreHz);
        o += std::string("{\"centre\":") + b + ",\"from\":\"" + hhmm(p.fromMin) + "\",\"to\":\"" + hhmm(p.toMin) + "\"";
        o += ",\"vfos\":[";
        for (size_t k = 0; k < p.vfos.size(); k++) {
            const auto& v = p.vfos[k];
            if (k) o += ',';
            std::snprintf(b, sizeof b, "%.0f", v.hz);
            o += std::string("{\"hz\":") + b + ",\"mode\":\"" + gallery::jsonEsc(v.mode) + "\",\"dec\":\"" + gallery::jsonEsc(v.dec) + "\"";
            if (!v.fax.empty()) {   // ★ a WEFAX stations VFO's ticks — absent on every other row
                o += ",\"fax\":[";
                for (size_t q = 0; q < v.fax.size(); q++) { std::snprintf(b, sizeof b, "%.0f", v.fax[q]); o += (q ? "," : "") + std::string(b); }
                o += "]";
            }
            if (!v.off.empty()) {   // ★★★ b101-bg-in-range a band VFO's switched-off modes — absent on every other row
                o += ",\"off\":[";
                for (size_t q = 0; q < v.off.size(); q++) o += std::string(q ? "," : "") + "\"" + gallery::jsonEsc(v.off[q]) + "\"";
                o += "]";
            }
            o += "}";
        }
        o += "]";
        // ★ V12 2026-10-25: absent on an ordinary profile, so older settings read back unchanged (the page's own order)
        if (p.isIsm()) o += ",\"ism\":\"" + gallery::jsonEsc(p.ism) + "\"";
        if (p.isAis()) o += ",\"ais\":true";   // ★ V12 2026-11-02: absent on every other profile
        o += "}";
    }
    o += "]";
    // ★ V12 beta90: absent unless the owner has set satellite passes up, so older settings read back unchanged
    if (c.sat.on || c.sat.anyPicked()) {
        o += std::string(",\"satPasses\":{\"on\":") + (c.sat.on ? "true" : "false") + ",\"minEl\":" + std::to_string(c.sat.minEl) + ",\"birds\":[";
        for (size_t i = 0; i < c.sat.birds.size(); ++i) {
            std::snprintf(b, sizeof b, "%lld", c.sat.birds[i].norad);
            o += std::string(i ? "," : "") + "{\"norad\":" + b + ",\"label\":\"" + gallery::jsonEsc(c.sat.birds[i].label) + "\"}";
        }
        o += "]";
        // ★ beta94: absent unless set (an older setting reads back byte for byte)
        if (c.sat.meteor) o += ",\"meteor\":true";
        if (c.sat.orbcomm) o += ",\"orbcomm\":true";
        if (c.sat.orbcommFirst) o += ",\"first\":\"orbcomm\"";
        // ★★★ beta97 the skimmer: absent unless set
        if (c.sat.skim) o += ",\"skim\":true";
        if (c.sat.skimMode == "live" || c.sat.skimMode == "catchup") o += ",\"skimMode\":\"" + c.sat.skimMode + "\"";
        if (c.sat.skimIq) o += ",\"skimIq\":true";
        o += "}";
    }
    return o + "}";
}

/** Does profile p run at minute-of-day m (UTC)? [from, to) — wrapping midnight when from > to. */
inline bool covers(const Profile& p, int m) {
    if (p.allDay()) return true;
    if (p.fromMin < p.toMin) return m >= p.fromMin && m < p.toMin;
    return m >= p.fromMin || m < p.toMin;
}
/** The profile in force at minute m, or -1. Profiles never overlap (validate), so there is at most one. */
inline int activeProfile(const Config& c, int m) {
    for (size_t i = 0; i < c.profiles.size(); i++) if (covers(c.profiles[i], m)) return (int)i;
    return -1;
}
/** ★ How far either side of the RF centre a VFO may sit at `rate` — the SAME guard retune() keeps from the edge of the
 *  capture (rate/2 − min(50 kHz, 15 %)), less a passband's worth (3 kHz) so the whole signal is inside. */
inline double halfWindowHz(double rate) { return rate / 2.0 - std::min(50000.0, rate * 0.15) - 3000.0; }
/** ★ Is a ticked WEFAX frequency (centre Hz) inside the capture at `centre`/`rate`? Its USB dial must be, by the SAME rule
 *  as any background VFO's dial (halfWindowHz keeps a passband clear of the edge). */
inline bool faxInWindow(double faxHz, double centre, double rate) {
    return rate <= 0 || std::fabs(wefaxst::dialOf(faxHz) - centre) <= halfWindowHz(rate);
}

/** ★★ WHAT AN NDB SKIMMER VFO COVERS: as much of 190–535 kHz as the capture at `centre` and `rate` holds — inside the same
 *  guard every background VFO keeps from the capture's edge (halfWindowHz), clipped to what the radio reaches
 *  ([reachLo, reachHi]; 0 = no limit). False when under kNdbMinSpanHz of the band is there (or the rate is unknown): the
 *  skimmer would hear too few beacons to be worth a decoder slot. */
inline bool ndbSegment(double centre, double rate, double& lo, double& hi, double reachLo = 0, double reachHi = 0) {
    const double half = rate > 0 ? halfWindowHz(rate) : 0;
    lo = std::max(kNdbBandLoHz, centre - half); hi = std::min(kNdbBandHiHz, centre + half);
    if (reachLo > 0) lo = std::max(lo, reachLo);
    if (reachHi > 0) hi = std::min(hi, reachHi);
    return rate > 0 && hi - lo >= kNdbMinSpanHz;
}

static inline std::string khz(double hz) { char b[32]; std::snprintf(b, sizeof b, "%.1f kHz", hz / 1e3); return b; }

/** ★★ WHAT THE SAVE REFUSES, IN WORDS. `rate` is the radio's sample rate (0 = unknown: the window is not checked).
 *  `slotCap` > 0: a SINGLE-radio server (Stuart, 2026-10-22) — a profile may have no more VFOs than the box has decoder
 *  slots, because nothing else competes for them there (a listener arriving stops background decoding completely).
 *  On a multi-radio server the cap is 0: background takes whatever slots are free, in its own priority order. */
/** `lockCentre` > 0: a LOCKED-RANGE radio (Stuart, 2026-10-22) — its window never moves, a profile has no RF centre of
 *  its own, and every VFO must sit inside the locked window. */
/** `ismOk` false: this radio reaches no ISM band at all (an Airspy HF+ tops out near 260 MHz; an Icom is a transceiver's
 *  audio) — an ISM profile is refused there, in words (AGENTS.md: no control that cannot work on this radio). Whether it
 *  reaches the CHOSEN band through the owner's own allow/block ranges is the radio's to say when the profile runs.
 *  `ndbOk` false: this radio reaches no LF (an RTL without direct sampling, a HackRF, an Airspy R2/Mini, an Icom) — an
 *  NDB skimmer VFO is refused there, in words. */
/** `aisOk` false (V12 2026-11-02): this radio cannot run AIS (it does not reach 162 MHz — an Airspy HF+, an Icom). */
inline bool validate(const Config& c, double rate, std::string& err, int slotCap = 0, double lockCentre = 0, bool ismOk = true, bool ndbOk = true, bool aisOk = true) {
    if (c.profiles.size() > kMaxProfiles) { err = "background decoding: at most " + std::to_string(kMaxProfiles) + " profiles"; return false; }
    /* ★★★ b101 DECODE EVERYTHING / BY FAMILY runs INSTEAD of the profiles, so they are drafts then (not required, not checked,
     *  the b100 rule below). An unlocked radio must say where to decode: its RF centre. */
    const bool fam = c.everything || !c.families.empty();
    if (c.on && fam && !(lockCentre > 0) && !(c.famCentreHz > 0)) {
        err = "background decoding: choose the RF centre to decode around (this radio is not a locked range)"; return false; }
    if (c.on && fam) return true;
    if (c.on && c.profiles.empty()) { err = "background decoding is on but has no profile — add one, or switch it off"; return false; }
    /* ★★★ b100 PROFILES THAT DO NOT RUN ARE NOT CHECKED (Stuart 11-29, the XCover would not start: "! Profile 1: set an RF
     *  centre" with background decoding switched OFF and VDL2 chosen as the whole-radio mode — "i even disabled the background
     *  decoding before switching to whole radio mode and its still the same"). An unfinished profile is a draft; it can only
     *  refuse a start or a save while it would actually run. (A whole-radio background mode — the radio's bgMode — skips this
     *  check at the callers: its manual profiles never run either.) */
    if (!c.on) return true;
    for (size_t i = 0; i < c.profiles.size(); i++) {
        const auto& p = c.profiles[i];
        const std::string name = "Profile " + std::to_string(i + 1);
        // ★★ AN ISM PROFILE: a band, not a centre and VFOs. It MOVES the radio onto the band, so never on a locked radio
        //    (background decoding never moves one), and it needs the capture ISM mode needs (≥ 0.9 MS/s).
        if (p.isIsm()) {
            const vibeism::Band* b = vibeism::bandById(p.ism);
            if (!b) { err = name + ": choose an ISM band (315, 433.92, 868 or 915 MHz)"; return false; }
            if (!ismOk) { err = name + ": this radio cannot tune to an ISM band"; return false; }
            if (lockCentre > 0) {
                err = name + ": ISM puts the radio on the " + std::string(b->name) + " band, and this radio's range is locked \xe2\x80\x94 "
                      "background decoding never moves a locked radio. Unlock it, or choose VFOs inside its range.";
                return false;
            }
            if (rate > 0 && rate < vibeism::kMinRateHz) {
                char t[200];
                std::snprintf(t, sizeof t, "%s: ISM needs a capture of 0.9 MS/s or more \xe2\x80\x94 this radio runs at %.3f MS/s", name.c_str(), rate / 1e6);
                err = t; return false;
            }
            continue;
        }
        // ★★ AN AIS PROFILE: the radio onto 162.000 MHz in AIS mode. It MOVES the radio, so never on a locked radio, and
        //    it needs the capture AIS needs (≥ 96 kS/s — every radio that reaches 162 MHz runs faster than that).
        if (p.isAis()) {
            if (!aisOk) { err = name + ": this radio cannot tune to 162 MHz, so it cannot decode AIS"; return false; }
            if (lockCentre > 0) {
                err = name + ": AIS puts the radio on 162.000 MHz, and this radio's range is locked \xe2\x80\x94 "
                      "background decoding never moves a locked radio. Unlock it, or choose VFOs inside its range.";
                return false;
            }
            if (rate > 0 && rate < 96000) {
                char t[200];
                std::snprintf(t, sizeof t, "%s: AIS needs a capture of 96 kS/s or more \xe2\x80\x94 this radio runs at %.3f MS/s", name.c_str(), rate / 1e6);
                err = t; return false;
            }
            continue;
        }
        if (!(p.centreHz > 0) && !(lockCentre > 0)) { err = name + ": set an RF centre"; return false; }
        const double centre = lockCentre > 0 ? lockCentre : p.centreHz;
        if (p.vfos.empty()) { err = name + ": add at least one VFO"; return false; }
        if (slotCap > 0 && p.vfos.size() > (size_t)slotCap) {
            err = name + " has " + std::to_string(p.vfos.size()) + " VFOs \xe2\x80\x94 this server can run " + std::to_string(slotCap)
                + (slotCap == 1 ? " decoder" : " decoders") + " at once, and that is the most VFOs a profile can have. Remove "
                + std::to_string(p.vfos.size() - (size_t)slotCap) + ", or raise \"Decoders at once\" on the Server tab.";
            return false;
        }
        if (p.vfos.size() > kMaxVfos) { err = name + ": at most " + std::to_string(kMaxVfos) + " VFOs"; return false; }
        for (size_t k = 0; k < p.vfos.size(); k++) {
            const auto& v = p.vfos[k];
            const std::string vn = name + ", VFO " + std::to_string(k + 1);
            /* ★★ AN NDB SKIMMER VFO (V12 2026-10-27): no frequency of its own — it covers what the capture holds of the NDB
             *  band. Refused, in words, on a radio that reaches no LF at all (an RTL without direct sampling, a HackRF, an
             *  Airspy R2/Mini, an Icom — the page does not even offer it there), where the capture misses the band, and a
             *  second time in one profile (it would hear the same beacons twice). */
            if (isNdbSkim(v)) {
                if (!ndbOk) { err = vn + ": this radio cannot reach the NDB band (190\xe2\x80\x93" "535 kHz) \xe2\x80\x94 an RTL needs direct sampling, and a HackRF, an Airspy R2/Mini or an Icom cannot do it at all"; return false; }
                for (size_t q = 0; q < k; q++)
                    if (isNdbSkim(p.vfos[q])) { err = vn + ": this profile already has an NDB skimmer (VFO " + std::to_string(q + 1) + ") \xe2\x80\x94 one covers every beacon its capture holds"; return false; }
                double lo = 0, hi = 0;
                if (rate > 0 && !ndbSegment(centre, rate, lo, hi)) {
                    const double half = halfWindowHz(rate);
                    char b[420];
                    std::snprintf(b, sizeof b, "%s: the NDB skimmer needs at least %.0f kHz of the NDB band (190\xe2\x80\x93" "535 kHz) inside the capture "
                                  "\xe2\x80\x94 at %.0f kS/s around %s this radio sees %.1f\xe2\x80\x93%.1f kHz%s. %s",
                                  vn.c_str(), kNdbMinSpanHz / 1e3, rate / 1e3, khz(centre).c_str(), std::max(0.0, centre - half) / 1e3, (centre + half) / 1e3,
                                  hi > lo ? (std::string(", only ") + khz(hi - lo) + " of the band").c_str() : ", none of the band",
                                  lockCentre > 0 ? "On a locked radio the lock must cover the band." : "Move the RF centre nearer the band (e.g. 362.75 kHz), or remove the NDB skimmer.");
                    err = b; return false;
                }
                continue;
            }
            /* ★★ A WEFAX STATIONS VFO (V12 2026-11-22): no frequency of its own — its ticks. At least one, at most
             *  kMaxFaxFreqs, each from the station list (never a typed number), none twice, and at least one inside the
             *  capture (the rest wait: a ticked frequency outside it is simply not decoded while the radio is elsewhere). */
            // ★★★ rx888-everything: an HFDL stations VFO is generated by Decode everything, never saved by hand
            if (isHfdlStations(v)) { err = vn + ": HFDL stations are set up by \"Decode everything\" only \xe2\x80\x94 add single HFDL VFOs instead"; return false; }
            if (isFaxStations(v)) {
                if (v.mode != "usb") { err = vn + ": WEFAX stations run on USB"; return false; }
                if (v.fax.empty()) { err = vn + ": tick at least one WEFAX station frequency"; return false; }
                if (v.fax.size() > kMaxFaxFreqs) {
                    err = vn + ": " + std::to_string(v.fax.size()) + " WEFAX frequencies ticked \xe2\x80\x94 one VFO runs at most "
                        + std::to_string(kMaxFaxFreqs) + ". Untick " + std::to_string(v.fax.size() - kMaxFaxFreqs) + ", or add a second WEFAX stations VFO.";
                    return false;
                }
                int inWin = 0;
                for (size_t q = 0; q < v.fax.size(); q++) {
                    if (!wefaxst::known(v.fax[q])) { err = vn + ": " + khz(v.fax[q]) + " is not a WEFAX station frequency in the list"; return false; }
                    for (size_t r = 0; r < q; r++) if (wefaxst::sameHz(v.fax[q], v.fax[r])) { err = vn + ": " + khz(v.fax[q]) + " is ticked twice"; return false; }
                    if (faxInWindow(v.fax[q], centre, rate)) ++inWin;
                }
                if (rate > 0 && inWin == 0) {
                    char b[360];
                    const double half = halfWindowHz(rate);
                    std::snprintf(b, sizeof b, "%s: none of the ticked WEFAX frequencies is inside this radio's window \xe2\x80\x94 at %.0f kS/s around %s it sees "
                                  "%.1f\xe2\x80\x93%.1f kHz. %s", vn.c_str(), rate / 1e3, khz(centre).c_str(), std::max(0.0, centre - half) / 1e3, (centre + half) / 1e3,
                                  lockCentre > 0 ? "On a locked radio they must sit inside it." : "Move the RF centre nearer them, or tick frequencies near it.");
                    err = b; return false;
                }
                continue;
            }
            // ★ V12 2026-10-28: a Band row PICKS its band on the setup page (its dial is what is stored) — say so
            if (!(v.hz > 0)) { err = vn + (isBandSpots(v) ? ": choose its band" : ": set a frequency"); return false; }
            if (!demodOk(v.mode)) { err = vn + ": background decoding runs on USB, LSB or NFM"; return false; }
            if (!decoderDef(v.dec)) { err = vn + ": choose a decoder"; return false; }
            if (!decoderFitsDemod(v.dec, v.mode)) {
                std::string need = decoderDef(v.dec)->modes, m = v.mode;
                for (auto& c : need) c = c == ',' ? '/' : (char)std::toupper((unsigned char)c);
                for (auto& c : m) c = (char)std::toupper((unsigned char)c);
                err = vn + ": " + std::string(decoderDef(v.dec)->label) + " does not work on " + m + " \xe2\x80\x94 it needs " + need;
                return false;
            }
            /* ★★ A BAND VFO: its frequency must name a band the digital modes use, and the band's main slice (the cluster
             *  round FT8, up to 48 kHz) must sit inside the window — checked like a skimmer's segment, from the span's own
             *  centre. Its extra slices (40 m's JTTY at 7.090 …) are cut only where the capture holds them, as for a
             *  listener's Band; one beyond it is simply not decoded. */
            if (isBandSpots(v) && bandSpanHook()) {
                BandSpan sp;
                if (!bandSpan(v.hz, sp)) {
                    err = vn + ": " + khz(v.hz) + " is not in a band the digital modes use \xe2\x80\x94 choose a band, "
                          "e.g. 40 m or 20 m";
                    return false;
                }
                if (rate > 0) {
                    const double half = halfWindowHz(rate) + 3000.0;
                    const double off = std::max(std::fabs(sp.loHz - centre), std::fabs(sp.hiHz - centre));
                    if (off > half) {
                        char b[400];
                        std::snprintf(b, sizeof b, "%s: the %s band's digital modes (%.4f\xe2\x80\x93%.4f MHz) are not all inside this radio's "
                                      "window \xe2\x80\x94 at %.0f kS/s it sees about \xc2\xb1%s around %s. %s",
                                      vn.c_str(), sp.name.c_str(), sp.loHz / 1e6, sp.hiHz / 1e6, rate / 1e3, khz(half).c_str(),
                                      khz(centre).c_str(), lockCentre > 0 ? "On a locked radio they must sit inside it." : "Move the RF centre nearer the band.");
                        err = b; return false;
                    }
                }
                continue;
            }
            if (rate > 0) {
                // ★ A skimmer needs its whole segment inside the window, not a 3 kHz passband.
                const double half = halfWindowHz(rate) + 3000.0 - (isSkimmer(v) ? passbandHz(v) / 2.0 : 3000.0);
                const double off = std::fabs(v.hz - centre);
                if (off > half && lockCentre > 0) {
                    char b[300];
                    std::snprintf(b, sizeof b, "%s (%s) is outside this radio's locked range (%.3f\xe2\x80\x93%.3f MHz) \xe2\x80\x94 on a locked "
                                  "radio background VFOs must sit inside it.", vn.c_str(), khz(v.hz).c_str(),
                                  std::max(0.0, centre - half) / 1e6, (centre + half) / 1e6);
                    err = b; return false;
                }
                if (off > half) {
                    char b[300];
                    std::snprintf(b, sizeof b, "%s (%s) is %s from the RF centre %s — at %.0f kS/s this radio sees about "
                                  "\xc2\xb1%s around its centre. Move the centre, or the VFO.",
                                  vn.c_str(), khz(v.hz).c_str(), khz(off).c_str(), khz(p.centreHz).c_str(), rate / 1e3, khz(half).c_str());
                    err = b; return false;
                }
            }
        }
    }
    // ★★ OVERLAPS, NAMED. Minute by minute — 1,440 bits a profile, and no edge case of wrapping midnight can slip by.
    for (size_t i = 0; i < c.profiles.size(); i++)
        for (size_t k = i + 1; k < c.profiles.size(); k++)
            for (int m = 0; m < 1440; m++)
                if (covers(c.profiles[i], m) && covers(c.profiles[k], m)) {
                    const auto& a = c.profiles[i]; const auto& b = c.profiles[k];
                    auto when = [](const Profile& p) { return p.allDay() ? std::string("all day") : hhmm(p.fromMin) + "\xe2\x80\x93" + hhmm(p.toMin); };
                    err = "Profile " + std::to_string(i + 1) + " (" + when(a) + ") and Profile " + std::to_string(k + 1) + " ("
                        + when(b) + ") overlap at " + hhmm(m) + " UTC \xe2\x80\x94 only one profile can run at a time.";
                    return false;
                }
    return true;
}

} // namespace bg
} // namespace vibe
