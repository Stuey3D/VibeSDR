// test-gallery-live.cpp — ★★ b101 LIVE NOW (vibe_gallery_live.h): the gallery's items while they are being received.
//
// What this pins (Stuart 2026-12-04):
//   · WEFAX through the REAL gallery tap (makeLiveGalleryTap): listed while drawing ("drawing, line N"), a viewer from the
//     start and a LATE JOINER at line 150 — the joiner's first round is the snapshot (every row so far, in strips), then
//     both get the same deltas; when the stop tone saves the chart the live item becomes THAT gallery item ("done" + its
//     name), and it leaves LIVE NOW.
//   · SSTV: the same, the mode named, a picture under 16 lines is not kept → "ended".
//   · NAVTEX: ZCZC … NNNN in chunks (ZCZC split across two), the joiner's text from 0, the message saved → "done" with the
//     name the gallery gave it; text before ZCZC is never shown.
//   · ONE ENCODING FOR EVERY VIEWER: three viewers at the same version cost one PNG per strip.
//   · A SLOW VIEWER NEVER HOLDS THE DECODER: a viewer thread hammering catchUp while 3000 lines go in — every line's put
//     stays quick; a viewer that skipped rounds is sent each changed strip ONCE (coalesced), never a backlog.
//   · THE LIMIT (Gate): n of max, refusal past it, release, 0 = no limit (kHardMax), two processes on one directory count
//     each other's viewers; the owner is never refused.
//   · NO CAPABILITY, NO STREAM: with LIVE NOW off the factory hands back the gallery's own tap — nothing is registered.
//   · Bounded: a chart's live copy is compressed (sealed strips), far under the raw size.
#include "vibe_bgdecode.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

using namespace vibe;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }
static std::string tmpDir(const char* tag) {
    char t[256]; std::snprintf(t, sizeof t, "%s/gallive-%s-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp", tag);
    return mkdtemp(t) ? std::string(t) : std::string("/tmp");
}
static void rmTree(const std::string& d) { std::string c = "rm -rf '" + d + "'"; if (std::system(c.c_str())) {} }
static void be32(std::vector<uint8_t>& f, uint32_t v) { f.push_back((uint8_t)(v >> 24)); f.push_back((uint8_t)(v >> 16)); f.push_back((uint8_t)(v >> 8)); f.push_back((uint8_t)v); }
static std::vector<uint8_t> wefaxLine(uint32_t i, uint32_t w = 1809) {
    std::vector<uint8_t> f{ 0x01 }; be32(f, i); be32(f, w);
    for (uint32_t x = 0; x < w; x++) f.push_back((uint8_t)((x / 40 + i / 10) % 2 ? 255 : 30));
    return f;
}
static uint32_t pngW(const std::string& p) { return p.size() > 24 ? (uint32_t)(uint8_t)p[16] << 24 | (uint32_t)(uint8_t)p[17] << 16 | (uint32_t)(uint8_t)p[18] << 8 | (uint8_t)p[19] : 0; }
static uint32_t pngH(const std::string& p) { return p.size() > 24 ? (uint32_t)(uint8_t)p[20] << 24 | (uint32_t)(uint8_t)p[21] << 16 | (uint32_t)(uint8_t)p[22] << 8 | (uint8_t)p[23] : 0; }
/** The rows a set of strip messages covers (each row counted once). */
static std::vector<int> covered(const std::vector<galive::Item::Msg>& ms, uint32_t upto) {
    std::vector<int> c(upto, 0);
    for (const auto& m : ms) if (m.binary && m.png) for (uint32_t r = m.row0; r < m.row0 + pngH(*m.png) && r < upto; r++) c[r] = 1;
    return c;
}
static bool has(const std::vector<galive::Item::Msg>& ms, const std::string& s) { for (const auto& m : ms) if (!m.binary && m.data.find(s) != std::string::npos) return true; return false; }
static std::string newestName(gallery::Store& s, const std::string& kind) {
    const std::string j = s.listJson(kind, 1, 0);
    return gallery::lineStr(j.substr(j.find("{\"f\":") == std::string::npos ? 0 : j.find("{\"f\":")), "f");
}

static void testWefax() {
    std::printf("── WEFAX: a background chart, a viewer from the start and a late joiner at line 150; the stop tone saves it\n");
    galive::registry().reset();
    const std::string dir = tmpDir("wefax");
    gallery::Store s; s.setDir(dir); s.setLimitBytes(50u << 20);
    gallery::Meta m; m.kind = "wefax"; m.origin = "background"; m.freqHz = 4610000; m.mode = "usb"; m.decoder = "wefax";
    m.station = "Northwood GYA 4610.0 kHz";
    auto t = bg::makeLiveGalleryTap(s, m);
    auto lt = std::dynamic_pointer_cast<galive::LiveTap>(t);
    ok(lt != nullptr && std::dynamic_pointer_cast<bg::GalleryImageTap>(lt->inner()) != nullptr, "the live tap wraps the gallery's own picture tap");
    const uint8_t ph1[2] = { 0x04, 1 }, st = 0x02, sp = 0x03;
    // ★ a strong signal (14 dB): the gallery's static net keeps even this synthetic checkerboard (kept for review)
    auto snr = [&](double db) { capq::Tick k; k.utc = (double)gallery::nowUtc(); k.haveSnr = true; k.sig = std::pow(10, db / 10); k.noise = 1; t->capture(k); };
    snr(14);
    t->frame(ph1, 2); t->frame(&st, 1);
    ok(galive::registry().shownCount(galive::nowMs()) == 0, "nothing listed before a line arrives");
    galive::Item::Cursor early, late;
    std::vector<galive::Item::Msg> earlyAll;
    for (uint32_t i = 0; i < 150; i++) {
        snr(14); auto f = wefaxLine(i); t->frame(f.data(), f.size());
        if (i == 10) { auto it = lt->current(); auto ms = it->catchUp(early, 1 << 30); earlyAll.insert(earlyAll.end(), ms.begin(), ms.end()); }
    }
    auto it = lt->current();
    ok(it && it->listed() && galive::registry().shownCount(galive::nowMs()) == 1, "listed in LIVE NOW while drawing");
    ok(it && it->progressWords() == "drawing, line 150", "progress: \"" + (it ? it->progressWords() : std::string()) + "\"");
    ok(it && it->title() == "WEFAX \xc2\xb7 Northwood GYA 4610.0 kHz", "titled by its station");
    ok(it && it->w == 905, "a 1809-px line is halved for the live view (905 px)");
    {   // ★ the list row, as live.json serves it
        const std::string rows = galive::registry().rowsJson("/r/abc", galive::nowMs());
        ok(rows.find("\"kind\":\"wefax\"") != std::string::npos && rows.find("\"via\":\"/r/abc\"") != std::string::npos
           && rows.find("\"o\":\"background\"") != std::string::npos, "the LIVE NOW row: kind, origin, the route to its radio");
    }
    // the LATE JOINER: its first round is everything so far
    auto snap = it->catchUp(late, 1 << 30);
    ok(!snap.empty() && !snap[0].binary && snap[0].data.find("\"t\":\"hello\"") != std::string::npos && snap[0].data.find("\"w\":905") != std::string::npos,
       "the joiner's first message is hello (w 905)");
    { auto c = covered(snap, 150); int n = 0; for (int v : c) n += v;
      ok(n >= 148, "the joiner's snapshot covers every row drawn so far but a part-filled 4-row group (" + std::to_string(n) + " of 150)"); }
    bool allW = true; for (const auto& mm : snap) if (mm.binary && pngW(*mm.png) != 905) allW = false;
    ok(allW, "every strip is a 905-px PNG");
    // more lines: both viewers get the same deltas
    for (uint32_t i = 150; i < 220; i++) { snr(14); auto f = wefaxLine(i); t->frame(f.data(), f.size()); }
    auto dl = it->catchUp(late, 1 << 30), de = it->catchUp(early, 1 << 30);
    ok(has(snap, "\"t\":\"status\"") && has(snap, "\"snr\":14.0") && !has(dl, "\"t\":\"status\""),
       "the status strip carries the SNR (14 dB) — sent again only when it changes");
    { auto c = covered(dl, 220); int n = 0; for (uint32_t r = 150; r < 220; r++) n += c[r];
      ok(n == 70, "the joiner's delta covers the 70 new rows"); }
    bool none = true; for (const auto& mm : dl) if (mm.binary && mm.row0 + pngH(*mm.png) <= 128) none = false;
    ok(none, "…and does not resend the sealed strips it already has");
    { auto all = earlyAll; all.insert(all.end(), de.begin(), de.end()); auto c = covered(all, 220); int n = 0; for (int v : c) n += v;
      // early viewer: rows 0-10 then everything else in its second round
      ok(n == 220, "the viewer from the start has every row too (" + std::to_string(n) + ")"); }
    ok(it->heldBytes() < 220u * 905u, "the live copy is compressed (" + std::to_string(it->heldBytes()) + " bytes for 220 × 905 raw)");
    // the stop tone: the gallery's tap saves it — the live item becomes that item
    t->frame(&sp, 1);
    const std::string saved = newestName(s, "wefax");
    ok(!saved.empty(), "the gallery kept the chart (" + saved + ")");
    ok(it->state() == galive::State::Done && it->savedName() == saved, "the live item became that gallery item");
    auto fin = it->catchUp(late, 1 << 30);
    ok(has(fin, "\"t\":\"done\"") && has(fin, saved) && late.finished, "the viewer is told \"done\" with the saved item's name");
    ok(galive::registry().shownCount(galive::nowMs()) == 0, "and it leaves LIVE NOW");
    ok(galive::registry().find(it->id) == it, "…but still answers for a viewer opening it late (done)");
    t->finish(false);
    rmTree(dir);
}

static void testListenerWefaxNoise() {
    std::printf("── WEFAX: a LISTENER's free-running strip with no start tone is not listed until 600 lines\n");
    galive::registry().reset();
    const std::string dir = tmpDir("noise");
    gallery::Store s; s.setDir(dir); s.setLimitBytes(50u << 20);
    gallery::Meta m; m.kind = "wefax"; m.origin = "live"; m.freqHz = 8040000;
    auto t = bg::makeLiveGalleryTap(s, m);
    auto lt = std::dynamic_pointer_cast<galive::LiveTap>(t);
    for (uint32_t i = 0; i < 100; i++) { auto f = wefaxLine(i, 800); t->frame(f.data(), f.size()); }
    ok(lt->current() && !lt->current()->listed() && galive::registry().shownCount(galive::nowMs()) == 0, "100 lines of a tuning-round strip: not listed");
    for (uint32_t i = 100; i < 620; i++) { auto f = wefaxLine(i, 800); t->frame(f.data(), f.size()); }
    ok(lt->current() && lt->current()->listed(), "past 600 lines (a chart joined part-way): listed");
    ok(lt->current() && lt->current()->w == 800, "an 800-px line is not halved");
    t->finish(true);
    rmTree(dir);
}

static void testSstv() {
    std::printf("── SSTV: Scottie 1 320×256 to the end (saved → done); then a 10-line false start (not kept → ended)\n");
    galive::registry().reset();
    const std::string dir = tmpDir("sstv");
    gallery::Store s; s.setDir(dir); s.setLimitBytes(50u << 20);
    gallery::Meta m; m.kind = "sstv"; m.origin = "live"; m.freqHz = 14230000; m.mode = "usb";
    auto t = bg::makeLiveGalleryTap(s, m);
    auto lt = std::dynamic_pointer_cast<galive::LiveTap>(t);
    std::vector<uint8_t> f{ 0x07 }; be32(f, 320); be32(f, 256); t->frame(f.data(), f.size());
    const std::string mode = "Scottie 1";
    std::vector<uint8_t> mf{ 0x02, 0, (uint8_t)mode.size() }; mf.insert(mf.end(), mode.begin(), mode.end()); t->frame(mf.data(), mf.size());
    auto it = lt->current();
    galive::Item::Cursor c;
    for (uint32_t y = 0; y < 256; y++) {
        std::vector<uint8_t> l{ 0x01 }; be32(l, y); be32(l, 320);
        for (uint32_t x = 0; x < 320; x++) { l.push_back((uint8_t)x); l.push_back((uint8_t)y); l.push_back((uint8_t)(x ^ y)); }
        t->frame(l.data(), l.size());
        if (y == 120) {
            ok(it->progressWords() == "Scottie 1 \xc2\xb7 line 121 of 256", "progress: \"" + it->progressWords() + "\"");
            auto ms = it->catchUp(c, 1 << 30); auto cv = covered(ms, 121); int n = 0; for (int v : cv) n += v;
            ok(n >= 120, "a viewer joining at line 120 gets rows 0–119 at once, the part-filled group when it fills (" + std::to_string(n) + ")");
            bool rgb = true; for (const auto& mm : ms) if (mm.binary && (pngW(*mm.png) != 320 || (uint8_t)(*mm.png)[25] != 2)) rgb = false;
            ok(rgb, "SSTV strips are 320-px RGB PNGs");
        }
    }
    const uint8_t done[5] = { 0x05, 0, 0, 0, 0 };
    t->frame(done, 5);
    const std::string saved = newestName(s, "sstv");
    ok(!saved.empty() && it->state() == galive::State::Done && it->savedName() == saved, "complete: saved, and the live item is that item");
    auto fin = it->catchUp(c, 1 << 30);
    ok(has(fin, "\"t\":\"done\"") && c.finished, "the viewer is told done");
    // a false start
    std::vector<uint8_t> f2{ 0x07 }; be32(f2, 320); be32(f2, 256); t->frame(f2.data(), f2.size());
    auto it2 = lt->current();
    for (uint32_t y = 0; y < 10; y++) { std::vector<uint8_t> l{ 0x01 }; be32(l, y); be32(l, 320); l.resize(9 + 960, 80); t->frame(l.data(), l.size()); }
    t->finish(true);
    ok(it2 && it2->state() == galive::State::Ended, "10 lines then cut off: the gallery keeps nothing, the live item ENDED");
    galive::Item::Cursor c2;
    ok(it2 && has(it2->catchUp(c2, 1 << 30), "\"t\":\"ended\""), "a viewer is told it ended");
    rmTree(dir);
}

static void testNavtex() {
    std::printf("── NAVTEX: noise, then ZCZC split across two chunks … NNNN; a late joiner; the save names it\n");
    galive::registry().reset();
    const std::string dir = tmpDir("navtex");
    gallery::Store s; s.setDir(dir); s.setLimitBytes(50u << 20);
    gallery::Meta m; m.kind = "navtex"; m.origin = "background"; m.freqHz = 518000; m.lat = 51.5; m.lon = -0.1; m.decoder = "navtex";
    auto t = bg::makeLiveGalleryTap(s, m);
    auto lt = std::dynamic_pointer_cast<galive::LiveTap>(t);
    t->text("E*R T  XQ\r\n ZC");
    ok(!lt->current() && galive::registry().shownCount(galive::nowMs()) == 0, "noise before ZCZC: nothing live");
    t->text("ZC GA12\r\n");
    auto it = lt->current();
    ok(it && it->listed(), "ZCZC (split across two chunks) opens a live message");
    const std::string body = "NAVAREA I 123/26\r\nTHAMES ESTUARY. BUOY OFF STATION.\r\nCANCEL THIS MSG 051200 UTC DEC 26\r\n";
    t->text(body.substr(0, 30));
    galive::Item::Cursor late;
    auto snap = it->catchUp(late, 1 << 30);
    std::string got;
    for (const auto& mm : snap) if (mm.data.find("\"t\":\"text\"") != std::string::npos) got = mm.data;
    ok(got.find("\"at\":0") != std::string::npos && got.find("ZCZC GA12") != std::string::npos && got.find("E*R") == std::string::npos,
       "the late joiner's text starts at ZCZC, from 0 (no noise before it)");
    ok(it->title().find("NAVTEX") == 0, "titled: \"" + it->title() + "\"");
    t->text(body.substr(30));
    auto d = it->catchUp(late, 1 << 30);
    std::string dt; for (const auto& mm : d) if (mm.data.find("\"t\":\"text\"") != std::string::npos) dt = mm.data;
    ok(dt.find("\"at\":" + std::to_string(std::string("ZCZC GA12\r\n").size() + 30)) != std::string::npos && dt.find("BUOY OFF") != std::string::npos,
       "then only the new characters, at their offset");
    t->text("NNNN\r\n");
    ok(!lt->current() && galive::registry().shownCount(galive::nowMs()) == 0, "NNNN: the message is complete, out of LIVE NOW");
    t->finish(false);   // ★ the gallery's tap writes what it holds now (a real run writes ~2 s after NNNN, on a tick)
    const std::string saved = newestName(s, "navtex");
    ok(!saved.empty() && it->state() == galive::State::Done && it->savedName() == saved, "saved: the live message became that item (" + saved + ")");
    rmTree(dir);
}

static void testShared() {
    std::printf("── ONE ENCODING FOR EVERY VIEWER; a slow viewer never holds the decoder; coalesced catch-up\n");
    galive::registry().reset();
    const std::string dir = tmpDir("shared");
    gallery::Store s; s.setDir(dir); s.setLimitBytes(80u << 20);
    gallery::Meta m; m.kind = "wefax"; m.origin = "background"; m.freqHz = 7880000;
    auto t = bg::makeLiveGalleryTap(s, m);
    auto lt = std::dynamic_pointer_cast<galive::LiveTap>(t);
    const uint8_t st = 0x02; t->frame(&st, 1);
    for (uint32_t i = 0; i < 40; i++) { auto f = wefaxLine(i); t->frame(f.data(), f.size()); }
    auto it = lt->current();
    galive::Item::Cursor a, b, c;
    const size_t e0 = it->encodes();
    it->catchUp(a, 1 << 30);
    const size_t e1 = it->encodes() - e0;
    it->catchUp(b, 1 << 30); it->catchUp(c, 1 << 30);
    ok(e1 >= 1 && it->encodes() - e0 == e1, "three viewers at one version: each encoding made once, shared (" + std::to_string(e1) + " for the first, 0 more)");
    // ★ a viewer keeping up is sent the new 4-row groups, not the growing strip again
    for (uint32_t i = 40; i < 44; i++) { auto f = wefaxLine(i); t->frame(f.data(), f.size()); }
    { auto d = it->catchUp(b, 1 << 30); size_t rows = 0, bin = 0; for (const auto& mm : d) if (mm.binary) { bin++; rows += pngH(*mm.png); }
      ok(bin == 1 && rows == 4, "4 new lines: one 4-row PNG sent (" + std::to_string(bin) + " messages, " + std::to_string(rows) + " rows)"); }
    // a viewer thread hammering catchUp while the decoder draws 2900 more lines
    std::atomic<bool> stop{false};
    std::thread v([&] { galive::Item::Cursor k; while (!stop.load()) { it->catchUp(k, 64 * 1024); std::this_thread::yield(); } });
    double worst = 0, total = 0;
    for (uint32_t i = 44; i < 2940; i++) {
        auto f = wefaxLine(i);
        const auto t0 = std::chrono::steady_clock::now();
        t->frame(f.data(), f.size());
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        worst = std::max(worst, ms); total += ms;
    }
    stop = true; v.join();
    ok(worst < 250, "the decoder's slowest line with a viewer hammering: " + std::to_string(worst) + " ms (it includes the gallery tap's own work and a strip seal)");
    ok(total / 2896 < 5, "mean " + std::to_string(total / 2896) + " ms a line");
    // a viewer that skipped every round since line 40: each strip once, the latest version
    auto ms = it->catchUp(a, 1 << 30);
    size_t strips = 0; for (const auto& mm : ms) if (mm.binary) strips++;
    { auto cv = covered(ms, 2940); int n = 0; for (uint32_t r = 40; r < 2940; r++) n += cv[r];
      ok(strips <= (2940 + 31) / 32 + 8 && n >= 2936 - 40, "a viewer that fell behind is sent each changed strip ONCE (" + std::to_string(strips) + " messages for 2900 lines, "
         + std::to_string(n) + " rows), never the backlog of every round it missed"); }
    // the round budget: a joiner's snapshot is paced, not one burst
    galive::Item::Cursor j;
    auto r1 = it->catchUp(j, 8 * 1024);
    size_t bytes = 0; for (const auto& mm : r1) if (mm.binary) bytes += mm.png->size();
    ok(!j.finished && bytes < 8 * 1024 + 4000, "a round is held to its budget (" + std::to_string(bytes) + " bytes of 8 KB); the rest follows next round");
    int rounds = 1; while (rounds < 400) { auto r = it->catchUp(j, 8 * 1024); if (r.empty()) break; rounds++; }
    ok(rounds > 1 && rounds < 400, "the snapshot arrives over " + std::to_string(rounds) + " rounds");
    ok(it->heldBytes() < 2940u * 905u / 2, "a 2940-line chart's live copy: " + std::to_string(it->heldBytes() / 1024) + " KB (raw would be " + std::to_string(2940u * 905u / 1024) + " KB)");
    t->finish(true);
    rmTree(dir);
}

static void testGate() {
    std::printf("── THE LIMIT: n of max, machine-wide (two processes = two Gates on one directory)\n");
    const std::string dir = tmpDir("gate");
    galive::Gate g1, g2;
    g1.setDir(dir); g2.setDir(dir);
    g1.setMax(3); g2.setMax(3);
    const int a = g1.claim(), b = g2.claim(), c = g1.claim();
    ok(a >= 0 && b >= 0 && c >= 0, "three viewers under a limit of 3 (two in one process, one in another)");
    ok(g1.inUse() == 3 && g2.inUse() == 3, "each process counts all three");
    ok(g2.claim() < 0, "the fourth is refused (full)");
    const int o = g2.claim(true);
    ok(o >= 0, "the owner is never refused (counted: " + std::to_string(g1.inUse()) + " watching)");
    g1.release(a); g2.release(o);
    const int d = g2.claim();
    ok(d >= 0 && g1.inUse() == 3, "two leave, the next is let in");
    g1.setMax(0); g2.setMax(0);
    int n = 0; std::vector<int> held;
    for (int i = 0; i < galive::kHardMax + 5; i++) { const int k = g1.claim(); if (k >= 0) { held.push_back(k); n++; } }
    ok(n + 3 == galive::kHardMax, "0 = no limit, still at most kHardMax in all (" + std::to_string(n + 3) + ")");
    for (int k : held) g1.release(k);
    g1.release(c); g2.release(b); g2.release(d);
    ok(g1.inUse() == 0, "all released: nobody watching");
    galive::Gate g3; g3.setMax(1);
    ok(g3.claim() >= 0 && g3.claim() < 0, "no directory: counted in this process");
    rmTree(dir);
}

static void testOff() {
    std::printf("── NO CAPABILITY, NO STREAM: LIVE NOW off → the gallery's own tap, nothing registered; other kinds never teed\n");
    galive::registry().reset();
    const std::string dir = tmpDir("off");
    gallery::Store s; s.setDir(dir); s.setLimitBytes(10u << 20);
    gallery::Meta m; m.kind = "wefax"; m.origin = "background"; m.freqHz = 4610000;
    galive::enabled() = false;
    auto t = bg::makeLiveGalleryTap(s, m);
    ok(std::dynamic_pointer_cast<galive::LiveTap>(t) == nullptr && std::dynamic_pointer_cast<bg::GalleryImageTap>(t) != nullptr, "off: the plain gallery tap");
    galive::enabled() = true;
    gallery::Meta r; r.kind = "rtty"; r.origin = "live"; r.freqHz = 14080000;
    ok(std::dynamic_pointer_cast<galive::LiveTap>(bg::makeLiveGalleryTap(s, r)) == nullptr, "RTTY (a day's run, not a picture or a message): not live");
    gallery::Meta d; d.kind = "dsc"; d.origin = "live"; d.freqHz = 2187500;
    ok(std::dynamic_pointer_cast<galive::LiveTap>(bg::makeLiveGalleryTap(s, d)) == nullptr, "DSC (instant): not live");
    ok(galive::registry().size() == 0, "nothing registered");
    rmTree(dir);
}

/** ★★ (Stuart 12-04) the live SNR is a POWER average over the capture, like the saved item's — a few lines at the −47 dB
 *  floor in a 0 dB chart read about 0, not −35 (the old 0.8/0.2 dB average, which a run of floor lines dragged down). */
static void testSnrAverage() {
    std::printf("── live SNR = the gallery's power average ──\n");
    std::shared_ptr<galive::Item> it;
    { auto lt = std::make_shared<galive::Item>(); it = lt; }
    for (int i = 0; i < 200; i++) it->noteSnr(0.0);
    for (int i = 0; i < 12; i++) it->noteSnr(-47.3);
    const double a = it->snrAvgNow();
    ok(a > -0.5 && a < 0.1, "200 lines at 0 dB + 12 at the floor read " + std::to_string(a) + " dB (about 0, never −35)");
    auto b = std::make_shared<galive::Item>();
    for (int i = 0; i < 50; i++) b->noteSnr(14.0);
    ok(std::fabs(b->snrAvgNow() - 14.0) < 0.01, "a steady 14 dB reads 14");
}
/** ★★★ b102 LATE NAMES (Stuart 12-06, the RX888: a BACKGROUND SSTV watched live to the end, then "Reception stopped and it
 *  was not kept" — and it was in the gallery). A background tap saves off the decode thread (b101-bg-stall); the live item
 *  must wait for that save's word: done when it was kept, ended only when the finisher dropped it. */
static void testSstvBackgroundOffThread() {
    std::printf("── SSTV in BACKGROUND (saved off-thread): complete → done, never \"not kept\"; a false start → ended\n");
    galive::registry().reset();
    const std::string dir = tmpDir("sstvbg");
    gallery::Store s; s.setDir(dir); s.setLimitBytes(50u << 20);
    gallery::Meta m; m.kind = "sstv"; m.origin = "background"; m.freqHz = 14230000; m.mode = "usb";
    auto t = bg::makeLiveGalleryTap(s, m, nullptr, nullptr, "", true);
    auto lt = std::dynamic_pointer_cast<galive::LiveTap>(t);
    std::vector<uint8_t> f{ 0x07 }; be32(f, 320); be32(f, 256); t->frame(f.data(), f.size());
    auto it = lt->current();
    for (uint32_t y = 0; y < 256; y++) {
        std::vector<uint8_t> l{ 0x01 }; be32(l, y); be32(l, 320);
        for (uint32_t x = 0; x < 320; x++) { l.push_back((uint8_t)x); l.push_back((uint8_t)y); l.push_back((uint8_t)(x ^ y)); }
        t->frame(l.data(), l.size());
    }
    const uint8_t done[5] = { 0x05, 0, 0, 0, 0 };
    t->frame(done, 5);
    ok(it && it->state() != galive::State::Ended, "at the picture's end, before the save lands: NOT called not kept");
    TapFinisher::shared().drain();
    const std::string saved = newestName(s, "sstv");
    ok(!saved.empty() && it && it->state() == galive::State::Done && it->savedName() == saved,
       "once the finisher saved it: the live item is DONE and is that item (" + saved + ")");
    galive::Item::Cursor c;
    ok(it && has(it->catchUp(c, 1 << 30), "\"t\":\"done\""), "the viewer is told done, not ended");
    // a false start: nothing to save → ended (at once, or when the finisher says so)
    std::vector<uint8_t> f2{ 0x07 }; be32(f2, 320); be32(f2, 256); t->frame(f2.data(), f2.size());
    auto it2 = lt->current();
    for (uint32_t y = 0; y < 10; y++) { std::vector<uint8_t> l{ 0x01 }; be32(l, y); be32(l, 320); l.resize(9 + 960, 80); t->frame(l.data(), l.size()); }
    t->finish(true);
    TapFinisher::shared().drain();
    ok(it2 && it2->state() == galive::State::Ended, "10 lines then cut off: ENDED");
    rmTree(dir);
}

int main() {
    testSnrAverage();
    testWefax();
    testListenerWefaxNoise();
    testSstv();
    testSstvBackgroundOffThread();
    testNavtex();
    testShared();
    testGate();
    testOff();
    std::printf("%s (%d failed)\n", fails ? "FAILED" : "ALL PASSED", fails);
    return fails ? 1 : 0;
}
