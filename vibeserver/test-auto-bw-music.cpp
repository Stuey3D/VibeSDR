// ★★ b102 SSB AUTO BANDWIDTH ON MUSIC — vibedsp AutoPassband (autobw.cpp musicCheck_ / musicEdges_), through the REAL
//    RxPipeline, USB, auto on. Stuart 12-05, a music pirate in USB on 6110 kHz, heavily fading: "Auto BW is opening and
//    closing lots but its cutting the bass like it does for SSB Voice which on Voice is desired but on Music not so
//    much" — "the bass is the constant and its getting cut".
//
//   MUSIC: a programme built like one — a steady bass line (55–110 Hz notes with their harmonics, legato, level
//   constant), chords (three notes in 250–700 Hz, a new chord every 2 s, swelling slowly), and a melody (600–2000 Hz
//   notes with harmonics to the transmitter's top, legato, its loudness wandering) — through a FADING path: a second
//   ray 0.6 ms late whose phase turns once every 7 s (notches 1.7 kHz apart sweeping the band, so the bass and the core
//   fade at different times) and a slow ±4 dB flat fade. White noise at 15 dB S/N. The rules, after 25 s:
//     • it is judged music (Status::music) ≥ 90 % of the time;
//     • the bass is kept from the FIRST decision (3 s, not once judged music): the bottom edge at 0 Hz ≥ 99 % of the
//       time, and the 60–250 Hz level within 1 dB of the fixed passband's;
//     • the edges hold: ≤ 2 changes a minute, bottom and top together;
//     • the top never above the transmitter's top + 300 Hz (no widening into noise).
//   THE BOTTOM (b102 v2, Stuart 12-05: "keep the bass unless something is right up against it like youd get in a
//   congested SSB band"): the music's bass kept from the first decision (3 s), not only once judged music; a carrier
//   under a voice (the bottom ≥ 50 Hz over it), and a neighbour 20 dB up whose top audio lands in 0–300 Hz under a
//   voice (cut ≥ 70 % of the time: it is judged by its own speech, so between its words it can slip; the rule is set
//   tight so a real voice's own bass is never taken for one — crowded 80 m, autobw.cpp lowEdge_).
//   SPEECH: test-auto-bw's pseudo-voice (syllables, pauses) at S/N 0, 6 and 25 dB, a WIDE transmitter (100–3500 Hz:
//   speech with real low end), and a voice with a steady 150 Hz carrier under it (strong, uncorrelated, in the bass) —
//   never judged music, in any 10 ms of any of them. Then nothing else changes: every decision is the voice rule's
//   (the voice recordings replay bit for bit — see the b102 commit).
//
//   Built with -DAPB_OLD against the code before b102 (no Status::music), it prints the old figures and checks nothing.
//
// ★ SILENT: every signal is generated and measured in memory, never played.
#include "vibedsp/vibedsp.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

using namespace vibedsp;
using M = RxPipeline::Mode;
static const double FS = 48000.0;
static const double FC = 6000.0;     // the station's suppressed carrier, Hz from the IQ centre

static int pass = 0, fail = 0;
static void ok(bool c, const char* what) { (c ? pass : fail)++; std::printf("   %s %s\n", c ? "ok  " : "FAIL", what); }

// ── a music programme, one-sided (already single sideband), 0 Hz = the suppressed carrier ──
struct Voice { double f = 0, fT = 0, a = 0, aT = 0; double ph[12] = {}; };
static void sing(Voice& v, std::complex<double>& acc, int harm, double tilt, double txHi) {
    v.f += (v.fT - v.f) * (1.0 / (0.02 * FS)); v.a += (v.aT - v.a) * (1.0 / (0.03 * FS));   // legato: 20 ms glide, 30 ms level
    for (int h = 1; h <= harm; ++h) {
        const double f = v.f * h;
        v.ph[h - 1] += 2 * M_PI * f / FS;
        if (f > txHi) continue;
        acc += v.a * std::pow(tilt, h - 1) * std::polar(1.0, v.ph[h - 1]);
    }
}
static std::vector<std::complex<double>> music(double secs, unsigned seed, double txHi) {
    std::mt19937 rng(seed); std::uniform_real_distribution<double> U(0, 1);
    const size_t n = (size_t)(secs * FS);
    std::vector<std::complex<double>> z(n);
    const double bassNotes[] = { 55, 61.7, 65.4, 73.4, 82.4, 98, 110 };
    Voice bass, chord[3], mel;
    double nextBass = 0, nextChord = 0, nextMel = 0;
    for (size_t i = 0; i < n; ++i) {
        const double t = i / FS;
        if (t >= nextBass) { bass.fT = bassNotes[rng() % 7]; bass.aT = 1.0; nextBass = t + 0.5; }
        if (t >= nextChord) {
            const double root = 250 + 150 * U(rng);
            chord[0].fT = root; chord[1].fT = root * 1.26; chord[2].fT = root * 1.5;
            nextChord = t + 2.0;
        }
        const double swell = 0.25 + 0.15 * std::sin(2 * M_PI * 0.3 * t);
        for (auto& c : chord) c.aT = swell;
        if (t >= nextMel) {
            mel.fT = 600 * std::pow(2.0, 1.75 * U(rng));
            mel.aT = 0.3 + 0.2 * std::sin(2 * M_PI * 0.11 * t) + 0.1 * U(rng);
            nextMel = t + 0.25 + 0.25 * U(rng);
        }
        if (i == 0) { bass.f = bass.fT; for (auto& c : chord) c.f = c.fT; mel.f = mel.fT; }
        std::complex<double> acc(0, 0);
        sing(bass, acc, 4, 0.5, txHi);
        for (auto& c : chord) sing(c, acc, 5, 0.5, txHi);
        sing(mel, acc, 8, 0.7, txHi);
        z[i] = acc;
    }
    double p = 0; for (auto& v : z) p += std::norm(v); p /= n;
    for (auto& v : z) v /= std::sqrt(p);
    return z;
}

// ── the same pseudo-voice as test-auto-bw (syllables, pauses, wandering pitch under moving formants) ──
static std::vector<std::complex<double>> voice(double secs, unsigned seed, double txLo, double txHi) {
    std::mt19937 rng(seed); std::uniform_real_distribution<double> U(0, 1);
    const size_t n = (size_t)(secs * FS);
    std::vector<std::complex<double>> z(n);
    const int H = 40;
    std::vector<double> ph(H, 0.0);
    double f0 = 120, f0T = 120, F1 = 600, F1T = 600, F2 = 1500, F2T = 1500, g = 0, gT = 1;
    double nextSyl = 0, nextPitch = 0;
    for (size_t i = 0; i < n; ++i) {
        const double t = i / FS;
        if (t >= nextSyl) {
            const bool pause = U(rng) < 0.28;
            gT = pause ? 0.0 : 0.4 + 0.6 * U(rng);
            F1T = 300 + 600 * U(rng); F2T = 900 + 1700 * U(rng);
            nextSyl = t + (pause ? 0.15 + 0.35 * U(rng) : 0.12 + 0.18 * U(rng));
        }
        if (t >= nextPitch) { f0T = 95 + 95 * U(rng); nextPitch = t + 0.08 + 0.2 * U(rng); }
        const double a = 1.0 / (0.03 * FS);
        g += (gT - g) * a; f0 += (f0T - f0) * a; F1 += (F1T - F1) * a; F2 += (F2T - F2) * a;
        std::complex<double> acc(0, 0);
        for (int h = 1; h <= H; ++h) {
            const double f = f0 * h;
            ph[h - 1] += 2 * M_PI * f / FS;
            if (f > 4200) continue;
            const double r1 = 1.0 / (1.0 + std::pow((f - F1) / 180.0, 2)), r2 = 0.6 / (1.0 + std::pow((f - F2) / 250.0, 2));
            double amp = (0.25 + r1 + r2) / std::sqrt((double)h);
            const double sk = std::min(1.0, std::max(0.0, (f - txLo + 50) / 100.0)) * std::min(1.0, std::max(0.0, (txHi + 50 - f) / 100.0));
            amp *= sk;
            if (amp <= 0) continue;
            acc += amp * std::polar(1.0, ph[h - 1]);
        }
        z[i] = g * acc;
    }
    double p = 0; for (auto& v : z) p += std::norm(v); p /= n;
    for (auto& v : z) v /= std::sqrt(p);
    return z;
}

/** The HF path: a second ray 0.6 ms late at 0.8 of the first, its phase turning once every 7 s (frequency-selective:
 *  notches 1.7 kHz apart sweeping through), times a slow ±4 dB flat fade. Then up to the carrier at FC. */
static std::vector<std::complex<double>> fadeAndShift(const std::vector<std::complex<double>>& z) {
    const int d = (int)(0.0006 * FS);
    std::vector<std::complex<double>> o(z.size());
    for (size_t i = 0; i < z.size(); ++i) {
        const double t = i / FS;
        std::complex<double> v = z[i];
        if (i >= (size_t)d) v += 0.8 * z[i - d] * std::polar(1.0, 2 * M_PI * t / 7.0);
        v *= std::pow(10.0, 4.0 * std::sin(2 * M_PI * 0.07 * t) / 20.0);
        o[i] = v * std::polar(1.0, 2 * M_PI * FC * t);
    }
    return o;
}
static std::vector<std::complex<double>> up(const std::vector<std::complex<double>>& z) {
    std::vector<std::complex<double>> o(z.size());
    for (size_t i = 0; i < z.size(); ++i) o[i] = z[i] * std::polar(1.0, 2 * M_PI * FC * i / FS);
    return o;
}
static std::vector<std::complex<float>> addNoise(const std::vector<std::complex<double>>& z, double snrDb, double refBwHz, unsigned seed) {
    double ps = 0; for (auto& v : z) ps += std::norm(v); ps /= z.size();
    std::mt19937 rng(seed); std::normal_distribution<double> G(0, 1);
    const double s = std::sqrt(ps * std::pow(10.0, -snrDb / 10.0) * FS / refBwHz / 2);
    std::vector<std::complex<float>> o(z.size());
    for (size_t i = 0; i < z.size(); ++i) o[i] = std::complex<float>((float)(z[i].real() + G(rng) * s), (float)(z[i].imag() + G(rng) * s));
    return o;
}

struct Trace { std::vector<float> y; std::vector<AutoPassband::Status> st; };
static Trace run(const std::vector<std::complex<float>>& iq, double bw, bool autoOn, double openHz = 0.0) {
    Trace r;
    RxPipeline::Callbacks cb; cb.ctx = &r;
    cb.audio = [](void* c, const float* pcm, int frames, int ch, int) {
        auto* rr = (Trace*)c; for (int i = 0; i < frames; ++i) rr->y.push_back(ch == 2 ? 0.5f * (pcm[2 * i] + pcm[2 * i + 1]) : pcm[i]); };
    RxPipeline p; p.setMeasureThread(false);
    p.start(FS, 1024, 20.0, 48000, cb);
    p.setAmAutoBandwidth(autoOn);
    if (openHz > 0) p.setAutoPassbandOpen(openHz);
    p.setTune(FC, M::SSB_USB, bw);
    const int blk = 480;   // 10 ms
    for (size_t i = 0; i + blk <= iq.size(); i += blk) { p.feed(reinterpret_cast<const cf32*>(iq.data() + i), blk); r.st.push_back(p.autoPassbandStatus()); }
    p.stop();
    return r;
}

/** Level of fLo–fHi Hz in y from `from` (s), dB (Hann-windowed 0.5 s blocks, summed). */
static double bandDb(const std::vector<float>& y, double from, double fLo, double fHi) {
    const int N = 24000; double acc = 1e-30;
    std::vector<double> w(N); for (int i = 0; i < N; ++i) w[i] = 0.5 - 0.5 * std::cos(2 * M_PI * i / N);
    const int k0 = (int)(fLo * N / FS), k1 = (int)(fHi * N / FS);
    for (size_t s = (size_t)(from * FS); s + N <= y.size(); s += N)
        for (int k = k0; k <= k1; ++k) {   // Goertzel, the bins wanted only
            const double cw = 2 * std::cos(2 * M_PI * k / N);
            double s1 = 0, s2 = 0;
            for (int i = 0; i < N; ++i) { const double s0 = w[i] * y[s + i] + cw * s1 - s2; s2 = s1; s1 = s0; }
            acc += s1 * s1 + s2 * s2 - cw * s1 * s2;
        }
    return 10 * std::log10(acc);
}

int main() {
    const double secs = 90.0, warm = 25.0;
    std::printf("── MUSIC in USB through a fading path, S/N 15 dB: AUTO vs the fixed passband (after %.0f s) ──\n", warm);
    struct Case { const char* name; double bw, open, txHi; };
    const Case cases[] = {
        { "RX 4.0 k, TX top 3.6 k",                         4000, 0,    3600 },
        { "RX 2.8 k opened to 4.5 k (a broadcast band), TX 3.6 k", 2800, 4500, 3600 },
    };
    int ci = 0;
    for (const auto& c : cases) {
        const auto iq = addNoise(fadeAndShift(music(secs, 31 + ci, c.txHi)), 15.0, 2400.0, 51 + ci);
        const Trace a = run(iq, c.bw, true, c.open), f = run(iq, c.bw, false, c.open);
        const size_t s0 = (size_t)(warm * 100);
        int lo0 = 0, changes = 0, musicN = 0; float hiMax = 0;
        for (size_t i = 300; i < a.st.size(); ++i) lo0 += a.st[i].loHz <= 1.0f;   // the bass: from the first decision (3 s)
        for (size_t i = s0; i < a.st.size(); ++i) {
            const auto& s = a.st[i];
            hiMax = std::max(hiMax, s.hiHz);
            if (i > s0 && (s.loHz != a.st[i - 1].loHz || s.hiHz != a.st[i - 1].hiHz)) {
                ++changes;
                if (std::getenv("APB_TEST_VERBOSE")) std::printf("      %.2f s: %.0f–%.0f Hz\n", i / 100.0, s.loHz, s.hiHz);
            }
#ifndef APB_OLD
            musicN += s.music;
#endif
        }
        const double n = (double)(a.st.size() - s0), mins = n / 100.0 / 60.0, nAll = (double)(a.st.size() - 300);
        const double bassA = bandDb(a.y, warm, 60, 250), bassF = bandDb(f.y, warm, 60, 250);
        std::printf("   %-56s music %5.1f %%  bottom at 0 Hz %5.1f %% (from 3 s)  edge changes %4.1f/min  top ≤ %4.0f Hz  bass %+5.1f dB vs fixed\n",
                    c.name, 100 * musicN / n, 100 * lo0 / nAll, changes / mins, hiMax, bassA - bassF);
#ifndef APB_OLD
        ok(musicN >= 0.90 * n, "judged music ≥ 90 % of the time");
        ok(lo0 >= 0.99 * nAll, "the bass is kept from the first decision: bottom edge at 0 Hz ≥ 99 % of the time from 3 s");
        ok(bassA - bassF > -1.0, "…and 60–250 Hz within 1 dB of the fixed passband");
        ok(changes / mins <= 2.0, "the edges hold: ≤ 2 changes a minute");
        ok(hiMax <= c.txHi + 300.0, "the top never past the programme's own top + 300 Hz (no widening into noise)");
#endif
        ++ci;
    }

    std::printf("── SPEECH: never judged music (every 10 ms) ──\n");
    struct V { const char* name; double txLo, txHi, bw, snr, carrierHz, carrierDb; };
    const V voices[] = {
        { "USB, TX 300-2700, S/N 0 dB",                 300, 2700, 2700,  0, 0, 0 },
        { "USB, TX 300-2700, S/N 6 dB",                 300, 2700, 2700,  6, 0, 0 },
        { "USB, TX 300-2700, S/N 25 dB",                300, 2700, 2700, 25, 0, 0 },
        { "USB, WIDE TX 100-3500, RX 4.0 k, S/N 15 dB", 100, 3500, 4000, 15, 0, 0 },
        { "USB, TX 300-2700 + a steady 150 Hz carrier (−6 dB), S/N 10", 300, 2700, 2700, 10, 150, -6 },
    };
    int vi = 0;
    for (const auto& v : voices) {
        auto z = up(voice(40.0, 11 + vi, v.txLo, v.txHi));
        if (v.carrierHz > 0) for (size_t i = 0; i < z.size(); ++i) z[i] += std::polar(std::pow(10.0, v.carrierDb / 20.0), 2 * M_PI * (FC + v.carrierHz) * i / FS);
        const Trace a = run(addNoise(z, v.snr, 2400.0, 77 + vi), v.bw, true);
        int musicN = 0;
#ifndef APB_OLD
        for (const auto& s : a.st) musicN += s.music;
#endif
        std::printf("   %-62s music in %d of %zu blocks, passband %4.0f–%4.0f Hz\n", v.name, musicN, a.st.size(), a.st.back().loHz, a.st.back().hiHz);
#ifndef APB_OLD
        ok(musicN == 0, "speech is never judged music");
        if (v.carrierHz > 0) ok(a.st.back().loHz >= v.carrierHz + 50, "…and the carrier under it is cut (the bottom over it)");
#endif
        ++vi;
    }

    std::printf("── THE BOTTOM IS RAISED ONLY FOR SOMETHING IN THE WAY (Stuart 12-05: \"keep the bass unless something is right up against it\") ──\n");
    {   // a neighbour 2.45 kHz down (USB), 20 dB up — right up against it: its 2.45–2.75 kHz audio lands at 0–300 Hz under this voice
        auto z = up(voice(40.0, 21, 300, 2700));
        auto z2 = voice(40.0, 901, 300, 2750);
        for (size_t i = 0; i < z.size(); ++i) z[i] += 10.0 * z2[i] * std::polar(1.0, 2 * M_PI * (FC - 2450.0) * i / FS);
        const Trace a = run(addNoise(z, 20.0, 2400.0, 62), 2700, true);
        int over = 0; for (size_t i = 1500; i < a.st.size(); ++i) over += a.st[i].loHz >= 200.0f;
        const double n = (double)(a.st.size() - 1500);
        std::printf("   USB voice + a neighbour's top crowding 0–200 Hz: bottom ≥ 200 Hz %5.1f %% of the time after 15 s (last %.0f Hz)\n", 100 * over / n, a.st.back().loHz);
#ifndef APB_OLD
        ok(over >= 0.7 * n, "a neighbour crowding the bottom: cut ≥ 70 % of the time (judged by its own speech, so between its words it slips; the old rule: 47 %)");
#endif
    }
    std::printf("\n%d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
