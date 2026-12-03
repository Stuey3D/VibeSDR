// test-wefax-noise.cpp — b101 a finished WEFAX chart with NO picture anywhere is not saved (vibe_wefax_noise.h).
//
// Stuart, 2026-12-02: weak Boston NMF starts and interference left ~1.4 MB pages of pure static in the gallery. A chart
// is now scored for strokes and edges before it is saved; structure in ANY region keeps it.
//
//  1. SYNTHETIC pages, built like the finished charts (speckle smoothed [1 2 1] down / [1 4 6 4 1] along, as CRISP does):
//     static, static + steady vertical bars (a 40 Hz interferer = 20 bars a line), static + diagonal moiré, static + fade
//     bands → DROPPED; a chart (thin curves on paper) under speckle, a chart only in the top 250 lines, a "satellite"
//     picture of blobs in one corner, a chart under the bars → KEPT; a 60-line strip → not judged (kept).
//  2. REAL charts from Stuart's RX888 gallery (~/VibeSDR-test-audio/wefax-noise-gate: PGMs + labels.txt) — the four he
//     named, the two 3000-line Northwood 8040 runs, the "almost flawless" reference, and the closest calls either side of
//     the threshold. Without that folder this half is NOT RUN (exit 3 if nothing else failed).
//     RARE pages (2026-12-03): kept by eye in the gallery clean-up but scoring like static — each goes through the tap
//     from its own station with a history that has never received it well: KEPT, titled "kept — … rarely received here".
//  3. Through the gallery tap (vibe_bgdecode.h GalleryImageTap): a REGULAR station's static page is not saved and is
//     logged once (time, station, score); the same page with a +14 dB capture is KEPT, marked "no picture found?",
//     logged "kept for review"; a RARE station's static page is KEPT, titled "kept — Boston NMF is rarely received here";
//     a page on an unlisted dial is dropped unless a start tone was HEARD (then kept for review); a chart is saved.
//  4. The station history (vibe_wefax_history.h): regular / rare by strong charts, the 14-day decay, SEEDING from a
//     gallery, persistence across a restart and two processes' saves merging.
//  5. Cost: ms for a 1809 × 3000 page on this machine.
// Silent (no audio).
#include "vibe_bgdecode.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <array>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace vibe;
namespace wn = vibe::wefaxnoise;

static int g_pass = 0, g_fail = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (c) ++g_pass; else ++g_fail; }

static const int W = 1809;
using Page = std::vector<float>;   // 0 black … 1 white, before the "finish"

/** Static as the finished chart draws it: white noise smoothed [1 2 1] down and [1 4 6 4 1] along, then levelled hard. */
static Page speckle(int H, uint32_t seed, float sigma = 0.35f) {
    std::mt19937 rng(seed); std::normal_distribution<float> n(0.0f, 1.0f);
    Page p((size_t)W * H);
    for (auto& v : p) v = n(rng);
    Page q(p.size());
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            auto at = [&](int yy, int xx) { yy = std::max(0, std::min(H - 1, yy)); xx = std::max(0, std::min(W - 1, xx)); return p[(size_t)yy * W + xx]; };
            float h = 0; const float k[5] = { 1, 4, 6, 4, 1 };
            for (int d = -2; d <= 2; d++) h += k[d + 2] * (at(y - 1, x + d) + 2 * at(y, x + d) + at(y + 1, x + d));
            q[(size_t)y * W + x] = 0.5f + sigma * h / 64.0f * 2.2f;
        }
    return q;
}
static std::vector<uint8_t> finish(const Page& p) {
    std::vector<uint8_t> o(p.size());
    for (size_t i = 0; i < p.size(); i++) { const float t = (p[i] - 0.3f) / 0.4f; o[i] = (uint8_t)(t <= 0 ? 0 : t >= 1 ? 255 : std::lround(t * 255)); }
    return o;
}
/** Steady vertical bars: 20 a line (a 40 Hz pulse train at 120 LPM), dark, 17 px wide, with a little jitter. */
static void bars(Page& p, int H, uint32_t seed) {
    std::mt19937 rng(seed); std::uniform_real_distribution<float> j(-1.5f, 1.5f);
    for (int y = 0; y < H; y++) {
        const float jit = j(rng);
        for (int b = 0; b < 20; b++) {
            const float c = 30 + b * (W / 20.0f) + jit;
            for (int x = (int)c - 8; x <= (int)c + 8; x++) if (x >= 0 && x < W) p[(size_t)y * W + x] = 0.05f;
        }
    }
}
/** A diagonal, slowly wandering moiré (a carrier / data signal in the passband): period ~36 px, 0.86 px a line. */
static void moire(Page& p, int H) {
    for (int y = 0; y < H; y++) {
        const double ph = 0.86 * y + 25 * std::sin(y / 300.0);
        for (int x = 0; x < W; x++) p[(size_t)y * W + x] += 0.45f * (float)std::sin(2 * M_PI * (x - ph) / 36.0);
    }
}
static void fades(Page& p, int H) {
    for (int y = 0; y < H; y++) { const float g = 0.2f * (float)std::sin(y / 23.0); for (int x = 0; x < W; x++) p[(size_t)y * W + x] += g; }
}
/** A chart over rows [y0, y1): white paper, isobar-like curves 3 px wide, a coastline, a text-like block. Noise stays. */
static void chart(Page& p, int y0, int y1, float paper = 0.35f) {
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < W; x++) {
            float& v = p[(size_t)y * W + x];
            v += paper;                                                   // the paper lifts the page towards white
            bool ink = false;
            for (int k = 0; k < 6; k++) { const double c = 150 + 280 * k + 90 * std::sin(y / (40.0 + 7 * k) + k); ink |= std::fabs(x - c) < 1.6; }
            const double cx = 900 + 300 * std::cos(y / 120.0), cy = std::fabs(x - cx);
            ink |= cy < 1.6 && y % 300 < 220;
            ink |= (y % 40 < 6) && (x > 1300 && x < 1700) && (x / 7) % 3 == 0;   // a line of "text"
            if (ink) v -= 0.75f;
        }
}
/** A "satellite" picture: smooth random blobs, black and white, in [x0,x1) × [y0,y1). */
static void blobs(Page& p, int x0, int x1, int y0, int y1, uint32_t seed) {
    std::mt19937 rng(seed); std::uniform_real_distribution<float> u(0, 1);
    std::vector<std::array<float, 3>> c(25);
    for (auto& b : c) b = { x0 + u(rng) * (x1 - x0), y0 + u(rng) * (y1 - y0), 40 + 90 * u(rng) };
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            float s = 0; for (auto& b : c) { const float d = std::hypot(x - b[0], y - b[1]); if (d < b[2]) s += 1; }
            p[(size_t)y * W + x] += (s >= 1 ? 0.5f : -0.5f);
        }
}

static wn::Score score(const std::vector<uint8_t>& px, int H) { return wn::structure(px.data(), W, H); }
static std::string sc(const wn::Score& s) { char b[96]; std::snprintf(b, sizeof b, "structure %.4f (keep \xe2\x89\xa5 %.3f), %d tiles", s.best, wn::kKeep, s.tiles); return b; }

static void synthetic() {
    std::printf("── 1. synthetic pages ──\n");
    const int H = 900;
    { auto p = speckle(H, 1); const auto s = score(finish(p), H); ok(!s.keep(), "static: DROPPED — " + sc(s)); }
    { auto p = speckle(H, 2); bars(p, H, 3); const auto s = score(finish(p), H); ok(!s.keep(), "static + 20 steady bars a line (40 Hz): DROPPED — " + sc(s)); }
    { auto p = speckle(H, 4); moire(p, H); const auto s = score(finish(p), H); ok(!s.keep(), "static + diagonal wandering moiré: DROPPED — " + sc(s)); }
    { auto p = speckle(H, 5); fades(p, H); const auto s = score(finish(p), H); ok(!s.keep(), "static + fade bands: DROPPED — " + sc(s)); }
    { auto p = speckle(H, 6); chart(p, 0, H); const auto s = score(finish(p), H); ok(s.keep(), "a chart under speckle: KEPT — " + sc(s)); }
    { auto p = speckle(H, 7, 0.5f); chart(p, 0, 250); const auto s = score(finish(p), H); ok(s.keep() && s.bestY < 250, "a chart in the top 250 lines, static below: KEPT (best tile at line " + std::to_string(s.bestY) + ") — " + sc(s)); }
    { auto p = speckle(H, 8); blobs(p, 0, 600, 0, 500, 9); const auto s = score(finish(p), H); ok(s.keep(), "a satellite picture (blobs) in one corner, static elsewhere: KEPT — " + sc(s)); }
    { auto p = speckle(H, 10); chart(p, 0, H); bars(p, H, 11); const auto s = score(finish(p), H); ok(s.keep(), "a chart under the 40 Hz bars: KEPT — " + sc(s)); }
    { auto p = speckle(60, 12); const auto s = score(finish(p), 60); ok(!s.measured && s.keep(), "a 60-line strip: not judged, kept (the tap's own rules decide short strips)"); }
    { std::vector<uint8_t> flat((size_t)W * 400, 255); const auto s = score(flat, 400); ok(!s.keep(), "a blank white page: DROPPED — " + sc(s)); }
}

static bool readPgm(const std::string& path, std::vector<uint8_t>& px, int& w, int& h) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::string magic; int mx = 0;
    f >> magic >> w >> h >> mx;
    if (magic != "P5" || mx != 255 || w <= 0 || h <= 0) return false;
    f.get();
    px.resize((size_t)w * h);
    f.read((char*)px.data(), (std::streamsize)px.size());
    return (size_t)f.gcount() == px.size();
}

static std::string tmpDir(const char* tag);
static int count(gallery::Store& st);
static void makeHeard(wefaxhist::History& h, double dialHz);
static std::shared_ptr<bg::GalleryImageTap> feed(gallery::Store& s, wefaxhist::History* hist, const std::vector<uint8_t>& px,
                                                 int pw, int H, double dialHz, double db, bool tone, std::vector<std::string>& said);
static int real() {
    std::printf("── 2. real charts (Stuart's RX888 gallery, ~/VibeSDR-test-audio/wefax-noise-gate) ──\n");
    const char* home = std::getenv("HOME");
    const std::string dir = std::string(home ? home : "") + "/VibeSDR-test-audio/wefax-noise-gate";
    std::ifstream lf(dir + "/labels.txt");
    if (!lf) { std::printf("   NOT RUN — %s/labels.txt is not here\n", dir.c_str()); return 3; }
    std::string line; int n = 0;
    while (std::getline(lf, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream is(line); std::string verdict, file; int w = 0, h = 0;
        is >> verdict >> file >> w >> h;
        std::string note; std::getline(is, note);
        std::vector<uint8_t> px; int pw = 0, ph = 0;
        if (!readPgm(dir + "/" + file, px, pw, ph)) { ok(false, "read " + file); continue; }
        const auto s = wn::structure(px.data(), pw, ph);
        if (verdict == "RARE") {   // the dial from the name: "-wefax-8105k0-" → 8105.0 kHz
            const size_t a = file.find("-wefax-"), k = file.find('k', a + 7);
            const double dial = std::atof(file.substr(a + 7, k - a - 7).c_str()) * 1e3 + std::atof(file.substr(k + 1, 1).c_str()) * 100;
            gallery::Store st; st.setDir(tmpDir("rare-real")); std::vector<std::string> said;
            wefaxhist::History hist(""); makeHeard(hist, dial);
            auto t = feed(st, &hist, px, pw, ph, dial, -5, true, said);
            const std::string name = wefaxhist::identify(dial).name;
            ok(count(st) == 1 && st.listJson("wefax", 5).find("rarely received here") != std::string::npos,
               "RARE " + file.substr(0, 29) + " (" + name + ") KEPT as rarely received — " + sc(s) + note);
            n++;
            continue;
        }
        const bool want = verdict == "KEEP";
        ok(s.keep() == want, verdict + " " + file.substr(0, 29) + " " + sc(s) + note);
        n++;
    }
    return n > 0 ? 0 : 3;
}

static std::vector<uint8_t> be32(uint32_t v) { return { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v }; }
static capq::Tick tk(double utc, double db) {
    capq::Tick t; t.utc = utc;
    if (std::isfinite(db)) { t.haveSnr = true; t.sig = std::pow(10, db / 10); t.noise = 1; }
    return t;
}
static std::string tmpDir(const char* tag) {
    char t[256]; std::snprintf(t, sizeof t, "%s/wfnoise-%s-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp", tag);
    return mkdtemp(t) ? std::string(t) : std::string("/tmp");
}
static int count(gallery::Store& st) { int n = 0; const std::string l = st.listJson("wefax", 50);
    for (size_t at = 0; (at = l.find("\"f\":", at)) != std::string::npos; at++) n++; return n; }

/** One page through the gallery tap as background decoding sends it. `tone`: a start tone is reported first. */
static std::shared_ptr<bg::GalleryImageTap> feed(gallery::Store& s, wefaxhist::History* hist, const std::vector<uint8_t>& px,
                                                 int pw, int H, double dialHz, double db, bool tone, std::vector<std::string>& said) {
    gallery::Meta m; m.kind = "wefax"; m.origin = "background"; m.freqHz = dialHz; m.mode = "usb"; m.decoder = "wefax";
    m.profile = "Profile 1";
    const auto who = wefaxhist::identify(dialHz);
    if (!who.key.empty()) m.station = wefaxst::label(dialHz + wefaxst::kToneHz);
    auto t = std::dynamic_pointer_cast<bg::GalleryImageTap>(
        bg::makeGalleryTap(s, m, nullptr, [&said](const std::string& l) { said.push_back(l); }, "background VFO 3"));
    if (hist) t->setHistory(hist);
    const double t0 = (double)gallery::nowUtc();
    const uint8_t tn[2] = { 0x04, 1 }, nt[2] = { 0x04, 0 }, st = 0x02, sp = 0x03;
    t->frame(tone ? tn : nt, 2); t->frame(&st, 1);
    for (int y = 0; y < H; y++) {
        t->capture(tk(t0 + y * 0.5, db));
        std::vector<uint8_t> f{ 0x01 }; for (auto b : be32((uint32_t)y)) f.push_back(b); for (auto b : be32((uint32_t)pw)) f.push_back(b);
        f.insert(f.end(), px.begin() + (size_t)y * pw, px.begin() + (size_t)(y + 1) * pw);
        t->frame(f.data(), f.size());
    }
    t->frame(&sp, 1); t->finish(false);
    return t;
}
/** A history in which the station is HEARD but weak (rare): two good charts at −7 dB yesterday. */
static void makeHeard(wefaxhist::History& h, double dialHz) {
    const auto who = wefaxhist::identify(dialHz);
    for (int i = 0; i < 2; i++) h.add(who, gallery::nowUtc() - 86400, 0.1, -7.0);
}
/** A history in which `who` is REGULAR: 12 strong good charts today. */
static void makeRegular(wefaxhist::History& h, double dialHz) {
    const auto who = wefaxhist::identify(dialHz);
    for (int i = 0; i < 12; i++) h.add(who, gallery::nowUtc() - 3600, 0.4, 15.0);
}

static void throughTap() {
    std::printf("── 3. through the gallery tap ──\n");
    const int H = 700;
    const double boston = 6338600, northwood = 4608100, offList = 5000000;
    const auto noise = finish(speckle(H, 21));
    Page cp = speckle(H, 22); chart(cp, 0, H); const auto ch = finish(cp);
    {
        gallery::Store s; s.setDir(tmpDir("drop")); std::vector<std::string> said;
        wefaxhist::History hist(""); makeRegular(hist, boston);
        auto t = feed(s, &hist, noise, W, H, boston, -6, true, said);
        ok(count(s) == 0 && t && t->noiseDropped() == 1, "a REGULAR station's static at −6 dB, after a start tone: NOT saved (" + std::to_string(count(s)) + " in the gallery)");
        const bool one = said.size() == 1 && said[0].find("no picture found") != std::string::npos && said[0].find("dropped") != std::string::npos
                         && said[0].find("Boston NMF") != std::string::npos && said[0].find("6338.600") != std::string::npos
                         && said[0].find("structure 0.") != std::string::npos && said[0].find("began 20") != std::string::npos
                         && said[0].find("received well here") != std::string::npos;
        ok(one, "…and ONE log line names the time, station, dial, score and why: " + (said.empty() ? std::string("(none)") : said[0]));
    }
    {
        gallery::Store s; s.setDir(tmpDir("review")); std::vector<std::string> said;
        wefaxhist::History hist(""); makeRegular(hist, boston);
        auto t = feed(s, &hist, noise, W, H, boston, 14, false, said);
        const std::string l = s.listJson("wefax", 10);
        ok(count(s) == 1 && t->noiseReview() == 1 && l.find("no picture found?") != std::string::npos,
           "the same page at +14 dB: KEPT for review, its title marked \"no picture found?\"");
        ok(said.size() == 1 && said[0].find("KEPT for review") != std::string::npos, "…logged \"kept for review\"");
    }
    {
        gallery::Store s; s.setDir(tmpDir("rare")); std::vector<std::string> said;
        wefaxhist::History hist(""); makeHeard(hist, boston);   // Boston heard here, never well
        auto t = feed(s, &hist, noise, W, H, boston, -12, true, said);
        const std::string l = s.listJson("wefax", 10);
        ok(count(s) == 1 && t->noiseRare() == 1 && l.find("kept \xe2\x80\x94 Boston NMF is rarely received here") != std::string::npos,
           "a RARE station's page with no picture found (−12 dB): KEPT, titled \"kept — Boston NMF is rarely received here\"");
        ok(said.size() == 1 && said[0].find("rarely received here") != std::string::npos, "…and the log says why");
    }
    {
        gallery::Store s; s.setDir(tmpDir("seedwait")); std::vector<std::string> said;
        wefaxhist::History hist(s.dir());   // a directory with no history file: not seeded yet
        makeRegular(hist, northwood);
        auto t = feed(s, &hist, noise, W, H, northwood, -6, true, said);
        ok(!hist.seeded() && count(s) == 1 && t->noiseRare() == 1, "before the history is seeded every station is rare: Northwood's static KEPT, not dropped");
    }
    {
        gallery::Store s; s.setDir(tmpDir("never")); std::vector<std::string> said;
        wefaxhist::History hist("");   // Charleville: never a good chart here
        auto t = feed(s, &hist, noise, W, H, 13918100, -5, true, said);
        ok(count(s) == 0 && t->noiseDropped() == 1 && !said.empty() && said[0].find("no chart from Charleville VMC") != std::string::npos,
           "a station NEVER HEARD here (no good chart in 14 days): its static DROPPED, even after a start tone — " + (said.empty() ? std::string() : said[0]));
    }
    {
        gallery::Store s; s.setDir(tmpDir("offlist")); std::vector<std::string> said;
        wefaxhist::History hist("");
        auto t = feed(s, &hist, noise, W, H, offList, -6, false, said);
        ok(count(s) == 0 && t->noiseDropped() == 1, "a dial that is no listed station, no tone: static DROPPED");
        auto t2 = feed(s, &hist, noise, W, H, offList, -6, true, said);
        const std::string l = s.listJson("wefax", 10);
        ok(count(s) == 1 && t2->noiseReview() == 1 && l.find("no picture found?") != std::string::npos,
           "…the same page after a start tone was HEARD: KEPT for review");
    }
    {
        gallery::Store s; s.setDir(tmpDir("chart")); std::vector<std::string> said;
        wefaxhist::History hist(""); makeRegular(hist, boston);
        auto t = feed(s, &hist, ch, W, H, boston, -3, false, said);
        const std::string l = s.listJson("wefax", 10);
        ok(count(s) == 1 && t->noiseDropped() == 0 && said.empty() && l.find("no picture found") == std::string::npos
           && l.find("rarely") == std::string::npos, "a chart at −3 dB: saved as before, nothing logged (" + sc(t->lastNoise()) + ")");
    }
}

static void history() {
    std::printf("── 4. the station history ──\n");
    const double northwood = 4608100, boston = 6338600, athens = 8105000;
    const int64_t now = gallery::nowUtc();
    {
        wefaxhist::History h("");
        const auto nw = wefaxhist::identify(northwood), bo = wefaxhist::identify(boston);
        ok(nw.key == "gya" && nw.name == "Northwood GYA" && bo.name == "Boston NMF" && wefaxhist::identify(3853100).name == "Pinneberg (DWD)"
           && wefaxhist::identify(athens).name == "Athens SVJ4" && wefaxhist::identify(5000000).key.empty(),
           "stations named from the dial: Northwood GYA, Boston NMF, Pinneberg (DWD), Athens SVJ4; an unlisted dial: none");
        // Northwood-like: 80 strong of 190 good; Boston-like (RX888, 12-01/02): 2 strong of 81 good
        for (int i = 0; i < 190; i++) h.add(nw, now - 86400 * (i % 3), 0.3, i < 80 ? 14.0 : 3.0);
        for (int i = 0; i < 81; i++) h.add(bo, now - 86400 * (i % 2), 0.2, i < 2 ? 12.0 : -7.0);
        for (int i = 0; i < 50; i++) h.add(bo, now, 0.001, -10.0);   // its static pages count, but are not good
        using C = wefaxhist::History::Class;
        h.add(wefaxhist::identify(athens), now - 86400, 0.05, -4.0);
        ok(h.classify("gya", now) == C::Regular && h.classify("nmf", now) == C::Rare && h.classify("svj4", now) == C::Rare
           && h.classify("vmc", now) == C::Never,
           "Northwood (80 strong of 190 good) REGULAR; Boston (2 strong of 81 good — two nights at −7 dB) and Athens (one weak good chart) RARE; Charleville (nothing) NEVER HEARD: " + h.summary(now));
        wefaxhist::History old("");
        for (int i = 0; i < 20; i++) old.add(nw, now - 86400 * 15, 0.5, 20.0);
        for (int i = 0; i < 6; i++) old.add(nw, now - 86400 * 13, 0.5, 20.0);
        ok(!old.regular("gya", now), "charts 15 days old are forgotten; 6 strong 13 days ago decay below 5 (rare again)");
    }
    {   // SEEDING from a gallery: strong Northwood charts and Boston's weak ones saved through the tap, then a new history seeds
        gallery::Store s; s.setDir(tmpDir("seed")); std::vector<std::string> said;
        const int H = 300;
        Page cp = speckle(H, 41); chart(cp, 0, H); const auto ch = finish(cp);
        wefaxhist::History scratch("");
        for (int i = 0; i < 6; i++) feed(s, &scratch, ch, W, H, northwood, 15, true, said);
        for (int i = 0; i < 6; i++) feed(s, &scratch, ch, W, H, boston, -6, true, said);
        ok(count(s) == 12, "12 charts in the gallery to seed from (6 Northwood at +15 dB, 6 Boston at −6 dB)");
        wefaxhist::History h(s.dir());
        h.load();
        ok(!h.seeded(), "a gallery with no history file is not seeded yet");
        h.seedNow(s);
        ok(h.seeded() && h.seededCharts() == 12 && h.regular("gya", now) && !h.regular("nmf", now),
           "seeded from the gallery's own PNGs + index SNR: " + std::to_string(h.seededCharts()) + " charts; " + h.summary(now));
        std::ifstream f(h.path());
        ok((bool)f, "…and the history file is written at once (" + h.path() + ")");
        // PERSISTENCE: a restart reads it back
        wefaxhist::History again(s.dir());
        again.load();
        ok(again.seeded() && again.regular("gya", now) && !again.regular("nmf", now), "after a restart the file says the same: " + again.summary(now));
        // TWO PROCESSES (two radios): each adds and saves; neither overwrites the other
        wefaxhist::History a(s.dir()), b(s.dir());
        a.load(); b.load();
        const auto bo = wefaxhist::identify(boston);
        for (int i = 0; i < 4; i++) a.add(bo, now, 0.4, 14.0);
        for (int i = 0; i < 4; i++) b.add(bo, now, 0.4, 14.0);
        a.maybeSave(now);   // ★ not 5 minutes since the last save… (a fresh instance has never saved: it writes)
        b.maybeSave(now);
        wefaxhist::History c(s.dir()); c.load();
        double g = 0, st = 0; c.weights("nmf", now, g, st);
        ok(st >= 8 - 1e-9 && c.regular("nmf", now), "two processes' saves add up (Boston strong now " + std::to_string(st) + " → regular)");
        a.add(bo, now, 0.4, 14.0); a.maybeSave(now + 60);
        wefaxhist::History d(s.dir()); d.load(); double g2 = 0, s2 = 0; d.weights("nmf", now, g2, s2);
        ok(std::fabs(s2 - st) < 1e-9, "a change is not written again within 5 minutes (SD card)");
        a.maybeSave(now + 301);
        wefaxhist::History e(s.dir()); e.load(); double g3 = 0, s3 = 0; e.weights("nmf", now, g3, s3);
        ok(s3 > st + 0.5, "…and is written after 5 minutes");
    }
}

int main() {
    synthetic();
    const int r = real();
    throughTap();
    history();
    std::printf("── 5. cost ──\n");
    {
        const int H = 3000;
        auto p = speckle(H, 31); bars(p, H, 32);
        const auto px = finish(p);
        const auto t0 = std::chrono::steady_clock::now();
        const auto s = wn::structure(px.data(), W, H);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("   a 1809×3000 page (the longest a chart is held): %.0f ms on this machine (%s)\n", ms, sc(s).c_str());
        ok(ms < 3000, "under 3 s");
    }
    std::printf("test-wefax-noise: %d passed, %d failed\n", g_pass, g_fail);
    if (g_fail) return 1;
    return r == 3 ? 3 : 0;
}
