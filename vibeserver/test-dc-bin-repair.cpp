// ★★ THE TUNER'S DC LINE OFF THE PICTURE, AND NOTHING ELSE (vibe_dc_bin_repair.h, b101 — Sloper's RSPdx, 12-03).
// A spectrum row as the engine makes it — a noise floor with carriers, and the DC line drawn through the engine's own
// Nuttall window (its main lobe computed here from the window, not assumed) — is repaired, and the test holds:
//   • every bin OUTSIDE the gap is bit-identical (memcmp), so whatever reads the row elsewhere — the auto-range included —
//     sees exactly what it saw;
//   • the gap covers the whole main lobe at the RSP's 2 MS/s and the line is gone (nothing in it above the floor's edges);
//   • it follows the AFC's capture shift, a zoom row's offset, and stops at a deep zoom's 1/32 of the row;
//   • a carrier beside the gap cannot lift the bridge; a DC outside the row writes nothing.
//   build: c++ -std=c++17 -I android/app/src/main/cpp -o /tmp/tdc vibeserver/test-dc-bin-repair.cpp && /tmp/tdc
#include "vibe_dc_bin_repair.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static int fails = 0, passes = 0;
static void ok(bool cond, const std::string& what) {
    if (cond) { ++passes; printf("   ok   %s\n", what.c_str()); }
    else      { ++fails;  printf("   FAIL %s\n", what.c_str()); }
}

static unsigned seed = 12345;
static double rnd() { seed = seed * 1664525u + 1013904223u; return seed / 4294967296.0; }

/** The Nuttall window's power response at an offset of k bins, relative to k = 0 (dB) — the window the engine uses
 *  (vibedsp nuttallWindow), evaluated as a DFT of the window itself. */
static double nuttallLobeDb(int n, int k) {
    const double a0 = 0.355768, a1 = 0.487396, a2 = 0.144232, a3 = 0.012604;
    double re = 0, im = 0, re0 = 0;
    for (int i = 0; i < n; i++) {
        const double t = 2.0 * M_PI * i / (n - 1);
        const double w = a0 - a1 * std::cos(t) + a2 * std::cos(2 * t) - a3 * std::cos(3 * t);
        re0 += w;
        re += w * std::cos(2.0 * M_PI * k * i / n); im -= w * std::sin(2.0 * M_PI * k * i / n);
    }
    return 10.0 * std::log10((re * re + im * im) / (re0 * re0) + 1e-30);
}

/** An engine row: a −110 dB floor (±3 dB), a carrier every 997 bins, and the DC line `lineDb` above the floor at bin
 *  `dcBin`, spread by the window's lobe. */
static std::vector<float> makeRow(int bins, int dcBin, double lineDb, const std::vector<double>& lobe) {
    std::vector<float> r(bins);
    for (int i = 0; i < bins; i++) {
        double p = std::pow(10.0, (-110.0 + (rnd() - 0.5) * 6.0) / 10.0);
        if (i % 997 == 0 && std::abs(i - dcBin) > 50) p += std::pow(10.0, -70.0 / 10.0);
        const int k = i - dcBin;
        if (std::abs(k) < (int)lobe.size()) p += std::pow(10.0, (-110.0 + lineDb + lobe[std::abs(k)]) / 10.0);
        r[i] = (float)(10.0 * std::log10(p));
    }
    return r;
}

static bool sameOutside(const std::vector<float>& a, const std::vector<float>& b, vibe::dcrepair::Gap g) {
    const int n = (int)a.size();
    if (g.lo > 0 && std::memcmp(a.data(), b.data(), sizeof(float) * g.lo) != 0) return false;
    if (g.hi < n - 1 && std::memcmp(a.data() + g.hi + 1, b.data() + g.hi + 1, sizeof(float) * (n - 1 - g.hi)) != 0) return false;
    return true;
}

int main() {
    using namespace vibe::dcrepair;
    const int N = 32768;                 // fftSizeForRate(2e6): the RSP's 2 MS/s
    const double binHz = 2e6 / N;        // 61 Hz
    std::vector<double> lobe;
    for (int k = 0; k < 12; k++) lobe.push_back(nuttallLobeDb(4096, k));
    int lobeBins = 0;
    for (int k = 0; k < 12; k++) if (lobe[k] > -60.0) lobeBins = k;
    printf("\nThe engine's window: the main lobe of a line 40 dB up reaches ±%d bins (%.1f / %.1f / %.1f / %.1f / %.1f dB)\n",
           lobeBins, lobe[0], lobe[1], lobe[2], lobe[3], lobe[4]);

    printf("\nThe RSP at 2 MS/s, the line on the physical centre\n");
    {
        auto row = makeRow(N, N / 2, 40.0, lobe);
        const auto before = row;
        const Gap g = repair(row.data(), N, binHz, 0.0);
        ok(!g.empty() && g.lo == N / 2 - 5 && g.hi == N / 2 + 5, "gap = bins/2 ± 5 (" + std::to_string(g.lo) + ".." + std::to_string(g.hi) + ")");
        ok(g.lo <= N / 2 - lobeBins && g.hi >= N / 2 + lobeBins, "the gap covers the window's main lobe (±" + std::to_string(lobeBins) + ")");
        ok(sameOutside(before, row, g), "every bin outside the gap bit-identical");
        float mx = -999, beforeMx = -999;
        for (int i = g.lo; i <= g.hi; i++) { mx = std::max(mx, row[i]); beforeMx = std::max(beforeMx, before[i]); }
        ok(beforeMx > -75.0, "before: the line stands " + std::to_string((int)(beforeMx + 110)) + " dB over the floor");
        ok(mx < -105.0, "after: nothing in the gap above the floor (" + std::to_string(mx) + " dB)");
        // the wire: 1024 bins of 32 engine bins each — how many could have changed?
        int wireChanged = 0;
        for (int w = 0; w < 1024; w++) {
            bool d = false;
            for (int i = w * 32; i < (w + 1) * 32; i++) if (row[i] != before[i]) d = true;
            wireChanged += d;
        }
        ok(wireChanged >= 1 && wireChanged <= 2, "at the wire's 1024 bins: " + std::to_string(wireChanged) + " bin(s) differ, the rest identical");
    }

    printf("\nThe AFC moved the capture by +120 Hz: the gap moves with it\n");
    {
        auto row = makeRow(N, N / 2 + 2, 40.0, lobe);
        const auto before = row;
        const Gap g = repair(row.data(), N, binHz, 120.0);
        ok(g.lo <= N / 2 + 2 - lobeBins && g.hi >= N / 2 + 2 + lobeBins, "the gap is round bin bins/2+2 (" + std::to_string(g.lo) + ".." + std::to_string(g.hi) + ")");
        ok(sameOutside(before, row, g), "every bin outside the gap bit-identical");
        float mx = -999; for (int i = g.lo; i <= g.hi; i++) mx = std::max(mx, row[i]);
        ok(mx < -105.0, "the line is gone");
    }

    printf("\nA carrier right beside the gap does not lift the bridge\n");
    {
        auto row = makeRow(N, N / 2, 40.0, lobe);
        const Gap g0 = gapFor(N, binHz, 0.0);
        row[g0.hi + 1] = -60.0f; row[g0.hi + 2] = -66.0f;       // a strong carrier on the right edge
        const auto before = row;
        const Gap g = repair(row.data(), N, binHz, 0.0);
        float mx = -999; for (int i = g.lo; i <= g.hi; i++) mx = std::max(mx, row[i]);
        ok(mx < -100.0, "bridge stays on the floor (" + std::to_string(mx) + " dB), not on the carrier");
        ok(sameOutside(before, row, g) && row[g.hi + 1] == -60.0f, "and the carrier itself is untouched");
    }

    printf("\nA zoom row: 1024 bins of 10 Hz, the DC 300 Hz right of its centre\n");
    {
        const int n = 1024; const double bh = 10.0;
        auto row = makeRow(n, n / 2 + 30, 40.0, lobe);
        const auto before = row;
        const Gap g = repair(row.data(), n, bh, 300.0);
        ok(g.lo == n / 2 + 30 - 15 && g.hi == n / 2 + 30 + 15, "gap = ±150 Hz = ±15 bins round bin " + std::to_string(n / 2 + 30));
        ok(sameOutside(before, row, g), "every bin outside the gap bit-identical");
    }
    printf("\nA deep zoom (1 Hz bins): the gap stops at a 32nd of the row\n");
    {
        const Gap g = gapFor(1024, 1.0, 0.0);
        ok(g.hi - g.lo + 1 == 2 * 32 + 1, "±32 bins, not ±150 (" + std::to_string(g.hi - g.lo + 1) + " bins)");
    }
    printf("\nThe DC outside the row writes nothing; at the row's edge it bridges from the inside\n");
    {
        auto row = makeRow(1024, 2000, 0.0, lobe);
        const auto before = row;
        const Gap g = repair(row.data(), 1024, 100.0, 60000.0);   // 600 bins right of centre: past the edge
        ok(g.empty() && std::memcmp(before.data(), row.data(), sizeof(float) * 1024) == 0, "DC off the row: empty gap, row byte-identical");
        auto edge = makeRow(1024, 1022, 40.0, lobe);
        const auto eb = edge;
        const Gap ge = repair(edge.data(), 1024, 100.0, (1022 - 512) * 100.0);
        float mx = -999; for (int i = ge.lo; i <= ge.hi; i++) mx = std::max(mx, edge[i]);
        ok(!ge.empty() && ge.hi == 1023 && mx < -105.0 && sameOutside(eb, edge, ge), "DC at the edge: clipped gap, flat from the inner side, line gone");
    }
    printf("\nDegenerate input is refused\n");
    {
        ok(gapFor(16, 61.0, 0.0).empty(), "a 16-bin row: nothing");
        ok(gapFor(N, 0.0, 0.0).empty(), "no bin width: nothing");
        ok(gapFor(N, binHz, NAN).empty(), "a NaN shift: nothing");
    }

    printf("\ndc-bin-repair: %d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
