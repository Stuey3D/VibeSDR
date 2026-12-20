// VibeSDR V4 — local-SDR shim: RTL-SDR → FFT + demod → localhost UberSDR.
// Stage 3 added the spectrum WebSocket; Stage 4 adds the demodulated-audio
// WebSocket (int16 PCM, mono or stereo for WFM) plus tune/mode/bandwidth
// control, so the existing VibeSDR audio engine plays local hardware.
#pragma once
// ★ <cstdint> EXPLICITLY. Clang (Android NDK, Apple) pulls the fixed-width types in transitively
// through <string>/<vector>; GCC 14 on Debian 13 does NOT, so uint32_t/uint64_t here failed to name
// a type and the whole shim refused to compile on the Raspberry Pi (2026-07-31). Include what you
// use — the header is shared by three toolchains and can only rely on what the standard promises.
#include <cstdint>
#include <string>
#include <vector>

#include <functional>

namespace vibe {

class LocalSdrShim {
public:
    static LocalSdrShim& instance();

    /** The radio's highest usable sample rate in Hz, or 0 when no radio is open.
     *  ★ Forwards to the SAME per-driver list the setup page and hwinfo use. This file already
     *    warns that there are three rate sources and that fixing one leaves the others wrong —
     *    so this is a forwarder, never a fourth table. */
    unsigned maxSampleRateHz();

    // Open the RTL-SDR on `fd`, start FFT + demod pipelines and the localhost
    // server (spectrum + audio WebSockets). Returns the chosen TCP port (>0) on
    // success, or -1 with `err` set. `fd` stays owned by the caller (Kotlin).
    int start(int fd, int vid, int pid,
              double centerFreq, double sampleRate, int gainTenthDb,
              int fftSize, double fftRate, const std::string& mode, std::string& err);

    // RTL-TCP source (rtl_tcp protocol over the network — no USB/librtlsdr, so it
    // works on iOS too). Same pipeline as start(), IQ from a TCP socket.
    // ── VibeServer (share this device's radio, server-side DSP) ──────────────
    //
    // The shim ALREADY is an UberSDR-compatible server: it owns the dongle, runs
    // the FFT and the demodulator, and serves SPEC frames + PCM audio over a
    // WebSocket. It has simply never listened anywhere but loopback. Bind it to
    // 0.0.0.0 and a remote VibeSDR connects to it exactly as it would to any
    // UberSDR instance — no new client code, and the wire carries pictures and
    // sound (tens of KB/s) instead of raw IQ (4.8 MB/s).
    //
    // Call BEFORE start(). Off by default: this WebSocket carries tuning control
    // and has no authentication, so it must never leave loopback by accident.
    static void setServeOnLan(bool on);
    static bool serveOnLan();
    /** ★★★ WHERE THE PORT IS BOUND, SEPARATELY FROM WHETHER WE ARE SERVING (2026-11-12 security pass).
     *  serveOnLan() is BEHAVIOUR as well as an address: it switches off loopback-is-owner trust and
     *  switches on the owner's rate, FFT and bandwidth caps and the gain locks. A radio process behind
     *  the front door must keep all of that exactly as a serving radio — its listeners are remote people
     *  whose sockets the door handed over — while its OWN TCP port answers this machine only. true =
     *  bind 127.0.0.1 whatever serveOnLan says. Call BEFORE start(). Off by default, so every server
     *  that is reached on its own port (Simple mode, the Android server app, the Mac's in-process
     *  Simple server) binds exactly as before. */
    static void setBindLocalOnly(bool on);
    static bool bindLocalOnly();

    // VibeServer PIN auth. When a non-empty secret is set, incoming LAN clients
    // must pass an HMAC-SHA256(secret, nonce) challenge-response before the
    // spectrum/audio WebSockets upgrade — the secret itself never crosses the
    // wire. Empty secret (default) = open access (no PIN). Set BEFORE start().
    /** Listen on THIS port. 0 (default) = scan 48000..48049 and take the first free one. An
     *  explicit port is used or the start FAILS — never silently moved, or a port-forward or a
     *  saved client bookmark would break with no visible cause. Set BEFORE start(). */
    static void setVibeServerPort(int port);
    static void setVibeServerAuth(const std::string& secret);
    /** ★★★ A PIN FOR THIS RADIO ALONE, alongside the server's master. Either opens this radio;
     *  only the master opens the others. Lets one machine share some radios freely and reserve
     *  another — a club whose members are licensed for different bands, in Stuart's case. */
    static void setVibeServerRadioAuth(const std::string& secret);
    // Server-side compatibility limits, for low-end hosts / slow networks. A
    // maxBandwidthHz <= 0 means "no cap"; maxFftRate <= 0 means "server default".
    // The client still interpolates the waterfall, so a throttled fps stays
    // smooth. Set BEFORE start() (honoured on the serving path only).
    static void setVibeServerLimits(double maxBandwidthHz, double maxFftRate);
    /** ★★★ beta96 b96-setupux the frame rate's SOURCE, for hwinfo (`fpsEff` the rate this radio is set to run at, `fpsFollow`
     *  it follows the server's, `fpsServer` the machine's default) — so a client never guesses which number applies. */
    static void setVibeServerFpsSource(double effFps, bool follow, double serverFps);
    /** Require listeners to keep their idle power-saving on (they normally choose). For a host on
     *  solar/cellular where saving power outranks a listener's preference. Set BEFORE start(). */
    /** Hand the SDR to another program while nobody is listening. Off by default. */
    static void setVibeServerReleaseWhenIdle(bool on);
    /** ★★★ b101 "Let go after: Never — always on": keep capturing with nobody listening — never parked, never
     *  released (the spectrogram radio's never-idle path). The idle grace keeps its other meanings. */
    static void setVibeServerAlwaysOn(bool on);
    static bool vibeServerAlwaysOn();
    /** ★★★ Keep radio alive (Android, 2026-10-06): while serving the radio is never released — the low
     *  battery state parks it instead, so its USB port never goes quiet. See g_vsKeepRadioAlive. */
    static void setKeepRadioAlive(bool on);
    /** Tell the connected client the host is looking for it — the browser tab flashes and tries to
     *  focus itself. Uses the socket we already have, so no browser automation and no permission
     *  prompt. No-op when nobody is listening. */
    void summonClient();
    // Compressed (IMA-ADPCM) audio on the /ws/audio path (default on). A client
    // that hits a decode issue can ask the server to fall back to raw int16 PCM.
    static void setVibeServerCompressAudio(bool on);
    /// Owner policy: may a client that cannot decode Opus be served RAW audio
    /// (~187 KB/s of the owner's uplink each)? Default OFF.
    /** VsUncompressedAudio: 0 = off, 1 = listener's choice, 2 = compatibility fallback only.
     *  Loopback clients are outside this setting entirely and always get raw PCM. */
    static void setVibeServerUncompressedAudio(int mode);
    /** ★ ADMIN PASSWORD — a second secret, gating CONTROL rather than ACCESS. The PIN decides
     *  who may listen; this decides who may touch bias-T, direct sampling and calibration.
     *  Independent of the PIN on purpose: a public receiver may be open to all listeners and
     *  still refuse a visitor putting DC on the feedline. Empty = nothing is protected. */
    static void setVibeServerAdminSecret(const std::string& secret);

    // ── ★★★ WHAT A LISTENER MAY DO TO THE FRONT END ────────────────────────────────────────
    //
    // ★★★ A CEILING, NOT A LOCK. The admin gate takes the gain away entirely on a shared receiver;
    //     these leave the control in the listener's hands and simply stop it going too far. An
    //     owner capping FM wants the front end protected and the listener left alone, not to field
    //     gain requests all evening (Stuart, 2026-08-12). See briefs/BRIEF-admin-gain-limits.md.
    // ★★ VALUES ARE IN THE RADIO'S OWN UNITS — tenths of a dB on an RTL, an RF slider POSITION on
    //    an RSP. The three radios do not share a gain model and nothing here pretends they do.

    /** Per-band ceilings, "fm:250, 0-30M:400". Empty = no limit anywhere (today's behaviour). */
    static void setGainLimits(const std::string& csv);
    /** ★★ b101 "Hide DC spike" (config dcRepair, Setup › the radio's hardware): bridge the tuner's DC line in the spectrum
     *  rows — display only (vibe_dc_bin_repair.h). Live: the next row follows. Inert on a radio with no DC spike at a known
     *  place (an HF+, an RX888, a SpyServer, an Icom, a relayed rtl_tcp stream). Default ON. */
    static void setDcSpikeRepair(bool on);
    /** Per-band IF ceilings, kHz, "fm:1200, air:2400" — see setIfBwLimits. */
    static void setIfBwLimits(const std::string& csv);
    /** The owner's IF ceiling at this frequency in Hz, or -1 for none. */
    static int  ifCapAtHz(double hz);
    /** The gain to return to when everybody has left, in the radio's units. -1 = leave it be. */
    static void setRestGain(int gain);
    /** Force the AGC on and refuse to let a listener turn it off (RSP and Airspy HF+). */
    static void setAgcLock(bool on);
    /** RTL only. Protection: come DOWN from the owner's gain when the ADC rails, and return to it.
     *  AGC: the same loop with the ceiling raised to the tuner's maximum, the owner's figure
     *  becoming the starting point. See the notes by g_ovlProtect. */
    static void setOverloadProtect(bool on);
    void        setVibeAgcRtl(bool on);
    /** ★ The tuner's IF filter follows the zoom (RTL only). Persisted in the server's config —
     *  see RadioConfig::tunerBwAuto — so it survives a restart and is not re-asserted by a client. */
    void        setTunerBwAuto(bool on);
    /** ★ What is HOSTING this server ("VibeSDR 10.5 for Android"), reported beside — never instead
     *  of — the engine version. See g_srvHost for why the two must not share a field. */
    static void setServerHost(const std::string& label);
    /** The ceiling in force at a frequency, or -1 for none. Public so the client can be told. */
    static int  gainCapAt(double hz);
    /** Where the listener actually is — the VFO, falling back to the capture centre. This is the
     *  frequency a gain ceiling is judged against: on the radios where a cap applies at all (the
     *  ones a listener can still move the gain on) the hardware follows the VFO anyway, and it is
     *  what the owner means by "when I tune into FM". */
    double listenFrequency() const;
    static bool agcLocked();
    /* ★★★ THE CEILING AS A SETTING, NOT ONLY AS A LIMIT (Stuart, 2026-08-28). With the lock on, a
     *   band that HAS a ceiling is fixed there and no listener may move the gain — the same
     *   figures, read a different way. A band with no ceiling is untouched: the lock changes what
     *   a rule MEANS, it never invents one.
     * ★★ ifGainCapAt is the SDRplay's second stage (tgcfabian's RSP1 clone: the RF stage alone does
     *   not do it), and gainSplitAt is the HackRF's LNA share of the total, 0-100 — a total does
     *   not determine two stages, so a ceiling is enough to limit with and not enough to SET
     *   with. Both are read only where they mean something; see the setters. */
    /** The sample rate is PINNED rather than capped — see the definition. */
    static void setVibeServerRateLock(bool on);
    /** DAB may borrow 2.048 MS/s while it runs, on a receiver configured slower. */
    static void setVibeServerDabRateBoost(bool on);
    /** ★★★ A RADIO THAT FELL OVER AT A RATE A MODE BOOSTED TO (vibe_rate_guard.h). `base` is a path prefix beside the
     *  config (<base>.json, <base>.marker). Call it BEFORE setVibeServerDabRateBoost: a marker left by a run that died at
     *  a boosted rate switches the rate switch off there. */
    static void setRateGuardBase(const std::string& base);
    /** {fault,at,rate,mode,blocked,say} — for the setup page, the app and the hardware endpoint. */
    static std::string rateGuardJson();
    /** ★ beta95: after setRateGuardBase, a pre-beta95 record's give-back, ONCE: 0 none, 1 dabRateBoost on, 2 ism256 on. */
    static int rateGuardGaveBack();
    /** ★★ beta95 a multi-radio machine's FRONT DOOR: each enabled radio's blocked modes, so the door's community.json is
     *  ONE merged feed for the whole machine (a layer any radio may share). Empty = judge by this process's own. */
    static void setCommunityDoorRadios(const std::vector<std::string>& blockedPerRadio);
    static void rateGuardClear();
    /** ADS-B at 2.56 MS/s on an RTL: the owner's own switch (not tied to the rate switch); never the default. */
    static void setVibeServerAdsb256(bool on);
    /** ★ V12 balloons: where Horus payload names are kept (`<data dir>/horus`); the download shares the ADS-B data's
     *  transport, so call it after that one is installed (vibe_horus_names.h). */
    static void setHorusNamesDir(const std::string& dir);
    /** ★ V12 ISM at 2.56 MS/s on an RTL (MeshCom 433.175 beside LoRa-APRS 433.775): the owner's switch; never the default. */
    static void setVibeServerIsm256(bool on);
    /** ★ Raw IQ out: 0 off, 1 local network only, 2 local + public (tunnel); maxUsers 0 = host default. */
    static void setVibeServerRawIq(int mode, int maxUsers, int lanMaxHz = 0);
    /** ★ A transient line for every listener's VTS bar (the `vts` notice field). */
    void sayVts(const std::string& text);
    /** ★ Wide impulse blanker on the raw capture: 0 off, 1 auto (only below 30 MHz), 2 on. */
    static void setVibeServerNbWide(int mode);
    /** ★★ V12 VFO A/B — the owner's switch (default on): may listeners add a VFO B? */
    static void setVibeServerVfoB(bool on);
    /** Modes and decoders the owner has switched off, comma separated (e.g. "dab,cwl"). */
    static void setVibeServerBlockedModes(const std::string& csv);
    static void setGainLock(bool on);
    /** ★★★ WHICH BANDS ARE FIXED — per band, because a receiver can want FM held at one figure
     *  while HF stays adjustable under a ceiling (Stuart, 2026-08-28). Same band syntax as the
     *  ceilings; an "all" rule covers the whole radio, which is how a radio-wide lock is spelled.
     *  ★ setGainLock is the LEGACY radio-wide flag from 4.1.47/48 and applies only while this list
     *    is empty, so an owner who has since locked one band is not locked on all of them. */
    static void setGainLocks(const std::string& csv);
    /** Is the gain FIXED at this frequency? Always false where there is no ceiling to be fixed at. */
    static bool gainLockedAt(double hz);
    /** ★★★ THE LEAST IF GAIN REDUCTION A LISTENER MAY USE, in dB — the units the client's own
     *  slider shows and the wire field `ifgr` carries (20 = maximum gain, 59 = minimum). A BIGGER
     *  number is a TIGHTER limit, which is why it is named for the reduction rather than dressed up
     *  as a ceiling. -1 = none. */
    static void setIfGrFloors(const std::string& csv);
    static int  ifGrFloorAt(double hz);
    static void setGainSplits(const std::string& csv);
    static int  gainSplitAt(double hz);
    /** ★★★ AIRSPY R2 / MINI ONLY: which preset CURVE a limited band is held on, "fm:1" —
     *  0 = Linearity, 1 = Sensitivity (the `curve` wire field's meaning). Read only where the band
     *  also has a gainLimits entry; see vibe_airspy_limit.h for the whole rule.
     *  gainCurveAt: 0/1, or -1 when not serving or nothing is written for this frequency. */
    static void setGainCurves(const std::string& csv);
    static int  gainCurveAt(double hz);
    /** ★★★ RTL OVERLOAD PROTECTION — one call per second, FROM THE DSP THREAD ONLY. It takes the
     *  hardware lock and touches the tuner, so the libusb callback must never call it (see the
     *  note on enqueueIq). Non-static: it works on the live device. */
    void overloadTick();
    /** ★★★ V12 beta92 THE SATELLITE-PASS GAIN HOLD ON AN AIRSPY R2 / MINI (vibe_sat_gain_airspy.h) — the housekeeping
     *  thread, every 2 s beside overloadTick: hardware AGC off, measure, one preset, hold, the owner's state put back. */
    void airspySatTick();
    /** ★★★ THE VibeAGC RECORD (vibe_agc_record.h, 2026-10-20). agcRecordTick: one call a second from the same
     *  housekeeping thread — takes a snapshot of the loop's inputs only while the gain is moving or within 30 s of
     *  an event. agcRecordJsonl: the whole bounded ring, oldest first, one JSON object per line (admin-only: it is
     *  served at /vibeserver/admin/agc and is the ONE function a diagnostics bundle should include). */
    void agcRecordTick();
    static std::string agcRecordJsonl();
    /** The gain the radio is ACTUALLY set to, in its own units (tenths of a dB on an RTL);
     *  -1 = auto/AGC. Sent in hwinfo so a remote client can SHOW the truth instead of imposing
     *  its own remembered value on a radio it does not own. */
    int currentGainTenthDb() const;
    /** ★★★ ANDROID RE-ENUMERATION RECOVERY. True when the dongle this engine opened from a USB
     *  descriptor has gone dead (it dropped off the bus, or re-enumerated on a new path) and the engine
     *  is waiting for a FRESH descriptor — which only UsbManager can supply. Always false elsewhere. */
    bool usbNeedsFreshFd() const;
    /** ★★ Is the engine's USB handle dead — whether or not it is asking for a fresh fd RIGHT NOW? After
     *  a fresh fd that would not open, usbNeedsFreshFd() goes quiet for a back-off (2 s doubling to
     *  60 s) while the radio is still gone; Kotlin reads this so that quiet is never taken for "the
     *  radio is back", which would reset the five-minute radio-gone clock (2026-10-05). */
    bool usbHandleDead() const;
    /** ★ What the owner has to do about the radio, when only a hand on the cable will fix it ("… needs
     *  unplugging and plugging back in"); "" = nothing to say. See radioProblem in the .cpp. */
    std::string radioProblemText() const;
    /** Hand the engine a fresh descriptor for its dongle after usbNeedsFreshFd(). The engine takes its
     *  own dup, so the caller keeps (and later closes) its UsbDeviceConnection as usual. Refused
     *  (false) when nothing asked for one — a live handle is never swapped underneath a stream. */
    bool adoptFreshUsbFd(int fd);
    /** ★★ Android saw the radio ATTACH (a new device instance): any back-off left over from fresh fds
     *  that failed on the OLD instance is spent, so the next request goes out at once. A TV that brings
     *  the dongle back for ~10 s at a time cannot wait out a 60 s back-off (2026-10-06). */
    void usbRadioAttached();
    /** ★★★ Reverse proxies whose X-Forwarded-For we believe, comma separated (addresses/CIDRs).
     *  EMPTY = trust nobody and read no headers, which is the default: the header is
     *  client-supplied, so believing it from any peer lets a stranger forge an address and walk
     *  through the ban list. See vibe_proxy.h. */
    static void setTrustedProxies(const std::string& csv);
    /** ★ Trust loopback's X-Forwarded-For while WE are running the tunnel — see the long note by
     *  the definition. Android calls the same thing through VibeTunnel.applyLoopbackTrust. */
    static void setTunnelLoopbackTrust(bool on);
    /** The directory's shared secret, for answering its address challenge. */
    static void setDirectoryKey(const std::string& key);
    /** ★★★ b101 THE ANSWER TO A CONFIG POST, from the daemon's config handler (ConfigSetFn), on the SAME thread as the
     *  request: {"ok":true,"restart":false,"live":true,…} for a save applied live, the dry run's verdict, or a restart.
     *  Empty (an older daemon) = the old fixed answer, {"ok":true,"restart":true}. */
    static void setConfigSaveOutcome(const std::string& json);
    /** ★ Per-listener time limit in MINUTES; 0 = unlimited (default). For a PUBLIC receiver,
     *  where one client per radio makes the server a queue of one. Loopback and admin sessions
     *  are exempt. On expiry the listener is told, disconnected, and their address held on a
     *  short cooldown — without that they would simply reconnect and carry on. */
    static void setVibeServerSessionLimit(int minutes);
    /** Is a listener currently holding the radio? Used by the identity endpoint. */
    bool isBusy() const;
    /** How many spectrum listeners are attached. ★ `isBusy` answers a one-at-a-time question; on
     *  a shared receiver the owner wants the NUMBER, and someone deciding whether to connect
     *  wants to know there is room. */
    int  listenerCount() const;
    /** How many are waiting in the queue for a slot. 0 when nobody is. */
    int  waitingCount() const;
    /** The captured span in Hz (the sample rate). 0 when nothing is running. */
    double captureSpanHz() const;
    /** ★ V12 the RECEIVABLE part of that capture: an HF+'s outer filter skirt left out (Impl::usableSpan), else the rate. */
    double usableSpanHz() const;
    /** ★ V12 the rates this radio lists (supportedRates), as numbers — empty when nothing is held. */
    std::vector<double> listedRatesHz();
    /** Full-rate raw IQ on offer: the capture rate in Hz, or 0 when not (see Impl::iqFullRateOffered). */
    int rawIqFullRate() const;
    /** ★★ SPECTROGRAM PERSISTENCE. Setting a path also LOADS whatever is there, so a restart keeps
     *  the history the landing page exists to show. Empty path (the default, and every phone) =
     *  memory only, exactly as before.
     *  ★ The daemon drives the writing: `saveSpectrogramIfDue()` from its own loop, and
     *    `saveSpectrogram()` on the way out. A 3 MB write must never land on the DSP thread. */
    void setSpectrogramPath(const std::string& path);
    void saveSpectrogram();
    void saveSpectrogramIfDue();
    /** Seconds until the current listener's limit expires; -1 when there is no limit,
     *  nobody is listening, or the listener is exempt (loopback / admin). */
    /** Seconds left on the listening limit, or -1 for none.
     *  @param adminOverride 1 = the ASKING listener is admin (exempt), 0 = it is not,
     *         -1 = no particular listener, fall back to the radio-wide flag. The exemption belongs
     *         to a listener, so on a shared receiver answering it radio-wide made one person's
     *         countdown depend on whether somebody else was unlocked. */
    int  occupantSecsLeft(int adminOverride = -1) const;

    // ── ★★★ THE ADMIN API — monitoring, listeners, bans, maintenance ─────────────────────────
    //
    // Serves /vibeserver/admin/*, reached from the SERVER ADMIN button at the bottom of the
    // client's menu once the admin session is unlocked. Gated on the SAME nonce + HMAC challenge
    // as the config API — see the routing comment in local_sdr_shim.cpp for why there is no
    // fourth credential mechanism, and no web terminal.

    /** Where the ban list is persisted (one JSON object per line). Empty = memory only, which is
     *  every phone: an app has no /var/lib and nobody to ban. Setting a path also LOADS it. */
    void setBanListPath(const std::string& path);
    /** ★★ Where the owner's listener-facing notice lives. A FILE, so a multi-radio machine's
     *  front door and its radios all show the same one — they are separate processes. */
    void setNoticePath(const std::string& path);
    /** The notice to show right now, or "". */
    static std::string noticeText();
    /** Post one. minutes <= 0 = until it is cleared; empty text clears it. */
    static bool setNotice(const std::string& text, int minutes, std::string& err);
    /** Push the current notice to every connected listener. */
    void broadcastNotice();

    /** ★★ Where the connection log is kept. It used to be memory-only, which meant every update
     *  wiped the history — and an update is the most common reason this server restarts. Empty
     *  path = memory only (every phone). */
    void setConnLogPath(const std::string& path);
    /** ★★★ ONE LISTENER, ONE RADIO — across the whole machine, not per process. Occupancy is
     *  enforced per radio and every radio is its own process, so nothing had a view across them:
     *  one address held two of the three single-user radios for twenty minutes and each process
     *  was individually right to admit it (Stuart, 2026-08-17). `dir` is the shared runtime
     *  directory the handover sockets already live in; `serial` and `label` identify this radio
     *  in the registry, so a refusal can name the radio the visitor is ALREADY on. */
    /** The aerial bolted to THIS radio, and the machine's standing landing-screen message.
     *  ★ The URL is scheme-checked here and stored empty if it fails, so nothing downstream has to
     *    wonder whether it was. See vsconfig::safeLinkUrl. */
    /** Is the session limit a GUARANTEE (soft) rather than a deadline? See sessionLimitSoft. */
    void setSessionLimitSoft(bool soft);
    /** ★★ "Ask before tuning" on a shared dial — see RadioConfig::askBeforeTuning and vibe_tune_etiquette.h. */
    void setAskBeforeTuning(bool on);
    /** ONE RADIO PER ADDRESS — see ServerConfig::oneRadioPerIp. Default true; the owner may allow
     *  several, which is reasonable privately and unwise on a public server. */
    void setOneRadioPerIp(bool on);
    /** How many of this machine's radios one address may hold at once. 1 = the old rule (default),
     *  0 = no limit, 2 = the A/B case. setOneRadioPerIp() is now a wrapper for 1/0. */
    void setMaxRadiosPerIp(int cap);
    /** Minutes of asking for nothing before a listener is prompted, then released. 0 = off. */
    void setIdleKickMinutes(int minutes);
    /** DAB whole-multiplex label scan: -1 = build default (off on 32-bit ARM), 0 off, 1 on. */
    void setDabScanLabels(int mode);
    /** ★★ V12 DAB own station per listener (docs/v12/DAB-OWN-STATION.md): -1 = the benchmark's rule (N >= the user limit),
     *  0 off, 1 on. */
    void setDabOwnStation(int mode);
    /** True when somebody is listening but is past their guarantee, so an arriving listener may
     *  take the radio. ★ For the PUBLIC card only — the admin views report the truth. */
    bool claimableNow() const;
    /** Which aerial picture this radio shows — a key, see RadioConfig::antennaIcon. */
    void setAntennaIcon(const std::string& key);
    /** ★ The aerial's ranges and filters, as the owner's text — see RadioConfig::antennaRanges.
     *  Published on /vibeserver.json for the clients to parse; empty = omitted. */
    void setAntennaBands(const std::string& ranges, const std::string& filters);
    /** ★ V12 the owner's names for the radio's own antenna PORTS — RadioConfig::antennaNames, a JSON object keyed by the
     *  port names hwinfo `antennas` lists. Published in hwinfo as `antennaNames` (vibe_port_names.h); "" = none. */
    void setAntennaPortNames(const std::string& json);
    /** ★ b101 RadioConfig::antennaPorts — each port's coverage + preference + "Switch aerial automatically by band"
     *  (vibe_antenna_ports.h). Live; published in hwinfo as `antennaPorts`; drives the auto switch for the radio's sockets. */
    void setAntennaPorts(const std::string& json);
    void setLandingInfo(const std::string& antenna, const std::string& message,
                        const std::string& linkUrl, const std::string& linkLabel);
    /** ★★★ "Other servers I host" — ServerConfig::otherServers' text (vibe_other_servers.h). Live; published in
     *  vibeserver.json as `otherServers`; "" = none, and no field. */
    static void setOtherServers(const std::string& listText);
    void setOccupancyRegistry(const std::string& dir, const std::string& serial,
                              const std::string& label);
    /** Refresh this radio's registry entry. Called from the daemon's 1 Hz loop — a heartbeat, so a
     *  radio that dies cannot hold a slot for ever. */
    void refreshOccupancy();
    /** Append anything that closed since the last call. Driven from the daemon's 1 Hz loop so
     *  file I/O never lands on a connection thread — see ConnLog::saveIfDue. */
    void saveConnLogIfDue();

    /** ★★ Minutes of no interaction after which an admin session's CONTROLS re-lock — the
     *  session, its audio and any running decode continue. 0 = never. Default 30.
     *  The case this defends against is an unattended tab left logged in as admin, not a stolen
     *  password (Stuart, 2026-08-06). */
    static void setAdminIdleMinutes(int minutes);

    /** ★★★ HOW MANY DECODERS THE BOX RUNS AT ONCE (RTTY/NAVTEX/WEFAX/SSTV/time, and FT8+FT4 as
     *  one) — across EVERY radio on the machine. 0 = the default for this hardware
     *  (decoderDefaultMax); the benchmark recommends a measured figure. The next decoder past it is
     *  refused with a message the listener sees. See vibe_decoder_host.h. */
    static void setDecoderMax(int max);
    /** ★ V12 the RTTY skimmer's search workers (vibeserver.json "rttySkimWorkers"); 0 = the default for this box. */
    static void setRttySkimWorkers(int n);
    static int  rttySkimWorkers();   ///< what a new skimmer gets: the owner's figure, else the default
    /** ★★★ b97-cpu-budget THE OWNER'S BACKGROUND PRIORITY LIST (vibeserver.json "bgPriority", vibe_bg_budget.h): row ids top
     *  first, comma-separated ("" = the default order). Set at start from the config; the front door's live copy in the
     *  decoder-slot dir (bg-priority, written when the owner reorders) wins while it exists. setBgPriority also writes that
     *  copy when `live` (the front door). */
    static void setBgPriority(const std::string& order, bool live = false);
    static std::string bgPriority();
    /** ★ b97 this radio process's serial — the list's item keys ("<serial>:<decoder>@<kHz>"). "" on a front door. */
    static void setBudgetSerial(const std::string& serial);
    static std::string budgetSerial();
    /** ★ The Setup page's card: the order, each row's label and its live state across the box (the ledger), the power words. */
    static std::string bgPriorityJson();
    /** ★★ V12 beta90 PSK REPORTER (vibe_spot_report.h, docs/v12/PSK-REPORTER.md): the owner's switch (OFF by default),
     *  the receiver's callsign (required — nothing is sent without one), the server's grid, the antenna text, and the
     *  second switch "Also send WSPR spots to WSPRnet". Live; starts the reporter's thread on first use. */
    static void setSpotReporting(bool on, const std::string& callsign, const std::string& grid, const std::string& antenna, bool wsprnet,
                                 const std::string& wsprCall = std::string(),   // ★ WSPRnet's own callsign ("" = the PSK Reporter name if a callsign)
                                 bool stats = false);   // ★★ 12-10 also fetch PSK Reporter's own 24 h totals hourly (pskrStatsOn)
    /** ★ Where this process writes its status line for the setup page (the runtime dir the radio processes share). */
    static void setSpotReportStatusDir(const std::string& dir);
    /** ★ The HTTPS GET the ranking uses (the daemon: curl; Android: VibeHttp). Unset = no ranking. */
    static void setSpotReportFetcher(std::function<std::string(const std::string& url)> fn);
    /** ★★ 12-10 The STREAMING GET for PSK Reporter's own 24 h totals (~1.6 MB a time, read through a small window — the
     *  daemon: curl; Android: VibeHttp.getCapped). The sink takes each chunk and returns false to stop. Unset = no totals. */
    static void setSpotReportStatsFetcher(std::function<bool(const std::string& url, const std::function<bool(const char*, size_t)>& sink, std::string& err)> fn);
    /** ★★ 12-10 The server's data dir, where the ranking's history and the sent-by-band counts persist (the gallery's PSK
     *  REPORTER tab) — pskr-rank-history.txt and pskr-sent-24h.txt, shared by every radio process. */
    static void setSpotReportDataDir(const std::string& dir);
    /** ★★ 12-10 where the radio processes' PSK Reporter status lines are (handoffDir) — the front door joins their bands. */
    static void setSpotReportPeerDir(const std::string& dir);
    /** ★★ V12 beta90 DMR ID → CALLSIGN (vibe_dmr_id.h, docs/v12/DMR-ID.md): the owner's switch (OFF by default) and the
     *  HTTPS GET it looks a new ID up with (unset = no lookups). */
    static void setDmrIdLookup(bool on, std::function<std::string(const std::string& url)> fetch);
    static int  decoderDefaultMax();
    /** ★★ V12 BACKGROUND DECODING (vibe_bgdecode.h): this radio's profiles, as RadioConfig::bgDecode stores them. Live.
     *  @return false (and `err`) when the JSON does not parse — the old settings stay. */
    static bool setBackgroundDecoding(const std::string& json, std::string& err);
    /** ★★★ V12 THE IDLE DX SCANNER (vibe_dxscan.h): this radio's settings, as RadioConfig::dxScan stores them. Live.
     *  @return false (and `err`) when the JSON does not parse — the old settings stay. */
    static bool setDxScan(const std::string& json, std::string& err);
    /** ★★ V12 beta96 SHARE ADS-B WITH FLIGHT TRACKERS (vibe_beast.h): this radio's settings, as RadioConfig::adsbFeed
     *  stores them — the local Beast server and the push feeds. Live. false (and `err`) when it does not parse. */
    static bool setAdsbFeed(const std::string& json, std::string& err);
    /** …and their status ({"on","adsb","serve":{…},"feeds":[…],"line"}) — the admin page, the Setup card, the app. */
    static std::string adsbFeedStatusJson();
    /** ★★ V12 beta96 SERVER-LEVEL AIRCRAFT FEEDS (vibe_feeds.h, docs/v12/ADSB-FEED.md — "feeds are NOT radios"): the
     *  machine's sources (ServerConfig::aircraftFeeds) feeding the shared aircraft table. Called ONLY in the process that
     *  owns them: the front door (`ingest` true: the radios' own ADS-B comes in over loopback for the server-level
     *  flight-tracker hub), a Simple server's one process, or the Android server. Live; false (and `err`) when the list
     *  does not parse — the running sources are kept. */
    static bool setAircraftFeeds(const std::string& json, std::string& err, bool ingest);
    /** ★★ beta96 A RADIO PROCESS BEHIND THE FRONT DOOR: its own ADS-B goes to the door's loopback ingest (the port the door
     *  writes in `dir`), so the server-level destinations and Beast output get every radio's decodes. Re-read every 10 s. */
    static void setAdsbIngest(const std::string& dir);
    /** The feeds' status for the owner (with addresses) — this process's, or the owner's status file. */
    static std::string aircraftFeedsStatusJson();
    /** ★★ beta96 follow-up TEST / FIND A FEED BEFORE SAVING (vibe_feed_test.h, docs/v12/FEED-TEST.md). `body` =
     *  {"src":{fmt,dir,host,port,label,name}} → the test's JSON, or {"find":"host[:port]"} → what is there (auto-detect).
     *  Bounded (~5 s), one at a time per process, on its own thread; never disturbs a running feed. Blocks the caller:
     *  call it from a connection thread or a worker, never audio/DSP. A stop cancels it. */
    static std::string feedTestJson(const std::string& body);
    /** ★★ V12 beta96 THE STANDALONE AIR & SEA MAP's limits (vibe_airsea_viewers.h): at most `maxViewers` open at once
     *  (0 = no limit), each address for at most `minutes` (0 = no limit). Live; every process may call it (only the one
     *  serving /vibeserver/airsea/join counts). */
    static void setAirSeaViewers(int maxViewers, int minutes);
    /** …and the viewers now, for the admin page and the Setup card ({"now","max","minutes","viewers":[…],"today":[…]}). */
    static std::string airSeaViewersJson();
    /** ★★ b101 LIVE NOW (vibe_gallery_live.h): the owner's "Live gallery viewers" — how many may watch an item being received,
     *  across the whole server (0 = no limit; default 10). Live; every process calls it (each counts the box's viewers). */
    static void setGalleryLiveViewers(int maxViewers);
    /** ★★★ b101 (audit 12-05) THE OWNER'S HEAT RULE for a server with no main.cpp (Android / Lite): Setup › CPU "Reduce
     *  Decoder Load when system gets warm" — vibethermal::ruleOn / ruleAtC, exactly what main.cpp's applyHeatRule writes.
     *  Live: the next health tick reads it. Default OFF, 90 °C. */
    static void setHeatRule(bool on, int atC);
    /** What the heat rule reads on THIS device: "sensor" (a CPU °C the owner's number is judged against), "status"
     *  (Android's own thermal status — the number is not used), or "none" (it can never trigger here). */
    static std::string heatSource();
    /** ★★★ b101-setup-parity (Stuart 12-05: "full feature parity regardless if on the phone tv or web") DECODE EVERYTHING IN
     *  RANGE's plan for the phone's OWN screen, which is drawn while the server is stopped (so GET /vibeserver/bgplan has
     *  nobody to answer it): the same vibe::bg::everything::planFromQuery the endpoint runs, tables in, JSON out — no radio.
     *  lat/lon = the owner's place (the region's 2 m APRS channel); NaN = the server's own place as last set. `skip` = the
     *  owner's unticked keys, comma-separated. The answer is the endpoint's body, word for word. */
    static std::string bgPlanJson(double centreHz, double rateHz, const std::string& skip, double lat, double lon);
    /** ★★ …and the OTHER radio processes' live rows (a front door, or a radio behind one — the gallery is the machine's):
     *  JSON objects joined by commas, each already carrying its "via" (/r/<id>). Set by main.cpp; unset = none. */
    using GalleryLivePeersFn = std::function<std::string()>;
    static void setGalleryLivePeersFn(GalleryLivePeersFn fn);
    /** ★★★ …and where this radio's DX log lives (one file per radio; written every ~5 min when changed, and at shutdown). */
    static void setDxLogFile(const std::string& path);
    /** ★★ V12 what a background-decoding editor may offer here — the engine's own decoder table (ids, labels,
     *  demodulators, tones), the ISM band ids, the Band list and the decoder slots — for the Android server screen. */
    static std::string backgroundCapsJson();
    /** ★★ V12 the Setup page's save rule for background decoding ("" = good, else the engine's sentence). */
    static std::string validateBackgroundDecoding(const std::string& json, double rate, int slotCap, double lockCentre,
                                                  bool ismOk, bool ndbOk, bool aisOk);
    /** ★★ THE GALLERY (vibe_gallery.h): its directory (shared by every radio on the machine), the owner's size in MB
     *  (0 = keep nothing), whether listeners may read it, and whether a listener's own decodes are kept. */
    static void setGallery(const std::string& dir, double limitMb, bool publicRead, bool saveLive);
    /** ★★ V12 beta94 THE COMMUNITY MAP (vibe_community.h): the owner's "Share to the VibeSDR community map" switch — default
     *  OFF. On: GET /vibeserver/community.json answers, and vibeserver.json says "communityMap":true (the directory lists it). */
    static void setCommunityMap(bool on);
    /** ★★ V12 beta98 maps + gallery on the landing screen / the directory (vibe_landing_viewers.h): "off" | "maps" |
     *  "maps+gallery", and "landing" | "landing+directory". MACHINE-level; unknown words = the defaults. */
    static void setLandingLinks(const std::string& what, const std::string& where);
    /** `,"landingMaps":…,"landingGallery":…,"dirMaps":…,"dirGallery":…` — the resolved flags (the door's /vibeserver/radios). */
    static std::string landingLinksJson();
    /** ★★ …and the modes the owner leaves out of it (comma-separated layer words: adsb acars vdl2 hfdl ndb vor ais dsc navtex
     *  sondes aprs mesh). "" = every mode the server runs. */
    static void setCommunityModesOff(const std::string& csv);
    /** ★★ V12 2026-11-16 THE SHARED AIRCRAFT TABLE (vibe_aircraft_share.h): the directory every radio process on the box
     *  shares for it — the runtime directory (a tmpfs on a Linux server), never the SD card. Unset: in this process only. */
    static void setAircraftShareDir(const std::string& dir);
    static void setGalleryRadioLabel(const std::string& label);
    /** ★★★ The machine's radio serials: never written into a gallery item, and stripped from any already stored. */
    static void setGalleryRedact(const std::vector<std::string>& serials);
    /** ★ The directory every radio process on the box shares for the decoder slots (flock files).
     *  Empty = count in this process only (Android, the Mac app's single engine). Set at startup. */
    static void setDecoderSlotDir(const std::string& dir);

    /** ★★ Is this receiver shared with strangers? Drives WHICH admin panels the page draws —
     *  listeners, blocking and connection history are about managing people you do not know, and
     *  are noise on a household receiver.
     *  ★★★ IT GATES THE DISPLAY ONLY. The log is still kept and bans are still enforced, so
     *  turning it on later arrives with history already there rather than starting from zero.
     *  ★ Held HERE rather than read by each client, so a browser and the app cannot disagree
     *    about what this server is. */
    static void setPublicSharing(bool on);

    /** Scheduled updates, for DISPLAY on the admin page. The daemon owns the firing — this is a
     *  readout so the page shows what is set rather than what it last sent. hour -1 = off. */
    static void setUpdateSchedule(int srvHour, int srvDay, int allHour, int allDay);

    /** Is this address on the ban list right now? Expired entries are pruned as they are found.
     *  Called on the connection path, so it is cheap when the list is empty (the normal case). */
    static bool isBanned(const std::string& ip, std::string* reason = nullptr);

    /** Connection log bookkeeping. `reason` is the field that makes the log worth keeping —
     *  "closed" | "kicked" | "banned" | "busy" | "timeout" | "queue-full". */
    static void noteConnectionOpened(const std::string& ip, const std::string& session,
                                     const std::string& agent, const std::string& cc = "");
    /** ★ The trailing four are the VISIT VERDICT — how many places they settled on, how many had a
     *  real signal, the best SNR of the visit, and (only when they parked on ONE) where. stops = -1
     *  means "not measured", which is NOT 0 = "they stayed and found nothing"; the paths that end a
     *  session for a reason (timeout, idle, banned) pass nothing and say so honestly. */
    static void noteConnectionClosed(const std::string& ip, const std::string& session,
                                     const char* reason, uint64_t bytes = 0, uint64_t drops = 0,
                                     int stops = -1, int heard = 0, float bestSnr = 0,
                                     double parkedHz = 0,
                                     /** ★ Audio bytes the session was sent; -1 = not known. */
                                     long long audioBytes = -1);

    /** One consistent snapshot of the whole machine: load, temperature, memory, uptime, the
     *  radio, listeners, uplink rate, and the ban list. One request rather than five, so the
     *  page's panels cannot disagree about what a moment looked like. */
    std::string adminStatusJson();
    /** ★★ TEF Setup on a RUNNING TEF (it holds the port and the input): tune it / measure its own live audio. False = no TEF. */
    bool tefTuneNow(long khz, std::string& json);
    /** ★★ 12-08 the TEF's band snapshot for dxlog.json ("" = not a TEF, or nothing read yet). */
    std::string tefBandJson();
    bool tefInputNow(const std::string& spec, const std::string& input, std::string& json);
    bool tefTapJson(double secs, bool wav, std::string& json);
    /** ★★ 12-10 a RUNNING TEF's line-in level (tef_level.h): Setup's view (card, protection, notes, the auto setup's progress
     *  and result), the AUTO SETUP's start / cancel ("" = started, else why not), the protection's switch. False / "{}" when
     *  this process runs no TEF (the front door answers {"running":false} so the page knows to save first). */
    bool tefLevelJson(std::string& json);
    std::string tefAutoLevel(bool start, const std::string& ranges = "");   ///< ranges: kFmRanges ids, comma-separated ("" = the main band)
    bool tefGuardOn(bool on);
    /** ★★ 12-10 Setup's step 2: ONE card's live level — this TEF's own input from its tap, any other card opened for 0.3 s
     *  (false = not this radio's card: the caller opens it). */
    bool tefCardLevel(const std::string& spec, std::string& json);
    /** The live listeners: address, session, frequency, mode, codec, drops, and who holds the
     *  slot. */
    std::string adminSessionsJson();
    /** Close a listener's sockets, telling them why. Empty `session` matches on address.
     *  @return how many sessions were closed. */
    /** `minutes` = how long the session and its browser are refused afterwards (clamped 1–1440).
     *  `banned` = this is a BLOCK: tell them `banned`, and no cool-off (the ban list refuses them). */
    int adminKick(const std::string& session, const std::string& ip, int minutes = 30, bool banned = false);
    /** Kick everyone a ban rule matches — a ban that leaves the banned person connected is not
     *  a ban, it is a note about future connections. */
    int adminKickMatching(const std::string& cidr);

    /** ★★★ THE FOUR BUTTONS THAT EXIST INSTEAD OF A TERMINAL: reboot, restart, update-check,
     *  update (plus shutdown). A FIXED list, deliberately — the need is bounded, so the
     *  mechanism should be too. Performed by the DAEMON via the handler below; unregistered on a
     *  phone, where the honest answer is "not supported on this server". */
    bool adminAction(const std::string& action, std::string& err);
    using AdminActionFn = std::function<bool(const std::string& action, std::string& err)>;
    static void setAdminActionHandler(AdminActionFn fn);

    /** ★★★ WHICH maintenance actions this platform actually offers, comma-separated. The admin
     *  page draws only these — a button for something the server cannot do is the "drawn,
     *  enabled and inert" failure this project keeps re-learning, and here it would be worse
     *  than inert:
     *    • macOS: a reboot stops at the FileVault login and needs someone PHYSICALLY THERE to
     *      continue, so a remote reboot takes the receiver off the air until somebody walks to it.
     *    • Android: after a reboot the USB radio is not re-detected until it is unplugged and
     *      plugged back in — again, a person, in the room.
     *    • Neither updates through apt at all; they update through their app store.
     *  ★ Empty (the default) = no maintenance section at all, which is right for a phone.
     *  ★★ Advertised by the SERVER rather than sniffed by the client, so there is no per-platform
     *     branching in the page — it draws what it is told, and a new platform needs no JS. */
    static void setMaintenanceActions(const std::string& csv);

    /** ★★ WHAT THE LAST MAINTENANCE ACTION IS PRINTING, so the admin page can show it instead of
     *  a button that goes quiet for two minutes. Returns the captured output; `running` is false
     *  once the action has finished (successfully or not).
     *  ★ Supplied by the DAEMON because only it knows where the helper writes, and because this
     *    file does not exist on a phone. */
    using AdminLogFn = std::function<void(std::string& text, bool& running, int& exitCode)>;
    static void setAdminLogHandler(AdminLogFn fn);
    /** ★★★ DOWNLOAD DIAGNOSTICS (2026-10-20): the daemon hands back the file the root helper built (maintenance action
     *  `diagnostics`), already scrubbed, and its download name. False + err = nothing to hand over (not built yet). */
    using AdminDiagFn = std::function<bool(std::string& body, std::string& fileName, std::string& err)>;
    static void setAdminDiagnosticsHandler(AdminDiagFn fn);
    /** ★★ RECEIVE BETA UPDATES (2026-10-22): a JSON object for the admin status — {"beta":bool,"installed","offer",
     *  "version","checked"} — read by the DAEMON from the system (the beta apt source exists or not; the offer the root
     *  helper wrote), never remembered. "" = say nothing. Only the Linux daemon installs one. */
    using UpdateOfferFn = std::function<std::string()>;
    static void setUpdateOfferHandler(UpdateOfferFn fn);

    /** ★★ IP -> ISO-3166 country, for the flags beside listeners and the top-countries tally.
     *  Registered by the DAEMON, which owns the dataset (see vibeserver/geoip.cpp for why it is
     *  the RIRs' own published statistics and NOT a geolocation API — nobody's address is sent
     *  anywhere at runtime). Unregistered on a phone, and on a server that has not downloaded
     *  the data yet; both cases return empty, which the client must render as NO FLAG rather
     *  than as a guess. */
    using GeoIpFn = std::function<std::string(const std::string& ip)>;
    static void setGeoIpHandler(GeoIpFn fn);

    /** ★★ IP -> ASN and the network's name, for the listener list and for ASN BANS. Registered by
     *  the daemon (vibeserver/asndb.cpp — iptoasn.com's public-domain BGP table, downloaded once
     *  and queried locally, so again nothing is asked about a visitor at runtime).
     *  ★ Unregistered = ASN bans are inert rather than fatal. A server with no data must let
     *    people in, not refuse everyone it cannot identify. */
    using AsnFn = std::function<bool(const std::string& ip, uint32_t& asn, std::string& name)>;
    static void setAsnHandler(AsnFn fn);
    /** Serve the browser client at GET /. Off = app-only (a browser gets 403). */
    static void setVibeServerWebEnabled(bool on);
    /** ★★★ beta96 VibeServer Simple: refuse every client not on the home network (the RTL-TCP door's isPrivateIp rule). */
    static void setVibeServerLanOnly(bool on);
    /** Pin the capture rate (Hz). 0 = client-controlled. */
    static void setVibeServerLockedRate(double rate);
    /** ★★★ PIN THE HARDWARE CENTRE (Hz). 0 = follows the VFO, as it always has.
     *
     *  The radio has ONE centre frequency, so on a SHARED receiver whoever tunes past the edge
     *  of the captured band moves it FOR EVERYBODY — the band slides under every other listener
     *  mid-sentence. Locking it makes the captured window the fixed thing and lets listeners
     *  tune freely INSIDE it, which at 8 MSPS is a genuinely useful window (2.5-10.5 MHz covers
     *  80m through 30m). Tuning past the edge is then clamped rather than obeyed.
     *
     *  ★ It is also the PRECONDITION for the shared-channel (fast convolution) DSP method: every
     *  channel is a slice of one FFT of one captured band, which only means anything while that
     *  band stays put. --channels shared therefore requires this. */
    static void setVibeServerLockedCentre(double hz);
    /** Channel extraction method — see ZoomSpectrum. Set once at startup, never live. */
    static void setVibeServerSharedChannels(bool shared);
    /** Zoom spectrum on/off. It SUPPRESSES the wide path while active, so a fault in it takes
     *  the waterfall with it — hence a switch that restores the previous behaviour outright. */
    static void setVibeServerZoomSpectrum(bool on);
    /** ★ b101 a shared dial's per-listener extras (the older apps' master NR stream, the NB twin) — vibeserver_config.h. */
    static void setVibeServerSharedExtras(bool on);
    /** ★★ RSP front-end notches, declared by the OPERATOR and applied by the server at open.
     *  Never defaulted on: the RF notch covers broadcast FM, so assuming it would silently gut
     *  an FM receiver. A listener cannot set these on a locked receiver, so the server must. */
    /** ★★ Seconds to wait after the LAST listener leaves before idle-parking the radio.
     *  Default 300. Protects the hardware from park/wake churn (the RSP re-enumeration stall,
     *  the libusb crash on resume, RDS dying on resume) and guarantees the AGC settle finishes.
     *  0 parks immediately, i.e. the old behaviour. */
    static void setVibeServerIdleGrace(double sec);
    /** ★ TESTS ONLY: how many seconds one minute of an Icom's "How long after the last user leaves" lasts (default 60). */
    static void setVibeServerIcomOffDelayScale(double secPerMin);
    static void setVibeServerRfNotch(bool on);
    /** ★ Auto notch: the RSP's front-end filters follow the dial (see vsAutoNotchFor). */
    static void setVibeServerAutoNotch(bool on);
    /** ★ DAB lowers the IF AGC target for OFDM peak headroom; this is the owner's say in it. */
    static void setVibeServerDabAgc(bool on, int targetDbfs);
    /** ★ The RF half of the gain loop — see vsSdrplayRfAgcTick. */
    static void setVibeServerRfAgc(bool on);
    static void setVibeServerRspDabDecim(bool on);   // ★ see SdrplaySource::setDabDecimation
    /** ★ VibeAGC for SDRplay: 0 automatic (on with OpenRSP only), 1 always, 2 never — vibe_rsp_vibeagc.h. */
    static void setVibeServerRspVibeAgc(int choice);
    /** ★ Gain POSITION the RF AGC begins from; -1 = the middle. */
    static void setVibeServerRfAgcStart(int pos);
    /** ★ Listeners may not move the AGC target — it decides how hard everyone's front end runs. */
    static void setVibeServerAgcSetLock(bool locked);
    /** ★ Whether LISTENERS may toggle the notches at all. */
    static void setVibeServerUserNotch(bool allowed);
    /** ★★★ WHERE LISTENERS MAY TUNE. Two owner-written lists (see vibe_bands.h) collapsed against
     *  the hardware's own coverage into ONE permitted set. Published to clients so the dial can
     *  bounce and jump exactly as it does at the Airspy's tuning hole, and enforced HERE as well:
     *  a permitted set that lives only in the browser is decoration, since anyone can send a raw
     *  tune. Same split as the locked window. */
    static void setVibeServerTuneLimits(const std::string& allowCsv, const std::string& blockCsv);
    /** ★ True when THIS radio is the one drawing the landing page's spectrogram and measuring the
     *  band conditions. It must keep capturing with nobody listening — that is the entire point of
     *  a 24-hour picture — so it is exempt from the idle PAUSE. It is not exempt from RELEASE,
     *  because letting the device go already means giving those up. */
    static void setProvidesSpectrogram(bool on);
    /** ★★★ THE NEXT stop() IS THE PROCESS GOING AWAY (the standalone server's exit and self-restart).
     *  A dongle is then NOT rtlsdr_close()d — see the note in stopLocked() (2026-10-05). */
    static void noteProcessExiting();
    /** ★ The step stop() is on right now, or nullptr when it is not stopping (or has finished). For a
     *  shutdown watchdog to report WHERE a stop wedged — see g_vsStopStage. */
    static const char* stopStage();
    /** ITU region (1/2/3) for the named band presets — derived from where the owner says the
     *  receiver is. See vibe_bands.h: the allocations genuinely differ between regions. */
    /** ★ V12 `known` = from a position the owner gave (coordinates or locator). Only a known region sets the region
     *  defaults of the decoder switches (vibe_decoder_reach.h); an unknown one keeps Region 1's band plan and switches
     *  nothing off. */
    static void setBandRegion(int region, bool known = true);
    /** ★ V12 `{"region":N,"regionDefaults":[{"id","why"}]}` — the region defaults that are OFF here (vibe_decoder_reach.h),
     *  for the app's own server screen; `{}` when the region is unknown. The same words vibeserver.json carries. */
    static std::string regionDefaultsJson();
    /** ★★★ SAVE A LIVE SETTING THE ADMIN JUST CHANGED, without restarting.
     *  Distinct from the config SET handler on purpose: that one is the setup page pressing Save,
     *  and it restarts to apply — correct there, absurd for someone nudging the RF gain while
     *  listening. `patch` is a JSON fragment merged over the running config and written out.
     *  ★ Registered only by the daemon. On a phone there is no /etc and nothing to persist to, so
     *    it stays unset and every call is a no-op. */
    /** Fetch/report the EiBi schedule. @param refresh download now. Returns entry count; sets
     *  `err` on failure and `updated` to the cache date. Registered by the DAEMON only — a phone
     *  has no /var/lib and no business downloading a shortwave schedule. */
    /** Space weather + our predicted verdicts, as a JSON object body. The DAEMON supplies it (it
     *  owns the network); on a phone nothing registers one and the endpoint says so. */
    using SolarFn = std::function<std::string()>;
    static void setSolarHandler(SolarFn fn);

    /** ★★ EVERY RADIO ON THIS MACHINE, for the landing page — served by whichever process owns the
     *  main port. It answers for its siblings, which it can do because they all read one config
     *  file. The shim knows nothing of the schema; the daemon supplies the JSON. */
    /** ★★★ WHICH RADIOS DOES THIS PIN OPEN? Answered by the FRONT DOOR, because it is the only
     *  process holding every radio's configuration — each radio runs as its own process and knows
     *  only its own PIN. Given a nonce and HMAC(pin, nonce) it returns the ids the proof opens:
     *  every radio for the machine's master PIN, one radio for that radio's own.
     *  ★★ THE POINT IS THAT THE DIRECTORY CAN ASK. A listener's browser then unlocks through the
     *     directory and only ever touches the receiver once the PIN is right — so a locked server
     *     collects no failed connections, which is the whole reason Stuart wanted it there
     *     (2026-09-23, after the Kiwi probe noise). */
    using UnlockFn = std::function<std::string(const std::string& nonce, const std::string& token,
                                               bool isAdmin)>;
    static void setUnlockHandler(UnlockFn fn);
    /** ★ HMAC(secret, nonce) == token, against the same single-use-within-TTL nonce table the PIN
     *  path uses. Exposed so the front door can test one proof against several PINs. */
    static bool verifyPinProof(const std::string& secret, const std::string& nonce,
                               const std::string& token);
    using RadiosFn = std::function<std::string()>;
    static void setRadiosHandler(RadiosFn fn);
    /** The declared protocol of the /vibeserver/radios request currently being answered (0 = legacy). */
    static int radiosRequestProto();
    /** This server's protocol number and the lowest it accepts (docs/PROTOCOL.md). */
    static int protoNumber();
    /** ★ The host's battery (Android pushes it from BatteryManager; Linux/macOS read their own). */
    static void setBattery(int levelPct, bool charging);
    /** Owner policy: suspend at `pauseAt` % (0 = never), resume once back above `resumeAt` %. */
    static void setBatteryPolicy(int pauseAt, int resumeAt);
    /** Poll + policy, once every couple of seconds from the hotplug thread. */
    void batteryTick();
    bool batteryPaused() const;
    static int minProtoNumber();

    /** ★★ ONE FORWARDED PORT. Given a request path, return the unix socket of the process that
     *  should answer it, or "" to answer here. The whole connection is then handed over
     *  (SCM_RIGHTS), so nothing is proxied and this process is not in the data path.
     *  ★ The shim knows nothing about radios or serials; the daemon owns that mapping. */
    /** `path` is the request path; `head` the first ~1 KB of the request (headers included). */
    using HandoffFn = std::function<std::string(const std::string& path, const std::string& head)>;
    static void setHandoffRouter(HandoffFn fn);
    /** ★★★ WHAT THE FRONT DOOR KNOWS ABOUT A RADIO WHOSE PROCESS IS NOT ANSWERING. Given a `/r/<id>/…`
     *  path the hand-off could not deliver, return that radio's /vibeserver.json as the door can
     *  honestly state it — today only "another program on this machine has it" — or "" for nothing
     *  known (the caller then answers 503, as before). Without it a radio that never starts because
     *  OpenWebRX holds it was a 503 to every reader, and the directory page fell back to the
     *  MACHINE's figures: 0 listeners, so "FREE", for 17 hours on the Lenovo (2026-10-18). */
    using RadioDownFn = std::function<std::string(const std::string& path)>;
    static void setRadioDownAnswer(RadioDownFn fn);

    /** Our own "/r/<serial>" prefix, stripped from arriving requests so every route below
     *  keeps matching bare paths. "" (the default) means no prefix, i.e. a single-radio server. */
    static void setPathPrefix(const std::string& prefix, const std::string& alt = "");

    /** ★★ Run a server that owns NO radio: the front door. It lists the radios, serves setup and
     *  admin, and hands connections on. It stays up when every radio has failed, which is exactly
     *  when an admin needs to get in. Returns the port, or -1 with `err`. */
    static int startFrontDoor(int port, std::string& err);

    /** Accept connections handed to us by the process holding the public port. */
    static bool listenForHandoff(const std::string& socketPath, std::string& err);
    /** ★ `note`: a plain sentence for the owner when the cache is not this season's file yet
     *  ("EiBi hasn't published the B26 (winter) schedule yet — using A26 until it appears"). */
    using EibiFn = std::function<int(bool refresh, std::string& err, std::string& updated,
                                     std::string& note)>;
    static void setEibiHandler(EibiFn fn);
    /** ★★★ THE BROADCASTER'S OWN STATION LOGO, from RadioDNS (radiodns.org) — looked up by PI
     *  code, ECC and frequency rather than by NAME. The name is what RDS is worst at: eight
     *  characters, so "BBC Radio 2" arrives as "BBC R2" and no database matches it.
     *  ★★ THE DAEMON DOES IT, not the client: a browser cannot make a DNS SRV query, and the
     *     broadcaster's SPI host sends no CORS headers. Doing it here also fixes it once for every
     *     client — browser, phone and watch — instead of three implementations.
     *  ★ Empty on a phone, where no handler is registered; the caller falls back to the name
     *    search, which is what already works for stations outside RadioDNS. */
    using StationLogoFn = std::function<std::string(const std::string& piHex,
                                                    const std::string& ecc, double freqHz)>;
    static void setStationLogoHandler(StationLogoFn fn);
    /** ★★★ THE BROADCASTER'S OWN NAME FOR THIS STATION, from the same RadioDNS document the logo
     *  comes from — SI.xml carries <mediumName>/<shortName> in the service block (2026-09-22).
     *  It was already being fetched and THROWN AWAY (vsradiodns::logoFor's `nameOut`).
     *  ★★ WHY THE BOOKMARK LEARNER NEEDS IT: the PS is the only other source of a name, and a
     *     station that MARQUEES its PS can never settle one — Kiko's 94.5 rotates "UMUARAMA" and
     *     "MASSA" while its RadioText is "RADIO MASSA" and the RadioDNS logo resolves perfectly.
     *     The identity (PI) is certain; only the label is missing, and this supplies it.
     *  ★ BLOCKING and slow (DNS + HTTPS), so callers run it off the audio path. Empty on a phone,
     *    where no handler is registered. */
    using StationNameFn = std::function<std::string(const std::string& piHex,
                                                    const std::string& ecc, double freqHz)>;
    static void setStationNameHandler(StationNameFn fn);
    /** ★★ 12-08 RADIOVIS — the broadcaster's PROGRAMME IMAGE + NOW text for the station the TEF is on (vibeserver/radiovis.h).
     *  The shim says WHICH station (PI, ECC as hex or "", Hz) whenever it changes, or an empty PI when nobody is on one (no
     *  listener, AM, no RDS); the daemon's watcher answers later through pushProgInfo with the same `gen`. A hook, so the
     *  shim never links the daemon's STOMP client. Must return at once (the RDS path calls it). Unset (a phone) = nothing. */
    using ProgInfoWatchFn = std::function<void(uint64_t gen, const std::string& piHex, const std::string& ecc, double freqHz)>;
    static void setProgInfoWatcher(ProgInfoWatchFn fn);
    /** The answer: an image URL and a text (either may be empty), for the station `gen` named. A stale `gen` is dropped.
     *  Only stores it — the TEF's RDS tick puts it in `tefRds` (the page's Advanced RDS box), so no socket lock is taken here. */
    static void pushProgInfo(uint64_t gen, const std::string& img, const std::string& text, const std::string& src);
    /** ★ The DAB form: by ECC, EId, SId and SCIdS (RadioDNS TS 103 270) — see setStationLogoHandler. */
    using DabLogoFn = std::function<std::string(const std::string& ecc, const std::string& eidHex,
                                                const std::string& sidHex, int scids)>;
    static void setDabLogoHandler(DabLogoFn fn);
    /** ★ Fetch a logo file's BYTES so the server can keep it (see g_dabLogoDir). Only a host
     *  whose transport is binary-safe sets this; without it the URL is handed out as before. */
    using LogoBytesFn = std::function<std::string(const std::string& url)>;
    static void setLogoBytesFetcher(LogoBytesFn fn);
    /** ★ Where this receiver is, so DAB transmitter identities can carry a distance. */
    static void setReceiverPosition(double lat, double lon);
    /** ★ The owner's country (two letters, "" = not set) — which block DAB opens on with nothing remembered (vibe_dab_landing.h). */
    static void setReceiverCountry(const std::string& iso);
    /** ★ Load per-country DAB transmitter lists (dab-tii-<ecc>.csv) from a data directory. */
    static void loadDabTransmitterLists(const std::string& dir);
    /** ★★ EMPTY THE SERVER'S STATION-LOGO CACHE. A logo is looked up once and remembered — hits
     *  for a day, misses for an hour — so a WRONG one is remembered exactly as confidently as a
     *  right one, and the owner has no way to say "that is not the station" (Stuart, 2026-08-15:
     *  "a station that previously had a correct logo flashes up an incorrect one then never shows
     *  a logo again"). Injected like the lookup itself so this file stays free of RadioDNS. */
    using LogoCacheClearFn = std::function<void()>;
    static void setLogoCacheClearHandler(LogoCacheClearFn fn);
    static void clearLogoCache();

    /** ★★★ REWRITE AN RTL DONGLE'S SERIAL. The daemon owns this because it owns the filesystem
     *  (the mandatory backup) and the device; the shim only exposes it, exactly like the config
     *  and EiBi handlers. On a phone no handler is registered and the endpoint says so rather
     *  than pretending.
     *  ★★ It is in the WEB UI because the alternative is a shell command, and the owner most
     *  likely to need it — somebody who has just plugged in four identical dongles — is the least
     *  likely to want to type one (Stuart, 2026-08-08: "I would be nervous to use CLI to do it").
     *  @return true on success; `msg` always carries something worth showing either way. */
    using RtlSerialFn = std::function<bool(const std::string& newSerial, std::string& msg)>;
    static void setRtlSerialHandler(RtlSerialFn fn);
    /** JSON: what is pending, what the bus reports, and whether the change has taken. The page
     *  uses it to VERIFY after the reboot rather than assuming a verified write was enough — a
     *  write is confirmed against the chip, not against what USB is still announcing. */
    using RtlSerialStatusFn = std::function<std::string()>;
    static void setRtlSerialStatusHandler(RtlSerialStatusFn fn);
    using ConfigPersistFn = std::function<void(const std::string& patch)>;
    static void setConfigPersistHandler(ConfigPersistFn fn);
    /** The RSP front end as the owner last left it, applied AFTER the start-up AGC sequence.
     *  -1 on any of them = never set; leave the radio's own default. */
    static void setVibeServerSavedFrontEnd(int lnaState, int ifGr, int ifAgc);
    static void setVibeServerDabNotch(bool on);
    /** ★★★ How many spectrum listeners may attach at once (default 1 = the old single-occupant
     *  server). The DSP cost of an extra listener is ~nothing now the channelizer shares one
     *  forward FFT (+0.02% of a Pi core each, measured); the real ceiling is UPLINK. */
    static void setVibeServerMaxUsers(int n);

    // ── ★★★ THE CONFIG API — the browser setup page is a CLIENT of this, not a special case ──
    //
    // WHY HANDLERS AND NOT CODE IN HERE. This shim compiles into the Android and iOS apps as well
    // as the daemon, and a phone has no /etc and no business writing one. The DAEMON registers
    // these; on a phone they are simply never registered and the endpoints report as unavailable.
    //
    // ★★★ AND WHY AN API AT ALL, rather than form handling wired into the request router: the
    // roadmap is a Pi Zero 2 W up a tree with no keyboard, no screen and no SSH, set up entirely
    // from the VibeSDR app over a captive portal. If the browser page is one CLIENT of a
    // documented endpoint, the app later becomes a second client with NO SERVER-SIDE WORK. If the
    // validation lives in the page's JavaScript instead, app setup is a from-scratch rebuild of
    // every rule — and a SECOND implementation of them, which is the same drift this whole config
    // rework exists to kill, moved from settings to setup.
    // ★ Corollary: every question the first-run wizard asks must also be answerable through here,
    //   the admin password included, or the appliance story is blocked on the terminal.
    using ConfigGetFn = std::function<std::string()>;                             // -> JSON
    using ConfigSetFn = std::function<bool(const std::string&, std::string&)>;    // JSON, &err
    static void setConfigHandlers(ConfigGetFn get, ConfigSetFn set);

    /** ★★★ beta96 "SET UP ON ANOTHER DEVICE" — FIRST-TIME SETUP ONLY (vibe_setup_code.h). The screen asks for a one-time
     *  code (refused, "" back, while an admin password exists), shows it, polls the state, and cancels it when the owner
     *  backs out. The page redeems it at POST /vibeserver/setup-code and sets the FIRST admin password at
     *  POST /vibeserver/setup-code/password, which calls this handler ("" = stored and in force, else the reason). */
    using SetupPasswordFn = std::function<std::string(const std::string&)>;
    static void setSetupPasswordHandler(SetupPasswordFn fn);
    /** Finish (an admin, from the page): `remote` = the owner ticked "allow changing settings from other devices later". */
    using SetupFinishFn = std::function<std::string(bool)>;
    static void setSetupFinishHandler(SetupFinishFn fn);
    static std::string setupCodeIssue();
    static void setupCodeCancel();
    static std::string setupCodeState();

    /** ★★★ "SOMETHING CHANGED ON THE USB BUS" — GET /vibeserver/sdr-changes and POST
     *  /vibeserver/sdr-change (Stuart, 2026-10-04). Get = which configured radios are missing,
     *  paused or uncertain and which attached radios are new; Set = add / replace / remove / pause /
     *  resume / order. The daemon owns the work (it owns the config file and the radios); the shim
     *  owns the gate, which is ADMIN **and** LAN-only — see the route.
     *  ★ Set returns the JSON reply and sets `status` (200, 400, 409). */
    using SdrChangesGetFn = std::function<std::string()>;
    using SdrChangeSetFn  = std::function<std::string(const std::string& body, int& status)>;
    static void setSdrChangeHandlers(SdrChangesGetFn get, SdrChangeSetFn set);

    /** ★★★ THE POCKET VIBESERVER — the /vibeserver/pocket/ routes and the CAPTIVE PORTAL (2026-10-10).
     *  The pocket image (a Pi with its own Wi-Fi hotspot, set up from an iPhone) needs the front
     *  door to answer the OS connectivity checks that arrive through its DNS hijack, and a handful of
     *  routes for the Wi-Fi settings and the first-run password. Like the config API, the DAEMON owns
     *  the work (vibeserver/pocket.cpp) and the shim only carries the request: on a phone, a Mac or
     *  an ordinary Linux install nothing is registered and none of it exists.
     *  ★ The shim checks the admin proof (the same handshake as /vibeserver/config) and says so in
     *    `adminOk`; the handler decides which routes need it. Returns true when it answered. */
    struct PocketHttpRequest {
        std::string method, path, host, peer, body;
        bool viaTunnel = false, adminOk = false;
    };
    struct PocketHttpReply {
        int code = 200;
        std::string status = "OK", contentType = "application/json", location, body;
    };
    using PocketHttpFn = std::function<bool(const PocketHttpRequest&, PocketHttpReply&)>;
    static void setPocketHttpHandler(PocketHttpFn fn);
    /** ★★★ THE HANDHELD PROFILE (R36S, docs/v12/R36S-HANDHELD-IMAGE.md §0.1-§0.2, 2026-11-05). One radio, one owner,
     *  on 127.0.0.1: /vibeserver.json says `"handheld":true` so the page drops every piece of server furniture. Set by
     *  `vibeserver --handheld-radio` (the radio process the handheld supervisor starts); false everywhere else. */
    static void setHandheld(bool on);
    static bool handheld();
    /** ★ The web client's own bytes, for the handheld supervisor to serve while no radio is plugged in (it owns the
     *  port, and the page must load to say "Please connect an SDR"). `path` "/" (the page) or "/vs/…"; `encoding` is
     *  "", "gzip" or "br". False for anything else. */
    static bool webAssetFor(const std::string& path, bool acceptsBr, bool acceptsGzip,
                            std::string& body, std::string& contentType, std::string& encoding);
    /** ★ The handheld's card layout for the gallery: items under `filesDir` ("<card>/Gallery"), one folder per decoder,
     *  person-readable names, temp + rename writes (vibe_gallery.h CardLayout). Call BEFORE setGallery. "" = off. */
    static void setGalleryCardLayout(const std::string& filesDir);
    /** ★★ The map's files — /mapdata/v1/* (the bundled vector map and the detail pack) and /mapgl/* (the GPU map,
     *  Range for its PMTiles) — answered on `fd` with the same lookup and rules a server uses (vibe_mapdata.h,
     *  vibe_mapgl.h). For the handheld supervisor: the map is static files on the device and must work with NO radio
     *  plugged in (the "Please connect an SDR" screen, Location's map). `path` without its query. The fd is the
     *  caller's: it is dup()ed here and the copy closed. False for any other path (nothing sent). */
    static bool serveMapAsset(int fd, const std::string& method, const std::string& path, bool acceptGzip,
                              const std::string& range);
    /** ★ The box's own hotspot is up: requests for a FOREIGN host reach the pocket handler (it
     *  redirects them), and the front door stops refusing paths it does not know before it has
     *  seen the Host header. False everywhere but a pocket box in hotspot mode. */
    static void setCaptiveActive(bool on);

    /** ★★★ "IN USE BY ANOTHER APP" — ONLY WHEN WE KNOW (Stuart, 2026-10-04). The shim learns the
     *  radio is not ours only by failing to take it back (radioBusyReason); whether that failure
     *  PROVES another program has it is the daemon's call, because the daemon can read the USB bus
     *  (sdr_presence.h). So: the hook hears every reclaim failure ("" = reclaimed), and the daemon
     *  answers with setRadioInUseElsewhere(true) only when it knows. Published as
     *  `inUseElsewhere:true` in /vibeserver.json and on the `device` message, for 60 s like
     *  radioBusy itself; never set = never said (Android, macOS without proof).
     *  ★ The display name rides the `device` message so the listener's refusal can name the radio. */
    /** ★★★ b101 A USB 3 WIDEBAND RADIO LOSING SAMPLES ON A SLOW LINK (vibe_usb_link.h DropJudge; Stuart 12-05: "never
     *  silently drop samples … step down and say so"). Once a second the shim judges an RX888 / USRP (any link); when it is
     *  losing samples and the owner has ticked autoStepDown (setUsbAutoStepDown) it calls this ONCE with the next rate down (RX888: the ADC rate;
     *  USRP: its sample rate) and the reason. The HOST remembers it (the cap file) and restarts the radio there — the
     *  daemon's restart path, or the Mac's Simple window stop + start. `toHz` 0 = no step (warned, or nothing lower): the shim has
     *  already said so in the radio's hwinfo, the host need only log it. */
    using UsbStepDownHook = std::function<void(const std::string& driver, double fromHz, double toHz, const std::string& why)>;
    static void setUsbStepDownHook(UsbStepDownHook hook);
    /** ★ b101 a step-down's words for the radio's hwinfo after the restart (RX888 / USRP) — the host sets it from a remembered cap. */
    static void setUsbStepNote(const std::string& note);
    /** ★★★ b101 THE OWNER's CHOICE WHEN THE JUDGE FIRES (RadioConfig autoStepDown — Stuart 12-05 "Make it an owner toggle"):
     *  false (the default) = WARN — the health pill's USB slot and the Setup card's words, never a restart; true = step
     *  down to the next rate and restart there. Set by the host from the config (main.cpp, live with the radio's other
     *  owner settings) or the Mac Simple window; never from a listener message. */
    static void setUsbAutoStepDown(bool on);
    static bool usbAutoStepDown();
    /** ★ b101 the live warning ("It is losing samples at …") while the judge has fired and no step was taken; "" otherwise. */
    static std::string usbDropWarning();
    /** ★ b101 a fresh start in the same process (the Mac Simple window's stop + start): the judge and its warning start over. */
    static void rearmUsbJudge();

    using RadioBusyHook = std::function<void(const std::string& why)>;
    static void setRadioBusyHook(RadioBusyHook hook);
    static void setRadioInUseElsewhere(bool known);
    static void setRadioDisplayName(const std::string& name);

    /** ★★★ THE SERVER BENCHMARK (vibe_benchmark.h). Run = measure this box and save the result; Get = the last
     *  saved result, or "" if it has never run. The HTTP endpoints live here because every platform serves them
     *  from the same place the config endpoints are served; the WORK lives in the daemon, which owns the radio
     *  it has to pause and the file it writes — the same split as setConfigHandlers, for the same reason. */
    /** ★ V12 `query`: the request's query string (`wide=<hz>&radio=<serial>` asks for the WIDE BENCHMARK). */
    using BenchRunFn = std::function<std::string(bool force, const std::string& query, std::string& err)>;   // -> JSON result
    using BenchGetFn = std::function<std::string()>;                               // -> JSON, or ""
    static void setBenchmarkHandlers(BenchRunFn run, BenchGetFn get);
    /** Has the owner finished browser setup? Distinct from "an admin password is set" — the
     *  wizard makes that mandatory, so it can no longer stand in for this. Drives the
     *  unconfigured landing page, and gates mDNS so an unconfigured server is never discovered. */
    /** The multiplex this receiver was left on (-1 = none), restored from the config at startup so
     *  DAB survives a restart and not merely the last listener leaving. */
    static void setVibeServerDabChannel(int ch, uint32_t sid);
    /** ★★★ A DAB STATION AS THE LANDING — block index into vibedab::kBandIII (-1 = none) and the
     *  service's SId (0 = the block only). Applied on a new session through the ordinary DAB entry;
     *  see the landing block in the spectrum accept path for the precedence against the remembered
     *  multiplex, and for why a blocked or incapable radio falls back to the plain landing. */
    static void setVibeServerLandingDab(int ch, uint32_t sid);
    /** ★★★ V12: ADS-B AS THE LANDING (`land`), and KEEP IT RUNNING WHEN NOBODY IS CONNECTED (`keepRunning`, only
     *  meaningful with `land`). Both ignored where ADS-B cannot run on this radio (vsAdsbWhyNot). See the landing block
     *  in the spectrum accept path and adsbKeepTick for the precedence against DAB, background decoding and the park. */
    static void setVibeServerLandingAdsb(bool land, bool keepRunning);
    /** ★★★ beta96 THE LANDING MAP (vibe_keep_store.h): map "avmar" | "", modes "vdl2" | "acars,vdl2" | "ais" | "vor" | "adsb",
     *  keep = that mode runs with nobody here. ADS-B stays with setVibeServerLandingAdsb (called first; the config mirrors
     *  it); this one owns every other mode. Android: read off the config JSON in setVibeServerFmDefaults (no new JNI). */
    static void setVibeServerMap(const std::string& map, const std::string& modesCsv, bool keep);
    /** ★★★ beta96 THE SINGLE-MODE RADIO ("" = General): every other mode blocked over the owner's list (vsModeBlocked), the
     *  mode landed and kept running where keep-running applies, the only-mode lock (onlyModeNow). vibe_keep_store.h. */
    static void setVibeServerSingle(const std::string& token);
    /** ★★★ beta96 b96-bgsplit THE BACKGROUND CHOICE, separate from the landing: "" = manual background decoding (the
     *  profiles), else the whole-radio mode token(s) the radio sits in whenever nobody is connected ("ais", "adsb", "vdl2",
     *  "acars,vdl2", "aisdsc", "vor", "ism:868"). Once called it is authoritative over setVibeServerMap's `keep` (which
     *  otherwise derives it: keep = background is the landing map's mode). Android: read off the config JSON (bgMode). */
    static void setVibeServerBackground(const std::string& bgCsv);
    /** ★★ THE OWNER'S BROADCAST FM DEFAULTS, AND WHETHER THE SERVER REMEMBERS OR RETURNS (vibe_fm_defaults.h).
     *  `json` is a flat object with the config's fm* keys (fmDeemph, fmStereo, fmNr, fmIms, fmCeq, fmAutoBw, fmNb,
     *  fmRemember); absent keys take the defaults. An UNCHANGED set is ignored, so re-applying a config forgets
     *  nobody's settings. The running radio takes them now only if nobody is listening — never under someone. */
    static void setVibeServerFmDefaults(const std::string& json);
    /** ★ The radio's DISPLAY NAME ("SDR display name" — Linux's `label`), for a host that has no
     *  front door to publish it (Android). Empty = the name from the USB port, exactly as before.
     *  Published in /vibeserver.json as `radioLabel` only when set, so the directory publisher can
     *  prefer it; `radio.model` is untouched, because clients run MODEL TESTS on that. */
    static void setRadioLabel(const std::string& name);
    /** The public health signal — see vibe_health.h. `healthJson()` is the connect snapshot; it is
     *  empty until the first sample has been taken. */
    void healthTick();
    /** Decoders that dropped input in the last minute, by readable name — the health pill's "too heavy" line. */
    std::vector<std::string> decodersBehind(int64_t nowMs);
    static std::string healthJson();
    static void setConfigured(bool on);
    /** ★★★ the server itself has been set up (config.json configured), even with no radio ready — see g_vsServerSetUp. */
    static void setServerSetUp(bool on);

    /** ★★★ THIS PLATFORM SETS ITSELF UP IN ITS OWN WINDOW, so the browser setup wizard must not
     *  be served at all — not at GET / and not at GET /setup.
     *  ★★ The wizard exists for a HEADLESS Linux box, where a browser is the only way in. macOS
     *     and Android have a settings pane that IS the setup (Stuart, 2026-08-07: "this wizard
     *     page shouldn't need to exist for either android or mac"). Leaving it reachable would
     *     leave a SECOND way to configure the same server — and two configuration surfaces drift,
     *     which is the failure this project keeps paying for.
     *  ★ Default false: the daemon is the one that needs it, and a new host should have to say
     *    it has its own UI rather than inherit an assumption. */
    static void setNativeSetup(bool on);
    /** ★★ Where a NEW SESSION starts: the owner's landing frequency (Hz) and demodulator.
     *  Applied when the listener count goes 0 -> 1, never on every connect — the shared receiver
     *  is one radio and one VFO, so landing each joiner would yank the group already listening. */
    static void setVibeServerLanding(double hz, const std::string& mode);
    /** ★★ Did the OWNER choose that landing, or is it a fallback (the Linux daemon hands over its
     *  startup frequency when no landing is set)? Only a chosen one outranks the remembered dial after
     *  a start — see "RULE 0" in the accept path. Default true: Android sends a landing only when set. */
    static void setVibeServerLandingExplicit(bool explicitlySet);
    static bool isConfigured();

    /** Learned RDS station bookmarks. The APP persists them; the shim learns them. */
    static void setBookmarksJson(const std::string& json);
    /** File the shim persists bookmarks to. It owns them, so it saves them — the app's
     *  JS timer could not, being suspended whenever the server was actually serving. */
    static void setBookmarksPath(const std::string& path);
    /** ★ The file the last DAB band scan is kept in — PER RADIO (the standalone server names it by serial). Call BEFORE
     *  setBookmarksPath; without it the shim keeps "dab-scan.txt" beside the bookmarks. Read at once. */
    static void setDabScanFile(const std::string& path);
    /** mDNS hostname responder: answer "<host>.local" with this IPv4. Renames itself
     *  (vibesdr-2, …) if the name is already taken on the network — RFC 6762 probing. */
    static void startMdns(const std::string& host, const std::string& ipv4);
    /** Advertise the hostname AND the _vibesdr._tcp service (Linux/macOS daemons). */
    static void startMdnsService(const std::string& host, const std::string& ipv4,
                                 int port, bool pinRequired);
    static void stopMdns();
    /** The name actually taken — may differ from the one requested. */
    static std::string mdnsHostname();
    static std::string getBookmarksJson();
    /** Empty the learned + saved bookmark list (and the file). */
    static void clearBookmarks();
    /** Station list (JSON array) served at GET /stations for the web client's
     *  search. Supplied by the app, which already downloads + caches EiBi — a
     *  browser can't fetch eibispace.de itself (it sends no CORS headers). */
    static void setStationsJson(const std::string& json);
    /** RECEIVER coarse location, served at GET /location: {"lat":..,"lon":..,"label":".."}.
     *  It's the SERVER's position — distances, map centring and the ITU region are
     *  properties of the antenna, not of whoever happens to be listening. */
    static void setLocationJson(const std::string& json);
    /** ★★ beta94 Local Hardware: THIS DEVICE's position for the satellite engine only (have = false: cleared). Never
     *  published (not /location, vibeserver.json, the listing, DAB, the ITU region); the owner's location wins. */
    static void setSatObserver(bool have, double lat, double lon);
    /** ★★ V12 SATELLITE ENGINE (docs/v12/SATELLITE-ENGINE.md): one CelesTrak GP group's OMM JSON for the curated birds.
     *  Returns how many listed satellites it updated (-1 = not GP JSON). Thread-safe; call whenever a group arrives. */
    static int satLoadOmm(const std::string& group, const std::string& json);
    /** ★★ sats.json from vibesdr.net's mirror (vibeserver/satcat.cpp, or an app handing it to a server with no internet):
     *  the list + element sets + the credit. Returns the birds with elements, -1 = refused (`err` says why; the current
     *  data stays). Thread-safe. */
    static int satLoadSats(const std::string& json, std::string* err = nullptr);
    /** ★ Does this radio receive any listed satellite downlink? — the sync asks nothing when no radio can use it. */
    static bool satWanted();
    /** ★ Why there is no orbit data, in a few words, for the greyed button ("vibesdr.net could not be reached …");
     *  "" = not downloaded yet. */
    static void setSatSupplyNote(const std::string& note);
    /** ★★ V12 SATELLITE MODE (docs/v12/SATELLITE-MODE.md items 9–10): the orbit-data supply, for sat_list —
     *  `synced` = Unix s of the last good /api/sats sync (0 = never), `fetching` = a fetch is running, `kick` = start
     *  the on-open fetch now (true = it is under way; false = held / not possible). Set by whoever supplies the data:
     *  main.cpp (satcat.cpp) and the Android app's server (vibe_localsdr_jni.cpp, the same satcat.cpp). Unset = the
     *  list carries no `synced` / `fetching` and nothing is fetched on open (iOS, the handheld). */
    static void setSatSupplyHooks(std::function<long long()> synced, std::function<bool()> fetching, std::function<bool()> kick);
    /** ★★ b101 orbit data a LISTENER fetched (POST /vibeserver/sat-data): the supply's vssat::acceptFromListener —
     *  200 = taken, else an HTTP-style code and why. Unset = this build takes none. */
    static void setSatGivenHook(std::function<int(const std::string& body, std::string& why)> fn);
    /** Is the running source an SDRplay? The client's controls differ materially. */
    bool isSdrplay() const;
    /** RF gain positions on an RSP (0 = not an RSP / no radio). */
    int rfGainPositions() const;
    /** `,"radio":{…}` describing the running receiver's real controls, for hwinfo. */
    std::string radioCapsJson() const;
    std::string radioCapsJsonCore() const;   // ★ per driver; radioCapsJson adds the external switch's antennas
    /** ★ The external antenna switch (2026-10-09) — see g_ext in the .cpp. */
    void setAntennaSwitch(const std::string& json);
    bool selectExtAntenna(const std::string& name);
    static std::string antSwitchSearch(const std::string& host, int port, int waitMs);
    /** RSP-only controls. No-ops on any other source. */
    void setLnaState(int state);
    void setIfGainReduction(int gRdB);
    void setIfAgc(bool on);
    void setIfAgcSetPoint(int dBfs);
    void setIfAgcDynamics(int attackMs, int decayMs, int delayMs, int threshDb);
    void setRfNotch(bool on);
    /* ★ The RSP sweep — see the .cpp. Each is a no-op on a radio that lacks it, because the
     *  SdrplaySource capability gates the write. */
    void setRspAntenna(const std::string& port);
    /** ★ The owner's per-band aerial list, verbatim — "0-30MHz Antenna C, 150MHz+ B". Empty =
     *  manual. Evaluated on every tick and retune; see vsApplyAutoAntenna. */
    void setRspAntennaMap(const std::string& csv);
    /** ★ Admin-only aerial: shared hardware the owner may keep to themselves. */
    void setAntennaLocked(bool on);
    void setRspHdr(bool on);
    void setRspAmNotch(bool on);
    void setRspExtRef(bool on);
    void setDabNotch(bool on);
    void setBiasT(bool on);
    /** Start on an Airspy HF+ (Discovery / Dual Port). Returns the port, or -1 with err set.
     *  ★ The requested sample rate is a HINT — the radio's own list wins, so read back
     *  getVibeServerStatus().sampleRate rather than assuming what you asked for. */
    /** ★ HackRF One — EXPERIMENTAL, all three servers, never run against a radio by its author.
     *  See hackrf_source.h. No Fd twin: this driver is not offered on Android. */
    /** ★ Android: open from a UsbManager descriptor. libusb takes ownership of the fd. */
    int startHackRfFd(int fd, double centerFreq, double sampleRate, int gainTenthDb,
                      int fftSize, double fftRate, const std::string& mode, std::string& err);
    /** Shared body — exactly one of index/fd is valid. See the note in the .cpp. */
    int startHackRfCommon(int index, int fd, double centerFreq, double sampleRate, int gainTenthDb,
                          int fftSize, double fftRate, const std::string& mode, std::string& err);
    int startHackRf(int index, double centerFreq, double sampleRate, int gainTenthDb,
                    int fftSize, double fftRate, const std::string& mode, std::string& err);
    /** Airspy R2 / Mini — see airspy_source.h. Same shape as the HackRF pair above. */
    int startAirspyCommon(int index, int fd, double centerFreq, double sampleRate, int gainTenthDb,
                          int fftSize, double fftRate, const std::string& mode, std::string& err);
    int startAirspy(int index, double centerFreq, double sampleRate, int gainTenthDb,
                    int fftSize, double fftRate, const std::string& mode, std::string& err);
    int startAirspyFd(int fd, double centerFreq, double sampleRate, int gainTenthDb,
                      int fftSize, double fftRate, const std::string& mode, std::string& err);
    /** ★ V12: Ettus USRP B2xx — EXPERIMENTAL, desktop amd64/arm64/Mac only (usrp_source.h). No Fd twin: not offered
     *  on Android. On a build without UHD it fails at once ("no USRP support"), never reaching a radio. */
    int startUsrp(int index, double centerFreq, double sampleRate, int gainTenthDb,
                  int fftSize, double fftRate, const std::string& mode, std::string& err);
    /** ★★ V12 the USRP's OWNER options (vibe_usrp_caps.h Options; config usrpClock / usrpTime / usrpDcOffset /
     *  usrpIqBalance / usrpRxBw). Remembered for the next startUsrp and applied NOW to a running USRP; inert on any
     *  other radio and on a build without UHD. Set by the daemon from the config only — no listener message. */
    void setUsrpOptions(const std::string& clock, const std::string& time, bool dcOffset, bool iqBalance,
                               double rxBwHz);
    /** ★ V12: close and reopen this process's USRP (the owner changed its image files). False with `err` when it
     *  did not come back; false with an empty `err` when this process is not running a USRP. */
    bool reopenUsrp(std::string& err);
    /** ★ V12: RX888 MkII — EXPERIMENTAL, Linux amd64/arm64 only (rx888_source.h). `serial` "" = by index. It does not
     *  tune: the capture is complex at half the ADC rate centred on a quarter of it (32.4 MS/s on 16.2 MHz at the default
     *  64.8 MS/s) — main.cpp forces a locked range there. `sampleRate` is the complex rate (or the ADC rate). */
    int startRx888(int index, const std::string& serial, double sampleRate, int gainTenthDb,
                   int fftSize, double fftRate, const std::string& mode, std::string& err);
    /** ★ V12 the RX888's owner switches (config rx888Randomiser / rx888Dither / rx888Ppm; the HF bias-tee rides the
     *  generic bias-T). Remembered for the next start, applied NOW to a running RX888; inert on any other radio. */
    void setRx888Options(bool randomiser, bool dither, double ppm, int agcTargetDbfs = -18);   // ★ b101 + VibeAGC's RMS target
    std::string rx888HistoryJson() const;   // ★ b101 the over-range chart's data; "" unless the open radio is an RX888
    int startAirspyHf(int index, double centerFreq, double sampleRate, int gainTenthDb,
                      int fftSize, double fftRate, const std::string& mode, std::string& err);
    /** ★ Start an Airspy HF+ from a USB file descriptor — Android's only route in. Reached
     *  from start() by VID/PID, so callers do not need to know which driver a device wants. */
    int startAirspyHfFd(int fd, double centerFreq, double sampleRate, int gainTenthDb,
                        int fftSize, double fftRate, const std::string& mode, std::string& err);
    /** ★★★ AN ICOM TRANSCEIVER AS A RECEIVER — driver "icom", RECEIVE ONLY (docs/ICOM-SUPPORT-PLAN.md).
     *  Not an IQ source: CI-V tunes the radio, its scope is the waterfall and its USB audio goes in
     *  after the demodulator. Always a SHARED dial. Fails (with the owner's plain-words reason in
     *  `err`) when the radio's own menu could key it — see icom_source.h. Linux, macOS and Android
     *  servers; a no-op returning -1 where the build has no Icom support (VIBE_HAVE_ICOM unset: iOS). */
    struct IcomStart {
        std::string port = "usb", audio = "auto", modelHint;
        int baud = 115200, civAddr = 0, scopeSpeed = 0;
        bool ttyOk = false;
        bool ownerLock = false;  ///< "Only I may tune this radio" (config icomTuneLock, default OFF since 2026-11-04)
        bool powerOn = false;    ///< "Power on the radio over CI-V" (config icomPowerOn) — see icom::IcomConfig::powerOn
        bool autoOff = true;     ///< "Automatically power off the radio when not in use" (config icomAutoOff) — needs powerOn
        int  offDelayMin = 5;    ///< "How long after the last user leaves" (config icomOffDelayMin): 0 (Instant) … 60
        bool rfOpen = false;     ///< ★ IGNORED since 2026-11-04 — an Icom's RF settings follow the SDRs' gain rules
        double freqHint = 0;
    };
    int startIcom(const IcomStart& o, std::string& err);
    /** ★★ A TEF6686 RECEIVER over XDR (tef_source.h): its line-out audio + RDS, one shared dial, NO spectrum (the page
     *  draws a tuning dial). Built only where VIBE_HAVE_TEF is defined (VibeServer); returns -1 + err elsewhere. */
    struct TefStart {
        std::string port = "/dev/ttyUSB0", audio = "auto";
        int baud = 115200;
        int deemphUs = 50;      ///< 50 | 75 | 0
        int agc = -1;           ///< RF AGC threshold A0..A3, the owner's (config tefAgc); -1 = the receiver's own
        std::string input, mixer;   ///< the sound card's input selector item and saved levels (tefInput / tefMixer)
        bool clipGuard = true;      ///< ★★ 12-10 AUDIO CLIPPING PROTECTION (config tefClipGuard, tef_level.h)
        std::string levelMode;      ///< ★★ 12-10 "auto" | "manual" | "" (never calibrated) — config tefLevelMode
        double freqHint = 0;    ///< Hz: tune here once the receiver answers (0 = leave it where it is)
        bool ownerLock = false; ///< "Only I may tune this radio" (config icomTuneLock) — the dial AND its settings
        int closeFd = -1;       ///< ★★ Android: the dup behind port "serialfd:<n>" — TefSource closes it at stop
    };
    int startTef(const TefStart& o, std::string& err);
    bool isTef() const;
    /** ★★ V12 beta96 AN "ADS-B BEAST FEED (from another receiver)" RADIO (Stuart 11-26; docs/v12/ADSB-FEED.md): no
     *  hardware at all — the server reads another receiver's Beast output at host:port (dump1090-fa beside PiAware on the
     *  LAN, say) and serves the ADS-B map from it. ADS-B is its only mode (no waterfall, tuning, gain or rate). Returns
     *  the port it serves on, or -1 and `err`. */
    int startBeast(const std::string& host, int beastPort, std::string& err);
    static bool isBeastFeed();
    bool isIcom() const;
    /** ★ An Icom's power for the front door's radio list: "on" (CI-V answering), "switchingOn", "off" (USB there, CI-V
     *  silent — switched off or not answering), "absent" (USB gone), or "" (not an Icom). `autoOn` = "Power on the radio
     *  over CI-V"; `byOwner` = the owner's POWER OFF. The CI-V thread already watches the link (identify every 3 s while
     *  it is silent), so this is current without sending anything. */
    std::string icomPowerState(bool& autoOn, bool& byOwner) const;
    /** ★ The Setup page's power settings, applied live (re-read from config.json by the radio's own process). */
    void setIcomPowerOptions(bool powerOn, bool autoOff, int offDelayMin);
    /** ★★★ PAGING (vibe_paging_gate.h, b104): may the engine run it at all (built, a radio whose IQ we demodulate)? WHO may
     *  is pagingOwnDevice (the device's own app / handheld, not serving, a radio plugged in) or the shim's per-socket owner
     *  check and the Setup page's "Paging decoder: Off / Admin only / Everybody". */
    bool pagingCapable() const;
    bool pagingOwnDevice() const;
    /** ★★ ANDROID (plan Phase 4): the owner's Icom settings for the NEXT start(fd, vid, pid) of an Icom — the app
     *  sets them, then calls the same start() every radio uses, and start() routes the radio's CP210x / Icom-VID
     *  descriptor to startIcom with port "fd:<our dup>" and audio "push". Static: set before a shim exists. */
    static void setIcomNext(const IcomStart& o);
    /** ★ The Icom's live facts for the app's server screen (the same "radio" object hwinfo carries), or "" when
     *  the running server is not an Icom. */
    std::string icomFactsJson() const;
    /** ★★ ANDROID: the owner's TEF settings (de-emphasis, RF AGC, owner lock) for the NEXT start(fd, vid, pid) of a TEF6686's
     *  USB serial chip (isTefSerialId) — start() routes it to startTef with port "serialfd:<our dup>" and audio "push". */
    static void setTefNext(const TefStart& o);
    /** ★★ Is this USB id a TEF6686 board's serial chip as Android serves one? CH340/CH341, CH9102, an ESP32's own USB.
     *  Mirrored by VibeTef.kt (TEF_IDS). A CP210x is NOT here: on Android it is the Icom's chip (VibeIcom). */
    static bool isTefSerialId(int vid, int pid);
    /** ★★ The running TEF's hwinfo "radio" object for the app's server screen, or "" when it is not a TEF. */
    std::string tefFactsJson() const;
private:
    int startAirspyHfCommon(int index, int fd, double centerFreq, double sampleRate,
                            int gainTenthDb, int fftSize, double fftRate,
                            const std::string& mode, std::string& err);
public:
    /** ★ Airspy R2 / Mini only. No-ops on any other source — see airspy_source.h.
     *  `stage`: 0 = LNA, 1 = mixer, 2 = VGA, each 0-15. `curve`: false = linearity (the default
     *  Airspy recommend), true = sensitivity. */
    void setAirspyCurve(bool sensitivity);
    /** ★ 0 sensitive, 1 linear, 2 free — SDR++'s three modes, which is what an Airspy owner
     *  expects to find. See AirspySource::GainMode for why it is a mode and not two switches. */
    void setAirspyGainMode(int mode);
    /** ★ A preset curve (0 sensitive, 1 linear) AND a position on it, tenths, in one hardware
     *  write — the owner's per-band limit puts the radio exactly here. See AirspySource::setPreset. */
    void setAirspyPreset(int mode, int tenthDb);
    void setAirspyStage(int stage, int value);
    void setAirspyLnaAgc(bool on);
    void setAirspyMixerAgc(bool on);
    void setAirspyBiasT(bool on);
    void setAirspyPacking(bool on);

    /** Airspy HF+ only controls. No-ops on any other source. */
    void setAhfAgc(bool on);
    void setAhfAgcThreshold(bool high);
    void setAhfAttenuation(int steps);
    void setAhfLna(bool on);
    /** ★★ b100 developer switch, Airspy HF+ on firmware R6 only: the library's host IQ correction (AirspyHfSource::
     *  setHostIqCorrection). False = refused (another radio, older firmware). */
    bool setAhfHostIq(bool on);
    /** ★ HackRF stages. setHackRfAmp is OWNER-ONLY at the message layer — it can destroy the
     *  radio, unlike every other gain control here. See the hackrf_control handler. */
    void setHackRfAmp(bool on);
    void setHackRfLna(int db);
    void setHackRfVga(int db);
    void setHackRfBiasTee(bool on);
    /** ★ What the stages are set to now. Read by the owner's gain limit, which caps LNA + VGA
     *  TOGETHER — both sit after the mixer, so the total is what drives the 8-bit converter. */
    int  hackRfLna() const;
    int  hackRfVga() const;
    void setAhfCalibrationPpb(int ppb);

    /** Start on an SDRplay RSP (14-bit). Returns the port, or -1 with err set. */
    int startSdrplay(int index, double centerFreq, double sampleRate, int gainTenthDb,
                     int fftSize, double fftRate, const std::string& mode, std::string& err);

    // SpyServer-compatible backend. Mirrors startTcp(): network IQ into the same
    // DSP pipeline, so demod/decoders/NR/audio all work unchanged — and, like
    // startTcp, it has no USB dependency and therefore works on iOS too.
    int startSpyServer(const std::string& host, int port,
                       double centerFreq, double sampleRate, int gainTenthDb,
                       int fftSize, double fftRate, const std::string& mode,
                       std::string& err);

    int startTcp(const std::string& host, int port,
                 double centerFreq, double sampleRate, int gainTenthDb,
                 int fftSize, double fftRate, const std::string& mode, std::string& err);

    void stop();
    bool isRunning() const;

    // Decoder-only "sidecar" mode for network backends (Kiwi/OWRX): starts just
    // the localhost /ws/dxcluster server + the decoder modules, NO RTL/FFT/demod.
    // The app feeds it the backend's decoded audio via feedDecoderPcm(); the
    // existing DecoderClient connects to the returned port and the decoder UI
    // works unchanged. Returns the TCP port (>0) or -1 with `err` set.
    int startDecoderService(std::string& err);
    // Feed mono int16 PCM at `rate` Hz (upsampled to the decoders' 48 kHz).
    void feedDecoderPcm(const int16_t* pcm, int n, double rate);   // ★ exact (fractional) rate
    // Tell the sidecar the backend's dial frequency (Hz) so FT8 spot RF freq +
    // band are correct (otherwise they're computed against a 100 MHz default →
    // empty band / wrong tune freq). Network backends (Kiwi) call this on tune.
    void setDecoderFreq(double hz);

    // Hardware controls (no-ops if not running). gainTenthDb < 0 = auto gain.
    /** Let the radio go so another program can open it, keeping the server up. See the .cpp. */
    bool releaseRadio();
    /** Take it back. False (with a reason) when something else now holds it — a normal outcome. */
    bool reacquireRadio(std::string& err);
    bool radioIsReleased() const;
    /** ★★★ THE BENCHMARK HOLD (Stuart, 2026-11-20: "everything should stop for benchmark runs otherwise they are
     *  invalid"). Quiets THIS process for a benchmark run anywhere on the machine: the DX scanner and background
     *  decoding stop (the dial given back), nothing idle may start again or take the radio back while the hold stands
     *  (a listener who arrives is told why), and the radio is RELEASED — or, where it cannot be (a network source, an
     *  Android descriptor radio), its capture is paused. `released` says which, for the caller's take-back. False, with
     *  `why` in words, when this process cannot be quieted — nothing is held then. A front door holds nothing. */
    bool benchQuiesce(bool& released, std::string& why);
    /** Ends the hold: a paused capture resumes and the idle work may run again. The caller takes a RELEASED radio back
     *  first (reacquireRadio, with its retries), then calls this. */
    void benchUnhold();
    static bool benchHeld();
    /** ★ An admin ticket that every process on this machine accepts (the same shared secret) — for the front door to ask
     *  its own radio processes, over 127.0.0.1, to hold still for a benchmark. Empty when there is no admin password. */
    static std::string machineAdminTicket();
    /** ★★ V12 THE WIDE BENCHMARK'S USB BUS TEST (main.cpp, vibe_bench_profiles.h usbVerdict). The radio must be RELEASED:
     *  it is taken back at `hz` — a runtime rate for this test only, never written to the config — left `settleSec` to
     *  settle, the counters read, `measSec` streamed through the real intake and IQ buffer, the counters read again,
     *  and the radio released again with its own rate put back. The caller takes it back (with its retries). */
    struct UsbBenchCounters { double t = 0; unsigned long long samples = 0, usbEvents = 0, usbLost = 0, iqDrops = 0, iqLost = 0, gaps = 0; };
    bool usbRateTest(double hz, double settleSec, double measSec, UsbBenchCounters& a, UsbBenchCounters& b, std::string& err);

    void setGain(int gainTenthDb);
    /** ★ The R820T's own IF filter, in Hz. 0 = librtlsdr's automatic choice (today's behaviour).
     *  See pendingTunerBw — the only selectivity we have AHEAD of the mixer. */
    void setTunerBandwidth(int hz);
    /** ★ Recompute the IF filter from the current view (Auto mode only). */
    void applyAutoIf();
    /** ★ TEF6686-style automatic demodulator bandwidth, FM broadcast only. See g_autoBwOn. */
    void autoBandwidthTick();
    /** ★ Where the tuner is centred (NOT the view, NOT the VFO) — the IF filter is centred here. */
    double rfCentreHz() const;
    /** ★ Re-send the hardware description to every spectrum listener. */
    void broadcastHwInfo();
    /** ★ Re-decide the tuner's centre and move it if the answer changed (VibeClarity). */
    void applyCentreNow();
    void setPpm(int ppm);
    /** ★★ V12 AUTOMATIC FREQUENCY CORRECTION (vibe_afc.h, docs/v12/AUTO-PPM.md). The learned correction is a digital shift
     *  ON TOP of the manual ppm; the radio's own ppm is never written by it.
     *  setAfcFile: this radio's store (per serial) — read at once. `handheld`: the switch is kept in the file too.
     *  setAutoPpm: the owner's switch (the config's autoPpm; on by default). afcTick: the housekeeping reading (2 s).
     *  afcReset / afcSetOn: the owner's Reset and Turn off/on (socket, HTTP, handheld) — persisted. afcJson: hwinfo's. */
    static void setAfcFile(const std::string& path, bool handheld);
    /** ★ V12 beta94 THE ADS-B RANGE OUTLINE's files (vibe_adsb_range.h): `<prefix>-adsb.bin`, this radio's — read at once. */
    static void setAdsbRangeFiles(const std::string& prefix);
    void setAutoPpm(bool on);
    void afcTick();
    void afcReset();
    void afcSetOn(bool on);
    std::string afcJson() const;
    static bool afcHandheldOn(bool dflt);   // ★ the handheld's switch as its file keeps it (dflt when the file has none)
    bool afcHwCapable() const;              // ★ the driver corrects the crystal (LO + sample clock): an RTL, rtl_tcp
    double afcPllHz() const;                // ★ the R82xx PLL step for the tune in force, Hz (NaN = not a USB R82xx; vibe_r82xx_if.h)
    void afcWriteHw(int autoPpm);           // ★ manual + autoPpm into the radio's crystal correction
    void afcSyncHw(bool allowMove);         // ★ the hand-over of the learned whole ppm to the radio (see the .cpp)
    /** ★★★ AN UP/DOWN-CONVERTER IN FRONT OF THIS RADIO — see RadioConfig::converterOffsetHz.
     *  Signed LO in Hz (a Ham It Up is −125e6, an LNB positive), plus the input passband the
     *  converter actually passes; hi <= lo means it declares none. The whole server keeps working
     *  in TRUE RF — the config, the directory, band conditions, the spectrogram, the bands the
     *  owner allows — and this is applied in exactly one place, tuneHw(), on the way to the
     *  tuner. Every listener is behind the same converter, so nothing above the driver, and no
     *  client of any kind, needs to know it is there. */
    void setConverter(double offsetHz, double inputLoHz, double inputHiHz);
    /** The converter's LO, for the one other place that must know: the published tuning range. */
    double converterOffsetHz() const;
    /** ★ V12 …and the passband it declares (hi <= lo = none), for the decoder reach (vibe_decoder_reach.h). */
    double converterInputLoHz() const;
    double converterInputHiHz() const;
    void setBiasTee(bool on);
    void setAgc(bool on);                 // RTL2832 digital AGC
    void setDirectSampling(int mode);     // 0=off, 1=I, 2=Q (not needed on Blog V4)
    /** ★ Automatic direct sampling for HF — see RadioConfig::autoDirectSampling. Set every time
     *  the config is applied, like setConverter(), so turning it OFF takes effect too. */
    void setAutoDirectSampling(bool on, double belowHz);
    /** ★ What the hardware calls ITSELF — the USB descriptor ("RTLSDRBlog Blog V4L"), not
     *  librtlsdr's generic tuner name. The setup page needs it to spot a V4, whose internal
     *  up-converter makes automatic direct sampling the wrong choice. Empty if unknown. */
    std::string deviceModel() const;
    /** ★★★ AND ON ANDROID NOTHING CAN ASK THE DESCRIPTOR. The dongle is opened by FILE DESCRIPTOR
     *  there — the app has the USB permission, we never enumerate — so `usbIndex` is -1 and
     *  rtlsdr_get_device_usb_strings() has no index to look up: deviceModel() returned EMPTY on
     *  every Android server, and the client's "this is a V4, it does not need direct sampling"
     *  advice could never fire on the one platform where the V4 is most often used. Seen on the
     *  Sony TV, 2026-09-22: a V4 offering the generic "this radio needs direct sampling ON".
     *  ★★ Kotlin already knows — `radioModelName()` composes maker + product for the picker — so
     *     the name is HANDED DOWN rather than looked up. Call BEFORE start(); it is remembered
     *     across engine rebuilds like the other pre-start settings, and an empty string clears it.
     *  ★ The enumerated path still wins where it exists (Linux, Mac): it reads the descriptor of
     *    the device actually opened, and cannot be stale. */
    static void setUsbModelName(const std::string& name);
    void setSampleRate(double rate);
    /** ★ True when the serving radio is an Airspy HF+, whose sample rate is PINNED at open —
     *  changing it on a live stream is a path no other SDR client takes and ours could leave the
     *  device needing a power cycle. See the lockedRate note in hwinfo. */
    bool isAirspyHf() const;      // cancels + restarts the IQ stream (auto FFT size)
    bool isHackRf() const;        // EXPERIMENTAL — three manual gain stages, and no AGC at all
    bool isAirspy() const;        // Airspy R2 / Mini — preset gain curves, its own stage AGCs
    bool isRx888() const;         // V12 RX888 MkII — EXPERIMENTAL, direct sampling HF, ATT + VGA ladder, locked range
    bool isUsrp() const;          // V12 Ettus USRP B2xx — EXPERIMENTAL, one gain, the AD9361's AGC, RX ports
    void setFftRate(double fps);          // LIVE spectrum frame rate (power saving); audio unaffected
    void setDeemphasis(double tau);       // FM de-emphasis time constant (0=off, 50e-6, 75e-6)
    void setNfmVoice(bool on);            // NFM audio: true = Voice (300 Hz-3 kHz), false = Raw (flat)
    void setSquelch(bool on, float db);   // power-based audio squelch (dBFS)
    void setNR(bool on);                  // audio noise reduction on/off
    void setNrStrength(float s);          // NR aggressiveness 0..1.4 (>1 = over-subtraction)
    void setNotch(bool on);               // automatic notch (adaptive line enhancer)
    // ★ Weak-signal processing: FM stereo high-blend + the audio high-cut, together. One switch,
    //   because they are one treatment — and a DXer A/B-ing a marginal catch wants BOTH out of the
    //   way, not half of it (asked for by tgcfabian via the FM-DX community, 2026-08-14).
    void setWeakProc(bool on);
    // ★ IMS is SEPARATE from the noise treatment on purpose: NR works on noise, this works on a
    //   neighbour, and measured they want opposite actions. One button for both would leave a
    //   listener unable to tell which of the two was helping.
    void setIms(bool on);
    void setCeq(bool on);
    void setNoiseBlanker(bool on);        // impulse noise                 // blind channel equaliser (multipath)
    void setStereoEnabled(bool on);       // WFM: allow stereo (true) vs force mono
    float getNrCpu();                     // NR CPU% (rolling) for the UI readout
    // Returns supported tuner gains (tenths of dB); empty if not running.
    std::vector<int> getTunerGains();

    // Network (rtl_tcp client) link health. `tcp` is false on the USB path, where
    // none of this applies. Counters are cumulative for the session.
    struct NetStatus {
        bool     tcp        = false;
        uint64_t stalls     = 0;   // socket delivered nothing for >120ms
        uint64_t droppedSamples = 0;
        uint32_t bufferedMs = 0;   // current standing backlog
        // SpyServer only. `spy` distinguishes the backend; `canControl` is false
        // when another client owns the tuner (a read-only server), and `closed`
        // means the server hung up — session time limit, or it handed the tuner
        // to someone else. Both must be surfaced, not reported as a generic
        // "connection lost".
        bool     spy        = false;
        bool     canControl = true;
        bool     closed     = false;
    };
    NetStatus getNetStatus();

    // VibeServer live status for the sharing screen: whether a remote client is
    // connected, and SEPARATE real-time byte rates for the spectrum vs the audio
    // stream (so the user sees exactly what the server is pushing).
    struct VibeServerStatus {
        bool     running          = false;
        bool     clientConnected  = false;
        std::string clientAddr;
        double   specBytesPerSec  = 0.0;
        double   audioBytesPerSec = 0.0;
        bool     compressed       = true;
        bool     pinEnabled       = false;
        double   fftRate          = 0.0;
        double   bandwidthHz      = 0.0;
        /** Capture sample rate the CLIENT has asked for (the shim honours it
         *  live). Surfaced on the sharing screen so the host can see the server
         *  responding to the client. */
        double   sampleRate       = 0.0;
        /** The radio has stopped delivering IQ — unplugged or failed. The server is still up and
         *  still serving; it simply has nothing to serve. */
        bool     deviceLost       = false;
        /** ★ The radio needs a human — "needs unplugging and plugging back in" — or "". The host's
         *  own screen shows it; see radioProblem in the .cpp (2026-10-05). */
        std::string radioProblem;
        /** ★★★ THE SAME COUNT THE ADMIN PAGE AND EVERY PICKER USE (specListenerCount). The host's
         *  own screen used to derive "is anybody on" from the spectrum socket alone, which is a
         *  SECOND definition of the same state — and the two disagreed exactly when it mattered.
         *  See the note on clientConnected in getVibeServerStatus(). */
        int      listeners        = 0;
        int      maxUsers         = 1;
        /** The port it actually bound. The status is how a screen ADOPTS a server it did not
         *  start, and without this it could only ever show `ip:0`. */
        int      port             = 0;
    };
    VibeServerStatus getVibeServerStatus();

    /* ★★★ THE RTL-TCP FRONT DOOR (Sloper, 2026-11-25; Stuart: "rtl-tcp is all based on our raw iq with vibe agc and all of
     *  our quality of life fixes. It is local network only"). The radio this engine has open, served as a plain rtl_tcp
     *  server on `port` — RAW IQ OUT's full-rate tap (the capture cleaned, auto-PPM, the gain-step smoother, the offset
     *  rotation) and its 8-bit converter, resampled to the rate the client asks for, for EVERY radio the engine drives.
     *  Commands map onto the engine's own controls: frequency moves the hardware centre, gain AUTO is VibeAGC (or the
     *  radio's own AGC where VibeAGC does not exist), a manual gain holds. LAN clients only (isPrivateIp — the same rule as
     *  RAW IQ OUT's "Local only"); one at a time; the 12-byte header goes out only with the first IQ block.
     *  Returns "" when listening, else why not. Call after the radio has started. */
    std::string startRtlTcpDoor(int port);
    void stopRtlTcpDoor();
    /** JSON: running, port, client, clientAddr, sampleRate (capture), clientRate, freq, iqBytes, drops, usbEnded, agc,
     *  agcName, gainTenthDb, driver, refused, lastRefusal. */
    std::string rtlTcpDoorStatus();

private:
    LocalSdrShim() = default;
    void stopLocked();      // teardown; caller must hold g_lifecycle
    struct Impl;
    /** ★ Replay the listener's DSP choices (de-emphasis, squelch, NR, notch, stereo) onto a
     *  freshly built Impl. Every start path replaces `p` with a `new Impl`, which would
     *  otherwise revert those choices to constructor defaults while the client's UI carried on
     *  showing what the user had picked. Call at EVERY `p = impl` site. */
    static void applyDesiredDsp(Impl* impl);
    Impl* p = nullptr;
};

} // namespace vibe
