// VibeServer — standalone daemon (macOS today, Linux/Raspberry Pi next).
//
// WHY THIS EXISTS. The server is not a phone feature that happens to run on a Mac; it is a C++
// core (`vibedsp` + `local_sdr_shim` + `net_shim`) that Android merely wraps in JNI. Building it
// as a plain executable gives us:
//
//   1. A DEV LOOP MEASURED IN SECONDS. Every server-side change previously cost an APK build, an
//      install, and a device dance. Here it is `cmake --build` and run. That is the whole reason
//      link management gets built here FIRST and back-ported to Android after — see
//      briefs/BRIEF-vibeserver-macos.md, which already calls the Mac app "the shim's native test harness".
//   2. The headless Pi daemon, nearly for free — same core, same config, systemd instead of a GUI.
//
// NO USB, DELIBERATELY. The IQ comes from an rtl_tcp server (`--tcp host:port`), which is the
// exact configuration iOS already ships: `rtl_sdr_stub.h` stands in for librtlsdr, so the USB path
// compiles but is never entered. That defers libusb/librtlsdr vendoring (BRIEF §2) without blocking
// any of the protocol or link-management work, which is what we actually want to iterate on.
//
// This is the CLI harness only. The menu-bar app of briefs/BRIEF-vibeserver-macos.md is a GUI wrapped
// around this same core later; nothing here should grow Mac-specific behaviour.

#include "local_sdr_shim.h"
#include "vibe_beast.h"   // ★★ V12 beta96 the flight-tracker settings are validated at the save
#include "vibe_feeds.h"   // ★★ V12 beta96 server-level aircraft feed sources (validated at the save)
#include "vibe_other_servers.h"    // ★★★ "Other servers I host" (the rule)
#include "fd_passing.h"   // ★ vibe::fdListen — the hand-off socket is proved before a radio port goes local-only
#include "directory.h"
#include <functional>
#include <algorithm>
#include <map>
#include <cctype>
#include <fstream>
#include <mutex>
#include <sstream>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <ctime>
#include <cstring>
#include <rtl-sdr.h>
#include "rtl_eeprom.h"
#include "radios.h"
#include "sdr_presence.h"   // ★ unplugged vs lent — the USB bus as witness
#include "radiodns.h"
#include "radiovis.h"
#include "parent_watch.h"   // die-with-the-front-door; a no-op on Linux
#include "crash_report.h"   // ★ a fatal signal names its thread and PC in the journal (2026-10-06)
#include "vibe_log_ring.h"   // ★ b101 the Setup page's "Download log": this process's last 512 KB of log
#include "vibedsp/vibe_denormals.h"   // ★ FTZ/DAZ inherited by every thread — see main()
#include "airspyhf_source.h"
#include "icom_transport.h"    // ★ listUsbIcoms — an Icom found by its USB serial, without a byte sent
#include "vibe_admin.h"        // ★★★ b101 heatDefersHeavyWork — the owner's heat rule holds the benchmark and scheduled updates
#include "vibe_thermal.h"
#include "vibe_container.h"    // ★ V12 vibeInContainer — no reboot/power-off, governor "set by the host"
#include "vibe_serial.h"       // ★ configSerial — a radio's serial in the form the config and systemd can hold
#include "hackrf_source.h"
#include "usrp_source.h"   // ★ V12 Ettus USRP B2xx (inline stub on a build without UHD)
#include "rx888_source.h"  // ★ V12 RX888 MkII (inline stub off Linux amd64/arm64 and the Mac)
#include "vibe_rx888_caps.h"
#include "vibe_usrp_caps.h"   // ★ V12 the USRP owner options' save check (validateSaved)
#include "vibe_airspyhf_fw.h"   // ★ b100 the HF+ firmware rules: its R6 rate from the saved benchmark (vsApplyRateGate)
#include "live_settings.h"   // ★★★ b101 which saves restart the radio and which apply live (Stuart 2026-12-03)
#include "restart_target.h"  // ★★★ b101 …and WHICH process restarts: one radio, or the whole server (Docker gap, 12-03)
#include "vibe_radio_caps.h"  // ★★ V12 what each radio can do — the Setup page's per-radio tabs (radioCaps below)
#include "airspy_source.h"
#include "sdrplay_source.h"

#include <atomic>
#include <chrono>
#include <cinttypes>
#include <csignal>
#ifndef _WIN32
#include <sys/wait.h>   // ★ Windows: processes via vibeproc (CreateProcess + a Job Object) — see proc.h
#endif
#include <fcntl.h>
#ifndef _WIN32
#include <sys/resource.h>   // getrlimit: closeInheritedFdsForExec
#endif
#include <cerrno>
#include <sys/file.h>
#include <dirent.h>
#include <limits.h>       // PATH_MAX, for selfExePath()
#include <random>
#include <thread>
#if defined(__APPLE__)
#include <mach-o/dyld.h>  // _NSGetExecutablePath — macOS's /proc/self/exe
#include <sys/sysctl.h>   // kern.bootsessionuuid — macOS's boot id, for bootId()
#endif
#ifdef __linux__
#include <sys/prctl.h>
#endif
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <ifaddrs.h>
#include <net/if.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include "vibeserver_config.h"
#include "vibe_bgdecode_config.h"   // ★★ V12 background decoding: the save-time validation
#include "vibe_bgdecode_band.h"     // ★ …and where a Band digital-spots VFO's slice goes (the registry is linked here)
#include "vibe_gallery.h"           // ★★ V12 the gallery's disk figures for the setup page
#include "vibe_log_radio.h"         // ★★ V12 beta92 which radio heard each log entry (the logs' RADIO filter)
#include "vibe_bg_budget.h"         // ★★★ b97 the background priority list (sdr-change bgorder)
#include "vibe_bands.h"
#include "vibe_dab_channels.h"   // ★ the Band III list the setup page's DAB landing offers
#include "vibe_prog_hook.h"   // ★★ 12-12 RadioVIS for the tuned DAB service and FM station
#include "vibe_benchmark_dab.h"   // ★ the server benchmark and its DAB rows — see setBenchmarkHandlers below
#include "vibe_benchmark_adsb.h"  // ★ …and its ADS-B rows (CPU only — the radio is not touched)
#include "vibe_bench_quiet.h"      // ★★★ the whole machine holds still for a benchmark (2026-11-20)
#include "net_shim.h"              // ★ …asked over 127.0.0.1 (vsLocalPost)
#include "eibi.h"
#include "satcat.h"
#include "vibe_sat_engine.h"   // ★ parseSats: the dry parse a download must pass
#include "adsb_data_curl.h"   // V12 ADS-B aircraft data: curl transport + the updater
#include "solar.h"
#include "geoip.h"
#include "asndb.h"
#ifdef _WIN32
#include "win_usb.h"      // ★ which driver Windows has on each radio, and WinUSB vs the UsbDk borrow
#include "win_switch.h"   // ★ which TV sticks are OFFERED a switch to SDR (Stuart, 2026-10-26)
#include "win_dongles.h"  // ★ the offer, the one-prompt helper, the setup page's /vibeserver/windows/ routes
#include "win_autostart.h"// ★ "Start VibeServer when Windows starts" — the boot task, the sign-in entry, the keeper
#endif
#include "vibe_port_names.h"   // ★ V12 beta90: a radio's port name as PSK Reporter's antenna text
#include "decoders/cw_callbook.h"   // ★★ b100 the CW skimmers' known calls (persisted in the data dir)
#include "vibe_spot_report.h"  // ★ V12 beta90: gridOf / cleanGrid for the receiver's locator
#include "proc.h"         // vibeproc::run — the High Detail Maps download (curl, no shell)
#include "pocket.h"        // ★ the pocket image's hotspot + captive portal — inert without its marker
#include "moveloc.h"       // ★ the nearest town as the server moves (owner's tick) — inert when off
#include "vibe_mapgl.h"   // the GPU map's files and its optional detail pack
#include "mapgl_curl.h"   // the High Detail Maps downloader (shared with Mac Simple mode)
#include "diag_scrub.h"   // ★ the daemon's own scrub of the diagnostics file before it is downloaded
#include "handheld_card.h"   // ★ hhcard::serialFile — the handheld radio's own file names (the DAB scan)
#include "handheld.h"     // ★ V12 R36S: `vibeserver --handheld`, the handheld's supervisor (handheld.cpp)
#include "vibe_clock.h"   // ★ vibe::clockWasSet — the handheld's clock set (SIGUSR2)
#if defined(__APPLE__)
#include "mac_app_update.h"   // ★ b101 VibeServer Full on a Mac: the app updates itself from the admin page
#endif

// ★ Declared out here on purpose: the anonymous namespace below closes long before
//   reapRadios() is defined, so a declaration inside it would be a DIFFERENT function
//   and the two would quietly not be the same thing.
/** ★ Monotonic seconds — a wall clock could jump and either fire the restart at once or hold it
 *  off for hours. */
static double nowMonoSecs() {
    return std::chrono::duration<double>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

void reapRadios();
// ★ Kept so a self-restart can re-exec EXACTLY as we were started — same flags, same --radio.
char** g_argv = nullptr;

namespace {

std::atomic<bool> g_stop{false};
/** ★★★ V12 R36S HANDHELD — this process is the handheld supervisor's radio (`--handheld-radio`, see handheld.cpp):
 *  127.0.0.1 only, no tunnel / listing / mDNS / admin / limits / background decoding / DX scan; every control the
 *  owner's (loopback is the operator, as on any server). Decided by the argv pre-scan in main(), before the config. */
bool g_handheldChild = false;
void onClockSet(int) { vibe::clockWasSet(); }
/** ★ The handheld supervisor changed the device's location (handheld.cpp hLocationPost): re-read and republish it —
 *  on the main loop, never in the handler. */
std::atomic<bool> g_hhLocReload{false};
void onLocationChanged(int) { g_hhLocReload.store(true); }
// ★ Also on the SIGNAL path. A clean return reaps via atexit, but Ctrl-C is the common case and it
//   must not depend on the main loop noticing g_stop and unwinding tidily. kill() and waitpid()
//   are async-signal-safe; this deliberately does nothing else.
void onSignal(int) { g_stop = true; reapRadios(); }

/* ★★★ A STOP THAT DOES NOT FINISH MUST NOT HOLD THE RESTART FOR 90 SECONDS (2026-10-16).
 *  Pi 500, 20:26:53: the setup page's save restarted every radio, and radio 00000002 — a listener had
 *  asked for DAB in the same second — logged "Stopping…", kept capturing ("capture clean" a minute
 *  later) and never exited. systemd waited out TimeoutStopSec (90 s) and SIGKILLed it, and for that
 *  minute and a half the front door showed NO radios, because vibeserver-radios waits for every one.
 *  ★★ systemd's timeout is the LAST resort, not the plan: it is 90 s, and a SIGKILL leaves nothing in
 *     the journal about what was stuck. This fires first, says WHICH STEP of the stop it was on
 *     (LocalSdrShim::stopStage) and which threads were still alive, then leaves. Nothing is lost by
 *     leaving: the spectrogram is saved before the stop starts, the config is on disk, and a process
 *     exit already hands the dongle back to the kernel (see stopLocked, 2026-10-05).
 *  ★★ 8 s, not 5: the stop itself waits up to 5 s for a radio reader that will not leave libusb and
 *     LOGS that it gave up — the net must not cut that sentence off. VIBE_STOP_GRACE_S overrides.
 *  ★★★ THE GUARD AGAINST A HANG MUST NOT CONTAIN ONE (the 2026-09-13 lesson: an fflush() down an
 *      undrained pipe kept a watchdog from ever reaching _exit for forty minutes). Everything here
 *      is write(2) on fd 2 and fixed buffers; the thread listing is the one part that touches the
 *      filesystem, so an alarm() is armed first — if even that wedges, SIGALRM's default action ends
 *      the process two seconds later.
 *  ★ Exit status 0: on a stop or a restart this is the outcome that was asked for, and Restart=always
 *    brings the radio back either way. The journal line is what makes it visible. */
void armShutdownWatchdog() {
    int secs = 8;
    if (const char* e = std::getenv("VIBE_STOP_GRACE_S")) { const int v = std::atoi(e); if (v > 0) secs = v; }
    std::thread([secs]{
        std::this_thread::sleep_for(std::chrono::seconds(secs));
#ifndef _WIN32
        std::signal(SIGALRM, SIG_DFL);
        ::alarm(2);
#endif
        char line[512];
        const char* stage = vibe::LocalSdrShim::stopStage();
        int n = std::snprintf(line, sizeof line,
            "VibeServer: shutdown did not complete in %ds — stuck at: %s — exiting anyway so the "
            "service can restart.\n", secs, stage ? stage : "(before or after the radio's stop)");
        if (n > 0) (void)!::write(2, line, std::min<size_t>(size_t(n), sizeof line - 1));
#if defined(__linux__)
        // ★ The threads still alive, by name and what the kernel says each is waiting in.
        if (DIR* d = ::opendir("/proc/self/task")) {
            while (dirent* de = ::readdir(d)) {
                if (de->d_name[0] == '.') continue;
                char path[96], comm[32] = "", wchan[64] = "";
                auto slurp = [&](const char* what, char* out, size_t cap) {
                    std::snprintf(path, sizeof path, "/proc/self/task/%s/%s", de->d_name, what);
                    const int fd = ::open(path, O_RDONLY | O_CLOEXEC);
                    if (fd < 0) return;
                    const ssize_t r = ::read(fd, out, cap - 1);
                    ::close(fd);
                    out[r > 0 ? r : 0] = 0;
                    for (char* c = out; *c; ++c) if (*c == '\n') { *c = 0; break; }
                };
                slurp("comm", comm, sizeof comm);
                slurp("wchan", wchan, sizeof wchan);
                n = std::snprintf(line, sizeof line, "VibeServer:   still running: %s %s (in %s)\n",
                                  de->d_name, comm, wchan[0] ? wchan : "?");
                if (n > 0) (void)!::write(2, line, std::min<size_t>(size_t(n), sizeof line - 1));
            }
            ::closedir(d);
        }
#endif
        _exit(0);
    }).detach();
}

/* ★★★ beta92 THE 8-SECOND SHUTDOWN HANG (docs/v12/SHUTDOWN-HANG.md; Stuart's Lenovo, beta90 + beta91, 12 times in 3 days):
 *  a radio told to stop logged "local SDR stopped" — the orderly stop DONE — and then sat until the watchdog: "stuck at:
 *  (before or after the radio's stop)", its main thread in a futex, UHD's "libusb_event" thread still polling. That is
 *  `return 0` from main → exit() → the STATIC DESTRUCTORS and every loaded library's finalisers, run on the main thread
 *  while the process's other threads still run. Ours join threads (the station store's flusher, PSK Reporter, the
 *  aircraft share, the DMR lookup), and the libraries' are not ours at all: UHD's libusb session joins its event thread,
 *  SDRplay's API takes a system-wide lock (this file already records it hanging there), boost tears down its own.
 *  Any one waiting on a thread that is busy or wedged holds the exit — and one second into a radio's life (the radio
 *  reconcile restarting it) is when threads are still starting and libraries still initialising.
 *  ★★ So after the orderly stop, the PROCESS ENDS HERE: nothing a destructor would do is still needed — the stop saved
 *     what matters (the spectrogram before it, the decoders' days, the station store's rows, the config on disk) and
 *     the kernel closes every file and USB handle. Only the stdio buffers are flushed (the journal's last lines).
 *  ★ Not for a front door that started radios itself (no service manager): its atexit reap must run. */
[[noreturn]] static void endProcessAfterStop(int code) {
    std::fflush(stdout);
    std::fflush(stderr);
    _exit(code);
}

struct Opts {
    int         device  = 0;             // USB device index; <0 = use rtl_tcp instead
    /** ★★★ RTL-TCP SERVER MODE (--rtltcp-port N): the radio also served as a plain rtl_tcp server on N, LAN clients
     *  only — the same front door the Android app's RTL-TCP protocol uses (LocalSdrShim::startRtlTcpDoor). 0 = off. */
    int         rtlTcpPort = 0;
    /** ★★ beta96 --beast-in host:port: run this process as an ADS-B-only receiver reading a Beast output (the former "Beast
     *  feed radio", kept as a DIAGNOSTIC / TEST mode — owners add feeds at server level now: ServerConfig::aircraftFeeds). */
    std::string beastIn;
    /** ★★★ beta96 (--lan-only) refuse every client not on the local network — the Android app's VibeServer Simple rule. */
    bool        lanOnly = false;
    bool        useUsb  = true;          // default: drive the dongle directly
    int         radio   = 0;             // index into the FLAT list (dongles, then RSPs, then HF+)
    std::string radioSerial;             // ★ preferred: identity that does not move
    bool        portGiven = false;       // an explicit --port always wins
    bool        radioGiven = false;
    /** ★ Set by `--serve`, which the front door passes to every radio it forks. It is the
     *  child's only way to know it is SUPERVISED rather than run by hand — and on macOS that
     *  decides whether it arms dieWithParent(). Killing a hand-run radio because its shell
     *  exited would be surprising; killing a supervised one is the entire contract. */
    bool        supervised = false;
    /** ★ "Be the front door, but do not start any radios — something else runs them." Set on
     *  Android, where the app process IS the radio (it owns the USB fd) and the front door is the
     *  part with no hardware. See --no-supervise. */
    bool        noSupervise = false;
    bool        deviceGiven = false;     // ★ an explicit --device N names an RTL index and wins
    // ★★★ THE ADMIN / OPERATOR SETTINGS. Without these a Pi CANNOT SAFELY BE MADE PUBLIC — Stuart,
    // 2026-07-31. The admin password is not a convenience: it is what stands between a stranger and
    // BIAS-T (DC on the feedline), DIRECT SAMPLING (reconfigures the front end) and CALIBRATION
    // (miscalibrates the radio invisibly and permanently). The Mac has had all of this since v10;
    // the headless build shipped without any of it, which made it the LEAST safe place to host.
    std::string adminPass;
    std::string trustedProxies;   // see LocalSdrShim::setTrustedProxies
    int         sessionLimitMin = 0;     // per-listener minutes; 0 = unlimited
    // ★ Gain limits, in the RADIO'S OWN units — see briefs/BRIEF-admin-gain-limits.md. Empty/-1 is the
    //   behaviour before they existed, so an older config simply carries on as it was.
    std::string gainLimits;              // "fm:250, 0-30M:400" — per-band ceilings
    int         restGain = -1;           // returned to when everybody has left
    bool        rtlAgc = false;          // VibeSDR's own AGC for the dongle — see RadioConfig
     /* ★★★ DEFAULTS ON (2026-09-27). It defaulted to FALSE, which left the tuner's IF filter
      *  WIDE OPEN on every fresh RTL server — the whole capture reaching the mixer. Measured
      *  on a V4 at unchanged gain that is worth 19 dB of SNR, so the out-of-the-box default
      *  was the degraded one, for exactly the novice on a random wire who cannot know the
      *  setting exists. An owner who wants the whole capture now says so per band ('all'
      *  covers the radio) rather than the other way round. */
    bool        tunerBwAuto = true;      // tuner IF filter is MANAGED — see RadioConfig
    int         agcLock  = -1;           // 1 = AGC forced on (RSP, Airspy HF+)
    bool        gainLock = false;        // LEGACY radio-wide lock; fallback while gainLocks is empty
    std::string gainLocks;               // which bands are FIXED at their ceiling — see RadioConfig
    std::string ifGrLimits;            // SDRplay IF ceiling, per band
    /* ★★ NOT ifGrLimits — and the compiler suggesting that name is why this one is spelled
     *  out. ifGrLimits is the SDRplay's IF GAIN REDUCTION, a gain setting. ifBwLimits is the
     *  RTL tuner's IF FILTER WIDTH in kHz, per band, "fm:1200". Two similar names for two
     *  different things is how the wrong one gets wired. */
    std::string ifBwLimits;            // RTL tuner IF filter ceiling in kHz, per band
    std::string gainSplits;              // HackRF LNA share of the total, 0-100, per band
    std::string gainCurves;              // Airspy R2/Mini curve per limited band: 0 linearity, 1 sensitivity
    bool        rateLock = false;        // the sample rate is PINNED, not merely capped
    bool        dabRateBoost = false;    // DAB may borrow 2.048 MS/s — see Config::dabRateBoost
    bool        adsb256 = false;     // ADS-B at 2.56 MS/s on an RTL — see Config::adsb256
    bool        ism256 = false;      // ★ V12 ISM at 2.56 MS/s on an RTL — see Config::ism256
    int         rawIq = 0, rawIqMax = 0; // raw IQ out — see RadioConfig::rawIq
    int         rawIqLanMaxHz = 0;       // ★ LAN raw IQ ceiling — see RadioConfig::rawIqLanMaxHz
    int         nbWide = 1;              // wide impulse blanker — see RadioConfig::nbWide
    int         vfoB = 1;                // ★★ V12 VFO A/B — see RadioConfig::vfoB
    std::string blockedModes;            // modes/decoders switched off — see Config::blockedModes
    int         adminIdleMin = 30;      // admin controls re-lock after this idle; 0 = never
    int         decoderMax = -1;        // ★ --decoder-max: overrides ServerConfig::decoderMax (-1 = the config's)
    // ★ Local by default — the mode that behaves exactly as VibeServer always has. A new setting
    //   must never change what an existing install does.
    bool        publicSharing = false;
    int         updateSrvHour = -1, updateSrvDay = -1;   // VibeServer only
    int         updateAllHour = -1, updateAllDay = -1;   // every package
    bool        releaseWhenIdle = false; // hand the SDR to another program while nobody listens
    int         uncompressed    = 0;     // 0 = off, 1 = listener's choice, 2 = compatibility only
    // Receiver identity — published to every listener, and the reason a directory entry is useful.
    std::string rxName, rxPlace, rxIso, rxGrid, rxLat, rxLon;
    std::string tcpHost = "127.0.0.1";   // rtl_tcp source (when --tcp is given)
    int         tcpPort = 1234;
    double      freq    = 9'410'000;     // Hz
    double      rate    = 2'400'000;     // capture sample rate, Hz
    int         gain    = -1;            // tenths of dB; <0 = auto
    int         fftSize = 4096;
    double      fftRate = 20;            // spectrum frames/sec — one of 20/10/5, see vibeserver_config.h
    std::string mode    = "am";
    std::string pin;                     // empty = open access
    /** ★ THIS radio's own PIN, beside the master — see LocalSdrShim::setVibeServerRadioAuth. */
    std::string radioPin;
    double      maxBw   = 0;             // 0 = no cap  ─┐ link-management ceilings
    double      maxFps  = 0;             // 0 = default ─┘
    double      lockRate = 0;            // 0 = client-controlled
    // ★★★ THE SHARED-RADIO SETTINGS. The model: the OWNER sets the radio up and locks it, and a
    // listener gets a view and a VFO inside it — no hardware control at all (Stuart, 2026-08-02).
    double      lockFreq = 0;            // 0 = the centre follows the VFO, as it always has
    int         users    = 1;            // expected listeners; 1 = personal receiver
    std::string channels;                // "" = derive from `users`; else "direct" | "shared"
    // ★★★ ON BY DEFAULT since 2026-10-29 (Stuart: "default to on in most cases"). It was off while the zoom path
    // suppressed the wide waterfall and stuttered on a rebuild; the wide path now carries on until the zoom view is
    // primed (RxPipeline::zoomPrimed). The setup benchmark switches it off where its zoom_2048 row grades red.
    bool        zoomSpectrum = true;
    bool        sharedExtras = true;   // ★ b101 a shared dial's per-listener extras (vibeserver_config.h)
    // ★★ Ask before tuning on a shared dial (docs/TUNING-ETIQUETTE.md). Normally per radio in config.json
    //    (RadioConfig::askBeforeTuning); this flag is for a server run from the command line, and the tests.
    bool        askBeforeTuning = false;
    // ★★ V12: background decoding for a server run from the command line, and the tests — the same JSON the setup page
    //    stores in RadioConfig::bgDecode. Overrides the config's. --gallery-mb likewise (-1 = the config's).
    std::string bgDecode;
    std::string dxScan;          // ★★★ V12 --dx-scan JSON: the idle DX scanner (RadioConfig::dxScan), overriding the config's
    int         galleryMb = -1;
    // ★ RSP front-end notches. OFF unless the operator asks: the RF notch covers broadcast FM.
    double      idleGrace = 300.0;   // seconds before an unattended radio idle-parks
    bool        alwaysOn  = false;   // ★★★ b101 never park or release (RadioConfig::alwaysOn)
    bool        rfNotch  = false;
    /* ★ Auto notch and who may touch the notches. Carried on Opts like every other per-radio
     *   setting, so the config -> Opts -> shim path has no gap for them to fall through. */
    bool        autoNotch = false;
    bool        userNotch = true;
    /* ★ The aerial and the rest of the RSP sweep (GitHub #29, 2026-09-24). Opts is the third
     *  struct these fields have to appear in — config, effective, and here — which is exactly the
     *  hand-maintained shape this file keeps paying for; they are added together and copied
     *  together in both directions so none can be forgotten by half. */
    std::string antennaPort;
    bool        antennaPortLocked = false;
    vibefm::Defaults fm;                 // ★ the owner's Broadcast FM defaults (vibe_fm_defaults.h) — carried both ways below
    std::string antennaMap;
    bool        rspHdr = false;
    // ★ Icom (driver "icom") — see vibeserver_config.h Config::icomPort. --icom <port> starts one directly.
    std::string icomPort = "usb", icomAudio = "auto";
    int         icomBaud = 115200, icomCiv = 0, icomScopeSpeed = 0;
    int         icomOffDelayMin = 5;          ///< "How long after the last listener leaves" — see Config::icomOffDelayMin
    bool        icomAutoOff = true;           ///< "Automatically power off the radio when not in use" — Config::icomAutoOff
    double      icomOffDelayScale = 60.0;     ///< seconds per minute of it: 60, or less in a test (--icom-off-delay-scale)
    bool        icomTuneLock = false, icomRfOpen = false, icomTtyOk = false, icomPowerOn = false;
    bool        icomGiven = false;   ///< --icom on the command line: start the Icom, skip discovery
    bool        rspAmNotch = false;
    bool        rspExtRef = false;
    bool        dabAgcOverride = true;
    int         dabAgcTarget = -40;
    bool        rfAgc = false;
    bool        rspDabDecim = false;
    int         rfAgcStart = -1;
    int         rspVibeAgc = 0;
    int         agcSet = -999;
    bool        agcSetLock = false;
    bool        dabNotch = false;
    int         port    = 0;             // 0 = auto (48000-48049)
    bool        web     = true;
};

/** Read VIBESERVER_ARGS="…" out of a config file and splice it into the argument list.
 *  ★ Honours single and double quotes so a value may contain spaces — the whole reason this
 *  exists. Comments (#) and blank lines are ignored; anything that is not VIBESERVER_ARGS is
 *  ignored too, so the file can carry notes without confusing us. */
static bool loadConfigFile(const std::string& path, std::vector<std::string>& out) {
    std::ifstream f(path);
    if (!f) { std::fprintf(stderr, "VibeServer: cannot read %s\n", path.c_str()); return false; }
    std::string line, raw;
    while (std::getline(f, line)) {
        size_t p = line.find_first_not_of(" \t");
        if (p == std::string::npos || line[p] == '#') continue;
        if (line.compare(p, 16, "VIBESERVER_ARGS=") != 0) continue;
        raw = line.substr(p + 16);
        break;
    }
    // ★★★ STRIP THE ASSIGNMENT'S OWN QUOTES FIRST. The file holds VIBESERVER_ARGS="…" — those outer
    // quotes belong to the shell-style assignment, not to any argument. Treating them as grouping
    // swallowed the ENTIRE line into a single token, so the first attempt at this fix failed in a
    // new way while looking like the old one. Strip them, THEN split, so inner quotes can do the
    // job they are actually for: holding a value that contains a space.
    {
        size_t b = raw.find_first_not_of(" \t\r\n");
        size_t e = raw.find_last_not_of(" \t\r\n");
        if (b != std::string::npos) raw = raw.substr(b, e - b + 1); else raw.clear();
        if (raw.size() >= 2 && (raw.front() == '"' || raw.front() == '\'') && raw.back() == raw.front())
            raw = raw.substr(1, raw.size() - 2);
    }
    // shell-ish split: inner quotes group, everything else splits on whitespace
    std::string cur; char quote = 0; bool any = false;
    for (char c : raw) {
        if (quote) { if (c == quote) quote = 0; else cur += c; continue; }
        if (c == '"' || c == '\'') { quote = c; any = true; continue; }
        if (c == ' ' || c == '\t') { if (!cur.empty()) { out.push_back(cur); cur.clear(); } continue; }
        cur += c;
    }
    (void)any;
    if (!cur.empty()) out.push_back(cur);
    return true;
}

void usage() {
    std::printf(
        "VibeServer (standalone)\n\n"
        "  --device N        RTL-SDR index to open directly (default 0)\n"
        "  --tcp HOST:PORT   use an rtl_tcp source instead of USB\n"
        "  --freq HZ         initial centre frequency     (default 9410000)\n"
        "  --rate HZ         capture sample rate          (default 2400000)\n"
        "  --gain TENTHS_DB  tuner gain, <0 = auto        (default auto)\n"
        "  --mode MODE       am|lsb|usb|nfm|wfm|cw        (default am)\n"
        "  --fft N           FFT size                     (default 4096)\n"
        "  --fps N           spectrum frames/sec          (default 15)\n"
        "  --port N          listen on this port          (default: first free 48000-48049)\n"
        "  --pin SECRET      the FULL SERVER PIN: required from NETWORK clients for EVERY radio\n"
        "                    on this machine (this machine itself never needs it). A PIN for a\n"
        "                    SINGLE radio is set from the setup page instead.\n"
        "  --max-bw HZ       server-enforced bandwidth ceiling\n"
        "  --max-fps N       server-enforced spectrum-rate ceiling\n"
        "  --verbose         log the per-second DSP/hand-off housekeeping too. Off by default:\n"
        "                    it is ~60 MB of journal a day. Turn it on when diagnosing.\n"
        "  --lock-rate HZ    pin the capture rate (clients cannot change it)\n"
        "  --lock-freq HZ    pin the CENTRE frequency. Listeners tune freely inside the\n"
        "                    captured window but cannot move the radio for everybody.\n"
        "                    Required by --channels shared.\n"
        "  --users N         how many listeners this receiver is for (default 1). This\n"
        "                    picks the channel method: 1 = direct, 2+ = shared.\n"
        "  --channels MODE   override that choice: direct | shared\n"
        "  --zoom-spectrum   EXPERIMENTAL: real bins at deep zoom instead of interpolation.\n"
        "  --ask-before-tuning  on a shared dial with company, a newcomer asks in chat before tuning.\n"
        "  --idle-grace SEC  wait SEC after the last listener leaves before idling the radio\n"
        "                    (default 300). Stops a page reload driving a park/wake cycle,\n"
                    "                    which is what wedges an RSP. 0 = idle immediately.\n"
        "  --rf-notch        SDRplay only: broadcast NOTCH (covers MW AND FM). Use on HF or\n"
        "                    airband where a local FM transmitter overloads the front end.\n"
                    "                    NEVER use it to receive the FM band — it removes it.\n"
        "  --dab-notch       SDRplay only: DAB band notch, same reasoning as --rf-notch.\n"
        "                    Off by default — it replaces the tuned wide-path waterfall.\n"
        "                      direct  cheapest for ONE listener; cost rises with each\n"
        "                              extra one and runs out of a core at about eight.\n"
        "                      shared  one FFT serves everybody, so the ninth listener\n"
        "                              costs about as much as the first. Higher fixed\n"
        "                              cost, so it pays from about three listeners up.\n"
        "                    Both give the same detail at high zoom.\n"
        "  --no-web          do not serve the browser client at GET /\n"
        "  --rtltcp-port N   also serve the radio as an rtl_tcp server on port N (local network only)\n"
        "  --lan-only        answer only clients on the local network (private IPv4, link-local, IPv6 ULA / own prefix)\n"
        "  --icom PORT          an Icom transceiver, RECEIVE ONLY: usb | usb:<bus>-<ports> | /dev/… (with --icom-tty-ok)\n"
        "  --icom-baud N        the radio's CI-V USB Baud Rate (default 115200)\n"
        "  --icom-civ HEX       CI-V address (default: the model's own, 94 on an IC-7300)\n"
        "  --icom-audio SPEC    auto | none | alsa:hw:C,D | coreaudio:NAME | tone | wav:FILE\n"
        "  --icom-open-tuning   listeners may tune (default: only the admin; listeners follow the radio)\n"
        "  -h, --help\n\n"
        "By default the dongle is driven DIRECTLY over libusb — nothing else to install or run.\n"
        "--tcp is for development against a remote or synthetic source.\n"
        "\nReceiver identity (published to listeners)\n"
        "  --name TEXT       receiver name shown over the spectrum\n"
        "  --place TEXT      town or area shown beneath it\n"
        "  --country XX      two-letter code; sets the flag and the ITU band plan\n"
        "  --locator GRID    Maidenhead square (deliberately coarse ~4 km)\n"
        "  --lat N --lon N   exact coordinates; these win over a locator\n"
        "\nAccess and operator limits\n"
        // ★★ NAME THE SCOPE, BECAUSE THERE ARE NOW TWO PINS. This one is the whole machine: it
        //    opens — and guards — every radio on it. A radio can also hold a PIN of its OWN, and
        //    the only place to set that is the setup page, so say so here rather than let an
        //    owner conclude that one PIN per machine is all there is.
        "  --pin SECRET          the FULL SERVER PIN — who may CONNECT at all, on ALL radios.\n"
        "                        To lock ONE radio only, set that radio's own PIN on the setup\n"
        "                        page; either key then opens it.\n"
        "  --admin-pass SECRET   who may change settings that can DAMAGE the radio\n"
        "  --public              this receiver is shared with strangers: the admin page adds\n"
        "                        listeners, blocking and connection history. Without it the\n"
        "                        server behaves exactly as before — those panels are about\n"
        "                        managing people you do not know.\n"
        "  --decoder-max N       decoders (RTTY, WEFAX, FT8…) the whole machine runs at once;\n"
        "                        0 = the default for this hardware. Normally set by the benchmark.\n"
        "  --admin-idle MIN      re-lock admin controls after MIN idle (default 30, 0 = never).\n"
        "                        The session keeps running — only the controls lock.\n"
        "                        (bias-T, direct sampling, calibration). Set this on any\n"
        "                        receiver reachable from the internet.\n"
        "  --session-limit MIN   per-listener time limit; 0 = unlimited\n"
        "  --force-idle-saver    listeners may not switch idle power-saving off\n"
        "  --uncompressed MODE   off | choice | compat  (raw audio is ~20x the bytes;\n"
        "                        the Cloudflare tunnel always gets Opus; LAN and direct follow it)\n");
}

bool parse(int argc, char** argv, Opts& o) {
    // ★★ TWO PASSES, so --config can contribute arguments. The first pass flattens argv and splices
    // in anything a config file supplies; the second parses the result. File options come FIRST,
    // so an explicit command-line flag always overrides the file — which is what anyone would
    // expect when they run the binary by hand to test something.
    std::vector<std::string> args;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--config") {
            if (i + 1 >= argc) { std::fprintf(stderr, "--config needs a path\n"); std::exit(2); }
            if (!loadConfigFile(argv[++i], args)) return false;
        } else args.push_back(a);
    }
    const int n = (int)args.size();
    auto need = [&](int& i) -> const char* {
        if (i + 1 >= n) { std::fprintf(stderr, "%s needs a value\n", args[i].c_str()); std::exit(2); }
        return args[++i].c_str();
    };
    for (int i = 0; i < n; i++) {
        const std::string& a = args[i];
        if (a == "-h" || a == "--help") { usage(); return false; }
        else if (a == "--device") { o.device = std::atoi(need(i)); o.useUsb = true; o.deviceGiven = true; }
        // ★ --radio indexes the FLAT list across all three drivers; --device is the old
        //   dongle-only index, kept because existing installs pass it.
        // ★★★ A NUMBER OR A SERIAL, and the serial is the one to trust. Indices are positions in
        //     a list that CHANGES: an SDRplay held by another program does not enumerate at all,
        //     so the moment the RSP was busy the Airspy moved from 2 to 1 — and `--radio 1` then
        //     means a different radio than it did a minute earlier. Measured on the Pi, 2026-08-08,
        //     while the demo itself was pinned to `--radio 1`.
        //   ★ Anything non-numeric is a serial. Serials are what the config file stores.
        else if (a == "--radio") {
            // ★ The CONFIG form (vibe_serial.h): a person may paste the radio's own "IC-7300 03001234".
            //   Unchanged for every serial that already fits — and for an index.
            const std::string v = vibe::configSerial(need(i));
            o.useUsb = true; o.radioGiven = true;
            // ★★★ A SERIAL FIRST, AN INDEX ONLY IF IT IS NOT ONE. RTL serials are ALL DIGITS —
            //     "00000003" on this Pi, "00000001" from the factory — so "numeric means index"
            //     read a serial as index 3 and started the wrong radio entirely (measured
            //     2026-08-08: `--radio 00000003` reported "using Airspy HF+ 2"). Match against
            //     what is actually attached before falling back to a position.
            o.radioSerial.clear(); o.radio = -1;
            for (const auto& r : vibe::detectRadios())
                if (r.serial == v) { o.radioSerial = v; break; }
            if (o.radioSerial.empty()) {
                if (!v.empty() && v.find_first_not_of("0123456789") == std::string::npos)
                    o.radio = std::atoi(v.c_str());
                else
                    o.radioSerial = v;   // a serial we cannot see yet; fail with a clear reason later
            }
        }
        /* ★★★ THE PARENT'S OWN FLAG, AND IT CANNOT BE READ AS A POSITION. `--radio` has to guess
         *     between a serial and an index, and it guesses by asking what is attached RIGHT NOW —
         *     so a radio that is momentarily absent, or one whose serial happens to be all digits,
         *     falls through to "index N" and starts something else or nothing at all. That is not a
         *     risk worth carrying on the path the front door uses for EVERY child it spawns, where
         *     the value is always a serial and never a position.
         *  ★★ Measured 2026-08-26 on the only HackRF anyone testing this owns: the front door
         *     spawned `--radio 4` for a radio whose serial is "4", the child could not match it
         *     against the attached list, read it as index 4 on a machine with one radio, and died
         *     with "no HackRF at that index". The serial was right; the ARGUMENT was ambiguous.
         *  ★ `--radio` keeps its guessing for humans typing it, where "the third radio" is a
         *    reasonable thing to mean. */
        else if (a == "--radio-serial") {
            o.useUsb = true; o.radioGiven = true;
            o.radio = -1;
            o.radioSerial = vibe::configSerial(need(i));   // ★ the config form; a no-op for one that fits
        }
        /* ★★★ AN ICOM, NAMED DIRECTLY (receive only — docs/ICOM-SUPPORT-PLAN.md). The front door names an
         *     Icom by `--radio-serial` like any radio (detectRadios lists it); this is for a person or a
         *     test pointing at one port: `--icom usb`, `--icom usb:1-1.2`, or `--icom /dev/ttyX
         *     --icom-tty-ok` (tools/icom/fake-icom serves a pty). */
        else if (a == "--icom")             { o.icomPort = need(i); o.icomGiven = true; o.useUsb = true; }
        else if (a == "--icom-baud")        { o.icomBaud = std::atoi(need(i)); }
        else if (a == "--icom-civ")         { o.icomCiv = (int)std::strtol(need(i), nullptr, 16); }
        else if (a == "--icom-audio")       { o.icomAudio = need(i); }
        else if (a == "--icom-scope-speed") { o.icomScopeSpeed = std::atoi(need(i)); }
        else if (a == "--icom-tty-ok")      { o.icomTtyOk = true; }
        else if (a == "--icom-open-tuning") { o.icomTuneLock = false; }   // ★ the default since 2026-11-04; kept for old scripts
        else if (a == "--icom-tune-lock")   { o.icomTuneLock = true; }
        else if (a == "--icom-power-on")    { o.icomPowerOn = true; }
        else if (a == "--icom-no-auto-off") { o.icomAutoOff = false; }
        else if (a == "--icom-off-delay")   { o.icomOffDelayMin = vsconfig::icomOffDelayValid(std::atoi(need(i))); }
        // ★ TESTS ONLY: how many seconds one minute of "Switch off after" lasts (default 60), so a test waits seconds.
        else if (a == "--icom-off-delay-scale") { o.icomOffDelayScale = std::max(0.01, std::atof(need(i))); }
        else if (a == "--icom-rf-open")     { o.icomRfOpen = true; }   // ★ ignored since 2026-11-04 (the SDRs' gain rules apply)
        else if (a == "--tcp") {
            o.useUsb = false;
            std::string v = need(i);
            auto c = v.rfind(':');
            if (c == std::string::npos) { std::fprintf(stderr, "--tcp wants HOST:PORT\n"); std::exit(2); }
            o.tcpHost = v.substr(0, c);
            o.tcpPort = std::atoi(v.c_str() + c + 1);
        }
        else if (a == "--freq")      o.freq     = std::atof(need(i));
        else if (a == "--rate")      o.rate     = std::atof(need(i));
        else if (a == "--gain")      o.gain     = std::atoi(need(i));
        else if (a == "--mode")      o.mode     = need(i);
        /* ★★★ THE HOUSEKEEPING CHATTER, BACK ON. Off by default since 2026-09-20: the per-second
         *     DSP-load, ghost-observer and hand-off lines were ~89% of a measured 60 MB/day on the
         *     Pi 500, and an end user's receiver must not spend its disk saying everything is
         *     normal. Our own debug boxes put --verbose in VIBESERVER_ARGS and keep the lot.
         * ★ setenv, not a direct call: the shim reads VIBE_VERBOSE once, lazily, at its first log
         *   — and this runs before any of it. Keeps one owner of the default (the shim). */
        else if (a == "--verbose")   { ::setenv("VIBE_VERBOSE", "1", 1); }
        else if (a == "--fft")       o.fftSize  = std::atoi(need(i));
        else if (a == "--fps")       o.fftRate  = std::atof(need(i));
        else if (a == "--port")      { o.port = std::atoi(need(i)); o.portGiven = true; }
        else if (a == "--pin")       o.pin      = need(i);
        else if (a == "--max-bw")    o.maxBw    = std::atof(need(i));
        else if (a == "--max-fps")   o.maxFps   = std::atof(need(i));
        else if (a == "--lock-rate") o.lockRate = std::atof(need(i));
        else if (a == "--lock-freq") o.lockFreq = std::atof(need(i));
        else if (a == "--users")     o.users    = std::atoi(need(i));
        else if (a == "--channels")  o.channels = need(i);
        else if (a == "--no-zoom-spectrum") o.zoomSpectrum = false;
        else if (a == "--zoom-spectrum")    o.zoomSpectrum = true;
        else if (a == "--ask-before-tuning") o.askBeforeTuning = true;
        else if (a == "--bg-decode")      o.bgDecode        = need(i);
        else if (a == "--dx-scan")        o.dxScan          = need(i);
        else if (a == "--gallery-mb")     o.galleryMb       = std::atoi(need(i));
        else if (a == "--idle-grace") o.idleGrace = std::atof(need(i));
        else if (a == "--rf-notch")   o.rfNotch  = true;
        else if (a == "--dab-notch")  o.dabNotch = true;
        else if (a == "--no-web")    o.web      = false;
        else if (a == "--rtltcp-port") o.rtlTcpPort = std::atoi(need(i));
        else if (a == "--lan-only")  o.lanOnly  = true;
        else if (a == "--admin-pass")     o.adminPass       = need(i);
        else if (a == "--beast-in")       o.beastIn         = need(i);   // ★★ beta96 diagnostic: ADS-B-only from a Beast output
        else if (a == "--agc-lock")       o.agcLock         = 1;   // ★ the owner's AGC lock, from the command line (tests)
        else if (a == "--trusted-proxies") o.trustedProxies = need(i);
        else if (a == "--session-limit")  o.sessionLimitMin = std::atoi(need(i));
        else if (a == "--admin-idle")     o.adminIdleMin    = std::atoi(need(i));
        else if (a == "--decoder-max")    o.decoderMax      = std::atoi(need(i));
        else if (a == "--public")         o.publicSharing   = true;
        // ★★★ "RUN THE SERVER, USING THE STORED CONFIG, AND DO NOT SHOW THE SETUP SCREEN."
        //     It sets nothing — the config file already has it all. It exists because the ONLY
        //     way to reach the server was to pass some other flag, and a user on a machine with
        //     no systemd found that out the hard way: `vibeserver` gave them the setup screen,
        //     whose "restart the server" does nothing without a service, so no server ever ran —
        //     while `vibeserver --device 0` worked perfectly and looked like a lucky accident.
        //     Now there is an honest way to say it, and the setup screen can offer it.
        else if (a == "--serve")          { o.supervised = true; /* config supplies the rest */ }
        // ★★★ BE THE FRONT DOOR AND NOTHING ELSE — for a host that runs the radio ITSELF.
        //     On Linux the front door forks one process per radio, because nothing else will. On
        //     ANDROID that is backwards: the app already holds the USB file descriptor (it comes
        //     from UsbManager in Kotlin and cannot be re-opened by a child), so the APP is the
        //     radio and the front door is the part that owns no hardware. Inverting it that way
        //     means the child needs no USB, no permission and no descriptor passed to it — it is a
        //     pure network process that routes to the radio over the hand-off socket exactly as it
        //     does on a Pi.
        //     ★ Without this the child would fork a SECOND copy of a radio the app is already
        //       serving, and the two would fight over the device.
        else if (a == "--no-supervise")   o.noSupervise = true;
        else if (a == "--handheld-radio") { /* ★ read by the pre-scan in main() — see g_handheldChild */ }
        else if (a == "--release-when-idle") o.releaseWhenIdle = true;
        else if (a == "--always-on")      o.alwaysOn = true;   // ★★★ b101
        else if (a == "--uncompressed")   { std::string v = need(i);
            o.uncompressed = (v == "choice") ? 1 : (v == "compat") ? 2 : 0; }
        else if (a == "--name")     o.rxName  = need(i);
        else if (a == "--place")    o.rxPlace = need(i);
        else if (a == "--country")  o.rxIso   = need(i);
        else if (a == "--locator")  o.rxGrid  = need(i);
        else if (a == "--lat")      o.rxLat   = need(i);
        else if (a == "--lon")      o.rxLon   = need(i);
        // ★★★ AN UNKNOWN ARGUMENT MUST NOT KEEP A RECEIVER OFFLINE. This printed the usage and
        // exited 2, which for a SERVICE means systemd restarts it, it exits 2 again, and the radio
        // stays down until somebody SSHs in — from one stray token in a config file
        // (Stuart, 2026-08-01: the service would not come back after a save).
        // ★★ For a box in a loft, resilience beats strictness: say so loudly enough that it cannot
        // be missed in the journal, ignore the token, and serve. One ignored setting is a far
        // better outcome than no receiver.
        // ★ Typed at a terminal it is still obvious — the warning is the first thing on screen, and
        // `vibeserver --help` is one command away.
        else std::fprintf(stderr, "VibeServer: ignoring unknown option \"%s\" "
                                  "(run `vibeserver --help` for the list)\n", a.c_str());
    }
    return true;
}

/** ★ The address to publish in the mDNS A record: this machine's first non-loopback IPv4.
 *  Deliberately the same thing `hostname -I | awk '{print $1}'` gives, because that is the address
 *  the TUI prints and the two must agree — an owner told one address and advertised another has
 *  no way to work out which is real. */
std::string primaryIpv4() {
    struct ifaddrs* ifa = nullptr;
    if (getifaddrs(&ifa) != 0) return "";
    std::string out;
    for (struct ifaddrs* p = ifa; p; p = p->ifa_next) {
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET) continue;
        if (!(p->ifa_flags & IFF_UP) || (p->ifa_flags & IFF_LOOPBACK)) continue;
        char buf[INET_ADDRSTRLEN] = {0};
        auto* sin = (struct sockaddr_in*)p->ifa_addr;
        if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof buf)) { out = buf; break; }
    }
    freeifaddrs(ifa);
    return out;
}

/** Seed `o` from a stored config. ★ Called BEFORE the command-line pass, which is the whole
 *  precedence rule in one line: config.json supplies the defaults, the command line overrides
 *  them. Someone running the binary by hand to test something must always win over the file. */
void applyConfig(const vsconfig::Config& c, Opts& o) {
    o.rxName = c.name; o.rxPlace = c.place; o.rxIso = c.country;
    o.rxGrid = c.locator; o.rxLat = c.lat; o.rxLon = c.lon;
    o.pin = c.pin; o.radioPin = c.radioPin; o.adminPass = c.adminPass; o.trustedProxies = c.trustedProxies;
    o.sessionLimitMin = c.sessionLimitMin;
    o.gainLimits = c.gainLimits; o.restGain = c.restGain; o.agcLock = c.agcLock;
    o.ifBwLimits = c.ifBwLimits;
    o.gainLock = c.gainLock; o.gainLocks = c.gainLocks;
    o.ifGrLimits = c.ifGrLimits; o.gainSplits = c.gainSplits; o.gainCurves = c.gainCurves;
    o.rateLock = c.rateLock; o.dabRateBoost = c.dabRateBoost; o.adsb256 = c.adsb256; o.ism256 = c.ism256; o.rawIq = c.rawIq; o.rawIqMax = c.rawIqMax; o.rawIqLanMaxHz = c.rawIqLanMaxHz; o.nbWide = c.nbWide; o.vfoB = c.vfoB;
    o.blockedModes = c.blockedModes;
    o.rtlAgc = c.rtlAgc; o.tunerBwAuto = c.tunerBwAuto;
    o.adminIdleMin    = c.adminIdleMin;
    o.publicSharing   = (c.sharing == vsconfig::Sharing::Public);
    o.updateSrvHour = c.updateSrvHour; o.updateSrvDay = c.updateSrvDay;
    o.updateAllHour = c.updateAllHour; o.updateAllDay = c.updateAllDay;
    o.freq = c.landingFreq > 0 ? c.landingFreq : c.freq;
    o.rate = c.rate;
    o.lockFreq = c.lockFreq; o.lockRate = c.lockRate;
    o.gain = c.gain;
    // ★★★ THE OWNER'S RESTING GAIN WINS AT START. `gain` is whatever was last applied — which may
    //     be a LISTENER's setting, saved because an admin adjustment must survive a restart. If
    //     the owner has named a gain to come back to, coming back to something else is precisely
    //     the fault the resting gain exists to prevent: a receiver that restarts overloaded
    //     because of what the last visitor did. -1 = they have not named one, so nothing changes.
    if (c.restGain >= 0) o.gain = c.restGain;
    o.mode = c.demodMode;
    o.users = c.users;
    o.maxBw = c.maxBw; o.maxFps = c.maxFps; o.fftRate = c.fftRate;
    o.uncompressed = c.uncompressed;
    o.releaseWhenIdle = c.releaseWhenIdle;
    o.idleGrace = c.idleGrace;
    o.alwaysOn = c.alwaysOn;
    o.rfNotch = c.rfNotch; o.dabNotch = c.dabNotch; o.zoomSpectrum = c.zoomSpectrum; o.sharedExtras = c.sharedExtras;
    o.autoNotch = c.autoNotch; o.userNotch = c.userNotch;
    // ★ The aerial (GitHub #29) — carried in BOTH directions with its neighbours. A field copied
    //   one way only is the fault this file already records, and it is silent both ways.
    o.antennaPort = c.antennaPort; o.antennaPortLocked = c.antennaPortLocked;
    o.fm = c.fm;
    o.antennaMap = c.antennaMap;
    o.rspHdr = c.rspHdr; o.rspAmNotch = c.rspAmNotch; o.rspExtRef = c.rspExtRef;
    o.icomPort = c.icomPort; o.icomBaud = c.icomBaud; o.icomCiv = c.icomCiv; o.icomAudio = c.icomAudio;
    o.icomScopeSpeed = c.icomScopeSpeed; o.icomTuneLock = c.icomTuneLock; o.icomRfOpen = c.icomRfOpen; o.icomTtyOk = c.icomTtyOk; o.icomPowerOn = c.icomPowerOn; o.icomOffDelayMin = c.icomOffDelayMin; o.icomAutoOff = c.icomAutoOff;
    o.dabAgcOverride = c.dabAgcOverride; o.dabAgcTarget = c.dabAgcTarget; o.rfAgc = c.rfAgc; o.rspDabDecim = c.rspDabDecim; o.rfAgcStart = c.rfAgcStart; o.rspVibeAgc = c.rspVibeAgc;
    o.agcSet = c.agcSet; o.agcSetLock = c.agcSetLock;
    o.port = c.port; o.web = c.web;
}

/** The reverse, so a running server can hand the setup page what it is ACTUALLY doing rather than
 *  what the file last said — the two differ the moment anyone passes a flag. */
void configFromOpts(const Opts& o, vsconfig::Config& c) {
    c.name = o.rxName; c.place = o.rxPlace; c.country = o.rxIso;
    c.locator = o.rxGrid; c.lat = o.rxLat; c.lon = o.rxLon;
    c.pin = o.pin; c.adminPass = o.adminPass; c.trustedProxies = o.trustedProxies;
    c.sessionLimitMin = o.sessionLimitMin;
    c.gainLimits = o.gainLimits; c.restGain = o.restGain; c.agcLock = o.agcLock;
    c.ifBwLimits = o.ifBwLimits;
    c.gainLock = o.gainLock; c.gainLocks = o.gainLocks;
    c.ifGrLimits = o.ifGrLimits; c.gainSplits = o.gainSplits; c.gainCurves = o.gainCurves;
    c.rateLock = o.rateLock; c.dabRateBoost = o.dabRateBoost; c.adsb256 = o.adsb256; c.ism256 = o.ism256; c.rawIq = o.rawIq; c.rawIqMax = o.rawIqMax; c.rawIqLanMaxHz = o.rawIqLanMaxHz; c.nbWide = o.nbWide; c.vfoB = o.vfoB;
    c.blockedModes = o.blockedModes;
    c.rtlAgc = o.rtlAgc; c.tunerBwAuto = o.tunerBwAuto;
    c.adminIdleMin    = o.adminIdleMin;
    c.sharing         = o.publicSharing ? vsconfig::Sharing::Public : vsconfig::Sharing::Local;
    c.updateSrvHour = o.updateSrvHour; c.updateSrvDay = o.updateSrvDay;
    c.updateAllHour = o.updateAllHour; c.updateAllDay = o.updateAllDay;
    c.freq = o.freq; c.rate = o.rate;
    c.lockFreq = o.lockFreq; c.lockRate = o.lockRate;
    c.gain = o.gain; c.demodMode = o.mode;
    c.users = o.users;
    c.maxBw = o.maxBw; c.maxFps = o.maxFps; c.fftRate = o.fftRate;
    c.uncompressed = o.uncompressed;
    c.releaseWhenIdle = o.releaseWhenIdle;
    c.idleGrace = o.idleGrace;
    c.alwaysOn = o.alwaysOn;
    c.rfNotch = o.rfNotch; c.dabNotch = o.dabNotch; c.zoomSpectrum = o.zoomSpectrum; c.sharedExtras = o.sharedExtras;
    c.autoNotch = o.autoNotch; c.userNotch = o.userNotch;
    c.antennaPort = o.antennaPort; c.antennaPortLocked = o.antennaPortLocked;
    c.fm = o.fm;
    c.antennaMap = o.antennaMap;
    c.rspHdr = o.rspHdr; c.rspAmNotch = o.rspAmNotch; c.rspExtRef = o.rspExtRef;
    c.icomPort = o.icomPort; c.icomBaud = o.icomBaud; c.icomCiv = o.icomCiv; c.icomAudio = o.icomAudio;
    c.icomScopeSpeed = o.icomScopeSpeed; c.icomTuneLock = o.icomTuneLock; c.icomRfOpen = o.icomRfOpen; c.icomTtyOk = o.icomTtyOk; c.icomPowerOn = o.icomPowerOn; c.icomOffDelayMin = o.icomOffDelayMin; c.icomAutoOff = o.icomAutoOff;
    c.dabAgcOverride = o.dabAgcOverride; c.dabAgcTarget = o.dabAgcTarget; c.rfAgc = o.rfAgc; c.rspDabDecim = o.rspDabDecim; c.rfAgcStart = o.rfAgcStart; c.rspVibeAgc = o.rspVibeAgc;
    c.agcSet = o.agcSet; c.agcSetLock = o.agcSetLock;
    c.port = o.port; c.web = o.web;
    c.mode = o.lockFreq > 0 ? vsconfig::Mode::LockedRange : vsconfig::Mode::SingleUser;
}

}  // namespace

/** ★★★ WHERE THE HAND-OFF SOCKETS LIVE — AND IT CANNOT ASSUME systemd.
 *
 *  RuntimeDirectory= in the unit gives us /run/vibeserver, owned and writable. But VibeServer also
 *  runs where there is no systemd at all — tgcfabian's is a chroot on an Android phone — and there
 *  ProtectSystem, RuntimeDirectory and the rest simply do not exist. A path that only works under
 *  a service manager would leave those installs with a front door that can route nothing, and the
 *  only symptom would be "no such file or directory" for every radio.
 *
 *  ★ So: honour an explicit override, else try /run/vibeserver, else fall back beside the state
 *    directory, else /tmp. Every process on the machine computes it the SAME way, which is what
 *    makes the front door and the radios agree without being told.
 */
/** ★★★ WHERE THIS MACHINE KEEPS ITS DATA — and it is NOT /var/lib on every machine.
 *
 *  The EiBi schedule, the country and network registries, the ban list, the connection log and the
 *  spectrogram were all hardcoded to /var/lib/vibeserver. That is right on a Pi and WRONG on a
 *  Mac, where the directory does not exist and cannot be created without root — so every one of
 *  those silently failed there:
 *      sh: /var/lib/vibeserver/asn.tsv.tmp: No such file or directory
 *      curl: (23) Failure writing output to destination
 *  which surfaced as "EiBi doesn't download", no country flags, and no network blocking (Stuart,
 *  2026-08-11, running Full mode on macOS).
 *
 *  ★★ IT ALSO EXPLAINS TWO FAILING TESTS I MISREAD ALL DAY. test-geoip and test-asndb fail on a
 *     Mac for exactly this reason, and I dismissed them three times as "network-dependent
 *     downloads". They were a portability bug wearing a network error's clothes — the message says
 *     "could not download", so that is what I read, and the line above it said the real cause.
 *     ★ Lesson: when a failure has TWO lines, read the first one.
 *
 *  ★ VIBESERVER_DATA_DIR overrides, which is how the Mac app points at Application Support.
 *    Falls back to the Linux location, then to the user's own directory, so a non-root run on any
 *    platform still works instead of failing to write.
 */
static std::string vsDataDir() {
    static std::string cached;
    if (!cached.empty()) return cached;
    auto usable = [](const std::string& d) {
        ::mkdir(d.c_str(), 0755);
        return ::access(d.c_str(), W_OK | X_OK) == 0;
    };
    if (const char* e = getenv("VIBESERVER_DATA_DIR"); e && *e && usable(e)) { cached = e; return cached; }
#if defined(__APPLE__)
    if (const char* home = getenv("HOME"); home && *home) {
        const std::string d = std::string(home) + "/Library/Application Support/VibeServer";
        if (usable(d)) { cached = d; return cached; }
    }
#endif
    if (usable("/var/lib/vibeserver")) { cached = "/var/lib/vibeserver"; return cached; }
    if (const char* home = getenv("HOME"); home && *home) {
        const std::string d = std::string(home) + "/.vibeserver";
        if (usable(d)) { cached = d; return cached; }
    }
    cached = "/tmp/vibeserver";
    ::mkdir(cached.c_str(), 0700);
    return cached;
}

/** ★★★ THE GALLERY'S FOLDER (Stuart 12-08: "can we make the gallery folder a no index folder on install?"). On a Mac,
 *  Spotlight imports every picture the decoders write (WEFAX, SSTV, APT…) and hands each to mediaanalysisd, which ran
 *  at 90–200 % of a core on the Air for as long as VibeServer was writing — it stopped when VibeServer quit. A folder
 *  whose name ends in ".noindex" is skipped by Spotlight, with no root and no setting to change, so on macOS the gallery
 *  lives in "gallery.noindex". An existing "gallery" is RENAMED once (atomic; whichever process starts first does it,
 *  the rest find the new name) — nothing is copied or lost. If the rename cannot be done, the old folder is used as
 *  before. Every other platform keeps "gallery". */
#if defined(__APPLE__)
/** ★★ 12-08 A LEFTOVER `gallery` BESIDE gallery.noindex (an older VibeServer run after the move — Stuart's Air during an
 *  A/B with 103-2 wrote 93 files there) is merged in: every file the new folder does not already have is moved across;
 *  one it DOES have (a day's station log written by both) is kept whole under gallery.noindex/from-old-gallery/, never
 *  spliced into the live file. Then the old folder goes, so Spotlight and mediaanalysisd have nothing left to scan. */
static void vsMergeGalleryInto(const std::string& from, const std::string& to, const std::string& spare) {
    DIR* d = ::opendir(from.c_str());
    if (!d) return;
    while (dirent* e = ::readdir(d)) {
        const std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        const std::string src = from + "/" + n, dst = to + "/" + n;
        struct stat st{};
        if (::lstat(src.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            ::mkdir(dst.c_str(), 0755);
            vsMergeGalleryInto(src, dst, spare.empty() ? spare : spare + "/" + n);
            ::rmdir(src.c_str());
        } else if (n == ".lock") {
            ::unlink(src.c_str());
        } else if (::access(dst.c_str(), F_OK) != 0) {
            std::rename(src.c_str(), dst.c_str());
        } else if (spare.empty()) {
            ::unlink(src.c_str());   // ★ keepClashes false: the new folder's copy wins
        } else {
            std::string p;   // mkdir -p spare
            for (size_t i = 0; i <= spare.size(); ++i) if (i == spare.size() || spare[i] == '/') { p = spare.substr(0, i); if (!p.empty()) ::mkdir(p.c_str(), 0755); }
            std::rename(src.c_str(), (spare + "/" + n).c_str());
        }
    }
    ::closedir(d);
}
#endif

/** ★★ 12-08 A data folder Spotlight must leave alone, on a Mac: <data>/<name>.noindex. The old <data>/<name> is renamed
 *  once; a leftover one beside it (an older build run after the move) is merged in — see vsMergeGalleryInto.
 *  `keepClashes`: a file both have is kept aside under <name>.noindex/from-old-<name>/ (the gallery: pictures and logs
 *  are the owner's) — or dropped (ADS-B: tables re-download, the owner's logos were copied in already). The gallery's
 *  append-only index.jsonl is appended, never set aside. Other platforms: <data>/<name>, as always. */
static std::string vsNoIndexDir(const std::string& name, bool keepClashes) {
#if defined(__APPLE__)
    static std::mutex mu;
    static std::map<std::string, std::string> cache;
    std::lock_guard<std::mutex> lk(mu);
    if (auto it = cache.find(name); it != cache.end()) return it->second;
    const std::string oldDir = vsDataDir() + "/" + name, newDir = vsDataDir() + "/" + name + ".noindex";
    struct stat st{};
    const bool haveNew = ::stat(newDir.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
    const bool haveOld = ::stat(oldDir.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
    if (!haveNew && haveOld && std::rename(oldDir.c_str(), newDir.c_str()) != 0 &&
        !(::stat(newDir.c_str(), &st) == 0 && S_ISDIR(st.st_mode))) {   // ★ another process may have just done it
        std::fprintf(stderr, "VibeServer: %s left at %s (could not rename it to %s.noindex)\n", name.c_str(), oldDir.c_str(), name.c_str());
        return cache[name] = oldDir;
    }
    if (!haveNew && haveOld) std::fprintf(stderr, "VibeServer: %s moved to %s (Spotlight skips it)\n", name.c_str(), newDir.c_str());
    if (haveNew && haveOld) {   // ★ claim it first (one rename — only one radio's process wins), then merge at leisure
        const std::string claim = vsDataDir() + "/" + name + "-merging-" + std::to_string((long)::getpid()) + ".noindex";
        if (std::rename(oldDir.c_str(), claim.c_str()) == 0) {
            /* ★ The gallery's list (index.jsonl) is APPEND-ONLY, one line per change keyed by file name (vibe_gallery.h):
             *  the old one's lines go on the end of the live one, under the gallery's own lock (another radio's process
             *  may be appending), so the pictures and logs moved across are listed too — not stranded unlisted. */
            const std::string oi = claim + "/index.jsonl", ni = newDir + "/index.jsonl";
            if (name == "gallery" && ::access(oi.c_str(), F_OK) == 0 && ::access(ni.c_str(), F_OK) == 0) {
                const int lf = ::open((newDir + "/.lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
                if (lf >= 0) ::flock(lf, LOCK_EX);
                FILE* in = std::fopen(oi.c_str(), "rb");
                FILE* out = std::fopen(ni.c_str(), "ab+");
                bool ok = in && out;
                if (ok) {
                    std::fseek(out, 0, SEEK_END);
                    if (std::ftell(out) > 0) {   // ★ the live file's last line must be whole before ours start
                        std::fseek(out, -1, SEEK_END);
                        const int last = std::fgetc(out);
                        std::fseek(out, 0, SEEK_END);
                        if (last != '\n') ok = std::fputc('\n', out) != EOF;
                    }
                    char buf[65536]; size_t k; int lastc = '\n';
                    while (ok && (k = std::fread(buf, 1, sizeof buf, in)) > 0) { ok = std::fwrite(buf, 1, k, out) == k; lastc = buf[k - 1]; }
                    if (ok && lastc != '\n') ok = std::fputc('\n', out) != EOF;
                }
                if (in) std::fclose(in);
                if (out) ok = (std::fclose(out) == 0) && ok;
                if (lf >= 0) { ::flock(lf, LOCK_UN); ::close(lf); }
                if (ok) ::unlink(oi.c_str());   // ★ appended: gone; otherwise kept aside like any clash
            }
            vsMergeGalleryInto(claim, newDir, keepClashes ? newDir + "/from-old-" + name : std::string());
            ::rmdir(claim.c_str());
            std::fprintf(stderr, "VibeServer: an old %s folder was merged into %s\n", name.c_str(), newDir.c_str());
        }
    }
    return cache[name] = newDir;
#else
    (void)keepClashes;
    return vsDataDir() + "/" + name;
#endif
}
static std::string vsGalleryDir() { return vsNoIndexDir("gallery", true); }

static std::string handoffDir() {
    auto usable = [](const std::string& d) {
        ::mkdir(d.c_str(), 0700);
        return ::access(d.c_str(), W_OK | X_OK) == 0;
    };
    if (const char* e = getenv("VIBESERVER_RUNTIME_DIR"); e && *e) { if (usable(e)) return e; }
#ifdef _WIN32
    // ★ Windows: beside the config (%ProgramData%/VibeServer/run). AF_UNIX on Windows is a file in a
    //   folder like any other; the 108-byte path limit leaves ample room for <serial>.sock here.
    { const std::string d = vsconfig::defaultDir() + "/run"; if (usable(d)) return d; }
    return "";
#else
    if (usable("/run/vibeserver"))            return "/run/vibeserver";
    if (usable("/var/lib/vibeserver/run"))    return "/var/lib/vibeserver/run";
    const std::string t = "/tmp/vibeserver-" + std::to_string((int)getuid());
    if (usable(t)) return t;
    return "";   // ★ No home for them: routing is simply off, and the caller says so.
#endif
}

/** ★★★ ONE PROCESS PER RADIO, ENFORCED — because "the radio is in use by another program on this
 *      machine" turned out to mean US. tgcfabian's log shows a reacquire succeeding, no IQ arriving,
 *      and then eleven `usb_claim_interface error -6` in a row before the server concluded another
 *      program had the dongle and let go. Nothing else on that box wanted it: a second copy of the
 *      same radio process did (2026-08-09).
 *
 * ★★★ IT IS EASY TO END UP WITH TWO. Without systemd the front door forks its own radios, so every
 *     `vibeserver --serve` started by hand adds a set; a self-restart, a crash recovery or an
 *     impatient second launch each do the same. systemd refuses to run a unit twice and that is
 *     exactly the protection a bare process does not get for free.
 *
 * ★★ flock, not a pid file. The lock dies WITH the process — including a SIGKILL, a power cut, or
 *    the orphan case — so there is no stale file to reason about and nothing to clean up. The fd is
 *    deliberately leaked: it must outlive this function and live as long as the process.
 * ★ Refusing is not an error. Exiting 0 with a plain sentence is right for something a person does
 *   by accident; a failure code here would put a red line in a journal for a non-event.
 */
static bool claimRadioLock(const std::string& serial) {
    if (serial.empty()) return true;                 // nothing to key a lock on
    const std::string dir = handoffDir();
    if (dir.empty()) return true;                    // no writable home; do not block startup
    const std::string path = dir + "/" + serial + ".lock";
    const int fd = ::open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0) return true;                         // cannot lock: carry on rather than refuse
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        std::printf("VibeServer: radio %s is already being served by another VibeServer on this "
                    "machine — leaving it to that one.\n", serial.c_str());
        ::close(fd);
        return false;
    }
    return true;                                     // fd intentionally leaked; the lock is the point
}

/** ★★★ IS THERE ANYTHING ELSE TO START THE RADIOS? `vibeserver-radios` is a systemd unit, and
 *      systemd is not a given: tgcfabian runs this in a chroot with no init at all, and the same is
 *      true of Docker and WSL. Both halves are checked — `systemctl` on PATH means little if
 *      nothing is listening to it, and /run/systemd/system is the documented way to ask whether
 *      systemd is actually the running init. */
static bool haveServiceManager() {
    return ::access("/run/systemd/system", F_OK) == 0;
}
/** ★★ b101 WHICH supervisor (restart_target.h): our container's (vibeserver/docker makes /run/systemd/system on purpose,
 *  so haveServiceManager() is true there too — but its vsd-unit is not systemd), real systemd, or none. */
static vsrestart::Supervisor supervisorKind() {
    if (!haveServiceManager()) return vsrestart::Supervisor::None;
    return vibeInContainer() ? vsrestart::Supervisor::Container : vsrestart::Supervisor::Systemd;
}
/** ★ When THIS process started (wall clock): a restart request older than this was written before it read the config. */
static const std::time_t g_processStartWall = std::time(nullptr);

/** ★★★ THE FRONT DOOR OWNS NO RADIO — SO SOMETHING HAS TO START THE ONES BEHIND IT.
 *
 *      On a systemd box that is `vibeserver-radios`, which reconciles one `vibeserver@<serial>`
 *      unit per radio. On a box WITHOUT systemd nothing did, and the result was a server that
 *      looked completely dead: the front door came up, listed the radio, printed its port — and
 *      every request for it failed with `handoff to /run/vibeserver/4.sock failed (No such file or
 *      directory)`, because no process had ever created that socket. The page says "That radio is
 *      not answering at the moment", which reads as broken hardware. tgcfabian lost an evening to it,
 *      wiped his config five times, and was right every time that nothing else held his SDR.
 *
 * ★★★ AND IT IS A REGRESSION I CAUSED. A headless server is forced to Full mode (see the
 *     `srv.fullMode = true` block above), Full mode means a front door, and a front door means
 *     separate radio processes. Before that, one process owned the radio and no supervisor was
 *     needed — so V2 worked on his machine and V3 could not, on identical hardware. Forcing an
 *     architecture is only safe if you also ship the thing that architecture depends on.
 *
 * ★ Deliberately minimal: fork/exec ourselves with `--radio <serial>`, and kill the children when
 *   we go. No process groups, no double-fork, and NO RESTART-ON-DEATH — systemd's `Restart=always`
 *   does that properly where it exists, and this only has to cover the case where it does not. A
 *   radio process that dies here stays dead until the server is restarted; that is worth knowing
 *   and worth fixing later, but it is not what was broken.
 */
static std::vector<pid_t> g_radioKids;
#ifdef _WIN32
/* ★ Windows: which serial each of g_radioKids serves (same index), so ONE radio can be started after a TV stick is
 *  switched to SDR, or stopped before it is given back — without restarting the others. */
static std::vector<std::string> g_radioKidSerials;
static std::mutex g_radioKidsMtx;
#endif
/** ★ beta92: this process started no radio processes (a radio, or a front door under a service manager) — its exit
 *  needs no reap, so it may end without exit()'s destructors (endProcessAfterStop). Read on the main thread at the
 *  end, after every writer of the list (start-up, the supervisor) has finished. */
static bool noRadioKids() {
#ifdef _WIN32
    std::lock_guard<std::mutex> lk(g_radioKidsMtx);
#endif
    for (pid_t p : g_radioKids) if (p > 0) return false;
    return true;
}

/** ★★★ ASK NICELY, THEN INSIST. A radio process that will not go leaves the SDR claimed and the
 *      terminal full of its DSP log — precisely what tgcfabian hit: Ctrl-C returned his shell while
 *      "[VibeLocalSDR] dsp load" kept scrolling from a process he could no longer find, because it
 *      had been orphaned and reparented away from the tree he was looking at (2026-08-09).
 *      "I can't even find it in my htop" is the signature of an orphan.
 *  ★ Two seconds is generous for a clean stop and short enough that nobody sits wondering. */
#ifdef __APPLE__
/* ★★★ 12-12 THE MAC'S RADIO SUPERVISOR (Stuart 12-12, the Air under Run as a service: the dock was out when the service
 *  started, the RX888's process found nothing and exited "absent", and when the dock went back NOTHING started it again —
 *  on Linux that is systemd + the udev replug rule; a Mac has neither). superviseRadiosMac, started by startRadios:
 *    • a radio process that EXITS ABSENT (kRadioAbsentExit) is not retried on a timer (Stuart 11-18: no process restarting
 *      every few seconds for a radio that is not there) — it is started again once the USB bus CHANGES (a descriptor
 *      count, never an open: usbBusCounts). The radio process loads firmware into a cold RX888 itself, so a dock that is
 *      re-plugged (bootloader 04b4:00f3) is on the air within seconds;
 *    • any other exit (a crash, a signal) is started again after 5 s, doubling to 60 s if it keeps failing; a run longer
 *      than 2 min resets that;
 *    • a radio's own restart re-execs in place (same pid) and never reaches here.
 *  g_radioKidSerialsMac[i] is g_radioKids[i]'s serial. reapRadios sets g_reaping first so nothing restarts under it. */
static std::vector<std::string> g_radioKidSerialsMac;
static std::mutex g_radioKidsMacMtx;
static std::atomic<bool> g_reaping{false};
#endif
void reapRadios() {
#ifdef __APPLE__
    g_reaping.store(true);
    std::lock_guard<std::mutex> macLk(g_radioKidsMacMtx);
#endif
#ifdef _WIN32
    /* ★★ Windows: CTRL_BREAK to each radio's process group is the SIGTERM — the radio's own handler runs
     *    its normal stop, which CLOSES THE DONGLE (and so hands a UsbDk-borrowed device back to Windows).
     *    Then the same two seconds, then TerminateProcess. The Job Object is the net under all of it. */
    for (pid_t p : g_radioKids) if (p > 0) vibeproc::askToStop(p);
    for (pid_t p : g_radioKids) {
        if (p <= 0) continue;
        if (vibeproc::waitChild(p, 2000) == -2) { vibeproc::killChild(p); vibeproc::waitChild(p, -1); }
    }
#else
    for (pid_t p : g_radioKids) if (p > 0) ::kill(p, SIGTERM);
    for (pid_t p : g_radioKids) {
        if (p <= 0) continue;
        int st = 0;
        bool gone = false;
        for (int i = 0; i < 40 && !gone; i++) {          // 40 x 50 ms = 2 s
            if (::waitpid(p, &st, WNOHANG) == p) { gone = true; break; }
            ::usleep(50 * 1000);
        }
        if (!gone) { ::kill(p, SIGKILL); ::waitpid(p, &st, 0); }
    }
#endif
    g_radioKids.clear();
}
/** ★★★ THIS PROCESS'S OWN EXECUTABLE, EXACTLY — not argv[0].
 *
 *  The comment at the exec site below explains why argv[0] is not good enough: run from PATH it is
 *  the bare word "vibeserver", and execl does not search PATH, which shipped as a front door that
 *  logged "started radio 4" and then "could not start the process for 4: No such file or
 *  directory" (3.0.0-4). `/proc/self/exe` fixed it — on Linux.
 *
 *  ★★ macOS HAS NO /proc AT ALL, so there the code fell straight through to the argv[0] path it
 *     had just been fixed not to rely on. `_NSGetExecutablePath` is the exact equivalent and is
 *     what makes the front door's self-exec safe on a Mac, which Full mode there depends on.
 *  ★ Returns empty if it cannot be determined; the caller keeps the execlp fallback for that. */
/** This machine's boot: changes only when the MACHINE restarts, never when the service does (every settings save
 *  restarts it). "" where there is no such thing — the caller then treats every start as the same boot. */
static std::string bootId() {
    // ★ Tests only (scripts/test-tunnel-resume.mjs): a "reboot" without rebooting the test machine.
    if (const char* t = std::getenv("VIBESERVER_TEST_BOOT_ID"); t && *t) return t;
#if defined(__APPLE__)
    char b[64] = {0};
    size_t n = sizeof b - 1;
    if (::sysctlbyname("kern.bootsessionuuid", b, &n, nullptr, 0) == 0) return std::string(b);
    return "";
#else
    std::string id;
    if (FILE* bf = std::fopen("/proc/sys/kernel/random/boot_id", "r")) {
        char b[64] = {0};
        if (std::fgets(b, sizeof b, bf)) id = b;
        std::fclose(bf);
    }
    while (!id.empty() && (id.back() == '\n' || id.back() == '\r')) id.pop_back();
    return id;
#endif
}

static std::string selfExePath() {
#if defined(_WIN32)
    // ★ GetModuleFileNameW is Windows' /proc/self/exe: exact, whatever the current folder or argv[0].
    wchar_t w[32768];
    const DWORD n = ::GetModuleFileNameW(nullptr, w, (DWORD)(sizeof w / sizeof w[0]));
    if (n == 0 || n >= sizeof w / sizeof w[0]) return {};
    std::string u(::WideCharToMultiByte(CP_UTF8, 0, w, (int)n, nullptr, 0, nullptr, nullptr), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w, (int)n, &u[0], (int)u.size(), nullptr, nullptr);
    return u;
#elif defined(__APPLE__)
    uint32_t sz = 0;
    _NSGetExecutablePath(nullptr, &sz);            // first call only reports the size needed
    std::string buf(sz ? sz : 1024, '\0');
    if (_NSGetExecutablePath(&buf[0], &sz) != 0) return {};
    buf.resize(std::strlen(buf.c_str()));
    // ★ It may be a path with symlinks or "..", which exec handles fine — but realpath makes the
    //   value we LOG the same one we ran, and that is the whole point of not using argv[0].
    char real[PATH_MAX];
    if (::realpath(buf.c_str(), real)) return real;
    return buf;
#elif defined(__linux__)
    char real[PATH_MAX];
    const ssize_t n = ::readlink("/proc/self/exe", real, sizeof(real) - 1);
    if (n > 0) { real[n] = '\0'; return real; }
    return {};
#else
    return {};
#endif
}

/** ★★★ AN ICOM, FROM THE OPTIONS — receive only (docs/ICOM-SUPPORT-PLAN.md). `port` is the transport
 *  spec (usb, usb:<bus>-<ports>, /dev/…); `serial` the radio's USB serial ("IC-7300 03001234"), which
 *  names the model before a byte is sent. */
static int startIcomFrom(const Opts& o, const std::string& port, const std::string& serial, std::string& err) {
    vibe::LocalSdrShim::IcomStart s;
    s.port = port; s.baud = o.icomBaud; s.civAddr = o.icomCiv; s.audio = o.icomAudio;
    s.scopeSpeed = o.icomScopeSpeed; s.ttyOk = o.icomTtyOk; s.ownerLock = o.icomTuneLock;
    s.rfOpen = o.icomRfOpen; s.powerOn = o.icomPowerOn; s.autoOff = o.icomAutoOff; s.offDelayMin = o.icomOffDelayMin; s.modelHint = serial; s.freqHint = o.freq;
    return vibe::LocalSdrShim::instance().startIcom(s, err);
}

/** ★★ V12 beta96 THE BEAST FEED RADIO this process is to be, or nullptr: the radio named (`--radio-serial`) when its
 *  entry's driver is "beast"; on a SIMPLE server (no front door, no radio named), the primary radio when it is one. */
static const vsconfig::RadioConfig* beastRadioFor(const Opts& o, bool frontDoor, const vsconfig::ServerConfig& cfg) {
    if (!o.beastIn.empty()) {   // ★★ beta96 the diagnostic / test mode (--beast-in): the config's radios are not consulted
        static vsconfig::RadioConfig r;
        r.serial = "beast-cli"; r.driver = "beast"; r.beastIn = o.beastIn; r.label = "Beast input"; r.enabled = r.configured = true;
        return &r;
    }
    if (frontDoor || !o.useUsb) return nullptr;
    if (o.radioGiven) {
        for (const auto& r : cfg.radios) if (r.serial == o.radioSerial && r.driver == "beast") return &r;
        return nullptr;
    }
    const int pi = vsconfig::primaryRadio(cfg);
    if (pi >= 0 && pi < (int)cfg.radios.size() && cfg.radios[(size_t)pi].driver == "beast") return &cfg.radios[(size_t)pi];
    return nullptr;
}
/** ★★ A TEF6686 RECEIVER this process is to be (tef_source.h), or nullptr: the radio named (`--radio-serial`) when its
 *  entry's driver is "tef"; on a SIMPLE server, the primary radio when it is one. Named in the config, never detected —
 *  a CH340 serial port could be anything, and nothing here writes a byte to a port the owner did not name. */
static const vsconfig::RadioConfig* tefRadioFor(const Opts& o, bool frontDoor, const vsconfig::ServerConfig& cfg) {
    if (frontDoor || !o.useUsb) return nullptr;
    if (o.radioGiven) {
        for (const auto& r : cfg.radios) if (r.serial == o.radioSerial && r.driver == "tef") return &r;
        return nullptr;
    }
    const int pi = vsconfig::primaryRadio(cfg);
    if (pi >= 0 && pi < (int)cfg.radios.size() && cfg.radios[(size_t)pi].driver == "tef") return &cfg.radios[(size_t)pi];
    return nullptr;
}
#ifndef _WIN32
/* ★★★ A RADIO PROCESS INHERITS NOTHING BUT 0–2 (Stuart 12-20: "the M1 Air has dropped off the directory").
 *  fork() copies EVERY descriptor, and the engine is many threads: the directory worker had a popen() pipe open to
 *  curl at the moment the radio was forked at start-up, so the radio process held that pipe's WRITE end for ever.
 *  curl finished, the read never saw end-of-file, and the worker sat in its first publish from 19:03 on — never
 *  loaded the directory key, so vibeserver.json gave no dirProof, verification failed and the listing expired. A
 *  race at start-up only, so it came and went (the Mac is where the engine forks its radios itself). The radio needs
 *  nothing inherited: connections arrive over a NAMED unix socket (fd_passing.h). fcntl is async-signal-safe, so
 *  this is allowed between fork and exec in a threaded process. */
static void closeInheritedFdsForExec() {
    struct rlimit rl {};
    long top = (::getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY) ? (long)rl.rlim_cur : 4096;
    if (top > 65536) top = 65536;
    for (int fd = 3; fd < top; fd++) ::fcntl(fd, F_SETFD, FD_CLOEXEC);
}
#endif
#ifdef __APPLE__
static constexpr int kRadioAbsentExitMac = 3;   // = kRadioAbsentExit (static_assert beside it, further down)
/** ★★★ 12-12 see g_radioKidSerialsMac above. One background thread for the front door's life. */

static void superviseRadiosMac(const char* self) {
    const std::string me = selfExePath().empty() ? std::string(self) : selfExePath();   // ★ before any fork: no malloc in the child
    std::thread([me] {
        vibeThreadName("vibe-radiosup");
        struct Dead { bool absent = false; double since = 0, nextTry = 0, backoff = 5; long busSig = -1; };
        std::vector<Dead> dead;
        std::vector<double> startedAt;
        auto now = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
        auto busSig = [] { const auto c = vibe::usbBusCounts();
                           return c.ok ? long(c.rtlsdr) + 100L * c.sdrplay + 10000L * c.airspyhf + 1000000L * c.hackrf
                                         + 100000000L * c.airspy + 1000L * c.usrp + 10000000L * c.rx888 : -1L; };
        long lastSig = -2; double lastSigAt = 0;
        while (!g_reaping.load()) {
            std::this_thread::sleep_for(std::chrono::seconds(2));
            std::lock_guard<std::mutex> lk(g_radioKidsMacMtx);
            if (g_reaping.load()) break;
            const double t = now();
            dead.resize(g_radioKids.size()); startedAt.resize(g_radioKids.size(), t);
            bool anyAbsent = false;
            for (size_t i = 0; i < g_radioKids.size() && i < g_radioKidSerialsMac.size(); i++) {
                const pid_t p = g_radioKids[i];
                if (p > 0) {
                    int st = 0;
                    if (::waitpid(p, &st, WNOHANG) != p) continue;
                    Dead d; d.since = t;
                    d.absent = WIFEXITED(st) && WEXITSTATUS(st) == kRadioAbsentExitMac;
                    d.backoff = (t - startedAt[i] > 120) ? 5 : std::min(60.0, dead[i].backoff * 2);
                    d.nextTry = t + d.backoff;
                    d.busSig = d.absent ? busSig() : -1;
                    dead[i] = d; g_radioKids[i] = -1;
                    if (d.absent) std::printf("VibeServer: radio %s is not plugged in — it starts again when the USB bus changes\n",
                                              g_radioKidSerialsMac[i].c_str());
                    else std::printf("VibeServer: radio %s stopped (%s %d) — starting it again in %.0f s\n", g_radioKidSerialsMac[i].c_str(),
                                     WIFSIGNALED(st) ? "signal" : "exit", WIFSIGNALED(st) ? WTERMSIG(st) : WEXITSTATUS(st), d.backoff);
                    std::fflush(stdout);
                    continue;
                }
                if (dead[i].since <= 0) continue;   // stopped on purpose (no record) — not ours to start
                bool go = false;
                if (dead[i].absent) {
                    anyAbsent = true;
                    if (t - lastSigAt >= 3) { lastSig = busSig(); lastSigAt = t; }
                    go = lastSig >= 0 && lastSig != dead[i].busSig;
                } else go = t >= dead[i].nextTry;
                if (!go) continue;
                const std::string serial = g_radioKidSerialsMac[i];
                const pid_t np = ::fork();
                if (np < 0) { dead[i].nextTry = t + 10; continue; }
                if (np == 0) {
                    closeInheritedFdsForExec();
                    ::execl(me.c_str(), "vibeserver", "--radio-serial", serial.c_str(), "--serve", (char*)nullptr);
                    ::_exit(127);
                }
                std::printf("VibeServer: radio %s started again (pid %d)%s\n", serial.c_str(), (int)np,
                            dead[i].absent ? " — the USB bus changed" : "");
                std::fflush(stdout);
                g_radioKids[i] = np; startedAt[i] = t; dead[i].since = 0;
            }
            (void)anyAbsent;
        }
    }).detach();
}
#endif
static void superviseRadios(const char* self, const vsconfig::ServerConfig& srv) {
    if (haveServiceManager()) return;   // ★ systemd is doing it; two supervisors would fight
    // ★ TEST-ONLY: the test starts the radio processes itself, as systemd's vibeserver@<serial> units do on a Linux box
    //   (scripts/test-bg-decode-frontdoor.mjs runs that layout on fake rtl_tcp radios, which a front door cannot spawn).
    if (const char* e = std::getenv("VIBESERVER_NO_RADIO_SPAWN"); e && *e == '1') return;

    std::vector<std::string> serials;
    for (const auto& r : srv.radios)
        if (r.enabled && r.configured && !r.serial.empty()) serials.push_back(r.serial);
    if (serials.empty()) return;

    std::printf("VibeServer: no service manager here, so this process starts the radios itself\n");
    // ★ Children must not inherit our exit path. atexit runs on a normal return from main; the
    //   signal handlers already installed for shutdown call exit(), so this covers both.
    std::atexit(reapRadios);

#ifdef _WIN32
    // ★★★ WINDOWS: ONE PROCESS PER RADIO, AS EVERYWHERE — CreateProcess of this same .exe with the same
    //     arguments the POSIX child execs, inside the kill-on-close Job Object (proc.cpp), which is this
    //     platform's PR_SET_PDEATHSIG. Its own process group, so CTRL_BREAK can stop it politely.
    {
        const std::string me = selfExePath();
        for (const auto& serial : serials) {
            const pid_t pid = vibeproc::spawnInherit({ me.empty() ? std::string(self) : me,
                                                       "--radio-serial", serial, "--serve" });
            if (pid < 0) { std::fprintf(stderr, "VibeServer: could not start the process for %s\n", serial.c_str()); continue; }
            std::printf("  started radio %s (pid %d)\n", serial.c_str(), (int)pid);
            std::lock_guard<std::mutex> lk(g_radioKidsMtx);
            g_radioKids.push_back(pid);
            g_radioKidSerials.push_back(serial);
        }
    }
#else
    const pid_t parentPid = ::getpid();
    for (const auto& serial : serials) {
        const pid_t pid = ::fork();
        if (pid < 0) { std::fprintf(stderr, "VibeServer: could not fork for %s\n", serial.c_str()); continue; }
        if (pid == 0) {
            // ★★★ THE KERNEL KILLS IT, NOT OUR CLEANUP CODE. atexit does not run when a process
            //     dies from a signal, and no handler can help if we are SIGKILLed — so a front
            //     door that is Ctrl-C'd, crashes, or is killed outright would leave its radios
            //     running, holding the SDR and writing to a terminal whose shell has already
            //     returned. PR_SET_PDEATHSIG is exactly that guarantee, and it survives execve.
            // ★★ AND THE RACE IS REAL: if the parent died between fork() and here, the signal has
            //    already been and gone. Comparing getppid() with the parent we forked from is the
            //    standard close — a different answer means we have already been reparented.
#ifdef __linux__
            ::prctl(PR_SET_PDEATHSIG, SIGKILL);
            if (::getppid() != parentPid) ::_exit(0);
#endif
            // ★★ EXEC OURSELVES. `--radio <serial>` takes the front-door branch out of play in the
            //    child (it only runs when no radio was named), so this cannot recurse.
            // ★ The config path rides along explicitly: the child must read the same file we did,
            //   and VIBESERVER_CONFIG may have pointed us somewhere non-default.
            // ★★★ /proc/self/exe FIRST, AND argv[0] IS NOT A PATH. This was `execl(argv[0], …)`,
            //     which shipped in 3.0.0-4 and failed for every user who does the normal thing:
            //     run `vibeserver` from PATH, where argv[0] is the bare word "vibeserver" and
            //     execl — which does NOT search PATH — returns ENOENT. The log then reads
            //     "started radio 4 (pid 2601)" immediately followed by "could not start the
            //     process for 4: No such file or directory", which is exactly as confusing as it
            //     sounds. (tgcfabian, 2026-08-09.)
            // ★★ MY TEST PASSED BECAUSE I RAN `./build/vibeserver` — argv[0] was a path, which is
            //    the one way a user never starts it. A test whose invocation differs from the
            //    real one is testing a different program.
            // ★ /proc/self/exe is exact: immune to PATH, to cwd, and to a renamed argv[0]. execvp
            //   is the fallback for anything without /proc, and it DOES search PATH.
            // ★ selfExePath() is /proc/self/exe on Linux and _NSGetExecutablePath on macOS — the
            //   same guarantee on both, rather than Linux being exact and the Mac silently
            //   falling through to the argv[0] path this was fixed not to trust.
            closeInheritedFdsForExec();
            const std::string me = selfExePath();
            if (!me.empty())
                ::execl(me.c_str(), "vibeserver", "--radio-serial", serial.c_str(), "--serve",
                        (char*)nullptr);
            ::execlp(self, self, "--radio-serial", serial.c_str(), "--serve", (char*)nullptr);
            std::fprintf(stderr, "VibeServer: could not start the process for %s: %s\n",
                         serial.c_str(), strerror(errno));
            ::_exit(127);
        }
        std::printf("  started radio %s (pid %d)\n", serial.c_str(), (int)pid);
#ifdef __APPLE__
        std::lock_guard<std::mutex> macLk(g_radioKidsMacMtx);
        g_radioKidSerialsMac.push_back(serial);
#endif
        g_radioKids.push_back(pid);
    }
#ifdef __APPLE__
    superviseRadiosMac(self);
#endif
#endif
}


#ifdef _WIN32
/** ★ Windows: start (or stop) the process for ONE radio — after a TV stick is switched to SDR, or before it is given
 *  back. The same command line superviseRadios uses, inside the same Job Object. */
static bool startRadioProcess(const std::string& serial) {
    {
        std::lock_guard<std::mutex> lk(g_radioKidsMtx);
        for (size_t i = 0; i < g_radioKidSerials.size(); i++)
            if (g_radioKidSerials[i] == serial && g_radioKids[i] > 0 && vibeproc::waitChild(g_radioKids[i], 0) == -2) return true;
    }
    static std::once_flag reapOnce;
    std::call_once(reapOnce, [] { std::atexit(reapRadios); });
    const std::string me = selfExePath();
    const pid_t pid = vibeproc::spawnInherit({ me, "--radio-serial", serial, "--serve" });
    if (pid < 0) { std::fprintf(stderr, "VibeServer: could not start the process for %s\n", serial.c_str()); return false; }
    std::printf("  started radio %s (pid %d)\n", serial.c_str(), (int)pid);
    std::lock_guard<std::mutex> lk(g_radioKidsMtx);
    g_radioKids.push_back(pid);
    g_radioKidSerials.push_back(serial);
    return true;
}
static void stopRadioProcess(const std::string& serial) {
    std::vector<pid_t> stop;
    {
        std::lock_guard<std::mutex> lk(g_radioKidsMtx);
        for (size_t i = 0; i < g_radioKidSerials.size(); i++)
            if (g_radioKidSerials[i] == serial && g_radioKids[i] > 0) { stop.push_back(g_radioKids[i]); g_radioKids[i] = -1; }
    }
    // ★ Its normal stop (CTRL_BREAK = its SIGTERM) closes the dongle; then the same two seconds as reapRadios.
    for (pid_t p : stop) vibeproc::askToStop(p);
    for (pid_t p : stop) if (vibeproc::waitChild(p, 2000) == -2) { vibeproc::killChild(p); vibeproc::waitChild(p, -1); }
    if (!stop.empty()) std::printf("  stopped radio %s\n", serial.c_str());
}
#endif

/** ★ Small and local on purpose: the shim has one, but it is a private member of an internal
 *  class, and reaching into that to save nine lines would couple the daemon to its internals. */
static std::string jsonEscape(const std::string& in) {
    std::string o;
    for (char c : in) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if ((unsigned char)c < 0x20)  o += ' ';
        else o += c;
    }
    return o;
}
/** ★ 2026-11-12: the owner's standing message KEEPS ITS LINE BREAKS (as \n) — every client draws it pre-wrap, and the
 *  setup page's textarea takes them, but jsonEscape turned each into a space. Other control characters still go. */
static std::string jsonEscapeLines(const std::string& in) {
    std::string o;
    for (char c : in) {
        if (c == '\n') o += "\\n";
        else if (c == '\r') continue;
        else if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if ((unsigned char)c < 0x20)  o += ' ';
        else o += c;
    }
    return o;
}

namespace {
/** ★★★ Every radio's serial on this machine — kept out of the gallery (LocalSdrShim::setGalleryRedact). */
std::vector<std::string> gallerySerials(const vsconfig::ServerConfig& c) {
    std::vector<std::string> v; for (const auto& r : c.radios) if (!r.serial.empty()) v.push_back(r.serial); return v;
}
/* ★★ V12 beta90 PSK REPORTER / WSPRnet / THE DMR ID LOOKUP (docs/v12/PSK-REPORTER.md, DMR-ID.md) — machine settings,
 *  applied in every radio process from the saved file (as the gallery is). The receiver's grid is the server's own
 *  location; the antenna text is the owner's, else THIS radio's port name, else its antenna description. */
std::string spotGridOf(const vsconfig::ServerConfig& c) {
    std::string g = vibe::spotreport::cleanGrid(c.locator.size() >= 6 ? c.locator.substr(0, 6) : c.locator);
    if (g.empty() && !c.lat.empty() && !c.lon.empty()) g = vibe::spotreport::gridOf(std::atof(c.lat.c_str()), std::atof(c.lon.c_str()));
    return g;
}
std::string spotAntennaOf(const vsconfig::ServerConfig& c, const vsconfig::RadioConfig* r) {
    if (!c.pskrAntenna.empty()) return c.pskrAntenna;
    if (!r) return "";
    const auto names = vibe::portnames::parse(r->antennaNames);
    if (!r->antennaPort.empty()) { const std::string n = vibe::portnames::nameFor(names, r->antennaPort); if (!n.empty()) return n; }
    if (names.size() == 1) return names[0].second;
    return r->antenna;
}
/** ★ An HTTPS GET for the ranking and the RadioID lookup: curl, no shell, no redirects followed, 20 s, the body capped
 *  at 64 KB; "" unless it answered 200. The User-Agent names the software and the project's address (RadioID asks for
 *  "a clear User-Agent and contact address" — the project's web address, never a person's). */
std::string spotHttpGet(const std::string& url) {
#ifdef VIBESERVER_VERSION_STR
    const std::string ua = std::string("VibeServer/") + VIBESERVER_VERSION_STR + " (+https://vibesdr.net)";
#else
    const std::string ua = "VibeServer (+https://vibesdr.net)";
#endif
    std::string out;
    const int rc = vibeproc::run({"curl", "-sS", "-f", "--compressed", "--max-time", "20", "--connect-timeout", "10",
                                  "--max-filesize", "65536", "-A", ua, url}, &out);
    if (rc != 0 || out.size() > 65536) return "";
    return out;
}
/** ★★ 12-10 PSK Reporter's own 24 h totals (vibe_spot_report.h StatsScanner): curl, no shell, gzip asked for, 60 s in
 *  all, the body STREAMED to `sink` in 16 KB pieces — never held whole (the answer is ~1.6 MB raw, most of it a list of
 *  every active monitor that the query always sends). The sink stops it early (figures found, or past the size cap). */
bool spotStatsGet(const std::string& url, const std::function<bool(const char*, size_t)>& sink, std::string& err) {
#ifdef VIBESERVER_VERSION_STR
    const std::string ua = std::string("VibeServer/") + VIBESERVER_VERSION_STR + " (+https://vibesdr.net)";
#else
    const std::string ua = "VibeServer (+https://vibesdr.net)";
#endif
    vibeproc::Child c = vibeproc::spawn({"curl", "-sS", "-f", "--compressed", "--max-time", "60", "--connect-timeout", "10",
                                         "-A", ua, url});
    if (!c.ok()) { err = "could not start curl"; return false; }
    char buf[16384];
    bool stopped = false;
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, c.out)) > 0) {
        if (!sink(buf, n)) { stopped = true; break; }
    }
    if (stopped) {
#ifdef _WIN32
        vibeproc::killChild(c.pid);
#else
        ::kill(c.pid, SIGTERM);
#endif
        vibeproc::reap(c);
        return true;
    }
    const int rc = vibeproc::reap(c);
    if (rc != 0) { err = rc == 28 ? "PSK Reporter did not answer within 60 s" : "PSK Reporter could not be reached (curl " + std::to_string(rc) + ")"; return false; }
    return true;
}
std::string g_spotKeyApplied;   // ★ V12 beta90: what this process last applied (the config watch re-applies on a change)
void applySpotReporting(const vsconfig::ServerConfig& c, const vsconfig::RadioConfig* mine) {
    const std::string grid = spotGridOf(c), ant = spotAntennaOf(c, mine);
    const std::string key = std::string(c.pskrOn ? "1" : "0") + (c.wsprnetOn ? "1" : "0") + (c.dmrIdLookup ? "1" : "0") + (c.pskrStatsOn ? "1" : "0") + "|" + c.pskrCall + "|" + c.wsprnetCall + "|" + grid + "|" + ant;
    if (key == g_spotKeyApplied) return;
    g_spotKeyApplied = key;
    vibe::LocalSdrShim::setSpotReporting(c.pskrOn, c.pskrCall, grid, ant, c.wsprnetOn, c.wsprnetCall, c.pskrStatsOn);
    vibe::LocalSdrShim::setDmrIdLookup(c.dmrIdLookup, spotHttpGet);
}
std::string g_bgLastApplied;   // ★ V12: the bgDecode this radio process last applied (see the main loop's watch)
std::string g_feedLastApplied;   // ★★ V12 beta96: …the server-level hub (adsbShare) + sources (aircraftFeeds) last applied
/** ★★ V12 beta96 FEEDS ARE NOT RADIOS (docs/v12/ADSB-FEED.md): the server-level aircraft sources and flight-tracker hub
 *  live in ONE process — the front door, or a Simple server's only process. A radio process behind the door sends its
 *  own ADS-B replies to the door's loopback ingest instead. Live; an unchanged config is not re-applied. */
static void applyAircraftFeeds(const vsconfig::ServerConfig& c, bool frontDoor) {
    const bool owner = frontDoor || !vsconfig::needsFrontDoor(c);
    vibe::LocalSdrShim::setAirSeaViewers(c.mapViewers, c.mapTimeMin);   // ★★ beta96 the standalone map's limits (cheap; every process)
    vibe::LocalSdrShim::setGalleryLiveViewers(c.galleryLiveViewers);   // ★★ b101 LIVE NOW's limit (every process counts the box)
    if (!owner) { vibe::LocalSdrShim::setAdsbIngest(handoffDir()); return; }
    const std::string k = c.aircraftFeeds + "\x01" + c.adsbShare + (frontDoor ? "D" : "S");
    if (k == g_feedLastApplied) return;
    g_feedLastApplied = k;
    std::string e;
    vibe::LocalSdrShim::setAircraftFeeds(c.aircraftFeeds, e, frontDoor);
    std::string fe;
    vibe::LocalSdrShim::setAdsbFeed(c.adsbShare, fe);
}
std::string g_dxLastApplied;   // ★★★ V12: …and the dxScan (the idle DX scanner)
int g_agcSetApplied = -999; std::string g_blockedApplied = "\x01";   // ★ b101 what start-up / the last live save applied
bool g_bgFromCmdLine = false, g_dxFromCmdLine = false;   // ★ b101 --bg-decode / --dx-scan given: applyRadioLive leaves them be
std::string g_radioLiveKey;    // ★★★ b101: this radio's live owner settings as last applied (live_settings.h radioLiveKey)
std::string g_serverLiveKey;   // ★★★ b101: …and the machine's (serverLiveKey) — the config watch re-applies only on a change
/** ★★★ V12: this radio's DX log file — one per radio, beside the gallery in the data dir. */
static std::string dxLogFileFor(const std::string& serial) {
    std::string k;
    for (char c : serial) if (std::isalnum((unsigned char)c) || c == '-' || c == '_') k += c;
    return vsDataDir() + "/dxlog" + (k.empty() ? std::string() : "-" + k) + ".json";
}
std::string g_configPath; vsconfig::Config g_runtimeConfig;
            /** ★ The WHOLE machine, so the setup page can show a tab per radio. This process runs
             *  exactly one of them (g_myRadioSerial); the rest it only reads and writes on their
             *  behalf, which is why every write re-reads the file first. */
            vsconfig::ServerConfig g_serverConfig; std::string g_myRadioSerial;
            /// True in the process that holds the public port and owns no radio.
            std::atomic<bool> g_amFrontDoor{false};

/** ★ Where the benchmark's result and its DAB clip live: beside the config, which is the one directory the
 *  daemon already owns on every platform. */
static std::string vsBenchDir() {
    const std::string p = g_configPath;
    const size_t slash = p.find_last_of('/');
    return slash == std::string::npos ? std::string(".") : p.substr(0, slash);
}
static std::string vsBenchPath() { return vsBenchDir() + "/benchmark.json"; }
static void vsBenchSave(const std::string& j) {
    if (j.empty()) return;
    // ★ Written whole, then moved: a half-written result would read as a broken machine.
    const std::string tmp = vsBenchPath() + ".tmp";
    if (FILE* f = std::fopen(tmp.c_str(), "wb")) {
        const bool ok = std::fwrite(j.data(), 1, j.size(), f) == j.size();
        std::fclose(f);
        if (ok) std::rename(tmp.c_str(), vsBenchPath().c_str()); else std::remove(tmp.c_str());
    }
}
static std::string vsBenchLoad() {
    FILE* f = std::fopen(vsBenchPath().c_str(), "rb");
    if (!f) return "";
    std::string out; char buf[4096]; size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    std::fclose(f);
    return out;
}
/** ★★★ V12 THE RADIOS THE BENCHMARK IS TAILORED TO (vibe_benchmark_hw.h — Stuart, 2026-11-03): every radio in the
 *  config as it is NOW on disk (the file is the one shared truth — see the config handler), with its converter, its
 *  direct sampling and whether it is a locked-range, multi-listener radio. None configured = an empty set = the full
 *  run. ★ A USRP is left out of a build without UHD (armhf, i386): it cannot open there, so its wide rates are not
 *  this machine's question. */
/* ★★ b101 THE RX888's RATE DECISION, kept for the step-down hook (the shim's DropJudge → write the cap, restart): the
 *  owner's saved rate it was made under, the cap file, the link speed, and a remembered step-down's words. */
static double      g_rx888SavedRate = 0;
static std::string g_rx888CapPath;
static int         g_rx888Speed = 0;
static std::string g_rx888StepNote;
static std::string g_usrpCapPath;
static double      g_usrpSavedRate = 0;
/** ★★ V12 IS THIS PROCESS's RADIO AN RX888? Decided before the radio opens (main() locks its range from it): by the
 *  config's driver for the serial we were given, else by today's detection (serial or flat index), else — no radio
 *  named — an RX888 that is the only radio on the machine (the same rule the start chain follows). */
static bool vsThisRadioIsRx888(const Opts& o) {
    if (!vibe::Rx888Source::compiledIn()) return false;
    if (!o.useUsb || o.deviceGiven || o.icomGiven) return false;
    if (!o.radioSerial.empty()) {
        for (const auto& r : g_serverConfig.radios) if (r.serial == o.radioSerial) return r.driver == "rx888";
        for (const auto& r : vibe::detectRadios()) if (r.serial == o.radioSerial) return r.driver == "rx888";
        return false;
    }
    if (o.radioGiven) {
        const auto all = vibe::detectRadios();
        return o.radio >= 0 && o.radio < (int)all.size() && all[(size_t)o.radio].driver == "rx888";
    }
    return vibe::Rx888Source::deviceCount() > 0 && rtlsdr_get_device_count() == 0 && vibe::HackRfSource::deviceCount() == 0
           && vibe::UsrpSource::deviceCount() == 0;
}

static vibe::benchhw::Hw vsBenchHw() {
    vsconfig::ServerConfig sc;
    { std::string e; if (g_configPath.empty() || !vsconfig::loadServer(g_configPath, sc, e)) sc = g_serverConfig; }
    vibe::benchhw::Hw hw;
    for (const auto& r : sc.radios) {
        if (r.driver.empty()) continue;
#if !defined(VIBE_HAVE_USRP)
        if (r.driver == "usrp") continue;
#endif
#if !defined(VIBE_HAVE_RX888)
        if (r.driver == "rx888") continue;   // ★ V12: cannot open off Linux amd64/arm64 and the Mac
#endif
        const bool locked = r.mode == vsconfig::Mode::LockedRange && r.lockFreq > 0 && r.users > 1;
        hw.radios.push_back(vibe::benchhw::radioFor(r.driver, r.converterOffsetHz, r.converterInputLoHz,
                                                    r.converterInputHiHz, r.directSampling > 0 || r.autoDirectSampling,
                                                    0, locked));
    }
    return hw;
}
/** ★★ V12 THE USRP's RATE GATE from the saved benchmark (vibe_usrp_caps.h ratesFor): the highest rate this machine kept
 *  up at with headroom, locked-range and full-radio; `locked` picks which one THIS radio process is judged by. Set at
 *  start-up (before the radio opens) and after every run (the radio is then reacquired, which re-reads it). */
static void vsApplyRateGate(bool locked) {
    double l = 0, f = 0;
    vibe::benchhw::gateFromBenchJson(vsBenchLoad(), l, f);
    auto& g = vibe::usrpcaps::rateGate();
    g.lockedHz = l; g.fullHz = f; g.locked = locked;
    /* ★★ b100 AND THE AIRSPY HF+'s, from the same file at the same moments (vibe_airspyhf_fw.h benchFromJson): on firmware
     *  R6 it decides 1475 vs 1024 kS/s when the radio opens. No result = `have` false = 1024, the conservative rate. */
    const vibe::ahffw::Bench hb = vibe::ahffw::benchFromJson(vsBenchLoad());
    vibe::ahffw::benchVerdict(&hb);
}

/** ★★ THE RADIO BACK ON THE AIR after a benchmark (the quick one and the wide one alike) — see the note inside. */
static void vsBenchBringBack(bool released) {
    auto& shim = vibe::LocalSdrShim::instance();
    if (released) {
        /* ★★★ GIVE THE DEVICE TIME TO LET GO, AND KEEP ASKING. An immediate reacquire lost the race
         *  with libusb releasing the interface — `usb_claim_interface error -6` (BUSY), and the
         *  server then sat there SERVING WITH NO RADIO, which is the worst of both worlds: up,
         *  listed, and deaf. Measured on the Pi 2, 2026-09-20.
         *  ★★ And if it still will not come back, RESTART rather than stay deaf: systemd (or the
         *     self-exec) rebuilds the radio from the saved configuration, which is proven. */
        std::string err;
        bool back = false;
        for (int i = 0; i < 10 && !back; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(i == 0 ? 500 : 2000));
            back = shim.reacquireRadio(err);
        }
        if (!back) {
            std::fprintf(stderr, "VibeServer: the radio did not come back after the benchmark (%s) — "
                                 "restarting to rebuild it\n", err.c_str());
            vibe::benchProgress().running.store(false);
            std::this_thread::sleep_for(std::chrono::seconds(2));
            if (haveServiceManager()) { std::fflush(nullptr); _exit(0); }
            reapRadios();
#ifdef _WIN32
            vibeproc::restartSelf();
#else
            const std::string me = selfExePath();
            if (!me.empty()) execv(me.c_str(), g_argv);
            execvp(g_argv[0], g_argv);
#endif
            _exit(0);
        }
    }
}

/** ★★★ V12 THE WIDE BENCHMARK'S RADIO (Stuart, 2026-11-18): the configured radio a request names — `radio=` its serial, its
 *  public id, or its index in the config — and whether it is wide-capable. -1 = none such. */
static int vsWideRadioIndex(const vsconfig::ServerConfig& sc, const std::string& want) {
    for (size_t i = 0; i < sc.radios.size(); ++i) {
        const auto& r = sc.radios[i];
        if (!r.serial.empty() && (r.serial == want || vsconfig::radioId(r.serial) == want)) return (int)i;
    }
    if (!want.empty() && want.find_first_not_of("0123456789") == std::string::npos) {
        const int i = std::atoi(want.c_str());
        if (i >= 0 && (size_t)i < sc.radios.size()) return i;
    }
    // ★ A single-radio machine: the one radio, whatever was named.
    return sc.radios.size() == 1 && want.empty() ? 0 : -1;
}
/** One query parameter's value ("" when absent). */
static std::string vsQueryParam(const std::string& q, const std::string& key) {
    size_t at = 0;
    while (at < q.size()) {
        const size_t amp = q.find('&', at);
        const std::string kv = q.substr(at, amp == std::string::npos ? std::string::npos : amp - at);
        const size_t eq = kv.find('=');
        if (kv.substr(0, eq) == key) return eq == std::string::npos ? std::string() : kv.substr(eq + 1);
        if (amp == std::string::npos) break;
        at = amp + 1;
    }
    return "";
}
/** ★★ THE RATES THE WIDE BENCHMARK OFFERS FOR EACH WIDE RADIO — the driver's own list (benchhw::offlineRates: a USRP
 *  measured as on USB 3) and the rates its gate may unlock (wideCandidates), the radio's current rate, its serial and
 *  name. Served beside the saved result (GET), never saved: it describes the config, not a measurement. The setup page
 *  merges in a running radio's own list (its /vibeserver/hardware). */
static std::string vsWideOffer() {
    vsconfig::ServerConfig sc;
    { std::string e; if (g_configPath.empty() || !vsconfig::loadServer(g_configPath, sc, e)) sc = g_serverConfig; }
    std::string j = "[";
    bool first = true;
    for (size_t i = 0; i < sc.radios.size(); ++i) {
        const auto& r = sc.radios[i];
        const std::string drv = r.driver == "rtlsdr" ? "rtl" : r.driver;
        if (!vibe::benchprof::wideCapable(drv)) continue;
#if !defined(VIBE_HAVE_USRP)
        if (drv == "usrp") continue;
#endif
        std::vector<double> rates = vibe::benchhw::offlineRates(drv, drv == "usrp" ? 3 : 0);
        for (double c : vibe::benchhw::wideCandidates(drv)) rates.push_back(c);
        std::sort(rates.begin(), rates.end());
        rates.erase(std::unique(rates.begin(), rates.end(), [](double a, double b) { return std::fabs(a - b) < 1; }), rates.end());
        const double cur = (r.mode == vsconfig::Mode::LockedRange && r.lockRate > 0) ? r.lockRate : r.rate;
        j += std::string(first ? "" : ",") + "{\"index\":" + std::to_string(i) + ",\"serial\":\"" + jsonEscape(r.serial)
           + "\",\"driver\":\"" + jsonEscape(drv) + "\",\"label\":\"" + jsonEscape(r.label.empty() ? r.driver : r.label)
           + "\",\"current\":" + std::to_string((long long)std::llround(cur)) + ",\"rates\":[";
        for (size_t k = 0; k < rates.size(); ++k) j += (k ? "," : "") + std::to_string((long long)std::llround(rates[k]));
        j += "]}";
        first = false;
    }
    return j + "]";
}


            std::atomic<bool> g_restartRequested{false};
            /** ★ Earliest moment the restart may happen, so the HTTP reply can drain first. */
            std::atomic<double> g_restartNotBefore{0.0};
            /** ★ The front door's mDNS advert, held until startFrontDoor() reports the port it
             *  actually bound — see the deferral where it is set. */
            std::string g_mdnsPendingLabel, g_mdnsPendingIp;
            /** ★ The port the directory should publish — set once it is genuinely known. */
            int g_dirPort = 0;
            std::function<void(const vsconfig::ServerConfig&, bool)> g_applyDirectory;
            std::atomic<bool> g_radioBehindDoor{false};   // ★ this process is ONE radio of a server whose front door lists it
            std::atomic<bool> g_locFollow{false};   // ★ see vsconfig::ServerConfig::locFollow
            bool        g_mdnsPendingPin = false;
            /** ★ The front door's real port, for the pocket image's captive redirect and :80 rule. */
            std::atomic<int> g_pocketPort{0}; }


/** ★★★ RENAME A DONGLE, THE ONE DESTRUCTIVE THING THIS PROGRAM DOES.
 *
 *  Two RTL dongles of the same model are indistinguishable — they ship with the same serial — so
 *  anything that remembers per-radio settings remembers them against the WRONG radio as soon as a
 *  second one appears. Giving each a unique serial is the fix, and it is a normal step for anyone
 *  running several (OpenWebRX needs it too). There was simply nowhere to do it: Stuart had to boot
 *  a Windows PC and use SDR Console (2026-08-07). A receiver that sends you to another operating
 *  system to finish setting it up is not finished.
 *
 *  ★★ A BAD WRITE BRICKS THE DONGLE. Not "resets" — bricks. So, in order, and no step is optional:
 *      1. refuse if anything else has the radio, rather than fighting it for the chip
 *      2. read and fully PARSE the existing image; refuse anything not understood completely
 *      3. save a byte-for-byte BACKUP to disk and print where it went
 *      4. show old → new and make the operator type the new serial back
 *      5. write, then reopen and READ BACK, and compare against what we meant to write
 *  The rebuild itself is covered by test-rtl-eeprom against a real dumped image, so by the time we
 *  get here the bytes are the part we are least worried about.
 */
// ── A serial change is not finished until the dongle has lost power ─────────────────────────
//
// ★★★ THE WINDOW THIS EXISTS TO SURVIVE. Between the EEPROM write and the power cycle, config.json
//     names the NEW serial while the dongle on the bus still reports the OLD one — the RTL2832U
//     only re-reads its EEPROM at power-on. Anything that reconciles units in that window
//     (`vibeserver-radios`, a service restart, an admin pressing RESTART) would look for hardware
//     that does not exist yet and quietly leave the radio down. The marker makes that window
//     explicit so every reader can honour BOTH names until the reboot happens.
// ★★ On disk, not in memory: the whole point is that it must outlive this process, including a
//    reboot it did not schedule and a crash it did not expect.
static std::string pendingSerialPath() { return "/var/lib/vibeserver/pending-serial.json"; }

// ★★★ THIS RUNS AS ROOT (the serial rewrite needs the raw device) AND WRITES INTO THE DAEMON'S
//     DIRECTORY. A plain fopen("w") there follows any symlink the daemon left at that name, so a
//     compromised daemon could have pointed a root write at /etc/anything (2026-10-03 security
//     pass). Written to a fresh temp name with O_CREAT|O_EXCL|O_NOFOLLOW — a link or a file
//     already at that name makes the open FAIL — and renamed into place: rename REPLACES a
//     symlink at the destination, it never writes through it.
static void pendingSerialWrite(const std::string& oldSerial, const std::string& newSerial) {
    ::mkdir("/var/lib/vibeserver", 0755);
    const std::string path = pendingSerialPath();
    const std::string tmp  = path + ".tmp";
    ::unlink(tmp.c_str());                       // a link here is removed, never followed
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) return;
    if (FILE* f = ::fdopen(fd, "w")) {
        std::fprintf(f, "{\"old\":\"%s\",\"new\":\"%s\",\"at\":%lld}\n",
                     oldSerial.c_str(), newSerial.c_str(), (long long)std::time(nullptr));
        const bool ok = std::fclose(f) == 0;
        if (!ok || ::rename(tmp.c_str(), path.c_str()) != 0) ::unlink(tmp.c_str());
    } else {
        ::close(fd); ::unlink(tmp.c_str());
    }
}

static bool pendingSerialRead(std::string& oldSerial, std::string& newSerial) {
    FILE* f = std::fopen(pendingSerialPath().c_str(), "r");
    if (!f) return false;
    char buf[512] = {0};
    const size_t n = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    if (!n) return false;
    const std::string j(buf, n);
    auto field = [&](const char* key) {
        const std::string k = std::string("\"") + key + "\":\"";
        const size_t a = j.find(k);
        if (a == std::string::npos) return std::string();
        const size_t b = j.find('"', a + k.size());
        return b == std::string::npos ? std::string() : j.substr(a + k.size(), b - a - k.size());
    };
    oldSerial = field("old");
    newSerial = field("new");
    return !newSerial.empty();
}

static void pendingSerialClear() { ::unlink(pendingSerialPath().c_str()); }

/** ★★ The exit status of a radio process whose device is not on the bus — vibeserver@.service has
 *  RestartPreventExitStatus= and SuccessExitStatus= for it: no restart loop, the USB plug-in event
 *  brings it back (99-vibeserver-sdr.rules → vibeserver-radios-replug.service). Keep the three in step. */
static constexpr int kRadioAbsentExit = 3;
#ifdef __APPLE__
static_assert(kRadioAbsentExit == kRadioAbsentExitMac, "the Mac supervisor's copy (superviseRadiosMac)");
#endif

// ── ★★★ A CONFIGURED RADIO THAT IS NOT THERE — told to the setup page, not only the journal ───
//
// Stuart, 2026-10-04: a radio in config.json whose serial is not attached printed "no radio with
// serial X is attached" and exited, and systemd started it again five seconds later — for ever.
// Only the journal knew. The owner, looking at the setup page, saw nothing at all.
//
// ★★ ONE SMALL FILE PER RADIO, in the same data directory as the ban list and the notice
//    (vsDataDir), so it works wherever those do — /var/lib/vibeserver on Linux, Application Support
//    on a Mac. Per radio, not one shared file: several radio processes fail and recover at once,
//    and one file with several writers is a read-modify-write race on every restart.
// ★★ WRITTEN BY THE RADIO, JUDGED BY THE FRONT DOOR. The file says only "this radio's process could
//    not find (or could not open) its device, since T". Whether that means UNPLUGGED is decided
//    afresh by whoever reads it, with the USB bus as the witness — see sdr_presence.h and Stuart's
//    hard rule there: a radio lent to another program is NEVER reported as unplugged.
// ★ Cleared by the radio the moment it opens its device, and by the front door when the owner
//   removes, pauses or replaces it — never on a timer.
static std::string radioStatusPath(const std::string& serial) {
    // ★★ POCKET: IN RAM. A missing radio's process rewrites this on every 5 s restart, and it describes
    //    only THIS boot — a card write every five seconds for a fact a reboot makes stale anyway.
    //    /run/vibeserver is shared by the door and every radio (RuntimeDirectoryPreserve).
    if (vibepocket::enabled() && ::access("/run/vibeserver", W_OK) == 0)
        return "/run/vibeserver/radio-status-" + serial + ".json";
    return vsDataDir() + "/radio-status-" + serial + ".json";
}

struct RadioStatus {
    bool present = false;       // a file exists
    std::string state;          // "notfound" (the driver could not name it) | "openfailed"
    std::string detail;         // the driver's own words, for the page
    long long since = 0, last = 0;
};

static RadioStatus radioStatusRead(const std::string& serial) {
    RadioStatus st;
    if (!vsconfig::validSerial(serial)) return st;
    FILE* f = std::fopen(radioStatusPath(serial).c_str(), "r");
    if (!f) return st;
    char buf[1024] = {0};
    const size_t n = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    const std::string j(buf, n);
    auto str = [&](const char* key) {
        const std::string k = std::string("\"") + key + "\":\"";
        const size_t a = j.find(k);
        if (a == std::string::npos) return std::string();
        const size_t b = j.find('"', a + k.size());
        return b == std::string::npos ? std::string() : j.substr(a + k.size(), b - a - k.size());
    };
    auto num = [&](const char* key) -> long long {
        const std::string k = std::string("\"") + key + "\":";
        const size_t a = j.find(k);
        return a == std::string::npos ? 0 : std::atoll(j.c_str() + a + k.size());
    };
    st.state = str("state");
    if (st.state.empty()) return st;
    st.present = true;
    st.detail = str("detail");
    st.since = num("since"); st.last = num("last");
    return st;
}

static void radioStatusWrite(const std::string& serial, const std::string& driver,
                             const std::string& state, const std::string& detail) {
    if (!vsconfig::validSerial(serial)) return;
    const RadioStatus prev = radioStatusRead(serial);
    const long long now = (long long)std::time(nullptr);
    // ★ `since` survives the 5-second restart loop, so the page can say how long it has been gone.
    const long long since = (prev.present && prev.since > 0) ? prev.since : now;
    std::string clean;
    for (char c : detail) clean += (c == '"' || c == '\\' || (unsigned char)c < 0x20) ? ' ' : c;
    if (clean.size() > 300) clean.resize(300);
    const std::string path = radioStatusPath(serial), tmp = path + ".tmp";
    if (FILE* f = std::fopen(tmp.c_str(), "w")) {
        std::fprintf(f, "{\"serial\":\"%s\",\"driver\":\"%s\",\"state\":\"%s\",\"detail\":\"%s\","
                        "\"since\":%lld,\"last\":%lld}\n",
                     serial.c_str(), driver.c_str(), state.c_str(), clean.c_str(), since, now);
        const bool ok = std::fclose(f) == 0;
        if (!ok || std::rename(tmp.c_str(), path.c_str()) != 0) std::remove(tmp.c_str());
    }
}

// ── ★★★ THE WHOLE MACHINE HOLDS STILL FOR A BENCHMARK (Stuart, 2026-11-20) — the design is in vibe_bench_quiet.h ──
static double vsBenchNow() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
/** POST (or GET) to another VibeServer process on THIS machine, on 127.0.0.1. Returns the HTTP status, 0 = no answer;
 *  `body` is the reply's body. Bounded by `timeoutMs` (a radio letting go of an RSP takes a few seconds). */
static int vsLocalHttp(const char* method, int port, const std::string& pathQuery, std::string& body, int timeoutMs) {
    body.clear();
    std::shared_ptr<net::Socket> s;
    try { s = net::connect("127.0.0.1", port, 2000); } catch (...) { return 0; }
    if (!s) return 0;
    if (s->sendstr(std::string(method) + " " + pathQuery + " HTTP/1.1\r\nHost: 127.0.0.1\r\nUser-Agent: VibeServer-benchmark\r\n"
                   "Content-Length: 0\r\nConnection: close\r\n\r\n") < 0) { s->close(); return 0; }
    std::string resp;
    uint8_t buf[4096];
    const double end = vsBenchNow() + timeoutMs / 1000.0;
    size_t hdrEnd = std::string::npos;
    long want = -1;
    /* ★★ A BLOCKING READ WITH A SOCKET TIMEOUT, NOT recv(…, timeout). The poll-based read gives up on POLLHUP even with the
     *  reply still unread — and the answer is "Connection: close", so the reply and the hang-up arrive together and every
     *  peer read as "did not answer". SO_RCVTIMEO bounds each wait instead (a timed-out read returns 0, socket still open). */
#ifdef _WIN32
    { DWORD ms = 500; ::setsockopt((SOCKET)s->rawFd(), SOL_SOCKET, SO_RCVTIMEO, (const char*)&ms, sizeof ms); }
#else
    { struct timeval tv{0, 500000}; ::setsockopt(s->rawFd(), SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); }
#endif
    while (vsBenchNow() < end) {
        const int n = s->recv(buf, sizeof buf, false, net::NO_TIMEOUT);
        if (n < 0) break;
        if (n > 0) resp.append((const char*)buf, (size_t)n);
        if (hdrEnd == std::string::npos && (hdrEnd = resp.find("\r\n\r\n")) != std::string::npos) {
            const size_t cl = resp.find("Content-Length:");
            if (cl != std::string::npos && cl < hdrEnd) want = std::atol(resp.c_str() + cl + 15);
        }
        if (hdrEnd != std::string::npos && want >= 0 && resp.size() >= hdrEnd + 4 + (size_t)want) break;
        if (n == 0 && !s->isOpen()) break;   // ★ the peer closed
    }
    s->close();
    if (resp.rfind("HTTP/1.", 0) != 0 || resp.size() < 12) return 0;
    if (hdrEnd != std::string::npos) body = resp.substr(hdrEnd + 4);
    return std::atoi(resp.c_str() + 9);
}
/** This process's radio, in the owner's words (for the sentences below). */
static std::string vsMyRadioLabel() {
    for (const auto& r : g_serverConfig.radios)
        if (!r.serial.empty() && r.serial == g_myRadioSerial) return r.label.empty() ? r.driver : r.label;
    if (g_serverConfig.radios.size() == 1) {
        const auto& r = g_serverConfig.radios[0];
        return r.label.empty() ? (r.driver.empty() ? std::string("the radio") : r.driver) : r.label;
    }
    return "the radio";
}
/** Every OTHER radio process on this machine (none on a one-process server). */
struct VsBenchPeer { std::string serial, label; int port = 0; bool held = false; };
static std::vector<VsBenchPeer> vsBenchPeers() {
    vsconfig::ServerConfig sc;
    { std::string e; if (g_configPath.empty() || !vsconfig::loadServer(g_configPath, sc, e)) sc = g_serverConfig; }
    std::vector<VsBenchPeer> out;
    if (!vsconfig::needsFrontDoor(sc)) return out;   // ★ one process holds the one radio: there is nobody else to ask
    for (size_t i = 0; i < sc.radios.size(); ++i) {
        const auto& r = sc.radios[i];
        if (!r.enabled || !r.configured) continue;   // ★ the supervisor's two gates: no process runs for it
        if (!g_amFrontDoor.load() && !g_myRadioSerial.empty() && r.serial == g_myRadioSerial) continue;   // ★ ourselves
        VsBenchPeer pr;
        pr.serial = r.serial; pr.label = r.label.empty() ? r.driver : r.label; pr.port = vsconfig::portForRadio(sc, i);
        out.push_back(pr);
    }
    return out;
}
/** ★★★ b101 HOW MANY LISTENERS A RESTART FROM THIS PROCESS WOULD DROP — the setup page says it BEFORE the save ("Saving
 *  this restarts the radio: 3 listeners will be disconnected"). A radio's process: its own. The front door: every radio
 *  behind it, asked over loopback (/vibeserver.json carries `listeners`) — an upper bound, since whether systemd carries
 *  a door restart on to the radios depends on the init; the owner is better warned of three than surprised by them. */
/*  ★★ b101 OF WHAT WILL RESTART (restart_target.h): one radio's change counts that radio's listeners only; a whole-server
 *  restart counts every radio's, from whichever process answered (a radio's page asks the door to restart them all). */
static int listenersARestartWouldDrop(const vsrestart::Plan& plan) {
    const bool behindDoor = !g_amFrontDoor.load() && !g_myRadioSerial.empty() && vsconfig::needsFrontDoor(g_serverConfig);
    if (!g_amFrontDoor.load() && !behindDoor) return vibe::LocalSdrShim::instance().listenerCount();   // ★ the one process
    const auto wanted = [&](const std::string& serial) {
        return plan.whole || std::find(plan.radios.begin(), plan.radios.end(), serial) != plan.radios.end();
    };
    int n = 0;
    if (behindDoor && wanted(g_myRadioSerial)) n += vibe::LocalSdrShim::instance().listenerCount();
    for (const auto& pr : vsBenchPeers()) {
        if (!wanted(pr.serial)) continue;
        std::string body;
        if (vsLocalHttp("GET", pr.port, "/vibeserver.json", body, 3000) == 200) {
            const long v = vibe::benchquiet::jsonNum(body, "listeners");
            if (v > 0) n += (int)v;
        }
    }
    return n;
}
/** ★★ b101 LIVE NOW (vibe_gallery_live.h): the OTHER radio processes' live rows, for this process's live.json and
 *  gallery.json's "liveNow" — the gallery is the machine's, so a front door (and a radio behind one) lists every radio's
 *  items, each with the route to its own process ("via":"/r/<id>", which that process stamps). Asked over loopback with the
 *  machine's admin ticket (a private gallery still answers its own door), at most every kGalLiveCacheSec; a refresh in
 *  flight is never waited for — the last answer is used (a request thread never queues behind a slow peer). */
static constexpr int kGalLiveCacheSec = 4;
static std::string galleryLivePeerRows() {
    static std::mutex m;
    static std::string cached;
    static double at = -1e9;
    static std::atomic<bool> busy{false};
    { std::lock_guard<std::mutex> lk(m); if (vsBenchNow() - at < kGalLiveCacheSec) return cached; }
    bool expect = false;
    if (!busy.compare_exchange_strong(expect, true)) { std::lock_guard<std::mutex> lk(m); return cached; }
    std::string rows;
    for (const auto& pr : vsBenchPeers()) {
        std::string body;
        if (vsLocalHttp("GET", pr.port, "/vibeserver/gallery/live.json?local=1&vs_admin_ticket=" + vibe::LocalSdrShim::machineAdminTicket(), body, 800) != 200) continue;
        // ★ the "items" array's members, verbatim (strings may hold brackets: scanned with quotes respected)
        const size_t a = body.find("\"items\":[");
        if (a == std::string::npos) continue;
        size_t i = a + 9, depth = 0; bool str = false, esc = false;
        const size_t from = i;
        for (; i < body.size(); ++i) {
            const char c = body[i];
            if (str) { if (esc) esc = false; else if (c == '\\') esc = true; else if (c == '"') str = false; continue; }
            if (c == '"') str = true;
            else if (c == '[' || c == '{') ++depth;
            else if (c == ']' || c == '}') { if (depth == 0) break; --depth; }
        }
        const std::string part = body.substr(from, i - from);
        if (part.empty() || i >= body.size()) continue;
        rows += (rows.empty() ? "" : ",") + part;
    }
    { std::lock_guard<std::mutex> lk(m); cached = rows; at = vsBenchNow(); }
    busy = false;
    return rows;
}
/** The admin-gated route to a peer — a ticket the machine's shared admin secret signs (never an open endpoint). */
static std::string vsPeerPath(const std::string& verb, bool force) {
    return "/vibeserver/benchmark?hold=" + verb + (force ? "&force=1" : "")
         + "&vs_admin_ticket=" + vibe::LocalSdrShim::machineAdminTicket();
}

/* ── the COORDINATOR's half: check, hold, keep holding, let go ── */
static std::mutex              g_bqPeersMx;
static std::vector<VsBenchPeer> g_bqPeers;          // ★ the peers this process holds for its run
static std::atomic<bool>       g_bqRenewOn{false};
static std::thread             g_bqRenewer;

/** Step 1 — nothing changes yet. Every other radio is asked whether it has listeners and could hold still; this process's
 *  own radio counts too. "" = go on (`peers` = who to hold); otherwise the sentence to refuse with. */
static std::string vsBenchCheckMachine(bool force, std::vector<VsBenchPeer>& peers) {
    using namespace vibe::benchquiet;
    peers.clear();
    std::vector<std::pair<std::string, int>> who;
    if (!g_amFrontDoor.load()) who.push_back({vsMyRadioLabel(), vibe::LocalSdrShim::instance().listenerCount()});
    for (auto& pr : vsBenchPeers()) {
        std::string body;
        const int st = vsLocalHttp("GET", pr.port, vsPeerPath("check", false), body, 10000);
        if (st == 0) {
            /* ★ A radio whose process KNOWS it is not running (its device missing or would not open — the radio-status
             *  file it writes from its restart loop) costs the machine nothing: skipped, and said. Anything else that
             *  does not answer could be busy, so the run does not go ahead beside it. */
            const RadioStatus rs = radioStatusRead(pr.serial);
            if (rs.present) {
                std::fprintf(stderr, "VibeServer: benchmark: %s is not running (%s) \xe2\x80\x94 nothing to stop there\n",
                             pr.label.c_str(), rs.state.c_str());
                continue;
            }
            return cannotQuietRefusal(pr.label, noAnswerWhy());
        }
        if (st != 200 || body.find("\"hold\":\"check\"") == std::string::npos) {
            // ★ A 200 without "hold" is an older build answering GET with its saved result: it cannot be asked to hold.
            const std::string e = jsonStr(body, "error");
            return cannotQuietRefusal(pr.label, st == 200 ? "runs an older VibeServer that cannot be asked to hold still (restart it)"
                                                          : "would not say whether it could hold still (" + (e.empty() ? "HTTP " + std::to_string(st) : e) + ")");
        }
        if (jsonTrue(body, "busy")) return "The benchmark did not start: " + pr.label + " is running a benchmark of its own.";
        if (jsonTrue(body, "held")) return "The benchmark did not start: " + pr.label + " is already held still for another benchmark on this machine.";
        const long n = jsonNum(body, "listeners");
        who.push_back({pr.label, n > 0 ? (int)n : 0});
        peers.push_back(pr);
    }
    if (!force) { const std::string l = listenersRefusal(who); if (!l.empty()) return l; }
    return "";
}
/** Let every held peer go (and stop renewing). Safe to call twice. */
static void vsBenchReleasePeers() {
    g_bqRenewOn.store(false);
    if (g_bqRenewer.joinable() && g_bqRenewer.get_id() != std::this_thread::get_id()) g_bqRenewer.join();
    std::vector<VsBenchPeer> peers;
    { std::lock_guard<std::mutex> lk(g_bqPeersMx); peers.swap(g_bqPeers); }
    for (auto& pr : peers) {
        if (!pr.held) continue;
        std::string body;
        const int st = vsLocalHttp("POST", pr.port, vsPeerPath("off", false), body, 15000);
        if (st != 200) std::fprintf(stderr, "VibeServer: benchmark: %s did not answer the release (HTTP %d) \xe2\x80\x94 its lease "
                                            "brings it back by itself\n", pr.label.c_str(), st);
    }
}
/** Step 2 — hold every peer (under a lease, renewed while the run lasts). On any refusal everything already held is let
 *  go again and the sentence comes back. */
static std::string vsBenchHoldPeers(bool force, std::vector<VsBenchPeer> peers) {
    using namespace vibe::benchquiet;
    for (auto& pr : peers) {
        std::string body;
        const int st = vsLocalHttp("POST", pr.port, vsPeerPath("on", force), body, 60000);
        if (st == 200 && jsonTrue(body, "held")) {
            pr.held = true;
            std::lock_guard<std::mutex> lk(g_bqPeersMx);
            g_bqPeers.push_back(pr);
            continue;
        }
        vsBenchReleasePeers();
        const std::string e = jsonStr(body, "error");
        if (e.find("listener") != std::string::npos) return e;   // ★ the page offers "Run it anyway?" on this
        return cannotQuietRefusal(pr.label, st == 0 ? noAnswerWhy() : "could not be taken off the air (" + (e.empty() ? "HTTP " + std::to_string(st) : e) + ")");
    }
    if (!peers.empty()) {
        g_bqRenewOn.store(true);
        g_bqRenewer = std::thread([] {
            double next = vsBenchNow() + renewSec();
            while (g_bqRenewOn.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                if (vsBenchNow() < next) continue;
                next = vsBenchNow() + renewSec();
                std::vector<VsBenchPeer> peers;
                { std::lock_guard<std::mutex> lk(g_bqPeersMx); peers = g_bqPeers; }
                for (const auto& pr : peers) {
                    std::string body;
                    if (vsLocalHttp("POST", pr.port, vsPeerPath("renew", true), body, 30000) != 200)
                        std::fprintf(stderr, "VibeServer: benchmark: %s did not renew its hold\n", pr.label.c_str());
                }
            }
        });
    }
    return "";
}
/** Steps 1 + 2 + this process's own radio, in that order. "" = the machine is quiet; otherwise nothing is held and the
 *  sentence says why. `released`: this process's radio was released (the caller takes it back — vsBenchBringBack). */
static std::string vsBenchQuietMachine(bool force, bool& released) {
    released = false;
    std::vector<VsBenchPeer> peers;
    std::string refuse = vsBenchCheckMachine(force, peers);
    if (!refuse.empty()) return refuse;
    refuse = vsBenchHoldPeers(force, peers);
    if (!refuse.empty()) return refuse;
    std::string why;
    if (!vibe::LocalSdrShim::instance().benchQuiesce(released, why)) {
        vsBenchReleasePeers();
        return vibe::benchquiet::cannotQuietRefusal(vsMyRadioLabel(), why);
    }
    std::fprintf(stderr, "VibeServer: benchmark: the machine is quiet (%zu other radio process(es) held)\n", peers.size());
    return "";
}
/** After the run, whatever happened in it: the other radios first, then this one, then the idle work. */
static void vsBenchWakeMachine(bool released) {
    vsBenchReleasePeers();
    vsBenchBringBack(released);
    vibe::LocalSdrShim::instance().benchUnhold();
}

/* ── a PEER's half: held still for a benchmark another process on this machine is running ── */
static std::mutex                   g_bqHoldMx;
static vibe::benchquiet::Lease      g_bqLease;
static bool                         g_bqHoldReleased = false;
static std::mutex                   g_bqBackMx;   // ★ held while a bring-back runs: a new hold waits for it
static void vsBenchHoldEnd(const std::string& why) {
    bool rel;
    {
        std::lock_guard<std::mutex> lk(g_bqHoldMx);
        if (!g_bqLease.on) return;
        g_bqLease.end();
        rel = g_bqHoldReleased; g_bqHoldReleased = false;
    }
    std::fprintf(stderr, "VibeServer: benchmark hold ended \xe2\x80\x94 %s; the radio comes back\n", why.c_str());
    std::thread([rel] {
        std::lock_guard<std::mutex> back(g_bqBackMx);
        vsBenchBringBack(rel);
        vibe::LocalSdrShim::instance().benchUnhold();
        std::fprintf(stderr, "VibeServer: benchmark hold: the radio is back on the air\n");
    }).detach();
}
static std::string vsBenchHoldVerb(const std::string& verb, bool force, std::string& err) {
    using namespace vibe::benchquiet;
    auto& shim = vibe::LocalSdrShim::instance();
    auto& p = vibe::benchProgress();
    if (verb == "check") {
        bool held;
        { std::lock_guard<std::mutex> lk(g_bqHoldMx); held = g_bqLease.on; }
        return "{\"hold\":\"check\",\"listeners\":" + std::to_string(shim.listenerCount())
             + ",\"busy\":" + (p.running.load() ? "true" : "false") + ",\"held\":" + (held ? "true" : "false") + "}";
    }
    if (verb == "on" || verb == "renew") {
        {
            std::lock_guard<std::mutex> lk(g_bqHoldMx);
            if (g_bqLease.on) {
                g_bqLease.hold(vsBenchNow(), leaseSec());
                return "{\"hold\":\"" + verb + "\",\"held\":true}";
            }
        }
        if (verb == "on") {
            if (p.running.load()) { err = "it is running a benchmark of its own"; return ""; }
            const int n = shim.listenerCount();
            if (n > 0 && !force) { err = listenersRefusal({{vsMyRadioLabel(), n}}); return ""; }
        }
        std::lock_guard<std::mutex> back(g_bqBackMx);   // ★ never quiet a radio while the last hold's bring-back still runs
        bool rel = false;
        std::string why;
        if (!shim.benchQuiesce(rel, why)) { err = why; return ""; }
        {
            std::lock_guard<std::mutex> lk(g_bqHoldMx);
            g_bqLease.hold(vsBenchNow(), leaseSec());
            g_bqHoldReleased = rel;
        }
        std::fprintf(stderr, "VibeServer: benchmark hold: this radio is off the air while a benchmark measures this machine "
                             "(lease %.0f s)\n", leaseSec());
        // ★ The lease: if the coordinator dies, the radio brings itself back.
        std::thread([] {
            for (;;) {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                bool expired;
                {
                    std::lock_guard<std::mutex> lk(g_bqHoldMx);
                    if (!g_bqLease.on) return;
                    expired = g_bqLease.expired(vsBenchNow());
                }
                if (expired) { vsBenchHoldEnd("its lease ran out (the benchmark that held it did not say it had finished)"); return; }
            }
        }).detach();
        return "{\"hold\":\"" + verb + "\",\"held\":true,\"released\":" + (rel ? "true" : "false") + "}";
    }
    if (verb == "off") {
        vsBenchHoldEnd("the benchmark has finished");
        return "{\"hold\":\"off\",\"held\":false}";
    }
    err = "unknown hold request";
    return "";
}
static bool vsBenchHeldByPeer() { std::lock_guard<std::mutex> lk(g_bqHoldMx); return g_bqLease.on; }
/** ★ TEST-ONLY (VIBESERVER_TEST_BENCH_STUB_SEC): the measurement replaced by a wait of that many seconds, so the quiet
 *  around it can be proved end to end in seconds (scripts/test-bench-quiet.mjs). 0 = the real benchmark. */
static double vsBenchStubSec() {
    const char* e = std::getenv("VIBESERVER_TEST_BENCH_STUB_SEC");
    return e && *e ? std::max(0.0, std::atof(e)) : 0.0;
}
static void vsBenchStubWait(double sec) {
    auto& p = vibe::benchProgress();
    p.steps.store((int)std::ceil(sec));
    for (int i = 0; i < (int)std::ceil(sec); ++i) { vibe::benchStep("stub"); std::this_thread::sleep_for(std::chrono::seconds(1)); }
}

/* ★★ AN ICOM'S POWER, FOR THE FRONT DOOR'S RADIO LIST (Stuart, 2026-11-05). USB there + CI-V answering = "on"; USB there +
 *  CI-V silent = "off"; USB gone = "absent". Written by the radio's own process (which already watches the link: identify
 *  every 3 s while it is silent) on every change and every 30 s, beside the radio-status record; read by whichever
 *  process answers /vibeserver/radios. A file older than kIcomPowerFreshSec (the process stopped) means "unknown" — the
 *  radio is then listed exactly as before. */
static constexpr long long kIcomPowerFreshSec = 90;
static std::string icomPowerPath(const std::string& serial) {
    const std::string s = radioStatusPath(serial);
    const size_t k = s.rfind("radio-status-");
    return k == std::string::npos ? s + ".power" : s.substr(0, k) + "icom-power-" + serial + ".json";
}
struct IcomPowerRec { std::string state; bool autoOn = false, byOwner = false; long long last = 0; };
static IcomPowerRec icomPowerRead(const std::string& serial) {
    IcomPowerRec r;
    if (!vsconfig::validSerial(serial)) return r;
    FILE* f = std::fopen(icomPowerPath(serial).c_str(), "r");
    if (!f) return r;
    char buf[256] = {0};
    const size_t n = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    const std::string j(buf, n);
    const size_t a = j.find("\"state\":\"");
    if (a != std::string::npos) { const size_t b = j.find('"', a + 9); if (b != std::string::npos) r.state = j.substr(a + 9, b - a - 9); }
    r.autoOn = j.find("\"autoOn\":true") != std::string::npos;
    r.byOwner = j.find("\"byOwner\":true") != std::string::npos;
    if (const size_t l = j.find("\"last\":"); l != std::string::npos) r.last = std::atoll(j.c_str() + l + 7);
    if ((long long)std::time(nullptr) - r.last > kIcomPowerFreshSec) r.state.clear();   // ★ stale = unknown
    return r;
}
static void icomPowerWrite(const std::string& serial, const std::string& state, bool autoOn, bool byOwner) {
    if (!vsconfig::validSerial(serial)) return;
    const std::string path = icomPowerPath(serial), tmp = path + ".tmp";
    if (FILE* f = std::fopen(tmp.c_str(), "w")) {
        std::fprintf(f, "{\"state\":\"%s\",\"autoOn\":%s,\"byOwner\":%s,\"last\":%lld}\n", state.c_str(),
                     autoOn ? "true" : "false", byOwner ? "true" : "false", (long long)std::time(nullptr));
        const bool ok = std::fclose(f) == 0;
        if (!ok || std::rename(tmp.c_str(), path.c_str()) != 0) std::remove(tmp.c_str());
    }
}

static void radioStatusClear(const std::string& serial) {
    if (!vsconfig::validSerial(serial)) return;
    ::unlink(radioStatusPath(serial).c_str());
}

/** ★★★ FORGET THIS RADIO (Stuart 12-18: "quickly remove a radio with a duff config and it immediately shows up ready to be
 *  set up fresh" — Almere's B210, from the Setup page, no TUI). What the radio LEARNED goes with it: its status, AFC
 *  correction, last DAB block and DAB scan, an Icom's power record. What the OWNER made stays: bookmarks (by serial —
 *  they come back when it is set up again) and the connection history. */
static void radioForgetFiles(const std::string& serial) {
    if (!vsconfig::validSerial(serial)) return;
    radioStatusClear(serial);
    std::string tag;
    for (char c : serial) if (std::isalnum((unsigned char)c) || c == '-' || c == '_') tag += c;
    const std::string d = vsDataDir();
    for (const std::string& f : { d + "/afc-" + tag + ".txt", d + "/dab-scan-" + tag + ".txt", d + "/dab-last-" + tag + ".txt",
                                  d + "/icom-power-" + serial + ".json" })
        ::unlink(f.c_str());
}

/** ★★★ IS THIS CONFIGURED RADIO UNPLUGGED? See sdr_presence.h for the rule and why.
 *  `heldUnseen` = OUR OWN radios of the same driver that should be running (enabled, configured, no
 *  failure on file) and that the driver did not name — a sibling process streaming an RSP makes it
 *  invisible to the SDRplay API, and without this every RSP machine with two radios would read
 *  "uncertain" for ever. A sibling with a failure on file is NOT counted: it is not holding anything. */
static vibe::Presence radioPresence(const vsconfig::ServerConfig& srv, const vsconfig::RadioConfig& r,
                                    const std::vector<vibe::DetectedRadio>& detected,
                                    const vibe::UsbBusCounts& bus) {
    int heldUnseen = 0;
    for (const auto& o : srv.radios) {
        if (o.serial == r.serial || o.driver != r.driver) continue;
        if (!o.enabled || !o.configured || o.serial.empty()) continue;
        bool named = false;
        for (const auto& d : detected) if (d.driver == o.driver && d.serial == o.serial) { named = true; break; }
        if (named) continue;
        if (radioStatusRead(o.serial).present) continue;
        heldUnseen++;
    }
    return vibe::decidePresence(r.driver, r.serial, detected, bus.forDriver(r.driver), heldUnseen);
}

/** OUR other radios of this driver that should be running, each holding one device: enabled,
 *  configured, and no failure on file. (A released one holds nothing — counted anyway, which only
 *  ever makes knownInUseElsewhere say LESS, the safe direction.) */
static int runningOursOf(const vsconfig::ServerConfig& srv, const vsconfig::RadioConfig& r) {
    int n = 0;
    for (const auto& o : srv.radios) {
        if (o.serial == r.serial || o.driver != r.driver) continue;
        if (!o.enabled || !o.configured || o.serial.empty()) continue;
        if (radioStatusRead(o.serial).present) continue;
        n++;
    }
    return n;
}

/** ★★★ DO WE KNOW ANOTHER PROGRAM HAS THIS RADIO? See vibe::knownInUseElsewhere for the rule.
 *  `rspListed`: how many RSPs a working SDRplay API listed in the enumeration just taken, -1 when
 *  unknown — pass it ONLY for a radio that enumeration did not name (see rspListedIn). */
static bool radioKnownInUse(const vsconfig::ServerConfig& srv, const vsconfig::RadioConfig& r,
                            const vibe::UsbBusCounts& bus, bool rtlBusy, int rspListed = -1) {
    return vibe::knownInUseFor(r.driver, rtlBusy, bus.forDriver(r.driver), bus.claimedForDriver(r.driver),
                               runningOursOf(srv, r), rspListed);
}

/** ★★ THE SDRplay API'S OWN WORD, from a detectRadios() taken JUST NOW (SdrplaySource::lastListOk
 *  describes the most recent enumeration, so call this straight after it): how many RSPs the API
 *  listed, or -1 when the API did not answer — a dead service lists nothing and proves nothing. */
static int rspListedIn(const std::vector<vibe::DetectedRadio>& detected) {
    if (!vibe::SdrplaySource::lastListOk()) return -1;
    int n = 0;
    for (const auto& d : detected) if (d.driver == "sdrplay") n++;
    return n;
}

/** The same question asked of the SDRplay API alone, for a running radio whose take-back failed —
 *  no RTL is opened to answer it. -1 when the API did not answer OR it does list `serial` (then the
 *  failure was something else, and the claimed-interface rule decides). */
static int rspListedWithout(const std::string& serial) {
    const int n = vibe::SdrplaySource::deviceCount();
    if (!vibe::SdrplaySource::lastListOk()) return -1;
    for (int i = 0; i < n; i++) {
        const std::string nm = vibe::SdrplaySource::deviceName(i);
        const size_t sp = nm.find_last_of(' ');
        if (sp != std::string::npos && nm.substr(sp + 1) == serial) return -1;
    }
    return n;
}

/** "busy" records age out like the shim's radioBusy: we only learn it by failing to take the
 *  radio, and the other program may have let go since. A radio stuck failing at start re-writes
 *  its record every few seconds, so a live one is always fresh. */
static constexpr long long kInUseFreshSec = 60;
static bool radioStatusInUseFresh(const RadioStatus& st) {
    return st.present && st.state == "busy" && (long long)std::time(nullptr) - st.last <= kInUseFreshSec;
}

/** What the USB bus reports right now, so the page can PROVE the change took rather than assuming
 *  it did. A verified write to a chip that never lost power still reads the old serial. */
static std::vector<std::string> rtlSerialsOnBus() {
    std::vector<std::string> out;
    const uint32_t n = rtlsdr_get_device_count();
    for (uint32_t i = 0; i < n; ++i) {
        char sn[256] = {0};
        // ★ The CONFIG form (vibe_serial.h), as detectRadios() gives it — the pending marker and the config are
        //   in that form, and this list is put into JSON unescaped by the status handler.
        if (rtlsdr_get_device_usb_strings(i, nullptr, nullptr, sn) == 0) out.push_back(vibe::configSerial(sn));
    }
    return out;
}

/**
 * Rewrite an RTL dongle's serial, with every guard the operation deserves.
 *
 * ★★★ ONE IMPLEMENTATION, TWO FRONT ENDS. The terminal asks the operator to type the new serial;
 *     the browser asks them to confirm in a dialog. Everything BETWEEN those two moments — refuse
 *     a chip we cannot fully parse, take a backup before touching anything, verify by re-reading
 *     from a fresh handle — is identical, and must stay identical: this is the one operation here
 *     that can leave a device unusable, so a second copy that drifts is not an option.
 *
 * @param confirm  the operator's confirmation, which must equal `newSerial`. The CLI reads it from
 *                 the terminal; the web endpoint takes it from the request. Deliberately NOT a
 *                 bool: "are you sure?" is answered by typing the thing, not by clicking yes.
 * @param out      every message worth showing, success or failure. Also printed when `verbose`.
 */
static bool rtlSerialWrite(int index, const std::string& newSerial, const std::string& confirm,
                           bool verbose, std::string& out) {
    auto say = [&](const std::string& m) {
        if (!out.empty()) out += " ";
        out += m;
        if (verbose) std::fprintf(stderr, "VibeServer: %s\n", m.c_str());
    };

    std::string err;
    if (!vibe::rtlSerialAcceptable(newSerial, err)) { say(err); return false; }

    const uint32_t n = rtlsdr_get_device_count();
    if (index < 0 || (uint32_t)index >= n) {
        say("there is no RTL-SDR " + std::to_string(index) + " (" + std::to_string(n) + " found)");
        return false;
    }
    rtlsdr_dev_t* dev = nullptr;
    if (rtlsdr_open(&dev, (uint32_t)index) != 0 || !dev) {
        say("could not open that dongle — something else is using it. Stop the radio first.");
        return false;
    }
    uint8_t buf[vibe::RTL_EEPROM_SIZE] = {0};
    if (rtlsdr_read_eeprom(dev, buf, 0, sizeof buf) < 0) {
        say("could not read the dongle's memory — nothing was changed.");
        rtlsdr_close(dev); return false;
    }
    vibe::RtlEeprom cur;
    if (!vibe::rtlEepromParse(buf, sizeof buf, cur, err)) {
        // ★ The parts we could not read are exactly the parts we would destroy.
        say(err + " — refusing to write to a chip we do not fully understand. Nothing changed.");
        rtlsdr_close(dev); return false;
    }
    std::vector<uint8_t> want;
    if (!vibe::rtlEepromWithSerial(cur, newSerial, want, err)) {
        say(err + " — nothing was changed.");
        rtlsdr_close(dev); return false;
    }

    // ── The backup, before anything is written ──────────────────────────────────────────────
    // ★ NO BACKUP, NO WRITE. Without it a failed write leaves nothing to restore from, and this is
    //   the operation where that matters most.
    // ★★★ ROOT, WRITING INTO THE DAEMON'S DIRECTORY (2026-10-03 security pass). Three things a
    //     compromised daemon could otherwise have used to aim this write anywhere on the machine:
    //       · `eeprom` replaced by a symlink to a directory  → opened O_DIRECTORY|O_NOFOLLOW and
    //         the file created RELATIVE to that descriptor, so a link there fails the open;
    //       · a symlink planted at the backup's name           → O_CREAT|O_EXCL|O_NOFOLLOW fails;
    //       · a serial read off the dongle containing '/' or ".." → only [A-Za-z0-9._-] survive
    //         into the file name (the EEPROM is writable by anyone with the dongle; not trusted).
#ifdef _WIN32
    const std::string dir = vsconfig::defaultDir() + "/eeprom";
#else
    ::mkdir("/var/lib/vibeserver", 0755);
    const std::string dir = "/var/lib/vibeserver/eeprom";
#endif
    ::mkdir(dir.c_str(), 0755);
    char stamp[32]; const std::time_t t = std::time(nullptr);
    std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", std::localtime(&t));
    std::string safeSerial = cur.serial.empty() ? "unnamed" : cur.serial;
    for (char& c : safeSerial)
        if (!std::isalnum((unsigned char)c) && c != '.' && c != '_' && c != '-') c = '_';
    if (safeSerial[0] == '.') safeSerial = "_" + safeSerial;
    const std::string leaf   = safeSerial + "-" + stamp + ".bin";
    const std::string backup = dir + "/" + leaf;
#ifdef _WIN32
    // ★ Windows cannot open a folder as a descriptor, so no openat(); the backup is made by name, still
    //   O_EXCL (never over an older backup) and binary. The folder is the one created just above.
    const int bfd = ::open(backup.c_str(), O_WRONLY | O_CREAT | O_EXCL | _O_BINARY, 0644);
#else
    const int dfd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    const int bfd = dfd < 0 ? -1
                  : ::openat(dfd, leaf.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (dfd >= 0) ::close(dfd);
#endif
    FILE* bf = bfd >= 0 ? ::fdopen(bfd, "wb") : nullptr;
    if (bf) {
        const bool wrote  = std::fwrite(buf, 1, sizeof buf, bf) == sizeof buf;
        const bool closed = std::fclose(bf) == 0;
        if (!wrote || !closed) { say("the backup did not write fully — stopping here."); rtlsdr_close(dev); return false; }
    } else {
        if (bfd >= 0) ::close(bfd);
        say("could not save a backup to " + backup + " — stopping here.");
        rtlsdr_close(dev); return false;
    }

    if (verbose) {
        std::printf("\n  Dongle %d:  %s %s\n", index, cur.manufacturer.c_str(), cur.product.c_str());
        std::printf("  Serial:    %s  ->  %s\n", cur.serial.c_str(), newSerial.c_str());
        std::printf("  Backup:    %s\n\n", backup.c_str());
    }
    if (confirm != newSerial) {
        say("cancelled — nothing was changed.");
        rtlsdr_close(dev); return false;
    }

    // ── Write, then prove it ────────────────────────────────────────────────────────────────
    if (rtlsdr_write_eeprom(dev, want.data(), 0, (uint16_t)want.size()) < 0) {
        say("the write failed. The dongle is probably untouched; if it now misbehaves, restore "
            "from " + backup);
        rtlsdr_close(dev); return false;
    }
    rtlsdr_close(dev);

    // ★★ READ IT BACK FROM A FRESH HANDLE. Verifying from the same open handle would be happy to
    //    hand us a cached copy of what we just sent, which proves nothing about the chip.
    dev = nullptr;
    if (rtlsdr_open(&dev, (uint32_t)index) == 0 && dev) {
        uint8_t check[vibe::RTL_EEPROM_SIZE] = {0};
        const bool readOk = rtlsdr_read_eeprom(dev, check, 0, sizeof check) >= 0;
        rtlsdr_close(dev);
        if (!readOk || std::memcmp(check, want.data(), want.size()) != 0) {
            say("the dongle did not read back what we wrote. Restore it from " + backup
                + " before using it.");
            return false;
        }
        // ★★ SAYING THIS MATTERS, because otherwise the write looks like it failed. The RTL2832U
        //    reads its EEPROM at POWER-ON, so the new serial does not appear until the device
        //    loses power. Measured on the Pi 2026-08-07: after a verified write the chip read back
        //    the new serial while USB still reported the old one. A REBOOT clears it (the Pi drops
        //    port power); unbind/bind and toggling `authorized` do NOT, because neither removes
        //    power — so "re-enumerate it in software" is advice that quietly does nothing.
        say("Done, and verified by reading it back. Unplug the dongle and plug it back in — or "
            "reboot — for the new serial to take effect. Until then it still reports the old one ("
            + cur.serial + ").");
        return true;
    }
    say("Written, but it could not be reopened to verify. Unplug it and plug it in again, then "
        "check the serial. Backup: " + backup);
    return true;
}

/** The command-line front end: confirmation is typed at the terminal. */
static int setRtlSerial(int index, const std::string& newSerial) {
    std::string err;
    if (!vibe::rtlSerialAcceptable(newSerial, err)) {
        std::fprintf(stderr, "VibeServer: %s\n", err.c_str());
        return 1;
    }
    std::printf("\n  This writes to the dongle's memory. If it is interrupted the dongle can be\n"
                "  left unusable. Do not unplug it, and do not do this on a machine that might\n"
                "  lose power.\n\n");
    std::printf("  Type the new serial to confirm, or anything else to cancel: ");
    std::fflush(stdout);
    char typed[128] = {0};
    if (!std::fgets(typed, sizeof typed, stdin)) return 1;
    std::string confirm(typed);
    while (!confirm.empty() && (confirm.back() == '\n' || confirm.back() == '\r')) confirm.pop_back();

    std::string out;
    const bool ok = rtlSerialWrite(index, newSerial, confirm, /*verbose=*/true, out);
    std::printf("\n  %s\n\n", out.c_str());
    return ok ? 0 : 1;
}

/** True when this process owns the machine's main port — it serves the landing page and
 *  the setup page for every radio, not just its own. */
static bool g_isPrimaryRadio = true;

/** ★ The external antenna switch (2026-10-09): connect only when the owner's setup CHANGED — a save of an unrelated
 *  tab must not drop and re-make the broker connection (and re-query every relay) for nothing. */
static void applyAntennaSwitch(const std::string& sw) {
    static std::string last = "\x01";
    if (sw == last) return;
    last = sw;
    vibe::LocalSdrShim::instance().setAntennaSwitch(sw);
}

// ── The receiver's published location ─────────────────────────────────────────────────────
static Opts g_locOpts;
/** The home location from the options — or, with `mv`, the nearest town / region while moving. Re-run
 *  whenever moveloc.json changes (every process polls it), so listeners, maps and the listing follow. */
static void publishLocation(const Opts& o, const vsmoveloc::Place* mv) {
    {
        // ★★★ DERIVE lat/lon FROM THE LOCATOR. The first version passed the grid straight through
        // and computed no coordinates, so a receiver with only a locator set showed no place under
        // its name and did not appear on any map (Stuart, 2026-08-01). The Mac has always done this
        // (VibeServerApp.swift gridCentre) and only emits "grid" INSIDE the lat/lon block — so
        // without coordinates the grid never reaches a client either.
        // ★★ THE CENTRE OF THE SQUARE, NOT THE CORNER. A corner biases every distance by half a
        // square in a fixed direction, which is a systematic error rather than the honest rounding
        // the operator asked for by giving a locator in the first place. Same comment as the Mac's,
        // and the same arithmetic, so the two agree to the metre.
        auto gridCentre = [](const std::string& g, double& lat, double& lon) -> bool {
            std::string u; for (char c : g) u += (char)toupper((unsigned char)c);
            if (u.size() != 4 && u.size() != 6) return false;
            if (!isalpha((unsigned char)u[0]) || !isalpha((unsigned char)u[1])
                || !isdigit((unsigned char)u[2]) || !isdigit((unsigned char)u[3])) return false;
            int f1 = u[0] - 'A', f2 = u[1] - 'A';
            if (f1 < 0 || f1 >= 18 || f2 < 0 || f2 >= 18) return false;
            int s1 = u[2] - '0',  s2 = u[3] - '0';
            lon = f1 * 20.0 + s1 * 2.0 - 180.0;
            lat = f2 * 10.0 + s2 * 1.0 - 90.0;
            if (u.size() == 6) {
                if (!isalpha((unsigned char)u[4]) || !isalpha((unsigned char)u[5])) return false;
                int t1 = u[4] - 'A', t2 = u[5] - 'A';
                if (t1 < 0 || t1 >= 24 || t2 < 0 || t2 >= 24) return false;
                lon += t1 * (2.0 / 24.0) + (1.0 / 24.0);      // + half a sub-square
                lat += t2 * (1.0 / 24.0) + (0.5 / 24.0);
            } else { lon += 1.0; lat += 0.5; }                // + half a square
            return true;
        };
        double la = 0, lo = 0; bool haveLL = false;
        std::string place = o.rxPlace, grid = o.rxGrid, iso = o.rxIso;
        if (mv && mv->valid) {
            // ★★★ MOVING: the nearest large town (or a region) and ITS centre — never the home location's
            //     precision, never the machine's own position. The home location returns with the tick off.
            la = mv->lat; lo = mv->lon; haveLL = true;
            place = mv->region ? mv->label + " (region)" : mv->label;
            grid = mv->grid;
            if (!mv->iso.empty()) iso = mv->iso;
        } else if (!o.rxLat.empty() && !o.rxLon.empty()) {
            la = atof(o.rxLat.c_str()); lo = atof(o.rxLon.c_str()); haveLL = true;
        } else if (!o.rxGrid.empty()) {
            haveLL = gridCentre(o.rxGrid, la, lo);            // exact coordinates win; this is the fallback
            if (!haveLL) std::fprintf(stderr, "VibeServer: --locator \"%s\" is not a Maidenhead square "
                                              "(expected 4 or 6 characters, e.g. IO81jm)\n", o.rxGrid.c_str());
        }
        std::string j; auto add = [&](const std::string& k, const std::string& v, bool quote) {
            if (v.empty()) return;
            if (!j.empty()) j += ",";
            j += "\"" + k + "\":" + (quote ? "\"" + v + "\"" : v);
        };
        add("name",  o.rxName,  true);
        add("iso",   iso,       true);
        add("label", place,     true);
        if (haveLL && la >= -90 && la <= 90 && lo >= -180 && lo <= 180) {
            char b[64];
            std::snprintf(b, sizeof b, "%.6f", la); add("lat", b, false);
            std::snprintf(b, sizeof b, "%.6f", lo); add("lon", b, false);
            // ★ Echo the operator's OWN locator when they gave one — recomputing it from the
            // square's centre returns the same square, but showing back exactly what was typed is
            // less confusing than showing a value they did not enter. (The Mac's words.)
            add("grid", grid, true);
        }
        if (!j.empty()) vibe::LocalSdrShim::setLocationJson("{" + j + "}");
    }
}

/** ★★ beta95 the front door's ONE merged community feed: every enabled radio's blocked modes (LocalSdrShim::setCommunityDoorRadios). */
static void applyCommunityDoorRadios(const vsconfig::ServerConfig& c) {
    std::vector<std::string> v;
    for (const auto& r : c.radios) if (r.enabled && r.configured) v.push_back(r.blockedModes);
    vibe::LocalSdrShim::setCommunityDoorRadios(v);
}

/* ── ★★★ b101 LIVE SETTINGS: ONE APPLIER PER SCOPE, CALLED FROM THE SAVE AND FROM THE CONFIG WATCH ─────────────────────
 *  (Stuart 2026-12-03, the RX888 box: an antenna edit restarted the radio, dropped every listener and moved its tunnel.)
 *  A save is answered by ONE process — the front door, or a radio's — and the others learn of it from config.json. So
 *  whatever a save applies live, the watch in every OTHER process must apply too, or "live" is true only for the
 *  process that happened to answer. live_settings.h lists the fields these two functions cover; a save that changes
 *  only those no longer restarts anything. */

/** THIS radio's live owner settings — the gain rules, the aerial, the landing, background decoding, the etiquette. */
static void applyRadioLive(const vsconfig::ServerConfig& srv, const vsconfig::RadioConfig& r, bool adopt) {
    const vsconfig::Config eff = vsconfig::effectiveFor(srv, r);
    /* ★ `adopt` (the save path, as it always did): this process's view becomes the file's. From the config WATCH only the
     *  live fields are taken — the config GET overlays this process's runtime values on its radio ("what it is ACTUALLY
     *  doing"), and a sample rate saved but not yet restarted into must keep reading as the one in use. */
    if (adopt) g_runtimeConfig = eff;
    else {
        auto& c = g_runtimeConfig;
        c.landingFreq = eff.landingFreq; c.landingDabChannel = eff.landingDabChannel; c.landingDabSid = eff.landingDabSid;
        c.landingDabService = eff.landingDabService; c.landingAdsb = eff.landingAdsb; c.adsbKeepRunning = eff.adsbKeepRunning;
        c.landingMap = eff.landingMap; c.landingModes = eff.landingModes; c.mapKeep = eff.mapKeep;
        c.bgMode = eff.bgMode; c.singleMode = eff.singleMode; c.fm = eff.fm;
        c.gainLimits = eff.gainLimits; c.ifBwLimits = eff.ifBwLimits; c.gainLock = eff.gainLock; c.gainLocks = eff.gainLocks;
        c.ifGrLimits = eff.ifGrLimits; c.gainSplits = eff.gainSplits; c.gainCurves = eff.gainCurves; c.rateLock = eff.rateLock;
        c.restGain = eff.restGain; c.rtlAgc = eff.rtlAgc; c.tunerBwAuto = eff.tunerBwAuto; c.agcLock = eff.agcLock;
        c.allowRanges = eff.allowRanges; c.blockRanges = eff.blockRanges; c.antennaMap = eff.antennaMap;
        c.antennaPortLocked = eff.antennaPortLocked;
        c.usrpClock = eff.usrpClock; c.usrpTime = eff.usrpTime; c.usrpDcOffset = eff.usrpDcOffset;
        c.usrpIqBalance = eff.usrpIqBalance; c.usrpRxBw = eff.usrpRxBw;
        c.dcRepair = eff.dcRepair;
        c.rx888Randomiser = eff.rx888Randomiser; c.rx888Dither = eff.rx888Dither; c.rx888Ppm = eff.rx888Ppm;
        c.rx888AgcTarget = eff.rx888AgcTarget;
        c.autoStepDown = eff.autoStepDown;
    }
    // ★★★ AND APPLY THE ONES THAT PROTECT THE RADIO, NOW. These were set ONCE, in
    //     main(), so saving them wrote the file and changed nothing until a
    //     restart — an owner set the RTL to return to 8.7 dB, came back a few
    //     times, and found it still sitting at 15.7 where the last listener left
    //     it (Stuart, 2026-08-13). The setting was saved correctly and was simply
    //     never told to anybody.
    // ★★ These three in particular CANNOT wait for a restart: they exist to stop a
    //    listener overloading the front end, and "next restart" on an unattended
    //    receiver can be weeks. A per-tab save deliberately does not bounce
    //    listeners, which makes applying live the only way they take effect at all.
    // ★ Everything NOT applied here still needs a restart — sample rate and ports cannot change under a running
    //   capture. live_settings.h is the list of what IS live; a save that changes anything else restarts.
    vibe::LocalSdrShim::setGainLimits(eff.gainLimits);
    // ★ The aerials, live (2026-10-09): the external switch, the per-band aerial list and the lock.
    applyAntennaSwitch(r.antennaSwitch);
    // ★ V12 the owner's per-port antenna names, live — every listener's selector re-reads hwinfo.
    vibe::LocalSdrShim::instance().setAntennaPortNames(r.antennaNames);
    // ★ b101 each port's coverage + preference + the auto toggle, live.
    vibe::LocalSdrShim::instance().setAntennaPorts(r.antennaPorts);
    // ★★ V12 background decoding, live — the tick picks it up within two seconds (validated above).
    // ★ --bg-decode / --dx-scan on the command line win over the file, as everywhere (command line > config.json).
    if (!g_bgFromCmdLine) { std::string be; vibe::LocalSdrShim::setBackgroundDecoding(r.bgDecode, be); g_bgLastApplied = r.bgDecode; }
    if (!g_dxFromCmdLine) { std::string de; vibe::LocalSdrShim::setDxScan(r.dxScan, de); g_dxLastApplied = r.dxScan; }   // ★★★ V12 DX scanner, live
    applyAircraftFeeds(srv, g_amFrontDoor.load());   // ★★ beta96 server-level feeds + flight trackers, live
    vibe::LocalSdrShim::setGalleryRadioLabel(r.label.empty() ? r.driver : r.label);
    vibe::LocalSdrShim::instance().setRspAntennaMap(eff.antennaMap);
    // ★ V12 the USRP's owner options, live: a new reference / correction / bandwidth with no restart.
    vibe::LocalSdrShim::instance().setUsrpOptions(eff.usrpClock, eff.usrpTime, eff.usrpDcOffset,
                                 eff.usrpIqBalance, eff.usrpRxBw);
    // ★ b101 "Hide DC spike", live: the next spectrum row is drawn with or without the tuner's DC line (display only).
    vibe::LocalSdrShim::setDcSpikeRepair(eff.dcRepair);
    // ★ V12 the RX888's switches, live: randomiser / dither (the GPIO word), ppm (the Si5351) — no restart.
    vibe::LocalSdrShim::instance().setRx888Options(eff.rx888Randomiser, eff.rx888Dither, eff.rx888Ppm,
                                       eff.rx888AgcTarget);
    vibe::LocalSdrShim::setUsbAutoStepDown(eff.autoStepDown);   // ★ b101 the owner's warn / step-down choice, live
    vibe::LocalSdrShim::instance().setAntennaLocked(eff.antennaPortLocked);
    // ★ In the same breath as the gain ceilings, for the same reason: both are
    //   the owner's per-band rules and a path that applies one without the
    //   other enforces half of what the setup screen shows.
    vibe::LocalSdrShim::setIfBwLimits(eff.ifBwLimits);
    // ★ The lock and its two companions ride with the ceilings — they are the same
    //   setting read a different way, so they must land in the same breath or a
    //   live save leaves the server enforcing half of what the page shows.
    vibe::LocalSdrShim::setGainLock(eff.gainLock);
    vibe::LocalSdrShim::setGainLocks(eff.gainLocks);
    vibe::LocalSdrShim::setIfGrFloors(eff.ifGrLimits);
    vibe::LocalSdrShim::setGainSplits(eff.gainSplits);
    vibe::LocalSdrShim::setGainCurves(eff.gainCurves);
    vibe::LocalSdrShim::setVibeServerRateLock(eff.rateLock);
    vibe::LocalSdrShim::setRestGain(eff.restGain);
    // ★ Both, together: the AGC raises the ceiling to the tuner's maximum, so it
    //   must be applied where the gain settings are, not somewhere that could run
    //   before the radio exists (which is exactly how it failed on Android).
    vibe::LocalSdrShim::instance().setVibeAgcRtl(eff.rtlAgc || eff.agcLock == 1);
    vibe::LocalSdrShim::instance().setTunerBwAuto(eff.tunerBwAuto);
    vibe::LocalSdrShim::setAgcLock(eff.agcLock == 1);
    vibe::LocalSdrShim::setVibeServerTuneLimits(
        eff.mode == vsconfig::Mode::LockedRange ? "" : eff.allowRanges,
        eff.mode == vsconfig::Mode::LockedRange ? "" : eff.blockRanges);
    // ★★ WHERE THE NEXT LISTENER STARTS — live, because it is read only at a new
    //    session, so there is nobody to disturb, and an owner who sets a DAB landing
    //    station should not have to restart to see it. (A save that blocks DAB has
    //    already had its landing cleared by the config reader — dropBlockedDabLanding.)
    vibe::LocalSdrShim::setVibeServerLanding(
        eff.landingFreq > 0 ? eff.landingFreq : eff.freq,
        eff.demodMode);
    vibe::LocalSdrShim::setVibeServerLandingExplicit(eff.landingFreq > 0);
    vibe::LocalSdrShim::setVibeServerLandingDab(eff.landingDabChannel,
                                          uint32_t(std::max(0, eff.landingDabSid)));
    vibe::LocalSdrShim::setVibeServerLandingAdsb(eff.landingAdsb, eff.adsbKeepRunning);
    vibe::LocalSdrShim::setVibeServerMap(eff.landingMap, eff.landingModes, eff.mapKeep);   // ★★★ beta96
    vibe::LocalSdrShim::setVibeServerBackground(eff.bgMode);   // ★★★ b96-bgsplit
    vibe::LocalSdrShim::setVibeServerSingle(eff.singleMode);
    // ★ The Broadcast FM defaults too — read at a NEW session, so nobody is disturbed (the shim
    //   applies them to the radio now only when nobody is listening).
    vibe::LocalSdrShim::setVibeServerFmDefaults("{" + vibefm::toJson(eff.fm) + "}");
    std::printf("VibeServer: gain limits/rest gain/AGC lock applied live "
                "(rest=%d, agcLock=%d)\n", eff.restGain,
                eff.agcLock);
    // ★★ b101 the aerial as listeners and /vibeserver.json see it (set once at start until now), and the session
    //    etiquette — plain setters, read at the next request.
    vibe::LocalSdrShim::instance().setLandingInfo(r.antenna, srv.landingMessage, srv.landingLinkUrl, srv.landingLinkLabel);
    vibe::LocalSdrShim::setOtherServers(srv.otherServers);   // ★★★ "Other servers I host"
    vibe::LocalSdrShim::instance().setAntennaIcon(r.antennaIcon);
    vibe::LocalSdrShim::instance().setAntennaBands(r.antennaRanges, r.antennaFilters);
    vibe::LocalSdrShim::instance().setSessionLimitSoft(r.sessionLimitSoft);
    vibe::LocalSdrShim::instance().setAskBeforeTuning(r.askBeforeTuning);
    vibe::LocalSdrShim::instance().setIdleKickMinutes(r.idleKickMin);
    // ★ Only on a CHANGE: a listener may be using the AGC set point or a mode right now, and an unrelated save must not
    //   put the owner's default back over them (start-up records what it applied — see setVibeServerBlockedModes there).
    if (eff.agcSet > -100 && eff.agcSet != g_agcSetApplied) { vibe::LocalSdrShim::instance().setIfAgcSetPoint(eff.agcSet); g_agcSetApplied = eff.agcSet; }
    vibe::LocalSdrShim::setVibeServerAgcSetLock(eff.agcSetLock);
    if (eff.blockedModes != g_blockedApplied) { vibe::LocalSdrShim::setVibeServerBlockedModes(eff.blockedModes); g_blockedApplied = eff.blockedModes; }
    g_radioLiveKey = vslive::radioLiveKey(r);
}

/** The radio this process is: by serial, or the PRIMARY radio on a one-process server (none on a front door). */
static const vsconfig::RadioConfig* liveRadioOf(const vsconfig::ServerConfig& c, bool frontDoor) {
    if (!g_myRadioSerial.empty()) {
        for (const auto& r : c.radios) if (r.serial == g_myRadioSerial) return &r;
        return nullptr;
    }
    if (frontDoor || c.radios.empty()) return nullptr;
    const int pi = vsconfig::primaryRadio(c);
    return pi >= 0 && pi < (int)c.radios.size() ? &c.radios[(size_t)pi] : nullptr;
}

/** The machine-level live settings every process holds a copy of: where the receiver is, its name on /location, the
 *  landing message and link, the AIR & SEA map's limits. */
static std::string serverLiveKey(const vsconfig::ServerConfig& c) {
    return c.name + "\x1f" + c.place + "\x1f" + c.country + "\x1f" + c.locator + "\x1f" + c.lat + "\x1f" + c.lon + "\x1f"
         + c.landingMessage + "\x1f" + c.landingLinkUrl + "\x1f" + c.landingLinkLabel + "\x1f" + c.otherServers + "\x1f"
         + std::to_string(c.mapViewers) + "/" + std::to_string(c.mapTimeMin) + "/" + std::to_string(c.galleryLiveViewers) + "\x1f"
         + (c.heatShed ? "h" : "-") + std::to_string(c.heatShedC);   // ★ b101 the owner's heat rule
}
/** ★★★ b101 THE OWNER'S HEAT RULE (Setup › CPU) into this process's vibe_thermal atomics — at start and on every live
 *  change; the health tick reads them, so the next tick (≤ 2 s) acts on it. Said once when it changes. */
static void applyHeatRule(const vsconfig::ServerConfig& c) {
    const int at = vibethermal::clampRuleC(c.heatShedC);
    const bool was = vibethermal::ruleOn().exchange(c.heatShed);
    const int wasAt = vibethermal::ruleAtC().exchange(at);
    if (was != c.heatShed || wasAt != at)
        std::printf("VibeServer: Reduce Decoder Load when system gets warm \xe2\x80\x94 %s\n",
                    c.heatShed ? ("on, at " + std::to_string(at) + " \xc2\xb0" "C (back below " + std::to_string(at - 5) + " \xc2\xb0" "C)").c_str() : "off");
}
static void applyServerLive(const vsconfig::ServerConfig& c, const vsconfig::RadioConfig* mine) {
    // ★ The location — the same steps as the handheld's live location (g_hhLocReload in the main loop).
    g_serverConfig.name = c.name; g_runtimeConfig.name = c.name;
    g_serverConfig.place = c.place; g_runtimeConfig.place = c.place;
    g_serverConfig.country = c.country; g_runtimeConfig.country = c.country;
    g_serverConfig.locator = c.locator; g_serverConfig.lat = c.lat; g_serverConfig.lon = c.lon;
    g_runtimeConfig.locator = c.locator; g_runtimeConfig.lat = c.lat; g_runtimeConfig.lon = c.lon;
    g_locOpts.rxName = c.name; g_locOpts.rxPlace = c.place; g_locOpts.rxIso = c.country;
    g_locOpts.rxGrid = c.locator; g_locOpts.rxLat = c.lat; g_locOpts.rxLon = c.lon;
    { bool ch; const auto mv = vsmoveloc::current(ch); publishLocation(g_locOpts, mv.valid ? &mv : nullptr); }   // ★ moving wins, as in the main loop
    double la = 0, lo = 0; bool have = false;
    try { if (!c.lat.empty() && !c.lon.empty()) { la = std::stod(c.lat); lo = std::stod(c.lon); have = true; } } catch (...) {}
    if (!have && !c.locator.empty()) have = vssolar::gridToLatLon(c.locator, la, lo);
    vibe::LocalSdrShim::setReceiverCountry(c.country);
    if (have) {
        vibe::LocalSdrShim::setReceiverPosition(la, lo);
        vibebands::defaultRegion() = vibebands::ituRegion(la, lo, true);
        vibe::LocalSdrShim::setBandRegion(vibebands::defaultRegion(), true);
    }
    // ★ The landing message belongs to the machine; the aerial beside it to this radio (none on a front door).
    vibe::LocalSdrShim::instance().setLandingInfo(mine ? mine->antenna : std::string(), c.landingMessage, c.landingLinkUrl, c.landingLinkLabel);
    vibe::LocalSdrShim::setOtherServers(c.otherServers);
    vibe::LocalSdrShim::setAirSeaViewers(c.mapViewers, c.mapTimeMin);
    vibe::LocalSdrShim::setGalleryLiveViewers(c.galleryLiveViewers);   // ★★ b101 LIVE NOW's limit
    g_serverConfig.heatShed = c.heatShed; g_serverConfig.heatShedC = c.heatShedC;
    applyHeatRule(c);
    g_serverLiveKey = serverLiveKey(c);
}

/** What the directory is told: the listing's own settings AND what /vibeserver/radios publishes per radio (the aerial,
 *  the name, a PIN) — a change to any of it re-publishes at once, on the SAME address. */
static std::string listingKey(const vsconfig::ServerConfig& c) {
    std::string k = std::string(c.configured ? "c" : "-") + (c.dirList ? "l" : "-") + (c.locFollow ? "f" : "-") + "|" + c.dirName
                  + "|" + c.name + "|" + c.locator + "|" + c.dirPublicUrl + (c.dirAlias ? "|a|" : "|-|") + std::to_string(c.dirShareSec)
                  + "|" + c.landingMessage;
    for (const auto& r : c.radios)
        k += "|" + r.serial + "\x1f" + r.label + "\x1f" + r.antenna + "\x1f" + r.antennaIcon + "\x1f" + r.antennaRanges + "\x1f"
           + r.antennaFilters + (r.enabled ? "e" : "-") + (r.configured ? "c" : "-") + (r.pin.empty() ? "-" : "p");
    return k;
}
#if defined(__APPLE__)
#include <sys/resource.h>   // ★★★ 103-2 setpriority(PRIO_DARWIN_PROCESS) below
#endif
int main(int argc, char** argv) {
#if defined(__APPLE__)
    /* ★★★ 103-2 (Stuart 12-07, the M1 Air at 2.0 GHz — the efficiency cores' ceiling): launched by a menu-bar app macOS
     *  took for idle, the engine could inherit the DARWIN BACKGROUND state (efficiency cores, throttled I/O and timers).
     *  A receiver is never background work: clear it for this process. The app also declares latency-critical work. */
    (void)setpriority(PRIO_DARWIN_PROCESS, 0, 0);
#endif
    /* ★★★ LINE-BUFFER STDOUT, ALWAYS — THE FIRST THING main DOES. Under systemd (and the docker runner, vsd-unit) stdout
     *  is a PIPE, so libc block-buffers it — and every status message this server prints sat in a 4 KB buffer until the
     *  process EXITED. `journalctl -u vibeserver` showed nothing while it ran, then dumped the whole boot's worth of
     *  messages at shutdown, timestamped with the moment it died.
     *  ★★ That is not a cosmetic problem: it makes the log useless for the one job it has. I lost time to it reading "no
     *  country data yet — downloading" and "country data ready" as the CURRENT boot re-downloading 50 MB, when both lines
     *  were half an hour old and belonged to the previous process. A log that lies about WHEN is worse than no log.
     *  ★ b101 (2026-12-02): moved here from below the handheld supervisor's early return (its stdout was block-buffered),
     *  and Windows' own call below no longer overridden — MSVC's _IOLBF is FULL buffering, so a later _IOLBF undid its
     *  _IONBF. Cost: one write() a line; the server logs a few lines a second at most. stderr is unbuffered already.
     *  (The docker log's own ~7 s lag was mawk in vsd_tee reading its pipe in 4 KB blocks — docker/vsd-lib.sh.) */
#ifdef _WIN32
    std::setvbuf(stdout, nullptr, _IONBF, 0);
#else
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
#endif
    g_argv = argv;
    /* ★ TEST-ONLY (scripts/test-server-quick-stop.mjs, docs/v12/SHUTDOWN-HANG.md): an object whose destructor never
     *   returns, made first so it is destroyed LAST at exit — the shape of a library's finaliser that blocks (UHD's libusb
     *   session joining its "libusb_event" thread, SDRplay's API taking its system-wide lock). The process must still
     *   end promptly after its orderly stop: nothing after "local SDR stopped" may depend on a static destructor. */
    if (const char* e = std::getenv("VIBE_TEST_EXIT_WEDGE"); e && *e == '1') {
        struct ExitWedge { ~ExitWedge() { for (;;) std::this_thread::sleep_for(std::chrono::seconds(60)); } };
        static ExitWedge wedge;
        (void)wedge;
    }
#ifdef _WIN32
    /* ★★ WINDOWS, BEFORE ANYTHING ELSE: Winsock up (no socket works without it), and the console told the
     *    log is UTF-8 — every line carries an em dash or a ★, which the default OEM code page prints as
     *    mojibake. The executable's manifest (windows/vibeserver.manifest) makes the process's own code page
     *    UTF-8 too, so argv, getenv and every fopen() path are UTF-8 exactly as on Linux and macOS. */
    vibe_win_startup();
    ::SetConsoleOutputCP(CP_UTF8);   // ★ stdout is unbuffered (the first line of main): a log, not a report
    /* ★★★ THE ELEVATED HELPER AND THE KEEPER ARE THIS SAME .EXE, AND THEY ARE NOT A SERVER (2026-10-26).
     *  --winusb-bind / --winusb-giveback / --autostart-set: the copy Windows started after its ONE permission prompt —
     *  it does that one job (win_dongles.cpp: helperMain), reports over the asking server's pipe, and exits. Nothing
     *  else on its command line is accepted. --autostart boot|signin: the keeper the boot task or the sign-in entry
     *  runs, which keeps `vibeserver --serve` running (win_autostart.cpp). */
    if (vibewin::isHelperInvocation(argc, argv)) return vibewin::helperMain(argc, argv);
    if (argc >= 2 && !std::strcmp(argv[1], "--autostart")) return vibewin::keeperMain(argc, argv);
    /* ★★★ THE USB PATH, BEFORE ANY RADIO LIBRARY MAKES A libusb CONTEXT (windows/win_usb.h): a dongle already
     *     on WinUSB/libusbK/libusb0 is used as it is; otherwise, with UsbDk installed, it is BORROWED for this
     *     process's life and handed back on exit. One line per radio says which, in the owner's words. */
    {
        bool help = false;
        for (int i = 1; i < argc; ++i) if (!std::strcmp(argv[i], "-h") || !std::strcmp(argv[i], "--help")) help = true;
        if (!help) vibewin::applyUsbBackend();
    }
#endif
    /* ★★ FIRST, so nothing can die unrecorded (2026-10-06): the Pi 2 segfaulted four times in DAB in
     *  one day and left only "status=11/SEGV" — no core could be written. See crash_report.h. */
#ifdef VIBESERVER_VERSION_STR
    vibecrash::install(VIBESERVER_VERSION_STR);
#else
    vibecrash::install("dev");
#endif
    /* ★★ b101 THE LOG RING (vibe_log_ring.h): stderr teed into memory for Setup's "Download log" — journald / docker
     *  logs still get every byte. Right after the crash handler, which is then pointed at the REAL stderr. */
    if (const char* e = std::getenv("VIBE_LOG_RING"); !(e && *e == '0') && vibelogring::install())
        vibecrash::outFd() = vibelogring::origFd();
    /* ★ Denormals flushed on the main thread too, straight after the crash handler: Linux copies MXCSR/FPCR
     *  into every thread created after this, so a radio library's own thread (libairspy's consumer, the RSP
     *  callbacks) gets it without calling anything. The DSP threads also set it themselves (vibe_thread.h).
     *  Why: vibedsp/vibe_denormals.h. */
    vibe::vibeFlushDenormals();
    /* ★★★ V12 R36S: THE HANDHELD SUPERVISOR is a different program in the same binary (handheld.cpp) — it owns the
     *  port, watches the USB bus and starts this same binary as `--handheld-radio` for whatever is plugged in. Decided
     *  before anything else reads a config or touches a radio. */
    if (handheld::wanted(argc, argv)) return handheld::runSupervisor(argc, argv);
    for (int i = 1; i < argc; i++) if (std::string(argv[i]) == "--handheld-radio") g_handheldChild = true;
    /* ★ The receiver's thread split (VIBE_DSP_THREADS / VIBE_DAB_SPLIT) was set here for 32-bit ARM and small
     *  aarch64. Since 2026-10-16 it is the default on every multi-core server, set in the shared code —
     *  g_vsSplitDefault in local_sdr_shim.cpp — so the Mac, the Android app and Lite run the same layout. */
    // ★ Handled before everything else: it never starts a server, and it must work on a machine
    //   whose config is broken or absent — renaming a dongle is often what you do BEFORE setup.
    // ★★ WHAT THE SERVER ACTUALLY SEES, in the order --radio numbers them. Needed the moment
    //    there is more than one radio: the setup screen, the config file and --radio must all
    //    agree about which one is "the second radio", and until now nothing could show you.
    // ★ IDENTITY COMES FROM THREE DIFFERENT PLACES, which is why this prints it rather than
    //   assuming. RTL dongles carry a USB serial (and ship with duplicates — see
    //   --set-rtl-serial); the Airspy HF+ carries one too; but an SDRplay RSP presents NO USB
    //   serial at all and is identified by a serial its own API hands out.
    for (int i = 1; i < argc; i++) {
        // ★★ THE SUPERVISOR ASKS US, rather than parsing JSON in shell. Which radio is primary and
        //    which port each takes are rules with real subtleties (a disabled radio must not move
        //    an earlier one's port), and a second implementation of them in bash would drift from
        //    this one the first time either changed. One serial per line; the primary is NOT
        //    listed, because it is vibeserver.service and starting it twice would fight for a USB
        //    device with itself.
        if (std::string(argv[i]) == "--list-secondary-radios") {
            const char* e = getenv("VIBESERVER_CONFIG");
            const std::string path = (e && *e) ? e : vsconfig::defaultPath();
            vsconfig::ServerConfig srv; std::string err;
            if (!vsconfig::loadServer(path, srv, err)) return 0;   // nothing configured yet
            // ★★ IN FULL MODE THERE IS NO PRIMARY — the front door holds the public port and owns
            //    no radio, so EVERY radio needs its own process. In Simple mode the one radio is
            //    served by the main service itself, so there is nothing for the supervisor to do.
            const int primary = vsconfig::needsFrontDoor(srv) ? -1 : vsconfig::primaryRadio(srv);
            for (size_t k = 0; k < srv.radios.size(); k++) {
                const auto& r = srv.radios[k];
                if ((int)k == primary) continue;
                if (!r.enabled || !r.configured) continue;
                if (r.serial.empty()) continue;   // ★ cannot name a unit after nothing
                std::printf("%s\n", r.serial.c_str());
            }
            return 0;
        }
        if (std::string(argv[i]) == "--list-radios") {
            const auto rs = vibe::detectRadios();
            if (rs.empty()) { std::printf("No radios found.\n"); return 1; }
            std::printf("\n  #  driver    radio\n");
            for (const auto& r : rs)
                std::printf("  %d  %-9s %s%s%s\n", r.index, r.driver.c_str(), r.name.c_str(),
                            r.serial.empty() ? "" : "  (serial ",
                            r.serial.empty() ? "" : (r.serial + ")").c_str());
            if (vibe::serialsCollide(rs))
                std::printf("\n  ! Two radios report the same serial, so they cannot be told apart.\n"
                            "    Give one a new one:  vibeserver --set-rtl-serial <#> <serial>\n");
            std::printf("\n  Pick one with:  vibeserver --radio <#>\n\n");
            return 0;
        }
        if (std::string(argv[i]) == "--set-rtl-serial") {
            if (i + 2 >= argc) {
                std::fprintf(stderr, "usage: vibeserver --set-rtl-serial <dongle-number> <new-serial>\n");
                return 1;
            }
            return setRtlSerial(std::atoi(argv[i + 1]), argv[i + 2]);
        }
    }

    // ★★★ stdout is line-buffered by the first line of main (see there).

    // ★★★ NO ARGUMENTS AND A TERMINAL ⇒ A HUMAN TYPED `vibeserver`, so show the settings screen.
    // That is the one thing a command-line-shy person will try, and answering it with a wall of
    // flags tells them they are in the wrong place (Stuart, 2026-07-31).
    // ★★ SAFE FOR THE SERVICE: systemd runs us with NO TTY, so an empty VIBESERVER_ARGS still
    // starts the daemon. The TTY test is what separates the two, not the argument count alone.
#ifdef VIBE_HAVE_TUI
    if (argc == 1 && isatty(STDIN_FILENO) && isatty(STDOUT_FILENO)) {
        extern int vibeserverTui();
        return vibeserverTui();
    }
#endif
    // ── STORED CONFIG FIRST, COMMAND LINE SECOND ────────────────────────────────────────────
    // ★★ The file supplies defaults; every flag overrides one. See vibeserver_config.h for why
    //    the storage moved from a flag string to JSON: a browser page has to round-trip these.
    // ★ A missing file is the NORMAL state of a fresh install — it means "not set up yet", not an
    //   error. A malformed one is reported and IGNORED: a receiver must never stay offline
    //   because one value is wrong.
    Opts o;
    vsconfig::Config cfg;
    bool hadConfigFile = false;
    {
        const char* p = getenv("VIBESERVER_CONFIG");
        g_configPath = p && *p ? p : vsconfig::defaultPath();
        std::string err;
        // ★★★ READ THE MACHINE, THEN TAKE THIS PROCESS'S RADIO OUT OF IT.
        //
        //     loadServer() understands BOTH file shapes: today's single-radio file becomes a
        //     one-radio machine (enabled and configured, so a working receiver is not taken off
        //     the air by gaining gates it never had), and the new shape is read as written.
        //
        // ★★ WHICH RADIO IS THIS PROCESS? `--radio` decides when given — that is how the
        //    supervisor starts one process per radio. Otherwise take the first that is both
        //    ENABLED and CONFIGURED, which for every existing install is the only one there is.
        // ★★★ WHICH RADIO ARE WE? ASK ARGV FIRST. The config is deliberately read BEFORE the flags
        //     (file supplies defaults, flags override) — but choosing which radio's settings to
        //     take out of the file is not a default, it decides which file entry we are. Without
        //     this pre-scan every process fell back to "the first ready radio" and therefore to
        //     the PRIMARY's port, so radios two and three both tried to bind 48040 and died with
        //     "port already in use" (measured 2026-08-08).
        /* ★★★ BOTH SPELLINGS, BECAUSE THIS IS THE SECOND PLACE THAT PARSES THEM. The real parser
         *     is hundreds of lines below; this pre-scan exists only to answer "which radio am I?"
         *     before the config is read. Adding --radio-serial to the parser and not to THIS made
         *     every instance fall back to "the first ready radio" — so vibeserver@240513CA60 and
         *     vibeserver@DD52B980BE4946DA both decided they were 00000003, and the second and
         *     third radios died in a restart loop claiming a lock that was not theirs. Shipped in
         *     4.1.21 and caught on the Pi within ten minutes (2026-08-26).
         *  ★★ The note directly above records the SAME class of failure from 2026-08-08, and the
         *     file says it elsewhere in as many words: NAME EVERY SOURCE. Two readers of one
         *     argument is two chances to disagree, and the one that is not updated fails silently
         *     by falling back to something plausible. */
        std::string wantSerial;
        bool wantBySerialFlag = false;   // ★ --radio-serial: the front door's own flag, always a serial, never a position
        for (int k = 1; k + 1 < argc; k++) {
            const std::string a = argv[k];
            if (a == "--radio" || a == "--radio-serial") {
                wantSerial = vibe::configSerial(argv[k + 1]);   // ★ the config form, as --radio-serial's parse reads it
                wantBySerialFlag = a == "--radio-serial";
                break;
            }
        }

        vsconfig::ServerConfig srv;
        /* ★★★ A CONFIG THAT CANNOT BE READ MUST NOT LOCK THE OWNER OUT (2026-10-10, the pocket box).
         *  First the file; if it is missing, empty or unreadable, the last good copy saveServer kept
         *  (config.json.bak) — and that copy is written back as the config so the next start is normal.
         *  ★★ ON THE POCKET IMAGE, IF NEITHER CAN BE READ, START AS A NEW BOX: Full mode, no radio, no
         *     password — so the setup page offers "Choose an admin password" again and the phone can
         *     recover it. A box with no screen and no terminal that refuses to start is a brick. Every
         *     other install keeps today's behaviour (ignore the file, run from the command line). */
        bool usedBackup = false;
        bool haveCfg = vsconfig::loadServerOrBackup(g_configPath, srv, err, usedBackup);
        if (haveCfg && usedBackup) {
            std::fprintf(stderr, "VibeServer: %s could not be read — restored the last good copy (%s.bak)\n",
                         g_configPath.c_str(), g_configPath.c_str());
            std::string werr;
            vsconfig::saveServer(g_configPath, srv, werr);
        }
        /* ★★★ WINDOWS STARTS AS A NEW SERVER TOO (2026-10-26) — `vibeserver --serve` (or no arguments) with no
         *  settings yet: Full mode, a front door, the setup page. Without this a PC whose only dongle is still a TV
         *  stick stopped with "no SDR found" — and the setup page is exactly where the stick is offered a switch. A run
         *  that names a radio (`--device 0 …`) keeps its old meaning: that radio, directly. */
        bool winFresh = false;
#ifdef _WIN32
        {
            bool serveOnly = true;
            for (int k = 1; k < argc; k++) {
                const std::string a = argv[k];
                if (a == "--serve") continue;
                if (a == "--admin-pass" && k + 1 < argc) { k++; continue; }
                serveOnly = false;
            }
            winFresh = serveOnly;
        }
#endif
        if (!haveCfg && (vibepocket::enabled() || winFresh) && wantSerial.empty()) {
            struct stat cst{};
            const bool existed = ::stat(g_configPath.c_str(), &cst) == 0;
            srv = vsconfig::ServerConfig{};
            srv.fullMode = true;
            srv.sharing  = vsconfig::Sharing::Public;
            srv.configured = false;
            std::string werr;
            if (vsconfig::saveServer(g_configPath, srv, werr)) {
                haveCfg = true; err.clear();
                if (winFresh && !vibepocket::enabled())
                    std::fprintf(stderr, "VibeServer: no settings yet (%s) — starting as a new server; set it up at "
                                         "http://localhost:%d/setup\n", g_configPath.c_str(), srv.port ? srv.port : 48000);
                else
                std::fprintf(stderr, "VibeServer: pocket — %s; starting as a NEW box so it can be set up "
                                     "again from a phone\n",
                             existed ? "the settings could not be read (nor their backup)" : "no settings yet");
            }
        }
        if (haveCfg) {
            // ★★★ AND A HEADLESS SERVER IS A SERVER FOR OTHER PEOPLE. `sharing` decides whether
            //     the admin page offers the tools for managing strangers — who is connected and
            //     from where, the ban list, the connection history. It defaulted to Local, which
            //     is the right default for a Mac or a phone on someone's own network and is
            //     nonsense here: nobody installs a headless receiver package for an audience of
            //     themselves, and Linux has no simple/local product at all (Stuart, 2026-08-08:
            //     "it shouldnt be in local sharing mode there isnt even an option for that in
            //     Linux"). The result was a public receiver whose admin page hid the IP addresses,
            //     the bans and the history — precisely the panels it exists to need.
            // ★ Recorded in the FILE for the same reason as fullMode above: forcing it in memory
            //   alone leaves two readers with two answers.
            const bool wantPublic = srv.sharing != vsconfig::Sharing::Public;
            if (!srv.fullMode || wantPublic) {
                srv.fullMode = true;
                srv.sharing  = vsconfig::Sharing::Public;
                std::string werr;
                if (!vsconfig::saveServer(g_configPath, srv, werr))
                    std::fprintf(stderr, "VibeServer: could not record full mode — %s\n",
                                 werr.c_str());
            }

            const vsconfig::RadioConfig* mine = nullptr;
            if (!wantSerial.empty()) {
                for (const auto& r : srv.radios) if (r.serial == wantSerial) { mine = &r; break; }
            }
            /* ★★★ A RADIO'S OWN PROCESS NEVER BORROWS ANOTHER RADIO'S SETTINGS (2026-11-04, a tester's IC-7300 on a Pi 4).
             *     `--radio-serial X` with no X in the config used to fall through to "the first ready radio" — his RSP —
             *     take ITS port and serial, then exit on the RSP's lock: "radio 0000000001 is already being served",
             *     a line about the wrong radio while the front door logged "handoff … failed" for the right one. Caught
             *     mid-edit (the setup page saving while the launcher started the unit) it is a non-event; either way the
             *     answer is a plain sentence naming THIS serial, not an impersonation. The fallback stays for a person
             *     running `vibeserver` by hand with no radio named, and for `--radio <index>`. */
            /* ★★ V12 beta96 FEEDS ARE NOT RADIOS: a b96-adsbfeed "Beast feed radio" (serial beast-N) that the config migration
             *  turned into a server-level feed — a systemd vibeserver@beast-1 left enabled, say — has nothing to be. It says so
             *  and leaves with 0: a decision, not a crash for systemd to restart. */
            if (!mine && wantBySerialFlag && wantSerial.rfind("beast-", 0) == 0) {
                std::printf("VibeServer: %s was an ADS-B feed radio; it is now a server-level aircraft feed (Setup \xe2\x86\x92 "
                            "Server \xe2\x86\x92 Aircraft feeds) \xe2\x80\x94 nothing to start\n", wantSerial.c_str());
                std::fflush(stdout);
                std::_Exit(0);
            }
            if (!mine && wantBySerialFlag) {
                std::fprintf(stderr, "VibeServer: radio %s is not in %s (or is being changed there) — not starting it. "
                                     "Its settings come from the setup page.\n", wantSerial.c_str(), g_configPath.c_str());
                std::fflush(stderr);
                std::_Exit(1);
            }
            if (!mine) {
                for (const auto& r : srv.radios) if (r.enabled && r.configured) { mine = &r; break; }
            }
            // ★ A machine with radios but none ready still runs: it serves the setup page, which
            //   is exactly where the owner goes to make one ready. Refusing to start would leave
            //   them with no way in.
            if (mine) {
                cfg = vsconfig::effectiveFor(srv, *mine);
                applyConfig(cfg, o);
                // ★★ THE PORT COMES FROM THE MACHINE, not from this radio in isolation: which port
                //    a radio answers on depends on whether it is the primary, and that is a
                //    property of the whole list. Computed here rather than stored, so it cannot
                //    drift from what the supervisor and the landing page believe.
                const size_t idx = (size_t)(mine - &srv.radios[0]);
                if (!o.portGiven) o.port = vsconfig::portForRadio(srv, idx);
                g_isPrimaryRadio = ((int)idx == vsconfig::primaryRadio(srv));
                g_myRadioSerial = mine->serial;
            } else {
                // ★★★ THE ADMIN PASSWORD BELONGS TO THE MACHINE, NOT TO A RADIO — and every
                //     machine-wide setting used to be applied INSIDE the `if (mine)` above, so a
                //     server with no ready radio started with no admin password, no PIN, no name
                //     and no trusted proxies.
                //
                //     That is exactly the state the TUI wizard leaves behind: it writes the
                //     password, sets `configured = false` because "the BROWSER finishes setup",
                //     and sends the owner to the setup page. The setup page then refused the
                //     password they had just chosen, because this process had never been told it.
                //     **The one path into a fresh install was the one path that could not
                //     authenticate.** (Found on a from-scratch Pi, 2026-08-08.)
                //
                // ★★ It could only ever happen on a genuinely fresh install. Every developer box
                //    and every upgrade already has a configured radio, so `mine` is non-null and
                //    the settings arrive by the other branch. Same class as the missing
                //    `vibeserver` account — see fresh_install_gates.
                //
                // ★ A default radio, so the machine-wide fields flow through the SAME
                //   effectiveFor/applyConfig path as always rather than a second hand-copied list
                //   that would drift from it. The port is restored: `effectiveFor` takes it from
                //   the radio, and a radio we do not have has none — the front door binds
                //   `g_serverConfig.port` regardless, but leaving a 0 here is a trap for later.
                const int keepPort = o.port;
                applyConfig(vsconfig::effectiveFor(srv, vsconfig::RadioConfig{}), o);
                o.port = keepPort;
                /* ★★★ A POCKET BOX IS "SET UP" WHEN ITS OWNER SAYS SO, RADIO OR NOT (2026-10-10).
                 *  effectiveFor() ANDs the machine's flag with the RADIO's, and the stand-in radio
                 *  above is never configured — so a pocket box finished from the phone before its
                 *  dongle was plugged in stayed "not set up" for ever: no <name>.local advert (the
                 *  ONE way its owner finds it again on the home Wi-Fi), the setup page as its front
                 *  page, and the page's "back up" wait never ending. The radio is added later from
                 *  the same page (sdr-change), which is the whole point of a box with no terminal.
                 *  ★ Pocket image only: elsewhere a zero-radio machine keeps today's behaviour. */
                if (vibepocket::enabled()) cfg.configured = srv.configured;
            }
            // ★★★ Set up, but no radio ready: visitors get "no radio available" + SERVER ADMIN, never the sign-in
            //     (Stuart 12-05 — Danny's one-radio Pi 400 showed strangers the admin password box).
            if (wantSerial.empty()) vibe::LocalSdrShim::setServerSetUp(srv.configured);
            // ★★★ A HEADLESS SERVER IS ALWAYS FULL. Simple mode is a GUI idea — plug a radio into
            //     a Mac or a phone, press start, share it on the network — and this build has no
            //     GUI to offer it in (Stuart, 2026-08-08: "only MacOS and Android with proper
            //     GUI's get the simple mode ... headless pi will always follow the full mode").
            // ★ So the front door is unconditional here: 48000 lists the radios and serves setup
            //   and admin, every radio sits behind it, and there is no "primary" special case to
            //   reason about anywhere. One shape, whether the machine has one radio or four.
            // ★★★ AND WRITE IT DOWN, not just believe it. Forcing this in memory alone left two
            //     readers with two answers: the daemon started a front door because it thought the
            //     machine was Full, while `--list-secondary-radios` read the FILE, saw Simple,
            //     treated the first radio as "primary" and refused to start it — so the RSP never
            //     came up and nothing said why (2026-08-08).
            // ★ Every other reader — the supervisor, the router, portForRadio — takes it from the
            //   file, so the file is where the truth has to live.
            /* ★★★ "START THE TUNNEL AGAIN AFTER A REBOOT" — EVERY SERVER THIS PAGE CONFIGURES (Stuart, 2026-10-16).
             *  It was the Portable's alone ("Resume the tunnel after a restart", dirResume, under a second
             *  "Enable the tunnel" switch that did the same job as "List this server publicly"). Now it sits
             *  under that one switch on every server: OFF by default on a Portable — it powers on Personal,
             *  its tunnel stopped (~30 MB of cloudflared back on a 512 MB board) and nothing listed — and ON
             *  by default everywhere else, which is what those servers always did.
             *  ★★ ONE RULE, TWO READERS: a never-chosen value (-1) is settled HERE and written to the file,
             *     so the page shows exactly what the server will do. On a Portable the old dirResume carries
             *     over (an owner who ticked it keeps it).
             *  ★★ ON A NEW BOOT, NOT A NEW PROCESS. Every settings save restarts this service; keying on
             *     process start would un-share the box each time the owner saved anything. bootId() changes
             *     only when the machine itself restarts.
             *  ★ Even when on, a Portable's tunnel waits for real internet (vibedir::setInternet, fed by the
             *    pocket service). Front door only (the radios read the file after us). */
            if (wantSerial.empty()) {
                const bool pocket = vibepocket::enabled();
                if (srv.tunnelResume < 0) {
                    srv.tunnelResume = pocket ? (srv.dirResume ? 1 : 0) : 1;
                    std::string werr;
                    if (!vsconfig::saveServer(g_configPath, srv, werr))
                        std::fprintf(stderr, "VibeServer: could not record the tunnel's after-reboot default (%s)\n", werr.c_str());
                }
                // ★ The Portable keeps the mark where it always was, so an update does not read as a new boot.
                const std::string mark = pocket ? vibepocket::paths().portFile + ".boot" : g_configPath + ".boot";
                const std::string boot = bootId();
                std::string seen;
                if (FILE* mf = std::fopen(mark.c_str(), "r")) {
                    char b[64] = {0};
                    if (std::fgets(b, sizeof b, mf)) seen = b;
                    std::fclose(mf);
                }
                while (!seen.empty() && (seen.back() == '\n' || seen.back() == '\r')) seen.pop_back();
                // ★ No mark yet = the first start of a build that keeps one: not a reboot we can vouch for.
                if (srv.dirList && srv.tunnelResume == 0 && !boot.empty() && !seen.empty() && boot != seen) {
                    srv.dirList = false;
                    std::string werr;
                    if (vsconfig::saveServer(g_configPath, srv, werr))
                        std::printf("VibeServer: restarted — not listed, tunnel stopped (\"Start the tunnel again after a "
                                    "reboot\" is off; list it again from the setup page)\n");
                    else
                        std::fprintf(stderr, "VibeServer: could not record the listing as off (%s)\n", werr.c_str());
                }
                // ★ Remember this boot, so a restart within it keeps whatever the owner chose.
                if (!boot.empty()) {
                    std::string perr;
                    vibepocket::writePrivate(mark, boot + "\n", perr);
                }
            }
            g_serverConfig = srv;
            hadConfigFile = true;
        } else if (!err.empty()) {
            std::fprintf(stderr, "VibeServer: ignoring %s — %s\n", g_configPath.c_str(), err.c_str());
        }
    }
    if (!parse(argc, argv, o)) return 0;
#ifdef _WIN32
    /* ★★ WINDOWS: THE ADMIN PASSWORD GIVEN AT THE FIRST RUN BELONGS IN THE SETTINGS. `vibeserver --serve --admin-pass …`
     *  is how a Windows server is set up today (no TUI), and "Start when Windows starts" runs `--serve` with NO
     *  arguments — so a password that lived only on that first command line would leave the boot-started server with
     *  none. Written once, only when the file has none; a password already set is never replaced from here. */
    if (!o.radioGiven && hadConfigFile && !o.adminPass.empty() && g_serverConfig.adminPass.empty()) {
        vsconfig::ServerConfig next; std::string werr;
        if (!vsconfig::loadServer(g_configPath, next, werr)) next = g_serverConfig;
        if (next.adminPass.empty()) {
            next.adminPass = o.adminPass;
            if (vsconfig::saveServer(g_configPath, next, werr)) {
                g_serverConfig = next;
                std::printf("VibeServer: admin password stored in %s (it was given on the command line)\n", g_configPath.c_str());
            }
        }
    }
#endif
    // What the server is ACTUALLY running, flags included — this is what the setup page reads.
    g_runtimeConfig = cfg;
    configFromOpts(o, g_runtimeConfig);

    // ★★★ AN EXISTING INSTALL MUST NOT BE DEMOTED TO "NOT SET UP" BY AN UPGRADE.
    // Every VibeServer deployed before config.json existed is configured through VIBESERVER_ARGS
    // and has no config file — so on first run of a new build, `configured` would be false and
    // GET / would answer the SETUP PAGE instead of the receiver. That is not a cosmetic
    // regression: a working public receiver would start asking every visitor for an admin
    // password. It happened to the live Pi demo the moment this shipped (2026-08-05).
    // ★★ So: no config file, but the command line supplied REAL settings ⇒ this is an existing
    //    deployment and it is already configured. A genuinely fresh install has an EMPTY
    //    VIBESERVER_ARGS (that is what the package ships), so it still gets the setup page.
    // ★ Deliberately generous about what counts. Being wrong in this direction leaves an owner
    //   configuring by hand as they always have; being wrong the other way takes a working
    //   receiver off the air.
    if (!hadConfigFile) {
        g_runtimeConfig.configured =
            !o.adminPass.empty() || !o.pin.empty() || !o.rxName.empty() ||
            o.lockFreq > 0 || o.users > 1 || o.sessionLimitMin > 0 || o.lockRate > 0;
        if (g_runtimeConfig.configured)
            std::fprintf(stderr, "VibeServer: no %s yet — running from the command line as before. "
                                 "Settings you save in the browser will create it.\n",
                         g_configPath.c_str());
    }

    std::signal(SIGINT,  onSignal);
    std::signal(SIGTERM, onSignal);
#ifdef _WIN32
    // ★★ Windows: Ctrl-C is SIGINT (the CRT maps it); CTRL_BREAK — what the front door sends a radio to
    //    stop it — is SIGBREAK. Closing the console window, logging off and shutting down arrive only
    //    through a console control handler; the stop is the same, and Windows waits for the handler to
    //    return (5 s for a close) before ending the process, so it sleeps while main() unwinds.
    // ★ No SIGPIPE: a send to a vanished client is an error return on Windows, never a signal.
    std::signal(SIGBREAK, onSignal);
    ::SetConsoleCtrlHandler([](DWORD ev) -> BOOL {
        if (ev == CTRL_CLOSE_EVENT || ev == CTRL_LOGOFF_EVENT || ev == CTRL_SHUTDOWN_EVENT) {
            onSignal(SIGTERM);
            ::Sleep(4500);
            return TRUE;
        }
        return FALSE;   // ★ Ctrl-C / Ctrl-Break: the CRT's handler raises SIGINT / SIGBREAK
    }, TRUE);
#else
    // A client vanishing mid-write must not kill the daemon.
    std::signal(SIGPIPE, SIG_IGN);
#endif

    using vibe::LocalSdrShim;

    // ── Server-side policy, ALL of it before start() (the shim reads these once). ────────────
    // This is the whole point of the harness: these are the levers the operator gets, and the
    // ones Jr has been asking the server to honour with nothing on the other end.
    // ★ The handheld's radio answers 127.0.0.1 only — the supervisor hands it every connection (handheld.cpp).
    LocalSdrShim::setServeOnLan(!g_handheldChild);   // bind 0.0.0.0, not loopback
    if (g_handheldChild) {
        LocalSdrShim::setHandheld(true);
        std::signal(SIGUSR2, onClockSet);   // ★ the supervisor set the system clock: our NTP offset no longer applies
        std::signal(SIGUSR1, onLocationChanged);   // ★ …or the device's location
    }
    LocalSdrShim::setVibeServerPort(o.port);    // 0 = auto-scan
    LocalSdrShim::setVibeServerAuth(o.pin);     // empty = open; loopback is always exempt
    // ★ ...and this radio's own, which opens THIS radio only. Either is accepted; see vsAuthOk.
    LocalSdrShim::setVibeServerRadioAuth(o.radioPin);
    LocalSdrShim::setVibeServerLimits(o.maxBw, o.maxFps);
    {   // ★★★ beta96 b96-setupux the frame rate's source for hwinfo — this radio's entry decides follow / own
        bool follow = false;
        for (const auto& r : g_serverConfig.radios) if (!r.serial.empty() && r.serial == g_myRadioSerial) follow = r.fpsFollow;
        const double eff = (o.maxFps > 0 && o.maxFps < o.fftRate) ? o.maxFps : o.fftRate;
        LocalSdrShim::setVibeServerFpsSource(eff, follow, g_serverConfig.fpsDefault);
    }
    /* ★★★ V12 AN RX888 IS ALWAYS A LOCKED RANGE (docs/v12/RX888.md). A direct-sampling ADC does not tune: our front end
     *  hands the server complex fs/2 centred on fs/4 — 32.4 MS/s on 16.2 MHz at the default ADC 64.8 MS/s — so the
     *  centre and the rate are FACTS of the radio, set here before anything reads them (the shim, the rate gate, the
     *  tunable ranges). Whatever centre / rate the config carried (a stale one from another radio) is replaced. */
    if (vsThisRadioIsRx888(o)) {
        /* ★★★ b101 THE LINK DECIDES WHAT RUNS (vibe_rx888_caps.h ratePlan; Stuart 12-05: "RX888 offer limited rates same
         *  for the B210 and other USB 3 WideBand SDR's"). The speed of the FIRMWARE device (a cold board is loaded here —
         *  the load the open would do a moment later), then the owner's saved rate if this link carries it, else the
         *  highest it does: on USB 2 that is a reduced 16.2 MS/s (0–8.1 MHz) and the owner is told why, with the alias
         *  warning. A step-down remembered for this link and this saved rate (the DropJudge in the shim lost samples
         *  here before) is applied. USB 1.1: the open refuses with words, as before. */
        const int speed = vibe::Rx888Source::linkSpeedFor(o.radioSerial, -1);   // ★ by serial; none = the only RX888
        const std::string capF = vibe::rx888::capPath(vsBenchDir(), o.radioSerial);
        const auto cap = vibe::usblink::readCap(capF, speed, o.rate);
        const auto rp = vibe::rx888::ratePlan(speed, o.rate, cap);
        const double adc = rp.ok ? rp.adcHz : vibe::rx888::adcRateFromConfig(o.rate);
        g_rx888SavedRate = o.rate; g_rx888CapPath = capF; g_rx888Speed = speed;
        g_rx888StepNote = rp.stepped ? vibe::rx888::stepDownNote(cap.fromHz, adc, "") : std::string();
        o.rate = adc / 2.0; o.lockRate = adc / 2.0; o.lockFreq = adc / 4.0;
        std::printf("VibeServer: RX888 — %s, ADC %.1f MS/s, a locked range of %.2f MS/s on %.3f MHz (0 - %.2f MHz)%s\n",
                    vibe::rx888::linkSpeedName(speed), adc / 1e6, o.rate / 1e6, o.lockFreq / 1e6, adc / 2e6,
                    adc > 100e6 ? " — the ADVANCED rate: twice the USB, CPU and heat"
                                : rp.limited ? " — REDUCED for a USB 2 link (see the Setup page)" : "");
        if (!rp.note.empty()) std::printf("VibeServer: RX888: %s\n", rp.note.c_str());
    }
    /* ★★ b101 THE USRP's REMEMBERED STEP-DOWN (vibe_usrp_caps.h linkCap): a USB 2 link that overflowed at the saved rate
     *  before. Read before the radio opens (ratesFor applies it below USB 3 only); forgotten when the owner saves another
     *  rate (vibe_usb_link.h readCap). */
    {
        std::string drvCfg;
        for (const auto& r : g_serverConfig.radios) if (!o.radioSerial.empty() && r.serial == o.radioSerial) drvCfg = r.driver;
        if (drvCfg == "usrp") {
            std::string tag;
            for (char c : o.radioSerial) if (std::isalnum((unsigned char)c) || c == '-' || c == '_') tag += c;
            g_usrpCapPath = vsBenchDir() + "/usrp-rate-cap-" + tag;
            g_usrpSavedRate = o.rate;
            // ★ b101 any link (the owner's autoStepDown): the speed is UHD's to tell at open — the cap applies on the speed it records
            const auto cap = vibe::usblink::readCapAnySpeed(g_usrpCapPath, o.rate);
            vibe::usrpcaps::linkCap() = cap.capHz;
            vibe::usrpcaps::linkCapSpeed() = cap.speed;
            if (cap.capHz > 0) {
                const std::string n = "It overflowed at " + vibe::usblink::msps(cap.fromHz) + " MS/s on " + vibe::usblink::speedName(cap.speed)
                                    + " before, so VibeServer runs it at " + vibe::usblink::msps(cap.capHz) + " MS/s or lower there. Choosing another rate tries again.";
                LocalSdrShim::setUsbStepNote(n);
                std::printf("VibeServer: USRP: %s\n", n.c_str());
            }
        }
        if (!g_rx888StepNote.empty()) LocalSdrShim::setUsbStepNote(g_rx888StepNote);
    }
    /* ★★★ b101 THE STEP-DOWN, ACTED ON (local_sdr_shim.h setUsbStepDownHook): the shim's judge saw an RX888 / USRP lose
     *  samples and the owner had ticked "drop to a lower rate automatically" (RadioConfig autoStepDown, OFF by default —
     *  off, the shim only warns and this hook is called with toHz 0). Remember the next rate down for this link and this saved rate (the
     *  cap file beside the config), then restart THIS radio through the path every save takes (exit for systemd /
     *  vsd-unit, execv in place where nothing supervises) — main() above then plans the lower rate and the locked range
     *  follows it. Nothing lower (toHz 0): the shim has said so in hwinfo; only logged here. */
    LocalSdrShim::setUsbStepDownHook([](const std::string& drv, double fromHz, double toHz, const std::string& why) {
        if (!(toHz > 0)) {
            std::printf("VibeServer: %s losing samples at %.3f MS/s (%s) — %s; said on the Setup page and the health pill's USB slot\n",
                        drv.c_str(), fromHz / 1e6, why.c_str(),
                        LocalSdrShim::usbAutoStepDown() ? "no lower rate to step to" : "automatic step-down is off (the owner's setting), not restarting");
            std::fflush(stdout);
            return;
        }
        vibe::usblink::Cap c; c.capHz = toHz; c.fromHz = fromHz;
        std::string path;
        if (drv == "rx888") { c.speed = g_rx888Speed; c.savedRate = g_rx888SavedRate; path = g_rx888CapPath; }
        else { const int sp = vibe::usrpcaps::openSpeed(); c.speed = vibe::usrpcaps::toLibusb(sp <= 0 ? 2 : sp); c.savedRate = g_usrpSavedRate; path = g_usrpCapPath; }
        const bool saved = vibe::usblink::writeCap(path, c);
        std::printf("VibeServer: %s lost samples at %.3f MS/s (%s) — stepping down to %.3f MS/s (the owner's automatic step-down)%s; restarting this radio\n",
                    drv.c_str(), fromHz / 1e6, why.c_str(), toHz / 1e6, saved ? "" : " (the step could not be saved — it will try the same rate again)");
        std::fflush(stdout);
        if (!saved) return;   // ★ a restart that plans the same rate would loop: stay up, counted and said
        g_restartNotBefore.store(nowMonoSecs() + 1.0);
        g_restartRequested.store(true);
    });
    LocalSdrShim::setVibeServerLockedRate(o.lockRate);
    LocalSdrShim::setVibeServerRateLock(o.rateLock);
    vsApplyRateGate(o.lockFreq > 0 && o.users > 1);   // ★ V12 the USRP's wide rates, from the saved benchmark — before it opens
    /* ★★★ A RADIO THAT FELL OVER AT A RATE A MODE BOOSTED TO (vibe_rate_guard.h), beside the config, by serial (one per
     *  radio on a multi-radio box). BEFORE the rate switch is applied: a marker left by a run that died at a boosted rate
     *  switches it off. */
    {
        std::string tag;
        for (char c : g_myRadioSerial) if (std::isalnum((unsigned char)c) || c == '-' || c == '_') tag += c;
        LocalSdrShim::setRateGuardBase(vsBenchDir() + "/rate-guard-" + (tag.empty() ? std::string("radio") : tag));
    }
    {   // ★★ beta95: a pre-beta95 latch had written the owner's switch OFF into this config; it is given back (persisted
        //    by setRateGuardBase) — and applied to the copy already read here, so this run has it too.
        const int back = LocalSdrShim::rateGuardGaveBack();
        if (back == 1) o.dabRateBoost = true;
        if (back == 2) o.ism256 = true;
    }
    LocalSdrShim::setVibeServerDabRateBoost(o.dabRateBoost);
    LocalSdrShim::setVibeServerAdsb256(o.adsb256);
    LocalSdrShim::setVibeServerIsm256(o.ism256);
    LocalSdrShim::setVibeServerRawIq(o.rawIq, o.rawIqMax, o.rawIqLanMaxHz);
    LocalSdrShim::setVibeServerNbWide(o.nbWide);
    LocalSdrShim::setVibeServerVfoB(o.vfoB != 0);
    LocalSdrShim::setVibeServerBlockedModes(o.blockedModes);
    g_blockedApplied = o.blockedModes;   // ★ b101 applyRadioLive re-applies it only on a change

    // ── Channel method: decided ONCE, here, and never again while the process runs ──────────
    // Stuart, 2026-08-02: "never switch methods live, it is in the setup". Switching mid-stream
    // would swap filter state under a running demodulator — the same discontinuity that leaves
    // RDS half-dead after an idle resume.
    // ★★★ SEVERAL LISTENERS NO LONGER IMPLIES SHARED CHANNELS. The channelizer hands each listener
    //     their own slice of one captured band, which is the right answer for a LOCKED receiver
    //     and is meaningless on an unlocked one: there, everybody is on the SAME dial and the
    //     hardware really retunes, so there is one channel and no slicing to do. Deriving it from
    //     the user count alone refused the FM-DX arrangement two lines below, with a message
    //     telling the owner to lock a centre they deliberately left free (Stuart, 2026-08-20).
    //  ★ An explicit --channels still wins, as it always did.
    bool shared = o.channels.empty() ? (o.users > 1 && o.lockFreq > 0.0)
                                     : (o.channels == "shared");
    if (!o.channels.empty() && o.channels != "shared" && o.channels != "direct") {
        std::fprintf(stderr, "VibeServer: --channels must be 'direct' or 'shared'\n");
        return 2;
    }
    // ★★★ Shared channels are slices of ONE FFT of ONE captured band. If a listener can move the
    // hardware centre, that band moves under everybody and the slices stop meaning anything — so
    // this is a precondition, not a preference. Refused loudly rather than quietly downgraded: an
    // operator who asked for a multi-user receiver should not discover at showtime that it built
    // a single-user one.
    if (shared && o.lockFreq <= 0.0) {
        std::fprintf(stderr,
            "VibeServer: a shared receiver needs a locked centre — add --lock-freq HZ\n"
            "            (e.g. --lock-freq 6500000 --rate 8000000 covers 2.5-10.5 MHz)\n");
        return 2;
    }
    if (o.lockFreq > 0.0) {
        LocalSdrShim::setVibeServerLockedCentre(o.lockFreq);
        o.freq = o.lockFreq;              // the locked centre IS the capture centre
        std::printf("VibeServer: centre LOCKED at %.3f MHz — listeners tune inside %.3f-%.3f MHz\n",
                    o.lockFreq / 1e6, (o.lockFreq - o.rate / 2) / 1e6, (o.lockFreq + o.rate / 2) / 1e6);
    }
    LocalSdrShim::setVibeServerSharedChannels(shared);
    // ★★ THE HANDHELD: NO KEEP-SHARP ZOOM (Stuart, 2026-11-07: "the keep sharp when zoomed wasnt in use for the longest
    //    time on the servers and they worked well enough, on a 640x480 tiny screen I think we can get away with it off and
    //    save processing power"). It filters every sample of the capture down to the zoomed span for its own FFT; off, a
    //    close zoom is magnified from the wide FFT's bins — the battery matters more here than detail on a small screen.
    LocalSdrShim::setVibeServerZoomSpectrum(o.zoomSpectrum && !g_handheldChild);
    LocalSdrShim::setVibeServerSharedExtras(o.sharedExtras);   // ★ b101
    LocalSdrShim::setVibeServerIdleGrace(o.idleGrace);
    LocalSdrShim::setVibeServerIcomOffDelayScale(o.icomOffDelayScale);   // ★ 60 s a minute, except in a test
    LocalSdrShim::setVibeServerRfNotch(o.rfNotch);
    // ★ The front end as the owner last left it. Applied after the start-up AGC sequence — see
    //   the kick's final step, which is the only point where it will not be immediately undone.
    LocalSdrShim::setVibeServerSavedFrontEnd(g_runtimeConfig.lnaState, g_runtimeConfig.ifGr,
                                             g_runtimeConfig.ifAgc);
    LocalSdrShim::setVibeServerDabNotch(o.dabNotch);
    /* ★★ AFTER the two starting states, deliberately: rfNotch/dabNotch above are where the filters
     *  START, and auto takes them over from the first retune onward. Setting auto first would read
     *  as if the starting states were ignored, which they are not — they are what the radio comes
     *  up with before anybody has tuned anywhere. */
    LocalSdrShim::setVibeServerAutoNotch(o.autoNotch);
    LocalSdrShim::setVibeServerUserNotch(o.userNotch);
    /* ★ The aerial, before the radio is asked for anything: setRspAntenna remembers the choice
     *  even with no radio open yet, and applyDesiredDsp re-states it on every device. The MAP is
     *  set after it, so an automatic rule wins over a stale fixed choice at the first tick. */
    if (!o.antennaPort.empty()) LocalSdrShim::instance().setRspAntenna(o.antennaPort);
    LocalSdrShim::instance().setRspAntennaMap(o.antennaMap);
    LocalSdrShim::instance().setAntennaLocked(o.antennaPortLocked);
    if (o.rspHdr)     LocalSdrShim::instance().setRspHdr(true);
    if (o.rspAmNotch) LocalSdrShim::instance().setRspAmNotch(true);
    if (o.rspExtRef)  LocalSdrShim::instance().setRspExtRef(true);
    /* ★ V12 the USRP's owner options, before the radio opens (the reference clock precedes tuning) — inert on any other
     *  radio. From g_runtimeConfig: these have no command-line flag, so the effective config is their only source. */
    LocalSdrShim::instance().setUsrpOptions(g_runtimeConfig.usrpClock, g_runtimeConfig.usrpTime, g_runtimeConfig.usrpDcOffset,
                                 g_runtimeConfig.usrpIqBalance, g_runtimeConfig.usrpRxBw);
    LocalSdrShim::setDcSpikeRepair(g_runtimeConfig.dcRepair);   // ★ b101 "Hide DC spike" (display only; live on save too)
    // ★ V12 the RX888's owner switches, before it opens — inert on any other radio.
    LocalSdrShim::instance().setRx888Options(g_runtimeConfig.rx888Randomiser, g_runtimeConfig.rx888Dither, g_runtimeConfig.rx888Ppm,
                                                       g_runtimeConfig.rx888AgcTarget);
    LocalSdrShim::setUsbAutoStepDown(g_runtimeConfig.autoStepDown);   // ★ b101 RX888 / USRP: warn (off) or step down (on)
    LocalSdrShim::setVibeServerDabAgc(o.dabAgcOverride, o.dabAgcTarget);
    LocalSdrShim::setVibeServerRfAgc(o.rfAgc);
    LocalSdrShim::setVibeServerRspDabDecim(o.rspDabDecim);
    LocalSdrShim::setVibeServerRfAgcStart(o.rfAgcStart);
    LocalSdrShim::setVibeServerRspVibeAgc(o.rspVibeAgc);
    /* ★ The owner's AGC target, applied at start-up. -999 means they never chose one, so the
     *  radio keeps SDRplay's own working point rather than us inventing a value. */
    if (o.agcSet > -100) LocalSdrShim::instance().setIfAgcSetPoint(o.agcSet);
    g_agcSetApplied = o.agcSet;   // ★ b101 applyRadioLive re-applies it only on a change
    LocalSdrShim::setVibeServerAgcSetLock(o.agcSetLock);
    // ★ SAY WHAT THE FRONT END WILL DO. These are set once at startup and a listener cannot
    //   change them on a locked receiver, so if the operator's intent and the radio disagree
    //   there is otherwise NOTHING on screen or in the log to reveal it — which is exactly the
    //   position the notches were in (2026-08-03).
    std::printf("VibeServer: front end — RF notch %s, DAB notch %s, idle grace %.0fs\n",
                o.rfNotch ? "ON" : "off", o.dabNotch ? "ON" : "off", o.idleGrace);
    /* ★ SAY WHAT THE FRONT END WILL DO — the same reasoning as the line above, which exists
     *   because an operator's intent and the radio disagreeing is otherwise invisible. Auto notch
     *   OVERRIDES those starting states from the first retune, so not saying so would make the
     *   line above a half-truth. */
    if (o.autoNotch)
        std::fprintf(stderr, "VibeServer: automatic notch filtering is ON — the RF and DAB notches "
                             "follow the tuned frequency, and the states above are only where they "
                             "start.%s\n", o.userNotch ? "" : " Listeners may not change them.");
    else if (!o.userNotch)
        std::fprintf(stderr, "VibeServer: the notch filters are reserved to the operator.\n");
    // ★ --users is now the real listener cap, not just the channel-method hint.
    LocalSdrShim::setVibeServerMaxUsers(o.users);

    // ── ★★★ THE CONFIG API ────────────────────────────────────────────────────────────────
    // The daemon owns persistence; the shim owns the HTTP surface. Registering these is what
    // turns GET/POST /vibeserver/config from 501 into a working endpoint — and the browser setup
    // page is a CLIENT of it, so the app becomes a second client later with no work here.
    LocalSdrShim::setConfigured(g_runtimeConfig.configured);
    // ★ Where a NEW session starts. Falls back to the startup frequency when the owner has not
    //   set a separate landing one, so "where new listeners start" always means something.
    LocalSdrShim::setVibeServerLanding(
        g_runtimeConfig.landingFreq > 0 ? g_runtimeConfig.landingFreq : g_runtimeConfig.freq,
        g_runtimeConfig.demodMode);
    // ★★ Only an owner-chosen landing outranks the remembered dial after a start (the shim's RULE 0);
    //    the startup-frequency fallback above does not, so a DAB receiver with no landing set still
    //    comes back on the multiplex it was left on.
    LocalSdrShim::setVibeServerLandingExplicit(g_runtimeConfig.landingFreq > 0);
    // ★ And the multiplex it was left on, so a DAB receiver comes back as a DAB receiver rather
    //   than on the DAB frequency in the default mode — see setVibeServerDabChannel.
    LocalSdrShim::setVibeServerDabChannel(g_runtimeConfig.dabChannel, uint32_t(std::max(0, g_runtimeConfig.dabSid)));
    // ★★★ AND A DAB STATION AS THE LANDING, when the owner chose one. The config readers have already
    //     cleared it if "dab" is blocked (dropBlockedDabLanding); the shim refuses it again at the
    //     moment of landing if the radio cannot do DAB. See the precedence note in the accept path.
    LocalSdrShim::setVibeServerLandingDab(g_runtimeConfig.landingDabChannel,
                                          uint32_t(std::max(0, g_runtimeConfig.landingDabSid)));
    // ★★ V12: ADS-B as the landing, and "keep it running when nobody is connected" — see Config::landingAdsb.
    LocalSdrShim::setVibeServerLandingAdsb(g_runtimeConfig.landingAdsb, g_runtimeConfig.adsbKeepRunning);
    // ★★★ beta96 the landing map and its keep-running mode (VDL2, ACARS, AIS, the VOR map — ADS-B's own setter above)
    LocalSdrShim::setVibeServerMap(g_runtimeConfig.landingMap, g_runtimeConfig.landingModes, g_runtimeConfig.mapKeep);
    LocalSdrShim::setVibeServerBackground(g_runtimeConfig.bgMode);   // ★★★ b96-bgsplit the background choice (authoritative)
    LocalSdrShim::setVibeServerSingle(g_runtimeConfig.singleMode);   // ★★★ beta96 the single-mode radio (enforced over blockedModes)
    // ★★ The owner's Broadcast FM defaults and REMEMBER / RETURN (vibe_fm_defaults.h) — before anyone can connect.
    LocalSdrShim::setVibeServerFmDefaults("{" + vibefm::toJson(g_runtimeConfig.fm) + "}");

    // ── ★★★ mDNS: ADVERTISE THE NAME THE OWNER CHOSE ────────────────────────────────────────
    // This was STORED and never acted on — main.cpp never called startMdns at all, so the Linux
    // daemon has never advertised itself. `vibeserver.local` appearing to work on the Pi was the
    // OS's own avahi publishing the machine's HOSTNAME; the name set in the setup page did
    // nothing (Stuart, 2026-08-05: "the mdns address doesnt appear to be working, direct IP is").
    // ★★ A setting that is saved, echoed back and never acted on is worse than one that is
    //    missing — the page tells the owner it worked.
    // ★ Gated on `configured`, so an unconfigured server is never discoverable: that is what
    //   keeps the app from meeting a server it has no setup flow for.
    // ★★★ NEVER ADVERTISE WITHOUT A NAME THE OWNER CHOSE. mdnsLabel("") falls back to
    //     "vibeserver", so an unnamed server claims `vibeserver.local` — and EVERY unnamed server
    //     on the network claims the SAME one. Worse than two of ours clashing: a Raspberry Pi
    //     whose hostname is "VibeServer" already publishes that name through avahi, so an unnamed
    //     instance elsewhere on the LAN silently steals the address people use to reach the real
    //     receiver. Seen live on 2026-08-05 — a test server on a laptop took vibeserver.local
    //     away from the Pi and SSH to it started failing.
    //     ★ The friendly name is set in the browser during setup, which is exactly when a server
    //       becomes worth finding — so "no name yet" and "not ready to advertise" are one state.
    const std::string wantName = g_runtimeConfig.mdnsName.empty()
                               ? g_runtimeConfig.name : g_runtimeConfig.mdnsName;
    // ★★★ ONE FUNCTION TURNS THE CONFIG INTO THE LISTING'S WISHES, and it is called from BOTH
    //     startup and every save. Two copies of this mapping is how a switch ends up working on
    //     one path and not the other — which is exactly what happened on Android, where flipping
    //     temporary on an already-listed server worked and setting it up from scratch did not.
    //  ★★ Only the FRONT DOOR lists. On a multi-radio machine the radios are separate processes
    //     behind one address; if each listed itself the directory would carry three entries all
    //     claiming the same door. A single-radio server IS its own front door, so it still lists.
    //  ★ The share length is sent as a CHANGE only when the owner has just made one; a renewal
    //    sends -1 so it can never nudge a temporary share into the future one ping at a time.
    g_applyDirectory = [](const vsconfig::ServerConfig& srv, bool ownerChanged) {
        g_locFollow.store(srv.locFollow);     // ★ the owner's "update as I move about" tick, live on save
        if (!g_amFrontDoor.load() && srv.radios.size() > 1) return;
        /* ★★★ 12-20 ONE RADIO, TWO LISTINGS. A one-radio machine in full mode has a front door TOO, so its radio must stay quiet
         *  as well: it ran a second tunnel and sent the directory its own port, which answers this machine only — "open it
         *  directly" flipped between the door's port and a dead one (TEF rig, Pi 2). Only a server with no door lists itself. */
        if (g_radioBehindDoor.load()) return;
        // ★★ POCKET: ONE TUNNEL, THE DOOR'S. A one-radio machine lists from the radio process as
        //    well, which is a second cloudflared (~30 MB — Stuart's Pi 2 runs two). On a 512 MB box
        //    the door's listing is the one that matters, and only the door hears the internet gate.
        if (vibepocket::enabled() && !g_amFrontDoor.load()) return;
        vibedir::Settings d;
        d.listed  = srv.configured && srv.dirList;
        d.name    = srv.dirName.empty() ? srv.name : srv.dirName;
        d.locator = srv.locator;
        // ★★ MOVING: the listing's pin is the nearest town's square (or a region's), never home's or ours.
        if (srv.locFollow) { bool ch; const auto mv = vsmoveloc::current(ch); if (mv.valid) d.locator = mv.grid; }
        // ★ The port the DOOR bound, not the one the radio-selection left in `o.port`.
        d.port    = g_dirPort;
        d.publicUrl = srv.dirPublicUrl;
        d.alias     = srv.dirAlias;
        d.shareForSec = ownerChanged ? srv.dirShareSec : -1;
        /* ★★ b101 ON TOUR: home is the owner's HOME box, else the location above — so a server that follows its moves
         *  (locFollow) is on tour, by the directory's rule, as soon as its published town is more than 25 km from the
         *  place it was set up at, with nothing more to fill in. The home grid goes to the directory only. */
        d.homeLocator = srv.homeLocator.empty() ? srv.locator : srv.homeLocator;
        d.onTour      = srv.onTour;
        vibedir::apply(d);
    };
    // ★★ The handheld lists nowhere and runs no tunnel — not "listed: false", no directory code at all.
    if (g_handheldChild) g_applyDirectory = nullptr;
    vibedir::setStateDir(vsDataDir());
    vsmoveloc::setDir(vsDataDir());
    // ★★★ NOT CALLED HERE. `o.port` is not the door's port at this point in main() — the door
    //     binds later and startFrontDoor() RETURNS what it got — and advertising the wrong port
    //     is a mistake this file has already made once, loudly, with mDNS: it advertised a RADIO's
    //     port as the front door's, which WORKS well enough to look healthy while being the one
    //     port an owner cannot forward. A directory listing pointed at the wrong port would be the
    //     same bug with a public audience. So the listing is deferred to where the port is real.

    /* ★★★ A PORTABLE PUBLISHES ONE NAME, THROUGH AVAHI (Stuart, 2026-10-25: "realistically the only .local address open
     *  after setup should be the one the user sets"). avahi already answers for the box's hostname, on IPv4 and IPv6 and
     *  every interface; our responder answers IPv4 only and would be a second responder (the same label from two is a
     *  conflict avahi "solves" by renaming). So on a Portable the advertising process — the front door, or the only
     *  process in Simple mode — hands the name to the root service (vibepocket::writeMdnsName) and runs NO responder;
     *  the root service makes it the hostname and publishes the _vibesdr._tcp service beside it. "" = nothing to publish. */
    const bool pocketBox = vibepocket::enabled();
    if (pocketBox && !(vsconfig::needsFrontDoor(g_serverConfig) && o.radioGiven)) {
        // ★ The MACHINE's "set up" too: the name is the owner's only once the owner has finished setup.
        const bool adv = g_serverConfig.configured && g_runtimeConfig.configured && g_runtimeConfig.mdnsAdvertise
                         && !wantName.empty();
        const std::string label = adv ? vsconfig::mdnsLabel(wantName) : std::string();
        std::string perr;
        // ★ The front door's port is not known yet (it binds later and writes pocket-port): 0 = "the door's". Simple mode: ours.
        const int mport = vsconfig::needsFrontDoor(g_serverConfig) ? 0 : o.port;
        if (!vibepocket::writeMdnsName(label, mport, !o.pin.empty(), perr))
            std::fprintf(stderr, "VibeServer: pocket — could not hand the mDNS name to the root service (%s)\n", perr.c_str());
        else if (!label.empty())
            std::printf("VibeServer: pocket — %s.local is published by the box (avahi), with _vibesdr._tcp\n", label.c_str());
    }
    if (!pocketBox && g_runtimeConfig.configured && g_runtimeConfig.mdnsAdvertise && !wantName.empty()) {
        const std::string label = vsconfig::mdnsLabel(wantName);
        const std::string ip = primaryIpv4();
        // ★★ NO ADDRESS YET IS STARTED ANYWAY (the pocket box boots before its Wi-Fi joins): the responder waits for
        //    one and announces then (mdns_responder.cpp loop). Refusing here left the box unlisted for good.
        if (ip.empty() && !label.empty())
            std::printf("VibeServer: no network address yet — %s.local will be announced as soon as there is one\n",
                        label.c_str());
        if (!label.empty()) {
            // ★★★ PUBLISH THE SERVICE, NOT JUST THE NAME. This called startMdns(), which answers
            //     HOSTNAME queries only — so `vibeserver.local` resolved while the Pi never
            //     appeared in the app's, the watch's or any client's Discovered list. Every Linux
            //     VibeServer has been undiscoverable since the daemon shipped (Stuart,
            //     2026-08-12: "the Pi is not advertising over MDNS either"). On Android NsdManager
            //     publishes the service and on the Mac it is NetService; Linux had neither, and
            //     nothing in the logs said so — an A record answering correctly looks like mDNS
            //     working.
            // ★★ ONLY THE PROCESS A CLIENT SHOULD CONNECT TO ADVERTISES. With a front door that is
            //    the DOOR — one instance name, on the one port an owner forwards, with the picker
            //    behind it. The radios behind it must stay quiet: they share this binary and this
            //    code path, so three radios would publish three records under the SAME instance
            //    name and resolvers would take whichever landed first.
            const bool behindDoor = vsconfig::needsFrontDoor(g_serverConfig) && o.radioGiven;
            const bool isDoor      = vsconfig::needsFrontDoor(g_serverConfig) && !o.radioGiven;
            // ★★★ THE DOOR MUST ADVERTISE ITS OWN PORT, AND `o.port` IS NOT IT. With no --radio,
            //     the radio-selection above falls through to "the first enabled radio" and sets
            //     `o.port = portForRadio(...)` — so the front door, which BINDS
            //     g_serverConfig.port, carried the FIRST RADIO's port in `o.port`. It advertised
            //     48001: clients discovered the RTL directly and the door — the landing page, the
            //     picker, the one port an owner forwards — was never announced at all (Stuart,
            //     2026-08-13: "only for port 48001 so the RTL-SDR only not the front door").
            //     ★★ It advertised something that WORKS, which is why it looked healthy: you get a
            //        receiver, just not the way in. A wrong port here cannot fail loudly.
            const int advPort = isDoor ? g_serverConfig.port : o.port;
            // ★★★ THE DOOR'S PORT IS NOT KNOWN YET, HERE. startFrontDoor() RETURNS the port it
            //     actually bound — `g_serverConfig.port` is 0 when the owner has not pinned one,
            //     meaning "assign one" — and it does not run until several hundred lines below
            //     this. So the door advertised port 0, and a servicePort of 0 means HOSTNAME ONLY:
            //     the service vanished from the network entirely, having merely been wrong before
            //     (Stuart, 2026-08-13: "mdns is no longer responding since you moved it from the
            //     radio port to the landing screen port"). Fixing the port took the advert away.
            //     ★★ So the door's advert is DEFERRED to the moment it has a real port. A radio
            //        knows its own port here and still advertises immediately.
            if (isDoor && advPort <= 0) {
                g_mdnsPendingLabel = label;
                g_mdnsPendingIp    = ip;
                g_mdnsPendingPin   = !o.pin.empty();
                std::printf("VibeServer: %s.local will advertise once the front door has a port\n",
                            label.c_str());
            } else if (behindDoor) {
                LocalSdrShim::startMdns(label, ip);      // name only — the door does the rest
                std::printf("VibeServer: %s.local resolves here; the front door advertises the service\n",
                            label.c_str());
            } else {
                LocalSdrShim::startMdnsService(label, ip, advPort, !o.pin.empty());
                std::printf("VibeServer: advertising as %s.local (%s) and _vibesdr._tcp on %d%s\n",
                            label.c_str(), ip.c_str(), advPort, isDoor ? " (front door)" : "");
            }
        } else {
            std::fprintf(stderr, "VibeServer: cannot advertise on mDNS — no name set\n");
        }
    }
    /* ★★★ THE BENCHMARK, WIRED (Stuart, 2026-09-19). What this box can actually carry, measured on the box —
     *  Lite runs it at first setup and switches red features off; the full versions offer it in setup as advice.
     *  ★★ THE RADIO GOES OFF THE AIR FOR THE RUN. Measuring while capturing would measure the two fighting for
     *     the cores and give every row a number nobody can act on — and the listener's audio would break anyway.
     *     So: refuse while anyone is listening (unless the owner forces it), stop the radio, measure, save, and
     *     then restart the process so the radio comes back exactly as it started rather than half-reconstructed
     *     here. The reply goes out FIRST; the restart follows a moment later, as the settings save does.
     *  ★ The result is saved beside the config, so the admin page can show it without re-running. */
    LocalSdrShim::setBenchmarkHandlers(
        [](bool force, const std::string& query, std::string& err) -> std::string {
            /* ★★★ START IT AND ANSWER AT ONCE — NEVER MEASURE ON THE HTTP THREAD (2026-09-20). Two separate
             *  faults, one cause:
             *   1. `shim.stop()` closes the client sockets and JOINS the per-listener and radio threads. This
             *      request is served ON one of the server's own connection threads, so stopping from here made
             *      it wait for itself: the whole server wedged and answered nothing until it was restarted.
             *      The repo's own "shim gets stuck" note in stopLocked() is the same shape.
             *   2. Even without that, a reply held for two minutes cannot cross a Cloudflare tunnel — the origin
             *      timeout returns an HTML error page at ~100 s, which is what the setup page choked on.
             *  So: validate here, hand the work to a thread of its own, and report progress separately. The page
             *  follows vibe::benchProgressJson() and picks the result up when it is saved. */
            /* ★★★ HOLD STILL (vibe_bench_quiet.h): another process on this machine is running a benchmark and asks this one
             *  — check / on / renew / off. Admin-gated like every benchmark request (the shim checked the ticket). */
            if (const std::string hold = vsQueryParam(query, "hold"); !hold.empty()) return vsBenchHoldVerb(hold, force, err);
            auto& p = vibe::benchProgress();
            if (p.running.load()) { err = "a benchmark is already running"; return ""; }
            /* ★★★ b101 THE OWNER'S HEAT RULE (Setup › CPU, off by default): a benchmark drives every core flat out for minutes
             *  — with an apt update on top it took Mac Ha's A64 to 100 °C and a kernel power-off. While the owner's rule is
             *  tripped it waits (and would measure a hot, throttled machine anyway). */
            if (std::string hw; vibeadmin::heatDefersHeavyWork(&hw)) {
                std::printf("VibeServer: benchmark deferred \xe2\x80\x94 %s\n", hw.c_str());
                err = "The benchmark is waiting: " + hw + ".";
                return "";
            }
            if (vsBenchHeldByPeer()) { err = "this radio is held still for a benchmark another part of this machine is running"; return ""; }
            /* ★★★ V12 THE WIDE BENCHMARK (wide=<hz>&radio=<serial | id | index>). It takes ONE radio to a rate for the USB
             *  bus test, so it must run in the process that HOLDS that radio: the front door owns none, and a radio
             *  process only its own. The setup page sends it to /r/<serial>/vibeserver/benchmark, which the door hands
             *  to that radio's process (the same route as rtl-serial); anywhere else it is refused with the route. */
            const double wideHz = std::atof(vsQueryParam(query, "wide").c_str());
            int wideIdx = -1;
            vsconfig::ServerConfig wsc;
            if (wideHz > 0) {
                { std::string e; if (g_configPath.empty() || !vsconfig::loadServer(g_configPath, wsc, e)) wsc = g_serverConfig; }
                wideIdx = vsWideRadioIndex(wsc, vsQueryParam(query, "radio"));
                if (wideIdx < 0) { err = "no such radio here"; return ""; }
                const auto& r = wsc.radios[(size_t)wideIdx];
                const std::string drv = r.driver == "rtlsdr" ? "rtl" : r.driver;
                if (!vibe::benchprof::wideCapable(drv)) { err = "the wide benchmark is for a USRP, HackRF, SDRplay RSP, Airspy R2 / Mini or RX888"; return ""; }
                if (!(wideHz >= 1e6 && wideHz <= 61.44e6)) { err = "that is not a rate this radio offers"; return ""; }
                const bool mine = !g_amFrontDoor.load()
                               && (g_myRadioSerial.empty() ? wsc.radios.size() == 1 : (g_myRadioSerial == r.serial));
                /* ★★★ 12-18 A RADIO NOT ON AIR YET IS MEASURED BY THE FRONT DOOR (Stuart, a fresh B210 — and the RX888 before
                 *  it: "that radio runs in its own process" when no process ran it, so a new radio could not be benchmarked
                 *  until it was set up at a guessed rate, and set up properly only after). Nothing holds it, so the CPU half runs
                 *  here; the USB half needs the radio streaming and is checked when it goes on air (ratesFor's USB 3 rule). */
                const bool notOnAir = g_amFrontDoor.load() && !(r.enabled && r.configured);
                if (!mine && !notOnAir) {
                    err = "that radio runs in its own process — ask /r/" + vsconfig::radioId(r.serial) + "/vibeserver/benchmark";
                    return "";
                }
            }
            /* ★★★ EVERYTHING ON THE MACHINE STOPS FOR THE RUN (Stuart, 2026-11-20: "everything should stop for benchmark
             *  runs otherwise they are invalid"). Before: only THIS process's radio was released and only its listeners
             *  counted — so a quick run started from the front door (which owns no radio) measured beside the radio
             *  process's DX scanner sweeping DAB (the Pi 2, 2026-11-20: every locked-range profile "0 users"). Now every
             *  radio process is asked first (listeners summed, refused by name), then held still under a lease, then this
             *  process's own radio — and the run does not start beside anything that would not stop. vibe_bench_quiet.h.
             *  ★ Claimed BEFORE the peers are asked, so a second press cannot slip in between; released on any refusal. */
            p.running.store(true);
            p.step.store(0); p.steps.store(0);
            { std::lock_guard<std::mutex> lk(p.m); p.label = "stopping everything else on this machine"; }
            const bool heldBefore = LocalSdrShim::instance().isRunning() && !LocalSdrShim::instance().radioIsReleased();
            bool released = false;
            if (const std::string refuse = vsBenchQuietMachine(force, released); !refuse.empty()) {
                { std::lock_guard<std::mutex> lk(p.m); p.label = ""; }
                p.running.store(false);
                err = refuse;
                return "";
            }
            { std::lock_guard<std::mutex> lk(p.m); p.label = "starting"; }
            if (wideHz > 0) {
                const auto r = wsc.radios[(size_t)wideIdx];
                std::thread([wideHz, r, wideIdx, released, heldBefore] {
                  auto& shim = LocalSdrShim::instance();
                  auto& p = vibe::benchProgress();
                  const bool held = heldBefore;
                  bool testHeld = false;
                  try {
                    auto step = [](const std::string& l) { vibe::benchStep(l); };
                    const std::string drv = r.driver == "rtlsdr" ? "rtl" : r.driver;
                    const vibe::benchhw::Radio radio = vibe::benchhw::radioFor(drv, r.converterOffsetHz, r.converterInputLoHz,
                                                                              r.converterInputHiHz, false, 0,
                                                                              r.mode == vsconfig::Mode::LockedRange);
                    const std::string label = r.label.empty() ? r.driver : r.label;
                    p.steps.store(vibe::wideBenchSteps(radio, wideHz) + 2);
                    const double stub = vsBenchStubSec();
                    std::string entry;
                    if (stub > 0) { vsBenchStubWait(stub); entry = "{\"stub\":true,\"rate\":" + std::to_string((long long)wideHz) + ",\"at\":" + std::to_string((long long)std::time(nullptr)) + "}"; }
                    else entry = vibe::runWideBenchmark(wideHz, radio, label, vsBenchLoad(), 6.0, step);
                    /* ★★★ THE USB BUS TEST: the real radio at the chosen rate, through the server's real intake and IQ buffer
                     *  — a few seconds to settle, then 20 s counted (vibe_bench_profiles.h usbVerdict). A runtime rate only:
                     *  the config is never touched, and the radio goes back to its own rate below. */
                    const double settle = 4.0, measure = 20.0;
                    vibe::benchStep("USB bus @ " + vibe::benchhw::rateWords(wideHz) + ": settling");
                    std::string usb;
                    if (released && stub <= 0) {
                        LocalSdrShim::UsbBenchCounters a, b;
                        std::string uerr;
                        // ★ The step label moves on once the radio is streaming — the test's own clock starts there.
                        std::thread lab([&] { std::this_thread::sleep_for(std::chrono::milliseconds((long long)(settle * 1000) + 600));
                                              vibe::benchStep("USB bus @ " + vibe::benchhw::rateWords(wideHz) + ": counting samples"); });
                        const bool ran = shim.usbRateTest(wideHz, settle, measure, a, b, uerr);
                        lab.join();
                        if (ran) {
                            auto cv = [](const LocalSdrShim::UsbBenchCounters& c) {
                                vibe::benchprof::UsbCounters o; o.t = c.t; o.samples = c.samples; o.usbEvents = c.usbEvents;
                                o.usbLost = c.usbLost; o.iqDrops = c.iqDrops; o.iqLost = c.iqLost; o.gaps = c.gaps; return o; };
                            usb = vibe::benchprof::usbJson(vibe::benchprof::usbVerdict(cv(a), cv(b), wideHz), settle);
                            testHeld = !shim.radioIsReleased();
                        } else usb = "{\"ok\":false,\"notRun\":\"" + jsonEscape(uerr) + "\"}";
                        if (!uerr.empty()) std::fprintf(stderr, "VibeServer: wide benchmark USB test: %s\n", uerr.c_str());
                    } else if (stub <= 0 && !held && drv == "usrp" && g_amFrontDoor.load() && !(r.enabled && r.configured)) {
                        /* ★★★ 12-18 A USRP NOT ON AIR YET GETS ITS USB HALF TOO (Stuart: "the wide benchmark can be specific to
                         *  the radio as it tests the USB port too"): the door streams the board itself at the chosen rate
                         *  (UsrpSource::usbTest — nothing else holds it) and the same verdict is kept. */
                        vibe::benchStep("USB bus @ " + vibe::benchhw::rateWords(wideHz) + ": streaming the radio");
                        vibe::UsrpSource::UsbTestResult ur;
                        std::string uerr;
                        if (vibe::UsrpSource::usbTest(r.serial, wideHz, settle, measure, ur, uerr)) {
                            vibe::benchprof::UsbCounters a, b;
                            b.t = ur.seconds; b.samples = ur.samples; b.usbEvents = ur.overflows;
                            usb = vibe::benchprof::usbJson(vibe::benchprof::usbVerdict(a, b, ur.rateHz > 0 ? ur.rateHz : wideHz), settle);
                        } else {
                            usb = "{\"ok\":false,\"notRun\":\"" + jsonEscape("the radio would not stream for the test: " + uerr) + "\"}";
                            std::fprintf(stderr, "VibeServer: wide benchmark USB test (front door): %s\n", uerr.c_str());
                        }
                        vibe::benchStep("");
                    } else {
                        vibe::benchStep("");
                        usb = std::string("{\"ok\":false,\"notRun\":\"") + (stub > 0 ? "test stub"
                                                                               : held ? "this radio cannot be taken off the air for the test"
                                                                               : "the radio is not on air yet, so its USB link is checked when it goes on air") + "\"}";
                    }
                    entry = vibe::benchprof::jsonWithTop(entry, "usb", usb);
                    const std::string key = r.serial.empty() ? "radio" + std::to_string(wideIdx) : r.serial;
                    vsBenchSave(vibe::benchprof::benchWithWide(vsBenchLoad(), key, entry));
                  } catch (const std::exception& e) {
                    std::fprintf(stderr, "VibeServer: the wide benchmark failed (%s) \xe2\x80\x94 everything is put back\n", e.what());
                  } catch (...) {
                    std::fprintf(stderr, "VibeServer: the wide benchmark failed \xe2\x80\x94 everything is put back\n");
                  }
                    if (testHeld) {
                        vsBenchReleasePeers();   // ★ the other radios first: this process is about to restart
                        // ★ It would not let go after the test, so it is still at the test rate: restart, which opens it
                        //   from the config at its own rate (the same fallback as a failed take-back).
                        std::fprintf(stderr, "VibeServer: the radio stayed at the wide benchmark's rate — restarting to put it back\n");
                        vibe::benchProgress().running.store(false);
                        std::this_thread::sleep_for(std::chrono::seconds(2));
                        if (haveServiceManager()) { std::fflush(nullptr); _exit(0); }
                        reapRadios();
#ifdef _WIN32
                        vibeproc::restartSelf();
#else
                        const std::string me = selfExePath();
                        if (!me.empty()) execv(me.c_str(), g_argv);
                        execvp(g_argv[0], g_argv);
#endif
                        _exit(0);
                    }
                    vsBenchWakeMachine(released);
                    p.step.store(p.steps.load());
                    { std::lock_guard<std::mutex> lk(p.m); p.label = "done"; }
                    vibe::benchProgress().running.store(false);
                }).detach();
                return "{\"started\":true,\"wide\":true}";
            }
            std::thread([released] {
                /* ★★★ RELEASE THE RADIO, DO NOT STOP THE SERVER (2026-09-20). shim.stop() takes the HTTP server
                 *  down with it, so the page had nothing left to ask for progress — it went silent for the whole
                 *  run and then the process restarted. releaseRadio() is built for exactly this: it quiesces the
                 *  source and stops the DSP while the HTTP server, admin page and config stay up, and
                 *  reacquireRadio() takes it back. No restart, so nobody has to wait for the server to come home.
                 *  ★ What stops is anything needing IQ — that is the honest cost of measuring, and it is why this
                 *    refuses to run while somebody is listening. */
                /* ★★★ AND NOW EVERYTHING ELSE TOO: released above, with every other radio process held still
                 *  (vsBenchQuietMachine) — the radio is let go before this thread starts. */
                try {
                if (const double stub = vsBenchStubSec(); stub > 0) {
                    vsBenchStubWait(stub);
                    vsBenchSave(vibe::benchprof::benchKeepWide("{\"v\":1,\"stub\":true,\"at\":" + std::to_string((long long)std::time(nullptr)) + "}", vsBenchLoad()));
                } else {
                /* ★★ V12 TAILORED TO THE RADIOS HERE: a clip no row here will use is not even fetched (DAB's and
                 *  ADS-B's are tens of MB — a box with only an HF+ has no business downloading them). */
                const vibe::benchhw::Hw hw = vsBenchHw();
                const std::string clip = vibe::benchhw::gateRow(hw, "dab").run ? vibe::ensureDabClip(vsBenchDir()) : std::string();
                const std::string adsbClip = vibe::benchhw::gateRow(hw, "adsb").run ? vibe::ensureAdsbClip(vsBenchDir()) : std::string();
                const std::string decoderClip = vibe::ensureDecoderClip(vsBenchDir());   // ★ the skimmers', NDB's and ISM's real band
                const std::string j = vibe::runBenchmark(nullptr, 6.0, -2,
                                                         [&] { auto r = vibe::runDabRows(clip, 6.0);
                                                               for (auto& a : vibe::runAdsbRows(adsbClip, 6.0)) r.push_back(a);
                                                               return r; }, 7, decoderClip, hw);
                // ★ V12: the QUICK run never erases a WIDE one — the saved "wide" block is carried across.
                vsBenchSave(vibe::benchprof::benchKeepWide(j, vsBenchLoad()));
                vsApplyRateGate(vibe::usrpcaps::rateGate().locked);   // ★ the reacquire below re-reads it
                }
                } catch (const std::exception& e) {
                    std::fprintf(stderr, "VibeServer: the benchmark failed (%s) \xe2\x80\x94 everything is put back\n", e.what());
                } catch (...) {
                    std::fprintf(stderr, "VibeServer: the benchmark failed \xe2\x80\x94 everything is put back\n");
                }
                vsBenchWakeMachine(released);   // ★ whatever happened above: the other radios, this one, the idle work
                vibe::benchProgress().running.store(false);
            }).detach();
            return "{\"started\":true}";
        },
        []() -> std::string {
            /* ★ V12 the saved result, with the wide benchmark's offer beside it (never saved — see vsWideOffer). */
            const std::string j = vsBenchLoad();
            return vibe::benchprof::jsonWithTop(j.empty() ? std::string("{\"v\":0}") : j, "wideOffer", vsWideOffer());
        });

    LocalSdrShim::setConfigHandlers(
        []() -> std::string {
            // ★★ THE WHOLE MACHINE, with THIS radio's live values folded in. The page needs every
            //    radio to draw its tabs, but it must also show what the radio in front of you is
            //    ACTUALLY running — those differ the moment anyone passes a flag, and a settings
            //    page showing the file while the radio obeys something else is a page that lies.
            /* ★★★ FROM THE FILE AS IT IS NOW, NOT THIS PROCESS'S COPY FROM START-UP (Stuart, 2026-10-17, the Pi 2:
             *  the setup page said "Full · 20 fps" on a radio capped at 5 and running at 5). Every process — the
             *  front door and each radio — keeps its own g_serverConfig and refreshes it only on ITS OWN saves.
             *  The cap was saved through the radio process at 13:40; the front door had read the file at 13:33,
             *  so it went on handing the page the old 20 — and a Save from that page would have sent the 20
             *  straight back. The save paths already re-read the file before merging (see below); the read did
             *  not. The file is the one shared truth, so read it; this process's copy is the fallback only when
             *  there is no file (flags-only start) or it will not parse. */
            vsconfig::ServerConfig out;
            { std::string e; if (g_configPath.empty() || !vsconfig::loadServer(g_configPath, out, e)) out = g_serverConfig; }
            for (auto& r : out.radios) {
                if (r.serial.empty() || r.serial != g_myRadioSerial) continue;
                const auto& c = g_runtimeConfig;
                r.mode = c.mode; r.freq = c.freq; r.rate = c.rate;
                r.lockFreq = c.lockFreq; r.lockRate = c.lockRate;
                r.gain = c.gain; r.lnaState = c.lnaState; r.ifGr = c.ifGr; r.ifAgc = c.ifAgc;
                r.demodMode = c.demodMode; r.landingFreq = c.landingFreq;
                r.landingDabChannel = c.landingDabChannel; r.landingDabSid = c.landingDabSid;
                r.landingDabService = c.landingDabService;
                r.landingAdsb = c.landingAdsb; r.adsbKeepRunning = c.adsbKeepRunning;
                r.landingMap = c.landingMap; r.landingModes = c.landingModes; r.mapKeep = c.mapKeep;   // ★★★ beta96
                r.bgMode = c.bgMode;   // ★★★ b96-bgsplit
                r.singleMode = c.singleMode;
                r.fm = c.fm;   // ★ Broadcast FM defaults
                r.users = c.users; r.maxBw = c.maxBw;
                // ★★★ beta96 b96-setupux a radio following the server's frame rate keeps ITS OWN numbers underneath —
                //     c holds the machine's rate (effectiveFor), and copying it down would lose the radio's choice.
                if (!r.fpsFollow) { r.maxFps = c.maxFps; r.fftRate = c.fftRate; }
                r.uncompressed = c.uncompressed;
                r.releaseWhenIdle = c.releaseWhenIdle;
                r.idleGrace = c.idleGrace;
                r.alwaysOn = c.alwaysOn;
                r.rfNotch = c.rfNotch; r.dabNotch = c.dabNotch; r.zoomSpectrum = c.zoomSpectrum; r.sharedExtras = c.sharedExtras;
                r.autoNotch = c.autoNotch; r.userNotch = c.userNotch;
                r.dabAgcOverride = c.dabAgcOverride; r.dabAgcTarget = c.dabAgcTarget; r.rfAgc = c.rfAgc; r.rspDabDecim = c.rspDabDecim;
                r.rfAgcStart = c.rfAgcStart; r.rspVibeAgc = c.rspVibeAgc;
                r.agcSet = c.agcSet; r.agcSetLock = c.agcSetLock;
                break;
            }
            /* ★★ AND WHERE THE LISTING ENDED UP. vibedir::statusJson() was written for the setup
             *  page and never read by anything, so the desktop owner ticked "List this server
             *  publicly" and was told nothing — while the phone shows "accessible from
             *  <slug>.vibeserver.vibesdr.net" straight away (Stuart, 2026-09-15: "we are missing
             *  the friendly name return like we have on Android"). Folded into the config the page
             *  already fetches; the page reads it back on load and on a poll. */
            std::string j = vsconfig::toJson(out);
            // ★ The JSON ends "}\n", so j.back() was never '}' and dirStatus NEVER reached the setup page
            //   (found 2026-09-28). Splice before the LAST brace, wherever the trailing whitespace is.
            if (const auto at = j.rfind('}'); at != std::string::npos) j.insert(at, ",\"dirStatus\":" + vibedir::statusJson());
            // ★★ V12 the satellite data's state for the owner (satcat.cpp): where from, when checked, and in words what
            //    went wrong and when VibeServer asks again
            if (const auto at = j.rfind('}'); at != std::string::npos) j.insert(at, ",\"satStatus\":" + vssat::statusJson());
            // ★★ V12 beta90 PSK Reporter / WSPRnet: "412 spots sent in the last hour, last 16:40" — every radio process's line
            if (const auto at = j.rfind('}'); at != std::string::npos)
                j.insert(at, ",\"spotReportStatus\":" + vibe::spotreport::aggregateStatus(handoffDir(), (long)std::time(nullptr)));
            /* ★★ V12 THE GALLERY'S DISK — the setup page shows the space LEFT beside the size the owner sets (Stuart:
             *  "showing the REMAINING disk/SD space beside it"), and what the gallery holds now. */
            {
                const std::string gdir = vsGalleryDir();
                char b[160];
                std::snprintf(b, sizeof b, ",\"galleryFreeBytes\":%llu,\"galleryUsedBytes\":%llu",
                              (unsigned long long)vibe::gallery::Store::freeBytesAt(vsDataDir()),
                              (unsigned long long)vibe::gallery::shared().usedBytes());
                (void)gdir;
                if (const auto at = j.rfind('}'); at != std::string::npos) j.insert(at, b);
                // ★ And the server's own UTC offset: profile times are UTC, and the page shows the server's LOCAL time
                //   beside them — which is not the browser's when the owner sets it up from elsewhere.
                const std::time_t now = std::time(nullptr); std::tm lt{}; localtime_r(&now, &lt);
                std::snprintf(b, sizeof b, ",\"serverUtcOffsetMin\":%ld", (long)(lt.tm_gmtoff / 60));
                if (const auto at = j.rfind('}'); at != std::string::npos) j.insert(at, b);
                // ★ This box's decoder slots when the owner left "Decoders at once" blank — the setup page caps a
                //   single-radio server's profile at them, and says how many a multi-radio one has.
                std::snprintf(b, sizeof b, ",\"decoderSlotsDefault\":%d", LocalSdrShim::decoderDefaultMax());
                if (const auto at = j.rfind('}'); at != std::string::npos) j.insert(at, b);
            }
            /* ★★ THE BAND III BLOCK NAMES, FROM THE TABLE THE RECEIVER TUNES — for the DAB landing
             *  station's block selector, whose stored value is an INDEX into that table. Sent here as
             *  well as in /vibeserver/hardware so a radio that is not running (no hardware answer)
             *  still offers the same list, in the same order, rather than a copy in the page. */
            {
                std::string b = ",\"dabBlocks\":[";
                for (size_t i = 0; i < vibedab::kBandIIICount; ++i)
                    b += std::string(i ? "," : "") + "\"" + vibedab::kBandIII[i].name + "\"";
                b += "]";
                // ★ The LAST brace, not the last byte: toJson ends the object with a newline.
                const size_t close = j.rfind('}');
                if (close != std::string::npos) j.insert(close, b);
            }
            /* ★★★ WHY AN ICOM IS NOT RUNNING, in its own words — almost always the PREFLIGHT ("USB SEND is RTS
             *     … set it to OFF"). Its process wrote that into the radio's status file and exited; without
             *     this the setup page could only say "not running", and the owner would never learn which
             *     menu item to change. Keyed by serial; only Icoms, only while a status is on file. */
            {
                std::string ic;
                for (const auto& r : out.radios) {
                    if (r.driver != "icom") continue;
                    const RadioStatus st = radioStatusRead(r.serial);
                    if (!st.present || st.detail.empty()) continue;
                    ic += std::string(ic.empty() ? "" : ",") + "\"" + jsonEscape(r.serial) + "\":\"" + jsonEscape(st.detail) + "\"";
                }
                const size_t close = j.rfind('}');
                if (!ic.empty() && close != std::string::npos) j.insert(close, ",\"icomStatus\":{" + ic + "}");
            }
            /* ★★ V12 AND WHY A USRP IS NOT RUNNING — the clone that needs its maker's FPGA image ("upload
             *    usrp_b210_fpga.bin in Setup → this radio"), another program holding it: the radio's process wrote it
             *    into the status file (usrp_source.cpp words it for the owner); the USRP card shows it. */
            /*  ★★★ b101 …AND AN RX888 THE SAME WAY (rx888Status): above all the USB link check — "This RX888 is connected at
             *  USB 2 speed … plug it into a USB 3 port" (vibe_rx888_caps.h linkVerdict) — which its process writes here and
             *  the RX888 card shows, or the owner would see only "not running". */
            for (const char* drvKey : {"usrp", "rx888"}) {
                std::string us;
                for (const auto& r : out.radios) {
                    if (r.driver != drvKey) continue;
                    const RadioStatus st = radioStatusRead(r.serial);
                    if (!st.present || st.detail.empty()) continue;
                    us += std::string(us.empty() ? "" : ",") + "\"" + jsonEscape(r.serial) + "\":\"" + jsonEscape(st.detail) + "\"";
                }
                const size_t close = j.rfind('}');
                if (!us.empty() && close != std::string::npos) j.insert(close, std::string(",\"") + drvKey + "Status\":{" + us + "}");
            }
            /* ★★★ V12 WHAT EACH RADIO CAN DO (vibe_radio_caps.h, Stuart 2026-11-05: "we shouldnt be offering modes etc
             *     that cannot be run on that radio"). From its CONFIG, so the door answers for a radio that is paused or
             *     not running — the usual case while setting one up. Keyed by serial, beside icomStatus; the page prefers
             *     the running radio's own `caps` (GET /vibeserver/hardware) when it has one. Bounded: one small object
             *     per configured radio, behind the same admin gate as the rest of this answer. */
            {
                std::string rc;
                for (const auto& r : out.radios) {
                    if (r.serial.empty() || r.driver.empty()) continue;
                    const vibecaps::Facts f = vibecaps::factsFromConfig(r.driver, r.converterOffsetHz, r.converterInputLoHz,
                                                                        r.converterInputHiHz, r.autoDirectSampling,
                                                                        r.directSampling, r.label);
                    rc += std::string(rc.empty() ? "" : ",") + "\"" + jsonEscape(r.serial) + "\":" + vibecaps::toJson(vibecaps::compute(f));
                }
                const size_t close = j.rfind('}');
                if (!rc.empty() && close != std::string::npos) j.insert(close, ",\"radioCaps\":{" + rc + "}");
            }
            return j;
        },
        [](const std::string& json, std::string& err) -> bool {
            // ★★★ RE-READ BEFORE WRITING, ALWAYS. There are now several writers: this process,
            //     every OTHER radio's process (each persists its own gain when an admin changes
            //     it), and the TUI. Writing back a copy loaded at startup would silently revert
            //     whatever another radio had saved in the meantime — the same read-modify-write
            //     race the TUI already learned about, multiplied by the number of radios.
            vsconfig::ServerConfig next;
            std::string ignored;
            if (!vsconfig::loadServer(g_configPath, next, ignored)) next = g_serverConfig;
            /* ★★★ b101 THE FILE AS IT WAS, before this save — what live_settings.h compares against to decide whether the
             *  save needs a restart at all (Stuart 2026-12-03: an antenna edit restarted the RX888 and moved its tunnel). */
            vsconfig::ServerConfig before = next;
            if (!vsconfig::fromJson(json, next, err)) return false;
            /* ★ The question ("dryRun") is not a setting. fromJson keeps every key it does not know (so a downgrade keeps
             *  V12's settings), so it is dropped from both sides — never written, never mistaken for a change.
             *  ★★ "restart" is LEFT ALONE, deliberately: every "Apply" since keepUnknown has written "restart": true into
             *     config.json, and the app's Icom card (src/components/IcomSetupCard.tsx, already in the stores) posts the
             *     GET's answer back — so that stray key is what has been asking for its restart. Removing it here would
             *     quietly turn an installed app's Icom save into a per-tab save. Harmless where it is. */
            for (auto* c : { &before, &next })
                c->unknownKeys.erase(std::remove_if(c->unknownKeys.begin(), c->unknownKeys.end(), [](const auto& kv) {
                    return kv.first == "dryRun"; }), c->unknownKeys.end());
            const bool dryRun = json.find("\"dryRun\":true") != std::string::npos || json.find("\"dryRun\": true") != std::string::npos;
            /* ★★★ A BLANK NAME MEANS "THE NAME IT HAD BEFORE ANYBODY CHANGED IT". The radio's
             *  `label` is what listeners see, and until now it could only be changed by editing
             *  config.json by hand (Kiko did, 2026-09-27). The setup page now edits it, and clearing
             *  the box must not leave a radio called nothing: it is refilled from the device's OWN
             *  current name, exactly as first detection names it. That also cures the other half of
             *  Kiko's report — the label was cached at first detection, so renaming the dongle's
             *  EEPROM never reached listeners; clearing the name now picks the new one up.
             *  ★ Display only: nothing here touches the hardware.
             *  ★ Enumerates ONLY when a label actually came back blank, so an ordinary save never
             *    walks the USB bus under a running radio. */
            {
                bool anyBlank = false;
                for (const auto& r : next.radios)
                    if (r.label.find_first_not_of(" \t") == std::string::npos) { anyBlank = true; break; }
                if (anyBlank) {
                    const auto found = vibe::detectRadios();
                    for (auto& r : next.radios) {
                        if (r.label.find_first_not_of(" \t") != std::string::npos) continue;
                        r.label.clear();
                        for (const auto& d : found)
                            if (d.driver == r.driver && !r.serial.empty() && d.serial == r.serial) {
                                r.label = d.name; break;
                            }
                        // ★ Not attached right now: fall back to what every reader already falls back
                        //   to (`r.label.empty() ? r.driver : r.label`), stated rather than left blank.
                        if (r.label.empty()) r.label = r.driver;
                    }
                }
            }

            // ★★ A RESTART IS ASKED FOR, NOT ASSUMED. The setup page saves a tab at a time — and a
            //    tab save that bounced every listener off the OTHER radios would make the page
            //    unusable. "Save and reboot server" sends restart=1; per-tab saves do not, and the
            //    page says the change applies on the next restart.
            bool wantRestart = json.find("\"restart\":true") != std::string::npos
                            || json.find("\"restart\": true") != std::string::npos;
            if (wantRestart) next.configured = true;
            /* ★★★ THE POCKET BOX MAY NOT FINISH SETUP WITHOUT ITS OWN SECURED HOTSPOT. Setup is what
             *  ends the OPEN "VibeServer" hotspot's reason to exist — and with no fallback hotspot
             *  saved, a box out of range of every network would have nowhere to go but back to an
             *  open one, now serving a configured receiver to anyone nearby. Refused HERE, not only
             *  in the page, because the rule belongs to the box (the same "enforce at the save"
             *  rule as the PIN collision). Only when the root service has SAID there is none: a
             *  missing state file must never block a save. */
            if (wantRestart && vibepocket::enabled()) {
                const auto ps = vibepocket::readState();
                // ★★ Not on a box with NO Wi-Fi (a Pi 2 on Ethernet, 2026-10-13): there is no hotspot to set, and
                //    demanding one would leave it unable ever to finish setup.
                if (ps.present && ps.hasWifi && !ps.apSet) {
                    err = "set this box's own hotspot name and password first (the Wi-Fi card) — "
                          "it is where the box goes when none of your networks is in range";
                    return false;
                }
            }

            /* ★★ V12 BACKGROUND DECODING IS REFUSED AT THE SAVE, IN WORDS — overlapping profiles named, a VFO the radio
             *  cannot see around its centre at its sample rate (vibe_bgdecode.h validate). The rule belongs to the box,
             *  not to the page (the PIN-collision rule): a hand-edited post meets the same wall. */
            /* ★★ A SINGLE-RADIO box caps a profile at its decoder slots (Stuart, 2026-10-22) — nothing competes for them
             *  there; on a multi-radio box background takes whatever is free, listeners first (BgRegistry). Counted as the
             *  setup page counts its radio tabs: the enabled radios. */
            /* ★★ V12 THE USRP's OWNER OPTIONS ARE REFUSED AT THE SAVE IN WORDS when their SHAPE is wrong (a name VibeServer
             *  does not know, an impossible bandwidth). Whether THIS radio has the choice is the radio's to say at open —
             *  the save may be for a radio that is not running — and a refusal there reaches its status (optionsNote). */
            for (const auto& r : next.radios) {
                if (r.driver != "usrp") continue;
                vibe::usrpcaps::Options uo;
                uo.clock = r.usrpClock; uo.time = r.usrpTime; uo.rxBwHz = r.usrpRxBw;
                const std::string ue = vibe::usrpcaps::validateSaved(uo);
                if (!ue.empty()) { err = (r.label.empty() ? r.driver : r.label) + " \xe2\x80\x94 " + ue; return false; }
            }
            int enabledRadios = 0;
            for (const auto& r : next.radios) if (r.enabled) ++enabledRadios;
            const int slotCap = enabledRadios <= 1 ? (next.decoderMax > 0 ? next.decoderMax : LocalSdrShim::decoderDefaultMax()) : 0;
            vibe::bg::installBandSpan();   // ★ V12: a Band spots VFO is checked against its band's real span
            for (const auto& r : next.radios) {
                if (r.bgDecode.empty()) continue;
                if (!r.bgMode.empty()) continue;   // ★★★ b100 a whole-radio background mode: the manual profiles never run (Stuart 11-29)
                vibe::bg::Config bc; std::string be;
                const double rate = r.mode == vsconfig::Mode::LockedRange && r.lockRate > 0 ? r.lockRate : r.rate;
                // ★ A locked radio's window never moves: no RF centre of its own, VFOs inside the lock. And the single-radio
                //   cap applies only where nothing competes for the slots — not while listeners keep background running
                //   (keepInRange), and not on a locked radio (it runs during listeners too).
                const bool locked = r.mode == vsconfig::Mode::LockedRange && r.lockFreq > 0;
                const bool parsed = vibe::bg::parse(r.bgDecode, bc, be);
                const int cap = (!parsed || bc.keepInRange || locked) ? 0 : slotCap;
                // ★★ V12 2026-10-25: an ISM profile only where the radio reaches an ISM band at all — by its driver, as the
                //    setup page offers it (the HF+ tops out near 260 MHz; an Icom is a transceiver's audio).
                const bool ismOk = r.driver != "airspyhf" && r.driver != "icom";
                // ★★ V12 2026-10-27: an NDB skimmer VFO only where the radio reaches LF — an HF+ or an RSP, an RTL only with
                //    direct sampling on or automatic (the same rule as the mode's own capability, vsNdbReach).
                const bool rtlLike = r.driver != "airspyhf" && r.driver != "sdrplay" && r.driver != "icom" && r.driver != "hackrf" && r.driver != "airspy" && r.driver != "usrp"
                                     && r.driver != "rx888";
                // ★ V12 RX888: direct sampling from 0 Hz — LF is its home ground
                const bool ndbOk = r.driver == "airspyhf" || r.driver == "sdrplay" || r.driver == "rx888" || (rtlLike && (r.autoDirectSampling || r.directSampling > 0));
                // ★★ V12 2026-11-02: an AIS profile only where the radio reaches 162 MHz (vsAisReach: not an HF+, not an Icom)
                const bool aisOk = r.driver != "airspyhf" && r.driver != "icom";
                if (!parsed || !vibe::bg::validate(bc, rate, be, cap, locked ? r.lockFreq : 0, ismOk, ndbOk, aisOk)) {
                    err = (r.label.empty() ? r.driver : r.label) + " \xe2\x80\x94 " + be;
                    return false;
                }
            }
            // ★★ V12 beta96 sharing ADS-B with flight trackers: a wrong host, port or UUID is refused in words, never half-applied
            for (const auto& r : next.radios) {
                if (r.adsbFeed.empty()) continue;
                vibe::beast::Config fc; std::string fe;
                if (!vibe::beast::parseConfig(r.adsbFeed, fc, fe)) { err = (r.label.empty() ? r.driver : r.label) + " \xe2\x80\x94 " + fe; return false; }
            }
            // ★★ beta96 the server-level ones: refused in words, never half-applied
            { vibe::beast::Config fc; std::string fe;
              if (!vibe::beast::parseConfig(next.adsbShare, fc, fe)) { err = "Share ADS-B with flight trackers \xe2\x80\x94 " + fe; return false; } }
            { std::vector<vibe::feeds::SourceCfg> fv; std::string fe;
              if (!vibe::feeds::parseSources(next.aircraftFeeds, fv, fe)) { err = "Aircraft feeds \xe2\x80\x94 " + fe; return false; } }
            // ★★★ b97 the background priority list has its own card and its own save (sdr-change "bgorder"): a settings save
            //     from a page (or an app) that never saw the key must not put the default back — the file's copy stays.
            { vsconfig::ServerConfig disk; std::string de; if (vsconfig::loadServer(g_configPath, disk, de)) next.bgPriority = disk.bgPriority; }
            /* ★★★ b101 DOES THIS SAVE NEED A RESTART AT ALL? (live_settings.h — Stuart 2026-12-03: "saving a setting that
             *  doesn't touch the radio must NOT restart the radio process".) Only a field the running server cannot take
             *  live restarts it; everything on the whitelist is applied below and by the other processes' config watch.
             *  ★ A per-tab save ("Save radio settings") never restarts; if IT changed a restart field, the change waits in
             *    a marker beside config.json, and the next "Apply" restarts for it even when that save itself is live. */
            const vslive::Verdict verdict = vslive::classify(before, next);
            const std::string pendingPath = g_configPath + ".restart-pending";
            /* ★★★ b101 AND WHAT IT MUST REACH (restart_target.h): one radio's process, or the whole server. The marker a
             *  per-tab save leaves carries its targets too ("@radio <serial>" / "@whole"); an older marker means whole. */
            vsrestart::Plan plan = vsrestart::plan(before, next);
            std::vector<std::string> pendingWhy;
            bool pendingHad = false;
            {
                std::string text;
                if (FILE* pf = std::fopen(pendingPath.c_str(), "r")) {
                    pendingHad = true;
                    char buf[512]; size_t n;
                    while ((n = std::fread(buf, 1, sizeof buf, pf)) > 0 && text.size() < 16384) text.append(buf, n);
                    std::fclose(pf);
                }
                if (pendingHad) { vsrestart::Plan owed; vsrestart::decodePending(text, owed, pendingWhy); vsrestart::merge(plan, owed); }
            }
            if (plan.whole) plan.radios.clear();
            std::vector<std::string> why = verdict.why;
            for (const auto& w : pendingWhy) { bool dup = false; for (const auto& x : why) dup = dup || x == w; if (!dup) why.push_back(w); }
            bool restartNeeded = verdict.restart || pendingHad;
            if (restartNeeded && !plan.any()) plan.whole = true;   // ★ never "restart" with nothing to restart
            /* ★ Who does what, from THIS process: the door, a radio behind the door, or a one-process server's one process.
             *  A target radio that no process serves (paused, not set up) has nobody to ask — it starts with the change. */
            const bool behindDoor = !g_amFrontDoor.load() && !g_myRadioSerial.empty() && vsconfig::needsFrontDoor(before);
            vsrestart::Steps steps = vsrestart::steps(plan, g_amFrontDoor.load(), behindDoor, g_myRadioSerial);
            {
                std::vector<std::string> served;
                for (const auto& r : next.radios) if (r.enabled && r.configured && !r.serial.empty()) served.push_back(r.serial);
                steps.askRadios.erase(std::remove_if(steps.askRadios.begin(), steps.askRadios.end(), [&](const std::string& s) {
                    return std::find(served.begin(), served.end(), s) == served.end(); }), steps.askRadios.end());
            }
            /* ★ Only radios nobody serves were changed (paused, not set up): there is no process to restart — each takes the
             *  change when it next starts. Nothing to warn about, nothing owed. */
            const bool nobodyRuns = restartNeeded && !plan.whole && !steps.restartSelf && !steps.askDoor && steps.askRadios.empty();
            if (nobodyRuns) {
                restartNeeded = false;
                if (!dryRun) ::unlink(pendingPath.c_str());
            }
            const auto whyJson = [&]() {
                std::string j = "[";
                for (size_t i = 0; i < why.size(); i++) j += (i ? ",\"" : "\"") + jsonEscape(why[i]) + "\"";
                return j + "]";
            };
            const char* scope = !restartNeeded ? "none" : steps.radiosOnly ? "radios" : "server";
            /* ★★ THE QUESTION BEFORE THE SAVE: "would this restart, and who would it disconnect?" — the page asks it with
             *  dryRun and says so to the owner BEFORE anything is written. Nothing is saved or applied here.
             *  ★ b101: the listeners of what WILL restart — that radio's, not every radio's, when only one restarts. */
            if (dryRun) {
                LocalSdrShim::setConfigSaveOutcome(std::string("{\"ok\":true,\"dryRun\":true,\"restart\":") + (restartNeeded ? "true" : "false")
                    + ",\"why\":" + whyJson() + ",\"listeners\":" + std::to_string(restartNeeded ? listenersARestartWouldDrop(plan) : 0)
                    + ",\"scope\":\"" + scope + "\""
                    + ",\"frontDoor\":" + (g_amFrontDoor.load() ? "true" : "false") + "}");
                return true;
            }
            if (wantRestart && !restartNeeded) {
                wantRestart = false;
                std::printf("VibeServer: settings saved and applied live \xe2\x80\x94 nothing in them needs a restart, so nobody is disconnected\n");
            }
            if (!wantRestart && verdict.restart && !nobodyRuns) {
                // ★ Kept for the next "Apply": what this per-tab save changed that only a restart applies, and what it reaches.
                if (FILE* pf = std::fopen(pendingPath.c_str(), "w")) { std::fputs(vsrestart::encodePending(plan, why).c_str(), pf); std::fclose(pf); }
            }
            if (wantRestart) ::unlink(pendingPath.c_str());   // ★ this restart applies it
            if (!vsconfig::saveServer(g_configPath, next, err)) return false;
            g_serverConfig = next;
            // ★★ V12 the gallery is the machine's — every process applies it from the saved file.
            LocalSdrShim::setGallery(vsGalleryDir(), next.galleryMb, next.galleryPublic, next.gallerySaveLive);
            LocalSdrShim::setCommunityMap(next.communityMap);   // ★★ V12 beta94 the community map (the radios re-read the file)
            LocalSdrShim::setLandingLinks(next.landingLinks, next.landingLinksWhere);   // ★★ V12 beta98 maps + gallery on the landing / directory
            LocalSdrShim::setAirSeaViewers(next.mapViewers, next.mapTimeMin);   // ★★ V12 beta96 the standalone AIR & SEA map's limits, live
            LocalSdrShim::setGalleryLiveViewers(next.galleryLiveViewers);   // ★★ b101 LIVE NOW's limit, live
            LocalSdrShim::setCommunityModesOff(next.communityOff);
            if (g_amFrontDoor.load()) applyCommunityDoorRadios(next);   // ★★ beta95 a radio's modes changed: the door's feed follows
            /* ★★ beta96 follow-up (docs/v12/FEED-TEST.md): the door OWNS the server-level aircraft feeds, and owns no radio, so
             *  the per-radio block below never reaches it — apply them here, at once (the config watch is the backstop). */
            if (g_amFrontDoor.load()) applyAircraftFeeds(next, true);
            LocalSdrShim::setGalleryRedact(gallerySerials(next));
            applySpotReporting(next, nullptr);   // ★ V12 beta90 PSK Reporter: the front door's own process (the radios re-read the file)
            // ★★ THE LISTING FOLLOWS THE SAVE. Without this the switch wrote the file and changed
            //    nothing until a restart — the same trap the gain settings fell into above, and
            //    an owner turning public listing OFF would have stayed listed for as long as the
            //    server kept running.
            if (g_applyDirectory) g_applyDirectory(next, true);

            // Keep this process's own view in step, so the page does not show stale values back.
            /* ★★★ AND APPLY WHAT CAN BE APPLIED, NOW (applyRadioLive — the gain rules, the aerial, the landing, background
             *  decoding …). ★★ b101: on a one-process server too — the PRIMARY radio is this process there (see "WHICH
             *  RADIO AM I?" in main); until now only background decoding reached it live. The other processes take the
             *  same from the file (the config watch in the main loop). */
            {
                const vsconfig::RadioConfig* mine = liveRadioOf(next, g_amFrontDoor.load());
                // ★ adopt (this process's whole view follows the file) where it always did — a radio matched by serial; a
                //   one-process server keeps reporting the values it is running with, as before, and takes the live ones.
                if (mine) applyRadioLive(next, *mine, !g_myRadioSerial.empty());
                applyServerLive(next, mine);
            }
            if (next.configured) LocalSdrShim::setConfigured(true);
            // ★★★ LET THE ANSWER GET OUT FIRST. Restarting is requested from inside the HTTP
            //     handler, and the main loop can act on it before the reply has finished crossing
            //     the network — on a self-restart (no systemd) execv() replaces the process and
            //     drops every socket instantly. The save SUCCEEDS and the browser sees a dead
            //     connection, so the page reports "Could not reach the server" about a change it
            //     just made. It works from curl on the machine itself and fails for the same
            //     server over Tailscale, which is the shape of a flush race, not a logic error
            //     (tgcfabian, 2026-08-09).
            // ★ A deadline rather than a sleep: the handler must return promptly so the response is
            //   written at all, and the main loop simply waits until this moment to act.
            /* ★★★ b101 RESTART WHAT NEEDS IT, NOTHING ELSE (restart_target.h). A radio-only change: that radio's process is
             *  asked (its request file) and restarts itself — the door, the other radios and the listing stay up. The whole
             *  server: this process exits (the door's exit takes the radios with it), or — a radio's page — the door is
             *  asked. Each radio's instance is read FIRST, so the page can wait for a NEW one, as it does for the door. */
            std::string waitJson = "[";
            if (wantRestart) {
                const std::string whyLine = [&] { std::string t; for (const auto& w : why) t += (t.empty() ? "" : ", ") + w; return t; }();
                std::printf("VibeServer: this save needs a restart (%s) \xe2\x80\x94 %s\n", whyLine.c_str(),
                            steps.radiosOnly ? "only the radio it changed restarts" : "the whole server restarts");
                const std::string dir = handoffDir();
                if (!steps.askRadios.empty()) {
                    const auto peers = vsBenchPeers();
                    bool first = true;
                    for (const auto& serial : steps.askRadios) {
                        std::string inst;
                        for (const auto& pr : peers) if (pr.serial == serial) {
                            std::string body;
                            if (vsLocalHttp("GET", pr.port, "/vibeserver.json", body, 2000) == 200) inst = vibe::benchquiet::jsonStr(body, "instance");
                        }
                        if (vsrestart::writeRequest(dir, serial, why)) {
                            std::printf("VibeServer: asked radio %s to restart to apply it\n", serial.c_str());
                            waitJson += std::string(first ? "" : ",") + "{\"id\":\"" + jsonEscape(vsconfig::radioId(serial))
                                      + "\",\"instance\":\"" + jsonEscape(inst) + "\"}";
                            first = false;
                        } else {
                            std::fprintf(stderr, "VibeServer: could not ask radio %s to restart (%s) \xe2\x80\x94 it applies the change at its next start\n",
                                         serial.c_str(), dir.empty() ? "no runtime directory" : dir.c_str());
                        }
                    }
                }
                if (steps.askDoor) {
                    if (vsrestart::writeRequest(dir, "", why)) std::printf("VibeServer: asked the front door to restart the server to apply it\n");
                    else { std::fprintf(stderr, "VibeServer: could not reach the front door's restart request \xe2\x80\x94 restarting this radio instead\n");
                           steps.restartSelf = true; }
                }
                if (steps.restartSelf) {
                    g_restartNotBefore.store(nowMonoSecs() + 1.5);
                    g_restartRequested.store(true);
                }
            }
            waitJson += "]";
            // ★★ b101 SAY WHAT HAPPENED: restart or live, and — for a per-tab save — whether a restart is still owed.
            //    scope "radios" = the door stays up; `radios` = which to wait for (their /r/<id>/vibeserver.json instance),
            //    `self` = this process restarts too.
            LocalSdrShim::setConfigSaveOutcome(std::string("{\"ok\":true,\"restart\":") + (wantRestart ? "true" : "false")
                + ",\"live\":" + (wantRestart ? "false" : "true")
                + ",\"pending\":" + (!wantRestart && restartNeeded ? "true" : "false")
                + ",\"scope\":\"" + (wantRestart ? scope : "none") + "\""
                + ",\"radios\":" + waitJson
                + ",\"self\":" + (wantRestart && steps.restartSelf ? "true" : "false")
                + ",\"why\":" + whyJson() + "}");
            return true;
        });

    // ── ★★★ RADIOS THAT HAVE GONE, RADIOS THAT HAVE ARRIVED (Stuart, 2026-10-04) ───────────────
    // The setup page asks on load and on "Check again" — ON DEMAND ONLY. Never a timer, never a
    // hotplug loop: repeated USB probing has disturbed running radios before, and the owner looking
    // at the page is the only moment the answer is wanted.
    //
    // ★★★ THE NOTICES, AND WHO GETS WHICH:
    //   • "missing" (alarm, tab highlighted) — PROVABLY absent from the bus, released or not; or NOT
    //     set to be released and the bus cannot tell unplugged from held — nothing else should be
    //     holding it, so it is unplugged or it has failed.
    //       variant "absent" = provably not on the bus; "failed" = on the bus or unknowable, and
    //       not opening — the page adds "or the radio may have failed".
    //   • "soft" (notice, no highlight) — set to be released when idle AND the bus cannot say
    //     whether it is unplugged or lent. Another program may well have it.
    //   • "inuse" — KNOWN to be held elsewhere (named on the bus, would not open). Never called
    //     unplugged (Stuart's hard rule). Release ON: a plain line, it is on loan. Release OFF: a
    //     problem to fix — something else took it, and VibeServer cannot serve it.
    // ★ A radio whose process is running has no status file at all, released or not — so a radio
    //   lent out while VibeServer stays up never appears here in the first place.
    LocalSdrShim::setSdrChangeHandlers(
        []() -> std::string {
#if defined(__APPLE__)
            /* ★★ ON A MAC THE APP'S OWN WINDOW MANAGES THE RADIOS (Stuart, 2026-10-04: "the mac is a gui so
             *  this isnt really needed for that"). Its rescan + Start already adds them, and its writeConfig
             *  re-adds any attached radio a browser Remove took out — two managers would fight. Only the
             *  display order stays, which the app does not offer. */
            return "{\"managedByApp\":true}";
#endif
            vsconfig::ServerConfig srv; std::string err;
            if (!vsconfig::loadServer(g_configPath, srv, err)) srv = g_serverConfig;
            const auto detected = vibe::detectRadios();
            const int rspListed = rspListedIn(detected);   // ★ straight after the enumeration it describes
            const auto bus = vibe::usbBusCounts();
            auto label = [](const vsconfig::RadioConfig& r) { return r.label.empty() ? r.driver : r.label; };

            std::string missing, paused, found;
            auto add = [](std::string& list, const std::string& item) { list += (list.empty() ? "" : ",") + item; };
            std::vector<std::string> absentSerials;   // ★ the ONLY radios a Replace may point at
            for (size_t i : vsconfig::displayOrder(srv)) {
                const auto& r = srv.radios[i];
                if (r.serial.empty()) continue;
                const std::string head = "{\"serial\":\"" + jsonEscape(r.serial) + "\",\"driver\":\""
                                       + jsonEscape(r.driver) + "\",\"label\":\"" + jsonEscape(label(r)) + "\""
                                       + ",\"release\":" + (r.releaseWhenIdle ? "true" : "false");
                if (!r.enabled) {
                    const auto p = radioPresence(srv, r, detected, bus);
                    if (p == vibe::Presence::Absent) absentSerials.push_back(r.serial);
                    add(paused, head + ",\"presence\":\"" + vibe::presenceName(p) + "\"}");
                    continue;
                }
                if (!r.configured) continue;              // not served: no process, nothing to miss
                const RadioStatus st = radioStatusRead(r.serial);
                if (!st.present) continue;                // its process opened the radio: all well
                vibe::Presence p;
                if (st.state == "busy") {
                    // ★ KNOWN another program's (its process proved it from the bus) — while fresh.
                    if (!radioStatusInUseFresh(st)) continue;
                    p = vibe::Presence::Busy;
                } else {
                    p = radioPresence(srv, r, detected, bus);
                    if (p == vibe::Presence::Attached) {
                        if (st.state == "notfound") continue; // back on the bus; its process takes it next
                        // ★ Named but would not open: another program's only if the bus proves it.
                        p = radioKnownInUse(srv, r, bus, false) ? vibe::Presence::Busy
                                                                : vibe::Presence::Uncertain;
                    } else if (p == vibe::Presence::Uncertain && radioKnownInUse(srv, r, bus, false, rspListed)) {
                        p = vibe::Presence::Busy;
                    }
                }
                /* ★★★ KNOWN TO BE IN SOMEONE ELSE'S HANDS → "inuse", whatever the release setting.
                 *  An owner experimenting over SSH can leave another app running that grabs the dongle
                 *  at boot before VibeServer does (Stuart, 2026-10-04) — they need telling. With
                 *  release OFF it is worded as a problem to fix; with release ON it is a plain line. */
                std::string notice;
                if (p == vibe::Presence::Busy)          notice = "inuse";
                else if (p == vibe::Presence::Absent)   notice = "missing";
                else if (!r.releaseWhenIdle)            notice = "missing";   // nothing else should have it
                else                                    notice = "soft";      // released + cannot tell
                if (p == vibe::Presence::Absent) absentSerials.push_back(r.serial);
                add(missing, head + ",\"presence\":\"" + vibe::presenceName(p) + "\",\"notice\":\"" + notice
                           + "\",\"variant\":\"" + (p == vibe::Presence::Absent ? "absent" : "failed")
                           + "\",\"since\":" + std::to_string(st.since)
                           + ",\"detail\":\"" + jsonEscape(st.detail) + "\"}");
            }
            // ── New radios: attached, named, and not in the config ───────────────────────────
            for (size_t k = 0; k < detected.size(); k++) {
                const auto& d = detected[k];
                if (d.serial.empty()) continue;           // cannot be identified, so cannot be adopted
                int same = 0; bool firstOfSerial = true;
                for (size_t m = 0; m < detected.size(); m++)
                    if (detected[m].serial == d.serial) { same++; if (m < k) firstOfSerial = false; }
                if (!firstOfSerial) continue;
                // ★★ RTL EEPROM COLLISIONS: two dongles answering to one serial cannot both be
                //    adopted, and guessing which settings belong to which is how a locked range
                //    lands on the wrong receiver. Say so; the page points at "Change this dongle's
                //    serial" rather than offering ADD or REPLACE.
                const bool collides = same > 1;
                bool known = false;
                for (const auto& r : srv.radios) if (r.serial == d.serial) { known = true; break; }
                if (known && !collides) continue;
                std::string repl;
                if (!collides)
                    for (size_t i : vsconfig::displayOrder(srv)) {
                        const auto& r = srv.radios[i];
                        if (r.driver != d.driver) continue;
                        if (std::find(absentSerials.begin(), absentSerials.end(), r.serial) == absentSerials.end()) continue;
                        add(repl, "{\"serial\":\"" + jsonEscape(r.serial) + "\",\"label\":\"" + jsonEscape(label(r))
                                  + "\",\"paused\":" + (r.enabled ? "false" : "true") + "}");
                    }
                add(found, "{\"serial\":\"" + jsonEscape(d.serial) + "\",\"driver\":\"" + jsonEscape(d.driver)
                           + "\",\"name\":\"" + jsonEscape(d.name) + "\",\"collides\":" + (collides ? "true" : "false")
                           + ",\"replace\":[" + repl + "]}");
            }
            return "{\"busOk\":" + std::string(bus.ok ? "true" : "false")
                 + ",\"missing\":[" + missing + "],\"paused\":[" + paused + "],\"found\":[" + found + "]}";
        },
        [](const std::string& body, int& status) -> std::string {
            auto field = [&](const char* key) {
                const std::string k = std::string("\"") + key + "\"";
                size_t a = body.find(k);
                if (a == std::string::npos) return std::string();
                a = body.find(':', a + k.size());
                if (a == std::string::npos) return std::string();
                a = body.find('"', a);
                if (a == std::string::npos) return std::string();
                const size_t b = body.find('"', a + 1);
                return b == std::string::npos ? std::string() : body.substr(a + 1, b - a - 1);
            };
            auto fail = [&](int code, const std::string& why) {
                status = code;
                return "{\"error\":\"" + jsonEscape(why) + "\"}";
            };
            const std::string action = field("action");
            const std::string serial = field("serial");
            const std::string newSerial = field("newSerial");
            /* ★★ V12 beta96 ADD AN "ADS-B BEAST FEED (from another receiver)" RADIO (Stuart 11-26): added by hand — nothing
             *  to detect. {"action":"addbeast","beastIn":"host:port","label":"…"} → a radio entry of its own, driver "beast",
             *  serial beast-N, served at once (the restart). Allowed on every platform: it is not hardware. */
            /* ★★ beta96 FEEDS ARE NOT RADIOS (Stuart 11-26): "addbeast" from an older page or app now adds a SERVER-LEVEL
             *  source (Beast, connect, ADS-B) — no radio entry, no restart. "beastaddr" (a feed radio's tab) is gone with the
             *  radios. */
            if (action == "addbeast") {
                std::string h; int bp = 0;
                std::string why;
                if (!vibe::beast::parseHostPort(field("beastIn"), h, bp, why)) return fail(400, why);
                vsconfig::ServerConfig next; std::string err;
                if (!vsconfig::loadServer(g_configPath, next, err)) next = g_serverConfig;
                std::string label = field("label");
                if (label.size() > 40) label.resize(40);
                std::vector<vibe::feeds::SourceCfg> v;
                if (!vibe::feeds::parseSources(next.aircraftFeeds, v, why)) return fail(400, why);
                for (const auto& x : v) if (x.dir == "connect" && x.host == h && x.port == bp) return std::string("{\"ok\":true,\"restart\":false}");
                if ((int)v.size() >= vibe::feeds::kMaxSources) return fail(400, "at most " + std::to_string(vibe::feeds::kMaxSources) + " aircraft feeds");
                vibe::feeds::SourceCfg n; n.fmt = "beast"; n.dir = "connect"; n.host = h; n.port = bp; n.label = "adsb"; n.name = label;
                v.push_back(n);
                next.aircraftFeeds = vibe::feeds::sourcesJson(v);
                if (!vsconfig::saveServer(g_configPath, next, err)) return fail(400, err);
                g_serverConfig = next;
                applyAircraftFeeds(next, g_amFrontDoor.load());
                return std::string("{\"ok\":true,\"restart\":false}");
            }
#if defined(__APPLE__)
            {   // ★ beta96 a Beast feed radio is not hardware the Mac app manages: pause, resume and remove it here like elsewhere
                bool beast = false;
                for (const auto& r : g_serverConfig.radios) if (r.serial == serial && r.driver == "beast") beast = true;
                /* ★★★ b104 and the BACKGROUND PRIORITY LIST is not a radio either (Stuart 12-13 on the M1 Air: the card said "Could
                 *  not read the priority list — radios on a Mac are added and removed in the VibeServer app"): bgstate / bgorder
                 *  were refused here since b97, so a Mac never had the card's list or its reorder. */
                /* ★★★ 12-18 FORGET is the Setup page's on every platform (Stuart: the TUI/app window is first run only). The
                 *  app re-adds an attached radio it does not find in the file as NOT SET UP on its next Start, and this
                 *  handler re-adds it at once — so the two agree: forgotten = back, fresh. */
                if (action != "order" && action != "bgstate" && action != "bgorder" && action != "forget" && action != "dabblocks"
                    && !(beast && (action == "remove" || action == "pause" || action == "resume")))
                    return fail(409, "radios on a Mac are added and removed in the VibeServer app");
            }
#endif

            // ★★★ RE-READ BEFORE WRITING — the same rule as the config save: other radio processes
            //     persist into this file, and a copy from startup would revert what they wrote.
            vsconfig::ServerConfig next; std::string err;
            if (!vsconfig::loadServer(g_configPath, next, err)) next = g_serverConfig;

            /* ★★★ b97-cpu-budget THE BACKGROUND PRIORITY LIST (vibe_bg_budget.h). "bgstate" = the card's read (the order, each
             *  row's live state across the box, the power words); "bgorder" = the owner's new order, saved to the file and
             *  to the live copy every radio process reads at its next health tick — no restart, nobody dropped. */
            /* ★★★ 12-18 THE DAB WINDOW'S MAP (Setup page, Range card, a DAB single-use radio): every Band III block with what
             *  THIS MACHINE has learnt about it — its grade (dab-quality.txt) and its multiplex's name (dab-ensembles.txt),
             *  both machine-wide, written by the live decode and the band scans — so the page can show where the
             *  multiplexes are and offer the window that holds the most of them. Read-only. */
            if (action == "dabblocks") {
                std::map<std::string, std::string> grade, mer, ens;
                if (FILE* f = std::fopen((vsDataDir() + "/dab-quality.txt").c_str(), "r")) {
                    char line[160];
                    while (std::fgets(line, sizeof line, f)) {
                        char nm[8] = {}, g[12] = {}; float m = 0, fib = 0; long long t = 0;
                        if (std::sscanf(line, "%7s %11s %f %f %lld", nm, g, &m, &fib, &t) == 5) {
                            grade[nm] = g; char b[16]; std::snprintf(b, sizeof b, "%.1f", m); mer[nm] = b; }
                    }
                    std::fclose(f);
                }
                if (FILE* f = std::fopen((vsDataDir() + "/dab-ensembles.txt").c_str(), "r")) {
                    char line[256];
                    while (std::fgets(line, sizeof line, f)) {
                        std::string ln(line);
                        while (!ln.empty() && (ln.back() == '\n' || ln.back() == '\r')) ln.pop_back();
                        const size_t sp = ln.find(' ');
                        if (sp == std::string::npos || sp == 0) continue;
                        std::string label = ln.substr(sp + 1);
                        if (label.size() > 64) label.resize(64);
                        ens[ln.substr(0, sp)] = label;
                    }
                    std::fclose(f);
                }
                std::string j = "{\"blocks\":[";
                for (size_t i = 0; i < vibedab::kBandIIICount; ++i) {
                    const std::string nm = vibedab::kBandIII[i].name;
                    j += std::string(i ? "," : "") + "{\"b\":\"" + nm + "\",\"hz\":" + std::to_string(vibedab::kBandIII[i].centreHz);
                    if (grade.count(nm)) j += ",\"g\":\"" + jsonEscape(grade[nm]) + "\",\"mer\":" + mer[nm];
                    if (ens.count(nm)) j += ",\"name\":\"" + jsonEscape(ens[nm]) + "\"";
                    j += "}";
                }
                return j + "]}";
            }
            if (action == "bgstate") return LocalSdrShim::bgPriorityJson();
            if (action == "bgorder") {
                std::string ids;
                const size_t a = body.find("\"order\"");
                const size_t lb = a == std::string::npos ? a : body.find('[', a);
                const size_t rb = lb == std::string::npos ? lb : body.find(']', lb);
                if (rb == std::string::npos) return fail(400, "no order given");
                const std::string arr = body.substr(lb + 1, rb - lb - 1);
                if (arr.size() > 16000) return fail(400, "too long");
                for (size_t p = arr.find('"'); p != std::string::npos; ) {
                    const size_t q = arr.find('"', p + 1);
                    if (q == std::string::npos) break;
                    const std::string one = arr.substr(p + 1, q - p - 1);
                    if (!one.empty() && one.find(',') == std::string::npos) ids += (ids.empty() ? "" : ",") + one;
                    p = arr.find('"', q + 1);
                }
                next.bgPriority = vibe::bg::budget::parseOrder(ids).str();
                if (!vsconfig::saveServer(g_configPath, next, err)) return fail(400, err);
                g_serverConfig = next;
                LocalSdrShim::setBgPriority(next.bgPriority, true);
                return LocalSdrShim::bgPriorityJson();
            }
            if (action == "order") {
                // ★ Display only: /vibeserver/radios re-reads the file on every request, so the new
                //   order is live at once — no restart, nobody dropped.
                std::vector<std::string> serials;
                const size_t a = body.find("\"order\"");
                const size_t lb = a == std::string::npos ? a : body.find('[', a);
                const size_t rb = lb == std::string::npos ? lb : body.find(']', lb);
                if (rb == std::string::npos) return fail(400, "no order given");
                const std::string arr = body.substr(lb + 1, rb - lb - 1);
                for (size_t p = arr.find('"'); p != std::string::npos; ) {
                    const size_t q = arr.find('"', p + 1);
                    if (q == std::string::npos) break;
                    serials.push_back(arr.substr(p + 1, q - p - 1));
                    p = arr.find('"', q + 1);
                }
                if (serials.size() > 64) return fail(400, "too many radios");
                if (!vsconfig::setDisplayOrder(next, serials, err)) return fail(400, err);
                if (!vsconfig::saveServer(g_configPath, next, err)) return fail(400, err);
                g_serverConfig = next;
                return "{\"ok\":true,\"restart\":false}";
            }

            if (!vsconfig::validSerial(serial)) return fail(400, "that is not a usable serial");
            std::string newDriver, newLabel;
            const vsconfig::RadioConfig* target = nullptr;
            for (const auto& r : next.radios) if (r.serial == serial) { target = &r; break; }
            const bool wasServed = target && target->enabled && target->configured;

            /* ★★★ 12-18 FORGET THIS RADIO: its entry goes, and if it is still attached it is added straight back as a NEW
             *  radio — NOT SET UP, the driver's defaults — so its tab is there to set up fresh. "Attached" = the bus lists
             *  it now, or it was on air a moment ago (a running radio's driver may not list a device it holds itself). */
            if (action == "forget") {
                if (!target) return fail(400, "no radio with that serial is set up here");
                const std::string oldDriver = target->driver;
                std::string aDrv, aName; int same = 0;
                for (const auto& d : vibe::detectRadios())
                    if (d.serial == serial) { same++; aDrv = d.driver; aName = d.name; }
                if (!vsconfig::applySdrChange(next, "remove", serial, "", "", "", err)) return fail(400, err);
                bool back = false;
                if (same == 1 || (same == 0 && wasServed && oldDriver != "beast")) {
                    std::string e2;
                    back = vsconfig::applySdrChange(next, "add", serial, "", same == 1 ? aDrv : oldDriver, aName, e2);
                }
                if (!vsconfig::saveServer(g_configPath, next, err)) return fail(400, err);
                g_serverConfig = next;
                radioForgetFiles(serial);
                if (g_applyDirectory) g_applyDirectory(next, true);
                if (wasServed) { g_restartNotBefore.store(nowMonoSecs() + 1.5); g_restartRequested.store(true); }
                std::fprintf(stderr, "VibeServer: forgot radio %s (%s)%s\n", serial.c_str(), oldDriver.c_str(),
                             back ? " — still attached, back as a new radio to set up" : "");
                return std::string("{\"ok\":true,\"restart\":") + (wasServed ? "true" : "false")
                     + ",\"back\":" + (back ? "true" : "false") + "}";
            }

            if (action == "add" || action == "replace") {
                // ★★ THE NEW RADIO MUST BE ON THE BUS NOW, and its driver and name come from the
                //    driver — never from the request. One enumeration, on demand, as the page asked.
                const std::string want = action == "add" ? serial : newSerial;
                if (!vsconfig::validSerial(want)) return fail(400, "the new radio's serial is not usable");
                const auto detected = vibe::detectRadios();
                int same = 0;
                for (const auto& d : detected)
                    if (d.serial == want) { same++; newDriver = d.driver; newLabel = d.name; }
                if (same == 0) return fail(409, "that radio is not attached any more — check again");
                if (same > 1)
                    return fail(409, "two radios answer to serial " + want + " — give one a new serial first "
                                     "(Change this dongle's serial)");
                if (action == "replace") {
                    if (!target) return fail(400, "no radio with that serial is set up here");
                    // ★★★ NEVER RE-POINT A RADIO THAT MIGHT ONLY BE ON LOAN. Re-checked here, not
                    //     trusted from the page: only a radio PROVABLY absent from the bus may have
                    //     its settings handed to new hardware.
                    if (radioPresence(next, *target, detected, vibe::usbBusCounts()) != vibe::Presence::Absent)
                        return fail(409, "'" + (target->label.empty() ? target->driver : target->label)
                                         + "' may still be attached (or in use by another program), so it "
                                           "cannot be replaced — remove or pause it instead");
                }
            }
            if (!vsconfig::applySdrChange(next, action, serial, newSerial, newDriver, newLabel, err))
                return fail(400, err);
            if (!vsconfig::saveServer(g_configPath, next, err)) return fail(400, err);
            g_serverConfig = next;
            // ★ The old serial's record means nothing once the entry is gone, paused or re-pointed.
            if (action == "remove" || action == "pause" || action == "replace") radioStatusClear(serial);
            if (g_applyDirectory) g_applyDirectory(next, true);

            // ★★ THE SAME RESTART THE SETUP PAGE'S "APPLY AND RESTART" USES — and only when the set
            //    of served radios actually changed. Adding a radio does not (it is not configured
            //    yet), and removing or resuming one nobody serves bounces every listener for nothing.
            bool restart = false;
            if (action == "remove" || action == "pause") restart = wasServed;
            else if (action == "replace") restart = wasServed;
            else if (action == "resume") restart = target != nullptr && target->configured;
            if (restart) {
                g_restartNotBefore.store(nowMonoSecs() + 1.5);
                g_restartRequested.store(true);
            }
            return std::string("{\"ok\":true,\"restart\":") + (restart ? "true" : "false") + "}";
        });

    // ── ★★★ THE POCKET VIBESERVER (2026-10-10) ──────────────────────────────────────────────────
    // A Pi with its own hotspot, set up from an iPhone — no terminal, so no TUI. Registered only on
    // the FRONT DOOR of a box carrying the image's marker; on every other install this is skipped and
    // the shim has no handler, so none of /vibeserver/pocket/* or the captive portal exists.
    // See pocket.h and docs/POCKET-VIBESERVER-PI3A.md.
#ifdef _WIN32
    // ── ★★★ WINDOWS: THE TV-STICK SWITCH AND START-AT-BOOT (Stuart, 2026-10-26) ──────────────────────────────────
    // The front door only (a radio process never offers anything). The routes ride the daemon HTTP hook the pocket
    // image uses — the two never meet on one machine. See windows/win_dongles.h for the whole flow.
    if (!o.radioGiven) {
        LocalSdrShim::setPocketHttpHandler([](const LocalSdrShim::PocketHttpRequest& in,
                                              LocalSdrShim::PocketHttpReply& out) -> bool {
            int code = 200; std::string status, body;
            if (!vibewin::handleWindowsHttp(in.method, in.path, in.body, in.adminOk, code, status, body)) return false;
            out.code = code; out.status = status; out.contentType = "application/json"; out.body = body;
            return true;
        });
        vibewin::DongleHooks hooks;
        hooks.port = g_serverConfig.port > 0 ? g_serverConfig.port : 48000;
        // ★ Counted per serial, because stock dongles all say "00000001": a second one appearing is still news.
        hooks.rtlSerials = [] {
            std::vector<std::string> out;
            for (const auto& d : vibe::detectRadios()) if (d.driver == "rtlsdr") out.push_back(d.serial);
            return out;
        };
        hooks.afterSwitch = [](const std::vector<std::string>& fresh) -> std::string {
            vsconfig::ServerConfig next; std::string err;
            if (!vsconfig::loadServer(g_configPath, next, err)) next = g_serverConfig;
            const auto detected = vibe::detectRadios();
            std::string said;
            bool changed = false;
            for (const auto& serial : fresh) {
                if (!vsconfig::validSerial(serial)) { said += "It reports no usable serial — give it one in the setup page. "; continue; }
                vsconfig::RadioConfig* r = nullptr;
                for (auto& x : next.radios) if (x.serial == serial) { r = &x; break; }
                if (r) {
                    // ★ Switched back after a Give back: its settings were kept, paused. Serve it again at once.
                    if (!r->enabled) { r->enabled = true; changed = true; }
                    if (r->configured) { said += "Its settings were kept and it is on the air again. "; startRadioProcess(serial); }
                    else said += "Set it up in its tab below. ";
                    continue;
                }
                int same = 0; std::string drv, name;
                for (const auto& d : detected) if (d.serial == serial) { same++; drv = d.driver; name = d.name; }
                if (same > 1) { said += "Another dongle answers to serial " + serial + " — give one a new serial (Change this dongle's serial). "; continue; }
                if (vsconfig::applySdrChange(next, "add", serial, "", drv.empty() ? "rtlsdr" : drv, name, err)) {
                    changed = true; said += "Added as a radio — set it up in its tab below. ";
                } else said += err + ". ";
            }
            if (changed) {
                if (vsconfig::saveServer(g_configPath, next, err)) g_serverConfig = next;
                else said += "(The settings could not be saved: " + err + ") ";
            }
            return said;
        };
        // ★ Which radio a give-back paused, so a declined prompt can put it straight back (this run only).
        static std::string s_pausedForGiveBack;
        hooks.releaseForGiveBack = [](const std::string& serial) {
            s_pausedForGiveBack.clear();
            if (serial.empty()) return;
            vsconfig::ServerConfig next; std::string err;
            if (!vsconfig::loadServer(g_configPath, next, err)) next = g_serverConfig;
            for (auto& r : next.radios)
                if (r.serial == serial && r.enabled) {
                    // ★ Paused, not removed: its settings wait in case it is switched back.
                    r.enabled = false;
                    if (vsconfig::saveServer(g_configPath, next, err)) { g_serverConfig = next; s_pausedForGiveBack = serial; }
                    break;
                }
            stopRadioProcess(serial);
        };
        hooks.undoRelease = [](const std::string& serial) {
            if (serial.empty() || serial != s_pausedForGiveBack) return;
            s_pausedForGiveBack.clear();
            vsconfig::ServerConfig next; std::string err;
            if (!vsconfig::loadServer(g_configPath, next, err)) next = g_serverConfig;
            for (auto& r : next.radios)
                if (r.serial == serial) {
                    r.enabled = true;
                    if (vsconfig::saveServer(g_configPath, next, err)) g_serverConfig = next;
                    if (r.configured) startRadioProcess(serial);
                    break;
                }
        };
        vibewin::startDongleWatch(hooks);
    }
#endif
    if (!o.radioGiven && vibepocket::enabled()) {
        LocalSdrShim::setPocketHttpHandler([](const LocalSdrShim::PocketHttpRequest& in,
                                              LocalSdrShim::PocketHttpReply& out) -> bool {
            vibepocket::Req rq;
            rq.method = in.method; rq.path = in.path; rq.host = in.host; rq.peer = in.peer;
            rq.body = in.body; rq.viaTunnel = in.viaTunnel; rq.adminOk = in.adminOk;
            vibepocket::Hooks h;
            // ★ FROM THE FILE, each time: the TUI, the setup page and the claim all write it, and a
            //   copy held here would answer "not set up" to a box that has just been set up.
            h.configured = [] { vsconfig::ServerConfig c; std::string e;
                                return vsconfig::loadServer(g_configPath, c, e) && c.configured; };
            h.adminSet   = [] { vsconfig::ServerConfig c; std::string e;
                                return vsconfig::loadServer(g_configPath, c, e) && !c.adminPass.empty(); };
            h.port       = [] { return g_pocketPort.load(); };
            h.hostname   = [] { char b[256] = {0}; ::gethostname(b, sizeof b - 1); return std::string(b); };
            h.serverName = [] { return g_serverConfig.name; };
            /* ★★★ THE FIRST-RUN PASSWORD — what the TUI's step 2 (and optional step 3) does, from the
             *  browser. Read-modify-write like every other writer of this file; `configured` stays
             *  false, because — exactly as after the TUI — the BROWSER finishes setup. Applied live, so
             *  the page signs in with it on the very next request, with no restart. */
            h.claim = [](const std::string& pass, const std::string& pin, std::string& err) {
                vsconfig::ServerConfig next; std::string ignored;
                if (!vsconfig::loadServer(g_configPath, next, ignored)) next = g_serverConfig;
                if (!next.adminPass.empty()) { err = "an admin password is already set"; return false; }
                next.adminPass = pass;
                next.pin = pin;
                next.fullMode = true;                              // ★ a headless box is always Full
                next.sharing = vsconfig::Sharing::Public;
                if (!vsconfig::saveServer(g_configPath, next, err)) return false;
                g_serverConfig = next;
                LocalSdrShim::setVibeServerAdminSecret(pass);
                LocalSdrShim::setVibeServerAuth(pin);
                std::printf("VibeServer: pocket first run — admin password set from the browser%s\n",
                            pin.empty() ? "" : ", with a server PIN");
                return true;
            };
            vibepocket::Reply rp;
            if (!vibepocket::handle(rq, rp, h)) return false;
            out.code = rp.code; out.status = rp.status; out.contentType = rp.contentType;
            out.location = rp.location; out.body = rp.body;
            return true;
        });
        std::printf("VibeServer: pocket image — hotspot and captive portal routes enabled\n");
        // ★★ NO TUNNEL UNTIL THE POCKET SERVICE SAYS THERE IS INTERNET. A box that boots into its own
        //    hotspot must not spend its first minutes spawning cloudflared at a network with no way out.
        vibedir::setInternet(false);
    }

    // ── Which radios this machine offers ────────────────────────────────────────────────────
    // ★★ ANSWERED FROM THE FILE, re-read each time, because the OTHER radios are separate
    //    processes and this one cannot see their live state. What it can state truthfully is what
    //    the owner configured and which port each answers on — enough for the landing page to
    //    offer them, and honest about being a directory rather than a status board.
    /* ★★★ WHICH RADIOS DOES THIS PIN OPEN? Only this process can answer: each radio runs
     *  separately and knows just its own PIN, while the front door holds the whole config.
     *  ★★ ONE PROOF, TESTED AGAINST EVERY KEY. The listener types a single code and we work out
     *     what it fits — the master opens every radio, a radio's own opens that radio. That is
     *     what lets a club hand a member exactly the radios they are licensed for without asking
     *     them which one they meant.
     *  ★★ THE ANSWER IS IDS, NEVER WHICH KEY FITTED, and a wrong PIN returns the same empty list
     *     as a PIN for a radio that does not exist — otherwise this becomes an oracle for probing
     *     what a machine is hiding.
     *  ★ Radios with no PIN are NOT listed here: they need no unlocking, the list already shows
     *    them as open, and naming them would tell a stranger which are which. */
    LocalSdrShim::setUnlockHandler([](const std::string& nonce, const std::string& token,
                                      bool isAdmin) -> std::string {
        vsconfig::ServerConfig srv; std::string err;
        if (!vsconfig::loadServer(g_configPath, srv, err)) srv = g_serverConfig;
        /* ★ The admin password opens every radio, so it sweeps the list exactly as the master PIN
         *  does — "no point being admin if you cannot access the radios" (Stuart, 2026-09-23). */
        const bool master = isAdmin || LocalSdrShim::verifyPinProof(srv.pin, nonce, token);
        std::string j = "{\"radios\":[";
        bool first = true;
        for (const auto& r : srv.radios) {
            if (!r.enabled || !r.configured) continue;
            const bool mine = master || (!r.pin.empty()
                                         && LocalSdrShim::verifyPinProof(r.pin, nonce, token));
            if (!mine) continue;
            // ★ A radio with no PIN of its own is already open; only the master's sweep includes it.
            if (!master && r.pin.empty()) continue;
            if (!first) j += ',';
            first = false;
            j += "\"" + jsonEscape(vsconfig::radioId(r.serial)) + "\"";
        }
        j += "]}";
        return j;
    });

    // ★★ b101 LIVE NOW: every other radio process's items being received (none on a one-process server)
    LocalSdrShim::setGalleryLivePeersFn([]() -> std::string { return galleryLivePeerRows(); });

    LocalSdrShim::setRadiosHandler([]() -> std::string {
        vsconfig::ServerConfig srv; std::string err;
        if (!vsconfig::loadServer(g_configPath, srv, err)) srv = g_serverConfig;
        const int primary = vsconfig::primaryRadio(srv);
        // ★★ SAY WHAT THIS PROCESS IS. The page draws itself differently on the front door: there
        //    is no radio here, so START has nothing to start and a listener count is not ours to
        //    report. Without this the page offered both and then failed with "enter a server
        //    address" (Stuart, 2026-08-08: "why is there a start button?").
        // ★★ THE OWNER'S STANDING MESSAGE TRAVELS WITH THE DIRECTORY, because the directory is
        //    what the landing screen renders. Machine-level, beside the machine's name — the
        //    radios array below carries the per-radio aerial.
        // ★ Sent only when set: absent means "show nothing", and almost every server will send
        //   nothing. See ServerConfig::landingMessage for why this is NOT the transient notice.
        std::string j = std::string("{\"frontDoor\":")
                      + (g_amFrontDoor.load() ? "true" : "false")
                      + ",\"proto\":" + std::to_string(LocalSdrShim::protoNumber())
                      + ",\"minProto\":" + std::to_string(LocalSdrShim::minProtoNumber())
                      + ",\"name\":\"" + jsonEscape(srv.name) + "\"";
        if (!srv.landingMessage.empty())
            j += ",\"landingMessage\":\"" + jsonEscapeLines(srv.landingMessage) + "\"";
        // ★★★ RE-CHECKED HERE, not trusted from the config. safeLinkUrl() already ran when the
        //     file was read, but this is the point where the value becomes an href in somebody
        //     else's browser — and "validate at both ends" means the render side checks too,
        //     however sure the load side was.
        if (const std::string u = vsconfig::safeLinkUrl(srv.landingLinkUrl); !u.empty()) {
            j += ",\"landingLinkUrl\":\"" + jsonEscape(u) + "\"";
            if (!srv.landingLinkLabel.empty())
                j += ",\"landingLinkLabel\":\"" + jsonEscape(srv.landingLinkLabel) + "\"";
        }
        j += vibe::otherservers::field(srv.otherServers);   // ★★★ "Other servers I host" — links, never radios
        // ★★ V12 beta98 maps + gallery on the landing screen (vibe_landing_viewers.h): the door's landing reads this file
        j += LocalSdrShim::landingLinksJson();
        j += ",\"radios\":[";
        bool first = true;
        /* ★★ IN THE OWNER'S DISPLAY ORDER (RadioConfig::order), stable, array order when unset. Every
         *  reader of this list — the landing cards, the directory, the app's picker — keeps the order
         *  it is given, so this one sort is what puts them all in the order the owner dragged.
         *  ★★★ `i` is still the ARRAY index, and portForRadio(srv, i) / primary below still read the
         *      array: reordering the cards must never move a radio's port. */
        for (size_t i : vsconfig::displayOrder(srv)) {
            const auto& r = srv.radios[i];
            if (!r.enabled || !r.configured) continue;   // ★ both gates, same as the supervisor
            /* ★★★ THE LOWEST CLIENT PROTOCOL WITH CONTROLS FOR THIS RADIO (BRIEF-v11 §7) — set
             *     from the DRIVER here, never listed in an app, so new hardware needs no app
             *     change to be handled right. Every driver shipping today is drivable by the
             *     10.3.1 app (proto 0); a driver whose controls only a newer app has gets a
             *     higher number here, and: a V11 app greys it out ("Unsupported SDR — update
             *     VibeSDR"), a legacy requester (proto 0) is simply not told about it. */
            const int minProto = 0;   // rtlsdr, sdrplay, airspyhf, hackrf — all in the locked core
            if (minProto > LocalSdrShim::radiosRequestProto()) continue;
            if (!first) j += ",";
            first = false;
            // ★★ THE ID IS WHAT LINKS USE. The serial stays in the JSON because the setup page
            //    matches its own radios against this list by it, but it no longer reaches a URL —
            //    which is where it was visible to everyone: address bar, history, bookmarks, and
            //    any link a listener passed on (Stuart, 2026-08-09).
            j += "{\"id\":\"" + jsonEscape(vsconfig::radioId(r.serial)) + "\"";
            j += ",\"minProto\":" + std::to_string(minProto);
            /* ★★★ IS THIS RADIO BEHIND A PIN OF ITS OWN? The list is what a listener sees before
             *  choosing, so it must say which radios they can actually walk into — a locked one is
             *  drawn greyed rather than hidden, so the machine tells the truth about what it has
             *  and a member who holds the right PIN knows there is something to unlock.
             *  ★★ THE PIN ITSELF NEVER APPEARS HERE, only whether there is one. This endpoint is
             *     open by design (a listener choosing between receivers has not authenticated yet),
             *     so anything on it is public.
             *  ★★★ NOT "locked" — THAT NAME IS TAKEN, by this very object, for a radio whose
             *     CENTRE the owner has pinned (Mode::LockedRange, further down). Two keys of the
             *     same name in one JSON object is not an error anywhere: the second simply wins,
             *     so a PIN flag called `locked` would have been silently overwritten by the tuning
             *     mode and the directory would have read one as the other. */
            j += ",\"pinLocked\":" + std::string(r.pin.empty() ? "false" : "true");
            /* ★★★ IN USE BY ANOTHER APP ON THIS SERVER — only when KNOWN (its process proved it from
             *  the USB bus and the record is fresh). The landing cards, the directory and the app's
             *  picker then show it as unavailable instead of a radio that "is not responding" or,
             *  worse, FREE. Absent = unknown, never "free" — and nothing about WHO has it. */
            if (radioStatusInUseFresh(radioStatusRead(r.serial))) j += ",\"inUseElsewhere\":true";
            /* ★★ AN ICOM'S POWER (2026-11-05) — `power` "on" | "switchingOn" | "off" | "absent", from the radio's own
             *  process (icomPowerWrite), absent = unknown. `switchedOff` greys it in every chooser (front door, app,
             *  web, directory) — ONLY when it is off AND "Power on the radio over CI-V" is unticked (Stuart: "if the
             *  auto power on is enabled then the server and the front door treat it as available" — joining wakes it),
             *  or the owner switched it off himself. `autoPowerOn` lets the owner's POWER ON / POWER OFF draw. */
            if (r.driver == "icom") {
                const IcomPowerRec pw = icomPowerRead(r.serial);
                if (!pw.state.empty()) {
                    j += ",\"power\":\"" + jsonEscape(pw.state) + "\",\"autoPowerOn\":" + (pw.autoOn ? "true" : "false");
                    if (pw.state == "off" && !pw.autoOn) j += ",\"switchedOff\":true";   // ★ auto power-on = available, even after the owner's OFF: it wakes for the next listener (Stuart 11-05)
                }
            }
            j += ",\"serial\":\"" + jsonEscape(r.serial) + "\"";
            // ★ PUBLIC listing — the landing page renders this, so the serial comes out of the
            //   name. The setup and admin pages read the config API instead and keep the full one.
            j += ",\"label\":\"" + jsonEscape(vsconfig::publicLabel(r.label.empty() ? r.driver : r.label)) + "\"";
            j += ",\"driver\":\"" + jsonEscape(r.driver) + "\"";
            /* ★★ AUDIO ONLY (Stuart 12-06: "newbies must not think the server is broken") — a TEF6686 sends its audio and
             *  RDS, never a spectrum or a waterfall. Said wherever the radio is listed (the landing page, the app's picker,
             *  the directory), so a visitor expects the station display and not an SDR's waterfall. */
            if (r.driver == "tef") j += ",\"audioOnly\":true";
            // ★ The aerial, per radio — what the listener is actually working with. Omitted when
            //   unset so an unconfigured radio renders exactly as it does today.
            if (!r.antenna.empty())
                j += ",\"antenna\":\"" + jsonEscape(r.antenna) + "\"";
            // ★ Which picture to draw beside it. A key, so an older client that does not know
            //   this one simply draws its default.
            if (!r.antennaIcon.empty())
                j += ",\"antennaIcon\":\"" + jsonEscape(r.antennaIcon) + "\"";
            // ★ The aerial's ranges and filters, for the landing cards and the directory — the owner's
            //   text, parsed by the clients. Omitted when unset (2026-10-06).
            if (!r.antennaRanges.empty())
                j += ",\"antennaRanges\":\"" + jsonEscape(r.antennaRanges) + "\"";
            if (!r.antennaFilters.empty())
                j += ",\"antennaFilters\":\"" + jsonEscape(r.antennaFilters) + "\"";
            j += ",\"port\":" + std::to_string(vsconfig::portForRadio(srv, i));
            // ★★★ WHAT THIS RADIO CAN HEAR, AND WHETHER THE OWNER HAS NARROWED IT. The directory
            //     published only the frequency it happens to be parked on, which makes three very
            //     different receivers look interchangeable — a dongle that reaches 1.7 GHz and an
            //     HF+ that stops at 31 MHz both showed one number (Stuart, 2026-08-09).
            // ★★ TWO SETS, DELIBERATELY. `coverage` is the hardware's own reach and `allowed` is
            //    what the owner permits within it. A listener who cannot tune somewhere deserves to
            //    know WHICH wall they hit: "this radio cannot hear it" and "the operator does not
            //    allow it" are different facts, and reporting the second as the first tells someone
            //    the hardware is broken when it is policy.
            // ★ A locked window counts as a restriction even with no lists set — it is the most
            //   restrictive thing an owner can do.
            {
                const vibebands::Ranges cov = vibebands::driverCoverage(r.driver);
                const vibebands::Ranges perm =
                    vibebands::permitted(cov, r.allowRanges, r.blockRanges);
                // ★★★ A LOCKED WINDOW IS NOT A "RESTRICTION" TO ANNOUNCE — IT IS THE COVERAGE.
                //     A shared receiver IS its window: saying "1 kHz – 2000 MHz, restrictions in
                //     place" about a radio fixed to 2.8–10.8 MHz is technically true and useless.
                //     State the window and be done (Stuart, 2026-08-09). `locked` plus the centre
                //     and span already carry it, so the client can say it plainly.
                // ★ This flag is for the other case: a radio that can roam, whose owner has allowed
                //   or blocked specific bands. That is where a listener needs the detail.
                const bool restricted = !r.allowRanges.empty() || !r.blockRanges.empty();
                if (!cov.empty())  j += ",\"coverage\":" + vibebands::toJson(cov);
                if (!perm.empty()) j += ",\"allowed\":"  + vibebands::toJson(perm);
                // ★★★ AND NAME THEM WHERE THEY HAVE NAMES. A restricted radio was publishing the
                //     HARDWARE's reach — "1 kHz – 31 MHz, 60 MHz – 260 MHz · RESTRICTIONS IN
                //     PLACE" — which describes a receiver nobody can use as advertised. What a
                //     visitor wants is the two words that say what it is FOR: "AM (medium wave)
                //     broadcast, FM broadcast" (Stuart, 2026-08-20).
                //  ★ Server-side because the BAND PLAN is server-side, and it is region-aware:
                //    medium wave ends at 1606.5 kHz here and 1705 in the Americas.
                if (restricted && !perm.empty()) {
                    const std::string labels =
                        vibebands::labelsJson(perm, vibebands::defaultRegion());
                    if (labels != "[]") j += ",\"allowedNames\":" + labels;
                }
                j += std::string(",\"restricted\":") + (restricted ? "true" : "false");
                if (!r.allowRanges.empty())
                    j += ",\"allowList\":\"" + jsonEscape(r.allowRanges) + "\"";
                if (!r.blockRanges.empty())
                    j += ",\"blockList\":\"" + jsonEscape(r.blockRanges) + "\"";
            }
            j += ",\"primary\":" + std::string((int)i == primary ? "true" : "false");
            j += ",\"users\":" + std::to_string(r.users);
            j += ",\"mine\":" + std::string(r.serial == g_myRadioSerial ? "true" : "false");
            // What the listener actually wants to know: where it is pointed.
            const double centre = r.lockFreq > 0 ? r.lockFreq : r.freq;
            j += ",\"centreHz\":" + std::to_string((long long)centre);
            j += ",\"spanHz\":" + std::to_string((long long)(r.lockRate > 0 ? r.lockRate : r.rate));
            j += ",\"mode\":\"" + jsonEscape(r.demodMode) + "\"";
            j += ",\"locked\":" + std::string(r.mode == vsconfig::Mode::LockedRange ? "true" : "false");
            j += "}";
        }
        return j + "]}";
    });

    // ── Space weather ───────────────────────────────────────────────────────────────────────
    // ★ One request an hour on a detached thread, and the handler only ever READS the cache — so
    //   a page load never waits on NOAA and a network outage costs freshness, not the page.
    LocalSdrShim::setSolarHandler([]() -> std::string {
        const auto s = vssolar::current();
        if (!s.valid()) return "";
        // ★ Daylight AT THE RECEIVER decides which column applies, and the receiver's longitude is
        //   the only thing that can answer that — a UTC hour would be right for one meridian only.
        //   Rough local solar time is plenty: we are choosing between "day" and "night", not
        //   computing a sunrise.
        // ★★★ THE REAL SUN, AND THE LOCATOR IF THAT IS ALL WE HAVE. lat/lon are optional on the
        //     setup page and were EMPTY on the very server this was written for — but the locator
        //     was filled in, and a locator IS a position. Deriving one from the other is what
        //     makes the setting the owner actually filled in do the work (Stuart, 2026-08-06).
        //     ★ And the day/night test is now sun-above-horizon rather than a 07:00-19:00 window,
        //       which was wrong by hours: at 52°N in August the sun is up at 04:30, so the server
        //       reported NIGHT through a summer morning and predicted 80m "Excellent" on a band
        //       that was plainly a daytime Fair.
        double lat = 0, lon = 0;
        bool havePos = false;
        try {
            if (!g_runtimeConfig.lat.empty() && !g_runtimeConfig.lon.empty()) {
                lat = std::stod(g_runtimeConfig.lat);
                lon = std::stod(g_runtimeConfig.lon);
                havePos = true;
            }
        } catch (...) { havePos = false; }
        if (!havePos && !g_runtimeConfig.locator.empty())
            havePos = vssolar::gridToLatLon(g_runtimeConfig.locator, lat, lon);
        const std::time_t t = std::time(nullptr);
        // ★ With no position at all, fall back to Greenwich rather than refusing: a day/night
        //   verdict that is right for most of Europe beats no conditions panel at all, and the
        //   owner can fix it by filling in one field.
        const bool day = vssolar::sunUp(havePos ? lat : 51.5, havePos ? lon : 0.0, t);

        char head[256];
        snprintf(head, sizeof head,
                 "{\"sfi\":%.0f,\"kp\":%.1f,\"updated\":\"%s\",\"day\":%s,\"bands\":{",
                 s.sfi, s.kp, s.updated.c_str(), day ? "true" : "false");
        std::string j = head;
        static const char* kBands[] = {"160m","80m","60m","40m","30m","20m","17m","15m","12m","10m"};
        bool first = true;
        for (const char* b : kBands) {
            const std::string v = vssolar::bandVerdict(s, b, day);
            if (v.empty()) continue;
            if (!first) j += ",";
            first = false;
            j += "\"" + std::string(b) + "\":\"" + v + "\"";
        }
        return j + "}}";
    });
    {
        std::thread([]{
            std::this_thread::sleep_for(std::chrono::seconds(25));
            for (;;) {
                if (vssolar::needsRefresh()) {
                    std::string e;
                    if (!vssolar::fetch(e) && !e.empty())
                        std::fprintf(stderr, "VibeServer: space weather unavailable — %s\n", e.c_str());
                }
                std::this_thread::sleep_for(std::chrono::minutes(15));
            }
        }).detach();
    }

    /* ★★ POCKET: "THE RADIO IS IN USE" (2026-10-10). The Own Wi-Fi hold (vibeserver-pocket) lasts while the radio is
     *  used and ends after 30 quiet minutes — but the Wi-Fi service runs as root and knows nothing of listeners, and
     *  the box's radios are separate processes. So every process touches one file while anyone is listening on it,
     *  every 30 s. /run is RAM: no SD-card write. Pocket image only; nothing elsewhere. */
    if (vibepocket::enabled() && ::access("/run/vibeserver", W_OK) == 0) {
        // ★ Looked at every 2 s, written AT ONCE when the first listener arrives (the idle CPU governor waits on it —
        //   vibeserver-pocket), then every 30 s while anyone stays.
        std::thread([]{
            int since = 30;
            bool was = false;
            for (;;) {
                std::this_thread::sleep_for(std::chrono::seconds(2));
                const bool on = LocalSdrShim::instance().listenerCount() > 0;
                since += 2;
                if (on && (!was || since >= 30)) {
                    const int fd = ::open("/run/vibeserver/pocket-active", O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0644);
#ifndef _WIN32
                    if (fd >= 0) { ::futimens(fd, nullptr); ::close(fd); }
#else
                    if (fd >= 0) ::close(fd);   // ★ the Portable image is Linux-only; never reached here
#endif
                    since = 0;
                }
                was = on;
            }
        }).detach();
    }

    // ── EiBi ────────────────────────────────────────────────────────────────────────────────
    // ★ Published from the cache at start-up so search works immediately, then refreshed in the
    //   BACKGROUND: a receiver must not wait on eibispace.de to start serving listeners.
    // ★★★ WRITE, THEN REMEMBER THAT IT IS NOT DONE YET. The dongle must be let go before it can
    //     be written — this process has it open, and rtlsdr_open() from here would simply fail, so
    //     the GUI would report "something else is using it" and the something else would be us.
    //     Released with the same mechanism that shares an SDR with OpenWebRX, and taken back after.
    // ★★ THE CONFIG FOLLOWS THE SERIAL, because a radio's identity in config.json IS its serial: a
    //    rename would otherwise orphan every setting on that tab and the dongle would come back
    //    looking like brand new hardware. Renamed in the same breath as the write that caused it,
    //    and the pending marker keeps the OLD name working until the power cycle.
    LocalSdrShim::setRtlSerialHandler([](const std::string& newSerial, std::string& msg) -> bool {
        const std::string oldSerial = g_myRadioSerial;
        const bool wasRunning = LocalSdrShim::instance().releaseRadio();

        int index = -1;
        const uint32_t n = rtlsdr_get_device_count();
        for (uint32_t i = 0; i < n; ++i) {
            char sn[256] = {0};
            if (rtlsdr_get_device_usb_strings(i, nullptr, nullptr, sn) == 0
                && (oldSerial.empty() || oldSerial == vibe::configSerial(sn))) { index = (int)i; break; }   // ★ config form
        }
        bool ok = false;
        if (index < 0) msg = "could not find this dongle on the USB bus.";
        else ok = rtlSerialWrite(index, newSerial, newSerial, /*verbose=*/false, msg);

        if (ok) {
            pendingSerialWrite(oldSerial, newSerial);
            if (!oldSerial.empty() && oldSerial != newSerial) {
                vsconfig::ServerConfig srv;
                std::string err;
                if (vsconfig::loadServer(g_configPath, srv, err)) {
                    for (auto& r : srv.radios)
                        if (r.serial == oldSerial) { r.serial = newSerial; break; }
                    if (!vsconfig::saveServer(g_configPath, srv, err))
                        msg += " (this radio's settings could not be renamed: " + err + ")";
                    else
                        msg += " Its settings have been moved to the new serial.";
                }
            }
        }
        if (wasRunning) {
            std::string err;
            if (!LocalSdrShim::instance().reacquireRadio(err))
                msg += " The radio could not be restarted (" + err + ").";
        }
        return ok;
    });

    LocalSdrShim::setRtlSerialStatusHandler([]() -> std::string {
        std::string oldS, newS;
        const bool pending = pendingSerialRead(oldS, newS);
        const auto bus = rtlSerialsOnBus();
        // ★ TOOK = the new serial is on the bus and the old one is not. Checking only for the new
        //   one would call it done on a machine where a SECOND dongle already had that serial.
        bool hasNew = false, hasOld = false;
        for (const auto& s : bus) { if (s == newS) hasNew = true; if (!oldS.empty() && s == oldS) hasOld = true; }
        std::string j = "{\"pending\":" + std::string(pending ? "true" : "false");
        if (pending) j += ",\"old\":\"" + oldS + "\",\"new\":\"" + newS + "\""
                        + ",\"took\":" + std::string((hasNew && !hasOld) ? "true" : "false");
        j += ",\"bus\":[";
        for (size_t i = 0; i < bus.size(); ++i) j += (i ? ",\"" : "\"") + bus[i] + "\"";
        j += "]}";
        // ★ Cleared only once PROVEN, never on a timer: a marker that expires on its own would let
        //   the reconciliation forget the old name while the dongle still answers to it.
        if (pending && hasNew && !hasOld) pendingSerialClear();
        return j;
    });

    // ★ RadioDNS station logos. Free and unlicensed to USE (radiodns.org) — but the DATA belongs
    //   to each broadcaster and carries their terms; see briefs/BRIEF-radiodns-logos.md.
    vsradiodns::setDir(vsDataDir());
    {
        /* ★ DAB transmitter names need to know where we are to say how far away they are. Exact
         *  coordinates win; the locator (a 4 km square) is the fallback; nothing means codes and
         *  names without distances. Same derivation the conditions panel uses. */
        double la = 0, lo = 0; bool have = false;
        try {
            if (!g_runtimeConfig.lat.empty() && !g_runtimeConfig.lon.empty()) {
                la = std::stod(g_runtimeConfig.lat); lo = std::stod(g_runtimeConfig.lon); have = true;
            }
        } catch (...) { have = false; }
        if (!have && !g_runtimeConfig.locator.empty()) have = vssolar::gridToLatLon(g_runtimeConfig.locator, la, lo);
        if (have) LocalSdrShim::setReceiverPosition(la, lo);
        LocalSdrShim::setReceiverCountry(g_runtimeConfig.country);   // ★ which block DAB opens on (vibe_dab_landing.h)
        LocalSdrShim::loadDabTransmitterLists(vsDataDir());
    }
    LocalSdrShim::setStationLogoHandler([](const std::string& pi, const std::string& ecc,
                                           double hz) -> std::string {
        // ★★★ DERIVE THE ECC WHEN THE STATION DOES NOT SEND ONE, OR THIS FEATURE MOSTLY NEVER
        //     RUNS. The ECC rides in RDS group 1A and many encoders never transmit it: on one
        //     receiver, BBC Radio 1 (which does send 1A) got its real artwork while Heart on the
        //     same aerial fell back to a generic favicon purely because its transmitter volunteers
        //     no country. The app has derived it since 08-11; the browser never could, because the
        //     country table lived only in the app's TypeScript — so this closes the gap for EVERY
        //     client at once, which is the whole reason the lookup is server-side.
        // ★★ From the RECEIVER's own country, and it is self-checking: eccForIso returns nothing
        //    unless that country actually sits at this PI's country nibble, so a foreign station
        //    is declined rather than mislabelled.
        // ★ The receiver's country is a HINT, not a requirement — it is tried first and the rest
        //   of the candidates follow. See logoForAuto: depending on it outright is what made this
        //   silently do nothing on a server with no country configured.
        return vsradiodns::logoForAuto(pi, ecc, hz, g_runtimeConfig.country);
    });
    /* ★★★ THE NAME FROM THE SAME LOOKUP — it was fetched and thrown away (2026-09-22). logoFor's
     *  `nameOut` carries the broadcaster's own <mediumName> from SI.xml, and the bookmark learner
     *  needs exactly that for a station whose PS marquees and can therefore never settle a name of
     *  its own (Kiko's 94.5: "UMUARAMA" / "MASSA" rotating, logo resolving perfectly).
     *  ★ Same ECC derivation as the logo handler above, for the same reason: most encoders never
     *    send group 1A, so without it the lookup mostly would not run at all. */
    LocalSdrShim::setStationNameHandler([](const std::string& pi, const std::string& ecc,
                                           double hz) -> std::string {
        std::string name;
        vsradiodns::logoForAuto(pi, ecc, hz, g_runtimeConfig.country, &name);
        return name;
    });
    LocalSdrShim::setLogoBytesFetcher([](const std::string& url) { return vsradiodns::fetchIsBinarySafe() ? vsradiodns::httpGetRaw(url) : std::string(); });
    LocalSdrShim::setDabLogoHandler([](const std::string& ecc, const std::string& eid,
                                       const std::string& sid, int scids) -> std::string {
        // ★ DAB always transmits its ECC (FIG 0/9), so no derivation is needed here.
        return vsradiodns::logoForDab(ecc, eid, sid, scids);
    });
    // ★ The admin page's "clear station logo cache" — see setLogoCacheClearHandler.
    LocalSdrShim::setLogoCacheClearHandler([] { vsradiodns::clearCache(); });
    /* ★★ 12-08 RADIOVIS — the programme image + NOW text for the station the TEF is on (radiovis.h). The shim says which
     *  station (or none) through the watcher; the STOMP client answers through pushProgInfo. URLs and text only: the server
     *  never downloads an image. ★ Same ECC derivation as the logos (the receiver's country first), since most encoders
     *  never send group 1A. */
    vsradiovis::setSink([](const std::string&, uint64_t gen, const std::string& img, const std::string& text, const std::string& src) {
        LocalSdrShim::pushProgInfo(gen, img, text, src);   // ★ 12-14 "RadioVIS" live, or "SPI" — the schedule's programme
    });
    LocalSdrShim::setProgInfoWatcher([](uint64_t gen, const std::string& pi, const std::string& ecc, double hz) {
        vsradiovis::watch("tef", gen, pi, ecc, hz, g_runtimeConfig.country);
    });
    /* ★★ 12-12 AND FOR DAB: the tuned service's row in the station list (vibe_prog_hook.h). Each report for a playing
     *  service asks; the lease (60 s) keeps one subscription per service somebody is on. URLs and text only, as for FM. */
    vibedab::dabProgHook().store(+[](int ecc, uint16_t eid, uint32_t sid, int scids) -> std::string {
        std::string img, text, src;
        vsradiovis::dabWant(ecc, eid, sid, scids, img, text, &src);
        return vsradiovis::dabProgJson(img, text, src);
    }, std::memory_order_release);
    /* ★★ …and for SDR FM: each listener's ADVANCED RDS (the `rds` message, once a second while on WFM with a PI). The same
     *  lease, the same broker connections as the TEF's; the ECC worked out from the receiver's country when none is sent. */
    vibedab::fmProgHook().store(+[](int pi, int ecc, double hz) -> std::string {
        char piHex[8], eccHex[8] = "";
        std::snprintf(piHex, sizeof piHex, "%04X", (unsigned)pi & 0xFFFF);
        if (ecc > 0) std::snprintf(eccHex, sizeof eccHex, "%02X", (unsigned)ecc & 0xFF);
        std::string img, text, src;
        vsradiovis::fmWant(piHex, eccHex, hz, g_runtimeConfig.country, img, text, &src);
        return vsradiovis::dabProgJson(img, text, src);
    }, std::memory_order_release);
    // ★ The schedule goes to the shim's /stations list. A hook (not a call inside eibi.cpp) so the
    //   EiBi test does not need the whole shim; set before the first load below.
    vseibi::setPublisher([](const std::string& json) {
        LocalSdrShim::instance().setStationsJson(json);
    });
    // ★ And the data dir BEFORE that first load — it was only set further down, so the start-up
    //   load read /var/lib/vibeserver even where the cache lives elsewhere (the Mac).
    vseibi::setDir(vsDataDir());
    LocalSdrShim::setEibiHandler([](bool refresh, std::string& err, std::string& updated,
                                    std::string& note) -> int {
        int n = refresh ? vseibi::refresh(err) : 0;
        if (!refresh || n == 0) { const int c = vseibi::loadedCount(); if (c > n) n = c; }   // ★ no re-parse when unchanged
        updated = vseibi::status();
        // ★★ "EiBi hasn't published the B26 (winter) schedule yet — using A26 until it appears."
        //    In words, never as a curl error: it is the normal first days of a season.
        note = vseibi::note();
        return n;
    });
    {
        const int n = vseibi::loadFromCache();
        if (n > 0) std::printf("VibeServer: EiBi schedule — %d entries (cached %s)\n",
                               n, vseibi::status().c_str());
        else       std::printf("VibeServer: no EiBi schedule yet — download it from the setup page\n"
                               "            so listeners can search by station name.\n");
        // ★★ A DAILY REFRESH, DETACHED. Once a day matches the app, and a season roll-over is
        //    picked up because the filename is derived from the date each time. Detached because
        //    nothing here may ever block the radio: a hung download must cost a schedule, not a
        //    receiver.
        std::thread([]{
            // ★★★ CHECK FIRST, THEN SLEEP — and decide from the CACHE'S AGE, never from uptime.
            //     Sleeping 24 h before the first attempt meant the timer restarted whenever the
            //     server did, and saving anything on the setup page restarts the server: a
            //     receiver its owner adjusts every few days would have refreshed NEVER while
            //     looking like it refreshed daily.
            //     ★ A short delay before the first go, so start-up is not competing with the
            //       radio coming up for the network.
            std::this_thread::sleep_for(std::chrono::seconds(20));
            for (;;) {
                if (vseibi::needsRefresh()) {
                    std::string e;
                    const int n2 = vseibi::refresh(e);
                    if (n2 > 0) {
                        const std::string nt = vseibi::note();
                        if (nt.empty()) std::printf("VibeServer: EiBi refreshed — %d entries\n", n2);
                        else std::printf("VibeServer: EiBi — %d entries. %s\n", n2, nt.c_str());
                    }
                    else if (!e.empty())
                        std::fprintf(stderr, "VibeServer: EiBi refresh failed — %s\n", e.c_str());
                }
                // ★ Hourly wake, daily WORK: needsRefresh() is a stat() and a tiny read, so the
                //   cost is nothing, and it means a server that was off over a season rollover
                //   picks it up within the hour rather than within the day.
                std::this_thread::sleep_for(std::chrono::hours(1));
            }
        }).detach();
    }

    // ★★ V12 SATELLITE ENGINE (docs/v12/SATELLITE-ENGINE.md §6): sats.json from vibesdr.net's mirror — the list, the
    //    element sets and the credit. ★★★ This server NEVER asks CelesTrak (satcat.cpp has the rules: the mirror is the
    //    one CelesTrak client). The copy is the MACHINE's (every radio process shares it, its state and its lock), is
    //    published at once whatever its age, and synced daily, detached: a hung download costs orbits, never a receiver.
    // ★★★ NOT ON THE R36S HANDHELD (Stuart, 2026-11-20: "r36s cant have the satellite mode as no network connection to
    //     sync the orbit data"): its radio process asks nothing, loads nothing, and the shim offers no satellites there
    //     (vsSatReachWhy — no `doppler` in hwinfo, every downlink reach:false).
    if (!g_handheldChild) {
        vssat::setDir(vsDataDir());
        vssat::setPublisher([](const std::string& json) { LocalSdrShim::satLoadSats(json); });
        vssat::setLegacyPublisher([](const std::string& group, const std::string& json) { LocalSdrShim::satLoadOmm(group, json); });
        vssat::setValidator([](const std::string& body, std::string& err) {
            std::vector<vibe::sat::SatDef> d; std::vector<vibe::sat::Elements> e; std::vector<bool> h; vibe::sat::SatsMeta m;
            return vibe::sat::parseSats(body, d, e, h, m, err);
        });
        const int g = vssat::loadFromCache();
        if (g > 0) std::printf("VibeServer: satellite data — from the machine's copy\n");
        LocalSdrShim::setSatSupplyNote(vssat::listenerNote());
        // ★★ V12 SATELLITE MODE (docs/v12/SATELLITE-MODE.md item 9/10): sat_list reports the last sync and a fetch in
        //    progress, and a listener opening SATELLITE on a server with NO orbit data kicks the fetch at once.
        LocalSdrShim::setSatSupplyHooks([] { return vssat::lastSynced(); }, [] { return vssat::fetching(); }, [] { return vssat::kick(); });
        // ★★ b101 a server cut off from the internet takes the same sats.json from a listener on its home network
        LocalSdrShim::setSatGivenHook([](const std::string& b, std::string& why) { return vssat::acceptFromListener(b, why); });
        vssat::RunnerHooks h;
        h.wanted = [] { return LocalSdrShim::satWanted(); };
        h.note = [](const std::string& n) { LocalSdrShim::setSatSupplyNote(n); };
        h.log = [](const std::string& l) { std::fprintf(stderr, "VibeServer: %s\n", l.c_str()); };
        // ★ a few minutes' jitter first, so a fleet restarted together (an apt upgrade) does not ask together
        vssat::startDaily(std::move(h), 30 + (int)(std::random_device{}() % 300));
    }

    // ★★ THE LIVE-SETTING PATH, deliberately separate from the one above. That one is the setup
    //    page pressing Save and it RESTARTS to apply; this one is an admin nudging the RF gain
    //    while listening, where a restart would be absurd — the radio has already been told, and
    //    all that is left is to remember it. Merge, write, carry on.
    LocalSdrShim::setConfigPersistHandler([](const std::string& patch) {
        std::string err;
        // ★★★ WRITE THE MACHINE, NOT A SINGLE-RADIO FILE. This used to call vsconfig::save() with
        //     a Config — the OLD one-radio shape, which has no `radios` array — so every gain
        //     nudge rewrote config.json in that shape and DELETED EVERY RADIO ON THE MACHINE. It
        //     destroyed the demo Pi's configuration three times before it was found, each time
        //     looking like a different bug: radios vanishing from the landing page, the router
        //     answering "(here)" for everything, the front door taking the wrong port.
        // ★★ The giveaway was `port: 48003` appearing in the file — a value only the running
        //    process knew, which is what proved a Config, not a ServerConfig, had been written.
        vsconfig::ServerConfig srv;
        if (!vsconfig::loadServer(g_configPath, srv, err)) srv = g_serverConfig;

        vsconfig::Config next = g_runtimeConfig;
        if (!vsconfig::fromJson(patch, next, err, /*validate=*/false)) {
            std::fprintf(stderr, "VibeServer: could not apply setting (%s)\n", err.c_str());
            return;
        }
        // ★ Fold the patch into OUR radio's entry and nobody else's.
        /* ★★★ FROM THE FILE, NOT FROM THIS PROCESS'S COPY (Stuart's Pi 2, 2026-10-26: "Decode DAB+ audio with FAAD2"
         *  unticked, saved, and back on FAAD2 after the restart). The setup page saves through the FRONT DOOR; this
         *  radio's process still held the old value in g_runtimeConfig, and the next thing it persisted on its own — the
         *  DAB block it was left on, written as the last listener left — copied EVERY per-radio field from that stale
         *  copy back into the file. A writer touches only what its patch names (the rule the machine fields below
         *  already follow): the radio's entry as it is on disk now, with the patch applied, is what gets folded.
         *  g_runtimeConfig (this process's live view) still takes the patch too — see the end of this handler.
         *  test: scripts/test-setup-dab-faad2.mjs */
        for (auto& r : srv.radios) {
            if (g_myRadioSerial.empty() || r.serial != g_myRadioSerial) continue;
            vsconfig::Config disk = vsconfig::effectiveFor(srv, r);
            { std::string ignored; vsconfig::fromJson(patch, disk, ignored, /*validate=*/false); }
            r.mode = disk.mode; r.freq = disk.freq; r.rate = disk.rate;
            r.lockFreq = disk.lockFreq; r.lockRate = disk.lockRate;
            r.gain = disk.gain; r.lnaState = disk.lnaState; r.ifGr = disk.ifGr; r.ifAgc = disk.ifAgc;
            r.demodMode = disk.demodMode; r.landingFreq = disk.landingFreq;
            r.dabChannel = disk.dabChannel;   // the mux this radio was left on, so DAB survives a restart
            r.dabSid = disk.dabSid;           // ...and the station on it, so the resume plays it
            r.landingDabChannel = disk.landingDabChannel; r.landingDabSid = disk.landingDabSid;
            r.landingDabService = disk.landingDabService;
            r.landingAdsb = disk.landingAdsb; r.adsbKeepRunning = disk.adsbKeepRunning;
            r.landingMap = disk.landingMap; r.landingModes = disk.landingModes; r.mapKeep = disk.mapKeep;   // ★★★ beta96
            r.bgMode = disk.bgMode;   // ★★★ b96-bgsplit
            r.singleMode = disk.singleMode;
            r.fm = disk.fm;   // ★ Broadcast FM defaults
            r.users = disk.users; r.maxBw = disk.maxBw;
            if (!r.fpsFollow) { r.maxFps = disk.maxFps; r.fftRate = disk.fftRate; }   // ★★★ beta96 see the twin above
            r.uncompressed = disk.uncompressed;
            r.releaseWhenIdle = disk.releaseWhenIdle;
            r.idleGrace = disk.idleGrace;
            r.alwaysOn = disk.alwaysOn;
            /* ★★★ 12-13 AND WHO OWNS THEM. The admin's manual flip persists {"autoNotch":false} (and the AUTO key
             *  persists either way) — never folded here, so the Lenovo's RSP1A logged "automatic switched off" at 13:51
             *  while config.json still said autoNotch:true, and a restart would have put AUTO back by itself. */
            r.autoNotch = disk.autoNotch; r.userNotch = disk.userNotch;
            r.rfNotch = disk.rfNotch; r.dabNotch = disk.dabNotch; r.zoomSpectrum = disk.zoomSpectrum; r.sharedExtras = disk.sharedExtras;
            r.biasT = disk.biasT; r.ppm = disk.ppm; r.ppb = disk.ppb;
            r.autoPpm = disk.autoPpm;   // ★ V12 auto-PPM's switch (the owner's Turn off / on, persisted live)
            r.directSampling = disk.directSampling; r.dabRateBoost = disk.dabRateBoost; r.adsb256 = disk.adsb256; r.ism256 = disk.ism256;
            r.rawIq = disk.rawIq; r.rawIqMax = disk.rawIqMax; r.rawIqLanMaxHz = disk.rawIqLanMaxHz; r.nbWide = disk.nbWide; r.vfoB = disk.vfoB;
            r.blockedModes = disk.blockedModes;
            r.antennaPort = disk.antennaPort;   // ★ a listener's/admin's socket choice — was never folded (found 2026-10-09)
            // ★★ AND THE REST OF THE RSP SWEEP (2026-10-22, the RSP setup audit): rsp_control persisted these three,
            //    and they were never folded into this radio's entry, so a toggle survived only until the next restart.
            r.rspHdr = disk.rspHdr; r.rspAmNotch = disk.rspAmNotch; r.rspExtRef = disk.rspExtRef;
            /* ★★ AND WHICH AGC RUNS THE RSP (the radio menu's AGC row, 2026-10-30) — the owner's live switch is only
             *    worth having if a restart keeps it. rfAgc rides with it: the menu's RF AGC key has persisted it since
             *    09-11 and it was never folded here either, so it too lasted only until the next restart. */
            r.rspVibeAgc = disk.rspVibeAgc; r.rfAgc = disk.rfAgc;
            // ★ The converter travels with the rest of the per-radio set — it describes what is
            //   bolted to THIS radio's aerial, so it is saved exactly where the gain and the ppm
            //   are. Left out, the setup page would appear to accept it and lose it on save.
            r.converterOffsetHz  = disk.converterOffsetHz;
            r.converterInputLoHz = disk.converterInputLoHz;
            r.converterInputHiHz = disk.converterInputHiHz;
            // ★★ 12-10 a TEF's AUTO SETUP result (its level, mode and note) and the clipping protection's switch, saved
            //    from the radio's own process — Config carries no TEF fields, so they are read off the patch directly.
            vsconfig::tefLevelFromPatch(patch, r);
            break;
        }
        // ★★★ AND THE MACHINE'S OWN SETTINGS BELONG TO THE MACHINE. The loop above folds this
        //     patch into ONE RADIO's entry, which is right for a gain or a ppm — but the admin
        //     page's update schedule rides the same channel and belongs to no radio at all. It was
        //     parsed into `next`, never copied to `srv`, and saveServer() then wrote the untouched
        //     -1 straight back over it.
        // ★★★ WORSE, IT LOOKED SAVED. setUpdateSchedule() had already set the running value, so the
        //     page said "Saved — VibeServer at 03:00", read the same value back, and agreed with
        //     itself. Only a RESTART revealed that the file had never changed (Stuart, 2026-08-09:
        //     "it took a few goes to save" — it never saved at all, any of those goes).
        // ★★★ ONLY WHAT THIS PATCH ACTUALLY MENTIONS. Copying them unconditionally — which is what
        //     I did first — is WRONG the moment there is more than one radio, because every radio
        //     runs its OWN process with its OWN copy of the machine settings, loaded when it
        //     started. A gain nudge on radio B would then rewrite the schedule from B's stale
        //     copy and wipe what radio A had just saved. Measured within minutes of shipping it:
        //     one process wrote h=3 d=0, another wrote h=-1 d=-1 twenty-two seconds later.
        // ★★ This is the same family as the config writers that "both had to be updated" — with
        //    several processes sharing one file, a writer must touch ONLY the fields it was asked
        //    about and leave the rest exactly as it found them on disk.
        // ★ Substring on the key is enough: this patch is built by us, one flat object, never
        //   nested and never containing free text.
        const auto patched = [&](const char* k) {
            return patch.find(std::string("\"") + k + "\"") != std::string::npos;
        };
        if (patched("updateSrvHour")) srv.updateSrvHour = next.updateSrvHour;
        if (patched("updateSrvDay"))  srv.updateSrvDay  = next.updateSrvDay;
        if (patched("updateAllHour")) srv.updateAllHour = next.updateAllHour;
        if (patched("updateAllDay"))  srv.updateAllDay  = next.updateAllDay;
        // ★ The decoder limit is the machine's too — the admin page's "decoders" post rides here.
        if (patched("decoderMax"))    srv.decoderMax    = next.decoderMax;
        if (patched("rttySkimWorkers")) { srv.rttySkimWorkers = next.rttySkimWorkers; LocalSdrShim::setRttySkimWorkers(next.rttySkimWorkers); }

        // ★ Do NOT touch `configured` here. Only the setup page finishing means "set up"; a gain
        //   tweak on a half-configured server must not silently declare it done.
        if (!vsconfig::saveServer(g_configPath, srv, err)) {
            std::fprintf(stderr, "VibeServer: could not save setting (%s)\n", err.c_str());
            return;
        }
        // ★★★ AND PUSH IT TO THE RUNNING RADIO. Saving a setting is not applying it.
        //     `setVibeServerZoomSpectrum()` was called in exactly ONE place — startup — so
        //     toggling "real bins at deep zoom" in the setup page wrote the value to the config,
        //     read it back, and reported success while the running engine carried on
        //     interpolating. It took effect only on the next restart, and nothing said so.
        // ★★ THIS IS THE BUG DOCUMENTED FIFTEEN LINES BELOW, in a different field: a page that
        //    "said Saved, read the same value back, and agreed with itself" while the radio never
        //    heard about it. Same shape, same file, and the second one was not found by looking —
        //    it was found by asking why a zoomed Airspy was still blocky (Stuart, 2026-08-09,
        //    with a screenshot of the staircase to prove it).
        // ★ Only what this patch actually carries, and only for OUR radio — the loop above has
        //   already resolved that, so `next` is the truth for this process.
        LocalSdrShim::setVibeServerZoomSpectrum(next.zoomSpectrum && !g_handheldChild);   // ★ never on the handheld (above)
        LocalSdrShim::setVibeServerSharedExtras(next.sharedExtras);   // ★ b101
        g_runtimeConfig = next;
        g_serverConfig  = srv;
    });
    std::printf("VibeServer: channel method = %s (for %d listener%s)\n",
                shared ? "shared / fast convolution" : "direct", o.users, o.users == 1 ? "" : "s");
    LocalSdrShim::setVibeServerWebEnabled(o.web);
    LocalSdrShim::setVibeServerLanOnly(o.lanOnly);
    // ★★★ THE OPERATOR SETTINGS — every one of these setters already existed and the CLI simply
    // never called any of them. So a headless VibeServer had no admin password, no per-listener
    // limit, no audio policy and no identity: it was the LEAST safe place to host a public
    // receiver, which is the exact opposite of what a Pi appliance is for
    // (Stuart, 2026-07-31: "the Pi isn't safe to use to make a server public").
    // ★★ ADMIN PASSWORD IS THE IMPORTANT ONE. The PIN decides who may LISTEN; this decides who may
    // touch bias-T (DC on the feedline), direct sampling (reconfigures the front end) and
    // calibration (miscalibrates the radio invisibly and permanently). A public receiver typically
    // wants NO pin and a STRONG admin password.
    LocalSdrShim::setVibeServerAdminSecret(o.adminPass);
    LocalSdrShim::setTrustedProxies(o.trustedProxies);
    LocalSdrShim::setVibeServerSessionLimit(o.sessionLimitMin);
    // ★★★ WHAT A LISTENER MAY DO TO THE FRONT END — see briefs/BRIEF-admin-gain-limits.md. A ceiling
    //     rather than a lock: the control stays theirs, it simply cannot go past what the owner
    //     allows in that band. Empty limits and -1s are exactly the behaviour before this existed.
    LocalSdrShim::setGainLimits(o.gainLimits);
    LocalSdrShim::setIfBwLimits(o.ifBwLimits);
    LocalSdrShim::setGainLock(o.gainLock);
    LocalSdrShim::setGainLocks(o.gainLocks);
    LocalSdrShim::setIfGrFloors(o.ifGrLimits);
    LocalSdrShim::setGainSplits(o.gainSplits);
    LocalSdrShim::setGainCurves(o.gainCurves);
    LocalSdrShim::setRestGain(o.restGain);
    LocalSdrShim::setAgcLock(o.agcLock == 1);
    /* ★★★ APPLIED WHERE THE RADIO ACTUALLY IS. The other two calls to this setter are in main()'s
     *     startup path and the live-reload path — and on a multi-radio server BOTH of those run in
     *     the FRONT DOOR process, which owns no radio and therefore reads the server-level default
     *     (false). The per-radio worker never applied it at all, so `"tunerBwAuto":true` sat
     *     correctly in the config while the tuner stayed manual and the client's IF FILTER picker
     *     showed "Wide" — the owner having saved it twice. This function is the one that runs with
     *     the radio's OWN Options (gainLimits, restGain and agcLock are all per-radio), so it is
     *     where a per-radio setting belongs. */
    LocalSdrShim::instance().setTunerBwAuto(o.tunerBwAuto);
    LocalSdrShim::setAdminIdleMinutes(o.adminIdleMin);
    // ★★★ THE BAND PLAN FOLLOWS THE RECEIVER, not the author. A server in the US is in ITU Region
    //     2, where 40 m runs to 7.300 and 2 m to 148 — shipping Europe's edges everywhere would
    //     refuse an American operator frequencies they are entitled to.
    // ★ Position from the coordinates the owner gave; failing that from the first two characters of
    //   the Maidenhead locator, which is a 20°x10° field and far more precision than a region needs.
    {
        double lat = 0, lon = 0; bool have = false;
        if (!cfg.lat.empty() && !cfg.lon.empty()) {
            lat = atof(cfg.lat.c_str()); lon = atof(cfg.lon.c_str());
            have = !(lat == 0 && lon == 0);
        }
        if (!have && cfg.locator.size() >= 2) {
            const char a = (char)toupper(cfg.locator[0]), b = (char)toupper(cfg.locator[1]);
            if (a >= 'A' && a <= 'R' && b >= 'A' && b <= 'R') {
                lon = (a - 'A') * 20.0 - 180.0 + 10.0;
                lat = (b - 'A') * 10.0 -  90.0 +  5.0;
                have = true;
            }
        }
        vibebands::defaultRegion() = vibebands::ituRegion(lat, lon, have);
        LocalSdrShim::setBandRegion(vibebands::defaultRegion(), have);
    }
    // ★ Tell the shim whether THIS radio is the one drawing the spectrogram, so the idle park can
    //   leave it alone. The nomination lives in the machine config; a radio that is releasing when
    //   idle cannot provide it anyway (canDrawSpectrogram says so), which is why the shim only
    //   uses this to skip PAUSING.
    {
        vsconfig::ServerConfig sc; std::string se;
        bool mine = false;
        if (vsconfig::loadServer(g_configPath, sc, se)) {
            const int idx = vsconfig::spectrogramRadio(sc);
            mine = idx >= 0 && sc.radios[(size_t)idx].serial == g_myRadioSerial;
        }
        LocalSdrShim::setProvidesSpectrogram(mine);
    }
    LocalSdrShim::setPublicSharing(o.publicSharing);
    // ★ Only meaningful for a single-user radio: a locked range IS the limit in shared mode, so
    //   the lists are not offered there and are not applied here either.
    LocalSdrShim::setVibeServerTuneLimits(
        cfg.mode == vsconfig::Mode::LockedRange ? "" : cfg.allowRanges,
        cfg.mode == vsconfig::Mode::LockedRange ? "" : cfg.blockRanges);
    LocalSdrShim::setUpdateSchedule(o.updateSrvHour, o.updateSrvDay,
                                    o.updateAllHour, o.updateAllDay);
    // ★★★ THE COMMENT SAID "macOS AND ANDROID MUST NOT" AND THE CODE DID IT ANYWAY. This line was
    //     unconditional, and macOS Full mode runs THIS BINARY — so the Mac admin page drew the
    //     whole maintenance section and every button in it was dead (Stuart, 2026-08-12).
    //     Nothing on the far side saves you: the web client hides what is not offered, so an
    //     over-generous list here is the ONLY thing that can put an inert button on the page.
    // ★★ Every action here needs systemd or apt, and neither exists off Linux. Worse than inert:
    //    a reboot on macOS stops at the FileVault login, and on Android the USB radio is not
    //    re-detected until it is physically replugged — the button would STRAND the receiver.
    //    Same rule as AGENTS.md: remove a control that cannot work rather than leave it visible.
#if defined(__linux__) && !defined(__ANDROID__)
    // ★ beta-on / beta-off / update-stable: the "Receive beta updates" tick-box and its way back (2026-10-22).
    // ★ The handheld has no admin page and no root maintenance helper: power, updates and diagnostics are its own (§0.1).
    // ★★ first-update / first-update-cancel: a NEW CARD's one update check, run by the setup page once the network is set
    //    up (2026-10-28). Offered ONLY where the card was built to do it (the image's arm file, root's directory — the
    //    daemon cannot create it); everywhere else the two names do not exist. The helper refuses a second run anyway.
    {
        std::string acts = "restart,reboot,shutdown,update-check,update,update-all,maps-install,maps-remove,mapgl-detail-install,mapgl-detail-remove,diagnostics,beta-on,beta-off,update-stable";
        acts += ",brltty-off";   // ★★ 12-10 the TEF wizard's brltty fix (drawn only when brltty is seen holding the CH340)
        if (::access("/etc/vibeserver-pocket/first-update", F_OK) == 0) acts += ",first-update,first-update-cancel";
        /* ★★ V12 IN A CONTAINER (vibeserver/docker, 2026-11-30): the machine is the HOST's. Reboot and power off are
         *  not offered — the container's supervisor would only refuse them, and a button that does nothing reads as a
         *  broken server. Restart, the updates, the beta tick, maps and diagnostics all work in there (apt is inside). */
        if (vibeInContainer()) acts = "restart,update-check,update,update-all,maps-install,maps-remove,mapgl-detail-install,mapgl-detail-remove,diagnostics,beta-on,beta-off,update-stable";
        LocalSdrShim::setMaintenanceActions(g_handheldChild ? std::string() : acts);
    }
#else
    LocalSdrShim::setMaintenanceActions("");   // no section at all, rather than an empty one
#endif
    LocalSdrShim::setVibeServerReleaseWhenIdle(o.releaseWhenIdle);
    LocalSdrShim::setVibeServerAlwaysOn(o.alwaysOn);   // ★★★ b101 "Let go after: Never — always on"
    // ★ On the handheld the battery floor is the hardware service's (a clean shutdown at 3 %, §0.1), never a suspend.
    LocalSdrShim::setBatteryPolicy(g_handheldChild ? 0 : g_serverConfig.batteryPauseAt, g_serverConfig.batteryResumeAt);
    LocalSdrShim::setVibeServerUncompressedAudio(o.uncompressed);
    // ★ Identity, published to every listener — and what makes a directory entry worth anything.
    //   See publishLocation(): the home location, or the nearest town while moving (moveloc.h).
    g_locOpts = o;
    { bool ch; const auto mv = vsmoveloc::current(ch); publishLocation(o, mv.valid ? &mv : nullptr); }
    // ★★ SAY SO WHEN IT IS WIDE OPEN. Someone putting a receiver on the internet should be told at
    // the moment they start it, not discover it from a stranger changing their bias-T.
    if (o.adminPass.empty())
        std::fprintf(stderr,
            "VibeServer: NO ADMIN PASSWORD SET — anyone who can reach this server may change\n"
            "            bias-T, direct sampling and calibration. Set --admin-pass before\n"
            "            putting this receiver on a public address.\n");

    // The shim is a singleton — one radio, one pipeline, one server per process.
    LocalSdrShim& shim = LocalSdrShim::instance();
    std::string err;
    // fd < 0 selects the desktop USB path: -1 = device 0, -2 = device 1, … (see local_sdr_shim.cpp).
    // ★★★ FIND WHATEVER RADIO IS ACTUALLY PLUGGED IN. This used to call the RTL path and nothing
    // else, so an Airspy HF+ sitting on the USB bus — visible in lsusb, working perfectly — was
    // reported as "no SDR found — is it plugged in?" (Raspberry Pi, 2026-07-31). The shim has had
    // startAirspyHf() all along; the CLI simply never asked for it, because on Android the driver
    // is chosen from the USB descriptor and on the Mac the menu-bar app picks it.
    // ★★ A HEADLESS BOX HAS NOBODY TO ASK. It boots with whatever is in the port and must work it
    // out itself, so: try the RTL path, and if there is no dongle but there IS an HF+, use that.
    // ★ Order is deliberate — an explicit --device N means the user named an RTL index, so that
    // still wins. Same "never infer what the hardware can tell you" rule, applied to discovery.
    int port;
    bool frontDoorOnly = false;
    // ★★★ THE FRONT DOOR: a server that owns no radio at all.
    //
    //     In FULL mode the public port belongs to a process with no device — it lists the radios,
    //     serves setup and admin, and hands each listener's connection to the radio they chose.
    //     It is what keeps an admin able to get in when every radio has failed, which is exactly
    //     the moment somebody needs to.
    // ★★ ONLY WHEN NO RADIO WAS NAMED. `--radio` means "be that radio"; the supervisor starts one
    //    process per radio that way, and this branch is the one systemd starts with no arguments.
    // ★ SIMPLE mode never gets here: needsFrontDoor() is the Simple/Full switch, and a Simple
    //   server must stay exactly what it has always been — one process, one radio, one port.
    // ★ Decided once: a front door owns no device and needs no lock; anything else is about to
    //   claim one, and must be the only process doing so.
    const bool willBeFrontDoor =
        o.useUsb && !o.radioGiven && o.beastIn.empty() && vsconfig::needsFrontDoor(g_serverConfig);   // ★ beta96 --beast-in is one process

    // ★★★ ARM THE PARENT-DEATH WATCH BEFORE CLAIMING THE RADIO, not after. The whole point is to
    //     guarantee the device is released if the front door dies; arming it after the claim
    //     leaves a window in which we hold an SDR with nobody supervising us. No-op on Linux,
    //     where PR_SET_PDEATHSIG was already set before exec and survived it.
    if ((o.supervised && o.radioGiven) || g_handheldChild) vibe::dieWithParent();
    // ★★★ AND DIE WITH THE MAC APP THAT LAUNCHED US (2026-10-03 security pass). In Full mode the
    //     menu-bar app spawns the front door with no arguments, so neither branch above arms a
    //     watch: a crashed or force-quit app left a PUBLIC server running — on the internet, with
    //     the radios claimed — and nothing in any UI able to stop it. The app now passes its own
    //     pid in VIBESERVER_PARENT_PID; the watch is the same kqueue NOTE_EXIT as dieWithParent.
    //  ★ The radios the front door forks inherit the variable and watch the app too, which is
    //    harmless: they already die with the front door, and the app is the front door's parent.
    //  ★ Linux: watchPidForExit is a no-op there and nothing sets the variable; systemd supervises.
    //  ★ SIGTERM ourselves first so the normal shutdown runs (directory unlisted, radios reaped,
    //    spectrogram saved), then a hard _exit after 5 s if that shutdown wedges — the point is
    //    that the server does NOT outlive the app, and a polite exit that hangs fails that.
    if (const char* pp = getenv("VIBESERVER_PARENT_PID"); pp && *pp) {
        char* end = nullptr;
        const long ppid = std::strtol(pp, &end, 10);
        if (end && *end == '\0' && ppid > 1 && ppid < INT32_MAX) {
            vibe::watchPidForExit((int)ppid, [] {
                std::fprintf(stderr, "VibeServer: the app that launched this server exited — shutting down\n");
#ifdef _WIN32
                std::raise(SIGTERM);   // ★ the CRT runs our handler on this thread — the same stop
#else
                ::kill(::getpid(), SIGTERM);
#endif
                std::thread([] {
                    std::this_thread::sleep_for(std::chrono::seconds(5));
                    ::_exit(0);
                }).detach();
            });
        }
    }
    /* ★★★ AND SHUT THE RESPONDER DOWN BEFORE RETURNING. The note at the failure path below says
     *     it in full: returning from main with a joinable std::thread runs ~thread(), which calls
     *     std::terminate — so this POLITE REFUSAL exited with SIGABRT, systemd read a crash rather
     *     than a decision, and restarted it every few seconds for ever. Measured on the Pi
     *     (2026-08-26): "leaving it to that one" immediately followed by "terminate called without
     *     an active exception" and a unit in auto-restart, which is exactly the "the radio is
     *     broken and rebooting does not fix it" diagnosis that note warns about.
     *  ★ The comment at claimRadioLock says "Refusing is not an error... a failure code here would
     *    put a red line in a journal for a non-event." It was putting a CRASH there instead. */
    if (!willBeFrontDoor && !claimRadioLock(g_myRadioSerial)) { LocalSdrShim::stopMdns(); return 0; }

    /* ★★★ A RADIO BEHIND THE FRONT DOOR ANSWERS THIS MACHINE ONLY ON ITS OWN PORT (security pass, 2026-11-12).
     *
     *  Every listener reaches a radio through the door: the app's /r/<id>, the directory, the tunnel and mDNS all
     *  connect to the ONE public port, and the door hands the live socket over (SCM_RIGHTS, fd_passing.h). The
     *  radio's own port (base+1+n, portForRadio) was nonetheless bound to 0.0.0.0 — setServeOnLan(true) above is
     *  what makes this process behave as a SERVING radio, and the bind address simply followed it. So 48001-48004
     *  answered the whole network, while the setup page told owners those ports were "this machine only" and
     *  Stuart believed the same. A direct connection skipped nothing the radio itself enforces (PIN, bans and
     *  caps all run here), but it was a second way in that nobody had chosen.
     *  ★★ ONLY THE ADDRESS CHANGES. g_serveOnLan stays true, so loopback-is-owner trust stays OFF, and the
     *     owner's rate, FFT and bandwidth caps and gain locks stay ON — exactly as now. A handed-over socket is
     *     the ORIGINAL CLIENT's socket, so its peer address is still the client's, never 127.0.0.1
     *     (scripts/test-radio-ports-local.mjs proves both).
     *  ★★ ONLY WHEN THE DOOR CAN ACTUALLY REACH US. The hand-off socket is the only other way in, so it is
     *     PROVED before the port is narrowed: the real path is bound once here (and removed again —
     *     listenForHandoff binds it for good once the server is up). No usable hand-off directory, or a path the
     *     socket cannot take, and the radio keeps its port on the network and says so: a radio reachable the old
     *     way is better than one reachable no way at all. After claimRadioLock, deliberately — the probe unlinks
     *     the path, and before the lock it could pull the socket out from under another copy of this radio.
     *  ★ Not the handheld's radio (already 127.0.0.1 — serveOnLan is false there), not the door itself, not Simple
     *    mode (one process, one radio, the base port IS the radio), not a server with no config. */
    if (!willBeFrontDoor && !g_handheldChild && o.radioGiven && vsconfig::needsFrontDoor(g_serverConfig)
        && !g_myRadioSerial.empty()) {
        g_radioBehindDoor.store(true);
        const std::string dir = handoffDir();
        std::string perr = "no usable directory for the hand-off sockets";
        const std::string sockPath = dir.empty() ? std::string() : dir + "/" + g_myRadioSerial + ".sock";
        const int probe = sockPath.empty() ? -1 : vibe::fdListen(sockPath, perr);
        if (probe >= 0) {
            ::close(probe);
            ::unlink(sockPath.c_str());
            LocalSdrShim::setBindLocalOnly(true);
            std::printf("VibeServer: this radio's own port answers this machine only (127.0.0.1) — listeners "
                        "come in through the front door\n");
        } else {
            std::fprintf(stderr, "VibeServer: the front door cannot hand connections to this radio (%s) — its own "
                                 "port stays open on the network so it can still be reached\n", perr.c_str());
        }
    }

    if (willBeFrontDoor) {
        port = LocalSdrShim::startFrontDoor(g_serverConfig.port, err);
        if (port <= 0) {
            std::fprintf(stderr, "VibeServer: the front door could not start — %s\n", err.c_str());
            return 1;
        }
        std::printf("VibeServer: front door on port %d — the radios are behind it\n", port);
        // ★ NOW the port is real. See the deferral above.
        if (!g_mdnsPendingLabel.empty() && !g_mdnsPendingIp.empty()) {
            LocalSdrShim::startMdnsService(g_mdnsPendingLabel, g_mdnsPendingIp, port, g_mdnsPendingPin);
            std::printf("VibeServer: advertising as %s.local (%s) and _vibesdr._tcp on %d (front door)\n",
                        g_mdnsPendingLabel.c_str(), g_mdnsPendingIp.c_str(), port);
            g_mdnsPendingLabel.clear();
        }
        for (size_t i = 0; i < g_serverConfig.radios.size(); i++) {
            const auto& r = g_serverConfig.radios[i];
            if (!r.enabled || !r.configured) continue;
            // ★ "this machine only": each radio binds 127.0.0.1 behind the door (setBindLocalOnly) — and says so
            //   in its own log if it cannot, which is the one case this line would be wrong.
            std::printf("  %-22s port %d (this machine only)\n", (r.label.empty() ? r.driver : r.label).c_str(),
                        vsconfig::portForRadio(g_serverConfig, i));
        }
        frontDoorOnly = true;
        g_amFrontDoor.store(true);
        /* ★★★ V12 beta98 THE DOOR OWNS NO RADIO, SO IT HAS NO RADIO PIN (Stuart 11-28: "a whole-server PIN blocks everything;
         *  a radio's PIN only blocks that radio"). Its config was flattened from the PRIMARY radio's entry, which carried that
         *  radio's own PIN into the door (setVibeServerRadioAuth above): the door then asked for it — the landing, the gallery,
         *  the maps and the directory links all locked by one radio's PIN. Only the server's PIN guards the door; the radio's
         *  own process still guards the radio with it. */
        LocalSdrShim::setVibeServerRadioAuth(std::string());
        applyCommunityDoorRadios(g_serverConfig);   // ★★ beta95 the door's community.json = every radio's layers
        // ★ NOW the port is real — same deferral as the mDNS advert above.
        g_dirPort = port;
        g_pocketPort.store(port);
        /* ★ THE ROOT SERVICE'S :80 RULE NEEDS THIS PORT — the captive check arrives on 80 and is
         *  redirected here. Written into OUR directory (the only place we can write); the root side
         *  reads digits only. Pocket boxes only. */
        if (vibepocket::enabled()) {
            /* ★★★ THE CAPTIVE STATE IS LIVE FROM THE MOMENT THE DOOR OPENS (Stuart's v8 card, 2026-10-10: the
             *  sheet opened on the SECOND join, never the first). It used to be read only by the main loop,
             *  ~850 lines of start-up after the door began answering — and the root service raises the hotspot
             *  as soon as this door accepts a connection. A phone joining in that gap got the 503 page instead
             *  of the redirect, concluded there was nothing to sign in to, and never asked again. So a thread of
             *  its own: one read NOW, before the port file tells the root side where we are, then every second.
             *  Readers of the flags are atomics; setInternet is an atomic store. */
            auto pocketPoll = [] {
                const auto ps = vibepocket::readState();
                const bool ap = vibepocket::apMode(ps);
                vibepocket::setApActive(ap);
                LocalSdrShim::setCaptiveActive(ap);
                // ★★ The tunnel follows NetworkManager's own verdict ("full" connectivity), as the root
                //    service reports it — never on a hotspot, and paused the moment the internet goes.
                //  ★★ …unless the box is ALSO wired (2026-10-13): then the hotspot is not its only link, and the
                //     root service reports NM's verdict for the wired upstream (a Pi 3 on its hotspot, cable in).
                vibedir::setInternet((!ap || ps.wired) && ps.internet);
            };
            pocketPoll();
            std::thread([pocketPoll] {
                while (!g_stop) {
                    std::this_thread::sleep_for(std::chrono::seconds(1));
                    pocketPoll();
                }
            }).detach();
            std::string perr;
            if (!vibepocket::writePrivate(vibepocket::paths().portFile, std::to_string(port) + "\n", perr))
                std::fprintf(stderr, "VibeServer: pocket — %s\n", perr.c_str());
        }
        if (g_applyDirectory) g_applyDirectory(g_serverConfig, false);
        // ★★ The moving-location worker: the DOOR alone looks the town up; every process republishes it.
        g_locFollow.store(g_serverConfig.locFollow);
        vsmoveloc::start([] { return g_locFollow.load(); });
        // ★★★ THE FRONT DOOR IS NOBODY'S RADIO. The config loader falls back to "the first radio
        //     that is ready" when none was named — which is right for a single-radio server and
        //     exactly wrong here: this process then wore the RSP's identity, so the router saw a
        //     request for that radio as "that is me" and answered it locally with a 503, while the
        //     landing page showed the RSP's listener count and frequency range as its own.
        // ★ One line, several symptoms. Clearing it is what makes "not mine" true for every radio.
        g_myRadioSerial.clear();
        // ★ Someone else owns the radios (Android: the app itself). Route to them, start none.
        if (!o.noSupervise) superviseRadios(argv[0], g_serverConfig);
        else std::printf("VibeServer: not starting radios — the host runs them\n");
    } else if (const vsconfig::RadioConfig* bz = beastRadioFor(o, willBeFrontDoor, g_serverConfig)) {
        /* ★★ V12 beta96 AN "ADS-B BEAST FEED (from another receiver)" RADIO — no hardware, nothing detected or claimed: the
         *  ADS-B map from another receiver's Beast output (docs/v12/ADSB-FEED.md). Named, never inferred. */
        std::string h; int bp = 0;
        if (!vibe::beast::parseHostPort(bz->beastIn, h, bp, err)) { err = "the Beast feed's address: " + err; port = -1; }
        else {
            std::printf("VibeServer: ADS-B Beast feed radio %s — reading %s (no SDR)\n", bz->serial.c_str(), vibe::beast::hostPortText(h, bp).c_str());
            port = shim.startBeast(h, bp, err);
        }
    } else if (const vsconfig::RadioConfig* tz = tefRadioFor(o, willBeFrontDoor, g_serverConfig)) {
        /* ★★ A TEF6686 over XDR: its line-out audio and RDS, one shared dial, no spectrum (tef_source.h). The serial port
         *  and the audio are the owner's own words (tefPort, tefAudio); a receiver not answering yet is not a failure —
         *  the radio runs and tells every listener why it is quiet, and the link retries every 3 s. */
        LocalSdrShim::TefStart ts;
        ts.port = tz->tefPort.empty() ? "/dev/ttyUSB0" : tz->tefPort;
        ts.audio = tz->tefAudio.empty() ? "auto" : tz->tefAudio;
        ts.deemphUs = tz->tefDeemph == 75 ? 75 : tz->tefDeemph == 0 ? 0 : 50;
        ts.agc = tz->tefAgc >= 0 && tz->tefAgc <= 3 ? tz->tefAgc : -1;   // ★ the owner's RF AGC, re-sent on every (re)connect
        ts.input = tz->tefInput; ts.mixer = tz->tefMixer;                   // ★ the sound card's input + levels, set before capture
        ts.clipGuard = tz->tefClipGuard; ts.levelMode = tz->tefLevelMode;  // ★★ 12-10 the clipping protection + level mode
        ts.freqHint = o.freq;
        ts.ownerLock = o.icomTuneLock;   // ★ the Icom's "Only I may tune this radio", the same switch for a TEF
        std::printf("VibeServer: TEF6686 receiver %s — serial %s, audio %s\n", tz->serial.c_str(), ts.port.c_str(), ts.audio.c_str());
        port = shim.startTef(ts, err);
    } else if (!o.useUsb) {
        port = shim.startTcp(o.tcpHost, o.tcpPort, o.freq, o.rate, o.gain,
                             o.fftSize, o.fftRate, o.mode, err);
    } else if (o.icomGiven) {
        // ★ An Icom named on the command line (`--icom`): no discovery, no other radio considered.
        std::printf("VibeServer: using an Icom at %s (receive only)\n", o.icomPort.c_str());
        port = startIcomFrom(o, o.icomPort, "", err);
    } else if (o.radioGiven) {
        // ★ Resolve a serial to today's index. Done HERE, at start, so a radio that has moved in
        //   the list since the config was written still lands on the right hardware.
        // ★★★ ONE ENUMERATION, ONE ANSWER. Resolving a serial to a flat index and then decomposing
        //     that index against freshly counted per-driver totals is racy: the counts move. With
        //     three radios starting together, the first process claimed the RSP, SDRplay then
        //     reported one device fewer, and the other two were routed into the AIRSPY branch —
        //     both failing with "no Airspy HF+ at that index", including the RTL dongle
        //     (measured 2026-08-08). So take the driver and its own index from the SAME lookup.
        if (!o.radioSerial.empty()) {
            std::string drv; int drvIdx = -1;
            const auto detectedNow = vibe::detectRadios();
            for (const auto& r : detectedNow)
                if (r.serial == o.radioSerial) { drv = r.driver; drvIdx = r.driverIndex; break; }
            /* ✗ NO "THE ONLY OTHER USRP" FALLBACK (591c160ff, beta82 — taken out 2026-11-18). It opened any lone B2xx
             *  in place of a configured one whose serial was not on the bus, on the guess that a B210's serial changes
             *  with its firmware. Stuart: "if the user switches the b210 for another we would simply use that in place
             *  of the original? … that isnt right as we dont do that with other SDR's". A different serial is a
             *  different radio until the owner says otherwise — the setup page's "USB bus changed" REPLACE, as for
             *  every other SDR. (The 30AA038 → 0000000004BE case was never shown to be the same board.) */
            /* ★ V12 RX888: a configured RX888 whose serial is not on the bus may simply be COLD — powered up in the Cypress
             *  ROM bootloader (04b4:00f3), which has no serial until our firmware is in. Load every cold board, then look
             *  again. Only for an RX888 in the config: nothing else ever loads firmware into a board it was not asked to. */
            if (drvIdx < 0) {
                bool cfgRx888 = false, cold = false;
                for (const auto& rc : g_serverConfig.radios) if (rc.serial == o.radioSerial && rc.driver == "rx888") cfgRx888 = true;
                if (cfgRx888) for (const auto& d : vibe::Rx888Source::list()) cold |= d.boot;
                if (cold) {
                    std::string log, e;
                    if (!vibe::Rx888Source::primeColdDevices(log, e)) std::fprintf(stderr, "VibeServer: RX888 firmware: %s\n", e.c_str());
                    if (!log.empty()) std::printf("%s", log.c_str());
                    for (const auto& r : vibe::detectRadios())
                        if (r.serial == o.radioSerial) { drv = r.driver; drvIdx = r.driverIndex; break; }
                }
            }
            /* ★★★ 12-18 A USRP SAVED UNDER ITS PRE-FIRMWARE SERIAL (0000000004BE — usrp_source.cpp walkReal): the board now
             *  lists by its own serial, which no config entry names. Take the B2xx that no other saved radio claims — the one
             *  this entry always meant — so a radio set up before this fix keeps its settings. Only for that generic serial:
             *  any real serial still has to match (03b15723e, a different serial is a different radio). */
            if (drvIdx < 0 && o.radioSerial == "0000000004BE") {
                for (const auto& r : vibe::detectRadios()) {
                    if (r.driver != "usrp") continue;
                    bool claimed = false;
                    for (const auto& rc : g_serverConfig.radios) if (rc.serial == r.serial && rc.configured) claimed = true;   // ★ a blank entry the app added for it does not
                    if (claimed) continue;
                    std::fprintf(stderr, "VibeServer: the USRP saved as 0000000004BE (its serial before its firmware) is %s\n", r.serial.c_str());
                    drv = r.driver; drvIdx = r.driverIndex; break;
                }
            }
            if (drvIdx < 0) {
                /* ★★ AND SAY WHAT *IS* THERE. "no radio with serial X" leaves the owner comparing
                 *    a string against hardware they cannot see, when we have just enumerated it.
                 *    On a machine where the radio is present but reporting a different serial —
                 *    or absent because a chroot cannot see the USB device at all — this line is
                 *    the difference between a diagnosis and a guess. */
                std::fprintf(stderr, "VibeServer: no radio with serial %s is attached\n",
                             o.radioSerial.c_str());
                const auto all = vibe::detectRadios();
                const int rspListed = rspListedIn(all);   // ★ straight after the enumeration it describes
                /* ★★★ AND TELL THE SETUP PAGE, NOT ONLY THE JOURNAL (Stuart, 2026-10-04). The file
                 *  says "not found since T"; whether that is UNPLUGGED or LENT is judged by the front
                 *  door with the USB bus as witness (sdr_presence.h) — this process only reports. */
                bool known = false;
                {
                    const vsconfig::RadioConfig* me = nullptr;
                    for (const auto& r : g_serverConfig.radios)
                        if (r.serial == o.radioSerial) { me = &r; break; }
                    // ★★ An RSP lent to OpenWebRX is exactly "not listed by the driver" — so ask the
                    //    bus whether another program is holding a radio of this kind before calling
                    //    it anything (sdr_presence.h). Read-only: descriptors and sysfs.
                    // ★ vibe::radioRecordState — the one rule for what an attempt records (sdr_presence.h).
                    if (me) {
                        const auto bus = vibe::usbBusCounts();
                        known = std::string(vibe::radioRecordState(me->driver, false, false, false,
                                                                   bus.forDriver(me->driver), bus.claimedForDriver(me->driver),
                                                                   runningOursOf(g_serverConfig, *me), rspListed)) == "busy";
                    }
                    if (known) std::fprintf(stderr, "VibeServer: radio %s is in use by another program on this "
                                                    "machine — it will be picked up as soon as that program lets go\n",
                                            o.radioSerial.c_str());
                    radioStatusWrite(o.radioSerial, me ? me->driver : "", known ? "busy" : "notfound",
                                     known ? "another program on this machine has it"
                                           : all.empty() ? "no radios are detected at all"
                                                         : "the driver did not list this serial");
                }
                // ★ Not "check the USB connection" about a radio we have just proved is plugged in and held.
                if (known) {
                } else if (all.empty()) {
                    std::fprintf(stderr, "VibeServer: no radios are detected at all — check the "
                                         "USB connection and permissions\n");
                } else {
                    std::fprintf(stderr, "VibeServer: detected instead:\n");
                    for (const auto& r : all)
                        std::fprintf(stderr, "  %s  driver=%s  serial=%s\n",
                                     r.name.c_str(), r.driver.c_str(),
                                     r.serial.empty() ? "(none)" : r.serial.c_str());
                }
                /* ★★★ _Exit, NOT return. Threads are already running by this point — the mDNS
                 *  responder, the directory announcer — and returning from main() destroys their
                 *  joinable std::thread objects, which is std::terminate: "terminate called without
                 *  an active exception", SIGABRT, and systemd restarting us every second. Seen on the
                 *  Pi 2026-09-08 when the V4's USB identity wedged: 44 restarts hammering a dongle
                 *  that needed a power cycle, and an ABRT in the journal that read as a crash in the
                 *  receiver. A missing radio is a clean, reportable exit. */
                /* ★★★ A MISSING RADIO WAITS FOR ITS USB DEVICE, NOT FOR A TIMER (Stuart, 2026-11-18: "dont want a
                 *  process to be constantly running if a radio is not responding as long as the radio comes back
                 *  when it returns"). Almere's absent B210 was restarted every 5 s — 6,155 times by 17:08, each
                 *  one logging a dozen lines and pushing the useful journal out of the diagnostics.
                 *  - NOT ON THE BUS (notfound): exit kRadioAbsentExit. vibeserver@.service does not restart that
                 *    status; plugging any SDR in starts vibeserver-radios-replug.service (99-vibeserver-sdr.rules),
                 *    which starts every configured radio that is not running.
                 *  - HELD BY ANOTHER PROGRAM (busy): letting go fires no USB event, so it is still retried — every
                 *    30 s instead of every 5, which is what "picked up as soon as that program lets go" costs.
                 *  ★ Off Linux (a Mac, no systemd) the status is just a failure, as before. */
                std::fflush(stderr);
                if (known) { std::this_thread::sleep_for(std::chrono::seconds(25)); std::_Exit(1); }
                std::fprintf(stderr, "VibeServer: radio %s will start by itself when it is plugged in\n",
                             o.radioSerial.c_str());
                std::fflush(stderr);
                std::_Exit(kRadioAbsentExit);
            }
            /* ★ NAME EVERY SOURCE. The comment in local_sdr_shim's rate branch records that a
             *   two-source world written as "the other one" mis-handles the third every time;
             *   this is the fourth, and it gets its own branch rather than falling into the
             *   dongle's `else`, which would start an RTL capture against a HackRF index. */
            if (drv == "icom") {
                /* ★★★ THE SIXTH SOURCE, AND NOT AN IQ ONE. Named, never inferred — "else means dongle"
                 *     would start an RTL capture against an Icom's index. The radio is found again by
                 *     its USB serial (which carries the model), unless the owner pinned a port. */
                /* ★★ Matched by the CONFIG serial ("IC-7300_03001234" — icom::configSerialOf), never the raw USB one,
                 *    which carries a space; and the RAW one is what names the model (modelBySerial). */
                std::string where = o.icomPort, rawSerial = o.radioSerial;
                {
                    const auto icoms = icom::listUsbIcoms();
                    if (const icom::UsbIcom* u = icom::findByConfigSerial(icoms, o.radioSerial)) {
                        if (where.empty() || where == "usb") where = u->path;
                        if (!u->serial.empty()) rawSerial = u->serial;
                    }
                }
                port = startIcomFrom(o, where.empty() ? "usb" : where, rawSerial, err);
            } else
            if (drv == "hackrf")
                port = shim.startHackRf(drvIdx, o.freq, o.rate, o.gain,
                                        o.fftSize, o.fftRate, o.mode, err);
            /* ★★★ THE AIRSPY R2 / MINI, THE FIFTH SOURCE. Before this branch existed "airspy"
             *     fell into the dongle's `else` below and started an RTL capture against an
             *     Airspy's driver index — "else means dongle", once more. Named, not inferred. */
            else if (drv == "airspy")
                port = shim.startAirspy(drvIdx, o.freq, o.rate, o.gain,
                                        o.fftSize, o.fftRate, o.mode, err);
            /* ★ V12: THE ETTUS USRP B2xx, the seventh source — named, never left to the dongle's `else`. On a build
             *  without UHD (armhf, i386) startUsrp fails at once with words, and detectRadios never lists one there. */
            else if (drv == "usrp")
                port = shim.startUsrp(drvIdx, o.freq, o.rate, o.gain,
                                      o.fftSize, o.fftRate, o.mode, err);
            /* ★ V12: THE RX888 MkII, the eighth source — named. Off Linux amd64/arm64 startRx888 fails at once with words,
             *  and detectRadios never lists one there. */
            else if (drv == "rx888")
                port = shim.startRx888(drvIdx, o.radioSerial, o.rate, o.agcLock == 1 ? -1 : o.gain, o.fftSize, o.fftRate, o.mode, err);   // ★ locked on = AUTO from the start
            else if (drv == "airspyhf")
                port = shim.startAirspyHf(drvIdx, o.freq, o.rate, o.gain,
                                          o.fftSize, o.fftRate, o.mode, err);
            else if (drv == "sdrplay")
                port = shim.startSdrplay(drvIdx, o.freq, o.rate, o.gain,
                                         o.fftSize, o.fftRate, o.mode, err);
            else
                port = shim.start(-(drvIdx + 1), 0, 0, o.freq, o.rate, o.gain,
                                  o.fftSize, o.fftRate, o.mode, err);
            std::printf("VibeServer: using %s %d (serial %s)\n",
                        drv.c_str(), drvIdx, o.radioSerial.c_str());
            /* ★★ NAMED BUT NOT OPENED is a different fact from "not there": the device is on the bus
             *  and something — another program, a wedged chip — has it. Recorded as such, so the page
             *  never calls a radio that is plainly attached "unplugged". Opened = the record goes. */
            if (port <= 0) {
                // ★ An RTL's open says LIBUSB_ERROR_BUSY in its own words; the others, the bus can.
                const bool rtlBusy = drv == "rtlsdr" && err.find("failed: -6 ") != std::string::npos;
                // ★ vibe::radioRecordState — the one rule for what an attempt records (sdr_presence.h).
                const char* state = "openfailed";
                const auto bus = vibe::usbBusCounts();
                for (const auto& r : g_serverConfig.radios)
                    if (r.serial == o.radioSerial) {
                        state = vibe::radioRecordState(drv, true, false, rtlBusy, bus.forDriver(drv),
                                                       bus.claimedForDriver(drv), runningOursOf(g_serverConfig, r), -1);
                        break;
                    }
                radioStatusWrite(o.radioSerial, drv, state, err);
            } else {
                radioStatusClear(o.radioSerial);
                /* ★★★ AND WHEN WE LEND IT OUT AND CANNOT TAKE IT BACK. The shim learns that only by
                 *  failing a take-back; this decides whether the failure PROVES another program has
                 *  it, tells the shim (which then says so to listeners) and records it for the front
                 *  door, whose radio list and setup page cannot see inside this process. */
                std::string myLabel;
                for (const auto& r : g_serverConfig.radios)
                    if (r.serial == o.radioSerial) { myLabel = r.label.empty() ? r.driver : r.label; break; }
                LocalSdrShim::setRadioDisplayName(vsconfig::publicLabel(myLabel));
                const std::string mySerial = o.radioSerial, myDrv = drv;
                LocalSdrShim::setRadioBusyHook([mySerial, myDrv](const std::string& why) {
                    if (why.empty()) { radioStatusClear(mySerial); return; }
                    vsconfig::ServerConfig srv; std::string e;
                    if (!vsconfig::loadServer(g_configPath, srv, e)) srv = g_serverConfig;
                    const vsconfig::RadioConfig* me = nullptr;
                    for (const auto& r : srv.radios) if (r.serial == mySerial) { me = &r; break; }
                    const bool rtlBusy = myDrv == "rtlsdr"
                                      && why == "the radio is in use by another program on this machine";
                    const bool known = me && radioKnownInUse(srv, *me, vibe::usbBusCounts(), rtlBusy,
                                                             myDrv == "sdrplay" ? rspListedWithout(mySerial) : -1);
                    LocalSdrShim::setRadioInUseElsewhere(known);
                    if (known) radioStatusWrite(mySerial, myDrv, "busy", why);
                });
            }
        } else {
        // ★★★ PICK A RADIO OUT OF THE FLAT LIST — the SAME list vs_device_count() and
        //     vs_device_name() publish, so "the third radio" means the same thing to the setup
        //     screen, the config API and this. Until now `--device N` reached ONLY the dongle
        //     path (its error even says "RTL-SDR index N out of range"), and there was no way at
        //     all to name an RSP or an Airspy: you got whichever the discovery chain preferred.
        //     With three radios on one machine that is not a preference, it is a lottery.
        const int nRtl = (int)rtlsdr_get_device_count();
        const int nRsp = vibe::SdrplaySource::deviceCount();
        const int nAhf = vibe::AirspyHfSource::deviceCount();
        /* ★★★ AND THE HACKRF, WHICH THIS CHAIN WOULD OTHERWISE MISROUTE. The order here MUST
         *     match detectRadios(), because the whole point of this block is that "the third
         *     radio" means the same thing everywhere — the setup screen, the config API and this.
         *     detectRadios() appends HackRF LAST, so it is last here too, and adding it anywhere
         *     else would silently renumber every existing radio on a machine that has one. */
        /* ★★★ AND THE AIRSPY R2 / MINI, appended AFTER the HackRF in detectRadios() so no
         *     existing index moves — so it is tested first here, above the HackRF's range. */
        const int nHrf = vibe::HackRfSource::deviceCount();
        // ★★★ AND THE ICOM, appended after the R2/Mini in detectRadios() — so it is tested first here.
        const int nAsp = vibe::AirspySource::deviceCount();
        const auto icoms = icom::listUsbIcoms();
        // ★ V12: AND THE USRP B2xx, appended after the Icom in detectRadios() — so it is tested first of all here.
        const int nBeforeUsrp = nRtl + nRsp + nAhf + nHrf + nAsp + (int)icoms.size();
        // ★ V12: AND THE RX888, appended after the USRP in detectRadios() — so tested before it here.
        const int nBeforeRx888 = nBeforeUsrp + vibe::UsrpSource::deviceCount();
        if (o.radio >= nBeforeRx888 && o.radio < nBeforeRx888 + vibe::Rx888Source::deviceCount()) {
            std::printf("VibeServer: using RX888 %d (experimental)\n", o.radio - nBeforeRx888);
            port = shim.startRx888(o.radio - nBeforeRx888, "", o.rate, o.agcLock == 1 ? -1 : o.gain, o.fftSize, o.fftRate, o.mode, err);
        } else
        if (o.radio >= nBeforeUsrp && o.radio < nBeforeUsrp + vibe::UsrpSource::deviceCount()) {
            std::printf("VibeServer: using USRP %d (experimental)\n", o.radio - nBeforeUsrp);
            port = shim.startUsrp(o.radio - nBeforeUsrp, o.freq, o.rate, o.gain,
                                  o.fftSize, o.fftRate, o.mode, err);
        } else
        if (o.radio >= nRtl + nRsp + nAhf + nHrf + nAsp
            && o.radio < nRtl + nRsp + nAhf + nHrf + nAsp + (int)icoms.size()) {
            const auto& u = icoms[(size_t)(o.radio - nRtl - nRsp - nAhf - nHrf - nAsp)];
            std::printf("VibeServer: using %s at %s (receive only)\n", u.model.c_str(), u.path.c_str());
            port = startIcomFrom(o, u.path, u.serial, err);
        } else
        if (o.radio >= nRtl + nRsp + nAhf + nHrf) {
            std::printf("VibeServer: using Airspy R2/Mini %d\n",
                        o.radio - nRtl - nRsp - nAhf - nHrf);
            port = shim.startAirspy(o.radio - nRtl - nRsp - nAhf - nHrf, o.freq, o.rate, o.gain,
                                    o.fftSize, o.fftRate, o.mode, err);
        } else if (o.radio >= nRtl + nRsp + nAhf) {
            std::printf("VibeServer: using HackRF %d (experimental)\n",
                        o.radio - nRtl - nRsp - nAhf);
            port = shim.startHackRf(o.radio - nRtl - nRsp - nAhf, o.freq, o.rate, o.gain,
                                    o.fftSize, o.fftRate, o.mode, err);
        } else if (o.radio >= nRtl + nRsp) {
            std::printf("VibeServer: using Airspy HF+ %d\n", o.radio - nRtl - nRsp);
            port = shim.startAirspyHf(o.radio - nRtl - nRsp, o.freq, o.rate, o.gain,
                                      o.fftSize, o.fftRate, o.mode, err);
        } else if (o.radio >= nRtl) {
            std::printf("VibeServer: using SDRplay RSP %d\n", o.radio - nRtl);
            port = shim.startSdrplay(o.radio - nRtl, o.freq, o.rate, o.gain,
                                     o.fftSize, o.fftRate, o.mode, err);
        } else {
            std::printf("VibeServer: using RTL-SDR %d\n", o.radio);
            port = shim.start(-(o.radio + 1), 0, 0, o.freq, o.rate, o.gain,
                              o.fftSize, o.fftRate, o.mode, err);
        }
        }
    } else if (!o.deviceGiven && vibe::AirspyHfSource::deviceCount() > 0) {
        std::printf("VibeServer: Airspy HF+ detected\n");
        port = shim.startAirspyHf(0, o.freq, o.rate, o.gain,
                                  o.fftSize, o.fftRate, o.mode, err);
    } else if (!o.deviceGiven && vibe::AirspySource::deviceCount() > 0
                              && vibe::SdrplaySource::deviceCount() == 0
                              && rtlsdr_get_device_count() == 0) {
        /* ★★★ THE AIRSPY R2 / MINI IN THE DISCOVERY CHAIN. Without this branch an R2 alone on a
         *     headless box fell to the dongle's `else`, found no RTL and reported "no SDR found"
         *     — the RSP's fault of 2026-08-02, one radio later.
         *  ★★ Reached only when no RTL and no RSP is attached (the HF+ has already been taken
         *     above), so a machine that works today picks the same radio tomorrow. The RTL test
         *     is explicit for the reason the HackRF note below gives: the dongle is the `else`.
         *  ★ AHEAD of the HackRF, which is experimental — the HackRF branch also requires that no
         *    R2/Mini is attached, so an untested driver never wins over one that works. */
        std::printf("VibeServer: Airspy R2/Mini detected\n");
        port = shim.startAirspy(0, o.freq, o.rate, o.gain,
                                o.fftSize, o.fftRate, o.mode, err);
    } else if (!o.deviceGiven && vibe::HackRfSource::deviceCount() > 0
                              && vibe::SdrplaySource::deviceCount() == 0
                              && vibe::AirspySource::deviceCount() == 0
                              && rtlsdr_get_device_count() == 0) {
        /* ★★★ LAST IN THE DISCOVERY CHAIN TOO, AND THE RTL COUNT IS PART OF THAT. An experimental
         *     driver nobody here can test must never be picked ahead of a radio that works, so it
         *     is reached only when no RTL, no RSP and no HF+ is attached — i.e. when the HackRF is
         *     the only radio on the machine.
         *  ★★ The RTL check has to be EXPLICIT, because the dongle is not a branch above this one:
         *     it is the final `else`. Testing only for the drivers with their own `else if` above
         *     reads as "nothing else is here" and is not — a machine with a dongle AND a HackRF
         *     would have silently switched to the untested radio. That is the "else means dongle"
         *     trap this file has already fixed twice, arriving from the other direction. */
        std::printf("VibeServer: HackRF detected (experimental)\n");
        port = shim.startHackRf(0, o.freq, o.rate, o.gain,
                                o.fftSize, o.fftRate, o.mode, err);
    } else if (!o.deviceGiven && vibe::SdrplaySource::deviceCount() > 0) {
        // ★★★ AND THE RSP, WHICH THIS CHAIN STILL DID NOT ASK FOR. Exactly the fault the note
        // above describes for the Airspy, one radio later: an RSP1B on the bus — named correctly
        // by lsusb, and sdrplay_api_GetDevices returning it with a serial — fell through to the
        // RTL branch, found no dongle, and was reported as "no SDR found — is it plugged in?"
        // (Raspberry Pi, 2026-08-02). The shim has had startSdrplay() all along; nothing called it
        // on a headless box, because until today that box had no SDRplay API installed to build
        // against, so the gap could not show.
        // ★ A three-radio project needs the discovery chain to know about three radios. If a
        //   fourth is ever added, this is the list that has to grow with it.
        std::printf("VibeServer: SDRplay RSP detected\n");
        port = shim.startSdrplay(0, o.freq, o.rate, o.gain,
                                 o.fftSize, o.fftRate, o.mode, err);
    } else if (!o.deviceGiven && vibe::Rx888Source::deviceCount() > 0 && rtlsdr_get_device_count() == 0
                              && vibe::HackRfSource::deviceCount() == 0 && vibe::UsrpSource::deviceCount() == 0) {
        /* ★ V12: THE RX888, reached unconfigured only when it is the only radio on the machine (the USRP's rule). */
        std::printf("VibeServer: RX888 detected (experimental)\n");
        port = shim.startRx888(0, "", o.rate, o.agcLock == 1 ? -1 : o.gain, o.fftSize, o.fftRate, o.mode, err);
    } else if (!o.deviceGiven && vibe::UsrpSource::deviceCount() > 0 && rtlsdr_get_device_count() == 0
                              && vibe::HackRfSource::deviceCount() == 0) {
        /* ★ V12: THE USRP B2xx, LAST IN THE CHAIN — the HackRF's rule: an experimental driver nobody here can test is
         *  reached only when it is the only radio on the machine (every other driver has its own branch above, and the
         *  dongle is the final `else`, so its count is tested explicitly — "else means dongle" from the other side). */
        std::printf("VibeServer: USRP detected (experimental)\n");
        port = shim.startUsrp(0, o.freq, o.rate, o.gain,
                              o.fftSize, o.fftRate, o.mode, err);
    } else {
        port = shim.start(-(o.device + 1), 0, 0, o.freq, o.rate, o.gain,
                          o.fftSize, o.fftRate, o.mode, err);
    }
    if (port <= 0) {
        // ★★★ SHUT THE RESPONDER DOWN BEFORE RETURNING, or the process ABORTS instead of exiting.
        //     mDNS is started above, on its own std::thread. Returning from main with a joinable
        //     thread runs ~thread(), which calls std::terminate — so a clean, well-explained
        //     start-up failure became `terminate called without an active exception` and SIGABRT.
        //     ★★ AND THE ABORT IS WHAT MADE IT LOOK LIKE DEAD HARDWARE. systemd sees a crash, not
        //        a refusal, so it restarts on a 5-second timer for ever. The owner's diagnosis is
        //        "the radio is broken and rebooting does not fix it" (Stuart, 2026-08-10) when the
        //        truth was one out-of-range gain and a message printed just above, scrolling past
        //        five times a minute.
        //     ★ The two normal exits already call this; only the failure path did not. An exit
        //       path that skips the cleanup the other exits do is a bug waiting for its moment.
        LocalSdrShim::stopMdns();
        /* ★★★ V12 A RADIO THAT WILL NOT OPEN MUST NOT FLOOD THE JOURNAL (2026-11-17, a tester's B210: systemd restarted its
         *     process every 5 s for 90 minutes — 1,060 restarts — and the same three lines each time pushed everything else
         *     out of the 3 MB the diagnostics keep, including the moment it first broke). A radio process keeps a count of
         *     its consecutive failures beside its hand-off socket: the full reason is printed when it changes and every
         *     20th time, a one-line note otherwise, and it waits a little longer each time (5 s more a failure, at most a
         *     minute) before exiting, so systemd's restart is no longer a 5-second loop. A start clears the count. */
        const std::string reason = err.empty() ? std::string("(no reason given)") : err;
        int failN = 0; std::string lastReason;
        const std::string failFile = (!o.radioSerial.empty() && !handoffDir().empty())
                                   ? handoffDir() + "/" + o.radioSerial + ".openfail" : std::string();
        if (!failFile.empty()) {
            if (FILE* ff = std::fopen(failFile.c_str(), "r")) {
                char line[4096] = {0};
                if (std::fgets(line, sizeof line, ff)) failN = std::atoi(line);
                if (std::fgets(line, sizeof line, ff)) { lastReason = line; if (!lastReason.empty() && lastReason.back() == '\n') lastReason.pop_back(); }
                std::fclose(ff);
            }
            ++failN;
            if (FILE* ff = std::fopen(failFile.c_str(), "w")) { std::fprintf(ff, "%d\n%s\n", failN, reason.c_str()); std::fclose(ff); }
        }
        if (failN <= 1 || reason != lastReason || failN % 5 == 0)   // ★ 12-18 was 20: Almere's journal had rotated past the reason by attempt 2834
            std::fprintf(stderr, "VibeServer: failed to start — %s%s\n", reason.c_str(),
                         failN > 1 ? (" (attempt " + std::to_string(failN) + ")").c_str() : "");
        else
            std::fprintf(stderr, "VibeServer: still cannot open the radio (attempt %d) — the reason above stands\n", failN);
        if (failN > 1) std::this_thread::sleep_for(std::chrono::seconds(std::min(60, 5 * (failN - 1))));
        // Only offer the source hint when the failure could plausibly BE the source — a port
        // clash has nothing to do with rtl_tcp, and a wrong hint sends people hunting in the
        // wrong place.
        if (!o.useUsb && err.find("port") == std::string::npos)
            std::fprintf(stderr, "Is there an rtl_tcp listening on %s:%d?\n", o.tcpHost.c_str(), o.tcpPort);
        /* ★★★ 12-18 OUT WITHOUT THE STATIC TEARDOWN. `return 1` ran every global's destructor while the detached
         *  watchers (vibe-ft8deep, vibe-airm — they wake each minute) were still alive: on the Lenovo after a reboot the
         *  RSP1A failed to open (its driver service not up yet), slept the backoff, returned, and vibe-ft8deep read the
         *  benchmark hook as it was destroyed — SEGV, a core dump on every failed start. Nothing here needs a destructor:
         *  the radio never opened. */
        std::fflush(nullptr);
        std::_Exit(1);
    }
    /* ★★★ THE RTL-TCP FRONT DOOR, once the radio is open (see LocalSdrShim::startRtlTcpDoor). A door that cannot open is
     *  a refusal to start, said plainly — never a server that looks up with nothing behind it. */
    if (o.rtlTcpPort > 0) {
        const std::string why = shim.startRtlTcpDoor(o.rtlTcpPort);
        if (!why.empty()) { std::fprintf(stderr, "VibeServer: the RTL-TCP server did not start: %s\n", why.c_str()); LocalSdrShim::stopMdns(); shim.stop(); return 1; }
        std::printf("VibeServer: RTL-TCP server on port %d (local network only)\n", o.rtlTcpPort);
    }

    // ★★ V12 the radio opened: its failure count (and the backoff it drives) starts again from nothing — see the fail path
    if (!o.radioSerial.empty() && !handoffDir().empty()) ::unlink((handoffDir() + "/" + o.radioSerial + ".openfail").c_str());

    // ★★★ STATE THE BIAS-T, EVERY START, WHETHER OR NOT WE WANT IT ON.
    //
    //     A dongle's bias-T is a GPIO that holds its setting for as long as the device has power,
    //     so it outlives the program that set it. A receiver that never states a preference
    //     therefore INHERITS one — and on 2026-08-08 a V4 came up with its red light on and 4.5 V
    //     going out to the antenna, left there by a Windows tool used hours earlier on another
    //     machine. Nothing in VibeServer had ever turned it on, and nothing in VibeServer would
    //     ever have turned it off.
    //
    // ★★ WORSE THAN A WRONG SETTING: it is current out of the same USB budget, and DC into
    //    whatever is connected. The owner could not even SEE it — the server reports whether a
    //    radio HAS a bias-T, never whether it is on.
    // ★ Same principle as starting at minimum gain: assert a known safe state rather than
    //   discovering one. Off unless this radio's config asks for it.
    LocalSdrShim::instance().setBiasTee(g_runtimeConfig.biasT);

    // ★★★ AND THE AGC, HERE, AFTER THE RADIO IS OPEN. The start-up path applied gain limits, the
    //     resting gain and the AGC LOCK — but never the AGC ITSELF, so an owner who switched it on
    //     in the setup page got it only until the next restart, after which the server came back
    //     with it off while the page still said on. Stuart, 2026-08-21, having set it locked on:
    //     "still had to toggle it in the webclient for it to activate" — the toggle was not
    //     enabling a feature, it was doing the job this line should have done.
    //  ★★★ AND IT MUST BE AFTER THE OPEN, not with the other gain settings. setVibeAgcRtl raises the
    //      CEILING to the tuner's maximum by reading the device's gain table; with no device it
    //      sets the flag and returns, leaving the ceiling unset — and overloadTick does nothing
    //      without one. That is not a guess: it is exactly how this failed on Android, and the
    //      comment on the live-apply path already warns of it.
    //  ★ The live-apply path (a setup-page save) keeps its own call, so a change still takes effect
    //    without a restart; this is the half that was missing.
    LocalSdrShim::instance().setVibeAgcRtl(g_runtimeConfig.rtlAgc || g_runtimeConfig.agcLock == 1);
    // ★★ THE SAME PLACE, FOR THE SAME REASON — after the radio is open. This call was MISSING from
    //    the startup path (it existed only in the live-reload path), so `tunerBwAuto` in the config
    //    applied when the setup page was saved and was then silently LOST on every restart — the
    //    exact "I have to set it again on every load" symptom the config field was added to cure.
    LocalSdrShim::instance().setTunerBwAuto(g_runtimeConfig.tunerBwAuto);
    // ★ The rest of the protected set, asserted for the same reason: these all persist in the
    //   RADIO, so a value left by another program (or by this owner on a different radio) would
    //   otherwise be inherited silently. 0 / -1 mean "leave the radio's default alone".
    if (g_runtimeConfig.ppm != 0) LocalSdrShim::instance().setPpm(g_runtimeConfig.ppm);
    /* ★★ V12 AUTOMATIC FREQUENCY CORRECTION (vibe_afc.h, docs/v12/AUTO-PPM.md) — AFTER the manual ppm, which it sits on
     *  top of and never changes. Its store is per radio serial, like the DAB scan's; on the handheld it sits with that
     *  radio's memory (handheld/radio-<serial>.*), which Start+Select's reset also clears, and it keeps the switch too
     *  (the handheld has no setup page). ON by default: a config with no key reads as on, and nothing is applied until a
     *  confident measurement exists. */
    {
        std::string afcPath;
        if (g_handheldChild) {
            const char* hs = std::getenv("VIBE_HANDHELD_SERIAL");
            const std::string ser = hs && *hs ? std::string(hs) : g_myRadioSerial;
            afcPath = vsDataDir() + "/handheld/radio-" + hhcard::serialFile(ser) + ".afc.txt";
        } else {
            std::string tag;
            for (char c : g_myRadioSerial) if (std::isalnum((unsigned char)c) || c == '-' || c == '_') tag += c;
            afcPath = tag.empty() ? vsDataDir() + "/afc.txt" : vsDataDir() + "/afc-" + tag + ".txt";
        }
        LocalSdrShim::setAfcFile(afcPath, g_handheldChild);
        /* ★ V12 beta94 the ADS-B range outline (vibe_adsb_range.h): one set of files per radio serial, beside the AFC store. */
        {
            std::string tag;
            for (char c : g_myRadioSerial) if (std::isalnum((unsigned char)c) || c == '-' || c == '_') tag += c;
            LocalSdrShim::setAdsbRangeFiles(vsDataDir() + (tag.empty() ? std::string("/adsb-range") : "/adsb-range-" + tag));
        }
        LocalSdrShim::instance().setAutoPpm(g_handheldChild ? LocalSdrShim::afcHandheldOn(g_runtimeConfig.autoPpm)
                                                            : g_runtimeConfig.autoPpm);
    }
    /* ★★★ A RADIO CHILD IS BEHIND OUR OWN FRONT DOOR, SO IT MUST TRUST ITS X-Forwarded-For.
     *
     *  setTunnelLoopbackTrust() lives in directory.cpp, which runs in the FRONT DOOR ONLY. The
     *  door therefore un-masks tunnel visitors correctly — and the per-radio child, which is what
     *  actually serves the spectrum socket and answers secsLeftFor(), never heard about it. So in
     *  the child every visitor proxied from the door still arrived as 127.0.0.1 and was treated as
     *  "the person at the machine": the session limit waived and the countdown blank.
     *  ★★ MEASURED, Lenovo, 2026-09-13 — same radio, same moment:
     *       LAN     peerAddress='192.168.86.61'  loopback=0  ->  1800 s, counting
     *       tunnel  peerAddress='127.0.0.1'      loopback=1  ->  -1, EXEMPT
     *     and the door logged "trusting X-Forwarded-For from 2 proxy entries" while the child
     *     logged nothing at all. Android has one process and has always been right, which is why
     *     the XCover counted down and the Linux boxes did not.
     *  ★ GATED ON BEING A CHILD, not on a tunnel existing. A child is spawned by the front door
     *    and only the door talks to it over loopback, so that is the trust boundary — and the
     *    door already extends exactly this trust, so nothing new is exposed. A standalone server
     *    (no --radio-serial) keeps the safe default of believing nobody.
     *  ▶ Residual, unchanged by this: anything else with local access could forge the header on a
     *    loopback connection. That is the same exposure the front door already accepts, and is
     *    the trustedProxies item from the 2026-09-10 audit rather than something added here. */
    if (!o.radioSerial.empty()) {
        LocalSdrShim::setTunnelLoopbackTrust(true);
        std::printf("  radio child: X-Forwarded-For from the front door is believed\n");
    }

    /* ★★★ THE CONVERTER, ASSERTED AT START LIKE THE REST — and unconditionally, unlike the values
     *   above it. Those are "leave the radio's own default alone" settings, where 0 means "say
     *   nothing"; this one describes what is BOLTED TO THE AERIAL, and 0 is a real answer meaning
     *   "there is no converter". Setting it every time is what makes removing one take effect. */
    LocalSdrShim::instance().setConverter(g_runtimeConfig.converterOffsetHz,
                                          g_runtimeConfig.converterInputLoHz,
                                          g_runtimeConfig.converterInputHiHz);
    // ★ Set unconditionally, for the same reason the converter is: this is what makes turning it
    //   OFF take effect, and what puts a dongle left in direct sampling back on its tuner.
    LocalSdrShim::instance().setAutoDirectSampling(g_runtimeConfig.autoDirectSampling,
                                                   g_runtimeConfig.directSamplingBelowHz);
    if (g_runtimeConfig.autoDirectSampling)
        std::printf("  automatic direct sampling: below %.3f MHz the tuner is bypassed "
                    "(no gain control there)\n", g_runtimeConfig.directSamplingBelowHz / 1e6);
    if (g_runtimeConfig.converterOffsetHz != 0)
        std::printf("  converter: LO %.3f MHz — listeners see true RF, the tuner is offset\n",
                    g_runtimeConfig.converterOffsetHz / 1e6);
    if (g_runtimeConfig.ppb != 0) LocalSdrShim::instance().setAhfCalibrationPpb(g_runtimeConfig.ppb);
    if (g_runtimeConfig.directSampling >= 0)
        LocalSdrShim::instance().setDirectSampling(g_runtimeConfig.directSampling);
    if (g_runtimeConfig.biasT)
        std::printf("  bias-T: ON — this radio is putting DC on its feedline (from your settings)\n");

    // ── One forwarded port: route by prefix, hand the connection over ───────────────────────
    // ★★★ AFTER THE SERVER IS UP, NOT BEFORE. listenForHandoff needs a running server to attach
    //     its thread to, and registering it earlier failed with "server not running" — quietly,
    //     leaving every radio unreachable through the front door while each looked healthy on its
    //     own port (2026-08-08).
    {
        const std::string dir = handoffDir();
        if (dir.empty()) {
            std::fprintf(stderr, "VibeServer: nowhere to put the hand-off sockets — radios will "
                                 "only be reachable on their own ports, which stay open on the network\n");
        } else {
            /* ★★ THE HANDHELD'S RADIO: the supervisor names the socket (it may have no serial to key on) and hands over
             *  BARE paths — there is one radio, so no /r/<id>/ prefix (handheld.cpp startChildLocked). */
            const char* hhSock = g_handheldChild ? std::getenv("VIBE_HANDHELD_SOCK") : nullptr;
            if (hhSock && *hhSock) {
                std::string herr;
                if (!LocalSdrShim::listenForHandoff(hhSock, herr))
                    std::fprintf(stderr, "VibeServer: the handheld supervisor cannot reach this radio — %s\n", herr.c_str());
            } else if (!g_myRadioSerial.empty()) {
                const std::string me = dir + "/" + g_myRadioSerial + ".sock";
                std::string herr;
                if (LocalSdrShim::listenForHandoff(me, herr))
                    LocalSdrShim::setPathPrefix("/r/" + vsconfig::radioId(g_myRadioSerial),
                                            "/r/" + g_myRadioSerial);
                else if (LocalSdrShim::bindLocalOnly())
                    // ★★ The probe above proved this path moments ago, so this should never happen — but if it does, a
                    //    radio with a local-only port and no hand-off is reachable by nobody, and the owner must be told.
                    std::fprintf(stderr, "VibeServer: not accepting handed-over connections — %s. ★ This radio's own "
                                         "port answers this machine only, so NOBODY can reach it until it restarts\n",
                                 herr.c_str());
                else
                    std::fprintf(stderr, "VibeServer: not accepting handed-over connections — %s\n",
                                 herr.c_str());
            }
            if (frontDoorOnly) {
                LocalSdrShim::setHandoffRouter([dir](const std::string& path, const std::string& head) -> std::string {
                    /* ★★★ THE PIN'D DOOR AND A LEGACY APP (BRIEF-v11 §5, the last hole). The setup
                     *     page mints its nonce HERE, so a bare /vibeserver/auth used to stay at the
                     *     door — and a 10.3.1 app on a PIN-protected server then presented a nonce
                     *     the radio process had never issued. The app names itself in User-Agent
                     *     ("VibeSDR/…", "VibeSDR Jr/…"), a browser never does — so an APP's bare
                     *     auth goes to the primary radio with its /connection, and the page's stays. */
                    auto uaIsApp = [&]() {
                        const size_t p = head.find("User-Agent: ");
                        return p != std::string::npos && head.compare(p + 12, 7, "VibeSDR") == 0;
                    };
                    /* ★★★ AND THE APP'S BARE /vibeserver/admin-ticket GOES WITH IT — ONE RULE, TWO
                     *     READERS (2026-10-01). A ticket is minted against a challenge, and a
                     *     challenge is only good at the process that ISSUED its nonce. The app's bare
                     *     auth went to the radio and its ticket request stayed here, so this door
                     *     refused every ticket the app asked for ("admin ticket refused" here, "admin
                     *     unlock granted" at the radio, the same second, on the Lenovo). The app then
                     *     opened its ADMIN page with no ticket — the landing page, and from it the
                     *     radio, beside the app already on it. A ticket is good on every process, so
                     *     minting it at the radio costs nothing. */
                    const bool appAuth = (path.rfind("/vibeserver/auth", 0) == 0
                                     || path.rfind("/vibeserver/admin-ticket", 0) == 0) && uaIsApp();
                    /* ★★★ A LEGACY CLIENT NEVER SAYS /r/<id>/ — SEND IT TO THE PRIMARY RADIO.
                     *     The App Store app (10.3.1, tree of 2026-07-29) strips any path from an
                     *     address on purpose and knows only host:port; the door arrived ten days
                     *     later (91bc7adf) and answered its bare /connection and WebSocket
                     *     upgrades with 503, which that app can only show as "Connection Error"
                     *     (xavxx, Discord, 2026-09-17). The V11 rule (BRIEF-v11-compatibility §5):
                     *     a legacy client gets the core experience. A bare radio endpoint at the
                     *     door is, by construction, a client that predates the door, so it is
                     *     handed to the primary radio exactly as /r/<primary>/ would be.
                     *  ★ /vibeserver/auth is NOT forwarded: the setup page mints its own nonce
                     *    here. A PIN-protected server therefore still refuses a legacy app (its
                     *    nonce comes from the wrong process) — an open server works in full. */
                    if (appAuth ||
                        path.rfind("/connection", 0) == 0 ||
                        path.rfind("/ws/user-spectrum", 0) == 0 ||
                        path.rfind("/ws/audio", 0) == 0) {
                        vsconfig::ServerConfig sc; std::string se;
                        if (!vsconfig::loadServer(g_configPath, sc, se)) sc = g_serverConfig;
                        int idx = vsconfig::primaryRadio(sc);
                        if (idx < 0 || idx >= (int)sc.radios.size()
                            || !sc.radios[(size_t)idx].enabled || !sc.radios[(size_t)idx].configured
                            || sc.radios[(size_t)idx].serial.empty()) {
                            idx = -1;
                            for (size_t k = 0; k < sc.radios.size(); ++k)
                                if (sc.radios[k].enabled && sc.radios[k].configured && !sc.radios[k].serial.empty()) { idx = (int)k; break; }
                        }
                        if (idx < 0) return "";
                        static std::atomic<int> said{0};
                        if (said.fetch_add(1) == 0)
                            std::fprintf(stderr, "VibeServer: a client with no /r/<id>/ (a pre-August app) — routed to the primary radio %s\n",
                                         sc.radios[(size_t)idx].serial.c_str());
                        return dir + "/" + sc.radios[(size_t)idx].serial + ".sock";
                    }
                    // ★★ The picture comes from a radio, and the front door has none: the
                    //    spectrogram and the MEASURED band conditions are both read off a live wide
                    //    FFT, so they go to whichever radio the owner nominated.
                    if (path.rfind("/vibeserver/spectrogram", 0) == 0 ||
                        path.rfind("/vibeserver/conditions", 0) == 0) {
                        vsconfig::ServerConfig sc; std::string se;
                        if (!vsconfig::loadServer(g_configPath, sc, se)) sc = g_serverConfig;
                        const int idx = vsconfig::spectrogramRadio(sc);
                        if (idx < 0) return "";
                        return dir + "/" + sc.radios[(size_t)idx].serial + ".sock";
                    }
                    if (path.rfind("/r/", 0) != 0) return "";
                    /* ★★★ THE ID ENDS AT '?' AND '#' TOO, NOT ONLY AT '/'. This looked for the next
                     *     SLASH, so a request with a query and no trailing slash —
                     *     "/r/59a1a7d0?join=1" — made the serial "59a1a7d0?join=1", matched no
                     *     radio, and the front door served its own "that radio is not answering".
                     *
                     * ★★★ AND THAT IS THE ORDINARY PATH THROUGH A TUNNEL. The landing page's radio
                     *     card links to "/r/<id>/?join=1" WITH a trailing slash, so it worked on a
                     *     LAN and over a port forward — but Cloudflare normalises the trailing
                     *     slash away in transit, and the origin receives "/r/<id>?join=1". So the
                     *     one route every listener takes from the front door was broken through
                     *     the tunnel and only through the tunnel (Stuart, 2026-09-11: "but the
                     *     tunnel always fails", while the local IP was always fine).
                     * ★ Measured: the front door's own log says it plainly —
                     *     route /r/59a1a7d0?join=1 -> (here)        [503]
                     *     route /r/59a1a7d0        -> …2235030199.sock  [200]
                     * ★ find_first_of, so any future query-bearing link is safe as well. */
                    const size_t e2 = path.find_first_of("/?#", 3);
                    const std::string serial = path.substr(3, e2 == std::string::npos
                                                              ? std::string::npos : e2 - 3);
                    if (serial.empty() || serial == g_myRadioSerial
                        || (!g_myRadioSerial.empty()
                            && serial == vsconfig::radioId(g_myRadioSerial))) return "";
                    // ★ Links carry the opaque id now; the serial still works so older links,
                    //   bookmarks and anything already in someone's history keep resolving.
                    const std::string want = serial;
                    // ★★ ONLY RADIOS THIS MACHINE OFFERS. Without this the serial is
                    //    attacker-controlled text used to build a filesystem path.
                    vsconfig::ServerConfig sc; std::string e3;
                    if (!vsconfig::loadServer(g_configPath, sc, e3)) sc = g_serverConfig;
                    for (const auto& r : sc.radios)
                        if (r.enabled && r.configured && !r.serial.empty()
                            && (r.serial == want || vsconfig::radioId(r.serial) == want))
                            return dir + "/" + r.serial + ".sock";
                    return "";
                });
                /* ★★★ AND WHEN THAT RADIO'S PROCESS IS NOT THERE TO TAKE IT — say what we KNOW. Today
                 *  that is one thing: its process recorded, within the last minute, that another
                 *  program on this machine holds the radio (radioStatusInUseFresh — the same test the
                 *  radio list's `inUseElsewhere` uses, so the two cannot disagree). Then the radio's
                 *  /vibeserver.json is answered here, as its own process would if it were up and
                 *  holding nothing: present false, inUseElsewhere true, nobody listening. Anything
                 *  else — starting, crashed, unplugged — stays the honest 503 it always was.
                 *  ★ Only radios this machine offers, matched by id or serial exactly like the router. */
                LocalSdrShim::setRadioDownAnswer([](const std::string& path) -> std::string {
                    if (path.rfind("/r/", 0) != 0) return "";
                    const size_t e2 = path.find_first_of("/?#", 3);
                    const std::string want = path.substr(3, e2 == std::string::npos ? std::string::npos : e2 - 3);
                    if (want.empty()) return "";
                    vsconfig::ServerConfig sc; std::string e3;
                    if (!vsconfig::loadServer(g_configPath, sc, e3)) sc = g_serverConfig;
                    for (const auto& r : sc.radios) {
                        if (!r.enabled || !r.configured || r.serial.empty()) continue;
                        if (r.serial != want && vsconfig::radioId(r.serial) != want) continue;
                        if (!radioStatusInUseFresh(radioStatusRead(r.serial))) return "";
                        return std::string("{\"server\":\"vibeserver\",\"present\":false,\"inUseElsewhere\":true")
                             + ",\"radioName\":\"" + jsonEscape(vsconfig::publicLabel(r.label.empty() ? r.driver : r.label)) + "\""
                             + ",\"driver\":\"" + jsonEscape(r.driver) + "\""
                             + ",\"listeners\":0,\"maxUsers\":" + std::to_string(r.users)
                             + ",\"busy\":false,\"freeInSec\":-1}";
                    }
                    return "";
                });
            }
        }
    }

    // ★★ THE SINGLE-RADIO CASE LISTS TOO, and this is the first point where its port is real —
    //    `o.port` may have been 0, meaning "scan for a free one". A single-radio server IS its own
    //    front door: there is nothing in front of it, so the address a listener needs is this one.
    //  ★ Harmless on the front-door path, which has already applied and returns early above.
    if (!g_amFrontDoor.load()) {
        g_dirPort = port;
        if (g_applyDirectory) g_applyDirectory(g_serverConfig, false);
    }

    if (o.useUsb) std::printf("VibeServer listening on port %d\n", port);
    else          std::printf("VibeServer listening on port %d  (IQ from rtl_tcp %s:%d)\n",
                              port, o.tcpHost.c_str(), o.tcpPort);
    std::printf("  clients: http://<this-machine>:%d/    auth: %s\n",
                port, o.pin.empty() ? "OPEN (no PIN)" : "PIN required (except from this machine)");
    if (o.maxBw > 0 || o.maxFps > 0)
        std::printf("  ceilings: bandwidth %.0f Hz, spectrum %.0f fps\n", o.maxBw, o.maxFps);
    std::printf("Ctrl-C to stop.\n");

    // Status line once a second — the CLI's whole UI. Deliberately the same numbers the menu-bar
    // status view will show (BRIEF §3), so the GUI is a renderer of this, not its own accounting.
    // ★ Set AFTER start(), because loading needs the window (centre and span) to know whether the
    //   stored history belongs to this profile at all.
    // ★★ POCKET: THE SPECTROGRAM LIVES IN RAM. It is ~3 MB rewritten every quarter of an hour — the
    //    biggest SD write the server makes — for a 24 h picture that a box powered on for an afternoon
    //    barely fills. Lost at power-off, which is what a pocket box's history is anyway.
    LocalSdrShim::instance().setSpectrogramPath(
        (vibepocket::enabled() && ::access("/run/vibeserver", W_OK) == 0 ? std::string("/run/vibeserver")
                                                                          : vsDataDir())
        + "/spectrogram.bin");
    // ★ Beside the spectrogram, and for the same reason: this is state the SERVER writes and must
    //   keep across a restart. A ban that evaporates on reboot is not a ban — and this Pi reboots.
    LocalSdrShim::instance().setBanListPath(vsDataDir() + "/bans.jsonl");
    // ★ Beside the ban list, and shared for the same reason: the front door and every radio are
    //   separate processes, and a notice set on one must be seen by all of them.
    LocalSdrShim::instance().setNoticePath(vsDataDir() + "/notice.json");
    // ★ Beside the bans, and for the same reason: this is history the owner needs ACROSS
    //   restarts, and an update restarts the server.
    // ★★★ ONE FILE PER RADIO, NOT ONE PER MACHINE — three writers shared this path.
    //
    //     Every radio process ran this same line, so all of them loaded the WHOLE machine's
    //     history into memory and every one of them answered /connections with all of it. The
    //     admin page fans out across radios and concatenates (admin.ts, fromEveryRadio), so a
    //     three-radio machine showed every visitor THREE TIMES — which reads as a repeating
    //     connection pattern and is exactly what an owner would examine for abuse. Stuart,
    //     2026-08-11, looking at a Ukrainian address: "is this a bot or spam... a very distinct
    //     connection pattern". It was three copies of one ordinary listen.
    //
    //     ★★ AND THEY WERE ALL WRITING TO IT. saveIfDue() appends, and past a cap
    //        rewriteLocked() REWRITES the whole file from that process's own memory — so one
    //        process rewriting while another appends silently loses the other's records. Three
    //        concurrent writers to one append-and-rewrite file is a corruption waiting to be
    //        noticed, quite apart from the triple-counting.
    //
    //     ★ Splitting also makes "which radio is most popular" answerable: the page already tags
    //       each record with the radio it came from, and that tag was meaningless while every
    //       radio returned everything.
    //     ★ A server with no radio of its own (the front door) and a single-radio Simple server
    //       both keep the original path, so nothing changes for them and their history survives.
    // ★★★ THE MACHINE-WIDE OCCUPANCY REGISTRY. Every radio is its own process, so "one listener,
    //     one radio" needs somewhere they can all see — the same runtime directory the handover
    //     sockets already use. A front door (no serial of its own) registers nothing and simply
    //     routes. See LocalSdrShim::setOccupancyRegistry.
    // ★★ WHAT THIS RADIO IS ATTACHED TO, AND WHAT THE OWNER WANTS SAID. Both reach listeners
    //    through /vibeserver.json, which is the ONLY landing-page source a Simple single-radio
    //    server has — it never fetches the radio directory because it has no picker.
    // ★ The aerial is this radio's; the message belongs to the machine, so a front door (which
    //   owns no radio) still carries it.
    {
        // ★★★ WHICH RADIO AM I? Matching on g_myRadioSerial ALONE is wrong for a SIMPLE server:
        //     that variable is only set when a configured radio matched a real device, so a
        //     one-radio machine can reach here with it empty — and every per-radio setting below
        //     then silently applied to nobody. It cost the soft session limit, which read as
        //     "hard" in the startup log with `sessionLimitSoft: true` sitting in the config.
        // ★★ Fall back to the PRIMARY radio, which is what the rest of the file means by "the
        //    radio this process is" when no serial was named. Front door only: it owns no radio,
        //    so it takes none of these and keeps the machine-wide message below.
        const vsconfig::RadioConfig* mine = nullptr;
        if (!g_myRadioSerial.empty()) {
            for (const auto& r : g_serverConfig.radios)
                if (r.serial == g_myRadioSerial) { mine = &r; break; }
        } else if (!frontDoorOnly && !g_serverConfig.radios.empty()) {
            const int pi = vsconfig::primaryRadio(g_serverConfig);
            if (pi >= 0 && pi < (int)g_serverConfig.radios.size()) mine = &g_serverConfig.radios[pi];
        }
        LocalSdrShim::instance().setAntennaIcon(mine ? mine->antennaIcon : std::string());
        // ★ And what the aerial covers / what is filtered out (2026-10-06) — the listener's notice
        //   when they tune into a band-stop or off the end of the aerial. Per radio, like the icon.
        LocalSdrShim::instance().setAntennaBands(mine ? mine->antennaRanges : std::string(),
                                                 mine ? mine->antennaFilters : std::string());
        // ★ The external antenna switch (2026-10-09) — per radio; also applied live on a save (applyAntennaSwitch).
        applyAntennaSwitch(mine ? mine->antennaSwitch : std::string());
        // ★ V12 the owner's names for the radio's own ports — per radio, like the bands above; live on a save too.
        LocalSdrShim::instance().setAntennaPortNames(mine ? mine->antennaNames : std::string());
        // ★ b101 …and what each covers, which is preferred, and whether the server switches by band.
        LocalSdrShim::instance().setAntennaPorts(mine ? mine->antennaPorts : std::string());
        // ★ Per radio, like the limit it modifies — a shared 30-listener receiver and a
        //   one-at-a-time dongle want different answers to "is the limit a deadline".
        LocalSdrShim::instance().setSessionLimitSoft(mine ? mine->sessionLimitSoft : false);
        // ★★ Ask before tuning (2026-10-21) — per radio, beside the limit; off unless the owner chose it.
        LocalSdrShim::instance().setAskBeforeTuning(mine ? mine->askBeforeTuning : o.askBeforeTuning);
        // ★★ V12 BACKGROUND DECODING + THE GALLERY (2026-10-22). The profiles are this radio's (--bg-decode for a server
        //    run from the command line and the tests); the gallery is the machine's, one directory under the data dir
        //    that every radio writes into. A front door decodes nothing but SERVES the gallery, so it is told too.
        {
            std::string be;
            g_bgFromCmdLine = !o.bgDecode.empty(); g_dxFromCmdLine = !o.dxScan.empty();   // ★ b101 see applyRadioLive
            const std::string bj = !o.bgDecode.empty() ? o.bgDecode : (mine ? mine->bgDecode : std::string());
            if (!bj.empty() && !frontDoorOnly) LocalSdrShim::setBackgroundDecoding(bj, be);
            g_bgLastApplied = bj;
            // ★★★ V12 THE IDLE DX SCANNER: this radio's settings (--dx-scan for the tests) and its log file
            const std::string dj = !o.dxScan.empty() ? o.dxScan : (mine ? mine->dxScan : std::string());
            if (!frontDoorOnly) {
                std::string de;
                if (!dj.empty()) LocalSdrShim::setDxScan(dj, de);
                LocalSdrShim::setDxLogFile(dxLogFileFor(mine ? mine->serial : std::string()));
            }
            g_dxLastApplied = dj;
            // ★★ V12 beta96 SHARE ADS-B WITH FLIGHT TRACKERS (vibe_beast.h) — this radio's, never the front door's
            // ★★ beta96 …now SERVER-level (feeds are not radios): the door or a Simple server owns them; a radio behind the
            //    door forwards its replies to the door. After the aircraft table's directory is known (below) — so later.
            if (g_handheldChild) {
                /* ★★★ THE HANDHELD'S GALLERY IS THE CARD (§0.1): Gallery/<DECODER>/<UTC> - <kHz> kHz <MODE>.ext, temp +
                 *  rename, the index in the engine's own data directory. Its size is half the card (the owner's
                 *  Recordings and imports share it); without a card, the data directory as on a server. Every decode
                 *  the owner runs is kept — they are the only listener. */
                const char* card = std::getenv("VIBESERVER_CARD_DIR");
                double mb = o.galleryMb >= 0 ? o.galleryMb : g_serverConfig.galleryMb;
                if (card && *card) {
                    LocalSdrShim::setGalleryCardLayout(std::string(card) + "/Gallery");
                    struct statvfs v{};
                    if (::statvfs(card, &v) == 0) mb = std::max(100.0, (double)v.f_blocks * (double)v.f_frsize / (2.0 * 1024 * 1024));
                }
                LocalSdrShim::setGallery(vsDataDir() + "/handheld/gallery-index", mb, true, true);
            } else
            LocalSdrShim::setGallery(vsGalleryDir(), o.galleryMb >= 0 ? o.galleryMb : g_serverConfig.galleryMb,
                                     g_serverConfig.galleryPublic, g_serverConfig.gallerySaveLive);
            LocalSdrShim::setCommunityMap(g_serverConfig.communityMap);   // ★★ V12 beta94 the community map — off unless the owner says
            applyHeatRule(g_serverConfig);   // ★★★ b101 the owner's heat rule (Setup › CPU)
            LocalSdrShim::setLandingLinks(g_serverConfig.landingLinks, g_serverConfig.landingLinksWhere);   // ★★ V12 beta98 maps + gallery on the landing / directory
            LocalSdrShim::setCommunityModesOff(g_serverConfig.communityOff);
            // ★★ V12 2026-11-16 THE SHARED AIRCRAFT TABLE (vibe_aircraft_share.h): every radio process of this machine writes
            //    ADS-B, ACARS, VDL2 and HFDL into one file in the RUNTIME directory (a tmpfs here: /run/vibeserver), so the
            //    AVIATION MAP on any radio shows each aircraft once with every source that heard it — never the SD card.
            LocalSdrShim::setAircraftShareDir(handoffDir());
            applyAircraftFeeds(g_serverConfig, frontDoorOnly);   // ★★ beta96 server-level aircraft feeds + flight-tracker hub
            LocalSdrShim::setGalleryRedact(gallerySerials(g_serverConfig));   // ★★★ before the label: a serial never reaches an item
            LocalSdrShim::setGalleryRadioLabel(mine ? (mine->label.empty() ? mine->driver : mine->label) : std::string());
            /* ★★ V12 beta92 WHICH RADIO HEARD IT (vibe_log_radio.h, docs/v12/LOG-RADIO-FILTER.md): every log entry this
             *  process writes (gallery items, station-store rows) carries this radio's ID — radioId(serial), never the
             *  serial — and the log APIs name the machine's radios as the landing list does, so a listener can filter a
             *  server-wide log by radio. Always set (one radio too): entries made now are tagged when a second arrives.
             *  The front door writes nothing, so it has no id. The names are re-read when the config file changes. */
            vibe::logradio::setMine(mine && !frontDoorOnly ? vsconfig::radioId(mine->serial) : std::string());
            vibe::logradio::setMachineRadios([]() -> std::vector<vibe::logradio::Named> {
                static std::mutex mtx;
                static long long stamp = -1;
                static std::vector<vibe::logradio::Named> cached;
                std::lock_guard<std::mutex> lk(mtx);
                struct stat st{};
                const long long now = ::stat(g_configPath.c_str(), &st) == 0 ? (long long)st.st_mtime * 1000000000LL + (long long)st.st_size : 0;
                if (now != stamp || stamp < 0) {
                    vsconfig::ServerConfig srv; std::string err;
                    if (!vsconfig::loadServer(g_configPath, srv, err)) srv = g_serverConfig;
                    cached.clear();
                    for (size_t i : vsconfig::displayOrder(srv)) {   // ★ the owner's order, as the landing cards
                        const auto& r = srv.radios[i];
                        if (r.serial.empty()) continue;   // ★ a removed / disabled radio's entries still get its name
                        cached.push_back({ vsconfig::radioId(r.serial), vsconfig::publicLabel(r.label.empty() ? r.driver : r.label) });
                    }
                    stamp = now;
                }
                return cached;
            });
            // ★★ V12 beta90 PSK REPORTER: this radio's spots under the machine's receiver callsign (a front door decodes
            //    nothing, so it reports nothing — it reads the radios' status files for the setup page, and keeps the ranking for
            //    the gallery it serves).
            LocalSdrShim::setSpotReportFetcher(spotHttpGet);
            LocalSdrShim::setSpotReportStatsFetcher(spotStatsGet);   // ★★ 12-10 PSK Reporter's own 24 h totals (opt-in)
            // ★★ 12-10 the ranking's history + the sent-by-band counts (the gallery's PSK REPORTER tab) — files in the data dir
            //    for every process (the front door reads them for the gallery), kept across restarts
            LocalSdrShim::setSpotReportDataDir(vsDataDir());
            LocalSdrShim::setSpotReportPeerDir(handoffDir());   // ★★ 12-10 every radio's reported bands, for the gallery
            if (!frontDoorOnly) {
                LocalSdrShim::setSpotReportStatusDir(handoffDir());
                /* ★★ b100 THE CW CALL BOOK's file (decoders/cw_callbook.h): the calls this server knows (FT8/WSPR/… decodes,
                 *  clean CW spots), ONE file for every radio process — each merges it on save, so all share what each learnt */
                vibe::cw::CallBook::shared().setFile(vsDataDir() + "/cw-known-calls.txt");
                /* ★★ V12 11-30 MASTER.SCP — the contest community's list of active calls (supercheckpartial.com, ~50,000 calls,
                 *  360 KB, re-released every few days): a call on it is KNOWN to the CW rules (cw_callbook.h, copies by
                 *  context; never held as a bust). Fetched by the server — never shipped — once a week into the data dir, shared
                 *  by every radio process (each loads it; the one that finds it stale fetches it, written to a temporary file and
                 *  renamed over). No network, or the site down: the rules run without it, as before. */
                std::thread([] {
                    const std::string path = vsDataDir() + "/MASTER.SCP";
                    for (;;) {
                        struct stat st {};
                        const bool have = ::stat(path.c_str(), &st) == 0 && st.st_size > 10000;
                        const bool stale = !have || time(nullptr) - st.st_mtime > 7 * 86400;
                        if (stale) {
                            const std::string tmp = path + ".tmp." + std::to_string((long)::getpid());
                            if (vibeproc::run({"curl", "-fsSL", "--max-time", "120", "-o", tmp, "https://www.supercheckpartial.com/MASTER.SCP"}) == 0)
                                std::rename(tmp.c_str(), path.c_str());
                            else std::remove(tmp.c_str());
                        }
                        const size_t n = vibe::cw::CallBook::shared().loadScp(path);
                        std::fprintf(stderr, "[cw] MASTER.SCP: %zu calls known from it%s\n", n, n ? "" : " (none — not fetched yet)");
                        std::this_thread::sleep_for(std::chrono::hours(n ? 24 : 1));
                    }
                }).detach();
                vibe::spotreport::Reporter::shared().setRadioLabel(mine ? (mine->label.empty() ? mine->driver : mine->label) : std::string());
                LocalSdrShim::setBudgetSerial(mine ? mine->serial : std::string());   // ★★★ b97 the background priority list's keys
                applySpotReporting(g_serverConfig, mine);
            } else applySpotReporting(g_serverConfig, nullptr);   // ★ the front door SERVES the gallery: its ranking card
        }
        // ★ MACHINE-level, not per radio: the rule is about one visitor holding SEVERAL of this
        //   machine's radios, so it cannot be a property of any one of them.
        // ★ The CAP, not the switch — the switch is derived from it in the config reader so the
        //   two can never disagree. See ServerConfig::maxRadiosPerIp.
        /* ★★ The handheld's ONE owner is 127.0.0.1 on every radio, one after another: the per-address rule would refuse
         *  radio B while the registry still held radio A's session (found by test-web-handheld: "already listening on").
         *  No limit, and no machine-wide occupancy registry — there is only ever one radio process. */
        LocalSdrShim::instance().setMaxRadiosPerIp(g_handheldChild ? 0 : g_serverConfig.maxRadiosPerIp);
        // ★★★ THE DECODER LIMIT — MACHINE-level too, and for a harder reason: every radio is its
        //     own process, so the slots must live somewhere they all see. The runtime dir is where
        //     the hand-off sockets already meet; the slots are flock()ed files in it (see
        //     vibe_decoder_host.h), released by the kernel if a radio process dies holding one.
        LocalSdrShim::setDecoderSlotDir(handoffDir());
        LocalSdrShim::setDecoderMax(o.decoderMax >= 0 ? o.decoderMax : g_serverConfig.decoderMax);
        LocalSdrShim::setRttySkimWorkers(g_serverConfig.rttySkimWorkers);   // ★ V12 the RTTY skimmer's search workers
        // ★★★ b97 the background priority list; the front door also writes the live copy the radios read (vibe_bg_budget.h)
        LocalSdrShim::setBgPriority(g_serverConfig.bgPriority, g_amFrontDoor.load());
        // ★ Per radio, like everything else here: one machine may run a shared FM-DX dial and a
        //   private HF receiver at the same time, and they want opposite answers.
        // ★ Nothing to set for the shared dial: it IS "unlocked centre + more than one listener",
        //   which the two settings below already carry. See vsSharedDial() in the shim.
        LocalSdrShim::instance().setIdleKickMinutes(mine ? mine->idleKickMin : 0);
        // ★ read from the radio record directly, like idleKickMin — no flatten hop to forget.
        // ★★ THE HANDHELD NEVER SCANS EVERY STATION'S LABELS (Stuart, 2026-11-07: "DAB should lose the all station radio
        //    text on this device as that will be too much") — the R36S's A35s spend their DAB time on the station played.
        LocalSdrShim::instance().setDabScanLabels(g_handheldChild ? 0 : (mine ? mine->dabScanLabels : -1));
        // ★★ V12 DAB own station (docs/v12/DAB-OWN-STATION.md): the owner's switch, per radio
        LocalSdrShim::instance().setDabOwnStation(mine ? mine->dabOwnStation : -1);
        LocalSdrShim::instance().setLandingInfo(mine ? mine->antenna : std::string(),
                                                g_serverConfig.landingMessage,
                                                g_serverConfig.landingLinkUrl,
                                                g_serverConfig.landingLinkLabel);
        LocalSdrShim::setOtherServers(g_serverConfig.otherServers);
    }
    if (!g_myRadioSerial.empty() && !g_handheldChild) {
        std::string label = g_myRadioSerial;
        for (const auto& r : g_serverConfig.radios)
            if (r.serial == g_myRadioSerial && !r.label.empty()) { label = r.label; break; }
        LocalSdrShim::instance().setOccupancyRegistry(handoffDir(), g_myRadioSerial, label);
    }
    LocalSdrShim::instance().setConnLogPath(
        g_myRadioSerial.empty() ? vsDataDir() + "/connections.jsonl"
                                : vsDataDir() + "/connections-" + g_myRadioSerial + ".jsonl");

    // ★★★ BOOKMARKS HAD NOWHERE TO BE SAVED. The shim has kept them on disk since the phone
    //     needed it — VibeLocalSdrModule.kt sets a path — and THE DAEMON NEVER CALLED IT. bmSave()
    //     opens with `if (g_bmPath.empty()) return;`, so on a Pi or a Mac every bookmark lived in
    //     memory only: imported fine, displayed fine, and gone at the next restart. And every
    //     settings save RESTARTS the server, so an owner importing a list and then changing one
    //     setting lost the lot (Stuart, 2026-08-11: "I've tried a few times to import this and it
    //     populates only to never show again afterwards").
    //     ★★ Same family as the spectrogram, the ban list and the connection log, all of which are
    //        given paths within twenty lines of here. This one was simply missed — and it fails
    //        SILENTLY, because a memory-only store behaves perfectly right up until it is asked to
    //        survive something.
    //     ★★ PER RADIO, for the reason the connection log now is: three radio processes sharing
    //        one file all load it, all append to it, and one rewriting while another appends
    //        loses records. A radio's bookmarks belong to that radio's process, which is the only
    //        writer it has. The front door, which owns no radio, keeps the machine-wide file.
    /* ★★★ THE LAST DAB BAND SCAN, PER RADIO (2026-11-12). It lived in memory only, so every restart forgot it — a
     *  settings save, an update, a reboot, and on the R36S every power-off. Named BEFORE the bookmarks (which would
     *  otherwise give it a machine-wide default). One file per radio serial, like the bookmarks and the connection log,
     *  so one radio's scan never shows on another's MULTIPLEXES. On the handheld it sits with that radio's memory
     *  (handheld/radio-<serial>.*, handheld.cpp memPath), which Start+Select's reset also clears. */
    if (g_handheldChild) {
        const char* hs = std::getenv("VIBE_HANDHELD_SERIAL");
        const std::string ser = hs && *hs ? std::string(hs) : g_myRadioSerial;
        LocalSdrShim::setDabScanFile(vsDataDir() + "/handheld/radio-" + hhcard::serialFile(ser) + ".dab-scan.txt");
    } else {
        std::string tag;
        for (char c : g_myRadioSerial) if (std::isalnum((unsigned char)c) || c == '-' || c == '_') tag += c;
        LocalSdrShim::setDabScanFile(tag.empty() ? vsDataDir() + "/dab-scan.txt" : vsDataDir() + "/dab-scan-" + tag + ".txt");
    }
    // ★ The handheld's bookmarks are the OWNER's, whichever radio is plugged in — one file, one writer at a time.
    if (g_handheldChild) LocalSdrShim::instance().setBookmarksPath(vsDataDir() + "/handheld/bookmarks.json");
    else LocalSdrShim::instance().setBookmarksPath(
        g_myRadioSerial.empty() ? vsDataDir() + "/bookmarks.json"
                                : vsDataDir() + "/bookmarks-" + g_myRadioSerial + ".json");

    // ── ★★ WHERE LISTENERS ARE CONNECTING FROM ────────────────────────────────────────────────
    // Flags beside the listener list, and the top-countries chart. See vibeserver/geoip.cpp for
    // why this is the RIRs' OWN published allocation data and not a geolocation API: no account,
    // no licence, and — the part that matters — no visitor's address ever leaves this machine.
    geoip::setDir(vsDataDir());
    if (!geoip::load())
        std::printf("VibeServer: no country data yet — downloading in the background.\n");
    /* ★ TEST-ONLY: VIBE_TEST_GEOIP="127.0.0.1=BR,…" answers for those addresses, so scripts/test-chat-phrases.mjs can see a
     *  listener's own country reach its own dial (the chat's language) — loopback has none in the real data. Never set on
     *  a real server; anything malformed is ignored. */
    static std::map<std::string, std::string> testGeo = [] {
        std::map<std::string, std::string> m;
        if (const char* e = std::getenv("VIBE_TEST_GEOIP")) {
            std::string all = e;
            for (size_t i = 0; i < all.size();) {
                size_t j = all.find(',', i); if (j == std::string::npos) j = all.size();
                const std::string kv = all.substr(i, j - i); const size_t eq = kv.find('=');
                if (eq != std::string::npos && kv.size() - eq - 1 == 2) m[kv.substr(0, eq)] = kv.substr(eq + 1);
                i = j + 1;
            }
        }
        return m;
    }();
    LocalSdrShim::setGeoIpHandler([](const std::string& ip) {
        if (!testGeo.empty()) { auto t = testGeo.find(ip); if (t != testGeo.end()) return t->second; }
        return geoip::lookup(ip);
    });

    // ── ★★ WHICH NETWORK an address belongs to — for the listener list and for ASN BANS ───────
    // ★★★ THIS IS WHAT MAKES BLOCKING WORK AGAINST ABUSE. A single address is a treadmill: ban
    //     .7 and the next request is .8. Even a /24 loses to a proxy pool spread across a
    //     provider. Blocking the ASN blocks the whole network in one decision — which is exactly
    //     why it also needs care, and why the page names the network you are about to block.
    // ★ NOT from the registry files. Their opaque-id is a per-holder UUID with no name, and their
    //   `asn` records say which AS NUMBERS were allocated to whom — not which AS announces a
    //   given prefix. That only exists in BGP. See asndb.cpp.
    asndb::setDir(vsDataDir());
    vseibi::setDir(vsDataDir());

    // ── ★★ THE GPU MAP — bundled files + the optional High Detail pack ───────────────────────────
    // The bundle is found relative to the binary (vibe_mapgl.h: $exe/../lib/vibeserver/mapgl, the
    // Mac app's Resources/mapgl, /usr/lib/vibeserver/mapgl). The detail pack lives in the machine's
    // writable data directory — /var/lib/vibeserver/mapgl on Linux, which the unit's
    // StateDirectory= makes ours — shared by every radio process on the box.
    vibemapgl::setDataDir(vsDataDir() + "/mapgl");
    {
        const std::string b = vibemapgl::bundleDir();
        if (b.empty()) std::printf("VibeServer: no GPU map files installed — the maps fall back to the old renderer.\n");
        else           std::printf("VibeServer: GPU map files at %s\n", b.c_str());
    }
    // ★ The desktop downloader (curl) — shared with Mac Simple mode, see mapgl_curl.h.
    vibemapgl::installCurlDownloader();
    vibemapgl::refreshOutdated();   // ★★ an older installed High Detail pack is replaced by itself (vibe_mapgl.h)
    // ── ★★ V12 ADS-B AIRCRAFT DATA — <data dir>/adsb: the weekly tables (vibe_adsb_data_update.h) and the owner's
    //    OperatorFlags/ + Silhouettes/ folders (VRS names). Shared by every radio process on the machine; one of
    //    them downloads (flock), the others re-map the new files. The CC0 starter is compiled in, so a server with
    //    no network still shows countries, military, operators and types.
    {
        // ★★ 12-08 on a Mac <data>/adsb.noindex: ~17,800 logos and silhouettes Spotlight indexed on every upload (Stuart:
        //    "a load of mdworkers … the E cores were loaded" after uploading the HFDL logos). vsNoIndexDir.
        const std::string ad = vsNoIndexDir("adsb", false);
        vibeadsbdata::Updater::get().setDir(ad);
        vibeadsbdata::Db::images().setDir(ad);
#ifdef VIBESERVER_VERSION_STR
        vibeadsbdata::installCurlFetcher(std::string("VibeServer/") + VIBESERVER_VERSION_STR + " (+https://vibesdr.net)");
#else
        vibeadsbdata::installCurlFetcher("VibeServer (+https://vibesdr.net)");
#endif
        vibeadsbdata::Updater::get().start();
        LocalSdrShim::setHorusNamesDir(vsDataDir() + "/horus");   // ★ V12 balloons: Horus payload names (same transport)
    }
    asndb::load();
    LocalSdrShim::setAsnHandler([](const std::string& ip, uint32_t& asn, std::string& name) {
        return asndb::lookup(ip, asn, name);
    });
    // ★ OFF THE STARTUP PATH. It is ~50 MB across five registries; doing it inline would leave
    //   the radio silent for a minute on every boot, and a receiver that is slow to start reads
    //   as a broken one. Refreshed at most weekly — allocations move slowly.
    // ★★ ONE background thread for BOTH datasets, in sequence. Two threads would have the Pi
    //    downloading and parsing ~90 MB at once while the DSP is trying to keep up — and this
    //    machine has four cores and a radio to run. Sequential costs a minute and disturbs
    //    nothing.
    if (geoip::stale(7) || asndb::stale(7)) {
        std::thread([]{
            std::string err;
            if (geoip::stale(7)) {
                if (geoip::refresh(err))
                    std::printf("VibeServer: country data ready — %d ranges.\n", geoip::count());
                else
                    std::printf("VibeServer: country data unavailable (%s) — listeners will show "
                                "no flag, which is the honest answer.\n", err.c_str());
            }
            if (asndb::stale(7)) {
                if (asndb::refresh(err))
                    std::printf("VibeServer: network data ready — %d ranges.\n", asndb::count());
                else
                    std::printf("VibeServer: network data unavailable (%s) — network blocking "
                                "will match nobody until it downloads.\n", err.c_str());
            }
        }).detach();
    }

    // ── ★★★ THE MAINTENANCE ACTIONS — the four buttons that exist INSTEAD of a web terminal ──
    //
    // See local_sdr_shim.cpp's /vibeserver/admin/ router for the full argument. In short: the
    // need Stuart described ("send a reboot command from my iPhone... loft or up the allotment")
    // is bounded — reboot, restart, update — and a terminal is an unbounded hole for a bounded
    // need, behind a password whose day job is guarding gain sliders, on a receiver that is
    // publicly listed and served over plain HTTP.
    //
    // ★★★ THE COMMANDS ARE LITERALS IN THIS FILE. Not templated, not built from any part of the
    //     request, not read from config. `action` selects WHICH fixed string runs and can do
    //     nothing else — so there is no argument to escape, and no injection to get wrong. The
    //     moment one of these takes a parameter from the network, that property is gone.
    //
    // ★★ FIRE AND FORGET, ON A DETACHED THREAD. `reboot` never returns, and blocking the caller
    //    would leave the admin page waiting on a socket the kernel is about to take away — which
    //    renders as "the reboot failed" for the one action that most obviously worked.
    // ★★ THE OUTPUT OF THE LAST MAINTENANCE ACTION. The helper tees everything it prints into
    //    this file; the admin page polls it so "Install updates" shows apt working rather than a
    //    button that goes silent for two minutes.
    // ★★★ THE LOG IS ROOT'S NOW, IN /var/lib/vibeserver-maint (2026-10-03 security pass). It used
    //     to sit in OUR state directory, where the root helper's truncate/chmod/append followed any
    //     symlink this process left there — a compromised daemon could have pointed root's writes
    //     at any file on the machine. The new directory is root:vibeserver 0750 and the file 0640:
    //     we can read it for the page, and can neither replace nor delete it.
    // ★★ SO "THE LAST RUN'S LOG IS STALE" IS DECIDED BY THE REQUEST FILE, NOT BY DELETING THE LOG.
    //    While maintenance.request exists the helper has not started (it truncates the log BEFORE it
    //    removes the request), so the page is told "waiting" instead of being shown the previous
    //    run's finished output — the "first press did nothing" fault the old unlink existed to fix.
    /* ★★★ DOWNLOAD DIAGNOSTICS (2026-10-20, Stuart: on every Linux VibeServer's admin page, not only a Portable's).
     *  The root helper (maintenance action `diagnostics`, which runs vibeserver-diagnostics) leaves the file in its own
     *  root-owned directory — root:vibeserver 0640, so we can READ it and can never replace or redirect it. Read with
     *  O_NOFOLLOW, capped, scrubbed once more of the secrets THIS process knows (diag_scrub.h), named for the machine.
     *  ★ VIBESERVER_DIAG_FILE moves it for the end-to-end test; it comes from our root-owned unit's environment. */
    LocalSdrShim::setAdminDiagnosticsHandler([](std::string& body, std::string& name, std::string& err) -> bool {
        const char* env = std::getenv("VIBESERVER_DIAG_FILE");
        const std::string path = env && *env ? env : "/var/lib/vibeserver-maint/diagnostics.txt";
        const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) { err = "no diagnostics file yet — press Download diagnostics again"; return false; }
        char buf[65536]; ssize_t n;
        body.clear();
        while ((n = ::read(fd, buf, sizeof buf)) > 0) {
            body.append(buf, (size_t)n);
            if (body.size() > 16u * 1024 * 1024) break;          // ★ the helper caps it far lower; this is a ceiling
        }
        ::close(fd);
        if (body.empty()) { err = "the diagnostics file is empty — press Download diagnostics again"; return false; }
        std::vector<std::string> secrets;
        vsconfig::ServerConfig sc; std::string e;
        if (!vsconfig::loadServer(g_configPath, sc, e)) sc = g_serverConfig;
        secrets.push_back(sc.adminPass); secrets.push_back(sc.pin);
        for (const auto& r : sc.radios) secrets.push_back(r.pin);
        {   // the directory key (directory.cpp keeps it in the data directory's directory.json)
            std::ifstream f(vsDataDir() + "/directory.json"); std::stringstream ss; ss << f.rdbuf();
            const std::string d = ss.str(); const size_t k = d.find("\"key\":\"");
            if (k != std::string::npos) { const size_t a = k + 7, b = d.find('"', a); if (b != std::string::npos) secrets.push_back(d.substr(a, b - a)); }
        }
        body = vsdiag::scrubSecrets(std::move(body), secrets);
        char host[256] = {0}; ::gethostname(host, sizeof host - 1);
        char ts[32]; const time_t now = ::time(nullptr); struct tm tmv{}; ::localtime_r(&now, &tmv);
        std::strftime(ts, sizeof ts, "%Y%m%d-%H%M%S", &tmv);
        name = vsdiag::fileName(host, ts);
        return true;
    });

#if defined(__linux__) && !defined(__ANDROID__)
    /* ★★★ RECEIVE BETA UPDATES (Stuart, 2026-10-22: "user ticks it and then V12 gets offered, user unticks it V11 gets
     *  offered instead"). Both halves are READ FROM THE SYSTEM on every status call, never remembered here:
     *   · ticked = the beta apt source exists (the root helper's beta-on writes it, beta-off removes it) — so the box
     *     can never show a tick that apt does not act on, whoever changed the file;
     *   · the offer = what the helper last worked out from apt (update-offer, root:vibeserver 0640 in its own
     *     directory, read with O_NOFOLLOW like the log). An offer written under the OTHER tick state is marked
     *     stale rather than shown, so the page never says "back to stable" with beta ticked. */
    LocalSdrShim::setUpdateOfferHandler([]() -> std::string {
        struct stat bl{};
        const bool beta = ::lstat("/etc/apt/sources.list.d/vibesdr-beta.list", &bl) == 0 && S_ISREG(bl.st_mode);
        std::string fBeta, installed, offer, version, checked;
        const int fd = ::open("/var/lib/vibeserver-maint/update-offer", O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd >= 0) {
            char buf[1024]; const ssize_t n = ::read(fd, buf, sizeof buf - 1); ::close(fd);
            std::string body(buf, n > 0 ? (size_t)n : 0), line;
            std::istringstream in(body);
            while (std::getline(in, line)) {
                const size_t eq = line.find('=');
                if (eq == std::string::npos) continue;
                const std::string k = line.substr(0, eq);
                std::string v;
                // ★ A version's characters and nothing else — this lands in JSON and on a page.
                for (char c : line.substr(eq + 1))
                    if (std::isalnum((unsigned char)c) || c == '.' || c == '+' || c == '~' || c == ':' || c == '-') v += c;
                if (k == "beta") fBeta = v; else if (k == "installed") installed = v;
                else if (k == "offer") offer = v; else if (k == "version") version = v;
                else if (k == "checked") checked = v;
            }
        }
        bool stale = !offer.empty() && fBeta != (beta ? "1" : "0");
        /* ★★★ THE INSTALLED VERSION IS READ FROM dpkg, NOT FROM THE OFFER FILE (V12, 2026-11-04 — a beta63 server's
         *  page said "Up to date (12.0.0~beta48-1, beta updates on)"). The file is written only when the helper runs
         *  an action, so an upgrade that did not end in the helper's own write_offer — apt by hand, the one-line
         *  installer, or an `update` whose package restart took the helper down before its last line — left the
         *  page quoting the version it replaced, for ever. /var/lib/dpkg/status is world-readable and is the truth;
         *  it is re-read only when it changes (mtime), so the 2 s admin poll costs a stat.
         *  ★ When the two disagree, the offer was worked out for ANOTHER version: an offer of exactly what is now
         *    installed has been taken ("none"); anything else is unknown until CHECK FOR UPDATES ("recheck"). */
        {
            static std::mutex mtx; static time_t seenMtime = 0; static std::string seenVer;
            struct stat ds{};
            std::lock_guard<std::mutex> lk(mtx);
            if (::stat("/var/lib/dpkg/status", &ds) == 0 && ds.st_mtime != seenMtime) {
                seenMtime = ds.st_mtime; seenVer.clear();
                std::ifstream f("/var/lib/dpkg/status");
                std::string line; bool ours = false;
                while (std::getline(f, line)) {
                    if (line.rfind("Package: ", 0) == 0) ours = line == "Package: vibeserver";
                    else if (ours && line.rfind("Version: ", 0) == 0) {
                        for (char c : line.substr(9))
                            if (std::isalnum((unsigned char)c) || c == '.' || c == '+' || c == '~' || c == ':' || c == '-') seenVer += c;
                        break;
                    }
                }
            }
            if (!seenVer.empty() && seenVer != installed) {
                if (!installed.empty()) {
                    if ((offer == "beta" || offer == "stable") && version == seenVer) { offer = "none"; version.clear(); }
                    else if (!offer.empty()) { offer.clear(); version.clear(); stale = true; }
                }
                installed = seenVer;
            }
        }
        const bool recheck = stale && fBeta == (beta ? "1" : "0");
        std::string j = std::string("{\"beta\":") + (beta ? "true" : "false");
        if (recheck) j += ",\"recheck\":true";   // ★ additive: an older page reads it as the plain stale line
        j += ",\"installed\":\"" + installed + "\"";
        j += ",\"offer\":\"" + (stale ? std::string() : offer) + "\"";
        j += ",\"version\":\"" + (stale ? std::string() : version) + "\"";
        j += std::string(",\"stale\":") + (stale ? "true" : "false");
        j += ",\"checked\":" + std::to_string(checked.empty() ? 0LL : std::atoll(checked.c_str()));
        /* ★★ A NEW CARD'S ONE UPDATE CHECK (2026-10-28): present only on a card built to do it (the image's arm file).
         *  `state` is the helper's record on the settings partition — "" = never run (the setup page then asks for it,
         *  once), checking | downloading | installing while it runs, then updated | uptodate | offline | failed |
         *  cancelled. Written BEFORE anything touches the network, so a run that died (power cut) reads as its last
         *  step — the page reports it as not finished, and nothing ever runs it again. */
        if (::access("/etc/vibeserver-pocket/first-update", F_OK) == 0) {
            std::string fs, ffrom, fto, fwhy;
            struct stat fst{};
            const bool there = ::lstat("/var/lib/vibeserver-pocket/first-update", &fst) == 0;
            const int ff = ::open("/var/lib/vibeserver-pocket/first-update", O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
            if (ff >= 0) {
                char buf[512]; const ssize_t n = ::read(ff, buf, sizeof buf - 1); ::close(ff);
                std::istringstream in(std::string(buf, n > 0 ? (size_t)n : 0));
                std::string line;
                while (std::getline(in, line)) {
                    const size_t eq = line.find('=');
                    if (eq == std::string::npos) continue;
                    const std::string k = line.substr(0, eq);
                    std::string v;
                    for (char c : line.substr(eq + 1))
                        if (std::isalnum((unsigned char)c) || c == '.' || c == '+' || c == '~' || c == ':' || c == '-') v += c;
                    if (k == "state") fs = v; else if (k == "from") ffrom = v; else if (k == "to") fto = v; else if (k == "why") fwhy = v;
                }
            }
            if (there && fs.empty()) fs = "failed";   // ★ a record that cannot be read still means "it ran" — never again
            j += ",\"first\":{\"state\":\"" + fs + "\",\"from\":\"" + ffrom + "\",\"to\":\"" + fto
               + "\",\"why\":\"" + fwhy + "\"}";
        }
        j += "}";
        return j;
    });
#endif

    LocalSdrShim::setAdminLogHandler([](std::string& text, bool& running, int& exitCode) {
        text.clear(); running = false; exitCode = 0;
        struct stat rq{};
        if (::lstat("/var/lib/vibeserver/maintenance.request", &rq) == 0) {
            // ★ Bounded: a helper that never runs (path unit disabled, package half-removed) must
            //   not leave the page saying "waiting" for ever — that is a silent no-op by another name.
            if (std::time(nullptr) - (std::time_t)rq.st_mtime > 60) {
                text = "The maintenance helper has not picked up the request after a minute — "
                       "is vibeserver-maintenance.path enabled? (sudo systemctl enable --now "
                       "vibeserver-maintenance.path)";
                exitCode = 1;
                return;
            }
            text = "Waiting for the maintenance helper to start…";
            running = true;
            return;
        }
        // ★ O_NOFOLLOW for symmetry with every other read here; the directory is root's, so a link
        //   cannot appear in it, but if one ever did this refuses it instead of reading through it.
        const int fd = ::open("/var/lib/vibeserver-maint/maintenance.log", O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) return;
        FILE* f = ::fdopen(fd, "rb");
        if (!f) { ::close(fd); return; }
        // ★ Tail, not the whole file: an apt run can print a lot, and this is polled every
        //   second. The page only ever shows the end of it anyway.
        fseek(f, 0, SEEK_END);
        long len = ftell(f);
        const long kMax = 16 * 1024;
        if (len > kMax) { fseek(f, len - kMax, SEEK_SET); len = kMax; } else fseek(f, 0, SEEK_SET);
        text.resize((size_t)len);
        const size_t got = fread(&text[0], 1, (size_t)len, f);
        text.resize(got);
        fclose(f);
        // ★★ RUNNING IS THE ABSENCE OF THE END MARKER, which the helper writes from an EXIT trap
        //    so it appears even when the action fails. Deciding this any other way (asking
        //    systemd, timing out) would leave a crashed action looking like a busy one.
        const std::string kDone = "__VIBESERVER_DONE__";
        const size_t at = text.rfind(kDone);
        if (at == std::string::npos) { running = !text.empty(); return; }
        exitCode = atoi(text.c_str() + at + kDone.size());
        text.erase(at);                       // the marker is plumbing, not something to show
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    });

    LocalSdrShim::setAdminActionHandler([](const std::string& action, std::string& err) -> bool {
        // ★★★ WRITE A REQUEST; DO NOT TRY TO BECOME ROOT. The unit sets NoNewPrivileges=yes, so
        //     sudo can never work here however correct the sudoers file is — sudo says so itself:
        //     "The 'no new privileges' flag is set, which prevents sudo from running as root."
        //     The choice was to weaken the sandbox or to stop asking the daemon to elevate. This
        //     is the second: systemd watches for this file (vibeserver-maintenance.path) and runs
        //     a ROOT helper that owns the list of permitted actions.
        //     ★★ It is also a tighter boundary than sudo was. The whitelist now lives in a
        //        root-owned script this process cannot write to, so a compromised daemon can ask
        //        for one of five things by name and nothing else. Same argument as refusing a web
        //        terminal, one layer down.
        //     ★ Validated HERE TOO, so a typo never reaches the helper and the admin page gets an
        //       immediate answer rather than silence.
        // ★ sdrplay-restart is asked for by the stall watchdog, never drawn on the page: the
        //   SDRplay API service stopped answering and only a restart of the service cures it.
        static const char* kActions[] = { "reboot", "shutdown", "restart",
                                          "update-check", "update", "update-all",
                                          /* ★ The optional detail map pack — see the helper. Named
                                           *  actions only, so this can install exactly one thing. */
                                          "maps-install", "maps-remove",
                                          /* ★ Performed by the shim itself (vibe_mapgl.h), never
                                           *  by the helper; listed so the two lists agree. */
                                          "mapgl-detail-install", "mapgl-detail-remove",
                                          "sdrplay-restart",
                                          /* ★ Download diagnostics: the helper builds the file, the
                                           *  handler below serves it (2026-10-20). */
                                          "diagnostics",
                                          /* ★★ RECEIVE BETA UPDATES (2026-10-22): the tick-box adds or removes
                                           *  the beta apt source; update-stable is the one DOWNGRADE, sent only
                                           *  by a person pressing BACK TO STABLE — never by the schedule, which
                                           *  sends `update` (--only-upgrade). See the helper. */
                                          "beta-on", "beta-off", "update-stable",
                                          /* ★★ A NEW CARD'S ONE UPDATE CHECK (2026-10-28) — see the helper's
                                           *  first_update. Cancel is handled just below, never by the helper. */
                                          "first-update", "first-update-cancel",
                                          /* ★★ 12-10 the TEF wizard's fix when brltty holds the CH340 — see the helper. */
                                          "brltty-off" };
        bool known = false;
        for (const char* a : kActions) if (action == a) { known = true; break; }
        if (!known) { err = "unknown action: " + action; return false; }

        /* ★★ CANCEL THE NEW CARD'S UPDATE CHECK. The helper is BUSY with it (a oneshot; a second request would wait
         *  behind it), so Cancel is not a request: it is one empty file in our own directory that the running helper
         *  looks for every second. Only its existence is read there, never its contents. The helper stops a download
         *  and leaves the installed VibeServer as it was; once dpkg has started it lets it finish (and says so). */
        if (action == "first-update-cancel") {
            const int fd = ::open("/var/lib/vibeserver/first-update.cancel",
                                  O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0640);
            if (fd < 0 && errno != EEXIST) { err = "could not write the cancel request"; return false; }
            if (fd >= 0) ::close(fd);
            std::printf("VibeServer: first-update cancel requested\n");
            return true;
        }
        // ★ The helper is what makes any of this possible; if it is not installed, say that
        //   plainly instead of writing a request nothing will ever read.
        if (::access("/usr/lib/vibeserver/vibeserver-maintenance", X_OK) != 0) {
            err = "maintenance actions are not available on this server "
                  "(the helper is not installed — reinstalling the package restores it)";
            return false;
        }

        const std::string path = "/var/lib/vibeserver/maintenance.request";
        // ★★ Write to a temp file and rename. systemd's PathExists= fires the moment the name
        //    appears, so a partially-written file could be read before the action is complete —
        //    rename is atomic and cannot be seen half-done.
        const std::string tmp = path + ".tmp";
        FILE* f = fopen(tmp.c_str(), "w");
        if (!f) {
            err = "could not write the maintenance request (is /var/lib/vibeserver writable?)";
            return false;
        }
        fputs(action.c_str(), f);
        fclose(f);
        if (rename(tmp.c_str(), path.c_str()) != 0) {
            remove(tmp.c_str());
            err = "could not submit the maintenance request";
            return false;
        }
        /* ★★★ THE LAST ACTION'S LOG IS NO LONGER CLEARED HERE. Until 2026-10-03 this unlinked it so
         *  the page's first poll could not read the PREVIOUS run's finished output in the second
         *  before the helper started (Stuart, 2026-09-10: "it didn't look like it was doing anything
         *  until I pressed it a 2nd time"). The log now lives in a root-owned directory we cannot
         *  write to, and the same fault is closed by the log handler instead: while the request
         *  file exists, the page is told "waiting", never shown the old log. */
        std::printf("VibeServer: maintenance '%s' requested\n", action.c_str());
        // ★★★ b101 a MANUAL update proceeds whatever the heat — the owner pressed it; the admin page warned them first.
        if (action.rfind("update", 0) == 0 || action == "first-update")
            if (std::string hw; vibeadmin::heatDefersHeavyWork(&hw))
                std::printf("VibeServer: '%s' started while warm \xe2\x80\x94 %s (a manual update is never held)\n", action.c_str(), hw.c_str());
        return true;
    });

#if defined(__APPLE__)
    /* ★★★ b101 MAC FULL MODE: the Mac app started this process (and the radios inherit the variable) — CHECK FOR UPDATES
     *  and UPDATE VIBESERVER go to the APP, which replaces itself (mac_app_update.h). Installed AFTER the Linux handlers
     *  above so these are the ones in force; without the variable (a Mac CLI run) nothing is offered, as before. */
    if (const char* d = std::getenv("VIBESERVER_APP_UPDATE_DIR"); d && *d && !g_handheldChild) vibemacupd::install(d);
#endif

    while (!g_stop) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        /* ★★ V12 R36S: the device's location, changed from the handheld's R36S HARDWARE → LOCATION — the engine
         *  settings file already holds it (the supervisor wrote it); applied here, live: the location every client
         *  reads (/location), the receiver position (DAB / NDB / NAVTEX distances) and the band region. */
        if (g_handheldChild && g_hhLocReload.exchange(false)) {
            vsconfig::ServerConfig fresh; std::string lerr;
            if (vsconfig::loadServer(g_configPath, fresh, lerr)) {
                g_serverConfig.locator = fresh.locator; g_serverConfig.lat = fresh.lat; g_serverConfig.lon = fresh.lon;
                g_runtimeConfig.locator = fresh.locator; g_runtimeConfig.lat = fresh.lat; g_runtimeConfig.lon = fresh.lon;
                g_locOpts.rxGrid = fresh.locator; g_locOpts.rxLat = fresh.lat; g_locOpts.rxLon = fresh.lon;
                publishLocation(g_locOpts, nullptr);
                double la = 0, lo = 0; bool have = false;
                try { if (!fresh.lat.empty() && !fresh.lon.empty()) { la = std::stod(fresh.lat); lo = std::stod(fresh.lon); have = true; } } catch (...) {}
                if (!have && !fresh.locator.empty()) have = vssolar::gridToLatLon(fresh.locator, la, lo);
                LocalSdrShim::setReceiverCountry(fresh.country);
                if (have) { LocalSdrShim::setReceiverPosition(la, lo); vibebands::defaultRegion() = vibebands::ituRegion(la, lo, true); LocalSdrShim::setBandRegion(vibebands::defaultRegion(), true); }
                std::printf("VibeServer: location now %s\n", !fresh.locator.empty() ? fresh.locator.c_str()
                            : !fresh.lat.empty() ? (fresh.lat + ", " + fresh.lon).c_str() : "not set");
            }
        }
        // ★★ An Icom's power for the front door's radio list (icomPowerWrite): on every change, and every 30 s.
        if (!frontDoorOnly && LocalSdrShim::instance().isIcom()) {
            static std::string lastPw; static int pwTick = 0;
            bool autoOn = false, byOwner = false;
            const std::string pw = LocalSdrShim::instance().icomPowerState(autoOn, byOwner);
            const std::string key = pw + (autoOn ? "a" : "-") + (byOwner ? "o" : "-");
            const std::string ser = !g_myRadioSerial.empty() ? g_myRadioSerial : o.radioSerial;
            if (!pw.empty() && !ser.empty() && (key != lastPw || ++pwTick >= 30)) {
                icomPowerWrite(ser, pw, autoOn, byOwner);
                lastPw = key; pwTick = 0;
            }
        }
        /* ★★★ V12 beta96 follow-up (docs/v12/FEED-TEST.md — the Lenovo, 2026-11-27): THE FRONT DOOR WATCHES TOO. The door
         *  owns the SERVER-LEVEL things — the aircraft feeds and the flight-tracker hub (vibe_feeds.h "ONE OWNER PER
         *  MACHINE"), the merged community feed, the directory listing — and a save may come through a RADIO's process
         *  (Stuart's two feeds went through :48001). That radio restarted itself; the door, skipped by this watch, kept its
         *  boot-time "0 sources" until it was restarted by hand. So the door re-reads the file the same way and applies
         *  only what it owns, each only on a change (the appliers ignore an unchanged value). Nothing per-radio: the door
         *  has no radio. */
        if (frontDoorOnly && !g_configPath.empty()) {
            static int doorTick = 0;
            static long long doorStamp = -1;
            if (++doorTick >= 2) {
                doorTick = 0;
                struct stat cst{};
                if (::stat(g_configPath.c_str(), &cst) == 0) {
                    const long long stamp = (long long)cst.st_mtime * 1000000000LL + (long long)cst.st_size;
                    /* ★ The FIRST look applies too (unlike the radios' watch below): the door's main loop starts well after
                     *  its port opens, and a save in that gap would otherwise be remembered as the baseline and never
                     *  applied. Every applier here is keyed, so a first look at an unchanged file changes nothing. */
                    if (stamp != doorStamp) {
                        const bool first = doorStamp < 0;
                        doorStamp = stamp;
                        vsconfig::ServerConfig fresh; std::string e;
                        if (vsconfig::loadServer(g_configPath, fresh, e)) {
                            applyAircraftFeeds(fresh, true);   // ★★ the feeds + the flight-tracker hub (unchanged = not re-applied)
                            applyCommunityDoorRadios(fresh);   // ★★ beta95 the door's merged community feed (ignores unchanged)
                            LocalSdrShim::setCommunityMap(fresh.communityMap);
                            LocalSdrShim::setCommunityModesOff(fresh.communityOff);
                            // ★★ the listing: only when what the directory is told changed; a new share length only when IT did.
                            //    ★ b101 listingKey: the radios' aerial and names too (/vibeserver/radios), so an antenna edit
                            //      saved through a radio's process re-publishes here at once, on the same address.
                            const bool dirChanged = listingKey(fresh) != listingKey(g_serverConfig);
                            const bool shareChanged = fresh.dirShareSec != g_serverConfig.dirShareSec;
                            // ★★★ b101 the machine's live settings (the location, the landing message) — the door serves
                            //     /location and /vibeserver.json too. Before g_serverConfig follows the file: applyServerLive
                            //     keeps the door's copy of those fields itself.
                            if (g_serverLiveKey.empty()) g_serverLiveKey = serverLiveKey(g_serverConfig);
                            const bool liveChanged = serverLiveKey(fresh) != g_serverLiveKey;
                            g_serverConfig = fresh;   // ★ as the door's own save does: its view follows the file
                            if (liveChanged) applyServerLive(fresh, nullptr);
                            if (dirChanged && g_applyDirectory) g_applyDirectory(fresh, shareChanged);
                            if (!first) std::printf("VibeServer: front door re-read %s (server-level settings)\n", g_configPath.c_str());
                        }
                    }
                }
            }
        }
        /* ★★★ V12 BACKGROUND DECODING REACHES THE RADIO'S OWN PROCESS (Lenovo, 2026-10-22). The setup page saves
         *  through whichever process answered it — on a multi-radio Linux box that is the FRONT DOOR, which owns no
         *  radio — so the save path's live apply reached nobody who could act on it, and the RSP's process idled and
         *  released the radio with Nick's profile sitting in the file. config.json is the one shared truth (the
         *  config GET already re-reads it for the same reason), so every radio process watches it: a changed stamp is
         *  re-read and THIS radio's background decoding and the machine's gallery settings applied, within ~2 s of any
         *  save, by any process. Only on a change of the values, so an unrelated save restarts nothing.
         *  ★ --bg-decode on the command line wins over the file, as everywhere (command line > config.json). */
        if (!frontDoorOnly && !g_configPath.empty()) {
            static int cfgTick = 0;
            static long long lastStamp = -1;
            static std::string lastGallery;
            if (++cfgTick >= 2) {
                cfgTick = 0;
                struct stat cst{};
                if (::stat(g_configPath.c_str(), &cst) == 0) {
                    const long long stamp = (long long)cst.st_mtime * 1000000000LL + (long long)cst.st_size;
                    /* ★★ b101 THE FIRST LOOK APPLIES TOO, as the door's watch above has since beta96: this loop starts well after
                     *  the radio's port opens, and a save landing in that gap was remembered as the baseline and never applied
                     *  (found by scripts/test-live-settings.mjs — a door save two seconds after the radio came up). Every
                     *  applier below is keyed against what start-up applied (g_bgLastApplied, g_radioLiveKey, the statics
                     *  that only remember on their first sight), so a first look at an unchanged file changes nothing. */
                    if (stamp != lastStamp) {
                        lastStamp = stamp;
                        vsconfig::ServerConfig fresh; std::string e;
                        if (vsconfig::loadServer(g_configPath, fresh, e)) {
                            const vsconfig::RadioConfig* mine = nullptr;
                            for (const auto& r : fresh.radios) if (!g_myRadioSerial.empty() && r.serial == g_myRadioSerial) { mine = &r; break; }
                            if (!mine && g_myRadioSerial.empty() && !fresh.radios.empty()) {
                                const int pi = vsconfig::primaryRadio(fresh);
                                if (pi >= 0 && pi < (int)fresh.radios.size()) mine = &fresh.radios[(size_t)pi];
                            }
                            /* ★★★ b101 LIVE SETTINGS FROM ANY PROCESS'S SAVE (live_settings.h): this radio's owner settings
                             *  (the gain rules, the aerial, the landing, the etiquette — applyRadioLive), the machine's
                             *  (location, landing message — applyServerLive) and the listing, each only when ITS key changed,
                             *  so the radio's own state writes (where it was left) re-apply nothing. A save that changed only
                             *  these no longer restarts anybody; this is how the process that did NOT answer it catches up. */
                            if (mine) {
                                if (g_radioLiveKey.empty()) {
                                    if (const auto* boot = liveRadioOf(g_serverConfig, false)) g_radioLiveKey = vslive::radioLiveKey(*boot);
                                }
                                if (vslive::radioLiveKey(*mine) != g_radioLiveKey) {
                                    // ★ applyRadioLive applies background decoding and the DX scanner too, so the two
                                    //   lines below (which would now find nothing to do) are said here, as they were.
                                    const bool bgNew = o.bgDecode.empty() && mine->bgDecode != g_bgLastApplied;
                                    const bool dxNew = o.dxScan.empty() && mine->dxScan != g_dxLastApplied;
                                    applyRadioLive(fresh, *mine, false);
                                    if (bgNew) std::printf("VibeServer: background decoding re-read from %s\n", g_configPath.c_str());
                                    if (dxNew) std::printf("VibeServer: DX scanner settings re-read from %s\n", g_configPath.c_str());
                                    std::printf("VibeServer: this radio's live settings re-read from %s (no restart)\n", g_configPath.c_str()); std::fflush(stdout);
                                }
                            }
                            if (g_serverLiveKey.empty()) g_serverLiveKey = serverLiveKey(g_serverConfig);
                            if (serverLiveKey(fresh) != g_serverLiveKey) {
                                applyServerLive(fresh, mine);
                                std::printf("VibeServer: the server's live settings re-read from %s (no restart)\n", g_configPath.c_str()); std::fflush(stdout);
                            }
                            {
                                static std::string lastListing = listingKey(g_serverConfig);
                                static long long lastShare = g_serverConfig.dirShareSec;
                                const std::string lk = listingKey(fresh);
                                if (lk != lastListing) {
                                    const bool shareChanged = fresh.dirShareSec != lastShare;
                                    lastListing = lk; lastShare = fresh.dirShareSec;
                                    if (g_applyDirectory) g_applyDirectory(fresh, shareChanged);
                                }
                            }
                            if (mine && o.dxScan.empty() && mine->dxScan != g_dxLastApplied) {   // ★★★ V12 the DX scanner, the same way
                                g_dxLastApplied = mine->dxScan;
                                std::string de;
                                LocalSdrShim::setDxScan(mine->dxScan, de);
                                std::printf("VibeServer: DX scanner settings re-read from %s\n", g_configPath.c_str());
                            }
                            applyAircraftFeeds(fresh, frontDoorOnly);   // ★★ V12 beta96 server-level feeds + flight trackers, the same way
                            if (mine && o.bgDecode.empty() && mine->bgDecode != g_bgLastApplied) {
                                g_bgLastApplied = mine->bgDecode;
                                std::string be;
                                LocalSdrShim::setBackgroundDecoding(mine->bgDecode, be);
                                std::printf("VibeServer: background decoding re-read from %s\n", g_configPath.c_str());
                            }
                            /* ★★ V12 (Stuart 11-30, the RX888: "i locked vibeagc on in the setup and still had to enable it"):
                             *  the AGC lock is per radio and is enforced by THIS process (the gain handler) — a front-door
                             *  save reached only the door. The same re-read as the background plan; locking switches it on. */
                            if (mine) {
                                static int lastLock = -2;
                                if (mine->agcLock != lastLock) {
                                    const bool first = lastLock == -2;
                                    lastLock = mine->agcLock;
                                    if (!first) {
                                        LocalSdrShim::setAgcLock(mine->agcLock == 1);
                                        if (mine->agcLock == 1) LocalSdrShim::instance().setGain(-1);
                                        std::printf("VibeServer: AGC lock re-read from %s (%s)\n", g_configPath.c_str(),
                                                    mine->agcLock == 1 ? "locked on — AGC switched on" : "off");
                                    }
                                }
                            }
                            /* ★★ V12 and the ADS-B landing / keep-running, for the same reason: a front-door save must
                             *  reach the process that owns the radio. Keep-running owns the idle radio, so a change must
                             *  not wait for a restart — ticked, the radio is in ADS-B within one housekeeping tick. */
                            if (mine) {
                                static int lastAdsb = -1;
                                // ★★★ beta96 the landing map's mode + keep ride the same re-read (VDL2 kept, from the door's save)
                                static std::string lastMap = "\x01";
                                const std::string mapNow = mine->landingMap + "|" + mine->landingModes + "|" + (mine->mapKeep ? "1" : "0") + "|" + mine->singleMode + "|" + mine->bgMode;   // ★ b96-bgsplit + the background
                                if (mapNow != lastMap) {
                                    if (lastMap != "\x01") {
                                        LocalSdrShim::setVibeServerMap(mine->landingMap, mine->landingModes, mine->mapKeep);
                                        LocalSdrShim::setVibeServerBackground(mine->bgMode);   // ★★★ b96-bgsplit
                                        LocalSdrShim::setVibeServerSingle(mine->singleMode);   // ★★★ beta96
                                        std::printf("VibeServer: landing map re-read from %s (%s)\n", g_configPath.c_str(), mapNow.c_str());
                                    }
                                    lastMap = mapNow;
                                }
                                const int a = (mine->landingAdsb ? 1 : 0) | (mine->adsbKeepRunning ? 2 : 0);
                                if (a != lastAdsb) {
                                    if (lastAdsb >= 0) {
                                        LocalSdrShim::setVibeServerLandingAdsb(mine->landingAdsb, mine->adsbKeepRunning);
                                        std::printf("VibeServer: ADS-B landing re-read from %s (land %d, keep running %d)\n",
                                                    g_configPath.c_str(), mine->landingAdsb ? 1 : 0, mine->adsbKeepRunning ? 1 : 0);
                                    }
                                    lastAdsb = a;
                                }
                            }
                            /* ★ The Broadcast FM defaults, re-read like the ADS-B landing: a front-door save must reach
                             *  the process that owns the radio. The shim ignores an unchanged set (no memory is lost). */
                            if (mine) LocalSdrShim::setVibeServerFmDefaults("{" + vibefm::toJson(mine->fm) + "}");
                            // ★ An Icom's Setup-page power settings, live (the shim ignores an unchanged set).
                            if (mine && mine->driver == "icom" && !o.icomGiven)
                                LocalSdrShim::instance().setIcomPowerOptions(mine->icomPowerOn, mine->icomAutoOff, mine->icomOffDelayMin);
                            LocalSdrShim::setGalleryRedact(gallerySerials(fresh));
                            LocalSdrShim::setCommunityMap(fresh.communityMap);   // ★★ V12 beta94 live (it ignores an unchanged value)
                            LocalSdrShim::setLandingLinks(fresh.landingLinks, fresh.landingLinksWhere);   // ★★ V12 beta98 live
                            LocalSdrShim::setCommunityModesOff(fresh.communityOff);
                            if (!frontDoorOnly) applySpotReporting(fresh, mine);   // ★ V12 beta90 PSK Reporter, live
                            const std::string gk = std::to_string(fresh.galleryMb) + (fresh.galleryPublic ? "p" : "-") + (fresh.gallerySaveLive ? "l" : "-");
                            if (gk != lastGallery) {
                                if (!lastGallery.empty())
                                    LocalSdrShim::setGallery(vsGalleryDir(), o.galleryMb >= 0 ? o.galleryMb : fresh.galleryMb,
                                                             fresh.galleryPublic, fresh.gallerySaveLive);
                                lastGallery = gk;
                            }
                        }
                    }
                }
            }
        }
        /* ★★★ b101 A RESTART ASKED FOR BY ANOTHER PROCESS (restart_target.h). The door asks a radio when a save changed only
         *  that radio's restart fields; a radio asks the door when a save on its page changed the machine's. The one that
         *  restarts takes the restart path every save already takes (below): exit for systemd's / vsd-unit's Restart=always,
         *  or execv in place where nothing supervises — so only the process asked restarts, under any init or none.
         *  ★ Once a second, a stat of one file. A request from before this process started is already applied (it read the
         *    saved config at start) and is only removed. */
        if (!g_restartRequested.load() && (frontDoorOnly || (!g_myRadioSerial.empty() && vsconfig::needsFrontDoor(g_serverConfig)))) {
            static const std::string rqDir = handoffDir();
            std::string rqWhy;
            const auto t = vsrestart::takeRequest(rqDir, frontDoorOnly ? std::string() : g_myRadioSerial, g_processStartWall, rqWhy);
            if (t == vsrestart::Take::Restart) {
                std::printf("VibeServer: %s to apply a saved setting (%s)\n",
                            frontDoorOnly ? "a radio's setup page asked the front door to restart the server"
                                          : "the front door asked this radio to restart",
                            rqWhy.empty() ? "settings" : rqWhy.c_str());
                std::fflush(stdout);
                g_restartNotBefore.store(nowMonoSecs());
                g_restartRequested.store(true);
            } else if (t == vsrestart::Take::Stale) {
                std::printf("VibeServer: a restart request from before this start was already applied \xe2\x80\x94 removed\n");
            }
        }
        // ★ The DSP path only raises a FLAG; the write happens here, off that thread.
        LocalSdrShim::instance().saveSpectrogramIfDue();
        LocalSdrShim::instance().saveConnLogIfDue();
        // ★ The heartbeat that makes a crashed radio give its slot back — see refreshOccupancy.
        LocalSdrShim::instance().refreshOccupancy();
        // ★ The pocket hotspot's state is read by its own thread, started with the front door (see there).
        // ★★ THE MOVING LOCATION, every 10 s, in every process (the door writes it; radios serve it too).
        {
            static int locTick = 0;
            static std::string lastKey = "?";
            if (++locTick >= 10) {
                locTick = 0;
                bool ch; const auto mv = vsmoveloc::current(ch);
                const std::string key = mv.valid ? (mv.region ? "r:" : "t:") + mv.label : std::string();
                if (key != lastKey) {
                    const bool first = lastKey == "?";
                    lastKey = key;
                    if (!first) {
                        publishLocation(g_locOpts, mv.valid ? &mv : nullptr);
                        if (g_amFrontDoor.load() && g_applyDirectory) g_applyDirectory(g_serverConfig, false);
                    }
                }
            }
        }

        // ── ★★★ SCHEDULED UPDATES ────────────────────────────────────────────────────────
        // ★★ Two independent schedules. They ask the SAME helper the admin page's buttons ask,
        //    by writing the same request file — one path to privilege, one action whitelist.
        // ★★★ THE GUARD IS THE DATE OF THE LAST RUN, not a countdown. A countdown restarts with
        //     the process, and this process is restarted BY the very update it performs — which
        //     would loop.
        {
            static int lastSrvYday = -1, lastAllYday = -1;
            const std::time_t now = std::time(nullptr);
            std::tm lt{};
            localtime_r(&now, &lt);
            auto due = [&](int hour, int day, int& lastYday) {
                if (hour < 0) return false;
                if (day >= 0 && lt.tm_wday != day) return false;
                if (lt.tm_hour != hour || lastYday == lt.tm_yday) return false;
                lastYday = lt.tm_yday;
                return true;
            };
            // ★ VibeServer first when both land on the same hour: it is the small, low-risk one,
            //   and if the system upgrade then wants a reboot we have already taken ours.
            std::string err;
            /* ★★★ b101 HELD WHILE THE OWNER'S HEAT RULE IS TRIPPED (Setup › CPU, off by default). A due update is kept
             *  PENDING, not dropped, and starts once the CPU is 5 °C below the owner's number — up to 12 hours later; after
             *  that it is left for the next scheduled day (said in the log). Checked once a minute, and only while one is
             *  pending, so this costs nothing on a box that is not waiting. A MANUAL update never waits (the admin page
             *  warns instead). */
            static bool srvPending = false, allPending = false;
            static std::time_t pendingSince = 0, lastHeatCheck = 0;
            if (due(o.updateSrvHour, o.updateSrvDay, lastSrvYday)) { if (!srvPending && !allPending) pendingSince = now; srvPending = true; lastHeatCheck = 0; }
            if (due(o.updateAllHour, o.updateAllDay, lastAllYday)) { if (!srvPending && !allPending) pendingSince = now; allPending = true; lastHeatCheck = 0; }
            if ((srvPending || allPending) && now - lastHeatCheck >= 60) {
                lastHeatCheck = now;
                std::string hw;
                if (vibeadmin::heatDefersHeavyWork(&hw)) {
                    static std::time_t lastSaid = 0;
                    if (now - pendingSince > 12 * 3600) {
                        std::printf("VibeServer: scheduled update skipped for today \xe2\x80\x94 still warm after 12 hours (%s)\n", hw.c_str());
                        srvPending = allPending = false;
                    } else if (now - lastSaid >= 1800) {
                        lastSaid = now;
                        std::printf("VibeServer: scheduled update waiting \xe2\x80\x94 %s\n", hw.c_str());
                    }
                } else {
                    if (srvPending) {
                        srvPending = false;
                        if (LocalSdrShim::instance().adminAction("update", err))
                             std::printf("VibeServer: scheduled VibeServer update started\n");
                        else std::printf("VibeServer: scheduled update failed to start — %s\n", err.c_str());
                    }
                    if (allPending) {
                        allPending = false;
                        if (LocalSdrShim::instance().adminAction("update-all", err))
                             std::printf("VibeServer: scheduled system update started\n");
                        else std::printf("VibeServer: scheduled system update failed to start — %s\n", err.c_str());
                    }
                }
            }
        }
        if (!shim.isRunning()) {
            std::fprintf(stderr, "VibeServer: capture stopped unexpectedly.\n");
            break;
        }
        // ★★ A SAVE FROM THE SETUP PAGE ASKS FOR A RESTART. Exit cleanly and let systemd bring us
        //    back with the new config — the settings that matter most (the channel method, the
        //    locked window, the capture rate) are read ONCE at start, and Stuart's rule is "never
        //    switch methods live, it is in the setup".
        // ★ Exit 0, not a failure code: this is a requested restart, and `Restart=always` must
        //   treat it as routine. A non-zero exit here would look like a crash in the journal of a
        //   box nobody can see.
        // ★ Hold off until the reply has had time to leave — see where this is set.
        if (g_restartRequested.load() && nowMonoSecs() >= g_restartNotBefore.load()) {
            std::printf("\nConfiguration saved — restarting to apply it.\n");
            /* ★★★ b101 IN OUR CONTAINER THE DOOR'S EXIT DID NOT TAKE THE RADIOS WITH IT (restart_target.h): vsd-unit restarted
             *  the door alone, so a whole-server save left every radio on its old settings. The door asks each radio on its
             *  way out — the same request a one-radio change uses — so an image whose vsd-unit predates its PartOf fix still
             *  restarts them. systemd (PartOf) and a no-init box (reap and re-fork) need nothing from here. */
            if (frontDoorOnly && vsrestart::doorExitAsksRadios(supervisorKind())) {
                const std::string dir = handoffDir();
                for (const auto& r : g_serverConfig.radios) {
                    if (!r.enabled || !r.configured || r.serial.empty()) continue;
                    if (vsrestart::writeRequest(dir, r.serial, {"the whole server restarted"}))
                        std::printf("VibeServer: asked radio %s to restart with the server (no systemd here to carry it on)\n", r.serial.c_str());
                }
            }
            // ★★ SAVE BEFORE A RESTART. This is the common case by far — every settings save
            //    restarts the server, and losing a day of history to a one-field change is what
            //    made persistence necessary in the first place.
            LocalSdrShim::instance().saveSpectrogram();
            LocalSdrShim::stopMdns();
            /* ★★★ A SAVE MUST NEVER BE ABLE TO TAKE THE RECEIVER OFF THE AIR, and without this it
             *  could. The restart here is `return 0` and a reliance on systemd's Restart=always —
             *  which only works if we actually EXIT. Stuart's OWRX box, 2026-09-11: the server
             *  printed "Configuration saved — restarting to apply it", logged "local SDR stopped",
             *  and then sat there. Seven minutes later the process was still alive (same pid),
             *  answering nothing on 48000, with five sleeping threads and both USB devices
             *  released. systemd never restarted it because it never died.
             *
             *  ★★ THE SUSPECT IS THE SDRplay TEARDOWN. That box had just been set up with an RSP1A,
             *     and this file already records that unwinding SDRplay device selection has hung
             *     inside the API's own shared mutex before (see the note on restartStream and
             *     setPaused). A blocking Uninit/Release is exactly this shape.
             *
             *  ★ So do not depend on a clean stop to get us restarted. The spectrogram is already
             *    saved on the line above and the config is on disk; there is nothing left worth
             *    waiting for. If stop() has not returned in eight seconds, leave anyway — _exit
             *    skips destructors deliberately, because a destructor is precisely what is stuck.
             *    The kernel closes the USB handles, systemd brings us straight back.
             *  ★ Detached, and it exits the process rather than being joined: the whole point is
             *    that the thread it is guarding may never finish. */
            /* ★★★ AND THE WATCHDOG'S OWN LAST WORDS MUST NOT BE ABLE TO HANG IT.
             *
             *  This printed its message and then did not exit. Stuart's OWRX box, 2026-09-13,
             *  after a settings save through the tunnel:
             *      13:58:22  Configuration saved — restarting to apply it.
             *      13:58:31  shutdown did not complete in 8s — exiting anyway ...
             *  and FORTY MINUTES LATER the same pid was still alive, answering nothing on 48000.
             *  The message is proof the thread woke and reached the print; _exit() is a syscall
             *  that cannot fail. So the hang was BETWEEN them, and the only call there was
             *  `fflush(nullptr)` — which flushes EVERY open stream in the process, including the
             *  popen() pipe for cloudflared and whatever stdout is attached to. A blocking flush
             *  down a pipe nobody is draining never returns.
             *
             *  ★★★ THE GUARD AGAINST A HANG MUST NOT CONTAIN ONE. The whole reason this thread
             *      exists is that something else is already stuck; anything it calls must be
             *      bounded. write(2) is a single unbuffered syscall on a fd we know is open, and
             *      it is what _exit's own contract expects — no destructors, no stream machinery,
             *      no locks held by the threads we are escaping.
             *  ★ Nothing is lost by dropping the flush: the spectrogram is saved above, the config
             *    is on disk, and this message goes straight to fd 2 rather than through stdio. */
            armShutdownWatchdog();   // ★ the same net the plain stop has — see there
            LocalSdrShim::noteProcessExiting();   // ★ exit or execv next — see stopLocked (2026-10-05)
            shim.stop();
            // ★★★ IF NOTHING WILL BRING US BACK, BRING OURSELVES BACK. "Restart" here is `return
            //     0` and a reliance on systemd's Restart=always — so on a box with no init, every
            //     settings save from the Server tab KILLED THE SERVER and the page then waited for
            //     something that was never coming, reporting "Could not reach the server."
            //     (tgcfabian, 2026-08-09: the radio tabs saved fine because only the master save
            //     restarts.) A save that takes the receiver off the air is the worst possible
            //     outcome for the one control an owner must use.
            // ★★ REAP FIRST. execve keeps our pid, so PR_SET_PDEATHSIG will NOT fire for the radio
            //    children — they would survive, keep their devices, and the fresh instance would
            //    fork a second set that could not open anything.
            // ★ selfExePath() with the original argv: same binary, same flags, same --radio.
            // ★★★ NOT "/proc/self/exe" — THAT DOES NOT EXIST ON macOS, and this was the second exec
            //     site in this file. The first was fixed when Full mode came to the Mac;
            //     THIS ONE WAS MISSED, so every settings save on a Mac stopped the server, failed
            //     to bring it back, and left the setup page waiting for ever on "restarting"
            //     (Stuart, 2026-08-11). The failure is invisible on Linux, which is exactly why
            //     the sibling survived the first fix.
            //     ★★ The repo's own rule, again: WHEN YOU FIX ONE, GREP FOR ITS SIBLINGS. Two
            //        execs of the same binary, one fixed and one not, is the same shape as the
            //        fftRate/clientBins twins and the nr/notch pair.
            if (!haveServiceManager()) {
                reapRadios();
                std::printf("No service manager here, so restarting myself.\n");
                std::fflush(stdout);
#ifdef _WIN32
                vibeproc::restartSelf();          // ★ never returns when it works
#else
                const std::string me = selfExePath();
                if (!me.empty()) execv(me.c_str(), g_argv);
                execvp(g_argv[0], g_argv);        // last resort: PATH lookup
#endif
                std::fprintf(stderr, "VibeServer: could not restart myself (%s) — "
                                     "start it again with: vibeserver --serve\n", strerror(errno));
            }
            if (noRadioKids()) endProcessAfterStop(0);   // ★★★ beta92: no static destructors after the stop — see there
            return 0;
        }
    }

    armShutdownWatchdog();   // ★★★ a plain stop (systemctl restart, a reboot) had NO net — see there
    std::printf("\nStopping…\n");
    std::fflush(stdout);
    // ★★★ AND ON A PLAIN STOP, which is the path `systemctl restart` and a reboot actually take —
    //     SIGTERM sets g_stop and we arrive here. The first cut of this only saved on the
    //     SETUP-PAGE restart, so a reboot silently lost the history it was written to protect; the
    //     edit had matched the wrong `stopMdns()` of the two. Both exits save now.
    LocalSdrShim::instance().saveSpectrogram();
    // ★★★ STOP THE mDNS RESPONDER, or every exit is an ABRT. It keeps a STATIC std::thread, so
    //     at process exit its destructor runs on a still-joinable thread and std::terminate
    //     fires: "terminate called without an active exception", status=6/ABRT in the journal on
    //     EVERY restart from the moment advertising was first wired in (2026-08-05, 16:40 — the
    //     timeline is what identified it, since the message names nothing).
    //     ★ Harmless in itself, and exactly the kind of noise that hides the first REAL crash.
    LocalSdrShim::stopMdns();
    // ★★★ THE PROCESS ENDS HERE, so the dongle is left to the kernel — closing it after the cancel is
    //     the libusb abort every stop of the Pi 2's radio took (see stopLocked, 2026-10-05).
    LocalSdrShim::noteProcessExiting();
    shim.stop();
    if (noRadioKids()) endProcessAfterStop(0);   // ★★★ beta92: the process ends with its stop — see endProcessAfterStop
    return 0;
}
