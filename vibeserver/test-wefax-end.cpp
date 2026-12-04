// test-wefax-end.cpp — b101 A WEFAX CHART ALWAYS ENDS (Stuart 12-04). On the RX888, background WEFAX 7533.1 kHz (Wiluna VMW)
// stayed "in chart" from 20:14 to 02:35 UTC: the decoder's noise rule ended the chart INSIDE the decoder, but nothing told
// the gallery, so its copy stayed open (its capture window running on) until the server restarted — and a VFO whose audio
// stops altogether (paused for a listener, the budget) never sees a noise line at all. Now:
//   1. the decoder: a background chart that goes to noise for an hour is PAUSED within ~kPauseSec (nothing drawn after),
//      ended ONCE when its expected length has passed (onEnd), and the next start tone begins a new one;
//   2. through a DecoderHost and the gallery tap: the chart goes to noise → saved PARTIAL at once (0x06), not held open;
//   3. the audio simply STOPS mid-chart → the watchdog ends it after its no-line time and the gallery saves it PARTIAL;
//      midPicture() is false again;
//   4. the hard maximum: a chart still "receiving" past the longest a chart can be is ended.
//   5. ★★★ A BLANK TAIL (decoders/radiofax_blank.h — Pinneberg 7880, 12-04 08:17: the chart, then 1670 rows of DWD's idle
//      carrier, plain white, to the 3000-line cap): the decoder ends it after kEndRows blank rows and the gallery saves the
//      chart without them; a SPARSE chart (a frame round an empty ocean, labels 350 rows apart, one thin meridian alone)
//      is never cut; and on the WEFAX corpus (~/VibeSDR-test-audio, when present) no chart is cut where content follows.
//   6. ★★★ TWO CHARTS ARE NEVER ONE, A FADE IS NOT AN END (Stuart 12-04 — Northwood 8040 14:12: the stop tone missed, the next
//      chart a minute later joined on; "if we rely on the tones we will lose our DX ones"): a chart, no stop tone, 60 s of
//      noise, the next chart's start tone → two charts (decoder and gallery), GYA's short 8-line start tone with a dud line
//      included; the same with NO start tone but its phasing → two; a 20 s fade mid-chart → one chart; a 90 s fade, then
//      the picture back → ONE chart, every row after the gap on the row its time says (time-locked), the gap grey; a fade,
//      then the next chart's start tone → two; a fade past the chart's expected length, then the next chart with no tone and
//      no phasing → two, never appended; the static foot of a chart that never comes back trimmed to the picture + 8 rows;
//      a decoder attached halfway through a chart (no start tone, no phasing) draws it at once and the gallery keeps it,
//      PARTIAL — a listener's from its very first line.
// Silent.
#include "vibe_bgdecode.h"
#include "vibe_lrpt_burn.h"   // (a PNG reader for the corpus check)

#include <dirent.h>
#include <functional>
#include <fstream>
#include <sstream>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace vibe;
static int fails = 0;
static void ok(bool c, const std::string& w) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", w.c_str()); if (!c) fails++; }

static const int FS = 48000, SPL = FS / 2;   // 120 LPM
struct Synth {
    std::vector<int16_t> out; double ph = 0; std::mt19937 rng{1};
    void tone(double v) { ph += 2 * M_PI * (1500.0 + 800.0 * v) / FS; out.push_back((int16_t)std::lrint(12000.0 * std::sin(ph))); }
    void noise(int n) { std::normal_distribution<double> g(0, 1); for (int i = 0; i < n; ++i) out.push_back((int16_t)std::lrint(std::max(-32000.0, std::min(32000.0, 9000.0 * g(rng))))); }
    void startTone(int lines = 10) { for (int k = 0; k < lines * SPL; ++k) tone(((k * 300 * 2) / FS) & 1 ? 1.0 : 0.0); }
    /** GYA's start tone as the RX888 heard it (12-04 11:36, gya_8038100): 8 lines, one of them a dud (read 0.99 of 10) */
    void startToneGya() { startTone(4); flat(1, 0.5); startTone(3); }
    /** a chart whose every line can be told apart: one black stroke a line, its place from the line's number (held 4 lines) */
    static double strokeAt(int l) { const double v = std::sin((l / 4) * 12.9898 + 0.5) * 43758.5453; return (v - std::floor(v)) * 0.88 + 0.03; }
    /** the last `samples` made weak: noise added (σ in int16 units) — a chart, its tones or its phasing heard through static */
    void weaken(size_t from, double sigma) { std::normal_distribution<double> g(0, 1); for (size_t i = from; i < out.size(); ++i) out[i] = (int16_t)std::lrint(std::max(-32000.0, std::min(32000.0, out[i] + sigma * g(rng)))); }
    void indexed(int from, int lines) {
        for (int l = from; l < from + lines; ++l) {
            const double a = strokeAt(l);
            for (int i = 0; i < SPL; ++i) { const double x = (double)i / SPL; tone((x >= a && x < a + 0.04) || (x > 0.95 && x < 0.953) ? 0.0 : 1.0); }
        }
    }
    void phasing(int lines = 60) { for (int l = 0; l < lines; ++l) for (int i = 0; i < SPL; ++i) tone((double)i / SPL < 0.05 ? 1.0 : 0.0); }
    void stopTone(int lines = 10) { for (int k = 0; k < lines * SPL; ++k) tone(((k * 450 * 2) / FS) & 1 ? 1.0 : 0.0); }
    void flat(int lines, double v) { for (int k = 0; k < lines * SPL; ++k) tone(v); }
    /** DWD's idle carrier after a chart (2320 Hz: whiter than white), a click — a short black dash — every `every` lines */
    void idle(int lines, int every = 0) {
        for (int l = 0; l < lines; ++l) for (int i = 0; i < SPL; ++i) tone(every && l % every == every / 2 && i >= 9000 && i < 9060 ? 0.0 : 1.025);
    }
    /** a SPARSE chart: white, and only what `ink(line, x)` (x 0 … 1 across the line) says is black */
    template <class F> void sparse(int lines, F ink) { for (int l = 0; l < lines; ++l) for (int i = 0; i < SPL; ++i) tone(ink(l, (double)i / SPL) ? 0.0 : 1.0); }
    void chart(int lines, unsigned seed) {   // paper with strokes held a few lines (a chart, not static)
        std::mt19937 r(seed); std::vector<double> row(SPL, 1.0);
        for (int l = 0; l < lines; ++l) {
            if (l % 6 == 0) { std::fill(row.begin(), row.end(), 1.0); std::uniform_int_distribution<int> at(0, SPL - 400);
                              for (int k = 0; k < 30; ++k) { const int a = at(r); for (int i = 0; i < 300; ++i) row[(size_t)(a + i)] = 0.0; } }
            for (int i = 0; i < SPL; ++i) tone(row[(size_t)i]);
        }
    }
};

static void decoderNoise() {
    std::printf("── the decoder: a background chart, then an hour of noise\n");
    Synth s; s.noise(SPL * 4); s.startTone(); s.phasing(); s.chart(300, 3);
    const size_t chartEnd = s.out.size();
    s.noise(SPL * 2 * 60 * 60);                 // an hour
    s.startTone(); s.phasing(); s.chart(100, 4);
    WefaxDecoder::Config c; c.autoStart = true; c.autoStop = true;
    WefaxDecoder d(FS, c);
    int starts = 0, ends = 0; size_t endAt = 0, pos = 0;
    d.onStart = [&] { ++starts; };
    d.onEnd = [&] { ++ends; if (!endAt) endAt = pos; };
    uint32_t maxLine = 0; bool shownLate = false;
    d.onLine = [&](uint32_t n, uint32_t, const uint8_t*) { if (endAt) return; maxLine = std::max(maxLine, n);
                                                          if (pos > chartEnd + (size_t)FS * 45 && d.paused() && n > 300 + 60 + 40) shownLate = true; };
    for (; pos < s.out.size(); pos += 4800) d.process(&s.out[pos], (int)std::min<size_t>(4800, s.out.size() - pos));
    const double after = endAt > chartEnd ? (double)(endAt - chartEnd) / FS : -1;
    ok(ends == 1, "ended once (" + std::to_string(ends) + ") — " + std::to_string((int)after) + " s into the noise");
    ok(!shownLate && maxLine <= 300 + 60 + 40, "…nothing shown after ~30 s of it, and only a few lines of it ever drawn (last line " +
       std::to_string(maxLine) + ": the chart's 300, its noise until the pause, 8 kept)");
    // the chart began ~35 s in (start tone + phasing), ran 150 s; expected length 12 min from its first line
    ok(after > 400 && after <= 600, "…ended when its expected length (12 min from its first line) had passed");
    ok(starts == 2, "the next start tone began a new chart (" + std::to_string(starts) + " starts)");
}

/** ★★★ Guangzhou XSQ 12629.25 (12-02, −3 dB, 1809×3000): the margin bar, dark in every line, carried ~1,200 lines of noise
 *  to the 3,000-line cap. A chart with a dark stripe 2/3 across, then noise in which the stripe runs on: ended within
 *  the noise rule's time, the stripe notwithstanding. */
static void decoderStripe() {
    std::printf("── the decoder: a chart with a margin bar 2/3 across, then noise in which the bar persists\n");
    Synth s; s.noise(SPL * 4); s.startTone(); s.phasing();
    std::mt19937 r(9); std::uniform_real_distribution<double> u(0, 1);
    auto line = [&](bool chart, int l) {
        for (int i = 0; i < SPL; ++i) {
            const double x = (double)i / SPL;
            if (x > 0.66 && x < 0.71) { s.tone(0.0); continue; }   // the bar
            if (chart) s.tone((l / 6 + i / 400) % 7 == 0 ? 0.0 : 1.0); else s.tone(u(r));
        }
    };
    for (int l = 0; l < 300; ++l) line(true, l);
    const size_t chartEnd = s.out.size();
    for (int l = 0; l < 1500; ++l) line(false, l);
    WefaxDecoder::Config c; c.autoStart = true; c.autoStop = true;
    WefaxDecoder d(FS, c);
    int ends = 0; size_t endAt = 0, pos = 0;
    d.onEnd = [&] { ++ends; if (!endAt) endAt = pos; };
    for (; pos < s.out.size(); pos += 4800) d.process(&s.out[pos], (int)std::min<size_t>(4800, s.out.size() - pos));
    const double after = endAt > chartEnd ? (double)(endAt - chartEnd) / SPL : -1;
    ok(ends == 1 && after > 0 && after <= 1300, "ended " + std::to_string(after > 0 ? (int)after : -1) + " lines into the barred noise (paused, then over at "
       "its expected length — it ran to the 3,000 cap)");
}

struct Run {
    gallery::Store store; std::string dir;
    std::unique_ptr<DecoderHost> h;
    explicit Run(const std::string& name) {
        dir = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp") + "/test-wefax-end-" + name;
        std::system(("rm -rf '" + dir + "' && mkdir -p '" + dir + "'").c_str());
        store.setDir(dir);
        DecoderHost::Env e;
        e.dialHz = [] { return 7533100.0; }; e.rfOfAudio = [](double a) { return 7533100.0 + a; };
        gallery::Store* st = &store;
        e.tap = [st](const std::string& ext, const std::string& msg) -> DecoderTapPtr {
            gallery::Meta m; m.kind = bg::galleryKindFor(ext, msg); if (m.kind.empty()) return nullptr;
            m.origin = "background"; m.freqHz = 7533100; m.mode = "usb"; m.decoder = "wefax"; m.profile = "Profile 1";
            if (std::getenv("WEFAX_TEST_LOG")) return bg::makeGalleryTap(*st, m, nullptr, [](const std::string& t) { std::fprintf(stderr, "    gallery: %s\n", t.c_str()); }, "tap");
            return bg::makeGalleryTap(*st, m);
        };
        e.wefaxHourly = "background VFO 1 (7533.1 kHz USB)";
        if (std::getenv("WEFAX_TEST_LOG")) e.log = [](const std::string& m) { std::fprintf(stderr, "    log: %s\n", m.c_str()); };
        h.reset(new DecoderHost(e, "bg:0"));
        h->start("wefax", "{\"lpm\":120,\"carrier\":1900,\"deviation\":400,\"image_width\":1809,\"use_phasing\":true,\"auto_start\":true,\"auto_stop\":true}");
    }
    void feed(const std::vector<int16_t>& a, size_t from, size_t to) {
        std::vector<float> f(4800);
        for (size_t i = from; i < to; i += 4800) {
            const int n = (int)std::min<size_t>(4800, to - i);
            for (int k = 0; k < n; ++k) f[(size_t)k] = a[i + (size_t)k] / 32768.0f;
            h->feed(f.data(), n);
            while (h->queued() > 48000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        for (int w = 0; w < 500 && h->queued() > 0; ++w) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::string list() { return store.listJson("wefax", 20); }
    int items() { const std::string j = list(); int n = 0; for (size_t p = j.find("\"f\":"); p != std::string::npos; p = j.find("\"f\":", p + 1)) ++n; return n; }
};

static void hostNoise() {
    std::printf("── through a host and the gallery: the chart goes to noise → saved PARTIAL at once\n");
    Synth s; s.noise(SPL * 4); s.startTone(); s.phasing(); s.chart(300, 5); s.noise(SPL * 2 * 60 * 10);   // ten minutes of noise
    Run r("noise");
    r.feed(s.out, 0, s.out.size());
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const std::string j = r.list();
    ok(r.items() == 1 && j.find("\"partial\":true") != std::string::npos, "one chart in the gallery, partial, while the host still runs");
    ok(!r.h->midPicture(), "midPicture() false — the slot is free for the next start");
    const size_t t = j.find("1809\xc3\x97");
    const int h = t == std::string::npos ? -1 : std::atoi(j.c_str() + t + 6);
    ok(h >= 296 && h <= 300 + 8 + 30, "…" + std::to_string(h) + " rows: the chart and a few rows of its static foot (8 kept), not the ~60 drawn before the pause");
    r.h->shutdown();
}

static void hostSilence() {
    std::printf("── the audio STOPS mid-chart (a paused VFO): the watchdog ends it\n");
    DecoderHost::wefaxNoLinesS() = 3.0;   // (120 s on a server)
    Synth s; s.noise(SPL * 4); s.startTone(); s.phasing(); s.chart(200, 6);
    Run r("silence");
    r.feed(s.out, 0, s.out.size());
    ok(r.h->midPicture() && r.items() == 0, "mid-chart, nothing saved yet");
    std::this_thread::sleep_for(std::chrono::seconds(12));   // no audio at all
    const std::string j = r.list();
    ok(r.items() == 1 && j.find("\"partial\":true") != std::string::npos, "the watchdog ended it: one chart saved, partial, with no audio arriving");
    ok(!r.h->midPicture(), "midPicture() false");
    // and the next start is a new chart
    Synth t; t.startTone(); t.phasing(); t.chart(80, 7);
    r.feed(t.out, 0, t.out.size());
    ok(r.h->midPicture(), "the next start tone begins a new chart");
    r.h->shutdown();
    DecoderHost::wefaxNoLinesS() = 120.0;
}

static void hostMax() {
    std::printf("── the hard maximum: a chart still receiving past the longest a chart can be\n");
    DecoderHost::wefaxMaxChartS() = 6.0;   // (45 min on a server)
    Synth s; s.noise(SPL * 4); s.startTone(); s.phasing();
    Run r("max");
    r.feed(s.out, 0, s.out.size());
    Synth c; c.chart(40, 8);
    for (int k = 0; k < 6 && r.items() == 0; ++k) { r.feed(c.out, 0, c.out.size()); std::this_thread::sleep_for(std::chrono::seconds(2)); }
    ok(r.items() >= 1 && r.list().find("\"partial\":true") != std::string::npos, "ended at the maximum and saved, partial");
    r.h->shutdown();
    DecoderHost::wefaxMaxChartS() = 45.0 * 60.0;
}

// ── 5. a blank tail ──────────────────────────────────────────────────────────────────────────────────────────────────
struct Seen { int starts = 0, stops = 0, ends = 0; uint32_t rowsAtEnd = 0, rows = 0; std::string endWhy; };
static Seen runDecoder(const Synth& s) {
    WefaxDecoder::Config c; c.autoStart = true; c.autoStop = true;
    WefaxDecoder d(FS, c);
    Seen v; std::string last;
    d.onStart = [&] { ++v.starts; v.rows = 0; };
    d.onLine = [&](uint32_t, uint32_t, const uint8_t*) { ++v.rows; };
    d.onStop = [&] { ++v.stops; };
    d.onDiag = [&](const std::string& t) { last = t; };
    d.onEnd = [&] { if (!v.ends++) { v.rowsAtEnd = v.rows; v.endWhy = last; } };
    for (size_t pos = 0; pos < s.out.size(); pos += 4800) d.process(&s.out[pos], (int)std::min<size_t>(4800, s.out.size() - pos));
    return v;
}

static void decoderBlankTail() {
    std::printf("── the decoder: a chart, its stop tone missed, then DWD's idle carrier (plain white, a click now and then)\n");
    Synth s; s.noise(SPL * 4); s.startTone(); s.phasing(); s.chart(600, 11);
    s.flat(20, 0.0);                 // the black after a stop signal (the stop itself not heard)
    s.idle(1500, 170);               // 12½ minutes of white, a click every 170 lines
    s.startTone(); s.phasing(); s.chart(100, 12);
    const Seen v = runDecoder(s);
    ok(v.ends == 1 && v.endWhy.find("blank") != std::string::npos, "ended once, on the blank tail (" + std::to_string(v.ends) + "): " + v.endWhy);
    // (the black after the stop is as blank as the white: the run starts at the chart's foot)
    const uint32_t want = 600 + (uint32_t)wefaxblank::kEndRows;
    ok(v.rowsAtEnd + 12 >= want && v.rowsAtEnd <= want + 12, "…after " + std::to_string(v.rowsAtEnd) + " lines drawn (chart 600 + kEndRows " +
       std::to_string(wefaxblank::kEndRows) + " of black and white), not the 3000-line cap");
    ok(v.starts == 2, "the next start tone began a new chart (" + std::to_string(v.starts) + " starts)");
}

static void decoderSparse() {
    std::printf("── the decoder: SPARSE charts (nothing but a frame / labels 350 rows apart / one thin meridian) are never cut\n");
    const double px = 1.0 / 1809;   // one drawn pixel
    struct Case { const char* what; std::function<bool(int, double)> ink; };
    const Case cases[] = {
        { "a 2-px frame round 900 rows of empty ocean", [px](int, double x) { return (x > 0.03 && x < 0.03 + 2 * px) || (x > 0.97 && x < 0.97 + 2 * px); } },
        { "no frame, a label every 350 rows", [](int l, double x) { return l % 350 >= 340 && x > 0.4 && x < 0.47 && (int)(x * 600) % 3 == 0; } },
        { "one 1-px meridian, nothing else", [px](int, double x) { return x > 0.5 && x < 0.5 + px; } },
    };
    for (const Case& k : cases) {
        Synth s; s.noise(SPL * 4); s.startTone(); s.phasing(); s.chart(150, 21);
        s.sparse(900, k.ink);
        s.stopTone(11); s.flat(20, 0.0); s.noise(SPL * 20);
        const Seen v = runDecoder(s);
        ok(v.ends == 0 && v.stops == 1, std::string(k.what) + ": drawn to its stop tone (" + std::to_string(v.stops) + " stop, " +
           std::to_string(v.ends) + " ended early" + (v.ends ? " — " + v.endWhy : std::string()) + ")");
    }
}

static void hostBlankTail() {
    std::printf("── through a host and the gallery: the blank tail is not saved\n");
    Synth s; s.noise(SPL * 4); s.startTone(); s.phasing(); s.chart(300, 31); s.flat(20, 0.0); s.idle(1200, 0);
    Run r("blank");
    r.feed(s.out, 0, s.out.size());
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const std::string j = r.list();
    const size_t t = j.find("1809\xc3\x97");
    const int h = t == std::string::npos ? -1 : std::atoi(j.c_str() + t + 6);
    ok(r.items() == 1 && j.find("\"partial\":true") != std::string::npos, "one chart, saved PARTIAL as soon as the decoder ended it");
    ok(h >= 300 && h <= 300 + wefaxblank::kMarginRows + 4, "…" + std::to_string(h) + " rows: the chart and " +
       std::to_string(wefaxblank::kMarginRows) + " blank rows under it — not the " + std::to_string(300 + wefaxblank::kEndRows) + " drawn");
    ok(!r.h->midPicture(), "midPicture() false");
    r.h->shutdown();
    // ★ a chart WITHOUT a tail through the same path: nothing ended early, nothing trimmed (bit for bit the old path)
    Synth u; u.noise(SPL * 4); u.startTone(); u.phasing(); u.chart(300, 32); u.stopTone(11); u.flat(20, 0.0); u.noise(SPL * 60);
    Run q("noblank");
    q.feed(u.out, 0, u.out.size());
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const std::string jq = q.list();
    const size_t tq = jq.find("1809\xc3\x97");
    const int hq = tq == std::string::npos ? -1 : std::atoi(jq.c_str() + tq + 6);
    ok(q.items() == 1 && jq.find("\"partial\":true") == std::string::npos && hq >= 295 && hq <= 305,
       "a chart with its stop tone: saved complete, untouched (" + std::to_string(hq) + " rows)");
    q.h->shutdown();
}

/** ★ The corpus: every finished WEFAX chart under ~/VibeSDR-test-audio/wefax-* (1000+ from round the world). A chart the
 *  blank rule would END must be a tail — cutAt keeps it short of nothing but blank rows and static marks. */
static void corpus() {
    const char* home = std::getenv("HOME");
    const std::string root = std::string(home ? home : "") + "/VibeSDR-test-audio";
    std::vector<std::string> files;
    std::function<void(const std::string&, int)> walk = [&](const std::string& d, int depth) {
        DIR* dir = opendir(d.c_str()); if (!dir) return;
        while (dirent* e = readdir(dir)) {
            const std::string n = e->d_name; if (n == "." || n == "..") continue;
            const std::string p = d + "/" + n;
            if (n.size() > 4 && n.compare(n.size() - 4, 4, ".png") == 0) files.push_back(p);
            else if (depth < 4 && e->d_type == DT_DIR && (depth > 0 || n.rfind("wefax", 0) == 0)) walk(p, depth + 1);
        }
        closedir(dir);
    };
    walk(root, 0);
    if (files.empty()) { std::printf("── the WEFAX corpus: not on this machine (%s) — skipped\n", root.c_str()); return; }
    std::printf("── the WEFAX corpus: %zu charts\n", files.size());
    int read = 0, ended = 0, cut = 0, falseTrim = 0;
    for (const std::string& f : files) {
        std::ifstream in(f, std::ios::binary); std::stringstream ss; ss << in.rdbuf();
        int w = 0, h = 0; std::vector<uint8_t> rgb;
        if (!vibelrpt::burn::decodeRgb(ss.str(), w, h, rgb).empty()) continue;
        ++read;
        std::vector<uint8_t> g((size_t)w * h);
        for (size_t i = 0; i < g.size(); ++i) g[i] = rgb[i * 3];
        wefaxblank::Tail t; bool end = false;
        for (int y = 0; y < h && !end; ++y) { t.push(g.data() + (size_t)y * w, w); end = t.ended(); }
        if (!end) continue;
        ++ended;
        const uint32_t c = wefaxblank::cutAt(g.data(), w, (uint32_t)h);
        if (c < (uint32_t)h) ++cut; else { ++falseTrim; std::printf("    would end mid-chart: %s\n", f.c_str()); }
    }
    ok(read > 0 && falseTrim == 0, std::to_string(read) + " read: " + std::to_string(ended) + " would end, all of them blank tails (" +
       std::to_string(cut) + " cut), " + std::to_string(falseTrim) + " ended with content after");
}


// ── 6. two charts are never one; a fade is not an end ─────────────────────────────────────────────────────────────────
struct Pic { uint32_t rows = 0; bool stopped = false, ended = false; std::vector<int> strokeRow; std::vector<double> stroke; };
struct Watch { std::vector<Pic> pics; std::string diag; };
/** the decoder in the background, every picture's rows read back: where each row's indexed() stroke sits (−1 none) */
static Watch watch(const Synth& s, bool background = true) {
    WefaxDecoder::Config c; c.autoStart = background; c.autoStop = background;
    WefaxDecoder d(FS, c);
    Watch w;
    auto open = [&] { if (w.pics.empty() || w.pics.back().stopped || w.pics.back().ended) w.pics.emplace_back(); };
    d.onStart = [&] { if (!w.pics.empty() && !w.pics.back().stopped && !w.pics.back().ended) w.pics.back().ended = true; w.pics.emplace_back(); };
    d.onStop = [&] { if (!w.pics.empty()) w.pics.back().stopped = true; };
    d.onEnd = [&] { if (!w.pics.empty()) w.pics.back().ended = true; };
    d.onDiag = [&](const std::string& t) { w.diag += t + "\n"; };
    d.onLine = [&](uint32_t n, uint32_t wd, const uint8_t* px) {
        open();
        Pic& p = w.pics.back();
        p.rows = std::max(p.rows, n + 1);
        // the stroke: the darkest 4 % window short of the right-hand margin mark
        const int win = (int)(0.04 * wd); long best = -1; int at = -1; long sum = 0;
        for (int x = 0; x < (int)(0.94 * wd); ++x) { sum += 255 - px[x]; if (x >= win) sum -= 255 - px[x - win]; if (x >= win - 1 && sum > best) { best = sum; at = x - win + 1; } }
        if (p.stroke.size() < n + 1) p.stroke.resize(n + 1, -1);
        p.stroke[n] = best > 200L * win ? (double)at / wd : -1;
    };
    for (size_t pos = 0; pos < s.out.size(); pos += 4800) d.process(&s.out[pos], (int)std::min<size_t>(4800, s.out.size() - pos));
    return w;
}
/** rows [a, b) of a picture against indexed() lines: the line offset that fits them best (the strokes all at one horizontal
 *  shift from where they were sent — the phasing pulse sets where a drawn line begins), and how many rows fit it */
static int fitOffset(const Pic& p, int a, int b, int& fit, int& tried) {
    int bestOff = 0; fit = -1; tried = 0;
    for (int off = -600; off <= 4000; ++off) {
        int hist[200] = {0}, t = 0;
        for (int r = a; r < b && r < (int)p.stroke.size(); r += 3) {
            if (p.stroke[(size_t)r] < 0 || r + off < 0) continue;
            double d = p.stroke[(size_t)r] - Synth::strokeAt(r + off); d -= std::floor(d);
            ++t; ++hist[std::min(199, (int)(d * 200))];
        }
        int f = 0; for (int i = 0; i < 200; ++i) f = std::max(f, hist[i] + hist[(i + 1) % 200] + hist[(i + 199) % 200]);
        if (f > fit) { fit = f; bestOff = off; tried = t; }
    }
    return bestOff;
}

static void splitMissedStop() {
    std::printf("── a chart, its stop tone missed, 60 s of noise, the next chart's start tone (Northwood 8040, 12-04 14:12)\n");
    for (int gya = 0; gya < 2; ++gya) {
        Synth s; s.noise(SPL * 4); s.startTone(); s.phasing(40); s.chart(500, 51);
        s.noise(SPL * 120);                                   // a minute: no stop tone
        if (gya) s.startToneGya(); else s.startTone(); s.phasing(40); s.chart(300, 52); s.stopTone(9); s.noise(SPL * 10);
        const Watch w = watch(s);
        ok(w.pics.size() == 2 && w.pics[0].rows >= 480 && w.pics[0].rows <= 640 && w.pics[1].rows >= 290 && w.pics[1].rows <= 320,
           std::string(gya ? "GYA's 8-line start tone, one line a dud" : "a 10-line start tone") + ": two charts (" + std::to_string(w.pics.size()) + ": " +
           (w.pics.size() > 0 ? std::to_string(w.pics[0].rows) : "-") + " + " + (w.pics.size() > 1 ? std::to_string(w.pics[1].rows) : "-") + " rows)");
    }
    // no start tone at all — its phasing alone ends the first
    Synth s; s.noise(SPL * 4); s.startTone(); s.phasing(40); s.chart(500, 53); s.noise(SPL * 120); s.phasing(40); s.chart(300, 54);
    const Watch w = watch(s);
    ok(w.pics.size() == 2 && w.pics[1].rows >= 290, "no start tone, only the next chart's phasing: two charts (" + std::to_string(w.pics.size()) + ")");
    // …and with NO gap at all: the start tone straight after the first chart's last line (a chart IN PROGRESS)
    Synth t; t.noise(SPL * 4); t.startTone(); t.phasing(40); t.chart(500, 55); t.startTone(); t.phasing(40); t.chart(300, 56);
    const Watch v = watch(t);
    ok(v.pics.size() == 2 && v.pics[0].rows >= 495 && v.pics[0].rows <= 505, "a start tone straight after a chart's last line ends it there (" +
       std::to_string(v.pics.size()) + " charts, the first " + (v.pics.empty() ? "-" : std::to_string(v.pics[0].rows)) + " rows)");
}

static void fadeShort() {
    std::printf("── a deep 20 s fade mid-chart (QSB): one chart\n");
    Synth s; s.noise(SPL * 4); s.startTone(); s.phasing(40); s.indexed(0, 400); s.noise(SPL * 40); s.indexed(440, 400); s.stopTone(9); s.noise(SPL * 10);
    const Watch w = watch(s);
    ok(w.pics.size() == 1 && w.pics[0].stopped && w.pics[0].rows >= 830, "one chart to its stop tone (" + std::to_string(w.pics.size()) + ", " +
       (w.pics.empty() ? std::string("-") : std::to_string(w.pics[0].rows)) + " rows)");
    ok(w.diag.find("faded") == std::string::npos, "…never paused");
}

static void fadeResume() {
    std::printf("── a 90 s fade mid-chart, then the picture back: ONE chart, every row on its time\n");
    Synth s; s.noise(SPL * 4); s.startTone(); s.phasing(40); s.indexed(0, 400); s.noise(SPL * 180); s.indexed(580, 500); s.stopTone(9); s.noise(SPL * 10);
    const Watch w = watch(s);
    ok(w.pics.size() == 1 && w.pics[0].stopped, "one chart, ended on its stop tone (" + std::to_string(w.pics.size()) + " pictures)");
    ok(w.diag.find("the chart has faded") != std::string::npos && w.diag.find("the chart is back") != std::string::npos, "…paused on the fade and resumed");
    if (w.pics.size() != 1) return;
    const Pic& p = w.pics[0];
    int f1, t1, f2, t2;
    const int o1 = fitOffset(p, 20, 380, f1, t1), o2 = fitOffset(p, 620, 1060, f2, t2);
    ok(f1 * 10 >= t1 * 9 && f2 * 10 >= t2 * 9 && o1 == o2, "rows before the fade sit at line offset " + std::to_string(o1) + " (" + std::to_string(f1) + "/" +
       std::to_string(t1) + "), after it at " + std::to_string(o2) + " (" + std::to_string(f2) + "/" + std::to_string(t2) + ") — the same: time-locked");
    ok(p.rows >= 1075 && p.rows <= 1085, "…" + std::to_string(p.rows) + " rows: 400 + 180 faded + 500");
}

static void fadeThenNext() {
    std::printf("── a fade, then the next chart's start tone: two charts; a fade past the chart's length, then a chart with no tone: two\n");
    Synth s; s.noise(SPL * 4); s.startTone(); s.phasing(40); s.indexed(0, 400); s.noise(SPL * 180); s.startTone(); s.phasing(40); s.chart(300, 61);
    const Watch w = watch(s);
    ok(w.pics.size() == 2 && w.pics[1].rows >= 290, "start tone while faded: two charts (" + std::to_string(w.pics.size()) + ")");
    // (its faded lines were KEPT, not shown, and are drawn when it ends — as before pauses existed; the gallery trims them)
    ok(w.pics.size() >= 1 && w.pics[0].rows <= 400 + 180 + 20, "…the first ends at the start tone (" + (w.pics.empty() ? std::string("-") : std::to_string(w.pics[0].rows)) + " rows, its kept static included)");
    // a whole Northwood-length chart (1290 lines, 10¾ min), its stop missed, 60 s of noise, the next chart's start tone and
    // phasing through heavy static (too weak for a chart's own bar), then its picture: ended on the faint phasing, two charts
    Synth t; t.noise(SPL * 4); t.startTone(); t.phasing(40); t.indexed(0, 1290); t.noise(SPL * 120);
    const size_t weakAt = t.out.size(); t.startTone(); t.phasing(40); t.weaken(weakAt, 22000.0); t.indexed(5000, 600);
    const Watch v = watch(t);
    ok(v.pics.size() == 2 && v.pics[0].rows <= 1290 + 120 + 20, "the next chart's start / phasing heard faintly while faded: a new chart, never appended (" +
       std::to_string(v.pics.size()) + " pictures" + (v.pics.empty() ? std::string() : ", the first " + std::to_string(v.pics[0].rows) + " rows") + ")");
    // …and no tone, no phasing at all, 4 minutes of static (a HARD pause), back past the chart's expected length (12 min
    // from its first line): a new one. (Under kNoiseEndLines with nothing heard at all it is appended, as it always was —
    // a real next chart sends its phasing, which ends the faded one: the case above.)
    Synth u; u.noise(SPL * 4); u.startTone(); u.phasing(40); u.indexed(0, 1290); u.noise(SPL * 480); u.indexed(5000, 600);
    const Watch x = watch(u);
    ok(x.pics.size() == 2, "nothing heard, the picture back past the chart's expected length: a new chart, never appended (" +
       std::to_string(x.pics.size()) + " pictures)");
}

static void hostFadeTrim() {
    std::printf("── through a host and the gallery: a fade that resumes is one chart; a chart that never comes back is saved without its foot\n");
    Synth s; s.noise(SPL * 4); s.startTone(); s.phasing(40); s.indexed(0, 300); s.noise(SPL * 180); s.indexed(480, 300); s.stopTone(9); s.noise(SPL * 10);
    Run r("fade");
    r.feed(s.out, 0, s.out.size());
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    std::string j = r.list();
    size_t t = j.find("1809\xc3\x97");
    int h = t == std::string::npos ? -1 : std::atoi(j.c_str() + t + 6);
    ok(r.items() == 1 && j.find("\"partial\":true") == std::string::npos && h >= 770 && h <= 790, "one chart, complete, " + std::to_string(h) + " rows (300 + 180 + 300)");
    r.h->shutdown();
}

static void joinedHalfway() {
    std::printf("── a decoder attached HALFWAY through a chart (no start tone, no phasing): drawn at once, kept\n");
    Synth s; s.chart(700, 71); s.stopTone(9); s.noise(SPL * 10);
    const Watch l = watch(s, false);   // a listener: free-run
    ok(!l.pics.empty() && l.pics[0].rows >= 700, "a listener draws it from its first line (" + (l.pics.empty() ? std::string("-") : std::to_string(l.pics[0].rows)) + " rows)");
    const Watch b = watch(s, true);    // a background VFO
    ok(b.pics.size() == 1 && b.pics[0].rows >= 690 && b.pics[0].stopped, "a background VFO begins it out of the picture within seconds, backfilled (" +
       (b.pics.empty() ? std::string("-") : std::to_string(b.pics[0].rows)) + " rows), to its stop tone");
    Run r("joined");
    r.feed(s.out, 0, s.out.size());
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const std::string j = r.list();
    const size_t t = j.find("1809\xc3\x97");
    const int h = t == std::string::npos ? -1 : std::atoi(j.c_str() + t + 6);
    ok(r.items() == 1 && j.find("\"partial\":true") != std::string::npos && h >= 690, "the gallery keeps it, PARTIAL (" + std::to_string(h) + " rows)");
    r.h->shutdown();
}

int main() {
    decoderNoise();
    decoderStripe();
    hostNoise();
    hostSilence();
    hostMax();
    decoderBlankTail();
    decoderSparse();
    hostBlankTail();
    corpus();
    splitMissedStop();
    fadeShort();
    fadeResume();
    fadeThenNext();
    hostFadeTrim();
    joinedHalfway();
    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
