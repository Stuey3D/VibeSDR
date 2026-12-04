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
// Silent.
#include "vibe_bgdecode.h"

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

int main() {
    decoderNoise();
    decoderStripe();
    hostNoise();
    hostSilence();
    hostMax();
    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
