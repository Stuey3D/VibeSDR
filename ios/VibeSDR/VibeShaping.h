// ★★★ 12-24 AUDIO SHAPING's C API, for Swift — the implementation is vibedsp/audio_shaping.h (+ .cpp), compiled into
//   libvibelocalsdr_ios.a (modules/vibe-local-sdr/build_ios.sh) and, for Android, into libvibelocalsdr.so. ONE implementation
//   for every client (the web builds the same header into its wasm): the listener's EQ → preamp → compressor → limiter.
// ★★ A HAND-KEPT MIRROR of vibedsp/audio_shaping.cpp's extern "C" block. Same names, same argument order — change both or neither.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
void* vibe_shaping_create(void);
void  vibe_shaping_destroy(void* h);
/** band 0…14 (the analyser's columns, 25 Hz … 16 kHz), −12 … +12 dB. Any thread. */
void  vibe_shaping_set_band(void* h, int band, float db);
/** −6 … +12 dB. Any thread. */
void  vibe_shaping_set_preamp(void* h, float db);
/** The preset's level match, dB (added to the preamp). Any thread. */
void  vibe_shaping_set_trim(void* h, float db);
/** 0 off, 1 light, 2 heavy. Any thread. */
void  vibe_shaping_set_compressor(void* h, int mode);
/** 1 while shaping anything (or fading out). Neutral → 0 and process leaves every sample untouched. */
int   vibe_shaping_active(void* h);
/** In place, planar; r may be NULL (mono). The audio thread only. */
void  vibe_shaping_process(void* h, float* l, float* r, int frames, float fs);
float vibe_shaping_limiter_db(void* h);
float vibe_shaping_compressor_db(void* h);
#ifdef __cplusplus
}
#endif
