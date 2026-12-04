// tool-hiss-replay — ★★ b101 HISS EASE on a real recording (vibedsp/hiss_ease.h; tools/hiss-ease/replay-all.sh runs every evidence recording).
//
//   tool-hiss-replay <iq.cu8> <usb|lsb|am|sam|ecssu|ecssl|nfm> <bwHz> <outPrefix> [seconds] [offsetHz] [nr]
//   (nfm = NFM Voice: the ease reads the channel SNR referred to 12.5 kHz, as RxPipeline does — HissEase::kNfm)
//
// The REAL RxPipeline (channel filter, demod, AGC, resampler, the display SNR meter) on raw u8 IQ (48 kS/s, 0 Hz = the
// dial), its 48 kHz listener audio captured with the meter's display SNR per block; then, offline on that audio:
//   <out>_raw.wav       the audio as today (no ease)
//   <out>_ease.wav      with the hiss ease (as RxPipeline applies it: after the AGC, before any NR)
//   <out>.csv           per 0.25 s: t, snrPk, chanSnr, smoothed SNR, shelf dB, tonal, held off, why, peak, envStd, hump
// With `nr` (Adaptive NR off, strength 0.5 — the server default) also:
//   <out>_nr.wav        NR alone   <out>_ease_nr.wav  ease → NR   <out>_nr_ease.wav  NR → ease
// ★ SILENT: files only, nothing is played.
#include "vibedsp/vibedsp.h"
#include "vibedsp/voice_clean.h"
#include "vibedsp/hiss_ease.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace vibedsp;
using M = RxPipeline::Mode;

static void writeWav(const std::string& path, const std::vector<float>& x, int sr) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::perror(path.c_str()); return; }
    const uint32_t n = (uint32_t)x.size(), bytes = n * 2;
    auto w32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto w16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); w32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, f);
    w32(16); w16(1); w16(1); w32((uint32_t)sr); w32((uint32_t)sr * 2); w16(2); w16(16);
    std::fwrite("data", 1, 4, f); w32(bytes);
    for (float v : x) { const float c = std::max(-1.0f, std::min(1.0f, v)); const int16_t s = (int16_t)std::lround(c * 32767.0f); std::fwrite(&s, 2, 1, f); }
    std::fclose(f);
}

struct Cap { std::vector<float> y; std::vector<float> snrAt; std::vector<float> chanAt; const RxPipeline* p = nullptr; };

int main(int argc, char** argv) {
    if (argc < 5) { std::fprintf(stderr, "usage: %s iq.cu8 mode bwHz outPrefix [seconds] [offsetHz] [nr]\n", argv[0]); return 2; }
    const std::string path = argv[1], ms = argv[2], out = argv[4];
    const double bw = std::atof(argv[3]);
    const double secs = argc > 5 ? std::atof(argv[5]) : 0.0;
    const double off = argc > 6 ? std::atof(argv[6]) : 0.0;
    const bool doNr = argc > 7 && std::strcmp(argv[7], "nr") == 0;
    M mode = M::SSB_USB;
    if (ms == "lsb") mode = M::SSB_LSB; else if (ms == "am") mode = M::AM; else if (ms == "sam") mode = M::SAM;
    else if (ms == "ecssu") mode = M::ECSS_U; else if (ms == "ecssl") mode = M::ECSS_L; else if (ms == "nfm") mode = M::NFM;
    const HissEase::Family fam = RxPipeline::hissFamily(mode, true);
    const float nfmRef = (float)(10.0 * std::log10(std::max(1000.0, bw) / HissEase::kNfmRefBwHz));

    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { std::perror(path.c_str()); return 1; }
    const double FS = 48000.0;
    const size_t maxS = secs > 0 ? (size_t)(secs * FS) : (size_t)-1;
    Cap cap;
    RxPipeline::Callbacks cb; cb.ctx = &cap;
    cb.audio = [](void* c, const float* pcm, int frames, int ch, int) {
        auto* k = (Cap*)c;
        const float s = k->p->snrPkDb(), q = k->p->chanSnrDb();
        for (int i = 0; i < frames; ++i) { k->y.push_back(ch == 2 ? 0.5f * (pcm[2 * i] + pcm[2 * i + 1]) : pcm[i]); k->snrAt.push_back(s); k->chanAt.push_back(q); }
    };
    RxPipeline p; p.setMeasureThread(false);
    cap.p = &p;
    p.start(FS, 1024, 20.0, 48000, cb);
    p.setTune(off, mode, bw);
    std::vector<uint8_t> raw(4800 * 2);
    std::vector<std::complex<float>> iq(4800);
    size_t done = 0;
    while (done < maxS) {
        const size_t want = std::min<size_t>(4800, maxS - done);
        const size_t got = std::fread(raw.data(), 2, want, f);
        if (got == 0) break;
        for (size_t i = 0; i < got; ++i) iq[i] = { (raw[2 * i] - 127.5f) / 128.0f, (raw[2 * i + 1] - 127.5f) / 128.0f };
        p.feed(reinterpret_cast<const cf32*>(iq.data()), (int)got);
        done += got;
    }
    p.stop();
    std::fclose(f);
    const size_t N = cap.y.size();
    std::fprintf(stderr, "%s: %.1f s of IQ, %zu audio samples\n", path.c_str(), done / FS, N);

    // offline: the ease exactly as the pipeline runs it — per block of 960 (20 ms), the block's display SNR
    const int blk = 960;
    auto ease = [&](std::vector<float> x, FILE* csv) {
        HissEase h; h.configure(FS); h.setFamily(fam);
        int nextCsv = 0;
        for (size_t i = 0; i < x.size(); i += blk) {
            const int m = (int)std::min<size_t>(blk, x.size() - i);
            h.setSnrDb(fam == HissEase::Family::Nfm ? cap.chanAt[i] + nfmRef : cap.snrAt[i]);
            h.process(x.data() + i, m, true);
            if (csv && (int)i >= nextCsv) {
                std::fprintf(csv, "%.2f,%.2f,%.2f,%.2f,%.3f,%d,%d,%d,%.2f,%.2f,%.2f\n", i / FS, cap.snrAt[i], cap.chanAt[i],
                             h.smoothedSnrDb(), h.gainDb(), h.tonal() ? 1 : 0, h.heldOff() ? 1 : 0, h.tonalWhy(),
                             h.lastPersistS(), h.lastOccupancy(), h.lastPeakDb());
                nextCsv += (int)(0.25 * FS);
            }
        }
        return x;
    };
    auto nr = [&](std::vector<float> x) {
        VoiceNR v(48000); v.setStrength(0.5f);
        for (size_t i = 0; i < x.size(); i += blk) v.process(x.data() + i, (int)std::min<size_t>(blk, x.size() - i));
        return x;
    };
    FILE* csv = std::fopen((out + ".csv").c_str(), "w");
    std::fprintf(csv, "t,snrPk,chanSnr,snrS,gainDb,tonal,heldOff,why,persistS,occ,peakDb\n");
    const std::vector<float> e = ease(cap.y, csv);
    std::fclose(csv);
    writeWav(out + "_raw.wav", cap.y, 48000);
    writeWav(out + "_ease.wav", e, 48000);
    size_t diff = 0; for (size_t i = 0; i < N; ++i) if (e[i] != cap.y[i]) ++diff;
    std::printf("%s: samples changed by the ease: %zu of %zu (%.2f %%)\n", out.c_str(), diff, N, N ? 100.0 * diff / N : 0.0);
    if (doNr) {
        writeWav(out + "_nr.wav", nr(cap.y), 48000);
        writeWav(out + "_ease_nr.wav", nr(e), 48000);
        writeWav(out + "_nr_ease.wav", ease(nr(cap.y), nullptr), 48000);
    }
    return 0;
}
