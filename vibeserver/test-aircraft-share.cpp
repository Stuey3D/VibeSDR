// test-aircraft-share.cpp — V12 2026-11-16 THE SHARED AIRCRAFT TABLE (vibe_aircraft_share.h): one row per aircraft from every
// radio on the machine — ADS-B, ACARS, VDL2, HFDL, ADS-C — merged by ICAO address, else registration, else flight ID; the
// sources each row was heard by; bounded (cap() rows — the box's RAM share, vibe_map_ceiling.h — a fixed file); in memory without a directory; several PROCESSES writing
// at once under the lock; the datalink table's provider (vibe_avi_service.h Tracker::shareSince); the JSON the map reads.
// docs/v12/AVIATION.md §The shared table.
#include "vibe_avi_service.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

static int g_pass = 0, g_fail = 0;
#define CHECK(c, ...) do { if (c) ++g_pass; else { ++g_fail; std::printf("   FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

using namespace vibeavshare;

static Update adsb(uint32_t icao, const char* call, const char* reg, int64_t ms, double lat = NAN, double lon = NAN) {
    Update u; u.icao = icao; u.flight = call; u.reg = reg ? reg : ""; u.srcMask = 1 << kAdsb; u.srcMs[kAdsb] = ms; u.heardMs = ms; u.count = 3;
    if (lat == lat) { u.hasPos = true; u.lat = lat; u.lon = lon; u.posMs = ms; u.posSrc = kAdsb; u.hasAlt = true; u.altFt = 36000; u.hasTrk = true; u.trk = 90; u.hasGs = true; u.gs = 450; }
    return u;
}
static Update dl(int src, uint32_t icao, const char* reg, const char* flight, int64_t ms) {
    Update u; u.icao = icao; u.reg = reg ? reg : ""; u.flight = flight ? flight : ""; u.srcMask = uint8_t(1 << src); u.srcMs[src] = ms; u.heardMs = ms; u.count = 1;
    u.label = "H1"; u.via = src == kVdl2 ? "VDL2 136.975" : src == kAcars ? "ACARS 131.725" : "HFDL 8977 Reykjavik";
    return u;
}
static const Row* find(const std::vector<Row>& v, uint32_t icao) { for (const auto& r : v) if (r.icao == icao) return &r; return nullptr; }
static const Row* findReg(const std::vector<Row>& v, const char* reg) { for (const auto& r : v) if (regKey(r.reg) == regKey(reg)) return &r; return nullptr; }

static std::string tmpDir() {
    char t[] = "/tmp/avshareXXXXXX";
    const char* d = mkdtemp(t);
    return d ? d : "";
}

int main(int argc, char** argv) {
    // ★ beta98-2 the row ceiling comes from the box's RAM: these tests run as the SMALLEST box (256 MB → 2 048 rows), the
    //   children (§5) too — the environment is inherited. §6b below checks the busy-day ceilings at other sizes.
    ::setenv("VIBE_MAP_RAM_MB", "256", 1);
    // ★ the multi-process writer (§5) re-runs this binary as a child: `--child dir n src`
    if (argc == 5 && !std::strcmp(argv[1], "--child")) {
        Table t; t.setDir(argv[2]);
        const int n = std::atoi(argv[3]), src = std::atoi(argv[4]);
        const int64_t base = wallMs();
        for (int round = 0; round < 20; ++round) {
            std::vector<Update> ups;
            for (int i = 0; i < n; ++i) {
                Update u = src == kAdsb ? adsb(0x400000u + (uint32_t)i, "", "", base + round, 50 + i * 0.01, -1 - i * 0.01)
                                        : dl(src, 0x400000u + (uint32_t)i, "", "", base + round);
                ups.push_back(u);
            }
            t.write(ups, {}, base + round);
        }
        return 0;
    }
    std::printf("test-aircraft-share\n");
    const int64_t T = 1800000000000LL;   // a fixed wall clock (ms)

    // ── 1. merge by ICAO address: ADS-B (address + database registration) and VDL2 (address + ACARS registration) ──
    {
        std::printf("── 1. ADS-B and VDL2 on one aircraft (address) ──\n");
        std::vector<Row> rows(cap());
        mergeInto(rows, { adsb(0x4CA97B, "RYR12AB", "EI-EST", T, 53.3, -2.2) }, T);
        mergeInto(rows, { dl(kVdl2, 0x4CA97B, "EI-EST", "FR1234", T + 5000) }, T + 5000);
        int used = 0; for (auto& r : rows) used += r.used;
        const Row* r = find(rows, 0x4CA97B);
        CHECK(used == 1 && r, "one row (got %d)", used);
        CHECK(r && r->srcMask == ((1 << kAdsb) | (1 << kVdl2)), "both sources: mask %d", r ? r->srcMask : -1);
        CHECK(r && r->reg == "EI-EST" && r->flight == "FR1234", "the newest flight (VDL2's) and the registration: %s %s", r ? r->reg.c_str() : "", r ? r->flight.c_str() : "");
        CHECK(r && (r->flags & 1) && r->posSrc == kAdsb && std::fabs(r->lat - 53.3) < 1e-6 && r->altFt == 36000, "ADS-B's position kept (VDL2 had none)");
        CHECK(r && r->srcMs[kAdsb] == T && r->srcMs[kVdl2] == T + 5000 && r->lastMs == T + 5000, "when each source heard it");
        CHECK(r && r->label == "H1" && r->via == "VDL2 136.975" && r->count == 4, "label, via, count %u", r ? r->count : 0);
    }
    // ── 2. ACARS first (registration only), then ADS-B (address + registration): one row, adopted ──
    {
        std::printf("── 2. ACARS (registration) then ADS-B (address + registration) ──\n");
        std::vector<Row> rows(cap());
        mergeInto(rows, { dl(kAcars, 0, ".G-EZWK", "U22416", T) }, T);
        mergeInto(rows, { adsb(0x406B90, "EZY45KL", "G-EZWK", T + 1000, 51.5, -0.4) }, T + 1000);
        int used = 0; for (auto& r : rows) used += r.used;
        const Row* r = find(rows, 0x406B90);
        CHECK(used == 1 && r && r->srcMask == ((1 << kAdsb) | (1 << kAcars)), "one row with both: used %d mask %d", used, r ? r->srcMask : -1);
        CHECK(r && regKey(r->reg) == "GEZWK", "the registration's key ignores dots and hyphens (%s)", r ? r->reg.c_str() : "");
    }
    // ── 3. two rows that turn out to be one: HFDL logon (address) + an ACARS-only row, joined by a VDL2 frame with both ──
    {
        std::printf("── 3. two rows absorbed into one ──\n");
        std::vector<Row> rows(cap());
        mergeInto(rows, { dl(kAcars, 0, "D-AIJH", "LH400", T) }, T);
        Update h = dl(kHfdl, 0x3C6548, "", "DLH400", T + 1000);
        h.hasPos = true; h.lat = 60.1; h.lon = -20.5; h.posMs = T + 1000; h.posSrc = kAdsc; h.srcMask |= 1 << kAdsc; h.srcMs[kAdsc] = T + 1000;
        mergeInto(rows, { h }, T + 1000);
        int used = 0; for (auto& r : rows) used += r.used;
        CHECK(used == 2, "two rows before the join (got %d)", used);
        mergeInto(rows, { dl(kVdl2, 0x3C6548, "D-AIJH", "", T + 2000) }, T + 2000);
        used = 0; for (auto& r : rows) used += r.used;
        const Row* r = find(rows, 0x3C6548);
        CHECK(used == 1, "one row after the join (got %d)", used);
        CHECK(r && r->srcMask == ((1 << kAcars) | (1 << kHfdl) | (1 << kVdl2) | (1 << kAdsc)), "ACARS + HFDL + VDL2 + ADS-C: mask %d", r ? r->srcMask : -1);
        CHECK(r && (r->flags & 1) && r->posSrc == kAdsc && std::fabs(r->lat - 60.1) < 1e-6, "the ADS-C position survives the join");
        CHECK(r && r->reg == "D-AIJH", "the registration from the ACARS row");
    }
    // ── 4. never across two addresses: same flight / registration, different ICAO = two rows ──
    {
        std::printf("── 4. no merge across two addresses ──\n");
        std::vector<Row> rows(cap());
        mergeInto(rows, { dl(kHfdl, 0x111111, "", "ABC123", T), dl(kHfdl, 0x222222, "", "ABC123", T + 1) }, T + 1);
        mergeInto(rows, { adsb(0x333333, "X", "N123AB", T), adsb(0x444444, "Y", "N123AB", T + 1) }, T + 1);
        int used = 0; for (auto& r : rows) used += r.used;
        CHECK(used == 4, "four rows (got %d)", used);
        // flight alone joins a flight-only row
        std::vector<Row> r2(cap());
        mergeInto(r2, { dl(kHfdl, 0, "", "BAW117", T) }, T);
        mergeInto(r2, { dl(kHfdl, 0x400F11, "", "BAW117", T + 9) }, T + 9);
        used = 0; for (auto& r : r2) used += r.used;
        CHECK(used == 1 && find(r2, 0x400F11), "a flight-only row adopts the logon's address (rows %d)", used);
    }
    // ── 5. the newest position wins, with its source ──
    {
        std::printf("── 5. the newest position ──\n");
        std::vector<Row> rows(cap());
        mergeInto(rows, { adsb(0x4CA000, "A", "", T, 52.0, 1.0) }, T);
        Update late = dl(kVdl2, 0x4CA000, "", "", T + 60000); late.hasPos = true; late.lat = 54.0; late.lon = 2.0; late.posMs = T + 60000; late.posSrc = kVdl2; late.posTime = "21:20:00";
        mergeInto(rows, { late }, T + 60000);
        const Row* r = find(rows, 0x4CA000);
        CHECK(r && r->posSrc == kVdl2 && std::fabs(r->lat - 54.0) < 1e-6 && r->posTime == "21:20:00" && !(r->flags & 4), "a later datalink fix replaces ADS-B's (no track carried over)");
        Update old = adsb(0x4CA000, "A", "", T + 30000, 50.0, 0.0);
        mergeInto(rows, { old }, T + 60001);
        r = find(rows, 0x4CA000);
        CHECK(r && std::fabs(r->lat - 54.0) < 1e-6, "an OLDER fix arriving later does not");
    }
    // ── 6. bounded: expiry after an hour, eviction of the longest unheard when full ──
    {
        std::printf("── 6. bounded ──\n");
        std::vector<Row> rows(cap());
        std::vector<Update> ups;
        const uint32_t n = cap() + 476;
        for (uint32_t i = 0; i < n; ++i) ups.push_back(adsb(0x500000 + i, "", "", T + i));
        mergeInto(rows, ups, T + n);
        int used = 0; for (auto& r : rows) used += r.used;
        CHECK(used == (int)cap(), "%u aircraft → %d rows (the cap, %u at 256 MB)", n, used, cap());
        CHECK(!find(rows, 0x500000) && find(rows, 0x500000 + n - 1), "the longest unheard gave its slot up");
        mergeInto(rows, {}, T + n + (kKeepSec + 1) * 1000);
        used = 0; for (auto& r : rows) used += r.used;
        CHECK(used == 0, "an hour unheard frees every slot (left %d)", used);
    }
    // ── 6b. ★★★ beta98-2 THE BUSY DAY (Stuart 11-29): 3 000 aircraft at once all kept on a 1 GB box; the ceiling per RAM ──
    {
        std::printf("── 6b. busy day ──\n");
        struct { uint64_t mb; uint32_t want; } sizes[] = { { 256, 2048 }, { 512, 4096 }, { 1024, 8192 }, { 4096, 16384 }, { 128, 1024 } };
        for (const auto& z : sizes) {
            vibe::mapceil::setRamMbForTest(z.mb);
            std::printf("   %5llu MB → %5u rows, file %.2f MB\n", (unsigned long long)z.mb, cap(), fileBytes() / 1048576.0);
            CHECK(cap() == z.want, "%llu MB → %u rows (want %u), file %.1f MB", (unsigned long long)z.mb, cap(), z.want, fileBytes() / 1048576.0);
            CHECK(fileBytes() <= (z.mb << 20) / 64, "%llu MB: the file is ≤ 1/64 of RAM", (unsigned long long)z.mb);
        }
        vibe::mapceil::setRamMbForTest(1024);
        Table t;   // in memory: the same bytes as the file
        std::vector<Update> ups;
        for (uint32_t i = 0; i < 3000; ++i) ups.push_back(adsb(0x600000 + i, "", "", T + i, 40 + i * 0.001, -3 + i * 0.001));
        const auto t0 = std::chrono::steady_clock::now();
        t.write(ups, {}, T + 3000);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        const auto all = t.read(T + 3000, 0);
        std::printf("   3000 aircraft at 1 GB: %zu read back, first write %.1f ms, cap %u\n", all.size(), ms, cap());
        CHECK(all.size() == 3000, "3000 aircraft → %zu read back (none hidden), first write %.1f ms", all.size(), ms);
        vibe::mapceil::setRamMbForTest(0);   // back to the environment's 256 MB
    }
    // ── 7. the file: exact size, read back, corrupt → re-made; memory without a directory ──
    {
        std::printf("── 7. the file and the memory table ──\n");
        const std::string d = tmpDir();
        Table t; t.setDir(d);
        t.write({ adsb(0x4CA97B, "RYR12AB", "EI-EST", T, 53.3, -2.2) }, { { 3, T, 8977 } }, T);
        t.write({ dl(kVdl2, 0x4CA97B, "EI-EST", "FR1234", T + 1000) }, {}, T + 1000);
        struct stat st{};
        CHECK(::stat((d + "/" + kFile).c_str(), &st) == 0 && (uint64_t)st.st_size == fileBytes(), "the file is exactly %llu bytes (got %lld)",
              (unsigned long long)fileBytes(), (long long)st.st_size);
        std::vector<GsHeard> gs;
        auto v = t.read(T + 2000, 0, &gs);
        CHECK(v.size() == 1 && v[0].srcMask == ((1 << kAdsb) | (1 << kVdl2)), "read back: one row, both sources");
        CHECK(gs.size() == 1 && gs[0].id == 3 && gs[0].khz == 8977, "the ground station heard");
        CHECK(t.read(T + 2000, T + 1500).empty(), "?since leaves out what was heard before it");
        { FILE* f = std::fopen((d + "/" + kFile).c_str(), "r+b"); if (f) { std::fwrite("garbage!", 1, 8, f); std::fclose(f); } }
        CHECK(t.read(T + 2000, 0).empty(), "a corrupt file reads as empty");
        CHECK(::stat((d + "/" + kFile).c_str(), &st) == 0 && (uint64_t)st.st_size == fileBytes(), "…and is re-made at its size");
        t.reset(); ::rmdir(d.c_str());
        Table m;
        m.write({ adsb(0x4CA97B, "A", "", T, 1, 1) }, {}, T);
        CHECK(m.read(T + 1, 0).size() == 1, "no directory: the same table in memory");
    }
    // ── 8. four PROCESSES writing at once (two ADS-B radios, VDL2, HFDL — 200 aircraft each), under the lock ──
    {
        std::printf("── 8. four processes at once ──\n");
        const std::string d = tmpDir();
        const int srcs[4] = { kAdsb, kVdl2, kHfdl, kAcars };
        pid_t kids[4];
        for (int k = 0; k < 4; ++k) {
            kids[k] = fork();
            if (kids[k] == 0) { char n[8], s[8]; std::snprintf(n, sizeof n, "200"); std::snprintf(s, sizeof s, "%d", srcs[k]);
                                execl(argv[0], argv[0], "--child", d.c_str(), n, s, (char*)nullptr); _exit(127); }
        }
        int okKids = 0;
        for (int k = 0; k < 4; ++k) { int st = 0; waitpid(kids[k], &st, 0); okKids += WIFEXITED(st) && WEXITSTATUS(st) == 0; }
        Table t; t.setDir(d);
        auto v = t.read(wallMs(), 0);
        int all = 0;
        for (const auto& r : v) all += r.srcMask == ((1 << kAdsb) | (1 << kVdl2) | (1 << kHfdl) | (1 << kAcars));
        CHECK(okKids == 4, "the four writers finished (%d)", okKids);
        CHECK(v.size() == 200 && all == 200, "200 aircraft, every one with all four sources (rows %zu, complete %d)", v.size(), all);
        int counts = 0; for (const auto& r : v) counts += r.count == 20 * 3 + 20 * 3;
        CHECK(counts == 200, "every write counted (ADS-B 60 + 3 × 20 datalink each): %d", counts);
        t.reset(); ::rmdir(d.c_str());
    }
    // ── 9. the datalink table's provider: VDL2 + ACARS + HFDL through vibe_avi_service.h's Tracker ──
    {
        std::printf("── 9. the datalink table → updates ──\n");
        vibeavi::Tracker tr(true);
        const double now = T / 1000.0;
        vibevdl2::Frame f; f.src.type = 1; f.src.addr = 0x4CA97B; f.hz = 136.975e6; f.hasAcars = true; f.acarsCrcOk = true;
        f.acars.reg = "EI-EST"; f.acars.flight = "FR1234"; f.acars.label = "H1"; f.acars.text = "SECRET BODY"; f.acars.downlink = true;
        tr.addVdl2(f, now);
        vibeacars::Block b; b.reg = "G-EZWK"; b.flight = "U22416"; b.label = "QP"; b.text = "EGLLLEMD1015"; b.hz = 131.725e6; b.downlink = true;
        tr.addAcars(b, now + 1);
        vibehfdl::Message m; m.downlink = true; m.dstId = 3; m.icao = 0x406D4D; m.flight = "M38506"; m.lat = 51.0; m.lon = 3.3; m.hz = 8977e3;
        tr.addHfdl(m, now + 2);
        std::vector<Update> ups; std::vector<GsHeard> gs;
        tr.shareSince(0, ups, gs);
        CHECK(ups.size() == 3, "three rows → three updates (%zu)", ups.size());
        bool v = false, a = false, h = false, body = false;
        for (const auto& u : ups) {
            if (u.icao == 0x4CA97B && u.srcMask == (1 << kVdl2) && u.reg == "EI-EST" && u.via == "VDL2 136.975") v = true;
            if (u.reg == "G-EZWK" && u.srcMask == (1 << kAcars)) a = true;
            if (u.icao == 0x406D4D && u.srcMask == (1 << kHfdl) && u.hasPos && u.posSrc == kHfdl) h = true;
            if (u.label.find("SECRET") != std::string::npos || u.app.find("SECRET") != std::string::npos || u.via.find("SECRET") != std::string::npos) body = true;
        }
        CHECK(v && a && h, "VDL2 %d, ACARS %d, HFDL %d", v, a, h);
        CHECK(!body, "★ never a message body (even with bodies on)");
        CHECK(gs.size() == 1 && gs[0].id == 3, "the ground station heard");
        std::vector<Update> again; std::vector<GsHeard> g2;
        tr.shareSince(T + 5000, again, g2);
        CHECK(again.empty() && g2.empty(), "nothing new since: nothing handed over");
    }
    // ── 10. the JSON ──
    {
        std::printf("── 10. the JSON ──\n");
        std::vector<Row> rows(cap());
        mergeInto(rows, { adsb(0x4CA97B, "RYR12AB", "EI-EST", T, 53.3, -2.2), dl(kVdl2, 0x4CA97B, "EI-EST", "FR1234", T + 1000) }, T + 1000);
        Update q = dl(kAcars, 0, "G-\"QUOTE", "", T); mergeInto(rows, { q }, T + 1000);
        std::vector<Row> used; for (auto& r : rows) if (r.used) used.push_back(r);
        const std::string j = toJson(used, { { 3, T, 8977 } }, T + 2000, [](const std::string& l) { return std::string(vibeavi::labelName(l)); },
            [](int id, std::string& n, double& la, double& lo) { for (const auto& g : vibeavi::groundStations()) if (g.id == id) { n = g.name; la = g.lat; lo = g.lon; return true; } return false; });
        CHECK(j.find("\"key\":\"4CA97B\"") != std::string::npos && j.find("\"src\":[\"ADS-B\",\"VDL2\"]") != std::string::npos, "key and sources: %s", j.substr(0, 400).c_str());
        CHECK(j.find("\"srcAge\":{\"ADS-B\":2,\"VDL2\":1}") != std::string::npos, "the age of each source");
        CHECK(j.find("\"posSrc\":\"ADS-B\"") != std::string::npos && j.find("\"alt\":36000") != std::string::npos && j.find("\"trk\":90") != std::string::npos, "position fields");
        CHECK(j.find("\"labelName\":\"message to/from crew or ops\"") != std::string::npos, "the label's plain name");
        CHECK(j.find("\"name\":\"Reykjavik\"") != std::string::npos && j.find("\"khz\":8977") != std::string::npos, "the station");
        CHECK(j.find("G-\"QUOTE") == std::string::npos && j.find("G-\\\"QUOTE") != std::string::npos, "a quote reaches the JSON escaped, never raw");
        CHECK(j.find("\"key\":\"r:G\\\"QUOTE\"") != std::string::npos || j.find("\"key\":\"r:") != std::string::npos, "a registration-only row keyed r:");
    }
    // ── 11. beta88 ADS-B ONLY WHILE HEARD (Stuart, the Pi 500 in ACARS mode: "there should be 0 then") ──
    {
        std::printf("── 11. ADS-B counted only while heard; the radio's live stamp ──\n");
        const std::string d = tmpDir();
        Table t; t.setDir(d);
        int64_t live = -7;
        t.read(T, 0, nullptr, &live);
        CHECK(live == 0, "a new file: no radio has decoded ADS-B (%lld)", (long long)live);
        // 400F11 ADS-B now; 406B90 ADS-B 5 min ago (still kept: the hour); 4CA97B ADS-B 5 min ago + VDL2 now
        t.write({ adsb(0x406B90, "EZY45KL", "", T - 300000, 52.1, -1.1), adsb(0x4CA97B, "RYR12AB", "EI-EST", T - 300000, 53.3, -2.2) }, {}, T - 300000);
        t.write({ adsb(0x400F11, "BAW117", "", T, 52.4, -1.6), dl(kVdl2, 0x4CA97B, "EI-EST", "FR1234", T) }, {}, T, true);
        std::vector<GsHeard> gs;
        auto v = t.read(T + 1000, 0, &gs, &live);
        CHECK(v.size() == 3, "the hour keeps all three rows (%zu)", v.size());
        CHECK(live == T && adsbLiveNow(live, T + 1000), "the writer's ADS-B stamp is in the header (%lld)", (long long)live);
        int now = 0; for (const auto& r : v) now += adsbHeardNow(r, live, T + 1000);
        CHECK(now == 1, "ADS-B heard now: only 400F11 (%d)", now);
        std::string j = toJson(v, gs, T + 1000, nullptr, nullptr, live, false);
        CHECK(j.find("\"adsbLive\":1,\"adsbLast\":1,\"adsbNow\":1,\"adsbWin\":60") != std::string::npos, "the JSON's ADS-B state: %s", j.substr(0, 120).c_str());
        // the radio leaves ADS-B (no more stamps): after kAdsbLiveSec no radio is decoding it — the count is 0
        const int64_t later = T + (kAdsbLiveSec + 2) * 1000;
        t.write({ dl(kVdl2, 0x4CA97B, "EI-EST", "FR1234", later) }, {}, later, false);
        v = t.read(later, 0, &gs, &live);
        CHECK(live == T && !adsbLiveNow(live, later), "no stamp for %llds: no radio decoding ADS-B", (long long)kAdsbLiveSec + 2);
        now = 0; for (const auto& r : v) now += adsbHeardNow(r, live, later);
        CHECK(now == 0, "…and ADS-B heard now is 0, though 400F11 was heard %llds ago (%d)", (long long)kAdsbLiveSec + 2, now);
        j = toJson(v, gs, later, nullptr, nullptr, live, true);
        CHECK(j.find("\"adsbLive\":0,\"adsbLast\":12,\"adsbNow\":0") != std::string::npos && j.find("\"adsbOff\":1") != std::string::npos, "the JSON: %s", j.substr(0, 140).c_str());
        CHECK(toJson(v, gs, later).find("adsbLive") == std::string::npos, "no state given: no ADS-B fields (as before)");
        // the Sharer stamps the header with no aircraft at all while its ADS-B decoder runs
        CHECK(t.write({}, {}, later + 5000, true) == 0, "a stamp-only write changes no row");
        t.read(later + 5000, 0, nullptr, &live);
        CHECK(live == later + 5000, "…but stamps the header (%lld)", (long long)live);
        t.reset(); ::rmdir(d.c_str());
        Table m; int64_t ml = -1;
        m.write({}, {}, T, true); m.read(T, 0, nullptr, &ml);
        CHECK(ml == T, "the memory table (the app's one radio) carries the stamp too");
    }
    // ── 12. ★★★ beta96 WHICH RADIOS HEARD IT (the maps' OTHER RADIOS switch) and "first" (THIS SESSION) ──
    {
        std::printf("── 12. radios + first ──\n");
        const std::string d = tmpDir();
        Table t; t.setDir(d);
        vibe::logradio::setMine("aaaa0001");
        t.write({ adsb(0x111111, "ONE", "", T, 51, -1), adsb(0x222222, "TWO", "", T, 52, -1) }, {}, T);
        vibe::logradio::setMine("bbbb0002");
        t.write({ adsb(0x222222, "TWO", "", T + 5000, 52.1, -1), dl(kVdl2, 0x333333, "", "THREE", T + 5000) }, {}, T + 5000);
        t.write({ adsb(0x444444, "FEED", "", T + 6000, 53, -1) }, {}, T + 6000, false, "feed");   // ★ a feed: its own id
        vibe::logradio::setMine("");
        t.write({ adsb(0x555555, "NOID", "", T + 6000, 54, -1) }, {}, T + 6000);                  // ★ no id: untagged
        const auto v = t.read(T + 10000, 0);
        const auto reg = t.radioRegistry();
        CHECK(reg.size() == 3 && reg[0] == "aaaa0001" && reg[1] == "bbbb0002" && reg[2] == "feed", "the registry beside the file: %zu", reg.size());
        const Row* a1 = find(v, 0x111111); const Row* a2 = find(v, 0x222222); const Row* a3 = find(v, 0x333333);
        const Row* a4 = find(v, 0x444444); const Row* a5 = find(v, 0x555555);
        CHECK(a1 && a1->radios == 1u, "heard by the first radio only (%u)", a1 ? a1->radios : 99);
        CHECK(a2 && a2->radios == 3u, "heard by both: one row, both bits (%u)", a2 ? a2->radios : 99);
        CHECK(a3 && a3->radios == 2u, "the second radio's VDL2 (%u)", a3 ? a3->radios : 99);
        CHECK(a4 && a4->radios == 4u, "the feed's own bit (%u)", a4 ? a4->radios : 99);
        CHECK(a5 && a5->radios == 0u, "no id: untagged (%u)", a5 ? a5->radios : 99);
        const std::string j = toJson(v, {}, T + 10000, nullptr, nullptr, -1, false, nullptr, reg);
        CHECK(j.find("\"key\":\"222222\"") != std::string::npos && j.find("\"radios\":[\"aaaa0001\",\"bbbb0002\"]") != std::string::npos, "JSON: both radios named");
        CHECK(j.find("\"radios\":[\"feed\"]") != std::string::npos, "JSON: the feed named");
        { const size_t at = j.find("\"key\":\"555555\""); const size_t end = j.find('}', at);
          CHECK(at != std::string::npos && j.substr(at, end - at).find("radios") == std::string::npos, "JSON: an untagged row has no radios"); }
        { const size_t at = j.find("\"key\":\"222222\""); const size_t f = j.find("\"first\":", at);
          CHECK(f != std::string::npos && std::atoi(j.c_str() + f + 8) == 10, "JSON: first = 10 s since the first radio heard it (%d)", f != std::string::npos ? std::atoi(j.c_str() + f + 8) : -1); }
        CHECK(toJson(v, {}, T + 10000).find("\"radios\"") == std::string::npos, "no registry given: no radios (as before)");
        // a record an older build wrote (radios bytes zero) reads as unknown
        Rec old = toRec(*a1); std::memset(&old.radios, 0, sizeof old.radios);
        CHECK(fromRec(old).radios == 0, "an older record: unknown");
        CHECK(sizeof(Rec) <= kRecSize, "the record still fits %u bytes (%zu)", kRecSize, sizeof(Rec));
        t.reset(); ::unlink((d + "/radios.idx").c_str()); ::rmdir(d.c_str());
    }
    // ── 13. ★★ 11-28 the heading derived from two fixes of one source (Stuart: "with HFDL, UberSDR shows the planes pointing
    //        the correct direction when they have provided a couple of messages") ──
    {
        std::printf("── 13. derived heading ──\n");
        auto fix = [&](int src, uint32_t icao, int64_t ms, double lat, double lon) {
            Update u = dl(src, icao, nullptr, "BAW1", ms); u.hasPos = true; u.lat = lat; u.lon = lon; u.posMs = ms; u.posSrc = src; return u; };
        const double E = 0.5 / std::cos(55.25 * 3.14159265358979323846 / 180);   // 0.5 degree of latitude, as longitude here
        std::vector<Row> rows(cap());
        mergeInto(rows, { fix(kHfdl, 0x400001, T, 55.0, -20.0) }, T);
        const Row* r = find(rows, 0x400001);
        CHECK(r && !headingOf(*r).has, "one fix: no heading");
        mergeInto(rows, { fix(kHfdl, 0x400001, T + 600000, 55.5, -20.0 + E) }, T + 600000);
        r = find(rows, 0x400001);
        Heading h = r ? headingOf(*r) : Heading();
        CHECK(h.has && h.derived && std::fabs(h.deg - 45) < 1.5, "two HFDL fixes NE of each other: derived ~45 (%.1f)", h.deg);
        // a hop under 2 km keeps the heading it had (never recomputed from the jitter)
        mergeInto(rows, { fix(kHfdl, 0x400001, T + 660000, 55.505, -20.0 + E - 0.005) }, T + 660000);
        r = find(rows, 0x400001); h = r ? headingOf(*r) : Heading();
        CHECK(h.has && std::fabs(h.deg - 45) < 1.5, "a fix 1 km on (another way): the heading unchanged (%.1f)", h.deg);
        // two fixes 1 km apart on a fresh aircraft: nothing derived
        mergeInto(rows, { fix(kVdl2, 0x400002, T, 51.0, 0.0) }, T);
        mergeInto(rows, { fix(kVdl2, 0x400002, T + 60000, 51.009, 0.0) }, T + 60000);
        r = find(rows, 0x400002);
        CHECK(r && !headingOf(*r).has, "two VDL2 fixes 1 km apart: no derived heading");
        // the previous fix 31 min older: stale, nothing derived
        mergeInto(rows, { fix(kAcars, 0x400003, T, 50.0, 0.0) }, T);
        mergeInto(rows, { fix(kAcars, 0x400003, T + 31 * 60000, 51.0, 1.0) }, T + 31 * 60000);
        r = find(rows, 0x400003);
        CHECK(r && !headingOf(*r).has, "the previous fix over 30 min old: no derived heading");
        // an ACARS fix then a VDL2 fix: not the same source, nothing derived
        mergeInto(rows, { fix(kAcars, 0x400004, T, 50.0, 0.0) }, T);
        mergeInto(rows, { fix(kVdl2, 0x400004, T + 60000, 50.5, 0.5) }, T + 60000);
        r = find(rows, 0x400004);
        CHECK(r && !headingOf(*r).has, "ACARS then VDL2: different sources, no derived heading");
        // ADS-C covered too
        mergeInto(rows, { fix(kAdsc, 0x400005, T, 40.0, -40.0) }, T);
        mergeInto(rows, { fix(kAdsc, 0x400005, T + 900000, 39.0, -40.0) }, T + 900000);
        r = find(rows, 0x400005); h = r ? headingOf(*r) : Heading();
        CHECK(h.has && h.derived && std::fabs(h.deg - 180) < 0.5, "two ADS-C fixes due south: 180 (%.1f)", h.deg);
        // a REPORTED track wins: ADS-B with trk 90 after the HFDL pair
        mergeInto(rows, { adsb(0x400001, "BAW1", nullptr, T + 700000, 55.6, -19.0) }, T + 700000);
        r = find(rows, 0x400001); h = r ? headingOf(*r) : Heading();
        CHECK(h.has && !h.derived && std::fabs(h.deg - 90) < 0.01, "a reported track wins (%.1f, derived %d)", h.deg, (int)h.derived);
        CHECK(std::isnan(derivedTrack(kAdsb, 50, 0, T, kAdsb, 51, 0, T + 1000)), "ADS-B never derives");
        // the JSON: trk + trkSrc derived; the record keeps it across the file
        const std::string j = toJson(rows, {}, T + 900000);
        { const size_t at = j.find("\"key\":\"400005\""); const size_t end = j.find('}', at);
          const std::string one = at != std::string::npos ? j.substr(at, end - at) : "";
          CHECK(one.find("\"trk\":180,\"trkSrc\":\"derived\"") != std::string::npos, "aircraft.json: trk 180 + trkSrc derived (%s)", one.c_str()); }
        { const size_t at = j.find("\"key\":\"400001\""); const size_t end = j.find('}', at);
          CHECK(at != std::string::npos && j.substr(at, end - at).find("trkSrc") == std::string::npos, "a reported track is not marked derived"); }
        const Row back = fromRec(toRec(*find(rows, 0x400005)));
        CHECK(headingOf(back).derived && std::fabs(headingOf(back).deg - 180) < 0.5, "the derived heading survives the file record");
        Rec old = toRec(*find(rows, 0x400005)); old.flags &= ~kTrkDerived; old.dTrk = 0; old.dMs = 0;
        CHECK(!headingOf(fromRec(old)).has, "an older build's record (no flag): no heading");
        CHECK(sizeof(Rec) <= kRecSize, "the record still fits %u bytes (%zu)", kRecSize, sizeof(Rec));
    }
    // ── 14. the datalink table's own live report derives the same way ──
    {
        std::printf("── 14. the datalink live report ──\n");
        const double E = 0.5 / std::cos(55.25 * 3.14159265358979323846 / 180);
        vibeavi::Aircraft a; a.via = "HFDL 8977"; a.posSrc = "HFDL";
        vibeavi::setFix(a, 55.0, -20.0, 1000.0);
        CHECK(std::isnan(a.dTrk), "one fix: none");
        vibeavi::setFix(a, 55.5, -20.0 + E, 1600.0);
        CHECK(std::fabs(a.dTrk - 45) < 1.5, "two HFDL fixes NE: ~45 (%.1f)", a.dTrk);
        vibeavi::setFix(a, 55.505, a.lon, 1660.0);
        CHECK(std::fabs(a.dTrk - 45) < 1.5, "a 0.5 km hop keeps it (%.1f)", a.dTrk);
        vibeavi::setFix(a, 57.0, a.lon, 1660.0 + 31 * 60);
        CHECK(std::isnan(a.dTrk), "31 min later: stale, none");
        a.posSrc = "ADS-C"; vibeavi::setFix(a, 56.0, a.lon, 4000.0);
        CHECK(std::isnan(a.dTrk), "HFDL then ADS-C: different sources, none");
    }
    // ── 15. ★★ b101 HFDL messages a minute, server-wide (Stuart 12-02: "no messages per minute count though for HFDL") ──
    {
        std::printf("── 15. HFDL msg/min (the header's window) ──\n");
        const int64_t T0 = 1764670000000LL - (1764670000000LL % 60000);   // a minute's start
        HfdlWin w;
        CHECK(hfdlPerMin(w, T0) < 0, "a new file (an older build's zeros): no rate at all, never 0/min");
        // a decoder starts and hears 3 in its first 20 s: under a minute running, it is divided by a minute (never 9/min)
        hfdlFold(w, true, {}, T0);
        hfdlFold(w, true, { { uint32_t(T0 / 60000), 3 } }, T0 + 20000);
        CHECK(std::fabs(hfdlPerMin(w, T0 + 20000) - 3.0) < 1e-9, "20 s in, 3 heard: 3/min (%.2f)", hfdlPerMin(w, T0 + 20000));
        CHECK(std::fabs(hfdlPerMin(w, T0 + 25000) - 3.0) < 1e-9, "a read between folds: the same");
        // steady 12 a minute for 10 minutes, folded every 2 s (as the Sharer)
        HfdlWin s; const int64_t S0 = T0;
        for (int64_t t = S0; t <= S0 + 10 * 60000; t += 2000) {
            HfdlCounts add; if (t > S0 && (t / 1000) % 10 == 0) add.push_back({ uint32_t((t - 1000) / 60000), 2 });   // two every 10 s
            hfdlFold(s, true, add, t);
        }
        const double r10 = hfdlPerMin(s, S0 + 10 * 60000);
        CHECK(std::fabs(r10 - 12.0) < 0.8, "steady two every 10 s: ~12/min over the window (%.2f)", r10);
        // the antenna goes quiet: the rate falls within the window, and reaches 0 once it has passed (still decoding)
        for (int64_t t = S0 + 10 * 60000 + 2000; t <= S0 + 16 * 60000; t += 2000) hfdlFold(s, true, {}, t);
        CHECK(hfdlPerMin(s, S0 + 16 * 60000) == 0.0, "6 quiet minutes later: 0/min, still decoding (%.2f)", hfdlPerMin(s, S0 + 16 * 60000));
        // every decoder stopped: kHfdlLiveSec later no rate is said
        CHECK(hfdlPerMin(s, S0 + 16 * 60000 + (kHfdlLiveSec + 1) * 1000) < 0, "no decoder for > %llds: no rate", (long long)kHfdlLiveSec);
        // a new run later: the old run's minutes are not counted in it
        HfdlWin r; hfdlFold(r, true, { { uint32_t(T0 / 60000), 100 } }, T0 + 1000);
        hfdlFold(r, false, {}, T0 + 2000);
        hfdlFold(r, true, {}, T0 + 60000);   // 58 s with no live stamp = a new run
        CHECK(hfdlPerMin(r, T0 + 61000) == 0.0, "a new run forgets the last run's 100 (%.2f)", hfdlPerMin(r, T0 + 61000));
        // a count for a minute already outside the window is dropped; the clock stepping back starts again
        HfdlWin o; hfdlFold(o, true, { { uint32_t(T0 / 60000) - kHfdlMins, 50 } }, T0);
        CHECK(hfdlPerMin(o, T0 + 5000) == 0.0, "a count too old for the window is dropped");
        hfdlFold(o, true, {}, T0 - 10 * 60000);
        CHECK(o.baseMin == uint32_t((T0 - 10 * 60000) / 60000) && o.sinceMs == T0 - 10 * 60000, "the clock stepped back 10 min: a fresh window");
        // the process counter: by minute, taken once, bounded, live while a decoder is registered
        HfdlCounter c;
        CHECK(!c.live(), "no decoder: not live");
        c.decoderOn(); c.decoderOn();
        for (int i = 0; i < 4; ++i) c.heard(T0 + 1000 * i);
        c.heard(T0 + 61000, 2);
        HfdlCounts got; CHECK(c.take(got), "two decoders: live");
        CHECK(got.size() == 2 && got[0].second == 4 && got[1].second == 2, "counted by minute (4 then 2)");
        CHECK(c.take(got) && got.empty(), "taken once");
        for (int i = 0; i < 40; ++i) c.heard(T0 + i * 60000LL);
        c.take(got); CHECK(got.size() <= (size_t)kHfdlMins + 2 && got.back().first == uint32_t((T0 + 39 * 60000LL) / 60000), "bounded to the newest minutes (%zu)", got.size());
        c.decoderOff(); c.decoderOff(); CHECK(!c.live(), "both stopped: not live");
        // two radio processes' counts meet in the FILE (two tables on one directory, as two processes)
        const std::string d = tmpDir();
        Table a, b; a.setDir(d); b.setDir(d);
        a.hfdlWrite(true, { { uint32_t(T0 / 60000), 30 } }, T0 + 30000);
        b.hfdlWrite(true, { { uint32_t(T0 / 60000), 12 } }, T0 + 31000);
        CHECK(std::fabs(a.hfdlRate(T0 + 32000) - 42.0) < 1e-9 && std::fabs(b.hfdlRate(T0 + 32000) - 42.0) < 1e-9, "two radios' HFDL: one server rate, 42/min (%.2f)", a.hfdlRate(T0 + 32000));
        a.write({ dl(kHfdl, 0x4CA123, "", "", T0 + 33000) }, {}, T0 + 33000);
        CHECK(std::fabs(a.hfdlRate(T0 + 34000) - 42.0) < 1e-9 && find(a.read(T0 + 34000, 0), 0x4CA123), "the rows' writes leave the window alone");
        CHECK(b.hfdlRate(T0 + 32000 + (kHfdlLiveSec + 1) * 1000) < 0, "neither stamps again: no rate");
        a.reset();
        Table m;   // no directory (the Android app's one radio): the same, in memory
        m.hfdlWrite(true, { { uint32_t(T0 / 60000), 6 } }, T0 + 1000);
        CHECK(std::fabs(m.hfdlRate(T0 + 2000) - 6.0) < 1e-9, "in memory: the same (%.2f)", m.hfdlRate(T0 + 2000));
        ::rmdir(d.c_str());
    }
    std::printf("test-aircraft-share: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
