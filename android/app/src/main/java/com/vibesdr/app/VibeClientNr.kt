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
        const val F_SERVER_HISS = 16   // ★★ b101 the server already applied this listener's AGC New shelf
        // ★★★ b103 (a TEF — vibe_nr_side.h): two ears this client NRs LINKED · full quieting, Adaptive stands aside · plain
        //     audio, the listener's ELECTRIC NOTCH runs here too
        const val F_STEREO_OK = 32; const val F_AUTO_ASIDE = 64; const val F_CLIENT_FX = 128
        /** ★★★ b103 ELECTRIC NOTCH (VibeStreamModule.setVibeClientMains) and its grid */
        @Volatile var mainsOn = false
        @Volatile var mainsHz = 50
        const val STALE_MS = 1000L
        @Volatile var enabled = false
        @Volatile var nrOn = false
        @Volatile var strength = 0.5f
        @Volatile var auto = false
        @Volatile var notchOn = false
        @Volatile var resetWanted = false
        @Volatile var wfm = false   // ★★★ 12-12 an SDR's broadcast FM: G on two ears without kStereoOk (setVibeClientWfm)
        @Volatile var gResetWanted = false   // ★★★ 12-12 G (VibeFmG) has its own engine to start afresh
        /** ★★ b101 AGC NEW (VibeStreamModule.setVibeClientHiss): apply the shelf the server sends with each frame. */
        @Volatile var hissOn = true

        /** A format-6 frame's values and inner payload, or null (not format 6 / too short to trust). */
        fun parse(b: ByteArray): Parsed? {
            if (b.size < 8 || (b[1].toInt() and 0xFF) != FORMAT) return null
            val len = b[7].toInt() and 0xFF
            if (len < 8 || b.size < 8 + len) return null
            val bb = ByteBuffer.wrap(b, 8, len).order(ByteOrder.LITTLE_ENDIAN)
            val g = bb.short.toInt(); val c = bb.short.toInt(); val r = bb.short.toInt()
            val flags = b[14].toInt() and 0xFF
            // ★★ v2 (b101): the AGC New shelf — dB ×100 (≤ 0) and its corner, Hz; absent from a v1 server
            var hDb = 0f; var hHz = 0f
            if (len >= 12) { bb.position(8 + 8); hDb = minOf(0f, bb.short.toInt() / 100f); hHz = (bb.short.toInt() and 0xFFFF).toFloat() }
            return Parsed(g / 100f, if (c == -32768) Float.NaN else c / 100f, if (r == -32768) Float.NaN else r / 100f,
                          flags, b[6].toInt() and 0xFF, 8 + len, hDb, hHz)
        }
    }
    class Parsed(val gainDb: Float, val carrierDb: Float, val snrDb: Float, val flags: Int, val inner: Int, val payloadOffset: Int,
                 val hissDb: Float = 0f, val hissHz: Float = 0f)

    /** ★★ b101 AGC NEW's shelf at the server's gain — a port of vibedsp::HissShelf (hiss_ease.h): RBJ high shelf, S = 1,
     *  transposed direct form II, coefficients per frame, untouched and cleared at 0 dB. ONE RULE, FOUR READERS (C++, the web
     *  page's clientNr.ts and Worker, this, VibePowerModule.swift): change all or none. */
    private class HissShelf {
        private var b0 = 1.0; private var b1 = 0.0; private var b2 = 0.0; private var a1 = 0.0; private var a2 = 0.0
        private var db = 0f; private var hz = 0f; private var rate = 0
        private val z = DoubleArray(4)
        fun reset() { z.fill(0.0); db = 0f }
        fun design(fs: Int, cornerHz: Float, gainDb: Float) {
            if (gainDb == db && cornerHz == hz && fs == rate) return
            val A = Math.pow(10.0, gainDb / 40.0)
            val w0 = 2 * Math.PI * minOf(cornerHz.toDouble(), 0.45 * fs) / fs
            val cw = Math.cos(w0); val sw = Math.sin(w0)
            val sA = 2 * Math.sqrt(A) * (sw / 2 * Math.sqrt(2.0))
            val a0 = (A + 1) - (A - 1) * cw + sA
            b0 = A * ((A + 1) + (A - 1) * cw + sA) / a0; b1 = -2 * A * ((A - 1) + (A + 1) * cw) / a0
            b2 = A * ((A + 1) + (A - 1) * cw - sA) / a0; a1 = 2 * ((A - 1) - (A + 1) * cw) / a0; a2 = ((A + 1) - (A - 1) * cw - sA) / a0
            db = gainDb; hz = cornerHz; rate = fs
        }
        fun run(p: FloatArray, n: Int, o: Int) {
            var z1 = z[o]; var z2 = z[o + 1]
            for (i in 0 until n) { val x = p[i].toDouble(); val y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; p[i] = y.toFloat() }
            z[o] = if (z1.isFinite()) z1 else 0.0; z[o + 1] = if (z2.isFinite()) z2 else 0.0
        }
    }
    private val hiss = HissShelf()
    private var bufR = FloatArray(0)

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
        vc?.reset(); fmg?.reset(); notch = null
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
        // ★★ b101 AGC New: the server's shelf, before the notch / NR (where the server's own pipeline puts it) — mono or stereo
        if (side == null) { hiss.reset(); wasRunning = false; return }   // ★ never blind: no values, nothing runs
        val doHiss = hissOn && side.hissDb < 0f && side.hissHz > 0f && (side.flags and F_SERVER_HISS) == 0
        if (!doHiss) hiss.reset()
        // ★★★ b103 the frame's plan (web/client/src/clientNr.ts clientNrPlan — one rule, every reader)
        val mono = (side.flags and F_MONO) != 0
        // ★★★ 12-12 …or an SDR's broadcast FM (wfm) on frames the server neither NR'd nor notched — clientNrPlan's wfmTwo
        val two = !mono && ch == 2 && ((side.flags and F_STEREO_OK) != 0 ||
                  (wfm && (side.flags and (F_SERVER_NR or F_SERVER_NOTCH)) == 0))
        val doMains = enabled && (mono || two) && mainsOn && (side.flags and F_CLIENT_FX) != 0
        val doNotch = enabled && mono && notchOn && (side.flags and F_SERVER_NOTCH) == 0
        val doNr = enabled && (mono || two) && nrOn && (side.flags and F_SERVER_NR) == 0 &&
                   !(auto && (side.flags and F_AUTO_ASIDE) != 0)
        // ★★★ 12-09 Adaptive STANDS ASIDE on this frame (a TEF at full quieting): say NR 0 — the badge showed the slider
        //    (NR75) while no NR ran (Stuart 12-09: "I don't think it is doing work")
        if (enabled && nrOn && auto && (side.flags and F_AUTO_ASIDE) != 0 && nowMs - lastLiveAt >= 500) { lastLiveAt = nowMs; emit(true, 0f) }
        if (!doMains) mainsFree()
        if (!doNotch && !doNr && !doHiss && !doMains) { wasRunning = false; return }   // ★ never blind: no values, nothing runs
        val c = if (ch == 2) 2 else 1
        val n = pcm.size / c
        if (n <= 0) return
        if (buf.size < n) buf = FloatArray(n)
        val f = buf
        if (doHiss) hiss.design(rate, side.hissHz, side.hissDb)
        if (c == 2 && !mono) {   // ★ two ears: the shelf on both (AM stereo), and on a TEF EN + NR (G on FM since 12-12, LINKED on AM stereo)
            if (bufR.size < n) bufR = FloatArray(n)
            for (i in 0 until n) { f[i] = pcm[2 * i] / 32768f; bufR[i] = pcm[2 * i + 1] / 32768f }
            if (doHiss) { hiss.run(f, n, 0); hiss.run(bufR, n, 2) }
            if (two && doMains) mainsRun(f, bufR, n, rate)
            if (two && doNr) {
                /* ★★★ 12-12 FM's two ears run G, the web's own (clientNr.ts fmTwo: no F_SERVER_NOTCH) — SideNR on the side,
                 *  VoiceNR on the mid alone — never LINKED: at the same level linked was "more compressed, underwater" than
                 *  the web (Stuart 12-12, TEF 102.8, both badges NR59; mid floor 3–5 dB deeper, side 4–6 dB noisier).
                 *  AM stereo / Binaural AM (F_SERVER_NOTCH) keep the LINKED NR, as the web. Same as VibePowerModule.swift. */
                if ((side.flags and F_SERVER_NOTCH) == 0) {
                    val g = gEngine(rate)
                    val gSnr = if ((side.flags and F_CLIENT_FX) != 0) side.snrDb else (3.1f + 1.6f * side.snrDb).coerceIn(0f, 60f)
                    g.set(strength, auto, side.gainDb, side.carrierDb, side.snrDb, true)
                    val lv = g.process(f, bufR, n, strength, auto, gSnr)
                    if (auto && lv >= 0f && nowMs - lastLiveAt >= 500) { lastLiveAt = nowMs; emit(true, lv) }
                } else { nrEngine(rate, side, twoEars = true).processLinked(f, bufR, n); liveOut(nowMs) }
            }
            for (i in 0 until n) {
                pcm[2 * i] = Math.round(f[i] * 32768f).coerceIn(-32768, 32767).toShort()
                pcm[2 * i + 1] = Math.round(bufR[i] * 32768f).coerceIn(-32768, 32767).toShort()
            }
            wasRunning = two && (doNr || doMains)
            return
        }
        // ★ ÷32768 in, ×32768 out — the same scale both ways, so the client path adds no level offset of its own.
        for (i in 0 until n) f[i] = pcm[i * c] / 32768f
        if (doHiss) hiss.run(f, n, 0)
        if (doMains) mainsRun(f, null, n, rate)
        if (doNotch) (notch ?: VibeStreamService.AutoNotch().also { notch = it }).process(f, n)
        if (doNr) { nrEngine(rate, side).process(f, n, false, true); liveOut(nowMs) }
        wasRunning = true
        for (i in 0 until n) {
            val s = Math.round(f[i] * 32768f).coerceIn(-32768, 32767).toShort()
            pcm[i * c] = s
            if (c == 2) pcm[i * c + 1] = s
        }
    }

    /** The phone's VoiceNR, driven exactly as the server drives its own per block (local_sdr_shim.cpp, the shared NR). */
    private fun nrEngine(rate: Int, side: Parsed, twoEars: Boolean = false): VibeVoiceClean {
        var v = vc
        if (v == null || vcRate != rate) { v = VibeVoiceClean(rate); vc = v; vcRate = rate }
        if (resetWanted) { resetWanted = false; v.reset() }   // ★ NR switched on — never on a gap in the values (that would restart the noise estimate)
        v.setStrength(strength)
        v.setBroadcastHint((side.flags and F_BROADCAST) != 0)
        v.setLevels(side.gainDb, side.carrierDb)
        v.setAuto(auto)
        v.setChannelSnr(side.snrDb)
        // ★★★ 12-11 an SDR's two-ear FM (no F_CLIENT_FX = not a TEF, no F_SERVER_NOTCH = not AM stereo): Adaptive follows the
        //    web's curve (clientNr.ts gSnr = 3.1 + 1.6·snr → vnr_side; VoiceNR::fmSdrFactor) — Stuart approved it by ear 12-11.
        //    A TEF's frames, mono and AM keep VoiceNR's own curve on the raw figure, as before.
        // ★★★ 12-12 …AND A TEF's two ears too (Stuart: "all TEF radios to perform the same"): the web runs G on every two-ear
        //    frame without F_SERVER_NOTCH, fed the figure AS IS on F_CLIENT_FX (clientNr.ts gSnr = snrDb). fmSdrFactor maps
        //    g = 3.1 + 1.6·x, so a TEF's frame hands it x = (snr − 3.1)/1.6 → g is the server's figure exactly (as VibeFmdxNr).
        //    F_AUTO_ASIDE already skips the NR (doNr) and reports NR00, as the web. Mono stays VoiceNR's own.
        val fx = (side.flags and F_CLIENT_FX) != 0
        v.setFmSdr(twoEars && (side.flags and F_SERVER_NOTCH) == 0, if (fx) (side.snrDb - 3.1f) / 1.6f else side.snrDb)
        return v
    }
    private var fmg: VibeFmG? = null
    private var fmgRate = 0
    private fun gEngine(rate: Int): VibeFmG {
        var g = fmg
        if (g == null || fmgRate != rate) { g = VibeFmG(rate); fmg = g; fmgRate = rate }
        if (gResetWanted) { gResetWanted = false; g.reset() }
        return g
    }
    private fun liveOut(nowMs: Long) {
        val v = vc ?: return
        if (auto && nowMs - lastLiveAt >= 500) { lastLiveAt = nowMs; emit(true, v.strengthInUse()) }
    }
    // ★★★ b103 ELECTRIC NOTCH (vibedsp/mains_notch.h through VibeVoiceClean's JNI) — made on first use, freed when off
    private var mainsH = 0L
    private var mainsRate = 0
    private fun mainsRun(l: FloatArray, r: FloatArray?, n: Int, rate: Int) {
        if (mainsH != 0L && mainsRate != rate) mainsFree()
        if (mainsH == 0L) { mainsH = try { VibeVoiceClean.nMainsCreate(rate) } catch (e: Throwable) { 0L }; mainsRate = rate }
        if (mainsH != 0L) VibeVoiceClean.nMainsProcess(mainsH, l, r, n, if (mainsHz == 60) 60 else 50)
    }
    private fun mainsFree() { if (mainsH != 0L) { VibeVoiceClean.nMainsDestroy(mainsH); mainsH = 0L } }
}
