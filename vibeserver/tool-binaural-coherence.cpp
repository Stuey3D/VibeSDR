// tool-binaural-coherence — ★★ b102 the Binaural AM COHERENCE hiss filter (vibedsp/binaural_coherence.h) on a real recording.
//
//   tool-binaural-coherence <iq.cu8> <outDir> <prefix> [startS] [durS] [bwHz]
//
// The REAL RxPipeline (channel filter, coherent detector, linked AGC, resampler, hiss ease ON = curve D as shipped) on raw
// u8 IQ (48 kS/s, the carrier at 0 Hz), run twice: Binaural AM (setBinauralAm) and SAM mono. The whole file runs (so the
// AGC / PLL / ease are settled), then the excerpt [startS, startS + durS) is written. On the binaural audio, offline, as
// the host would run it after the pipeline's callback:
//   <prefix>1-binaural-today.wav        Binaural AM as it ships
//   <prefix>2-binaural-side-reduced.wav  BinauralCoherence::SideReduce (the side −10 dB)
//   <prefix>3-coherence-gentle.wav       BinauralCoherence::Gentle
//   <prefix>4-coherence-stronger.wav     BinauralCoherence::Stronger
//   <prefix>5-SAM-mono-today.wav         SAM mono as it ships (both ears the same)
// and, for the analysis only (outDir/analysis/): the full-length float32 interleaved stereo of each of those plus
// Stronger with the FADE GUARD OFF, the carrier level, and per-frame diagnostics (relax, gain, coherence).
// The carrier's level for the fade guard: |mean IQ| over 10 ms (the carrier is at 0 Hz), dB — what SyncAm would hand on.
// Every file has the coherence stage's latency removed (the same excerpt sample-for-sample across all five).
// ★ SILENT: files only, nothing is played. Prints the CPU of the pipeline and of each stage on this core.
#include "vibedsp/vibedsp.h"
#include "vibedsp/binaural_coherence.h"

#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <vector>

using namespace vibedsp;
using M = RxPipeline::Mode;
using Clk = std::chrono::steady_clock;

static void writeWav2(const std::string& path, const std::vector<float>& l, const std::vector<float>& r, size_t a, size_t b) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::perror(path.c_str()); return; }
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
static void writeF32(const std::string& path, const std::vector<float>& l, const std::vector<float>& r) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::perror(path.c_str()); return; }
    std::vector<float> il(l.size() * 2);
    for (size_t i = 0; i < l.size(); ++i) { il[2 * i] = l[i]; il[2 * i + 1] = r[i]; }
    std::fwrite(il.data(), 4, il.size(), f);
    std::fclose(f);
}

struct Cap { std::vector<float> l, r; };

static double runPipe(const std::vector<std::complex<float>>& iq, bool binaural, double bw, Cap& cap) {
    RxPipeline::Callbacks cb; cb.ctx = &cap;
    cb.audio = [](void* c, const float* pcm, int frames, int ch, int) {
        auto* k = (Cap*)c;
        for (int i = 0; i < frames; ++i) {
            if (ch == 2) { k->l.push_back(pcm[2 * i]); k->r.push_back(pcm[2 * i + 1]); }
            else { k->l.push_back(pcm[i]); k->r.push_back(pcm[i]); }
        }
    };
    RxPipeline p; p.setMeasureThread(false);
    p.setHissEase(true);            // ★ curve D, the shipping hiss setting
    p.setBinauralAm(binaural);
    p.start(48000.0, 1024, 20.0, 48000, cb);
    p.setTune(0.0, binaural ? M::AM : M::SAM, bw);
    const auto t0 = Clk::now();
    for (size_t i = 0; i < iq.size(); i += 4800) {
        const int m = (int)std::min<size_t>(4800, iq.size() - i);
        p.feed(reinterpret_cast<const cf32*>(iq.data() + i), m);
    }
    const double s = std::chrono::duration<double>(Clk::now() - t0).count();
    if (binaural && !p.binauralAmActive()) std::fprintf(stderr, "!! binaural AM did not become active\n");
    p.stop();
    return s;
}

struct Run { std::vector<float> l, r; double cpu = 0; std::vector<float> relax, gain, prog, coh; };

static Run runStage(const Cap& in, BinauralCoherence::Mode mode, bool guard, const std::vector<float>& carDb, bool chain = true) {
    Run o; o.l = in.l; o.r = in.r;
    BinauralCoherence bc(48000);
    bc.setMode(mode); bc.setFadeGuard(guard); bc.setBinauralAmChain(chain);
    // calibration sweeps only: VIBE_BC_GENTLE / VIBE_BC_STRONGER = "floorDb,beta,tauS,halfBins,upS,downS"
    if (const char* e = std::getenv(mode == BinauralCoherence::Mode::Gentle ? "VIBE_BC_GENTLE" : "VIBE_BC_STRONGER")) {
        BinauralCoherence::Params q{};
        if (mode != BinauralCoherence::Mode::SideReduce &&
            std::sscanf(e, "%f,%f,%f,%d,%f,%f", &q.floorDb, &q.beta, &q.tauS, &q.halfBins, &q.upS, &q.downS) == 6) bc.setParams(q);
    }
    const int blk = 960;
    const auto t0 = Clk::now();
    for (size_t i = 0; i < o.l.size(); i += blk) {
        const int m = (int)std::min<size_t>(blk, o.l.size() - i);
        const size_t ci = i / 480;
        if (ci < carDb.size()) bc.setCarrierDb(carDb[ci]);
        bc.process(o.l.data() + i, o.r.data() + i, m);
        o.relax.push_back(bc.relax()); o.gain.push_back(bc.meanGainDb()); o.prog.push_back(bc.progGainDb()); o.coh.push_back(bc.bandCoh());
    }
    o.cpu = std::chrono::duration<double>(Clk::now() - t0).count();
    const int lat = bc.latency();
    if (lat > 0) {   // remove the latency: the same excerpt, sample for sample
        o.l.erase(o.l.begin(), o.l.begin() + lat); o.l.resize(in.l.size(), 0.0f);
        o.r.erase(o.r.begin(), o.r.begin() + lat); o.r.resize(in.r.size(), 0.0f);
    }
    return o;
}

int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: %s iq.cu8 outDir prefix [startS] [durS] [bwHz]\n", argv[0]); return 2; }
    const std::string path = argv[1], dir = argv[2], pre = argv[3];
    const double startS = argc > 4 ? std::atof(argv[4]) : 30.0;
    const double durS = argc > 5 ? std::atof(argv[5]) : 75.0;
    const double bw = argc > 6 ? std::atof(argv[6]) : 9000.0;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { std::perror(path.c_str()); return 1; }
    std::vector<uint8_t> raw;
    { uint8_t buf[65536]; size_t g; while ((g = std::fread(buf, 1, sizeof buf, f)) > 0) raw.insert(raw.end(), buf, buf + g); }
    std::fclose(f);
    std::vector<std::complex<float>> iq(raw.size() / 2);
    for (size_t i = 0; i < iq.size(); ++i) iq[i] = { (raw[2 * i] - 127.5f) / 128.0f, (raw[2 * i + 1] - 127.5f) / 128.0f };
    const double secs = iq.size() / 48000.0;
    std::fprintf(stderr, "%s: %.1f s of IQ\n", path.c_str(), secs);
    // the carrier: |mean| over 10 ms, dB
    std::vector<float> carDb;
    for (size_t i = 0; i + 480 <= iq.size(); i += 480) {
        std::complex<double> s = 0; for (int k = 0; k < 480; ++k) s += std::complex<double>(iq[i + k]);
        carDb.push_back((float)(20.0 * std::log10(std::abs(s) / 480.0 + 1e-9)));
    }
    Cap bin, sam;
    const double tBin = runPipe(iq, true, bw, bin);
    const double tSam = runPipe(iq, false, bw, sam);
    std::fprintf(stderr, "pipeline: binaural %.3f s CPU for %.1f s (%.2f %% of a core), SAM mono %.3f s (%.2f %%)\n",
                 tBin, secs, 100.0 * tBin / secs, tSam, 100.0 * tSam / secs);
    using BM = BinauralCoherence::Mode;
    Run side = runStage(bin, BM::SideReduce, true, carDb);
    Run gen = runStage(bin, BM::Gentle, true, carDb);
    Run str = runStage(bin, BM::Stronger, true, carDb);
    Run strNoGuard = runStage(bin, BM::Stronger, false, carDb);
    Run genNoGuard = runStage(bin, BM::Gentle, false, carDb);
    Run notBin = runStage(bin, BM::Stronger, true, carDb, false);   // ★ chain NOT Binaural AM → must be bit-identical
    size_t diff = 0; for (size_t i = 0; i < bin.l.size(); ++i) diff += notBin.l[i] != bin.l[i] || notBin.r[i] != bin.r[i];
    std::fprintf(stderr, "stage CPU (%% of a core): side %.3f  gentle %.3f  stronger %.3f — vs the binaural pipeline %.2f\n",
                 100.0 * side.cpu / secs, 100.0 * gen.cpu / secs, 100.0 * str.cpu / secs, 100.0 * tBin / secs);
    std::fprintf(stderr, "not-binaural chain: %zu samples changed (must be 0)\n", diff);

    const size_t a = (size_t)(startS * 48000), b = std::min(bin.l.size(), (size_t)((startS + durS) * 48000));
    mkdir(dir.c_str(), 0755);
    writeWav2(dir + "/" + pre + "1-binaural-today.wav", bin.l, bin.r, a, b);
    writeWav2(dir + "/" + pre + "2-binaural-side-reduced.wav", side.l, side.r, a, b);
    writeWav2(dir + "/" + pre + "3-coherence-gentle.wav", gen.l, gen.r, a, b);
    writeWav2(dir + "/" + pre + "4-coherence-stronger.wav", str.l, str.r, a, b);
    writeWav2(dir + "/" + pre + "5-SAM-mono-today.wav", sam.l, sam.r, a, b);
    const std::string an = dir + "/analysis";
    mkdir(an.c_str(), 0755);
    writeF32(an + "/" + pre + "bin.f32", bin.l, bin.r);
    writeF32(an + "/" + pre + "side.f32", side.l, side.r);
    writeF32(an + "/" + pre + "gentle.f32", gen.l, gen.r);
    writeF32(an + "/" + pre + "stronger.f32", str.l, str.r);
    writeF32(an + "/" + pre + "stronger_noguard.f32", strNoGuard.l, strNoGuard.r);
    writeF32(an + "/" + pre + "gentle_noguard.f32", genNoGuard.l, genNoGuard.r);
    writeF32(an + "/" + pre + "sam.f32", sam.l, sam.r);
    FILE* c = std::fopen((an + "/" + pre + "carrier.f32").c_str(), "wb"); std::fwrite(carDb.data(), 4, carDb.size(), c); std::fclose(c);
    FILE* d = std::fopen((an + "/" + pre + "diag.csv").c_str(), "w");
    std::fprintf(d, "t,gen_relax,gen_gain,gen_prog,str_relax,str_gain,str_prog,str_ng_gain,str_ng_prog,coh\n");
    for (size_t i = 0; i < str.relax.size(); ++i)
        std::fprintf(d, "%.3f,%.3f,%.2f,%.2f,%.3f,%.2f,%.2f,%.2f,%.2f,%.3f\n", i * 960 / 48000.0, gen.relax[i], gen.gain[i], gen.prog[i],
                     str.relax[i], str.gain[i], str.prog[i], strNoGuard.gain[i], strNoGuard.prog[i], str.coh[i]);
    std::fclose(d);
    std::printf("%s: wrote %.1f s excerpt from %.1f s; audio %zu samples\n", pre.c_str(), (b - a) / 48000.0, startS, bin.l.size());
    return diff == 0 ? 0 : 1;
}
