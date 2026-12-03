package com.vibesdr.app

import android.util.Log
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * ★★★ b101 CLIENT NR ON A VIBESERVER SHARED TUNER — the phone's own VoiceNR (and auto notch) on the audio a shared dial
 * sends, driven by the values the server sends WITH EACH FRAME (format 6: android/app/src/main/cpp/vibe_nr_side.h):
 * the AGC gain applied, the AM carrier, the channel SNR, the broadcast hint. One listener's NR is never another's.
 *
 * ★★★ NEVER BLIND (Stuart 12-02 — blind client NR left "a roar of noise between the passages" on Shannon VOLMET). NR and
 *     notch run on a frame ONLY when that frame carried the values, its content is mono, and the server did not already
 *     run them (its fallback). Audio arriving without values for over a second → `fresh` goes false and JS asks the
 *     server to run this listener's NR instead (src/services/clientNrMode.ts — the same rule, and its test).
 *
 * The settings come from JS (VibeStreamModule.setVibeClientNr) and outlive the pump; the DSP state is the local-audio
 * reader's thread only (OkHttp delivers one connection's frames on one thread, in order).
 */
class VibeClientNr(private val emit: (fresh: Boolean, live: Float) -> Unit) {
    companion object {
        private const val TAG = "VibeClientNr"
        const val FORMAT = 6
        const val F_BROADCAST = 1; const val F_MONO = 2; const val F_SERVER_NR = 4; const val F_SERVER_NOTCH = 8
        const val STALE_MS = 1000L
        @Volatile var enabled = false
        @Volatile var nrOn = false
        @Volatile var strength = 0.5f
        @Volatile var auto = false
        @Volatile var notchOn = false
        @Volatile var resetWanted = false

        /** A format-6 frame's values and inner payload, or null (not format 6 / too short to trust). */
        fun parse(b: ByteArray): Parsed? {
            if (b.size < 8 || (b[1].toInt() and 0xFF) != FORMAT) return null
            val len = b[7].toInt() and 0xFF
            if (len < 8 || b.size < 8 + len) return null
            val bb = ByteBuffer.wrap(b, 8, len).order(ByteOrder.LITTLE_ENDIAN)
            val g = bb.short.toInt(); val c = bb.short.toInt(); val r = bb.short.toInt()
            val flags = b[14].toInt() and 0xFF
            return Parsed(g / 100f, if (c == -32768) Float.NaN else c / 100f, if (r == -32768) Float.NaN else r / 100f,
                          flags, b[6].toInt() and 0xFF, 8 + len)
        }
    }
    class Parsed(val gainDb: Float, val carrierDb: Float, val snrDb: Float, val flags: Int, val inner: Int, val payloadOffset: Int)

    private var vc: VibeVoiceClean? = null
    private var vcRate = 0
    private var notch: VibeStreamService.AutoNotch? = null
    private var buf = FloatArray(0)
    private var fresh = false
    private var lastValuesAt = Long.MIN_VALUE / 2
    private var lastLiveAt = 0L
    private var wasRunning = false

    /** A new connection: not fresh until values arrive on IT (at:'client' is never claimed on an old server's word). */
    fun onConnectionOpen() {
        lastValuesAt = Long.MIN_VALUE / 2
        vc?.reset(); notch = null
        if (fresh) { fresh = false; emit(false, -1f) }
    }

    /** Every AUDIO frame (formats 0/3/6), values or not — the stale rule. */
    fun noteFrame(hasValues: Boolean, nowMs: Long) {
        if (hasValues) {
            lastValuesAt = nowMs
            if (!fresh) { fresh = true; Log.i(TAG, "the server's NR values are arriving — NR runs on this phone"); emit(true, -1f) }
        } else if (fresh && nowMs - lastValuesAt > STALE_MS) {
            fresh = false
            Log.w(TAG, "audio without the server's NR values for over ${STALE_MS} ms — asking the server to run this listener's NR")
            emit(false, -1f)
        }
    }

    /** The decoded frame, in place (interleaved int16, `ch` channels; mono content is L = R). */
    fun process(pcm: ShortArray, ch: Int, rate: Int, side: Parsed?, nowMs: Long) {
        if (!enabled || side == null || (side.flags and F_MONO) == 0) { wasRunning = false; return }   // ★ never blind
        val doNotch = notchOn && (side.flags and F_SERVER_NOTCH) == 0
        val doNr = nrOn && (side.flags and F_SERVER_NR) == 0
        if (!doNotch && !doNr) { wasRunning = false; return }
        val c = if (ch == 2) 2 else 1
        val n = pcm.size / c
        if (n <= 0) return
        if (buf.size < n) buf = FloatArray(n)
        val f = buf
        // ★ ÷32768 in, ×32768 out — the same scale both ways, so the client path adds no level offset of its own.
        for (i in 0 until n) f[i] = pcm[i * c] / 32768f
        if (doNotch) (notch ?: VibeStreamService.AutoNotch().also { notch = it }).process(f, n)
        if (doNr) {
            var v = vc
            if (v == null || vcRate != rate) { v = VibeVoiceClean(rate); vc = v; vcRate = rate }
            if (resetWanted) { resetWanted = false; v.reset() }   // ★ NR switched on — never on a gap in the values (that would restart the noise estimate)
            // ★★★ Exactly as the server drives its own VoiceNR per block (local_sdr_shim.cpp, the shared NR)
            v.setStrength(strength)
            v.setBroadcastHint((side.flags and F_BROADCAST) != 0)
            v.setLevels(side.gainDb, side.carrierDb)
            v.setAuto(auto)
            v.setChannelSnr(side.snrDb)
            v.process(f, n, false, true)
            if (auto && nowMs - lastLiveAt >= 500) { lastLiveAt = nowMs; emit(true, v.strengthInUse()) }
        }
        wasRunning = true
        for (i in 0 until n) {
            val s = Math.round(f[i] * 32768f).coerceIn(-32768, 32767).toShort()
            pcm[i * c] = s
            if (c == 2) pcm[i * c + 1] = s
        }
    }
}
