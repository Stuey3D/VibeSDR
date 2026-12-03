// test-rs41-service.cpp — V12 RS41: the SONDES mode's service, table and JSON (vibe_rs41_service.h), docs/v12/RS41.md.
//  The bands; the service on its own thread fed a three-sonde capture (rows by serial, positions, tracks, the channels
//  line, no temperature before the calibration is whole); a sonde heard for a minute (the temperature appears, right);
//  an encrypted sonde (no position); the table's bounds (64 rows, 400 track points); no NaN ever reaches the JSON.
#include "vibe_rs41_service.h"
#include "vibe_rs41_tx.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

static int g_pass = 0, g_fail = 0;
#define CHECK(c, ...) do { if (c) ++g_pass; else { ++g_fail; std::printf("   FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
using namespace vibers41;

static bool has(const std::string& s, const std::string& x) { return s.find(x) != std::string::npos; }

/** Feed `secs` of the sondes (20 dB) into a running service, a chunk at a time, letting it keep up. */
static void run(Service& sv, double fs, double hw, std::vector<vibers41tx::Sonde>& ss, const std::vector<double>& hz, int secs) {
    const double sigma = 0.02, n10k = 2 * sigma * sigma * 10e3 / fs;
    std::vector<vibers41tx::Gfsk> tx;
    for (size_t i = 0; i < ss.size(); ++i) {
        tx.emplace_back(fs, hz[i] - hw, std::sqrt(n10k * 100), 2400, 0.05 + 0.2 * i);
        for (int k = 0; k < secs; ++k) tx.back().addFrame(k, vibers41tx::frameOnAir(ss[i], k));
    }
    std::mt19937 rng(9);
    std::normal_distribution<float> g(0.f, float(sigma));
    const size_t total = size_t(fs * secs), chunk = 32768;
    std::vector<cf32> buf(chunk);
    for (size_t base = 0; base < total; base += chunk) {
        const size_t n = std::min(chunk, total - base);
        for (size_t i = 0; i < n; ++i) buf[i] = cf32(g(rng), g(rng));
        for (auto& t : tx) t.render(buf.data(), n, base);
        sv.feed(buf.data(), n);
        while (sv.queued() > chunk * 4) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    while (sv.queued() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
}

int main() {
    ::setenv("VIBE_MAP_RAM_MB", "128", 1);   // ★ beta98-2 the row ceilings follow the box's RAM: run as the smallest box (the old caps)
    std::printf("1. the bands\n");
    {
        for (const auto& b : bands()) {
            const double r = std::fmod(b.centreHz, 10e3);
            CHECK(b.centreHz > b.loHz && b.centreHz < b.hiHz, "%s: the centre inside", b.id);
            CHECK(std::fabs(r - 5e3) < 1, "%s: the centre 5 kHz off the 10 kHz raster (%.0f)", b.id, r);
            CHECK(b.loHz >= 400e6 && b.hiHz <= 406e6, "%s: inside 400–406 MHz", b.id);
        }
        CHECK(bandById("mid") && !bandById("nope"), "by id");
        CHECK(bandById("all")->minRateHz > 6e6 && bandById("lo")->minRateHz < 1.1e6, "the whole band needs a wide capture");
    }

    const double fs = 2.4e6, hw = 403.005e6;
    std::printf("2. the service: three sondes in the 402–404 MHz band, 12 s\n");
    {
        Service sv;
        sv.start(*bandById("mid"), hw, fs);
        CHECK(std::fabs(sv.coverLo() - 402.0e6) < 1 && std::fabs(sv.coverHi() - 404.0e6) < 1, "covers %.3f–%.3f MHz", sv.coverLo() / 1e6, sv.coverHi() / 1e6);
        std::vector<vibers41tx::Sonde> ss;
        const char* ser[] = { "S3310411", "T1520789", "U0912345" };
        const double hz[] = { 403.300e6, 402.700e6, 403.900e6 };
        for (int i = 0; i < 3; ++i) { ss.emplace_back(uint32_t(11 + i)); ss.back().serial = ser[i]; ss.back().setTx(hz[i]); ss.back().lat = 50 + i; ss.back().vU = i == 2 ? -12 : 5; }
        ss[1].encrypted = true;
        run(sv, fs, hw, ss, { hz[0], hz[1], hz[2] }, 12);
        const std::string j = sv.report(*bandById("mid"), std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count());
        std::printf("   %zu bytes of JSON, %zu rows, %llu frames\n", j.size(), sv.tracker().size(), (unsigned long long)sv.tracker().frames());
        CHECK(has(j, "\"type\":\"sondes\"") && has(j, "\"band\":\"mid\"") && has(j, "\"lo\":402000000"), "the report's head");
        for (auto s : ser) CHECK(has(j, std::string("\"serial\":\"") + s + "\""), "row %s", s);
        CHECK(sv.tracker().size() == 3, "%zu rows", sv.tracker().size());
        CHECK(sv.tracker().frames() >= 30, "%llu frames of 36", (unsigned long long)sv.tracker().frames());
        CHECK(has(j, "\"lat\":50.") && has(j, "\"lat\":52."), "positions");
        CHECK(!has(j, "\"lat\":51."), "the encrypted sonde has no position");
        CHECK(has(j, "\"enc\":true"), "…and says it is encrypted");
        CHECK(has(j, "\"climb\":-12.0") && has(j, "\"climb\":5.0"), "climb rates");
        CHECK(has(j, "\"track\":[["), "tracks");
        CHECK(!has(j, "\"temp\""), "no temperature after 12 of 51 calibration subframes");
        CHECK(has(j, "\"cal\":1"), "the calibration count");
        CHECK(has(j, "\"chans\":[{\"hz\":40"), "the channels being demodulated");
        CHECK(!has(j, "nan") && !has(j, "inf"), "no NaN / inf");
        CHECK(sv.dropped() == 0, "no block dropped (%llu)", (unsigned long long)sv.dropped());
        sv.stop();
        CHECK(!sv.running(), "stopped");
    }
    std::printf("3. a minute of one sonde (1 MS/s): the calibration completes, the temperature appears\n");
    {
        Service sv;
        sv.start(*bandById("mid"), hw, 1.0e6);
        std::vector<vibers41tx::Sonde> ss; ss.emplace_back(5);
        ss[0].serial = "S5550001"; ss[0].tempC = -33.4; ss[0].frame0 = 51 * 40;   // ★ frame numbers from subframe 0
        run(sv, 1.0e6, hw, ss, { 403.1e6 }, 56);
        const std::string j = sv.report(*bandById("mid"), std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count());
        CHECK(has(j, "\"cal\":51"), "all 51 subframes");
        CHECK(has(j, "\"temp\":-33.4"), "temperature −33.4 °C: %s", j.substr(0, 400).c_str());
        CHECK(has(j, "\"txHz\":4033"), "the sonde's own frequency (403.3 MHz in its calibration)");
        sv.stop();
    }
    std::printf("3b. b101 the PTU is HELD on the ground: no fix ever + start phase → no temperature, \"ptuHeld\"; the raw counts ride\n");
    {
        vibers41tx::Sonde s(9); s.serial = "S4440001"; s.tempC = 8.5;
        std::memcpy(s.cal + 0x218, "RS41-SGP  ", 10);                 // ★ b101 the type string, the kill timer, the countdown
        s.cal[0x316] = uint8_t(30600 & 0xFF); s.cal[0x317] = uint8_t(30600 >> 8);
        s.cal[0x320] = 0xFF; s.cal[0x321] = 0xFF;                      // countdown inactive
        Tracker t;
        for (int k = 0; k < 52; ++k) {
            auto fb = vibers41tx::frameClear(s, k);
            Frame f; f.len = 320; parse(fb.data(), f);
            f.posOk = false; f.statusFlags = 0;                    // on the ground: no fix, start phase
            t.add(f, 100 + k);
        }
        std::string j = t.json(152);
        CHECK(!has(j, "\"temp\"") && has(j, "\"ptuHeld\":true") && has(j, "\"flight\":false"), "held before launch: %s", j.substr(0, 300).c_str());
        CHECK(has(j, "\"ptuc\":["), "the raw counts are in the report");
        CHECK(has(j, "\"model\":\"RS41-SGP\"") && has(j, "\"killTimer\":30600") && !has(j, "killIn") && has(j, "\"intT\":"),
              "the type, the kill timer (no countdown while inactive), the inside temperature: %s", j.substr(0, 400).c_str());
        auto fb = vibers41tx::frameClear(s, 52);
        Frame f; f.len = 320; parse(fb.data(), f); f.statusFlags = 1;   // flight mode, still no fix
        f.posOk = false; t.add(f, 153);
        j = t.json(153);
        CHECK(has(j, "\"temp\":8.5") && !has(j, "ptuHeld"), "flight mode: shown (%s)", j.substr(0, 300).c_str());
        // a reading ON its reference is not a reading (vibe_rs41.h onReference)
        Calibration cal; for (int i = 0; i < kCalSubframes; ++i) cal.add(i, s.cal + 16 * i);
        uint32_t m[12] = { 160000, 160000, 230000 };
        CHECK(!std::isfinite(temperature(cal, m)), "main count = reference 1: no temperature");
        m[0] = 160002; CHECK(!std::isfinite(temperature(cal, m)), "2 counts from it: none");
        m[0] = 160050; CHECK(std::isfinite(temperature(cal, m)), "50 counts from it: a reading");
    }
    std::printf("4. the table's bounds\n");
    {
        Tracker t;
        Frame f; f.statusOk = true; f.posOk = true; f.lat = 50; f.lon = 0; f.alt = 100; f.vE = f.vN = 0; f.vU = 5;
        for (int i = 0; i < 100; ++i) { char b[9]; std::snprintf(b, sizeof b, "S%07d", i); f.serial = b; t.add(f, 1000 + i); }
        CHECK(t.size() == Tracker::maxRows(), "%zu rows (64 at most)", t.size());
        const std::string j = t.json(1100);
        CHECK(!has(j, "S0000000") && has(j, "S0000099"), "the oldest went");
        Tracker u;
        f.serial = "S7777777";
        for (int i = 0; i < 2000; ++i) { f.alt = 100 + 60.0 * i; u.add(f, 5000 + i); }
        const std::string k = u.json(7000, 1e9, 10000);
        size_t pts = 0; for (size_t p = k.find("],["); p != std::string::npos; p = k.find("],[", p + 1)) ++pts;
        CHECK(pts + 1 <= Tracker::kMaxTrack && pts + 1 >= Tracker::kMaxTrack / 2, "%zu track points kept (≤ 400)", pts + 1);
        CHECK(has(k, "120040]"), "the newest point is the last one");
        const std::string m = u.json(7000, 1e9, 100);
        size_t p2 = 0; for (size_t p = m.find("],["); p != std::string::npos; p = m.find("],[", p + 1)) ++p2;
        CHECK(p2 + 1 <= 101, "the report's track thinned to %zu points", p2 + 1);
        CHECK(has(m, "120040]"), "…still ending on the newest");
        CHECK(u.json(1e9, 3600).find("S7777777") == std::string::npos, "a sonde unheard for hours leaves the report");
        // ★★★ beta96 maps2 the gallery's day card (vibe_posgal.h) is fed from heardSondes: the newest position, the highest
        const auto hs = u.heardSondes(7000, 120, 10);
        CHECK(hs.size() == 1 && hs[0].serial == "S7777777" && std::fabs(hs[0].alt - (100 + 60.0 * 1999)) < 1 && std::fabs(hs[0].maxAlt - hs[0].alt) < 1
              && std::fabs(hs[0].last - 6999) < 1e-6 && std::fabs(hs[0].first - 5000) < 1e-6, "heardSondes: its serial, newest altitude, highest, first / last heard");
        CHECK(u.heardSondes(1e9, 120, 10).empty(), "heardSondes: nothing heard in the last 2 minutes");
        CHECK(t.heardSondes(1100, 1e9, 5).size() == 5 && t.heardSondes(1100, 1e9, 5)[0].serial == "S0000099", "heardSondes: bounded, newest first");
    }
    std::printf("5. b101 the calibration fragments survive a restart (vibe_rs41_calstore.h)\n");
    {
        char tmpl[] = "/tmp/vibe-rs41cal-XXXXXX";
        const std::string dir = ::mkdtemp(tmpl) ? std::string(tmpl) : std::string("/tmp");
        const std::string path = dir + "/.sondes-cal.dat";
        const double T = 1.8e9;
        vibers41tx::Sonde a(21); a.serial = "S6660001"; a.tempC = -20.5; a.frame0 = 51 * 40;   // ★ subframe k on frame k
        vibers41tx::Sonde b(22); b.serial = "T6660002"; b.tempC = 14.0; b.frame0 = 51 * 40;
        CHECK(std::memcmp(a.cal + 16 * 5, b.cal + 16 * 5, 16) != 0 || std::memcmp(a.cal + 16 * 7, b.cal + 16 * 7, 16) != 0, "the two sondes' calibrations differ");
        auto frame = [](const vibers41tx::Sonde& s, int k) { auto fb = vibers41tx::frameClear(s, k); Frame f; f.len = 320; parse(fb.data(), f); f.statusFlags = 1; return f; };
        {
            CalStore cs; cs.setPath(path, T);
            Tracker t; t.setCalStore(&cs);
            for (int k = 0; k < 20; ++k) { t.add(frame(a, k), T + k); cs.flushIfDue(T + k); }          // 20 of A's 51
            for (int k = 20; k < 30; ++k) { t.add(frame(b, k), T + k); cs.flushIfDue(T + k); }         // 10 of B's (others)
            const std::string j = t.json(T + 30);
            CHECK(has(j, "\"cal\":20") && has(j, "\"cal\":10") && !has(j, "\"temp\""), "partial sets, no temperature: %s", j.substr(0, 300).c_str());
            CHECK(cs.writes() == 1, "one write in the first minute, not one per fragment (%llu)", (unsigned long long)cs.writes());
            for (int k = 0; k < 20; ++k) t.add(frame(a, k), T + 31 + k);                                   // repeats: nothing new
            CHECK(cs.flushIfDue(T + 120) && cs.writes() == 2, "a minute on: the 29 newer fragments written once (%llu)", (unsigned long long)cs.writes());
            const uint64_t w = cs.writes();
            for (int k = 0; k < 20; ++k) t.add(frame(a, k), T + 200 + k);
            CHECK(!cs.flushIfDue(T + 400) && cs.writes() == w && !cs.dirty(), "fragments already held write nothing");
            t.add(frame(a, 20), T + 401);
            CHECK(cs.flush(T + 402) && cs.writes() == w + 1, "the stop writes what is new");
            CHECK(cs.count("S6660001") == 21 && cs.count("T6660002") == 10, "held per serial: %d / %d", cs.count("S6660001"), cs.count("T6660002"));
        }
        struct stat st{}; ::stat(path.c_str(), &st);
        std::printf("   the file: %lld bytes for 2 sondes\n", (long long)st.st_size);
        CHECK(st.st_size == 8 + 2 * (long long)CalStore::kRec, "848 B a sonde (%lld)", (long long)st.st_size);
        {   // ★ the RESTART: a new process — the table empty, the store read back
            CalStore cs; cs.setPath(path, T + 600);
            Tracker t; t.setCalStore(&cs);
            t.add(frame(a, 21), T + 600);
            std::string j = t.json(T + 600);
            CHECK(has(j, "\"cal\":22,\"calOf\":51") && !has(j, "\"temp\""), "carries on at 22 of 51 after the restart: %s", j.substr(0, 200).c_str());
            for (int k = 22; k < 51; ++k) { t.add(frame(a, k), T + 601 + k); cs.flushIfDue(T + 601 + k); }
            j = t.json(T + 660);
            CHECK(has(j, "\"cal\":51") && has(j, "\"temp\":-20.5"), "…to 51, and the PTU appears (−20.5 °C): %s", j.substr(0, 300).c_str());
            CHECK(cs.writes() >= 1 && cs.count("S6660001") == 51, "the completed set written at once (%llu writes)", (unsigned long long)cs.writes());
            t.add(frame(b, 31), T + 700);
            j = t.json(T + 700);
            const size_t bi = j.find("T6660002");
            const std::string row = bi == std::string::npos ? std::string() : j.substr(bi, j.find("{\"serial\"", bi) - bi);
            CHECK(has(row, "\"cal\":11") && !has(row, "\"temp\""), "the other sonde keeps its OWN 10 + 1 — never A's fragments: %s", row.substr(0, 160).c_str());
        }
        {   // ★ a restored copy of subframe 50 (the kill COUNTDOWN, run-time) is never shown as the countdown
            CalStore cs; cs.setPath(path, T + 800);
            Calibration c; CHECK(cs.seed("S6660001", c) == 51 && c.complete(), "the whole set seeds a new row");
            CHECK(c.killCountdownS() == -1, "the restored countdown is not shown (only a live subframe 50)");
            const Frame f0 = frame(a, 0);
            CHECK(f0.ptuOk && std::fabs(temperature(c, f0.meas) - (-20.5)) < 0.05, "a restored whole set gives the right temperature");
        }
        {   // ★ bounds: rubbish refused, three days unheard dropped, a corrupt file reads as nothing
            CalStore cs; cs.setPath(path, T + 3 * 86400 + 4000);
            CHECK(cs.size() == 0, "three days unheard: dropped (%zu)", cs.size());
            uint8_t z[16] = {0};
            cs.note("bad", 3, z, T); cs.note("s1234567", 3, z, T); cs.note("S1234567", 51, z, T);
            CHECK(cs.size() == 0, "an implausible serial or subframe is never kept");
            if (FILE* f = std::fopen(path.c_str(), "wb")) { std::fputs("RSC1\xff\xff\xff\x7fgarbage", f); std::fclose(f); }
            CalStore c2; c2.setPath(path, T);
            CHECK(c2.size() == 0, "a corrupt file reads as nothing");
        }
        ::unlink(path.c_str()); ::unlink((path + ".lock").c_str()); ::rmdir(dir.c_str());
    }
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
