// ssbprobe_wasm.cpp — ★★★ 12-21 the app's SSB mistune estimator for the WEB page, as WebAssembly (web/client/src/ssbProbe.ts).
//
// Stuart 12-21: web Binaural Tuning was "very hit or miss compared to the app" — the web only had the waterfall cue
// (±150-200 Hz), never the estimator that hears the voice's harmonics. This is the SAME vibedsp/binaural.cpp +
// ssb_offset.cpp the iOS and Android apps run, compiled, not rewritten: BinauralTuning's SCANNER PROBE path
// (setSsbProbe / probeFeed / ssbProbe) — the FAST estimator, its gates, the median, a moved dial carried. No threads
// (VIBE_NO_THREADS): the page's Worker pumps the SSB job after every block it feeds.
// Built by scripts/build-ssbprobe-wasm.sh (scalar + simd128), committed as web/client/src/generated/ssbProbeWasm.ts.
#include "vibedsp/binaural.h"
#include <cmath>
#include <cstdlib>

namespace std { inline namespace __2 {
[[noreturn]] void __libcpp_verbose_abort(const char*, ...) noexcept { __builtin_trap(); }
} }
void* operator new(size_t n) { void* p = std::malloc(n ? n : 1); if (!p) __builtin_trap(); return p; }
void* operator new[](size_t n) { return operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
void operator delete[](void* p, size_t) noexcept { std::free(p); }

namespace {
struct Engine {
    vibedsp::BinauralTuning bt{false};   // no worker thread: sp_feed pumps
    float* buf = nullptr;
    int cap = 0;
};
}

extern "C" {
__attribute__((export_name("sp_create"))) Engine* sp_create() { return new Engine(); }
__attribute__((export_name("sp_destroy"))) void sp_destroy(Engine* e) { if (e) { std::free(e->buf); delete e; } }
/** A buffer for `n` mono samples: the page writes into it, then calls sp_feed. */
__attribute__((export_name("sp_buffer"))) float* sp_buffer(Engine* e, int n) {
    if (!e || n <= 0) return nullptr;
    if (n > e->cap) { std::free(e->buf); e->buf = (float*)std::malloc(sizeof(float) * (size_t)n); e->cap = e->buf ? n : 0; }
    return e->buf;
}
/** sideband +1 USB, −1 LSB, 0 off; the dial in Hz (a moved dial moves the held answer). */
__attribute__((export_name("sp_set"))) void sp_set(Engine* e, int sideband, double dialHz) {
    if (e) e->bt.setSsbProbe(sideband, dialHz);
}
/** Feed n samples from the buffer at `rate`, then run the SSB job (what the native worker does every 25 ms). */
__attribute__((export_name("sp_feed"))) void sp_feed(Engine* e, int n, int rate) {
    if (!e || !e->buf || n <= 0 || n > e->cap) return;
    e->bt.probeFeed(e->buf, e->buf, n, rate);
    e->bt.pumpSsbForTest();
}
/** The trusted answer (+ = the signal is ABOVE the dial → tune up), or NaN while there is none. */
__attribute__((export_name("sp_read"))) float sp_read(Engine* e) {
    float hz = 0;
    return e && e->bt.ssbProbe(hz) && std::isfinite(hz) ? hz : NAN;
}
}
