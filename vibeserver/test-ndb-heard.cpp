// test-ndb-heard.cpp — THE NDB BEACONS HEARD for the AIR & SEA map (vibe_ndb_heard.h, GET /vibeserver/gallery/ndb-heard.json,
// V12 2026-12-12). The gallery's NDB day cards, read back with the writer's own parser, folded one row per beacon:
//   · an empty gallery answers an empty list (no rows, every count 0) — the map then draws no NDB layer (no dead key);
//   · a row the card marks "(unlikely: …)" is never placed — counted "doubted";
//   · a beacon not in the published list (no position) is never placed — counted "unplaced";
//   · two days' cards fold into one row: first heard the earliest, last the latest, best the best;
//   · the window (`from`) leaves out what was last heard before it; the ceiling trims with "shown" < "total";
//   · the clean-up's set-aside section is not read as beacons; the day slot parses (and nothing else does).
#include "vibe_ndb_heard.h"

#include <cstdio>
#include <string>

using namespace vibe;
static int fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", what.c_str()); if (!c) fails++; }
static bool has(const std::string& s, const std::string& n) { return s.find(n) != std::string::npos; }

static const char* kHead =
    "NDB heard log · 2026-12-11 (UTC)\nHeard by background decoding.\n\n3 beacons identified\n\n"
    "Each beacon, most recently heard first (last heard · first heard · ident · kHz · best SNR · distance · bearing · country · station):\n";

int main() {
    const int64_t d11 = ndbheard::daySlot("ndbsum-2026-12-11"), d12 = ndbheard::daySlot("ndbsum-2026-12-12");
    std::printf("day slots\n");
    ok(d11 == 20798 && d12 == d11 + 1, "ndbsum-2026-12-11 → day 20798, the 12th the next");
    ok(ndbheard::daySlot("ndbsum-2026-12-1") < 0 && ndbheard::daySlot("ndb10-2026-12-11") < 0 && ndbheard::daySlot("ndbsum-2026-13-01") < 0, "anything else is not a day card");

    std::printf("an empty gallery\n");
    {
        ndbheard::Fold f(0);
        const std::string j = ndbheard::toJson(f, d12 * 86400 + 3600, 0);
        ok(j == "{\"now\":" + std::to_string(d12 * 86400 + 3600) + ",\"since\":0,\"total\":0,\"shown\":0,\"unplaced\":0,\"doubted\":0,\"beacons\":[]}", "no beacons, every count 0: " + j);
        ok(ndbgal::parseCard("", d12).empty() && ndbgal::parseCard("NDB heard log\nno list here\n", d12).empty(), "a card with no list gives no rows");
    }

    const std::string card11 = std::string(kHead)
        + "22:51:05 · 07:08:54 · BHX · 406.000 kHz · 12 dB · 62 km · 285° WNW · GB · Birmingham\n"
        + "21:00:00 · 20:00:00 · OX · 367.500 kHz · 5 dB · 62 km · 210° SSW · GB · Oxford (unlikely: 3 repeats only)\n"
        + "20:00:00 · 19:00:00 · QZX · 399.000 kHz · 2 dB · - · - · - · (not in the published list)\n"
        + "\n" + ndbgal::kSetAsideHeading + "\n"
        + "18:00:00 · 17:00:00 · EEI · 400.000 kHz · 9 dB · - · - · - · (not in the published list)\n";
    const std::string card12 = std::string(kHead)
        + "01:10:00 · 00:05:00 · BHX · 406.001 kHz · 9 dB · 62 km · 285° WNW · GB · Birmingham\n"
        + "not a row at all\n";

    std::printf("one card: the unlikely row, the row without a position, the set-aside section\n");
    {
        const auto rows = ndbgal::parseCard(ndbheard::listOf(card11), d11);
        ok(rows.size() == 3, "three rows parsed (the set-aside EEI is not one): " + std::to_string(rows.size()));
        ndbheard::Fold f(0);
        f.add(rows);
        const std::string j = ndbheard::toJson(f, d12 * 86400, 0);
        std::printf("    %s\n", j.c_str());
        ok(has(j, "\"id\":\"BHX\"") && has(j, "\"name\":\"Birmingham\"") && has(j, "\"cc\":\"GB\"") && has(j, "\"khz\":406.000") && has(j, "\"best\":12") && has(j, "\"km\":62"), "BHX placed with its name, country, kHz, best, km");
        ok(!has(j, "\"id\":\"OX\""), "OX (unlikely) not drawn");
        ok(has(j, "\"doubted\":1"), "…counted as doubted");
        ok(!has(j, "\"id\":\"QZX\"") && has(j, "\"unplaced\":1"), "QZX (no position) not drawn, counted unplaced");
        ok(!has(j, "EEI"), "the set-aside section's EEI is nowhere");
        ok(has(j, "\"total\":1,\"shown\":1"), "total 1, shown 1");
        ok(has(j, "\"first\":" + std::to_string(d11 * 86400 + 7 * 3600 + 8 * 60 + 54)) && has(j, "\"last\":" + std::to_string(d11 * 86400 + 22 * 3600 + 51 * 60 + 5)), "first / last are the card's times on its day");
    }

    std::printf("two days fold into one row per beacon\n");
    {
        ndbheard::Fold f(0);
        f.add(ndbgal::parseCard(ndbheard::listOf(card12), d12));   // order must not matter
        f.add(ndbgal::parseCard(ndbheard::listOf(card11), d11));
        const auto v = f.beacons();
        size_t bhx = 0; const ndbheard::Beacon* b = nullptr;
        for (const auto& x : v) if (x.ident == "BHX") { bhx++; b = &x; }
        ok(bhx == 1, "BHX once (406.000 and 406.001 kHz are the same beacon)");
        ok(b && b->first == d11 * 86400 + 7 * 3600 + 8 * 60 + 54, "first heard: the 11th's");
        ok(b && b->last == d12 * 86400 + 3600 + 600, "last heard: the 12th's");
        ok(b && b->best == 12, "best: the 11th's 12 dB, not the 12th's 9");
    }

    std::printf("a doubted beacon heard cleanly on another day is drawn\n");
    {
        const std::string clean = std::string(kHead) + "02:00:00 · 01:00:00 · OX · 367.500 kHz · 8 dB · 62 km · 210° SSW · GB · Oxford\n";
        ndbheard::Fold f(0);
        f.add(ndbgal::parseCard(ndbheard::listOf(card11), d11));
        f.add(ndbgal::parseCard(clean, d12));
        const std::string j = ndbheard::toJson(f, d12 * 86400 + 7200, 0);
        ok(has(j, "\"id\":\"OX\"") && has(j, "\"doubted\":0"), "OX drawn, doubted 0");
    }

    std::printf("the window and the ceiling\n");
    {
        ndbheard::Fold f(d12 * 86400);   // since the start of the 12th
        f.add(ndbgal::parseCard(ndbheard::listOf(card11), d11));
        f.add(ndbgal::parseCard(ndbheard::listOf(card12), d12));
        const auto v = f.beacons();
        ok(v.size() == 1 && v[0].ident == "BHX" && v[0].first == d12 * 86400 + 300, "only the 12th's row in the window (QZX, OX left out)");
        ok(has(ndbheard::toJson(f, d12 * 86400 + 7200, 7200), "\"doubted\":0,"), "the 11th's doubt is outside the window too");
        const std::string many = std::string(kHead)
            + "03:00:00 · 01:00:00 · BHX · 406.000 kHz · 12 dB · 62 km · 285° WNW · GB · Birmingham\n"
            + "02:00:00 · 01:00:00 · OX · 367.500 kHz · 8 dB · 62 km · 210° SSW · GB · Oxford\n";
        ndbheard::Fold g(0);
        g.add(ndbgal::parseCard(many, d12));
        const std::string j = ndbheard::toJson(g, d12 * 86400 + 7200 * 2, 0, 1);
        ok(has(j, "\"total\":2,\"shown\":1") && has(j, "\"id\":\"BHX\"") && !has(j, "\"id\":\"OX\""), "a ceiling of 1: the newest shown, total 2 (\"1 of 2\")");
        ok(ndbheard::maxRows() >= 1024, "the box's ceiling is at least 1 024 rows");
    }

    std::printf("%s (%d failed)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
