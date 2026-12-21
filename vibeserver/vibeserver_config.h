// vibeserver_config — the settings a VibeServer OWNS, as a file the server reads AND WRITES.
//
// ★★★ WHY THIS EXISTS. Configuration used to be `VIBESERVER_ARGS="--flags…"` in a systemd
// EnvironmentFile: a command line pretending to be a config file. That was fine while the only
// editors were a human and a curses screen, and it stops being fine the moment a BROWSER PAGE
// saves settings: nothing can round-trip a value it had to re-parse out of shell words, and a
// page that reads its own settings back needs a format that survives the trip.
//
// ★★ THE PRECEDENCE IS DELIBERATE AND UNCHANGED: command line > config.json > defaults.
// Someone who runs the binary by hand to test something must always win over the stored config,
// because that is what anyone would expect and because it is the escape hatch when a saved
// setting is what is wrong.
//
// ★ THE DAEMON OWNS THIS, NOT THE SHARED CORE. `local_sdr_shim.cpp` is compiled into the Android
// and iOS apps too, and a phone has no /etc and no business writing one. The shim exposes the
// config endpoints and calls back into handlers the daemon registers; on a phone they are simply
// never registered and the endpoints report that they are unavailable.
#pragma once
#include <string>
#include <vector>
#include <utility>
#include "vibe_fm_defaults.h"   // ★ the owner's Broadcast FM defaults (flat fm* keys) — see Config::fm

namespace vsconfig {

/** How the owner has chosen to run this receiver. Stored, not inferred.
 *  ★ `Locked` was previously an EMERGENT state — it happened whenever lockFreq > 0, and every
 *  gate in the shim keyed off that. Making it an explicit, named mode is what lets the setup page
 *  ask the question once and lets everything else read the answer. */
/** ★★★ TWO MODES, AND THE SECOND NUMBER (`users`) IS WHAT VARIES INSIDE THEM.
 *  ★★ Stuart, 2026-08-20, deleting a mode I had started building: "all we are doing is adding the
 *     ability to have multiple users on the single user unlocked radio mode. This doesnt need a
 *     full 3rd option. We just need to rename the modes." */
enum class Mode {
    /** UNLOCKED RADIO — one VFO, 1..N users. The hardware retunes for real, so the allowed-band
     *  list and the per-band gain ceilings apply. One user is the receiver we have always had;
     *  several is the FM-DX model, where everybody hears the same dial and anybody may move it
     *  (and the canned chat appears, because now there is somebody to agree with). */
    SingleUser,
    /** LOCKED CENTRE — N users with INDEPENDENT VFOs. The owner pins the window and each listener
     *  gets their own channel inside it. Nobody can move the radio for anybody else, so there is
     *  no dial to share and no chat. */
    LockedRange,
};

/** ★★★ WHO IS THIS RECEIVER FOR? Deliberately SEPARATE from `Mode` above, which is about the
 *  RADIO's window (does the owner pin it and hand out views inside it). This is about the
 *  AUDIENCE, and therefore about how much management the owner needs on screen.
 *
 *  ★★ WHY IT IS ASKED RATHER THAN INFERRED. The obvious shortcut is `users > 1` — and it is
 *  wrong: a household sharing a receiver on the LAN is multi-user AND exactly the person who
 *  wants none of this. Inference about intent can be wrong; asking cannot (Stuart, 2026-08-07).
 *
 *  ★★ AND IT HIDES THE UI, NOT THE RECORDING. A Local server still keeps its connection log and
 *  still honours its ban list — it simply does not put them on screen. So switching to Public
 *  later is instant and arrives with history already there, instead of starting from nothing.
 *  Hiding a panel is a display decision; not collecting the data would be a different product. */
enum class Sharing {
    Local,    // yourself, your household, a few people on your network — the plug-and-play case
    Public,   // listed, reachable from the internet: you will need to manage strangers
};

/** The stored configuration. Mirrors the CLI surface, plus what only a browser page can express. */
struct Config {
    // ★★★ HAS THE OWNER FINISHED SETUP? Distinct from "is an admin password set" — the wizard
    // makes the password mandatory, so that alone can no longer mean "unconfigured". This is what
    // puts the browser on the setup page instead of the receiver.
    bool configured = false;
    Mode mode = Mode::SingleUser;
    /** ★ Defaults to Local: the mode that behaves exactly as VibeServer always has. A new
     *  setting must never change what an existing install does. */
    Sharing sharing = Sharing::Local;

    // Identity
    std::string name, place, country, locator, lat, lon;

    // Discovery. ★ mDNS stays OFF until setup completes, so an unconfigured server cannot be
    // discovered — which is what keeps the app from ever meeting one it has no flow for.
    bool        mdnsAdvertise = true;
    std::string mdnsName;          // friendly name; the .local label is DERIVED from it, once

    // Access
    std::string trustedProxies;   ///< see ServerConfig::trustedProxies
    bool        oneRadioPerIp = true;  ///< see ServerConfig::oneRadioPerIp
    int         maxRadiosPerIp = 1;    ///< see ServerConfig::maxRadiosPerIp
    int         decoderMax = 0;        ///< see ServerConfig::decoderMax
    int         rttySkimWorkers = 0;   ///< see ServerConfig::rttySkimWorkers
    std::string allowRanges, blockRanges;   ///< see RadioConfig::allowRanges
    std::string pin, adminPass;
    /** ★★ THIS radio's own PIN, if the owner set one — see effectiveFor(). Empty for almost every
     *  server. Either this or `pin` opens this radio; only `pin` opens the others. */
    std::string radioPin;
    int         sessionLimitMin = 0;
    /** ★★ Minutes of no interaction after which an ADMIN session's controls re-lock. The
     *  session, its audio and any decoder keep running — only the ability to CHANGE anything
     *  goes away. 0 = never. Defends against a forgotten admin tab, not a guessed password. */
    /** ★★ SCHEDULED UPDATES. A receiver in a loft gets logged into roughly never, so without
     *  this it runs whatever it was installed with for ever — and that is the machine most
     *  exposed, because it is the one nobody looks at.
     *  ★ Off by default: installing software on someone's machine on a timer is not something to
     *    switch on for them. `updateHour` is local time; -1 = disabled.
     *  ★★ `updateAll` widens it from "just VibeServer" to "every package". Deliberately separate:
     *     upgrading one package we build is a very different risk from upgrading the OS
     *     unattended, and the owner should be choosing between them knowingly. */
    /** ★★ TWO INDEPENDENT SCHEDULES, not one with a scope switch. They deserve different
     *  cadences: a VibeServer update is one small package we build and can be daily without
     *  much thought, while a full system upgrade is bigger, occasionally wants attention, and
     *  suits a weekly slot. Forcing one schedule would make the owner choose which risk to
     *  accept for both (Stuart, 2026-08-07: "schedule both types of updates automatically").
     *  ★ Hour is local time; -1 = that schedule is off. Day 0=Sun..6=Sat; -1 = every day. */
    int         updateSrvHour = -1, updateSrvDay = -1;   // VibeServer only
    int         updateAllHour = -1, updateAllDay = -1;   // every package on the machine

    int         adminIdleMin = 30;

    // Radio / window
    double freq = 9'410'000, rate = 2'400'000, lockFreq = 0, lockRate = 0;
    int    gain = -1;
    // ★★ THE FRONT END AS THE OWNER LEFT IT. An admin who unlocked the controls and turned the RF
    //    gain down did it for a reason — 3955 kHz blasting the front end, in the case that prompted
    //    this — and losing that on the next restart means the receiver comes back overloaded and
    //    the owner has to notice and fix it again. -1 = never set, so leave the radio's default.
    //    ★ Deliberately NOT in the setup wizard: these are live adjustments made while listening,
    //      and the place they are made is the place they must stick.
    int    lnaState = -1;      // RSP LNA state (raw, as the API numbers it)
    int    ifGr = -1;          // RSP IF gain reduction, dB
    int    ifAgc = -1;         // RSP IF AGC: 1 on, 0 off, -1 not set

    // ── ★★★ WHAT A LISTENER MAY DO TO THE FRONT END ────────────────────────────────────────
    //
    // ★★★ A CEILING, NOT A LOCK. The admin gate already takes the gain away entirely on a shared
    //     receiver; these let a listener keep the control and simply not go too far with it. An
    //     owner capping FM wants the front end protected and the listener left alone, not to field
    //     gain requests all evening (Stuart, 2026-08-12).
    // ★★ ALL THREE ARE IN THE RADIO'S OWN CONTROL UNITS, because the three radios do not share a
    //    gain model and must not pretend to: an RTL tuner gain is tenths of a dB, an RSP's is an RF
    //    slider POSITION (higher = more gain, unlike the raw LNA state which counts the other way),
    //    and an Airspy HF+ has no variable gain at all. The config is per radio and a radio has one
    //    driver, so no common unit has to be invented. See briefs/BRIEF-admin-gain-limits.md.

    /** Per-band gain ceilings: "lo-hi:max" in MHz, comma separated, e.g. "88-108:250".
     *  Empty = no limit anywhere, which is the behaviour before this existed. */
    std::string gainLimits;
    std::string ifBwLimits;      ///< per-band IF ceiling, kHz — see the note above
    /** Which bands are FIXED at their ceiling rather than limited by it — see RadioConfig. */
    std::string gainLocks;
    /** Legacy radio-wide lock (4.1.47/48); a fallback while gainLocks is empty. */
    bool gainLock = false;
    /** The SDRplay's IF gain-reduction floor, and the HackRF's per-band split. See RadioConfig. */
    std::string ifGrLimits;
    std::string gainSplits;
    std::string gainCurves;   ///< Airspy R2/Mini: the curve a limited band is held on — see RadioConfig

    /** The sample rate is PINNED — see RadioConfig::rateLock. */
    bool rateLock = false;

    /** ★★ The gain the radio returns to when everybody has left — in the radio's own units, -1 for
     *  none. Independent of the limits and useful on its own: without it, the next listener and
     *  the owner inherit whatever the last one happened to leave behind, which is how a receiver
     *  ends up quietly overloaded with nobody having done anything wrong.
     *  ★ Applied at the IDLE PARK rather than on disconnect — the park is where "everybody has
     *    gone" is actually decided, and a page reload must not reset a listener's own setting. */
    int    restGain = -1;
    bool   rtlAgc = false;          ///< see RadioConfig::rtlAgc
    /* ★★★ overloadProtect IS GONE — IT IS THE AGC OR NOTHING. Stuart, 2026-08-25: "overload
     *     protection shouldnt exist anymore, its agc or nothing." The DSP stopped acting on it
     *     when the RTL AGC work landed (setOverloadProtect is a deliberate no-op: "manual gain is
     *     left exactly where it is put"), so all that was left was a config field and a wire flag
     *     that LOOKED like a setting and could not do anything — worse than absent, because an
     *     owner sets it and concludes the FEATURE is broken. Same rule as AGENTS.md's "a control
     *     that only works on one radio should not be there".
     *  ★ The shim/JNI setter stays as a no-op so an older app still sending the flag is swallowed.
     *    An old config file keeps the key; it is simply never read. */
    bool   tunerBwAuto = true;      ///< see RadioConfig::tunerBwAuto — ON by default, see there

    /** ★★ Force the AGC on and refuse to let a listener turn it off. RSP and Airspy HF+ only —
     *  it is the WHOLE feature for the HF+, which has no variable gain to cap and whose AGC is
     *  trusted ("the AGC on that is good enough" — Stuart). 1 = locked, 0/-1 = listener's choice. */
    int    agcLock = -1;
    std::string demodMode = "am";        // landing mode for a new listener
    /* ★★★ THE MULTIPLEX THIS RECEIVER WAS LEFT ON, so DAB survives a RESTART and not merely the
     *  last listener leaving. The in-memory note (g_dabWantChannel) already puts the next listener
     *  back on the mux — but it dies with the process, so an app the TV backgrounded, an apt
     *  upgrade or an APK install came back on the DAB frequency in the DEFAULT mode: WFM. Stuart,
     *  2026-09-24: "I left the Sony TV in DAB mode came back and it was on the DAB frequency but
     *  had reverted to WFM". The frequency survived because `freq` is persisted and the intent was
     *  not — one half of the state written to disk and the other half kept in RAM.
     *  ★ -1 = not a DAB receiver just now. CLEARED when somebody deliberately switches DAB off,
     *    which is a person saying "I do not want this" — the same distinction the memory note
     *    draws, and it must survive a restart too or the receiver argues with them after a reboot. */
    int    dabChannel = -1;
    /** ★★ And the STATION on that multiplex (DAB SId), so a resume brings back the station and not
     *  merely the block. 0 = none. Written and cleared beside dabChannel, always as a pair. */
    int    dabSid = 0;
    double landingFreq = 0;              // 0 = same as freq
    /* ★★★ A DAB STATION AS THE LANDING (Stuart, 2026-09-28: an aerial behind an FM-stop filter leaves
     *  DAB as the only thing worth dropping a new listener on). landingDabChannel is an index into
     *  vibedab::kBandIII (-1 = no DAB landing — today's behaviour), landingDabSid the service
     *  (0 = the block only), landingDabService its label, kept so the page can show what was chosen
     *  without re-scanning. landingFreq/demodMode stay as they were: they are the FALLBACK.
     *  ★★ NEVER TOGETHER WITH "dab" IN blockedModes. The readers clear it (see dropBlockedDabLanding),
     *     so a config that says both can never land on DAB, whichever page or hand wrote it. */
    int    landingDabChannel = -1;
    int    landingDabSid = 0;
    std::string landingDabService;
    /* ★★★ ADS-B AS THE LANDING (V12, Stuart 2026-10-24: "can we set ADSB as a landing page for an SDR and when it is
     *  set that way have a tick box to keep it running when nobody is connected that way a new connection instantly sees
     *  a list of planes and a full map"). landingAdsb: a new listener lands in ADS-B (the whole radio on 1090 MHz, the
     *  map as the viewer) instead of on landingFreq/demodMode, which stay the FALLBACK — EXIT ADS-B goes there. It beats
     *  a DAB landing if a hand-written file says both: a radio lands on one thing.
     *  adsbKeepRunning (only with landingAdsb): the radio sits in ADS-B whenever nobody is here — from the server's start
     *  and again after the last listener leaves — so the aircraft table is warm for the next arrival. Costs continuous
     *  CPU (~13 % of a Pi 3 core) and owns the idle radio: background-decoding profiles and the idle park/release give
     *  way to it. ★ Both OFF by default, and both ignored by the shim where ADS-B cannot run (vsAdsbWhyNot). */
    bool   landingAdsb = false;
    bool   adsbKeepRunning = false;
    /* ★★★ beta96 THE LANDING MAP AND ITS KEEP-RUNNING MODES (vibe_keep_store.h / vibe_keep_run.h, docs/v12/KEEP-RUNNING.md —
     *  Stuart 11-26: "I thought I'd be able to set VDL2 as the Sony's background mode"). landingMap "avmar" = a new listener
     *  lands on the Aviation & Maritime map in landingModes ("adsb" | "vdl2" | "acars" | "vor" | "ais", or "vdl2,acars" where
     *  the capture holds both); mapKeep = that mode runs with nobody here. The ADS-B case is MIRRORED into landingAdsb /
     *  adsbKeepRunning above (the reader migrates beta95's two into these; the writer writes both), so an older build reads
     *  the same ADS-B landing and never lands anywhere it does not know. ★ All OFF by default. */
    std::string landingMap;
    std::string landingModes;
    bool   mapKeep = false;      // ★ b96-bgsplit: a MIRROR of "background = the landing map's mode" (see bgMode)
    /* ★★★ beta96 b96-bgsplit BACKGROUND DECODING — what the radio does when NOBODY is connected, SEPARATE from the landing
     *  (Stuart 11-26: "Listen-Amateur uses FM radio as his landing zone, so if he enabled background AIS that would break
     *  that"). "" = manual (bgDecode's profiles, as ever); else ONE whole-radio mode token of vibe_keep_store.h ("ais",
     *  "aisdsc", "adsb", "vdl2", "acars,vdl2", "vor", "ism:<band>"). The first listener's arrival pauses it and lands them
     *  per the landing; the last one leaving brings it back. Migration (vibekeep::migrate): mapKeep / adsbKeepRunning =
     *  background is the landing map's mode. Written ALWAYS (an absent key means "derive it from the old words"). */
    std::string bgMode;
    /* ★★★ beta96 THE SINGLE-MODE RADIO (Stuart 11-26; vibe_keep_store.h singleBlocks): "" = General (listeners choose from the
     *  ticked modes); else the one mode ("adsb", "vdl2", "ais", "ism:868", "dab", "wfm" …) — the server blocks every other mode
     *  ON TOP of blockedModes (kept untouched underneath), lands and keeps it, and holds the only-mode exit lock. */
    std::string singleMode;

    // Listeners and ceilings
    int    users = 1;
    /* ★★★ 20, NOT 15 — 15 WAS A RATE NOBODY COULD CHOOSE (2026-09-24). The setup page offers
     *  Full 20 / Half 10 / Quarter 5, but only wrote maxFps (a CEILING), so "Full" meant "no
     *  ceiling" and the engine fell through to this default: every server set to Full ran at 15
     *  and the page's own label was unachievable. The page now writes the rate as well.
     *  ★ 20/10/5 divide 60 exactly (3, 6, 12 repeats), so the client interpolates onto a 60 Hz
     *    display with whole frame repeats — Stuart: "the interpolation has correct figures". */
    /* ★★★ 10, NOT 20, FOR A NEW SERVER (Stuart, 2026-10-20: "the default waterfall rate becomes 10 fps (like
     *  OWRX); 20 is an owner option in setup"). BOTH numbers: maxFps is the ceiling a listener's ask is held
     *  to, so a default rate of 10 under no ceiling would hand every client that asks for 20 its 20.
     *  ★★ NEW ONLY, NO MIGRATION. Both keys have been written on every save for months, so an existing
     *     config keeps whatever it holds (maxFps 0 + fftRate 20 = Smoother · 20). A file holding only ONE
     *     of the two predates that and is read the way the old defaults read it — see legacyFps(). */
    double maxBw = 0, maxFps = 10, fftRate = 10;
    int    uncompressed = 0;
    /* ★★★ REMOVED: forceIdleSaver. It made the CLIENT's 30-second idle slowdown mandatory, and
     *  that slowdown no longer exists — it read "nobody is looking" from "nobody is touching",
     *  which on a waterfall is backwards (Stuart, 2026-09-24). An owner setting that forces a
     *  behaviour nothing implements is worse than a dead control: it is a dead control that also
     *  says the server is doing something it is not.
     *  ★ The measurement had already undercut it: 5, 10 and 20 fps are not much apart in CPU, so
     *    the saving it promised was small even when it worked. What remains is the ADAPTIVE ladder
     *    for a genuinely poor link, and the BACKGROUND freeze, which is a real saving.
     *  ★ Old configs keep the key harmlessly — the loader simply no longer looks for it. */
    /** ★ Let another program (OpenWebRX, a decoder) open the SDR while nobody is listening.
     *  OFF by default: it costs the spectrogram and the band-conditions history, which almost
     *  every server would rather keep. See LocalSdrShim::releaseRadio. */
    bool   releaseWhenIdle = false;
    double idleGrace = 300;
    /** ★★★ b101 ALWAYS ON — "Let go after: Never" (Stuart 2026-12-04). Keeps capturing with nobody listening: never
     *  parked, never released (LocalSdrShim::setVibeServerAlwaysOn). Absent = false, so an existing config idles as
     *  before. idleGrace keeps its other meanings (the mode-leave wait, the held session); the page writes 900 with it. */
    bool   alwaysOn = false;

    // Front end
    bool rfNotch = false, dabNotch = false, zoomSpectrum = true;   // ★ keep-sharp ON unless the setup benchmark grades it red (2026-10-29)
    // ★★ b101 a SHARED DIAL's per-listener extras: the older apps' master NR stream and the NB twin. ON unless the setup
    //    benchmark finds they do not fit beside the demodulation (vibe_benchmark.h "shared".extrasFit) — then OFF, the owner
    //    may switch them back on. Off: older apps get no NR there, and the channel blanker is the dial's (as before b101).
    bool sharedExtras = true;
    /* ★ AUTO NOTCH: the RSP's front-end filters follow the dial. Off by default — a hardware
     *  filter must never switch itself on over an owner's head. autoNotch owns rfNotch/dabNotch
     *  while it is on; userNotch says whether LISTENERS may touch them at all. */
    bool autoNotch = false, userNotch = true;
    /* ★★★ THE AERIAL, AND WHO MAY MOVE IT (GitHub #29, 2026-09-24). `antenna` is the PORT NAME the
     *  radio itself publishes — "A"/"B"/"C", "Hi-Z", "Tuner 1 50Ω" — never an index, so a config
     *  written for one model cannot silently mean something else on another. Empty = the radio's
     *  own default.
     *  ★★★ NAMED antennaPort, NOT antenna: RadioConfig::antenna is already the owner's
     *      DESCRIPTION of what is plugged in ("Random Wire Antenna"), and it is what the
     *      directory prints on the card. One is what the aerial IS, this is which SOCKET the
     *      radio listens on. Two meanings behind one name is the `locked` collision from the
     *      PIN work, where the second quietly won.
     *  ★ Locked is the same shape as userNotch above: shared hardware an owner may keep to
     *    themselves. Default UNLOCKED, because a personal receiver should not ask its owner for a
     *    password to use their own switch. */
    /* ★★★ THE BROADCAST FM DEFAULTS, AND REMEMBER vs RETURN (Stuart, 2026-11-03) — vibe_fm_defaults.h has the rules.
     *  Stored as flat keys fmDeemph (-1 by region, 0, 50, 75), fmStereo, fmNr, fmIms, fmCeq, fmAutoBw, fmNb, fmRemember,
     *  read and written ONLY through vibefm::fromJson / toJson so no copy site can drop one. Absent = today's
     *  behaviour except NR, which starts OFF. Per radio, like every other front-end default. */
    vibefm::Defaults fm;
    std::string antennaPort;
    bool antennaPortLocked = false;
    /* ★★★ THE AERIAL THAT FOLLOWS THE DIAL. Written the way an owner writes the allowed bands:
     *  "0-30MHz Antenna C, 30-150MHz Antenna A, 150MHz+ antenna B" (Stuart's own example). Empty
     *  means manual, which is every receiver until somebody opts in.
     *  ★ Kept as the TEXT the owner typed, not as parsed rules, so the setup page shows back what
     *    they wrote rather than a normalised version of it they did not. */
    std::string antennaMap;
    /* ★ The rest of the RSP sweep. Each is ignored by a model that lacks it — the capability is
     *  checked in SdrplaySource, not here, so a shared config across radios cannot misfire. */
    bool rspHdr = false;        ///< RSPdx/dx-R2: high dynamic range below 2 MHz
    /** ★★★ ICOM (driver "icom", receive only — docs/ICOM-SUPPORT-PLAN.md). Per radio; empty/zero =
     *  the defaults below, so a config that never had an Icom reads exactly as before.
     *   icomPort       "usb" (the first Icom on USB) | "usb:<bus>-<ports>" | a /dev path (needs icomTtyOk)
     *   icomBaud       must match the radio's CI-V USB Baud Rate: 115200 ≈ 19 scope sweeps/s, 19200 ≈ 3
     *   icomCiv        0 = the model's own address (0x94 on a 7300)
     *   icomAudio      "auto" | "none" | "alsa:hw:<c>,<d>" | "coreaudio:<name>" | "tone" | "wav:<file>"
     *   icomScopeSpeed 0 fast, 1 mid, 2 slow (the radio's own sweep speed)
     *   icomTuneLock   "Only I may tune this radio" — DEFAULT OFF (2026-11-04, Stuart: an Icom should "act like the
     *                  shared VFO does already"), so the server's ordinary dial rules apply. ★ A NEW KEY: the old
     *                  `icomOwnerLock` was always written (default true), so an explicit choice could not be told
     *                  from the old default — it is no longer read, and every Icom starts open.
     *   icomRfOpen     ★ IGNORED since 2026-11-04 (kept so a downgrade still reads the owner's choice): an Icom's
     *                  ATT/preamp/AGC/RF gain/NB/NR/ANF now follow the SDRs' gain rules (sharedGate, AGC lock, gain lock)
     *   icomTtyOk      the owner allows a serial device, accepting its DTR/RTS glitch on open
     *   icomPowerOn    "Power on the radio over CI-V" (default OFF): 18 01 behind the FE wake run when the radio
     *                  is not answering; with icomAutoOff it is also switched OFF when nobody is using it
     *   icomAutoOff    "Automatically power off the radio when not in use" (default ON, Stuart 2026-11-05) — only takes
     *                  effect with icomPowerOn (otherwise nothing could switch it back on for the next listener). It,
     *                  not the generic idle power-down, governs an Icom's automatic power-off.
     *   icomOffDelayMin "How long after the last user leaves" (default 5): minutes between the LAST listener leaving and
     *                  that power-off — 0 (Instant), 1, 5, 10, 15, 30 or 60 — so a radio is not switched on and off by
     *                  listeners coming and going. A listener arriving in the wait cancels it. */
    std::string icomPort = "usb";
    int  icomBaud = 115200, icomCiv = 0, icomScopeSpeed = 0, icomOffDelayMin = 5;
    std::string icomAudio = "auto";
    bool icomTuneLock = false, icomRfOpen = false, icomTtyOk = false, icomPowerOn = false, icomAutoOff = true;
    bool rspAmNotch = false;    ///< RSPduo: AM broadcast notch on the Hi-Z port
    bool rspExtRef = false;     ///< RSP2/Duo: 24 MHz reference output
    /* ★★ V12 ETTUS USRP B2xx — the owner's radio options (vibe_usrp_caps.h Options). Read only by a USRP; offered by
     *  the Setup page only where the running radio reported them; enforced in UsrpSource (a choice the radio did not
     *  list is refused in words and its default kept). No listener message reaches them.
     *   usrpClock / usrpTime  "" (internal, UHD's default) | "internal" | "external" | "gpsdo"
     *   usrpDcOffset / usrpIqBalance  the AD9361's automatic corrections — ON by default, as UHD has them
     *   usrpRxBw  the analogue RX bandwidth in Hz; 0 = AUTO (follows the sample rate) */
    std::string usrpClock, usrpTime;
    bool usrpDcOffset = true, usrpIqBalance = true;
    int  usrpRxBw = 0;
    /* ★★ b101 "Hide DC spike" (Setup › the radio's hardware, beside the sample rate, the waterfall rate and the sharpness;
     *  Sloper's RSPdx, Stuart 12-03): the tuner's DC line bridged in the spectrum ROW only — never the audio, a decoder or
     *  the IQ (vibe_dc_bin_repair.h). ON by default; LIVE (setDcSpikeRepair). Drawn only for radios that have a DC spike
     *  at a known place (RTL, rtl_tcp, an RSP, a HackRF, an Airspy R2/Mini, a USRP) — the shim ignores it on the rest. */
    bool dcRepair = true;
    /* ★★ V12 RX888 MkII — the owner's switches (rx888_source.h Rx888Options). Read only by an RX888; drawn by the Setup
     *  page only for driver "rx888". The HF bias-tee is the generic biasT. The ADC rate is `rate` (the complex rate:
     *  32.4 MS/s = ADC 64.8, the default; 64.8 MS/s = ADC 129.6, advanced — vibe_rx888_caps.h adcRateFromConfig).
     *   rx888Randomiser  the LTC2208's output randomiser, undone on the host — ON (Stuart, 2026-11-30)
     *   rx888Dither      the ADC's dither — an owner / test toggle, OFF
     *   rx888Ppm         the 27 MHz crystal's error in ppm, corrected in the Si5351 (−200 … +200)
     *   rx888AgcTarget   ★ b101 VibeAGC's target, dBFS RMS of the raw ADC words (−25 … −14, whole dB; −18 = Stuart's
     *                    choice 12-02). Persisted here, so it survives a restart (vibe_rx888_caps.h Agc). */
    bool rx888Randomiser = true, rx888Dither = false;
    double rx888Ppm = 0;
    int rx888AgcTarget = -18;
    /* ★★★ b101 "If this radio drops samples at the set rate, drop to a lower rate automatically" (Stuart 12-05: "Make it a
     *  setting …" / "Make it an owner toggle"). RX888 and USRP only — the radios whose rate ladder the shim's DropJudge
     *  judges (vibe_usb_link.h onDrops). OFF (the default) = WARN: the health pill's USB slot and the Setup card's words,
     *  never a restart. ON = step down to the next rate and restart there, remembered in the cap file. Owner-only: written
     *  by the Setup page (owner signed in) and the Mac Simple window; LIVE (setUsbAutoStepDown). */
    bool autoStepDown = false;
    /* ★ DAB drops the IF AGC target for OFDM peak headroom — see kDabAgcSetPoint in the shim.
     *  On by default because a breaking-up ensemble on a receiver whose figures look perfect is
     *  the worst kind of fault to leave on by omission; the target itself is adjustable for an
     *  owner whose front end wants something else. */
    bool dabAgcOverride = true;
    int  dabAgcTarget = -40;   // dBFS
    /* ★ RF AGC: the API's own AGC moves the IF gain reduction and NEVER the LNA, so when the IF
     *  loop saturates the front end stays wherever it was put. This is the other half of the
     *  loop. On by default — half a gain control is not a safe default. */
    bool rfAgc = false;   // ★ see g_rspRfAgc — off until proven on air
    bool rspDabDecim = false;   // ★ DAB at 4.096 MS/s decimated by 2 in the API (5 MHz filter, flat ensemble)
    /* ★ Where the RF AGC BEGINS, as a gain position (0 = least RF gain … lnaStates-1 = most).
     *  -1 = the middle. Without it the loop inherits whatever the start-up kick left behind —
     *  often an end stop — and has to walk several steps to get anywhere, which is precisely
     *  when it disturbs the IF AGC. Starting from a sensible place means it usually has nothing
     *  to do at all (Stuart, 2026-09-12). */
    int  rfAgcStart = -1;
    /* ★★★ VibeAGC FOR SDRplay (vibe_rsp_vibeagc.h, 2026-10-30): our own loop on BOTH gain stages, the API's IF AGC off.
     *  0 = automatic — on with the OpenRSP driver, off with SDRplay's official API (which wedged under exactly this kind
     *  of write load on 2026-09-12); 1 = on whatever the driver; 2 = off (the API's IF AGC + the RF walker). */
    int  rspVibeAgc = 0;
    /* ★ The RSP's IF AGC TARGET (dBFS). -999 = the owner never chose one, so the radio keeps
     *  SDRplay's own working point of -30. agcSetLock withholds it from listeners, exactly as
     *  gainLock withholds the gain: it changes the radio for everybody on a shared receiver. */
    int  agcSet = -999;
    bool agcSetLock = false;
    /** See RadioConfig::biasT — asserted at every start so it is never inherited. */
    bool biasT = false;
    int  ppm = 0, ppb = 0, directSampling = -1;   // see RadioConfig
    bool autoPpm = true;                          // see RadioConfig — ★ ON by default (absent = on)
    bool autoDirectSampling = false;             // see RadioConfig
    double directSamplingBelowHz = 24e6;         // see RadioConfig
    /** ★ DAB may borrow 2.048 MS/s while it runs, on a receiver configured slower. Opt-in: on a
     *  weak device the slower rate is the REAL ceiling and a borrow it cannot sustain is worse
     *  than no DAB at all (Stuart, on the XCover at 1.2 MS/s). See g_dabRateBoost in the shim. */
    bool dabRateBoost = false;
    /** ★ ADS-B at 2.56 MS/s on an RTL: the owner's own switch (Stuart's OWRX ADS-B rate); never the default. */
    bool adsb256 = false;
    /** ★ V12 ISM at 2.56 MS/s on an RTL (MeshCom 433.175 beside LoRa-APRS 433.775): the owner's switch; never the default. */
    bool ism256 = false;
    /* ★ V12: there is no DAB+ decoder choice — FAAD2 is the Linux and Mac servers' only one (2026-10-29). An old config's
     *  `dabAacDecoder` / `dabFaad2` keys are ignored on load and dropped at the next save. */
    int  rawIq = 0;               // ★ raw IQ out: 0 off, 1 local only, 2 local + public
    int  rawIqMax = 0;            // ★ total raw IQ listeners at once; 0 = host default
    /** ★ The highest raw IQ rate offered on the local network, in Hz (a one-listener radio only;
     *  the tunnel is always 48 kHz). The full span is offered when the capture rate is within
     *  it — no resampling, no cut-out. 0 = no ceiling. Chosen from the radio's own rates. */
    int  rawIqLanMaxHz = 0;
    int  nbWide = 1;              // ★ wide impulse blanker on the raw capture: 0 off, 1 auto (HF only), 2 on
    int  vfoB = 1;                // ★★ V12 VFO A/B: may listeners add a VFO B? 1 (default) yes, 0 no
    /** Modes and decoders switched off on this receiver, comma separated (e.g. "dab").
     *  ★ Bands say WHERE this aerial is useful; this says WHAT it is useful for. An amplified
     *   attic aerial can be right for FM and wrong for a DAB transmitter two miles away. */
    std::string blockedModes;
    /** See RadioConfig::converterOffsetHz — the up/down-converter in front of the aerial. The
     *  server corrects for it and publishes TRUE RF, so no client ever learns it is there. */
    double converterOffsetHz = 0, converterInputLoHz = 0, converterInputHiHz = 0;

    /** ★★★ CPU GOVERNOR — a SETTING, because the wrong one costs 25% of the machine silently.
     *  Raspberry Pi OS defaults to `ondemand`, which decides how hard to run from how busy each
     *  core looks. That is exactly wrong for this workload: the DSP is spread across every core,
     *  so each one looks half-idle and the governor clocks the whole chip down — 2.4 GHz to
     *  1.9 GHz, measured, at 44°C with no thermal throttling. The work did not grow; every cycle
     *  just took 26% longer, and a job with a real-time deadline started missing it. Parallelising
     *  the load made it SLOWER.
     *  ★ "performance" by default: a receiver serving listeners is not an idle desktop, and the
     *    Pi's power difference is a couple of watts. An owner running on solar can choose
     *    otherwise, which is why it is a setting rather than a hard-coded write. */
    std::string cpuGovernor = "performance";

    int  port = 0;
    bool web = true;
};

/** ★★★ ONE RADIO, INSIDE A SERVER THAT MAY HAVE SEVERAL.
 *
 *  Deliberately holds ONLY what differs per radio. Everything the machine shares — the admin
 *  password, the PIN, where the receiver is, the update schedule — stays in ServerConfig and is
 *  stated once, so it cannot drift between radios.
 *
 *  ★★ IDENTITY IS NOT AN INDEX. Enumeration order changes when a dongle is plugged into a
 *     different socket or a new one is added, and settings that follow the order rather than the
 *     hardware then apply to the WRONG radio — including a locked frequency range, which is the
 *     one that puts a receiver somewhere its owner never agreed to.
 *  ★★ AND THE SOURCE DIFFERS BY DRIVER, measured on the Pi with all three attached: an RTL dongle
 *     and an Airspy HF+ carry USB serials, but an **SDRplay RSP presents no USB serial at all** —
 *     its serial comes from the SDRplay API. So identity is asked of the DRIVER, never of the USB
 *     bus as though that were the single source of truth.
 *  ★ RTL serials are not unique either (stock dongles are all "00000001"), which is what `usbPath`
 *    is for and why `vibeserver --set-rtl-serial` exists. */
struct RadioConfig {
    std::string serial;      // as the DRIVER reports it — empty until the radio is first seen
    std::string driver;      // "rtlsdr" | "sdrplay" | "airspyhf" | "hackrf" (experimental) | "airspy" (R2/Mini)
    std::string usbPath;     // physical socket, e.g. "1-2" — the tie-break when serials collide
    std::string label;       // what the owner calls it; shown to listeners
    /** ★★★ A PIN FOR THIS RADIO ALONE. Empty for almost every server, and empty means "the
     *  machine's own PIN setting decides", exactly as before — so nothing changes for anyone who
     *  never sets one.
     *  ★★ EITHER THIS OR THE SERVER'S MASTER OPENS THIS RADIO; only the master opens the others.
     *     One machine can therefore share some radios freely and reserve another — a club whose
     *     members hold different band allocations gives each the PIN for the radios they may use,
     *     and the committee holds the master (Stuart, 2026-09-23).
     *  ★★ SET AND CHANGED ONLY FROM THE SETUP PAGE, by an admin, and it persists until removed.
     *  ★ A radio with a PIN does not contribute to the coverage this server advertises: a range
     *    nobody can reach should not be drawing people to the listing. */
    std::string pin;
    /** ★★★ WHAT IS ACTUALLY BOLTED TO THIS RADIO. A receiver publishes what the TUNER can do and
     *  never what the ANTENNA can do — and the antenna is what decides whether tuning somewhere is
     *  worth a visitor's time. The Pi's RTL is deliberately unlocked to 1.7 GHz and will honestly
     *  tune there; the aerial will not follow it up, so a visitor who hears nothing concludes the
     *  RECEIVER is broken (Stuart, 2026-08-19: "it sets reception expectations then").
     *  ★★ And the better half: a 300 MHz-rated aerial pulling in a lot of ADS-B is a REASON to
     *     visit, and there was nowhere to say so. The interesting fact about a receiver is often
     *     the aerial, not the dongle.
     *  ★★ PER RADIO, because it describes the hardware — but the setup page can copy it from
     *     another radio, since three radios on one mast is the ordinary case.
     *  ★ Free text, published to strangers. Empty = say nothing at all, which is what almost
     *    every server will do. */
    std::string antenna;
    /** ★★ WHICH AERIAL THIS IS, AS A PICTURE. One of a short fixed set — "vertical", "loop",
     *  "wire", "yagi", "dish", "discone", "whip" — drawn beside the description.
     *  ★★★ A KEY, NOT A GLYPH. Storing the drawing itself would put markup in the config and pin
     *      every client to one rendering; a key lets the phone, the watch and the browser each
     *      draw it in their own idiom, and an UNKNOWN key falls back to the default rather than
     *      rendering nothing. That matters because this list will grow.
     *  ★ Empty = the generic aerial, which is what every existing radio has. */
    std::string antennaIcon;
    /** ★★★ WHAT THE AERIAL COVERS, AND WHAT THE OWNER HAS FILTERED OUT (Stuart, 2026-10-06).
     *  A listener tuned FM on the Pi 2, where an FM band-stop is fitted because the local FM is
     *  strong enough to overload everything else. FM sounded poor and the only explanation was a
     *  note in `antenna` above, which nobody reads — so they blamed the receiver. With these filled
     *  in, both clients say "FM band-stop filter fitted — reception here is deliberately reduced"
     *  the moment someone tunes into it ("that way they don't think the user's SDR or our software
     *  is shit").
     *  ★★ TEXT, IN THE SHAPE `allowRanges` AND `antennaMap` ALREADY USE, so the file stays readable
     *     by the owner and the server never has to understand it — it only carries it:
     *       antennaRanges   "0-300MHz Wideband loop; 144-146MHz 2 m; [B] 430-440MHz 70 cm"
     *       antennaFilters  "bandstop 87.5-108MHz FM band-stop; highpass 1.7MHz"
     *     `[port]` ties an entry to one of the RSP's sockets (antennaList); none = every socket.
     *     The ONE parser lives in src/utils/antennaBands.ts (both clients import it); the setup page
     *     carries a copy, checked against it by scripts/test_antenna_bands.ts.
     *  ★ Empty = nothing shown anywhere, which is every radio that existed before this. Clamped to
     *    800 characters on load, the same figure the parser reads up to. */
    std::string antennaRanges;
    std::string antennaFilters;

    /** ★★ TWO GATES, AND THEY MEAN DIFFERENT THINGS. `enabled` is the owner saying "serve this
     *  radio" (the TUI toggle); `configured` is "I have said what it should do" (its setup tab was
     *  saved). Both must be true to serve. Collapsing them would either put a half-set-up receiver
     *  on air at whatever the defaults happen to be, or lose an owner's settings when they
     *  temporarily take a radio out of service. `enabled` wins: un-ticking a fully configured radio
     *  takes it off the air and KEEPS its settings. */
    bool enabled = true;
    bool configured = false;
    /** ★★★ WHERE THIS RADIO SITS IN THE LISTS PEOPLE SEE — DISPLAY ONLY. The setup tabs, the landing
     *  cards, the directory and the app's picker follow it; NOTHING ELSE DOES. -1 = "where it is in
     *  the array", which is every radio until the owner drags one (Stuart, 2026-10-04).
     *  ★★★ PORTS AND THE PRIMARY STAY ARRAY-BASED. portForRadio() and primaryRadio() read radios[]
     *      order and must never read this: reordering the cards must not move a receiver to a
     *      different port under its listeners, or turn a forwarded router rule onto another radio.
     *      That is exactly why it is a separate number and not a reorder of the array. */
    int  order = -1;

    /** 0 = assigned automatically (portForRadio: base+1+n behind the front door). ★★★ Behind the door it is bound to
     *  127.0.0.1 — this machine only; every listener comes in on the door's port and is handed over (main.cpp,
     *  setBindLocalOnly). That was written here long before it was true: until 2026-11-12 the radios bound 0.0.0.0.
     *  ★ The one exception, logged by the radio itself: a radio whose hand-off socket cannot be made keeps this port
     *    on the network, because it is then the only way in. A pinned port is bound the same way — pinning it no
     *    longer makes a router rule to it work; the door's port is the one to forward. */
    int  port = 0;

    // Everything below mirrors the same field in Config, for this radio alone.
    Mode   mode = Mode::SingleUser;
    double freq = 9'410'000, rate = 2'400'000, lockFreq = 0, lockRate = 0;
    int    gain = -1, lnaState = -1, ifGr = -1, ifAgc = -1;
    std::string demodMode = "am";
    int    dabChannel = -1;              // the mux this radio was left on — see Config::dabChannel
    int    dabSid = 0;                   // ...and the station on it — see Config::dabSid
    double landingFreq = 0;
    int    landingDabChannel = -1;       // ★ a DAB landing station — see Config::landingDabChannel
    int    landingDabSid = 0;
    std::string landingDabService;
    bool   landingAdsb = false;          // ★ V12: land in ADS-B — see Config::landingAdsb
    bool   adsbKeepRunning = false;      // ★ ...and stay in it with nobody here — see Config::adsbKeepRunning
    std::string landingMap;              // ★★★ beta96 the landing map + modes + keep — see Config::landingMap
    std::string landingModes;
    bool   mapKeep = false;
    std::string bgMode;                  // ★★★ b96-bgsplit the background choice — see Config::bgMode
    std::string singleMode;              // ★★★ beta96 the single-mode radio — see Config::singleMode
    int    users = 1;
    /* ★★★ 20, NOT 15 — 15 WAS A RATE NOBODY COULD CHOOSE (2026-09-24). The setup page offers
     *  Full 20 / Half 10 / Quarter 5, but only wrote maxFps (a CEILING), so "Full" meant "no
     *  ceiling" and the engine fell through to this default: every server set to Full ran at 15
     *  and the page's own label was unachievable. The page now writes the rate as well.
     *  ★ 20/10/5 divide 60 exactly (3, 6, 12 repeats), so the client interpolates onto a 60 Hz
     *    display with whole frame repeats — Stuart: "the interpolation has correct figures". */
    /* ★★★ 10, NOT 20, FOR A NEW SERVER (Stuart, 2026-10-20: "the default waterfall rate becomes 10 fps (like
     *  OWRX); 20 is an owner option in setup"). BOTH numbers: maxFps is the ceiling a listener's ask is held
     *  to, so a default rate of 10 under no ceiling would hand every client that asks for 20 its 20.
     *  ★★ NEW ONLY, NO MIGRATION. Both keys have been written on every save for months, so an existing
     *     config keeps whatever it holds (maxFps 0 + fftRate 20 = Smoother · 20). A file holding only ONE
     *     of the two predates that and is read the way the old defaults read it — see legacyFps(). */
    double maxBw = 0, maxFps = 10, fftRate = 10;
    /** ★★★ beta96 b96-setupux "Use the server's frame rate" — true: this radio runs at ServerConfig::fpsDefault (its own
     *  maxFps / fftRate are kept underneath, untouched, for the day the owner picks a value again). ABSENT = false, so an
     *  existing config keeps its per-radio rate: identical behaviour after the update. */
    bool   fpsFollow = false;
    int    uncompressed = 0;
    bool   releaseWhenIdle = false;
    double idleGrace = 300;
    /** ★★★ b101 ALWAYS ON — "Let go after: Never" (Stuart 2026-12-04). Keeps capturing with nobody listening: never
     *  parked, never released (LocalSdrShim::setVibeServerAlwaysOn). Absent = false, so an existing config idles as
     *  before. idleGrace keeps its other meanings (the mode-leave wait, the held session); the page writes 900 with it. */
    bool   alwaysOn = false;
    /** ★★★ WHERE LISTENERS MAY TUNE THIS RADIO. Comma separated, each entry either a named band
     *  ("fm", "air", "mw") or a range in any unit ("87.5MHz-108MHz"). See vibe_bands.h.
     *  ★★ An EMPTY allow list means "everything the hardware can reach", never "nothing" — an
     *  owner who only wanted to block the airband must not take their receiver off the air.
     *  ★ Only meaningful in single-user mode: a locked range IS the constraint in shared mode, so
     *  the setup page does not offer these there (Stuart, 2026-08-08: "blocked bands wont be
     *  needed in shared mode as the locked nature of it is the block/allow"). */
    std::string allowRanges, blockRanges;

    // ★★★ GAIN LIMITS — see the long note on Config, and briefs/BRIEF-admin-gain-limits.md. In the
    //     RADIO'S OWN UNITS: an RTL tuner gain is tenths of a dB, an RSP's is an RF slider
    //     POSITION (higher = more gain — the raw LNA state counts the other way, and storing THAT
    //     would make a "limit" mean its own inverse), an HF+ has no variable gain at all.
    std::string gainLimits;   ///< "88-108:250" in MHz, comma separated. Empty = no limit.
    /** ★ Per-band IF ceiling in kHz, "fm:1200" — the tuner filter may narrow below this but
     *  never widen past it. Same parser and the same "tighter rule wins" as gainLimits.
     *  ✗ DAB, a full-rate raw IQ consumer and ADS-B take the full width regardless. */
    std::string ifBwLimits;
    /** ★★★ THE CEILING BECOMES A SETTING. Same figures, different meaning: with this on, a band
     *  that has a ceiling is FIXED there and no listener may move the gain at all — the sliders
     *  serve as a limiter or as a fixed value depending on this one flag (Stuart, 2026-08-28).
     *  ★★ ONLY CAPPED BANDS LOCK. A band with no rule keeps the full range exactly as today: the
     *     lock changes what a ceiling MEANS, it does not invent one where the owner wrote none. */
    /** ★★★ PER BAND, NOT PER RADIO. This started as one flag for the whole receiver and that was
     *  wrong the moment anyone had two bands worth treating differently — Stuart, 2026-08-28: "I
     *  can lock the gain on FM but allow it to be unlocked but limited for HF." So the lock lives
     *  in its own band list beside the ceilings, and each band answers for itself: FM reads
     *  "RF 7 · IF 25 🔒", HF reads "up to RF 7 · IF 20".
     *  ★★ `gainLock` (the old radio-wide bool) is KEPT as a fallback for configs written by 4.1.47
     *  and 4.1.48, where it meant "every capped band". It applies only while this list is empty,
     *  so an owner who has since set one band is not silently locked on all of them. */
    std::string gainLocks;
    bool        gainLock = false;
    /** ★★ THE SDRPLAY'S SECOND STAGE. `gainLimits` caps the RF (LNA) position because that is what
     *  decides whether the front end overloads; the IF reduction is a separate control and on a
     *  damaged RSP1 clone the RF stage alone is not enough (tgcfabian, via Stuart, 2026-08-28).
     *  ★ Only meaningful with the AGC lock OFF — a locked IF AGC owns this control, so a ceiling
     *    on it would be a number nothing reads. Same band syntax, same parser.
     *  ★★★ THIS IS A GAIN REDUCTION IN dB — 20 is maximum gain, 59 is minimum — which is what the
     *  listener's own slider says ("IF GAIN REDUCTION ... more reduction = less gain") and what the
     *  wire field `ifgr` carries. It was briefly stored as a GAIN POSITION to match the RF ceiling
     *  beside it, and tgcfabian said what that cost: the owner's figure and the listener's figure
     *  described the same stage and could not be compared. The value is the LEAST reduction a
     *  listener may use, so a BIGGER number is a TIGHTER limit — the opposite of every other
     *  ceiling here, which is exactly why it must be labelled as a reduction and not as a ceiling.
     *  ★ NEW KEY, deliberately: `ifGainLimits` held the old meaning, and silently reinterpreting a
     *    number is how a limit comes to do the opposite of what was asked. An old value is ignored
     *    and the owner sets it again, against a slider that now reads in the client's own dB. */
    std::string ifGrLimits;
    /** ★★ THE HACKRF'S SPLIT, PER BAND. A TOTAL does not determine the two stages, so a ceiling is
     *  enough to LIMIT with and not enough to SET with. This is the LNA's share of that total, 0-100
     *  (the VGA takes the rest), and it is read only when gainLock is on. Per band, because the
     *  right split on FM is not the right split on HF. Same band syntax, same parser. */
    std::string gainSplits;
    /** ★★★ THE AIRSPY R2 / MINI's CURVE, PER BAND (Stuart, 2026-09-28): "tie it to one of the gain
     *  curves and limit that and then block any manual gain". A band with a gainLimits entry is held
     *  on this preset curve — 0 = Linearity, 1 = Sensitivity (the `curve` wire field's meaning) —
     *  at a position capped (or, with gainLocks, fixed) by its gainLimits figure (position x 10),
     *  and Free mode, the manual stages and the stage AGCs are refused there. Read only on an
     *  R2 / Mini and only where the band has a ceiling; absent = Linearity. Same band syntax, same
     *  parser. The whole rule: android/app/src/main/cpp/vibe_airspy_limit.h. */
    std::string gainCurves;
    /** ★★★ THE RATE IS PINNED, NOT MERELY CAPPED. `lockRate` is a CEILING — a listener may still
     *  choose anything below it — and on a shared dial that is not enough: dropping from 8 MHz to
     *  2 MHz changes the window for EVERYBODY, and on a damaged radio some rates do not work at
     *  all (Stuart, 2026-08-28). With this on, the dropdown keeps its present meaning for the
     *  OWNER and the listener simply has no choice to make — the same shape a locked centre
     *  already produces, and it reuses the same wire field so the picker hides itself. */
    bool        rateLock = false;
    int         restGain = -1;  ///< returned to at the idle park; -1 = leave it where it is.
    /** ★★★ VIBESDR'S OWN AGC FOR THE DONGLE — not the tuner's, which is unreliable across tuners
     *  and known broken on the RTL-SDR Blog v4, and which this server has never engaged. Ours
     *  measures how close the signal is to railing the ADC and walks the tuner's gain list a step
     *  at a time. `restGain` becomes the STARTING point rather than a fixed value, and the loop may
     *  then use the whole range. OFF by default: it can raise the gain above what the owner set,
     *  and that must be asked for. */
    bool        rtlAgc = false;
    /** ★★ THE TUNER'S IF FILTER FOLLOWS THE ZOOM — an RTL-only setting, and only meaningful on a
     *  free-tuning receiver (a locked-centre owner chooses selectivity with the SAMPLE RATE
     *  instead, decided once at setup). Persisted for the same reason rtlAgc is: it is the
     *  RADIO's setting, and Stuart had to re-enable it "every time i connect". */
     /* ★★★ DEFAULTS ON (2026-09-27). It defaulted to FALSE, which left the tuner's IF filter
      *  WIDE OPEN on every fresh RTL server — the whole capture reaching the mixer. Measured
      *  on a V4 at unchanged gain that is worth 19 dB of SNR, so the out-of-the-box default
      *  was the degraded one, for exactly the novice on a random wire who cannot know the
      *  setting exists. An owner who wants the whole capture now says so per band ('all'
      *  covers the radio) rather than the other way round. */
    bool        tunerBwAuto = true;
    /** For a MANUAL gain: come down when the front end overloads, and go back up when it eases —
     *  never above the gain that is set. ON by default, because there is nothing it can do that the
     *  owner would not have wanted; the only choice it removes is the choice to keep clipping.
     *  ★ The AGC includes this; with rtlAgc on, this is redundant rather than contradictory. */
    int         agcLock  = -1;  ///< 1 = AGC forced on, listener may not turn it off (RSP, HF+).
    bool   rfNotch = false, dabNotch = false, zoomSpectrum = true;   // ★ see the per-radio copy
    bool   sharedExtras = true;   // ★ b101 see the per-radio copy
    bool   autoNotch = false, userNotch = true;   // ★ see the note on the per-radio copy
    vibefm::Defaults fm;                          // ★ Broadcast FM defaults — see Config::fm
    std::string antennaPort;                      // ★ port NAME — see the note in Config
    bool   antennaPortLocked = false;
    std::string antennaMap;                       // ★ per-band aerial list — see the note in Config
    /** ★ The external antenna switch (2026-10-09) — the setup page's JSON, verbatim: {"enabled","host","port","user",
     *  "pass","antennas":[{"name","cmd","state","on","off"}]}. Empty = none. Applied by LocalSdrShim::setAntennaSwitch;
     *  the per-band preset is antennaMap (names) and the lock antennaPortLocked, shared with the RSP's sockets. */
    std::string antennaSwitch;
    /** ★ V12 the owner's NAME for each of the radio's own antenna PORTS (2026-11-03) — {"RX2 (A)":"Discone","Hi-Z":
     *  "Long wire"}, keyed by the port names the driver publishes in hwinfo `antennas`; a JSON object kept as a string, like
     *  antennaSwitch. Normalised on load (android/app/src/main/cpp/vibe_port_names.h: 16 ports, 40-byte names, cleaned).
     *  Per PORT on the radio itself — never the external switch's antennas, which carry their own names. Empty = none. */
    std::string antennaNames;
    /** ★ b101 what each of those ports COVERS and which is PREFERRED, plus the owner's "Switch aerial automatically by
     *  band" toggle (Stuart 2026-12-03) — {"auto":true,"ports":[{"port":"A","covers":"0-200MHz","pref":1},…]}, a JSON
     *  object kept as a string. Normalised on load (android/app/src/main/cpp/vibe_antenna_ports.h). When it has rows they
     *  win over antennaMap's free text; never saved + antennaMap set = auto ON (back-compat). Empty = none. */
    std::string antennaPorts;
    bool   rspHdr = false, rspAmNotch = false, rspExtRef = false;
    // ★ V12 USRP B2xx owner options — see Config::usrpClock. Carried with its neighbours at every copy site.
    std::string usrpClock, usrpTime;
    bool   usrpDcOffset = true, usrpIqBalance = true;
    int    usrpRxBw = 0;
    bool   dcRepair = true;   // ★ b101 "Hide DC spike" — see Config::dcRepair
    // ★ V12 RX888 owner switches — see Config::rx888Randomiser. Carried with its neighbours at every copy site.
    bool   rx888Randomiser = true, rx888Dither = false;
    double rx888Ppm = 0;
    int    rx888AgcTarget = -18;   // ★ b101
    bool   autoStepDown = false;   // ★ b101 RX888 / USRP — see Config::autoStepDown
    // ★ Icom — see the note on Config::icomPort. Carried with its neighbours at every copy site.
    std::string icomPort = "usb", icomAudio = "auto";
    int    icomBaud = 115200, icomCiv = 0, icomScopeSpeed = 0, icomOffDelayMin = 5;
    bool   icomTuneLock = false, icomRfOpen = false, icomTtyOk = false, icomPowerOn = false, icomAutoOff = true;
    bool   dabAgcOverride = true;
    int    dabAgcTarget = -40;
    bool   rfAgc = false;
    bool   rspDabDecim = false;
    int    rfAgcStart = -1;
    int    rspVibeAgc = 0;
    int    agcSet = -999;
    bool   agcSetLock = false;
    /** ★★★ DC ON THE FEEDLINE, REMEMBERED AND ASSERTED. A dongle's bias-T survives whatever set
     *  it — it is a GPIO that stays put for as long as the device has power — so a receiver that
     *  never states a preference inherits one. That is how a V4 came up with its red light on and
     *  4.5 V going out to the antenna, from a Windows tool used hours earlier on another machine
     *  (2026-08-08). Default false, and applied at every start so the answer is never "whatever
     *  the last program left". Same principle as starting at minimum gain. */
    bool   biasT = false;
    /** ★★ THE REST OF THE PROTECTED SET, per radio. These are the controls the admin password
     *  exists to guard — the ones that can leave a receiver broken for the next person — so with
     *  several radios they must be settable per radio and not only on whichever one happens to be
     *  running. -1 / 0 mean "not set": leave the radio's own default alone.
     *  ★ Which of them a radio HAS differs by driver, and offering one that can never apply is
     *    the "control that only works on one radio" fault. The page draws them per driver. */
    /** ★★★ AN UP- OR DOWN-CONVERTER BOLTED IN FRONT OF THIS RADIO, and the reason it is a SERVER
     *  setting rather than a client one.
     *
     *  A converter is physical hardware between the aerial and the tuner: an owner fits one once
     *  and never touches it again, and EVERY listener on this radio is behind it. So the server
     *  corrects for it and publishes true frequencies, and no client — the phone, the watch, the
     *  web client, or anyone else's — ever learns that a converter exists. Correcting in the
     *  client instead would be right for exactly one listener and 125 MHz wrong for every other,
     *  and would put two people on a shared dial in different parts of the spectrum.
     *
     *  ★★★ SIGNED, and one field covers both directions: an up-converter is a down-converter with
     *   a negative LO. A Ham It Up is −125 MHz; an LNB is positive. hardware = wanted − offset, so
     *   a listener asking for 3 MHz sets the tuner to 128 MHz. Applied in ONE place, tuneHw().
     *  ★★ 0 = no converter, which is what every existing radio has and what the parser defaults to.
     *  ★ Deliberately NOT the same control as `ppm`: ppm scales the TUNER's crystal error, while a
     *    converter's LO error is independent of it and does not scale with the tuner. Correcting
     *    one with the other leaves both wrong. */
    double converterOffsetHz = 0;
    /** ★★★ WHAT THE CONVERTER ACTUALLY PASSES, in true RF Hz — the half that decides how far a
     *  listener may tune, and without which the published range is nonsense.
     *
     *  An up-converter is not a bare mixer: it carries a low-pass filter on its input, so only HF
     *  reaches the mixer — which is what stops the whole of VHF folding in on top of it. While the
     *  converter is inline, HF is ALL this radio can hear, because the aerial is behind it. Derived
     *  from the tuner alone a 125 MHz converter on a dongle would publish a range up to 1641 MHz,
     *  every bit of it silent, and a listener who tuned there would conclude the RECEIVER was
     *  broken. So the published range is intersected with this.
     *  ★ hi <= lo means "declares nothing" — the range is shifted but not clamped. That is the
     *    default, and it is what a config written before this existed reads as. */
    double converterInputLoHz = 0, converterInputHiHz = 0;

    int    ppm = 0;             // RTL frequency correction, parts per million
    /** ★★ V12 AUTOMATIC FREQUENCY CORRECTION (android/app/src/main/cpp/vibe_afc.h, docs/v12/AUTO-PPM.md): learn this
     *  radio's clock error from a clean DAB lock and correct it digitally ON TOP of `ppm` (which it never changes).
     *  ★ ON BY DEFAULT, and a config written before it existed reads as ON (Stuart, 2026-11-12: "it plays to our plug
     *    and play ethos") — safely, because nothing is applied until a confident measurement exists (vibe_afc.h's rules). */
    bool   autoPpm = true;
    int    ppb = 0;             // Airspy HF+ calibration, parts per billion
    bool   dabRateBoost = false;   // per radio — see Config::dabRateBoost
    bool   adsb256 = false;    // per radio — see Config::adsb256
    bool   ism256 = false;     // per radio — see Config::ism256
    int    rawIq = 0;              // ★ raw IQ out: 0 off, 1 local network only, 2 local + public
    int    rawIqMax = 0;           // ★ total raw IQ listeners at once; 0 = the host's default
    int  rawIqLanMaxHz = 0;       // ★ LAN raw IQ ceiling in Hz, 0 = none (one-listener radio only)
    int    nbWide = 1;             // ★ wide impulse blanker: 0 off, 1 auto (below 30 MHz), 2 on
    int    vfoB = 1;               // ★★ V12 VFO A/B — see Config::vfoB
    std::string blockedModes;      // per radio — see Config::blockedModes
    int    directSampling = -1; // RTL: 0 off, 1 I, 2 Q; -1 = leave alone (not needed on a V4)
    /** ★★★ AUTOMATIC DIRECT SAMPLING FOR HF — switch the Q branch in below a crossover and back
     *  out above it, so a V3-era dongle covers HF without the listener knowing the trick exists.
     *
     *  ★★ OFF BY DEFAULT, AND IT MUST STAY THAT WAY. Three independent reasons:
     *   1. It changes the radio for EVERYONE listening, like gain and the filters.
     *   2. WE CANNOT DETECT WHETHER THE HF HARDWARE IS THERE. The V3 feeds the Q branch through
     *      a filter and transformer; a bare clone has no HF path at all and will enter direct
     *      sampling and hear almost nothing. Defaulting this on would turn a working receiver
     *      into an apparently dead one below the crossover.
     *   3. On an RTL-SDR Blog V4 it is actively wrong — see the warning the setup page shows.
     *  ★ The V4 has a built-in upconverter (an SA612 at 28.8 MHz into the R828D's triplexed HF
     *    input), so HF already arrives through the tuner WITH gain control. Enabling this there
     *    would bypass the very thing making its HF good. We warn and never lock: an R828D does
     *    not PROVE a V4 — ordinary DVB-T dongles use it too — so refusing would act on an
     *    inference as if it were a fact (Stuart, 2026-09-13). */
    bool   autoDirectSampling = false;
    /** The crossover, in true RF Hz. The R820T/R828D tuner bottoms out around 24 MHz and V3-era
     *  direct sampling is usable from roughly 500 kHz to there, so 24 MHz is the default — but
     *  clone input filters vary, so it is settable rather than baked in. */
    double directSamplingBelowHz = 24e6;

    /** ★★★ DOES THE LANDING PAGE'S SPECTROGRAM — AND THE BAND CONDITIONS — COME FROM THIS RADIO?
     *
     *  ★ ONE SETTING, because they are one measurement. Both are taken from the same wide FFT: the
     *    spectrogram is what that window looked like over hours, and the measured band conditions
     *    are what it can hear right now. A radio that cannot honestly draw one cannot honestly
     *    report the other, so they are never chosen separately.
     *
     *  ★★ ONLY A FIXED-RANGE RADIO CAN ANSWER YES, and that is not a technicality. The
     *     spectrogram is a picture of one window over hours; a radio a listener can retune at will
     *     would contribute a smear with a large hole in it every time somebody used it. Stuart,
     *     2026-08-08: "this only applies to radios with a fixed frequency range not radios that
     *     are single user full radio control mode as those will have large gaps when people are
     *     using them."
     *  ★ And a radio that RELEASES when idle cannot draw one either — it spends its idle time
     *    letting go of the device, which is exactly when the picture would be drawn. If every
     *    radio releases, there is simply no spectrogram, and the page says so rather than
     *    showing an hour of blank. */
    bool   spectrogram = false;

    /** ★★★ PER RADIO, AND IT MATTERS MOST ON THE ONE-LISTENER RADIOS. This used to be a single
     *  machine-wide setting that the page only sent for a LOCKED receiver, so a single-user radio
     *  was always unlimited — which is exactly backwards: a shared receiver has room for everyone,
     *  a one-at-a-time radio is the one somebody can sit on all evening while others wait
     *  (Stuart, 2026-08-08: "no time limits for the single user radios").
     *  ★ 0 = unlimited. Loopback and admin sessions are exempt wherever this is enforced. */
    int    sessionLimitMin = 0;
    /** ★★★ IS THE LIMIT A DEADLINE OR A GUARANTEE? false = HARD, today's behaviour: disconnected
     *  at the limit, always. true = SOFT: you keep the radio PAST the limit until somebody else
     *  wants it, then get 60 seconds' notice.
     *
     *  ★★★ THE PUBLIC ARGUMENT FOR IT, from the Pi's own logs: three days, and not ONE listener
     *      was refused for a busy radio — while the only genuine repeat visitor stopped at 24,
     *      25, 25, 29 and 30 minutes every time and came back. The limit was costing the most
     *      engaged user and protecting nobody.
     *
     *  ★★ HARD IS THE DEFAULT AND STAYS THE DEFAULT ON UPGRADE. An owner who chose 30 minutes
     *     chose it under today's meaning, and a setting must never change what it does underneath
     *     the person who set it. */
    bool   sessionLimitSoft = false;
    /** ★★★ ASK BEFORE TUNING (2026-10-21) — on a SHARED DIAL with more than one listener, a newcomer's tuning is
     *  refused until they have asked in the chat and the room said yes, or nobody answered in 15 s; a "no" holds at
     *  most 5 minutes. Admin outranks everybody, then the longest-connected. OFF by default and on upgrade.
     *  docs/TUNING-ETIQUETTE.md, android/app/src/main/cpp/vibe_tune_etiquette.h. Per radio, like the limit. */
    bool   askBeforeTuning = false;
    /** ★★ V12 BACKGROUND DECODING (vibe_bgdecode.h) — this radio's profiles, as ONE JSON string: the reader here is a
     *  flat key scanner, and a nested array of profiles would let this radio's "freq" be found inside a profile (the
     *  same reason antennaSwitch is a string). Empty = off, which is every radio before this existed. Validated at the
     *  save (overlaps, VFOs outside the window); applied live. */
    std::string bgDecode;
    /** ★★★ V12 THE IDLE DX SCANNER (vibe_dxscan.h): one JSON blob, as bgDecode — {"on","bands","waitMin","raster",
     *  "viewAdmin","proof","gapMin"}. Empty = off (the default per radio). */
    std::string dxScan;
    /** ★★ V12 beta96 SHARE ADS-B WITH FLIGHT TRACKERS (vibe_beast.h, docs/v12/ADSB-FEED.md): one JSON blob, as dxScan —
     *  {"serve","port","open","push","feeds":[{"host","port","on","uuid"}]}. Empty = everything off (the default per
     *  radio). Validated at the save (vibe::beast::parseConfig); applied live. */
    std::string adsbFeed;
    /** ★★ V12 beta96 driver "beast" only: the other receiver's Beast output, "host:port" (vibe_beast.h parseHostPort —
     *  IPv4, [IPv6]:port or a name; no port = 30005). Such a radio has no hardware; ADS-B is its only mode. */
    std::string beastIn;
    /** ★★ driver "tef" only (a TEF6686 receiver over XDR — tef_source.h): its serial device, its audio (icom::makeAudio
     *  spec: "alsa:hw:2,0", "tone", "none") and the FM de-emphasis it is set to at start (50 | 75 | 0 µs). Like a Beast
     *  feed it is named in the config, never detected: a CH340 serial port could be anything. */
    std::string tefPort = "/dev/ttyUSB0";
    std::string tefAudio = "auto";
    int tefDeemph = 50;
    /** ★★ The TEF's RF AGC threshold, the OWNER's front-end setting (Stuart 12-06: "like an SDR's gain") — 0..3 = A0..A3
     *  (FM 92/90/87/84 dBµV, AM 102/99/96/94); -1 = leave the receiver's own. Sent on every (re)connect. */
    int tefAgc = -1;
    /** ★★ The TEF's sound input on its card: the selector item ("Line", "Rear Mic" — tefInput) and the owner's levels
     *  ("Capture Volume=37;Line Boost Volume=0" — tefMixer), set before every capture start (tef_onboard.h). */
    std::string tefInput;
    std::string tefMixer;
    /** ★★ 12-10 THE LINE-IN LEVEL's MODE (Stuart 12-08): "auto" = set by the AUTO SETUP's FM scan (the average station at
     *  −6 dBFS, the loudest under the ceiling — tef_level.h), "manual" = the owner's own slider, "" = never calibrated (Setup
     *  warns). Either way the level itself is tefMixer, set again at every start. tefLevelCal = the auto setup's result in
     *  words (when, the change, the stations) for Setup to show. */
    std::string tefLevelMode;
    std::string tefLevelCal;
    /** ★★ 12-10 AUDIO CLIPPING PROTECTION (on by default): a near-clip drops the capture one step, held while loud, back to
     *  the set level after a quiet minute or at once on a retune; repeat offenders noted for the admin. */
    bool tefClipGuard = true;
    /** ★★ 12-10 the AUTO SETUP's own FM ranges (kFmRanges ids, comma-separated: "fm", "fm,ext"…), apart from the DX Log's
     *  ticks, which it never changes. "" = the main band only (Stuart: OIRT is dead in the UK and doubled the run). */
    std::string tefLevelRanges;

    /** ★★★ DISCONNECT A LISTENER WHO HAS GONE AWAY — minutes of asking for nothing. 0 = OFF, and
     *  off is the default: this is an option for a busy shared receiver, not a policy.
     *
     *  ★★ IT ASKS BEFORE IT ACTS. "No interaction" is not "not listening" — somebody on one
     *     frequency for an hour is the best listener there is and touches nothing, and a forgotten
     *     tab is identical from the server's side. So the listener is asked, and any use of the
     *     radio answers it.
     *  ★★ A DECODER OPEN COUNTS AS USING IT: a WEFAX image takes ten minutes to draw and RTTY runs
     *     for hours. Advanced RDS does not count — it runs passively beside the audio.
     *  ★ 15 minutes is the floor — long enough to hear a block of music on a commercial station
     *    before the ad break (Stuart, 2026-08-19). Shared radios only; a one-listener receiver has
     *    nobody to reclaim it for. */
    int    idleKickMin = 0;
    int    dabScanLabels = -1;   ///< whole-multiplex DAB label scan: -1 build default (off on 32-bit ARM), 0 off, 1 on
    int    dabOwnStation = -1;   ///< ★★ V12 each listener their own DAB station: -1 the benchmark rule (N >= users), 0 off, 1 on
    /** ★★★ KEYS THIS VERSION DOES NOT KNOW, KEPT AS WRITTEN (11.0.10-4, for "Receive beta updates"). A V12 beta
     *  writes settings 11.x has never heard of (an Icom's port, say); an owner who unticks beta and goes back to 11
     *  must find them all again when they tick it once more, so a load + save here never drops one. Raw JSON text:
     *  the key as it appeared between its quotes, and its value exactly as written. Read by fromJson, written back
     *  by toJson after the keys this version owns. Never interpreted. */
    std::vector<std::pair<std::string, std::string>> unknownKeys;
};

/** The whole machine: what every radio shares, plus the radios themselves. */
struct ServerConfig {
    bool configured = false;
    /** ★★★ b101 THE SERVER TAB HAS BEEN SAVED (Stuart, 2026-12-03, after Mac Ha's PineA64). First setup is SERVER → a
     *  radio's tab → Apply: the setup page's own "Save server settings" sets this, and keeps "Apply Changes and Restart"
     *  greyed until it is set AND a radio is set up. A record of the owner's progress only — nothing else reads it, and
     *  it never puts anything on air (that is `configured`, machine AND radio). Live (live_settings.h copyHotServer). */
    bool serverSetUp = false;
    /** ★★★ SIMPLE or FULL — see needsFrontDoor(). Simple is the original plug-in-and-share
     *  receiver; Full is the shared-server product with a landing page and a front door.
     *  ★ Defaults to FALSE so a config that predates the switch stays Simple unless it plainly is
     *    not — the migration below decides that from what the server was ALREADY doing, because a
     *    setting that did not exist cannot have been chosen. */
    bool fullMode = false;
    Sharing sharing = Sharing::Local;
    std::string place, country, locator, lat, lon;   // ★ the SITE — one machine, one location
    std::string name;                                // the machine's name, shown above the list

    // ── ★★★ LISTING THIS MACHINE PUBLICLY, at vibeserver.vibesdr.net ───────────────────────
    //
    // ★★★ MACHINE-LEVEL, NOT PER RADIO, and that is not a detail. A front door holding three
    //     receivers is ONE entry in the directory — it has one address, one location and one
    //     owner — and the listing carries the radios inside it. Putting this on RadioConfig would
    //     have produced three competing entries for one machine, each claiming the same address.
    // ★★ OFF unless the owner says otherwise. Publishing somebody's receiver to the internet is
    //    not a default anyone should arrive at by upgrading.
    bool        dirList = false;
    /** ★ Battery policy for a host with a battery (a phone, a laptop): suspend the server at
     *  `batteryPauseAt` % (0 = never) and resume once back above `batteryResumeAt` %. */
    int         batteryPauseAt = 0;
    int         batteryResumeAt = 40;
    /** The public name. The shareable address is DERIVED from it, exactly as the .local label is
     *  derived from `mdnsName` — one name to think about, not two. */
    std::string dirName;
    /** >0 = a temporary share of that many seconds; 0 = permanent. Stored as the LENGTH the owner
     *  asked for; the absolute end lives in the directory, which is the only clock both sides
     *  can agree on. */
    long long   dirShareSec = 0;
    /** ★★ POCKET IMAGE: bring the tunnel (the listing) back after the box restarts. Off by default —
     *  a portable box powers on Personal unless its owner asked otherwise (Stuart, 2026-10-10). Even
     *  when on, the tunnel starts only once the box has real internet (vibedir::setInternet). Read
     *  only on the pocket image; every other server always resumes, exactly as before. */
    bool        dirResume = false;
    /** ★★ "Start the tunnel again after a reboot" (Stuart, 2026-10-16) — every server this setup page configures.
     *  1 = the listing (and its tunnel) comes back after the MACHINE restarts; 0 = it powers on unlisted.
     *  -1 = never chosen: the front door settles it at start (Portable: the old dirResume, so off; everywhere
     *  else on — what those servers always did) and writes it back. dirResume stays only as that carry-over. */
    int         tunnelResume = -1;
    /** ★★ "Update this server's location as I move about" (Stuart, 2026-10-11). Off by default. On: the
     *  front door looks up the NEAREST LARGE POPULATION CENTRE (or a general region) as the machine moves
     *  and every listener, map and listing sees that instead of the home location — see moveloc.h. */
    bool        locFollow = false;
    /** ★★ b101 ON TOUR (Stuart 12-02) — where this server NORMALLY lives, beside the location above. Empty = the location
     *  above is home. Sent to the directory only, which lists the server "On tour · home <country>" while its published
     *  square is more than 25 km from home (coarse squares, directory/src/tour.js). ★★★ NEVER published: not in
     *  vibeserver.json, the landing page, the directory listing or any public endpoint — only its country, while away. */
    std::string homeLocator;
    /** ★★ b101 the owner's "list it as On tour" switch — on tour whatever the distance (a club station at a rally). */
    bool        onTour = false;
    /** ★★ An address the owner already has — DDNS, a port forward, a reverse proxy. Empty means
     *  "make one for me", which is the Cloudflare Quick Tunnel path and needs cloudflared on the
     *  machine. Offering both matters: a tunnel is the only option that works behind CGNAT, and a
     *  DDNS owner should not be forced through somebody else's edge. */
    std::string dirPublicUrl;
    /** ★★ "Also give it a vibesdr.net address (name.vibeserver.vibesdr.net)" — for a listing at the owner's OWN address
     *  only (2026-11-12, a tester with his own domain). true = as every server always had it; false = the directory
     *  links straight to dirPublicUrl and serves no alias (directory/migrations/0009-alias.sql). Meaningless on the
     *  tunnel — the alias is how a tunnel is reached — so it is never sent there. */
    bool        dirAlias = true;
    /** ★★★ THE OWNER'S STANDING MESSAGE ON THE LANDING SCREEN — house rules, a donation link, or
     *  an explanation of behaviour that looks wrong and is not. Stuart's own case: the demo drops
     *  to 5 fps when idle, which is deliberate and reversible in the menu, but to a first-time
     *  visitor it reads as a struggling server (2026-08-19).
     *
     *  ★★★ THIS IS NOT `notice` / vibe_notice, AND MUST NOT BE FOLDED INTO IT. That one takes a
     *      lifetime in MINUTES, is drawn over the RECEIVER once you have connected, and is
     *      dismissible — it answers "something is happening right now". This is permanent, sits on
     *      the LANDING screen before you commit, and is part of the page. Sharing one field would
     *      mean a donation link that expires, or a maintenance warning nobody can dismiss.
     *
     *  ★★ PER MACHINE, not per radio: it is typed on the setup page's SERVER tab, the one tab with
     *     no radio behind it (Stuart, 2026-08-19: "that would live under the server tab").
     *
     *  ★★★ THE LINK IS A SEPARATE FIELD ON PURPOSE. A donation link is the stated use, so this
     *      WILL carry URLs — and it is owner-authored text rendered to strangers by every client
     *      we ship. Linkifying inside the message means parsing owner text into markup, which is
     *      stored XSS on every VibeServer in the world the first time it is got wrong. A discrete
     *      URL needs no parsing, and the SCHEME IS CHECKED AT BOTH ENDS — a `javascript:` href is
     *      the whole vulnerability, and validating only where it is typed means the next client to
     *      render it is the one that ships the hole.
     *
     *  ★★★ V12 (Stuart, 2026-11-12): **bold** AND *italic* ARE ALLOWED — AND NOTHING ELSE. "Italics
     *      etc are fine but I don't want scripts that could potentially harm users being hosted on
     *      VibeServers." The server still stores and serves the text EXACTLY AS TYPED, JSON-escaped,
     *      and never interprets it. Each client runs it through ONE tokenizer
     *      (src/utils/landingMarkup.ts — the web client and the app import it; the directory page
     *      carries a tested port) which splits it into plain-text spans with two flags. The web
     *      escapes every character of every span and the only tags it can emit are <b> and <i>; the
     *      app nests <Text> styles. So an owner can make words bold or italic but cannot get a tag,
     *      attribute, entity or URL onto anyone's page — `<script>`, `**<img onerror>**` and a typed
     *      `</b>` all arrive as text (scripts/test_landing_markup.ts). Still NO links in the prose
     *      and NO HTML: both would mean parsing owner text into markup, which is the hole above. */
    std::string landingMessage;
    std::string landingLinkUrl;      ///< http/https only, enforced on save AND on render
    std::string landingLinkLabel;    ///< what the link says; falls back to the URL's host
    std::string otherServers;        ///< ★★★ "Other servers I host": a JSON list as text, "" = none (vibe_other_servers.h)
    bool        mdnsAdvertise = true;
    std::string mdnsName;
    std::string pin, adminPass;
    int         sessionLimitMin = 0;
    int         updateSrvHour = -1, updateSrvDay = -1;
    int         updateAllHour = -1, updateAllDay = -1;
    int         adminIdleMin = 30;
    std::string cpuGovernor = "performance";
    /** ★★★ b101 "Reduce Decoder Load when system gets warm" (Setup › CPU, beside the governor; Stuart 2026-12-03). OFF by
     *  default: "most OSes manage their temps just fine and will slow the CPU down before cooking … This just gives owners
     *  total control if they are finding their devices are warming up too quickly for the OS to react before shutting
     *  down." Ticked: at/above heatShedC on the CPU sensor, background decoding sheds (depth first, then VFOs) and the
     *  benchmark and scheduled updates wait; back 5 °C below (vibe_thermal.h). Applied LIVE (live_settings.h). */
    bool        heatShed = false;
    int         heatShedC = 90;
    /** ★★★ ONE CHOICE FOR THE MACHINE. Opus or uncompressed is about what this server's UPLINK can
     *  carry, and the uplink is shared by every radio on it — asking per radio invited three
     *  answers to a question that has one, and three ways to get it wrong (Stuart, 2026-08-08:
     *  "only one selection Opus applies to all radios doesnt need to be every radio").
     *  ★ RadioConfig::uncompressed is kept only so an older file still loads; the machine value is
     *    what is applied. */
    int         uncompressed = 0;
    /** ★★★ beta96 b96-setupux THE MACHINE'S FRAME RATE (Stuart 11-26: "a machine-wide default on the server tab … AND a
     *  per-radio override beside the sample rate" — 20 fps for 2 MS/s RTLs, 5–10 for a 56 MS/s B210). The waterfall rate
     *  (maxFps = fftRate) every radio with RadioConfig::fpsFollow runs at. 10 = the new-server default (2026-10-20). A radio
     *  WITHOUT fpsFollow keeps its own maxFps / fftRate exactly as before — and every radio saved before beta96 has no
     *  fpsFollow key, so an upgrade changes no radio's rate. Applied in effectiveFor (the one flatten every path uses). */
    double      fpsDefault = 10;
    /** ★★★ THE SPECTRUM SLOWDOWN WHEN NOBODY IS LOOKING, and it belongs to the MACHINE: it is
     *  about the CPU and the uplink this server has, both of which are shared by every radio on
     *  it. Not to be confused with RadioConfig::releaseWhenIdle, which hands a DEVICE to another
     *  program and is per radio by nature (Stuart, 2026-08-08: "This is the spectrum slowdown and
     *  not the radio releasing when not in use, that one needs to stay per radio"). */
    /** ★★★ Reverse proxies whose X-Forwarded-For we believe — comma separated, addresses or
     *  CIDRs ("127.0.0.1, 10.0.0.0/8"). EMPTY BY DEFAULT and empty means "read no headers":
     *  the header is client-supplied text, so trusting it from anyone would let a stranger forge
     *  any address and walk through the ban list. Behind a proxy WITHOUT this, every listener
     *  shares the proxy's address — one ban hits them all. See vibe_proxy.h. */
    std::string trustedProxies;
    /** ★★★ ONE RADIO PER ADDRESS — may a single address hold several of this machine's radios at
     *  once? TRUE (the rule enforced) BY DEFAULT, and absent means true, because the default has to
     *  be the safe one: it exists because a visitor took BOTH single-user radios of the public demo
     *  by opening a tab on each, which is one person occupying a whole receiver site.
     *
     *  ★★ TURNING IT OFF IS REASONABLE ON A PRIVATE SERVER and unwise on a public one — the setup
     *  page says so. It also has a legitimate FALSE POSITIVE that costs nothing to allow for: an
     *  Apple Watch tunnels through its paired iPhone, so the pair share ONE address and count as one
     *  listener even though they are two devices in one hand (found by ff-mish, GitHub #21).
     *
     *  ★ IT LIVES BESIDE trustedProxies DELIBERATELY, because the two interact: behind a proxy that
     *  is not named above, EVERY listener arrives as the proxy — so this rule would refuse everyone
     *  after the first. If you must run a proxy without naming it, this is the switch to turn off.
     *
     *  ★★★ SUPERSEDED BY maxRadiosPerIp, and kept because older builds read it. A switch could only
     *  say "one" or "as many as you like", and both are wrong for a comparison site: Stuart put a
     *  V4 and a V4L on the same antenna precisely so a visitor could hear one against the other,
     *  which needs TWO — while still not letting one address take all four (2026-08-26). */
    bool        oneRadioPerIp = true;
    /** ★★★ HOW MANY OF THIS MACHINE'S RADIOS ONE ADDRESS MAY HOLD AT ONCE. 1 = the old rule, and
     *  the default. 0 = no limit. 2 is the A/B case: hear this dongle against that one, on the
     *  same aerial, without being able to occupy the whole site.
     *
     *  ★★ It carries the old switch forward rather than replacing it: absent `maxRadiosPerIp` with
     *  `oneRadioPerIp` true reads as 1, false as 0, so no existing config changes meaning. On save
     *  BOTH are written — the bool as `cap != 0` — so a downgrade lands on the enforced rule rather
     *  than silently opening the server up. An older build cannot express "2", and 1 is the safer
     *  of the two answers it can give.
     *
     *  ★ The false positive from the note above still applies and still costs nothing: a watch
     *  tunnelling through its paired phone shares one address. */
    int         maxRadiosPerIp = 1;
    /** ★★★ HOW MANY DECODERS THE MACHINE RUNS AT ONCE — RTTY/NAVTEX/WEFAX/SSTV/time signals, and
     *  FT8+FT4 counted as one — across EVERY radio, because the CPU is the machine's (B6). 0 = the
     *  default for this hardware (LocalSdrShim::decoderDefaultMax). The first-setup benchmark
     *  measures each decoder here and writes its recommendation into this field; the owner can
     *  change it on the setup page, the admin page or in the app. */
    int         decoderMax = 0;
    /** ★★ V12 THE RTTY SKIMMER'S SEARCH WORKERS (docs/v12/RTTY-SKIMMER.md §3): how many signals have their settings
     *  searched for at once. 0 = the default — the benchmark's figure on a fresh setup, else this hardware's class
     *  (vibe::rttySkimDefaultWorkers: Pi 2 / R36S 1, Pi 4-5 2, PCs and Macs 4). The owner can change it. */
    int         rttySkimWorkers = 0;
    /** ★★★ b97-cpu-budget THE OWNER'S BACKGROUND PRIORITY LIST (vibe_bg_budget.h): the box's background modes, top first,
     *  comma-separated item keys ("<serial>:<decoder>@<kHz>", "<serial>:keep" — one per background VFO / kept mode across
     *  every radio). Under load the LOWEST sheds first (depth, then modes, then the VFO). MACHINE-level: one list for every
     *  radio. "" = the default order (by kind: Band skimmers first, pictures last). Written only by the Setup page's own card
     *  (sdr-change "bgorder"); the full settings save keeps what is on disk. */
    std::string bgPriority;
    /** ★★ V12 THE GALLERY (vibe_gallery.h): what the decoders heard — background decoding's, and a listener's own
     *  unless `gallerySaveLive` is off. MACHINE-level: one directory every radio writes into, under the data dir.
     *  `galleryMb` is the owner's size (the setup page shows the disk's free space beside it); when full, the OLDEST
     *  items go. 0 = keep nothing. `galleryPublic`: everyone may read it (Stuart's default) — off, only the owner. */
    int         galleryMb = 100;
    bool        galleryPublic = true;
    bool        gallerySaveLive = true;
    /** ★★ V12 beta94 THE COMMUNITY MAP (docs/v12/COMMUNITY-MAP.md): "Share to the VibeSDR community map" — MACHINE-level, the
     *  owner's choice, OFF by default. On: aircraft, ships, DSC, NAVTEX and NDB this server heard are offered at
     *  /vibeserver/community.json, and the directory lists the server as a contributor. A PIN or a private gallery still
     *  rules (vibe_community.h). */
    bool        communityMap = false;
    /** ★★ V12 beta98 MAPS AND GALLERY ON THE LANDING SCREEN AND THE DIRECTORY (Stuart 11-28) — MACHINE-level, one setting
     *  and its "Where?" (vibe_landing_viewers.h holds the rule). `landingLinks`: "off" · "maps" · "maps+gallery" (default:
     *  today's behaviour, both buttons on the landing where there is something to show). `landingLinksWhere`: "landing" ·
     *  "landing+directory" (the VibeSDR.net directory links straight to them; default off). The gallery needs
     *  galleryPublic as well. Unknown words read as the defaults. */
    std::string landingLinks = "maps+gallery";
    std::string landingLinksWhere = "landing";
    /** ★ The modes the owner leaves OUT of the community map (comma-separated: adsb acars vdl2 hfdl ndb vor ais dsc navtex
     *  sondes aprs mesh). "" = every mode this server runs (the default). */
    std::string communityOff;
    /** ★★ V12 beta96 SERVER-LEVEL AIRCRAFT FEEDS (vibe_feeds.h, docs/v12/ADSB-FEED.md — Stuart 11-26: "feeds are NOT
     *  radios"): a JSON list of sources [{"fmt":"beast"|"sbs","dir":"connect"|"listen","host","port","label","name"}] that
     *  feed the machine's shared aircraft table. Owned by the front door (or a Simple server's one process). "" = none.
     *  A Beast feed RADIO from b96-adsbfeed (driver "beast") is migrated into this on load (migrateAircraftFeeds). */
    std::string aircraftFeeds;
    /** ★★ V12 beta96 THE SERVER-LEVEL FLIGHT-TRACKER HUB (vibe_beast.h Config as JSON): the local Beast output and the push
     *  destinations, fed by every radio's own ADS-B and every ADS-B feed source. Each radio's old RadioConfig::adsbFeed is
     *  merged into this on load (duplicates by host:port kept once) and cleared. "" = off. */
    std::string adsbShare;
    /** ★★ V12 beta96 THE STANDALONE AIR & SEA MAP's limits (vibe_airsea_viewers.h — Stuart 11-26: "so people on limited or
     *  sketchy connections can host it"). `mapViewers`: how many may have the map open at once (0 = no limit; default 20),
     *  counted by the viewer's own ticket, not its address (accurate behind one router). `mapTimeMin`: how long one address
     *  may keep it open (0 = no limit, the default) — a turn lapses after an absence as long as the limit, as a radio's. */
    int         mapViewers = 20;
    int         mapTimeMin = 0;
    /** ★★ b101 LIVE NOW's limit (android/app/src/main/cpp/vibe_gallery_live.h — Stuart 12-04, "like the map"): how many may
     *  watch an item being received at once, across the whole server (0 = no limit; default 10). Counted machine-wide by
     *  open viewer sockets; a viewer past it is told "Live view full — try again shortly" and can still browse the saved
     *  items. Viewers take no radio and are never counted as listeners. */
    int         galleryLiveViewers = 10;
    /** ★★ V12 beta90 PSK REPORTER (android/app/src/main/cpp/vibe_spot_report.h, docs/v12/PSK-REPORTER.md) — MACHINE-level,
     *  beside Background Decoding on the setup page: every radio's digital spots go to PSK Reporter under ONE receiver
     *  callsign. OFF by default; nothing is sent without `pskrCall`. `pskrAntenna` is free text ("" = each radio's own
     *  port name, else its antenna description). The grid is the server's own location (`locator`, else lat/lon).
     *  `wsprnetOn`: the second switch, "Also send WSPR spots to WSPRnet" (WSPR spots only), OFF by default. */
    bool        pskrOn = false;
    std::string pskrCall;
    std::string pskrAntenna;
    bool        wsprnetOn = false;
    /** ★ WSPRnet's own callsign (Stuart 2026-11-21) — "" = the PSK Reporter name when that is a callsign. ≤ 15. */
    std::string wsprnetCall;
    /** ★★ 12-10 PSK REPORTER'S OWN 24 h TOTALS (vibe_spot_report.h OwnStats; docs/v12/PSK-REPORTER.md "Own totals"): once an
     *  hour ask PSK Reporter for this receiver's report and country totals, so the gallery's PSK REPORTER tab can show them
     *  outside the top 50. OFF by default (~1.6 MB an hour from PSK Reporter; only the totals are kept, for 24 h). Needs pskrOn. */
    bool        pskrStatsOn = false;
    /** ★★ V12 beta90 DMR ID → CALLSIGN (vibe_dmr_id.h, docs/v12/DMR-ID.md): look each new DMR ID up once at RadioID.net
     *  for the DV ID box (amateur bands only). OFF by default — RadioID's policy asks approval for public-facing use. */
    bool        dmrIdLookup = false;
    int         port = 0;      // the ONE port that leaves the machine
    bool        web = true;
    std::vector<RadioConfig> radios;
    /** ★★★ Top-level keys this version does not know, kept as written — see RadioConfig::unknownKeys. */
    std::vector<std::pair<std::string, std::string>> unknownKeys;
};

/** ★★★ READS BOTH FORMATS. A file with no `radios` array is today's single-radio config, and is
 *  migrated into a one-entry list — enabled AND configured, because it is a receiver that is
 *  already working and must not be taken off the air by gaining a gate it never had. */
bool loadServer(const std::string& path, ServerConfig& cfg, std::string& err);
/** ★ True when a radio's PIN would be swallowed by the master's sweep — see the .cpp for why that
 *  is a trap rather than a tidiness rule. Exposed so the setup page can say so BEFORE the save. */
bool pinCollidesWithMaster(const ServerConfig& cfg, const std::string& radioPin);
bool saveServer(const std::string& path, const ServerConfig& cfg, std::string& err);
/** ★★ Load the config, or — if it is missing, empty or unreadable — the last good copy that saveServer
 *  kept beside it (config.json.bak). `usedBackup` says which. False when neither can be read. */
bool loadServerOrBackup(const std::string& path, ServerConfig& cfg, std::string& err, bool& usedBackup);
std::string toJson(const ServerConfig& cfg);
bool fromJson(const std::string& json, ServerConfig& cfg, std::string& err);

/** ★★★ DOES THIS MACHINE NEED A FRONT DOOR? It is the SIMPLE/FULL switch that decides — NOT how
 *  many radios are attached, which is what this first tried and got wrong.
 *
 *  ★★ THE TWO MODES ARE DIFFERENT PRODUCTS, and Stuart put it best (2026-08-08):
 *
 *      SIMPLE is "more akin to Spy Server / rtl_tcp — designed for speed and ease of use,
 *      primarily for a user to quickly hook up a radio to a device and share it on the local
 *      network. Like it already did." Plug in, press start. No front door, no extra process, the
 *      receiver on the port it has always been on. This is what people love and it must not move.
 *
 *      FULL is "more akin to UberSDR / OWRX — a full server interface". Locked ranges, many
 *      listeners, a landing page, admin. That is worth a front door EVEN WITH ONE RADIO, which is
 *      exactly what the demo Pi has been running all along: one RSP, 2.8-10.8 MHz locked, 30
 *      listeners.
 *
 *  ★ So the radio count decides nothing. A Full single-radio server gets the front door; a Simple
 *    three-radio server does not.
 */
bool needsFrontDoor(const ServerConfig& cfg);
/** ★★ V12 beta96 a Beast feed radio → a server-level source; per-radio flight-tracker settings → the server-level hub.
 *  Idempotent; true when it changed something (vibeserver_config.cpp). */
bool migrateAircraftFeeds(ServerConfig& c);

/** ★★★ AN OWNER-SUPPLIED LINK, MADE SAFE TO PUT IN AN href. Returns the URL, or "" if it is not
 *  something we are willing to render.
 *
 *  ★★★ THE SCHEME IS THE WHOLE POINT. `javascript:` (and `data:`) in an href executes when a
 *      visitor clicks it, on a page served by somebody else's receiver — so this is not a tidiness
 *      check, it is the boundary between "the owner wrote a donation link" and "the owner can run
 *      code in every listener's browser". http and https only, nothing else, ever.
 *  ★★ Applied when the config is READ, not only when it is saved: a config file can be edited by
 *     hand, restored from a backup, or written by an older build that had no check. Whatever the
 *     source, what reaches a client has passed through here.
 *  ★ Also rejects control characters and quotes outright rather than escaping them — there is no
 *    legitimate URL with a newline in it, and a value we cannot vouch for is not worth rendering. */
std::string safeLinkUrl(const std::string& url);

/** ★ May this radio drive the landing page's spectrogram? Fixed window, not released when idle,
 *  and actually being served. See RadioConfig::spectrogram for why each of those matters. */
/** ★★ THE OLD DEFAULTS, FOR A FILE THAT SAVED ONLY ONE OF THE TWO RATES (the 10-fps default, 2026-10-20).
 *  Before then an absent maxFps meant 0 (no ceiling) and an absent fftRate meant 20 — so a file holding just
 *  one of them keeps meaning what it meant. Neither present = a new radio: the new defaults (10 / 10) stand.
 *  Pure, so test-config-radios proves it. */
inline void legacyFps(bool hadMaxFps, bool hadFftRate, double& maxFps, double& fftRate) {
    if (hadMaxFps == hadFftRate) return;
    if (!hadMaxFps) maxFps = 0;
    if (!hadFftRate) fftRate = maxFps > 0 && maxFps < 20 ? maxFps : 20;
}
bool canDrawSpectrogram(const RadioConfig& r);

/** Which radio draws it, or -1 when none can — which is a real answer, not a failure. */
int spectrogramRadio(const ServerConfig& cfg);

/** ★★★ WHICH RADIO ANSWERS ON THE MACHINE'S MAIN PORT — only meaningful in SIMPLE mode.
 *  In FULL mode the front door has that port and no radio is special, so this returns -1's
 *  meaning by construction: nothing to single out.
 *  ★ Kept because the GUI builds (macOS, Android) still offer Simple. The first one that is both enabled and
 *  configured. Returns -1 when none is ready — a real state, and not an error: the machine still
 *  runs and serves the setup page, which is where the owner goes to make one ready.
 *  ★ For every existing single-radio install this is radio 0, so nothing moves. */
int primaryRadio(const ServerConfig& cfg);

/** The port a given radio listens on. ★ DETERMINISTIC, from the radios[] ORDER — not from
 *  detection order, and not assigned and written back. Detection order changes when a radio is
 *  busy or unplugged; a stored port that is recomputed differently each boot would move receivers
 *  between addresses under their listeners. The primary always takes the machine's own port so a
 *  single-radio server keeps answering exactly where it always has. */
int portForRadio(const ServerConfig& cfg, size_t index);

/** ★★ THE ORDER RADIOS ARE SHOWN IN — indices into cfg.radios, sorted by RadioConfig::order
 *  (an unset order counts as the radio's array index), STABLE so equal keys keep array order.
 *  ★ Display only. See RadioConfig::order for why ports and the primary never consult it. */
std::vector<size_t> displayOrder(const ServerConfig& cfg);

/** ★★ A SERIAL WE WILL PUT IN A FILE NAME OR HAND TO systemctl. The SAME alphabet
 *  vibeserver-radios' valid_serial() enforces: ^[A-Za-z0-9_:][A-Za-z0-9._:-]{0,63}$ — so a serial
 *  this accepts is one the reconcile will actually start, and nothing with a slash, a space or a
 *  leading '-' ever reaches either.
 *  ★★ A radio whose OWN serial does not fit (an Icom's "IC-7300 03001234") is not refused here — it is
 *     given one that does by vibe::configSerial (vibe_serial.h) in detectRadios() and on config read. */
bool validSerial(const std::string& serial);

/** ★★★ THE SETUP PAGE'S "SOMETHING CHANGED ON THE USB BUS" ACTIONS, as pure edits of the config so
 *  they are tested without a server (test-config-radios). The caller re-reads the file, applies
 *  this, writes it back — the same read-modify-write every other writer here follows.
 *    remove  — delete the entry. Its settings go with it; that is what the owner asked for.
 *    pause   — enabled = false. EVERY setting kept; the reconcile stops its unit.
 *    resume  — enabled = true.
 *    replace — re-point the entry at `newSerial` (usbPath cleared: the old socket no longer means
 *              anything) and keep every other setting. Same driver only.
 *    add     — append {serial, driver, label}, enabled but NOT configured, exactly as the TUI's `d`
 *              and the Mac app adopt a radio: it goes on air once its tab is saved.
 *  ★ Refuses (false + err) rather than guessing: an unknown serial, a new serial already in the
 *    config, a driver mismatch on replace. */
bool applySdrChange(ServerConfig& cfg, const std::string& action, const std::string& serial,
                    const std::string& newSerial, const std::string& newDriver,
                    const std::string& newLabel, std::string& err);

/** ★ Give the listed serials display positions 0..n-1 in that order; any radio not listed keeps
 *  its relative place after them. False + err for an unknown or repeated serial. */
bool setDisplayOrder(ServerConfig& cfg, const std::vector<std::string>& serials, std::string& err);

/** Flatten the shared settings and one radio's settings into the Config a single VibeServer
 *  process consumes. ★ This is what makes process-per-radio cheap: the existing single-radio code
 *  never learns that it has siblings. */
/** A label with any trailing hardware serial removed — what strangers should see. The setup and
 *  admin pages use the stored label, serial and all, because telling two identical dongles apart
 *  is the whole reason it is there. */
std::string publicLabel(const std::string& in);

/** ★★★ A SHORT, STABLE, OPAQUE NAME FOR A RADIO — so a serial never appears in a URL. Links were
 *  /r/240513CA60/, which puts the owner's hardware identity in the address bar, in browser
 *  history, in bookmarks and in any link a listener shares. Derived from the serial, so it is the
 *  same on every process and across restarts without anything to store.
 *  ★ Not a secret and not trying to be: it identifies a radio to a router. It simply is not the
 *    serial. */
std::string radioId(const std::string& serial);

/** ★★ 12-10 the TEF level fields a live patch carries (tefMixer, tefLevelMode, tefLevelCal, tefClipGuard) into a radio's
 *  entry — the auto setup persists its result from the radio's own process (main.cpp's persist handler). Only what the
 *  patch names is touched. */
void tefLevelFromPatch(const std::string& patch, RadioConfig& r);
Config effectiveFor(const ServerConfig& srv, const RadioConfig& radio);

/** ★★★ beta96 b96-setupux THE FRAME RATE THIS RADIO RUNS AT — the machine's (fpsDefault) when it follows the server, else
 *  its own (fftRate held under its maxFps ceiling, as the engine runs it). Pure, so test-config-radios proves it, and hwinfo
 *  publishes the same answer (`fpsEff`). */
inline double effectiveFps(const ServerConfig& srv, const RadioConfig& r) {
    if (r.fpsFollow) return (srv.fpsDefault >= 1 && srv.fpsDefault <= 60) ? srv.fpsDefault : 10;
    const double rate = r.fftRate > 0 ? r.fftRate : 10;
    return (r.maxFps > 0 && r.maxFps < rate) ? r.maxFps : rate;
}

/** Read `path`. Returns false and leaves `cfg` untouched if the file is absent or unreadable;
 *  a malformed file is reported in `err` and treated as absent — a receiver must not stay
 *  offline because one value is wrong. */
bool load(const std::string& path, Config& cfg, std::string& err);

/** Serialise to JSON. Stable key order, so a diff of two saved configs is readable. */
std::string toJson(const Config& cfg);

/** Parse JSON into `cfg`. Unknown keys are ignored (forward compatibility); absent keys keep
 *  whatever `cfg` already holds, so this doubles as a PATCH. */
/** @param validate run the whole-config coherence rules (multi-user needs a lock, a configured
 *  server needs an admin password, ...). TRUE for the setup page, which is submitting a complete
 *  configuration and must be told when it is contradictory.
 *  ★★ FALSE for a LIVE ONE-FIELD PATCH — saving the RF gain an admin just set must not be
 *     refused because some UNRELATED part of the running config would not pass the setup page's
 *     rules. It did exactly that: a server started from the command line is marked configured by
 *     the migration rule but has no admin password, so every gain save was rejected with a
 *     message about admin passwords. A patch cannot fix a field it does not mention. */
bool fromJson(const std::string& json, Config& cfg, std::string& err, bool validate = true);

/** Write atomically: temp file in the same directory, fsync, rename. ★ A half-written config is
 *  read at every boot, so the failure mode of a naive write is a receiver that will not start. */
bool save(const std::string& path, const Config& cfg, std::string& err);

/** The default location. Overridable for tests and for a non-root run. */
const char* defaultPath();
#ifdef _WIN32
/** ★ Windows: the folder that holds the config and everything else the server keeps (%ProgramData%/VibeServer). */
const std::string& defaultDir();
#endif

/** ★ The mDNS label derived from a friendly name — lowercased, ASCII, hyphenated, trimmed.
 *  DERIVED IN ONE PLACE ONLY. The setup page shows the user what their name becomes, and the
 *  responder claims it; if those two derive it separately they drift, and the address the owner
 *  was shown stops being the address that works. */
std::string mdnsLabel(const std::string& friendlyName);

/** Is "dab" in a blocked-modes list ("wfm,dab", any case, comma/semicolon/space separated)? */
bool dabBlocked(const std::string& blockedModes);
/** ★★★ BLOCKING DAB REMOVES THE DAB LANDING STATION (Stuart, 2026-09-28). Clears the three
 *  landing fields when "dab" is blocked and returns true if it did. Called by EVERY reader
 *  (Config, RadioConfig, and the flatten the worker reads), so a config that says both can never
 *  land a listener on DAB — the page's sentence is the courtesy, this is the rule. */
bool dropBlockedDabLanding(const std::string& blockedModes, int& ch, int& sid, std::string& service);

/** ★ An Icom's "Switch off after" (icomOffDelayMin): exactly the dropdown's choices — 0 (Instant), 1, 5, 10, 15, 30,
 *  60 minutes. Anything else (a hand-edited file, an old client) is read as the default, 5. */
inline int icomOffDelayValid(int m) {
    switch (m) { case 0: case 1: case 5: case 10: case 15: case 30: case 60: return m; default: return 5; }
}

} // namespace vsconfig
