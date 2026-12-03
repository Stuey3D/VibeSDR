// vibe_mac_sensors.h — ★★★ b101 CPU TEMPERATURE AND CLOCK ON macOS (Apple silicon), for the CPU TEMP and CPU CLOCK
// tiles and the owner's Setup › CPU "Reduce Decoder Load when system gets warm" rule (Stuart, 2026-12-03).
//
// ★★★ NO HELPER, NO SYSTEM EXTENSION, NO ROOT. Everything here is read by the ordinary, unprivileged server process —
//     proved on Stuart's M5 Pro (macOS 27.2) before a line of this was written: the SMC user client opens for uid 501,
//     the HID event system hands out its temperature services, libIOReport subscribes to the CPU performance-state
//     residencies. Apps like Stats / iStat Menus are not using anything we cannot.
//
// WHERE EACH FIGURE COMES FROM
//   · TEMPERATURE, first choice: the SMC's own per-core sensors, keys "Tp??" / "Te??" in type 'flt '. On the M5 Pro the
//     first hw.physicalcpu (15) of them, in the SMC's own key order, are the 15 core sensors iStat Menus lists as
//     "CPU Performance Core 1–10 / Super Core 1–5" (63–66 °C beside iStat's 63–66 at the same moment); the later Tp keys
//     read a few degrees cooler and are not in iStat's core list. The HEADLINE is the AVERAGE of those core sensors —
//     iStat's own "CPU" headline is that average (Stuart, 12-03), so an owner reads the same number in both, and the
//     owner's heat rule triggers on the number they can see. The hottest core rides along as a detail.
//     Read with IOServiceOpen("AppleSMC") + IOConnectCallStructMethod — PUBLIC IOKit calls; only the 80-byte parameter
//     block's layout is undocumented (an ABI fact, written out here from its field sizes; no third-party code copied).
//   · TEMPERATURE, fallback (no Tp/Te keys — a chip that names its cores differently): the HID event system's Apple-vendor
//     temperature services (usage page 0xff00, usage 5) named "PMU tdie<n>" (M2 and later) or "pACC/eACC MTR Temp Sensor"
//     (M1), averaged the same way. IOHIDEventSystemClientCopyServices / IOHIDServiceClientCopyProperty are in the public
//     SDK (IOKit/hidsystem); IOHIDEventSystemClientCreate (a client allowed to copy events — the SDK's "simple client"
//     sees the services but every event comes back NULL, tested), IOHIDServiceClientCopyEvent and
//     IOHIDEventGetFloatValue are exported but undeclared; their shapes and the constants (kHIDPage_AppleVendor 0xff00,
//     kHIDUsage_AppleVendor_TemperatureSensor 5, kIOHIDEventTypeTemperature 15, field = type << 16) are from Apple's own
//     published IOHIDFamily sources (APSL). The PMU's "tdev" sensors are excluded (they read −9200 °C on the M5 Pro).
//   · CLOCK: libIOReport (/usr/lib/libIOReport.dylib, undeclared) — "CPU Stats" / "CPU Complex Performance States", one
//     channel per cluster ("PCPU", "MCPU0", "MCPU1" on the M5 Pro; "ECPU"/"PCPU" on an M1), each a residency per DVFS
//     state. The states' frequencies are the pmgr node's "voltage-states<n>-sram" tables in the IORegistry (public
//     IORegistry calls): a table is used for a cluster only when it has exactly as many entries as the cluster has
//     active states, and every entry is a plausible CPU clock (kHz on M4+, Hz before — both accepted). A clock is a
//     residency-weighted average over the poll interval — what the cores actually ran at while running. Several equal
//     -length tables that disagree = "not available" for that cluster, never a guess. The GPU is NOT reported: on the
//     M5 Pro its 15 P-states sit against a 13-entry table, so any figure would be a guess.
//     ✗ Intel Macs are out of scope — the Mac server is arm64 only (vibeserver/mac/build-app.sh); hw.cpufrequency there
//       is the NOMINAL clock and would have said nothing true anyway.
//
// ★★ LICENCE / PROVENANCE: written here from Apple's SDK headers, Apple's published IOHIDFamily sources (APSL) and
//    probing this machine's own registry (ioreg, the scratch probes). Stats (MIT), macmon/asitop (MIT) and GPL tools
//    exist for the same job; none of their code is copied (repo rule: published sources first, write it ourselves).
//
// ★★ NOTARISATION: Apple, "Notarizing macOS software before distribution": "Notarization of macOS software is not App
//    Review. The Apple notary service is an automated system that scans your software for malicious content, checks for
//    code-signing issues…". Private-API use is an App Store rule (App Review guideline 2.5.1), not a notarisation one. The Mac server ships Developer ID–signed and
//    notarised outside the App Store (vibeserver/mac/notarise-and-release.sh), with hardened runtime and no sandbox.
//
// ★ The handles (SMC connection, HID client, IOReport subscription) live for the process and are never torn down at
//   exit — nothing to flush, and no static-destruction ordering to get wrong.
// ★★★ NOTHING HERE CAN STOP THE SERVER STARTING. Every Apple function — CoreFoundation and IOKit included — is looked
//     up with dlopen/dlsym at first use (the tests that include vibe_admin.h link neither framework), and any missing
//     symbol, closed service or odd value = "not available", silently. No thread: poll() is called from readSys() and
//     refreshes at most every kRefreshMs; one refresh = ~15 SMC reads + one IOReport sample.
//
// ★ Heat WARNINGS on a Mac still come from macOS's thermal pressure (vibe_thermal.h), never from this °C figure: Macs
//   run above 90 °C by design (Stuart's M5 Pro sits >90 °C with its fans at 50 %).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <dlfcn.h>
#include <mach/mach.h>
#include <sys/sysctl.h>
#endif

namespace vibemacsensors {

// ─────────────────────────────────────────────────────────────────────────────────────────────
//  Pure logic — portable, unit-tested (vibeserver/test-mac-sensors.cpp)
// ─────────────────────────────────────────────────────────────────────────────────────────────
constexpr double kMinC = 10.0, kMaxC = 130.0;
inline bool plausibleC(double c) { return std::isfinite(c) && c >= kMinC && c <= kMaxC; }

struct Reading { std::string name; double c = NAN; };
struct CpuTemp { bool ok = false; double avgC = NAN, maxC = NAN; int n = 0; std::string source; };

/** An SMC key naming a CPU core die sensor: "Tp??" (performance / super) or "Te??" (efficiency). */
inline bool smcCpuKey(const std::string& k) { return k.size() == 4 && k[0] == 'T' && (k[1] == 'p' || k[1] == 'e'); }

/** A HID temperature service that is a CPU die: "PMU tdie<n>" (M2+), "pACC/eACC/sACC MTR Temp Sensor<n>" (M1). */
inline bool hidCpuDie(const std::string& p) {
    if (p.rfind("PMU tdie", 0) == 0) {
        if (p.size() == 8) return false;
        for (size_t i = 8; i < p.size(); i++) if (p[i] < '0' || p[i] > '9') return false;
        return true;
    }
    return p.size() > 4 && (p[0] == 'p' || p[0] == 'e' || p[0] == 's') && p.compare(1, 3, "ACC") == 0
        && p.find("MTR Temp Sensor") != std::string::npos;
}

inline CpuTemp summarise(const std::vector<Reading>& rs, const char* source) {
    CpuTemp t; double sum = 0;
    for (const auto& r : rs) {
        if (!plausibleC(r.c)) continue;
        sum += r.c; t.n++;
        if (!(t.maxC >= r.c)) t.maxC = r.c;
    }
    if (t.n > 0) { t.ok = true; t.avgC = sum / t.n; t.source = source; }
    return t;
}

/** SMC readings in the SMC's own key order → the first `cores` plausible CPU-core sensors (all of them when there are
 *  fewer than `cores`, or `cores` is unknown). See the header for why "the first hw.physicalcpu". */
inline CpuTemp pickSmc(const std::vector<Reading>& inKeyOrder, int cores) {
    std::vector<Reading> cpu;
    for (const auto& r : inKeyOrder) if (smcCpuKey(r.name) && plausibleC(r.c)) cpu.push_back(r);
    if (cores > 0 && (int)cpu.size() > cores) cpu.resize((size_t)cores);
    return summarise(cpu, "smc");
}

/** HID temperature services (any order, duplicates allowed — each PMU reports its own) → the CPU dies, averaged. */
inline CpuTemp pickHid(const std::vector<Reading>& rs) {
    std::vector<Reading> cpu;
    for (const auto& r : rs) if (hidCpuDie(r.name)) cpu.push_back(r);
    return summarise(cpu, "hid");
}

/** A pmgr "voltage-states" blob: (frequency, voltage) pairs of little-endian u32. Frequencies in Hz (M1–M3) or kHz (M4+);
 *  → MHz, or EMPTY unless every entry is a plausible CPU clock (200–8000 MHz) and they never decrease. */
inline std::vector<double> parseFreqTableMHz(const uint8_t* b, size_t len) {
    std::vector<double> out;
    const size_t n = len / 8;
    if (!b || n < 2) return out;
    for (size_t i = 0; i < n; i++) {
        const uint32_t v = (uint32_t)b[8 * i] | (uint32_t)b[8 * i + 1] << 8 | (uint32_t)b[8 * i + 2] << 16
                         | (uint32_t)b[8 * i + 3] << 24;
        const double mhz = v >= 100000000u ? v / 1e6 : v >= 100000u ? v / 1e3 : 0.0;
        if (mhz < 200.0 || mhz > 8000.0 || (!out.empty() && mhz < out.back())) return {};
        out.push_back(mhz);
    }
    return out;
}

/** The residency states that are not running at a clock. */
inline bool activeState(const std::string& s) {
    return !(s == "IDLE" || s == "DOWN" || s == "OFF" || s == "NON_IDLE");
}

struct StateRes { std::string name; int64_t res = 0; };

/** "PCPU" → 'P', "MCPU0" → 'M', "ECPU1" → 'E'; 0 for anything else ("PCPM", "MCPM0_IDLE", per-core "PCPU3" is not
 *  possible here — the complex subgroup has clusters only). */
inline char clusterLetter(const std::string& ch) {
    if (ch.size() < 4 || ch[0] < 'A' || ch[0] > 'Z' || ch.compare(1, 3, "CPU") != 0) return 0;
    for (size_t i = 4; i < ch.size(); i++) if (ch[i] < '0' || ch[i] > '9') return 0;
    return ch[0];
}

/** The one table for a cluster with `nActive` states: every table of that length, which must all agree. Empty = none,
 *  or a disagreement (never guess). */
inline std::vector<double> tableFor(const std::map<std::string, std::vector<double>>& tables, size_t nActive) {
    std::vector<double> pick;
    for (const auto& kv : tables) {
        if (kv.second.size() != nActive) continue;
        if (pick.empty()) pick = kv.second;
        else if (pick != kv.second) return {};
    }
    return pick;
}

struct Cluster {
    char letter = 0;
    std::string name;          ///< the OS's name for the level ("Super", "Performance", "Efficiency") when it can be matched
    double mhz = NAN;          ///< residency-weighted clock while running; NAN = idle the whole interval
    double minMHz = NAN, maxMHz = NAN;
};

/** One interval's residencies, per cluster channel → per letter group (MCPU0 + MCPU1 = one "M" group), fastest first.
 *  `levelNames` is hw.perflevel0.name, perflevel1… (fastest first) — used only when the counts match. */
inline std::vector<Cluster> clusters(const std::vector<std::pair<std::string, std::vector<StateRes>>>& channels,
                                     const std::map<std::string, std::vector<double>>& tables,
                                     const std::vector<std::string>& levelNames) {
    struct Acc { double wsum = 0, res = 0; std::vector<double> table; bool any = false; };
    std::map<char, Acc> g;
    for (const auto& ch : channels) {
        const char L = clusterLetter(ch.first);
        if (!L) continue;
        std::vector<int64_t> act;
        for (const auto& s : ch.second) if (activeState(s.name)) act.push_back(s.res);
        const std::vector<double> t = tableFor(tables, act.size());
        if (t.empty()) continue;
        Acc& a = g[L];
        if (a.any && a.table != t) { a.table.clear(); a.res = -1; continue; }   // two tables in one group: not ours to guess
        if (a.res < 0) continue;
        a.any = true; a.table = t;
        for (size_t i = 0; i < act.size(); i++) if (act[i] > 0) { a.wsum += t[i] * (double)act[i]; a.res += (double)act[i]; }
    }
    std::vector<Cluster> out;
    for (const auto& kv : g) {
        if (kv.second.table.empty()) continue;
        Cluster c; c.letter = kv.first;
        c.minMHz = kv.second.table.front(); c.maxMHz = kv.second.table.back();
        if (kv.second.res > 0) c.mhz = kv.second.wsum / kv.second.res;
        out.push_back(c);
    }
    std::sort(out.begin(), out.end(), [](const Cluster& a, const Cluster& b) { return a.maxMHz > b.maxMHz; });
    for (size_t i = 0; i < out.size(); i++) {
        if (levelNames.size() == out.size() && !levelNames[i].empty()) out[i].name = levelNames[i];
        else out[i].name = out[i].letter == 'E' ? "Efficiency" : out[i].letter == 'P' ? "Performance"
                         : std::string(1, out[i].letter) + "-cluster";
    }
    return out;
}

struct Snapshot { CpuTemp temp; std::vector<Cluster> clusters; };

// ─────────────────────────────────────────────────────────────────────────────────────────────
//  The macOS reader
// ─────────────────────────────────────────────────────────────────────────────────────────────
#if defined(__APPLE__)
namespace detail {

/** Every Apple function used, looked up once. A missing one disables only the part that needs it. */
struct Api {
    // CoreFoundation
    void (*CFRelease)(CFTypeRef) = nullptr;
    CFTypeID (*CFGetTypeID)(CFTypeRef) = nullptr;
    CFTypeID (*CFStringGetTypeID)() = nullptr;
    CFTypeID (*CFNumberGetTypeID)() = nullptr;
    CFTypeID (*CFDataGetTypeID)() = nullptr;
    CFTypeID (*CFArrayGetTypeID)() = nullptr;
    CFStringRef (*CFStringCreateWithCString)(CFAllocatorRef, const char*, CFStringEncoding) = nullptr;
    Boolean (*CFStringGetCString)(CFStringRef, char*, CFIndex, CFStringEncoding) = nullptr;
    Boolean (*CFNumberGetValue)(CFNumberRef, CFNumberType, void*) = nullptr;
    CFIndex (*CFArrayGetCount)(CFArrayRef) = nullptr;
    const void* (*CFArrayGetValueAtIndex)(CFArrayRef, CFIndex) = nullptr;
    const void* (*CFDictionaryGetValue)(CFDictionaryRef, const void*) = nullptr;
    CFIndex (*CFDictionaryGetCount)(CFDictionaryRef) = nullptr;
    void (*CFDictionaryGetKeysAndValues)(CFDictionaryRef, const void**, const void**) = nullptr;
    CFIndex (*CFDataGetLength)(CFDataRef) = nullptr;
    const UInt8* (*CFDataGetBytePtr)(CFDataRef) = nullptr;
    // IOKit (public)
    CFMutableDictionaryRef (*IOServiceMatching)(const char*) = nullptr;
    io_service_t (*IOServiceGetMatchingService)(mach_port_t, CFDictionaryRef) = nullptr;
    kern_return_t (*IOServiceGetMatchingServices)(mach_port_t, CFDictionaryRef, io_iterator_t*) = nullptr;
    io_object_t (*IOIteratorNext)(io_iterator_t) = nullptr;
    kern_return_t (*IOObjectRelease)(io_object_t) = nullptr;
    kern_return_t (*IORegistryEntryGetName)(io_registry_entry_t, char*) = nullptr;
    kern_return_t (*IORegistryEntryCreateCFProperties)(io_registry_entry_t, CFMutableDictionaryRef*, CFAllocatorRef,
                                                       IOOptionBits) = nullptr;
    kern_return_t (*IOServiceOpen)(io_service_t, task_port_t, uint32_t, io_connect_t*) = nullptr;
    kern_return_t (*IOServiceClose)(io_connect_t) = nullptr;
    kern_return_t (*IOConnectCallStructMethod)(mach_port_t, uint32_t, const void*, size_t, void*, size_t*) = nullptr;
    // IOKit HID (public in the SDK: CopyServices, ServiceClientCopyProperty; undeclared: the rest)
    CFTypeRef (*HidCreate)(CFAllocatorRef) = nullptr;
    CFArrayRef (*HidCopyServices)(CFTypeRef) = nullptr;
    CFTypeRef (*HidServiceCopyProperty)(CFTypeRef, CFStringRef) = nullptr;
    CFTypeRef (*HidServiceCopyEvent)(CFTypeRef, int64_t, CFTypeRef, uint32_t) = nullptr;
    double (*HidEventGetFloat)(CFTypeRef, uint32_t) = nullptr;
    // libIOReport (undeclared)
    CFMutableDictionaryRef (*RepCopyChannelsInGroup)(CFStringRef, CFStringRef, uint64_t, uint64_t, uint64_t) = nullptr;
    CFTypeRef (*RepCreateSubscription)(void*, CFMutableDictionaryRef, CFMutableDictionaryRef*, uint64_t, CFTypeRef) = nullptr;
    CFDictionaryRef (*RepCreateSamples)(CFTypeRef, CFMutableDictionaryRef, CFTypeRef) = nullptr;
    CFDictionaryRef (*RepCreateSamplesDelta)(CFDictionaryRef, CFDictionaryRef, CFTypeRef) = nullptr;
    int (*RepStateGetCount)(CFDictionaryRef) = nullptr;
    int64_t (*RepStateGetResidency)(CFDictionaryRef, int) = nullptr;
    CFStringRef (*RepStateGetNameForIndex)(CFDictionaryRef, int) = nullptr;
    CFStringRef (*RepChannelGetChannelName)(CFDictionaryRef) = nullptr;

    bool cf = false, io = false, hid = false, rep = false;

    Api() {
        void* cfh = dlopen("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation", RTLD_LAZY | RTLD_LOCAL);
        void* ioh = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_LAZY | RTLD_LOCAL);
        void* rph = dlopen("/usr/lib/libIOReport.dylib", RTLD_LAZY | RTLD_LOCAL);
        auto sym = [](void* h, const char* n) { return h ? dlsym(h, n) : nullptr; };
#define VMS_LOAD(h, field, name) field = reinterpret_cast<decltype(field)>(sym(h, name))
        VMS_LOAD(cfh, CFRelease, "CFRelease"); VMS_LOAD(cfh, CFGetTypeID, "CFGetTypeID");
        VMS_LOAD(cfh, CFStringGetTypeID, "CFStringGetTypeID"); VMS_LOAD(cfh, CFNumberGetTypeID, "CFNumberGetTypeID");
        VMS_LOAD(cfh, CFDataGetTypeID, "CFDataGetTypeID"); VMS_LOAD(cfh, CFArrayGetTypeID, "CFArrayGetTypeID");
        VMS_LOAD(cfh, CFStringCreateWithCString, "CFStringCreateWithCString");
        VMS_LOAD(cfh, CFStringGetCString, "CFStringGetCString"); VMS_LOAD(cfh, CFNumberGetValue, "CFNumberGetValue");
        VMS_LOAD(cfh, CFArrayGetCount, "CFArrayGetCount"); VMS_LOAD(cfh, CFArrayGetValueAtIndex, "CFArrayGetValueAtIndex");
        VMS_LOAD(cfh, CFDictionaryGetValue, "CFDictionaryGetValue");
        VMS_LOAD(cfh, CFDictionaryGetCount, "CFDictionaryGetCount");
        VMS_LOAD(cfh, CFDictionaryGetKeysAndValues, "CFDictionaryGetKeysAndValues");
        VMS_LOAD(cfh, CFDataGetLength, "CFDataGetLength"); VMS_LOAD(cfh, CFDataGetBytePtr, "CFDataGetBytePtr");
        VMS_LOAD(ioh, IOServiceMatching, "IOServiceMatching");
        VMS_LOAD(ioh, IOServiceGetMatchingService, "IOServiceGetMatchingService");
        VMS_LOAD(ioh, IOServiceGetMatchingServices, "IOServiceGetMatchingServices");
        VMS_LOAD(ioh, IOIteratorNext, "IOIteratorNext"); VMS_LOAD(ioh, IOObjectRelease, "IOObjectRelease");
        VMS_LOAD(ioh, IORegistryEntryGetName, "IORegistryEntryGetName");
        VMS_LOAD(ioh, IORegistryEntryCreateCFProperties, "IORegistryEntryCreateCFProperties");
        VMS_LOAD(ioh, IOServiceOpen, "IOServiceOpen"); VMS_LOAD(ioh, IOServiceClose, "IOServiceClose");
        VMS_LOAD(ioh, IOConnectCallStructMethod, "IOConnectCallStructMethod");
        VMS_LOAD(ioh, HidCreate, "IOHIDEventSystemClientCreate");
        VMS_LOAD(ioh, HidCopyServices, "IOHIDEventSystemClientCopyServices");
        VMS_LOAD(ioh, HidServiceCopyProperty, "IOHIDServiceClientCopyProperty");
        VMS_LOAD(ioh, HidServiceCopyEvent, "IOHIDServiceClientCopyEvent");
        VMS_LOAD(ioh, HidEventGetFloat, "IOHIDEventGetFloatValue");
        VMS_LOAD(rph, RepCopyChannelsInGroup, "IOReportCopyChannelsInGroup");
        VMS_LOAD(rph, RepCreateSubscription, "IOReportCreateSubscription");
        VMS_LOAD(rph, RepCreateSamples, "IOReportCreateSamples");
        VMS_LOAD(rph, RepCreateSamplesDelta, "IOReportCreateSamplesDelta");
        VMS_LOAD(rph, RepStateGetCount, "IOReportStateGetCount");
        VMS_LOAD(rph, RepStateGetResidency, "IOReportStateGetResidency");
        VMS_LOAD(rph, RepStateGetNameForIndex, "IOReportStateGetNameForIndex");
        VMS_LOAD(rph, RepChannelGetChannelName, "IOReportChannelGetChannelName");
#undef VMS_LOAD
        cf = CFRelease && CFGetTypeID && CFStringGetTypeID && CFNumberGetTypeID && CFDataGetTypeID && CFArrayGetTypeID
          && CFStringCreateWithCString && CFStringGetCString && CFNumberGetValue && CFArrayGetCount
          && CFArrayGetValueAtIndex && CFDictionaryGetValue && CFDictionaryGetCount && CFDictionaryGetKeysAndValues
          && CFDataGetLength && CFDataGetBytePtr;
        io = cf && IOServiceMatching && IOServiceGetMatchingService && IOServiceGetMatchingServices && IOIteratorNext
          && IOObjectRelease && IORegistryEntryGetName && IORegistryEntryCreateCFProperties && IOServiceOpen
          && IOServiceClose && IOConnectCallStructMethod;
        hid = io && HidCreate && HidCopyServices && HidServiceCopyProperty && HidServiceCopyEvent && HidEventGetFloat;
        rep = io && RepCopyChannelsInGroup && RepCreateSubscription && RepCreateSamples && RepCreateSamplesDelta
           && RepStateGetCount && RepStateGetResidency && RepStateGetNameForIndex && RepChannelGetChannelName;
    }
    CFStringRef str(const char* s) const { return CFStringCreateWithCString(nullptr, s, kCFStringEncodingUTF8); }
    std::string cstr(CFTypeRef s) const {
        char b[256] = "";
        if (s && CFGetTypeID(s) == CFStringGetTypeID()) CFStringGetCString((CFStringRef)s, b, sizeof b, kCFStringEncodingUTF8);
        return b;
    }
    int num(CFTypeRef n) const {
        int v = -1;
        if (n && CFGetTypeID(n) == CFNumberGetTypeID()) CFNumberGetValue((CFNumberRef)n, kCFNumberIntType, &v);
        return v;
    }
};
inline const Api& api() { static const Api a; return a; }

/** The AppleSMC user client's parameter block (selector 2). 80 bytes; field sizes are the ABI. */
struct SmcParam {
    uint32_t key;
    struct { uint8_t major, minor, build, reserved; uint16_t release; } vers;
    struct { uint16_t version, length; uint32_t cpuLimit, gpuLimit, memLimit; } limits;
    struct { uint32_t size, type; uint8_t attributes; } info;
    uint8_t result, status, command;
    uint32_t data32;
    uint8_t bytes[32];
};
static_assert(sizeof(SmcParam) == 80, "AppleSMC parameter block must be 80 bytes");
enum : uint8_t { kSmcReadBytes = 5, kSmcReadIndex = 8, kSmcReadInfo = 9 };
inline uint32_t fourcc(const char* s) {
    return (uint32_t)(uint8_t)s[0] << 24 | (uint32_t)(uint8_t)s[1] << 16 | (uint32_t)(uint8_t)s[2] << 8 | (uint8_t)s[3];
}
inline std::string fourccStr(uint32_t k) {
    const char b[5] = {(char)(k >> 24), (char)(k >> 16), (char)(k >> 8), (char)k, 0};
    return b;
}

class Smc {
public:
    /** Readings of the CPU core keys, in the SMC's key order. Empty = no SMC, or no such keys (found once, then cached). */
    std::vector<Reading> read() {
        std::vector<Reading> out;
        if (!discover()) return out;
        for (const auto& k : keys_) {
            SmcParam in{}, o{};
            in.key = k.key; in.info.size = 4; in.info.type = k.type; in.command = kSmcReadBytes;
            if (!call(in, o)) continue;
            float f; std::memcpy(&f, o.bytes, 4);
            out.push_back({fourccStr(k.key), (double)f});
        }
        return out;
    }
private:
    struct Key { uint32_t key, type; };
    bool call(SmcParam& in, SmcParam& out) {
        size_t sz = sizeof out; std::memset(&out, 0, sizeof out);
        return api().IOConnectCallStructMethod(con_, 2, &in, sizeof in, &out, &sz) == KERN_SUCCESS && out.result == 0;
    }
    bool discover() {
        if (tried_) return !keys_.empty();
        tried_ = true;
        const Api& a = api();
        if (!a.io) return false;
        const io_service_t svc = a.IOServiceGetMatchingService(MACH_PORT_NULL, a.IOServiceMatching("AppleSMC"));
        if (!svc) return false;
        const kern_return_t kr = a.IOServiceOpen(svc, mach_task_self(), 0, &con_);
        a.IOObjectRelease(svc);
        if (kr != KERN_SUCCESS) { con_ = 0; return false; }
        SmcParam in{}, o{};
        in.key = fourcc("#KEY"); in.command = kSmcReadInfo;
        if (!call(in, o)) return false;
        in.info = o.info; in.command = kSmcReadBytes;
        if (!call(in, o)) return false;
        const uint32_t n = (uint32_t)o.bytes[0] << 24 | (uint32_t)o.bytes[1] << 16 | (uint32_t)o.bytes[2] << 8 | o.bytes[3];
        const uint32_t flt = fourcc("flt ");
        for (uint32_t i = 0; i < n && i < 20000; i++) {
            SmcParam q{}, r{};
            q.command = kSmcReadIndex; q.data32 = i;
            if (!call(q, r)) continue;
            if (!smcCpuKey(fourccStr(r.key))) continue;
            SmcParam qi{}, ri{};
            qi.key = r.key; qi.command = kSmcReadInfo;
            if (!call(qi, ri) || ri.info.type != flt || ri.info.size != 4) continue;
            keys_.push_back({r.key, flt});
        }
        if (keys_.empty()) { a.IOServiceClose(con_); con_ = 0; }
        return !keys_.empty();
    }
    io_connect_t con_ = 0;
    bool tried_ = false;
    std::vector<Key> keys_;
};

class Hid {
public:
    std::vector<Reading> read() {
        std::vector<Reading> out;
        if (!discover()) return out;
        const Api& a = api();
        for (const auto& s : picked_) {
            const CFTypeRef ev = a.HidServiceCopyEvent(s.svc, 15 /* kIOHIDEventTypeTemperature */, nullptr, 0);
            if (!ev) continue;
            out.push_back({s.name, a.HidEventGetFloat(ev, 15u << 16)});
            a.CFRelease(ev);
        }
        return out;
    }
private:
    struct Svc { CFTypeRef svc; std::string name; };
    bool discover() {
        if (tried_) return !picked_.empty();
        tried_ = true;
        const Api& a = api();
        if (!a.hid) return false;
        client_ = a.HidCreate(nullptr);
        if (!client_) return false;
        services_ = a.HidCopyServices(client_);
        if (!services_ || a.CFGetTypeID(services_) != a.CFArrayGetTypeID()) return false;
        const CFStringRef kPage = a.str("PrimaryUsagePage"), kUsage = a.str("PrimaryUsage"), kProduct = a.str("Product");
        for (CFIndex i = 0, n = a.CFArrayGetCount(services_); i < n; i++) {
            const CFTypeRef s = a.CFArrayGetValueAtIndex(services_, i);
            const CFTypeRef pg = a.HidServiceCopyProperty(s, kPage), us = a.HidServiceCopyProperty(s, kUsage);
            const int page = a.num(pg), usage = a.num(us);
            if (pg) a.CFRelease(pg);
            if (us) a.CFRelease(us);
            if (page != 0xff00 || usage != 5) continue;
            const CFTypeRef pr = a.HidServiceCopyProperty(s, kProduct);
            const std::string name = a.cstr(pr);
            if (pr) a.CFRelease(pr);
            if (hidCpuDie(name)) picked_.push_back({s, name});   // ★ held alive by services_
        }
        a.CFRelease(kPage); a.CFRelease(kUsage); a.CFRelease(kProduct);
        return !picked_.empty();
    }
    CFTypeRef client_ = nullptr;
    CFArrayRef services_ = nullptr;
    bool tried_ = false;
    std::vector<Svc> picked_;
};

class Clock {
public:
    /** Clusters over the interval since the previous call; empty on the first call, or when not available. */
    std::vector<Cluster> read() {
        if (!setup()) return {};
        const Api& a = api();
        const CFDictionaryRef now = a.RepCreateSamples(sub_, subbed_, nullptr);
        if (!now) return {};
        std::vector<Cluster> out;
        if (prev_) {
            const CFDictionaryRef d = a.RepCreateSamplesDelta(prev_, now, nullptr);
            if (d) { out = parse(d); a.CFRelease(d); }
            a.CFRelease(prev_);
        }
        prev_ = now;
        return out;
    }
private:
    std::vector<Cluster> parse(CFDictionaryRef delta) {
        const Api& a = api();
        const CFStringRef kCh = a.str("IOReportChannels");
        const CFTypeRef arr = a.CFDictionaryGetValue(delta, kCh);
        a.CFRelease(kCh);
        if (!arr || a.CFGetTypeID(arr) != a.CFArrayGetTypeID()) return {};
        std::vector<std::pair<std::string, std::vector<StateRes>>> chans;
        for (CFIndex i = 0, n = a.CFArrayGetCount((CFArrayRef)arr); i < n; i++) {
            const CFDictionaryRef ch = (CFDictionaryRef)a.CFArrayGetValueAtIndex((CFArrayRef)arr, i);
            const std::string name = a.cstr(a.RepChannelGetChannelName(ch));
            if (!clusterLetter(name)) continue;
            std::vector<StateRes> st;
            for (int k = 0, m = a.RepStateGetCount(ch); k < m && k < 128; k++)
                st.push_back({a.cstr(a.RepStateGetNameForIndex(ch, k)), a.RepStateGetResidency(ch, k)});
            chans.emplace_back(name, std::move(st));
        }
        return clusters(chans, tables_, levels_);
    }
    bool setup() {
        if (tried_) return sub_ != nullptr;
        tried_ = true;
        const Api& a = api();
        if (!a.rep) return false;
        readTables();
        if (tables_.empty()) return false;
        for (int i = 0; i < 8; i++) {   // ★ hw.perflevel<i>.name, fastest first — "Super", "Performance", "Efficiency"
            char key[40], v[64] = ""; size_t sz = sizeof v;
            std::snprintf(key, sizeof key, "hw.perflevel%d.name", i);
            if (sysctlbyname(key, v, &sz, nullptr, 0) != 0) break;
            levels_.emplace_back(v);
        }
        const CFStringRef g = a.str("CPU Stats"), sg = a.str("CPU Complex Performance States");
        chans_ = a.RepCopyChannelsInGroup(g, sg, 0, 0, 0);
        a.CFRelease(g); a.CFRelease(sg);
        if (!chans_) return false;
        sub_ = a.RepCreateSubscription(nullptr, chans_, &subbed_, 0, nullptr);
        return sub_ != nullptr && subbed_ != nullptr;
    }
    void readTables() {
        const Api& a = api();
        io_iterator_t it = 0;
        if (a.IOServiceGetMatchingServices(MACH_PORT_NULL, a.IOServiceMatching("AppleARMIODevice"), &it) != KERN_SUCCESS)
            return;
        while (io_object_t o = a.IOIteratorNext(it)) {
            char nm[128] = "";
            if (a.IORegistryEntryGetName(o, nm) == KERN_SUCCESS && std::strcmp(nm, "pmgr") == 0) {
                CFMutableDictionaryRef props = nullptr;
                if (a.IORegistryEntryCreateCFProperties(o, &props, nullptr, 0) == KERN_SUCCESS && props) {
                    const CFIndex n = a.CFDictionaryGetCount(props);
                    std::vector<const void*> ks((size_t)n), vs((size_t)n);
                    a.CFDictionaryGetKeysAndValues(props, ks.data(), vs.data());
                    for (CFIndex i = 0; i < n; i++) {
                        const std::string k = a.cstr((CFTypeRef)ks[(size_t)i]);
                        if (k.rfind("voltage-states", 0) != 0 || k.size() < 6 || k.compare(k.size() - 5, 5, "-sram") != 0)
                            continue;
                        const CFTypeRef v = (CFTypeRef)vs[(size_t)i];
                        if (a.CFGetTypeID(v) != a.CFDataGetTypeID()) continue;
                        auto t = parseFreqTableMHz(a.CFDataGetBytePtr((CFDataRef)v), (size_t)a.CFDataGetLength((CFDataRef)v));
                        if (!t.empty()) tables_[k] = std::move(t);
                    }
                    a.CFRelease(props);
                }
            }
            a.IOObjectRelease(o);
        }
        a.IOObjectRelease(it);
    }
    bool tried_ = false;
    CFMutableDictionaryRef chans_ = nullptr, subbed_ = nullptr;
    CFTypeRef sub_ = nullptr;
    CFDictionaryRef prev_ = nullptr;
    std::map<std::string, std::vector<double>> tables_;
    std::vector<std::string> levels_;
};

inline int physicalCpus() {
    int n = 0; size_t sz = sizeof n;
    return sysctlbyname("hw.physicalcpu", &n, &sz, nullptr, 0) == 0 ? n : 0;
}

}  // namespace detail
#endif  // __APPLE__

/** ★ One per process. poll() from readSys(): refreshes at most every kRefreshMs (the clock's first interval after
 *  kFirstClockMs so the tile appears on the second admin poll, not ten seconds later); otherwise the cached snapshot. */
class Reader {
public:
    static constexpr int64_t kRefreshMs = 10000, kFirstClockMs = 1500;
    Snapshot poll(int64_t nowMs) {
        std::lock_guard<std::mutex> lk(m_);
#if defined(__APPLE__)
        const bool due = !polled_ || nowMs - lastMs_ >= kRefreshMs
                      || (snap_.clusters.empty() && clockLive_ && nowMs - lastMs_ >= kFirstClockMs);
        if (!due) return snap_;
        polled_ = true; lastMs_ = nowMs;
        CpuTemp t = pickSmc(smc_.read(), cores_ > 0 ? cores_ : (cores_ = detail::physicalCpus()));
        if (!t.ok) t = pickHid(hid_.read());
        snap_.temp = t;
        auto cl = clock_.read();
        clockLive_ = clockFirst_ || !cl.empty();   // ★ the first read only takes the baseline sample
        if (!clockFirst_) snap_.clusters = std::move(cl);   // ★ a failed read clears it — never a stale clock
        clockFirst_ = false;
#else
        (void)nowMs;
#endif
        return snap_;
    }
private:
    std::mutex m_;
    Snapshot snap_;
#if defined(__APPLE__)
    bool polled_ = false, clockFirst_ = true, clockLive_ = false;
    int64_t lastMs_ = 0;
    int cores_ = 0;
    detail::Smc smc_;
    detail::Hid hid_;
    detail::Clock clock_;
#endif
};
inline Reader& reader() { static Reader r; return r; }

}  // namespace vibemacsensors
