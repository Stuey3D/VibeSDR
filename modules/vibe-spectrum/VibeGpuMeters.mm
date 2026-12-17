// VibeGpuMeters.mm — ★★★ 12-17 THE LIVE READOUTS ON THE GPU (Stuart: "make EVERYTHING native in one big build … GPU
// accelerate things like the analogue needle meter too, make everything as hyper efficient as we can"; "the SNR bar can
// remain fluid"). React Native views that draw the signal bar, the LED VU, the edgewise needles, the mode box's reading
// and the status row's rate / NR tag with Metal, straight from the native meter core — NO JavaScript per spectrum frame
// and none per display frame. JS sets the props (colours, sizes, faces) only when the user changes something.
//
//   <VibeGpuMeter kind="bar" | "vu" | "edge" …/>        (src/components/native/GpuMeters.tsx)
//   <VibeGpuReadout field="reading" | "rate" | "nr" …/>
//
// • THE DATA: vibespec::meterBoard() (meter_state.h — a seqlock the core publishes once per spectrum frame).
// • THE MOTION: meter_ballistics.h — LedVu's eye filter / σ / steady LEDs, EdgeMeter's Reanimated spring and peak
//   needle and lamp dim, the reading's 10 Hz text and the breathing SQL — proven against the TS (test_meter_ballistics).
// • THE DRAWING: VibeGpuMeterCore.mm — the same core the macOS snapshot harness renders (scripts/gpu_meter_snap).
// • THE CLOCK: ONE CADisplayLink for every meter view (VGMDriver), paced like VibeGpuWaterfall's paceLink: the panel's
//   top rate only while something MOVES (a needle springing, a peak drifting, SQL breathing), 60 while readings arrive,
//   a slow beat when nothing has changed for a second; the FRAME RATE cap (capHz) clamps it. A view whose reading has
//   not changed and whose ballistics are at rest is not drawn at all — idle frames cost a seqlock read.
//   (Its own link, not VibeGpuWaterfall's: that one exists only while a waterfall is on screen, and its rate follows the
//    rows — the meters must keep moving in the TEF / FM-DX / DAB screens that have none.)
#import <UIKit/UIKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#import <React/RCTViewManager.h>
#import <React/RCTComponent.h>
#import "VibeGpuMeterCore.h"

using namespace vgm;
using namespace vibemeter;

// ★ The board lives in meter_core.cpp (the native meter core). Until that object is linked this WEAK stand-in keeps the
//   pod linking (the meters then simply stay dark); the core's strong definition replaces it — one board, no copies.
namespace vibespec {
__attribute__((weak)) MeterBoard& meterBoard() { static MeterBoard b; return b; }
}

static int parseFace(NSString* s) {
    return [s isEqualToString:@"nixie"] ? kNixie : [s isEqualToString:@"dot"] ? kDot : [s isEqualToString:@"seg"] ? kSeg : kHyper;
}
static int parseUnit(NSString* s) {
    return [s isEqualToString:@"smeter"] ? kUSmeter : [s isEqualToString:@"dbfs"] ? kUDbfs : [s isEqualToString:@"dbf"] ? kUDbf : kUSnr;
}
static Col colourProp(id v, Col fb, bool* has = nullptr) {
    if (has) *has = false;
    if (![v isKindOfClass:NSString.class] || [(NSString*)v length] == 0) return fb;
    if (has) *has = true;
    return parseColour([(NSString*)v UTF8String], fb);
}

@class VGMView;
@interface VGMDriver : NSObject
+ (instancetype)shared;
- (void)attach:(VGMView*)v;
- (void)detach:(VGMView*)v;
- (void)setNeedsDraw;
@end

// ── The view (both managers make it; `readout` says which it is) ─────────────────────────────────────────────────────
@interface VGMView : UIView
@property (nonatomic) BOOL readout;
// VibeGpuMeter
@property (nonatomic, copy) NSString* kind;
@property (nonatomic, copy) NSString* meterTrack;
@property (nonatomic, copy) NSString* peakLine;
@property (nonatomic, copy) NSString* sqlLine;
@property (nonatomic, copy) NSString* sqlHalo;
@property (nonatomic, copy) NSArray* meterZones;
@property (nonatomic) double padX, padTop, ledH, gap;
@property (nonatomic) BOOL steadyLeds, reduceMotion;
@property (nonatomic) double capHz, cornerRadius;
@property (nonatomic) BOOL paused;
// VibeGpuReadout
@property (nonatomic, copy) NSString* field;
@property (nonatomic, copy) NSString* face;
@property (nonatomic) double fontSize, lineHeight;
@property (nonatomic, copy) NSString* color;
@property (nonatomic, copy) NSString* sqlColor;
@property (nonatomic, copy) NSString* glow;
@property (nonatomic, copy) NSString* sqlGlow;
@property (nonatomic, copy) NSString* ghostColor;
@property (nonatomic, copy) NSString* unit;
@property (nonatomic) BOOL noBar, statusDefault;
@property (nonatomic, copy) NSString* staticText;
@property (nonatomic, copy) NSString* fallbackText;
@property (nonatomic, copy) NSString* tagText;
@property (nonatomic, copy) NSString* tagBorder;
@property (nonatomic, copy) NSString* tagBg;
@property (nonatomic, copy) RCTDirectEventBlock onContentWidth;
@end

@implementation VGMView {
@public
    MeterStyle _ms; ReadoutStyle _rs; bool _styleDirty;
    VuModel _vu; EdgeModel _edge; ReadingModel _reading;
    bool _dirty;           // draw on the next tick
    bool _everRate;        // the rate's latch (LinkIndicator: once there was a rate, "0k/s · 0fps" is worth showing)
    ReadoutFrame _frame;
    double _lastWidth;
    uint32_t _lastSeq;
}
+ (Class)layerClass { return [CAMetalLayer class]; }
- (instancetype)initWithFrame:(CGRect)f {
    if ((self = [super initWithFrame:f])) {
        CAMetalLayer* l = (CAMetalLayer*)self.layer;
        l.device = sharedRenderer(nil).device();
        l.pixelFormat = MTLPixelFormatBGRA8Unorm;
        l.framebufferOnly = YES;
        l.opaque = NO;
        CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        l.colorspace = cs; CGColorSpaceRelease(cs);
        self.userInteractionEnabled = NO;
        self.backgroundColor = UIColor.clearColor;
        _kind = @"bar"; _padX = 7; _padTop = 6; _ledH = 13; _gap = 4;
        _field = @"reading"; _face = @"hyper"; _fontSize = 11; _lineHeight = 13; _unit = @"snr";
        _styleDirty = true; _dirty = true; _lastWidth = -1;
    }
    return self;
}
- (void)layoutSubviews {
    [super layoutSubviews];
    CAMetalLayer* l = (CAMetalLayer*)self.layer;
    const CGFloat sc = self.window ? self.window.screen.scale : UIScreen.mainScreen.scale;
    l.contentsScale = sc;
    l.drawableSize = CGSizeMake(MAX(1, self.bounds.size.width * sc), MAX(1, self.bounds.size.height * sc));
    [self touch];
}
- (void)didMoveToWindow {
    [super didMoveToWindow];
    if (self.window) [[VGMDriver shared] attach:self]; else [[VGMDriver shared] detach:self];
}
- (void)touch { _styleDirty = true; _dirty = true; [[VGMDriver shared] setNeedsDraw]; }
- (void)didSetProps:(NSArray<NSString*>*)changed { [self touch]; }
#define VGM_SET(T, name, Name) - (void)set##Name:(T)v { _##name = v; [self touch]; }
#define VGM_SETC(name, Name) - (void)set##Name:(NSString*)v { _##name = [v copy]; [self touch]; }
VGM_SETC(kind, Kind) VGM_SETC(meterTrack, MeterTrack) VGM_SETC(peakLine, PeakLine) VGM_SETC(sqlLine, SqlLine) VGM_SETC(sqlHalo, SqlHalo)
VGM_SET(double, padX, PadX) VGM_SET(double, padTop, PadTop) VGM_SET(double, ledH, LedH) VGM_SET(double, gap, Gap)
VGM_SET(BOOL, steadyLeds, SteadyLeds) VGM_SET(BOOL, reduceMotion, ReduceMotion) VGM_SET(double, capHz, CapHz) VGM_SET(BOOL, paused, Paused)
VGM_SETC(field, Field) VGM_SETC(face, Face) VGM_SET(double, fontSize, FontSize) VGM_SET(double, lineHeight, LineHeight)
VGM_SETC(color, Color) VGM_SETC(sqlColor, SqlColor) VGM_SETC(glow, Glow) VGM_SETC(sqlGlow, SqlGlow) VGM_SETC(ghostColor, GhostColor)
VGM_SETC(unit, Unit) VGM_SET(BOOL, noBar, NoBar) VGM_SET(BOOL, statusDefault, StatusDefault) VGM_SETC(staticText, StaticText)
VGM_SETC(fallbackText, FallbackText) VGM_SETC(tagText, TagText) VGM_SETC(tagBorder, TagBorder) VGM_SETC(tagBg, TagBg)
- (void)setMeterZones:(NSArray*)z { _meterZones = [z copy]; [self touch]; }
- (void)setCornerRadius:(double)r { _cornerRadius = r; self.layer.cornerRadius = r; self.layer.masksToBounds = r > 0; }

- (void)resolveStyle {
    if (!_styleDirty) return;
    _styleDirty = false;
    MeterStyle m;
    m.kind = [_kind isEqualToString:@"vu"] ? kVu : [_kind isEqualToString:@"edge"] ? kEdge : kBar;
    m.track = colourProp(_meterTrack, m.track); m.peakLine = colourProp(_peakLine, m.peakLine);
    m.sqlLine = colourProp(_sqlLine, m.sqlLine); m.sqlHalo = colourProp(_sqlHalo, m.sqlHalo);
    for (NSUInteger i = 0; i < 5 && i < _meterZones.count; i++) m.zones[i] = colourProp(_meterZones[i], m.zones[i]);
    m.padX = _padX; m.padTop = _padTop; m.ledH = _ledH; m.gap = _gap;
    m.steady = _steadyLeds; m.reduceMotion = _reduceMotion; m.capHz = _capHz;
    if (m.kind != _ms.kind) { _vu.reset(); _edge.reset(); }
    _ms = m;
    _vu.setSteady(m.steady);
    ReadoutStyle r;
    r.field = [_field isEqualToString:@"rate"] ? kRate : [_field isEqualToString:@"nr"] ? kNr : kReading;
    r.face = parseFace(_face); r.fontSize = _fontSize; r.lineH = _lineHeight;
    r.color = colourProp(_color, r.color); r.sqlColor = colourProp(_sqlColor, r.sqlColor);
    bool has = false;
    r.glow = colourProp(_glow, {}, &has); r.hasGlow = has && r.glow.a > 0;
    r.sqlGlow = colourProp(_sqlGlow, {}, &has); r.hasSqlGlow = has && r.sqlGlow.a > 0;
    r.ghost = colourProp(_ghostColor, {});
    r.unit = parseUnit(_unit); r.noBar = _noBar; r.statusDefault = _statusDefault;
    r.staticText = _staticText.length ? _staticText.UTF8String : "";
    r.fallbackText = _fallbackText.length ? _fallbackText.UTF8String : "";
    r.tagText = colourProp(_tagText, r.tagText); r.tagBorder = colourProp(_tagBorder, r.tagBorder); r.tagBg = colourProp(_tagBg, r.tagBg);
    _rs = r;
}

/** One display frame: take a new MeterState (when its seq moved), step the ballistics. Returns true while something is
 *  ANIMATING (the driver keeps the panel's rate); sets _dirty when the picture changed. */
- (bool)step:(const vibespec::MeterState&)s fresh:(bool)fresh ts:(double)ts gap:(double)gap nowMs:(double)nowMs {
    [self resolveStyle];
    if (_paused) return false;
    bool animating = false;
    if (!_readout) {
        switch (_ms.kind) {
            case kBar:
                if (fresh) _dirty = true;   // no interpolation: the latest level each display frame it changes
                break;
            case kVu:
                // a ring / mute change shows at once (LedVu redraws the ring and the lit/dim cross-fade on the sample)
                if (fresh && _vu.take(s.sLevel, s.sRaw, s.sSql, s.gate, s.atMs)) _dirty = true;
                if (_vu.frame(gap, _ms.capHz)) _dirty = true;
                animating = !_vu.asleep;
                break;
            case kEdge:
                if (fresh && _edge.take(s.sLevel, s.sRaw, s.sSql, s.gate, s.atMs, ts, _ms.reduceMotion)) _dirty = true;
                if (_edge.frame(ts, _ms.capHz)) _dirty = true;
                animating = !_edge.settled();
                break;
        }
        return animating;
    }
    // ── readouts ──
    ReadoutFrame f = _frame;
    if (_rs.field == kReading) {
        const bool closed = sqlClosedOf(s.on ? s.sql : -1, s.gate, s.on ? s.level : 0) && _rs.staticText.empty();
        f.ovl = _rs.noBar && _rs.staticText.empty() && s.on && s.adcOvl;
        f.sql = closed && !f.ovl;
        const char* live = !_rs.staticText.empty() ? _rs.staticText.c_str()
                         : (s.on && (s.active || _rs.fallbackText.empty())) ? s.reading : _rs.fallbackText.c_str();
        if (fresh || _styleDirty) _reading.offer(live, nowMs);
        _reading.tick(nowMs);
        f.text = _reading.shown;
        _reading.setSql(f.sql, nowMs);
        f.breathe = _reading.breathe(nowMs);
        if (f.sql) animating = true;   // the breathing SQL
    } else if (_rs.field == kRate) {
        const long kb = (long)std::floor(s.kbps + 0.5), fp = (long)std::floor(s.fps + 0.5);
        if (s.kbps > 0 || s.fps > 0) _everRate = true;
        char b[48];
        if (!_everRate) b[0] = 0;
        else if (_rs.statusDefault) std::snprintf(b, sizeof b, "%ldk/s · %ldfps", kb, fp);
        else std::snprintf(b, sizeof b, "%ldk/s %ldfps", kb, fp);
        f.text = b;
    } else {
        f.text = s.on ? s.nrBadge : "";   // the core's own badge text ("NR72"); empty = no tag drawn
    }
    if (f.text != _frame.text || f.sql != _frame.sql || f.ovl != _frame.ovl || f.breathe != _frame.breathe) _dirty = true;
    _frame = f;
    return animating;
}

- (void)drawInto:(id<MTLCommandBuffer>)cb {
    _dirty = false;
    CAMetalLayer* l = (CAMetalLayer*)self.layer;
    const double w = self.bounds.size.width, h = self.bounds.size.height, sc = l.contentsScale;
    if (w < 1 || h < 1) return;
    MeterRenderer& r = sharedRenderer(nil);
    if (!_readout && _ms.kind == kVu) {
        const double ledW = (w - 2 * _ms.padX - (VU_SEGMENTS - 1) * _ms.gap) / VU_SEGMENTS;
        r.prepareVu(cb, ledW, _ms.ledH, sc);
    }
    id<CAMetalDrawable> dr = [l nextDrawable];
    if (!dr) { _dirty = true; return; }
    MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = dr.texture;
    rp.colorAttachments[0].loadAction = MTLLoadActionClear;
    rp.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp];
    r.begin(w, h, sc);
    double contentW = -1;
    if (_readout) contentW = r.drawReadout(w, h, _frame, _rs);
    else {
        vibespec::MeterState s; vibespec::meterBoard().read(s);
        switch (_ms.kind) {
            case kBar: r.drawBar(w, h, s, _ms); break;
            case kVu: r.drawVu(w, h, _vu, _ms); break;
            case kEdge: r.drawEdge(w, h, _edge, _ms); break;
        }
    }
    r.flush(e);
    [e endEncoding];
    [cb presentDrawable:dr];
    // ★ the status row measures its runs: tell JS the content's width — only when it CHANGES (a digit more or less)
    if (contentW >= 0 && std::fabs(contentW - _lastWidth) > 0.25 && _onContentWidth) {
        _lastWidth = contentW;
        _onContentWidth(@{ @"width": @(contentW) });
    }
}
- (bool)wantsDraw { return _dirty; }
@end

// ── The one clock ────────────────────────────────────────────────────────────────────────────────────────────────────
@implementation VGMDriver {
    CADisplayLink* _link;
    NSHashTable<VGMView*>* _views;
    id<MTLCommandQueue> _queue;
    dispatch_semaphore_t _inflight;
    vibespec::MeterState _state;
    uint32_t _seq; bool _haveState;
    double _lastTs, _lastFreshAt;
    int _idleFrames;
    CAFrameRateRange _asked; BOOL _askedSet;
}
+ (instancetype)shared { static VGMDriver* d; static dispatch_once_t once; dispatch_once(&once, ^{ d = [VGMDriver new]; }); return d; }
- (instancetype)init {
    if ((self = [super init])) {
        _views = [NSHashTable weakObjectsHashTable];
        _queue = [sharedRenderer(nil).device() newCommandQueue];
        _inflight = dispatch_semaphore_create(3);
    }
    return self;
}
- (void)attach:(VGMView*)v {
    [_views addObject:v];
    if (!_link) {
        _link = [CADisplayLink displayLinkWithTarget:self selector:@selector(tick:)];
        _askedSet = NO; _lastTs = 0; _idleFrames = 0;
        [_link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
        [self paceLink:1];
    }
}
- (void)detach:(VGMView*)v {
    [_views removeObject:v];
    if (_views.count == 0 && _link) { [_link invalidate]; _link = nil; }
}
- (void)setNeedsDraw { _idleFrames = 0; if (_link) [self paceLink:1]; }

/** busy 2 = something moving (the panel's top), 1 = readings arriving (60), 0 = idle (a slow beat after a second). */
- (void)paceLink:(int)busy {
    if (!_link) return;
    if (@available(iOS 15.0, *)) {
        CAFrameRateRange r = busy == 2 ? CAFrameRateRangeMake(80, 120, 120)
                           : busy == 1 || _idleFrames <= 60 ? CAFrameRateRangeMake(30, 60, 60) : CAFrameRateRangeMake(10, 30, 15);
        double cap = 0;
        for (VGMView* v in _views) if (v.capHz > 0) cap = cap > 0 ? MIN(cap, v.capHz) : v.capHz;
        if (cap > 0) { const float c = (float)cap; r = CAFrameRateRangeMake(MIN(r.minimum, c), MIN(r.maximum, c), MIN(r.preferred, c)); }
        if (!_askedSet || !CAFrameRateRangeIsEqualToRange(r, _asked)) { _asked = r; _askedSet = YES; _link.preferredFrameRateRange = r; }
    }
}

- (void)tick:(CADisplayLink*)link {
    const double ts = link.timestamp * 1000.0;
    const double gap = _lastTs > 0 ? ts - _lastTs : 16;
    _lastTs = ts;
    const double nowMs = [NSDate date].timeIntervalSince1970 * 1000.0;
    vibespec::MeterState s;
    bool fresh = false;
    if (vibespec::meterBoard().read(s) && (!_haveState || s.seq != _seq)) { _state = s; _seq = s.seq; _haveState = true; fresh = true; _lastFreshAt = ts; }
    bool animating = false;
    for (VGMView* v in _views) animating |= [v step:_state fresh:fresh ts:ts gap:gap nowMs:nowMs];
    id<MTLCommandBuffer> cb = nil;
    for (VGMView* v in _views) {
        if (![v wantsDraw]) continue;
        if (!cb) { dispatch_semaphore_wait(_inflight, DISPATCH_TIME_FOREVER); cb = [_queue commandBuffer]; }
        [v drawInto:cb];
    }
    if (cb) {
        dispatch_semaphore_t sem = _inflight;
        [cb addCompletedHandler:^(id<MTLCommandBuffer>) { dispatch_semaphore_signal(sem); }];
        [cb commit];
    }
    const bool arriving = ts - _lastFreshAt < 1000;
    _idleFrames = (animating || arriving || cb) ? 0 : _idleFrames + 1;
    [self paceLink:animating ? 2 : arriving ? 1 : 0];
}
@end

// ── React Native ─────────────────────────────────────────────────────────────────────────────────────────────────────
@interface VibeGpuMeterManager : RCTViewManager
@end
@implementation VibeGpuMeterManager
RCT_EXPORT_MODULE(VibeGpuMeter)
- (UIView*)view { VGMView* v = [[VGMView alloc] initWithFrame:CGRectZero]; v.readout = NO; return v; }
+ (BOOL)requiresMainQueueSetup { return YES; }
RCT_EXPORT_VIEW_PROPERTY(kind, NSString)
RCT_EXPORT_VIEW_PROPERTY(meterTrack, NSString)
RCT_EXPORT_VIEW_PROPERTY(peakLine, NSString)
RCT_EXPORT_VIEW_PROPERTY(sqlLine, NSString)
RCT_EXPORT_VIEW_PROPERTY(sqlHalo, NSString)
RCT_EXPORT_VIEW_PROPERTY(meterZones, NSArray)
RCT_EXPORT_VIEW_PROPERTY(padX, double)
RCT_EXPORT_VIEW_PROPERTY(padTop, double)
RCT_EXPORT_VIEW_PROPERTY(ledH, double)
RCT_EXPORT_VIEW_PROPERTY(gap, double)
RCT_EXPORT_VIEW_PROPERTY(steadyLeds, BOOL)
RCT_EXPORT_VIEW_PROPERTY(reduceMotion, BOOL)
RCT_EXPORT_VIEW_PROPERTY(capHz, double)
RCT_EXPORT_VIEW_PROPERTY(cornerRadius, double)
RCT_EXPORT_VIEW_PROPERTY(paused, BOOL)
@end

@interface VibeGpuReadoutManager : RCTViewManager
@end
@implementation VibeGpuReadoutManager
RCT_EXPORT_MODULE(VibeGpuReadout)
- (UIView*)view { VGMView* v = [[VGMView alloc] initWithFrame:CGRectZero]; v.readout = YES; return v; }
+ (BOOL)requiresMainQueueSetup { return YES; }
RCT_EXPORT_VIEW_PROPERTY(field, NSString)
RCT_EXPORT_VIEW_PROPERTY(face, NSString)
RCT_EXPORT_VIEW_PROPERTY(fontSize, double)
RCT_EXPORT_VIEW_PROPERTY(lineHeight, double)
RCT_EXPORT_VIEW_PROPERTY(color, NSString)
RCT_EXPORT_VIEW_PROPERTY(sqlColor, NSString)
RCT_EXPORT_VIEW_PROPERTY(glow, NSString)
RCT_EXPORT_VIEW_PROPERTY(sqlGlow, NSString)
RCT_EXPORT_VIEW_PROPERTY(ghostColor, NSString)
RCT_EXPORT_VIEW_PROPERTY(unit, NSString)
RCT_EXPORT_VIEW_PROPERTY(noBar, BOOL)
RCT_EXPORT_VIEW_PROPERTY(statusDefault, BOOL)
RCT_EXPORT_VIEW_PROPERTY(staticText, NSString)
RCT_EXPORT_VIEW_PROPERTY(fallbackText, NSString)
RCT_EXPORT_VIEW_PROPERTY(tagText, NSString)
RCT_EXPORT_VIEW_PROPERTY(tagBorder, NSString)
RCT_EXPORT_VIEW_PROPERTY(tagBg, NSString)
RCT_EXPORT_VIEW_PROPERTY(capHz, double)
RCT_EXPORT_VIEW_PROPERTY(paused, BOOL)
RCT_EXPORT_VIEW_PROPERTY(onContentWidth, RCTDirectEventBlock)
@end
