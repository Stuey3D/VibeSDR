// shaping_wasm.cpp — ★★★ 12-24 AUDIO SHAPING in the browser: the listener's EQ → preamp → compressor → limiter, the SAME
// vibedsp/audio_shaping.h the app runs (one implementation — the presets come from audio_shaping_presets.h through
// src/generated/shapingPresets.ts). The page runs it in the playout worklet (audio.ts VibeSink), after every decode path and
// as the app does. Built by scripts/build-shaping-wasm.sh (wasi-sdk).
#include "vibedsp/audio_shaping.h"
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
struct Sh { vibedsp::AudioShaper s; float* buf = nullptr; int cap = 0; };
}
#define EXPORT(n) extern "C" __attribute__((export_name(n)))
EXPORT("sh_create") Sh* sh_create() { return new Sh(); }
/** A planar scratch of n frames per channel: [L × n][R × n]. The pointer stays valid until a larger n is asked for. */
EXPORT("sh_buffer") float* sh_buffer(Sh* h, int n) {
    if (n > h->cap) { std::free(h->buf); h->buf = (float*)std::malloc(sizeof(float) * 2 * n); h->cap = n; }
    return h->buf;
}
EXPORT("sh_process") void sh_process(Sh* h, int n, float fs) { h->s.process(h->buf, h->buf + n, n, fs); }
EXPORT("sh_set_band") void sh_set_band(Sh* h, int b, float db) { h->s.setBand(b, db); }
EXPORT("sh_set_preamp") void sh_set_preamp(Sh* h, float db) { h->s.setPreamp(db); }
EXPORT("sh_set_trim") void sh_set_trim(Sh* h, float db) { h->s.setTrim(db); }
EXPORT("sh_set_comp") void sh_set_comp(Sh* h, int m) { h->s.setCompressor(m); }
EXPORT("sh_active") int sh_active(Sh* h) { return h->s.active() ? 1 : 0; }
EXPORT("sh_limiter_db") float sh_limiter_db(Sh* h) { return h->s.limiterDb(); }
