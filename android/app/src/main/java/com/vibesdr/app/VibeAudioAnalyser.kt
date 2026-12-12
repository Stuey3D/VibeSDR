package com.vibesdr.app

import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.ceil
import kotlin.math.cos
import kotlin.math.floor
import kotlin.math.log10
import kotlin.math.pow
import kotlin.math.sin

/**
 * ★★ 12-10 THE HI-FI ANALYSER on the app's TEF / FM-DX screen — the twin of VibePowerModule.swift anaFeed / anaBands (the
 * web's tefUi drawSa over two AnalyserNodes: fftSize 4096, no smoothing). What the listener hears, L and R: 15
 * third-octave bands (25 Hz – 16 kHz, Σ|X/N|² over each band's bins, Blackman window) and each ear's sample peak, ~30
 * times a second → "VibeAudioBands" {l, r, pl, pr} in dB. JS does the ballistics and drawing (src/utils/hifiAnalyser.ts).
 * Off (VibeStreamModule.setAudioAnalyser false — the screen not showing it) = one volatile read per buffer.
 */
class VibeAudioAnalyser(private val emit: (DoubleArray, DoubleArray, Double, Double, Double) -> Unit,
                        private val emitSide: (Double) -> Unit = {}) {
    companion object {
        @Volatile var on = false
        /** ★★ 12-12 STEREO, MEASURED (Stuart: "stereo icon missing in the app") — the twin of VibePowerModule.swift sideFeed:
         *  Σ(L−R)² / Σ(L+R)² over what the listener hears, ~30 times a second → "VibeAudioSide" {sd} dB (−200 = silence).
         *  The web's tefUi measureSide; JS decides (src/utils/tefStereo.ts). Off = one volatile read per buffer. */
        @Volatile var sideOn = false
        private const val N = 4096
        private const val LOG2N = 12
        private val CENTRES = doubleArrayOf(25.0, 40.0, 63.0, 100.0, 160.0, 250.0, 400.0, 630.0, 1000.0, 1600.0, 2500.0, 4000.0, 6300.0, 10000.0, 16000.0)
        private val WIN = DoubleArray(N) { i ->   // Blackman (the AnalyserNode's)
            val a = 2 * PI * i / N
            0.42 - 0.5 * cos(a) + 0.08 * cos(2 * a)
        }
    }
    private val ringL = FloatArray(N)
    private val ringR = FloatArray(N)
    private var pos = 0
    private var since = 0
    private var pkL = 0f
    private var pkR = 0f
    private var sideSd = 0.0
    private var sideMd = 0.0
    private var sideSince = 0
    private var sideStereo = false
    private val re = DoubleArray(N)
    private val im = DoubleArray(N)

    @Synchronized fun reset() { pos = 0; since = 0; pkL = 0f; pkR = 0f; sideSd = 0.0; sideMd = 0.0; sideSince = 0 }

    /** Interleaved int16 (1 or 2 channels), `n` samples in all. */
    @Synchronized fun feedShorts(pcm: ShortArray, n: Int, ch: Int, rate: Int) {
        if ((!on && !sideOn) || rate <= 0) return
        val c = if (ch >= 2) 2 else 1
        sideStereo = c == 2
        val frames = n / c
        if (on) begin(frames, rate)
        for (i in 0 until frames) {
            val a = pcm[i * c] / 32768f
            val b = if (c == 2) pcm[i * c + 1] / 32768f else a
            push(a, b)
            if (on) measureAt(i, rate)
        }
        after(frames, rate)
    }
    /** Interleaved int16 little-endian bytes. */
    @Synchronized fun feedBytes(pcm: ByteArray, nBytes: Int, ch: Int, rate: Int) {
        if ((!on && !sideOn) || rate <= 0) return
        val c = if (ch >= 2) 2 else 1
        sideStereo = c == 2
        val frames = nBytes / (2 * c)
        if (on) begin(frames, rate)
        for (i in 0 until frames) {
            val o = i * c * 2
            val a = ((pcm[o].toInt() and 0xff) or (pcm[o + 1].toInt() shl 8)).toShort() / 32768f
            val b = if (c == 2) ((pcm[o + 2].toInt() and 0xff) or (pcm[o + 3].toInt() shl 8)).toShort() / 32768f else a
            push(a, b)
            if (on) measureAt(i, rate)
        }
        after(frames, rate)
    }
    /* ★★ 12-12 ONE MEASURE PER 1/30 s OF AUDIO, wherever it falls in the buffer — the twin of VibePowerModule.swift anaFeed
     * (Stuart: "the spectrum analysers flicker far too much on FM-DX servers"). This used to measure at most once per buffer
     * and zero the count: an FM-DX server's MP3 arrives in ~200 ms chunks, so ~5 measures a second and JS drew the frames
     * between as silence. Now each 1/30 s gets its own, `t` = ms into this buffer (JS paces them: hifiAnalyser.ts paceIn).
     * Same ~30 a second on a steady stream; a huge buffer is capped at its last 12. */
    private var every = 1
    private var skip = 0
    private var k = 0
    private fun begin(frames: Int, rate: Int) {
        every = maxOf(1, rate / 30)
        if (since >= every) since = every - 1
        skip = maxOf(0, (since + frames) / every - 12)
        k = 0
    }
    private fun measureAt(i: Int, rate: Int) {
        if (++since < every) return
        since = 0
        if (++k <= skip) return   // (its peak carries into the next)
        val l = bands(ringL, rate); val r = bands(ringR, rate)
        val db = { p: Float -> if (p > 0f) 20.0 * log10(p.toDouble()) else -200.0 }
        val pl = db(pkL); val pr = db(pkR)
        pkL = 0f; pkR = 0f
        emit(l, r, pl, pr, (i + 1) * 1000.0 / rate)
    }
    private fun push(a: Float, b: Float) {
        if (sideOn) { val d = (a - b).toDouble(); val m = (a + b).toDouble(); sideSd += d * d; sideMd += m * m }
        if (!on) return
        ringL[pos] = a; ringR[pos] = b
        pos = (pos + 1) and (N - 1)
        val aa = abs(a); val bb = abs(b)
        if (aa > pkL) pkL = aa
        if (bb > pkR) pkR = bb
    }
    private fun after(frames: Int, rate: Int) {
        if (sideOn && sideStereo) {   // one channel: no side to measure
            sideSince += frames
            if (sideSince >= rate / 30) {
                val db = if (sideMd < 1e-6) -200.0 else 10.0 * log10(sideSd / sideMd + 1e-12)
                sideSd = 0.0; sideMd = 0.0; sideSince = 0
                emitSide(db)
            }
        } else { sideSd = 0.0; sideMd = 0.0; sideSince = 0 }
    }
    private fun bands(ring: FloatArray, rate: Int): DoubleArray {
        for (i in 0 until N) { re[i] = ring[(pos + i) and (N - 1)] * WIN[i]; im[i] = 0.0 }
        fft()
        val half = N / 2
        val hzPerBin = rate.toDouble() / N
        val third = 2.0.pow(1.0 / 3.0)
        val nn = N.toDouble() * N
        return DoubleArray(CENTRES.size) { k ->
            val c = CENTRES[k]
            var b0 = maxOf(1, floor(c / third / hzPerBin).toInt())
            var b1 = minOf(half - 1, ceil(c * third / hzPerBin).toInt())
            if (b0 > half - 1) b0 = half - 1
            if (b1 < b0) b1 = b0
            var p = 0.0
            for (b in b0..b1) p += (re[b] * re[b] + im[b] * im[b]) / nn
            if (p > 0) 10.0 * log10(p) else -200.0
        }
    }
    /** In-place iterative radix-2 FFT on re/im. */
    private fun fft() {
        var j = 0
        for (i in 1 until N) {
            var bit = N shr 1
            while (j and bit != 0) { j = j xor bit; bit = bit shr 1 }
            j = j xor bit
            if (i < j) { var t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t }
        }
        var len = 2
        for (s in 1..LOG2N) {
            val ang = -2 * PI / len
            val wr = cos(ang); val wi = sin(ang)
            var i = 0
            while (i < N) {
                var cr = 1.0; var ci = 0.0
                val h = len / 2
                for (k in 0 until h) {
                    val ar = re[i + k + h] * cr - im[i + k + h] * ci
                    val ai = re[i + k + h] * ci + im[i + k + h] * cr
                    re[i + k + h] = re[i + k] - ar; im[i + k + h] = im[i + k] - ai
                    re[i + k] += ar; im[i + k] += ai
                    val ncr = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = ncr
                }
                i += len
            }
            len = len shl 1
        }
    }
}
