// gles_renderer.cpp — ★★★ 12-18 THE NATIVE GPU RENDERER ON ANDROID, OpenGL ES 3.0 (docs/v12/NATIVE-GPU-RENDERER.md stage 3;
// Stuart 12-18: "get the android app upto the level of the iOS app using OGL/Vulkan"). A line-for-line port of
// modules/vibe-spectrum/VibeGpuWaterfall.mm (Metal) — CHANGE ONE, CHANGE BOTH:
//
//   • ONE persistent R8 texture; only the rows SpectrumEngine::pollGpu hands over are uploaded (glTexSubImage2D a row),
//     the whole image only on a zoom's re-fan / growth / a new view.
//   • WF_SKSL (WaterfallView.tsx) as GLSL ES 3.00 — the MSL version's maths unchanged. Metal's pixel-coordinate sampler is
//     emulated by dividing by the texture size; GL's window origin is bottom-left, so y is flipped once at the top.
//   • gpu_pace.h + TraceGlide drive which rows show and the trace's glide — the same C++ the Metal view runs.
//   • The scale stamps (12-18 native on iOS) — Kotlin draws each into a bitmap ONCE (VibeGpuWaterfallView.kt), this file
//     uploads it and moves / fades the quad with stampLine / stampAlpha, as VGView placeStamps does with CALayers.
//
// THREADING: everything GL runs on ONE render thread (VibeGpuRenderThread.kt — a HandlerThread with its own Choreographer:
// unlike iOS nothing here touches the UI thread). Props arrive on the UI thread and are kept under `mx` per view.
// Two TextureViews (part "wf" and "spec") share the one EGL context, as the two Metal views share VGRenderer.
#include <jni.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <android/native_window_jni.h>
#include <android/log.h>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "spectrum_engine.h"
#include "spec_socket.h"
#include "gpu_pace.h"
#include "gles_shared.h"

#define VGLOG(...) __android_log_print(ANDROID_LOG_INFO, "VibeGPU", __VA_ARGS__)

using vibespec::SpectrumEngine;
using vibespec::GpuUpdate;

namespace {

// ── Shaders (GLSL ES 3.00) ─────────────────────────────────────────────────────────────────────────────────────────
const char* kFullVS = R"(#version 300 es
void main() {
  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
})";

// WF_SKSL main() — VibeGpuWaterfall.mm vg_waterfall, unchanged in its maths. fmod-then-wrap = GLSL's floor mod.
const char* kWfFS = R"(#version 300 es
precision highp float;
uniform float uHeadF, uFrac, uN, uQuant, uRows, uVisibleRows, uTexW, uDrawW, uDrawH, uSharp, uContrast, uMoLo, uMoHi,
              uRowPx, uColPx, uZA, uZB, uScale, uViewHpx, uTexH;
uniform sampler2D wf;
uniform sampler2D lut;
out vec4 fragColor;
float ev(float x, float r) { return texture(wf, vec2(x / uTexW, r / uTexH)).r; }
float px(float x, float r) {
  if (x < 0.0 || x > uTexW) { return 0.0; }
  return ev(clamp(x, 0.5, uTexW - 0.5), r);
}
void main() {
  vec2 xy = vec2(gl_FragCoord.x, uViewHpx - gl_FragCoord.y) / uScale;
  float Lc = xy.y / uDrawH * uVisibleRows;
  float L  = uQuant > 0.5 ? floor(Lc) : Lc;
  float R  = uFrac * uN;
  if (uQuant > 0.5) { R = floor(R + 0.0001); }
  float A  = (uHeadF - 2.0) * uN + R - L;
  float fI = floor(A / uN);
  float t  = A / uN - fI;
  if (uQuant > 0.5) { t = step(0.5, t); }
  float r1 = mod(fI, uRows) + 0.5;
  float r2 = mod(fI + 1.0, uRows) + 0.5;
  float tx = (uZA * (xy.x / uDrawW) + uZB) * uTexW;
  float h = 0.0;
  float g = 1.0;
  if (fI >= uMoLo && fI <= uMoHi && (uQuant < 0.5 || t == 0.0)) {
    float ms = mod(fI, uRows);
    float mk = ceil(uRows / uTexW);
    float mc = mod(ms, uTexW) + 0.5;
    float my = uRows + floor(ms / uTexW) + 0.5;
    float hb = ev(mc, my);
    float lb = ev(mc, my + mk);
    h = (floor(hb * 255.0 + 0.5) * 256.0 + floor(lb * 255.0 + 0.5) - 32768.0) / 64.0;
    float gh = ev(mc, my + 2.0 * mk);
    float gl = ev(mc, my + 3.0 * mk);
    g = exp2((floor(gh * 255.0 + 0.5) * 256.0 + floor(gl * 255.0 + 0.5) - 32768.0) / 4096.0);
  }
  float mid = uTexW * 0.5;
  float c, l, r;
  if (tx < 0.0 || tx > uTexW) {
    c = 0.0;
  } else if (h != 0.0 || g != 1.0) {
    float tc = uQuant > 0.5 ? 1.0 - (Lc - L) : t;
    float xa0 = mid + ((tx - mid) - tc * h) / (1.0 + tc * (g - 1.0));
    float mv = (g - 1.0) * (xa0 - mid) + h;
    float K  = clamp(ceil(abs(mv) * uRowPx * uColPx), 1.0, 6.0);
    float acc = 0.0;
    float mx  = 0.0;
    for (int k = 0; k < 6; k++) {
      if (float(k) < K) {
        float tk = clamp(tc + ((float(k) + 0.5) / K - 0.5) * uRowPx, 0.0, 1.0);
        float xa = mid + ((tx - mid) - tk * h) / (1.0 + tk * (g - 1.0));
        float xb = mid + g * (xa - mid) + h;
        bool ina = xa >= 0.0 && xa <= uTexW;
        bool inb = xb >= 0.0 && xb <= uTexW;
        float v = ina ? px(xa, r1) : px(xb, r2);
        if (uQuant < 0.5 && ina && inb) { v = mix(v, px(xb, r2), tk); }
        acc += v;
        mx = max(mx, v);
      }
    }
    float mean = acc / K;
    c = mix(mean, mx, smoothstep(0.03, 0.10, mx - mean));
    if (uSharp > 0.0 && K < 1.5) {
      float xa = xa0;
      float xb = mid + g * (xa - mid) + h;
      l = px(xa - 1.0, r1);
      r = px(xa + 1.0, r1);
      if (uQuant < 0.5) { l = mix(l, px(xb - 1.0, r2), tc); r = mix(r, px(xb + 1.0, r2), tc); }
      c = c + uSharp * (c - (l + r) * 0.5);
    }
  } else {
    tx = clamp(tx, 0.5, uTexW - 0.5);
    float xl = max(tx - 1.0, 0.5);
    float xr = min(tx + 1.0, uTexW - 0.5);
    if (t == 0.0 || t == 1.0) {
      float rr = t == 0.0 ? r1 : r2;
      c = ev(tx, rr);
      if (uSharp > 0.0) {
        l = ev(xl, rr);
        r = ev(xr, rr);
        c = c + uSharp * (c - (l + r) * 0.5);
      }
    } else {
      c = mix(ev(tx, r1), ev(tx, r2), t);
      if (uSharp > 0.0) {
        l = mix(ev(xl, r1), ev(xl, r2), t);
        r = mix(ev(xr, r1), ev(xr, r2), t);
        c = c + uSharp * (c - (l + r) * 0.5);
      }
    }
  }
  if (fI + uRows < uHeadF + 8.0) { c = 0.0; }
  float raw = clamp(c, 0.0, 1.0);
  float s   = raw * raw * (3.0 - 2.0 * raw);
  float v   = uContrast > 0.0 ? mix(raw, s, uContrast) : mix(raw, raw * 0.5 + 0.25, -uContrast);
  fragColor = texture(lut, vec2((clamp(v, 0.0, 1.0) * 255.0 + 0.5) / 256.0, 0.5));
})";

// The trace's fill (9-stop gradient specTop → wfTop) and the peak hold's blurred line — vg_fill_* / vg_line_*.
const char* kFillVS = R"(#version 300 es
layout(location = 0) in vec2 p;
uniform vec2 uSize;
out float vy;
void main() { gl_Position = vec4(p.x / uSize.x * 2.0 - 1.0, 1.0 - p.y / uSize.y * 2.0, 0.0, 1.0); vy = p.y; })";
const char* kFillFS = R"(#version 300 es
precision highp float;
uniform float uSpecTop, uWfTop, uOpacity;
uniform vec4 uStops[9];
in float vy;
out vec4 fragColor;
void main() {
  float t = clamp((vy - uSpecTop) / max(1.0, uWfTop - uSpecTop), 0.0, 1.0) * 8.0;
  int i = min(int(floor(t)), 7);
  vec4 c = mix(uStops[i], uStops[i + 1], t - float(i));
  float a = c.a * uOpacity;
  fragColor = vec4(c.rgb * a, a);
})";
const char* kLineVS = R"(#version 300 es
layout(location = 0) in vec2 p;
layout(location = 1) in float d;
uniform vec2 uSize;
out float vd;
void main() { gl_Position = vec4(p.x / uSize.x * 2.0 - 1.0, 1.0 - p.y / uSize.y * 2.0, 0.0, 1.0); vd = d; })";
const char* kLineFS = R"(#version 300 es
precision highp float;
uniform float uSigma;
uniform vec4 uPeak;
in float vd;
out vec4 fragColor;
float vg_erf(float x) {
  float s = sign(x); x = abs(x);
  float t = 1.0 / (1.0 + 0.3275911 * x);
  float y = 1.0 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * exp(-x * x);
  return s * y;
}
void main() {
  float k = 1.0 / (uSigma * 1.41421356);
  float cov = 0.5 * (vg_erf((vd + 0.5) * k) - vg_erf((vd - 0.5) * k));
  float a = uPeak.a * cov;
  fragColor = vec4(uPeak.rgb * a, a);
})";
// A scale stamp: a premultiplied RGBA bitmap at (0, y) pt, faded by uAlpha.
const char* kStampVS = R"(#version 300 es
uniform vec4 uRect;   // x, y, w, h in pt
uniform vec2 uSize;   // the view in pt
out vec2 uv;
void main() {
  vec2 c = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1));
  vec2 p = uRect.xy + c * uRect.zw;
  uv = c;
  gl_Position = vec4(p.x / uSize.x * 2.0 - 1.0, 1.0 - p.y / uSize.y * 2.0, 0.0, 1.0);
})";
const char* kStampFS = R"(#version 300 es
precision mediump float;
uniform sampler2D tex;
uniform float uAlpha;
in vec2 uv;
out vec4 fragColor;
void main() { fragColor = texture(tex, uv) * uAlpha; })";

GLuint compile(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[2048]; glGetShaderInfoLog(s, sizeof log, nullptr, log); VGLOG("shader compile failed: %s", log); glDeleteShader(s); return 0; }
    return s;
}
GLuint program(const char* vs, const char* fs) {
    GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return 0;
    GLuint p = glCreateProgram();
    glAttachShader(p, v); glAttachShader(p, f); glLinkProgram(p);
    glDeleteShader(v); glDeleteShader(f);
    GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { char log[2048]; glGetProgramInfoLog(p, sizeof log, nullptr, log); VGLOG("link failed: %s", log); glDeleteProgram(p); return 0; }
    return p;
}

double wallMs() {
    return (double)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// ── A view's props (set on the UI thread) ──────────────────────────────────────────────────────────────────────────
struct Stamp { double frame = 0, born = 0, lastY = NAN, lastA = NAN; int w = 0, h = 0; std::vector<uint8_t> px; GLuint tex = 0; };
struct View {
    std::string part;
    // UI-thread side, under mx
    std::mutex mx;
    double visibleRows = 100, rowPx = 1, colPx = 1, sharp = 0, contrast = 0, drawH = 1;
    double specTop = 0, wfTop = 0, fillOpacity = 0.85;
    bool specShow = true, peakHold = true;
    double capHz = 0;
    std::vector<uint8_t> lut; bool lutDirty = false;
    float stops[36] = {}; bool haveStops = false;
    float peak[4] = {1, 1, 1, 0.85f};
    // stamps: bitmaps made by Kotlin on a change (stampsNew), positions moved here
    std::vector<Stamp> stampsIn; bool stampsNew = false;
    double stampRowPt = 0, stampBand = 13;
    // render-thread side
    ANativeWindow* win = nullptr;
    EGLSurface surf = EGL_NO_SURFACE;
    int wPx = 0, hPx = 0; double scale = 1;
    /** ★ 12-20 part "both": the trace above, the waterfall below, one surface. The waterfall's height in px (from the bottom). */
    int wfHPx() const { return part == "both" ? std::max(1, hPx - (int)std::lround(wfTop * scale)) : hPx; }
    std::vector<Stamp> stamps;
    bool stampsMoved = false;
};

struct WfU {
    float uHeadF, uFrac, uN, uQuant, uRows, uVisibleRows, uTexW, uDrawW, uDrawH, uSharp, uContrast, uMoLo, uMoHi,
          uRowPx, uColPx, uZA, uZB, scale, viewH, texH;
};

class Renderer {
public:
    std::mutex viewsMx;
    std::map<int, std::shared_ptr<View>> views;
    bool needsDraw = true, specDirty = true;

    std::shared_ptr<View> viewFor(const char* part) {
        std::lock_guard<std::mutex> lk(viewsMx);
        for (auto& kv : views) if ((kv.second->part == part || kv.second->part == "both") && kv.second->surf != EGL_NO_SURFACE) return kv.second;
        return nullptr;
    }

    // ── EGL ──
    bool ensureContext() {
        if (ctx_ != EGL_NO_CONTEXT) return true;
        if (failed_) return false;
        dpy_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (dpy_ == EGL_NO_DISPLAY || !eglInitialize(dpy_, nullptr, nullptr)) { failed_ = true; VGLOG("no EGL display"); return false; }
        // 4× MSAA (the Skia fill and line are anti-aliased; Metal resolves a 4× target): asked first, none if refused.
        for (int samples : {4, 0}) {
            const EGLint attr[] = { EGL_RENDERABLE_TYPE, 0x40 /* EGL_OPENGL_ES3_BIT_KHR */, EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
                                    EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                                    EGL_DEPTH_SIZE, 0, EGL_STENCIL_SIZE, 0,
                                    EGL_SAMPLE_BUFFERS, samples ? 1 : 0, EGL_SAMPLES, samples, EGL_NONE };
            EGLint n = 0;
            if (eglChooseConfig(dpy_, attr, &cfg_, 1, &n) && n > 0) { samples_ = samples; break; }
        }
        if (!cfg_) { failed_ = true; VGLOG("no ES3 config"); return false; }
        const EGLint cattr[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
        ctx_ = eglCreateContext(dpy_, cfg_, EGL_NO_CONTEXT, cattr);
        if (ctx_ == EGL_NO_CONTEXT) { failed_ = true; VGLOG("no ES3 context"); return false; }
        // a 1×1 pbuffer to make the context current with no window (uploads, deletes)
        const EGLint pattr[] = { EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE };
        EGLConfig pcfg = nullptr; EGLint n = 0;
        const EGLint pc[] = { EGL_RENDERABLE_TYPE, 0x40, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                              EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE };
        if (eglChooseConfig(dpy_, pc, &pcfg, 1, &n) && n > 0) pbuf_ = eglCreatePbufferSurface(dpy_, pcfg, pattr);
        if (!makeCurrent(pbuf_)) {
            // some drivers refuse a pbuffer from another config with this context: no current surface then (KHR_surfaceless)
            eglMakeCurrent(dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx_);
        }
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex_);
        wfProg_ = program(kFullVS, kWfFS);
        fillProg_ = program(kFillVS, kFillFS);
        lineProg_ = program(kLineVS, kLineFS);
        stampProg_ = program(kStampVS, kStampFS);
        if (!wfProg_ || !fillProg_ || !lineProg_ || !stampProg_) { failed_ = true; return false; }
        glGenVertexArrays(1, &vao_);
        glGenBuffers(1, &vbo_);
        auto loc = [](GLuint p, const char* n) { return glGetUniformLocation(p, n); };
        static const char* wfNames[] = { "uHeadF", "uFrac", "uN", "uQuant", "uRows", "uVisibleRows", "uTexW", "uDrawW", "uDrawH",
            "uSharp", "uContrast", "uMoLo", "uMoHi", "uRowPx", "uColPx", "uZA", "uZB", "uScale", "uViewHpx", "uTexH" };
        for (int i = 0; i < 20; i++) wfLoc_[i] = loc(wfProg_, wfNames[i]);
        glUseProgram(wfProg_);
        glUniform1i(loc(wfProg_, "wf"), 0); glUniform1i(loc(wfProg_, "lut"), 1);
        glUseProgram(stampProg_); glUniform1i(loc(stampProg_, "tex"), 0);
        VGLOG("GLES ready: %s / %s, MSAA %d, max texture %d", (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION), samples_, maxTex_);
        return true;
    }
    bool makeCurrent(EGLSurface s) { return s != EGL_NO_SURFACE && eglMakeCurrent(dpy_, s, s, ctx_) == EGL_TRUE; }
    EGLDisplay display() const { return dpy_; }
    EGLConfig config() const { return cfg_; }
    void makeAnyPublic() { makeAny(); }

    void setSurface(int id, ANativeWindow* win, int w, int h, double scale) {
        if (!ensureContext()) { if (win) ANativeWindow_release(win); return; }
        std::shared_ptr<View> v;
        { std::lock_guard<std::mutex> lk(viewsMx); auto it = views.find(id); if (it != views.end()) v = it->second; }
        if (!v) { if (win) ANativeWindow_release(win); return; }
        if (v->win != win || !win) dropSurface(*v);
        if (win && v->surf == EGL_NO_SURFACE) {
            v->win = win;
            v->surf = eglCreateWindowSurface(dpy_, cfg_, win, nullptr);
            if (v->surf == EGL_NO_SURFACE) VGLOG("window surface failed 0x%x", eglGetError());
            else if (makeCurrent(v->surf)) eglSwapInterval(dpy_, 0);   // ★ paced by Choreographer; two surfaces must not block each other
        } else if (win && v->win == win) {
            ANativeWindow_release(win);   // the same window again: one reference is enough
        }
        v->wPx = w; v->hPx = h; v->scale = scale > 0 ? scale : 1;
        { std::lock_guard<std::mutex> lk(v->mx); if (!v->stampsIn.empty() || !v->stamps.empty()) v->stampsNew = true; }
        needsDraw = specDirty = true;
    }
    void dropSurface(View& v) {
        if (v.surf != EGL_NO_SURFACE) {
            if (!makeCurrent(pbuf_)) eglMakeCurrent(dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx_);
            eglDestroySurface(dpy_, v.surf);
            v.surf = EGL_NO_SURFACE;
        }
        if (v.win) { ANativeWindow_release(v.win); v.win = nullptr; }
    }
    void removeView(int id) {
        std::shared_ptr<View> v;
        { std::lock_guard<std::mutex> lk(viewsMx); auto it = views.find(id); if (it == views.end()) return; v = it->second; views.erase(it); }
        if (ctx_ != EGL_NO_CONTEXT) {
            for (auto& s : v->stamps) if (s.tex) glDeleteTextures(1, &s.tex);
            dropSurface(*v);
        }
        bool none; { std::lock_guard<std::mutex> lk(viewsMx); none = views.empty(); }
        if (none) reset();
    }
    /** No view left (the SDR screen closed): a new screen starts with a whole image and a fresh pacer — VGRenderer detach. */
    void reset() {
        pace_ = vibegpu::Pacer(); glide_.clear(); peak_.clear(); avail_ = 0; lastTs_ = 0; engine_.reset();
        if (ctx_ != EGL_NO_CONTEXT && ring_) { glDeleteTextures(1, &ring_); }
        ring_ = 0; ringW_ = ringH_ = 0; fullAsked_ = false;
    }

    /** One display frame. Returns 2 = busy (the panel's top rate), 1 = rows scrolling (60), 0 = idle (a slow beat),
     *  -1 = nothing to drive (no engine / no GPU mode yet: the next frame asks again). */
    int tick(double ts) {
        if (!ensureContext()) return -1;
        const double gap = lastTs_ > 0 ? ts - lastTs_ : 16;
        lastTs_ = ts;
        auto eng = engine_.lock();
        auto cur = vibespec::currentEngine();
        if (cur != eng) {
            engine_ = cur; eng = cur;
            pace_ = vibegpu::Pacer(); glide_.clear(); peak_.clear(); avail_ = 0;
            if (ring_) { makeAny(); glDeleteTextures(1, &ring_); ring_ = 0; }
            ringW_ = ringH_ = 0; fullAsked_ = false;
        }
        if (!eng || !eng->gpu()) return -1;
        if (!ring_ && !fullAsked_) { eng->gpuRequestFull(); fullAsked_ = true; }

        bool rowsNew = false, rowsDraw = false;
        if (eng->pollGpu(upd_)) {
            if (upd_.ring) {
                upload();
                avail_ = upd_.head; rows_ = upd_.rows; moLo_ = upd_.moLo; moHi_ = upd_.moHi;
                pace_.easeStep(upd_.fanK, upd_.fanC, ts);
                rowsNew = true; rowsDraw = vibegpu::rowsRedraw(upd_.full);
            }
            if (upd_.specNew) {
                specHidden_ = upd_.specHidden;
                if (upd_.specHidden) glide_.clear(); else glide_.target(upd_.spec);
                specDirty = true;
            }
            if (upd_.peakNew) { peak_.swap(upd_.peakXY); specDirty = true; }
        }
        quant_ = upd_.quant;
        const double wall = wallMs();
        const bool interacting = upd_.smoothTune && wall - upd_.interactAt < 1000;
        const double tgt = upd_.rowRate > 0 ? upd_.rowRate / 1000.0 : 0;
        if (avail_ > 0) pace_.tick(avail_, ts, gap, interacting, quant_, tgt, upd_.rowRate > 0);
        eng->setGpuShown(pace_.uHead, pace_.scrollFrac, pace_.uQuantDraw, ts);
        if (glide_.tick(gap, ts)) specDirty = true;

        auto wfv = viewFor("wf"), spv = viewFor("spec");
        bool stampsChanged = false;
        if (wfv) stampsChanged = placeStamps(*wfv, pace_.uHead, pace_.scrollFrac, pace_.uQuantDraw);
        WfU u = uniformsFor(wfv.get());
        bool lutNew = false;
        if (wfv) { std::lock_guard<std::mutex> lk(wfv->mx); lutNew = wfv->lutDirty; }
        const bool wfChanged = rowsDraw || needsDraw || lutNew || stampsChanged || std::memcmp(&u, &lastU_, sizeof u) != 0;
        if (wfv && wfv == spv) {
            /* ★★★ 12-20 ONE SURFACE (Moto G35: the trace's own TextureView made the app redraw its whole window for every trace frame, ~31 %
             *  of a core at 60; a second SurfaceView halved both). Either part changed = both drawn, one swap: the swapped-in buffer is
             *  an old one, so nothing in it may be kept. */
            if ((ring_ && wfChanged) || specDirty) {
                if (makeCurrent(wfv->surf)) {
                    glViewport(0, 0, wfv->wPx, wfv->hPx); glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
                    if (ring_) drawWaterfall(*wfv, u, false);
                    drawSpec(*wfv, false);
                    eglSwapBuffers(dpy_, wfv->surf);
                }
                lastU_ = u; specDirty = false;
            }
        } else {
            if (wfv && ring_ && wfChanged) { drawWaterfall(*wfv, u, true); lastU_ = u; }
            if (spv && specDirty) { drawSpec(*spv, true); specDirty = false; }
        }
        needsDraw = false;

        const bool moved = upd_.interactAt > 0 && wall - upd_.interactAt < 1000;
        const bool busy = moved || interacting || pace_.moving() || !glide_.settled;
        idleFrames_ = (rowsNew || busy) ? 0 : idleFrames_ + 1;
        return busy ? 2 : idleFrames_ > 60 ? 0 : 1;
    }
    double capHz() { auto v = viewFor("wf"); if (!v) return 0; std::lock_guard<std::mutex> lk(v->mx); return v->capHz; }

private:
    EGLDisplay dpy_ = EGL_NO_DISPLAY;
    EGLConfig cfg_ = nullptr;
    EGLContext ctx_ = EGL_NO_CONTEXT;
    EGLSurface pbuf_ = EGL_NO_SURFACE;
    int samples_ = 0; GLint maxTex_ = 2048;
    bool failed_ = false;
    GLuint wfProg_ = 0, fillProg_ = 0, lineProg_ = 0, stampProg_ = 0, vao_ = 0, vbo_ = 0, ring_ = 0, lutTex_ = 0;
    GLint wfLoc_[20] = {};
    int ringW_ = 0, ringH_ = 0;
    std::weak_ptr<SpectrumEngine> engine_;
    GpuUpdate upd_;
    vibegpu::Pacer pace_;
    vibegpu::TraceGlide glide_;
    std::vector<float> peak_;
    double avail_ = 0, rows_ = 1024, moLo_ = 1, moHi_ = 0, quant_ = 1, lastTs_ = 0;
    bool specHidden_ = false, fullAsked_ = false;
    int idleFrames_ = 0;
    WfU lastU_{};
    std::vector<float> scratch_;

    void makeAny() { if (!makeCurrent(pbuf_)) eglMakeCurrent(dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx_); }

    void upload() {
        const int W = upd_.w, H = upd_.rows + upd_.motionRows;
        if (!upd_.full && (!ring_ || ringW_ != W || ringH_ != H)) return;   // a delta for a texture we do not have: wait for a whole one
        makeAny();
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        if (!ring_ || ringW_ != W || ringH_ != H) {
            if (H > maxTex_ || W > maxTex_) { VGLOG("ring %dx%d beyond this GPU's %d", W, H, maxTex_); return; }
            if (ring_) glDeleteTextures(1, &ring_);
            glGenTextures(1, &ring_);
            glBindTexture(GL_TEXTURE_2D, ring_);
            glTexStorage2D(GL_TEXTURE_2D, 1, GL_R8, W, H);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            ringW_ = W; ringH_ = H; fullAsked_ = false;
        }
        glBindTexture(GL_TEXTURE_2D, ring_);
        if (upd_.full) {
            if (upd_.bytes.size() >= (size_t)W * H)
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RED, GL_UNSIGNED_BYTE, upd_.bytes.data());
        } else {
            for (size_t i = 0; i < upd_.slots.size(); i++)
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, upd_.slots[i], W, 1, GL_RED, GL_UNSIGNED_BYTE, upd_.bytes.data() + i * W);
            if (upd_.motionRows > 0 && upd_.motion.size() >= (size_t)W * upd_.motionRows)
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, upd_.rows, W, upd_.motionRows, GL_RED, GL_UNSIGNED_BYTE, upd_.motion.data());
        }
    }

    WfU uniformsFor(View* v) {
        WfU u{};
        if (!v) return u;
        std::lock_guard<std::mutex> lk(v->mx);
        const double wPt = v->wPx / v->scale;
        u.uHeadF = (float)pace_.uHead; u.uFrac = (float)pace_.scrollFrac; u.uN = 1; u.uQuant = (float)pace_.uQuantDraw;
        u.uRows = (float)rows_; u.uVisibleRows = (float)v->visibleRows; u.uTexW = (float)(ringW_ ? ringW_ : 1024);
        u.uDrawW = (float)wPt; u.uDrawH = (float)v->drawH;
        u.uSharp = (float)v->sharp; u.uContrast = (float)v->contrast;
        u.uMoLo = (float)moLo_; u.uMoHi = (float)moHi_; u.uRowPx = (float)v->rowPx; u.uColPx = (float)v->colPx;
        u.uZA = (float)pace_.uZA; u.uZB = (float)pace_.uZB; u.scale = (float)v->scale;
        u.viewH = (float)v->wfHPx(); u.texH = (float)(ringH_ ? ringH_ : 1);
        return u;
    }

    /** Each stamp onto its row's top edge and its fade — VGView placeStamps (wfStamps.ts stampLine / stampAlpha). Returns
     *  true when anything moved or faded (the waterfall must be drawn again: the stamps are drawn into it). */
    bool placeStamps(View& v, double head, double frac, double quant) {
        double rowPt, band, viewH;
        {
            std::lock_guard<std::mutex> lk(v.mx);
            if (v.stampsNew) {
                for (auto& s : v.stamps) if (s.tex) { makeAny(); glDeleteTextures(1, &s.tex); }
                v.stamps.swap(v.stampsIn); v.stampsIn.clear(); v.stampsNew = false;
                v.stampsMoved = true;
            }
            rowPt = v.stampRowPt; band = v.stampBand > 0 ? v.stampBand : 13;
            viewH = v.wfHPx() / v.scale;
        }
        if (v.stamps.empty() || !(rowPt > 0)) { const bool m = v.stampsMoved; v.stampsMoved = false; return m; }
        const bool q = quant > 0.5;
        const double R = q ? std::floor(frac + 0.0001) : frac;
        bool moved = v.stampsMoved; v.stampsMoved = false;
        for (auto& st : v.stamps) {
            double y = ((head - 3 - st.frame) + R + (q ? 1 : 0)) * rowPt;
            y = std::isfinite(y) ? std::max(-4 * band, std::min(viewH + band, y)) : -4 * band;
            const double fin = std::max(0.0, std::min(1.0, (head - 1 - st.born) / 8.0));
            const double fade = std::max(1.0, viewH * 0.3);
            const double fout = std::max(0.0, std::min(1.0, (viewH - y - band) / fade));
            double a = fin * fout; if (!std::isfinite(a)) a = 0;
            const double yPx = std::round(y * 4) / 4;
            if (yPx == st.lastY && std::fabs(a - st.lastA) < 0.004) continue;
            st.lastY = yPx; st.lastA = a; moved = true;
        }
        return moved;
    }

    void drawWaterfall(View& v, const WfU& u, bool own) {
        if (own && !makeCurrent(v.surf)) return;
        int hPx;
        {
            std::lock_guard<std::mutex> lk(v.mx);
            hPx = v.wfHPx();
            if (v.lutDirty || !lutTex_) {
                if (v.lut.size() < 1024) return;
                if (!lutTex_) {
                    glGenTextures(1, &lutTex_);
                    glBindTexture(GL_TEXTURE_2D, lutTex_);
                    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 256, 1);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                }
                glBindTexture(GL_TEXTURE_2D, lutTex_);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGBA, GL_UNSIGNED_BYTE, v.lut.data());
                v.lutDirty = false;
            }
        }
        glViewport(0, 0, v.wPx, hPx);   // (from the bottom: gl_FragCoord starts there in both cases)
        glDisable(GL_BLEND);
        glUseProgram(wfProg_);
        const float* f = &u.uHeadF;
        for (int i = 0; i < 20; i++) glUniform1f(wfLoc_[i], f[i]);
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, ring_);
        glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, lutTex_);
        glActiveTexture(GL_TEXTURE0);
        glBindVertexArray(vao_);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        drawStamps(v, hPx);
        if (own) eglSwapBuffers(dpy_, v.surf);
    }

    void drawStamps(View& v, int hPx) {
        if (v.stamps.empty()) return;
        const float wPt = (float)(v.wPx / v.scale), hPt = (float)(hPx / v.scale);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(stampProg_);
        glUniform2f(glGetUniformLocation(stampProg_, "uSize"), wPt, hPt);
        const GLint lRect = glGetUniformLocation(stampProg_, "uRect"), lA = glGetUniformLocation(stampProg_, "uAlpha");
        for (auto& st : v.stamps) {
            if (!(st.lastA > 0.004) || st.w <= 0 || st.h <= 0) continue;
            if (!st.tex) {
                glGenTextures(1, &st.tex);
                glBindTexture(GL_TEXTURE_2D, st.tex);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, st.w, st.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, st.px.data());
                std::vector<uint8_t>().swap(st.px);
            }
            glBindTexture(GL_TEXTURE_2D, st.tex);
            glUniform4f(lRect, 0, (float)st.lastY, (float)(st.w / v.scale), (float)(st.h / v.scale));
            glUniform1f(lA, (float)st.lastA);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
        glDisable(GL_BLEND);
    }

    void drawSpec(View& v, bool own) {
        if (own && !makeCurrent(v.surf)) return;
        int y0 = 0, hPx = v.hPx;
        double specTop, base, opacity; bool show, peakHold; float stops[36], pk[4]; bool haveStops;
        {
            std::lock_guard<std::mutex> lk(v.mx);
            if (!own) { y0 = v.wfHPx(); hPx = std::max(1, v.hPx - y0); }
            specTop = v.specTop; base = v.wfTop; opacity = v.fillOpacity; show = v.specShow; peakHold = v.peakHold;
            std::memcpy(stops, v.stops, sizeof stops); std::memcpy(pk, v.peak, sizeof pk); haveStops = v.haveStops;
        }
        const double w = v.wPx / v.scale, hPt = hPx / v.scale, sh = base - specTop;
        glViewport(0, y0, v.wPx, hPx);
        if (own) { glClearColor(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT); }
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glBindVertexArray(vao_);
        glBindBuffer(GL_ARRAY_BUFFER, vbo_);
        const std::vector<float>& d = glide_.disp;
        if (show && !specHidden_ && d.size() > 1 && w > 0 && sh > 0) {
            const int wi = (int)std::floor(w), n = (int)d.size(), nDec = (int)std::ceil(w / 2);
            scratch_.clear(); scratch_.reserve((size_t)wi * 2 + 8);
            for (int px = 0; px < wi; px += 2) {
                const float val = d[(size_t)(n == nDec ? px / 2 : std::min(n - 1, (int)std::floor((px / w) * n)))];
                scratch_.push_back((float)px); scratch_.push_back((float)(base - val * sh));
                scratch_.push_back((float)px); scratch_.push_back((float)base);
            }
            scratch_.push_back((float)wi); scratch_.push_back((float)base);
            scratch_.push_back((float)wi); scratch_.push_back((float)base);
            glUseProgram(fillProg_);
            glUniform2f(glGetUniformLocation(fillProg_, "uSize"), (float)w, (float)hPt);
            glUniform1f(glGetUniformLocation(fillProg_, "uSpecTop"), (float)specTop);
            glUniform1f(glGetUniformLocation(fillProg_, "uWfTop"), (float)base);
            glUniform1f(glGetUniformLocation(fillProg_, "uOpacity"), (float)std::max(0.1, std::min(1.0, opacity)));
            float st[36];
            for (int i = 0; i < 9; i++) {
                if (haveStops) { for (int k = 0; k < 4; k++) st[i * 4 + k] = stops[i * 4 + k]; }
                else { st[i * 4] = 0; st[i * 4 + 1] = 1; st[i * 4 + 2] = 0.4f; st[i * 4 + 3] = 1; }
            }
            glUniform4fv(glGetUniformLocation(fillProg_, "uStops"), 9, st);
            glBufferData(GL_ARRAY_BUFFER, scratch_.size() * sizeof(float), scratch_.data(), GL_STREAM_DRAW);
            glEnableVertexAttribArray(0);
            glDisableVertexAttribArray(1);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, (GLsizei)(scratch_.size() / 2));
        }
        if (show && peakHold && !specHidden_ && peak_.size() >= 4) {
            const float R = 4;
            const size_t np = peak_.size() / 2;
            scratch_.clear(); scratch_.reserve(np * 6);
            for (size_t i = 0; i < np; i++) {
                const size_t a = i ? i - 1 : 0, b = i + 1 < np ? i + 1 : i;
                float dx = peak_[2 * b] - peak_[2 * a], dy = peak_[2 * b + 1] - peak_[2 * a + 1];
                const float len = std::sqrt(dx * dx + dy * dy); if (len > 0) { dx /= len; dy /= len; } else { dx = 1; dy = 0; }
                const float nx = -dy, ny = dx, px = peak_[2 * i], py = peak_[2 * i + 1];
                scratch_.push_back(px + nx * R); scratch_.push_back(py + ny * R); scratch_.push_back(R);
                scratch_.push_back(px - nx * R); scratch_.push_back(py - ny * R); scratch_.push_back(-R);
            }
            glUseProgram(lineProg_);
            glUniform2f(glGetUniformLocation(lineProg_, "uSize"), (float)w, (float)hPt);
            glUniform1f(glGetUniformLocation(lineProg_, "uSigma"), (float)(2.0 / std::max(1.0, v.scale)));   // Skia's blur 2 DEVICE px
            glUniform4f(glGetUniformLocation(lineProg_, "uPeak"), pk[0], pk[1], pk[2], pk[3]);
            glBufferData(GL_ARRAY_BUFFER, scratch_.size() * sizeof(float), scratch_.data(), GL_STREAM_DRAW);
            glEnableVertexAttribArray(0);
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);
            glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (const void*)(2 * sizeof(float)));
            glDrawArrays(GL_TRIANGLE_STRIP, 0, (GLsizei)(scratch_.size() / 3));
        }
        glDisable(GL_BLEND);
        if (own) eglSwapBuffers(dpy_, v.surf);
    }
};

Renderer& R() { static Renderer r; return r; }

std::shared_ptr<View> viewById(int id) {
    std::lock_guard<std::mutex> lk(R().viewsMx);
    auto it = R().views.find(id);
    return it == R().views.end() ? nullptr : it->second;
}

}  // namespace

namespace vgl {
bool ensure() { return R().ensureContext(); }
EGLDisplay display() { return R().display(); }
EGLConfig config() { return R().config(); }
bool makeCurrent(EGLSurface s) { return R().makeCurrent(s); }
void makeAny() { R().makeAnyPublic(); }
}

// ── JNI: com.vibesdr.app.VibeGpuNative ─────────────────────────────────────────────────────────────────────────────
// UI thread: nativeAddView, nativeProps, nativeLut, nativeStops, nativePeakColor, nativeStamps (props under the view's mx).
// Render thread: nativeSurface, nativeRemoveView, nativeTick, nativeCapHz.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeGpuNative_nativeAddView(JNIEnv* env, jclass, jint id, jstring part) {
    auto v = std::make_shared<View>();
    const char* p = env->GetStringUTFChars(part, nullptr);
    v->part = p ? p : "wf";
    if (p) env->ReleaseStringUTFChars(part, p);
    std::lock_guard<std::mutex> lk(R().viewsMx);
    R().views[id] = v;
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeGpuNative_nativeSetPart(JNIEnv* env, jclass, jint id, jstring part) {
    auto v = viewById(id); if (!v) return;
    const char* p = env->GetStringUTFChars(part, nullptr);
    std::lock_guard<std::mutex> lk(v->mx);
    v->part = p ? p : "wf";
    if (p) env->ReleaseStringUTFChars(part, p);
    R().needsDraw = R().specDirty = true;
}
/** The numeric props in one array (VibeGpuWaterfallView.kt PROP_*): visibleRows rowPx colPx sharp contrast drawH specTop
 *  wfTop fillOpacity specShow peakHold capHz stampRowPt stampBand. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeGpuNative_nativeProps(JNIEnv* env, jclass, jint id, jdoubleArray arr) {
    auto v = viewById(id); if (!v || !arr) return;
    double p[14] = {};
    const jsize n = std::min<jsize>(14, env->GetArrayLength(arr));
    env->GetDoubleArrayRegion(arr, 0, n, p);
    std::lock_guard<std::mutex> lk(v->mx);
    v->visibleRows = p[0]; v->rowPx = p[1]; v->colPx = p[2]; v->sharp = p[3]; v->contrast = p[4]; v->drawH = p[5];
    v->specTop = p[6]; v->wfTop = p[7]; v->fillOpacity = p[8]; v->specShow = p[9] != 0; v->peakHold = p[10] != 0;
    v->capHz = p[11]; v->stampRowPt = p[12]; v->stampBand = p[13];
    R().needsDraw = R().specDirty = true;
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeGpuNative_nativeLut(JNIEnv* env, jclass, jint id, jbyteArray lut) {
    auto v = viewById(id); if (!v || !lut || env->GetArrayLength(lut) < 1024) return;
    std::lock_guard<std::mutex> lk(v->mx);
    v->lut.resize(1024);
    env->GetByteArrayRegion(lut, 0, 1024, reinterpret_cast<jbyte*>(v->lut.data()));
    v->lutDirty = true;
    R().needsDraw = true;
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeGpuNative_nativeStops(JNIEnv* env, jclass, jint id, jfloatArray stops, jfloatArray peak) {
    auto v = viewById(id); if (!v) return;
    std::lock_guard<std::mutex> lk(v->mx);
    if (stops && env->GetArrayLength(stops) >= 36) { env->GetFloatArrayRegion(stops, 0, 36, v->stops); v->haveStops = true; }
    if (peak && env->GetArrayLength(peak) >= 4) env->GetFloatArrayRegion(peak, 0, 4, v->peak);
    R().specDirty = true;
}
/** The stamps, each drawn once by Kotlin: frames[i], borns[i], and its premultiplied RGBA pixels (w × h device px). */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeGpuNative_nativeStamps(JNIEnv* env, jclass, jint id, jdoubleArray frames, jdoubleArray borns,
                                                jobjectArray pixels, jint w, jint h) {
    auto v = viewById(id); if (!v) return;
    std::vector<Stamp> in;
    const jsize n = frames ? env->GetArrayLength(frames) : 0;
    if (n > 0 && borns && pixels && env->GetArrayLength(borns) >= n && env->GetArrayLength(pixels) >= n && w > 0 && h > 0) {
        std::vector<double> fr(n), bo(n);
        env->GetDoubleArrayRegion(frames, 0, n, fr.data());
        env->GetDoubleArrayRegion(borns, 0, n, bo.data());
        for (jsize i = 0; i < n; i++) {
            auto px = (jbyteArray)env->GetObjectArrayElement(pixels, i);
            if (!px) continue;
            if (env->GetArrayLength(px) >= (jsize)w * h * 4) {
                Stamp s; s.frame = fr[i]; s.born = bo[i]; s.w = w; s.h = h; s.px.resize((size_t)w * h * 4);
                env->GetByteArrayRegion(px, 0, (jsize)s.px.size(), reinterpret_cast<jbyte*>(s.px.data()));
                in.push_back(std::move(s));
            }
            env->DeleteLocalRef(px);
        }
    }
    std::lock_guard<std::mutex> lk(v->mx);
    v->stampsIn.swap(in); v->stampsNew = true;
    R().needsDraw = true;
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeGpuNative_nativeSurface(JNIEnv* env, jclass, jint id, jobject surface, jint w, jint h, jdouble scale) {
    ANativeWindow* win = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    R().setSurface(id, win, w, h, scale);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeGpuNative_nativeRemoveView(JNIEnv*, jclass, jint id) { R().removeView(id); }
extern "C" JNIEXPORT jint JNICALL
Java_com_vibesdr_app_VibeGpuNative_nativeTick(JNIEnv*, jclass, jdouble ts) { return R().tick(ts); }
extern "C" JNIEXPORT jdouble JNICALL
Java_com_vibesdr_app_VibeGpuNative_nativeCapHz(JNIEnv*, jclass) { return R().capHz(); }
