package com.vibesdr.app

/**
 * The app's own NR and NOISE BLANKER on network audio (UberSDR) — vibedsp/voice_clean (C++), the SAME VoiceNR and
 * AudioImpulseBlanker the iOS audio engine calls and VibeServer runs per listener (docs/v12/CLEAN-NR.md):
 *   • NR — MMSE log-spectral-amplitude noise reduction with an MMSE noise tracker, ~21 ms latency;
 *   • NB — impulse detection on the linear-prediction residual, repaired by AR interpolation, ~20 ms look-ahead.
 * One instance per audio stream; every call on the decode thread. The buffer is processed IN PLACE, same length out.
 */
class VibeVoiceClean(sampleRate: Int) {
    private var nr: Long = 0L
    private var nb: Long = 0L

    init {
        try {
            System.loadLibrary("vibelocalsdr")
            nr = nCreateNr(sampleRate); nb = nCreateNb(sampleRate)
            nSetStrength(nr, DEFAULT_STRENGTH)
        } catch (_: Throwable) { nr = 0L; nb = 0L }
    }

    val ok: Boolean get() = nr != 0L && nb != 0L

    /** Rebuild both for a new sample rate (forgets the noise estimate and the audio in flight). */
    fun configure(sampleRate: Int) { if (ok) { nConfigure(nr, nb, sampleRate); nSetStrength(nr, DEFAULT_STRENGTH) } }
    fun reset() { if (ok) nReset(nr, nb) }
    /** NB then NR on the first n samples of buf, in place. */
    fun process(buf: FloatArray, n: Int, doNb: Boolean, doNr: Boolean) {
        if (ok && n > 0 && n <= buf.size) nProcess(nr, nb, buf, n, doNb, doNr)
    }
    /** ★★ The NR's MODE + BAND hint (AM family inside an AM broadcast band → ease off on music); blended over ~0.5 s. */
    fun setBroadcastHint(on: Boolean) { if (ok) nSetBroadcastHint(nr, on) }

    /* ★★★ b101 CLIENT NR on a VibeServer shared tuner (VibeClientNr.kt, vibe_nr_side.h) — the server's per-frame values. */
    fun setStrength(s: Float) { if (ok) nSetStrength(nr, s) }
    /** The AGC gain (dB) applied to the next block and the AM carrier (dB, NaN = not AM). */
    fun setLevels(gainDb: Float, carrierDb: Float) { if (ok) nSetLevels(nr, gainDb, carrierDb) }
    fun setAuto(on: Boolean) { if (ok) nSetAuto(nr, on) }
    /** The channel SNR (dB, NaN = unknown) Adaptive follows. */
    fun setChannelSnr(db: Float) { if (ok) nSetChannelSnr(nr, db) }
    /** ★★★ 12-11 an SDR's two-ear FM frame: Adaptive follows the web's curve (VoiceNR::setFmSdr); false = its own. */
    fun setFmSdr(on: Boolean, snrDb: Float) { if (ok) nSetFmSdr(nr, on, snrDb) }
    /** The strength in use (Adaptive backs it off below the set one). */
    fun strengthInUse(): Float = if (ok) nStrengthInUse(nr) else -1f
    /** ★★★ b103 two ears LINKED (a TEF's FM on a VibeServer — the server's own stereo NR, run on the phone) */
    fun processLinked(l: FloatArray, r: FloatArray, n: Int) { if (ok) nProcessLinked(nr, l, r, n) }

    /** NB's readout: the fraction of the audio being repaired, smoothed over ~1 s (0.03 = 3 %). Not shown yet. */
    fun blankedFraction(): Float = if (ok) nBlankedFraction(nb) else 0f

    /* ★ Freed by the collector, never explicitly: the service's stopEngine() interrupts the decode thread without
     *  joining it, so an explicit free on the service's way out could pull the engines from under a packet still being
     *  processed. Once nothing refers to this object, nothing can be using it. */
    @Suppress("deprecation")
    protected fun finalize() { if (ok) nDestroy(nr, nb); nr = 0L; nb = 0L }

    companion object {
        /** The client NR has one setting, on: strength 1.0 — the server slider's 80 % (level 12 in the app), the top of
         *  its floor half: ~8.5 dB less noise between words, as VibeServer's NR at that setting. iOS uses the same. */
        const val DEFAULT_STRENGTH = 1.0f

        @JvmStatic private external fun nCreateNr(sr: Int): Long
        @JvmStatic private external fun nCreateNb(sr: Int): Long
        @JvmStatic private external fun nDestroy(nr: Long, nb: Long)
        @JvmStatic private external fun nConfigure(nr: Long, nb: Long, sr: Int)
        @JvmStatic private external fun nSetStrength(nr: Long, s: Float)
        @JvmStatic private external fun nReset(nr: Long, nb: Long)
        @JvmStatic private external fun nBlankedFraction(nb: Long): Float
        @JvmStatic private external fun nSetBroadcastHint(nr: Long, on: Boolean)
        @JvmStatic private external fun nSetLevels(nr: Long, gainDb: Float, carrierDb: Float)
        @JvmStatic private external fun nSetAuto(nr: Long, on: Boolean)
        @JvmStatic private external fun nSetChannelSnr(nr: Long, db: Float)
        @JvmStatic private external fun nSetFmSdr(nr: Long, on: Boolean, snrDb: Float)
        @JvmStatic private external fun nStrengthInUse(nr: Long): Float
        @JvmStatic private external fun nProcessLinked(nr: Long, l: FloatArray, r: FloatArray, n: Int)
        @JvmStatic external fun nMainsCreate(sr: Int): Long
        @JvmStatic external fun nMainsDestroy(h: Long)
        @JvmStatic external fun nMainsProcess(h: Long, l: FloatArray, r: FloatArray?, n: Int, hz: Int)
        @JvmStatic private external fun nBroadcastMusic(hz: Double, mode: String, lat: Double, lon: Double, havePos: Boolean): Boolean

        /** VibeServer's rule and band table (vibe_bands.h amBroadcastMusic). False if the native library is missing. */
        fun broadcastMusic(hz: Double, mode: String, lat: Double, lon: Double, havePos: Boolean): Boolean =
            try { System.loadLibrary("vibelocalsdr"); nBroadcastMusic(hz, mode, lat, lon, havePos) } catch (_: Throwable) { false }
        @JvmStatic private external fun nProcess(nr: Long, nb: Long, buf: FloatArray, n: Int, doNb: Boolean, doNr: Boolean)
    }
}

/**
 * ★★★ 12-12 G — the web's broadcast-FM stereo NR (vibedsp/fm_g_nr.h = web/wasm/voicenr_wasm.cpp vnr_side, bit for bit):
 * SideNR on the side, VoiceNR on the mid alone. Every two-ear FM frame (a VibeServer TEF, FM-DX) runs THIS, never
 * VibeVoiceClean.processLinked — linked at the same level was "more compressed, underwater" than the web (Stuart 12-12).
 * One per stream, its own thread; freed by the collector (as VibeVoiceClean).
 */
class VibeFmG(sampleRate: Int) {
    private var h: Long = 0L
    init {
        try { System.loadLibrary("vibelocalsdr"); h = nCreate(sampleRate) } catch (_: Throwable) { h = 0L }
    }
    val ok: Boolean get() = h != 0L
    fun reset() { if (ok) nReset(h) }
    /** This frame's values (vnr_set): the slider's strength, Adaptive, AGC gain / carrier (dB, NaN = none), the raw SNR. */
    fun set(strength: Float, auto: Boolean, gainDb: Float, carrierDb: Float, snrDb: Float, broadcast: Boolean) {
        if (ok) nSet(h, strength, auto, gainDb, carrierDb, snrDb, broadcast)
    }
    /** In place on two ears; the level in use as a strength (the badge), -1 when not run. gSnrDb: a TEF's figure as is. */
    fun process(l: FloatArray, r: FloatArray, n: Int, strength: Float, auto: Boolean, gSnrDb: Float): Float =
        if (ok && n > 0 && n <= l.size && n <= r.size) nProcess(h, l, r, n, strength, auto, gSnrDb) else -1f
    @Suppress("deprecation")
    protected fun finalize() { if (ok) nDestroy(h); h = 0L }
    companion object {
        @JvmStatic private external fun nCreate(sr: Int): Long
        @JvmStatic private external fun nDestroy(h: Long)
        @JvmStatic private external fun nReset(h: Long)
        @JvmStatic private external fun nSet(h: Long, strength: Float, auto: Boolean, gainDb: Float, carrierDb: Float, snrDb: Float, broadcast: Boolean)
        @JvmStatic private external fun nProcess(h: Long, l: FloatArray, r: FloatArray, n: Int, strength: Float, auto: Boolean, gSnrDb: Float): Float
    }
}
