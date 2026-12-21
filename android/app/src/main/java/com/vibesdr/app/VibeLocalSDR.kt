package com.vibesdr.app

/**
 * VibeSDR V4 — local-SDR shim (Stage 1).
 *
 * Thin Kotlin handle onto the bundled SDR++ Brown native core. Stage 1 only
 * proves the library loads (and transitively pulls in libsdrpp_core.so). The
 * real localhost UberSDR shim — USB enumeration, IQ → FFT/SPEC, Opus audio —
 * lands in later stages behind this same object.
 *
 * Not loaded at app startup yet; call [hello] from a debug action to verify the
 * native core links and loads on-device.
 */
object VibeLocalSDR {
    @Volatile private var loaded = false
    /** ★ Is the engine's library loaded in this process? (VibeRemoteSetup registers its handlers only where it is.) */
    fun isLoaded(): Boolean = loaded

    private fun ensureLoaded() {
        if (loaded) return
        synchronized(this) {
            if (!loaded) {
                System.loadLibrary("vibelocalsdr")
                loaded = true
            }
        }
    }

    fun hello(): String {
        ensureLoaded()
        return nativeHello()
    }

    /**
     * Open an RTL-SDR from a USB file descriptor (owned by a Kotlin
     * UsbDeviceConnection) and return a human-readable description. Returns a
     * string starting with "ERROR:" on failure. The fd stays owned by Kotlin.
     */
    fun probeRtl(fd: Int, vid: Int, pid: Int): String {
        ensureLoaded()
        return nativeProbeRtl(fd, vid, pid)
    }

    /**
     * Start the local-SDR spectrum pipeline (RTL-SDR → FFT → localhost UberSDR
     * spectrum WebSocket). Returns the bound TCP port, or -1 on failure. The fd
     * must stay open (caller keeps the UsbDeviceConnection alive) until [stopSpectrum].
     */
    fun startSpectrum(
        fd: Int, vid: Int, pid: Int,
        centerFreq: Double, sampleRate: Double, gainTenthDb: Int,
        fftSize: Int, fftRate: Double, mode: String
    ): Int {
        ensureLoaded()
        return nativeStartSpectrum(fd, vid, pid, centerFreq, sampleRate, gainTenthDb, fftSize, fftRate, mode)
    }

    /**
     * ★★ b100 THE SAVED BENCHMARK, handed to the native side BEFORE a radio opens — the Airspy HF+ on firmware R6 picks
     * 1475 or 1024 kS/s from it (vibe_airspyhf_fw.h). Empty/absent = no verdict = 1024, the conservative rate, so a phone
     * that has never been measured is never left at 1475. Call it before [startSpectrum].
     */
    fun setBenchmarkResult(json: String?) {
        ensureLoaded()
        try { nativeSetBenchmarkResult(json ?: "") } catch (_: Throwable) { }
    }

    // RTL-TCP: IQ from an rtl_tcp server over the network (host:port) — no USB.
    fun startTcp(
        host: String, port: Int,
        centerFreq: Double, sampleRate: Double, gainTenthDb: Int,
        fftSize: Int, fftRate: Double, mode: String
    ): Int {
        ensureLoaded()
        return nativeStartTcp(host, port, centerFreq, sampleRate, gainTenthDb, fftSize, fftRate, mode)
    }

    fun stopSpectrum() {
        if (!loaded) return
        nativeStopSpectrum()
    }

    /** Stop and WAIT for the radio to be closed. The caller owns the USB connection and must
     *  not close it until this returns — see the note on nativeStopSpectrumSync. */
    fun stopSpectrumSync() {
        if (!loaded) return
        nativeStopSpectrumSync()
    }
    private external fun nativeStopSpectrumSync()

    // Hardware controls (no-ops if no session running). gainTenthDb < 0 = auto.
    fun setGain(gainTenthDb: Int) { if (loaded) nativeSetGain(gainTenthDb) }
    fun setPpm(ppm: Int) { if (loaded) nativeSetPpm(ppm) }
    fun setBiasTee(on: Boolean) { if (loaded) nativeSetBiasTee(on) }
    fun setAgc(on: Boolean) { if (loaded) nativeSetAgc(on) }
    fun setDirectSampling(mode: Int) { if (loaded) nativeSetDirectSampling(mode) }
    /** ★ Automatic direct sampling below a frequency (RTL), and an up/down-converter in front of the
     *  radio — the two front-end settings the Linux setup page had and the phone's server did not. */
    fun setAutoDirectSampling(on: Boolean, belowHz: Double) { if (loaded) nativeSetAutoDirectSampling(on, belowHz) }
    /** ★ The phone's battery, pushed from BatteryManager (see VibeServerBoot.startBatteryMonitor). */
    fun setBattery(level: Int, charging: Boolean) { if (loaded) nativeSetBattery(level, charging) }
    /** Owner policy: suspend the server at `pauseAt` % (0 = never), resume above `resumeAt` %. */
    fun setBatteryPolicy(pauseAt: Int, resumeAt: Int) { if (loaded) nativeSetBatteryPolicy(pauseAt, resumeAt) }
    fun setConverter(offsetHz: Double, inLoHz: Double, inHiHz: Double) { if (loaded) nativeSetConverter(offsetHz, inLoHz, inHiHz) }
    fun setSampleRate(rate: Double) { if (loaded) nativeSetSampleRate(rate) }
    fun setDeemphasis(tau: Double) { if (loaded) nativeSetDeemphasis(tau) }
    fun setSquelch(on: Boolean, db: Float) { if (loaded) nativeSetSquelch(on, db) }
    fun setNR(on: Boolean) { if (loaded) nativeSetNR(on) }
    fun setNotch(on: Boolean) { if (loaded) nativeSetNotch(on) }
    fun setStereoEnabled(on: Boolean) { if (loaded) nativeSetStereoEnabled(on) }
    fun setNrStrength(s: Float) { if (loaded) nativeSetNrStrength(s) }
    fun getNrCpu(): Float { return if (loaded) nativeGetNrCpu() else 0f }
    // ensureLoaded() FIRST: on Kiwi (and any network backend) the native lib is
    // never loaded by a local-hardware session, so without this the decoder sidecar
    // returned -1 and feedDecoderPcm no-op'd → decoders/spots produced no output.
    fun startDecoderService(): Int { ensureLoaded(); return if (loaded) nativeStartDecoderService() else -1 }
    fun feedDecoderPcm(b64: String, rate: Double) { if (loaded) nativeFeedDecoderPcm(b64, rate) }
    fun setDecoderFreq(hz: Double) { if (loaded) nativeSetDecoderFreq(hz) }
    fun getTunerGains(): IntArray { return if (loaded) nativeGetTunerGains() ?: IntArray(0) else IntArray(0) }

    // ── RTL-TCP server: the engine's front door (LocalSdrShim::startRtlTcpDoor) ──────────
    // Start the engine on the radio first (VibeServerBoot.applyAndStart), then open the door. "" = listening, else why not.
    fun startRtlTcpDoor(port: Int): String { ensureLoaded(); return if (loaded) nativeStartRtlTcpDoor(port) else "the native library did not load" }
    fun stopRtlTcpDoor() { if (loaded) nativeStopRtlTcpDoor() }
    fun getServerStatus(): String { return if (loaded) nativeGetServerStatus() else "{\"running\":false}" }
    fun getVibeServerStatus(): String { return if (loaded) nativeGetVibeServerStatus() else "{\"running\":false}" }
    /** ★ The server benchmark — see VibeBenchmark, which stops the radio first and calls this off the main
     *  thread. Blocks for a minute or two.
     *  ★★ V12 `ownRadio` = asked from LOCAL HARDWARE, where the engine's only listener is this app over loopback (see
     *     nativeRunBenchmark). False everywhere else — the server screen and Lite are unchanged. */
    fun runBenchmark(clipPath: String, adsbClipPath: String, decoderClipPath: String, uplinkKBps: Double,
                     ownRadio: Boolean = false): String =
        if (loaded) nativeRunBenchmark(clipPath, adsbClipPath, decoderClipPath, uplinkKBps, ownRadio) else ""
    fun getNetStatus(): String { return if (loaded) nativeGetNetStatus() else "{\"tcp\":false}" }
    /** ★ Live benchmark progress — {running, step, steps, label}. See nativeBenchProgress. */
    fun benchProgress(): String =
        if (loaded) nativeBenchProgress() else "{\"running\":false,\"step\":0,\"steps\":0,\"label\":\"\"}"
    private external fun nativeBenchProgress(): String

    fun startSpyServer(host: String, port: Int, centerFreq: Double, sampleRate: Double,
                       gainTenthDb: Int, fftSize: Int, fftRate: Double, mode: String): Int {
        ensureLoaded()
        return nativeStartSpyServer(host, port, centerFreq, sampleRate, gainTenthDb, fftSize, fftRate, mode)
    }
    private external fun nativeStartSpyServer(
        host: String, port: Int, centerFreq: Double, sampleRate: Double,
        gainTenthDb: Int, fftSize: Int, fftRate: Double, mode: String): Int

    /** Decode ONE Opus packet to interleaved int16. Null on any failure — the caller must
     *  DROP the frame rather than fall back to playing the bytes raw, which is the bug this
     *  exists to fix. The decoder is stateful and lives in native code across calls. */
    fun opusDecode(packet: ByteArray, rate: Int, channels: Int): ShortArray? {
        ensureLoaded(); return nativeOpusDecode(packet, rate, channels)
    }
    private external fun nativeOpusDecode(packet: ByteArray, rate: Int, channels: Int): ShortArray?

    /** ★★ V12 two servers: the SECOND server's Opus, on a decoder of its own (VibeDualAudio.kt). The decoder above
     *  carries the main server's state between packets — the other server's packets must never pass through it. */
    fun opusDecodeAux(packet: ByteArray, rate: Int, channels: Int): ShortArray? {
        ensureLoaded(); return nativeOpusDecodeAux(packet, rate, channels)
    }
    private external fun nativeOpusDecodeAux(packet: ByteArray, rate: Int, channels: Int): ShortArray?

    /** ★★★ V12 per-VFO recording: VFO `vfo`'s (0 A, 1 B) own stream, on a decoder of its own (VfoTrack). */
    fun opusDecodeVfo(vfo: Int, packet: ByteArray, rate: Int, channels: Int): ShortArray? {
        ensureLoaded(); return nativeOpusDecodeVfo(vfo, packet, rate, channels)
    }
    private external fun nativeOpusDecodeVfo(vfo: Int, packet: ByteArray, rate: Int, channels: Int): ShortArray?

    // ─── FULL MODE ────────────────────────────────────────────────────────────────────────
    //
    // ★★★ THE APP IS THE RADIO; THE CHILD PROCESS IS THE FRONT DOOR. Inverted relative to Linux,
    //     because the radio is opened by Kotlin through UsbManager and a child process cannot
    //     call UsbManager — so on the obvious arrangement the USB descriptor would have to cross
    //     a process boundary, which Android does not allow (all but 0/1/2 are closed).
    //     ▶ The front door owns no radio, so it never needs one. This process keeps the device
    //       and serves it exactly as Simple mode does; the `:frontdoor` service binds the public
    //       port and hands connections back here over a unix socket.
    //
    // ★★ Which side calls which is not interchangeable:
    //      THIS process   listenForHandoff() + setPathPrefix()
    //      :frontdoor     startFrontDoor()   + setHandoffRoute()

    // ── ★★★ ADVANCED MODE ────────────────────────────────────────────────────────────────
    //
    // ★★★ THE FRONT DOOR WAS REMOVED FROM ANDROID, DELIBERATELY. The phone serves ONE radio, and
    //     with one radio Simple mode already listens on exactly one port — so a door bought
    //     nothing and cost a second process Android is free to kill (Stuart, 2026-08-12: "so its
    //     not FULL if compared to those"; hence ADVANCED, which promises no parity it cannot
    //     deliver). Everything below is a property of THIS process. It all existed in the shim
    //     already and served the admin API; none of it was reachable from Kotlin, which is why a
    //     wiring gap looked like a missing feature.

    /** Show the management surface — listeners, blocking, history, countries. ★ It changes what
     *  the admin page DISPLAYS, not what is recorded: a private server still keeps its log and
     *  honours its bans, so turning this on later arrives with history already there. */
    fun setPublicSharing(on: Boolean) { ensureLoaded(); nativeSetPublicSharing(on) }
    private external fun nativeSetPublicSharing(on: Boolean)

    /** ★★ Where the ban list and connection log LIVE. Without these both work and then evaporate
     *  on restart — a ban that holds all evening and is gone by morning. */
    fun setAdminPaths(bansPath: String, logPath: String) { ensureLoaded(); nativeSetAdminPaths(bansPath, logPath) }
    private external fun nativeSetAdminPaths(bansPath: String, logPath: String)

    /** Reverse proxies whose X-Forwarded-For we believe. ★★★ Behind a tunnel with this unset,
     *  EVERY visitor arrives as 127.0.0.1 — which counts as the owner, silently switching off the
     *  session limit and leaving the ban list unable to tell two people apart. */
    fun setTrustedProxies(csv: String) { ensureLoaded(); nativeSetTrustedProxies(csv) }
    // ── Country and network lookup ────────────────────────────────────────────────────────────
    /** Point the lookups at the app's files dir, load any cache, and wire them into the shim. */
    fun geoInit(dir: String) { ensureLoaded(); nativeGeoInit(dir) }
    /** Is the data missing or older than `days`? */
    fun geoStale(days: Int): Boolean { ensureLoaded(); return nativeGeoStale(days) }
    /** The URLs to fetch, newline separated: ASN first (gzipped TSV), then the five registries. */
    fun geoSources(): String { ensureLoaded(); return nativeGeoSources() }
    /** Parse downloaded files (newline separated, same order). Returns "" or a problem summary. */
    fun geoIngest(paths: String): String { ensureLoaded(); return nativeGeoIngest(paths) }
    private external fun nativeGeoInit(dir: String)
    private external fun nativeGeoStale(days: Int): Boolean
    private external fun nativeGeoSources(): String
    private external fun nativeGeoIngest(paths: String): String

    // ── RadioDNS ──────────────────────────────────────────────────────────────────────────────
    /**
     * Wire up the broadcaster's own station logos, looked up by PI code.
     *
     * ★★★ ABSENT ON ANDROID UNTIL NOW, not broken: radiodns.cpp fetches through curl, which this
     *     platform does not have, so it was compiled into the daemon only and nothing here ever
     *     registered a logo handler. Every phone answered {} and the client fell back to matching
     *     the eight-character RDS name — the guessing game the feature exists to replace.
     * ★ `iso` is the receiver's country as a HINT for stations that transmit no ECC; it is tried
     *   first and the other candidates follow, so an empty one still works.
     */
    fun initRadioDns(dir: String, iso: String) { ensureLoaded(); nativeInitRadioDns(dir, iso) }
    private external fun nativeInitRadioDns(dir: String, iso: String)

    /** ★ The directory's shared secret — see dirProofFor() in the shim. */
    fun setDirectoryKey(key: String) { ensureLoaded(); nativeSetDirectoryKey(key) }
    private external fun nativeSetDirectoryKey(key: String)

    /** ★ One Airspy R2/Mini control — see nativeAirspyControl for why this exists at all. */
    fun airspyControl(field: String, value: Int) { ensureLoaded(); nativeAirspyControl(field, value) }
    private external fun nativeAirspyControl(field: String, value: Int)

    /** ★ Tell the engine what the dongle calls itself. Android opens by fd, so the engine cannot
     *  read the descriptor itself and every Android server reported a nameless radio. */
    fun setUsbModelName(name: String) { ensureLoaded(); nativeSetUsbModelName(name) }
    /** ★★★ Is the running engine waiting for its dongle to be handed back after a re-enumeration? See
     *  VibeServerRestore.recoverUsbIfNeeded. False when the library is not loaded (nothing is running). */
    fun usbNeedsFreshFd(): Boolean = loaded && nativeUsbNeedsFreshFd()
    /** ★★ Is the engine's USB handle dead, even while it is backing off between fresh-fd requests? See
     *  VibeServerRestore.recoverUsbIfNeeded — that quiet must never read as "the radio is back". */
    fun usbHandleDead(): Boolean = loaded && nativeUsbHandleDead()
    private external fun nativeUsbHandleDead(): Boolean
    /** Hand the engine a fresh fd for its dongle. It dups it; the caller keeps its UsbDeviceConnection. */
    fun adoptFreshUsbFd(fd: Int): Boolean = loaded && nativeAdoptFreshUsbFd(fd)
    private external fun nativeUsbNeedsFreshFd(): Boolean
    private external fun nativeAdoptFreshUsbFd(fd: Int): Boolean
    // ── ★★★ THE SDRplay RSP (OpenRSP embedded, 2026-10-22) — see VibeRsp.kt and sdrplay_source.h ──────────
    /** Where the app copied and checked the RSP firmware (filesDir/openrsp/firmware, holding own/). */
    fun rspSetFirmwareDir(dir: String) { ensureLoaded(); nativeRspSetFirmwareDir(dir) }
    /** API ≥ 26 and the driver library loaded. */
    fun rspSupported(): Boolean { ensureLoaded(); return nativeRspSupported() }
    /** Hand OpenRSP's service a UsbManager fd (it dups it). 0, or a negative errno. */
    fun rspAttach(fd: Int, deviceName: String): Int { ensureLoaded(); return nativeRspAttach(fd, deviceName) }
    /** The device left the bus (USB_DEVICE_DETACHED). No-op when nothing is loaded. */
    fun rspDetach(deviceName: String): Int = if (loaded) nativeRspDetach(deviceName) else -2
    private external fun nativeRspSetFirmwareDir(dir: String)
    private external fun nativeRspSupported(): Boolean
    private external fun nativeRspAttach(fd: Int, deviceName: String): Int
    private external fun nativeRspDetach(deviceName: String): Int

    // ── ★★★ AN ICOM, RECEIVE ONLY (docs/ICOM-SUPPORT-PLAN.md Phase 4) — see VibeIcom.kt and icom_source.h ──────────
    /** The owner's Icom settings for the next startSpectrum of an Icom's USB port (start() routes it to the Icom). */
    fun setIcomNext(baud: Int, civAddr: Int, ownerLock: Boolean, rfOpen: Boolean, scopeSpeed: Int, serial: String, powerOn: Boolean,
                    autoOff: Boolean = true, offDelayMin: Int = 5) {
        ensureLoaded(); nativeSetIcomNext(baud, civAddr, ownerLock, rfOpen, scopeSpeed, serial, powerOn, autoOff, offDelayMin)
    }
    /** One AudioRecord block, `frames` × `channels` int16 at the START of a DIRECT buffer. Dropped unless an Icom
     *  wants audio. No-op when nothing is loaded. */
    fun icomPushPcm(buf: java.nio.ByteBuffer, frames: Int, channels: Int, rate: Int) {
        if (loaded) nativeIcomPushPcm(buf, frames, channels, rate)
    }
    /** What the app knows about the radio's audio, for hwinfo (`audio`, `audioProblem`). */
    fun icomAudioState(describe: String, problem: String) { if (loaded) nativeIcomAudioState(describe, problem) }
    /** Is an Icom being served, wanting the app's audio? False when nothing is loaded. */
    fun icomAudioWanted(): Boolean = loaded && nativeIcomAudioWanted()
    /** The running Icom's hwinfo `radio` object as JSON, or "" (no Icom, or nothing loaded). */
    fun icomFacts(): String = if (loaded) nativeIcomFacts() else ""
    private external fun nativeSetIcomNext(baud: Int, civAddr: Int, ownerLock: Boolean, rfOpen: Boolean, scopeSpeed: Int, serial: String, powerOn: Boolean,
                                          autoOff: Boolean, offDelayMin: Int)
    private external fun nativeIcomPushPcm(buf: java.nio.ByteBuffer, frames: Int, channels: Int, rate: Int)
    private external fun nativeIcomAudioState(describe: String, problem: String)
    private external fun nativeIcomAudioWanted(): Boolean
    private external fun nativeIcomFacts(): String

    // ── ★★ b104 A TEF6686 — see VibeTef.kt and tef_source.h. Its audio uses the Icom's push calls above (stereo). ──
    /** The owner's TEF settings for the next startSpectrum of a TEF's USB serial chip (start() routes it to the TEF). */
    fun setTefNext(deemphUs: Int, agc: Int, ownerLock: Boolean) { ensureLoaded(); nativeSetTefNext(deemphUs, agc, ownerLock) }
    /** The running TEF's hwinfo `radio` object as JSON, or "" (no TEF, or nothing loaded). */
    fun tefFacts(): String = if (loaded) nativeTefFacts() else ""
    private external fun nativeSetTefNext(deemphUs: Int, agc: Int, ownerLock: Boolean)
    private external fun nativeTefFacts(): String

    /** ★★ The radio attached again: the fresh-fd back-off left by the OLD device instance is spent. */
    fun usbRadioAttached() { if (loaded) nativeUsbRadioAttached() }
    private external fun nativeUsbRadioAttached()
    /** ★★★ Keep radio alive — the engine's half (never release while serving). See VibeServerRestore.keepRadioAlive. */
    fun setKeepRadioAlive(on: Boolean) { ensureLoaded(); nativeSetKeepRadioAlive(on) }
    private external fun nativeSetKeepRadioAlive(on: Boolean)
    /** ★★★ The gone-radio verdicts — vibe_usb_recovery.h, ONE copy, tested in C++. See VibeServerRestore. */
    fun giveUpOnGoneRadio(stamped: Boolean, goneMs: Long, keepAlive: Boolean): Boolean {
        ensureLoaded(); return nativeGiveUpOnGoneRadio(stamped, goneMs, keepAlive)
    }
    private external fun nativeGiveUpOnGoneRadio(stamped: Boolean, goneMs: Long, keepAlive: Boolean): Boolean
    fun holdCpuAwake(stamped: Boolean, goneMs: Long): Boolean { ensureLoaded(); return nativeHoldCpuAwake(stamped, goneMs) }
    private external fun nativeHoldCpuAwake(stamped: Boolean, goneMs: Long): Boolean
    private external fun nativeSetUsbModelName(name: String)
    private external fun nativeSetTrustedProxies(csv: String)

    /** ★ One radio per address, or several — see the JNI note. Default true (refuse). */
    fun setOneRadioPerIp(on: Boolean) { ensureLoaded(); nativeSetOneRadioPerIp(on) }
    private external fun nativeSetOneRadioPerIp(on: Boolean)
    fun setMaxRadiosPerIp(cap: Int) { ensureLoaded(); nativeSetMaxRadiosPerIp(cap) }
    private external fun nativeSetMaxRadiosPerIp(cap: Int)

    /** How many listeners may share this radio at once. 1 = the single-occupant server. */
    fun setMaxUsers(n: Int) { ensureLoaded(); nativeSetMaxUsers(n) }
    private external fun nativeSetMaxUsers(n: Int)

    /** Where listeners may tune. Empty allow = anywhere it can hear; block always wins. */
    fun setTuneLimits(allowCsv: String, blockCsv: String) { ensureLoaded(); nativeSetTuneLimits(allowCsv, blockCsv) }
    private external fun nativeSetTuneLimits(allowCsv: String, blockCsv: String)

    /** The rate switch — "change the sample rate when a mode needs it" (DAB 2.048, ADS-B 2.4; config key dabRateBoost),
     *  ADS-B at 2.56 MS/s on an RTL (adsb256), ISM at 2.56 MS/s on an RTL (ism256, V12), and the modes/decoders
     *  switched off. */
    fun setDabPolicy(rateBoost: Boolean, adsb256: Boolean, ism256: Boolean, blockedCsv: String) {
        ensureLoaded(); nativeSetDabPolicy(rateBoost, adsb256, ism256, blockedCsv)
    }
    private external fun nativeSetDabPolicy(rateBoost: Boolean, adsb256: Boolean, ism256: Boolean, blockedCsv: String)
    /** ★★★ A radio that fell over at a rate a mode boosted to (vibe_rate_guard.h) — <base>.json / <base>.marker in the
     *  files dir. Set BEFORE setDabPolicy (VibeServerBoot): a run that died there turns the rate switch off. */
    fun setRateGuardBase(base: String) { ensureLoaded(); nativeSetRateGuardBase(base) }
    fun rateGuardJson(): String { ensureLoaded(); return nativeRateGuardJson() }
    fun rateGuardClear() { ensureLoaded(); nativeRateGuardClear() }
    private external fun nativeSetRateGuardBase(base: String)
    private external fun nativeRateGuardJson(): String
    private external fun nativeRateGuardClear()
    /** ★★ Where a NEW session starts (Hz + demodulator). hz <= 0 / "" = no landing. */
    fun setVibeServerLanding(hz: Double, mode: String) { ensureLoaded(); nativeSetVibeServerLanding(hz, mode) }
    private external fun nativeSetVibeServerLanding(hz: Double, mode: String)
    /** ★★★ A DAB station as the landing: block index into Band III (-1 = none) and the SId (0 = block only). */
    fun setVibeServerLandingDab(channel: Int, sid: Int) { ensureLoaded(); nativeSetVibeServerLandingDab(channel, sid) }
    private external fun nativeSetVibeServerLandingDab(channel: Int, sid: Int)
    /** ★★ V12: ADS-B as the landing (the map as the first view), and keep it running with nobody connected. */
    fun setVibeServerLandingAdsb(land: Boolean, keepRunning: Boolean) { ensureLoaded(); nativeSetVibeServerLandingAdsb(land, keepRunning) }
    private external fun nativeSetVibeServerLandingAdsb(land: Boolean, keepRunning: Boolean)
    /** ★ The radio's display name ("SDR display name"); "" = the name from the USB port. */
    /** ★★ The owner's Broadcast FM defaults and REMEMBER / RETURN: the config JSON (its fm* keys). */
    fun setVibeServerFmDefaults(json: String) { ensureLoaded(); nativeSetVibeServerFmDefaults(json) }
    private external fun nativeSetVibeServerFmDefaults(json: String)
    fun setRadioLabel(name: String) { ensureLoaded(); nativeSetRadioLabel(name) }
    private external fun nativeSetRadioLabel(name: String)
    /** ★ The Band III block list, from the receiver's own table: `[{"name":"5A","hz":…},…]`. */
    fun dabBlocksJson(): String { ensureLoaded(); return nativeDabBlocksJson() }
    private external fun nativeDabBlocksJson(): String
    /** ★★ Where the multiplex (and station) this receiver was left on is kept, so DAB survives a
     *  restart on Android as it does on Linux. Reads it back into the engine and registers the
     *  engine's persist handler for the pair. Call before the radio starts. */
    fun setDabMemoryPath(path: String) { ensureLoaded(); nativeSetDabMemoryPath(path) }
    private external fun nativeSetDabMemoryPath(path: String)
    /** ★ DAB whole-multiplex label scan: -1 build default (off on Lite), 0 off, 1 on. */
    fun setDabScanLabels(mode: Int) { ensureLoaded(); nativeSetDabScanLabels(mode) }
    private external fun nativeSetDabScanLabels(mode: Int)
    /** ★ Raw IQ out: 0 off, 1 local only, 2 local + public; max 0 = this phone's default (1). */
    fun setRawIq(mode: Int, max: Int, lanMaxHz: Int = 0) { ensureLoaded(); nativeSetRawIq(mode, max, lanMaxHz) }
    private external fun nativeSetRawIq(mode: Int, max: Int, lanMaxHz: Int)
    /** ★ Decoders at once on this server (RTTY, WEFAX, SSTV, time, FT8); 0 = this device's default. */
    fun setDecoderMax(max: Int) { ensureLoaded(); nativeSetDecoderMax(max) }
    private external fun nativeSetDecoderMax(max: Int)
    /** ★ V12 the RTTY skimmer's search workers (vibeserver.json "rttySkimWorkers"); 0 = this device's default. */
    fun setRttySkimWorkers(n: Int) { ensureLoaded(); nativeSetRttySkimWorkers(n) }
    private external fun nativeSetRttySkimWorkers(n: Int)
    fun setNbWide(mode: Int) { ensureLoaded(); nativeSetNbWide(mode) }
    private external fun nativeSetNbWide(mode: Int)
    /** ★★ V12 VFO A/B — may listeners add a VFO B (default on)? */
    fun setVfoB(on: Boolean) { ensureLoaded(); nativeSetVfoB(on) }
    private external fun nativeSetVfoB(on: Boolean)
    /** ★★ V12 BACKGROUND DECODING — this radio's profiles (RadioConfig::bgDecode's JSON, "" = none). Live: the engine's
     *  tick picks it up within two seconds. @return "" when applied, else the reason (the previous settings stay). */
    fun setBackgroundDecoding(json: String): String { ensureLoaded(); return nativeSetBackgroundDecoding(json) }
    private external fun nativeSetBackgroundDecoding(json: String): String
    /** ★★★ V12 THE IDLE DX SCANNER — this radio's settings (RadioConfig::dxScan's JSON, "" = off). Live. "" = applied,
     *  else why not. */
    fun setDxScan(json: String): String { ensureLoaded(); return nativeSetDxScan(json) }
    private external fun nativeSetDxScan(json: String): String
    /** ★★ V12 beta96 SHARE ADS-B WITH FLIGHT TRACKERS — RadioConfig::adsbFeed's JSON ("" = off): the local Beast server and
     *  the push feeds (vibe_beast.h). Live. "" = applied, else why not (the old settings stay). */
    fun setAdsbFeed(json: String): String { ensureLoaded(); return nativeSetAdsbFeed(json) }
    private external fun nativeSetAdsbFeed(json: String): String
    /** ★★ V12 beta96 SERVER-LEVEL AIRCRAFT FEED SOURCES — ServerConfig::aircraftFeeds' JSON list ("" = none): another receiver's
     *  Beast or BaseStation output into this server's shared aircraft table (vibe_feeds.h). Live. "" = applied, else why not. */
    fun setAircraftFeeds(json: String): String { ensureLoaded(); return nativeSetAircraftFeeds(json) }
    private external fun nativeSetAircraftFeeds(json: String): String
    /** ★★ beta96 follow-up: TEST / FIND a feed before it is saved (vibe_feed_test.h). {"src":{…}} or {"find":"host"} → JSON.
     *  Blocks up to ~6 s — call it from a worker thread. */
    fun feedTest(json: String): String { ensureLoaded(); return nativeFeedTest(json) }
    private external fun nativeFeedTest(json: String): String
    /** ★★ V12 beta96 the standalone AIR & SEA map's limits: viewers at once (0 = no limit), minutes each (0 = none). Live. */
    fun setAirSeaViewers(maxViewers: Int, minutes: Int) { ensureLoaded(); nativeSetAirSeaViewers(maxViewers, minutes) }
    private external fun nativeSetAirSeaViewers(maxViewers: Int, minutes: Int)
    /** ★★ b101 LIVE NOW's limit (vibe_gallery_live.h): how many may watch a gallery item being received at once (0 = no limit). */
    fun setGalleryLiveViewers(maxViewers: Int) { ensureLoaded(); nativeSetGalleryLiveViewers(maxViewers) }
    private external fun nativeSetGalleryLiveViewers(maxViewers: Int)
    /** ★★★ b101 (audit 12-05) the owner's heat rule — Setup › CPU "Reduce Decoder Load when system gets warm" (default
     *  OFF, 90 °C); live. heatSource(): what it reads here — "sensor" (°C), "status" (Android's thermal status), "none". */
    fun setHeatRule(on: Boolean, atC: Int) { ensureLoaded(); nativeSetHeatRule(on, atC) }
    private external fun nativeSetHeatRule(on: Boolean, atC: Int)
    fun heatSource(): String { ensureLoaded(); return nativeHeatSource() }
    private external fun nativeHeatSource(): String
    /** ★★★ b101-setup-parity the Setup page's controls that had no hook on Android: Hide DC spike (display only, live; default
     *  ON), a shared dial's per-listener extras (default ON), DAB own station per listener (-1 the benchmark's rule, 0, 1). */
    fun setDcSpikeRepair(on: Boolean) { ensureLoaded(); nativeSetDcSpikeRepair(on) }
    private external fun nativeSetDcSpikeRepair(on: Boolean)
    fun setSharedExtras(on: Boolean) { ensureLoaded(); nativeSetSharedExtras(on) }
    private external fun nativeSetSharedExtras(on: Boolean)
    fun setDabOwnStation(mode: Int) { ensureLoaded(); nativeSetDabOwnStation(mode) }
    private external fun nativeSetDabOwnStation(mode: Int)
    /** ★★★ b101-setup-parity Decode everything in range's plan (GET /vibeserver/bgplan's body) with no server running — the
     *  phone's own screen. lat/lon NaN = the server's place as last set. */
    fun bgPlan(centre: Double, rate: Double, skip: String, lat: Double, lon: Double): String { ensureLoaded(); return nativeBgPlan(centre, rate, skip, lat, lon) }
    private external fun nativeBgPlan(centre: Double, rate: Double, skip: String, lat: Double, lon: Double): String
    /** ★★★ …and where its DX log lives (written every ~5 min when changed, and at shutdown). */
    fun setDxLogFile(path: String) { ensureLoaded(); nativeSetDxLogFile(path) }
    private external fun nativeSetDxLogFile(path: String)
    /** ★★ V12 THE GALLERY — its directory, the owner's size in MB (0 keeps nothing), may everyone see it, are listeners'
     *  own decodes kept; the radio's label on each item and its serial kept OUT of them. */
    fun setGallery(dir: String, limitMb: Double, publicRead: Boolean, saveLive: Boolean, label: String, serial: String) {
        ensureLoaded(); nativeSetGallery(dir, limitMb, publicRead, saveLive, label, serial)
    }
    private external fun nativeSetGallery(dir: String, limitMb: Double, publicRead: Boolean, saveLive: Boolean,
                                          label: String, serial: String)
    /** ★★ V12 beta94 THE COMMUNITY MAP (vibe_community.h): the owner's switch — off by default. Live. */
    fun setCommunityMap(on: Boolean) { ensureLoaded(); nativeSetCommunityMap(on) }
    private external fun nativeSetCommunityMap(on: Boolean)
    /** ★★ V12 beta98 MAPS AND GALLERY ON THE LANDING SCREEN / THE DIRECTORY (vibe_landing_viewers.h): "off" | "maps" |
     *  "maps+gallery", and "landing" | "landing+directory". Live. */
    /** ★★★ "Other servers I host": the owner's links to their other SDR servers, a JSON list as text ("" = none). */
    fun setOtherServers(list: String) { ensureLoaded(); nativeSetOtherServers(list) }
    fun setLandingLinks(what: String, where: String) { ensureLoaded(); nativeSetLandingLinks(what, where) }
    private external fun nativeSetOtherServers(list: String)
    private external fun nativeSetLandingLinks(what: String, where: String)
    fun setCommunityModesOff(csv: String) { ensureLoaded(); nativeSetCommunityModesOff(csv) }
    private external fun nativeSetCommunityModesOff(csv: String)
    /** ★★ V12 beta90 PSK REPORTER (vibe_spot_report.h): the owner's switch, the receiver callsign (required), the
     *  server's position (NaN = none; the grid is worked out from it), the antenna text ("" = the radio's port name from
     *  antennaNames), and the second switch "Also send WSPR spots to WSPRnet". Live. */
    fun setSpotReporting(on: Boolean, callsign: String, lat: Double, lon: Double, antenna: String, antennaNames: String, wsprnet: Boolean,
                         wsprCall: String = "",   // ★ WSPRnet's own callsign ("" = the PSK Reporter name when it is a callsign)
                         stats: Boolean = false) {   // ★★ 12-10 PSK Reporter's own 24 h totals, hourly (pskrStatsOn)
        ensureLoaded(); nativeSetSpotReporting(on, callsign, lat, lon, antenna, antennaNames, wsprnet, wsprCall, stats)
    }
    private external fun nativeSetSpotReporting(on: Boolean, callsign: String, lat: Double, lon: Double, antenna: String,
                                                antennaNames: String, wsprnet: Boolean, wsprCall: String, stats: Boolean)
    /** ★★ V12 beta90 DMR ID → CALLSIGN (vibe_dmr_id.h): look new DMR IDs up at RadioID.net (through VibeHttp). OFF by default. */
    fun setDmrIdLookup(on: Boolean) { ensureLoaded(); nativeSetDmrIdLookup(on) }
    private external fun nativeSetDmrIdLookup(on: Boolean)
    /** ★★ V12 what the background-decoding editor may offer — the engine's own decoder table, ISM ids, Band list, slots. */
    fun backgroundCaps(): String { ensureLoaded(); return nativeBackgroundCaps() }
    private external fun nativeBackgroundCaps(): String
    /** ★★★ V12 what this radio can do (vibe_radio_caps.h): its modes, decoders and the settings that mean anything on it —
     *  the Setup page's answer, so the server screen hides exactly what that page hides. Pure: nothing is opened. */
    fun radioCapsFor(driver: String, model: String, autoDs: Boolean, directSampling: Int,
                     convOffsetHz: Double, convLoHz: Double, convHiHz: Double): String {
        ensureLoaded(); return nativeRadioCapsFor(driver, model, autoDs, directSampling, convOffsetHz, convLoHz, convHiHz)
    }
    private external fun nativeRadioCapsFor(driver: String, model: String, autoDs: Boolean, directSampling: Int,
                                            convOffsetHz: Double, convLoHz: Double, convHiHz: Double): String
    /** ★★ V12 the Setup page's save rule for background decoding: "" = good, else the engine's sentence. */
    fun validateBackgroundDecoding(json: String, rate: Double, slotCap: Int, lockCentre: Double,
                                   ismOk: Boolean, ndbOk: Boolean, aisOk: Boolean): String {
        ensureLoaded(); return nativeValidateBackgroundDecoding(json, rate, slotCap, lockCentre, ismOk, ndbOk, aisOk)
    }
    private external fun nativeValidateBackgroundDecoding(json: String, rate: Double, slotCap: Int, lockCentre: Double,
                                                          ismOk: Boolean, ndbOk: Boolean, aisOk: Boolean): String
    /** ★★ V12 VibeAGC for SDRplay: 0 automatic (on with OpenRSP), 1 on, 2 off. */
    fun setRspVibeAgc(choice: Int) { ensureLoaded(); nativeSetRspVibeAgc(choice) }
    /** ★★ The Setup page's SDRplay card, at start-up — see nativeSetRspFrontEnd. */
    fun setRspFrontEnd(rfNotch: Boolean, dabNotch: Boolean, autoNotch: Boolean, userNotch: Boolean, amNotch: Boolean,
                       hdr: Boolean, extRef: Boolean, dabDecim: Boolean, rfAgc: Boolean, dabAgcOverride: Boolean,
                       dabAgcTarget: Int, agcSet: Int, agcSetLock: Boolean) {
        ensureLoaded()
        nativeSetRspFrontEnd(rfNotch, dabNotch, autoNotch, userNotch, amNotch, hdr, extRef, dabDecim, rfAgc,
                             dabAgcOverride, dabAgcTarget, agcSet, agcSetLock)
    }
    private external fun nativeSetRspFrontEnd(rfNotch: Boolean, dabNotch: Boolean, autoNotch: Boolean, userNotch: Boolean,
                                              amNotch: Boolean, hdr: Boolean, extRef: Boolean, dabDecim: Boolean,
                                              rfAgc: Boolean, dabAgcOverride: Boolean, dabAgcTarget: Int, agcSet: Int,
                                              agcSetLock: Boolean)
    /** ★★ The Airspy HF+'s calibration, parts per billion (0 = none — the radio's own). */
    fun setAhfPpb(ppb: Int) { ensureLoaded(); nativeSetAhfPpb(ppb) }
    private external fun nativeSetAhfPpb(ppb: Int)
    private external fun nativeSetRspVibeAgc(choice: Int)

    /** Per-band gain ceilings, the gain to return to when everyone leaves (-1 = leave alone), and
     *  an AGC lock. ★ Ceilings are enforced on SET, on RETUNE INTO a capped band, at START and at
     *  the idle park — a cap applied at only one of those is one a listener can walk around. */
    /** ★ ifCsv: per-band IF ceilings in kHz ("fm:1200"). Passed with the gain ceilings
     *  deliberately — same kind of rule, applied together, so neither can be forgotten. */
    fun setGainLimits(csv: String, restGain: Int, agcLock: Boolean, ifCsv: String = "") {
        ensureLoaded(); nativeSetGainLimits(csv, restGain, agcLock, ifCsv)
    }
    /** The ceilings become the SETTING, the HackRF's per-band LNA/VGA split, and a PINNED sample
     *  rate. See the JNI note — kept apart from setGainLimits deliberately. */
    /** ★ curves: the Airspy R2 / Mini's preset curve per limited band ("fm:1" = Sensitivity). */
    fun setGainLock(locks: String, splits: String, rateLock: Boolean, curves: String = "") {
        ensureLoaded(); nativeSetGainLock(locks, splits, rateLock, curves)
    }
    /** RTL only: overload protection (for a manual gain) and the AGC (the whole tuner range). */
    fun setGainAutomation(overloadProtect: Boolean, agc: Boolean) { ensureLoaded(); nativeSetGainAutomation(overloadProtect, agc) }
    /** ★ The tuner IF filter following the zoom — RTL only, and only meaningful free-tuning. */
    fun setTunerBwAuto(on: Boolean) { ensureLoaded(); nativeSetTunerBwAuto(on) }
    /** ★ "VibeSDR 10.5 for Android" — the WRAPPER, reported beside the engine's own version. */
    fun setServerHost(label: String) { ensureLoaded(); nativeSetServerHost(label) }
    private external fun nativeSetGainLimits(csv: String, restGain: Int, agcLock: Boolean, ifCsv: String)
    private external fun nativeSetGainLock(locks: String, splits: String, rateLock: Boolean, curves: String)
    private external fun nativeSetGainAutomation(overloadProtect: Boolean, agc: Boolean)
    private external fun nativeSetTunerBwAuto(on: Boolean)
    private external fun nativeSetServerHost(label: String)

    /** The radio's REAL gain ladder + the RSP's RF position count, for the limiter's slider. */
    fun gainStepsJson(): String { ensureLoaded(); return nativeGainStepsJson() }
    private external fun nativeGainStepsJson(): String

    /** The server's own band list, so the phone's limiter uses the edges the server enforces. */
    fun bandsJson(): String { ensureLoaded(); return nativeBandsJson() }
    private external fun nativeBandsJson(): String
    /** ★ V12 the region defaults of the decoder switches — see LocalSdrShim::regionDefaultsJson. */
    fun regionDefaultsJson(): String { ensureLoaded(); return nativeRegionDefaultsJson() }
    private external fun nativeRegionDefaultsJson(): String

    /** VibeServer: serve the shim's spectrum/audio WS on the LAN, not just loopback.
     *  Call before startSpectrum(). */
    fun setServeOnLan(on: Boolean) { ensureLoaded(); nativeSetServeOnLan(on) }
    private external fun nativeSetServeOnLan(on: Boolean)
    // VibeServer PIN (empty = open access) + compatibility limits + audio codec.
    fun setVibeServerAuth(secret: String) { ensureLoaded(); nativeSetVibeServerAuth(secret) }
    fun setVibeServerLimits(maxBwHz: Double, maxFftRate: Double) { ensureLoaded(); nativeSetVibeServerLimits(maxBwHz, maxFftRate) }
    /** Admin password — gates CONTROL (bias-T, direct sampling, calibration), not access.
     *  Empty = nothing protected. Independent of the listening PIN. */
    fun setVibeServerAdminSecret(secret: String) { ensureLoaded(); nativeSetVibeServerAdminSecret(secret) }
    /** 0 = off, 1 = listener's choice, 2 = compatibility fallback only. Loopback is exempt. */
    fun setVibeServerUncompressedAudio(mode: Int) { ensureLoaded(); nativeSetVibeServerUncompressedAudio(mode) }
    /** Per-listener time limit, minutes. 0 = unlimited. Loopback + admin sessions exempt. */
    fun setVibeServerSessionLimit(minutes: Int) { ensureLoaded(); nativeSetVibeServerSessionLimit(minutes) }
    fun setVibeServerCompressAudio(on: Boolean) { ensureLoaded(); nativeSetVibeServerCompressAudio(on) }
    /** Serve the browser client at GET /. Off = app-only: a browser gets 403. */
    fun setVibeServerWebEnabled(on: Boolean) { ensureLoaded(); nativeSetVibeServerWebEnabled(on) }
    /** ★★★ beta96 VibeServer Simple: the engine refuses clients that are not on the home network. */
    fun setVibeServerLanOnly(on: Boolean) { ensureLoaded(); nativeSetVibeServerLanOnly(on) }
    /** Pin the capture rate (Hz). 0 = client-controlled. */
    fun setVibeServerLockedRate(rate: Double) { ensureLoaded(); nativeSetVibeServerLockedRate(rate) }

    // ── The rest of the server's settings, one radio at a time ────────────────────────────────
    // ★★★ ALL OF THESE ALREADY WORKED IN THE ENGINE and were reachable only from the desktop
    //     binary. The phone runs the same server; it simply had no way to ask.

    /** The time limit is a GUARANTEE, not a deadline: kept past its time until somebody waits. */
    fun setVibeServerSessionLimitSoft(soft: Boolean) { ensureLoaded(); nativeSetVibeServerSessionLimitSoft(soft) }
    /** Ask before tuning: on a shared dial with company, a newcomer asks in chat before the dial is theirs. */
    fun setVibeServerAskBeforeTuning(on: Boolean) { ensureLoaded(); nativeSetVibeServerAskBeforeTuning(on) }
    /** Minutes with no interaction before a listener is asked, then released. 0 = off. */
    fun setVibeServerIdleKick(minutes: Int) { ensureLoaded(); nativeSetVibeServerIdleKick(minutes) }
    /** The aerial on this radio, its icon, and the machine's standing landing-screen message. */
    fun setVibeServerLandingInfo(antenna: String, icon: String, message: String,
                                 linkUrl: String, linkLabel: String) {
        ensureLoaded(); nativeSetVibeServerLandingInfo(antenna, icon, message, linkUrl, linkLabel)
    }
    /** ★ The external antenna switch (2026-10-09): the switch JSON (empty = none), the per-band aerial list (antenna names)
     *  and the owner's lock. See LocalSdrShim::setAntennaSwitch. */
    fun setAntennaSwitch(json: String, map: String, locked: Boolean) { ensureLoaded(); nativeSetAntennaSwitch(json, map, locked) }
    /** ★ "Search for switch…" — BLOCKING for a few seconds; call it off the main thread. Returns the shim's JSON. */
    fun antSwitchSearch(host: String, port: Int): String { ensureLoaded(); return nativeAntSwitchSearch(host, port) }
    /** ★ What the aerial covers / filters fitted — the shared text format (utils/antennaBands.ts). */
    fun setAntennaBands(ranges: String, filters: String) { ensureLoaded(); nativeSetAntennaBands(ranges, filters) }
    /** ★ V12 the owner's names for the radio's own antenna ports — a JSON object keyed by port ("" = none). */
    fun setAntennaPortNames(json: String) { ensureLoaded(); nativeSetAntennaPortNames(json) }
    /** ★ b101 each port's coverage + preference + the auto toggle (vibe_antenna_ports.h) — live, cleaned in the engine. */
    fun setAntennaPorts(json: String) { ensureLoaded(); nativeSetAntennaPorts(json) }
    /** ★ V12 the running radio's hwinfo `radio` JSON ("" when not serving) — never loads the library just to ask. */
    fun radioCaps(): String = if (loaded) nativeRadioCaps() else ""
    /** Pin the CENTRE (Hz) — the captured window everyone shares. 0 = follows the listener. */
    fun setVibeServerLockedCentre(hz: Double) { ensureLoaded(); nativeSetVibeServerLockedCentre(hz) }
    /** Real bins at deep zoom instead of interpolation. Without it a shared radio goes blocky. */
    fun setVibeServerZoomSpectrum(on: Boolean) { ensureLoaded(); nativeSetVibeServerZoomSpectrum(on) }
    /** Does this radio draw the landing page's 24-hour spectrogram? */
    fun setVibeServerSpectrogram(on: Boolean) { ensureLoaded(); nativeSetVibeServerSpectrogram(on) }
    /** The spectrum slowdown when nobody is looking. CPU and uplink, not the radio. */
    /** Seconds after the last listener before the capture parks. The device stays CLAIMED. */
    fun setVibeServerIdleGrace(sec: Double) { ensureLoaded(); nativeSetVibeServerIdleGrace(sec) }
    /** ★★★ b101 never park the capture with nobody listening — see LocalSdrShim::setVibeServerAlwaysOn. */
    fun setVibeServerAlwaysOn(on: Boolean) { ensureLoaded(); nativeSetVibeServerAlwaysOn(on) }
    private external fun nativeSetVibeServerWebEnabled(on: Boolean)
    private external fun nativeSetVibeServerLanOnly(on: Boolean)
    private external fun nativeSetVibeServerLockedRate(rate: Double)
    /** Station list (JSON array) served at GET /stations for the web client's
     *  search. The app supplies it — it already downloads + caches EiBi, and a
     *  browser can't fetch eibispace.de itself (that host sends no CORS headers). */
    fun setStationsJson(json: String) { ensureLoaded(); nativeSetStationsJson(json) }
    /** Receiver coarse location, served at GET /location. */
    fun setLocationJson(json: String) { ensureLoaded(); nativeSetLocationJson(json) }
    /** ★★ beta94 Local Hardware: this phone's position (grid-square centre) for the SATELLITE engine only — never published
     *  (LocalSdrShim::setSatObserver). have = false clears it. The owner's server location, when set, wins in the engine. */
    fun setSatObserver(have: Boolean, lat: Double, lon: Double) { ensureLoaded(); nativeSetSatObserver(have, lat, lon) }
    /** Learned RDS station bookmarks (served at GET /bookmarks). The shim learns them
     *  from RDS; the app persists them across restarts. */
    fun setBookmarksJson(json: String) { ensureLoaded(); nativeSetBookmarksJson(json) }
    fun getBookmarksJson(): String { return if (loaded) nativeGetBookmarksJson() else "[]" }
    private external fun nativeSetBookmarksJson(json: String)
    private external fun nativeGetBookmarksJson(): String
    /** Empty the server's learned + saved bookmarks. */
    fun clearBookmarks() { if (loaded) nativeClearBookmarks() }
    private external fun nativeClearBookmarks()
    /** File the shim persists bookmarks to (it saves on every change, no JS involved). */
    fun setBookmarksPath(path: String) { ensureLoaded(); nativeSetBookmarksPath(path) }
    private external fun nativeSetBookmarksPath(path: String)
    /** mDNS hostname responder — serve "<host>.local". Renames itself on a clash. */
    fun startMdns(host: String, ipv4: String) { ensureLoaded(); nativeStartMdns(host, ipv4) }
    fun stopMdns() { if (loaded) nativeStopMdns() }
    /** The hostname actually taken (vibesdr-2 if vibesdr was already in use). */
    fun mdnsHostname(): String = if (loaded) nativeMdnsHostname() else ""
    // ★★★ beta96 "Set up on another device" — the one-time setup code (vibe_setup_code.h); first-time setup only.
    fun setupCodeIssue(): String { ensureLoaded(); return if (loaded) nativeSetupCodeIssue() else "" }
    fun setupCodeCancel() { if (loaded) nativeSetupCodeCancel() }
    fun setupCodeState(): String = if (loaded) nativeSetupCodeState() else "{}"
    private external fun nativeSetupCodeIssue(): String
    private external fun nativeSetupCodeCancel()
    private external fun nativeSetupCodeState(): String
    private external fun nativeStartMdns(host: String, ipv4: String)
    private external fun nativeStopMdns()
    private external fun nativeMdnsHostname(): String
    private external fun nativeSetVibeServerAuth(secret: String)
    private external fun nativeSetVibeServerLimits(maxBwHz: Double, maxFftRate: Double)
    private external fun nativeSetVibeServerCompressAudio(on: Boolean)
    private external fun nativeSetVibeServerAdminSecret(secret: String)
    private external fun nativeSetVibeServerUncompressedAudio(mode: Int)
    private external fun nativeSetVibeServerSessionLimit(minutes: Int)
    private external fun nativeSetVibeServerSessionLimitSoft(soft: Boolean)
    private external fun nativeSetVibeServerAskBeforeTuning(on: Boolean)
    private external fun nativeSetVibeServerIdleKick(minutes: Int)
    private external fun nativeSetAntennaSwitch(json: String, map: String, locked: Boolean)
    private external fun nativeAntSwitchSearch(host: String, port: Int): String
    private external fun nativeSetAntennaBands(ranges: String, filters: String)
    private external fun nativeSetAntennaPortNames(json: String)
    private external fun nativeSetAntennaPorts(json: String)
    private external fun nativeRadioCaps(): String
    private external fun nativeSetVibeServerLandingInfo(antenna: String, icon: String, message: String,
                                                        linkUrl: String, linkLabel: String)
    private external fun nativeSetVibeServerLockedCentre(hz: Double)
    private external fun nativeSetVibeServerZoomSpectrum(on: Boolean)
    private external fun nativeSetVibeServerSpectrogram(on: Boolean)
    private external fun nativeSetVibeServerIdleGrace(sec: Double)
    private external fun nativeSetVibeServerAlwaysOn(on: Boolean)
    private external fun nativeSetStationsJson(json: String)
    private external fun nativeSetLocationJson(json: String)
    private external fun nativeSetSatObserver(have: Boolean, lat: Double, lon: Double)

    private external fun nativeGetNetStatus(): String
    private external fun nativeHello(): String
    private external fun nativeProbeRtl(fd: Int, vid: Int, pid: Int): String
    private external fun nativeStartSpectrum(
        fd: Int, vid: Int, pid: Int,
        centerFreq: Double, sampleRate: Double, gainTenthDb: Int,
        fftSize: Int, fftRate: Double, mode: String
    ): Int
    private external fun nativeStartTcp(
        host: String, port: Int,
        centerFreq: Double, sampleRate: Double, gainTenthDb: Int,
        fftSize: Int, fftRate: Double, mode: String
    ): Int
    private external fun nativeStopSpectrum()
    private external fun nativeSetGain(gainTenthDb: Int)
    private external fun nativeSetPpm(ppm: Int)
    private external fun nativeSetBiasTee(on: Boolean)
    private external fun nativeSetAgc(on: Boolean)
    private external fun nativeSetDirectSampling(mode: Int)
    private external fun nativeSetAutoDirectSampling(on: Boolean, belowHz: Double)
    private external fun nativeSetBattery(level: Int, charging: Boolean)
    private external fun nativeSetBatteryPolicy(pauseAt: Int, resumeAt: Int)
    private external fun nativeSetConverter(offsetHz: Double, inLoHz: Double, inHiHz: Double)
    private external fun nativeSetSampleRate(rate: Double)
    private external fun nativeSetDeemphasis(tau: Double)
    private external fun nativeSetSquelch(on: Boolean, db: Float)
    private external fun nativeSetNR(on: Boolean)
    private external fun nativeSetNotch(on: Boolean)
    private external fun nativeSetStereoEnabled(on: Boolean)
    private external fun nativeSetNrStrength(s: Float)
    private external fun nativeGetNrCpu(): Float
    private external fun nativeStartDecoderService(): Int
    private external fun nativeFeedDecoderPcm(b64: String, rate: Double)   // ★ exact Kiwi rate (≈12001.1), never rounded
    private external fun nativeSetDecoderFreq(hz: Double)
    private external fun nativeGetTunerGains(): IntArray?
    private external fun nativeStartRtlTcpDoor(port: Int): String
    private external fun nativeStopRtlTcpDoor()
    private external fun nativeGetServerStatus(): String
    private external fun nativeGetVibeServerStatus(): String
    private external fun nativeSetBenchmarkResult(json: String)
    private external fun nativeRunBenchmark(clipPath: String, adsbClipPath: String, decoderClipPath: String, uplinkKBps: Double,
                                            ownRadio: Boolean): String
}
