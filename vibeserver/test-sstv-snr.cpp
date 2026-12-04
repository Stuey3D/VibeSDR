// test-sstv-snr.cpp — ★★ b101 SSTV: the gallery's SNR is the PICTURE's (vibe_sstv_quality.h), and a misread header is
// overruled by the sync train (decoders/sstv_rx.cpp syncRecheck / shorterTrain). Stuart 12-04: "−31 dB" on a readable
// picture; "29 dB"-type nonsense on static.
//
//  1. CALIBRATION: real pictures (a smooth photo-like card here) through the server's generator + white noise at −3 … +15 dB
//     band SNR, Martin M1 / Scottie S2 / Robot 36: the new reading follows the truth where the colours turn (3 and 6 dB).
//  2. THE −31 dB CASE: a strong carrier (and a voice-like hum) inside the tone meter's noise band (250–850 Hz) on a clean
//     12 dB picture: the tone meter reads it far down; the picture's reading does not move.
//  3. STATIC reads red (< 0 dB), never a number like +5.
//  4. THE RECORD: applyTo keeps the cq format (strip length, lost bits), never below −10 dB, a picture with no rows claims no SNR.
//  5. A MISREAD HEADER: Martin M2's code on a Scottie S2 picture, Robot 72's on Robot 36 (a line twice as long — the train
//     confirms it), Martin M1's on Scottie S1 — decoded as what the sync train says, the picture correct; a true header is
//     never overruled (M1, S2, R36, R72, M2 with their own codes).
//  6. THE RADAR CANCELLER + TRACKING FILTER ON SSTV (DecoderHost::radarCancelFor("sstv"), FmTracker::forSstv): SSTV as 12 kS/s
//     analytic audio (the tap's form) → canceller (centred) → tracker (AUTO) → TapAudio → the decoder. No radar, a clean
//     signal: neither engages and the picture is the same; radar pulses (test-periodic-cancel's chirp scene) → the
//     picture's error falls; noise at 12–25 dB CNR → the tracker engages and the error falls; at 5 dB it stays out.
// Silent (no audio device). Synthetic audio: the first gate (the real gallery calibration is in vibe_sstv_quality.h).
#include "decoders/sstv_rx.h"
#include "vibe_sstv_quality.h"
#include "vibe_capture_quality.h"
#include "vibe_hf_iq.h"
#include "vibe_periodic_cancel.h"
#include "vibe_wefax_clean.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace vibe;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }

// ── the generator (test-sstv-quality.cpp's, verbatim: the transmitter's tone schedule, rendered at 48 kHz) ──
struct Card { int W, H; std::vector<uint8_t> rgb; const uint8_t* px(int x, int y) const { return &rgb[((size_t)y*W + x)*3]; } };

struct Seg { double f, dur; };
struct Sched { std::vector<Seg> s; void add(double f, double d) { s.push_back({f, d}); } };
static double lumHz(double v) { return 1500.0 + v * 3.1372549; }
// BT.601 studio range, as the Dayton spec and MMSSTV send it.
static void yuv(const uint8_t* p, double& Y, double& U, double& V) {
    const double R = p[0], G = p[1], B = p[2];
    Y = 16.0  + ( 65.738*R + 129.057*G +  25.064*B) / 256.0;
    U = 128.0 + (-37.945*R -  74.494*G + 112.439*B) / 256.0;
    V = 128.0 + (112.439*R -  94.154*G -  18.285*B) / 256.0;
}
static void vis(Sched& s, int code, double stop) {
    s.add(1900, 0.300); s.add(1200, 0.010); s.add(1900, 0.300); s.add(1200, 0.030);
    int par = 0;
    for (int b = 0; b < 7; b++) { const int bit = (code >> b) & 1; par ^= bit; s.add(bit ? 1100 : 1300, 0.030); }
    s.add(par ? 1100 : 1300, 0.030);
    s.add(1200, stop);
}
// ★ PD-50 and Robot 72 added 2026-10-05: PD-50 was decoded as a one-line mode (PD chosen by width
//   >= 512) and R72 with three equal 92 ms channels — neither showed up here because neither was here.
// ★ b101 Scottie S2 and Martin M2 added (Stuart 12-01): 14.230's commonest modes, and the ones whose gallery pictures wrapped.
enum Mode { M1, S1, R36, PD120, PD50, R72, S2, M2 };
static const char* modeName(Mode m) { return m==M1?"Martin M1":m==S1?"Scottie S1":m==R36?"Robot 36":m==PD120?"PD-120":m==PD50?"PD-50":m==R72?"Robot 72":m==S2?"Scottie S2":"Martin M2"; }
static Sched schedule(Mode m, const Card& c, double stop) {
    Sched s; s.add(1900, 0.0); // placeholder
    s.s.clear();
    const int W = c.W, H = c.H;
    auto chan = [&](int y, int ch, double pxT) { for (int x = 0; x < W; x++) s.add(lumHz(c.px(x, y)[ch]), pxT); };
    if (m == M1 || m == M2) {
        // Martin (Dayton): sync 4.862, porch 0.572, then G, B, R each followed by a 0.572 ms separator. VIS 44 / 40.
        const double pt = (m == M1) ? 0.4576e-3 : 0.2288e-3;
        vis(s, m == M1 ? 44 : 40, stop);
        for (int y = 0; y < H; y++) {
            s.add(1200, 4.862e-3); s.add(1500, 0.572e-3);
            chan(y, 1, pt); s.add(1500, 0.572e-3);
            chan(y, 2, pt); s.add(1500, 0.572e-3);
            chan(y, 0, pt); s.add(1500, 0.572e-3);
        }
    } else if (m == S1 || m == S2) {
        // Scottie (Dayton): ONE starting sync, then per line sep G sep B SYNC porch R — the pulse BETWEEN blue and red.
        const double pt = (m == S1) ? 0.432e-3 : 0.2752e-3;
        vis(s, m == S1 ? 60 : 56, stop);
        s.add(1200, 9e-3);                                   // the one starting sync
        for (int y = 0; y < H; y++) {
            s.add(1500, 1.5e-3); chan(y, 1, pt);
            s.add(1500, 1.5e-3); chan(y, 2, pt);
            s.add(1200, 9e-3); s.add(1500, 1.5e-3); chan(y, 0, pt);
        }
    } else if (m == R36) {
        vis(s, 8, stop);
        for (int y = 0; y < H; y++) {
            s.add(1200, 9e-3); s.add(1500, 3e-3);
            for (int x = 0; x < W; x++) { double Y, U, V; yuv(c.px(x, y), Y, U, V); s.add(lumHz(Y), 0.275e-3); }
            s.add((y & 1) ? 2300 : 1500, 4.5e-3); s.add(1900, 1.5e-3);
            for (int x = 0; x < W; x += 2) {                 // chroma at half resolution, 44 ms
                double Y, U0, V0, U1, V1; yuv(c.px(x, y), Y, U0, V0); yuv(c.px(x+1, y), Y, U1, V1);
                s.add(lumHz((y & 1) ? (U0+U1)/2 : (V0+V1)/2), 0.275e-3);
            }
        }
    } else if (m == R72) {
        // Y 138 ms, then R-Y and B-Y 69 ms each after 4.5 ms separator + 1.5 ms porch (Dayton spec)
        vis(s, 12, stop);
        const double pt = 138e-3 / W;
        for (int y = 0; y < H; y++) {
            s.add(1200, 9e-3); s.add(1500, 3e-3);
            for (int x = 0; x < W; x++) { double Y, U, V; yuv(c.px(x, y), Y, U, V); s.add(lumHz(Y), pt); }
            s.add(1500, 4.5e-3); s.add(1900, 1.5e-3);
            for (int x = 0; x < W; x += 2) { double Y, U0, V0, U1, V1; yuv(c.px(x, y), Y, U0, V0); yuv(c.px(x+1, y), Y, U1, V1); s.add(lumHz((V0+V1)/2), pt); }
            s.add(2300, 4.5e-3); s.add(1500, 1.5e-3);
            for (int x = 0; x < W; x += 2) { double Y, U0, V0, U1, V1; yuv(c.px(x, y), Y, U0, V0); yuv(c.px(x+1, y), Y, U1, V1); s.add(lumHz((U0+U1)/2), pt); }
        }
    } else {
        const double pt = (m == PD50) ? 0.286e-3 : 0.19e-3;
        vis(s, m == PD50 ? 93 : 95, stop);
        for (int y = 0; y < H; y += 2) {
            s.add(1200, 20e-3); s.add(1500, 2.08e-3);
            double Y, U, V, Y2, U2, V2;
            for (int x = 0; x < W; x++) { yuv(c.px(x, y), Y, U, V); s.add(lumHz(Y), pt); }
            for (int x = 0; x < W; x++) { yuv(c.px(x, y), Y, U, V); yuv(c.px(x, y+1), Y2, U2, V2); s.add(lumHz((V+V2)/2), pt); }
            for (int x = 0; x < W; x++) { yuv(c.px(x, y), Y, U, V); yuv(c.px(x, y+1), Y2, U2, V2); s.add(lumHz((U+U2)/2), pt); }
            for (int x = 0; x < W; x++) { yuv(c.px(x, y+1), Y, U, V); s.add(lumHz(Y), pt); }
        }
    }
    return s;
}
/** 48 kHz float audio. ppm = transmitter clock error (+ = its sound card runs FAST). */
static std::vector<float> render(const Sched& sc, double ppm, double noiseSigma, unsigned seed) {
    const double fs = 48000.0, k = 1.0 + ppm * 1e-6;
    std::mt19937 rng(seed); std::normal_distribution<double> n(0.0, 1.0);
    std::vector<float> a;
    const double pre = 0.5, post = 4.0;
    for (int i = 0; i < (int)(pre*fs); i++) a.push_back((float)(noiseSigma * n(rng)));
    double total = 0; for (auto& g : sc.s) total += g.dur;
    const size_t N = (size_t)(total / k * fs);
    double ph = 0, segEnd = sc.s.empty() ? 0 : sc.s[0].dur; size_t si = 0;
    for (size_t i = 0; i < N; i++) {
        const double tau = (double)i / fs * k;            // transmitter's idea of the time
        while (si + 1 < sc.s.size() && tau >= segEnd) { si++; segEnd += sc.s[si].dur; }
        ph += 2.0 * M_PI * sc.s[si].f * k / fs;
        if (ph > 2*M_PI) ph -= 2*M_PI;
        a.push_back((float)(0.5 * std::sin(ph) + noiseSigma * n(rng)));
    }
    for (int i = 0; i < (int)(post*fs); i++) a.push_back((float)(noiseSigma * n(rng)));
    return a;
}


// ── a picture-like card: soft shapes, gradients, a few hard edges (what a real SSTV picture has) ──
static Card photoCard(int W, int H) {
    Card c{W, H, std::vector<uint8_t>((size_t)W * H * 3)};
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        uint8_t* p = &c.rgb[((size_t)y * W + x) * 3];
        const double r = std::hypot(x - W * 0.35, y - H * 0.45);
        double R = 60 + 120 * std::exp(-r * r / 3000.0) + 60.0 * y / H, G = 90 + 80.0 * x / W, B = 150 - 100.0 * y / H;
        if (x > W * 0.6 && x < W * 0.9 && y > H * 0.2 && y < H * 0.5) { R = 240; G = 220; B = 40; }     // a sign
        if (y > H * 0.8) { R = 30 + 40 * std::sin(x / 9.0); G = 120; B = 60; }                               // grass
        p[0] = (uint8_t)std::max(0.0, std::min(255.0, R)); p[1] = (uint8_t)std::max(0.0, std::min(255.0, G)); p[2] = (uint8_t)std::max(0.0, std::min(255.0, B));
    }
    return c;
}
/** Band SNR (600–2800 Hz, the decoder's band) → the generator's noise σ (its tone is 0.5 peak). */
static double sigmaFor(double bandDb) { return std::sqrt(0.125 / std::pow(10, bandDb / 10) / (2200.0 / 24000.0)); }
struct Out { int W = 0, H = 0, rows = 0, completes = 0; std::string mode; std::vector<uint8_t> img; std::vector<float> sync; std::vector<std::string> status; };
static Out decodeAll(const std::vector<float>& a48) {
    Out o;
    std::vector<int16_t> pcm; float acc = 0; int n = 0;
    for (float v : a48) { acc += v; if (++n >= 4) { const int s = (int)std::lround(acc / 4.0f * 32767.0f); pcm.push_back((int16_t)std::max(-32768, std::min(32767, s))); n = 0; acc = 0; } }
    SstvDecoder dec(12000, true, true);
    bool done = false;
    dec.onMode = [&](uint8_t, const std::string& m) { if (!done) o.mode = m; };
    dec.onImageStart = [&](int w, int h) { if (done) return; o.W = w; o.H = h; o.img.assign((size_t)w * h * 3, 0); o.sync.assign(h, NAN); o.rows = 0; };
    dec.onLine = [&](int y, int w, const uint8_t* rgb) { if (done || y < 0 || y >= o.H || w != o.W) return; std::memcpy(&o.img[(size_t)y * w * 3], rgb, (size_t)w * 3); o.rows = std::max(o.rows, y + 1); };
    dec.onLineQuality = [&](int row, float s, float) { if (!done && row >= 0 && row < (int)o.sync.size()) o.sync[row] = s; };
    dec.onComplete = [&]() { o.completes++; done = true; };
    dec.onStatus = [&](const std::string& s) { o.status.push_back(s); };
    for (size_t i = 0; i < pcm.size(); i += 1024) dec.process(&pcm[i], (int)std::min<size_t>(1024, pcm.size() - i));
    return o;
}
static double pictureDb(const Out& o) {
    const auto r = sstvq::rowsDb(o.img.data(), o.W, o.H, o.rows, o.sync.data());
    double a = NAN, lo, hi; sstvq::summary(r, a, lo, hi);
    return a;
}
static double meterDb(const std::vector<float>& a) {
    capq::ToneMeter tm = capq::ToneMeter::sstv(); double S = 0, N = 0; int k = 0;
    for (size_t i = 0; i < a.size(); i += 4800) { tm.feed48k(&a[i], (int)std::min<size_t>(4800, a.size() - i)); double s1, n1; if (tm.take(s1, n1)) { S += s1; N += n1; k++; } }
    return k ? capq::ToneMeter::db(S / k, N / k) : NAN;
}
/** Mean |difference| of the decoded picture from the card (0–255), over the rows both have. */
static double picErr(const Out& o, const Card& c) {
    if (o.W != c.W || !o.rows) return 255;
    double e = 0; size_t n = 0;
    for (int y = 4; y < std::min(o.rows, c.H) - 4; y++) for (int x = 8; x < c.W - 8; x++) for (int ch = 0; ch < 3; ch++) { e += std::fabs((double)o.img[((size_t)y * c.W + x) * 3 + ch] - c.px(x, y)[ch]); n++; }
    return n ? e / n : 255;
}
/** The schedule with its VIS bits replaced by `code`'s (a misread header). */
static Sched withVis(Sched s, int code) {
    int par = 0;
    for (int b = 0; b < 7; b++) { const int bit = (code >> b) & 1; par ^= bit; s.s[4 + b].f = bit ? 1100 : 1300; }
    s.s[11].f = par ? 1100 : 1300;
    return s;
}

int main() {
    std::printf("── 1. the picture's SNR follows the truth (photo-like card through white noise; band SNR 600–2800 Hz)\n");
    const Card c256 = photoCard(320, 256);
    Card c240 = c256; c240.H = 240; c240.rgb.resize((size_t)320 * 240 * 3);
    struct MK { Mode m; const Card* c; } mk[] = { {M1, &c256}, {S2, &c256}, {R36, &c240} };
    for (const MK& k : mk) {
        const Sched sc = schedule(k.m, *k.c, 0.030);
        std::printf("   %-10s", modeName(k.m));
        double at[8] = {0}; int i = 0;
        for (double band : {-3.0, 0.0, 3.0, 6.0, 9.0, 15.0}) {
            const Out o = decodeAll(render(sc, 120, sigmaFor(band), 77 + (int)band));
            at[i++] = o.W ? pictureDb(o) : NAN;
            std::printf("  %+3.0f→%5.1f", band, at[i - 1]);
        }
        std::printf("\n");
        ok(at[0] < 3 && at[1] < 3, std::string(modeName(k.m)) + ": −3 and 0 dB read red (under 3)");
        // ★ Robot 36 reads ~3 dB under the others, and rightly: its brightness is ONE scan (Martin and Scottie make it from
        //   three, whose noise averages), so at the same signal its picture IS grainier
        const double r36 = k.m == R36 ? 3.0 : 0.0;
        ok(at[2] >= 0.5 - r36 && at[2] < 6.5, std::string(modeName(k.m)) + ": 3 dB reads near the amber band (" + std::to_string(at[2]) + ")");
        ok(at[3] >= 4.5 - r36, std::string(modeName(k.m)) + ": 6 dB reads ≥ 4.5 (" + std::to_string(at[3]) + ")");
        ok(at[4] >= 6 && at[5] >= 10, std::string(modeName(k.m)) + ": 9 and 15 dB read green");
        bool mono = true; for (int j = 1; j < 6; j++) mono &= at[j] >= at[j - 1] - 1.0;
        ok(mono, std::string(modeName(k.m)) + ": rises with the SNR");
    }

    std::printf("── 2. the −31 dB case: something loud in the tone meter's noise band (250–850 Hz) on a clean 12 dB picture\n");
    {
        const Sched sc = schedule(S2, c256, 0.030);
        std::vector<float> a = render(sc, 80, sigmaFor(12), 5);
        const Out clean = decodeAll(a);
        const double m0 = meterDb(a), p0 = pictureDb(clean);
        std::vector<float> b = a;
        // a carrier at 300 Hz (0.45: just under the picture's level) — inside the tone meter's noise band, below the picture's
        for (size_t i = 0; i < b.size(); i++) b[i] += (float)(0.45 * std::sin(2 * M_PI * 300.0 * i / 48000.0));
        const Out q = decodeAll(b);
        const double m1 = meterDb(b), p1 = pictureDb(q);
        std::printf("   tone meter %.1f → %.1f dB; the picture's %.1f → %.1f dB (mode %s, error %.1f → %.1f)\n", m0, m1, p0, p1, q.mode.c_str(), picErr(clean, c256), picErr(q, c256));
        ok(m1 < m0 - 10, "the tone meter is fooled (it reads " + std::to_string(m1) + " dB)");
        ok(p1 >= 6 && std::fabs(p1 - p0) <= 3, "the picture's reading stays green and within 3 dB (" + std::to_string(p1) + ")");
    }

    std::printf("── 3. static\n");
    {
        std::mt19937 rng(9); std::normal_distribution<double> n(0, 1);
        std::vector<uint8_t> st((size_t)320 * 256 * 3); for (auto& v : st) v = (uint8_t)std::max(0.0, std::min(255.0, 128 + 70 * n(rng)));
        auto r = sstvq::rowsDb(st.data(), 320, 256, 256, nullptr);
        double a, lo, hi; sstvq::summary(r, a, lo, hi);
        ok(a < 3 && lo >= sstvq::kMinDb, "a picture of static reads " + std::to_string(a) + " dB (red), never under −10");
        std::vector<uint8_t> blk((size_t)320 * 256 * 3, 0);
        auto rb = sstvq::rowsDb(blk.data(), 320, 256, 256, nullptr);
        ok(!sstvq::summary(rb, a, lo, hi), "blanked rows (after the signal ended): no measure");
    }

    std::printf("── 4. the record keeps its format\n");
    {
        capq::Quality q; q.have = true; q.sm = "sstv"; q.haveSnr = true; q.avg = -31; q.lo = -47; q.hi = 2; q.rows = 256;
        for (int g = 0; g < 256; g++) q.strip.push_back(capq::packDb(-31, g == 100, true));
        for (int g = 0; g < 20; g++) { q.graph.push_back(capq::packDb(-31, g == 7, true)); q.gLo.push_back(capq::packDb(-47, false)); q.gHi.push_back(capq::packDb(2, false)); }
        std::vector<float> r(256, 9.0f); for (int y = 200; y < 256; y++) r[y] = 1.0f;
        capq::Quality o = q; sstvq::applyTo(o, r);
        ok(o.strip.size() == 256 && o.graph.size() == 20 && o.gLo.size() == 20, "same strip and graph lengths");
        ok(capq::packedLost(o.strip[100]) && capq::packedLost(o.graph[7]) && !capq::packedLost(o.strip[99]), "our-loss bits kept");
        ok(capq::packedDb(o.strip[10]) == 9 && capq::packedDb(o.strip[220]) == 1 && std::fabs(o.avg - (9 * 200 + 56) / 256.0) < 0.01 && o.lo == 1 && o.hi == 9, "the strip, the mean, lowest and highest are the picture's");
        ok(o.json().find("\"sm\":\"sstv\"") != std::string::npos && o.json().find("\"st\":\"") != std::string::npos, "the cq JSON as before (sm, st)");
        capq::Quality e = q; sstvq::applyTo(e, std::vector<float>(256, NAN));
        ok(!e.haveSnr && !capq::packedHave(e.strip[3]) && capq::packedLost(e.strip[100]), "no measurable row: no SNR claimed (the lost bits stay)");
    }

    std::printf("── 5. a misread header: the sync train names the mode\n");
    struct Case { Mode real; int code; const char* said; } cases[] = {
        {S2, 40, "Martin M2"},   // Martin M2's code on a Scottie S2 picture
        {R36, 12, "Robot 72"},   // Robot 72's (a line twice Robot 36's: its train confirms on every other pulse)
        {S1, 44, "Martin M1"},   // Martin M1's on Scottie S1
    };
    for (const Case& k : cases) {
        const Card& c = k.real == R36 ? c240 : c256;
        const Sched sc = withVis(schedule(k.real, c, 0.030), k.code);
        for (double band : {20.0, 6.0}) {
            const Out o = decodeAll(render(sc, 60, sigmaFor(band), 300 + (int)band));
            const double e = picErr(o, c);
            std::printf("   %s's code on %s at %+.0f dB: decoded as %s, %d rows, error %.1f\n", k.said, modeName(k.real), band, o.mode.c_str(), o.rows, e);
            ok(o.mode == modeName(k.real) && o.rows >= c.H - 8 && e < (band > 10 ? 25 : 45),
               std::string(modeName(k.real)) + " under " + k.said + "'s header at " + std::to_string((int)band) + " dB: the sync's mode, the whole picture");
        }
    }
    {   // the same picture with its OWN header at 6 dB (the bar for the misread one)
        const Out o = decodeAll(render(schedule(S1, c256, 0.030), 60, sigmaFor(6.0), 306));
        std::printf("   Scottie S1's own code at +6 dB: %s, %d rows, error %.1f\n", o.mode.c_str(), o.rows, picErr(o, c256));
    }
    for (Mode m : {M1, S2, R36, R72, M2}) {   // ★ a true header is never overruled
        const Card& c = (m == R36 || m == R72) ? c240 : c256;
        const Out o = decodeAll(render(schedule(m, c, 0.030), 150, sigmaFor(8), 11));
        bool said = false; for (auto& s : o.status) said |= s.find("the sync says") != std::string::npos;
        ok(o.mode == modeName(m) && !said && o.rows >= c.H - 8, std::string(modeName(m)) + " with its own header: decoded as itself (" + o.mode + ")");
    }

    std::printf("── 6. the radar canceller + tracking filter on SSTV (the tap's analytic audio → canceller → tracker → TapAudio)\n");
    {
        using cf = std::complex<float>;
        // SSTV at 12 kS/s analytic + test-periodic-cancel's radar (9 ms chirps −2.8 → +2.8 kHz every 300.375 samples) + noise
        auto scene = [](const Sched& sc, double radarDb, double cnrDb, unsigned seed) {
            const double fs = 12000, a = 0.1; std::mt19937 rng(seed); std::normal_distribution<double> g(0, 1);
            const double radA = a * std::pow(10, radarDb / 20);
            const double nA = std::isfinite(cnrDb) ? a / std::sqrt(std::pow(10.0, cnrDb / 10.0) * 3000.0 / fs) / std::sqrt(2.0) : 0.0;
            double total = 0; for (auto& x : sc.s) total += x.dur;
            const size_t N = (size_t)((total + 4.0) * fs);
            std::vector<cf> z(N); double ph = 0, segEnd = sc.s[0].dur, kAbs = 0, tIn = 0; size_t si = 0;
            for (size_t n = 0; n < N; n++) {
                const double t = n / fs, tau = tIn / fs, T = 0.009;
                cf r(0, 0);
                if (radarDb > -90 && tau < T) {
                    const double k = 5600 / T * (1.0 + 0.002 * std::sin(2 * M_PI * t / 7.3));
                    const double p = 2 * M_PI * (-2800 * tau + 0.5 * k * tau * tau) - 0.373 * kAbs, amp = radA * 2.0 * std::sin(M_PI * tau / T) * (1.0 + 0.2 * std::sin(2 * M_PI * t / 11.0));
                    r = cf((float)(amp * std::cos(p)), (float)(amp * std::sin(p)));
                }
                tIn += 1.0; if (tIn >= 300.375) { tIn -= 300.375; kAbs += 1; }
                cf s(0, 0);
                const double tt = t - 0.5;
                if (tt >= 0 && tt < total) { while (si + 1 < sc.s.size() && tt >= segEnd) { si++; segEnd += sc.s[si].dur; }
                    ph += 2 * M_PI * sc.s[si].f / fs; if (ph > M_PI) ph -= 2 * M_PI; s = cf((float)(a * std::cos(ph)), (float)(a * std::sin(ph))); }
                z[n] = r + s + (nA > 0 ? cf((float)(nA * g(rng)), (float)(nA * g(rng))) : cf(0, 0));
            }
            return z;
        };
        struct R { Out o; bool canc = false, trk = false; };
        auto run = [](std::vector<cf> z, bool useCanc, FmTracker::Mode tm) {
            R r; PeriodicCanceller pc; pc.setCentred(true); pc.setEnabled(useCanc); pc.signalBandUsb(0);   // the dial at DC (as the tap)
            FmTracker tr = FmTracker::forSstv(); tr.setMode(tm);
            TapAudio ta; ta.setForMode(false, 0);
            std::vector<float> au, all;
            for (size_t i = 0; i < z.size(); i += 240) {
                const int n = (int)std::min<size_t>(240, z.size() - i);
                if (useCanc) pc.process(reinterpret_cast<vibedsp::cf32*>(z.data() + i), n, 12000.0);
                r.canc |= pc.engaged();
                tr.process(z.data() + i, n, 12000.0); r.trk |= tr.engaged();
                ta.process(z.data() + i, n, au); all.insert(all.end(), au.begin(), au.end());
            }
            r.o = decodeAll(all);
            return r;
        };
        for (Mode m : {M1, S2}) {
            const Sched sc = schedule(m, c256, 0.030);
            {   // a clean signal: nothing engages, the picture is exactly the one decoded without them
                const auto z = scene(sc, -99, 60, 1);   // (a real signal always has a noise floor: 60 dB)
                const R a = run(z, false, FmTracker::Off), b = run(z, true, FmTracker::Auto);
                // ★ standing by, the canceller's audio is the input exactly, 0.3 s later (test-periodic-cancel); the picture,
                //   decoded from blocks cut 0.3 s apart, is the same to a fraction of a level
                const double d = picErr(b.o, c256) - picErr(a.o, c256);
                ok(!b.canc && !b.trk && std::fabs(d) < 0.3 && a.o.rows == b.o.rows && b.o.mode == a.o.mode,
                   std::string(modeName(m)) + ": a clean signal — neither engages, the same picture (error " + std::to_string(picErr(a.o, c256)) + " / " + std::to_string(picErr(b.o, c256)) + ")");
            }
            for (double rdb : {6.0, 9.0}) {   // radar
                const auto z = scene(sc, rdb, 30, 6);
                const R a = run(z, false, FmTracker::Off), b = run(z, true, FmTracker::Off);
                const double ea = picErr(a.o, c256), eb = picErr(b.o, c256);
                std::printf("   %-10s radar %+.0f dB: error %.1f → %.1f with the canceller (engaged %d)\n", modeName(m), rdb, ea, eb, b.canc);
                ok(b.canc && eb < 0.8 * ea, std::string(modeName(m)) + ": radar at +" + std::to_string((int)rdb) + " dB — the canceller engages and the error falls");
            }
            for (double cnr : {25.0, 12.0, 5.0}) {   // the tracker
                const auto z = scene(sc, -99, cnr, 7);
                const R a = run(z, false, FmTracker::Off), b = run(z, false, FmTracker::Auto);
                const double ea = picErr(a.o, c256), eb = picErr(b.o, c256);
                std::printf("   %-10s CNR %.0f dB: error %.1f → %.1f with the tracker (engaged %d)\n", modeName(m), cnr, ea, eb, b.trk);
                if (cnr >= 8) ok(b.trk && eb < ea, std::string(modeName(m)) + ": CNR " + std::to_string((int)cnr) + " dB — the tracker engages and the error falls");
                else ok(!b.trk, std::string(modeName(m)) + ": CNR 5 dB — the tracker stays out (the decoder's own weak-signal reading does better there)");
            }
        }
    }

    std::printf(fails ? "\n%d FAILED\n" : "\nALL PASSED (0 failed)\n", fails);
    return fails ? 1 : 0;
}
