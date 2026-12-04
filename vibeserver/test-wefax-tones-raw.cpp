// test-wefax-tones-raw.cpp — b101 WEFAX'S CONTROL SIGNALS ARE READ BEFORE THE RADAR CANCELLER (Northwood GYA 8040 12-04 14:12,
// two charts saved as one ×2743: the periodic canceller, engaged correctly on a real 40 Hz OTH radar and held ≥ 60 s, ran over
// the chart boundary and took part of the start tone, the stop tone and the phasing with the radar — they are periodic too).
// The canceller cleans the PICTURE; the start / stop tones and phasing are read on the uncancelled copy as well
// (decoders/radiofax.h processControl, PeriodicCanceller::processRaw, DecoderHost's tap + controlNext, vibe_bgdecode.h CtlTap).
//
//   test-wefax-tones-raw                 the synthetic checks (silent; pass / fail):
//     1. THE LEADS: the audio chains' group delay against the control stream's (TapAudio on a listener's tap; RxPipeline on a
//        background slice, at several slice rates) — the constants the hosts pass (kTapAudioLead, CtlTap::kLead) hold;
//     2. THE DECODER: two charts, the second's start tone, phasing and stop tone ERASED from the picture copy (as an engaged
//        canceller did) — without the control stream the boundary is lost; with it: two charts, the phasing used (the
//        second chart aligned as the clean copy aligns it, even with the control 5 ms out of step), the stop tone heard;
//        the control stream equal to the picture (nothing taken off) changes nothing, bit for bit;
//     3. THROUGH A DecoderHost (a listener's tap at 12 kS/s) with a strong 40 Hz radar and the REAL canceller engaged across
//        the whole run: start tone / phasing / stop tone of both charts heard, two charts — and the same without the radar
//        (the canceller standing by): the picture rows bit-identical with and without this change;
//     4. THROUGH A BACKGROUND WEFAX VFO (bg::BgRunner: channeliser, the canceller on the slice, RxPipeline, host, gallery):
//        the same scene, two charts in the gallery.
//   test-wefax-tones-raw --capture FILE.cu8 START_S END_S [RADAR_DB]
//     a real capture (48 kS/s, 0 Hz = the USB dial — ~/VibeSDR-test-audio/tracker-ab-2026-12-04) through the per-listener
//     RxPipeline and its tap into DecoderHost "wefax" three ways — no canceller, the canceller with the control stream
//     (now), the canceller without it (before) — with a synthetic 40 Hz radar added at RADAR_DB over the fax (default none):
//     each lane's STARTs, stop tones and phasing verdicts.
// ★ Silent: nothing is played.
#include "vibe_decoder_host.h"
#include "vibe_bgdecode.h"
#include "vibe_periodic_cancel.h"
#include "vibe_hf_iq.h"
#include "decoders/radiofax.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace vibe;
using cf = std::complex<float>;
static int fails = 0;
static void ok(bool c, const std::string& w) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", w.c_str()); if (!c) fails++; }
static std::string f1(double v) { char b[32]; std::snprintf(b, sizeof b, "%.1f", v); return b; }

// ── the scene: grey (0 black … 1 white) against time, 120 lpm, 1809 px a line ───────────────────────────────────────────
static constexpr double kLine = 0.5;
enum class Seg { Start, Stop, Phasing, Picture, Static, Black };
struct Part { Seg seg; int lines; double pulse = 0; bool erase = false; int first = 0; };   // erase: gone from the picture copy
struct Scene {
    std::vector<Part> parts;
    double lead = 0;                    // seconds of static before the first part
    double total() const { double t = lead; for (auto& p : parts) t += p.lines * kLine; return t; }
};
static double hash01(double x) { const double v = std::sin(x * 12.9898 + 0.5) * 43758.5453; return v - std::floor(v); }
/** A chart line whose every line differs: one black stroke a line (held 4 lines), on white paper. */
static double chartGrey(int line, double px) {
    const double a = hash01((double)(line / 4)) * 0.88 + 0.03;
    return std::fabs(px - a) < 0.01 ? 0.0 : (std::fabs(px - 0.5 * a - 0.2) < 0.004 ? 0.1 : 0.95);
}
/** grey at time t. `picture`: the copy the picture is drawn from (erased parts replaced by static), else the uncancelled. */
static double greyAt(const Scene& s, double t, bool picture, std::mt19937& rng) {
    std::uniform_real_distribution<double> u(0, 1);
    if (t < s.lead) return u(rng);
    double t0 = s.lead;
    for (auto& p : s.parts) {
        const double len = p.lines * kLine;
        if (t < t0 + len) {
            const double tt = t - t0, px = std::fmod(tt, kLine) / kLine;
            const int line = (int)(tt / kLine);
            if (picture && p.erase) {   // what an engaged canceller left of it: the structure gone, grey and speckle
                if (p.seg == Seg::Phasing) {   // a phasing line too weak to read: the rest lifted, the pulse faint
                    const bool in = std::fabs(px - p.pulse) < 0.025 || std::fabs(px - p.pulse) > 0.975;
                    return std::min(1.0, std::max(0.0, (in ? 0.62 : 0.30) + 0.25 * (u(rng) - 0.5)));
                }
                return 0.5 + 0.5 * (u(rng) - 0.5);
            }
            switch (p.seg) {
                case Seg::Start: return std::fmod(tt * 300.0, 1.0) < 0.5 ? 0.0 : 1.0;
                case Seg::Stop: return std::fmod(tt * 450.0, 1.0) < 0.5 ? 0.0 : 1.0;
                case Seg::Phasing: { const bool in = std::fabs(px - p.pulse) < 0.025 || std::fabs(px - p.pulse) > 0.975; return in ? 1.0 : 0.0; }
                case Seg::Picture: return chartGrey(p.first + line, px);
                case Seg::Static: return u(rng);
                case Seg::Black: return 0.0;
            }
        }
        t0 += len;
    }
    return u(rng);
}
/** The scene as FM 1500–2300 Hz: real int16 audio at 48 kS/s (the picture copy) and/or analytic audio at 12 kS/s. */
static std::vector<int16_t> audio48(const Scene& s, bool picture) {
    std::mt19937 rng(11); const int fs = 48000; const size_t N = (size_t)(s.total() * fs);
    std::vector<int16_t> o(N); double ph = 0;
    for (size_t i = 0; i < N; ++i) { ph += 2 * M_PI * (1500 + 800 * greyAt(s, (double)i / fs, picture, rng)) / fs; if (ph > M_PI) ph -= 2 * M_PI;
                                     o[i] = (int16_t)std::lrint(12000.0 * std::sin(ph)); }
    return o;
}
static std::vector<cf> analytic(const Scene& s, double fs, bool picture, double offsetHz = 0, unsigned seed = 11) {
    std::mt19937 rng(seed); const size_t N = (size_t)(s.total() * fs);
    std::vector<cf> o(N); double ph = 0;
    for (size_t i = 0; i < N; ++i) { ph += 2 * M_PI * (offsetHz + 1500 + 800 * greyAt(s, (double)i / fs, picture, rng)) / fs; ph = std::remainder(ph, 2 * M_PI);
                                     o[i] = cf((float)std::cos(ph), (float)std::sin(ph)); }
    return o;
}

// ── 1. the leads ────────────────────────────────────────────────────────────────────────────────────────────────────────
/** When a 1500 → 2300 Hz step (at nominal time tStep) arrives in a real stream: the first upward zero crossing after
 *  tStep − 20 ms whose interval to the next reads above 1900 Hz, less half that interval. */
static double stepAt(const std::vector<float>& re, double fs, double tStep) {
    std::vector<double> up;
    for (size_t i = (size_t)std::max(1.0, (tStep - 0.05) * fs); i < re.size() && i < (size_t)((tStep + 0.1) * fs); ++i)
        if (re[i - 1] < 0 && re[i] >= 0) up.push_back((double)(i - 1) + re[i - 1] / (re[i - 1] - re[i]));
    for (size_t k = 0; k + 1 < up.size(); ++k) {
        const double iv = (up[k + 1] - up[k]) / fs;
        if (up[k] / fs > tStep - 0.02 && iv < 1.0 / 1900) return up[k] / fs - 0.5 * iv;
    }
    return NAN;
}
static std::vector<cf> stepIq(double fs, double secs, double tStep, double offHz) {
    std::vector<cf> o((size_t)(secs * fs)); double ph = 0;
    for (size_t i = 0; i < o.size(); ++i) { ph += 2 * M_PI * (offHz + ((double)i / fs < tStep ? 1500.0 : 2300.0)) / fs; ph = std::remainder(ph, 2 * M_PI);
                                            o[i] = cf((float)std::cos(ph), (float)std::sin(ph)); }
    return o;
}
static int measureTapLead() {
    const double tStep = 1.5;
    const std::vector<cf> z = stepIq(12000, 2.0, tStep, 0);
    TapAudio ta; ta.setForMode(false, 0);
    std::vector<float> a48, out;
    for (size_t i = 0; i < z.size(); i += 240) { ta.process(z.data() + i, (int)std::min<size_t>(240, z.size() - i), out); a48.insert(a48.end(), out.begin(), out.end()); }
    std::vector<float> re(z.size()); for (size_t i = 0; i < z.size(); ++i) re[i] = z[i].real();
    const double tc = stepAt(re, 12000, tStep), tp = stepAt(a48, 48000, tStep);
    return (int)std::lround((tp - tc) * 12000);
}
struct RxCap { std::vector<float> a; };
static void rxAudio(void* c, const float* pcm, int n, int ch, int) { auto* r = (RxCap*)c; for (int i = 0; i < n; ++i) r->a.push_back(ch == 2 ? pcm[2 * i] : pcm[i]); }
static int measureRxLead(double rate, double dialAt) {
    const double tStep = 1.5;
    const std::vector<cf> x = stepIq(rate, 2.0, tStep, dialAt);
    RxCap cap; vibedsp::RxPipeline p; vibedsp::RxPipeline::Callbacks cb{}; cb.ctx = &cap; cb.audio = rxAudio;
    p.setMeasureThread(false); p.setBackground(true);
    p.start(rate, 1024, 10.0, 48000, cb); p.setRdsEnabled(false);
    p.setTune(dialAt, vibedsp::RxPipeline::Mode::SSB_USB, 2700.0);
    const int blk = (int)std::lround(rate * 0.025);
    for (size_t i = 0; i < x.size(); i += (size_t)blk) p.feed(x.data() + i, (int)std::min<size_t>((size_t)blk, x.size() - i));
    p.stop();
    HfIqFront f; f.setMapping(1, dialAt);
    std::vector<cf> z, all;
    for (size_t i = 0; i < x.size(); i += (size_t)blk) { f.process(x.data() + i, (int)std::min<size_t>((size_t)blk, x.size() - i), rate, z); all.insert(all.end(), z.begin(), z.end()); }
    std::vector<float> re(all.size()); for (size_t i = 0; i < all.size(); ++i) re[i] = all[i].real();
    const double tc = stepAt(re, 12000, tStep), tp = stepAt(cap.a, 48000, tStep);
    return (int)std::lround((tp - tc) * 12000);
}
static void leads() {
    std::printf("── 1. the audio chains' lag behind the control stream (12 kS/s samples)\n");
    const int t = measureTapLead();
    std::printf("   listener's tap (TapAudio): %d (kTapAudioLead %d)\n", t, DecoderHost::tapAudioLeadForTest());
    ok(std::abs(t - DecoderHost::tapAudioLeadForTest()) <= 12, "TapAudio's lag within 1 ms of kTapAudioLead");
    for (double r : { 12000.0, 15820.3125, 23437.5 }) {
        const int l = measureRxLead(r, 1234.5);
        std::printf("   background slice at %.1f S/s (RxPipeline): %d (CtlTap::kLead %d)\n", r, l, bg::BgRunner::ctlLeadForTest());
        ok(std::abs(l - bg::BgRunner::ctlLeadForTest()) <= 36, "RxPipeline's lag at " + f1(r) + " S/s within 3 ms of CtlTap::kLead (the pulse is re-found on the picture within ±3 % of a line)");
    }
}

// ── 2. the decoder ──────────────────────────────────────────────────────────────────────────────────────────────────────
static Scene twoCharts(bool erase) {
    Scene s; s.lead = 3;
    s.parts = { { Seg::Start, 10 }, { Seg::Phasing, 30, 0.20 }, { Seg::Picture, 160, 0, false, 0 },
                { Seg::Static, 24 },                                                    // no stop tone: the station's, lost
                { Seg::Start, 8, 0, erase }, { Seg::Phasing, 30, 0.60, erase }, { Seg::Picture, 160, 0, false, 1000 },
                { Seg::Stop, 10, 0, erase }, { Seg::Black, 10 }, { Seg::Static, 30 } };
    return s;
}
struct Dec {
    int starts = 0, stops = 0, ends = 0, phUsed = 0;
    std::vector<std::vector<std::vector<uint8_t>>> charts;   // every chart's rows, in order
    WefaxDecoder::Stats st;
    std::vector<std::string> diag;
};
static Dec runDecoder(const std::vector<int16_t>& pic, const std::vector<cf>* ctl, int ctlShift = 0) {
    WefaxDecoder::Config c; c.autoStart = true; c.autoStop = true;
    WefaxDecoder d(48000, c);
    Dec o;
    d.onStart = [&] { o.starts++; o.charts.emplace_back(); };
    d.onStop = [&] { o.stops++; };
    d.onEnd = [&] { o.ends++; };
    d.onDiag = [&](const std::string& s) { o.diag.push_back(s); if (s.find("phasing: pulse") != std::string::npos && s.find("used") != std::string::npos) o.phUsed++; };
    d.onLine = [&](uint32_t n, uint32_t w, const uint8_t* px) {
        if (o.charts.empty()) o.charts.emplace_back();
        auto& ch = o.charts.back(); if (ch.size() <= n) ch.resize(n + 1); ch[n].assign(px, px + w); };
    const size_t B = 1200;   // 25 ms blocks: the picture's, and the same instants of the control (a quarter of the samples)
    for (size_t i = 0, k = 0; i < pic.size(); i += B, k += B / 4) {
        if (ctl) {
            // the control ctlShift samples LATE (positive) — a host whose lead is off by that much
            std::vector<cf> blk;
            for (size_t j = k; j < k + B / 4; ++j) { const long q = (long)j - ctlShift; blk.push_back(q >= 0 && (size_t)q < ctl->size() ? (*ctl)[(size_t)q] : cf(1, 0)); }
            d.processControl(blk.data(), (int)blk.size(), 0);
        }
        d.process(pic.data() + i, (int)std::min(B, pic.size() - i));
    }
    o.st = d.takeStats();
    return o;
}
/** The best horizontal shift (px, circular, ±40) between two charts' rows, over their common rows. */
static int bestShift(const std::vector<std::vector<uint8_t>>& a, const std::vector<std::vector<uint8_t>>& b) {
    double best = 1e30; int at = 0;
    for (int sh = -40; sh <= 40; ++sh) {
        double e = 0; size_t n = 0;
        for (size_t r = 40; r < std::min(a.size(), b.size()); r += 3) {
            if (a[r].empty() || b[r].empty() || a[r].size() != b[r].size()) continue;
            const int W = (int)a[r].size();
            for (int x = 0; x < W; x += 2) { const double d = (double)a[r][(size_t)x] - b[r][(size_t)(((x + sh) % W + W) % W)]; e += d * d; ++n; }
        }
        if (n && e / n < best) { best = e / n; at = sh; }
    }
    return at;
}
static void decoder() {
    std::printf("── 2. the decoder: the second chart's start tone, phasing and stop tone erased from the picture copy\n");
    const Scene clean = twoCharts(false), hurt = twoCharts(true);
    const std::vector<int16_t> pClean = audio48(clean, true), pHurt = audio48(hurt, true);
    const std::vector<cf> ctl = analytic(clean, 12000, false);
    const Dec ref = runDecoder(pClean, nullptr);
    std::printf("   clean copy:               %d START, %d stop, %d phasing used, %zu chart(s)\n", ref.starts, ref.stops, ref.phUsed, ref.charts.size());
    ok(ref.starts == 2 && ref.stops == 1 && ref.phUsed == 2, "the clean copy: two charts, both phased, the stop tone heard");
    const Dec before = runDecoder(pHurt, nullptr);
    std::printf("   erased, cleaned copy only: %d START, %d stop, %d phasing used   (as before this change)\n", before.starts, before.stops, before.phUsed);
    ok(before.starts < 2 || before.phUsed < 2 || before.stops < 1, "erased: reading the cleaned copy alone loses the boundary (the fault this fixes)");
    const Dec now = runDecoder(pHurt, &ctl);
    std::printf("   erased + control stream:  %d START, %d stop, %d phasing used; %llu lines read on both, %llu saved by the control\n", now.starts, now.stops, now.phUsed,
                (unsigned long long)now.st.ctlLines, (unsigned long long)now.st.ctlSaved);
    ok(now.starts == 2, "with the control stream: two charts");
    ok(now.phUsed == 2, "…the second chart's phasing used");
    ok(now.stops == 1, "…its stop tone heard");
    if (ref.charts.size() == 2 && now.charts.size() == 2) {
        const int sh = bestShift(ref.charts[1], now.charts[1]);
        ok(std::abs(sh) <= 3, "…and aligned as the clean copy aligns it (shift " + std::to_string(sh) + " px)");
        ok(std::llabs((long long)now.charts[1].size() - (long long)ref.charts[1].size()) <= 12, "…its rows " + std::to_string(now.charts[1].size()) + " (clean " + std::to_string(ref.charts[1].size()) + ")");
    }
    // the control 5 ms late (a host whose lead is that far off): the pulse is re-found on the picture's own line
    const Dec late = runDecoder(pHurt, &ctl, 60);
    ok(late.starts == 2 && late.phUsed == 2, "control 5 ms out of step: still two charts, both phased");
    if (ref.charts.size() == 2 && late.charts.size() == 2) {
        const int sh = bestShift(ref.charts[1], late.charts[1]);
        ok(std::abs(sh) <= 3, "…aligned on the picture's own pulse (shift " + std::to_string(sh) + " px; the control's alone would be ~18)");
    }
    // nothing taken off: the control IS the picture → every row bit-identical to the picture read alone
    const Dec same = runDecoder(pClean, &ctl);
    bool ident = same.charts.size() == ref.charts.size() && same.starts == ref.starts && same.stops == ref.stops;
    for (size_t c = 0; ident && c < ref.charts.size(); ++c) ident = ref.charts[c] == same.charts[c];
    ok(ident, "the control equal to the picture: every chart and row bit-identical");
}

// ── 3. through a DecoderHost with the real canceller ────────────────────────────────────────────────────────────────────
struct Peer : DecoderPeer {
    std::mutex m; std::vector<std::vector<uint8_t>> bin; std::vector<std::string> txt;
    bool open() const override { return true; }
    void binary(const uint8_t* d, size_t n) override { std::lock_guard<std::mutex> lk(m); bin.emplace_back(d, d + n); }
    void text(const std::string& s) override { std::lock_guard<std::mutex> lk(m); txt.push_back(s); }
};
/** A 40 Hz OTH radar (test-periodic-cancel's model: a 9 ms chirp each period, fractional period, phase advance). */
static void addRadar(std::vector<cf>& x, double rate, double db, double faxA = 1.0, double hz = 39.95) {
    const double P = rate / hz, radA = faxA * std::pow(10, db / 20);
    double tIn = 0, k = 0;
    for (size_t n = 0; n < x.size(); ++n) {
        const double tau = tIn / rate, T = std::min(0.009, 0.4 * P / rate);
        if (tau < T) {
            const double f0 = -2800, kk = 5600 / T, ph = 2 * M_PI * (f0 * tau + 0.5 * kk * tau * tau) - 0.373 * k;
            const double amp = radA * 2.0 * std::sin(M_PI * tau / T);
            x[n] += cf((float)(amp * std::cos(ph)), (float)(amp * std::sin(ph)));
        }
        tIn += 1; if (tIn >= P) { tIn -= P; k += 1; }
    }
}
static void addNoise(std::vector<cf>& x, double rel, unsigned seed) {
    std::mt19937 r(seed); std::normal_distribution<double> g(0, rel / std::sqrt(2.0));
    for (auto& v : x) v += cf((float)g(r), (float)g(r));
}
struct HostOut { int starts = 0, stops = 0, phUsed = 0; bool engaged = false; std::vector<std::vector<uint8_t>> lines; std::vector<std::string> logs; };
static HostOut throughHost(const std::vector<cf>& x, double rate, bool ctlOn) {
    DecoderHost::ctlOffForTest().store(!ctlOn);
    DecoderHost::Env e; const double dial = 8038100;
    e.dialHz = [dial] { return dial; }; e.rfOfAudio = [dial](double a) { return dial + a; }; e.modeOf = [] { return std::string("usb"); };
    HostOut o; std::mutex lm;
    e.log = [&](const std::string& l) { std::lock_guard<std::mutex> g(lm); o.logs.push_back(l); };
    DecoderHost h(e, "tones-raw");
    auto p = std::make_shared<Peer>(); h.addPeer(p);
    h.start("wefax", "{\"lpm\":120,\"carrier\":1900,\"deviation\":400,\"image_width\":1809,\"use_phasing\":true,\"auto_start\":true,\"auto_stop\":true}");
    const size_t tb = 240;
    for (size_t i = 0; i < x.size(); i += tb) {
        h.feedChannelIq(x.data() + i, (int)std::min(tb, x.size() - i), rate, true);
        while (h.queuedChannelIqSec() > 0.5) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (i % (size_t)(rate * 5) < tb && h.radarInfo().state == PeriodicCanceller::Engaged) o.engaged = true;
    }
    for (int w = 0; w < 300 && h.queuedChannelIqSec() > 0; ++w) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    { std::lock_guard<std::mutex> lk(p->m);
      for (auto& fr : p->bin) {
          if (fr.empty()) continue;
          if (fr[0] == 0x02) o.starts++;
          else if (fr[0] == 0x03) o.stops++;
          else if (fr[0] == 0x01 && fr.size() >= 9) o.lines.emplace_back(fr.begin() + 9, fr.end());
      } }
    { std::lock_guard<std::mutex> g(lm); for (auto& l : o.logs) if (l.find("phasing: pulse") != std::string::npos && l.find("used") != std::string::npos) o.phUsed++; }
    h.shutdown();
    DecoderHost::ctlOffForTest().store(false);
    return o;
}
static Scene hostScene() {
    Scene s; s.lead = 20;   // the canceller finds the radar and engages before the first chart
    s.parts = { { Seg::Start, 10 }, { Seg::Phasing, 30, 0.20 }, { Seg::Picture, 100, 0, false, 0 },
                { Seg::Static, 30 },
                { Seg::Start, 8 }, { Seg::Phasing, 30, 0.60 }, { Seg::Picture, 100, 0, false, 1000 },
                { Seg::Stop, 10 }, { Seg::Black, 10 }, { Seg::Static, 10 } };
    return s;
}
static void host() {
    std::printf("── 3. a listener's tap (12 kS/s) through DecoderHost: 40 Hz radar +6 dB over the fax, the real canceller\n");
    const Scene s = hostScene();
    std::vector<cf> x = analytic(s, 12000, false);   // USB dial at DC: audio a at +a
    addNoise(x, 0.1, 3);
    std::vector<cf> xr = x; addRadar(xr, 12000, 6);
    const HostOut now = throughHost(xr, 12000, true), before = throughHost(xr, 12000, false);
    std::printf("   with the control stream:   canceller engaged %d, %d START, %d stop, %d phasing used\n", now.engaged, now.starts, now.stops, now.phUsed);
    std::printf("   cleaned copy only (before): canceller engaged %d, %d START, %d stop, %d phasing used\n", before.engaged, before.starts, before.stops, before.phUsed);
    for (auto& l : now.logs) if (l.find("radar canceller") != std::string::npos) std::printf("     %s\n", l.c_str());
    ok(now.engaged, "the canceller engaged on the radar");
    ok(now.starts == 2 && now.phUsed == 2 && now.stops >= 1, "with the control stream: two charts, both phased, the stop tone heard");
    ok(now.starts >= before.starts && now.phUsed >= before.phUsed && now.stops >= before.stops, "…never fewer than the cleaned copy alone");
    // no radar: the canceller stands by — the control stream is never fed, every row as before, bit for bit
    const HostOut a = throughHost(x, 12000, true), b = throughHost(x, 12000, false);
    ok(!a.engaged && a.starts == 2 && a.lines == b.lines && a.starts == b.starts && a.stops == b.stops,
       "no radar: standing by, two charts, every row bit-identical with and without the control path (" + std::to_string(a.lines.size()) + " rows)");
}

// ── 4. a background WEFAX VFO ───────────────────────────────────────────────────────────────────────────────────────────
static int bgCharts(const std::vector<cf>& x, double rate, double centre, double dial, bool ctlOn, const std::string& dir, std::string& list, int* phUsed = nullptr) {
    DecoderHost::ctlOffForTest().store(!ctlOn);
    std::string mk = "rm -rf '" + dir + "' && mkdir -p '" + dir + "'"; if (std::system(mk.c_str()) != 0) return -1;
    gallery::Store store; store.setDir(dir);
    FileSlots slots("", [] { return 4; });
    bg::BgRunner r; bg::BgRunner::Params p;
    p.sampleRate = rate; p.centreHz = centre; p.fftSize = 8192; p.slots = &slots; p.store = &store;
    p.profile.centreHz = centre;
    bg::Vfo v; v.mode = "usb"; v.dec = "wefax"; v.hz = dial;
    p.profile.vfos = { v };
    std::mutex lm;
    int ph = 0;
    p.log = [&](const std::string& t) { std::lock_guard<std::mutex> g(lm);
        if (t.find("phasing: pulse") != std::string::npos && t.find("used") != std::string::npos) ph++;
        if (t.find("radar canceller") != std::string::npos || (std::getenv("TR_DEBUG") && t.find("wefax") != std::string::npos)) std::printf("     [bg-%s] %s\n", ctlOn ? "ctl" : "old", t.c_str()); };
    p.wefaxHourSecs = 3600;
    r.start(p);
    for (size_t i = 0; i < x.size(); i += 16384) {
        while (r.queuedForTest() > 48000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        r.feedIq(x.data() + i, (int)std::min<size_t>(16384, x.size() - i));
    }
    while (r.queuedForTest() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    std::this_thread::sleep_for(std::chrono::milliseconds(3000));
    r.stop();
    list = store.listJson("wefax", 20);
    DecoderHost::ctlOffForTest().store(false);
    if (phUsed) *phUsed = ph;
    // the charts saved: the store's index, one line an item
    int n = 0; if (FILE* f = std::fopen((dir + "/index.jsonl").c_str(), "r")) { int c; while ((c = std::fgetc(f)) != EOF) n += c == '\n'; std::fclose(f); }
    return n;
}
static void background() {
    std::printf("── 4. a background WEFAX VFO (48 kS/s, the fax 6 kHz off centre), radar +6 dB, the canceller on its slice\n");
    const Scene s = hostScene();
    const double rate = 48000, centre = 8030000, dial = 8036000;
    std::vector<cf> x = analytic(s, rate, false, dial - centre);
    addNoise(x, 0.3, 5);
    addRadar(x, rate, 6);
    const char* tmp = std::getenv("TMPDIR");
    const std::string base = std::string(tmp ? tmp : "/tmp") + "/wefax-tones-raw";
    std::string lNow, lOld;
    int phNow = 0, phOld = 0;
    const int now = bgCharts(x, rate, centre, dial, true, base + "/ctl", lNow, &phNow);
    const int old = bgCharts(x, rate, centre, dial, false, base + "/old", lOld, &phOld);
    std::printf("   gallery: %d chart(s) with the control stream (%d phased), %d without (%d phased)\n", now, phNow, old, phOld);
    ok(now == 2 && phNow == 2, "with the control stream: two charts in the gallery, both phased");
    ok(now >= old && phNow >= phOld, "…never fewer than without");
}

// ── a real capture (+ a synthetic radar) ───────────────────────────────────────────────────────────────────────────────
namespace capr {
struct Lane {
    std::string name; int mode = 0;   // 0 no canceller, 1 canceller + control (now), 2 canceller alone (before)
    vibedsp::RxPipeline p; std::unique_ptr<DecoderHost> h; std::shared_ptr<Peer> peer;
    std::vector<std::string> logs; std::mutex lm;
};
static void decIqCb(void* c, const vibedsp::cf32* x, int n, double rate) {
    auto* L = (Lane*)c;
    DecoderHost::ctlOffForTest().store(L->mode == 2);
    L->h->feedChannelIq(reinterpret_cast<const std::complex<float>*>(x), n, rate, true);
}
static void audioCb(void*, const float*, int, int, int) {}
static int run(const char* file, double t0, double t1, double radarDb) {
    FILE* f = std::fopen(file, "rb");
    if (!f) { std::printf("   not run — %s is not here\n", file); return 3; }
    const int rate = 48000; const double dial = 8038100;
    const char* msg = "{\"lpm\":120,\"carrier\":1900,\"deviation\":400,\"image_width\":1809,\"use_phasing\":true,\"auto_start\":true,\"auto_stop\":true}";
    std::vector<std::unique_ptr<Lane>> lanes;
    for (int m = 0; m < 3; ++m) {
        auto L = std::make_unique<Lane>(); L->mode = m; L->name = m == 0 ? "off" : m == 1 ? "ctl" : "old";
        DecoderHost::Env e;
        e.dialHz = [dial] { return dial; }; e.rfOfAudio = [dial](double a) { return dial + a; }; e.modeOf = [] { return std::string("usb"); };
        Lane* lp = L.get();
        e.log = [lp](const std::string& l) { std::lock_guard<std::mutex> g(lp->lm); lp->logs.push_back(l); };
        L->h.reset(new DecoderHost(e, "cap-" + L->name));
        L->peer = std::make_shared<Peer>(); L->h->addPeer(L->peer);
        L->h->start("wefax", msg);
        if (m == 0) L->h->radarForceOffForTest();
        vibedsp::RxPipeline::Callbacks cb{}; cb.ctx = L.get(); cb.audio = audioCb; cb.decIq = decIqCb;
        L->p.setMeasureThread(false);
        L->p.start(rate, 1024, 10.0, 48000, cb);
        L->p.setTune(0, vibedsp::RxPipeline::Mode::SSB_USB, 2700);
        { const auto w = L->h->decoderTap(); L->p.setDecoderTap(w.hz, w.flat); }
        lanes.push_back(std::move(L));
    }
    std::fseek(f, (long)(t0 * rate * 2), SEEK_SET);
    const size_t blk = rate / 50, total = (size_t)((t1 - t0) * rate);
    std::vector<unsigned char> raw(blk * 2); std::vector<vibedsp::cf32> z(blk);
    // the radar at radarDb over the capture's own power (measured on the first second)
    double pw = 0; size_t pn = 0, done = 0; const double P = rate / 39.95; double tIn = 0, k = 0, radA = -1;
    while (done < total) {
        const size_t r = std::fread(raw.data(), 2, std::min(blk, total - done), f);
        if (r == 0) break;
        for (size_t i = 0; i < r; ++i) z[i] = vibedsp::cf32((raw[2 * i] - 127.5f) / 128.0f, (raw[2 * i + 1] - 127.5f) / 128.0f);
        if (radA < 0) { for (size_t i = 0; i < r; ++i) pw += std::norm(z[i]); pn += r; if (pn >= (size_t)rate) radA = std::sqrt(pw / pn) * std::pow(10, radarDb / 20); }
        if (radA > 0 && radarDb > -90)
            for (size_t i = 0; i < r; ++i) {
                const double tau = tIn / rate, T = 0.009;
                if (tau < T) { const double kk = 5600 / T, ph = 2 * M_PI * (-2800 * tau + 0.5 * kk * tau * tau) - 0.373 * k;
                               const double a = radA * 2.0 * std::sin(M_PI * tau / T); z[i] += vibedsp::cf32((float)(a * std::cos(ph)), (float)(a * std::sin(ph))); }
                tIn += 1; if (tIn >= P) { tIn -= P; k += 1; }
            }
        for (auto& L : lanes) L->p.feed(z.data(), (int)r);
        done += r;
        for (auto& L : lanes) while (L->h->queuedChannelIqSec() > 0.5) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::fclose(f);
    for (auto& L : lanes) { L->p.stop(); for (int w = 0; w < 500 && L->h->queuedChannelIqSec() > 0; ++w) std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    for (auto& L : lanes) {
        int st = 0, sp = 0, rows = 0;
        { std::lock_guard<std::mutex> lk(L->peer->m); for (auto& fr : L->peer->bin) { if (fr.empty()) continue; st += fr[0] == 0x02; sp += fr[0] == 0x03; rows += fr[0] == 0x01; } }
        int ph = 0;
        { std::lock_guard<std::mutex> g(L->lm);
          for (auto& l : L->logs) {
              if (l.find("phasing: pulse") != std::string::npos && l.find("used") != std::string::npos) ph++;
              if (l.find("wefax") != std::string::npos || l.find("radar canceller") != std::string::npos || l.find("start tone") != std::string::npos
                  || l.find("stop tone") != std::string::npos || l.find("phasing") != std::string::npos) std::printf("     [%s] %s\n", L->name.c_str(), l.c_str());
          } }
        std::printf("   %-3s %d START, %d stop, %d phasing used, %d rows, canceller %s\n", L->name.c_str(), st, sp, ph, rows,
                    L->mode == 0 ? "off" : L->h->radarNote().c_str());
        L->h->shutdown();
    }
    DecoderHost::ctlOffForTest().store(false);
    return 0;
}
} // namespace capr

int main(int argc, char** argv) {
    if (argc >= 5 && std::strcmp(argv[1], "--capture") == 0)
        return capr::run(argv[2], std::atof(argv[3]), std::atof(argv[4]), argc > 5 ? std::atof(argv[5]) : -99);
    const char* only = std::getenv("TR_ONLY");   // a developer's shortcut: one section ("1" … "4")
    auto want = [only](char c) { return !only || std::strchr(only, c) != nullptr; };
    if (want('1')) leads();
    if (want('2')) decoder();
    if (want('3')) host();
    if (want('4')) background();
    if (only && std::strchr(only, '5')) {   // developer: the copies' alignment in each host (WEFAX_DEBUG=1 prints it per phasing line)
        DecoderHost::ctlAlwaysForTest().store(true);
        const Scene s = hostScene();
        std::vector<cf> x = analytic(s, 12000, false); addNoise(x, 0.1, 3);
        throughHost(x, 12000, true);
        std::fprintf(stderr, "---- background\n");
        std::vector<cf> y = analytic(s, 48000, false, 6000); addNoise(y, 0.3, 5);
        std::string l; bgCharts(y, 48000, 8030000, 8036000, true, "/tmp/wefax-tones-raw-leads", l);
        DecoderHost::ctlAlwaysForTest().store(false);
    }
    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
