// test-iq-audio.cpp — b101-iq-decoders2: the listener-opened AUDIO decoders (WEFAX, SSTV, RTTY, CW, PSK, the keyboard
// modes, Single spots …) read the DECODER TAP through their own fixed receiver (vibe_hf_iq.h TapAudio), not the
// listener's audio (Stuart 12-02: "the auto BW / Adaptive NR can be for listener audio only — it's also protected from
// squelch and any user settings that may break the audio"). docs/v12/IQ-DECODERS.md.
//
//   test-iq-audio                  the synthetic checks (silent; pass / fail):
//     • TapAudio on its own: the SSB band passes a tone at its audio frequency at the AGC's level and stops the other
//       sideband; the CW band is centred on the pitch;
//     • which decoders ask for the flat tap (every audio decoder, Single spots; not a skimmer), and give it back;
//     • PSK31 through a DecoderHost: the TAP's signal is decoded while the listener's AUDIO carries a different station
//       (it must not be decoded), the opposite sideband carries a third (it must not be decoded either); on USB and LSB;
//     • an FM dial: the tap is not used — the listener's audio is decoded (and inputNow() says "audio");
//     • no tap for 2 s: the audio is decoded again (an Icom, a replay).
//   test-iq-audio --wefax FILE.cu8 OUTDIR [START_S END_S]
//     the real chart (~/VibeSDR-test-audio/nr-buzzer-wefax-2026-12-02/wefax_4610000_48000.cu8, Northwood 4610 kHz, USB dial
//     −1900 Hz) through the server's own per-listener RxPipeline, three ways at once, each into a real DecoderHost "wefax":
//       ref    fixed 2.7 kHz, AUTO off, NR off: the listener's audio (the clean reference)
//       old    AUTO on: the listener's audio before NR — what a listener-opened WEFAX read up to b101
//       tap    AUTO on + NR 100 % (VoiceNR 2.0) + a chattering squelch on the audio the host is ALSO fed, and the pipeline's
//              decoder tap → what it reads now
//     writes OUTDIR/{ref,old,tap}.pgm (the last chart's lines) and the decode threads' CPU; scripts/test-iq-audio-wefax.sh
//     compares them (wfcmp: corr ≥ 0.98 and dLine 0 = the header intact, for tap).
// ★ Silent: nothing is played.
#include "vibe_decoder_host.h"
#include "vibedsp/voice_clean.h"
#include "../tools/psk-bench/psk_synth.h"
#include "../tools/cw-bench/cw_synth.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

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

static double toneDb(const std::vector<float>& x, double hz, double rate, size_t from) {
    double re = 0, im = 0; size_t n = 0;
    for (size_t i = from; i < x.size(); ++i, ++n) { const double p = 2 * M_PI * hz * (double)i / rate; re += x[i] * std::cos(p); im -= x[i] * std::sin(p); }
    if (!n) return -300;
    const double a = 2.0 * std::sqrt(re * re + im * im) / (double)n;   // the tone's peak amplitude
    return 20.0 * std::log10(a + 1e-12);
}

// ── the synthetic checks ─────────────────────────────────────────────────────────────────────────────────────────────
static void tapAudioUnit() {
    std::printf("── TapAudio on its own\n");
    const double r = HfIqFront::kRate;
    auto run = [&](TapAudio& ta, double hz, double amp) {
        std::vector<vibedsp::cf32> z((size_t)(r * 3));
        for (size_t i = 0; i < z.size(); ++i) z[i] = std::polar((float)amp, (float)(2 * M_PI * hz * (double)i / r));
        std::vector<float> out, all;
        for (size_t i = 0; i < z.size(); i += 600) { ta.process(z.data() + i, (int)std::min<size_t>(600, z.size() - i), out); all.insert(all.end(), out.begin(), out.end()); }
        return all;
    };
    { TapAudio ta; ta.setForMode(false, 0);
      const auto a = run(ta, 1000, 0.01);
      ok(std::fabs(a.size() - 3 * 48000.0) < 200, "three seconds in, three seconds out at 48 kS/s (" + std::to_string(a.size()) + ")");
      // ★ the last half second: the AGC's 400 ms release lifts a weak start over ~2 s (the audio AGC's own law)
      const double d = toneDb(a, 1000, 48000, a.size() - 24000);
      ok(std::fabs(d - 20 * std::log10(0.25)) < 1.0, "USB 1000 Hz, 40 dB down: levelled to the audio AGC's setpoint (" + std::to_string(d) + " dBFS peak)"); }
    { TapAudio ta; ta.setForMode(false, 0);
      const auto ref = run(ta, 1000, 0.25);
      TapAudio tb; tb.setForMode(false, 0);
      // the other sideband, alone, at the same level: what reaches the audio relative to the wanted one
      std::vector<vibedsp::cf32> z((size_t)(r * 3));
      for (size_t i = 0; i < z.size(); ++i) z[i] = std::polar(0.25f, (float)(-2 * M_PI * 1000.0 * (double)i / r)) + std::polar(0.25f, (float)(2 * M_PI * 1700.0 * (double)i / r));
      std::vector<float> out, all;
      for (size_t i = 0; i < z.size(); i += 600) { tb.process(z.data() + i, 600, out); all.insert(all.end(), out.begin(), out.end()); }
      const double img = toneDb(all, 1000, 48000, 48000), want = toneDb(all, 1700, 48000, 48000);
      ok(want - img > 45, "the other sideband (−1000 Hz) beside a wanted 1700 Hz: " + std::to_string((int)(want - img)) + " dB down (≥ 45)"); }
    { TapAudio ta; ta.setForMode(true, 600);
      ok(std::fabs(ta.lo() - 150) < 1 && std::fabs(ta.hi() - 1050) < 1, "CW: the band is 600 ± 450 Hz");
      TapAudio tb; tb.setForMode(true, 600);
      std::vector<vibedsp::cf32> z((size_t)(r * 3));
      for (size_t i = 0; i < z.size(); ++i) z[i] = std::polar(0.25f, (float)(2 * M_PI * 600.0 * (double)i / r)) + std::polar(0.25f, (float)(2 * M_PI * 2000.0 * (double)i / r));
      std::vector<float> out, all;
      for (size_t i = 0; i < z.size(); i += 600) { tb.process(z.data() + i, 600, out); all.insert(all.end(), out.begin(), out.end()); }
      ok(toneDb(all, 600, 48000, 48000) - toneDb(all, 2000, 48000, 48000) > 45, "CW: a neighbour at 2000 Hz is stopped (the pitch's 600 Hz kept)"); }
    // ★★★ Option A: the CW window follows the listener's CW filter, clamped to ±50…±450 Hz
    { TapAudio a; a.setForMode(true, 600, 100);
      ok(std::fabs(a.lo() - 500) < 1 && std::fabs(a.hi() - 700) < 1, "CW, a 200 Hz filter: the window is 600 ± 100 Hz");
      std::vector<vibedsp::cf32> z((size_t)(r * 3));
      for (size_t i = 0; i < z.size(); ++i) z[i] = std::polar(0.25f, (float)(2 * M_PI * 600.0 * (double)i / r)) + std::polar(0.25f, (float)(2 * M_PI * 900.0 * (double)i / r));
      std::vector<float> out, all;
      for (size_t i = 0; i < z.size(); i += 600) { a.process(z.data() + i, 600, out); all.insert(all.end(), out.begin(), out.end()); }
      const double dd = toneDb(all, 600, 48000, 48000) - toneDb(all, 900, 48000, 48000);
      ok(dd > 45, "…a carrier 300 Hz away is stopped: " + std::to_string((int)dd) + " dB down (≥ 45)"); }
    { TapAudio a; a.setForMode(true, 600, 10); TapAudio b; b.setForMode(true, 600, 5000);
      ok(std::fabs(a.lo() - 550) < 1 && std::fabs(a.hi() - 650) < 1 && std::fabs(b.lo() - 150) < 1 && std::fabs(b.hi() - 1050) < 1,
         "CW: never narrower than ±50 Hz, never wider than ±450 Hz"); }
    { // the default CW filter (1200 Hz → ±600, clamped to ±450) is the window the tap used before Option A, bit for bit
      TapAudio a; a.setForMode(true, 600, 600); TapAudio b; b.setForMode(true, 600);
      std::vector<vibedsp::cf32> z((size_t)r * 2);
      psksynth::Rng g(5); for (auto& v : z) v = vibedsp::cf32((float)g.gauss() * 0.1f, (float)g.gauss() * 0.1f);
      std::vector<float> oa, ob, A, B;
      for (size_t i = 0; i < z.size(); i += 600) { a.process(z.data() + i, 600, oa); b.process(z.data() + i, 600, ob); A.insert(A.end(), oa.begin(), oa.end()); B.insert(B.end(), ob.begin(), ob.end()); }
      ok(A == B, "CW, the default 1200 Hz filter: the same window as before (output identical)"); }
}

static void tapWants() {
    std::printf("── which decoders ask for the flat tap\n");
    DecoderHost::Env e; e.dialHz = [] { return 14070000.0; }; e.rfOfAudio = [](double a) { return 14070000.0 + a; };
    vibeavi::Tracker tr(false); e.aircraft = &tr;
    const int base = DecoderHost::audTapRunning().load();
    struct C { const char* ext; const char* msg; bool want; } cases[] = {
        { "wefax", "{\"lpm\":120,\"carrier\":1900,\"deviation\":400,\"image_width\":1809}", true }, { "sstv", "{}", true },
        { "fsk", "{\"center_frequency\":1000,\"shift\":170,\"baud_rate\":45.45}", true }, { "cw", "{}", true },
        { "psk", "{\"centre\":1500}", true }, { "mfsk", "{}", true }, { "hell", "{}", true }, { "msf", "{}", true },
        { "cwskim", "{\"width\":24000}", false }, { "pskskim", "{\"width\":12000}", false } };
    for (const auto& c : cases) {
        DecoderHost h(e, "s");
        h.start(c.ext, c.msg);
        const auto w = h.decoderTap();
        ok(((w.hz == HfIqFront::kTapHalfHz && w.flat) == c.want) && h.audioOnTap() == c.want,
           std::string(c.ext) + (c.want ? ": the flat ±3.2 kHz tap, its audio from TapAudio" : ": no tap (its own IQ slice)"));
        h.stop();
        ok(h.decoderTap().hz == 0 && !h.audioOnTap(), std::string(c.ext) + ": given back when it stopped");
        h.shutdown();
    }
    {
        DecoderHost h(e, "s");
        h.startSpots(DecoderHost::SpotScope::Single);
        ok(h.audioOnTap() && h.decoderTap().flat, "Single spots: the tap");
        h.stopSpots();
        ok(!h.audioOnTap() && h.decoderTap().hz == 0, "…given back");
        h.shutdown();
    }
    ok(DecoderHost::audTapRunning().load() == base, "the process count is back where it was");
    ok(DecoderHost::inputCapsJson().find("\"v\":1") != std::string::npos && DecoderHost::inputCapsJson().find("\"wefax\"") != std::string::npos
       && DecoderHost::inputCapsJson().find("\"tapModes\":[\"usb\"") != std::string::npos, "hwinfo's decoderInput: versioned, lists wefax, the tap's modes");
}

/** PSK31 through a host: `tapText` on the tap (at +hz for USB, −hz for LSB), `audioText` on the listener's audio, `imageText`
 *  on the opposite sideband of the tap. Returns what was decoded. */
static std::string pskRun(const std::string& mode, bool feedTap, bool tapFirst, const std::string& tapText, const std::string& audioText,
                          const std::string& imageText, std::string* input = nullptr) {
    using namespace psksynth;
    const double dial = 14070000.0, tapRate = 13371.4, hz = 1480;
    const bool lsb = mode == "lsb";
    DecoderHost::Env e;
    e.dialHz = [dial] { return dial; };
    e.rfOfAudio = [dial, lsb](double a) { return lsb ? dial - a : dial + a; };
    e.modeOf = [mode] { return mode; };
    DecoderHost h(e, "s1");
    auto p = std::make_shared<Peer>(); h.addPeer(p);
    h.start("psk", "{\"centre\":1500}");
    Rng rng(41);
    Sig t; t.hz = lsb ? -hz : hz; t.snrDb = 10; t.startSec = 1.0; t.text = tapText;
    Sig im; im.hz = lsb ? hz : -hz; im.snrDb = 20; im.startSec = 1.2; im.text = imageText;   // ★ louder than the wanted one
    std::vector<Sig> tv{ t, im }; std::vector<cf> x; std::vector<float> unused;
    const double secs = std::max(duration(t), duration(im)) + 3;
    synth(tv, tapRate, true, secs, rng, x, unused, 0.3);
    Sig a; a.hz = hz; a.snrDb = 15; a.startSec = 1.0; a.text = audioText;
    std::vector<Sig> av{ a }; std::vector<cf> unusedq; std::vector<float> au;
    synth(av, 48000, false, secs, rng, unusedq, au, 0.3);
    const size_t tb = (size_t)(tapRate / 50), ab = 960;
    size_t ti = 0, ai = 0;
    if (feedTap && tapFirst) {   // the first tap block, and the decode thread has seen it
        h.feedChannelIq(x.data(), (int)tb, tapRate, true); ti = tb;
        for (int w = 0; w < 200 && h.inputNow() != "iq"; ++w) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    while (ai < au.size()) {
        if (feedTap && ti < x.size()) { h.feedChannelIq(x.data() + ti, (int)std::min(tb, x.size() - ti), tapRate, true); ti += tb; }
        h.feed(au.data() + ai, (int)std::min(ab, au.size() - ai), 1, NAN); ai += ab;
        while (h.queued() > 48000 || h.queuedChannelIqSec() > 0.5) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    for (int w = 0; w < 300 && (h.queued() || h.queuedChannelIqSec() > 0); ++w) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    if (input) *input = h.inputNow();
    h.shutdown();
    return p->decoded();
}

static void pskThroughHost() {
    const std::string T = "cq cq de g4abc g4abc g4abc pse k\ncq cq de g4abc g4abc pse k\n";
    const std::string A = "qrz de zz9zzz zz9zzz zz9zzz k\nqrz de zz9zzz zz9zzz k\n";
    const std::string I = "test dl1xyz dl1xyz dl1xyz test\ntest dl1xyz dl1xyz test\n";
    for (const char* md : { "usb", "lsb" }) {
        std::printf("── PSK31 through a host, %s dial: the tap's station, not the listener's audio, not the other sideband\n", md);
        std::string in;
        const std::string got = pskRun(md, true, true, T, A, I, &in);
        ok(got.find("g4abc g4abc") != std::string::npos, std::string("the tap's G4ABC decoded (\"") + got.substr(0, 40) + "\")");
        ok(got.find("zz9") == std::string::npos, "the listener's audio (ZZ9ZZZ) is NOT decoded — it is the listener's, not the decoder's");
        ok(got.find("dl1xyz") == std::string::npos, "the other sideband (DL1XYZ, 10 dB louder) is NOT decoded");
        ok(in == "iq", "inputNow() = \"iq\"");
    }
    std::printf("── an FM dial: the tap is not the decoder's audio there — the listener's is decoded\n");
    { std::string in; const std::string got = pskRun("nfm", true, false, T, A, I, &in);
      ok(got.find("zz9zzz zz9zzz") != std::string::npos && got.find("g4abc") == std::string::npos, "NFM: the listener's audio (ZZ9ZZZ), not the tap");
      ok(in == "audio", "inputNow() = \"audio\""); }
    std::printf("── no tap at all (an Icom, a replay): the audio is decoded\n");
    { std::string in; const std::string got = pskRun("usb", false, false, T, A, I, &in);
      ok(got.find("zz9zzz zz9zzz") != std::string::npos, "USB with no tap block: the listener's audio (ZZ9ZZZ)");
      ok(in == "audio", "inputNow() = \"audio\""); }
}

/** CW through a host: G4ABC on the dial (the 600 Hz pitch) and DL1XYZ 300 Hz above it, both on the TAP; the listener's
 *  filter `filterHz` (0 = not told). Returns the last cw_signals list and every cw_spot line. */
static std::string cwRun(double filterHz, std::string* spots) {
    using namespace cwsynth;
    const double dial = 7030000.0, tapRate = 13371.4;
    DecoderHost::Env e;
    e.dialHz = [dial] { return dial; };
    e.rfOfAudio = [dial](double a) { return dial + a - 600.0; };   // this server's CW: a carrier on the dial is a 600 Hz tone
    e.modeOf = [] { return std::string("cw"); };
    if (filterHz > 0) e.filterHz = [filterHz] { return filterHz; };
    DecoderHost h(e, "s1");
    auto p = std::make_shared<Peer>(); h.addPeer(p);
    h.start("cw", "{}");
    Rng rng(19);
    std::string sa, sb;
    for (int i = 0; i < 4; ++i) { sa += "CQ CQ DE G4ABC G4ABC K  "; sb += "CQ TEST DL1XYZ DL1XYZ TEST  "; }
    Keying ka; ka.wpm = 22; Keying kb; kb.wpm = 26;
    Tone a; a.hz = 0; a.snrDb = 10; a.env = keyEnvelope(sa, ka, tapRate, rng);
    Tone b; b.hz = 300; b.snrDb = 10; b.env = keyEnvelope(sb, kb, tapRate, rng); b.startSec = 0.3;
    std::vector<Tone> ts{ a, b }; std::vector<cf> x; std::vector<float> unused;
    synth(ts, tapRate, true, std::max(a.env.size(), b.env.size()) / tapRate + 1.0, rng, x, unused, 0.3);
    const size_t tb = (size_t)(tapRate / 50);
    for (size_t i = 0; i < x.size(); i += tb) {
        h.feedChannelIq(x.data() + i, (int)std::min(tb, x.size() - i), tapRate, true);
        while (h.queuedChannelIqSec() > 0.5) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    for (int w = 0; w < 300 && h.queuedChannelIqSec() > 0; ++w) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    std::string list;
    { std::lock_guard<std::mutex> lk(p->m);
      for (auto& t : p->txt) { if (t.find("\"type\":\"cw_signals\"") != std::string::npos) list = t; if (spots && t.find("\"type\":\"cw_spot\"") != std::string::npos) *spots += t + "\n"; } }
    h.shutdown();
    return list;
}

static void cwWindow() {
    std::printf("── CW on the tap follows the listener's CW filter (Option A): two carriers 300 Hz apart\n");
    { std::string sp; cwRun(200, &sp);
      ok(sp.find("\"G4ABC\"") != std::string::npos, "a 200 Hz filter on G4ABC: G4ABC spotted");
      ok(sp.find("DL1XYZ") == std::string::npos, "…and DL1XYZ, 300 Hz away, is not heard at all"); }
    { std::string sp; cwRun(1200, &sp);
      ok(sp.find("\"G4ABC\"") != std::string::npos && sp.find("\"DL1XYZ\"") != std::string::npos,
         "the default 1200 Hz filter: both decoded, as the tap's ±450 Hz did before"); }
    { std::string sp; cwRun(0, &sp);
      ok(sp.find("\"G4ABC\"") != std::string::npos && sp.find("\"DL1XYZ\"") != std::string::npos, "no filter told (VFO B): ±450 Hz, both"); }
}

// ── the real chart ───────────────────────────────────────────────────────────────────────────────────────────────────
namespace wf {
using M = vibedsp::RxPipeline::Mode;
struct Lane {
    std::string name;
    vibedsp::RxPipeline p;
    std::unique_ptr<DecoderHost> h;
    std::shared_ptr<Peer> peer;
    std::unique_ptr<vibedsp::VoiceNR> nr;   // tap lane only: the hostile audio
    bool squelch = false, tap = false;
    size_t sqN = 0;
    double feedCpu = 0;
};
static void audioCb(void* c, const float* pcm, int frames, int ch, int) {
    auto* L = (Lane*)c;
    std::vector<float> m((size_t)frames);
    for (int i = 0; i < frames; ++i) m[(size_t)i] = ch == 2 ? 0.5f * (pcm[2 * i] + pcm[2 * i + 1]) : pcm[i];
    if (L->nr) { L->nr->setInputGainDb(L->p.audioGainDb()); L->nr->setCarrierDb(L->p.carrierDb()); L->nr->process(m.data(), frames); }
    if (L->squelch) {   // ★ a chattering squelch: shut 0.3 s in every 0.7 s
        for (int i = 0; i < frames; ++i, ++L->sqN) if ((L->sqN % 33600) < 14400) m[(size_t)i] = 0.0f;
    }
    L->h->feed(m.data(), frames, 1, NAN);
}
static void decIqCb(void* c, const vibedsp::cf32* x, int n, double rate) {
    auto* L = (Lane*)c;
    L->h->feedChannelIq(reinterpret_cast<const std::complex<float>*>(x), n, rate, true);
}
static double cpuNow() { timespec t{}; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

static int run(const char* file, const std::string& outDir, double t0, double t1) {
    FILE* f = std::fopen(file, "rb");
    if (!f) { std::printf("   not run — %s is not here\n", file); return 3; }
    const int rate = 48000; const double dialOff = -1900, rf = 4610000.0 + dialOff;
    const char* msg = "{\"lpm\":120,\"carrier\":1900,\"deviation\":400,\"image_width\":1809,\"use_phasing\":true,\"auto_start\":true,\"auto_stop\":true}";
    std::vector<std::unique_ptr<Lane>> lanes;
    for (const char* nm : { "ref", "old", "tap" }) {
        auto L = std::make_unique<Lane>(); L->name = nm;
        DecoderHost::Env e;
        e.dialHz = [rf] { return rf; };
        e.rfOfAudio = [rf](double a) { return rf + a; };
        e.modeOf = [] { return std::string("usb"); };
        // ★★★ b101 the radar canceller's own log lines (engaged / released) — a clean chart should have none
        e.log = [nm](const std::string& l) { if (l.find("radar") != std::string::npos) std::printf("     [%s] %s\n", nm, l.c_str()); };
        L->h.reset(new DecoderHost(e, std::string("lane-") + nm));
        L->peer = std::make_shared<Peer>(); L->h->addPeer(L->peer);
        L->h->start("wefax", msg);
        L->tap = L->name == "tap";
        if (L->tap) { L->nr.reset(new vibedsp::VoiceNR(48000)); L->nr->setStrength(2.0f); L->squelch = true; }
        vibedsp::RxPipeline::Callbacks cb{}; cb.ctx = L.get(); cb.audio = audioCb;
        if (L->tap) cb.decIq = decIqCb;
        L->p.setMeasureThread(false);
        L->p.start(rate, 1024, 10.0, 48000, cb);
        L->p.setAmAutoBandwidth(L->name != "ref");
        L->p.setTune(dialOff, M::SSB_USB, 2700);
        if (L->tap) { const auto w = L->h->decoderTap(); L->p.setDecoderTap(w.hz, w.flat); }
        lanes.push_back(std::move(L));
    }
    std::fseek(f, (long)(t0 * rate * 2), SEEK_SET);
    const size_t blk = rate / 50;
    std::vector<unsigned char> raw(blk * 2);
    std::vector<vibedsp::cf32> z(blk);
    size_t done = 0; const size_t total = (size_t)((t1 - t0) * rate);
    while (done < total) {
        const size_t r = std::fread(raw.data(), 2, blk, f);
        if (r == 0) break;
        for (size_t i = 0; i < r; ++i) z[i] = vibedsp::cf32((raw[2 * i] - 127.5f) / 127.5f, (raw[2 * i + 1] - 127.5f) / 127.5f);
        for (auto& L : lanes) { const double c0 = cpuNow(); L->p.feed(z.data(), (int)r); L->feedCpu += cpuNow() - c0; }
        done += r;
        for (auto& L : lanes) while (L->h->queued() > 48000 || L->h->queuedChannelIqSec() > 0.5) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::fclose(f);
    for (auto& L : lanes) { L->p.stop(); for (int w = 0; w < 500 && (L->h->queued() || L->h->queuedChannelIqSec() > 0); ++w) std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    const double secs = (double)done / rate;
    for (auto& L : lanes) {
        // the LAST chart: lines after the last START (0x02)
        std::map<uint32_t, std::vector<uint8_t>> lines; uint32_t width = 0;
        { std::lock_guard<std::mutex> lk(L->peer->m);
          for (auto& fr : L->peer->bin) {
              if (fr.empty()) continue;
              if (fr[0] == 0x02) lines.clear();
              else if (fr[0] == 0x01 && fr.size() >= 9) {
                  const uint32_t ln = (uint32_t)fr[1] << 24 | (uint32_t)fr[2] << 16 | (uint32_t)fr[3] << 8 | fr[4];
                  const uint32_t w = (uint32_t)fr[5] << 24 | (uint32_t)fr[6] << 16 | (uint32_t)fr[7] << 8 | fr[8];
                  if (w == 0 || fr.size() < 9 + w) continue;
                  width = w; lines[ln].assign(fr.begin() + 9, fr.begin() + 9 + w);
              }
          } }
        const std::string out = outDir + "/" + L->name + ".pgm";
        if (FILE* o = std::fopen(out.c_str(), "wb")) {
            std::fprintf(o, "P5\n%u %zu\n255\n", width, lines.size());
            for (auto& kv : lines) std::fwrite(kv.second.data(), 1, width, o);
            std::fclose(o);
        }
        std::printf("   %-4s %zu lines × %u  pipeline %.1f ms/s  decode thread %.2f ms/s  input %s\n", L->name.c_str(), lines.size(), width,
                    1000.0 * L->feedCpu / secs, (double)L->h->cpuNs() / 1e6 / secs, L->h->inputNow().c_str());
        { const auto ri = L->h->radarInfo();   // ★★★ b101 the radar canceller on this lane's tap (a clean chart: standing by)
          std::printf("   %-4s radar canceller: state %d, checks %d, last |R| %.3f contrast %.3f\n", L->name.c_str(), (int)ri.state, ri.checks, ri.rho, ri.contrast); }
        ok(lines.size() > 1000, L->name + ": a whole chart (" + std::to_string(lines.size()) + " lines)");
        L->h->shutdown();
    }
    return 0;
}
} // namespace wf

int main(int argc, char** argv) {
    if (argc >= 4 && std::strcmp(argv[1], "--wefax") == 0) {
        if (std::getenv("VIBE_RADAR_OFF")) DecoderHost::radarOffForTest().store(true);   // the A/B: the canceller's own effect
        const double t0 = argc > 4 ? std::atof(argv[4]) : 100.0, t1 = argc > 5 ? std::atof(argv[5]) : 800.0;
        const int rc = wf::run(argv[2], argv[3], t0, t1);
        if (rc) return rc;
        std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
        return fails ? 1 : 0;
    }
    tapAudioUnit();
    tapWants();
    pskThroughHost();
    cwWindow();
    std::printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
