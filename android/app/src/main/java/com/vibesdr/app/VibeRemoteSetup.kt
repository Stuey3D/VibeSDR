package com.vibesdr.app

import android.content.Context
import android.hardware.usb.UsbManager
import android.util.Log
import org.json.JSONObject

/**
 * ★★★ REMOTE ACCESS TO SERVER SETTINGS — and the phone's server settings, kept in ONE place (beta88, 2026-11-20).
 *
 * Stuart: "can we expose the android server settings via the /setup page like we do on linux servers … Make it an option
 * called remote access to server settings … When a setting is changed in the remote setup page the setting changes on the
 * device menu too so its mirrored and both views show the current status."
 *
 * ★★ ONE TRUTH, IN THE SERVER'S PROCESS. The settings are the config the server is started and restored from (the keys
 *    VibeServerBoot reads), stored here (filesDir/vibe_server_settings.json). Three readers, one copy:
 *      • the phone's screen — reads it when it opens, writes it as the owner changes things (settings.put), and is TOLD
 *        when the page changed something (the "settings" event through VibeServerLink), so it redraws at once;
 *      • the /setup page — GET/POST /vibeserver/config, translated by vibe_android_setup.h, through the JNI upcalls below;
 *      • the restore — VibeServerRestore's config follows every change (replaceConfig), so a server Android brings back
 *        is the server as it is NOW, not as it was at the last Start.
 *    It lives in the server's process because that is the one that is there when the UI is not (a WebView update, the UI
 *    killed for memory): the page must work on a phone nobody has opened all week.
 *
 * ★★ THE SWITCH IS THE OWNER'S, OFF BY DEFAULT, AND NEEDS THE ADMIN PASSWORD. Off: the handlers are not registered, and
 *    /vibeserver/config answers 501 exactly as it always has on a phone; /setup is not served. On: the shim's own gate —
 *    the admin password's nonce + HMAC challenge, the brute-force lockout, "no password set = refused" — guards it, the
 *    same code the Linux /setup uses (local_sdr_shim.cpp, audit 2026-10-03). The password is the one the owner TYPED on
 *    the phone; nothing here makes one up (feedback: admin passwords typed by the owner, never generated).
 * ★ Device-only settings (battery optimisation, start when power returns, the USB grant, keep radio alive) are shown on
 *   the page read-only, with "change it on the phone": Android's own dialogs are the only way to set the first three.
 */
object VibeRemoteSetup {
    private const val TAG = "VibeRemoteSetup"
    private const val STORE = "vibe_server_settings.json"
    private const val FLAG = "vibe_remote_setup"

    @Volatile private var appCtx: Context? = null
    private fun remember(ctx: Context) { if (appCtx == null) appCtx = ctx.applicationContext }

    // ── The store ────────────────────────────────────────────────────────────────────────────────────────────────

    /** ★★★ b101 THE OWNER EMPTIED THE PASSWORD FIELD ON PURPOSE (VibeConfigGuard.CLEAR_MARK) — the one state in which a
     *  missing password is NOT healed from the restore's copy or a backup. Set or cleared beside every save. */
    private const val PW_CLEARED = "vibe_admin_pw_cleared"
    private fun pwCleared(ctx: Context) = java.io.File(ctx.filesDir, PW_CLEARED).exists()
    private fun notePassword(ctx: Context, cfg: JSONObject, ownerCleared: Boolean) {
        val f = java.io.File(ctx.filesDir, PW_CLEARED)
        try {
            if (cfg.optString(VibeConfigGuard.PW, "").isNotEmpty()) f.delete()
            else if (ownerCleared) f.writeText("1")
        } catch (_: Throwable) {}
    }
    @Volatile private var recoveryLogged: String? = null

    /**
     * ★★★ b101 READ-ONLY AND SELF-HEALING (VibeConfigGuard.choose). The store first; a store that is missing,
     * unreadable or empty falls back to the restore's copy (K_CONFIG), then to the newest Start backup — and a password
     * missing from the chosen one is taken from the next that has it unless the owner cleared it. Never writes: this is
     * also read from the UI's process when the server's process does not answer; the next save persists what it chose.
     */
    @Synchronized
    fun settings(ctx: Context): JSONObject {
        remember(ctx)
        val f = java.io.File(ctx.filesDir, STORE)
        val store: JSONObject? = if (f.exists()) try { JSONObject(f.readText()) } catch (t: Throwable) {
            Log.w(TAG, "settings unreadable: $t"); null } else null
        // ★ The common case costs nothing more: a store with its password needs no other source.
        if (store != null && store.length() > 0 && (store.optString(VibeConfigGuard.PW, "").isNotEmpty() || pwCleared(ctx)))
            return store
        val c = VibeConfigGuard.choose(store, VibeServerRestore.storedConfig(ctx), { VibeConfigGuard.readBackups(ctx.filesDir) },
                                       pwCleared(ctx))
        if (c.recovered != null && c.recovered != recoveryLogged) {
            recoveryLogged = c.recovered
            Log.w(TAG, "server settings RECOVERED: ${c.recovered} (the store ${if (store == null) "was missing or unreadable" else "had no admin password"})")
            try { VibeServerRestore.breadcrumb(ctx, "settings recovered: ${c.recovered}") } catch (_: Throwable) {}
        }
        return c.cfg
    }

    @Synchronized
    private fun save(ctx: Context, cfg: JSONObject) {
        val dir = ctx.filesDir
        val tmp = java.io.File(dir, "$STORE.tmp")
        tmp.writeText(cfg.toString())
        if (!tmp.renameTo(java.io.File(dir, STORE))) { java.io.File(dir, STORE).writeText(cfg.toString()); tmp.delete() }
        VibeServerRestore.replaceConfig(ctx, cfg)
    }

    /** ★ A Start (the screen's, or a restore) writes the config it started with WHOLE — Start is the owner's full answer. */
    fun onStarted(ctx: Context, cfg: JSONObject) {
        remember(ctx)
        try {
            // ★★★ b101 …except an empty admin password, which never replaces a stored one unless the owner cleared it.
            val cleared = VibeConfigGuard.ownerCleared(cfg)
            val keep = synchronized(this) { VibeConfigGuard.keepPassword(settings(ctx), cfg).also { save(ctx, it); notePassword(ctx, it, cleared) } }
            // ★★★ b101 and a dated copy of every successful Start, the last three (VibeConfigGuard).
            if (!VibeConfigGuard.writeBackup(ctx.filesDir, keep, System.currentTimeMillis())) Log.w(TAG, "could not keep a backup of the settings")
        } catch (t: Throwable) { Log.w(TAG, "could not keep the settings: $t") }
        applySwitch(ctx)
    }

    /** settings.get — for the phone's screen. Never the admin password: the screen has its own copy, and this crosses a
     *  process boundary into JavaScript. */
    fun settingsGet(ctx: Context): JSONObject {
        val s = JSONObject(settings(ctx).toString())
        val hasPw = s.optString("adminPassword", "").isNotEmpty()
        s.remove("adminPassword")
        return VibeServerOps.ok().put("settings", s).put("remote", remoteOn(ctx)).put("hasAdminPassword", hasPw)
            .put("hasStore", java.io.File(ctx.filesDir, STORE).exists())
    }

    /** ★★★ b101 settings.adminRecover — the screen's OWN copy of the admin password was lost or never read (an
     *  AsyncStorage that did not open), while the server still has it. Asked for only by the app's own screen, through
     *  its own binder (no HTTP route); the screen keeps the password in its own storage anyway (vs_adminpw). */
    fun adminRecover(ctx: Context): JSONObject =
        VibeServerOps.ok().put("password", settings(ctx).optString(VibeConfigGuard.PW, ""))

    /**
     * settings.put — the phone's screen sends the config its Start would send (`settings`, whole). It REPLACES the store
     * (the screen is the full editor), except that keys the screen does not send are kept (a newer page's, say).
     * No event back to the screen: it is the source.
     */
    fun settingsPut(ctx: Context, a: JSONObject): JSONObject {
        val incoming = a.optJSONObject("settings") ?: return VibeServerOps.fail("bad_settings", "no settings were sent")
        synchronized(this) {
            val cur = settings(ctx)
            // ★★★ b101 AN EMPTY PASSWORD FIELD IS NOT "NO PASSWORD". The screen sends its whole form here as the owner
            //     edits; a screen whose own copy was not read (or was lost) sent "" and this merge wrote it over the
            //     stored password. Only the owner's own clear (CLEAR_MARK) removes it.
            val cleared = VibeConfigGuard.ownerCleared(incoming)
            val safe = VibeConfigGuard.keepPassword(cur, incoming)
            val keys = safe.keys()
            while (keys.hasNext()) { val k = keys.next(); cur.put(k, safe.get(k)) }
            if (cleared) cur.remove(VibeConfigGuard.PW)
            if (a.optBoolean("dropLanding", false)) { cur.remove("centerFreq"); cur.remove("mode") }
            save(ctx, cur)
            notePassword(ctx, cur, cleared)
        }
        // ★ No admin password left = the remote door closes (the shim would refuse everyone anyway; say so honestly).
        if (remoteOn(ctx) && settings(ctx).optString("adminPassword", "").isEmpty()) setRemoteAccess(ctx, false)
        return VibeServerOps.ok()
    }

    // ── The switch ───────────────────────────────────────────────────────────────────────────────────────────────

    fun remoteOn(ctx: Context): Boolean = try { java.io.File(ctx.filesDir, FLAG).readText().trim() == "1" } catch (_: Throwable) { false }

    fun setRemoteAccess(ctx: Context, on: Boolean): JSONObject {
        remember(ctx)
        if (on && settings(ctx).optString("adminPassword", "").isEmpty())
            return VibeServerOps.fail("no_admin_password",
                "Set an admin password first — it is what the remote settings page asks for. Type one you will remember.")
        try { java.io.File(ctx.filesDir, FLAG).writeText(if (on) "1" else "0") }
        catch (t: Throwable) { return VibeServerOps.fail("io", "could not save the switch: $t") }
        applySwitch(ctx)
        Log.i(TAG, "remote access to server settings ${if (on) "ON" else "off"}")
        VibeServerOps.emit("remote", JSONObject().put("on", on))
        return VibeServerOps.ok().put("remote", on)
    }

    /** Register (or remove) the /vibeserver/config handlers in the engine — only where the engine is loaded. */
    private fun applySwitch(ctx: Context) {
        if (!VibeLocalSDR.isLoaded()) return
        // ★★ beta96 …or a remote first-time setup window is open (the TV is showing its code / "Setup in progress").
        try { nativeEnable(remoteOn(ctx) || setupWindow) } catch (t: Throwable) { Log.w(TAG, "the engine would not take the switch: $t") }
    }

    // ── What only the phone knows, for the page's read-only card ────────────────────────────────────────────────

    private fun deviceFacts(ctx: Context, s: JSONObject): JSONObject {
        val o = JSONObject()
        o.put("batteryOptimisation", if (VibeServerWatchdog.exempt(ctx)) "off" else "on")
        o.put("startOnPowerSupported", VibeBootStart.supported())
        o.put("startOnPower", VibeBootStart.isEnabled(ctx))
        o.put("keepRadioAlive", VibeServerBoot.keepRadioAlive(ctx, s))
        val mgr = ctx.getSystemService(Context.USB_SERVICE) as? UsbManager
        val want = VibeServerRestore.storedVidPid(ctx)
        val dev = mgr?.deviceList?.values?.firstOrNull { want >= 0 && ((it.vendorId shl 16) or it.productId) == want }
            ?: mgr?.deviceList?.values?.firstOrNull { VibeRadioIds.isServableRadio(it.vendorId, it.productId) }
        o.put("radioPresent", dev != null)
        o.put("usbPermission", dev != null && mgr?.hasPermission(dev) == true)
        o.put("serving", VibeServerRestore.isShimServing())
        // ★★ What decides which controls the page may offer (vibe_android_setup.h Platform): Lite has no raw IQ, a
        //    television no battery, and the public listing needs the tunnel binary (arm64 builds only).
        o.put("lite", ctx.packageName.endsWith(".serverlite"))
        o.put("tv", ctx.packageManager.hasSystemFeature("android.hardware.type.television")
                    || ctx.packageManager.hasSystemFeature("android.software.leanback_only"))
        // ★★ b101 …and never while a VibeServer Simple runs: it is local network only, so the page draws no listing switch
        //    (a dead control — the save refuses it anyway; the app's own screen says why and offers SWITCH TO VIBESERVER FULL)
        val tunnel = try { VibeTunnel.isSupported(ctx) } catch (_: Throwable) { false } &&
                     !(VibeServerRestore.isShimServing() && VibeServerBoot.isSimple(s))
        o.put("tunnelSupported", tunnel)
        if (tunnel) o.put("listing", try {
            JSONObject(VibeTunnel.statusJson()).put("wanted", VibeTunnel.wanted(ctx))
        } catch (_: Throwable) { JSONObject() })
        // ★ An Icom's audio needs the microphone permission — Android's own prompt, on the phone only.
        if (dev != null && VibeRadioIds.driverOf(dev.vendorId, dev.productId) == "icom")
            o.put("micPermission", ctx.checkSelfPermission(android.Manifest.permission.RECORD_AUDIO)
                == android.content.pm.PackageManager.PERMISSION_GRANTED)
        return o
    }

    // ── What a page save does beyond storing: where the receiver is, and the public listing ─────────────────────

    /** ★ The page set where the receiver is: tell the engine now, in this process, so listeners and the directory see it
     *  without the phone's screen being open (the screen re-publishes it with the place's town and country when it next
     *  opens — serverSettingsMirror). Off = the name only, as the screen's publishLocation does. */
    private fun applyLocation(ctx: Context, s: JSONObject) {
        val loc = s.optJSONObject("serverLocation") ?: return
        val name = s.optString("publicName", "").trim().ifEmpty { VibeServerBoot.name(s) }
        val o = JSONObject().put("name", name)
        if (loc.optString("mode") == "manual" && loc.has("lat") && loc.has("lon")) {
            val lat = loc.optDouble("lat"); val lon = loc.optDouble("lon")
            o.put("lat", lat).put("lon", lon).put("label", loc.optString("label", ""))
            val iso = loc.optString("country", "")
            if (iso.length == 2) o.put("iso", iso)
            o.put("grid", grid(lat, lon))
        }
        try { VibeLocalSDR.setLocationJson(o.toString()); VibeServerRestore.cacheLocation(ctx, o.toString()) }
        catch (t: Throwable) { Log.w(TAG, "location from the page: $t") }
    }

    /** ★★ b101 ON TOUR from the stored settings: home = the phone's "Where this receiver is" place (it follows its moves, so
     *  the place it was set up at is home), the switch = publicOnTour. The home square goes to the directory only. */
    internal fun applyTour(ctx: Context, s: JSONObject, republish: Boolean) {
        val loc = s.optJSONObject("serverLocation")
        val home = if (loc != null && loc.optString("mode") == "manual" && loc.has("lat") && loc.has("lon"))
            grid(loc.optDouble("lat"), loc.optDouble("lon")) else ""
        try { VibeTunnel.setTour(ctx, home, s.optBoolean("publicOnTour", false), republish) }
        catch (t: Throwable) { Log.w(TAG, "on tour from the page: $t") }
    }

    private fun sameLocation(a: JSONObject?, b: JSONObject?): Boolean {
        if (a == null || b == null) return a == b
        return a.optString("mode") == b.optString("mode") && a.optBoolean("moving") == b.optBoolean("moving")
            && a.optString("label") == b.optString("label") && a.optString("country") == b.optString("country")
            && Math.abs(a.optDouble("lat", 0.0) - b.optDouble("lat", 0.0)) < 1e-6
            && Math.abs(a.optDouble("lon", 0.0) - b.optDouble("lon", 0.0)) < 1e-6
    }

    /** Maidenhead, 6 characters — the directory places a listing by it. */
    internal fun grid(lat: Double, lon: Double): String {
        if (lat.isNaN() || lon.isNaN() || lat !in -90.0..90.0 || lon !in -180.0..180.0) return ""
        val x = minOf(359.9999, lon + 180); val y = minOf(179.9999, lat + 90)
        return buildString {
            append('A' + (x / 20).toInt()); append('A' + (y / 10).toInt())
            append('0' + ((x % 20) / 2).toInt()); append('0' + (y % 10).toInt())
            append('a' + ((x % 2) * 12).toInt()); append('a' + ((y % 1) * 24).toInt())
        }
    }

    /** Why the page may not list this server now, or null — the screen's own three refusals, in its words. */
    private fun listingRefusal(s: JSONObject): String? {
        val nm = s.optString("publicName", "").trim().ifEmpty { VibeServerBoot.name(s) }
        if (nm.length < 2) return "Give this server a public name first."
        val loc = s.optJSONObject("serverLocation")
        val placed = loc != null && loc.optString("mode") == "manual" && loc.has("lat") && loc.has("lon")
        if (!placed && loc?.optBoolean("moving", false) != true)
            return "Set this receiver\u2019s location first \u2014 the directory places servers on a map."
        if (!VibeServerRestore.isShimServing()) return "Start the server first \u2014 the listing points at a receiver that has to be running."
        return null
    }

    /** ★★ List or unlist on vibesdr.net, as the phone's "List this server publicly" switch does (VibeServerOps tunnel.*),
     *  in the background — cloudflared can take a minute to hand out an address. */
    private fun applyListing(ctx: Context, want: Boolean, s: JSONObject) {
        val app = ctx.applicationContext
        Thread({
            try {
                val running = VibeTunnel.isTunnelRunning()
                if (!want) {
                    if (running || VibeTunnel.wanted(app)) {
                        VibeServerOps.call(app, "tunnel.stop", JSONObject().put("ownerProxies", s.optString("trustedProxies", "")))
                        VibeServerRestore.breadcrumb(app, "unlisted from the remote settings page")
                    }
                    return@Thread
                }
                val st = try { JSONObject(VibeLocalSDR.getVibeServerStatus()) } catch (_: Throwable) { JSONObject() }
                val port = st.optInt("port", 0)
                val loc = s.optJSONObject("serverLocation")
                val grid = if (loc != null && loc.optString("mode") == "manual") grid(loc.optDouble("lat"), loc.optDouble("lon")) else ""
                val a = JSONObject()
                    .put("name", s.optString("publicName", "").trim().ifEmpty { VibeServerBoot.name(s) })
                    .put("locator", grid).put("port", port)
                    .put("radioModel", s.optString("radioLabel", "").trim().ifEmpty { radioFacts(app).optString("model", "") })
                    .put("radioDriver", radioFacts(app).optString("driver", ""))
                    .put("antenna", s.optString("antenna", "").trim())
                    .put("coverage", s.optString("allowRanges", ""))
                    .put("locked", s.optBoolean("advanced", false) && s.optString("radioUse", "single") == "locked")
                    .put("shareForSec", s.optLong("publicShareSec", 0L))
                    .put("ownerProxies", s.optString("trustedProxies", ""))
                if (running) VibeServerOps.call(app, "tunnel.republish", a)
                else if (port > 0) VibeServerOps.call(app, "tunnel.start", a)
                VibeServerRestore.breadcrumb(app, "listed from the remote settings page")
            } catch (t: Throwable) { Log.w(TAG, "listing from the page: $t") }
        }, "vibe-remote-listing").start()
    }

    /** Which radio — the page branches its controls on the driver, as the Linux page does. From the USB ids, never by
     *  opening anything. */
    private fun radioFacts(ctx: Context): JSONObject {
        val o = JSONObject()
        val mgr = ctx.getSystemService(Context.USB_SERVICE) as? UsbManager ?: return o
        val want = VibeServerRestore.storedVidPid(ctx)
        val dev = mgr.deviceList.values.firstOrNull { want >= 0 && ((it.vendorId shl 16) or it.productId) == want }
            ?: mgr.deviceList.values.firstOrNull { VibeRadioIds.isServableRadio(it.vendorId, it.productId) }
            ?: return o
        o.put("driver", VibeRadioIds.driverOf(dev.vendorId, dev.productId))
        o.put("model", (dev.productName ?: "").trim())
        return o
    }

    // ── The engine's upcalls (JNI, on the HTTP thread that answered /vibeserver/config) ──────────────────────────

    /** {"settings":…, "device":…, "radio":…} — vibe_android_setup.h pageConfig() turns it into the page's shape. The
     *  admin password stays out of it: the page never needs to see it, and the request that reads this already proved it. */
    @JvmStatic
    fun configGetRaw(): String {
        val ctx = appCtx ?: return "{}"
        return try {
            val s = JSONObject(settings(ctx).toString())
            val facts = deviceFacts(ctx, s)
            s.remove("adminPassword")
            JSONObject().put("settings", s).put("device", facts).put("radio", radioFacts(ctx)).toString()
        } catch (t: Throwable) { Log.w(TAG, "configGetRaw: $t"); "{}" }
    }

    /** The page saved: `patch` (Android keys; a JSON null removes the key) from vibe_android_setup.h settingsPatch().
     *  Returns "" on success or the reason. Restarting is asked for, never assumed, as on Linux. */
    @JvmStatic
    fun configSetPatch(patch: String, restart: Boolean): String {
        val ctx = appCtx ?: return "the server is not ready"
        return try {
            val p = JSONObject(patch)
            // ★ An ACTION, not a setting: list / unlist now. Checked BEFORE anything is stored, so a refusal changes nothing.
            // ★★ Every page save carries the switch as the page last saw it, so only a FLIP acts (the standing instruction is
            //    VibeTunnel's own: a restart re-lists by itself) — or, while listed, a new public name or share length.
            val listing: Boolean? = if (p.has("publicListed")) p.optBoolean("publicListed") else null
            p.remove("publicListed")
            val listedNow = VibeTunnel.wanted(ctx) || VibeTunnel.isTunnelRunning()
            val before = settings(ctx)
            val offerChanged = (p.has("publicName") && p.optString("publicName") != before.optString("publicName", "")) ||
                               (p.has("publicShareSec") && p.optLong("publicShareSec") != before.optLong("publicShareSec", 0L))
            val listingAct: Boolean? = when {
                listing == null -> null
                listing != listedNow -> listing
                listing && offerChanged && VibeTunnel.isTunnelRunning() -> true   // republish with the new offer
                else -> null
            }
            val merged: JSONObject
            synchronized(this) {
                merged = settings(ctx)
                // ★★★ beta96 a VibeServer Simple is local network only — the page may not list it (Full in the app can).
                if (listingAct == true && VibeServerBoot.isSimple(merged))
                    return "This server runs as VibeServer Simple, which is local network only. Choose VibeServer Full in the app to list it on vibesdr.net."
                if (listingAct == true && !listedNow) {
                    val trial = JSONObject(merged.toString())
                    val ks = p.keys(); while (ks.hasNext()) { val k = ks.next(); if (!p.isNull(k)) trial.put(k, p.get(k)) }
                    listingRefusal(trial)?.let { return it }
                }
                val keys = p.keys()
                while (keys.hasNext()) {
                    val k = keys.next()
                    if (k == "adminPassword") continue   // ★ never from the page
                    if (p.isNull(k)) merged.remove(k) else merged.put(k, p.get(k))
                }
                save(ctx, merged)
            }
            Log.i(TAG, "settings changed from the remote page (${p.length()} fields)${if (restart) " — restarting the server" else ""}")
            VibeServerRestore.breadcrumb(ctx, "remote settings saved (${p.length()} fields, restart=$restart)")
            // ★★ THE MIRROR: the phone's screen hears it now and redraws (ServerModeScreen listens for "settings").
            val shown = JSONObject(merged.toString()).apply { remove("adminPassword") }
            VibeServerOps.emit("settings", JSONObject().put("source", "remote").put("settings", shown))
            // ★ Every page save carries the place; only a CHANGED one is published from here (the screen's own publish adds the
            //   town's country name, which this one cannot — so an unchanged place is left as the screen published it).
            if (p.has("serverLocation") && !sameLocation(p.optJSONObject("serverLocation"), before.optJSONObject("serverLocation")))
                applyLocation(ctx, merged)
            // ★★ b101 ON TOUR — the page's switch and the home square (the phone's place) for the listing; the branches below
            //    publish it (a restart, a listing action, or republishNow).
            applyTour(ctx, merged, republish = false)
            // ★ The listing after the restart (a restart closes and re-opens the tunnel itself — restoreIfWanted).
            if (restart) VibeServerOps.restartFromSettings(ctx) { if (listingAct != null) applyListing(ctx, listingAct, merged) }
            else if (listingAct != null) applyListing(ctx, listingAct, merged)
            // ★ A save without a restart can still change what the listing says (VibeTunnel.republishNow, b98 Stuart 11-29).
            else VibeTunnel.republishNow()
            ""
        } catch (t: Throwable) { Log.w(TAG, "configSetPatch: $t"); "the settings could not be saved (${t.javaClass.simpleName})" }
    }

    @JvmStatic private external fun nativeEnable(on: Boolean)

    // ── ★★★ beta96 "SET UP ON ANOTHER DEVICE" — FIRST-TIME SETUP ONLY (vibe_setup_code.h, docs/v12/SERVER-CHOICE.md) ──
    // The TV shows a one-time code; a laptop on the same network opens /setup, types it, and its first and only step is
    // to SET the first admin password (typed there, twice). Then remote access to /setup is switched ON — the point of
    // it — and the laptop carries on as an ordinary admin. With a password already set, no code is issued at all.
    /* ★★★ beta96 RESET ALL SETTINGS AND START AGAIN — DEVICE ONLY (Stuart, 2026-11-26). Reached only through the app's own
     *  binder (VibeServerOps "reset.all"); there is no HTTP route, and a /setup save naming it is refused
     *  (vibe_android_setup.h settingsPatch). Confirmed with the ADMIN PASSWORD (or, where none was ever set, the word
     *  RESET) — a slow TV must not do this by accident. What it wipes is listed in docs/v12/SERVER-CHOICE.md and in the
     *  screen's confirm text; the app's own listening things are not touched. */
    fun resetAll(ctx: Context, a: JSONObject): JSONObject {
        remember(ctx)
        val stored = settings(ctx).optString("adminPassword", "")
        val typed = a.optString("password", "")
        val okPw = if (stored.isNotEmpty()) ctEq(stored, typed) else a.optString("confirmWord", "") == "RESET"
        if (!okPw) return VibeServerOps.fail("wrong_password",
            if (stored.isNotEmpty()) "That is not the admin password. Nothing was changed." else "Type RESET to confirm. Nothing was changed.")
        Log.i(TAG, "RESET ALL SETTINGS confirmed on the device (data too: ${a.optBoolean("wipeData", false)})")
        try { VibeServerOps.stopVibeServer(ctx) } catch (t: Throwable) { Log.w(TAG, "reset: stop: $t") }
        try { VibeServerOps.rtlStopPublic(ctx) } catch (_: Throwable) {}
        try { VibeLocalSDR.setupCodeCancel() } catch (_: Throwable) {}
        setupWindow = false
        try { VibeTunnel.delist(ctx) } catch (t: Throwable) { Log.w(TAG, "reset: delist: $t") }
        synchronized(this) {
            java.io.File(ctx.filesDir, STORE).delete()
            java.io.File(ctx.filesDir, FLAG).delete()
            java.io.File(ctx.filesDir, PW_CLEARED).delete()
            VibeConfigGuard.deleteBackups(ctx.filesDir)   // ★★★ b101 the Start backups go too — reset means everything
        }
        try { VibeServerRestore.forgetAll(ctx) } catch (t: Throwable) { Log.w(TAG, "reset: restore prefs: $t") }
        try { VibeLocalSDR.setVibeServerAdminSecret(""); VibeLocalSDR.setVibeServerAuth("") } catch (_: Throwable) {}
        applySwitch(ctx)
        if (a.optBoolean("wipeData", false)) {
            // ★ Only with the owner's tick (off by default): the gallery, the DX log and the learned bookmarks.
            try { VibeServerBoot.galleryDir(ctx.filesDir).deleteRecursively() } catch (_: Throwable) {}
            for (f in listOf("dxlog.json", "vibe_bookmarks.json")) try { java.io.File(ctx.filesDir, f).delete() } catch (_: Throwable) {}
        }
        VibeServerOps.emit("reset", JSONObject().put("wipeData", a.optBoolean("wipeData", false)))
        return VibeServerOps.ok()
    }
    private fun ctEq(x: String, y: String): Boolean {
        val a = x.toByteArray(Charsets.UTF_8); val b = y.toByteArray(Charsets.UTF_8)
        var d = a.size xor b.size
        for (i in 0 until maxOf(a.size, b.size)) d = d or ((if (i < a.size) a[i].toInt() else 0) xor (if (i < b.size) b[i].toInt() else 0))
        return d == 0
    }

    @JvmStatic private external fun nativeSetupInit()
    /** ★ The remote first-time setup window is open: /setup stays served until the TV's screen closes it. */
    @Volatile private var setupWindow = false

    /** ★ From the engine (JNI): the page pressed Finish. `remote` = the owner ticked "allow changing settings from other
     *  devices later" — the permanent switch, turned on only by that explicit choice. */
    @JvmStatic
    fun setupFinish(remote: Boolean): String {
        val ctx = appCtx ?: return ""
        // ★★ The owner set this server up on the page — every setting — so it is a FULL server from now on: the Simple
        //    mark the screen started it with (to serve /setup on the local network) comes off, and the engine restarts on
        //    the whole config shortly after this answer has gone back.
        synchronized(this) {
            val cur = settings(ctx)
            if (cur.has("simple")) { cur.remove("simple"); save(ctx, cur) }
        }
        VibeServerOps.restartFromSettings(ctx)
        if (!remote) return ""
        val r = setRemoteAccess(ctx, true)
        return if (r.optBoolean("ok", false)) "" else r.optString("message", "remote access was not switched on")
    }

    /** setupCode.issue — "" + the code, or a fail. Serves /setup for the window (the switch's state comes back on cancel). */
    fun setupCodeIssue(ctx: Context): JSONObject {
        remember(ctx)
        if (settings(ctx).optString("adminPassword", "").isNotEmpty())
            return VibeServerOps.fail("password_exists",
                "This server already has an admin password. Open /setup on another device and sign in with it.")
        if (!VibeLocalSDR.isLoaded() || !VibeServerRestore.isShimServing())
            return VibeServerOps.fail("not_serving", "Start the server first — the setup page is served by it.")
        try { nativeSetupInit() } catch (t: Throwable) { return VibeServerOps.fail("engine", "the engine has no setup codes: $t") }
        setupWindow = true
        try { nativeEnable(true) } catch (t: Throwable) { Log.w(TAG, "could not serve /setup for the code: $t") }
        val code = VibeLocalSDR.setupCodeIssue()
        if (code.isEmpty()) { setupWindow = false; applySwitch(ctx); return VibeServerOps.fail("password_exists", "This server already has an admin password.") }
        Log.i(TAG, "a one-time setup code was issued (five minutes)")   // ★ never the code itself
        return VibeServerOps.ok().put("code", code)
    }

    /** setupCode.cancel — the owner backed out: the code and any session die; /setup goes back to the owner's switch. */
    fun setupCodeCancel(ctx: Context): JSONObject {
        remember(ctx)
        try { VibeLocalSDR.setupCodeCancel() } catch (_: Throwable) {}
        setupWindow = false
        applySwitch(ctx)
        return VibeServerOps.ok()
    }

    fun setupCodeState(ctx: Context): JSONObject {
        remember(ctx)
        val st = try { JSONObject(VibeLocalSDR.setupCodeState()) } catch (_: Throwable) { JSONObject() }
        return VibeServerOps.ok().put("state", st).put("hasAdminPassword", settings(ctx).optString("adminPassword", "").isNotEmpty())
            .put("remote", remoteOn(ctx))
    }

    /** ★ From the engine (JNI), on the shim's HTTP thread: the page set the FIRST admin password. "" = in force. */
    @JvmStatic
    fun setupPasswordSet(pw: String): String {
        val ctx = appCtx ?: return "the server is not ready"
        return try {
            synchronized(this) {
                val cur = settings(ctx)
                if (cur.optString("adminPassword", "").isNotEmpty()) return "this server already has an admin password"
                cur.put("adminPassword", pw)
                save(ctx, cur)
                notePassword(ctx, cur, false)   // ★ the store AND the restore's config (replaceConfig) — a restored server keeps it
            }
            VibeLocalSDR.setVibeServerAdminSecret(pw)
            // ★★★ NOT a switch to permanent remote access (Stuart, 2026-11-26 correction): this window is for THIS setup
            //     only. The page offers "allow changing settings from other devices later" at Finish (setupFinish).
            // ★ The phone's screen keeps its own copy of the password (vs_adminpw); hand it over so a Start from Full
            //   sends this one rather than an empty field. Same device, the server's own link to its UI.
            VibeServerOps.emit("adminPassword", JSONObject().put("password", pw))
            Log.i(TAG, "the first admin password was set from another device (remote access stays the owner's choice)")
            ""
        } catch (t: Throwable) { "the password could not be stored (${t.javaClass.simpleName})" }
    }
}
