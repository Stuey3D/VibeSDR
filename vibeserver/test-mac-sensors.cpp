// test-mac-sensors.cpp — the macOS CPU temperature / clock logic (vibe_mac_sensors.h): which sensors count, how they
// are averaged, how a frequency table is read and matched to a cluster. Pure logic, runs anywhere; on a Mac it also
// prints one LIVE reading (never a pass/fail — a CI Mac or a VM may have no sensors, which must read "not available").
#include "vibe_mac_sensors.h"

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

namespace ms = vibemacsensors;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }
static bool near(double a, double b) { return std::fabs(a - b) < 1e-6; }

static std::vector<uint8_t> blob(const std::vector<uint32_t>& freqs) {
    std::vector<uint8_t> b;
    for (uint32_t f : freqs) {
        for (int i = 0; i < 4; i++) b.push_back((uint8_t)(f >> (8 * i)));
        for (int i = 0; i < 4; i++) b.push_back(i == 1 ? 3 : 0);   // a voltage
    }
    return b;
}

int main() {
    std::printf("SMC key / HID name selection\n");
    ok(ms::smcCpuKey("Tp00") && ms::smcCpuKey("Te05"), "Tp?? and Te?? are CPU core keys");
    ok(!ms::smcCpuKey("Tg08") && !ms::smcCpuKey("TB0T") && !ms::smcCpuKey("Tp0") && !ms::smcCpuKey("TfC0"),
       "GPU (Tg), battery (TB), short keys and Tf are not");
    ok(ms::hidCpuDie("PMU tdie1") && ms::hidCpuDie("PMU tdie14") && ms::hidCpuDie("pACC MTR Temp Sensor2")
       && ms::hidCpuDie("eACC MTR Temp Sensor0"), "PMU tdie<n> and the M1's pACC/eACC sensors are CPU dies");
    ok(!ms::hidCpuDie("PMU tdev1") && !ms::hidCpuDie("PMU tcal") && !ms::hidCpuDie("gas gauge battery")
       && !ms::hidCpuDie("NAND CH0 temp") && !ms::hidCpuDie("GPU MTR Temp Sensor1") && !ms::hidCpuDie("PMU tdie"),
       "tdev, tcal, battery, NAND, GPU are not");

    std::printf("averaging (the headline = average of the core sensors, as iStat Menus shows it)\n");
    {
        // The M5 Pro's shape: 15 core keys first (63–66), then cooler Tp keys iStat does not list, plus a GPU key.
        std::vector<ms::Reading> rs;
        for (int i = 0; i < 15; i++) rs.push_back({"Tp0" + std::string(1, (char)('A' + i)), 63.0 + (i % 4)});
        for (int i = 0; i < 8; i++) rs.push_back({"Tp1" + std::string(1, (char)('A' + i)), 58.0});
        rs.insert(rs.begin() + 3, {"Tg08", 99.0});
        const auto t = ms::pickSmc(rs, 15);
        double sum = 0; for (int i = 0; i < 15; i++) sum += 63.0 + (i % 4);
        ok(t.ok && t.n == 15 && near(t.avgC, sum / 15) && near(t.maxC, 66.0) && t.source == "smc",
           "first hw.physicalcpu core keys, GPU key ignored, average + hottest");
        const auto all = ms::pickSmc(rs, 0);
        ok(all.ok && all.n == 23, "core count unknown → every core key");
        const auto few = ms::pickSmc(rs, 40);
        ok(few.n == 23, "fewer keys than cores → all of them");
    }
    {
        std::vector<ms::Reading> rs = {{"Tp00", 60}, {"Tp01", -9201.1}, {"Tp02", 0.0}, {"Tp03", 140.0}, {"Tp04", NAN}, {"Tp05", 70}};
        const auto t = ms::pickSmc(rs, 3);
        ok(t.ok && t.n == 2 && near(t.avgC, 65.0) && near(t.maxC, 70.0), "out of 10–130 °C or NaN = skipped, not counted");
        ok(!ms::pickSmc({}, 15).ok && !ms::pickSmc({{"Tp00", -5}}, 15).ok, "nothing plausible → not available");
    }
    {
        std::vector<ms::Reading> rs = {{"PMU tdie1", 58.6}, {"PMU tdie1", 59.4}, {"PMU tdev1", -9201.1}, {"PMU tcal", 51.8},
                                       {"gas gauge battery", 34}, {"PMU tdie8", 59.9}};
        const auto t = ms::pickHid(rs);
        ok(t.ok && t.n == 3 && near(t.maxC, 59.9) && near(t.avgC, (58.6 + 59.4 + 59.9) / 3) && t.source == "hid",
           "HID fallback: tdie only, every PMU's copy counted");
    }

    std::printf("frequency tables\n");
    {
        const auto k = blob({1308000, 1620000, 4608000});                    // M4+: kHz
        const auto t = ms::parseFreqTableMHz(k.data(), k.size());
        ok(t.size() == 3 && near(t[0], 1308) && near(t[2], 4608), "kHz table (M5 Pro voltage-states5-sram)");
        const auto h = blob({600000000u, 972000000u, 3228000000u});           // M1–M3: Hz
        const auto th = ms::parseFreqTableMHz(h.data(), h.size());
        ok(th.size() == 3 && near(th[0], 600) && near(th[2], 3228), "Hz table (M1)");
        const auto z = blob({0, 338000000u, 486000000u});                    // a GPU table starting at 0
        ok(ms::parseFreqTableMHz(z.data(), z.size()).empty(), "a 0 entry (GPU table) → rejected");
        const auto v = blob({50103, 40454, 33098});                          // the non-sram twin (not frequencies)
        ok(ms::parseFreqTableMHz(v.data(), v.size()).empty(), "small values → rejected");
        const auto d = blob({2000000, 1000000});
        ok(ms::parseFreqTableMHz(d.data(), d.size()).empty(), "decreasing → rejected");
        ok(ms::parseFreqTableMHz(nullptr, 0).empty(), "empty → rejected");
    }

    std::printf("clusters\n");
    {
        ok(ms::clusterLetter("PCPU") == 'P' && ms::clusterLetter("MCPU0") == 'M' && ms::clusterLetter("ECPU1") == 'E',
           "PCPU / MCPU0 / ECPU1 are clusters");
        ok(!ms::clusterLetter("PCPM") && !ms::clusterLetter("MCPM0_IDLE") && !ms::clusterLetter("PCPU_X"),
           "PCPM, *_IDLE are not");
        std::map<std::string, std::vector<double>> tables = {
            {"voltage-states5-sram", {1000, 2000, 3000}},
            {"voltage-states22-sram", {500, 1500}}, {"voltage-states23-sram", {500, 1500}},   // equal twins agree
        };
        using SR = ms::StateRes;
        std::vector<std::pair<std::string, std::vector<SR>>> ch = {
            {"PCPU", {{"DOWN", 0}, {"IDLE", 900}, {"V0P2", 1}, {"V1P1", 0}, {"V2P0", 3}}},
            {"PCPM", {{"DOWN", 0}, {"IDLE", 0}, {"V0P2", 50}, {"V1P1", 50}, {"V2P0", 50}}},     // not a cluster: ignored
            {"MCPU0", {{"DOWN", 0}, {"IDLE", 10}, {"V0P1", 2}, {"V1P0", 0}}},
            {"MCPU1", {{"DOWN", 100}, {"IDLE", 0}, {"V0P1", 0}, {"V1P0", 2}}},
        };
        const auto cl = ms::clusters(ch, tables, {"Super", "Performance"});
        ok(cl.size() == 2, "two groups (MCPU0 + MCPU1 = one)");
        if (cl.size() == 2) {
            ok(cl[0].letter == 'P' && cl[0].name == "Super" && near(cl[0].mhz, (1000.0 * 1 + 3000.0 * 3) / 4)
               && near(cl[0].maxMHz, 3000), "fastest first, named by hw.perflevel0, residency-weighted clock");
            ok(cl[1].letter == 'M' && cl[1].name == "Performance" && near(cl[1].mhz, (500.0 * 2 + 1500.0 * 2) / 4),
               "both M clusters' running time counted");
        }
        std::vector<std::pair<std::string, std::vector<SR>>> idle = {{"PCPU", {{"IDLE", 5}, {"V0P2", 0}, {"V1P1", 0}, {"V2P0", 0}}}};
        const auto ci = ms::clusters(idle, tables, {});
        ok(ci.size() == 1 && std::isnan(ci[0].mhz) && ci[0].name == "Performance", "idle all interval → NaN; no level names → letter name");
        auto clash = tables; clash["voltage-states9-sram"] = {700, 800, 900};
        ok(ms::clusters(ch, clash, {}).size() == 1, "two different 3-entry tables → that cluster is not guessed");
        std::vector<std::pair<std::string, std::vector<SR>>> odd = {{"PCPU", {{"IDLE", 5}, {"V0", 1}, {"V1", 1}, {"V2", 1}, {"V3", 1}}}};
        ok(ms::clusters(odd, tables, {}).empty(), "no table of the right length → not available");
        const auto mm = ms::clusters(ch, tables, {"OnlyOne"});
        ok(mm.size() == 2 && mm[0].name == "Performance" && mm[1].name == "M-cluster", "level-name count mismatch → letter names");
    }

#if defined(__APPLE__)
    std::printf("LIVE (this Mac — informational)\n");
    auto& r = ms::reader();
    const auto t0 = std::chrono::steady_clock::now();
    ms::Snapshot s = r.poll(1);
    const double ms0 = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::this_thread::sleep_for(std::chrono::milliseconds(1600));
    const auto t1 = std::chrono::steady_clock::now();
    s = r.poll(1 + 1600);
    const double ms1 = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
    if (s.temp.ok) std::printf("  CPU temp %.1f °C average of %d core sensors (%s), hottest %.1f °C\n",
                               s.temp.avgC, s.temp.n, s.temp.source.c_str(), s.temp.maxC);
    else std::printf("  CPU temp: not available\n");
    if (s.clusters.empty()) std::printf("  CPU clock: not available\n");
    for (const auto& c : s.clusters)
        std::printf("  %-12s %s MHz (table %.0f–%.0f)\n", c.name.c_str(),
                    std::isnan(c.mhz) ? "idle" : std::to_string((int)std::lround(c.mhz)).c_str(), c.minMHz, c.maxMHz);
    std::printf("  first poll (discovery) %.1f ms, steady poll %.1f ms\n", ms0, ms1);
    const ms::Snapshot cached = r.poll(1 + 1700);
    ok(cached.temp.avgC == s.temp.avgC || (std::isnan(cached.temp.avgC) && std::isnan(s.temp.avgC)), "a poll inside 10 s is the cache");
#endif
    std::printf(fails ? "FAILED: %d\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
