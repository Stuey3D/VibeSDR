package com.vibesdr.app

import com.facebook.react.ReactPackage
import com.facebook.react.bridge.NativeModule
import com.facebook.react.bridge.ReactApplicationContext
import com.facebook.react.uimanager.ViewManager

class VibeStreamPackage : ReactPackage {
    override fun createNativeModules(ctx: ReactApplicationContext): List<NativeModule> =
        listOf(VibeStreamModule(ctx), VibeLocalSdrModule(ctx), VibeMdnsModule(ctx), VibeSpecSocketModule(ctx),
               VibeTranscriberModule(ctx),
               VibeDualAudioModule(ctx),   // ★ V12 two servers at once — the second voice
               VibeTlsTrustModule(ctx),
               VibeCutoutModule(ctx))   // ★ 12-21 the camera cut-out's real rects for the edge tabs
    // ★★★ 12-18 the native GPU renderer (VibeGpuWaterfall.kt) — only where OpenGL ES 3.0 is; elsewhere WaterfallView
    //     finds no view manager and keeps the Skia path
    override fun createViewManagers(ctx: ReactApplicationContext): List<ViewManager<*, *>> =
        (if (VibeGpuNative.supported(ctx)) listOf(VibeGpuWaterfallManager(), VibeGpuMeterManager(), VibeGpuReadoutManager()) else emptyList()) +
            listOf(VibePulseManager())   // ★ 12-18 SNAP's glow + rings over the map (VibePulse.kt), every Android
}
