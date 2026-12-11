// test-tef-hump.cpp — the TEF DX Log's HUMP RULE (tef_hump.h, Stuart 12-11): a broad smooth noise hump is not stations.
// Synthetic cases, then the rig's own live log and band snapshot (12-11): every catch in the 78–82.5 / 65.8–70 MHz humps
// discarded, nothing in 87.5–108 MHz and nothing with a PS touched.
#include "tef_hump.h"
#include <cstdio>
#include <string>
#include <vector>

using namespace tefhump;
static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { ++fails; std::printf("  FAIL %s:%d  ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } \
                           else { std::printf("  ok   "); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

#include "test-tef-hump-data.inc"

/** A flat floor at `fl` dBf on `step` kHz from lo to hi, then a raised-cosine hump of `top` dB over `lo2`…`hi2`. */
static std::map<int, double> band(int lo, int hi, int step, double fl) {
    std::map<int, double> m; for (int k = lo; k <= hi; k += step) m[k] = fl; return m;
}
static void hump(std::map<int, double>& m, int lo, int hi, double top) {
    for (auto& kv : m) if (kv.first >= lo && kv.first <= hi) {
        const double x = (kv.first - lo) / double(hi - lo);
        kv.second += top * 0.5 * (1 - std::cos(2 * M_PI * x));
    }
}
/** A station: `pk` dBf at `khz`, falling ~12 dB a 100 kHz (its ±100 kHz footprint), over whatever is there. */
static void station(std::map<int, double>& m, int khz, double pk) {
    for (auto& kv : m) { const double d = std::abs(kv.first - khz) / 100.0; kv.second = std::max(kv.second, pk - 12 * d * d * 1.5); }
}

int main() {
    std::printf("synthetic\n");
    {   // a smooth 3 MHz hump 13 dB high on 50 kHz: every channel on top rejected
        auto m = band(76000, 87500, 50, 1.0); hump(m, 78500, 81500, 14);
        int rej = 0, tot = 0;
        for (const auto& kv : m) if (kv.second >= 10) { ++tot; if (judge(m, 50, kv.first, kv.second).reject()) ++rej; }
        CHECK(tot > 10 && rej == tot, "a smooth hump: %d of %d channels over 10 dBf rejected", rej, tot);
        // a glitch every 9 channels (the TEF's lone -5 dBf readings) does not break it
        auto g = m; int i = 0; for (auto& kv : g) if (++i % 9 == 0) kv.second = -5;
        rej = tot = 0;
        for (const auto& kv : g) if (kv.second >= 10) { ++tot; if (judge(g, 50, kv.first, kv.second).reject()) ++rej; }
        CHECK(tot > 10 && rej == tot, "…with a lone glitch every 9 channels: %d of %d rejected", rej, tot);
        // a real station ON the hump sticks out: kept
        auto s = m; station(s, 80000, 32);
        const Verdict v = judge(s, 50, 80000, s[80000]);
        CHECK(!v.reject(), "a 32 dBf station on top of it is kept");
        // its shoulders ±50 kHz (the station's own skirt, 27 dBf) stick out of the hump too — the spill rule's to judge
        CHECK(!judge(s, 50, 79950, s[79950]).reject(), "…and its 27 dBf shoulder is not called hump");
        // a weak one sticking out by only 3 dB: rejected (Stuart: "unless one signal really sticks out")
        auto w = m; w[80000] += 3;
        CHECK(judge(w, 50, 80000, w[80000]).reject(), "a 3 dB bump on the hump is rejected");
        w[80000] += 5;
        CHECK(!judge(w, 50, 80000, w[80000]).reject(), "an 8 dB spike on the hump is kept");
    }
    {   // ★★★ 12-11 18:30 the rig's 104.5–107.5 MHz cluster read smooth on the 100 kHz raster: never judged in 87.5–108
        auto m = band(87500, 108000, 100, 1.0); hump(m, 104500, 107500, 24);
        CHECK(!judge(m, 100, 106500, 25.2).onHump && !judge(m, 100, 106800, 16.3).onHump, "a smooth run in 87.5–108 MHz is never a hump");
        auto o = band(76000, 87500, 50, 1.0); hump(o, 78500, 81500, 14);
        CHECK(judge(o, 50, 80000, 14).reject(), "…the same run out of band is");
    }
    {   // ★★★ 12-11 18:19 the OIRT hump on the rig: a 3.5 dB jitter step, and a PAIR of lows once the catch is left out
        std::map<int, double> m;
        const double lv[] = { -9.1, 8.8, 9.6, 10.6, 9.9, 10.2, -2.5, 11.4, 11.4, 12.3, -2.1, 10.1, 13.6, 13.4, 12.1, 13.2, 11.3, 13.5,
                              14.4, 16.0, 17.2, 15.6, 16.2, 17.2, 0.5, 18.2, 0.2, 19.0, 20.8, 20.8, 0.7, 21.0, 21.0, 0.3, 19.4,
                              19.1, 19.7, 0.4, 18.6, 16.9, 17.3, -0.9, 17.3, 14.0, 16.9, 15.3, 14.8, 15.3, 13.0, 13.4, 13.4 };
        for (size_t i = 0; i < sizeof lv / sizeof *lv; ++i) m[65810 + 30 * (int)i] = lv[i];
        for (int k = 66900; k <= 69000; k += 30) if (!m.count(k)) m[k] = 9.0;   // the hump's far slope
        for (int k = 69030; k <= 74000; k += 30) m[k] = -0.5;                    // the quiet floor beyond
        CHECK(judge(m, 30, 65960, 10.2).reject() && judge(m, 30, 66050, 11.4).reject() && judge(m, 30, 66080, 12.3).reject(),
              "65.96 / 66.05 / 66.08 on the hump's jittery foot: discarded");
        CHECK(judge(m, 30, 66560, 18.2).reject(), "66.56 between two low readings: discarded");
    }
    {   // a dense main band of real stations (a saw): never a hump
        auto m = band(87500, 108000, 100, 1.0);
        const int st[] = { 88600, 88900, 89500, 90100, 90500, 90800, 91100, 91300, 92300, 92700, 93000, 93300, 93500, 93900, 94500 };
        double pk = 20; for (int k : st) { station(m, k, pk); pk = pk > 55 ? 20 : pk + 7; }
        int rej = 0; for (const auto& kv : m) if (kv.second >= 8 && judge(m, 100, kv.first, kv.second).reject()) ++rej;
        CHECK(rej == 0, "a band full of real stations: %d channels called a hump", rej);
        // a weak no-RDS one between two (Radio LaB 97.1 beside Smooth 97.2): not a hump
        auto l = band(87500, 108000, 100, 1.0); station(l, 96600, 65); station(l, 97200, 28); l[97100] = 7;
        CHECK(!judge(l, 100, 97100, 7).onHump, "Radio LaB 97.1 at 7 dBf beside Smooth: not on a hump");
    }
    {   // too few readings / a narrow bump: no verdict
        std::map<int, double> m = { { 80000, 15 }, { 80050, 15 }, { 80100, 15 } };
        CHECK(!judge(m, 50, 80050, 15).onHump, "three readings: no hump");
        auto n = band(76000, 87500, 50, 1.0); hump(n, 80000, 80300, 14);
        CHECK(!judge(n, 50, 80150, n[80150]).onHump, "a 300 kHz bump (one station's width) is not a hump");
    }

    {   // the lone low reading (never a floor: 45 dead channels were logged off floors learned from them, 12-11)
        CHECK(loneLow(-0.5, -5.8, -1.1), "-5.8 between -0.5 and -1.1 is the TEF's lone low reading");
        CHECK(!loneLow(-0.5, -2.0, 4.3), "-2.0 between -0.5 and 4.3 is an ordinary empty channel");
        CHECK(!loneLow(1.0, -2.0, 1.5), "3 dB under both: an ordinary dip, not a glitch");
    }
    std::printf("the rig's live log + snapshot (12-11 17:05 UTC)\n");
    int junk = 0, junkRej = 0, mainN = 0, mainRej = 0, psN = 0, psRej = 0;
    std::vector<std::string> kept;
    for (const auto& e : kLog) {
        const Snap* t = nullptr;
        for (const auto& s : kSnaps) if (e.khz >= s.lo && e.khz <= s.lo + (int)(s.lv.size() - 1) * s.step) t = &s;
        if (!t) continue;
        std::map<int, double> m;
        for (size_t i = 0; i < t->lv.size(); ++i) if (t->src[i] != '-') m[t->lo + (int)i * t->step] = t->lv[i];
        const Verdict v = judge(m, t->step, e.khz, e.level);
        const bool hasRds = std::string(e.pi) != "0000";
        if (e.ps) { ++psN; if (v.reject()) ++psRej; }
        // ★ the two humps of the rig's snapshot (and their skirts): nothing broadcasts there in the UK. Two stay: 68.15 (16.9 dBf, one
        //   sighting 29 h ago — it sticks 8 dB out of TODAY's hump there) and 77.50 (5.4 dBf, below the hump's foot: the weak path's)
        const bool humpZone = (e.khz >= 65810 && e.khz <= 70000) || (e.khz >= 77500 && e.khz <= 82500);
        if (humpZone) {
            ++junk; if (v.reject()) ++junkRej;
            else { char b[96]; std::snprintf(b, sizeof b, "%.2f %s %.1f dBf (%s)", e.khz / 1e3, e.pi, e.level, v.onHump ? "sticks out" : "not on a hump"); kept.push_back(b); }
        } else if (e.khz >= 87500) { ++mainN; if (v.reject()) ++mainRej; }
        (void)hasRds;
    }
    for (const auto& k : kept) std::printf("       kept on the humps: %s\n", k.c_str());
    CHECK(junk >= 160 && junkRej >= junk - 2, "the humps (65.8–70, 77.5–82.5 MHz): %d of %d entries discarded", junkRej, junk);
    CHECK(mainRej == 0, "87.5–108 MHz: %d of %d entries touched", mainRej, mainN);
    CHECK(psRej == 0, "entries with a PS: %d of %d touched", psRej, psN);
    {   // Stuart's screenshot: 80.000 MHz "UNIDENTIFIED", 14.7 dBf
        const Snap& x = kSnaps[2];
        std::map<int, double> m; for (size_t i = 0; i < x.lv.size(); ++i) m[x.lo + (int)i * x.step] = x.lv[i];
        const Verdict v = judge(m, x.step, 80000, 14.7);
        CHECK(v.reject(), "80.000 MHz at 14.7 dBf (Stuart's screenshot): %s", v.why().c_str());
    }
    std::printf(fails ? "FAILED (%d)\n" : "ALL PASS\n", fails);
    return fails ? 1 : 0;
}
