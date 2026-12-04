// test-bg-stall.cpp — ★★★ b101-bg-stall (12-04): THE BACKGROUND FRONT END HELD UP, AND TIME STILL RIGHT.
//
// The RX888 (local43, 12-04 15:29): Pinneberg 3855 AND 7880 both lost 1.1 s to "background decoding's front end was
// behind" on a box at load 6 of 12 — the worker that cuts every VFO's slice was held up past its half-second queue. Stuart:
// "make sure any buffer doesn't destroy time-sensitive stuff." So:
//   1. the front queue's depth by RAM (frontQueueSecFor): 0.5 s on a small box, up to 2 s where the RAM is there;
//   2. a 40 m Band VFO and a single-frequency FT8 VFO (the AUDIO path: RxPipeline → cb.audio → DecoderHost::feed) on
//      synthetic IQ with FT8 stations in two slots, the worker stalled 1.5 s on purpose just before the slot boundary
//      (stallWorkerForTest) while the capture keeps coming at the radio's pace:
//        · deep queue (16 GB): nothing dropped, every station decoded, every spot stamped with ITS slot's start (the
//          capture's clock, never when the late worker got to it), the stall measured and said in the log;
//        · the old half second (a 4 GB box): the queue drops ~1 s — and the spots it still gets are still in the right slots
//          (the hole is bridged, the stamps are the capture's);
//   3. a WEFAX chart's save never holds the front end (TapFinisher): a background picture tap's save runs off the
//      decode thread, and a 0x0C note from the front end does not wait for it.
// ★ Silent: nothing is played.
#include "vibe_bgdecode.h"
#include "vibe_station_store.h"
extern "C" {
#include "ft8/message.h"
#include "ft8/encode.h"
#include "ft8/constants.h"
}

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace vibe;
using cf32 = std::complex<float>;
static int fails = 0, passes = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); (c ? passes : fails)++; }
static std::string tmpDir(const char* tag) {
    char t[256]; std::snprintf(t, sizeof t, "%s/bgstall-%s-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp", tag);
    return mkdtemp(t) ? std::string(t) : std::string("/tmp");
}
static std::vector<uint8_t> ft8Tones(const char* msg) {
    ftx_message_t m; ftx_message_init(&m);
    if (ftx_message_encode(&m, nullptr, msg) != FTX_MESSAGE_RC_OK) return {};
    std::vector<uint8_t> t(FT8_NN); ft8_encode(m.payload, t.data());
    return t;
}
static void addFt8(std::vector<cf32>& x, double fs, double offHz, double startSec, const std::vector<uint8_t>& tones, double amp) {
    const double sym = FT8_SYMBOL_PERIOD, spacing = 1.0 / sym;
    const size_t s0 = (size_t)(startSec * fs), ns = (size_t)std::llround(sym * fs);
    double ph = 0;
    for (size_t k = 0; k < tones.size(); ++k)
        for (size_t j = 0; j < ns; ++j) {
            const size_t i = s0 + k * ns + j;
            if (i >= x.size()) return;
            ph += 2 * M_PI * (offHz + tones[k] * spacing) / fs;
            x[i] += cf32((float)(amp * std::cos(ph)), (float)(amp * std::sin(ph)));
        }
}

static void depthTable() {
    std::printf("── the front queue's depth by RAM (frontQueueSecFor) ──\n");
    using R = bg::BgRunner;
    ok(R::frontQueueSecFor(32.4e6, 4096) == 0.5 && R::frontQueueSecFor(2.4e6, 1024) == 0.5 && R::frontQueueSecFor(8e6, 3900) == 0.5,
       "a small box (< 7 GB) keeps half a second at any rate");
    const double r8 = R::frontQueueSecFor(32.4e6, 7600), r16 = R::frontQueueSecFor(32.4e6, 15400);
    char b[200];
    std::snprintf(b, sizeof b, "the RX888 (32.4 MS/s): %.2f s (%.0f MB) on an 8 GB box, %.2f s (%.0f MB) on its own 15.4 GB",
                  r8, r8 * 32.4e6 * 8 / 1048576, r16, r16 * 32.4e6 * 8 / 1048576);
    ok(r8 > 1.1 && r8 < 1.4 && r16 == 2.0, b);
    ok(R::frontQueueSecFor(8e6, 15400) == 2.0 && R::frontQueueSecFor(2.4e6, 8000) == 2.0, "slower radios on a big box: 2 s (128 MB / 38 MB)");
}

/** A slot boundary two minutes ago: the station store keeps a reception's own time only within its two days (older = now). */
static double baseUtc() {
    static const double u = std::floor((double)std::time(nullptr) / 15.0) * 15.0 - 120.0;
    return u;
}
struct Heard { std::string call; double rf; int64_t utc; };
struct StallRun { std::vector<Heard> heard; uint64_t dropped = 0; double stallMs = 0; std::vector<std::string> logs; double frontSec = 0; };

/** One 40 m run: `dec` the VFO's decoder ("spots-band" or "ft8"), 32 s of capture with FT8 in slots 0 and 15, the worker
 *  stalled `stallMs` at 13.2 s of capture; fed 4× real time except 12–18 s (the radio's own pace around the stall). */
static StallRun runOne(const char* dec, int stallMs, uint64_t ramMb, const char* tag) {
    StallRun out;
    mapceil::testRamMb().store(ramMb);
    gallery::Store gs; gs.setDir(tmpDir(tag));
    vibestations::Store st(nullptr, false);
    std::mutex hm;
    const int sub = st.subscribe([&](const vibestations::Reception& r) {
        std::lock_guard<std::mutex> lk(hm); if (r.mode == "FT8") out.heard.push_back({ r.call, r.rfHz, r.utc }); });
    FileSlots slots("", [] { return 4; });
    const double fs = 250000, centre = 7000000;
    bg::BgRunner r;
    bg::BgRunner::Params p;
    p.profileIdx = 0; p.sampleRate = fs; p.centreHz = centre; p.fftSize = 8192; p.slots = &slots; p.store = &gs; p.stations = &st;
    p.lat = 52.29; p.lon = -0.85;
    p.profile.centreHz = centre;
    p.profile.vfos = { bg::Vfo{7074000, "usb", dec} };
    std::mutex lm;
    p.log = [&](const std::string& l) { std::lock_guard<std::mutex> lk(lm); out.logs.push_back(l); };
    setenv("VIBE_DSP_THREADS", "1", 1);   // ★ every multi-core server: each RxPipeline's demodulator on its own thread
    r.start(p);
    out.frontSec = r.frontQueueSec();
    const double utc0 = baseUtc(), secs = 32.0;
    std::vector<cf32> cap((size_t)(secs * fs));
    std::mt19937 g(11); const float sigma = 0.01f; std::normal_distribution<float> n(0.0f, sigma);
    for (auto& v : cap) v = cf32(n(g), n(g));
    const double amp = std::sqrt(std::pow(10.0, -6 / 10.0) * 2 * sigma * sigma / fs * 2500.0);
    addFt8(cap, fs, 74000 + 1200, 0.5, ft8Tones("CQ G4IRX IO91"), amp);
    addFt8(cap, fs, 74000 + 1800, 0.5, ft8Tones("CQ JA1ABC PM95"), amp);
    addFt8(cap, fs, 74000 + 1200, 15.5, ft8Tones("CQ G4IRX IO91"), amp);
    addFt8(cap, fs, 74000 + 1800, 15.5, ft8Tones("CQ JA1ABC PM95"), amp);
    const size_t chunk = 4096;   // ★ ~16 ms: a radio's USB packet-sized hand-over
    auto w = std::chrono::steady_clock::now();
    double fedSec = 0, paced = 0;   // ★ `paced`: wall seconds the feed is due at
    bool stalled = false;
    for (size_t o = 0; o < cap.size(); o += chunk) {
        const int k = (int)std::min(chunk, cap.size() - o);
        const double dt = (double)k / fs;
        fedSec += dt;
        r.feedIq(&cap[o], k, utc0 + fedSec);   // ★ the capture's own clock (the last sample of the chunk)
        if (!stalled && fedSec >= 13.2 && stallMs > 0) { r.stallWorkerForTest(stallMs); stalled = true; }
        paced += (fedSec >= 12.0 && fedSec < 18.0) ? dt : dt / 4.0;
        std::this_thread::sleep_until(w + std::chrono::microseconds((long long)(paced * 1e6)));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5000));   // ★ the last slot's decode
    out.dropped = r.droppedSamples();
    out.stallMs = r.stallMaxMs();
    r.stop();
    st.unsubscribe(sub);
    mapceil::testRamMb().store(0);
    return out;
}

static void check(const StallRun& a, const char* what, double utc0, bool expectNoDrop) {
    int g0 = 0, g15 = 0, j0 = 0, j15 = 0, wrong = 0; std::string bad;
    for (const auto& h : a.heard) {
        const int64_t rel = h.utc - (int64_t)utc0;
        if (h.call == "G4IRX" && rel == 0) ++g0; else if (h.call == "G4IRX" && rel == 15) ++g15;
        else if (h.call == "JA1ABC" && rel == 0) ++j0; else if (h.call == "JA1ABC" && rel == 15) ++j15;
        else { ++wrong; bad += " " + h.call + "@" + std::to_string((long long)rel); }
    }
    char b[300];
    std::snprintf(b, sizeof b, "%s: both stations in slot 0 AND slot 15 (G4IRX %d/%d, JA1ABC %d/%d), each stamped with its slot's start",
                  what, g0, g15, j0, j15);
    ok(g0 > 0 && g15 > 0 && j0 > 0 && j15 > 0, b);
    ok(wrong == 0, std::string(what) + ": no spot in a wrong slot (none stamped by when the late worker got to it)" + bad);
    if (expectNoDrop) {
        std::snprintf(b, sizeof b, "%s: nothing dropped behind a %.0f ms stall (queue %.1f s)", what, a.stallMs, a.frontSec);
        ok(a.dropped == 0 && a.stallMs >= 1400, b);
    }
}

int main() {
    depthTable();
    const double utc0 = baseUtc();

    std::printf("\n── a 40 m Band VFO, the worker held up 1.5 s just before the 15 s slot boundary (16 GB: a 2 s queue) ──\n");
    const StallRun a = runOne("spots-band", 1500, 16384, "band");
    check(a, "Band", utc0, true);
    bool said = false; for (const auto& l : a.logs) if (l.find("the front end was held up") != std::string::npos) { said = true; std::printf("    log: %s\n", l.c_str()); break; }
    ok(said, "the stall is said in the log, stage by stage");

    std::printf("\n── a single-frequency FT8 VFO (the AUDIO path: demodulator thread → DecoderHost::feed), the same stall ──\n");
    const StallRun f = runOne("ft8", 1500, 16384, "audio");
    check(f, "FT8 on audio", utc0, true);

    std::printf("\n── the old half second (a 4 GB box): the queue drops, the hole is bridged, the stamps stay the capture's ──\n");
    const StallRun o = runOne("spots-band", 1500, 4096, "small");
    char b[160]; std::snprintf(b, sizeof b, "queue %.1f s: %.2f s of IQ dropped behind the same stall", o.frontSec, o.dropped / 250000.0);
    ok(o.frontSec == 0.5 && o.dropped > 0, b);
    { int wrong = 0; for (const auto& h : o.heard) { const int64_t rel = h.utc - (int64_t)utc0; if (rel != 0 && rel != 15) ++wrong; }
      ok(wrong == 0 && !o.heard.empty(), "…and what it still decodes is in the right slots (" + std::to_string(o.heard.size()) + " spots)"); }

    std::printf("\n── a WEFAX chart's save off the decode thread (TapFinisher), and the front end's 0x0C never waits for it ──\n");
    {
        gallery::Store gs; gs.setDir(tmpDir("fax"));
        gallery::Meta m; m.kind = "wefax"; m.origin = "background"; m.freqHz = 3853100; m.mode = "usb"; m.decoder = "wefax"; m.station = "Pinneberg (DWD)";
        DecoderTapPtr t = bg::makeGalleryTap(gs, m, nullptr, nullptr, "", true);
        const uint32_t W = 1809, H = 2352;
        std::vector<uint8_t> fr(9 + W); std::mt19937 gg(3);
        const uint8_t p1[2] = { 0x04, 1 }, p3[2] = { 0x04, 3 }; t->frame(p1, 2); t->frame(p3, 2);
        for (uint32_t y = 0; y < H; ++y) {
            fr[0] = 1; fr[1] = y >> 24; fr[2] = y >> 16; fr[3] = y >> 8; fr[4] = y; fr[5] = 0; fr[6] = 0; fr[7] = W >> 8; fr[8] = W & 255;
            for (uint32_t x = 0; x < W; ++x) { const bool ink = ((x / 40 + y / 60) % 7 == 0) || ((x * 3 + y) % 211 < 3); fr[9 + x] = (uint8_t)(ink ? 20 + gg() % 30 : 225 + gg() % 30); }
            t->frame(fr.data(), fr.size());
        }
        const auto a0 = std::chrono::steady_clock::now();
        const uint8_t stop[1] = { 0x03 }; t->frame(stop, 1);   // ★ the stop tone: the save — on the decode thread, before
        const double endMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a0).count();
        const auto c0 = std::chrono::steady_clock::now();
        const uint8_t c[2] = { 0x0C, 1 }; t->frame(c, 2);
        const double noteMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
        const auto d0 = std::chrono::steady_clock::now();
        TapFinisher::shared().drain();
        const double saveMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - d0).count();
        std::snprintf(b, sizeof b, "the stop tone returns in %.1f ms and a 0x0C right after in %.1f ms; the 1809×2352 save ran off-thread (%.0f ms more)",
                      endMs, noteMs, saveMs);
        ok(endMs < 50 && noteMs < 20, b);
        ok(t->savedCount() == 1 && gs.listJson("wefax", 5).find("1809\xc3\x97" "2352") != std::string::npos, "…and the chart is in the gallery, whole");
    }

    std::printf("\n%d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
