package com.vibesdr.app

import android.content.Context
import android.hardware.usb.UsbDevice
import android.util.Log
import org.json.JSONObject

/**
 * ★★ b104 A TEF6686 RECEIVER SERVED FROM ANDROID — the main app's server mode and VibeServer Lite (both compile this file).
 *
 * The engine is the Linux server's own (tef_source.cpp): XDR over the receiver's USB serial, RDS re-encoded into our
 * decoder, one shared dial, no spectrum. What only Java can do lives here and in [VibeIcom]/[IcomAudio], which a TEF
 * shares with an Icom:
 *  1. WHICH DEVICE. A TEF6686 board talks through its ESP32's USB serial chip — a WCH CH340/CH341 on most boards, a
 *     CH9102, or an ESP32-S2/S3's own USB. Mirrors LocalSdrShim::isTefSerialId. ★ NOT a CP210x: on Android that id is
 *     the Icom's (VibeIcom), and a CP2102 cannot be told apart until the owner grants it — a CP2102-based TEF board is
 *     not served on Android yet (a decision for Stuart, b104 notes). ★ NOT in either device filter: these chips are in
 *     every Arduino and GPS lead, so "open VibeSDR when this is plugged in" would be offered for all of them (the same
 *     choice as the Icom's). The app only picks one when NO SDR is plugged in, and calls it "TEF6686 receiver?".
 *  2. ITS AUDIO. The receiver's line-out goes into a USB sound card; [IcomAudio] records it (AudioRecord on that USB
 *     input, 48 kHz) — in STEREO for a TEF, so FM stereo reaches the listeners — and pushes it into the engine's "push"
 *     source. The same rules as an Icom's: never the phone's own microphone, the permission asked only when served.
 *  3. ★★★ TEF NR IS NEVER THE SERVER'S — each listener's client runs it. Nothing here (or in the engine) changes that.
 *  ★ Idle cost: nothing until a TEF is started.
 */
object VibeTef {
    private const val TAG = "VibeTef"

    /** ★ (vid, pid or -1 for any pid). Mirrors LocalSdrShim::isTefSerialId — three copies with VibeRadioIds.driverOf. */
    private val TEF_IDS = listOf(
        0x1a86 to 0x7523,   // WCH CH340 — the usual TEF6686 ESP32 board
        0x1a86 to 0x5523,   // WCH CH341
        0x1a86 to 0x55d4,   // WCH CH9102 (CDC-ACM)
        0x303a to -1        // Espressif: an ESP32-S2/S3's own USB (CDC-ACM)
    )

    fun isCandidate(vid: Int, pid: Int): Boolean = TEF_IDS.any { (v, p) -> v == vid && (p < 0 || p == pid) }
    fun isCandidate(dev: UsbDevice): Boolean = isCandidate(dev.vendorId, dev.productId)

    /** What the server screen calls it before it has answered: the chip is generic, so it is a question. */
    const val MODEL_GUESS = "TEF6686 receiver? (USB serial — press Start; it is asked over XDR)"

    /** Is the running server a TEF? From the engine itself (its hwinfo radio), so it cannot drift. */
    fun serving(): Boolean = try { VibeLocalSDR.tefFacts().isNotEmpty() } catch (_: Throwable) { false }

    /**
     * ★ The de-emphasis when the owner has not chosen one: 75 µs in the Americas and South Korea, 50 µs elsewhere — the
     * broadcast standard of where the phone is. Wrong only costs a brighter or duller sound, and listeners can change it.
     */
    fun defaultDeemph(): Int {
        val cc = (java.util.Locale.getDefault().country ?: "").uppercase()
        val us75 = setOf("US", "CA", "MX", "BR", "AR", "CL", "CO", "PE", "VE", "EC", "BO", "PY", "UY", "GT", "HN", "SV",
                         "NI", "CR", "PA", "CU", "DO", "PR", "JM", "HT", "BS", "TT", "BZ", "KR", "PH", "TW")
        return if (cc in us75) 75 else 50
    }

    /** The owner's TEF settings → the engine, before the ordinary start(fd, vid, pid). The Linux server's config names:
     *  tefDeemph (50 | 75 | 0), tefAgc (0–3, -1 = the receiver's own), icomTuneLock (the one "only I may tune" switch). */
    fun prepareStart(cfg: JSONObject, dev: UsbDevice) {
        val de = cfg.optInt("tefDeemph", defaultDeemph())
        VibeLocalSDR.setTefNext(if (de == 75 || de == 0) de else 50, cfg.optInt("tefAgc", -1), cfg.optBoolean("icomTuneLock", false))
        IcomAudio.channels = 2   // ★ FM stereo: the line-in is recorded in stereo
        Log.i(TAG, "starting a TEF6686 at ${dev.deviceName} (${String.format("%04x:%04x", dev.vendorId, dev.productId)}), de-emphasis $de µs")
    }

    /** The server is up with a TEF: start its audio if Android lets us now (the same path as an Icom's). */
    fun onServerStarted(ctx: Context) {
        if (!serving()) return
        IcomAudio.startIfPossible(ctx)
    }

    /** The setup facts for the server screen: the engine's hwinfo `radio` plus what only Android knows — the same shape as
     *  [VibeIcom.facts], so the screen reads both alike. `{}`-shaped when no TEF server is running. */
    fun facts(ctx: Context): JSONObject {
        val out = JSONObject()
        val radio = try { VibeLocalSDR.tefFacts() } catch (_: Throwable) { "" }
        if (radio.isNotEmpty()) try { out.put("radio", JSONObject(radio)) } catch (_: Throwable) {}
        out.put("micPermission", VibeIcom.hasMicPermission(ctx))
        out.put("audioRunning", IcomAudio.running)
        out.put("audioDevice", IcomAudio.deviceLabel)
        out.put("audioProblem", IcomAudio.lastProblem)
        out.put("audioSupported", android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.N)
        return out
    }
}
