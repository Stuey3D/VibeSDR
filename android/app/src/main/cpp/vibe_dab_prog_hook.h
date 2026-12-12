// vibe_dab_prog_hook.h — ★★ 12-12 the DAB report's `prog` field: RadioVIS for the TUNED service, from the daemon.
//
// DabService builds each report under its own lock and asks this hook for the playing service's fragment
// (`,"prog":{"img":…,"text":…,"src":"RadioVIS"}` or ""). On a VibeServer the daemon points it at vsradiovis::dabWant
// (vibeserver/radiovis.h) — a map lookup that also keeps that service's RadioVIS lease alive; elsewhere (the Android
// server, the tests, the R36S) it stays null and the report has no `prog`. A plain function pointer, set once at start-up
// before any report is built: no allocation, no lock of its own, nothing that can wait on the network.
#pragma once
#include <atomic>
#include <cstdint>
#include <string>

namespace vibedab {
using DabProgHook = std::string (*)(int ecc, uint16_t eid, uint32_t sid, int scids);
inline std::atomic<DabProgHook>& dabProgHook() { static std::atomic<DabProgHook> h{nullptr}; return h; }
}  // namespace vibedab
