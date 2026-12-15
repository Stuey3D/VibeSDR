// test-radiospi.cpp — the RadioDNS SPI programme-schedule fall-back (radiospi.h): the ISO times and durations, the bearer
// paths and the PI file's URL, the parse of a REAL Global PI file (Radio X on D1 National, 2026-12-14, fetched from
// epg.musicradio.com and saved in test/fixtures/radiodns-spi), the programme on now, the local hand-over at the next
// programme's start, the oversize refusal, the image choice, and the cache's limits (one document a station a day, a miss
// remembered an hour, failures backing off 1 min doubling to 30 min).
//
// ★ No network: the transport and the clock are injected. Run from the repo root (scripts/run-tests.sh does).

#include "radiospi.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace vsradiospi;

static int fails = 0, passes = 0;
static void ck(bool ok, const std::string& what) {
    if (ok) ++passes; else ++fails;
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
}

static const int64_t kDay14 = 1797206400000LL;   // 2026-12-14T00:00:00Z
static const int64_t H = 3600000LL, M = 60000LL;
static const char* kFixture = "test/fixtures/radiodns-spi/radiox-dab-20261214_PI.xml";
static const char* kSarahText = "Radio X Chilled with Sarah Gosling \xE2\x80\x94 Sarah provides the perfect playlist to help you wind "
                                "down as Radio X offers up a chilled soundtrack.";
static const char* kSarahImg = "http://mediaweb.musicradio.com/ArtWork/SES/eece1a7a-278a-44bb-bfc9-583ddf7071dd";

static std::string readFile(const char* path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::stringstream ss; ss << f.rdbuf();
    return ss.str();
}

static void testTimes() {
    std::printf("times\n");
    ck(isoDurationMs("PT1H") == H && isoDurationMs("PT2H30M") == 150 * M && isoDurationMs("PT45M30S") == 45 * M + 30000,
       "durations PT1H / PT2H30M / PT45M30S");
    ck(isoDurationMs("P1D") == 24 * H && isoDurationMs("P1DT1H") == 25 * H, "P1D / P1DT1H");
    ck(isoDurationMs("") == 0 && isoDurationMs("PT") == 0 && isoDurationMs("1H") == 0 && isoDurationMs("PTxH") == 0, "unreadable → 0");
    ck(isoTimeMs("2026-12-14T00:00:00+00:00") == kDay14, "2026-12-14T00:00:00+00:00");
    ck(isoTimeMs("2026-12-14T00:00:00Z") == kDay14 && isoTimeMs("2026-12-14T00:00:00") == kDay14, "…Z, and no offset = UTC");
    ck(isoTimeMs("2026-12-14T01:00:00+01:00") == kDay14 && isoTimeMs("2026-12-13T19:00:00-05:00") == kDay14, "offsets applied");
    ck(isoTimeMs("2026-12-14T00:00:00.500Z") == kDay14 + 500, "fractional seconds");
    ck(isoTimeMs("") == -1 && isoTimeMs("yesterday") == -1 && isoTimeMs("2026-13-01T00:00:00Z") == -1, "unreadable → -1");
}

static void testPaths() {
    std::printf("paths\n");
    ck(pathFromFqdn("0.c4cd.c181.ce1.dab.radiodns.org") == "dab/ce1/c181/c4cd/0", "Radio X on D1 → dab/ce1/c181/c4cd/0");
    ck(pathFromFqdn("10490.c474.ce1.fm.radiodns.org") == "fm/ce1/c474/10490", "an FM name → fm/ce1/c474/10490");
    ck(fqdnFromPath("dab/ce1/c181/c4cd/0") == "0.c4cd.c181.ce1.dab.radiodns.org" && fqdnFromPath("fm/ce1/c474/10490") == "10490.c474.ce1.fm.radiodns.org",
       "…and back");
    ck(pathFromFqdn("evil.com").empty() && pathFromFqdn("0.c4cd.c181.ce1.dab.example.org").empty() && fqdnFromPath("dab/../x").empty(),
       "anything else → empty");
    ck(piUrl("http://epg.musicradio.com:80", "dab/ce1/c181/c4cd/0", kDay14 + 13 * H) ==
       "http://epg.musicradio.com:80/radiodns/spi/3.1/dab/ce1/c181/c4cd/0/20261214_PI.xml", "the PI file's URL for the UTC day");
    ck(piUrl("https://x/", "fm/ce1/c474/10490", kDay14 + 24 * H) == "https://x/radiodns/spi/3.1/fm/ce1/c474/10490/20261215_PI.xml",
       "the next day; no doubled slash");
    ck(piUrl("", "fm/ce1/c474/10490", kDay14).empty(), "no base → empty");
}

static void testParse() {
    std::printf("parse (the real Radio X file)\n");
    const std::string xml = readFile(kFixture);
    ck(!xml.empty(), std::string("fixture read: ") + kFixture);
    const auto list = parseSchedule(xml);
    ck(list.size() == 9, "9 programmes (" + std::to_string(list.size()) + ")");
    if (list.size() < 9) return;
    bool sorted = true;
    for (size_t i = 1; i < list.size(); ++i) if (list[i].startMs < list[i - 1].startMs) sorted = false;
    ck(sorted, "in time order");
    ck(list[0].startMs == kDay14 && list[0].stopMs == kDay14 + H, "the first: 00:00–01:00Z");
    ck(list[0].text == kSarahText, "★ NOW text = \"Title — description\" (the app's row): " + list[0].text);
    ck(list[0].img == kSarahImg, "★ ONE image, the 600 px slide — never the 2048 px square");
    ck(list[7].text.rfind("The Evening Show with Dan O'Connell", 0) == 0, "entities decoded (&#39;)");
    bool capped = true;
    for (const auto& p : list) if (p.text.size() > 200) capped = false;
    ck(capped, "every text ≤ 200 bytes");

    const Programme* p = progAt(list, kDay14 + 30 * M);
    ck(p && p->text == kSarahText, "00:30Z → Sarah Gosling");
    p = progAt(list, kDay14 + H);
    ck(p && p->text.rfind("Rich Walters", 0) == 0, "★ 01:00Z exactly → the hand-over to Rich Walters");
    p = progAt(list, kDay14 + H - 1);
    ck(p && p->text == kSarahText, "00:59:59.999 → still Sarah");
    ck(!progAt(list, kDay14 - 1) && !progAt(list, kDay14 + 25 * H), "before / after the schedule → nothing");

    std::string big = xml;
    big.resize(kMaxDoc + 1, ' ');
    ck(parseSchedule(big).empty(), "★ a document over 512 KB is refused");
}

static std::string prog(const std::string& inner) {
    return "<programme id=\"x\"><longName>Show</longName><location><time time=\"2026-12-14T00:00:00Z\" duration=\"PT1H\"/></location>"
           + inner + "</programme>";
}

static void testImages() {
    std::printf("image choice\n");
    auto img = [](const std::string& inner) { auto l = parseSchedule(prog(inner)); return l.empty() ? std::string("<none>") : l[0].img; };
    ck(img("<multimedia url=\"https://a/2048\" width=\"2048\"/><multimedia url=\"https://a/320\" width=\"320\"/>"
           "<multimedia url=\"https://a/600\" width=\"600\"/>") == "https://a/320", "the smallest ≥ 320 px wide");
    ck(img("<multimedia url=\"https://a/32\" width=\"32\"/><multimedia url=\"https://a/128\" width=\"128\"/>") == "https://a/128",
       "none ≥ 320 → the widest offered");
    ck(img("<multimedia url=\"javascript:alert(1)\" width=\"600\"/><multimedia url=\"https://a/b c\" width=\"400\"/>"
           "<multimedia url=\"http://ok/x\" width=\"1000\"/>") == "http://ok/x", "non-http(s) / spaced URLs skipped");
    ck(img("") == "", "no image → \"\" (the text alone still counts)");
    auto l = parseSchedule("<programme><longName><![CDATA[Rock & Roll]]></longName><mediaDescription><shortDescription>Rock &amp; "
                           "Roll</shortDescription></mediaDescription><location><time actualTime=\"2026-12-14T00:00:00Z\" "
                           "actualDuration=\"PT1H\" time=\"2026-12-14T05:00:00Z\" duration=\"PT9H\"/></location></programme>");
    ck(l.size() == 1 && l[0].text == "Rock & Roll", "CDATA + &amp;; a description equal to the name is not repeated");
    ck(l.size() == 1 && l[0].startMs == kDay14 && l[0].stopMs == kDay14 + H, "actualTime / actualDuration win over time / duration");
    ck(parseSchedule("<programme><longName>x</longName></programme>").empty(), "no time → skipped");
}

static void testCache() {
    std::printf("the cache (fake transport, fake clock)\n");
    const std::string xml = readFile(kFixture);
    int gets = 0, bases = 0;
    std::vector<std::string> urls;
    std::string baseAns = "http://epg.musicradio.com:80";
    bool baseTransient = false;
    int status = 200;
    Schedules sc([&](const std::string& url) {
        ++gets; urls.push_back(url);
        Fetched f; f.status = status;
        if (status == 200) f.body = url.find("20261214") != std::string::npos ? xml : std::string();
        if (status == 200 && f.body.empty()) f.status = 404;
        return f;
    }, [&](const std::string&, bool& transient) { ++bases; transient = baseTransient; return baseAns; });

    const std::string rx = "0.c4cd.c181.ce1.dab.radiodns.org";
    Programme p; int64_t next = 0; bool fetched = false;
    ck(sc.current(rx, kDay14 + 30 * M, p, next, &fetched) && fetched && p.text == kSarahText && p.img == kSarahImg,
       "★ first ask at 00:30Z: fetched, Sarah Gosling + her image");
    ck(gets == 1 && urls[0] == "http://epg.musicradio.com:80/radiodns/spi/3.1/dab/ce1/c181/c4cd/0/20261214_PI.xml",
       "ONE request, today's file (it covers now)");
    ck(next == kDay14 + H + 1000, "★ next look = the programme's end + 1 s (the hand-over), not a poll");
    ck(sc.current(rx, kDay14 + 45 * M, p, next, &fetched) && !fetched && gets == 1, "asked again at 00:45 → from the cache");
    ck(sc.current(rx, kDay14 + H + 1000, p, next, &fetched) && !fetched && p.text.rfind("Rich Walters", 0) == 0 && gets == 1,
       "★★ 01:00:01Z: the hand-over to Rich Walters is LOCAL — no request");
    ck(next == kDay14 + 2 * H + 1000, "…and the next wake is an hour on (his end is 3 h away; never later than an hour)");
    ck(sc.current(rx, kDay14 + 7 * H, p, next, &fetched) && fetched && gets == 2 && p.text.rfind("The Chris Moyles Show", 0) == 0,
       "a good schedule is re-read after 6 h (late changes)");
    // the schedule runs out (the 15th's file is a 404 here): one request a day per station at most, then a miss
    const int g0 = gets;
    ck(!sc.current(rx, kDay14 + 26 * H, p, next, &fetched) && fetched && sc.kindOf(rx) == "miss", "past the schedule, no next file → miss");
    // ★ 12-14 + the broadcaster's SI.xml, once (a miss looks for the station's tagline; this fake has none to give)
    ck(gets - g0 == 3, "…today's and the neighbouring day's file asked + SI.xml once for a tagline (3 requests, " + std::to_string(gets - g0) + ")");
    ck(next == kDay14 + 27 * H, "★ a miss is remembered for an hour");
    ck(!sc.current(rx, kDay14 + 26 * H + 30 * M, p, next, &fetched) && !fetched, "…not asked again inside it");

    // a station with no SPI service at all (no _radiospi / _radioepg): a one-hour miss, the DNS asked once
    baseAns = ""; bases = 0;
    const std::string bbc = "0.c238.ce15.ce1.dab.radiodns.org";
    ck(!sc.current(bbc, kDay14, p, next, &fetched) && fetched && sc.kindOf(bbc) == "miss" && next == kDay14 + H, "no SPI service → miss, 1 h");
    ck(!sc.current(bbc, kDay14 + 59 * M, p, next, &fetched) && !fetched && bases == 1, "…remembered: DNS asked once");
    // 404 / 401 (the BBC's PI files): a miss too
    baseAns = "https://bbc"; status = 401;
    const std::string r4 = "09360.c204.ce1.fm.radiodns.org";
    ck(!sc.current(r4, kDay14, p, next, &fetched) && sc.kindOf(r4) == "miss" && next == kDay14 + H, "401 → miss, an hour (nothing shown, fine)");

    // failures back off 1 min doubling to 30 min
    status = 0;
    const std::string cap = "10490.c474.ce1.fm.radiodns.org";
    int64_t t = kDay14;
    ck(!sc.current(cap, t, p, next, &fetched) && sc.kindOf(cap) == "fail" && next == t + M, "no answer → fail, retry in 1 min");
    ck(!sc.current(cap, t + 30000, p, next, &fetched) && !fetched, "…not before");
    t += M;
    ck(!sc.current(cap, t, p, next, &fetched) && fetched && next == t + 2 * M, "2nd failure → 2 min");
    t += 2 * M; sc.current(cap, t, p, next, &fetched); ck(next == t + 4 * M, "3rd → 4 min");
    for (int i = 0; i < 8; ++i) { t = next; sc.current(cap, t, p, next, &fetched); }
    ck(next == t + 30 * M, "★ …capped at 30 min");
    status = 503;
    const std::string busy = "09580.c999.ce1.fm.radiodns.org";
    ck(!sc.current(busy, kDay14, p, next, &fetched) && sc.kindOf(busy) == "fail" && next == kDay14 + M, "503 → a failure (back-off), not a miss");
    baseAns = ""; baseTransient = true;
    const std::string dnsDown = "0.c111.c181.ce1.dab.radiodns.org";
    ck(!sc.current(dnsDown, kDay14, p, next, &fetched) && sc.kindOf(dnsDown) == "fail", "DNS did not answer → a failure, not a miss");
    // a recovered station: the next success is a hit
    baseAns = "http://epg.musicradio.com:80"; baseTransient = false; status = 200;
    ck(sc.current(rx, kDay14 + 30 * M + 2 * 86400000LL, p, next, &fetched) == false, "(a day with no file → miss)");
    // oversize (the transport says 413): refused, a miss
    status = 413;
    const std::string huge = "0.c222.c181.ce1.dab.radiodns.org";
    ck(!sc.current(huge, kDay14, p, next, &fetched) && sc.kindOf(huge) == "miss", "★ 413 (over 512 KB, refused unread) → nothing, a miss");
    // the clamp: never sooner than 30 s
    status = 200;
    const std::string edge = "0.c4ce.c181.ce1.dab.radiodns.org";
    ck(sc.current(edge, kDay14 + H - 5000, p, next, &fetched) && next == kDay14 + H - 5000 + 30000, "a programme ending in 5 s → next look in 30 s (floor)");
}

// ★★ 12-14 THE TAGLINE (Bauer publishes SI.xml only — no PI files, no RadioVIS): a trimmed copy of the real
//    https://listenapi.planetradio.co.uk/radiodns/spi/3.1/SI.xml (KISS + KISS DANCE, with its <serviceProvider> block).
static void testTaglines() {
    const std::string si = readFile("test/fixtures/radiodns-spi/bauer-SI-trimmed.xml");
    ck(!si.empty(), "Bauer SI fixture read");
    ck(vsradiospi::bearerFromPath("dab/ce1/c181/c5c0/0") == "dab:ce1.c181.c5c0.0", "bearer from a DAB path");
    ck(vsradiospi::bearerFromPath("fm/ce1/c474/10490") == "fm:ce1.c474.10490", "bearer from an FM path");
    ck(vsradiospi::bearerFromPath("dab").empty(), "no bearer from a bad path");
    const auto t = vsradiospi::parseTaglines(si);
    ck(t.count("dab:ce1.c181.c5c0.0") && t.at("dab:ce1.c181.c5c0.0") == "The best vibes + energy.", "KISS on 11D: its tagline");
    ck(t.count("dab:ce1.c185.c483.0") && t.at("dab:ce1.c185.c483.0") == "The best vibes + energy.", "KISS's other bearer: the same tagline");
    ck(t.count("dab:ce1.c183.cdf3.0") && t.at("dab:ce1.c183.cdf3.0") == "Non-Stop Dance From KISS", "KISS DANCE: its own, not KISS's");
    ck(!t.count("dab:ce1.c181.c4cd.0"), "a station not in the file: nothing");
    ck(vsradiospi::parseTaglines(std::string(vsradiospi::kMaxSi + 1, ' ')).empty(), "an oversize SI.xml (> 4 MB): nothing");
    { std::string big = si; big.insert(big.find("<services>"), std::string(vsradiospi::kMaxDoc, ' '));
      ck(vsradiospi::parseTaglines(big).count("dab:ce1.c181.c5c0.0"), "★ a big broadcaster's SI.xml (> 512 KB) still read"); }

    int siAsks = 0, piAsks = 0;
    vsradiospi::Schedules sc(
        [&](const std::string& url) {
            vsradiospi::Fetched f;
            if (url.find("SI.xml") != std::string::npos) { siAsks++; f.status = 200; f.body = si; }
            else { piAsks++; f.status = 200; f.body = "<?xml version=\"1.0\"?><epg><schedule></schedule></epg>"; }   // Bauer's "PI": no programmes
            return f;
        },
        [](const std::string&, bool& transient) { transient = false; return std::string("https://listenapi.planetradio.co.uk"); });
    vsradiospi::Programme p; int64_t next = 0; bool fetched = false;
    const std::string kiss = "0.c5c0.c181.ce1.dab.radiodns.org";
    ck(sc.current(kiss, kDay14 + 23 * H, p, next, &fetched) && p.tagline && p.text == "The best vibes + energy." && p.img.empty(),
       "no schedule: KISS shows its tagline (no image)");
    ck(siAsks == 1, "SI.xml asked once");
    const std::string dance = "0.cdf3.c183.ce1.dab.radiodns.org";   // scids.SId.EId.gcc
    ck(sc.current(dance, kDay14 + 23 * H, p, next, &fetched) && p.text == "Non-Stop Dance From KISS", "a second Bauer station: its tagline");
    ck(siAsks == 1, "…from the SAME SI.xml (one per broadcaster, a day)");
    ck(!sc.current("0.c4cd.c181.ce1.dab.radiodns.org", kDay14 + 23 * H, p, next, &fetched), "a station with neither: nothing shown");
    ck(sc.current(kiss, kDay14 + 23 * H + 10 * M, p, next, &fetched) && !fetched && p.tagline, "inside the hour: from the cache, no request");
    (void)piAsks;
}

int main() {
    if (readFile(kFixture).empty()) { std::printf("fixture %s missing — run from the repo root\n", kFixture); return 3; }
    testTimes();
    testPaths();
    testParse();
    testImages();
    testCache();
    testTaglines();
    std::printf("\n%d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
