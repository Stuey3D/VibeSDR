// ★★ V12 EXPORT FOR ANALYSIS — THE CLEAN FEED (RxPipeline::Callbacks::clean + vibe_clean_feed.h).
//
//   1. THE TAP IS BEFORE EVERY TREATMENT. The real RxPipeline on SAM (mono path), AM stereo (two-ear path), USB and WFM
//      stereo, fed a station with 50 Hz hum and a neighbour's whistle: once with the whistle notch, ELECTRIC NOTCH, the hiss
//      ease and the loudness leveller ON plus the host's NR (VoiceNR) and LMS auto notch run on the heard block, once with all
//      of them OFF. The clean tap must be BIT-IDENTICAL between the two runs, while the heard audio differs (the treatments
//      really ran). The squelch, like NR, is the host's and acts after the callback, so it cannot reach the tap either.
//   2. Off = never fires (no copy, no call), and the heard audio is bit-identical with the tap on or off.
//   3. The wire frame (format 5, tag 2), Opus or PCM; the feed STOPS ON ITS OWN at kMaxSec (an injected clock).
//   4. Cost: one minute of clean audio through the feed's Opus encoder, mono and stereo.
// ★ SILENT: everything is generated and measured in memory.
#include "vibedsp/vibedsp.h"
#include "vibedsp/voice_clean.h"
#include "decoders/auto_notch.h"
#include "vibe_clean_feed.h"

#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

using namespace vibedsp;
using vibe::AutoNotch;
using M = RxPipeline::Mode;
using C = std::complex<double>;
static int pass = 0, fail = 0;
static void ok(bool c, const char* what) { (c ? pass : fail)++; std::printf("   %s %s\n", c ? "ok  " : "FAIL", what); }
static bool same(const std::vector<float>& a, const std::vector<float>& b) {
    return a.size() == b.size() && !a.empty() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

struct Host {
    std::vector<float> clean, heard;
    int cleanCh = 0, cleanCalls = 0;
    bool nr = false, notch = false;
    VoiceNR* nrEng = nullptr;
    AutoNotch* notchEng = nullptr;
    ~Host() { delete nrEng; delete notchEng; }
};

/** A station at FC carrying speech-like tones + 50 Hz hum (and harmonics), a whistling neighbour 5 kHz up, noise. */
static std::vector<std::complex<float>> station(double FS, double FC, double secs, bool wfm) {
    std::mt19937 rng(11); std::normal_distribution<double> Nn(0, std::sqrt(2e-6 / 2));
    const size_t n = (size_t)(secs * FS);
    std::vector<std::complex<float>> iq(n);
    double pc = 0, pn = 0, ph = 0;
    for (size_t i = 0; i < n; ++i) {
        const double t = (double)i / FS;
        const double prog = 0.3 * std::sin(2 * M_PI * 440 * t) * (0.6 + 0.4 * std::sin(2 * M_PI * 1.3 * t))
                          + 0.2 * std::sin(2 * M_PI * 1210 * t) + 0.1 * std::sin(2 * M_PI * 2600 * t);
        const double hum = 0.15 * std::sin(2 * M_PI * 50 * t) + 0.06 * std::sin(2 * M_PI * 150 * t);
        const double m = 0.6 * (prog + hum);
        C v;
        if (wfm) { ph += 2 * M_PI * (FC + 75000.0 * m) / FS; v = std::polar(1.0, ph); }
        else {
            pc += 2 * M_PI * FC / FS; pn += 2 * M_PI * (FC + 5000.0) / FS;
            v = (1.0 + m) * std::polar(1.0, pc) + 0.3 * std::polar(1.0, pn);
        }
        v += C(Nn(rng), Nn(rng));
        iq[i] = { (float)v.real(), (float)v.imag() };
    }
    return iq;
}

static Host run(const std::vector<std::complex<float>>& iq, double FS, double FC, M mode, double bw, bool treat, bool tap) {
    Host h;
    h.nr = treat; h.notch = treat;
    RxPipeline::Callbacks cb; cb.ctx = &h;
    cb.audio = [](void* c, const float* pcm, int frames, int ch, int) {
        auto* H = (Host*)c;
        std::vector<float> x(pcm, pcm + (size_t)frames * ch);
        if (ch == 1) {   // the host's own treatments, exactly where the server runs them (onClientAudio): notch, then NR
            if (H->notch) { if (!H->notchEng) H->notchEng = new AutoNotch(); H->notchEng->process(x.data(), frames); }
            if (H->nr) { if (!H->nrEng) { H->nrEng = new VoiceNR(48000); H->nrEng->setStrength(1.0f); } H->nrEng->process(x.data(), frames); }
        }
        H->heard.insert(H->heard.end(), x.begin(), x.end());
    };
    cb.clean = [](void* c, const float* pcm, int frames, int ch, int rate) {
        auto* H = (Host*)c;
        H->cleanCalls++; H->cleanCh = ch; (void)rate;
        H->clean.insert(H->clean.end(), pcm, pcm + (size_t)frames * ch);
    };
    RxPipeline p; p.setMeasureThread(false);
    p.start(FS, 1024, 20.0, 48000, cb);
    p.setCleanTap(tap);
    p.setHetNotch(treat); p.setMainsNotch(treat, 50); p.setHissEase(treat); p.setLoudnessLevellerBench(!treat);
    if (mode == M::WFM) p.setStereoEnabled(true);
    p.setTune(FC, mode, bw);
    for (size_t i = 0; i < iq.size(); i += 960)
        p.feed(reinterpret_cast<const cf32*>(iq.data() + i), (int)std::min<size_t>(960, iq.size() - i));
    p.stop();
    return h;
}

int main() {
    std::printf("── 1. the clean tap is before every treatment ──\n");
    struct Case { const char* name; M mode; double FS, FC, bw; bool wfm; };
    const Case cases[] = {
        { "SAM (mono path)",       M::SAM,       96000.0,  12000.0, 12000.0, false },
        { "AM stereo (two ears)",  M::AM_STEREO, 96000.0,  12000.0, 12000.0, false },
        { "USB",                   M::SSB_USB,   96000.0,  11000.0,  2800.0, false },
        { "WFM stereo",            M::WFM,       480000.0, 0.0,    200000.0, true  },
    };
    for (const Case& k : cases) {
        const auto iq = station(k.FS, k.FC, 12.0, k.wfm);
        const Host on = run(iq, k.FS, k.FC, k.mode, k.bw, true, true);
        const Host off = run(iq, k.FS, k.FC, k.mode, k.bw, false, true);
        std::printf("   %s: %zu clean samples (%d ch) · heard %s\n", k.name, on.clean.size(), on.cleanCh,
                    same(on.heard, off.heard) ? "identical (no treatment acts here)" : "differs");
        char what[200];
        std::snprintf(what, sizeof what, "%s: clean tap bit-identical with NR / notches / hiss ease / leveller ON vs OFF", k.name);
        ok(same(on.clean, off.clean), what);
        if (!k.wfm) {
            std::snprintf(what, sizeof what, "%s: …while the heard audio really was treated (it differs)", k.name);
            ok(!same(on.heard, off.heard), what);
        } else {
            std::snprintf(what, sizeof what, "%s: no treatment in the pipeline — the clean block IS the heard block", k.name);
            ok(same(on.clean, off.heard), what);
        }
        std::snprintf(what, sizeof what, "%s: clean and heard have the same length and channel count", k.name);
        ok(on.clean.size() == on.heard.size() && on.cleanCh == (k.mode == M::SAM || k.mode == M::SSB_USB ? 1 : 2), what);
    }

    std::printf("── 2. off = never fires, and the heard audio does not care ──\n");
    {
        const auto iq = station(96000.0, 12000.0, 6.0, false);
        const Host tapOff = run(iq, 96000.0, 12000.0, M::SAM, 12000.0, true, false);
        const Host tapOn  = run(iq, 96000.0, 12000.0, M::SAM, 12000.0, true, true);
        ok(tapOff.cleanCalls == 0 && tapOff.clean.empty(), "tap off: the clean callback is never called");
        ok(same(tapOff.heard, tapOn.heard), "the heard audio is bit-identical with the tap on or off");
    }

    std::printf("── 3. the wire frame, and it stops on its own ──\n");
    {
        using namespace vibe::cleanfeed;
        const auto t0 = Clock::now();
        Feed pcm; pcm.start(t0, false);
        std::vector<float> x(960, 0.25f);
        std::vector<std::vector<uint8_t>> out;
        pcm.frame(x.data(), 960, 1, 64000, out);
        ok(out.size() == 1 && out[0].size() == 8 + 960 * 2, "PCM: one frame, 8-byte head + int16 payload");
        ok(out[0][0] == 1 && out[0][1] == 5 && out[0][6] == kTag && out[0][7] == 0, "head: ch 1 · format 5 · tag 2 (clean) · inner 0 (PCM)");
        uint32_t sr = out[0][2] | (out[0][3] << 8) | (out[0][4] << 16) | ((uint32_t)out[0][5] << 24);
        int16_t s0; std::memcpy(&s0, out[0].data() + 8, 2);
        ok(sr == 48000 && s0 == (int16_t)std::lround(0.25f * 32767.0f), "48000 LE, and the samples as sent");
        ok(!pcm.expired(t0 + std::chrono::seconds(64)), "still running at 64 s");
        ok(pcm.expired(t0 + std::chrono::milliseconds((long)(kMaxSec * 1000))), "STOPS ON ITS OWN at kMaxSec (65 s) — no client needed");
        ok(std::fabs(pcm.secondsSent() - 0.02) < 1e-9, "counts what it sent (20 ms)");
#ifdef VIBE_HAVE_OPUS
        Feed op; op.start(t0, true);
        out.clear();
        std::vector<float> st(2 * 4800);
        for (int i = 0; i < 4800; ++i) { st[2 * i] = 0.3f * std::sin(i * 0.05f); st[2 * i + 1] = 0.3f * std::sin(i * 0.07f); }
        op.frame(st.data(), 4800, 2, 96000, out);
        bool heads = !out.empty();
        for (auto& f : out) heads = heads && f[0] == 2 && f[1] == 5 && f[6] == kTag && f[7] == 3 && f.size() > 8;
        ok(out.size() == 5 && heads, "Opus: 100 ms stereo = five 20 ms packets, each tagged format 5 / tag 2 / inner 3");
#else
        std::printf("   (no libopus in this build: the Opus frame check is not run)\n");
#endif
    }

    std::printf("── 4. cost ──\n");
#ifdef VIBE_HAVE_OPUS
    for (int ch = 1; ch <= 2; ++ch) {
        using namespace vibe::cleanfeed;
        Feed f; f.start(Clock::now(), true);
        std::vector<float> x((size_t)960 * ch);
        std::mt19937 rng(3); std::normal_distribution<float> N(0.0f, 0.1f);
        std::vector<std::vector<uint8_t>> out;
        size_t bytes = 0;
        const auto a = std::chrono::steady_clock::now();
        for (int blk = 0; blk < 60 * 50; ++blk) {   // one minute in 20 ms blocks
            for (int i = 0; i < 960; ++i) for (int c = 0; c < ch; ++c) x[(size_t)i * ch + c] = 0.3f * std::sin((blk * 960 + i) * 0.04f * (c + 1)) + N(rng);
            out.clear(); f.frame(x.data(), 960, ch, ch == 2 ? 96000 : 64000, out);
            for (auto& o : out) bytes += o.size();
        }
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count();
        std::printf("   %s: one minute encoded in %.3f s = %.2f %% of one core while it runs · %.0f kbit/s on the wire\n",
                    ch == 2 ? "stereo" : "mono", s, 100.0 * s / 60.0, bytes * 8.0 / 60.0 / 1000.0);
        ok(s < 6.0, ch == 2 ? "stereo encode well under 10 % of a core" : "mono encode well under 10 % of a core");
    }
#else
    std::printf("   (no libopus: not measured)\n");
#endif

    std::printf("\n%d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
