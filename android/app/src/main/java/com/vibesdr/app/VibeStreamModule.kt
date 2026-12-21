package com.vibesdr.app

import android.content.Intent
import android.os.Build
import com.facebook.react.bridge.Promise
import com.facebook.react.bridge.ReactApplicationContext
import com.facebook.react.bridge.ReactContextBaseJavaModule
import com.facebook.react.bridge.ReactMethod

/**
 * JS bridge — exposed as "VibePowerModule" to mirror the iOS module, so
 * AudioPlayer/SDRScreen drive ONE API on both platforms. The engine itself
 * lives in VibeStreamService (foreground service keeps audio alive in the
 * background); startAudioEngine goes via startForegroundService, everything
 * else through the running service instance.
 */
private const val ROTATION_SETTLE_FRAMES = 8

class VibeStreamModule(private val reactContext: ReactApplicationContext) :
    ReactContextBaseJavaModule(reactContext) {

    init {
        VibeStreamService.reactContext = reactContext
        VibeGamepad.ctx = reactContext     // game controllers report through this context (VibeGamepad.kt)
        if (BuildConfig.VIBE_DIAG) registerProfTrigger()
    }

    /** ★ Diagnostics build only: start / dump the Hermes sampling profiler from adb, so a steady screen can be
     *  profiled without anyone touching it (a JS-timed window keeps catching menus being opened):
     *    adb shell am broadcast -a net.vibesdr.app.PROF --es op start
     *    adb shell am broadcast -a net.vibesdr.app.PROF --es op dump --es name dot   → <diagDir>/dot.cpuprofile
     *  Logged as VibeProf. Exported so the adb shell can send it — and only ever registered in a diagnostics build.
     *  ★ App.tsx also profiles at 45 s and 75 s after launch; trigger after ~80 s, or those take the samples. */
    private fun registerProfTrigger() {
        val r = object : android.content.BroadcastReceiver() {
            override fun onReceive(c: android.content.Context?, i: Intent?) {
                val op = i?.getStringExtra("op") ?: return
                val name0 = i.getStringExtra("name")
                // ★ ON THE JS THREAD: started from the main thread the profiler wrote an empty trace; every working
                //   profile so far was started from JS (the sync methods run there).
                reactContext.runOnJSQueueThread { runProf(op, name0) }
            }
        }
        val f = android.content.IntentFilter("net.vibesdr.app.PROF")
        try {
            if (Build.VERSION.SDK_INT >= 33) reactContext.registerReceiver(r, f, android.content.Context.RECEIVER_EXPORTED)
            else reactContext.registerReceiver(r, f)
        } catch (t: Throwable) { android.util.Log.w("VibeProf", "trigger not registered: ${t.message}") }
    }

    private fun runProf(op: String, name0: String?) {
        val res = when (op) {
            "start" -> diagProfStart()
            "dump" -> diagProfDump("${diagDir()}/${(name0 ?: "prof").replace(Regex("[^A-Za-z0-9_-]"), "")}.cpuprofile")
            else -> "unknown op"
        }
        android.util.Log.i("VibeProf", "$op -> ${if (res.isEmpty()) "ok" else res}")
    }

    override fun getName() = "VibePowerModule"

    /** ★ A game controller's back while a field has the cursor: leave the field, as Escape does on a keyboard
     *  (src/utils/hardwareKeys.ts; the iOS module has the same method). */
    @ReactMethod
    fun leaveTextField() {
        val act = reactContext.currentActivity ?: return
        VibeGamepad.leaveTextField(act)
    }

    /** The GPU map's files for the app's own map page, unpacked from the APK (VibeMapGL.bundleDir — the why lives
     *  there). Resolves the directory's absolute path; the first call copies, later ones read one marker. */
    @ReactMethod
    fun mapglBundleDir(promise: Promise) {
        Thread({
            try { promise.resolve(VibeMapGL.bundleDir(reactApplicationContext).absolutePath) }
            catch (t: Throwable) { promise.reject("mapgl_unpack", t.message, t) }
        }, "vibe-mapgl-app").start()
    }

    /** ★★★ beta96: a byte range of a bundled GPU-map pack for the app's own map (mapglPack.ts readPackRange), read
     *  straight out of the APK (VibeMapGL.readPackRange — the packs are no longer unpacked). Base64, or null.
     *  Synchronous: the map page's bridge handler answers in the same tick, as the iOS FileHandle read does. */
    @ReactMethod(isBlockingSynchronousMethod = true)
    fun mapglPackRange(name: String, offset: Double, length: Double): String? =
        VibeMapGL.readPackRange(reactApplicationContext, name, offset.toLong(), length.toInt())

    /** ★ True only in the memory diagnostics build (VibeDiag.kt) — App.tsx then logs the JS heap every 10 s. */
    @ReactMethod(isBlockingSynchronousMethod = true)
    fun isDiagBuild(): Boolean = BuildConfig.VIBE_DIAG

    /** ★ Diagnostics build only: the app's external files folder (adb can pull from it) — for the rotation profiles. */
    @ReactMethod(isBlockingSynchronousMethod = true)
    fun diagDir(): String =
        if (!BuildConfig.VIBE_DIAG) "" else (reactApplicationContext.getExternalFilesDir(null)?.absolutePath ?: "")

    /** ★ Diagnostics build only: Hermes's sampling profiler (RN's HermesSamplingProfiler — the JSI one is not on
     *  HermesInternal in a release build). "" on success, else why it failed. */
    @ReactMethod(isBlockingSynchronousMethod = true)
    fun diagProfStart(): String = if (!BuildConfig.VIBE_DIAG) "off" else try {
        com.facebook.hermes.instrumentation.HermesSamplingProfiler.enable(); ""
    } catch (t: Throwable) { t.toString() }

    @ReactMethod(isBlockingSynchronousMethod = true)
    fun diagProfDump(path: String): String = if (!BuildConfig.VIBE_DIAG) "off" else try {
        com.facebook.hermes.instrumentation.HermesSamplingProfiler.disable()
        com.facebook.hermes.instrumentation.HermesSamplingProfiler.dumpSampledTraceToFile(path); ""
    } catch (t: Throwable) { t.toString() }

    /** The owner's admin credential for the audio socket. Set before starting (or before a
     *  reconnect) — see VibeStreamService.adminSuffix. Empty clears it. */
    @ReactMethod
    fun setAdminAuth(q: String) {
        VibeStreamService.adminSuffix =
            if (q.isEmpty() || q.startsWith("&")) q else "&$q"
    }

    @ReactMethod
    fun startAudioEngine(baseUrl: String, frequency: Double, mode: String, uuid: String, password: String) {
        VibeStreamService.reactContext = reactContext
        val intent = Intent(reactContext, VibeStreamService::class.java).putExtra(VibeStreamService.EXTRA_CONTROL_TOKEN, VibeStreamService.CONTROL_TOKEN).apply {
            action = VibeStreamService.ACTION_START
            putExtra(VibeStreamService.EXTRA_BASE_URL, baseUrl)
            putExtra(VibeStreamService.EXTRA_FREQUENCY, frequency.toLong())
            putExtra(VibeStreamService.EXTRA_MODE, mode)
            putExtra(VibeStreamService.EXTRA_UUID, uuid)
            putExtra(VibeStreamService.EXTRA_PASSWORD, password)
        }
        // If the service is already running (the reconnect case: AudioPlayer does
        // stopAudioEngine then startAudioEngine on a fresh session uuid), use
        // startService so this START stays FIFO-ordered with stopAudioEngine's
        // startService(ACTION_STOP). startForegroundService uses a different,
        // prioritised queue, so the START jumped ahead of the STOP and the STOP
        // then killed the just-started engine → frozen "go back to instances" state.
        if (VibeStreamService.instance != null) {
            reactContext.startService(intent)
        } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            reactContext.startForegroundService(intent)
        } else {
            reactContext.startService(intent)
        }
    }

    @ReactMethod
    fun stopAudioEngine() {
        reactContext.startService(
            Intent(reactContext, VibeStreamService::class.java).putExtra(VibeStreamService.EXTRA_CONTROL_TOKEN, VibeStreamService.CONTROL_TOKEN).apply {
                action = VibeStreamService.ACTION_STOP
            }
        )
    }

    // External PCM audio (OWRX/Kiwi): start the foreground service in external
    // mode; pushExternalPcm/stopExternalAudio go straight to the live instance.
    @ReactMethod
    fun startExternalAudio(sampleRate: Double, pauseMode: String = "release") {
        VibeStreamService.reactContext = reactContext
        val intent = Intent(reactContext, VibeStreamService::class.java).putExtra(VibeStreamService.EXTRA_CONTROL_TOKEN, VibeStreamService.CONTROL_TOKEN).apply {
            action = VibeStreamService.ACTION_START_EXTERNAL
            putExtra(VibeStreamService.EXTRA_RATE, sampleRate.toInt())
            putExtra(VibeStreamService.EXTRA_PAUSE_MODE, pauseMode)
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) reactContext.startForegroundService(intent)
        else reactContext.startService(intent)
    }

    /** ★★ V12 2026-10-30: the audio's playout delay, ms (−1 = none) — the waterfall waits for the sound
     *  (src/assets/wfAvSync.ts). iOS VibePowerModule.audioPlayoutMs' twin; synchronous, polled at 4 Hz. */
    @ReactMethod(isBlockingSynchronousMethod = true)
    fun audioPlayoutMs(): Double = VibeStreamService.instance?.audioPlayoutMs() ?: -1.0

    @ReactMethod
    fun pushExternalPcm(base64: String, sampleRate: Double, channels: Double) {
        VibeStreamService.instance?.pushExternalPcm(base64, sampleRate.toInt(), channels.toInt())
    }

    /** ★ Widen the external player's cushion for a decoder that emits audio in BLOCKS (DRM, DAB,
     *  HD Radio, digital voice). 0 restores the analogue default. See VibeStreamService.extBurstMs
     *  — and note the @ReactMethod: without it this silently returns undefined, which this bridge
     *  has been caught by twice. */
    @ReactMethod
    fun setAudioBurstDepth(ms: Double) {
        VibeStreamService.instance?.setAudioBurstDepth(ms.toInt())
    }

    @ReactMethod
    fun stopExternalAudio() { VibeStreamService.instance?.stopExternalAudio() }

    /** Native spectrum engine: install global.__vibeSpectrumCreate() (cpp/spectrum/spectrum_jsi.cpp). Runs on the JS
     *  thread (a synchronous method), which is the only place the runtime may be touched. False = use the JS path. */
    @ReactMethod(isBlockingSynchronousMethod = true)
    fun installSpectrumEngine(): Boolean = try {
        // Kill switch, like react-native-skia's render thread: `adb shell setprop debug.vibesdr.spectrumengine 0`
        // (read at install) puts the waterfall back on the JS path — for A/B measurement and as a field fallback.
        val off = try {
            Runtime.getRuntime().exec(arrayOf("getprop", "debug.vibesdr.spectrumengine")).inputStream.bufferedReader().readText().trim() == "0"
        } catch (_: Throwable) { false }
        if (off) throw IllegalStateException("disabled by debug.vibesdr.spectrumengine=0")
        val ptr = reactContext.javaScriptContextHolder?.get() ?: 0L
        ptr != 0L && VibeSpectrum.nativeInstall(ptr)
    } catch (t: Throwable) {
        android.util.Log.w("VibeSpectrum", "native spectrum engine unavailable: $t"); false
    }

    /** Arm or disarm the thread sweep (VibeAffinity). Resolves the plan, for the log. */
    @ReactMethod
    fun armThreads(on: Boolean, promise: com.facebook.react.bridge.Promise) {
        try {
            promise.resolve(VibeAffinity.arm(on))
        } catch (t: Throwable) { promise.resolve("failed: $t") }
    }

    @ReactMethod
    fun lastThreadSweep(promise: com.facebook.react.bridge.Promise) {
        try { promise.resolve(VibeAffinity.lastSweep()) } catch (t: Throwable) { promise.resolve("failed: $t") }
    }

    /** The SDR screen arms the rotation hold while mounted (MainActivity.onConfigurationChanged). */
    @ReactMethod
    fun armRotationHold(on: Boolean) {
        (reactContext.currentActivity as? MainActivity)?.rotationHoldArmed = on
    }

    /** The SDR screen has committed at the new window size: let the window draw again ROTATION_SETTLE_FRAMES vsyncs
     *  on, so the Skia canvases (their own surfaces) have redrawn at the new size first. Two was too few on the Moto
     *  (2026-10-12, screenrecord at ~40 fps): two frames of the old-size waterfall in the corner, one with no trace. */
    @ReactMethod
    fun releaseRotationHold() {
        val act = reactContext.currentActivity as? MainActivity ?: return
        act.runOnUiThread {
            val v = act.window.decorView
            fun after(n: Int) { if (n <= 0) act.releaseRotationHold() else v.postOnAnimation { after(n - 1) } }
            after(ROTATION_SETTLE_FRAMES)
        }
    }

    // Exclude a full-width horizontal band (the VFO/zoom drums) from the system
    // back-edge swipe so a horizontal drag on a drum doesn't trigger the (useless,
    // in-app-handled) Android back gesture — which animated and blocked the drum
    // until it released. top/height are in dp; height<=0 clears the exclusion.
    @ReactMethod
    fun setSwipeExclusion(topDp: Double, heightDp: Double) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) return
        val act = reactContext.currentActivity ?: return
        act.runOnUiThread {
            try {
                val dm = act.resources.displayMetrics
                val root = act.window.decorView
                if (heightDp <= 0) {
                    root.systemGestureExclusionRects = emptyList()
                } else {
                    val top = (topDp * dm.density).toInt()
                    val h = (heightDp * dm.density).toInt()
                    root.systemGestureExclusionRects =
                        listOf(android.graphics.Rect(0, top, dm.widthPixels, top + h))
                }
            } catch (_: Throwable) {}
        }
    }

    // Local hardware (V4): the foreground service reads the on-device shim's
    // /ws/audio natively (background-safe), so JS no longer pushes PCM. JS just
    // starts/stops it and forwards tune changes over the same WS.
    @ReactMethod
    fun startLocalAudio(host: String, port: Double, initialTune: String, authSuffix: String,
                        wsBase: String) {
        VibeStreamService.reactContext = reactContext
        val intent = Intent(reactContext, VibeStreamService::class.java).putExtra(VibeStreamService.EXTRA_CONTROL_TOKEN, VibeStreamService.CONTROL_TOKEN).apply {
            action = VibeStreamService.ACTION_START_LOCAL
            putExtra(VibeStreamService.EXTRA_HOST, host)
            putExtra(VibeStreamService.EXTRA_PORT, port.toInt())
            putExtra(VibeStreamService.EXTRA_TUNE, initialTune)
            putExtra(VibeStreamService.EXTRA_AUTH, authSuffix)
            // ★★★ A FULL ws BASE, because host+port CANNOT EXPRESS what this now has to reach: a
            //     multi-radio VibeServer puts every radio behind `/r/<id>/…`, and a public one is
            //     https (so wss). Rebuilding "ws://host:port" here dropped both — the audio went
            //     to the front door, which owns no radio, so the waterfall was perfect and there
            //     was no sound at all (Stuart, 2026-08-12).
            putExtra(VibeStreamService.EXTRA_WSBASE, wsBase)
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) reactContext.startForegroundService(intent)
        else reactContext.startService(intent)
        // ★ Kept for reviveLocalAudio — WITHOUT the hello tune (see there).
        localRestart = Intent(intent).putExtra(VibeStreamService.EXTRA_TUNE, "")
    }

    /** The last local-audio start, to bring the service back if Android destroys it mid-session. Null once JS stops. */
    private var localRestart: Intent? = null

    @ReactMethod
    fun sendLocalTune(json: String) { VibeStreamService.instance?.sendLocalTune(json) }

    /** ★ beta73: the server's own dial becomes the hello a reconnect replays — NOT sent (LocalAudioPlayer). */
    @ReactMethod
    fun noteLocalTune(json: String) { VibeStreamService.instance?.noteLocalTune(json) }

    /** ★ A RENEWED admin ticket for the NEXT handshake of the local pump — the open socket keeps
     *  going (the server decided admin when it accepted it). Without this a recovery reopen, or a
     *  service revival, would present the ticket the pump STARTED with, long expired, and come
     *  back an ordinary listener. See LocalAudioPlayer: adminKind. */
    @ReactMethod
    fun refreshLocalAudioAuth(authSuffix: String) {
        localRestart?.putExtra(VibeStreamService.EXTRA_AUTH, authSuffix)
        VibeStreamService.instance?.refreshLocalAudioAuth(authSuffix)
    }

    /** ★ V12 two servers: a text frame that is NOT remembered as the tune (VibeStreamService.sendLocalText). */
    @ReactMethod
    fun sendLocalText(json: String) { VibeStreamService.instance?.sendLocalText(json) }

    @ReactMethod
    fun stopLocalAudio() { localRestart = null; VibeStreamService.instance?.stopLocalAudio() }

    /** ★★ Is the local pump's socket still delivering? Reopens it if not — see
     *  VibeStreamService.reviveLocalAudio. @ReactMethod or JS cannot see it (a quiet no-op). */
    /* ★★★ …AND IF THE SERVICE ITSELF IS GONE, START IT AGAIN (Stuart, 2026-10-11, the G35: the waterfall ran, "No audio
     *  reaching you", no media player in the shade — until a manual reconnect). The phone had VibeSDR on "Restricted"; the
     *  service was not in the foreground, and Android stopped it: "Stopping service due to app idle … VibeStreamService".
     *  This asked `instance?` — null once the service is destroyed — so coming back to the app did nothing and the session
     *  stayed silent for good. Called by JS when the app returns to the FRONT, which is exactly when Android allows a
     *  foreground-service start. A live service is also put back in the foreground (reassertForeground) in case it was
     *  demoted without being stopped.
     *  ★★ RESTARTED WITH NO HELLO TUNE: recovery is not a user action (the shared-dial contract) — the reopened socket
     *     must say nothing and adopt the server's dial. */
    @ReactMethod
    fun reviveLocalAudio() {
        val s = VibeStreamService.instance
        if (s != null) { s.reassertForeground(); s.reviveLocalAudio(); return }
        val again = localRestart ?: return
        android.util.Log.i("VibeStream", "local audio service was destroyed mid-session — starting it again")
        VibeStreamService.reactContext = reactContext
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) reactContext.startForegroundService(Intent(again))
            else reactContext.startService(Intent(again))
        } catch (e: Exception) {
            android.util.Log.w("VibeStream", "could not restart the local audio service: ${e.javaClass.simpleName}")
        }
    }

    // FM-DX Webserver (v7): the shared tuner's MP3-over-WS audio, consumed +
    // decoded natively (background-safe). JS owns only the /text + /chat sockets.
    @ReactMethod
    fun startFmdxAudio(baseUrl: String) {
        VibeStreamService.reactContext = reactContext
        val intent = Intent(reactContext, VibeStreamService::class.java).putExtra(VibeStreamService.EXTRA_CONTROL_TOKEN, VibeStreamService.CONTROL_TOKEN).apply {
            action = VibeStreamService.ACTION_START_FMDX
            putExtra(VibeStreamService.EXTRA_BASE_URL, baseUrl)
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) reactContext.startForegroundService(intent)
        else reactContext.startService(intent)
    }

    @ReactMethod
    fun stopFmdxAudio() { VibeStreamService.instance?.stopFmdxAudio() }

    @ReactMethod
    fun revive() { VibeStreamService.instance?.revive() }

    /** ★★★ Hold the native self-heal across a DAB transition (entering/leaving DAB, a block change,
     *  a service pick) — seconds of frames arriving and nothing playing that are NOT a stall.
     *  ★ @ReactMethod or it does not exist to JS (see noteServerFreq). No service = no heal to hold. */
    @ReactMethod
    fun holdHealing(ms: Double) { VibeStreamService.instance?.holdHealing(ms.toLong()) }

    /** ★★★ ADOPT THE SERVER'S DIAL — A CACHE UPDATE, NOT A CONTROL ACTION. JS calls this when the
     *  server's `config` says where the dial is; it must never reach the wire. Its twin below,
     *  sendTuneCommand, is the ONLY thing that transmits, and only from a user action.
     *  ★ @ReactMethod or it does not exist — a method without it is invisible to JS and the call
     *    silently does nothing, which is how a fix ships and changes no behaviour at all. */
    @ReactMethod
    fun noteServerFreq(frequency: Double, mode: String) {
        VibeStreamService.instance?.noteServerFreq(frequency.toLong(), mode)
    }

    @ReactMethod
    fun sendTuneCommand(frequency: Double, mode: String) {
        VibeStreamService.instance?.sendTuneCommand(frequency.toLong(), mode)
    }

    @ReactMethod
    fun sendBandwidth(low: Double, high: Double) {
        VibeStreamService.instance?.sendBandwidth(low.toLong(), high.toLong())
    }

    @ReactMethod
    fun setStep(hz: Double) { VibeStreamService.instance?.setStep(hz.toLong()) }

    @ReactMethod
    fun setInstanceName(name: String) {
        VibeStreamService.instance?.setInstanceNameNative(name)
    }

    @ReactMethod
    fun setMuted(muted: Boolean) { VibeStreamService.instance?.setMutedNative(muted) }

    @ReactMethod
    fun setPageOpen(open: Boolean) {
        // ★ A page we opened (the Signal Identification Wiki) may take the audio — see VibeStreamService.setPageOpen.
        VibeStreamService.instance?.setPageOpen(open)
    }

    @ReactMethod
    fun setVolume(volume: Double) {
        VibeStreamService.instance?.setVolumeNative(volume.toFloat())
    }

    /** Server-NR / squelch / gate commands ride the audio WS (iOS parity). */
    @ReactMethod
    fun sendAudioCommand(json: String) {
        VibeStreamService.instance?.sendRawCommand(json)
    }

    @ReactMethod
    fun setNowPlaying(title: String, artist: String) {
        VibeStreamService.instance?.setNowPlayingNative(title, artist)
    }

    @ReactMethod
    fun setArtwork(serverType: String) {
        VibeStreamService.instance?.setArtworkNative(serverType)
    }

    // ── ICON & ART (2026-10-05, the Android half of iOS's VibePowerModule methods; src/services/appIcon.ts) ──

    /** The Now Playing art base (artwork_<colour>) and our VibeServer inlay in the user's colour. Live. */
    @ReactMethod
    fun setArtColour(colour: String) {
        VibeStreamService.setArtColour(colour)
    }

    /** ★ Every Android launcher honours a disabled/enabled launcher alias, so the answer is yes. (iOS asks the
     *  system; a Mac running the iPad app says no.) */
    @ReactMethod
    fun appIconSupported(promise: Promise) {
        promise.resolve(true)
    }

    /** Records the pick; the launcher icon changes when the app next leaves the screen (VibeAppIcon — doing it
     *  on screen can close the task). Resolves the colour, like iOS. */
    @ReactMethod
    fun setAppIcon(colour: String, promise: Promise) {
        if (!VibeAppIcon.isKnown(colour)) { promise.reject("unknown", "No icon in $colour"); return }
        VibeAppIcon.request(reactContext, colour)
        promise.resolve(colour)
    }

    @ReactMethod
    fun setMediaSkipMode(mode: String) {
        VibeStreamService.instance?.skipMode = mode
    }

    /** ⏮⏭ on/off — a shared dial with others listening switches them off (see skipAllowed). */
    @ReactMethod
    fun setMediaSkipEnabled(enabled: Boolean) {
        VibeStreamService.setSkipAllowed(enabled)
    }

    /** Car browse tree payload (bookmarks + band plan) for Android Auto. */
    @ReactMethod
    fun setBrowseItems(json: String) {
        VibeStreamService.instance?.setBrowseItemsNative(json)
    }

    /** Reconnect attempt failed (server full / rate-limited) — show "open app". */
    @ReactMethod
    fun setReconnectFailed(failed: Boolean) {
        VibeStreamService.instance?.setReconnectFailedNative(failed)
    }

    /** One-shot coarse location for nearest-first instance sorting. JS must
     *  request ACCESS_COARSE_LOCATION via PermissionsAndroid first. */
    @ReactMethod
    fun getLocation(promise: Promise) {
        try {
            val lm = reactContext.getSystemService(android.content.Context.LOCATION_SERVICE)
                as android.location.LocationManager
            var best: android.location.Location? = null
            for (p in lm.getProviders(true)) {
                try {
                    val l = lm.getLastKnownLocation(p) ?: continue
                    if (best == null || l.time > best!!.time) best = l
                } catch (_: SecurityException) { /* not granted */ }
            }
            val b = best
            if (b != null) {
                val map = com.facebook.react.bridge.Arguments.createMap()
                map.putDouble("lat", b.latitude)
                map.putDouble("lon", b.longitude)
                promise.resolve(map)
            } else {
                promise.resolve(null)
            }
        } catch (e: Exception) {
            promise.resolve(null)
        }
    }

    /** Whether this device actually has a vibrator/haptic motor. Some Android
     *  tablets have none, so JS hides the HAPTICS toggle when this is false. */
    @ReactMethod
    fun hasVibrator(promise: Promise) {
        try {
            val has = if (android.os.Build.VERSION.SDK_INT >= 31) {
                val vm = reactContext.getSystemService(android.content.Context.VIBRATOR_MANAGER_SERVICE)
                    as android.os.VibratorManager
                vm.defaultVibrator.hasVibrator()
            } else {
                @Suppress("DEPRECATION")
                val v = reactContext.getSystemService(android.content.Context.VIBRATOR_SERVICE)
                    as android.os.Vibrator
                v.hasVibrator()
            }
            promise.resolve(has)
        } catch (e: Exception) {
            promise.resolve(true) // assume present on error — safer than hiding a working toggle
        }
    }

    // Client NR / NB — vibedsp/voice_clean (VibeVoiceClean) in the service decode path
    @ReactMethod
    fun setNrMode(mode: String) {
        VibeStreamService.instance?.let { it.nrMode = mode; it.requestDspReset() }
    }

    /** ★★★ b101 client NR on a VibeServer shared tuner (VibeClientNr.kt; src/services/clientNrMode.ts): what the phone
     *  runs on frames that carry the server's values. `enabled` = the server offered it (hwinfo clientNr). */
    @ReactMethod
    fun setVibeClientNr(enabled: Boolean, nrOn: Boolean, strength: Double, auto: Boolean, notchOn: Boolean) {
        if (nrOn && !VibeClientNr.nrOn) { VibeClientNr.resetWanted = true; VibeClientNr.gResetWanted = true }
        VibeClientNr.strength = strength.toFloat().coerceIn(0f, 2f)
        VibeClientNr.auto = auto
        VibeClientNr.notchOn = notchOn
        VibeClientNr.nrOn = nrOn
        VibeClientNr.enabled = enabled
    }

    /** ★★ 12-10 NR on an FM-DX server's audio, run on the phone (VibeFmdxNr.kt — iOS: VibePowerModule.setFmdxNr). */
    @ReactMethod
    fun setFmdxNr(on: Boolean, strength: Double, adaptive: Boolean) {
        val st = strength.toFloat().coerceIn(0f, 2f)
        if (on && !VibeFmdxNr.on) VibeFmdxNr.resetWanted = true
        VibeFmdxNr.strength = st; VibeFmdxNr.auto = adaptive; VibeFmdxNr.on = on && st > 0f
    }
    @ReactMethod
    fun setFmdxNrSnr(db: Double) { VibeFmdxNr.snrDb = db.toFloat() }
    /** ★★ 12-10 the TEF / FM-DX screen's hi-fi analyser on / off (VibeAudioAnalyser.kt). */
    @ReactMethod
    fun setAudioAnalyser(on: Boolean) { VibeAudioAnalyser.on = on }
    /** ★★ 12-12 the TEF screen's measured stereo on / off (VibeAudioAnalyser.sideOn → "VibeAudioSide"). */
    @ReactMethod
    fun setStereoMeter(on: Boolean) { VibeAudioAnalyser.sideOn = on }

    /** ★★ b101 AGC NEW / OLD on a VibeServer shared tuner: apply the shelf the server sends with each frame (VibeClientNr). */
    @ReactMethod
    fun setVibeClientHiss(on: Boolean) { VibeClientNr.hissOn = on }

    /** ★★★ b103 ELECTRIC NOTCH on a TEF's plain audio, run on the phone (VibeClientNr). Its presence also tells JS this
     *  build NRs two ears LINKED itself (the `nr` message's "stereo":1). */
    @ReactMethod
    fun setVibeClientMains(on: Boolean, hz: Double) { VibeClientNr.mainsHz = if (hz.toInt() == 60) 60 else 50; VibeClientNr.mainsOn = on }

    /** ★★★ 12-12 an SDR's BROADCAST FM (the web's ClientNrWant.wfm): G on its two ears though the server never flags them
     *  kStereoOk — VibePowerModule.swift setVibeClientWfm. */
    @ReactMethod
    fun setVibeClientWfm(on: Boolean) { VibeClientNr.wfm = on }

    /** ★★ The NR's MODE + BAND hint: AM family inside an AM broadcast band → the NR eases off on music. */
    @ReactMethod
    fun setNrContext(hz: Double, mode: String, lat: Double, lon: Double, havePos: Boolean) {
        val on = VibeVoiceClean.broadcastMusic(hz, mode, lat, lon, havePos)
        VibeStreamService.nrMusicWanted = on
        VibeStreamService.instance?.nrMusic = on
    }

    @ReactMethod
    fun setNoiseBlanker(on: Boolean) {
        VibeStreamService.instance?.let { it.nbOn = on; it.requestDspReset() }
    }

    // Auto notch (NLMS) — client-side, network backends (UberSDR/OWRX/Kiwi).
    @ReactMethod
    fun setNotch(on: Boolean) {
        VibeStreamService.instance?.setNotchOn(on)
    }

    // ★ V12 BINAURAL TUNING — straight to the VibeBinaural singleton (it outlives the service; see there).
    //   Each only stores atomics in the shared C++ object, so they run on the bridge thread as they are.
    @ReactMethod fun setBinaural(on: Boolean) { VibeBinaural.setEnabled(on) }
    /** ★★★ The scanner's SSB probe (VibeBinaural.setSsbProbe): sideband +1 USB, −1 LSB, 0 off. */
    @ReactMethod fun setSsbProbe(sideband: Double, dialHz: Double) { VibeBinaural.setSsbProbe(sideband.toInt(), dialHz) }
    /** [1, hz] when the probe has an answer it trusts (+ = signal above the dial), else [0, 0]. */
    @ReactMethod(isBlockingSynchronousMethod = true) fun ssbProbeSync(): com.facebook.react.bridge.WritableArray {
        val a = com.facebook.react.bridge.Arguments.createArray(); val hz = VibeBinaural.ssbProbe()
        a.pushInt(if (hz != null) 1 else 0); a.pushDouble(hz ?: 0.0); return a
    }
    @ReactMethod fun setBinauralSource(source: Double, deadHz: Double, fullHz: Double) {
        VibeBinaural.setSource(source.toInt(), deadHz.toFloat(), fullHz.toFloat())
    }
    @ReactMethod fun setBinauralOffset(hz: Double, valid: Boolean) { VibeBinaural.setOffset(hz.toFloat(), valid) }
    @ReactMethod fun setBinauralStereo(hint: Double) { VibeBinaural.setStereo(hint.toInt()) }
    @ReactMethod fun setBinauralDial(hz: Double) { VibeBinaural.setDial(hz) }
    @ReactMethod fun setBinauralSsbHint(carrierHz: Double, valid: Boolean) { VibeBinaural.setSsbHint(carrierHz, valid) }
    @ReactMethod fun setBinauralSsbHint2(carrierHz: Double, valid: Boolean) { VibeBinaural.setSsbHint2(carrierHz, valid) }
    @ReactMethod fun setBinauralSpread(kind: Double, edgeLoHz: Double, edgeHiHz: Double) {
        VibeBinaural.setSpread(kind.toInt(), edgeLoHz.toFloat(), edgeHiHz.toFloat())
    }

    // Client-side audio squelch gate (Kiwi etc.) — JS opens/closes from the meter.
    @ReactMethod
    fun setSquelchOpen(open: Boolean) {
        VibeStreamService.instance?.setSquelchOpen(open)
    }

    // Recorder — MediaCodec AAC + MediaMuxer on the service's recorder thread (recExec)
    @ReactMethod
    fun startRecording(frequency: Double, mode: String, promise: Promise) {
        val svc = VibeStreamService.instance
        if (svc == null) promise.reject("not_running", "Audio engine is not running")
        else svc.startRecordingNative(frequency, mode, promise)
    }

    @ReactMethod
    fun stopRecording(promise: Promise) {
        val svc = VibeStreamService.instance
        if (svc == null) promise.resolve(null)
        else svc.stopRecordingNative(promise)
    }

    // ★★ V12 RECORD BUFFER — the ring is process-wide (VibeStreamService.recRing), so these work before the service
    //    exists: the setting arrives when a screen mounts. 0 = Off (frees it).
    @ReactMethod
    fun setRecordBuffer(seconds: Double) {
        val s = seconds.toInt().coerceIn(0, 120)
        if (VibeStreamService.recRing.capacitySeconds != s) VibeStreamService.recRing.setCapacity(s)
    }

    @ReactMethod
    fun clearRecordBuffer() { VibeStreamService.recRing.clear() }

    // ★★★ V12 PER-VFO RECORDING (VfoTrack.kt) — VFO 0 = A, 1 = B; each its own file, from its own stream. Process-wide,
    //     like the record buffer: the tracks are fed by the service's audio socket reader.
    @ReactMethod
    fun startVfoRecording(vfo: Double, frequency: Double, mode: String, promise: Promise) {
        val v = vfo.toInt()
        if (v !in 0..2) { promise.reject("vfo", "No such VFO"); return }   // ★★ V12 2 = EXPORT FOR ANALYSIS's clean minute
        VfoTrack.tracks[v].start(reactApplicationContext.filesDir, frequency, mode, promise)
    }
    @ReactMethod
    fun stopVfoRecording(vfo: Double, promise: Promise) {
        val v = vfo.toInt()
        if (v !in 0..2) { promise.resolve(null); return }
        VfoTrack.tracks[v].stop(promise)
    }
    @ReactMethod
    fun setVfoRecordBuffer(seconds: Double) { for (t in VfoTrack.tracks.take(2)) t.setBuffer(seconds.toInt()) }   // ★ never the clean track: its minute is always fresh
    @ReactMethod
    fun clearVfoRecordBuffer(vfo: Double) { val v = vfo.toInt(); if (v in 0..1) VfoTrack.tracks[v].clearBuffer() }

    @ReactMethod
    fun shareRecording(path: String) {
        VibeStreamService.instance?.shareRecordingNative(path)
    }

    /* ★★ B19 PERF OVERLAY (src/constants/perfOverlay.ts — this build only, Stuart 2026-10-02): this process's
     *  CPU %, its memory, and the UI frame rate / frame times, so the tilt light can be judged by toggling MOTION
     *  EFFECTS and watching the figures. Called once a second by the overlay; @ReactMethod or JS cannot see it.
     *  ★ The frame clock (Choreographer) runs only while the overlay is asking — it stops itself 3 s after the
     *    last call, so a build with the overlay off pays nothing. */
    @ReactMethod
    fun perfStats(promise: Promise) {
        try {
            PerfStats.lastAsk = android.os.SystemClock.uptimeMillis()
            PerfStats.ensureFrameClock()
            val map = com.facebook.react.bridge.Arguments.createMap()
            map.putDouble("cpuPct", PerfStats.cpuPct())
            val mi = android.os.Debug.MemoryInfo()
            android.os.Debug.getMemoryInfo(mi)
            map.putDouble("footprintMB", mi.totalPss / 1024.0)          // PSS, kB → MB
            val f = PerfStats.frames()
            map.putDouble("uiFps", f[0]); map.putDouble("uiP50Ms", f[1]); map.putDouble("uiP90Ms", f[2])
            promise.resolve(map)
        } catch (e: Throwable) {
            promise.reject("perf", e)
        }
    }

    /* ★★ DIAGNOSTICS (2026-10-05) — the iOS methods of the same names, so diagnostics.ts reads ONE API on both
     *  platforms. Android had none of the three, which is why a VibeServer/libairspyhf crash on Nick's Pixel left
     *  no trace in a report that said "none recorded". The exit record comes from the system — see VibeExitInfo.
     *  ★ @ReactMethod on each, or JS sees undefined and prints "none recorded" — the very lie being fixed. */
    @ReactMethod
    fun getNativeCrash(promise: Promise) {
        try { promise.resolve(VibeExitInfo.read(reactContext)) }
        catch (e: Throwable) { promise.reject("exitinfo", e) }
    }

    @ReactMethod
    fun clearNativeCrash() {
        try { VibeExitInfo.clear(reactContext) } catch (_: Throwable) {}
    }

    /** Device identifiers for the report — the model and OS, no name, no account, no serial. */
    @ReactMethod
    fun getDeviceInfo(promise: Promise) {
        val map = com.facebook.react.bridge.Arguments.createMap()
        map.putString("model", "${Build.MANUFACTURER} ${Build.MODEL}")
        map.putString("os", "${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT})")
        map.putString("systemName", "Android")
        /* ★★ WHICH BUILD, EXACTLY (2026-10-07). The header said only "app : 11.0", so a report from a build
         *  that predates crash capture could not be told from a current one — Nick's Pixel 6 report did just
         *  that. The package id says which listing (net.vibesdr.app / the legacy com.vibesdr.app). */
        map.putString("packageId", reactContext.packageName)
        try {
            val pi = reactContext.packageManager.getPackageInfo(reactContext.packageName, 0)
            val code = if (Build.VERSION.SDK_INT >= 28) pi.longVersionCode else @Suppress("DEPRECATION") pi.versionCode.toLong()
            map.putString("versionName", pi.versionName ?: "")
            map.putString("versionCode", code.toString())
        } catch (_: Throwable) {}
        /* ★ When this process last started (2026-10-07). A hosted VibeServer runs IN this process, so this
         *  is the server's last restart too — the report's "up since" line. API 24+; absent below. */
        if (Build.VERSION.SDK_INT >= 24) try {
            map.putDouble("processStartMs", (System.currentTimeMillis() -
                (android.os.SystemClock.elapsedRealtime() - android.os.Process.getStartElapsedRealtime())).toDouble())
        } catch (_: Throwable) {}
        promise.resolve(map)
    }

    // NativeEventEmitter housekeeping (events arrive via RCTDeviceEventEmitter)
    @ReactMethod
    fun addListener(eventName: String) { /* no-op */ }

    @ReactMethod
    fun removeListeners(count: Double) { /* no-op */ }
}

/** ★ B19 perf overlay — see perfStats. */
private object PerfStats {
    @Volatile var lastAsk = 0L
    private var lastCpuTicks = -1L
    private var lastWallMs = 0L
    private val intervals = ArrayDeque<Double>()
    private var lastFrameNs = 0L
    private var running = false
    private val main = android.os.Handler(android.os.Looper.getMainLooper())

    /** CPU % of this process (100 % = one core), from /proc/self/stat utime+stime. */
    fun cpuPct(): Double {
        val parts = java.io.File("/proc/self/stat").readText().substringAfterLast(')').trim().split(' ')
        val ticks = parts[11].toLong() + parts[12].toLong()             // utime, stime (fields 14, 15)
        val now = android.os.SystemClock.elapsedRealtime()
        val prev = lastCpuTicks; val prevMs = lastWallMs
        lastCpuTicks = ticks; lastWallMs = now
        if (prev < 0 || now <= prevMs) return 0.0
        val hz = android.system.Os.sysconf(android.system.OsConstants._SC_CLK_TCK).toDouble()
        return (ticks - prev) / hz / ((now - prevMs) / 1000.0) * 100.0
    }

    private val cb = object : android.view.Choreographer.FrameCallback {
        override fun doFrame(ns: Long) {
            if (lastFrameNs != 0L) synchronized(intervals) {
                intervals.addLast((ns - lastFrameNs) / 1e6)
                while (intervals.size > 240) intervals.removeFirst()
            }
            lastFrameNs = ns
            if (android.os.SystemClock.uptimeMillis() - lastAsk > 3000) { running = false; lastFrameNs = 0L; return }
            android.view.Choreographer.getInstance().postFrameCallback(this)
        }
    }

    fun ensureFrameClock() {
        main.post {
            if (!running) { running = true; lastFrameNs = 0L; android.view.Choreographer.getInstance().postFrameCallback(cb) }
        }
    }

    /** [fps, p50 ms, p90 ms] over the last second of frames; drained on read. */
    fun frames(): DoubleArray {
        val xs = synchronized(intervals) { val c = intervals.toMutableList(); intervals.clear(); c }
        if (xs.isEmpty()) return doubleArrayOf(0.0, 0.0, 0.0)
        val sorted = xs.sorted()
        val total = xs.sum()
        val fps = if (total > 0) xs.size * 1000.0 / total else 0.0
        return doubleArrayOf(fps, sorted[sorted.size / 2], sorted[minOf(sorted.size - 1, (sorted.size * 9) / 10)])
    }
}
