// ★ The app's own NR and NOISE BLANKER on network (UberSDR) audio — C API for Swift. The implementation is
//   vibedsp/voice_clean.cpp (VoiceNR, AudioImpulseBlanker), compiled into libvibelocalsdr_ios.a (it is in vibedsp/SOURCES,
//   which modules/vibe-local-sdr/build_ios.sh reads) and, for Android, into libvibelocalsdr.so. ONE implementation on both
//   platforms and in VibeServer. Design, sources and measurements: docs/v12/CLEAN-NR.md.
// ★★ A HAND-KEPT MIRROR of the extern "C" block at the bottom of vibedsp/voice_clean.h (Swift cannot read that C++
//    header). Same names, same argument order — change both or neither.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
void* vibe_voicenr_create(int sampleRate);
void  vibe_voicenr_destroy(void* h);
void  vibe_voicenr_configure(void* h, int sampleRate);
/** 0 .. 1.4, the VibeServer slider's strength: 0 = untouched, 0.5 ≈ 5.5 dB, 1.0 ≈ 8.5 dB, 1.4 ≈ 10 dB less noise. */
void  vibe_voicenr_set_strength(void* h, float s);
void  vibe_voicenr_reset(void* h);
/** 1 = AM-family mode inside a broadcast band (music likely): eases off on music. Blended over ~0.5 s. */
void  vibe_voicenr_set_broadcast_hint(void* h, int on);
/** The hint itself, by VibeServer's rule and band table (vibe_bands.h amBroadcastMusic; in local_sdr_shim.cpp). */
int   vibe_nr_broadcast_music(double hz, const char* mode, double lat, double lon, int havePos);
/** In place: n samples in, n out, delayed by vibe_voicenr_latency (one ~21 ms frame). */
void  vibe_voicenr_process(void* h, float* io, int n);
int   vibe_voicenr_latency(void* h);
/** ★ b101 client NR on a VibeServer shared tuner (vibe_nr_side.h): Adaptive on/off, the channel SNR it follows (dB, NaN =
 *  unknown), the receive chain's AGC gain + AM carrier (dB, NaN = not AM) for the next block, and the strength in use. */
void  vibe_voicenr_set_auto(void* h, int on);
void  vibe_voicenr_set_channel_snr(void* h, float db);
/** ★★★ 12-11 an SDR's two-ear FM frame (no kClientFx, no kServerNotch): Adaptive follows the web's curve. on 0 = off. */
void  vibe_voicenr_set_fm_sdr(void* h, int on, float snrDb);
void  vibe_voicenr_set_levels(void* h, float gainDb, float carrierDb);
float vibe_voicenr_strength_in_use(void* h);
/** ★★★ b103 two ears LINKED (a TEF's FM on a VibeServer — the server's own stereo NR, run here). */
void  vibe_voicenr_process_linked(void* h, float* l, float* r, int n);
/** ★★★ 12-12 G — the web's broadcast-FM stereo NR (vibedsp/fm_g_nr.h = web/wasm/voicenr_wasm.cpp vnr_side): SideNR on the
 *  side, VoiceNR on the mid alone. Every two-ear FM frame runs THIS, never the linked NR above (Stuart 12-12: linked was
 *  "more compressed, underwater" than the web at the same level). set = the frame's values; process returns the level in
 *  use as a strength (the badge). gSnrDb: a TEF's / FM-DX's figure as is, an SDR's 3.1 + 1.6·snr. */
void* vibe_fmg_create(int sampleRate);
void  vibe_fmg_destroy(void* h);
void  vibe_fmg_reset(void* h);
void  vibe_fmg_set(void* h, float strength, int autoOn, float gainDb, float carrierDb, float snrDb, int broadcast);
float vibe_fmg_process(void* h, float* l, float* r, int n, float strength, int autoOn, float gSnrDb);
/** ★★★ b103 ELECTRIC NOTCH (vibedsp/mains_notch.h) on plain audio: hz 50 / 60, wide 0 / 1, r = NULL for mono. */
void* vibe_mainsnotch_create(int sampleRate);
void  vibe_mainsnotch_destroy(void* h);
void  vibe_mainsnotch_process(void* h, float* l, float* r, int n, int hz, int wide);

void* vibe_audionb_create(int sampleRate);
void  vibe_audionb_destroy(void* h);
void  vibe_audionb_configure(void* h, int sampleRate);
void  vibe_audionb_reset(void* h);
/** In place: n samples in, n out, delayed by vibe_audionb_latency (~20 ms look-ahead). */
void  vibe_audionb_process(void* h, float* io, int n);
int   vibe_audionb_latency(void* h);
/** Fraction of the audio repaired, smoothed over ~1 s (0..1) — NB's "is it working" readout. */
float vibe_audionb_blanked_fraction(void* h);
#ifdef __cplusplus
}
#endif
