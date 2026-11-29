// test-community.cpp — V12 beta94 THE COMMUNITY MAP (vibe_community.h, docs/v12/COMMUNITY-MAP.md): what a server shares.
//   1. assemble(): the envelope, the layers in their order, an empty section skipped, a section that would pass the cap
//      DROPPED and named — so the answer is bounded by construction (NO OOM).
//   2. the aircraft: positioned only, no older than the age cap, newest first, at most kAircraftMax; their layers.
//   3. the aircraft JSON is /vibeserver/aircraft.json's own format, and 600 rows fit the cap.
//   4. NDB: the day card read back (vibe_ndb_gallery.h parseCard, the SAME reader the day log restores with), placed from
//      the published list; the community row carries NO distance or bearing (they would give the receiver away);
//      one per ident + frequency across two days' cards; age and row caps.
//   5. the cache: one build per TTL whoever asks; clear() forces the next.
//   6. the off answer.
// usage: scripts/run-tests.sh builds it with the NDB group's sources; writes the answer it built to $COMMUNITY_FIXTURE if
// set (the directory's map-page test reads the same shape).
#include "vibe_community.h"
#include "vibe_ndb_gallery.h"
#include "vibe_gzip.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

static int g_pass = 0, g_fail = 0;
#define CHECK(c, ...) do { if (c) ++g_pass; else { ++g_fail; std::printf("   FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

using namespace vibecommunity;

static size_t count(const std::string& s, const std::string& sub) { size_t n = 0; for (size_t p = s.find(sub); p != std::string::npos; p = s.find(sub, p + 1)) ++n; return n; }

static vibeavshare::Row plane(uint32_t icao, int64_t posMs, bool pos, int src = vibeavshare::kAdsb) {
    vibeavshare::Row w; w.used = true; w.icao = icao; w.srcMask = uint8_t(1u << src); w.srcMs[src] = posMs; w.lastMs = posMs; w.firstMs = posMs - 60000;
    w.flight = "BAW" + std::to_string(icao % 1000); w.count = 10;
    if (pos) { w.flags = 1 | 2 | 4 | 8; w.lat = 51.0 + (icao % 100) * 0.01; w.lon = -1.0 + (icao % 50) * 0.02; w.posMs = posMs; w.posSrc = src; w.altFt = 35000; w.trk = 90; w.gs = 440; }
    return w;
}

int main() {
    // ★ beta98-2 the ceilings follow the box's RAM (vibe_map_ceiling.h): these tests run as a 128 MB box; §busy-day below
    //   sets its own sizes
    ::setenv("VIBE_MAP_RAM_MB", "128", 1);
    const int64_t now = 1764072000;   // 2025-11-25 12:00:00 UTC
    const int64_t nowMs = now * 1000;

    std::printf("== 1. assemble: the envelope, the layer order, the cap\n");
    {
        std::vector<std::string> layers;
        const std::string j = assemble(now, { { "ndb", "{\"log\":[]}", { "ndb" } }, { "aircraft", "{\"aircraft\":[]}", { "hfdl", "adsb" } },
                                              { "empty", "", { "dsc" } } }, kMaxBytes, &layers);
        CHECK(j.rfind("{\"v\":2,\"on\":true,\"now\":1764072000,\"layers\":[\"adsb\",\"hfdl\",\"ndb\"]", 0) == 0, "envelope/order: %s", j.c_str());
        CHECK(layers.size() == 3 && layers[0] == "adsb" && layers[2] == "ndb", "layersOut in layerOrder");
        CHECK(j.find("\"empty\"") == std::string::npos && j.find("\"dsc\"") == std::string::npos, "an empty section is skipped, its layer not named");
        CHECK(j.find("\"dropped\"") == std::string::npos, "nothing dropped under the cap");
        const std::string big(5000, 'x');
        const std::string j2 = assemble(now, { { "aircraft", "{\"a\":1}", { "adsb" } }, { "ships", "\"" + big + "\"", { "ais" } },
                                               { "ndb", "{\"b\":2}", { "ndb" } } }, 2000, &layers);
        CHECK(j2.find("\"ships\":") == std::string::npos && j2.find("\"dropped\":[\"ships\"]") != std::string::npos, "an oversized section is dropped and named: %s", j2.c_str());
        CHECK(j2.find("\"ais\"") == std::string::npos && j2.find("\"ndb\":{\"b\":2}") != std::string::npos, "…its layer with it; the next still fits");
        CHECK(j2.size() <= 2000, "the answer is within the cap (%zu)", j2.size());
        // ★ many sections each near the cap: the total never passes it
        std::vector<Section> many;
        for (int i = 0; i < 20; i++) many.push_back({ "s" + std::to_string(i), "\"" + std::string(60000, 'y') + "\"", { "adsb" } });
        CHECK(assemble(now, many).size() <= maxBytes(), "20 × 60 KB sections stay within maxBytes() (%zu at 128 MB)", maxBytes());
    }

    std::printf("== 2. the aircraft to share\n");
    {
        std::vector<vibeavshare::Row> rows;
        rows.push_back(plane(0x400001, nowMs - 5000, true));                                    // now
        rows.push_back(plane(0x400002, nowMs - 2000, false));                                   // no position → out
        rows.push_back(plane(0x400003, nowMs - (kAircraftAgeSec + 10) * 1000, true));           // too old → out
        rows.push_back(plane(0x400004, nowMs - 1000, true, vibeavshare::kHfdl));                 // newest, HFDL
        rows.push_back(plane(0x400005, nowMs - 60000, true, vibeavshare::kVdl2));
        const auto out = aircraftRows(rows, nowMs);
        CHECK(out.size() == 3, "positioned and recent only (%zu)", out.size());
        CHECK(out.size() == 3 && out[0].icao == 0x400004 && out[1].icao == 0x400001 && out[2].icao == 0x400005, "newest position first");
        const auto l = aircraftLayers(out);
        CHECK(l.size() == 3 && l[0] == "adsb" && l[1] == "vdl2" && l[2] == "hfdl", "layers adsb vdl2 hfdl (no acars: none heard)");
        // ★★ beta96: a DATALINK position is held 30 min (faded on the map by its age); an ADS-B one still 5 min
        {
            std::vector<vibeavshare::Row> dl;
            dl.push_back(plane(0x600001, nowMs - 20 * 60000, true, vibeavshare::kVdl2));    // VDL2, 20 min → kept
            dl.push_back(plane(0x600002, nowMs - 29 * 60000, true, vibeavshare::kHfdl));    // HFDL, 29 min → kept
            dl.push_back(plane(0x600003, nowMs - 25 * 60000, true, vibeavshare::kAdsc));    // ADS-C, 25 min → kept
            dl.push_back(plane(0x600004, nowMs - 15 * 60000, true, vibeavshare::kAcars));   // ACARS, 15 min → kept
            dl.push_back(plane(0x600005, nowMs - 31 * 60000, true, vibeavshare::kHfdl));    // HFDL, 31 min → out
            dl.push_back(plane(0x600006, nowMs - 6 * 60000, true, vibeavshare::kAdsb));     // ADS-B, 6 min → out
            auto heardDl = plane(0x600007, nowMs - 10 * 60000, true, vibeavshare::kAdsb);  // heard on VDL2 too, but the
            heardDl.srcMask |= 1u << vibeavshare::kVdl2;                                    // POSITION is ADS-B's → 5 min → out
            dl.push_back(heardDl);
            auto unknown = plane(0x600008, nowMs - 10 * 60000, true, vibeavshare::kVdl2); unknown.posSrc = -1;   // unknown → ADS-B's 5 min
            dl.push_back(unknown);
            const auto o = aircraftRows(dl, nowMs);
            CHECK(o.size() == 4 && o[0].icao == 0x600004 && o[1].icao == 0x600001 && o[2].icao == 0x600003 && o[3].icao == 0x600002,
                  "datalink positions held 30 min, ADS-B 5 min, by the POSITION's source (%zu)", o.size());
            const std::string c = aircraftCompact(o, nowMs);
            CHECK(c.find("[\"600002\",") != std::string::npos && c.find(",1740,") != std::string::npos,
                  "the row carries its position age (29 min = 1740 s) for the map's fade: %.120s", c.c_str());
        }
        // ★★ beta96 THE GLYPH's INPUTS (Stuart 11-26: "the correct icon for the aircraft type"): field 11 "wake|letter|engines|m"
        //    from the aircraft data (the Cache's answer, here a stub); the type filled where the row has none; "" when unknown
        {
            std::vector<vibeavshare::Row> w3;
            w3.push_back(plane(0x400001, nowMs - 1000, true));                        // a 747 the data knows, the row no type
            w3.push_back(plane(0x400002, nowMs - 2000, true)); w3.back().type = "EC35"; // a helicopter, the row's own type
            w3.push_back(plane(0x400003, nowMs - 3000, true));                        // nothing known
            w3.push_back(plane(0x400004, nowMs - 4000, true));                        // a hostile answer: the separator stays out
            const vibeavshare::ExtraFn stub = [](const vibeavshare::Row& r, vibeavshare::Extra& ex) {
                if (r.icao == 0x400001) { ex.type = "B744"; ex.wtc = "H"; ex.species = "L"; ex.eng = "4J"; }
                if (r.icao == 0x400002) { ex.type = "XXXX"; ex.wtc = "L"; ex.species = "H"; ex.eng = "2T"; ex.mil = true; }
                if (r.icao == 0x400004) { ex.wtc = "|"; ex.species = "\""; ex.eng = "2J|x"; }
            };
            const std::string c = "[" + aircraftCompact(w3, nowMs, stub) + "]";
            CHECK(c.find("\"B744\",\"H|L|4J|\",") != std::string::npos, "the 747: the data's type and \"H|L|4J|\": %.200s", c.c_str());
            CHECK(c.find("\"EC35\",\"L|H|2T|m\",") != std::string::npos, "the helicopter: the ROW's type wins, military marked");
            { const size_t at = c.find("[\"400003\","), end = c.find(']', at);
              CHECK(at != std::string::npos && c.substr(at, end - at).find(",\"\",\"\",") != std::string::npos, "nothing known: an empty type and an empty what: %.80s", c.c_str() + at); }
            CHECK(c.find("\"||2J|\",") != std::string::npos, "a part never carries the separator or a quote");
            CHECK(aircraftCompact(w3, nowMs).find(",\"\",") != std::string::npos, "no extra (an older caller): the field is there, empty");
            // ★★ 11-28 fields 12 / 13: the position's source (a bit of the mask) and whether the track is derived
            { std::vector<vibeavshare::Row> w4(2, plane(0x400010, nowMs - 1000, true));
              w4[0].posSrc = vibeavshare::kAdsb;
              w4[1].icao = 0x400011; w4[1].posSrc = vibeavshare::kHfdl; w4[1].flags = uint8_t((w4[1].flags & ~4) | vibeavshare::kTrkDerived); w4[1].dTrk = 45;
              const std::string c4 = "[" + aircraftCompact(w4, nowMs) + "]";
              CHECK(c4.find(",\"\",1,0]") != std::string::npos, "an ADS-B row: field 12 = 1 (ADS-B), field 13 = 0 (reported or none): %.160s", c4.c_str());
              CHECK(c4.find("[\"400011\",") != std::string::npos && c4.find(",45,") != std::string::npos && c4.find(",\"\",8,1]") != std::string::npos,
                    "an HFDL row with a derived heading: track 45, field 12 = 8 (HFDL), field 13 = 1: %.200s", c4.c_str()); }
        }
        std::vector<vibeavshare::Row> lots;
        for (uint32_t i = 0; i < 1000; i++) lots.push_back(plane(0x500000 + i, nowMs - i * 100, true));
        CHECK(aircraftRows(lots, nowMs).size() == 1000, "★ beta98-2 the default ceiling is the table's own: all 1000 kept");
        const auto capped = aircraftRows(lots, nowMs, kAircraftMax);
        CHECK(capped.size() == kAircraftMax && capped.front().icao == 0x500000, "1000 asked for 600 → the newest 600");

        std::printf("== 3. the aircraft rows — compact, 600 within the cap\n");
        const std::string aj = "[" + aircraftCompact(capped, nowMs) + "]";
        CHECK(aj.rfind("[[\"500000\",", 0) == 0, "compact rows, the ICAO first: %.60s", aj.c_str());
        CHECK(count(aj, "],[") == 599, "600 rows");
        CHECK(aj.find("\"rx\"") == std::string::npos && aj.find("km") == std::string::npos, "nothing about the receiver");
        std::vector<std::string> layers;
        const std::string all = assemble(now, { { "a", aj, aircraftLayers(capped) } }, kMaxBytes, &layers);
        CHECK(all.find("\"dropped\"") == std::string::npos && all.size() < kMaxBytes, "600 aircraft fit (%zu bytes)", all.size());
        std::printf("   (600 aircraft = %zu bytes raw, %zu gzipped)\n", aj.size(), vibegz::gzip(aj).size());
    }

    std::printf("== 4. NDB — the day card, placed from the published list, no distance or bearing\n");
    {
        const char* dot = " \xc2\xb7 ";
        auto line = [&](const char* last, const char* first, const char* id, const char* khz, const char* snr, const char* km, const char* brg,
                        const char* cc, const char* st) {
            return std::string(last) + dot + first + dot + id + dot + khz + " kHz" + dot + snr + " dB" + dot + km + dot + brg + dot + cc + dot + st + "\n";
        };
        const std::string head = "NDB heard log \xc2\xb7 2025-11-25 (UTC)\nHeard by every radio on this server.\n\n3 beacons identified\n\n"
                                 "Each beacon, most recently heard first (last heard \xc2\xb7 first heard \xc2\xb7 ident \xc2\xb7 kHz \xc2\xb7 best SNR \xc2\xb7 distance \xc2\xb7 bearing \xc2\xb7 country \xc2\xb7 station):\n";
        const std::string today = head
            + line("11:40:12", "07:30:05", "WOD", "352.000", "26", "94 km", "181\xc2\xb0 S", "GB", "Woodley")
            + line("11:30:00", "08:00:00", "QQX", "399.000", "12", "-", "-", "-", "(not in the published list)")
            + "this line is not a beacon\n";
        const int64_t day = now / 86400;
        const auto c = vibe::ndbgal::parseCard(today, day);
        CHECK(c.size() == 2, "two beacon lines read (%zu)", c.size());
        CHECK(c.size() == 2 && c[0].ident == "WOD" && std::fabs(c[0].hz - 352000) < 1 && c[0].last == day * 86400 + 11 * 3600 + 40 * 60 + 12, "WOD 352 kHz at 11:40:12");
        CHECK(c.size() == 2 && std::fabs(c[0].lat - 51.4528) < 1e-3 && std::fabs(c[0].lon + 0.87889) < 1e-3, "WOD placed from the published list");
        CHECK(c.size() == 2 && !std::isfinite(c[1].lat), "an unlisted ident has no position");
        std::vector<NdbRow> rows;
        for (const auto& b : c) { NdbRow r; r.ident = b.ident; r.name = b.name; r.cc = b.cc; r.hz = b.hz; r.lat = b.lat; r.lon = b.lon; r.best = b.best; r.first = b.first; r.last = b.last; rows.push_back(r); }
        // yesterday's card names WOD again (older) and an old beacon past the day
        NdbRow y = rows[0]; y.last -= 86400; y.first -= 86400; rows.push_back(y);
        NdbRow old = rows[0]; old.ident = "OLD"; old.last = now - kNdbSinceSec - 60; rows.push_back(old);
        const std::string j = ndbRows(rows, now);
        CHECK(count(j, "[\"") == 1 && j.rfind("[\"WOD\",352000,51.4528,-0.8789,", 0) == 0, "one WOD row, no unplaced, no old: %s", j.c_str());
        CHECK(j.find("94") == std::string::npos && j.find("181") == std::string::npos, "no distance or bearing from the receiver");
        CHECK(j.find("\"Woodley\",\"GB\"]") != std::string::npos, "name and country");
        CHECK(ndbRows({}, now).empty(), "nothing → no section");
        std::vector<NdbRow> many;
        for (int i = 0; i < 1000; i++) { NdbRow r = rows[0]; r.ident = "B" + std::to_string(i); r.last = now - i; many.push_back(r); }
        CHECK(count(ndbRows(many, now, kNdbMax), "[\"") == kNdbMax, "capped at the asked 300");
        CHECK(count(ndbRows(many, now), "[\"") == 1000, "★ beta98-2 the default (the box's RAM share) keeps all 1000");
    }

    std::printf("== 5. the cache: one build per TTL\n");
    {
        Cache c;
        int n = 0;
        auto build = [&](std::vector<std::string>& l) { ++n; l = { "adsb" }; return std::string("{\"n\":") + std::to_string(n) + "}"; };
        const auto a = c.get(now, kCacheSec, build);
        const auto b = c.get(now + 10, kCacheSec, build);
        const auto d = c.get(now + 29, kCacheSec, build);
        CHECK(n == 1 && a.body == b.body && b.body == d.body && a.tag == d.tag, "three asks inside 30 s = one build");
        const auto e = c.get(now + 30, kCacheSec, build);
        CHECK(n == 2 && e.body == "{\"n\":2}" && e.tag != a.tag, "at 30 s, a fresh build with a fresh ETag");
        CHECK(c.get(now + 100, 600, build).body == e.body && n == 2, "a status read accepts 10 minutes");
        CHECK(e.layers.size() == 1 && e.layers[0] == "adsb", "the layers ride along");
        c.clear();
        c.get(now + 101, kCacheSec, build);
        CHECK(n == 3, "clear() → the next ask builds");
        CHECK(c.get(now - 1000, kCacheSec, build).body == "{\"n\":4}", "a clock that went back rebuilds rather than serving for ever");
    }

    std::printf("== 7. MeshCore nodes from the ISM gallery card — each network its own rows, a person rounded, no receiver line\n");
    {
        const char* dot = " \xc2\xb7 ";
        auto row = [&](std::vector<std::string> f) { std::string o; for (size_t i = 0; i < f.size(); i++) o += (i ? dot : "") + f[i]; return o + "\n"; };
        const std::string card = std::string("ISM nodes heard \xc2\xb7 868 \xc2\xb7 2025-11-25\nReceiver:     52.3456, -1.2345\n\nEach node, most recent first (last heard \xc2\xb7 first heard \xc2\xb7 times heard \xc2\xb7 heard by \xc2\xb7 network \xc2\xb7 type \xc2\xb7 name \xc2\xb7 id \xc2\xb7 position \xc2\xb7 hops \xc2\xb7 SNR dB \xc2\xb7 MHz):\n")
            + row({ "11:50:00", "08:00:00", "12\xc3\x97", "background", "MeshCore", "repeater", "Hilltop RPT", "a1b2c3d4", "52.12345, -1.54321", "0", "7.5", "869.525" })
            + row({ "11:40:00", "09:00:00", "3\xc3\x97", "live", "MeshCore", "companion", "Bob's phone", "ffee0011", "52.98765, -1.11111", "1", "2.0", "869.525" })
            + row({ "11:30:00", "09:00:00", "5\xc3\x97", "live", "Meshtastic", "router", "MT node", "!abcd", "51.5, -0.1", "0", "3.0", "869.525" })
            + "Acurite 5n1 weather sensor at 52.3, -1.2\n";
        const int64_t day = now / 86400;
        const auto nodes = meshNodesOfCard(card, day);
        CHECK(nodes.size() == 3, "two MeshCore nodes and the Meshtastic one; the sensor left out (%zu)", nodes.size());
        CHECK(nodes.size() == 3 && std::fabs(nodes[1].lat - 52.99) < 1e-9 && std::fabs(nodes[1].lon + 1.11) < 1e-9 && nodes[1].approx, "a companion (a person) rounded to 0.01°");
        CHECK(nodes.size() == 3 && std::fabs(nodes[0].lat - 52.12345) < 1e-9, "a repeater exact");
        const std::string j = meshRows(nodes, now);
        CHECK(count(j, "[\"") == 2 && j.find("52.3456") == std::string::npos && j.find("Receiver") == std::string::npos, "rows: no receiver position: %s", j.c_str());
        CHECK(j.find("MT node") == std::string::npos, "the MeshCore rows carry no Meshtastic node");
        const std::string jt = meshRows(nodes, now, "Meshtastic");
        CHECK(count(jt, "[\"") == 1 && jt.find("\"MT node\"") != std::string::npos && jt.find("Hilltop") == std::string::npos, "the Meshtastic rows: its node only: %s", jt.c_str());
        CHECK(jt.find(",0,0]") != std::string::npos, "a Meshtastic row: approx 0, precision 0 (full / not said): %s", jt.c_str());
        CHECK(meshRows(nodes, now + 2 * 86400).empty(), "older than the 24 h window → nothing");
    }
    std::printf("== 7b. beta98 Meshtastic precision, the 1000 cap, infrastructure first, honest totals\n");
    {
        const char* dot = " \xc2\xb7 ";
        auto row = [&](std::vector<std::string> f) { std::string o; for (size_t i = 0; i < f.size(); i++) o += (i ? dot : "") + f[i]; return o + "\n"; };
        const std::string head = "Each node, most recent first (last heard \xc2\xb7 first heard \xc2\xb7 times heard \xc2\xb7 heard by \xc2\xb7 network \xc2\xb7 type \xc2\xb7 name \xc2\xb7 id \xc2\xb7 position \xc2\xb7 hops \xc2\xb7 SNR dB \xc2\xb7 MHz):\n";
        const std::string card = head
            + row({ "11:50:00", "08:00:00", "4\xc3\x97", "live", "Meshtastic", "repeater", "Coarse RTR", "!0c0ffee0", "52.240123, -0.895456", "0", "3.0", "869.525" })
            + row({ "11:49:00", "08:00:00", "2\xc3\x97", "live", "Meshtastic", "companion", "Pocket", "!12345678", "52.25, -0.90 approx", "1", "1.0", "869.525" })
            + row({ "11:48:00", "08:00:00", "2\xc3\x97", "live", "Meshtastic", "repeater", "Exact RTR", "!0e0e0e0e", "52.300000, -0.700000", "0", "1.0", "869.525" })
            + "\nRoutes heard (id \xc2\xb7 relays):\nabcd \xc2\xb7 5a 9f\n"
            + "\nPosition precision (id \xc2\xb7 bits):\n!0c0ffee0 \xc2\xb7 13\n!12345678 \xc2\xb7 99\n";
        const auto nodes = meshNodesOfCard(card, now / 86400);
        CHECK(nodes.size() == 3, "three Meshtastic nodes (%zu)", nodes.size());
        const MeshNode* coarse = nullptr; for (const auto& n : nodes) if (n.node == "!0c0ffee0") coarse = &n;
        CHECK(coarse && coarse->prec == 13 && coarse->approx && std::fabs(coarse->lat - 52.24) < 1e-9 && std::fabs(coarse->lon + 0.90) < 1e-9,
              "★ a node that keeps its position coarse (13 bits): approximate, rounded to 0.01°, its bits kept");
        const std::string jt = meshRows(nodes, now, "Meshtastic");
        CHECK(jt.find("\"!0c0ffee0\",\"Coarse RTR\",\"repeater\",52.2400,-0.9000,") != std::string::npos && jt.find(",1,13]") != std::string::npos,
              "its row: rounded, approx 1, precision 13: %s", jt.c_str());
        CHECK(jt.find("\"Exact RTR\",\"repeater\",52.3000,-0.7000,") != std::string::npos, "a full-precision repeater exact");
        CHECK(jt.find(",99]") == std::string::npos, "a nonsense precision (99) is ignored");

        // ★★ the cap: 1200 MeshCore nodes, 200 repeaters among them all OLDER than the companions — trimmed to 1000 the
        //    repeaters are all kept (fixed infrastructure first), the total says 1200
        std::vector<MeshNode> many;
        for (int i = 0; i < 1200; ++i) {
            MeshNode n; n.net = "MeshCore"; n.node = "k" + std::to_string(i); n.name = "N" + std::to_string(i);
            n.type = i < 200 ? "repeater" : i < 210 ? "room server" : "companion"; n.lat = 51 + i * 1e-3; n.lon = -1; n.count = 1;
            n.last = i < 210 ? now - 80000 + i : now - 1000 + i % 900;
            many.push_back(n);
        }
        size_t total = 0;
        const std::string jm = meshRows(many, now, "MeshCore", kMeshMax, kMeshSinceSec, &total);
        // ★★★ beta98-2 (Stuart 11-29: "the 400 limit removed … any limits like that on any map need to be removed"): no small
        //     row cap — 1200 nodes all go; only the section's BYTES bound it, and then "tot" says "N of M"
        CHECK(kMeshMax >= 20000 && total == 1200 && count(jm, "[\"") == 1200, "1200 nodes → all 1200 rows, total 1200 (%zu rows, total %zu)", count(jm, "[\""), total);
        CHECK(count(jm, "\"repeater\"") == 200 && count(jm, "\"room server\"") == 10, "every repeater and room server kept though they are the oldest");
        CHECK(jm.rfind("[\"k", 0) == 0 && jm.find("\"repeater\"") < jm.find("\"companion\""), "infrastructure first in the rows");
        CHECK(jm.size() <= kMeshBytes, "within the section's byte cap (%zu)", jm.size());
        // the byte cap: 1000 worst-case rows (names of 40 quote marks) stop at kMeshBytes, counted honestly
        std::vector<MeshNode> fat;
        for (int i = 0; i < 4000; ++i) { MeshNode n; n.net = "MeshCore"; n.node = "0123456789abcde" + std::to_string(i % 10); n.node += std::to_string(i);
                                         n.name = std::string(40, '"'); n.type = "room server"; n.lat = -45.1234; n.lon = -123.1234; n.count = 123456; n.last = now - i; fat.push_back(n); }
        size_t ft = 0;
        const std::string jf = meshRows(fat, now, "MeshCore", kMeshMax, kMeshSinceSec, &ft);
        CHECK(jf.size() <= kMeshBytes && ft == 4000 && count(jf, "[\"") < 4000, "4000 worst-case rows stop within %zu bytes (%zu), total 4000 said", kMeshBytes, jf.size());

        // ★★ assemble: each section's total in "tot"; ships / aircraft the same pattern
        std::vector<std::string> layers;
        Section sm { "m", "[" + jm + "]", { "mesh" }, 1200 }, ss { "s", "[[1]]", { "ais" }, 412 }, sn { "b", "[[\"X\"]]", { "ndb" } };
        const std::string a = assemble(now, { sm, ss, sn }, kMaxBytes, &layers);
        CHECK(a.find(",\"tot\":{\"m\":1200,\"s\":412}") != std::string::npos, "tot: {m:1200, s:412}; an uncounted section absent");
        Section mt { "mt", "[" + jt + "]", { "meshtastic" }, 3 };
        const std::string a2 = assemble(now, { sm, mt }, kMaxBytes, &layers);
        CHECK(layers.size() == 2 && layers[0] == "mesh" && layers[1] == "meshtastic", "the meshtastic layer after mesh");
        CHECK(sectionsOfLayer("meshtastic").size() == 1 && sectionsOfLayer("meshtastic")[0] == "mt" && sectionTtl("mt") == 30, "meshtastic → section mt, live 30 s");
        CHECK(layerAllowed("meshtastic", [](const char* m) { return std::string(m) == "ism"; }) == false
              && layerAllowed("meshtastic", [](const char*) { return false; }), "ISM blocked → no Meshtastic, as MeshCore");
        CHECK(offSet("meshtastic").count("meshtastic") == 1, "the owner can leave Meshtastic out");
        (void)a2;
    }

    std::printf("== 7e. beta98 over the 640 KB cap: TRIM the largest first, drop whole only by priority, never silently\n");
    {
        auto rowsOf = [](int n, size_t pad, const char* tag) { std::string o = "["; for (int i = 0; i < n; ++i) o += (i ? "," : "") + std::string("[\"") + tag + std::to_string(i) + "\",\"" + std::string(pad, 'x') + "\",[1,2]]"; return o + "]"; };
        CHECK(topRows("[[1,\"a,]\",[2]],[3],4,\"x\"]").size() == 4 && topRows("{\"a\":[1]}").empty() && topRows("[]").empty(), "topRows: elements, strings and nesting respected");
        // three sections: a big mesh (1000 × ~120 B), ships (500 × ~110 B), a small NDB — capped at 100 KB
        std::vector<std::string> layers;
        const Section m { "m", rowsOf(1000, 100, "k"), { "mesh" }, 1200 }, s { "s", rowsOf(500, 90, "s"), { "ais" } }, b { "b", rowsOf(10, 20, "b"), { "ndb" } };
        const std::string j = assemble(now, { m, s, b }, 100 * 1024, &layers);
        CHECK(j.size() <= 100 * 1024 && utf8Valid(j), "within the cap (%zu)", j.size());
        CHECK(j.find("\"dropped\"") == std::string::npos && layers.size() == 3, "nothing dropped: every section still there (%s)", j.substr(j.size() - 80).c_str());
        const size_t pm = j.find("\"m\":["), ps = j.find("\"s\":["), pb = j.find("\"b\":[");
        CHECK(pm != std::string::npos && ps != std::string::npos && pb != std::string::npos, "m, s and b all present");
        CHECK(count(j, "\"b") >= 10, "the small section untouched");
        CHECK(j.find("\"k0\"") != std::string::npos && j.find("\"k999\"") == std::string::npos, "the big one trimmed from its END (its first rows — the kept order — stay)");
        CHECK(j.find(",\"tot\":{\"m\":1200,\"s\":500}") != std::string::npos, "tot: the mesh's real 1200, the ships' 500 (trimmed: its count added)");
        // a section that cannot be trimmed (an object) and too big: dropped by priority (nm before a), named
        const Section nm { "nm", "{\"areas\":[" + std::string(80000, ' ') + "]}", { "navtex" } }, a { "a", rowsOf(30, 50, "a"), { "adsb" } };
        const std::string j2 = assemble(now, { a, nm }, 60 * 1024, &layers);
        CHECK(j2.find("\"dropped\":[\"nm\"]") != std::string::npos && j2.find("\"a\":[") != std::string::npos && j2.size() <= 60 * 1024, "the forecasts (an object) go, named; the aircraft stay");
        // trimming floor: kTrimKeepRows, then whole sections by rank
        const std::string j3 = assemble(now, { Section{ "p", rowsOf(100, 400, "p"), { "aprs" } }, Section{ "a", rowsOf(100, 400, "a"), { "adsb" } } }, 12 * 1024, &layers);
        CHECK(j3.size() <= 12 * 1024 && j3.find("\"dropped\":[\"p\"]") != std::string::npos && j3.find("\"a\":[") != std::string::npos, "both at their floor and still over: APRS goes before the aircraft (%zu)", j3.size());
    }

    std::printf("== 7c. beta98 UTF-8: every cut on a code point, every answer valid\n");
    {
        const std::string dotc = "\xc2\xb7";
        CHECK(utf8Prefix("ab" + dotc + "cd", 3) == "ab" && utf8Prefix("ab" + dotc + "cd", 4) == "ab" + dotc, "utf8Prefix never splits ·");
        CHECK(utf8Prefix("\xe2\x80\x9cxy", 2).empty() && utf8Prefix("\xf0\x9f\x93\xa1!", 4) == "\xf0\x9f\x93\xa1", "3- and 4-byte characters whole or not at all");
        const std::string torn = "J3E telephony \xc2\xb7 10\xc2\xb0" "14'N 107\xc2\xb0" "01'E \xc2";   // ★ the Pi 500's DSC title (11-29)
        CHECK(!utf8Valid(torn) && utf8Valid(utf8Scrub(torn)) && utf8Scrub(torn) == torn.substr(0, torn.size() - 1), "the torn tail is left out");
        CHECK(utf8Valid(jsonEsc(torn)) && utf8Valid(jsonEsc("a\xff" "b\xed\xa0\x80" "c")), "jsonEsc's output is valid UTF-8 (a stray byte, a surrogate)");
        const std::string a = assemble(now, { { "d", "[[1,2,3,1,\"" + torn + "\",\"f.txt\"]]", { "dsc" } } });
        CHECK(utf8Valid(a) && a.find("107\xc2\xb0" "01'E \",\"f.txt\"") != std::string::npos, "a section built from an older index line leaves valid: %s", a.c_str());
        // the gallery's own index writer (the source of the torn title)
        const std::string t120 = std::string(118, 'x') + dotc + "y";
        CHECK(vibe::gallery::printable(t120, 120).size() == 120 && utf8Valid(vibe::gallery::printable(t120, 120)), "printable: · that fits is kept");
        CHECK(vibe::gallery::printable(t120, 119) == std::string(118, 'x'), "printable: · that would pass the cap is left out whole");
        CHECK(vibe::gallery::printable("\xe2\x80\x9cquote\xe2\x80\x9d", 2).empty() && vibe::gallery::printable("ab\x01" + dotc, 4) == "ab" + dotc,
              "printable: a 3-byte character past the cap, control characters still dropped");
        // aircraft keys / names cut then escaped
        vibeavshare::Row w = plane(0, nowMs, true); w.icao = 0; w.reg = "G-\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9"; w.flight = "\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9";
        CHECK(utf8Valid(aircraftCompact({ w }, nowMs)), "an aircraft row with long accented fields is valid UTF-8");
    }

    std::printf("== 7d. beta98 totals of the other capped readers\n");
    {
        size_t t = 0;
        const std::string rows = "[\"S1\",1,100],[\"S2\",1,300],[\"S1\",1,200],[\"S3\",1,50]";
        CHECK(rowsDedupe(rows, 0, 2, 2, &t) == "[\"S2\",1,300],[\"S1\",1,200]" && t == 3, "rowsDedupe: 2 shown of 3 keys (%zu)", t);
        std::vector<NdbRow> nd;
        for (int i = 0; i < 400; ++i) { NdbRow x; x.ident = "N" + std::to_string(i); x.hz = 300000 + i * 1000; x.lat = 51; x.lon = 0; x.last = now - i; nd.push_back(x); }
        size_t nt = 0;
        const std::string nr = ndbRows(nd, now, kNdbMax, kNdbSinceSec, &nt);
        CHECK(count(nr, "[\"") == kNdbMax && nt == 400, "ndbRows: %zu of 400 (total %zu)", count(nr, "[\""), nt);
        std::vector<vibeavshare::Row> ac;
        for (uint32_t i = 0; i < 700; ++i) ac.push_back(plane(0x400000 + i, nowMs - i * 10, true));
        size_t at = 0;
        CHECK(aircraftRows(ac, nowMs, kAircraftMax, kAircraftAgeSec, kAircraftDatalinkAgeSec, &at).size() == kAircraftMax && at == 700, "aircraftRows: 600 of 700");
        std::vector<NavMsg> lots;
        for (int i = 0; i < 400; i++) { NavMsg x; x.id = "GA" + std::to_string(i % 100); x.khz = i; x.last = now - i; x.file = "f"; lots.push_back(x); }
        size_t xt = 0;
        navMsgRows(lots, kNavMsgMax, kNavMsgBytes, &xt);
        CHECK(xt == 400, "navMsgRows: total 400");
        CHECK(kShipsMax == 500, "ships 500");
    }

    std::printf("== 8. NAVTEX messages: one per id, the cleanest copy, a title, bounded\n");
    {
        std::vector<NavMsg> cs;
        auto copy = [&](const char* f, int64_t t, const std::string& text) { NavMsg m; m.file = f; m.first = m.last = t; m.khz = 518; m.text = text; m.id = navMsgId(text); m.lost = navLost(text); cs.push_back(m); };
        copy("a.txt", now - 3000, "ZCZC GA98\n251200 UTC NOV\nNAVAREA I 1*3/25\nWIGHT. BUOY UNL*T\nNNNN\n");
        copy("b.txt", now - 1000, "ZCZC GA98\n251200 UTC NOV\nNAVAREA I 123/25\nWIGHT. BUOY UNLIT\nNNNN\n");
        copy("c.txt", now - 500, "ZCZC GA98\n251200 UTC NOV\nNAVAREA I 1**/25\nWIGHT. BUOY ****T\nNNNN\n");
        copy("d.txt", now - 200, "ZCZC GE45\nSHIPPING FORECAST\nNNNN\n");
        copy("e.txt", now - 100, "start lost and no header\n");
        const auto m = navFold(cs);
        CHECK(m.size() == 3, "GA98 three copies → one; GE45; the header-less one stands alone (%zu)", m.size());
        const NavMsg* ga = nullptr; for (const auto& x : m) if (x.id == "GA98") ga = &x;
        CHECK(ga && ga->file == "b.txt" && ga->n == 3 && ga->lost == 0 && ga->first == now - 3000 && ga->last == now - 500, "the cleanest copy (b, 0 lost) is the text; heard 3 times; first/last span all");
        CHECK(navTitle("ZCZC GA98\n251200 UTC NOV\nNAVAREA I 123/25\n") == "251200 UTC NOV", "the title: the first line after the header");
        const std::string rows = navMsgRows(m);
        CHECK(rows.find("\"GA98\",518,") != std::string::npos && rows.find("WIGHT") == std::string::npos, "rows carry the title, never the text: %s", rows.substr(0, 120).c_str());
        std::vector<NavMsg> lots;
        for (int i = 0; i < 1000; i++) { NavMsg x = m[0]; x.id = "GA" + std::to_string(i % 100); x.khz = i; x.last = now - i; lots.push_back(x); }
        CHECK(count(navMsgRows(lots, kNavMsgMax), "],[") + 1 == (int)kNavMsgMax, "capped at the asked 300");
        CHECK(dropStrField("{\"a\":1,\"txt\":\"x\\\"y\",\"b\":2}", "txt") == "{\"a\":1,\"b\":2}", "a forecast's text taken out of the poll");
        // ★★ beta96: the copies' decode quality (Stuart 11-26: "I hear it with a large red part in the middle, NickB hears it
        //    all green → use NickB's") — ranked weak % first, then clean %, then the lowest slice, then the mean SNR
        auto rec = [](const char* q) { NavMsg m; navQualityFrom(m, q, [](const std::string& l, const char* k) {
            const std::string kk = std::string("\"") + k + "\":"; const size_t p = l.find(kk); return p == std::string::npos ? 0.0 : std::strtod(l.c_str() + p + kk.size(), nullptr); }); return m; };
        const NavMsg redMid = rec("{\"nqc\":90,\"nqf\":8,\"nql\":2,\"nqd\":1,\"snr\":14.2,\"smin\":1,\"red\":22,\"tl\":[15,1]}");
        const NavMsg green  = rec("{\"nqc\":85,\"nqf\":14,\"nql\":1,\"nqd\":0,\"snr\":11.0,\"smin\":9,\"red\":0}");
        const NavMsg old    = rec("{\"f\":\"x.txt\",\"title\":\"Station G\"}");
        CHECK(redMid.hasQ && redMid.hasSnr && redMid.qClean == 90 && redMid.qFec == 8 && redMid.qLost == 2 && redMid.snr == 14 && redMid.snrMin == 1 && redMid.redPct == 22,
              "the quality read from an index line: 90/8/2 %%, 14 dB, lowest 1, 22 %% weak");
        CHECK(!old.hasQ && !old.hasSnr, "an older record: no quality");
        {
            std::vector<NavMsg> two;
            NavMsg a = redMid; a.file = "red.txt"; a.id = "GA99"; a.khz = 518; a.first = a.last = now - 100; a.text = "ZCZC GA99\nGALE\nNNNN\n"; two.push_back(a);
            NavMsg b = green;  b.file = "grn.txt"; b.id = "GA99"; b.khz = 518; b.first = b.last = now - 900; b.text = a.text; b.lost = 1; two.push_back(b);
            const auto f = navFold(two);
            CHECK(f.size() == 1 && f[0].file == "grn.txt", "★ the all-green copy beats the red-middle one, though its mean SNR is lower and it is older (%s)", f.empty() ? "" : f[0].file.c_str());
            const std::string r = navMsgRows(f);
            CHECK(r.find(",85,14,1,11,9,0]") != std::string::npos, "its row ends clean, FEC, lost %%, SNR, lowest, weak %%: %s", r.c_str());
            CHECK(r.find("\"tl\"") == std::string::npos && r.find("[15,1]") == std::string::npos, "never the slices");
            NavMsg c = a; c.hasQ = c.hasSnr = false; c.file = "o.txt"; c.id = "GB01";
            CHECK(navMsgRows({ c }).find("\"GA99\"") == std::string::npos && navMsgRows({ c }).back() == ']' && count(navMsgRows({ c }), ",") == 10,
                  "an older copy's row: the 11 members as before");
        }
    }
    std::printf("== 9. the remembered rows (sondes / APRS / VOR) beside the gallery, bounded by their windows\n");
    {
        char tmpl[] = "/tmp/vs-commlive-XXXXXX";
        const std::string dir = std::string(mkdtemp(tmpl)) + "/.community";
        CHECK(writeLive(dir, "p", "radio-1", "[[\"G4ABC\",\"G4ABC\",52.1,-1.2," + std::to_string(now - 60) + ",\"/>\",\"position\",\"car\"]]"), "radio 1 writes its APRS rows");
        CHECK(writeLive(dir, "p", "radio/2", "[[\"OLD\",\"OLD\",52.1,-1.2," + std::to_string(now - 30000) + ",\"/>\",\"position\",\"old\"],[\"M0XYZ\",\"M0XYZ\",51,-1," + std::to_string(now - 10) + ",\"/-\",\"position\",\"home\"]]"), "radio 2 writes its rows (a hostile tag is cleaned)");
        { std::ofstream(dir + "/live-p-torn.json") << "[[\"X\",1,"; }
        const std::string all = readLive(dir, "p", now);
        CHECK(count(all, "[\"") == 3, "both radios' rows joined, the torn file skipped (%s)", all.c_str());
        const std::string win = rowsSince(all, 4, now - kAprsSinceSec, 100);
        CHECK(count(win, "[\"") == 2 && win.find("OLD") == std::string::npos, "the 6 h window drops the old one: %s", win.c_str());
        CHECK(rowsSince("[\"a\",\"x,]\",9],[\"b\",\"y\",1]", 2, 5, 10) == "[\"a\",\"x,]\",9]", "the row scanner respects strings");
        CHECK(writeLive(dir, "p", "radio-1", ""), "an empty body removes the file");
        CHECK(count(readLive(dir, "p", now), "[\"") == 2, "…and its rows are gone");
    }
    std::printf("== 10. the owner's per-mode choices and the ?s= sections\n");
    {
        const auto off = offSet("vor, APRS,bogus,ndb");
        CHECK(off.size() == 3 && off.count("vor") && off.count("aprs") && off.count("ndb"), "communityOff read, unknown words dropped");
        const auto all = sectionsOfQuery("");
        CHECK(all.size() == 13, "no ?s= = every section, Meshtastic's mt with them (%zu)", all.size());
        const auto some = sectionsOfQuery("adsb,acars,navtex");
        CHECK(some.size() == 5 && some[0] == "a", "adsb+acars = one aircraft section; navtex = four");
        CHECK(sectionTtl("a") == 30 && sectionTtl("nx") == 120 && sectionTtl("z") == 120, "live 30 s, slow 120 s");
    }


    // ★★★ beta98-2 THE BUSY DAY (Stuart 11-29: "if on a strong day loads come in such as aircraft etc then they need to
    //     display"): 3 000 aircraft, 2 000 ships, 1 500 APRS stations and 300 DSC calls — every one in the answer on a 1 GB
    //     box; on the smallest a byte ceiling still holds and "tot" says N of M (never a silent cut).
    std::printf("== busy day: every row shared, the bytes bounded, N of M past them\n");
    {
        std::vector<vibeavshare::Row> ac;
        for (uint32_t i = 0; i < 3000; i++) { auto w = plane(0x700000 + i, nowMs - (i % 250) * 1000, true); w.lat = 35 + (i % 60) * 0.4; w.lon = -10 + (i / 60) * 0.6; w.flight = "BAW" + std::to_string(i); ac.push_back(w); }
        std::string sh, ap, ds;
        char b[256];
        for (int i = 0; i < 2000; i++) {
            std::snprintf(b, sizeof b, "%s[%d,%.4f,%.4f,%lld,12.3,231.0,\"cargo\",\"A\",\"SHIP %d\",\"CALL%d\"]", i ? "," : "", 235000000 + i, 49 + (i % 50) * 0.2, -6 + (i / 50) * 0.3, (long long)(now - i), i, i % 1000);
            sh += b;
        }
        for (int i = 0; i < 1500; i++) {
            std::snprintf(b, sizeof b, "%s[\"M%04d-9\",\"M%04d-9\",%.4f,%.4f,%lld,\"/>\",\"station\",\"M%04d-9 · 145.800 · moving\"]", i ? "," : "", i, i, 50 + (i % 40) * 0.1, -4 + (i / 40) * 0.1, (long long)(now - i * 10), i);
            ap += b;
        }
        for (int i = 0; i < 300; i++) {
            std::snprintf(b, sizeof b, "%s[%lld,%.4f,%.4f,0,\"DSC routine from %09d\",\"dsc-%d.txt\"]", i ? "," : "", (long long)(now - i * 60), 50 + i * 0.01, -5 + i * 0.01, 232000000 + i, i);
            ds += b;
        }
        auto build = [&](size_t cap, size_t* bytes) {
            const auto rows = aircraftRows(ac, nowMs, aircraftMax());
            std::vector<Section> secs = { { "a", "[" + aircraftCompact(rows, nowMs) + "]", aircraftLayers(rows), (long long)ac.size() },
                                          { "s", "[" + sh + "]", { "ais" }, 2000 }, { "p", "[" + ap + "]", { "aprs" }, 1500 }, { "d", "[" + ds + "]", { "dsc" }, 300 } };
            const std::string j = assemble(now, secs, cap);
            if (bytes) *bytes = j.size();
            return j;
        };
        vibe::mapceil::setRamMbForTest(1024);
        CHECK(aircraftMax() == 8192 && shipsMax() == 8192 && aprsMax() == 16384 && dscMax() == 4096, "1 GB ceilings: aircraft %zu, ships %zu, APRS %zu, DSC %zu",
              aircraftMax(), shipsMax(), aprsMax(), dscMax());
        size_t bytes = 0;
        const std::string j = build(maxBytes(), &bytes);
        const size_t gz = vibegz::gzip(j).size();
        std::printf("   1 GB: 3000 aircraft + 2000 ships + 1500 APRS + 300 DSC = %zu KB raw, %zu KB gzipped (ceiling %zu KB)\n", bytes / 1024, gz / 1024, maxBytes() / 1024);
        CHECK(count(j, "[\"7") == 3000 && count(j, "[23") == 2000 && count(j, "[\"M") == 1500 && j.find("\"dropped\"") == std::string::npos,
              "every aircraft, ship, APRS station and DSC call is in the answer (%zu aircraft)", count(j, "[\"7"));
        CHECK(maxBytes() == (2u << 20) && bytes < maxBytes(), "within the 2 MB ceiling");
        if (const char* fx = std::getenv("COMMUNITY_BUSY_FIXTURE")) { std::ofstream(fx) << j; std::printf("   (busy fixture written to %s)\n", fx); }
        // ★ the smallest box's byte ceiling (RAM/128 of 128 MB = 1 MB — any cap): trimmed from the largest, and SAID
        const std::string small = build(400 * 1024, nullptr);
        CHECK(small.size() <= 400 * 1024 && small.find("\"tot\":{") != std::string::npos && small.find("\"a\":3000") != std::string::npos,
              "over a byte ceiling: trimmed, and \"tot\" says how many each section had (%zu bytes)", small.size());
        vibe::mapceil::setRamMbForTest(256);
        CHECK(maxBytes() == (2u << 20) && aircraftMax() == 2048, "256 MB: 2 MB answer, 2048 aircraft (the table's own)");
        vibe::mapceil::setRamMbForTest(0);
    }

    std::printf("== 6. off\n");
    CHECK(offJson("off") == "{\"v\":1,\"on\":false,\"why\":\"off\"}", "off");
    CHECK(offJson("pin\"x") == "{\"v\":1,\"on\":false,\"why\":\"pin\\\"x\"}", "escaped");

    if (const char* fx = std::getenv("COMMUNITY_FIXTURE")) {
        std::vector<vibeavshare::Row> rows;
        for (uint32_t i = 0; i < 3; i++) rows.push_back(plane(0x4CA000 + i, nowMs - i * 4000, true));
        // ★ beta96: a heavy, a helicopter and an unknown — the page test draws each class's glyph
        const vibeavshare::ExtraFn fxExtra = [](const vibeavshare::Row& r, vibeavshare::Extra& ex) {
            if (r.icao == 0x4CA000) { ex.type = "B77W"; ex.wtc = "H"; ex.species = "L"; ex.eng = "2J"; }
            if (r.icao == 0x4CA001) { ex.type = "EC35"; ex.wtc = "L"; ex.species = "H"; ex.eng = "2T"; }
        };
        std::ofstream(fx) << assemble(now, { { "a", "[" + aircraftCompact(rows, nowMs, fxExtra) + "]", aircraftLayers(rows) } });
        std::printf("   (fixture written to %s)\n", fx);
    }

    std::printf("== beta95 the door's ONE merged feed: every radio's layers, rows once\n");
    {
        // the Pi 500 shape: RSP1B (marine: aircraft modes blocked), V4L 1 (ADS-B), V4L 4 (VDL2; ADS-B blocked)
        const std::vector<std::string> radios = { "adsb,avdata,hfdl", "", "adsb" };
        CHECK(layerAllowedAnyRadio("adsb", radios) && layerAllowedAnyRadio("vdl2", radios) && layerAllowedAnyRadio("dsc", radios),
              "a layer ANY radio allows is shared");
        CHECK(!layerAllowedAnyRadio("adsb", { "adsb", "ADSB" }) && !layerAllowedAnyRadio("ais", { "aisstore", "ais" }), "blocked on every radio: not shared (case-insensitive)");
        CHECK(!layerAllowedAnyRadio("dsc", {}), "no radios: nothing");
        CHECK(modeCsvHas("wfm; adsb ,dab", "ADSB") && !modeCsvHas("adsbx", "adsb"), "the list's own tokens");
        // remembered rows from two radios: one per key, the newest, newest first
        const std::string rows = "[\"S1\",\"RS41\",50.1,0.1,1000,2,100],[\"S2\",\"RS41\",50.2,0.2,900,1,300],"
                                 "[\"S1\",\"RS41\",50.15,0.12,1100,2,200],[\"S\\\"3\",\"M10\",1,2,3,4,50]";
        const std::string d = rowsDedupe(rows, 0, 6, 32);
        CHECK(d == "[\"S2\",\"RS41\",50.2,0.2,900,1,300],[\"S1\",\"RS41\",50.15,0.12,1100,2,200],[\"S\\\"3\",\"M10\",1,2,3,4,50]",
              "one row per key, the newest, newest first: %s", d.c_str());
        CHECK(rowsDedupe(rows, 0, 6, 1) == "[\"S2\",\"RS41\",50.2,0.2,900,1,300]", "capped");
        CHECK(rowsDedupe("", 0, 6, 8).empty() && rowsDedupe("[torn", 0, 6, 8).empty(), "empty and torn: nothing");
        // bounded: 10 000 rows in, at most 4096 looked at
        std::string many;
        for (int i = 0; i < 10000; ++i) many += (i ? "," : "") + std::string("[\"K") + std::to_string(i) + "\"," + std::to_string(i) + "]";
        CHECK(rowsDedupe(many, 0, 1, 100000).size() < many.size() / 2, "bounded");
    }

    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
