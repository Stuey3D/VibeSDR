// vibe_prog_hook.h — ★★ 12-12 RadioVIS for what a listener is ON, from the daemon: the DAB report's `prog` (the tuned
// service) and the FM `rds` message's `prog` (the tuned station).
//
// The DAB report builder (DabService) and the FM metadata sender (the shim's sendFmMeta) ask these hooks for the fragment
// (`,"prog":{"img":…,"text":…,"src":"RadioVIS"}` or ""). On a VibeServer the daemon points them at vsradiovis::dabWant /
// fmWant (vibeserver/radiovis.h) — a map lookup that also keeps that station's RadioVIS lease alive; elsewhere (the Android
// server, the tests, the R36S) they stay null and nothing is added. Plain function pointers, set once at start-up before any
// report is built: no allocation, no lock of their own, nothing that can wait on the network.
#pragma once
#include <atomic>
#include <cstdint>
#include <string>

namespace vibedab {
using DabProgHook = std::string (*)(int ecc, uint16_t eid, uint32_t sid, int scids);
inline std::atomic<DabProgHook>& dabProgHook() { static std::atomic<DabProgHook> h{nullptr}; return h; }
/** FM: the station's PI and ECC (0 = not sent) as RDS gave them, and the listener's frequency in Hz. */
using FmProgHook = std::string (*)(int pi, int ecc, double hz);
inline std::atomic<FmProgHook>& fmProgHook() { static std::atomic<FmProgHook> h{nullptr}; return h; }
}  // namespace vibedab
