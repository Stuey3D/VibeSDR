// VibeGpuMeterCore.mm — the drawing core of the native GPU meters (VibeGpuMeterCore.h has the map of what is drawn).
// Shared, byte for byte, by the app (VibeGpuMeters.mm) and the macOS snapshot harness (scripts/gpu_meter_snap).
// ★ A format whose slots and arguments disagree does not build (12-20: one %@ too many read the screen scale as an object).
#pragma clang diagnostic error "-Wformat"
#import "VibeGpuMeterCore.h"
#import <CoreText/CoreText.h>
#import <CoreGraphics/CoreGraphics.h>
#include <simd/simd.h>
#include <algorithm>
#include <cmath>
#include <functional>

using namespace vibemeter;

namespace vgm {

// ── The shaders: ONE uber pipeline, an instanced quad per primitive ─────────────────────────────────────────────────
//   0 rrect        a rounded rect, hard (anti-aliased) or Gaussian-blurred — Skia's MaskFilter blur (σ in pt)
//   1 stroke       a rounded-rect stroke, hard or blurred (blur(outer) − blur(inner): convolution is linear), clipped to
//                  a hard rrect — LedVu's insetShade, the squelch ring
//   2 linear       a linear gradient over a rect (stops in their own buffer, unpremultiplied mix as Skia's)
//   3 radial       an elliptical radial gradient clipped to a rrect (LedVu's `radial`)
//   4 texture      mode 0: an RGBA premultiplied sprite × opacity; 1: glyph coverage; 2: the glyph's glow (blurred)
//   5 polygon      a convex polygon (≤ 5 vertices), solid or a vertical gradient — the needles' shapes
//   6 mesh         the VCR 60° wire mesh (vfdMesh.ts: 1.6 pt pitch, 0.25 pt bars, two families) over a glyph's coverage
static const char* kVgmShaders = R"MSL(
#include <metal_stdlib>
using namespace metal;
struct U { float2 size; float scale; float pad; };
struct Prim { float4 quad; float4 rect; float4 col; float4 col2; float4 p; float4 q; float4 v01; float4 v23; float4 v4n; uint4 k; };
struct Stop { float4 c; float4 pos; };
struct VO { float4 pos [[position]]; float2 pt; uint id [[flat]]; };

vertex VO vgm_v(uint vid [[vertex_id]], uint iid [[instance_id]], const device Prim* P [[buffer(0)]], constant U& u [[buffer(1)]]) {
  Prim pr = P[iid];
  float2 c = float2((vid & 1) ? pr.quad.z : pr.quad.x, (vid & 2) ? pr.quad.w : pr.quad.y);
  VO o; o.pos = float4(c.x / u.size.x * 2.0 - 1.0, 1.0 - c.y / u.size.y * 2.0, 0.0, 1.0); o.pt = c; o.id = iid; return o;
}
static float sdRoundBox(float2 p, float2 b, float r) { float2 q = abs(p) - b + r; return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r; }
static float hardRR(float2 pt, float4 rc, float r, float scale) {
  float2 c = (rc.xy + rc.zw) * 0.5, hb = max((rc.zw - rc.xy) * 0.5, 0.0);
  r = clamp(r, 0.0, min(hb.x, hb.y));
  float d = sdRoundBox(pt - c, hb, r);
  return clamp(0.5 - d * scale, 0.0, 1.0);
}
// Evan Wallace's closed-form blurred rounded rectangle (exact for r = 0, a close fit with corners).
static float gaussian(float x, float s) { return exp(-(x * x) / (2.0 * s * s)) / (2.50662827 * s); }
static float2 erf2(float2 x) { float2 s = sign(x), a = abs(x); x = 1.0 + (0.278393 + (0.230389 + 0.078108 * (a * a)) * a) * a; x *= x; return s - s / (x * x); }
static float rbsX(float x, float y, float sigma, float corner, float2 hs) {
  float delta = min(hs.y - corner - abs(y), 0.0);
  float curved = hs.x - corner + sqrt(max(0.0, corner * corner - delta * delta));
  float2 integral = 0.5 + 0.5 * erf2((x + float2(-curved, curved)) * (0.70710678 / sigma));
  return integral.y - integral.x;
}
static float blurRR(float2 pt, float4 rc, float r, float sigma) {
  float2 c = (rc.xy + rc.zw) * 0.5, hs = max((rc.zw - rc.xy) * 0.5, 0.0);
  r = clamp(r, 0.0, min(hs.x, hs.y));
  float2 p = pt - c;
  float low = p.y - hs.y, high = p.y + hs.y;
  float start = clamp(-3.0 * sigma, low, high), end = clamp(3.0 * sigma, low, high);
  float st = (end - start) / 12.0, y = start + st * 0.5, v = 0.0;
  for (int i = 0; i < 12; i++) { v += rbsX(p.x, p.y - y, sigma, r, hs) * gaussian(y, sigma) * st; y += st; }
  return v;
}
static float covRR(float2 pt, float4 rc, float r, float sigma, float scale) { return sigma > 0.001 ? blurRR(pt, rc, r, sigma) : hardRR(pt, rc, r, scale); }
static float4 grad(const device Stop* S, uint s0, uint n, float t) {
  if (n == 0) return float4(0.0);
  if (t <= S[s0].pos.x) return S[s0].c;
  for (uint i = 1; i < n; i++) {
    Stop a = S[s0 + i - 1], b = S[s0 + i];
    if (t <= b.pos.x) { float k = b.pos.x > a.pos.x ? (t - a.pos.x) / (b.pos.x - a.pos.x) : 1.0; return mix(a.c, b.c, k); }
  }
  return S[s0 + n - 1].c;
}
static float polyCov(float2 p, Prim pr, float scale) {
  float2 v[5] = { pr.v01.xy, pr.v01.zw, pr.v23.xy, pr.v23.zw, pr.v4n.xy };
  int n = int(pr.v4n.z); float orient = pr.v4n.w; float d = -1e9;
  for (int i = 0; i < 5; i++) {
    if (i >= n) break;
    float2 a = v[i], b = v[(i + 1) % n];
    float2 e = normalize(b - a);
    float2 nrm = float2(e.y, -e.x) * orient;
    d = max(d, dot(p - a, nrm));
  }
  return clamp(0.5 - d * scale, 0.0, 1.0);
}
static float barCov(float y, float pitch, float bar, float px) {
  float m = fmod(y, pitch); if (m < 0.0) m += pitch;
  float lo = m - px * 0.5, hi = m + px * 0.5;
  float c = max(0.0, min(hi, bar) - max(lo, 0.0)) + max(0.0, min(hi, pitch + bar) - max(lo, pitch));
  return clamp(c / px, 0.0, 1.0);
}
fragment half4 vgm_f(VO in [[stage_in]], const device Prim* P [[buffer(0)]], const device Stop* S [[buffer(1)]],
                     constant U& u [[buffer(2)]], texture2d<float> sprite [[texture(0)]], texture2d<float> atlas [[texture(1)]]) {
  constexpr sampler L(coord::normalized, filter::linear, address::clamp_to_edge);
  Prim pr = P[in.id];
  float2 pt = in.pt;
  float4 c = pr.col;
  float cov = 1.0;
  switch (pr.k.x) {
    case 0: cov = covRR(pt, pr.rect, pr.p.x, pr.p.y, u.scale); break;
    case 1: {
      float hw = pr.p.z * 0.5;
      float4 o = pr.rect + float4(-hw, -hw, hw, hw), i = pr.rect + float4(hw, hw, -hw, -hw);
      float co = covRR(pt, o, pr.p.x + hw, pr.p.y, u.scale);
      float ci = (i.z > i.x && i.w > i.y) ? covRR(pt, i, max(0.0, pr.p.x - hw), pr.p.y, u.scale) : 0.0;
      cov = max(0.0, co - ci);
      if (pr.q.z > pr.q.x) cov *= hardRR(pt, pr.q, pr.v01.x, u.scale);
    } break;
    case 2: {
      float2 a = pr.q.xy, ab = pr.q.zw - pr.q.xy;
      float t = clamp(dot(pt - a, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);
      c = grad(S, pr.k.y, pr.k.z, t);
      cov = hardRR(pt, pr.rect, pr.p.x, u.scale);
    } break;
    case 3: {
      float2 d = pt - pr.q.xy; d.y *= pr.q.z / pr.q.w;
      c = grad(S, pr.k.y, pr.k.z, clamp(length(d) / pr.q.z, 0.0, 1.0));
      cov = hardRR(pt, pr.rect, pr.p.x, u.scale);
    } break;
    case 4: {
      float2 uv = mix(pr.q.xy, pr.q.zw, (pt - pr.rect.xy) / (pr.rect.zw - pr.rect.xy));
      if (pr.k.w == 0) { float4 s = sprite.sample(L, uv); return half4(s * pr.p.w); }
      float4 s = atlas.sample(L, uv);
      cov = pr.k.w == 1 ? s.r : s.g;
    } break;
    case 5: {
      cov = polyCov(pt, pr, u.scale);
      if (pr.p.z > 0.0) c = mix(pr.col, pr.col2, clamp((pt.y - pr.p.x) / (pr.p.y - pr.p.x), 0.0, 1.0));
    } break;
    case 6: {
      float2 uv = mix(pr.q.xy, pr.q.zw, (pt - pr.rect.xy) / (pr.rect.zw - pr.rect.xy));
      float m = atlas.sample(L, uv).r;
      float2 f = pt - pr.v01.xy;
      // the bars are built axis-aligned and rotated +60° about the field's origin: un-rotate the point
      float2 b = float2(0.5 * f.x + 0.86602540 * f.y, -0.86602540 * f.x + 0.5 * f.y);
      float px = 1.0 / u.scale;
      float ca = barCov(b.y, pr.p.x, pr.p.y, px) * m, cb = barCov(b.x, pr.p.x, pr.p.y, px) * m;
      float aa = pr.col.a * ca, ab = pr.col2.a * cb;
      float3 rgb = pr.col2.rgb * ab + pr.col.rgb * aa * (1.0 - ab);
      float al = ab + aa * (1.0 - ab);
      return half4(half3(rgb * pr.p.w), half(al * pr.p.w));
    }
  }
  float a = c.a * cov * pr.p.w;
  return half4(half3(c.rgb * a), half(a));
}
)MSL";

// ── colours ─────────────────────────────────────────────────────────────────────────────────────────────────────────
Col parseColour(const char* css, Col fb) {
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
vibemeter::Rgba rgbaOf(const Col& c) { return { std::round(c.r * 255), std::round(c.g * 255), std::round(c.b * 255), c.a }; }

// ── fonts: the bundled .ttf files, loaded by file name (the harness: assets/fonts; the app: its bundle, else the face
//    expo-font registered under its PostScript name) ───────────────────────────────────────────────────────────────
static NSString* gFontDir;
void MeterRenderer::setFontDir(NSString* dir) { gFontDir = [dir copy]; }
static NSString* findInBundle(NSString* file) {
    NSString* p = [NSBundle.mainBundle pathForResource:file ofType:@"ttf"];
    if (p) return p;
    static NSMutableDictionary<NSString*, NSString*>* found;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        found = [NSMutableDictionary new];
        NSString* root = NSBundle.mainBundle.bundlePath;
        NSDirectoryEnumerator* en = [NSFileManager.defaultManager enumeratorAtPath:root];
        for (NSString* rel in en) if ([rel.pathExtension.lowercaseString isEqualToString:@"ttf"])
            found[rel.lastPathComponent.stringByDeletingPathExtension] = [root stringByAppendingPathComponent:rel];
    });
    return found[file];
}
static CTFontRef fontFor(const char* fileC, double sizePx) {
    static NSMutableDictionary<NSString*, id>* descs = [NSMutableDictionary new];
    static NSMutableDictionary<NSString*, id>* fonts = [NSMutableDictionary new];
    NSString* file = @(fileC);
    NSString* key = [NSString stringWithFormat:@"%@|%.3f", file, sizePx];
    id hit = fonts[key];
    if (hit) return (__bridge CTFontRef)hit;
    id d = descs[file];
    if (!d) {
        NSString* path = gFontDir ? [gFontDir stringByAppendingPathComponent:[file stringByAppendingString:@".ttf"]] : nil;
        if (!path || ![NSFileManager.defaultManager fileExistsAtPath:path]) path = findInBundle(file);
        if (path) {
            CFArrayRef arr = CTFontManagerCreateFontDescriptorsFromURL((__bridge CFURLRef)[NSURL fileURLWithPath:path]);
            if (arr && CFArrayGetCount(arr) > 0) d = (__bridge id)CFArrayGetValueAtIndex(arr, 0);
            if (arr) CFRelease(arr);
        }
        if (!d) d = CFBridgingRelease(CTFontDescriptorCreateWithNameAndSize((__bridge CFStringRef)file, 0));
        descs[file] = d;
    }
    CTFontRef f = CTFontCreateWithFontDescriptor((__bridge CTFontDescriptorRef)d, sizePx, nullptr);
    fonts[key] = CFBridgingRelease(f);
    return f;
}
static CTFontRef systemFont(double sizePx, bool tabular) {
    static NSMutableDictionary<NSString*, id>* fonts = [NSMutableDictionary new];
    NSString* key = [NSString stringWithFormat:@"sys|%.3f|%d", sizePx, tabular];
    id hit = fonts[key];
    if (hit) return (__bridge CTFontRef)hit;
    CTFontRef f = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, sizePx, nullptr);
    if (tabular) {
        NSDictionary* feat = @{ (__bridge id)kCTFontFeatureTypeIdentifierKey: @(kNumberSpacingType),
                                (__bridge id)kCTFontFeatureSelectorIdentifierKey: @(kMonospacedNumbersSelector) };
        CTFontDescriptorRef d = CTFontDescriptorCreateWithAttributes((__bridge CFDictionaryRef)@{ (__bridge id)kCTFontFeatureSettingsAttribute: @[feat] });
        CTFontRef t = CTFontCreateCopyWithAttributes(f, sizePx, nullptr, d);
        CFRelease(d); CFRelease(f); f = t;
    }
    fonts[key] = CFBridgingRelease(f);
    return f;
}

// ── the renderer ────────────────────────────────────────────────────────────────────────────────────────────────────
MeterRenderer& sharedRenderer(id<MTLDevice> device) {
    static MeterRenderer* r = new MeterRenderer(device ?: MTLCreateSystemDefaultDevice());
    return *r;
}

MeterRenderer::MeterRenderer(id<MTLDevice> device) : dev_(device) {
    NSError* err = nil;
    id<MTLLibrary> lib = [dev_ newLibraryWithSource:@(kVgmShaders) options:nil error:&err];
    if (!lib) { NSLog(@"[VibeGpuMeters] shader compile failed: %@", err); return; }
    MTLRenderPipelineDescriptor* d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = [lib newFunctionWithName:@"vgm_v"];
    d.fragmentFunction = [lib newFunctionWithName:@"vgm_f"];
    d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
    auto* c = d.colorAttachments[0];
    c.blendingEnabled = YES;
    c.sourceRGBBlendFactor = c.sourceAlphaBlendFactor = MTLBlendFactorOne;
    c.destinationRGBBlendFactor = c.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    pipe_ = [dev_ newRenderPipelineStateWithDescriptor:d error:&err];
    if (!pipe_) NSLog(@"[VibeGpuMeters] pipeline failed: %@", err);
    d.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;   // the LED sprite atlas
    spritePipe_ = [dev_ newRenderPipelineStateWithDescriptor:d error:&err];
    MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRG8Unorm width:ATLAS height:ATLAS mipmapped:NO];
    td.usage = MTLTextureUsageShaderRead;
    atlas_ = [dev_ newTextureWithDescriptor:td];
    MTLTextureDescriptor* sd = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:4 height:4 mipmapped:NO];
    sd.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
    sprites_ = [dev_ newTextureWithDescriptor:sd];
}

void MeterRenderer::begin(double w, double h, double scale) { w_ = w; h_ = h; scale_ = scale; prims_.clear(); stops_.clear(); }

Prim& MeterRenderer::push(uint32_t kind) {
    prims_.emplace_back();
    Prim& p = prims_.back();
    std::memset(&p, 0, sizeof p);
    p.k[0] = kind; p.p[3] = 1;
    return p;
}
void MeterRenderer::quadFor(Prim& p, double pad) {
    p.quad[0] = float(p.rect[0] - pad); p.quad[1] = float(p.rect[1] - pad);
    p.quad[2] = float(p.rect[2] + pad); p.quad[3] = float(p.rect[3] + pad);
}
static void setCol(float* d, Col c) { d[0] = c.r; d[1] = c.g; d[2] = c.b; d[3] = c.a; }
static void setRect(float* d, double x, double y, double w, double h) { d[0] = float(x); d[1] = float(y); d[2] = float(x + w); d[3] = float(y + h); }

void MeterRenderer::rrect(double x, double y, double w, double h, double r, double sigma, Col c, double opacity) {
    if (c.a <= 0 || opacity <= 0 || w <= 0 || h <= 0) return;
    Prim& p = push(0);
    setRect(p.rect, x, y, w, h); setCol(p.col, c);
    p.p[0] = float(r); p.p[1] = float(sigma); p.p[3] = float(opacity);
    quadFor(p, sigma > 0 ? 3 * sigma + 1 : 1);
}
void MeterRenderer::stroke(double x, double y, double w, double h, double r, double sigma, double width, Col c,
                           const double* clip, double clipR, double opacity) {
    if (c.a <= 0 || opacity <= 0) return;
    Prim& p = push(1);
    setRect(p.rect, x, y, w, h); setCol(p.col, c);
    p.p[0] = float(r); p.p[1] = float(sigma); p.p[2] = float(width); p.p[3] = float(opacity);
    quadFor(p, width / 2 + (sigma > 0 ? 3 * sigma + 1 : 1));
    if (clip) {
        setRect(p.q, clip[0], clip[1], clip[2], clip[3]); p.v01[0] = float(clipR);
        // nothing outside the clip can show: shrink the quad to it
        p.quad[0] = std::max(p.quad[0], p.q[0] - 1); p.quad[1] = std::max(p.quad[1], p.q[1] - 1);
        p.quad[2] = std::min(p.quad[2], p.q[2] + 1); p.quad[3] = std::min(p.quad[3], p.q[3] + 1);
    }
}
void MeterRenderer::linear(double x, double y, double w, double h, double r, double x0, double y0, double x1, double y1,
                           const Col* cols, const double* pos, int n, double opacity) {
    if (opacity <= 0 || w <= 0 || h <= 0 || n <= 0) return;
    Prim& p = push(2);
    setRect(p.rect, x, y, w, h);
    p.q[0] = float(x0); p.q[1] = float(y0); p.q[2] = float(x1); p.q[3] = float(y1);
    p.p[0] = float(r); p.p[3] = float(opacity);
    p.k[1] = (uint32_t)stops_.size(); p.k[2] = (uint32_t)n;
    for (int i = 0; i < n; i++) { Stop s{}; setCol(s.c, cols[i]); s.pos[0] = float(pos[i]); stops_.push_back(s); }
    quadFor(p, 1);
}
void MeterRenderer::radial(double x, double y, double w, double h, double r, double cx, double cy, double rx, double ry,
                           const Col* cols, const double* pos, int n, double opacity) {
    Prim& p = push(3);
    setRect(p.rect, x, y, w, h);
    p.q[0] = float(cx); p.q[1] = float(cy); p.q[2] = float(rx); p.q[3] = float(ry);
    p.p[0] = float(r); p.p[3] = float(opacity);
    p.k[1] = (uint32_t)stops_.size(); p.k[2] = (uint32_t)n;
    for (int i = 0; i < n; i++) { Stop s{}; setCol(s.c, cols[i]); s.pos[0] = float(pos[i]); stops_.push_back(s); }
    quadFor(p, 1);
}
void MeterRenderer::poly(const double* xy, int n, Col c, double opacity, const Col* c2, double gy0, double gy1) {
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
    p.v4n[2] = float(n); p.v4n[3] = area > 0 ? 1.f : -1.f;   // outward normals whatever the winding (y down)
    setRect(p.rect, x0, y0, x1 - x0, y1 - y0);
    p.p[3] = float(opacity);
    if (c2) { setCol(p.col2, *c2); p.p[0] = float(gy0); p.p[1] = float(gy1); p.p[2] = 1; }
    quadFor(p, 1);
}

void MeterRenderer::flush(id<MTLRenderCommandEncoder> enc) {
    if (prims_.empty() || !pipe_) return;
    struct { simd_float2 size; float scale, pad; } u = { simd_make_float2(float(w_), float(h_)), float(scale_), 0 };
    [enc setRenderPipelineState:pipe_];
    const size_t pb = prims_.size() * sizeof(Prim);
    id<MTLBuffer> buf = nil;
    if (pb <= 4096) [enc setVertexBytes:prims_.data() length:pb atIndex:0];
    else { buf = [dev_ newBufferWithBytes:prims_.data() length:pb options:MTLResourceStorageModeShared]; [enc setVertexBuffer:buf offset:0 atIndex:0]; }
    [enc setVertexBytes:&u length:sizeof u atIndex:1];
    if (buf) [enc setFragmentBuffer:buf offset:0 atIndex:0]; else [enc setFragmentBytes:prims_.data() length:pb atIndex:0];
    if (stops_.empty()) stops_.push_back(Stop{});
    const size_t sb = stops_.size() * sizeof(Stop);
    if (sb <= 4096) [enc setFragmentBytes:stops_.data() length:sb atIndex:1];
    else [enc setFragmentBuffer:[dev_ newBufferWithBytes:stops_.data() length:sb options:MTLResourceStorageModeShared] offset:0 atIndex:1];
    [enc setFragmentBytes:&u length:sizeof u atIndex:2];
    [enc setFragmentTexture:sprites_ atIndex:0];
    [enc setFragmentTexture:atlas_ atIndex:1];
    [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:prims_.size()];
    prims_.clear(); stops_.clear();
}

// ── 1. the bar (ControlsBar SignalCanvas) ───────────────────────────────────────────────────────────────────────────
void MeterRenderer::drawBar(double width, double height, const vibespec::MeterState& s, const MeterStyle& st) {
    if (width < 4) return;
    const double signal = s.on ? s.level : 0, peak = s.on ? s.peak : 0, sql = s.on ? s.sql : -1;
    const bool sqlOn = sql >= 0;
    const bool closed = sqlOn && (s.gate >= 0 ? s.gate == 1 : signal < sql);
    rrect(0, 0, width, height, 0, 0, st.track);
    const double fillW = width * std::min(1.0, std::max(0.0, signal));
    if (signal > 0.001 && fillW > 1) {
        Rgba z[5]; for (int i = 0; i < 5; i++) z[i] = rgbaOf(st.zones[i]);
        // the zone colours keep their own alpha (a chassis may tint them): mixHex works on the rgb, as the TS does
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

// ── 2. the LED strip (LedVu) ────────────────────────────────────────────────────────────────────────────────────────
struct LedSpec { const char *hot, *hi, *base, *dark, *offCentre, *offEdge, *glow, *glowRgb; };
static const LedSpec kLed[3] = {
    { "#e9ffe9", "#7dff9c", "#22d24e", "#0c7a26", "#1d3a23", "#0b170e", "rgba(47,224,90,0.70)", "47,224,90" },
    { "#fff3dc", "#ffc36b", "#ff8a12", "#a34a05", "#3d2811", "#170f06", "rgba(255,148,22,0.70)", "255,148,22" },
    { "#fff0ee", "#ff8a80", "#f2231a", "#8d0c07", "#3e1613", "#180807", "rgba(255,45,34,0.75)", "255,45,34" },
};
static Col rgbA(const char* rgb, double a) { char b[64]; std::snprintf(b, sizeof b, "rgba(%s,%.3f)", rgb, a); return parseColour(b); }

void MeterRenderer::prepareVu(id<MTLCommandBuffer> cb, double w, double h, double scale) {
    if (!(w > 1) || !(h > 0)) return;
    if (std::fabs(w - sprW_) < 0.005 && std::fabs(h - sprH_) < 0.005 && scale == sprScale_) return;
    const double SW = w + 2 * LED_PAD, SH = h + 2 * LED_PAD;
    const NSUInteger pw = (NSUInteger)std::ceil(SW * scale), ph = (NSUInteger)std::ceil(SH * scale);
    MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                                   width:pw * 3 height:ph * 3 mipmapped:NO];
    td.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
    td.storageMode = MTLStorageModePrivate;
    sprites_ = [dev_ newTextureWithDescriptor:td];
    sprW_ = w; sprH_ = h; sprScale_ = scale;
    // Nine looks: row = colour (green, orange, red), column = look (lit, dim, unlit). Each sprite is (w + 2·PAD) ×
    // (h + 2·PAD) pt with the LED at (PAD, PAD) — glowSprite's makeSprite, on the GPU, once per size.
    const double cw = double(pw) / scale, chh = double(ph) / scale;
    begin(cw * 3, chh * 3, scale);
    const double MATTE_POS[4] = { 0, 0.30, 0.55, 1 };
    const Col MATTE_LIT[4] = { parseColour("rgba(255,255,255,0.20)"), parseColour("rgba(255,255,255,0.07)"), parseColour("rgba(255,255,255,0)"), parseColour("rgba(0,0,0,0.10)") };
    const Col MATTE_UNLIT[4] = { parseColour("rgba(255,255,255,0.09)"), parseColour("rgba(255,255,255,0.03)"), parseColour("rgba(255,255,255,0)"), parseColour("rgba(0,0,0,0.10)") };
    for (int col = 0; col < 3; col++) for (int look = 0; look < 3; look++) {
        const LedSpec& L = kLed[col];
        const double ox = look * cw, oy = col * chh;
        const double x = ox + LED_PAD, y = oy + LED_PAD, R = LED_RADIUS;
        // everything in this sprite is clipped to its own cell (a sprite surface's edge)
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
    MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = sprites_;
    rp.colorAttachments[0].loadAction = MTLLoadActionClear;
    rp.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp];
    id<MTLRenderPipelineState> keep = pipe_;
    pipe_ = spritePipe_;
    flush(e);
    pipe_ = keep;
    [e endEncoding];
}

void MeterRenderer::drawVu(double width, double height, const VuModel& m, const MeterStyle& st) {
    (void)height;
    const double ledW = width > 0 ? (width - 2 * st.padX - (VU_SEGMENTS - 1) * st.gap) / VU_SEGMENTS : 0;
    if (!(ledW > 1) || std::fabs(sprW_ - ledW) >= 0.005 || std::fabs(sprH_ - st.ledH) >= 0.005) return;   // prepareVu first (same size)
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
        blit(c, 2, x, y, 1);                       // the unlit plastic, always
        blit(c, 0, x, y, m.muting ? 0 : b);        // lit, cross-faded
        blit(c, 1, x, y, m.muting ? b : 0);        // squelch-muted dim
    }
    if (m.ring >= 0) {   // §4.3: a 1.5 pt outline, 2 pt out from the segment
        const double rx = st.padX + std::max(0, m.ring) * (ledW + st.gap) - 2.75;
        stroke(rx, st.padTop - 2.75, ledW + 5.5, st.ledH + 5.5, LED_RADIUS + 2.75, 0, 1.5,
               parseColour(m.muting ? "#ff3a2e" : "#3dff72"));
    }
}

// ── 3. the edgewise meter's moving layer (EdgeMeter: hands + glass + dim; the card stays react-native-svg) ─────────
void MeterRenderer::drawEdge(double w, double H, const EdgeModel& m, const MeterStyle& st) {
    (void)st;
    if (!(w > 0)) return;
    auto pointed = [&](double tx, double x, double y, double pw, double ph, double tip, Col c, const Col* c2, double g0, double g1) {
        const double v[10] = { tx + x + pw / 2, y, tx + x + pw, y + tip * ph, tx + x + pw, y + ph, tx + x, y + ph, tx + x, y + tip * ph };
        poly(v, 5, c, 1, c2, g0, g1);
    };
    auto tri = [&](double tx, double ax, double ay, double bx, double by, double cx, double cy, Col c) {
        const double v[6] = { tx + ax, ay, tx + bx, by, tx + cx, cy };
        poly(v, 3, c);
    };
    // the red squelch hand: a set-point pointer parked at the threshold, hanging from the top (with its soft shadow)
    if (m.sqlPos >= 0) {
        const double tx = needleX(std::max(0.0, m.sqlPos), w);
        rrect(tx + 1.3, 0, 2, H - 3, 0, 0.6, parseColour("rgba(0,0,0,0.22)"));
        const Col red = parseColour("#d0140a");
        const double hand[8] = { tx - 0.7, 0, tx + 0.7, 0, tx + 0.7, H - 3, tx - 0.7, H - 3 };
        poly(hand, 4, red);
        tri(tx, -4.5, 0, 4.5, 0, 0, 6, red);
    }
    // the peak-decay needle: 2.0 pt solid blue, no arrowhead
    pointed(needleX(m.peak.pos, w), -1.0, 3, 2.0, H - 3, 0.06, parseColour("#2a64c0"), nullptr, 0, 0);
    // the signal needle, its shadow to its right, its arrowhead at the bottom
    {
        const double tx = needleX(m.needle.value, w);
        rrect(tx + 1.6, 2, 3, H - 4, 0, 0.7, parseColour("rgba(0,0,0,0.30)"));
        const Col top = parseColour("#2a1d12"), bot = parseColour("#0d0906");
        pointed(tx, -1.3, 1, 2.6, H - 6, 0.05, top, &bot, 1, H - 5);
        tri(tx, -5.5, H, 5.5, H, 0, H - 7, parseColour("#120c07"));
    }
    // the glass: drum curvature (the scale rolls away top .62 and bottom .70), the 1 pt streak, the 16 pt side falloff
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
    // squelch closed: the lamp dims 50 %
    if (m.dim.value > 0) rrect(0, 0, w, H, 0, 0, { 0, 0, 0, 1 }, m.dim.value);
}

// ── 4. glyphs: one RG8 atlas — R the glyph's coverage, G its glow (the coverage blurred by the glow's σ) ─────────────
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

const MeterRenderer::Glyph& MeterRenderer::glyph(const std::string& key,
        const std::function<bool(std::vector<uint8_t>&, int&, int&, double&, double&)>& raster, double sigmaPx) {
    auto it = glyphs_.find(key);
    if (it != glyphs_.end()) return it->second;
    Glyph g{}; std::vector<uint8_t> cov; int W = 0, H = 0; double ox = 0, oy = 0;
    if (raster(cov, W, H, ox, oy) && W > 0 && H > 0) {
        if (shelfX_ + W + 1 > ATLAS) { shelfX_ = 0; shelfY_ += shelfH_ + 1; shelfH_ = 0; }
        if (shelfY_ + H + 1 > ATLAS) { glyphs_.clear(); shelfX_ = shelfY_ = shelfH_ = 0; }   // full: start again (rare)
        if (W + 1 <= ATLAS && H + 1 <= ATLAS) {
            std::vector<uint8_t> glow; blurInto(cov, glow, W, H, sigmaPx);
            std::vector<uint8_t> rg((size_t)W * H * 2);
            for (size_t i = 0; i < (size_t)W * H; i++) { rg[2 * i] = cov[i]; rg[2 * i + 1] = glow[i]; }
            [atlas_ replaceRegion:MTLRegionMake2D(shelfX_, shelfY_, W, H) mipmapLevel:0 withBytes:rg.data() bytesPerRow:W * 2];
            g = { float(shelfX_) / ATLAS, float(shelfY_) / ATLAS, float(shelfX_ + W) / ATLAS, float(shelfY_ + H) / ATLAS,
                  float(ox), float(oy), float(W / scale_), float(H / scale_), true };
            shelfX_ += W + 1; shelfH_ = std::max(shelfH_, H);
        }
    }
    return glyphs_.emplace(key, g).first->second;
}

/** A coverage bitmap drawn by CoreGraphics (y down, in px), `pad` px round the ink box [x0, y0, x1, y1] (px). */
static bool cgRaster(std::vector<uint8_t>& cov, int& W, int& H, double x0, double y0, double x1, double y1, int pad,
                     const std::function<void(CGContextRef, double, double)>& draw, double& ox, double& oy) {
    const int ix0 = (int)std::floor(x0) - pad, iy0 = (int)std::floor(y0) - pad;
    W = (int)std::ceil(x1) + pad - ix0; H = (int)std::ceil(y1) + pad - iy0;
    if (W <= 0 || H <= 0 || W > 1000 || H > 1000) return false;
    cov.assign((size_t)W * H, 0);
    CGContextRef ctx = CGBitmapContextCreate(cov.data(), W, H, 8, W, nullptr, (CGBitmapInfo)kCGImageAlphaOnly);
    if (!ctx) return false;
    CGContextTranslateCTM(ctx, 0, H); CGContextScaleCTM(ctx, 1, -1);   // y down, row 0 = the top
    CGContextSetShouldAntialias(ctx, true);
    CGContextSetGrayFillColor(ctx, 1, 1);
    draw(ctx, -ix0, -iy0);
    CGContextRelease(ctx);
    ox = ix0; oy = iy0;
    return true;
}

const MeterRenderer::Glyph& MeterRenderer::fontGlyph(const char* file, double size, uint16_t gid, double sigmaPt) {
    char key[160]; std::snprintf(key, sizeof key, "f|%s|%.3f|%u|%.2f|%.2f", file, size, gid, scale_, sigmaPt);
    const double sc = scale_;
    return glyph(key, [&](std::vector<uint8_t>& cov, int& W, int& H, double& ox, double& oy) {
        CTFontRef f = file[0] ? fontFor(file, size * sc) : systemFont(size * sc, false);
        CGGlyph g = gid; CGRect bb = CTFontGetBoundingRectsForGlyphs(f, kCTFontOrientationHorizontal, &g, nullptr, 1);
        if (CGRectIsEmpty(bb)) return false;
        const int pad = (int)std::ceil(3 * sigmaPt * sc) + 2;
        // ink box in y-down px about the pen/baseline
        const bool okR = cgRaster(cov, W, H, bb.origin.x, -(bb.origin.y + bb.size.height), bb.origin.x + bb.size.width, -bb.origin.y, pad,
            [&](CGContextRef ctx, double tx, double ty) {
                CGContextSaveGState(ctx);
                CGContextTranslateCTM(ctx, tx, ty); CGContextScaleCTM(ctx, 1, -1);   // glyph space is y up
                CGPoint at = CGPointZero; CTFontDrawGlyphs(f, &g, &at, 1, ctx);
                CGContextRestoreGState(ctx);
            }, ox, oy);
        ox /= sc; oy /= sc;
        return okR;
    }, sigmaPt * sc);
}

const MeterRenderer::Glyph& MeterRenderer::dotGlyphEntry(const char* rows, double pitch, double sigmaPt) {
    char key[160]; std::snprintf(key, sizeof key, "d|%s|%.4f|%.2f|%.2f", rows, pitch, scale_, sigmaPt);
    const double sc = scale_;
    return glyph(key, [&](std::vector<uint8_t>& cov, int& W, int& H, double& ox, double& oy) {
        int cols = 0, nrow = 0; { int c = 0; for (const char* p = rows; ; p++) { if (*p == ' ' || !*p) { cols = std::max(cols, c); c = 0; nrow++; if (!*p) break; } else c++; } }
        const int pad = (int)std::ceil(3 * sigmaPt * sc) + 2;
        const bool okR = cgRaster(cov, W, H, 0, 0, cols * pitch * sc, nrow * pitch * sc, pad, [&](CGContextRef ctx, double tx, double ty) {
            const double d = DOT_SIZE * pitch * sc, inset = ((1 - DOT_SIZE) / 2) * pitch * sc;
            int x = 0, y = 0;
            for (const char* p = rows; *p; p++) {
                if (*p == ' ') { y++; x = 0; continue; }
                if (*p == '#') CGContextFillRect(ctx, CGRectMake(tx + x * pitch * sc + inset, ty + y * pitch * sc + inset, d, d));
                x++;
            }
        }, ox, oy);
        ox /= sc; oy /= sc;
        return okR;
    }, sigmaPt * sc);
}

const MeterRenderer::Glyph& MeterRenderer::legendEntry(const char* letters, double k, double sigmaPt) {
    char key[160]; std::snprintf(key, sizeof key, "l|%s|%.4f|%.2f|%.2f", letters, k, scale_, sigmaPt);
    const double sc = scale_;
    return glyph(key, [&](std::vector<uint8_t>& cov, int& W, int& H, double& ox, double& oy) {
        const int n = (int)std::strlen(letters);
        const double wU = n * LEGEND_CELL_W + std::max(0, n - 1) * LEGEND_GAP;
        const int pad = (int)std::ceil(3 * sigmaPt * sc) + 3;
        const bool okR = cgRaster(cov, W, H, 0, 0, wU * k * sc, LEGEND_CELL_H * k * sc, pad, [&](CGContextRef ctx, double tx, double ty) {
            CGMutablePathRef path = CGPathCreateMutable();
            for (int i = 0; i < n; i++) {
                LegendCmd cmd[16]; const int m = legendLetter(letters[i], i * (LEGEND_CELL_W + LEGEND_GAP), cmd);
                for (int j = 0; j < m; j++) {
                    const LegendCmd& c = cmd[j];
                    if (c.op == 'M') CGPathMoveToPoint(path, nullptr, c.x1, c.y1);
                    else if (c.op == 'L') CGPathAddLineToPoint(path, nullptr, c.x1, c.y1);
                    else CGPathAddQuadCurveToPoint(path, nullptr, c.x1, c.y1, c.x2, c.y2);
                }
            }
            CGContextSaveGState(ctx);
            CGContextTranslateCTM(ctx, tx, ty); CGContextScaleCTM(ctx, k * sc, k * sc);
            CGContextAddPath(ctx, path);
            CGContextSetLineWidth(ctx, LEGEND_STROKE); CGContextSetLineCap(ctx, kCGLineCapButt); CGContextSetLineJoin(ctx, kCGLineJoinMiter);
            CGContextSetMiterLimit(ctx, 4);
            CGContextSetGrayStrokeColor(ctx, 1, 1);
            CGContextStrokePath(ctx);
            CGContextRestoreGState(ctx);
            CGPathRelease(path);
        }, ox, oy);
        ox /= sc; oy /= sc;
        return okR;
    }, sigmaPt * sc);
}

void MeterRenderer::drawGlyph(const Glyph& g, double x, double y, Col c, int mode, double opacity) {
    if (!g.ok || c.a <= 0 || opacity <= 0) return;
    Prim& p = push(4);
    // on the device pixel grid, so the atlas's pixels land 1:1
    const double X = std::round((x + g.ox) * scale_) / scale_, Y = std::round((y + g.oy) * scale_) / scale_;
    setRect(p.rect, X, Y, g.w, g.h);
    std::memcpy(p.quad, p.rect, sizeof p.quad);
    p.q[0] = g.u0; p.q[1] = g.v0; p.q[2] = g.u1; p.q[3] = g.v1;
    setCol(p.col, c); p.p[3] = float(opacity); p.k[3] = (uint32_t)mode;
}

void MeterRenderer::mesh(const std::vector<float>& r, double ox, double oy, double opacity) {
    // r: [x, y, u0, v0, u1, v1, w, h] per ghost glyph — the mesh is clipped to the ghost electrodes (SegField)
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

/** A glyph id for one character in a font (0 = none). */
static uint16_t gidFor(CTFontRef f, char ch) {
    UniChar u = (unsigned char)ch; CGGlyph g = 0;
    CTFontGetGlyphsForCharacters(f, &u, &g, 1);
    return g;
}

double MeterRenderer::drawSegCells(double x0, double top, double fs, const Cell* ghost, const Cell* lit, int n,
                                   Col color, Col glow, bool hasGlow, Col ghostCol, double opacity, std::vector<float>* meshRects) {
    static const char* SEG = "DSEG14Classic-BoldItalic";
    CTFontRef f = fontFor(SEG, fs * scale_);
    const double baseline = top + fs;   // DSEG14's glyphs fill 0 … 1 em above the baseline
    // ghosts (every electrode, text colour α .10), recorded for the mesh
    for (int i = 0; i < n; i++) for (const char* c = ghost[i].s; *c; c++) {
        const double x = x0 + segCellX(i, fs);
        const Glyph& g = fontGlyph(SEG, fs, gidFor(f, *c), 0);
        drawGlyph(g, x, baseline, ghostCol, 1, opacity);
        if (meshRects && g.ok) {
            const double X = std::round((x + g.ox) * scale_) / scale_, Y = std::round((baseline + g.oy) * scale_) / scale_;
            meshRects->insert(meshRects->end(), { float(X), float(Y), g.u0, g.v0, g.u1, g.v1, g.w, g.h });
        }
    }
    // the lit glyphs: glow (glowPaint(glow, 3) → σ 1.5) then the core, glyph by glyph — the atlas's own composite
    for (int i = 0; i < n; i++) for (const char* c = lit[i].s; *c; c++) {
        const double x = x0 + segCellX(i, fs);
        const uint16_t gid = gidFor(f, *c);
        if (hasGlow) drawGlyph(fontGlyph(SEG, fs, gid, 1.5), x, baseline, glow, 2, opacity);
        drawGlyph(fontGlyph(SEG, fs, gid, hasGlow ? 1.5 : 0), x, baseline, color, 1, opacity);
    }
    return segCellsWidth(n, fs);
}

double MeterRenderer::drawDotCells(double x0, double top, double pitch, const char* cells, const int* cols, int n, Col color,
                                   Col glow, bool hasGlow, Col ghostCol, double opacity, const char* ghostRows) {
    static const char* ALL = "##### ##### ##### ##### ##### ##### #####";
    for (int i = 0; i < n; i++) drawGlyph(dotGlyphEntry(ghostRows ? ghostRows : ALL, pitch, 0), x0 + cols[i] * pitch, top, ghostCol, 1, opacity);
    for (int i = 0; i < n; i++) {
        if (!cells[i]) continue;
        const char* rows = dotGlyph((unsigned char)cells[i]);
        if (!rows) continue;
        const double x = x0 + cols[i] * pitch;
        if (hasGlow) drawGlyph(dotGlyphEntry(rows, pitch, 1), x, top, glow, 2, opacity);   // glowPaint(glow, 2) → σ 1
        drawGlyph(dotGlyphEntry(rows, pitch, hasGlow ? 1 : 0), x, top, color, 1, opacity);
    }
    return n > 0 ? (cols[n - 1] + DOT_COLS) * pitch : 0;
}

/** One line of text, laid out by CoreText (kerning, the font's own advances), drawn from the atlas. align: 0 centre on
 *  cx, −1 left from cx, 1 right to cx. Returns the line's width. */
double MeterRenderer::drawLine(const char* file, double size, double cx, double baseline, const char* s, Col c, bool glow, Col gc,
                               double sigmaPt, double kern, double opacity, int align, bool tabular, bool measureOnly) {
    if (!s || !*s) return 0;
    const double sc = scale_;
    CTFontRef f = file[0] ? fontFor(file, size * sc) : systemFont(size * sc, tabular);
    NSString* str = @(s);
    NSMutableDictionary* attrs = [@{ (__bridge id)kCTFontAttributeName: (__bridge id)f } mutableCopy];
    if (kern != 0) attrs[(__bridge id)kCTKernAttributeName] = @(kern * sc);
    NSAttributedString* as = [[NSAttributedString alloc] initWithString:str attributes:attrs];
    CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)as);
    const double wPx = CTLineGetTypographicBounds(line, nullptr, nullptr, nullptr) + (kern != 0 ? kern * sc * 0 : 0);
    const double width = wPx / sc;
    if (!measureOnly) {
        const double x0 = align == 0 ? cx - width / 2 : align < 0 ? cx : cx - width;
        CFArrayRef runs = CTLineGetGlyphRuns(line);
        for (CFIndex r = 0; r < CFArrayGetCount(runs); r++) {
            CTRunRef run = (CTRunRef)CFArrayGetValueAtIndex(runs, r);
            const CFIndex n = CTRunGetGlyphCount(run);
            std::vector<CGGlyph> gs(n); std::vector<CGPoint> ps(n);
            CTRunGetGlyphs(run, CFRangeMake(0, n), gs.data());
            CTRunGetPositions(run, CFRangeMake(0, n), ps.data());
            CTFontRef rf = (CTFontRef)CFDictionaryGetValue(CTRunGetAttributes(run), kCTFontAttributeName);
            const bool same = rf && CFEqual(rf, f);
            for (CFIndex i = 0; i < n; i++) {
                if (!same) continue;   // (a fallback face would need its own atlas key; never for these strings)
                const double x = x0 + ps[i].x / sc;
                if (glow) drawGlyph(fontGlyph(file, size, gs[i], sigmaPt), x, baseline, gc, 2, opacity);
                drawGlyph(fontGlyph(file, size, gs[i], glow ? sigmaPt : 0), x, baseline, c, 1, opacity);
            }
        }
    }
    CFRelease(line);
    return width;
}

double MeterRenderer::text(const char* fontFile, double size, double x, double baseline, const char* s, Col c, int align, double kern) {
    return drawLine(fontFile, size, x, baseline, s, c, false, {}, 0, kern, 1, align);
}

/** RN Text's line box: the font's ascent + descent centred in `lineH` (RCTTextAttributes' baseline offset). */
static double baselineIn(const char* file, double size, double scale, double top, double lineH) {
    CTFontRef f = file[0] ? fontFor(file, size * scale) : systemFont(size * scale, false);
    const double asc = CTFontGetAscent(f) / scale, desc = CTFontGetDescent(f) / scale;
    return top + (lineH - (asc + desc)) / 2 + asc;
}

double MeterRenderer::drawReadout(double w, double h, const ReadoutFrame& fr, const ReadoutStyle& st) {
    const double op = st.opacity;
    const bool word = fr.sql || fr.ovl;
    const Col col = word ? st.sqlColor : st.color;
    const double bo = fr.sql ? fr.breathe : 1;   // only SQL breathes; OVER is steady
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
            // the dB / F / S legends: ghosts always, lit per unit (never under a word), bottom-aligned with the cells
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
            for (auto& l : L) if (l.on) {   // the lit extras: glowPaint(glow, 2) → σ 1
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
        // hyper / nixie: RN Text — bold Atkinson (the reading 700, SQL / OVER 800: one bold file), Nixie One's one weight
        const char* file = st.face == kNixie ? "NixieOne-Regular" : "AtkinsonHyperlegible-Bold";
        const char* s = fr.ovl ? "OVER" : fr.sql ? "SQL" : fr.text.c_str();
        const double bl = baselineIn(file, st.fontSize, scale_, (h - st.lineH) / 2, st.lineH);
        // the SQL / OVER glow: textShadowRadius 4 (≈ σ 2) where the deck has one; the reading itself has none
        return drawLine(file, st.fontSize, w / 2, bl, s, col, word && st.hasSqlGlow, st.sqlGlow, 2, 0, op * bo, 0);
    }
    if (st.field == kRate || st.field == kNr) {
        const bool nr = st.field == kNr;
        if (fr.text.empty()) return 0;
        if (st.face == kSeg) {
            const double fs = statusSegFs(st.fontSize), lineH = statusLineH(st.fontSize);
            char t[24]; if (nr) nrGlassTag(fr.text.c_str(), t); else std::snprintf(t, sizeof t, "%s", fr.text.c_str());
            StatusRunCells rc = statusSegRun(t);
            const double pad = nr ? std::min(2.5, fs * 0.25) + 0.5 : 0;
            const double top = (h - fs) / 2, x0 = pad;
            std::vector<float> meshR;
            const double rw = drawSegCells(x0, top, fs, rc.ghost, rc.cells, rc.n, st.color, st.glow, st.hasGlow, st.ghost, op, &meshR);
            if (nr && rc.n > 0) {   // the boxed annunciator: a lit frame round the tag's cells
                const double fp = std::min(2.5, fs * 0.25), sw = std::max(0.6, fs * 0.07);
                const double fx = x0 - fp, fw = segCellX(rc.n - 1, fs) + SEG14_ADV * fs + 2 * fp;
                if (st.hasGlow) stroke(fx, top - fp, fw, fs + 2 * fp, 0, 1.5, sw, st.glow, nullptr, 0, op);
                stroke(fx, top - fp, fw, fs + 2 * fp, 0, 0, sw, st.color, nullptr, 0, op);
            }
            mesh(meshR, x0, top, op);
            (void)lineH;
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
        if (nr) {   // pm.dspTag: 11 / 13 pt, letter-spacing 1, padding 5 · 1, radius 4, a 1 pt border, the chassis's colours
            const char* file = st.face == kNixie ? "NixieOne-Regular" : st.statusDefault ? "AtkinsonHyperlegible-Bold" : "AtkinsonHyperlegible-Regular";
            const double tw = drawLine(file, 11, 0, 0, fr.text.c_str(), st.tagText, false, {}, 0, 1, 1, -1, false, true);
            const double bw = tw + 10 + 2, bh = 13 + 2 + 2, y0 = (h - bh) / 2;
            rrect(0, y0, bw, bh, 4, 0, st.tagBg, op);
            stroke(0.5, y0 + 0.5, bw - 1, bh - 1, 3.5, 0, 1, st.tagBorder, nullptr, 0, op);
            const double bl = baselineIn(file, 11, scale_, y0 + 2, 13);
            drawLine(file, 11, 6, bl, fr.text.c_str(), st.tagText, st.hasGlow, st.glow, 2, 1, op, -1);
            return bw;
        }
        // the rate as text: the status display's font (letter-spacing 0.4, its glow), or the default deck's 9 pt system face
        if (st.statusDefault) {
            const double bl = baselineIn("", 9, scale_, (h - 11) / 2, 11);
            return drawLine("", 9, 0, bl, fr.text.c_str(), st.color, false, {}, 0, 0, op, -1, true);
        }
        const char* file = st.face == kNixie ? "NixieOne-Regular" : "AtkinsonHyperlegible-Regular";
        const double lh = std::ceil(st.fontSize * 1.2);
        const double bl = baselineIn(file, st.fontSize, scale_, (h - lh) / 2, lh);
        return drawLine(file, st.fontSize, 0, bl, fr.text.c_str(), st.color, st.hasGlow, st.glow, 2, 0.4, op, -1);
    }
    return 0;
}

}  // namespace vgm
