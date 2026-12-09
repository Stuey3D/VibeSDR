// SPDX-License-Identifier: GPL-3.0-or-later
// ★★ 12-08 the TEF band snapshot (vibe_tef_band.h): the raster, scan readings and scanAt, a listener's settle + refresh +
//    smoothing, a scan taking a channel back, AM/off-raster/NaN refused, the JSON shape.
#include "vibe_tef_band.h"
#include <cmath>
#include <cstdio>
#include <cstring>
using namespace vibe::tefband;
static int fails = 0;
#define CHECK(c, m) do { if (!(c)) { std::printf("FAIL %s\n", m); ++fails; } else std::printf("ok   %s\n", m); } while (0)
int main() {
    CHECK(kN == 206, "206 channels 87.5-108");
    const Table m;
    CHECK(m.indexOf(87500) == 0 && m.indexOf(108000) == 205 && m.indexOf(96100) == 86, "raster index");
    CHECK(m.indexOf(96150) == -1 && m.indexOf(87400) == -1 && m.indexOf(108100) == -1 && m.indexOf(648) == -1, "off raster / AM refused");
    Table t;
    CHECK(!t.any() && t.json(100).find("null") != std::string::npos, "empty table");
    t.scan(96100, 42.5, 1000); t.scan(87500, 3.1, 990);
    CHECK(t.any() && t.scanAt == 1000, "scan sets scanAt to the newest");
    std::string j = t.json(1060);
    CHECK(j.find("\"scanAt\":1000") != std::string::npos, "json scanAt");
    CHECK(j.find("[3.1,null") != std::string::npos, "json lv first channels");
    CHECK(j.find("\"age\":[70,-1") != std::string::npos, "json ages");
    CHECK(j.find("\"src\":\"S-") != std::string::npos, "json src");
    // listener: nothing before 3 s on the channel
    CHECK(!t.listen(96100, 50, 10.0, 2000), "first reading does not count");
    CHECK(!t.listen(96100, 50, 12.0, 2002), "2 s in: not settled");
    CHECK(t.listen(96100, 50, 13.1, 2003), "3 s in: counted");
    CHECK(t.src[86] == kListener && std::fabs(t.dbf[86] - 50) < 1e-3, "listener reading stored");
    CHECK(t.scanAt == 1000, "a listener never freshens the scan time");
    CHECK(!t.listen(96100, 60, 14.0, 2004), "not again within 2 s");
    CHECK(t.listen(96100, 60, 15.2, 2005), "again after 2 s");
    CHECK(t.dbf[86] > 50 && t.dbf[86] < 60, "smoothed (EMA)");
    CHECK(!t.listen(96200, 30, 15.3, 2005), "a new channel starts its settle again");
    t.unhold();
    CHECK(!t.listen(96200, 30, 20.0, 2010), "unhold restarts the settle");
    CHECK(!t.listen(648, 30, 30.0, 2020), "AM ignored");
    t.scan(96100, 40, 3000);
    CHECK(t.src[86] == kScan && t.scanAt == 3000, "a later scan takes the channel back");
    CHECK(!t.listen(96100, NAN, 40, 1), "NaN ignored");
    {   // ★★ 12-08 a REAL epoch scanAt (10 digits) — the 48-byte header buffer cut ":[" off and broke the DX Log answer
        Table r; r.scan(96100, -12.5, 1796737804LL);
        const std::string rj = r.json(1796737900LL);
        CHECK(rj.find("\"scanAt\":1796737804,\"lv\":[") != std::string::npos, "real-epoch header intact");
        CHECK(rj.front() == '{' && rj.back() == '}' && rj.find("\"age\":[") != std::string::npos && rj.find("\"src\":\"") != std::string::npos, "real-epoch json whole");
        int sq = 0; for (char c : rj) { if (c == '[') ++sq; if (c == ']') --sq; }
        CHECK(sq == 0, "brackets balance");
    }
    {   // ★★ 12-08 built from the SAVED DX Log: seeds, and the every-channel file (the floor between stations)
        Table d;
        CHECK(d.seed(96100, 38.5, 5000) && d.src[86] == kScan && d.scanAt == 5000, "seed fills an empty channel");
        CHECK(!d.seed(96100, 20.0, 4000) && d.dbf[86] == 38.5f, "an OLDER seed never replaces a newer reading");
        CHECK(d.seed(96100, 30.0, 6000) && d.dbf[86] == 30.0f, "a newer seed does");
        CHECK(!d.seed(96150, 30, 7000) && !d.seed(96100, NAN, 8000) && !d.seed(96100, 30, 0), "off-raster / NaN / no time refused");
        const uint32_t c0 = d.changes;
        d.seed(98000, 10, 9000);
        CHECK(d.changes == c0, "a seed is not a new reading (nothing new to save)");
        Table sc; sc.scan(88000, 9.5, 1796737804LL); sc.scan(88100, 2.0, 1796737804LL);   // ★ an EMPTY channel's floor
        sc.listen(96100, 40, 0.0, 1796737900LL); sc.listen(96100, 40, 5.0, 1796737905LL);
        CHECK(sc.changes == 3, "scan + listener readings bump changes");
        const std::string f = sc.fileJson();
        Table back;
        CHECK(back.mergeFile(f) == 3, "file round trip: every kept channel back");
        CHECK(back.src[5] == kScan && std::fabs(back.dbf[6] - 2.0f) < 0.05f && back.at[6] == 1796737804LL, "the floor between stations survives");
        CHECK(back.src[86] == kListener && back.scanAt == 1796737804LL, "listener reading + scanAt survive");
        Table newer; newer.scan(88000, 25, 1796740000LL);
        newer.mergeFile(f);
        CHECK(std::fabs(newer.dbf[5] - 25.0f) < 0.05f && newer.src[6] == kScan, "merge by time: the newer live reading wins, the gaps fill");
        Table other;
        std::string bad = f; bad.replace(bad.find("\"step\":100"), 11, "\"step\":50 ");
        CHECK(other.mergeFile(bad) == 0 && !other.any(), "a file for another raster changes nothing");
        CHECK(other.mergeFile("not json") == 0 && other.mergeFile("") == 0, "junk changes nothing");
        CHECK(Table().fileJson().find("\"ch\":[]") != std::string::npos, "empty table → empty list");
    }
    {   // ★★ 12-09 one table per FM range: OIRT 30 kHz, extended 50 kHz, the main band
        Bands b;
        CHECK(b.t[0].n == 274 && b.t[1].n == 230 && b.t[2].n == 206, "OIRT 274 · ext 230 · main 206 channels");
        b.scan(65810, 8, 1796737804LL); b.scan(74000, 30, 1796737804LL); b.scan(86500, 22, 1796737804LL); b.scan(99700, 45, 1796737804LL);
        b.scan(75000, 50, 1796737804LL); b.scan(65820, 50, 1796737804LL);   // the gap between ranges, and off OIRT's grid
        CHECK(b.t[0].src[0] == kScan && b.t[0].src[273] == kScan && b.t[1].src[210] == kScan && b.t[2].src[122] == kScan,
              "each reading lands in its range's table");
        int set = 0; for (const auto& x : b.t) for (int i = 0; i < x.n; ++i) set += x.src[i] != kNone;
        CHECK(set == 4, "75.0 (between ranges) and 65.82 (off the 30 kHz grid) refused");
        const std::string j = b.json(1796737900LL);
        CHECK(j.rfind("{\"lo\":87500,", 0) == 0 && j.find("\"more\":[{\"lo\":65810,\"step\":30,") != std::string::npos
              && j.find("{\"lo\":76000,\"step\":50,") != std::string::npos && j.back() == '}', "page JSON: the main band + \"more\"");
        Bands back; back.mergeFile(b.fileJson());
        CHECK(back.t[0].src[273] == kScan && back.t[1].src[210] == kScan && back.t[2].src[122] == kScan,
              "the v2 file loads back into every range");
        Bands old; old.mergeFile(b.t[2].fileJson());
        CHECK(old.t[2].src[122] == kScan && !old.t[0].any(), "a v1 file (main band only) still loads");
        Bands main; main.scan(99700, 45, 1796737804LL);
        CHECK(main.json(1796737900LL).find("\"more\"") == std::string::npos, "no OIRT/ext readings → no \"more\"");
        Bands l; double mono = 100;
        for (int k = 0; k < 4; ++k, mono += 1.0) l.listen(70010, 20, mono, 1796737804LL);
        CHECK(l.t[0].src[140] == kListener && l.changes > 0, "a listener settled on OIRT 70.01 is kept");
    }
    std::printf("%s (%d failed)\n", fails ? "FAILED" : "ALL PASSED", fails);
    return fails ? 1 : 0;
}
