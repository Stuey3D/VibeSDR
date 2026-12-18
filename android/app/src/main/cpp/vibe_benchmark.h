// VibeSDR — the server benchmark: what THIS box can carry (Stuart, 2026-09-19).
//
// ★★★ WHY. A low-end box that cannot run WFM stereo should say so before a listener finds out as dropouts.
//     Lite runs this at first setup and switches red features OFF by default (the owner may override); the full
//     versions offer it at the top of setup as advice. Design: memory lite_first_setup_benchmark.md.
// ★★★ THE REAL CHAIN ON SYNTHETIC SIGNALS — RxPipeline exactly as the server builds it (its own thread options,
//     which every multi-core server switches on through VIBE_DSP_THREADS — g_vsSplitDefault), fed a generated station. bench_wfm did the same and
//     matched the live Pi 2 within a few per cent.
// ★★★ SCORED BY THE HOTTEST THREAD against ONE core, never the average: the admin page's 4-core average once read
//     25 % with the audio already dead. Each thread's CPU is read from /proc/self/task; the worst one, over the
//     signal's own duration, is "% of a core in real time". Green < 70, amber 70-85, red > 85.
// ★ A recommended sample rate is never below 1.024 MS/s (RTLs struggle below ~1 MHz — Stuart); lower rates stay
//   a manual choice only.
// ★ Every future decoder adds its row here (the rule is Stuart's): an update re-runs it, so a new decoder starts
//   switched off on a box it would overload.
#pragma once
#include "vibe_dab_own.h"   // ★★ V12 own station: nFromBench — the dabStations block
#include "vibe_dab_wide.h"  // ★★ V12 Phase 2: dabListeners — the DAB locked-range profile
#include "vibe_benchmark_ahf.h"   // ★★ b100 the Airspy HF+'s own sample path (ahf_iq_1475) — the R6 rate verdict reads it
#include "vibedsp/vibedsp.h"
#include "vibedsp/vibe_denormals.h"
#include "vibedsp/voice_clean.h"   // ★ b101 the shared dial's per-listener server NR (sh_fx)
#include "decoders/auto_notch.h"
#if defined(VIBE_HAVE_OPUS)
#include "opus_audio_encoder.h"   // ★ a listener's audio is encoded per listener — see runListener
#endif
// ★ OUTSIDE the Opus guard: the snail's all-core calibration runs as the benchmark's first step on
//   every build. It had been put inside it, so the iOS lib (built without Opus) failed with
//   "undeclared identifier vibehealth" — found by the first build_ios.sh since (2026-09-28).
#include "vibe_health.h"
#include "vibe_benchmark_decoders.h"   // ★ every decoder timed, and how many at once (B6)
#include "vibe_benchmark_more.h"       // ★ …every decoder after the first eight, and the defaults rule (2026-10-31)
#include "vibe_benchmark_hw.h"         // ★ V12 which rows the radios HERE can use (2026-11-03)
#include <algorithm>
#include <random>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <dirent.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>

namespace vibe {

/** ★★★ WHERE IT HAS GOT TO, live (Stuart, 2026-09-20: "us humans need to see things working"). Two minutes of a
 *  blank screen is indistinguishable from a hang, and the one thing an owner must not do is power-cycle the box
 *  in the middle of it. runBenchmark keeps this up to date as it goes; a host reads it from another thread —
 *  the HTTP server is still answering while the measurement runs, because only the RADIO is stopped.
 *  ★ Steps, not seconds: each scenario takes about as long as the next, so a step count is an honest bar. A
 *    remaining-time estimate would be a guess dressed up as a fact. */
struct BenchProgress {
    std::atomic<bool> running{false};
    std::atomic<int>  step{0}, steps{0};
    std::mutex        m;
    std::string       label;
};
inline BenchProgress& benchProgress() { static BenchProgress p; return p; }

/** Move to the next step and name it. */
inline void benchStep(const std::string& label) {
    auto& p = benchProgress();
    p.step.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lk(p.m);
    p.label = label;
}
/** {"running":bool,"step":n,"steps":n,"label":"..."} — what a progress bar needs and nothing more. */
inline std::string benchProgressJson() {
    auto& p = benchProgress();
    std::string label;
    { std::lock_guard<std::mutex> lk(p.m); label = p.label; }
    std::string esc;
    for (char c : label) { if (c == '"' || c == '\\') esc += '\\'; esc += c; }
    return std::string("{\"running\":") + (p.running.load() ? "true" : "false")
         + ",\"step\":" + std::to_string(p.step.load())
         + ",\"steps\":" + std::to_string(p.steps.load())
         + ",\"label\":\"" + esc + "\"}";
}

namespace benchdetail {
using vibedsp::cf32;
using vibedsp::RxPipeline;

#if defined(__APPLE__)
inline std::map<long, std::string>& macNames() { static std::map<long, std::string> m; return m; }
inline std::mutex& macNamesMutex() { static std::mutex m; return m; }
#endif
/** CPU seconds per thread of this process, by thread id. Linux / Android: /proc/self/task/<tid>/stat; the Mac: Mach. */
inline std::map<long, double> threadCpu() {
    std::map<long, double> out;
#if defined(__linux__) || defined(__ANDROID__)
    const double hz = (double)sysconf(_SC_CLK_TCK);
    if (DIR* d = opendir("/proc/self/task")) {
        while (dirent* e = readdir(d)) {
            if (e->d_name[0] == '.') continue;
            char path[96]; snprintf(path, sizeof path, "/proc/self/task/%s/stat", e->d_name);
            if (FILE* f = fopen(path, "r")) {
                char buf[1024]; size_t n = fread(buf, 1, sizeof buf - 1, f); fclose(f); buf[n] = 0;
                // ★ Fields after the ")" of the comm, which may itself hold spaces: utime is field 14, stime 15.
                const char* p = strrchr(buf, ')');
                unsigned long ut = 0, st = 0;
                if (p && sscanf(p + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &ut, &st) == 2)
                    out[atol(e->d_name)] = (ut + st) / hz;
            }
        }
        closedir(d);
    }
#elif defined(__APPLE__)
    /* ★★ V12 (2026-11-03): THE MAC TOO. This read nothing on macOS, so every row there counted the feeding thread alone
     *  — a pipeline's workers, a listener's demodulator, its Opus encode, all invisible, and the Mac's figures read low.
     *  The decoder rows' own Mach reader (benchdec::threadTimes) already does it; its names are kept for threadName. */
    std::lock_guard<std::mutex> lk(macNamesMutex());
    for (const auto& kv : benchdec::threadTimes()) { out[(long)kv.first] = kv.second.sec; macNames()[(long)kv.first] = kv.second.name; }
#endif
    return out;
}
inline std::string threadName(long tid) {
#if defined(__linux__) || defined(__ANDROID__)
    char path[96]; snprintf(path, sizeof path, "/proc/self/task/%ld/comm", tid);
    if (FILE* f = fopen(path, "r")) { char b[64] = {0}; if (fgets(b, sizeof b, f)) { fclose(f); std::string s(b); while (!s.empty() && s.back() == '\n') s.pop_back(); return s; } fclose(f); }
#elif defined(__APPLE__)
    std::lock_guard<std::mutex> lk(macNamesMutex());
    auto it = macNames().find(tid);
    if (it != macNames().end() && !it->second.empty()) return it->second;
#endif
    return "thread";
}
inline double threadSelfCpu() { timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec / 1e9; }

/** A broadcast-FM station that DECODES: stereo, a 19 kHz pilot and REAL RDS — group 0A with proper checkwords,
 *  differentially encoded, biphase on 57 kHz locked to the pilot (the encoder from vibedsp/test/test_rds_dsp.cpp).
 *  ★★ It has to decode: the Advanced RDS scopes (the eye) only run once RDS locks, so a noise-like subcarrier made
 *     that row read ~free on the Pi 2, where live it costs ~16 % of a core. */
inline std::vector<cf32> fmStation(double fs, double seconds, double offset) {
    using vibedsp::RdsDecoder;
    auto enc = [](uint16_t data, int off) {
        const uint16_t cw = RdsDecoder::checkword(data) ^ RdsDecoder::OFFSET[off];
        return ((uint32_t)data << 10) | cw;
    };
    std::vector<int> bits;
    const char* PS = "VIBESDR ";
    for (int addr = 0; addr < 4; ++addr) {
        const uint32_t blk[4] = { enc(0xC0DE, 0), enc((uint16_t)(addr & 3), 1), enc(0x1234, 2),
                                  enc((uint16_t)(((uint8_t)PS[addr * 2] << 8) | (uint8_t)PS[addr * 2 + 1]), 4) };
        for (int b = 0; b < 4; ++b) for (int k = 25; k >= 0; --k) bits.push_back((blk[b] >> k) & 1);
    }
    std::vector<int> m(bits.size()); int prev = 0;
    for (size_t k = 0; k < bits.size(); ++k) { m[k] = prev ^ bits[k]; prev = m[k]; }
    const int n = (int)(fs * seconds);
    std::vector<cf32> iq(n);
    double ph = 0.0;
    for (int i = 0; i < n; ++i) {
        const double t = i / fs;
        const double L = 0.25 * std::cos(2 * M_PI * 1000.0 * t), R = 0.25 * std::cos(2 * M_PI * 4000.0 * t);
        const double pilot = 0.1 * std::cos(2 * M_PI * 19000.0 * t);
        const double stereo = (L - R) * std::cos(2 * M_PI * 38000.0 * t);
        const long kb = (long)std::floor(t * 1187.5);
        const double phInBit = (t * 1187.5 - kb) * 2 * M_PI;
        const double manch = ((phInBit < M_PI) ? 1.0 : -1.0) * (m[(size_t)kb % m.size()] ? 1.0 : -1.0);
        const double rds = 0.05 * manch * std::cos(2 * M_PI * 57000.0 * t);
        const double mpx = (L + R) + pilot + stereo + rds;
        ph += 2 * M_PI * (offset + 75000.0 * mpx) / fs;
        if (ph > 2 * M_PI) ph -= 2 * M_PI; else if (ph < -2 * M_PI) ph += 2 * M_PI;
        iq[i] = cf32((float)(0.5 * std::cos(ph)), (float)(0.5 * std::sin(ph)));
    }
    return iq;
}
/** A narrowband voice-ish signal (two tones, AM-modulated) near `offset` — for NFM / AM / SSB. */
inline std::vector<cf32> nbSignal(double fs, double seconds, double offset) {
    const int n = (int)(fs * seconds);
    std::vector<cf32> iq(n);
    double ph = 0.0;
    for (int i = 0; i < n; ++i) {
        const double t = i / fs;
        const double a = 0.3 * (1.0 + 0.5 * std::sin(2 * M_PI * 700.0 * t) + 0.3 * std::sin(2 * M_PI * 1700.0 * t));
        ph += 2 * M_PI * offset / fs; if (ph > 2 * M_PI) ph -= 2 * M_PI;
        iq[i] = cf32((float)(a * std::cos(ph)), (float)(a * std::sin(ph)));
    }
    return iq;
}

struct Result { std::string id, label; double rate = 0, pct = 0; std::string hottest;
                int decoded = -1, ms = -1;   // ★ decoder rows: what was decoded; every row: its wall time
                long dropped = -1;           // ★ V12 wide rows: IQ buffers / listener blocks lost (0 = it kept up)
                std::vector<std::pair<std::string, double>> threads; };   // every thread's own % — see runOne

static void noAudio(void*, const float*, int, int, int) {}
static void noSpec(void*, const float*, int) {}
static void noPs(void*, uint16_t, const char*) {}
static void noText(void*, const char*) {}
static void noExt(void*, const vibedsp::RxPipeline::Callbacks::RdsExt&) {}

/* ★★★ b101 THE SHARED DIAL'S PER-LISTENER SERVER DSP (local_sdr_shim.cpp onAudioFxPerListener / NbTwin) — counted in the
 *  shared dial's user cap (Stuart: per-listener server DSP is counted in the user capacity). Both run on the shared
 *  pipeline's own thread, beside it:
 *   • the NB TWIN — at most ONE per shared dial (a listener wanting the other channel-blanker setting): a channel-input
 *     pipeline fed the shared pipeline's channel IQ, plus the Opus encode of its stream. A fixed cost, mode-dependent;
 *   • the OLDER APPS' MASTER NR + auto notch stream and its Opus encode — ONE, shared by every listener on an app that
 *     cannot run its own NR (Stuart 12-03: "one master NR for all listeners"), plain VoiceNR, no Adaptive. A fixed cost.
 *     (A current client whose values go stale gets a stream of its own for as long as they are missing — a transient,
 *     not counted.)
 *  MEASURED here, on this box, as the server runs them (thread CPU of the work itself). */
struct TwinCtx { RxPipeline* twin = nullptr; bool started = false; RxPipeline::Mode mode = RxPipeline::Mode::SSB_USB; double bw = 0;
                 double cpu = 0; std::vector<int16_t> pcm; int ch = 1;
#if defined(VIBE_HAVE_OPUS)
                 vibe::OpusAudioEncoder enc;
#endif
};
static void twinAudio(void* c, const float* p, int n, int ch, int) {
    auto* x = (TwinCtx*)c;
    x->pcm.resize((size_t)n * 2);
    for (int i = 0; i < n; i++) {   // ★ stereo-wrapped as the server sends it
        const float l = p[ch == 2 ? 2 * i : i], r = p[ch == 2 ? 2 * i + 1 : i];
        x->pcm[2 * i] = (int16_t)std::lround(std::max(-1.0f, std::min(1.0f, l)) * 32767.0f);
        x->pcm[2 * i + 1] = (int16_t)std::lround(std::max(-1.0f, std::min(1.0f, r)) * 32767.0f);
    }
#if defined(VIBE_HAVE_OPUS)
    x->enc.setBitrate(ch == 2 ? 96000 : 64000);
    std::vector<std::vector<uint8_t>> pk;
    x->enc.encode(x->pcm.data(), n, 2, pk);
#endif
}
/* ★ Timed with the steady clock, not the thread CPU clock: each call is well under a millisecond, and macOS's thread CPU
 *  clock is too coarse for that (it read 0.04 % for a WFM twin that costs 0.9 %). The work is inline on this thread and
 *  never waits, so its wall time IS its CPU time. */
static double benchNow() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static void twinTap(void* c, const cf32* z, int n, double fs) {
    auto* x = (TwinCtx*)c;
    const double t0 = benchNow();
    if (!x->started) {
        RxPipeline::Callbacks cb; cb.ctx = c; cb.audio = twinAudio;
        x->twin->start(fs, 256, 1.0, 48000, cb); x->twin->setTune(0.0, x->mode, x->bw); x->started = true;
    }
    if (x->mode == RxPipeline::Mode::WFM) x->twin->setNoiseBlanker(true); else x->twin->setNoiseBlankerHf(true);
    x->twin->feed(z, n);
    x->cpu += benchNow() - t0;
}
inline Result runNbTwin(const std::string& id, const std::string& label, double fs, RxPipeline::Mode mode, double bw,
                        const std::vector<cf32>& iq, double seconds) {
    Result r; r.id = id; r.label = label; r.rate = fs;
    TwinCtx c; RxPipeline twin; twin.setChannelInput(true); twin.setMeasureThread(false); twin.setRdsEnabled(false);
    c.twin = &twin; c.mode = mode; c.bw = bw;
    RxPipeline pipe; pipe.setMeasureThread(false);
    RxPipeline::Callbacks cb; cb.ctx = &c; cb.audio = noAudio; cb.spectrum = noSpec; cb.iq = twinTap;
    pipe.start(fs, 4096, 10.0, 48000, cb);
    pipe.setTune(200000.0, mode, bw);
    const int blk = 65536, total = (int)iq.size();
    for (int o = 0; o < std::min(total, (int)fs / 2); o += blk) pipe.feed(iq.data() + o, std::min(blk, total - o));
    c.cpu = 0;
    double fed = 0;
    while (fed < seconds * fs) { for (int o = 0; o < total; o += blk) pipe.feed(iq.data() + o, std::min(blk, total - o)); fed += total; }
    pipe.stop(); twin.stop();
    r.pct = 100.0 * c.cpu / (fed / fs);
    r.hottest = "vibe-dsp"; r.threads.push_back({ "the twin + its encode", r.pct });
    return r;
}
inline Result runServerFx(double seconds) {
    Result r; r.id = "sh_fx"; r.label = "Shared dial, the older apps' master NR + notch stream"; r.rate = 48000;
    std::vector<float> a(960);
    std::mt19937 rng(7); std::normal_distribution<float> g(0.0f, 0.05f);
    vibedsp::VoiceNR nr(48000); nr.setStrength(1.4f); nr.setAuto(false); vibe::AutoNotch an;   // ★ as the master runs: no Adaptive
#if defined(VIBE_HAVE_OPUS)
    vibe::OpusAudioEncoder enc; enc.setBitrate(64000);
#endif
    std::vector<int16_t> pcm(960 * 2);
    double ph = 0, cpu = 0; const int blocks = (int)(seconds * 50);
    for (int b = -25; b < blocks; ++b) {
        for (int i = 0; i < 960; i++) { ph += 2 * M_PI * 1000.0 / 48000.0; a[i] = 0.2f * (float)std::sin(ph) * (b % 50 < 30 ? 1.0f : 0.0f) + g(rng); }
        const double t0 = benchNow();
        an.process(a.data(), 960);
        nr.setInputGainDb(20.0f); nr.setChannelSnrDb(15.0f); nr.process(a.data(), 960);
        for (int i = 0; i < 960; i++) pcm[2 * i] = pcm[2 * i + 1] = (int16_t)std::lround(std::max(-1.0f, std::min(1.0f, a[i])) * 32767.0f);
#if defined(VIBE_HAVE_OPUS)
        std::vector<std::vector<uint8_t>> pk; enc.encode(pcm.data(), 960, 2, pk);
#endif
        if (b >= 0) cpu += benchNow() - t0;
    }
    r.pct = 100.0 * cpu / std::max(1.0, blocks / 50.0);
    r.hottest = "vibe-dsp"; r.threads.push_back({ "VoiceNR + auto notch + Opus", r.pct });
    return r;
}

/** Run one scenario: `seconds` of signal through a fresh RxPipeline, fed as fast as it will take it; the hottest
 *  thread's CPU over the signal's duration is the score. */
inline Result runOne(const std::string& id, const std::string& label, double fs, RxPipeline::Mode mode, double bw,
                     const std::vector<cf32>& iq, double seconds, bool rdsExt, double zoomSpanHz = 0.0) {
    Result r; r.id = id; r.label = label; r.rate = fs;
    static std::atomic<bool> rdsOff{false}, rdsOn{true};
    RxPipeline pipe;
    RxPipeline::Callbacks cb; cb.audio = noAudio; cb.spectrum = noSpec;
    // ★★ THE SERVER'S RDS CALLBACKS, ALWAYS. The pipeline skips RDS decoding entirely unless the host registers one
    //    (pipeline.cpp: wantRds needs cb.rdsPs/rdsText/rdsPi/rdsSig/rdsExt) and the Advanced RDS scopes also need
    //    rdsExt. A server always wires them, so without these every WFM row read LOW (no RDS decoder at all).
    cb.rdsPs = noPs; cb.rdsText = noText; cb.rdsExt = noExt;
    pipe.setRdsExtWantedFlag(rdsExt ? &rdsOn : &rdsOff);
    /* ★★ THE INSTRUMENT MUST WAIT HERE, NOT DROP. Advanced RDS is measured on its own thread
     *  (MpxMeasure, "vibe-mpx"), which on a live server drops blocks rather than delay audio. Fed as
     *  fast as the pipeline will take it — this whole function — a dropping instrument would score a
     *  fraction of its real cost and grade a Pi 2 green for a feature it cannot carry. */
    pipe.setMeasureBlocking(true);
    if (zoomSpanHz > 0) cb.zoomSpectrum = noSpec;   // ★ see KEEP-SHARP ZOOM below
    const auto before = threadCpu();
    const double self0 = threadSelfCpu();
    pipe.start(fs, 4096, 10.0, 48000, cb);
    pipe.setTune(200000.0, mode, bw);
    /* ★★ KEEP-SHARP ZOOM (config zoomSpectrum): a listener zoomed in deep on the station, at 10 frames a second.
     *  It runs on the feeding thread (vibe-dsp), so it lands in that thread's figure below. */
    if (zoomSpanHz > 0) {
        pipe.setZoomBins(1024);
        pipe.setZoomView(200000.0, zoomSpanHz, 10.0);
    }
    // Warm up: the first blocks build the chain and fault the buffers in; the CEQ and AGC settle.
    const int blk = 65536, total = (int)iq.size();
    for (int o = 0; o < std::min(total, (int)fs / 2); o += blk) pipe.feed(iq.data() + o, std::min(blk, total - o));
    const auto mid = threadCpu();
    const double selfMid = threadSelfCpu();
    double fed = 0;
    while (fed < seconds * fs) {
        for (int o = 0; o < total; o += blk) pipe.feed(iq.data() + o, std::min(blk, total - o));
        fed += total;
    }
    // ★★ READ THE WORKERS BEFORE stop(): stop() joins them, and a thread that has exited has taken its
    //    /proc/self/task entry — and its CPU figure — with it. What is still queued (a few blocks) is not counted,
    //    a small under-read against several seconds of signal.
    const auto after = threadCpu();
    const double selfEnd = threadSelfCpu();
    std::map<long, std::string> names;              // ★ named NOW, while the threads still exist
    for (const auto& kv : after) if (!before.count(kv.first)) names[kv.first] = threadName(kv.first);
    pipe.stop();
    const double sigSecs = fed / fs;
    // The feeding thread (vibe-dsp's role) and every worker the pipeline started.
    double best = (selfEnd - selfMid) / sigSecs; r.hottest = "vibe-dsp";
    r.threads.push_back({ "vibe-dsp", 100.0 * best });
    for (const auto& kv : after) {
        if (before.count(kv.first)) continue;       // a thread that existed before this scenario is not ours
        auto m = mid.find(kv.first);
        const double used = kv.second - (m != mid.end() ? m->second : 0.0);
        // ★ EVERY thread's own figure, not only the worst: Advanced RDS lands on vibe-demod, and on a box where
        //   that is not yet the hottest the cost would otherwise be invisible until it is.
        r.threads.push_back({ names[kv.first], 100.0 * used / sigSecs });
        if (used / sigSecs > best) { best = used / sigSecs; r.hottest = names[kv.first]; }
    }
    (void)self0;
    r.pct = 100.0 * best;
    return r;
}
#if defined(VIBE_HAVE_OPUS)
struct ListenerAudio { OpusAudioEncoder enc; std::vector<int16_t> i16; std::vector<std::vector<uint8_t>> pkts; long n = 0; };
#endif

/** One locked-range listener: the channel cut from the shared FFT, then that listener's demodulator — the two
 *  things feedOneClient does on the listener's own thread. Scored as the SUM of its threads: they are all its
 *  own, and on a real server they land on whichever core is free. */
inline Result runListener(const std::string& id, const std::string& label, double fs, int fftSize, int chanBins,
                          double chanRate, RxPipeline::Mode mode, double bw, const std::vector<cf32>& iq,
                          double seconds, const std::function<void(RxPipeline&)>& setup = nullptr) {
    Result r; r.id = id; r.label = label; r.rate = chanRate;
    /* ★★★ BEFORE THE PIPELINE IS BUILT. Taken after start(), its worker threads are already in `before` and are
     *  skipped as "not ours" — which silently dropped the demodulator AND the Opus encode from every locked-range
     *  row (they run on vibe-demod), leaving NFM at 3.8 % against 6.2 % live. */
    const auto before = threadCpu();
    static std::atomic<bool> rdsOff{false};
    vibedsp::Channelizer chan(fftSize);
    RxPipeline pipe;
    /* ★ NO SPECTRUM CALLBACK. A locked-range listener's own pipeline draws a waterfall only when the owner
     *  turned the private zoom view on (viewRx, config zoomSpectrum) — registering one here charged every
     *  listener a 1024-point FFT ten times a second that most never run: NFM read 14.3 % against 6.2 % live. */
    RxPipeline::Callbacks cb;
    cb.rdsPs = noPs; cb.rdsText = noText; cb.rdsExt = noExt;
    pipe.setRdsExtWantedFlag(&rdsOff);
    /* ★★ AND THE OPUS ENCODE, because every listener pays it and it is not small: the server encodes each
     *  listener's audio on that listener's own demod thread (see the note on setDemodThread). Without it this
     *  row read 3.9 % for an NFM listener the live Pi 2 costs 6.2 %. Where there is no libopus (the Android
     *  build) the server sends PCM and there is nothing to add. */
#if defined(VIBE_HAVE_OPUS)
    ListenerAudio la;
    cb.ctx = &la;
    const bool noEnc = std::getenv("VIBE_BENCH_NOENC") != nullptr;   // ★ temporary A/B: what does the encode cost?
    if (noEnc) cb.audio = noAudio; else
    cb.audio = [](void* ctx, const float* pcm, int frames, int ch, int) {
        auto* a = (ListenerAudio*)ctx;
        if (!a || frames <= 0) return;
        a->i16.resize((size_t)frames * ch);
        for (int i = 0; i < frames * ch; ++i) {
            const float v = pcm[i] * 32767.0f;
            a->i16[i] = (int16_t)(v > 32767.0f ? 32767.0f : (v < -32768.0f ? -32768.0f : v));
        }
        a->pkts.clear();
        a->enc.encode(a->i16.data(), frames, ch, a->pkts);
        a->n += (long)a->pkts.size();
    };
#else
    cb.audio = noAudio;
#endif
    pipe.start(chanRate, 1024, 10.0, 48000, cb);
    pipe.setTune(0.0, mode, bw);
    if (setup) setup(pipe);   // ★ a row's own switch (AUTO bandwidth on or off — see the AUTO rows in runBenchmark)
    std::vector<cf32> slice((size_t)chanBins);
    vibedsp::Channelizer::ExtractCtx ectx;
    const int centreBin = fftSize / 4;                  // a channel off centre, as a listener's would be
    /* ★★★ TIME THE LISTENER'S OWN WORK, NOT THE SHARED FFT. chan.feed() runs the forward transform on THIS
     *  thread, and charging that to a listener read 76 % for an NFM listener the live server costs ~6 %. The
     *  server times exactly this span too, per listener, with the same clock (feedClientChannels ->
     *  CLOCK_THREAD_CPUTIME_ID around feedOneClient), and for the same reason. */
    double ownCpu = 0;
    auto round_ = [&](const cf32* p, int n) {
        chan.feed(p, n, [&](const cf32* bins, int nb) {
            (void)nb;
            const double t0 = threadSelfCpu();
            const int got = chan.extract(bins, centreBin, chanBins, slice.data(), ectx, chan.blockIndex());
            if (got > 0) pipe.feed(slice.data(), got);
            ownCpu += threadSelfCpu() - t0;
        });
    };
    const int blk = 65536, total = (int)iq.size();
    for (int o = 0; o < std::min(total, (int)fs / 2); o += blk) round_(iq.data() + o, std::min(blk, total - o));
    const auto mid = threadCpu();
    const double selfMid = threadSelfCpu();
    ownCpu = 0;                                            // ★ the warm-up's work is not the measurement's
    double fed = 0;
    while (fed < seconds * fs) {
        for (int o = 0; o < total; o += blk) round_(iq.data() + o, std::min(blk, total - o));
        fed += total;
    }
    const auto after = threadCpu();
    const double selfEnd = threadSelfCpu();
    std::map<long, std::string> names;
    for (const auto& kv : after) if (!before.count(kv.first)) names[kv.first] = threadName(kv.first);
    pipe.stop();
    const double sigSecs = fed / fs;
    (void)selfMid; (void)selfEnd;
    double sum = 100.0 * ownCpu / sigSecs;                // the extract and this listener's feed, alone
    r.threads.push_back({ "extract+demod", sum });
    for (const auto& kv : after) {
        if (before.count(kv.first)) continue;
        auto m = mid.find(kv.first);
        const double pct = 100.0 * (kv.second - (m != mid.end() ? m->second : 0.0)) / sigSecs;
        r.threads.push_back({ names[kv.first], pct });
        sum += pct;
    }
#if defined(VIBE_HAVE_OPUS)
    if (std::getenv("VIBE_BENCH_DEBUG")) std::fprintf(stderr, "[%s] opus packets %ld\n", id.c_str(), la.n);
#endif
    r.pct = sum; r.hottest = "per listener";
    return r;
}

inline const char* grade(double pct) { return pct < 0 ? "none" : pct < 70 ? "green" : pct <= 85 ? "amber" : "red"; }
/** ★★ V12 beta91 a row with its own green line: the dig-deeper row (benchdec::kDeepGreenPct) — the tier rides on top of
 *  everything else a box carries, so it is "plentiful" only well inside a core. Above its line it is amber up to the usual
 *  green line and red past it. Every other row: grade(). */
inline const char* gradeFor(const std::string& id, double pct) {
    if (id == "dec_ft8deep" && pct >= 0) return pct < benchdec::kDeepGreenPct ? "green" : pct < 70 ? "amber" : "red";
    // ★★★ b101 auto interference removal: green below its own line (vibe_airm_auto.h — on there), amber above it (off by default)
    if (id == "dec_airm" && pct >= 0) return pct < airm::kGreenPct ? "green" : pct < 70 ? "amber" : "red";
    return grade(pct);
}
} // namespace benchdetail
} // namespace vibe
#include "vibe_benchmark_wide.h"   // ★ V12 the wide capture rates, measured (2026-11-03)
namespace vibe {

/** ★★ UPLINK, in kB/s — the other half of "how many listeners" (Stuart, 2026-09-19: a box in deepest Brazil may have
 *  CPU to spare and no bandwidth). ~4 MB posted to the directory's /api/speedtest, which reads and discards it; curl
 *  times it. -1 if it could not be measured. Desktop/Linux only — Android measures in Kotlin and passes it in. */
inline double measureUplinkKBps() {
#if defined(__ANDROID__)
    return -1;
#else
    FILE* p = popen("head -c 4194304 /dev/urandom | curl -s --max-time 60 -X POST --data-binary @- "
                    "-H 'Content-Type: application/octet-stream' -o /dev/null -w '%{speed_upload} %{http_code}' "
                    "https://vibeserver.vibesdr.net/api/speedtest 2>/dev/null", "r");
    if (!p) return -1;
    char b[128] = {0}; const bool got = fgets(b, sizeof b, p) != nullptr; pclose(p);
    double bps = 0; int code = 0;
    if (!got || sscanf(b, "%lf %d", &bps, &code) != 2 || code != 200 || bps <= 0) return -1;
    return bps / 1024.0;
#endif
}

/** Run the benchmark. `progress(done, of, label)` is told as each scenario starts. Returns the result as JSON:
 *  {"v":1,"at":<epoch>,"rows":[{id,label,rate,pct,grade,thread}],"recommendRate":<Hz>,"lockedUsers":{nfm,am,ssb}}. */
inline std::string runBenchmark(const std::function<void(int, int, const std::string&)>& progress = nullptr,
                                double secondsPerScenario = 4.0, double uplinkKBps = -2,
                                const std::function<std::vector<benchdetail::Result>()>& moreRows = nullptr,
                                int moreRowSteps = 2, const std::string& decoderClip = "",
                                const benchhw::Hw& hw = benchhw::Hw()) {
    const double benchT0 = benchdec::rowClock();
    /* ★★★ V12 THE RUN TAILORED TO THE RADIOS HERE (vibe_benchmark_hw.h — Stuart, 2026-11-03). `hw` empty = no radio
     *  configured = every row, as before. A row skipped is listed in `notRun` with the reason, never dropped silently,
     *  and what it would have set keeps its existing default. The decoder runners ask benchdec::rowSkipped. */
    std::vector<std::pair<std::string, std::string>> notRun;
    auto gated = [&](const std::string& id) {
        const benchhw::Gate g = benchhw::gateRow(hw, id);
        if (!g.run) notRun.push_back({ id, g.why });
        return !g.run;
    };
    benchdec::rowSkipFn() = [&hw](const std::string& id) { return !benchhw::gateRow(hw, id).run; };
    struct SkipReset { ~SkipReset() { benchdec::rowSkipFn() = nullptr; benchdec::dabCutMode() = -1; } } skipReset;
    // The decoder rows' own ids, for the "not run" list (their runners skip them silently — the list is said here).
    for (const char* id : { "dec_rtty", "dec_navtex", "dec_wefax", "dec_sstv", "dec_time", "dec_ft8", "dec_ft8band", "dec_ft8deep", "dec_airm", "dec_lora",
                            "dec_rttyauto", "dec_cw", "dec_cwskim", "dec_psk", "dec_pskskim", "dec_jtty", "dec_sitora", "dec_dsc",
                            "dec_same", "dec_selcal", "dec_mfsk", "dec_ale", "dec_hell", "dec_aprs", "dec_aprs9600", "dec_paging", "dec_ndb", "dec_ais", "dec_aisdsc",
                            "dec_ism", "dec_wmbus", "dec_lora_all", "dec_tone", "dec_nr", "dec_notch", "dec_dxscan", "dec_freedv", "dec_rade", "dec_m17", "dec_dvsig", "dab", "adsb" })
        (void)gated(id);
    for (const char* id : { "dec_vdl2", "dec_acars", "dec_hfdl" }) (void)gated(id);   // ★ V12 aviation
    for (const char* id : { "dec_rs41", "dec_dfm", "dec_m10" }) (void)gated(id);   // ★ V12 radiosondes (RS41, DFM, M10 / M20)
    (void)gated("dec_lrpt");   // ★ V12 METEOR LRPT
    (void)gated("dec_fctlm");  // ★ V12 beta90 FUNcube telemetry
    if (benchhw::gateNeed(hw, benchhw::Need::Spots).run == false) notRun.push_back({ "spot_*", benchhw::gateNeed(hw, benchhw::Need::Spots).why });
    // ★ The hosts' DAB (2 steps) and ADS-B (2) rows: not counted when they will not run, so the bar still ends at its end.
    if (moreRows) {
        if (!benchhw::gateRow(hw, "dab").run) moreRowSteps -= 5;   // ★ dab, dab_scan, dec_dab_station, dec_dab_mux, dec_dab_bank
        if (!benchhw::gateRow(hw, "adsb").run) moreRowSteps -= 2;
        moreRowSteps = std::max(0, moreRowSteps);
    }
    /* ★★★ THE QUICK RUN IS AN RTL's RUN (Stuart, 2026-11-19: "quick benchmark I would say should be based on RTL's as they
     *  are the cheapest and most abundant SDR's and most likely to be the ones running on super low end hardware"). The
     *  rates of 8 MS/s and up — the full-radio and locked-range rows, the capture verdict the USRP's rate gate reads, DAB's
     *  per-multiplex DDC and filter bank — are the WIDE benchmark's (runWideBenchmark), at the rate the owner picks. Each
     *  rate a radio here offers is listed as not run, with where it is measured. */
    const std::vector<double> wide;
    for (double hz : benchhw::wideRates(hw))
        notRun.push_back({ "wfm_" + benchhw::rateId(hz), "not run — the wide benchmark measures " + benchhw::rateWords(hz) });
    {
        double top = 0;
        for (const auto& r : hw.radios) { for (double v : r.rates) top = std::max(top, v); for (double v : r.wideCandidates) top = std::max(top, v); }
        benchdec::dabCutMode() = hw.radios.empty() ? 1 : 0;
        if (benchhw::gateRow(hw, "dab").run)
            notRun.push_back({ "dec_dab_bank", hw.radios.empty() ? "not run — no radio set up yet"
                                             : benchprof::dabBlocksAt(top) >= 2 ? "not run — the wide benchmark measures it, at the rate you pick"
                                             : "not run — no radio here is fast enough to hold two DAB blocks" });
    }
    // ★ The wide rows' steps: a full-radio row and three locked-range rows per rate.
    const int wideSteps = 4 * (int)wide.size();
    /* ★★★ V12 THE THREE LOCKED-RANGE PROFILES' RATES (vibe_bench_profiles.h profileRate — Stuart, 2026-11-18: "sample rate
     *  tested should also reflect the capability of the connected SDR"): the highest rate of an RTL's 2.4 MS/s or less
     *  (benchprof::kQuickTopHz — faster is the wide benchmark's) a radio HERE offers that can carry each profile; 2.048 MS/s with no radio configured. 0 = that profile does not apply here.
     *  Four steps: the WFM listeners, Advanced RDS, the narrow listeners, DAB's capture. */
    const double profFmRate = benchhw::gateRow(hw, "lk_wfm").run ? benchprof::profileRate(hw, benchhw::Need::Wfm) : 0.0;
    const double profNarrowRate = benchprof::profileRate(hw, benchhw::Need::None);
    const double profDabRate = benchhw::gateRow(hw, "dab").run ? benchprof::profileRate(hw, benchhw::Need::Dab) : 0.0;
    const int profileSteps = 4;
    /* ★★ THIS THREAD PLAYS vibe-dsp — it feeds every scenario (runOne) and runs the decoder rows — so it flushes
     *  denormals as the served one does (vibeAudioThread). Without it the bench would charge a quiet signal's
     *  denormals to a box whose server never pays them. See vibedsp/vibe_denormals.h. */
    vibeFlushDenormals();
    // ★ moreRows: rows a host adds that need more than vibedsp — DAB (vibe_benchmark_dab.h: runDabRows), which
    //   pulls in the DAB service and its audio decoder, and ADS-B (vibe_benchmark_adsb.h: runAdsbRows). A row graded "none" (pct -1) could not be measured.
    // -2 = measure it here (desktop/Linux); an Android host passes its own figure, or -1 for "could not".
    /* ★ The step count is fixed before anything runs so the bar never jumps backwards: the network probe, the
     *  scenarios, the four locked-range listeners, and the two DAB rows when a host supplies them. */
    {
        auto& p = benchProgress();
        p.running.store(true);
        p.step.store(0);
        // ★ 7 scenarios + keep-sharp zoom; the 4 locked-range listeners + the 7 V12 demodulators (SAM … CW) + the 4 AUTO
        //   bandwidth rows; the first 8 decoder rows and every row after them (counted by a dry run of the same list, so a
        //   new decoder cannot leave the bar short); DAB's 2 + ADS-B's 2 where the host adds them. (It said 6 decoder rows
        //   after two more had joined — the bar ran past its end.)
        // ★ V12: the standard and decoder rows count whether or not they run (a skipped one is a step done at once);
        //   the wide rows add their own.
        p.steps.store(1 + 1 + 7 + 1 + 1 /* ahf_iq_1475 */ + 4 + 7 + 4 + 8 + benchdec::moreDecoderSteps() + (moreRows ? moreRowSteps : 0) + wideSteps
                      + profileSteps);
        { std::lock_guard<std::mutex> lk(p.m); p.label = "starting"; }
    }
    /* ★★★ FIRST, WHILE THE MACHINE IS COOLEST: the all-core clock calibration the throttle snail is
     *  judged against (vibe_health.h, calibrateAllCore). Stuart, 2026-09-27: "On initial benchmark run
     *  a quick CPU stress test on all cores" — and "Only ever needs to be done on initial setup", so a
     *  machine that already holds a calibration skips it. Three seconds: enough to reach boost, not
     *  enough to heat-soak the chip into the very throttling it measures. */
    benchStep("CPU clock calibration");
    double allCoreMHz = -1;
    if (vibehealth::detail::kBoostClocks && !vibehealth::detail::calibrated()) {   // ★ x86 only — see kBoostClocks
        (void)vibehealth::detail::corePeaks();          // ★ load any stored calibration first
        if (!vibehealth::detail::calibrated()) allCoreMHz = vibehealth::detail::calibrateAllCore(3.0);
    }
    benchStep("network uplink");
    if (uplinkKBps == -2) { if (progress) progress(0, 1, "network uplink"); uplinkKBps = measureUplinkKBps(); }
    using namespace benchdetail;
    using M = RxPipeline::Mode;
    struct Sc { const char* id; const char* label; double fs; M mode; double bw; bool fm; bool rds; };
    // ★ Name the pipeline's worker threads, so the hottest one can be reported — unless the host already does.
    if (!RxPipeline::workerInit()) RxPipeline::workerInit() = [](const char* n) {
#if defined(__linux__) || defined(__ANDROID__)
        pthread_setname_np(pthread_self(), n);
#elif defined(__APPLE__)
        pthread_setname_np(n);
#else
        (void)n;
#endif
    };
    const Sc sc[] = {
        { "wfm_2400",  "WFM stereo @ 2.4 MS/s",            2400000, M::WFM,     200000, true,  false },
        { "wfm_2048",  "WFM stereo @ 2.048 MS/s",          2048000, M::WFM,     200000, true,  false },
        { "wfm_1024",  "WFM stereo @ 1.024 MS/s",          1024000, M::WFM,     200000, true,  false },
        { "rdsx_2048", "WFM + Advanced RDS @ 2.048 MS/s",  2048000, M::WFM,     200000, true,  true  },
        { "nfm_2048",  "NFM @ 2.048 MS/s",                 2048000, M::NFM,      12500, false, false },
        { "am_2048",   "AM @ 2.048 MS/s",                  2048000, M::AM,       10000, false, false },
        { "ssb_2048",  "SSB @ 2.048 MS/s",                 2048000, M::SSB_USB,   2700, false, false },
    };
    const int N = (int)(sizeof sc / sizeof sc[0]);
    std::vector<Result> res;
    std::map<double, std::vector<cf32>> fmCache, nbCache;
    /* ★★ V12 WHICH OF THEM RUN, AND AT WHAT RATE. The three WFM RATE rows run only at a rate a radio here offers (an RSP
     *  offers none of 1.024 / 2.048 / 2.4 exactly but 2.048; an HF+ none of them). The FEATURE rows — Advanced RDS, NFM,
     *  AM, SSB — measure a feature, not a rate: they run at the rate nearest 2.048 MS/s that a radio here offers (an HF+:
     *  912 kS/s), the id kept (it is what the defaults rule reads) and the label saying the real rate. */
    auto rateFor = [&](const Sc& c, std::string& label) -> double {
        if (hw.radios.empty()) return c.fs;
        const std::string id = c.id;
        if (gated(id)) return 0;
        const bool rateRow = id.rfind("wfm_", 0) == 0;
        if (rateRow) {
            if (benchhw::rateOffered(hw, c.fs, false)) return c.fs;
            notRun.push_back({ id, "not run \u2014 no radio here offers " + benchhw::rateWords(c.fs) });
            return 0;
        }
        const double fs = benchhw::nearestOffered(hw, c.fs, c.fm ? benchhw::Need::Wfm : benchhw::Need::None);
        if (fs <= 0) { notRun.push_back({ id, "not run \u2014 no radio here offers a capture rate" }); return 0; }
        if (std::fabs(fs - c.fs) > 1) {
            const std::string from = "@ " + benchhw::rateWords(c.fs), to = "@ " + benchhw::rateWords(fs);
            const auto at = label.find(from);
            if (at != std::string::npos) label.replace(at, from.size(), to);
        }
        return fs;
    };
    for (int i = 0; i < N; ++i) {
        std::string label = sc[i].label;
        const double fs = rateFor(sc[i], label);
        benchStep(label);
        if (progress) progress(i, N, label);
        if (fs <= 0) continue;
        auto& cache = sc[i].fm ? fmCache : nbCache;
        if (!cache.count(fs))
            cache[fs] = sc[i].fm ? fmStation(fs, 1.0, 200000.0) : nbSignal(fs, 1.0, 200000.0);
        const double t0 = benchdec::rowClock();
        res.push_back(runOne(sc[i].id, label, fs, sc[i].mode, sc[i].bw, cache[fs], secondsPerScenario, sc[i].rds));
        res.back().ms = (int)std::lround(1000.0 * (benchdec::rowClock() - t0));
    }
    /* ★★★ KEEP-SHARP ZOOM (Stuart, 2026-10-29: "add it into the initial setup benchmark and then enable it or disable
     *  it depending on CPU, default to on in most cases"). WFM stereo at 2.048 MS/s with a listener zoomed in to a
     *  25 kHz view — the zoom FFT runs on vibe-dsp, so this row is that thread carrying both. Setup turns keep-sharp
     *  OFF only when this grades RED (vibe_setup_page.h benchApplyDefaults, ServerModeScreen.tsx applyBench).
     *  Pi 2 live, 2026-10-29: 151 % → 186 % of one core for the whole process while zooming, audio and feed clean. */
    {
        std::string zl = "WFM + keep-sharp zoom @ 2.048 MS/s";
        const Sc zsc{ "zoom_2048", "", 2048000, M::WFM, 200000, true, false };
        const double fz = rateFor(zsc, zl);
        benchStep(zl);
        if (progress) progress(N - 1, N, zl);
        if (fz > 0) {
            if (!fmCache.count(fz)) fmCache[fz] = fmStation(fz, 1.0, 200000.0);
            const double tz = benchdec::rowClock();
            res.push_back(runOne("zoom_2048", zl, fz, M::WFM, 200000, fmCache[fz], secondsPerScenario, false, 25000.0));
            res.back().ms = (int)std::lround(1000.0 * (benchdec::rowClock() - tz));
        }
    }
    /* ★★★ b100 THE AIRSPY HF+'s OWN SAMPLE PATH at 1475 kS/s (vibe_benchmark_ahf.h). libairspyhf's consumer thread
     *  (vibe-ahf-iq) is a separate thread from everything above, and on firmware R6 the rate is chosen from this file
     *  (vibe_airspyhf_fw.h benchFromJson: the worse of this and the demod rows' projection). Only where an HF+ is set up,
     *  or none is (today's full run); not in a build without the vendored library (the iOS lib). */
    {
        const std::string al = "Airspy HF+ sample path @ 1475 kS/s";
        benchStep(al);
        if (progress) progress(N - 1, N, al);
        if (!benchahf::kHaveRow) notRun.push_back({ "ahf_iq_1475", "not run \u2014 this build has no Airspy HF+ driver" });
        else if (!gated("ahf_iq_1475")) {
            const benchahf::Figures f = benchahf::measure(std::max(1.5, std::min(3.0, secondsPerScenario / 2)));
            if (f.zeroIfPct >= 0) {
                Result r; r.id = "ahf_iq_1475"; r.label = al; r.rate = benchahf::kRate; r.pct = f.zeroIfPct;
                r.hottest = "vibe-ahf-iq"; r.ms = f.ms;
                r.threads.push_back({ "vibe-ahf-iq (Zero-IF: IQ balancer + rotator)", f.zeroIfPct });
                if (f.lowIfPct >= 0) r.threads.push_back({ "vibe-ahf-iq (Low-IF: rotator only)", f.lowIfPct });
                res.push_back(r);
            }
        }
    }
    fmCache.clear(); nbCache.clear();   // ★ up to ~50 MB of test signal at the higher rates: not held through the rest
    /* ★★★ LOCKED RANGE — THE LISTENER'S WHOLE CHAIN, NOT JUST ITS DEMODULATOR (2026-09-19).
     *  This timed a bare RxPipeline at channel rate, and on a Pi 2 read 3.4 % for an NFM listener the live
     *  server cost ~7 %. The missing half is the CHANNEL EXTRACT: the listener's own inverse transform, cut
     *  from the shared forward FFT (feedOneClient -> Channelizer::extract). Its cost barely changes with the
     *  channel's width, so it is most of a narrow listener and a rounding error for WFM — which is exactly
     *  why WFM already agreed with the live figure and NFM did not.
     *  ★★ MEASURED, NOT SCALED. A fudge factor fitted on one box would be wrong on the next; running the same
     *     two pieces the server runs is right everywhere. Live on the Pi 2, 6 NFM listeners: 4.0 % extract +
     *     2.2 % demod + 0.8 % sending each.
     *  ★ The shared forward FFT is NOT counted here — it is paid once, by vibe-dsp, however many listeners
     *    there are, and it is already in the rows above. What this row is, is the part that SCALES. */
    struct Lk { const char* id; const char* label; M mode; double bw; bool fm; };
    const Lk lk[] = {
        { "lk_wfm", "Locked range, per WFM listener", M::WFM,     200000, true  },
        { "lk_nfm", "Locked range, per NFM listener", M::NFM,      12500, false },
        { "lk_am",  "Locked range, per AM listener",  M::AM,       10000, false },
        { "lk_ssb", "Locked range, per SSB listener", M::SSB_USB,   2700, false },
    };
    std::map<std::string, double> perListener;
    {
        // The server's own geometry: fftSizeForRate (rate/75, at least 4096) and chanBinsFor (2.5x the
        // bandwidth, at least 24 kHz, a power of two dividing the FFT).
        const double fs = 2048000.0;
        int fftSize = 4096; while (fftSize < (int)(fs / 75.0) && fftSize < 32768) fftSize *= 2;
        const auto wide = fmStation(fs, 1.0, 200000.0);
        for (const auto& l : lk) {
            benchStep(l.label);
            if (progress) progress(N, N, l.label);
            if (gated(l.id)) continue;   // ★ V12: a WFM listener only where a radio here reaches broadcast FM
            int chanBins = 64;
            const double need = std::max(l.bw * 2.5, 24000.0);
            while (chanBins < fftSize && fs * chanBins / fftSize < need) chanBins <<= 1;
            const double chanRate = fs * chanBins / fftSize;
            const double tl = benchdec::rowClock();
            res.push_back(runListener(l.id, l.label, fs, fftSize, chanBins, chanRate, l.mode, l.bw,
                                      wide, secondsPerScenario));
            res.back().ms = (int)std::lround(1000.0 * (benchdec::rowClock() - tl));
            perListener[l.id] = res.back().pct;
        }
        /* ★★★ THE V12 DEMODULATORS, EACH ITS OWN ROW (2026-10-31, Stuart: "all these decoders need their own lines in the
         *  initial setup benchmark too"; docs/v12/AM-SYNC.md §12). The same per-listener chain as the four above, with the
         *  server's own widths (local_sdr_shim.cpp paramsFor) and AUTO bandwidth as a new listener gets it (ON). On an AM
         *  signal with a carrier — a synchronous detector fed the FM station above would hunt for a carrier that is not
         *  there and measure a loop that never locks — with a neighbour 5 kHz up for AUTO to act on; CW gets a carrier
         *  700 Hz above its dial (the beat note). Each mode is one the owner can switch off on the setup page: a row
         *  below green starts it off on a fresh setup (benchApplyDefaults / applyBench), offered, never hidden. */
        auto amSig = [&](double off) {
            const int n = (int)fs;
            std::vector<cf32> v(n);
            double ph = 0, pn = 0;
            for (int i = 0; i < n; ++i) {
                const double t = i / fs;
                const double m = 0.4 * std::sin(2 * M_PI * 700.0 * t) + 0.25 * std::sin(2 * M_PI * 1700.0 * t + 1.0)
                               + 0.05 * std::sin(2 * M_PI * 25.0 * t);   // ★ programme, and a pilot-like 25 Hz for AM-ST
                ph += 2 * M_PI * off / fs;          if (ph > 2 * M_PI) ph -= 2 * M_PI;
                pn += 2 * M_PI * (off + 5000.0) / fs; if (pn > 2 * M_PI) pn -= 2 * M_PI;
                v[i] = cf32((float)(0.3 * (1 + m) * std::cos(ph) + 0.08 * std::cos(pn)),
                            (float)(0.3 * (1 + m) * std::sin(ph) + 0.08 * std::sin(pn)));
            }
            return v;
        };
        const double chanOff = fs / 4;   // ★ the extract's channel: centreBin = fftSize / 4 (runListener)
        const auto amIq = amSig(chanOff), cwIq = amSig(chanOff + 700.0);
        auto listener = [&](const char* id, const char* label, M mode, double bw, const std::vector<cf32>& iq,
                            const std::function<void(RxPipeline&)>& setup) {
            benchStep(label);
            if (progress) progress(N, N, label);
            int chanBins = 64;
            const double need = std::max(bw * 2.5, 24000.0);
            while (chanBins < fftSize && fs * chanBins / fftSize < need) chanBins <<= 1;
            return runListener(id, label, fs, fftSize, chanBins, fs * chanBins / fftSize, mode, bw, iq, secondsPerScenario, setup);
        };
        struct Dm { const char* id; const char* label; M mode; double bw; };
        const Dm dm[] = {
            { "lk_sam",   "Locked range, per SAM listener",      M::SAM,       10000 },
            { "lk_sau",   "Locked range, per SAM-U listener",    M::SAM_U,     10000 },
            { "lk_sal",   "Locked range, per SAM-L listener",    M::SAM_L,     10000 },
            { "lk_ecssu", "Locked range, per ECSS-U listener",   M::ECSS_U,     4500 },
            { "lk_ecssl", "Locked range, per ECSS-L listener",   M::ECSS_L,     4500 },
            { "lk_amst",  "Locked range, per AM stereo listener", M::AM_STEREO, 10000 },
            { "lk_cw",    "Locked range, per CW listener",       M::CW,         1200 },
        };
        for (const auto& d : dm) {
            res.push_back(listener(d.id, d.label, d.mode, d.bw, d.mode == M::CW ? cwIq : amIq, nullptr));
            perListener[d.id] = res.back().pct;
        }
        /* ★★ AUTO BANDWIDTH'S OWN COST, per listener, in each mode that has it (AM-SYNC.md §11: WFM, the AM family, USB /
         *  LSB, CW). The listener rows above run it as served (OFF since 2026-10-31); each row here is the SAME chain with AUTO on minus
         *  AUTO off — what the switch adds. WFM's AUTO is decided by the shim and applied as a narrower IF
         *  (setAutoBandwidth): its row is that IF narrowed to 110 kHz against wide open. No owner switch exists (AUTO is
         *  the listener's), so these rows set nothing — they say what it costs. A difference of two measurements: a
         *  figure under the noise reads 0. */
        auto autoRow = [&](const char* id, const char* label, M mode, double bw, const std::vector<cf32>& iq) {
            if (gated(id)) { benchStep(label); return; }
            const bool wfm = mode == M::WFM;
            Result on = listener(id, label, mode, bw, iq, [wfm](RxPipeline& p) {
                if (wfm) p.setAutoBandwidth(110000.0); else p.setAmAutoBandwidth(true); });
            const Result off = runListener(id, label, fs, fftSize, on.rate > 0 ? (int)std::lround(on.rate * fftSize / fs) : 64,
                                           on.rate, mode, bw, iq, secondsPerScenario, [wfm](RxPipeline& p) {
                if (wfm) p.setAutoBandwidth(0.0); else p.setAmAutoBandwidth(false); });
            on.pct = std::max(0.0, on.pct - off.pct);
            on.threads.clear(); on.threads.push_back({ "AUTO on − off", on.pct });
            on.hottest = "per listener";
            res.push_back(on);
        };
        autoRow("auto_am",  "AUTO bandwidth, added per AM listener",  M::AM,      10000, amIq);
        autoRow("auto_ssb", "AUTO bandwidth, added per SSB listener", M::SSB_USB,  2700, amIq);
        autoRow("auto_cw",  "AUTO bandwidth, added per CW listener",  M::CW,       1200, cwIq);
        autoRow("auto_wfm", "AUTO bandwidth, added per WFM listener", M::WFM,    200000, wide);
    }
    /* ★★★ V12 THE LOCKED-RANGE PROFILES — WFM + Advanced RDS and the heaviest narrow mode, each on the server's whole
     *  locked-range path at the rate the radios here offer (benchwide::measureFmNarrow). The narrow mode is the one the
     *  lk_ rows above found heaviest; Advanced RDS's own cost comes from the rdsx row and the WFM row at its rate when
     *  both ran, else it is measured. DAB's figure is put together once its rows have run (below). */
    benchwide::ThreeProfiles profiles;
    std::vector<benchprof::CaptureCost> profileCaps;
    const long coresNow = std::max(1L, sysconf(_SC_NPROCESSORS_ONLN));
    {
        std::vector<std::string> modes;
        { std::string heavy; double hp = -1;
          for (const char* m : { "nfm", "am", "ssb" }) { auto it = perListener.find(std::string("lk_") + m);
              if (it != perListener.end() && it->second > hp) { hp = it->second; heavy = m; } }
          if (!heavy.empty()) modes.push_back(heavy); else modes = { "nfm", "am", "ssb" }; }
        if (modes.size() > 1) modes.resize(1);   // ★ one step, as counted: NFM when the lk_ rows did not run
        double rdsInc = -1;
        { const Result* rx = nullptr; for (const auto& r : res) if (r.id == "rdsx_2048") rx = &r;
          if (rx) for (const auto& r : res) if (r.id.rfind("wfm_", 0) == 0 && std::fabs(r.rate - rx->rate) < 1)
              rdsInc = std::max(0.0, benchwide::threadSum(*rx) - benchwide::threadSum(r)); }
        auto stepFn = [&](const std::string& l) { benchStep(l); if (progress) progress(N, N, l); };
        benchwide::measureFmNarrow(profiles, profFmRate, profNarrowRate, modes, rdsInc, (int)coresNow,
                                   std::max(1.5, std::min(3.0, secondsPerScenario / 2)), profileCaps, stepFn);
        if (!(profNarrowRate > 0)) benchStep("");
    }
    /* ★★★ THE DECODERS, EACH ON THIS BOX (B6) — see vibe_benchmark_decoders.h. Their rows join the
     *  table like any other; the recommendation below is what becomes the owner's decoder limit. */
    /* ★★★ …AND EVERY DECODER AFTER THE FIRST EIGHT (2026-10-31) — vibe_benchmark_more.h. The clip rows (the skimmers,
     *  NDB, ISM) read decoders-bench.vbu8 when the host has it, and "not measured" when it has not. */
    double heaviestDec = 0; std::string heaviestId;
    double rttySkimPct = -1;           // ★ V12 the RTTY skimmer's row — its search workers' default (below)
    std::string defaultOff, flagged;   // ★ JSON arrays' bodies — the defaults rule's answer (benchdec::ruleFor)
    {
        auto stepFn = [&](const std::string& l) { benchStep(l); if (progress) progress(N, N, l); };
        auto rows = benchdec::runDecoderRows(secondsPerScenario, stepFn);
        for (auto& m : benchdec::runMoreDecoderRows(benchdec::loadDecoderClips(decoderClip), stepFn)) rows.push_back(std::move(m));
        std::set<std::string> offSw;
        for (const auto& d : rows) {
            Result r; r.id = d.id; r.label = d.label; r.rate = 48000; r.pct = d.pct; r.hottest = d.hottest.empty() ? "decoder" : d.hottest;
            r.decoded = d.decoded; r.ms = d.ms; r.threads = d.threads;
            res.push_back(r);
            const benchdec::RowRule rule = benchdec::ruleFor(d.id);
            const std::string g = gradeFor(d.id, d.pct);
            /* ★★ THE DECODER LIMIT'S YARDSTICK: the heaviest decoder SLOT that measured green — what a full house of
             *  decoders can actually be made of on this box. Band spots, LoRa and the whole-radio modes are not slots;
             *  a slot that is not green is off by default (its switch) or, alone, more than the green budget already. */
            if (rule.slot && g == "green" && d.pct > heaviestDec) { heaviestDec = d.pct; heaviestId = d.id; }
            if (d.id == "dec_rttyskim") rttySkimPct = d.pct;
            if (g == "green" || g == "none") continue;
            char b[160];
            if (rule.primary && rule.sw[0] && !offSw.count(rule.sw)) {
                offSw.insert(rule.sw);
                std::snprintf(b, sizeof b, "%s{\"switch\":\"%s\",\"row\":\"%s\",\"pct\":%.1f}", defaultOff.empty() ? "" : ",",
                              rule.sw, d.id.c_str(), d.pct);
                defaultOff += b;
            } else {
                std::snprintf(b, sizeof b, "%s{\"row\":\"%s\",\"pct\":%.1f}", flagged.empty() ? "" : ",", d.id.c_str(), d.pct);
                flagged += b;
            }
        }
    }
    if (moreRows) { if (progress) progress(N, N, "DAB+"); for (auto& r : moreRows()) res.push_back(r); }
    /* ★★★ V12 THE WIDE CAPTURE RATES (vibe_benchmark_wide.h) — only where a radio here offers, or could be offered, 8 MS/s
     *  or more. Last, after everything a smaller box measures, so a machine without such a radio runs exactly what it
     *  did. The verdicts are the USRP's rate gate (vibe_usrp_caps.h ratesFor). */
    std::vector<benchwide::WideVerdict> wideV;
    if (!wide.empty()) {
        auto stepFn = [&](const std::string& l) { benchStep(l); if (progress) progress(N, N, l); };
        const size_t before = notRun.size();
        wideV = benchwide::runWideRows(wide, secondsPerScenario, res, notRun, stepFn);
        // ★ A rate not run is a step not taken — move the bar on so it still ends at its end.
        for (size_t k = before; k < notRun.size(); ++k) benchStep("");
    }
    /* ★★ V12 THE DAB PROFILE, now its rows have run: this run's own station, multiplex and filter-bank figures, at the
     *  DAB radio's profile rate — the blocks that rate holds, every one decoding, a station per listener. */
    {
        benchprof::DabInputs d;
        for (const auto& r : res) {
            if (r.id == "dec_dab_station") d.perStation = r.pct;
            if (r.id == "dab" && r.pct >= 0) d.muxHottest = r.pct;
            if (r.id == "dec_dab_mux") for (const auto& t : r.threads) {
                if (t.first == "OFDM/FIC front end") d.muxFront = t.second;
                if (t.first == "DDC @ 8 MS/s") d.ddc8 = t.second; }
            if (r.id == "dec_dab_bank") for (const auto& t : r.threads) {
                if (t.first.rfind("fwd@", 0) == 0) { d.bank.rates.push_back(std::atof(t.first.c_str() + 4) * 1e6); d.bank.fwd.push_back(t.second); }
                if (t.first.rfind("slice@", 0) == 0) d.bank.slice.push_back(t.second); }
        }
        d.stationKB = (double)vibedab::own::benchMemKB().load();
        const bool blocksWide = profDabRate > 0 && benchprof::dabBlocksAt(profDabRate) >= 2;
        benchStep(blocksWide ? "Locked range: the capture for DAB @ " + benchhw::rateWords(profDabRate) : std::string());
        if (profDabRate > 0) {
            if (d.ok()) benchwide::dabProfile(profiles, profDabRate, d, std::max(1.5, std::min(3.0, secondsPerScenario / 2)), profileCaps);
            if (!profiles.dab) profiles.dabWhy = moreRows ? "the DAB rows could not be measured on this run" : "this build does not measure DAB";
        }
    }
    if (progress) progress(N, N, "done");
    { auto& p = benchProgress(); p.step.store(p.steps.load()); { std::lock_guard<std::mutex> lk(p.m); p.label = "done"; } }
    // ★ The recommended rate: the highest WFM rate that grades green, never below 1.024 MS/s.
    double rec = 1024000;
    bool anyWfmRate = hw.radios.empty();
    // ★ The standard rows only (2.4 MS/s and below): the wide rows' verdict is the "capture" block below, per radio path.
    for (const auto& r : res) if (r.id.rfind("wfm_", 0) == 0 && r.rate <= 2400000) anyWfmRate = true;
    for (const auto& r : res)
        if (r.id.rfind("wfm_", 0) == 0 && r.rate <= 2400000 && r.pct < 70 && r.rate > rec) rec = r.rate;
    // ★★ V12: no WFM rate row ran (no radio here offers one of those rates): no recommendation, rather than 1.024 MS/s
    //    for a radio that cannot do it. The setup page reads 0 as "none".
    if (!anyWfmRate) rec = 0;
    /* ★★★ b101 THE SHARED DIAL'S PER-LISTENER SERVER DSP — see runNbTwin / runServerFx. */
    double twinSsb = -1, twinWfm = -1, fxPer = -1;
    {
        const double fs = 2048000.0;
        const std::string ls = "NB twin on a shared dial (SSB) @ 2.048 MS/s", lw = "NB twin on a shared dial (WFM) @ 2.048 MS/s";
        const std::string lf = "Shared dial, the older apps' master NR + notch stream";
        benchStep(ls); if (progress) progress(N, N, ls);
        { const auto nb = nbSignal(fs, 1.0, 200000.0); res.push_back(runNbTwin("sh_nbtwin_ssb", ls, fs, M::SSB_USB, 2700, nb, secondsPerScenario)); twinSsb = res.back().pct; }
        benchStep(lw); if (progress) progress(N, N, lw);
        if (!gated("wfm_2048")) { const auto fm = fmStation(fs, 1.0, 200000.0); res.push_back(runNbTwin("sh_nbtwin_wfm", lw, fs, M::WFM, 200000, fm, secondsPerScenario)); twinWfm = res.back().pct; }
        benchStep(lf); if (progress) progress(N, N, lf);
        res.push_back(runServerFx(secondsPerScenario)); fxPer = res.back().pct;
    }
    // ★ Locked range: every listener is a demodulator of their own, so the ceiling is how many fit in one core's
    //   green budget. An ESTIMATE from the single-listener figure, labelled as one.
    // ★ Spare cores = all but the one the shared front (vibe-dsp) holds; each gets the green budget (70 %).
    const long cores = std::max(1L, sysconf(_SC_NPROCESSORS_ONLN));
    const double budget = 70.0 * std::max(1L, cores - 1);
    auto usersFor = [&](const char* id) {
        auto it = perListener.find(id);
        // ★ Capped at 20: past that the uplink decides, not the CPU (a fast machine "fits" thousands).
        return (it == perListener.end() || it->second <= 0) ? 0 : std::min(20, std::max(0, (int)std::floor(budget / it->second)));
    };
    std::string j = "{\"v\":1,\"at\":" + std::to_string((long long)time(nullptr)) + ",\"rows\":[";
    for (size_t i = 0; i < res.size(); ++i) {
        char b[320];
        snprintf(b, sizeof b, "%s{\"id\":\"%s\",\"label\":\"%s\",\"rate\":%.0f,\"pct\":%.1f,\"grade\":\"%s\",\"thread\":\"%s\",",
                 i ? "," : "", res[i].id.c_str(), res[i].label.c_str(), res[i].rate, res[i].pct, gradeFor(res[i].id, res[i].pct),
                 res[i].hottest.c_str());
        j += b;
        if (res[i].decoded >= 0) j += "\"decoded\":" + std::to_string(res[i].decoded) + ",";
        if (res[i].ms >= 0) j += "\"ms\":" + std::to_string(res[i].ms) + ",";
        if (res[i].dropped >= 0) j += "\"dropped\":" + std::to_string(res[i].dropped) + ",";
        j += "\"threads\":{";
        for (size_t t = 0; t < res[i].threads.size(); ++t) {
            snprintf(b, sizeof b, "%s\"%s\":%.1f", t ? "," : "", res[i].threads[t].first.c_str(), res[i].threads[t].second);
            j += b;
        }
        j += "}}";
    }
    j += "],\"recommendRate\":" + std::to_string((long long)rec);
    /* ★★★ V12 WHAT DID NOT RUN, AND WHY ("not run — no radio here reaches Band III (174–240 MHz)") — every row the
     *  radios here cannot use, so the table can say so rather than look short. */
    {
        j += ",\"notRun\":[";
        for (size_t k = 0; k < notRun.size(); ++k) {
            std::string why;
            for (char c : notRun[k].second) { if (c == '"' || c == '\\') why += '\\'; why += c; }
            j += std::string(k ? "," : "") + "{\"id\":\"" + notRun[k].first + "\",\"why\":\"" + why + "\"}";
        }
        j += "]";
        if (!hw.radios.empty()) {
            j += ",\"radios\":[";
            for (size_t k = 0; k < hw.radios.size(); ++k) j += std::string(k ? "," : "") + "\"" + hw.radios[k].driver + "\"";
            j += "]";
        }
    }
    /* ★★★ V12 THE CAPTURE VERDICT — the rate gate's input (vibe_usrp_caps.h ratesFor), per wide rate: the locked-range
     *  path (fixed cost = the hotter of intake and front end with one listener; per listener; the hottest thread; how
     *  many of 1 / 5 / 10 listeners fitted) and the full-radio path. `lockedMaxHz` / `fullMaxHz`: the highest rate each
     *  kept up at with headroom (hottest thread <= 70 % of a core, nothing dropped). */
    if (!wideV.empty()) j += "," + benchwide::captureJson(wideV);
    j += ",\"cores\":" + std::to_string(cores);
    // ★ The all-core clock this run calibrated the throttle snail to (MHz), or absent when it was
    //   already calibrated at setup or the machine has no cpufreq to read.
    if (allCoreMHz > 0) j += ",\"allCoreMHz\":" + std::to_string((int)std::lround(allCoreMHz));
    // ★ Listeners the LINK carries at 100 kB/s each — Stuart's worst case, above the ~80-90 kB/s DAB+ peaks
    //   (a jitter buffer catching up). The smaller of this and the CPU figures is the honest ceiling.
    if (uplinkKBps > 0) {
        char nb[96]; snprintf(nb, sizeof nb, ",\"network\":{\"uplinkKBps\":%.0f,\"users\":%d}", uplinkKBps, (int)std::floor(uplinkKBps / 100.0));
        j += nb;
    } else j += ",\"network\":null";
    benchProgress().running.store(false);
    /* ★★★ V12 THE THREE LOCKED-RANGE PROFILES (Stuart, 2026-11-17: "the initial benchmark should run for the heaviest
     *  decoders in both modes, so WFM Advanced RDS Locked Range for the FM Broadcast band, and then DAB, and also a much
     *  easier SSB/AM/NFM one too"). Measured (2026-11-18) on the whole locked-range path at the rate the radios here offer,
     *  NOT capped at 20, the smaller of what the cores and the RAM hold and saying which (vibe_bench_profiles.h): `fm`
     *  (WFM + Advanced RDS), `narrow` (the heaviest of NFM / AM / SSB, its `mode`) and `dab` (a station per listener, every
     *  one of its `blocks` decoding) — each only where it was measured. The old keys stay for older readers (capped at 20
     *  as they always were). `ram`: what was available when it ran, and the floor it leaves alone. */
    const double availKB = benchprof::availRamKB();
    {
        const std::string three = benchwide::threeProfilesJson(profiles, (int)cores, availKB);
        j += ",\"lockedUsers\":{\"wfm\":" + std::to_string(usersFor("lk_wfm")) + ",\"nfm\":" + std::to_string(usersFor("lk_nfm"))
           + ",\"am\":" + std::to_string(usersFor("lk_am")) + ",\"ssb\":" + std::to_string(usersFor("lk_ssb"))
           + (three.empty() ? "" : "," + three) + "}";
        /* ★★★ b101 THE SHARED DIAL'S EXTRAS. Its listeners share one demodulation; the listener cap is decided as it always
         *  was. What the dial's own thread must also carry are two OPTIONAL fixed extras: ONE NB twin (WFM's where a WFM
         *  row ran) and the older apps' ONE master NR stream. `extrasFit`: the heaviest shared row plus both inside the
         *  green budget (70 % of a core). Where they do not, it is the EXTRAS that yield — the setup page starts the owner's
         *  "sharedExtras" switch OFF there (offered, never hidden: the owner may switch it on) — never the listener cap. */
        {
            double base = 0;
            for (const auto& rr : res) if (rr.id == "wfm_2048" || rr.id == "nfm_2048" || rr.id == "am_2048" || rr.id == "ssb_2048") base = std::max(base, rr.pct);
            const double twin = twinWfm >= 0 ? std::max(twinWfm, twinSsb) : std::max(0.0, twinSsb);
            const bool fit = base + twin + std::max(0.0, fxPer) <= 70.0;
            char sb[200];
            std::snprintf(sb, sizeof sb, ",\"shared\":{\"basePct\":%.1f,\"nbTwinSsbPct\":%.2f,\"nbTwinWfmPct\":%.2f,\"masterNrPct\":%.2f,\"extrasFit\":%s}",
                          base, twinSsb, twinWfm, fxPer, fit ? "true" : "false");
            j += sb;
        }
        char rb[96]; std::snprintf(rb, sizeof rb, ",\"ram\":{\"availKB\":%.0f,\"reserveKB\":%.0f}", availKB, benchprof::kRamReserveKB);
        j += rb;
    }
    /* ★★★ HOW MANY DECODERS AT ONCE, WITH A FULL HOUSE LISTENING (Stuart: "with this current load
     *     another 4 users could have decoders but not all 10 at once"). The house is ten narrow-band
     *     listeners — the per-VFO case, where every listener costs their own chain — or as many as
     *     the box fits if that is fewer. `recommend` is what the setup page and the app write into
     *     the config as the owner's default decoder limit. */
    {
        const int house = std::min(10, usersFor("lk_nfm"));
        auto pl = perListener.find("lk_nfm");
        const double per = pl == perListener.end() ? 0.0 : pl->second;
        const int rec = benchdec::recommendDecoders(cores, per, house, heaviestDec);
        char db[256];
        snprintf(db, sizeof db, ",\"decoders\":{\"recommend\":%d,\"forUsers\":%d,\"perListenerPct\":%.1f,"
                 "\"heaviest\":\"%s\",\"heaviestPct\":%.1f", rec, house, per, heaviestId.c_str(), heaviestDec);
        j += db;
        /* ★★★ THE DEFAULTS RULE'S ANSWER (benchdec::ruleFor — ONE RULE, here; vibe_setup_page.h benchApplyDefaults and
         *  ServerModeScreen.tsx applyBench only APPLY it, on a fresh setup): `defaultOff` — the owner's switches that
         *  start OFF, each with the row that measured below green (offered, never hidden); `flagged` — rows below green
         *  whose switch stays on because it also carries a green decoder (a skimmer, RTTY AUTO, a digital-spots mode). */
        j += ",\"defaultOff\":[" + defaultOff + "],\"flagged\":[" + flagged + "]";
        /* ★★ V12 THE RTTY SKIMMER'S SEARCH WORKERS (docs/v12/RTTY-SKIMMER.md §3: "slower devices one at a time, more
         *  powerful devices more workers"): from what its row cost here and the cores there are — a Pi 2 / R36S / old
         *  phone 1, a Pi 4-5 / phone 2, a PC or Mac 4. The setup page and the app write it as the owner's default on a
         *  fresh setup (benchApplyDefaults / applyBench); the owner can change it. Unmeasured = the hardware's class. */
        {
            int w = vibe::rttySkimDefaultWorkers();
            if (rttySkimPct >= 0) w = (rttySkimPct <= 1.5 && cores >= 6) ? 4 : (rttySkimPct <= 6.0 && cores >= 4) ? 2 : 1;
            j += ",\"rttySkimWorkers\":" + std::to_string(w) + "}";
        }
    }
    /* ★★ V12 DAB OWN STATION (docs/v12/DAB-OWN-STATION.md, vibe_dab_own.h nFromBench): N = how many stations this box
     *  decodes at once — the rule turns each listener's own station on when N >= the user limit. Absent when the DAB rows did
     *  not run (no Band III radio, no clip): the shim then reads 0, "not measured". */
    {
        double perSt = -1, dabTot = 0; bool haveDab = false;
        for (const auto& r : res) {
            if (r.id == "dec_dab_station") perSt = r.pct;
            if (r.id == "dab" && r.pct >= 0) { haveDab = true; for (const auto& t : r.threads) if (t.first != "vibe-dsp") dabTot += t.second; }
        }
        if (haveDab && perSt > 0) {
            // ★★ V12 Phase 2: one multiplex's front end and one block's DDC at 8 MS/s (dec_dab_mux) — the DAB listener
            //    capacity of a locked range is computed from these by the shim and the setup page (vibe_dab_wide.h).
            double muxFront = -1, ddc8 = -1;
            for (const auto& r : res) if (r.id == "dec_dab_mux") for (const auto& t : r.threads) {
                if (t.first == "OFDM/FIC front end") muxFront = t.second;
                if (t.first == "DDC @ 8 MS/s") ddc8 = t.second; }
            char b[320];
            std::snprintf(b, sizeof b, ",\"dabStations\":{\"n\":%d,\"perStationPct\":%.2f,\"frontPct\":%.1f,\"memKB\":%ld,"
                          "\"muxFrontPct\":%.2f,\"ddc8Pct\":%.2f,\"cores\":%d",
                          vibedab::own::nFromBench(perSt, dabTot, (int)cores), perSt, dabTot, vibedab::own::benchMemKB().load(),
                          muxFront, ddc8, (int)cores);
            j += b;
            // ★★ V12 §11.1: the filter bank's measured costs by rate — "bank":{"rates":[…],"fwd":[…],"slice":[…]}
            std::string br, bf, bs;
            for (const auto& r : res) if (r.id == "dec_dab_bank")
                for (const auto& t : r.threads) {
                    const bool isF = t.first.rfind("fwd@", 0) == 0, isS = t.first.rfind("slice@", 0) == 0;
                    if (!isF && !isS) continue;
                    char v[48]; std::snprintf(v, sizeof v, "%s%.3f", (isF ? bf : bs).empty() ? "" : ",", t.second);
                    (isF ? bf : bs) += v;
                    if (isF) { std::snprintf(v, sizeof v, "%s%d", br.empty() ? "" : ",", std::atoi(t.first.c_str() + 4) * 1000000); br += v; }
                }
            if (!br.empty()) j += ",\"bank\":{\"rates\":[" + br + "],\"fwd\":[" + bf + "],\"slice\":[" + bs + "]}";
            j += "}";
        }
    }
    // ★ How long the whole measurement took, seconds — shown to the owner beside the table (Stuart: a two-minute blank is
    //   a hang to a human; a number that says what it cost is not).
    {
        char tb[48]; snprintf(tb, sizeof tb, ",\"benchSec\":%.1f", benchdec::rowClock() - benchT0);
        j += tb;
    }
    j += "}";
    return j;
}

/** The WIDE BENCHMARK's CPU steps (runWideBenchmark): WFM listeners, Advanced RDS, NFM, AM, SSB, DAB. The host adds its own
 *  (the USB bus test) on top, and wideCaptureRates' rows (wideBenchSteps). */
constexpr int kWideCpuSteps = 6;

/** ★★★ The capture rows the wide benchmark runs for `radio` up to `hz` (Stuart, 2026-11-19 — the quick run is an RTL's):
 *  every rate of 8 MS/s and up the radio offers, or could be offered, no faster than the one picked. */
inline std::vector<double> wideCaptureRates(const benchhw::Radio& radio, double hz) {
    benchhw::Hw one; one.radios.push_back(radio);
    std::vector<double> o;
    for (double v : benchhw::wideRates(one)) if (v <= hz + 1) o.push_back(v);
    if (hz >= 8e6 - 1 && (o.empty() || std::fabs(o.back() - hz) > 1)) o.push_back(hz);
    return o;
}
/** Every step of one wide run but the host's USB test: the CPU half, a full-radio + three locked-range rows per capture
 *  rate, and DAB's cutting (the DDC and the filter bank) where the radio reaches Band III. */
inline int wideBenchSteps(const benchhw::Radio& radio, double hz) {
    return kWideCpuSteps + 4 * (int)wideCaptureRates(radio, hz).size() + 1;
}
/** ★★ DAB's cutting at the wide rate — vibe_benchmark_dab.h registers it (wideDabCut); unset in a build without DAB, which
 *  then uses the saved quick figures as before. */
inline std::function<void(double, double, benchprof::DabInputs&)>& wideDabCutFn() {
    static std::function<void(double, double, benchprof::DabInputs&)> f; return f;
}

/** ★★★ V12 THE WIDE BENCHMARK, ITS CPU HALF (Stuart, 2026-11-18: "when we detect a wide sample rate capable SDR … we offer
 *  a high sample rate benchmark too … that then lists the sample rates of the radio which you can then choose"). The
 *  three locked-range profiles AT `hz` on the real locked-range path — the capture's fixed cost at that rate, then WFM +
 *  Advanced RDS (where `radio` reaches 88–108 MHz), the heaviest of NFM / AM / SSB, and DAB (where it reaches Band III:
 *  the whole blocks that rate holds, its per-station figures from the SAVED QUICK RESULT `savedQuick` — said plainly when
 *  there is none, or it is from a version without them). Returns the entry for benchmark.json's "wide" object, without
 *  its "usb" verdict — the host takes the radio to `hz` for that (main.cpp). The radio must already be off the air. */
inline std::string runWideBenchmark(double hz, const benchhw::Radio& radio, const std::string& radioLabel,
                                    const std::string& savedQuick, double secondsPerScenario,
                                    const std::function<void(const std::string&)>& step) {
    using namespace benchdetail;
    const double t0 = benchdec::rowClock();
    vibeFlushDenormals();
    if (!RxPipeline::workerInit()) RxPipeline::workerInit() = [](const char* n) { benchwide::nameThread(n); };
    const int cores = (int)std::max(1L, sysconf(_SC_NPROCESSORS_ONLN));
    const double meas = std::max(1.5, std::min(3.0, secondsPerScenario / 2));
    benchhw::Hw one; { benchhw::Radio r = radio; r.rates = { hz }; one.radios.push_back(r); }
    const bool fm = benchhw::gateNeed(one, benchhw::Need::Wfm).run, dab = benchhw::gateNeed(one, benchhw::Need::Dab).run;
    /* ★★★ THE CAPTURE ROWS, moved here from the quick run (Stuart, 2026-11-19): the full radio and the locked range at each
     *  wide rate up to this one — their verdict is the USRP's rate gate (gateFromBenchJson reads this entry's "capture"). */
    std::vector<benchwide::WideVerdict> wideV;
    {
        std::vector<Result> rows; std::vector<std::pair<std::string, std::string>> notRun;
        const auto rates = wideCaptureRates(radio, hz);
        const size_t before = notRun.size();
        wideV = benchwide::runWideRows(rates, secondsPerScenario, rows, notRun, step);
        for (size_t k = before; k < notRun.size(); ++k) if (step) step("");
    }
    benchwide::ThreeProfiles P;
    std::vector<benchprof::CaptureCost> caps;
    benchwide::measureFmNarrow(P, fm ? hz : 0.0, hz, { "nfm", "am", "ssb" }, -1, cores, meas, caps, step);
    if (step) step(dab ? "DAB+: cutting multiplexes out of " + benchhw::rateWords(hz) : std::string());
    benchprof::DabInputs d = benchprof::dabInputsFromJson(savedQuick);
    // ★★★ DAB's DDC and filter bank at THIS rate (the quick run no longer measures them) — the saved figures stay as before
    //     where this build has no DAB.
    if (dab && wideDabCutFn()) wideDabCutFn()(hz, secondsPerScenario, d);
    if (step) step(dab ? "Locked range: DAB @ " + benchhw::rateWords(hz) : std::string());
    if (dab) {
        if (d.ok()) benchwide::dabProfile(P, hz, d, meas, caps);
        if (!P.dab) P.dabWhy = d.ok() ? "DAB could not be worked out at this rate"
                             : benchprof::jsonTop(savedQuick, "dabStations").empty()
                                 ? "run the quick benchmark first: DAB's per-station figures come from it"
                                 : "the quick benchmark was run by an older version: run it again for DAB's figures";
    }
    const benchprof::CaptureCost cap = benchwide::captureAt(hz, meas, caps);
    const double availKB = benchprof::availRamKB();
    char b[640];
    std::snprintf(b, sizeof b, "{\"v\":1,\"at\":%lld,\"rate\":%.0f,\"driver\":\"%s\",\"label\":\"%s\",\"cores\":%d,"
                  "\"ram\":{\"availKB\":%.0f,\"reserveKB\":%.0f},\"fixed\":{\"intakePct\":%.1f,\"frontPct\":%.1f,"
                  "\"hottestPct\":%.1f,\"dropped\":%ld,\"fixedKB\":%.0f}",
                  (long long)time(nullptr), hz, benchprof::jsonEsc(radio.driver).c_str(), benchprof::jsonEsc(radioLabel).c_str(), cores,
                  availKB, benchprof::kRamReserveKB, cap.intakePct, cap.frontPct, std::max(cap.intakePct, cap.frontPct), cap.dropped,
                  cap.fixedKB);
    std::string j = b;
    const std::string three = benchwide::threeProfilesJson(P, cores, availKB);
    if (!three.empty()) j += "," + three;
    if (!wideV.empty()) j += "," + benchwide::captureJson(wideV);
    /* ★★★ 12-18 THE CUTTING FIGURES ARE KEPT (Stuart's B210: the wide run measured the bank and the DDC at 56 MS/s, said
     *  "127 DAB users" from them, and threw them away — the shim's bank-or-DDCs choice reads saved figures only, found none,
     *  and cut six multiplexes with six DDCs fed by one vibe-dsp: half the samples lost). "dabCut" carries them; the shim
     *  reads it when the quick run has none (vsDabCutFigures). */
    if (dab && (d.ddc8 > 0 || d.bank.ok())) {
        auto arr = [](const std::vector<double>& v) { std::string o = "["; char b2[32];
            for (size_t k = 0; k < v.size(); ++k) { std::snprintf(b2, sizeof b2, "%s%.3f", k ? "," : "", v[k]); o += b2; } return o + "]"; };
        char c[64]; std::snprintf(c, sizeof c, ",\"dabCut\":{\"ddc8Pct\":%.3f", d.ddc8);
        j += c;
        if (d.bank.ok()) j += ",\"bank\":{\"rates\":" + arr(d.bank.rates) + ",\"fwd\":" + arr(d.bank.fwd) + ",\"slice\":" + arr(d.bank.slice) + "}";
        j += "}";
    }
    char tb[48]; std::snprintf(tb, sizeof tb, ",\"benchSec\":%.1f}", benchdec::rowClock() - t0);
    return j + tb;
}

} // namespace vibe
