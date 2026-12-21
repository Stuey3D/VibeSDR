package com.vibesdr.app

import android.os.Build
import com.facebook.react.bridge.Arguments
import com.facebook.react.bridge.Promise
import com.facebook.react.bridge.ReactApplicationContext
import com.facebook.react.bridge.ReactContextBaseJavaModule
import com.facebook.react.bridge.ReactMethod
import com.facebook.react.bridge.UiThreadUtil

/**
 * ★★ THE CAMERA CUT-OUT'S REAL RECTS (Stuart 12-21, Moto G35 landscape, hole-punch on the RIGHT: "the health and time
 *  cards do that sticking into the screen more thing when collapsed"). Android gives the safe-area inset for a cut-out
 *  across the WHOLE edge, so the right-hand tabs were padded by all of it (~51 dp) though the hole-punch is a 46 px dot
 *  halfway down that edge, nowhere near their rows. This hands the edge chips the cut-out's own rects (window dp), the
 *  same input the iPhone Duo's reserved regions give edgeChipGeometry, plus the cut-out's share of each inset so the
 *  rest (a 3-button navigation bar) is still kept clear.
 */
class VibeCutoutModule(ctx: ReactApplicationContext) : ReactContextBaseJavaModule(ctx) {
    override fun getName() = "VibeCutout"

    @ReactMethod
    fun getCutout(promise: Promise) {
        UiThreadUtil.runOnUiThread {
            try {
                val out = Arguments.createMap()
                val rects = Arguments.createArray()
                val view = reactApplicationContext.currentActivity?.window?.decorView
                val cut = if (Build.VERSION.SDK_INT >= 28) view?.rootWindowInsets?.displayCutout else null
                if (view == null) { promise.resolve(null); return@runOnUiThread }
                val d = view.resources.displayMetrics.density
                val loc = IntArray(2); view.getLocationOnScreen(loc)
                if (cut != null) {
                    for (r in cut.boundingRects) {
                        if (r.width() <= 0 || r.height() <= 0) continue
                        val m = Arguments.createMap()
                        m.putDouble("x", (r.left - loc[0]) / d.toDouble()); m.putDouble("y", (r.top - loc[1]) / d.toDouble())
                        m.putDouble("w", r.width() / d.toDouble()); m.putDouble("h", r.height() / d.toDouble())
                        rects.pushMap(m)
                    }
                    out.putDouble("safeLeft", cut.safeInsetLeft / d.toDouble())
                    out.putDouble("safeRight", cut.safeInsetRight / d.toDouble())
                    // ★ A curved ("waterfall") screen edge is in the safe inset but has no rect: keep it padded.
                    out.putDouble("waterfallRight", if (Build.VERSION.SDK_INT >= 30) cut.waterfallInsets.right / d.toDouble() else 0.0)
                } else { out.putDouble("safeLeft", 0.0); out.putDouble("safeRight", 0.0) }
                out.putArray("rects", rects)
                promise.resolve(out)
            } catch (e: Exception) { promise.resolve(null) }
        }
    }
}
