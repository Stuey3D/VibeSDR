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
}
