// tool-binaural-nr-mask — ★★ b102 Binaural AM + the listener's NR: the NR's musical noise CENTRED (vibedsp/binaural_nr_mask.h)
//
//   tool-binaural-nr-mask <iq.cu8> <outDir> <prefix> [startS] [durS] [bwHz]
//
// The REAL RxPipeline (hiss ease curve D, Binaural AM's side blend live, SAM, the whistle notch — VIBE_BC_LIVE words as
// tool-binaural-coherence: default "sam,an") on raw u8 IQ (48 kS/s, the carrier at 0 Hz), then the listener's NR LINKED on
// the two ears exactly as local_sdr_shim.cpp runs it (Adaptive on, the broadcast hint, the block's AGC gain / carrier /
// programme SNR, the coherence gain handed over), then — for the fixes — BinauralNrMask after it. Every variant is
// latency-aligned (the side blend's, the NR's and the mask's frame removed): analysis/<pre><name>.f32 (full length, float32
// interleaved stereo) and <pre><name>.wav (the excerpt). VIBE_BNM_ONLY="a,b" = only those variants.
//   VIBE_BNM_A = "loDb,hiDb,sideMin,gainS,sideS,bins[,frame]" — one extra variant "ax" with these mask parameters.
// ★ SILENT: files only. Prints the CPU of the mask stage.
#include "vibedsp/vibedsp.h"
#include "vibedsp/binaural_coherence.h"
#include "vibedsp/binaural_nr_mask.h"
#include "vibedsp/voice_clean.h"

#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <vector>

using namespace vibedsp;
using M = RxPipeline::Mode;
using Clk = std::chrono::steady_clock;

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
    for (size_t i = a; i < b; ++i) for (float v : { l[i], r[i] }) {
        const float c = std::max(-1.0f, std::min(1.0f, v));
        const int16_t s = (int16_t)std::lround(c * 32767.0f); std::fwrite(&s, 2, 1, f);
    }
    std::fclose(f);
}
static void writeF32(const std::string& path, const std::vector<float>& l, const std::vector<float>& r) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::perror(path.c_str()); return; }
    std::vector<float> il(l.size() * 2);
    for (size_t i = 0; i < l.size(); ++i) { il[2 * i] = l[i]; il[2 * i + 1] = r[i]; }
    std::fwrite(il.data(), 4, il.size(), f);
    std::fclose(f);
}

struct Var { std::string name; bool bin; float nr; bool mask; BinauralNrMask::Params mp; int frame; bool mid = false; };
struct Cap { std::vector<float> l, r; const RxPipeline* p = nullptr; VoiceNR* nr = nullptr; BinauralNrMask* mk = nullptr;
             std::vector<float> fx, pre, mono; bool mid = false; double mkNs = 0; FILE* dg = nullptr; size_t smp = 0; double sideSum = 0, gSum = 0, strSum = 0; long n = 0; };

int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: %s iq.cu8 outDir prefix [startS] [durS] [bwHz]\n", argv[0]); return 2; }
    const std::string path = argv[1], dir = argv[2], pre = argv[3];
    const double startS = argc > 4 ? std::atof(argv[4]) : 30.0, durS = argc > 5 ? std::atof(argv[5]) : 60.0;
    const double bw = argc > 6 ? std::atof(argv[6]) : 9000.0;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { std::perror(path.c_str()); return 1; }
    std::vector<uint8_t> raw;
    { uint8_t buf[65536]; size_t g; while ((g = std::fread(buf, 1, sizeof buf, f)) > 0) raw.insert(raw.end(), buf, buf + g); }
    std::fclose(f);
    std::vector<std::complex<float>> iq(raw.size() / 2);
    for (size_t i = 0; i < iq.size(); ++i) iq[i] = { (raw[2 * i] - 127.5f) / 128.0f, (raw[2 * i + 1] - 127.5f) / 128.0f };
    const double secs = iq.size() / 48000.0;
    std::string live = "sam,an"; if (const char* e = std::getenv("VIBE_BC_LIVE")) live = e;
    auto has = [&](const char* w) { return (std::string(",") + live + ",").find(std::string(",") + w + ",") != std::string::npos; };

    const float k75 = 75.0f / 80.0f, k50 = 50.0f / 80.0f;
    using P = BinauralNrMask::Params;
    const P D = BinauralNrMask::kFold;
    std::vector<Var> vs = {
        { "sam", false, -1, false, D, 0 }, { "sam_nr75", false, k75, false, D, 0 },
        { "bin", true, -1, false, D, 0 }, { "bin_nr75", true, k75, false, D, 0 }, { "bin_nr50", true, k50, false, D, 0 },
        { "B_nr75x07", true, k75 * 0.7f, false, D, 0 },                                   // (b) NR × 0.7 in binaural
        { "C_side30_nr75", true, k75, true, P{ 50, 60, 0.30f, 0.25f, 0.25f, 2 }, 0 },      // (c) side −10.5 dB everywhere after NR
        { "C_mono_nr75", true, k75, true, P{ 50, 60, 0.0f, 0.25f, 0.25f, 2 }, 0 },         // …all mono after NR (reference)
        { "A_nr75", true, k75, true, D, 0 },                                               // (a) the NR-gain-driven fold
        { "A_soft_nr75", true, k75, true, P{ -12, -3, 0.3f, 0.25f, 0.25f, 2 }, 0 },
        { "A_f1024_nr75", true, k75, true, D, 1024 },
        { "A_nr50", true, k50, true, D, 0 },
        { "MID_nr75", true, k75, true, BinauralNrMask::kDefault, 0, true },          // NR on the middle; side × smoothed NR gain
        { "MIDf_nr75", true, k75, true, P{ -9, -2, 0.0f, 0.15f, 0.10f, 2 }, 0, true },           // …+ the fold where the NR cuts
        { "MID_nr50", true, k50, true, BinauralNrMask::kDefault, 0, true },
        { "MIDs_nr75", true, k75, true, P{ -100, -99, 1.0f, 0.30f, 0.25f, 3 }, 0, true },          // …slower / wider side gain
    };
    if (const char* e = std::getenv("VIBE_BNM_A")) {
        P q{}; int fr = 0;
        if (std::sscanf(e, "%f,%f,%f,%f,%f,%d,%d", &q.loDb, &q.hiDb, &q.sideMin, &q.gainS, &q.sideS, &q.bins, &fr) >= 6)
            vs.push_back({ "ax", true, k75, true, q, fr });
    }
    const std::string an = dir + "/analysis"; mkdir(dir.c_str(), 0755); mkdir(an.c_str(), 0755);
    const size_t a = (size_t)(startS * 48000);
    for (const Var& v : vs) {
        if (const char* o = std::getenv("VIBE_BNM_ONLY")) { if ((std::string(",") + o + ",").find("," + v.name + ",") == std::string::npos) continue; }
        Cap cap;
        RxPipeline::Callbacks cb; cb.ctx = &cap;
        cb.audio = [](void* c, const float* pcm, int frames, int ch, int) {
            auto* k = (Cap*)c;
            if (k->nr) {
                k->fx.assign(pcm, pcm + (size_t)frames * ch);
                k->nr->setBroadcastHint(true);
                k->nr->setInputGainDb(k->p->audioGainDb()); k->nr->setCarrierDb(k->p->carrierDb());
                k->nr->setAuto(true);
                k->nr->setChannelSnrDb(k->p->nrSnrDb(k->p->chanSnrDb()));
                if (ch == 2) {
                    int gk = 0; const float* gc = k->p->binauralCoherenceGain(gk); k->nr->setPriorGain(gc, gk, !k->p->binauralCoherenceHissOnly());
                    if (k->mk) k->pre = k->fx;
                    if (k->mid) {   // ★★ MID NR: the NR mono on (L + R) / 2, the side follows its smoothed gain
                        k->mono.resize(frames);
                        for (int i = 0; i < frames; ++i) k->mono[i] = 0.5f * (k->fx[2 * i] + k->fx[2 * i + 1]);
                        k->nr->process(k->mono.data(), frames);
                        k->mk->setActive(k->p->binauralAmActive());
                        const auto t0 = Clk::now();
                        k->mk->processMid(k->pre.data(), k->mono.data(), k->fx.data(), frames);
                        k->mkNs += std::chrono::duration<double, std::nano>(Clk::now() - t0).count();
                        k->sideSum += k->mk->sideMean(); k->gSum += k->mk->nrGainDb();
                    } else k->nr->processLinkedInterleaved(k->fx.data(), frames);
                    if (k->mk && !k->mid) {
                        k->mk->setActive(k->p->binauralAmActive());
                        const auto t0 = Clk::now();
                        k->mk->processInterleaved(k->pre.data(), k->fx.data(), frames);
                        k->mkNs += std::chrono::duration<double, std::nano>(Clk::now() - t0).count();
                        k->sideSum += k->mk->sideMean(); k->gSum += k->mk->nrGainDb();
                    }
                } else k->nr->process(k->fx.data(), frames);
                k->strSum += k->nr->strengthInUse(); ++k->n;
                if (k->dg) {   // ★ per block: the chain's state (times = file seconds)
                    int gk = 0; const float* gc = k->p->binauralCoherenceGain(gk); double b12 = 1, b24 = 1;
                    if (gc && gk > 200) { double s1 = 0, s2 = 0; for (int b = 22; b < 43; ++b) s1 += std::sqrt(std::max(0.0, 2.0 * gc[b] * gc[b] - 1.0));
                                          for (int b = 43; b < 86; ++b) s2 += std::sqrt(std::max(0.0, 2.0 * gc[b] * gc[b] - 1.0)); b12 = s1 / 21; b24 = s2 / 43; }
                    std::fprintf(k->dg, "%.3f,%.2f,%.2f,%.2f,%.3f,%.2f,%.2f,%.3f,%.3f,%.2f,%.2f,%.2f\n", k->smp / 48000.0, k->p->carrierDb(), k->p->audioGainDb(),
                                 k->p->chanSnrDb(), k->nr->strengthInUse(), k->nr->cnrDb(), k->nr->fadeDb(), b12, b24, k->p->hissEaseDb(),
                                 k->p->programmeSnrDb(), k->mk ? k->mk->nrGainDb() : 0.0f);
                }
                pcm = k->fx.data();
            }
            k->smp += (size_t)frames;
            for (int i = 0; i < frames; ++i) {
                if (ch == 2) { k->l.push_back(pcm[2 * i]); k->r.push_back(pcm[2 * i + 1]); }
                else { k->l.push_back(pcm[i]); k->r.push_back(pcm[i]); }
            }
        };
        RxPipeline p; p.setMeasureThread(false);
        cap.p = &p;
        std::unique_ptr<VoiceNR> nr; std::unique_ptr<BinauralNrMask> mk;
        if (v.nr >= 0) { nr.reset(new VoiceNR(48000)); nr->setStrength(v.nr); cap.nr = nr.get(); }
        if (v.name == "bin_nr75" || v.name == "sam_nr75" || v.name == "A_nr75" || v.name == "MID_nr75") { cap.dg = std::fopen((an + "/" + pre + v.name + ".diag.csv").c_str(), "w");
            std::fprintf(cap.dg, "t,carDb,agcDb,chanSnr,str,cnr,fadeDb,blend12,blend24,hissDb,psnr,mkGainDb\n"); }
        if (v.mask) { mk.reset(new BinauralNrMask(48000, nr->latency(), v.frame)); mk->setParams(v.mp); cap.mk = mk.get(); cap.mid = v.mid; }
        p.setHissEase(true);
        p.setHetNotch(has("an")); p.setNoiseBlankerHf(has("nb")); p.setMainsNotch(has("en"), 50); p.setAmAutoBandwidth(has("abw"));
        p.setBinauralAm(v.bin);
        p.setBinauralCoherenceBench(false);   // the side blend live, as local9 ships
        p.start(48000.0, 1024, 20.0, 48000, cb);
        p.setTune(0.0, v.bin && !has("sam") ? M::AM : M::SAM, bw);
        for (size_t i = 0; i < iq.size(); i += 4800) p.feed(reinterpret_cast<const cf32*>(iq.data() + i), (int)std::min<size_t>(4800, iq.size() - i));
        if (v.bin && !p.binauralAmActive()) std::fprintf(stderr, "!! binaural AM did not become active\n");
        p.stop();
        if (cap.dg) std::fclose(cap.dg);
        size_t lat = 0;
        if (v.bin) { BinauralCoherence probe(48000); probe.setMode(BinauralCoherence::Mode::SideBlend); probe.setBinauralAmChain(true); lat += (size_t)probe.latency(); }
        if (nr) lat += (size_t)nr->latency();
        if (mk) lat += (size_t)mk->latency();
        for (auto* x : { &cap.l, &cap.r }) { const size_t n = x->size(); x->erase(x->begin(), x->begin() + (long)std::min(lat, n)); x->resize(n, 0.0f); }
        writeF32(an + "/" + pre + v.name + ".f32", cap.l, cap.r);
        writeWav2(dir + "/" + pre + v.name + ".wav", cap.l, cap.r, a, (size_t)((startS + durS) * 48000));
        std::fprintf(stderr, "%s%-16s lat %5zu  NR in use %.3f", pre.c_str(), v.name.c_str(), lat, cap.n ? cap.strSum / cap.n : 0.0);
        if (mk) std::fprintf(stderr, "  mask: side kept %.2f, NR gain %.1f dB, CPU %.4f %% of a core", cap.sideSum / cap.n, cap.gSum / cap.n, 100.0 * cap.mkNs * 1e-9 / secs);
        std::fprintf(stderr, "\n");
    }
    return 0;
}
