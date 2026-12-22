package com.vibesdr.app

// ★★★ 12-18 SNAP's GLOW and RINGS as a View over the map, not as map paint — the Android twin of
// modules/vibe-spectrum/VibePulse.mm (CHANGE ONE, CHANGE BOTH). A MapLibre paint transition redraws the WHOLE map at the
// display rate for as long as the glow breathes (Stuart's still map, 30–50 % CPU on iOS, 12-17); this view sits in a
// MapLibre Marker, so the map never repaints for it.
//
// Same look: the glow a circle of `radius` in rgb, opaque to 20 % of the radius, clear at the edge, its opacity breathing
// 0.85 ↔ 0.35 over `halfMs` each way (ease-in-out) — only the view's ALPHA moves (a RenderNode property: no redraw of
// its content); the rings 13 → 39 px, 2 px stroke, 0.8 → 0, `ringMs` each, `repeats` times, cubic ease-out, restarted
// when `seq` changes.
//
// ★★★ 12-21 STEPPED, AT MOST 15 TIMES A SECOND, ALL TOGETHER (Moto G35, Air & Sea map + HFDL at 40/min). The breath was a
// ValueAnimator setting the alpha on EVERY vsync, for ever: each alpha change is a new frame of the map's window, and that
// window (the cards, the list, the chrome over the map) was redrawn 60 times a second — Android's RenderThread 53 % of a
// core, the window at 60 fps solid, whatever the FRAME RATE setting said. Now ONE clock (PulseClock) steps every live glow
// and ring at the same instants, at min(15 Hz, the FRAME RATE cap): a 1.2 s fade at 15 steps a second looks the same, two
// glows cost one window frame not two, and nothing runs while no glow or ring is showing.

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.RadialGradient
import android.graphics.Shader
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.view.View
import android.view.animation.PathInterpolator
import com.facebook.react.uimanager.SimpleViewManager
import com.facebook.react.uimanager.ThemedReactContext
import com.facebook.react.uimanager.annotations.ReactProp
import kotlin.math.max
import kotlin.math.min

class VibePulseView(context: Context) : View(context) {
    private var rgb = Color.rgb(255, 180, 60)
    private var mode = "glow"
    private var radius = 26.0
    /** ★★★ 12-21 the FRAME RATE limiter's rate for this view (useMapFps) — PulseClock steps at the fastest live one */
    var fps = 60.0
    private var seq = 0.0
    private var ringSeq = -1.0
    private var ringMs = 1366.0
    private var repeats = 3.0
    private var halfMs = 600.0
    private var animateOn = true
    private var dirty = true
    private val density = resources.displayMetrics.density
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    private var ringT = -1f   // 0…1 through one ring; −1 = none showing
    private var t0 = 0L       // when the breath / the rings began (uptime ms); −1 = not running
    private var running = false

    init { isClickable = false; setWillNotDraw(false) }

    fun setRgb(s: String?) {
        val p = (s ?: "").split(",").mapNotNull { it.trim().toDoubleOrNull() }
        rgb = if (p.size >= 3) Color.rgb(p[0].toInt(), p[1].toInt(), p[2].toInt()) else Color.rgb(255, 180, 60)
        dirty = true; refresh()
    }
    fun setMode(s: String?) { mode = s ?: "glow"; dirty = true; refresh() }
    fun setRadius(v: Double) { radius = v; dirty = true; refresh() }
    fun setSeq(v: Double) { seq = v; refresh() }
    fun setRingMs(v: Double) { ringMs = v; }
    fun setRepeats(v: Double) { repeats = v; }
    fun setHalfMs(v: Double) { halfMs = v; dirty = true; refresh() }
    fun setAnimate(v: Boolean) { animateOn = v; dirty = true; refresh() }

    override fun onAttachedToWindow() { super.onAttachedToWindow(); dirty = true; ringSeq = -1.0; refresh() }
    override fun onDetachedFromWindow() { stop(); super.onDetachedFromWindow() }   // animations die off-window
    override fun onSizeChanged(w: Int, h: Int, ow: Int, oh: Int) { super.onSizeChanged(w, h, ow, oh); dirty = true; refresh() }

    private fun stop() { if (running) { running = false; PulseClock.remove(this) } }
    private fun begin() { t0 = SystemClock.uptimeMillis(); running = true; PulseClock.add(this) }

    /** One step of the shared clock. False = finished (the rings' last repeat): the clock lets it go. */
    internal fun step(now: Long): Boolean {
        val t = (now - t0).toDouble()
        if (mode == "rings") {
            val n = max(1.0, repeats)
            if (t >= ringMs * n) { ringT = -1f; invalidate(); running = false; return false }
            ringT = EASE_OUT.getInterpolation(((t % ringMs) / ringMs).toFloat())
            invalidate()
            return true
        }
        // 0.85 → 0.35 over halfMs, back over halfMs, ease-in-out each way (the ValueAnimator REVERSE it replaces)
        val ph = (t / halfMs) % 2.0
        val f = EASE_IN_OUT.getInterpolation((if (ph < 1) ph else 2 - ph).toFloat())
        val a = 0.85f + (0.35f - 0.85f) * f
        if (kotlin.math.abs(a - alpha) >= 0.004f) alpha = a   // an unchanged alpha makes no frame
        return true
    }

    private fun refresh() {
        if (!isAttachedToWindow) return
        if (mode == "rings") {
            if (seq == ringSeq && !dirty) return
            ringSeq = seq; dirty = false
            stop(); alpha = 1f
            if (!animateOn) { ringT = -1f; invalidate(); return }
            ringT = 0f; invalidate()
            begin()
            return
        }
        if (!dirty) return
        dirty = false
        stop(); ringT = -1f
        invalidate()   // the gradient (drawn once; only alpha moves after)
        if (!animateOn) { alpha = 0.5f; return }   // the resting glow (useGlowBreath's rest)
        alpha = 0.85f
        begin()
    }

    companion object {
        private val EASE_OUT = PathInterpolator(0.215f, 0.61f, 0.355f, 1f)    // cubic ease-out (adsblayer's)
        private val EASE_IN_OUT = PathInterpolator(0.42f, 0f, 0.58f, 1f)    // kCAMediaTimingFunctionEaseInEaseOut
    }

    override fun onDraw(c: Canvas) {
        val cx = width / 2f; val cy = height / 2f
        if (mode == "rings") {
            if (ringT < 0) return
            val r = (13 + (39 - 13) * ringT) * density
            paint.shader = null
            paint.style = Paint.Style.STROKE
            paint.strokeWidth = 2 * density
            paint.color = rgb
            paint.alpha = (255 * 0.8f * (1 - ringT)).toInt().coerceIn(0, 255)
            c.drawCircle(cx, cy, r, paint)
            return
        }
        val r = (radius * density).toFloat()
        if (r <= 0) return
        val clear = Color.argb(0, Color.red(rgb), Color.green(rgb), Color.blue(rgb))
        // MapLibre circle-blur 0.8: opaque to 20 % of the radius, clear at the edge
        paint.shader = RadialGradient(cx, cy, r, intArrayOf(rgb, rgb, clear), floatArrayOf(0f, 0.2f, 1f), Shader.TileMode.CLAMP)
        paint.style = Paint.Style.FILL
        paint.alpha = 255
        c.drawCircle(cx, cy, min(r, max(width, height).toFloat()), paint)
    }
}

/** ★★★ 12-21 the one clock every glow and ring steps on (main thread), only while one shows, at the FRAME RATE setting's rate
 *  (the views' `fps` = useMapFps: 30 → 30, 60 → 60, AUTO → never under 60, MAX → the panel's). Stuart: "the FPS cap in the
 *  controls section needs to be a frame rate limiter for the map" — no hidden cap: the Moto saves by being set to 30. */
internal object PulseClock {
    private val h = Handler(Looper.getMainLooper())
    private val live = LinkedHashSet<VibePulseView>()
    private var posted = false
    private val tick = object : Runnable {
        override fun run() {
            posted = false
            val now = SystemClock.uptimeMillis()
            val it = live.iterator()
            while (it.hasNext()) if (!it.next().step(now)) it.remove()
            if (live.isNotEmpty()) schedule()
        }
    }
    private fun intervalMs(): Long {
        var hz = 0.0
        for (v in live) hz = max(hz, v.fps)
        if (hz <= 0) hz = 60.0
        return max(4L, (1000.0 / min(240.0, hz)).toLong())
    }
    private fun schedule() {
        if (posted) return
        posted = true
        val iv = intervalMs()
        val now = SystemClock.uptimeMillis()
        h.postAtTime(tick, (now / iv + 1) * iv)   // on the clock's own grid: every glow steps at the same instant
    }
    fun add(v: VibePulseView) { live.add(v); schedule() }
    fun remove(v: VibePulseView) { live.remove(v); if (live.isEmpty() && posted) { h.removeCallbacks(tick); posted = false } }
}

class VibePulseManager : SimpleViewManager<VibePulseView>() {
    override fun getName() = "VibePulse"
    override fun createViewInstance(ctx: ThemedReactContext) = VibePulseView(ctx)
    @ReactProp(name = "rgb") fun rgb(v: VibePulseView, s: String?) = v.setRgb(s)
    @ReactProp(name = "mode") fun mode(v: VibePulseView, s: String?) = v.setMode(s)
    @ReactProp(name = "radius", defaultDouble = 26.0) fun radius(v: VibePulseView, d: Double) = v.setRadius(d)
    @ReactProp(name = "seq") fun seq(v: VibePulseView, d: Double) = v.setSeq(d)
    @ReactProp(name = "ringMs", defaultDouble = 1366.0) fun ringMs(v: VibePulseView, d: Double) = v.setRingMs(d)
    @ReactProp(name = "repeats", defaultDouble = 3.0) fun repeats(v: VibePulseView, d: Double) = v.setRepeats(d)
    @ReactProp(name = "halfMs", defaultDouble = 600.0) fun halfMs(v: VibePulseView, d: Double) = v.setHalfMs(d)
    @ReactProp(name = "animate", defaultBoolean = true) fun animate(v: VibePulseView, b: Boolean) = v.setAnimate(b)
    @ReactProp(name = "fps", defaultDouble = 60.0) fun fps(v: VibePulseView, d: Double) { v.fps = if (d > 0) d else 60.0 }
}
