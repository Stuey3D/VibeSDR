// test_fm_sdr_nr.cpp — ★★★ 12-11 AN SDR's TWO-EAR FM: the apps' Adaptive NR strength = the web's, per SNR.
//
// The web (clientNr.ts / audio.ts) runs vnr_side (web/wasm/voicenr_wasm.cpp) on gSnr = clamp(3.1 + 1.6·snr, 0, 60) for an
// SDR's stereo FM frame (no kClientFx, no kServerNotch) — the curve Stuart approved by ear 12-11. The apps (iOS
// VibePowerModule.cnrEngine, Android VibeClientNr.nrEngine) run VoiceNR::processLinked through the C API, and on those
// frames now call vibe_voicenr_set_fm_sdr(h, 1, snr). This test compiles the WEB'S OWN vnr_side natively (the same .cpp the
// wasm is built from) and drives both, side by side, to steady state on noise — the NRnn each would show:
//   web  = vnr_side's return (the level in use as a strength) × 80   (NR100 = 1.25)
//   app  = vibe_voicenr_strength_in_use × 80, driven exactly as the two wrappers drive it
//   old  = the app before 12-11 (set_fm_sdr off: autoFactor on the raw snr) — for the record, and = a TEF's frames now.
// PASS = |web − app| ≤ 3 NR points at every snr 0…35 dB, sliders 50 / 75 / 100, and fmSdrFactor = the web's formula.
//
// Build (host only):  cmake -S . -B build && cmake --build build --target vibedsp_fm_sdr_nr_tests && ./build/vibedsp_fm_sdr_nr_tests
#include "voice_clean.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <algorithm>

extern "C" {   // web/wasm/voicenr_wasm.cpp, compiled for the host
void* vnr_create(int sampleRate);
void  vnr_destroy(void* e);
float* vnr_buffer(void* e, int n);
void  vnr_set(void* e, float strength, int autoOn, float gainDb, float carrierDb, float snrDb, int broadcast);
float vnr_side(void* e, int n, float strength, int autoOn, float snrDb);
}

static uint32_t rng = 12345u;
static float noise() { rng = rng * 1664525u + 1013904223u; return ((float)(rng >> 8) / 16777216.0f - 0.5f) * 0.05f; }

int main() {
    const int sr = 48000, n = 960, frames = 30 * sr / n;   // 20 ms frames, 30 s: the 4 s glide down is long settled
    int fails = 0;
    float worst = 0.0f;
    // ── the pure function = the web's formula (clientNr.ts gSnr → vnr_side's af), to the float ──
    for (float st : { 0.625f, 0.9375f, 1.25f })
        for (float snr = -5.0f; snr <= 50.0f; snr += 0.25f) {
            const float g = std::min(60.0f, std::max(0.0f, 3.1f + 1.6f * snr));
            const float user = std::max(0.0f, std::min(1.0f, st / 1.25f));
            float s = g - 5.5f; s -= 4.0f * (user - 0.75f) / 0.25f;
            float af = vibedsp::VoiceNR::autoFactor(s);
            af *= std::max(0.0f, std::min(1.0f, (38.0f - g) / (38.0f - 34.0f)));
            if (std::fabs(af - vibedsp::VoiceNR::fmSdrFactor(snr, st)) > 1e-6f) { std::printf("FAIL factor st %.4f snr %.2f\n", st, snr); fails++; }
        }
    if (vibedsp::VoiceNR::fmSdrFactor(NAN, 0.9375f) != 1.0f) { std::printf("FAIL NaN snr is not the whole slider (the web's rule)\n"); fails++; }

    for (int slider : { 50, 75, 100 }) {
        const float st = slider / 100.0f * 1.25f;
        std::printf("\nslider NR%d (strength %.4f) — NR in use at steady state\n  snr   web   app   diff   old-app\n", slider, st);
        for (int snr = 0; snr <= 35; snr++) {
            void* w = vnr_create(sr);
            float* wb = vnr_buffer(w, 2 * n);
            const float gSnr = std::min(60.0f, std::max(0.0f, 3.1f + 1.6f * (float)snr));   // clientNr.ts, SDR frame
            float web = -1.0f;
            void* a = vibe_voicenr_create(sr);
            void* o = vibe_voicenr_create(sr);
            static float L[n], R[n], L2[n], R2[n];
            for (int f = 0; f < frames; f++) {
                for (int i = 0; i < n; i++) { L[i] = noise(); R[i] = noise(); L2[i] = L[i]; R2[i] = R[i]; wb[i] = L[i]; wb[n + i] = R[i]; }
                vnr_set(w, st, 1, 0.0f, NAN, (float)snr, 1);
                web = vnr_side(w, n, st, 1, gSnr);
                // the apps' wrappers, per frame (cnrEngine / nrEngine), two ears, an SDR's FM: no kClientFx, no kServerNotch
                for (void* h : { a, o }) {
                    vibe_voicenr_set_strength(h, st);
                    vibe_voicenr_set_broadcast_hint(h, 1);
                    vibe_voicenr_set_levels(h, 0.0f, NAN);
                    vibe_voicenr_set_auto(h, 1);
                    vibe_voicenr_set_channel_snr(h, (float)snr);
                }
                vibe_voicenr_set_fm_sdr(a, 1, (float)snr);
                vibe_voicenr_set_fm_sdr(o, 0, (float)snr);
                vibe_voicenr_process_linked(a, L, R, n);
                vibe_voicenr_process_linked(o, L2, R2, n);
            }
            const float nrWeb = web * 80.0f, nrApp = vibe_voicenr_strength_in_use(a) * 80.0f, nrOld = vibe_voicenr_strength_in_use(o) * 80.0f;
            const float d = nrApp - nrWeb;
            worst = std::max(worst, std::fabs(d));
            std::printf("  %3d  %5.1f %5.1f  %+5.1f   %5.1f%s\n", snr, nrWeb, nrApp, d, nrOld, std::fabs(d) > 3.0f ? "   FAIL" : "");
            if (std::fabs(d) > 3.0f) fails++;
            vnr_destroy(w); vibe_voicenr_destroy(a); vibe_voicenr_destroy(o);
        }
    }
    std::printf("\nworst |web - app| = %.2f NR points; %s\n", worst, fails ? "FAIL" : "PASS");
    return fails ? 1 : 0;
}
