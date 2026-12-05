// tool-programme-snr — ★★★ b102 the AM PROGRAMME SNR (ProgrammeSnrMeter) and its three consumers on a real recording.
//
//   tool-programme-snr <iq.cu8> <label> [mode sam|am|dsb|bin] [bwHz 9000] [rateHz 48000] [wavPrefix startS durS]
//
// The REAL RxPipeline on raw u8 IQ (the carrier at 0 Hz), hiss ease ON (curve D), the loudness leveller ON, and the
// listener's NR as local_sdr_shim.cpp's per-listener path runs it — Adaptive at the web slider's 75 % (strength 0.9375),
// broadcast hint on, the block's AGC gain / carrier, setChannelSnrDb(rx.nrSnrDb(chanSnr)) (fade guard off: the default).
// Run twice: TODAY (setProgrammeSnrBench(true): every consumer on the carrier-based figures, as b101) and PROGRAMME.
// Prints, after 10 s of settling, the median / p10 / p90 of: the display SNR, the channel SNR, the programme SNR (and its
// three bands), what each consumer was GIVEN and what it DECIDED — curve D's shelf (dB), Adaptive NR's strength in use,
// the leveller's gain (dB) and its boost cap's fraction (0 at ≤ 26, 1 at ≥ 38 on its input) — and the CPU.
// VIBE_PS_TRACE=1: a line a second. With a wavPrefix, <prefix>-1-today.wav / -2-programme-snr.wav (mono, 16-bit, the
// excerpt [startS, startS + durS)). ★ SILENT: files only.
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
#include <vector>

using namespace vibedsp;
using M = RxPipeline::Mode;
using Clk = std::chrono::steady_clock;

static void writeWav1(const std::string& path, const std::vector<float>& l, size_t a, size_t b) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::perror(path.c_str()); return; }
    b = std::min(b, l.size()); a = std::min(a, b);
    const uint32_t n = (uint32_t)(b - a), bytes = n * 2, sr = 48000;
    auto w32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto w16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); w32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, f);
    w32(16); w16(1); w16(1); w32(sr); w32(sr * 2); w16(2); w16(16);
    std::fwrite("data", 1, 4, f); w32(bytes);
    for (size_t i = a; i < b; ++i) { const float c = std::max(-1.0f, std::min(1.0f, l[i])); const int16_t s = (int16_t)std::lround(c * 32767.0f); std::fwrite(&s, 2, 1, f); }
    std::fclose(f);
}

struct Row { float t, pk, ch, prog, qf, b0, b1, b2, givenDisp, givenNr, hiss, nrStr, levG, capFrac; };
struct Cap { const RxPipeline* p = nullptr; VoiceNR* nr = nullptr; std::vector<float> fx, out; float lastStr = NAN, lastGiven = NAN; };

static double run(const std::vector<std::complex<float>>& iq, double rate, M mode, bool bin, double bw, bool today, bool nrProg,
                  std::vector<Row>& rows, std::vector<float>& audio) {
    RxPipeline::sProgSnrNr.store(nrProg);   // ★ the Adaptive NR switch (off by default in the product)
    Cap cap;
    RxPipeline::Callbacks cb; cb.ctx = &cap;
    cb.audio = [](void* c, const float* pcm, int frames, int ch, int) {
        auto* k = (Cap*)c;
        k->fx.assign(pcm, pcm + (size_t)frames * ch);
        k->nr->setBroadcastHint(true);
        k->nr->setInputGainDb(k->p->audioGainDb()); k->nr->setCarrierDb(k->p->carrierDb());
        k->nr->setAuto(true);
        k->lastGiven = k->p->nrSnrDb(k->p->chanSnrDb());     // ★ as the shim: rx.nrSnrDb(the channel SNR)
        k->nr->setChannelSnrDb(k->lastGiven);
        if (ch == 2) k->nr->processLinkedInterleaved(k->fx.data(), frames); else k->nr->process(k->fx.data(), frames);
        k->lastStr = k->nr->strengthInUse();
        for (int i = 0; i < frames; ++i) k->out.push_back(ch == 2 ? 0.5f * (k->fx[2 * i] + k->fx[2 * i + 1]) : k->fx[i]);
    };
    RxPipeline p; p.setMeasureThread(false);
    cap.p = &p;
    VoiceNR nr(48000); nr.setStrength(75.0f / 80.0f); cap.nr = &nr;
    p.setHissEase(true);
    p.setProgrammeSnrBench(today);
    p.setBinauralAm(bin);
    p.start(rate, 1024, 20.0, 48000, cb);
    p.setTune(0.0, mode, bw);
    const size_t blk = (size_t)(rate / 10.0);
    double cpu = 0.0;
    for (size_t i = 0; i < iq.size(); i += blk) {
        const int m = (int)std::min(blk, iq.size() - i);
        const auto t0 = Clk::now();
        p.feed(reinterpret_cast<const cf32*>(iq.data() + i), m);
        cpu += std::chrono::duration<double>(Clk::now() - t0).count();
        Row r{};
        r.t = (float)((i + m) / rate);
        r.pk = p.snrPkDb(); r.ch = p.chanSnrDb(); r.prog = p.programmeSnrDb(); r.qf = p.programmeQuadOverFloorDb();
        r.b0 = p.programmeBandSnrDb(0); r.b1 = p.programmeBandSnrDb(1); r.b2 = p.programmeBandSnrDb(2);
        const float pr = p.programmeSnrDb();
        r.givenDisp = (!today && std::isfinite(pr)) ? pr + RxPipeline::kProgDispOffDb : r.pk;
        r.givenNr = cap.lastGiven;
        r.hiss = p.hissEaseDb(); r.nrStr = cap.lastStr; r.levG = p.levellerGainDb();
        r.capFrac = std::isfinite(r.givenDisp) ? std::min(1.0f, std::max(0.0f, (r.givenDisp - LoudnessLeveller::kBoostSnrLo) / (LoudnessLeveller::kBoostSnrHi - LoudnessLeveller::kBoostSnrLo))) : 0.0f;
        rows.push_back(r);
    }
    p.stop();
    const size_t lat = (size_t)nr.latency();
    audio = cap.out;
    audio.erase(audio.begin(), audio.begin() + (long)std::min(lat, audio.size()));
    return cpu;
}

static void stat(const char* name, const std::vector<Row>& rows, float Row::*f) {
    std::vector<float> v;
    for (const Row& r : rows) if (r.t >= 10.0f && std::isfinite(r.*f)) v.push_back(r.*f);
    if (v.empty()) { std::printf("  %-22s  —\n", name); return; }
    std::sort(v.begin(), v.end());
    auto q = [&](double x) { return v[(size_t)(x * (v.size() - 1))]; };
    std::printf("  %-22s med %7.2f   p10 %7.2f   p90 %7.2f\n", name, q(0.5), q(0.1), q(0.9));
}

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: %s iq.cu8 label [sam|am|dsb|bin] [bwHz] [rateHz] [wavPrefix startS durS]\n", argv[0]); return 2; }
    const std::string path = argv[1], label = argv[2];
    const std::string ms = argc > 3 ? argv[3] : "sam";
    const double bw = argc > 4 ? std::atof(argv[4]) : 9000.0;
    const double rate = argc > 5 ? std::atof(argv[5]) : 48000.0;
    const std::string wav = argc > 6 ? argv[6] : "";
    const double ws = argc > 7 ? std::atof(argv[7]) : 30.0, wd = argc > 8 ? std::atof(argv[8]) : 60.0;
    const M mode = ms == "am" ? M::AM : ms == "dsb" ? M::DSB : ms == "bin" ? M::AM : M::SAM;
    const bool bin = ms == "bin";
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { std::perror(path.c_str()); return 1; }
    std::vector<uint8_t> raw;
    { uint8_t buf[65536]; size_t g; while ((g = std::fread(buf, 1, sizeof buf, f)) > 0) raw.insert(raw.end(), buf, buf + g); }
    std::fclose(f);
    std::vector<std::complex<float>> iq(raw.size() / 2);
    for (size_t i = 0; i < iq.size(); ++i) iq[i] = { (raw[2 * i] - 127.5f) / 128.0f, (raw[2 * i + 1] - 127.5f) / 128.0f };
    const double secs = iq.size() / rate;
    std::vector<Row> rt, rp, rn; std::vector<float> at, ap, an;
    const double ct = run(iq, rate, mode, bin, bw, true, false, rt, at);
    const double cp = run(iq, rate, mode, bin, bw, false, false, rp, ap);   // as shipped: curve D + leveller; NR as b101
    run(iq, rate, mode, bin, bw, false, true, rn, an);                       // + Adaptive NR on the programme SNR (the switch)
    // the meter alone, on the raw IQ at its own rate (an upper bound: in the pipeline it runs at the channel rate)
    double cm = 0.0; int mN = 0;
    {
        ProgrammeSnrMeter m; m.setup(rate, 0.5 * bw); mN = m.fftN();
        const auto t0 = Clk::now();
        for (size_t i = 0; i < iq.size(); i += 4800) m.feed(reinterpret_cast<const cf32*>(iq.data() + i), (int)std::min<size_t>(4800, iq.size() - i));
        cm = std::chrono::duration<double>(Clk::now() - t0).count();
    }
    std::printf("== %s (%s, %.0f Hz, %.1f s)\n", label.c_str(), ms.c_str(), bw, secs);
    std::printf(" measurements:\n");
    stat("display SNR (snrPk)", rp, &Row::pk); stat("channel SNR", rp, &Row::ch); stat("PROGRAMME SNR", rp, &Row::prog); stat("  quad floor / rx floor", rp, &Row::qf);
    stat("  prog <1.5k", rp, &Row::b0); stat("  prog 1.5-3k", rp, &Row::b1); stat("  prog >3k", rp, &Row::b2);
    for (int k = 0; k < 3; ++k) {
        const std::vector<Row>& r = k == 2 ? rn : k ? rp : rt;
        std::printf(" %s:\n", k == 2 ? "PROGRAMME SNR + Adaptive NR switch ON" : k ? "PROGRAMME SNR (curve D + leveller; NR as b101)" : "TODAY (carrier figures)");
        stat("curve D given (disp)", r, &Row::givenDisp); stat("curve D shelf dB", r, &Row::hiss);
        stat("NR given (chan)", r, &Row::givenNr); stat("NR strength in use", r, &Row::nrStr);
        stat("leveller cap frac", r, &Row::capFrac); stat("leveller gain dB", r, &Row::levG);
        // how much the decisions MOVE: the RMS of their 1 s steps (pumping would show here)
        double sh = 0, sn = 0; int c = 0;
        for (size_t i = 110; i < r.size(); i += 10) {
            if (!std::isfinite(r[i].nrStr) || !std::isfinite(r[i - 10].nrStr)) continue;
            sh += std::pow(r[i].hiss - r[i - 10].hiss, 2); sn += std::pow(r[i].nrStr - r[i - 10].nrStr, 2); ++c;
        }
        if (c) std::printf("  1 s step RMS: shelf %.3f dB, NR strength %.4f\n", std::sqrt(sh / c), std::sqrt(sn / c));
    }
    std::printf(" CPU: pipeline+NR today %.2f %% of a core, programme %.2f %%; the meter alone at %.0f Hz (N %d) %.3f %%\n",
                100.0 * ct / secs, 100.0 * cp / secs, rate, mN, 100.0 * cm / secs);
    if (std::getenv("VIBE_PS_TRACE"))
        for (size_t i = 9; i < rp.size(); i += 10) {
            const Row& a = rp[i]; const Row& b = rt[std::min(i, rt.size() - 1)];
            std::printf("  t %5.1f pk %5.1f ch %5.1f prog %5.1f [%5.1f %5.1f %5.1f] | hiss %5.2f/%5.2f nr %.2f/%.2f lev %5.2f/%5.2f\n",
                        a.t, a.pk, a.ch, a.prog, a.b0, a.b1, a.b2, b.hiss, a.hiss, b.nrStr, a.nrStr, b.levG, a.levG);
        }
    if (!wav.empty()) {
        const size_t a = (size_t)(ws * 48000), b = (size_t)((ws + wd) * 48000);
        writeWav1(wav + "-1-mono-SAM+NR75-TODAY.wav", at, a, b);
        writeWav1(wav + "-2-mono-SAM+NR75-PROGRAMME-SNR.wav", ap, a, b);
        writeWav1(wav + "-3-mono-SAM+NR75-PROGRAMME-SNR+NR-switch-ON.wav", an, a, b);
    }
    return 0;
}
