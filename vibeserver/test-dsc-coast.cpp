// test-dsc-coast.cpp — V12 2026-11-30 DSC COAST STATIONS heard (vibe_dsc_coast.h, docs/v12/DSC-COAST.md): the table
// (vibe_dsc_coast_table.h — sorted, unique, every MMSI a coast station's, every position on the globe), the calls'
// lines read back exactly as dsc::describe writes them (every synthetic call the DSC bench transmits), a day's log
// folded per coast station (sender / addressee, last calls, the ships that called it, no position for a ship), the
// window, an unknown coast station listed unplaced, the JSON well formed.
// Build: c++ -std=c++17 -O2 -I android/app/src/main/cpp -o test-dsc-coast vibeserver/test-dsc-coast.cpp android/app/src/main/cpp/decoders/dsc_decoder.cpp
#include "vibe_dsc_coast.h"
#include "decoders/dsc_decoder.h"
#include "../tools/dsc-bench/dsc_synth.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

using namespace vibe;
static int fails = 0, passes = 0;
static void ok(bool c, const std::string& w) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", w.c_str()); (c ? passes : fails)++; }
static int count(const std::string& s, const std::string& w) { int n = 0; for (size_t p = s.find(w); p != std::string::npos; p = s.find(w, p + 1)) ++n; return n; }

/** A strict-enough JSON check: balanced brackets outside strings, no "nan"/"inf", every string closed. */
static bool jsonish(const std::string& j) {
    int d = 0; bool in = false;
    for (size_t i = 0; i < j.size(); ++i) {
        const char c = j[i];
        if (in) { if (c == '\\') ++i; else if (c == '"') in = false; else if ((unsigned char)c < 0x20) return false; continue; }
        if (c == '"') in = true;
        else if (c == '{' || c == '[') ++d;
        else if (c == '}' || c == ']') { if (--d < 0) return false; }
        else if ((c == 'n' && j.compare(i, 3, "nan") == 0) || (c == 'i' && j.compare(i, 3, "inf") == 0)) return false;
    }
    return d == 0 && !in;
}

int main() {
    std::printf("test-dsc-coast — DSC coast stations heard\n");
    std::printf("── the table ──\n");
    {
        size_t n = 0; const dsccoast::Station* t = dsccoast::table(n);
        bool sorted = true, coast = true, globe = true, named = true;
        size_t placed = 0;
        for (size_t i = 0; i < n; ++i) {
            if (i && std::strcmp(t[i - 1].mmsi, t[i].mmsi) >= 0) sorted = false;
            if (!dsccoast::isCoast(t[i].mmsi)) coast = false;
            if (!t[i].name || !*t[i].name) named = false;
            if (std::isfinite(t[i].lat)) { ++placed; if (std::fabs(t[i].lat) > 90 || std::fabs(t[i].lon) > 180) globe = false; }
            else if (std::isfinite(t[i].lon)) globe = false;
        }
        ok(n >= 250, "the table holds " + std::to_string(n) + " coast stations (" + std::to_string(placed) + " placed)");
        ok(sorted, "in MMSI order, each once (the binary search's need)");
        ok(coast, "every MMSI is a coast station's (00MIDxxxx)");
        ok(named && globe, "every station named; every position on the globe");
        // the ones Stuart's RX888 heard first (11-30), each placed where the published lists put it
        struct W { const char* m; const char* name; double lat, lon; };
        const W want[] = { { "002241022", "Coru", 40.77, -2.98 }, { "002191000", "Lyngby", 55.66, 8.67 }, { "002371000", "Olympia", 37.60, 21.48 },
                           { "006010001", "Cape Town", -33.68, 18.72 }, { "005030001", "Wiluna", -26.34, 120.56 }, { "002050480", "Oostende", 51.33, 3.20 },
                           { "002570000", "Norwegian Coastal Radio", 58.65, 5.60 } };
        for (const auto& w : want) {
            const auto* s = dsccoast::find(w.m);
            ok(s && std::strstr(s->name, w.name) && std::fabs(s->lat - w.lat) < 0.02 && std::fabs(s->lon - w.lon) < 0.02,
               std::string(w.m) + " → " + (s ? s->name : "(missing)"));
        }
        ok(!dsccoast::find("002349480") && !dsccoast::find("123456789") && !dsccoast::find("0022410"), "a number not on the lists is not found (never guessed)");
        const auto* no = dsccoast::find("003669998");
        ok(no && !std::isfinite(no->lat), "New Orleans: listed, NOT placed (the plan's 089°75' cannot be read back)");
        const auto* sf = dsccoast::find("003669990");
        ok(sf && sf->lon < -120, "San Francisco west of Greenwich (the plan's E corrected; see the generator)");
    }

    std::printf("── every synthetic call, described and read back ──\n");
    {
        int seen = 0, right = 0;
        for (const auto& tc : dscsynth::calls()) {
            dsc::Call c;
            if (!dsc::parse(tc.syms, c)) continue;
            const std::string line = dsc::describe(c);
            const auto p = dsccoast::parties(line);
            ++seen;
            // describe() names the addressee for individual / group / automatic calls, never for all-ships, area or distress
            const bool hasTo = !c.address.empty() && line.find("to ") != std::string::npos && line.find(c.address) != std::string::npos;
            const bool toOk = hasTo ? p.to == c.address : p.to.empty();
            const bool fromOk = line.find("from ") != std::string::npos ? p.from == c.self : p.from.empty();
            if (toOk && fromOk) ++right;
            else std::printf("       %s → to '%s' from '%s'\n", line.c_str(), p.to.c_str(), p.from.c_str());
        }
        ok(seen >= 10 && right == seen, std::to_string(right) + " of " + std::to_string(seen) + " calls: the addressee and the caller read back exactly");
        const auto p = dsccoast::parties("SAFETY TEST \xc2\xb7 to coast station 002241022 (Spain) \xc2\xb7 from 374270000 (Panama) \xc2\xb7 acknowledgement requested");
        ok(p.what == "SAFETY TEST" && p.to == "002241022" && p.from == "374270000", "the brief's own line: SAFETY TEST, to 002241022, from 374270000");
        const auto q = dsccoast::parties("ROUTINE \xc2\xb7 to 2412345678 \xc2\xb7 from coast station 00224102");
        ok(q.to.empty() && q.from.empty(), "ten digits or eight are not an MMSI");
    }

    std::printf("── a day's log, folded ──\n");
    {
        const int64_t day = 1764460800;   // 2025-11-30 00:00 UTC
        const std::string log =
            "DSC \xc2\xb7 8414.5 kHz \xc2\xb7 2025-11-30 (UTC)\nDigital Selective Calling (ITU-R M.493), one line per call as decoded.\n\n"
            "09:00:01  8414.5 kHz  SAFETY TEST \xc2\xb7 to coast station 002241022 (Spain) \xc2\xb7 from 374270000 (Panama) \xc2\xb7 acknowledgement requested\n"
            "09:00:40  8414.5 kHz  SAFETY TEST \xc2\xb7 to 374270000 (Panama) \xc2\xb7 from coast station 002241022 (Spain) \xc2\xb7 acknowledgement\n"
            "10:15:00  12577.0 kHz  SAFETY TEST \xc2\xb7 to coast station 002191000 (Denmark) \xc2\xb7 from 257123000 (Norway) \xc2\xb7 acknowledgement requested \xc2\xb7 SNR 12 dB\n"
            "11:00:00  8414.5 kHz  ROUTINE \xc2\xb7 to coast station 002349480 (United Kingdom) \xc2\xb7 from 235000111 (United Kingdom) \xc2\xb7 J3E telephony\n"
            "12:00:00  8414.5 kHz  DISTRESS \xc2\xb7 MMSI 235012345 (United Kingdom) \xc2\xb7 Sinking \xc2\xb7 50\xc2\xb0""12'N 004\xc2\xb0""10'W \xc2\xb7 14:32 UTC\n"
            "12:01:00  (3 positioned calls this hour not pinned on the map: more than 60 an hour)\n"
            "13:00:00  8414.5 kHz  ROUTINE \xc2\xb7 to 538001234 (Marshall Islands) \xc2\xb7 from 244123000 (Netherlands)\n"
            "garbage line\n";
        dsccoast::Fold f(0);
        dsccoast::foldLog(f, day, log);
        const auto r = f.finish();
        ok(r.calls == 4, "4 calls named a coast station (the distress alert, ship-to-ship and the notes are not) — " + std::to_string(r.calls));
        ok(r.stations.size() == 3, "3 coast stations heard — " + std::to_string(r.stations.size()));
        const dsccoast::Agg* es = nullptr; const dsccoast::Agg* uk = nullptr;
        for (const auto& a : r.stations) { if (a.mmsi == "002241022") es = &a; if (a.mmsi == "002349480") uk = &a; }
        ok(es && es->n == 2 && es->sent == 1 && es->recv == 1, "Spain: heard twice — once called (addressee), once calling (sender)");
        ok(es && es->recent.size() == 2 && es->recent[0].t == day + 9 * 3600 + 40 && es->recent[0].sent, "its last calls, newest first, with which way");
        ok(es && es->ships.size() == 1 && es->ships.count("374270000") && es->ships.at("374270000").n == 2, "the ship it worked: 374270000, twice");
        ok(es && es->khz10.size() == 1 && *es->khz10.begin() == 84145, "heard on 8414.5 kHz");
        ok(r.stations.size() && r.stations[0].mmsi == "002349480", "newest heard first");
        ok(uk && !dsccoast::find(uk->mmsi), "an unlisted coast station (002349480) is still listed — unplaced");
        ok(r.ships.size() == 3, "3 ships in coast-station calls (ship-to-ship is not) — " + std::to_string(r.ships.size()));
        bool calledBy = false, called = false;
        for (const auto& s : r.ships) { if (s.mmsi == "374270000") calledBy = s.calledBy && s.coast == "002241022"; if (s.mmsi == "257123000") called = !s.calledBy && s.coast == "002191000"; }
        ok(calledBy, "374270000's latest: CALLED BY Spain (the acknowledgement)");
        ok(called, "257123000: CALLED Lyngby Radio");
        const std::string j = dsccoast::toJson(r, day + 86400, 0);
        ok(jsonish(j), "the answer is well-formed JSON (no nan)");
        ok(j.find("\"name\":\"Lyngby Radio\"") != std::string::npos && j.find("\"lat\":55.6570") != std::string::npos, "Lyngby Radio placed at its Varde transmitter");
        ok(j.find("\"coastName\":\"La Coru") != std::string::npos && j.find("\"by\":1") != std::string::npos, "the ship list carries the coast station link (name, which way)");
        // the unplaced one: no lat in its object
        const size_t u = j.find("{\"mmsi\":\"002349480\"");
        const size_t ue = j.find("\"recent\"", u);
        ok(u != std::string::npos && j.substr(u, ue - u).find("\"lat\"") == std::string::npos, "the unlisted station has no position in the answer");
        ok(count(j, "\"mmsi\":\"235012345\"") == 0, "the distress alert's ship is not invented into the coast list");
        // the window
        dsccoast::Fold w(day + 10 * 3600);
        dsccoast::foldLog(w, day, log);
        const auto rw = w.finish();
        ok(rw.calls == 2 && rw.stations.size() == 2, "?since: only the calls in the window (10:00 on) — " + std::to_string(rw.calls));
    }

    std::printf("── the gallery's index line ──\n");
    {
        std::string f; int64_t d = 0;
        ok(dsccoast::dayLogOf("{\"f\":\"20251130-000000-dsc-8414.txt\",\"k\":\"dsc\",\"o\":\"background\",\"t\":1764460800,\"hz\":8412800,\"s\":\"day-20251130-8414500\",\"title\":\"DSC 8414.5 kHz\"}", f, d)
           && f == "20251130-000000-dsc-8414.txt" && d == 1764460800, "a DSC day log: its file and its day");
        ok(!dsccoast::dayLogOf("{\"f\":\"a.txt\",\"k\":\"dsc\",\"t\":1764460900,\"title\":\"DISTRESS\"}", f, d), "a distress item is not read twice (its call is in the day's log)");
        ok(!dsccoast::dayLogOf("{\"f\":\"a.txt\",\"k\":\"navtex\",\"t\":1764460900,\"s\":\"day-20251130-1\"}", f, d), "another kind is not a DSC log");
    }

    std::printf("── bounded ──\n");
    {
        dsccoast::Fold f(0);
        char b[200];
        for (int i = 0; i < 20000; ++i) {
            std::snprintf(b, sizeof b, "SAFETY TEST \xc2\xb7 to coast station 002371000 (Greece) \xc2\xb7 from %09d (Panama)", 352000000 + i);
            f.add(1764460800 + i, 8414.5, b);
        }
        const auto r = f.finish();
        ok(r.stations.size() == 1 && r.stations[0].recent.size() == dsccoast::kRecent && r.stations[0].n == 20000, "20 000 calls to Olympia Radio: one station, its last 12 on the card, the count whole");
        ok(r.shipsAll == 20000 && r.ships.size() == std::min<size_t>(20000, dsccoast::shipCeiling()), "every ship kept up to the RAM ceiling (" + std::to_string(dsccoast::shipCeiling()) + "), the total said");
    }

    std::printf("\n%d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
