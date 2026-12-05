// ★★ b101 AGC NEW — the hiss ease (vibedsp/hiss_ease.h), through the REAL RxPipeline where it matters (USB / AM / NFM /
//    WFM / CW demod, AGC, resampler, the display SNR meter) and on HissEase itself for the guard and the curve.
//
//   1. the curve and the shelf: targetDb's numbers, the RBJ shelf's response, HissShelf = HissEase's filter;
//   2. CLEAN = BIT-IDENTICAL: a strong pseudo-voice on USB and a strong AM tone programme — AGC New on vs off, every
//      sample equal; NFM (Voice: strong, so 0 dB; RAW: no family) / WFM / CW with it on: equal too;
//   3. WEAK = ENGAGED: the same voice deep in noise — the shelf settles at ≥ 5 dB of cut, the 2.5–4.5 kHz hiss falls
//      ≥ 3 dB and the 300–1000 Hz voice band moves < 1 dB;
//   4. NO PUMPING ON QSB: a weak voice fading ±8 dB at 0.15 Hz — the shelf never moves faster than its slew, never
//      reverses direction more than once a second, and its movement above 1 Hz is negligible;
//   5. NEVER ON DATA: weak RTTY (2125 / 2295 Hz, 45.45 Bd), a NAVTEX-style 1615 / 1785 pair, a WEFAX-style tone holding
//      2300 Hz with black runs at 1500, and a steady heterodyne — bypassed, bit-identical — and a decoder's hold drops
//      the shelf to 0 dB at once;
//   6. AM: weak music-like audio gets ≤ 5 dB, with 3 kHz content kept within 2.1 dB (curve D, Stuart 12-05);
//   7. the side info v2 round trip (vibe_nr_side.h), v1 frames still read;
//   8. NFM VOICE (Stuart 12-04 — RAW never): the pseudo-voice FM-modulated (±2.5 kHz, CTCSS) through the real NFM chain —
//      quieted = bit-identical, RAW = bit-identical even weak, the shelf graded by CNR (0 at 22, part at 18, the full 6 dB
//      at 12, the 2 kHz corner), the hiss down / the voice kept, no data verdict on the voice; an APRS-like AFSK train, a
//      DTMF string and a 1750 Hz tone burst bypassed within ~0.15 s and bit-identical after; a decoder's hold.
// ★ SILENT: everything is generated and measured in memory.
#include "vibedsp/vibedsp.h"
#include "vibe_nr_side.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <random>
#include <vector>

using namespace vibedsp;
using M = RxPipeline::Mode;
using C = std::complex<double>;
static int pass = 0, fail = 0;
static void ok(bool c, const char* what) { (c ? pass : fail)++; std::printf("   %s %s\n", c ? "ok  " : "FAIL", what); }
static const double FS = 48000.0, FC = 6000.0;

// ── a one-sided (already SSB) pseudo-voice: wandering pitch, two formants, syllables with pauses; mean power 1 ──
static std::vector<C> voice(double secs, unsigned seed) {
    std::mt19937 rng(seed); std::uniform_real_distribution<double> U(0, 1);
    const size_t n = (size_t)(secs * FS);
    std::vector<C> z(n);
    std::vector<double> ph(40, 0.0);
    double f0 = 120, f0T = 120, F1 = 600, F1T = 600, F2 = 1500, F2T = 1500, g = 0, gT = 1, nextSyl = 0, nextPitch = 0;
    for (size_t i = 0; i < n; ++i) {
        const double t = i / FS;
        if (t >= nextSyl) { const bool pause = U(rng) < 0.28; gT = pause ? 0 : 0.4 + 0.6 * U(rng);
                            F1T = 300 + 600 * U(rng); F2T = 900 + 1700 * U(rng);
                            nextSyl = t + (pause ? 0.15 + 0.35 * U(rng) : 0.12 + 0.18 * U(rng)); }
        if (t >= nextPitch) { f0T = 95 + 95 * U(rng); nextPitch = t + 0.08 + 0.2 * U(rng); }
        const double a = 1.0 / (0.03 * FS);
        g += (gT - g) * a; f0 += (f0T - f0) * a; F1 += (F1T - F1) * a; F2 += (F2T - F2) * a;
        C acc(0, 0);
        for (int h = 1; h <= 40; ++h) {
            const double f = f0 * h;
            ph[h - 1] += 2 * M_PI * f / FS;
            if (f < 250 || f > 2900) continue;
            const double r1 = 1 / (1 + std::pow((f - F1) / 180, 2)), r2 = 0.6 / (1 + std::pow((f - F2) / 250, 2));
            acc += (0.25 + r1 + r2) / std::sqrt((double)h) * std::polar(1.0, ph[h - 1]);
        }
        z[i] = g * acc;
    }
    double p = 0; for (auto& v : z) p += std::norm(v); p /= n;
    for (auto& v : z) v /= std::sqrt(p);
    return z;
}
/** Audio (one-sided) → IQ with the USB dial at FC, plus complex white noise of power `np` over the 48 kHz band. */
static std::vector<std::complex<float>> usbIq(const std::vector<C>& a, double amp, double np, unsigned seed, const std::vector<double>* env = nullptr) {
    std::mt19937 rng(seed); std::normal_distribution<double> N(0, std::sqrt(np / 2));
    std::vector<std::complex<float>> iq(a.size());
    for (size_t i = 0; i < a.size(); ++i) {
        const double e = env ? (*env)[i] : 1.0;
        const C v = amp * e * a[i] * std::polar(1.0, 2 * M_PI * FC * i / FS) + C(N(rng), N(rng));
        iq[i] = { (float)v.real(), (float)v.imag() };
    }
    return iq;
}
struct Run { std::vector<float> y; std::vector<float> g; std::vector<float> snr; std::vector<float> corner; };
static Run runPipe(const std::vector<std::complex<float>>& iq, M mode, double off, double bw, bool hiss, bool hold = false,
                   bool nfmVoice = true, bool perSample = false) {
    Run r;
    struct Ctx { Run* r; RxPipeline* p; bool perSample; } ctx{ &r, nullptr, perSample };
    RxPipeline::Callbacks cb; cb.ctx = &ctx;
    cb.audio = [](void* c, const float* pcm, int frames, int ch, int) {
        auto* k = (Ctx*)c;
        for (int i = 0; i < frames; ++i) k->r->y.push_back(ch == 2 ? 0.5f * (pcm[2 * i] + pcm[2 * i + 1]) : pcm[i]);
        if (k->perSample) for (int i = 0; i < frames; ++i) k->r->g.push_back(k->p->hissEaseDb());
        else k->r->g.push_back(k->p->hissEaseDb());
        k->r->snr.push_back(k->p->snrPkDb()); k->r->corner.push_back(k->p->hissEaseCornerHz());
    };
    RxPipeline p; p.setMeasureThread(false); ctx.p = &p;
    p.start(FS, 1024, 20.0, 48000, cb);
    p.setHissEase(hiss); p.setHissEaseHold(hold); p.setNfmVoice(nfmVoice);
    p.setTune(off, mode, bw);
    for (size_t i = 0; i < iq.size(); i += 960)
        p.feed(reinterpret_cast<const cf32*>(iq.data() + i), (int)std::min<size_t>(960, iq.size() - i));
    p.stop();
    return r;
}
/** Mean power (dB) of x[from..to) in [lo, hi) Hz, 2048-point Hann frames. */
static double bandDb(const std::vector<float>& x, double fromS, double toS, double lo, double hi) {
    const int N = 2048; std::vector<cf32> in(N), out(N); ComplexFFT f(N);
    double acc = 0; int n = 0;
    for (size_t s = (size_t)(fromS * FS); s + N <= std::min(x.size(), (size_t)(toS * FS)); s += N) {
        for (int i = 0; i < N; ++i) in[i] = cf32(x[s + i] * (float)(0.5 - 0.5 * std::cos(2 * M_PI * i / N)), 0);
        f.forward(in.data(), out.data());
        for (int k = (int)(lo * N / FS); k < (int)(hi * N / FS); ++k) { acc += std::norm(out[k]); ++n; }
    }
    return 10 * std::log10(acc / std::max(1, n) + 1e-30);
}

int main() {
    std::printf("── 1. the curve and the shelf ──\n");
    {
        using F = HissEase::Family;
        ok(HissEase::targetDb(F::Voice, 30) == 0 && HissEase::targetDb(F::Voice, 24) == 0, "voice: 0 dB at and above 24 dB");
        ok(std::fabs(HissEase::targetDb(F::Voice, 17) + 4.0f) < 0.01f, "voice: -4 dB half way (17 dB)");
        ok(HissEase::targetDb(F::Voice, 10) == -8 && HissEase::targetDb(F::Voice, -5) == -8, "voice: -8 dB at and below 10 dB");
        ok(HissEase::targetDb(F::Music, 50) == 0 && HissEase::targetDb(F::Music, 38) == -5.0f, "music: 0 at 50, -5 at 38 (carrier SNR; Stuart 12-05, curve D — Caroline 648)");
        ok(HissEase::targetDb(F::Off, -20) == 0 && HissEase::targetDb(F::Voice, NAN) == 0, "no family / no SNR: 0 dB");
        const float r500 = HissEase::shelfResponseDb(FS, 2000, -8, 500), r1k = HissEase::shelfResponseDb(FS, 2000, -8, 1000),
                    r2k = HissEase::shelfResponseDb(FS, 2000, -8, 2000), r4k = HissEase::shelfResponseDb(FS, 2000, -8, 4000);
        std::printf("      voice shelf at -8 dB: 500 Hz %.2f, 1 kHz %.2f, 2 kHz %.2f, 4 kHz %.2f dB\n", r500, r1k, r2k, r4k);
        ok(r500 > -0.5f && r1k > -1.6f && std::fabs(r2k + 4) < 0.3f && r4k < -6.5f, "voice shelf: voice band kept, half at 2 kHz, the hiss down");
        const float m2k = HissEase::shelfResponseDb(FS, 3300, -5.0f, 2000), m3k = HissEase::shelfResponseDb(FS, 3300, -5.0f, 3000);
        std::printf("      music shelf at -5 dB: 2 kHz %.2f, 3 kHz %.2f dB\n", m2k, m3k);
        ok(m2k > -1.0f && m3k > -2.1f, "music shelf: the presence region (2–3 kHz) within 2.1 dB (curve D: 3 kHz −2.03)");
        // HissShelf = HissEase's filter at the same gain
        HissEase e; e.setFamily(F::Voice); HissShelf s;
        std::mt19937 rng(3); std::normal_distribution<float> N(0, 0.1f);
        std::vector<float> a(48000); for (auto& v : a) v = N(rng);
        std::vector<float> b = a;
        HissShelf s2; s2.apply(a.data(), (int)a.size(), FS, -6.0f, 2000.0f);
        double b2[3], a2[3]; HissEase::designShelf(FS, 2000.0f, -6.0f, b2, a2);
        double z1 = 0, z2 = 0; double maxd = 0;
        for (size_t i = 0; i < b.size(); ++i) { const double x = b[i], y = b2[0] * x + z1; z1 = b2[1] * x - a2[1] * y + z2; z2 = b2[2] * x - a2[2] * y; maxd = std::max(maxd, std::fabs((double)(float)y - a[i])); }
        ok(maxd < 1e-6, "HissShelf is the RBJ shelf (the clients' reference)");
        std::vector<float> c = b; s.apply(c.data(), (int)c.size(), FS, 0.0f, 2000.0f);
        ok(c == b, "HissShelf at 0 dB: untouched");
    }

    std::printf("── 2. clean = bit-identical ──\n");
    const auto v = voice(20, 7);
    {
        const auto iq = usbIq(v, 0.05, 1e-7, 1);     // strong: ~50 dB over the floor
        const Run off = runPipe(iq, M::SSB_USB, FC, 2800, false), on = runPipe(iq, M::SSB_USB, FC, 2800, true);
        float sMin = 99; for (size_t i = 50; i < on.snr.size(); ++i) if (std::isfinite(on.snr[i])) sMin = std::min(sMin, on.snr[i]);
        std::printf("      strong USB: display SNR ≥ %.1f dB\n", sMin);
        ok(off.y.size() == on.y.size() && off.y == on.y, "strong USB voice: AGC New = AGC Old, every sample");
        for (M m : { M::NFM, M::WFM, M::CW }) {
            const double bw = m == M::WFM ? 180000 : (m == M::NFM ? 12000 : 500);
            const Run a = runPipe(iq, m, FC, bw, false), b = runPipe(iq, m, FC, bw, true);
            ok(a.y == b.y, m == M::NFM ? "NFM Voice, a strong carrier: identical" : m == M::WFM ? "WFM: identical" : "CW: identical");
        }
        // strong AM: a carrier with a tone programme
        std::vector<std::complex<float>> am(v.size());
        std::mt19937 rng(5); std::normal_distribution<double> N(0, std::sqrt(1e-7 / 2));
        for (size_t i = 0; i < am.size(); ++i) {
            const double t = i / FS, prog = 0.3 * std::sin(2 * M_PI * 440 * t) + 0.2 * std::sin(2 * M_PI * 2500 * t) + 0.1 * std::sin(2 * M_PI * 4100 * t);
            const C z = 0.05 * (1 + prog) * std::polar(1.0, 2 * M_PI * FC * t) + C(N(rng), N(rng));
            am[i] = { (float)z.real(), (float)z.imag() };
        }
        ok(runPipe(am, M::AM, FC, 9000, false).y == runPipe(am, M::AM, FC, 9000, true).y, "strong AM programme: identical");
        ok(runPipe(am, M::SAM, FC, 9000, false).y == runPipe(am, M::SAM, FC, 9000, true).y, "strong SAM programme: identical");
    }

    std::printf("── 3. weak = engaged ──\n");
    {
        const auto iq = usbIq(v, 0.05, 0.05 * 0.05 * 5.0, 2);   // the voice ~7 dB under the noise over 48 kHz
        const Run off = runPipe(iq, M::SSB_USB, FC, 2800, false), on = runPipe(iq, M::SSB_USB, FC, 2800, true);
        float gEnd = on.g.back(), sMed;
        { std::vector<float> s; for (size_t i = on.snr.size() / 2; i < on.snr.size(); ++i) if (std::isfinite(on.snr[i])) s.push_back(on.snr[i]);
          std::sort(s.begin(), s.end()); sMed = s.empty() ? NAN : s[s.size() / 2]; }
        const double hissOff = bandDb(off.y, 10, 20, 2500, 2800), hissOn = bandDb(on.y, 10, 20, 2500, 2800);
        const double vOff = bandDb(off.y, 10, 20, 300, 1000), vOn = bandDb(on.y, 10, 20, 300, 1000);
        std::printf("      weak USB: display SNR %.1f dB, shelf %.2f dB; 2.5–2.8 kHz %.1f → %.1f dB, 0.3–1 kHz %.1f → %.1f dB\n",
                    sMed, gEnd, hissOff, hissOn, vOff, vOn);
        ok(gEnd <= -5.0f, "the shelf settles at ≥ 5 dB of cut");
        ok(hissOff - hissOn >= 3.0, "the top of the passband (the hiss) falls ≥ 3 dB");
        ok(std::fabs(vOff - vOn) < 1.0, "the voice band moves < 1 dB");
        // and the hold: the same, with a decoder running → bit-identical
        ok(runPipe(iq, M::SSB_USB, FC, 2800, true, true).y == off.y, "a decoder on the receiver (hold): bit-identical");
    }

    std::printf("── 4. no pumping on QSB ──\n");
    {
        std::vector<double> env(v.size());
        for (size_t i = 0; i < env.size(); ++i) env[i] = std::pow(10.0, 8.0 * std::sin(2 * M_PI * 0.15 * i / FS) / 20.0);
        const auto iq = usbIq(v, 0.05, 0.05 * 0.05 * 1.5, 3, &env);
        const Run on = runPipe(iq, M::SSB_USB, FC, 2800, true);
        // per-callback gains; the callbacks are 20 ms of audio
        double maxStep = 0; int rev = 0; int lastDir = 0; float gMin = 0, gMax = -99;
        for (size_t i = 1; i < on.g.size(); ++i) {
            const double d = on.g[i] - on.g[i - 1];
            maxStep = std::max(maxStep, std::fabs(d));
            const int dir = d > 1e-4 ? 1 : d < -1e-4 ? -1 : 0;
            if (dir && lastDir && dir != lastDir) ++rev;
            if (dir) lastDir = dir;
            gMin = std::min(gMin, on.g[i]); gMax = std::max(gMax, on.g[i]);
        }
        const double secs = v.size() / FS;
        std::printf("      QSB ±8 dB at 0.15 Hz: shelf %.1f … %.1f dB, largest 20 ms step %.3f dB, %d reversals in %.0f s\n",
                    gMin, gMax, maxStep, rev, secs);
        ok(gMin < -1.0f, "the shelf follows the fade");
        ok(maxStep <= 16.0 * 0.0215 + 1e-3, "never faster than its slew (16 dB/s releasing, 8 cutting)");
        ok(rev <= secs, "at most one reversal a second — no flutter");
    }

    std::printf("── 5. never on data ──\n");
    {
        const double secs = 25;
        const size_t n = (size_t)(secs * FS);
        auto fsk = [&](double f1, double f2, double baud, unsigned seed) {
            std::mt19937 rng(seed); std::vector<C> a(n); double ph = 0; bool mark = true; size_t next = 0;
            for (size_t i = 0; i < n; ++i) {
                if (i >= next) { mark = rng() & 1; next = i + (size_t)(FS / baud); }
                ph += 2 * M_PI * (mark ? f1 : f2) / FS; a[i] = std::polar(1.0, ph);
            }
            return a;
        };
        auto fax = [&]() {   // a chart line: white 2300 with black runs at 1500 (a random 15 % of each 0.5 s line)
            std::mt19937 rng(9); std::uniform_real_distribution<double> U(0, 1); std::vector<C> a(n); double ph = 0;
            for (size_t i = 0; i < n; ++i) {
                const double lp = std::fmod(i / FS, 0.5) / 0.5; const double ln = std::floor(i / FS / 0.5);
                const bool black = std::fmod(lp * 7.3 + ln * 0.37, 1.0) < 0.15 || U(rng) < 0.002;
                ph += 2 * M_PI * (black ? 1500 : 2300) / FS; a[i] = std::polar(1.0, ph);
            }
            return a;
        };
        auto het = [&]() {   // a voice with a steady 1688 Hz heterodyne under it
            std::vector<C> a = voice(secs, 11); for (size_t i = 0; i < n; ++i) a[i] += 0.5 * std::polar(1.0, 2 * M_PI * 1688 * i / FS); return a;
        };
        struct T { const char* name; std::vector<C> a; } ts[] = {
            { "RTTY 2125 / 2295 Hz, 45.45 Bd", fsk(2125, 2295, 45.45, 1) },
            { "NAVTEX-style 1615 / 1785 Hz, 100 Bd", fsk(1615, 1785, 100, 2) },
            { "WEFAX-style white 2300 / black 1500", fax() },
            { "a voice with a steady heterodyne", het() },
        };
        for (auto& t : ts) {
            const auto iq = usbIq(t.a, 0.05, 0.05 * 0.05 * 6.0, 4);
            const Run off = runPipe(iq, M::SSB_USB, FC, 3000, false), on = runPipe(iq, M::SSB_USB, FC, 3000, true);
            float sMed; { std::vector<float> s; for (float x : on.snr) if (std::isfinite(x)) s.push_back(x); std::sort(s.begin(), s.end()); sMed = s.empty() ? NAN : s[s.size() / 2]; }
            char w[160]; std::snprintf(w, sizeof w, "%s (display SNR %.1f dB — the curve alone would cut %.1f dB): bit-identical",
                                       t.name, sMed, HissEase::targetDb(HissEase::Family::Voice, sMed));
            ok(off.y == on.y, w);
        }
        // a decoder's hold mid-cut: 0 dB at once
        HissEase e; e.setFamily(HissEase::Family::Voice);
        std::vector<float> x(960, 0.0f); std::mt19937 rng(1); std::normal_distribution<float> N(0, 0.1f);
        for (int b = 0; b < 600; ++b) { for (auto& s : x) s = N(rng); e.setSnrDb(5); e.process(x.data(), 960, true); }
        const float before = e.gainDb();
        e.setHold(true); for (auto& s : x) s = N(rng); std::vector<float> y = x; e.process(y.data(), 960, true);
        ok(before <= -7.9f && e.gainDb() == 0.0f && y == x, "noise at 5 dB: -8 dB; a decoder starts: 0 dB and untouched in the same block");
    }

    std::printf("── 6. AM: modest, the top end kept ──\n");
    {
        HissEase e; e.setFamily(HissEase::Family::Music);
        std::vector<float> x(960, 0.0f); std::mt19937 rng(2); std::normal_distribution<float> N(0, 0.1f);
        for (int b = 0; b < 1000; ++b) { for (auto& s : x) s = N(rng); e.setSnrDb(15); e.process(x.data(), 960, true); }
        std::printf("      very weak AM (15 dB carrier SNR): shelf %.2f dB at %.0f Hz; 3 kHz %.2f dB, 5 kHz %.2f dB\n", e.gainDb(), e.cornerHz(),
                    HissEase::shelfResponseDb(FS, e.cornerHz(), e.gainDb(), 3000), HissEase::shelfResponseDb(FS, e.cornerHz(), e.gainDb(), 5000));
        ok(e.gainDb() >= -5.0f && e.gainDb() <= -4.9f, "the AM family's cut stops at 5 dB");
        ok(HissEase::shelfResponseDb(FS, e.cornerHz(), e.gainDb(), 3000) > -2.1f, "3 kHz kept within 2.1 dB even then");
        HissEase f; f.setFamily(HissEase::Family::Music);
        for (int b = 0; b < 1000; ++b) { for (auto& s : x) s = N(rng); std::vector<float> y = x; f.setSnrDb(52); f.process(y.data(), 960, true); if (y != x) { f.setSnrDb(NAN); break; } }
        ok(f.gainDb() == 0.0f, "AM at 52 dB carrier SNR: never touched (strong SW; curve D starts at 50)");
    }

    std::printf("── 7. the side info v2 ──\n");
    {
        using namespace vibe::nrside;
        Side s; s.gainDb = 12.5f; s.carrierDb = NAN; s.snrDb = 8.25f; s.flags = kMono | kServerHiss; s.hissDb = -6.37f; s.hissHz = 2000.0f;
        uint8_t w[kSideLen]; pack(s, w); Side r;
        ok(unpack(w, kSideLen, r) && std::fabs(r.hissDb + 6.37f) < 0.006f && r.hissHz == 2000.0f && r.flags == (kMono | kServerHiss) && w[7] == 2,
           "v2: the shelf and its corner round-trip; version 2");
        Side r1; ok(unpack(w, 8, r1) && r1.hissDb == 0.0f && r1.hissHz == 0.0f && std::fabs(r1.snrDb - 8.25f) < 0.006f, "a v1 block (8 bytes): no shelf, the rest as before");
        Side pos; pos.hissDb = 3.0f; uint8_t w2[kSideLen]; pack(pos, w2); Side r2; unpack(w2, kSideLen, r2);
        ok(r2.hissDb == 0.0f, "a shelf is never a boost (clamped ≤ 0)");
    }

    std::printf("── 8. NFM VOICE ──\n");
    {
        // the pseudo-voice as a handset sends it: partial 750 µs pre-emphasis, 6 dB into the clipper at ±1 = the deviation
        auto speechMod = [](const std::vector<C>& z) {
            std::vector<double> e(z.size()); double prev = 0, pk = 1e-9;
            for (size_t i = 0; i < z.size(); ++i) { const double a = z[i].real(); e[i] = a + (750e-6 * FS) * (a - prev) * 0.3; prev = a; pk = std::max(pk, std::fabs(e[i])); }
            for (auto& x : e) x = std::clamp(x / pk * 2.0, -1.0, 1.0) * 0.9;
            return e;
        };
        // FM at ±2.5 kHz with an 88.5 Hz CTCSS at 10 %, the dial at FC, white noise at `cnr` over 12.5 kHz (carrier power 1)
        auto fmIq = [](const std::vector<double>& m, double cnr, unsigned seed) {
            std::mt19937 rng(seed); std::normal_distribution<double> N(0, std::sqrt(std::pow(10.0, -cnr / 10.0) * FS / 12500.0 / 2));
            std::vector<std::complex<float>> iq(m.size()); double ph = 0;
            for (size_t i = 0; i < m.size(); ++i) {
                ph += 2 * M_PI * (FC + 2500.0 * (m[i] + 0.1 * std::sin(2 * M_PI * 88.5 * i / FS))) / FS;
                const C v = std::polar(1.0, ph) + C(N(rng), N(rng)); iq[i] = { (float)v.real(), (float)v.imag() };
            }
            return iq;
        };
        const auto sp = speechMod(voice(20, 21));
        const double BW = 12500;
        {
            const auto iq = fmIq(sp, 35, 1);
            const Run off = runPipe(iq, M::NFM, FC, BW, false), on = runPipe(iq, M::NFM, FC, BW, true);
            ok(off.y == on.y && on.corner.back() == 2000.0f, "quieted NFM Voice (CNR 35): bit-identical (the 2 kHz corner reported, 0 dB)");
        }
        {
            const auto iq = fmIq(sp, 12, 2);
            ok(runPipe(iq, M::NFM, FC, BW, false, false, false).y == runPipe(iq, M::NFM, FC, BW, true, false, false).y &&
               runPipe(iq, M::NFM, FC, BW, true, false, false).corner.back() == 0.0f,
               "NFM RAW, weak (CNR 12): bit-identical, no family (Stuart: RAW stays exact for the decoders)");
            ok(runPipe(iq, M::NFM, FC, BW, true, true).y == runPipe(iq, M::NFM, FC, BW, false).y, "NFM Voice with a decoder's hold: bit-identical");
        }
        float gAt[3]; const double cnrs[3] = { 22, 18, 12 };
        for (int k = 0; k < 3; ++k) {
            const auto iq = fmIq(sp, cnrs[k], 3 + k);
            const Run off = runPipe(iq, M::NFM, FC, BW, false), on = runPipe(iq, M::NFM, FC, BW, true);
            float gMax = -99; for (size_t i = on.g.size() / 2; i < on.g.size(); ++i) gMax = std::max(gMax, on.g[i]);   // the shallowest
            gAt[k] = on.g.back();
            std::printf("      CNR %2.0f: shelf %.2f dB (shallowest in the 2nd half %.2f); 2–3 kHz %+.2f dB, 0.3–1 kHz %+.2f dB\n", cnrs[k], gAt[k], gMax,
                        bandDb(on.y, 10, 20, 2000, 3000) - bandDb(off.y, 10, 20, 2000, 3000), bandDb(on.y, 10, 20, 300, 1000) - bandDb(off.y, 10, 20, 300, 1000));
            if (k == 0) ok(off.y == on.y, "CNR 22: still bit-identical (inside the deadband of 0 dB)");
            if (k == 1) ok(gAt[k] <= -2.0f && gAt[k] >= -5.0f, "CNR 18: part of the cut (2–5 dB)");
            if (k == 2) {
                ok(gAt[k] <= -5.9f, "CNR 12: the full 6 dB");
                ok(gMax <= -5.9f, "…held all through the second half — no data verdict on the voice");
                ok(bandDb(off.y, 10, 20, 2000, 3000) - bandDb(on.y, 10, 20, 2000, 3000) >= 3.0, "the 2–3 kHz hiss falls ≥ 3 dB");
                ok(std::fabs(bandDb(on.y, 10, 20, 300, 1000) - bandDb(off.y, 10, 20, 300, 1000)) < 0.5, "the 300 Hz–1 kHz voice moves < 0.5 dB");
            }
        }
        // data bursts at CNR 14 after 8 s of carrier (the shelf engaged by then): AFSK, DTMF, a 1750 Hz tone burst
        auto burst = [&](int kind) {
            const size_t n = (size_t)(12 * FS), a = (size_t)(8 * FS), b = a + (size_t)((kind == 1 ? 2.0 : 0.7) * FS);
            std::vector<double> m(n, 0.0); std::mt19937 rng(5); double ph = 0, bitT = 0; bool mark = true;
            const double lo[] = { 697, 770, 852, 941 }, hi[] = { 1209, 1336, 1477, 1633 };
            for (size_t i = a; i < b; ++i) {
                const double t = (i - a) / FS;
                if (kind == 0) { bitT += 1200.0 / FS; if (bitT >= 1) { bitT -= 1; if (!(rng() & 1)) mark = !mark; }
                                 ph += 2 * M_PI * (mark ? 1200.0 : 2200.0) / FS; m[i] = (mark ? 0.55 : 0.9) * std::sin(ph); }
                else if (kind == 1) { const int d = (int)(t / 0.2);
                                      if (std::fmod(t, 0.2) < 0.1) m[i] = 0.4 * std::sin(2 * M_PI * lo[d % 4] * t) + 0.45 * std::sin(2 * M_PI * hi[(d * 3 + 1) % 4] * t); }
                else m[i] = 0.8 * std::sin(2 * M_PI * 1750.0 * t);
            }
            const auto iq = fmIq(m, 14, 9 + kind);
            const Run off = runPipe(iq, M::NFM, FC, BW, false), on = runPipe(iq, M::NFM, FC, BW, true, false, true, true);
            size_t z = a; while (z < b && on.g[z] != 0.0f) ++z;
            size_t same = z; while (same < b && on.y[same] != off.y[same]) ++same;
            bool rest = same < b; for (size_t i = same; i < b; ++i) if (on.y[i] != off.y[i]) { rest = false; break; }
            const char* nm[] = { "APRS-like AFSK 1200 / 2200 Hz", "a DTMF string", "a 1750 Hz tone burst" };
            char w[200]; std::snprintf(w, sizeof w, "%s at CNR 14: the shelf %.2f dB before, 0 dB %.0f ms in, the rest bit-identical",
                                       nm[kind], on.g[a - 1], (z - a) * 1000.0 / FS);
            const double limMs = kind == 1 ? 350.0 : 160.0;   // DTMF: one digit (~2 dB of twist) goes through, the string does not
            ok(on.g[a - 1] <= -5.0f && (z - a) * 1000.0 / FS <= limMs && rest, w);
        };
        for (int k = 0; k < 3; ++k) burst(k);
    }

    std::printf("── 9. what it costs (worst case: weak voice, the guard and the shelf both running) ──\n");
    {
        HissEase e; e.setFamily(HissEase::Family::Voice);
        std::vector<float> x(960); std::mt19937 rng(4); std::normal_distribution<float> N(0, 0.1f);
        for (auto& s : x) s = N(rng);
        const int blocks = 50 * 120;   // 120 s of audio
        const auto t0 = std::chrono::steady_clock::now();
        for (int b = 0; b < blocks; ++b) { e.setSnrDb(12); e.process(x.data(), 960, true); }
        const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
        std::printf("      %.1f µs per second of audio on this machine = %.4f %% of one core (a Pi 2's Cortex-A7 is ~25× slower: ~%.2f %%)\n",
                    us / 120.0, us / 120.0 / 1e4, us / 120.0 / 1e4 * 25);
        ok(us / 120.0 < 5000.0, "under 0.5 % of a core here");
    }

    std::printf("\n%d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
