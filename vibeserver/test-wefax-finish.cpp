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
static const char* viaName(int v) { return v == 1 ? "border" : v == 2 ? "strip" : v == 3 ? "margin" : v == 4 ? "bar" : "-"; }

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
    int decisionsSame = 0, worst = 0, barCases = 0; size_t pixDiff = 0, pixAll = 0; double msMax = 0;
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
    std::printf("   decisions identical on %d of %zu charts (+ %d the client could not align, the server's bar did); pixels: max |Δ| %d, %zu of %zu differ; slowest %.0f ms\n",
                decisionsSame, names.size(), barCases, worst, pixDiff, pixAll, msMax);
    CHECK(barCases <= 3, "the bar fallback ran on %d golden charts (expected only the rare one the client misses)", barCases);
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

int main() {
    double ms = 0;
    properties(ms);
    weakBar();
    std::printf("── 3. cost ──\n   a 1809×1291 Northwood-like chart: %.0f ms (align + crisp, this machine)\n", ms);
    CHECK(ms < 5000, "cost %.0f ms", ms);
    const int pr = parity();
    std::printf("\ntest-wefax-finish: %d passed, %d failed%s\n", g_pass, g_fail, pr == 3 ? " (parity NOT RUN)" : "");
    if (g_fail) return 1;
    return pr == 3 ? 3 : 0;
}
