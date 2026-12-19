// test-bg-priority.cpp — BACKGROUND DECODING and the box's decoder SLOTS (Stuart, 2026-10-22): "background decoding gets a
// tier list drag the VFO's into order of priority, then the decoder slots are for real listeners as highest priority so a
// background decode will have to drop off until its free again".
//   · a SINGLE-radio server caps a profile at its decoder slots (refused at the save, in words);
//   · the box's priority list picks who gives way: the lowest-ranked running background VFO on the whole box, a tie to the
//     radio running the most; a dead process counts for nothing;
//   · a listener's claim on a full box gets a slot at once — exactly the lowest VFO pauses, the message it was in the
//     middle of is SAVED (partial), and it resumes when the slot frees, the highest-ranked paused one first;
//   · two radios (two runners, two registries, one slot directory — as two processes see it).
#include "vibe_bgdecode.h"
#include "vibe_thread.h"

#include <cerrno>
#if defined(__linux__) || defined(__ANDROID__)
#include <sys/resource.h>
#elif defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#endif

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <atomic>
#include <functional>
#include <string>
#include <mutex>
#include <thread>
#include <vector>

using namespace vibe;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }

static std::string tmpDir(const char* tag) {
    char t[256]; std::snprintf(t, sizeof t, "%s/bgdec-%s-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp", tag);
    return mkdtemp(t) ? std::string(t) : std::string("/tmp");
}

// ── signals ─────────────────────────────────────────────────────────────────────────────────────────────────────
// NAVTEX (CCIR 476 + SITOR-B FEC), the encoder test-navtex-fec.cpp uses (fldigi's create_fec).
static const char* NLT = "________________" "_______J___F_CK_" "_______W___Y_PQ_" "_____G___MX_V___"
                         "_______A___S_IU_" "___D_RE__N__ ___" "___Z_L___H__\n___" "_OB_T___\r_______";
static const char* NFG = "________________" "_______'___!_:(_" "_______2___6_01_" "_____&___./_;___"
                         "_______-___\x07_87_" "___$_43__,__ ___" "___\"_)___#__\n___" "_9?_5___\r_______";
static const uint8_t NLTRS = 0x5A, NFIGS = 0x36, ALPHA = 0x0F, REP = 0x66, CHAR32 = 0x6A;
static int nfind(const char* t, char c) { for (int i = 0; i < 128; i++) if (t[i] == c && c != '_') return i; return -1; }
static std::vector<uint8_t> navEncode(const std::string& text) {
    std::vector<uint8_t> v{NLTRS}; bool fig = false;
    for (char c : text) {
        const int l = nfind(NLT, c), f = nfind(NFG, c);
        if (c == ' ' || c == '\r' || c == '\n') v.push_back((uint8_t)l);
        else if (l >= 0 && !fig) v.push_back((uint8_t)l);
        else if (f >= 0 && fig) v.push_back((uint8_t)f);
        else if (f >= 0) { v.push_back(NFIGS); v.push_back((uint8_t)f); fig = true; }
        else { v.push_back(NLTRS); v.push_back((uint8_t)l); fig = false; }
    }
    return v;
}
/** The bit stream of a whole NAVTEX transmission: phasing, the message with FEC, phasing after. +1 = mark. */
static std::vector<int> navBits(const std::string& text) {
    const auto c = navEncode(text);
    std::vector<uint8_t> s;
    for (int i = 0; i < 40; i++) { s.push_back(REP); s.push_back(ALPHA); }
    for (size_t i = 0; i < c.size(); i++) { s.push_back(c[i]); s.push_back(i >= 2 ? c[i - 2] : ALPHA); }
    s.push_back(CHAR32); s.push_back(c[c.size() - 2]); s.push_back(CHAR32); s.push_back(c.back());
    for (int i = 0; i < 40; i++) { s.push_back(REP); s.push_back(ALPHA); }
    std::vector<int> b;
    for (uint8_t w : s) for (int i = 0; i < 7; i++) b.push_back((w >> i & 1) ? 1 : -1);
    return b;
}
// ── 8. listeners first, background in its own order (Stuart, 2026-10-22) ────────────────────────────────────────
static int countRunning(const std::string& dir, const std::string& id) {
    int n = 0; for (auto& e : bg::BgRegistry::all(dir)) if (e.id == id && e.running) ++n; return n;
}
static bool runningRank(const std::string& dir, const std::string& id, int rank) {
    for (auto& e : bg::BgRegistry::all(dir)) if (e.id == id && e.rank == rank) return e.running; return false;
}
static bool waitFor(const std::function<bool()>& f, int ms) { for (int t = 0; t < ms; t += 50) { if (f()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(50)); } return f(); }
static void priority() {
    std::printf("── a single-radio server: a profile is capped at the decoder slots ──\n");
    bg::Config c; c.on = true; bg::Profile p; p.centreHz = 500000;
    for (int i = 0; i < 9; i++) p.vfos.push_back(bg::Vfo{ 490000.0 + i * 3000, "usb", "navtex" });
    c.profiles = { p };
    std::string err;
    ok(!bg::validate(c, 768000, err, 8) && err.find("Profile 1 has 9 VFOs") != std::string::npos && err.find("can run 8 decoders at once") != std::string::npos,
       "★ 9 VFOs on a single-radio server with 8 slots: refused, in words: " + err);
    ok(bg::validate(c, 768000, err, 0), "...and allowed on a multi-radio server (background takes what is free)");

    std::printf("── the box's priority list: who gives way ──\n");
    {
        const std::string dir = tmpDir("reg");
        bg::BgRegistry a, b; a.open(dir, "A"); b.open(dir, "B");
        a.publish({ {1, true}, {2, true} });
        b.publish({ {1, true}, {2, true}, {3, false} });
        ok(bg::BgRegistry::victim(dir) == "A" || bg::BgRegistry::victim(dir) == "B", "a tie on rank (2 and 2), equal counts: one of them");
        b.publish({ {1, true}, {2, true}, {3, true} });
        int r = 0;
        ok(bg::BgRegistry::victim(dir, &r) == "B" && r == 3, "★ the lowest-ranked running VFO box-wide: B's rank 3");
        a.publish({ {1, true}, {2, true} }); b.publish({ {1, true}, {2, true}, {3, false} });
        b.publish({ {1, true}, {2, true}, {3, false}, {4, false} });
        a.publish({ {1, true}, {2, false} });
        // tie on rank 2? A's lowest running is 1, B's is 2 → B
        ok(bg::BgRegistry::victim(dir) == "B", "lowest running rank wins over a paused one");
        a.publish({ {2, true} }); b.publish({ {1, true}, {2, true} });
        ok(bg::BgRegistry::victim(dir) == "B", "★ a tie on rank 2: the radio running MORE background decoders gives way (B, 2 vs 1)");
        ok(bg::BgRegistry::bestPaused(dir) == 0, "nobody paused");
        b.close();
        ok(bg::BgRegistry::victim(dir) == "A", "a radio whose process has gone counts for nothing");
    }

    std::printf("── a listener on another radio: the lowest VFO pauses, its message is kept, it comes back ──\n");
    {
        const std::string dir = tmpDir("prio");
        gallery::Store s; s.setDir(tmpDir("prio-gal"));
        FileSlots slotsA(dir, [] { return 3; }), lis(dir, [] { return 3; });
        bg::BgRegistry regA; regA.open(dir, "A");
        const double fs = 250000, centre = 500000;
        bg::BgRunner r;
        bg::BgRunner::Params p;
        p.profileIdx = 0; p.sampleRate = fs; p.centreHz = centre; p.fftSize = 8192; p.slots = &slotsA; p.store = &s; p.registry = &regA;
        p.profile.centreHz = centre;
        p.profile.vfos = { bg::Vfo{489500, "usb", "navtex"}, bg::Vfo{518500, "lsb", "navtex"}, bg::Vfo{517500, "usb", "navtex"} };
        std::vector<std::string> logs; std::mutex lm;
        p.log = [&](const std::string& t) { std::lock_guard<std::mutex> lk(lm); logs.push_back(t); };
        auto logged = [&](const std::string& k) { std::lock_guard<std::mutex> lk(lm); for (auto& l : logs) if (l.find(k) != std::string::npos) return true; return false; };
        r.start(p);
        ok(slotsA.inUse() == 3 && countRunning(dir, "A") == 3, "3 VFOs take all 3 slots");
        // half a NAVTEX message, heard by VFOs 2 and 3
        const auto bits = navBits("ZCZC GB98\r\nGALE WARNING STORM AUSTEN WIND SOUTHWEST SEVERE GALE NINE LATER\r\nNNNN\r\n");
        const double spb = fs / 100.0; std::vector<vibedsp::cf32> iq; double ph = 0, acc = 0; size_t made = 0;
        auto emit = [&](double rf, double samples) {
            acc += samples; const size_t k = (size_t)std::lround(acc);
            for (; made < k; made++) {
                ph += 2 * M_PI * (rf - centre) / fs; if (ph > M_PI) ph -= 2 * M_PI;
                iq.push_back(vibedsp::cf32((float)(0.1 * std::cos(ph)), (float)(0.1 * std::sin(ph))));
                if (iq.size() == 16384) { r.feedIq(iq.data(), (int)iq.size()); iq.clear(); std::this_thread::sleep_for(std::chrono::microseconds(300)); }
            }
        };
        emit(518000 + 85, fs);
        for (size_t i = 0; i < bits.size() * 3 / 4; i++) emit(518000 + (bits[i] > 0 ? 85 : -85), spb);
        if (!iq.empty()) { r.feedIq(iq.data(), (int)iq.size()); iq.clear(); }
        std::this_thread::sleep_for(std::chrono::milliseconds(800));
        ok(lis.claim() < 0, "the box is full: a listener's plain claim is refused");
        const auto t0 = std::chrono::steady_clock::now();
        const bool room = bg::BgRegistry::makeRoomForListener(lis, dir);
        const int tok = room ? lis.claim() : -1;
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        ok(tok >= 0, "★ ...but asking background to make room gets the listener a slot (in " + std::to_string((int)ms) + " ms)");
        ok(ms < 1500, "...without a user-visible wait");
        ok(runningRank(dir, "A", 1) && runningRank(dir, "A", 2) && !runningRank(dir, "A", 3), "★ exactly the LOWEST-ranked VFO (3) paused; 1 and 2 run on");
        ok(logged("VFO 3 (517.5 kHz NAVTEX) paused \xe2\x80\x94 a listener needed a decoder slot"), "logged: VFO 3 (517.5 kHz NAVTEX) paused — a listener needed a decoder slot");
        const std::string list = s.listJson("navtex", 10);
        ok(list.find("\"hz\":517500") != std::string::npos && list.find("\"partial\":true") != std::string::npos,
           "★ the message VFO 3 was in the middle of is SAVED, marked partial: " + list.substr(0, 160));
        ok(list.find("\"hz\":518500") == std::string::npos, "...VFO 2, still running, has not cut its message short");
        lis.release(tok);
        ok(waitFor([&] { return runningRank(dir, "A", 3); }, 5000), "★ the listener's decoder stops: VFO 3 resumes within 5 s");
        ok(logged("VFO 3 (517.5 kHz NAVTEX) resumed"), "logged: …resumed");
        r.stop();
        ok(slotsA.inUse() == 0, "stopped: every slot back");
    }

    std::printf("── two radios: the lowest rank on the BOX gives way, the highest paused comes back first ──\n");
    {
        const std::string dir = tmpDir("prio2");
        FileSlots sa(dir, [] { return 5; }), sb(dir, [] { return 5; }), lis(dir, [] { return 5; });
        bg::BgRegistry ra, rb; ra.open(dir, "A"); rb.open(dir, "B");
        auto params = [&](FileSlots* sl, bg::BgRegistry* rg, int n) {
            bg::BgRunner::Params p; p.sampleRate = 250000; p.centreHz = 500000; p.fftSize = 8192; p.slots = sl; p.registry = rg;
            p.profile.centreHz = 500000;
            for (int i = 0; i < n; i++) p.profile.vfos.push_back(bg::Vfo{ 490000.0 + i * 5000, "usb", "navtex" });
            return p;
        };
        bg::BgRunner A, B;
        A.start(params(&sa, &ra, 2));
        B.start(params(&sb, &rb, 3));
        ok(sa.inUse() == 5 && countRunning(dir, "A") == 2 && countRunning(dir, "B") == 3, "A runs 2, B runs 3: the box's 5 slots are full");
        int t1 = -1, t2 = -1;
        if (bg::BgRegistry::makeRoomForListener(lis, dir)) t1 = lis.claim();
        ok(t1 >= 0 && !runningRank(dir, "B", 3) && countRunning(dir, "A") == 2, "★ a listener: B's rank 3 — the lowest on the box — pauses; A untouched");
        if (bg::BgRegistry::makeRoomForListener(lis, dir)) t2 = lis.claim();
        ok(t2 >= 0 && countRunning(dir, "A") + countRunning(dir, "B") == 3, "a second listener: one more rank-2 VFO pauses (a tie: either radio)");
        lis.release(t1);
        ok(waitFor([&] { return countRunning(dir, "A") + countRunning(dir, "B") == 4; }, 5000), "a slot frees: one VFO resumes");
        ok(bg::BgRegistry::bestPaused(dir) == 3, "★ ...the rank-2 one first — what still waits is rank 3");
        lis.release(t2);
        ok(waitFor([&] { return countRunning(dir, "A") + countRunning(dir, "B") == 5; }, 5000), "the last slot frees: all 5 run again");
        A.stop(); B.stop();
        ok(lis.inUse() == 0, "stopped: every slot back");
    }
}

// ── in range while a listener is on; a locked radio's user slots ────────────────────────────────────────────────
static void inRange() {
    std::printf("── the radio moves under background decoding: re-cut, not rebuilt; out of the window pauses ──\n");
    const std::string dir = tmpDir("win");
    FileSlots sl(dir, [] { return 8; });
    bg::BgRegistry reg; reg.open(dir, "W");
    std::vector<std::string> logs; std::mutex lm;
    auto logged = [&](const std::string& k) { std::lock_guard<std::mutex> lk(lm); for (auto& l : logs) if (l.find(k) != std::string::npos) return true; return false; };
    std::atomic<int> budget{ 1 << 20 };
    bg::BgRunner r;
    bg::BgRunner::Params p; p.sampleRate = 250000; p.centreHz = 500000; p.fftSize = 8192; p.slots = &sl; p.registry = &reg;
    p.profile.centreHz = 500000;
    p.profile.vfos = { bg::Vfo{489500, "usb", "navtex"}, bg::Vfo{517500, "usb", "navtex"}, bg::Vfo{610000, "usb", "navtex"} };
    p.log = [&](const std::string& t) { std::lock_guard<std::mutex> lk(lm); logs.push_back(t); };
    p.channelBudget = [&] { return budget.load(); };
    p.listenerOn = true;
    r.start(p);
    ok(r.inWindowCount() == 2 && r.decodersRunning() == 2, "centre 500 kHz at 250 kS/s: 489.5 and 517.5 in the window and running; 610 is not");
    ok(logged("(2 inside the radio's window) \xe2\x80\x94 with a listener on"), "...and the log says so");
    r.retarget(650000, 0, true);
    ok(r.inWindowCount() == 1 && r.decodersRunning() == 0, "★ the listener's dial moves the radio to 650 kHz: both leave the window and pause (610 is now in)");
    ok(logged("left the radio's window"), "logged: …paused — left the radio's window");
    r.slotTickForTest();
    ok(waitFor([&] { return r.decodersRunning() == 1; }, 4000), "...and 610, now in the window, starts");
    r.retarget(500000, 0, true);
    ok(r.inWindowCount() == 2, "back to 500 kHz: 489.5 and 517.5 are in the window again");
    ok(waitFor([&] { r.slotTickForTest(); return r.decodersRunning() == 2; }, 6000), "★ ...and resume (one per tick)");
    std::printf("── a locked radio's user slots: background takes only the FREE ones ──\n");
    budget.store(1);
    r.slotTickForTest();
    ok(r.decodersRunning() == 1 && logged("a listener took this radio's last user slot"), "★ budget 1: the lowest VFO gives up its channel, at once");
    budget.store(2);
    ok(waitFor([&] { r.slotTickForTest(); return r.decodersRunning() == 2; }, 6000), "a listener leaves (budget 2): it comes back");
    r.stop();
    ok(sl.inUse() == 0, "stopped: every slot back");
}

// ── ★★ a picture part-way through is not the first to give way (2026-11-22) ────────────────────────────────────
static void midChart() {
    std::printf("── the registry: a VFO mid-picture is passed over while an idle one runs ──\n");
    {
        const std::string dir = tmpDir("busy");
        bg::BgRegistry a, b; a.open(dir, "A"); b.open(dir, "B");
        a.publishState(std::vector<bg::BgRegistry::Pub>{ {1, true, false}, {2, true, true} });   // A's rank 2 is mid-chart
        b.publishState(std::vector<bg::BgRegistry::Pub>{ {1, true, false} });
        int r = 0;
        ok(bg::BgRegistry::victim(dir, &r) == "A" && r == 1, "★ A's rank 2 is mid-chart: the lowest IDLE one gives way (rank 1, A has more running)");
        a.publishState(std::vector<bg::BgRegistry::Pub>{ {1, false, false}, {2, true, true} });
        b.publishState(std::vector<bg::BgRegistry::Pub>{ {1, false, false} });
        ok(bg::BgRegistry::victim(dir, &r) == "A" && r == 2, "...and when every running VFO is mid-picture, the lowest of them goes");
        a.publish({ {1, true}, {2, true} });   // the two-field form (an older process) reads as not busy
        ok(bg::BgRegistry::victim(dir, &r) == "A" && r == 2, "an older process's \"<rank> <running>\" lines read as idle");
    }
    std::printf("── a runner: a listener pauses the idle VFO, not the WEFAX VFO part-way through a chart ──\n");
    const std::string dir = tmpDir("midchart");
    gallery::Store s; s.setDir(tmpDir("midchart-gal"));
    FileSlots sl(dir, [] { return 2; }), lis(dir, [] { return 2; });
    bg::BgRegistry reg; reg.open(dir, "M");
    const double fs = 250000, centre = 4600000;
    bg::BgRunner r;
    bg::BgRunner::Params p;
    p.sampleRate = fs; p.centreHz = centre; p.fftSize = 8192; p.slots = &sl; p.store = &s; p.registry = &reg;
    p.profile.centreHz = centre;
    p.profile.vfos = { bg::Vfo{4582000, "usb", "rtty-weather"}, bg::Vfo{4608100, "usb", "wefax"} };
    std::vector<std::string> logs; std::mutex lm;
    p.log = [&](const std::string& t) { std::lock_guard<std::mutex> lk(lm); logs.push_back(t); };
    auto logged = [&](const std::string& k) { std::lock_guard<std::mutex> lk(lm); for (auto& l : logs) if (l.find(k) != std::string::npos) return true; return false; };
    r.start(p);
    ok(r.decodersRunning() == 2 && sl.inUse() == 2, "RTTY (rank 1) and WEFAX (rank 2) take both slots");
    // the WEFAX carrier 4610.0 kHz: black 1500 Hz / white 2300 Hz above the 4608.1 dial — a start tone, then phasing
    std::vector<vibedsp::cf32> iq; double ph = 0;
    auto audioHz = [](double g) { return 1500.0 + 800.0 * g; };
    auto put = [&](double g) {
        ph += 2 * M_PI * (4608100.0 + audioHz(g) - centre) / fs; if (ph > M_PI) ph -= 2 * M_PI;
        iq.push_back(vibedsp::cf32((float)(0.05 * std::cos(ph)), (float)(0.05 * std::sin(ph))));
        if (iq.size() == 8192) {
            while (r.queuedForTest() > 60000) std::this_thread::sleep_for(std::chrono::milliseconds(2));
            r.feedIq(iq.data(), (int)iq.size()); iq.clear();
        }
    };
    const int spl = (int)(fs / 2);   // 120 LPM
    for (int k = 0; k < 12 * spl; k++) put((((long)k * 600) / (long)fs) & 1 ? 1.0 : 0.0);    // 6 s of start tone (300 Hz)
    for (int l = 0; l < 30; l++) for (int i = 0; i < spl; i++) put(i >= spl / 2 && i < spl / 2 + spl / 20 ? 1.0 : 0.0);   // phasing
    for (int l = 0; l < 120; l++) for (int i = 0; i < spl; i++) put(((i / 900) & 1) ? 0.85 : 0.15);   // the chart begins
    if (!iq.empty()) { r.feedIq(iq.data(), (int)iq.size()); iq.clear(); }
    ok(waitFor([&] { r.slotTickForTest(); for (auto& e : bg::BgRegistry::all(dir)) if (e.rank == 2 && e.busy) return true; return false; }, 15000),
       "★ the WEFAX VFO heard its start tone: published as part-way through a chart");
    waitFor([&] { return r.queuedForTest() == 0; }, 10000);
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));   // ★ its decoder catches up with the chart's lines
    int t1 = -1;
    if (bg::BgRegistry::makeRoomForListener(lis, dir)) t1 = lis.claim();
    ok(t1 >= 0 && runningRank(dir, "M", 2) && !runningRank(dir, "M", 1),
       "★ a listener: the IDLE RTTY VFO (rank 1) gives way — the WEFAX VFO, mid-chart, decodes on");
    ok(logged("VFO 1 (4582.0 kHz RTTY 50 Bd 450 Hz (weather)) paused"), "logged: VFO 1 … paused");
    int t2 = -1;
    if (bg::BgRegistry::makeRoomForListener(lis, dir)) t2 = lis.claim();
    ok(t2 >= 0 && !runningRank(dir, "M", 2), "a second listener: only the mid-chart VFO is left running, so it goes");
    TapFinisher::shared().drain();   // ★★★ b101-bg-stall a background chart is written off the pausing thread (TapFinisher)
    const std::string wl = s.listJson("wefax", 10);
    ok(wl.find("\"partial\":true") != std::string::npos && wl.find("\"hz\":4608100") != std::string::npos,
       "...and its chart so far is saved, partial: " + wl.substr(0, 160));
    if (t1 >= 0) lis.release(t1);
    if (t2 >= 0) lis.release(t2);
    r.stop();
    ok(sl.inUse() == 0, "stopped: every slot back");
}

// ── 9. the back seat (beta92, Pi 500 V4L 2026-11-23): background decoding never delays the listener's chain ────────
static void backSeat() {
    std::printf("── the back seat: background threads at the lowest rung, the DSP thread never waits on them ──\n");
    {   // ★ the rung itself, read back from the thread
        int got = -999; std::string what;
        std::thread([&] {
            vibeBackgroundThread("vibe-bgtest");
#if defined(__linux__) || defined(__ANDROID__)
            errno = 0; got = getpriority(PRIO_PROCESS, 0); what = "nice " + std::to_string(got);
#elif defined(__APPLE__)
            qos_class_t q = QOS_CLASS_UNSPECIFIED; int rel = 0; pthread_get_qos_class_np(pthread_self(), &q, &rel);
            got = (q == QOS_CLASS_USER_INITIATED && rel == -15) ? 19 : -1;   // ★ 12-08 P-core eligible, lowest within what = "QoS " + std::to_string((int)q) + " rel " + std::to_string(rel);
#else
            got = 19; what = "(no priorities on this platform)";
#endif
        }).join();
        ok(got == 19, "★★★ vibeBackgroundThread: the lowest rung (" + what + ") — below the decoders' 10 and bulk HTTP's 15");
    }
    {   // ★ a background pipeline's workers are NAMED for the background rung; a listener's are not
        static std::mutex nm; static std::vector<std::string> names;
        auto prev = vibedsp::RxPipeline::workerInit();
        vibedsp::RxPipeline::workerInit() = [](const char* n) { std::lock_guard<std::mutex> lk(nm); names.push_back(n); };
        setenv("VIBE_DSP_THREADS", "1", 1);
        vibedsp::RxPipeline bgRx, lisRx;
        vibedsp::RxPipeline::Callbacks cb{};
        cb.audio = [](void*, const float*, int, int, int) {};
        bgRx.setBackground(true);
        bgRx.start(48000, 1024, 10.0, 48000, cb);
        lisRx.start(48000, 1024, 10.0, 48000, cb);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        bgRx.stop(); lisRx.stop();
        vibedsp::RxPipeline::workerInit() = prev;
        bool bgd = false, lis = false;
        { std::lock_guard<std::mutex> lk(nm); for (auto& n : names) { if (n == "vibe-bgdemod") bgd = true; if (n == "vibe-demod") lis = true; } }
        ok(bgd, "★★★ a background VFO's demodulator thread is vibe-bgdemod (the host ranks it background — it was vibe-demod, AUDIO, -19)");
        ok(lis, "...and a listener's is still vibe-demod (the audio rung)");
    }
    {   // ★ feedIq while the worker holds its queue: returns at once; b94 — the chunks are HELD on the DSP thread's side and
        //   handed over, in order, with the next chunk that finds the queue free (they used to be dropped: hundreds of tiny
        //   holes a minute on the Pi 500's RSP1B smeared every Band slice — FT8/JS8/WSPR decoded nothing on 40 m and 30 m)
        const std::string dir = tmpDir("seat");
        FileSlots sl(dir, [] { return 8; });
        bg::BgRegistry reg; reg.open(dir, "S");
        bg::BgRunner r;
        bg::BgRunner::Params p; p.sampleRate = 250000; p.centreHz = 500000; p.fftSize = 8192; p.slots = &sl; p.registry = &reg;
        p.profile.centreHz = 500000;
        p.profile.vfos = { bg::Vfo{489500, "usb", "navtex"} };
        p.log = [](const std::string&) {};
        r.start(p);
        std::vector<vibedsp::cf32> blk(8000, vibedsp::cf32{0.01f, 0.0f});
        const uint64_t d0 = r.droppedSamples(), b0 = r.busyDrops();
        double worstMs = 0;
        {
            auto held = r.holdQueueForTest();          // ★ the worker, preempted in the instant it pops a chunk
            for (int i = 0; i < 6; i++) {             // ★ 48 000 samples: inside the hold's 0.25 s at 250 kS/s
                const auto t0 = std::chrono::steady_clock::now();
                r.feedIq(blk.data(), (int)blk.size());
                worstMs = std::max(worstMs, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            }
        }
        ok(worstMs < 5.0, "★★★ the DSP thread's feed never waited on the held queue (worst " + std::to_string(worstMs) + " ms for 6 chunks)");
        ok(r.busyHeld() == 6 && r.heldForTest() == 6 && r.busyDrops() - b0 == 0 && r.droppedSamples() - d0 == 0,
           "★★★ b94: those chunks were HELD, not dropped (" + std::to_string(r.busyHeld()) + " held, " + std::to_string(r.busyDrops() - b0)
           + " dropped, " + std::to_string(r.droppedSamples() - d0) + " samples lost)");
        // ★ 12-19 the worker was blocked on that lock: let it take its turn first. Feeding in the same instant raced it — it
        //   won now and then, the chunk was (rightly) held for the next one, and this read as a failure.
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        r.feedIq(blk.data(), (int)blk.size());
        ok(r.heldForTest() == 0, "...and handed over with the next chunk once the queue is free");
        ok(waitFor([&] { return r.queuedForTest() == 0; }, 3000) && r.droppedSamples() - d0 == 0, "...and taken as normal, nothing lost");
        {   // ★ held for longer than kHeldSec: the oldest held chunks go (counted, bridged) — the hold is bounded
            const uint64_t d1 = r.droppedSamples(), b1 = r.busyDrops();
            auto held = r.holdQueueForTest();
            for (int i = 0; i < 40; i++) r.feedIq(blk.data(), (int)blk.size());   // 320 000 samples, 1.28 s at 250 kS/s
            const size_t keep = r.heldForTest();
            ok(keep * 8000 <= (size_t)(250000 * bg::BgRunner::kHeldSec) + 8000 && r.busyDrops() - b1 == 40 - keep
               && r.droppedSamples() - d1 == (40 - keep) * 8000,
               "★ the hold is bounded at " + std::to_string(bg::BgRunner::kHeldSec) + " s: " + std::to_string(keep) + " chunks held, "
               + std::to_string(r.busyDrops() - b1) + " oldest dropped and counted");
        }
        r.stop();
    }
}


// ── ★★★ V12 2026-11-24: easing off for listeners — the runner's side (vibe_bg_ease.h; the governor: test-bg-ease.cpp) ──
static void eased() {
    std::printf("── easing for listeners: pictures, then text, DSC/NAVTEX last; given back when the listener goes ──\n");
    const std::string dir = tmpDir("ease");
    FileSlots slots(dir, [] { return 8; });
    bg::BgRegistry reg; reg.open(dir, "E");
    bg::BgRunner r;
    bg::BgRunner::Params p;
    p.sampleRate = 250000; p.centreHz = 500000; p.fftSize = 8192; p.slots = &slots; p.registry = &reg;
    p.profile.centreHz = 500000; p.listenerOn = true;
    p.profile.vfos = { bg::Vfo{490000, "usb", "navtex"}, bg::Vfo{505000, "usb", "rtty-weather"}, bg::Vfo{512000, "usb", "wefax"},
                       bg::Vfo{518000, "usb", "navtex"} };
    std::vector<std::string> logs; std::mutex lm;
    p.log = [&](const std::string& t) { std::lock_guard<std::mutex> lk(lm); logs.push_back(t); };
    auto logged = [&](const std::string& k) { std::lock_guard<std::mutex> lk(lm); for (auto& l : logs) if (l.find(k) != std::string::npos) return true; return false; };
    r.start(p);
    ok(r.decodersRunning() == 4, "4 VFOs running, a listener on");
    int64_t t = 0;
    auto tick = [&](double lag, bool on = true) {
        t += 2000;
        if (!on) r.retarget(500000, 0, false);
        bg::BgRunner::EaseInputs in; in.nowMs = t; in.listenerLag = lag; in.listenerHz = 505000; in.machineBusyPct = 40; in.cores = 4;
        r.easeTick(in);
    };
    for (int i = 0; i < 10; i++) tick(0.1);
    ok(r.easeStepsForTest() == 0 && r.dropsExcused() && r.easeNote().empty(), "★ 20 s with a listener on, nothing lagging: nothing eased, drops excused");
    for (int i = 0; i < 6 && r.easeStepsForTest() == 0; i++) tick(0.8);
    ok(r.easeStepsForTest() == 1 && r.vfoEasedForTest(2) && !r.vfoDecodingForTest(2), "★ the listener's queue lagging: step 1 pauses the WEFAX VFO (pictures first)");
    ok(logged("eased for listeners, step 1 \xe2\x80\x94 VFO 3 (512.0 kHz WEFAX (120 LPM)) paused"), "logged in plain words");
    ok(r.easeNote() == "eased for listeners (1 of 4 paused)", "the health card's line: " + r.easeNote());
    bool inReg = false; for (auto& e : bg::BgRegistry::all(dir)) if (e.id == "E" && e.rank == 3) inReg = true;
    ok(!inReg, "★ an eased VFO is not 'waiting' in the box's registry (it would hold other radios' VFOs back)");
    r.slotTickForTest();
    ok(!r.vfoDecodingForTest(2), "...and the ordinary resume path leaves it alone, slots free or not");
    for (int i = 0; i < 6 && r.easeStepsForTest() == 1; i++) tick(0.8);
    ok(r.easeStepsForTest() == 2 && r.vfoEasedForTest(1), "still lagging: step 2 pauses RTTY weather (text)");
    for (int i = 0; i < 6 && r.easeStepsForTest() == 2; i++) tick(0.8);
    ok(r.easeStepsForTest() == 3 && r.vfoEasedForTest(3) && r.vfoDecodingForTest(0), "★ still lagging, only NAVTEX left: the LOWEST row (VFO 4) goes, VFO 1 runs on");
    ok(logged("a distress watch, paused LAST"), "...said so");
    tick(0.1, false);
    ok(r.easeStepsForTest() == 0 && !r.vfoEasedForTest(1) && !r.vfoEasedForTest(2) && !r.vfoEasedForTest(3), "★ the listener leaves: every step given back");
    ok(logged("all 3 eased step(s) given back"), "logged");
    for (int i = 0; i < 4; i++) r.slotTickForTest();
    ok(waitFor([&] { r.slotTickForTest(); return r.decodersRunning() == 4; }, 3000), "...and all 4 decode again");
    const std::string js = r.statusJson(",\"threads\":3");
    ok(js.find("\"ease\":{\"paused\":0,\"chips\":0") != std::string::npos && js.find(",\"threads\":3}") != std::string::npos, "the admin JSON carries the ease state and the caller's extra fields");
    r.stop();
    ok(slots.inUse() == 0, "stopped: every slot back");
}

// ── ★★★ beta94 nobody listening: background's extra slots over the box's limit, given back for a listener ──────────
static void fullCpu() {
    std::printf("── beta94: nobody listening — background takes slots over the box's limit; a listener gets one at once ──\n");
    const std::string dir = tmpDir("fullcpu");
    FileSlots sa(dir, [] { return 2; }), lis(dir, [] { return 2; });
    bg::BgRegistry reg; reg.open(dir, "F");
    auto live = std::make_shared<bg::fullcpu::Live>();
    bg::BgRunner r;
    bg::BgRunner::Params p;
    p.sampleRate = 250000; p.centreHz = 500000; p.fftSize = 8192; p.slots = &sa; p.registry = &reg; p.cpu = live;
    p.profile.centreHz = 500000;
    p.profile.vfos = { bg::Vfo{490000, "usb", "navtex"}, bg::Vfo{505000, "usb", "rtty-weather"}, bg::Vfo{512000, "usb", "wefax"},
                       bg::Vfo{518000, "usb", "navtex"} };
    std::vector<std::string> logs; std::mutex lm;
    p.log = [&](const std::string& t) { std::lock_guard<std::mutex> lk(lm); logs.push_back(t); };
    auto logged = [&](const std::string& k) { std::lock_guard<std::mutex> lk(lm); for (auto& l : logs) if (l.find(k) != std::string::npos) return true; return false; };
    r.start(p);
    ok(r.decodersRunning() == 2 && logged("VFO 3 (512.0 kHz WEFAX (120 LPM)) waiting \xe2\x80\x94 no decoder slot free (listeners come first)"),
       "today's budget: the box's 2 slots, the WEFAX VFO waits (listeners come first)");
    // nobody listening: 2 cores' worth → 2 extra slots
    bg::fullcpu::Budget b; b.full = true; b.cores = 2; b.share = 4; b.rttyWorkers = 2; b.extraSlots = 2; b.spare = 2.0;
    bg::fullcpu::Policy::store(*live, b);
    ok(waitFor([&] { r.slotTickForTest(); return r.decodersRunning() == 4; }, 3000), "★ nobody listening: the waiting VFOs take 2 slots OVER the limit — all 4 decode");
    ok(sa.inUse() == 4 && r.vfoDecodingForTest(2), "...the WEFAX VFO among them (box: 4 held of a limit of 2)");
    const std::string js = r.statusJson();
    ok(js.find("\"fullCpu\":{\"cores\":2,\"rttyWorkers\":2,\"extraSlots\":2}") != std::string::npos, "the admin JSON says what it may use");
    // a listener on another radio of the box: one slot needs THREE given back (4 held, limit 2)
    ok(lis.claim() < 0, "a listener's plain claim is refused (the box is over its limit)");
    const auto t0 = std::chrono::steady_clock::now();
    const bool room = bg::BgRegistry::makeRoomForListener(lis, dir);
    const int tok = room ? lis.claim() : -1;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    ok(tok >= 0 && ms < 1500, "★ ...but making room frees as many as the listener needs, at once (" + std::to_string((int)ms) + " ms)");
    ok(!r.vfoDecodingForTest(3) && !r.vfoDecodingForTest(2) && r.vfoDecodingForTest(0), "★ lowest first: VFO 4, then 3, then 2 — VFO 1 decodes on");
    lis.release(tok);
    // a listener joins THIS radio: today's budget again — the extras go back, the lowest first
    ok(waitFor([&] { r.slotTickForTest(); return r.decodersRunning() == 4; }, 5000), "the listener's decoder stops: nobody listening still — all 4 back");
    bg::fullcpu::Policy::store(*live, bg::fullcpu::Budget());
    for (int i = 0; i < 6; i++) r.slotTickForTest();
    ok(sa.inUse() == 2 && r.decodersRunning() == 2 && r.vfoDecodingForTest(0) && r.vfoDecodingForTest(1),
       "★ a listener joined: the 2 slots over the limit go back — the lowest VFOs (4, 3) pause, 1 and 2 decode on");
    ok(logged("paused \xe2\x80\x94 background back to the normal budget"), "logged in plain words");
    ok(r.statusJson().find("fullCpu") == std::string::npos, "the admin JSON no longer claims the whole machine");
    r.stop();
    ok(sa.inUse() == 0, "stopped: every slot back");

    std::printf("── beta94: makeRoomForListener's victims across radios ──\n");
    {
        const std::string d2 = tmpDir("victims");
        bg::BgRegistry a, bb; a.open(d2, "A"); bb.open(d2, "B");
        a.publishState({ {1, true, false}, {2, true, false}, {3, true, true} });
        bb.publishState({ {1, true, false}, {4, true, false} });
        const auto v = bg::BgRegistry::victims(d2, 3);
        ok(v.size() == 3 && v[0] == "B" && v[1] == "A" && v[2] == "A", "3 needed: B's rank 4, then A's rank 2 (A's rank 3 is mid-picture, passed over), then a rank-1 tie to the radio running more");
        ok(bg::BgRegistry::victims(d2, 9).size() == 5, "never more than are running");
    }
}

// ── ★★★ b97-cpu-budget: the FRONT END's drops are "behind" for the load ladder (the Pi 500's RSP1B, 2026-11-28) ─────────
/* The RSP1B's channeliser dropped 30-43 s of IQ a minute while its decoders read "light"; the ladder heard nothing and put
 * depth back to FULL. Now drops over 1.5 s/min (rolling 30 s) step depth down, one per LoadLadder::kStepSec, and keep it
 * down while they last; a quiet front end lets depth come back by the ordinary calm path. */
static void frontEnd() {
    std::printf("── b97: background front-end drops step DEPTH down (listener or not); depth stays down while they last ──\n");
    const std::string dir = tmpDir("front");
    FileSlots sl(dir, [] { return 8; });
    bg::BgRegistry reg; reg.open(dir, "R");
    bg::BgRunner r;
    bg::BgRunner::Params p; p.sampleRate = 250000; p.centreHz = 500000; p.fftSize = 8192; p.slots = &sl; p.registry = &reg;
    p.profile.centreHz = 500000;
    p.profile.vfos = { bg::Vfo{489500, "usb", "navtex"} };
    std::vector<std::string> logs; std::mutex lm;
    p.log = [&](const std::string& t) { std::lock_guard<std::mutex> lk(lm); logs.push_back(t); };
    auto logged = [&](const std::string& k) { std::lock_guard<std::mutex> lk(lm); for (auto& l : logs) if (l.find(k) != std::string::npos) return true; return false; };
    r.start(p);
    auto lad = r.ladderForTest();
    std::vector<vibedsp::cf32> blk(8000, vibedsp::cf32{0.01f, 0.0f});
    int64_t t = 0; double utc = 1.8e9;
    double busy = 100;
    auto tick = [&] { t += 2000; utc += 2.0; bg::BgRunner::EaseInputs in; in.nowMs = t; in.utc = utc; in.machineBusyPct = busy; in.cores = 4; r.easeTick(in); };
    for (int i = 0; i < 10; i++) tick();
    ok(lad->depth() == digi::LoadLadder::kFull && r.frontDropPerMin() < 0.01, "a front end that keeps up: depth stays FULL");
    // the front end falls behind: ~0.5 s of IQ dropped per 2 s tick (15 s a minute; the Pi 500 dropped 30-43)
    auto dropHalfSecond = [&] {
        auto held = r.holdQueueForTest();
        for (int i = 0; i < 24; i++) r.feedIq(blk.data(), (int)blk.size());   // 0.77 s offered, 0.25 s held: ~0.5 s dropped
    };
    int steps = 0;
    for (int i = 0; i < 40; i++) {               // 80 s
        dropHalfSecond();
        const int before = lad->depth();
        tick();
        if (lad->depth() > before) ++steps;
    }
    ok(r.frontDropPerMin() > 1.5, "the rate is measured: " + std::to_string(r.frontDropPerMin()) + " s a minute");
    ok(lad->depth() >= 4 && steps >= 4, "★★★ 80 s of front-end drops: depth stepped down " + std::to_string(steps) + " times (now "
       + digi::LoadLadder::name(lad->depth()) + "), one per FT8 slot — depth BEFORE any band");
    ok(logged("the channels fell behind the radio") && logged("decode depth reduced"), "...said in plain words");
    ok(r.decodersRunning() == 1, "★ no VFO paused for it: every band keeps decoding");
    for (int i = 0; i < 20; i++) tick();
    ok(r.frontDropPerMin() < 0.01, "the front end keeps up again (the window forgets the drops)");
    const int low = lad->depth();
    for (int i = 0; i < 20; i++) { tick(); lad->calm(utc, &r, 0); }
    ok(lad->depth() < low, "★ ...and depth comes back up once it is calm (" + std::string(digi::LoadLadder::name(lad->depth())) + ")");
    // ★★ live 11-28: drops with CPU to spare step nothing (less depth cannot cure them)
    {
        busy = 35;
        for (int i = 0; i < 20; i++) tick();
        const int d0 = lad->depth();
        for (int i = 0; i < 20; i++) { dropHalfSecond(); tick(); }
        ok(lad->depth() == d0, "★★ the same drops with the box 35 % busy: depth not stepped down");
        busy = 100;
    }
    dropHalfSecond(); tick();
    const int d2 = lad->depth();
    for (int i = 0; i < 20; i++) { dropHalfSecond(); tick(); lad->calm(utc, &r, 0); }
    ok(lad->depth() >= d2, "★ drops continuing: depth never comes back up while the front end is behind");
    r.stop();
}

// ── ★★★ b97-cpu-budget: ONE FRONT END PER RADIO — a shared bank's blocks, no second full-rate FFT ──────────────────
static void sharedFront() {
    std::printf("── b97: background decoding on a SHARED radio takes the radio's own blocks (no second channeliser) ──\n");
    const std::string dir = tmpDir("shfront");
    FileSlots sl(dir, [] { return 8; });
    bg::BgRegistry reg; reg.open(dir, "H");
    bg::BgRunner r;
    bg::BgRunner::Params p; p.sampleRate = 250000; p.centreHz = 500000; p.fftSize = 8192; p.slots = &sl; p.registry = &reg;
    p.sharedFront = true;
    p.profile.centreHz = 500000;
    p.profile.vfos = { bg::Vfo{489500, "usb", "navtex"}, bg::Vfo{505000, "usb", "rtty-weather"} };
    p.log = [](const std::string&) {};
    r.start(p);
    ok(r.sharedFront(), "the runner knows it is fed by the radio's bank");
    std::vector<vibedsp::cf32> iq(16384, vibedsp::cf32{0.01f, 0.0f});
    r.feedIq(iq.data(), (int)iq.size());
    ok(r.queuedForTest() == 0, "★ IQ is refused: it never transforms the full-rate stream itself");
    // the radio's own bank: one Channelizer, its blocks handed over as the DSP thread does
    vibedsp::Channelizer bank(8192);
    std::vector<vibedsp::cf32> tone(8192 * 40);
    for (size_t i = 0; i < tone.size(); ++i) { const double ph = 2 * M_PI * 5000.0 * (double)i / 250000.0; tone[i] = { (float)std::cos(ph) * 0.1f, (float)std::sin(ph) * 0.1f }; }
    int blocks = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (size_t off = 0; off < tone.size(); off += 4096) {
        bank.feed(tone.data() + off, 4096, [&](const vibedsp::cf32* bins, int nb) { r.feedBlock(bins, nb, bank.blockIndex(), NAN, false); ++blocks; });
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    ok(waitFor([&] { return r.queuedForTest() == 0; }, 3000), "the worker took every block (" + std::to_string(blocks) + ")");
    ok(r.droppedSamples() == 0, "nothing dropped");
    const std::string js = r.statusJson();
    ok(js.find("\"cpu\"") != std::string::npos || js.size() > 10, "the admin JSON still reads");
    (void)t0;
    std::vector<vibedsp::cf32> wrong(4096);
    r.feedBlock(wrong.data(), (int)wrong.size(), 0, NAN, false);
    ok(r.wrongBlocks() == 1, "a block of another size (the bank was rebuilt) is refused and counted");
    r.stop();
    // a radio without a shared bank: as before
    bg::BgRunner q; bg::BgRunner::Params p2 = p; p2.sharedFront = false; q.start(p2);
    q.feedIq(iq.data(), (int)iq.size());
    ok(waitFor([&] { return q.queuedForTest() == 0; }, 3000) && !q.sharedFront(), "a radio with no shared bank still runs its own channeliser (feedIq)");
    q.stop();
}

// ── ★★★ b97-cpu-budget: the runner's ROWS for the box's list — one per VFO, shed and given back by key ─────────────
static void budgetRows() {
    std::printf("── b97: every VFO is a row of the server's list (key, kind, state); the budget sheds and gives back by key ──\n");
    const std::string dir = tmpDir("brows");
    FileSlots sl(dir, [] { return 8; });
    bg::BgRegistry reg; reg.open(dir, "B");
    bg::BgRunner r;
    bg::BgRunner::Params p; p.sampleRate = 250000; p.centreHz = 500000; p.fftSize = 8192; p.slots = &sl; p.registry = &reg;
    p.profile.centreHz = 500000;
    p.profile.vfos = { bg::Vfo{490000, "usb", "navtex"}, bg::Vfo{505000, "usb", "rtty-weather"}, bg::Vfo{512000, "usb", "wefax"} };
    p.log = [](const std::string&) {};
    r.start(p);
    auto items = r.budgetItems("SER1");
    ok(items.size() == 3 && items[0].key == "SER1:navtex@490.0" && items[1].key == "SER1:rtty-weather@505.0" && items[2].key == "SER1:wefax@512.0",
       "★ one row per VFO, keyed <serial>:<decoder>@<kHz> (" + (items.empty() ? std::string("none") : items[0].key) + " …)");
    ok(items[0].cat == bg::budget::kSafety && items[0].maxLevel == 0 && items[0].state.find("never cut") != std::string::npos,
       "NAVTEX is a distress watch: listed, nothing to shed (\"" + items[0].state + "\")");
    ok(items[2].cat == bg::budget::kPictures && items[2].maxLevel == 1 && items[2].state == "running", "WEFAX: one step (paused), running now");
    std::string what;
    ok(!r.budgetShed("SER1:navtex@490.0", "SER1", what), "★ the budget can never pause a distress watch");
    ok(r.budgetShed("SER1:wefax@512.0", "SER1", what) && !r.vfoDecodingForTest(2) && what.find("paused") != std::string::npos, "shed by key: " + what);
    items = r.budgetItems("SER1");
    ok(items[2].level == 1 && items[2].maxLevel == 1 && items[2].state == "paused by the CPU budget", "its row says so: \"" + items[2].state + "\"");
    for (int i = 0; i < 6; i++) r.slotTickForTest();
    ok(!r.vfoDecodingForTest(2), "the ordinary resume path leaves a budget-paused VFO alone");
    ok(r.budgetRestore("SER1:wefax@512.0", "SER1", what) && what.find("resuming") != std::string::npos, "given back by key: " + what);
    ok(waitFor([&] { r.slotTickForTest(); return r.vfoDecodingForTest(2); }, 6000), "...and it decodes again");
    ok(!r.budgetRestore("SER1:wefax@512.0", "SER1", what), "nothing more to give back");
    r.stop();
}

// ── ★★★ b97: with the box-wide budget on, background takes its decoder slots AT ONCE (the Pi 500 V4, 11-28 17:25) ──
static void boxBudgetSlots() {
    std::printf("── b97: the box-wide budget on — every VFO gets its decoder at once, over the box's limit; a listener still gets one ──\n");
    const std::string dir = tmpDir("boxslots");
    FileSlots sa(dir, [] { return 2; }), lis(dir, [] { return 2; });
    bg::BgRegistry reg; reg.open(dir, "X");
    auto live = std::make_shared<bg::fullcpu::Live>();
    live->boxBudget.store(true);   // ★ nobody listening yet NOT "full" (the calm period has not passed): the old ramp's wait
    bg::BgRunner r;
    bg::BgRunner::Params p;
    p.sampleRate = 250000; p.centreHz = 500000; p.fftSize = 8192; p.slots = &sa; p.registry = &reg; p.cpu = live;
    p.profile.centreHz = 500000;
    p.profile.vfos = { bg::Vfo{490000, "usb", "navtex"}, bg::Vfo{505000, "usb", "rtty-weather"}, bg::Vfo{512000, "usb", "wefax"},
                       bg::Vfo{518000, "usb", "navtex"} };
    std::vector<std::string> logs; std::mutex lm;
    p.log = [&](const std::string& t) { std::lock_guard<std::mutex> lk(lm); logs.push_back(t); };
    auto logged = [&](const std::string& k) { std::lock_guard<std::mutex> lk(lm); for (auto& l : logs) if (l.find(k) != std::string::npos) return true; return false; };
    r.start(p);
    ok(r.decodersRunning() == 4 && !logged("no decoder slot free"), "★★★ all 4 VFOs decode at once on a box limit of 2 — no \"waiting — no decoder slot free\"");
    ok(lis.claim() < 0, "a listener's plain claim is refused (the box is over its limit)…");
    const bool room = bg::BgRegistry::makeRoomForListener(lis, dir);
    const int tok = room ? lis.claim() : -1;
    ok(tok >= 0, "★ …but making room frees what the listener needs, at once (listeners first)");
    for (int i = 0; i < 4; i++) r.slotTickForTest();
    ok(r.decodersRunning() >= 1, "the rest carry on beside the listener (the budget, not the slot count, decides)");
    lis.release(tok);
    r.stop();
}

int main() {
    boxBudgetSlots();
    budgetRows();
    sharedFront();
    frontEnd();
    fullCpu();
    eased();
    backSeat();
    inRange();
    priority();
    midChart();
    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
