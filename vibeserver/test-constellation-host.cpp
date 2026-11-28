// test-constellation-host.cpp — V12 beta98 THE CONSTELLATION VIEW as the server runs it (vibe_constellation.h,
// docs/v12/CONSTELLATION.md): the DecoderHost's per-socket subscription ({"type":"constellation"} → DecoderHost::
// constellation) on a real "lrpt" and "fctlm" decoder, and THE PASS RECORD through the real gallery tap into a real Store.
//   §1 only the socket that asked gets the frames; the other still gets lrpt_status; unsubscribe = silence; a closed
//      socket drops out by itself (and with it the cost)
//   §2 FUNcube on the host: the same subscription, two clusters
//   §3 the gallery: a pass with pictures (each names its record, "hl"); a pass with none (a readable report naming it);
//      the records are data — never in the ALL list, listed when asked for by kind
#include "vibe_decoder_host.h"
#include "vibe_bgdecode.h"
#include "vibe_lrpt_tx.h"
#include "vibe_fctlm_tx.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace vibe;
static int g_pass = 0, g_fail = 0;
#define CHECK(c, ...) do { if (c) ++g_pass; else { ++g_fail; std::printf("   FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

struct Peer : DecoderPeer {
    std::mutex m;
    std::atomic<bool> isOpen{true};
    int constFrames = 0, status = 0, clusters = 0, lastN = 0;
    bool open() const override { return isOpen.load(); }
    void binary(const uint8_t* d, size_t n) override {
        std::lock_guard<std::mutex> lk(m);
        if (n >= 8 && d[0] == constel::kOp) { constFrames++; clusters = d[2]; lastN = d[4] << 8 | d[5]; }
    }
    void text(const std::string& s) override {
        std::lock_guard<std::mutex> lk(m);
        if (s.find("_status\"") != std::string::npos) status++;
    }
    int frames() { std::lock_guard<std::mutex> lk(m); return constFrames; }
};

static std::vector<std::complex<float>> lrptIq(double rate, int periods, double esn0, uint32_t seed) {
    vibelrpt::tx::TxConfig t; t.sampleRate = rate; t.esn0Db = esn0; t.oqpsk = true; t.diff = true; t.carrierHz = -900; t.seed = seed;
    const auto iq = vibelrpt::tx::modulate(t, vibelrpt::tx::codeBits(t, vibelrpt::tx::buildVcdus(t, periods)));
    std::vector<std::complex<float>> c(iq.size() / 2);
    for (size_t i = 0; i < c.size(); i++) c[i] = { iq[2 * i], iq[2 * i + 1] };
    return c;
}
static std::vector<std::complex<float>> noiseIq(double rate, double sec, uint32_t seed) {
    std::mt19937 g(seed); std::normal_distribution<float> n(0, 0.3f);
    std::vector<std::complex<float>> x(size_t(rate * sec));
    for (auto& v : x) v = { n(g), n(g) };
    return x;
}
static void feed(DecoderHost& h, const std::vector<std::complex<float>>& x, double rate, size_t from = 0, size_t to = SIZE_MAX) {
    const size_t blk = size_t(rate / 20);
    to = std::min(to, x.size());
    for (size_t at = from; at < to; at += blk) {
        while (h.queuedIq() > 0.5) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        h.feedIq(x.data() + at, int(std::min(blk, to - at)), rate, 137.9e6);
    }
    for (int i = 0; i < 5000 && h.queuedIq() > 0; i++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
}
static const std::string kAttach = "{\"type\":\"audio_extension_attach\",\"extension_name\":\"lrpt\",\"modulation\":\"oqpsk\",\"diff\":\"on\"}";

static void s1() {
    std::printf("§1 the subscription, per socket\n");
    auto a = std::make_shared<Peer>(), b = std::make_shared<Peer>();
    DecoderHost::Env env;
    env.dialHz = [] { return 137.9e6; };
    env.satDopplerHz = [] { return 0.0; };
    env.satInRange = [] { return -1; };
    DecoderHost h(env, "c1");
    h.addPeer(a); h.addPeer(b);
    CHECK(h.start("lrpt", kAttach) == DecoderHost::Start::Ok, "start");
    const double rate = 150000;
    const auto x = lrptIq(rate, 30, 10, 3);
    const size_t q = x.size() / 4;
    feed(h, x, rate, 0, q);
    CHECK(a->frames() == 0 && b->frames() == 0 && h.constellationPoints() == 0, "nobody asked: no frames (%d, %d)", a->frames(), b->frames());
    h.constellation(a, true, 256);
    CHECK(h.constellationPoints() == 256 && h.constellationSubscribers() == 1, "A asked for 256 points");
    feed(h, x, rate, q, 2 * q);
    const int fa = a->frames();
    CHECK(fa >= 10, "A gets the frames (%d)", fa);
    CHECK(b->frames() == 0, "B, who did not ask, gets none (%d)", b->frames());
    { std::lock_guard<std::mutex> lk(b->m); CHECK(b->status > 0, "…but still its lrpt_status (%d)", b->status); }
    { std::lock_guard<std::mutex> lk(a->m); CHECK(a->clusters == 4 && a->lastN == 256, "four clusters, 256 points (%d, %d)", a->clusters, a->lastN); }
    h.constellation(b, true, 512);
    CHECK(h.constellationPoints() == 512, "the larger ask wins (%d)", h.constellationPoints());
    h.constellation(a, false, 0);
    h.constellation(b, false, 0);
    CHECK(h.constellationPoints() == 0 && h.constellationSubscribers() == 0, "both gone: nobody asks");
    const int fa2 = a->frames(), fb2 = b->frames();
    feed(h, x, rate, 2 * q, 3 * q);
    CHECK(a->frames() == fa2 && b->frames() == fb2, "unsubscribed: silence (%d → %d, %d → %d)", fa2, a->frames(), fb2, b->frames());
    // a socket that closes drops out by itself
    h.constellation(b, true, 256);
    feed(h, x, rate, 3 * q, 3 * q + q / 3);
    CHECK(b->frames() > fb2, "B subscribed again: frames (%d)", b->frames());
    b->isOpen = false;
    feed(h, x, rate, 3 * q + q / 3, x.size());
    CHECK(h.constellationSubscribers() == 0 && h.constellationPoints() == 0, "a closed socket dropped out (%zu left, %d points)",
          h.constellationSubscribers(), h.constellationPoints());
    h.stop();
}

static void s2() {
    std::printf("§2 FUNcube on the host\n");
    auto a = std::make_shared<Peer>();
    DecoderHost::Env env;
    env.dialHz = [] { return 145.935e6; };
    DecoderHost h(env, "c2");
    h.addPeer(a);
    CHECK(h.start("fctlm", "{\"type\":\"audio_extension_attach\",\"extension_name\":\"fctlm\"}") == DecoderHost::Start::Ok, "start fctlm");
    h.constellation(a, true, 128);
    std::vector<std::vector<uint8_t>> fr;
    for (int i = 0; i < 2; ++i) fr.push_back(vibefc::tx::sampleFrame(i, 7 + uint32_t(i)));
    vibefc::tx::Cfg c; c.ebn0Db = 20;
    const std::vector<float> audio = vibefc::tx::modulate(fr, c);
    for (size_t i = 0; i < audio.size(); i += 960) {
        while (h.queued() > 24000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        h.feed(audio.data() + i, int(std::min<size_t>(960, audio.size() - i)));
    }
    for (int i = 0; i < 5000 && h.queued() > 0; i++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::lock_guard<std::mutex> lk(a->m);
    CHECK(a->constFrames >= 20 && a->clusters == 2 && a->lastN == 128, "BPSK frames: %d, %d clusters, %d points", a->constFrames, a->clusters, a->lastN);
}

static int count(const std::string& s, const std::string& k) { int n = 0; for (size_t p = s.find(k); p != std::string::npos; p = s.find(k, p + 1)) n++; return n; }

static void s3() {
    std::printf("§3 the pass record in the gallery\n");
    char tmpl[] = "/tmp/vibe-constel-gal-XXXXXX";
    const char* dir = mkdtemp(tmpl);
    CHECK(dir != nullptr, "temp dir");
    if (!dir) return;
    gallery::Store store; store.setDir(dir); store.setLimitBytes(64ull << 20);
    gallery::Meta meta; meta.kind = "lrpt"; meta.origin = "background"; meta.profile = "Satellite pass"; meta.freqHz = 137.9e6; meta.decoder = "lrpt";
    std::atomic<int> inRange{1};
    DecoderHost::Env env;
    env.dialHz = [] { return 137.9e6; };
    env.satDopplerHz = [] { return 0.0; };
    env.satInRange = [&inRange] { return inRange.load(); };
    env.tap = [&](const std::string& ext, const std::string& msg) -> DecoderTapPtr { gallery::Meta m = meta; m.kind = bg::galleryKindFor(ext, msg); return bg::makeGalleryTap(store, m); };
    const double rate = 150000;
    {   // a pass with pictures: nobody watching, the record kept all the same
        DecoderHost h(env, "c3");
        CHECK(h.start("lrpt", kAttach) == DecoderHost::Start::Ok, "start");
        feed(h, noiseIq(rate, 5, 1), rate);
        feed(h, lrptIq(rate, 14, 12, 4), rate);
        feed(h, noiseIq(rate, 4, 2), rate);
        inRange = 0;
        feed(h, noiseIq(rate, 8, 3), rate);
        h.stop();
    }
    std::string all = store.listJson("", 50), recs = store.listJson("sathealth", 50), lrpt = store.listJson("lrpt", 50);
    std::printf("   after the pass: %d listed in ALL, %d records, %d METEOR items\n", count(all, "\"f\":"), count(recs, "\"f\":"), count(lrpt, "\"f\":"));
    CHECK(count(recs, "\"k\":\"sathealth\"") == 1, "one pass record (kind sathealth)");
    CHECK(count(all, "\"k\":\"sathealth\"") == 0 && count(all, "\"k\":\"lrptgeo\"") == 0, "the record is data: not in the ALL list");
    CHECK(count(lrpt, "\"k\":\"lrpt\"") >= 2 && count(lrpt, "\"hl\":\"") == count(lrpt, "\"k\":\"lrpt\""), "every picture of the pass names its record (%d of %d)",
          count(lrpt, "\"hl\":\""), count(lrpt, "\"k\":\"lrpt\""));
    // the record itself
    { const size_t p = recs.find("\"f\":\""); const std::string f = p == std::string::npos ? "" : recs.substr(p + 5, recs.find('"', p + 5) - p - 5);
      std::string body; FILE* fp = std::fopen((std::string(dir) + "/" + f).c_str(), "rb");
      if (fp) { char buf[4096]; size_t n; while ((n = std::fread(buf, 1, sizeof buf, fp)) > 0) body.append(buf, n); std::fclose(fp); }
      CHECK(body.find("\"snaps\":[{\"why\":\"peak\"") != std::string::npos && body.size() < 8000, "the record: a peak snapshot, %zu bytes", body.size()); }
    {   // a pass with NO picture
        inRange = 1;
        DecoderHost h(env, "c4");
        CHECK(h.start("lrpt", kAttach) == DecoderHost::Start::Ok, "start 2");
        feed(h, noiseIq(rate, 66, 5), rate);
        inRange = 0;
        feed(h, noiseIq(rate, 3, 6), rate);
        h.stop();
    }
    recs = store.listJson("sathealth", 50); lrpt = store.listJson("lrpt", 50); all = store.listJson("", 50);
    CHECK(count(recs, "\"k\":\"sathealth\"") == 2, "a second record (%d)", count(recs, "\"k\":\"sathealth\""));
    const size_t rp = lrpt.find("no picture");
    CHECK(rp != std::string::npos && lrpt.find(".txt", rp > 400 ? rp - 400 : 0) != std::string::npos, "the failed pass: a readable report in the METEOR list");
    CHECK(lrpt.find("nothing heard") != std::string::npos, "…titled with why (nothing heard)");
    CHECK(count(all, "\"k\":\"sathealth\"") == 0, "still nothing of the records in ALL");
    std::printf("   METEOR list: %s\n", lrpt.substr(0, 420).c_str());
    std::string cmd = std::string("rm -rf '") + dir + "'";
    if (std::system(cmd.c_str()) != 0) std::printf("   (temp dir left: %s)\n", dir);
}

int main() {
    s1(); s2(); s3();
    std::printf("\ntest-constellation-host: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
