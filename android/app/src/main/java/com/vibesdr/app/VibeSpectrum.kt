package com.vibesdr.app

/** The native spectrum engine (cpp/spectrum — docs/NATIVE-SPECTRUM-ENGINE.md): installs
 *  global.__vibeSpectrumCreate() into the JS runtime. Call on the JS thread. */
object VibeSpectrum {
    init { System.loadLibrary("vibespectrum") }
    @JvmStatic external fun nativeInstall(runtimePtr: Long): Boolean
    // The native spectrum socket's sinks (cpp/spectrum/spec_socket.cpp) — see VibeSpecSocketModule.
    @JvmStatic external fun nativeSinkCreate(id: Int, vibeServer: Boolean)
    @JvmStatic external fun nativeSinkDestroy(id: Int)
    /** TRUE = the queue was empty: tell JS to drain. */
    @JvmStatic external fun nativeSinkText(id: Int, utf8: ByteArray): Boolean
    @JvmStatic external fun nativeSinkBinary(id: Int, data: ByteArray): Boolean
    /** ★★★ 12-18 (the iOS native push's Android halves — the C++ has exported these since 12-17 and R8's JNI check
     *  failed the build without them): UberSDR's radiod signal straight to the native meter (VibeStreamService, the same
     *  200 ms throttle as the VibeSignal event, as VibePowerModule.swift does) … */
    @JvmStatic external fun nativeMeterUberSignal(snr: Double, dbfs: Double)
    /** … and VibeBinaural's handle for the native binaural tracker (binaural_sink.cpp; 0 = none). */
    @JvmStatic external fun nativeRegisterBinaural(h: Long)

    /** ★★★ 12-18 the engine's hooks (spectrum_jsi.cpp nativeSetHooks): "look again", auto squelch's sends, the playout. */
    @JvmStatic external fun nativeSetHooks(on: Boolean)
    /** Called by the C++ on an engine thread: the UI should look again (bits — av_playout_hook.h). */
    @JvmStatic fun onEngineUi(bits: Int) { VibeSpecSocketModule.current?.emitEngineUi(bits) }
    /** Called by the C++: the native auto squelch queued a send (__vibeSqlSendsDrain). */
    @JvmStatic fun onSqlSend() { VibeSpecSocketModule.current?.emitSqlSend() }
    /** Called by the C++ engine 4× a second: the audio's playout delay, ms (−1 = nothing playing). */
    @JvmStatic fun playoutMs(): Double = try { VibeStreamService.instance?.audioPlayoutMs() ?: -1.0 } catch (_: Throwable) { -1.0 }
}
