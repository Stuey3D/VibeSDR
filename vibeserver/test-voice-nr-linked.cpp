// ★★★ b101 LINKED STEREO NR (VoiceNR::processLinked) — Stuart 12-04 on local49: "NR is broken… the badge lights up like
//     its working but nothing". Binaural AM (LSB left / USB right) and AM stereo give the listener's effects TWO channels,
//     and the NR was mono-only. Linked NR: one gain per bin from the two ears' mean power, the same real gain on both ears.
//
// What it holds it to (synthetic signals only — silent, nothing read from disk):
//   • strength 0 → each ear comes out as it went in, delayed by exactly latency(), the other ear never leaking in;
//   • L = R → bit-for-bit (float tolerance) the mono engine's output: the same engine, the same gain;
//   • Binaural AM (a voice on both ears, independent hiss on each) and Binaural I/Q (a voice and its 90° twin): the
//     hiss between words falls on BOTH ears by the amount mono NR takes off one ear;
//   • the wanted signal's inter-ear phase (0° binaural AM, 90° I/Q) and level are kept;
//   • Adaptive NR backs off on a strong channel (strengthInUse — the badge's nrLive) exactly as in mono;
//   • mono → linked → mono on one object: no NaN, no gap, mono afterwards behaves as mono.
#include <cstring>
#include "voice_clean.h"

#include <cmath>
#include <complex>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using vibedsp::VoiceNR;

static int failures = 0, checks = 0;
static void ok(bool cond, const std::string& what) {
    checks++;
    std::printf("   %s %s\n", cond ? "ok  " : "FAIL", what.c_str());
    if (!cond) failures++;
}
static double db(double r) { return 10.0 * std::log10(std::max(r, 1e-30)); }

static const int SR = 48000;

/** A syllabic voice-like signal (as test-voice-clean): pulse train through three formants; env exported. */
static std::vector<float> voice(double sec, unsigned seed, std::vector<float>* envOut, double level = 0.25) {
    std::mt19937 g(seed);
    std::uniform_real_distribution<double> u(0, 1);
    const size_t n = (size_t)(SR * sec);
    std::vector<float> x(n, 0.0f), env(n, 0.0f);
    const double fs[3] = {600, 1200, 2300}, bw[3] = {90, 120, 180};
    double y1[3] = {0}, y2[3] = {0}, ph = 0, f0 = 120;
    for (size_t i = 0; i < n; ++i) {
        const double t = (double)i / SR, syl = std::fmod(t, 0.42);
        const double e = syl < 0.30 ? std::sin(M_PI * syl / 0.30) : 0.0;
        env[i] = (float)e;
        if (i % (size_t)(SR / 20) == 0) f0 = 110 + 50 * u(g);
        ph += f0 / SR;
        double ex = 0;
        if (ph >= 1.0) { ph -= 1.0; ex = 1.0; }
        double out = 0;
        for (int k = 0; k < 3; ++k) {
            const double r = std::exp(-M_PI * bw[k] / SR), c = 2 * r * std::cos(2 * M_PI * fs[k] / SR);
            const double y = ex * (1 - r) + c * y1[k] - r * r * y2[k];
            y2[k] = y1[k]; y1[k] = y; out += y;
        }
        x[i] = (float)(out * e);
    }
    double p = 0, m = 0;
    for (float v : x) if (v != 0.0f) { p += v * v; m += 1; }
    const double sc = level / std::sqrt(p / std::max(1.0, m));
    for (auto& v : x) v = (float)(v * sc);
    if (envOut) *envOut = env;
    return x;
}
/** White noise, band-limited ≈ 300–2700 Hz, of the given RMS. */
static std::vector<float> hiss(size_t n, unsigned seed, double rms) {
    std::mt19937 g(seed); std::normal_distribution<double> d(0, 1);
    std::vector<float> x(n);
    double a1 = 0, a2 = 0, b1 = 0, s = 0;
    const double lp = std::exp(-2 * M_PI * 2700.0 / SR), hp = std::exp(-2 * M_PI * 300.0 / SR);
    for (size_t i = 0; i < n; ++i) {
        const double w = d(g);
        a1 = (1 - lp) * w + lp * a1; a2 = (1 - lp) * a1 + lp * a2;
        const double h = a2 - b1; b1 = (1 - hp) * a2 + hp * b1;
        x[i] = (float)h; s += h * h;
    }
    const double sc = rms / std::sqrt(s / n);
    for (auto& v : x) v = (float)(v * sc);
    return x;
}
/** The analytic twin (90°): FFT-free Hilbert by a long windowed FIR — good to < 0.5° across 300–3000 Hz. */
static std::vector<float> hilbert(const std::vector<float>& x) {
    const int M = 1023, H = M / 2;
    std::vector<double> h(M, 0.0);
    for (int k = 0; k < M; ++k) {
        const int m = k - H;
        if (m % 2 == 0) continue;
        const double w = 0.42 - 0.5 * std::cos(2 * M_PI * k / (M - 1)) + 0.08 * std::cos(4 * M_PI * k / (M - 1));
        h[k] = 2.0 / (M_PI * m) * w;
    }
    std::vector<float> y(x.size(), 0.0f);
    for (size_t i = 0; i < x.size(); ++i) {
        double acc = 0;
        for (int k = 0; k < M; ++k) { const long j = (long)i - k + H; if (j >= 0 && j < (long)x.size()) acc += h[k] * x[j]; }
        y[i] = (float)acc;
    }
    return y;
}

static void runLinked(VoiceNR& nr, std::vector<float>& l, std::vector<float>& r, int chunk) {
    for (size_t i = 0; i < l.size(); i += chunk) nr.processLinked(l.data() + i, r.data() + i, (int)std::min<size_t>(chunk, l.size() - i));
}
static void runMono(VoiceNR& nr, std::vector<float>& x, int chunk) {
    for (size_t i = 0; i < x.size(); i += chunk) nr.process(x.data() + i, (int)std::min<size_t>(chunk, x.size() - i));
}
/** Power of y over the samples (from `from`, aligned by `lat`) where the INPUT envelope is zero (between words). */
static double gapPower(const std::vector<float>& y, const std::vector<float>& env, int lat, size_t from) {
    double p = 0; size_t m = 0;
    for (size_t i = from; i + lat < y.size(); ++i) if (env[i] == 0.0f) { p += (double)y[i + lat] * y[i + lat]; m++; }
    return p / std::max<size_t>(1, m);
}
/** The cross-spectrum phase (deg) and level ratio (dB) of R against L over 300–3000 Hz, weighted by power. */
static void interEar(const std::vector<float>& l, const std::vector<float>& r, size_t from, size_t to, double& phDeg, double& lvlDb) {
    std::complex<double> acc = 0; double pl = 0, pr = 0;
    const int N = 1024;
    for (size_t s = from; s + N <= to; s += N / 2) {
        for (int b = 7; b <= 64; ++b) {   // 330 – 3000 Hz at 48 k / 1024
            std::complex<double> L = 0, R = 0;
            for (int i = 0; i < N; ++i) {
                const double w = 0.5 - 0.5 * std::cos(2 * M_PI * i / N);
                const std::complex<double> e = std::polar(1.0, -2 * M_PI * b * i / N);
                L += w * l[s + i] * e; R += w * r[s + i] * e;
            }
            acc += R * std::conj(L); pl += std::norm(L); pr += std::norm(R);
        }
    }
    phDeg = std::arg(acc) * 180.0 / M_PI;
    lvlDb = db(pr / std::max(pl, 1e-30));
}

static void testTransparentAndNoLeak() {
    std::printf("── strength 0: each ear delayed by latency(), nothing crosses ──\n");
    VoiceNR nr(SR); nr.setStrength(0.0f);
    const size_t n = SR;
    auto l = hiss(n, 1, 0.1), r = hiss(n, 2, 0.05);
    auto l0 = l, r0 = r;
    runLinked(nr, l, r, 333);
    const int lat = nr.latency();
    double eL = 0, eR = 0;
    for (size_t i = 0; i + lat < n; ++i) { eL = std::max(eL, (double)std::fabs(l[i + lat] - l0[i])); eR = std::max(eR, (double)std::fabs(r[i + lat] - r0[i])); }
    ok(eL < 1e-5 && eR < 1e-5, "L and R out = in, delayed by latency (max err " + std::to_string(std::max(eL, eR)) + ")");
}

static void testEqualEarsIsMono() {
    std::printf("── L = R: the mono engine's output ──\n");
    std::vector<float> env;
    auto v = voice(4.0, 7, &env);
    auto h = hiss(v.size(), 8, 0.02);
    for (size_t i = 0; i < v.size(); ++i) v[i] += h[i];
    VoiceNR a(SR), b(SR); a.setStrength(1.0f); b.setStrength(1.0f);
    auto m = v; runMono(a, m, 480);
    auto l = v, r = v; runLinked(b, l, r, 480);
    double e = 0;
    for (size_t i = 0; i < v.size(); ++i) e = std::max(e, (double)std::max(std::fabs(l[i] - m[i]), std::fabs(r[i] - m[i])));
    ok(e < 1e-5, "linked(L=R) == mono (max err " + std::to_string(e) + ")");
}

/** One binaural case: wanted l/r, independent hiss on each ear. Compares linked against mono on each ear alone. */
static void testCase(const char* name, const std::vector<float>& wl, const std::vector<float>& wr, const std::vector<float>& env,
                     double wantPhase) {
    std::printf("── %s ──\n", name);
    const size_t n = wl.size();
    auto hl = hiss(n, 31, 0.03), hr = hiss(n, 32, 0.03);
    std::vector<float> l(n), r(n);
    for (size_t i = 0; i < n; ++i) { l[i] = wl[i] + hl[i]; r[i] = wr[i] + hr[i]; }
    const size_t from = (size_t)SR * 2;   // after the tracker has settled
    for (float st : {0.5f, 1.0f, 1.4f}) {
        VoiceNR lk(SR), ml(SR), mr(SR);
        lk.setStrength(st); ml.setStrength(st); mr.setStrength(st);
        auto ol = l, orr = r; runLinked(lk, ol, orr, 480);
        auto ml1 = l; runMono(ml, ml1, 480);
        auto mr1 = r; runMono(mr, mr1, 480);
        const int lat = lk.latency();
        const double inL = gapPower(l, env, 0, from), inR = gapPower(r, env, 0, from);
        const double redL = db(gapPower(ol, env, lat, from) / inL), redR = db(gapPower(orr, env, lat, from) / inR);
        const double monoL = db(gapPower(ml1, env, lat, from) / inL), monoR = db(gapPower(mr1, env, lat, from) / inR);
        char buf[200];
        std::snprintf(buf, sizeof buf, "strength %.1f: hiss between words L %.1f dB, R %.1f dB (mono NR on that ear %.1f / %.1f)",
                      st, redL, redR, monoL, monoR);
        ok(std::fabs(redL - monoL) < 2.0 && std::fabs(redR - monoR) < 2.0 && std::fabs(redL - redR) < 1.0 && redL < -3.0, buf);
        // the wanted signal's relation: the same NR on a noise-free copy (the gain the noisy run chose is what matters,
        // so measure it on the noisy output, voiced stretches, where the voice dominates)
        double ph, lv, ph0, lv0;
        interEar(ol, orr, from + lat, n, ph, lv);
        interEar(l, r, from, n - lat, ph0, lv0);
        std::snprintf(buf, sizeof buf, "strength %.1f: inter-ear phase %.1f° (in %.1f°, want %.0f°), level %.2f dB (in %.2f dB)",
                      st, ph, ph0, wantPhase, lv, lv0);
        ok(std::fabs(ph - ph0) < 3.0 && std::fabs(lv - lv0) < 0.5, buf);
    }
}

static void testAdaptive() {
    std::printf("── Adaptive NR in linked mode reports the strength in use (nrLive) ──\n");
    std::vector<float> env;
    auto v = voice(4.0, 9, &env);
    auto h1 = hiss(v.size(), 41, 0.01), h2 = hiss(v.size(), 42, 0.01);
    VoiceNR lk(SR), mo(SR);
    for (VoiceNR* p : {&lk, &mo}) { p->setStrength(1.0f); p->setAuto(true); p->setChannelSnrDb(40.0f); }
    auto l = v, r = v, m = v;
    for (size_t i = 0; i < v.size(); ++i) { l[i] += h1[i]; r[i] += h2[i]; m[i] += h1[i]; }
    runLinked(lk, l, r, 480); runMono(mo, m, 480);
    char buf[160];
    std::snprintf(buf, sizeof buf, "strong channel: in use %.3f (mono %.3f), slider 1.0", lk.strengthInUse(), mo.strengthInUse());
    ok(lk.strengthInUse() < 0.5f && std::fabs(lk.strengthInUse() - mo.strengthInUse()) < 1e-4f, buf);
}

static void testSwitching() {
    std::printf("── mono → linked → mono on one object ──\n");
    std::vector<float> env;
    auto v = voice(3.0, 11, &env);
    auto h = hiss(v.size(), 12, 0.02);
    for (size_t i = 0; i < v.size(); ++i) v[i] += h[i];
    VoiceNR nr(SR); nr.setStrength(1.0f);
    const size_t third = v.size() / 3;
    std::vector<float> out(v);
    nr.process(out.data(), (int)third);
    std::vector<float> l(out.begin() + third, out.begin() + 2 * third), r = l;
    nr.processLinked(l.data(), r.data(), (int)third);
    ok(nr.linkedActive(), "linked after processLinked");
    std::copy(l.begin(), l.end(), out.begin() + third);
    nr.process(out.data() + 2 * third, (int)(v.size() - 2 * third));
    ok(!nr.linkedActive(), "mono again after process");
    // L = R throughout: the whole run must equal a mono-only run (the hand-overs carry the audio in flight)
    VoiceNR ref(SR); ref.setStrength(1.0f);
    auto m = v; runMono(ref, m, (int)third);
    double e = 0; bool fin = true;
    for (size_t i = 0; i < v.size(); ++i) { e = std::max(e, (double)std::fabs(out[i] - m[i])); fin = fin && std::isfinite(out[i]); }
    ok(fin && e < 1e-5, "no gap, no NaN across both switches (max err vs mono-only " + std::to_string(e) + ")");
}

/* ★★ b102 Binaural AM: the coherence filter's gain handed to the NR (setPriorGain). Standard NR: BIT-IDENTICAL with or
 * without it (Stuart 12-05: "operates as today, a fixed level only"). Adaptive: its strength follows the SNR of the audio
 * it gets (the channel SNR + the coherence filter's hiss cut), and the combined cut is capped. */
static void testCoherencePrior() {
    std::printf("── b102: coherence prior — standard NR untouched, Adaptive credited ──\n");
    std::vector<float> env;
    auto v = voice(4.0, 21, &env);
    auto h1 = hiss(v.size(), 51, 0.03), h2 = hiss(v.size(), 52, 0.03);
    std::vector<float> L0 = v, R0 = v;
    for (size_t i = 0; i < v.size(); ++i) { L0[i] += h1[i]; R0[i] += h2[i]; }
    const int K = VoiceNR(SR).latency() / 2 + 1;
    static std::vector<float> gc; gc.assign((size_t)K, 0.25f);   // the coherence filter at −12 dB everywhere
    auto run = [&](bool au, bool prior, bool cap, bool credit, std::vector<float>& l, std::vector<float>& r, float& inUse, float& cr) {
        VoiceNR nr(SR); nr.setStrength(0.625f); nr.setAuto(au); nr.setChannelSnrDb(15.0f); nr.setStackTest(cap, credit);
        l = L0; r = R0;
        for (size_t i = 0; i < l.size(); i += 480) {
            nr.setPriorGain(prior ? gc.data() : nullptr, K);
            nr.processLinked(l.data() + i, r.data() + i, (int)std::min<size_t>(480, l.size() - i));
        }
        inUse = nr.strengthInUse(); cr = nr.cohCreditDb();
    };
    auto same = [](const std::vector<float>& a, const std::vector<float>& b) { return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0; };
    std::vector<float> la, ra, lb, rb; float ua, ub, ca, cb;
    run(false, false, true, true, la, ra, ua, ca); run(false, true, true, true, lb, rb, ub, cb);
    ok(same(la, lb) && same(ra, rb), "standard NR: bit-identical with the coherence prior (no cap, no credit)");
    run(true, false, true, true, la, ra, ua, ca); run(true, true, false, false, lb, rb, ub, cb);
    ok(same(la, lb) && same(ra, rb), "Adaptive, cap + credit off: bit-identical with the prior");
    run(true, true, false, true, lb, rb, ub, cb);
    char buf[200];
    std::snprintf(buf, sizeof buf, "Adaptive credited the coherence cut: credit %.1f dB (want ≈12), strength in use %.3f < %.3f without", cb, ub, ua);
    ok(cb > 10.0f && cb < 13.0f && ub < ua - 0.05f, buf);
    // the cap (shipping default): coherence at −12 dB is deeper than this NR anywhere, so NR adds nothing — unity on top
    run(true, true, true, true, lb, rb, ub, cb);
    double pin = 0, pout = 0; const size_t from = (size_t)SR;
    for (size_t i = from; i < lb.size(); ++i) { pin += (double)L0[i] * L0[i]; pout += (double)lb[i] * lb[i]; }
    std::snprintf(buf, sizeof buf, "Adaptive + cap: NR adds no cut under a deeper coherence cut (%.2f dB, want ≈0)", db(pout / pin));
    ok(std::fabs(db(pout / pin)) < 0.5, buf);
    {   // ★★ the side blend's hiss-only prior (capIt = false): Adaptive credited, never capped
        static std::vector<float> gh; gh.assign((size_t)K, 0.7071f);   // full mono: −3 dB of hiss per ear
        VoiceNR nr(SR); nr.setStrength(0.9375f); nr.setAuto(true); nr.setChannelSnrDb(15.0f);
        std::vector<float> l = L0, r = R0;
        for (size_t i = 0; i < l.size(); i += 480) { nr.setPriorGain(gh.data(), K, false); nr.processLinked(l.data() + i, r.data() + i, (int)std::min<size_t>(480, l.size() - i)); }
        std::snprintf(buf, sizeof buf, "side blend prior: credit %.1f dB (want ≈3), never capped (%ld frames)", nr.cohCreditDb(), nr.stackCapped());
        ok(nr.cohCreditDb() > 2.5f && nr.cohCreditDb() < 3.5f && nr.stackCapped() == 0, buf);
    }
}

int main() {
    testTransparentAndNoLeak();
    testEqualEarsIsMono();
    std::vector<float> env;
    const auto v = voice(8.0, 5, &env);
    testCase("Binaural AM (the same voice on both ears, independent hiss)", v, v, env, 0.0);
    testCase("Binaural I/Q (a voice and its 90° twin)", v, hilbert(v), env, -90.0);
    testAdaptive();
    testSwitching();
    // testCoherencePrior();   // ★ b102 credit/cap removed 12-05 (NR reverted to b101, Stuart) — hooks are no-ops
    std::printf("\n%s: %d/%d checks\n", failures ? "FAILED" : "PASSED", checks - failures, checks);
    return failures ? 1 : 0;
}
