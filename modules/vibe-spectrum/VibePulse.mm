// VibePulse.mm — ★★★ 12-17 SNAP's GLOW and RINGS as Core Animation, not as map paint.
//
// Stuart's still Air & Sea map sat at 30–50 % CPU and +200 MB: the glow's breath was a MapLibre paint transition flipped
// every 0.6 s, and every transition makes MapLibre redraw the WHOLE map at the display rate — forever, while a SNAP glow
// lives. The web never pays that: its glow is an element over the map that the browser's compositor fades. This is the
// same thing natively — a small view the map places at the aircraft (MLN annotation view, iOS), whose layer the system
// animates on the GPU (CABasicAnimation, render server): no map redraw, no JS, no main-thread work per frame.
//
// The look is the map paint's, unchanged: the glow a circle of `radius` in rgb, blurred 0.8 (opaque to 20 % of the
// radius, clear at the edge), its opacity breathing 0.35 ↔ 0.85 over 0.6 s each way; the rings 13 → 39 px, 2 px stroke,
// 0.8 → 0, each SNAP_RING_MS − 34 ms, `repeats` times, restarted when `seq` changes.
#import <UIKit/UIKit.h>
#import <QuartzCore/QuartzCore.h>
#import <React/RCTViewManager.h>

static UIColor *vpColour(NSString *rgb, CGFloat a) {
  NSArray<NSString *> *p = [rgb componentsSeparatedByString:@","];
  if (p.count < 3) return [UIColor colorWithRed:1 green:0.7 blue:0.24 alpha:a];
  return [UIColor colorWithRed:p[0].doubleValue / 255.0 green:p[1].doubleValue / 255.0 blue:p[2].doubleValue / 255.0 alpha:a];
}

@interface VibePulseView : UIView
@property (nonatomic, copy) NSString *rgb;
@property (nonatomic, copy) NSString *mode;        // "glow" | "rings"
@property (nonatomic) double radius;               // glow radius (pt)
@property (nonatomic) double seq;                  // rings: a new value rings again
@property (nonatomic) double ringMs;               // one ring's grow-and-fade
@property (nonatomic) double repeats;              // rings per arrival
@property (nonatomic) double halfMs;               // glow: one way of the breath
@property (nonatomic) BOOL animate;
@property (nonatomic) double fps;                  // ★★★ 12-21 the FRAME RATE limiter (useMapFps); 0 = the panel's
@end

/* ★★★ 12-21 THE FRAME RATE SETTING IS THE LIMIT (Stuart: "the FPS cap in the controls section needs to be a frame rate
 *  limiter for the map"; "all devices shouldn't be kneecapped because of low end android"). The map's own rate (useMapFps:
 *  30 → 30, 60 → 60, AUTO → never under 60, MAX → the panel's) — VibePulse.kt's PulseClock the same, CHANGE ONE CHANGE BOTH.
 *  iOS 15+; older systems keep the panel rate. */
static void vpRate(CAAnimation *a, double fps) {
  if (fps <= 0) return;
  if (@available(iOS 15.0, *)) { const float f = (float)fps; a.preferredFrameRateRange = CAFrameRateRangeMake(MIN(f, 30.0f), f, f); }
}

@implementation VibePulseView {
  CAGradientLayer *_glow;
  CAShapeLayer *_ring;
  double _ringSeq;
  BOOL _dirty;
}
- (instancetype)initWithFrame:(CGRect)f {
  if ((self = [super initWithFrame:f])) {
    self.userInteractionEnabled = NO; self.backgroundColor = UIColor.clearColor; self.clipsToBounds = NO;
    _rgb = @"255,180,60"; _mode = @"glow"; _radius = 26; _ringMs = 1366; _repeats = 3; _halfMs = 600; _animate = YES; _ringSeq = -1;
  }
  return self;
}
- (void)setRgb:(NSString *)v { _rgb = [v copy]; _dirty = YES; [self setNeedsLayout]; }
- (void)setMode:(NSString *)v { _mode = [v copy]; _dirty = YES; [self setNeedsLayout]; }
- (void)setRadius:(double)v { _radius = v; _dirty = YES; [self setNeedsLayout]; }
- (void)setAnimate:(BOOL)v { _animate = v; _dirty = YES; [self setNeedsLayout]; }
- (void)setHalfMs:(double)v { _halfMs = v; _dirty = YES; [self setNeedsLayout]; }
- (void)setSeq:(double)v { _seq = v; [self setNeedsLayout]; }
- (void)didMoveToWindow { [super didMoveToWindow]; _dirty = YES; _ringSeq = -1; [self setNeedsLayout]; }   // animations die off-window

- (void)layoutSubviews {
  [super layoutSubviews];
  if (!self.window) return;
  const CGPoint c = CGPointMake(self.bounds.size.width / 2, self.bounds.size.height / 2);
  if ([_mode isEqualToString:@"rings"]) {
    if (_glow) { [_glow removeFromSuperlayer]; _glow = nil; }
    if (!_ring) {
      _ring = [CAShapeLayer layer]; _ring.fillColor = UIColor.clearColor.CGColor; _ring.lineWidth = 2; _ring.opacity = 0;
      [self.layer addSublayer:_ring];
    }
    _ring.frame = self.bounds; _ring.strokeColor = vpColour(_rgb, 1).CGColor;
    if (_seq != _ringSeq || _dirty) {
      _ringSeq = _seq; _dirty = NO;
      [_ring removeAllAnimations];
      if (!_animate) { _ring.opacity = 0; return; }
      UIBezierPath *a = [UIBezierPath bezierPathWithArcCenter:c radius:13 startAngle:0 endAngle:2 * M_PI clockwise:YES];
      UIBezierPath *b = [UIBezierPath bezierPathWithArcCenter:c radius:39 startAngle:0 endAngle:2 * M_PI clockwise:YES];
      CABasicAnimation *pa = [CABasicAnimation animationWithKeyPath:@"path"]; pa.fromValue = (__bridge id)a.CGPath; pa.toValue = (__bridge id)b.CGPath;
      CABasicAnimation *oa = [CABasicAnimation animationWithKeyPath:@"opacity"]; oa.fromValue = @0.8; oa.toValue = @0.0;
      CAAnimationGroup *g = [CAAnimationGroup animation]; g.animations = @[pa, oa];
      g.duration = _ringMs / 1000.0; g.repeatCount = (float)MAX(1.0, _repeats);
      g.timingFunction = [CAMediaTimingFunction functionWithControlPoints:0.215f :0.61f :0.355f :1.0f];   // cubic ease-out (adsblayer's)
      _ring.path = b.CGPath; _ring.opacity = 0;   // where it rests when done: clear
      vpRate(g, _fps);
      [_ring addAnimation:g forKey:@"ring"];
    }
    return;
  }
  if (_ring) { [_ring removeFromSuperlayer]; _ring = nil; }
  if (!_glow) {
    _glow = [CAGradientLayer layer]; _glow.type = kCAGradientLayerRadial;
    _glow.startPoint = CGPointMake(0.5, 0.5); _glow.endPoint = CGPointMake(1, 1);
    [self.layer addSublayer:_glow];
  }
  const CGFloat r = (CGFloat)_radius;
  _glow.frame = CGRectMake(c.x - r, c.y - r, 2 * r, 2 * r);
  _glow.colors = @[(__bridge id)vpColour(_rgb, 1).CGColor, (__bridge id)vpColour(_rgb, 1).CGColor, (__bridge id)vpColour(_rgb, 0).CGColor];
  _glow.locations = @[@0.0, @0.2, @1.0];   // MapLibre circle-blur 0.8: opaque to 20 % of the radius, clear at the edge
  if (_dirty) {
    _dirty = NO;
    [_glow removeAllAnimations];
    if (!_animate) { _glow.opacity = 0.5f; return; }   // the resting glow (useGlowBreath's rest)
    CABasicAnimation *b = [CABasicAnimation animationWithKeyPath:@"opacity"];
    b.fromValue = @0.85; b.toValue = @0.35; b.duration = _halfMs / 1000.0; b.autoreverses = YES; b.repeatCount = HUGE_VALF;
    b.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseInEaseOut];
    _glow.opacity = 0.85f;
    vpRate(b, _fps);
    [_glow addAnimation:b forKey:@"breath"];
  }
}
@end

@interface VibePulseManager : RCTViewManager
@end
@implementation VibePulseManager
RCT_EXPORT_MODULE(VibePulse)
- (UIView *)view { return [VibePulseView new]; }
RCT_EXPORT_VIEW_PROPERTY(rgb, NSString)
RCT_EXPORT_VIEW_PROPERTY(mode, NSString)
RCT_EXPORT_VIEW_PROPERTY(radius, double)
RCT_EXPORT_VIEW_PROPERTY(seq, double)
RCT_EXPORT_VIEW_PROPERTY(ringMs, double)
RCT_EXPORT_VIEW_PROPERTY(repeats, double)
RCT_EXPORT_VIEW_PROPERTY(halfMs, double)
RCT_EXPORT_VIEW_PROPERTY(animate, BOOL)
RCT_EXPORT_VIEW_PROPERTY(fps, double)
@end

