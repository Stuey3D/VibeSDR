// test-wefax-finish.cpp — V12 beta92 a gallery WEFAX chart is finished as the listener's client draws it
// (android/app/src/main/cpp/vibe_wefax_finish.h — a port of src/utils/wefaxAlign.ts + wefaxCrisp.ts).
//
// Stuart, 2026-11-23: "background wefax is not applying our auto align and margin or contrast tweaks like they do for
// users". The gallery showed the raw lines; the server now finishes a chart before it saves the PNG.
//
//  1. PARITY with the TypeScript: scripts/wefax-finish-golden.ts runs the client's pipeline (chartAlignStep line by line,
//     the final redraw, crisp) on every case — Northwood margins, DDK borders (phased, late, behind a tone), lost lines,
//     a speckled grey page, a flat page, and the world corpus (scripts/wefax-world: NOAA charts full / black strip /
//     white margin, phased / late / leaning, σ 30 noise; the synthetic styles). The port must make the SAME decisions
//     (looked, moved, shift, drawn slant, via, at edge, levels) and the same pixels (max difference reported; ±1 allowed).
//     Needs node — without it this half is NOT RUN (exit 3 if nothing else failed).
//  2. PROPERTIES, here in C++ (no node): a noisy grey chart comes out on white paper; a Northwood-like chart's margin lands
//     at the left edge; a blank/flat page is left exactly as received; a DDK chart joined late is cut in its border.
//  3. Through the gallery tap (vibe_bgdecode.h GalleryImageTap): a WEFAX chart saved is the finished one.
//  4. Cost: ms for a 1809×1291 chart on this machine.
// Silent (no audio).
#include "../android/app/src/main/cpp/vibe_wefax_finish.h"
#include <random>
#include "../android/app/src/main/cpp/vibe_lrpt_burn.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
#include <unistd.h>

static int g_pass = 0, g_fail = 0;
#define CHECK(c, ...) do { if (c) ++g_pass; else { ++g_fail; std::printf("   FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

namespace wf = vibe::wefaxfinish;
static const int W = 1809;

static uint32_t g_seed = 7;
static double rnd() { g_seed = (g_seed * 1103515245u + 12345u) & 0x7fffffffu; return g_seed / (double)0x7fffffff; }

static bool readAll(const std::string& p, std::vector<uint8_t>& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}
template <class T> static T rd(const uint8_t*& p) { T v; std::memcpy(&v, p, sizeof v); p += sizeof v; return v; }
static const char* viaName(int v) { return v == 1 ? "border" : v == 2 ? "strip" : v == 3 ? "margin" : v == 4 ? "bar" : v == 5 ? "paper" : "-"; }
/** ★ Golden charts the paper fallback may decide (the client found nothing on them: 7 world-corpus late joins, 12-04) — parity(). */
static const int PAPER_GOLDEN_MAX = 8;

// ── 1. parity ──
static int parity() {
    std::printf("── 1. parity with the TypeScript (scripts/wefax-finish-golden.ts) ──\n");
    if (std::system("node --version >/dev/null 2>&1") != 0) { std::printf("   NOT RUN — no node here\n"); return 3; }
    char tmpl[] = "/tmp/vwf-golden-XXXXXX";
    const char* dir = mkdtemp(tmpl);
    if (!dir) { CHECK(false, "no temp dir"); return 1; }
    std::vector<std::string> names;
    {
        FILE* p = popen("node --no-warnings scripts/wefax-finish-golden.ts --list", "r");
        if (!p) { CHECK(false, "golden --list"); return 1; }
        char line[512];
        while (std::fgets(line, sizeof line, p)) { std::string s(line); while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back(); if (!s.empty()) names.push_back(s); }
        pclose(p);
    }
    CHECK(names.size() >= 40, "golden cases listed: %zu", names.size());
    int decisionsSame = 0, worst = 0, barCases = 0, paperCases = 0; size_t pixDiff = 0, pixAll = 0; double msMax = 0;
    for (const std::string& n : names) {
        const std::string cmd = "node --no-warnings scripts/wefax-finish-golden.ts --case '" + n + "' '" + dir + "'";
        if (std::system(cmd.c_str()) != 0) { CHECK(false, "%s: golden run failed", n.c_str()); continue; }
        std::vector<uint8_t> in, out;
        const std::string pi = std::string(dir) + "/" + n + ".in", po = std::string(dir) + "/" + n + ".out";
        const bool okRead = readAll(pi, in) && readAll(po, out);
        std::remove(pi.c_str()); std::remove(po.c_str());
        if (!okRead || in.size() < 20 || out.size() < 40) { CHECK(false, "%s: unreadable", n.c_str()); continue; }
        const uint8_t* p = in.data() + 4;
        const uint32_t w = rd<uint32_t>(p), h = rd<uint32_t>(p); const double dial = rd<double>(p);
        std::vector<uint8_t> got(p, p + h); p += h;
        std::vector<uint8_t> px(p, p + (size_t)w * h);
        const uint8_t* q = out.data() + 4;
        const int eLooked = *q++, eHasAl = *q++; const int32_t eShift = rd<int32_t>(q); const double eSlant = rd<double>(q);
        const int eVia = *q++, eAtEdge = *q++, eCrisp = *q++; const double eLo = rd<double>(q), eHi = rd<double>(q);
        const uint8_t* ePx = q;
        const auto t0 = std::chrono::steady_clock::now();
        const wf::Result r = wf::finishChart(px.data(), w, h, got.data(), dial);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        msMax = std::max(msMax, ms);
        /* ★★ b101 THE WEAK CHART'S BAR (vibe_wefax_bar.h) is the server's alone, and only where the client found NOTHING:
         *  there the decisions are meant to differ — held to that (the TS neither aligned nor phased it), and to the right
         *  answer where the case knows it (a black strip joined late: its siblings at other stations align to 379 / +0.020). */
        /* ★★ b101 …and THE BLANK PAPER MARGIN (vibe_wefax_paper.h), likewise the server's alone, only where the client and
         *  the bar found nothing. */
        if (r.via == wf::VIA_PAPER) {
            paperCases++;
            CHECK(!eHasAl && !eAtEdge, "%s: the paper fallback ran on a chart the client aligned (TS moved %d edge %d)", n.c_str(), eHasAl, eAtEdge);
            /* the world corpus's late joins are its phased charts rolled 611 px (wefax-finish-golden.ts receive): the client leaves
             *  them split there; the paper seams them in the chart's own white margin — the original's line start (611) or
             *  within the margin of it (NOAA's margins are not even each side: 582…713 on the 7 of 12-04, each checked by eye
             *  to come out whole). Anything else moved by it is a fault. */
            CHECK(n.size() > 8 && n.compare(n.size() - 8, 8, "-late900") == 0 && std::abs(r.shift - 611) <= 120,
                  "%s: the paper fallback moved it to %d (only a late join, seamed within its margin of 611)", n.c_str(), r.shift);
            std::printf("   %-44s %4ux%-4u PAPER (server only; the client found nothing) shift %5d margin %d px  %.0f ms\n",
                        n.c_str(), w, h, r.shift, r.paperLen, ms);
            continue;
        }
        if (r.via == wf::VIA_BAR) {
            barCases++;
            CHECK(!eHasAl && !eAtEdge, "%s: the bar fallback ran on a chart the client aligned (TS moved %d edge %d)", n.c_str(), eHasAl, eAtEdge);
            if (n.find("black5-late700") != std::string::npos)
                CHECK(std::abs(r.shift - 379) <= 4 && std::fabs(r.slant - 0.020) <= 0.003, "%s: bar at %d / %+.3f, want 379 / +0.020", n.c_str(), r.shift, r.slant);
            std::printf("   %-44s %4ux%-4u BAR (server only; the client found nothing) shift %5d slant %+.3f contrast %.0f  %.0f ms\n",
                        n.c_str(), w, h, r.shift, r.slant, r.barContrast, ms);
            continue;
        }
        const bool same = r.looked == !!eLooked && r.hasAl == !!eHasAl && r.shift == eShift && r.slant == eSlant
                       && (int)r.via == eVia && r.atEdge == !!eAtEdge && r.crisp == !!eCrisp && (!eCrisp || (r.lo == eLo && r.hi == eHi));
        if (same) decisionsSame++;
        CHECK(same, "%s: decisions differ — C++ looked %d moved %d shift %d slant %.4f via %s edge %d crisp %d [%.3f %.3f] vs TS %d %d %d %.4f %s %d %d [%.3f %.3f]",
              n.c_str(), r.looked, r.hasAl, r.shift, r.slant, viaName(r.via), r.atEdge, r.crisp, r.lo, r.hi,
              eLooked, eHasAl, eShift, eSlant, viaName(eVia), eAtEdge, eCrisp, eLo, eHi);
        int mx = 0; size_t nd = 0;
        for (size_t i = 0; i < px.size(); i++) { const int d = std::abs((int)px[i] - (int)ePx[i]); if (d) { nd++; if (d > mx) mx = d; } }
        worst = std::max(worst, mx); pixDiff += nd; pixAll += px.size();
        CHECK(mx <= 1, "%s: pixels differ by up to %d (%zu px)", n.c_str(), mx, nd);
        std::printf("   %-44s %4ux%-4u %s shift %5d slant %+.3f via %-6s %s  max|Δ| %d  %.0f ms\n", n.c_str(), w, h,
                    r.hasAl ? "moved" : (r.looked ? "left " : "unlk "), r.shift, r.slant, viaName(r.via),
                    r.crisp ? "crisp" : "as-is", mx, ms);
    }
    rmdir(dir);
    std::printf("   paper margin (server only): %d golden charts\n", paperCases);
    std::printf("   decisions identical on %d of %zu charts (+ %d the client could not align, the server's bar did); pixels: max |Δ| %d, %zu of %zu differ; slowest %.0f ms\n",
                decisionsSame, names.size(), barCases, worst, pixDiff, pixAll, msMax);
    CHECK(barCases <= 3, "the bar fallback ran on %d golden charts (expected only the rare one the client misses)", barCases);
    CHECK(paperCases <= PAPER_GOLDEN_MAX, "the paper fallback ran on %d golden charts (expected at most %d)", paperCases, PAPER_GOLDEN_MAX);
    CHECK(paperCases >= 1, "the paper fallback never ran on the world corpus's late joins (it seamed 7 of them in their margins)");
    return 0;
}

// ── 2. properties ──
static std::vector<uint8_t> northwood(int H, int margin, double slant) {
    std::vector<uint8_t> px((size_t)W * H);
    for (int y = 0; y < H; y++) {
        uint8_t* r = &px[(size_t)y * W];
        for (int x = 0; x < W; x++) r[x] = (uint8_t)(200 + (int)std::floor(rnd() * 55) - (rnd() < 0.08 ? 150 : 0));
        for (int c : {300, 700, 1200}) { const int cx = (int)wf::jsRound(c + 80 * std::sin((y + c) / 90.0)); for (int k = -1; k <= 1; k++) r[(cx + k + W) % W] = 20; }
        const int m = (int)wf::jsRound(margin + slant * y);
        for (int k = -3; k <= 3; k++) r[wf::wrapi(m + k, W)] = 0;
    }
    return px;
}

static void properties(double& msChart) {
    std::printf("── 2. properties ──\n");
    {   // a noisy grey page (paper ~138 ± 60) → white paper, black lines
        const int H = 800;
        std::vector<uint8_t> px((size_t)W * H);
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            double v = 138 + (rnd() - 0.5) * 120;
            if (x % 40 >= 20 && x % 40 < 24) v = 5;
            px[(size_t)y * W + x] = (uint8_t)std::max(0.0, std::min(255.0, wf::jsRound(v)));
        }
        double before = 0; for (int y = 300; y < 500; y++) for (int x = 5; x < 15; x++) before += px[(size_t)y * W + x];
        const wf::Result r = wf::finishChart(px.data(), W, H, nullptr, 0);
        double after = 0, ink = 0;
        for (int y = 300; y < 500; y++) { for (int x = 5; x < 15; x++) after += px[(size_t)y * W + x]; ink += px[(size_t)y * W + 21] + px[(size_t)y * W + 22]; }
        before /= 2000; after /= 2000; ink /= 400;
        CHECK(r.crisp && after >= 230, "noisy page: paper %.0f → %.0f (want ≥ 230)", before, after);
        CHECK(ink <= 30, "noisy page: the lines stay black (%.0f)", ink);
        CHECK(!r.hasAl, "noisy page with no margin: not moved");
        std::printf("   speckled page: paper %.0f → %.0f, lines %.0f\n", before, after, ink);
    }
    {   // Northwood 4610: margin 300 px in, slant −0.064 → at the left edge, measured
        const int H = 1291;
        std::vector<uint8_t> px = northwood(H, 300, -0.064);
        const auto t0 = std::chrono::steady_clock::now();
        const wf::Result r = wf::finishChart(px.data(), W, H, nullptr, 4608100);
        msChart = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        int atEdge = 0;
        for (int y = 0; y < H; y++) { int d = 0; for (int x = -1; x <= 5; x++) d += px[(size_t)y * W + wf::wrapi(x, W)] < 60; if (d >= 5) atEdge++; }
        CHECK(r.hasAl && r.via == wf::VIA_MARGIN && std::fabs(r.slant + 0.064) <= 0.003, "Northwood: margin found (shift %d, slant %.3f, via %s)", r.shift, r.slant, viaName(r.via));
        CHECK(atEdge >= H * 0.95, "Northwood: the margin is at the left edge on %d of %d lines", atEdge, H);
        std::printf("   Northwood-like chart: shift %d slant %+.3f, margin at the left edge on %d/%d lines\n", r.shift, r.slant, atEdge, H);
    }
    {   // a flat page: left exactly as received
        const int H = 400;
        std::vector<uint8_t> px((size_t)W * H, 200), keep = px;
        const wf::Result r = wf::finishChart(px.data(), W, H, nullptr, 7878100);
        CHECK(!r.crisp && !r.hasAl && px == keep, "a flat page is left unchanged (crisp %d, moved %d)", r.crisp, r.hasAl);
        std::vector<uint8_t> few((size_t)W * 1, 90), k2 = few;   // and under 2000 pixels' worth… one row is 1809
        wf::finishChart(few.data(), W, 1, nullptr, 0);
        CHECK(few == k2, "too little to judge levels → unchanged");
    }
    {   // DDK joined late: the white border (rolled 900 px) is cut in its middle
        const int H = 1291, roll = 900;
        std::vector<uint8_t> px((size_t)W * H);
        std::vector<uint8_t> r(W);
        for (int y = 0; y < H; y++) {
            std::fill(r.begin(), r.end(), 252);
            for (int x = 55; x <= 1745; x++) r[x] = (uint8_t)(215 + (int)std::floor(rnd() * 40) - (rnd() < 0.08 ? 150 : 0));
            r[55] = r[56] = r[1744] = r[1745] = 10;
            for (int c : {500, 1100}) { const int cx = (int)wf::jsRound(c - 0.17 * y); r[cx] = r[cx + 1] = 20; }
            for (int x = 0; x < W; x++) px[(size_t)y * W + x] = r[(x + roll) % W];
        }
        const wf::Result res = wf::finishChart(px.data(), W, H, nullptr, 7878100);
        CHECK(res.hasAl && res.via == wf::VIA_BORDER && std::abs(res.shift - 900) <= 6, "DDK late join: cut at %d (≈900) via %s", res.shift, viaName(res.via));
    }
}

// ── 2b. ★★ b101 the weak chart's bar (vibe_wefax_bar.h) ──
static double gauss() { double u = std::max(1e-12, rnd()), v = rnd(); return std::sqrt(-2 * std::log(u)) * std::cos(6.283185307179586 * v); }
/** A chart: white paper, wavy isobars, optionally a black bar `barW` wide at `barAt` leaning `lean` px/line, then noise σ. */
static std::vector<uint8_t> weakChart(int H, int barAt, int barW, double lean, double sigma, int bar2At = -1) {
    std::vector<uint8_t> px((size_t)W * H);
    for (int y = 0; y < H; y++) {
        uint8_t* r = &px[(size_t)y * W];
        for (int x = 0; x < W; x++) r[x] = 235;
        for (int c : {150, 420, 800, 1500, 1650}) { const int cx = (int)wf::jsRound(c + 60 * std::sin((y + c) / 70.0)); for (int k = -1; k <= 1; k++) r[wf::wrapi(cx + k, W)] = 25; }
        auto barAtX = [&](int at) { const int b = (int)wf::jsRound(at - lean * y); for (int k = 0; k < barW; k++) r[wf::wrapi(b + k, W)] = 5; };
        if (barAt >= 0) barAtX(barAt);
        if (bar2At >= 0) barAtX(bar2At);
        if (sigma > 0) for (int x = 0; x < W; x++) r[x] = (uint8_t)std::max(0.0, std::min(255.0, r[x] + sigma * gauss()));
    }
    return px;
}
static void weakBar() {
    std::printf("── 2b. the weak chart's bar (vibe_wefax_bar.h — column means + a Hough-style lean search) ──\n");
    {   // the SIMD sums are the plain sums
        std::vector<uint8_t> r(1811); std::vector<uint16_t> a(1811, 7), b(1811, 7); std::vector<float> f(1811, 1), g(1811, 1), s(1811);
        for (size_t i = 0; i < r.size(); i++) { r[i] = (uint8_t)(rnd() * 256); s[i] = (float)(rnd() * 100); }
        vibe::wefaxbar::detail::addDark(a.data(), r.data(), (int)r.size());
        for (size_t i = 0; i < r.size(); i++) b[i] = (uint16_t)(b[i] + 255 - r[i]);
        vibe::wefaxbar::detail::addF(f.data(), s.data(), (int)s.size());
        for (size_t i = 0; i < s.size(); i++) g[i] += s[i];
        CHECK(a == b && f == g, "SIMD sums differ from the plain ones");
    }
    // the noise (σ 150 on 0…255) leaves a −3 dB-like page: the line-by-line strip test sees no solid column
    const int barAt = 1180, barW = 72; const double lean = 0.012;   // the bar drifts LEFT 0.012 px a line: the finisher's slant −0.012 (it reads x + slant·y)
    {
        std::vector<uint8_t> px = weakChart(1400, barAt, barW, lean, 150);
        const auto t0 = std::chrono::steady_clock::now();
        const vibe::wefaxbar::Found b = vibe::wefaxbar::find(px.data(), W, 1400, nullptr, 0);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("   bar at %d (%d wide, lean %+.3f) under σ 150 noise: found %d at %d len %d seam %d slant %+.3f contrast %.0f held %.0f %%  %.1f ms\n",
                    barAt, barW, lean, b.ok, b.at, b.len, b.seam, b.slant, b.contrast, b.consistent * 100, ms);
        CHECK(b.ok && !b.phased && std::abs(b.seam - (barAt + barW / 2)) <= 4 && std::fabs(b.slant + lean) <= 0.002,
              "the weak bar: found %d seam %d slant %.3f", b.ok, b.seam, b.slant);
        const wf::Result r = wf::finishChart(px.data(), W, 1400, nullptr, 0);
        CHECK(r.via == wf::VIA_BAR && r.hasAl && std::abs(r.shift - (barAt + barW / 2)) <= 4, "finishChart: via %d moved %d shift %d", (int)r.via, r.hasAl, r.shift);
        // after: the bar's two halves at the line's two ends, on every line (its middle at column 0)
        int split = 0;
        for (int y = 0; y < 1400; y += 50) {
            const uint8_t* row = &px[(size_t)y * W];
            double l = 0, rr = 0, mid = 0;
            for (int x = 2; x < 30; x++) { l += row[x]; rr += row[W - 1 - x]; mid += row[900 + x]; }
            if (l < mid && rr < mid) split++;
        }
        CHECK(split >= 24, "the bar is not at the edges after finishing (%d of 28 sampled lines)", split);
    }
    {   // the cost on a 3000-line page
        std::vector<uint8_t> px = weakChart(3000, barAt, barW, 0, 150);
        const auto t0 = std::chrono::steady_clock::now();
        const vibe::wefaxbar::Found b = vibe::wefaxbar::find(px.data(), W, 3000, nullptr, 0);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("   1809×3000 search: %.1f ms on this machine (once per saved chart, the gallery's save thread)\n", ms);
        CHECK(b.ok && ms < 200, "3000 lines: found %d, %.1f ms", b.ok, ms);
    }
    {   // NEVER A BAR THAT IS NOT THERE: no bar; two bars (which?); a dark block in one part of the page; a thin frame line
        std::vector<uint8_t> none = weakChart(1200, -1, 0, 0, 150);
        const vibe::wefaxbar::Found a = vibe::wefaxbar::find(none.data(), W, 1200, nullptr, 0);
        CHECK(!a.ok, "no bar: found one at %d (contrast %.0f)", a.at, a.contrast);
        std::vector<uint8_t> two = weakChart(1200, 400, 70, 0, 150, 1300);
        const vibe::wefaxbar::Found b = vibe::wefaxbar::find(two.data(), W, 1200, nullptr, 0);
        CHECK(!b.ok, "two equal bars: took one at %d (rival %.0f)", b.at, b.rival);
        std::vector<uint8_t> part = weakChart(1200, -1, 0, 0, 0);
        for (int y = 0; y < 400; y++) for (int x = 1000; x < 1080; x++) part[(size_t)y * W + x] = 5;   // a dark block, a third of the page
        for (size_t i = 0; i < part.size(); i++) part[i] = (uint8_t)std::max(0.0, std::min(255.0, part[i] + 150 * gauss()));
        const vibe::wefaxbar::Found c = vibe::wefaxbar::find(part.data(), W, 1200, nullptr, 0);
        CHECK(!c.ok, "a dark block a third of the way down taken for a bar (held %.0f %%)", c.consistent * 100);
        std::vector<uint8_t> thin = weakChart(1200, 700, 8, 0, 40);
        const vibe::wefaxbar::Found d = vibe::wefaxbar::find(thin.data(), W, 1200, nullptr, 0);
        CHECK(!d.ok, "an 8-px frame line taken for a bar");
        std::vector<uint8_t> clean = weakChart(1200, 900, 72, 0, 0);   // a CLEAN chart is the client's: its strip found as before
        std::vector<uint8_t> c2 = clean;
        const wf::Result r = wf::finishChart(c2.data(), W, 1200, nullptr, 0);
        CHECK(r.via == wf::VIA_STRIP && !r.barTried, "a clean strip chart: via %d (bar tried %d) — the client's rule must decide it", (int)r.via, r.barTried);
        std::printf("   no bar / two bars / a dark block / a thin line: none taken; a clean strip chart: the client's strip rule (via %d)\n", (int)r.via);
    }
    {   // the real weak charts (Stuart's RX888 gallery, saved unaligned): the bar where the eye sees it
        struct Case { const char* f; int seam; } cases[] = {
            {"20261203-122752-wefax-12627k4-1361.png", 1026},   // Guangzhou XSQ 12629.25, 634 lines
            {"20261202-122645-wefax-12627k4-ef26.png", 1216},   // Guangzhou, 3000 lines (a noise tail), the bar 2/3 across
            {"20261203-144714-wefax-7793k1-0de3.png", 1325},    // Tokyo JMH 7795
        };
        const char* home = std::getenv("HOME");
        int ran = 0;
        for (const Case& c : cases) {
            std::vector<uint8_t> file;
            if (!home || !readAll(std::string(home) + "/VibeSDR-test-audio/wefax-gallery-weak/" + c.f, file)) continue;
            int w = 0, h = 0; std::vector<uint8_t> rgb;
            if (!vibelrpt::burn::decodeRgb(std::string(file.begin(), file.end()), w, h, rgb).empty() || w != W) { CHECK(false, "%s unreadable", c.f); continue; }
            std::vector<uint8_t> g((size_t)w * h);
            for (size_t i = 0; i < g.size(); i++) g[i] = rgb[i * 3];
            const vibe::wefaxbar::Found b = vibe::wefaxbar::find(g.data(), w, h, nullptr, 0);
            std::printf("   %s %dx%d: found %d seam %d slant %+.3f contrast %.0f held %.0f %%\n", c.f, w, h, b.ok, b.seam, b.slant, b.contrast, b.consistent * 100);
            CHECK(b.ok && !b.phased && std::abs(b.seam - c.seam) <= 6, "%s: seam %d, want ~%d", c.f, b.seam, c.seam);
            ran++;
        }
        if (!ran) std::printf("   (the real weak charts are not on this machine — ~/VibeSDR-test-audio/wefax-gallery-weak; that part NOT RUN)\n");
    }
}

// ── 2c. ★★ b101 no bar at all: the chart's own blank paper margin (vibe_wefax_paper.h) ──
/** A DDK-like chart with NO header bar and a TICKED frame with long gaps (dark on ~45 % of the lines of every other 160 —
 *  not down the whole look, so bandConfirmed declines it, as it did the 10:07 ice chart's ticked scale):
 *  white paper, the map from `mapL` to `mapR` (isobars + a grid), a white margin outside it, rolled `roll` px, noise σ.
 *  `marginRows`: the margin is blank only on rows < marginRows (below, the map runs edge to edge). */
static std::vector<uint8_t> paperChart(int H, int roll, double sigma, int mapL = 110, int mapR = 1690, int marginRows = 1 << 30,
                                       int gapAt = -1) {
    std::vector<uint8_t> px((size_t)W * H), r(W);
    for (int y = 0; y < H; y++) {
        std::fill(r.begin(), r.end(), 245);
        const bool full = y >= marginRows;
        const int L = full ? 0 : mapL, R = full ? W - 1 : mapR;
        for (int x = L + 4; x < R - 4; x += 2) if (rnd() < 0.10) r[x] = r[x + 1] = 40;   // the map's detail (real ones: 13–25 %)
        for (int c = L + 60; c < R; c += 150) r[c] = r[c + 1] = 30;                         // meridians
        if (y % 90 < 2) for (int x = L; x <= R; x++) r[x] = 30;                               // parallels
        for (int c : {400, 900, 1300}) { const int cx = (int)wf::jsRound(c + 70 * std::sin((y + c) / 80.0)); r[cx] = r[cx + 1] = 20; }
        if (!full && (y / 160) % 2 == 0 && (y / 6) % 9 < 4) { r[L] = r[L + 1] = r[R] = r[R - 1] = 15; }   // ticked frame, gaps
        if (gapAt >= 0) for (int x = gapAt; x < gapAt + 200; x++) r[x] = 245;                // a second white column band
        for (int x = 0; x < W; x++) {
            const double v = r[(x + roll) % W] + (sigma > 0 ? sigma * gauss() : 0);
            px[(size_t)y * W + x] = (uint8_t)std::max(0.0, std::min(255.0, v));
        }
    }
    return px;
}
static void paperMargin() {
    std::printf("── 2c. no bar: the blank paper margin (vibe_wefax_paper.h) ──\n");
    // the margin runs from mapR (1690) round to mapL (110): 229 px wide, centre (1690 + 1919) / 2 ≈ 1804 → rolled 700: 1104
    const int H = 1269, roll = 700, want = wf::wrapi(1804 - roll, W);
    for (double sigma : {0.0, 30.0}) {
        std::vector<uint8_t> px = paperChart(H, roll, sigma);
        const auto t0 = std::chrono::steady_clock::now();
        const vibe::wefaxpaper::Found m = vibe::wefaxpaper::find(px.data(), W, H, nullptr, 0);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        const wf::Result r = wf::finishChart(px.data(), W, H, nullptr, 7878100);
        std::printf("   margin rolled to mid-line, σ %.0f: found %d at %d len %d seam %d (want %d) held %.0f %% rival %d  %.1f ms; finisher via %s shift %d\n",
                    sigma, m.ok, m.at, m.len, m.seam, want, m.held * 100, m.rival, ms, viaName(r.via), r.shift);
        CHECK(m.ok && !m.phased && std::abs(m.seam - want) <= 6, "the paper margin (σ %.0f): found %d seam %d, want %d", sigma, m.ok, m.seam, want);
        CHECK(r.via == wf::VIA_PAPER && r.hasAl && std::abs(r.shift - want) <= 6 && r.slant == 0, "finishChart (σ %.0f): via %s shift %d", sigma, viaName(r.via), r.shift);
        // after: white at both ends of every sampled line, the map's frame ~110 px in from each
        int ok = 0;
        for (int y = 30; y < H; y += 40) {
            const uint8_t* row = &px[(size_t)y * W];
            int dark = 0;
            for (int x = 0; x < 90; x++) dark += (row[x] < 128) + (row[W - 1 - x] < 128);
            if (dark <= (sigma > 0 ? 12 : 0)) ok++;
        }
        CHECK(ok >= 30, "after finishing the margin is not at the line's ends (%d of 31 sampled lines)", ok);
    }
    {   // NEVER A GUESS: each of these is left exactly as received
        std::vector<uint8_t> phased = paperChart(H, 0, 0);                      // margin already across the line's end
        const vibe::wefaxpaper::Found a = vibe::wefaxpaper::find(phased.data(), W, H, nullptr, 0);
        CHECK(!a.ok || a.phased, "a phased chart's margin (across the line's end) moved: seam %d", a.seam);
        std::vector<uint8_t> keep = phased; const wf::Result ra = wf::finishChart(phased.data(), W, H, nullptr, 7878100);
        CHECK(!ra.hasAl, "a phased no-bar chart was moved (via %s shift %d)", viaName(ra.via), ra.shift);
        std::vector<uint8_t> half = paperChart(H, roll, 0, 110, 1690, H / 2);   // blank only in the top half: a light patch
        const vibe::wefaxpaper::Found b = vibe::wefaxpaper::find(half.data(), W, H, nullptr, 0);
        CHECK(!b.ok, "a margin only half way down taken (held %.0f %%)", b.held * 100);
        std::vector<uint8_t> two = paperChart(H, roll, 0, 110, 1690, 1 << 30, 700);   // two equal white bands: which?
        const vibe::wefaxpaper::Found c = vibe::wefaxpaper::find(two.data(), W, H, nullptr, 0);
        CHECK(!c.ok, "two equal white bands: took one at %d (rival %d)", c.seam, c.rival);
        std::vector<uint8_t> edge = paperChart(H, roll, 0, 0, W - 1);           // edge-to-edge map: no margin
        const vibe::wefaxpaper::Found d = vibe::wefaxpaper::find(edge.data(), W, H, nullptr, 0);
        CHECK(!d.ok, "an edge-to-edge map: a margin found at %d len %d", d.seam, d.len);
        std::vector<uint8_t> noise((size_t)W * H);
        for (auto& v : noise) v = (uint8_t)std::max(0.0, std::min(255.0, 128 + 60 * gauss()));
        const vibe::wefaxpaper::Found e = vibe::wefaxpaper::find(noise.data(), W, H, nullptr, 0);
        CHECK(!e.ok, "pure noise: a margin found at %d", e.seam);
        std::vector<uint8_t> blank((size_t)W * H, 245);
        const vibe::wefaxpaper::Found g = vibe::wefaxpaper::find(blank.data(), W, H, nullptr, 0);
        CHECK(!g.ok, "a blank page: a margin found");
        std::vector<uint8_t> strip = weakChart(1200, 900, 72, 0, 0);           // a clean strip chart is the client's
        const wf::Result rs = wf::finishChart(strip.data(), W, 1200, nullptr, 0);
        CHECK(rs.via == wf::VIA_STRIP && !rs.paperTried, "a clean strip chart: via %s (paper tried %d)", viaName(rs.via), rs.paperTried);
        std::printf("   phased / half-page / two bands / edge-to-edge / noise / blank: none taken; a strip chart: the client's rule\n");
    }
    {   // the real charts (Stuart's RX888 gallery; ~/VibeSDR-test-audio). seam −1 = must be left exactly as received.
        struct Case { const char* dir; const char* f; double dial; int seam; const char* why; } cases[] = {
            // Pinneberg 7880 12-04 10:07 ICE CHART, saved split mid-map. The simultaneous 3855 copy scores it −727 px
            // (1809 − 727 = 1082); Stuart by hand: SHIFT ≈ +1100 (10-px keys). The 13882.5 copy: the same chart, ~10 px over.
            {"wefax-simulcast-2026-12/png", "20261204-100725-wefax-7878k1-bf93.png", 7878100, 1082, "ice chart 7880"},
            {"wefax-simulcast-2026-12/png", "20261204-100726-wefax-13880k6-054a.png", 13880600, 1072, "ice chart 13882.5"},
            // DDK North Sea SST 12-04 09:45, split mid-map on 7880 AND 3855 alike: both seamed in the white between the panels
            {"wefax-simulcast-2026-12/png", "20261204-094535-wefax-7878k1-5602.png", 7878100, 839, "North Sea SST 7880"},
            {"wefax-simulcast-2026-12/png", "20261204-094536-wefax-3853k1-2c59.png", 3853100, 839, "North Sea SST 3855"},
            // DDK surface analysis 12-01 12:38, split mid-map
            {"wefax-gallery-rx888-2026-12-02", "20261201-123843-wefax-7878k1-9f7b.png", 7878100, 1478, "surface analysis 7880"},
            // NEVER MOVED: DDK 12-02 10:50, its header gap at the line's end (phased) beside a 155 px white band just inside it;
            // Boston NMF 4235 / 6340.5 12-03, half the line no picture at all (a light REGION, not a margin); the 10:07 ice
            // chart's 3855 copy, its margin already across the line's end
            {"wefax-gallery-rx888-2026-12-02", "20261202-105005-wefax-7878k1-f779.png", 7878100, -1, "DDK phased by its header"},
            {"wefax-simulcast-2026-12/png", "20261203-080504-wefax-4233k1-f867.png", 4233100, -1, "Boston half-blank 4235"},
            {"wefax-simulcast-2026-12/png", "20261203-084505-wefax-6338k6-20e2.png", 6338600, -1, "Boston half-blank 6340.5"},
            {"wefax-simulcast-2026-12/png", "20261204-100725-wefax-3853k1-1d42.png", 3853100, -1, "ice chart 3855 (phased)"},
        };
        const char* home = std::getenv("HOME");
        int ran = 0;
        for (const Case& c : cases) {
            std::vector<uint8_t> file;
            if (!home || !readAll(std::string(home) + "/VibeSDR-test-audio/" + c.dir + "/" + c.f, file)) continue;
            int w = 0, h = 0; std::vector<uint8_t> rgb;
            if (!vibelrpt::burn::decodeRgb(std::string(file.begin(), file.end()), w, h, rgb).empty() || w != W) { CHECK(false, "%s unreadable", c.f); continue; }
            std::vector<uint8_t> g((size_t)w * h);
            for (size_t i = 0; i < g.size(); i++) g[i] = rgb[i * 3];
            const wf::Result r = wf::finishChart(g.data(), w, h, nullptr, c.dial);
            std::printf("   %-26s %s %dx%d: via %s moved %d shift %d (want %s%d) margin %d px\n", c.why, c.f, w, h, viaName(r.via), r.hasAl,
                        r.shift, c.seam < 0 ? "unmoved " : "", c.seam < 0 ? 0 : c.seam, r.paperLen);
            if (c.seam < 0) CHECK(!r.hasAl && r.via != wf::VIA_PAPER, "%s: moved %d via %s shift %d — must stay as received", c.why, r.hasAl, viaName(r.via), r.shift);
            else CHECK(r.via == wf::VIA_PAPER && std::abs(r.shift - c.seam) <= 8, "%s: via %s shift %d, want ~%d", c.why, viaName(r.via), r.shift, c.seam);
            ran++;
        }
        if (!ran) std::printf("   (the real charts are not on this machine — ~/VibeSDR-test-audio; that part NOT RUN)\n");
    }
}

// ── 2d. ★★★ 12-22 the weak-chart despeckle (despeckle — Stuart: "the right image on those look a lot better") ──
static void despeckleTest() {
    std::printf("── 2d. the weak-chart despeckle (noisy lines only) ──\n");
    const int W = 1809, H = 300;
    std::mt19937 rng(7);
    // a line chart: white paper, a 3-px vertical line and a 2-line horizontal stroke every 60 lines, diagonal fronts
    auto chart = [&](double noise, int paper, int ink) {
        std::vector<uint8_t> px((size_t)W * H);
        std::normal_distribution<double> nd(0.0, noise);
        for (int y = 0; y < H; y++) {
            double run = 0;
            for (int x = 0; x < W; x++) {
                const bool line = (x % 300) < 3 || (y % 60) < 2 || std::abs((x - 2 * y) % 400) < 3;
                if (x % 2 == 0) run = nd(rng);   // the demodulator's noise: short runs along the line
                const double v = (line ? ink : paper) + run;
                px[(size_t)y * W + x] = (uint8_t)std::lround(std::min(255.0, std::max(0.0, v)));
            }
        }
        return px;
    };
    auto levels = [&](const std::vector<uint8_t>& px, double& lo, double& hi) {
        uint32_t h[256] = {0}; for (uint8_t v : px) h[v]++; return vibe::wefaxfinish::crispLevels(h, lo, hi);
    };
    auto run = [&](const std::vector<uint8_t>& px, std::vector<uint8_t>& dst, std::vector<const uint8_t*>& outp, int& touched) {
        std::vector<const uint8_t*> al(H); for (int y = 0; y < H; y++) al[y] = px.data() + (size_t)y * W;
        double lo = 0, hi = 0; levels(px, lo, hi);
        dst.assign((size_t)W * H, 0); outp.assign(H, nullptr);
        vibe::wefaxfinish::despeckle(al.data(), H, W, lo, hi, dst.data(), outp.data());
        touched = 0; for (int y = 0; y < H; y++) if (outp[y] != al[y]) touched++;
    };
    std::vector<uint8_t> dst; std::vector<const uint8_t*> outp; int t = 0;
    const auto clean = chart(4.0, 245, 10);
    run(clean, dst, outp, t);
    CHECK(t == 0, "a clean chart: no line touched (%d)", t);
    const auto flat = chart(25.0, 140, 100);   // little ink→paper span (a picture, not a line chart)
    run(flat, dst, outp, t);
    CHECK(t == 0, "a chart with an ink→paper span under 100: no line touched (%d)", t);
    const auto weak = chart(110.0, 230, 10);   // ≈ the Athens 12-22 charts: line noise ≈ 0.15 of the span
    run(weak, dst, outp, t);
    CHECK(t > H * 8 / 10, "a weak chart: its noisy lines despeckled (%d of %d)", t, H);
    // speckle on the paper (pixels well away from any stroke reading dark) falls; the vertical stroke stays dark
    long sp0 = 0, sp1 = 0, n = 0; double ink0 = 0, ink1 = 0; int ni = 0;
    for (int y = 5; y < H - 5; y++) for (int x = 0; x < W; x++) {
        const bool near = (x % 300) < 6 || (x % 300) > 296 || (y % 60) < 4 || (y % 60) > 57 || std::abs((x - 2 * y) % 400) < 6;
        const uint8_t a = weak[(size_t)y * W + x], b = outp[y][x];
        if (!near) { n++; if (a < 128) sp0++; if (b < 128) sp1++; }
        if ((x % 300) == 1 && (y % 60) > 5 && (y % 60) < 55) { ink0 += a; ink1 += b; ni++; }
    }
    CHECK(sp1 * 2 < sp0, "dark speckle on the paper at least halved (%ld → %ld of %ld)", sp0, sp1, n);
    CHECK(ink1 / ni < 60, "the vertical line stays dark (mean %.0f → %.0f)", ink0 / ni, ink1 / ni);
}

int main() {
    double ms = 0;
    properties(ms);
    weakBar();
    paperMargin();
    despeckleTest();
    std::printf("── 3. cost ──\n   a 1809×1291 Northwood-like chart: %.0f ms (align + crisp, this machine)\n", ms);
    CHECK(ms < 5000, "cost %.0f ms", ms);
    const int pr = parity();
    std::printf("\ntest-wefax-finish: %d passed, %d failed%s\n", g_pass, g_fail, pr == 3 ? " (parity NOT RUN)" : "");
    if (g_fail) return 1;
    return pr == 3 ? 3 : 0;
}
