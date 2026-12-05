// test-thermal.cpp — overheating protection judged by each device's OWN limits (vibe_thermal.h), never a fixed °C.
//
// Fake sysfs trees (an A64-like board with a 110 °C critical trip, a Pi 500, an x86 with no usable trips, the Lenovo's
// hot-75/critical-80 skin sensors) and stubbed macOS / Android states. The cases Stuart named:
//   · a Mac at 95 °C with thermalState nominal → no warning (the verdict never consults the °C figure on a Mac — b101 now reads one, vibe_mac_sensors.h);
//   · a FANLESS Mac at 'serious' through a long benchmark → no warning, nothing shed, nothing deferred;
//   · the device's own warnings never shed anything — ONLY the owner's Setup › CPU rule does (Stuart 12-03):
//       off (the default) → no shedding at any temperature; on at 90 → sheds at 90, restores below ~85;
//       no temperature sensor → the rule can never trip (the setup page greys it: json "sensor":false).
#include "vibe_thermal.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

namespace fs = std::filesystem;
namespace vt = vibethermal;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }

static std::string g_base;
static std::string tree(const std::string& name) {
    const std::string r = g_base + "/" + name;
    fs::remove_all(r);
    fs::create_directories(r);
    return r;
}
static void zone(const std::string& root, int i, const std::string& type, long milliC,
                 const std::vector<std::pair<std::string, long>>& trips) {
    const std::string d = root + "/sys/class/thermal/thermal_zone" + std::to_string(i) + "/";
    fs::create_directories(d);
    std::ofstream(d + "type") << type << "\n";
    std::ofstream(d + "temp") << milliC << "\n";
    for (size_t t = 0; t < trips.size(); t++) {
        std::ofstream(d + "trip_point_" + std::to_string(t) + "_type") << trips[t].first << "\n";
        std::ofstream(d + "trip_point_" + std::to_string(t) + "_temp") << trips[t].second << "\n";
    }
}
static void setTemp(const std::string& root, int i, long milliC) {
    std::ofstream(root + "/sys/class/thermal/thermal_zone" + std::to_string(i) + "/temp") << milliC << "\n";
}

/** A fresh monitor on a tree; each poll is 20 s after the last, so the rate limit never hides a change. */
struct Rig {
    vt::Monitor m;
    int64_t t = 0;
    explicit Rig(const std::string& root) { m.testRoot(root); m.testMac(-1); m.testAndroid(-1); }
    vt::Verdict poll() { t += 20000; return m.poll(t); }
};

static void a64() {
    std::printf("A64-like bare board (passive 75, hot 90, critical 110):\n");
    const std::string r = tree("a64");
    zone(r, 0, "cpu0-thermal", 60000, { {"passive", 75000}, {"hot", 90000}, {"critical", 110000} });
    zone(r, 1, "gpu0-thermal", 55000, { {"critical", 110000} });
    Rig g(r);
    const vt::ZoneLimits L = vt::limitsOf(vt::readZones(r)[0]);
    ok(L.ok && L.critC == 110 && L.hotAt == 90 && L.critAt == 100, "limits read from its own trips: hot at 90, critical step at 100 (110 − 10)");
    ok(g.poll().level == vt::Normal, "60 °C → normal");
    setTemp(r, 0, 80000);
    ok(g.poll().level == vt::Normal, "80 °C, past passive (throttling starts — normal) → still normal");
    setTemp(r, 0, 91000);
    vt::Verdict v = g.poll();
    ok(v.level == vt::Hot && v.ownerText.empty(), "91 °C, past its own 'hot' → Hot, no owner warning");
    setTemp(r, 0, 100000);
    v = g.poll();
    ok(v.level == vt::Critical, "100 °C (the Mac Ha box's last reading) → Critical");
    ok(v.ownerText == "CPU close to its shutdown limit (100 of 110 \xc2\xb0" "C) \xe2\x80\x94 this server needs cooling",
       "the warning names the device's own limit: \"" + v.ownerText + "\"");
    setTemp(r, 0, 97000);
    ok(g.poll().level == vt::Critical, "97 °C: inside the 5 °C hysteresis → still Critical (no flapping)");
    setTemp(r, 0, 94000);
    ok(g.poll().level == vt::Hot, "94 °C: clear of 100 − 5 → back to Hot");
    setTemp(r, 0, 86000);
    ok(g.poll().level == vt::Hot, "86 °C: inside Hot's hysteresis (90 − 5) → still Hot");
    setTemp(r, 0, 84000);
    ok(g.poll().level == vt::Normal, "84 °C → Normal");
    const std::string j = vt::json(g.m.last(), vt::OwnerRule{}, false, 84);
    ok(j.find("\"limitC\":110.0") != std::string::npos && j.find("\"zone\":\"cpu0-thermal\"") != std::string::npos,
       "admin JSON carries the zone and its limit: " + j);
}

static void pi500() {
    std::printf("Pi 500 (cpu-thermal critical 110, fan trips 50/60/67.5/75; firmware throttles ~80–85):\n");
    const std::string r = tree("pi500");
    zone(r, 0, "cpu-thermal", 84000, { {"critical", 110000}, {"active", 50000}, {"active", 60000}, {"active", 67500}, {"active", 75000} });
    Rig g(r);
    ok(g.poll().level == vt::Normal, "84 °C under load → normal (fan trips are not limits)");
    g.m.notePiBits(0x80008);   // soft temperature limit active now (bit 3) + occurred — ordinary throttling
    ok(g.poll().level == vt::Normal, "firmware soft limit (bit 3) → normal: throttling is the Pi coping");
    g.m.notePiBits(0x50005);   // throttled now WITH under-voltage now → power, not heat
    ok(g.poll().level == vt::Normal, "throttled + under-voltage (0x50005) → not a heat verdict");
    g.m.notePiBits(0x6000e);   // throttled now, capped, soft limit, no under-voltage → held at its temperature limit
    vt::Verdict v = g.poll();
    ok(v.level == vt::Hot && !v.ownerText.empty(), "throttled NOW without under-voltage (the active flag) → Hot, and the owner is told: \"" + v.ownerText + "\"");
    ok(v.limitC == 110, "…the admin figures still come from the trips (limit 110 °C)");
    g.m.notePiBits(0);
    setTemp(r, 0, 101000);
    ok(g.poll().level == vt::Critical, "101 °C (within 10 of its critical 110) → Critical");
}

static void x86NoTrips() {
    std::printf("x86 with no usable trips (x86_pkg_temp reports -274000; iwlwifi INT_MIN):\n");
    const std::string r = tree("x86");
    zone(r, 0, "x86_pkg_temp", 98000, { {"passive", -274000}, {"passive", -274000} });
    zone(r, 1, "iwlwifi_1", 49000, { {"passive", -2147483648L} });
    Rig g(r);
    const vt::Verdict v = g.poll();
    ok(v.level == vt::Normal && !v.known, "98 °C with no published limit → no verdict, no warning (better silent than crying wolf)");
    ok(!vt::ruleTripped(vt::OwnerRule{}, 98, false), "…and with the rule off, 98 °C sheds nothing");
}

static void lenovo() {
    std::printf("Lenovo (acpitz crit 119, SEN1 passive 65 / hot 75 / crit 80, TCPU hot = passive = crit = 110):\n");
    const std::string r = tree("lenovo");
    zone(r, 0, "acpitz", 42000, { {"critical", 119000}, {"active", 71000} });
    zone(r, 1, "SEN1", 42050, { {"critical", 80050}, {"hot", 75050}, {"passive", 65050} });
    zone(r, 7, "TCPU", 46050, { {"critical", 110050}, {"hot", 110050}, {"passive", 110050} });
    Rig g(r);
    ok(g.poll().level == vt::Normal, "idle → normal");
    const auto zs = vt::readZones(r);
    ok(zs.size() == 3, "the zone scan steps over the gap (zones 2–6 absent) to find TCPU");
    const vt::ZoneLimits s1 = vt::limitsOf(zs[1]);
    ok(s1.critAt > 75 && s1.critAt < 76 && s1.hotAt > 65 && s1.hotAt < 66,
       "SEN1: hot inside the margin → Critical from its own hot (75), Hot from its passive (65)");
    const vt::ZoneLimits tc = vt::limitsOf(zs[2]);
    ok(tc.critAt > 100 && tc.critAt < 101, "TCPU: hot/passive equal to critical are ignored → Critical at 100");
    setTemp(r, 7, 96000);
    ok(g.poll().level == vt::Hot, "TCPU at 96 °C (critical 110) → Hot, not warned");
}

static void macs() {
    std::printf("macOS (thermal pressure, never a temperature):\n");
    {
        Rig g(tree("mac-empty"));
        g.m.testMac(0);
        const vt::Verdict v = g.poll();
        ok(v.level == vt::Normal && v.ownerText.empty(),
           "M5 Pro at 95 °C with thermalState nominal → no warning (the temperature is not even consulted)");
        g.m.testMac(1);
        ok(g.poll().level == vt::Normal, "'fair' → nothing");
    }
    {
        // ★★ The fanless M1 Air through a long benchmark: 'serious' the whole time, rule ticked but no sensor reading (NaN).
        Rig g(tree("mac-air"));
        g.m.testMac(2);
        vt::Shedder sh;
        const vt::OwnerRule ruleOn{ true, 90 };          // even with the owner's rule ticked: no reading = nothing to trip it
        bool depth = false; int steps = 0, acts = 0; bool warned = false;
        for (int s = 0; s < 45 * 60; s += 2) {            // 45 minutes, every health tick
            const vt::Verdict v = g.m.poll(1000000 + (int64_t)s * 1000);
            warned |= !v.ownerText.empty();
            const auto a = sh.tick(1000000 + (int64_t)s * 1000, ruleOn, NAN, steps, depth, true);
            if (a != vt::Shedder::Act::Hold) acts++;
            if (a == vt::Shedder::Act::TrimDepth) depth = true;
        }
        ok(g.m.last().level == vt::Hot, "fanless Air at 'serious' → Hot (information)");
        ok(!warned, "…no owner warning, no banner, for 45 minutes");
        ok(acts == 0 && !depth && !sh.shedding(), "…nothing trimmed, nothing paused, nothing deferred (no sensor for the rule)");
        ok(vt::json(g.m.last(), ruleOn, false, NAN).find("\"sensor\":false") != std::string::npos,
           "…and the admin JSON says there is no sensor, so Setup greys the option");
    }
    {
        Rig g(tree("mac-crit"));
        g.m.testMac(3);
        const vt::Verdict v = g.poll();
        ok(v.level == vt::Critical && !v.ownerText.empty(), "'critical' → the owner warning: \"" + v.ownerText + "\"");
        vt::Shedder sh;
        ok(sh.tick(1, vt::OwnerRule{}, NAN, 0, false, true) == vt::Shedder::Act::Hold, "…which sheds nothing by itself (information only)");
    }
}

static void android() {
    std::printf("Android (AThermal status):\n");
    Rig g(tree("android"));
    g.m.testAndroid(2);
    ok(g.poll().level == vt::Normal, "MODERATE → nothing");
    g.m.testAndroid(3);
    ok(g.poll().level == vt::Hot, "SEVERE → Hot (quiet)");
    g.m.testAndroid(4);
    ok(g.poll().level == vt::Critical, "CRITICAL → Critical");
    g.m.testAndroid(-1);
    const vt::Verdict v = g.poll();
    ok(v.level == vt::Normal && !v.known, "API absent (Android < 11) → no verdict");
}

static void ownerRule() {
    std::printf("The owner's rule \"Reduce Decoder Load when system gets warm\" (Setup \xe2\x80\xba CPU):\n");
    ok(!vt::ruleOn().load() && vt::ruleAtC().load() == 90, "defaults: OFF, 90 \xc2\xb0" "C");
    {
        vt::Shedder sh; int acts = 0;
        for (int c = 40; c <= 120; c++)
            for (int k = 0; k < 40; k++) if (sh.tick((int64_t)(c * 100 + k) * 2000, vt::OwnerRule{ false, 90 }, c, 0, false, true) != vt::Shedder::Act::Hold) acts++;
        ok(acts == 0 && !sh.shedding(), "OFF → no shedding at any temperature, 40 to 120 \xc2\xb0" "C");
    }
    ok(vt::clampRuleC(20) == 40 && vt::clampRuleC(200) == 125 && vt::clampRuleC(75) == 75, "the owner's number is kept to 40\xe2\x80\x93" "125 \xc2\xb0" "C");
    ok(!vt::ruleTripped(vt::OwnerRule{ true, 90 }, NAN, false), "no sensor (NaN) → never trips");
}

static void shedding() {
    std::printf("The shedding steps (rule ON at 90 \xc2\xb0" "C, an A64 heating then cooling):\n");
    vt::Shedder sh;
    const vt::OwnerRule r{ true, 90 };
    int64_t t = 0; int steps = 0; bool depth = false;
    auto run = [&](double c, int secs, bool canShed = true, vt::OwnerRule rr = vt::OwnerRule{ true, 90 }) {
        for (int s = 0; s < secs; s += 2) {
            t += 2000;
            const auto a = sh.tick(t, rr, c, steps, depth, canShed);
            if (a == vt::Shedder::Act::TrimDepth) depth = true;
            else if (a == vt::Shedder::Act::ShedNext) steps++;
            else if (a == vt::Shedder::Act::GiveBack) steps--;
            else if (a == vt::Shedder::Act::UntrimDepth || a == vt::Shedder::Act::GiveBackAll) { depth = false; steps = 0; }
        }
    };
    (void)r;
    run(89, 120);
    ok(!depth && !sh.shedding(), "89 \xc2\xb0" "C → nothing (below the owner's 90)");
    run(90, 2);
    ok(depth && steps == 0 && sh.shedding(), "90 \xc2\xb0" "C → depth first, at once; benchmark and updates wait (shedding)");
    run(91, 54);
    ok(steps == 0, "no decoder paused inside the first minute");
    run(91, 8);
    ok(steps == 1, "a minute on, still warm → one decoder paused");
    run(91, 120);
    ok(steps == 3, "one more each minute while it does not cool (3 after three minutes)");
    run(90, 60);
    ok(steps == 3, "cooling \xe2\x89\xa5 1 \xc2\xb0" "C since the last step → no further step (it is working)");
    run(90, 62);
    ok(steps == 4, "… but stalled at 90 for another minute → the next step");
    run(92, 600, false);
    ok(steps == 4 && sh.shedding(), "nothing left to pause → holds (never a listener)");
    run(86, 300);
    ok(steps == 4 && sh.shedding(), "86 \xc2\xb0" "C: inside the 5 \xc2\xb0" "C hysteresis → nothing given back yet");
    run(84, 58);
    ok(steps == 4 && !sh.shedding(), "84 \xc2\xb0" "C: released (benchmark and updates may run), first give-back waits a minute");
    run(84, 4);
    ok(steps == 3, "a calm minute below 85 → one step back");
    run(84, 3 * 60 + 2);
    ok(steps == 0 && depth, "…then one a minute, in reverse");
    run(84, 62);
    ok(!depth, "…the depth last");
    run(95, 130);
    ok(depth && steps >= 1, "warm again → shedding again");
    run(95, 2, true, vt::OwnerRule{ false, 90 });
    ok(!depth && steps == 0 && !sh.shedding(), "the owner unticks it → everything back at once");
}

/** ★★★ b101 (audit 12-05) the rule on a phone with no readable CPU sensor: Android's thermal status stands in (ruleReading). */
static void androidRule() {
    std::printf("The owner's rule on Android with no readable sensor (Android's thermal status, ruleReading):\n");
    const vt::OwnerRule r{ true, 90 };
    ok(vt::ruleReading(71.5, 4, 90) == 71.5, "a real sensor always wins (a TV box whose thermal zone an app may read)");
    ok(std::isnan(vt::ruleReading(NAN, -1, 90)) && !vt::ruleTripped(r, vt::ruleReading(NAN, -1, 90), true), "no sensor and no status (Android 10 or older) \xe2\x86\x92 never trips");
    for (int st = 0; st <= 2; st++) ok(!vt::ruleTripped(r, vt::ruleReading(NAN, st, 90), false), ("status " + std::to_string(st) + " (NONE / LIGHT / MODERATE) never STARTS it").c_str());
    ok(vt::ruleTripped(r, vt::ruleReading(NAN, 3, 90), false) && vt::ruleTripped(r, vt::ruleReading(NAN, 6, 90), false), "SEVERE or worse trips it");
    ok(vt::ruleTripped(r, vt::ruleReading(NAN, 2, 90), true), "MODERATE holds it once tripped (inside the hysteresis band)");
    ok(!vt::ruleTripped(r, vt::ruleReading(NAN, 1, 90), true) && !vt::ruleTripped(r, vt::ruleReading(NAN, 0, 90), true), "LIGHT / NONE release it");
    ok(vt::ruleTripped(vt::OwnerRule{ true, 40 }, vt::ruleReading(NAN, 3, 40), false) && vt::ruleTripped(vt::OwnerRule{ true, 125 }, vt::ruleReading(NAN, 3, 125), false),
       "the owner's number does not matter there (40 or 125 alike)");
    // the steps: SEVERE sheds depth at once and one decoder a minute; MODERATE holds; NONE gives back
    vt::Shedder sh; int64_t t = 0; int steps = 0; bool depth = false;
    auto run = [&](int st, int secs) {
        for (int s = 0; s < secs; s += 2) {
            t += 2000;
            const auto a = sh.tick(t, r, vt::ruleReading(NAN, st, 90), steps, depth, true);
            if (a == vt::Shedder::Act::TrimDepth) depth = true;
            else if (a == vt::Shedder::Act::ShedNext) steps++;
            else if (a == vt::Shedder::Act::GiveBack) steps--;
            else if (a == vt::Shedder::Act::UntrimDepth || a == vt::Shedder::Act::GiveBackAll) { depth = false; steps = 0; }
        }
    };
    run(3, 2);
    ok(depth && steps == 0, "SEVERE \xe2\x86\x92 depth first, at once");
    run(3, 122);
    ok(steps == 2, "\xe2\x80\xa6then one decoder a minute while it stays SEVERE");
    run(2, 300);
    ok(steps == 2 && sh.shedding(), "MODERATE \xe2\x86\x92 holds what it has shed");
    run(0, 4 * 60);
    ok(steps == 0 && !sh.shedding(), "NONE \xe2\x86\x92 released, given back a step a minute");
}

int main() {
    char tmpl[] = "/tmp/vibe-thermal-XXXXXX";
    if (!mkdtemp(tmpl)) { std::perror("mkdtemp"); return 2; }
    g_base = tmpl;
    a64(); pi500(); x86NoTrips(); lenovo(); macs(); android(); ownerRule(); shedding(); androidRule();
    fs::remove_all(g_base);
    std::printf(fails ? "\n%d FAILED\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
