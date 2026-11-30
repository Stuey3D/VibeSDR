// bench-band-slots.cpp — DECODE EVERYTHING'S BAND VFOs, SLOT BY SLOT, IN REAL TIME (V12, 2026-11-30, branch ft8-deep-mc).
//
// ★ WHY: Stuart's RX888 (Ryzen 5 5500, 12 threads, 12 Band VFOs 2200 m – 10 m, the machine 25 % busy, Stuart listening)
//   logged "Band: CPU behind (a slotted mode skipped a slot) — decode depth reduced to no Dig deeper" twice in four
//   minutes. Which engine skipped, how long a busy band's slot decode takes and on which thread: this measures it.
//
// What it runs: N Band spotters (digi::Spotter, every registered mode, the activity gate on the slice's own bins), each on
//   a thread of its own feeding blocks at the radio's pace (each one = one Band VFO's DecoderHost decode thread), ONE load
//   ladder shared by all of them (as background decoding shares one), a listener connected (every skip counts — the
//   CpuView default), "Dig deeper" on (FT8's deep tier, as Stuart's benchmark set it). Every band gets the SAME busy 20 m
//   capture (the worst case: every band as busy as 20 m): `--ft8 K` FT8 signals a slot (−22 … +6 dB), FT4 / FT2 / JS8 a
//   few. Every slot decoded or skipped is printed by the engines' own debug line (decoders/slot_log.h); the summary gives
//   per mode: slots, wall ms (mean / max), the decoding thread's CPU ms, the start lag, skips, distinct threads, spots;
//   and the ladder's lines with their time.
//
//   bench-band-slots [--bands 12] [--secs 90] [--ft8 60] [--deep 1] [--quiet 1] [--cap units]
// Silent (no audio device). Memory: one 60 s slice at 48 kHz (23 MB), shared read-only by every band.
#include "decoders/digi_bands.h"
#include "decoders/digi_spotter.h"
#include "decoders/digi_activity.h"
#include "decoders/digi_load_ladder.h"
#include "decoders/ft8_decoder.h"
#include "decoders/slot_log.h"
#include "decoders/digimodes/js8_decoder.h"
#include "vibe_clock.h"
extern "C" {
#include "ft8/message.h"
#include "ft8/encode.h"
#include "ft8/constants.h"
}
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include <sys/resource.h>

using namespace vibe;
using cf32 = std::complex<float>;

static std::vector<uint8_t> tonesFor(const char* msg, bool ft4) {
    ftx_message_t m; ftx_message_init(&m);
    if (ftx_message_encode(&m, nullptr, msg) != FTX_MESSAGE_RC_OK) return {};
    std::vector<uint8_t> t(ft4 ? FT4_NN : FT8_NN);
    if (ft4) ft4_encode(m.payload, t.data()); else ft8_encode(m.payload, t.data());
    return t;
}
/** Continuous-phase FSK with a short raised-cosine ramp at each end (no key clicks splattering the band). */
static void addFsk(std::vector<cf32>& x, double rate, double offHz, double startSec, const std::vector<uint8_t>& tones,
                   double sym, double amp) {
    const double spacing = 1.0 / sym;
    const long s0 = std::lround(startSec * rate), ns = std::lround(sym * rate);
    const long total = (long)tones.size() * ns, ramp = std::max(1L, ns / 4);
    double ph = 0;
    for (long k = 0; k < (long)tones.size(); ++k)
        for (long j = 0; j < ns; ++j) {
            const long n = k * ns + j, i = s0 + n;
            ph += 2 * M_PI * (offHz + tones[(size_t)k] * spacing) / rate;
            if (i < 0 || i >= (long)x.size()) continue;
            double a = amp;
            if (n < ramp) a *= 0.5 - 0.5 * std::cos(M_PI * n / ramp);
            else if (total - n < ramp) a *= 0.5 - 0.5 * std::cos(M_PI * (total - n) / ramp);
            x[(size_t)i] += cf32((float)(a * std::cos(ph)), (float)(a * std::sin(ph)));
        }
}
static std::string randCall(std::mt19937& g) {
    static const char* pre[] = { "G", "M", "DL", "F", "EA", "I", "SP", "OK", "PA", "ON", "LA", "OH", "K", "W", "N", "JA", "VK", "LU" };
    char b[16];
    std::snprintf(b, sizeof b, "%s%d%c%c%c", pre[g() % 18], (int)(g() % 10), 'A' + (int)(g() % 26), 'A' + (int)(g() % 26), 'A' + (int)(g() % 26));
    return b;
}
static std::string randGrid(std::mt19937& g) {
    char b[8]; std::snprintf(b, sizeof b, "%c%c%d%d", 'A' + (int)(g() % 18), 'A' + (int)(g() % 18), (int)(g() % 10), (int)(g() % 10)); return b;
}

/** The slice's bins as the server makes them (test-digi-spots' BinMaker): N-point FFT, hop 3/4 N, slicePower. */
static void fftInPlace(std::vector<cf32>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) { size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap(a[i], a[j]); }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2 * M_PI / (double)len; const cf32 wl((float)std::cos(ang), (float)std::sin(ang));
        for (size_t i = 0; i < n; i += len) { cf32 w(1, 0); for (size_t j = 0; j < len / 2; ++j) { const cf32 u = a[i + j], v = a[i + j + len / 2] * w; a[i + j] = u + v; a[i + j + len / 2] = u - v; w *= wl; } }
    }
}

struct ModeAgg { long slots = 0, skips = 0, decodes = 0; double wallSum = 0, wallMax = 0, cpuSum = 0, cpuMax = 0, lagMax = 0; std::set<std::string> threads; std::map<double, long> perDial; };

int main(int argc, char** argv) {
    int nBands = 12, nFt8 = 60; double secs = 90, cap = INFINITY, clipRate = 0, gapSec = 0, gapAt = 40; bool deep = true, quiet = true;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string k = argv[i]; const double v = std::atof(argv[i + 1]);
        if (k == "--bands") nBands = (int)v; else if (k == "--secs") secs = v; else if (k == "--ft8") nFt8 = (int)v;
        else if (k == "--deep") deep = v != 0; else if (k == "--quiet") quiet = v != 0; else if (k == "--cap") cap = v;
        else if (k == "--clips") clipRate = v;
        else if (k == "--gap") gapSec = v;         // ★ a HOLE of this many seconds in the capture (the runner bridges it: a null block)
        else if (k == "--gap-at") gapAt = v;       //   … this many seconds in   // ★ impulses a second (an overloaded ADC's clip splatter), each ~0.2 full scale
    }
    Ft8Decoder::deepTier().store(deep);
    const auto& ms = digi::modes();
    const digi::Span s20 = digi::spanOf(*digi::bandById("20m"), ms);
    const double rate = 48000, centre = s20.centreHz;
    std::printf("bench-band-slots: %d bands × busy 20 m (%d FT8 a slot), %.0f s real time, Dig deeper %s, cap %s; slice %.4f MHz ± %.0f kHz\n",
                nBands, nFt8, secs, deep ? "on" : "off", std::isfinite(cap) ? std::to_string(cap).c_str() : "none", centre / 1e6, rate / 2e3);

    // ── the capture: 60 s (four FT8 slots, eight FT4, sixteen FT2), cycled — every slot's signals are new ──
    const double loopSec = 60.0;
    std::vector<cf32> x((size_t)(loopSec * rate), cf32(0, 0));
    {
        std::mt19937 g(11);
        std::uniform_real_distribution<double> U(0, 1);
        const double sigma = 0.02, n2500 = 2 * sigma * sigma * 2500.0 / rate;
        auto amp = [&](double snr) { return std::sqrt(n2500 * std::pow(10.0, snr / 10.0)); };
        const double ft8Dial = 14074000, ft4Dial = 14080000, ft2Dial = 14084000;
        for (int s = 0; s < 4; ++s)
            for (int k = 0; k < nFt8; ++k) {
                const std::string msg = (U(g) < 0.5 ? std::string("CQ ") + randCall(g) : randCall(g) + " " + randCall(g)) + " " + randGrid(g);
                const auto t = tonesFor(msg.c_str(), false);
                if (t.empty()) continue;
                const double snr = -22 + 28 * U(g) * U(g);   // ★ most weak, a few strong — a real band's shape
                addFsk(x, rate, ft8Dial + 200 + 2700 * U(g) - centre, s * 15.0 + 0.5 + (U(g) - 0.5) * 0.8, t, FT8_SYMBOL_PERIOD, amp(snr));
            }
        for (int s = 0; s < 8; ++s)
            for (int k = 0; k < std::max(2, nFt8 / 6); ++k) {
                const auto t = tonesFor(("CQ " + randCall(g) + " " + randGrid(g)).c_str(), true);
                if (t.empty()) continue;
                addFsk(x, rate, ft4Dial + 300 + 2500 * U(g) - centre, s * 7.5 + 0.5, t, FT4_SYMBOL_PERIOD, amp(-15 + 20 * U(g)));
            }
        for (int s = 0; s < 16; ++s)
            for (int k = 0; k < 3; ++k) {
                const auto t = tonesFor(("CQ " + randCall(g) + " " + randGrid(g)).c_str(), true);
                if (t.empty()) continue;
                addFsk(x, rate, ft2Dial + 300 + 2500 * U(g) - centre, s * 3.75 + 0.1, t, 0.024, amp(-10 + 15 * U(g)));
            }
        std::normal_distribution<float> nd(0.0f, (float)sigma);
        for (auto& v : x) v += cf32(nd(g), nd(g));
        if (clipRate > 0) {   // ★ broadband impulses: a clipping front end's splatter lands on every band's slice
            const long n = (long)(clipRate * loopSec);
            for (long k = 0; k < n; ++k) {
                const size_t i = (size_t)(U(g) * (x.size() - 8));
                const float a = (float)(0.05 + 0.25 * U(g)), ph = (float)(2 * M_PI * U(g));
                for (int j = 0; j < 4; ++j) x[i + (size_t)j] += std::polar(a * (1.0f - j * 0.25f), ph + j * 1.3f);
            }
        }
    }
    std::printf("  capture made: %.0f s at %.0f kHz (%.0f MB)\n", loopSec, rate / 1e3, x.size() * sizeof(cf32) / 1e6);

    // ── the slot lines, gathered ──
    std::mutex lm;
    std::vector<std::string> lines;
    const auto tStart = std::chrono::steady_clock::now();
    auto el = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - tStart).count(); };
    slotlog::sink() = [&](const char* l) {
        std::lock_guard<std::mutex> lk(lm);
        char b[48]; std::snprintf(b, sizeof b, "%7.2f ", el());
        lines.push_back(std::string(b) + l);
        if (!quiet) std::printf("%s%s\n", b, l);
    };
    auto ladder = std::make_shared<digi::LoadLadder>();
    std::vector<std::string> ladderLog;
    ladder->setLog([&](const std::string& l) { std::lock_guard<std::mutex> lk(lm); char b[32]; std::snprintf(b, sizeof b, "%7.2f ", el()); ladderLog.push_back(b + l); std::printf("  %s%s\n", b, l.c_str()); });

    std::mutex spm; std::map<std::string, long> spots; std::map<std::string, std::set<std::string>> uniq;
    std::vector<std::unique_ptr<digi::Spotter>> sps;
    for (int b = 0; b < nBands; ++b) {
        sps.emplace_back(new digi::Spotter(digi::Spotter::Scope::Band, ms,
            [&](const digi::Spot& s, double) { std::lock_guard<std::mutex> lk(spm); ++spots[s.mode]; uniq[s.mode].insert(s.call); },
            [centre] { return centre; }, nullptr));
        sps.back()->setLadder(ladder);
        sps.back()->setBudgetCap(cap);
        sps.back()->setLog([&](const std::string& l) { std::lock_guard<std::mutex> lk(lm); char bb[32]; std::snprintf(bb, sizeof bb, "%7.2f ", el()); ladderLog.push_back(bb + l); std::printf("  %s%s\n", bb, l.c_str()); });
    }
    // ★ the capture clock: UTC now, so slots line up with the loop (the loop starts on a minute boundary of "capture")
    const double utcNow = vibeUtcNow();
    const double utc0 = std::floor(utcNow / 60.0) * 60.0;   // ★ capture sample 0's UTC: a whole minute (slot boundaries)
    const double off0 = utcNow - utc0;                       // start feeding from here into the loop, so capture == wall clock
    rusage r0{}; getrusage(RUSAGE_SELF, &r0);
    std::atomic<bool> stop{false};
    std::vector<std::thread> th;
    for (int b = 0; b < nBands; ++b)
        th.emplace_back([&, b] {
            digi::Spotter& sp = *sps[(size_t)b];
            const int N = 512, hop = N * 3 / 4;
            std::vector<cf32> hist((size_t)N, cf32(0, 0)), tmp; std::vector<float> pw((size_t)N);
            long long fed = (long long)(off0 * rate) / hop * hop;   // samples since utc0
            const auto t0 = std::chrono::steady_clock::now();
            const long long fed0 = fed;
            bool gapDone = !(gapSec > 0);
            while (!stop.load()) {
                const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                const long long due = fed0 + (long long)(wall * rate);
                if (!gapDone && wall >= gapAt + gapSec) {
                    /* ★ the hole: nothing came for gapSec, then the runner hands the host ONE null block of its length
                     *  (BgRunner::bridgeBand) stamped with the capture time at its end — exactly the server's route */
                    gapDone = true;
                    const long long n = (long long)(gapSec * rate) / hop * hop;
                    fed += n;
                    sp.feedIq(nullptr, (int)n, rate, centre, utc0 + (double)fed / rate);
                    std::fill(hist.begin(), hist.end(), cf32(0, 0));
                }
                if (!gapDone && wall >= gapAt) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); continue; }
                while (fed + hop <= due) {
                    const size_t o = (size_t)(fed % (long long)x.size());
                    const cf32* blk = &x[o];
                    std::vector<cf32> wrap;
                    if (o + (size_t)hop > x.size()) { wrap.resize((size_t)hop); for (int i = 0; i < hop; ++i) wrap[(size_t)i] = x[(o + (size_t)i) % x.size()]; blk = wrap.data(); }
                    std::copy(hist.begin() + hop, hist.end(), hist.begin());
                    std::copy(blk, blk + hop, hist.end() - hop);
                    tmp = hist; fftInPlace(tmp);
                    digi::slicePower(tmp.data(), N, 0, N, pw.data());
                    fed += hop;
                    sp.feedIq(blk, hop, rate, centre, utc0 + (double)fed / rate, pw.data(), N, rate / N);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        });
    while (el() < secs) std::this_thread::sleep_for(std::chrono::milliseconds(200));
    stop.store(true);
    for (auto& t : th) t.join();
    rusage r1{}; getrusage(RUSAGE_SELF, &r1);
    const double wall = el();
    const double cpu = (r1.ru_utime.tv_sec - r0.ru_utime.tv_sec) + (r1.ru_utime.tv_usec - r0.ru_utime.tv_usec) / 1e6
                     + (r1.ru_stime.tv_sec - r0.ru_stime.tv_sec) + (r1.ru_stime.tv_usec - r0.ru_stime.tv_usec) / 1e6;
    uint64_t skipped = 0, decoded = 0;
    for (auto& s : sps) { skipped += s->slotsSkipped(); decoded += s->slotsDecoded(); }
    std::printf("\n  process CPU %.2f cores over %.0f s (%.0f %% of one) · slots decoded %llu, skipped %llu · ladder depth now %d (%s)\n",
                cpu / wall, wall, 100 * cpu / wall, (unsigned long long)decoded, (unsigned long long)skipped, ladder->depth(), digi::LoadLadder::name(ladder->depth()));
    // ── per mode ──
    std::map<std::string, ModeAgg> agg;
    {
        std::lock_guard<std::mutex> lk(lm);
        for (const std::string& l : lines) {
            char mode[24]; double t = 0, tag = 0, slot = 0;
            if (std::sscanf(l.c_str(), "%lf [slot] %23s %lf slot %lf", &t, mode, &tag, &slot) != 4) continue;
            ModeAgg& a = agg[mode];
            if (l.find("SKIPPED") != std::string::npos) { ++a.skips; continue; }
            double w = 0, c = 0, lag = 0; int p = 0, d = 0; char thr[16] = {};
            const char* q = std::strstr(l.c_str(), "decoded wall");
            if (!q || std::sscanf(q, "decoded wall %lf ms cpu %lf ms lag %lf ms passes %d decodes %d thread %15s", &w, &c, &lag, &p, &d, thr) != 6) continue;
            ++a.slots; a.decodes += d; a.wallSum += w; a.wallMax = std::max(a.wallMax, w); a.cpuSum += c; a.cpuMax = std::max(a.cpuMax, c);
            a.lagMax = std::max(a.lagMax, lag); a.threads.insert(thr);
        }
    }
    std::printf("  %-8s %6s %6s %8s %9s %9s %9s %9s %8s %7s %8s\n", "mode", "slots", "skips", "decodes", "wall avg", "wall max", "cpu avg", "cpu max", "lag max", "threads", "calls");
    for (auto& kv : agg) {
        const ModeAgg& a = kv.second;
        long u = 0; { std::lock_guard<std::mutex> lk(spm); for (auto& s : uniq) if (s.first.rfind(kv.first, 0) == 0) u += (long)s.second.size(); }
        std::printf("  %-8s %6ld %6ld %8ld %7.1fms %7.1fms %7.1fms %7.1fms %6.0fms %7zu %8ld\n", kv.first.c_str(), a.slots, a.skips, a.decodes,
                    a.slots ? a.wallSum / a.slots : 0, a.wallMax, a.slots ? a.cpuSum / a.slots : 0, a.cpuMax, a.lagMax, a.threads.size(), u);
    }
    if (std::getenv("VIBE_BENCH_LINES")) { std::lock_guard<std::mutex> lk(lm); for (auto& l : lines) std::printf("%s\n", l.c_str()); }
    sps.clear();   // ★ engines joined first: their threads write through the sink
    slotlog::sink() = nullptr;
    return 0;
}
