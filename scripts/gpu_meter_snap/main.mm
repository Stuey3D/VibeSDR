// gpu_meter_snap — renders the native GPU meters (modules/vibe-spectrum/VibeGpuMeterCore.mm — the SAME core and shaders
// the app draws with) to PNGs on a Mac, without the app: every meter (bar / LED VU / edgewise) and every readout face
// (hyper / nixie / dot / seg) on every chassis, in the states that matter (squelch closed, ADC overload, peak, SQL
// breathing, OVER). The ballistics are driven through meter_ballistics.h exactly as the views drive them.
//
//   scripts/gpu_meter_snap/build.sh [out-dir]       (default: $TMPDIR/gpu_meters)
//
// The edgewise CARD under the hands is react-native-svg in the app; here a stand-in is drawn from EdgeMeter.tsx's Card
// (base, corner shade, the two bulbs, the printed scale) so the hands can be judged on it.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import "VibeGpuMeterCore.h"

using namespace vgm;
using namespace vibemeter;

static NSDictionary* gTokens;
static const char* S(NSDictionary* d, NSString* k) { id v = d[k]; return [v isKindOfClass:NSString.class] ? [v UTF8String] : nullptr; }

struct Sheet {
    id<MTLDevice> dev; id<MTLCommandQueue> q; id<MTLTexture> tex; double W, H, scale;
    id<MTLCommandBuffer> cb; id<MTLRenderCommandEncoder> enc;
    void open(id<MTLDevice> d, double w, double h, double sc, Col bg) {
        dev = d; W = w; H = h; scale = sc;
        if (!q) q = [dev newCommandQueue];
        MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                    width:(NSUInteger)(w * sc) height:(NSUInteger)(h * sc) mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        td.storageMode = MTLStorageModeShared;
        tex = [dev newTextureWithDescriptor:td];
        cb = [q commandBuffer];
        MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
        rp.colorAttachments[0].texture = tex;
        rp.colorAttachments[0].loadAction = MTLLoadActionClear;
        rp.colorAttachments[0].clearColor = MTLClearColorMake(bg.r * bg.a, bg.g * bg.a, bg.b * bg.a, bg.a);
        rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        enc = [cb renderCommandEncoderWithDescriptor:rp];
    }
    /** Point the renderer at a sub-rectangle of the sheet (its own pt origin), as a view's own layer would be. */
    void at(MeterRenderer& r, double x, double y, double w, double h) {
        [enc setViewport:(MTLViewport){ x * scale, y * scale, w * scale, h * scale, 0, 1 }];
        [enc setScissorRect:(MTLScissorRect){ (NSUInteger)std::max(0.0, x * scale), (NSUInteger)std::max(0.0, y * scale),
                                              (NSUInteger)(w * scale), (NSUInteger)(h * scale) }];
        r.begin(w, h, scale);
    }
    void save(NSString* path) {
        [enc endEncoding];
        [cb commit]; [cb waitUntilCompleted];
        const size_t pw = tex.width, ph = tex.height;
        std::vector<uint8_t> px(pw * ph * 4);
        [tex getBytes:px.data() bytesPerRow:pw * 4 fromRegion:MTLRegionMake2D(0, 0, pw, ph) mipmapLevel:0];
        CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef ctx = CGBitmapContextCreate(px.data(), pw, ph, 8, pw * 4, cs,
                                                 (CGBitmapInfo)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
        CGImageRef img = CGBitmapContextCreateImage(ctx);
        CGImageDestinationRef dst = CGImageDestinationCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:path],
                                                                    (__bridge CFStringRef)UTTypePNG.identifier, 1, nullptr);
        CGImageDestinationAddImage(dst, img, nullptr);
        CGImageDestinationFinalize(dst);
        CFRelease(dst); CGImageRelease(img); CGContextRelease(ctx); CGColorSpaceRelease(cs);
        printf("  %s\n", path.UTF8String);
    }
};

// ── the stand-in edgewise card (EdgeMeter.tsx Card: base, corners, the two uneven bulbs, the S-meter scale) ──────────
static void drawCard(MeterRenderer& r, double w, double h, int unit) {
    r.rrect(0, 0, w, h, 0, 0, parseColour("#e9e2cf"));
    { const Col c[7] = { parseColour("rgba(70,52,28,0.40)"), parseColour("rgba(70,52,28,0)"), parseColour("rgba(70,52,28,0)"), parseColour("rgba(70,52,28,0.12)"),
                         parseColour("rgba(70,52,28,0)"), parseColour("rgba(70,52,28,0)"), parseColour("rgba(70,52,28,0.46)") };
      const double p[7] = { 0, 0.16, 0.44, 0.53, 0.64, 0.86, 1 };
      r.linear(0, 0, w, h, 0, 0, 0, w, 0, c, p, 7); }
    { const Col c[2] = { parseColour("rgba(255,206,140,0.32)"), parseColour("rgba(255,206,140,0)") }; const double p[2] = { 0, 0.70 };
      r.radial(0, 0, w, h, 0, 0.77 * w, 0.58 * h, 0.28 * w, 1.4 * h, c, p, 2); }
    { const Col c[3] = { parseColour("rgba(255,214,150,0.55)"), parseColour("rgba(255,214,150,0.18)"), parseColour("rgba(255,214,150,0)") }; const double p[3] = { 0, 0.45, 0.72 };
      r.radial(0, 0, w, h, 0, 0.27 * w, 0.62 * h, 0.34 * w, 1.5 * h, c, p, 3); }
    static const char* LBL[4][10] = { { "3", "6", "10", "15", "20", "25", "30", "40", "50", "60" },
                                      { "S1", "S3", "S5", "S7", "S9", "+10", "+20", "+30", "+40", "+60" },
                                      { "-120", "-110", "-100", "-90", "-80", "-70", "-60", "-50", "-40", "-20" },
                                      { "10", "20", "30", "40", "50", "60", "70", "80", "90", "100" } };
    static const char* TITLE[4] = { "SNR dB", "SIGNAL", "SIGNAL dB", "SIGNAL dBf" };
    const double k = h / 28, U = (w - 16) / 10;
    const Col PRINT = parseColour("#16120d"), RED = parseColour("#b8160c");
    const double redX = scalePointX(7, w) - U / 2;
    r.rrect(8, 14.3 * k - 0.5, redX - 8, 1, 0, 0, PRINT);
    r.rrect(redX, 13.4 * k, w - 8 - redX, 2.8 * k, 0, 0, parseColour("#c21a0e"));
    for (int i = 0; i < 10; i++) {
        const double x = scalePointX(i, w); const Col c = i >= 7 ? RED : PRINT;
        r.rrect(x - 0.6, 5 * k, 1.2, 9 * k, 0, 0, c);
        if (i < 9) for (int m = 1; m <= 2; m++) r.rrect(x + m * U / 3 - 0.4, 9 * k, 0.8, 5 * k, 0, 0, c);
        r.text("AtkinsonHyperlegible-Bold", 7 * k, x, 23.5 * k, LBL[unit][i], c, 0);
    }
    r.text("AtkinsonHyperlegible-Bold", 5.5 * k, w - 10, 8 * k, TITLE[unit], PRINT, 1, 0.6);
}

static vibespec::MeterState state(double level, double peak, double sql, int gate, int map, bool adc = false, double edge = NAN) {
    vibespec::MeterState s; s.on = true; s.level = float(level); s.raw = float(level); s.peak = float(peak); s.sql = float(sql);
    s.gate = (int8_t)gate; s.barMap = (uint8_t)map; s.adcOvl = adc; s.ovlEdge = float(edge); s.active = true;
    return s;
}

int main(int argc, char** argv) {
    @autoreleasepool {
        NSString* out = argc > 1 ? @(argv[1]) : [NSTemporaryDirectory() stringByAppendingPathComponent:@"gpu_meters"];
        NSString* repo = argc > 2 ? @(argv[2]) : NSFileManager.defaultManager.currentDirectoryPath;
        [NSFileManager.defaultManager createDirectoryAtPath:out withIntermediateDirectories:YES attributes:nil error:nil];
        MeterRenderer::setFontDir([repo stringByAppendingPathComponent:@"assets/fonts"]);
        NSData* tj = [NSData dataWithContentsOfFile:[out stringByAppendingPathComponent:@"tokens.json"]];
        gTokens = tj ? [NSJSONSerialization JSONObjectWithData:tj options:0 error:nil] : @{};
        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        MeterRenderer r(dev);
        if (!r.ok()) { printf("renderer failed\n"); return 1; }
        const double SC = 3;   // an iPhone's @3x
        const Col deck = parseColour("#121418");

        for (NSString* chassis in @[ @"default", @"silver", @"black" ]) {
            NSDictionary* t = gTokens[[chassis stringByAppendingString:@"/hyper"]] ?: @{};
            MeterStyle ms;
            if (S(t, @"meterTrack")) ms.track = parseColour(S(t, @"meterTrack"));
            if (S(t, @"peakLine")) ms.peakLine = parseColour(S(t, @"peakLine"));
            if (S(t, @"sqlLine")) ms.sqlLine = parseColour(S(t, @"sqlLine"));
            if (S(t, @"sqlHalo")) ms.sqlHalo = parseColour(S(t, @"sqlHalo"));
            NSArray* z = t[@"meterZones"]; for (int i = 0; i < 5 && i < (int)z.count; i++) ms.zones[i] = parseColour([z[i] UTF8String]);

            // ── the meters sheet: 5 bars, 4 LED strips, 4 edgewise meters ──
            Sheet sh; sh.open(dev, 360, 12 + 5 * 50 + 4 * 44 + 4 * 44 + 10, SC, deck);
            double y = 12;
            struct { vibespec::MeterState s; } bars[5] = {
                { state(0.62, 0.78, -1, -1, kMapSnr) },                       // an SNR bar, peak tick above
                { state(0.86, 0.90, -1, -1, kMapLevel, false, -60) },         // a level bar past a moved overload edge
                { state(0.30, 0.42, 0.45, 1, kMapSnr) },                      // squelch closed: dimmed fill, the red line + halo
                { state(0.55, 0.60, 0.35, 0, kMapSnrPk) },                    // squelch open on the display SNR
                { state(0.70, 0.70, -1, -1, kMapSnr, true) },                 // the converter overloading: all overload red
            };
            for (auto& b : bars) {
                sh.at(r, 20, y, 320, 40); ms.kind = kBar; r.drawBar(320, 40, b.s, ms); r.flush(sh.enc); y += 50;
            }
            // LED strips: drive VuModel as LedVu does — samples on the scaled bus, frames at 60 Hz
            struct { double lvl, jitter, sql; int gate; bool steady; } vus[4] = {
                { 0.55, 0.02, -1, -1, false },   // a steady carrier: crisp edge
                { 0.62, 0.15, -1, -1, false },   // a fading HF signal: σ wide, soft edge
                { 0.40, 0.05, 0.62, 1, false },  // squelch closed: dim LEDs, red ring
                { 0.73, 0.10, 0.30, 0, true },   // steady LEDs, squelch open: green ring
            };
            for (auto& v : vus) {
                VuModel m; ms.steady = v.steady; m.setSteady(v.steady);
                double tms = 1e12; uint32_t seed = 7;
                for (int f = 0; f < 180; f++) {
                    tms += 16.67;
                    if (f % 3 == 0) {
                        seed = seed * 1664525 + 1013904223; const double n = ((seed >> 8) / 16777216.0 - 0.5) * 2 * v.jitter;
                        const double lv = std::min(1.0, std::max(0.0, v.lvl + n));
                        m.take(v.lvl, lv, v.sql, v.gate, tms);
                    }
                    m.frame(16.67, 0);
                }
                const double W = 320, ledH = 13, padTop = 6, canvasH = padTop + ledH + LED_PAD / 2;
                const double ledW = (W - 2 * ms.padX - 9 * ms.gap) / 10;
                { id<MTLCommandBuffer> pc = [sh.q commandBuffer]; r.prepareVu(pc, ledW, ledH, SC); [pc commit]; }   // its own buffer: queue order puts it first
                sh.at(r, 20, y, W, canvasH); ms.kind = kVu; r.drawVu(W, canvasH, m, ms); r.flush(sh.enc);
                // the static labels stay RN Text in the app; drawn here for orientation only
                sh.at(r, 20, y + padTop + ledH + 2, W, 10);
                static const char* L[10] = { "S1", "S3", "S5", "S7", "S9", "+10", "+20", "+30", "+40", "+60" };
                for (int i = 0; i < 10; i++) r.text("AtkinsonHyperlegible-Bold", 8, ms.padX + i * (ledW + ms.gap) + ledW / 2, 8, L[i], parseColour("rgba(255,255,255,0.45)"), 0, 0.3);
                r.flush(sh.enc);
                y += 44;
            }
            // Edgewise: the card (stand-in) then the GPU hands over it
            struct { double from, to, settleMs, sql; int gate; bool reduce; int unit; } eds[4] = {
                { 0.85, 0.55, 600, -1, -1, false, 1 },   // fell from a peak: the blue peak needle held above
                { 0.30, 0.45, 900, 0.60, 1, false, 0 },  // squelch closed: the red hand, the lamp dimmed 50 %
                { 0.20, 0.72, 140, -1, -1, false, 1 },   // caught mid-swing (the spring's overshoot side)
                { 0.10, 0.96, 900, 0.40, 0, true, 2 },   // pegged near the top, squelch open, reduce motion
            };
            for (auto& e : eds) {
                EdgeModel m; double ts = 1000, tms = 1e12;
                m.take(e.from, e.from, e.sql, e.gate, tms, ts, e.reduce);
                for (int f = 0; f < 90; f++) { ts += 16.67; m.frame(ts, 0); }
                tms += 1500; m.take(e.to, e.to, e.sql, e.gate, tms, ts, e.reduce);
                for (double t = 0; t < e.settleMs; t += 16.67) { ts += 16.67; m.frame(ts, 0); }
                const double W = 320, H = 28;
                sh.at(r, 20, y, W, H); drawCard(r, W, H, e.unit); r.flush(sh.enc);
                sh.at(r, 20, y, W, H); ms.kind = kEdge; ms.reduceMotion = e.reduce; r.drawEdge(W, H, m, ms); r.flush(sh.enc);
                y += 44;
            }
            sh.save([out stringByAppendingPathComponent:[NSString stringWithFormat:@"meters_%@.png", chassis]]);

            // ── the readouts: every Display on this chassis ──
            for (NSString* disp in @[ @"hyper", @"nixie", @"dot", @"seg" ]) {
                NSDictionary* d = gTokens[[NSString stringWithFormat:@"%@/%@", chassis, disp]] ?: @{};
                ReadoutStyle rs;
                rs.face = [disp isEqualToString:@"nixie"] ? kNixie : [disp isEqualToString:@"dot"] ? kDot : [disp isEqualToString:@"seg"] ? kSeg : kHyper;
                if (S(d, @"reading")) rs.color = parseColour(S(d, @"reading"));
                if (S(d, @"sqlClosed")) rs.sqlColor = parseColour(S(d, @"sqlClosed"));
                if (S(d, @"modeGlow")) { rs.glow = parseColour(S(d, @"modeGlow")); rs.hasGlow = rs.glow.a > 0; }
                if (S(d, @"sqlGlow")) { rs.sqlGlow = parseColour(S(d, @"sqlGlow")); rs.hasSqlGlow = true; }
                if (S(d, @"rgb")) rs.ghost = parseColour([[NSString stringWithFormat:@"rgba(%s,0.10)", S(d, @"rgb")] UTF8String]);
                if (S(d, @"dspTagText")) rs.tagText = parseColour(S(d, @"dspTagText"));
                if (S(d, @"dspTagBorder")) rs.tagBorder = parseColour(S(d, @"dspTagBorder"));
                if (S(d, @"dspTagBg")) rs.tagBg = parseColour(S(d, @"dspTagBg"));
                Sheet rsh; rsh.open(dev, 360, 330, SC, parseColour("#0b0c0e"));
                struct { const char* text; int unit; bool sql, ovl; double breathe; } rd[7] = {
                    { "S9+27", kUSmeter, false, false, 1 }, { "S7", kUSmeter, false, false, 1 }, { "-73dB", kUDbfs, false, false, 1 },
                    { "24db", kUSnr, false, false, 1 }, { "28 dBf", kUDbf, false, false, 1 },
                    { "", kUSnr, true, false, 0.3 }, { "", kUSnr, false, true, 1 },
                };
                double yy = 10;
                for (auto& q : rd) {
                    ReadoutStyle s = rs; s.field = kReading; s.unit = q.unit; s.fontSize = 11; s.lineH = 13; s.noBar = true;
                    ReadoutFrame fr; fr.text = q.text; fr.sql = q.sql; fr.ovl = q.ovl; fr.breathe = q.breathe;
                    rsh.at(r, 10, yy, 160, 22); r.drawReadout(160, 22, fr, s); r.flush(rsh.enc);
                    // a larger reading (a Mac window's 16 pt) beside it
                    ReadoutStyle s2 = s; s2.fontSize = 16; s2.lineH = 18;
                    rsh.at(r, 180, yy, 170, 22); r.drawReadout(170, 22, fr, s2); r.flush(rsh.enc);
                    yy += 30;
                }
                // the status row: the rate and the NR tag
                ReadoutStyle st = rs; st.field = kRate; st.fontSize = 12;
                if (S(d, @"rgb")) st.color = parseColour([[NSString stringWithFormat:@"rgb(%s)", S(d, @"rgb")] UTF8String]);
                const bool defaultDeck = [chassis isEqualToString:@"default"] && rs.face == kHyper;
                st.statusDefault = defaultDeck;
                if (defaultDeck) { st.color = parseColour(S(d, @"linkRate") ?: "rgba(255,255,255,0.55)"); st.hasGlow = false; }
                ReadoutFrame fr; fr.text = defaultDeck ? "23k/s · 10fps" : "23k/s 10fps";
                rsh.at(r, 10, yy, 200, 18); r.drawReadout(200, 18, fr, st); r.flush(rsh.enc);
                ReadoutStyle nr = st; nr.field = kNr;
                ReadoutFrame fn; fn.text = "NR72";
                rsh.at(r, 220, yy, 130, 20); r.drawReadout(130, 20, fn, nr); r.flush(rsh.enc);
                rsh.save([out stringByAppendingPathComponent:[NSString stringWithFormat:@"readout_%@_%@.png", chassis, disp]]);
            }
        }
    }
    return 0;
}
