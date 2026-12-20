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

import android.animation.ValueAnimator
import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.RadialGradient
import android.graphics.Shader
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
    private var seq = 0.0
    private var ringSeq = -1.0
    private var ringMs = 1366.0
    private var repeats = 3.0
    private var halfMs = 600.0
    private var animateOn = true
    private var dirty = true
    private val density = resources.displayMetrics.density
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    private var anim: ValueAnimator? = null
    private var ringT = -1f   // 0…1 through one ring; −1 = none showing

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

    private fun stop() { anim?.cancel(); anim = null }

    private fun refresh() {
        if (!isAttachedToWindow) return
        if (mode == "rings") {
            if (seq == ringSeq && !dirty) return
            ringSeq = seq; dirty = false
            stop(); alpha = 1f
            if (!animateOn) { ringT = -1f; invalidate(); return }
            val n = max(1.0, repeats).toInt()
            anim = ValueAnimator.ofFloat(0f, 1f).apply {
                duration = ringMs.toLong()
                repeatCount = n - 1
                interpolator = PathInterpolator(0.215f, 0.61f, 0.355f, 1f)   // cubic ease-out (adsblayer's)
                addUpdateListener { ringT = it.animatedValue as Float; invalidate() }
                addListener(object : android.animation.AnimatorListenerAdapter() {
                    override fun onAnimationEnd(a: android.animation.Animator) { ringT = -1f; invalidate() }
                })
                start()
            }
            return
        }
        if (!dirty) return
        dirty = false
        stop(); ringT = -1f
        invalidate()   // the gradient (drawn once; only alpha moves after)
        if (!animateOn) { alpha = 0.5f; return }   // the resting glow (useGlowBreath's rest)
        alpha = 0.85f
        anim = ValueAnimator.ofFloat(0.85f, 0.35f).apply {
            duration = halfMs.toLong()
            repeatMode = ValueAnimator.REVERSE
            repeatCount = ValueAnimator.INFINITE
            interpolator = PathInterpolator(0.42f, 0f, 0.58f, 1f)   // kCAMediaTimingFunctionEaseInEaseOut
            addUpdateListener { alpha = it.animatedValue as Float }
            start()
        }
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
}
