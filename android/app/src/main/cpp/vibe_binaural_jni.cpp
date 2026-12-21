// ★ JNI for V12 BINAURAL TUNING — vibedsp/binaural.h's BinauralTuning, the SAME object iOS reaches through its C API.
//   Kotlin: VibeBinaural (VibeBinaural.kt). The setters only store atomics (any thread); the process calls run on
//   the AudioTrack writer threads (vibesdr-ext, vibesdr-decode) and never block.
#include <cmath>
#include <jni.h>
#include <cstdint>
#include "vibedsp/binaural.h"

static inline void* H(jlong h) { return (void*)(intptr_t)h; }

extern "C" JNIEXPORT jlong JNICALL
Java_com_vibesdr_app_VibeBinaural_nCreate(JNIEnv*, jclass) { return (jlong)(intptr_t)vibe_binaural_create(); }

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeBinaural_nSetEnabled(JNIEnv*, jclass, jlong h, jboolean on) { vibe_binaural_set_enabled(H(h), on ? 1 : 0); }

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeBinaural_nSetSource(JNIEnv*, jclass, jlong h, jint src, jfloat dead, jfloat full) {
    vibe_binaural_set_source(H(h), src, dead, full);
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeBinaural_nSetOffset(JNIEnv*, jclass, jlong h, jfloat hz, jboolean valid) {
    vibe_binaural_set_offset(H(h), hz, valid ? 1 : 0);
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeBinaural_nSetStereo(JNIEnv*, jclass, jlong h, jint hint) { vibe_binaural_set_stereo(H(h), hint); }

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeBinaural_nSetDial(JNIEnv*, jclass, jlong h, jdouble hz) { vibe_binaural_set_dial(H(h), hz); }

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeBinaural_nSetSsbHint(JNIEnv*, jclass, jlong h, jdouble carrierHz, jboolean valid) {
    vibe_binaural_set_ssb_hint(H(h), carrierHz, valid ? 1 : 0);
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeBinaural_nSetSsbHint2(JNIEnv*, jclass, jlong h, jdouble carrierHz, jboolean valid) {
    vibe_binaural_set_ssb_hint2(H(h), carrierHz, valid ? 1 : 0);
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeBinaural_nSetSpread(JNIEnv*, jclass, jlong h, jint kind, jfloat lo, jfloat hi) {
    vibe_binaural_set_spread(H(h), kind, lo, hi);
}

/** int16 interleaved (inCh 1|2) → int16 STEREO interleaved. Returns frames written (0 if `out` is short). */
extern "C" JNIEXPORT jint JNICALL
Java_com_vibesdr_app_VibeBinaural_nProcessShorts(JNIEnv* env, jclass, jlong h, jshortArray in, jint inCh, jint frames,
                                                 jint rate, jshortArray out) {
    if (!h || frames <= 0 || (inCh != 1 && inCh != 2)) return 0;
    if (env->GetArrayLength(in) < frames * inCh || env->GetArrayLength(out) < frames * 2) return 0;
    // ★ Critical regions: no copy on the audio thread. Nothing inside calls back into the JVM or waits.
    auto* src = (jshort*)env->GetPrimitiveArrayCritical(in, nullptr);
    if (!src) return 0;
    auto* dst = (jshort*)env->GetPrimitiveArrayCritical(out, nullptr);
    if (!dst) { env->ReleasePrimitiveArrayCritical(in, src, JNI_ABORT); return 0; }
    const int n = vibe_binaural_process_i16(H(h), (const int16_t*)src, inCh, frames, rate, (int16_t*)dst);
    env->ReleasePrimitiveArrayCritical(out, dst, 0);
    env->ReleasePrimitiveArrayCritical(in, src, JNI_ABORT);
    return n;
}

/** The same on little-endian PCM16 BYTES (the decode thread's MediaCodec output). Returns BYTES written. */
extern "C" JNIEXPORT jint JNICALL
Java_com_vibesdr_app_VibeBinaural_nProcessBytes(JNIEnv* env, jclass, jlong h, jbyteArray in, jint inCh, jint frames,
                                                jint rate, jbyteArray out) {
    if (!h || frames <= 0 || (inCh != 1 && inCh != 2)) return 0;
    if (env->GetArrayLength(in) < frames * inCh * 2 || env->GetArrayLength(out) < frames * 4) return 0;
    auto* src = (jbyte*)env->GetPrimitiveArrayCritical(in, nullptr);
    if (!src) return 0;
    auto* dst = (jbyte*)env->GetPrimitiveArrayCritical(out, nullptr);
    if (!dst) { env->ReleasePrimitiveArrayCritical(in, src, JNI_ABORT); return 0; }
    // Android is little-endian on every ABI we ship, so the bytes ARE int16 in place.
    const int n = vibe_binaural_process_i16(H(h), (const int16_t*)src, inCh, frames, rate, (int16_t*)dst);
    env->ReleasePrimitiveArrayCritical(out, dst, 0);
    env->ReleasePrimitiveArrayCritical(in, src, JNI_ABORT);
    return n * 4;
}

// ★★★ The scanner's SSB probe (binaural.h BinauralTuning::setSsbProbe) — a COPY of the audio, never modified.
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeBinaural_nSetSsbProbe(JNIEnv*, jclass, jlong h, jint sideband, jdouble dialHz) {
    vibe_binaural_set_ssb_probe(H(h), sideband, dialHz);
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeBinaural_nProbeShorts(JNIEnv* env, jclass, jlong h, jshortArray in, jint inCh, jint frames, jint rate) {
    if (!h || frames <= 0 || (inCh != 1 && inCh != 2) || env->GetArrayLength(in) < frames * inCh) return;
    auto* src = (jshort*)env->GetPrimitiveArrayCritical(in, nullptr);
    if (!src) return;
    vibe_binaural_probe_feed_i16(H(h), (const int16_t*)src, inCh, frames, rate);
    env->ReleasePrimitiveArrayCritical(in, src, JNI_ABORT);
}

extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeBinaural_nProbeBytes(JNIEnv* env, jclass, jlong h, jbyteArray in, jint inCh, jint frames, jint rate) {
    if (!h || frames <= 0 || (inCh != 1 && inCh != 2) || env->GetArrayLength(in) < frames * inCh * 2) return;
    auto* src = (jbyte*)env->GetPrimitiveArrayCritical(in, nullptr);
    if (!src) return;
    vibe_binaural_probe_feed_i16(H(h), (const int16_t*)src, inCh, frames, rate);   // little-endian: bytes ARE int16
    env->ReleasePrimitiveArrayCritical(in, src, JNI_ABORT);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_vibesdr_app_VibeBinaural_nSsbProbe(JNIEnv* env, jclass, jlong h, jfloatArray out) {
    float hz = 0;
    if (!h || !vibe_binaural_ssb_probe(H(h), &hz) || !std::isfinite(hz)) return JNI_FALSE;
    env->SetFloatArrayRegion(out, 0, 1, &hz);
    return JNI_TRUE;
}
