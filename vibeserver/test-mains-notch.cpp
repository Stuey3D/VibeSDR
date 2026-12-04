// ★★ b101 ELECTRIC NOTCH (vibedsp/mains_notch.h) — mains hum and buzz, 50 / 60 Hz and only the harmonics measured present.
//
//   1. Stuart's 7.335 MHz SAM recording (~/VibeSDR-test-audio/electric-notch-2026-12, 48 kHz stereo, 70 s): a 50.00 Hz line
//      from the transmitter's hum, fading with the station, NO harmonics. The line falls; everything outside ±2 Hz of it
//      stays within ±0.1 dB; 100 / 150 / 200 Hz (at the background on this file) within ±0.01 dB and never switched in.
//      NOT RUN without the file. VIBE_EN_OUT=<dir> also writes Electric-notch_7335_{before,after}.wav and the spectra
//      (Electric-notch_7335_spectrum.csv) there.
//   2. synthetic 50 and 60 Hz hum with harmonics, drifting ±0.2 Hz, under speech and music: hum removed, programme
//      correlation ≥ 0.99;
//   3. the wrong grid does no harm; no hum = bit-identical (mono, stereo, both grids);
//   4. harmonics that come and go: each switched in and out on its own, nothing that is not there;
//   5. stacking: SSB voice with a heterodyne + hum through ELECTRIC NOTCH then the LMS AUTO NOTCH (both gone, no fight);
//      SAM through the real RxPipeline with the whistle notch AND ELECTRIC NOTCH on (whistle and hum both gone);
//   6. per-listener isolation on a shared dial: one listener's ELECTRIC NOTCH never reaches another's audio;
//   7. cost;
//   8. the starting grid from the server's place (vibe_mains_grid.h).
// ★ SILENT: everything is generated and measured in memory (the recording is read, never played).
#include "vibedsp/vibedsp.h"
#include "vibedsp/mains_notch.h"
#include "decoders/auto_notch.h"
#include "vibe_mains_grid.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace vibedsp;
using M = RxPipeline::Mode;
using C = std::complex<double>;
static int pass = 0, fail = 0;
static void ok(bool c, const char* what) { (c ? pass : fail)++; std::printf("   %s %s\n", c ? "ok  " : "FAIL", what); }
static const double AFS = 48000.0;
static double dB(double r) { return 10 * std::log10(std::max(r, 1e-30)); }
static bool same(const std::vector<float>& a, const std::vector<float>& b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0);
}

// ── long averaged power spectrum (Hann, 75 % overlap) ───────────────────────────────────────────────────────────────
static std::vector<double> spectrum(const std::vector<float>& x, double fromS, int N = 1 << 18) {
    RealFFT f(N); std::vector<float> in(N); std::vector<cf32> X(N / 2 + 1);
    std::vector<double> P(N / 2 + 1, 0.0);
    for (size_t s = (size_t)(fromS * AFS); s + N <= x.size(); s += N / 4) {
        for (int i = 0; i < N; ++i) in[i] = x[s + i] * (float)(0.5 - 0.5 * std::cos(2 * M_PI * i / N));
        f.forward(in.data(), X.data());
        for (int k = 0; k <= N / 2; ++k) P[k] += std::norm(X[k]);
    }
    return P;
}
/** A line's prominence: its peak (±2 bins) over the median of 2–20 Hz either side. */
static double prominence(const std::vector<double>& P, double hz, int N = 1 << 18) {
    const double bin = AFS / N; const int c = (int)std::lround(hz / bin);
    double pk = 0; for (int k = c - 2; k <= c + 2; ++k) pk = std::max(pk, P[k]);
    std::vector<double> nb;
    for (int k = c - (int)(20 / bin); k <= c + (int)(20 / bin); ++k) if (std::fabs(k - c) * bin >= 2.0) nb.push_back(P[k]);
    std::nth_element(nb.begin(), nb.begin() + nb.size() / 2, nb.end());
    return dB(pk / nb[nb.size() / 2]);
}

// ── programme: speech-like and music-like ───────────────────────────────────────────────────────────────────────────
/** Voiced speech: a glottal pulse train (pitch 95–230 Hz, gliding) through three formant resonators, syllables of
 *  0.12–0.35 s with gaps, a little breath noise. */
static std::vector<float> speech(double secs, unsigned seed) {
    std::mt19937 rng(seed); std::uniform_real_distribution<double> U(0, 1); std::normal_distribution<double> N(0, 1);
    const size_t n = (size_t)(secs * AFS);
    std::vector<float> y(n);
    double ph = 0, f0 = 130, f0t = 130, env = 0, envT = 0, nextSyl = 0;
    double fr[3] = { 600, 1200, 2500 };
    double s1[3] = { 0 }, s2[3] = { 0 };
    for (size_t i = 0; i < n; ++i) {
        const double t = i / AFS;
        if (t >= nextSyl) {
            const bool gap = U(rng) < 0.25;
            envT = gap ? 0.0 : 0.6 + 0.4 * U(rng);
            f0t = 95 + 135 * U(rng);
            fr[0] = 300 + 600 * U(rng); fr[1] = 900 + 1400 * U(rng); fr[2] = 2200 + 900 * U(rng);
            nextSyl = t + (gap ? 0.08 + 0.2 * U(rng) : 0.12 + 0.23 * U(rng));
        }
        f0 += (f0t - f0) * (1.0 / (0.05 * AFS));
        env += (envT - env) * (1.0 / (0.015 * AFS));
        ph += f0 / AFS;
        double src = 0;
        if (ph >= 1.0) { ph -= 1.0; src = 1.0; }
        src += 0.02 * N(rng);
        double out = 0;
        for (int k = 0; k < 3; ++k) {   // two-pole resonator at fr[k], bandwidth ~ 80–150 Hz
            const double r = std::exp(-M_PI * (80.0 + 30 * k) / AFS), c = 2 * r * std::cos(2 * M_PI * fr[k] / AFS);
            const double v = src + c * s1[k] - r * r * s2[k];
            s2[k] = s1[k]; s1[k] = v; out += v / (k + 1);
        }
        y[i] = (float)(env * out);
    }
    float pk = 0; for (float v : y) pk = std::max(pk, std::fabs(v));
    for (auto& v : y) v *= 0.5f / pk;
    return y;
}
/** Music: chords of harmonic notes (bass included — 55 Hz upwards) changing every 0.25–1.2 s. */
static std::vector<float> music(double secs, unsigned seed) {
    std::mt19937 rng(seed); std::uniform_real_distribution<double> U(0, 1);
    const size_t n = (size_t)(secs * AFS);
    std::vector<float> m(n);
    struct Note { double f, ph, env, envT; };
    std::vector<Note> notes(4);
    double next = 0;
    for (size_t i = 0; i < n; ++i) {
        const double t = i / AFS;
        if (t >= next) {
            const double root = 55.0 * std::pow(2.0, std::floor(U(rng) * 30) / 12.0);
            const double iv[4] = { 1.0, 1.2599, 1.4983, 2.0 };
            for (int k = 0; k < 4; ++k) { notes[k].f = root * iv[k]; notes[k].envT = 0.4 + 0.6 * U(rng); }
            next = t + 0.25 + 0.95 * U(rng);
        }
        double v = 0;
        for (auto& nt : notes) {
            nt.env += (nt.envT - nt.env) * (1.0 / (0.02 * AFS));
            nt.envT *= 1.0 - 1.0 / (1.5 * AFS);
            nt.ph += 2 * M_PI * nt.f / AFS;
            for (int h = 1; h <= 8; ++h) { if (nt.f * h > 6000) break; v += nt.env * std::sin(h * nt.ph) / std::pow(h, 1.1); }
        }
        m[i] = (float)v;
    }
    float pk = 0; for (float v : m) pk = std::max(pk, std::fabs(v));
    for (auto& v : m) v *= 0.5f / pk;
    return m;
}
struct HumLine { int k; double amp; double from = 0, to = 1e9; };
/** Hum: harmonics k of a grid whose frequency drifts grid − dev → grid + dev, linearly over T s (then back), phase-continuous,
 *  each harmonic with its own phase — a grid's real drift (0.4 Hz in a minute is a lively grid).
 *  Lines switch in / out (from / to) over 0.5 s. */
static std::vector<float> hum(double secs, double grid, double dev, double T, const std::vector<HumLine>& lines) {
    const size_t n = (size_t)(secs * AFS);
    std::vector<float> y(n);
    double ph = 0;
    for (size_t i = 0; i < n; ++i) {
        const double t = i / AFS;
        const double u = std::fmod(t / T, 2.0);
        ph += 2 * M_PI * (grid + dev * (u < 1.0 ? 2.0 * u - 1.0 : 3.0 - 2.0 * u)) / AFS;
        double v = 0;
        for (const auto& L : lines) {
            double g = std::min(1.0, std::max(0.0, (t - L.from) / 0.5)) * std::min(1.0, std::max(0.0, (L.to - t) / 0.5));
            if (g > 0) v += g * L.amp * std::sin(L.k * ph + 0.7 * L.k);
        }
        y[i] = (float)v;
    }
    return y;
}
static double corr(const std::vector<float>& a, const std::vector<float>& b, size_t from) {
    double ab = 0, aa = 0, bb = 0;
    for (size_t i = from; i < std::min(a.size(), b.size()); ++i) { ab += (double)a[i] * b[i]; aa += (double)a[i] * a[i]; bb += (double)b[i] * b[i]; }
    return ab / std::sqrt(aa * bb + 1e-300);
}
static double energy(const std::vector<float>& a, const std::vector<float>& b, size_t from) {   // Σ (a − b)²
    double e = 0; for (size_t i = from; i < std::min(a.size(), b.size()); ++i) { const double d = (double)a[i] - b[i]; e += d * d; }
    return e;
}
/** Run a MainsNotch over x (and xr) in 480-sample blocks; onAt(t) is called once a second with the notch. */
template <class F>
static void runMn(MainsNotch& mn, std::vector<float>& x, std::vector<float>* xr, F onSec) {
    int lastSec = -1;
    for (size_t i = 0; i < x.size(); i += 480) {
        const int k = (int)std::min<size_t>(480, x.size() - i);
        mn.process(&x[i], xr ? &(*xr)[i] : nullptr, k);
        const int sec = (int)((i + k) / AFS);
        if (sec != lastSec) { lastSec = sec; onSec(sec, mn); }
    }
}

// ── WAV ─────────────────────────────────────────────────────────────────────────────────────────────────────────────
static bool readWav(const std::string& p, std::vector<float>& l, std::vector<float>& r) {
    FILE* f = std::fopen(p.c_str(), "rb"); if (!f) return false;
    std::vector<uint8_t> b; uint8_t buf[65536]; size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) b.insert(b.end(), buf, buf + n);
    std::fclose(f);
    size_t p0 = 12, off = 0, len = 0; int ch = 2;
    while (p0 + 8 <= b.size()) {
        uint32_t L; std::memcpy(&L, &b[p0 + 4], 4);
        if (!std::memcmp(&b[p0], "fmt ", 4)) { uint16_t c; std::memcpy(&c, &b[p0 + 10], 2); ch = c; }
        if (!std::memcmp(&b[p0], "data", 4)) { off = p0 + 8; len = std::min<size_t>(L, b.size() - off); break; }
        p0 += 8 + L + (L & 1);
    }
    if (!off || ch < 1) return false;
    const size_t fr = len / (2 * ch);
    const int16_t* s = (const int16_t*)&b[off];
    l.resize(fr); r.resize(fr);
    for (size_t i = 0; i < fr; ++i) { l[i] = s[i * ch] / 32768.0f; r[i] = s[i * ch + (ch > 1 ? 1 : 0)] / 32768.0f; }
    return true;
}
static void writeWav(const std::string& p, const std::vector<float>& l, const std::vector<float>& r) {
    FILE* f = std::fopen(p.c_str(), "wb"); if (!f) return;
    const uint32_t n = (uint32_t)l.size(), data = n * 4, riff = 36 + data, sr = 48000, br = sr * 4, fmtLen = 16;
    const uint16_t pcm = 1, ch = 2, ba = 4, bits = 16;
    std::fwrite("RIFF", 1, 4, f); std::fwrite(&riff, 4, 1, f); std::fwrite("WAVEfmt ", 1, 8, f); std::fwrite(&fmtLen, 4, 1, f);
    std::fwrite(&pcm, 2, 1, f); std::fwrite(&ch, 2, 1, f); std::fwrite(&sr, 4, 1, f); std::fwrite(&br, 4, 1, f);
    std::fwrite(&ba, 2, 1, f); std::fwrite(&bits, 2, 1, f); std::fwrite("data", 1, 4, f); std::fwrite(&data, 4, 1, f);
    for (uint32_t i = 0; i < n; ++i) {
        int16_t v[2];
        const float a[2] = { l[i], r[i] };
        for (int c = 0; c < 2; ++c) { const int q = (int)std::lrint(a[c] * 32768.0f); v[c] = (int16_t)(q < -32768 ? -32768 : q > 32767 ? 32767 : q); }
        std::fwrite(v, 2, 2, f);
    }
    std::fclose(f);
}

// ── 1. the recording ────────────────────────────────────────────────────────────────────────────────────────────────
static void recording() {
    std::printf("── 1. Stuart's 7.335 MHz SAM recording (transmitter hum, 50.00 Hz, no harmonics) ──\n");
    const char* home = std::getenv("HOME");
    const std::string base = std::getenv("VIBE_TEST_AUDIO") ? std::string(std::getenv("VIBE_TEST_AUDIO"))
                                                             : std::string(home ? home : "") + "/VibeSDR-test-audio";
    const std::string path = base + "/electric-notch-2026-12/VibeSDR_7.335MHz_SAM_2026-12-04T21-20-03.wav";
    std::vector<float> l, r;
    if (!readWav(path, l, r)) { std::printf("   NOT RUN (no %s)\n", path.c_str()); return; }
    std::vector<float> lo = l, ro = r;
    MainsNotch mn; mn.configure(AFS); mn.setGridHz(50); mn.setWide(true);   // SAM: the AM family's width, as the receivers set it
    bool otherOn = false; int firstOn = -1;
    runMn(mn, lo, &ro, [&](int sec, MainsNotch& m) {
        for (int k = 2; k <= 60; ++k) otherOn |= m.harmonicOn(k);
        if (firstOn < 0 && m.harmonicOn(1)) firstOn = sec;
        if (std::getenv("EN_DEBUG")) std::printf("%s%d", sec ? "" : "      50 Hz on, per second: ", m.harmonicOn(1) ? 1 : 0);
    });
    if (std::getenv("EN_DEBUG")) std::printf("\n");
    std::printf("      the 50 Hz canceller switched in at %d s; f0 %.3f Hz at the end\n", firstOn, mn.fundamentalHz());
    ok(firstOn >= 0 && firstOn <= 15, "the 50 Hz line is found and switched in within 15 s");
    ok(!otherOn, "no harmonic (100 Hz … 3 kHz) is ever switched in — none is there");
    const int N = 1 << 18; const double bin = AFS / N;
    for (int c = 0; c < 2; ++c) {
        const auto& a = c ? r : l; const auto& b = c ? ro : lo;
        const auto Pa = spectrum(a, 8.0), Pb = spectrum(b, 8.0);
        const double pa = prominence(Pa, 50.0), pb = prominence(Pb, 50.0);
        double lineA = 0, lineB = 0;
        for (int k = (int)(49.4 / bin); k <= (int)(50.6 / bin); ++k) { lineA += Pa[k]; lineB += Pb[k]; }
        double worst = 0, wHz = 0;
        for (int k = (int)(20 / bin); k <= (int)(4500 / bin); ++k) {
            const double f = k * bin; bool near = false;
            for (int h = 1; h <= 60; ++h) near |= std::fabs(f - 50.0 * h) <= 2.0;
            if (near) continue;
            const double d = std::fabs(dB(Pb[k] / Pa[k]));
            if (d > worst) { worst = d; wHz = f; }
        }
        double h234 = 0;
        for (double hz : { 100.0, 150.0, 200.0 })
            for (int k = (int)((hz - 1.5) / bin); k <= (int)((hz + 1.5) / bin); ++k) h234 = std::max(h234, std::fabs(dB(Pb[k] / Pa[k])));
        std::printf("      %s: 50 Hz line %+.1f → %+.1f dB over its background (power ±0.6 Hz %.1f dB) · outside ±2 Hz worst %.3f dB at %.1f Hz"
                    " · 100/150/200 Hz worst %.4f dB\n", c ? "R" : "L", pa, pb, dB(lineB / lineA), worst, wHz, h234);
        char t[160];
        std::snprintf(t, sizeof t, "%s: the 50 Hz line falls ≥ 20 dB (%.1f dB, to %+.1f dB; a bare background reads ~+2…+4 here)", c ? "R" : "L", pa - pb, pb);
        ok(pa - pb >= 20.0, t);
        std::snprintf(t, sizeof t, "%s: everything outside ±2 Hz of the hum lines within ±0.1 dB (20 Hz–4.5 kHz)", c ? "R" : "L");
        ok(worst <= 0.1, t);
        std::snprintf(t, sizeof t, "%s: 100 / 150 / 200 Hz within ±0.01 dB of the input", c ? "R" : "L");
        ok(h234 <= 0.01, t);
        if (const char* out = std::getenv("VIBE_EN_OUT"); out && c == 1) {
            const auto PaL = spectrum(l, 8.0), PbL = spectrum(lo, 8.0);
            FILE* f = std::fopen((std::string(out) + "/Electric-notch_7335_spectrum.csv").c_str(), "w");
            if (f) {
                std::fprintf(f, "hz,before_L,after_L,before_R,after_R\n");
                for (int k = 1; k <= (int)(1000 / bin); ++k)
                    std::fprintf(f, "%.4f,%.3f,%.3f,%.3f,%.3f\n", k * bin, dB(PaL[k]), dB(PbL[k]), dB(Pa[k]), dB(Pb[k]));
                std::fclose(f);
            }
        }
    }
    if (const char* out = std::getenv("VIBE_EN_OUT")) {
        writeWav(std::string(out) + "/Electric-notch_7335_before.wav", l, r);
        writeWav(std::string(out) + "/Electric-notch_7335_after.wav", lo, ro);
        std::printf("      wrote Electric-notch_7335_{before,after}.wav + _spectrum.csv to %s\n", out);
    }
}

// ── 2. synthetic hum under programme ────────────────────────────────────────────────────────────────────────────────
static void synthetic(int grid, const char* what, const std::vector<float>& prog, const std::vector<HumLine>& lines, bool wide = false) {
    const double secs = prog.size() / AFS;
    const auto h = hum(secs, grid, 0.2, secs, lines);
    std::vector<float> x(prog.size());
    for (size_t i = 0; i < x.size(); ++i) x[i] = prog[i] + h[i];
    std::vector<float> y = x;
    MainsNotch mn; mn.configure(AFS); mn.setGridHz(grid); mn.setWide(wide);
    std::vector<int> seen(61, 0);
    runMn(mn, y, nullptr, [&](int sec, MainsNotch& m) {
        for (int k = 1; k <= 60; ++k) seen[k] |= m.harmonicOn(k);
        if (std::getenv("EN_DEBUG") && sec % 10 == 0) { std::printf("        %2d s f0 %.3f:", sec, m.fundamentalHz()); for (int k = 1; k <= 40; ++k) std::printf(" %.0f%s", m.prominenceDb(k), m.harmonicOn(k) ? "*" : ""); std::printf("\n"); }
    });
    const size_t from = (size_t)(20 * AFS);   // once every line present has had time to be found
    const double humIn = energy(x, prog, from), humOut = energy(y, prog, from);
    const double cIn = corr(x, prog, from), cOut = corr(y, prog, from);
    bool extraLow = false; std::string on, extras;
    for (int k = 1; k <= 60; ++k) if (seen[k]) {
        bool present = false; for (auto& L : lines) present |= L.k == k;
        if (!present) { extras += " " + std::to_string(k * grid); extraLow |= k <= MainsNotch::kLowK; }
        on += " " + std::to_string(k * grid);
    }
    std::printf("      %s: hum −%.1f dB · programme correlation %.4f → %.4f · switched in:%s Hz%s%s\n", what, dB(humIn / humOut), cIn, cOut,
                on.c_str(), extras.empty() ? "" : " · of which NOT hum (programme partials ON a harmonic):", extras.c_str());
    char t[220];
    if (wide) {
        /* ★★ v2 the WIDE band-stop is judged by the spectrum, as the recording is: its phase near a line (an 8th-order
         *  notch's group delay, ~0.15 s at ±2 Hz) moves programme sitting a few hertz from a harmonic in TIME, which a
         *  sample-by-sample correlation counts as damage though its level is untouched. So: the hum lines' power, and the
         *  spectrum outside ±2 Hz of every grid harmonic; the correlation is reported. */
        const int N = 1 << 18; const double bin = AFS / N;
        const auto Px = spectrum(x, 20.0), Py = spectrum(y, 20.0);
        double lx = 0, ly = 0, worst = 0, wHz = 0;
        for (auto& L : lines) for (int k = (int)((L.k * grid - 0.6) / bin); k <= (int)((L.k * grid + 0.6) / bin); ++k) { lx += Px[k]; ly += Py[k]; }
        for (int k = (int)(20 / bin); k <= (int)(4500 / bin); ++k) {
            const double f = k * bin; bool near = false;
            for (int h = 1; h <= 60; ++h) near |= std::fabs(f - grid * h) <= 2.0 + 0.2 * h;   // ±2 Hz of where the line has BEEN (it sweeps k × ±0.2 Hz)
            if (!near && std::fabs(dB(Py[k] / Px[k])) > worst) { worst = std::fabs(dB(Py[k] / Px[k])); wHz = f; }
        }
        std::printf("        WIDE spectrum: hum lines −%.1f dB · outside ±2 Hz worst %.3f dB at %.1f Hz\n", dB(lx / ly), worst, wHz);
        /* ★ 0.2 dB, not 0.1, HERE: this grid sweeps 0.4 Hz in the minute (k × that at harmonic k) and a heard band-stop
         *  is re-centred in kRedesignHz steps, so its edge passes within ~2 Hz of programme a little further out than the
         *  line ever goes. The recording (a real grid, steady to a few mHz) holds 0.1 dB — section 1. */
        std::snprintf(t, sizeof t, "%s: the hum lines fall ≥ 20 dB, the spectrum outside ±2 Hz within 0.2 dB (a 0.4 Hz/min grid), nothing switched in that is not there", what);
        ok(dB(lx / ly) >= 20.0 && worst <= 0.2 && !extraLow, t);
        return;
    }
    std::snprintf(t, sizeof t, "%s: the hum falls ≥ 10 dB, programme correlation ≥ 0.99, no low harmonic (≤ %d) switched in that is not there", what, MainsNotch::kLowK);
    ok(dB(humIn / humOut) >= 10.0 && cOut >= 0.99 && !extraLow, t);
}

int main() {
    recording();

    std::printf("── 2. synthetic hum, drifting −0.2 → +0.2 Hz over the minute, under speech and music ──\n");
    {
        const auto sp = speech(60, 3), mu = music(60, 4);
        std::vector<float> mix(sp.size()); for (size_t i = 0; i < mix.size(); ++i) mix[i] = 0.7f * sp[i] + 0.5f * mu[i];
        synthetic(50, "50 Hz + 100/150/250 Hz, speech", sp, { { 1, 0.03 }, { 2, 0.02 }, { 3, 0.015 }, { 5, 0.01 } });
        synthetic(60, "60 Hz + 180/300 Hz, music", mu, { { 1, 0.03 }, { 3, 0.015 }, { 5, 0.01 } });
        synthetic(50, "100 Hz-rate buzz (100…2000 Hz, 20 lines), speech+music", mix,
                  [] { std::vector<HumLine> v; for (int k = 2; k <= 40; k += 2) v.push_back({ k, 0.05 / std::sqrt((double)k) }); return v; }());
        synthetic(60, "60 Hz alone, weak (−34 dB), speech", sp, { { 1, 0.01 } });
        // ★★ v2 the WIDE band-stop (the AM family's) on the same kind of programme
        synthetic(50, "WIDE: 50 Hz + 100/150/250 Hz, speech", sp, { { 1, 0.03 }, { 2, 0.02 }, { 3, 0.015 }, { 5, 0.01 } }, true);
        synthetic(60, "WIDE: 60 Hz + 180/300 Hz, music", mu, { { 1, 0.03 }, { 3, 0.015 }, { 5, 0.01 } }, true);
    }

    std::printf("── 3. the wrong grid, and no hum ──\n");
    {
        const auto sp = speech(50, 5);
        // 60 Hz hum with its harmonics to 600 Hz; the listener picked 50. Only 300 / 600 Hz are on both grids.
        std::vector<HumLine> l60; for (int k = 1; k <= 10; ++k) l60.push_back({ k, 0.02 / k });
        const auto h = hum(50, 60, 0.1, 30, l60);
        std::vector<float> x(sp.size()); for (size_t i = 0; i < x.size(); ++i) x[i] = sp[i] + h[i];
        std::vector<float> y = x;
        MainsNotch mn; mn.configure(AFS); mn.setGridHz(50);
        bool wrong = false;
        runMn(mn, y, nullptr, [&](int, MainsNotch& m) { for (int k = 1; k <= 60; ++k) if (m.harmonicOn(k) && (k * 50) % 300 != 0) wrong = true; });
        const size_t from = (size_t)(10 * AFS);
        const double eIn = energy(x, sp, from), eOut = energy(y, sp, from);
        std::printf("      60 Hz hum, grid 50: error energy %.2f dB of the input's; correlation %.5f → %.5f\n", dB(eOut / eIn), corr(x, sp, from), corr(y, sp, from));
        ok(!wrong && eOut <= eIn * 1.0001 && corr(y, sp, from) >= corr(x, sp, from) - 1e-6,
           "the wrong grid does no harm (only the lines both grids share — 300 / 600 Hz — may be taken)");
        const auto mu = music(40, 6);
        for (int g : { 50, 60 }) for (int st = 0; st < 2; ++st) {
            std::vector<float> a = st ? mu : sp, b = st ? sp : mu;
            a.resize(40 * (size_t)AFS); b.resize(a.size());
            std::vector<float> a0 = a, b0 = b;
            MainsNotch m; m.configure(AFS); m.setGridHz(g);
            bool wrote = false;
            for (size_t i = 0; i < a.size(); i += 480) wrote |= m.process(&a[i], st ? &b[i] : nullptr, (int)std::min<size_t>(480, a.size() - i));
            char t[120]; std::snprintf(t, sizeof t, "no hum, grid %d, %s: bit-identical, not one sample written", g, st ? "stereo" : "mono");
            ok(!wrote && same(a, a0) && same(b, b0), t);
        }
    }

    std::printf("── 4. harmonics that come and go ──\n");
    {
        const auto sp = speech(110, 8);
        // 0–35 s: 100 / 200 / 300 Hz · 35–70 s: 100 / 150 Hz · 70–110 s: nothing
        const auto h = hum(110, 50, 0.15, 50, { { 2, 0.02, 0, 70 }, { 4, 0.015, 0, 35 }, { 6, 0.01, 0, 35 }, { 3, 0.015, 35, 70 } });
        std::vector<float> y(sp.size()); for (size_t i = 0; i < y.size(); ++i) y[i] = sp[i] + h[i];
        MainsNotch mn; mn.configure(AFS); mn.setGridHz(50);
        std::vector<std::vector<int>> at(111);
        bool never = false;
        runMn(mn, y, nullptr, [&](int sec, MainsNotch& m) {
            for (int k = 1; k <= 60; ++k) if (m.harmonicOn(k)) { if (sec < 111) at[sec].push_back(k); if (k != 2 && k != 3 && k != 4 && k != 6) never = true; }
        });
        const auto show = [&](int s) { std::string o; for (int k : at[s]) o += " " + std::to_string(k * 50); return o.empty() ? std::string(" none") : o; };
        std::printf("      on at 30 s:%s · at 65 s:%s · at 105 s:%s\n", show(30).c_str(), show(65).c_str(), show(105).c_str());
        ok(at[30] == std::vector<int>({ 2, 4, 6 }), "30 s: exactly 100 / 200 / 300 Hz");
        ok(at[65] == std::vector<int>({ 2, 3 }), "65 s: exactly 100 / 150 Hz (200 / 300 switched out on their own, 150 in)");
        ok(at[105].empty(), "105 s: nothing (the buzz stopped at 70 s)");
        ok(!never, "no harmonic that was never there is ever switched in");
    }

    std::printf("── 5. stacking: with the LMS AUTO NOTCH, and with the whistle notch through the real pipeline ──\n");
    {
        // SSB voice + a 1234 Hz heterodyne + 50 Hz hum (+150 Hz)
        const auto sp = speech(40, 9);
        const auto h = hum(40, 50, 0.1, 30, { { 1, 0.03 }, { 3, 0.015 } });
        std::vector<float> het(sp.size()); for (size_t i = 0; i < het.size(); ++i) het[i] = 0.05f * (float)std::sin(2 * M_PI * 1234.0 * i / AFS);
        std::vector<float> x(sp.size()); for (size_t i = 0; i < x.size(); ++i) x[i] = sp[i] + h[i] + het[i];
        std::vector<float> en = x, both = x, lms = x;
        MainsNotch m1; m1.configure(AFS); m1.setGridHz(50);
        MainsNotch m2; m2.configure(AFS); m2.setGridHz(50);
        vibe::AutoNotch a2, a3;
        for (size_t i = 0; i < x.size(); i += 480) {
            const int k = (int)std::min<size_t>(480, x.size() - i);
            m1.process(&en[i], nullptr, k);
            m2.process(&both[i], nullptr, k); a2.process(&both[i], k);   // the receiver's order: ELECTRIC NOTCH, then the LMS
            a3.process(&lms[i], k);
        }
        const size_t from = (size_t)(15 * AFS);
        std::vector<float> spHet(sp.size()); for (size_t i = 0; i < sp.size(); ++i) spHet[i] = sp[i] + het[i];
        std::vector<float> spHum(sp.size()); for (size_t i = 0; i < sp.size(); ++i) spHum[i] = sp[i] + h[i];
        const auto P = [&](const std::vector<float>& v, double hz) { const auto S = spectrum(v, 15.0, 1 << 16); const double bin = AFS / (1 << 16);
            double p = 0; const int c = (int)std::lround(hz / bin); for (int k = c - 3; k <= c + 3; ++k) p += S[k]; return p; };
        const double humX = P(x, 50) + P(x, 150), humEn = P(en, 50) + P(en, 150), humBoth = P(both, 50) + P(both, 150), humLms = P(lms, 50) + P(lms, 150);
        const double hetX = P(x, 1234), hetBoth = P(both, 1234), hetLms = P(lms, 1234);
        std::printf("      hum: EN −%.1f dB · EN+LMS −%.1f dB · LMS alone −%.1f dB   heterodyne: EN+LMS −%.1f dB · LMS alone −%.1f dB\n",
                    dB(humX / humEn), dB(humX / humBoth), dB(humX / humLms), dB(hetX / hetBoth), dB(hetX / hetLms));
        ok(dB(humX / humBoth) >= 15.0 && dB(hetX / hetBoth) >= 6.0, "SSB: ELECTRIC NOTCH + AUTO NOTCH — the hum AND the heterodyne both removed");
        ok(dB(humX / humBoth) >= dB(humX / humEn) - 1.0 && std::fabs(dB(hetX / hetBoth) - dB(hetX / hetLms)) <= 1.5,
           "no fight: the LMS takes nothing back from ELECTRIC NOTCH, and still takes the heterodyne as it does alone");
        (void)from; (void)spHet; (void)spHum;
    }
    {
        // SAM through the real RxPipeline: our station's programme carries 50 Hz hum; a neighbour 5 kHz up whistles
        const double FS = 96000.0, FC = 12000.0, secs = 40.0;
        const auto mu = music(secs, 10);
        const auto h = hum(secs, 50, 0.1, 30, { { 1, 0.08 }, { 3, 0.03 } });
        std::mt19937 rng(77); std::normal_distribution<double> Nn(0, std::sqrt(1e-6 / 2));
        const size_t n = (size_t)(secs * FS);
        std::vector<std::complex<float>> iq(n);
        double pc = 0, pn = 0;
        for (size_t i = 0; i < n; ++i) {
            const size_t ai = std::min(mu.size() - 1, (size_t)(i * AFS / FS));
            const double m = 0.7 * (0.6 * mu[ai] + h[ai]);
            pc += 2 * M_PI * FC / FS; pn += 2 * M_PI * (FC + 5000.0) / FS;
            C v = (1.0 + m) * std::polar(1.0, pc) + 0.3 * std::polar(1.0, pn) + C(Nn(rng), Nn(rng));
            iq[i] = { (float)v.real(), (float)v.imag() };
        }
        const auto run = [&](bool het, bool mains, int grid = 50) {
            std::vector<float> y;
            RxPipeline::Callbacks cb; cb.ctx = &y;
            cb.audio = [](void* c, const float* pcm, int frames, int ch, int) { auto* v = (std::vector<float>*)c; for (int i = 0; i < frames; ++i) v->push_back(ch == 2 ? pcm[2 * i] : pcm[i]); };
            RxPipeline p; p.setMeasureThread(false);
            p.start(FS, 1024, 20.0, 48000, cb);
            p.setHetNotch(het); p.setMainsNotch(mains, grid);
            p.setTune(FC, M::SAM, 12000);
            for (size_t i = 0; i < iq.size(); i += 960) p.feed(reinterpret_cast<const cf32*>(iq.data() + i), (int)std::min<size_t>(960, iq.size() - i));
            p.stop();
            return y;
        };
        const auto plain = run(false, false), hetOnly = run(true, false), both = run(true, true), mainsOff = run(true, false, 60);
        const auto P = [&](const std::vector<float>& v, double hz, double w) { const auto S = spectrum(v, 15.0, 1 << 16); const double bin = AFS / (1 << 16);
            double p = 0, best = 0; const int c = (int)std::lround(hz / bin);
            for (int k = c - (int)(w / bin); k <= c + (int)(w / bin); ++k) best = std::max(best, S[k]);
            for (int k = c - (int)(w / bin); k <= c + (int)(w / bin); ++k) p += S[k] >= best * 0.01 ? S[k] : 0.0;
            return p; };
        const double hum0 = P(plain, 50, 1) + P(plain, 150, 1), humB = P(both, 50, 1) + P(both, 150, 1);
        const double wh0 = P(plain, 5000, 40), whH = P(hetOnly, 5000, 40), whB = P(both, 5000, 40);
        std::printf("      SAM pipeline: whistle −%.1f dB (whistle notch alone −%.1f) · hum −%.1f dB\n", dB(wh0 / whB), dB(wh0 / whH), dB(hum0 / humB));
        ok(dB(wh0 / whB) >= 20.0 && dB(hum0 / humB) >= 15.0, "SAM: the whistle notch AND ELECTRIC NOTCH together — whistle and hum both removed");
        ok(same(hetOnly, mainsOff), "the pipeline's ELECTRIC NOTCH off = not there at all (bit-identical, whatever grid is set)");
    }

    std::printf("── 6. per-listener isolation on a shared dial ──\n");
    {
        // A shared dial: ONE demodulator's audio, each listener's own stream made from it (the server's FxStream). Listener A
        // has ELECTRIC NOTCH on at 50, B on at 60, C off.
        const auto sp = speech(30, 12);
        const auto h = hum(30, 50, 0.1, 30, { { 1, 0.03 }, { 2, 0.02 } });
        std::vector<float> shared(sp.size()); for (size_t i = 0; i < sp.size(); ++i) shared[i] = sp[i] + h[i];
        std::vector<float> A, B, Cc;
        MainsNotch mA, mB; mA.configure(AFS); mA.setGridHz(50); mB.configure(AFS); mB.setGridHz(60);
        for (size_t i = 0; i < shared.size(); i += 480) {
            const int k = (int)std::min<size_t>(480, shared.size() - i);
            std::vector<float> a(shared.begin() + i, shared.begin() + i + k), b = a, c = a;
            mA.process(a.data(), nullptr, k); mB.process(b.data(), nullptr, k);
            A.insert(A.end(), a.begin(), a.end()); B.insert(B.end(), b.begin(), b.end()); Cc.insert(Cc.end(), c.begin(), c.end());
        }
        const size_t from = (size_t)(15 * AFS);
        std::printf("      A (on, 50): hum −%.1f dB · B (on, 60): %.2f dB · C (off): bit-identical %s\n",
                    dB(energy(shared, sp, from) / energy(A, sp, from)), dB(energy(shared, sp, from) / energy(B, sp, from)), same(Cc, shared) ? "yes" : "NO");
        ok(dB(energy(shared, sp, from) / energy(A, sp, from)) >= 20.0, "listener A (on, 50 Hz) hears the hum removed");
        ok(same(B, shared), "listener B (on, but 60 Hz — the wrong grid for this hum): bit-identical to the shared audio");
        ok(same(Cc, shared), "listener C (off): bit-identical to the shared audio — A's choice never reaches them");
    }

    std::printf("── 7. cost ──\n");
    {
        const auto sp = speech(60, 13);
        for (int lines : { 1, 20 }) {
            std::vector<HumLine> L; for (int k = 1; k <= lines; ++k) L.push_back({ lines == 1 ? 1 : 2 * k, 0.02 });
            const auto h = hum(60, 50, 0.1, 30, L);
            std::vector<float> y(sp.size()); for (size_t i = 0; i < y.size(); ++i) y[i] = sp[i] + h[i];
            MainsNotch mn; mn.configure(AFS); mn.setGridHz(50);
            // warm up (detection), then time 40 s
            const size_t warm = (size_t)(20 * AFS);
            for (size_t i = 0; i < warm; i += 480) mn.process(&y[i], nullptr, 480);
            const auto t0 = std::chrono::steady_clock::now();
            for (size_t i = warm; i + 480 <= y.size(); i += 480) mn.process(&y[i], nullptr, 480);
            const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::printf("      %2d line(s) switched in (%d): %.3f %% of a core here per listener (mono)\n", lines, mn.activeHarmonics(), s / 40.0 * 100);
        }
        std::vector<float> q = speech(40, 14);
        MainsNotch mn; mn.configure(AFS);
        const auto t0 = std::chrono::steady_clock::now();
        for (size_t i = 0; i + 480 <= q.size(); i += 480) mn.process(&q[i], nullptr, 480);
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("      no hum (watching only): %.3f %% of a core here\n", s / 40.0 * 100);
    }
    std::printf("── 8. the starting grid from the server's place ──\n");
    {
        struct P { const char* n; double la, lo; int g; } ps[] = {
            { "London", 51.5, -0.1, 50 }, { "New York", 40.7, -74.0, 60 }, { "Los Angeles", 34.0, -118.2, 60 },
            { "Tokyo", 35.7, 139.7, 50 }, { "Osaka", 34.7, 135.5, 60 }, { "Seoul", 37.6, 127.0, 60 },
            { "Taipei", 25.0, 121.5, 60 }, { "Manila", 14.6, 121.0, 60 }, { "Riyadh", 24.7, 46.7, 60 },
            { "Dubai", 25.2, 55.3, 50 }, { "Sao Paulo", -23.5, -46.6, 60 }, { "Buenos Aires", -34.6, -58.4, 50 },
            { "Santiago", -33.4, -70.6, 50 }, { "Montevideo", -34.9, -56.2, 50 }, { "La Paz", -16.5, -68.1, 50 },
            { "Lima", -12.0, -77.0, 60 }, { "Mexico City", 19.4, -99.1, 60 }, { "Sydney", -33.9, 151.2, 50 },
            { "Nuuk", 64.2, -51.7, 50 }, { "Reykjavik", 64.1, -21.9, 50 } };
        bool all = true;
        for (auto& p : ps) { const int g = vibe::mainsGridAt(p.la, p.lo, true); if (g != p.g) { all = false; std::printf("      %s: %d, expected %d\n", p.n, g, p.g); } }
        ok(all && vibe::mainsGridAt(0, 0, false) == 50, "20 places get their grid; no location = 50");
    }
    std::printf("\n%d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
