// A flat C API over the C++ core, so Swift can drive it without C++ interop.
//
// Swift can import C headers directly and cheaply; C++ interop is still fiddly (name mangling,
// std::string, exceptions). One narrow C surface keeps the GUI ignorant of the core's internals
// and — more importantly — keeps the core ignorant of the GUI. The CLI, the menu-bar app and a
// future Pi daemon all call THIS, so behaviour cannot drift between them.
//
// Nothing here is macOS-specific.
#ifndef VIBESERVER_API_H
#define VIBESERVER_API_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** ★ How a NETWORKED listener may get raw PCM instead of Opus. ★★ THIS SETTING DOES NOT
 *  APPLY TO LOOPBACK AT ALL: the host's own browser ALWAYS gets uncompressed audio, in
 *  every mode including OFF. Every reason to compress is a bandwidth reason, and a client
 *  on 127.0.0.1 crosses no network — so there is nothing for the operator to ration and
 *  nothing for this enum to decide. Anything with a network hop, LAN included, obeys it.
 *  ★ The distinction between CHOICE and COMPAT is who decides, not what is possible: both
 *  serve raw PCM, but only CHOICE puts a control in front of the listener. COMPAT exists so
 *  an operator can keep the safety net for old browsers WITHOUT advertising a 187 KB/s
 *  option to everyone who opens the audio menu. */
typedef enum {
    VS_UNCOMP_OFF    = 0,  // never; a client that cannot decode Opus is refused with a reason
    VS_UNCOMP_CHOICE = 1,  // listener may switch it on from the audio menu (defaults to Opus)
    VS_UNCOMP_COMPAT = 2,  // automatic fallback only — no control is shown to the listener
} VsUncompressedAudio;

/** Everything set before a start. Zero-initialise, then override what you care about. */
typedef struct {
    int    deviceIndex;    // RTL-SDR index (0 = first)
    double centreHz;       // initial centre frequency
    double sampleRate;     // capture rate, Hz
    int    gainTenthDb;    // < 0 = automatic
    int    fftSize;
    double fftRate;        // spectrum frames per second
    const char* mode;      // "am" | "lsb" | "usb" | "nfm" | "wfm" | "cw…"
    const char* pin;       // NULL/"" = open access. The host machine is never asked (loopback).
    /** ★★ ADMIN PASSWORD — a SECOND secret, and a different job from the PIN. The PIN decides
     *  who may LISTEN; this decides who may change the settings a visitor has no business
     *  touching on someone else's radio: bias-T, direct sampling and frequency calibration.
     *  ★ Independent of the PIN deliberately. A public receiver is typically open to every
     *  listener (no PIN) and must STILL refuse a stranger putting DC on the feedline.
     *  ★ What it does NOT protect: tuning, mode and the per-listener DSP. Those are what
     *  someone needs to actually use a receiver and are recoverable in a click.
     *  ★★★ NULL/"" DOES NOT MEAN EVERYONE IS AUTHORISED — it means NOBODY is, and the hardware
     *  controls fall back to LOOPBACK ONLY. A blank secret cannot tell the owner from a
     *  stranger, so the old reading handed the whole network the bias-T.
     *  ★★ Which makes blank a TRAP for a GUI host, and callers must handle it: a new receiver
     *  starts at MINIMUM GAIN by design, so a server left without a password can be one that
     *  NOBODY — including its owner, from another machine — can raise the gain on, and the
     *  owner concludes the radio is broken. Worse on Android, which has no local browser at
     *  all. The macOS app's answer is to GENERATE a password and show it rather than demand
     *  one; that keeps plug-and-play and still leaves the receiver controllable. */
    const char* adminPassword;
    /** ★ Per-listener time limit in MINUTES; 0 = unlimited (default). Only meaningful on a
     *  PUBLIC receiver: one client per radio makes the server a queue of one, so without a
     *  limit the first listener holds it all evening. Loopback and admin sessions are exempt,
     *  and an expired listener is held on a short cooldown so they cannot simply retake it. */
    int sessionLimitMin;
    int    port;           // 0 = first free in 48000-48049; otherwise this port or fail
    double maxBandwidthHz; // 0 = uncapped   ─┐ operator ceilings
    double maxFftRate;     // 0 = default    ─┘
    double lockedRate;     // 0 = client may change the capture rate
    bool   serveWebClient; // serve the browser client at GET /
    /** Serve RAW audio instead of Opus to NETWORKED listeners? ~187 KB/s each, ~20x the
     *  compressed stream, out of the OWNER's uplink — which is why it is off by default
     *  (zero-init = VS_UNCOMP_OFF). Loopback ignores this field entirely; see above.
     *  ★ Why this got richer than a bool: Opus is audibly compressed on decent headphones —
     *  HansVanEijsden (FMDX.org) identified the codec by ear within moments of first
     *  listening (2026-07-27). Quality is a real reason to want raw, distinct from the
     *  old "your browser cannot decode Opus" reason, and the two want different defaults. */
    int    uncompressedAudio;   // VsUncompressedAudio
    /** ★ REMOVED (2026-07-27): rdsMaxPerformance. It widened the WFM channel filter, which
     *  measured TEN dB worse for RDS signal-to-noise on a narrow-band radio — the justification
     *  had measured subcarrier AMPLITUDE, not SNR. Its other half, the guard-band noise
     *  correction on the deviation readout, now switches itself on whenever a listener has the
     *  Advanced RDS analyser open, which is the only time it is worth anything.
     *  Left as a comment so the idea is not re-proposed without reading pipeline.cpp's chHalf
     *  note first. */

    /** ★ RECEIVER LOCATION as the JSON served at GET /location:
     *    {"name":"…","iso":"GB","lat":51.48,"lon":-3.18,"label":"Cardiff","grid":"IO81jm"}
     *  NULL/"" = unknown, and everything that depends on it degrades honestly rather than
     *  guessing. It is the SERVER's position, never the listener's: distances, map centring
     *  and the ITU REGION (80m is 3.5-3.8 in R1 but 3.5-4.0 in R2) all follow the ANTENNA.
     *  ★ It also decides the RDS country. The flag logic refuses to invent one — it either
     *  has an Extended Country Code from the air, or it validates the PI's country nibble
     *  against the RECEIVER's country — so with no location set, every station's country
     *  and flag stayed blank (found on air 2026-07-26). */
    const char* locationJson;
    /** ★★★ FULL MODE — which surface owns configuration.
     *  false (Simple, the default): the GUI owns setup and the browser wizard is never served.
     *    Plug a radio in and press start; one configuration surface, so none can drift.
     *  true (Full): the BROWSER SETUP PAGE becomes the configuration surface and the GUI keeps
     *    only what it takes to get running. The full option set already exists there and is
     *    already shared by Linux, macOS and Android — implementing it again in SwiftUI and again
     *    in Kotlin would be three copies of one set of rules, in a settings pane that is a thin
     *    strip and a lot to scroll before anything is added (Stuart, 2026-08-07). */
    bool        fullMode;
    /** ★★★ b101 VIBESERVER SIMPLE (LOCAL NETWORK ONLY) — the Android model (VibeServerBoot.effective), on the Mac's
     *  in-process core. Stuart 12-01: "simple mode is effectively the local hardware mode served over a network".
     *   lanOnly  — refuse every request whose REAL peer is not on the home network, and anything through a tunnel: the
     *              RTL-TCP door's rule (LocalSdrShim::setVibeServerLanOnly, g_vsLanOnly). This Mac's own browser is
     *              loopback, which is local. The Mac app's Simple always sets it; nothing else calls vs_start.
     *   maxUsers — ONE listener at a time (0 or 1 = one). Set every start: the shim's value is a process global.
     *   rawIq    — RAW IQ OUT: 0 off, 1 local network only. Simple never offers 2 (public): it has no public side.
     *  ★ Zero-initialised = the old behaviour (open to every address, one listener, raw IQ off), so a host that never
     *    sets them is not changed by their arrival. */
    bool        lanOnly;
    int         maxUsers;
    int         rawIq;
    /** ★★ b101 the Mac app's self-update directory (vibeserver/mac_app_update.h): when set, the admin page offers CHECK FOR
     *  UPDATES / UPDATE VIBESERVER and passes them to the app through this directory. NULL/"" = not offered. */
    const char* appUpdateDir;
    /** ★★ b101 AN RX888 IN SIMPLE (vs_device_is_rx888): keep VibeAGC on — locked, as the RX888 quick-setup preset does —
     *  so the listener cannot leave it on a fixed gain that clips. false = the listener's gain control works (the start
     *  gain is gainTenthDb). The rate is `sampleRate`, the COMPLEX rate (32.4e6 = ADC 64.8 MS/s; 64.8e6 = ADC 129.6),
     *  and the link decides what runs (vs_rx888_offered / vs_rx888_note). Ignored for every other radio. */
    bool        rx888AgcLock;
    /** ★★★ b101 "If this radio drops samples at the set rate, drop to a lower rate automatically" (Stuart 12-05 — an OWNER
     *  toggle: this window is the owner's own app). false (the default) = WARN: the health pill's USB slot lights and the
     *  window says it (vs_rx888_note), never a restart; true = step down to the next rate and restart (vs_restart_wanted).
     *  The RX888 only here (the USRP is not built on the Mac). Ignored for every other radio. */
    bool        autoStepDown;
} VsConfig;

/** Live status for a status view. Deliberately the same numbers the CLI prints. */
typedef struct {
    bool   running;
    bool   clientConnected;
    char   clientAddr[64];
    double specBytesPerSec;
    double audioBytesPerSec;
    double fftRate;
    double bandwidthHz;
    double sampleRate;
    bool   pinEnabled;
    bool   deviceLost;     // radio unplugged or failed; server still up, nothing to serve
    int    port;           // the port actually bound
} VsStatus;

/** Fill `cfg` with the defaults the CLI uses, so a caller overrides only what it means to. */
void vs_default_config(VsConfig* cfg);

/**
 * Start serving. Returns the bound port (> 0), or -1 with a human-readable reason written to
 * `errOut` — a message fit to show a user, not a code to look up.
 */
int  vs_start(const VsConfig* cfg, char* errOut, int errCap);

/** Stop serving and release the radio. Safe to call when not running. */
void vs_stop(void);

bool vs_is_running(void);

/** Snapshot the current status. Cheap enough to poll once a second. */
void vs_status(VsStatus* out);

/** How many RTL-SDR devices are attached right now (for a device picker / "plug one in" state). */
/** Ask the connected client to make itself known (flash + focus). No-op if nobody is listening. */
void vs_summon(void);

int  vs_device_count(void);
/** ★ Non-zero when the SDRplay API stopped answering — typically a system-wide lock left
 *  held by a process that crashed inside it. Reported so a host can SAY SO: enumeration
 *  used to block the caller forever, which hung the app at launch with no icon, no crash
 *  report and nothing for the user to act on (2026-07-26). */
int  vs_sdrplay_api_stuck(void);
/** Permit one more SDRplay probe after the API was written off. User-initiated only. */
void vs_sdrplay_retry(void);
/** ★★ 1 when a SYSTEM SDRplay stack is installed (SDRplay's API or sdrplay-api-open) — the one fact that
 *  decides whether the Mac app runs its own bundled RSP service (it must not, then) and which library the
 *  server loads. The same function answers both, so the two cannot disagree (vibe_sdrplay_lib.h). */
int  vs_sdrplay_system_stack(void);
/** ★ 1 when the Mac app should run its OWN bundled RSP service: it has one, and no system stack is installed
 *  (vibe::sdrplaylib::macRunBundledService — the tested rule, not a second copy of it in Swift). */
int  vs_sdrplay_run_bundled_service(int bundleHasService);

/** Display name of device `index`, or "" if there is no such device. Valid until the next call. */
const char* vs_device_name(int index);
/** ★★★ b101 THE RX888 IN SIMPLE MODE (Stuart 12-05: "RX888 could be used in Simple mode as this is the Mac equivalent of
 *  Android's local hardware mode"). It is the LAST entry in the flat device list (after the USRP).
 *   vs_device_is_rx888  1 when device `index` is an RX888 — the window draws the RX888's own settings for it.
 *   vs_rx888_note       the last start's words (the reduced rate, the span, the alias — on USB 2, or a CPU saver chosen on
 *                       USB 3; "" at a full rate) + ★ b101 a live "losing samples" warning when the owner's step-down is off:
 *                       warning and the low-pass advice, and any step-down. Returns its length.
 *   vs_rx888_offered    the ADC rates its link offers (64.8 / 129.6 MS/s on USB 3; 16.2 / 8.1 on USB 2), default first;
 *                       0 = no RX888 started.
 *   vs_rx888_adc        the ADC rate it runs at (0 = none).
 *   vs_restart_wanted   1 ONCE when the server asks to be restarted: the RX888 lost samples at a USB 2 rate, the next
 *                       rate down is remembered, and a stop + start applies it. Poll it with vs_status. */
int    vs_device_is_rx888(int index);
int    vs_rx888_note(char* out, int cap);
int    vs_rx888_offered(double* adcOut, int cap);
double vs_rx888_adc(void);
int    vs_restart_wanted(void);

/** ★★★ EVERY RADIO ATTACHED, WITH ITS IDENTITY — for Full mode's radio list.
 *
 *  `vs_device_*` above answers "what can I show in a picker", which was enough while a host served
 *  exactly one radio. Full mode has to WRITE a `radios[]` config, and the front door forks one
 *  process per radio **by SERIAL** — an identity that survives the list being reordered, which a
 *  flat index emphatically does not. So the host needs the serial and the driver, not just a name.
 *
 *  ★★ ONE ENUMERATION, ONE ANSWER. These all read the SAME detection pass, refreshed by
 *  `vs_radios_refresh()`. Deriving a serial from one enumeration and a driver from another is the
 *  race that had three radios starting at once route two of themselves into the Airspy branch
 *  (2026-08-08) — see DetectedRadio::driverIndex.
 *
 *  ★ Strings are valid until the next `vs_radios_refresh()`. Out-of-range indices return "".
 *  ★ A serial MAY be empty and MAY NOT be unique — RTL dongles ship with identical ones. A host
 *    that lets the owner serve two radios must say so rather than silently mixing their settings.
 */
void        vs_radios_refresh(void);
int         vs_radio_count(void);
const char* vs_radio_serial(int index);   ///< driver-reported; may be empty, may collide
const char* vs_radio_driver(int index);   ///< "rtlsdr" | "sdrplay" | "airspyhf" | "hackrf" (experimental) | "airspy" (R2/Mini)
const char* vs_radio_name(int index);     ///< human-readable, as the driver describes it
/** Non-zero when two attached radios report the SAME serial, so they cannot be told apart and
 *  settings would follow the wrong one. The TUI warns about this; a GUI must too. */
int         vs_radio_serials_collide(void);

/**
 * Hand the web client its searchable station list (GET /stations) — the EiBi schedule as a JSON
 * array of {name, frequency, mode, group, comment, flag, itu, source}.
 *
 * ★ The SERVER must supply this because a browser cannot fetch eibispace.de itself (no CORS
 * headers) — served same-origin from the shim, the problem disappears. On the phone the app owned
 * the download; a standalone VibeServer has no app, so the host GUI downloads and calls this. Pass
 * "" or "[]" to clear. Held until replaced; survives start/stop.
 */
void vs_set_stations(const char* json);

/* ── The public directory at vibesdr.net ──────────────────────────────────────────────────────
 * ★★★ THE HOST APP MUST BE ABLE TO REACH THIS, or only the daemon can list a receiver. The Linux
 *     build drives vibedir from its config file and the Android app drives it over its own JNI
 *     bridge; the Mac app had NEITHER, so a Mac could serve publicly only by switching to Full
 *     mode and doing it in a browser (Stuart, 2026-08-27). These three calls are the same door,
 *     opened to every host that embeds the core.
 * ★★ NOT THE SAME THING AS BONJOUR. The host's own "advertise" switch is mDNS on the local
 *     network; this is a public listing on the internet. Two switches, deliberately, because they
 *     answer two different questions and a single one would conflate "my house can find it" with
 *     "the world can". */

/** Where the listing's id and key live between restarts. Call once, before vs_directory_apply. */
void vs_directory_state_dir(const char* dir);

/** Apply the owner's wishes; returns immediately and works on its own thread.
 *  @param listed      false withdraws the entry straight away.
 *  @param name        public name; the shareable address is derived from it.
 *  @param locator     Maidenhead, for the map pin. May be empty.
 *  @param publicUrl   an address the owner already has; empty = make a Cloudflare tunnel.
 *  @param shareForSec >0 temporary, 0 permanent, -1 leave unchanged (a renewal).
 *  ★ The port is NOT a parameter: it is the one vs_start actually bound. main.cpp learned the
 *    hard way that advertising a port nobody bound looks healthy and cannot be reached. */
void vs_directory_apply(bool listed, const char* name, const char* locator,
                        const char* publicUrl, long long shareForSec);

/** What to show the owner: listed, the address to share, and why not if not. JSON; the returned
 *  pointer is valid until the next call. */
const char* vs_directory_status(void);

#ifdef __cplusplus
}
#endif
#endif  // VIBESERVER_API_H
