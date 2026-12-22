// VibeGpuWaterfall.mm — ★★★ 12-17 THE NATIVE GPU RENDERER, stage 1 (docs/v12/NATIVE-GPU-RENDERER.md; Stuart: "the app needs
// to be as efficient as we can make it"). The waterfall and the spectrum trace + peak drawn by Metal straight from the C++
// engine — no Skia image per row, no Reanimated worklet per display frame, no JS per spectrum frame.
//
//   • ONE persistent R8 texture: only the rows that changed are uploaded (SpectrumEngine::pollGpu — one row a frame; the
//     whole image only on a zoom's re-fan / growth), by a blit in the same command buffer as the draw (GPU-ordered).
//   • WF_SKSL (WaterfallView.tsx) ported to MSL line for line — sampled the way Skia's ImageShader samples (pixel
//     coordinates, linear, decal).
//   • The display driver — which rows show — is gpu_pace.h, the C++ twin of utils/wfPace.ts (scripts/test_gpu_pace.ts
//     proves them frame-identical), run by this view's own CADisplayLink.
//   • Nothing redraws when nothing changed; the display link drops to a slow beat when idle (ProMotion idles down).
//
// Two views share ONE renderer: part "wf" (where WaterfallView's Canvas A was) and part "spec" (the trace canvas). The
// renderer finds the engine through vibespec::currentEngine() — the SDR screen's WaterfallView made it with {gpu: true}.
// ★ A format whose slots and arguments disagree does not build (12-20: one %@ too many read the screen scale as an object).
#pragma clang diagnostic error "-Wformat"
#import <UIKit/UIKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#include <simd/simd.h>
#import <React/RCTViewManager.h>
#include "spectrum_engine.h"
#include "spec_socket.h"
#include "gpu_pace.h"
#include "vibe_signpost.h"   // ★ 12-17 Instruments marks
#include <memory>
#include <atomic>
#include <cstring>
#include <vector>

using vibespec::SpectrumEngine;
using vibespec::GpuUpdate;

static NSString *const kVGShaders = @R"MSL(
#include <metal_stdlib>
using namespace metal;

struct WfU {
  float uHeadF, uFrac, uN, uQuant, uRows, uVisibleRows, uTexW, uDrawW, uDrawH, uSharp, uContrast, uMoLo, uMoHi,
        uRowPx, uColPx, uZA, uZB, scale;
};
struct VOut { float4 pos [[position]]; };

vertex VOut vg_fullscreen(uint vid [[vertex_id]]) {
  float2 p = float2((vid << 1) & 2, vid & 2);
  VOut o; o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0); return o;
}

constexpr sampler S(coord::pixel, filter::linear, address::clamp_to_zero);

// The ring at column x (0..uTexW) of ring row r — the floor outside it.
static float px(texture2d<float> wf, constant WfU& u, float x, float r) {
  if (x < 0.0 || x > u.uTexW) { return 0.0; }
  return wf.sample(S, float2(clamp(x, 0.5, u.uTexW - 0.5), r)).r;
}
static float ev(texture2d<float> wf, float x, float r) { return wf.sample(S, float2(x, r)).r; }

// WF_SKSL main(), unchanged in its maths (WaterfallView.tsx — the notes are there).
fragment half4 vg_waterfall(VOut in [[stage_in]], constant WfU& u [[buffer(0)]],
                            texture2d<float> wf [[texture(0)]], texture2d<float> lut [[texture(1)]]) {
  float2 xy = in.pos.xy / u.scale;
  float Lc = xy.y / u.uDrawH * u.uVisibleRows;
  float L  = u.uQuant > 0.5 ? floor(Lc) : Lc;
  float R  = u.uFrac * u.uN;
  if (u.uQuant > 0.5) { R = floor(R + 0.0001); }
  float A  = (u.uHeadF - 2.0) * u.uN + R - L;
  float fI = floor(A / u.uN);
  float t  = A / u.uN - fI;
  if (u.uQuant > 0.5) { t = step(0.5, t); }
  float r1 = fmod(fI, u.uRows); if (r1 < 0.0) { r1 += u.uRows; } r1 += 0.5;
  float r2 = fmod(fI + 1.0, u.uRows); if (r2 < 0.0) { r2 += u.uRows; } r2 += 0.5;
  float tx = (u.uZA * (xy.x / u.uDrawW) + u.uZB) * u.uTexW;
  float h = 0.0;
  float g = 1.0;
  if (fI >= u.uMoLo && fI <= u.uMoHi && (u.uQuant < 0.5 || t == 0.0)) {
    float ms = fmod(fI, u.uRows); if (ms < 0.0) { ms += u.uRows; }
    float mk = ceil(u.uRows / u.uTexW);
    float mc = fmod(ms, u.uTexW) + 0.5;
    float my = u.uRows + floor(ms / u.uTexW) + 0.5;
    float hb = ev(wf, mc, my);
    float lb = ev(wf, mc, my + mk);
    h = (floor(hb * 255.0 + 0.5) * 256.0 + floor(lb * 255.0 + 0.5) - 32768.0) / 64.0;
    float gh = ev(wf, mc, my + 2.0 * mk);
    float gl = ev(wf, mc, my + 3.0 * mk);
    g = exp2((floor(gh * 255.0 + 0.5) * 256.0 + floor(gl * 255.0 + 0.5) - 32768.0) / 4096.0);
  }
  float mid = u.uTexW * 0.5;
  float c, l, r;
  if (tx < 0.0 || tx > u.uTexW) {
    c = 0.0;
  } else if (h != 0.0 || g != 1.0) {
    float tc = u.uQuant > 0.5 ? 1.0 - (Lc - L) : t;
    float xa0 = mid + ((tx - mid) - tc * h) / (1.0 + tc * (g - 1.0));
    float mv = (g - 1.0) * (xa0 - mid) + h;
    float K  = clamp(ceil(abs(mv) * u.uRowPx * u.uColPx), 1.0, 6.0);
    float acc = 0.0;
    float mx  = 0.0;
    for (int k = 0; k < 6; k++) {
      if (float(k) < K) {
        float tk = clamp(tc + ((float(k) + 0.5) / K - 0.5) * u.uRowPx, 0.0, 1.0);
        float xa = mid + ((tx - mid) - tk * h) / (1.0 + tk * (g - 1.0));
        float xb = mid + g * (xa - mid) + h;
        bool ina = xa >= 0.0 && xa <= u.uTexW;
        bool inb = xb >= 0.0 && xb <= u.uTexW;
        float v = ina ? px(wf, u, xa, r1) : px(wf, u, xb, r2);
        if (u.uQuant < 0.5 && ina && inb) { v = mix(v, px(wf, u, xb, r2), tk); }
        acc += v;
        mx = max(mx, v);
      }
    }
    float mean = acc / K;
    c = mix(mean, mx, smoothstep(0.03, 0.10, mx - mean));
    if (u.uSharp > 0.0 && K < 1.5) {
      float xa = xa0;
      float xb = mid + g * (xa - mid) + h;
      l = px(wf, u, xa - 1.0, r1);
      r = px(wf, u, xa + 1.0, r1);
      if (u.uQuant < 0.5) { l = mix(l, px(wf, u, xb - 1.0, r2), tc); r = mix(r, px(wf, u, xb + 1.0, r2), tc); }
      c = c + u.uSharp * (c - (l + r) * 0.5);
    }
  } else {
    tx = clamp(tx, 0.5, u.uTexW - 0.5);
    float xl = max(tx - 1.0, 0.5);
    float xr = min(tx + 1.0, u.uTexW - 0.5);
    if (t == 0.0 || t == 1.0) {
      float rr = t == 0.0 ? r1 : r2;
      c = ev(wf, tx, rr);
      if (u.uSharp > 0.0) {
        l = ev(wf, xl, rr);
        r = ev(wf, xr, rr);
        c = c + u.uSharp * (c - (l + r) * 0.5);
      }
    } else {
      c = mix(ev(wf, tx, r1), ev(wf, tx, r2), t);
      if (u.uSharp > 0.0) {
        l = mix(ev(wf, xl, r1), ev(wf, xl, r2), t);
        r = mix(ev(wf, xr, r1), ev(wf, xr, r2), t);
        c = c + u.uSharp * (c - (l + r) * 0.5);
      }
    }
  }
  if (fI + u.uRows < u.uHeadF + 8.0) { c = 0.0; }
  float raw = clamp(c, 0.0, 1.0);
  float s   = raw * raw * (3.0 - 2.0 * raw);
  float v   = u.uContrast > 0.0 ? mix(raw, s, u.uContrast) : mix(raw, raw * 0.5 + 0.25, -u.uContrast);
  return half4(lut.sample(S, float2(clamp(v, 0.0, 1.0) * 255.0 + 0.5, 0.5)));
}

// ── The trace: the fill under it (a 9-stop gradient, specTop → wfTop, hot at the top) and the peak hold's glowing line ──
struct SpecU { float2 size; float specTop, wfTop, opacity, sigma; float4 peak; float4 stops[9]; };
struct FillV { float4 pos [[position]]; float y; };
vertex FillV vg_fill_v(uint vid [[vertex_id]], const device float2* p [[buffer(0)]], constant SpecU& u [[buffer(1)]]) {
  float2 q = p[vid];
  FillV o; o.pos = float4(q.x / u.size.x * 2.0 - 1.0, 1.0 - q.y / u.size.y * 2.0, 0.0, 1.0); o.y = q.y; return o;
}
fragment half4 vg_fill_f(FillV in [[stage_in]], constant SpecU& u [[buffer(0)]]) {
  float t = clamp((in.y - u.specTop) / max(1.0, u.wfTop - u.specTop), 0.0, 1.0) * 8.0;
  int i = min(int(floor(t)), 7);
  float4 c = mix(u.stops[i], u.stops[i + 1], t - float(i));
  float a = c.a * u.opacity;
  return half4(half3(c.rgb * a), half(a));
}
struct LineV { float4 pos [[position]]; float d; };
struct LineIn { float2 p; float d; float pad; };
vertex LineV vg_line_v(uint vid [[vertex_id]], const device LineIn* p [[buffer(0)]], constant SpecU& u [[buffer(1)]]) {
  LineIn q = p[vid];
  LineV o; o.pos = float4(q.p.x / u.size.x * 2.0 - 1.0, 1.0 - q.p.y / u.size.y * 2.0, 0.0, 1.0); o.d = q.d; return o;
}
// erf (MSL has none): Abramowitz & Stegun 7.1.26, |error| < 1.5e-7 — far below one 8-bit step.
static float vg_erf(float x) {
  float s = sign(x); x = abs(x);
  float t = 1.0 / (1.0 + 0.3275911 * x);
  float y = 1.0 - (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t * exp(-x * x);
  return s * y;
}
// A 1 pt stroke blurred by a Gaussian of sigma (Skia's MaskFilter blur): the coverage at distance d from the centre line.
fragment half4 vg_line_f(LineV in [[stage_in]], constant SpecU& u [[buffer(0)]]) {
  float k = 1.0 / (u.sigma * 1.41421356);
  float cov = 0.5 * (vg_erf((in.d + 0.5) * k) - vg_erf((in.d - 0.5) * k));
  float a = u.peak.a * cov;
  return half4(half3(u.peak.rgb * a), half(a));
}
)MSL";

struct WfU {
  float uHeadF, uFrac, uN, uQuant, uRows, uVisibleRows, uTexW, uDrawW, uDrawH, uSharp, uContrast, uMoLo, uMoHi,
        uRowPx, uColPx, uZA, uZB, scale;
};
struct SpecU { simd_float2 size; float specTop, wfTop, opacity, sigma; simd_float4 peak; simd_float4 stops[9]; };
struct LineIn { simd_float2 p; float d; float pad; };

@class VGView;
@interface VGRenderer : NSObject
+ (instancetype)shared;
- (void)attach:(VGView *)v;
- (void)detach:(VGView *)v;
- (void)setNeedsDraw;
- (void)refreshPause;
@property (nonatomic, readonly) id<MTLDevice> device;
@end

@interface VGView : UIView
@property (nonatomic, copy) NSString *part;          // "wf" | "spec"
// wf
@property (nonatomic, copy) NSArray<NSNumber *> *lut;   // 256 × RGBA bytes
@property (nonatomic) double visibleRows, rowPx, colPx, sharp, contrast, drawH;
// spec
@property (nonatomic) double specTop, wfTop, fillOpacity;
@property (nonatomic, copy) NSArray<NSNumber *> *stops;  // 9 × RGBA 0..1, top → bottom
@property (nonatomic, copy) NSArray<NSNumber *> *peakColor;  // RGBA 0..1
@property (nonatomic) BOOL specShow, peakHold;
/** ★★★ 12-21 covered by an opaque overlay (useScreenCovered): the link stops until it lifts — the rows wait in the engine. */
@property (nonatomic) BOOL paused;
@property (nonatomic) double capHz;          // ★ 12-17 the FRAME RATE cap for OUR drawing (0 = none) — the wf view carries it
@property (nonatomic) BOOL lutDirty;
// ★★ 12-18 THE SCALE STAMPS, drawn here (wf view) — see placeStamps
@property (nonatomic, copy) NSArray<NSDictionary *> *stamps;
@property (nonatomic) double stampRowPt, stampBand, stampFontPt;
@property (nonatomic, copy) NSArray<NSNumber *> *stampColor;   // RGBA 0..1
- (void)placeStamps:(double)head frac:(double)frac quant:(double)quant;
@end

/* ★★ 12-18 THE WATERFALL's SCALE STAMPS ARE NATIVE (Stuart, M5 Pro: "still 10% S vs 4% P" on the SDR screen). After a zoom
 *  the old scale stays on the waterfall as a stamp (ticks, labels, HH:MM:SS) and rides down with its rows — at 5 rows a
 *  second for minutes. That was a Reanimated frame callback copying the renderer's row position into JS 120 times a second
 *  and a Skia canvas redrawing every stamp on every frame: JS on the main thread (S-cores) the whole time a stamp showed.
 *  Now JS hands the list over ONLY when it changes (WaterfallView: the ticks and labels laid out as before); each stamp is
 *  drawn ONCE into a layer, as the Skia one drew it, and the renderer's own tick moves and fades the layers with the same
 *  stampLine / stampAlpha (utils/wfStamps.ts). Nothing per frame but two layer properties, and only when they change. */
@interface VGStamp : NSObject
@property (nonatomic) double frame, born, lastY, lastA;
@property (nonatomic, strong) CALayer *layer;
@end
@implementation VGStamp
@end

@interface VGView () {
  BOOL _stampsDirty;
  NSMutableArray<VGStamp *> *_stampLayers;
  CALayer *_stampRoot;
}
@end

@implementation VGView
- (void)setPaused:(BOOL)p { if (_paused == p) return; _paused = p; [[VGRenderer shared] refreshPause]; }
+ (Class)layerClass { return [CAMetalLayer class]; }
- (instancetype)initWithFrame:(CGRect)f {
  if ((self = [super initWithFrame:f])) {
    CAMetalLayer *l = (CAMetalLayer *)self.layer;
    l.device = [VGRenderer shared].device;
    l.pixelFormat = MTLPixelFormatBGRA8Unorm;
    l.framebufferOnly = YES;
    l.opaque = NO;
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    l.colorspace = cs; CGColorSpaceRelease(cs);
    self.userInteractionEnabled = NO;
    self.backgroundColor = UIColor.clearColor;
    _visibleRows = 100; _rowPx = 1; _colPx = 1; _drawH = 1; _fillOpacity = 0.85; _specShow = YES; _peakHold = YES;
  }
  return self;
}
- (void)layoutSubviews {
  [super layoutSubviews];
  CAMetalLayer *l = (CAMetalLayer *)self.layer;
  CGFloat sc = self.window ? self.window.screen.scale : UIScreen.mainScreen.scale;
  l.contentsScale = sc;
  l.drawableSize = CGSizeMake(MAX(1, self.bounds.size.width * sc), MAX(1, self.bounds.size.height * sc));
  if (_stamps.count) _stampsDirty = YES;   // ★★ 12-18 a new width: the stamps are drawn again for it
  [[VGRenderer shared] setNeedsDraw];
}
- (void)didMoveToWindow {
  [super didMoveToWindow];
  if (self.window) [[VGRenderer shared] attach:self]; else [[VGRenderer shared] detach:self];
}
- (void)setLut:(NSArray<NSNumber *> *)lut { _lut = [lut copy]; _lutDirty = YES; [[VGRenderer shared] setNeedsDraw]; }
#define VG_PROP(T, name, Name) - (void)set##Name:(T)v { _##name = v; [[VGRenderer shared] setNeedsDraw]; }
VG_PROP(double, visibleRows, VisibleRows) VG_PROP(double, rowPx, RowPx) VG_PROP(double, colPx, ColPx)
VG_PROP(double, sharp, Sharp) VG_PROP(double, contrast, Contrast) VG_PROP(double, drawH, DrawH)
VG_PROP(double, specTop, SpecTop) VG_PROP(double, wfTop, WfTop) VG_PROP(double, fillOpacity, FillOpacity)
VG_PROP(BOOL, specShow, SpecShow) VG_PROP(BOOL, peakHold, PeakHold)
- (void)setStops:(NSArray<NSNumber *> *)s { _stops = [s copy]; [[VGRenderer shared] setNeedsDraw]; }
- (void)setPeakColor:(NSArray<NSNumber *> *)s { _peakColor = [s copy]; [[VGRenderer shared] setNeedsDraw]; }
- (void)setStamps:(NSArray<NSDictionary *> *)s { _stamps = [s copy]; _stampsDirty = YES; [[VGRenderer shared] setNeedsDraw]; }
- (void)setStampColor:(NSArray<NSNumber *> *)c { _stampColor = [c copy]; _stampsDirty = YES; }
- (void)setStampFontPt:(double)v { _stampFontPt = v; _stampsDirty = YES; }
- (void)setStampBand:(double)v { _stampBand = v; _stampsDirty = YES; }

static UIColor *vgColour(NSArray<NSNumber *> *c, CGFloat a) {
  if (c.count < 3) return [UIColor colorWithWhite:1 alpha:a];
  return [UIColor colorWithRed:c[0].doubleValue green:c[1].doubleValue blue:c[2].doubleValue alpha:a];
}

/** Draws every stamp ONCE (WaterfallView's WfStampItem, the same marks): the faint band, its top line, the ticks, each label
 *  with a dark shadow 1 pt under it, HH:MM:SS at the left end with the frequency labels kept clear of it. */
- (void)rebuildStamps {
  _stampsDirty = NO;
  for (VGStamp *st in _stampLayers) [st.layer removeFromSuperlayer];
  [_stampLayers removeAllObjects];
  if (!_stampLayers) _stampLayers = [NSMutableArray new];
  const CGFloat W = self.bounds.size.width;
  if (!_stamps.count || W <= 0) return;
  if (!_stampRoot) {
    _stampRoot = [CALayer layer];
    _stampRoot.masksToBounds = YES;
    _stampRoot.anchorPoint = CGPointZero;
    [self.layer addSublayer:_stampRoot];
  }
  _stampRoot.frame = self.bounds;
  const CGFloat band = _stampBand > 0 ? _stampBand : 13, fpt = _stampFontPt > 0 ? _stampFontPt : 9.5;
  UIFont *font = [UIFont fontWithName:@"AtkinsonHyperlegible-Regular" size:fpt] ?: [UIFont systemFontOfSize:fpt];
  const CGFloat sc = self.window ? self.window.screen.scale : UIScreen.mainScreen.scale;
  const CGFloat H = band + 6, ty = 4 + fpt;   // ty: the labels' baseline (Skia's y)
  NSDictionary *aShadow = @{ NSFontAttributeName: font, NSForegroundColorAttributeName: [UIColor colorWithWhite:0 alpha:0.95] };
  NSDictionary *aText   = @{ NSFontAttributeName: font, NSForegroundColorAttributeName: vgColour(_stampColor, 1) };
  UIGraphicsImageRendererFormat *fmt = [UIGraphicsImageRendererFormat preferredFormat];
  fmt.scale = sc; fmt.opaque = NO;
  UIGraphicsImageRenderer *r = [[UIGraphicsImageRenderer alloc] initWithSize:CGSizeMake(W, H) format:fmt];
  for (NSDictionary *d in _stamps) {
    NSArray<NSNumber *> *xs = d[@"xs"]; NSArray<NSString *> *labels = d[@"labels"]; NSString *time = d[@"time"];
    UIImage *img = [r imageWithActions:^(UIGraphicsImageRendererContext *ctx) {
      CGContextRef g = ctx.CGContext;
      CGContextSetFillColorWithColor(g, [UIColor colorWithWhite:0 alpha:0.55].CGColor);
      CGContextFillRect(g, CGRectMake(0, 0, W, band));
      CGContextSetFillColorWithColor(g, vgColour(self->_stampColor, 0.55).CGColor);
      CGContextFillRect(g, CGRectMake(0, 0, W, 0.75));
      CGContextSetFillColorWithColor(g, vgColour(self->_stampColor, 0.85).CGColor);
      for (NSNumber *x in xs) CGContextFillRect(g, CGRectMake(x.doubleValue - 0.5, 0, 1, 3.5));
      auto draw = ^(NSString *t, CGFloat lx) {
        const CGFloat top = ty - font.ascender;
        [t drawAtPoint:CGPointMake(lx, top + 1) withAttributes:aShadow];
        [t drawAtPoint:CGPointMake(lx, top) withAttributes:aText];
      };
      CGFloat timeEnd = 0;
      if (time.length) { timeEnd = 3 + [time sizeWithAttributes:aText].width + 8; draw(time, 3); }
      for (NSUInteger i = 0; i < xs.count && i < labels.count; i++) {
        NSString *t = labels[i];
        if (!t.length) continue;
        const CGFloat w = [t sizeWithAttributes:aText].width;
        const CGFloat lx = MAX(2, MIN(W - w - 2, xs[i].doubleValue - w / 2));
        if (lx < timeEnd) continue;
        draw(t, lx);
      }
    }];
    VGStamp *st = [VGStamp new];
    st.frame = [d[@"frame"] doubleValue]; st.born = [d[@"born"] doubleValue]; st.lastY = NAN; st.lastA = NAN;
    CALayer *l = [CALayer layer];
    l.anchorPoint = CGPointZero;
    l.contents = (__bridge id)img.CGImage; l.contentsScale = sc;
    l.bounds = CGRectMake(0, 0, W, H);
    l.position = CGPointMake(0, -4 * band - H);
    l.opacity = 0;
    l.actions = @{ @"position": [NSNull null], @"opacity": [NSNull null], @"bounds": [NSNull null], @"contents": [NSNull null] };
    [_stampRoot addSublayer:l];
    st.layer = l;
    [_stampLayers addObject:st];
  }
}

/** Every renderer tick (the wf view): each stamp onto its row's top edge (wfStamps.ts stampLine, uN = 1 here) and its fade
 *  (stampAlpha). Only a change of position or opacity touches a layer. */
- (void)placeStamps:(double)head frac:(double)frac quant:(double)quant {
  if (_stampsDirty) [self rebuildStamps];
  if (!_stampLayers.count || !(_stampRowPt > 0)) return;
  const double band = _stampBand > 0 ? _stampBand : 13, viewH = self.bounds.size.height;
  const bool q = quant > 0.5;
  const double R = q ? floor(frac + 0.0001) : frac;
  bool began = false;
  for (VGStamp *st in _stampLayers) {
    double y = ((head - 3 - st.frame) + R + (q ? 1 : 0)) * _stampRowPt;
    y = std::isfinite(y) ? MAX(-4 * band, MIN(viewH + band, y)) : -4 * band;
    const double fin = MAX(0.0, MIN(1.0, (head - 1 - st.born) / 8.0));            // STAMP_FADE_IN_ROWS
    const double fade = MAX(1.0, viewH * 0.3);                                     // STAMP_FADE_OUT_FRAC
    const double fout = MAX(0.0, MIN(1.0, (viewH - y - band) / fade));
    double a = fin * fout; if (!std::isfinite(a)) a = 0;
    const double yPx = round(y * 4) / 4;   // ★ quarter points: a still row is a still layer
    if (yPx == st.lastY && fabs(a - st.lastA) < 0.004) continue;
    if (!began) { [CATransaction begin]; [CATransaction setDisableActions:YES]; began = true; }
    st.layer.position = CGPointMake(0, yPx); st.layer.opacity = (float)a;
    st.lastY = yPx; st.lastA = a;
  }
  if (began) [CATransaction commit];
}
@end

/* ★★★ 12-17 (potato; 7016's Time Profiler: ~11 % of the main thread was IOGPUMetalBuffer init) A REUSED SCRATCH BUFFER.
 *  upload: and drawSpec: asked the driver for a fresh MTLBuffer on every frame (rows, the spectrum fill strip, the peak line)
 *  and dropped it. Now each comes from a small pool: a buffer is lent to ONE command buffer and returns to the pool when
 *  that command buffer has COMPLETED on the GPU (addCompletedHandler) — never rewritten while the GPU may read it. Same bytes,
 *  same draws; only where they live changes. Sizes round up (≥ 64 KB, powers of two) so a view resize does not re-allocate. */
struct VGPoolBuf { id<MTLBuffer> buf; std::atomic<bool> busy{false}; };

@implementation VGRenderer {
  std::vector<std::shared_ptr<VGPoolBuf>> _pool;
  id<MTLCommandQueue> _queue;
  id<MTLRenderPipelineState> _wfPipe, _fillPipe, _linePipe;
  id<MTLTexture> _ring, _lutTex;
  int _ringW, _ringH;
  CADisplayLink *_link;
  NSHashTable<VGView *> *_views;
  std::weak_ptr<SpectrumEngine> _engine;
  GpuUpdate _upd;
  vibegpu::Pacer _pace;
  vibegpu::TraceGlide _glide;
  std::vector<float> _peak;
  double _avail, _rows, _moLo, _moHi, _quant, _lastTs;
  bool _needsDraw, _specDirty, _specHidden, _fullAsked;
  int _idleFrames;
  bool _wasBusy;
  CAFrameRateRange _asked; BOOL _askedSet;   // the range last asked of _link (paceLink)
  dispatch_semaphore_t _inflight;
  WfU _lastU;
}

+ (instancetype)shared {
  static VGRenderer *r; static dispatch_once_t once;
  dispatch_once(&once, ^{ r = [VGRenderer new]; });
  return r;
}
- (instancetype)init {
  if ((self = [super init])) {
    _device = MTLCreateSystemDefaultDevice();
    _queue = [_device newCommandQueue];
    _views = [NSHashTable weakObjectsHashTable];
    _inflight = dispatch_semaphore_create(3);
    _rows = 1024; _moLo = 1; _moHi = 0; _quant = 1;
    NSError *err = nil;
    id<MTLLibrary> lib = [_device newLibraryWithSource:kVGShaders options:nil error:&err];
    if (!lib) { NSLog(@"[VibeGPU] shader compile failed: %@", err); return self; }
    auto pipe = [&](NSString *v, NSString *f, bool blend, NSUInteger samples) -> id<MTLRenderPipelineState> {
      MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
      d.vertexFunction = [lib newFunctionWithName:v];
      d.fragmentFunction = [lib newFunctionWithName:f];
      d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
      d.rasterSampleCount = samples;
      if (blend) {
        auto *c = d.colorAttachments[0];
        c.blendingEnabled = YES;
        c.sourceRGBBlendFactor = c.sourceAlphaBlendFactor = MTLBlendFactorOne;
        c.destinationRGBBlendFactor = c.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
      }
      NSError *e = nil;
      id<MTLRenderPipelineState> p = [self->_device newRenderPipelineStateWithDescriptor:d error:&e];
      if (!p) NSLog(@"[VibeGPU] pipeline %@ failed: %@", f, e);
      return p;
    };
    _wfPipe = pipe(@"vg_fullscreen", @"vg_waterfall", false, 1);
    _fillPipe = pipe(@"vg_fill_v", @"vg_fill_f", true, 4);
    _linePipe = pipe(@"vg_line_v", @"vg_line_f", true, 4);
  }
  return self;
}

- (void)attach:(VGView *)v {
  [_views addObject:v];
  _needsDraw = _specDirty = true;
  if (!_link) {
    _link = [CADisplayLink displayLinkWithTarget:self selector:@selector(tick:)];
    _askedSet = NO;
    [_link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    [self paceLink:true];
  }
  [self refreshPause];
}
/** ★★★ 12-21 ANY attached view paused (the wf and spec parts are one picture) → the link stops; the last to lift it → a whole
 *  draw at once. Moto G35 + Air & Sea map: the hidden waterfall drew on under the map (useScreenCovered never reached here). */
- (void)refreshPause {
  if (!_link) return;
  BOOL p = NO;
  for (VGView *v in _views) if (v.paused) { p = YES; break; }
  if (p == _link.paused) return;
  _link.paused = p;
  if (!p) { _needsDraw = _specDirty = true; _idleFrames = 0; _lastTs = 0; [self paceLink:true]; }
}
- (void)detach:(VGView *)v {
  [_views removeObject:v];
  [self refreshPause];
  if (_views.count == 0 && _link) {
    [_link invalidate]; _link = nil;
    _pace = vibegpu::Pacer(); _glide.clear(); _peak.clear(); _avail = 0; _lastTs = 0; _engine.reset();
    _ring = nil; _ringW = _ringH = 0; _fullAsked = false;   // a new screen starts with a whole image
  }
}
- (void)setNeedsDraw { _needsDraw = _specDirty = true; }

/** The display rate: the panel's top while anything moves (a gesture, a glide, an ease), 60 while rows scroll, a slow
 *  beat when nothing has changed for a second — the poll still runs, and the first new row brings it back. */
- (void)paceLink:(bool)busy {
  if (!_link) return;
  if (@available(iOS 15.0, *)) {
    // ★ 120 asked for outright: the system clamps it to the panel (60 on most), and a Mac running the iPad app has
    //   reported 60 here on a 120 Hz panel.
    CAFrameRateRange r = busy ? CAFrameRateRangeMake(80, 120, 120)
                              : _idleFrames > 60 ? CAFrameRateRangeMake(10, 30, 15) : CAFrameRateRangeMake(30, 60, 60);
    // ★★ 12-17 THE FRAME RATE CAP, on this link only: the drawing at the pick, menus and sheets at the panel's rate.
    const double cap = [self viewFor:@"wf"].capHz;
    if (cap > 0) { const float c = (float)cap; r = CAFrameRateRangeMake(MIN(r.minimum, c), MIN(r.maximum, c), MIN(r.preferred, c)); }
    // ★ 12-17 compared with what WE last asked, not the link's own: under the FRAME RATE cap (VibeLocalSDR.mm swizzles the
    //   setter) the link holds the CLAMPED range, never equal to ours — so this re-asked every frame, a lock, an
    //   associated object and an NSValue on the main thread 60–120 times a second.
    if (!_askedSet || !CAFrameRateRangeIsEqualToRange(r, _asked)) { _asked = r; _askedSet = YES; _link.preferredFrameRateRange = r; }
  }
}

- (VGView *)viewFor:(NSString *)part {
  for (VGView *v in _views) if ([v.part isEqualToString:part]) return v;
  return nil;
}

- (void)tick:(CADisplayLink *)link {
  const double ts = link.timestamp * 1000.0;
  const double gap = _lastTs > 0 ? ts - _lastTs : 16;
  _lastTs = ts;
  auto eng = _engine.lock();
  auto cur = vibespec::currentEngine();
  if (cur != eng) {   // a new WaterfallView (a reconnect): a fresh pacer and a whole image
    _engine = cur; eng = cur;
    _pace = vibegpu::Pacer(); _glide.clear(); _peak.clear(); _avail = 0; _ring = nil; _ringW = _ringH = 0; _fullAsked = false;
  }
  if (!eng || !eng->gpu()) return;
  if (!_ring && !_fullAsked) { eng->gpuRequestFull(); _fullAsked = true; }   // a whole image first (a new view, a reconnect)

  id<MTLCommandBuffer> cb = nil;
  bool rowsNew = false, rowsDraw = false;
  if (eng->pollGpu(_upd)) {
    if (_upd.ring) {
      cb = [_queue commandBuffer];
      [self upload:cb];
      _avail = _upd.head; _rows = _upd.rows; _moLo = _upd.moLo; _moHi = _upd.moHi;
      _pace.easeStep(_upd.fanK, _upd.fanC, ts);
      rowsNew = true; rowsDraw = vibegpu::rowsRedraw(_upd.full);
    }
    if (_upd.specNew) {
      VIBE_MARK("rSpec", "hidden=%d", (int)_upd.specHidden);
      _specHidden = _upd.specHidden;
      if (_upd.specHidden) _glide.clear(); else _glide.target(_upd.spec);
      _specDirty = true;
    }
    if (_upd.peakNew) { _peak.swap(_upd.peakXY); _specDirty = true; }
  }
  _quant = _upd.quant;
  const double wall = [NSDate date].timeIntervalSince1970 * 1000.0;
  const bool interacting = _upd.smoothTune && wall - _upd.interactAt < 1000;
  const double tgt = _upd.rowRate > 0 ? _upd.rowRate / 1000.0 : 0;
  if (_avail > 0) _pace.tick(_avail, ts, gap, interacting, _quant, tgt, _upd.rowRate > 0);
  eng->setGpuShown(_pace.uHead, _pace.scrollFrac, _pace.uQuantDraw);
  if (_glide.tick(gap, ts)) _specDirty = true;

  VGView *wfv = [self viewFor:@"wf"], *spv = [self viewFor:@"spec"];
  [wfv placeStamps:_pace.uHead frac:_pace.scrollFrac quant:_pace.uQuantDraw];   // ★★ 12-18 the scale stamps (native)
  WfU u = [self uniformsFor:wfv];
  const bool wfChanged = rowsDraw || _needsDraw || memcmp(&u, &_lastU, sizeof u) != 0;
  if (wfv && _ring && wfChanged) { if (!cb) cb = [_queue commandBuffer]; [self drawWaterfall:wfv into:cb uniforms:u]; _lastU = u; }
  if (spv && _specDirty) VIBE_MARK("rSpecDraw", "settled=%d", (int)_glide.settled);
  if (spv && _specDirty) { if (!cb) cb = [_queue commandBuffer]; [self drawSpec:spv into:cb]; _specDirty = false; }
  _needsDraw = false;
  if (cb) {
    dispatch_semaphore_t sem = _inflight;
    dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
    [cb addCompletedHandler:^(id<MTLCommandBuffer>) { dispatch_semaphore_signal(sem); }];
    [cb commit];
  }
  // ★★ 12-17 THE DISPLAY RATE FOLLOWS ANY TUNE / ZOOM / PAN, whatever smoothTune says. smoothTune decides how the PACE
  //    behaves while you move (as in Classic); it was never meant to keep a pan at 60 Hz. Classic ran its worklets at
  //    the panel's top rate always, so a pan there was always 120 — this keeps that for the moving second only.
  const bool moved = _upd.interactAt > 0 && wall - _upd.interactAt < 1000;
  const bool busy = moved || interacting || _pace.moving() || !_glide.settled;
  _idleFrames = (rowsNew || busy) ? 0 : _idleFrames + 1;
  if (busy != _wasBusy) { VIBE_MARK("rRate", "busy=%d moved=%d inter=%d pace=%d glide=%d", (int)busy, (int)moved, (int)interacting, (int)_pace.moving(), (int)!_glide.settled); _wasBusy = busy; }
  [self paceLink:busy];
}

- (id<MTLBuffer>)scratch:(size_t)bytes for:(id<MTLCommandBuffer>)cb {
  std::shared_ptr<VGPoolBuf> pick;
  for (auto& p : _pool)
    if (!p->busy.load(std::memory_order_acquire) && p->buf.length >= bytes) { pick = p; break; }
  if (!pick) {
    size_t cap = 65536; while (cap < bytes) cap <<= 1;
    pick = std::make_shared<VGPoolBuf>();
    pick->buf = [_device newBufferWithLength:cap options:MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined];
    if (!pick->buf) return nil;
    if (_pool.size() >= 24) {   // a burst (many views, big resizes): drop an idle one rather than grow without end
      for (size_t i = 0; i < _pool.size(); i++) if (!_pool[i]->busy.load(std::memory_order_acquire)) { _pool.erase(_pool.begin() + i); break; }
    }
    _pool.push_back(pick);
  }
  pick->busy.store(true, std::memory_order_release);
  std::shared_ptr<VGPoolBuf> keep = pick;
  [cb addCompletedHandler:^(id<MTLCommandBuffer>) { keep->busy.store(false, std::memory_order_release); }];
  return pick->buf;
}

- (void)upload:(id<MTLCommandBuffer>)cb {
  const int W = _upd.w, H = _upd.rows + _upd.motionRows;
  if (!_upd.full && (!_ring || _ringW != W || _ringH != H)) return;   // a delta for a texture we do not have: wait for a whole one
  if (!_ring || _ringW != W || _ringH != H) {
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Unorm width:W height:H mipmapped:NO];
    d.storageMode = MTLStorageModePrivate;
    d.usage = MTLTextureUsageShaderRead;
    _ring = [_device newTextureWithDescriptor:d];
    _ringW = W; _ringH = H; _fullAsked = false;
  }
  const size_t bytes = _upd.full ? (size_t)W * H : _upd.bytes.size() + _upd.motion.size();
  if (!bytes) return;
  id<MTLBuffer> st = [self scratch:bytes for:cb];
  if (!st) return;
  uint8_t *p = (uint8_t *)st.contents;
  id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
  if (_upd.full) {
    memcpy(p, _upd.bytes.data(), bytes);
    [b copyFromBuffer:st sourceOffset:0 sourceBytesPerRow:W sourceBytesPerImage:bytes sourceSize:MTLSizeMake(W, H, 1)
            toTexture:_ring destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
  } else {
    memcpy(p, _upd.bytes.data(), _upd.bytes.size());
    memcpy(p + _upd.bytes.size(), _upd.motion.data(), _upd.motion.size());
    for (size_t i = 0; i < _upd.slots.size(); i++)
      [b copyFromBuffer:st sourceOffset:i * W sourceBytesPerRow:W sourceBytesPerImage:W sourceSize:MTLSizeMake(W, 1, 1)
              toTexture:_ring destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, _upd.slots[i], 0)];
    if (_upd.motionRows > 0)
      [b copyFromBuffer:st sourceOffset:_upd.bytes.size() sourceBytesPerRow:W sourceBytesPerImage:_upd.motion.size()
             sourceSize:MTLSizeMake(W, _upd.motionRows, 1)
              toTexture:_ring destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, _upd.rows, 0)];
  }
  [b endEncoding];
}

- (WfU)uniformsFor:(VGView *)v {
  WfU u{};
  if (!v) return u;
  const CGFloat sc = ((CAMetalLayer *)v.layer).contentsScale;
  u.uHeadF = (float)_pace.uHead; u.uFrac = (float)_pace.scrollFrac; u.uN = 1; u.uQuant = (float)_pace.uQuantDraw;
  u.uRows = (float)_rows; u.uVisibleRows = (float)v.visibleRows; u.uTexW = (float)(_ringW ? _ringW : 1024);
  u.uDrawW = (float)v.bounds.size.width; u.uDrawH = (float)v.drawH;
  u.uSharp = (float)v.sharp; u.uContrast = (float)v.contrast;
  u.uMoLo = (float)_moLo; u.uMoHi = (float)_moHi; u.uRowPx = (float)v.rowPx; u.uColPx = (float)v.colPx;
  u.uZA = (float)_pace.uZA; u.uZB = (float)_pace.uZB; u.scale = (float)sc;
  return u;
}

- (void)drawWaterfall:(VGView *)v into:(id<MTLCommandBuffer>)cb uniforms:(WfU)u {
  if (v.lutDirty || !_lutTex) {
    NSArray<NSNumber *> *lut = v.lut;
    if (lut.count < 1024) return;
    uint8_t px[1024];
    for (int i = 0; i < 1024; i++) px[i] = (uint8_t)lut[i].intValue;
    if (!_lutTex) {
      MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:256 height:1 mipmapped:NO];
      d.usage = MTLTextureUsageShaderRead;
      _lutTex = [_device newTextureWithDescriptor:d];
    }
    [_lutTex replaceRegion:MTLRegionMake2D(0, 0, 256, 1) mipmapLevel:0 withBytes:px bytesPerRow:1024];
    v.lutDirty = NO;
  }
  id<CAMetalDrawable> dr = [(CAMetalLayer *)v.layer nextDrawable];
  if (!dr) return;
  MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
  rp.colorAttachments[0].texture = dr.texture;
  rp.colorAttachments[0].loadAction = MTLLoadActionDontCare;
  rp.colorAttachments[0].storeAction = MTLStoreActionStore;
  id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp];
  [e setRenderPipelineState:_wfPipe];
  [e setFragmentBytes:&u length:sizeof u atIndex:0];
  [e setFragmentTexture:_ring atIndex:0];
  [e setFragmentTexture:_lutTex atIndex:1];
  [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
  [e endEncoding];
  [cb presentDrawable:dr];
}

- (void)drawSpec:(VGView *)v into:(id<MTLCommandBuffer>)cb {
  CAMetalLayer *l = (CAMetalLayer *)v.layer;
  id<CAMetalDrawable> dr = [l nextDrawable];
  if (!dr) return;
  const double w = v.bounds.size.width, base = v.wfTop, top = v.specTop, sh = base - top;
  SpecU su{};
  su.size = simd_make_float2((float)w, (float)v.bounds.size.height);
  su.specTop = (float)top; su.wfTop = (float)base; su.opacity = (float)std::max(0.1, std::min(1.0, v.fillOpacity));
  su.sigma = (float)(2.0 / std::max<CGFloat>(1, l.contentsScale));   // ★ Skia's MakeBlur(…, 2, respectCTM false) = 2 DEVICE px
  NSArray<NSNumber *> *pc = v.peakColor;
  su.peak = pc.count >= 4 ? simd_make_float4(pc[0].floatValue, pc[1].floatValue, pc[2].floatValue, pc[3].floatValue) : simd_make_float4(1, 1, 1, 0.85);
  NSArray<NSNumber *> *st = v.stops;
  for (int i = 0; i < 9; i++)
    su.stops[i] = st.count >= 36 ? simd_make_float4(st[i * 4].floatValue, st[i * 4 + 1].floatValue, st[i * 4 + 2].floatValue, st[i * 4 + 3].floatValue)
                                 : simd_make_float4(0, 1, 0.4f, 1);
  // 4× MSAA (the Skia fill and line are anti-aliased): a memoryless multisample target resolved into the drawable.
  const NSUInteger W = (NSUInteger)l.drawableSize.width, H = (NSUInteger)l.drawableSize.height;
  static id<MTLTexture> msaa;
  if (!msaa || msaa.width != W || msaa.height != H) {
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:W height:H mipmapped:NO];
    d.textureType = MTLTextureType2DMultisample; d.sampleCount = 4; d.usage = MTLTextureUsageRenderTarget;
    d.storageMode = MTLStorageModeMemoryless;
    msaa = [_device newTextureWithDescriptor:d];
  }
  MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
  rp.colorAttachments[0].texture = msaa;
  rp.colorAttachments[0].resolveTexture = dr.texture;
  rp.colorAttachments[0].loadAction = MTLLoadActionClear;
  rp.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
  rp.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;
  id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp];
  const std::vector<float> &d = _glide.disp;
  if (v.specShow && !_specHidden && d.size() > 1 && w > 0 && sh > 0) {
    // specTweenTick's polygon: (0, base), a point every 2 pt, (wi, base) — as a strip of (top, base) pairs.
    const int wi = (int)std::floor(w), n = (int)d.size(), nDec = (int)std::ceil(w / 2);
    std::vector<simd_float2> s; s.reserve((size_t)wi + 8);
    for (int px = 0; px < wi; px += 2) {
      const float val = d[(size_t)(n == nDec ? px / 2 : std::min(n - 1, (int)std::floor((px / w) * n)))];
      s.push_back(simd_make_float2(px, (float)(base - val * sh)));
      s.push_back(simd_make_float2(px, (float)base));
    }
    s.push_back(simd_make_float2(wi, (float)base)); s.push_back(simd_make_float2(wi, (float)base));
    [e setRenderPipelineState:_fillPipe];
    [e setVertexBytes:&su length:sizeof su atIndex:1];
    [e setFragmentBytes:&su length:sizeof su atIndex:0];
    id<MTLBuffer> vb = [self scratch:s.size() * sizeof(simd_float2) for:cb];
    if (vb) std::memcpy(vb.contents, s.data(), s.size() * sizeof(simd_float2));
    if (vb) {
      [e setVertexBuffer:vb offset:0 atIndex:0];
      [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:s.size()];
    }
  }
  if (v.specShow && v.peakHold && !_specHidden && _peak.size() >= 4) {
    // The peak line: each point pushed out ±R along its averaged normal, d = the signed distance the fragment sees.
    const float R = 4;   // ±4 pt holds the blurred 1 pt line (σ = 2 px) to well under one 8-bit step
    const size_t np = _peak.size() / 2;
    std::vector<LineIn> s; s.reserve(np * 2);
    for (size_t i = 0; i < np; i++) {
      const size_t a = i ? i - 1 : 0, b = i + 1 < np ? i + 1 : i;
      float dx = _peak[2 * b] - _peak[2 * a], dy = _peak[2 * b + 1] - _peak[2 * a + 1];
      const float len = std::sqrt(dx * dx + dy * dy); if (len > 0) { dx /= len; dy /= len; } else { dx = 1; dy = 0; }
      const float nx = -dy, ny = dx;
      const simd_float2 p = simd_make_float2(_peak[2 * i], _peak[2 * i + 1]);
      s.push_back(LineIn{ p + simd_make_float2(nx, ny) * R, R, 0 });
      s.push_back(LineIn{ p - simd_make_float2(nx, ny) * R, -R, 0 });
    }
    [e setRenderPipelineState:_linePipe];
    [e setVertexBytes:&su length:sizeof su atIndex:1];
    [e setFragmentBytes:&su length:sizeof su atIndex:0];
    id<MTLBuffer> vb = [self scratch:s.size() * sizeof(LineIn) for:cb];
    if (vb) std::memcpy(vb.contents, s.data(), s.size() * sizeof(LineIn));
    if (vb) {
      [e setVertexBuffer:vb offset:0 atIndex:0];
      [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:s.size()];
    }
  }
  [e endEncoding];
  [cb presentDrawable:dr];
}
@end

// ── React Native: <VibeGpuWaterfall part="wf" | "spec" …/> (requireNativeComponent('VibeGpuWaterfall')) ─────────────
@interface VibeGpuWaterfallManager : RCTViewManager
@end
@implementation VibeGpuWaterfallManager
RCT_EXPORT_MODULE(VibeGpuWaterfall)
- (UIView *)view { return [[VGView alloc] initWithFrame:CGRectZero]; }
+ (BOOL)requiresMainQueueSetup { return YES; }
RCT_EXPORT_VIEW_PROPERTY(part, NSString)
RCT_EXPORT_VIEW_PROPERTY(lut, NSArray)
RCT_EXPORT_VIEW_PROPERTY(visibleRows, double)
RCT_EXPORT_VIEW_PROPERTY(rowPx, double)
RCT_EXPORT_VIEW_PROPERTY(colPx, double)
RCT_EXPORT_VIEW_PROPERTY(sharp, double)
RCT_EXPORT_VIEW_PROPERTY(contrast, double)
RCT_EXPORT_VIEW_PROPERTY(drawH, double)
RCT_EXPORT_VIEW_PROPERTY(specTop, double)
RCT_EXPORT_VIEW_PROPERTY(wfTop, double)
RCT_EXPORT_VIEW_PROPERTY(fillOpacity, double)
RCT_EXPORT_VIEW_PROPERTY(stops, NSArray)
RCT_EXPORT_VIEW_PROPERTY(peakColor, NSArray)
RCT_EXPORT_VIEW_PROPERTY(specShow, BOOL)
RCT_EXPORT_VIEW_PROPERTY(peakHold, BOOL)
RCT_EXPORT_VIEW_PROPERTY(capHz, double)
RCT_EXPORT_VIEW_PROPERTY(paused, BOOL)
RCT_EXPORT_VIEW_PROPERTY(stamps, NSArray)
RCT_EXPORT_VIEW_PROPERTY(stampRowPt, double)
RCT_EXPORT_VIEW_PROPERTY(stampBand, double)
RCT_EXPORT_VIEW_PROPERTY(stampFontPt, double)
RCT_EXPORT_VIEW_PROPERTY(stampColor, NSArray)
@end

/* ── ★★★ 12-18 THE SIGNAL LABELS, NATIVE (<VibeGpuLabels items=… fontFamily=…/>, WaterfallView labelItems) ──────────────
 *  Stuart: "put all labels on the GPU like I thought they were". The RN <Text> boxes cost text layout and shaping on the
 *  main thread at every pan step and every voice-list change. Here: one CALayer per item, kept by its key and only moved
 *  when its place changes; a box is drawn ONCE into an image (cached by its look — text, colours, size, scale) and reused
 *  until it looks different. Composited by the GPU; nothing per frame. The same marks as WaterfallView's RN fallback:
 *  box rgba(0,0,0,0.62), 9-pt bold text centred, 3-pt padding, DX lines slanted (skewX −12°), the tuned label's dark
 *  halo (0,1) r2, a DAB grade bar along the foot, ticks and span bars as plain coloured layers. */
@interface VLView : UIView
@property (nonatomic, copy) NSArray<NSDictionary *> *items;
@property (nonatomic, copy) NSString *fontFamily;
@end
@implementation VLView {
  NSMutableDictionary<NSString *, CALayer *> *_layers;
  NSMutableDictionary<NSString *, NSString *> *_looks;
}
static NSCache<NSString *, UIImage *> *vlCache(void) {
  static NSCache *c; static dispatch_once_t once;
  dispatch_once(&once, ^{ c = [NSCache new]; c.countLimit = 400; });
  return c;
}
static UIColor *vlCol(NSNumber *n) {
  const uint32_t v = (uint32_t)n.unsignedLongLongValue;
  return [UIColor colorWithRed:((v >> 16) & 255) / 255.0 green:((v >> 8) & 255) / 255.0 blue:(v & 255) / 255.0 alpha:((v >> 24) & 255) / 255.0];
}
- (instancetype)initWithFrame:(CGRect)f {
  if ((self = [super initWithFrame:f])) {
    self.userInteractionEnabled = NO; self.backgroundColor = UIColor.clearColor;
    _layers = [NSMutableDictionary new]; _looks = [NSMutableDictionary new];
  }
  return self;
}
- (void)setItems:(NSArray<NSDictionary *> *)items { _items = [items copy]; [self apply]; }
- (void)setFontFamily:(NSString *)f { _fontFamily = [f copy]; [_looks removeAllObjects]; [self apply]; }
- (void)didMoveToWindow { [super didMoveToWindow]; if (self.window) { [_looks removeAllObjects]; [self apply]; } }
- (UIFont *)boldFont {
  UIFont *f = nil;
  if (!_fontFamily.length || [_fontFamily rangeOfString:@"Atkinson"].location != NSNotFound) f = [UIFont fontWithName:@"AtkinsonHyperlegible-Bold" size:9];
  else f = [UIFont fontWithName:_fontFamily size:9];
  if (f && ![_fontFamily rangeOfString:@"Atkinson"].length && _fontFamily.length) {
    UIFontDescriptor *d = [f.fontDescriptor fontDescriptorWithSymbolicTraits:UIFontDescriptorTraitBold];
    if (d) f = [UIFont fontWithDescriptor:d size:9];
  }
  return f ?: [UIFont boldSystemFontOfSize:9];
}
- (UIImage *)boxImage:(NSDictionary *)it look:(NSString *)look scale:(CGFloat)sc {
  UIImage *img = [vlCache() objectForKey:look];
  if (img) return img;
  const CGFloat W = MAX(1, [it[@"w"] doubleValue]), H = MAX(1, [it[@"h"] doubleValue]);
  NSArray<NSDictionary *> *lines = it[@"lines"];
  const CGFloat lh = [it[@"lh"] doubleValue];
  UIFont *font = [self boldFont];
  UIGraphicsImageRendererFormat *fmt = [UIGraphicsImageRendererFormat preferredFormat];
  fmt.scale = sc; fmt.opaque = NO;
  UIGraphicsImageRenderer *r = [[UIGraphicsImageRenderer alloc] initWithSize:CGSizeMake(W, H) format:fmt];
  img = [r imageWithActions:^(UIGraphicsImageRendererContext *ctx) {
    CGContextRef g = ctx.CGContext;
    CGContextSetFillColorWithColor(g, vlCol(it[@"bg"]).CGColor);
    CGContextFillRect(g, CGRectMake(0, 0, W, H));
    if (it[@"bar"]) { CGContextSetFillColorWithColor(g, vlCol(it[@"bar"]).CGColor); CGContextFillRect(g, CGRectMake(0, H - 2, W, 2)); }
    const CGFloat rowH = lh > 0 ? lh : ceil(font.lineHeight);
    const CGFloat y0 = (H - rowH * lines.count) / 2;   // justifyContent: center
    for (NSUInteger li = 0; li < lines.count; li++) {
      NSDictionary *L = lines[li];
      NSString *t = L[@"s"] ?: @"";
      NSDictionary *at = @{ NSFontAttributeName: font, NSForegroundColorAttributeName: vlCol(L[@"c"]) };
      const CGSize ts = [t sizeWithAttributes:at];
      const CGFloat tx = MAX(3, (W - ts.width) / 2);   // alignItems: center, inside the 3-pt padding
      const CGFloat ty = y0 + rowH * li + (rowH - font.lineHeight) / 2;
      CGContextSaveGState(g);
      CGContextClipToRect(g, CGRectMake(0, 0, W, H));
      if ([L[@"sk"] boolValue]) {   // skewX(−12deg) about the line's centre, as RN's transform
        const CGFloat cx = tx + ts.width / 2, cy = ty + font.lineHeight / 2;
        CGContextTranslateCTM(g, cx, cy);
        CGContextConcatCTM(g, CGAffineTransformMake(1, 0, tan(-12.0 * M_PI / 180.0), 1, 0, 0));
        CGContextTranslateCTM(g, -cx, -cy);
      }
      if ([L[@"sh"] boolValue]) CGContextSetShadowWithColor(g, CGSizeMake(0, 1), 2, [UIColor colorWithWhite:0 alpha:0.95].CGColor);
      [t drawAtPoint:CGPointMake(tx, ty) withAttributes:at];
      CGContextRestoreGState(g);
    }
  }];
  [vlCache() setObject:img forKey:look];
  return img;
}
- (void)apply {
  if (!self.window) return;
  const CGFloat sc = self.window.screen.scale;
  NSMutableSet<NSString *> *seen = [NSMutableSet new];
  [CATransaction begin]; [CATransaction setDisableActions:YES];
  for (NSDictionary *it in _items) {
    NSString *k = it[@"k"]; if (!k) continue;
    [seen addObject:k];
    CALayer *L = _layers[k];
    if (!L) { L = [CALayer layer]; L.anchorPoint = CGPointZero; L.contentsScale = sc; [self.layer addSublayer:L]; _layers[k] = L; }
    const CGRect fr = CGRectMake([it[@"x"] doubleValue], [it[@"y"] doubleValue], [it[@"w"] doubleValue], [it[@"h"] doubleValue]);
    if (!CGRectEqualToRect(L.frame, fr)) L.frame = fr;
    NSString *look;
    if ([it[@"t"] isEqualToString:@"r"]) {
      look = [NSString stringWithFormat:@"r%@:%@", it[@"c"], it[@"o"]];
      if (![_looks[k] isEqualToString:look]) { L.contents = nil; L.backgroundColor = vlCol(it[@"c"]).CGColor; L.opacity = [it[@"o"] floatValue]; _looks[k] = look; }
    } else {
      NSMutableString *m = [NSMutableString stringWithFormat:@"b%@|%.1fx%.1f|%@|%@|%.0f|%@|", it[@"bg"], fr.size.width, fr.size.height, it[@"lh"], it[@"bar"] ?: @"", sc, _fontFamily ?: @""];
      for (NSDictionary *li in it[@"lines"]) [m appendFormat:@"%@\x1f%@%@%@\x1e", li[@"s"], li[@"c"], li[@"sk"] ?: @"", li[@"sh"] ?: @""];
      look = m;
      if (![_looks[k] isEqualToString:look]) {
        L.backgroundColor = nil; L.opacity = 1; L.contentsScale = sc;
        L.contents = (__bridge id)[self boxImage:it look:look scale:sc].CGImage;
        _looks[k] = look;
      }
    }
    L.zPosition = [it[@"t"] isEqualToString:@"r"] ? 0 : 1;   // every tick and bar under every box
  }
  for (NSString *k in _layers.allKeys) if (![seen containsObject:k]) { [_layers[k] removeFromSuperlayer]; [_layers removeObjectForKey:k]; [_looks removeObjectForKey:k]; }
  [CATransaction commit];
}
@end

@interface VibeGpuLabelsManager : RCTViewManager
@end
@implementation VibeGpuLabelsManager
RCT_EXPORT_MODULE(VibeGpuLabels)
- (UIView *)view { return [[VLView alloc] initWithFrame:CGRectZero]; }
+ (BOOL)requiresMainQueueSetup { return YES; }
RCT_EXPORT_VIEW_PROPERTY(items, NSArray)
RCT_EXPORT_VIEW_PROPERTY(fontFamily, NSString)
@end
