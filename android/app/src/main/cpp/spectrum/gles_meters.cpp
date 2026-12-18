// gles_meters.cpp — ★★★ 12-18 THE LIVE READOUTS ON THE GPU, ANDROID (OpenGL ES 3.0). A port of
// modules/vibe-spectrum/VibeGpuMeterCore.mm (the drawing core) + VibeGpuMeters.mm (the views' stepping and the one clock) —
// CHANGE ONE, CHANGE BOTH. Same primitives, same uber shader (MSL → GLSL ES 3.00: the per-primitive data rides as
// instanced vertex attributes and flat varyings instead of a device buffer; the gradient stops in a float texture), same
// ballistics (meter_ballistics.h), same data (vibespec::meterBoard()).
//
// Text: CoreText is replaced by android.graphics (VibeGpuText.kt — a glyph, a line's layout, a font's metrics, a legend
// path), called back over JNI on the render thread; the RG8 glyph atlas, the glow blur and every placement stay here.
// Glyphs are keyed by CHARACTER (Android exposes no glyph ids) — the strings drawn are short ASCII/Latin readings.
//
// Threading: the vibe-gpu render thread only (VibeGpuRenderThread — the waterfall's thread and EGL context, gles_shared.h).
// Props arrive on the UI thread under each view's mutex.
#include <jni.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/native_window_jni.h>
#include <android/log.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include "meter_state.h"
#include "meter_ballistics.h"
#include "meter_text.h"
#include "gles_shared.h"

#define VMLOG(...) __android_log_print(ANDROID_LOG_INFO, "VibeGpuMeters", __VA_ARGS__)

using namespace vibemeter;

namespace vgm {

struct Col { float r = 0, g = 0, b = 0, a = 0; };
static Col parseColour(const char* css, Col fb = {}) {
    if (!css) return fb;
    std::string s(css);
    s.erase(std::remove_if(s.begin(), s.end(), [](char c) { return c == ' '; }), s.end());
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    if (s == "black") return { 0, 0, 0, 1 };
    if (s == "white") return { 1, 1, 1, 1 };
    if (s == "transparent" || s.empty()) return { 0, 0, 0, 0 };
    if (s[0] == '#') {
        auto h = [&](int i, int n) { return (float)std::strtol(s.substr(i, n).c_str(), nullptr, 16); };
        if (s.size() == 4) return { h(1, 1) * 17 / 255.f, h(2, 1) * 17 / 255.f, h(3, 1) * 17 / 255.f, 1 };
        if (s.size() == 7) return { h(1, 2) / 255.f, h(3, 2) / 255.f, h(5, 2) / 255.f, 1 };
        if (s.size() == 9) return { h(1, 2) / 255.f, h(3, 2) / 255.f, h(5, 2) / 255.f, h(7, 2) / 255.f };
        return fb;
    }
    const size_t o = s.find('(');
    if (o != std::string::npos && (s.rfind("rgb", 0) == 0)) {
        float v[4] = { 0, 0, 0, 1 }; int n = 0;
        const char* p = s.c_str() + o + 1;
        while (*p && n < 4) { char* e; v[n++] = std::strtof(p, &e); if (e == p) break; p = e; while (*p == ',' || *p == '/') p++; if (*p == ')') break; }
        if (n >= 3) return { v[0] / 255.f, v[1] / 255.f, v[2] / 255.f, n == 4 ? v[3] : 1.f };
    }
    return fb;
}
static inline Col colOf(const Rgba& c) { return { float(c.r / 255), float(c.g / 255), float(c.b / 255), float(c.a) }; }
static Rgba rgbaOf(const Col& c) { return { std::round(c.r * 255), std::round(c.g * 255), std::round(c.b * 255), c.a }; }

enum Kind : int { kBar = 0, kVu = 1, kEdge = 2 };
enum Face : int { kHyper = 0, kNixie = 1, kDot = 2, kSeg = 3 };
enum Field : int { kReading = 0, kRate = 1, kNr = 2 };

struct MeterStyle {
    int kind = kBar;
    Col track = parseColour("rgba(105,98,82,0.30)"), peakLine = parseColour("rgba(255,245,200,0.92)"),
        sqlLine = parseColour("rgba(255,50,50,1)"), sqlHalo = parseColour("rgba(255,255,255,0.90)");
    Col zones[5] = { parseColour("#bb1100"), parseColour("#ff4400"), parseColour("#ffaa00"), parseColour("#00dd44"), parseColour("#ff1a00") };
    double padX = 7, padTop = 6, ledH = 13, gap = 4;
    bool steady = false, reduceMotion = false;
    double capHz = 0;
};
struct ReadoutStyle {
    int field = kReading, face = kHyper;
    double fontSize = 11, lineH = 13;
    Col color = parseColour("#b0b8c8"), sqlColor = parseColour("#ff4040"), glow = {}, sqlGlow = {}, ghost = {};
    bool hasGlow = false, hasSqlGlow = false;
    int unit = kUSnr;
    bool noBar = false;
    std::string staticText, fallbackText;
    bool statusDefault = false;
    Col tagText = parseColour("#ffb833"), tagBorder = parseColour("rgba(255,184,51,0.55)"), tagBg = parseColour("rgba(255,184,51,0.16)");
    double opacity = 1;
};
struct ReadoutFrame { std::string text; bool sql = false, ovl = false; double breathe = 1; };

struct Prim {
    float quad[4], rect[4], col[4], col2[4], p[4], q[4], v01[4], v23[4], v4n[4];
    uint32_t k[4];
};
struct Stop { float c[4]; float pos[4]; };

// ── The shader (VibeGpuMeterCore.mm kVgmShaders, line for line) ──────────────────────────────────────────────────────
static const char* kVS = R"(#version 300 es
layout(location = 0) in vec4 aQuad;
layout(location = 1) in vec4 aRect;
layout(location = 2) in vec4 aCol;
layout(location = 3) in vec4 aCol2;
layout(location = 4) in vec4 aP;
layout(location = 5) in vec4 aQ;
layout(location = 6) in vec4 aV01;
layout(location = 7) in vec4 aV23;
layout(location = 8) in vec4 aV4n;
layout(location = 9) in uvec4 aK;
uniform vec2 uSize;
uniform float uYSign;
out vec2 vPt;
flat out vec4 vRect, vCol, vCol2, vP, vQ, vV01, vV23, vV4n;
flat out uvec4 vK;
void main() {
  vec2 c = vec2((gl_VertexID & 1) != 0 ? aQuad.z : aQuad.x, (gl_VertexID & 2) != 0 ? aQuad.w : aQuad.y);
  gl_Position = vec4(c.x / uSize.x * 2.0 - 1.0, uYSign * (1.0 - c.y / uSize.y * 2.0), 0.0, 1.0);
  vPt = c; vRect = aRect; vCol = aCol; vCol2 = aCol2; vP = aP; vQ = aQ; vV01 = aV01; vV23 = aV23; vV4n = aV4n; vK = aK;
})";
static const char* kFS = R"(#version 300 es
precision highp float;
precision highp int;
uniform float uScale;
uniform sampler2D sprite;
uniform sampler2D atlas;
uniform highp sampler2D stops;
in vec2 vPt;
flat in vec4 vRect, vCol, vCol2, vP, vQ, vV01, vV23, vV4n;
flat in uvec4 vK;
out vec4 fragColor;
float sdRoundBox(vec2 p, vec2 b, float r) { vec2 q = abs(p) - b + r; return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r; }
float hardRR(vec2 pt, vec4 rc, float r, float scale) {
  vec2 c = (rc.xy + rc.zw) * 0.5, hb = max((rc.zw - rc.xy) * 0.5, 0.0);
  r = clamp(r, 0.0, min(hb.x, hb.y));
  float d = sdRoundBox(pt - c, hb, r);
  return clamp(0.5 - d * scale, 0.0, 1.0);
}
float gaussian(float x, float s) { return exp(-(x * x) / (2.0 * s * s)) / (2.50662827 * s); }
vec2 erf2(vec2 x) { vec2 s = sign(x), a = abs(x); x = 1.0 + (0.278393 + (0.230389 + 0.078108 * (a * a)) * a) * a; x *= x; return s - s / (x * x); }
float rbsX(float x, float y, float sigma, float corner, vec2 hs) {
  float delta = min(hs.y - corner - abs(y), 0.0);
  float curved = hs.x - corner + sqrt(max(0.0, corner * corner - delta * delta));
  vec2 integral = 0.5 + 0.5 * erf2((x + vec2(-curved, curved)) * (0.70710678 / sigma));
  return integral.y - integral.x;
}
float blurRR(vec2 pt, vec4 rc, float r, float sigma) {
  vec2 c = (rc.xy + rc.zw) * 0.5, hs = max((rc.zw - rc.xy) * 0.5, 0.0);
  r = clamp(r, 0.0, min(hs.x, hs.y));
  vec2 p = pt - c;
  float low = p.y - hs.y, high = p.y + hs.y;
  float start = clamp(-3.0 * sigma, low, high), end = clamp(3.0 * sigma, low, high);
  float st = (end - start) / 12.0, y = start + st * 0.5, v = 0.0;
  for (int i = 0; i < 12; i++) { v += rbsX(p.x, p.y - y, sigma, r, hs) * gaussian(y, sigma) * st; y += st; }
  return v;
}
float covRR(vec2 pt, vec4 rc, float r, float sigma, float scale) { return sigma > 0.001 ? blurRR(pt, rc, r, sigma) : hardRR(pt, rc, r, scale); }
vec4 stopC(int i) { return texelFetch(stops, ivec2(2 * i, 0), 0); }
float stopP(int i) { return texelFetch(stops, ivec2(2 * i + 1, 0), 0).x; }
vec4 grad(int s0, int n, float t) {
  if (n == 0) return vec4(0.0);
  if (t <= stopP(s0)) return stopC(s0);
  for (int i = 1; i < 16; i++) {
    if (i >= n) break;
    float pa = stopP(s0 + i - 1), pb = stopP(s0 + i);
    if (t <= pb) { float k = pb > pa ? (t - pa) / (pb - pa) : 1.0; return mix(stopC(s0 + i - 1), stopC(s0 + i), k); }
  }
  return stopC(s0 + n - 1);
}
float polyCov(vec2 p, float scale) {
  vec2 v[5];
  v[0] = vV01.xy; v[1] = vV01.zw; v[2] = vV23.xy; v[3] = vV23.zw; v[4] = vV4n.xy;
  int n = int(vV4n.z); float orient = vV4n.w; float d = -1e9;
  for (int i = 0; i < 5; i++) {
    if (i >= n) break;
    vec2 a = v[i], b = v[(i + 1) % n];
    vec2 e = normalize(b - a);
    vec2 nrm = vec2(e.y, -e.x) * orient;
    d = max(d, dot(p - a, nrm));
  }
  return clamp(0.5 - d * scale, 0.0, 1.0);
}
float barCov(float y, float pitch, float bar, float px) {
  float m = mod(y, pitch);
  float lo = m - px * 0.5, hi = m + px * 0.5;
  float c = max(0.0, min(hi, bar) - max(lo, 0.0)) + max(0.0, min(hi, pitch + bar) - max(lo, pitch));
  return clamp(c / px, 0.0, 1.0);
}
void main() {
  vec2 pt = vPt;
  vec4 c = vCol;
  float cov = 1.0;
  uint kind = vK.x;
  if (kind == 0u) {
    cov = covRR(pt, vRect, vP.x, vP.y, uScale);
  } else if (kind == 1u) {
    float hw = vP.z * 0.5;
    vec4 o = vRect + vec4(-hw, -hw, hw, hw), i = vRect + vec4(hw, hw, -hw, -hw);
    float co = covRR(pt, o, vP.x + hw, vP.y, uScale);
    float ci = (i.z > i.x && i.w > i.y) ? covRR(pt, i, max(0.0, vP.x - hw), vP.y, uScale) : 0.0;
    cov = max(0.0, co - ci);
    if (vQ.z > vQ.x) cov *= hardRR(pt, vQ, vV01.x, uScale);
  } else if (kind == 2u) {
    vec2 a = vQ.xy, ab = vQ.zw - vQ.xy;
    float t = clamp(dot(pt - a, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);
    c = grad(int(vK.y), int(vK.z), t);
    cov = hardRR(pt, vRect, vP.x, uScale);
  } else if (kind == 3u) {
    vec2 d = pt - vQ.xy; d.y *= vQ.z / vQ.w;
    c = grad(int(vK.y), int(vK.z), clamp(length(d) / vQ.z, 0.0, 1.0));
    cov = hardRR(pt, vRect, vP.x, uScale);
  } else if (kind == 4u) {
    vec2 uv = mix(vQ.xy, vQ.zw, (pt - vRect.xy) / (vRect.zw - vRect.xy));
    if (vK.w == 0u) { fragColor = texture(sprite, uv) * vP.w; return; }
    vec4 s = texture(atlas, uv);
    cov = vK.w == 1u ? s.r : s.g;
  } else if (kind == 5u) {
    cov = polyCov(pt, uScale);
    if (vP.z > 0.0) c = mix(vCol, vCol2, clamp((pt.y - vP.x) / (vP.y - vP.x), 0.0, 1.0));
  } else if (kind == 6u) {
    vec2 uv = mix(vQ.xy, vQ.zw, (pt - vRect.xy) / (vRect.zw - vRect.xy));
    float m = texture(atlas, uv).r;
    vec2 f = pt - vV01.xy;
    vec2 b = vec2(0.5 * f.x + 0.86602540 * f.y, -0.86602540 * f.x + 0.5 * f.y);
    float px = 1.0 / uScale;
    float ca = barCov(b.y, vP.x, vP.y, px) * m, cb = barCov(b.x, vP.x, vP.y, px) * m;
    float aa = vCol.a * ca, ab = vCol2.a * cb;
    vec3 rgb = vCol2.rgb * ab + vCol.rgb * aa * (1.0 - ab);
    float al = ab + aa * (1.0 - ab);
    fragColor = vec4(rgb * vP.w, al * vP.w);
    return;
  }
  float a = c.a * cov * vP.w;
  fragColor = vec4(c.rgb * a, a);
})";

static GLuint compileSh(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char log[4096]; glGetShaderInfoLog(s, sizeof log, nullptr, log); VMLOG("shader compile failed: %s", log); glDeleteShader(s); return 0; }
    return s;
}

// ── Text over JNI (VibeGpuText.kt) — valid during a tick (the render thread's env) ─────────────────────────────────────
thread_local JNIEnv* tEnv = nullptr;
static jclass gTextCls = nullptr;
static jmethodID gMidGlyph = nullptr, gMidMetrics = nullptr, gMidLayout = nullptr, gMidLegend = nullptr, gMidWidth = nullptr;
static jclass gViewCls = nullptr;

static bool textReady() { return tEnv && gTextCls && gMidGlyph && gMidMetrics && gMidLayout; }
static jstring jstr(const char* s) { return tEnv->NewStringUTF(s ? s : ""); }
/** A raster from Kotlin: [W, H, ox, oy] int32 LE + W·H coverage bytes. */
static bool takeRaster(jbyteArray arr, std::vector<uint8_t>& cov, int& W, int& H, double& ox, double& oy) {
    if (!arr) return false;
    const jsize n = tEnv->GetArrayLength(arr);
    if (n < 16) { tEnv->DeleteLocalRef(arr); return false; }
    std::vector<uint8_t> b((size_t)n);
    tEnv->GetByteArrayRegion(arr, 0, n, reinterpret_cast<jbyte*>(b.data()));
    tEnv->DeleteLocalRef(arr);
    int32_t hd[4]; std::memcpy(hd, b.data(), 16);
    W = hd[0]; H = hd[1]; ox = hd[2]; oy = hd[3];
    if (W <= 0 || H <= 0 || (size_t)n < 16 + (size_t)W * H) return false;
    cov.assign(b.begin() + 16, b.begin() + 16 + (size_t)W * H);
    return true;
}
static bool rasterChar(const char* font, double sizePx, const std::string& ch, int pad, bool tabular,
                       std::vector<uint8_t>& cov, int& W, int& H, double& ox, double& oy) {
    if (!textReady()) return false;
    jstring f = jstr(font), t = jstr(ch.c_str());
    auto arr = (jbyteArray)tEnv->CallStaticObjectMethod(gTextCls, gMidGlyph, f, (jfloat)sizePx, t, (jint)pad, (jboolean)tabular);
    tEnv->DeleteLocalRef(f); tEnv->DeleteLocalRef(t);
    if (tEnv->ExceptionCheck()) { tEnv->ExceptionClear(); return false; }
    return takeRaster(arr, cov, W, H, ox, oy);
}
static void fontMetrics(const char* font, double sizePx, double& asc, double& desc) {
    asc = sizePx * 0.8; desc = sizePx * 0.2;
    if (!textReady()) return;
    jstring f = jstr(font);
    auto arr = (jfloatArray)tEnv->CallStaticObjectMethod(gTextCls, gMidMetrics, f, (jfloat)sizePx);
    tEnv->DeleteLocalRef(f);
    if (tEnv->ExceptionCheck()) { tEnv->ExceptionClear(); return; }
    if (!arr) return;
    float m[2] = {};
    if (tEnv->GetArrayLength(arr) >= 2) { tEnv->GetFloatArrayRegion(arr, 0, 2, m); asc = m[0]; desc = m[1]; }
    tEnv->DeleteLocalRef(arr);
}
/** UTF-8 → one std::string per code point (the BMP; the readings are short Latin text). */
static std::vector<std::string> codepoints(const char* s) {
    std::vector<std::string> out;
    for (const unsigned char* p = (const unsigned char*)s; *p;) {
        int n = *p < 0x80 ? 1 : (*p >> 5) == 6 ? 2 : (*p >> 4) == 14 ? 3 : (*p >> 3) == 30 ? 4 : 1;
        std::string c; for (int i = 0; i < n && p[i]; i++) c.push_back((char)p[i]);
        p += c.size(); out.push_back(c);
    }
    return out;
}
/** Each character's pen x (px) and the line's width (px) — Paint's own advances (kerning within Paint's shaping). */
static bool layoutLine(const char* font, double sizePx, const char* s, double spacingPx, bool tabular, std::vector<float>& xs, double& width) {
    xs.clear(); width = 0;
    if (!textReady()) return false;
    jstring f = jstr(font), t = jstr(s);
    auto arr = (jfloatArray)tEnv->CallStaticObjectMethod(gTextCls, gMidLayout, f, (jfloat)sizePx, t, (jfloat)spacingPx, (jboolean)tabular);
    tEnv->DeleteLocalRef(f); tEnv->DeleteLocalRef(t);
    if (tEnv->ExceptionCheck()) { tEnv->ExceptionClear(); return false; }
    if (!arr) return false;
    const jsize n = tEnv->GetArrayLength(arr);
    std::vector<float> v((size_t)n);
    if (n) tEnv->GetFloatArrayRegion(arr, 0, n, v.data());
    tEnv->DeleteLocalRef(arr);
    if (n < 1) return false;
    width = v.back(); v.pop_back(); xs = v;
    return true;
}

// ── The renderer ───────────────────────────────────────────────────────────────────────────────────────────────────
class MeterRenderer {
public:
    bool init() {
        if (prog_) return true;
        if (failed_) return false;
        GLuint v = compileSh(GL_VERTEX_SHADER, kVS), f = compileSh(GL_FRAGMENT_SHADER, kFS);
        if (!v || !f) { failed_ = true; return false; }
        prog_ = glCreateProgram();
        glAttachShader(prog_, v); glAttachShader(prog_, f); glLinkProgram(prog_);
        glDeleteShader(v); glDeleteShader(f);
        GLint ok = 0; glGetProgramiv(prog_, GL_LINK_STATUS, &ok);
        if (!ok) { char log[2048]; glGetProgramInfoLog(prog_, sizeof log, nullptr, log); VMLOG("link failed: %s", log); glDeleteProgram(prog_); prog_ = 0; failed_ = true; return false; }
        lSize_ = glGetUniformLocation(prog_, "uSize"); lY_ = glGetUniformLocation(prog_, "uYSign"); lScale_ = glGetUniformLocation(prog_, "uScale");
        glUseProgram(prog_);
        glUniform1i(glGetUniformLocation(prog_, "sprite"), 0);
        glUniform1i(glGetUniformLocation(prog_, "atlas"), 1);
        glUniform1i(glGetUniformLocation(prog_, "stops"), 2);
        glGenVertexArrays(1, &vao_); glGenBuffers(1, &vbo_);
        glBindVertexArray(vao_); glBindBuffer(GL_ARRAY_BUFFER, vbo_);
        for (int i = 0; i < 9; i++) {
            glEnableVertexAttribArray(i);
            glVertexAttribPointer(i, 4, GL_FLOAT, GL_FALSE, sizeof(Prim), (const void*)(size_t)(i * 16));
            glVertexAttribDivisor(i, 1);
        }
        glEnableVertexAttribArray(9);
        glVertexAttribIPointer(9, 4, GL_UNSIGNED_INT, sizeof(Prim), (const void*)(size_t)(9 * 16));
        glVertexAttribDivisor(9, 1);
        glBindVertexArray(0);
        auto tex = [](GLuint& t, GLenum fmt, int w, int h, GLint filter) {
            glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t);
            glTexStorage2D(GL_TEXTURE_2D, 1, fmt, w, h);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        };
        tex(atlas_, GL_RG8, ATLAS, ATLAS, GL_LINEAR);
        { std::vector<uint8_t> z((size_t)ATLAS * ATLAS * 2, 0); glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
          glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, ATLAS, ATLAS, GL_RG, GL_UNSIGNED_BYTE, z.data()); }
        tex(sprites_, GL_RGBA8, 4, 4, GL_LINEAR);
        glGenTextures(1, &stopsTex_);
        glGenFramebuffers(1, &fbo_);
        return true;
    }

    void begin(double w, double h, double scale) { w_ = w; h_ = h; scale_ = scale; prims_.clear(); stops_.clear(); }

    // ── primitives (VibeGpuMeterCore.mm) ──
    Prim& push(uint32_t kind) {
        prims_.emplace_back();
        Prim& p = prims_.back();
        std::memset(&p, 0, sizeof p);
        p.k[0] = kind; p.p[3] = 1;
        return p;
    }
    static void quadFor(Prim& p, double pad) {
        p.quad[0] = float(p.rect[0] - pad); p.quad[1] = float(p.rect[1] - pad);
        p.quad[2] = float(p.rect[2] + pad); p.quad[3] = float(p.rect[3] + pad);
    }
    static void setCol(float* d, Col c) { d[0] = c.r; d[1] = c.g; d[2] = c.b; d[3] = c.a; }
    static void setRect(float* d, double x, double y, double w, double h) { d[0] = float(x); d[1] = float(y); d[2] = float(x + w); d[3] = float(y + h); }
    void rrect(double x, double y, double w, double h, double r, double sigma, Col c, double opacity = 1) {
        if (c.a <= 0 || opacity <= 0 || w <= 0 || h <= 0) return;
        Prim& p = push(0);
        setRect(p.rect, x, y, w, h); setCol(p.col, c);
        p.p[0] = float(r); p.p[1] = float(sigma); p.p[3] = float(opacity);
        quadFor(p, sigma > 0 ? 3 * sigma + 1 : 1);
    }
    void stroke(double x, double y, double w, double h, double r, double sigma, double width, Col c,
                const double* clip = nullptr, double clipR = 0, double opacity = 1) {
        if (c.a <= 0 || opacity <= 0) return;
        Prim& p = push(1);
        setRect(p.rect, x, y, w, h); setCol(p.col, c);
        p.p[0] = float(r); p.p[1] = float(sigma); p.p[2] = float(width); p.p[3] = float(opacity);
        quadFor(p, width / 2 + (sigma > 0 ? 3 * sigma + 1 : 1));
        if (clip) {
            setRect(p.q, clip[0], clip[1], clip[2], clip[3]); p.v01[0] = float(clipR);
            p.quad[0] = std::max(p.quad[0], p.q[0] - 1); p.quad[1] = std::max(p.quad[1], p.q[1] - 1);
            p.quad[2] = std::min(p.quad[2], p.q[2] + 1); p.quad[3] = std::min(p.quad[3], p.q[3] + 1);
        }
    }
    void linear(double x, double y, double w, double h, double r, double x0, double y0, double x1, double y1,
                const Col* cols, const double* pos, int n, double opacity = 1) {
        if (opacity <= 0 || w <= 0 || h <= 0 || n <= 0) return;
        Prim& p = push(2);
        setRect(p.rect, x, y, w, h);
        p.q[0] = float(x0); p.q[1] = float(y0); p.q[2] = float(x1); p.q[3] = float(y1);
        p.p[0] = float(r); p.p[3] = float(opacity);
        p.k[1] = (uint32_t)stops_.size(); p.k[2] = (uint32_t)n;
        for (int i = 0; i < n; i++) { Stop s{}; setCol(s.c, cols[i]); s.pos[0] = float(pos[i]); stops_.push_back(s); }
        quadFor(p, 1);
    }
    void radial(double x, double y, double w, double h, double r, double cx, double cy, double rx, double ry,
                const Col* cols, const double* pos, int n, double opacity = 1) {
        Prim& p = push(3);
        setRect(p.rect, x, y, w, h);
        p.q[0] = float(cx); p.q[1] = float(cy); p.q[2] = float(rx); p.q[3] = float(ry);
        p.p[0] = float(r); p.p[3] = float(opacity);
        p.k[1] = (uint32_t)stops_.size(); p.k[2] = (uint32_t)n;
        for (int i = 0; i < n; i++) { Stop s{}; setCol(s.c, cols[i]); s.pos[0] = float(pos[i]); stops_.push_back(s); }
        quadFor(p, 1);
    }
    void poly(const double* xy, int n, Col c, double opacity = 1, const Col* c2 = nullptr, double gy0 = 0, double gy1 = 0) {
        if (n < 3 || n > 5 || opacity <= 0) return;
        Prim& p = push(5);
        setCol(p.col, c);
        float* v[5] = { &p.v01[0], &p.v01[2], &p.v23[0], &p.v23[2], &p.v4n[0] };
        double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9, area = 0;
        for (int i = 0; i < n; i++) {
            v[i][0] = float(xy[2 * i]); v[i][1] = float(xy[2 * i + 1]);
            x0 = std::min(x0, xy[2 * i]); x1 = std::max(x1, xy[2 * i]); y0 = std::min(y0, xy[2 * i + 1]); y1 = std::max(y1, xy[2 * i + 1]);
            const int j = (i + 1) % n;
            area += xy[2 * i] * xy[2 * j + 1] - xy[2 * j] * xy[2 * i + 1];
        }
        p.v4n[2] = float(n); p.v4n[3] = area > 0 ? 1.f : -1.f;
        setRect(p.rect, x0, y0, x1 - x0, y1 - y0);
        p.p[3] = float(opacity);
        if (c2) { setCol(p.col2, *c2); p.p[0] = float(gy0); p.p[1] = float(gy1); p.p[2] = 1; }
        quadFor(p, 1);
    }

    /** Draw what was pushed into the bound framebuffer (viewport set by the caller). ySign −1 = into a texture. */
    void flush(float ySign = 1) {
        if (prims_.empty() || !prog_) { prims_.clear(); stops_.clear(); return; }
        glUseProgram(prog_);
        glUniform2f(lSize_, float(w_), float(h_)); glUniform1f(lY_, ySign); glUniform1f(lScale_, float(scale_));
        if (stops_.empty()) stops_.push_back(Stop{});
        // the stops: two RGBA32F texels each (colour, position)
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, stopsTex_);
        const int sw = (int)stops_.size() * 2;
        if (sw > stopsW_) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, sw, 1, 0, GL_RGBA, GL_FLOAT, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            stopsW_ = sw;
        }
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, sw, 1, GL_RGBA, GL_FLOAT, stops_.data());
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, sprites_);
        glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, atlas_);
        glActiveTexture(GL_TEXTURE0);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glBindVertexArray(vao_);
        glBindBuffer(GL_ARRAY_BUFFER, vbo_);
        glBufferData(GL_ARRAY_BUFFER, prims_.size() * sizeof(Prim), prims_.data(), GL_STREAM_DRAW);
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, (GLsizei)prims_.size());
        glBindVertexArray(0);
        glDisable(GL_BLEND);
        prims_.clear(); stops_.clear();
    }

    // ── 1. the bar ──
    void drawBar(double width, double height, const vibespec::MeterState& s, const MeterStyle& st) {
        if (width < 4) return;
        const double signal = s.on ? s.level : 0, peak = s.on ? s.peak : 0, sql = s.on ? s.sql : -1;
        const bool sqlOn = sql >= 0;
        const bool closed = sqlOn && (s.gate >= 0 ? s.gate == 1 : signal < sql);
        rrect(0, 0, width, height, 0, 0, st.track);
        const double fillW = width * std::min(1.0, std::max(0.0, signal));
        if (signal > 0.001 && fillW > 1) {
            Rgba z[5]; for (int i = 0; i < 5; i++) z[i] = rgbaOf(st.zones[i]);
            const BarStops bs = s.adcOvl ? sigBarAdcOvlStops(z) : appBarStops(s.barMap, z, s.ovlEdge);
            Col cols[MAX_STOPS]; double pos[MAX_STOPS];
            for (int i = 0; i < bs.n; i++) { cols[i] = colOf(bs.c[i]); cols[i].a = 1; pos[i] = bs.p[i]; }
            linear(0, 0, fillW, height, 0, 0, 0, width, 0, cols, pos, bs.n, closed ? 0.55 : 1);
        }
        if (peakTickOn(peak, width)) rrect(peakTickX(peak, width), 0, 2, height, 0, 0, st.peakLine);
        if (sqlOn) {
            const double halo = width * std::min(1.0, std::max(0.0, sql)) - 2;
            rrect(halo, 0, 4, height, 0, 0, st.sqlHalo);
            rrect(halo + 1, 0, 2, height, 0, 0, st.sqlLine);
        }
    }

    // ── 2. the LED strip ──
    struct LedSpec { const char *hot, *hi, *base, *dark, *offCentre, *offEdge, *glow, *glowRgb; };
    static Col rgbA(const char* rgb, double a) { char b[64]; std::snprintf(b, sizeof b, "rgba(%s,%.3f)", rgb, a); return parseColour(b); }

    /** The nine LED looks rendered ONCE per size into a sprite texture (an FBO) — VibeGpuMeterCore prepareVu. The caller
     *  re-binds its own surface afterwards. */
    void prepareVu(double w, double h, double scale) {
        static const LedSpec kLed[3] = {
            { "#e9ffe9", "#7dff9c", "#22d24e", "#0c7a26", "#1d3a23", "#0b170e", "rgba(47,224,90,0.70)", "47,224,90" },
            { "#fff3dc", "#ffc36b", "#ff8a12", "#a34a05", "#3d2811", "#170f06", "rgba(255,148,22,0.70)", "255,148,22" },
            { "#fff0ee", "#ff8a80", "#f2231a", "#8d0c07", "#3e1613", "#180807", "rgba(255,45,34,0.75)", "255,45,34" },
        };
        if (!(w > 1) || !(h > 0)) return;
        if (std::fabs(w - sprW_) < 0.005 && std::fabs(h - sprH_) < 0.005 && scale == sprScale_) return;
        const double SW = w + 2 * LED_PAD, SH = h + 2 * LED_PAD;
        const int pw = (int)std::ceil(SW * scale), ph = (int)std::ceil(SH * scale);
        glDeleteTextures(1, &sprites_);
        glGenTextures(1, &sprites_); glBindTexture(GL_TEXTURE_2D, sprites_);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, pw * 3, ph * 3);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        sprW_ = w; sprH_ = h; sprScale_ = scale;
        const double cw = double(pw) / scale, chh = double(ph) / scale;
        const double sw0 = w_, sh0 = h_, ss0 = scale_;
        std::vector<Prim> keepP; keepP.swap(prims_); std::vector<Stop> keepS; keepS.swap(stops_);
        begin(cw * 3, chh * 3, scale);
        const double MATTE_POS[4] = { 0, 0.30, 0.55, 1 };
        const Col MATTE_LIT[4] = { parseColour("rgba(255,255,255,0.20)"), parseColour("rgba(255,255,255,0.07)"), parseColour("rgba(255,255,255,0)"), parseColour("rgba(0,0,0,0.10)") };
        const Col MATTE_UNLIT[4] = { parseColour("rgba(255,255,255,0.09)"), parseColour("rgba(255,255,255,0.03)"), parseColour("rgba(255,255,255,0)"), parseColour("rgba(0,0,0,0.10)") };
        for (int col = 0; col < 3; col++) for (int look = 0; look < 3; look++) {
            const LedSpec& L = kLed[col];
            const double ox = look * cw, oy = col * chh;
            const double x = ox + LED_PAD, y = oy + LED_PAD, R = LED_RADIUS;
            const size_t first = prims_.size();
            auto rr = [&](double dx, double sigma, Col c) { rrect(x - dx, y - dx, w + 2 * dx, h + 2 * dx, R + dx, sigma, c); };
            const double clip[4] = { x, y, w, h };
            auto inset = [&](double blur, double dy, const char* c) {
                stroke(x, y + dy, w, h, R, blur / 2, std::max(1.0, blur), parseColour(c), clip, R);
            };
            if (look == 0) { rr(0, 7, rgbA(L.glowRgb, 0.30)); rr(0, 3.5, parseColour(L.glow)); }
            else if (look == 1) rr(0, 2, rgbA(L.glowRgb, 0.22));
            rr(1, 0, parseColour("rgba(0,0,0,0.9)"));
            if (look == 2) {
                const Col cs[2] = { parseColour(L.offCentre), parseColour(L.offEdge) }; const double ps[2] = { 0, 1 };
                radial(x, y, w, h, R, x + 0.5 * w, y + 0.5 * h, 0.60 * w, 0.65 * h, cs, ps, 2);
                linear(x, y, w, h, R, 0, y, 0, y + h, MATTE_UNLIT, MATTE_POS, 4);
                inset(2, 0, "rgba(0,0,0,0.6)");
                inset(1, 1, "rgba(0,0,0,0.5)");
            } else {
                const Col cs[4] = { parseColour(L.hot), parseColour(L.hi), parseColour(L.base), parseColour(L.dark) };
                const double ps[4] = { 0, 0.24, 0.60, 1 };
                radial(x, y, w, h, R, x + 0.5 * w, y + 0.54 * h, 0.78 * w, 0.60 * h, cs, ps, 4);
                linear(x, y, w, h, R, 0, y, 0, y + h, MATTE_LIT, MATTE_POS, 4);
                inset(2.5, 0, "rgba(0,0,0,0.45)");
                if (look == 0) inset(1, -1, "rgba(0,0,0,0.35)");
                if (look == 1) rr(0, 0, parseColour("rgba(0,0,0,0.55)"));
            }
            for (size_t i = first; i < prims_.size(); i++) {
                Prim& p = prims_[i];
                p.quad[0] = std::max(p.quad[0], float(ox)); p.quad[1] = std::max(p.quad[1], float(oy));
                p.quad[2] = std::min(p.quad[2], float(ox + cw)); p.quad[3] = std::min(p.quad[3], float(oy + chh));
            }
        }
        glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sprites_, 0);
        glViewport(0, 0, pw * 3, ph * 3);
        glClearColor(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT);
        // ★ the sprite texture is read with row 0 = the TOP (uv y down): drawn upside-down into it (ySign −1)
        //   — and with the sprite sampler unbound from this target (it IS the target)
        const GLuint spr = sprites_; sprites_ = 0;
        flush(-1);
        sprites_ = spr;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        begin(sw0, sh0, ss0);
        prims_.swap(keepP); stops_.swap(keepS);
    }

    void drawVu(double width, const VuModel& m, const MeterStyle& st) {
        const double ledW = width > 0 ? (width - 2 * st.padX - (VU_SEGMENTS - 1) * st.gap) / VU_SEGMENTS : 0;
        if (!(ledW > 1) || std::fabs(sprW_ - ledW) >= 0.005 || std::fabs(sprH_ - st.ledH) >= 0.005) return;
        const double SW = ledW + 2 * LED_PAD, SH = st.ledH + 2 * LED_PAD;
        const double pw = std::ceil(SW * sprScale_) / sprScale_, ph = std::ceil(SH * sprScale_) / sprScale_;
        const double TW = pw * 3, TH = ph * 3;
        auto blit = [&](int colour, int look, double x, double y, double opacity) {
            if (opacity <= 0) return;
            Prim& p = push(4);
            setRect(p.rect, x, y, SW, SH);
            p.q[0] = float(look * pw / TW); p.q[1] = float(colour * ph / TH);
            p.q[2] = float((look * pw + SW) / TW); p.q[3] = float((colour * ph + SH) / TH);
            p.p[3] = float(opacity); p.k[3] = 0;
            std::memcpy(p.quad, p.rect, sizeof p.quad);
        };
        for (int i = 0; i < VU_SEGMENTS; i++) {
            const int c = ledColourOf(i);
            const double x = st.padX + i * (ledW + st.gap) - LED_PAD, y = st.padTop - LED_PAD;
            const double b = m.bright[i];
            blit(c, 2, x, y, 1);
            blit(c, 0, x, y, m.muting ? 0 : b);
            blit(c, 1, x, y, m.muting ? b : 0);
        }
        if (m.ring >= 0) {
            const double rx = st.padX + std::max(0, m.ring) * (ledW + st.gap) - 2.75;
            stroke(rx, st.padTop - 2.75, ledW + 5.5, st.ledH + 5.5, LED_RADIUS + 2.75, 0, 1.5,
                   parseColour(m.muting ? "#ff3a2e" : "#3dff72"));
        }
    }

    // ── 3. the edgewise meter's moving layer ──
    void drawEdge(double w, double H, const EdgeModel& m) {
        if (!(w > 0)) return;
        auto pointed = [&](double tx, double x, double y, double pw, double ph, double tip, Col c, const Col* c2, double g0, double g1) {
            const double v[10] = { tx + x + pw / 2, y, tx + x + pw, y + tip * ph, tx + x + pw, y + ph, tx + x, y + ph, tx + x, y + tip * ph };
            poly(v, 5, c, 1, c2, g0, g1);
        };
        auto tri = [&](double tx, double ax, double ay, double bx, double by, double cx, double cy, Col c) {
            const double v[6] = { tx + ax, ay, tx + bx, by, tx + cx, cy };
            poly(v, 3, c);
        };
        if (m.sqlPos >= 0) {
            const double tx = needleX(std::max(0.0, m.sqlPos), w);
            rrect(tx + 1.3, 0, 2, H - 3, 0, 0.6, parseColour("rgba(0,0,0,0.22)"));
            const Col red = parseColour("#d0140a");
            const double hand[8] = { tx - 0.7, 0, tx + 0.7, 0, tx + 0.7, H - 3, tx - 0.7, H - 3 };
            poly(hand, 4, red);
            tri(tx, -4.5, 0, 4.5, 0, 0, 6, red);
        }
        pointed(needleX(m.peak.pos, w), -1.0, 3, 2.0, H - 3, 0.06, parseColour("#2a64c0"), nullptr, 0, 0);
        {
            const double tx = needleX(m.needle.value, w);
            rrect(tx + 1.6, 2, 3, H - 4, 0, 0.7, parseColour("rgba(0,0,0,0.30)"));
            const Col top = parseColour("#2a1d12"), bot = parseColour("#0d0906");
            pointed(tx, -1.3, 1, 2.6, H - 6, 0.05, top, &bot, 1, H - 5);
            tri(tx, -5.5, H, 5.5, H, 0, H - 7, parseColour("#120c07"));
        }
        {
            const Col cs[6] = { parseColour("rgba(0,0,0,0.62)"), parseColour("rgba(0,0,0,0.10)"), parseColour("rgba(0,0,0,0)"),
                                parseColour("rgba(0,0,0,0)"), parseColour("rgba(0,0,0,0.18)"), parseColour("rgba(0,0,0,0.70)") };
            const double ps[6] = { 0, 0.22, 0.45, 0.62, 0.80, 1 };
            linear(0, 0, w, H, 0, 0, 0, 0, H, cs, ps, 6);
            rrect(0, 3, w, 1, 0, 0, parseColour("rgba(255,255,255,0.28)"));
            const Col fs[2] = { parseColour("rgba(0,0,0,0.45)"), parseColour("rgba(0,0,0,0)") }; const double fp[2] = { 0, 1 };
            linear(0, 0, 16, H, 0, 0, 0, 16, 0, fs, fp, 2);
            linear(w - 16, 0, 16, H, 0, w, 0, w - 16, 0, fs, fp, 2);
        }
        if (m.dim.value > 0) rrect(0, 0, w, H, 0, 0, { 0, 0, 0, 1 }, m.dim.value);
    }

    // ── 4. glyphs ──
    struct Glyph { float u0, v0, u1, v1, ox, oy, w, h; bool ok; };
    static void blurInto(const std::vector<uint8_t>& src, std::vector<uint8_t>& dst, int W, int H, double sigmaPx) {
        dst.assign(src.size(), 0);
        if (sigmaPx <= 0.05) return;
        const int r = (int)std::ceil(3 * sigmaPx);
        std::vector<float> k(2 * r + 1); float sum = 0;
        for (int i = -r; i <= r; i++) { k[i + r] = std::exp(-(i * i) / (2 * sigmaPx * sigmaPx)); sum += k[i + r]; }
        for (float& v : k) v /= sum;
        std::vector<float> tmp((size_t)W * H);
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            float a = 0; for (int i = -r; i <= r; i++) { const int xx = x + i; if (xx >= 0 && xx < W) a += k[i + r] * src[(size_t)y * W + xx]; }
            tmp[(size_t)y * W + x] = a;
        }
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            float a = 0; for (int i = -r; i <= r; i++) { const int yy = y + i; if (yy >= 0 && yy < H) a += k[i + r] * tmp[(size_t)yy * W + x]; }
            dst[(size_t)y * W + x] = (uint8_t)std::min(255.f, a + 0.5f);
        }
    }
    const Glyph& glyph(const std::string& key, const std::function<bool(std::vector<uint8_t>&, int&, int&, double&, double&)>& raster, double sigmaPx) {
        auto it = glyphs_.find(key);
        if (it != glyphs_.end()) return it->second;
        Glyph g{}; std::vector<uint8_t> cov; int W = 0, H = 0; double ox = 0, oy = 0;
        if (raster(cov, W, H, ox, oy) && W > 0 && H > 0) {
            if (shelfX_ + W + 1 > ATLAS) { shelfX_ = 0; shelfY_ += shelfH_ + 1; shelfH_ = 0; }
            if (shelfY_ + H + 1 > ATLAS) { glyphs_.clear(); shelfX_ = shelfY_ = shelfH_ = 0; }
            if (W + 1 <= ATLAS && H + 1 <= ATLAS) {
                std::vector<uint8_t> glow; blurInto(cov, glow, W, H, sigmaPx);
                std::vector<uint8_t> rg((size_t)W * H * 2);
                for (size_t i = 0; i < (size_t)W * H; i++) { rg[2 * i] = cov[i]; rg[2 * i + 1] = glow[i]; }
                glBindTexture(GL_TEXTURE_2D, atlas_);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                glTexSubImage2D(GL_TEXTURE_2D, 0, shelfX_, shelfY_, W, H, GL_RG, GL_UNSIGNED_BYTE, rg.data());
                g = { float(shelfX_) / ATLAS, float(shelfY_) / ATLAS, float(shelfX_ + W) / ATLAS, float(shelfY_ + H) / ATLAS,
                      float(ox), float(oy), float(W / scale_), float(H / scale_), true };
                shelfX_ += W + 1; shelfH_ = std::max(shelfH_, H);
            }
        }
        return glyphs_.emplace(key, g).first->second;
    }
    const Glyph& fontGlyph(const char* file, double size, const std::string& ch, double sigmaPt, bool tabular = false) {
        char key[200]; std::snprintf(key, sizeof key, "f|%s|%.3f|%s|%.2f|%.2f|%d", file, size, ch.c_str(), scale_, sigmaPt, (int)tabular);
        const double sc = scale_;
        return glyph(key, [&](std::vector<uint8_t>& cov, int& W, int& H, double& ox, double& oy) {
            const int pad = (int)std::ceil(3 * sigmaPt * sc) + 2;
            if (!rasterChar(file, size * sc, ch, pad, tabular, cov, W, H, ox, oy)) return false;
            ox /= sc; oy /= sc;
            return true;
        }, sigmaPt * sc);
    }
    /** Dots: square cells, rasterised here (the coverage of each pixel by axis-aligned squares). */
    const Glyph& dotGlyphEntry(const char* rows, double pitch, double sigmaPt) {
        char key[200]; std::snprintf(key, sizeof key, "d|%s|%.4f|%.2f|%.2f", rows, pitch, scale_, sigmaPt);
        const double sc = scale_;
        return glyph(key, [&](std::vector<uint8_t>& cov, int& W, int& H, double& ox, double& oy) {
            int cols = 0, nrow = 0; { int c = 0; for (const char* p = rows; ; p++) { if (*p == ' ' || !*p) { cols = std::max(cols, c); c = 0; nrow++; if (!*p) break; } else c++; } }
            const int pad = (int)std::ceil(3 * sigmaPt * sc) + 2;
            const double x1 = cols * pitch * sc, y1 = nrow * pitch * sc;
            W = (int)std::ceil(x1) + 2 * pad; H = (int)std::ceil(y1) + 2 * pad;
            if (W <= 0 || H <= 0 || W > 1000 || H > 1000) return false;
            std::vector<float> acc((size_t)W * H, 0);
            const double d = DOT_SIZE * pitch * sc, inset = ((1 - DOT_SIZE) / 2) * pitch * sc;
            int x = 0, y = 0;
            for (const char* p = rows; *p; p++) {
                if (*p == ' ') { y++; x = 0; continue; }
                if (*p == '#') {
                    const double rx0 = pad + x * pitch * sc + inset, ry0 = pad + y * pitch * sc + inset, rx1 = rx0 + d, ry1 = ry0 + d;
                    for (int py = std::max(0, (int)std::floor(ry0)); py < std::min(H, (int)std::ceil(ry1)); py++) {
                        const double cy = std::min(ry1, py + 1.0) - std::max(ry0, (double)py);
                        for (int px = std::max(0, (int)std::floor(rx0)); px < std::min(W, (int)std::ceil(rx1)); px++) {
                            const double cx = std::min(rx1, px + 1.0) - std::max(rx0, (double)px);
                            acc[(size_t)py * W + px] += float(std::max(0.0, cx) * std::max(0.0, cy));
                        }
                    }
                }
                x++;
            }
            cov.resize(acc.size());
            for (size_t i = 0; i < acc.size(); i++) cov[i] = (uint8_t)std::min(255.f, acc[i] * 255.f + 0.5f);
            ox = -pad / sc; oy = -pad / sc;
            return true;
        }, sigmaPt * sc);
    }
    const Glyph& legendEntry(const char* letters, double k, double sigmaPt) {
        char key[200]; std::snprintf(key, sizeof key, "l|%s|%.4f|%.2f|%.2f", letters, k, scale_, sigmaPt);
        const double sc = scale_;
        return glyph(key, [&](std::vector<uint8_t>& cov, int& W, int& H, double& ox, double& oy) {
            if (!textReady() || !gMidLegend) return false;
            const int n = (int)std::strlen(letters);
            const double wU = n * LEGEND_CELL_W + std::max(0, n - 1) * LEGEND_GAP;
            const int pad = (int)std::ceil(3 * sigmaPt * sc) + 3;
            std::vector<float> cmds;   // op (0 M, 1 L, 2 Q), x1, y1, x2, y2
            for (int i = 0; i < n; i++) {
                LegendCmd cmd[16]; const int m = legendLetter(letters[i], i * (LEGEND_CELL_W + LEGEND_GAP), cmd);
                for (int j = 0; j < m; j++) {
                    const LegendCmd& c = cmd[j];
                    cmds.insert(cmds.end(), { float(c.op == 'M' ? 0 : c.op == 'L' ? 1 : 2), float(c.x1), float(c.y1), float(c.x2), float(c.y2) });
                }
            }
            W = (int)std::ceil(wU * k * sc) + 2 * pad; H = (int)std::ceil(LEGEND_CELL_H * k * sc) + 2 * pad;
            if (W <= 0 || H <= 0 || W > 1000 || H > 1000) return false;
            jfloatArray jc = tEnv->NewFloatArray((jsize)cmds.size());
            tEnv->SetFloatArrayRegion(jc, 0, (jsize)cmds.size(), cmds.data());
            auto arr = (jbyteArray)tEnv->CallStaticObjectMethod(gTextCls, gMidLegend, jc, (jfloat)(k * sc), (jfloat)LEGEND_STROKE, (jint)W, (jint)H, (jint)pad);
            tEnv->DeleteLocalRef(jc);
            if (tEnv->ExceptionCheck()) { tEnv->ExceptionClear(); return false; }
            double ox0, oy0;
            if (!takeRaster(arr, cov, W, H, ox0, oy0)) return false;
            ox = -pad / sc; oy = -pad / sc;
            return true;
        }, sigmaPt * sc);
    }
    void drawGlyph(const Glyph& g, double x, double y, Col c, int mode, double opacity) {
        if (!g.ok || c.a <= 0 || opacity <= 0) return;
        Prim& p = push(4);
        const double X = std::round((x + g.ox) * scale_) / scale_, Y = std::round((y + g.oy) * scale_) / scale_;
        setRect(p.rect, X, Y, g.w, g.h);
        std::memcpy(p.quad, p.rect, sizeof p.quad);
        p.q[0] = g.u0; p.q[1] = g.v0; p.q[2] = g.u1; p.q[3] = g.v1;
        setCol(p.col, c); p.p[3] = float(opacity); p.k[3] = (uint32_t)mode;
    }
    void mesh(const std::vector<float>& r, double ox, double oy, double opacity) {
        for (size_t i = 0; i + 8 <= r.size(); i += 8) {
            Prim& p = push(6);
            setRect(p.rect, r[i], r[i + 1], r[i + 6], r[i + 7]);
            std::memcpy(p.quad, p.rect, sizeof p.quad);
            p.q[0] = r[i + 2]; p.q[1] = r[i + 3]; p.q[2] = r[i + 4]; p.q[3] = r[i + 5];
            p.v01[0] = float(ox); p.v01[1] = float(oy);
            setCol(p.col, parseColour("rgba(0,0,0,0.38)")); setCol(p.col2, parseColour("rgba(0,0,0,0.22)"));
            p.p[0] = 1.6f; p.p[1] = 0.25f; p.p[3] = float(opacity);
        }
    }
    double drawSegCells(double x0, double top, double fs, const Cell* ghost, const Cell* lit, int n,
                        Col color, Col glow, bool hasGlow, Col ghostCol, double opacity, std::vector<float>* meshRects) {
        static const char* SEG = "DSEG14Classic-BoldItalic";
        const double baseline = top + fs;
        for (int i = 0; i < n; i++) for (const char* c = ghost[i].s; *c; c++) {
            const double x = x0 + segCellX(i, fs);
            const Glyph& g = fontGlyph(SEG, fs, std::string(1, *c), 0);
            drawGlyph(g, x, baseline, ghostCol, 1, opacity);
            if (meshRects && g.ok) {
                const double X = std::round((x + g.ox) * scale_) / scale_, Y = std::round((baseline + g.oy) * scale_) / scale_;
                meshRects->insert(meshRects->end(), { float(X), float(Y), g.u0, g.v0, g.u1, g.v1, g.w, g.h });
            }
        }
        for (int i = 0; i < n; i++) for (const char* c = lit[i].s; *c; c++) {
            const double x = x0 + segCellX(i, fs);
            const std::string ch(1, *c);
            if (hasGlow) drawGlyph(fontGlyph(SEG, fs, ch, 1.5), x, baseline, glow, 2, opacity);
            drawGlyph(fontGlyph(SEG, fs, ch, hasGlow ? 1.5 : 0), x, baseline, color, 1, opacity);
        }
        return segCellsWidth(n, fs);
    }
    double drawDotCells(double x0, double top, double pitch, const char* cells, const int* cols, int n, Col color,
                        Col glow, bool hasGlow, Col ghostCol, double opacity, const char* ghostRows = nullptr) {
        static const char* ALL = "##### ##### ##### ##### ##### ##### #####";
        for (int i = 0; i < n; i++) drawGlyph(dotGlyphEntry(ghostRows ? ghostRows : ALL, pitch, 0), x0 + cols[i] * pitch, top, ghostCol, 1, opacity);
        for (int i = 0; i < n; i++) {
            if (!cells[i]) continue;
            const char* rows = dotGlyph((unsigned char)cells[i]);
            if (!rows) continue;
            const double x = x0 + cols[i] * pitch;
            if (hasGlow) drawGlyph(dotGlyphEntry(rows, pitch, 1), x, top, glow, 2, opacity);
            drawGlyph(dotGlyphEntry(rows, pitch, hasGlow ? 1 : 0), x, top, color, 1, opacity);
        }
        return n > 0 ? (cols[n - 1] + DOT_COLS) * pitch : 0;
    }
    /** One line of text laid out by Paint, drawn from the atlas. align: 0 centre on cx, −1 left from cx, 1 right to cx. */
    double drawLine(const char* file, double size, double cx, double baseline, const char* s, Col c, bool glow, Col gc,
                    double sigmaPt, double kern, double opacity, int align, bool tabular = false, bool measureOnly = false) {
        if (!s || !*s) return 0;
        const double sc = scale_;
        std::vector<float> xs; double wPx = 0;
        if (!layoutLine(file, size * sc, s, kern * sc, tabular, xs, wPx)) return 0;
        const double width = wPx / sc;
        if (!measureOnly) {
            const double x0 = align == 0 ? cx - width / 2 : align < 0 ? cx : cx - width;
            const auto cps = codepoints(s);
            for (size_t i = 0; i < cps.size() && i < xs.size(); i++) {
                if (cps[i] == " ") continue;
                const double x = x0 + xs[i] / sc;
                if (glow) drawGlyph(fontGlyph(file, size, cps[i], sigmaPt, tabular), x, baseline, gc, 2, opacity);
                drawGlyph(fontGlyph(file, size, cps[i], glow ? sigmaPt : 0, tabular), x, baseline, c, 1, opacity);
            }
        }
        return width;
    }
    double baselineIn(const char* file, double size, double top, double lineH) {
        double asc, desc; fontMetrics(file, size * scale_, asc, desc);
        asc /= scale_; desc /= scale_;
        return top + (lineH - (asc + desc)) / 2 + asc;
    }

    double drawReadout(double w, double h, const ReadoutFrame& fr, const ReadoutStyle& st) {
        const double op = st.opacity;
        const bool word = fr.sql || fr.ovl;
        const Col col = word ? st.sqlColor : st.color;
        const double bo = fr.sql ? fr.breathe : 1;
        if (st.field == kReading) {
            if (st.face == kSeg) {
                const SegGeom g = segReadingGeometry(st.fontSize);
                const double x0 = std::round((w - g.width) / 2 * scale_) / scale_, top = (h - g.fs) / 2;
                Cell ghost[SEG_READ_CELLS], lit[SEG_READ_CELLS];
                for (int i = 0; i < SEG_READ_CELLS; i++) ghost[i].set(segReadGhost(i));
                SegReading rd = segReadingCells(fr.text.c_str(), st.unit);
                for (int i = 0; i < SEG_READ_CELLS; i++) lit[i].set(fr.ovl ? segReadOver(i) : fr.sql ? segReadSql(i) : rd.cells[i].s);
                const Col glowC = word ? st.sqlGlow : st.glow; const bool hasGlow = word ? st.hasSqlGlow : st.hasGlow;
                std::vector<float> meshR;
                drawSegCells(x0, top, g.fs, ghost, lit, SEG_READ_CELLS, col, glowC, hasGlow, st.ghost, op * bo, &meshR);
                const double k = g.lh / LEGEND_CELL_H, ly = top + g.fs - g.lh;
                struct { const char* t; double x; bool on; } L[3] = { { "dB", g.dBx, !word && rd.dB }, { "F", g.Fx, !word && rd.F }, { "S", g.Sx, !word && rd.S } };
                for (auto& l : L) {
                    const Glyph& gg = legendEntry(l.t, k, 0);
                    drawGlyph(gg, x0 + l.x, ly, st.ghost, 1, op * bo);
                    if (gg.ok) {
                        const double X = std::round((x0 + l.x + gg.ox) * scale_) / scale_, Y = std::round((ly + gg.oy) * scale_) / scale_;
                        meshR.insert(meshR.end(), { float(X), float(Y), gg.u0, gg.v0, gg.u1, gg.v1, gg.w, gg.h });
                    }
                }
                for (auto& l : L) if (l.on) {
                    if (hasGlow) drawGlyph(legendEntry(l.t, k, 1), x0 + l.x, ly, glowC, 2, op * bo);
                    drawGlyph(legendEntry(l.t, k, hasGlow ? 1 : 0), x0 + l.x, ly, col, 1, op * bo);
                }
                mesh(meshR, x0, top, op * bo);
                return g.width;
            }
            if (st.face == kDot) {
                const double pitch = dotPitch(st.fontSize);
                const double fw = DOT_READ_COLS * pitch, x0 = std::round((w - fw) / 2 * scale_) / scale_, top = (h - DOT_ROWS * pitch) / 2;
                DotReading rd = dotReadingCells(fr.text.c_str(), st.unit);
                char cells[DOT_READ_CELLS]; int cols[DOT_READ_CELLS];
                for (int i = 0; i < DOT_READ_CELLS; i++) {
                    cols[i] = i * DOT_ADV;
                    cells[i] = fr.ovl ? dotReadOver(i)[0] : fr.sql ? dotReadSql(i)[0] : rd.cells[i];
                }
                drawDotCells(x0, top, pitch, cells, cols, DOT_READ_CELLS, col, word ? st.sqlGlow : st.glow,
                             word ? st.hasSqlGlow : st.hasGlow, st.ghost, op * bo);
                return fw;
            }
            const char* file = st.face == kNixie ? "NixieOne-Regular" : "AtkinsonHyperlegible-Bold";
            const char* s = fr.ovl ? "OVER" : fr.sql ? "SQL" : fr.text.c_str();
            const double bl = baselineIn(file, st.fontSize, (h - st.lineH) / 2, st.lineH);
            return drawLine(file, st.fontSize, w / 2, bl, s, col, word && st.hasSqlGlow, st.sqlGlow, 2, 0, op * bo, 0);
        }
        if (st.field == kRate || st.field == kNr) {
            const bool nr = st.field == kNr;
            if (fr.text.empty()) return 0;
            if (st.face == kSeg) {
                const double fs = statusSegFs(st.fontSize);
                char t[24]; if (nr) nrGlassTag(fr.text.c_str(), t); else std::snprintf(t, sizeof t, "%s", fr.text.c_str());
                StatusRunCells rc = statusSegRun(t);
                const double pad = nr ? std::min(2.5, fs * 0.25) + 0.5 : 0;
                const double top = (h - fs) / 2, x0 = pad;
                std::vector<float> meshR;
                const double rw = drawSegCells(x0, top, fs, rc.ghost, rc.cells, rc.n, st.color, st.glow, st.hasGlow, st.ghost, op, &meshR);
                if (nr && rc.n > 0) {
                    const double fp = std::min(2.5, fs * 0.25), sw = std::max(0.6, fs * 0.07);
                    const double fx = x0 - fp, fw = segCellX(rc.n - 1, fs) + SEG14_ADV * fs + 2 * fp;
                    if (st.hasGlow) stroke(fx, top - fp, fw, fs + 2 * fp, 0, 1.5, sw, st.glow, nullptr, 0, op);
                    stroke(fx, top - fp, fw, fs + 2 * fp, 0, 0, sw, st.color, nullptr, 0, op);
                }
                mesh(meshR, x0, top, op);
                return rw + 2 * pad;
            }
            if (st.face == kDot) {
                const double pitch = statusDotPitch(st.fontSize);
                char t[24];
                if (nr) { char g[6]; nrGlassTag(fr.text.c_str(), g); std::snprintf(t, sizeof t, "[%s]", g); }
                else std::snprintf(t, sizeof t, "%s", fr.text.c_str());
                StatusRunCells rc = statusDotRun(t);
                char cells[STATUS_MAX_CELLS]; int cols[STATUS_MAX_CELLS];
                for (int i = 0; i < rc.n; i++) { cells[i] = rc.cells[i].s[0]; cols[i] = i * DOT_ADV; }
                const double top = (h - DOT_ROWS * pitch) / 2;
                return drawDotCells(0, top, pitch, cells, cols, rc.n, st.color, st.glow, st.hasGlow, st.ghost, op);
            }
            if (nr) {
                const char* file = st.face == kNixie ? "NixieOne-Regular" : st.statusDefault ? "AtkinsonHyperlegible-Bold" : "AtkinsonHyperlegible-Regular";
                const double tw = drawLine(file, 11, 0, 0, fr.text.c_str(), st.tagText, false, {}, 0, 1, 1, -1, false, true);
                const double bw = tw + 10 + 2, bh = 13 + 2 + 2, y0 = (h - bh) / 2;
                rrect(0, y0, bw, bh, 4, 0, st.tagBg, op);
                stroke(0.5, y0 + 0.5, bw - 1, bh - 1, 3.5, 0, 1, st.tagBorder, nullptr, 0, op);
                const double bl = baselineIn(file, 11, y0 + 2, 13);
                drawLine(file, 11, 6, bl, fr.text.c_str(), st.tagText, st.hasGlow, st.glow, 2, 1, op, -1);
                return bw;
            }
            if (st.statusDefault) {
                const double bl = baselineIn("", 9, (h - 11) / 2, 11);
                return drawLine("", 9, 0, bl, fr.text.c_str(), st.color, false, {}, 0, 0, op, -1, true);
            }
            const char* file = st.face == kNixie ? "NixieOne-Regular" : "AtkinsonHyperlegible-Regular";
            const double lh = std::ceil(st.fontSize * 1.2);
            const double bl = baselineIn(file, st.fontSize, (h - lh) / 2, lh);
            return drawLine(file, st.fontSize, 0, bl, fr.text.c_str(), st.color, st.hasGlow, st.glow, 2, 0.4, op, -1);
        }
        return 0;
    }

private:
    static constexpr int ATLAS = 1024;
    GLuint prog_ = 0, vao_ = 0, vbo_ = 0, atlas_ = 0, sprites_ = 0, stopsTex_ = 0, fbo_ = 0;
    GLint lSize_ = -1, lY_ = -1, lScale_ = -1;
    int stopsW_ = 0;
    bool failed_ = false;
    double sprW_ = 0, sprH_ = 0, sprScale_ = 0;
    std::vector<Prim> prims_;
    std::vector<Stop> stops_;
    double w_ = 0, h_ = 0, scale_ = 2;
    std::unordered_map<std::string, Glyph> glyphs_;
    int shelfX_ = 0, shelfY_ = 0, shelfH_ = 0;
};

static MeterRenderer& renderer() { static MeterRenderer r; return r; }

// ── The views (VGMView) ────────────────────────────────────────────────────────────────────────────────────────────
struct MView {
    bool readout = false;
    std::mutex mx;
    // the props, as JS gives them (strings: CSS colours, names); resolved on the render thread when they change
    std::map<std::string, std::string> s;
    std::map<std::string, double> d;
    std::vector<std::string> zones;
    bool styleDirty = true;
    // render-thread state
    MeterStyle ms; ReadoutStyle rs;
    VuModel vu; EdgeModel edge; ReadingModel reading;
    bool dirty = true, everRate = false, paused = false;
    ReadoutFrame frame;
    double lastWidth = -1;
    ANativeWindow* win = nullptr;
    EGLSurface surf = EGL_NO_SURFACE;
    int wPx = 0, hPx = 0; double scale = 1;

    std::string str(const char* k) { auto it = s.find(k); return it == s.end() ? std::string() : it->second; }
    double num(const char* k, double fb) { auto it = d.find(k); return it == d.end() ? fb : it->second; }
    static Col colourProp(const std::string& v, Col fb, bool* has = nullptr) {
        if (has) *has = false;
        if (v.empty()) return fb;
        if (has) *has = true;
        return parseColour(v.c_str(), fb);
    }
    static int parseFace(const std::string& v) { return v == "nixie" ? kNixie : v == "dot" ? kDot : v == "seg" ? kSeg : kHyper; }
    static int parseUnit(const std::string& v) { return v == "smeter" ? kUSmeter : v == "dbfs" ? kUDbfs : v == "dbf" ? kUDbf : kUSnr; }

    void resolveStyle() {
        std::lock_guard<std::mutex> lk(mx);
        if (!styleDirty) return;
        styleDirty = false;
        MeterStyle m;
        const std::string kind = str("kind");
        m.kind = kind == "vu" ? kVu : kind == "edge" ? kEdge : kBar;
        m.track = colourProp(str("meterTrack"), m.track); m.peakLine = colourProp(str("peakLine"), m.peakLine);
        m.sqlLine = colourProp(str("sqlLine"), m.sqlLine); m.sqlHalo = colourProp(str("sqlHalo"), m.sqlHalo);
        for (size_t i = 0; i < 5 && i < zones.size(); i++) m.zones[i] = colourProp(zones[i], m.zones[i]);
        m.padX = num("padX", 7); m.padTop = num("padTop", 6); m.ledH = num("ledH", 13); m.gap = num("gap", 4);
        m.steady = num("steadyLeds", 0) != 0; m.reduceMotion = num("reduceMotion", 0) != 0; m.capHz = num("capHz", 0);
        if (m.kind != ms.kind) { vu.reset(); edge.reset(); }
        ms = m;
        vu.setSteady(m.steady);
        ReadoutStyle r;
        const std::string field = str("field");
        r.field = field == "rate" ? kRate : field == "nr" ? kNr : kReading;
        r.face = parseFace(str("face")); r.fontSize = num("fontSize", 11); r.lineH = num("lineHeight", 13);
        r.color = colourProp(str("color"), r.color); r.sqlColor = colourProp(str("sqlColor"), r.sqlColor);
        bool has = false;
        r.glow = colourProp(str("glow"), {}, &has); r.hasGlow = has && r.glow.a > 0;
        r.sqlGlow = colourProp(str("sqlGlow"), {}, &has); r.hasSqlGlow = has && r.sqlGlow.a > 0;
        r.ghost = colourProp(str("ghostColor"), {});
        r.unit = parseUnit(str("unit")); r.noBar = num("noBar", 0) != 0; r.statusDefault = num("statusDefault", 0) != 0;
        r.staticText = str("staticText"); r.fallbackText = str("fallbackText");
        r.tagText = colourProp(str("tagText"), r.tagText); r.tagBorder = colourProp(str("tagBorder"), r.tagBorder); r.tagBg = colourProp(str("tagBg"), r.tagBg);
        rs = r;
        paused = num("paused", 0) != 0;
        dirty = true;
    }
    double capHz() { std::lock_guard<std::mutex> lk(mx); return num("capHz", 0); }

    /** VGMView step: true while something ANIMATES; sets dirty when the picture changed. */
    bool step(const vibespec::MeterState& st, bool fresh, double ts, double gap, double nowMs) {
        const bool wasDirty = styleDirty;
        resolveStyle();
        if (paused) return false;
        bool animating = false;
        if (!readout) {
            switch (ms.kind) {
                case kBar: if (fresh) dirty = true; break;
                case kVu:
                    if (fresh && vu.take(st.sLevel, st.sRaw, st.sSql, st.gate, st.atMs)) dirty = true;
                    if (vu.frame(gap, ms.capHz)) dirty = true;
                    animating = !vu.asleep;
                    break;
                case kEdge:
                    if (fresh && edge.take(st.sLevel, st.sRaw, st.sSql, st.gate, st.atMs, ts, ms.reduceMotion)) dirty = true;
                    if (edge.frame(ts, ms.capHz)) dirty = true;
                    animating = !edge.settled();
                    break;
            }
            return animating;
        }
        ReadoutFrame f = frame;
        if (rs.field == kReading) {
            const bool closed = sqlClosedOf(st.on ? st.sql : -1, st.gate, st.on ? st.level : 0) && rs.staticText.empty();
            f.ovl = rs.noBar && rs.staticText.empty() && st.on && st.adcOvl;
            f.sql = closed && !f.ovl;
            const char* live = !rs.staticText.empty() ? rs.staticText.c_str()
                             : (st.on && (st.active || rs.fallbackText.empty())) ? st.reading : rs.fallbackText.c_str();
            if (fresh || wasDirty) reading.offer(live, nowMs);
            reading.tick(nowMs);
            f.text = reading.shown;
            reading.setSql(f.sql, nowMs);
            f.breathe = reading.breathe(nowMs);
            if (f.sql) animating = true;
        } else if (rs.field == kRate) {
            const long kb = (long)std::floor(st.kbps + 0.5), fp = (long)std::floor(st.fps + 0.5);
            if (st.kbps > 0 || st.fps > 0) everRate = true;
            char b[48];
            if (!everRate) b[0] = 0;
            else if (rs.statusDefault) std::snprintf(b, sizeof b, "%ldk/s \xC2\xB7 %ldfps", kb, fp);
            else std::snprintf(b, sizeof b, "%ldk/s %ldfps", kb, fp);
            f.text = b;
        } else {
            f.text = st.on ? st.nrBadge : "";
        }
        if (f.text != frame.text || f.sql != frame.sql || f.ovl != frame.ovl || f.breathe != frame.breathe) dirty = true;
        frame = f;
        return animating;
    }
};

static std::mutex gViewsMx;
static std::map<int, std::shared_ptr<MView>> gViews;
static vibespec::MeterState gState;
static uint32_t gSeq = 0; static bool gHaveState = false;
static double gLastTs = 0, gLastFreshAt = 0;
static int gIdle = 0;

static std::shared_ptr<MView> viewById(int id) {
    std::lock_guard<std::mutex> lk(gViewsMx);
    auto it = gViews.find(id);
    return it == gViews.end() ? nullptr : it->second;
}
static void dropSurface(MView& v) {
    if (v.surf != EGL_NO_SURFACE) { vgl::makeAny(); eglDestroySurface(vgl::display(), v.surf); v.surf = EGL_NO_SURFACE; }
    if (v.win) { ANativeWindow_release(v.win); v.win = nullptr; }
}

static void drawView(int id, MView& v, JNIEnv* env) {
    v.dirty = false;
    if (v.surf == EGL_NO_SURFACE || v.wPx < 1 || v.hPx < 1) return;
    const double w = v.wPx / v.scale, h = v.hPx / v.scale, sc = v.scale;
    MeterRenderer& r = renderer();
    if (!vgl::makeCurrent(v.surf)) { v.dirty = true; return; }
    if (!r.init()) return;
    if (!v.readout && v.ms.kind == kVu) {
        const double ledW = (w - 2 * v.ms.padX - (VU_SEGMENTS - 1) * v.ms.gap) / VU_SEGMENTS;
        r.prepareVu(ledW, v.ms.ledH, sc);
        vgl::makeCurrent(v.surf);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, v.wPx, v.hPx);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    r.begin(w, h, sc);
    double contentW = -1;
    if (v.readout) contentW = r.drawReadout(w, h, v.frame, v.rs);
    else {
        vibespec::MeterState s; vibespec::meterBoard().read(s);
        switch (v.ms.kind) {
            case kBar: r.drawBar(w, h, s, v.ms); break;
            case kVu: r.drawVu(w, v.vu, v.ms); break;
            case kEdge: r.drawEdge(w, h, v.edge); break;
        }
    }
    r.flush();
    eglSwapBuffers(vgl::display(), v.surf);
    if (contentW >= 0 && std::fabs(contentW - v.lastWidth) > 0.25 && env && gViewCls && gMidWidth) {
        v.lastWidth = contentW;
        env->CallStaticVoidMethod(gViewCls, gMidWidth, (jint)id, (jdouble)contentW);
        if (env->ExceptionCheck()) env->ExceptionClear();
    }
}

}  // namespace vgm

using namespace vgm;

// ── JNI: com.vibesdr.app.VibeGpuMeterNative ────────────────────────────────────────────────────────────────────────
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeGpuMeterNative_nativeAdd(JNIEnv*, jclass, jint id, jboolean readout) {
    auto v = std::make_shared<MView>();
    v->readout = readout == JNI_TRUE;
    std::lock_guard<std::mutex> lk(gViewsMx);
    gViews[id] = v;
}
/** A string prop ("" = unset). UI thread. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeGpuMeterNative_nativeStr(JNIEnv* env, jclass, jint id, jstring key, jstring val) {
    auto v = viewById(id); if (!v || !key) return;
    const char* k = env->GetStringUTFChars(key, nullptr);
    const char* s = val ? env->GetStringUTFChars(val, nullptr) : nullptr;
    { std::lock_guard<std::mutex> lk(v->mx); v->s[k] = s ? s : ""; v->styleDirty = true; }
    env->ReleaseStringUTFChars(key, k);
    if (s) env->ReleaseStringUTFChars(val, s);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeGpuMeterNative_nativeNum(JNIEnv* env, jclass, jint id, jstring key, jdouble val) {
    auto v = viewById(id); if (!v || !key) return;
    const char* k = env->GetStringUTFChars(key, nullptr);
    { std::lock_guard<std::mutex> lk(v->mx); v->d[k] = val; v->styleDirty = true; }
    env->ReleaseStringUTFChars(key, k);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeGpuMeterNative_nativeZones(JNIEnv* env, jclass, jint id, jobjectArray zones) {
    auto v = viewById(id); if (!v) return;
    std::vector<std::string> z;
    const jsize n = zones ? env->GetArrayLength(zones) : 0;
    for (jsize i = 0; i < n; i++) {
        auto js = (jstring)env->GetObjectArrayElement(zones, i);
        if (!js) { z.emplace_back(); continue; }
        const char* c = env->GetStringUTFChars(js, nullptr);
        z.emplace_back(c ? c : "");
        env->ReleaseStringUTFChars(js, c);
        env->DeleteLocalRef(js);
    }
    std::lock_guard<std::mutex> lk(v->mx);
    v->zones.swap(z); v->styleDirty = true;
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeGpuMeterNative_nativeSurface(JNIEnv* env, jclass, jint id, jobject surface, jint w, jint h, jdouble scale) {
    ANativeWindow* win = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    auto v = viewById(id);
    if (!v || !vgl::ensure()) { if (win) ANativeWindow_release(win); return; }
    if (v->win != win || !win) dropSurface(*v);
    if (win && v->surf == EGL_NO_SURFACE) {
        v->win = win;
        v->surf = eglCreateWindowSurface(vgl::display(), vgl::config(), win, nullptr);
        if (v->surf == EGL_NO_SURFACE) VMLOG("window surface failed 0x%x", eglGetError());
        else {
            VMLOG("%s %d: surface %dx%d @%.2f", v->readout ? "readout" : "meter", (int)id, (int)w, (int)h, scale);
            if (vgl::makeCurrent(v->surf)) eglSwapInterval(vgl::display(), 0);
        }
    } else if (win && v->win == win) {
        ANativeWindow_release(win);
    }
    v->wPx = w; v->hPx = h; v->scale = scale > 0 ? scale : 1;
    v->dirty = true;
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeGpuMeterNative_nativeRemove(JNIEnv*, jclass, jint id) {
    std::shared_ptr<MView> v;
    { std::lock_guard<std::mutex> lk(gViewsMx); auto it = gViews.find(id); if (it == gViews.end()) return; v = it->second; gViews.erase(it); }
    dropSurface(*v);
}
/** One display frame for every meter view (render thread). 2 = moving, 1 = readings arriving, 0 = idle, −1 = no views. */
extern "C" JNIEXPORT jint JNICALL
Java_com_vibesdr_app_VibeGpuMeterNative_nativeTick(JNIEnv* env, jclass, jdouble ts) {
    std::vector<std::pair<int, std::shared_ptr<MView>>> views;
    { std::lock_guard<std::mutex> lk(gViewsMx); for (auto& kv : gViews) views.emplace_back(kv.first, kv.second); }
    if (views.empty()) return -1;
    if (!vgl::ensure()) return -1;
    if (!gTextCls) {
        jclass c = env->FindClass("com/vibesdr/app/VibeGpuText");
        if (c) {
            gTextCls = (jclass)env->NewGlobalRef(c); env->DeleteLocalRef(c);
            gMidGlyph = env->GetStaticMethodID(gTextCls, "glyph", "(Ljava/lang/String;FLjava/lang/String;IZ)[B");
            gMidMetrics = env->GetStaticMethodID(gTextCls, "metrics", "(Ljava/lang/String;F)[F");
            gMidLayout = env->GetStaticMethodID(gTextCls, "layout", "(Ljava/lang/String;FLjava/lang/String;FZ)[F");
            gMidLegend = env->GetStaticMethodID(gTextCls, "legend", "([FFFIII)[B");
        }
        if (env->ExceptionCheck()) { env->ExceptionClear(); gMidGlyph = gMidMetrics = gMidLayout = gMidLegend = nullptr; }
        jclass vc = env->FindClass("com/vibesdr/app/VibeGpuMeterNative");
        if (vc) {
            gViewCls = (jclass)env->NewGlobalRef(vc); env->DeleteLocalRef(vc);
            gMidWidth = env->GetStaticMethodID(gViewCls, "onContentWidth", "(ID)V");
        }
        if (env->ExceptionCheck()) { env->ExceptionClear(); gMidWidth = nullptr; }
    }
    tEnv = env;
    const double gap = gLastTs > 0 ? ts - gLastTs : 16;
    gLastTs = ts;
    const double nowMs = (double)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    vibespec::MeterState s;
    bool fresh = false;
    if (vibespec::meterBoard().read(s) && (!gHaveState || s.seq != gSeq)) { gState = s; gSeq = s.seq; gHaveState = true; fresh = true; gLastFreshAt = ts; }
    bool animating = false, drew = false;
    for (auto& kv : views) animating |= kv.second->step(gState, fresh, ts, gap, nowMs);
    for (auto& kv : views) if (kv.second->dirty) { drawView(kv.first, *kv.second, env); drew = true; }
    tEnv = nullptr;
    const bool arriving = ts - gLastFreshAt < 1000;
    gIdle = (animating || arriving || drew) ? 0 : gIdle + 1;
    return animating ? 2 : (arriving || gIdle <= 60) ? 1 : 0;
}
/** The smallest FRAME RATE cap any meter view carries (0 = none). */
extern "C" JNIEXPORT jdouble JNICALL
Java_com_vibesdr_app_VibeGpuMeterNative_nativeCapHz(JNIEnv*, jclass) {
    std::vector<std::shared_ptr<MView>> views;
    { std::lock_guard<std::mutex> lk(gViewsMx); for (auto& kv : gViews) views.push_back(kv.second); }
    double cap = 0;
    for (auto& v : views) { const double c = v->capHz(); if (c > 0) cap = cap > 0 ? std::min(cap, c) : c; }
    return cap;
}
