// sstv_synth.h — an SSTV TRANSMITTER and an HF channel, for measuring decoders (tools/sstv_bench.cpp, b101 SSTV v2).
//
// Written for VibeSDR from the published mode specifications, independently of any decoder:
//   · JL Barber (N7CXI), "Proposal for SSTV Mode Specifications", Dayton SSTV forum, 20 May 2000 — the calibration header
//     and VIS code, Scottie S1/S2/DX, Martin M1/M2, Robot 36/72, Wraase SC2-180, Pasokon P3/P5/P7, the PD family, and
//     the BT.601 Y / R-Y / B-Y scaling (its Appendix B).
//   · M. Bruchanov (OK2MNM), "Image Communication on Short Waves" (the SSTV Handbook, 2012), chapter 4: Martin M3/M4
//     (M1/M2 at 128 lines), Robot B/W 8/12/24 and Robot 24 colour (table 4.1 / 4.3), Wraase SC-2 120 (table 4.7).
// The transmitter is the sending station's SOUND CARD: every duration AND every tone is scaled by (1+ppm), as a real one
// running fast or slow would do. The channel is 20 m's: noise band-limited to an SSB passband (300–2700 Hz), SNR stated
// in 2500 Hz, optional two-path Watterson fading (ITU-R F.1520 "moderate" shape: 0 and 1 ms, 0.5 Hz spread), and a
// receiver MISTUNING (every tone shifted by `shiftHz`, what an SSB dial a little off does).
#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace sstvsynth {

struct Img { int W = 0, H = 0; std::vector<uint8_t> rgb; const uint8_t* px(int x, int y) const { return &rgb[((size_t)y*W + x)*3]; } };

inline bool readPpm(const char* p, Img& im) {
    FILE* f = fopen(p, "rb"); if (!f) return false;
    int maxv; char m[3] = {0};
    if (fscanf(f, "%2s %d %d %d", m, &im.W, &im.H, &maxv) != 4 || strcmp(m, "P6")) { fclose(f); return false; }
    fgetc(f);
    im.rgb.resize((size_t)im.W*im.H*3);
    const size_t n = fread(im.rgb.data(), 1, im.rgb.size(), f); fclose(f);
    return n == im.rgb.size();
}
inline void writePpm(const std::string& p, const Img& im) {
    FILE* f = fopen(p.c_str(), "wb"); if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", im.W, im.H); fwrite(im.rgb.data(), 1, im.rgb.size(), f); fclose(f);
}
inline Img resized(const Img& s, int W, int H) {
    Img d; d.W = W; d.H = H; d.rgb.resize((size_t)W*H*3);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++)
        std::memcpy(&d.rgb[((size_t)y*W + x)*3], s.px(x * s.W / W, y * s.H / H), 3);
    return d;
}
/** The default card: eight 100 % colour bars over the top half (vertical edges on every line, flat colour fields), then a
 *  grey checker whose squares grow from 2 to 6 px across (strokes the size of a callsign's). Green falls 255 → 0 at
 *  x = W/2 on every bar row — the edge the alignment scores read. */
inline Img card(int W, int H) {
    static const uint8_t bars[8][3] = {{255,255,255},{255,255,0},{0,255,255},{0,255,0},{255,0,255},{255,0,0},{0,0,255},{0,0,0}};
    Img c; c.W = W; c.H = H; c.rgb.resize((size_t)W*H*3);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        uint8_t* p = &c.rgb[((size_t)y*W + x)*3];
        if (y < H/2) { const uint8_t* b = bars[x*8/W]; p[0]=b[0]; p[1]=b[1]; p[2]=b[2]; }
        else { const int s = 2 + (x * 5 / W); const uint8_t v = (((x / s) + (y / s)) & 1) ? 230 : 20; p[0]=p[1]=p[2]=v; }
    }
    return c;
}

// ── Modes ────────────────────────────────────────────────────────────────────────────────────
enum Fam { MARTIN, SCOTTIE, R36, R72, BW, PD, PASOKON, WRAASE };
struct ModeDef { const char* tag; const char* name; int vis; Fam fam; int W, H; double sync, porch, scan, scan2; };
// scan = the colour scan (ms; Y for Robot), scan2 = Robot's chroma scan / Wraase's green scan; sync / porch in ms.
inline const std::vector<ModeDef>& modes() {
    static const std::vector<ModeDef> m = {
        {"M1", "Martin M1", 44, MARTIN, 320, 256, 4.862, 0.572, 146.432, 0},
        {"M2", "Martin M2", 40, MARTIN, 320, 256, 4.862, 0.572, 73.216, 0},
        {"M3", "Martin M3", 36, MARTIN, 320, 128, 4.862, 0.572, 146.432, 0},
        {"M4", "Martin M4", 32, MARTIN, 320, 128, 4.862, 0.572, 73.216, 0},
        {"S1", "Scottie S1", 60, SCOTTIE, 320, 256, 9.0, 1.5, 138.240, 0},
        {"S2", "Scottie S2", 56, SCOTTIE, 320, 256, 9.0, 1.5, 88.064, 0},
        {"SDX", "Scottie DX", 76, SCOTTIE, 320, 256, 9.0, 1.5, 345.600, 0},
        {"R36", "Robot 36", 8, R36, 320, 240, 9.0, 3.0, 88.0, 44.0},
        {"R72", "Robot 72", 12, R72, 320, 240, 9.0, 3.0, 138.0, 69.0},
        {"R24", "Robot 24", 4, R72, 320, 120, 9.0, 3.0, 88.0, 44.0},
        {"R24v6", "Robot 24", 6, R72, 320, 120, 9.0, 3.0, 88.0, 44.0},   // ★ a Robot 24 whose VIS reads 6 (bit 1 wrong, VIS 4's parity)
        {"R8BW", "Robot 8 B/W", 2, BW, 320, 120, 10.0, 0, 56.6667, 0},   // ★ Handbook table 4.1: 900 lpm, 10 ms sync
        {"R12BW", "Robot 12 B/W", 6, BW, 320, 120, 7.0, 0, 93.0, 0},
        {"R24BW", "Robot 24 B/W", 10, BW, 320, 240, 7.0, 0, 93.0, 0},
        {"PD50", "PD-50", 93, PD, 320, 256, 20.0, 2.08, 91.520, 0},
        {"PD90", "PD-90", 99, PD, 320, 256, 20.0, 2.08, 170.240, 0},
        {"PD120", "PD-120", 95, PD, 640, 496, 20.0, 2.08, 121.600, 0},
        {"PD160", "PD-160", 98, PD, 512, 400, 20.0, 2.08, 195.584, 0},
        {"PD180", "PD-180", 96, PD, 640, 496, 20.0, 2.08, 183.040, 0},
        {"PD240", "PD-240", 97, PD, 640, 496, 20.0, 2.08, 244.480, 0},
        {"PD290", "PD-290", 94, PD, 800, 616, 20.0, 2.08, 228.800, 0},
        {"P3", "Pasokon P3", 113, PASOKON, 640, 496, 5.208, 1.042, 133.333, 0},
        {"P5", "Pasokon P5", 114, PASOKON, 640, 496, 7.813, 1.563, 200.000, 0},
        {"P7", "Pasokon P7", 115, PASOKON, 640, 496, 10.417, 2.083, 266.666, 0},
        {"SC2-180", "Wraase SC-2 180", 55, WRAASE, 320, 256, 5.5225, 0.5, 235.0, 235.0},
        {"SC2-120", "Wraase SC-2 120", 63, WRAASE, 320, 256, 5.5225, 0.5, 117.3769, 234.7538},   // ★ Handbook table 4.7: 126.175 lpm, R:G:B 2:4:2
    };
    return m;
}
inline const ModeDef* defOf(const std::string& t) { for (auto& d : modes()) if (t == d.tag) return &d; return nullptr; }

struct Seg { double f, dur; };   // f = 0: silence (the noise carries on)
inline double lumHz(double v) { return 1500.0 + v * 3.1372549; }
// BT.601 studio range (Barber, Appendix B).
inline void yuv(const uint8_t* p, double& Y, double& U, double& V) {
    const double R = p[0], G = p[1], B = p[2];
    Y = 16.0  + ( 65.738*R + 129.057*G +  25.064*B) / 256.0;
    U = 128.0 + (-37.945*R -  74.494*G + 112.439*B) / 256.0;
    V = 128.0 + (112.439*R -  94.154*G -  18.285*B) / 256.0;
}
/** The calibration header and VIS (Barber): leader, break, leader, start bit, 7 bits LSB first + even parity, stop bit. */
inline void header(std::vector<Seg>& s, int vis, int forceParity = -1, double stop = 0.030) {
    auto add = [&](double f, double d) { s.push_back({f, d}); };
    add(1900, 0.300); add(1200, 0.010); add(1900, 0.300); add(1200, 0.030);
    int par = 0;
    for (int b = 0; b < 7; b++) { const int bit = (vis >> b) & 1; par ^= bit; add(bit ? 1100 : 1300, 0.030); }
    if (forceParity >= 0) par = forceParity;
    add(par ? 1100 : 1300, 0.030); add(1200, stop);
}
constexpr int kHeaderSegs = 13;
/** The picture (after the header). Segment counts per line are fixed per mode, so a caller can cut whole lines. */
inline std::vector<Seg> picture(const ModeDef& d, const Img& c) {
    std::vector<Seg> s; auto add = [&](double f, double ms) { s.push_back({f, ms * 1e-3}); };
    const int W = c.W, H = c.H;
    auto chan = [&](int y, int ch, double scanMs) { for (int x = 0; x < W; x++) add(lumHz(c.px(x, y)[ch]), scanMs / W); };
    auto yrow = [&](int y, double scanMs) { for (int x = 0; x < W; x++) { double Y, U, V; yuv(c.px(x, y), Y, U, V); add(lumHz(Y), scanMs / W); } };
    switch (d.fam) {
    case MARTIN:
        for (int y = 0; y < H; y++) {
            add(1200, d.sync); add(1500, d.porch);
            chan(y, 1, d.scan); add(1500, 0.572); chan(y, 2, d.scan); add(1500, 0.572); chan(y, 0, d.scan); add(1500, 0.572);
        }
        break;
    case SCOTTIE:
        add(1200, 9.0);   // the one "starting" sync pulse
        for (int y = 0; y < H; y++) {
            add(1500, 1.5); chan(y, 1, d.scan); add(1500, 1.5); chan(y, 2, d.scan);
            add(1200, 9.0); add(1500, 1.5); chan(y, 0, d.scan);
        }
        break;
    case R36:
        for (int y = 0; y < H; y++) {
            add(1200, 9.0); add(1500, 3.0); yrow(y, d.scan);
            add((y & 1) ? 2300 : 1500, 4.5); add(1900, 1.5);
            for (int x = 0; x < W; x += 2) {
                double Y, U0, V0, U1, V1; yuv(c.px(x, y), Y, U0, V0); yuv(c.px(x+1, y), Y, U1, V1);
                add(lumHz((y & 1) ? (U0+U1)/2 : (V0+V1)/2), d.scan2 / (W / 2));
            }
        }
        break;
    case R72:   // Robot 72 and Robot 24: Y, sep 1500 + porch 1900, R-Y, sep 2300 + porch 1500, B-Y
        for (int y = 0; y < H; y++) {
            add(1200, 9.0); add(1500, 3.0); yrow(y, d.scan);
            add(1500, 4.5); add(1900, 1.5);
            for (int x = 0; x < W; x += 2) { double Y, U0, V0, U1, V1; yuv(c.px(x, y), Y, U0, V0); yuv(c.px(x+1, y), Y, U1, V1); add(lumHz((V0+V1)/2), d.scan2 / (W / 2)); }
            add(2300, 4.5); add(1500, 1.5);
            for (int x = 0; x < W; x += 2) { double Y, U0, V0, U1, V1; yuv(c.px(x, y), Y, U0, V0); yuv(c.px(x+1, y), Y, U1, V1); add(lumHz((U0+U1)/2), d.scan2 / (W / 2)); }
        }
        break;
    case BW:
        for (int y = 0; y < H; y++) { add(1200, d.sync); yrow(y, d.scan); }
        break;
    case PD:
        for (int y = 0; y + 1 < H; y += 2) {
            add(1200, d.sync); add(1500, d.porch);
            double Y, U, V, Y2, U2, V2;
            yrow(y, d.scan);
            for (int x = 0; x < W; x++) { yuv(c.px(x, y), Y, U, V); yuv(c.px(x, y+1), Y2, U2, V2); add(lumHz((V+V2)/2), d.scan / W); }
            for (int x = 0; x < W; x++) { yuv(c.px(x, y), Y, U, V); yuv(c.px(x, y+1), Y2, U2, V2); add(lumHz((U+U2)/2), d.scan / W); }
            yrow(y + 1, d.scan);
        }
        break;
    case PASOKON:
        for (int y = 0; y < H; y++) {
            add(1200, d.sync); add(1500, d.porch);
            chan(y, 0, d.scan); add(1500, d.porch); chan(y, 1, d.scan); add(1500, d.porch); chan(y, 2, d.scan); add(1500, d.porch);
        }
        break;
    case WRAASE:
        for (int y = 0; y < H; y++) { add(1200, d.sync); add(1500, d.porch); chan(y, 0, d.scan); chan(y, 1, d.scan2); chan(y, 2, d.scan); }
        break;
    }
    return s;
}
/** Segments per transmitted line (one sync period) — to cut a transmission at a line's start. Scottie's starting
 *  pulse is one extra segment before the first. */
inline size_t segsPerLine(const ModeDef& d) {
    const size_t W = (size_t)d.W;
    switch (d.fam) {
    case MARTIN: return 3 * W + 5;
    case SCOTTIE: return 3 * W + 5;
    case R36: return W + W / 2 + 4;
    case R72: return W + W + 6;
    case BW: return W + 1;
    case PD: return 4 * W + 2;
    case PASOKON: return 3 * W + 5;
    case WRAASE: return 3 * W + 2;
    }
    return 0;
}
inline std::vector<Seg> transmission(const ModeDef& d, const Img& c, double stop = 0.030) {
    std::vector<Seg> s;
    header(s, d.vis, !std::strcmp(d.tag, "R24v6") ? 1 : -1, stop);
    const auto p = picture(d, c);
    s.insert(s.end(), p.begin(), p.end());
    return s;
}

// ── The channel ──────────────────────────────────────────────────────────────────────────────
/** Band-limited noise: white through a 300–2700 Hz windowed-sinc band-pass, scaled so its power IN 2500 Hz is `pn`. */
inline std::vector<double> bandNoise(size_t n, double pn, std::mt19937& rng, double fs) {
    const int T = 129; std::vector<double> h(T);
    const double f1 = 300 / fs, f2 = 2700 / fs;
    for (int i = 0; i < T; i++) {
        const double k = i - (T - 1) / 2.0;
        const double w = 0.42 - 0.5*std::cos(2*M_PI*i/(T-1)) + 0.08*std::cos(4*M_PI*i/(T-1));
        h[i] = (k == 0 ? 2*(f2 - f1) : (std::sin(2*M_PI*f2*k) - std::sin(2*M_PI*f1*k)) / (M_PI*k)) * w;
    }
    const double sig = std::sqrt(pn / 2500.0 * (fs / 2.0));
    std::normal_distribution<double> g(0.0, sig);
    std::vector<double> w(n + T), o(n);
    for (auto& v : w) v = g(rng);
    for (size_t i = 0; i < n; i++) { double a = 0; for (int k = 0; k < T; k++) a += h[k] * w[i + k]; o[i] = a; }
    return o;
}
/** One Watterson path gain: complex Gaussian, Gaussian-ish Doppler spectrum `spreadHz`, unit power. */
inline std::vector<std::complex<double>> fadeGain(size_t n, double spreadHz, std::mt19937& rng, double fs) {
    const int dec = 120; const size_t m = n / dec + 4;
    std::normal_distribution<double> g(0.0, 1.0);
    const double a = std::exp(-2*M_PI*spreadHz / (fs / dec));
    std::vector<std::complex<double>> c(m); std::complex<double> s1 = 0, s2 = 0;
    for (int i = 0; i < 2000; i++) { s1 = a*s1 + (1-a)*std::complex<double>(g(rng), g(rng)); s2 = a*s2 + (1-a)*s1; }
    double p = 0;
    for (size_t i = 0; i < m; i++) { s1 = a*s1 + (1-a)*std::complex<double>(g(rng), g(rng)); s2 = a*s2 + (1-a)*s1; c[i] = s2; p += std::norm(s2); }
    p /= m; for (auto& v : c) v /= std::sqrt(p);
    std::vector<std::complex<double>> o(n);
    for (size_t i = 0; i < n; i++) { const size_t k = i / dec; const double f = (double)(i % dec) / dec; o[i] = c[k]*(1-f) + c[k+1]*f; }
    return o;
}
struct Channel { double fs = 12000, ppm = 0, snrDb = 99, shiftHz = 0, pre = 1.0, post = 3.0; bool fade = false; unsigned seed = 1; };
/** The transmission through the channel, as int16 at ch.fs. */
inline std::vector<int16_t> transmit(const std::vector<Seg>& sc, const Channel& ch) {
    std::mt19937 rng(ch.seed);
    const double fs = ch.fs, k = 1.0 + ch.ppm * 1e-6;
    double total = 0; for (auto& g : sc) total += g.dur;
    const size_t N0 = (size_t)(ch.pre * fs), N = (size_t)(total / k * fs), N1 = (size_t)(ch.post * fs);
    std::vector<double> ph(N0 + N + N1, 0.0); std::vector<uint8_t> on(ph.size(), 0);
    double p = 0, segEnd = sc[0].dur; size_t si = 0;
    for (size_t i = 0; i < N; i++) {
        const double tau = (double)i / fs * k;
        while (si + 1 < sc.size() && tau >= segEnd) { si++; segEnd += sc[si].dur; }
        if (sc[si].f > 0) p += 2.0 * M_PI * (sc[si].f * k + ch.shiftHz) / fs;
        if (p > 2*M_PI) p -= 2*M_PI;
        ph[N0 + i] = p; on[N0 + i] = sc[si].f > 0;
    }
    std::vector<double> x(ph.size(), 0.0);
    if (!ch.fade) { for (size_t i = 0; i < x.size(); i++) if (on[i]) x[i] = std::sin(ph[i]); }
    else {
        const auto g1 = fadeGain(x.size(), 0.5, rng, fs), g2 = fadeGain(x.size(), 0.5, rng, fs);
        const size_t D = (size_t)(1e-3 * fs);
        for (size_t i = 0; i < x.size(); i++) {
            std::complex<double> s = 0;
            if (on[i]) s += g1[i] * std::polar(1.0, ph[i]);
            if (i >= D && on[i - D]) s += g2[i] * std::polar(1.0, ph[i - D]);
            x[i] = std::imag(s) / std::sqrt(2.0);
        }
    }
    std::vector<int16_t> o(x.size());
    if (ch.snrDb < 90) {
        const auto nz = bandNoise(x.size(), 0.5 / std::pow(10.0, ch.snrDb / 10.0), rng, fs);
        for (size_t i = 0; i < x.size(); i++) x[i] += nz[i];
    }
    for (size_t i = 0; i < x.size(); i++) { const double v = x[i] * 6000.0; o[i] = (int16_t)std::max(-32767.0, std::min(32767.0, v)); }
    return o;
}

// ── Scoring ──────────────────────────────────────────────────────────────────────────────────
inline double luma(const uint8_t* p) { return 0.299*p[0] + 0.587*p[1] + 0.114*p[2]; }
struct Score {
    double rmse = NAN, psnr = NAN, ssim = NAN, streak = NAN; int dx = 0, dy = 0;
    double slant = NAN, offset = NAN; int edgeRows = 0;   // the bar edge (card only): px over the frame, px at mid-bars
};
/** RMSE / PSNR (RGB) and SSIM (luma, 8×8 on a 4-px grid, Wang et al. 2004) against the truth after the best integer
 *  alignment (±16 px, ±2 rows); STREAK = the error's horizontal correlation at 3 px (speckle ~0, smear ~1). With
 *  `cardEdges`, the green 255→0 edge at x = W/2 is found on every bar row to a fraction of a pixel and fitted by least
 *  squares: `slant` = its lean over the whole frame (px), `offset` = where it sits at mid-bars against the truth. */
inline Score score(const Img& t, const std::vector<uint8_t>& d, bool cardEdges, int barRows = -1) {
    Score s; const int W = t.W, H = t.H;
    std::vector<double> lt(W*H), ld(W*H);
    for (int i = 0; i < W*H; i++) { lt[i] = luma(&t.rgb[i*3]); ld[i] = luma(&d[i*3]); }
    double best = 1e300; const int M = 16;
    for (int dy = -2; dy <= 2; dy++) for (int dx = -M; dx <= M; dx++) {
        double e = 0; int n = 0;
        for (int y = 4; y < H - 4; y += 2) for (int x = M; x < W - M; x += 2) { const double v = ld[(y+dy)*W + x+dx] - lt[y*W + x]; e += v*v; n++; }
        if (e / n < best) { best = e / n; s.dx = dx; s.dy = dy; }
    }
    double se = 0; int n = 0;
    std::vector<double> err(W*H, 0.0); std::vector<uint8_t> in(W*H, 0);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        const int xx = x + s.dx, yy = y + s.dy; if (xx < 0 || yy < 0 || xx >= W || yy >= H) continue;
        for (int c = 0; c < 3; c++) { const double v = (double)d[((size_t)yy*W + xx)*3 + c] - t.rgb[((size_t)y*W + x)*3 + c]; se += v*v; n++; }
        err[y*W + x] = ld[yy*W + xx] - lt[y*W + x]; in[y*W + x] = 1;
    }
    s.rmse = std::sqrt(se / std::max(1, n));
    s.psnr = 20.0 * std::log10(255.0 / std::max(1e-3, s.rmse));
    const double C1 = 6.5025, C2 = 58.5225; double ss = 0; int nw = 0;
    for (int y = 0; y + 8 <= H; y += 4) for (int x = 0; x + 8 <= W; x += 4) {
        double ma = 0, mb = 0, va = 0, vb = 0, cv = 0; int k = 0; bool okw = true;
        for (int j = 0; j < 8 && okw; j++) for (int i = 0; i < 8; i++) {
            const int xx = x + i + s.dx, yy = y + j + s.dy; if (xx < 0 || yy < 0 || xx >= W || yy >= H) { okw = false; break; }
            const double a = lt[(y+j)*W + x+i], b = ld[yy*W + xx]; ma += a; mb += b; va += a*a; vb += b*b; cv += a*b; k++;
        }
        if (!okw) continue;
        ma /= k; mb /= k; va = va/k - ma*ma; vb = vb/k - mb*mb; cv = cv/k - ma*mb;
        ss += ((2*ma*mb + C1)*(2*cv + C2)) / ((ma*ma + mb*mb + C1)*(va + vb + C2)); nw++;
    }
    s.ssim = nw ? ss / nw : NAN;
    double sxy = 0, sxx = 0;
    for (int y = 0; y < H; y++) {
        double m = 0; int c = 0; for (int x = 0; x < W; x++) if (in[y*W + x]) { m += err[y*W + x]; c++; }
        if (c < 8) continue; m /= c;
        for (int x = 0; x + 3 < W; x++) if (in[y*W + x] && in[y*W + x + 3]) {
            const double a = err[y*W + x] - m, b = err[y*W + x + 3] - m; sxy += a*b; sxx += a*a;
        }
    }
    s.streak = sxx > 0 ? sxy / sxx : NAN;
    if (cardEdges) {
        if (barRows < 0) barRows = H / 2;
        std::vector<double> ys, xs;
        for (int y = 2; y < barRows - 2; y++) {
            const uint8_t* row = &d[(size_t)y*W*3];
            int lo = 255, hi = 0;
            for (int x = W/4; x < 3*W/4; x++) { lo = std::min<int>(lo, row[x*3+1]); hi = std::max<int>(hi, row[x*3+1]); }
            if (hi - lo < 100) continue;
            const double th = (hi + lo) / 2.0;
            for (int x = W/4; x < 3*W/4 - 1; x++) {
                const double a = row[x*3+1], b = row[(x+1)*3+1];
                if (a >= th && b < th) { ys.push_back(y); xs.push_back(x + (a - th) / (a - b)); break; }
            }
        }
        s.edgeRows = (int)ys.size();
        if (s.edgeRows >= std::max(8, barRows / 3)) {
            // robust: least squares, then again without the rows more than 3 px from the first fit
            for (int pass = 0; pass < 2; pass++) {
                double sy=0, sx=0, syy=0, sxy2=0, nn=0;
                for (size_t i = 0; i < ys.size(); i++) {
                    if (pass && std::fabs(xs[i] - (s.offset + W/2 - 0.5 + s.slant / H * (ys[i] - barRows/2.0))) > 3.0) continue;
                    sy += ys[i]; sx += xs[i]; syy += ys[i]*ys[i]; sxy2 += ys[i]*xs[i]; nn++;
                }
                if (nn < 4) break;
                const double b = (nn*sxy2 - sy*sx) / (nn*syy - sy*sy), a = (sx - b*sy) / nn;
                s.slant = b * H; s.offset = a + b * (barRows / 2.0) - (W/2 - 0.5);
            }
        }
    }
    return s;
}

} // namespace sstvsynth
