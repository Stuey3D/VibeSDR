// test-slot-skips.cpp — WHY A SLOT WAS SKIPPED, AND WHICH SKIPS TAKE "DIG DEEPER" OFF (V12, 2026-11-30, branch ft8-deep-mc).
//
// Stuart's RX888 (Ryzen 5 5500, 12 threads, DECODE EVERYTHING, the machine 25 % busy, Stuart listening) logged
// "Band: CPU behind (a slotted mode skipped a slot) — decode depth reduced to no Dig deeper" twice in four minutes. A busy
// band's FT8 slot with Dig deeper measures 25–45 ms on its own thread (bench-band-slots), so a skip there is not decode
// depth. decoders/slot_log.h's SkipClassifier puts each skip in a kind; the Band spotter lets only the kinds less depth can
// cure reach the load ladder. This checks:
//   1. the classifier itself: BURST (windows faster than real time), STARVED (not picked up / off the CPU), WORK (on the
//      CPU the whole time);
//   2. a real FT2 decoder (3.75 s slots) fed half a minute of audio at once: every skip a BURST, none WORK or STARVED;
//   3. the Band spotter on one shared ladder: a BURST never steps depth; a STARVED one only without headroom; a WORK one
//      always (headroom or not — less depth is its cure) but, nobody listening with headroom, it still pauses no mode;
//      the ladder's line names the engine;
//   4. decodes are unchanged: the same FT8 slot decoded through the instrumented decoder gives the same messages twice
//      (the classifier and the slot line touch no decode state).
#include "decoders/slot_log.h"
#include "decoders/ft2_decoder.h"
#include "decoders/digi_spotter.h"
#include "decoders/digi_load_ladder.h"
#include "decoders/digi_mode.h"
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
#include <memory>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace vibe;
using cf32 = std::complex<float>;
static int fails = 0, passes = 0;
static void ok(bool c, const std::string& w) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", w.c_str()); c ? ++passes : ++fails; }
static void spin(double ms) { const auto t = std::chrono::steady_clock::now(); volatile double x = 1; while (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count() < ms) x = x * 1.0000001 + 1e-9; }

static void classifier() {
    std::printf("── 1. the classifier ──\n");
    SkipClassifier c;
    c.handed();
    ok(c.skip(0, 10.0, true) == 0 && c.kinds().burst == 1, "a window right after the last (0 s of a 10 s slot): BURST — the capture ran ahead");
    c.handed();
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    ok(c.skip(0, 0.04, false) == 1 && c.kinds().starved == 1, "real-time spacing, the last not yet picked up: STARVED at once");
    c.handed();
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    ok(c.skip(0, 0.04, true) == -1 && c.kinds().work == 0, "real-time spacing, the last still decoding: decided when it ends");
    c.begin(); spin(40); c.end();
    ok(c.kinds().work == 1 && c.kinds().starved == 1, "…the decode was on the CPU throughout: WORK");
    c.handed();
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    c.skip(0, 0.04, true);
    c.begin(); std::this_thread::sleep_for(std::chrono::milliseconds(60)); c.end();
    ok(c.kinds().starved == 2 && c.kinds().work == 1, "…the decode was off the CPU (it slept): STARVED");
    c.begin(); spin(5); c.end();
    ok(c.kinds().work == 1 && c.kinds().starved == 2, "a decode with no skip waiting changes nothing");
    // lanes keep their own spacing (JS8's submodes, Q65's / FST4's periods on one worker)
    SkipClassifier l;
    l.handed(1);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    ok(l.skip(2, 0.04, false) == 1, "a lane never handed: judged by real time (STARVED), not by another lane's hand-over");
    ok(l.skip(1, 10.0, false) == 0, "lane 1 handed 30 ms ago, a 10 s slot: BURST");
}

static std::vector<uint8_t> tonesFor(const char* msg, bool ft4) {
    ftx_message_t m; ftx_message_init(&m);
    if (ftx_message_encode(&m, nullptr, msg) != FTX_MESSAGE_RC_OK) return {};
    std::vector<uint8_t> t(ft4 ? FT4_NN : FT8_NN);
    if (ft4) ft4_encode(m.payload, t.data()); else ft8_encode(m.payload, t.data());
    return t;
}
static void addFsk(std::vector<float>& x, double offHz, double startSec, const std::vector<uint8_t>& tones, double sym, double amp) {
    const double rate = 12000; const long s0 = std::lround(startSec * rate), ns = std::lround(sym * rate);
    double ph = 0;
    for (size_t k = 0; k < tones.size(); ++k)
        for (long j = 0; j < ns; ++j) {
            const long i = s0 + (long)k * ns + j;
            ph += 2 * M_PI * (offHz + tones[k] / sym) / rate;
            if (i >= 0 && i < (long)x.size()) x[(size_t)i] += (float)(amp * std::sin(ph));
        }
}

static void burstFt2() {
    std::printf("── 2. a real FT2 decoder fed 30 s of capture at once (a catch-up / a bridged hole) ──\n");
    Ft2Decoder d(12000);
    const double utc0 = std::floor(vibeUtcNow() / 60.0) * 60.0 - 120.0;   // ★ capture two minutes ago, whole minute
    std::vector<float> x((size_t)(30 * 12000), 0.0f);
    std::mt19937 g(5); std::normal_distribution<float> nd(0, 0.02f);
    for (auto& v : x) v = nd(g);
    for (int s = 0; s < 8; ++s) addFsk(x, 1000 + 100 * s, s * 3.75 + 0.2, tonesFor("CQ G4ABC IO91", true), 0.024, 0.05);
    for (size_t o = 0; o < x.size(); o += 1200) d.process(x.data() + o, 1200, utc0 + (double)(o + 1200) / 12000.0);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    const SkipKinds k = d.skipKinds();
    std::printf("    slots decoded %u, skipped %u (burst %llu, starved %llu, work %llu)\n", d.slotsDecoded.load(), d.slotsSkipped.load(),
                (unsigned long long)k.burst, (unsigned long long)k.starved, (unsigned long long)k.work);
    ok(d.slotsSkipped.load() > 0, "windows completed faster than they decode: some skipped (as ever — skip, never wait)");
    ok(k.burst == d.slotsSkipped.load() && k.work == 0 && k.starved == 0, "…every one a BURST: none read as the CPU behind");
}

/** A fake slotted engine whose skips the test sets by kind. */
struct KindShared { std::atomic<uint64_t> burst{0}, starved{0}, work{0}; };
static digi::ModeDef kindMode(const char* name, double dial, std::shared_ptr<KindShared> ks) {
    digi::ModeDef m; m.name = name; m.slotSec = 15; m.audioLoHz = 100; m.audioHiHz = 3500; m.priority = 10;
    m.costVsFt8 = 1; m.lightCostVsFt8 = 0.6; m.dials = { { "20m", dial } };
    struct E : digi::Engine {
        std::shared_ptr<KindShared> k;
        void process(const float*, int, double) override {}
        uint64_t slotsSkipped() const override { return k->burst + k->starved + k->work; }
        SkipKinds skipKinds() const override { SkipKinds s; s.burst = k->burst; s.starved = k->starved; s.work = k->work; return s; }
    };
    m.make = [ks] { auto e = new E(); e->k = ks; return std::unique_ptr<digi::Engine>(e); };
    return m;
}
static digi::ModeDef iqMode(const char* name, int rank, double lo, double hi) {
    digi::ModeDef m; m.name = name; m.iq = true; m.single = false; m.slotSec = 0; m.sampleRate = 0; m.pauseRank = rank;
    m.priority = 120 - rank; m.costVsFt8 = 0.5; m.gateSec = 4;
    m.windows = [lo, hi](const std::string& b) { return b == "20m" ? std::vector<std::pair<double, double>>{ { lo, hi } } : std::vector<std::pair<double, double>>{}; };
    struct E : digi::Engine { void process(const float*, int, double) override {} void processIq(const std::complex<float>*, int, double, double, double) override {} };
    m.make = [] { return std::unique_ptr<digi::Engine>(); };
    m.makeWin = [](double, double) { return std::unique_ptr<digi::Engine>(new E()); };
    return m;
}

static void spotter() {
    std::printf("── 3. the Band spotters on one ladder: which skips take Dig deeper off ──\n");
    const double rate = 96000, centre = 14040000, utc0 = 1800000000.0;
    std::vector<cf32> z(960, cf32(0, 0));
    auto ks = std::make_shared<KindShared>();
    auto ladder = std::make_shared<digi::LoadLadder>();
    std::vector<std::string> llog;
    ladder->setLog([&](const std::string& l) { llog.push_back(l); });
    digi::Spotter audio(digi::Spotter::Scope::Band, { kindMode("FT8K", 14074000, ks) }, nullptr, nullptr, nullptr);
    digi::Spotter iq(digi::Spotter::Scope::Band, { iqMode("CWX", 1, 14010000, 14030000) }, nullptr, nullptr, nullptr);
    audio.setLadder(ladder); iq.setLadder(ladder);
    iq.setSkipped([&] { return audio.skipKinds(); });
    std::vector<std::string> plog;
    iq.setLog([&](const std::string& l) { plog.push_back(l); });
    digi::Spotter::CpuView view;            // ★ a listener on (skips count), headroom set per case
    audio.setCpuView([&] { return view; }); iq.setCpuView([&] { return view; });
    double t = 0;
    auto run = [&](double secs) { for (double end = t + secs; t < end; t += 0.01) {
        audio.feedIq(z.data(), 960, rate, centre, utc0 + t + 0.01, nullptr, 0, 0, 0);
        iq.feedIq(z.data(), 960, rate, centre, utc0 + t + 0.01, nullptr, 0, 0, 0); } };
    run(25);
    ok(ladder->depth() == 0, "calm: full depth (Dig deeper on)");
    view.headroom = true;
    ks->burst += 2; run(20);
    ok(ladder->depth() == 0 && iq.pauseLevel() == 0, "two BURST skips (the capture ran ahead): depth stays full, nothing paused");
    bool said = false; for (auto& l : plog) if (l.find("ran ahead of real time") != std::string::npos && l.find("depth and modes kept") != std::string::npos) said = true;
    ok(said, "…and the log says why nothing changed");
    ks->starved += 1; run(20);
    ok(ladder->depth() == 0, "a STARVED skip with a core idle (Stuart's Ryzen, 25 % busy): depth stays full");
    view.headroom = false;
    ks->starved += 1; run(2);
    ok(ladder->depth() == 1, "a STARVED skip with NO core to spare (a loaded Pi): a depth step — no Dig deeper");
    ok(!llog.empty() && llog.back().find("FT8K 14.0740, its decode thread was kept off the CPU") != std::string::npos, "the line names the engine: " + (llog.empty() ? std::string() : llog.back()));
    run(80);   // ★ calm: depth back up (30 s of calm)
    ok(ladder->depth() == 0, "calm again: back to full");
    view.headroom = true;
    ks->work += 1; run(2);
    ok(ladder->depth() == 1, "a WORK skip (the decode outran its slot on the CPU) steps depth even with cores idle — less depth is its cure");
    ok(llog.back().find("FT8K 14.0740, its decode outran the slot") != std::string::npos, "…named: " + llog.back());
    // ★ nobody listening, headroom (beta94's FULL rule): WORK still steps depth, but at the minimum pauses no mode
    view.skipCounts = false;
    for (int i = 0; i < 6; ++i) { ks->work += 1; run(16); }
    ok(ladder->depth() == digi::LoadLadder::kMin, "repeated WORK skips: depth down to the minimum, step by step");
    ok(iq.pauseLevel() == 0, "…nobody listening with headroom: CW is NOT paused (beta94: pausing it frees nothing for the slot)");
    view.skipCounts = true;
    ks->work += 1; run(6);
    ok(iq.pauseLevel() == 1, "a listener on, at the minimum, a WORK skip: CW pauses (the old order, unchanged)");
}

static void sameDecodes() {
    std::printf("── 4. decodes unchanged by the instrumentation ──\n");
    std::vector<float> x((size_t)(15 * 12000), 0.0f);
    std::mt19937 g(9); std::normal_distribution<float> nd(0, 0.02f); std::uniform_real_distribution<double> U(0, 1);
    for (auto& v : x) v = nd(g);
    const char* msgs[] = { "CQ G4ABC IO91", "CQ DL1XYZ JO62", "M0AAA F5BBB JN18", "CQ K1ABC FN42", "EA3XX OK1YY JO70", "CQ VK2AA QF56" };
    for (int i = 0; i < 6; ++i) addFsk(x, 400 + 380 * i + 20 * U(g), 0.5, tonesFor(msgs[i], false), 0.16, 0.004 + 0.004 * i);
    auto once = [&](bool sink) {
        if (sink) slotlog::sink() = [](const char*) {};
        Ft8SlotDecoder d(12000, FtxMode::FT8);
        std::vector<float> w((size_t)d.windowSamples(), 0.0f);
        const int off = (int)std::lround(-Ft8SlotDecoder::leadSec(false) * 12000);
        for (int i = 0; i < d.windowSamples(); ++i) { const int j = i - off; if (j >= 0 && j < (int)x.size()) w[(size_t)i] = x[(size_t)j]; }
        Ft8SlotOptions o = Ft8Decoder::liveOptions(FtxMode::FT8, 0, false, 3, nullptr);
        std::vector<Ft8Result> res; Ft8SlotStats st;
        d.decode(w.data(), (int)w.size(), o, res, st);
        slotlog::sink() = nullptr;
        std::set<std::string> out;
        for (auto& r : res) { std::string a, b, c; if (Ft8Decoder::spotFields(r, a, b, c)) out.insert(c); }
        return out;
    };
    const auto a = once(false), b = once(true);
    std::printf("    %zu messages\n", a.size());
    ok(a.size() >= 5 && a == b, "the same messages with the slot line on and off (" + std::to_string(a.size()) + ")");
}

int main() {
    classifier();
    burstFt2();
    spotter();
    sameDecodes();
    std::printf("\n%d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
