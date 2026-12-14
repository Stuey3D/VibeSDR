// test-pskr-days.cpp — ★★ 12-14 PSK REPORTER "CLOSE OF PLAY" (vibe_pskr_days.h, Stuart 12-14). What this pins:
//    · the day = the LAST snapshot whose DATA time (the directory's round, else our fetch) is in that UTC day — the 23:30
//      round, not the 00:30 one; written in the first tick after 00:00; a day not over yet is never written
//    · the record: date, call, our fetch + data time, overall places + counts, every band's (fixed order), WSPR, PSK
//      Reporter's own totals ONLY when fetched before 00:00 and within 2 h of it, the bands reported (prompt writes only);
//      never No. 50's bars; "allKnown" from the all-bands row or a non-empty top50
//    · never a day twice — the same clock again, a second radio process, a restart; never a day with no snapshot
//    · BACKFILL: a server down over midnight writes, on start, every finished day the 49 h history still holds
//    · reporting off / gallery off: nothing; kept 400 days (older pruned), not swept with the gallery's items
//    · ranks-days.json: newest first, every day, a torn / foreign file skipped
#include "vibe_pskr_days.h"

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace vibe;
static int fails = 0, passes = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (c) passes++; else fails++; }
static std::string tmpDir(const char* tag) {
    char t[256]; std::snprintf(t, sizeof t, "%s/%s-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp", tag);
    return mkdtemp(t) ? std::string(t) : std::string();
}
static bool has(const std::string& s, const std::string& w) { return s.find(w) != std::string::npos; }
static std::string slurp(const std::string& p) {
    std::string o; FILE* f = std::fopen(p.c_str(), "rb"); if (!f) return o;
    char b[4096]; for (size_t n; (n = std::fread(b, 1, sizeof b, f)) > 0;) o.append(b, n); std::fclose(f); return o;
}
static void spit(const std::string& p, const std::string& s) { FILE* f = std::fopen(p.c_str(), "wb"); if (f) { std::fwrite(s.data(), 1, s.size(), f); std::fclose(f); } }
static bool exists(const std::string& p) { struct stat sb{}; return ::stat(p.c_str(), &sb) == 0; }

static const long D = 1'797'033'600;   // 2026-12-12 00:00 UTC
static std::string ans(long fetched, int allR, int allC, int b40) {
    return "{\"call\":\"G4ABC\",\"psk\":{\"fetched\":" + std::to_string(fetched) + ",\"window\":\"last 24 hours\",\"source\":\"PSK Reporter\","
           "\"bands\":{\"40m\":{\"reports\":" + std::to_string(b40) + ",\"reportsN\":9000,\"countries\":7,\"countriesN\":80},"
           "\"160m\":{\"countries\":3,\"countriesN\":40},\"2200m\":{\"reports\":1,\"reportsN\":120}},"
           "\"all\":{\"reports\":" + std::to_string(allR) + ",\"reportsN\":58000,\"countries\":" + std::to_string(allC) + ",\"countriesN\":156},"
           "\"top50\":{\"all\":{\"reports\":57000,\"countries\":150},\"20m\":{\"reports\":30000,\"countries\":90}}},"
           "\"wspr\":{\"fetched\":" + std::to_string(fetched) + ",\"bands\":{\"40m\":{\"rank\":3,\"n\":120}}}}";
}
static std::string histLine(long t, const std::string& body) { return std::to_string(t) + "\tG4ABC\t" + body + "\n"; }
static std::string statsLine(long fetched, long r, long c) {
    return std::to_string(fetched) + "\t" + std::to_string(r) + "\t-1\t" + std::to_string(c) + "\t-1\t" + std::to_string(fetched) + "\tG4ABC\t\n";
}

int main() {
    spotreport::Config cfg; cfg.on = true; cfg.call = "G4ABC"; cfg.grid = "IO91"; cfg.stats = true;

    std::printf("the close is the last snapshot of the day, written just after 00:00\n");
    {
        const std::string data = tmpDir("pskrd-data"), gal = tmpDir("pskrd-gal");
        spit(data + "/pskr-rank-history.txt",
             histLine(D + 21 * 3600 + 33 * 60, ans(D + 21 * 3600 + 1800, 52, 35, 14)) +
             histLine(D + 22 * 3600 + 34 * 60, ans(D + 22 * 3600 + 1800, 50, 33, 13)) +
             histLine(D + 23 * 3600 + 35 * 60, ans(D + 23 * 3600 + 1800, 49, 32, 12)));
        spit(data + "/pskr-own-24h.txt", statsLine(D + 23 * 3600 + 600, 58000, 156));
        long now = D + 86400 - 600;   // 23:50: the day is not over
        spotreport::Reporter rp; rp.setClock([&] { return now; }); rp.setDataDir(data); rp.configure(cfg);
        rp.setReportBands({ "40m", "160m", "2200m" });
        gallery::Store st; st.setDir(gal); st.setLimitBytes(50u << 20);
        pskrdays::DayClock clk;
        auto src = [&] { return rp.daySource(); };
        clk.tick(st, now, src);
        const std::string p = gal + "/.shared/" + pskrdays::fileName(D);
        ok(pskrdays::fileName(D) == "pskr-day-20261212.json", "the file is named for the UTC date");
        ok(!exists(p) && clk.written() == 0, "23:50: the day is not over — nothing written");
        now = D + 86400 + 4;
        clk.tick(st, now, src);
        ok(exists(p) && clk.written() == 1, "00:00:04: the day turned — written at once (not 10 min later)");
        const std::string r = slurp(p);
        std::printf("    %s", r.c_str());
        ok(has(r, "\"day\":" + std::to_string(D)) && has(r, "\"call\":\"G4ABC\""), "date + call");
        ok(has(r, "\"t\":" + std::to_string(D + 23 * 3600 + 35 * 60)) && has(r, "\"data\":" + std::to_string(D + 23 * 3600 + 1800)),
           "the 23:30 round (data time) and our 23:35 fetch");
        ok(has(r, "\"all\":{\"reports\":49,\"reportsN\":58000,\"countries\":32,\"countriesN\":156}"), "overall places + counts at the close (No. 49 / No. 32)");
        ok(has(r, "\"bands\":{\"2200m\":{\"reports\":1,\"reportsN\":120},\"160m\":{\"countries\":3,\"countriesN\":40},\"40m\":{\"reports\":12,"),
           "every band's places + counts, 2200 m first");
        ok(has(r, "\"wspr\":{\"40m\":{\"rank\":3,\"n\":120}}"), "WSPR band places");
        ok(has(r, "\"own\":{\"reports\":58000,\"countries\":156,\"fetched\":" + std::to_string(D + 23 * 3600 + 600) + "}"),
           "PSK Reporter's own totals as they stood (fetched 23:10)");
        ok(has(r, "\"rb\":[\"2200m\",\"160m\",\"40m\"]"), "the bands reported (written promptly)");
        ok(has(r, "\"psk\":1") && has(r, "\"allKnown\":1"), "the table and the all-bands row were known");
        ok(!has(r, "top50") && !has(r, "57000") && !has(r, "window") && !has(r, "source"), "lean: never No. 50's bars, nothing but our own figures");
        ok(r.size() < 700 && r.back() == '\n' && r.find('\n') == r.size() - 1, "one small line (" + std::to_string(r.size()) + " bytes)");

        // ★ never twice: the same clock later, a new day's fetch after 00:00, a second process, a restart
        spit(data + "/pskr-rank-history.txt", slurp(data + "/pskr-rank-history.txt") + histLine(D + 86400 + 33 * 60, ans(D + 86400 + 1800, 40, 30, 10)));
        now = D + 86400 + 3600;
        clk.tick(st, now, src);
        ok(slurp(p) == r && clk.written() == 1, "an hour on, with today's 00:30 round in the history: day 12 unchanged, today not written");
        spotreport::Reporter rp2; rp2.setClock([&] { return now; }); rp2.setDataDir(data); rp2.configure(cfg);
        pskrdays::DayClock clk2;
        clk2.tick(st, now, [&] { return rp2.daySource(); });
        ok(clk2.written() == 0 && slurp(p) == r, "a second radio process (or a restart): the day is there — not written again");
        int n = 0;
        if (DIR* dp = ::opendir((gal + "/.shared").c_str())) { while (dirent* e = ::readdir(dp)) if (pskrdays::dayOfName(e->d_name) >= 0) n++; ::closedir(dp); }
        ok(n == 1, "one record in all");
        ok(gallery::Store::sideBytes(gal) >= r.size(), "counted in the gallery's space (side bytes)");

        // ★ the list
        const std::string l = pskrdays::listJson(st);
        ok(l == "{\"days\":[" + r.substr(0, r.size() - 1) + "]}", "ranks-days.json: the record as saved");
    }

    std::printf("backfill: down over midnight — every finished day the history still holds, on start\n");
    {
        const std::string data = tmpDir("pskrd-data"), gal = tmpDir("pskrd-gal");
        // day 11: 20:30 + 23:30 rounds; day 12: 09:30 only (the server stopped at 10:00); day 13 (today): 04:30
        spit(data + "/pskr-rank-history.txt",
             histLine(D - 86400 + 20 * 3600 + 2000, ans(D - 86400 + 20 * 3600 + 1800, 60, 40, 20)) +
             histLine(D - 86400 + 23 * 3600 + 2000, ans(D - 86400 + 23 * 3600 + 1800, 55, 38, 18)) +
             histLine(D + 9 * 3600 + 2000, ans(D + 9 * 3600 + 1800, 51, 36, 15)) +
             histLine(D + 86400 + 4 * 3600 + 2000, ans(D + 86400 + 4 * 3600 + 1800, 47, 30, 11)));
        spit(data + "/pskr-own-24h.txt", statsLine(D + 86400 + 4 * 3600 + 900, 61000, 158));   // fetched today, after both closes
        long now = D + 86400 + 5 * 3600;
        spotreport::Reporter rp; rp.setClock([&] { return now; }); rp.setDataDir(data); rp.configure(cfg);
        rp.setReportBands({ "40m" });
        gallery::Store st; st.setDir(gal); st.setLimitBytes(50u << 20);
        pskrdays::DayClock clk;
        clk.tick(st, now, [&] { return rp.daySource(); });
        const std::string d11 = slurp(gal + "/.shared/" + pskrdays::fileName(D - 86400)), d12 = slurp(gal + "/.shared/" + pskrdays::fileName(D));
        ok(clk.written() == 2 && !d11.empty() && !d12.empty(), "days 11 and 12 written on start");
        ok(has(d11, "\"data\":" + std::to_string(D - 86400 + 23 * 3600 + 1800)) && has(d11, "\"reports\":55,"), "day 11 from its 23:30 round");
        ok(has(d12, "\"data\":" + std::to_string(D + 9 * 3600 + 1800)) && has(d12, "\"reports\":51,"), "day 12 from its last snapshot (09:30) — its time is kept, so the tab can say so");
        ok(!has(d11, "\"own\"") && !has(d12, "\"own\""), "PSK Reporter's own totals fetched AFTER a close are not that day's — left out");
        ok(!has(d11, "\"rb\"") && !has(d12, "\"rb\""), "a backfill hours later: today's report bands are not that day's — left out");
        ok(!exists(gal + "/.shared/" + pskrdays::fileName(D + 86400)), "today (not over) is not written");
        ok(!exists(gal + "/.shared/" + pskrdays::fileName(D - 2 * 86400)), "a day with no snapshot is never invented");
        const std::string l = pskrdays::listJson(st);
        ok(l.find("\"day\":" + std::to_string(D)) < l.find("\"day\":" + std::to_string(D - 86400)), "the list: newest first");
    }

    std::printf("the data time decides the day; own totals; overall unknown; off\n");
    {
        const std::string data = tmpDir("pskrd-data"), gal = tmpDir("pskrd-gal");
        // ★ the directory held its 23:30 round: our 00:35 fetch carries it (a different answer: WSPR changed) → still day 12's
        std::string late = ans(D + 23 * 3600 + 1800, 48, 31, 12);
        late.replace(late.find("\"n\":120"), 7, "\"n\":121");
        // ★ an answer with no all-bands row and an empty top50 (the directory's first round): overall NOT known
        const std::string noAll = "{\"call\":\"G4ABC\",\"psk\":{\"fetched\":" + std::to_string(D - 86400 + 22 * 3600) + ",\"bands\":{\"40m\":{\"reports\":9}},\"top50\":{}},\"wspr\":null}";
        spit(data + "/pskr-rank-history.txt",
             histLine(D - 86400 + 22 * 3600 + 60, noAll) +
             histLine(D + 23 * 3600 + 2000, ans(D + 23 * 3600 + 1800, 49, 32, 12)) + histLine(D + 86400 + 2100, late));
        spit(data + "/pskr-own-24h.txt", statsLine(D + 86400 - 3 * 3600, 50000, 150));   // 21:00: over 2 h before the close
        long now = D + 86400 + 3000;
        spotreport::Reporter rp; rp.setClock([&] { return now; }); rp.setDataDir(data); rp.configure(cfg);
        gallery::Store st; st.setDir(gal); st.setLimitBytes(50u << 20);
        pskrdays::DayClock clk;
        clk.tick(st, now, [&] { return rp.daySource(); });
        const std::string d12 = slurp(gal + "/.shared/" + pskrdays::fileName(D)), d11 = slurp(gal + "/.shared/" + pskrdays::fileName(D - 86400));
        ok(has(d12, "\"t\":" + std::to_string(D + 86400 + 2100)) && has(d12, "\"n\":121"), "a round fetched after 00:00 but made before it is that day's (the later fetch wins)");
        ok(!has(d12, "\"own\""), "own totals fetched over 2 h before the close: left out (not fresh)");
        ok(!has(d12, "\"rb\""), "no report bands said (an older radio process): none saved");
        ok(has(d11, "\"psk\":1") && !has(d11, "allKnown") && !has(d11, "\"all\"") && has(d11, "\"bands\":{\"40m\":{\"reports\":9}}") && !has(d11, "wspr"),
           "no all-bands row, empty top50: overall NOT known (not \"not in the top 50\"); WSPR null left out");

        // ★ off: nothing
        const std::string gal2 = tmpDir("pskrd-gal");
        gallery::Store st2; st2.setDir(gal2); st2.setLimitBytes(50u << 20);
        spotreport::Config offc = cfg; offc.on = false; rp.configure(offc);
        pskrdays::DayClock c2; c2.tick(st2, now, [&] { return rp.daySource(); });
        ok(c2.written() == 0 && !exists(gal2 + "/.shared/" + pskrdays::fileName(D)), "reporting off: no day closed");
        rp.configure(cfg);
        gallery::Store st3;   // no folder: the gallery is off
        pskrdays::DayClock c3; c3.tick(st3, now, [&] { return rp.daySource(); });
        ok(c3.written() == 0, "gallery off: nothing written");
        // ★ the clock looks every 10 min, at once on a day's turn
        pskrdays::DayClock c4; int asked = 0;
        auto counted = [&] { asked++; return rp.daySource(); };
        c4.tick(st2, now, counted); c4.tick(st2, now + 30, counted); c4.tick(st2, now + 599, counted);
        ok(asked == 1, "ticks every 2 s: the history is read once per 10 minutes");
        c4.tick(st2, now + 600, counted); ok(asked == 2, "…then again");
        c4.tick(st2, D + 2 * 86400 + 1, counted); ok(asked == 3, "…and at once when the UTC day turns");
    }

    std::printf("kept 400 days; the list skips what is not ours\n");
    {
        const std::string gal = tmpDir("pskrd-gal");
        gallery::Store st; st.setDir(gal); st.setLimitBytes(50u << 20);
        ::mkdir((gal + "/.shared").c_str(), 0755);
        const long now = D + 3600;
        const long old = D - 401 * 86400, keep = D - 399 * 86400;
        auto rec = [](long d) { return "{\"v\":1,\"day\":" + std::to_string(d) + ",\"call\":\"G4ABC\",\"t\":1,\"data\":1}\n"; };
        spit(gal + "/.shared/" + pskrdays::fileName(old), rec(old));
        spit(gal + "/.shared/" + pskrdays::fileName(keep), rec(keep));
        spit(gal + "/.shared/" + pskrdays::fileName(D - 86400), "{\"v\":1,\"day\":" + std::to_string(D - 86400));   // torn
        spit(gal + "/.shared/" + pskrdays::fileName(D - 2 * 86400), rec(D - 5 * 86400));                         // a name that is not its day
        spit(gal + "/.shared/hours-20261211.jsonl", "{\"h\":1}\n");
        pskrdays::prune(st, now);
        ok(!exists(gal + "/.shared/" + pskrdays::fileName(old)), "401 days old: pruned");
        ok(exists(gal + "/.shared/" + pskrdays::fileName(keep)), "399 days old: kept (over a year)");
        ok(exists(gal + "/.shared/hours-20261211.jsonl"), "the band ledger's files are not ours to prune");
        const std::string l = pskrdays::listJson(st);
        ok(l == "{\"days\":[" + rec(keep).substr(0, rec(keep).size() - 1) + "]}", "the list: a torn record and a misnamed one skipped");
        ok(pskrdays::dayOfName("pskr-day-20261212.json") == D && pskrdays::dayOfName("pskr-day-2026121x.json") < 0 &&
           pskrdays::dayOfName("pskr-day-20261212.json.tmp.5") < 0, "names → days");
    }

    std::printf("\n%d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
