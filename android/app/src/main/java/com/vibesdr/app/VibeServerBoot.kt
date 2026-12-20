package com.vibesdr.app

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.os.BatteryManager
import android.util.Log
import org.json.JSONObject
import java.io.File

/**
 * ★★★ ONE PLACE THAT TURNS A CONFIG INTO A RUNNING SERVER — and the reason it exists.
 *
 * There were TWO paths that started a VibeServer: the normal one in VibeLocalSdrModule, which read
 * ~35 settings out of the JS options map, and the crash-restore one in VibeServerRestore, which
 * replayed a HAND-MAINTAINED SUBSET of twelve and hardcoded the rest — 100 MHz, "nfm", gain -1,
 * 1024 bins. Everything not on that list came back at its default, silently, on a server that
 * looked perfectly healthy.
 *
 * ★★ IT HAD ALREADY BITTEN TWICE and the file said so in its own comments: first the admin password
 *    and the session limit (added to start, forgotten here, so a restart brought the server back
 *    with admin:false and limitMin:0 while the PIN survived — 2026-07-27), then the resting gain
 *    (Stuart, 2026-08-21: *"the safe gain setting i set in the menu is being set to 0db every time
 *    i load in"* — `setGainLimits` was simply never called on this path).
 *
 * ★★★ AND THE FIX IS NOT "REMEMBER TO ADD IT TO BOTH LISTS". That instruction was written down, in
 *     capitals, next to the keys — and was still missed twice, because a list you must remember to
 *     update is a list that will be wrong. The config is now carried WHOLE, as the JSON the app
 *     sent, and applied by this one function. A setting added to the app is restored by
 *     construction; there is no second list to forget.
 *
 * ★★ ARMING BECAME PERMANENT (the "restart if it crashes" switch was removed) which made this path
 *    run far MORE often, so the cost of the old design went up sharply just as its last symptom
 *    appeared. That is why this is worth a refactor rather than one more field.
 *
 * ★ JSONObject, not ReadableMap: the restore path runs from a SERVICE after the app process died,
 *   where there is no React context and no bridge. Plain JSON crosses that boundary and stores
 *   itself in SharedPreferences unchanged.
 */
object VibeServerBoot {
    /**
     * ★★★ ONE VibeServer PER DEVICE (BRIEF-android-package-migration, 2026-10-04). VibeSDR (net.vibesdr.app) and
     *     VibeSDR (legacy) (com.vibesdr.app) can be installed side by side, and each would happily take the next
     *     free port in 48000-48049 — two servers fighting over one dongle, two mDNS names, two directory listings.
     *     So before starting: is a VibeServer ALREADY answering on this device's loopback? Plain HTTP to our own
     *     ports, no cross-app IPC. VibeServer Lite on the same device counts too — it wants the same dongle.
     *  ★ Call AFTER stopping our own server, so the answer is never ourselves.
     *  ★ On a worker thread and joined: the restore path may be on the main thread, where Android forbids
     *    network calls; a closed loopback port refuses at once, so this is quick.
     * @return the other server's flavour ("VibeServer inside VibeSDR", "VibeServer Lite"), or null.
     */
    fun otherServerOnDevice(): String? {
        var found: String? = null
        val t = Thread {
            for (p in 48000..48009) {
                try {
                    val c = java.net.URL("http://127.0.0.1:$p/vibeserver.json").openConnection() as java.net.HttpURLConnection
                    c.connectTimeout = 300; c.readTimeout = 800
                    try {
                        if (c.responseCode == 200) {
                            val j = JSONObject(c.inputStream.bufferedReader().use { it.readText() })
                            if (j.optString("server") == "vibeserver") { found = j.optString("flavour").ifEmpty { "VibeServer" }; break }
                        }
                    } finally { c.disconnect() }
                } catch (_: Throwable) { /* nothing on that port */ }
            }
        }
        t.start()
        try { t.join(6000) } catch (_: InterruptedException) {}
        return found
    }

    /** The words for a refusal — the brief's, when it is the other VibeSDR app. */
    fun otherServerMessage(flavour: String): String =
        if (flavour == "VibeServer inside VibeSDR") "VibeServer is already running in the other VibeSDR app."
        else "VibeServer is already running in $flavour on this device."

    /* ★★★ THE PHONE'S BATTERY, PUSHED INTO THE SERVER. ACTION_BATTERY_CHANGED is a sticky broadcast:
     *     registering hands back the current state at once, then every change. The server uses it
     *     for the level it publishes and for its low power state (Stuart, 2026-09-17: a phone on a
     *     solar panel at the allotment that dies flat does not come back on its own). */
    private var batteryReceiver: BroadcastReceiver? = null
    fun startBatteryMonitor(ctx: Context) {
        val app = ctx.applicationContext
        /* ★★ A TELEVISION HAS NO BATTERY, WHATEVER ITS BATTERY SERVICE SAYS (Stuart, 2026-09-19). Android TV
         *  reports a phone-shaped battery — the Sony KD-55XE8596 claims "present, Li-ion, 100 %, 45 V, 42 °C" —
         *  so the directory showed a charging-battery badge on a mains TV, and the low power state could in
         *  principle pause a receiver that never runs on a cell. The OS's own device type is the truth:
         *  publish -1 (no battery, as a Pi does) and do not listen. */
        val pm = app.packageManager
        if (pm.hasSystemFeature("android.hardware.type.television") || pm.hasSystemFeature("android.software.leanback_only")) {
            try { VibeLocalSDR.setBattery(-1, false) } catch (_: Throwable) {}
            return
        }
        if (batteryReceiver != null) {
            // Already listening: re-push the current sticky state into the (re)started server.
            try { app.registerReceiver(null, IntentFilter(Intent.ACTION_BATTERY_CHANGED))?.let { i ->
                val lvl = i.getIntExtra(BatteryManager.EXTRA_LEVEL, -1); val scale = i.getIntExtra(BatteryManager.EXTRA_SCALE, 100)
                val st = i.getIntExtra(BatteryManager.EXTRA_STATUS, -1); val plugged = i.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0) != 0
                VibeLocalSDR.setBattery(if (lvl >= 0 && scale > 0) (lvl * 100) / scale else -1,
                    st == BatteryManager.BATTERY_STATUS_CHARGING || st == BatteryManager.BATTERY_STATUS_FULL || plugged) } } catch (_: Throwable) {}
            return
        }
        val push = { i: Intent? ->
            if (i != null) {
                val lvl = i.getIntExtra(BatteryManager.EXTRA_LEVEL, -1)
                val scale = i.getIntExtra(BatteryManager.EXTRA_SCALE, 100)
                val st = i.getIntExtra(BatteryManager.EXTRA_STATUS, -1)
                val plugged = i.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0) != 0
                val pct = if (lvl >= 0 && scale > 0) (lvl * 100) / scale else -1
                val charging = st == BatteryManager.BATTERY_STATUS_CHARGING || st == BatteryManager.BATTERY_STATUS_FULL || plugged
                try { VibeLocalSDR.setBattery(pct, charging) } catch (_: Throwable) {}
            }
        }
        val r = object : BroadcastReceiver() { override fun onReceive(c: Context?, i: Intent?) { push(i) } }
        batteryReceiver = r
        val sticky = try { app.registerReceiver(r, IntentFilter(Intent.ACTION_BATTERY_CHANGED)) } catch (t: Throwable) { Log.w(TAG, "battery monitor: ${t.message}"); null }
        push(sticky)
    }
    private const val TAG = "VibeServerBoot"

    // ── Tolerant readers ────────────────────────────────────────────────────────────────────────
    // ★ A ReadableMap turned into JSON gives every number as a Double, so `getInt` on a round
    //   number throws. These read whatever arrived and coerce, and an absent key takes the default
    //   — which must match the app's own defaults exactly, or a restore would quietly change the
    //   server's behaviour rather than reproduce it.
    private fun JSONObject.s(k: String, d: String = ""): String = optString(k, d) ?: d
    private fun JSONObject.n(k: String, d: Double): Double = if (has(k)) optDouble(k, d) else d
    private fun JSONObject.i(k: String, d: Int): Int = if (has(k)) optDouble(k, d.toDouble()).toInt() else d
    private fun JSONObject.b(k: String, d: Boolean): Boolean = if (has(k)) optBoolean(k, d) else d

    /** The name the server advertises. Read here so both callers agree on the default. */
    fun name(cfg: JSONObject): String = cfg.s("name", "VibeSDR").ifEmpty { "VibeSDR" }
    fun pin(cfg: JSONObject): String = effective(cfg).s("pin", "")
    /** ★★ beta96 the address on this network: the owner's own (VibeServer Simple / Full, "mdnsName") or, as it always was,
     *  made from the server name. VibeServerOps.hostSlug turns either into the label. */
    fun mdnsName(cfg: JSONObject): String = cfg.s("mdnsName").trim().ifEmpty { name(cfg) }

    // ── ★★★ beta96 VIBESERVER SIMPLE (src/utils/serverChoice.ts — the same three lists, test_server_choice.ts compares) ──
    // The store keeps every Full setting; a config marked "simple" RUNS a view of it: Simple's own four, the radio's own
    // front-end settings, the engine's defaults for everything else, and LOCAL NETWORK ONLY (LAN_ONLY_OFF + no tunnel).
    val SIMPLE_KEYS = listOf("name", "mdnsName", "sampleRate", "lockedRate", "rateLock", "maxFftRate", "simple",
                             "simplePin", "simpleRawIq", "serverLocation")
    val RADIO_KEYS = listOf(
        "ppm", "ppb", "biasT", "directSampling", "autoDirectSampling", "directSamplingBelowHz",
        "converterOffsetHz", "converterInputLoHz", "converterInputHiHz",
        "rtlAgc", "tunerBwAuto", "restGain", "agcLock", "gainLimits", "gainLocks", "gainSplits", "gainCurves", "ifBwLimits",
        "rspVibeAgc", "nbWide",
        "rfNotch", "dabNotch", "rspAmNotch", "rspHdr", "rspExtRef", "rspDabDecim", "rfAgc", "autoNotch", "userNotch",
        "dabAgcOverride", "dabAgcTarget", "agcSet", "agcSetLock",
        "icomBaud", "icomCiv", "icomScopeSpeed", "icomTuneLock", "icomPowerOn", "icomAutoOff", "icomOffDelayMin",
        "antennaSwitch", "antennaMap", "antennaLocked", "antennaNames", "antennaPorts", "radioLabel", "keepRadioAlive",
        "adminPassword", "autoRestore", "advertise")
    /** LAN_ONLY_OFF — community map, PSK Reporter / WSPRnet, DMR ID lookups, the ADS-B feed, background decoding, DX scan. */
    val LAN_ONLY_OFF_FALSE = listOf("communityMap", "pskrOn", "wsprnetOn", "pskrStatsOn", "dmrIdLookup")
    val LAN_ONLY_OFF_EMPTY = listOf("adsbFeed", "aircraftFeeds", "bgDecode", "dxScan")   // ★★ beta96 + feed sources (Simple = the defaults)
    /** ★★★ beta96 (Stuart 11-26) …and the engine REFUSES a client not on the home network (the RTL-TCP door's rule). */
    val LAN_ONLY_OFF_TRUE = listOf("lanOnly")

    /** Simple's PIN (serverChoice.ts pinProblem): digits only, up to 12; anything else runs with none. */
    private fun simplePinOk(p: String): Boolean = p.isEmpty() || (p.length <= 12 && p.all { it in '0'..'9' })

    fun isSimple(cfg: JSONObject): Boolean = cfg.optBoolean("simple", false)

    /** ★★ b101 setLocationJson from a Simple config's serverLocation (manual = the place; anything else = the name only). */
    fun applySimpleLocation(cfg: JSONObject) {
        val o = JSONObject().put("name", name(cfg))
        val loc = cfg.optJSONObject("serverLocation")
        if (loc != null && loc.optString("mode") == "manual" && loc.has("lat") && loc.has("lon")) {
            val lat = loc.optDouble("lat"); val lon = loc.optDouble("lon")
            if (!lat.isNaN() && !lon.isNaN()) {
                o.put("lat", lat).put("lon", lon).put("grid", VibeRemoteSetup.grid(lat, lon))
                val label = loc.optString("label", "").trim()
                if (label.isNotEmpty()) o.put("label", label)
            }
        }
        try { VibeLocalSDR.setLocationJson(o.toString()) } catch (t: Throwable) { Log.w(TAG, "Simple location: $t") }
    }

    /** What the engine runs for a Simple server (serverChoice.ts simpleView). Anything else = the config itself. */
    fun effective(cfg: JSONObject): JSONObject {
        if (!isSimple(cfg)) return cfg
        val out = JSONObject()
        for (k in SIMPLE_KEYS + RADIO_KEYS) if (cfg.has(k)) out.put(k, cfg.get(k))
        for (k in LAN_ONLY_OFF_FALSE) out.put(k, false)
        for (k in LAN_ONLY_OFF_EMPTY) out.put(k, "")
        for (k in LAN_ONLY_OFF_TRUE) out.put(k, true)
        out.put("maxUsers", 1); out.put("advanced", false); out.put("webServer", true)
        // ★ Simple's own PIN (none unless typed); RAW IQ OUT off or local network only — never public.
        val sp = cfg.optString("simplePin", "")
        out.put("pin", if (simplePinOk(sp)) sp else "")
        val ri = if (cfg.optInt("simpleRawIq", 0) == 1) 1 else 0
        out.put("rawIq", ri); out.put("rawIqMax", ri); out.put("rawIqLanMaxHz", 0)
        return out
    }

    /** The store after a Simple Start (serverChoice.ts simpleMerge): everything kept, Simple's own keys replaced. */
    fun simpleMerge(stored: JSONObject, incoming: JSONObject): JSONObject {
        val out = JSONObject(stored.toString())
        for (k in SIMPLE_KEYS) if (incoming.has(k)) out.put(k, incoming.get(k))
        out.put("simple", true)
        return out
    }
    fun advertise(cfg: JSONObject): Boolean = cfg.b("advertise", true)
    fun autoRestore(cfg: JSONObject): Boolean = cfg.b("autoRestore", true)

    /**
     * ★★★ KEEP RADIO ALIVE (2026-10-06) — "use if this device's USB ports power down when idle".
     *
     * The Sony in standby drops a dongle and brings it back by itself, sometimes minutes later, and the five-minute
     * rule (VibeServerRestore.RADIO_BLIP_WINDOW_MS) then stopped and disarmed its server six seconds before the
     * radio returned. With this on, a running server waits for its radio however long it takes and takes it back the
     * moment it attaches, and the engine never RELEASES it while serving (the low battery state parks it instead) —
     * so the port is never left quiet by us. See vibe_usb_recovery.h giveUpOnGoneRadio and g_vsKeepRadioAlive.
     * ★ ON by default where nobody is likely to be standing over the box: a television or a TV box (remoteDriven —
     *   the same rule the remote navigation uses, so a box that declares a touchscreen it does not have counts).
     *   OFF on a phone or tablet, where Stuart's five minutes stand: an owner who unplugged the radio may well have
     *   forgotten they were serving, and the battery floor's release is what saves a phone server's battery.
     * ★ A saved choice always wins; absent (a config stored by an older build) means this default, on every path.
     */
    fun keepRadioAliveDefault(ctx: Context): Boolean = try { remoteDriven(ctx) } catch (_: Throwable) { false }
    fun keepRadioAlive(ctx: Context, cfg: JSONObject): Boolean = cfg.b("keepRadioAlive", keepRadioAliveDefault(ctx))

    /**
     * Apply EVERY setting in `cfg` and open the radio. Returns the listening port, or <= 0.
     *
     * ★ The caller owns the USB connection and must close it if this returns <= 0 — it is the only
     *   one that can, and the two paths dispose of it differently.
     */
    /**
     * What the dongle's USB descriptor calls it — maker and product, or empty when it says nothing.
     *
     * ★★★ DELIBERATELY NOT radioModelName()'s job. That one is a LABEL for a human picking between
     *     receivers, so it invents a sensible fallback ("RTL-SDR") when the descriptor is silent.
     *     This one feeds a MODEL TEST in the client — "is this a Blog V4, which needs no direct
     *     sampling?" — and a guessed name would answer that test with a guess. Silence is the
     *     honest answer, and the client leaves the generic advice alone when it gets one.
     * ★ Both callers of applyAndStart hand this down, because Android opens the radio by fd and
     *   the engine has no index to look the descriptor up from itself.
     */
    fun usbModelName(dev: android.hardware.usb.UsbDevice): String {
        // ★★ V12: remembered for the gallery — the label on each item when the owner named nothing, and the serial
        //    the gallery strips from every item (applyAndStart → setGallery). Every caller asks this right before starting.
        lastUsbSerial = try { (dev.serialNumber ?: "").trim() } catch (_: Throwable) { "" }
        val name = usbModelNameOf(dev)
        lastUsbModel = name
        return name
    }
    @Volatile private var lastUsbModel = ""
    @Volatile private var lastUsbSerial = ""
    /** ★★ V12 where the gallery lives — one radio per phone, so one folder (vibe_gallery.h writes inside it). */
    fun galleryDir(filesDir: File): File = File(filesDir, "gallery")
    private fun usbModelNameOf(dev: android.hardware.usb.UsbDevice): String {
        val product = (dev.productName ?: "").trim()
        val maker   = (dev.manufacturerName ?: "").trim()
        if (product.isEmpty()) return ""
        if (maker.isEmpty() || product.lowercase().startsWith(maker.lowercase())) return product
        return "$maker $product"
    }

    /**
     * ★★★ THE OWNER'S CONFIG, MADE PRIVATE FOR A DAB QUICK SCAN (Stuart, 2026-09-29).
     *
     * *"DAB needs to scan in the same way as if a user was actually listening to the DAB so if DAB has
     * already got some agc measurements in the memory restore them if not then agc learns as it scans,
     * but the full set hardware is enabled as Bias-t may be needed to power an antenna to be able to
     * receive DAB."* The private engine the settings screen starts for a scan (server stopped) used to
     * be a bare one — no bias-T, no ppm, no AGC, no gain rules — so a powered aerial had no power and
     * the scan heard nothing a listener would have heard.
     * ★★ So it is NOT a second list of settings: it is the owner's own config, through the one
     *    applyAndStart every server start uses, with only what makes it PRIVATE taken out — nobody on
     *    the LAN (serveOnLan false at the call), no PIN or password to answer on loopback, no landing,
     *    no listing, and nothing pinned that would stop the radio reaching 2.048 MS/s on the block.
     *    Everything that belongs to the RADIO — bias-T, ppm, direct sampling, converter, the AGC and its
     *    per-band rules, the resting gain, the IF filter rules — stays exactly as the owner set it.
     */
    fun privateScanConfig(owner: JSONObject): JSONObject {
        val c = JSONObject(owner.toString())
        for (k in listOf("pin", "adminPassword", "mode", "landingDabChannel", "landingDabSid", "landingDabService",
                         "landingAdsb", "adsbKeepRunning",
                         "lockedCentre", "lockedRate", "rateLock", "sessionLimitMin", "idleKickMin",
                         "batteryPauseAt", "rawIq", "rawIqMax", "uncompressedAudio",
                         // ★ V12: a private scan never runs the owner's background profiles (it is nobody's idle radio)
                         "bgDecode",
                         // ★★★ V12: …nor the DX scanner (the owner's scan is the screen's, and borrows the radio briefly)
                         "dxScan",
                         // ★★ V12 beta96: …nor share ADS-B (a scan never listens on the Beast port or pushes to a site)
                         "adsbFeed"))
            c.remove(k)
        // ★★★ beta96 no landing map / kept mode either — PUT empty, not removed: the engine reads the map off the config JSON
        //     (setVibeServerFmDefaults), and an absent key would leave the owner's kept VDL2 in force for the scan
        c.put("landingMap", ""); c.put("landingModes", ""); c.put("mapKeep", false); c.put("singleMode", ""); c.put("bgMode", "")   // ★ b96-bgsplit nor a background mode
        c.put("advertise", false)
        c.put("maxUsers", 1)
        c.put("centerFreq", 225_648_000.0)   // 12B, as before — DAB entry moves it to the block anyway
        c.put("sampleRate", 2_048_000.0)
        return c
    }

    /** ★ `serveOnLan` is REQUIRED, never defaulted: false only for the private DAB scan engine — see
     *  privateScanConfig. A default would let a new caller serve the LAN without deciding to. */
    /** ★ `keepRadioAlive` is REQUIRED too, for the same reason: it needs a Context for its default, which this
     *  function has never had, and a defaulted parameter is how a new start path ships without it. Callers pass
     *  keepRadioAlive(ctx, cfg). */
    /** ★ Where the boosted-rate guard lives (vibe_rate_guard.h): one radio per phone, so one file. */
    fun rateGuardBase(filesDir: File): String = File(filesDir, "vibe_rate_guard").absolutePath

    fun applyAndStart(cfgIn: JSONObject, fd: Int, vendorId: Int, productId: Int, filesDir: File,
                      serveOnLan: Boolean, keepRadioAlive: Boolean): Int {
        // ★★★ beta96 a Simple server runs its view (local network only) — on EVERY start path: the screen, the restore,
        //     a restart for the /setup page. The stored config itself is never changed here.
        val cfg = effective(cfgIn)
        val centerFreq = cfg.n("centerFreq", 100_000_000.0)
        val sampleRate = cfg.n("sampleRate", 2_400_000.0)
        // ★★★ THE RESTING GAIN IS ALSO THE STARTING GAIN, and until now it was neither.
        //     The server screen promises "where the radio sits BEFORE ANYONE CONNECTS, and where it
        //     returns when they leave" — but the shim only applies it at the idle PARK
        //     (applyRestGain: "everybody has left"), so a freshly started server never used it. And
        //     with no gain given at all the shim does not fall back to auto: it starts at the
        //     tuner's MINIMUM and says so in the log ("no setting yet — starting at the tuner's
        //     minimum … (never auto)") — 0.0 dB on an R820T.
        //  ★★ So an owner who set 12.5 dB got 0.0 dB on every start, and the web client's slider was
        //     telling the exact truth about it: "still 0 gain set, although with stations coming in
        //     I suspect it is not 0 and this is a display issue" (Stuart, 2026-08-21). It was not a
        //     display issue — the radio really was at minimum, and a strong local FM station came
        //     through anyway, which is what made it look like one.
        //  ★ An explicit gainTenthDb still wins, for a caller that means a specific starting gain.
        val restGain   = cfg.i("restGain", -1)
        val gain       = if (cfg.has("gainTenthDb")) cfg.i("gainTenthDb", -1) else restGain
        val fftSize    = cfg.i("fftSize", 1024)
        val fftRate    = cfg.n("fftRate", 20.0)
        val mode       = cfg.s("mode", "nfm").ifEmpty { "nfm" }

        // Give the shim a file for its bookmarks BEFORE it starts, so it loads the saved set and
        // then saves every change itself. The JS side cannot be relied on: it is backgrounded while
        // serving, where its timers are suspended.
        VibeLocalSDR.setBookmarksPath(File(filesDir, "vibe_bookmarks.json").absolutePath)
        VibeLocalSDR.setVibeServerAuth(pin(cfg))
        VibeLocalSDR.setVibeServerLimits(cfg.n("maxBandwidthHz", 0.0), cfg.n("maxFftRate", 0.0))
        VibeLocalSDR.setVibeServerCompressAudio(cfg.b("compressAudio", true))
        // ★ Diagnostic: the password itself is NEVER logged — only whether one arrived, and how
        //   long it is. Enough to tell "the setting did not reach the shim" from "the shim ignored
        //   it", which is exactly the question that cost an evening.
        Log.i(TAG, "cfg: adminPw=${cfg.s("adminPassword").length} chars, " +
                   "limitMin=${cfg.i("sessionLimitMin", 0)}, uncomp=${cfg.i("uncompressedAudio", 0)}, " +
                   "restGain=${cfg.i("restGain", -1)}")
        VibeLocalSDR.setVibeServerAdminSecret(cfg.s("adminPassword"))
        VibeLocalSDR.setVibeServerUncompressedAudio(cfg.i("uncompressedAudio", 0))
        VibeLocalSDR.setVibeServerSessionLimit(cfg.i("sessionLimitMin", 0))
        VibeLocalSDR.setVibeServerSessionLimitSoft(cfg.b("sessionLimitSoft", false))
        VibeLocalSDR.setVibeServerAskBeforeTuning(cfg.b("askBeforeTuning", false))
        VibeLocalSDR.setVibeServerIdleKick(cfg.i("idleKickMin", 0))
        // ★ The battery floor — a phone on a solar panel must never run itself flat (2026-09-17).
        VibeLocalSDR.setBatteryPolicy(cfg.i("batteryPauseAt", 0), cfg.i("batteryResumeAt", 40))
        VibeLocalSDR.setVibeServerWebEnabled(cfg.b("webServer", true))
        // ★★★ beta96 VibeServer Simple: refuse every client that is not on the home network (absent = false: Full as before)
        VibeLocalSDR.setVibeServerLanOnly(cfg.b("lanOnly", false))
        /* ★★ b101 A SIMPLE SERVER's OWNER LOCATION (Stuart 12-01: "Server location (optional)") — applied here, on every start
         *  path (the screen, the restore, a restart), from its own config: a place, or none. None = the engine's sky has no
         *  owner position, and each listener gives their own (the shim's dopplerPlace). The restore does NOT re-apply Full's
         *  cached place for a Simple server (VibeServerRestore). Snapped by the screen (serverChoice.ts simpleLocationValue). */
        if (isSimple(cfgIn)) applySimpleLocation(cfg)
        // ★★★ THE CAPTURED WINDOW. Shared listening only works because everybody gets a slice of
        //     ONE window, so the centre must be pinned.
        VibeLocalSDR.setVibeServerLockedCentre(cfg.n("lockedCentre", 0.0))
        VibeLocalSDR.setVibeServerZoomSpectrum(cfg.b("zoomSpectrum", true))
        VibeLocalSDR.setVibeServerSpectrogram(cfg.b("spectrogram", false))
        // ★ 0 = park at once. 300 s matches the desktop's own default.
        VibeLocalSDR.setVibeServerIdleGrace(cfg.n("idleGraceSec", 300.0))
        // ★★★ b101 ALWAYS ON — never parked ("Power down the radio" off). Absent = false.
        VibeLocalSDR.setVibeServerAlwaysOn(cfg.b("alwaysOn", false))
        VibeLocalSDR.setKeepRadioAlive(keepRadioAlive)   // ★ before the radio opens — see keepRadioAliveDefault
        VibeLocalSDR.setVibeServerLandingInfo(
            cfg.s("antenna"), cfg.s("antennaIcon"),
            cfg.s("landingMessage"), cfg.s("landingLinkUrl"), cfg.s("landingLinkLabel"))
        VibeLocalSDR.setOtherServers(cfg.s("otherServers"))   // ★★★ "Other servers I host" (vibe_other_servers.h)
        // ★ The external antenna switch, the per-band aerial list and the lock (2026-10-09) — see setAntennaSwitch.
        VibeLocalSDR.setAntennaSwitch(cfg.s("antennaSwitch"), cfg.s("antennaMap"), cfg.b("antennaLocked", false))
        VibeLocalSDR.setAntennaBands(cfg.s("antennaRanges"), cfg.s("antennaFilters"))
        // ★ V12 the owner's names for the radio's own antenna ports (ServerModeScreen) — see setAntennaPortNames.
        VibeLocalSDR.setAntennaPortNames(cfg.s("antennaNames"))
        // ★ b101 what each port covers, which is preferred, and "Switch aerial automatically by band" — see setAntennaPorts.
        VibeLocalSDR.setAntennaPorts(cfg.s("antennaPorts"))

        // ★★★ WHERE A NEW LISTENER STARTS — told to the engine, not only used as the start frequency.
        //     The daemon has always done this (main.cpp → setVibeServerLanding); this boot never did,
        //     so on the phone and the TV a new session was never landed at all. The app sends
        //     centerFreq + mode only when the owner set a landing, so absent = no landing, as before.
        if (cfg.has("centerFreq") && cfg.s("mode").isNotEmpty())
            VibeLocalSDR.setVibeServerLanding(centerFreq, mode)
        else
            VibeLocalSDR.setVibeServerLanding(0.0, "")
        // ★★★ AND A DAB STATION AS THE LANDING (Stuart, 2026-09-28). Refused here as well as in the
        //     engine when "dab" is blocked: a config that says both must never land on DAB.
        val dabBlocked = cfg.s("blockedModes").split(',', ';', ' ').any { it.trim().equals("dab", true) }
        VibeLocalSDR.setVibeServerLandingDab(
            if (dabBlocked) -1 else cfg.i("landingDabChannel", -1),
            if (dabBlocked) 0 else cfg.i("landingDabSid", 0))
        // ★★ V12: ADS-B as the landing, and keep it running when nobody is connected (only with the landing). The engine
        //    ignores both where ADS-B cannot run on this radio (vsAdsbWhyNot), so a blocked ADS-B never lands either.
        val adsbLand = cfg.b("landingAdsb", false)
        VibeLocalSDR.setVibeServerLandingAdsb(adsbLand, adsbLand && cfg.b("adsbKeepRunning", false))
        // ★★ The owner's Broadcast FM defaults (fmDeemph, fmStereo, fmNr, fmIms, fmCeq, fmAutoBw, fmNb) and REMEMBER /
        //    RETURN (fmRemember) — the engine reads those keys off the config itself (vibe_fm_defaults.h), so there is no
        //    second list here to fall out of step. Absent = the defaults (NR off, the rest on, de-emphasis by region).
        // ★★★ beta96 …and THE LANDING MAP off the same JSON: "landingMap" / "landingModes" / "mapKeep" (VDL2, ACARS, AIS, the VOR
        //     map kept running — vsMapFromConfigJson in the engine; ADS-B stays with setVibeServerLandingAdsb above, mirrored)
        //     and "singleMode" (the single-mode radio, enforced over blockedModes)
        VibeLocalSDR.setVibeServerFmDefaults(cfg.toString())
        // ★★ The multiplex (and station) it was LEFT on, surviving a restart — see the JNI note.
        VibeLocalSDR.setDabMemoryPath(File(filesDir, "vibe_dab_memory.txt").absolutePath)
        // ★ The owner's name for the radio ("SDR display name"); blank = the USB port's name, as before.
        VibeLocalSDR.setRadioLabel(cfg.s("radioLabel").trim())
        /* ★★★ V12 BACKGROUND DECODING AND THE GALLERY (Server mode → WHEN NOBODY IS LISTENING / GALLERY) — the calls
         *  vibeserver/main.cpp makes from the radio's bgDecode and the server's galleryMb / galleryPublic / gallerySaveLive.
         *  Always applied to a definite value, so a profile from a previous run can never outlive the config: absent =
         *  "" = off. The gallery's defaults are the Setup page's (100 MB, everyone may see it, listeners' decodes kept). */
        VibeLocalSDR.setGallery(galleryDir(filesDir).absolutePath, cfg.n("galleryMb", 100.0).coerceAtLeast(0.0),
                                cfg.b("galleryPublic", true), cfg.b("gallerySaveLive", true),
                                cfg.s("radioLabel").trim().ifEmpty { lastUsbModel }, lastUsbSerial)
        // ★★ V12 beta94 THE COMMUNITY MAP (vibe_community.h): the owner's "Share to the VibeSDR community map" — absent = OFF.
        VibeLocalSDR.setCommunityMap(cfg.b("communityMap", false))
        // ★★ V12 beta98 maps + gallery on the landing screen / the directory — absent = "maps+gallery" on the landing only (today)
        VibeLocalSDR.setLandingLinks(cfg.s("landingLinks").ifEmpty { "maps+gallery" }, cfg.s("landingLinksWhere").ifEmpty { "landing" })
        VibeLocalSDR.setCommunityModesOff(cfg.s("communityOff"))   // ★ the modes the owner leaves out ("" = all)
        /* ★★ V12 beta90 PSK REPORTER / WSPRnet / THE DMR ID LOOKUP (Server mode → PSK REPORTER) — the calls main.cpp makes
         *  from the server's pskrOn / pskrCall / pskrAntenna / wsprnetOn / dmrIdLookup. Always a definite value: absent =
         *  OFF. The grid comes from RECEIVER LOCATION (a manual place only); no place = no grid, said on the screen. */
        run {
            val loc = cfg.optJSONObject("serverLocation")
            val placed = loc != null && loc.optString("mode") == "manual" && loc.has("lat") && loc.has("lon")
            VibeLocalSDR.setSpotReporting(cfg.b("pskrOn", false), cfg.s("pskrCall").trim(),
                if (placed) loc!!.optDouble("lat") else Double.NaN, if (placed) loc!!.optDouble("lon") else Double.NaN,
                cfg.s("pskrAntenna").trim(), cfg.s("antennaNames"), cfg.b("wsprnetOn", false), cfg.s("wsprnetCall").trim(),
                cfg.b("pskrStatsOn", false))   // ★★ 12-10 PSK Reporter's own 24 h totals
            VibeLocalSDR.setDmrIdLookup(cfg.b("dmrIdLookup", false))
        }
        run {
            val why = VibeLocalSDR.setBackgroundDecoding(cfg.s("bgDecode"))
            if (why.isNotEmpty()) Log.w(TAG, "background decoding not applied: $why")
        }
        /* ★★★ V12 THE IDLE DX SCANNER (Server mode → WHEN NOBODY IS LISTENING → DX Scanner) — main.cpp's setDxScan and its
         *  log file (one per radio there; the phone serves one). Always a definite value: absent = "" = off. */
        VibeLocalSDR.setDxLogFile(File(filesDir, "dxlog.json").absolutePath)
        run {
            val why = VibeLocalSDR.setDxScan(cfg.s("dxScan"))
            if (why.isNotEmpty()) Log.w(TAG, "DX scanner not applied: $why")
        }
        /* ★★ V12 beta96 SHARE ADS-B WITH FLIGHT TRACKERS (Server mode → SHARE ADS-B WITH FLIGHT TRACKERS) — main.cpp's
         *  setAdsbFeed. Always a definite value: absent = "" = off (the Beast port closed, no pushes). */
        run {
            val why = VibeLocalSDR.setAdsbFeed(cfg.s("adsbFeed"))
            if (why.isNotEmpty()) Log.w(TAG, "ADS-B flight-tracker sharing not applied: $why")
        }
        /* ★★ V12 beta96 SERVER-LEVEL AIRCRAFT FEED SOURCES (Server mode → AIRCRAFT FEEDS FROM OTHER RECEIVERS) — main.cpp's
         *  applyAircraftFeeds for a one-process server. Always a definite value: absent = "" = none. */
        run {
            val why = VibeLocalSDR.setAircraftFeeds(cfg.s("aircraftFeeds"))
            if (why.isNotEmpty()) Log.w(TAG, "aircraft feeds not applied: $why")
        }
        // ★★ V12 beta96 the standalone AIR & SEA map's limits (Server mode → AIR & SEA MAP): absent = 20 viewers, no time limit
        VibeLocalSDR.setAirSeaViewers(cfg.i("mapViewers", 20).coerceIn(0, 1000), cfg.i("mapTimeMin", 0).coerceIn(0, 1440))
        // ★★ b101 LIVE NOW's limit (Server mode → MAPS AND GALLERY): absent = 10 viewers
        VibeLocalSDR.setGalleryLiveViewers(cfg.i("galleryLiveViewers", 10).coerceIn(0, 1000))
        /* ★★★ b101 (audit 12-05) THE OWNER'S HEAT RULE (Server mode → DECODERS AT ONCE; the page's Processor card) — main.cpp's
         *  applyHeatRule for a one-process server. Absent = OFF, 90 °C (Linux's defaults); always a definite value. */
        VibeLocalSDR.setHeatRule(cfg.b("heatShed", false), cfg.i("heatShedC", 90).coerceIn(40, 125))
        /* ★★★ b101-setup-parity (Stuart 12-05: full Setup parity on phone, TV and web) — the Setup page's switches that had no
         *  hook here: Hide DC spike (RadioConfig::dcRepair, display only), a shared dial's per-listener extras
         *  (sharedExtras), both absent = ON as on Linux; DAB own station per listener (dabOwnStation, absent = -1, the
         *  benchmark's rule). main.cpp's setters, always a definite value, so a switch from an older run never outlives it. */
        VibeLocalSDR.setDcSpikeRepair(cfg.b("dcRepair", true))
        VibeLocalSDR.setSharedExtras(cfg.b("sharedExtras", true))
        VibeLocalSDR.setDabOwnStation(cfg.i("dabOwnStation", -1).coerceIn(-1, 1))
        // ★★ V12 VibeAGC for SDRplay — the owner's choice; absent = 0 = automatic (on with the OpenRSP driver).
        VibeLocalSDR.setRspVibeAgc(cfg.i("rspVibeAgc", 0).coerceIn(0, 2))
        /* ★★★ THE SDRplay CARD (Server mode → SDRPLAY), the keys and defaults of RadioConfig — vibeserver_config.h: notches
         *  off, automatic notching off, listeners may toggle them, the model-only filters off, DAB decimation off, RF AGC off,
         *  a separate DAB AGC target ON at -40 dBFS, the IF AGC target -30 (SDRplay's own) unlocked. Before the radio opens,
         *  as main.cpp does; every value definite (the process outlives a server). Inert on any radio but an RSP. */
        VibeLocalSDR.setRspFrontEnd(
            cfg.b("rfNotch", false), cfg.b("dabNotch", false), cfg.b("autoNotch", false), cfg.b("userNotch", true),
            cfg.b("rspAmNotch", false), cfg.b("rspHdr", false), cfg.b("rspExtRef", false), cfg.b("rspDabDecim", false),
            cfg.b("rfAgc", false), cfg.b("dabAgcOverride", true), cfg.i("dabAgcTarget", -40).coerceIn(-60, -10),
            cfg.i("agcSet", -30).coerceIn(-72, -10), cfg.b("agcSetLock", false))
        // ★★ The Airspy HF+'s calibration in ppb (0 = the radio's own) — inert on any other radio.
        VibeLocalSDR.setAhfPpb(cfg.i("ppb", 0))

        // ── ★★★ ADVANCED MODE ───────────────────────────────────────────────────────────────────
        // ★★ Always applied to a DEFINITE value, never "only when advanced". A limit left set from
        //    a previous run would outlive the mode that asked for it, with no way for the owner to
        //    see why.
        run {
            val adv = cfg.b("advanced", false)
            // ★ Bans and the log are recorded in BOTH modes and only DISPLAYED in Advanced — so
            //   switching a receiver public later arrives with its history already there.
            VibeLocalSDR.setAdminPaths(File(filesDir, "vibe_bans.json").absolutePath,
                                       File(filesDir, "vibe_connlog.json").absolutePath)
            VibeLocalSDR.setPublicSharing(adv)
            // ★★★ THE TUNNEL'S LOOPBACK TRUST HAS TO SURVIVE A SERVER RESTART, and this line is
            //     where it was being lost. cloudflared connects from 127.0.0.1, so the listing
            //     switch adds loopback to the trusted-proxy list when it starts the tunnel — but
            //     EVERY SETTINGS SAVE RESTARTS THE SERVER and this ran again with the owner's
            //     config, silently dropping it while the tunnel was still up. From that moment
            //     every listener read as 127.0.0.1 again, which is EXEMPT from the session limit:
            //     the countdown disappeared, and with it the limit it was counting down to
            //     (Stuart, 2026-08-22 — "the iPhone browser wasnt showing the 30 minute countdown").
            //     ★★ Exactly the failure local_sdr_shim.cpp already records from 2026-08-09: "the
            //        demo went behind a Cloudflare tunnel and the countdown vanished ... a receiver
            //        that had stopped enforcing anything at all."
            //  ★ So the trust is DERIVED on every start from whether the tunnel is running, not
            //    set once and hoped for. Loopback only — see VibeTunnel.applyLoopbackTrust.
            VibeTunnel.applyLoopbackTrust(
                VibeTunnel.isTunnelRunning(), if (adv) cfg.s("trustedProxies") else "")
            // ★★★ THE CAP WINS WHERE IT IS SET, and where it is not we derive it from the old
            //     switch — absent = 1, the safe default, because an older config must not read as
            //     "allow everything". 0 = no limit; 2 is the A/B case (see maxRadiosPerIp).
            VibeLocalSDR.setMaxRadiosPerIp(
                cfg.i("maxRadiosPerIp", if (cfg.b("oneRadioPerIp", true)) 1 else 0).coerceAtLeast(0))
            VibeLocalSDR.setMaxUsers(if (adv) cfg.i("maxUsers", 1).coerceAtLeast(1) else 1)
            VibeLocalSDR.setTuneLimits(
                if (adv) cfg.s("allowRanges") else "",
                if (adv) cfg.s("blockRanges") else "")
            /* ★ NOT gated on `adv`. Blocking a mode this receiver cannot usefully do is a
             *  property of the RADIO and its aerial, like the resting gain below — not of
             *  sharing or management, which is what Advanced governs. An HF-only radio should
             *  not offer WFM whether or not its owner has opened the Advanced pane. */
            // ★★ A radio that fell over at a boosted rate — FIRST: a run that died there turns the rate switch off below.
            VibeLocalSDR.setRateGuardBase(rateGuardBase(filesDir))
            VibeLocalSDR.setDabPolicy(cfg.b("dabRateBoost", false), cfg.b("adsb256", false), cfg.b("ism256", false), cfg.s("blockedModes"))
            // ★ Absent = -1 = the build's default, so the main app (which never sends it) is unchanged.
            VibeLocalSDR.setDabScanLabels(cfg.i("dabScanLabels", -1))
            // ★ Raw IQ out — the owner's mode and cap, same source as every other setting here.
            // ★ Decoders at once (B6). Absent/0 = this device's default — applied on EVERY start, so a
            //   limit from a previous run can never outlive the config that set it.
            VibeLocalSDR.setDecoderMax(cfg.i("decoderMax", 0).coerceAtLeast(0))
            // ★ V12 the RTTY skimmer's search workers — the same rule: absent/0 = this device's default, every start
            VibeLocalSDR.setRttySkimWorkers(cfg.i("rttySkimWorkers", 0).coerceIn(0, 8))
            /* ★★★ READ AS NUMBERS (cfg.i), NOT optString().toIntOrNull() (2026-11-04). The app's map arrives through
             *  ReadableMap.toHashMap, where every number is a DOUBLE, and org.json's optString of 1.0 is "1.0" —
             *  toIntOrNull() of that is null, so a fresh Start fell back to the default every time: VFO B could never be
             *  switched off, raw IQ never on, the blanker never changed. A crash restore re-parses the stored JSON
             *  (where 1.0 is written "1"), which is why it only ever went wrong on the ordinary path. cfg.i takes both. */
            VibeLocalSDR.setRawIq(cfg.i("rawIq", 0), cfg.i("rawIqMax", 0), cfg.i("rawIqLanMaxHz", 0))
            // ★ Wide impulse blanker — off / auto (HF only) / on; auto when unset.
            VibeLocalSDR.setNbWide(cfg.i("nbWide", 1).coerceIn(0, 2))
            // ★★ V12 VFO A/B — the owner's switch; on when unset.
            VibeLocalSDR.setVfoB(cfg.i("vfoB", 1) != 0)
            // ★★★ THE RESTING GAIN IS NOT AN ADVANCED SETTING, AND GATING IT ON `adv` THREW IT AWAY.
            //     The server screen offers STARTING GAIN in BOTH modes — deliberately, and its own
            //     comment says so ("One control, one value — it was not duplicated into Advanced")
            //     — while this applied it only in Advanced. So a Simple-mode owner set a safe
            //     resting gain, watched it stick in the UI, and got AUTO on every single start.
            //     That is Stuart's "the safe gain setting i set in the menu is being set to 0db
            //     every time i load in" (2026-08-21), and it was never the restore path at all:
            //     it happened on EVERY start, restore merely being one of them.
            //  ★★ It is a property of the RADIO — where the dongle sits before anyone connects and
            //     what it returns to when they leave — not of sharing or management, which is what
            //     Advanced actually governs. Offering a control in a mode that ignores it is the
            //     no-op control AGENTS.md forbids.
            //  ★ The per-band CEILINGS and the AGC lock stay Advanced: those are limits imposed on
            //    other listeners, which is a sharing decision and meaningless with one user.
            //  ★ One JNI call carries all three; only the ARGUMENTS differ by mode. The native side
            //    keeps them independent (setGainLimits / setRestGain / setAgcLock are separate
            //    there), so an empty limit list with a real resting gain is a perfectly ordinary
            //    combination — which is exactly what Simple mode wants.
            // ★★★ GAIN AUTOMATION, IN BOTH MODES. Protection defaults ON — it can only ever
            //     prevent clipping, so there is nothing to opt into. AGC defaults OFF, because it
            //     may raise the gain ABOVE the owner's figure and that has to be asked for.
            //  ★ Not gated on `adv`: an overloading front end is not a sharing decision, and the
            //    starting gain it works against is offered in Simple mode too.
            // ★ Manual is manual: the first argument is the removed overload-protection flag and
            //   is now ignored by the shim. Passed false so a stored config carrying it cannot
            //   resurrect the behaviour.
            VibeLocalSDR.setGainAutomation(
                false, cfg.b("rtlAgc", false) || cfg.b("agcLock", false))
            // ★ The IF filter following the zoom, applied beside the AGC because they are the pair
            //   an owner sets once and expects to stay set — see RadioConfig::tunerBwAuto.
            VibeLocalSDR.setTunerBwAuto(cfg.b("tunerBwAuto", false))
            // ★★ SAY WHAT IS HOSTING THIS SERVER. The engine's own version travels in `version`
            //    and is comparable with the Pi and the Mac; this names the wrapper, so a phone is
            //    not read as being six major versions ahead of them. Taken from BuildConfig so it
            //    cannot drift from the app that is actually running.
            VibeLocalSDR.setServerHost("VibeSDR " + BuildConfig.VERSION_NAME + " for Android")
            VibeLocalSDR.setGainLimits(
                if (adv) cfg.s("gainLimits") else "",
                restGain,
                adv && cfg.b("agcLock", false),
                // ★ The per-band IF ceilings, in the same call as the gain ceilings they sit
                //   beside on the setup page — see the note below about applying half a screen.
                if (adv) cfg.s("ifBwLimits") else "")
            // ★ In the same breath as the ceilings they reinterpret: the lock decides whether those
            //   figures are a limit or the setting, so a path that applies one without the other
            //   enforces half of what the screen shows.
            VibeLocalSDR.setGainLock(
                if (adv) cfg.s("gainLocks") else "",
                if (adv) cfg.s("gainSplits") else "",
                adv && cfg.b("rateLock", false),
                if (adv) cfg.s("gainCurves") else "")
        }
        VibeLocalSDR.setVibeServerLockedRate(cfg.n("lockedRate", 0.0))
        VibeLocalSDR.setServeOnLan(serveOnLan)

        // ★★ b100 the saved benchmark (VibeBenchmark's file) before the radio opens: an R6 HF+ picks 1475 / 1024 from it
        VibeLocalSDR.setBenchmarkResult(try { File(filesDir, "benchmark.json").takeIf { it.exists() }?.readText() } catch (_: Throwable) { null })
        val port = VibeLocalSDR.startSpectrum(
            fd, vendorId, productId, centerFreq, sampleRate, gain, fftSize, fftRate, mode)

        // ★★★ THE AGC IS APPLIED AGAIN HERE, AFTER THE RADIO IS OPEN, AND THAT IS THE POINT.
        //     setGainAutomation above runs BEFORE startSpectrum, when there is no device — and
        //     turning the AGC on has to read the tuner's gain table to raise the CEILING to its
        //     maximum. With no device it sets the flag and returns, leaving the ceiling unset, and
        //     the loop does nothing at all without one.
        //  ★★ So an owner who switched the AGC on in the server screen got a server that came up
        //     with it inert, and the first listener to toggle it in the client was not enabling a
        //     feature — they were doing the job this line should have done. Stuart, 2026-08-21:
        //     "when the AGC switch is enabled in the GUI I still have to enable it manually in the
        //     menu of the client". The same fault existed on Linux and is fixed the same way.
        //  ★★ AND setVibeAgcRtl HAD TO CHANGE FOR THIS TO WORK AT ALL: it used to return whenever the
        //     flag was unchanged, so calling it a second time did nothing — the flag already
        //     agreed. It now asks whether the CEILING has been applied, not whether the flag moved.
        // ★ The lock implies the AGC — see the same rule on the server (main.cpp) and in the
        //   setup page. Locking a loop that is not running locks nothing.
        if (port > 0) VibeLocalSDR.setGainAutomation(
            false, cfg.b("rtlAgc", false) || cfg.b("agcLock", false))
        if (port > 0) VibeLocalSDR.setTunerBwAuto(cfg.b("tunerBwAuto", false))
        /* ★★ THE FRONT END, as the Linux setup page sets it (2026-09-17): frequency correction,
         *    direct sampling (manual or automatic below a frequency) and a converter in front of the
         *    radio. -1 / 0 / absent leave the radio as it is, which is what an old config means. */
        if (port > 0) {
            /* ★★★ THE BIAS-T TRAVELS IN THE CONFIG NOW (2026-09-29). It used to be sent by the settings
             *  screen AFTER start() returned — so the crash restore, the attach resume and the private DAB
             *  scan engine, none of which have that screen, all ran with no DC on a powered aerial. Absent
             *  = leave the radio as it is (an older stored config, or a radio with no bias-T). */
            if (cfg.has("biasT")) VibeLocalSDR.setBiasTee(cfg.b("biasT", false))
            if (cfg.has("ppm")) VibeLocalSDR.setPpm(cfg.i("ppm", 0))
            val ds = cfg.i("directSampling", -1)
            if (ds >= 0) VibeLocalSDR.setDirectSampling(ds)
            VibeLocalSDR.setAutoDirectSampling(cfg.b("autoDirectSampling", false), cfg.n("directSamplingBelowHz", 24e6))
            VibeLocalSDR.setConverter(cfg.n("converterOffsetHz", 0.0), cfg.n("converterInputLoHz", 0.0), cfg.n("converterInputHiHz", 0.0))
        }
        // ★ The public listing is put back by the CALLERS, which hold a Context — see
        //   VibeTunnel.restoreIfWanted. This object only has a File.
        return port
    }
}
