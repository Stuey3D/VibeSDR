// test-iq-holes.cpp — ★★ b101 A HOLE IN THE IQ KEEPS A WEFAX CHART STRAIGHT, WHEREVER IT CAME IN (2026-12-04). Silent.
//
// The RX888 server 08:35–08:59 UTC: five holes (iqGaps 5, usbDrops 6, usbDropSamples 0) and every background chart received
// across one came out SLICED — Northwood 4610 kHz shifted ~150 px at row ~700. A hole is meant to be bridged with silence of
// its length (BgRunner::bridgePicture, DecoderHost::bridgeHole); a hole from UPSTREAM of the background runner reached it as
// a bare flag, and the RX888 driver never said how long its holes were. Here a synthetic WEFAX chart (start tone, phasing,
// 140 lines with a margin bar, stop tone) is sent as IQ through BgRunner — a plain WEFAX VFO and a WEFAX-stations VFO on the
// same signal — with a hole cut at each way one can come in, and the margin bar's column is measured either side of it in
// the PNG the gallery saved:
//   · none (the reference);
//   · upstream, length known, fed as IQ (feedIq upGapN — the shim's IQ queue, a driver that counts: libairspy, RX888 converter);
//   · upstream, length UNKNOWN — the control: the old behaviour, the chart must shift (proves the measure can see it);
//   · upstream, length measured by the clock (vibe_iq_hole.h ClockMeter, a driver that says only THAT it lost buffers);
//   · the runner's own queue overflowing (the worker held — its existing bridge);
//   · upstream, length known, fed as shared-bank BLOCKS (feedBlock upstreamGapN — the RX888's own path);
//   · a listener's host (DecoderHost::bridgeHole), the audio the shim's listener path bridges.
// Pass: the margin column within ±2 px across the hole. Plus ClockMeter (jitter, whole transfers) and HoleLog (one line).
#include "vibe_bgdecode.h"
#include "vibe_iq_hole.h"
#include "vibe_lrpt_burn.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace vibe;
using cf32 = vibedsp::cf32;
static int fails = 0;
static void ok(bool c, const std::string& w) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", w.c_str()); if (!c) fails++; }
static std::string f1(double v) { char b[32]; std::snprintf(b, sizeof b, "%.1f", v); return b; }
static std::string tmpDir(const char* tag) {
    char t[256]; std::snprintf(t, sizeof t, "%s/iqholes-%s-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp", tag);
    return mkdtemp(t) ? std::string(t) : std::string("/tmp");
}

// ── 1. ClockMeter ──────────────────────────────────────────────────────────────────────────────────────────────────
static void clockMeter() {
    std::printf("── ClockMeter: a hole of unknown length, measured by the clock\n");
    {   // the RX888's reaper: 262144-ADC-sample transfers at 64.8 MS/s (4.05 ms), completion jitter 0–1 ms (2 ms now and then)
        const double rate = 64.8e6, N = 262144;
        std::mt19937 g(3); std::uniform_real_distribution<double> j(0, 1e-3);
        iqhole::ClockMeter m;
        double pos = 0; int okN = 0, tried = 0; double t;
        ok(m.hole(0.01, N, rate, N) < 0, "no baseline yet → -1 (unsized, never a guess)");
        m.reset();
        for (int k = 0; k < 4000; ++k) {
            pos += N;
            const int lose = (k > 100 && k % 250 == 0) ? 1 + (k / 250) % 10 : 0;   // 1…10 transfers lost
            if (lose) pos += lose * N;
            t = pos / rate + 0.003 + j(g) + (k % 97 == 0 ? 1e-3 : 0);
            if (lose) { ++tried; const double L = m.hole(t, N, rate, N, 0); if (std::llround(L) == std::llround(lose * N)) ++okN;
                        else std::printf("    lost %d transfers, measured %.2f\n", lose, L / N); }
            else m.good(t, N, rate);
        }
        ok(okN == tried && tried >= 14, "★ every hole of 1–10 whole transfers measured EXACTLY (" + std::to_string(okN) + " of " + std::to_string(tried) + "), jitter up to 2 ms");
    }
    {   // a generic driver, no quantum: 2.4 MS/s, 16384-sample buffers, 0.2 ms jitter → within the jitter
        const double rate = 2.4e6, N = 16384;
        std::mt19937 g(5); std::uniform_real_distribution<double> j(0, 0.2e-3);
        iqhole::ClockMeter m; double pos = 0, worst = 0;
        for (int k = 0; k < 2000; ++k) {
            pos += N;
            const double lose = (k > 50 && k % 200 == 0) ? 12345.0 * (1 + k / 200) : 0;
            pos += lose;
            const double t = pos / rate + j(g);
            if (lose > 0) worst = std::max(worst, std::fabs(m.hole(t, N, rate) - lose));
            else m.good(t, N, rate);
        }
        ok(worst <= 0.2e-3 * rate + 1, "no quantum: every measure within the arrival jitter (worst " + f1(worst / rate * 1e3) + " ms ≤ 0.2 ms)");
    }
}

// ── 2. HoleLog ─────────────────────────────────────────────────────────────────────────────────────────────────────
static void holeLog() {
    std::printf("── HoleLog: one line a second at most, with a count\n");
    iqhole::HoleLog l;
    l.add(10.0, 131072, iqhole::kCounted);
    ok(l.due(10.0), "the first hole is said at once");
    const std::string a = l.take(10.0, "RX888 MkII (abc)", 32.4e6, 2, 1);
    std::printf("    %s\n", a.c_str());
    ok(a.find("\xc3\x97" "1") != std::string::npos && a.find("driver-counted") != std::string::npos && a.find("4.05 ms") != std::string::npos
       && a.find("into 3 picture decoder(s) (background 2, listeners 1)") != std::string::npos, "…names the source, the length (4.05 ms) and the picture decoders");
    l.add(10.2, 9840, iqhole::kQueue); l.add(10.5, 0, iqhole::kUnknown); l.add(10.8, 5000, iqhole::kMeasured);
    ok(!l.due(10.9), "three more inside the second: not yet");
    ok(l.due(11.0), "…a second on: due");
    const std::string b = l.take(11.0, "RX888 MkII (abc)", 240000, 0, 0);
    std::printf("    %s\n", b.c_str());
    ok(b.find("\xc3\x97" "3") != std::string::npos && b.find("iq-queue+driver-measured+driver-unsized") != std::string::npos
       && b.find("sized 2 of 3") != std::string::npos, "…ONE line for the three: the count, every source, 2 of 3 sized");
    ok(!l.due(20.0), "nothing pending: no line");
}

// ── 3. the chart ───────────────────────────────────────────────────────────────────────────────────────────────────
static const int FS = 48000, SPL = FS / 2, W = 1809, LINES = 140, HOLE_LINE = 70;
static const double BAR0 = 0.66, BAR1 = 0.71;   // the margin bar, as a fraction of the line (~90 px)
/** The chart's audio frequency (Hz) for every 48 kHz sample: noise, start tone, phasing, chart, stop tone, noise. */
static std::vector<float> chartTones(size_t& chartStart) {
    std::vector<float> f;
    std::mt19937 rng(11); std::uniform_real_distribution<double> u(0, 1);
    auto px = [&](double v) { f.push_back((float)(1500.0 + 800.0 * v)); };
    for (int i = 0; i < FS * 2; ++i) px(u(rng));                                                 // noise
    for (int k = 0; k < 10 * SPL; ++k) px(((k * 300 * 2) / FS) & 1 ? 1.0 : 0.0);                 // start tone (300 Hz)
    for (int l = 0; l < 20; ++l) for (int i = 0; i < SPL; ++i) px((double)i / SPL < 0.05 ? 1.0 : 0.0);   // phasing
    chartStart = f.size();
    std::vector<double> row(SPL, 1.0);
    for (int l = 0; l < LINES; ++l) {
        if (l % 6 == 0) {   // paper with short strokes held a few lines — a chart, not a static page — clear of the bar
            std::fill(row.begin(), row.end(), 1.0);
            std::uniform_int_distribution<int> at(0, SPL - 600);
            for (int k = 0; k < 40; ++k) { const int a = at(rng); const double x = (double)a / SPL;
                                           if (x > BAR0 - 0.06 && x < BAR1 + 0.03) continue;
                                           for (int i = 0; i < 260; ++i) row[(size_t)(a + i)] = 0.0; }   // ≤ 20 px
            if (l % 12 == 0) for (int i = 0; i < SPL / 2; ++i) row[(size_t)i] = 0.0;                        // a rule
        }
        for (int i = 0; i < SPL; ++i) { const double x = (double)i / SPL; px(x >= BAR0 && x < BAR1 ? 0.0 : row[(size_t)i]); }
    }
    for (int k = 0; k < 5 * FS; ++k) px(((k * 450 * 2) / FS) & 1 ? 1.0 : 0.0);                  // stop tone (450 Hz)
    for (int i = 0; i < FS * 3; ++i) px(u(rng));
    return f;
}

/** The margin bar's column in each row of a saved chart: {start x, run length}; the longest dark run, round the line. */
static std::vector<std::pair<int, int>> barColumns(const std::vector<uint8_t>& rgb, int w, int h) {
    std::vector<std::pair<int, int>> v;
    for (int y = 0; y < h; ++y) {
        int best = 0, bestAt = -1, run = 0, at = 0;
        for (int k = 0; k < 2 * w; ++k) {
            const int x = k % w; const uint8_t* p = &rgb[((size_t)y * w + x) * 3];
            if ((p[0] + p[1] + p[2]) / 3 < 100) { if (!run) at = x; if (++run > best && run <= w) { best = run; bestAt = at; } }
            else run = 0;
        }
        v.push_back({ bestAt, best });
    }
    return v;
}
static int circ(int d, int w) { d %= w; if (d > w / 2) d -= w; if (d < -w / 2) d += w; return d; }
static int median(std::vector<int> v) { if (v.empty()) return -1; std::sort(v.begin(), v.end()); return v[v.size() / 2]; }

/** Every WEFAX chart in the gallery: the bar's column before the hole and after it (median of the rows that show it). */
struct Shift { int charts = 0; int worst = 0; int before = -1, after = -1; std::string what; };
static Shift measure(gallery::Store& s) {
    Shift r;
    const std::string list = s.listJson("wefax", 20);
    const int barW = (int)std::lround((BAR1 - BAR0) * W);
    for (size_t at = list.find("\"f\":"); at != std::string::npos; at = list.find("\"f\":", at + 1)) {
        std::string p, ct;
        if (!s.resolve(gallery::lineStr(list.substr(at - 1), "f"), p, ct)) continue;
        FILE* f = std::fopen(p.c_str(), "rb"); std::string png; char b[65536]; size_t k;
        while (f && (k = std::fread(b, 1, sizeof b, f)) > 0) png.append(b, k);
        if (f) std::fclose(f);
        int w = 0, h = 0; std::vector<uint8_t> rgb;
        if (!vibelrpt::burn::decodeRgb(png, w, h, rgb).empty() || w != W) { r.what += " [undecodable " + p + "]"; continue; }
        const auto cols = barColumns(rgb, w, h);
        std::vector<int> good;
        for (int y = 0; y < h; ++y) if (std::abs(cols[(size_t)y].second - barW) <= barW / 5) good.push_back(cols[(size_t)y].first);
        if (good.size() < 60) { r.what += " [" + std::to_string(good.size()) + " bar rows of " + std::to_string(h) + "]"; continue; }
        // the chart rows in order: the first 40 and the last 40 that show the bar (the hole is at line 70 of 140)
        const size_t n = std::min<size_t>(40, good.size() / 3);
        const int b0 = median(std::vector<int>(good.begin(), good.begin() + (long)n));
        const int b1 = median(std::vector<int>(good.end() - (long)n, good.end()));
        const int d = circ(b1 - b0, w);
        ++r.charts;
        if (std::abs(d) >= std::abs(r.worst)) { r.worst = d; r.before = b0; r.after = b1; }
        r.what += " [" + std::to_string(w) + "x" + std::to_string(h) + " bar " + std::to_string(b0) + "→" + std::to_string(b1) + " = " + std::to_string(d) + " px]";
    }
    return r;
}

enum class Entry { None, UpKnown, UpUnknown, UpMeasured, RunnerQueue, BlocksKnown };
static const char* entryName(Entry e) {
    switch (e) {
    case Entry::None: return "no hole";
    case Entry::UpKnown: return "upstream, length known (feedIq)";
    case Entry::UpUnknown: return "upstream, length UNKNOWN (the old way — control)";
    case Entry::UpMeasured: return "upstream, length measured by the clock (ClockMeter → feedIq)";
    case Entry::RunnerQueue: return "the runner's own queue overflowing (worker held)";
    case Entry::BlocksKnown: return "upstream, length known, shared-bank blocks (feedBlock)";
    }
    return "?";
}

static Shift runChart(Entry e, const std::vector<float>& tones, size_t chartStart, size_t holeN) {
    std::printf("── %s\n", entryName(e));
    gallery::Store s; s.setDir(tmpDir("chart"));
    FileSlots slots("", [] { return 4; });
    const double fs = 240000, centre = 4600000, dial = 4608100;   // Northwood GYA 4610 kHz: its dial 1.9 kHz below
    const int up = (int)(fs / FS);
    bg::BgRunner r;
    bg::BgRunner::Params p;
    p.profileIdx = 0; p.sampleRate = fs; p.centreHz = centre; p.slots = &slots; p.store = &s;
    p.profile.centreHz = centre;
    bg::Vfo stations; stations.hz = 0; stations.mode = "usb"; stations.dec = "wefax-stations"; stations.fax = { 4610000 };
    p.profile.vfos = { bg::Vfo{dial, "usb", "wefax"}, stations };
    const bool blocks = e == Entry::BlocksKnown;
    if (blocks) { p.sharedFront = true; p.fftSize = 16384; }
    r.start(p);
    std::unique_ptr<vibedsp::Channelizer> chan;
    if (blocks) chan.reset(new vibedsp::Channelizer(p.fftSize));
    // the hole: at line HOLE_LINE + 0.3 of the chart, in IQ samples
    const size_t holeAt = (chartStart + (size_t)HOLE_LINE * SPL + SPL * 3 / 10) * (size_t)up;
    // UpMeasured: the driver's buffers (2048) and its clock; the hole is whole buffers, as a USB driver loses them
    const size_t drvN = 2048;
    const size_t holeLen = e == Entry::UpMeasured ? (holeN + drvN / 2) / drvN * drvN : holeN;
    iqhole::ClockMeter meter; std::mt19937 jg(17); std::uniform_real_distribution<double> jit(0, 0.25e-3);
    double measured = -2;
    std::mt19937 ng(23); std::normal_distribution<float> nd(0.0f, 0.003f);
    std::vector<cf32> buf; buf.reserve(drvN);
    // the signal, sample by sample (its own clock: a hole skips samples, the phase runs on)
    struct Gen {
        const std::vector<float>& t; int up; double fs, off; std::mt19937& g; std::normal_distribution<float>& nd;
        size_t a = 0; int k = 0; double ph = 0; size_t idx = 0;
        bool next(cf32& x) {
            if (a >= t.size()) return false;
            ph += 2 * M_PI * (off + t[a]) / fs; if (ph > M_PI) ph -= 2 * M_PI;
            x = cf32((float)(0.1 * std::cos(ph)) + nd(g), (float)(0.1 * std::sin(ph)) + nd(g));
            ++idx; if (++k == up) { k = 0; ++a; }
            return true;
        }
    } gen{tones, up, fs, dial - centre, ng, nd};
    bool pendGap = false; size_t pendN = 0;
    bool blkGap = false; size_t blkN = 0;
    auto pace = [&] {
        while (r.queuedForTest() > 40000 || r.hostsQueuedForTest() > 2 * 48000) std::this_thread::sleep_for(std::chrono::microseconds(500));
    };
    auto deliver = [&](std::vector<cf32>& v) {
        if (v.empty()) return;
        if (e == Entry::UpMeasured) {   // the driver's clock: this buffer arrived when its last sample was captured (+ jitter)
            const double t = (double)gen.idx / fs + 0.002 + jit(jg);
            if (pendGap) { measured = meter.hole(t, (double)v.size(), fs, (double)drvN); pendN = measured > 0 ? (size_t)measured : 0; }
            else meter.good(t, (double)v.size(), fs);
        }
        if (blocks) {
            if (pendGap) { blkGap = true; blkN += pendN; }
            chan->feed(v.data(), (int)v.size(), [&](const cf32* bins, int nb) {
                r.feedBlock(bins, nb, chan->blockIndex(), NAN, std::exchange(blkGap, false), std::exchange(blkN, (size_t)0));
            });
        } else r.feedIq(v.data(), (int)v.size(), NAN, pendGap, pendN);
        pendGap = false; pendN = 0;
        v.clear();
        pace();
    };
    bool holeDone = e == Entry::None;
    cf32 x;
    while (gen.next(x)) {
        const size_t i = gen.idx - 1;
        if (!holeDone && i >= holeAt) {
            if (e == Entry::RunnerQueue) {
                // ★ the worker is held: the DSP side holds its chunks, then sheds the oldest past kHeldSec — the hole
                deliver(buf);
                holeDone = true;
                auto lk = r.holdQueueForTest();
                std::vector<cf32> v{x};
                for (size_t made = 1; made < (size_t)(0.45 * fs) && gen.next(x); ++made) {
                    v.push_back(x);
                    if (v.size() == drvN) { r.feedIq(v.data(), (int)v.size()); v.clear(); }
                }
                if (!v.empty()) r.feedIq(v.data(), (int)v.size());
                lk.unlock();
                continue;
            }
            if (i < holeAt + holeLen) continue;   // ★ the radio lost these samples (the signal's clock ran on)
            holeDone = true;
            deliver(buf);                          // what came before the hole, in its own buffer
            pendGap = true;
            pendN = (e == Entry::UpKnown || e == Entry::BlocksKnown) ? holeLen : 0;
        }
        buf.push_back(x);
        if (buf.size() == drvN) deliver(buf);
    }
    deliver(buf);
    for (int w = 0; w < 2000 && (r.queuedForTest() > 0 || r.hostsQueuedForTest() > 0); ++w) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::this_thread::sleep_for(std::chrono::milliseconds(800));
    const uint64_t hostDrops = r.hostsDroppedForTest(), bridged = r.bridgedPictureSamples(), dropped = r.droppedSamples();
    r.stop();
    if (e == Entry::UpMeasured)
        ok(std::llround(measured) == (long long)holeLen, "the clock measured the hole: " + f1(measured) + " samples (cut " + std::to_string(holeLen) + ")");
    ok(hostDrops == 0, "no decoder fell behind (dropped audio " + std::to_string((unsigned long long)hostDrops) + ") — any shift is the hole's");
    const Shift sh = measure(s);
    std::printf("    hole %s ms; runner dropped %llu, bridged %llu (per VFO); charts:%s\n", f1((e == Entry::RunnerQueue ? dropped : holeLen) * 1000.0 / fs).c_str(),
                (unsigned long long)dropped, (unsigned long long)bridged, sh.what.c_str());
    return sh;
}

/** A listener's host: the audio after the hole is bridged with DecoderHost::bridgeHole (the shim's listener path). */
static Shift runListener(const std::vector<float>& tones, size_t chartStart, size_t holeFrames, bool bridge) {
    std::printf("── a listener's WEFAX host, %s\n", !holeFrames ? "no hole (its reference)" : bridge ? "the hole bridged (bridgeHole)" : "the hole left out (control)");
    gallery::Store s; s.setDir(tmpDir("listener"));
    DecoderHost::Env e;
    e.dialHz = [] { return 4608100.0; }; e.rfOfAudio = [](double a) { return 4608100.0 + a; };
    gallery::Store* st = &s;
    e.tap = [st](const std::string& ext, const std::string& msg) -> DecoderTapPtr {
        gallery::Meta m; m.kind = bg::galleryKindFor(ext, msg); if (m.kind.empty()) return nullptr;
        m.origin = "live"; m.freqHz = 4608100; m.mode = "usb"; m.decoder = "wefax";
        return bg::makeGalleryTap(*st, m);
    };
    DecoderHost h(e, "listener-1");
    h.start("wefax", "{\"lpm\":120,\"carrier\":1900,\"deviation\":400,\"image_width\":1809,\"use_phasing\":true,\"auto_start\":true,\"auto_stop\":true}");
    const size_t holeAt = chartStart + (size_t)HOLE_LINE * SPL + SPL * 3 / 10;
    std::vector<float> a(4800); double ph = 0; size_t n = 0;
    auto flush = [&] { if (!n) return; h.feed(a.data(), (int)n); n = 0; while (h.queued() > 48000) std::this_thread::sleep_for(std::chrono::milliseconds(1)); };
    for (size_t i = 0; i < tones.size(); ++i) {
        ph += 2 * M_PI * tones[i] / FS; if (ph > M_PI) ph -= 2 * M_PI;
        if (i >= holeAt && i < holeAt + holeFrames) { if (i == holeAt) flush(); continue; }
        if (holeFrames && i == holeAt + holeFrames) { flush(); if (bridge) h.bridgeHole((double)holeFrames / FS); }
        a[n++] = (float)(0.4 * std::sin(ph));
        if (n == a.size()) flush();
    }
    flush();
    for (int w = 0; w < 500 && h.queued() > 0; ++w) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    h.shutdown();
    const Shift sh = measure(s);
    std::printf("    hole %s ms; charts:%s\n", f1(holeFrames * 1000.0 / FS).c_str(), sh.what.c_str());
    return sh;
}

// ── 4. --ab: a RECORDED chart through the same background chain (the tracking filter A/B, 12-04) ──────────────────────
/* test-iq-holes --ab FILE.cu8 RATE DIAL_HZ STATION_HZ OUTDIR [START_S END_S]
 *   A real recording (u8 IQ, the dial at DC — raw IQ out of a USB listener) through BgRunner exactly as the RX888 decodes
 *   it in the background: a WEFAX-stations VFO for STATION_HZ, its slice → the radar canceller (production's switch) →
 *   the FM tracking filter → the demodulator → the decoder → the gallery's finished PNG. The tracker's hold is the
 *   process's (DecoderHost::trackerHeld, VIBE_TRACKER=1 lifts it), so the A/B is two runs of this, identical but for that.
 *   Every chart the gallery saved is copied to OUTDIR (chart_N.png + chart_N.json, its gallery line) and every log line
 *   the chain says (start / stop tone, phasing, canceller, hourly tone counts every 5 min) is printed with the IQ time.
 *   VIBE_AB_NOISE=σ adds the same white noise to every run (a strong recording made weak, its clean decode the reference). */
static double g_abT = 0;
static int abRun(int argc, char** argv) {
    if (argc < 7) { std::fprintf(stderr, "usage: test-iq-holes --ab FILE.cu8 RATE DIAL_HZ STATION_HZ OUTDIR [START_S END_S]\n"); return 2; }
    const char* file = argv[2]; const double fs = std::atof(argv[3]), dial = std::atof(argv[4]), station = std::atof(argv[5]);
    const std::string out = argv[6];
    const double t0 = argc > 7 ? std::atof(argv[7]) : 0, t1 = argc > 8 ? std::atof(argv[8]) : 1e12;
    std::printf("A/B run: %s, %.0f S/s, dial %.0f Hz, station %.0f Hz, tracker %s, %.0f–%s s\n", file, fs, dial, station,
                DecoderHost::trackerHeld() ? "HELD (off)" : "hold lifted (AUTO)", t0, t1 > 1e11 ? "end" : std::to_string((int)t1).c_str());
    // ★ VIBE_AB_RADAR=0: the radar canceller off for this run (DecoderHost::radarOffForTest — the test hook
    //   test-periodic-cancel --bg uses); unset / 1 = production's (on, centred, auto-engaging)
    if (const char* rv = std::getenv("VIBE_AB_RADAR")) if (*rv == '0') DecoderHost::radarOffForTest().store(true);
    // ★ VIBE_AB_TRACKER=force: the tracking filter FORCED ON (FmTracker::On) — not AUTO's CNR window, not the hold
    if (const char* tv = std::getenv("VIBE_AB_TRACKER")) if (std::strcmp(tv, "force") == 0) DecoderHost::trackerForceOnForTest().store(true);
    if (DecoderHost::trackerForceOnForTest().load()) std::printf("tracking filter: FORCED ON\n");
    std::printf("radar canceller: %s\n", DecoderHost::radarCancelFor("wefax") == DecoderHost::RadarMode::Off ? "OFF (VIBE_AB_RADAR=0)" : "as production");
    FILE* in = std::fopen(file, "rb");
    if (!in) { std::perror(file); return 2; }
    gallery::Store s; s.setDir(tmpDir("ab"));
    FileSlots slots("", [] { return 4; });
    bg::BgRunner r;
    bg::BgRunner::Params p;
    p.profileIdx = 0; p.sampleRate = fs; p.centreHz = dial; p.slots = &slots; p.store = &s;
    p.profile.centreHz = dial;
    p.wefaxHourSecs = 300;
    p.log = [](const std::string& m) { std::printf("[%7.1f s] %s\n", g_abT, m.c_str()); std::fflush(stdout); };
    bg::Vfo stations; stations.hz = 0; stations.mode = "usb"; stations.dec = "wefax-stations"; stations.fax = { station };
    p.profile.vfos = { stations };
    r.start(p);
    const size_t N = 4096;
    std::vector<uint8_t> raw(2 * N); std::vector<cf32> v(N);
    // ★ VIBE_AB_NOISE=σ: white Gaussian noise added per component (in float, after the u8 → ±1 scale), the SAME noise every
    //   run (fixed seed) — a strong recording made weak, so the clean decode is the reference both arms are judged against
    const double noiseSigma = std::getenv("VIBE_AB_NOISE") ? std::atof(std::getenv("VIBE_AB_NOISE")) : 0.0;
    std::mt19937 nrng(1234); std::normal_distribution<float> nd(0.0f, (float)std::max(noiseSigma, 1e-9));
    if (noiseSigma > 0) std::printf("added noise: σ %.4f per component\n", noiseSigma);
    const long long first = (long long)(t0 * fs);
    if (first > 0) std::fseek(in, first * 2, SEEK_SET);
    long long pos = first;
    for (;;) {
        const size_t got = std::fread(raw.data(), 2, N, in);
        if (!got) break;
        for (size_t k = 0; k < got; ++k) v[k] = cf32((raw[2 * k] - 127.5f) / 128.0f, (raw[2 * k + 1] - 127.5f) / 128.0f);
        if (noiseSigma > 0) for (size_t k = 0; k < got; ++k) v[k] += cf32(nd(nrng), nd(nrng));
        r.feedIq(v.data(), (int)got, NAN);
        pos += (long long)got; g_abT = pos / fs;
        while (r.queuedForTest() > 40000 || r.hostsQueuedForTest() > 2 * 48000) std::this_thread::sleep_for(std::chrono::microseconds(500));
        if (g_abT >= t1) break;
    }
    std::fclose(in);
    for (int w = 0; w < 4000 && (r.queuedForTest() > 0 || r.hostsQueuedForTest() > 0); ++w) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::this_thread::sleep_for(std::chrono::milliseconds(800));
    const uint64_t hostDrops = r.hostsDroppedForTest();
    r.stop();
    std::printf("decoder audio dropped: %llu (must be 0 for a fair A/B)\n", (unsigned long long)hostDrops);
    const std::string list = s.listJson("wefax", 200);
    int n = 0;
    for (size_t at = list.find("\"f\":"); at != std::string::npos; at = list.find("\"f\":", at + 1)) {
        std::string path, ct;
        if (!s.resolve(gallery::lineStr(list.substr(at - 1), "f"), path, ct)) continue;
        const size_t a = list.rfind('{', at), b = list.find("\n", at);
        const std::string line = list.substr(a, (b == std::string::npos ? list.size() : b) - a);
        const std::string dst = out + "/chart_" + std::to_string(++n) + ".png";
        FILE* f = std::fopen(path.c_str(), "rb"); FILE* g = std::fopen(dst.c_str(), "wb"); char buf[65536]; size_t k;
        while (f && g && (k = std::fread(buf, 1, sizeof buf, f)) > 0) std::fwrite(buf, 1, k, g);
        if (f) std::fclose(f);
        if (g) std::fclose(g);
        if (FILE* j = std::fopen((out + "/chart_" + std::to_string(n) + ".json").c_str(), "wb")) { std::fputs(list.c_str(), j); std::fclose(j); }
        std::printf("saved %s ← %s\n", dst.c_str(), path.c_str());
    }
    std::printf("%d chart(s) saved\n", n);
    return hostDrops == 0 ? 0 : 1;
}

int main(int argc, char** argv) {
    if (argc >= 2 && std::strcmp(argv[1], "--ab") == 0) return abRun(argc, argv);
    clockMeter();
    holeLog();
    size_t chartStart = 0;
    const std::vector<float> tones = chartTones(chartStart);
    const size_t hole = 9840;   // 41 ms at 240 kS/s — the ~150 px Northwood slid by
    /* ★ Measured AGAINST THE SAME CHART WITH NO HOLE: the decoder's own lean (the bar drifts a few px over the chart from the
     *   free-running line clock, hole or none) is the reference's too, so what is left is the hole's alone. */
    const int tol = 2;
    const Shift ref = runChart(Entry::None, tones, chartStart, 0);
    ok(ref.charts == 2 && std::abs(ref.worst) <= 10, "reference: both VFOs' charts saved (the bar leans " + std::to_string(ref.worst)
       + " px over the chart with no hole — the decoder's own, subtracted below)");
    {
        const Shift s = runChart(Entry::UpUnknown, tones, chartStart, hole);
        ok(s.charts == 2 && std::abs(s.worst - ref.worst) > 20, "control: an upstream hole of unknown length SLICES the chart (" + std::to_string(s.worst - ref.worst)
           + " px; 41 ms = " + f1(0.041 * W / 0.5) + " px of a 0.5 s line) — the 12-04 picture, reproduced");
    }
    for (Entry e : { Entry::UpKnown, Entry::UpMeasured, Entry::RunnerQueue, Entry::BlocksKnown }) {
        const Shift s = runChart(e, tones, chartStart, hole);
        ok(s.charts == 2 && std::abs(s.worst - ref.worst) <= tol, std::string("★★ ") + entryName(e) + ": both charts straight across the hole ("
           + std::to_string(s.worst - ref.worst) + " px against the reference, ±" + std::to_string(tol) + ")");
    }
    {
        const size_t hf = hole / 5;   // the same 41 ms at 48 kHz
        const Shift lref = runListener(tones, chartStart, 0, false);
        const Shift c = runListener(tones, chartStart, hf, false);
        ok(lref.charts == 1 && c.charts == 1 && std::abs(c.worst - lref.worst) > 20, "listener control: left out, the chart slides (" + std::to_string(c.worst - lref.worst) + " px)");
        const Shift s = runListener(tones, chartStart, hf, true);
        ok(s.charts == 1 && std::abs(s.worst - lref.worst) <= tol, "★★ listener: bridged, the chart stays straight (" + std::to_string(s.worst - lref.worst) + " px against its reference)");
    }
    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
