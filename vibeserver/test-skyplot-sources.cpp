// test-skyplot-sources — ★★★ b100 THE SKY PLOT FOR EVERY BIRD (vibe_skyplot.h; Stuart 11-29: "shouldnt the heatmap apply
// to all satellites we can get a reading off such as meteor etc?" · "funcube telemetry is another good metric").
//
// §1 the dot record: kind + band in one byte, NORAD in 24 bits + the FEC count; a record written before b100 (32-bit
//    NORAD, kind byte alone) reads unchanged with band VHF and fec 0.
// §2 the cell record: the band in the minutes' top 3 bits; a pre-b100 cell file reads as VHF and merges with new VHF
//    records of the same cell; minutes into the bucket survive.
// §3 the Feeder: decoded → the decoder's kind (best decoded SNR, units, fec); nothing decoded but a carrier over the
//    floor → CARRIER; nothing → grey of the kind; greyWhenQuiet false → no dot; below the horizon → nothing; one dot a
//    bird a 5 s bucket on the 5 s grid; batches; two feeders on one bird → one dot; ≤ kMaxBirds open buckets.
// §4 the store's views: by kind, by band (UHF history never in a VHF read), every kind at once (the pass rating's read),
//    the sources list (the plot's chips), the owner's reset of every source.
// §5 the JSON: dots carry band + fec; "sources"; "cellsByKind".
// §6 bounds: a day of every source at once stays inside the dot log's and the cell file's limits.
// Silent. Run: scripts/run-tests.sh (VIBE_TESTS="test-skyplot-sources").
#include "vibe_skyplot.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

static int g_pass = 0, g_fail = 0;
#define CHECK(c, ...) do { if (c) { g_pass++; } else { g_fail++; std::printf("  FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

using namespace vibe::skyplot;

static std::string tmpDir() {
    const char* base = std::getenv("TMPDIR");
    std::string p = std::string(base ? base : "/tmp") + "/vs-skysrc-XXXXXX";
    std::vector<char> b(p.begin(), p.end()); b.push_back(0);
    return ::mkdtemp(b.data()) ? std::string(b.data()) : std::string();
}
static void rmDir(const std::string& d) { std::system(("rm -rf '" + d + "'").c_str()); }
static const uint32_t T0 = 1796000000;   // 2026-11-29

static Feeder::Reading rd(double t, uint32_t norad, double az, double el, uint8_t kind, double snr, uint32_t units, double hz = 137.9e6, uint32_t fec = 0, bool grey = true) {
    Feeder::Reading r; r.t = t; r.norad = norad; r.azDeg = az; r.elDeg = el; r.kind = kind; r.snrDb = snr; r.units = units; r.hz = hz; r.fec = fec; r.greyWhenQuiet = grey;
    return r;
}

int main() {
    std::printf("§1 the dot record\n");
    {
        Dot d; d.t = T0; d.azDeg = 123.4f; d.elDeg = 45.6f; d.snr = 9; d.kind = kFuncube; d.band = kVhf; d.count = 1; d.norad = 39444; d.fec = 17; d.radio = "abcd1234";
        uint8_t o[kRec]; pack(d, o);
        const Dot u = unpack(o);
        CHECK(u.kind == kFuncube && u.band == kVhf && u.norad == 39444 && u.fec == 17 && u.snr == 9 && u.radio == "abcd1234", "kind %d band %d norad %u fec %u", u.kind, u.band, u.norad, u.fec);
        Dot big = d; big.norad = 339999; big.fec = 255; pack(big, o);
        CHECK(unpack(o).norad == 339999 && unpack(o).fec == 255, "alpha-5's highest NORAD and a saturated FEC both fit");
        // a record as beta94–99 wrote it: kind byte alone, 32-bit NORAD
        uint8_t old[kRec] = {};
        old[0] = uint8_t(T0); old[1] = uint8_t(T0 >> 8); old[2] = uint8_t(T0 >> 16); old[3] = uint8_t(T0 >> 24);
        old[8] = 12; old[9] = kOrbcomm; old[12] = uint8_t(41189 & 255); old[13] = uint8_t(41189 >> 8);
        const Dot w = unpack(old);
        CHECK(w.kind == kOrbcomm && effBand(w.band) == kVhf && w.norad == 41189 && w.fec == 0, "a pre-b100 ORBCOMM dot reads as VHF, NORAD and SNR intact");
        CHECK(bandOfHz(137.9e6) == kVhf && bandOfHz(145.935e6) == kVhf && bandOfHz(435.64e6) == kUhf && bandOfHz(29.5e6) == kHf && bandOfHz(1.7e9) == kShf,
              "bands: 137 and 145 MHz VHF, 435 UHF, 29.5 HF, 1.7 GHz SHF");
        CHECK(decodedKind(kMeteor) && decodedKind(kFuncube) && decodedKind(kOrbcomm) && decodedKind(kCw) && !decodedKind(kCarrier), "decoded kinds vs the bare carrier");
        for (int k = 1; k <= kKinds; k++) CHECK(kindOf(kindName(k)) == k, "kind name round trip %d", k);
    }

    std::printf("§2 the cell record\n");
    const std::string dir = tmpDir();
    {
        // a pre-b100 cell file: one ORBCOMM record, the minutes' top bits zero
        const uint16_t bucket = cells::bucketOf(T0);
        const int cell = cells::index(90, 30);
        {
            std::FILE* f = std::fopen((dir + "/skycells.dat").c_str(), "wb");
            uint8_t h[Store::kCellHeader] = {}; std::memcpy(h, "VSKC0001", 8); std::memcpy(h + 8, "aaaa1111", 8);
            std::fwrite(h, 1, sizeof h, f);
            uint8_t o[Store::kCellRec] = {};
            o[0] = uint8_t(cell); o[1] = uint8_t(cell >> 8); o[2] = uint8_t(bucket); o[3] = uint8_t(bucket >> 8);
            o[4] = 4; o[6] = 1; o[8] = 40; o[12] = 12; o[13] = kOrbcomm | (0 << 3);
            const uint16_t mins = 1234; o[14] = uint8_t(mins); o[15] = uint8_t(mins >> 8);
            std::fwrite(o, 1, sizeof o, f); std::fclose(f);
            std::FILE* g = std::fopen((dir + "/skyplot.dat").c_str(), "wb"); std::fwrite(Store::kMagic, 1, 8, g); std::fclose(g);
        }
        Store st; st.setDir(dir); st.setNowForTest(T0 + 60);
        auto vhf = st.readCells(kOrbcomm, "aaaa1111", 30, kVhf);
        CHECK(vhf.size() == 1 && vhf[cell].n == 4 && vhf[cell].grey == 1, "the old record reads as VHF (n %u)", vhf.size() ? vhf[cell].n : 0);
        CHECK(st.readCells(kOrbcomm, "aaaa1111", 30, kUhf).empty(), "…and never as UHF");
        CHECK(vhf[cell].lastT == uint32_t(bucket) * 86400u * 3u + 1234u * 60u, "minutes into the bucket kept");
        // a new VHF ORBCOMM dot in the same cell, and a UHF carrier dot elsewhere
        Dot a; a.t = T0; a.azDeg = 90; a.elDeg = 30; a.snr = 20; a.kind = kOrbcomm; a.band = kVhf; a.norad = 41189; a.radio = "aaaa1111";
        Dot u; u.t = T0; u.azDeg = 200; u.elDeg = 20; u.snr = 6; u.kind = kCarrier; u.band = kUhf; u.norad = 44909; u.radio = "aaaa1111";
        st.add({ a, u }); st.flushCells();
        Store other; other.setDir(dir); other.setNowForTest(T0 + 60);
        auto m = other.readCells(kOrbcomm, "aaaa1111", 30, kVhf);
        CHECK(m.size() == 1 && m[cell].n == 5 && m[cell].sum == 60, "old + new VHF records of one cell merge (n %u, sum %lld)", m[cell].n, (long long)m[cell].sum);
        auto uh = other.readCells(0, "aaaa1111", 30, kUhf);
        CHECK(uh.size() == 1 && uh.begin()->second.n == 1 && uh.begin()->first == cells::index(200, 20), "the UHF carrier only in a UHF read");
        CHECK(other.readCells(0, "aaaa1111", 30, kVhf).size() == 1, "a VHF read of every kind leaves the UHF cell out");
    }
    rmDir(dir);

    std::printf("§3 the Feeder\n");
    {
        std::vector<Dot> got;
        {
            Feeder f([&](const std::vector<Dot>& v) { got.insert(got.end(), v.begin(), v.end()); });
            // Meteor: frames in the first bucket (SNR 8 then 11 decoded; a 14 dB reading with nothing decoded is not the colour)
            f.note(rd(T0 + 0.5, 57166, 180, 40, kMeteor, 8, 3));
            f.note(rd(T0 + 1.5, 57166, 181, 41, kMeteor, 14, 0));
            f.note(rd(T0 + 2.5, 57166, 182, 42, kMeteor, 11, 2));
            // second bucket: the carrier over the floor, nothing decoded → CARRIER
            f.note(rd(T0 + 5.5, 57166, 183, 43, kMeteor, 4.2, 0));
            // third: under the floor → grey meteor
            f.note(rd(T0 + 10.5, 57166, 184, 44, kMeteor, 1.0, 0));
            // fourth: no SNR at all → grey
            f.note(rd(T0 + 15.5, 57166, 185, 45, kMeteor, NAN, 0));
            // below the horizon: nothing
            f.note(rd(T0 + 20.5, 57166, 185, -2, kMeteor, 9, 5));
            // a packet bird quiet: no dot; a packet: a dot
            f.note(rd(T0 + 0.7, 25544, 90, 20, kAprs, NAN, 0, 145.825e6, 0, false));
            f.note(rd(T0 + 25.2, 25544, 92, 22, kAprs, 7, 1, 145.825e6, 3, false));
            // FUNcube on UHF? no — 145.935: VHF, with RS bytes fixed (saturating)
            f.note(rd(T0 + 30.1, 39444, 300, 60, kFuncube, 9, 1, 145.935e6, 200));
            f.note(rd(T0 + 31.1, 39444, 300, 60, kFuncube, 10, 0, 145.935e6, 100));
            f.note(rd(T0 + 36.0, 39444, 301, 61, kFuncube, 9, 0, 145.935e6));   // closes the FUNcube bucket
            f.flushAll();
            CHECK(f.dotsOut() == got.size(), "dotsOut counts what went out");
        }
        auto find = [&](uint32_t norad, uint32_t t) -> const Dot* { for (auto& d : got) if (d.norad == norad && d.t == t) return &d; return nullptr; };
        const Dot* m1 = find(57166, T0);
        CHECK(m1 && m1->kind == kMeteor && m1->snr == 11 && m1->count == 5 && m1->band == kVhf, "decoded bucket: meteor, best DECODED SNR 11, 5 units (%d %d %u)", m1 ? m1->kind : -1, m1 ? m1->snr : 0, m1 ? m1->count : 0);
        CHECK(m1 && std::fabs(m1->azDeg - 182) < 0.11 && std::fabs(m1->elDeg - 42) < 0.11, "at the bird's place in that bucket");
        const Dot* m2 = find(57166, T0 + 5);
        CHECK(m2 && m2->kind == kCarrier && m2->snr == 4, "carrier over the floor, nothing decoded → a CARRIER dot (%d)", m2 ? m2->kind : -1);
        const Dot* m3 = find(57166, T0 + 10), *m4 = find(57166, T0 + 15);
        CHECK(m3 && m3->kind == kMeteor && m3->snr == kNothing && m4 && m4->snr == kNothing, "under the floor / no reading → grey meteor");
        CHECK(!find(57166, T0 + 20), "below the horizon: no dot");
        CHECK(!find(25544, T0) && find(25544, T0 + 25) && find(25544, T0 + 25)->kind == kAprs && find(25544, T0 + 25)->fec == 3, "a quiet packet bird leaves no grey; a frame leaves an APRS dot with its FEC");
        const Dot* fc = find(39444, T0 + 30);
        CHECK(fc && fc->kind == kFuncube && fc->count == 1 && fc->fec == 255 && fc->snr == 9 && fc->band == kVhf, "FUNcube: 1 good frame, 300 RS bytes → 255 (saturating), SNR 9");
        const Dot* fc2 = find(39444, T0 + 35);
        CHECK(fc2 && fc2->kind == kCarrier && fc2->snr == 9, "the next FUNcube bucket: no frame but 9 dB → CARRIER (the bird heard between its 5 s frames)");
        CHECK(got.size() == 7, "seven dots in all (%zu)", got.size());
    }
    {
        // two feeders (two listeners' hosts) on one bird: one dot a bucket
        std::vector<Dot> got;
        auto sink = [&](const std::vector<Dot>& v) { got.insert(got.end(), v.begin(), v.end()); };
        Feeder a(sink), b(sink);
        a.note(rd(T0 + 100.2, 57166, 10, 30, kMeteor, 9, 2));
        b.note(rd(T0 + 100.4, 57166, 10, 30, kMeteor, 9, 2));
        a.flushAll(); b.flushAll();
        CHECK(got.size() == 1, "two decoders on one bird → one dot (%zu)", got.size());
        // batching: dots are held until 30 s or 64 have closed
        got.clear();
        Feeder c(sink);
        for (int i = 0; i < 5; i++) c.note(rd(T0 + 200 + 5 * i, 99999, 50, 50, kCw, 12, 1, 435.6e6));
        CHECK(got.empty(), "four closed buckets inside 30 s are still held (%zu)", got.size());
        c.note(rd(T0 + 240, 99999, 50, 50, kCw, 12, 1, 435.6e6));
        CHECK(got.size() >= 4 && got[0].band == kUhf && got[0].kind == kCw, "…handed over after 30 s, UHF CW");
        // bounded open buckets
        Feeder d(sink);
        for (uint32_t n = 1; n <= 100; n++) d.note(rd(T0 + 400, 70000 + n, 10, 10, kCarrier, 5, 0));
        d.flushAll();
        CHECK(got.size() >= 100, "100 birds at once: each one's bucket closed (≤ %zu open at a time)", Feeder::kMaxBirds);
    }

    std::printf("§4 the store's views\n");
    const std::string dir2 = tmpDir();
    {
        Store st; st.setDir(dir2); st.setNowForTest(T0 + 3600);
        std::vector<Dot> v;
        auto mk = [&](int kind, int band, double az, double el, int snr, uint32_t t, const char* radio = "aaaa1111") {
            Dot d; d.t = t; d.azDeg = float(az); d.elDeg = float(el); d.snr = int8_t(snr); d.kind = uint8_t(kind); d.band = uint8_t(band); d.norad = 1000 + kind; d.radio = radio; v.push_back(d);
        };
        for (int i = 0; i < 10; i++) mk(kOrbcomm, kVhf, 100 + i, 20, 12, T0 + i);
        for (int i = 0; i < 6; i++) mk(kMeteor, kVhf, 200 + i, 40, 9, T0 + i);
        for (int i = 0; i < 4; i++) mk(kFuncube, kVhf, 300 + i, 60, 7, T0 + i);
        for (int i = 0; i < 3; i++) mk(kCarrier, kUhf, 10 + i, 30, 5, T0 + i);
        for (int i = 0; i < 2; i++) mk(kMeteor, kVhf, 250, 30, 9, T0 + i, "bbbb2222");
        st.add(v);
        { uint32_t n = 0; for (auto& kv : st.readCells(kMeteor, "aaaa1111")) n += kv.second.n; CHECK(n == 6, "by kind (%u)", n); }
        size_t vhfAll = 0; for (auto& kv : st.readCells(0, "aaaa1111", 30, kVhf)) vhfAll += kv.second.n;
        CHECK(vhfAll == 20, "every VHF source (%zu)", vhfAll);
        auto byKind = st.readCellsByKind("aaaa1111", 30, kVhf);
        CHECK(byKind.size() == 3 && byKind.count(kOrbcomm) && byKind.count(kMeteor) && byKind.count(kFuncube) && !byKind.count(kCarrier), "by kind at once, VHF only (%zu kinds)", byKind.size());
        auto src = st.sources("aaaa1111");
        CHECK(src.size() == 4, "four sources held for this radio (%zu)", src.size());
        bool uhfCarrier = false; for (auto& s : src) if (s.kind == kCarrier && s.band == kUhf && s.n == 3) uhfCarrier = true;
        CHECK(uhfCarrier, "…the UHF carrier among them with its count");
        Store::Filter fl; fl.kind = 0; fl.band = kUhf; fl.radio = "aaaa1111";
        CHECK(st.read(fl).size() == 3, "the dot log filtered by band");
        // the JSON
        std::printf("§5 the JSON\n");
        std::map<std::string, uint64_t> radios;
        const auto dots = st.read(Store::Filter{}, kMaxOut, &radios);
        const std::string j = json(dots, radios, "all", false, st.readCells(0, ""), 30);
        CHECK(j.find(",2,0]") != std::string::npos || j.find(",2,0],") != std::string::npos, "a dot ends band, fec");
        const std::string sj = sourcesJson(src);
        CHECK(sj.find("{\"kind\":\"carrier\",\"band\":\"uhf\",\"n\":3,\"grey\":0") != std::string::npos && sj.find("\"meteor\"") != std::string::npos, "sources: %s", sj.c_str());
        const std::string cj = cellsByKindJson(byKind, 30);
        CHECK(cj.find("\"orbcomm\":{") != std::string::npos && cj.find("\"meteor\":{") != std::string::npos && cj.find("\"carrier\"") == std::string::npos, "cellsByKind holds VHF's kinds only");
        // the owner's reset: every source of this radio, the other radio's kept
        const size_t gone = st.resetRadio("aaaa1111");
        CHECK(gone == 23 && st.readCells(0, "aaaa1111").empty() && st.sources("aaaa1111").empty(), "the reset clears all 23 of this radio's dots and every source's cells (%zu)", gone);
        CHECK(!st.readCells(kMeteor, "bbbb2222").empty(), "…bbbb2222's Meteor cells kept");
    }
    rmDir(dir2);

    std::printf("§6 bounds\n");
    const std::string dir3 = tmpDir();
    {
        // a whole day of every source at once on one radio: ORBCOMM (one bird every 5 s), Meteor, FUNcube, a beacon's CW, a carrier
        Store st; st.setDir(dir3); st.setNowForTest(T0 + 86400);
        std::vector<Dot> batch;
        uint32_t n = 0;
        for (uint32_t t = 0; t < 86400; t += 5) {
            for (int k = 1; k <= kKinds; k++) {
                Dot d; d.t = T0 + t; d.azDeg = float((t / 5 * 7 + k * 50) % 360); d.elDeg = float((t / 5 + k * 13) % 90); d.snr = int8_t(k * 3);
                d.kind = uint8_t(k); d.band = uint8_t(k == kCarrier ? kUhf : kVhf); d.norad = 40000 + k; d.radio = "aaaa1111";
                batch.push_back(d); n++;
            }
            if (batch.size() >= 2000) { st.add(batch); batch.clear(); }
        }
        st.add(batch); st.flushCells();
        struct stat sb{};
        ::stat((dir3 + "/skyplot.dat").c_str(), &sb);
        CHECK(size_t(sb.st_size) <= 8 + kMaxDots * kRec, "the dot log stays ≤ %zu dots (%lld bytes for %u added)", kMaxDots, (long long)sb.st_size, n);
        CHECK(st.cellFileBytes() <= Store::kCellHeader + Store::kMaxCellRecs * Store::kCellRec, "the cell file ≤ 400 KB (%zu)", st.cellFileBytes());
    }
    rmDir(dir3);

    std::printf("test-skyplot-sources: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
