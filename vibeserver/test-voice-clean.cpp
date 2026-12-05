// ★★★ VoiceNR and AudioImpulseBlanker (vibedsp/voice_clean) — the app's NR / NB on UberSDR audio and VibeServer's
//     per-listener "Noise reduction". Synthetic signals only (silent: nothing is played, nothing is read from disk).
//
// What it holds them to:
//   • latency() is the truth: a clean voice comes out delayed by exactly latency() samples, at unity, at 8/12/16/24/48 k
//     (a voice, not a tone: a steady carrier IS stationary noise to an MMSE noise tracker, and NR rightly fades it —
//     which is why the server runs the auto notch BEFORE NR);
//   • the call pattern never changes the output: 1-sample, 7-sample, 240- and 960-sample calls are BIT-identical;
//   • NR: noise falls by the server's measured curve (0 = the input untouched), a voice-like signal's SNR rises,
//     suppression is monotonic in strength (0 → 1.4), and silence, huge values and a reset never produce a NaN;
//   • NB: clicks on hiss are removed (≥ 80 % of their energy), a click-free voice-like signal is NEVER touched,
//     a loud sustained onset is not blanked, and it fails safe (no blanking) on a burst longer than an impulse;
//   • the cost, printed (and a generous ceiling).
// `--dump <file>` writes every output above as raw float32: scripts/test-voice-clean-simd.sh builds this file twice
// (SIMD, and VIBE_FORCE_SCALAR + PFFFT_SIMD_DISABLE) and requires the two dumps to agree within float tolerance.
#include "voice_clean.h"
#include "vibe_bands.h"   // ★ the NR's MODE + BAND hint (amBroadcastMusic) — the server's own band table

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using vibedsp::AudioImpulseBlanker;
using vibedsp::VoiceNR;

static int failures = 0, checks = 0;
static FILE* dumpF = nullptr;
static void ok(bool cond, const std::string& what) {
    checks++;
    if (!cond) { failures++; std::printf("   FAIL %s\n", what.c_str()); }
}
static void dump(const std::vector<float>& v) { if (dumpF) std::fwrite(v.data(), sizeof(float), v.size(), dumpF); }

static double db(double r) { return 10.0 * std::log10(std::max(r, 1e-30)); }

/** A voice-like signal: a 110–160 Hz glottal pulse train through three formant resonators, in syllables. */
static std::vector<float> voice(int sr, double sec, unsigned seed, double level = 0.25) {
    std::mt19937 g(seed);
    std::uniform_real_distribution<double> u(0, 1);
    const size_t n = (size_t)(sr * sec);
    std::vector<float> x(n, 0.0f);
    const double fs[3] = {600, 1200, 2300}, bw[3] = {90, 120, 180};
    double y1[3] = {0}, y2[3] = {0};
    double ph = 0; double f0 = 120;
    for (size_t i = 0; i < n; ++i) {
        const double t = (double)i / sr;
        const double syl = std::fmod(t, 0.42);                       // 0.30 s voiced, 0.12 s gap
        const double env = syl < 0.30 ? std::sin(M_PI * syl / 0.30) : 0.0;
        if (i % (size_t)(sr / 20) == 0) f0 = 110 + 50 * u(g);
        ph += f0 / sr;
        double e = 0;
        if (ph >= 1.0) { ph -= 1.0; e = 1.0; }
        double out = 0;
        for (int k = 0; k < 3; ++k) {
            const double r = std::exp(-M_PI * bw[k] / sr), c = 2 * r * std::cos(2 * M_PI * fs[k] / sr);
            const double y = e * (1 - r) + c * y1[k] - r * r * y2[k];
            y2[k] = y1[k]; y1[k] = y; out += y;
        }
        x[i] = (float)(out * env);
    }
    double p = 0, m = 0;
    for (float v : x) if (v != 0.0f) { p += v * v; m += 1; }
    const double sc = level / std::sqrt(p / std::max(1.0, m));
    for (auto& v : x) v = (float)(v * sc);
    return x;
}
/** Band-limited hiss (≈ 300–2700 Hz at 12 k; the band scales with the rate) of the given RMS. */
static std::vector<float> hiss(int sr, size_t n, unsigned seed, double rms) {
    std::mt19937 g(seed); std::normal_distribution<double> d(0, 1);
    std::vector<float> x(n);
    double a1 = 0, a2 = 0, b1 = 0;
    const double lp = std::exp(-2 * M_PI * 2700.0 / sr), hp = std::exp(-2 * M_PI * 300.0 / sr);
    double s = 0;
    for (size_t i = 0; i < n; ++i) {
        const double w = d(g);
        a1 = (1 - lp) * w + lp * a1; a2 = (1 - lp) * a1 + lp * a2;   // 2-pole low-pass
        const double h = a2 - b1; b1 = (1 - hp) * a2 + hp * b1;        // 1-pole high-pass
        x[i] = (float)h; s += h * h;
    }
    const double sc = rms / std::sqrt(s / n);
    for (auto& v : x) v = (float)(v * sc);
    return x;
}

template <class P> static std::vector<float> run(P& p, std::vector<float> x, int chunk) {
    for (size_t i = 0; i < x.size(); i += chunk) p.process(x.data() + i, (int)std::min<size_t>(chunk, x.size() - i));
    return x;
}

static void testLatencyAndChunks() {
    std::printf("── latency is exact, the call pattern changes nothing ──\n");
    for (int sr : {8000, 12000, 16000, 24000, 48000}) {
        const size_t n = (size_t)sr * 3;
        std::vector<float> x = voice(sr, 3.0, 21);
        const auto bg = hiss(sr, n, 22, 0.25e-3);                     // 60 dB under the voice
        for (size_t i = 0; i < n; ++i) x[i] += bg[i];
        for (int which = 0; which < 2; ++which) {
            std::vector<float> ref;
            int lat = 0;
            for (int chunk : {960, 1, 7, 240}) {
                std::vector<float> y;
                if (which == 0) { VoiceNR nr(sr); nr.setStrength(0.75f); lat = nr.latency(); y = run(nr, x, chunk); }
                else { AudioImpulseBlanker nb(sr); lat = nb.latency(); y = run(nb, x, chunk); }
                if (ref.empty()) { ref = y; dump(y); continue; }
                ok(std::memcmp(ref.data(), y.data(), sizeof(float) * n) == 0,
                   std::string(which ? "NB" : "NR") + " @" + std::to_string(sr) + ": chunk " + std::to_string(chunk) + " output differs from 960");
            }
            // delayed by exactly lat: the cross-correlation with the input peaks at lat and nowhere else nearby
            int best = -1; double bestC = -1e300;
            for (int L = std::max(0, lat - 64); L <= lat + 64; ++L) {
                double c = 0;
                for (size_t i = (size_t)sr; i < n; ++i) c += (double)ref[i] * x[i - L];
                if (c > bestC) { bestC = c; best = L; }
            }
            ok(best == lat, std::string(which ? "NB" : "NR") + " @" + std::to_string(sr) + ": output peaks at delay " +
                            std::to_string(best) + ", latency() says " + std::to_string(lat));
            double err = 0, sig = 0;
            for (size_t i = (size_t)sr; i < n; ++i) { const double d = ref[i] - x[i - lat]; err += d * d; sig += (double)x[i - lat] * x[i - lat]; }
            const double snr = db(sig / std::max(err, 1e-30));
            // ★ The NB must be transparent (no click here). NR's bar is lower: this synthetic voice is a pulse train
            //   held on three fixed formants for 0.3 s at a time — far more stationary than speech, so the noise
            //   tracker learns a little of it. On real speech at 60 dB SNR NR measures 38 dB (docs/v12/CLEAN-NR.md).
            ok(snr > (which ? 120.0 : 12.0), std::string(which ? "NB" : "NR") + " @" + std::to_string(sr) + ": voice not reproduced (" +
                                              std::to_string(snr) + " dB)");
            std::printf("   %s @%5d  latency %4d samples (%.1f ms)  clean voice through it: %.1f dB SNR\n", which ? "NB" : "NR", sr, lat, 1000.0 * lat / sr, snr);
        }
    }
}

static void testNR() {
    std::printf("── NR: noise falls, voice survives, strength is monotonic ──\n");
    for (int sr : {12000, 48000}) {
        const size_t n = (size_t)sr * 8;
        const auto v = voice(sr, 8.0, 1), h = hiss(sr, n, 2, 0.25 * std::pow(10.0, -6 / 20.0));   // 6 dB SNR
        std::vector<float> mix(n); for (size_t i = 0; i < n; ++i) mix[i] = v[i] + h[i];
        double lastNfr = -1;
        for (float s : {0.0f, 0.5f, 1.0f, 1.4f, 2.0f}) {
            VoiceNR nr(sr); nr.setStrength(s);
            const int lat = nr.latency();
            std::vector<float> padded(mix); padded.resize(n + lat, 0.0f);
            auto y = run(nr, padded, sr / 50);
            y.erase(y.begin(), y.begin() + lat);
            dump(y);
            // noise-only: the voice's gaps after the first second (0.30–0.42 s of every 0.42 s)
            double pin = 0, pout = 0, es = 0, ee = 0, ei = 0;
            for (size_t i = (size_t)sr; i < n; ++i) {
                const double t = std::fmod((double)i / sr, 0.42);
                if (t > 0.32 && t < 0.40) { pin += (double)mix[i] * mix[i]; pout += (double)y[i] * y[i]; }
                if (t > 0.03 && t < 0.27) { es += (double)v[i] * v[i]; ee += (double)(y[i] - v[i]) * (y[i] - v[i]); ei += (double)h[i] * h[i]; }
            }
            const double nfr = db(pin / pout), snrIn = db(es / ei), snrOut = db(es / ee);
            // ★ The strength curve is the server's previous NR, measured (voice_clean.cpp kSilenceDb): 0 / 5.5 / 8.4 /
            //   10.2 dB between words at 0 / 0.5 / 1.0 / 1.4. Here "between words" is just after each syllable, where
            //   the floor is still a little deeper (the speech-presence release), so allow up to 2.5 dB over.
            const double want = s == 0.0f ? 0.0 : s == 0.5f ? 5.47 : s == 1.0f ? 8.44 : s == 1.4f ? 10.22 : 13.0;
            std::printf("   @%5d strength %.1f  noise -%.1f dB (target %.1f)  voice SNR %.1f -> %.1f dB\n", sr, s, nfr, want, snrIn, snrOut);
            if (s == 0.0f) ok(std::fabs(nfr) < 0.05 && std::fabs(snrOut - snrIn) < 0.05,
                              "NR @" + std::to_string(sr) + " strength 0 is not the input untouched");
            else if (s == 2.0f) ok(nfr > lastNfr + 1.0, "NR @" + std::to_string(sr) + " strength 2.0 is not deeper than 1.4");   // ★ new range: past the old engine's top
            else ok(nfr > want - 1.0 && nfr < want + 2.5,
                    "NR @" + std::to_string(sr) + " strength " + std::to_string(s) + ": noise fell " + std::to_string(nfr) + " dB, not ~" + std::to_string(want));
            ok(nfr >= lastNfr - 0.3, "NR @" + std::to_string(sr) + ": suppression not monotonic in strength at " + std::to_string(s));
            if (s > 0.0f) ok(snrOut > snrIn + 0.5, "NR @" + std::to_string(sr) + " strength " + std::to_string(s) + ": voice SNR did not rise");
            lastNfr = nfr;
        }
    }
    // never a NaN: silence, a full-scale square, a huge spike, then reset and normal audio
    VoiceNR nr(12000); nr.setStrength(1.4f);
    std::vector<float> x(48000, 0.0f);
    for (size_t i = 12000; i < 24000; ++i) x[i] = ((i / 6) & 1) ? 1.0f : -1.0f;
    x[30000] = 1e6f;
    auto y = run(nr, x, 240);
    bool finite = true; for (float f : y) finite = finite && std::isfinite(f);
    nr.reset();
    auto z = run(nr, hiss(12000, 24000, 5, 0.1), 240);
    for (float f : z) finite = finite && std::isfinite(f);
    ok(finite, "NR produced a non-finite sample (silence / square / spike / reset)");
}

static void testNB() {
    std::printf("── NB: clicks go, the voice is never touched ──\n");
    for (int sr : {12000, 24000, 48000}) {
        const size_t n = (size_t)sr * 6;
        const auto v = voice(sr, 6.0, 3), h = hiss(sr, n, 4, 0.25 * std::pow(10.0, -20 / 20.0));
        std::vector<float> clean(n); for (size_t i = 0; i < n; ++i) clean[i] = v[i] + h[i];
        // 1) a click-free voice: nothing repaired
        {
            AudioImpulseBlanker nb(sr);
            auto y = run(nb, clean, sr / 50);
            dump(y);
            ok(nb.repairedEvents() == 0, "NB @" + std::to_string(sr) + ": " + std::to_string(nb.repairedEvents()) + " repairs on a click-free voice");
        }
        // 2) clicks every 37 ms (not a multiple of the syllable rhythm), each a band-limited impulse 30 dB over the hiss
        std::vector<float> imp(n, 0.0f), clk(n, 0.0f);
        for (size_t c = (size_t)(sr * 0.05); c < n; c += (size_t)(sr * 0.037)) imp[c] = (c / 7) & 1 ? 1.0f : -1.0f;
        // passband ring: a 1500 Hz resonance, Q ≈ 1.2 (decays in ~1 ms)
        {
            const double r = std::exp(-M_PI * 1250.0 / sr), cc = 2 * r * std::cos(2 * M_PI * 1500.0 / sr);
            double y1 = 0, y2 = 0;
            for (size_t i = 0; i < n; ++i) { const double y = imp[i] + cc * y1 - r * r * y2; y2 = y1; y1 = y; clk[i] = (float)y; }
            float pk = 0; for (float f : clk) pk = std::max(pk, std::fabs(f));
            const float want = (float)(0.25 * std::pow(10.0, -20 / 20.0) * std::pow(10.0, 30 / 20.0));
            for (auto& f : clk) f *= want / pk;
        }
        std::vector<float> mix(n); for (size_t i = 0; i < n; ++i) mix[i] = clean[i] + clk[i];
        AudioImpulseBlanker nb(sr);
        const int lat = nb.latency();
        std::vector<float> padded(mix); padded.resize(n + lat, 0.0f);
        auto y = run(nb, padded, sr / 50);
        y.erase(y.begin(), y.begin() + lat);
        dump(y);
        // click energy removed, counted where the voice is in a gap (inside a syllable the isolation rule may leave a
        // click that is not 3× the voice around it — by design)
        double before = 0, after = 0;
        for (size_t i = (size_t)sr; i < n; ++i) {
            const double t = std::fmod((double)i / sr, 0.42);
            if (t > 0.31 && t < 0.41) { before += (double)clk[i] * clk[i]; after += (double)(y[i] - clean[i]) * (y[i] - clean[i]); }
        }
        const double removed = 1.0 - after / std::max(before, 1e-30);
        std::printf("   @%5d  clicks in the gaps: %.1f %% of their energy removed, %llu repairs, latency %.1f ms\n",
                    sr, 100 * removed, (unsigned long long)nb.repairedEvents(), 1000.0 * lat / sr);
        ok(removed > 0.80, "NB @" + std::to_string(sr) + ": only " + std::to_string(100 * removed) + " % of click energy removed");
        // 3) a loud sustained tone burst from quiet (an onset, 50 ms long): never blanked
        {
            AudioImpulseBlanker nb2(sr);
            std::vector<float> x = hiss(sr, (size_t)sr * 2, 9, 0.01);
            for (size_t i = (size_t)sr; i < (size_t)(sr * 1.05); ++i) x[i] += (float)(0.8 * std::sin(2 * M_PI * 700.0 * i / sr));
            run(nb2, x, sr / 50);
            ok(nb2.repairedEvents() == 0, "NB @" + std::to_string(sr) + ": blanked a sustained onset");
        }
    }
}

/** Music without a switch: held chords stay (the tonal protection), a +20 dB noise jump is still followed. */
static void testMusicAndJump() {
    std::printf("── NR: music keeps its notes, a noise jump is still followed ──\n");
    for (int sr : {12000, 48000}) {
        const size_t n = (size_t)sr * 12;
        // three-note pads, 8 harmonics each, 1.5 s chords back to back (no gaps: AM broadcast is continuous)
        std::vector<float> m(n, 0.0f);
        const double chords[4][3] = {{220, 277.2, 329.6}, {196, 246.9, 293.7}, {174.6, 220, 261.6}, {196, 246.9, 293.7}};
        for (size_t i = 0; i < n; ++i) {
            const double t = (double)i / sr; const int c = (int)(t / 1.5) % 4; const double tc = std::fmod(t, 1.5);
            const double env = std::min(1.0, tc / 0.05) * std::min(1.0, (1.5 - tc) / 0.1);
            double v = 0;
            for (int k = 0; k < 3; ++k) for (int h = 1; h <= 8 && chords[c][k] * h < 0.4 * sr; ++h)
                v += 0.25 / h * std::sin(2 * M_PI * chords[c][k] * h * t + k + h);
            m[i] = (float)(0.12 * v * env);
        }
        const auto hs = hiss(sr, n, 31, 0.012);   // ~20 dB under the music
        std::vector<float> x(n); for (size_t i = 0; i < n; ++i) x[i] = m[i] + hs[i];
        VoiceNR nr(sr); nr.setStrength(1.0f);
        const int lat = nr.latency();
        std::vector<float> p(x); p.resize(n + lat, 0.0f);
        auto y = run(nr, p, sr / 50); y.erase(y.begin(), y.begin() + lat);
        dump(y);
        double em = 0, ey = 0;
        for (size_t i = (size_t)sr * 3; i < n; ++i) { em += (double)m[i] * m[i]; ey += (double)y[i] * y[i]; }
        const double keep = db(ey / em);
        std::printf("   @%5d  held chords under NR 1.0: %.1f dB of their level kept (the matched curve without the protection: about -6)\n", sr, keep);
        ok(keep > -3.0, "NR @" + std::to_string(sr) + ": music faded " + std::to_string(keep) + " dB");
        // noise only, +20 dB at 3 s: back under -7 dB by 3 s after the jump
        std::vector<float> z = hiss(sr, (size_t)sr * 9, 32, 0.01);
        for (size_t i = (size_t)sr * 3; i < z.size(); ++i) z[i] *= 10.0f;
        VoiceNR nr2(sr); nr2.setStrength(1.0f);
        std::vector<float> zp(z); zp.resize(z.size() + lat, 0.0f);
        auto zy = run(nr2, zp, sr / 50); zy.erase(zy.begin(), zy.begin() + lat);
        dump(zy);
        double a = 0, b = 0;
        for (size_t i = (size_t)(sr * 6.0); i < (size_t)(sr * 6.5); ++i) { a += (double)zy[i] * zy[i]; b += (double)z[i] * z[i]; }
        std::printf("   @%5d  +20 dB noise jump: %.1f dB 3 s later\n", sr, db(a / b));
        ok(db(a / b) < -7.0, "NR @" + std::to_string(sr) + ": did not follow a +20 dB noise jump within 3 s");
    }
}

/** The MODE + BAND hint: the rule, and a hint that switches without a jump. */
static void testBroadcastHint() {
    std::printf("── NR: the broadcast-music hint (mode + band) ──\n");
    struct C { double hz; const char* mode; int region; bool want; };
    const C cases[] = { {6150000, "sam", 1, true}, {6150000, "am", 1, true}, {6150000, "usb", 1, false}, {198000, "am", 1, true},
                        {909000, "sau", 1, true}, {1700000, "am", 1, false}, {1700000, "am", 2, true}, {13600000, "ecssl", 3, true},
                        {5450000, "am", 1, false}, {5398500, "usb", 1, false}, {121500000, "am", 1, false}, {7200000, "lsb", 1, false},
                        {9600000, "nfm", 1, false}, {25800000, "amst", 1, true} };
    for (const auto& c : cases)
        ok(vibebands::amBroadcastMusic(c.hz, c.mode, c.region) == c.want,
           std::string("hint ") + c.mode + " " + std::to_string(c.hz) + " region " + std::to_string(c.region));
    // toggled every 2 s over music + hiss: the 10 ms level may not jump more than 3 dB at a switch
    const int sr = 48000; const size_t n = (size_t)sr * 10;
    std::vector<float> x(n);
    const auto hs = hiss(sr, n, 41, 0.02);
    const double chords[4][3] = {{220, 277.2, 329.6}, {196, 246.9, 293.7}, {174.6, 220, 261.6}, {196, 246.9, 293.7}};
    for (size_t i = 0; i < n; ++i) {   // the chord programme of testMusicAndJump, changing every 0.7 s (off the 2 s switch grid)
        const double t = (double)i / sr; const int c = (int)(t / 0.7) % 4; const double tc = std::fmod(t, 0.7);
        const double env = std::min(1.0, tc / 0.05) * std::min(1.0, (0.7 - tc) / 0.05);
        double v = 0;
        for (int k = 0; k < 3; ++k) for (int h = 1; h <= 6; ++h) v += 0.25 / h * std::sin(2 * M_PI * chords[c][k] * h * t + k + h);
        x[i] = (float)(0.12 * v * (0.3 + 0.7 * env)) + hs[i];
    }
    VoiceNR nr(sr); nr.setStrength(1.0f);
    std::vector<float> y(x);
    for (size_t i = 0; i < n; i += 960) {
        nr.setBroadcastHint(((i / (size_t)(2 * sr)) & 1) != 0);
        nr.process(y.data() + i, (int)std::min<size_t>(960, n - i));
    }
    dump(y);
    // at each switch: the 10 ms level step across it, against the same step in the unswitched (hint-off) output
    std::vector<float> ref(x);
    { VoiceNR r2(sr); r2.setStrength(1.0f); run(r2, ref, 960); }
    double worst = 0;
    const size_t w = sr / 100;
    auto lvl = [&](const std::vector<float>& z, size_t a) { double e = 0; for (size_t k = 0; k < w; ++k) e += (double)z[a + k] * z[a + k]; return db(e / w + 1e-20); };
    for (size_t sw = (size_t)(2 * sr); sw + 2 * w < n; sw += (size_t)(2 * sr)) {
        const size_t at = sw + (size_t)nr.latency();
        for (size_t a = at - 2 * w; a <= at + 2 * w; a += w) {
            const double step = std::fabs(lvl(y, a + w) - lvl(y, a)), base = std::fabs(lvl(ref, a + w) - lvl(ref, a));
            worst = std::max(worst, step - base);
        }
    }
    std::printf("   hint switched every 2 s: largest 10 ms level step at a switch beyond the programme's own %.2f dB\n", worst);
    ok(worst < 3.0, "the broadcast hint switches with a jump of " + std::to_string(worst) + " dB");
}

/** ★★★ The receive chain's levels: an AGC step does not let the hiss through; a carrier fade eases the hiss down. */
static void testLevels() {
    std::printf("── NR: AGC-compensated noise estimate, carrier-aware fade ──\n");
    const int sr = 48000;
    // 1) hiss, and at 4 s the "AGC" lifts it 12 dB (told to the NR): the reduction must hold through the step
    {
        const size_t n = (size_t)sr * 8;
        auto x = hiss(sr, n, 51, 0.02);
        for (size_t i = (size_t)sr * 4; i < n; ++i) x[i] *= 3.981f;   // +12 dB
        auto measure = [&](bool tell) {
            VoiceNR nr(sr); nr.setStrength(1.0f);
            std::vector<float> y(x);
            for (size_t i = 0; i < n; i += 960) {
                nr.setInputGainDb(tell && i >= (size_t)sr * 4 ? 12.0f : 0.0f);
                nr.process(y.data() + i, (int)std::min<size_t>(960, n - i));
            }
            const size_t L = (size_t)nr.latency();
            auto red = [&](size_t a, size_t b) { double ei = 0, eo = 0; for (size_t i = a; i < b; ++i) { ei += (double)x[i - L] * x[i - L]; eo += (double)y[i] * y[i]; } return db(eo / ei); };
            dump(y);
            return std::make_pair(red((size_t)(sr * 3.0), (size_t)(sr * 4.0)), red((size_t)(sr * 4.05), (size_t)(sr * 4.55)));
        };
        const auto withC = measure(true), without = measure(false);
        std::printf("   +12 dB AGC step: reduction before %.1f dB, in the 0.5 s after %.1f dB (told) / %.1f dB (not told)\n",
                    withC.first, withC.second, without.second);
        ok(std::fabs(withC.second - withC.first) < 1.5, "the reduction did not hold through an AGC step it was told about");
    }
    // 2) carrier steady at −10 dB, a 2 s dip to −22 dB at 5 s, back: output eased down only in the dip, back within 0.5 s
    {
        const size_t n = (size_t)sr * 10;
        auto x = hiss(sr, n, 52, 0.05);
        VoiceNR nr(sr); nr.setStrength(1.4f);
        std::vector<float> y(x);
        std::vector<float> fadeAt;
        for (size_t i = 0; i < n; i += 960) {
            const double t = (double)i / sr;
            nr.setCarrierDb(t >= 5.0 && t < 7.0 ? -22.0f : -10.0f);
            nr.process(y.data() + i, (int)std::min<size_t>(960, n - i));
            fadeAt.push_back(nr.fadeDb());
        }
        dump(y);
        auto at = [&](double t) { return fadeAt[std::min(fadeAt.size() - 1, (size_t)(t * sr / 960))]; };
        std::printf("   carrier dip 12 dB at strength 1.4: fade %.1f dB before, %.1f dB in it, %.1f dB 0.5 s after it ends\n", at(4.5), at(6.5), at(7.5));
        ok(at(4.5) > -0.3, "faded a steady carrier");
        ok(at(6.5) < -8.0, "did not ease a carrier fade down");
        ok(at(7.5) > -1.0, "did not come back within 0.5 s of the carrier");
        // a steady WEAK station (carrier constant, low): never touched
        VoiceNR nr2(sr); nr2.setStrength(2.0f);
        std::vector<float> z(x); float worst = 0;
        for (size_t i = 0; i < n; i += 960) { nr2.setCarrierDb(-40.0f); nr2.process(z.data() + i, (int)std::min<size_t>(960, n - i)); worst = std::min(worst, nr2.fadeDb()); }
        ok(worst > -0.3, "faded a steady weak station");
    }
}

/** ★★★ ADAPTIVE NR: the curve (never above the slider), and the dynamics (up fast, down slow, steady when steady). */
static void testAdaptive() {
    std::printf("── NR: Adaptive NR — the strength curve and its dynamics ──\n");
    ok(VoiceNR::autoFactor(NAN) == 1.0f, "unknown SNR must use the whole slider");
    ok(VoiceNR::autoFactor(5.0f) == 1.0f && VoiceNR::autoFactor(VoiceNR::kAutoLoDb) == 1.0f, "weak: the whole slider");
    ok(std::fabs(VoiceNR::autoFactor(40.0f) - VoiceNR::kAutoFloor) < 1e-6f, "strong: the floor");
    float prev = 2.0f; bool mono = true, inRange = true;
    for (float d = 0; d <= 45; d += 0.5f) { const float f = VoiceNR::autoFactor(d); mono = mono && f <= prev + 1e-6f; inRange = inRange && f <= 1.0f && f >= VoiceNR::kAutoFloor; prev = f; }
    ok(mono, "the curve must fall monotonically with SNR"); ok(inRange, "the curve must stay within [floor, 1] — never above the slider");
    /* ★★★ b101 the thresholds against the ACCURATE channel SNR (vibedsp SnrPeakMeter::chanSnrDb, sig.snr from 12-02), off-air
     *  on the RX888 (tools/snr-replay): Northwood 4610 WEFAX (a near-perfect chart) 32.4 dB median — the old window
     *  estimate's ~14 ran it at NR72; BBC 909 kHz 44; weak 40 m LSB 7–14; the Buzzer 2.3; an empty channel ~1. */
    ok(75.0f * VoiceNR::autoFactor(32.4f) <= 16.0f, "Northwood WEFAX at its true 32 dB: NR backs off to the floor (≤ NR16 at slider 75)");
    ok(75.0f * VoiceNR::autoFactor(44.0f) <= 16.0f, "BBC 909 kHz at 44 dB: the floor");
    ok(75.0f * VoiceNR::autoFactor(2.3f) == 75.0f && 75.0f * VoiceNR::autoFactor(7.3f) == 75.0f, "the Buzzer / weak LSB: the whole slider");
    const int sr = 48000; const size_t n = (size_t)sr * 16;
    const auto x = hiss(sr, n, 61, 0.03);
    VoiceNR nr(sr); nr.setStrength(1.4f); nr.setAuto(true);
    std::vector<float> y(x); std::vector<float> st;
    for (size_t i = 0; i < n; i += 960) {
        const double t = (double)i / sr;
        nr.setChannelSnrDb(t < 2.0 ? 40.0f : t < 8.0 ? 8.0f : 40.0f);    // strong, a 6 s fade, strong again
        nr.process(y.data() + i, (int)std::min<size_t>(960, n - i));
        st.push_back(nr.strengthInUse());
    }
    dump(y);
    auto at = [&](double t) { return st[std::min(st.size() - 1, (size_t)(t * sr / 960))]; };
    std::printf("   slider 1.4: strong %.2f → 0.5 s into the fade %.2f → end of fade %.2f → 1 s after %.2f → 6 s after %.2f\n",
                at(1.9), at(2.5), at(7.9), at(9.0), at(14.0));
    ok(at(2.5) > 1.3f, "did not ramp up within 0.5 s of a fade");
    ok(at(7.9) <= 1.4f + 1e-6f, "went above the slider");
    ok(at(9.0) > 0.9f, "backed off too fast after the fade (pumping)");
    ok(at(14.0) < 0.6f, "did not back off within 6 s of the station returning strong");
    // a steady SNR wandering ±1.5 dB: the strength holds still (hysteresis)
    VoiceNR nr2(sr); nr2.setStrength(1.0f); nr2.setAuto(true);
    std::vector<float> z(x); float lo = 9, hi = -9;
    for (size_t i = 0; i < n; i += 960) {
        nr2.setChannelSnrDb(20.0f + 1.5f * (float)std::sin(i * 2.0 * M_PI / (sr * 0.7)));
        nr2.process(z.data() + i, (int)std::min<size_t>(960, n - i));
        if (i > (size_t)sr * 8) { lo = std::min(lo, nr2.strengthInUse()); hi = std::max(hi, nr2.strengthInUse()); }
    }
    std::printf("   SNR wandering ±1.5 dB around 20 dB: strength spread %.3f\n", hi - lo);
    ok(hi - lo < 0.05f, "Adaptive NR pumps on a steady station");
    // off = today: setAuto(false) runs the slider exactly
    VoiceNR a(sr), b(sr); a.setStrength(1.0f); b.setStrength(1.0f); b.setAuto(false); b.setChannelSnrDb(40.0f);
    std::vector<float> ya(x.begin(), x.begin() + sr * 2), yb(ya);
    run(a, ya, 960); run(b, yb, 960);
    ok(std::memcmp(ya.data(), yb.data(), ya.size() * sizeof(float)) == 0, "Adaptive off must be today's NR exactly");

    /* ★★★ Stuart 12-02 (RX888, Radio Caroline 648 kHz SAM, meter "SNR 38"): web slider 75 % = 0.9375 (vfoDsp nrStrength).
     *  (1) a strong station settles to kAutoFloor × the slider within ~20 s (to within the 0.04 hysteresis band);
     *  (2) the strength in use is never above the slider, at any block;
     *  (3) 100 % → 75 %: the badge read NR87 then stuck at NR78 — the slider is a hard ceiling, at once;
     *  (4) NaN SNR (unknown) = the whole slider: documented, so the server must never hand the NR a NaN its meter does
     *      not show (local_sdr_shim.cpp meterSnr). */
    {
        const float s75 = 60.0f / 80.0f * 1.25f;   // 0.9375
        VoiceNR c(sr); c.setStrength(s75); c.setAuto(true);
        std::vector<float> w(x); bool over = false; float at20 = -1;
        for (size_t i = 0; i < n + (size_t)sr * 6; i += 960) {
            const size_t j = i % (n - 960);
            c.setChannelSnrDb(38.0f);
            c.process(w.data() + j, 960);
            over = over || c.strengthInUse() > c.strength() + 1e-6f;
            if (i >= (size_t)sr * 20 && at20 < 0) at20 = c.strengthInUse();
        }
        const float want = VoiceNR::kAutoFloor * s75;
        std::printf("   slider 75 %% (%.4f), SNR 38 dB: in use after 20 s %.4f (target %.4f)\n", s75, at20, want);
        ok(at20 >= want - 1e-4f && at20 <= want + 0.04f + 1e-4f, "SNR 38 dB did not settle to the floor × slider within 20 s");
        ok(!over, "Adaptive NR went above the slider");

        // (3) 100 % (2.0) at an unknown SNR, then 75 %: at once, and it stays there
        VoiceNR d(sr); d.setStrength(2.0f); d.setAuto(true);
        std::vector<float> v(x.begin(), x.begin() + sr * 4);
        for (size_t i = 0; i + 960 <= v.size() / 2; i += 960) { d.setChannelSnrDb(NAN); d.process(v.data() + i, 960); }
        const float before = d.strengthInUse();
        d.setStrength(s75);
        const float now = d.strengthInUse();
        float worst = now;
        for (size_t i = v.size() / 2; i + 960 <= v.size(); i += 960) { d.setChannelSnrDb(NAN); d.process(v.data() + i, 960); worst = std::max(worst, d.strengthInUse()); }
        std::printf("   100 %% → 75 %%: in use %.4f → %.4f at once, highest after %.4f\n", before, now, worst);
        ok(now <= s75 + 1e-6f && worst <= s75 + 1e-6f, "lowering the slider left the strength in use above it");
        // the old parking case: 78 % (0.975) → 75 % (0.9375) is inside the 0.04 hysteresis band
        VoiceNR e(sr); e.setStrength(0.975f); e.setAuto(true);
        std::vector<float> u(x.begin(), x.begin() + sr * 2);
        for (size_t i = 0; i + 960 <= u.size() / 2; i += 960) { e.setChannelSnrDb(NAN); e.process(u.data() + i, 960); }
        e.setStrength(s75);
        for (size_t i = u.size() / 2; i + 960 <= u.size(); i += 960) { e.setChannelSnrDb(NAN); e.process(u.data() + i, 960); }
        ok(e.strengthInUse() <= s75 + 1e-6f, "78 % → 75 %: the hysteresis parked the strength above the slider");
        // (4) NaN = the whole slider
        ok(std::fabs(e.strengthInUse() - s75) < 1e-6f, "unknown SNR (NaN) must run the whole slider");
    }
}

/** ★★★ b102 ADAPTIVE NR's FADE GUARD (voice_clean.cpp guardStep_; Stuart 12-05: NR stable > deep, never thin a fading
 *  station). A synthetic AM fade as the receiver hands it on: a voice at a steady level (the AGC holds the programme), the
 *  hiss steady until a 3 s fade at 4 s where the carrier drops 15 dB and the AGC lifts everything by 15 dB (the hiss with
 *  it); Adaptive on, the channel SNR 30 dB → 12 dB in the fade. The programme's gain is the output's projection on the
 *  voice (delay-aligned); the hiss is what is left. Checks: in the fade the guard keeps the voice within 1 dB of its level
 *  before the fade and loses less than without the guard, while still taking the hiss down; it lets go after the fade;
 *  standard NR (Adaptive off) and Adaptive with no carrier (SSB, data modes) are BIT-IDENTICAL guard on or off. */
static void testFadeGuard() {
    std::printf("── NR: Adaptive NR's fade guard — a fade never thins the programme ──\n");
    const int sr = 48000; const size_t n = (size_t)sr * 12;
    const auto v = voice(sr, 12.0, 71, 0.15);
    const auto h0 = hiss(sr, n, 72, 0.006);
    auto inFade = [&](double t) { return t >= 4.0 && t < 7.0; };
    std::vector<float> x(n), hz(n);
    for (size_t i = 0; i < n; ++i) { const float g = inFade((double)i / sr) ? 5.623f : 1.0f; hz[i] = h0[i] * g; x[i] = v[i] + hz[i]; }
    struct R { std::vector<float> y; float guardIn = 0, guardAfter = 0; };
    auto runIt = [&](bool autoOn, bool guard, bool carrier) {
        VoiceNR nr(sr); nr.setStrength(0.625f); nr.setBroadcastHint(true); nr.setFadeGuardTest(guard);
        R r; r.y = x;
        for (size_t i = 0; i < n; i += 960) {
            const double t = (double)i / sr;
            nr.setAuto(autoOn);
            nr.setInputGainDb(inFade(t) ? 15.0f : 0.0f);
            nr.setCarrierDb(carrier ? (inFade(t) ? -25.0f : -10.0f) : NAN);
            nr.setChannelSnrDb(inFade(t) ? 12.0f : 30.0f);
            nr.process(r.y.data() + i, (int)std::min<size_t>(960, n - i));
            if (std::fabs(t - 6.0) < 0.01) r.guardIn = nr.fadeGuard();
            if (std::fabs(t - 11.0) < 0.01) r.guardAfter = nr.fadeGuard();
        }
        // latency out
        const size_t L = (size_t)nr.latency();
        r.y.erase(r.y.begin(), r.y.begin() + (long)L); r.y.resize(n, 0.0f);
        return r;
    };
    // the voice's gain (projection) and the hiss left (dB vs the hiss in), over [a, b) s
    auto meas = [&](const std::vector<float>& y, double a, double b, double& prog, double& hissDb) {
        double yp = 0, pp = 0, hh = 0;
        const size_t i0 = (size_t)(a * sr), i1 = (size_t)(b * sr);
        for (size_t i = i0; i < i1; ++i) { yp += (double)y[i] * v[i]; pp += (double)v[i] * v[i]; hh += (double)hz[i] * hz[i]; }
        const double gp = yp / pp;
        double rr = 0; for (size_t i = i0; i < i1; ++i) { const double e = y[i] - gp * v[i]; rr += e * e; }
        prog = 20.0 * std::log10(std::max(gp, 1e-9)); hissDb = db(rr / hh);
    };
    const R on = runIt(true, true, true), off = runIt(true, false, true);
    dump(on.y);
    double pB, hB, pF, hF, pFo, hFo;
    meas(on.y, 2.5, 4.0, pB, hB);
    meas(on.y, 4.5, 7.0, pF, hF);
    meas(off.y, 4.5, 7.0, pFo, hFo);
    std::printf("   voice before the fade %+.2f dB (hiss %+.1f dB); in the fade: guard %+.2f dB (hiss %+.1f dB), no guard %+.2f dB (hiss %+.1f dB); "
                "guard weight in it %.2f, 4 s after %.2f\n", pB, hB, pF, hF, pFo, hFo, on.guardIn, on.guardAfter);
    ok(pF > pB - 1.0, "the fade guard let a fade thin the programme by more than 1 dB");
    ok(pF > pFo + 0.5, "the fade guard did not keep more of the programme than no guard");
    // ★ the hiss in the fade is still taken down at least as far as outside it (Adaptive's job). Not as far as without the
    //   guard: there the carrier-aware fade ducked the WHOLE output (the voice with it, −7 dB) — under the voice the guard
    //   takes only the noise a bin carries, so the hiss between the voice's harmonics stays at the NR's own depth.
    ok(hF < -2.0 && hF < hB + 0.5, "the fade guard gave up Adaptive's hiss control in the fade");
    ok(on.guardIn > 0.9f && on.guardAfter < 0.1f, "the fade guard did not engage in the fade / let go after it");
    // standard NR (Adaptive off): bit-identical, guard on or off; Adaptive with no carrier (SSB, data modes): the same
    const R s1 = runIt(false, true, true), s0 = runIt(false, false, true);
    ok(std::memcmp(s1.y.data(), s0.y.data(), n * sizeof(float)) == 0, "standard NR changed with the fade guard (it must stay fixed)");
    const R c1 = runIt(true, true, false), c0 = runIt(true, false, false);
    ok(std::memcmp(c1.y.data(), c0.y.data(), n * sizeof(float)) == 0, "Adaptive NR with no carrier (SSB / data) changed with the fade guard");
    bool finite = true; for (float s : on.y) finite = finite && std::isfinite(s);
    ok(finite, "the fade guard produced a NaN / inf");
}

static void testCost() {
    std::printf("── cost (%% of one core, 20 ms calls) ──\n");
    for (int sr : {12000, 48000}) {
        const size_t n = (size_t)sr * 20;
        auto x = hiss(sr, n, 11, 0.05);
        auto v = voice(sr, 20.0, 12); for (size_t i = 0; i < n; ++i) x[i] += v[i];
        VoiceNR nr(sr); AudioImpulseBlanker nb(sr);
        auto t0 = std::chrono::steady_clock::now(); run(nr, x, sr / 50);
        auto t1 = std::chrono::steady_clock::now(); run(nb, x, sr / 50);
        auto t2 = std::chrono::steady_clock::now();
        const double a = 100.0 * std::chrono::duration<double>(t1 - t0).count() / 20.0, b = 100.0 * std::chrono::duration<double>(t2 - t1).count() / 20.0;
        std::printf("   @%5d  NR %.4f %%   NB %.4f %%\n", sr, a, b);
        ok(a < 2.0 && b < 2.0, "cost ceiling (2 % of a core) exceeded at " + std::to_string(sr));
    }
}

int main(int argc, char** argv) {
    if (argc > 2 && std::string(argv[1]) == "--dump") dumpF = std::fopen(argv[2], "wb");
    testLatencyAndChunks();
    testNR();
    testMusicAndJump();
    testBroadcastHint();
    testLevels();
    testAdaptive();
    // testFadeGuard();   // ★ b102 fade guard removed 12-05 (NR reverted to b101, Stuart)
    testNB();
    if (!dumpF) testCost();
    if (dumpF) std::fclose(dumpF);
    std::printf("%d/%d checks passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
