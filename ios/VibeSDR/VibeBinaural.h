// ★ BINAURAL TUNING's C API, for Swift — the implementation is vibedsp/binaural.cpp, compiled into
//   libvibelocalsdr_ios.a (modules/vibe-local-sdr/build_ios.sh) and, for Android, into libvibelocalsdr.so. ONE
//   implementation on both platforms: the far-ear spatialiser (level, delay, head shadow), the WFM stereo
//   hand-off, and the SSB voice-offset source on its own worker thread.
// ★★ A HAND-KEPT MIRROR of the extern "C" block at the bottom of vibedsp/binaural.h (Swift cannot read that C++
//    header). Same names, same argument order — change both or neither.
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
void* vibe_binaural_create(void);
void  vibe_binaural_destroy(void* h);
void  vibe_binaural_set_enabled(void* h, int on);
/** 1 while the caller should run process: enabled, OR switched off and still gliding back to the untouched input
 *  (the lean to centre, the spread's 10.7 ms delay out) — skipping it then would click. */
int   vibe_binaural_enabled(void* h);
/** source: 0 none, 1 given (set_offset), 2 SSB USB, 3 SSB LSB. 0 pan inside ±deadHz, full at ±fullHz. Any thread. */
void  vibe_binaural_set_source(void* h, int source, float deadHz, float fullHz);
/** Signed Hz, + = signal ABOVE the dial (lean right). Any thread. */
void  vibe_binaural_set_offset(void* h, float hz, int valid);
/** 0 mono / not a stereo mode, 1 stereo locked, 2 unknown (measure the audio). Any thread. */
void  vibe_binaural_set_stereo(void* h, int hint);
void  vibe_binaural_set_dial(void* h, double hz);
/** The waterfall's SSB carrier, ABSOLUTE Hz (valid 0 = none seen) — the coarse cue. Any thread. */
void  vibe_binaural_set_ssb_hint(void* h, double carrierHz, int valid);
/** A SECOND voice the waterfall sees in the passband, ABSOLUTE Hz (valid 0 = none): with the first ≥ 300 Hz away, the
 *  passband is CROWDED and each voice is placed by its own frequency (no whole-image lean). */
void  vibe_binaural_set_ssb_hint2(void* h, double carrierHz, int valid);
/** The mode's spread map: 0 none (AM, FM, DAB), 1 USB, 2 LSB, 3 CW (upper), 4 CW (lower) — not a style: how much
 *  spread is the off-tune weight, none on tune. Edges = the default SSB passband (audio Hz). Any thread. */
void  vibe_binaural_set_spread(void* h, int kind, float edgeLoHz, float edgeHiHz);
/** Audio thread. Planar stereo float, in place. */
void  vibe_binaural_process_planar(void* h, float* L, float* R, int n, int rate);
/** Audio thread. int16 interleaved (inCh 1 or 2) → int16 stereo interleaved. Returns frames. */
int   vibe_binaural_process_i16(void* h, const int16_t* in, int inCh, int frames, int rate, int16_t* outStereo);
/** [enabled, source, offsetHz, offsetValid, pan, stereoWeight, ssbEstimates, ssbAccepted, ringDrops,
 *   spreadAmount, coarseHeld, spreadCwCentreHz, crowd] — up to `cap`. */
int   vibe_binaural_stats(void* h, float* out, int cap);
/** ★★★ The scanner's SSB probe (binaural.h BinauralTuning::setSsbProbe): sideband +1 USB, −1 LSB, 0 off. */
void  vibe_binaural_set_ssb_probe(void* h, int sideband, double dialHz);
/** A COPY of the audio for the probe, while binaural is not processing it. Never modifies the buffers. */
void  vibe_binaural_probe_feed_planar(void* h, const float* L, const float* R, int n, int rate);
void  vibe_binaural_probe_feed_i16(void* h, const int16_t* in, int inCh, int frames, int rate);
/** 1 + *hz (+ = the signal is ABOVE the dial → tune up) when the probe has a trusted answer, else 0. */
int   vibe_binaural_ssb_probe(void* h, float* hz);
#ifdef __cplusplus
}
#endif
