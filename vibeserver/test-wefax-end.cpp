// test-wefax-end.cpp — b101 A WEFAX CHART ALWAYS ENDS (Stuart 12-04). On the RX888, background WEFAX 7533.1 kHz (Wiluna VMW)
// stayed "in chart" from 20:14 to 02:35 UTC: the decoder's noise rule ended the chart INSIDE the decoder, but nothing told
// the gallery, so its copy stayed open (its capture window running on) until the server restarted — and a VFO whose audio
// stops altogether (paused for a listener, the budget) never sees a noise line at all. Now:
//   1. the decoder: a background chart that goes to noise for an hour is ended ONCE within kNoiseEnd lines (onEnd), and the
//      next start tone begins a new one;
//   2. through a DecoderHost and the gallery tap: the chart goes to noise → saved PARTIAL at once (0x06), not held open;
//   3. the audio simply STOPS mid-chart → the watchdog ends it after its no-line time and the gallery saves it PARTIAL;
//      midPicture() is false again;
//   4. the hard maximum: a chart still "receiving" past the longest a chart can be is ended.
//   5. ★★★ A BLANK TAIL (decoders/radiofax_blank.h — Pinneberg 7880, 12-04 08:17: the chart, then 1670 rows of DWD's idle
//      carrier, plain white, to the 3000-line cap): the decoder ends it after kEndRows blank rows and the gallery saves the
//      chart without them; a SPARSE chart (a frame round an empty ocean, labels 350 rows apart, one thin meridian alone)
//      is never cut; and on the WEFAX corpus (~/VibeSDR-test-audio, when present) no chart is cut where content follows.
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
    for (; pos < s.out.size(); pos += 4800) d.process(&s.out[pos], (int)std::min<size_t>(4800, s.out.size() - pos));
    const double after = endAt > chartEnd ? (double)(endAt - chartEnd) / FS : -1;
    ok(ends == 1, "ended once (" + std::to_string(ends) + ") — " + std::to_string((int)after) + " s into the noise (≤ 200 s: kNoiseEnd lines)");
    ok(after > 0 && after <= 200, "…within the noise rule's time");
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
    ok(ends == 1 && after > 0 && after <= 600, "ended " + std::to_string(after > 0 ? (int)after : -1) + " lines into the barred noise (≤ 600 — the 360-line rule after the likeness window drains; it ran to the 3,000 cap)");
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
            return bg::makeGalleryTap(*st, m);
        };
        e.wefaxHourly = "background VFO 1 (7533.1 kHz USB)";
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
    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
