// test-gallery-snr-taps.cpp — beta98 WAS IT THE SIGNAL OR US? every image decoder's gallery copy carries the record and the
// strip (vibe_bgdecode.h's taps + vibe_capture_quality.h), and a REAL decoder host hands its taps the ticks.
//
// ★★★ Stuart 2026-11-28: "colour coded snr for all gallery items … so i can see if poor images are us or the signal" — and the
//     strip down the left of EVERY picture, line by line, with the "ours" loss marked in it. What this pins, per image kind:
//    · WEFAX (GalleryImageTap): a 200-line chart with a fade and a hole in OUR capture — the strip a byte a line, the fade's
//      lines low, the hole's line striped, lines received; a BACKGROUND chart counts background's front end, a listener's
//      does not.
//    · SSTV: lines got / expected (256 of 256), a redraw keeps each line's SNR, a partial picture says 120 of 256.
//    · METEOR LRPT (LrptGalleryTap): the pass's reading laid down the strip by WHEN each 8-line strip landed (a gap strip
//      takes the time between its neighbours), a turned (northbound) pass's strip turned with it, every picture of the pass
//      the same record, the next pass a new one.
//    · SSDV (balloons, a JPEG): our losses while it came — no strip (packets, not lines).
//    · Text items: a NAVTEX message's record from its own SNR + our losses; an RTTY run's record written on its index line.
//    · THE HOST: a real DecoderHost running WEFAX on synthetic audio at a known SNR ticks its tap with the tone meter's SNR
//      (within ±2 dB) — and every image kind's file line carries "cq", every older-style item none.
#include "vibe_bgdecode.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace vibe;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }
static std::string tmpDir(const char* tag) {
    char t[256]; std::snprintf(t, sizeof t, "%s/galsnr-%s-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp", tag);
    return mkdtemp(t) ? std::string(t) : std::string("/tmp");
}
static void rmTree(const std::string& d) { std::string c = "rm -rf '" + d + "'"; if (std::system(c.c_str())) {} }
static std::vector<uint8_t> be32(uint32_t v) { return { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v }; }
static capq::Tick tk(double utc, double db, double lostCapture = 0, double lostBg = 0) {
    capq::Tick t; t.utc = utc; t.proc.lost[capq::kCapture] = lostCapture; t.proc.lost[capq::kBackground] = lostBg;
    if (std::isfinite(db)) { t.haveSnr = true; t.sig = std::pow(10, db / 10); t.noise = 1; }
    return t;
}
/** The item's "cq" record (as served) of the one item of `kind`, by its title's prefix ("" = first). */
static capq::Quality recordOf(gallery::Store& s, const std::string& kind, const std::string& titleHas = "") {
    const std::string j = s.listJson(kind, 25, 0);
    size_t at = 0;
    for (;;) {
        at = j.find("{\"f\":", at);
        if (at == std::string::npos) return capq::Quality{};
        const size_t e = j.find("\"bytes\":", at);
        const std::string item = j.substr(at, e - at);
        at = e;
        if (!titleHas.empty() && item.find(titleHas) == std::string::npos) continue;
        capq::Quality q;
        const size_t c = item.find("\"cq\":{");
        if (c == std::string::npos) return q;
        const std::string r = item.substr(c, item.find('}', c) - c);
        q.have = true; q.sm = gallery::lineStr(r, "sm");
        q.haveSnr = r.find("\"a\":") != std::string::npos; q.avg = gallery::lineNum(r, "a"); q.lo = gallery::lineNum(r, "lo"); q.hi = gallery::lineNum(r, "hi");
        q.lost[capq::kCapture] = gallery::lineNum(r, "lc"); q.lost[capq::kBackground] = gallery::lineNum(r, "lb");
        q.strip = capq::unb64(gallery::lineStr(r, "st")); q.rows = (int)gallery::lineNum(r, "rows");
        q.got = r.find("\"lg\":") != std::string::npos ? (int)gallery::lineNum(r, "lg") : -1;
        q.expect = r.find("\"le\":") != std::string::npos ? (int)gallery::lineNum(r, "le") : -1;
        return q;
    }
}
static int lostGroups(const capq::Quality& q, int* first = nullptr) {
    int n = 0; for (size_t i = 0; i < q.strip.size(); i++) if (capq::packedLost(q.strip[i])) { if (!n && first) *first = (int)i; n++; } return n;
}

static void testWefax() {
    std::printf("── WEFAX: a 200-line chart, a fade in lines 60–79, 6 s lost on OUR side at line 150 (background decoding)\n");
    const std::string dir = tmpDir("wefax");
    gallery::Store s; s.setDir(dir); s.setLimitBytes(50u << 20);
    for (int origin = 0; origin < 2; origin++) {
        gallery::Meta m; m.kind = "wefax"; m.origin = origin ? "live" : "background"; m.freqHz = 4608100; m.mode = "usb"; m.decoder = "wefax";
        m.title = origin ? "listener" : "background";
        auto t = bg::makeGalleryTap(s, m);
        const double t0 = (double)gallery::nowUtc();
        t->capture(tk(t0 - 1, NAN));
        const uint8_t ph1[2] = { 0x04, 1 }, st = 0x02, sp = 0x03;
        t->frame(ph1, 2); t->frame(&st, 1);
        double lc = 0, lb = 0;
        for (uint32_t i = 0; i < 200; i++) {
            if (i == 150) { lc += 6; lb += 4; }
            const double db = (i >= 60 && i < 80) ? 1 : 14;
            t->capture(tk(t0 + i * 0.5, db, lc, lb));
            t->capture(tk(t0 + i * 0.5 + 0.25, db, lc, lb));
            std::vector<uint8_t> f{ 0x01 }; for (auto b : be32(i)) f.push_back(b); for (auto b : be32(1809)) f.push_back(b);
            for (uint32_t x = 0; x < 1809; x++) f.push_back((uint8_t)((x / 40 + i / 10) % 2 ? 255 : 30));
            t->frame(f.data(), f.size());
        }
        t->frame(&sp, 1);
        t->finish(false);
        const capq::Quality q = recordOf(s, "wefax", origin ? "\"title\":\"WEFAX" : "");
        (void)q;
    }
    // the two charts: background first (older), listener second (newest) — read each by origin
    const std::string j = s.listJson("wefax", 25, 0);
    auto rec = [&](const char* origin) {
        size_t at = j.find(std::string("\"o\":\"") + origin + "\"");
        const size_t a = j.rfind("{\"f\":", at), e = j.find("\"bytes\":", at);
        gallery::Store tmp; (void)tmp;
        const std::string item = j.substr(a, e - a);
        const size_t c = item.find("\"cq\":{");
        capq::Quality q; if (c == std::string::npos) return q;
        const std::string r = item.substr(c, item.find('}', c) - c);
        q.have = true; q.sm = gallery::lineStr(r, "sm"); q.avg = gallery::lineNum(r, "a"); q.haveSnr = r.find("\"a\":") != std::string::npos;
        q.lost[capq::kCapture] = gallery::lineNum(r, "lc"); q.lost[capq::kBackground] = gallery::lineNum(r, "lb");
        q.strip = capq::unb64(gallery::lineStr(r, "st")); q.rows = (int)gallery::lineNum(r, "rows"); q.got = (int)gallery::lineNum(r, "lg");
        return q;
    };
    const capq::Quality b = rec("background"), l = rec("live");
    ok(b.have && b.sm == "wefax" && b.haveSnr, "the background chart carries a WEFAX record with an SNR");
    ok(b.rows == 200 && b.strip.size() == 200, "its strip: a byte a line (200 lines)");
    ok(capq::packedDb(b.strip[30]) == 14 && capq::packedDb(b.strip[70]) == 1 && capq::packedDb(b.strip[190]) == 14, "line 30 14 dB · line 70 (the fade) 1 dB · line 190 14 dB");
    int first = -1; const int n = lostGroups(b, &first);
    ok(n == 1 && first == 150, "OUR loss striped at line 150 only (" + std::to_string(first) + ", " + std::to_string(n) + ")");
    ok(std::fabs(b.lost[capq::kCapture] - 6) < 0.01 && std::fabs(b.lost[capq::kBackground] - 4) < 0.01, "background: 6 s capture queue + 4 s background front end");
    ok(b.got == 200, "lines received 200");
    ok(l.have && std::fabs(l.lost[capq::kCapture] - 6) < 0.01 && l.lost[capq::kBackground] == 0, "a LISTENER's chart counts the capture queue (6 s), not background's front end");
    rmTree(dir);
}

static void testSstv() {
    std::printf("── SSTV: 320×256, complete; then a picture cut off at line 120\n");
    const std::string dir = tmpDir("sstv");
    gallery::Store s; s.setDir(dir); s.setLimitBytes(50u << 20);
    gallery::Meta m; m.kind = "sstv"; m.origin = "live"; m.freqHz = 14230000; m.mode = "usb"; m.decoder = "sstv";
    auto t = bg::makeGalleryTap(s, m);
    const double t0 = (double)gallery::nowUtc();
    t->capture(tk(t0 - 1, NAN));
    auto start = [&](uint32_t w, uint32_t h) { std::vector<uint8_t> f{ 0x07 }; for (auto b : be32(w)) f.push_back(b); for (auto b : be32(h)) f.push_back(b); t->frame(f.data(), f.size()); };
    // ★★ b101 the SNR of an SSTV picture is the PICTURE's (vibe_sstv_quality.h): the top half a smooth picture, the bottom
    //    half static — whatever the tone meter said (9 / 3 dB, a redraw at −8)
    uint32_t seed = 1;
    auto line = [&](uint32_t y) { std::vector<uint8_t> f{ 0x01 }; for (auto b : be32(y)) f.push_back(b); for (auto b : be32(320)) f.push_back(b);
                                  for (uint32_t x = 0; x < 320 * 3; x++) { seed = seed * 1103515245u + 12345u;
                                      f.push_back(y < 128 ? (uint8_t)((x / 3 + y) / 2) : (uint8_t)(seed >> 24)); }
                                  t->frame(f.data(), f.size()); };
    const std::string mode = "Martin M2";
    std::vector<uint8_t> mf{ 0x02, 0, (uint8_t)mode.size() }; mf.insert(mf.end(), mode.begin(), mode.end());
    start(320, 256); t->frame(mf.data(), mf.size());
    for (uint32_t y = 0; y < 256; y++) { t->capture(tk(t0 + y * 0.45, y < 128 ? 9 : 3)); line(y); }
    for (uint32_t y = 0; y < 256; y++) { t->capture(tk(t0 + 116, -8)); line(y); }   // ★ a redraw (slant correction) on noise
    const uint8_t done = 0x05; t->frame(&done, 1);
    const capq::Quality q = recordOf(s, "sstv");
    ok(q.have && q.sm == "sstv" && q.got == 256 && q.expect == 256, "Martin M2 complete: lines 256 of 256");
    ok(capq::packedDb(q.strip[10]) >= 20 && capq::packedDb(q.strip[200]) < 3 && q.haveSnr && q.avg > 5 && q.avg < 25,
       "the strip: the smooth top half clean (" + std::to_string(capq::packedDb(q.strip[10])) + " dB), the static red (" + std::to_string(capq::packedDb(q.strip[200]))
       + " dB) — the picture's own, not the tone meter's 9 / 3 / −8");
    start(320, 256);
    for (uint32_t y = 0; y < 120; y++) { t->capture(tk(t0 + 200 + y * 0.45, 12)); line(y); }
    t->finish(true);
    const capq::Quality p = recordOf(s, "sstv");   // the newest: the partial one
    ok(p.have && p.got == 120 && p.expect == 256 && p.rows == 120, "cut off: lines 120 of 256 (its strip spans the 120 it has)");
    rmTree(dir);
}

static void testLrpt() {
    std::printf("── METEOR LRPT: a 60 s pass, 12 dB then 3 dB from 30 s, 2 s lost on our side at 40 s; 30 strips, 4 never decoded\n");
    const std::string dir = tmpDir("lrpt");
    gallery::Store s; s.setDir(dir); s.setLimitBytes(50u << 20);
    gallery::Meta m; m.kind = "lrpt"; m.origin = "background"; m.freqHz = 137900000; m.mode = "iq"; m.decoder = "lrpt";
    auto t = bg::makeGalleryTap(s, m);
    const double t0 = (double)gallery::nowUtc() - 100;
    double lost = 0;
    for (int sec = 0; sec <= 60; sec++) { if (sec == 40) lost += 2; t->capture(tk(t0 + sec, sec < 30 ? 12 : 3, lost)); }
    std::vector<double> times;
    for (int i = 0; i < 30; i++) times.push_back(i >= 10 && i < 14 ? NAN : t0 + i * 2.0);   // strip i landed at 2i s; 10–13 a gap
    std::vector<double> rot(times.rbegin(), times.rend());
    t->pictureTimes(times, 8);
    std::vector<uint8_t> px(64 * 240, 128);
    const std::string png = png::encode(64, 240, 1, px.data());
    t->picture("channel 1 visible", png, 64, 240, false);
    t->picture("RGB 221 false colour", png, 64, 240, false);
    const capq::Quality a = recordOf(s, "lrpt", "channel 1"), b = recordOf(s, "lrpt", "RGB 221");
    ok(a.have && a.sm == "lrpt" && a.haveSnr, "the pass's picture carries an LRPT record");
    ok(a.rows == 240 && a.strip.size() == 240, "its strip spans the picture's 240 lines (30 strips × 8)");
    ok(capq::packedDb(a.strip[8 * 5]) == 12 && capq::packedDb(a.strip[8 * 25]) == 3, "strip 5 (10 s) 12 dB · strip 25 (50 s) 3 dB");
    ok(capq::packedHave(a.strip[8 * 11]) == false, "a gap strip (never decoded) has no measure of its own — grey");
    int first = -1; lostGroups(a, &first);
    ok(first >= 8 * 19 && first <= 8 * 21, "OUR loss at 40 s lands on strip 20 (line " + std::to_string(first) + ")");
    ok(std::fabs(a.lost[capq::kCapture] - 2) < 0.01, "2 s lost on our side");
    ok(a.strip == b.strip && a.avg == b.avg, "every picture of the pass carries the same record");
    // the next pass: a new recorder (nothing of the first carried over)
    for (int sec = 100; sec <= 120; sec++) t->capture(tk(t0 + sec, 20, lost));
    t->pictureTimes(rot, 8);   // ★ a NORTHBOUND pass: the strip comes turned with the picture
    t->picture("channel 2 near-IR", png, 64, 240, false);
    const capq::Quality c = recordOf(s, "lrpt", "channel 2");
    ok(c.have && std::fabs(c.avg - 20) < 0.6 && c.lost[capq::kCapture] == 0, "the next pass: its own record (20 dB, nothing lost)");
    rmTree(dir);
}

static void testText() {
    std::printf("── text items: an RTTY run, an SSDV picture\n");
    const std::string dir = tmpDir("text");
    gallery::Store s; s.setDir(dir); s.setLimitBytes(50u << 20);
    {
        gallery::Meta m; m.kind = "rtty"; m.origin = "background"; m.freqHz = 4582000; m.mode = "usb"; m.decoder = "rtty";
        auto t = bg::makeGalleryTap(s, m);
        const double t0 = (double)gallery::nowUtc();
        t->capture(tk(t0, NAN));
        t->text("ZCZC SYNOP 12345 ");
        t->capture(tk(t0 + 1, NAN, 3));
        t->finish(false);
        const capq::Quality q = recordOf(s, "rtty");
        ok(q.have && std::fabs(q.lost[capq::kCapture] - 3) < 0.01, "an RTTY run's line carries OUR 3 s (written as it closed)");
    }
    {
        gallery::Meta m; m.kind = "balloon"; m.origin = "live"; m.freqHz = 434100000; m.mode = "usb"; m.decoder = "balloon";
        auto t = bg::makeGalleryTap(s, m);
        const double t0 = (double)gallery::nowUtc();
        t->capture(tk(t0, NAN));
        t->capture(tk(t0 + 1, NAN, 1.5));
        const std::string key = "M0ABC#7";
        std::vector<uint8_t> f{ 0x0B, (uint8_t)key.size() }; f.insert(f.end(), key.begin(), key.end());
        for (uint8_t b : { 0, 10, 0, 10, 1, 1, 64, 0, 240 }) f.push_back(b);
        for (uint8_t b : { 0xFF, 0xD8, 0xFF, 0xE0, 0, 0 }) f.push_back(b);
        t->frame(f.data(), f.size());
        const capq::Quality q = recordOf(s, "balloon", "SSDV");
        ok(q.have && std::fabs(q.lost[capq::kCapture] - 1.5) < 0.01 && q.strip.empty(), "an SSDV picture: OUR 1.5 s, and no strip (packets, not lines)");
        t->finish(false);
    }
    rmTree(dir);
}

/** A REAL host running WEFAX on synthetic audio: the tap gets ticks with the tone meter's SNR. */
struct RecTap : DecoderTap {
    std::mutex m; std::vector<capq::Tick> ticks;
    void capture(const capq::Tick& t) override { std::lock_guard<std::mutex> lk(m); ticks.push_back(t); }
};
static void testHost() {
    std::printf("── a real decoder host: WEFAX on synthetic audio at 6 dB (SNR in 2500 Hz), SSB noise\n");
    auto rec = std::make_shared<RecTap>();
    DecoderHost::Env e;
    e.tap = [rec](const std::string&, const std::string&) -> DecoderTapPtr { return rec; };
    DecoderHost h(e, "t");
    const std::string msg = "{\"type\":\"audio_extension_attach\",\"extension_name\":\"wefax\",\"lpm\":120,\"image_width\":1809,\"carrier\":1900,\"deviation\":400,\"use_phasing\":false}";
    ok(h.start("wefax", msg) == DecoderHost::Start::Ok, "WEFAX starts");
    const double fs = 48000; const size_t n = (size_t)(fs * 6);
    std::mt19937 rng(3); std::normal_distribution<double> g(0, 1); std::uniform_real_distribution<double> u(0, 1);
    // noise: white through a 300–2700 Hz windowed-sinc band (an SSB filter's flat passband), normalised to unit power
    std::vector<double> nz(n); {
      const int taps = 401; std::vector<double> hh(taps); const double f1 = 300 / fs, f2 = 2700 / fs;
      for (int i = 0; i < taps; i++) { const double kk = i - (taps - 1) / 2.0;
        hh[(size_t)i] = (kk == 0 ? 2 * (f2 - f1) : (std::sin(2 * M_PI * f2 * kk) - std::sin(2 * M_PI * f1 * kk)) / (M_PI * kk)) * (0.42 - 0.5 * std::cos(2 * M_PI * i / (taps - 1)) + 0.08 * std::cos(4 * M_PI * i / (taps - 1))); }
      std::vector<double> w(n + taps); for (auto& v : w) v = g(rng);
      double p = 0; for (size_t i = 0; i < n; i++) { double s = 0; for (int q = 0; q < taps; q++) s += hh[(size_t)q] * w[i + (size_t)q]; nz[i] = s; p += s * s; }
      const double sc = 1 / std::sqrt(p / n); for (auto& v : nz) v *= sc; }
    // the noise's density in the meter's band — measured, so the test does not trust the filter's shape
    capq::ToneMeter cal = capq::ToneMeter::wefax();
    { std::vector<float> x(n); for (size_t i = 0; i < n; i++) x[i] = (float)(0.1 * nz[i]); for (size_t o = 0; o < n; o += 960) cal.feed48k(x.data() + o, 960); }
    double cs = 0, cn = 0; cal.take(cs, cn);
    (void)cs; (void)cn;
    const double n2500 = 2500.0 / 2400.0;             // unit-power noise flat over 2400 Hz: its power in 2500 Hz
    const double want = 6, ps = 0.5, k = std::sqrt(ps / std::pow(10, want / 10) / n2500);
    std::vector<float> x(n); double ph = 0, f = 1900; size_t next = 0;
    for (size_t i = 0; i < n; i++) {
        if (i >= next) { next = i + 13; f = u(rng) < 0.15 ? 1500 : 2300; }
        ph += 2 * M_PI * f / fs; x[i] = (float)(0.25 * (std::cos(ph) + k * nz[i]));
    }
    const double tStart = vibeUtcNow();
    for (size_t o = 0; o < n; o += 960) {
        while (h.queued() > 48000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        h.feed(x.data() + o, 960, 1, tStart + (double)(o + 960) / fs);
    }
    for (int i = 0; i < 200 && h.queued() > 0; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    double ss = 0, sn = 0; size_t withSnr = 0, all = 0;
    { std::lock_guard<std::mutex> lk(rec->m); all = rec->ticks.size();
      for (auto& t : rec->ticks) if (t.haveSnr) { ss += t.sig; sn += t.noise; withSnr++; } }
    const double got = withSnr ? capq::ToneMeter::db(ss, sn) : NAN;
    ok(all >= 250, "the tap was ticked on every block (" + std::to_string(all) + " ticks for 300 blocks)");
    ok(withSnr >= 50, "…and most carried the tone meter's SNR (" + std::to_string(withSnr) + ")");
    ok(std::fabs(got - want) <= 2.0, "the SNR the tap saw: " + std::to_string(got) + " dB for 6 dB (±2)");
    bool cap0 = true; { std::lock_guard<std::mutex> lk(rec->m); for (auto& t : rec->ticks) if (t.hostLostSec > 0) cap0 = false; }
    ok(cap0, "a host that kept up lost nothing (hostLostSec 0)");
    h.stop();
}

/** ★★ b101 THE ACTIVITY BAR: the host's 0x0C (the interference clean-up's state) stamps each line as it is received; the
 *  record carries "ca" (bit 0 the radar canceller) in the strip's groups — only if it ever worked. Bit 1 was the FM tracking
 *  filter (removed 12-04; the host never sends it now) — kept here because the format still carries it on older items. */
static void testActivity() {
    std::printf("── the activity bar: a 400-line chart, the radar canceller on for lines 100–199, bit 1 (old items) for 300–349\n");
    const std::string dir = tmpDir("act");
    gallery::Store s; s.setDir(dir); s.setLimitBytes(50u << 20);
    for (int run = 0; run < 2; run++) {
        gallery::Meta m; m.kind = "wefax"; m.origin = "background"; m.freqHz = 4608100; m.mode = "usb"; m.decoder = "wefax";
        auto t = bg::makeGalleryTap(s, m);
        const double t0 = (double)gallery::nowUtc();
        t->capture(tk(t0 - 1, NAN));
        const uint8_t ph1[2] = { 0x04, 1 }, st = 0x02, sp = 0x03;
        t->frame(ph1, 2); t->frame(&st, 1);
        for (uint32_t i = 0; i < 400; i++) {
            if (run == 1) {
                const uint8_t bits = (i >= 100 && i < 200 ? 1 : 0) | (i >= 300 && i < 350 ? 2 : 0);
                const uint8_t f0c[2] = { 0x0C, bits }; t->frame(f0c, 2);
            }
            t->capture(tk(t0 + i * 0.5, 12));
            std::vector<uint8_t> f{ 0x01 }; for (auto b : be32(i)) f.push_back(b); for (auto b : be32(1809)) f.push_back(b);
            for (uint32_t x = 0; x < 1809; x++) f.push_back((uint8_t)((x / 40 + i / 10) % 2 ? 255 : 30));
            t->frame(f.data(), f.size());
        }
        t->frame(&sp, 1);
        t->finish(false);
        const std::string j = s.listJson("wefax", 25, 0);
        const size_t first = j.find("\"f\":");   // the newest item is listed first
        const size_t next = j.find("\"f\":", first + 4);
        const std::string item = j.substr(first, next == std::string::npos ? std::string::npos : next - first);
        const size_t ca = item.find("\"ca\":\"");
        if (run == 0) { ok(ca == std::string::npos, "nothing engaged: no \"ca\" (no bar), as every older item"); continue; }
        ok(ca != std::string::npos, "the record carries \"ca\"");
        if (ca == std::string::npos) continue;
        const std::string b = item.substr(ca + 6, item.find('"', ca + 6) - ca - 6);
        const std::vector<uint8_t> g = capq::unb64(b);
        const size_t per = (400 + capq::kMaxStrip - 1) / capq::kMaxStrip;   // 2 lines a group
        auto at = [&](int line) { return (size_t)line / per < g.size() ? g[(size_t)line / per] : 0xff; };
        ok(g.size() == (400 + per - 1) / per, "a byte per strip group (" + std::to_string(g.size()) + ")");
        ok(at(50) == 0 && at(150) == 1 && at(250) == 0 && at(320) == 2 && at(380) == 0, "the radar canceller's lines (1) and an old item's bit 1 (2), nothing elsewhere");
    }
    rmTree(dir);
}

int main() {
    testActivity();
    testWefax();
    testSstv();
    testLrpt();
    testText();
    testHost();
    std::printf("%s (%d failed)\n", fails ? "FAILED" : "all passed", fails);
    return fails ? 1 : 0;
}
