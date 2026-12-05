// ★★★ b102 THE OPUS BITRATE FOLLOWS THE MEASURED CONTENT (vibe_audio_content.h). RX888 Beast, 12-05: a plain SAM
//     listener (Binaural AM / I/Q / Tuning off, client NR 48 %) received 12.3 KB/s of audio where a mono listener gets
//     8.1 — the 96 kb/s stereo rate on a mono programme. A two-channel block whose channels are equal (VFO A/B mixed with
//     STEREO off: every VFO in the centre) was billed as stereo.
//   1. pcmIsDualMono: channels within 1 LSB ⇒ mono; one sample 2 LSB apart ⇒ stereo; ch 1 / empty ⇒ false.
//   2. THE REPRODUCTION (with libopus, VIBE_HAVE_OPUS): a mono programme as the always-stereo wire carries it, encoded as
//      OpusAudioEncoder does (48 kHz, complexity 6, MUSIC) — billed the old way (contentCh = ch = 2 → 96 kb/s) vs the new
//      (measured → 64 kb/s): KB/s of packets. A real stereo programme keeps 96 kb/s.
// ★ SILENT: nothing is played.
#include "vibe_audio_content.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>
#ifdef VIBE_HAVE_OPUS
#include <opus/opus.h>
#endif

static int oks = 0, fails = 0;
static void check(bool ok, const char* what, double v, const char* unit) {
    std::printf("  %-4s %-64s %9.2f %s\n", ok ? "ok" : "FAIL", what, v, unit);
    ok ? ++oks : ++fails;
}

static std::vector<int16_t> programme(int frames, bool stereo, unsigned seed) {
    std::vector<int16_t> x((size_t)frames * 2);
    std::mt19937 rng(seed); std::normal_distribution<float> n(0.0f, 1.0f);
    double ph = 0, ph2 = 0;
    for (int i = 0; i < frames; ++i) {
        ph += 2 * M_PI * (220.0 + 80.0 * std::sin(i * 2e-5)) / 48000.0; ph2 += 2 * M_PI * 1320.0 / 48000.0;
        const float m = 6000.0f * (float)std::sin(ph) + 2500.0f * (float)std::sin(ph2) + 900.0f * n(rng);
        x[2 * i] = (int16_t)m;
        x[2 * i + 1] = stereo ? (int16_t)(0.6f * m + 1200.0f * n(rng)) : (int16_t)m;
    }
    return x;
}

#ifdef VIBE_HAVE_OPUS
static double kbps(const std::vector<int16_t>& x, int frames, int bitrate) {
    int e = 0; OpusEncoder* enc = opus_encoder_create(48000, 2, OPUS_APPLICATION_AUDIO, &e);
    opus_encoder_ctl(enc, OPUS_SET_BITRATE(bitrate)); opus_encoder_ctl(enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_MUSIC));
    opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(6));
    unsigned char out[4000]; size_t bytes = 0; int pk = 0;
    for (int o = 0; o + 960 <= frames; o += 960) { const int n = opus_encode(enc, x.data() + 2 * o, 960, out, sizeof out); if (n > 0) { bytes += (size_t)n + 6; ++pk; } }
    opus_encoder_destroy(enc);
    return bytes / (frames / 48000.0) / 1024.0;
}
#endif

int main() {
    std::printf("pcmIsDualMono\n");
    {
        auto m = programme(4800, false, 1), s = programme(4800, true, 2);
        check(vibe::pcmIsDualMono(m.data(), 4800, 2), "mono programme, L == R: dual mono", 1, "");
        check(!vibe::pcmIsDualMono(s.data(), 4800, 2), "stereo programme: not", 0, "");
        m[2 * 4000 + 1] = (int16_t)(m[2 * 4000 + 1] + 1);
        check(vibe::pcmIsDualMono(m.data(), 4800, 2), "one sample 1 LSB apart (the mixer's float centre): still mono", 1, "");
        m[2 * 4000 + 1] = (int16_t)(m[2 * 4000 + 1] + 1);
        check(!vibe::pcmIsDualMono(m.data(), 4800, 2), "one sample 2 LSB apart: stereo kept", 0, "");
        check(!vibe::pcmIsDualMono(m.data(), 4800, 1) && !vibe::pcmIsDualMono(m.data(), 0, 2), "ch 1 / empty: false", 0, "");
        check(vibe::pcmContentChannels(s.data(), 4800, 2) == 2 && vibe::pcmContentChannels(s.data(), 4800, 1) == 1, "content channels: stereo 2, ch 1 stays 1", 0, "");
    }
#ifdef VIBE_HAVE_OPUS
    std::printf("THE REPRODUCTION (libopus, 48 kHz, complexity 6, MUSIC; 20 s)\n");
    {
        const int F = 48000 * 20;
        const int base = 64000;
        const auto rate = [&](int contentCh) { return contentCh >= 2 ? base * 3 / 2 : base; };   // = opusBitrateFor
        auto m = programme(F, false, 3), s = programme(F, true, 4);
        const double before = kbps(m, F, rate(2)), after = kbps(m, F, rate(vibe::pcmContentChannels(m.data(), F, 2)));
        const double mono1 = kbps(m, F, rate(1));
        const double st = kbps(s, F, rate(vibe::pcmContentChannels(s.data(), F, 2)));
        std::printf("       mono programme on the stereo wire: billed as stereo %.2f KB/s → measured %.2f KB/s (a mono listener: %.2f)\n", before, after, mono1);
        check(before > after * 1.3, "before: a mono programme cost the stereo rate (ratio)", before / after, "x");
        check(std::fabs(after - mono1) < 0.2, "after: the same as a mono listener's", after, "KB/s");
        check(st > after * 1.3, "a REAL stereo programme keeps the stereo rate", st, "KB/s");
    }
#else
    std::printf("(no libopus: the reproduction is skipped)\n");
#endif
    std::printf("test-audio-content: %d passed, %d failed\n", oks, fails);
    return fails ? 1 : 0;
}
