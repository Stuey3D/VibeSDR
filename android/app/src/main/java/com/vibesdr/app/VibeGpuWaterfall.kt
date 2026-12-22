package com.vibesdr.app

import android.app.ActivityManager
import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.SurfaceTexture
import android.graphics.Typeface
import android.os.Handler
import android.os.HandlerThread
import android.os.Process
import android.view.Choreographer
import android.view.Surface
import android.view.View
import android.view.TextureView
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.graphics.PixelFormat
import android.widget.FrameLayout
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import com.facebook.react.bridge.ReadableArray
import com.facebook.react.bridge.ReadableMap
import com.facebook.react.uimanager.SimpleViewManager
import com.facebook.react.uimanager.ThemedReactContext
import com.facebook.react.uimanager.annotations.ReactProp
import java.nio.ByteBuffer
import java.util.concurrent.atomic.AtomicInteger
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

/* ★★★ 12-18 THE NATIVE GPU RENDERER ON ANDROID (docs/v12/NATIVE-GPU-RENDERER.md stage 3) — the Kotlin half of
 * cpp/spectrum/gles_renderer.cpp, the twin of modules/vibe-spectrum/VibeGpuWaterfall.mm:
 *   <VibeGpuWaterfall part="wf" | "spec" …/> → a TextureView whose surface the C++ renderer draws into with OpenGL ES 3.0.
 * ALL drawing happens on ONE render thread (VibeGpuRenderThread) with its own Choreographer — the UI thread only passes
 * props, which is less than iOS does (its CADisplayLink runs on the main thread). */

/** The JNI side (libvibespectrum — gles_renderer.cpp). */
object VibeGpuNative {
    init { System.loadLibrary("vibespectrum") }
    @JvmStatic external fun nativeAddView(gid: Int, part: String)
    @JvmStatic external fun nativeSetPart(gid: Int, part: String)
    @JvmStatic external fun nativeProps(gid: Int, p: DoubleArray)
    @JvmStatic external fun nativeLut(gid: Int, lut: ByteArray)
    @JvmStatic external fun nativeStops(gid: Int, stops: FloatArray?, peak: FloatArray?)
    @JvmStatic external fun nativeStamps(gid: Int, frames: DoubleArray, borns: DoubleArray, pixels: Array<ByteArray>, w: Int, h: Int)
    @JvmStatic external fun nativeSurface(gid: Int, surface: Surface?, w: Int, h: Int, scale: Double)
    @JvmStatic external fun nativeRemoveView(id: Int)
    @JvmStatic external fun nativeTick(ts: Double): Int
    @JvmStatic external fun nativeCapHz(): Double

    /** OpenGL ES 3.0 on this phone — without it the view manager is not registered and the app keeps the Skia path. */
    fun supported(ctx: Context): Boolean = try {
        val am = ctx.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager
        am.deviceConfigurationInfo.reqGlEsVersion >= 0x30000
    } catch (_: Throwable) { false }
}

/** The one render thread: a Choreographer frame loop that runs while any GPU view is attached and paces itself the way
 *  VGRenderer paceLink does — the panel's top rate while something moves, 60 while rows scroll, ~15 when idle, never above
 *  the FRAME RATE cap. Nothing changed = no draw (the C++ tick decides). */
object VibeGpuRenderThread {
    private val thread = HandlerThread("vibe-gpu", Process.THREAD_PRIORITY_DISPLAY).also { it.start() }
    val handler = Handler(thread.looper)
    private var choreo: Choreographer? = null
    private var views = 0
    private var running = false
    private var lastTick = 0L
    private var mode = 2
    private val frame = object : Choreographer.FrameCallback {
        override fun doFrame(frameTimeNanos: Long) {
            if (!running) return
            val nowMs = frameTimeNanos / 1_000_000.0
            // ★ the meters (VibeGpuMeters.kt) share this loop: the smaller cap, the busier mode
            val c1 = VibeGpuNative.nativeCapHz()
            val c2 = if (meters > 0) try { VibeGpuMeterNative.nativeCapHz() } catch (_: Throwable) { 0.0 } else 0.0
            val cap = if (c1 > 0 && c2 > 0) min(c1, c2) else max(c1, c2)
            var hz = when (mode) { 2 -> 1000.0; 1 -> 60.0; else -> 15.0 }
            if (cap > 0) hz = min(hz, cap)
            val interval = 1000.0 / hz
            // ★ a frame is drawn when its interval has (nearly) passed — 2 ms early is fine: vsync jitter, never a skip
            if (lastTick == 0L || nowMs - lastTick / 1_000_000.0 >= interval - 2.0) {
                lastTick = frameTimeNanos
                // ★★★ 12-21 COVERED (the map, recordings, About over the radio screen): the views are not ticked at all —
                //    the engine keeps the rows (ringDirty) and the uncover's wake() draws the whole picture at once
                val r1 = if (views > 0 && pausedIds.isEmpty()) try { VibeGpuNative.nativeTick(nowMs) } catch (_: Throwable) { -1 } else if (views > 0) 0 else -1
                val r2 = if (meters > 0) try { VibeGpuMeterNative.nativeTick(nowMs) } catch (_: Throwable) { -1 } else -1
                val r = max(r1, r2)
                mode = if (r < 0) 1 else r
            }
            schedule()
        }
    }
    private fun schedule() {
        val c = choreo ?: Choreographer.getInstance().also { choreo = it }
        if (mode == 0) c.postFrameCallbackDelayed(frame, 50)   // idle: no wake-up every vsync
        else c.postFrameCallback(frame)
    }
    /** Something changed (a prop, a surface): draw at the next frame, whatever the idle beat says. */
    fun wake() = handler.post {
        if (!running) return@post
        mode = 2; lastTick = 0
        choreo?.removeFrameCallback(frame)
        schedule()
    }
    private var meters = 0
    /** ★★★ 12-21 the views that say "paused" (useScreenCovered: an opaque overlay hides them). Any one pauses the views'
     *  ticks — the wf and spec parts are one picture. Moto G35, Air & Sea map: the hidden waterfall drew 14 fps under it. */
    private val pausedIds = HashSet<Int>()
    fun setPaused(id: Int, p: Boolean) = handler.post {
        val was = pausedIds.isNotEmpty()
        if (p) pausedIds.add(id) else pausedIds.remove(id)
        if (was && pausedIds.isEmpty() && running) { mode = 2; lastTick = 0; choreo?.removeFrameCallback(frame); schedule() }
    }
    private fun start() { if (!running) { running = true; mode = 2; lastTick = 0; schedule() } }
    private fun stopIfIdle() { if (views == 0 && meters == 0 && running) { running = false; choreo?.removeFrameCallback(frame) } }
    fun attached() = handler.post { views++; start() }
    fun detached(id: Int) = handler.post {
        VibeGpuNative.nativeRemoveView(id)
        pausedIds.remove(id)
        views = max(0, views - 1)
        stopIfIdle()
    }
    fun attachedMeter() = handler.post { meters++; start() }
    fun detachedMeter() = handler.post { meters = max(0, meters - 1); stopIfIdle() }
}

/* ★★★ 12-18 THE WATERFALL ON A SURFACEVIEW (Moto G35, first phone test): a TextureView's every frame made the APP's RenderThread
 *  redraw the whole window and copy the waterfall texture into it — 9.1 ms a frame × 30 fps = 28 % of a big core, measured
 *  (gfxinfo framestats: UI thread < 1 ms, draw-command issue 9.1 ms). A SurfaceView's buffer goes straight to SurfaceFlinger
 *  as its own layer — as the Metal layer does on iOS — and the window is not redrawn for it at all.
 *  ★ Only part "wf": it is opaque and rectangular. A SurfaceView sits BEHIND the window (a hole is punched for it), so a
 *    see-through part — the trace ("spec") over the views behind it, a meter's rounded corners — stays a TextureView. */
class VibeGpuWaterfallView(context: Context) : FrameLayout(context), TextureView.SurfaceTextureListener, SurfaceHolder.Callback {
    companion object {
        private val ids = AtomicInteger(1)
        private var atkinson: Typeface? = null
        fun typeface(ctx: Context): Typeface {
            atkinson?.let { return it }
            val tf = try {
                com.facebook.react.common.assets.ReactFontManager.getInstance()
                    .getTypeface("AtkinsonHyperlegible-Regular", Typeface.NORMAL, ctx.assets)
            } catch (_: Throwable) { null }
            val pick = tf ?: try {
                // ★ the font WaterfallView require()s ships as a raw resource in a release build
                val res = ctx.resources.getIdentifier("assets_fonts_atkinsonhyperlegibleregular", "raw", ctx.packageName)
                if (res != 0) {
                    val f = java.io.File(ctx.cacheDir, "atkinson-regular.ttf")
                    if (!f.exists()) ctx.resources.openRawResource(res).use { i -> f.outputStream().use { i.copyTo(it) } }
                    Typeface.createFromFile(f)
                } else null
            } catch (_: Throwable) { null }
            return (pick ?: Typeface.DEFAULT).also { atkinson = it }
        }
    }
    // ★ a new id on every re-attach: the old record's removal is queued on the render thread and must not take the new one
    var gid = ids.getAndIncrement(); private set
    /** Nothing of React's is drawn behind this view (set before mount; the JS keys the view on it, so a change remounts). */
    var solid = false
    var part = "wf"; set(v) { field = v; VibeGpuNative.nativeSetPart(gid, v); VibeGpuRenderThread.wake() }
    /** ★★★ 12-21 covered by an opaque overlay: no ticks at all until it lifts (VibeGpuRenderThread.setPaused). */
    var paused = false; set(v) { if (field != v) { field = v; VibeGpuRenderThread.setPaused(gid, v) } }
    // the numeric props, in gles_renderer.cpp nativeProps order
    val props = doubleArrayOf(100.0, 1.0, 1.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.85, 1.0, 1.0, 0.0, 0.0, 13.0)
    private var propsDirty = true
    var stops: FloatArray? = null
    var peak: FloatArray? = null
    private var stopsDirty = false
    // stamps (drawn once each here — VGView rebuildStamps)
    var stampList: ReadableArray? = null
    var stampFontPt = 9.5
    var stampColor = floatArrayOf(1f, 1f, 1f, 1f)
    private var stampsDirty = false
    private var surfaceTex: SurfaceTexture? = null
    private var surface: Surface? = null
    private val density = context.resources.displayMetrics.density.toDouble()

    init {
        VibeGpuNative.nativeAddView(gid, part)
    }
    /** The drawing surface, made on first attach — by then React has set `part`. */
    private var child: View? = null
    private fun ensureChild() {
        if (child != null) return
        /* ★ ONLY the waterfall. 12-18 the trace as a SURFACEVIEW too (`solid`) HALVED IT on the Moto G35: two SurfaceViews
         *  swapped from the one render thread ran both at 30 fps on a 60 Hz panel (SurfaceFlinger timestats: 30.3 fps each;
         *  with one SurfaceView the loop ran at 60) — eglSwapInterval(0) or not. The trace must run at 60, the waterfall at
         *  30 (Stuart), so the trace stays a TextureView. `solid` is kept (the JS sends it).
         *  ★★ 12-20 part "both" = that one surface: the trace above wfTop, the waterfall below it (WaterfallView oneSurface). */
        val v: View = if (part == "wf" || part == "both") SurfaceView(context).also { sv ->
            sv.holder.setFormat(PixelFormat.OPAQUE)
            sv.holder.addCallback(this)
        } else TextureView(context).also { tv -> tv.isOpaque = false; tv.surfaceTextureListener = this }
        child = v
        addView(v, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT))
        if (width > 0 && height > 0) {
            placedW = width; placedH = height
            v.measure(MeasureSpec.makeMeasureSpec(width, MeasureSpec.EXACTLY), MeasureSpec.makeMeasureSpec(height, MeasureSpec.EXACTLY))
            v.layout(0, 0, width, height)
        }
    }
    /* ★ React lays THIS view out (layout() from its mounting layer); the child is not React's, so it is placed here — and
     *  ONLY here. No requestLayout() hook: laying out a SurfaceView asks for another layout, and re-running one from that
     *  request redrew the window every vsync (12-18: 60 fps window frames, RenderThread 47 %). Placed only when the size
     *  actually changes. */
    private var placedW = -1
    private var placedH = -1
    override fun onLayout(changed: Boolean, l: Int, t: Int, r: Int, b: Int) {
        val c = child ?: return
        val w = r - l; val h = b - t
        if (w == placedW && h == placedH && !c.isLayoutRequested) return
        placedW = w; placedH = h
        c.measure(MeasureSpec.makeMeasureSpec(w, MeasureSpec.EXACTLY), MeasureSpec.makeMeasureSpec(h, MeasureSpec.EXACTLY))
        c.layout(0, 0, w, h)
    }
    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        setMeasuredDimension(MeasureSpec.getSize(widthMeasureSpec), MeasureSpec.getSize(heightMeasureSpec))
    }

    // ── SurfaceView (part "wf") ──
    override fun surfaceCreated(holder: SurfaceHolder) {}
    override fun surfaceChanged(holder: SurfaceHolder, format: Int, w: Int, h: Int) {
        ensureNative()
        val s = holder.surface
        surface = s
        VibeGpuRenderThread.handler.post { VibeGpuNative.nativeSurface(gid, s, w, h, density) }
        if (stampList != null) rebuildStamps()
        VibeGpuRenderThread.wake()
    }
    override fun surfaceDestroyed(holder: SurfaceHolder) {
        surface = null
        // ★ the EGL surface must be gone BEFORE this returns — the Surface is torn down right after
        val done = CountDownLatch(1)
        VibeGpuRenderThread.handler.post { VibeGpuNative.nativeSurface(gid, null, 0, 0, density); done.countDown() }
        done.await(500, TimeUnit.MILLISECONDS)
    }

    fun setProp(i: Int, v: Double) { if (props[i] != v) { props[i] = v; propsDirty = true } }
    fun markStopsDirty() { stopsDirty = true }
    fun markStampsDirty() { stampsDirty = true }

    /** After a batch of props (ViewManager.onAfterUpdateTransaction). */
    fun commit() {
        if (propsDirty) { propsDirty = false; VibeGpuNative.nativeProps(gid, props.copyOf()) }
        if (stopsDirty) { stopsDirty = false; VibeGpuNative.nativeStops(gid, stops, peak) }
        if (stampsDirty) { stampsDirty = false; rebuildStamps() }
        VibeGpuRenderThread.wake()
    }

    override fun onAttachedToWindow() { ensureChild(); super.onAttachedToWindow(); VibeGpuRenderThread.attached() }
    override fun onDetachedFromWindow() {
        super.onDetachedFromWindow()
        // a re-attach makes a new native view record (the old one goes with its surface)
        VibeGpuRenderThread.detached(gid)
        reAdd = true
    }
    private var reAdd = false
    private fun ensureNative() {
        if (!reAdd) return
        reAdd = false
        gid = ids.getAndIncrement()
        VibeGpuNative.nativeAddView(gid, part)
        if (paused) VibeGpuRenderThread.setPaused(gid, true)   // ★ 12-21 still covered under its new id
        propsDirty = true; stopsDirty = stops != null || peak != null; stampsDirty = stampList != null
        lastLut?.let { VibeGpuNative.nativeLut(gid, it) }
        commit()
    }
    var lastLut: ByteArray? = null

    override fun onSurfaceTextureAvailable(st: SurfaceTexture, w: Int, h: Int) {
        ensureNative()
        surfaceTex = st
        val s = Surface(st); surface = s
        VibeGpuRenderThread.handler.post { VibeGpuNative.nativeSurface(gid, s, w, h, density) }
        if (stampList != null) rebuildStamps()   // the width may be new
        VibeGpuRenderThread.wake()
    }
    override fun onSurfaceTextureSizeChanged(st: SurfaceTexture, w: Int, h: Int) {
        val s = surface ?: return
        VibeGpuRenderThread.handler.post { VibeGpuNative.nativeSurface(gid, s, w, h, density) }
        if (stampList != null) rebuildStamps()
        VibeGpuRenderThread.wake()
    }
    override fun onSurfaceTextureDestroyed(st: SurfaceTexture): Boolean {
        val s = surface; surface = null; surfaceTex = null
        // ★ the EGL surface goes on the render thread FIRST; only then are the Surface and the texture released
        VibeGpuRenderThread.handler.post {
            VibeGpuNative.nativeSurface(gid, null, 0, 0, density)
            s?.release(); st.release()
        }
        return false
    }
    override fun onSurfaceTextureUpdated(st: SurfaceTexture) {}

    /** Each stamp drawn ONCE (WaterfallView's WfStampItem / VGView rebuildStamps — the same marks): the faint band, its top
     *  line, the ticks, each label with a dark shadow 1 pt under it, HH:MM:SS at the left end with the labels kept clear. */
    private fun rebuildStamps() {
        val list = stampList
        val wPx = width
        if (list == null || list.size() == 0 || wPx <= 0) {
            VibeGpuNative.nativeStamps(gid, DoubleArray(0), DoubleArray(0), arrayOf(), 0, 0); return
        }
        val d = density.toFloat()
        val band = props[13].toFloat().let { if (it > 0) it else 13f }
        val fpt = stampFontPt.toFloat().let { if (it > 0) it else 9.5f }
        val wPt = wPx / d
        val hPt = band + 6
        val hPx = (hPt * d).roundToInt().coerceAtLeast(1)
        val col = stampColor
        fun argb(a: Float) = Color.argb((a * 255).roundToInt().coerceIn(0, 255), (col[0] * 255).roundToInt().coerceIn(0, 255),
            (col[1] * 255).roundToInt().coerceIn(0, 255), (col[2] * 255).roundToInt().coerceIn(0, 255))
        val text = Paint(Paint.ANTI_ALIAS_FLAG).apply { typeface = typeface(context); textSize = fpt; color = argb(1f) }
        val shadow = Paint(text).apply { color = Color.argb(242, 0, 0, 0) }
        val fill = Paint()
        val ty = 4 + fpt   // the labels' baseline (Skia's y)
        val frames = DoubleArray(list.size()); val borns = DoubleArray(list.size())
        val pixels = ArrayList<ByteArray>(list.size())
        val bmp = Bitmap.createBitmap(wPx, hPx, Bitmap.Config.ARGB_8888)
        val c = Canvas(bmp)
        for (i in 0 until list.size()) {
            val m: ReadableMap = list.getMap(i) ?: continue
            frames[pixels.size] = if (m.hasKey("frame")) m.getDouble("frame") else 0.0
            borns[pixels.size] = if (m.hasKey("born")) m.getDouble("born") else 0.0
            val xs = if (m.hasKey("xs")) m.getArray("xs") else null
            val labels = if (m.hasKey("labels")) m.getArray("labels") else null
            val time = if (m.hasKey("time")) m.getString("time") ?: "" else ""
            bmp.eraseColor(Color.TRANSPARENT)
            c.save(); c.scale(d, d)
            fill.color = Color.argb(140, 0, 0, 0); c.drawRect(0f, 0f, wPt, band, fill)
            fill.color = argb(0.55f); c.drawRect(0f, 0f, wPt, 0.75f, fill)
            fill.color = argb(0.85f)
            val n = xs?.size() ?: 0
            for (k in 0 until n) { val x = xs!!.getDouble(k).toFloat(); c.drawRect(x - 0.5f, 0f, x + 0.5f, 3.5f, fill) }
            fun draw(t: String, lx: Float) { c.drawText(t, lx, ty + 1, shadow); c.drawText(t, lx, ty, text) }
            var timeEnd = 0f
            if (time.isNotEmpty()) { timeEnd = 3 + text.measureText(time) + 8; draw(time, 3f) }
            val nl = min(n, labels?.size() ?: 0)
            for (k in 0 until nl) {
                val t = labels!!.getString(k) ?: ""
                if (t.isEmpty()) continue
                val w = text.measureText(t)
                val lx = max(2f, min(wPt - w - 2, xs!!.getDouble(k).toFloat() - w / 2))
                if (lx < timeEnd) continue
                draw(t, lx)
            }
            c.restore()
            val buf = ByteBuffer.allocate(wPx * hPx * 4)
            bmp.copyPixelsToBuffer(buf)   // ARGB_8888 = premultiplied R, G, B, A bytes
            pixels.add(buf.array())
        }
        bmp.recycle()
        val k = pixels.size
        VibeGpuNative.nativeStamps(gid, frames.copyOf(k), borns.copyOf(k), pixels.toTypedArray(), wPx, hPx)
    }
}

class VibeGpuWaterfallManager : SimpleViewManager<VibeGpuWaterfallView>() {
    override fun getName() = "VibeGpuWaterfall"
    override fun createViewInstance(ctx: ThemedReactContext) = VibeGpuWaterfallView(ctx)
    override fun onAfterUpdateTransaction(view: VibeGpuWaterfallView) { super.onAfterUpdateTransaction(view); view.commit() }

    @ReactProp(name = "part") fun setPart(v: VibeGpuWaterfallView, p: String?) { v.part = p ?: "wf" }
    @ReactProp(name = "solid") fun setSolid(v: VibeGpuWaterfallView, b: Boolean) { v.solid = b }
    @ReactProp(name = "paused") fun setPaused(v: VibeGpuWaterfallView, b: Boolean) { v.paused = b }
    @ReactProp(name = "lut") fun setLut(v: VibeGpuWaterfallView, a: ReadableArray?) {
        if (a == null || a.size() < 1024) return
        val b = ByteArray(1024) { a.getInt(it).toByte() }
        v.lastLut = b
        VibeGpuNative.nativeLut(v.gid, b)
    }
    @ReactProp(name = "visibleRows", defaultDouble = 100.0) fun setVisibleRows(v: VibeGpuWaterfallView, d: Double) = v.setProp(0, d)
    @ReactProp(name = "rowPx", defaultDouble = 1.0) fun setRowPx(v: VibeGpuWaterfallView, d: Double) = v.setProp(1, d)
    @ReactProp(name = "colPx", defaultDouble = 1.0) fun setColPx(v: VibeGpuWaterfallView, d: Double) = v.setProp(2, d)
    @ReactProp(name = "sharp", defaultDouble = 0.0) fun setSharp(v: VibeGpuWaterfallView, d: Double) = v.setProp(3, d)
    @ReactProp(name = "contrast", defaultDouble = 0.0) fun setContrast(v: VibeGpuWaterfallView, d: Double) = v.setProp(4, d)
    @ReactProp(name = "drawH", defaultDouble = 1.0) fun setDrawH(v: VibeGpuWaterfallView, d: Double) = v.setProp(5, d)
    @ReactProp(name = "specTop", defaultDouble = 0.0) fun setSpecTop(v: VibeGpuWaterfallView, d: Double) = v.setProp(6, d)
    @ReactProp(name = "wfTop", defaultDouble = 0.0) fun setWfTop(v: VibeGpuWaterfallView, d: Double) = v.setProp(7, d)
    @ReactProp(name = "fillOpacity", defaultDouble = 0.85) fun setFillOpacity(v: VibeGpuWaterfallView, d: Double) = v.setProp(8, d)
    @ReactProp(name = "specShow", defaultBoolean = true) fun setSpecShow(v: VibeGpuWaterfallView, b: Boolean) = v.setProp(9, if (b) 1.0 else 0.0)
    @ReactProp(name = "peakHold", defaultBoolean = true) fun setPeakHold(v: VibeGpuWaterfallView, b: Boolean) = v.setProp(10, if (b) 1.0 else 0.0)
    @ReactProp(name = "capHz", defaultDouble = 0.0) fun setCapHz(v: VibeGpuWaterfallView, d: Double) = v.setProp(11, d)
    @ReactProp(name = "stampRowPt", defaultDouble = 0.0) fun setStampRowPt(v: VibeGpuWaterfallView, d: Double) = v.setProp(12, d)
    @ReactProp(name = "stampBand", defaultDouble = 13.0) fun setStampBand(v: VibeGpuWaterfallView, d: Double) { v.setProp(13, d); v.markStampsDirty() }
    @ReactProp(name = "stops") fun setStops(v: VibeGpuWaterfallView, a: ReadableArray?) {
        v.stops = if (a != null && a.size() >= 36) FloatArray(36) { a.getDouble(it).toFloat() } else null; v.markStopsDirty()
    }
    @ReactProp(name = "peakColor") fun setPeakColor(v: VibeGpuWaterfallView, a: ReadableArray?) {
        v.peak = if (a != null && a.size() >= 4) FloatArray(4) { a.getDouble(it).toFloat() } else null; v.markStopsDirty()
    }
    @ReactProp(name = "stamps") fun setStamps(v: VibeGpuWaterfallView, a: ReadableArray?) { v.stampList = a; v.markStampsDirty() }
    @ReactProp(name = "stampFontPt", defaultDouble = 9.5) fun setStampFontPt(v: VibeGpuWaterfallView, d: Double) { v.stampFontPt = d; v.markStampsDirty() }
    @ReactProp(name = "stampColor") fun setStampColor(v: VibeGpuWaterfallView, a: ReadableArray?) {
        if (a != null && a.size() >= 3) v.stampColor = floatArrayOf(a.getDouble(0).toFloat(), a.getDouble(1).toFloat(), a.getDouble(2).toFloat(), 1f)
        v.markStampsDirty()
    }
}
