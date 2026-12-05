// vibe_thermal.h — ★★★ OVERHEATING PROTECTION, JUDGED BY EACH DEVICE'S OWN LIMITS (b101, 2026-12-03).
//
// ★★★ WHY. Mac Ha's PineA64 (Allwinner A64, a bare board, DietPi) ran the setup benchmark with an apt update on top, hit
//     100 °C and the kernel powered it off to save itself. Nothing on the admin page had said a word: the CPU TEMP tile
//     judged every machine against the Pi's 80 °C, and background decoding carried on at full depth throughout.
//
// ★★★ AND WHY NEVER A FIXED TEMPERATURE (Stuart, 2026-12-03): "we must be careful not to block legit high temps, Apple
//     love running their Macs at high temps, I regularly see this M5 Pro at over 90 °C and the fans are only up to 50 %."
//     And the RX888 is moving to a FANLESS M1 Air, which "may peak at over 90 °C but be absolutely fine". 90 °C is a
//     disaster on one chip and a Tuesday on another. So the only question asked here is "how close is THIS device to the
//     limit IT publishes" — and where a device publishes nothing, nothing is said. Better silent than crying wolf.
//
// ★★ THE SIGNALS, per platform (each the device's own):
//     Linux    /sys/class/thermal/thermal_zone*/trip_point_*_{type,temp}: the kernel powers the machine off when ANY zone
//              reaches its `critical` trip, so every zone with a valid critical trip is judged against its own. `hot` is
//              the device's own "too hot" notice. `passive` is where throttling STARTS — normal, never a warning.
//     Pi       the firmware's get_throttled bits (the mailbox, vibe_vcio.h — already read for the snail): throttled NOW
//              without under-voltage = the firmware holding the ARM at its temperature limit (the Pi's own "hot").
//              The soft limit (bit 3) is ordinary throttling and is not judged. The sysfs critical trip still applies.
//     macOS    the thermal PRESSURE level the kernel publishes (notify "com.apple.system.thermalpressurelevel" — the
//              value NSProcessInfo.thermalState is made from): nominal / moderate ("fair") / heavy ("serious") /
//              trapping or sleeping ("critical"). Never a temperature — there is no public API for one.
//     Android  AThermal_getCurrentThermalStatus (API 30+, looked up at run time — no link dependency): NONE / LIGHT /
//              MODERATE / SEVERE / CRITICAL / EMERGENCY / SHUTDOWN. The thermal sysfs is refused to an app (SELinux —
//              every refusal an audit line; vibe_admin.h), so it is never read there.
//     None of these → Level::Normal with known=false: no warning, no shedding, ever.
//
// ★★ THREE LEVELS — INFORMATION ONLY. They never shed anything by themselves:
//     Normal    nothing.
//     Hot       the device says it is working hard to stay cool — macOS "serious", Android SEVERE, a Linux zone past its
//               own `hot` trip (or, without one, within 2 × the margin of `critical`), the Pi firmware holding the ARM at
//               its temperature limit. A fanless Air reaches "serious" under sustained load AS DESIGNED, so this is a quiet
//               line on the admin page — except the Pi's ACTIVE throttle flag, which the owner is told about plainly.
//     Critical  the device is about to protect itself by shutting down — within kMarginC of a zone's `critical` trip,
//               macOS "critical", Android CRITICAL or worse. The owner warning on the admin page, and a line on the
//               SERVER HEALTH pill (no figures there — the pill's rule).
//
// ★★★ THE ONLY THING THAT SHEDS LOAD IS THE OWNER'S OWN RULE (Stuart, 2026-12-03, Setup › CPU):
//         Reduce Decoder Load when system gets warm  [ ]      (DEFAULT OFF)
//         Set Temperature at which this triggers     [90 °C]  (the owner's number)
//     "Default it to off as most OSes manage their temps just fine and will slow the CPU down before cooking, and even
//     with that slowdown it may still be more than enough for VibeServer. This just gives owners total control if they
//     are finding their devices are warming up too quickly for the OS to react before shutting down."
//     Ticked, at or above THEIR temperature (the CPU sensor the admin page shows): background decoding's depth first,
//     then background VFOs one a minute (chips, pictures, text, skimmers — never the distress watches, never a
//     listener), and the setup benchmark and automatic updates wait. Back in reverse, a step a minute, once the sensor
//     is kHysteresisC below their number. No sensor (a Mac, an Android app): the option is drawn greyed.
//     The warning above may SUGGEST the option; it never acts on its own.
//
// ★★ kMarginC = 10 °C, and why. (1) Time: a passively cooled SoC under a sudden full load climbs a few °C a minute near
//    its top — the A64 went from "busy" to its trip inside a benchmark — and the shedding takes a step a minute, so 10 °C
//    buys several steps before the kernel acts. (2) It sits ABOVE every place a healthy device lives: passive trips (where
//    throttling starts) are typically 20–35 °C below critical (A64 75/110, Pi 5 fans 50–75/110, the Lenovo's TCPU
//    passive = critical), and a zone whose `hot` trip sits inside the margin is judged from `hot` instead, which is the
//    device's own later word. (3) Small enough that a box merely running warm never hears it: the Pi 500 would need
//    100 °C, which its firmware never lets it reach (it throttles at 80–85).
//    kHysteresisC = 5 °C: a level (or the owner's rule) is left only when 5 °C clear of the point that raised it, so a
//    temperature sitting on a threshold cannot flap the warning or the shedding (the owner's 90 comes back below 85).
//
// ★ No thread of its own (Stuart: "keep the cost of the monitor tiny"). Monitor::poll() is called from ticks that already
//   exist and reads at most every kPollMs (15 s; 10 s while not Normal) — a few small sysfs files, or one notify read.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#if defined(__APPLE__)
#include <notify.h>
#endif
#if defined(__ANDROID__)
#include <dlfcn.h>
#endif

namespace vibethermal {

enum Level : int { Normal = 0, Hot = 1, Critical = 2 };
inline const char* levelName(Level l) { return l == Critical ? "critical" : l == Hot ? "hot" : "normal"; }

constexpr double  kMarginC     = 10.0;
constexpr double  kHysteresisC = 5.0;
constexpr int64_t kPollMs      = 15000;   ///< Normal: a read every 15 s
constexpr int64_t kPollHotMs   = 10000;   ///< not Normal: every 10 s, so the way back is seen promptly

/** ★★ THE OWNER'S RULE (Setup › CPU): shed background decoding at or above their own temperature. Default OFF, 90 °C.
 *  Applied live (vibeserver/live_settings.h copyHotServer); read by every process from these two atomics. */
struct OwnerRule { bool on = false; double atC = 90.0; };
inline std::atomic<bool>& ruleOn()  { static std::atomic<bool> v{false}; return v; }
inline std::atomic<int>&  ruleAtC() { static std::atomic<int> v{90}; return v; }
inline OwnerRule ownerRule() { OwnerRule r; r.on = ruleOn().load(); r.atC = ruleAtC().load(); return r; }
/** ★ Whether the rule is tripped in THIS process now (the health tick's Shedder) — for the admin JSON and deferrals. */
inline std::atomic<bool>& sheddingNow() { static std::atomic<bool> v{false}; return v; }
/** The owner's number, kept to a range a CPU sensor can mean (40–125 °C). */
inline int clampRuleC(int c) { return c < 40 ? 40 : c > 125 ? 125 : c; }
/** ★ Is the owner's rule tripped by this reading? `wasOn` carries the hysteresis. NaN (no sensor) never trips it. */
inline bool ruleTripped(const OwnerRule& r, double tempC, bool wasOn) {
    if (!r.on || !std::isfinite(tempC)) return false;
    return tempC >= r.atC || (wasOn && tempC > r.atC - kHysteresisC);
}

/** ★★★ b101 (audit 12-05) THE RULE ON AN ANDROID DEVICE WITH NO READABLE CPU SENSOR. Android refuses most apps the thermal
 *  sysfs (SELinux), so on most phones there is no °C at all — but Android 11+ publishes its own thermal STATUS
 *  (androidStatus: 0 NONE, 1 LIGHT, 2 MODERATE, 3 SEVERE, 4 CRITICAL …). There the owner's rule is judged by that status
 *  instead, and the Setup page says so (the number is not used):
 *      SEVERE or worse  → the reading IS their number: the rule trips, and sheds a step a minute while it stays SEVERE
 *      MODERATE         → just under it: inside the hysteresis band — holds what it has shed, never starts shedding
 *      NONE / LIGHT     → clear of the band: released, gives back a step a minute
 *  A real sensor always wins (a TV box whose thermal zone an app may read gets the owner's own °C, exactly as Linux).
 *  No sensor and no status (Android 10 or older, a container) = NaN = never trips — the page draws it greyed. Pure. */
inline double androidRuleReading(int status, int atC) {
    if (status < 0) return NAN;
    if (status >= 3) return (double)atC;
    if (status == 2) return (double)atC - 1.0;
    return (double)atC - kHysteresisC - 1.0;
}
inline double ruleReading(double sensorC, int androidStatus, int atC) {
    return std::isfinite(sensorC) ? sensorC : androidRuleReading(androidStatus, atC);
}

// ─────────────────────────────────────────────────────────────────────────────────────────────
//  Linux: the thermal zones and their trip points
// ─────────────────────────────────────────────────────────────────────────────────────────────
struct Trip { std::string type; double c = NAN; };
struct Zone { int index = -1; std::string type; double tempC = NAN; std::vector<Trip> trips; };

/** ★ A plausible reading. Drivers report "no trip" as -274000 / INT_MIN (the Lenovo's x86_pkg_temp and iwlwifi), and a
 *  broken sensor can read 0 or absurd figures; none of those may stand for a limit or a temperature. */
inline bool plausible(double c) { return std::isfinite(c) && c > -40.0 && c < 200.0; }

namespace detail {
inline std::string slurp(const std::string& path, size_t max = 64) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return std::string();
    std::string s(max, '\0');
    const size_t n = std::fread(&s[0], 1, max, f);
    std::fclose(f);
    s.resize(n);
    while (!s.empty() && (s.back() == '\n' || s.back() == ' ' || s.back() == '\r')) s.pop_back();
    return s;
}
inline double milli(const std::string& v) {
    if (v.empty()) return NAN;
    char* end = nullptr;
    const double x = std::strtod(v.c_str(), &end);
    if (end == v.c_str()) return NAN;
    return std::fabs(x) > 1000.0 ? x / 1000.0 : x;   // ★ millidegrees almost everywhere; a few drivers say degrees
}
}  // namespace detail

/** Every thermal zone under `root` (default the real /sys). Zone numbers can have gaps on some kernels, so a missing
 *  zone ends the scan only after eight in a row. */
inline std::vector<Zone> readZones(const std::string& root = "") {
    std::vector<Zone> out;
    int missing = 0;
    for (int i = 0; i < 64 && missing < 8; i++) {
        const std::string base = root + "/sys/class/thermal/thermal_zone" + std::to_string(i) + "/";
        const std::string type = detail::slurp(base + "type", 48);
        if (type.empty()) { missing++; continue; }
        missing = 0;
        Zone z; z.index = i; z.type = type;
        z.tempC = detail::milli(detail::slurp(base + "temp", 32));
        for (int t = 0; t < 16; t++) {
            const std::string tt = detail::slurp(base + "trip_point_" + std::to_string(t) + "_type", 32);
            if (tt.empty()) break;
            z.trips.push_back({ tt, detail::milli(detail::slurp(base + "trip_point_" + std::to_string(t) + "_temp", 32)) });
        }
        out.push_back(z);
    }
    return out;
}

/** ★ One zone's own limits and the two points we act at. ok = false: no valid critical (or hot) trip → never judged. */
struct ZoneLimits {
    bool ok = false;
    double critC = NAN;      ///< the shutdown limit (or, with no critical trip, the device's `hot`)
    double hotC = NAN;       ///< a valid `hot` trip below critical, else NaN
    double passiveC = NAN;   ///< the highest valid `passive` trip below critical (throttling starts), else NaN
    double critAt = NAN;     ///< Level::Critical from here
    double hotAt = NAN;      ///< Level::Hot from here
};

inline ZoneLimits limitsOf(const Zone& z) {
    ZoneLimits L;
    double crit = NAN, hot = NAN, passive = NAN;
    for (const auto& t : z.trips) {
        if (!plausible(t.c) || t.c <= 0) continue;
        if (t.type == "critical") crit = std::isnan(crit) ? t.c : std::min(crit, t.c);
        else if (t.type == "hot") hot = std::isnan(hot) ? t.c : std::min(hot, t.c);
        else if (t.type == "passive") passive = std::isnan(passive) ? t.c : std::max(passive, t.c);
    }
    if (std::isnan(crit)) {
        // ★ No critical trip but a hot one: the device's own "too hot" is the nearest thing it gives to a limit.
        if (std::isnan(hot)) return L;
        crit = hot; hot = NAN;
    }
    if (!std::isnan(hot) && hot >= crit) hot = NAN;              // ★ the Lenovo's TCPU: hot = passive = critical = 110
    if (!std::isnan(passive) && passive >= crit) passive = NAN;
    L.ok = true; L.critC = crit; L.hotC = hot; L.passiveC = passive;
    // Critical: within the margin of the shutdown limit — but never before the device's own `hot` (a zone whose hot sits
    // inside the margin, e.g. hot 75 / critical 80, is judged from hot) and never at or below where throttling starts.
    double ca = crit - kMarginC;
    if (!std::isnan(hot)) ca = std::max(ca, hot);
    if (!std::isnan(passive)) ca = std::max(ca, passive + 1.0);
    L.critAt = std::min(ca, crit);
    // Hot: the device's own `hot` trip where it gives one below that; else twice the margin from critical, but never
    // below the passive trip (throttling is the device's normal way of coping, not a reason to act).
    const bool hotTrip = !std::isnan(hot) && hot < L.critAt;
    double ha = hotTrip ? hot : crit - 2.0 * kMarginC;
    if (!hotTrip && !std::isnan(passive)) ha = std::max(ha, passive);
    L.hotAt = std::min(ha, L.critAt);
    return L;
}

/** ★ The verdict, one per poll. */
struct Verdict {
    Level level = Normal;
    bool known = false;            ///< some source answered (sysfs trips, the Pi firmware, macOS, Android)
    std::string source = "none";   ///< what decided the level: "trips" | "pi" | "macos" | "android" | "none"
    // the zone nearest its limit (trips only; NaN elsewhere)
    std::string zone;
    double tempC = NAN, limitC = NAN, critAt = NAN, hotAt = NAN;
    int platformState = -1;        ///< macOS pressure level / Android status / Pi bits, as read
    std::string ownerText;         ///< the owner's warning (Critical, or the Pi's active throttle flag), in our own words
    std::string detail;            ///< every level: one plain line for the log / admin page
};

inline bool cpuish(const std::string& type) {
    std::string t; for (char ch : type) t += (char)std::tolower((unsigned char)ch);
    return t.find("cpu") != std::string::npos || t.find("soc") != std::string::npos || t == "x86_pkg_temp"
        || t.find("core") != std::string::npos || t.find("package") != std::string::npos;
}

inline std::string fmtC(double c) { char b[16]; std::snprintf(b, sizeof b, "%.0f", c); return b; }

/** ★ The zones against their own trips. `prev` carries the hysteresis. */
inline Verdict judgeZones(const std::vector<Zone>& zones, Level prev) {
    Verdict v;
    double bestHead = 1e9;
    for (const auto& z : zones) {
        const ZoneLimits L = limitsOf(z);
        if (!L.ok) continue;
        v.known = true;
        if (v.source == "none") v.source = "trips";
        if (!plausible(z.tempC)) continue;
        const double t = z.tempC;
        Level l = Normal;
        if (t >= L.critAt || (prev == Critical && t > L.critAt - kHysteresisC)) l = Critical;
        else if (t >= L.hotAt || (prev >= Hot && t > L.hotAt - kHysteresisC)) l = Hot;
        const double head = L.critC - t;
        if (l > v.level || (l == v.level && head < bestHead)) {
            v.level = std::max(v.level, l);
            bestHead = head;
            v.zone = z.type; v.tempC = t; v.limitC = L.critC; v.critAt = L.critAt; v.hotAt = L.hotAt;
        }
    }
    if (!v.zone.empty()) {
        const std::string who = cpuish(v.zone) ? "CPU" : "The " + v.zone + " sensor";
        const std::string fig = "(" + fmtC(v.tempC) + " of " + fmtC(v.limitC) + " \xc2\xb0" "C)";
        if (v.level == Critical) {
            v.ownerText = who + " close to its shutdown limit " + fig + " \xe2\x80\x94 this server needs cooling";
            v.detail = v.ownerText;
        } else if (v.level == Hot) {
            v.detail = who + " running hot " + fig + " \xe2\x80\x94 within its limits; it is managing";
        } else {
            v.detail = who + " " + fmtC(v.tempC) + " \xc2\xb0" "C, shutdown limit " + fmtC(v.limitC) + " \xc2\xb0" "C";
        }
    }
    return v;
}

/** ★ The Pi's firmware: throttled NOW (bit 2) without under-voltage NOW (bit 0) = held at its temperature limit. */
inline Verdict judgePi(long long bits) {
    Verdict v;
    if (bits < 0) return v;
    v.known = true; v.source = "pi"; v.platformState = (int)(bits & 0xfffff);
    if ((bits & 0x4) && !(bits & 0x1)) {
        v.level = Hot;
        // ★ The ACTIVE throttle flag: the device's own word that it is at its limit now — the owner is told, plainly.
        v.ownerText = "The Pi's firmware is holding the CPU at its temperature limit \xe2\x80\x94 it is running slower to stay safe";
        v.detail = v.ownerText;
    }
    return v;
}

/** ★ macOS thermal pressure: 0 nominal, 1 moderate (fair), 2 heavy (serious), 3 trapping / 4 sleeping (critical). */
inline Verdict judgeMac(int pressure) {
    Verdict v;
    if (pressure < 0) return v;
    v.known = true; v.source = "macos"; v.platformState = pressure;
    if (pressure >= 3) {
        v.level = Critical;
        v.ownerText = "macOS reports this Mac's thermal state as CRITICAL \xe2\x80\x94 it is about to slow right down or sleep to "
                      "protect itself; it needs cooling";
        v.detail = v.ownerText;
    } else if (pressure == 2) {
        v.level = Hot;
        v.detail = "macOS reports the thermal state SERIOUS \xe2\x80\x94 normal under sustained load (a fanless Mac throttles "
                   "instead of spinning fans)";
    } else v.detail = pressure == 1 ? "macOS thermal state: fair" : "macOS thermal state: nominal";
    return v;
}

/** ★ Android AThermalStatus: 0 none … 3 SEVERE, 4 CRITICAL, 5 EMERGENCY, 6 SHUTDOWN. -1 = not available. */
inline Verdict judgeAndroid(int status) {
    Verdict v;
    if (status < 0) return v;
    v.known = true; v.source = "android"; v.platformState = status;
    if (status >= 4) {
        v.level = Critical;
        v.ownerText = "Android reports this device's thermal status as CRITICAL \xe2\x80\x94 it may shut down to protect itself; "
                      "it needs cooling";
        v.detail = v.ownerText;
    } else if (status == 3) {
        v.level = Hot;
        v.detail = "Android reports the thermal status SEVERE \xe2\x80\x94 the device is throttling hard to stay cool";
    } else v.detail = "Android thermal status: " + std::to_string(status);
    return v;
}

/** The worst of several verdicts; the trips' figures are kept for the admin page whichever source decided. */
inline Verdict combine(const std::vector<Verdict>& vs) {
    Verdict out;
    for (const auto& v : vs) {
        if (!v.known) continue;
        if (!out.known || v.level > out.level) {
            const Verdict keepFigures = out;
            out = v;
            if (std::isnan(out.limitC) && !std::isnan(keepFigures.limitC)) {
                out.zone = keepFigures.zone; out.tempC = keepFigures.tempC; out.limitC = keepFigures.limitC;
                out.critAt = keepFigures.critAt; out.hotAt = keepFigures.hotAt;
            }
        } else if (std::isnan(out.limitC) && !std::isnan(v.limitC)) {
            out.zone = v.zone; out.tempC = v.tempC; out.limitC = v.limitC; out.critAt = v.critAt; out.hotAt = v.hotAt;
        }
        out.known = true;
    }
    return out;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────
//  What to do about it
// ─────────────────────────────────────────────────────────────────────────────────────────────
/** ★★ THE STEPS, pure (test-thermal.cpp drives it with its own clock), driven ONLY by the owner's rule:
 *    TrimDepth    at once, when the rule trips: background decoding's depth to the minimum.
 *    ShedNext     still at/above the number: one more background decoder every kStepMs — unless the sensor has fallen
 *                 kCoolingC since the last step, in which case that step is given time to work.
 *    GiveBack     once the rule has released (kHysteresisC below the owner's number) for kCalmMs: one step back, then
 *                 another kCalmMs, and so on (reverse order) …
 *    UntrimDepth  … the depth last.
 *    GiveBackAll  the owner unticked the rule (or no sensor any more): everything back at once.
 *  shedding() is the rule's state — the benchmark and automatic updates wait while it is true.
 *  Never touches a listener: every step is background decoding's (the runner only reaches its own VFOs). */
class Shedder {
public:
    enum class Act { Hold, TrimDepth, ShedNext, GiveBack, UntrimDepth, GiveBackAll };
    static constexpr int64_t kStepMs = 60000;
    static constexpr int64_t kCalmMs = 60000;
    static constexpr double  kCoolingC = 1.0;

    Act tick(int64_t nowMs, const OwnerRule& r, double tempC, int stepsTaken, bool depthTrimmed, bool canShed) {
        const bool taken = stepsTaken > 0 || depthTrimmed;
        if (!r.on) { on_ = false; return taken ? Act::GiveBackAll : Act::Hold; }
        on_ = ruleTripped(r, tempC, on_);
        if (on_) {
            lastOnMs_ = nowMs;
            if (!depthTrimmed) { lastStepMs_ = nowMs; stepTempC_ = tempC; return Act::TrimDepth; }
            // ★ More only at or above the owner's number — inside the hysteresis band it holds what it has.
            if (!canShed || tempC < r.atC || nowMs - lastStepMs_ < kStepMs) return Act::Hold;
            const bool cooling = std::isfinite(stepTempC_) && tempC <= stepTempC_ - kCoolingC;
            lastStepMs_ = nowMs;
            if (cooling) { stepTempC_ = tempC; return Act::Hold; }   // ★ working: wait another step
            stepTempC_ = tempC;
            return Act::ShedNext;
        }
        if (!taken || nowMs - lastOnMs_ < kCalmMs || nowMs - lastStepMs_ < kCalmMs) return Act::Hold;
        lastStepMs_ = nowMs;
        return stepsTaken > 0 ? Act::GiveBack : Act::UntrimDepth;
    }
    bool shedding() const { return on_; }
    void reset() { *this = Shedder(); }
private:
    bool on_ = false;
    int64_t lastOnMs_ = INT64_MIN / 2, lastStepMs_ = INT64_MIN / 2;
    double  stepTempC_ = NAN;
};

// ─────────────────────────────────────────────────────────────────────────────────────────────
//  The platform readers and the monitor
// ─────────────────────────────────────────────────────────────────────────────────────────────
/** macOS thermal pressure (the value behind NSProcessInfo.thermalState); -1 off macOS or on any failure. */
inline int macPressure() {
#if defined(__APPLE__)
    static int token = -1;
    static bool tried = false;
    if (!tried) {
        tried = true;
        if (notify_register_check("com.apple.system.thermalpressurelevel", &token) != NOTIFY_STATUS_OK) token = -1;
    }
    if (token < 0) return -1;
    uint64_t st = 0;
    if (notify_get_state(token, &st) != NOTIFY_STATUS_OK) return -1;
    return (int)std::min<uint64_t>(st, 10);
#else
    return -1;
#endif
}

/** Android's thermal status (API 30+), looked up at run time; -1 where the API is absent. */
inline int androidStatus() {
#if defined(__ANDROID__)
    using Acquire = void* (*)();
    using Status  = int (*)(void*);
    static void* mgr = nullptr;
    static Status get = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        if (void* lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL)) {
            auto acq = (Acquire)dlsym(lib, "AThermal_acquireManager");
            get = (Status)dlsym(lib, "AThermal_getCurrentThermalStatus");
            if (acq && get) mgr = acq();
        }
    }
    if (!mgr || !get) return -1;
    const int s = get(mgr);
    return s < 0 ? -1 : s;
#else
    return -1;
#endif
}

/** ★ One per process; poll() from any existing tick. Thread-safe. */
class Monitor {
public:
    /** Read (at most every kPollMs) and judge. Returns the current verdict, fresh or cached. */
    Verdict poll(int64_t nowMs) {
        std::lock_guard<std::mutex> lk(m_);
        const int64_t every = last_.level == Normal ? kPollMs : kPollHotMs;
        if (polled_ && nowMs - lastPollMs_ < every) return last_;
        polled_ = true; lastPollMs_ = nowMs;
        std::vector<Verdict> vs;
        const bool useSysfs = !sysRoot_.empty() || platformSysfs();
        if (useSysfs) vs.push_back(judgeZones(readZones(sysRoot_ == "/" ? std::string() : sysRoot_), last_.level));
        vs.push_back(judgePi(piBits_.load()));
        vs.push_back(judgeMac(macStub_ != kUnset ? macStub_ : (sysRoot_.empty() ? macPressure() : -1)));
        vs.push_back(judgeAndroid(androidStub_ != kUnset ? androidStub_ : (sysRoot_.empty() ? androidStatus() : -1)));
        Verdict v = combine(vs);
        if (v.level != last_.level) {
            said_ = std::string("thermal: ") + levelName(last_.level) + " \xe2\x86\x92 " + levelName(v.level)
                  + (v.detail.empty() ? std::string() : " \xe2\x80\x94 " + v.detail);
        }
        last_ = v;
        return v;
    }
    Verdict last() const { std::lock_guard<std::mutex> lk(m_); return last_; }
    /** A line for the log when the level changed — handed out ONCE (cached polls must not repeat it). */
    std::string takeSaid() { std::lock_guard<std::mutex> lk(m_); std::string s; s.swap(said_); return s; }
    /** ★ The Pi's get_throttled bits, as the health sampler last read them (-1 = not a Pi / not readable). */
    void notePiBits(long long b) { piBits_.store(b); }

    // ── test hooks ──
    void testRoot(const std::string& root) { std::lock_guard<std::mutex> lk(m_); sysRoot_ = root; polled_ = false; }
    void testMac(int p) { std::lock_guard<std::mutex> lk(m_); macStub_ = p; polled_ = false; }
    void testAndroid(int s) { std::lock_guard<std::mutex> lk(m_); androidStub_ = s; polled_ = false; }
    void testReset() { std::lock_guard<std::mutex> lk(m_); *this = Monitor(); }
    Monitor() = default;
    Monitor& operator=(const Monitor& o) {
        sysRoot_ = o.sysRoot_; macStub_ = o.macStub_; androidStub_ = o.androidStub_; piBits_.store(o.piBits_.load());
        last_ = o.last_; said_ = o.said_; lastPollMs_ = o.lastPollMs_; polled_ = o.polled_;
        return *this;
    }
private:
    static constexpr int kUnset = -99;
    static bool platformSysfs() {
#if defined(__linux__) && !defined(__ANDROID__)
        return true;
#else
        return false;
#endif
    }
    mutable std::mutex m_;
    std::string sysRoot_;
    int macStub_ = kUnset, androidStub_ = kUnset;
    std::atomic<long long> piBits_{-1};
    Verdict last_;
    std::string said_;
    int64_t lastPollMs_ = 0;
    bool polled_ = false;
};

inline Monitor& monitor() { static Monitor m; return m; }

/** ★ The admin page's object. Figures are the OWNER's (admin only) — the public pill never carries them.
 *  `rule` is the owner's Setup › CPU rule, `shedding` whether it is tripped now, `sensorC` the CPU sensor the rule reads
 *  (NaN = no sensor: the setup page greys the option). */
inline std::string json(const Verdict& v, const OwnerRule& rule, bool shedding, double sensorC) {
    auto num = [](double x) { char b[24]; std::snprintf(b, sizeof b, "%.1f", x); return std::string(b); };
    auto esc = [](const std::string& s) {
        std::string o; for (char ch : s) { if (ch == '"' || ch == '\\') o += '\\'; if ((unsigned char)ch >= 0x20) o += ch; } return o;
    };
    std::string j = std::string("{\"level\":\"") + levelName(v.level) + "\",\"known\":" + (v.known ? "true" : "false")
                  + ",\"source\":\"" + v.source + "\"";
    if (!v.zone.empty()) j += ",\"zone\":\"" + esc(v.zone) + "\"";
    if (plausible(v.tempC)) j += ",\"tempC\":" + num(v.tempC);
    if (plausible(v.limitC)) j += ",\"limitC\":" + num(v.limitC);
    if (plausible(v.critAt)) j += ",\"critAt\":" + num(v.critAt);
    if (plausible(v.hotAt)) j += ",\"hotAt\":" + num(v.hotAt);
    if (!v.ownerText.empty()) j += ",\"warn\":\"" + esc(v.ownerText) + "\"";
    if (!v.detail.empty()) j += ",\"detail\":\"" + esc(v.detail) + "\"";
    j += std::string(",\"sensor\":") + (plausible(sensorC) ? "true" : "false");
    j += std::string(",\"rule\":{\"on\":") + (rule.on ? "true" : "false") + ",\"atC\":" + std::to_string((int)rule.atC)
       + ",\"shedding\":" + (shedding ? "true" : "false") + "}";
    return j + "}";
}

/** ★ The listener's pill line at Critical — no figures (the pill's rule: levels, never readings). A server about to power
 *  itself off is something a listener will feel, so it is on the pill (beta95's rule: only what a listener feels). */
inline const char* pillWarn() { return "Server overheating \xe2\x80\x94 it may shut down to protect itself"; }

}  // namespace vibethermal
