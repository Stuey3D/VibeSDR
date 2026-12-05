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
#include "vibedsp/voice_clean.h"

#include <chrono>
#include <memory>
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

struct Cap { std::vector<float> l, r, pl, pr; const RxPipeline* p = nullptr; size_t pairMiss = 0;
             bool nrAuto = false, capOn = false, capReNr = true; float capAllowDb = 3.0f, capCeilDb = 0.0f, capSpanDb = 0.0f; bool stackCap = true, credit = true;
             double strSum = 0.0, crSum = 0.0; long strN = 0;   // ★★ b102 the combined-cut cap
             vibedsp::VoiceNR* nr = nullptr; std::vector<float> fx; };
// ★ The listener's NR at the web slider's 50 % = strength 0.625 (web/client/src/vfoDsp.ts nrStrength: p ≤ 80 % → p / 80), as
//   local_sdr_shim.cpp's per-listener path runs it: after the pipeline's callback, LINKED on Binaural AM's two ears
//   (processLinkedInterleaved), plain on mono; the broadcast (music) hint on, the AGC gain, carrier and channel SNR of the
//   block, Adaptive NR off.
static const float kNr50 = 50.0f / 80.0f;

// binaural: the own pipeline's Binaural AM; pair: SAM mono + the shared dial's side pair (setBinauralPair, into pl/pr);
// cohOff: the bench bypass of the coherence filter (= Binaural AM as b101 shipped it)
// ★★ b102 THE LISTENER'S LIVE CHAIN (VIBE_BC_LIVE="sam,an,nb,en,abw" — each word = on): SAM instead of AM under Binaural,
//   AUTO NOTCH (in the AM family = the whistle notch, setHetNotch), NB (the audio menu's blanker, setNoiseBlankerHf),
//   ELECTRIC NOTCH (setMainsNotch, 50 Hz), AUTO bandwidth (setAmAutoBandwidth). Unset = the bench as before.
struct LiveCfg { bool on = false, sam = false, an = true, nb = false, en = false, abw = false; };
static LiveCfg liveCfg() {
    LiveCfg c; const char* e = std::getenv("VIBE_BC_LIVE"); if (!e) return c;
    const std::string s = std::string(",") + e + ",";
    auto has = [&](const char* w) { return s.find(std::string(",") + w + ",") != std::string::npos; };
    c.on = true; c.sam = has("sam"); c.an = has("an"); c.nb = has("nb"); c.en = has("en"); c.abw = has("abw");
    return c;
}
static double runPipe(const std::vector<std::complex<float>>& iq, bool binaural, double bw, Cap& cap, bool cohOff = true, bool pair = false, bool amMono = false, float nrStrength = -1.0f) {
    RxPipeline::Callbacks cb; cb.ctx = &cap;
    cb.audio = [](void* c, const float* pcm, int frames, int ch, int) {
        auto* k = (Cap*)c;
        if (k->nr) {
            k->fx.assign(pcm, pcm + (size_t)frames * ch);
            k->nr->setBroadcastHint(true);
            k->nr->setInputGainDb(k->p->audioGainDb()); k->nr->setCarrierDb(k->p->carrierDb());
            k->nr->setAuto(k->nrAuto); k->nr->setChannelSnrDb(k->p->chanSnrDb());
            if (ch == 2) {   // ★★ b102 as local_sdr_shim.cpp: the coherence filter's gain on these ears, or none (cap off = today)
                int gk = 0; const float* gc = k->capOn ? k->p->binauralCoherenceGain(gk) : nullptr;
                k->nr->setPriorGain(gc, gk, !k->p->binauralCoherenceHissOnly()); k->nr->setStackCap(k->capAllowDb, k->capCeilDb, k->capReNr, k->capSpanDb); k->nr->setStackTest(k->stackCap, k->credit);
            }
            if (ch == 2) k->nr->processLinkedInterleaved(k->fx.data(), frames); else k->nr->process(k->fx.data(), frames);
            pcm = k->fx.data();
            k->strSum += k->nr->strengthInUse(); k->crSum += k->nr->cohCreditDb(); ++k->strN;
        }
        for (int i = 0; i < frames; ++i) {
            if (ch == 2) { k->l.push_back(pcm[2 * i]); k->r.push_back(pcm[2 * i + 1]); }
            else { k->l.push_back(pcm[i]); k->r.push_back(pcm[i]); }
        }
        int pn = 0; const float* pp = k->p->binauralPair(pn);
        for (int i = 0; i < frames; ++i) {
            if (pp && pn == frames) { k->pl.push_back(pp[2 * i]); k->pr.push_back(pp[2 * i + 1]); }
            else if (k->p->binauralPairWanted()) { k->pl.push_back(0.0f); k->pr.push_back(0.0f); ++k->pairMiss; }
        }
    };
    RxPipeline p; p.setMeasureThread(false);
    cap.p = &p;
    std::unique_ptr<vibedsp::VoiceNR> nr;
    if (nrStrength >= 0.0f) { nr.reset(new vibedsp::VoiceNR(48000)); nr->setStrength(nrStrength); cap.nr = nr.get(); }
    p.setHissEase(true);            // ★ curve D, the shipping hiss setting
    const LiveCfg lc = liveCfg();
    if (lc.on) { p.setHetNotch(lc.an); p.setNoiseBlankerHf(lc.nb); p.setMainsNotch(lc.en, 50); p.setAmAutoBandwidth(lc.abw); }
    p.setBinauralAm(binaural);
    p.setBinauralPair(pair);
    p.setBinauralCoherenceBench(cohOff);
    p.start(48000.0, 1024, 20.0, 48000, cb);
    p.setTune(0.0, (binaural || pair || amMono) && !(lc.on && lc.sam && !amMono) ? M::AM : M::SAM, bw);
    const auto t0 = Clk::now();
    for (size_t i = 0; i < iq.size(); i += 4800) {
        const int m = (int)std::min<size_t>(4800, iq.size() - i);
        p.feed(reinterpret_cast<const cf32*>(iq.data() + i), m);
    }
    const double s = std::chrono::duration<double>(Clk::now() - t0).count();
    if (binaural && !p.binauralAmActive()) std::fprintf(stderr, "!! binaural AM did not become active\n");
    p.stop();
    if (nr) {   // the NR's one-frame latency removed (as the filter's): the same excerpt, sample for sample
        const size_t lat = (size_t)nr->latency();
        for (auto* v : { &cap.l, &cap.r }) { const size_t n = v->size(); v->erase(v->begin(), v->begin() + (long)std::min(lat, n)); v->resize(n, 0.0f); }
        cap.nr = nullptr;
    }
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
    // ★★ b102 WEAK-SIGNAL SWEEP (VIBE_BC_WEAKONLY=1): Binaural AM with the coherence filter as first shipped (TODAY: the
    //   weak-signal back-off off) vs FIXED, with NR off and with Adaptive NR at the web slider's 75 % (= 0.9375); plus
    //   Binaural with nothing, Binaural + NR75 without the filter, SAM mono + NR75. analysis/<pre>wk_*.f32 + excerpt WAVs.
    if (std::getenv("VIBE_BC_WEAKONLY")) {
        const float kNr75 = 75.0f / 80.0f;
        const size_t a = (size_t)(startS * 48000);
        const std::string an = dir + "/analysis"; mkdir(dir.c_str(), 0755); mkdir(an.c_str(), 0755);
        BinauralCoherence probe(48000); probe.setMode(BinauralCoherence::Mode::Stronger); probe.setBinauralAmChain(true);
        const size_t lat = (size_t)probe.latency();
        struct W { const char* name; bool bin, coh, today; float nr; };
        const W ws[] = { { "bin", true, false, false, -1 }, { "coh_today", true, true, true, -1 }, { "coh_fixed", true, true, false, -1 },
                         { "nr75_today", true, true, true, kNr75 }, { "nr75_fixed", true, true, false, kNr75 },
                         { "bin_nr75", true, false, false, kNr75 }, { "sam_nr75", false, false, false, kNr75 }, { "sam", false, false, false, -1 },
                         { "nr50_today", true, true, true, kNr50 }, { "nr50_fixed", true, true, false, kNr50 },
                         { "cmp", true, true, false, -1 }, { "cmp_nr75", true, true, false, kNr75 },
                         { "cmpb", true, true, false, -1 }, { "cmpb_nr75", true, true, false, kNr75 } };
        // ★★ b102 ORDER SWEEP (VIBE_BC_ORDER=1, Stuart 12-05 "let NR work first then use coherence to remove whats left"):
        //   only Binaural + NR75 with no filter, then the filter standalone on the NR's output (side blend / Stronger)
        const bool orderOnly = std::getenv("VIBE_BC_ORDER") != nullptr;
        for (const W& v : ws) {
            if (orderOnly && std::string(v.name) != "bin_nr75") continue;
            // ★★ b102 SIDEBAND COMPARATOR (VIBE_BC_CMP=1): only Binaural / SAM references, the side blend + NR75 and the comparator
            const std::string nm = v.name;
            const bool isCmp = nm.rfind("cmp", 0) == 0;
            if (!isCmp && std::getenv("VIBE_BC_CMP") && nm != "bin" && nm != "bin_nr75" && nm != "sam" && nm != "sam_nr75" && nm != "nr75_fixed") continue;
            if (isCmp && !std::getenv("VIBE_BC_CMP")) continue;
            BinauralCoherence::sShipMode = isCmp ? (nm.rfind("cmpb", 0) == 0 ? BinauralCoherence::Mode::ComparatorBlend : BinauralCoherence::Mode::Comparator)
                                         : v.today ? BinauralCoherence::Mode::Stronger : BinauralCoherence::Mode::SideBlend;
            Cap c; c.nrAuto = true;
            // as local_sdr_shim.cpp: the coherence gain handed to the NR, the shipping cap (Adaptive's credit + cap)
            c.capOn = v.coh; c.capAllowDb = vibedsp::VoiceNR::kStackAllowDb; c.capCeilDb = 0.0f; c.capReNr = false; c.capSpanDb = 0.0f;
            runPipe(iq, v.bin, bw, c, !v.coh, false, false, v.nr);
            if (v.coh) for (auto* x : { &c.l, &c.r }) { const size_t n = x->size(); x->erase(x->begin(), x->begin() + (long)std::min(lat, n)); x->resize(n, 0.0f); }
            const size_t b = std::min(c.l.size(), (size_t)((startS + durS) * 48000));
            writeF32(an + "/" + pre + "wk_" + v.name + ".f32", c.l, c.r);
            writeWav2(dir + "/" + pre + "wk_" + v.name + ".wav", c.l, c.r, a, b);
            if (v.nr > 0) std::fprintf(stderr, "%swk_%s: NR strength in use %.3f (slider %.4f), credit %.1f dB\n", pre.c_str(), v.name,
                                       c.strN ? c.strSum / c.strN : 0.0, v.nr, c.strN ? c.crSum / c.strN : 0.0);
            if (orderOnly) {
                for (auto [nm, md] : { std::pair<const char*, BinauralCoherence::Mode>{ "nrfirst_blend", BinauralCoherence::Mode::SideBlend },
                                       { "nrfirst_stronger", BinauralCoherence::Mode::Stronger } }) {
                    Cap in; in.l = c.l; in.r = c.r;
                    Run o = runStage(in, md, true, carDb);
                    writeF32(an + "/" + pre + "wk_" + nm + ".f32", o.l, o.r);
                    writeWav2(dir + "/" + pre + "wk_" + nm + ".wav", o.l, o.r, a, b);
                }
            }
            if (std::getenv("VIBE_BC_CMP") && std::string(v.name) == "bin") {   // ★★ the comparator's decisions, frame by frame
                BinauralCoherence bc(48000); bc.setMode(BinauralCoherence::Mode::Comparator); bc.setBinauralAmChain(true);
                std::vector<float> l = c.l, r = c.r;
                FILE* fcsv = std::fopen((an + "/" + pre + "cmpdiag.csv").c_str(), "w");
                std::fprintf(fcsv, "t,relax,wR,rej,mrc,phase,balDb,carDb\n");
                for (size_t i = 0; i < l.size(); i += 960) {
                    const size_t ci = i / 480;
                    if (ci < carDb.size()) bc.setCarrierDb(carDb[ci]);
                    const int m = (int)std::min<size_t>(960, l.size() - i);
                    double pl = 0, pr = 0; for (int k = 0; k < m; ++k) { pl += (double)l[i + k] * l[i + k]; pr += (double)r[i + k] * r[i + k]; }
                    bc.process(l.data() + i, r.data() + i, m);
                    std::fprintf(fcsv, "%.3f,%.3f,%.3f,%.3f,%.3f,%.1f,%.2f,%.2f\n", i / 48000.0, bc.relax(), bc.compRight(), bc.fracReject(),
                                 bc.fracMrc(), bc.crossPhaseDeg(), 10.0 * std::log10((pr + 1e-20) / (pl + 1e-20)), ci < carDb.size() ? carDb[ci] : 0.0f);
                }
                std::fclose(fcsv);
            }
            if (std::string(v.name) == "bin") {   // the filter's own read of this station: band √C and the weakness, standalone
                BinauralCoherence bc(48000); bc.setMode(BinauralCoherence::Mode::SideBlend); bc.setBinauralAmChain(true);
                std::vector<float> l = c.l, r = c.r, cb, wk, bm;
                for (size_t i = 0; i < l.size(); i += 960) {
                    bc.process(l.data() + i, r.data() + i, (int)std::min<size_t>(960, l.size() - i));
                    if (i > 48000 * 3) { cb.push_back(bc.binCoh()); wk.push_back(bc.weakness()); bm.push_back(bc.blendMean()); }
                }
                auto med = [](std::vector<float> v, double q) { if (v.empty()) return 0.0f; std::sort(v.begin(), v.end()); return v[(size_t)(q * (v.size() - 1))]; };
                std::fprintf(stderr, "%s: filter's read: bin coh p10 %.3f med %.3f p90 %.3f | weakness p10 %.2f med %.2f p90 %.2f | side kept (blend) med %.2f\n", pre.c_str(),
                             med(cb, 0.1), med(cb, 0.5), med(cb, 0.9), med(wk, 0.1), med(wk, 0.5), med(wk, 0.9), med(bm, 0.5));
            }
        }
        BinauralCoherence::sShipMode = BinauralCoherence::Mode::SideBlend;
        return 0;
    }
    Cap bin, sam, live, pairCap;
    const double tBin = runPipe(iq, true, bw, bin);                    // Binaural AM as b101 shipped it (filter bypassed)
    const double tSam = runPipe(iq, false, bw, sam);
    const double tLive = runPipe(iq, true, bw, live, false);           // ★ b102 LIVE: Binaural AM with the filter wired in
    const double tPair = runPipe(iq, false, bw, pairCap, false, true); // ★ b102 LIVE: AM mono + the shared dial's pair
    std::fprintf(stderr, "pipeline: binaural %.3f s CPU for %.1f s (%.2f %% of a core), SAM mono %.3f s (%.2f %%)\n",
                 tBin, secs, 100.0 * tBin / secs, tSam, 100.0 * tSam / secs);
    std::fprintf(stderr, "LIVE: binaural + filter %.2f %% of a core (+%.3f), AM mono + pair + filter %.2f %%; pair blocks missed %zu\n",
                 100.0 * tLive / secs, 100.0 * (tLive - tBin) / secs, 100.0 * tPair / secs, pairCap.pairMiss);
    {   // the live filter's latency (one frame) removed, as for the offline stages — the same excerpt, sample for sample
        BinauralCoherence probe(48000); probe.setMode(BinauralCoherence::Mode::Stronger); probe.setBinauralAmChain(true);
        const size_t lat = (size_t)probe.latency();
        for (auto* v : { &live.l, &live.r, &pairCap.pl, &pairCap.pr }) { const size_t n = v->size(); v->erase(v->begin(), v->begin() + (long)std::min(lat, n)); v->resize(n, 0.0f); }
    }
    // ★ with the listener's NR at 50 % (Stuart's usual): today / the coherence filter live / SAM mono — the filter's latency
    //   comes off the live one below with the others
    Cap binNr, liveNr, samNr;
    runPipe(iq, true, bw, binNr, true, false, false, kNr50);
    runPipe(iq, true, bw, liveNr, false, false, false, kNr50);
    runPipe(iq, false, bw, samNr, true, false, false, kNr50);
    {
        BinauralCoherence probe(48000); probe.setMode(BinauralCoherence::Mode::Stronger); probe.setBinauralAmChain(true);
        const size_t lat = (size_t)probe.latency();
        for (auto* v : { &liveNr.l, &liveNr.r }) { const size_t n = v->size(); v->erase(v->begin(), v->begin() + (long)std::min(lat, n)); v->resize(n, 0.0f); }
    }
    {   // the shared dial's pair = the own pipeline's binaural, sample for sample? (both with the filter)
        double e = 0, p2 = 0; const size_t n = std::min(live.l.size(), pairCap.pl.size());
        for (size_t i = 0; i < n; ++i) { e = std::max(e, (double)std::fabs(live.l[i] - pairCap.pl[i]) + std::fabs(live.r[i] - pairCap.pr[i])); p2 += live.l[i] * (double)live.l[i]; }
        std::fprintf(stderr, "LIVE pair vs own binaural: max |diff| %.3g over %zu samples (rms %.3g)\n", e, n, std::sqrt(p2 / std::max<size_t>(1, n)));
    }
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
    writeF32(an + "/" + pre + "live.f32", live.l, live.r);
    writeF32(an + "/" + pre + "binnr.f32", binNr.l, binNr.r);
    writeF32(an + "/" + pre + "livenr.f32", liveNr.l, liveNr.r);
    writeF32(an + "/" + pre + "samnr.f32", samNr.l, samNr.r);
    writeWav2(dir + "/" + pre + "4-coherence-stronger-LIVE.wav", live.l, live.r, a, b);
    writeWav2(dir + "/" + pre + "6-binaural-today-NR50.wav", binNr.l, binNr.r, a, b);
    writeWav2(dir + "/" + pre + "7-coherence-stronger-NR50.wav", liveNr.l, liveNr.r, a, b);
    writeWav2(dir + "/" + pre + "8-SAM-mono-today-NR50.wav", samNr.l, samNr.r, a, b);
    writeF32(an + "/" + pre + "pairlive.f32", pairCap.pl, pairCap.pr);
    writeF32(an + "/" + pre + "pairmono.f32", pairCap.l, pairCap.r);
    {   // the pair's mono must be today's AM mono: a plain AM run, filter or no filter
        Cap am; runPipe(iq, false, bw, am, false, false, true);
        size_t dm = am.l.size() != pairCap.l.size();
        for (size_t i = 0; i < std::min(am.l.size(), pairCap.l.size()); ++i) dm += am.l[i] != pairCap.l[i];
        std::fprintf(stderr, "LIVE: the pair's MONO vs plain AM (no pair): %zu samples differ (must be 0)\n", dm);
        if (dm) diff += dm;
    }
    {   // live vs offline Stronger: the excerpt's level difference and the sample match
        double d = 0, pw = 0; const size_t n = std::min(live.l.size(), str.l.size());
        for (size_t i = a; i < b && i < n; ++i) { const double x = live.l[i] - str.l[i]; d += x * x; pw += (double)str.l[i] * str.l[i]; }
        std::fprintf(stderr, "LIVE vs offline Stronger (excerpt): residual %.1f dB under the signal\n", 10.0 * std::log10(d / std::max(1e-30, pw)));
    }
    FILE* c = std::fopen((an + "/" + pre + "carrier.f32").c_str(), "wb"); std::fwrite(carDb.data(), 4, carDb.size(), c); std::fclose(c);
    FILE* d = std::fopen((an + "/" + pre + "diag.csv").c_str(), "w");
    std::fprintf(d, "t,gen_relax,gen_gain,gen_prog,str_relax,str_gain,str_prog,str_ng_gain,str_ng_prog,coh\n");
    for (size_t i = 0; i < str.relax.size(); ++i)
        std::fprintf(d, "%.3f,%.3f,%.2f,%.2f,%.3f,%.2f,%.2f,%.2f,%.2f,%.3f\n", i * 960 / 48000.0, gen.relax[i], gen.gain[i], gen.prog[i],
                     str.relax[i], str.gain[i], str.prog[i], strNoGuard.gain[i], strNoGuard.prog[i], str.coh[i]);
    std::fclose(d);
    // ★★ b102 COHERENCE × NR SWEEP (VIBE_BC_NRSWEEP=1): Binaural AM + coherence + the listener's NR 50 % (standard and
    //   Adaptive), today (no cap) and capped (allowance 0 / 3 / 6 dB over the deeper of the two alone; a fixed 12 dB total),
    //   and the references: binaural + NR without coherence, SAM mono + NR. Full-length f32s in analysis/ (+ the excerpt
    //   WAVs of the shipping cap for both NRs).
    if (std::getenv("VIBE_BC_NRSWEEP")) {
        // cap: re = combined ≥ NR's own gain × allowance ("never more than NR alone + allow"); dp = re the deeper of the two
        struct V { const char* name; bool bin, coh, cap; float allow, ceil; bool reNr; float span; bool stackCap, credit; };
        const V vs[] = { { "bincoh_nocap", true, true, false, 0, 0, true, 0, true, true },                 // today
                         { "bincoh_cr", true, true, true, 0, 0, true, 0, false, true },                    // SNR credit only
                         { "bincoh_re0", true, true, true, 0, 0, true, 0, true, true },                    // credit + cap re NR +0
                         { "bincoh_re0nc", true, true, true, 0, 0, true, 0, true, false },                 // cap re NR +0, no credit
                         { "bincoh_re3", true, true, true, 3, 0, true, 0, true, true },
                         { "bincoh_pr6", true, true, true, 0, 0, true, 6, true, true },                    // credit + presence cap
                         { "bincoh_pr10", true, true, true, 0, 0, true, 10, true, true },
                         { "bincoh_ceil12", true, true, true, 60, -12, false, 0, true, true },
                         { "bincoh_dp0", true, true, true, 0, 0, false, 0, true, true },                   // credit + cap re the deeper alone
                         { "bin_nocoh", true, false, false, 0, 0, true, 0, true, true },
                         { "sam", false, false, false, 0, 0, true, 0, true, true } };
        BinauralCoherence probe(48000); probe.setMode(BinauralCoherence::Mode::Stronger); probe.setBinauralAmChain(true);
        const size_t lat = (size_t)probe.latency();
        for (int au = 0; au < 2; ++au) for (const V& v : vs) {
            Cap c; c.nrAuto = au == 1; c.capOn = v.cap; c.capAllowDb = v.allow; c.capCeilDb = v.ceil; c.capReNr = v.reNr; c.capSpanDb = v.span; c.stackCap = v.stackCap; c.credit = v.credit;
            runPipe(iq, v.bin, bw, c, !v.coh, false, false, kNr50);
            if (v.coh) for (auto* x : { &c.l, &c.r }) { const size_t n = x->size(); x->erase(x->begin(), x->begin() + (long)std::min(lat, n)); x->resize(n, 0.0f); }
            const std::string nm = std::string(au ? "nrada_" : "nrstd_") + v.name;
            writeF32(an + "/" + pre + nm + ".f32", c.l, c.r);
            std::fprintf(stderr, "%s%s: strength in use %.3f (slider %.3f), coherence credit %.1f dB\n", pre.c_str(), nm.c_str(),
                         c.strN ? c.strSum / c.strN : 0.0, kNr50, c.strN ? c.crSum / c.strN : 0.0);
            writeWav2(dir + "/" + pre + nm + ".wav", c.l, c.r, a, b);
        }
        std::fprintf(stderr, "NR sweep written\n");
    }
    std::printf("%s: wrote %.1f s excerpt from %.1f s; audio %zu samples\n", pre.c_str(), (b - a) / 48000.0, startS, bin.l.size());
    return diff == 0 ? 0 : 1;
}
