// test-iq-host.cpp — V12 b101: the HF data decoders on the DECODER TAP, through a real DecoderHost (vibe_decoder_host.h,
// vibe_hf_iq.h). What the shim and the background runner rely on:
//   • "dsc" (MF/HF), "sitora", "hfdl" and "navtex" ask for the flat ±3.2 kHz tap (decoderTap()) — and since
//     b101-iq-decoders2 so do VHF DSC and RTTY ("fsk"): every decoder that reads audio takes it from the tap's own receiver
//     (TapAudio) on an SSB / CW dial (VHF DSC's NFM dial then keeps the audio — test-iq-audio covers that);
//   • the tap's blocks (feedChannelIq …, wide) decode — at a tap rate that is not 12 kS/s, on USB and on LSB (the host
//     reads the sideband from its rfOfAudio) — while the audio beside them is NOT decoded (silence here, a call there);
//   • with no tap for 2 s the audio is decoded again (a source with no IQ: an Icom);
//   • HFDL: the off-air fixture (test/fixtures/hfdl/, two logons) as tap blocks — both, with their positions.
// ★ Silent: nothing is played. Run from the repository root (the HFDL fixture).
#include "vibe_decoder_host.h"
#include "../tools/dsc-bench/dsc_synth.h"
#include "../tools/sitor-bench/sitor_synth.h"

#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>

using namespace vibe;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }

struct Peer : DecoderPeer {
    std::mutex m; std::vector<std::vector<uint8_t>> bin; std::vector<std::string> txt;
    bool open() const override { return true; }
    void binary(const uint8_t* d, size_t n) override { std::lock_guard<std::mutex> lk(m); bin.emplace_back(d, d + n); }
    void text(const std::string& s) override { std::lock_guard<std::mutex> lk(m); txt.push_back(s); }
    std::string decoded() {
        std::lock_guard<std::mutex> lk(m); std::string o;
        for (auto& f : bin) if (f.size() >= 13 && f[0] == 0x01) o.append((const char*)f.data() + 13, f.size() - 13);
        return o;
    }
    int count(const std::string& needle) { std::lock_guard<std::mutex> lk(m); int n = 0; for (auto& t : txt) n += t.find(needle) != std::string::npos; return n; }
};

/** A DSC call as complex baseband at `rate`: CPFSK, `offHz` ± 85 Hz (B = 1 = the lower tone on USB), 100 Bd, amplitude a. */
static std::vector<std::complex<float>> dscIq(const std::vector<uint8_t>& bits, double rate, double offHz, double a, bool lowerIsOne = true) {
    std::vector<std::complex<float>> v;
    const double spb = rate / 100.0; double ph = 0; size_t n = 0;
    for (size_t k = 0; k < bits.size(); ++k) {
        const double f = offHz + ((bits[k] != 0) == lowerIsOne ? -85.0 : 85.0);
        const size_t end = (size_t)std::llround((double)(k + 1) * spb);
        for (; n < end; ++n) { v.emplace_back((float)(a * std::cos(ph)), (float)(a * std::sin(ph))); ph += 2 * M_PI * f / rate; }
        ph = std::fmod(ph, 2 * M_PI);
    }
    return v;
}

static void drain(DecoderHost& h) {
    for (int w = 0; w < 500 && (h.queued() || h.queuedChannelIqSec() > 0); ++w) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
}

/** Tap blocks of `x` (20 ms each) with silent audio beside them, paced so neither queue drops. */
static void feedTap(DecoderHost& h, const std::vector<std::complex<float>>& x, double rate, bool withAudio = true) {
    const int blk = (int)(rate * 0.02);
    std::vector<float> sil(960, 0.0f);
    for (size_t i = 0; i < x.size(); i += (size_t)blk) {
        h.feedChannelIq(x.data() + i, (int)std::min<size_t>((size_t)blk, x.size() - i), rate, true);
        if (withAudio) h.feed(sil.data(), (int)sil.size(), 1, NAN);
        while (h.queuedChannelIqSec() > 0.5) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

int main() {
    using namespace dscsynth;
    const auto cs = calls();
    const auto bits = vibe::dsc::build::transmission(cs[0].syms, {}, 200);   // the distress alert
    const double tapRate = 13371.4;                                          // ★ not 12 kS/s: HfIqFront resamples

    std::printf("── which decoders ask for the flat tap\n");
    {
        DecoderHost::Env e; e.dialHz = [] { return 2185800.0; }; e.rfOfAudio = [](double a) { return 2185800.0 + a; };
        vibeavi::Tracker tr(false); e.aircraft = &tr;
        struct C { const char* ext; const char* msg; bool want; } cases[] = {
            { "dsc", "{\"band\":\"hf\",\"center_frequency\":1700}", true }, { "dsc", "{\"band\":\"vhf\"}", true },
            { "sitora", "{}", true }, { "hfdl", "{}", true }, { "navtex", "{}", true }, { "fsk", "{}", true } };
        for (const auto& c : cases) {
            DecoderHost h(e, "s");
            h.start(c.ext, c.msg);
            const auto w = h.decoderTap();
            ok((w.hz == HfIqFront::kTapHalfHz && w.flat) == c.want && (c.want || w.hz == 0),
               std::string(c.ext) + " " + c.msg + (c.want ? ": the flat ±3.2 kHz tap" : ": no tap"));
            h.shutdown();
        }
        ok(DecoderHost::hfIqRunning().load() == 0, "every HF data decoder gave the tap back when it stopped");
        ok(DecoderHost::audTapRunning().load() == 0, "…and every audio decoder (b101-iq-decoders2)");
    }

    std::printf("── DSC on the tap: USB and LSB, at %.1f S/s, the audio beside it silent\n", tapRate);
    for (int lsb = 0; lsb < 2; ++lsb) {
        const double dial = lsb ? 2189200.0 : 2185800.0;
        DecoderHost::Env e;
        e.dialHz = [dial] { return dial; };
        e.rfOfAudio = [dial, lsb](double a) { return lsb ? dial - a : dial + a; };
        DecoderHost h(e, "s1");
        auto p = std::make_shared<Peer>(); h.addPeer(p);
        h.start("dsc", "{\"band\":\"hf\",\"center_frequency\":1700}");
        // the call at RF 2187.5 kHz: +1700 Hz from a USB dial, −1700 Hz from an LSB one. LSB inverts the tones' order in
        // the audio, as on the air (the receiver tries both senses).
        std::vector<std::complex<float>> x((size_t)tapRate, 0.0f);
        const auto sig = dscIq(bits, tapRate, lsb ? -1700.0 : 1700.0, 0.01);
        x.insert(x.end(), sig.begin(), sig.end());
        x.resize(x.size() + (size_t)tapRate * 2, 0.0f);
        Rng rng(5);
        for (auto& v : x) v += std::complex<float>((float)(0.0005 * rng.gauss()), (float)(0.0005 * rng.gauss()));
        feedTap(h, x, tapRate);
        drain(h);
        const std::string txt = p->decoded();
        ok(txt.find("2187.5 kHz  DISTRESS") != std::string::npos, std::string(lsb ? "LSB" : "USB") + ": the distress alert from the tap, at 2187.5 kHz");
        h.shutdown();
    }

    std::printf("── no tap: the audio is decoded again (an Icom's)\n");
    {
        DecoderHost::Env e; e.dialHz = [] { return 2185800.0; }; e.rfOfAudio = [](double a) { return 2185800.0 + a; };
        DecoderHost h(e, "s2");
        auto p = std::make_shared<Peer>(); h.addPeer(p);
        h.start("dsc", "{\"band\":\"hf\",\"center_frequency\":1700}");
        Rng rng(11);
        const auto a = render(bits, false, 10, rng, 0.5, 1.0);
        for (size_t i = 0; i < a.size(); i += 1024) {
            h.feed(a.data() + i, (int)std::min<size_t>(1024, a.size() - i), 1, NAN);
            while (h.queued() > 48000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        std::vector<float> z(48000, 0.0f); h.feed(z.data(), (int)z.size(), 1, NAN);
        drain(h);
        ok(p->decoded().find("DISTRESS") != std::string::npos, "the alert from the audio when no tap block has come");
        h.shutdown();
    }

    std::printf("── HFDL: the off-air fixture as tap blocks (6535 kHz, two logons)\n");
    {
        FILE* fx = std::fopen("test/fixtures/hfdl/rx888-6535khz-20261201T2136Z-12k.cu8", "rb");
        ok(fx != nullptr, "the fixture (run from the repository root)");
        if (fx) {
            std::vector<uint8_t> raw; uint8_t blk[8192]; size_t r;
            while ((r = std::fread(blk, 1, sizeof blk, fx)) > 0) raw.insert(raw.end(), blk, blk + r);
            std::fclose(fx);
            // the fixture is the channel with its carrier at 0 Hz; the tap holds the dial at 0 Hz, the carrier at +1440
            std::vector<std::complex<float>> x(raw.size() / 2);
            for (size_t i = 0; i < x.size(); ++i) {
                const std::complex<float> v((raw[2 * i] - 127.5f) / 127.5f, (raw[2 * i + 1] - 127.5f) / 127.5f);
                x[i] = v * std::polar(1.0f, (float)(2 * M_PI * 1440.0 * (double)(i % 12000) / 12000.0));
            }
            x.resize(x.size() + 12000 * 5, 0.0f);
            DecoderHost::Env e; e.dialHz = [] { return 6535000.0; }; e.rfOfAudio = [](double a) { return 6535000.0 + a; };
            vibeavi::Tracker tr(false); e.aircraft = &tr;
            DecoderHost h(e, "s3");
            auto p = std::make_shared<Peer>(); h.addPeer(p);
            h.start("hfdl", "{}");
            feedTap(h, x, 12000.0);
            drain(h);
            const std::string txt = p->decoded();
            ok(txt.find("KNE572") != std::string::npos && txt.find("CAL082") != std::string::npos, "both logons from the tap (KNE572, CAL082)");
            ok(txt.find("21.81 N 38.56 E") != std::string::npos && txt.find("51.14 N 1.93 E") != std::string::npos, "with their positions");
            h.shutdown();
        }
    }
    std::printf("── SITOR-A on the tap: the synthetic link (tools/sitor-bench) as REAL audio handed over as tap blocks at 48 kS/s —\n"
                "   its mirror image at -1000 Hz must be rejected by the IQ path's own filters\n");
    {
        const std::string t1 = "QTH 43.10N 009.25E ETA LA SPEZIA 0600Z\nPLEASE ADVISE BERTH (MV TEST)", t2 = "BERTH 4 CONFIRMED, PILOT AT 0530Z", t3 = "THANKS QRU";
        const sitorsynth::Plan L = sitorsynth::makeLink("002320204", "364775427", t1, t2, t3, 4, 7);
        for (double snr : { 15.0, 0.0 }) {
            const auto a = sitorsynth::render(L, 48000, 1000, snr, snr > 5 ? -6 : 0, snr > 5 ? 1 : 2);
            std::vector<std::complex<float>> x(a.size());
            for (size_t i = 0; i < a.size(); ++i) x[i] = std::complex<float>(a[i], 0.0f);
            x.resize(x.size() + 48000 * 3, 0.0f);
            DecoderHost::Env e; e.dialHz = [] { return 8414000.0; }; e.rfOfAudio = [](double f) { return 8414000.0 + f; };
            DecoderHost h(e, "s4");
            auto p = std::make_shared<Peer>(); h.addPeer(p);
            h.start("sitora", "{\"center_frequency\":1000}");
            feedTap(h, x, 48000.0);
            drain(h);
            std::string got;   // the printed characters, without the [side] labels and the [event] lines
            { const std::string all = p->decoded(); bool br = false;
              for (char c : all) { if (c == '[') br = true; else if (c == ']') br = false; else if (!br && c != '\n' && c != ' ') got += c; } }
            std::string want; for (char c : L.printed) if (c != '\n' && c != ' ') want += c;
            size_t same = 0; for (size_t i = 0; i < std::min(got.size(), want.size()); ++i) same += got[i] == want[i];
            const double frac = want.empty() ? 0 : (double)same / (double)want.size();
            char b[200]; std::snprintf(b, sizeof b, "%.0f dB: %.1f %% of the link's characters in place (%zu / %zu)", snr, 100 * frac, same, want.size());
            ok(snr > 5 ? frac > 0.99 : frac > 0.90, b);
            h.shutdown();
        }
    }
    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
