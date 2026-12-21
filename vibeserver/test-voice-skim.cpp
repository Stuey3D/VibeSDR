// ★★★ b101 THE HF VOICE SKIMMER (vibe_voice_skim.h + the combined detector vibe_voice_core.h) on SYNTHETIC IQ through the
// server's own shared forward FFT (vibedsp::Channelizer) — Stuart 11-30: the voice skimmer, "watch, don't hop".
//   1. TIER A (bins ≤ 80 Hz — an RTL at 2.4 MS/s): three SSB voices (LSB, a USB one on 40 m, a weak LSB) are listed FAST
//      ("SSB Voice") in ≤ ~1.5 s and CONFIRMED with their sideband MEASURED; the carrier within 150 Hz
//   2. …and NOT voices: a steady carrier, keyed CW, RTTY, a flat 2.4 kHz data block, a steady noise hump, AM broadcast —
//      none ever CONFIRMED; the label stages ("SSB Voice" → "LSB Voice 85%", "LSB? …" when unmeasured)
//   3. TIER B (a wide capture, coarse bins): the same scene through the duty-cycled slices — the same voices, no false ones
//   4. COST: tier A on a 2.4 MS/s capture (40 m) and tier B on a 32.4 MS/s RX888-shaped plan, % of one core here; the cost
//      check (tier A must stay a small fraction of the bin copy budget — see the figures printed)
//   5. the scanner's channel check: rasterActive on an averaged row (NFM channels at 12.5 kHz)
//   6. windowsFor: segments clipped to a capture, tiled; watch windows merged, a priority channel widened
#include "vibe_voice_skim.h"

#include <cstdio>
#include <chrono>
#include <random>
#include <set>
#include <string>
#include <vector>

static int fails = 0, passes = 0;
static void ok(bool c, const std::string& what) {
    if (c) ++passes; else ++fails;
    std::printf("  %s  %s\n", c ? "ok  " : "FAIL", what.c_str());
}
using cf32 = std::complex<float>;
using cd = std::complex<double>;

/** ★ An SSB voice that LOOKS like one: a voiced fundamental 100–190 Hz with its harmonics, shaped by three formants that
 *  move syllable to syllable and a −9 dB/octave tilt, cut by a transmitter's 300–2700 Hz filter (steep edges), in
 *  syllables (~4 a second) with gaps between words; fricative noise now and then. USB: above the carrier; LSB: below. */
struct Speech {
    double carrier, amp, rate; bool lsb;
    std::mt19937 rng;
    double f0 = 130, f0t = 130, env = 0, envT = 0, nextSyl = 0, F1 = 600, F2 = 1500, F3 = 2500;
    cd ph{1, 0}, car{1, 0}, carStep{1, 0};
    std::vector<double> amps; int ampEvery = 0, ampCnt = 0; double fric = 0;
    std::normal_distribution<double> nd{0, 1};
    // a 1-pole-ish fricative noise shaped into ~2–2.7 kHz by a complex resonator
    std::vector<cd> fricPh, fricStep; int fricEvery = 1, fricCnt = 0;
    Speech(double c, double a, double r, bool l, unsigned seed) : carrier(c), amp(a), rate(r), lsb(l), rng(seed) {
        carStep = std::polar(1.0, 2 * M_PI * c / r);
        ampEvery = (int)(r / 200);
        fricEvery = std::max(1, (int)(r * 0.003));
        for (int i = 0; i < 16; ++i) { fricPh.push_back({1, 0}); fricStep.push_back(std::polar(1.0, 2 * M_PI * (1900 + 50.0 * i) / r)); }
        shape();
    }
    double u(double a, double b) { return a + (b - a) * (double)(rng() % 10000) / 10000.0; }
    void shape() {
        amps.assign(1 + (int)(2800 / f0), 0.0);
        for (size_t h = 1; h < amps.size(); ++h) {
            const double f = h * f0;
            double g = 0;
            if (f >= 300 && f <= 2700) {
                auto res = [&](double F, double bw) { return 1.0 / (1.0 + std::pow((f - F) / bw, 2)); };
                g = 0.15 + res(F1, 120) * 1.0 + res(F2, 180) * 0.5 + res(F3, 250) * 0.25;
                g *= std::pow(std::max(1.0, f / 500.0), -1.5);            // −9 dB/octave above 500 Hz
                const double e1 = std::min(1.0, (f - 300) / 60.0), e2 = std::min(1.0, (2700 - f) / 60.0);   // steep edges
                g *= e1 * e2;
            }
            amps[h] = g;
        }
    }
    cf32 next(double t) {
        if (t >= nextSyl) {
            const bool gap = rng() % 10 < 2;
            envT = gap ? 0 : u(0.5, 1.0);
            nextSyl = t + (gap ? u(0.25, 0.7) : u(0.15, 0.32));
            F1 = u(350, 850); F2 = u(1000, 2200); F3 = u(2300, 2650);
            f0t = u(105, 185);
            fric = (!gap && rng() % 6 == 0) ? u(0.2, 0.5) : 0;
        }
        env += (envT - env) * 0.004 * (48000.0 / rate) * 10;   // ~5 ms attack/decay
        if (++ampCnt >= ampEvery) { ampCnt = 0; f0 += (f0t - f0) * 0.1; shape(); }
        ph *= std::polar(1.0, 2 * M_PI * f0 / rate);
        cd s{0, 0}, p = ph;
        for (size_t h = 1; h < amps.size(); ++h) { if (amps[h] > 0) s += amps[h] * p; p *= ph; }
        // ★ fricatives: noise-like energy at 1.9–2.65 kHz (random-phase partials re-drawn every ~3 ms), inside the
        //   transmitter's filter like everything else an SSB transmitter sends
        if (fric > 0) {
            if (++fricCnt >= fricEvery) { fricCnt = 0; for (auto& q : fricPh) q = std::polar(1.0, (double)(rng() % 628) / 100); }
            cd fsum{0, 0};
            for (size_t i = 0; i < fricPh.size(); ++i) { fricPh[i] *= fricStep[i]; fsum += fricPh[i]; }
            s += fric * 0.12 * fsum;
        }
        if (lsb) s = std::conj(s);
        car *= carStep;
        const cd o = s * car * (amp * env);
        if (((long long)(t * rate)) % 4096 == 0) { ph /= std::abs(ph); car /= std::abs(car); }
        return cf32((float)o.real(), (float)o.imag());
    }
};

/** The scene: every signal, at baseband around `centre`. */
struct Scene {
    double rate, centre;
    std::vector<Speech> voices;
    std::mt19937 rng{42};
    std::normal_distribution<float> nd{0.0f, 1.0f};
    float noise = 0.002f;
    // a steady carrier, keyed CW, RTTY (170 Hz, 45.45 Bd), a flat data block (32 tones, new phases each 20 ms), a steady
    // noise hump (2.5 kHz), AM broadcast (carrier + noise-modulated ±4.5 kHz)
    double fCar = 0, fCw = 0, fRtty = 0, fData = 0, fHump = 0, fAm = 0;
    cd pCar{1, 0}, pCw{1, 0}, pRtty{1, 0}, pAm{1, 0};
    std::vector<cd> dataPh, dataStep; double dataNext = 0;
    cd hz{0, 0}, hpole{0, 0}, hstep{1, 0}, hcar{1, 0};
    cd amz{0, 0}; double amLp = 0;
    // ★ B105 (Stuart 12-20, the Air): an SSTV picture (1500–2300 Hz, a 1200 Hz sync a line) and a keyed marker over a faint, fading haze
    double fSstv = 0, fMark = 0, lineT = -1, pix = 1900, pixNext = 0, mkNext = 0, hzGain = 0, hzNext = 0; bool mkOn = false; cd pS{1, 0}, pM{1, 0}, haze{0, 0}, pH{1, 0}, fSp{1, 0};
    int rttyBit = 0; double rttyNext = 0; double cwNext = 0; bool cwOn = false;
    Scene(double r, double c) : rate(r), centre(c) {}
    void steady(double car, double cw, double rtty, double data, double hump, double am) {
        fCar = car - centre; fCw = cw - centre; fRtty = rtty - centre; fData = data - centre; fHump = hump - centre; fAm = am - centre;
        for (int i = 0; i < 32; ++i) { dataPh.push_back(std::polar(1.0, (double)(rng() % 628) / 100)); dataStep.push_back(std::polar(1.0, 2 * M_PI * (fData - 1200 + 75.0 * i + 37.5) / rate)); }
        hpole = std::polar(0.9985, 0.0); hstep = std::polar(1.0, 2 * M_PI * fHump / rate);
    }
    cf32 at(double t) {
        cd s(nd(rng) * noise, nd(rng) * noise);
        for (auto& v : voices) { const cf32 x = v.next(t); s += cd(x.real(), x.imag()); }
        if (fCar) { pCar *= std::polar(1.0, 2 * M_PI * fCar / rate); s += 0.02 * pCar; }
        if (fCw) {
            if (t >= cwNext) { cwOn = !cwOn; cwNext = t + (cwOn ? (rng() % 3 ? 0.06 : 0.18) : 0.06); }
            pCw *= std::polar(1.0, 2 * M_PI * fCw / rate); if (cwOn) s += 0.02 * pCw;
        }
        if (fRtty) {
            if (t >= rttyNext) { rttyBit = rng() & 1; rttyNext = t + 1 / 45.45; }
            pRtty *= std::polar(1.0, 2 * M_PI * (fRtty + (rttyBit ? 85 : -85)) / rate); s += 0.015 * pRtty;
        }
        if (fData) {
            if (t >= dataNext) { dataNext = t + 0.02; for (auto& p : dataPh) p = std::polar(1.0, (double)(rng() % 628) / 100); }
            cd d{0, 0};
            for (size_t i = 0; i < dataPh.size(); ++i) { dataPh[i] *= dataStep[i]; d += dataPh[i]; }
            s += 0.004 * d;
        }
        if (fHump) {
            // ≈ 2.5 kHz of noise: a one-pole complex low-pass on white noise, shifted up
            const double a = 2 * M_PI * 1250 / rate;
            hz += (cd(nd(rng), nd(rng)) - hz) * a;
            hcar *= hstep;
            s += 0.06 * hz * hcar * std::sqrt(rate / 300000.0);
        }
        if (fSstv) {
            if (lineT < 0 || t - lineT >= 0.428) lineT = t;
            if (t >= pixNext) { pixNext = t + 0.002; pix += ((double)(rng() % 1000) / 1000 - 0.5) * 260; pix = std::max(1500.0, std::min(2300.0, pix)); }
            pS *= std::polar(1.0, -2 * M_PI * (t - lineT < 0.009 ? 1200.0 : pix) / rate); fSp *= std::polar(1.0, 2 * M_PI * fSstv / rate); s += 0.02 * pS * fSp;
        }
        if (fMark) {
            if (t >= mkNext) { mkOn = !mkOn; mkNext = t + (mkOn ? (rng() % 2 ? 0.08 : 0.24) : (rng() % 6 ? 0.08 : 0.5)); }
            pM *= std::polar(1.0, 2 * M_PI * fMark / rate); if (mkOn) s += 0.02 * pM;
            if (t >= hzNext) { hzNext = t + 0.2; hzGain = (double)(rng() % 1000) / 1000; }
            haze += (cd(nd(rng), nd(rng)) - haze) * (2 * M_PI * 1100 / rate); pH *= std::polar(1.0, 2 * M_PI * (fMark + 1000) / rate);
            s += 0.016 * hzGain * haze * pH * std::sqrt(rate / 300000.0);
        }
        if (fAm) {
            const double a = 2 * M_PI * 4500 / rate;
            amz += (cd(nd(rng), 0) - amz) * a;
            amLp = amz.real() * std::sqrt(rate / 300000.0) * 6;
            pAm *= std::polar(1.0, 2 * M_PI * fAm / rate);
            s += 0.03 * (1.0 + 0.6 * std::max(-1.0, std::min(1.0, amLp))) * pAm;
        }
        return cf32((float)s.real(), (float)s.imag());
    }
};

/** Run a scene through the channeliser + the skimmer for `sec` seconds; `each` sees the skimmer once a second. */
struct RunOut { double workSec = 0; double inSec = 0; int blocks = 0, used = 0; };
template <class F>
static RunOut runScene(Scene& sc, int fft, double sec, vibe::voiceskim::Skimmer& sk, F each,
                       const std::vector<std::pair<double, double>>& extras = {}) {
    using namespace vibe::voiceskim;
    vibedsp::Channelizer ch(fft);
    sk.plan(sc.rate, fft, sc.centre, extras);
    auto plan = sk.currentPlan();
    RunOut ro;
    std::vector<cf32> in(8192), g;
    long long n = 0; const long long N = (long long)(sec * sc.rate);
    double nextEach = 1.0;
    while (n < N) {
        for (auto& x : in) x = sc.at((double)(n++) / sc.rate);
        ch.feed(in.data(), (int)in.size(), [&](const cf32* bins, int nb) {
            const long long bi = ch.blockIndex();
            ++ro.blocks;
            if (!Skimmer::wants(*plan, bi)) return;
            ++ro.used;
            const auto t0 = std::chrono::steady_clock::now();
            Skimmer::gather(*plan, bins, nb, g);
            sk.process(*plan, g.data(), bi, false);
            ro.workSec += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        });
        if ((double)n / sc.rate >= nextEach) { each((double)n / sc.rate); nextEach += 1.0; }
    }
    ro.inSec = sec;
    return ro;
}

static const char* stageName(int s) { return s == 2 ? "CONFIRMED" : s == 1 ? "FAST" : "tentative"; }

static void scene40m(Scene& sc) {
    sc.voices.emplace_back(7080000 - sc.centre, 0.05, sc.rate, true, 1);    // LSB, strong
    sc.voices.emplace_back(7120000 - sc.centre, 0.035, sc.rate, false, 2);  // ★ USB on 40 m (Stuart: "the odd user")
    sc.voices.emplace_back(7160000 - sc.centre, 0.012, sc.rate, true, 3);   // LSB, weak
    sc.steady(7100000, 7060000, 7140000, 7200000, 7220000, 7250000);
    sc.fSstv = 7173000 - sc.centre; sc.fMark = 7184000 - sc.centre;
}

struct Expect { double car; bool lsb; };
static void judge(const char* tier, vibe::voiceskim::Skimmer& sk, const std::vector<double>& firstFast, const std::vector<double>& firstConf,
                  const std::vector<Expect>& ex, int falseFast, int falseConf) {
    using namespace vibe::voiceskim;
    auto rows = sk.rows();
    for (size_t i = 0; i < ex.size(); ++i) {
        const Row* best = nullptr;
        for (auto& r : rows) if (std::fabs(r.carrierHz - ex[i].car) < 2500 && (!best || std::fabs(r.carrierHz - ex[i].car) < std::fabs(best->carrierHz - ex[i].car))) best = &r;
        char b[200];
        std::snprintf(b, sizeof b, "%s: the voice at %.3f kHz %s listed (first FAST %.2f s, CONFIRMED %.2f s)", tier, ex[i].car / 1e3,
                      ex[i].lsb ? "LSB" : "USB", firstFast[i], firstConf[i]);
        ok(best != nullptr, b);
        if (!best) continue;
        std::printf("       carrier %.0f (%+.0f Hz) %s%s stage %s conf %d%% snr %.1f\n", best->carrierHz, best->carrierHz - ex[i].car,
                    best->lsb ? "LSB" : "USB", best->sure ? "" : "?", stageName(best->stage), best->conf, best->snrDb);
        std::snprintf(b, sizeof b, "%s: …FAST within 1.6 s (%.2f)", tier, firstFast[i]);
        ok(firstFast[i] > 0 && firstFast[i] <= 1.6, b);
        std::snprintf(b, sizeof b, "%s: …CONFIRMED within 6 s (%.2f)", tier, firstConf[i]);
        ok(firstConf[i] > 0 && firstConf[i] <= 6.0, b);
        std::snprintf(b, sizeof b, "%s: …sideband MEASURED %s", tier, ex[i].lsb ? "LSB" : "USB");
        ok(best->sure && best->lsb == ex[i].lsb, b);
        std::snprintf(b, sizeof b, "%s: …the carrier within 150 Hz (%+.0f)", tier, best->carrierHz - ex[i].car);
        ok(std::fabs(best->carrierHz - ex[i].car) <= 150, b);
    }
    char b[200];
    std::snprintf(b, sizeof b, "%s: the carrier, CW, RTTY, data block, noise hump, AM, SSTV and a keyed marker never CONFIRMED (%d)", tier, falseConf);
    ok(falseConf == 0, b);
    std::printf("       (false FAST sightings over the run: %d — \"SSB Voice\" for a moment, never past it)\n", falseFast);
    std::snprintf(b, sizeof b, "%s: …and not listed at the end", tier);
    int listedFalse = 0;
    for (auto& r : rows) { bool real = false; for (auto& e : ex) if (std::fabs(r.carrierHz - e.car) < 3000) real = true; if (!real) { ++listedFalse; std::printf("       false: %.0f %s conf %d\n", r.carrierHz, stageName(r.stage), r.conf); } }
    ok(listedFalse == 0, b);
}

static void runTier(const char* tier, double rate, int fft, double centre, double sec) {
    using namespace vibe::voiceskim;
    Scene sc(rate, centre);
    scene40m(sc);
    Skimmer sk;
    const std::vector<Expect> ex = { {7080000, true}, {7120000, false}, {7160000, true} };
    std::vector<double> ff(ex.size(), -1), fc(ex.size(), -1);
    std::set<long long> falseFastIds, falseConfIds;
    // check often (every block would be slow) — the skimmer's rows at 4 Hz
    double nextCheck = 0;
    vibedsp::Channelizer ch(fft);
    sk.plan(rate, fft, centre, {});
    auto plan = sk.currentPlan();
    std::printf("   %s: %.0f S/s, FFT %d → %.1f Hz bins, tier %s, %zu tile(s)\n", tier, rate, fft, rate / fft, plan->tierB ? "B" : "A", plan->tiles.size());
    std::vector<cf32> in(8192), g;
    long long n = 0; const long long N = (long long)(sec * rate);
    while (n < N) {
        for (auto& x : in) x = sc.at((double)(n++) / rate);
        ch.feed(in.data(), (int)in.size(), [&](const cf32* bins, int nb) {
            const long long bi = ch.blockIndex();
            if (!Skimmer::wants(*plan, bi)) return;
            Skimmer::gather(*plan, bins, nb, g);
            sk.process(*plan, g.data(), bi, false);
        });
        const double t = (double)n / rate;
        if (t >= nextCheck) {
            nextCheck += 0.25;
            for (auto& r : sk.rows()) {
                int which = -1;
                for (size_t i = 0; i < ex.size(); ++i) if (std::fabs(r.carrierHz - ex[i].car) < 3000) which = (int)i;
                if (which < 0) { falseFastIds.insert(r.id); if (r.stage == 2) falseConfIds.insert(r.id); continue; }
                if (ff[(size_t)which] < 0) ff[(size_t)which] = t;
                if (r.stage == 2 && fc[(size_t)which] < 0) fc[(size_t)which] = t;
            }
        }
    }
    judge(tier, sk, ff, fc, ex, (int)falseFastIds.size(), (int)falseConfIds.size());
    // the labels
    sk.forEachTracked([&](const std::string& band, const vibevoice::Voice& v) {
        char l[40]; vibevoice::labelOf(v, l, sizeof l);
        std::printf("       tracked %s %.0f–%.0f stage %d%s side %+.2f syll %.1f dB shape %.1f dB spread %.1f dB conf %d \"%s\"\n", band.c_str(), v.loHz, v.hiHz,
                    (int)v.stage, v.steady ? " STEADY" : "", v.sideScore, v.syllDb, v.shapeDb, v.spreadDb, v.conf, l);
    });
}

int main() {
    std::printf("── test-voice-skim: the HF voice skimmer (vibe_voice_skim.h, vibe_voice_core.h) ──\n");
    using namespace vibe::voiceskim;

    // ── 6 first (cheap): the windows ──
    std::printf("── 6. windowsFor: segments clipped and tiled; watch windows ──\n");
    {
        auto w = windowsFor(7150000, 2400000, {});
        bool has40 = false, has80 = false;
        for (auto& x : w) { if (x.band == "40m") has40 = true; if (x.band == "80m") has80 = true; }
        ok(has40 && !has80, "a 2.4 MS/s capture at 7.150 MHz holds 40 m's phone segment only");
        auto all = windowsFor(16.2e6, 32.4e6, {});
        int bands = 0; std::string last;
        for (auto& x : all) if (x.band != last) { ++bands; last = x.band; }
        double maxW = 0; for (auto& x : all) maxW = std::max(maxW, x.hi - x.lo);
        ok(bands == 9 && maxW <= kTileHz + kTileOverlapHz, "the RX888's 0–32.4 MHz holds all nine HF phone segments, tiled ≤ 244 kHz ("
                                                          + std::to_string(bands) + " bands, " + std::to_string(all.size()) + " tiles)");
        auto pr = windowsFor(16.2e6, 32.4e6, { {4724000, 4724000 + 2700} });
        bool eam = false; for (auto& x : pr) if (x.band.empty() && x.lo <= 4724000 - 4000 && x.hi >= 4726700) eam = true;
        ok(eam, "a priority channel (4724 kHz, the EAM channel) is searched with room either side");
        auto in = windowsFor(16.2e6, 32.4e6, { {7100000, 7200000} });
        ok(in.size() == all.size(), "a watch window inside a segment adds nothing");
        auto big = windowsFor(16.2e6, 32.4e6, { {1e6, 9e6} });
        double ext = 0; for (auto& x : big) if (x.band.empty()) ext += x.hi - x.lo;
        ok(ext <= kExtraMaxHz + 1, "watch windows are capped (" + std::to_string((int)(ext / 1e3)) + " kHz)");
    }

    std::printf("── 1+2. TIER A (73 Hz bins, as an RTL at 2.4 MS/s) ──\n");
    runTier("tier A", 300000, 4096, 7170000, 12.0);
    std::printf("── 3. TIER B (586 Hz bins — a wide capture's coarse bins, duty-cycled slices) ──\n");
    runTier("tier B", 1200000, 2048, 7170000, 12.0);

    // ── 4. COST ──
    std::printf("── 4. cost, %% of one core on this machine ──\n");
    {
        // tier A: an RTL at 2.4 MS/s on 40 m (FFT 32768 → 73 Hz): noise + one voice — the skimmer's work only, timed
        Scene sc(2400000, 7150000);
        sc.voices.emplace_back(7080000 - sc.centre, 0.05, sc.rate, true, 9);
        Skimmer sk;
        auto ro = runScene(sc, 32768, 6.0, sk, [](double) {});
        const double pctA = 100.0 * ro.workSec / ro.inSec;
        auto p = sk.currentPlan();
        std::printf("   tier A, 2.4 MS/s, 40 m (%zu tile, %d of %d blocks used): %.4f %% of a core\n", p->tiles.size(), ro.used, ro.blocks, pctA);
        // ★ THE COST CHECK: ≤ 0.08 % of a core here. A Cortex-A7 (Pi 2) is ~20–40× slower than a modern desktop core, so
        //   this keeps it near 1–2 % of one A7 core (Stuart: "for things like pi2 etc"). ★ B105: two detectors now, 0.01 → 0.05;
        //   the bar has room for a busy machine, and still catches a doubling.
        ok(pctA <= 0.08, "★ tier A costs ≤ 0.08 % of a core here (" + std::to_string(pctA) + ")");
        ok(ro.used <= ro.blocks / 4 + 1, "tier A reads about a fifth of the blocks at 2.4 MS/s (every 5th — ~20 a second)");
        // tier B at the RX888's rate: the plan alone (32 768 bins at 32.4 MS/s), timed on synthetic blocks of noise
        Skimmer sb;
        sb.plan(32.4e6, 32768, 16.2e6, {});
        auto pb = sb.currentPlan();
        std::vector<cf32> bins(32768), g;
        std::mt19937 r(1); std::normal_distribution<float> nd(0, 1);
        for (auto& x : bins) x = cf32(nd(r), nd(r));
        const int blocks = (int)std::lround(pb->blockRate * 3.0);
        int used = 0;
        const auto t0 = std::chrono::steady_clock::now();
        for (long long bi = 0; bi < blocks; ++bi) {
            if (!Skimmer::wants(*pb, bi)) continue;
            ++used;
            Skimmer::gather(*pb, bins.data(), 32768, g);
            sb.process(*pb, g.data(), bi, false);
        }
        const double pctB = 100.0 * std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() / 3.0;
        std::printf("   tier B, 32.4 MS/s (RX888), all nine bands (%zu tiles, burst %d of %d blocks a frame, %d blocks in 3 s): %.2f %% of a core\n",
                    pb->tiles.size(), pb->burst, pb->frameBlocks, used, pctB);
        ok(pctB < 8.0, "tier B on the RX888's whole HF is under 8 % of one core here (" + std::to_string(pctB) + ")");
    }

    // ── 5. the scanner's channel check ──
    std::printf("── 5. rasterActive: every 12.5 kHz channel in a 2.4 MS/s row ──\n");
    {
        const int bins = 32768; const double rate = 2.4e6, c = 145.5e6, bh = rate / bins;
        std::vector<float> db(bins);
        std::mt19937 r(3); std::normal_distribution<float> nd(0, 1);
        for (auto& x : db) x = -110.0f + nd(r) * 0.8f;
        auto put = [&](double hz, float lvl) { const int k = (int)std::lround((hz - c) / bh) + bins / 2; for (int i = -40; i <= 40; ++i) db[k + i] = lvl; };
        put(145.5125e6, -80); put(145.6e6, -95); put(144.9e6, -100);
        int checked = 0; float fl = 0;
        auto a = rasterActive(db.data(), bins, c, rate, 144.0e6, 146.0e6, 12500, -6000, 6000, 6.0f, checked, &fl);
        ok(checked >= 125 && checked <= 135, "every channel of 144–146 MHz inside the capture (144.37–146.63) checked in one row (" + std::to_string(checked) + ")");
        bool f1 = false, f2 = false, f3 = false;
        for (auto& x : a) { if (std::fabs(x.hz - 145.5125e6) < 1) f1 = true; if (std::fabs(x.hz - 145.6e6) < 1) f2 = true; if (std::fabs(x.hz - 144.9e6) < 1) f3 = true; }
        ok(f1 && f2 && f3 && a.size() == 3, "the three active channels, nothing else (" + std::to_string(a.size()) + ")");
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 100; ++i) rasterActive(db.data(), bins, c, rate, 144.0e6, 146.0e6, 12500, -6000, 6000, 6.0f, checked);
        const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 100;
        std::printf("   %d channels in %.0f µs a row (%.0f channels checked a second at 10 rows/s)\n", checked, us, checked * 10.0);
        ok(us < 5000, "a row's check is cheap (" + std::to_string((int)us) + " µs)");
    }

    // ── 5b. ★★★ an RTL's floor is not flat (Stuart 12-20, airband on the Pi 2: "a real scanner... for snails") ──
    std::printf("── 5b. rasterActive on an RTL-shaped floor: airband 8.33 kHz, a 6 dB slope and ±2.5 dB ripple ──\n");
    {
        const int bins = 4096; const double rate = 2.048e6, c = 118.5e6, bh = rate / bins;
        std::vector<float> db(bins);
        std::mt19937 r(7); std::normal_distribution<float> nd(0, 1);
        for (int i = 0; i < bins; ++i) {
            const double f = (i - bins / 2) * bh;                            // Hz from the centre
            db[i] = -95.0f + (float)(6.0 * f / rate) + 2.5f * (float)std::sin(2 * M_PI * f / 300000.0) + nd(r) * 0.8f;
        }
        auto am = [&](double hz, float over) {                                 // an AM voice: 6 kHz wide, `over` above the local floor
            const int k = (int)std::lround((hz - c) / bh) + bins / 2;
            for (int i = -6; i <= 6; ++i) db[k + i] += over;
        };
        am(118.0e6 + 25 * 8333.0, 12); am(118.0e6 + 70 * 8333.0, 15); am(118.0e6 + 160 * 8333.0, 10);
        int checked = 0; float fl = 0;
        auto a = rasterActive(db.data(), bins, c, rate, 118.0e6, 137.0e6, 8333, -4000, 4000, 4.0f, checked, &fl);
        std::string list; for (auto& x : a) list += " " + std::to_string((int)std::lround(x.hz / 1000));
        bool f1 = false, f2 = false, f3 = false;
        for (auto& x : a) {
            if (std::fabs(x.hz - (118.0e6 + 25 * 8333.0)) < 1) f1 = true;
            if (std::fabs(x.hz - (118.0e6 + 70 * 8333.0)) < 1) f2 = true;
            if (std::fabs(x.hz - (118.0e6 + 160 * 8333.0)) < 1) f3 = true;
        }
        std::printf("   %d channels checked, active:%s\n", checked, list.c_str());
        ok(f1 && f2 && f3, "the three AM stations are active");
        ok(a.size() <= 4, "and next to nothing else — the ripple and the slope are not signals (" + std::to_string(a.size()) + " active)");
    }

    std::printf("%s  %d passed, %d failed\n", fails ? "FAIL" : "ok  ", passes, fails);
    return fails ? 1 : 0;
}
