// VibeSDR — the audio's playout delay handed to the spectrum engine NATIVELY (12-17, native-everything).
// ★★ WHY: the waterfall waits for the sound (wf_av_sync.h). JS read the delay from the audio module 4×/s with a BLOCKING
//   synchronous native call (audioPlayoutMs — 6.5 % of the JS thread's own time on 699) only to hand it straight back to
//   the native engine (setAudioDelay). Now the audio module registers a getter once and the engine polls it itself, at
//   the same 250 ms cadence, on its own thread. No getter registered (Android until its module does) = the JS path.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
/** Playout delay in ms (−1 = nothing playing). Called on the spectrum engine's thread; must be cheap and thread-safe. */
typedef double (*vibe_playout_fn)(void* ctx);
/** Register (fn non-null) or clear (fn null). The audio module calls it once when it starts, and with null on teardown. */
void vibe_spectrum_set_playout_provider(vibe_playout_fn fn, void* ctx);
#ifdef __cplusplus
}
#endif
