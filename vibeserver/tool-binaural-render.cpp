// ★★ b101 BINAURAL SAMPLES (Stuart 12-04): a recorded IQ file through the REAL RxPipeline, written as two stereo WAVs —
//    the ordinary mono (both ears the same) and the binaural one — for listening A/B. Written only, NEVER played.
//
//   tool-binaural-render <am|sam|usb|lsb|cw> <file.cu8> <rate> <startSec> <durSec> <bwHz> <outPrefix>
//     am/sam → <outPrefix>_mono.wav (the mode as it ships) and <outPrefix>_binaural-am.wav (setBinauralAm: L = lower
//              sideband, R = upper). AUTO bandwidth on in both (the default).
//     usb/lsb/cw → <outPrefix>_mono.wav and <outPrefix>_binaural-iq.wav (the same mono through BinauralIq — exactly what
//              the server makes as the listener's last stage).
//   cu8 = u8 interleaved I,Q, (u8 − 127.5) / 127.5, 0 Hz = the dial (the RAW IQ OUT captures in ~/VibeSDR-test-audio).
#include "vibedsp/vibedsp.h"
#include "vibedsp/binaural_iq.h"

#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using vibedsp::RxPipeline;
using cf32 = std::complex<float>;

static void writeWav(const std::string& path, const std::vector<float>& st, int rate) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { std::perror(path.c_str()); std::exit(1); }
    const uint32_t frames = (uint32_t)(st.size() / 2), bytes = frames * 4;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16); u16(1); u16(2); u32((uint32_t)rate); u32((uint32_t)rate * 4); u16(4); u16(16);
    std::fwrite("data", 1, 4, f); u32(bytes);
    for (float v : st) { float x = std::max(-1.0f, std::min(1.0f, v)); const int16_t s = (int16_t)std::lround(x * 32767.0f); std::fwrite(&s, 2, 1, f); }
    std::fclose(f);
    std::printf("wrote %s (%.1f s)\n", path.c_str(), frames / (double)rate);
}

struct Sink {
    std::vector<float> st; int ch = 0;
    static void audio(void* c, const float* pcm, int frames, int channels, int) {
        Sink* s = (Sink*)c; s->ch = channels;
        for (int i = 0; i < frames; ++i) { s->st.push_back(pcm[i * channels]); s->st.push_back(pcm[i * channels + channels - 1]); }
    }
};

int main(int argc, char** argv) {
    if (argc < 8) { std::fprintf(stderr, "usage: %s <am|sam|usb|lsb|cw> <file.cu8> <rate> <startSec> <durSec> <bwHz> <outPrefix>\n", argv[0]); return 2; }
    const std::string mode = argv[1];
    const double rate = std::atof(argv[3]), start = std::atof(argv[4]), dur = std::atof(argv[5]), bw = std::atof(argv[6]);
    const std::string out = argv[7];
    FILE* f = std::fopen(argv[2], "rb");
    if (!f) { std::perror(argv[2]); return 1; }
    std::fseek(f, (long)(start * rate) * 2, SEEK_SET);
    const size_t n = (size_t)(dur * rate);
    std::vector<uint8_t> raw(n * 2);
    const size_t got = std::fread(raw.data(), 2, n, f) ; std::fclose(f);
    std::vector<cf32> iq(got);
    for (size_t i = 0; i < got; ++i) iq[i] = cf32((raw[2 * i] - 127.5f) / 127.5f, (raw[2 * i + 1] - 127.5f) / 127.5f);

    RxPipeline::Mode m = mode == "am" ? RxPipeline::Mode::AM : mode == "sam" ? RxPipeline::Mode::SAM
                       : mode == "usb" ? RxPipeline::Mode::SSB_USB : mode == "lsb" ? RxPipeline::Mode::SSB_LSB : RxPipeline::Mode::CW;
    const bool amFam = mode == "am" || mode == "sam";
    std::vector<float> mono, bin;
    for (int pass = 0; pass < (amFam ? 2 : 1); ++pass) {
        Sink sink; RxPipeline::Callbacks cb{}; cb.ctx = &sink; cb.audio = &Sink::audio;
        RxPipeline rx; rx.start(rate, 1024, 10.0, 48000, cb);
        rx.setAmAutoBandwidth(true);
        rx.setHissEase(true);   // AGC New, as every listener hears it now
        if (pass == 1) rx.setBinauralAm(true);
        rx.setTune(mode == "cw" ? -600.0 : 0.0, m, bw);
        const int blk = 4096;
        for (size_t i = 0; i + blk <= iq.size(); i += blk) rx.feed(iq.data() + i, blk);
        (pass == 0 ? mono : bin) = sink.st;
    }
    writeWav(out + "_mono.wav", mono, 48000);
    if (amFam) { writeWav(out + "_binaural-am.wav", bin, 48000); return 0; }
    // Binaural I/Q: the mono (L, as both ears are the same) through the pair
    std::vector<float> x(mono.size() / 2);
    for (size_t i = 0; i < x.size(); ++i) x[i] = mono[2 * i];
    bin.resize(x.size() * 2);
    vibedsp::BinauralIq b; b.setLowerSideband(mode == "lsb");
    b.process(x.data(), bin.data(), (int)x.size());
    writeWav(out + "_binaural-iq.wav", bin, 48000);
    return 0;
}
