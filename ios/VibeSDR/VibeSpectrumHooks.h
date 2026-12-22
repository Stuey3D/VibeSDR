// VibeSDR — C entry points of the native spectrum engine (pod VibeSpectrum) that the app's Swift calls. 12-17 native-everything.
#pragma once
#include "../../android/app/src/main/cpp/spectrum/av_playout_hook.h"

#ifdef __cplusplus
extern "C" {
#endif
/** ★ 12-17 UberSDR's radiod channel SNR (raw bb − N0) + baseband power, per throttled packet → the native meter (meter_core.cpp). */
void vibeMeterUberSignal(double snr, double dbfs);
/** ★★ 12-22 the native SNR history card's read (meter_core.cpp): 1 + the reading and the bar's map, 0 = none. */
int vibeMeterSnrNow(double* snr, int* map);
/** ★★ 12-22 the native cards' read (meter_core.cpp): level, raw, sql, gate, levelDbm, snrShowDb, map, active, sqlAutoOk. */
int vibeMeterNowRead(double* out, int n);
#ifdef __cplusplus
}
#endif
#include "../../android/app/src/main/cpp/spectrum/binaural_register.h"   // ★ 12-17 vibe_binaural_register_tracker_handle
