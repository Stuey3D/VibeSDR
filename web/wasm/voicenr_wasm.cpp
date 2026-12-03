// voicenr_wasm.cpp — ★★★ b101 the web client's NR + auto notch on a SHARED TUNER, as WebAssembly (web/client/src/clientNr.ts).
//
// The SAME VoiceNR (vibedsp/voice_clean.cpp) and AutoNotch (decoders/auto_notch.cpp) the server, the iOS app and the
// Android app run — compiled, not rewritten. One engine per audio stream; the Worker drives it once per decoded Opus
// frame with the values that frame carried (vibe_nr_side.h), the way the server's FxStream does per block.
// Built by scripts/build-voicenr-wasm.sh, twice: wasm simd128 (auto-vectorised -msimd128) and scalar — the page picks
// the SIMD one where WebAssembly.validate says the browser has it. The output is committed as
// web/client/src/generated/voicenrWasm.ts (base64), so build-web needs no WebAssembly toolchain.
#include "vibedsp/voice_clean.h"
#include "decoders/auto_notch.h"
#include <cmath>
#include <cstdlib>

// ★ No stdio in the module: libc++'s verbose abort and libc++abi's operator new would pull in printf, stderr and four WASI
//   imports (~20 KB) for messages nobody can read. A broken invariant traps instead (the Worker reports the fault), and
//   allocation is plain malloc — only vnr_create / vnr_buffer allocate.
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
    vibedsp::VoiceNR nr;
    vibe::AutoNotch notch;
    float* buf = nullptr;
    int cap = 0;
    float strength = -1.0f;
    explicit Engine(int sr) : nr(sr) {}
};
}

extern "C" {
__attribute__((export_name("vnr_create"))) Engine* vnr_create(int sampleRate) { return new Engine(sampleRate); }
__attribute__((export_name("vnr_destroy"))) void vnr_destroy(Engine* e) { if (e) { std::free(e->buf); delete e; } }
/** The engine's sample buffer, at least n floats — the Worker writes the decoded mono into it, calls vnr_process, reads it back. */
__attribute__((export_name("vnr_buffer"))) float* vnr_buffer(Engine* e, int n) {
    if (!e || n <= 0) return nullptr;
    if (n > e->cap) { std::free(e->buf); e->buf = (float*)std::malloc(sizeof(float) * (size_t)n); e->cap = e->buf ? n : 0; }
    return e->buf;
}
/** This frame's settings and values (NaN = unknown for the carrier and the SNR). */
__attribute__((export_name("vnr_set"))) void vnr_set(Engine* e, float strength, int autoOn, float gainDb, float carrierDb,
                                                     float snrDb, int broadcast) {
    if (!e) return;
    if (strength != e->strength) { e->nr.setStrength(strength); e->strength = strength; }
    e->nr.setAuto(autoOn != 0);
    e->nr.setInputGainDb(gainDb);
    e->nr.setCarrierDb(carrierDb);
    e->nr.setChannelSnrDb(snrDb);
    e->nr.setBroadcastHint(broadcast != 0);
}
/** In place on the first n samples of the buffer: the notch first (it removes steady carriers NR would learn as the noise
 *  floor), then NR — the server's order. */
__attribute__((export_name("vnr_process"))) void vnr_process(Engine* e, int n, int doNr, int doNotch) {
    if (!e || !e->buf || n <= 0 || n > e->cap) return;
    if (doNotch) e->notch.process(e->buf, n);
    if (doNr) e->nr.process(e->buf, n);
}
__attribute__((export_name("vnr_live"))) float vnr_live(Engine* e) { return e ? e->nr.strengthInUse() : -1.0f; }
__attribute__((export_name("vnr_reset"))) void vnr_reset(Engine* e, int nr, int notch) {
    if (!e) return;
    if (nr) e->nr.reset();
    if (notch) e->notch.reset();
}
}
