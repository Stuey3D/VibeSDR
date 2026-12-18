package com.vibesdr.app

// ★★★ 12-18 THE LIVE READOUTS ON THE GPU, ANDROID — the Kotlin half of cpp/spectrum/gles_meters.cpp (the port of iOS
// modules/vibe-spectrum/VibeGpuMeters.mm). Two React views, VibeGpuMeter (bar / vu / edge) and VibeGpuReadout (reading /
// rate / nr), with the iOS props one for one (src/components/native/GpuMeters.tsx). They draw on the waterfall's render
// thread and EGL context (VibeGpuRenderThread), reading the native meter board themselves — JS sets props only when a look
// changes. VibeGpuText is the text the C++ asks for (android.graphics standing in for CoreText).

import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Outline
import android.graphics.Paint
import android.graphics.Path
import android.graphics.Rect
import android.graphics.SurfaceTexture
import android.graphics.Typeface
import android.os.Handler
import android.os.Looper
import android.view.Surface
import android.view.TextureView
import android.view.View
import android.view.ViewOutlineProvider
import com.facebook.react.bridge.Arguments
import com.facebook.react.bridge.ReactContext
import com.facebook.react.bridge.ReadableArray
import com.facebook.react.bridge.WritableMap
import com.facebook.react.uimanager.SimpleViewManager
import com.facebook.react.uimanager.ThemedReactContext
import com.facebook.react.uimanager.UIManagerHelper
import com.facebook.react.uimanager.annotations.ReactProp
import com.facebook.react.uimanager.events.Event
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicInteger
import kotlin.math.ceil
import kotlin.math.floor

object VibeGpuMeterNative {
    @JvmStatic external fun nativeAdd(id: Int, readout: Boolean)
    @JvmStatic external fun nativeStr(id: Int, key: String, value: String?)
    @JvmStatic external fun nativeNum(id: Int, key: String, value: Double)
    @JvmStatic external fun nativeZones(id: Int, zones: Array<String?>?)
    @JvmStatic external fun nativeSurface(id: Int, surface: Surface?, w: Int, h: Int, scale: Double)
    @JvmStatic external fun nativeRemove(id: Int)
    @JvmStatic external fun nativeTick(ts: Double): Int
    @JvmStatic external fun nativeCapHz(): Double

    internal val views = ConcurrentHashMap<Int, VibeGpuMeterView>()
    private val main = Handler(Looper.getMainLooper())

    /** gles_meters.cpp, render thread: a readout's drawn width changed. */
    @JvmStatic fun onContentWidth(id: Int, width: Double) {
        main.post { views[id]?.emitContentWidth(width) }
    }
}

/** The text gles_meters.cpp rasterises into its atlas — called on the render thread over JNI. Sizes in PIXELS. */
object VibeGpuText {
    @Volatile var ctx: Context? = null
    private val faces = HashMap<String, Typeface>()
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.WHITE; isSubpixelText = true }
    private val bounds = Rect()

    private fun face(name: String): Typeface {
        if (name.isEmpty()) return Typeface.DEFAULT
        faces[name]?.let { return it }
        val c = ctx ?: return Typeface.DEFAULT
        val tf = try {
            com.facebook.react.common.assets.ReactFontManager.getInstance().getTypeface(name, Typeface.NORMAL, c.assets)
        } catch (_: Throwable) { null }
        // ★ an Expo font ships as a raw resource in a release build: raw/assets_fonts_<lowercase name, no dashes>
        val pick = tf?.takeIf { it != Typeface.DEFAULT } ?: try {
            val raw = "assets_fonts_" + name.lowercase().replace("-", "").replace("_", "")
            val res = c.resources.getIdentifier(raw, "raw", c.packageName)
            if (res != 0) {
                val f = java.io.File(c.cacheDir, "$raw.ttf")
                if (!f.exists()) c.resources.openRawResource(res).use { i -> f.outputStream().use { i.copyTo(it) } }
                Typeface.createFromFile(f)
            } else null
        } catch (_: Throwable) { null }
        return (pick ?: tf ?: Typeface.DEFAULT).also { faces[name] = it }
    }
    private fun setup(font: String, sizePx: Float, tabular: Boolean) {
        paint.typeface = face(font)
        paint.textSize = sizePx
        paint.letterSpacing = 0f
        paint.fontFeatureSettings = if (tabular) "tnum" else null
        paint.style = Paint.Style.FILL
    }
    /** [W, H, ox, oy] little-endian int32 + W·H coverage bytes. */
    private fun pack(bmp: Bitmap, ox: Int, oy: Int): ByteArray {
        val w = bmp.width; val h = bmp.height
        val buf = ByteBuffer.allocate(bmp.rowBytes * h)
        bmp.copyPixelsToBuffer(buf)
        val src = buf.array()
        val out = ByteArray(16 + w * h)
        ByteBuffer.wrap(out, 0, 16).order(ByteOrder.LITTLE_ENDIAN).putInt(w).putInt(h).putInt(ox).putInt(oy)
        for (y in 0 until h) System.arraycopy(src, y * bmp.rowBytes, out, 16 + y * w, w)
        bmp.recycle()
        return out
    }

    @JvmStatic fun glyph(font: String, sizePx: Float, ch: String, pad: Int, tabular: Boolean): ByteArray? = try {
        setup(font, sizePx, tabular)
        paint.getTextBounds(ch, 0, ch.length, bounds)
        if (bounds.width() <= 0 || bounds.height() <= 0) null else {
            val w = bounds.width() + 2 * pad + 2
            val h = bounds.height() + 2 * pad + 2
            val bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ALPHA_8)
            val ox = bounds.left - pad - 1
            val oy = bounds.top - pad - 1
            Canvas(bmp).drawText(ch, (-ox).toFloat(), (-oy).toFloat(), paint)
            pack(bmp, ox, oy)
        }
    } catch (_: Throwable) { null }

    /** [ascent, descent] in px, both positive. */
    @JvmStatic fun metrics(font: String, sizePx: Float): FloatArray {
        setup(font, sizePx, false)
        val fm = paint.fontMetrics
        return floatArrayOf(-fm.ascent, fm.descent)
    }

    /** Each character's pen x, then the line's width — px. spacingPx: added after every character (CoreText kern). */
    @JvmStatic fun layout(font: String, sizePx: Float, text: String, spacingPx: Float, tabular: Boolean): FloatArray {
        setup(font, sizePx, tabular)
        val cps = text.codePoints().toArray()
        val out = FloatArray(cps.size + 1)
        val adv = FloatArray(text.length)
        paint.getTextWidths(text, adv)
        var x = 0f; var i16 = 0
        for ((n, cp) in cps.withIndex()) {
            out[n] = x
            val units = Character.charCount(cp)
            var a = 0f
            for (k in 0 until units) if (i16 + k < adv.size) a += adv[i16 + k]
            i16 += units
            x += a + spacingPx
        }
        out[cps.size] = x
        return out
    }

    /** A readout legend (meter_text.h legendLetter commands: op 0 M / 1 L / 2 Q, x1 y1 x2 y2) stroked into W×H. */
    @JvmStatic fun legend(cmds: FloatArray, k: Float, stroke: Float, w: Int, h: Int, pad: Int): ByteArray? = try {
        val path = Path()
        var i = 0
        while (i + 5 <= cmds.size) {
            when (cmds[i].toInt()) {
                0 -> path.moveTo(cmds[i + 1], cmds[i + 2])
                1 -> path.lineTo(cmds[i + 1], cmds[i + 2])
                else -> path.quadTo(cmds[i + 1], cmds[i + 2], cmds[i + 3], cmds[i + 4])
            }
            i += 5
        }
        val bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ALPHA_8)
        val c = Canvas(bmp)
        c.translate(pad.toFloat(), pad.toFloat()); c.scale(k, k)
        val p = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE; strokeWidth = stroke; strokeCap = Paint.Cap.BUTT; strokeJoin = Paint.Join.MITER; color = Color.WHITE
        }
        c.drawPath(path, p)
        pack(bmp, -pad, -pad)
    } catch (_: Throwable) { null }
}

class VibeGpuMeterView(context: Context, val readout: Boolean) : TextureView(context), TextureView.SurfaceTextureListener {
    companion object { private val ids = AtomicInteger(1) }
    var gid = 0; private set
    // the props as last set (replayed into a new native record on re-attach)
    private val strs = HashMap<String, String?>()
    private val nums = HashMap<String, Double>()
    private var zones: Array<String?>? = null
    private var surface: Surface? = null
    private var lastWidth = -1.0
    private var corner = 0f

    init {
        isOpaque = false
        surfaceTextureListener = this
        VibeGpuText.ctx = context.applicationContext
        bind()
    }
    private fun bind() {
        gid = 100000 + ids.getAndIncrement()
        VibeGpuMeterNative.nativeAdd(gid, readout)
        VibeGpuMeterNative.views[gid] = this
        for ((k, v) in strs) VibeGpuMeterNative.nativeStr(gid, k, v)
        for ((k, v) in nums) VibeGpuMeterNative.nativeNum(gid, k, v)
        zones?.let { VibeGpuMeterNative.nativeZones(gid, it) }
    }
    fun str(k: String, v: String?) { strs[k] = v; VibeGpuMeterNative.nativeStr(gid, k, v); VibeGpuRenderThread.wake() }
    fun num(k: String, v: Double) { nums[k] = v; VibeGpuMeterNative.nativeNum(gid, k, v); VibeGpuRenderThread.wake() }
    fun setZones(a: Array<String?>?) { zones = a; VibeGpuMeterNative.nativeZones(gid, a); VibeGpuRenderThread.wake() }
    fun setCorner(r: Float) {
        corner = r
        if (r > 0) {
            outlineProvider = object : ViewOutlineProvider() {
                override fun getOutline(view: View, o: Outline) { o.setRoundRect(0, 0, view.width, view.height, corner) }
            }
            clipToOutline = true
        } else { clipToOutline = false }
        invalidateOutline()
    }

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        if (!VibeGpuMeterNative.views.containsKey(gid)) bind()
        VibeGpuRenderThread.attachedMeter()
    }
    override fun onDetachedFromWindow() {
        val id = gid
        VibeGpuMeterNative.views.remove(id)
        VibeGpuRenderThread.handler.post { VibeGpuMeterNative.nativeRemove(id) }
        VibeGpuRenderThread.detachedMeter()
        super.onDetachedFromWindow()
    }

    private fun push(st: SurfaceTexture?, w: Int, h: Int) {
        val id = gid
        val scale = resources.displayMetrics.density.toDouble()
        if (st == null) {
            VibeGpuRenderThread.handler.post { VibeGpuMeterNative.nativeSurface(id, null, 0, 0, scale) }
            return
        }
        val s = surface ?: Surface(st).also { surface = it }
        VibeGpuRenderThread.handler.post { VibeGpuMeterNative.nativeSurface(id, s, w, h, scale) }
        VibeGpuRenderThread.wake()
    }
    override fun onSurfaceTextureAvailable(st: SurfaceTexture, w: Int, h: Int) = push(st, w, h)
    override fun onSurfaceTextureSizeChanged(st: SurfaceTexture, w: Int, h: Int) = push(st, w, h)
    override fun onSurfaceTextureUpdated(st: SurfaceTexture) {}
    override fun onSurfaceTextureDestroyed(st: SurfaceTexture): Boolean {
        val id = gid
        val s = surface; surface = null
        // ★ the EGL surface goes first (render thread), THEN the SurfaceTexture is released
        VibeGpuRenderThread.handler.post {
            VibeGpuMeterNative.nativeSurface(id, null, 0, 0, 1.0)
            s?.release()
            Handler(Looper.getMainLooper()).post { st.release() }
        }
        return false
    }

    fun emitContentWidth(width: Double) {
        if (width == lastWidth) return
        lastWidth = width
        val rc = context as? ReactContext ?: return
        val surfaceId = UIManagerHelper.getSurfaceId(this)
        UIManagerHelper.getEventDispatcherForReactTag(rc, id)?.dispatchEvent(ContentWidthEvent(surfaceId, id, width))
    }
}

class ContentWidthEvent(surfaceId: Int, viewTag: Int, private val width: Double) : Event<ContentWidthEvent>(surfaceId, viewTag) {
    override fun getEventName() = "topContentWidth"
    override fun getEventData(): WritableMap = Arguments.createMap().apply { putDouble("width", width) }
}

private fun cssOrNull(v: String?): String? = v?.takeIf { it.isNotEmpty() }

class VibeGpuMeterManager : SimpleViewManager<VibeGpuMeterView>() {
    override fun getName() = "VibeGpuMeter"
    override fun createViewInstance(ctx: ThemedReactContext) = VibeGpuMeterView(ctx, false)
    @ReactProp(name = "kind") fun kind(v: VibeGpuMeterView, s: String?) = v.str("kind", s)
    @ReactProp(name = "meterTrack") fun meterTrack(v: VibeGpuMeterView, s: String?) = v.str("meterTrack", cssOrNull(s))
    @ReactProp(name = "meterZones") fun meterZones(v: VibeGpuMeterView, a: ReadableArray?) =
        v.setZones(a?.let { arr -> Array(arr.size()) { i -> arr.getString(i) } })
    @ReactProp(name = "peakLine") fun peakLine(v: VibeGpuMeterView, s: String?) = v.str("peakLine", cssOrNull(s))
    @ReactProp(name = "sqlLine") fun sqlLine(v: VibeGpuMeterView, s: String?) = v.str("sqlLine", cssOrNull(s))
    @ReactProp(name = "sqlHalo") fun sqlHalo(v: VibeGpuMeterView, s: String?) = v.str("sqlHalo", cssOrNull(s))
    @ReactProp(name = "padX", defaultDouble = 7.0) fun padX(v: VibeGpuMeterView, d: Double) = v.num("padX", d)
    @ReactProp(name = "padTop", defaultDouble = 6.0) fun padTop(v: VibeGpuMeterView, d: Double) = v.num("padTop", d)
    @ReactProp(name = "ledH", defaultDouble = 13.0) fun ledH(v: VibeGpuMeterView, d: Double) = v.num("ledH", d)
    @ReactProp(name = "gap", defaultDouble = 4.0) fun gap(v: VibeGpuMeterView, d: Double) = v.num("gap", d)
    @ReactProp(name = "steadyLeds") fun steadyLeds(v: VibeGpuMeterView, b: Boolean) = v.num("steadyLeds", if (b) 1.0 else 0.0)
    @ReactProp(name = "reduceMotion") fun reduceMotion(v: VibeGpuMeterView, b: Boolean) = v.num("reduceMotion", if (b) 1.0 else 0.0)
    @ReactProp(name = "capHz") fun capHz(v: VibeGpuMeterView, d: Double) = v.num("capHz", d)
    @ReactProp(name = "cornerRadius") fun cornerRadius(v: VibeGpuMeterView, d: Double) =
        v.setCorner((d * v.resources.displayMetrics.density).toFloat())
    @ReactProp(name = "paused") fun paused(v: VibeGpuMeterView, b: Boolean) = v.num("paused", if (b) 1.0 else 0.0)
}

class VibeGpuReadoutManager : SimpleViewManager<VibeGpuMeterView>() {
    override fun getName() = "VibeGpuReadout"
    override fun createViewInstance(ctx: ThemedReactContext) = VibeGpuMeterView(ctx, true)
    override fun getExportedCustomDirectEventTypeConstants(): MutableMap<String, Any> =
        mutableMapOf("topContentWidth" to mutableMapOf("registrationName" to "onContentWidth"))
    @ReactProp(name = "field") fun field(v: VibeGpuMeterView, s: String?) = v.str("field", s)
    @ReactProp(name = "face") fun face(v: VibeGpuMeterView, s: String?) = v.str("face", s)
    @ReactProp(name = "fontSize", defaultDouble = 11.0) fun fontSize(v: VibeGpuMeterView, d: Double) = v.num("fontSize", d)
    @ReactProp(name = "lineHeight", defaultDouble = 13.0) fun lineHeight(v: VibeGpuMeterView, d: Double) = v.num("lineHeight", d)
    @ReactProp(name = "color") fun color(v: VibeGpuMeterView, s: String?) = v.str("color", cssOrNull(s))
    @ReactProp(name = "sqlColor") fun sqlColor(v: VibeGpuMeterView, s: String?) = v.str("sqlColor", cssOrNull(s))
    @ReactProp(name = "glow") fun glow(v: VibeGpuMeterView, s: String?) = v.str("glow", cssOrNull(s))
    @ReactProp(name = "sqlGlow") fun sqlGlow(v: VibeGpuMeterView, s: String?) = v.str("sqlGlow", cssOrNull(s))
    @ReactProp(name = "ghostColor") fun ghostColor(v: VibeGpuMeterView, s: String?) = v.str("ghostColor", cssOrNull(s))
    @ReactProp(name = "unit") fun unit(v: VibeGpuMeterView, s: String?) = v.str("unit", s)
    @ReactProp(name = "noBar") fun noBar(v: VibeGpuMeterView, b: Boolean) = v.num("noBar", if (b) 1.0 else 0.0)
    @ReactProp(name = "statusDefault") fun statusDefault(v: VibeGpuMeterView, b: Boolean) = v.num("statusDefault", if (b) 1.0 else 0.0)
    @ReactProp(name = "staticText") fun staticText(v: VibeGpuMeterView, s: String?) = v.str("staticText", s)
    @ReactProp(name = "fallbackText") fun fallbackText(v: VibeGpuMeterView, s: String?) = v.str("fallbackText", s)
    @ReactProp(name = "tagText") fun tagText(v: VibeGpuMeterView, s: String?) = v.str("tagText", cssOrNull(s))
    @ReactProp(name = "tagBorder") fun tagBorder(v: VibeGpuMeterView, s: String?) = v.str("tagBorder", cssOrNull(s))
    @ReactProp(name = "tagBg") fun tagBg(v: VibeGpuMeterView, s: String?) = v.str("tagBg", cssOrNull(s))
    @ReactProp(name = "capHz") fun capHz(v: VibeGpuMeterView, d: Double) = v.num("capHz", d)
    @ReactProp(name = "paused") fun paused(v: VibeGpuMeterView, b: Boolean) = v.num("paused", if (b) 1.0 else 0.0)
}
