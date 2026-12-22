// test-sstv-quality.cpp — the SSTV decoder's GEOMETRY and COLOUR, measured (audit 2026-10-04, rows 1-5).
//
// ★★★ WHY THIS TEST EXISTS. Five faults were found by reading the decoder against slowrx, QSSTV and
//     the Dayton/Barber mode spec, and every one of them is a number — a slant in px/line, a constant
//     offset in px, a colour error in levels. None of them can be judged by looking at one picture
//     that "came through fine": the slant search had NEVER returned a rate since a8b7464c, and nothing
//     noticed, because a picture with no clock error looks right whether or not the search works.
//     So this generates the signal with a KNOWN clock error and scores what comes out.
//
// ★★ THE TRANSMITTER'S CLOCK, NOT OURS. Slant is the sending station's sound card running at
//    48000·(1+ε) while it believes 48000 — 100 to 1000 ppm is normal. An SDR's clock being exact does
//    not remove it: the error is in the AUDIO, before it ever reaches the radio. The generator models
//    exactly that: every duration AND every tone is scaled by (1+ε), as a real sound card would.
//
// ★ Stuart's caution still stands (tools/sstv_harness.cpp): synthetic audio is the first gate, not the
//   last word — the Essex Ham recordings and off-air pictures remain the proof. This test exists
//   because a clean recording cannot carry a KNOWN slant, and a known slant is what row 2 is about.
//
// Signal path is the server's: 48 kHz float → the host's 4-sample box average → int16 12 kHz
// (vibe_decoder_host.h decode_) → SstvDecoder(12000, autoSync=true, adaptive=true).
//
//   test-sstv-quality            run the matrix and ASSERT (registered in scripts/run-tests.sh)
//   test-sstv-quality --report   print the numbers only (used to measure the OLD decoder)
#include "decoders/sstv_rx.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace vibe;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }

// ── The test card ────────────────────────────────────────────────────────────────────────────
// Top 3/4: eight 100 % colour bars (white yellow cyan green magenta red blue black) — vertical edges
// on every line, so the slant and offset can be read on every line, and flat fields for colour.
// Bottom 1/4: a black/white checker — horizontal AND vertical edges, the Robot/PD line pairing's test.
static const uint8_t kBars[8][3] = {{255,255,255},{255,255,0},{0,255,255},{0,255,0},
                                    {255,0,255},{255,0,0},{0,0,255},{0,0,0}};
struct Card { int W, H; std::vector<uint8_t> rgb; const uint8_t* px(int x, int y) const { return &rgb[((size_t)y*W + x)*3]; } };
static Card makeCard(int W, int H) {
    Card c{W, H, std::vector<uint8_t>((size_t)W*H*3)};
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint8_t* p = &c.rgb[((size_t)y*W + x)*3];
            if (y < H*3/4) { const uint8_t* b = kBars[x*8/W]; p[0]=b[0]; p[1]=b[1]; p[2]=b[2]; }
            else { const uint8_t v = (((x*8/W) + (y*16/H)) & 1) ? 255 : 0; p[0]=p[1]=p[2]=v; }
        }
    return c;
}

// ── The generator ────────────────────────────────────────────────────────────────────────────
// A tone schedule in TRANSMITTER time, then rendered phase-continuously at the real 48 kHz with
// the transmitter's clock error applied.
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
    const double pre = 0.5, post = 10.0;   // ★ 12-08 past the decoder's 8 s end-of-picture window (a receiver always hears on)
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

// ── Decode, as the server does ───────────────────────────────────────────────────────────────
// ★ b101 `atDone`: the picture as it stood when `complete` (0x05) came — what the gallery's tap SAVES (vibe_bgdecode.h
//   GalleryImageTap closes the picture on 0x05). `completes`: how many came — exactly one per picture.
struct Decoded { int W = 0, H = 0; std::vector<uint8_t> live, fin, atDone; bool redrew = false; int completes = 0; std::vector<std::string> status; };
static Decoded decode(const std::vector<float>& a48) {
    Decoded d;
    std::vector<int16_t> pcm; pcm.reserve(a48.size()/4 + 1);
    float acc = 0; int n = 0;
    for (float v : a48) {                                     // ★ the host's box average, verbatim
        acc += v;
        if (++n >= 4) { const int s = (int)std::lround(acc / 4.0f * 32767.0f); pcm.push_back((int16_t)(s < -32768 ? -32768 : (s > 32767 ? 32767 : s))); n = 0; acc = 0; }
    }
    std::mutex mu; std::atomic<int> completes{0}; std::atomic<bool> gaveUp{false};
    {
        SstvDecoder dec(12000, true, true);
        dec.onImageStart = [&](int w, int h) { std::lock_guard<std::mutex> l(mu); d.W = w; d.H = h; d.live.assign((size_t)w*h*3, 0); };
        dec.onLine = [&](int y, int w, const uint8_t* rgb) {
            std::lock_guard<std::mutex> l(mu);
            auto& img = d.redrew ? d.fin : d.live;
            if (y >= 0 && y < d.H && w == d.W) std::memcpy(&img[(size_t)y*w*3], rgb, (size_t)w*3);
        };
        dec.onRedrawStart = [&]() { std::lock_guard<std::mutex> l(mu); d.redrew = true; d.fin = d.live; };
        dec.onComplete = [&]() { std::lock_guard<std::mutex> l(mu); d.atDone = d.redrew ? d.fin : d.live; completes++; };
        dec.onStatus = [&](const std::string& s) {
            std::lock_guard<std::mutex> l(mu); d.status.push_back(s);
            if (s.find("not corrected") != std::string::npos || s.find("alignment skipped") != std::string::npos) gaveUp = true;
        };
        for (size_t i = 0; i < pcm.size(); i += 1024) dec.process(&pcm[i], (int)std::min<size_t>(1024, pcm.size() - i));
        for (int i = 0; i < 1200 && completes.load() < 1; i++)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        std::this_thread::sleep_for(std::chrono::milliseconds(300));   // a second `complete` would land in here
    }
    d.completes = completes.load();
    if (!d.redrew) d.fin = d.live;
    return d;
}

// ── Scoring ──────────────────────────────────────────────────────────────────────────────────
// ★ b101 `top`: the offset over rows 2–12 — where the live picture's start is set (its first sync pulses), so it holds even on a
//   slanted live picture. `barRows`: how many of the decoded rows are bars (a picture joined part-way has fewer).
struct Score { double slantFrame = NAN, offset = NAN, top = NAN, colMean = NAN, colMax = NAN; int rows = 0; };
/** The G channel falls 255→0 at x = W/2 on every bar row: find it per row to a fraction of a pixel. */
static Score score(const std::vector<uint8_t>& img, int W, int H, int barRows = -1) {
    Score sc;
    if (img.empty()) return sc;
    const double truth = W/2 - 0.5;
    if (barRows < 0) barRows = H*3/4;
    std::vector<double> ys, xs;
    for (int y = 2; y < barRows - 2; y++) {
        const uint8_t* row = &img[(size_t)y*W*3];
        int lo = 255, hi = 0;
        for (int x = W/4; x < 3*W/4; x++) { lo = std::min<int>(lo, row[x*3+1]); hi = std::max<int>(hi, row[x*3+1]); }
        if (hi - lo < 100) continue;
        const double th = (hi + lo) / 2.0;
        for (int x = W/4; x < 3*W/4 - 1; x++) {
            const double a = row[x*3+1], b = row[(x+1)*3+1];
            if (a >= th && b < th) { ys.push_back(y); xs.push_back(x + (a - th) / (a - b)); break; }
        }
    }
    sc.rows = (int)ys.size();
    if (sc.rows < std::min(H/4, barRows/2)) return sc;
    // least squares x = a + b·y
    double sy=0, sx=0, syy=0, sxy=0; const double nn = (double)ys.size();
    for (size_t i = 0; i < ys.size(); i++) { sy += ys[i]; sx += xs[i]; syy += ys[i]*ys[i]; sxy += ys[i]*xs[i]; }
    const double b = (nn*sxy - sy*sx) / (nn*syy - sy*sy), a = (sx - b*sy) / nn;
    sc.slantFrame = b * H;
    sc.offset = a + b * (barRows/2.0) - truth;              // the offset at the middle of the bars
    { std::vector<double> t; for (size_t i = 0; i < ys.size(); i++) if (ys[i] <= 12) t.push_back(xs[i] - truth);   // rows 2–12, measured
      if (!t.empty()) { std::nth_element(t.begin(), t.begin() + t.size()/2, t.end()); sc.top = t[t.size()/2]; } }
    // colour: middle half of each bar, rows in the middle of the bar block, shifted by the fitted edge
    double sum = 0, mx = 0; int cnt = 0;
    for (int bar = 0; bar < 8; bar++) {
        double m[3] = {0,0,0}; int k = 0;
        for (int y = barRows/6; y < barRows*5/6; y++) {
            const int sh = (int)std::lround(a + b*y - truth);
            for (int x = bar*W/8 + W/32; x < (bar+1)*W/8 - W/32; x++) {
                const int xx = x + sh; if (xx < 0 || xx >= W) continue;
                for (int c = 0; c < 3; c++) m[c] += img[((size_t)y*W + xx)*3 + c];
                k++;
            }
        }
        if (!k) continue;
        for (int c = 0; c < 3; c++) { const double e = std::fabs(m[c]/k - kBars[bar][c]); sum += e; cnt++; if (e > mx) mx = e; }
    }
    sc.colMean = cnt ? sum / cnt : NAN; sc.colMax = mx;
    return sc;
}

// ── ★★ b98: ROBOT 24, ROBOT B/W 12, AND A VIS ONE BIT WRONG (HA7BJ on 14.230, 2026-11-28) ─────────────────────────
//  Robot 24 colour (SSTV Handbook table 4.3): Robot 72's line at Y 88 / R-Y 44 / B-Y 44 ms = 200 ms, 120 lines, VIS 4 —
//  it was a copy of Robot 36. Robot B/W 12 (table 4.1): 7 ms sync + 93 ms scan, 120 lines, VIS 6 (even parity, refused
//  outright by the old odd-parity exception). And a Robot 24 whose VIS bit 1 is misread arrives as "VIS 6 with VIS 4's
//  parity bit" — exactly what three of HA7BJ's pictures did — and must still come out as Robot 24 (confirmModeBySync).
static void robotFamily() {
    std::printf("── ★★ b98: Robot 24 / Robot B/W 12 timing, and a Robot 24 whose VIS reads 6 ──\n");
    const int W = 320, H = 120;
    const Card c = makeCard(W, H);
    auto r24 = [&](int code, int forceParity) {
        Sched s;
        s.add(1900, 0.300); s.add(1200, 0.010); s.add(1900, 0.300); s.add(1200, 0.030);
        int par = 0;
        for (int b = 0; b < 7; b++) { const int bit = (code >> b) & 1; par ^= bit; s.add(bit ? 1100 : 1300, 0.030); }
        if (forceParity >= 0) par = forceParity;
        s.add(par ? 1100 : 1300, 0.030); s.add(1200, 0.030);
        for (int y = 0; y < H; y++) {
            s.add(1200, 9e-3); s.add(1500, 3e-3);
            for (int x = 0; x < W; x++) { double Y, U, V; yuv(c.px(x, y), Y, U, V); s.add(lumHz(Y), 88e-3 / W); }
            s.add(1500, 4.5e-3); s.add(1900, 1.5e-3);
            for (int x = 0; x < W; x += 2) { double Y, U0, V0, U1, V1; yuv(c.px(x, y), Y, U0, V0); yuv(c.px(x+1, y), Y, U1, V1); s.add(lumHz((V0+V1)/2), 88e-3 / W); }
            s.add(2300, 4.5e-3); s.add(1500, 1.5e-3);
            for (int x = 0; x < W; x += 2) { double Y, U0, V0, U1, V1; yuv(c.px(x, y), Y, U0, V0); yuv(c.px(x+1, y), Y, U1, V1); s.add(lumHz((U0+U1)/2), 88e-3 / W); }
        }
        return s;
    };
    auto bw12 = [&]() {
        Sched s; vis(s, 6, 0.030);
        for (int y = 0; y < H; y++) { s.add(1200, 7e-3); for (int x = 0; x < W; x++) { double Y, U, V; yuv(c.px(x, y), Y, U, V); s.add(lumHz(Y), 93e-3 / W); } }
        return s;
    };
    struct T { const char* what; Sched s; const char* want; bool colour; };
    std::vector<T> ts = { {"Robot 24 (VIS 4)", r24(4, -1), "Robot 24", true},
                          {"Robot 24 whose VIS reads 6 (bit 1 wrong, VIS 4's parity)", r24(6, 1), "Robot 24", true},
                          {"Robot B/W 12 (VIS 6, even parity)", bw12(), "Robot 12 B/W", false} };
    for (auto& t : ts) {
        const auto a = render(t.s, 0.0, 0.05, 7);
        std::string mode; Decoded d;
        {
            // the mode the decoder SETTLED on: the last onMode before the picture opened
            std::vector<int16_t> pcm; float acc = 0; int n = 0;
            for (float v : a) { acc += v; if (++n >= 4) { const int s = (int)std::lround(acc / 4.0f * 32767.0f); pcm.push_back((int16_t)std::max(-32768, std::min(32767, s))); n = 0; acc = 0; } }
            std::mutex mu; std::atomic<int> done{0};
            SstvDecoder dec(12000, true, true);
            dec.onMode = [&](uint8_t, const std::string& nm) { std::lock_guard<std::mutex> l(mu); mode = nm; };
            dec.onImageStart = [&](int w, int h) { std::lock_guard<std::mutex> l(mu); d.W = w; d.H = h; d.live.assign((size_t)w*h*3, 0); };
            dec.onLine = [&](int y, int w, const uint8_t* rgb) { std::lock_guard<std::mutex> l(mu); if (y >= 0 && y < d.H && w == d.W) std::memcpy(&d.live[(size_t)y*w*3], rgb, (size_t)w*3); };
            dec.onComplete = [&]() { done++; };
            for (size_t i = 0; i < pcm.size(); i += 1024) dec.process(&pcm[i], (int)std::min<size_t>(1024, pcm.size() - i));
            for (int i = 0; i < 600 && done.load() < 1; i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
        }
        ok(mode == t.want && d.W == W && d.H == H, std::string(t.what) + ": decoded as " + (mode.empty() ? "(nothing)" : mode) + " "
           + std::to_string(d.W) + "×" + std::to_string(d.H) + " (want " + t.want + " 320×120)");
        if (t.colour && d.W == W && d.H == H) {
            // bar 1 (yellow) and bar 6 (blue), mid-height of the bars, away from the edges
            const uint8_t* yl = &d.live[((size_t)(H / 3) * W + W * 3 / 16) * 3];
            const uint8_t* bl = &d.live[((size_t)(H / 3) * W + W * 13 / 16) * 3];
            ok(yl[0] > 180 && yl[1] > 180 && yl[2] < 90 && bl[2] > 150 && bl[0] < 90,
               std::string(t.what) + ": its colour is right (yellow bar " + std::to_string(yl[0]) + "," + std::to_string(yl[1]) + "," + std::to_string(yl[2])
               + "; blue bar " + std::to_string(bl[0]) + "," + std::to_string(bl[1]) + "," + std::to_string(bl[2]) + ")");
        }
    }
}

/** ★★ 12-08 (Stuart: the Air's gallery, "a load that are clean then suddenly cut off") 20 m QSB: a strong picture
 *  faded FULLY under (−60 dB, 0.3 s edges) for 3-7 s at 40 % of the way down, the sender carrying on. It must come out as
 *  ONE picture to the bottom (a noise band where the fade was) — the old 3 s end window split it into 2-3 fragments.
 *  And a sender that STOPS there must still be ended once, near where it stopped. 0.3 noise sigma (≈ 10 dB). */
static int rowsKept(const Decoded& d) {
    if (!d.W) return 0;
    const auto& im = d.atDone.empty() ? d.fin : d.atDone; int last = 0;
    for (int y = 0; y < d.H; y++) { long s = 0; for (int x = 0; x < d.W * 3; x++) s += im[(size_t)y*d.W*3 + x]; if (s) last = y + 1; }
    return last;
}
static void qsbFades() {
    struct Case { Mode m; double fade; };   // fade < 0: the sender stops at the fade
    std::vector<Case> cs;
    for (Mode m : {S1, S2, M2}) for (double f : {3.0, 5.0, 7.0, 15.0, 30.0, -1.0}) cs.push_back({m, f});
    std::vector<Decoded> out(cs.size());
    std::vector<std::thread> th;
    for (size_t i = 0; i < cs.size(); i++) th.emplace_back([&, i] {
        const Card c = makeCard(320, 256);
        auto a = render(schedule(cs[i].m, c, 0.030), 0.0, 0.0, 1u);
        const double fs = 48000, T = a.size() / fs, t0 = 0.4 * T, t1 = cs[i].fade < 0 ? 1e9 : t0 + cs[i].fade, e = 0.3;
        std::mt19937 rng(77 + (unsigned)i); std::normal_distribution<float> nd(0.f, 0.3f);
        for (size_t k = 0; k < a.size(); k++) {
            const double t = k / fs; double g = 1;
            if (t > t0 - e && t < t1 + e) { const double x = t < t0 ? (t0 - t) / e : (t > t1 ? (t - t1) / e : 0); g = 0.001 + 0.999 * std::min(1.0, x); }
            a[k] = (float)(a[k] * g) + nd(rng);
        }
        out[i] = decode(a);
    });
    for (auto& t : th) t.join();
    for (size_t i = 0; i < cs.size(); i++) {
        const Decoded& d = out[i]; const int r = rowsKept(d);
        char w[200];
        if (cs[i].fade > 0) {
            std::snprintf(w, sizeof w, "%s through a %.0f s QSB fade: ONE picture (%d), to the bottom (%d of %d rows)", modeName(cs[i].m), cs[i].fade, d.completes, r, d.H);
            ok(d.completes == 1 && d.H > 0 && r >= d.H - 2, w);
        } else {
            std::snprintf(w, sizeof w, "%s whose sender STOPS at 40 %%: ended once (%d), near there (%d of %d rows)", modeName(cs[i].m), d.completes, r, d.H);
            ok(d.completes == 1 && r >= d.H * 35 / 100 && r <= d.H * 62 / 100, w);
        }
    }
}

/** ★★★ 12-22 (the 14.230 replay 08:30–09:30: a held-open false start swallowed a COMPLETE Scottie S2 that followed with
 *  no header). A Martin M1 whose sender stops 10 % down is held open to its full length (~2 min) — and a Scottie S2 sent
 *  WITHOUT its header 5 s later, over before that, must still come out: the M1 a stub ending near where it stopped (no
 *  noise band), the S2 found while the M1 is held. */
static void heldThenNoVis() {
    const Card c = makeCard(320, 256);
    Sched a = schedule(M1, c, 0.030);
    { double tot = 0; size_t k = 0; for (; k < a.s.size(); k++) { tot += a.s[k].dur; if (tot > 0.66 + 0.10 * 256 * 0.446446) break; } a.s.resize(k); }
    Sched b = schedule(S2, c, 0.030); b.s.erase(b.s.begin(), b.s.begin() + 13);                    // no VIS
    auto au = render(a, 0.0, 0.0, 1u);                                                              // + 10 s of nothing after it
    { const auto bu = render(b, 0.0, 0.0, 2u); au.insert(au.end(), bu.begin(), bu.end()); }
    au.resize(au.size() + (size_t)(40 * 48000), 0.0f);                                              // the M1's full length passes
    std::mt19937 rng(99); std::normal_distribution<float> nd(0.f, 0.3f);
    for (auto& v : au) v += nd(rng);
    std::vector<int16_t> pcm; float acc = 0; int n = 0;
    for (float v : au) { acc += v; if (++n >= 4) { const int q = (int)std::lround(acc / 4.0f * 32767.0f); pcm.push_back((int16_t)std::max(-32768, std::min(32767, q))); n = 0; acc = 0; } }
    struct P { std::string mode; int W = 0, H = 0; std::vector<uint8_t> px; };
    std::vector<P> pics; std::string mode;
    {
        SstvDecoder dec(12000, true, true);
        dec.onMode = [&](uint8_t, const std::string& nm) { mode = nm; };
        dec.onImageStart = [&](int w, int h) { pics.push_back({mode, w, h, std::vector<uint8_t>((size_t)w * h * 3, 0)}); };
        dec.onLine = [&](int y, int w, const uint8_t* rgb) { if (!pics.empty() && y >= 0 && y < pics.back().H && w == pics.back().W) std::memcpy(&pics.back().px[(size_t)y * w * 3], rgb, (size_t)w * 3); };
        for (size_t i = 0; i < pcm.size(); i += 1024) dec.process(&pcm[i], (int)std::min<size_t>(1024, pcm.size() - i));
    }
    auto rows = [](const P& p) { int last = 0; for (int y = 0; y < p.H; y++) { long t = 0; for (int x = 0; x < p.W * 3; x++) t += p.px[(size_t)y * p.W * 3 + x]; if (t) last = y + 1; } return last; };
    char w[200];
    const int r0 = pics.size() > 0 ? rows(pics[0]) : 0, r1 = pics.size() > 1 ? rows(pics[1]) : 0;
    std::snprintf(w, sizeof w, "a held-open M1 stub (%s, %d rows) does not hide a header-less S2 after it (%s, %d of 256 rows; %zu pictures)",
                  pics.size() > 0 ? pics[0].mode.c_str() : "-", r0, pics.size() > 1 ? pics[1].mode.c_str() : "none", r1, pics.size());
    for (size_t i = 2; i < pics.size(); i++) std::printf("    (extra picture %zu: %s, %d rows)\n", i, pics[i].mode.c_str(), rows(pics[i]));
    // (where the S2 starts is the search's own business — found a few lines in, it may start a little early, as before 12-22,
    //  the last lines then a second piece: a 4-line forward walk fixed that here but cut real weak pictures on 14.230)
    ok(pics.size() >= 2 && pics[0].mode == "Martin M1" && r0 <= 256 * 20 / 100 && pics[1].mode == "Scottie S2" && r1 >= 200, w);
}

int main(int argc, char** argv) {
    const bool report = argc > 1 && !std::strcmp(argv[1], "--report");
    std::printf("SSTV quality — synthetic transmissions with a known transmitter clock error, 20 dB SNR\n");
    std::printf("  %-10s %6s %-4s | %-27s | %-27s | %s\n", "mode", "ppm", "", "LIVE slant/frame  offset", "FINAL slant/frame offset", "colour mean/max  redraw");
    struct Case { Mode m; double ppm; double stop; const char* tag; };
    std::vector<Case> cases;
    for (Mode m : {M1, S1, R36, PD120}) for (double p : {0.0, 300.0, -500.0}) cases.push_back({m, p, 0.030, ""});
    // ★ Row 5: a picture that starts LATE — line 0's sync before the decode began. A 12 ms stop bit
    //   moves the picture 18 ms earlier against the VIS hand-off, which otherwise lands ~7 ms early.
    //   The old half-line wrap turned exactly this into a half-line shift.
    for (Mode m : {M1, S1, R36, PD120}) cases.push_back({m, 0.0, 0.012, "late"});
    for (Mode m : {PD50, R72}) for (double p : {0.0, 300.0}) cases.push_back({m, p, 0.030, ""});
    // ★ No VIS at all (2026-10-05): the picture must be found by its sync train and come out as
    //   aligned as one that announced itself.
    for (Mode m : {M1, S1, PD120}) cases.push_back({m, 0.0, 0.030, "novis"});
    // ★ b101 (Stuart 12-01): Scottie S2 and Martin M2 — 14.230's commonest — clean and with the sender's clock off, and a
    //   decoder JOINING mid-picture (no VIS, the first 64 lines gone: the sync train has to find it and place it).
    for (Mode m : {S2, M2}) for (double p : {0.0, 400.0, -300.0}) cases.push_back({m, p, 0.030, ""});
    for (Mode m : {S1, S2, M2}) cases.push_back({m, 0.0, 0.030, "late"});
    for (Mode m : {S1, S2, M1, M2}) cases.push_back({m, 0.0, 0.030, "join"});
    for (Mode m : {S2, M2}) cases.push_back({m, 350.0, 0.030, "join"});
    static const int kJoinLines = 64;
    std::vector<Score> finals(cases.size()), lives(cases.size()), dones(cases.size());
    std::vector<int> completesN(cases.size());
    std::vector<int> redrew(cases.size());
    std::vector<std::string> lastStatus(cases.size());
    std::vector<int> sheared(cases.size());
    // ★ The cases are independent decoders — run them side by side so the suite stays quick.
    std::vector<std::thread> th;
    for (size_t i = 0; i < cases.size(); i++)
        th.emplace_back([&, i] {
            const Mode m = cases[i].m;
            const int W = (m == PD120) ? 640 : 320, H = (m == PD120) ? 496 : ((m == R36 || m == R72) ? 240 : 256);
            const Card c = makeCard(W, H);
            // ★ SSTV_SEED / SSTV_NOISE (--report only) re-run the matrix on other noise, to see the spread.
            const char* es = report ? std::getenv("SSTV_SEED") : nullptr;
            const char* en = report ? std::getenv("SSTV_NOISE") : nullptr;
            Sched sc = schedule(m, c, cases[i].stop);
            if (!std::strcmp(cases[i].tag, "novis")) sc.s.erase(sc.s.begin(), sc.s.begin() + 13);   // the 13 VIS tones
            const bool join = !std::strcmp(cases[i].tag, "join");
            if (join) {   // the VIS, (Scottie's starting pulse) and the first kJoinLines lines: cut at a line's own start
                sc.s.erase(sc.s.begin(), sc.s.begin() + 13);
                const bool sc1 = (m == S1 || m == S2);
                if (sc1) sc.s.erase(sc.s.begin());
                const size_t perLine = (size_t)3 * W + (sc1 ? 4 : 5);   // Scottie: sep G sep B sync porch R · Martin: sync porch G sep B sep R sep
                sc.s.erase(sc.s.begin(), sc.s.begin() + perLine * kJoinLines);
            }
            const int barRows = join ? H*3/4 - kJoinLines : H*3/4;
            auto a = render(sc, cases[i].ppm, en ? std::atof(en) : 0.1,
                                  (es ? (unsigned)std::atoi(es) : 1000u) + (unsigned)i);
            // ★★ 12-22 an end is provisional until the mode's full length (sstv_rx.cpp playStep): a JOINED picture counts
            //   its lines from the join, so its full length lies kJoinLines past the transmission's — the receiver hears on
            if (join) { std::mt19937 r2(4242u + (unsigned)i); std::normal_distribution<double> nz(0.0, 1.0);
                        for (int k = 0; k < (int)(40.0 * 48000); k++) a.push_back((float)((en ? std::atof(en) : 0.1) * nz(r2))); }
            const Decoded d = decode(a);
            lives[i]  = (d.W == W) ? score(d.live, W, H, barRows) : Score{};
            finals[i] = (d.W == W) ? score(d.fin, W, H, barRows) : Score{};
            dones[i]  = (d.W == W) ? score(d.atDone, W, H, barRows) : Score{};
            completesN[i] = d.completes;
            if (const char* dir = std::getenv("SSTV_DUMP_DIR")) {   // --report: the pictures, as PPM, to look at
                auto dump = [&](const std::vector<uint8_t>& img, const char* what) {
                    if (img.empty()) return;
                    char fn[512]; std::snprintf(fn, sizeof fn, "%s/%s_%+.0fppm_%s_%s.ppm", dir, modeName(m), cases[i].ppm, cases[i].tag[0] ? cases[i].tag : "vis", what);
                    for (char* q = fn + std::strlen(dir) + 1; *q; q++) if (*q == ' ') *q = '-';
                    if (FILE* f = std::fopen(fn, "wb")) { std::fprintf(f, "P6\n%d %d\n255\n", d.W, d.H); std::fwrite(img.data(), 1, img.size(), f); std::fclose(f); }
                };
                dump(d.live, "live"); dump(d.atDone, "gallery");
            }
            redrew[i] = d.redrew;
            if (!d.status.empty()) lastStatus[i] = d.status.back();
            for (auto& st : d.status) if (st.find("slant corrected") != std::string::npos) sheared[i] = 1;
        });
    for (auto& t : th) t.join();
    for (size_t i = 0; i < cases.size(); i++) {
        const Score& L = lives[i]; const Score& F = finals[i];
        std::printf("  %-10s %+6.0f %-5s| %8.2f px %8.2f px top %6.2f | %8.2f px %8.2f px     | %5.1f / %5.1f   %s  gallery %+.2f px, %d complete\n",
                    modeName(cases[i].m), cases[i].ppm, cases[i].tag, L.slantFrame, L.offset, L.top, F.slantFrame, F.offset,
                    F.colMean, F.colMax, redrew[i] ? "yes" : "no", dones[i].offset, completesN[i]);
        if (report) std::printf("      last status: %s\n", lastStatus[i].c_str());
    }
    if (report) return 0;

    std::printf("\nAssertions (new decoder):\n");
    for (size_t i = 0; i < cases.size(); i++) {
        const Score& F = finals[i];
        char what[160];
        const char* tg = cases[i].tag;
        // ★★★ THE GATE (ca092485): a picture with no clock error must be SHIFTED, never sheared —
        //     and one with a real 300-500 ppm error must be.
        if (cases[i].ppm == 0) std::snprintf(what, sizeof what, "%s %s 0 ppm: no shear applied", modeName(cases[i].m), tg);
        else std::snprintf(what, sizeof what, "%s %+.0f ppm: the slant was corrected (status says so)", modeName(cases[i].m), cases[i].ppm);
        // ★ b101 a picture JOINED part-way ends short of its frame, so its redraw reports "aligned — signal ended" rather
        //   than the shear: its residual slant below is the test there.
        if (std::strcmp(tg, "join")) ok(sheared[i] == (cases[i].ppm != 0 ? 1 : 0), what);
        std::snprintf(what, sizeof what, "%s %+.0f ppm %s: residual slant %.2f px over the frame (< 1)", modeName(cases[i].m), cases[i].ppm, tg, F.slantFrame);
        ok(std::isfinite(F.slantFrame) && std::fabs(F.slantFrame) < 1.0, what);
        std::snprintf(what, sizeof what, "%s %+.0f ppm %s: constant offset %.2f px (within ±1)", modeName(cases[i].m), cases[i].ppm, tg, F.offset);
        ok(std::isfinite(F.offset) && std::fabs(F.offset) <= 1.0, what);
        std::snprintf(what, sizeof what, "%s %+.0f ppm %s: bar colour error mean %.1f, max %.1f levels (mean < 8, max < 20)",
                      modeName(cases[i].m), cases[i].ppm, tg, F.colMean, F.colMax);
        ok(std::isfinite(F.colMean) && F.colMean < 8.0 && F.colMax < 20.0, what);
        // ★★★ b101 WHAT THE GALLERY SAVES IS THE CORRECTED PICTURE: one `complete`, sent after the redraw — the tap closes
        //     the picture on it, and before b101 it came first, so every background picture was the live one, wrapped.
        const Score& G = dones[i];
        std::snprintf(what, sizeof what, "%s %+.0f ppm %s: ONE complete (%d), and the picture at it is the corrected one (offset %.2f px, slant %.2f px)",
                      modeName(cases[i].m), cases[i].ppm, tg, completesN[i], G.offset, G.slantFrame);
        ok(completesN[i] == 1 && std::isfinite(G.offset) && std::fabs(G.offset - F.offset) < 0.01 && std::fabs(G.slantFrame - F.slantFrame) < 0.01, what);
        // ★★ b101 THE LIVE PICTURE STARTS ON ITS SYNC PULSES: at the top (where it is set) within ±2 px, whatever the VIS
        //    hand-off — it was 16–52 px off, the right edge wrapped down the left, and kept for good when a redraw was refused.
        const Score& L = lives[i];
        //    With the sender's clock off the live picture still slants (only the redraw measures the rate), so rows 2–12
        //    may lean by up to 10 rows of that slant more.
        //    (~1400 line-widths per line at most, PD's pairs halved: |ε| × 10 rows × 1400 px.)
        const double tol = 2.0 + std::fabs(cases[i].ppm) * 1e-6 * 10.0 * 1400.0;
        std::snprintf(what, sizeof what, "%s %+.0f ppm %s: the LIVE picture's start is right at the top (%.2f px, within ±%.1f)", modeName(cases[i].m), cases[i].ppm, tg, L.top, tol);
        ok(std::isfinite(L.top) && std::fabs(L.top) <= tol, what);
    }
    robotFamily();
    qsbFades();
    heldThenNoVis();
    std::printf("%s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
