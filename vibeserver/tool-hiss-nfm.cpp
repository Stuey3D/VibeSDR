// tool-hiss-nfm — ★★ b101 HISS EASE on NFM VOICE: the evidence (vibedsp/hiss_ease.h kNfm, Stuart 12-04).
//
//   tool-hiss-nfm <speech.wav> [more.wav …] [--wav <dir>]
//
// No weak off-air NFM recording exists in ~/VibeSDR-test-audio, so the signal is made here: each speech file (16-bit mono,
// 48 kHz — e.g. `say -o x.aiff …` then afconvert) FM-modulated as a handheld sends it (750 µs pre-emphasis, clipped to the
// peak deviation, an 88.5 Hz CTCSS at 10 %), at ±2.5 kHz in a 12.5 kHz channel and ±5 kHz in 16 kHz, plus white noise at a
// CNR (carrier over the noise in 12.5 kHz). Through the REAL RxPipeline (NFM, Voice) with AGC New off and on:
//   · per CNR: the channel SNR the ease reads (referred to 12.5 kHz), the display SNR, the settled shelf, and how the
//     2–3 kHz band (the hiss) and the 300 Hz–1 kHz band (the voice) moved, and the quieting (the no-carrier hiss over
//     this CNR's, 300 Hz–3 kHz, measured on an unmodulated carrier);
//   · the NFM guard's verdicts on the speech (any is a false alarm);
//   · an APRS-like burst train (AFSK 1200 / 2200 Hz, 1200 Bd, 0.7 s packets) and a DTMF string at CNR 14: how long after
//     the onset the shelf is 0 dB, and whether the rest of the burst is bit-identical to AGC Old.
// --wav <dir>: writes NFM-<name>_<dev>_cnr<N>_AGC-Old.wav / _AGC-New.wav there. Files only, nothing is played (SILENT).
#include "vibedsp/vibedsp.h"
#include "vibedsp/hiss_ease.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace vibedsp;
using M = RxPipeline::Mode;
using C = std::complex<double>;
static const double FS = 48000.0, FC = 6000.0;

static std::vector<float> readWav(const char* p) {
    std::vector<float> x;
    FILE* f = std::fopen(p, "rb"); if (!f) { std::perror(p); return x; }
    std::fseek(f, 0, SEEK_END); const long n = std::ftell(f); std::fseek(f, 0, SEEK_SET);
    std::vector<unsigned char> b((size_t)n); if (std::fread(b.data(), 1, (size_t)n, f) != (size_t)n) b.clear(); std::fclose(f);
    for (size_t i = 12; i + 8 < b.size();) {
        uint32_t sz; std::memcpy(&sz, &b[i + 4], 4);
        if (!std::memcmp(&b[i], "data", 4)) {
            for (size_t k = i + 8; k + 1 < i + 8 + sz && k + 1 < b.size(); k += 2) { int16_t s; std::memcpy(&s, &b[k], 2); x.push_back(s / 32768.0f); }
            break;
        }
        i += 8 + sz;
    }
    return x;
}
static void writeWav(const std::string& path, const std::vector<float>& x) {
    FILE* f = std::fopen(path.c_str(), "wb"); if (!f) { std::perror(path.c_str()); return; }
    const uint32_t n = (uint32_t)x.size(), bytes = n * 2;
    auto w32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); }; auto w16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); w32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, f);
    w32(16); w16(1); w16(1); w32(48000); w32(96000); w16(2); w16(16); std::fwrite("data", 1, 4, f); w32(bytes);
    for (float v : x) { const int16_t s = (int16_t)std::lround(std::max(-1.0f, std::min(1.0f, v)) * 32767.0f); std::fwrite(&s, 2, 1, f); }
    std::fclose(f);
}
/** Speech → the modulating signal (±1 = the peak deviation): 750 µs pre-emphasis (partial), peak-normalised, 6 dB into the clipper. */
static std::vector<double> speechMod(const std::vector<float>& a) {
    std::vector<double> e(a.size()); double prev = 0, pk = 1e-9;
    for (size_t i = 0; i < a.size(); ++i) { const double y = a[i] + (750e-6 * FS) * (a[i] - prev) * 0.3; prev = a[i]; e[i] = y; pk = std::max(pk, std::fabs(y)); }
    for (auto& v : e) v = std::clamp(v / pk * 2.0, -1.0, 1.0) * 0.9;
    return e;
}
/** An APRS-like train: `gap` s of carrier, then [0.7 s of AFSK (1200 mark / 2200 space, 1200 Bd, NRZI-ish random), `gap` s]… */
static std::vector<double> afskTrain(double secs, double gap, std::vector<std::pair<size_t, size_t>>& bursts) {
    std::mt19937 rng(42); const size_t n = (size_t)(secs * FS); std::vector<double> m(n, 0.0);
    double ph = 0, bitT = 0; bool mark = true;
    for (double t0 = gap; t0 + 0.7 < secs; t0 += 0.7 + gap) {
        const size_t a = (size_t)(t0 * FS), b = (size_t)((t0 + 0.7) * FS); bursts.push_back({ a, b });
        for (size_t i = a; i < b; ++i) {
            bitT += 1200.0 / FS; if (bitT >= 1) { bitT -= 1; if (!(rng() & 1)) mark = !mark; }
            ph += 2 * M_PI * (mark ? 1200.0 : 2200.0) / FS; m[i] = (mark ? 0.55 : 0.9) * std::sin(ph);   // the 2200 tone pre-emphasised
        }
    }
    return m;
}
/** A DTMF string: `gap` s of carrier, then 10 digits (100 ms on, 100 ms off). */
static std::vector<double> dtmfString(double secs, double gap, std::pair<size_t, size_t>& span) {
    const double lo[] = { 697, 770, 852, 941 }, hi[] = { 1209, 1336, 1477, 1633 };
    const size_t n = (size_t)(secs * FS); std::vector<double> m(n, 0.0);
    span = { (size_t)(gap * FS), (size_t)((gap + 2.0) * FS) };
    for (size_t i = span.first; i < span.second; ++i) {
        const double t = (i - span.first) / FS; const int d = (int)(t / 0.2);
        if (std::fmod(t, 0.2) < 0.1) m[i] = 0.4 * std::sin(2 * M_PI * lo[d % 4] * t) + 0.45 * std::sin(2 * M_PI * hi[(d * 3 + 1) % 4] * t);
    }
    return m;
}
static std::vector<std::complex<float>> fmIq(const std::vector<double>& m, double dev, double cnrDb, unsigned seed) {
    std::mt19937 rng(seed); const double np = std::pow(10.0, -cnrDb / 10.0) * FS / HissEase::kNfmRefBwHz;
    std::normal_distribution<double> N(0, std::sqrt(np / 2)); std::vector<std::complex<float>> iq(m.size()); double ph = 0;
    for (size_t i = 0; i < m.size(); ++i) {
        ph += 2 * M_PI * (FC + dev * (m[i] + 0.1 * std::sin(2 * M_PI * 88.5 * i / FS))) / FS;
        const C v = std::polar(1.0, ph) + C(N(rng), N(rng)); iq[i] = { (float)v.real(), (float)v.imag() };
    }
    return iq;
}
struct Run { std::vector<float> y, g, ch, pk; };
static Run run(const std::vector<std::complex<float>>& iq, double bw, bool hiss, bool voice = true) {
    Run r; struct Ctx { Run* r; RxPipeline* p; } ctx{ &r, nullptr };
    RxPipeline::Callbacks cb; cb.ctx = &ctx;
    cb.audio = [](void* c, const float* pcm, int fr, int ch, int) {
        auto* k = (Ctx*)c;
        for (int i = 0; i < fr; ++i) { k->r->y.push_back(pcm[i * ch]); k->r->g.push_back(k->p->hissEaseDb()); }
        k->r->ch.push_back(k->p->chanSnrDb()); k->r->pk.push_back(k->p->snrPkDb());
    };
    RxPipeline p; p.setMeasureThread(false); ctx.p = &p;
    p.start(FS, 1024, 20.0, 48000, cb); p.setNfmVoice(voice); p.setHissEase(hiss); p.setTune(FC, M::NFM, bw);
    for (size_t i = 0; i < iq.size(); i += 960) p.feed(reinterpret_cast<const cf32*>(iq.data() + i), (int)std::min<size_t>(960, iq.size() - i));
    p.stop(); return r;
}
static double bandDb(const std::vector<float>& x, double fromS, double lo, double hi) {
    const int N = 2048; std::vector<cf32> in(N), out(N); ComplexFFT f(N); double acc = 0; int n = 0;
    for (size_t s = (size_t)(fromS * FS); s + N <= x.size(); s += N) {
        for (int i = 0; i < N; ++i) in[i] = cf32(x[s + i] * (float)(0.5 - 0.5 * std::cos(2 * M_PI * i / N)), 0);
        f.forward(in.data(), out.data());
        for (int k = (int)(lo * N / FS); k < (int)(hi * N / FS); ++k) { acc += std::norm(out[k]); ++n; }
    }
    return 10 * std::log10(acc / std::max(1, n) + 1e-30);
}
static float median(const std::vector<float>& v, size_t from) {
    std::vector<float> s; for (size_t i = from; i < v.size(); ++i) if (std::isfinite(v[i])) s.push_back(v[i]);
    if (s.empty()) return NAN; std::sort(s.begin(), s.end()); return s[s.size() / 2];
}
/** The guard's verdicts on `y` (the AGC Old audio), as the pipeline would drive it (the channel SNR per 20 ms). */
static std::string verdicts(const Run& r, double bw) {
    HissEase h; h.configure(FS); h.setFamily(HissEase::Family::Nfm); int n[5] = { 0, 0, 0, 0, 0 }; std::vector<float> x(960);
    for (size_t b = 0; (b + 1) * 960 <= r.y.size() && b < r.ch.size(); ++b) {
        std::copy(r.y.begin() + b * 960, r.y.begin() + (b + 1) * 960, x.begin());
        h.setSnrDb(std::isfinite(r.ch[b]) ? r.ch[b] + (float)(10 * std::log10(bw / HissEase::kNfmRefBwHz)) : NAN);
        const bool before = h.heldOff(); h.process(x.data(), 960, false);
        if (h.heldOff() && !before && h.tonalWhy() >= 1 && h.tonalWhy() <= 4) ++n[h.tonalWhy()];
    }
    std::string s;
    const char* nm[5] = { "", "steady peak", "tone on top", "✗ AFSK", "✗ short tones" };
    for (int i = 1; i <= 4; ++i) if (n[i]) { char b[48]; std::snprintf(b, sizeof b, "%s%d× %s", s.empty() ? "" : ", ", n[i], nm[i]); s += b; }
    return s;
}

int main(int argc, char** argv) {
    std::vector<std::string> files; std::string wavDir;
    for (int i = 1; i < argc; ++i) { if (!std::strcmp(argv[i], "--wav") && i + 1 < argc) wavDir = argv[++i]; else files.push_back(argv[i]); }
    if (files.empty()) { std::fprintf(stderr, "usage: %s speech.wav [more.wav …] [--wav dir]\n", argv[0]); return 2; }
    std::printf("curve: 0 dB at ≥ %.0f dB, -%.0f dB at ≤ %.0f dB (channel SNR in %.1f kHz), corner %.0f Hz\n",
                HissEase::kNfm.snrHi, HissEase::kNfm.maxCutDb, HissEase::kNfm.snrLo, HissEase::kNfmRefBwHz / 1000, HissEase::kNfm.cornerHz);
    for (const auto& file : files) {
        const auto a = readWav(file.c_str()); if (a.size() < FS * 8) { std::fprintf(stderr, "%s: too short\n", file.c_str()); continue; }
        const auto sp = speechMod(a);
        std::string name = file.substr(file.find_last_of('/') + 1); name = name.substr(0, name.find_last_of('.'));
        for (double dev : { 2500.0, 5000.0 }) {
            const double bw = dev > 3000 ? 16000 : 12500;
            std::printf("\n%s  ±%.1f kHz in %.1f kHz (%.1f s)\n  CNR  chanSNR  display  quieting  shelf    2–3 kHz   0.3–1 kHz   guard\n",
                        name.c_str(), dev / 1000, bw / 1000, a.size() / FS);
            const double nz = bandDb(run(fmIq(std::vector<double>(sp.size(), 0.0), dev, -60, 3), bw, false).y, 2, 300, 3000);
            for (double cnr : { 35.0, 30.0, 26.0, 22.0, 18.0, 15.0, 12.0, 10.0, 8.0 }) {
                const auto iq = fmIq(sp, dev, cnr, 7);
                const Run off = run(iq, bw, false), on = run(iq, bw, true);
                const double q = nz - bandDb(run(fmIq(std::vector<double>(sp.size(), 0.0), dev, cnr, 7), bw, false).y, 2, 300, 3000);
                const size_t h = off.ch.size() / 4;
                const float chEq = median(off.ch, h) + (float)(10 * std::log10(bw / HissEase::kNfmRefBwHz));
                std::printf("  %3.0f  %6.1f  %7.1f  %7.1f  %6.2f   %+6.2f dB  %+6.2f dB   %s%s\n", cnr, chEq, median(off.pk, h), q,
                            median(on.g, on.g.size() / 4),
                            bandDb(on.y, 5, 2000, 3000) - bandDb(off.y, 5, 2000, 3000), bandDb(on.y, 5, 300, 1000) - bandDb(off.y, 5, 300, 1000),
                            off.y == on.y ? "bit-identical" : "engaged", (verdicts(off, bw).empty() ? std::string() : "  (guard: " + verdicts(off, bw) + ")").c_str());
                if (!wavDir.empty() && (cnr == 15.0 || cnr == 10.0)) {
                    char b[64]; std::snprintf(b, sizeof b, "_%.1fk_cnr%.0f", dev / 1000, cnr);
                    writeWav(wavDir + "/NFM-" + name + b + "_AGC-Old.wav", off.y); writeWav(wavDir + "/NFM-" + name + b + "_AGC-New.wav", on.y);
                }
            }
        }
    }
    // the data bursts at CNR 14 (the shelf ~ -5 dB between them)
    for (int kind = 0; kind < 2; ++kind) {
        std::vector<std::pair<size_t, size_t>> bursts; std::pair<size_t, size_t> sp;
        const auto m = kind == 0 ? afskTrain(40, 9.0, bursts) : dtmfString(20, 9.0, sp);
        if (kind == 1) bursts.push_back(sp);
        const auto iq = fmIq(m, 2500, 14, 11);
        const Run off = run(iq, 12500, false), on = run(iq, 12500, true);
        std::printf("\n%s at CNR 14 (±2.5 kHz):\n", kind == 0 ? "APRS-like AFSK 1200 / 2200 Hz, 0.7 s packets every 9.7 s" : "a DTMF string (10 digits, 100 ms on / off)");
        for (auto [a, b] : bursts) {
            size_t z = a; while (z < b && on.g[z] != 0.0f) ++z;
            size_t same = z; while (same < b && on.y[same] != off.y[same]) ++same;
            bool identical = true; for (size_t i = same; i < b; ++i) if (on.y[i] != off.y[i]) { identical = false; break; }
            std::printf("  burst at %5.1f s: shelf before %.2f dB → 0 dB after %3.0f ms; the rest of the burst %s\n", a / FS,
                        on.g[a > 960 ? a - 960 : 0], (z - a) * 1000.0 / FS, identical ? "bit-identical to AGC Old" : "✗ CHANGED");
        }
    }
    // NFM RAW: never
    {
        const auto iq = fmIq(speechMod(readWav(files[0].c_str())), 2500, 12, 3);
        std::printf("\nNFM RAW at CNR 12 with AGC New: %s\n", run(iq, 12500, false, false).y == run(iq, 12500, true, false).y ? "bit-identical" : "✗ CHANGED");
    }
    return 0;
}
