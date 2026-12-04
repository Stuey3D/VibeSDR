// test-wefax-clean.cpp — b101 WEFAX's clean-up after the radar canceller (vibe_wefax_clean.h): the FM tracking filter and
// chart mode (Stuart 12-04). Silent.
//
//   test-wefax-clean              synthetic:
//     • a test chart (paper, 1–4 px strokes, 1- and 2-px line pairs, horizontal rules, a grey wedge) FM-modulated as WEFAX
//       on 12 kS/s analytic audio, through noise at several CNRs, then TapAudio → the shipping WefaxDecoder — with and
//       without the TRACKING FILTER: the picture's error against the noiseless decode (dB), its paper noise, and the
//       line pairs' modulation (sharpness, against the noiseless decode's); a clean signal: never engaged, untouched;
//     • CHART MODE on the decoded picture: speckle and error against the truth, greyscale imagery left alone, the off
//       switch bit-identical;
//     • CPU.
//   test-wefax-clean --png IN.png… OUTDIR    (PNGs converted to PGM by the caller: --pgm IN.pgm OUT.pgm)
//     chart mode on a saved chart (image-domain: the gallery's weak Tokyo / Guangzhou / Bangkok charts).
#include "vibe_hf_iq.h"
#include "vibe_wefax_clean.h"
#include "decoders/radiofax.h"
#include "vibedsp/vibedsp.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace vibe;
using cf = std::complex<float>;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }
static std::string f1(double v) { char b[32]; std::snprintf(b, sizeof b, "%.1f", v); return b; }
static double cpuNow() { timespec t{}; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

static const int W = 1809, LPM = 120;
/** The test chart, grey 0 … 1 (row-major, H × W). */
static std::vector<float> testChart(int H, bool grey = false) {
    std::vector<float> g((size_t)H * W, 1.0f);
    for (int y = 0; y < H; ++y) {
        float* r = &g[(size_t)y * W];
        if (grey) {   // imagery: smooth blobs of every shade
            for (int x = 0; x < W; ++x) r[x] = 0.5f + 0.45f * std::sin(x * 0.006f + y * 0.05f) * std::cos(x * 0.0021f - y * 0.031f);
            continue;
        }
        for (int c = 40, k = 0; c < 1150; c += 70, ++k) { const int wd = 1 + k % 4; for (int x = c; x < c + wd; ++x) r[x] = 0.0f; }   // strokes
        for (int x = 1200; x < 1400; ++x) r[x] = ((x - 1200) & 1) ? 1.0f : 0.0f;                           // 1-px pairs
        for (int x = 1400; x < 1600; ++x) r[x] = (((x - 1400) >> 1) & 1) ? 1.0f : 0.0f;                    // 2-px pairs
        for (int x = 1620; x < 1800; ++x) r[x] = (float)(x - 1620) / 180.0f;                               // grey wedge
        if (y % 25 == 12) for (int x = 0; x < 1150; ++x) r[x] = 0.0f;                                     // rules
        if (y % 25 >= 16 && y % 25 <= 22) for (int x = 1000; x < 1040; ++x) r[x] = 0.0f;                  // a black block: two edges
        const int cx = 600, cy = 60; const double rad = 40 + (y % 200 > 100 ? 0 : 0);
        for (int x = 0; x < 1150; ++x) { const double d = std::hypot(x - cx, (y - cy) * 3.0); if (std::fabs(d - rad * 4) < 1.2) r[x] = 0.0f; }   // a curve
    }
    return g;
}
/** WEFAX as analytic audio at 12 kS/s: grey → 1500 … 2300 Hz, 3618 px/s; plus complex noise for `cnrDb` in 3 kHz. */
static std::vector<cf> modulate(const std::vector<float>& g, int H, double cnrDb, unsigned seed, double fs = 12000.0) {
    const double pxRate = (double)LPM / 60.0 * W, dur = H * 60.0 / LPM;
    const size_t N = (size_t)(dur * fs);
    std::vector<cf> z(N);
    std::mt19937 rng(seed); std::normal_distribution<double> nd(0, 1);
    const double a = 0.25, nsd = std::isfinite(cnrDb) ? a / std::sqrt(std::pow(10.0, cnrDb / 10.0) * 3000.0 / fs) / std::sqrt(2.0) : 0.0;
    double ph = 0;
    for (size_t i = 0; i < N; ++i) {
        const double t = i / fs; const size_t px = (size_t)(t * pxRate);
        const float v = px < g.size() ? g[px] : 1.0f;
        ph += 2 * M_PI * (1500.0 + 800.0 * v) / fs;
        if (ph > M_PI) ph -= 2 * M_PI;
        z[i] = cf((float)(a * std::cos(ph) + nsd * nd(rng)), (float)(a * std::sin(ph) + nsd * nd(rng)));
    }
    return z;
}
/** z → [tracker] → TapAudio → WefaxDecoder (free-running, no phasing): the lines, H × W. */
struct Dec { std::vector<uint8_t> img; int lines = 0; bool engaged = false; double cnr = 99, cpu = 0; };
static Dec decode(std::vector<cf> z, int H, FmTracker::Mode tm) {
    Dec d; d.img.assign((size_t)H * W, 255);
    FmTracker tr; tr.setMode(tm);
    TapAudio ta; ta.setForMode(false, 0);
    WefaxDecoder::Config c; c.usePhasing = false; c.autoStart = false; c.autoStop = false; c.lpm = LPM; c.imageWidth = W;
    WefaxDecoder wd(48000, c);
    wd.onLine = [&](uint32_t ln, uint32_t w, const uint8_t* px) { if ((int)ln < H && w == (uint32_t)W) { std::memcpy(&d.img[(size_t)ln * W], px, W); d.lines = std::max(d.lines, (int)ln + 1); } };
    std::vector<float> au; std::vector<int16_t> pcm;
    for (size_t i = 0; i < z.size(); i += 240) {
        const int n = (int)std::min<size_t>(240, z.size() - i);
        const double c0 = cpuNow(); tr.process(z.data() + i, n, 12000.0); d.cpu += cpuNow() - c0;
        d.engaged |= tr.engaged();
        ta.process(z.data() + i, n, au);
        pcm.resize(au.size());
        for (size_t k = 0; k < au.size(); ++k) pcm[k] = (int16_t)std::max(-32767.0f, std::min(32767.0f, au[k] * 32767.0f));
        wd.process(pcm.data(), (int)pcm.size());
    }
    d.cnr = tr.cnrDb();
    return d;
}
/** Error (dB) of `b` against `a` over lines [y0, y1): 10 log10(mse / 255²) — and the best horizontal shift ±4 px. */
static double errDb(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, int y0, int y1, int x0 = 0, int x1 = W) {
    double best = 1e30;
    for (int s = -8; s <= 8; ++s) {
        double e = 0; size_t n = 0;
        for (int y = y0; y < y1; ++y) for (int x = std::max(x0, 8); x < std::min(x1, W - 8); ++x) {
            const double d = (double)a[(size_t)y * W + x] - b[(size_t)y * W + x + s]; e += d * d; ++n; }
        best = std::min(best, e / n);
    }
    return 10 * std::log10(best / (255.0 * 255.0) + 1e-12);
}
/** SHARPNESS: the detail's contrast that survives — the neighbour differences of `img` projected on the noiseless decode's
 *  (signed, so noise averages out instead of adding), as a % of the noiseless decode's own, over columns [x0, x1). The
 *  best horizontal shift ±8 px (the tracker's 16-sample delay is ~5 px). */
static double sharp(const std::vector<uint8_t>& ref, const std::vector<uint8_t>& img, int y0, int y1, int x0, int x1, int step) {
    double best = -1e30;
    for (int sft = -8; sft <= 8; ++sft) {
        double num = 0, den = 0;
        for (int y = y0; y < y1; ++y) for (int x = x0; x + step < x1; ++x) {
            const double r = (double)ref[(size_t)y * W + x] - ref[(size_t)y * W + x + step];
            const double v = (double)img[(size_t)y * W + x + sft] - img[(size_t)y * W + x + step + sft];
            num += r * v; den += r * r; }
        if (den > 0) best = std::max(best, 100.0 * num / den);
    }
    return best;
}
/** EDGE RISE (pixels, 10 → 90 %): the black block's two edges in the mean profile of its lines (best of a ±8 px shift). */
static double edgeRise(const std::vector<uint8_t>& img, int y0, int y1) {
    std::vector<double> prof(W, 0); int n = 0;
    for (int y = y0; y < y1; ++y) { if (y % 25 < 16 || y % 25 > 22) continue; ++n; for (int x = 0; x < W; ++x) prof[x] += img[(size_t)y * W + x]; }
    if (!n) return -1; for (auto& v : prof) v /= n;
    double lo = 1e9, hi = 0; for (int x = 960; x < 1080; ++x) { lo = std::min(lo, prof[x]); hi = std::max(hi, prof[x]); }
    const double t10 = lo + 0.1 * (hi - lo), t90 = lo + 0.9 * (hi - lo);
    auto cross = [&](int from, int to, double t) { const int st = to > from ? 1 : -1; for (int x = from; x != to; x += st) if ((prof[x] - t) * (prof[x + st] - t) <= 0)
        return x + (t - prof[x]) / (prof[x + st] - prof[x]) * st; return (double)from; };
    // the falling edge (paper → ink) on the left, the rising one on the right
    int mid = 960; for (int x = 960; x < 1080; ++x) if (prof[x] < prof[mid]) mid = x;
    const double fall = std::fabs(cross(mid, 950, t90) - cross(mid, 950, t10)), rise = std::fabs(cross(mid, 1090, t90) - cross(mid, 1090, t10));
    return 0.5 * (fall + rise);
}
/** Paper noise: the std of the picture over a plain stretch of paper. */
static double paperNoise(const std::vector<uint8_t>& img, int y0, int y1) {
    double s = 0, s2 = 0; size_t n = 0;
    for (int y = y0; y < y1; ++y) { if (y % 25 == 12 || y % 25 == 11 || y % 25 == 13) continue;
        for (int x = 1160; x < 1195; ++x) { const double v = img[(size_t)y * W + x]; s += v; s2 += v * v; ++n; } }
    const double m = s / n; return std::sqrt(std::max(0.0, s2 / n - m * m));
}

static void trackerSynthetic() {
    std::printf("── the FM tracking filter: a test chart through noise, TapAudio and the shipping decoder\n");
    const int H = 60;
    const auto g = testChart(H);
    const Dec ref = decode(modulate(g, H, INFINITY, 1), H, FmTracker::Off);
    const int y0 = 6, y1 = H - 4;
    { // a clean signal through AUTO: never engaged, and the output is the input 16 samples later, bit for bit
      auto z = modulate(g, H, INFINITY, 1); const auto in = z;
      FmTracker t; t.setMode(FmTracker::Auto); bool eng = false;
      for (size_t i = 0; i < z.size(); i += 240) { t.process(z.data() + i, (int)std::min<size_t>(240, z.size() - i), 12000.0); eng |= t.engaged(); }
      ok(!eng && std::memcmp(z.data(), in.data(), sizeof(cf) * z.size()) == 0,
         "a clean signal: AUTO never engages — the output is the input, bit for bit (no delay standing by)"); }
    std::printf("   edge rise (10–90 %%), noiseless: %.2f px\n", edgeRise(ref.img, y0, y1));
    std::printf("   CNR(3 kHz)   err off   err on    paper σ off/on   sharpness %% 1-px off/on   2-px off/on   strokes off/on   edge px off/on  engaged  est.CNR\n");
    double gain8 = 0, sk8 = 0;
    for (double cnr : { 20.0, 12.0, 8.0, 5.0, 3.0 }) {
        const auto z = modulate(g, H, cnr, 7);
        const Dec a = decode(z, H, FmTracker::Off), b = decode(z, H, FmTracker::Auto), c = decode(z, H, FmTracker::On);
        const double ea = errDb(ref.img, a.img, y0, y1), eb = errDb(ref.img, b.img, y0, y1), ec = errDb(ref.img, c.img, y0, y1);
        const double s2a = sharp(ref.img, a.img, y0, y1, 1405, 1595, 2), s2c = sharp(ref.img, c.img, y0, y1, 1405, 1595, 2);
        const double ska = sharp(ref.img, a.img, y0, y1, 30, 1150, 1), skc = sharp(ref.img, c.img, y0, y1, 30, 1150, 1);
        std::printf("   %5.1f dB    %6.1f   %6.1f (on %6.1f)   %5.1f / %5.1f        %5.1f / %5.1f        %5.1f / %5.1f   %5.1f / %5.1f   %4.2f / %4.2f    %s     %5.1f\n", cnr, ea, eb, ec,
                    paperNoise(a.img, y0, y1), paperNoise(c.img, y0, y1), sharp(ref.img, a.img, y0, y1, 1205, 1395, 1), sharp(ref.img, c.img, y0, y1, 1205, 1395, 1),
                    s2a, s2c, ska, skc, edgeRise(a.img, y0, y1), edgeRise(c.img, y0, y1), b.engaged ? "yes" : "no ", b.cnr);
        if (cnr == 8.0) { gain8 = ea - ec; sk8 = skc - ska; }
    }
    ok(gain8 > 1.5, "8 dB CNR: the picture's error falls by " + f1(gain8) + " dB with the tracker (> 1.5)");
    ok(sk8 > -5.0, "8 dB CNR: the strokes keep their sharpness (" + f1(sk8) + " points, > −5)");
}

static void chartModeSynthetic() {
    std::printf("── chart mode: line-aware denoise + soft threshold, on a decoded noisy chart\n");
    const int H = 240;
    const auto g = testChart(H);
    std::vector<uint8_t> truth((size_t)H * W);
    for (size_t i = 0; i < truth.size(); ++i) truth[i] = (uint8_t)std::lround(g[i] * 255);
    std::mt19937 rng(3); std::normal_distribution<double> nd(0, 1);
    for (double sigma : { 40.0, 70.0, 100.0 }) {
        std::vector<uint8_t> noisy(truth.size());
        for (size_t i = 0; i < truth.size(); ++i) noisy[i] = (uint8_t)std::max(0.0, std::min(255.0, truth[i] + sigma * nd(rng)));
        ChartMode cm; cm.setMode(ChartMode::Auto);
        std::vector<uint8_t> out(truth.size(), 128);
        cm.emit = [&](uint32_t ln, uint32_t w, const uint8_t* px) { if ((int)ln < H) std::memcpy(&out[(size_t)ln * W], px, w); };
        for (int y = 0; y < H; ++y) cm.push((uint32_t)y, W, &noisy[(size_t)y * W]);
        cm.flush();
        // speckle: isolated dark pixels (dark with no dark 8-neighbour) on the paper, and stroke pixels lost
        auto speck = [&](const std::vector<uint8_t>& im) { int n = 0; for (int y = 61; y < H - 1; ++y) for (int x = 1; x < 1150; ++x) {
            if (im[(size_t)y * W + x] >= 128) continue; bool alone = true;
            for (int dy = -1; dy <= 1 && alone; ++dy) for (int dx = -1; dx <= 1; ++dx) if ((dy || dx) && im[(size_t)(y + dy) * W + x + dx] < 128) { alone = false; break; }
            n += alone; } return n; };
        auto lost = [&](const std::vector<uint8_t>& im) { int n = 0, t = 0; for (int y = 61; y < H; ++y) for (int x = 0; x < 1150; ++x) if (truth[(size_t)y * W + x] < 128) { ++t; n += im[(size_t)y * W + x] >= 128; } return 100.0 * n / std::max(1, t); };
        std::vector<uint8_t> naive(noisy.size()); for (size_t i = 0; i < noisy.size(); ++i) naive[i] = noisy[i] < 128 ? 0 : 255;
        std::printf("   grain σ %3.0f: chart mode %s (paper %.2f, grain %.0f) — isolated specks: grey-as-is threshold %d, plain threshold %d, chart mode %d; "
                    "ink lost: plain %.1f %%, chart mode %.1f %%\n", sigma, cm.engaged() ? "ON " : "off", cm.paperShare_, cm.grain_, speck(noisy), speck(naive), speck(out),
                    lost(naive), lost(out));
        if (sigma == 70.0) ok(cm.engaged() && speck(out) < speck(naive) / 4 && lost(out) < lost(naive) + 15, "grain σ 70: engaged, specks ≤ a quarter of a plain threshold's, ink kept");
    }
    { // a CLEAN line chart: its paper is flat — chart mode stays off and every line is exactly as it came
      ChartMode cm; cm.setMode(ChartMode::Auto);
      std::vector<uint8_t> out(truth.size(), 0);
      cm.emit = [&](uint32_t ln, uint32_t w, const uint8_t* px) { std::memcpy(&out[(size_t)ln * W], px, w); };
      for (int y = 0; y < H; ++y) cm.push((uint32_t)y, W, &truth[(size_t)y * W]);
      cm.flush();
      ok(!cm.engaged() && out == truth, "a clean line chart: chart mode stays off (grain " + f1(cm.grain_) + "), bit-identical"); }
    { const auto gg = testChart(H, true);
      std::vector<uint8_t> img(gg.size()); for (size_t i = 0; i < gg.size(); ++i) img[i] = (uint8_t)std::lround(gg[i] * 255);
      ChartMode cm; cm.setMode(ChartMode::Auto);
      std::vector<uint8_t> out(img.size(), 0);
      cm.emit = [&](uint32_t ln, uint32_t w, const uint8_t* px) { std::memcpy(&out[(size_t)ln * W], px, w); };
      for (int y = 0; y < H; ++y) cm.push((uint32_t)y, W, &img[(size_t)y * W]);
      cm.flush();
      ok(!cm.engaged() && out == img, "greyscale imagery: chart mode stays off, every shade kept (bit-identical)"); }
    { const auto gg = testChart(40);
      std::vector<uint8_t> img(gg.size()); for (size_t i = 0; i < gg.size(); ++i) img[i] = (uint8_t)std::lround(gg[i] * 255);
      ChartMode cm; cm.setMode(ChartMode::Off);
      std::vector<uint8_t> out(img.size(), 0);
      cm.emit = [&](uint32_t ln, uint32_t w, const uint8_t* px) { std::memcpy(&out[(size_t)ln * W], px, w); };
      for (int y = 0; y < 40; ++y) cm.push((uint32_t)y, W, &img[(size_t)y * W]);
      ok(out == img, "chart mode OFF: every line out at once, bit-identical"); }
}

static void cpu() {
    std::printf("── CPU (this machine)\n");
    const int H = 60;
    const auto z = modulate(testChart(H), H, 6.0, 9);
    FmTracker tr; tr.setMode(FmTracker::On);
    std::vector<cf> y = z;
    const double c0 = cpuNow();
    for (size_t i = 0; i < y.size(); i += 240) tr.process(y.data() + i, (int)std::min<size_t>(240, y.size() - i), 12000.0);
    const double on = cpuNow() - c0;
    FmTracker sb; sb.setMode(FmTracker::Auto);
    const auto zc = modulate(testChart(H), H, INFINITY, 9); y = zc;
    const double c1 = cpuNow();
    for (size_t i = 0; i < y.size(); i += 240) sb.process(y.data() + i, (int)std::min<size_t>(240, y.size() - i), 12000.0);
    const double st = cpuNow() - c1;
    const double secs = H * 60.0 / LPM;
    ChartMode cm; cm.setMode(ChartMode::On); cm.emit = [](uint32_t, uint32_t, const uint8_t*) {};
    std::vector<uint8_t> line(W, 200);
    const double c2 = cpuNow();
    for (int k = 0; k < 2000; ++k) cm.push((uint32_t)k, W, line.data());
    const double cmS = cpuNow() - c2;
    std::printf("   tracker at 12 kS/s: engaged %.4f %% of a core, standing by %.4f %%; chart mode %.4f %% (2 lines a second)\n",
                100 * on / secs, 100 * st / secs, 100 * cmS / (2000 / 2.0));
}

static bool readPgm(const char* p, std::vector<uint8_t>& px, int& w, int& h) {
    FILE* f = std::fopen(p, "rb"); if (!f) return false;
    char m[3] = {0}; int mx = 0;
    if (std::fscanf(f, "%2s %d %d %d", m, &w, &h, &mx) != 4 || std::strcmp(m, "P5")) { std::fclose(f); return false; }
    std::fgetc(f); px.resize((size_t)w * h);
    const size_t r = std::fread(px.data(), 1, px.size(), f); std::fclose(f); return r == px.size();
}
// ── a REAL chart (raw IQ, 0 Hz = the USB dial) made weak with added noise: off vs on against its own clean decode ──
static std::vector<cf> readTap(const char* file, double t0, double t1, double shiftHz) {
    std::vector<cf> out;
    FILE* f = std::fopen(file, "rb"); if (!f) return out;
    // 48 kS/s IQ, the dial at 0 Hz → a 12 kS/s analytic stream (fax at +1500 … +2300): low-pass ±3.4 kHz, every 4th sample
    const int NT = 63; std::vector<float> h(NT); double sum = 0;
    for (int i = 0; i < NT; ++i) { const double m = i - (NT - 1) / 2.0, fc = 3400.0 / 48000.0;
        const double w = 0.42 - 0.5 * std::cos(2 * M_PI * i / (NT - 1)) + 0.08 * std::cos(4 * M_PI * i / (NT - 1));
        h[i] = (float)((m == 0 ? 2 * fc : std::sin(2 * M_PI * fc * m) / (M_PI * m)) * w); sum += h[i]; }
    for (auto& v : h) v /= (float)sum;
    std::fseek(f, (long)(t0 * 48000 * 2), SEEK_SET);
    std::vector<unsigned char> raw(48000 * 2); std::vector<cf> x; size_t done = 0; const size_t total = (size_t)((t1 - t0) * 48000);
    std::vector<cf> hist(NT, cf(0, 0)); size_t hp = 0, k = 0;
    while (done < total) {
        const size_t r = std::fread(raw.data(), 2, std::min<size_t>(48000, total - done), f); if (!r) break;
        for (size_t i = 0; i < r; ++i) {
            const double ph = 2 * M_PI * shiftHz * (double)(done + i) / 48000.0;   // the dial to 0 Hz (fax at +1500 … +2300)
            hist[hp] = cf((raw[2 * i] - 127.5f) / 127.5f, (raw[2 * i + 1] - 127.5f) / 127.5f) * cf((float)std::cos(ph), (float)std::sin(ph)); hp = (hp + 1) % NT;
            if (++k % 4) continue;
            cf acc(0, 0); for (int t = 0; t < NT; ++t) acc += hist[(hp + t) % NT] * h[(size_t)t];
            out.push_back(acc);
        }
        done += r;
    }
    std::fclose(f);
    return out;
}
static void writePgm(const std::string& p, const std::vector<uint8_t>& img, int h) {
    FILE* o = std::fopen(p.c_str(), "wb"); if (!o) return; std::fprintf(o, "P5\n%d %d\n255\n", W, h); std::fwrite(img.data(), 1, (size_t)W * h, o); std::fclose(o);
}
static int realIq(const char* file, double cnr, const std::string& outDir, double t0, double t1, double shiftHz) {
    auto z = readTap(file, t0, t1, shiftHz);
    if (z.empty()) { std::printf("not run — %s\n", file); return 3; }
    // the signal's own power in the fax band (it is strong: Northwood 4610 reads ~31 dB) → noise for `cnr` in 3 kHz
    double p = 0; for (auto& v : z) p += std::norm(v); p /= z.size();
    const double nsd = std::sqrt(p / std::pow(10.0, cnr / 10.0) * 12000.0 / 3000.0 / 2.0);
    std::mt19937 rng(11); std::normal_distribution<double> nd(0, 1);
    std::vector<cf> zn = z; for (auto& v : zn) v += cf((float)(nsd * nd(rng)), (float)(nsd * nd(rng)));
    const int H = (int)((t1 - t0) / 0.5);
    const Dec ref = decode(z, H, FmTracker::Off), a = decode(zn, H, FmTracker::Off), b = decode(zn, H, FmTracker::On);
    const int y0 = 4, y1 = std::max(y0 + 1, std::min(ref.lines, H) - 4);
    std::printf("%s, %.0f–%.0f s, noise added for %.1f dB CNR (3 kHz): error against the clean decode off %.1f dB, on %.1f dB (gain %.1f); "
                "sharpness (detail kept) off %.1f %%, on %.1f %%\n", file, t0, t1, cnr, errDb(ref.img, a.img, y0, y1), errDb(ref.img, b.img, y0, y1),
                errDb(ref.img, a.img, y0, y1) - errDb(ref.img, b.img, y0, y1), sharp(ref.img, a.img, y0, y1, 8, W - 9, 1), sharp(ref.img, b.img, y0, y1, 8, W - 9, 1));
    writePgm(outDir + "/clean.pgm", ref.img, H); writePgm(outDir + "/off.pgm", a.img, H); writePgm(outDir + "/on.pgm", b.img, H);
    return 0;
}

int main(int argc, char** argv) {
    if (argc >= 5 && !std::strcmp(argv[1], "--iq"))   // --iq FILE.cu8 CNRdB OUTDIR [t0 t1 [shiftHz: what moves the dial to 0 Hz]]
        return realIq(argv[2], std::atof(argv[3]), argv[4], argc > 5 ? std::atof(argv[5]) : 140, argc > 6 ? std::atof(argv[6]) : 440,
                      argc > 7 ? std::atof(argv[7]) : 0.0);
    if (argc >= 4 && !std::strcmp(argv[1], "--pgm")) {   // chart mode on a saved chart (image domain)
        std::vector<uint8_t> px; int w = 0, h = 0;
        if (!readPgm(argv[2], px, w, h)) { std::printf("cannot read %s\n", argv[2]); return 3; }
        ChartMode cm; cm.setMode(argc > 4 && !std::strcmp(argv[4], "on") ? ChartMode::On : ChartMode::Auto);
        std::vector<uint8_t> out(px.size(), 255);
        cm.emit = [&](uint32_t ln, uint32_t ww, const uint8_t* p) { if ((int)ln < h) std::memcpy(&out[(size_t)ln * w], p, ww); };
        for (int y = 0; y < h; ++y) cm.push((uint32_t)y, (uint32_t)w, &px[(size_t)y * w]);
        cm.flush();
        std::printf("%s: chart mode %s (paper %.2f, grain %.1f)\n", argv[2], cm.engaged() ? "ON" : "off", cm.paperShare_, cm.grain_);
        FILE* o = std::fopen(argv[3], "wb"); std::fprintf(o, "P5\n%d %d\n255\n", w, h); std::fwrite(out.data(), 1, out.size(), o); std::fclose(o);
        return 0;
    }
    trackerSynthetic();
    chartModeSynthetic();
    cpu();
    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
