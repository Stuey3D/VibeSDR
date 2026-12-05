// tool-loudness-level — ★★ b102 the AM family's PROGRAMME LOUDNESS LEVELLER (vibedsp/loudness_leveller.h) on real recordings.
//
//   tool-loudness-level tune <caroline.cu8> <r5.cu8> <outDir>           two 48 kS/s captures, each at its carrier
//   tool-loudness-level tune2 <both.cu8> <outDir> [startS]              ONE 192 kS/s capture: Caroline −22.5, 5 Live +22.5 kHz
//   tool-loudness-level fade <iq.cu8> <outDir> <prefix> [startS] [durS]
//   tool-loudness-level mode <iq.cu8> <rate> <SAM|AM|BIN|USB|LSB|CW|NFM> <offHz> <bwHz> <outDir> <label> [startS durS]
//   tool-loudness-level wfm <programme.wav> <out.wav>                    a 48 kHz programme as a UK FM station sends it → our WFM
//   tool-loudness-level meas <file.wav> a:b …                            BS.1770 loudness of WAV segments
// VIBE_MEAS_HP=150 adds the leveller's 150 Hz high-pass to the meter; VIBE_LEV="fraction,boundDb" overrides the strength.
//
// The REAL RxPipeline with Stuart's chain (hiss ease ON = curve D, AUTO bandwidth, AUTO NOTCH = the whistle notch; the
// listener's Adaptive NR at the web slider's 50 % = strength 0.625, fade guard on, run after the callback as the server
// runs it — linked on Binaural AM's two ears), on raw u8 IQ (48 kS/s, the carrier at 0 Hz). Each chain twice: TODAY (the
// leveller's bench bypass) and WITH the leveller.
//   tune: "tuning across" — 20 s of Caroline to settle (not written), then 30 s Caroline 648, 30 s BBC Radio 5 Live 693,
//         30 s Caroline: each change a retune as the server makes it for a 45 kHz jump (amAutoNewStation + setTune).
//         SAM, and Binaural AM (+ the coherence filter, built in).
//   fade: one fading station, SAM and Binaural AM, today vs the leveller — the leveller must sit still through the fades.
// Prints, per station segment, the BS.1770 integrated loudness (K-weighted, gated −70 / −10 LU; the MEAN of the two ears'
// powers) of the output today and after, the leveller's gain trajectory (mean / std / range after it has settled), the
// fade-held time, and CPU. Writes 16-bit stereo WAVs at the same gain (no normalising) + per-100 ms CSVs.
// ★ SILENT: files only, nothing is played.
#include "vibedsp/vibedsp.h"
#include "vibedsp/voice_clean.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <vector>

using namespace vibedsp;
using M = RxPipeline::Mode;
using Clk = std::chrono::steady_clock;
using IQ = std::vector<std::complex<float>>;

static IQ loadIq(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { std::perror(path.c_str()); std::exit(1); }
    std::vector<uint8_t> raw;
    { uint8_t buf[65536]; size_t g; while ((g = std::fread(buf, 1, sizeof buf, f)) > 0) raw.insert(raw.end(), buf, buf + g); }
    std::fclose(f);
    IQ iq(raw.size() / 2);
    for (size_t i = 0; i < iq.size(); ++i) iq[i] = { (raw[2 * i] - 127.5f) / 128.0f, (raw[2 * i + 1] - 127.5f) / 128.0f };
    return iq;
}
static void writeWav2(const std::string& path, const std::vector<float>& l, const std::vector<float>& r, size_t a, size_t b) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::perror(path.c_str()); return; }
    b = std::min(b, l.size());
    const uint32_t n = (uint32_t)(b - a), bytes = n * 4, sr = 48000;
    auto w32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto w16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); w32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, f);
    w32(16); w16(1); w16(2); w32(sr); w32(sr * 4); w16(4); w16(16);
    std::fwrite("data", 1, 4, f); w32(bytes);
    size_t clip = 0;
    for (size_t i = a; i < b; ++i) for (float v : { l[i], r[i] }) {
        if (std::fabs(v) > 1.0f) ++clip;
        const float c = std::max(-1.0f, std::min(1.0f, v));
        const int16_t s = (int16_t)std::lround(c * 32767.0f); std::fwrite(&s, 2, 1, f);
    }
    std::fclose(f);
    if (clip) std::fprintf(stderr, "  %s: %zu samples clipped\n", path.c_str(), clip);
}

// ── BS.1770-4 integrated loudness at 48 kHz (the standard's own coefficients), the mean of two channels' powers ──
struct KW {
    double z[4] = { 0, 0, 0, 0 };
    float step(float x) {
        static const double b1[3] = { 1.53512485958697, -2.69169618940638, 1.19839281085285 }, a1[2] = { -1.69065929318241, 0.73248077421585 };
        static const double b2[3] = { 1.0, -2.0, 1.0 }, a2[2] = { -1.99004745483398, 0.99007225036621 };
        const double y1 = b1[0] * x + z[0]; z[0] = b1[1] * x - a1[0] * y1 + z[1]; z[1] = b1[2] * x - a1[1] * y1;
        const double y2 = b2[0] * y1 + z[2]; z[2] = b2[1] * y1 - a2[0] * y2 + z[3]; z[3] = b2[2] * y1 - a2[1] * y2;
        return (float)y2;
    }
};
// 100 ms mean squares (K-weighted, mean of the ears) for the whole run
// ★ analysis only (meas, VIBE_MEAS_HP=Hz): an extra 2nd-order Butterworth high-pass on top of K — how much of a station's
//   reading is bass (the ear at headphone level hears far less of it than K-weighting counts)
struct HP2 {
    double b[3] = { 1, 0, 0 }, a[2] = { 0, 0 }, z[2] = { 0, 0 };
    explicit HP2(double fc) {
        if (fc <= 0) return;
        const double K = std::tan(M_PI * fc / 48000.0), Q = std::sqrt(0.5), a0 = 1 + K / Q + K * K;
        b[0] = 1 / a0; b[1] = -2 / a0; b[2] = 1 / a0; a[0] = 2 * (K * K - 1) / a0; a[1] = (1 - K / Q + K * K) / a0;
    }
    float step(float x) { const double y = b[0] * x + z[0]; z[0] = b[1] * x - a[0] * y + z[1]; z[1] = b[2] * x - a[1] * y; return (float)y; }
};
static std::vector<double> kSub(const std::vector<float>& l, const std::vector<float>& r) {
    KW kl, kr; std::vector<double> out; double acc = 0; int n = 0;
    const char* e = std::getenv("VIBE_MEAS_HP"); const double hp = e ? std::atof(e) : 0.0;
    HP2 hl(hp), hr(hp);
    for (size_t i = 0; i < l.size(); ++i) {
        const float a = hl.step(kl.step(l[i])), b = hr.step(kr.step(r[i]));
        acc += 0.5 * ((double)a * a + (double)b * b);
        if (++n == 4800) { out.push_back(acc / 4800); acc = 0; n = 0; }
    }
    return out;
}
static double lufs(double p) { return -0.691 + 10.0 * std::log10(p + 1e-30); }
// integrated loudness over sub-blocks [s0, s1) — 400 ms blocks every 100 ms, gated −70 abs, −10 rel
static double integrated(const std::vector<double>& sub, size_t s0, size_t s1) {
    std::vector<double> blk;
    for (size_t i = s0; i + 4 <= s1 && i + 4 <= sub.size(); ++i) blk.push_back(0.25 * (sub[i] + sub[i + 1] + sub[i + 2] + sub[i + 3]));
    double s = 0; int n = 0;
    for (double p : blk) if (lufs(p) > -70) { s += p; ++n; }
    if (!n) return NAN;
    const double rel = lufs(s / n) - 10.0;
    s = 0; n = 0;
    for (double p : blk) if (lufs(p) > -70 && lufs(p) > rel) { s += p; ++n; }
    return n ? lufs(s / n) : NAN;
}
// short-term (3 s) loudness at each 100 ms
static double shortTerm(const std::vector<double>& sub, size_t i) {
    if (i + 1 < 30) return NAN;
    double s = 0; for (size_t k = i + 1 - 30; k <= i; ++k) s += sub[k];
    return lufs(s / 30);
}

struct Seg { const IQ* iq; size_t a, b; const char* name; double offHz = 0.0; };
struct Run { std::vector<float> l, r; std::vector<float> gDb, lev, car, snr; std::vector<int> st; double cpu = 0; };
struct Cap { Run* o; const RxPipeline* p; VoiceNR* nr; std::vector<float> fx; size_t next = 0; bool bcast = true; };

static const float kNr50 = 50.0f / 80.0f;

static Run runChain(const std::vector<Seg>& segs, bool binaural, bool leveller, double rate = 48000.0, bool nrOn = true,
                    int forceMode = -1, double bw = 9000.0) {
    Run o;
    Cap cap; cap.o = &o;
    std::unique_ptr<VoiceNR> nr(new VoiceNR(48000));
    nr->setStrength(kNr50);
    cap.nr = nrOn ? nr.get() : nullptr;
    RxPipeline::Callbacks cb; cb.ctx = &cap;
    cb.audio = [](void* c, const float* pcm, int frames, int ch, int) {
        auto* k = (Cap*)c;
        if (k->nr) {
            k->fx.assign(pcm, pcm + (size_t)frames * ch);
            k->nr->setBroadcastHint(k->bcast);
            k->nr->setInputGainDb(k->p->audioGainDb()); k->nr->setCarrierDb(k->p->carrierDb());
            k->nr->setAuto(true); k->nr->setChannelSnrDb(k->p->chanSnrDb());   // ★ Adaptive NR, as Stuart runs it
            if (ch == 2) k->nr->processLinkedInterleaved(k->fx.data(), frames); else k->nr->process(k->fx.data(), frames);
            pcm = k->fx.data();
        }
        for (int i = 0; i < frames; ++i) {
            if (ch == 2) { k->o->l.push_back(pcm[2 * i]); k->o->r.push_back(pcm[2 * i + 1]); }
            else { k->o->l.push_back(pcm[i]); k->o->r.push_back(pcm[i]); }
        }
        while (k->next + 4800 <= k->o->l.size()) {   // per 100 ms of output: the leveller's readouts
            k->o->gDb.push_back(k->p->levellerGainDb()); k->o->lev.push_back(k->p->levellerLufs());
            k->o->st.push_back(k->p->levellerState()); k->o->car.push_back(k->p->carrierDb()); k->o->snr.push_back(k->p->snrPkDb());
            k->next += 4800;
        }
    };
    RxPipeline p; p.setMeasureThread(false);
    cap.p = &p;
    p.setHissEase(true);               // curve D
    p.setBinauralAm(binaural);         // + the coherence filter, built in
    p.setAmAutoBandwidth(true);        // AUTO
    p.setHetNotch(true);               // AUTO NOTCH
    p.setLoudnessLevellerBench(!leveller);
    const M mode = forceMode >= 0 ? (M)forceMode : binaural ? M::AM : M::SAM;
    cap.bcast = RxPipeline::isAmFamily(mode);   // the NR's broadcast (music) hint: AM in a broadcast band only
    p.start(rate, rate > 96000.0 ? 4096 : 1024, 20.0, 48000, cb);
    p.setTune(segs[0].offHz, mode, bw);
    const auto t0 = Clk::now();
    for (size_t s = 0; s < segs.size(); ++s) {
        if (s > 0) { p.amAutoNewStation(); p.setTune(segs[s].offHz, mode, bw); }   // a 45 kHz jump: a new station
        const IQ& iq = *segs[s].iq;
        const size_t blk = (size_t)(rate / 10);
        for (size_t i = segs[s].a; i < segs[s].b; i += blk) {
            const int m = (int)std::min<size_t>(blk, segs[s].b - i);
            p.feed(reinterpret_cast<const cf32*>(iq.data() + i), m);
        }
    }
    o.cpu = std::chrono::duration<double>(Clk::now() - t0).count();
    if (binaural && !p.binauralAmActive()) std::fprintf(stderr, "!! binaural AM did not become active\n");
    p.stop();
    if (nrOn) {
        const size_t lat = (size_t)nr->latency();
        for (auto* v : { &o.l, &o.r }) { const size_t n = v->size(); v->erase(v->begin(), v->begin() + (long)std::min(lat, n)); v->resize(n, 0.0f); }
    }
    return o;
}

static void gainStats(const Run& r, size_t s0, size_t s1, double& mean, double& sd, double& lo, double& hi, double& held) {
    double s = 0, s2 = 0; int n = 0, h = 0; lo = 1e9; hi = -1e9;
    for (size_t i = s0; i < s1 && i < r.gDb.size(); ++i) { const double g = r.gDb[i]; s += g; s2 += g * g; ++n; lo = std::min(lo, g); hi = std::max(hi, g); h += r.st[i] & 1; }
    mean = n ? s / n : 0; sd = n ? std::sqrt(std::max(0.0, s2 / n - mean * mean)) : 0; held = n ? 0.1 * h : 0;
}

static void writeCsv(const std::string& path, const Run& today, const Run& lev) {
    const auto st = kSub(today.l, today.r), sl = kSub(lev.l, lev.r);
    FILE* q = std::fopen(path.c_str(), "w");
    std::fprintf(q, "t,lev_gain_db,lev_level_lufs,held,fast,carrier_db,snr_db,shortterm_today,shortterm_lev\n");
    for (size_t i = 0; i < lev.gDb.size(); ++i)
        std::fprintf(q, "%.1f,%.2f,%.2f,%d,%d,%.2f,%.1f,%.2f,%.2f\n", i * 0.1, lev.gDb[i], lev.lev[i], lev.st[i] & 1, (lev.st[i] >> 1) & 1,
                     lev.car[i], lev.snr[i], i < st.size() ? shortTerm(st, i) : NAN, i < sl.size() ? shortTerm(sl, i) : NAN);
    std::fclose(q);
}

static void doTune(const std::vector<Seg>& segs, double rate, const std::string& dir) {
    for (int bin = 0; bin < 2; ++bin) {
        const Run t = runChain(segs, bin, false, rate), L = runChain(segs, bin, true, rate);
        const char* nm = bin ? "Binaural-AM-coherence" : "SAM";
        const auto st = kSub(t.l, t.r), sl = kSub(L.l, L.r);
        std::printf("\n== %s (hiss ease D, AUTO BW, AUTO NOTCH, Adaptive NR 50 %%) ==\n", nm);
        std::printf("CPU: today %.3f s, leveller %.3f s for 110 s (%.2f vs %.2f %% of a core, IQ at %.0f kS/s)\n", t.cpu, L.cpu, 100 * t.cpu / 110, 100 * L.cpu / 110, rate / 1000);
        size_t off = 0;
        for (size_t s = 0; s < segs.size(); ++s) {
            const size_t n = (size_t)((segs[s].b - segs[s].a) / (rate / 10));   // 100 ms units
            const size_t a = off, b = off + n; off += n;
            if (s == 0) continue;
            const double lt = integrated(st, a, b), ll = integrated(sl, a, b);
            const double ltS = integrated(st, a + 80, b), llS = integrated(sl, a + 80, b);   // after the first 8 s
            double gm, gsd, glo, ghi, held; gainStats(L, a + 80, b, gm, gsd, glo, ghi, held);
            // time to arrive: the first 100 ms after the change from which the gain stays within 1 dB of its settled mean
            size_t arr = b; for (size_t i = b; i-- > a;) { if (std::fabs(L.gDb[i] - gm) > 1.0) break; arr = i; }
            double snr = 0; int ns = 0; for (size_t i = a; i < b && i < L.snr.size(); ++i) if (std::isfinite(L.snr[i])) { snr += L.snr[i]; ++ns; }
            std::printf("  %-14s today %6.2f LUFS (settled %6.2f) | leveller %6.2f (settled %6.2f) | gain settled %+5.2f dB sd %.2f range %+.2f…%+.2f, within 1 dB after %.1f s; held %.1f s; SNR %.1f\n",
                        segs[s].name, lt, ltS, ll, llS, gm, gsd, glo, ghi, (arr - a) * 0.1, held, ns ? snr / ns : NAN);
        }
        const size_t w0 = (size_t)((segs[0].b - segs[0].a) / rate * 48000), w1 = w0 + 90 * 48000;
        writeWav2(dir + "/tune-across-" + nm + "-1-today.wav", t.l, t.r, w0, w1);
        writeWav2(dir + "/tune-across-" + nm + "-2-leveller.wav", L.l, L.r, w0, w1);
        writeCsv(dir + "/tune-across-" + nm + ".csv", t, L);
    }
}

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s tune car.cu8 r5.cu8 outDir | fade iq.cu8 outDir prefix [startS] [durS]\n", argv[0]); return 2; }
    const std::string cmd = argv[1];
    if (const char* e = std::getenv("VIBE_LEV")) {   // "fraction,boundDb": the gentler / stronger renders
        float fr = 0, bd = 0;
        if (std::sscanf(e, "%f,%f", &fr, &bd) == 2) { LoudnessLeveller::benchStrength(fr, bd); std::fprintf(stderr, "leveller: fraction %.2f, bound ±%.1f dB\n", fr, bd); }
    }
    if (cmd == "tune" && argc >= 5) {
        const IQ car = loadIq(argv[2]), r5 = loadIq(argv[3]);
        const std::string dir = argv[4];
        mkdir(dir.c_str(), 0755);
        const size_t S = 48000;
        const std::vector<Seg> segs = {
            { &car, 20 * S, 40 * S, "settle (not written)" },
            { &car, 40 * S, 70 * S, "Caroline 648" },
            { &r5, 30 * S, 60 * S, "BBC R5 693" },
            { &car, 70 * S, 100 * S, "Caroline 648" },
        };
        doTune(segs, 48000.0, dir);
        return 0;
    }
    if (cmd == "tune2" && argc >= 4) {   // ONE capture holding both: 192 kS/s, Caroline at −22.5 kHz, 5 Live at +22.5 kHz
        const IQ iq = loadIq(argv[2]);
        const std::string dir = argv[3];
        mkdir(dir.c_str(), 0755);
        const size_t S = 192000;
        const double base = argc > 4 ? std::atof(argv[4]) : 0.0;   // where in the capture to start (s)
        const size_t b0 = (size_t)(base * S);
        const std::vector<Seg> segs = {
            { &iq, b0, b0 + 20 * S, "settle (not written)", -22500.0 },
            { &iq, b0 + 20 * S, b0 + 50 * S, "Caroline 648", -22500.0 },
            { &iq, b0 + 50 * S, b0 + 80 * S, "BBC R5 693", 22500.0 },
            { &iq, b0 + 80 * S, b0 + 110 * S, "Caroline 648", -22500.0 },
        };
        if (segs.back().b > iq.size()) { std::fprintf(stderr, "capture too short\n"); return 1; }
        doTune(segs, 192000.0, dir);
        return 0;
    }
    if (cmd == "wfm" && argc >= 4) {   // wfm <programme.wav 48k stereo> <out.wav> — the programme as a UK FM station sends it
        // (50 µs pre-emphasis, the audio's peaks at 90 % of 75 kHz, hard-limited at 100 %, 10 % pilot, standard stereo
        // budget) through the real RxPipeline in WFM: our WFM output's loudness for the same programme as the DAB feed.
        FILE* f = std::fopen(argv[2], "rb");
        if (!f) { std::perror(argv[2]); return 1; }
        std::vector<uint8_t> raw; { uint8_t buf[65536]; size_t g; while ((g = std::fread(buf, 1, sizeof buf, f)) > 0) raw.insert(raw.end(), buf, buf + g); }
        std::fclose(f);
        size_t p = 12, data = 0, len = 0;
        while (p + 8 <= raw.size()) { const uint32_t sz = raw[p + 4] | raw[p + 5] << 8 | raw[p + 6] << 16 | (uint32_t)raw[p + 7] << 24;
            if (!std::memcmp(&raw[p], "data", 4)) { data = p + 8; len = sz; break; } p += 8 + sz; }
        len = std::min(len, raw.size() - data);
        const size_t n = len / 4;
        std::vector<float> L(n), R(n);
        for (size_t i = 0; i < n; ++i) { const int16_t* s = (const int16_t*)&raw[data + i * 4]; L[i] = s[0] / 32768.0f; R[i] = s[1] / 32768.0f; }
        // pre-emphasis 50 µs at 48 kHz (first-order: y = x + k (x − x[-1]) with k = τ·fs, bounded to the 15 kHz band by the
        // pipeline's own filter after the discriminator)
        const double k = 50e-6 * 48000.0;
        std::vector<float> pl(n), pr(n); float xl = 0, xr = 0; double pk = 0;
        for (size_t i = 0; i < n; ++i) { pl[i] = (float)(L[i] + k * (L[i] - xl)); pr[i] = (float)(R[i] + k * (R[i] - xr)); xl = L[i]; xr = R[i];
            pk = std::max(pk, (double)std::max(std::fabs(pl[i] + pr[i]) * 0.5f, std::max(std::fabs(pl[i]), std::fabs(pr[i])))); }
        std::vector<float> mags; for (size_t i = 0; i < n; i += 7) mags.push_back(std::max(std::fabs(pl[i]), std::fabs(pr[i])));
        std::sort(mags.begin(), mags.end());
        const double ref = mags[(size_t)(mags.size() * 0.999)];   // the 99.9th percentile → 90 % (the rest is limited)
        const double fs = 960000.0, dev = 75000.0; const int up = 20;
        std::vector<cf32> iq(n * up);
        double ph = 0;
        for (size_t i = 0; i < n; ++i) for (int u = 0; u < up; ++u) {
            const size_t j = i * up + u; const double t = j / fs, fr = (double)u / up;
            const size_t i1 = std::min(n - 1, i + 1);
            double l = (pl[i] + (pl[i1] - pl[i]) * fr) / ref, r = (pr[i] + (pr[i1] - pr[i]) * fr) / ref;
            l = std::max(-1.0, std::min(1.0, l)); r = std::max(-1.0, std::min(1.0, r));
            const double mpx = 0.45 * (l + r) + 0.10 * std::sin(2 * M_PI * 19000.0 * t) + 0.45 * (l - r) * std::sin(2 * M_PI * 38000.0 * t);
            ph += 2 * M_PI * dev * mpx / fs; if (ph > 1e6) ph -= 2 * M_PI * std::floor(ph / (2 * M_PI));
            iq[j] = cf32((float)std::cos(ph), (float)std::sin(ph));
        }
        struct Out { std::vector<float> l, r; } o;
        RxPipeline::Callbacks cb; cb.ctx = &o;
        cb.audio = [](void* c, const float* pcm, int frames, int ch, int) {
            auto* k2 = (Out*)c;
            for (int i = 0; i < frames; ++i) { k2->l.push_back(pcm[ch == 2 ? 2 * i : i]); k2->r.push_back(pcm[ch == 2 ? 2 * i + 1 : i]); }
        };
        RxPipeline rx; rx.setMeasureThread(false);
        rx.start(fs, 4096, 20.0, 48000, cb);
        rx.setTune(0.0, M::WFM, 250000.0);
        for (size_t i = 0; i < iq.size(); i += 96000) rx.feed(iq.data() + i, (int)std::min<size_t>(96000, iq.size() - i));
        rx.stop();
        const auto si = kSub(L, R), so = kSub(o.l, o.r);
        double pkO = 0; for (size_t i = 48000; i < o.l.size(); ++i) pkO = std::max(pkO, (double)std::max(std::fabs(o.l[i]), std::fabs(o.r[i])));
        std::printf("programme (DAB PCM) %.2f LUFS → our WFM output %.2f LUFS (from 2 s), peak %.2f dBFS\n",
                    integrated(si, 20, si.size()), integrated(so, 20, so.size()), 20 * std::log10(pkO + 1e-9));
        writeWav2(argv[3], o.l, o.r, 0, o.l.size());
        return 0;
    }
    if (cmd == "mode" && argc >= 9) {   // mode <iq.cu8> <rate> <SAM|AM|USB|LSB|CW|NFM|BIN> <offHz> <bwHz> <outDir> <label> [startS durS]
        const IQ iq = loadIq(argv[2]);
        const double rate = std::atof(argv[3]); const std::string mn = argv[4];
        const double off = std::atof(argv[5]), bw = std::atof(argv[6]);
        const std::string dir = argv[7], lab = argv[8];
        const double startS = argc > 9 ? std::atof(argv[9]) : 0.0, durS = argc > 10 ? std::atof(argv[10]) : 1e9;
        const M m = mn == "USB" ? M::SSB_USB : mn == "LSB" ? M::SSB_LSB : mn == "CW" ? M::CW : mn == "NFM" ? M::NFM : mn == "AM" || mn == "BIN" ? M::AM : M::SAM;
        mkdir(dir.c_str(), 0755);
        const std::vector<Seg> segs = { { &iq, 0, iq.size(), "whole", off } };
        const double secs = iq.size() / rate;
        const Run t = runChain(segs, mn == "BIN", false, rate, true, (int)m, bw), L = runChain(segs, mn == "BIN", true, rate, true, (int)m, bw);
        const auto st = kSub(t.l, t.r), sl = kSub(L.l, L.r);
        const size_t n = std::min(st.size(), L.gDb.size());
        double gm, gsd, glo, ghi, held; gainStats(L, 100, n, gm, gsd, glo, ghi, held);
        double maxStep1s = 0;
        for (size_t i = 10; i < n; ++i) if (!(L.st[i] & 2) && !(L.st[i - 10] & 2)) maxStep1s = std::max(maxStep1s, (double)std::fabs(L.gDb[i] - L.gDb[i - 10]));
        double peakT = 0, peakL = 0; for (size_t i = 0; i < t.l.size(); ++i) { peakT = std::max(peakT, (double)std::fabs(t.l[i])); peakL = std::max(peakL, (double)std::fabs(L.l[i])); }
        std::printf("%-28s %-4s today %6.2f LUFS | leveller %6.2f | gain after 10 s %+5.2f sd %.2f range %+.2f…%+.2f, largest 1 s move %.2f; held %.1f s | peak %.2f → %.2f dBFS | CPU %.2f → %.2f %%\n",
                    lab.c_str(), mn.c_str(), integrated(st, 0, n), integrated(sl, 0, n), gm, gsd, glo, ghi, maxStep1s, held,
                    20 * std::log10(peakT + 1e-9), 20 * std::log10(peakL + 1e-9), 100 * t.cpu / secs, 100 * L.cpu / secs);
        const size_t a = (size_t)(startS * 48000), b = std::min(t.l.size(), (size_t)((startS + std::min(durS, 1e5)) * 48000));
        writeWav2(dir + "/" + lab + "-1-today.wav", t.l, t.r, a, b);
        writeWav2(dir + "/" + lab + "-2-leveller.wav", L.l, L.r, a, b);
        writeCsv(dir + "/" + lab + ".csv", t, L);
        return 0;
    }
    if (cmd == "fade" && argc >= 5) {
        const IQ iq = loadIq(argv[2]);
        const std::string dir = argv[3], pre = argv[4];
        const double startS = argc > 5 ? std::atof(argv[5]) : 30.0, durS = argc > 6 ? std::atof(argv[6]) : 75.0;
        mkdir(dir.c_str(), 0755);
        const std::vector<Seg> segs = { { &iq, 0, iq.size(), "fading station" } };
        const double secs = iq.size() / 48000.0;
        for (int bin = 0; bin < 2; ++bin) {
            const Run t = runChain(segs, bin, false), L = runChain(segs, bin, true);
            const char* nm = bin ? "Binaural-AM-coherence" : "SAM";
            const auto st = kSub(t.l, t.r), sl = kSub(L.l, L.r);
            const size_t n = std::min(st.size(), L.gDb.size());
            double gm, gsd, glo, ghi, held; gainStats(L, 80, n, gm, gsd, glo, ghi, held);
            // the gain's movement while held (must be 0) and its largest move in any 1 s
            double heldMove = 0, maxStep1s = 0;
            for (size_t i = 1; i < n; ++i) if ((L.st[i] & 1) && (L.st[i - 1] & 1)) heldMove = std::max(heldMove, (double)std::fabs(L.gDb[i] - L.gDb[i - 1]));
            for (size_t i = 10; i < n; ++i) if (!(L.st[i] & 2) && !(L.st[i - 10] & 2)) maxStep1s = std::max(maxStep1s, (double)std::fabs(L.gDb[i] - L.gDb[i - 10]));
            std::printf("\n== %s fade file %s (%.0f s) ==\n", nm, argv[2], secs);
            std::printf("  loudness: today %.2f LUFS, leveller %.2f | gain after 8 s: mean %+.2f sd %.2f range %+.2f…%+.2f; largest 1 s move %.2f dB; held in fades %.1f s; move while held %.3f dB\n",
                        integrated(st, 0, n), integrated(sl, 0, n), gm, gsd, glo, ghi, maxStep1s, held, heldMove);
            std::printf("  CPU: today %.2f %%, leveller %.2f %% of a core\n", 100 * t.cpu / secs, 100 * L.cpu / secs);
            const size_t a = (size_t)(startS * 48000), b = (size_t)((startS + durS) * 48000);
            writeWav2(dir + "/" + pre + nm + "-1-today.wav", t.l, t.r, a, b);
            writeWav2(dir + "/" + pre + nm + "-2-leveller.wav", L.l, L.r, a, b);
            writeCsv(dir + "/" + pre + nm + ".csv", t, L);
        }
        return 0;
    }
    if (cmd == "meas" && argc >= 3) {   // meas <file.wav> a:b … — BS.1770 integrated loudness of 16-bit 48 kHz WAV segments
        FILE* f = std::fopen(argv[2], "rb");
        if (!f) { std::perror(argv[2]); return 1; }
        std::vector<uint8_t> raw; { uint8_t buf[65536]; size_t g; while ((g = std::fread(buf, 1, sizeof buf, f)) > 0) raw.insert(raw.end(), buf, buf + g); }
        std::fclose(f);
        int ch = raw[22] | raw[23] << 8; size_t p = 12, data = 0, len = 0;
        while (p + 8 <= raw.size()) { const uint32_t sz = raw[p + 4] | raw[p + 5] << 8 | raw[p + 6] << 16 | (uint32_t)raw[p + 7] << 24;
            if (!std::memcmp(&raw[p], "data", 4)) { data = p + 8; len = sz; break; } p += 8 + sz; }
        len = std::min(len, raw.size() - data);
        const size_t n = len / 2 / ch;
        std::vector<float> l(n), r(n);
        for (size_t i = 0; i < n; ++i) { const int16_t* s = (const int16_t*)&raw[data + i * 2 * ch]; l[i] = s[0] / 32768.0f; r[i] = s[ch > 1 ? 1 : 0] / 32768.0f; }
        const auto sub = kSub(l, r);
        for (int k = 3; k < argc; ++k) {
            double a, b; if (std::sscanf(argv[k], "%lf:%lf", &a, &b) != 2) continue;
            double e = 0; for (size_t i = (size_t)(a * 48000); i < std::min(n, (size_t)(b * 48000)); ++i) e += 0.5 * ((double)l[i] * l[i] + (double)r[i] * r[i]);
            std::printf("  %6.1f-%6.1f s  %6.2f LUFS  rms %6.2f dBFS\n", a, b, integrated(sub, (size_t)(a * 10), (size_t)(b * 10)),
                        10 * std::log10(e / ((b - a) * 48000) + 1e-30));
        }
        return 0;
    }
    std::fprintf(stderr, "bad arguments\n");
    return 2;
}
