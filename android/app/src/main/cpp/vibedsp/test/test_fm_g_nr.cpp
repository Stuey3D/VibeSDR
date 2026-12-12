// test_fm_g_nr.cpp — ★★★ 12-12 G IN THE APPS = G ON THE WEB, to the bit (Stuart: the app's NR "more compressed, underwater"
// than the web's at the same settings, both badges NR58–59, a TEF on 102.8 Diverse FM).
//
// The web runs vnr_side (web/wasm/voicenr_wasm.cpp) on every two-ear FM frame: SideNR on the side, VoiceNR on the mid alone.
// The apps ran VoiceNR::processLinked at G's level. The apps now run vibedsp::FmGNr through the C API (vibe_fmg_*). This
// test compiles the WEB'S OWN .cpp for the host and drives both with the same frames and settings, exactly as the page's
// Worker drives it (vnr_set then vnr_side, once per 20 ms frame) and as the apps' wrappers drive vibe_fmg_set / _process:
//   1. BIT-IDENTICAL output and the same returned level, every frame, across: Adaptive on/off, sliders 50/75/100, a TEF's
//      figure as is and an SDR's 3.1 + 1.6·snr, an SNR that moves mid-run, frame sizes that change (960 / 480 / 1920).
//   2. FOR THE RECORD — the fault: on a weak stereo station (noise far stronger in the side than the mid, as FM's is), the
//      LINKED NR at G's level against G — its mid floor deeper, its side floor shallower. That is the pair Stuart recorded
//      (the app's mid floor 3–5 dB under the web's, its side 4–6 dB over).
//
// Build (host only):  cmake -S . -B build && cmake --build build --target vibedsp_fm_g_nr_tests && ./build/vibedsp_fm_g_nr_tests
#include "voice_clean.h"
#include "fm_g_nr.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <vector>
#include <algorithm>

extern "C" {   // web/wasm/voicenr_wasm.cpp, compiled for the host
void* vnr_create(int sampleRate);
void  vnr_destroy(void* e);
float* vnr_buffer(void* e, int n);
void  vnr_set(void* e, float strength, int autoOn, float gainDb, float carrierDb, float snrDb, int broadcast);
float vnr_side(void* e, int n, float strength, int autoOn, float snrDb);
}

static uint32_t rng = 12345u;
static float noise() { rng = rng * 1664525u + 1013904223u; return ((float)(rng >> 8) / 16777216.0f - 0.5f); }

/** A weak FM stereo station: a few held notes + a syllabic envelope in the mid, a panned part in the side, hiss in both —
 *  the side's ~10 dB louder (FM's stereo noise penalty). */
static void station(std::vector<float>& L, std::vector<float>& R, int samples, float hissMid, float hissSide) {
    L.resize(samples); R.resize(samples);
    const double sr = 48000.0;
    for (int i = 0; i < samples; i++) {
        const double t = i / sr;
        const double env = 0.5 + 0.5 * std::sin(2 * M_PI * 3.1 * t);
        const double mid = env * (0.10 * std::sin(2 * M_PI * 220 * t) + 0.05 * std::sin(2 * M_PI * 660 * t) + 0.03 * std::sin(2 * M_PI * 1870 * t))
                         + hissMid * noise();
        const double side = 0.03 * env * std::sin(2 * M_PI * 440 * t) + hissSide * noise();
        L[i] = (float)(mid + side); R[i] = (float)(mid - side);
    }
}

struct Case { const char* name; float slider; bool autoOn; bool sdr; float snr0, snr1; };

int main() {
    int fails = 0;
    const int sr = 48000;
    // ── 1. bit-identical to the web ──────────────────────────────────────────────────────────────────────────────────
    const Case cases[] = {
        { "TEF NR75 Adaptive, weak (snr 12)",         75, true,  false, 12, 12 },
        { "TEF NR75 Adaptive, 24 → 8 dB mid-run",     75, true,  false, 24, 8 },
        { "TEF NR100 Adaptive, 30 → 40 (fades out)",  100, true, false, 30, 40 },
        { "TEF NR50 fixed",                           50, false, false, 20, 20 },
        { "SDR NR75 Adaptive (3.1 + 1.6·snr), 6 dB",  75, true,  true,  6, 6 },
        { "SDR NR100 fixed",                          100, false, true, 10, 10 },
    };
    std::vector<float> L0, R0;
    station(L0, R0, 12 * sr, 0.02f, 0.06f);
    for (const Case& c : cases) {
        const float strength = c.slider <= 80 ? c.slider / 80.0f : 1.0f + (c.slider - 80.0f) / 20.0f;
        void* web = vnr_create(sr);
        void* app = vibe_fmg_create(sr);
        std::vector<float> l(L0), r(R0);
        long worstAt = -1; float worstDiff = 0.0f, worstLv = 0.0f;
        int pos = 0, frame = 0;
        const int sizes[] = { 960, 960, 480, 1920, 960 };
        while (pos < (int)l.size()) {
            int n = sizes[frame % 5];
            if (pos + n > (int)l.size()) n = (int)l.size() - pos;
            const float raw = pos < (int)l.size() / 2 ? c.snr0 : c.snr1;
            const float g = c.sdr ? std::min(60.0f, std::max(0.0f, 3.1f + 1.6f * raw)) : raw;
            const float gain = 6.0f + 0.5f * (frame % 7), carrier = NAN;
            // web: the Worker's order — vnr_buffer, vnr_set, copy in, vnr_side, copy out
            float* p = vnr_buffer(web, 2 * n);
            vnr_set(web, strength, c.autoOn ? 1 : 0, gain, carrier, raw, 1);
            std::memcpy(p, L0.data() + pos, sizeof(float) * n); std::memcpy(p + n, R0.data() + pos, sizeof(float) * n);
            const float wl = vnr_side(web, n, strength, c.autoOn ? 1 : 0, g);
            // app: the wrappers' order
            vibe_fmg_set(app, strength, c.autoOn ? 1 : 0, gain, carrier, raw, 1);
            const float al = vibe_fmg_process(app, l.data() + pos, r.data() + pos, n, strength, c.autoOn ? 1 : 0, g);
            if (wl != al) { worstLv = std::max(worstLv, std::fabs(wl - al)); }
            for (int i = 0; i < n; i++) {
                const float d = std::max(std::fabs(p[i] - l[pos + i]), std::fabs(p[n + i] - r[pos + i]));
                if (d > worstDiff) { worstDiff = d; worstAt = pos + i; }
            }
            pos += n; frame++;
        }
        const bool ok = worstDiff == 0.0f && worstLv == 0.0f;
        std::printf("%s  %-42s  max |web − app| = %.3g (at %ld), level diff %.3g\n", ok ? "PASS" : "FAIL", c.name, worstDiff, worstAt, worstLv);
        if (!ok) fails++;
        vnr_destroy(web); vibe_fmg_destroy(app);
    }

    // ── 2. for the record: LINKED at G's level vs G, on the same weak station ───────────────────────────────────────
    {
        const float strength = 75.0f / 80.0f, snr = 12.0f;   // a TEF's figure, NR75 Adaptive → G's level ≈ NR59
        std::vector<float> gl(L0), gr(R0), ll(L0), lr(R0);
        void* g = vibe_fmg_create(sr);
        void* k = vibe_voicenr_create(sr);
        const int n = 960;
        float gLive = 0, kLive = 0;
        for (int pos = 0; pos + n <= (int)gl.size(); pos += n) {
            vibe_fmg_set(g, strength, 1, 6.0f, NAN, snr, 1);
            gLive = vibe_fmg_process(g, gl.data() + pos, gr.data() + pos, n, strength, 1, snr);
            // the apps' old path (VibePowerModule.cnrEngine + clientNrProcess, 633)
            vibe_voicenr_set_strength(k, strength);
            vibe_voicenr_set_broadcast_hint(k, 1);
            vibe_voicenr_set_levels(k, 6.0f, NAN);
            vibe_voicenr_set_auto(k, 1);
            vibe_voicenr_set_channel_snr(k, snr);
            vibe_voicenr_set_fm_sdr(k, 1, (snr - 3.1f) / 1.6f);
            vibe_voicenr_process_linked(k, ll.data() + pos, lr.data() + pos, n);
            kLive = vibe_voicenr_strength_in_use(k);
        }
        // hiss-only power (the input's hiss is known: subtract the clean signal is not possible after NR, so measure
        // in a band the programme does not reach — 3–12 kHz — mid and side separately, last 6 s)
        auto band = [&](const std::vector<float>& a, const std::vector<float>& b, bool side) {
            const int N = 4096, start = 6 * sr; double acc = 0; int cnt = 0;
            std::vector<double> re(N), im(N);
            for (int off = start; off + N <= (int)a.size(); off += N) {
                for (int kk = 0; kk < N / 8; kk++) {   // a coarse DFT on bins 3–12 kHz only (every 8th bin is enough)
                    const int bin = (int)(3000.0 * N / sr) + kk * 8; if (bin * (double)sr / N > 12000) break;
                    double sre = 0, sim = 0;
                    for (int i = 0; i < N; i++) {
                        const double w = 0.5 - 0.5 * std::cos(2 * M_PI * i / N);
                        const double x = side ? 0.5 * (a[off + i] - b[off + i]) : 0.5 * (a[off + i] + b[off + i]);
                        sre += w * x * std::cos(2 * M_PI * bin * i / N); sim -= w * x * std::sin(2 * M_PI * bin * i / N);
                    }
                    acc += sre * sre + sim * sim; cnt++;
                }
            }
            return 10.0 * std::log10(acc / std::max(1, cnt) + 1e-30);
        };
        const double inM = band(L0, R0, false), inS = band(L0, R0, true);
        const double gM = band(gl, gr, false) - inM, gS = band(gl, gr, true) - inS;
        const double kM = band(ll, lr, false) - inM, kS = band(ll, lr, true) - inS;
        std::printf("\nfor the record (weak stereo, NR75 Adaptive, figure 12 dB): level G NR%.0f, LINKED NR%.0f\n", gLive * 80, kLive * 80);
        std::printf("  hiss 3–12 kHz vs input:   G     mid %+5.1f dB  side %+5.1f dB\n", gM, gS);
        std::printf("                            LINKED mid %+5.1f dB  side %+5.1f dB   (the apps before 12-12)\n", kM, kS);
        std::printf("  LINKED − G:                      mid %+5.1f dB  side %+5.1f dB\n", kM - gM, kS - gS);
        vibe_fmg_destroy(g); vibe_voicenr_destroy(k);
    }
    std::printf("\n%s (%d failed)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
