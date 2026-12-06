// ★★ b102 BINAURAL AM ON A SHARED DIAL — RxPipeline::setBinauralPair (Stuart 12-05: "decode binaural as the default and
//    then fold back to mono for listeners who dont want it. If it costs extra CPU it is an option when setting up the
//    demodulator"). On REAL off-air IQ (u8, 48 kS/s, 0 Hz = the carrier):
//
//   1. THE MONO IS UNTOUCHED: with the pair being made, the callback's mono is BIT-IDENTICAL to the run without it, in
//      AM (envelope, auto bandwidth off), AM with AUTO, SAM and ECSS-U, with the whistle notch and the hiss ease on.
//   2. THE PAIR IS THERE, every block, the mono's frame count.
//   3. THE PAIR IS b101's BINAURAL AM: against a run with setBinauralAm (the listener's own pipeline) — residual.
//   4. WHY NOT A FOLD (reported, not gated): (L + R) / 2 of the pair against the mono — level, correlation, residual,
//      band levels. The mono's own detector (envelope / MRC-weighted SAM / one sideband for ECSS) is not a fold of the
//      two-sided pair, so non-binaural listeners keep the mono they have, and the pair rides alongside.
//   5. COST: process CPU (user + sys) for the whole recording, pair off vs on → % of one core in real time.
//
//   test-binaural-pair [dir]   (default ~/VibeSDR-test-audio) — files missing ⇒ that recording is skipped, not failed.
// ★ SILENT: files are read and measured in memory, never played.
#include "vibedsp/vibedsp.h"
#include <sys/resource.h>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#ifdef VIBE_HAVE_OPUS
#include <opus/opus.h>
#endif

using vibedsp::RxPipeline;
using M = RxPipeline::Mode;
using cf32 = std::complex<float>;

static int fails = 0, oks = 0;
static void check(bool ok, const std::string& what, double v, const char* unit) {
    std::printf("  %-4s %-66s %10.3f %s\n", ok ? "ok" : "FAIL", what.c_str(), v, unit);
    ok ? ++oks : ++fails;
}
static double cpuSecs() {
    rusage u{}; getrusage(RUSAGE_SELF, &u);
    return u.ru_utime.tv_sec + u.ru_utime.tv_usec * 1e-6 + u.ru_stime.tv_sec + u.ru_stime.tv_usec * 1e-6;
}
static double db(double p) { return 10.0 * std::log10(std::max(p, 1e-30)); }

struct Run { std::vector<float> mono, pl, pr; long blocks = 0, pairBlocks = 0, pairMismatch = 0; int ch = 0; double cpu = 0, secs = 0; };
struct Ctx { RxPipeline* p; Run* r; };

static bool readIq(const std::string& path, std::vector<cf32>& iq) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::vector<uint8_t> raw(1 << 16);
    size_t got;
    while ((got = std::fread(raw.data(), 2, raw.size() / 2, f)) > 0)
        for (size_t i = 0; i < got; ++i) iq.push_back({ (raw[2 * i] - 127.5f) / 128.0f, (raw[2 * i + 1] - 127.5f) / 128.0f });
    std::fclose(f);
    return !iq.empty();
}

/** pairOn: setBinauralPair · binAm: setBinauralAm (b101's own-pipeline Binaural AM) */
static Run run(const std::vector<cf32>& iq, M mode, bool autoBw, bool pairOn, bool binAm) {
    Run r; RxPipeline p; Ctx c{ &p, &r };
    RxPipeline::Callbacks cb{}; cb.ctx = &c;
    cb.audio = [](void* cx, const float* pcm, int frames, int ch, int) {
        Ctx& k = *(Ctx*)cx; Run& r = *k.r; r.ch = ch; ++r.blocks;
        for (int i = 0; i < frames; ++i) {
            if (ch == 2) { r.pl.push_back(pcm[2 * i]); r.pr.push_back(pcm[2 * i + 1]); r.mono.push_back(0.5f * (pcm[2 * i] + pcm[2 * i + 1])); }
            else r.mono.push_back(pcm[i]);
        }
        int n = 0; const float* pr = k.p->binauralPair(n);
        if (pr) {
            ++r.pairBlocks;
            if (n != frames) ++r.pairMismatch;
            for (int i = 0; i < n; ++i) { r.pl.push_back(pr[2 * i]); r.pr.push_back(pr[2 * i + 1]); }
        }
    };
    p.setMeasureThread(false);
    p.setDemodThread(false);
    p.setBinauralAm(binAm);
    p.setBinauralPair(pairOn);   // ★ both before the chain is first built: no extra rebuild that run A would not have
    p.start(48000.0, 1024, 20.0, 48000, cb);
    p.setHetNotch(!std::getenv("BP_NOHET"));
    if (std::getenv("BP_NOHISS")) p.setHissEase(false); else
    p.setHissEase(true);
    p.setAmAutoBandwidth(autoBw);
    p.setTune(0.0, mode, 9000.0);
    const double t0 = cpuSecs();
    const int blk = 4800;
    for (size_t i = 0; i + blk <= iq.size(); i += blk) p.feed(iq.data() + i, blk);
    r.cpu = cpuSecs() - t0;
    r.secs = iq.size() / 48000.0;
    p.stop();
    return r;
}

#ifdef VIBE_HAVE_OPUS
/** CPU seconds to Opus-encode `frames` of mono (ch 1, sent as the always-stereo wire: duplicated) or a pair, as the server's
 *  OpusAudioEncoder does (48 kHz, 2 ch, complexity 6, MUSIC) at opusBitrateFor's rate. */
static double encodeCpu(const std::vector<float>& a, const std::vector<float>* b, int bitrate) {
    int e = 0; OpusEncoder* enc = opus_encoder_create(48000, 2, OPUS_APPLICATION_AUDIO, &e);
    opus_encoder_ctl(enc, OPUS_SET_BITRATE(bitrate)); opus_encoder_ctl(enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_MUSIC));
    opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(6));
    std::vector<int16_t> x(1920); unsigned char out[4000];
    const auto q = [](float v) { const int k = (int)std::lround(v * 32767.0f); return (int16_t)std::max(-32768, std::min(32767, k)); };
    const double t0 = cpuSecs();
    for (size_t o = 0; o + 960 <= a.size(); o += 960) {
        for (int i = 0; i < 960; ++i) { x[2 * i] = q(a[o + i]); x[2 * i + 1] = q(b ? (*b)[o + i] : a[o + i]); }
        (void)opus_encode(enc, x.data(), 960, out, sizeof out);
    }
    const double c = cpuSecs() - t0;
    opus_encoder_destroy(enc);
    return c;
}
#endif

static void bands(const std::vector<float>& x, double out[4]) {
    const int N = 4096; const double fs = 48000.0;
    const double edges[5] = { 300, 2000, 3300, 4500, 7000 };
    std::vector<double> acc(N / 2 + 1, 0.0);
    std::vector<std::complex<double>> X(N);
    for (size_t o = 0; o + N <= x.size(); o += N) {
        // power per band: Hann-windowed single-bin DFTs every 50 Hz across the band
        for (int b = 0; b < 4; ++b) {
            for (double f = edges[b]; f < edges[b + 1]; f += 50.0) {
                std::complex<double> a(0, 0);
                const double w = -2.0 * M_PI * f / fs;
                for (int i = 0; i < N; i += 1) a += (double)x[o + i] * (0.5 - 0.5 * std::cos(2 * M_PI * i / N)) * std::polar(1.0, w * i);
                acc[(size_t)b] += std::norm(a);
            }
        }
        if (o > (size_t)N * 60) break;   // ~5 s is plenty for band shape
    }
    for (int b = 0; b < 4; ++b) out[b] = db(acc[(size_t)b]);
}

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : std::string(std::getenv("HOME") ? std::getenv("HOME") : ".") + "/VibeSDR-test-audio";
    const struct { const char* name; const char* file; } recs[] = {
        { "Caroline 648 (41 dB)", "/am-hiss-caroline-648/mw_648000_48000.cu8" },
        { "MW 630 (spurs, weaker)", "/am-autobw-spikes-630/mw_630000_48000.cu8" },
    };
    const struct { const char* name; M mode; bool autoBw; } modes[] = {
        { "AM", M::AM, false }, { "AM+AUTO", M::AM, true }, { "SAM", M::SAM, false }, { "SAM+AUTO", M::SAM, true },   // ★★★ b103 no ECSS-U: Binaural is two-sided only (test-binaural-am-iq checks the one-sided modes refuse it)
    };
    double cpuOff = 0, cpuOn = 0, secsAll = 0, encMono = 0, encPair = 0, encSecs = 0;
    for (const auto& rc : recs) {
        std::vector<cf32> iq;
        if (!readIq(dir + rc.file, iq)) { std::printf("(skipped: %s — no %s)\n", rc.name, rc.file); continue; }
        if (iq.size() > 48000u * 60u) iq.resize(48000u * 60u);   // a minute is enough
        std::printf("── %s: %.0f s ──\n", rc.name, iq.size() / 48000.0);
        for (const auto& md : modes) {
            const Run a = run(iq, md.mode, md.autoBw, false, false);
            const Run b = run(iq, md.mode, md.autoBw, !std::getenv("BP_AA"), false);
            cpuOff += a.cpu; cpuOn += b.cpu; secsAll += a.secs;
#ifdef VIBE_HAVE_OPUS
            encMono += encodeCpu(b.mono, nullptr, 64000); encPair += encodeCpu(b.pl, &b.pr, 96000); encSecs += a.secs;
#endif
            const std::string tag = std::string(md.name) + ": ";
            check(a.ch == 1 && b.ch == 1, tag + "the callback stays MONO with the pair on", b.ch, "ch");
            bool same = a.mono.size() == b.mono.size();
            size_t firstDiff = 0;
            if (same) for (size_t i = 0; i < a.mono.size(); ++i) if (a.mono[i] != b.mono[i]) { same = false; firstDiff = i; break; }
            check(same, tag + "mono BIT-IDENTICAL with the pair being made (samples)", same ? (double)a.mono.size() : (double)firstDiff, same ? "" : "= first diff");
            check(b.pairBlocks == b.blocks && b.pairMismatch == 0 && b.pl.size() == b.mono.size(),
                  tag + "the pair every block, the mono's count (blocks)", (double)b.pairBlocks, "");
            check(a.pairBlocks == 0, tag + "pair off: none made", (double)a.pairBlocks, "");
            // 3. the pair against b101's own-pipeline Binaural AM
            const Run c = run(iq, md.mode, md.autoBw, false, true);
            const size_t n = std::min(c.pl.size(), b.pl.size());
            double e = 0, s = 0;
            for (size_t i = n / 10; i < n; ++i) { const double dl = b.pl[i] - c.pl[i], dr = b.pr[i] - c.pr[i]; e += dl * dl + dr * dr; s += (double)c.pl[i] * c.pl[i] + (double)c.pr[i] * c.pr[i]; }
            check(c.ch == 2 && db(e / std::max(s, 1e-30)) <= -60.0, tag + "pair = b101 Binaural AM (residual)", db(e / std::max(s, 1e-30)), "dB");
            // 4. the fold against the mono (reported)
            const size_t m = std::min(b.mono.size(), b.pl.size());
            std::vector<float> fold(m);
            double sm = 0, sf = 0, sx = 0, se = 0;
            for (size_t i = 0; i < m; ++i) { fold[i] = 0.5f * (b.pl[i] + b.pr[i]); }
            for (size_t i = m / 10; i < m; ++i) { sm += (double)b.mono[i] * b.mono[i]; sf += (double)fold[i] * fold[i]; sx += (double)b.mono[i] * fold[i]; const double d = fold[i] - b.mono[i]; se += d * d; }
            double bm[4], bf[4];
            std::vector<float> mono(b.mono.begin() + (long)(m / 10), b.mono.begin() + (long)m), fo(fold.begin() + (long)(m / 10), fold.end());
            bands(mono, bm); bands(fo, bf);
            std::printf("       fold vs mono: level %+.2f dB, corr %.3f, residual %.1f dB; bands 0.3-2k %+.2f  2-3.3k %+.2f  3.3-4.5k %+.2f  4.5-7k %+.2f dB\n",
                        db(sf) - db(sm), sx / std::sqrt(std::max(sm * sf, 1e-30)), db(se) - db(sm), bf[0] - bm[0], bf[1] - bm[1], bf[2] - bm[2], bf[3] - bm[3]);
            std::printf("       cpu: pair off %.3f s, on %.3f s for %.0f s of IQ → +%.3f %% of one core\n", a.cpu, b.cpu, a.secs, 100.0 * (b.cpu - a.cpu) / a.secs);
        }
    }
    if (secsAll > 0) {
        std::printf("COST (all runs): mono %.3f %% of one core, mono + pair %.3f %% → the pair +%.3f %%\n",
                    100.0 * cpuOff / secsAll, 100.0 * cpuOn / secsAll, 100.0 * (cpuOn - cpuOff) / secsAll);
    }
#ifdef VIBE_HAVE_OPUS
    if (encSecs > 0 && secsAll > 0) {
        const double dm = 100.0 * cpuOff / secsAll, pr = 100.0 * (cpuOn - cpuOff) / secsAll;
        const double em = 100.0 * encMono / encSecs, ep = 100.0 * encPair / encSecs;
        std::printf("ENCODE: mono 64k %.3f %%, pair 96k %.3f %% of one core\n", em, ep);
        std::printf("THE DIAL (demod + encodes, %% of one core): extras OFF (b101) %.3f · ON, 0 binaural (the pair is made) %.3f · 1 binaural %.3f"
                    " · 3 binaural, same choice (one stream) %.3f · 3 binaural, three different NR choices (three streams; their"
                    " linked NR not counted) %.3f\n", dm + em, dm + pr + em, dm + pr + em + ep, dm + pr + em + ep, dm + pr + em + 3 * ep);
    }
#endif
    std::printf("test-binaural-pair: %d passed, %d failed\n", oks, fails);
    return fails ? 1 : 0;
}
