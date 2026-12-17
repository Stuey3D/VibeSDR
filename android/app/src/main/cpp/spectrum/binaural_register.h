// VibeSDR — the C declarations of the native binaural tracker's registration (binaural_sink.cpp), readable from C / Swift
// (ios/VibeSDR/VibeSpectrumHooks.h includes this). The audio module that OWNS the BinauralTuning handle calls
// vibe_binaural_register_tracker_handle(h) once after creating it, and with NULL before destroying it.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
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
/** Register the BinauralTuning handle the native tracker drives (NULL = none); `api` NULL = this image's C API. */
void vibe_binaural_register_tracker(void* h, const VibeBinauralApi* api);
/** = vibe_binaural_register_tracker(h, NULL) — the iOS call (one image). */
void vibe_binaural_register_tracker_handle(void* h);
/** This image's own table (vibe_binaural_set_*) — for a library that owns the handle to pass to another. */
const VibeBinauralApi* vibe_binaural_api(void);
#ifdef __cplusplus
}
#endif
