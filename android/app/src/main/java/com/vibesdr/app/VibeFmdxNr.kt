package com.vibesdr.app

/**
 * ★★ 12-10 NR ON AN FM-DX SERVER'S AUDIO, ON THIS PHONE (Stuart 12-09 plan item 4) — the twin of VibePowerModule.swift
 * fmdxNrRun. The server sends MP3 and runs no NR for its listeners; this listener's NR runs here on the decoded PCM (the
 * MP3 thread, VibeStreamService.drainMp3) — on two ears G (VibeFmG, the web's FM stereo NR, 12-12), mono VoiceNR. ADAPTIVE follows the SNR JS
 * works out from the server's signal level (src/utils/fmdxNr.ts — averaged over ~4 s, reset on a retune); VoiceNR's own
 * glide and dead band on top, so the floor never pumps (feedback_nr_stable_never_pump). Off = not a single call.
 * Settings from JS (VibeStreamModule.setFmdxNr / setFmdxNrSnr); the DSP state is the MP3 thread's alone.
 */
class VibeFmdxNr(private val onLive: (Float) -> Unit) {
    companion object {
        @Volatile var on = false
        @Volatile var strength = 0f
        @Volatile var auto = false
        @Volatile var snrDb = -1f
        @Volatile var resetWanted = false
    }
    private var vc: VibeVoiceClean? = null
    private var rate = 0
    private var l = FloatArray(0)
    private var r = FloatArray(0)
    private var liveAt = 0L
    private var fg: VibeFmG? = null   // ★★★ 12-12 G for two ears
    private var fgRate = 0
    private var gFresh = false

    /** Interleaved int16 in place (1 or 2 channels). */
    fun process(pcm: ShortArray, ch: Int, sr: Int, nowMs: Long) {
        if (!on || strength <= 0f || pcm.isEmpty()) { if (vc != null && !on) { vc = null; rate = 0; fg = null; fgRate = 0 }; return }
        if (vc == null || rate != sr) { vc = VibeVoiceClean(sr); rate = sr }
        val v = vc ?: return
        if (resetWanted) { resetWanted = false; v.reset(); gFresh = true }
        v.setBroadcastHint(false)   // ★ as on a VibeServer TEF's FM: the AM-band music hint stays off
        v.setAuto(auto)
        if (snrDb >= 0f) v.setChannelSnr(snrDb)
        val two = ch == 2
        /* ★★★ 12-12 THE WEB's TEF RULE (src/utils/fmdxNr.ts — Stuart on 627: Adaptive "isn't working … or it is overdoing
         *  it"; VoiceNR's own curve kept NR15 on a 60 dBf local forever). Two ears: G's curve — VoiceNR::fmSdrFactor handed
         *  (snr − 3.1)/1.6 so its g is the figure itself (the web's kClientFx gSnr = snrDb), G's glide; unknown → the whole
         *  slider, as the web. Mono: autoFactor on the figure (the web's vnr_process). At full quieting (the averaged figure
         *  ≥ 32 dB = 40 dBf, the server's kAutoAside) Adaptive STANDS ASIDE: strength 0 = untouched, engine still running
         *  (no latency jump, noise estimate warm), badge NR00. Same as VibePowerModule.swift fmdxNrRun. */
        val known = snrDb >= 0f
        val st = if (auto && known && snrDb >= 32f) 0f else strength
        v.setFmSdr(false, Float.NaN)   // mono: VoiceNR's own curve on the figure (the web's vnr_process)
        v.setStrength(st)
        val n = if (two) pcm.size / 2 else pcm.size
        if (l.size < n) { l = FloatArray(n); r = FloatArray(n) }
        if (two) {
            /* ★★★ 12-12 TWO EARS RUN G — the web's TEF NR (vnr_side, kClientFx: the figure as is), never LINKED (Stuart 12-12:
             *  linked at G's level was "more compressed, underwater" than the web). Aside = strength 0: G's pass-through, the
             *  engine kept warm, the badge NR00. Same as VibePowerModule.swift fmdxNrRun. */
            if (fg == null || fgRate != sr) { fg = VibeFmG(sr); fgRate = sr; gFresh = true }
            val g = fg ?: return
            if (gFresh) { gFresh = false; g.reset() }
            for (i in 0 until n) { l[i] = pcm[2 * i] / 32768f; r[i] = pcm[2 * i + 1] / 32768f }
            val snr = if (known) snrDb else Float.NaN
            g.set(st, auto, 0f, 0f, snr, true)   // a TEF frame's values as the web gets them (gain 0, carrier 0, kBroadcast)
            val lv = g.process(l, r, n, st, auto, snr)
            for (i in 0 until n) {
                pcm[2 * i] = (l[i] * 32768f).toInt().coerceIn(-32768, 32767).toShort()
                pcm[2 * i + 1] = (r[i] * 32768f).toInt().coerceIn(-32768, 32767).toShort()
            }
            if (auto && nowMs - liveAt >= 500) { liveAt = nowMs; onLive(maxOf(0f, lv)) }
            return
        } else {
            for (i in 0 until n) l[i] = pcm[i] / 32768f
            v.process(l, n, false, true)
            for (i in 0 until n) pcm[i] = (l[i] * 32768f).toInt().coerceIn(-32768, 32767).toShort()
        }
        if (auto && nowMs - liveAt >= 500) { liveAt = nowMs; onLive(v.strengthInUse()) }
    }
}
