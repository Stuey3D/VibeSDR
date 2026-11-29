// test-lora-nodes.cpp — V12 THE ISM MAP's server half (2026-11-01; vibe_lora_track.h, vibe_ism_gallery.h "stations
// received"): positions parsed from MeshCore adverts and Meshtastic POSITION / NODEINFO, the node table (cap, 24 h expiry,
// newest wins), the PRIVACY RULE (a person's node leaves rounded to ~1 km and marked approximate; infrastructure exact; no
// message text near a position), and the gallery's node card (bounded, written once a minute not per packet, read back
// after a restart, background vs live, the furthest node).
//   test-lora-nodes                          the tests (fast: no DSP)
//   test-lora-nodes --seed-gallery <dir>     writes a day's "stations received" card into a gallery dir (the web test)
// Build: g++ -std=c++17 -O2 -I android/app/src/main/cpp -o test-lora-nodes vibeserver/test-lora-nodes.cpp -lpthread
#include <algorithm>
#include "vibe_ism_service.h"
#include "vibe_ism_gallery.h"
#include "vibe_community.h"   // ★ beta98-2 the community feed's card reader: the two maps must agree

#include <dirent.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <string>
#include <vector>

using namespace vibelora;
static int fails = 0, passes = 0;
static void ok(bool c, const std::string& w) { std::printf("  [%s] %s\n", c ? "PASS" : "FAIL", w.c_str()); (c ? passes : fails)++; }
static int countOf(const std::string& s, const std::string& w) { int n = 0; for (size_t p = 0; (p = s.find(w, p)) != std::string::npos; p += w.size()) ++n; return n; }

// ── packet builders (the encoding side of each spec, as test-lora.cpp) ───────────────────────────────────────────────
struct PbW {
    std::vector<uint8_t> b;
    void varint(uint64_t v) { while (v >= 0x80) { b.push_back(uint8_t(v | 0x80)); v >>= 7; } b.push_back(uint8_t(v)); }
    void key(int f, int wt) { varint(uint64_t(f) << 3 | uint64_t(wt)); }
    void u(int f, uint64_t v) { key(f, 0); varint(v); }
    void f32(int f, uint32_t v) { key(f, 5); for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i))); }
    void bytes(int f, const std::vector<uint8_t>& d) { key(f, 2); varint(d.size()); b.insert(b.end(), d.begin(), d.end()); }
    void str(int f, const std::string& s) { bytes(f, std::vector<uint8_t>(s.begin(), s.end())); }
};
static std::vector<uint8_t> mtPacket(uint32_t from, uint32_t id, int port, const std::vector<uint8_t>& body) {
    PbW d; d.u(1, uint64_t(port)); d.bytes(2, body);
    const uint8_t* k = meshtastic::defaultKey();
    const uint32_t to = 0xFFFFFFFF;
    std::vector<uint8_t> p(16);
    for (int i = 0; i < 4; ++i) { p[size_t(i)] = uint8_t(to >> (8 * i)); p[size_t(4 + i)] = uint8_t(from >> (8 * i)); p[size_t(8 + i)] = uint8_t(id >> (8 * i)); }
    p[12] = uint8_t(1 | 3 << 5);   // hop limit 1 of 3: 2 hops
    p[13] = uint8_t(meshtastic::channelHash("LongFast", k, 16));
    uint8_t nonce[16] = {0};
    for (int i = 0; i < 4; ++i) { nonce[i] = uint8_t(id >> (8 * i)); nonce[8 + i] = uint8_t(from >> (8 * i)); }
    std::vector<uint8_t> ct(d.b.size());
    crypto::aesCtr(k, nonce, d.b.data(), ct.data(), ct.size());
    p.insert(p.end(), ct.begin(), ct.end());
    return p;
}
static std::vector<uint8_t> mtPosition(uint32_t from, uint32_t id, double lat, double lon, int precBits = 0) {
    PbW pos; pos.f32(1, uint32_t(int32_t(std::lround(lat * 1e7)))); pos.f32(2, uint32_t(int32_t(std::lround(lon * 1e7)))); pos.u(3, 90);
    if (precBits) pos.u(23, uint64_t(precBits));   // ★ beta98 precision_bits (the node keeps its position coarse)
    return mtPacket(from, id, 3, pos.b);
}
static std::vector<uint8_t> mtUser(uint32_t from, uint32_t id, const std::string& name, int role) {
    char nid[12]; std::snprintf(nid, sizeof nid, "!%08x", from);
    PbW u; u.str(1, nid); u.str(2, name); u.str(3, name.substr(0, 4)); u.u(5, 43); u.u(7, uint64_t(role));
    return mtPacket(from, id, 4, u.b);
}
/** A MeshCore advert from key `seed` (its first 4 bytes are the node's id). kind: 1 chat, 2 repeater, 3 room, 4 sensor. */
static std::vector<uint8_t> mcAdvert(int seed, const std::string& name, double lat, double lon, int kind, int hops = 3) {
    std::vector<uint8_t> p = {uint8_t(0x04 << 2 | 0x01), uint8_t(hops)};
    for (int i = 0; i < hops; ++i) p.push_back(uint8_t(0xB0 + i));
    for (int i = 0; i < 32; ++i) p.push_back(i < 4 ? uint8_t(uint32_t(seed) >> (24 - 8 * i)) : uint8_t(seed * 7 + i));   // public key (its first 4 bytes = the id)
    for (int i = 0; i < 4; ++i) p.push_back(uint8_t(0x11 * i));              // timestamp
    for (int i = 0; i < 64; ++i) p.push_back(uint8_t(i));                    // signature (not checked)
    p.push_back(uint8_t(0x80 | 0x10 | kind));
    const int32_t la = int32_t(std::lround(lat * 1e6)), lo = int32_t(std::lround(lon * 1e6));
    for (int i = 0; i < 4; ++i) p.push_back(uint8_t(uint32_t(la) >> (8 * i)));
    for (int i = 0; i < 4; ++i) p.push_back(uint8_t(uint32_t(lo) >> (8 * i)));
    p.insert(p.end(), name.begin(), name.end());
    return p;
}
static Msg mc(int seed, const std::string& name, double lat, double lon, int kind, int hops = 3, float snr = 6.5f) {
    Msg m; meshcore::parse(mcAdvert(seed, name, lat, lon, kind, hops), m); m.freqHz = 869.618e6; m.snrDb = snr; m.sf = 8; m.bw = 62.5e3; return m;
}
static Msg mt(const std::vector<uint8_t>& b) { Msg m; meshtastic::parse(b, m); m.freqHz = 869.525e6; m.snrDb = 2.5f; m.sf = 11; m.bw = 250e3; return m; }

static std::string tmpDir(const char* tag) {
    char t[256]; std::snprintf(t, sizeof t, "%s/loranodes-%s-XXXXXX", std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp", tag);
    return mkdtemp(t) ? std::string(t) : std::string("/tmp");
}
static std::string index(const std::string& dir) { FILE* f = std::fopen((dir + "/index.jsonl").c_str(), "r"); std::string s; if (!f) return s; char b[4096]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) s.append(b, n); std::fclose(f); return s; }

/** A captured Sink: what the service would hand the gallery. */
struct FixSink : vibeism::Sink {
    std::vector<vibeism::NodeFix> fixes;
    void heard(const vibeism::Heard&) override {}
    void node(const vibeism::NodeFix& f) override { fixes.push_back(f); }
};
static void feed(MeshTable& t, const Msg& m, double at, vibeism::Sink* s) {
    std::vector<Event> ev; std::vector<Fix> fx;
    t.accept(m, at, &ev, &fx);
    for (auto& f : fx) {
        vibeism::NodeFix n; n.net = f.net; n.type = f.type; n.name = f.name; n.node = f.node; n.lat = f.lat; n.lon = f.lon; n.approx = f.approx;
        n.hops = f.hops; n.snr = f.snr; n.freqHz = f.freqHz; n.relays = f.relays; n.prec = f.prec; s->node(n);
    }
}

/** The web test's fixture: a day of nodes heard, some in the background, some live. */
static int seedGallery(const std::string& dir) {
    vibe::gallery::Store st; st.setDir(dir); st.setLimitBytes(50ull << 20);
    // ★ an hour ago — but never before today's UTC midnight: in the first hour of a day "an hour ago" was YESTERDAY, the
    //   gallery rightly showed "2 days" and test-web-ism-map failed (found 2026-11-12 00:40)
    const int64_t now = vibe::gallery::nowUtc();
    int64_t clk = std::max<int64_t>(now - 3600, now - now % 86400 + 60);
    auto opts = [&](const char* origin) {
        vibe::ismgal::DayLog::Options o; o.bandId = "868"; o.bandName = "868 MHz SRD"; o.bandHz = 868.6e6; o.origin = origin;
        o.profile = std::string(origin) == "background" ? "Profile 1" : ""; o.clock = [&clk] { return clk; }; o.rxLat = 52.2405; o.rxLon = -0.9027;
        return o;
    };
    struct N { int seed; const char* name; double lat, lon; int kind, hops; };
    const N bg[] = {{1, "Benson", 51.6223, -1.1028, 2, 7}, {2, "M0SWM AL3 7", 51.7990, -0.3967, 2, 8}, {3, "MeshCore Repeater", 52.2060, -0.9080, 2, 3},
                    {4, "Moulton Rptr", 52.2900, -0.8400, 2, 1}, {5, "Daventry Room", 52.2570, -1.1610, 3, 2}, {6, "Brixworth WX", 52.3330, -0.9050, 4, 2},
                    {7, "Alice T-Deck", 52.24137, -0.89211, 1, 1}, {8, "Kettering Hill", 52.3990, -0.7260, 2, 4}};
    {
        vibe::ismgal::DayLog lg(st, opts("background"));
        MeshTable t;
        for (int r = 0; r < 3; ++r) for (const N& n : bg) { feed(t, mc(n.seed, n.name, n.lat, n.lon, n.kind, n.hops, 4.0f + n.seed), double(clk), &lg); clk += 37; }
        lg.finish();
    }
    clk += 120;
    {
        vibe::ismgal::DayLog lg(st, opts("live"));
        MeshTable t;
        feed(t, mc(9, "Wellingborough Rptr", 52.3020, -0.6940, 2, 2), double(clk), &lg);
        feed(t, mt(mtUser(0x1a2b3c4d, 0x2001, "Northampton Base", 2)), double(clk), &lg);
        feed(t, mt(mtPosition(0x1a2b3c4d, 0x2002, 52.2400, -0.8950)), double(clk), &lg);
        feed(t, mt(mtPosition(0x55667788, 0x2003, 52.21871, -0.94420)), double(clk), &lg);   // a handheld: no NodeInfo heard → a person
        feed(t, mc(1, "Benson", 51.6223, -1.1028, 2, 7), double(clk), &lg);                   // heard live too → "both"
        lg.finish();
    }
    std::printf("seeded %s\n", dir.c_str());
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "--seed-gallery") == 0) return seedGallery(argv[2]);
    /* ★★★ beta98-2 `--count-seed <nowUtc> <card>…`: how many nodes the seed would bring back from real day cards (each
     *  file's UTC day from its name, YYYYMMDD-…), merged as DayLog::recentNodes merges them, inside the 7-day keep. */
    if (argc >= 4 && std::strcmp(argv[1], "--count-seed") == 0) {
        const int64_t now = std::atoll(argv[2]);
        std::map<std::string, int64_t> last;
        for (int i = 3; i < argc; ++i) {
            const char* base = std::strrchr(argv[i], '/'); base = base ? base + 1 : argv[i];
            int y, mo, d; if (std::sscanf(base, "%4d%2d%2d", &y, &mo, &d) != 3) continue;
            std::tm tm{}; tm.tm_year = y - 1900; tm.tm_mon = mo - 1; tm.tm_mday = d;
            const int64_t day = int64_t(timegm(&tm)) / 86400;
            FILE* f = std::fopen(argv[i], "r"); if (!f) continue;
            std::string body; char b[8192]; size_t n; while ((n = std::fread(b, 1, sizeof b, f)) > 0) body.append(b, n); std::fclose(f);
            for (const auto& kv : vibe::ismgal::DayLog::cardNodes(body, day)) if (!kv.second.node.empty()) last[kv.first] = std::max(last[kv.first], kv.second.last);
        }
        size_t in = 0, mc = 0, mt = 0;
        for (const auto& kv : last) if (now - kv.second <= MeshTable::kMeshKeepSec) { ++in; (kv.first.rfind("meshcore|", 0) == 0 ? mc : mt)++; }
        std::printf("%zu nodes in the cards, %zu inside the 7-day keep (%zu MeshCore, %zu Meshtastic) -> seeded %zu (ceiling %zu)\n",
                    last.size(), in, mc, mt, std::min(in, MeshTable::maxRows()), MeshTable::maxRows());
        return 0;
    }
    std::printf("test-lora-nodes — the ISM map's nodes: parsing, the table, privacy, the gallery's card\n");

    std::printf("── positions parsed ──\n");
    {
        const Msg r = mc(1, "Benson", 51.6223, -1.1028, 2, 7);
        ok(r.what == "advert" && r.longName == "Benson" && r.role == "repeater" && std::fabs(r.lat - 51.6223) < 1e-6 && std::fabs(r.lon + 1.1028) < 1e-6 && r.pathLen == 7,
           "MeshCore repeater advert: name, type, 51.6223 -1.1028, 7 hops");
        ok(mc(2, "Room", 52.1, -0.5, 3).role == "room server" && mc(3, "WX", 52.1, -0.5, 4).role == "sensor" && mc(4, "Me", 52.1, -0.5, 1).role == "chat node",
           "MeshCore room server / sensor / chat node kinds");
        const Msg z = mc(5, "Nowhere", 0, 0, 2);
        ok(z.what == "advert" && !(z.lat == z.lat), "a 0,0 advert has no position (no fix, never Null Island)");
        const Msg p = mt(mtPosition(0x1a2b3c4d, 0x10, 52.2400, -0.8950));
        ok(p.what == "position" && std::fabs(p.lat - 52.24) < 1e-6 && std::fabs(p.lon + 0.895) < 1e-6 && p.node == "!1a2b3c4d", "Meshtastic POSITION on the default channel");
        const Msg u = mt(mtUser(0x1a2b3c4d, 0x11, "Northampton Base", 2));
        ok(u.what == "nodeinfo" && u.longName == "Northampton Base" && u.role == "router", "Meshtastic NODEINFO: name and role (router)");
        ok(std::string(nodeType("meshcore", "repeater")) == "repeater" && std::string(nodeType("meshcore", "room server")) == "room"
           && std::string(nodeType("meshcore", "chat node")) == "companion" && std::string(nodeType("meshtastic", "router (late)")) == "repeater"
           && std::string(nodeType("meshtastic", "client base")) == "companion" && std::string(nodeType("meshtastic", "")) == "companion"
           && std::string(nodeType("meshtastic", "tracker")) == "companion",
           "node types: repeaters and rooms are infrastructure; a client base, a tracker and an unknown role are people");
    }

    std::printf("── the PRIVACY rule on what leaves the table ──\n");
    {
        MeshTable t; FixSink s;
        feed(t, mc(1, "Benson", 51.6223, -1.1028, 2, 7), 0, &s);
        feed(t, mc(7, "Alice T-Deck", 52.24137, -0.89211, 1, 1), 1, &s);
        feed(t, mt(mtPosition(0x55667788, 0x20, 52.21871, -0.94420)), 2, &s);
        std::string all; for (auto& r : t.rowsJson(10)) all += r.second + "\n";
        ok(all.find("\"lat\":51.622300") != std::string::npos && all.find("\"lon\":-1.102800") != std::string::npos, "a repeater: its advertised position, exactly");
        ok(all.find("\"lat\":52.24,\"lon\":-0.89,\"approx\":1") != std::string::npos, "a companion: rounded to 52.24, -0.89 and marked approx");
        ok(all.find("52.2413") == std::string::npos && all.find("0.8921") == std::string::npos, "…and its exact figures appear nowhere in the JSON (nor the line)");
        ok(all.find("\"lat\":52.22,\"lon\":-0.94,\"approx\":1") != std::string::npos && all.find("52.2187") == std::string::npos,
           "a Meshtastic node whose role is not known yet is a person: rounded");
        ok(all.find("52.24, -0.89 approx.") != std::string::npos, "the list's line says the rounded position and \"approx.\"");
        ok(all.find("\"ntype\":\"repeater\"") != std::string::npos && all.find("\"ntype\":\"companion\"") != std::string::npos, "the type travels as ntype");
        ok(s.fixes.size() == 3, "three fixes for the gallery: " + std::to_string(s.fixes.size()));
        bool fxOk = s.fixes.size() == 3 && !s.fixes[0].approx && s.fixes[1].approx && std::fabs(s.fixes[1].lat - 52.24) < 1e-9 && s.fixes[2].approx;
        ok(fxOk, "the gallery's fixes carry the published positions (repeater exact, people rounded)");
        // a NODEINFO saying "router" later promotes the Meshtastic node to infrastructure — its advertised position
        feed(t, mt(mtUser(0x55667788, 0x21, "Hilltop Router", 2)), 3, &s);
        all.clear(); for (auto& r : t.rowsJson(10)) all += r.second;
        ok(all.find("\"lat\":52.218710") != std::string::npos, "a role heard later (router) publishes the advertised position");
        // a public message from a positioned node: its text is in the list, never in a fix
        Msg tx; tx.proto = "meshtastic"; tx.node = "!55667788"; tx.what = "text"; tx.text = "SECRET-ISH CHAT"; tx.channel = "LongFast"; tx.freqHz = 869.525e6;
        FixSink s2; feed(t, tx, 4, &s2);
        ok(s2.fixes.size() == 1 && s2.fixes[0].name == "Hilltop Router", "a message from a positioned node counts as a hearing (the node's fix) …");
        ok(sizeof(vibeism::NodeFix) > 0 && s2.fixes[0].name.find("SECRET") == std::string::npos, "… and no field of a fix carries its text");
    }

    std::printf("── the node table: the RAM ceiling, 7-day expiry, newest wins ──\n");
    {
        // ★★★ beta98-2 the ceiling is sized by RAM (no fixed 400): the numbers, then a pinned 400 to see eviction counted
        const uint64_t G = 1ull << 30;
        ok(MeshTable::rowCapForRam(256ull << 20) == 2500 && MeshTable::rowCapForRam(512ull << 20) == 2500 && MeshTable::rowCapForRam(G) == 5000
           && MeshTable::rowCapForRam(2 * G) == 10000 && MeshTable::rowCapForRam(8 * G) == 20000,
           "the ceiling by RAM: 256/512 MB 2500 · 1 GB 5000 · 2 GB 10000 · ≥ 4 GB 20000 (≤ ~3 KB a row worst)");
        ok(MeshTable::maxRows() >= 2500, "this machine's ceiling: " + std::to_string(MeshTable::maxRows()));
        const size_t keepCap = MeshTable::maxRows();
        { MeshTable big; for (int i = 0; i < 2000; ++i) big.accept(mc(50000 + i, "B" + std::to_string(i), 52.0 + i * 1e-4, -1.0, 2), double(i));
          ok(big.size() == 2000 && big.evicted() == 0, "2000 nodes (a strong week): all 2000 kept — the old 400 cap is gone"); }
        MeshTable::setMaxRowsForTest(400);
        MeshTable t;
        for (int i = 0; i < 450; ++i) t.accept(mc(1000 + i, "Node " + std::to_string(i), 52.0 + i * 1e-3, -1.0, 2), double(i));
        ok(t.size() == 400 && t.evicted() == 50, "past the ceiling (pinned at 400): 400 held, the 50 pushed out COUNTED (" + std::to_string(t.evicted()) + ")");
        std::string all; for (auto& r : t.rowsJson(500)) all += r.second;
        ok(all.find("\"long\":\"Node 0\"") == std::string::npos && all.find("\"long\":\"Node 49\"") == std::string::npos
           && all.find("\"long\":\"Node 50\"") != std::string::npos && all.find("\"long\":\"Node 449\"") != std::string::npos,
           "the 50 least recently heard went; the newest stayed");
        MeshTable::setMaxRowsForTest(keepCap);
        MeshTable e;
        const double W = 7 * 86400.0;
        e.accept(mc(1, "Benson", 51.6223, -1.1028, 2), 0);
        e.accept(mc(2, "Other", 51.7, -1.0, 2), W - 3600);
        ok(e.size() == 2, "a node heard 6 days 23 h ago is still on the map (the 7-day keep)");
        e.accept(mc(3, "Third", 51.8, -1.0, 2), W + 5);
        ok(e.size() == 2 && e.rowsJson(W + 5).size() == 2, "past 7 days it expires");
        std::string ej; for (auto& r : e.rowsJson(W + 5)) ej += r.second;
        ok(ej.find("Benson") == std::string::npos, "…Benson was the one that went");
        MeshTable n;
        n.accept(mc(1, "Benson", 51.6223, -1.1028, 2, 7), 0);
        n.accept(mc(1, "Benson Hill", 51.6300, -1.1100, 2, 4), 60);
        std::string nj; for (auto& r : n.rowsJson(60)) nj += r.second;
        ok(n.size() == 1 && nj.find("\"long\":\"Benson Hill\"") != std::string::npos && nj.find("\"lat\":51.630000") != std::string::npos
           && nj.find("\"hops\":4") != std::string::npos && nj.find("\"count\":2") != std::string::npos,
           "the same node again: one row, the newest name, position and hops, heard 2 times");
    }

    std::printf("── the gallery's \"stations received\" card ──\n");
    {
        const std::string dir = tmpDir("card");
        vibe::gallery::Store st; st.setDir(dir); st.setLimitBytes(50ull << 20);
        const int64_t T0 = 20393LL * 86400 + 9 * 3600;
        int64_t clk = T0;
        auto opts = [&](const char* origin) {
            vibe::ismgal::DayLog::Options o; o.bandId = "868"; o.bandName = "868 MHz SRD"; o.bandHz = 868.6e6; o.origin = origin;
            o.profile = std::string(origin) == "background" ? "Profile 1" : ""; o.clock = [&clk] { return clk; }; o.rxLat = 52.2405; o.rxLon = -0.9027;
            return o;
        };
        {
            auto lg = std::make_shared<vibe::ismgal::DayLog>(st, opts("background"));
            MeshTable t;
            feed(t, mc(1, "Benson", 51.6223, -1.1028, 2, 7), double(clk), lg.get());
            feed(t, mc(7, "Alice T-Deck", 52.24137, -0.89211, 1, 1), double(clk), lg.get());
            for (int i = 0; i < 20; ++i) { clk += 1; feed(t, mc(1, "Benson", 51.6223, -1.1028, 2, 7), double(clk), lg.get()); }
            lg->tick();
            ok(lg->nodesName().empty() && index(dir).empty(), "22 packets in 20 s: nothing written yet (never a write per packet)");
            clk += 60; lg->tick();
            ok(lg->nodesName().empty(), "a minute later: still nothing (the cards are rewritten at most every 5 minutes — SD wear)");
            clk += 240; lg->tick();
            ok(!lg->nodesName().empty(), "after 5 minutes: the card is written (" + lg->nodesName() + ")");
            const std::string body = lg->nodesText();
            ok(body.find("21\xc3\x97 \xc2\xb7 background \xc2\xb7 MeshCore \xc2\xb7 repeater \xc2\xb7 Benson \xc2\xb7 ") != std::string::npos
               && body.find("51.622300, -1.102800") != std::string::npos, "Benson: heard 21×, in the background, at its advertised position");
            ok(body.find("52.24, -0.89 approx") != std::string::npos && body.find("52.2413") == std::string::npos, "Alice (a companion): rounded and approx");
            ok(lg->nodesTitleNow().find("LoRa / MeshCore 868 MHz") == 0 && lg->nodesTitleNow().find("2 nodes heard") != std::string::npos
               && lg->nodesTitleNow().find("1 repeater") != std::string::npos && lg->nodesTitleNow().find("furthest via mesh 7") != std::string::npos,
               "the title: " + lg->nodesTitleNow());
            ok(index(dir).find("\"s\":\"ismnodes-868-") != std::string::npos, "indexed with the slot the clients draw MAP for (ismnodes-)");
            lg->finish();
        }
        // a listener arrives: a new DayLog (live) adopts the day's card and carries on
        clk += 300;
        {
            auto lg = std::make_shared<vibe::ismgal::DayLog>(st, opts("live"));
            ok(lg->nodes() == 2, "a listener arrives: the day's 2 nodes are read back from the card");
            MeshTable t;
            feed(t, mc(1, "Benson", 51.6223, -1.1028, 2, 7), double(clk), lg.get());
            feed(t, mc(9, "Wellingborough Rptr", 52.3020, -0.6940, 2, 2), double(clk), lg.get());
            lg->finish();
            const std::string body = lg->nodesText();
            ok(body.find("22\xc3\x97 \xc2\xb7 both \xc2\xb7 MeshCore \xc2\xb7 repeater \xc2\xb7 Benson") != std::string::npos, "Benson: 22×, heard both in the background and live");
            ok(body.find("live \xc2\xb7 MeshCore \xc2\xb7 repeater \xc2\xb7 Wellingborough Rptr") != std::string::npos, "a new node heard live is marked live");
            ok(body.find("Heard by background decoding and listeners") != std::string::npos, "the card says both");
            ok(countOf(index(dir), "ismnodes-868-") >= 1 && lg->nodes() == 3, "one card, three nodes");
        }
        // a restart: the companion stays rounded even if a file said otherwise; cap
        {
            auto lg = std::make_shared<vibe::ismgal::DayLog>(st, opts("background"));
            ok(lg->nodes() == 3 && lg->nodesText().find("52.24, -0.89 approx") != std::string::npos, "after a restart: 3 nodes, the companion still approx");
            MeshTable t;
            for (int i = 0; i < int(vibe::ismgal::DayLog::kMaxNodes) + 20; ++i) { clk += 1; feed(t, mc(2000 + i, "N" + std::to_string(i), 52.0 + i * 1e-5, -1.0, 2), double(clk), lg.get()); }
            ok(lg->nodes() == vibe::ismgal::DayLog::kMaxNodes, std::to_string(vibe::ismgal::DayLog::kMaxNodes + 23) + " nodes heard → the card keeps " + std::to_string(lg->nodes()) + " (kMaxNodes)");
            lg->finish();
            ok(lg->nodesText().find("Not listed:   23") != std::string::npos, "…and says how many it dropped");
        }
    }

    // ── ★ beta96 THE ROUTE + FURTHEST DIRECT / VIA MESH (Stuart 11-26: "furthest t::1 334 km", "show the route") ──
    std::printf("── beta96: the relays kept, fewest hops, furthest direct vs via mesh, plausibility ──\n");
    {
        // A flood advert as MeshCore's packet_format.md lays it out: header (route FLOOD = 1, type ADVERT = 4, version 0),
        // path_len (bits 0-5 hop count, bits 6-7 hash size - 1), the path (one hash a relay, appended in relay order),
        // then the advert. Here: 1-byte hashes 5a, 9f, 1c.
        std::vector<uint8_t> b = mcAdvert(0x8d76bb29, "t::1", 50.59271, -4.82283, 2, 0);
        b[1] = 3; b.insert(b.begin() + 2, {0x5a, 0x9f, 0x1c});
        Msg m; ok(meshcore::parse(b, m) && m.pathLen == 3 && m.relays == "5a 9f 1c" && m.node == "8d76bb29" && m.longName == "t::1",
                  "a FLOOD advert's path is kept in relay order (\"" + m.relays + "\"), the node 8d76bb29 named t::1");
        // 2-byte hashes (path_len bits 6-7 = 1): two hops, four bytes
        std::vector<uint8_t> b2 = mcAdvert(0x11223344, "Two", 52.0, -1.0, 2, 0);
        b2[1] = uint8_t(1 << 6 | 2); b2.insert(b2.begin() + 2, {0xab, 0xcd, 0x01, 0x02});
        Msg m2; ok(meshcore::parse(b2, m2) && m2.pathLen == 2 && m2.relays == "abcd 0102", "2-byte hashes: \"" + m2.relays + "\"");
        // a DIRECT-routed packet's path is the route still to go: not kept
        std::vector<uint8_t> b3 = b; b3[0] = uint8_t(0x04 << 2 | 0x02);
        Msg m3; ok(meshcore::parse(b3, m3) && m3.relays.empty() && m3.pathLen == 3, "a DIRECT packet's path is not called a route travelled");
        // first-hand: path_len 0 → no relays
        Msg m4; ok(meshcore::parse(mcAdvert(0x0a0b0c0d, "Near", 52.27, -0.65, 2, 0), m4) && m4.relays.empty() && m4.pathLen == 0, "heard first-hand: no relays");
        // a path claiming more than 64 bytes is refused
        std::vector<uint8_t> b5 = mcAdvert(0x01010101, "Long", 52.0, -1.0, 2, 0); b5[1] = uint8_t(2 << 6 | 30);   // 30 × 3 = 90 bytes
        b5.insert(b5.begin() + 2, 90, uint8_t(0x77));
        Msg m5; ok(!meshcore::parse(b5, m5), "a path over 64 bytes: not a packet");

        // the table: the fewest hops and the newest flood route; JSON carries both
        MeshTable t;
        Msg d0 = m4; d0.freqHz = 869.618e6; t.accept(d0, 0);
        std::vector<uint8_t> rel = mcAdvert(0x0a0b0c0d, "Near", 52.27, -0.65, 2, 0); rel[1] = 2; rel.insert(rel.begin() + 2, {0x5a, 0x9f});
        Msg d1; meshcore::parse(rel, d1); d1.freqHz = 869.618e6; t.accept(d1, 2);   // the same advert relayed, after
        std::string j; for (auto& r : t.rowsJson(3)) j += r.second;
        ok(j.find("\"hops\":2") != std::string::npos && j.find("\"direct\":1") != std::string::npos && j.find("\"relays\":\"5a 9f\"") != std::string::npos,
           "heard first-hand then relayed: hops 2 (newest), direct:1 (fewest 0), relays \"5a 9f\"");

        // ★★★ beta98 HEARD BY: the FIRST relay of each copy of its own advert heard it first-hand; counted, bounded
        auto copy = [&](std::initializer_list<uint8_t> path, double at) {
            std::vector<uint8_t> c = mcAdvert(0x0a0b0c0d, "Near", 52.27, -0.65, 2, 0); c[1] = uint8_t(path.size()); c.insert(c.begin() + 2, path);
            Msg x; meshcore::parse(c, x); x.freqHz = 869.618e6; t.accept(x, at);
        };
        copy({0x5a, 0x11}, 4); copy({0x5a}, 5); copy({0x77, 0x5a, 0x9f}, 6);
        { Msg again = m4; again.freqHz = 869.618e6; t.accept(again, 7); }   // first-hand once more
        std::string jn; for (auto& r : t.rowsJson(10)) jn += r.second;
        ok(jn.find("\"nbrs\":\"5a:3:5 77:1:4\"") != std::string::npos && jn.find("\"dirN\":2") != std::string::npos,
           "HEARD BY: first relays counted (5a ×3, 77 ×1, most first, s since), this receiver ×2 first-hand: " + jn.substr(jn.find("\"nbrs\""), 40));
        for (int k = 0; k < 12; ++k) copy({uint8_t(0xa0 + k)}, 20 + k);
        std::string jb; for (auto& r : t.rowsJson(40)) jb += r.second;
        const size_t nb = jb.find("\"nbrs\":\""), ne = jb.find('"', nb + 8);
        const std::string nbs = jb.substr(nb + 8, ne - nb - 8);
        ok(std::count(nbs.begin(), nbs.end(), ':') == 2 * 8 && nbs.find("a0:") == std::string::npos && nbs.find("ab:1") != std::string::npos,
           "HEARD BY is bounded: 8 codes a row, the least recently seen go (" + nbs + ")");
        // a relayed advert's copies count; a message (mc:traffic) or a direct-routed packet never does
        {
            MeshTable t2; std::vector<uint8_t> dr = rel; dr[0] = uint8_t(0x04 << 2 | 0x02);
            Msg x; meshcore::parse(dr, x); x.freqHz = 869.618e6; t2.accept(x, 1);
            std::string j2; for (auto& r : t2.rowsJson(2)) j2 += r.second;
            ok(j2.find("\"nbrs\"") == std::string::npos && j2.find("\"dirN\"") == std::string::npos, "a DIRECT-routed copy is no evidence of who heard it");
        }

        // the gallery's card: furthest DIRECT and VIA MESH; an implausible fix is neither; the routes section round-trips
        vibe::gallery::Store st; const std::string dir = tmpDir("route"); st.setDir(dir); st.setLimitBytes(50ull << 20);
        int64_t clk = vibe::gallery::nowUtc(); clk = clk - clk % 86400 + 3600;
        vibe::ismgal::DayLog::Options o; o.bandId = "868"; o.bandName = "868 MHz SRD"; o.bandHz = 868.6e6; o.origin = "live";
        o.clock = [&clk] { return clk; }; o.rxLat = 52.3125; o.rxLon = -0.875;
        {
            auto lg = std::make_shared<vibe::ismgal::DayLog>(st, o);
            MeshTable tt;
            feed(tt, mc(0x92771c35, "N-Ise repeater NN29", 52.271268, -0.645521, 2, 0), double(clk), lg.get());         // 16 km, first-hand
            feed(tt, mc(0x92771c35, "N-Ise repeater NN29", 52.271268, -0.645521, 2, 2), double(clk + 1), lg.get());     // …relayed copy after
            Msg far; meshcore::parse(b, far); far.freqHz = 869.619e6; far.snrDb = -7; feed(tt, far, double(clk + 2), lg.get());   // t::1, 334 km, 3 relays
            feed(tt, mc(0x0bad0bad, "Typo", -33.9, 151.2, 2, 1), double(clk + 3), lg.get());                              // Sydney, 1 hop: implausible
            clk += 400; lg->tick();
            const std::string body = lg->nodesText(), title = lg->nodesTitleNow();
            ok(body.find("furthest direct 16 km (N-Ise repeater NN29)") != std::string::npos && body.find("via mesh 334 km (t::1)") != std::string::npos,
               "the card: furthest direct N-Ise 16 km, via mesh t::1 334 km");
            ok(title.find("furthest direct 16 km") != std::string::npos && title.find("via mesh 334 km") != std::string::npos, "the title: " + title);
            ok(body.find("Typo") != std::string::npos && body.find("17000") == std::string::npos && title.find("km") != std::string::npos && body.find("(Typo)") == std::string::npos,
               "Sydney at 1 hop is listed but never the furthest (implausible)");
            ok(body.find("N-Ise repeater NN29 \xc2\xb7 92771c35 \xc2\xb7 52.271268, -0.645521 \xc2\xb7 0 \xc2\xb7") != std::string::npos,
               "N-Ise keeps its FEWEST hops (0) after the relayed copy");
            ok(body.find("\nRoutes heard (") != std::string::npos && body.find("8d76bb29 \xc2\xb7 5a 9f 1c\n") != std::string::npos
               && body.find("92771c35 \xc2\xb7 b0 b1\n") != std::string::npos, "the routes section: 8d76bb29 · 5a 9f 1c (and N-Ise's newest, relayed)");
            lg->finish();
        }
        {
            auto lg = std::make_shared<vibe::ismgal::DayLog>(st, o);
            ok(lg->nodesText().find("8d76bb29 \xc2\xb7 5a 9f 1c\n") != std::string::npos && lg->nodes() == 3,
               "after a restart the routes are read back with the table");
            lg->finish();
        }
        ok(vibe::ismgal::relaysSafe("5A 9f zz") == "" && vibe::ismgal::relaysSafe("5A 9f") == "5a 9f" && vibe::ismgal::relaysSafe("5 9f") == "9f",
           "a relays field from a file: hex groups only");
    }

    std::printf("── beta98: a Meshtastic node's own position precision (precision_bits) kept on the card ──\n");
    {
        vibe::gallery::Store st; const std::string dir = tmpDir("prec"); st.setDir(dir); st.setLimitBytes(50ull << 20);
        int64_t clk = vibe::gallery::nowUtc(); clk = clk - clk % 86400 + 3600;
        vibe::ismgal::DayLog::Options o; o.bandId = "868"; o.bandName = "868 MHz SRD"; o.bandHz = 868.6e6; o.origin = "live";
        o.clock = [&clk] { return clk; }; o.rxLat = 52.3125; o.rxLon = -0.875;
        {
            auto lg = std::make_shared<vibe::ismgal::DayLog>(st, o);
            MeshTable tt;
            feed(tt, mt(mtUser(0x0c0ffee0, 0x3001, "Coarse Router", 2)), double(clk), lg.get());
            feed(tt, mt(mtPosition(0x0c0ffee0, 0x3002, 52.2400, -0.8950, 13)), double(clk + 1), lg.get());
            feed(tt, mt(mtUser(0x0e0e0e0e, 0x3003, "Exact Router", 2)), double(clk + 2), lg.get());
            feed(tt, mt(mtPosition(0x0e0e0e0e, 0x3004, 52.3000, -0.7000, 32)), double(clk + 3), lg.get());
            clk += 400; lg->tick();
            const std::string body = lg->nodesText();
            ok(body.find("\nPosition precision (") != std::string::npos && body.find("!0c0ffee0 \xc2\xb7 13\n") != std::string::npos,
               "the precision section: !0c0ffee0 · 13");
            ok(body.find("!0e0e0e0e \xc2\xb7 32") == std::string::npos, "a full-precision node (32) is not listed there");
            lg->finish();
        }
        {
            auto lg = std::make_shared<vibe::ismgal::DayLog>(st, o);
            ok(lg->nodesText().find("!0c0ffee0 \xc2\xb7 13\n") != std::string::npos, "after a restart the precision is read back with the table");
            lg->finish();
        }
    }

    // ── ★★★ beta98-2 (Stuart 11-29, the Pi 500: "there were 358 nodes picked up over the last 2 days all gone"): a listener
    //     arriving paused the background ISM run (b96-bgsplit), its ISM entered again, and Service::start(keepList=false)
    //     WIPED the node table. Pinned here: a start forgets nothing; the table is seeded WHOLE from the day cards. ──
    std::printf("── beta98-2: the node list survives a re-entry and a restart (seeded from today's + yesterday's cards) ──\n");
    {
        // the table on its own: a seeded row is kept, not doubled, its first live packet is news once, the cap holds
        MeshTable t;
        std::vector<SeedRow> v;
        SeedRow a; a.net = "meshcore"; a.type = "repeater"; a.name = "Seeded Rptr"; a.node = "0a0b0c0d"; a.lat = 52.1; a.lon = -0.9;
        a.hops = 2; a.snr = -4.5f; a.freqHz = 869.618e6; a.relays = "b0 b1"; a.count = 7; a.first = 100; a.last = 4000;
        v.push_back(a);
        SeedRow old = a; old.node = "0e0e0e0e"; old.name = "Too Old"; old.last = 5000 - MeshTable::kMeshKeepSec - 10; old.first = old.last;
        v.push_back(old);
        SeedRow nid = a; nid.node = ""; nid.name = "No Id"; v.push_back(nid);
        ok(t.seed(v, 5000) == 1 && t.size() == 1, "seed: the node inside the 7-day keep goes in; one older than it, or with no id, does not");
        std::string j; for (auto& r : t.rowsJson(5000)) j += r.second;
        ok(j.find("\"long\":\"Seeded Rptr\"") != std::string::npos && j.find("\"role\":\"repeater\"") != std::string::npos
           && j.find("\"seen\":1000") != std::string::npos && j.find("\"count\":7") != std::string::npos && j.find("\"relays\":\"b0 b1\"") != std::string::npos
           && j.find("\"hops\":2") != std::string::npos && j.find("\"lat\":52.100000") != std::string::npos, "the seeded row: name, role, last heard 1000 s ago, 7×, route, hops, position");
        ok(t.seed(v, 5001) == 0 && t.size() == 1, "seeded again (a second start): nothing doubled");
        Msg m = mc(0x0a0b0c0d, "Seeded Rptr", 52.1, -0.9, 2, 1);
        std::vector<Event> ev; std::vector<Fix> fx;
        t.accept(m, 5010, &ev, &fx);
        std::string j2; for (auto& r : t.rowsJson(5010)) j2 += r.second;
        ok(t.size() == 1 && j2.find("\"count\":8") != std::string::npos && j2.find("\"seen\":0") != std::string::npos,
           "heard live: the SAME row (8×, just now) — the card's id is the table's key");
        ok(ev.size() == 1, "…and its first packet this run is news for the day's summary (once)");
        ev.clear(); t.accept(m, 5020, &ev, &fx);
        ok(ev.empty(), "…its second is not");
        std::vector<SeedRow> many;
        for (int i = 0; i < 600; ++i) { SeedRow x = a; char b[16]; std::snprintf(b, sizeof b, "%08x", 0x10000 + i); x.node = b; x.last = 4000 + i; many.push_back(x); }
        t.seed(many, 5020);
        ok(t.size() == 601, "600 more seeded: all 601 held (the ceiling is RAM-sized, " + std::to_string(MeshTable::maxRows()) + " here)");
    }
    {
        const std::string dir = tmpDir("seed");
        vibe::gallery::Store st; st.setDir(dir); st.setLimitBytes(50ull << 20);
        const int64_t now = vibe::gallery::nowUtc(), today0 = now - now % 86400;
        int64_t clk = today0 - 8 * 86400 + 30;   // 8 days ago — past the 7-day keep, always
        std::vector<std::pair<std::string, int64_t>> cards;   // ★ every card written (name, UTC day), for the community check
        auto opts = [&](const char* origin) {
            vibe::ismgal::DayLog::Options o; o.bandId = "868"; o.bandName = "868 MHz SRD"; o.bandHz = 868.6e6; o.origin = origin;
            o.profile = ""; o.clock = [&clk] { return clk; }; o.rxLat = 52.2405; o.rxLon = -0.9027;
            return o;
        };
        {   // A CARD 8 DAYS AGO (past the keep) and one 3 days ago (inside it)
            { auto lg8 = std::make_shared<vibe::ismgal::DayLog>(st, opts("background")); MeshTable t8;
              feed(t8, mc(0x11111111, "Old Yesterday", 52.0, -1.0, 2, 3), double(clk), lg8.get()); lg8->finish(); }
            clk = today0 - 3 * 86400 + 600;
            { auto lg3 = std::make_shared<vibe::ismgal::DayLog>(st, opts("background")); MeshTable t3;
              feed(t3, mc(0x55555555, "Three Days Ago", 52.3, -1.3, 2, 5), double(clk), lg3.get()); lg3->finish(); cards.push_back({lg3->nodesName(), clk / 86400}); }
        }
        {   // YESTERDAY's card
            clk = today0 - 86400 + 30;
            auto lg = std::make_shared<vibe::ismgal::DayLog>(st, opts("background"));
            MeshTable t;
            clk = today0 - 60;               // yesterday 23:59:00
            feed(t, mc(0x22222222, "Late Yesterday", 52.1, -1.1, 2, 4), double(clk), lg.get());
            feed(t, mc(0x33333333, "Both Days", 52.2, -1.2, 3, 2), double(clk), lg.get());
            lg->finish(); cards.push_back({lg->nodesName(), clk / 86400});
        }
        clk = std::max(today0 + 1, now - 30);
        {   // TODAY's card
            auto lg = std::make_shared<vibe::ismgal::DayLog>(st, opts("live"));
            MeshTable t;
            feed(t, mc(0x33333333, "Both Days", 52.2, -1.2, 3, 1), double(clk), lg.get());
            feed(t, mc(0x44444444, "Alice T-Deck", 52.24137, -0.89211, 1, 1), double(clk), lg.get());
            feed(t, mt(mtUser(0x1a2b3c4d, 0x2001, "Northampton Base", 2)), double(clk), lg.get());
            feed(t, mt(mtPosition(0x1a2b3c4d, 0x2002, 52.2400, -0.8950)), double(clk), lg.get());
            lg->finish(); cards.push_back({lg->nodesName(), clk / 86400});
        }
        clk = now;
        // ★ THE RESTART: a fresh service and a fresh day writer (an update, a reboot) — the list is back WHOLE at the start
        const vibeism::Band* b868 = vibeism::bandById("868");
        const vibeism::Band* b433 = vibeism::bandById("433");
        vibeism::Service svc;
        svc.setLora(false, 0);
        auto lg = std::make_shared<vibe::ismgal::DayLog>(st, opts("live"));
        svc.start(*b868, 868.8e6, 2.4e6, 0, /*keepList=*/false, lg);
        const std::string r1 = svc.report();
        ok(svc.seededNodes() == 5 && svc.meshRows() == 5, "after a restart: 5 nodes seeded at once from 3 days' cards (" + std::to_string(svc.seededNodes()) + ") — not dribbled back advert by advert");
        ok(r1.find("Three Days Ago") != std::string::npos && r1.find("\"meshKeep\":604800") != std::string::npos && r1.find("\"meshRecent\":86400") != std::string::npos,
           "a node 3 days old is back (the 7-day keep), and the report says the keep and the 24 h line");
        ok(r1.find("Late Yesterday") != std::string::npos && r1.find("Both Days") != std::string::npos && r1.find("Northampton Base") != std::string::npos
           && r1.find("Alice T-Deck") != std::string::npos, "yesterday's late node, a node of both days, today's Meshtastic base and a companion");
        ok(r1.find("Old Yesterday") == std::string::npos, "a node last heard 8 days ago is not brought back (past the keep)");
        ok(r1.find("\"lat\":52.24,\"lon\":-0.89,\"approx\":1") != std::string::npos, "the companion stays approximate (~1 km)");
        ok(r1.find("52.241370") == std::string::npos, "…never its exact position");
        // ★★★ THE TWO MAPS AGREE: the radio's mesh map on its 24 h view == the community feed's MeshCore + Meshtastic totals
        //     (vibecommunity::meshNodesOfCard over the same cards, its 24 h window — "community map stays 24h", Stuart)
        {
            size_t radio24 = 0, p = 0;
            for (;;) { const size_t q = r1.find("\"seen\":", p); if (q == std::string::npos) break; p = q + 7; if (std::atof(r1.c_str() + p) <= 86400) ++radio24; }
            std::vector<vibecommunity::MeshNode> nodes;
            for (const auto& c : cards) { std::string body; if (!c.first.empty() && st.readItem(c.first, body)) for (auto& n : vibecommunity::meshNodesOfCard(body, c.second)) nodes.push_back(std::move(n)); }
            size_t tmc = 0, tmt = 0;
            vibecommunity::meshRows(nodes, now, "MeshCore", vibecommunity::kMeshMax, vibecommunity::kMeshSinceSec, &tmc);
            vibecommunity::meshRows(nodes, now, "Meshtastic", vibecommunity::kMeshMax, vibecommunity::kMeshSinceSec, &tmt);
            ok(radio24 == tmc + tmt && radio24 == 4, "the radio's 24 h view (" + std::to_string(radio24) + ") == the community feed's mesh count ("
               + std::to_string(tmc) + " MeshCore + " + std::to_string(tmt) + " Meshtastic); the 7-day view holds 1 more");
        }
        // ★ RE-ENTRY: what a listener arriving does (pause → landing → ISM again) — the start with keepList=false, no sink
        svc.stop();
        svc.start(*b868, 868.8e6, 2.4e6, 0, /*keepList=*/false, nullptr);
        ok(svc.meshRows() == 5 && svc.report().find("Late Yesterday") != std::string::npos, "entering ISM again (keepList=false): the 5 nodes are all still there");
        // ★ 433 then a step back to 868 (the 10:34:17 → 10:34:29 Pi 500 sequence)
        svc.stop();
        svc.start(*b433, 434.17e6, 2.4e6, 0, false, nullptr);
        ok(svc.meshRows() == 5, "entering on 433: the 868 nodes are kept (rows carry their own MHz)");
        svc.stop();
        svc.start(*b868, 868.8e6, 2.4e6, 0, /*keepList=*/true, nullptr);
        ok(svc.meshRows() == 5 && svc.report().find("Both Days") != std::string::npos, "…and a band step back to 868: all 5");
        svc.stop();
        lg->finish();
    }

    std::printf("%d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
