// ★★ b101 BINAURAL AM and BINAURAL I/Q (Stuart 12-04) — vibedsp SyncAm::setBinaural / RxPipeline::setBinauralAm and
//    vibedsp/binaural_iq.h, on synthetic signals with KNOWN content, so every figure is measured against truth.
//
//   BINAURAL AM (SyncAm, Det::SAM with an outR):
//     1. SIDEBAND SEPARATION: a tone on the UPPER sideband only is in the RIGHT ear ≥ 30 dB over the left; one on the
//        LOWER only is in the LEFT ≥ 30 dB over the right — with the carrier 37 Hz off the dial (the PLL's lock).
//     2. LEVEL MATCH: ordinary AM (the same tone on both sides) is the same level in both ears (≤ 0.5 dB).
//     3. MONO EQUIVALENCE: (L + R) / 2 is SAM's own mono output, sample for sample (residual ≤ −60 dB), on a programme.
//     4. ADJACENT INTERFERENCE stays in ONE ear: a neighbour 5 kHz up, its lower sideband inside our upper — its energy
//        in the right ear ≥ 20 dB over the left.
//     5. THROUGH THE REAL PIPELINE (RxPipeline, AM mode, setBinauralAm): the callback gets TWO channels, the USB tone right
//        ≥ 30 dB; switching off goes back to ONE channel (plain AM's envelope detector).
//   BINAURAL I/Q (BinauralIq):
//     6. 90°: at 60 Hz … 12 kHz (48 kHz) the ears are 90° ± 1° apart — the RIGHT ear LEADS on USB, LAGS on LSB.
//     7. LEVEL MATCH: the two ears within 0.05 dB at every one of those frequencies; the mono fold (L + R) / √2 within
//        0.1 dB of the input (the ±0.7° phase error alone allows 0.054) — nothing lost to a listener who folds it.
//   COST: % of one core in real time — SyncAm SAM mono vs Binaural AM; BinauralIq at 48 kHz.
//
// ★ SILENT: every signal is generated and measured in memory, never played.
#include "vibedsp/vibedsp.h"
#include "vibedsp/binaural_iq.h"

#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <random>
#include <vector>

using vibedsp::SyncAm;
using vibedsp::RxPipeline;
using vibedsp::BinauralIq;
using cf32 = std::complex<float>;
using Det = SyncAm::Det;

static int fails = 0;
static void check(bool ok, const char* what, double v, const char* unit) {
    std::printf("  %-4s %-62s %9.2f %s\n", ok ? "ok" : "FAIL", what, v, unit);
    if (!ok) ++fails;
}

/** Goertzel-style single-bin amplitude and phase of x at f (window = all of x). */
static std::complex<double> bin(const float* x, int n, double f, double fs) {
    std::complex<double> acc(0, 0);
    const double w = -2.0 * M_PI * f / fs;
    for (int i = 0; i < n; ++i) acc += (double)x[i] * std::polar(1.0, w * i);
    return acc * (2.0 / n);
}
static double db(double a) { return 20.0 * std::log10(std::max(a, 1e-12)); }

static const double FS = 24000.0;   // the AM family's channel rate (typical)

/** carrier at offHz + tones: each {f, aU, aL} puts aU·e^{+j2πft} and aL·e^{−j2πft} around it. */
struct Tone { double f, aU, aL; };
static std::vector<cf32> amIq(const std::vector<Tone>& tones, double secs, double offHz, double noise, unsigned seed,
                              double fs = FS) {
    const int n = (int)(secs * fs);
    std::vector<cf32> z((size_t)n);
    std::mt19937 rng(seed); std::normal_distribution<float> g(0.0f, (float)noise);
    for (int i = 0; i < n; ++i) {
        const double t = i / fs;
        std::complex<double> v(1.0, 0.0);
        for (const Tone& o : tones) v += o.aU * std::polar(1.0, 2 * M_PI * o.f * t) + o.aL * std::polar(1.0, -2 * M_PI * o.f * t);
        v *= std::polar(1.0, 2 * M_PI * offHz * t);
        z[(size_t)i] = cf32((float)v.real() + g(rng), (float)v.imag() + g(rng));
    }
    return z;
}

static void runSync(SyncAm& s, const std::vector<cf32>& z, std::vector<float>& L, std::vector<float>& R, bool two) {
    const int blk = 768;
    L.assign(z.size(), 0.0f); R.assign(z.size(), 0.0f);
    for (size_t i = 0; i < z.size(); i += blk) {
        const int n = (int)std::min((size_t)blk, z.size() - i);
        s.process(z.data() + i, L.data() + i, two ? R.data() + i : nullptr, n);
    }
}

int main() {
    std::printf("BINAURAL AM (SyncAm SAM, L = lower sideband, R = upper)\n");
    // the last second, exactly 1 s long, so every tone sits on a bin
    const int tail = (int)FS;
    {   // 1. sideband separation
        for (int side = 0; side < 2; ++side) {
            const double f = side ? 1000.0 : 1500.0;
            auto z = amIq({{f, side ? 0.3 : 0.0, side ? 0.0 : 0.3}}, 4.0, 37.0, 0.002, 1 + side);
            SyncAm s; s.setBinaural(true); s.configure(Det::SAM, FS, 5000.0); s.setAutoBw(false);
            std::vector<float> L, R; runSync(s, z, L, R, true);
            const int o = (int)z.size() - tail;
            const double l = std::abs(bin(L.data() + o, tail, f, FS)), r = std::abs(bin(R.data() + o, tail, f, FS));
            char what[96];
            if (side) { std::snprintf(what, sizeof what, "USB-only %.0f Hz tone: right over left", f); check(db(r) - db(l) >= 30.0, what, db(r) - db(l), "dB"); }
            else      { std::snprintf(what, sizeof what, "LSB-only %.0f Hz tone: left over right", f);  check(db(l) - db(r) >= 30.0, what, db(l) - db(r), "dB"); }
            check(s.status().locked, side ? "  locked (carrier 37 Hz off)" : "  locked (carrier 37 Hz off) ", s.status().offsetHz, "Hz");
        }
    }
    {   // 2. level match on ordinary AM
        auto z = amIq({{800.0, 0.2, 0.2}, {2300.0, 0.1, 0.1}}, 4.0, -21.0, 0.002, 7);
        SyncAm s; s.setBinaural(true); s.configure(Det::SAM, FS, 5000.0); s.setAutoBw(false);
        std::vector<float> L, R; runSync(s, z, L, R, true);
        const int o = (int)z.size() - tail;
        double worst = 0.0;
        for (double f : {800.0, 2300.0}) worst = std::max(worst, std::fabs(db(std::abs(bin(L.data() + o, tail, f, FS))) - db(std::abs(bin(R.data() + o, tail, f, FS)))));
        check(worst <= 0.5, "ordinary AM: the two ears' level difference (worst tone)", worst, "dB");
    }
    {   // 3. mono equivalence against SAM's own mono output
        std::vector<Tone> prog;
        for (int k = 0; k < 12; ++k) prog.push_back({220.0 + 317.0 * k, 0.04 + 0.01 * (k % 3), 0.04 + 0.01 * ((k + 1) % 3)});
        auto z = amIq(prog, 3.0, 12.0, 0.003, 9);
        SyncAm a; a.setBinaural(true); a.configure(Det::SAM, FS, 5000.0); a.setAutoBw(false);
        SyncAm m; m.configure(Det::SAM, FS, 5000.0); m.setAutoBw(false);
        std::vector<float> L, R, M, dummy; runSync(a, z, L, R, true); runSync(m, z, M, dummy, false);
        double e = 0.0, p = 0.0;
        for (size_t i = z.size() / 2; i < z.size(); ++i) { const double d = 0.5 * (L[i] + R[i]) - M[i]; e += d * d; p += (double)M[i] * M[i]; }
        check(10.0 * std::log10(std::max(e, 1e-30) / p) <= -60.0, "(L + R) / 2 against SAM mono: residual", 10.0 * std::log10(std::max(e, 1e-30) / p), "dB");
    }
    {   // 4. a neighbour's sideband stays in one ear
        // ours: tones at 600 / 1400 Hz both sides; the neighbour: carrier +5 kHz with a 1 kHz tone → its LSB at +4 kHz,
        // inside our upper side. Measured at 4 kHz (where only the neighbour is) and its carrier's own 5 kHz whistle.
        const int n = (int)(4.0 * FS);
        auto z = amIq({{600.0, 0.15, 0.15}, {1400.0, 0.1, 0.1}}, 4.0, 0.0, 0.002, 11);
        for (int i = 0; i < n; ++i) {
            const double t = i / FS;
            const std::complex<double> nb = 0.3 * (1.0 + 0.5 * std::cos(2 * M_PI * 1000.0 * t)) * std::polar(1.0, 2 * M_PI * 5000.0 * t);
            z[(size_t)i] += cf32((float)nb.real(), (float)nb.imag());
        }
        SyncAm s; s.setBinaural(true); s.configure(Det::SAM, FS, 5500.0); s.setAutoBw(false);
        std::vector<float> L, R; runSync(s, z, L, R, true);
        const int o = n - tail;
        const double r4 = std::abs(bin(R.data() + o, tail, 4000.0, FS)), l4 = std::abs(bin(L.data() + o, tail, 4000.0, FS));
        check(db(r4) - db(l4) >= 20.0, "neighbour 5 kHz up: its 4 kHz sideband, right over left", db(r4) - db(l4), "dB");
        const double r6 = std::abs(bin(R.data() + o, tail, 600.0, FS)), l6 = std::abs(bin(L.data() + o, tail, 600.0, FS));
        check(std::fabs(db(r6) - db(l6)) <= 0.5, "  …and our own programme centred (600 Hz, L vs R)", db(r6) - db(l6), "dB");
    }
    {   // 5. through the real pipeline
        struct Sink { std::vector<float> l, r; int ch = 0, rate = 0;
            static void audio(void* c, const float* pcm, int frames, int channels, int outRate) {
                Sink* s = (Sink*)c; s->ch = channels; s->rate = outRate;
                for (int i = 0; i < frames; ++i) { s->l.push_back(pcm[i * channels]); s->r.push_back(pcm[i * channels + channels - 1]); }
            } };
        const double kFs = 240000.0;
        /* ★★★ b103 the LSB→L / USB→R mapping is the DETECTOR's: checked with the width treble cut (width_shelf.h) bypassed —
         *  the cut is meant to centre one-sided content above ~1 kHz, this 1 kHz tone included (checked below). */
        setenv("VIBE_NO_WIDTHCUT", "1", 1);
        for (int on = 1; on >= 0; --on) {
            Sink sink; RxPipeline::Callbacks cb{}; cb.ctx = &sink; cb.audio = &Sink::audio;
            RxPipeline rx; rx.start(kFs, 1024, 10.0, 48000, cb);
            rx.setBinauralAm(on != 0);
            rx.setBinauralCoherenceBench(true);   // ★ the detector's LSB→L / USB→R mapping; the comparator (which centres
                                                  //   programme and turns one-sided lines down) has its own suite
            rx.setTune(0.0, RxPipeline::Mode::AM, 10000.0);
            auto z = amIq({{1000.0, 0.3, 0.0}}, 4.0, 25.0, 0.002, 21, kFs);
            const int blk = 8192;
            for (size_t i = 0; i + blk <= z.size(); i += blk) rx.feed(z.data() + i, blk);
            const int t48 = 48000;
            if (on) {
                check(sink.ch == 2, "pipeline, Binaural AM on: channels", sink.ch, "");
                check(rx.binauralAmActive(), "  chain built for Binaural AM", rx.binauralAmActive(), "");
                if ((int)sink.l.size() > t48) {
                    const int o = (int)sink.l.size() - t48;
                    const double l = std::abs(bin(sink.l.data() + o, t48, 1000.0, 48000.0)), r = std::abs(bin(sink.r.data() + o, t48, 1000.0, 48000.0));
                    check(db(r) - db(l) >= 30.0, "  USB-only 1 kHz tone through the pipeline: right over left", db(r) - db(l), "dB");
                } else check(false, "  pipeline produced audio", (double)sink.l.size(), "frames");
            } else {
                check(sink.ch == 1, "pipeline, Binaural AM off: channels (plain AM)", sink.ch, "");
            }
        }
    }

    std::printf("BINAURAL AM IS TWO-SIDED ONLY (b103)\n");
    {   // ★★★ Stuart 12-06 (7305 ECSS-L): one-sided modes keep their own detector — Binaural is refused there
        RxPipeline::Callbacks cb{}; cb.audio = [](void*, const float*, int, int, int) {};
        for (auto md : { RxPipeline::Mode::ECSS_U, RxPipeline::Mode::ECSS_L, RxPipeline::Mode::SAM_U, RxPipeline::Mode::SAM_L }) {
            RxPipeline rx; rx.start(240000.0, 1024, 10.0, 48000, cb);
            rx.setBinauralAm(true);
            rx.setTune(0.0, md, 10000.0);
            std::vector<cf32> z(8192 * 4, cf32{0.01f, 0.0f});
            for (size_t i = 0; i + 8192 <= z.size(); i += 8192) rx.feed(z.data() + i, 8192);
            check(!rx.binauralAmActive(), "  one-sided mode (ECSS-U/L, SAM-U/L) refuses Binaural AM", (double)(int)md, "= mode");
        }
    }

    std::printf("BINAURAL I/Q (BinauralIq, 48 kHz)\n");
    {
        const double fs = 48000.0;
        const int n = (int)fs * 2, w = (int)fs;
        for (int lsb = 0; lsb < 2; ++lsb) {
            double worstPh = 0.0, worstLv = 0.0, worstFold = 0.0;
            for (double f : {60.0, 150.0, 300.0, 600.0, 1000.0, 2000.0, 3000.0, 6000.0, 12000.0}) {
                std::vector<float> x((size_t)n), st((size_t)n * 2), L((size_t)n), R((size_t)n), F((size_t)n);
                for (int i = 0; i < n; ++i) x[(size_t)i] = 0.5f * (float)std::cos(2 * M_PI * f * i / fs);
                BinauralIq b; b.setLowerSideband(lsb != 0); b.process(x.data(), st.data(), n);
                for (int i = 0; i < n; ++i) { L[(size_t)i] = st[2 * (size_t)i]; R[(size_t)i] = st[2 * (size_t)i + 1]; F[(size_t)i] = (L[(size_t)i] + R[(size_t)i]) / (float)M_SQRT2; }
                const auto bl = bin(L.data() + n - w, w, f, fs), br = bin(R.data() + n - w, w, f, fs), bf = bin(F.data() + n - w, w, f, fs);
                double ph = std::arg(br / bl) * 180.0 / M_PI;   // + = R leads
                const double want = lsb ? -90.0 : 90.0;
                worstPh = std::max(worstPh, std::fabs(ph - want));
                worstLv = std::max(worstLv, std::fabs(db(std::abs(bl)) - db(std::abs(br))));
                worstFold = std::max(worstFold, std::fabs(db(std::abs(bf)) - db(0.5)));
            }
            check(worstPh <= 1.0, lsb ? "LSB: right ear LAGS 90°, worst error 60 Hz-12 kHz" : "USB: right ear LEADS 90°, worst error 60 Hz-12 kHz", worstPh, "deg");
            check(worstLv <= 0.05, "  the two ears' level difference (worst)", worstLv, "dB");
            check(worstFold <= 0.1, "  mono fold (L + R) / sqrt2 against the input (worst)", worstFold, "dB");
        }
    }

    std::printf("COST (%% of one core in real time, this machine)\n");
    {
        std::vector<Tone> prog; for (int k = 0; k < 10; ++k) prog.push_back({300.0 + 400.0 * k, 0.04, 0.04});
        auto z = amIq(prog, 20.0, 15.0, 0.003, 31);
        for (int bin2 = 0; bin2 < 2; ++bin2) {
            SyncAm s; s.setBinaural(bin2 != 0); s.configure(Det::SAM, FS, 5000.0);
            std::vector<float> L, R;
            const auto t0 = std::chrono::steady_clock::now();
            runSync(s, z, L, R, bin2 != 0);
            const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::printf("  SyncAm SAM %-13s %6.3f %%\n", bin2 ? "binaural AM" : "mono", 100.0 * sec / 20.0);
        }
        const int n = 48000 * 20;
        std::vector<float> x((size_t)n), st((size_t)n * 2);
        std::mt19937 rng(3); std::normal_distribution<float> g(0.0f, 0.1f);
        for (auto& v : x) v = g(rng);
        BinauralIq b;
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < n; i += 480) b.process(x.data() + i, st.data() + 2 * (size_t)i, 480);
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("  BinauralIq 48 kHz         %6.3f %%   (check %.3f)\n", 100.0 * sec / 20.0, (double)st[1000]);
    }

    std::printf(fails ? "\nFAILED: %d\n" : "\nALL PASS\n", fails);
    return fails ? 1 : 0;
}
