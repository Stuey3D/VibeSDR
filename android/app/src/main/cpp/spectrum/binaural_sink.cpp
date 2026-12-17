// VibeSDR — CBinauralSink (binaural_sink.h): the native binaural tracker → vibedsp/binaural.h's C API.
#include "binaural_sink.h"

#include "binaural.h"   // vibedsp: the vibe_binaural_* C API (VibeLocalSDR's static lib on iOS; vibedsp on Android)

#ifdef __ANDROID__
#include <jni.h>
#include <cstdint>
#endif

namespace {
const VibeBinauralApi kOwnApi = {
    vibe_binaural_set_source, vibe_binaural_set_offset, vibe_binaural_set_stereo, vibe_binaural_set_dial,
    vibe_binaural_set_ssb_hint, vibe_binaural_set_ssb_hint2, vibe_binaural_set_spread,
};
// ★ One pair, published together: the api is stored first, the handle last (release), read handle-first (acquire).
std::atomic<const VibeBinauralApi*> gApi{&kOwnApi};
std::atomic<void*> gHandle{nullptr};

inline bool get(void*& h, const VibeBinauralApi*& api) {
    h = gHandle.load(std::memory_order_acquire);
    if (!h) return false;
    api = gApi.load(std::memory_order_relaxed);
    return api != nullptr;
}
// The bridges' conversions: Swift NSNumber.int32Value / Kotlin Double.toInt() (integral values here), floatValue / toFloat().
inline int toInt(int v) { return v; }
inline float toF(double v) { return (float)v; }
}  // namespace

extern "C" {
void vibe_binaural_register_tracker(void* h, const VibeBinauralApi* api) {
    gApi.store(api ? api : &kOwnApi, std::memory_order_relaxed);
    gHandle.store(h, std::memory_order_release);
}
void vibe_binaural_register_tracker_handle(void* h) { vibe_binaural_register_tracker(h, nullptr); }
const VibeBinauralApi* vibe_binaural_api(void) { return &kOwnApi; }

#ifdef __ANDROID__
/** VibeSpectrum.nativeRegisterBinaural(h: Long) — VibeBinaural.kt's handle (0 = none). */
JNIEXPORT void JNICALL Java_com_vibesdr_app_VibeSpectrum_nativeRegisterBinaural(JNIEnv*, jclass, jlong h) {
    vibe_binaural_register_tracker((void*)(intptr_t)h, nullptr);
}
#endif
}

namespace vibespec {

CBinauralSink& CBinauralSink::shared() { static CBinauralSink s; return s; }

void CBinauralSink::setBinauralSource(int source, double deadHz, double fullHz) {
    void* h; const VibeBinauralApi* a;
    if (get(h, a) && a->set_source) a->set_source(h, toInt(source), toF(deadHz), toF(fullHz));
}
void CBinauralSink::setBinauralOffset(double hz, bool valid) {
    void* h; const VibeBinauralApi* a;
    if (get(h, a) && a->set_offset) a->set_offset(h, toF(hz), valid ? 1 : 0);
}
void CBinauralSink::setBinauralStereo(int hint) {
    void* h; const VibeBinauralApi* a;
    if (get(h, a) && a->set_stereo) a->set_stereo(h, toInt(hint));
}
void CBinauralSink::setBinauralDial(double hz) {
    void* h; const VibeBinauralApi* a;
    if (get(h, a) && a->set_dial) a->set_dial(h, hz);
}
void CBinauralSink::setBinauralSsbHint(double carrierHz, bool valid) {
    void* h; const VibeBinauralApi* a;
    if (get(h, a) && a->set_ssb_hint) a->set_ssb_hint(h, carrierHz, valid ? 1 : 0);
}
void CBinauralSink::setBinauralSsbHint2(double carrierHz, bool valid) {
    void* h; const VibeBinauralApi* a;
    if (get(h, a) && a->set_ssb_hint2) a->set_ssb_hint2(h, carrierHz, valid ? 1 : 0);
}
void CBinauralSink::setBinauralSpread(int kind, double edgeLoHz, double edgeHiHz) {
    void* h; const VibeBinauralApi* a;
    if (get(h, a) && a->set_spread) a->set_spread(h, toInt(kind), toF(edgeLoHz), toF(edgeHiHz));
}

}  // namespace vibespec
