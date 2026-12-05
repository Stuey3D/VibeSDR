// tool-nr-fade — ★★ b102 the listener NR through a FADING AM station: standard vs Adaptive, with and without the fade guard.
//
//   tool-nr-fade <iq.cu8> <outDir> <prefix> [startS] [durS] [bwHz] [strength] [usb [dialOffsetHz]]
//
// The REAL RxPipeline (hiss ease ON = curve D, as shipped) on raw u8 IQ (48 kS/s, the carrier at 0 Hz), run twice — SAM mono
// and Binaural AM (the coherence filter live, Stronger, as shipped) — each callback block captured WITH the levels the server
// hands the listener NR for it (audioGainDb, carrierDb, chanSnrDb: local_sdr_shim.cpp onClientAudio / the web's side
// channel). The listener NR (VoiceNR, broadcast hint on — AM in a broadcast band) is then replayed over those blocks exactly
// as the server runs it after the callback (linked on Binaural AM's two ears, plain on mono), at the given strength
// (default 0.625 = the web slider's 50 %, vfoDsp.ts p/80):
//   off         no NR
//   std         standard NR (Adaptive off)
//   ada         Adaptive NR, fade guard OFF (= today: setFadeGuardTest(false))
//   adaG        Adaptive NR, fade guard on (the default)
//   stdG        standard NR with the guard flag on (must be bit-identical to std — the guard is Adaptive-only)
// Writes <prefix>{sam,bin}-{off,std,ada,adaG}.f32 (full length, interleaved stereo, NR latency removed) + carrier.f32 (10 ms),
// diag-{sam,bin}.csv (per hop: strength in use, fade dB, guard), and 16-bit WAV excerpts [startS, startS + durS) at the same
// gain, no normalising. Prints the NR's CPU. ★ SILENT: files only, nothing is played.
#include "vibedsp/vibedsp.h"
#include "vibedsp/voice_clean.h"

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

struct Block { size_t off; int n; float gain, car, snr, lo, hi, hetHz; int het; };
struct Cap { std::vector<float> l, r; std::vector<Block> blk; const RxPipeline* p = nullptr; int ch = 1; };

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
static void writeF32(const std::string& path, const std::vector<float>& l, const std::vector<float>& r) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::perror(path.c_str()); return; }
    std::vector<float> il(l.size() * 2);
    for (size_t i = 0; i < l.size(); ++i) { il[2 * i] = l[i]; il[2 * i + 1] = r[i]; }
    std::fwrite(il.data(), 4, il.size(), f);
    std::fclose(f);
}

struct Chain { const char* tag; const char* name; bool binaural, coherence, autoBw, het; bool usb = false; double dialHz = 0.0; };

static void capture(const std::vector<std::complex<float>>& iq, const Chain& ch, double bw, Cap& cap) {
    const bool binaural = ch.binaural;
    RxPipeline::Callbacks cb; cb.ctx = &cap;
    cb.audio = [](void* c, const float* pcm, int frames, int ch, int) {
        auto* k = (Cap*)c;
        k->ch = ch;
        const SyncAm::Status as = k->p->amSyncStatus();
        k->blk.push_back({ k->l.size(), frames, k->p->audioGainDb(), k->p->carrierDb(), k->p->chanSnrDb(), as.appLoHz, as.appHiHz,
                           k->p->hetNotchHz(), k->p->hetNotchTones() });
        for (int i = 0; i < frames; ++i) {
            if (ch == 2) { k->l.push_back(pcm[2 * i]); k->r.push_back(pcm[2 * i + 1]); }
            else { k->l.push_back(pcm[i]); k->r.push_back(pcm[i]); }
        }
    };
    RxPipeline p; p.setMeasureThread(false);
    cap.p = &p;
    p.setHissEase(true);
    p.setBinauralAm(binaural);
    p.setBinauralCoherenceBench(!ch.coherence);   // ★ the coherence filter LIVE (Stronger) unless this chain says not
    p.setAmAutoBandwidth(ch.autoBw);              // ★ the listener's AUTO (AM auto bandwidth: SyncAm chooses 2.5…9 kHz a side)
    p.setHetNotch(ch.het);                        // ★ AUTO NOTCH in the AM family = the whistle notch (het_notch)
    p.start(48000.0, 1024, 20.0, 48000, cb);
    p.setTune(ch.dialHz, ch.usb ? M::SSB_USB : binaural ? M::AM : M::SAM, ch.usb ? 2700.0 : bw);
    for (size_t i = 0; i < iq.size(); i += 4800) {
        const int m = (int)std::min<size_t>(4800, iq.size() - i);
        p.feed(reinterpret_cast<const cf32*>(iq.data() + i), m);
    }
    if (binaural && !p.binauralAmActive()) std::fprintf(stderr, "!! binaural AM did not become active\n");
    p.stop();
    cap.p = nullptr;
}

struct Out { std::vector<float> l, r; double cpu = 0; std::vector<float> sIn, fade; };

// the listener NR over the captured blocks, as the server's onClientAudio runs it
static Out replay(const Cap& c, float strength, bool autoOn, bool guard) {
    Out o; o.l = c.l; o.r = c.r;
    if (strength < 0.0f) return o;
    VoiceNR nr(48000);
    nr.setFadeGuardTest(guard);
    nr.setStrength(strength);
    std::vector<float> fx;
    const auto t0 = Clk::now();
    for (const Block& b : c.blk) {
        nr.setBroadcastHint(true);
        nr.setInputGainDb(b.gain); nr.setCarrierDb(b.car);
        nr.setAuto(autoOn); nr.setChannelSnrDb(b.snr);
        if (c.ch == 2) {
            fx.resize((size_t)b.n * 2);
            for (int i = 0; i < b.n; ++i) { fx[2 * i] = o.l[b.off + i]; fx[2 * i + 1] = o.r[b.off + i]; }
            nr.processLinkedInterleaved(fx.data(), b.n);
            for (int i = 0; i < b.n; ++i) { o.l[b.off + i] = fx[2 * i]; o.r[b.off + i] = fx[2 * i + 1]; }
        } else {
            nr.process(o.l.data() + b.off, b.n);
            std::memcpy(o.r.data() + b.off, o.l.data() + b.off, sizeof(float) * b.n);
        }
        o.sIn.push_back(nr.strengthInUse()); o.fade.push_back(nr.fadeDb());
    }
    o.cpu = std::chrono::duration<double>(Clk::now() - t0).count();
    const size_t lat = (size_t)nr.latency();
    for (auto* v : { &o.l, &o.r }) { const size_t n = v->size(); v->erase(v->begin(), v->begin() + (long)std::min(lat, n)); v->resize(n, 0.0f); }
    return o;
}

int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: %s iq.cu8 outDir prefix [startS] [durS] [bwHz] [strength] [usb [dialOffsetHz]]\n", argv[0]); return 2; }
    const std::string path = argv[1], dir = argv[2], pre = argv[3];
    const double startS = argc > 4 ? std::atof(argv[4]) : 30.0;
    const double durS = argc > 5 ? std::atof(argv[5]) : 75.0;
    const double bw = argc > 6 ? std::atof(argv[6]) : 9000.0;
    const float st = argc > 7 ? (float)std::atof(argv[7]) : 50.0f / 80.0f;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { std::perror(path.c_str()); return 1; }
    std::vector<uint8_t> raw;
    { uint8_t buf[65536]; size_t g; while ((g = std::fread(buf, 1, sizeof buf, f)) > 0) raw.insert(raw.end(), buf, buf + g); }
    std::fclose(f);
    std::vector<std::complex<float>> iq(raw.size() / 2);
    for (size_t i = 0; i < iq.size(); ++i) iq[i] = { (raw[2 * i] - 127.5f) / 128.0f, (raw[2 * i + 1] - 127.5f) / 128.0f };
    const double secs = iq.size() / 48000.0;
    std::fprintf(stderr, "%s: %.1f s of IQ, NR strength %.3f\n", path.c_str(), secs, st);
    std::vector<float> carDb;
    for (size_t i = 0; i + 480 <= iq.size(); i += 480) {
        std::complex<double> s = 0; for (int k = 0; k < 480; ++k) s += std::complex<double>(iq[i + k]);
        carDb.push_back((float)(20.0 * std::log10(std::abs(s) / 480.0 + 1e-9)));
    }
    mkdir(dir.c_str(), 0755);
    const std::string an = dir + "/analysis";
    mkdir(an.c_str(), 0755);
    { FILE* c = std::fopen((an + "/" + pre + "carrier.f32").c_str(), "wb"); std::fwrite(carDb.data(), 4, carDb.size(), c); std::fclose(c); }
    int bad = 0;
    // sam / bin: the NR alone on SAM and on Binaural AM (coherence live) — no AUTO, no notch (the NR's own measurement).
    // full / fullnc / fullnn: ★ Stuart's AM chain — Binaural AM + coherence (Stronger, built in) + AUTO bandwidth + AUTO NOTCH (the
    //   whistle notch) + hiss ease + Adaptive NR; and the same without the coherence filter / without the notch.
    const Chain chains[] = {
        { "sam", "SAM", false, true, false, false },
        { "bin", "Binaural-AM", true, true, false, false },
        { "full", "FULL-Binaural-coherence-AUTO-BW-AUTO-NOTCH", true, true, true, true },
        { "fullnc", "FULL-without-coherence", true, false, true, true },
        { "fullnn", "FULL-without-notch", true, true, true, false },   // ★ is the notch taking programme tones?
    };
    // ★ [mode] = "usb": one SSB chain instead (the VOLMET / 60 m recordings: the dial = the IQ centre, USB 2.7 kHz) — the
    //   guard needs an AM carrier, so this must come out bit-identical guard on or off
    const bool usbOnly = argc > 8 && std::string(argv[8]) == "usb";
    const Chain usbChain[] = { { "usb", "USB", false, false, false, false, true, argc > 9 ? std::atof(argv[9]) : 0.0 } };
    for (const Chain& chn : usbOnly ? std::vector<Chain>(usbChain, usbChain + 1) : std::vector<Chain>(chains, chains + 5)) {
        const bool binaural = chn.binaural;
        const std::string tag = chn.tag;
        Cap cap; capture(iq, chn, bw, cap);
        Out off = replay(cap, -1.0f, false, false);
        Out sd = replay(cap, st, false, false);
        Out sdG = replay(cap, st, false, true);
        Out ad = replay(cap, st, true, false);
        Out adG = replay(cap, st, true, true);
        size_t d = 0; for (size_t i = 0; i < sd.l.size(); ++i) d += sd.l[i] != sdG.l[i] || sd.r[i] != sdG.r[i];
        if (chn.usb) {
            size_t da = 0; for (size_t i = 0; i < ad.l.size(); ++i) da += ad.l[i] != adG.l[i];
            std::fprintf(stderr, "%s: ADAPTIVE NR, guard on vs off: %zu samples differ (must be 0 — no carrier)\n", tag.c_str(), da);
            if (da) bad = 1;
        }
        std::fprintf(stderr, "%s: standard NR, guard flag on vs off: %zu samples differ (must be 0)\n", tag.c_str(), d);
        if (d) bad = 1;
        std::fprintf(stderr, "%s: NR CPU %% of a core: std %.3f  adaptive %.3f  adaptive+guard %.3f\n", tag.c_str(),
                     100 * sd.cpu / secs, 100 * ad.cpu / secs, 100 * adG.cpu / secs);
        writeF32(an + "/" + pre + tag + "-off.f32", off.l, off.r);
        writeF32(an + "/" + pre + tag + "-std.f32", sd.l, sd.r);
        writeF32(an + "/" + pre + tag + "-ada.f32", ad.l, ad.r);
        writeF32(an + "/" + pre + tag + "-adaG.f32", adG.l, adG.r);
        FILE* q = std::fopen((an + "/" + pre + "diag-" + tag + ".csv").c_str(), "w");
        std::fprintf(q, "t,gain,car,snr,std_fade,ada_s,ada_fade,adaG_s,adaG_fade,edge_lo,edge_hi,het_hz,het_tones\n");
        for (size_t i = 0; i < cap.blk.size(); ++i)
            std::fprintf(q, "%.4f,%.2f,%.2f,%.2f,%.2f,%.3f,%.2f,%.3f,%.2f,%.0f,%.0f,%.0f,%d\n", cap.blk[i].off / 48000.0, cap.blk[i].gain, cap.blk[i].car,
                         cap.blk[i].snr, sd.fade[i], ad.sIn[i], ad.fade[i], adG.sIn[i], adG.fade[i], cap.blk[i].lo, cap.blk[i].hi,
                         cap.blk[i].hetHz, cap.blk[i].het);
        std::fclose(q);
        const size_t a = (size_t)(startS * 48000), b = (size_t)((startS + durS) * 48000);
        const std::string nm = chn.name;
        writeWav2(dir + "/" + pre + nm + "-1-NR-off.wav", off.l, off.r, a, b);
        writeWav2(dir + "/" + pre + nm + "-2-NR50-standard.wav", sd.l, sd.r, a, b);
        writeWav2(dir + "/" + pre + nm + "-3-NR50-adaptive-today.wav", ad.l, ad.r, a, b);
        writeWav2(dir + "/" + pre + nm + "-4-NR50-adaptive-fade-guard.wav", adG.l, adG.r, a, b);
    }
    return bad;
}
