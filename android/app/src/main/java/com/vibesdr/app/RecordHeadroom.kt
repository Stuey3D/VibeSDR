package com.vibesdr.app

import kotlin.math.abs
import kotlin.math.roundToInt
import kotlin.math.tanh

/**
 * RecordHeadroom — the RECORDER's level stage, applied to what goes into the AAC encoder and nothing else
 * (live playback never passes through it). Same numbers on iOS: RecordHeadroom in ios/VibeSDR/RecordBufferRing.swift.
 *
 * ★★ WHY (Stuart 12-12, an 80 m LSB recording that decoded ABOVE full scale). The recorder is fed the decoded
 *    stream as Int16, so speech peaks sit ON the 0 dBFS rail — flat-topped at ±32767. It went to the AAC encoder
 *    with no gain, and AAC's reconstruction overshoots a full-scale, clipped waveform: the file peaks over 0 dBFS.
 * ★ HEADROOM, not loudness processing:
 *    1. a fixed TRIM of −3 dB — a 0 dBFS input lands at −3 dBFS; speech drops exactly 3 dB, nothing normalised;
 *    2. a per-sample SOFT KNEE from −2 dBFS approaching −1 dBFS (tanh, slope 1 at the knee, never exceeded). After
 *       the trim an Int16 source cannot reach the knee — it is the guard for a rare over-range float, nothing more.
 */
object RecordHeadroom {
    /** −3 dB. */
    const val TRIM = 0.70794578f
    /** −2 dBFS: below it a sample is untouched (after the trim). */
    const val KNEE = 0.79432823f
    /** −1 dBFS: the asymptote — nothing written exceeds it. */
    const val CEILING = 0.89125094f

    /** One full-scale-relative sample (±1.0 = 0 dBFS). */
    fun apply(x: Float): Float {
        val y = x * TRIM
        val a = abs(y)
        if (a <= KNEE) return y
        val span = CEILING - KNEE
        val o = KNEE + span * tanh((a - KNEE) / span)
        return if (y < 0) -o else o
    }

    private fun s16(v: Int): Int = (apply(v / 32768f) * 32768f).roundToInt().coerceIn(-32768, 32767)

    /** In place, 16-bit little-endian PCM (the encoder's input). */
    fun applyPcm16le(b: ByteArray, len: Int = b.size) {
        var i = 0
        while (i + 1 < len) {
            val v = s16((b[i + 1].toInt() shl 8) or (b[i].toInt() and 0xFF))
            b[i] = (v and 0xFF).toByte(); b[i + 1] = ((v shr 8) and 0xFF).toByte()
            i += 2
        }
    }

    /** In place, 16-bit samples. */
    fun applyShorts(s: ShortArray, n: Int = s.size) {
        for (i in 0 until n) s[i] = s16(s[i].toInt()).toShort()
    }
}
