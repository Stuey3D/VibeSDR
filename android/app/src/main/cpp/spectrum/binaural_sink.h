// VibeSDR — the concrete BinauralSink: BinauralTracker (binaural_tracker.h) → the audio engine's BinauralTuning object
// (vibedsp/binaural.h's C API), with the SAME conversions the RN bridge applies today:
//   iOS ios/VibeSDR/VibePowerModule.swift (setBinaural* ~L2178–2200): source/hint/kind → int32Value (truncation),
//     offset hz / deadHz / fullHz / spread edges → floatValue (round to nearest float), dial and the two SSB hints → double.
//   Android VibeStreamModule.kt (setBinaural* ~L585–598): the same — toInt(), toFloat(), Double.
//
// ★★ REGISTRATION — the audio module that OWNS the BinauralTuning handle must hand it over once, before the tracker runs:
//   · iOS: VibePowerModule.swift, after `binauralH` is created:   vibe_binaural_register_tracker_handle(binauralH)
//     (the vibe_binaural_* functions are in VibeLocalSDR's static lib, linked into the same app image).
//   · Android: the handle is VibeBinaural.kt's `h` (created in libvibelocalsdr.so, an object singleton). The tracker runs
//     in libvibespectrum.so, so the handle goes across with
//         VibeSpectrum.nativeRegisterBinaural(h)   →  Java_com_vibesdr_app_VibeSpectrum_nativeRegisterBinaural (below)
//     — Kotlin owes: `@JvmStatic external fun nativeRegisterBinaural(h: Long)` in VibeSpectrum.kt and one call from
//     VibeBinaural's init (or wherever h is known). Optionally pass the owning library's own function table
//     (vibe_binaural_register_tracker(h, api)); with none, this image's copy of vibedsp's C API is used — the same source
//     compiled with the same flags (vibedsp is linked into both .so files), so it is the same code on the same object.
//   Unregister (nullptr) before destroying the handle. Until a handle is registered every call is a no-op, as the JS
//   sink's optional methods were on an older native (`VibePowerModule ?? {}`).
#pragma once
#include <atomic>

#include "binaural_tracker.h"

extern "C" {
/** The seven setters the tracker drives, as vibedsp/binaural.h declares them. */
typedef struct VibeBinauralApi {
    void (*set_source)(void* h, int source, float deadHz, float fullHz);
    void (*set_offset)(void* h, float hz, int valid);
    void (*set_stereo)(void* h, int hint);
    void (*set_dial)(void* h, double hz);
    void (*set_ssb_hint)(void* h, double carrierHz, int valid);
    void (*set_ssb_hint2)(void* h, double carrierHz, int valid);
    void (*set_spread)(void* h, int kind, float edgeLoHz, float edgeHiHz);
} VibeBinauralApi;
/** Register the BinauralTuning handle the native tracker drives (nullptr = none); `api` nullptr = this image's C API. */
void vibe_binaural_register_tracker(void* h, const VibeBinauralApi* api);
/** = vibe_binaural_register_tracker(h, nullptr) — the iOS call (one image). */
void vibe_binaural_register_tracker_handle(void* h);
/** This image's own table (vibe_binaural_set_*) — for a library that owns the handle to pass to another. */
const VibeBinauralApi* vibe_binaural_api(void);
}

namespace vibespec {

/** Calls the registered handle's setters (any thread may call them: they only store atomics — binaural.h THREAD RULES). */
class CBinauralSink final : public BinauralSink {
public:
    void setBinauralSource(int source, double deadHz, double fullHz) override;
    void setBinauralOffset(double hz, bool valid) override;
    void setBinauralStereo(int hint) override;
    void setBinauralDial(double hz) override;
    void setBinauralSsbHint(double carrierHz, bool valid) override;
    void setBinauralSsbHint2(double carrierHz, bool valid) override;
    void setBinauralSpread(int kind, double edgeLoHz, double edgeHiHz) override;
    /** The process-wide sink (the registered handle). */
    static CBinauralSink& shared();
};

}  // namespace vibespec
