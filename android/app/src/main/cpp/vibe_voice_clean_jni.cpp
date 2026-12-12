// ★ JNI for the app's client NR / NB on network audio (UberSDR) — vibedsp/voice_clean's VoiceNR and AudioImpulseBlanker,
//   the SAME objects iOS reaches through the C API (ios/VibeSDR/VibeVoiceClean.h) and VibeServer runs per listener.
//   Kotlin: VibeVoiceClean (VibeVoiceClean.kt). Called on the decode thread only; never allocates per call.
#include <jni.h>
#include <cstdint>
#include "vibedsp/voice_clean.h"
#include "vibedsp/mains_notch.h"

extern "C" int vibe_nr_broadcast_music(double hz, const char* mode, double lat, double lon, int havePos);   // local_sdr_shim.cpp

static inline void* H(jlong h) { return (void*)(intptr_t)h; }

extern "C" JNIEXPORT jlong JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nCreateNr(JNIEnv*, jclass, jint sr) { return (jlong)(intptr_t)vibe_voicenr_create(sr); }
extern "C" JNIEXPORT jlong JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nCreateNb(JNIEnv*, jclass, jint sr) { return (jlong)(intptr_t)vibe_audionb_create(sr); }
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nDestroy(JNIEnv*, jclass, jlong nr, jlong nb) {
    vibe_voicenr_destroy(H(nr)); vibe_audionb_destroy(H(nb));
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nConfigure(JNIEnv*, jclass, jlong nr, jlong nb, jint sr) {
    vibe_voicenr_configure(H(nr), sr); vibe_audionb_configure(H(nb), sr);
}
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nSetStrength(JNIEnv*, jclass, jlong nr, jfloat s) { vibe_voicenr_set_strength(H(nr), s); }
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nReset(JNIEnv*, jclass, jlong nr, jlong nb) { vibe_voicenr_reset(H(nr)); vibe_audionb_reset(H(nb)); }
/** NB then NR (the order every caller uses: an impulse would otherwise smear across an NR frame), in place. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nProcess(JNIEnv* env, jclass, jlong nr, jlong nb, jfloatArray buf, jint n,
                                             jboolean doNb, jboolean doNr) {
    if (n <= 0 || (!doNb && !doNr)) return;
    auto* p = static_cast<float*>(env->GetPrimitiveArrayCritical(buf, nullptr));
    if (!p) return;
    if (doNb) vibe_audionb_process(H(nb), p, n);
    if (doNr) vibe_voicenr_process(H(nr), p, n);
    env->ReleasePrimitiveArrayCritical(buf, p, 0);
}
extern "C" JNIEXPORT jfloat JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nBlankedFraction(JNIEnv*, jclass, jlong nb) { return vibe_audionb_blanked_fraction(H(nb)); }
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nSetBroadcastHint(JNIEnv*, jclass, jlong nr, jboolean on) { vibe_voicenr_set_broadcast_hint(H(nr), on ? 1 : 0); }
extern "C" JNIEXPORT jboolean JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nBroadcastMusic(JNIEnv* env, jclass, jdouble hz, jstring mode, jdouble lat, jdouble lon, jboolean havePos) {
    const char* m = env->GetStringUTFChars(mode, nullptr);
    const int r = vibe_nr_broadcast_music(hz, m ? m : "", lat, lon, havePos ? 1 : 0);
    if (m) env->ReleaseStringUTFChars(mode, m);
    return r ? JNI_TRUE : JNI_FALSE;
}

/* ★★★ b101 CLIENT NR on a VibeServer shared tuner (vibe_nr_side.h): the server's per-frame values, Adaptive, and the level
 *  in use — VibeClientNr.kt drives them per frame before nProcess, as the server drives its own VoiceNR per block. */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nSetLevels(JNIEnv*, jclass, jlong nr, jfloat gainDb, jfloat carrierDb) { vibe_voicenr_set_levels(H(nr), gainDb, carrierDb); }
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nSetAuto(JNIEnv*, jclass, jlong nr, jboolean on) { vibe_voicenr_set_auto(H(nr), on ? 1 : 0); }
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nSetChannelSnr(JNIEnv*, jclass, jlong nr, jfloat db) { vibe_voicenr_set_channel_snr(H(nr), db); }
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nSetFmSdr(JNIEnv*, jclass, jlong nr, jboolean on, jfloat snrDb) { vibe_voicenr_set_fm_sdr(H(nr), on ? 1 : 0, snrDb); }
extern "C" JNIEXPORT jfloat JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nStrengthInUse(JNIEnv*, jclass, jlong nr) { return vibe_voicenr_strength_in_use(H(nr)); }

/* ★★★ b103 a TEF on a VibeServer: the server sends plain audio and the phone does the rest — two ears LINKED (the server's
 *  own stereo NR) and ELECTRIC NOTCH (vibedsp/mains_notch.h). */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nProcessLinked(JNIEnv* env, jclass, jlong nr, jfloatArray l, jfloatArray r, jint n) {
    if (n <= 0) return;
    auto* pl = static_cast<float*>(env->GetPrimitiveArrayCritical(l, nullptr));
    auto* pr = pl ? static_cast<float*>(env->GetPrimitiveArrayCritical(r, nullptr)) : nullptr;
    if (pl && pr) vibe_voicenr_process_linked(H(nr), pl, pr, n);
    if (pr) env->ReleasePrimitiveArrayCritical(r, pr, 0);
    if (pl) env->ReleasePrimitiveArrayCritical(l, pl, 0);
}
extern "C" JNIEXPORT jlong JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nMainsCreate(JNIEnv*, jclass, jint sr) { return (jlong)(intptr_t)vibe_mainsnotch_create(sr); }
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nMainsDestroy(JNIEnv*, jclass, jlong h) { vibe_mainsnotch_destroy(H(h)); }
/** r null = mono */
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeVoiceClean_nMainsProcess(JNIEnv* env, jclass, jlong h, jfloatArray l, jfloatArray r, jint n, jint hz) {
    if (n <= 0 || !h) return;
    auto* pl = static_cast<float*>(env->GetPrimitiveArrayCritical(l, nullptr));
    auto* pr = (pl && r) ? static_cast<float*>(env->GetPrimitiveArrayCritical(r, nullptr)) : nullptr;
    if (pl) vibe_mainsnotch_process(H(h), pl, pr, n, hz, 0);
    if (pr) env->ReleasePrimitiveArrayCritical(r, pr, 0);
    if (pl) env->ReleasePrimitiveArrayCritical(l, pl, 0);
}

/* ★★★ 12-12 G — the web's broadcast-FM stereo NR (vibedsp/fm_g_nr.h), VibeFmG.kt. */
extern "C" JNIEXPORT jlong JNICALL
Java_com_vibesdr_app_VibeFmG_nCreate(JNIEnv*, jclass, jint sr) { return reinterpret_cast<jlong>(vibe_fmg_create(sr)); }
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeFmG_nDestroy(JNIEnv*, jclass, jlong h) { vibe_fmg_destroy(H(h)); }
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeFmG_nReset(JNIEnv*, jclass, jlong h) { vibe_fmg_reset(H(h)); }
extern "C" JNIEXPORT void JNICALL
Java_com_vibesdr_app_VibeFmG_nSet(JNIEnv*, jclass, jlong h, jfloat st, jboolean au, jfloat gainDb, jfloat carrierDb, jfloat snrDb, jboolean bc) {
    vibe_fmg_set(H(h), st, au ? 1 : 0, gainDb, carrierDb, snrDb, bc ? 1 : 0);
}
extern "C" JNIEXPORT jfloat JNICALL
Java_com_vibesdr_app_VibeFmG_nProcess(JNIEnv* env, jclass, jlong h, jfloatArray l, jfloatArray r, jint n, jfloat st, jboolean au, jfloat gSnr) {
    if (n <= 0) return -1.0f;
    float lv = -1.0f;
    auto* pl = static_cast<float*>(env->GetPrimitiveArrayCritical(l, nullptr));
    auto* pr = pl ? static_cast<float*>(env->GetPrimitiveArrayCritical(r, nullptr)) : nullptr;
    if (pl && pr) lv = vibe_fmg_process(H(h), pl, pr, n, st, au ? 1 : 0, gSnr);
    if (pr) env->ReleasePrimitiveArrayCritical(r, pr, 0);
    if (pl) env->ReleasePrimitiveArrayCritical(l, pl, 0);
    return lv;
}
