// vibe_signpost.h — ★ 12-17 DIAGNOSTIC MARKS for Instruments (os_signpost, subsystem net.vibesdr.spectrum, category
// "flow"): free unless a trace with the os_signpost instrument is recording. Apple only; nothing elsewhere.
// Used to find where the GPU renderer's spectrum trace stalls 0.3–0.8 s during a pan (Stuart 12-17, hitch_gpu.trace):
// frame in → trace queued / published → renderer picks it up → drawn.
#pragma once
#if defined(__APPLE__)
#include <os/signpost.h>
namespace vibesp {
inline os_log_t log() { static os_log_t l = os_log_create("net.vibesdr.spectrum", "flow"); return l; }
}
#define VIBE_MARK(name, fmt, ...) os_signpost_event_emit(vibesp::log(), OS_SIGNPOST_ID_EXCLUSIVE, name, fmt, ##__VA_ARGS__)
#else
#define VIBE_MARK(name, fmt, ...) do {} while (0)
#endif
