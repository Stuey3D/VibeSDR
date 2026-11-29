// vibe_map_ceiling.h — ★★★ beta98-2 THE MAP ROW CEILING: how many items a live map table may hold, from THIS BOX's RAM.
//
// ★★★ STUART (2026-11-29): "any limits like that on any map need to be removed so that if on a strong day loads come in such
//     as aircraft etc then they need to display". The fixed caps (1024 aircraft, 1000 ships, 300 ISM sensors, 500 APRS …)
//     hid real items on a busy day. Each table now asks here instead.
//
// ★★★ NO OOM EVER (256 MB boxes exist): the ceiling is a SHARE OF THE MACHINE'S RAM, not a number picked for a big box.
//     Each table may spend RAM / kRamShare (1/128) — counted with its transient copies (`bytesPerRow` is the caller's honest
//     estimate of one row in memory, file copy and conversion included) — never fewer rows than the old fixed cap (`floorRows`,
//     which every box already ran with) and never more than `hardMax` (bounds the O(n) work per tick on a big box).
//
//       RAM      per table   aircraft (1 KB/row)   ships (6 KB/row)   ISM (2 KB/row)
//       256 MB   2 MB        2 048                 1 000 (floor)      1 024
//       512 MB   4 MB        4 096                 1 000 (floor)      2 048
//       1 GB     8 MB        8 192                 1 365              4 096
//       2 GB+    16 MB+      16 384 (hardMax)      2 730 … 8 192      8 192 …
//     Ten tables all full at once on a 256 MB box: ~20 MB (8 %). A table reaches its ceiling only on a day far busier than
//     any receiver has seen; past it the longest-unheard row still gives way (the old rule) — and the map says "N of M".
//
// The RAM: /proc/meminfo MemTotal (Linux, Android), hw.memsize (macOS); unknown = 256 MB (the smallest box). Read once.
// VIBE_MAP_RAM_MB (env) or setRamMbForTest() override it — tests, and an owner who wants the small-box ceiling.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#if defined(__APPLE__)
#include <sys/sysctl.h>
#include <sys/types.h>
#endif

namespace vibe {
namespace mapceil {

static constexpr uint64_t kRamShare = 128;               ///< each table may use 1/128 of the machine's RAM
static constexpr uint64_t kUnknownRamMb = 256;           ///< RAM not readable: assume the smallest box

inline std::atomic<uint64_t>& testRamMb() { static std::atomic<uint64_t> v{0}; return v; }
/** Tests: pretend the machine has `mb` MB (0 = read it again). */
inline void setRamMbForTest(uint64_t mb) { testRamMb() = mb; }

inline uint64_t readRamMb() {
    if (const char* e = std::getenv("VIBE_MAP_RAM_MB")) { const long long v = std::atoll(e); if (v >= 64) return (uint64_t)v; }
#if defined(__APPLE__)
    uint64_t mem = 0; size_t n = sizeof mem;
    if (sysctlbyname("hw.memsize", &mem, &n, nullptr, 0) == 0 && mem > 0) return mem >> 20;
#else
    if (FILE* f = std::fopen("/proc/meminfo", "r")) {
        char line[256]; long long kb = 0;
        while (std::fgets(line, sizeof line, f)) if (std::sscanf(line, "MemTotal: %lld kB", &kb) == 1) break;
        std::fclose(f);
        if (kb > 0) return (uint64_t)kb >> 10;
    }
#endif
    return kUnknownRamMb;
}
/** The machine's RAM in MB (read once; the test override wins). */
inline uint64_t ramMb() {
    if (const uint64_t t = testRamMb().load()) return t;
    static const uint64_t mb = readRamMb();
    return mb;
}
/** ★ The rows a live table of `bytesPerRow` (in memory, honestly counted) may hold on this box: RAM / kRamShare of it, at
 *  least `floorRows` (the old fixed cap), at most `hardMax`. */
inline size_t rows(size_t bytesPerRow, size_t floorRows, size_t hardMax) {
    const uint64_t budget = (ramMb() << 20) / kRamShare;
    const uint64_t want = budget / std::max<size_t>(1, bytesPerRow);
    return (size_t)std::max<uint64_t>(floorRows, std::min<uint64_t>(hardMax, want));
}
/** ★ A byte ceiling for one answer / file: RAM / `share`, within [lo, hi]. */
inline size_t bytes(uint64_t share, size_t lo, size_t hi) {
    const uint64_t b = (ramMb() << 20) / std::max<uint64_t>(1, share);
    return (size_t)std::max<uint64_t>(lo, std::min<uint64_t>(hi, b));
}

} // namespace mapceil
} // namespace vibe
