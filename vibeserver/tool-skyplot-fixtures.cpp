// tool-skyplot-fixtures.cpp — SYNTHETIC sky-plot data (beta94; not real data): a heatmap's worth (≈ 55 % of the sky, six
// dots a cell over 20 days, strongest in the east, blocked low in the west) and a tracks' worth (three passes).
//   tool-skyplot-fixtures heat.json tracks.json                — the clients' fixtures (test/fixtures/skyplot/, T fixed)
//   tool-skyplot-fixtures --dirs <heatGalleryDir> <tracksGalleryDir> — seeded gallery folders (skyplot.dat + skycells.dat)
//                                                                for scripts/shot-web-skyplot.mjs, timed from now
//   tool-skyplot-fixtures --all <galleryDir>                    — ★★★ b100 EVERY BIRD: the ORBCOMM heat + passes, and
//                                                                SYNTHETIC Meteor passes (through the zenith and the low
//                                                                north ORBCOMM never filled), FUNcube passes (RS bytes) and a
//                                                                UHF carrier — for scripts/shot-web-skyplot-sources.mjs
// c++ -std=c++17 -I android/app/src/main/cpp vibeserver/tool-skyplot-fixtures.cpp -o tool-skyplot-fixtures
#include "vibe_skyplot.h"
#include <cstdio>
#include <cstring>
using namespace vibe::skyplot;

static Dot mk(double az, double el, int snr, uint32_t t, uint32_t norad) {
    Dot d; d.azDeg = float(az); d.elDeg = float(el); d.snr = int8_t(snr); d.t = t; d.kind = kOrbcomm; d.count = 4; d.norad = norad; d.radio = "aaaa1111"; return d;
}
static std::vector<Dot> passes(uint32_t T) {
    std::vector<Dot> v;
    for (int p = 0; p < 3; p++) for (int k = 0; k <= 120; k++) {
        const double f = k / 120.0, az = std::fmod(200 + p * 40 + f * 150, 360), el = 70 * std::sin(f * M_PI) * (0.6 + 0.2 * p);
        const double s = 4 + 10 * std::max(0.0, std::cos((az - 90) * M_PI / 180)) + el / 10;
        v.push_back(mk(az, std::max(0.5, el), (az > 250 && az < 300 && el < 12) ? kNothing : int(std::lround(s)), T - 7200 + p * 1800 + k * 5, 41185 + p));
    }
    return v;
}
static std::vector<Dot> sky(uint32_t T) {
    std::vector<Dot> v;
    for (int i = 0; i < cells::total(); i++) {
        double a0, a1, e0, e1; cells::bounds(i, a0, a1, e0, e1);
        const double az = 0.5 * (a0 + a1), el = 0.5 * (e0 + e1);
        if (el > 75 || (el < 15 && (az > 320 || az < 40))) continue;
        for (int k = 0; k < 6; k++) {
            const bool blocked = az > 250 && az < 300 && el < 12;
            const int s = int(std::lround(4 + 10 * std::max(0.0, std::cos((az - 90) * M_PI / 180)) + el / 10 + (k % 3) - 1));
            v.push_back(mk(az, el, blocked ? kNothing : s, T - 86400 * uint32_t(k % 20) - 9000, 41185 + uint32_t(k % 5)));
        }
    }
    std::sort(v.begin(), v.end(), [](const Dot& a, const Dot& b) { return a.t < b.t; });
    return v;
}
/** ★★★ b100 near-polar passes north → south, through the zenith band ORBCOMM's synthetic sky leaves empty */
static std::vector<Dot> birdPasses(uint32_t T, uint8_t kind, uint8_t band, uint32_t norad, int n, double az0, double elMax, int snrTop, int days) {
    std::vector<Dot> v;
    for (int p = 0; p < n; p++) for (int k = 0; k <= 150; k++) {
        const double f = k / 150.0, az = std::fmod(az0 + p * 9 + 360 + (f < 0.5 ? 0 : 180), 360);
        const double el = elMax * std::sin(f * M_PI) * (0.75 + 0.25 * std::cos(p * 1.3));
        Dot d; d.azDeg = float(az); d.elDeg = float(std::max(0.5, el)); d.t = T - 86400 * uint32_t(p % days) - 3600 * uint32_t(p) - 600 + uint32_t(k) * 5;
        d.kind = kind; d.band = band; d.norad = norad + uint32_t(p % 2); d.radio = "aaaa1111";
        const int s = int(std::lround(2 + (snrTop - 2) * std::pow(std::max(0.0, el) / elMax, 0.7)));
        if (el < 8) { d.snr = kNothing; d.count = 0; }
        else { d.snr = int8_t(s); d.count = uint16_t(kind == kMeteor ? 16 + (k % 3) * 8 : kind == kFuncube ? 1 : 0); d.fec = uint8_t(kind == kFuncube ? (s < 8 ? 6 : 1) : 0); }
        if (kind == kMeteor && el >= 8 && el < 14) { d.kind = kCarrier; d.count = 0; }   // ★ heard low down, not decoded: a CARRIER dot
        v.push_back(d);
    }
    return v;
}
int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "--all") == 0) {
        const uint32_t T = uint32_t(std::time(nullptr));
        Store h; h.setDir(argv[2]);
        auto s = sky(T); auto p = passes(T); s.insert(s.end(), p.begin(), p.end());
        for (auto& x : birdPasses(T, kMeteor, kVhf, 57166, 10, 350, 86, 16, 9)) s.push_back(x);
        for (auto& x : birdPasses(T, kFuncube, kVhf, 39444, 4, 20, 60, 12, 5)) s.push_back(x);
        for (auto& x : birdPasses(T, kCarrier, kUhf, 44909, 3, 300, 50, 9, 4)) s.push_back(x);
        std::sort(s.begin(), s.end(), [](const Dot& a, const Dot& b) { return a.t < b.t; });
        h.add(s); h.flushCells();
        std::printf("seeded %zu dots: ORBCOMM, Meteor, FUNcube, a UHF carrier\n", s.size());
        return 0;
    }
    if (argc == 4 && std::strcmp(argv[1], "--dirs") == 0) {
        const uint32_t T = uint32_t(std::time(nullptr));
        Store h; h.setDir(argv[2]); auto s = sky(T); auto p = passes(T); s.insert(s.end(), p.begin(), p.end()); h.add(s); h.flushCells();
        Store t; t.setDir(argv[3]); t.add(passes(T)); t.flushCells();
        std::printf("seeded %zu + %zu dots\n", s.size(), passes(T).size());
        return 0;
    }
    if (argc != 3) { std::fprintf(stderr, "usage: see the header\n"); return 2; }
    const uint32_t T = 1795600000;
    const auto ps = passes(T), sk = sky(T);
    std::vector<Dot> newest(ps.rbegin(), ps.rend());
    std::map<std::string, uint64_t> radios{{"aaaa1111", ps.size()}};
    cells::Map few, many;
    for (auto& d : ps) cells::addDot(few[cells::index(d.azDeg, d.elDeg)], d.snr, d.t);
    for (auto& d : sk) cells::addDot(many[cells::index(d.azDeg, d.elDeg)], d.snr, d.t);
    int a0, a1; std::string nm; cells::strongest(many, a0, a1, nm);
    std::FILE* f = std::fopen(argv[1], "w"); std::fputs(json(newest, radios, "orbcomm", false, many, 30).c_str(), f); std::fclose(f);
    f = std::fopen(argv[2], "w"); std::fputs(json(newest, radios, "orbcomm", false, few, 30).c_str(), f); std::fclose(f);
    std::printf("strongest %s %d-%d; heatmap due: many %d, few %d\n", nm.c_str(), a0, a1, cells::heatmapDue(many), cells::heatmapDue(few));
    return 0;
}
