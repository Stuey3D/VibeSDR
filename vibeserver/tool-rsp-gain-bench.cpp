// tool-rsp-gain-bench.cpp — ★★★ b101 THE RSP'S GAIN WRITES ON A REAL RADIO: OLD PATH vs THE GAIN WORKER (2026-12-05).
//
// docs/v12/GAIN-WORKER.md has the results. The real SdrplaySource on a real RSP through the installed API service
// (OpenRSP's or SDRplay's), with the shim's sample path in miniature around it:
//   · the API's stream callback → an 8-deep drop-oldest queue (the shim's IQ_QUEUE_MAX, USB path);
//   · a "DSP" thread that takes modeMtx once per buffer, as the shim's does — its longest gap between buffers is what a
//     waterfall row or an audio block would have waited (a FREEZE, if it is long);
//   · a control thread that steps the gain UNDER modeMtx through the real setters (VIBE_HW_LOCK), the way a listener's
//     slider or VibeAGC's tick does.
// Each phase is run with the worker OFF (the pre-b101 in-line Update) and ON, alternately, twice. Per phase it prints
// how long every gain Update blocked (and on which thread), the longest modeMtx hold, queue drops, the radio's own
// sample-counter holes (usbDroppedSamples), and the DSP gaps. Then it hands the IF back to the API's AGC through the
// worker and watches it converge (GainChange events, ADC peak against the −30 dBFS set point).
//
//   tool-rsp-gain-bench --serial 240513CA60 [--freq 7100000] [--rate 2000000] [--secs 10]
//
// SILENT (no audio), touches nothing but the one radio it opens, and closes it on exit. Never run it on a radio a
// server is holding or anyone is listening to.
#include "sdrplay_source.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

static double nowS() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// ── the Update observer: every gain-path Update's blocking time and thread ─────────────────────────────────────────
static std::mutex g_obsMx;
struct Obs { double secs; bool onCaller; std::string what; };
static std::vector<Obs> g_obs;
static std::thread::id g_callerId;
static void observe(const char* what, double secs) {
    std::lock_guard<std::mutex> lk(g_obsMx);
    g_obs.push_back(Obs{secs, std::this_thread::get_id() == g_callerId, what ? what : "?"});
}
static std::vector<Obs> takeObs() { std::lock_guard<std::mutex> lk(g_obsMx); auto v = g_obs; g_obs.clear(); return v; }

// ── the shim in miniature ──────────────────────────────────────────────────────────────────────────────────────────
struct Path {
    /* ★ The shim's int16 USB path (every RSP) is bounded by TIME, not by buffer count: max(262144, 0.25 s) samples
     *   (enqueueIqInt16, V12 2026-11-24). OpenRSP hands callbacks over in bursts of ~47 ms, so a count bound of 8
     *   drops on the bursts alone, worker or not — measured on the first run, 12-05. */
    size_t capSamples = 524288;
    size_t queued = 0;
    std::recursive_mutex modeMtx;
    std::mutex qm; std::condition_variable qcv;
    std::deque<std::vector<int16_t>> q;
    std::atomic<bool> run{true};
    std::atomic<uint64_t> drops{0}, produced{0}, consumed{0};
    std::mutex gm; std::vector<double> gaps;   // DSP inter-buffer gaps, seconds
    double lastConsume = 0;
    std::thread dsp;
    void sink(const int16_t* iq, int n) {
        std::vector<int16_t> v(iq, iq + (size_t)n * 2);
        { std::lock_guard<std::mutex> lk(qm);
          while (queued >= capSamples && !q.empty()) { queued -= q.front().size() / 2; q.pop_front(); drops.fetch_add(1); }
          queued += (size_t)n; q.push_back(std::move(v)); produced.fetch_add(1); }
        qcv.notify_one();
    }
    void start() {
        dsp = std::thread([this] {
            while (run.load()) {
                std::vector<int16_t> b;
                { std::unique_lock<std::mutex> lk(qm);
                  qcv.wait_for(lk, std::chrono::milliseconds(100), [this] { return !q.empty() || !run.load(); });
                  if (q.empty()) continue; }
                std::lock_guard<std::recursive_mutex> ml(modeMtx);          // ★ once per buffer, as the shim's DSP loop
                { std::lock_guard<std::mutex> lk(qm); if (q.empty()) continue; b = std::move(q.front()); q.pop_front(); queued -= b.size() / 2; }
                const double t = nowS();
                { std::lock_guard<std::mutex> lk(gm); if (lastConsume > 0) gaps.push_back(t - lastConsume); lastConsume = t; }
                consumed.fetch_add(1);
            }
        });
    }
    void stop() { run = false; qcv.notify_all(); if (dsp.joinable()) dsp.join(); }
    std::vector<double> takeGaps() { std::lock_guard<std::mutex> lk(gm); auto v = gaps; gaps.clear(); return v; }
};

static double pct(std::vector<double> v, double p) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    const size_t i = std::min(v.size() - 1, (size_t)(p / 100.0 * (double)(v.size() - 1) + 0.5));
    return v[i];
}

struct PhaseResult { std::string name; size_t updates = 0, onCaller = 0; double upP50 = 0, upP90 = 0, upP99 = 0, upMax = 0;
                     double holdMax = 0, holdP99 = 0; uint64_t drops = 0, produced = 0, usbHole = 0;
                     double gapP50 = 0, gapP99 = 0, gapMax = 0; size_t gaps10 = 0, gaps50 = 0; int moves = 0; };

static void printPhase(const PhaseResult& r) {
    std::printf("%-22s moves %3d | Update n=%3zu (on caller %3zu) p50 %6.2f p90 %6.2f p99 %6.2f max %6.2f ms | "
                "modeMtx hold p99 %6.2f max %6.2f ms | IQ drops %4llu of %6llu, radio holes %llu | "
                "DSP gap p50 %5.2f p99 %6.2f max %6.2f ms, >10ms %zu, >50ms %zu\n",
                r.name.c_str(), r.moves, r.updates, r.onCaller, r.upP50 * 1e3, r.upP90 * 1e3, r.upP99 * 1e3, r.upMax * 1e3,
                r.holdP99 * 1e3, r.holdMax * 1e3, (unsigned long long)r.drops, (unsigned long long)r.produced,
                (unsigned long long)r.usbHole, r.gapP50 * 1e3, r.gapP99 * 1e3, r.gapMax * 1e3, r.gaps10, r.gaps50);
    std::fflush(stdout);
}

/** One phase: `moves` gain moves `everyS` apart, each under modeMtx, with the worker `on` or off. */
static PhaseResult runPhase(const char* name, vibe::SdrplaySource& s, Path& p, bool on, int moves, double everyS,
                            const std::function<void(int)>& move) {
    s.setGainWorkerEnabled(on);
    s.setIfAgc(false);                           // VibeAGC's take-over: the IF is ours for the phase
    s.waitGainIdle(5000);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    takeObs(); p.takeGaps();
    const uint64_t d0 = p.drops.load(), p0 = p.produced.load(), u0 = s.usbDroppedSamples();
    std::vector<double> holds;
    double next = nowS();
    for (int i = 0; i < moves; ++i) {
        const double t0 = nowS();
        { std::lock_guard<std::recursive_mutex> ml(p.modeMtx); move(i); }
        holds.push_back(nowS() - t0);
        next += everyS;
        const double w = next - nowS();
        if (w > 0) std::this_thread::sleep_for(std::chrono::duration<double>(w));
    }
    s.waitGainIdle(10000);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    PhaseResult r; r.name = name; r.moves = moves;
    auto obs = takeObs();
    std::vector<double> up; for (auto& o : obs) { up.push_back(o.secs); if (o.onCaller) ++r.onCaller; }
    r.updates = up.size();
    r.upP50 = pct(up, 50); r.upP90 = pct(up, 90); r.upP99 = pct(up, 99); r.upMax = up.empty() ? 0 : *std::max_element(up.begin(), up.end());
    r.holdP99 = pct(holds, 99); r.holdMax = holds.empty() ? 0 : *std::max_element(holds.begin(), holds.end());
    r.drops = p.drops.load() - d0; r.produced = p.produced.load() - p0; r.usbHole = s.usbDroppedSamples() - u0;
    auto g = p.takeGaps();
    r.gapP50 = pct(g, 50); r.gapP99 = pct(g, 99); r.gapMax = g.empty() ? 0 : *std::max_element(g.begin(), g.end());
    for (double x : g) { if (x > 0.010) ++r.gaps10; if (x > 0.050) ++r.gaps50; }
    printPhase(r);
    return r;
}

int main(int argc, char** argv) {
    std::string serial; double freq = 7100000, rate = 2000000; double secs = 10;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--serial" && i + 1 < argc) serial = argv[++i];
        else if (a == "--freq" && i + 1 < argc) freq = std::atof(argv[++i]);
        else if (a == "--rate" && i + 1 < argc) rate = std::atof(argv[++i]);
        else if (a == "--secs" && i + 1 < argc) secs = std::atof(argv[++i]);
    }
    if (serial.empty()) { std::fprintf(stderr, "usage: %s --serial SERIAL [--freq Hz] [--rate S/s] [--secs N]\n", argv[0]); return 2; }
    g_callerId = std::this_thread::get_id();
    const int n = vibe::SdrplaySource::deviceCount();
    int idx = -1;
    for (int i = 0; i < n; ++i) {
        const std::string nm = vibe::SdrplaySource::deviceName(i);
        std::printf("device %d: %s\n", i, nm.c_str());
        if (nm.find(serial) != std::string::npos) idx = i;
    }
    if (idx < 0) { std::fprintf(stderr, "no RSP with serial %s free (is a server holding it?)\n", serial.c_str()); return 1; }
    vibe::SdrplaySource s; Path p; std::string err;
    p.capSamples = std::max<size_t>(262144, (size_t)(rate * 0.25));
    s.setSink([&p](const int16_t* iq, int k) { p.sink(iq, k); });
    vibe::SdrplaySource::setUpdateObserver(&observe);
    p.start();
    if (!s.open(idx, rate, freq, 200, err)) { std::fprintf(stderr, "open: %s\n", err.c_str()); p.stop(); return 1; }
    std::printf("opened %s at %.3f MHz, %.3f MS/s; %d LNA states here\n", s.model().c_str(), freq / 1e6, rate / 1e6, s.lnaStateCount());
    std::this_thread::sleep_for(std::chrono::seconds(2));
    takeObs();
    const int nL = s.lnaStateCount();
    const int baseL = std::max(0, nL / 2);
    // VibeAGC at its budget ceiling (5 writes/s; every 4th moves the LNA a rung) — the rspstat STRESS pattern
    const int vMoves = (int)(secs * 5);
    auto vagc = [&](int i) { const int l = (i % 4 == 3) ? ((i % 8 == 7) ? baseL + 1 : baseL - 1) : baseL;
                             s.setGainPair(std::max(0, std::min(nL - 1, l)), 40 + ((i % 2) ? 3 : -3)); };
    // a listener dragging the IF slider: 40 steps 25 ms apart
    auto drag = [&](int i) { s.setIfGainReduction(25 + (i * 5) % 35); };
    // a listener dragging the LNA slider: 20 steps 50 ms apart (each one also re-kicks nothing — the AGC is off)
    auto lnaDrag = [&](int i) { s.setLnaState((i * 3) % nL); };
    std::vector<PhaseResult> all;
    for (int round = 0; round < 2; ++round) {
        all.push_back(runPhase("VibeAGC 5/s  OLD", s, p, false, vMoves, 0.2, vagc));
        all.push_back(runPhase("VibeAGC 5/s  WORKER", s, p, true, vMoves, 0.2, vagc));
        all.push_back(runPhase("IF drag 10/s WORKER", s, p, true, 20, 0.1, drag));
        all.push_back(runPhase("IF drag 10/s OLD", s, p, false, 20, 0.1, drag));
    }
    /* ★ The 40/s IF drag on the OLD path wedged OpenRSP's device on the first run (12-05 02:31: every Update 5 s then
     *   ServiceNotResponding, the stream down to 4–12 %, modeMtx held 5 s a move). Only the WORKER is run at 40/s by
     *   default, to see whether it triggers that on its own; BENCH_FAST_DRAG_OLD=1 adds the old path after it. */
    {
        all.push_back(runPhase("IF drag 40/s WORKER", s, p, true, 40, 0.025, drag));
        if (std::getenv("BENCH_FAST_DRAG_OLD")) all.push_back(runPhase("IF drag 40/s OLD", s, p, false, 40, 0.025, drag));
        all.push_back(runPhase("LNA drag 20/s OLD", s, p, false, 20, 0.05, lnaDrag));
        all.push_back(runPhase("LNA drag 20/s WORKER", s, p, true, 20, 0.05, lnaDrag));
    }
    // ── the API's IF AGC handed back through the worker: does it converge? ──
    s.setGainWorkerEnabled(true);
    s.setLnaState(baseL); s.waitGainIdle(5000);
    std::printf("AGC: setpoint %d dBfs; enabling the API's IF AGC through the worker (seeded at gRdB 59)\n", s.ifAgcSetPointDbfs());
    const double t0 = nowS();
    { std::lock_guard<std::recursive_mutex> ml(p.modeMtx); s.setIfAgc(true); }
    double firstReport = -1;
    for (int k = 0; k < 100; ++k) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const bool rep = s.ifAgcReporting();
        if (rep && firstReport < 0) firstReport = nowS() - t0;
        if (k % 5 == 4)
            std::printf("  t=%4.1fs  AGC %s  IF gRdB %2d  LNA %d  ADC peak %6.1f dBFS  reporting %s\n", nowS() - t0,
                        s.ifAgcEnabled() ? "on " : "off", s.currentIfGr(), s.currentLnaState(), s.adcPeakDbfs(), rep ? "yes" : "no");
    }
    std::printf("AGC: first GainChange report %.2f s after the switch; final ADC peak %.1f dBFS, IF gRdB %d\n",
                firstReport, s.adcPeakDbfs(), s.currentIfGr());
    auto aobs = takeObs();
    size_t ac = 0; for (auto& o : aobs) if (o.onCaller) ++ac;
    std::printf("AGC: %zu Updates for the switch, %zu on the caller\n", aobs.size(), ac);
    s.close();
    p.stop();
    vibe::SdrplaySource::setUpdateObserver(nullptr);
    std::printf("SUMMARY (both rounds):\n");
    for (auto& r : all) printPhase(r);
    return 0;
}
