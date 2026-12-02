// nr_replay — off-air IQ through the REAL receive chain (vibedsp RxPipeline: the server's channel filter, demodulator
// and AGC, at the per-listener defaults), written at exactly the point where VibeServer's per-listener NR sits.
//
//   nr_replay <iq.u8> <mode: usb|lsb|am|sam|sau|sal> <out.wav> [seconds] [dial offset Hz from the IQ centre]
//
// Input: rtl_tcp-style unsigned 8-bit I,Q interleaved at 48 000 pairs/s; the dial at 0 Hz unless an offset is given.
// Output: 48 kHz mono float WAV of the pipeline's audio callback — what local_sdr_shim's onClientAudio hands to the
// listener's NR (Impl::ClientDsp nrEng->process, after the decoder tap, before squelch). ★ The NR is NOT run here:
// the server's NR is a pure function of that audio stream, in place, so running the old or new NR afterwards on this
// file is exactly what the server does (block sizes do not matter to either engine — both are streaming).
// ★ Also writes <out.wav>.lv: per callback block (frames, the AGC gain in dB, the AM carrier in dB or NaN) — what the
// server hands its NR with each block (VoiceNR::setInputGainDb / setCarrierDb).
// Per-listener defaults as the shim sets them (paramsFor / clientRetune): USB/LSB 2700 Hz, AM-family 10 000 Hz, auto
// bandwidth OFF, no NB, fftRate 10. ★ SILENT: nothing is played.
#include "vibedsp.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
using namespace vibedsp;
using M = RxPipeline::Mode;
struct Sink { std::vector<float> mono; std::vector<float> lv; RxPipeline* p = nullptr; };
static void audioCb(void* c, const float* pcm, int frames, int ch, int) {
    auto* s = (Sink*)c;
    for (int i = 0; i < frames; ++i) s->mono.push_back(ch == 2 ? 0.5f * (pcm[2 * i] + pcm[2 * i + 1]) : pcm[i]);
    // ★ the NR's per-block readouts, exactly as the server's audio callback reads them (RxPipeline::audioGainDb / carrierDb)
    s->lv.push_back((float)frames); s->lv.push_back(s->p->audioGainDb()); s->lv.push_back(s->p->carrierDb());
}
int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: nr_replay <iq.u8> <usb|lsb|am|sam|sau|sal> <out.wav> [seconds]\n"); return 2; }
    const std::string mode = argv[2];
    const double secs = argc > 4 && std::atof(argv[4]) > 0 ? std::atof(argv[4]) : 1e9;
    const double dialOff = argc > 5 ? std::atof(argv[5]) : 0.0;   // e.g. -500: the 60 m channel 5398.5 in an IQ centred on 5399.0
    FILE* f = std::fopen(argv[1], "rb"); if (!f) { std::perror(argv[1]); return 1; }
    std::vector<unsigned char> raw;
    { unsigned char b[1 << 16]; size_t r; while ((r = std::fread(b, 1, sizeof b, f)) > 0 && raw.size() < (size_t)(secs * 96000)) raw.insert(raw.end(), b, b + r); }
    std::fclose(f);
    const int rate = 48000;
    std::vector<cf32> z(raw.size() / 2);
    for (size_t i = 0; i < z.size(); ++i) z[i] = cf32((raw[2 * i] - 127.5f) / 127.5f, (raw[2 * i + 1] - 127.5f) / 127.5f);
    M m = M::SSB_USB; double bw = 2700;
    if (mode == "lsb") m = M::SSB_LSB;
    else if (mode == "am") { m = M::AM; bw = 10000; }
    else if (mode == "sam") { m = M::SAM; bw = 10000; }
    else if (mode == "sau") { m = M::SAM_U; bw = 10000; }
    else if (mode == "sal") { m = M::SAM_L; bw = 10000; }
    Sink s; RxPipeline::Callbacks cb; cb.ctx = &s; cb.audio = audioCb;
    RxPipeline p; p.setMeasureThread(false); s.p = &p;
    p.start(rate, 1024, 10.0, 48000, cb);
    p.setAmAutoBandwidth(false);
    p.setTune(dialOff, m, bw);
    for (size_t i = 0; i < z.size(); i += rate / 50) p.feed(z.data() + i, (int)std::min<size_t>(rate / 50, z.size() - i));
    p.stop();
    FILE* o = std::fopen(argv[3], "wb"); if (!o) return 1;
    const unsigned n = (unsigned)s.mono.size(), bytes = n * 4;
    auto u32 = [&](unsigned v) { std::fwrite(&v, 4, 1, o); }; auto u16 = [&](unsigned short v) { std::fwrite(&v, 2, 1, o); };
    std::fwrite("RIFF", 1, 4, o); u32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, o); u32(16); u16(3); u16(1);
    u32(48000); u32(48000 * 4); u16(4); u16(32); std::fwrite("data", 1, 4, o); u32(bytes);
    std::fwrite(s.mono.data(), 4, n, o); std::fclose(o);
    // sidecar <out.wav>.lv: float triplets (frames, AGC gain dB, carrier dB or NaN) per audio callback
    { FILE* l = std::fopen((std::string(argv[3]) + ".lv").c_str(), "wb"); if (l) { std::fwrite(s.lv.data(), 4, s.lv.size(), l); std::fclose(l); } }
    double e = 0; float pk = 0; for (float v : s.mono) { e += (double)v * v; pk = std::max(pk, std::fabs(v)); }
    std::fprintf(stderr, "%s %s: %.1f s of audio, rms %.4f, peak %.3f\n", argv[1], mode.c_str(), n / 48000.0, std::sqrt(e / std::max(1u, n)), pk);
    return 0;
}
