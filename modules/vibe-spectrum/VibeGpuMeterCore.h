// VibeGpuMeterCore.h — ★★★ 12-17 the live readouts drawn by Metal (Stuart: "make EVERYTHING native … anything that can
// be palmed off to a GPU the better", the analogue needle included). The ONE drawing core for the app's views
// (VibeGpuMeters.mm: UIKit + React Native) and the macOS snapshot harness (scripts/gpu_meter_snap) — the same shaders,
// the same geometry, so what the harness renders is what the phone draws.
//
// Platform-neutral: Metal + CoreText + CoreGraphics only (no UIKit), so it compiles for iOS and for a macOS tool.
//
// What it draws, each a port of the JS component it replaces (the notes are there):
//   bar   ControlsBar SignalCanvas — track, the fixed-zone gradient revealed by the fill, peak tick, squelch line + halo
//   vu    LedVu — ten pre-rendered LED looks (lit / dim / unlit × green / orange / red, rendered ONCE per size by the GPU
//         into a sprite atlas, like glowSprite's), cross-faded per frame, the squelch ring
//   edge  EdgeMeter's moving layer — the squelch hand, the peak needle, the signal needle and their soft shadows, the
//         glass (drum curvature, streak, side falloff) and the lamp dim. The card under it stays react-native-svg.
//   readout  the mode box's reading (hyper / nixie text, VCR 14-segment cells, DOT 5 × 7 cells), the status row's
//         kB/s · fps and the NR tag — glyphs rasterised ONCE into an atlas (CoreText / the dot table), drawn as quads.
#pragma once
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "meter_state.h"
#include "meter_ballistics.h"
#include "meter_text.h"
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace vgm {

/** A colour, straight (not premultiplied) RGBA 0..1. */
struct Col { float r = 0, g = 0, b = 0, a = 0; };
/** CSS colour strings as the faceplate writes them: #rgb #rrggbb #rrggbbaa rgb() rgba() 'black' 'white' 'transparent'. */
Col parseColour(const char* css, Col fallback = {});
inline Col colOf(const vibemeter::Rgba& c) { return { float(c.r / 255), float(c.g / 255), float(c.b / 255), float(c.a) }; }
vibemeter::Rgba rgbaOf(const Col& c);

enum Kind : int { kBar = 0, kVu = 1, kEdge = 2 };
enum Face : int { kHyper = 0, kNixie = 1, kDot = 2, kSeg = 3 };
enum Field : int { kReading = 0, kRate = 1, kNr = 2 };

/** VibeGpuMeter's props (set from JS only when they change). */
struct MeterStyle {
    int kind = kBar;
    // bar — the chassis tokens (faceplate.ts ChassisTokens)
    Col track = parseColour("rgba(105,98,82,0.30)"), peakLine = parseColour("rgba(255,245,200,0.92)"),
        sqlLine = parseColour("rgba(255,50,50,1)"), sqlHalo = parseColour("rgba(255,255,255,0.90)");
    Col zones[5] = { parseColour("#bb1100"), parseColour("#ff4400"), parseColour("#ffaa00"), parseColour("#00dd44"), parseColour("#ff1a00") };
    // vu — LedVu's geometry (useUiScale'd by JS)
    double padX = 7, padTop = 6, ledH = 13, gap = 4;
    bool steady = false;        // steady LEDs (setting, or motion effects off)
    bool reduceMotion = false;  // edge: no overshoot; the lamp dim jumps
    double capHz = 0;           // the FRAME RATE cap (0 = none)
};

/** VibeGpuReadout's props. */
struct ReadoutStyle {
    int field = kReading;
    int face = kHyper;
    double fontSize = 11;       // the reading's type size (rf) / the status size (sd.size)
    double lineH = 13;          // rl
    Col color = parseColour("#b0b8c8"), sqlColor = parseColour("#ff4040"), glow = {}, sqlGlow = {}, ghost = {};
    bool hasGlow = false, hasSqlGlow = false;
    int unit = vibemeter::kUSnr;
    bool noBar = false;         // LED / analogue beside: an ADC overload shows OVER
    std::string staticText;     // drawn instead of the live reading while set (DAB's MER / verdict)
    std::string fallbackText;   // the screen's own label while the bus has nothing live (snrText)
    bool statusDefault = false; // rate on the default deck (no status display): 9 pt system font, "k/s · fps"
    Col tagText = parseColour("#ffb833"), tagBorder = parseColour("rgba(255,184,51,0.55)"), tagBg = parseColour("rgba(255,184,51,0.16)");
    double opacity = 1;
};

/** What a readout shows this frame (decided by the view from MeterState + its ReadingModel). */
struct ReadoutFrame {
    std::string text;           // the reading / rate / NR text
    bool sql = false, ovl = false;
    double breathe = 1;
};

/** A primitive the uber shader draws (see kVgmShaders in the .mm). */
struct Prim {
    float quad[4];   // the covered area x0 y0 x1 y1 (pt)
    float rect[4];   // the shape x0 y0 x1 y1
    float col[4], col2[4];
    float p[4];      // radius, sigma, stroke / extra, opacity
    float q[4];      // kind-specific
    float v01[4], v23[4], v4n[4];
    uint32_t k[4];   // kind, first stop, stop count, texture mode
};
struct Stop { float c[4]; float pos[4]; };

/** The drawing core. One per process (the views share it); not thread-safe — the main thread only. */
class MeterRenderer {
public:
    explicit MeterRenderer(id<MTLDevice> device);
    bool ok() const { return pipe_ != nil; }
    id<MTLDevice> device() const { return dev_; }

    /** Anything a frame needs rendered OFFSCREEN first (the LED sprites) — call before opening the view's pass. */
    void prepareVu(id<MTLCommandBuffer> cb, double ledW, double ledH, double scale);

    void drawBar(double w, double h, const vibespec::MeterState& s, const MeterStyle& st);
    void drawVu(double w, double h, const vibemeter::VuModel& m, const MeterStyle& st);
    void drawEdge(double w, double h, const vibemeter::EdgeModel& m, const MeterStyle& st);
    /** Returns the content's width (pt) — the status row measures its runs. */
    double drawReadout(double w, double h, const ReadoutFrame& f, const ReadoutStyle& st);

    // ── the primitive API (the harness draws its backdrop and the edge card with it) ──
    void begin(double w, double h, double scale);
    void rrect(double x, double y, double w, double h, double r, double sigma, Col c, double opacity = 1);
    void stroke(double x, double y, double w, double h, double r, double sigma, double width, Col c,
                const double* clip = nullptr, double clipR = 0, double opacity = 1);
    void linear(double x, double y, double w, double h, double r, double x0, double y0, double x1, double y1,
                const Col* cols, const double* pos, int n, double opacity = 1);
    void radial(double x, double y, double w, double h, double r, double cx, double cy, double rx, double ry,
                const Col* cols, const double* pos, int n, double opacity = 1);
    void poly(const double* xy, int n, Col c, double opacity = 1, const Col* c2 = nullptr, double gy0 = 0, double gy1 = 0);
    /** Text in a font file at `size` pt, its baseline at y; returns its advance. (The harness's card labels.) */
    double text(const char* fontFile, double size, double x, double baseline, const char* s, Col c, int align = 0, double kern = 0);
    void flush(id<MTLRenderCommandEncoder> enc);

    /** Where the bundled .ttf files are (the harness: assets/fonts). The app finds them in the main bundle. */
    static void setFontDir(NSString* dir);

private:
    struct Glyph { float u0, v0, u1, v1, ox, oy, w, h; bool ok; };
    Prim& push(uint32_t kind);
    void quadFor(Prim& p, double pad);
    const Glyph& glyph(const std::string& key, const std::function<bool(std::vector<uint8_t>&, int&, int&, double&, double&)>& raster, double sigmaPx);
    const Glyph& fontGlyph(const char* fontFile, double size, uint16_t gid, double sigmaPt);
    const Glyph& dotGlyphEntry(const char* rows, double pitch, double sigmaPt);
    const Glyph& legendEntry(const char* letters, double k, double sigmaPt);
    void drawGlyph(const Glyph& g, double x, double y, Col c, int mode, double opacity);
    double drawSegCells(double x0, double top, double fs, const vibemeter::Cell* ghost, const vibemeter::Cell* lit, int n,
                        Col color, Col glow, bool hasGlow, Col ghostCol, double opacity, std::vector<float>* meshRects);
    void mesh(const std::vector<float>& rects, double ox, double oy, double opacity);
    double drawDotCells(double x0, double top, double pitch, const char* cells, const int* cols, int n, Col color, Col glow,
                        bool hasGlow, Col ghostCol, double opacity, const char* ghostRows = nullptr);
    double drawLine(const char* fontFile, double size, double cx, double baseline, const char* s, Col c, bool glow, Col gc,
                    double sigmaPt, double kern, double opacity, int align, bool tabular = false, bool measureOnly = false);

    id<MTLDevice> dev_;
    id<MTLRenderPipelineState> pipe_, spritePipe_;
    id<MTLTexture> sprites_, atlas_;
    double sprW_ = 0, sprH_ = 0, sprScale_ = 0;   // the LED sprites' size key
    std::vector<Prim> prims_;
    std::vector<Stop> stops_;
    double w_ = 0, h_ = 0, scale_ = 2;
    // the glyph atlas (RG8: R = coverage, G = the glow's blurred coverage)
    std::unordered_map<std::string, Glyph> glyphs_;
    int shelfX_ = 0, shelfY_ = 0, shelfH_ = 0;
    static constexpr int ATLAS = 1024;
};

/** The renderer every view shares (created on first use with the system default device). */
MeterRenderer& sharedRenderer(id<MTLDevice> device);

}  // namespace vgm
