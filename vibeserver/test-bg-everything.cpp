// test-bg-everything.cpp — DECODE EVERYTHING (TEST BUILD, branch rx888-everything, Stuart 2026-11-30): the plan, and
// what running it costs.
//
// Part 1 (always): the plan vibe_bg_everything.h writes for an RX888 (a locked range of 32.4 MS/s on 16.2 MHz) — every
// category present, nothing above 32.4 MHz, HFDL split into ≤ kMaxHfdlFreqs per VFO, the owner's own profiles kept
// byte for byte through parse/toJson with the tick on, the save refusing a hand-made HFDL stations VFO, and the switch
// not offered on a narrow lock or an unlocked radio.
//
// Part 2 (VIBE_EV_BENCH=<seconds>): the plan run through a REAL BgRunner exactly as the shim runs it on the RX888 —
// sharedFront (the radio's own bank hands it blocks: fftSizeForRate = 32768 points, 1318 blocks a second), 128 decoder
// slots (16 GB: the RAM ceiling), real decoders — in real time for N seconds on a synthetic capture (white noise ~40 dB
// under full scale with a carrier on every HFDL/DSC/NAVTEX/WEFAX/RTTY frequency). The bank's forward FFT is the RADIO's
// cost (bench-rx888 rx-front) and is NOT counted: the blocks are made once, before the clock starts, and cycled.
// Reports the process's CPU (getrusage) over the measured stretch and the runner's own per-VFO figures.
// ★ A quiet capture: the Band engines' activity gate decodes almost nothing on noise, so the Band figure is the floor —
//   a busy band costs what a listener's Band does (docs/v12/DIGITAL-SPOTS.md). Silent; bounded (~70 MB of blocks).
#include "vibe_bgdecode_ndb.h"
#include "vibe_bg_everything.h"
#include "vibe_avi_tx.h"   // ★ a synthetic HFDL burst (the test-hfdl modulator)

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <sys/resource.h>

using namespace vibe;
using cf32 = std::complex<float>;
static int fails = 0, passes = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); c ? passes++ : fails++; }

static constexpr double kRate = 32400000, kLock = 16200000;   // ★ the RX888's locked range at 64.8 MS/s ADC

static std::string tmpDir(const char* tag) {
    char t[256]; std::snprintf(t, sizeof t, "%s/bgev-%s-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp", tag);
    return mkdtemp(t) ? std::string(t) : std::string("/tmp");
}

static void planChecks() {
    std::printf("── the plan (RX888, 0–32.4 MHz) ──\n");
    std::string why;
    ok(bg::everything::offered(kRate, kLock, why), "offered on the RX888's lock");
    ok(!bg::everything::offered(kRate, 0, why) && !why.empty(), "not offered unlocked: " + why);
    ok(!bg::everything::offered(8000000, 6800000, why) && why.find("does not hold") != std::string::npos, "not offered on the Pi 500's 8 MS/s lock: " + why);
    const auto pl = bg::everything::build(kLock, kRate);
    std::map<std::string, int> dec, vfo;
    for (const auto& c : pl.cats) { dec[c.id] = c.decoders; vfo[c.id] = c.vfos; std::printf("    %-7s %3d decoder(s) in %2d VFO(s)  %s\n", c.id.c_str(), c.decoders, c.vfos, c.detail.c_str()); }
    std::printf("    total %d decoders in %d VFOs (= decoder slots)\n", pl.decoders(), pl.vfos());
    for (const auto& l : pl.left) std::printf("    left out: %s — %s\n", l.what.c_str(), l.why.c_str());
    ok(dec["dsc"] == 6, "DSC: all six MF/HF channels");
    ok(dec["navtex"] == 4, "NAVTEX: 424, 490, 518, 4209.5");
    ok(dec["band"] == 12, "Band skimmers: all twelve bands 2200 m – 10 m");
    ok(dec["hfdl"] >= 90, "HFDL: every listed frequency (" + std::to_string(dec["hfdl"]) + ")");
    ok(dec["wefax"] >= 60, "WEFAX: every station frequency in range (" + std::to_string(dec["wefax"]) + ")");
    ok(dec["rtty"] == 6 && dec["ndb"] == 1 && dec["sstv"] == 5, "DWD RTTY 6, NDB 1, SSTV 5");
    bool vhf = false, capOk = true, order = true;
    bg::installBandSpan();
    for (const auto& v : pl.profile.vfos) {
        if (v.hz > 32.4e6) vhf = true;
        for (double f : v.fax) if (f > 32.4e6) vhf = true;
        if (bg::isHfdlStations(v) && (v.fax.size() > bg::kMaxHfdlFreqs || v.fax.empty())) capOk = false;
        if (bg::isFaxStations(v) && (v.fax.size() > bg::kMaxFaxFreqs || v.fax.empty())) capOk = false;
        if (!bg::decoderDef(v.dec)) order = false;
    }
    ok(!vhf, "nothing above 32.4 MHz");
    ok(capOk, "HFDL ≤ 24 and WEFAX ≤ 8 frequencies a VFO");
    ok(order && pl.profile.vfos.front().dec == "dsc" && pl.profile.vfos.back().dec == "sstv", "every row a known decoder; DSC first, SSTV last (the shed order)");
    // ★ a VFO inside the window by the runner's own rule (place)
    bool inWin = true;
    for (const auto& v : pl.profile.vfos) {
        if (bg::isMultiStations(v) || bg::isNdbSkim(v)) continue;
        bg::BandSpan sp;
        const double at = bg::isBandSpots(v) && bg::bandSpan(v.hz, sp) ? sp.centreHz : v.hz;
        const double w = bg::isBandSpots(v) ? std::max(sp.centreHz - sp.loHz, sp.hiHz - sp.centreHz) : 0;
        if (std::fabs(at - kLock) + w > bg::halfWindowHz(kRate) + (w > 0 ? 3000 : 0)) inWin = false;
    }
    ok(inWin, "every VFO inside the locked window (the runner's rule)");

    std::printf("── the owner's setting ──\n");
    const std::string own = "{\"on\":true,\"waitMin\":5,\"profiles\":[{\"centre\":0,\"from\":\"00:00\",\"to\":\"00:00\",\"vfos\":[{\"hz\":7074000,\"mode\":\"usb\",\"dec\":\"spots-band\"}]}]}";
    bg::Config c; std::string err;
    ok(bg::parse(own, c, err) && !c.everything, "an older setting reads back with the tick off");
    ok(bg::toJson(c).find("everything") == std::string::npos, "…and saves back without it (byte for byte)");
    c.everything = true;
    const std::string with = bg::toJson(c);
    bg::Config d;
    ok(bg::parse(with, d, err) && d.everything && d.profiles.size() == 1 && d.profiles[0].vfos[0].hz == 7074000, "ticked: the owner's profile kept as it was");
    bg::Config off; off.everything = true; off.on = false;
    ok(bg::validate(off, kRate, err, 0, kLock), "ticked with background decoding itself off: the save accepts it");
    bg::Config hand; hand.on = true; bg::Profile p; bg::Vfo v; v.dec = "hfdl-stations"; v.fax = { 8977000 }; p.vfos.push_back(v); hand.profiles.push_back(p);
    ok(!bg::validate(hand, kRate, err, 0, kLock) && err.find("Decode everything") != std::string::npos, "a hand-made HFDL stations VFO is refused: " + err);
}

/** ★★★ b101 DECODE BY FAMILY (Stuart 12-02): the owner picks WHAT, the server makes the VFOs — selection → VFOs, the window
 *  clipping (an unlocked radio's chosen centre), single stations switched off, the setting's round trip, the page's query. */
static void familyChecks() {
    std::printf("── decode by family ──\n");
    namespace ev = bg::everything;
    const auto all = ev::build(kLock, kRate);
    ev::Select none; none.all = false;
    const auto empty = ev::build(kLock, kRate, none);
    ok(empty.vfos() == 0 && empty.decoders() == 0, "no family chosen: no VFOs");
    bool listed = true;
    for (const auto& c : empty.cats) if (c.items.empty() || c.chosen) listed = false;
    ok(listed && empty.cats.size() == ev::familyIds().size(), "…but every family still lists its stations (for the page)");
    ev::Select dsc; dsc.all = false; dsc.families = { "dsc", "hfdl" };
    const auto two = ev::build(kLock, kRate, dsc);
    int d = 0, h = 0, other = 0;
    for (const auto& c : two.cats) { if (c.id == "dsc") d = c.decoders; else if (c.id == "hfdl") h = c.decoders; else other += c.decoders; }
    int allH = 0; for (const auto& c : all.cats) if (c.id == "hfdl") allH = c.decoders;
    ok(d == 6 && h == allH && other == 0, "DSC + HFDL chosen: exactly those (" + std::to_string(d) + " + " + std::to_string(h) + ")");
    bool onlyThose = true;
    for (const auto& v : two.profile.vfos) if (v.dec != "dsc" && v.dec != "hfdl-stations") onlyThose = false;
    ok(onlyThose && two.vfos() < two.decoders(), "the server packs them: " + std::to_string(two.decoders()) + " decoders in " + std::to_string(two.vfos()) + " VFOs");
    // ★ a station switched off
    ev::Select sk = dsc; sk.skip = { "dsc:2187.5", "hfdl:21934" };
    const auto less = ev::build(kLock, kRate, sk);
    int d2 = 0, h2 = 0; bool offSeen = false;
    for (const auto& c : less.cats) { if (c.id == "dsc") d2 = c.decoders; if (c.id == "hfdl") h2 = c.decoders;
                                      for (const auto& it : c.items) if (it.key == "dsc:2187.5" && it.off && it.in) offSeen = true; }
    bool no2187 = true; for (const auto& v : less.profile.vfos) if (v.dec == "dsc" && std::fabs(v.hz - (2187500 - 1700)) < 1) no2187 = false;
    ok(d2 == 5 && h2 == allH - 1 && offSeen && no2187, "single stations switched off: DSC 2187.5 and HFDL 21934 gone, listed as off");
    // ★ an UNLOCKED radio's window: an RSP at 8 MS/s around 7 MHz
    ev::Select w; w.all = false; w.families = { "dsc", "navtex", "band", "wefax" };
    const auto win = ev::build(7000000, 8000000, w);
    bool inside = true, outsideListed = false, bandOk = false;
    for (const auto& v : win.profile.vfos) { if (v.hz > 0 && std::fabs(v.hz - 7e6) > bg::halfWindowHz(8e6) + 3000) inside = false;
                                             for (double f : v.fax) if (std::fabs(f - 7e6) > bg::halfWindowHz(8e6) + 3000) inside = false; }
    for (const auto& c : win.cats) for (const auto& it : c.items) {
        if (it.key == "dsc:16804.5" && !it.in) outsideListed = true;
        if (it.key == "band:40m" && it.in) bandOk = true;
    }
    ok(inside && outsideListed && bandOk && win.profile.centreHz == 7000000, "a chosen centre (7 MHz, 8 MS/s): only what fits, 40 m in, DSC 16804.5 'outside range'");
    // ★ the setting round trip, and an older one unchanged
    bg::Config c; std::string err;
    ok(bg::parse("{\"on\":true,\"waitMin\":5,\"families\":[\"dsc\",\"hfdl\",\"bogus\",\"dsc\"],\"skip\":[\"hfdl:21934\"],\"famCentre\":7000000,\"profiles\":[]}", c, err)
       && c.families.size() == 2 && c.skip.size() == 1 && c.famCentreHz == 7000000, "families read (unknown + duplicate dropped), skip, famCentre");
    bg::Config c2;
    ok(bg::parse(bg::toJson(c), c2, err) && c2.families == c.families && c2.skip == c.skip && c2.famCentreHz == 7000000, "…and written back the same");
    bg::Config old;
    ok(bg::parse("{\"on\":true,\"waitMin\":5,\"profiles\":[]}", old, err) && bg::toJson(old).find("families") == std::string::npos
       && bg::toJson(old).find("famCentre") == std::string::npos, "an older setting: no family keys appear");
    // ★ the page's query (GET /vibeserver/bgplan)
    const std::string q = ev::planFromQuery("GET /vibeserver/bgplan?centre=16200000&rate=32400000&fam=dsc%2Cnavtex&skip=navtex%3A424 HTTP/1.1");
    ok(q.find("\"wholeHf\":true") != std::string::npos && q.find("\"k\":\"navtex:424\",\"l\":\"NAVTEX 424 kHz\",\"in\":true,\"off\":true") != std::string::npos,
       "the query: families + an escaped skip, every item keyed");
    ok(q.find("\"decoders\":9,") != std::string::npos, "…DSC 6 + NAVTEX 3 = 9 decoders");
    ok(ev::planFromQuery("GET /vibeserver/bgplan?rate=1 HTTP/1.1").find("error") != std::string::npos, "no centre: refused in words");
}

/** ★★ The HFDL stations VFO DECODES: a real BgRunner (its own channeliser, 1.152 MS/s on 8.93 MHz), one VFO with four
 *  ground-station frequencies, and synthetic HFDL bursts (the test-hfdl modulator, 20 dB SNR) on one of them, interpolated
 *  up to the capture and put on that channel's carrier (dial + 1440 Hz) — fed in real time. The group decoder must report
 *  the messages, and the radio's aircraft table must hold the flight. */
static void hfdlDecodes() {
    std::printf("── an HFDL stations VFO decodes (one slice, four frequencies) ──\n");
    const double L = 160, fs = vibehfdl::kWorkRate * L, centre = 8930000;
    const double dial = 8942000;
    bg::BgRunner r;
    FileSlots slots("", [] { return 4; });
    bg::BgRunner::Params p;
    p.profileIdx = 0; p.sampleRate = fs; p.centreHz = centre; p.slots = &slots;
    { int n = 4096; while (n < 65536 && n < fs / 40.0) n <<= 1; p.fftSize = n; }   // ★ the shim's bgParams
    bg::Vfo v; v.hz = 0; v.mode = "usb"; v.dec = "hfdl-stations"; v.fax = { 8885000, 8927000, dial, 8977000 };
    p.profile.vfos.push_back(v);
    std::vector<std::string> logs; std::mutex lm;
    p.log = [&](const std::string& l) { std::lock_guard<std::mutex> lk(lm); logs.push_back(l); };
    setenv("VIBE_DSP_THREADS", "1", 1);
    r.start(p);
    ok(r.decodersRunning() == 1 && slots.inUse() == 1, "one VFO, one decoder slot for its four frequencies");
    // three bursts, each its own flight, 3 s of quiet between
    std::mt19937 rng(11);
    std::vector<cf32> base;
    const char* flights[3] = { "EVA101", "EVB202", "EVC303" };
    for (int b = 0; b < 3; ++b) {
        auto mp = vibeavitx::hfdlPerfMpdu(40 + b, 7, flights[b], 53.1 + b, -10.2);
        std::vector<cf32> sym, x;
        vibeavitx::hfdlSymbols(1, mp, sym);
        vibeavitx::hfdlModulate(sym, x, 0.0, 20.0, -99.0, 0, rng);
        base.insert(base.end(), x.begin(), x.end());
        base.insert(base.end(), (size_t)(vibehfdl::kWorkRate * 3), cf32(0, 0));   // ★ 3 s apart (back to back, one Demod holds the first)
    }
    base.insert(base.end(), (size_t)(vibehfdl::kWorkRate * 2), cf32(0, 0));   // ★ the decoder holds a burst until its longest end
    {   // ★ the reference: the same baseband straight into one Demod (what a single HFDL VFO's decoder hears)
        vibehfdl::Demod d(vibehfdl::kWorkRate); int n = 0;
        for (size_t o = 0; o < base.size(); o += 4096) d.feed(base.data() + o, int(std::min<size_t>(4096, base.size() - o)), [&](const vibehfdl::Message&) { ++n; });
        std::printf("    reference: one Demod on the baseband hears %d of 3\n", n);
    }
    const double w = 2 * M_PI * (dial + vibehfdl::kCarrierOffsetHz - centre) / fs;
    std::complex<double> ph(1, 0); const std::complex<double> rot = std::polar(1.0, w);
    std::mt19937 g(3); std::normal_distribution<float> nd(0, 0.002f);
    const size_t total = (size_t)((base.size() - 1) * L);
    const size_t chunk = (size_t)(fs / 50);   // 20 ms
    std::vector<cf32> out(chunk);
    const auto t0 = std::chrono::steady_clock::now();
    for (size_t o = 0; o < total; o += chunk) {
        const size_t n = std::min(chunk, total - o);
        for (size_t i = 0; i < n; ++i) {
            const double t = (double)(o + i) / L; const size_t k = (size_t)t; const float f = (float)(t - k);
            const cf32 s = base[k] * (1.0f - f) + base[std::min(k + 1, base.size() - 1)] * f;
            out[i] = s * cf32((float)ph.real(), (float)ph.imag()) + cf32(nd(g), nd(g));
            ph *= rot;
        }
        ph /= std::abs(ph);
        r.feedIq(out.data(), (int)n);
        const double due = (double)(o + n) / fs;   // ★ real time — the runner's queue holds half a second
        std::this_thread::sleep_until(t0 + std::chrono::duration<double>(due));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    const std::string sj = r.statusJson();
    const size_t q = sj.find("\"msgs\":");
    const long msgs = q == std::string::npos ? -1 : std::atol(sj.c_str() + q + 7);
    ok(msgs >= 3, "the group decoder reports the bursts (" + std::to_string(msgs) + " messages)");
    ok(sj.find("HFDL 8942 kHz") != std::string::npos && sj.find("\"state\":\"running\"") != std::string::npos, "its frequencies listed, running, on the admin line");
    const std::string aj = vibeavi::sharedTracker().json(vibeUtcNow());
    for (const char* f : flights) std::printf("    %s %s\n", f, aj.find(f) != std::string::npos ? "in the table" : "not heard");
    if (std::getenv("VIBE_EV_LOG")) std::printf("%s\n", aj.c_str());
    ok(aj.find("EVB202") != std::string::npos, "the flight is in the radio's aircraft table (the HFDL map)");
    ok(r.droppedSamples() == 0, "no IQ dropped");
    r.stop();
    ok(slots.inUse() == 0, "stopped — the slot is back");
}

static double cpuSec(double* sys = nullptr) {
    rusage u{}; getrusage(RUSAGE_SELF, &u);
    if (sys) *sys = u.ru_stime.tv_sec + u.ru_stime.tv_usec / 1e6;
    return u.ru_utime.tv_sec + u.ru_utime.tv_usec / 1e6 + u.ru_stime.tv_sec + u.ru_stime.tv_usec / 1e6;
}

static void bench(double seconds) {
    std::printf("── the plan running (real time, %.0f s measured) ──\n", seconds);
    const int fft = 32768;   // ★ fftSizeForRate(32.4 MS/s) — the shared bank's
    auto pl = bg::everything::build(kLock, kRate);
    // ★ VIBE_EV_ONLY=dsc,hfdl,…: only those categories' rows (each one's own cost)
    if (const char* only = std::getenv("VIBE_EV_ONLY")) {
        const std::string o = std::string(",") + only + ",";
        auto catOf = [](const bg::Vfo& v) -> std::string {
            if (v.dec == "dsc") return "dsc"; if (v.dec == "navtex") return "navtex"; if (v.dec == "spots-band") return "band";
            if (v.dec == "hfdl-stations") return "hfdl"; if (v.dec == "wefax-stations") return "wefax"; if (v.dec == "rtty-weather") return "rtty";
            if (v.dec == "ndb-skim") return "ndb"; return "sstv"; };
        std::vector<bg::Vfo> keep;
        for (const auto& v : pl.profile.vfos) if (o.find("," + catOf(v) + ",") != std::string::npos) keep.push_back(v);
        pl.profile.vfos = keep;
        std::printf("  only %s: %zu VFOs\n", only, keep.size());
    }
    // ★ the capture: noise + a carrier ~20 dB over it on every fixed frequency of the plan (each decoder's demodulator and
    //   detector sees signal, not silence), made into the bank's blocks once — never timed
    std::vector<double> car;
    for (const auto& v : pl.profile.vfos) { if (v.hz > 0) car.push_back(v.hz + 1500); for (double f : v.fax) car.push_back(f + 1000); }
    const int nBlocks = 256;
    vibedsp::Channelizer ch(fft);
    const int hop = ch.hop();
    std::vector<cf32> blocks; blocks.reserve((size_t)nBlocks * fft);
    {
        std::mt19937 g(7); std::normal_distribution<float> nd(0, 0.01f);
        std::vector<cf32> x((size_t)hop);
        // ★ each carrier a unit phasor turned by its own step every sample (renormalised once a block)
        std::vector<std::complex<double>> ph(car.size(), std::complex<double>(0.001, 0.0)), rot(car.size());
        for (size_t k = 0; k < car.size(); ++k) rot[k] = std::polar(1.0, 2 * M_PI * (car[k] - kLock) / kRate);
        long long made = 0;
        while ((int)(blocks.size() / fft) < nBlocks) {
            for (int i = 0; i < hop; ++i) x[(size_t)i] = cf32(nd(g), nd(g));
            for (size_t k = 0; k < car.size(); ++k) {
                std::complex<double> z = ph[k]; const std::complex<double> w = rot[k];
                for (int i = 0; i < hop; ++i) { x[(size_t)i] += cf32((float)z.real(), (float)z.imag()); z *= w; }
                ph[k] = z * (0.001 / std::abs(z));
            }
            ch.feed(x.data(), hop, [&](const cf32* bins, int n) { if ((int)(blocks.size() / fft) < nBlocks) blocks.insert(blocks.end(), bins, bins + n); });
            if (++made > nBlocks * 4) break;
        }
    }
    std::printf("  %d blocks of %d bins made (%.0f ms of capture, cycled); %zu carriers\n", (int)(blocks.size() / fft), fft, 1000.0 * nBlocks * hop / kRate, car.size());

    gallery::Store gs; gs.setDir(tmpDir("gal")); gs.setLimitBytes(200ull << 20);
    vibestations::Store st(nullptr, false);
    FileSlots slots("", [] { return 128; });
    bg::BgRunner r;
    bg::BgRunner::Params p;
    p.profileIdx = 0; p.profile = pl.profile; p.sampleRate = kRate; p.centreHz = kLock; p.fftSize = fft; p.sharedFront = true;
    p.slots = &slots; p.store = &gs; p.stations = &st; p.lat = 52.29; p.lon = -0.85;
    p.ndbMake = bg::makeNdbFeedFactory(&gs);
    std::mutex lm; std::vector<std::string> logs;
    p.log = [&](const std::string& l) { std::lock_guard<std::mutex> lk(lm); logs.push_back(l); };
    // ★ every multi-core server splits each RxPipeline's demodulator onto its own thread (vibe_thread_layout.h)
    setenv("VIBE_DSP_THREADS", "1", 1);
    r.start(p);
    std::printf("  started: %d decoders running, %d slots in use\n", r.decodersRunning(), slots.inUse());

    const double blockSec = hop / kRate;
    const auto t0 = std::chrono::steady_clock::now();
    const double warm = 10.0;
    double c0 = -1, s0 = 0; std::chrono::steady_clock::time_point m0;
    long long bi = 0;
    double lastStat = 0;
    for (;;) {
        const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (c0 < 0 && el >= warm) { c0 = cpuSec(&s0); m0 = std::chrono::steady_clock::now(); }
        if (el >= warm + seconds) break;
        if (el - lastStat >= 2.0) { lastStat = el; (void)r.statusJson(); }   // ★ the runner keeps a ~10 s CPU window from these
        // ★ real time: feed the blocks due by now (the radio's pace), then sleep a little
        while (bi * blockSec < el) {
            const cf32* b = blocks.data() + (size_t)(bi % nBlocks) * fft;
            r.feedBlock(b, fft, bi, NAN, false);
            ++bi;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - m0).count();
    double s1 = 0;
    const double used = cpuSec(&s1) - c0;
    const std::string sj = r.statusJson();
    std::printf("  process CPU over %.1f s: %.1f %% of one core (%.2f cores) — includes this bench's block hand-over (the shim's copy into the runner's queue)\n",
                wall, 100.0 * used / wall, used / wall);
    std::printf("  of which the kernel (system time: thread wake-ups, locks): %.1f %% of one core\n", 100.0 * (s1 - s0) / wall);
    std::printf("  dropped samples: %llu\n", (unsigned long long)r.droppedSamples());
    // ★ the runner's own figures per category (its accounting: each VFO's cut + demodulator + decoder)
    {
        std::map<std::string, double> cat;
        size_t at = sj.find("\"vfos\":[");
        double chanPct = 0;
        { const size_t q = sj.find("\"channelsCpuPct\":"); if (q != std::string::npos) chanPct = std::atof(sj.c_str() + q + 17); }
        while (at != std::string::npos) {
            const size_t d = sj.find("\"dec\":\"", at); if (d == std::string::npos) break;
            const size_t de = sj.find('"', d + 7);
            const std::string dec = sj.substr(d + 7, de - d - 7);
            const size_t c = sj.find("\"cpuPct\":", de); if (c == std::string::npos) break;
            cat[dec] += std::atof(sj.c_str() + c + 9);
            at = sj.find("{\"hz\":", c);
        }
        std::printf("  runner's own accounting (%% of one core): channels/shared %.1f", chanPct);
        for (const auto& kv : cat) std::printf(" · %s %.1f", kv.first.c_str(), kv.second);
        std::printf("\n");
    }
    int waiting = 0;
    { size_t q = 0; while ((q = sj.find("\"state\":\"paused\"", q)) != std::string::npos) { ++waiting; ++q; } }
    ok(waiting == 0, "every VFO decoding (none waiting for a slot) — " + std::to_string(waiting) + " paused");
    ok(r.droppedSamples() == 0, "no IQ dropped by the runner");
    r.stop();
    if (std::getenv("VIBE_EV_LOG")) for (const auto& l : logs) std::printf("    log: %s\n", l.c_str());
}

int main() {
    /* ★ b101 VIBE_EV_PLANQ="GET /vibeserver/bgplan?…": print the planner's answer to that request line and stop — the stub
     *  server behind scripts/test-setup-rx888-shots.mjs answers the Setup page's family plan with the REAL planner this way. */
    if (const char* q = std::getenv("VIBE_EV_PLANQ")) { std::printf("%s\n", bg::everything::planFromQuery(q).c_str()); return 0; }
    planChecks();
    familyChecks();
    hfdlDecodes();
    if (const char* e = std::getenv("VIBE_EV_BENCH")) bench(std::max(5.0, std::atof(e)));
    std::printf("\n%d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
