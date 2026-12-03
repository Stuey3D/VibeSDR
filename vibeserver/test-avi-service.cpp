// test-avi-service.cpp — V12 aviation service (vibe_avi_service.h): the aircraft table merges VDL2 (ICAO address),
// ACARS (registration) and HFDL (ICAO / flight) into one row per aircraft; message bodies only with the owner's opt-in;
// the thread drops the OLDEST block when it falls behind and counts it. docs/v12/AVIATION.md §Service.
//  `test-avi-service --cu8 <vdl2.u8> <rate> [hwCentreHz]` runs a real VDL2 capture through the service and prints the table
//  (the centre: 136.850 MHz unless given — the mode's band sits at 136.8625).
// ★★ V12 2026-11-24 — and the mode around it, on the radios Stuart asked about:
//    3. the Airspy HF+ (912 / 768 kS/s, the bands' own centres, every channel): ACARS and VDL2 decode, and the burst modes'
//       gain rule steps NOTHING on it (vibe_mode_gain.h) — the report names its AGC / attenuator, never a dB figure;
//    4. ACARS + VDL2 TOGETHER on one wide capture (6.144 and 8 MS/s, 134.25 MHz): both decoders on their own threads, one
//       aircraft heard on both merged into one row; and who is OFFERED it — never an RTL, never the HF+, an RSP at 2 MS/s
//       only with the owner's 8 MS/s switch (and then the rate it goes to), never with the rate pinned or the guard set.
#include "vibe_avi_service.h"
#include "vibe_avi_mode.h"
#include "vibe_avi_tx.h"
#include "vibe_mode_gain.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <thread>
#include <vector>

#include <unistd.h>

static int g_pass = 0, g_fail = 0;
#define CHECK(c, ...) do { if (c) ++g_pass; else { ++g_fail; std::printf("   FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)


// ── synthetic captures through the SERVICE, fed in real time (as the DSP thread would) ─────────────────────────────────
struct Burst { bool vdl2; double hz; std::string reg; uint32_t icao; double at; };
static std::vector<vibeavi::cf32> makeCapture(double fs, double centre, double durS, const std::vector<Burst>& bursts, uint32_t seed) {
    const double sigma = 0.01;
    std::vector<vibeavi::cf32> cap(size_t(fs * durS));
    std::mt19937 rng(seed);
    std::normal_distribution<float> g(0.f, float(sigma));
    for (auto& v : cap) v = vibeavi::cf32(g(rng), g(rng));
    int k = 0;
    for (const Burst& b : bursts) {
        char txt[64]; std::snprintf(txt, sizeof txt, "M%02dAEZ%04d/TEST %d", k % 100, 1000 + k, k);
        if (b.vdl2) {
            const double nPow = 2 * sigma * sigma * vibevdl2::kSymRate / fs, A = std::sqrt(nPow * std::pow(10.0, 25.0 / 10));
            auto f = vibeavitx::avlcAcars(b.icao, 0x10949Au, b.reg, "H1", char('0' + k % 10), txt);
            vibeavitx::vdl2Burst(cap, fs, b.hz - centre, A, size_t(fs * b.at), vibeavitx::vdl2Symbols({ f }), 0.4 * k);
        } else {
            const double N0 = 2 * sigma * sigma / fs, A = std::sqrt(std::pow(10.0, 56.0 / 10) * N0);
            auto blk = vibeavitx::makeBlock('2', b.reg, 0x15, "H1", char('0' + k % 10), txt);
            vibeavitx::acarsBurst(cap, fs, b.hz - centre, A, size_t(fs * b.at), vibeavitx::airBits(blk));
        }
        ++k;
    }
    return cap;
}
struct Run { uint64_t msgs = 0, dropped = 0; size_t rows = 0, lanes = 0; std::string json; };
static Run runService(const char* kind, double fs, double centre, const std::vector<double>& chans, const std::vector<vibeavi::cf32>& cap) {
    vibeavi::Tracker tr(false);
    vibeavi::Service svc(tr);
    svc.start(kind, centre, fs, chans);
    Run r; r.lanes = svc.lanes();
    const size_t blk = size_t(fs / 50);   // 20 ms blocks, as the DSP hands them on
    const auto t0 = std::chrono::steady_clock::now();
    for (size_t o = 0; o < cap.size(); o += blk) {
        svc.feed(cap.data() + o, std::min(blk, cap.size() - o));
        const double ahead = double(o + blk) / fs - std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (ahead > 0) std::this_thread::sleep_for(std::chrono::microseconds((long long)(ahead * 1e6)));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(800));   // the channelisers' and workers' tails
    svc.stop();
    r.msgs = svc.messages(); r.dropped = svc.dropped(); r.rows = tr.size(); r.json = tr.json(1e18, 1e30);
    std::printf("   %-10s at %.3f MS/s: %llu messages, %zu aircraft, %llu blocks dropped, %zu decoder thread(s)\n", kind, fs / 1e6,
                (unsigned long long)r.msgs, r.rows, (unsigned long long)r.dropped, r.lanes);
    return r;
}

static void hfPlusAndCombined() {
    using namespace vibeavi;
    const Band* acars = bandById("acars"); const Band* vdl2 = bandById("vdl2"); const Band* both = bandById("acars+vdl2");
    std::printf("3. the Airspy HF+: ACARS and VDL2 at its own rates, nothing stepped, the report true\n");
    CHECK(acars && vdl2 && both, "the three bands");
    if (!acars || !vdl2 || !both) return;
    // ★ the HF+ crops 72 kHz of filter skirt each side at 912 kS/s (768 kHz shown), 60 kHz at 768 (648 shown):
    //   every channel of either band must sit inside the receivable part, with the channeliser's 10 % edge
    for (double fs : { 912000.0, 768000.0 }) {
        const double usable = fs - 2.0 * (fs > 768001.0 ? (fs - 768000.0) / 2.0 : 60000.0);
        CHECK(acars->minRateHz() <= usable && vdl2->minRateHz() <= usable,
              "%.0f kS/s: ACARS needs %.0f, VDL2 %.0f kS/s of the %.0f receivable", fs / 1e3, acars->minRateHz() / 1e3, vdl2->minRateHz() / 1e3, usable / 1e3);
        CHECK(!offered(*both, usable, wideBoostRate(true, false, false, { fs })), "%.0f kS/s: ACARS + VDL2 never offered (no 8 MS/s, switch or not)", fs / 1e3);
    }
    for (double fs : { 912000.0, 768000.0 }) {
        std::vector<Burst> bv;
        double t = 0.05;
        for (size_t c = 0; c < vdl2->chans.size(); ++c, t += 0.06) bv.push_back({ true, vdl2->chans[c], ".G-HFP" + std::to_string(c % 10), 0x400200u + uint32_t(c), t });
        const Run rv = runService("vdl2", fs, vdl2->centreHz, vdl2->chans, makeCapture(fs, vdl2->centreHz, t + 0.15, bv, 7));
        CHECK(rv.msgs == bv.size() && rv.dropped == 0, "%.0f kS/s VDL2 at 136.8625: %llu of %zu channels decoded (every one, 136.700 to 136.975), %llu dropped",
              fs / 1e3, (unsigned long long)rv.msgs, bv.size(), (unsigned long long)rv.dropped);
        std::vector<Burst> ba;
        t = 0.05;
        for (size_t c = 0; c < acars->chans.size(); ++c, t += 0.3) ba.push_back({ false, acars->chans[c], ".G-HFA" + std::to_string(c), 0, t });
        const Run ra = runService("acars", fs, acars->centreHz, acars->chans, makeCapture(fs, acars->centreHz, t + 0.15, ba, 8));
        CHECK(ra.msgs == ba.size() && ra.dropped == 0, "%.0f kS/s ACARS at 131.675: %llu of %zu channels decoded, %llu dropped",
              fs / 1e3, (unsigned long long)ra.msgs, ba.size(), (unsigned long long)ra.dropped);
    }
    {
        // ★ the gain: an R820T's list steps (85 % up: 43.4 dB); the HF+ steps nothing, whatever list it is handed
        const std::vector<int> r820 = { 0, 9, 14, 27, 37, 77, 87, 125, 144, 157, 166, 197, 207, 229, 254, 280, 297, 328, 338, 364, 372, 386, 402, 421, 434, 439, 445, 480, 496 };
        CHECK(vibemodegain::steps("rtl", r820) && r820[size_t(vibemodegain::startIdx("rtl", r820))] == 434, "an RTL: stepped, from 43.4 dB");
        CHECK(!vibemodegain::steps("airspyhf", r820) && vibemodegain::startIdx("airspyhf", r820) == -1, "the HF+: no gain step, even handed a list");
        CHECK(!vibemodegain::steps("airspyhf", {}) && !vibemodegain::steps("sdrplay", {}), "no list, no steps");
        std::string hf = "{\"type\":\"avdata\",\"msgs\":3}";
        vibemodegain::appendGain(hf, true, 434, true, vibemodegain::hfNote(true, false, 2, true));
        CHECK(hf.find("\"gain\":") == std::string::npos && hf.find("\"gainAuto\"") == std::string::npos
              && hf.find("\"gainNote\":\"HF+ AGC \xc2\xb7 attenuator 12 dB \xc2\xb7 preamp\"}") != std::string::npos, "HF+ report: %s", hf.c_str());
        std::string hf2 = "{\"type\":\"ais\"}";
        vibemodegain::appendGain(hf2, true, -1, false, vibemodegain::hfNote(false, false, 0, false));
        CHECK(hf2 == "{\"type\":\"ais\",\"gainNote\":\"HF+ AGC off\"}", "HF+ AGC off: %s", hf2.c_str());
        std::string rtl = "{\"type\":\"avdata\"}";
        vibemodegain::appendGain(rtl, false, 434, true, "");
        CHECK(rtl == "{\"type\":\"avdata\",\"gain\":43.4,\"gainAuto\":1}", "RTL report unchanged: %s", rtl.c_str());
    }

    std::printf("4. ACARS + VDL2 together on one wide capture\n");
    CHECK(std::fabs(both->centreHz - 134.25e6) < 1 && both->chans.size() == acars->chans.size() + vdl2->chans.size() && both->wide,
          "134.25 MHz, all %zu channels, wide", both->chans.size());
    {
        double nearest = 1e18;
        for (double h : both->chans) nearest = std::min(nearest, std::fabs(h - both->centreHz));
        CHECK(nearest > 2.0e6, "the DC is %.3f MHz from the nearest channel", nearest / 1e6);
        CHECK(both->minRateHz() > 6.0e6 && both->minRateHz() < 6.144e6, "needs %.3f MS/s: 6.144 holds it, 6.0 does not", both->minRateHz() / 1e6);
    }
    // ★ who is offered it
    const std::vector<double> rtlRates = { 250000, 1024000, 1536000, 1792000, 1920000, 2048000, 2160000, 2400000 };
    const std::vector<double> rspRates = { 8000000, 6000000, 5000000, 4000000, 3000000, 2048000, 2000000 };
    const std::vector<double> r2Rates = { 10000000, 2500000 };
    CHECK(!offered(*both, 2.4e6, wideBoostRate(true, false, false, rtlRates)), "an RTL at 2.4 MS/s: never (even with the switch)");
    CHECK(boostRateFrom(rtlRates) == 0, "an RTL lists no rate to raise to");
    CHECK(offered(*acars, 2.4e6) && offered(*vdl2, 2.4e6), "…but ACARS and VDL2 are");
    CHECK(offered(*both, 6.144e6) && offered(*both, 8e6) && !needsBoost(*both, 8e6, 8e6), "a running 6.144 / 8 MS/s capture: offered, no rate change");
    CHECK(!offered(*both, 2.0e6, wideBoostRate(false, false, false, rspRates)), "an RSP at 2 MS/s, switch off: not offered");
    CHECK(!offered(*both, 6.0e6, wideBoostRate(false, false, false, rspRates)), "an RSP at 6 MS/s, switch off: not offered (6.083 needed)");
    CHECK(wideBoostRate(true, false, false, rspRates) == 8e6 && offered(*both, 2.0e6, 8e6) && needsBoost(*both, 2.0e6, 8e6),
          "an RSP at 2 MS/s, switch on: offered, raised to 8 MS/s");
    CHECK(!needsBoost(*vdl2, 2.0e6, 8e6) && !needsBoost(*acars, 2.0e6, 8e6), "a single band never raises the rate");
    CHECK(wideBoostRate(true, true, false, rspRates) == 0 && wideBoostRate(true, false, true, rspRates) == 0,
          "never with the owner's rate pinned, never after the guard recorded a fall-over");
    CHECK(wideBoostRate(true, false, false, r2Rates) == 10e6, "an Airspy R2: its 10 MS/s (it has no 8)");
    // ★ both decoders, their own threads, one aircraft heard on both = one row
    for (double fs : { 6.144e6, 8.0e6 }) {
        const std::vector<Burst> bb = { { false, 131.725e6, ".G-JZHU", 0, 0.05 }, { true, 136.975e6, ".G-JZHU", 0x4070E8u, 0.32 },
                                        { false, 131.525e6, ".EI-EST", 0, 0.40 }, { true, 136.700e6, ".D-AIJH", 0x3C6548u, 0.66 } };
        const Run rb = runService("acars+vdl2", fs, both->centreHz, both->chans, makeCapture(fs, both->centreHz, 0.85, bb, 9));
        CHECK(rb.lanes == 2, "%.3f MS/s: two decoder threads (%zu)", fs / 1e6, rb.lanes);
        CHECK(rb.msgs == bb.size() && rb.dropped == 0, "%.3f MS/s: %llu of %zu bursts decoded (ACARS at both ends of its set, VDL2 at both ends of its), %llu dropped",
              fs / 1e6, (unsigned long long)rb.msgs, bb.size(), (unsigned long long)rb.dropped);
        CHECK(rb.rows == 3 && rb.json.find("\"icao\":\"4070E8\"") != std::string::npos && rb.json.find("G-JZHU") != std::string::npos,
              "%.3f MS/s: G-JZHU heard on ACARS and VDL2 is ONE row (%zu rows)", fs / 1e6, rb.rows);
    }
}

int main(int argc, char** argv) {
    if (argc > 4 && !std::strcmp(argv[1], "--trail")) {
        // ★ b101 the trail endpoint's answer from a server's own files: --trail <gallery dir> <radio id> <hex | ~hex>
        //   (the end-to-end map check reads a copy of a live server's <gallery>/.hfdl through the real code)
        vibe::logradio::setMine(argv[3]);
        vibeavi::Tracker tr(false);
        tr.setStateDir(argv[2]);
        const double now = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
        std::printf("%s\n", tr.trailJson(argv[4], now).c_str());
        return 0;
    }
    if (argc > 3 && !std::strcmp(argv[1], "--cu8")) {
        vibeavi::Tracker tr(false);
        vibeavi::Service svc(tr);
        const double rate = std::atof(argv[3]);
        svc.start("vdl2", argc > 4 ? std::atof(argv[4]) : 136.850e6, rate, vibevdl2::defaultChannels());
        FILE* f = std::fopen(argv[2], "rb");
        std::vector<uint8_t> buf(1 << 17); std::vector<vibeavi::cf32> z(1 << 16);
        size_t r;
        while (f && (r = std::fread(buf.data(), 2, 1 << 16, f)) > 0) {
            vibeavi::u8ToCf(buf.data(), r, z.data());
            svc.feed(z.data(), r);
            std::this_thread::sleep_for(std::chrono::microseconds(2000));   // faster than real time, not unbounded
        }
        if (f) std::fclose(f);
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        svc.stop();
        std::printf("messages %llu, dropped blocks %llu\n%s\n", (unsigned long long)svc.messages(), (unsigned long long)svc.dropped(), tr.json(1e18, 1e30).c_str());
        return 0;
    }
    std::printf("1. one row per aircraft, from three decoders\n");
    {
        vibeavi::Tracker tr(false);
        vibevdl2::Frame v; v.src.addr = 0x4070E8; v.src.type = 1; v.dst.addr = 0x109E6A; v.dst.type = 4; v.hz = 136.975e6; v.levelDb = -20;
        v.hasAcars = true; v.acarsCrcOk = true; v.acars.reg = "G-JZHU"; v.acars.flight = "LS08DE"; v.acars.label = "H1"; v.acars.text = "#DFB SECRET";
        tr.addVdl2(v, 100);
        vibeacars::Block b; b.reg = "G-JZHU"; b.flight = "LS08DE"; b.label = "16"; b.text = "POS N51"; b.hz = 131.725e6; b.levelDb = -30;
        tr.addAcars(b, 110);
        vibehfdl::Message h; h.downlink = true; h.icao = 0x4070E8; h.hz = 8977e3; h.dstId = 3; h.flight = "EXS8DE"; h.lat = 51.0; h.lon = -1.0;
        tr.addHfdl(h, 120);
        vibevdl2::Frame g; g.src.addr = 0x10949A; g.src.type = 4; g.dst.addr = 0; g.dst.type = 7;   // ground to all: no aircraft
        tr.addVdl2(g, 121);
        CHECK(tr.size() == 1, "rows %zu (VDL2 ICAO + ACARS registration + HFDL ICAO = one aircraft)", tr.size());
        const std::string j = tr.json(130);
        CHECK(j.find("\"icao\":\"4070E8\"") != std::string::npos && j.find("\"reg\":\"G-JZHU\"") != std::string::npos && j.find("\"lat\":51.0000") != std::string::npos,
              "merged row: %s", j.c_str());
        CHECK(j.find("SECRET") == std::string::npos && j.find("POS N51") == std::string::npos, "no message body without the opt-in: %s", j.c_str());
        CHECK(j.find("\"via\":\"HFDL 8977 Reykjavik\"") != std::string::npos, "via the last decoder: %s", j.c_str());
        tr.setBodies(true);
        tr.addAcars(b, 140);
        CHECK(tr.json(141).find("POS N51") != std::string::npos, "the body with the owner's opt-in");
        tr.setBodies(false);
        CHECK(tr.json(141).find("POS N51") == std::string::npos, "and gone again when it is switched off");
    }
    std::printf("2. the thread drops the oldest and counts it (a decoder that cannot keep up never stalls the radio)\n");
    {
        vibeavi::Tracker tr;
        vibeavi::Service svc(tr);
        svc.start("vdl2", 136.850e6, 2.4e6, vibevdl2::defaultChannels());
        std::vector<vibeavi::cf32> blk(1 << 16, vibeavi::cf32(0.01f, 0));
        for (int i = 0; i < 400; ++i) svc.feed(blk.data(), blk.size());   // 11 s of capture at once
        svc.stop();
        std::printf("   dropped %llu blocks of 400\n", (unsigned long long)svc.dropped());
        CHECK(svc.dropped() > 0, "drops counted");
    }
    hfPlusAndCombined();
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    {   // ★★ beta96 MESSAGES PER MINUTE (Stuart 11-26: "like ais … check antenna performance quickly") — the last 60 s
        std::printf("── messages per minute ──\n");
        vibeavi::Tracker tr(false);
        auto rate = [&](double t) { const std::string j = tr.json(t); const size_t k = j.find("\"msgRate\":"); return k == std::string::npos ? -1.0 : std::atof(j.c_str() + k + 10); };
        vibeacars::Block b; b.reg = "G-EUPT"; b.flight = "BA123"; b.label = "H1"; b.hz = 131.725e6; b.levelDb = -30;
        for (int i = 0; i < 30; ++i) tr.addAcars(b, 1000 + i);                 // 30 in the first 30 s
        const double r1 = rate(1030);
        CHECK(r1 > 59 && r1 < 61, "30 messages in the first 30 s listened = 60 /min, not 30 (the span is the time listened): %.2f", r1);
        for (int i = 0; i < 30; ++i) tr.addAcars(b, 1030 + i);                 // another 30: 60 in the last minute
        const double r2 = rate(1060);
        CHECK(r2 > 59 && r2 < 61, "60 in the last 60 s = 60 /min: %.2f", r2);
        const double r3 = rate(1090);
        CHECK(r3 > 29 && r3 < 31, "half of them older than a minute → 30 /min: %.2f", r3);
        CHECK(rate(1200) == 0, "a quiet minute → 0 /min (the window empties; the total stays)");
        CHECK(tr.json(1200).find("\"msgs\":60") != std::string::npos, "the running total is unchanged");
        tr.clear();
        CHECK(rate(5000) == 0, "cleared: 0 /min");
    }
    {   // ★★ beta96 THE LAST MESSAGE'S SNR per aircraft (docs/v12/MESSAGE-SNR.md) — from the aircraft only
        std::printf("── message SNR ──\n");
        vibeavi::Tracker tr(false);
        vibeacars::Block b; b.reg = "G-EUPT"; b.flight = "BA123"; b.label = "H1"; b.hz = 131.725e6; b.levelDb = -30; b.snrDb = 17.26f; b.downlink = true;
        tr.addAcars(b, 10);
        CHECK(tr.json(11).find("\"snr\":17.3,\"sm\":\"acars\",") != std::string::npos, "a downlink's SNR is the row's: %s", tr.json(11).c_str());
        b.downlink = false; b.snrDb = 30;
        tr.addAcars(b, 12);
        CHECK(tr.json(13).find("\"snr\":") == std::string::npos, "an uplink (the ground station's signal) leaves no SNR on the aircraft");
        vibeacars::Block c; c.reg = "G-NONE"; c.hz = 131.725e6; c.levelDb = -30; c.downlink = true; c.snrDb = 0;
        vibeavi::Tracker t2(false); t2.addAcars(c, 1);
        CHECK(t2.json(2).find("\"snr\":0.0,") != std::string::npos, "0 dB is a number, not 'none'");
    }
    {   // ★★★ b101 THE HFDL PICTURE SURVIVES A RESTART (vibe_avi_service.h setStateDir): aircraft, stations, logons — aged, never live
        std::printf("── HFDL state across a restart ──\n");
        char tmpl[] = "/tmp/vibe-hfdlstate-XXXXXX";
        const std::string dir = ::mkdtemp(tmpl) ? std::string(tmpl) : std::string("/tmp");
        const double T = 1.8e9;
        auto has = [](const std::string& j, const std::string& x) { return j.find(x) != std::string::npos; };
        {
            vibeavi::Tracker tr(false);
            tr.setStateDir(dir);
            tr.setBodies(true);
            vibehfdl::Message lc; lc.downlink = false; lc.icao = 0xABCDEF; lc.assignedId = 0x21; lc.srcId = 3; lc.dstId = 0x21; lc.hz = 8977e3; lc.lpduType = 0x9F;
            tr.addHfdl(lc, T);                                                   // a logon confirm: ID 0x21 on 8977 = ABCDEF
            vibehfdl::Message h; h.downlink = true; h.icao = 0x4070E8; h.hz = 8977e3; h.dstId = 3; h.srcId = 5; h.flight = "EXS8DE"; h.lat = 51.5; h.lon = -10.25; h.snrDb = 12; h.mode = 1;
            h.hasAcars = true; h.acarsCrcOk = true; h.acars.reg = "G-JZHU"; h.acars.label = "H1"; h.acars.text = "SECRET BODY";
            tr.addHfdl(h, T + 10);
            vibehfdl::Message g; g.downlink = false; g.srcId = 4; g.dstId = 9; g.hz = 6661e3; g.icao = 0x111111; tr.addHfdl(g, T + 11);   // Riverhead heard on 6661
            CHECK(tr.saveStateIfDue(T + 12) && tr.stateWrites() == 2, "the first change is written (the state file + the trail's fixes)");
            tr.addHfdl(h, T + 20);
            CHECK(!tr.saveStateIfDue(T + 30) && tr.stateWrites() == 2, "…then not again within 5 minutes (no write per message)");
            CHECK(!tr.saveStateIfDue(T + 299), "still not at 4 min 59 s");
            h.lat = 51.75; tr.addHfdl(h, T + 40);
            CHECK(tr.saveState(T + 50) && tr.stateWrites() == 4, "the clean stop writes what changed");
            CHECK(!tr.saveState(T + 51), "…and nothing when nothing changed");
            std::printf("   %llu bytes in %llu writes: %s\n", (unsigned long long)tr.stateBytes(), (unsigned long long)tr.stateWrites(), tr.statePath().c_str());
        }
        std::string file;
        { FILE* f = std::fopen((dir + "/.hfdl/radio.state").c_str(), "r"); char b[4096]; size_t n; while (f && (n = std::fread(b, 1, sizeof b, f)) > 0) file.append(b, n); if (f) std::fclose(f); }
        CHECK(!file.empty() && !has(file, "SECRET"), "the file exists and never holds a message body");
        {   // ★ the RESTART: a new table, the same folder
            vibeavi::Tracker tr(false);
            tr.setStateDir(dir);
            const double now = T + 100;
            const std::string j = tr.json(now);
            CHECK(has(j, "\"icao\":\"4070E8\"") && has(j, "\"reg\":\"G-JZHU\"") && has(j, "\"flight\":\"EXS8DE\"") && has(j, "\"lat\":51.7500"), "the aircraft is back: %s", j.c_str());
            CHECK(has(j, "\"age\":60") && has(j, "\"posAge\":60"), "…aged exactly as if the server had kept running (heard 60 s ago): %s", j.c_str());
            CHECK(has(j, "\"msgs\":0") && has(j, "\"msgRate\":0.00"), "…and never counted as live (msgs / rate are this run's)");
            const std::string ac = tr.hfdlAircraftJson(now, now);
            CHECK(has(ac, "\"last_seen\":1800000040") && has(ac, "\"gs_id\":3") && has(ac, "\"freq_khz\":8977"), "/addon/hfdl/aircraft: %s", ac.c_str());
            const std::string gs = tr.hfdlGroundStationsJson(now, now);
            CHECK(has(gs, "{\"freq_khz\":6661,\"enabled\":true}],\"last_heard\":1800000011") && has(gs, "{\"freq_khz\":8977,\"enabled\":true}],\"last_heard\":1800000040"),
                  "the stations heard, with when: %s", gs.c_str());
            CHECK(tr.logonIcao(8977, 0x21, now) == 0xABCDEF, "the logon table is back");
            vibehfdl::Message d; d.downlink = true; d.icao = 0; d.srcId = 0x21; d.dstId = 3; d.hz = 8977e3; d.flight = "BAW117"; d.lat = 55; d.lon = -20;
            tr.addHfdl(d, now + 5);
            CHECK(has(tr.json(now + 6), "\"icao\":\"ABCDEF\""), "a burst naming only its aircraft ID is put to its ICAO at once — no hour's wait for the next logon");
            vibehfdl::Message h; h.downlink = true; h.icao = 0x4070E8; h.hz = 8977e3; h.dstId = 3; h.lat = 52.0; h.lon = -11.0;
            tr.addHfdl(h, now + 10);
            const std::string k = tr.json(now + 10);
            CHECK(tr.size() == 2 && has(k, "\"lat\":52.0000") && has(k, "\"age\":0"), "a fresh burst overrides the restored row (one row, new fix): %s", k.c_str());
            std::vector<vibeavshare::Update> u; std::vector<vibeavshare::GsHeard> g;
            vibeavi::Tracker t2(false); t2.setStateDir(dir); t2.loadStateIfNeeded(now);
            t2.shareSince((int64_t)(now * 1000), u, g);
            CHECK(u.size() == 1 && g.size() == 2, "restored rows reach the shared table even though they are older than the Sharer's cursor (%zu, %zu)", u.size(), g.size());
        }
        {   // ★ expiry, as the running table's: an hour for aircraft and logons; a day for the stations heard
            vibeavi::Tracker tr(false);
            tr.setStateDir(dir);
            const double now = T + 40 + 3601;
            CHECK(tr.json(now).find("4070E8") == std::string::npos, "aircraft unheard for over an hour are not in the list");
            CHECK(tr.trailSize(0x4070E8) == 2, "…but their trail is kept a day (%zu fixes)", tr.trailSize(0x4070E8));
            CHECK(tr.logonIcao(8977, 0x21, now) == 0, "…nor logons over their hour");
            CHECK(has(tr.hfdlGroundStationsJson(now, now), "\"freq_khz\":8977"), "the stations heard stay (a day)");
            vibeavi::Tracker t3(false); t3.setStateDir(dir);
            CHECK(!has(t3.hfdlGroundStationsJson(T + 2 * 86400, T + 2 * 86400), "freq_khz"), "…but not past a day");
        }
        {   // ★ a corrupt file is nothing, never a crash
            if (FILE* f = std::fopen((dir + "/.hfdl/radio.state").c_str(), "w")) { std::fputs("HFDLSTATE\t1\nA\tZZ\t\t\nG\t999\nI\t1\n", f); std::fclose(f); }
            if (FILE* f = std::fopen((dir + "/.hfdl/radio.fixes").c_str(), "w")) { std::fputs("F\tx\t1\t2\nF\t1800000000\t95\t0\t\t3\tABCDEF\t\t\nF\t1800000000.0\t51", f); std::fclose(f); }
            vibeavi::Tracker tr(false); tr.setStateDir(dir);
            CHECK(tr.json(T + 50).find("\"aircraft\":[]") != std::string::npos, "a corrupt file restores nothing");
        }
        ::unlink((dir + "/.hfdl/radio.state").c_str()); ::unlink((dir + "/.hfdl/radio.fixes").c_str()); ::rmdir((dir + "/.hfdl").c_str()); ::rmdir(dir.c_str());
    }
    {   // ★★★ b101 THE DATALINK TRAIL (Stuart 12-03): every check-in's fix, from every bearer, kept a day, served, saved, restored
        std::printf("── the datalink trail ──\n");
        char tmpl[] = "/tmp/vibe-avitrail-XXXXXX";
        const std::string dir = ::mkdtemp(tmpl) ? std::string(tmpl) : std::string("/tmp");
        const double T = 1.8e9;
        auto has = [](const std::string& j, const std::string& x) { return j.find(x) != std::string::npos; };
        auto count = [](const std::string& j) { size_t n = 0; for (size_t p = j.find("[", j.find("\"pts\":[") + 7); p != std::string::npos && p < j.size(); p = j.find(",[", p + 1)) ++n; return j.find("\"pts\":[]") != std::string::npos ? size_t(0) : n; };
        uint64_t w1 = 0, b1 = 0;
        {
            vibeavi::Tracker tr(false);
            tr.setStateDir(dir);
            vibehfdl::Message h; h.downlink = true; h.icao = 0x4CA9B2; h.hz = 8977e3; h.dstId = 3; h.srcId = 7; h.flight = "EIN105";
            for (int k = 0; k < 6; ++k) { h.lat = 53.0 + k * 0.5; h.lon = -15.0 - k * 2.0; tr.addHfdl(h, T + k * 900); }   // a check-in every 15 min
            tr.addHfdl(h, T + 5 * 900 + 30);                                                                      // the same report again
            vibevdl2::Frame v; v.src.addr = 0x4CA9B2; v.src.type = 1; v.hz = 136.975e6; v.hasAcars = true; v.acarsCrcOk = true;
            v.acars.reg = "EI-DUO"; v.acars.label = "H1"; v.acars.downlink = true;
            tr.addVdl2(v, T + 6 * 900);                                                                           // a VDL2 message: no position
            CHECK(tr.trailSize(0x4CA9B2) == 6, "six check-ins, six fixes (a repeat is no fix): %zu", tr.trailSize(0x4CA9B2));
            const std::string j = tr.trailJson("4ca9b2", T + 6 * 900);
            CHECK(has(j, "\"type\":\"avi_trail\"") && has(j, "\"n\":6,\"of\":6") && count(j) == 6, "served: %s", j.c_str());
            CHECK(has(j, "[53.0000,-15.0000,null,1800000000,\"HFDL\"]") && has(j, "[55.5000,-25.0000,null,1800004530,\"HFDL\"]"),
                  "oldest first, each with its time and source (the repeat moved the last fix's time on): %s", j.c_str());
            CHECK(has(tr.trailJson("ABCDEF", T), "\"pts\":[]") && has(tr.trailJson("../etc", T), "\"pts\":[]"), "an unknown or bad address: no points");
            CHECK(tr.saveState(T + 6 * 900 + 1), "saved");
            w1 = tr.stateWrites(); b1 = tr.stateBytes();
            h.lat = 56.0; h.lon = -27.0; tr.addHfdl(h, T + 7 * 900);
            CHECK(tr.saveState(T + 7 * 900 + 1), "saved again");
            std::string fx; { FILE* f = std::fopen(tr.fixesPath().c_str(), "r"); char b[8192]; size_t n; while (f && (n = std::fread(b, 1, sizeof b, f)) > 0) fx.append(b, n); if (f) std::fclose(f); }
            size_t lines = 0; for (char c : fx) lines += c == '\n';
            CHECK(lines == 7, "the fixes file APPENDS: 6 + 1 lines, never the whole trail again (%zu)", lines);
            std::printf("   %zu bytes for 7 fixes; the second write added %llu bytes\n", fx.size(), (unsigned long long)(tr.stateBytes() - b1));
            CHECK(tr.stateBytes() - b1 < 400 && tr.stateWrites() == w1 + 2, "…the second write is one fix's line + the small state file");
        }
        {   // ★ the RESTART: the trail is back, aged — and the next check-in extends it
            vibeavi::Tracker tr(false);
            tr.setStateDir(dir);
            const double now = T + 8 * 900;
            const std::string j = tr.trailJson("4CA9B2", now);
            CHECK(has(j, "\"n\":7") && has(j, "[53.0000,-15.0000,null,1800000000,\"HFDL\"]") && has(j, "[56.0000,-27.0000,null,1800006300,\"HFDL\"]"), "restored: %s", j.c_str());
            vibehfdl::Message h; h.downlink = true; h.icao = 0x4CA9B2; h.hz = 8977e3; h.dstId = 3; h.lat = 56.5; h.lon = -29.0;
            tr.addHfdl(h, now);
            CHECK(tr.trailSize(0x4CA9B2) == 8, "a check-in after the restart extends the same trail");
            CHECK(tr.saveState(now + 1), "saved");
            vibeavi::Tracker t2(false); t2.setStateDir(dir);
            CHECK(t2.trailSize(0x4CA9B2) == 0 && has(t2.trailJson("4ca9b2", now + 2), "\"n\":8"), "…and once more after another restart (8, no duplicates)");
            // ★ another radio of the machine (no fix of its own) answers from this radio's file
            const std::string other = vibeavi::Tracker::trailFromFiles(dir + "/.hfdl", 0x4CA9B2, dir + "/.hfdl/other.fixes", now + 2).size() == 8 ? "8" : "?";
            CHECK(other == "8", "a sibling radio finds the trail in the machine's fixes files");
        }
        {   // ★ a day: older fixes go; the caps: 500 an aircraft, "N of M"
            vibeavi::Tracker tr(false);
            tr.setStateDir(dir);
            CHECK(has(tr.trailJson("4CA9B2", T + 86400 + 2000), "\"n\":5"), "fixes over 24 h old are dropped (8 → 5)");
            // ★ the per-aircraft ceiling follows the box's RAM (no fixed count cap): 500 on the smallest box, more on bigger ones
            vibe::mapceil::setRamMbForTest(128);
            const size_t small = vibeavi::trailPerAircraft();
            vibe::mapceil::setRamMbForTest(1024);
            const size_t gb = vibeavi::trailPerAircraft();
            vibe::mapceil::setRamMbForTest(8192);
            const size_t big8 = vibeavi::trailPerAircraft();
            CHECK(small == 500 && gb == 2048 && big8 == 16384, "per-aircraft ceiling by RAM: 128 MB %zu, 1 GB %zu, 8 GB %zu", small, gb, big8);
            for (uint64_t mb : { 128ull, 1024ull }) {
                vibe::mapceil::setRamMbForTest(mb);
                const size_t cap = vibeavi::trailPerAircraft();
                vibeavi::Tracker big(false);
                vibehfdl::Message h; h.downlink = true; h.icao = 0x111222; h.hz = 8977e3; h.dstId = 3;
                const int n = int(cap) + 100;   // ★ one fix every 30 s: all within the day
                for (int k = 0; k < n; ++k) { h.lat = 10 + k * 0.001; h.lon = 20; big.addHfdl(h, T + k * 30); }
                const std::string j = big.trailJson("111222", T + n * 30);
                char want[64]; std::snprintf(want, sizeof want, "\"n\":%zu,\"of\":%d", cap, n);
                CHECK(has(j, want) && !has(j, "[10.0000,") && has(j, "[10.1000,"), "%llu MB: %zu kept, the oldest 100 gone, the answer says so (N of M)", (unsigned long long)mb, cap);
            }
            vibe::mapceil::setRamMbForTest(0);
        }
        ::unlink((dir + "/.hfdl/radio.state").c_str()); ::unlink((dir + "/.hfdl/radio.fixes").c_str()); ::rmdir((dir + "/.hfdl").c_str()); ::rmdir(dir.c_str());
    }
    {   // ★★★ b101 A '~' AIRCRAFT (no ICAO address — UAL953 drawn as "~1861A4", Stuart 12-03): its trail by the map's own key
        std::printf("── a trail for an aircraft with no ICAO address ──\n");
        char tmpl[] = "/tmp/vibe-avitilde-XXXXXX";
        const std::string dir = ::mkdtemp(tmpl) ? std::string(tmpl) : std::string("/tmp");
        const double T = 1.8e9;
        auto has = [](const std::string& j, const std::string& x) { return j.find(x) != std::string::npos; };
        CHECK(vibeavi::stableHex24("f:UAL953") == 0x1861a4, "the map's '~' hash (aviationMap.ts stableHex): f:UAL953 = ~1861a4 (%06x)", vibeavi::stableHex24("f:UAL953"));
        {
            vibeavi::Tracker tr(false);
            tr.setStateDir(dir);
            vibehfdl::Message h; h.downlink = true; h.icao = 0; h.hz = 6661e3; h.dstId = 4; h.srcId = 9; h.flight = "UAL953";
            h.lat = 43.78163; h.lon = -79.80965; tr.addHfdl(h, T);
            h.lat = 44.44974; h.lon = -77.59486; tr.addHfdl(h, T + 667);
            for (const char* k : { "~1861a4", "%7E1861a4", "~1861A4" }) {
                const std::string j = tr.trailJson(k, T + 700);
                CHECK(has(j, "\"hex\":\"~1861a4\"") && has(j, "\"n\":2") && has(j, "[43.7816,-79.8096,null,1800000000,\"HFDL\"]"), "%s → its two fixes: %s", k, j.c_str());
            }
            CHECK(has(tr.trailJson("~000001", T + 700), "\"pts\":[]"), "another '~' key: nothing");
            CHECK(tr.saveState(T + 701), "saved");
        }
        {   // ★ across the RESTART (UAL953's two fixes straddled one on the RX888): restored, found by the '~' key
            vibeavi::Tracker tr(false);
            tr.setStateDir(dir);
            const std::string j = tr.trailJson("~1861a4", T + 800);
            CHECK(has(j, "\"n\":2"), "restored and found by its '~' key: %s", j.c_str());
            CHECK(vibeavi::Tracker::trailFromFiles(dir + "/.hfdl", 0x1861a4, "", T + 800, true).size() == 2, "…and by another radio, from the fixes file");
            // ★ its ICAO address turns up later (a logon): one aircraft, one trail — the '~' fixes under the address
            vibehfdl::Message h; h.downlink = true; h.icao = 0xA1B2C3; h.hz = 6661e3; h.dstId = 4; h.flight = "UAL953"; h.lat = 45.0; h.lon = -75.0;
            tr.addHfdl(h, T + 900);
            const std::string k = tr.trailJson("a1b2c3", T + 900);
            CHECK(has(k, "\"n\":3") && has(k, "[43.7816,-79.8096,"), "the address's trail carries the fixes from before it was known: %s", k.c_str());
            CHECK(has(tr.trailJson("~1861a4", T + 900), "\"n\":3"), "…and the map's old '~' key still finds it");
        }
        ::unlink((dir + "/.hfdl/radio.state").c_str()); ::unlink((dir + "/.hfdl/radio.fixes").c_str()); ::rmdir((dir + "/.hfdl").c_str()); ::rmdir(dir.c_str());
    }
    {   // ★★★ b101 ONE AIRCRAFT, ONE ROW — whatever it was first heard as, on whichever bearer (Stuart 12-03)
        std::printf("── identity: every order, every bearer ──\n");
        const double T = 1.8e9;
        auto has = [](const std::string& j, const std::string& x) { return j.find(x) != std::string::npos; };
        auto hf = [](uint32_t icao, const char* flight, double lat, double lon) {
            vibehfdl::Message h; h.downlink = true; h.icao = icao; h.hz = 8977e3; h.dstId = 3; h.srcId = 5; h.flight = flight; h.lat = lat; h.lon = lon; return h; };
        auto vd = [](uint32_t icao, const char* reg, const char* flight) {
            vibevdl2::Frame v; v.src.addr = icao; v.src.type = 1; v.dst.addr = 0x109E6A; v.dst.type = 4; v.hz = 136.975e6;
            v.hasAcars = true; v.acarsCrcOk = true; v.acars.reg = reg; v.acars.flight = flight; v.acars.label = "H1"; v.acars.downlink = true; return v; };
        auto ac = [](const char* reg, const char* flight) {
            vibeacars::Block b; b.reg = reg; b.flight = flight; b.label = "H1"; b.hz = 131.725e6; b.downlink = true; return b; };
        {   // HFDL flight only → HFDL with its ICAO: one row, the trail and counts joined, first heard the earliest
            vibeavi::Tracker tr(false);
            tr.addHfdl(hf(0, "UAL953", 43.0, -79.0), T);
            tr.addHfdl(hf(0, "UAL953", 44.0, -77.0), T + 600);
            tr.addHfdl(hf(0xA1B2C3, "UAL953", 45.0, -75.0), T + 1200);
            const std::string j = tr.json(T + 1201);
            CHECK(tr.size() == 1 && has(j, "\"icao\":\"A1B2C3\"") && has(j, "\"n\":3") && tr.trailSize(0xA1B2C3) == 3, "flight first, ICAO later: one row, 3 messages, 3 fixes: %s", j.c_str());
        }
        {   // the reverse: HFDL with ICAO first, then bursts with only the flight
            vibeavi::Tracker tr(false);
            tr.addHfdl(hf(0xA1B2C3, "UAL953", 45.0, -75.0), T);
            tr.addHfdl(hf(0, "UAL953", 46.0, -72.0), T + 600);
            CHECK(tr.size() == 1 && tr.trailSize(0xA1B2C3) == 2, "ICAO first, flight later: the same row (%zu rows)", tr.size());
        }
        {   // HFDL flight only → VDL2 (ICAO + registration + flight over the coast): one row
            vibeavi::Tracker tr(false);
            tr.addHfdl(hf(0, "VIR104", 52.0, -30.0), T);
            tr.addVdl2(vd(0x4CA9B2, ".G-VNEW", "VIR104"), T + 3000);
            const std::string j = tr.json(T + 3001);
            CHECK(tr.size() == 1 && has(j, "\"icao\":\"4CA9B2\"") && has(j, "\"reg\":\".G-VNEW\"") && tr.trailSize(0x4CA9B2) == 1, "HFDL flight, then VDL2 ICAO + reg: one row with the HFDL fix: %s", j.c_str());
        }
        {   // VDL2 first, then HFDL with only the flight
            vibeavi::Tracker tr(false);
            tr.addVdl2(vd(0x4CA9B2, ".G-VNEW", "VIR104"), T);
            tr.addHfdl(hf(0, "VIR104", 52.0, -30.0), T + 3000);
            CHECK(tr.size() == 1 && tr.trailSize(0x4CA9B2) == 1, "VDL2 first, HFDL flight later: one row");
        }
        {   // HFDL flight only → ACARS (registration + flight): one row; and the ACARS registration written two ways
            vibeavi::Tracker tr(false);
            tr.addHfdl(hf(0, "BAW117", 55.0, -20.0), T);
            tr.addAcars(ac(".G-XWBA", "BAW117"), T + 100);
            tr.addAcars(ac("GXWBA", "BA0117"), T + 200);   // ★ the same registration without the dot / hyphen
            const std::string j = tr.json(T + 201);
            CHECK(tr.size() == 1 && has(j, "\"n\":3"), "HFDL flight, then ACARS reg + flight (and the reg spelt another way): one row: %s", j.c_str());
        }
        {   // a registration-only row (ACARS) and an ICAO-only row (VDL2 with no ACARS) — a VDL2 frame with both names joins them
            vibeavi::Tracker tr(false);
            tr.addAcars(ac("N12345", ""), T);
            vibevdl2::Frame v = vd(0xA00001, "", ""); v.hasAcars = true; v.acars.reg = ""; tr.addVdl2(v, T + 10);
            tr.addHfdl(hf(0, "AAL100", 40.0, -50.0), T + 15);   // another aircraft: stays its own
            CHECK(tr.size() == 3, "three rows before (%zu)", tr.size());
            tr.addVdl2(vd(0xA00001, "N12345", ""), T + 20);
            CHECK(tr.size() == 2 && has(tr.json(T + 21), "\"icao\":\"A00001\",\"reg\":\"N12345\""), "VDL2 with ICAO + reg folds the ACARS row and the ICAO row into one (%zu rows)", tr.size());
        }
        {   // never joined: two ICAO addresses flying the same flight number; the same flight number hours apart
            vibeavi::Tracker tr(false);
            tr.addHfdl(hf(0xA1B2C3, "UAL953", 45.0, -75.0), T);
            tr.addHfdl(hf(0xA1B2C4, "UAL953", 30.0, -40.0), T + 60);
            CHECK(tr.size() == 2, "two ICAO addresses, one flight number: two aircraft");
            vibeavi::Tracker t2(false);
            t2.addHfdl(hf(0, "DAL1", 40.0, -40.0), T);
            t2.addHfdl(hf(0, "DAL1", 10.0, -10.0), T + 4 * 3600);
            t2.addHfdl(hf(0xABCDEF, "DAL1", 10.5, -10.5), T + 4 * 3600 + 60);
            CHECK(t2.size() == 2 && t2.trailSize(0xABCDEF) == 2, "the same flight number 4 h later is another aircraft (yesterday's flight is not joined): %zu rows", t2.size());
            vibeavi::Tracker t3(false);
            t3.addAcars(ac("G-AAAA", "XYZ1"), T); t3.addAcars(ac("G-BBBB", "XYZ1"), T + 10);
            CHECK(t3.size() == 2, "two registrations, one flight number: two aircraft");
        }
        {   // ★ the files follow the fold: no orphan trail under the old name — and an old file (written before a fold) heals
            char tmpl[] = "/tmp/vibe-avifold-XXXXXX";
            const std::string dir = ::mkdtemp(tmpl) ? std::string(tmpl) : std::string("/tmp");
            {
                vibeavi::Tracker tr(false); tr.setStateDir(dir);
                tr.addHfdl(hf(0, "UAL953", 43.0, -79.0), T);
                tr.addHfdl(hf(0, "UAL953", 44.0, -77.0), T + 600);
                CHECK(tr.saveState(T + 601), "saved under the flight");
                tr.addHfdl(hf(0xA1B2C3, "UAL953", 45.0, -75.0), T + 1200);
                CHECK(tr.saveState(T + 1201), "saved after the fold");
                std::string fx; { FILE* f = std::fopen(tr.fixesPath().c_str(), "r"); char b[8192]; size_t n; while (f && (n = std::fread(b, 1, sizeof b, f)) > 0) fx.append(b, n); if (f) std::fclose(f); }
                size_t lines = 0, named = 0; for (size_t p = 0; (p = fx.find('\n', p)) != std::string::npos; ++p) ++lines;
                for (size_t p = 0; (p = fx.find("\tA1B2C3\t", p)) != std::string::npos; ++p) ++named;
                CHECK(lines == 3 && named == 3, "the fixes file rewritten: 3 fixes, all under the ICAO address (%zu / %zu)", lines, named);
            }
            {
                vibeavi::Tracker tr(false); tr.setStateDir(dir);
                const std::string j = tr.trailJson("a1b2c3", T + 1300);
                CHECK(has(j, "\"n\":3") && tr.size() == 1, "restored: one row, the whole trail (%s)", j.c_str());
            }
            {   // a file written before a fold, never rewritten (a power cut): its lines under both names fold on the restore
                if (FILE* f = std::fopen((dir + "/.hfdl/radio.fixes").c_str(), "w")) {
                    std::fputs("F\t1800000000.0\t43.00000\t-79.00000\t\t3\t\t\tUAL953\nF\t1800000600.0\t44.00000\t-77.00000\t\t3\t\t\tUAL953\n"
                               "F\t1800001200.0\t45.00000\t-75.00000\t\t3\tA1B2C3\t\tUAL953\n", f);
                    std::fclose(f);
                }
                ::unlink((dir + "/.hfdl/radio.state").c_str());
                vibeavi::Tracker tr(false); tr.setStateDir(dir);
                const std::string j = tr.trailJson("a1b2c3", T + 1300);
                CHECK(has(j, "\"n\":3") && tr.size() == 1 && has(tr.trailJson("~1861a4", T + 1300), "\"n\":3"), "an old file's two names become one aircraft on the restore (%s)", j.c_str());
            }
            ::unlink((dir + "/.hfdl/radio.state").c_str()); ::unlink((dir + "/.hfdl/radio.fixes").c_str()); ::rmdir((dir + "/.hfdl").c_str()); ::rmdir(dir.c_str());
        }
    }
    return g_fail ? 1 : 0;
}
