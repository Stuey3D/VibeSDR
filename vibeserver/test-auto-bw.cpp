// ★★★ V12 AUTO BANDWIDTH FOR SSB AND CW — vibedsp AutoPassband (autobw.cpp), through the REAL RxPipeline (channel
//     filter, Weaver demod, auto bandwidth, AGC, resampler), on synthetic signals whose programme is KNOWN, so every
//     figure is measured against truth with abscore (autobw_score.h: wanted ÷ (unwanted + wanted thrown away)).
//
//   SSB (USB and LSB): a pseudo-voice (a wandering 95–190 Hz glottal pitch, its harmonics under moving formants,
//   syllables at ~4 Hz with pauses) band-limited the way a transmitter does, in white noise at several S/N, with
//   (a) a transmitter narrower than the listener's passband, (b) a listener who has opened the passband wide,
//   (c) a WIDE transmitter whose whole band must be kept, (d) a second talker splattering into the top of the
//   passband, (e) a heterodyne in the passband, (f) noise only.
//   CW: a keyed tone (Morse, 20 WPM) at and beside the beat note in white noise, a stronger neighbour 250 Hz away,
//   and noise only.
//   Rules: auto must WIN where there is something to win, NEVER lose more than the measurement's own noise
//   (0.15 dB) anywhere, keep ≥ 97 % of the voice the fixed passband delivered, and leave noise alone.
//   Plus: a retune puts the passband back at once; with the switch OFF the pipeline is byte-for-byte the old one.
//
// ★ SILENT: every signal is generated and measured in memory, never played.
#include "vibedsp/vibedsp.h"
#include "autobw_score.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <random>
#include <string>
#include <tuple>
#include <vector>

using namespace vibedsp;
using M = RxPipeline::Mode;
static int pass = 0, fail = 0;
static void ok(bool c, const char* what) { (c ? pass : fail)++; std::printf("   %s %s\n", c ? "ok  " : "FAIL", what); }

static const double FS = 48000.0;    // IQ rate in, audio rate out
static const double FC = 6000.0;     // the station's carrier (USB/LSB) or the dial (CW), Hz from the IQ centre

// ── pseudo-voice: a complex (one-sided, i.e. already single-sideband) baseband, 0 Hz = suppressed carrier ──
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
        if (t >= nextSyl) {                    // a syllable or a pause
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
            // formants (two resonances) over a falling glottal tilt; the transmitter's band with 100 Hz skirts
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
    for (auto& v : z) v /= std::sqrt(p);       // mean power 1 over the whole clip (pauses included)
    return z;
}

// ── Morse at 20 WPM, 5 ms raised-cosine edges, unit amplitude envelope ──
static std::vector<double> morse(double secs, unsigned seed) {
    std::mt19937 rng(seed);
    const double dot = 0.06; const size_t n = (size_t)(secs * FS);
    std::vector<double> e(n, 0.0);
    std::vector<int> key;                       // 1 = on, 0 = off, in dot units
    while (key.size() * dot < secs + 1) {
        const int letters = 3 + rng() % 4;
        for (int l = 0; l < letters; ++l) {
            const int els = 1 + rng() % 4;
            for (int k = 0; k < els; ++k) { const int len = (rng() % 2) ? 3 : 1; for (int j = 0; j < len; ++j) key.push_back(1); key.push_back(0); }
            key.push_back(0); key.push_back(0);
        }
        for (int j = 0; j < 4; ++j) key.push_back(0);
    }
    const double rise = 0.005;
    double env = 0;
    for (size_t i = 0; i < n; ++i) {
        const int on = key[(size_t)((i / FS) / dot)];
        env += ((on ? 1.0 : 0.0) - env) * std::min(1.0, 1.0 / (rise * FS) * 1.0);
        e[i] = env;
    }
    return e;
}

struct Run { std::vector<float> y; AutoPassband::Status last{}; };
static Run runPipe(const std::vector<std::complex<float>>& iq, M mode, double off, double bw, bool autoOn, int retuneAt = -1) {
    Run r;
    RxPipeline::Callbacks cb; cb.ctx = &r;
    cb.audio = [](void* c, const float* pcm, int frames, int ch, int) {
        auto* rr = (Run*)c; for (int i = 0; i < frames; ++i) rr->y.push_back(ch == 2 ? 0.5f * (pcm[2 * i] + pcm[2 * i + 1]) : pcm[i]); };
    RxPipeline p; p.setMeasureThread(false);
    p.start(FS, 1024, 20.0, 48000, cb);
    p.setAmAutoBandwidth(autoOn);
    p.setTune(off, mode, bw);
    const int blk = 4800;
    for (size_t i = 0; i < iq.size(); i += blk) {
        if (retuneAt >= 0 && (int)(i / blk) == retuneAt) { r.last = p.autoPassbandStatus(); p.setTune(off + 10, mode, bw); }
        p.feed(reinterpret_cast<const cf32*>(iq.data() + i), (int)std::min<size_t>(blk, iq.size() - i));
    }
    if (retuneAt < 0) r.last = p.autoPassbandStatus();
    p.stop();
    return r;
}

struct Result { double gain = 0, se = 0, keptMin = 1; int n = 0, won = 0; AutoPassband::Status st{}; };
/** Fixed vs auto on the same IQ; the truth is the receiver-side audio `x` (48 kHz). */
static Result compare(const std::vector<std::complex<float>>& iq, const std::vector<float>& x, M mode, double off, double bw,
                      double coreLo, double coreHi, double bandHi, double warm = 8.0) {
    Run f = runPipe(iq, mode, off, bw, false), a = runPipe(iq, mode, off, bw, true);
    const size_t from = (size_t)(warm * FS), len = (size_t)(4 * FS);
    const int lf = abscore::lagOf(x, f.y, (int)(0.25 * FS), from, len), la = abscore::lagOf(x, a.y, (int)(0.25 * FS), from, len);
    std::vector<double> d, kept;
    const int W = (int)(2 * FS);
    for (size_t w = from; w + W + 0.3 * FS < x.size(); w += W) {
        if (w + W + la >= a.y.size() || w + W + lf >= f.y.size()) break;
        auto sf = abscore::welch(x.data() + w, f.y.data() + w + lf, W), sa = abscore::welch(x.data() + w, a.y.data() + w + la, W);
        std::vector<double> Cf, Nf, Ca, Na;
        abscore::cn(sf, FS, coreLo, coreHi, Cf, Nf); abscore::cn(sa, FS, coreLo, coreHi, Ca, Na);
        double k = 1;
        const double s0 = abscore::score(Cf, Nf, Cf, FS, 30, bandHi), s1 = abscore::score(Ca, Na, Cf, FS, 30, bandHi, &k);
        d.push_back(s1 - s0); kept.push_back(k);
    }
    const auto p = abscore::paired(d, kept);
    Result r; r.gain = p.mean; r.se = p.se; r.n = p.n; r.won = p.won; r.keptMin = p.keptMin; r.st = a.last;
    return r;
}

static std::vector<std::complex<float>> addNoise(std::vector<std::complex<double>> z, double snrDb, double refBwHz, unsigned seed) {
    // noise power in refBwHz = signal power / snr  →  complex white noise of total power (FS/refBwHz)·that
    std::mt19937 rng(seed); std::normal_distribution<double> G(0, 1);
    const double pn = std::pow(10.0, -snrDb / 10.0) * FS / refBwHz;
    const double s = std::sqrt(pn / 2);
    std::vector<std::complex<float>> o(z.size());
    for (size_t i = 0; i < z.size(); ++i) { const auto v = z[i] + std::complex<double>(G(rng) * s, G(rng) * s); o[i] = std::complex<float>((float)v.real(), (float)v.imag()); }
    return o;
}
static std::vector<std::complex<double>> shift(const std::vector<std::complex<double>>& z, double hz, double gain = 1.0, bool conj = false) {
    std::vector<std::complex<double>> o(z.size());
    for (size_t i = 0; i < z.size(); ++i) o[i] = gain * (conj ? std::conj(z[i]) : z[i]) * std::polar(1.0, 2 * M_PI * hz * i / FS);
    return o;
}
static std::vector<float> realPart(const std::vector<std::complex<double>>& z) {
    std::vector<float> x(z.size()); for (size_t i = 0; i < z.size(); ++i) x[i] = (float)z[i].real(); return x;
}

static void line(const char* name, const Result& r) {
    std::printf("   %-58s %+6.2f ± %.2f dB  won %2d/%2d  voice kept ≥ %5.1f %%  passband %4.0f–%4.0f Hz%s\n", name, r.gain, r.se,
                r.won, r.n, 100 * r.keptMin, r.st.loHz, r.st.hiHz, r.st.cut ? "" : " (not cut)");
}

// ── b101 AM-family AUTO (SyncAm wide mode): a music-like programme as broadcast AM ──
/** Real programme, rms 1: 30 random notes from 100 Hz to topHz (amplitude ∝ 1/√f), changing every 0.15–0.3 s, with
 *  ~20 % pauses. Band-limited at topHz the way a transmitter's audio filter does. */
static std::vector<double> programme(double secs, unsigned seed, double topHz) {
    std::mt19937 rng(seed); std::uniform_real_distribution<double> U(0, 1);
    const size_t n = (size_t)(secs * FS);
    std::vector<double> x(n, 0.0);
    double fr[30], ph[30], am[30]; double next = 0, g = 0, gT = 1;
    for (size_t i = 0; i < n; ++i) {
        const double t = i / FS;
        if (t >= next) {
            for (int k = 0; k < 30; ++k) { fr[k] = 100 + (topHz - 100) * U(rng); am[k] = 1.0 / std::sqrt(fr[k] / 300.0); ph[k] = 2 * M_PI * U(rng); }
            gT = U(rng) < 0.2 ? 0.0 : 1.0; next = t + 0.15 + 0.15 * U(rng);
        }
        g += (gT - g) * (1.0 / (0.02 * FS));
        double v = 0; for (int k = 0; k < 30; ++k) { ph[k] += 2 * M_PI * fr[k] / FS; v += am[k] * std::sin(ph[k]); }
        x[i] = g * v;
    }
    double p = 0; for (double v : x) p += v * v; p = std::sqrt(p / n);
    for (double& v : x) v /= p;
    return x;
}
/** AM at `off` Hz: carrier amplitude `c`, modulation m·programme. Added into z. */
static void addAm(std::vector<std::complex<double>>& z, const std::vector<double>& prog, double off, double c, double m) {
    for (size_t i = 0; i < z.size() && i < prog.size(); ++i) z[i] += c * (1.0 + m * prog[i]) * std::polar(1.0, 2 * M_PI * off * i / FS);
}
struct AmRun { std::vector<float> widths; SyncAm::Status last{}; };
/** The AM family through the real pipeline with AUTO; AUTO's width once a second. */
static AmRun runAmAuto(const std::vector<std::complex<float>>& iq, M mode, double off, double bw, bool autoOn = true,
                       int retuneAt = -1, int offAt = -1) {
    AmRun r;
    RxPipeline::Callbacks cb; cb.ctx = nullptr; cb.audio = [](void*, const float*, int, int, int) {};
    RxPipeline p; p.setMeasureThread(false);
    p.start(FS, 1024, 20.0, 48000, cb);
    p.setAmAutoBandwidth(autoOn);
    p.setTune(off, mode, bw);
    const int blk = 4800;
    for (size_t i = 0; i < iq.size(); i += blk) {
        const int k = (int)(i / blk);
        if (k == retuneAt) p.setTune(off + 3, mode, bw);
        if (k == offAt) p.setAmAutoBandwidth(false);
        p.feed(reinterpret_cast<const cf32*>(iq.data() + i), (int)std::min<size_t>(blk, iq.size() - i));
        if (k % 10 == 9) { const auto st = p.amSyncStatus(); r.widths.push_back(std::max(st.edgeLoHz, st.edgeHiHz)); }
    }
    r.last = p.amSyncStatus();
    p.stop();
    return r;
}
static std::vector<std::complex<float>> toF(const std::vector<std::complex<double>>& z, double noiseRms, unsigned seed) {
    std::mt19937 rng(seed); std::normal_distribution<double> G(0, noiseRms / std::sqrt(2.0));
    std::vector<std::complex<float>> o(z.size());
    for (size_t i = 0; i < z.size(); ++i) o[i] = std::complex<float>((float)(z[i].real() + G(rng)), (float)(z[i].imag() + G(rng)));
    return o;
}
static float median(std::vector<float> v, size_t from) {
    if (v.size() <= from) return 0; v.erase(v.begin(), v.begin() + from); std::sort(v.begin(), v.end()); return v[v.size() / 2]; }
static int changes(const std::vector<float>& v, size_t from) { int c = 0; for (size_t i = from + 1; i < v.size(); ++i) c += v[i] != v[i - 1]; return c; }

int main() {
    const double secs = 40.0;
    std::printf("── SSB: a pseudo-voice through the real pipeline, fixed passband vs AUTO (paired 2 s windows, after 8 s) ──\n");
    struct SsbCase { const char* name; double txLo, txHi, bw, snr; bool lsb; double nbOff, nbDb, hetOff; bool noiseOnly; };
    const SsbCase cases[] = {
        { "USB, TX 300-2700, RX 2.7 k, S/N 6 dB",                 300, 2700, 2700,  6, false, 0, 0, 0, false },
        { "USB, TX 300-2700, RX 2.7 k, S/N 15 dB",                300, 2700, 2700, 15, false, 0, 0, 0, false },
        { "USB, TX 300-2700, RX 2.7 k, S/N 25 dB",                300, 2700, 2700, 25, false, 0, 0, 0, false },
        { "USB, TX 300-2400 (narrow TX), RX 2.7 k, S/N 10 dB",    300, 2400, 2700, 10, false, 0, 0, 0, false },
        { "USB, TX 300-2700, RX opened to 4.0 k, S/N 10 dB",      300, 2700, 4000, 10, false, 0, 0, 0, false },
        { "USB, TX 300-2700, RX opened to 4.0 k, S/N 0 dB",       300, 2700, 4000,  0, false, 0, 0, 0, false },
        { "USB, WIDE TX 100-3500, RX 4.0 k, S/N 15 dB (keep all)", 100, 3500, 4000, 15, false, 0, 0, 0, false },
        { "LSB, TX 300-2700, RX opened to 4.0 k, S/N 10 dB",      300, 2700, 4000, 10, true,  0, 0, 0, false },
        { "USB + a 2nd talker 2.2 kHz up, equal level, S/N 20",   300, 2700, 2700, 20, false, 2200, 0, 0, false },
        { "USB + a 2nd talker 2.2 kHz up, +6 dB, S/N 20",         300, 2700, 2700, 20, false, 2200, 6, 0, false },
        { "USB TX 300-2400 + heterodyne at 2.6 kHz (−10 dB), S/N 20", 300, 2400, 2700, 20, false, 0, 0, 2600, false },
    };
    double worst = 1e9, keptWorst = 1.0;
    int idx = 0;
    for (const auto& c : cases) {
        auto z = voice(secs, 11 + idx, c.txLo, c.txHi);
        const std::vector<float> x = realPart(z);   // the voice as the receiver should hear it (audio Hz = offset)
        auto rf = shift(z, c.lsb ? -FC : FC, 1.0, c.lsb);
        if (c.nbOff > 0) { auto z2 = voice(secs, 900 + idx, 300, 2700); auto r2 = shift(z2, FC + c.nbOff, std::pow(10.0, c.nbDb / 20.0));
                           for (size_t i = 0; i < rf.size(); ++i) rf[i] += r2[i]; }
        if (c.hetOff > 0) for (size_t i = 0; i < rf.size(); ++i) rf[i] += std::polar(std::sqrt(0.1), 2 * M_PI * (FC + c.hetOff) * i / FS);
        const auto iq = addNoise(rf, c.snr, 2400.0, 77 + idx);
        const Result r = compare(iq, x, c.lsb ? M::SSB_LSB : M::SSB_USB, c.lsb ? -FC : FC, c.bw, 500, 1500, std::max(c.bw, 3000.0) + 200);
        line(c.name, r);
        worst = std::min(worst, r.gain + 2 * r.se);
        // ★ ≥ 97 % of the voice kept wherever the voice is not buried: at 0 dB S/N or under a LOUDER second talker the
        //   top bands are mostly not this voice, and cutting them is a net win on the score (counted above) — ≥ 90 % there.
        if (c.snr >= 6 && c.nbDb <= 0) keptWorst = std::min(keptWorst, r.keptMin);
        else ok(r.keptMin > 0.90, "…and ≥ 90 % of the voice kept even here");
        if (idx == 0) ok(r.st.cut && r.st.loHz >= 100 && r.st.loHz <= 250 && r.st.hiHz >= 2650, "plain USB: the empty bottom is cut, the voice's top is kept");
        if (idx == 3) ok(r.gain > 0.15 && r.st.hiHz < 2600, "a narrow transmitter: the top comes in and it helps");
        if (idx == 4) ok(r.gain > 0.8 && r.st.hiHz <= 3000, "a passband opened wide: fitted back to the voice, > 0.8 dB");
        if (idx == 6) ok(r.keptMin > 0.97 && r.st.hiHz >= 3500, "a wide transmitter: its whole band is kept");
        if (idx == 7) ok(r.gain > 0.6 && r.st.hiHz <= 3000, "LSB behaves as USB");
        if (idx == 9) ok(r.gain > 1.0, "a louder talker splattering into the top: cut (some of the time), and it helps");
        if (idx == 10) ok(r.gain > 1.0 && r.st.hiHz < 2600, "a heterodyne above a narrow voice: cut, and it helps");
        ++idx;
    }
    ok(worst > -0.15, "SSB: never worse than the fixed passband (beyond 0.15 dB) on any case");
    ok(keptWorst > 0.97, "SSB: ≥ 97 % of the voice the fixed passband delivered is kept, in every window");
    {   // noise only: must not cut (nothing to fit to)
        std::vector<std::complex<double>> z((size_t)(20 * FS), {0, 0});
        const auto iq = addNoise(z, -100, 2400.0, 5);   // signal 0: the noise IS everything
        Run a = runPipe(iq, M::SSB_USB, FC, 2700, true);
        std::printf("   noise only: passband %0.f–%0.f Hz %s\n", a.last.loHz, a.last.hiHz, a.last.cut ? "(cut)" : "(not cut)");
        ok(!a.last.cut || (a.last.hiHz >= 2000 && a.last.loHz <= 300), "noise only: never past the floors (2 kHz top, 300 Hz bottom)");
    }

    std::printf("── CW: a keyed tone, the CW passband (1200 Hz, beat note 600 Hz) vs AUTO ──\n");
    struct CwCase { const char* name; double toneOff, snr, nbOff, nbDb; };
    const CwCase cw[] = {
        { "on the beat note, S/N −6 dB (in 1.2 kHz)",  0, -6, 0, 0 },
        { "on the beat note, S/N +6 dB",               0,  6, 0, 0 },
        { "on the beat note, S/N +20 dB",              0, 20, 0, 0 },
        { "100 Hz off the beat note, S/N 0 dB",      100,  0, 0, 0 },
        { "+ a neighbour 250 Hz up, +6 dB, S/N 6",     0,  6, 250, 6 },
        { "+ a neighbour 150 Hz down, equal, S/N 6",   0,  6, -150, 0 },
    };
    double cwWorst = 1e9; idx = 0;
    for (const auto& c : cw) {
        const auto e = morse(secs, 31 + idx);
        const double fa = 600 + c.toneOff;     // audio tone
        std::vector<std::complex<double>> rf(e.size());
        std::vector<float> x(e.size());
        for (size_t i = 0; i < e.size(); ++i) { rf[i] = e[i] * std::polar(1.0, 2 * M_PI * (FC + c.toneOff) * i / FS);
                                                x[i] = (float)(e[i] * std::cos(2 * M_PI * fa * i / FS)); }
        if (c.nbOff != 0) { const auto e2 = morse(secs, 500 + idx); const double g = std::pow(10.0, c.nbDb / 20.0);
                            for (size_t i = 0; i < rf.size(); ++i) rf[i] += g * e2[i] * std::polar(1.0, 2 * M_PI * (FC + c.nbOff) * i / FS + 1.0); }
        double pw = 0; for (auto& v : e) pw += v * v; pw /= e.size();
        for (auto& v : rf) v /= std::sqrt(pw);
        for (auto& v : x) v /= (float)std::sqrt(pw);
        const auto iq = addNoise(rf, c.snr, 1200.0, 99 + idx);
        const Result r = compare(iq, x, M::CW, FC - 600, 1200, fa - 40, fa + 40, 1400, 6.0);
        line(c.name, r);
        cwWorst = std::min(cwWorst, r.gain + 2 * r.se);
        if (idx == 0) ok(r.gain > 3.0 && r.st.cut, "CW at −6 dB: narrowed round the tone, > 3 dB");
        if (idx == 3) ok(r.st.cut && std::fabs(r.st.toneHz - 700) < 15, "CW 100 Hz off: found and centred on 700 Hz");
        if (idx == 4) ok(r.gain > 3.0, "CW with a louder neighbour 250 Hz away: it is cut out");
        if (idx == 5) ok(r.st.cut && (r.st.hiHz - r.st.loHz) < 200, "a neighbour 150 Hz away: the passband narrows below ±150");
        ++idx;
    }
    ok(cwWorst > -0.15, "CW: never worse than the fixed passband on any case");
    {
        std::vector<std::complex<double>> z((size_t)(20 * FS), {0, 0});
        const auto iq = addNoise(z, -100, 1200.0, 6);
        Run a = runPipe(iq, M::CW, FC - 600, 1200, true);
        ok(!a.last.cut, "CW noise only: stays at the full CW passband");
    }


    std::printf("── AM family AUTO chooses the width (b101): 2.5…9 kHz, from the programme's useful bandwidth ──\n");
    {
        const double secs = 60;   // the noise edge has a minute's history; it acts from ~24 s
        struct C { const char* name; double top, noise, nbOff, nbLevel, nbTop; M mode; };
        // noise rms over the 48 kHz IQ: 0.02 ≈ programme 30+ dB clear in its core; 0.25 ≈ 10 dB
        const C cs[] = {
            { "SAM, audio to 4.5 kHz, programme ~20 dB clear",        4500, 0.08, 0, 0, 0, M::SAM },
            { "AM,  audio to 4.5 kHz, programme ~20 dB clear",        4500, 0.08, 0, 0, 0, M::AM },
            { "SAM, audio to 8.5 kHz, strong (a clean MW local)",     8500, 0.005, 0, 0, 0, M::SAM },
            { "SAM, audio to 8.5 kHz, weak (core ~8 dB clear)",       8500, 0.5, 0, 0, 0, M::SAM },
            { "AM,  audio to 6 kHz + a 9 kHz neighbour 6 dB up",      6000, 0.02, 9000, 2.0, 4500, M::AM },
            { "SAM-U, audio to 6 kHz + a neighbour 9 kHz BELOW",      6000, 0.02, -9000, 2.0, 4500, M::SAM_U },
            { "ECSS-U, audio to 4.5 kHz, ~20 dB clear",               4500, 0.08, 0, 0, 0, M::ECSS_U },
        };
        float w[8] = {0}, wl[8] = {0};
        for (int i = 0; i < 7; ++i) {
            const C& c = cs[i];
            std::vector<std::complex<double>> z((size_t)(secs * FS), {0, 0});
            addAm(z, programme(secs, 100 + i, c.top), FC, 1.0, 0.3);
            if (c.nbLevel > 0) addAm(z, programme(secs, 200 + i, c.nbTop), FC + c.nbOff, c.nbLevel, 0.3);
            const auto iq = toF(z, c.noise, 300 + i);
            const bool ecss = c.mode == M::ECSS_U;
            const AmRun r = runAmAuto(iq, c.mode, FC, ecss ? 7000 : 14000);
            w[i] = median(r.widths, 12); wl[i] = r.widths.back();
            std::printf("   %-52s width median %.2f kHz (after 12 s), at 60 s %.2f, %d changes after 12 s; autoWide %d\n", c.name,
                        w[i] / 1000, wl[i] / 1000, changes(r.widths, 12), r.last.autoWide);
            ok(r.last.autoWide && r.last.autoCut, "…AUTO reports the width it plays (autoWide, autoCut)");
        }
        /* ★★★ b101 (Stuart 12-03): another station's signal narrows an edge as far as it must; the station's OWN missing
         *  or weak treble only gently — never under its own audio, never under 3.5 kHz (the gentle noise edge). */
        ok(wl[0] >= 4500 && wl[0] <= 5500, "SAM: a 4.5 kHz broadcast, nobody beside it: closes to its own audio (4.5…5.5 kHz), not under it");
        ok(wl[1] >= 4500 && wl[1] <= 5500, "AM (envelope): the same");
        ok(w[2] >= 8000 && wl[2] >= 8000, "a strong, wide station OPENS past the listener's 7 kHz (≥ 8 kHz) and stays there");
        ok(wl[3] >= 3500 && wl[3] < wl[2], "the same programme WEAK: narrower than strong, never under the 3.5 kHz noise floor");
        ok(w[4] <= 5000, "AM under a 9 kHz neighbour's splatter: narrows below it (≤ 5 kHz)");
        ok(w[5] >= 5000, "SAM-U with the neighbour on the OTHER side: keeps its own sideband's width (≥ 5 kHz)");
        ok(wl[6] >= 4500 && wl[6] <= 6000, "ECSS-U: one-sided, within its own audio and its 6 kHz ceiling");
    }
    /* ★★ b101 SPURS ARE A WALL (Stuart 12-03, 630 kHz SAM on the RX888: "2 symmetrical noise spikes either side of it and
     *  auto bandwidth wanted to go wide enough that these spikes were caught in the audio; auto wanted 5.5 and 5 kHz but
     *  4.5 kHz was the better option"). The capture (~/VibeSDR-test-audio/am-autobw-spikes-630): a pair at ±4.85 kHz,
     *  narrow, fixed in frequency, ~−31 dBc, their level swinging −10…+16 dB about the mean over 10–30 s, and no part of
     *  the modulation (mirror coherence 0.0–0.1). Here: the same shape on a 4.5 kHz broadcast — each line its own slow
     *  level swing (0.15 Hz ±8 dB, 0.6 Hz ±6 dB: 12–16 dB peak to peak), a fraction of a hertz apart from the exact
     *  mirror. Without the spur stop AUTO is carried past them; with it, 4.5 kHz. And the guard rails: the same broadcast
     *  without spurs, and a programme TONE held at 2.67 kHz for the whole run (narrow, fixed — but in the modulation),
     *  give exactly the widths they gave before. */
    {
        const double secs = 40;
        auto make = [&](bool spurs, bool tone, unsigned seed) {
            std::vector<std::complex<double>> z((size_t)(secs * FS), {0, 0});
            auto prog = programme(secs, seed, 4500);
            if (tone) for (size_t i = 0; i < prog.size(); ++i) prog[i] += 0.35 * std::sin(2 * M_PI * 2670.0 * i / FS);
            addAm(z, prog, FC, 1.0, 0.3);
            if (spurs) {
                const double A = std::pow(10.0, -31.0 / 20.0) * 2.0;   // ~−25 dBc mean: they stood well clear on the night
                for (size_t i = 0; i < z.size(); ++i) {
                    const double t = i / FS;
                    const double gu = std::pow(10.0, 8.0 * std::sin(2 * M_PI * 0.15 * t) / 20.0), gl = std::pow(10.0, 6.0 * std::sin(2 * M_PI * 0.6 * t + 1.0) / 20.0);
                    z[i] += A * gu * std::polar(1.0, 2 * M_PI * (FC + 4850.3) * t + 0.4) + A * gl * std::polar(1.0, 2 * M_PI * (FC - 4849.6) * t + 2.1);
                }
            }
            return toF(z, 0.04, seed + 1);
        };
        auto widthOf = [&](const std::vector<std::complex<float>>& iq, bool stop, M mode) {
            if (!stop) setenv("VIBE_AMAUTO_NOSPUR", "1", 1); else unsetenv("VIBE_AMAUTO_NOSPUR");
            const AmRun r = runAmAuto(iq, mode, FC, 14000);
            unsetenv("VIBE_AMAUTO_NOSPUR");
            return std::make_pair(median(r.widths, 12), *std::max_element(r.widths.begin() + 20, r.widths.end()));
        };
        const auto sp = make(true, false, 501), clean = make(false, false, 501), tone = make(false, true, 503);
        const auto a0 = widthOf(sp, false, M::SAM), a1 = widthOf(sp, true, M::SAM);
        const auto e0 = widthOf(sp, false, M::AM), e1 = widthOf(sp, true, M::AM);
        const auto c0 = widthOf(clean, false, M::SAM), c1 = widthOf(clean, true, M::SAM);
        const auto t0 = widthOf(tone, false, M::SAM), t1 = widthOf(tone, true, M::SAM);
        std::printf("   ±4.85 kHz spurs, swinging: SAM %.2f → %.2f kHz (widest after 20 s %.2f → %.2f) · AM %.2f → %.2f\n",
                    a0.first / 1000, a1.first / 1000, a0.second / 1000, a1.second / 1000, e0.first / 1000, e1.first / 1000);
        std::printf("   no spurs: SAM %.2f → %.2f kHz · a programme tone at 2.67 kHz: %.2f → %.2f kHz\n",
                    c0.first / 1000, c1.first / 1000, t0.first / 1000, t1.first / 1000);
        ok(a0.first >= 5000, "without the spur stop AUTO is carried past the spurs (≥ 5 kHz — the fault on the night)");
        ok(a1.first == 4500 && a1.second <= 4500, "SAM with the spur stop: 4.5 kHz (median after 12 s), never wider after 20 s");
        ok(e1.first <= 4500, "AM (envelope): the same wall");
        ok(c1.first == c0.first && c1.second == c0.second, "no spurs: the width is exactly what it was");
        ok(t1.first == t0.first && t1.second == t0.second, "a tone IN the programme (coherent mirror) is never a spur: unchanged");
    }
    /* ★★ b102 A LINE THE CUT CANNOT GET UNDER IS NO WALL (Stuart 12-05, 1368 kHz at night: the treble gone for 24 s,
     *  "underwater"). The station's own ±2.39 kHz pair, its mirror phase scrambled by skywave, counted as a spur pair; its
     *  wall asked for 2.0 kHz, AUTO's floor is 2.5, so the edge snapped to 2.5 kHz — above the line, which stayed in the
     *  audio, and every bit of treble gone. Here: the same spur shape as above (each side its own level swing and phase,
     *  no part of the modulation) at ±2.39 kHz on a broadcast with audio to 7 kHz. The width must be exactly what it is
     *  with the spur stop off, and never the 2.5 kHz floor. */
    {
        const double secs = 40;
        std::vector<std::complex<double>> z((size_t)(secs * FS), {0, 0});
        addAm(z, programme(secs, 531, 7000), FC, 1.0, 0.3);
        const double A = std::pow(10.0, -25.0 / 20.0) * 2.0;
        for (size_t i = 0; i < z.size(); ++i) {
            const double t = i / FS;
            const double gu = std::pow(10.0, 8.0 * std::sin(2 * M_PI * 0.15 * t) / 20.0), gl = std::pow(10.0, 6.0 * std::sin(2 * M_PI * 0.6 * t + 1.0) / 20.0);
            z[i] += A * gu * std::polar(1.0, 2 * M_PI * (FC + 2390.3) * t + 0.4) + A * gl * std::polar(1.0, 2 * M_PI * (FC - 2389.6) * t + 2.1);
        }
        const auto iq = toF(z, 0.01, 532);
        auto widths = [&](bool stop) {
            if (!stop) setenv("VIBE_AMAUTO_NOSPUR", "1", 1); else unsetenv("VIBE_AMAUTO_NOSPUR");
            const AmRun r = runAmAuto(iq, M::SAM, FC, 14000);
            unsetenv("VIBE_AMAUTO_NOSPUR");
            return std::make_pair(median(r.widths, 12), *std::min_element(r.widths.begin() + 12, r.widths.end()));
        };
        const auto off = widths(false), on = widths(true);
        std::printf("   ±2.39 kHz line pair (under AUTO's 2.5 kHz floor + guard): SAM median %.2f / narrowest %.2f kHz after 12 s "
                    "(spur stop off: %.2f / %.2f)\n", on.first / 1000, on.second / 1000, off.first / 1000, off.second / 1000);
        ok(on.first == off.first && on.second == off.second, "a line under AUTO's floor + guard is no wall: the width is exactly the spur-stop-off width");
        ok(on.second > 3000, "…never the 2.5 kHz floor (the 1368 fault: the edge snapped there and the line stayed in)");
    }
    /* ★★ b101 AN ADJACENT CHANNEL IS A WALL ON ITS OWN SIDE (Stuart 12-03, 549 kHz SAM at night beside Panjab Radio on 558,
     *  far stronger, its lower sideband down to ~553: AUTO sat at 5 kHz in the skirt, went to 3.3, back to 5 — "I'd cut the
     *  upper to 4.5"). Here: a weaker station with audio to 5 kHz, and 9 kHz above it a neighbour 10 dB stronger with
     *  audio to 5.25 kHz (its skirt down to +3.75 kHz), music-like, with pauses; the neighbour goes off air at 45 s.
     *  SAM: the upper edge stops at the trough and STAYS (through the neighbour's loud and quiet moments), the lower keeps
     *  the station's own width; widened again only once the neighbour has been gone for many seconds. */
    {
        const double secs = 110, offAt = 45;
        std::vector<std::complex<double>> z((size_t)(secs * FS), {0, 0});
        addAm(z, programme(secs, 611, 5000), FC, 1.0, 0.3);
        std::vector<std::complex<double>> nbr((size_t)(secs * FS), {0, 0});
        addAm(nbr, programme(secs, 612, 5250), FC + 9000, std::sqrt(10.0), 0.3);
        for (size_t i = 0; i < (size_t)(offAt * FS); ++i) z[i] += nbr[i];
        const auto iq = toF(z, 0.01, 613);
        auto edges = [&](M mode, bool on) {
            if (!on) setenv("VIBE_AMAUTO_NONBR", "1", 1); else unsetenv("VIBE_AMAUTO_NONBR");
            std::vector<std::pair<float, float>> e;
            RxPipeline::Callbacks cb; cb.ctx = nullptr; cb.audio = [](void*, const float*, int, int, int) {};
            RxPipeline p; p.setMeasureThread(false); p.start(FS, 1024, 20.0, 48000, cb);
            p.setAmAutoBandwidth(true); p.setTune(FC, mode, 14000);
            for (size_t i = 0; i < iq.size(); i += 4800) {
                p.feed(reinterpret_cast<const cf32*>(iq.data() + i), (int)std::min<size_t>(4800, iq.size() - i));
                if ((i / 4800) % 10 == 9) { const auto st = p.amSyncStatus(); e.emplace_back(st.edgeLoHz, st.edgeHiHz); }
            }
            p.stop(); unsetenv("VIBE_AMAUTO_NONBR");
            return e;
        };
        const auto off = edges(M::SAM, false), on = edges(M::SAM, true), am = edges(M::AM, true);
        auto at = [](const std::vector<std::pair<float, float>>& e, int s) { return e[(size_t)std::min<int>(s, (int)e.size() - 1)]; };
        int upMoves = 0; float upMin = 1e9f, upMax = 0, loMin = 1e9f;
        for (int t = 15; t < 44; ++t) { const auto a = at(on, t), b = at(on, t - 1); upMoves += a.second != b.second;
                                        upMin = std::min(upMin, a.second); upMax = std::max(upMax, a.second); loMin = std::min(loMin, a.first); }
        std::printf("   SAM, neighbour 9 kHz up, 10 dB stronger: without the wall %.2f / %.2f kHz at 30 s; with it lower %.2f / upper %.2f "
                    "(upper %.2f…%.2f over 15–44 s, %d moves); AM %.2f / %.2f\n", at(off, 30).first / 1000, at(off, 30).second / 1000,
                    at(on, 30).first / 1000, at(on, 30).second / 1000, upMin / 1000, upMax / 1000, upMoves, at(am, 30).first / 1000, at(am, 30).second / 1000);
        std::printf("   neighbour off air at 45 s: upper %.2f at 60 s, %.2f at 108 s (lower %.2f)\n", at(on, 60).second / 1000,
                    at(on, 108).second / 1000, at(on, 108).first / 1000);
        ok(at(off, 30).second >= 4500, "without the wall AUTO takes the upper edge into the neighbour's skirt (the fault)");
        ok(upMax <= 3750 && upMin >= 3000, "SAM with it: the upper edge stops before the skirt (3…3.75 kHz; the skirt starts at 3.75)");
        ok(upMoves <= 1, "…and holds there through the neighbour's modulation (≤ 1 move in 15–44 s)");
        ok(loMin >= std::min(at(off, 30).first, 7000.0f) - 250, "the lower edge keeps the station's own width (never under where it started)");
        ok(at(am, 30).first == at(am, 30).second && at(am, 30).second <= 3750, "AM (envelope): one symmetric cut, inside the wall");
        ok(at(on, 60).second <= 3750, "the neighbour gone 15 s: still held (a pause is not an exit)");
        ok(at(on, 108).second >= 4500, "gone for over a minute: the upper edge opens to the station's own width again");
    }
    /* ★★ b101 NEIGHBOURS ON BOTH SIDES (the MW raster at night): two stations 9 kHz either side, equal and 6 dB over the
     *  wanted one, mirror each other — the side-over-mirror test cannot see them, and with AUTO wide by default the edge
     *  would run into both skirts to the carriers' guard. findNeighbours_'s shape test (both sides rising toward a
     *  carrier) walls them: both edges inside the skirts (which start at 9 − 5.25 = 3.75 kHz) and steady. */
    {
        const double secs = 60;
        std::vector<std::complex<double>> z((size_t)(secs * FS), {0, 0});
        addAm(z, programme(secs, 621, 4500), FC, 1.0, 0.3);
        addAm(z, programme(secs, 622, 5250), FC + 9000, 2.0, 0.3);
        addAm(z, programme(secs, 623, 5250), FC - 9000, 2.0, 0.3);
        const auto iq = toF(z, 0.02, 624);
        auto run = [&](M mode, bool on) {
            if (!on) setenv("VIBE_AMAUTO_NONBR", "1", 1); else unsetenv("VIBE_AMAUTO_NONBR");
            std::vector<std::pair<float, float>> e;
            RxPipeline::Callbacks cb; cb.ctx = nullptr; cb.audio = [](void*, const float*, int, int, int) {};
            RxPipeline p; p.setMeasureThread(false); p.start(FS, 1024, 20.0, 48000, cb);
            p.setAmAutoBandwidth(true); p.setTune(FC, mode, 14000);
            for (size_t i = 0; i < iq.size(); i += 4800) {
                p.feed(reinterpret_cast<const cf32*>(iq.data() + i), (int)std::min<size_t>(4800, iq.size() - i));
                if ((i / 4800) % 10 == 9) { const auto st = p.amSyncStatus(); e.emplace_back(st.edgeLoHz, st.edgeHiHz); }
            }
            p.stop(); unsetenv("VIBE_AMAUTO_NONBR");
            float mx = 0, mn = 1e9f; int moves = 0;
            for (size_t t = 30; t < e.size(); ++t) { mx = std::max({ mx, e[t].first, e[t].second }); mn = std::min({ mn, e[t].first, e[t].second });
                                                     moves += e[t] != e[t - 1]; }
            return std::make_tuple(mn, mx, moves);
        };
        const auto off = run(M::SAM, false), sam = run(M::SAM, true), am = run(M::AM, true);
        std::printf("   neighbours 9 kHz BOTH sides, 6 dB up (30 s → 60 s): SAM without the wall %.2f…%.2f kHz; with it %.2f…%.2f "
                    "(%d moves); AM %.2f…%.2f (%d moves)\n", std::get<0>(off) / 1000, std::get<1>(off) / 1000, std::get<0>(sam) / 1000,
                    std::get<1>(sam) / 1000, std::get<2>(sam), std::get<0>(am) / 1000, std::get<1>(am) / 1000, std::get<2>(am));
        ok(std::get<1>(off) >= 6000, "without the wall the wide edge runs into both skirts (the risk this guards)");
        ok(std::get<1>(sam) <= 3750 && std::get<0>(sam) >= 3000 && std::get<2>(sam) <= 1, "SAM: both edges inside the skirts, steady");
        ok(std::get<1>(am) <= 3750 && std::get<0>(am) >= 3000 && std::get<2>(am) <= 1, "AM (envelope): the same");
    }
    /* ★★★ b101 THE DJ BETWEEN SONGS (Stuart 12-03: "I don't mind it narrowing on a DJ talking, it just needs to be less
     *  aggressive — if a song kept it at say 6K, a DJ shouldn't drop it to 2.5K, it should drop to maybe 3.5–4K, and only
     *  really if the signal is weak … A strong signal like BBC R5 should stay wide"; and "the DJ talking is where you hear
     *  [crosstalk] creeping in, and that's where the narrowing helps"). Music with audio to 6 kHz, then 30 s of talk
     *  (audio to 3 kHz), music, 45 s of talk, music:
     *    weak (~10 dB): the songs ~6 kHz, the talk 3.5–4 kHz, back with the next song (local15: 3.25–3.5 every link);
     *    strong (~30 dB): no move at all;
     *    weak-ish with a neighbour 9 kHz up at the station's own level, its skirt from 3.5 kHz (masked by the songs,
     *      heard in the talk): in the talk that side comes in to the skirt, under the 3.5 kHz talk floor.
     *  And a talk-only weak station comes in to ~3 kHz. */
    {
        struct DjRun { float musMin = 1e9f, musMax = 0, talkMin = 1e9f, talkMax = 0, upTalkMin = 1e9f, last = 0; int moves = 0; };
        auto run = [&](bool talkOnly, double noise, double nbr) {
            struct Seg { double secs, top; char k; } segs[] = { {60, 6000, 'M'}, {30, 3000, 'S'}, {45, 6000, 'M'}, {45, 3000, 'S'}, {40, 6000, 'M'} };
            std::vector<double> prog; std::string lab; unsigned seed = 700;
            for (auto& s : segs) { auto p = programme(s.secs, seed++, talkOnly ? 3000 : s.top); prog.insert(prog.end(), p.begin(), p.end());
                                   lab += std::string((size_t)s.secs, s.k); }
            std::vector<std::complex<double>> z(prog.size(), {0, 0});
            addAm(z, prog, FC, 1.0, 0.3);
            if (nbr > 0) addAm(z, programme(prog.size() / FS, 999, 5500), FC + 9000.3, nbr, 0.3);
            const auto iq = toF(z, noise, 77);
            std::vector<std::pair<float, float>> e;
            RxPipeline::Callbacks cb; cb.ctx = nullptr; cb.audio = [](void*, const float*, int, int, int) {};
            RxPipeline p; p.setMeasureThread(false); p.start(FS, 1024, 20.0, 48000, cb);
            p.setAmAutoBandwidth(true); p.setTune(FC, M::SAM, 14000);
            for (size_t i = 0; i < iq.size(); i += 4800) {
                p.feed(reinterpret_cast<const cf32*>(iq.data() + i), (int)std::min<size_t>(4800, iq.size() - i));
                if ((i / 4800) % 10 == 9) { const auto st = p.amSyncStatus(); e.emplace_back(st.edgeLoHz, st.edgeHiHz); }
            }
            p.stop();
            DjRun r;
            for (size_t t = 30; t < e.size() && t < lab.size(); ++t) {
                const float w = std::max(e[t].first, e[t].second);
                // the steady part of each segment: its last 10 s (the edge follows the programme, not ahead of it)
                const bool tail = t + 10 >= lab.size() || lab[t + 10] != lab[t];
                if (tail) {
                    if (lab[t] == 'M') { r.musMin = std::min(r.musMin, w); r.musMax = std::max(r.musMax, w); }
                    else { r.talkMin = std::min(r.talkMin, w); r.talkMax = std::max(r.talkMax, w); r.upTalkMin = std::min(r.upTalkMin, e[t].second); }
                }
                if (t >= 40) r.moves += e[t] != e[t - 1];
            }
            r.last = std::max(e.back().first, e.back().second);
            return r;
        };
        const DjRun weak = run(false, 0.25, 0), strong = run(false, 0.02, 0), xt = run(false, 0.1, 1.0), talk = run(true, 0.25, 0);
        std::printf("   DJ links, weak station: songs %.2f…%.2f kHz, talk %.2f…%.2f kHz, %d moves\n", weak.musMin / 1000, weak.musMax / 1000,
                    weak.talkMin / 1000, weak.talkMax / 1000, weak.moves);
        std::printf("   DJ links, strong station: songs %.2f…%.2f kHz, talk %.2f…%.2f kHz, %d moves\n", strong.musMin / 1000, strong.musMax / 1000,
                    strong.talkMin / 1000, strong.talkMax / 1000, strong.moves);
        std::printf("   DJ links + a neighbour 9 kHz up (heard in the talk): songs %.2f…%.2f, talk %.2f…%.2f, its side in talk %.2f kHz; talk-only weak station %.2f kHz\n",
                    xt.musMin / 1000, xt.musMax / 1000, xt.talkMin / 1000, xt.talkMax / 1000, xt.upTalkMin / 1000, talk.last / 1000);
        ok(weak.musMin >= 5500 && weak.talkMax <= 4000 && weak.talkMin >= 3500, "weak station: songs ~6 kHz, a DJ's talk 3.5–4 kHz (not 2.5), back with the songs");
        ok(weak.moves <= 8, "…two clean steps per link, no hunting (≤ 8 moves in 180 s)");
        ok(strong.moves == 0 && strong.musMin >= 8500, "a strong station stays wide through the talk (no move)");
        ok(xt.upTalkMin <= 3500 && xt.musMin >= 5000, "crosstalk heard in the talk: that side comes in to the neighbour's skirt; the songs open it again");
        ok(talk.last >= 3000 && talk.last <= 3500, "a talk-only weak station still comes in — to ~3 kHz, not 2.5");
    }
    /* ★★ b101 SANDWICHED (Stuart 12-03: "that station that had Panjab just above and another super strong one below it —
     *  the 2.5 really isolated it well"). Two stations 9 kHz either side mirror each other: the WHOSE-BAND test (the two
     *  sides' powers do not move together) walls them, at any level — equal to the wanted station, or 12 dB over it with
     *  audio to 6.5 kHz so their sidebands reach 2.5 kHz from it, where the walls go right down to AUTO's 2.5 kHz floor. */
    {
        auto run = [&](double lvl, double nbTop) {
            const double secs = 60;
            std::vector<std::complex<double>> z((size_t)(secs * FS), {0, 0});
            addAm(z, programme(secs, 631, 4500), FC, 1.0, 0.3);
            addAm(z, programme(secs, 632, nbTop), FC + 9000.7, lvl, 0.3);
            addAm(z, programme(secs, 633, nbTop), FC - 8999.6, lvl, 0.3);
            const AmRun r = runAmAuto(toF(z, 0.02, 634), M::SAM, FC, 14000);
            return std::make_pair(r.last.edgeLoHz, r.last.edgeHiHz);
        };
        const auto eq = run(1.0, 4500), sp = run(4.0, 6500);
        {   // ★ and HOLD there through songs and talk (Stuart: 549 between 540 and Panjab at 2.5 kHz was right, and held "even
            //   during a song" — the walls are not the talk rule's to open)
            const double secs = 120;
            std::vector<std::complex<double>> z((size_t)(secs * FS), {0, 0});
            auto prog = programme(60, 641, 6000), p2 = programme(60, 642, 3000); prog.insert(prog.end(), p2.begin(), p2.end());
            addAm(z, prog, FC, 1.0, 0.3);
            addAm(z, programme(secs, 643, 6500), FC + 9000.7, 4.0, 0.3);
            addAm(z, programme(secs, 644, 6500), FC - 8999.6, 4.0, 0.3);
            const AmRun r = runAmAuto(toF(z, 0.05, 645), M::SAM, FC, 14000);
            const float mx = *std::max_element(r.widths.begin() + 25, r.widths.end());
            std::printf("   sandwiched, songs then talk, 120 s: widest after 25 s %.2f kHz, %d changes after 25 s\n", mx / 1000, changes(r.widths, 25));
            ok(mx <= 2750 && changes(r.widths, 25) == 0, "sandwiched between two strong neighbours: 2.5 kHz and HELD through the songs and the talk");
        }
        std::printf("   neighbours both sides, SAME level as the station: %.2f / %.2f kHz; 12 dB up, audio to 6.5 kHz: %.2f / %.2f kHz\n",
                    eq.first / 1000, eq.second / 1000, sp.first / 1000, sp.second / 1000);
        ok(eq.first <= 4500 && eq.second <= 4500 && eq.first >= 3500, "same-level neighbours both sides: both edges inside their skirts (≤ 4.5 kHz)");
        ok(sp.first <= 2750 && sp.second <= 2750, "a far stronger pair whose sidebands reach 2.5 kHz: both edges to the 2.5 kHz floor");
    }
    /* ★★★ b101 WIDE BY DEFAULT on the REAL captures (Stuart 12-03: "try and keep the bandwidth as wide as possible to
     *  preserve audio fidelity"). ~/VibeSDR-test-audio (VIBE_TEST_AUDIO overrides), raw IQ from the RX888 via RAW IQ OUT:
     *    549 kHz SAM, 480 s — CNR5 (weak treble) with Panjab Radio on 558 far stronger. local15 hunted 2.5 ↔ 3.25 ↔ 5.25 kHz
     *      on CNR5's OWN treble (368 s of 480 at 2.5 kHz). Now: the upper edge sits just inside the neighbour (4.5 kHz) and
     *      STAYS for the whole recording; the lower (no skirt, 540's carrier at −9 kHz) never narrows on weak programme.
     *    630 kHz, 120 s — the ±4.83 kHz spur pair: every AM-family detector keeps them out (≤ 4.5 kHz) once found, never
     *      wider after. Not run (said so) where the captures are not on the machine. */
    {
        const char* env = std::getenv("VIBE_TEST_AUDIO"); const char* home = std::getenv("HOME");
        const std::string dir = env ? env : std::string(home ? home : "") + "/VibeSDR-test-audio";
        auto load = [](const std::string& path, double secs) {
            std::vector<std::complex<float>> z;
            FILE* f = std::fopen(path.c_str(), "rb"); if (!f) return z;
            std::vector<unsigned char> b((size_t)(2 * secs * FS));
            const size_t got = std::fread(b.data(), 2, b.size() / 2, f); std::fclose(f);
            z.resize(got);
            for (size_t i = 0; i < got; ++i) z[i] = { (b[2 * i] - 127.5f) / 128.f, (b[2 * i + 1] - 127.5f) / 128.f };
            return z;
        };
        auto edgesOf = [](const std::vector<std::complex<float>>& iq, M mode, double bw) {   // both edges once a second
            std::vector<std::pair<float, float>> e;
            RxPipeline::Callbacks cb; cb.ctx = nullptr; cb.audio = [](void*, const float*, int, int, int) {};
            RxPipeline p; p.setMeasureThread(false); p.start(FS, 1024, 20.0, 48000, cb);
            p.setAmAutoBandwidth(true); p.setTune(0.0, mode, bw);
            const int blk = 960;
            for (size_t i = 0; i < iq.size(); i += blk) {
                p.feed(reinterpret_cast<const cf32*>(iq.data() + i), (int)std::min<size_t>(blk, iq.size() - i));
                if ((i / blk) % 50 == 49) { const auto st = p.amSyncStatus(); e.emplace_back(st.edgeLoHz, st.edgeHiHz); }
            }
            p.stop();
            return e;
        };
        struct Tr { float mn = 1e9f, mx = 0; int moves = 0; };
        auto trace = [](const std::vector<std::pair<float, float>>& e, size_t from, bool upper) {
            Tr t; for (size_t i = from; i < e.size(); ++i) { const float v = upper ? e[i].second : e[i].first;
                t.mn = std::min(t.mn, v); t.mx = std::max(t.mx, v); if (i > from) t.moves += v != (upper ? e[i - 1].second : e[i - 1].first); }
            return t;
        };
        const auto a549 = load(dir + "/am-autobw-adjacent-549/mw_549000_48000.cu8", 480);
        if (a549.size() < (size_t)(400 * FS)) std::printf("   549 kHz capture: NOT RUN (not found under %s)\n", dir.c_str());
        else {
            const auto e = edgesOf(a549, M::SAM, 10000);          // Stuart's own: Lower 5 / Upper 5 kHz
            const Tr up = trace(e, 10, true), lo = trace(e, 10, false), upAll = trace(e, 0, true);
            std::printf("   549 kHz SAM, %zu s from 5/5 kHz: upper %.2f…%.2f kHz, %d moves (10 s → end; first 10 s %.2f…); "
                        "lower %.2f…%.2f kHz, %d moves\n", e.size(), up.mn / 1000, up.mx / 1000, up.moves, upAll.mx / 1000,
                        lo.mn / 1000, lo.mx / 1000, lo.moves);
            Tr upHead = trace(std::vector<std::pair<float, float>>(e.begin(), e.begin() + std::min<size_t>(220, e.size())), 10, true);
            std::printf("   549: upper over 10–220 s (CNR5 with treble) %.2f…%.2f kHz, %d moves\n", upHead.mn / 1000, upHead.mx / 1000, upHead.moves);
            ok(upHead.mn >= 4400.0f && upHead.mx <= 4500.0f && upHead.moves == 0,
               "549: the upper edge sits just inside Panjab's skirt — 4.4–4.5 kHz, steady, while CNR5 has treble (10–220 s)");
            ok(up.mx <= 4500.0f && up.mn >= 3000.0f, "549: …never past Panjab's wall; in CNR5's talk, with Panjab's crosstalk, ≥ 3 kHz");
            ok(lo.mn >= 3500.0f, "549: the lower edge never under 3.5 kHz on CNR5's own weak treble (local15: 2.5 kHz for 368 s)");
            ok(lo.mx <= 7750.0f, "549: …nor runs onto 540's carrier at −9 kHz (a whistle): ≤ 7.75 kHz");
            ok(lo.moves + up.moves <= 45, "549: no hunting — talk spells ≥ 15 s, the rest 100 Hz glide steps (≤ 45 in 470 s)");
            const auto ea = edgesOf(a549, M::AM, 14000);
            const Tr am = trace(ea, 10, true);
            std::printf("   549 kHz AM (envelope) from 7 kHz: %.2f…%.2f kHz, %d moves\n", am.mn / 1000, am.mx / 1000, am.moves);
            ok(am.mx <= 4500.0f && am.mn >= 3000.0f, "549 AM: one symmetric cut, never past the neighbour's wall (4.5 kHz)");
        }
        /* 540 kHz by day (Stuart 12-03 11:52: "a signal this weak should drop to say 3K" — local17 showed 7.5 kHz, walled
         *  only by 531/549's carriers): the programme barely over the noise (1.5–3.5 kHz p90 −1…−3 dB). From the listener's
         *  7 kHz it must come in to ~3 kHz promptly (≤ 15 s) and stay. */
        const auto a540 = load(dir + "/am-autobw-weak-540/mw_540000_48000.cu8", 240);
        if (a540.size() < (size_t)(200 * FS)) std::printf("   540 kHz capture: NOT RUN (not found under %s)\n", dir.c_str());
        else {
            const auto e = edgesOf(a540, M::SAM, 14000);
            const Tr up = trace(e, 15, true), lo = trace(e, 15, false);
            std::printf("   540 kHz SAM (weak, day) from 7 kHz: at 15 s %.2f / %.2f kHz; 15 s → end lower %.2f…%.2f, upper %.2f…%.2f, %d+%d moves\n",
                        e[14].first / 1000, e[14].second / 1000, lo.mn / 1000, lo.mx / 1000, up.mn / 1000, up.mx / 1000, lo.moves, up.moves);
            ok(lo.mx <= 3250 && up.mx <= 3250 && lo.mn >= 3000 && up.mn >= 3000 && lo.moves + up.moves == 0,
               "540: a station barely over the noise comes in to ~3 kHz within 15 s of the tune and stays (local17: 7.5 kHz)");
        }
        /* 6160 kHz just tuned (Stuart 12-03 12:44: "auto bandwidth still catching an edge spike" — 6165's carrier at +5 kHz on
         *  the 5 kHz edge; 12:47 "it widened up to 7.5K before dropping to 4.5K … it should've dropped without widening
         *  first"). The carrier walls the edge within 3 s of the tune (local19: 27 s), and no capture's edge ever goes
         *  wider on the way in than where it then settles: in the first 40 s it only ever comes IN. */
        // overshoot = in the first 40 s, a rise of more than 100 Hz above the narrowest so far that is then taken back by
        // more than 100 Hz (7.5 → 4.5 after opening); 100 Hz glide steps either way are not one
        auto noOvershoot = [](const std::vector<std::pair<float, float>>& e) {
            for (int sd = 0; sd < 2; ++sd) {
                float lo = 1e9f, peak = 0.0f;
                for (size_t t = 0; t < std::min<size_t>(40, e.size()); ++t) {
                    const float v = sd ? e[t].second : e[t].first;
                    if (peak > 0.0f && v < peak - 100.0f) return false;
                    if (v > lo + 100.0f) peak = std::max(peak, v);
                    lo = std::min(lo, v);
                    if (v <= lo) peak = 0.0f;
                }
            }
            return true;
        };
        const auto a6160 = load(dir + "/am-autobw-edge-6160/sw_6160000_48000.cu8", 210);
        if (a6160.size() < (size_t)(200 * FS)) std::printf("   6160 kHz capture: NOT RUN (not found under %s)\n", dir.c_str());
        else {
            for (double bw : { 10000.0, 14000.0 }) {
                const auto e = edgesOf(a6160, M::SAM, bw);
                size_t tw = 0; while (tw < e.size() && e[tw].second > 4500.0f) ++tw;   // the carrier 30 dB down: ~4.4 kHz (12th-order cut)
                std::printf("   6160 kHz SAM from %.0f kHz: upper walled (≤ 4.5) at %zu s; at 3 s %.2f/%.2f kHz\n", bw / 2000, tw + 1, e[2].first / 1000, e[2].second / 1000);
                ok(tw + 1 <= 3 && noOvershoot(e), "6160: 6165's carrier walls the edge within 3 s of the tune, and it never widens on the way in");
            }
        }
        if (a549.size() >= (size_t)(400 * FS)) ok(noOvershoot(edgesOf(a549, M::SAM, 10000)), "549: no widen-then-narrow on the way in (never wider on the way in than where it is at 60 s)");
        if (a540.size() >= (size_t)(200 * FS)) ok(noOvershoot(edgesOf(a540, M::SAM, 14000)), "540: no widen-then-narrow on the way in");
        /* ★★ 6130 kHz, Xizang RTV (Stuart 12-03 14:43–15:00): "4.3 is too wide here as there is a squeal", "it's saying 4.3 but the
         *  audio hasn't changed", "4.3 manually set is avoiding it too". AUTO's cut was an 8th-order Butterworth, far softer
         *  than the listener's own channel filter at the same label: the 5 kHz-raster carrier's whistle, measured in the
         *  audio. Now a 12th-order Chebyshev: AUTO's whistle as far down as the manual 4.3 kHz's; the edge 4.0–4.5; the
         *  filter applied = the edges reported; AUTO toggled off/on/on in one block changes nothing; switched on
         *  mid-listen from a manual ±5 kHz it walls within 3 s; a LARGE jump (amAutoNewStation) restarts it at ±5 kHz. */
        const auto a6130 = load(dir + "/am-autobw-6130-fine/sw_6130000_48000.cu8", 60);
        if (a6130.size() < (size_t)(55 * FS)) std::printf("   6130 kHz capture: NOT RUN (not found under %s)\n", dir.c_str());
        else {
            struct Out { double whistleDb; SyncAm::Status st; std::vector<std::pair<float, float>> e; };
            auto play = [&](double bw, bool aut, int togAt, int onAt, int jumpAt) {
                static std::vector<float> au; au.clear();
                RxPipeline::Callbacks cb; cb.ctx = nullptr; cb.audio = [](void*, const float* x, int n, int ch, int) { for (int i = 0; i < n; ++i) au.push_back(x[i * ch]); };
                RxPipeline p; p.setMeasureThread(false); p.start(FS, 1024, 20.0, 48000, cb);
                p.setAmAutoBandwidth(aut && onAt < 0); p.setTune(0.0, M::SAM, bw);
                Out o;
                for (size_t i = 0, blk = 0; i < a6130.size(); i += 960, ++blk) {
                    if ((int)blk == togAt) { p.setAmAutoBandwidth(false); p.setAmAutoBandwidth(true); p.setAmAutoBandwidth(false); p.setAmAutoBandwidth(true); }
                    if ((int)blk == onAt) p.setAmAutoBandwidth(true);
                    if ((int)blk == jumpAt) p.amAutoNewStation();
                    p.feed(reinterpret_cast<const cf32*>(a6130.data() + i), (int)std::min<size_t>(960, a6130.size() - i));
                    if (blk % 50 == 49) { const auto st = p.amSyncStatus(); o.e.emplace_back(st.edgeLoHz, st.edgeHiHz); }
                }
                o.st = p.amSyncStatus(); p.stop();
                std::vector<float> tail(au.end() - (size_t)(10 * 48000), au.end());
                auto pw = [&](double f0, double f1) { double s = 0; for (double f = f0; f <= f1; f += 10) { double re = 0, im = 0;
                    for (size_t i = 0; i < tail.size(); ++i) { re += tail[i] * std::cos(2 * M_PI * f * i / 48000.0); im += tail[i] * std::sin(2 * M_PI * f * i / 48000.0); }
                    s += re * re + im * im; } return s; };
                o.whistleDb = 10 * std::log10(pw(4980, 5030) / (pw(500, 3000) / 251.0 * 6.0) + 1e-30);
                return o;
            };
            const Out man5 = play(10000, false, -1, -1, -1), man43 = play(8600, false, -1, -1, -1), aut = play(14000, true, -1, -1, -1);
            const Out tog = play(14000, true, 1000, -1, -1), late = play(10000, true, -1, 1000, -1);
            std::printf("   6130 kHz SAM, the 5 kHz carrier's whistle vs the programme: manual 5.0 %+.1f dB, manual 4.3 %+.1f dB, AUTO (%.1f/%.1f kHz) %+.1f dB\n",
                        man5.whistleDb, man43.whistleDb, aut.st.edgeLoHz / 1000, aut.st.edgeHiHz / 1000, aut.whistleDb);
            ok(aut.whistleDb <= man43.whistleDb + 3.0 && aut.whistleDb < -25.0, "6130: AUTO's whistle as far down as the manual 4.3 kHz's (the cut means what the label says)");
            ok(aut.st.edgeLoHz >= 4000 && aut.st.edgeHiHz <= 4500 && aut.st.edgeHiHz >= 4000, "6130: AUTO's edges 4.0–4.5 kHz");
            ok(std::fabs(aut.st.appLoHz - aut.st.edgeLoHz) < 1 && std::fabs(aut.st.appHiHz - aut.st.edgeHiHz) < 1, "6130: the filter applied IS the edges reported");
            ok(tog.st.edgeHiHz == aut.st.edgeHiHz && std::fabs(tog.whistleDb - aut.whistleDb) < 1.0, "AUTO off/on/off/on in one block: the same edges, the same audio");
            size_t tw = 20; while (tw < late.e.size() && late.e[tw].second > 4500.0f) ++tw;
            std::printf("   AUTO switched on at 20 s from a manual ±5 kHz: walled at %zu s (%zu s after)\n", tw + 1, tw + 1 - 20);
            ok(tw + 1 - 20 <= 3, "AUTO switched on mid-listen with a carrier at the edge: walled within 3 s");
            /* a LARGE jump: the same pipeline, the width carried from a 3.8 kHz station, then amAutoNewStation */
            {
                RxPipeline::Callbacks cb; cb.ctx = nullptr; cb.audio = [](void*, const float*, int, int, int) {};
                RxPipeline p; p.setMeasureThread(false); p.start(FS, 1024, 20.0, 48000, cb);
                p.setAmAutoBandwidth(true); p.setTune(0.0, M::SAM, 7600);   // the listener's 3.8 kHz carried in
                std::vector<float> w;
                for (size_t i = 0, blk = 0; i < a6130.size(); i += 960, ++blk) {
                    if (blk == 50) p.amAutoNewStation();
                    p.feed(reinterpret_cast<const cf32*>(a6130.data() + i), (int)std::min<size_t>(960, a6130.size() - i));
                    if (blk % 50 == 49) w.push_back(p.amSyncStatus().edgeHiHz);
                }
                p.stop();
                std::printf("   a large jump onto 6130 from a 3.8 kHz station: %.1f kHz at 1 s, %.1f at 2 s, %.1f at 20 s\n", w[0] / 1000, w[1] / 1000, w[19] / 1000);
                ok(w[1] <= 5000 && w[19] >= 4000 && w[19] <= 4500, "a large jump starts afresh at ±5 kHz and settles to 6130's own 4.0–4.5 within 20 s");
            }
        }
        const auto a630 = load(dir + "/am-autobw-spikes-630/mw_630000_48000.cu8", 120);
        if (a630.size() < (size_t)(100 * FS)) std::printf("   630 kHz capture: NOT RUN (not found under %s)\n", dir.c_str());
        else {
            const struct { M m; double bw; const char* n; } ms[] = { { M::SAM, 14000, "SAM" }, { M::AM, 14000, "AM" },
                                                                     { M::SAM_U, 14000, "SAM-U" }, { M::SAM_L, 14000, "SAM-L" } };
            bool all = true;
            for (const auto& c : ms) {
                const auto e = edgesOf(a630, c.m, c.bw);
                const bool upper = c.m != M::SAM_L;
                const Tr t = trace(e, 20, upper);
                std::printf("   630 kHz %-5s from 7 kHz: %.2f…%.2f kHz (20 s → end), %d moves\n", c.n, t.mn / 1000, t.mx / 1000, t.moves);
                all = all && t.mx <= 4500.0f && t.mn >= 3500.0f;
            }
            ok(all, "630: the ±4.83 kHz spurs stay out on every detector — ≤ 4.5 kHz from 20 s to the end, never wider");
            ok(noOvershoot(edgesOf(a630, M::SAM, 14000)), "630: no widen-then-narrow on the way in");
        }
    }
    {   // retune keeps the width; AUTO off gives the listener's back
        const double secs = 40;
        std::vector<std::complex<double>> z((size_t)(secs * FS), {0, 0});
        addAm(z, programme(secs, 77, 4500), FC, 1.0, 0.3);
        const auto iq = toF(z, 0.08, 78);
        const AmRun r = runAmAuto(iq, M::SAM, FC, 14000, true, 300);   // retune at 30 s (AUTO has moved from 7 kHz by then)
        const float before = r.widths[28], after = r.widths[31];
        std::printf("   retune at 30 s: width %.2f → %.2f kHz\n", before / 1000, after / 1000);
        ok(before != 7000.0f && std::fabs(after - before) < 1.0f, "a retune keeps the width being played (no snap back to the listener's)");
        const AmRun o = runAmAuto(iq, M::SAM, FC, 14000, true, -1, 150);  // AUTO off at 15 s
        std::printf("   AUTO off at 15 s: edges %.0f / %.0f Hz, autoWide %d\n", o.last.edgeLoHz, o.last.edgeHiHz, o.last.autoWide);
        ok(!o.last.autoWide && o.last.edgeHiHz == 7000.0f, "AUTO off: the listener's own 7 kHz again (the chain is rebuilt)");
    }
    {   // noise only: no carrier, no lock — the width it started with, never anything wild
        std::vector<std::complex<double>> z((size_t)(15 * FS), {0, 0});
        const auto iq = toF(z, 0.05, 79);
        const AmRun r = runAmAuto(iq, M::SAM, FC, 14000);
        ok(r.last.edgeHiHz >= 2500 && r.last.edgeHiHz <= 9000, "noise only: inside 2.5…9 kHz");
    }
    std::printf("── retune and switch ──\n");
    {   // a retune clears every verdict: drive the class directly
        AutoPassband ap; ap.configure(AutoPassband::Kind::SSB, 12000, 4000);
        std::mt19937 rng(1); std::normal_distribution<float> G(0, 1);
        auto z = voice(12, 9, 300, 2700);
        // demodulated-audio stand-in at 12 kHz: real part, decimated by 4, plus noise
        std::vector<float> a; for (size_t i = 0; i < z.size(); i += 4) a.push_back((float)z[i].real() + 0.3f * G(rng));
        for (size_t i = 0; i < a.size(); i += 600) ap.process(a.data() + i, (int)std::min<size_t>(600, a.size() - i));
        const bool cutBefore = ap.status().cut;
        ap.retune();
        ok(cutBefore && !ap.status().cut && ap.status().hiHz == 4000.0f, "AutoPassband: a retune puts the listener's passband back at once");
    }
    {   // ★★★ b101 a decoder reads this audio (setKeep 300–2700): AUTO never cuts inside it (Stuart 12-02 — SSB AUTO cut a
        //     weak WEFAX chart's 2175–2275 Hz phasing to 2000 Hz). Speech that stops at 1800 Hz: without the keep AUTO
        //     narrows below 2700; with it the top stays ≥ 2700 and the bottom ≤ 300, both from the start and switched on
        //     after a cut.
        auto run = [&](int keepMode) {   // 0 never, 1 from the start, 2 switched on half way
            AutoPassband ap; ap.configure(AutoPassband::Kind::SSB, 12000, 4000);
            if (keepMode == 1) ap.setKeep(300, 2700);
            std::mt19937 rng(3); std::normal_distribution<float> G(0, 1);
            auto z = voice(20, 13, 400, 1800);
            std::vector<float> a; for (size_t i = 0; i < z.size(); i += 4) a.push_back((float)z[i].real() + 0.3f * G(rng));
            float minHi = 1e9f, maxLo = 0;
            for (size_t i = 0; i < a.size(); i += 600) {
                if (keepMode == 2 && i >= a.size() / 2 && i < a.size() / 2 + 600) ap.setKeep(300, 2700);
                ap.process(a.data() + i, (int)std::min<size_t>(600, a.size() - i));
                const auto st = ap.status();
                if ((keepMode != 2 || i >= a.size() / 2) && st.cut) { minHi = std::min(minHi, st.hiHz); maxLo = std::max(maxLo, st.loHz); }
            }
            return std::make_pair(minHi, maxLo);
        };
        const auto n0 = run(0), n1 = run(1), n2 = run(2);
        std::printf("   speech to 1.8 kHz: AUTO's narrowest top %.0f Hz alone, %.0f Hz with the keep, %.0f Hz keep switched on after a cut\n",
                    n0.first, n1.first, n2.first);
        ok(n0.first < 2600, "without a decoder AUTO does narrow this speech (the test means something)");
        ok(n1.first >= 2699 && n1.second <= 300, "a decoder reading the audio: AUTO never cuts inside 300–2700 Hz");
        ok(n2.first >= 2699 && n2.second <= 300, "…and a cut already made is opened out at once when one attaches");
    }
    {   // OFF = the old pipeline, byte for byte
        auto z = voice(6, 21, 300, 2700);
        const auto iq = addNoise(shift(z, FC), 10, 2400.0, 8);
        Run off1 = runPipe(iq, M::SSB_USB, FC, 2700, false);
        // the same chain with auto never built is not reachable from outside; instead: OFF twice is identical, and
        // OFF differs from ON (so the switch is not a no-op)
        Run off2 = runPipe(iq, M::SSB_USB, FC, 2700, false), on = runPipe(iq, M::SSB_USB, FC, 2700, true);
        ok(off1.y == off2.y && off1.y != on.y, "switch OFF: deterministic, and the switch really changes the audio");
    }
    {   // cost
        auto z = voice(30, 41, 300, 2700);
        const auto iq = addNoise(shift(z, FC), 10, 2400.0, 9);
        auto cpu = [&](bool on, M m, double bw) {
            const auto t0 = std::chrono::steady_clock::now(); runPipe(iq, m, m == M::CW ? FC - 600 : FC, bw, on);
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() / 30.0 * 100.0; };
        std::printf("   cost, %% of one core in real time (48 kHz IQ in): USB %.3f → AUTO %.3f · CW %.3f → AUTO %.3f\n",
                    cpu(false, M::SSB_USB, 2700), cpu(true, M::SSB_USB, 2700), cpu(false, M::CW, 1200), cpu(true, M::CW, 1200));
    }
    std::printf("\n%d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
