// test-constellation.cpp — V12 beta98 THE CONSTELLATION + DECODER-HEALTH VIEW (vibe_constellation.h, docs/v12/CONSTELLATION.md)
// on our own synthetic satellites: METEOR LRPT (OQPSK + differential, 72k), FUNcube BPSK 1200 and ORBCOMM SDPSK 4800.
//   §1 the ring: nothing at all while nobody looks; decimation; oldest-first snapshots; bounded; the writer never waits
//   §2 LRPT good / poor / noise: four tight clusters vs a smear; the lights; Viterbi BER; RS per block; 4 frames a second
//   §3 subscribe → stream → unsubscribe → silence (the ring disarmed, not one more point copied)
//   §4 the pass record: a pass with pictures (filed before them) and one with none; bounded; base64 round trip
//   §5 FUNcube BPSK: two clusters, RS per word, BER
//   §6 ORBCOMM SDPSK: two clusters from the differential steps, the carrier named
//   §7 the cost: the same LRPT clip with the view off and on (wall clock, best of 3)
#include "vibe_constellation.h"
#include "vibe_lrpt_run.h"
#include "vibe_lrpt_tx.h"
#include "vibe_fctlm.h"
#include "vibe_fctlm_tx.h"
#include "vibe_orbcomm_run.h"
#include "vibe_orbcomm_tx.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <random>
#include <string>
#include <thread>
#include <vector>

static int g_pass = 0, g_fail = 0;
#define CHECK(c, ...) do { if (c) ++g_pass; else { ++g_fail; std::printf("   FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

using namespace vibe::constel;

struct Frame { int clusters = 0, scale = 0, n = 0; std::vector<int8_t> pts; std::string json; };
static bool parseFrame(const uint8_t* d, size_t len, Frame& f) {
    if (len < 8 || d[0] != kOp || d[1] != kVersion) return false;
    f.clusters = d[2]; f.scale = d[3]; f.n = d[4] << 8 | d[5];
    const size_t jl = size_t(d[6] << 8 | d[7]);
    if (len != 8 + size_t(f.n) * 2 + jl) return false;
    f.pts.assign(reinterpret_cast<const int8_t*>(d + 8), reinterpret_cast<const int8_t*>(d + 8) + f.n * 2);
    f.json.assign(reinterpret_cast<const char*>(d + 8 + f.n * 2), jl);
    return true;
}
static double jnum(const std::string& j, const char* k, double dflt = NAN) {
    const std::string key = std::string("\"") + k + "\":";
    const size_t p = j.find(key);
    if (p == std::string::npos) return dflt;
    return std::strtod(j.c_str() + p + key.size(), nullptr);
}
static std::string jlk(const std::string& j) {
    const size_t p = j.find("\"lk\":[");
    if (p == std::string::npos) return "";
    return j.substr(p + 6, j.find(']', p) - p - 6);
}
static std::vector<uint8_t> unb64(const std::string& s) {
    auto v = [](char c) -> int { if (c >= 'A' && c <= 'Z') return c - 'A'; if (c >= 'a' && c <= 'z') return c - 'a' + 26; if (c >= '0' && c <= '9') return c - '0' + 52; return c == '+' ? 62 : c == '/' ? 63 : -1; };
    std::vector<uint8_t> o; uint32_t acc = 0; int bits = 0;
    for (char c : s) { const int x = v(c); if (x < 0) continue; acc = acc << 6 | uint32_t(x); bits += 6; if (bits >= 8) { bits -= 8; o.push_back(uint8_t(acc >> bits)); } }
    return o;
}
static std::string jstr(const std::string& j, const char* k, size_t from = 0) {
    const std::string key = std::string("\"") + k + "\":\"";
    const size_t p = j.find(key, from);
    if (p == std::string::npos) return "";
    return j.substr(p + key.size(), j.find('"', p + key.size()) - p - key.size());
}

// ── synthetic LRPT ──
static std::vector<std::complex<float>> lrptIq(double rate, int periods, double esn0, uint32_t seed) {
    vibelrpt::tx::TxConfig t; t.sampleRate = rate; t.esn0Db = esn0; t.oqpsk = true; t.diff = true; t.carrierHz = -900; t.seed = seed;
    const auto iq = vibelrpt::tx::modulate(t, vibelrpt::tx::codeBits(t, vibelrpt::tx::buildVcdus(t, periods)));
    std::vector<std::complex<float>> c(iq.size() / 2);
    for (size_t i = 0; i < c.size(); i++) c[i] = { iq[2 * i], iq[2 * i + 1] };
    return c;
}
static std::vector<std::complex<float>> noiseIq(double rate, double sec, uint32_t seed, float sd = 0.3f) {
    std::mt19937 g(seed); std::normal_distribution<float> n(0, sd);
    std::vector<std::complex<float>> x(size_t(rate * sec));
    for (auto& v : x) v = { n(g), n(g) };
    return x;
}
struct LrptRun {
    std::atomic<int> pts{256};
    std::vector<Frame> frames;
    std::vector<std::string> records, recordSums; std::vector<bool> recordPics;
    int inRange = -1;
    size_t pictures = 0;
    std::unique_ptr<vibelrpt::Run> run;
    explicit LrptRun(bool record = false) {
        vibelrpt::Run::Opts o;
        o.mod = vibelrpt::ReceiverConfig::Oqpsk; o.diff = vibelrpt::ReceiverConfig::DiffOn;
        o.constellationPoints = [this] { return pts.load(); };
        o.constellation = [this](const uint8_t* d, size_t n) { Frame f; if (parseFrame(d, n, f)) frames.push_back(std::move(f)); else frames.push_back(Frame{}); };
        if (record) {
            o.passHealth = [this](const std::string& j, const std::string& s, bool pics) { records.push_back(j); recordSums.push_back(s); recordPics.push_back(pics); };
            o.satInRange = [this] { return inRange; };
            o.pictures = [this](const std::vector<vibelrpt::Picture>& ps, bool) { pictures += ps.size(); };
        }
        o.nowUnix = [] { return 1795600000.0; };
        run.reset(new vibelrpt::Run(std::move(o)));
    }
    void feed(const std::vector<std::complex<float>>& x, double rate) {
        const size_t blk = size_t(rate / 20);
        for (size_t at = 0; at < x.size(); at += blk) run->feedIq(x.data() + at, int(std::min(blk, x.size() - at)), rate, 137.9e6);
    }
};

static void s1() {
    std::printf("§1 the ring\n");
    Tap t; t.configure(72000, 256, 45.f);
    CHECK(t.decim() == 70, "decimation for 256 points a quarter second at 72k: %u", t.decim());
    for (int i = 0; i < 100000; i++) t.pushRaw(10, 10);
    CHECK(t.total() == 0, "disarmed: not one point copied (%llu)", (unsigned long long)t.total());
    t.arm(true);
    for (int i = 0; i < 70 * 600; i++) t.pushRaw(int8_t(i / 70 % 100), int8_t(-(i / 70 % 100)));
    CHECK(t.total() == 600, "armed: one point in 70 (%llu of 42000)", (unsigned long long)t.total());
    int8_t buf[2 * kMaxPoints];
    const int n = t.snapshot(buf, kMaxPoints);
    CHECK(n == kMaxPoints, "the ring is bounded at %d (%d)", kMaxPoints, n);
    bool order = true; for (int k = 1; k < n; k++) if (((buf[2 * (k - 1)] + 1) % 100) != buf[2 * k]) order = false;
    CHECK(order && buf[2 * (n - 1)] == (599 % 100), "oldest first, newest last (last %d)", buf[2 * (n - 1)]);
    // ★ the writer never waits: a reader snapshots in a tight loop while the writer pushes; every push either lands or
    //   is counted as dropped — and the writer's pace barely changes
    Tap w; w.configure(1e6, 512); w.arm(true);
    const int N = 20000000;
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < N; i++) w.push(0.5f, -0.5f);
    const double alone = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    Tap w2; w2.configure(1e6, 512); w2.arm(true);
    std::atomic<bool> stop{false}; std::atomic<uint64_t> reads{0};
    std::thread rd([&] { int8_t b[2 * kMaxPoints]; while (!stop.load()) { w2.snapshot(b, kMaxPoints); reads++; } });
    t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < N; i++) w2.push(0.5f, -0.5f);
    const double contended = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    stop = true; rd.join();
    const uint64_t expect = uint64_t(N) / w2.decim();
    CHECK(w2.total() + w2.dropped() == expect, "every point landed or was dropped: %llu + %llu = %llu",
          (unsigned long long)w2.total(), (unsigned long long)w2.dropped(), (unsigned long long)expect);
    CHECK(reads.load() > 100, "the reader ran (%llu snapshots)", (unsigned long long)reads.load());
    std::printf("   %d pushes (decim %u): alone %.1f ms, with a reader snapshotting %llu times %.1f ms, %llu dropped\n", N, w2.decim(),
                alone * 1e3, (unsigned long long)reads.load(), contended * 1e3, (unsigned long long)w2.dropped());
    CHECK(contended < alone * 4 + 0.05, "a reader does not stall the writer (%.1f vs %.1f ms)", contended * 1e3, alone * 1e3);
    Tap off; off.configure(72000, 256);
    t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < N; i++) off.push(float(i & 7), 0.f);
    const double offSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("   disarmed: %.2f ns a push\n", offSec / N * 1e9);
    CHECK(offSec / N < 5e-9, "disarmed costs nothing measurable (%.2f ns a push)", offSec / N * 1e9);
    // the frame
    const std::vector<uint8_t> f = frame(buf, 100, 4, 45, "{\"x\":1}");
    Frame p; CHECK(parseFrame(f.data(), f.size(), p) && p.n == 100 && p.clusters == 4 && p.scale == 45 && p.json == "{\"x\":1}", "frame round trip");
}

static ClusterStats lastStats(const std::vector<Frame>& fs, int clusters) {
    for (size_t k = fs.size(); k-- > 0;) if (fs[k].n >= 64) return clusterStats(fs[k].pts.data(), fs[k].n, clusters);
    return ClusterStats{};
}
/** The frame sent while the signal read strongest ("snr" in its health) — the synthetic clips end in a half second of noise. */
static const Frame* bestFrame(const std::vector<Frame>& fs) {
    const Frame* b = nullptr; double bs = -1e9;
    for (auto& f : fs) { const double s = jnum(f.json, "snr"); if (f.n >= 64 && std::isfinite(s) && s > bs) { bs = s; b = &f; } }
    return b;
}

static void s2() {
    std::printf("§2 LRPT: good, poor, noise\n");
    const double rate = 150000;
    {
        LrptRun r;
        const auto x = lrptIq(rate, 16, 12, 3);
        r.feed(x, rate);
        const double sec = double(x.size()) / rate;
        const Frame* bf = bestFrame(r.frames);
        const ClusterStats s = bf ? clusterStats(bf->pts.data(), bf->n, 4) : ClusterStats{};
        std::printf("   good (Es/N0 12 dB, %.1f s): %zu frames, the strongest: %d points, EVM %.1f dB, balance %.2f, centroid (%.0f, %.0f)\n",
                    sec, r.frames.size(), s.n, s.evmDb, s.balance, s.cI, s.cQ);
        CHECK(std::abs(int(r.frames.size()) - int(sec * 4)) <= 3, "4 frames a second of signal (%zu in %.1f s)", r.frames.size(), sec);
        bool allOk = true; for (auto& f : r.frames) if (f.json.empty() || f.clusters != 4 || f.scale != 45) allOk = false;
        CHECK(allOk, "every frame well formed, 4 clusters, scale 45");
        CHECK(s.n == 256, "256 points a frame (%d)", s.n);
        CHECK(s.evmDb > 8.5, "four tight clusters: EVM %.1f dB", s.evmDb);
        CHECK(s.balance > 0.7, "all four clusters full (balance %.2f)", s.balance);
        int greenAll = 0; double ber = NAN; std::string lastJ;
        for (auto& f : r.frames) { if (jlk(f.json) == "2,2,2,2") greenAll++; if (std::isfinite(jnum(f.json, "ber"))) ber = jnum(f.json, "ber"); lastJ = f.json; }
        std::printf("   last health: %s\n", lastJ.c_str());
        CHECK(greenAll >= 8, "every stage green while frames decode (%d frames all green)", greenAll);
        CHECK(std::isfinite(ber) && ber < 0.03, "the Viterbi's channel BER at Es/N0 12: %.4f", ber);
        { const size_t p = lastJ.find("\"rsb\":[["); int ok0 = -1, bad0 = -1;
          if (p != std::string::npos) std::sscanf(lastJ.c_str() + p + 8, "%d,%d", &ok0, &bad0);
          CHECK(ok0 >= 20 && bad0 >= 0 && bad0 <= 3, "Reed-Solomon per block: block 1 %d good, %d failed (the first CADU or two, before lock)", ok0, bad0); }
        CHECK(jnum(lastJ, "fr") >= 20, "frames counted (%.0f)", jnum(lastJ, "fr"));
        CHECK(bf && jnum(bf->json, "snr") > 8, "SNR now %.1f dB at the strongest", bf ? jnum(bf->json, "snr") : NAN);
        CHECK(lastJ.find("\"hist\":[") != std::string::npos || r.frames[r.frames.size() - 2].json.find("\"hist\":[") != std::string::npos
              || r.frames[r.frames.size() - 3].json.find("\"hist\":[") != std::string::npos || r.frames[r.frames.size() - 4].json.find("\"hist\":[") != std::string::npos,
              "the sparkline once a second");
        CHECK(lastJ.find("\"mod\":\"OQPSK\"") != std::string::npos && lastJ.find("\"lkn\":\"DEMOD,VITERBI,SYNC,RS\"") != std::string::npos, "mod + light names");
    }
    {
        LrptRun r;
        const auto x = lrptIq(rate, 6, -3, 4);
        r.feed(x, rate);
        const ClusterStats s = lastStats(r.frames, 4);
        std::string lastJ = r.frames.empty() ? "" : r.frames.back().json;
        std::printf("   poor (Es/N0 −3 dB): EVM %.1f dB, balance %.2f; %s\n", s.evmDb, s.balance, lastJ.c_str());
        CHECK(s.n > 0 && s.evmDb < 4.5, "a smear, not four clusters: EVM %.1f dB", s.evmDb);
        CHECK(jnum(lastJ, "fr", 0) == 0, "no frame decodes");
        const std::string lk = jlk(lastJ);
        CHECK(lk.size() >= 7 && lk[2] == '0' && lk[6] == '0', "the Viterbi and RS lights are off (%s)", lk.c_str());
    }
    {
        LrptRun r;
        r.feed(noiseIq(rate, 6, 9), rate);
        const ClusterStats s = lastStats(r.frames, 4);
        const std::string lk = r.frames.empty() ? "" : jlk(r.frames.back().json);
        std::printf("   noise: EVM %.1f dB, lights %s\n", s.evmDb, lk.c_str());
        CHECK(s.evmDb < 4.0, "noise is no constellation (EVM %.1f dB)", s.evmDb);
        CHECK(lk == "0,0,0,0", "noise: every light off (%s)", lk.c_str());
    }
}

static void s3() {
    std::printf("§3 subscribe → stream → unsubscribe → silence\n");
    const double rate = 150000;
    LrptRun r;
    r.pts = 0;
    const auto x = lrptIq(rate, 24, 10, 5);
    const size_t half = x.size() / 3;
    const size_t blk = size_t(rate / 20);
    size_t at = 0;
    for (; at < half; at += blk) r.run->feedIq(x.data() + at, int(std::min(blk, x.size() - at)), rate, 137.9e6);
    CHECK(r.frames.empty() && r.run->constellationTap().total() == 0 && !r.run->constellationTap().armed(), "nobody asked: no frame, not one point copied");
    r.pts = 512;
    for (; at < 2 * half; at += blk) r.run->feedIq(x.data() + at, int(std::min(blk, x.size() - at)), rate, 137.9e6);
    const size_t got = r.frames.size();
    CHECK(got >= 10, "subscribed: frames flow (%zu)", got);
    CHECK(got > 2 && r.frames[got - 1].n == 512, "512 points asked, 512 sent (%d)", got ? r.frames[got - 1].n : -1);
    r.pts = 0;
    for (int k = 0; k < 2; k++) r.run->feedIq(x.data() + at + size_t(k) * blk, int(blk), rate, 137.9e6);   // the ask is read per block
    at += 2 * blk;
    const uint64_t copied = r.run->constellationTap().total();
    const size_t frames = r.frames.size();
    for (; at < x.size(); at += blk) r.run->feedIq(x.data() + at, int(std::min(blk, x.size() - at)), rate, 137.9e6);
    CHECK(r.frames.size() == frames, "unsubscribed: silence (%zu → %zu)", frames, r.frames.size());
    CHECK(!r.run->constellationTap().armed() && r.run->constellationTap().total() == copied, "the ring disarmed: no point copied after (%llu → %llu)",
          (unsigned long long)copied, (unsigned long long)r.run->constellationTap().total());
}

static void s4() {
    std::printf("§4 the pass record\n");
    const double rate = 150000;
    {
        LrptRun r(true);
        r.pts = 0;   // ★ nobody watching: the record is kept all the same (an unattended pass)
        r.inRange = 1;
        r.feed(noiseIq(rate, 6, 11), rate);
        r.feed(lrptIq(rate, 16, 12, 6), rate);
        r.feed(noiseIq(rate, 26, 12), rate);
        r.inRange = 0;   // the satellite has set
        r.feed(noiseIq(rate, 8, 13), rate);
        CHECK(r.records.size() == 1 && r.recordPics.size() == 1 && r.recordPics[0], "a pass with pictures: one record, pictures follow (%zu)", r.records.size());
        CHECK(r.pictures >= 2, "…and its pictures (%zu)", r.pictures);
        if (!r.records.empty()) {
            const std::string& j = r.records[0];
            std::printf("   record: %zu bytes, %.0f s, %s\n", j.size(), jnum(j, "secs"), j.substr(0, 160).c_str());
            CHECK(j.size() < 8000, "a few KB (%zu bytes)", j.size());
            CHECK(jnum(j, "secs") >= 40 && jnum(j, "clusters") == 4, "the seconds and the clusters");
            const std::vector<uint8_t> snr = unb64(jstr(j, "snr")), fl = unb64(jstr(j, "fl"));
            CHECK(snr.size() == size_t(jnum(j, "secs")) && fl.size() == snr.size(), "the timeline decodes (%zu, %zu)", snr.size(), fl.size());
            int locked = 0; double best = -99; for (size_t k = 0; k < snr.size(); k++) { if (fl[k] & 8) locked++; if (int8_t(snr[k]) != -128) best = std::max(best, int8_t(snr[k]) / 2.0); }
            CHECK(locked >= 5 && best > 8, "the pass's seconds with frames (%d) and its best SNR (%.1f dB)", locked, best);
            const size_t sp = j.find("\"why\":\"peak\"");
            CHECK(sp != std::string::npos, "the peak snapshot");
            const std::vector<uint8_t> pts = unb64(jstr(j, "pts", sp));
            const ClusterStats s = clusterStats(reinterpret_cast<const int8_t*>(pts.data()), int(pts.size() / 2), 4);
            CHECK(pts.size() == 2 * 512 && s.evmDb > 8.5, "the peak snapshot: 512 points, four clusters (EVM %.1f dB)", s.evmDb);
            CHECK(j.find("\"verdict\":\"decoded") != std::string::npos, "the verdict");
        }
    }
    {
        LrptRun r(true);
        r.pts = 0; r.inRange = 1;
        r.feed(noiseIq(rate, 70, 21), rate);
        r.inRange = 0;
        r.feed(noiseIq(rate, 3, 22), rate);
        CHECK(r.records.size() == 1 && !r.recordPics[0], "a pass with NO picture: the record stands alone (%zu)", r.records.size());
        if (!r.records.empty()) {
            CHECK(r.records[0].find("\"verdict\":\"nothing heard") != std::string::npos, "it says why: %s", jstr(r.records[0], "verdict").c_str());
            CHECK(r.recordSums[0].find("lrpt pass summary") != std::string::npos, "with the summary line");
            const size_t sp = r.records[0].find("\"why\":\"peak\"");
            const std::vector<uint8_t> pts = unb64(jstr(r.records[0], "pts", sp));
            const ClusterStats s = clusterStats(reinterpret_cast<const int8_t*>(pts.data()), int(pts.size() / 2), 4);
            CHECK(pts.size() > 100 && s.evmDb < 4.5, "its snapshot is a smear (EVM %.1f dB)", s.evmDb);
        }
    }
    {
        LrptRun r(true);
        r.pts = 0;   // a hand-tuned dial, a few seconds of nothing: no record
        r.feed(noiseIq(rate, 10, 23), rate);
        r.run->finish(true);
        CHECK(r.records.empty(), "a few seconds of a hand-started decoder: no record (%zu)", r.records.size());
    }
    {   // bounded
        PassRecord pr; pr.reset(1);
        Tap t; t.configure(1000, 512); t.arm(true);
        double clock = 0;
        for (int s = 0; s < 7200; s++) {
            pr.second(5.0, 15, 9);
            for (int k = 0; k < 4; k++) {
                clock += 0.25;
                const uint64_t before = t.total();
                if (pr.wantSnap(clock)) { for (int i = 0; i < 600; i++) t.push(1, 1); pr.takeSnap(t, clock, 5.0, before); }
            }
        }
        const std::string j = pr.json("lrpt", "OQPSK", 4, 45, 4, "decoded");
        CHECK(pr.seconds() == PassRecord::kMaxSecs && int(pr.snapCount()) <= PassRecord::kMaxSnaps, "two hours: %d seconds kept, %zu snapshots held",
              pr.seconds(), pr.snapCount());
        CHECK(j.size() < 12000, "and the record stays a few KB (%zu bytes)", j.size());
    }
}

static void s5() {
    std::printf("§5 FUNcube BPSK 1200\n");
    for (int pass = 0; pass < 2; pass++) {
        namespace fx = vibefc::tx;
        std::vector<std::vector<uint8_t>> fr;
        for (int i = 0; i < 4; ++i) fr.push_back(fx::sampleFrame(i % 24, 1000 + uint32_t(i)));
        fx::Cfg c; c.ebn0Db = pass == 0 ? 20 : 99;
        std::vector<float> audio = fx::modulate(fr, c);
        if (pass == 1) { std::mt19937 g(4); std::normal_distribution<float> n(0, 0.2f); for (auto& v : audio) v = n(g); }   // noise only
        std::vector<Frame> frames;
        vibefc::Run::Out o{};
        o.constellationPoints = [] { return 256; };
        o.constellation = [&](const uint8_t* d, size_t n) { Frame f; if (parseFrame(d, n, f)) frames.push_back(std::move(f)); };
        vibefc::Run run(vibebpsk::Rx::Cfg{}, false, std::move(o));
        for (size_t i = 0; i < audio.size(); i += 960) run.feedAudio(audio.data() + i, int(std::min<size_t>(960, audio.size() - i)));
        const double sec = audio.size() / 48000.0;
        const ClusterStats s = lastStats(frames, 2);
        std::string lastJ = frames.empty() ? "" : frames.back().json;
        std::printf("   %s (%.1f s): %zu frames, EVM %.1f dB, balance %.2f; %s\n", pass ? "noise" : "Eb/N0 20 dB", sec, frames.size(), s.evmDb, s.balance, lastJ.c_str());
        CHECK(std::abs(int(frames.size()) - int(sec * 4)) <= 3, "4 frames a second (%zu in %.1f s)", frames.size(), sec);
        CHECK(!frames.empty() && frames.back().clusters == 2, "two clusters for BPSK");
        if (pass == 0) {
            CHECK(s.evmDb > 8.5 && s.balance > 0.6, "two tight clusters (EVM %.1f dB, balance %.2f)", s.evmDb, s.balance);
            CHECK(run.framer().good() >= 3, "the frames decoded (%llu)", (unsigned long long)run.framer().good());
            bool green = false; for (auto& f : frames) if (jlk(f.json) == "2,2,2,2") green = true;
            CHECK(green, "every light green while frames decode");
            CHECK(lastJ.find("\"rsb\":[[") != std::string::npos && jnum(lastJ, "fr") >= 3, "RS per word, frames counted");
            double ber = NAN; for (auto& f : frames) if (std::isfinite(jnum(f.json, "ber"))) ber = jnum(f.json, "ber");
            CHECK(std::isfinite(ber) && ber < 0.03, "the Viterbi's channel BER %.4f", ber);
        } else {
            CHECK(s.evmDb < 4.5, "noise: a smear (EVM %.1f dB)", s.evmDb);
            CHECK(jlk(lastJ).rfind("0,", 0) == 0, "noise: the demod light off (%s)", jlk(lastJ).c_str());
        }
    }
}

static void s6() {
    std::printf("§6 ORBCOMM SDPSK 4800\n");
    using namespace vibeorb;
    const double fs = 250000, centre = 137.27e6;
    std::vector<uint8_t> bytes;
    const int ch = 100;
    for (int f = 0; f < 20; f++) {
        std::vector<std::vector<uint8_t>> body;
        body.push_back(tx::packet(kDownlink, { 0x30, uint8_t(ch), 0x00, 0x05, 0x64, 0x00, 0x14, 0x1D, 0x01 }));
        body.push_back(tx::packet(kUplink, { 0x10, 0x54, 0x35, 0xF2, 0x23 }));
        auto fr = tx::minorFrame(0x2B, ch, f, body);
        bytes.insert(bytes.end(), fr.begin(), fr.end());
    }
    tx::Signal s; s.fs = fs; s.offsetHz = downlinkHz(ch) - centre + 1200; s.esn0Db = 16; s.seed = 5;
    const auto x = tx::modulate(bytes, s);
    double simNow = 1795609729.0;
    std::vector<Frame> frames;
    Run::Opts o;
    o.widthHz = 120000;
    o.now = [&] { return simNow; };
    o.constellationPoints = [] { return 256; };
    o.constellation = [&](const uint8_t* d, size_t n) { Frame f; if (parseFrame(d, n, f)) frames.push_back(std::move(f)); };
    Run run(o);
    const int B = 5000;
    for (size_t i = 0; i < x.size(); i += B) {
        const int n = int(std::min<size_t>(B, x.size() - i));
        simNow += double(n) / fs;
        run.feedIq(&x[i], n, fs, centre);
    }
    const ClusterStats st = lastStats(frames, 2);
    const std::string lastJ = frames.empty() ? "" : frames.back().json;
    std::printf("   %zu frames, EVM %.1f dB, balance %.2f; %s\n", frames.size(), st.evmDb, st.balance, lastJ.c_str());
    CHECK(frames.size() >= 40, "frames flow (%zu)", frames.size());
    CHECK(st.evmDb > 8 && st.balance > 0.5, "two clusters from the symbol steps (EVM %.1f dB, balance %.2f)", st.evmDb, st.balance);
    CHECK(lastJ.find("\"cn\":\"137.") != std::string::npos && lastJ.find("\"lkn\":\"DEMOD,,SYNC,CHECK\"") != std::string::npos, "the carrier named; no Viterbi light");
    const std::string lk = jlk(lastJ);
    CHECK(lk == "2,-1,2,2", "demod, sync and the packet check green (%s)", lk.c_str());
}

static void s7() {
    std::printf("§7 the cost (LRPT, 150 kS/s, wall clock, best of 3)\n");
    const double rate = 150000;
    const auto x = lrptIq(rate, 10, 8, 7);
    const double sec = double(x.size()) / rate;
    auto time = [&](int pts) {
        double best = 1e9;
        for (int k = 0; k < 3; k++) {
            LrptRun r; r.pts = pts;
            const auto t0 = std::chrono::steady_clock::now();
            r.feed(x, rate);
            best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        }
        return best;
    };
    const double off = time(0), on = time(512);
    std::printf("   %.1f s of IQ: view off %.1f ms (%.2f %% of a core), view on (512 points) %.1f ms (%.2f %%) — +%.2f %%\n",
                sec, off * 1e3, off / sec * 100, on * 1e3, on / sec * 100, (on - off) / off * 100);
    CHECK(on < off * 1.05 + 0.01, "the view costs under 5 %% of the decoder (%.1f vs %.1f ms)", on * 1e3, off * 1e3);
    const size_t bytes = 8 + 512 * 2 + 420;
    std::printf("   bandwidth: 256 points ≈ %.1f kB/s, 512 points ≈ %.1f kB/s (4 frames a second, to the sockets that asked)\n",
                (8 + 256 * 2 + 420) * 4 / 1000.0, bytes * 4 / 1000.0);
}

/** `--write-clip FILE RATE CENTRE SIGHZ ESN0 SECONDS`: a METEOR LRPT (72k OQPSK + differential) capture as an RTL's u8 IQ
 *  — for the web end-to-end (scripts/test-web-constellation.mjs: fake-rtl-tcp --hf FILE --hf-centre CENTRE). */
static int writeClip(const char* path, double rate, double centre, double sigHz, double esn0, double seconds) {
    const double periods = std::max(2.0, seconds / 0.465);   // ★ the transmitter's "periods": ≈ 0.465 s of air each (measured)
    vibelrpt::tx::TxConfig t; t.sampleRate = rate; t.esn0Db = esn0; t.oqpsk = true; t.diff = true; t.carrierHz = sigHz - centre; t.seed = 11;
    const auto iq = vibelrpt::tx::modulate(t, vibelrpt::tx::codeBits(t, vibelrpt::tx::buildVcdus(t, int(periods))), 0.2, 0.2);
    FILE* f = std::fopen(path, "wb");
    if (!f) return 2;
    // the transmitter's noise is set by Es/N0 against a unit signal; the RTL's u8 wants ±1 → ±127: scale so peaks fit
    float pk = 1e-6f; for (size_t i = 0; i < iq.size(); i += 97) pk = std::max(pk, std::fabs(iq[i]));
    const float g = 0.5f / pk;
    std::vector<uint8_t> out; out.reserve(1 << 20);
    for (size_t i = 0; i < iq.size(); i++) {
        out.push_back(uint8_t(std::max(0.0f, std::min(255.0f, std::round(127.5f + 127.0f * iq[i] * g)))));
        if (out.size() >= (1 << 20)) { std::fwrite(out.data(), 1, out.size(), f); out.clear(); }
    }
    std::fwrite(out.data(), 1, out.size(), f);
    std::fclose(f);
    std::printf("wrote %s: %.1f s of LRPT at %.0f S/s, %.3f MHz (centre %.3f), Es/N0 %.1f dB\n", path, iq.size() / 2 / rate, rate, sigHz / 1e6, centre / 1e6, esn0);
    return 0;
}
/** `--write-fixtures DIR`: real frames and pass records for the clients' tests (test/fixtures/constellation). */
static int writeFixtures(const std::string& dir) {
    auto put = [&](const std::string& name, const void* d, size_t n) {
        FILE* f = std::fopen((dir + "/" + name).c_str(), "wb"); if (!f) return false;
        std::fwrite(d, 1, n, f); std::fclose(f); return true;
    };
    const double rate = 150000;
    auto bin = [&](const char* name, double esn0, uint32_t seed) {
        std::vector<std::vector<uint8_t>> raw;
        vibelrpt::Run::Opts o; o.mod = vibelrpt::ReceiverConfig::Oqpsk; o.diff = vibelrpt::ReceiverConfig::DiffOn;
        o.constellationPoints = [] { return 256; };
        o.constellation = [&](const uint8_t* d, size_t n) { raw.emplace_back(d, d + n); };
        vibelrpt::Run run(std::move(o));
        const auto x = lrptIq(rate, 16, esn0, seed);
        for (size_t at = 0; at < x.size(); at += 7500) run.feedIq(x.data() + at, int(std::min<size_t>(7500, x.size() - at)), rate, 137.9e6);
        // the frame with the strongest reading AND its sparkline (the one-a-second frame)
        size_t best = 0; double bs = -1e9;
        for (size_t k = 0; k < raw.size(); k++) { Frame f; if (!parseFrame(raw[k].data(), raw[k].size(), f)) continue;
            const double s = jnum(f.json, "snr"); if (f.json.find("\"hist\"") != std::string::npos && std::isfinite(s) && s > bs) { bs = s; best = k; } }
        return !raw.empty() && put(name, raw[best].data(), raw[best].size());
    };
    bool ok = bin("lrpt-good.bin", 12, 3) && bin("lrpt-poor.bin", -3, 4);
    {   // a pass record with pictures, and one with none
        LrptRun r(true); r.pts = 0; r.inRange = 1;
        r.feed(noiseIq(rate, 6, 11), rate); r.feed(lrptIq(rate, 16, 12, 6), rate); r.feed(noiseIq(rate, 26, 12), rate);
        r.inRange = 0; r.feed(noiseIq(rate, 8, 13), rate);
        ok = ok && !r.records.empty() && put("pass-record.json", r.records[0].data(), r.records[0].size());
        LrptRun q(true); q.pts = 0; q.inRange = 1;
        q.feed(noiseIq(rate, 70, 21), rate); q.inRange = 0; q.feed(noiseIq(rate, 3, 22), rate);
        ok = ok && !q.records.empty() && put("pass-record-nopicture.json", q.records[0].data(), q.records[0].size());
    }
    std::printf("%s fixtures in %s\n", ok ? "wrote" : "FAILED to write", dir.c_str());
    return ok ? 0 : 1;
}

int main(int argc, char** argv) {
    if (argc >= 8 && std::string(argv[1]) == "--write-clip")
        return writeClip(argv[2], std::atof(argv[3]), std::atof(argv[4]), std::atof(argv[5]), std::atof(argv[6]), std::atof(argv[7]));
    if (argc >= 3 && std::string(argv[1]) == "--write-fixtures") return writeFixtures(argv[2]);
    s1(); s2(); s3(); s4(); s5(); s6(); s7();
    std::printf("\ntest-constellation: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
