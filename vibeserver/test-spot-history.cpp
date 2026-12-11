// test-spot-history.cpp — 12-10 THE AMATEUR SPOTS TAB (vibe_spot_history.h, Stuart 12-10). What this pins:
//    · THE CLASSIFIER: every ft8 / rttyskim item is a spot summary card; a cw / psk item is one only when it is a
//      skimmer's or its title is a summary's ("CW 14:00–15:00 UTC · …", "PSK last 10 min · …") — a listener's decoded
//      TEXT run stays an ordinary item. Rows carry kSpotSum; gallery.json with none=kSpotSum (?nosum=1) leaves them out,
//      ALL and the cw key alike, and the kinds' "s" counts them; without it nothing changes (an older client).
//    · THE HISTORY: hourly cards only (never the standing last-10 cards), by UTC hour, band and mode label; spots summed,
//      countries the larger card's; the time range keeps the hour holding the cutoff; newest first.
//    · THE LIVE READOUT: the shared last-10 windows, every mode, spots a minute over 10 minutes, distinct countries per
//      mode and in all, lines older than the window ignored, a stale window = off.
//    · ★★ 12-11 THE BAND LEDGER (vibe_spot_ledger.h): a band-hour's line, each radio's bands line at its hour's close (fixed
//      order, every band set at any moment of the hour, one a radio an hour); the history's ledger hours = both radios'
//      bands ∪ the bands with figures (one 20 m for two radios: spots summed, countries the most one card heard, "ms" from
//      the ledger), a SILENT hour still a full list, a card the ledger never named added from its title (no "ms"), a
//      dropped card not offered, hours before the ledger from the cards alone, the open hour's bands from the radios now;
//      pruning with the gallery; LIVE by band — every band set to decode, zeros included, a stopped radio's list dropped.
#include "vibe_spot_history.h"

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace vibe;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }
static std::string tmpDir() {
    char t[256]; std::snprintf(t, sizeof t, "%s/spoth-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp");
    return mkdtemp(t) ? std::string(t) : std::string("/tmp");
}
static bool has(const std::string& s, const std::string& w) { return s.find(w) != std::string::npos; }
static size_t count(const std::string& s, const std::string& w) { size_t n = 0; for (size_t p = 0; (p = s.find(w, p)) != std::string::npos; p += w.size()) n++; return n; }

int main() {
    std::printf("classifier\n");
    ok(gallery::summaryTitle("FT8+WSPR 14:00\xe2\x80\x93" "15:00 UTC \xc2\xb7 222 spots \xc2\xb7 15 countries"), "an hourly title");
    ok(gallery::summaryTitle("CW last 10 min \xc2\xb7 9 spots"), "a standing title");
    ok(!gallery::summaryTitle("CW text \xc2\xb7 14.050 MHz CW"), "a text run's title is not one");
    ok(gallery::spotSummaryLine("ft8", "{}") && gallery::spotSummaryLine("rttyskim", "{}"), "ft8 / rttyskim: always");
    ok(gallery::spotSummaryLine("cw", "{\"d\":\"cwskim\",\"title\":\"x\"}"), "cw skimmer by decoder");
    ok(!gallery::spotSummaryLine("cw", "{\"d\":\"cw\",\"title\":\"CW text \xc2\xb7 14.050 MHz CW\"}"), "cw text run: not");
    ok(!gallery::spotSummaryLine("rtty", "{\"d\":\"rtty\",\"title\":\"RTTY 10:00\xe2\x80\x93" "11:00 UTC \xc2\xb7 3 spots\"}"), "weather RTTY never");

    const std::string dir = tmpDir();
    gallery::Store s; s.setDir(dir); s.setLimitBytes(50u << 20);
    const int64_t now = gallery::nowUtc(), h0 = now - (now % 3600) - 3600, h1 = h0 - 3600, old = h0 - 30 * 3600;
    auto card = [&](const char* kind, const char* dec, double hz, int64_t t, const std::string& title, const char* slot = "", bool partial = false) {
        gallery::Meta m; m.kind = kind; m.origin = "background"; m.decoder = dec; m.freqHz = hz; m.mode = "usb"; m.utc = t; m.title = title;
        m.slot = slot; m.partial = partial;
        return s.add(m, "txt", "x\n");
    };
    const std::string D = "\xe2\x80\x93", B = " \xc2\xb7 ";
    card("ft8", "ft8band", 14.074e6, h0, "FT8+FT4 10:00" + D + "11:00 UTC" + B + "100 spots" + B + "12 countries");
    card("ft8", "ft8band", 14.074e6, h0 + 60, "FT8+FT4 10:01" + D + "11:00 UTC" + B + "50 spots" + B + "20 countries", "", true);
    card("ft8", "ft8band", 7.074e6, h0, "FT8 10:00" + D + "11:00 UTC" + B + "30 spots" + B + "5 countries");
    card("ft8", "ft8band", 7.074e6, h1, "FT8 09:00" + D + "10:00 UTC" + B + "7 spots" + B + "1 country");
    card("ft8", "ft8band", 1.8422e6, old, "FT8+WSPR 01:00" + D + "02:00 UTC" + B + "9 spots" + B + "2 countries");
    card("ft8", "ft8band", 14.074e6, now - 60, "FT8 last 10 min" + B + "222 spots" + B + "15 countries", "last10-ft8-14074");
    card("cw", "cwskim", 14.03e6, h0, "CW 10:00" + D + "11:00 UTC" + B + "40 spots" + B + "33 calls" + B + "9 countries");
    card("rttyskim", "rttyskim", 14.08e6, h0, "RTTY 10:00" + D + "11:00 UTC" + B + "6 spots" + B + "3 countries");
    card("cw", "cw", 7.03e6, h0, "CW text" + B + "7.030 kHz CW");
    card("rtty", "rtty", 10.1e6, h0, "RTTY" + B + "DDH47 weather");

    std::printf("the list\n");
    using S = gallery::Store;
    const std::string all = s.listJson("", 100, 0), allNo = s.listJson("", 100, 0, "", 0, 0, S::kSpotSum);
    ok(count(all, "\"f\":\"") == 10, "without nosum: all 10 items, as before");
    ok(count(allNo, "\"f\":\"") == 2 && has(allNo, "CW text") && has(allNo, "DDH47"), "nosum: ALL keeps only the text runs");
    ok(has(allNo, "\"total\":2"), "nosum: ALL's total counts 2");
    const std::string cwNo = s.listJson("cw", 100, 0, "", 0, 0, S::kSpotSum);
    ok(count(cwNo, "\"f\":\"") == 1 && has(cwNo, "CW text"), "nosum: the cw key lists its text run only");
    ok(has(all, "\"ft8\":{\"n\":6,") && has(all, "\"s\":6}") && has(all, "\"cw\":{\"n\":2,") && has(all, "\"rtty\":{\"n\":1,\"b\":"), "kinds: s counts summaries");
    ok(!has(all.substr(all.find("\"rtty\":{")), "\"rtty\":{\"n\":1,\"b\":2,\"s\""), "weather RTTY has no s");

    std::printf("the history\n");
    const std::string hj = spothistory::historyJson(s, 0, now);
    ok(!has(hj, "\"s\":222"), "the standing last-10 card is not an hour");
    ok(has(hj, "\"b\":\"20m\",\"m\":\"FT8+FT4+CW+RTTY\",\"s\":196,\"c\":20,"), "12-11 ONE ROW A BAND-HOUR: every card's spots summed, modes joined busiest first, countries the most one card heard");
    ok(has(hj, "\"n\":4,\"p\":true"), "the band-hour's four cards counted, partial said");
    ok(count(hj.substr(hj.find("\"b\":\"20m\""), hj.find("\"n\":4") - hj.find("\"b\":\"20m\"")), "{\"f\":\"") == 4 && has(hj, "\"k\":\"cw\",\"s\":40}") && has(hj, "\"k\":\"rttyskim\",\"s\":6}"),
       "fs lists the band-hour's cards (kind + spots) so the tab can read their modes");
    ok(has(hj, "\"b\":\"40m\",\"m\":\"FT8\",\"s\":30,\"c\":5"), "40 m at h0");
    ok(has(hj, "\"b\":\"160m\",\"m\":\"FT8+WSPR\",\"s\":9"), "an older day kept");
    ok(!has(hj, "CW text") && !has(hj, "DDH47") && count(hj, "\"h\":") == 4, "text runs never in the history; 4 band-hours");
    ok(hj.find("\"h\":" + std::to_string(h0)) < hj.find("\"h\":" + std::to_string(h1)) && hj.find("\"h\":" + std::to_string(h1)) < hj.find("\"h\":" + std::to_string(old)), "newest hour first");
    const std::string h24 = spothistory::historyJson(s, 86400, now);
    ok(!has(h24, "160m") && has(h24, "\"since\":86400") && count(h24, "\"h\":") == 3, "24 H leaves the older day out");
    const std::string h1h = spothistory::historyJson(s, 3600, now);
    ok(has(h1h, "\"h\":" + std::to_string(h0)) || count(h1h, "\"h\":") == 0, "1 H: at most the hour holding the cutoff");

    std::printf("the band ledger (12-11)\n");
    {
        namespace L = spotledger;
        const std::string dir2 = tmpDir();
        gallery::Store s2; s2.setDir(dir2); s2.setLimitBytes(50u << 20);
        const int64_t hc = now - now % 3600, hA = hc - 2 * 3600, hB = hc - 3600, hC = hc - 3 * 3600;
        auto card2 = [&](double hz, int64_t t, const std::string& title, const char* kind = "ft8", const char* dec = "ft8band") {
            gallery::Meta m; m.kind = kind; m.origin = "background"; m.decoder = dec; m.freqHz = hz; m.mode = "usb"; m.utc = t; m.title = title;
            return s2.add(m, "txt", "x\n");
        };
        auto tap = [&](int64_t h, const char* band, const char* kind, long sp, long c, const std::string& f, std::vector<std::pair<std::string, long>> ms, bool part = false) {
            L::TapHour x; x.h = h; x.t = h; x.band = band; x.kind = kind; x.s = sp; x.c = c; x.f = f; x.o = "background"; x.hz = 14083700; x.partial = part; x.ms = ms;
            return L::recordTapHour(s2, x);
        };
        // hA: two radios on 20 m (both cards in the ledger), the CW skimmer on 20 m, 40 m, a card the ledger never named
        //     (a version before it), a ledger card the gallery has since dropped; radio A set to decode 160 80 40 20 10,
        //     radio B 20 15 6
        const std::string a20 = card2(14.0837e6, hA, "FT8+FT4 10:00" + D + "11:00 UTC" + B + "100 spots" + B + "12 countries");
        const std::string b20 = card2(14.0837e6, hA, "FT8 10:00" + D + "11:00 UTC" + B + "50 spots" + B + "20 countries");
        const std::string c20 = card2(14.03e6, hA, "CW 10:00" + D + "11:00 UTC" + B + "7 spots" + B + "3 countries", "cw", "cwskim");
        const std::string a40 = card2(7.0606e6, hA, "FT8 10:00" + D + "11:00 UTC" + B + "30 spots" + B + "5 countries");
        const std::string pre = card2(3.5768e6, hA, "FT8+WSPR 10:00" + D + "11:00 UTC" + B + "9 spots" + B + "2 countries");
        ok(tap(hA, "20m", "ft8", 100, 12, a20, { { "FT8", 70 }, { "FT4", 30 } }), "a band-hour written to the ledger");
        tap(hA, "20m", "ft8", 50, 20, b20, { { "FT8", 50 } }, true);
        tap(hA, "20m", "cw", 7, 3, c20, { { "CW", 7 } });
        tap(hA, "40m", "ft8", 30, 5, a40, { { "FT8", 30 } });
        tap(hA, "10m", "ft8", 3, 2, "20000101-000000-ft8-28074k0-dead.txt", { { "FT8", 3 } });
        ok(!tap(hA, "17m", "ft8", 0, 0, "", {}), "a stretch that heard nothing writes no figures line (its zero comes from the bands set)");
        card2(1.8422e6, hC, "FT8 10:00" + D + "11:00 UTC" + B + "4 spots" + B + "1 country");   // an hour before the ledger
        L::BandsClock ra, rb;
        ra.tick(s2, hA + 10, { "20m", "10m", "160m", "40m", "80m", "nonsense" }, "radioA");
        rb.tick(s2, hA + 12, { "15m", "20m", "6m" }, "radioB");
        rb.tick(s2, hA + 1800, { "15m", "20m", "6m", "12m" }, "radioB");      // ★ set for part of the hour: in its bands
        ra.tick(s2, hB + 2, { "160m", "80m", "40m", "20m", "10m" }, "radioA");  // hA closes for radio A
        rb.tick(s2, hB + 3, { "15m", "20m", "6m" }, "radioB");
        ra.tick(s2, hc + 2, { "160m", "80m", "40m", "20m", "10m" }, "radioA");  // hB (silent) closes
        rb.tick(s2, hc + 3, { "15m", "20m", "6m" }, "radioB");
        std::string led; { FILE* f = std::fopen((gallery::sharedday::stateDir(s2) + "/" + L::dayFile(hA)).c_str(), "rb"); char x[8192]; size_t k;
                           while (f && (k = std::fread(x, 1, sizeof x, f)) > 0) led.append(x, k); if (f) std::fclose(f); }
        ok(has(led, "{\"h\":" + std::to_string(hA) + ",\"cfg\":[\"160m\",\"80m\",\"40m\",\"20m\",\"10m\"],\"r\":\"radioA\"}"),
           "★ the hour's close writes radio A's bands, fixed order, unknown names dropped");
        ok(has(led, "{\"h\":" + std::to_string(hA) + ",\"cfg\":[\"20m\",\"15m\",\"12m\",\"6m\"],\"r\":\"radioB\"}"), "radio B's: every band set at any moment of the hour");
        ok(count(led, "\"cfg\"") == (L::dayFile(hA) == L::dayFile(hB) ? 4u : 2u), "one bands line an hour a radio — never one a tick");

        const std::string hj = spothistory::historyJson(s2, 0, now);
        const std::string hA_ = "{\"h\":" + std::to_string(hA) + ",\"bands\":[";
        ok(has(hj, hA_ + "\"160m\",\"80m\",\"40m\",\"20m\",\"15m\",\"12m\",\"10m\",\"6m\"]}"),
           "★ the hour's band list: both radios' bands (one 20 m), 2200m … 10m order, then 6 m — 80 m from the card the ledger never named");
        ok(has(hj, "{\"h\":" + std::to_string(hB) + ",\"bands\":[\"160m\",\"80m\",\"40m\",\"20m\",\"15m\",\"10m\",\"6m\"]}"),
           "★ a SILENT hour is still a full band list (every band 0)");
        ok(!has(hj, "{\"h\":" + std::to_string(hC) + ",\"bands\"") && has(hj, "\"h\":" + std::to_string(hC) + ",\"b\":\"160m\",\"m\":\"FT8\",\"s\":4"),
           "an hour before the ledger: its cards' rows, no band list (the page falls back)");
        ok(has(hj, "\"h\":" + std::to_string(hA) + ",\"b\":\"20m\",\"m\":\"FT8+FT4+CW\",\"s\":157,\"c\":20,"),
           "★ 20 m once: two radios' cards + the CW skimmer summed (157), countries the most one card heard (20)");
        const size_t r20 = hj.find("\"b\":\"20m\",\"m\":\"FT8+FT4+CW\"");
        ok(r20 != std::string::npos && hj.find("\"ms\":{\"FT8\":120,\"FT4\":30,\"CW\":7}", r20) < hj.find("}", hj.find("\"ms\"", r20) + 6) + 1,
           "★ its per-mode counts straight from the ledger: FT8 120 · FT4 30 · CW 7");
        ok(has(hj, "\"b\":\"20m\",\"m\":\"FT8+FT4+CW\",\"s\":157,\"c\":20,\"fs\":[{\"f\":\"" + a20 + "\""), "…and its cards to open");
        ok(has(hj, "\"b\":\"80m\",\"m\":\"FT8+WSPR\",\"s\":9,\"c\":2,\"fs\":[{\"f\":\"" + pre + "\",\"k\":\"ft8\",\"s\":9}],\"n\":1,"),
           "a card the ledger never named is added from its title — and has NO ms (the page reads the card)");
        ok(has(hj, "\"b\":\"10m\",\"m\":\"FT8\",\"s\":3,\"c\":2,\"fs\":[],\"ms\":{\"FT8\":3},\"n\":1,\"f\":\"\""),
           "a ledger card the gallery dropped: figures kept, nothing to open");
        { const size_t a = hj.find("\"h\":" + std::to_string(hA) + ",\"b\":\"80m\""), b4 = hj.find("\"h\":" + std::to_string(hA) + ",\"b\":\"40m\""),
                       b2 = hj.find("\"h\":" + std::to_string(hA) + ",\"b\":\"20m\""), b1 = hj.find("\"h\":" + std::to_string(hA) + ",\"b\":\"10m\"");
          ok(a < b4 && b4 < b2 && b2 < b1 && hj.find("\"h\":" + std::to_string(hA)) < hj.find("\"h\":" + std::to_string(hC)), "rows: newest hour first, inside it 80 → 40 → 20 → 10 m"); }
        // the hour still open: what the radios are set to decode NOW joins its list (its bands line comes when it closes)
        tap(hc, "40m", "ft8", 2, 1, "", { { "FT8", 2 } }, true);
        const std::string hj2 = spothistory::historyJson(s2, 0, now);
        ok(has(hj2, "{\"h\":" + std::to_string(hc) + ",\"bands\":[\"160m\",\"80m\",\"40m\",\"20m\",\"15m\",\"10m\",\"6m\"]}"), "the open hour: the bands set now (the .bands files)");
        const std::string h1 = spothistory::historyJson(s2, 1800, now);
        ok(!has(h1, "\"h\":" + std::to_string(hA)) && has(h1, "{\"h\":" + std::to_string(hc) + ","), "the time range applies to ledger hours too");
        // prune: the gallery holds nothing older than hC's day → older ledger days go, newer stay
        { const std::string old = gallery::sharedday::stateDir(s2) + "/" + L::dayFile(hC - 3 * 86400);
          FILE* f = std::fopen(old.c_str(), "wb"); std::fputs("{\"h\":1,\"cfg\":[]}\n", f); std::fclose(f);
          L::prune(s2, now);
          struct stat sb{};
          ok(::stat(old.c_str(), &sb) != 0, "★ a ledger day older than anything the gallery holds is removed");
          ok(::stat((gallery::sharedday::stateDir(s2) + "/" + L::dayFile(hA)).c_str(), &sb) == 0, "…the days it still reaches are kept"); }
        ok(L::dayOfName(L::dayFile(hA)) == hA - hA % 86400 && L::dayOfName("hours-2026x211.jsonl") < 0, "day file names");
        { const auto ms = L::modesOf("{\"h\":1,\"ms\":{\"FT8\":4922,\"FST4W-300\":1}}");
          ok(ms.size() == 2 && ms[0].first == "FT8" && ms[0].second == 4922 && ms[1].first == "FST4W-300", "the ms object read back"); }
        std::string c2 = "rm -rf '" + dir2 + "'"; if (std::system(c2.c_str())) {}
    }

    std::printf("live\n");
    const std::string sd = gallery::sharedday::stateDir(s);
    ::mkdir(sd.c_str(), 0755);
    auto line = [&](int64_t t, const char* mode, const char* call, const char* ctry) {
        return std::to_string((long long)t) + "\t1\t" + mode + "\t" + call + "\tIO91\t" + ctry + "\t100\t14074000\t0\n";
    };
    { FILE* f = std::fopen((sd + "/last10-ft8-14074.state").c_str(), "wb");
      std::string t; for (int i = 0; i < 30; i++) t += line(now - 30 - i, "FT8", "G1ABC", i % 3 ? "England" : "Germany");
      for (int i = 0; i < 10; i++) t += line(now - 40, "FT4", "F1ABC", "France");
      t += line(now - 3600, "FT8", "OLD", "Japan");   // older than the window
      std::fwrite(t.data(), 1, t.size(), f); std::fclose(f); }
    { FILE* f = std::fopen((sd + "/last10-rttyskim-14080.state").c_str(), "wb");
      std::string t; for (int i = 0; i < 5; i++) t += line(now - 100, "RTTY", "K1ABC", "United States");
      std::fwrite(t.data(), 1, t.size(), f); std::fclose(f); }
    const std::string lj = spothistory::liveJsonFromDir(sd, now);
    ok(has(lj, "\"on\":true") && has(lj, "\"windowMin\":10"), "on, 10-minute window");
    ok(has(lj, "\"total\":4.5,\"spots\":45"), "total 45 spots = 4.5/min (the old line left out)");
    ok(has(lj, "\"countries\":4,"), "4 distinct countries in all (Japan's line too old)");
    ok(has(lj, "\"FT8\":{\"perMin\":3.0,\"spots\":30,\"countries\":2}"), "FT8 3.0/min, 2 countries");
    ok(has(lj, "\"FT4\":{\"perMin\":1.0,\"spots\":10,\"countries\":1}") && has(lj, "\"RTTY\":{\"perMin\":0.5,\"spots\":5,\"countries\":1}"), "FT4 and RTTY");
    ok(has(lj, "\"bands\":[{\"b\":\"20m\",\"perMin\":4.5,\"spots\":45,\"countries\":4}]"), "12-11 by band too, from each spot's frequency (no bands set: only the band spots came in on)");
    { spotledger::BandsClock ra, rb;
      ra.tick(s, now, { "160m", "40m", "20m", "10m" }, "radioA"); rb.tick(s, now, { "20m", "6m" }, "radioB");
      const std::string lb = spothistory::liveJsonFromDir(sd, now);
      ok(has(lb, "\"bands\":[{\"b\":\"160m\",\"perMin\":0.0,\"spots\":0,\"countries\":0},{\"b\":\"40m\",\"perMin\":0.0,\"spots\":0,\"countries\":0},"
                 "{\"b\":\"20m\",\"perMin\":4.5,\"spots\":45,\"countries\":4},{\"b\":\"10m\",\"perMin\":0.0,\"spots\":0,\"countries\":0},"
                 "{\"b\":\"6m\",\"perMin\":0.0,\"spots\":0,\"countries\":0}]"),
         "★ LIVE shows every band the radios are set to decode, zeros included, in the hours' order (one 20 m for two radios)");
      ok(has(lb, "\"FT8\":{\"perMin\":3.0,\"spots\":30,\"countries\":2}"), "the per-mode figures stay (an older page reads them)");
      const std::string stale = spothistory::liveJsonFromDir(sd, now + 3600);
      ok(!has(stale, "\"b\":\"160m\""), "a radio that stopped writing its bands (stale file) is not in the list"); }
    const std::string later = spothistory::liveJsonFromDir(sd, now + 3 * 3600);
    ok(has(later, "\"on\":false") && has(later, "\"total\":0.0"), "hours later: off, nothing");
    ok(has(spothistory::liveJsonFromDir("", now), "\"on\":false"), "no gallery: off");

    std::string c = "rm -rf '" + dir + "'"; if (std::system(c.c_str())) {}
    std::printf("%s (%d failed)\n", fails ? "FAILED" : "ALL PASS", fails);
    return fails ? 1 : 0;
}
