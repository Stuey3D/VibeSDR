// audio_shaping.cpp — ★★★ 12-24 AUDIO SHAPING's C API (audio_shaping.h), for Swift (ios/VibeSDR/VibeShaping.h mirrors it) and the
// Android app's JNI. The web client builds audio_shaping.h into its own wasm (web/wasm/shaping_wasm.cpp).
#include "audio_shaping.h"

extern "C" {
void* vibe_shaping_create(void) { return new vibedsp::AudioShaper(); }
void  vibe_shaping_destroy(void* h) { delete static_cast<vibedsp::AudioShaper*>(h); }
void  vibe_shaping_set_band(void* h, int band, float db) { if (h) static_cast<vibedsp::AudioShaper*>(h)->setBand(band, db); }
void  vibe_shaping_set_preamp(void* h, float db) { if (h) static_cast<vibedsp::AudioShaper*>(h)->setPreamp(db); }
void  vibe_shaping_set_trim(void* h, float db) { if (h) static_cast<vibedsp::AudioShaper*>(h)->setTrim(db); }
void  vibe_shaping_set_compressor(void* h, int mode) { if (h) static_cast<vibedsp::AudioShaper*>(h)->setCompressor(mode); }
int   vibe_shaping_active(void* h) { return h && static_cast<vibedsp::AudioShaper*>(h)->active() ? 1 : 0; }
void  vibe_shaping_process(void* h, float* l, float* r, int frames, float fs) { if (h) static_cast<vibedsp::AudioShaper*>(h)->process(l, r, frames, fs); }
float vibe_shaping_limiter_db(void* h) { return h ? static_cast<vibedsp::AudioShaper*>(h)->limiterDb() : 0.0f; }
float vibe_shaping_compressor_db(void* h) { return h ? static_cast<vibedsp::AudioShaper*>(h)->compressorDb() : 0.0f; }
}
