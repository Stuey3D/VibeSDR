// tool-voice-skim-replay — ★ b101 the HF voice skimmer (vibe_voice_skim.h) on REAL off-air IQ, through the server's own
// shared forward FFT (vibedsp::Channelizer) exactly as the shim feeds it. For the validation runs on Stuart's RX888 captures
// (~/VibeSDR-test-audio/voice-skim-2026-12-02, README there).
//
//   tool-voice-skim-replay FILE.cu8 CENTRE_HZ RATE FFT [SECONDS] [--events]
//     FFT: the shared transform's size — choose the bin width: 250000/4096 = 61 Hz → TIER A (a narrow radio's bins);
//          250000/256 = 977 Hz → TIER B (the RX888's 989 Hz bins at 32.4 MS/s, duty-cycled slices).
//   Prints every voice the skimmer listed (merged by carrier ±400 Hz): band, carrier, sideband (measured?), first FAST /
//   first CONFIRMED (s into the file), seconds listed active, best confidence, mean SNR; then per-minute counts and the
//   skimmer's own cost (% of one core here). --events: a line on every FAST / CONFIRMED / drop. --track HZ: the tracked
//   voices near HZ every 5 s (stage, syllabic / shape / spread figures).
// Build: g++ -std=c++17 -O2 -DVIBE_DAB_PFFFT -I vibeserver -I android/app/src/main/cpp -I android/app/src/main/cpp/vibedsp \
//        vibeserver/tool-voice-skim-replay.cpp android/app/src/main/cpp/vibedsp/{channelizer,fft}.cpp <pffft.o kiss_fft.o>
#include "vibe_voice_skim.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace vibe::voiceskim;

struct Agg {
    double car = 0; bool lsb = false, sure = false; int stage = 0;
    double firstFast = -1, firstConf = -1, activeSec = 0, lastSeen = 0; int bestConf = 0; double snrSum = 0; int snrN = 0;
    std::string band;
};

int main(int argc, char** argv) {
    if (argc < 5) { std::fprintf(stderr, "usage: %s FILE.cu8 CENTRE_HZ RATE FFT [SECONDS] [--events]\n", argv[0]); return 2; }
    const char* path = argv[1];
    const double centre = std::atof(argv[2]), rate = std::atof(argv[3]);
    const int fft = std::atoi(argv[4]);
    double secs = argc > 5 && argv[5][0] != '-' ? std::atof(argv[5]) : 1e9;
    bool events = false; double rowsHz = 0; double trackHz = 0;
    for (int i = 5; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--events")) events = true;
        if (!std::strcmp(argv[i], "--track") && i + 1 < argc) trackHz = std::atof(argv[++i]);
        if (!std::strcmp(argv[i], "--rows") && i + 1 < argc) rowsHz = std::atof(argv[++i]);
    }
    FILE* f = std::fopen(path, "rb");
    if (!f) { std::perror(path); return 2; }
    vibedsp::Channelizer ch(fft);
    Skimmer sk;
    sk.plan(rate, fft, centre, {});
    auto plan = sk.currentPlan();
    std::printf("# %s: centre %.0f, %.0f S/s, FFT %d → %.1f Hz bins, tier %s, %zu tiles", path, centre, rate, fft, rate / fft,
                plan->tierB ? "B" : "A", plan->tiles.size());
    if (plan->tierB) std::printf(", burst %d of %d blocks a frame", plan->burst, plan->frameBlocks);
    std::printf("\n");
    std::vector<uint8_t> raw(1 << 16);
    std::vector<cf32> in(raw.size() / 2), g;
    double work = 0; long long n = 0; double nextLook = 0.5;
    std::vector<Agg> aggs;
    std::map<long long, int> idToAgg;   // the skimmer's id → aggregate
    std::map<int, std::pair<int, int>> perMin;   // minute → (active voices seen max, confirmed max)
    std::map<long long, int> lastStage;
    while (true) {
        const size_t got = std::fread(raw.data(), 1, raw.size(), f);
        if (got < 2) break;
        const int m = (int)(got / 2);
        for (int i = 0; i < m; ++i) in[(size_t)i] = cf32((raw[2 * i] - 127.5f) / 127.5f, (raw[2 * i + 1] - 127.5f) / 127.5f);
        ch.feed(in.data(), m, [&](const cf32* bins, int nb) {
            const long long bi = ch.blockIndex();
            if (!Skimmer::wants(*plan, bi)) return;
            const auto t0 = std::chrono::steady_clock::now();
            Skimmer::gather(*plan, bins, nb, g);
            sk.process(*plan, g.data(), bi, false);
            work += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        });
        n += m;
        const double t = n / rate;
        if (t >= nextLook) {
            nextLook += 0.5;
            int act = 0, conf = 0;
            if (rowsHz > 0 && std::fmod(t, 2.0) < 0.5)   // ★ 12-21 --rows HZ: what the server would list there, every 2 s
                for (const auto& r : sk.rows()) if (std::fabs(r.carrierHz - rowsHz) < 4000)
                    std::printf("  rows %5.1f s id %lld %.0f %s%s lo %.0f hi %.0f conf %d syll %.2f shape %.2f%s\n", t, r.id, r.carrierHz,
                                r.lsb ? "L" : "U", r.sure ? "" : "?", r.loHz, r.hiHz, r.conf, r.syllDb, r.shapeDb, r.active ? " on" : "");
            for (const auto& r : sk.rows()) {
                int ai;
                auto it = idToAgg.find(r.id);
                if (it != idToAgg.end()) ai = it->second;
                else {
                    ai = -1;
                    for (size_t k = 0; k < aggs.size(); ++k) if (std::fabs(aggs[k].car - r.carrierHz) < 400 && t - aggs[k].lastSeen > 0) { ai = (int)k; break; }
                    if (ai < 0) { aggs.push_back(Agg()); ai = (int)aggs.size() - 1; aggs.back().car = r.carrierHz; aggs.back().band = r.band; }
                    idToAgg[r.id] = ai;
                }
                Agg& a = aggs[(size_t)ai];
                a.lastSeen = t;
                if (r.stage > a.stage) a.stage = r.stage;
                if (a.firstFast < 0) a.firstFast = t;
                if (r.stage == 2 && a.firstConf < 0) a.firstConf = t;
                if (r.active) { a.activeSec += 0.5; ++act; if (r.stage == 2) ++conf; a.snrSum += r.snrDb; ++a.snrN; a.car = r.carrierHz; a.lsb = r.lsb; a.sure = r.sure; }
                a.bestConf = std::max(a.bestConf, r.conf);
                if (events && lastStage[r.id] != r.stage) {
                    std::printf("  %7.1f s  %-4s %10.3f kHz %s%s stage %d conf %d snr %.0f\n", t, r.band.c_str(), r.carrierHz / 1e3,
                                r.lsb ? "LSB" : "USB", r.sure ? "" : "?", r.stage, r.conf, r.snrDb);
                    lastStage[r.id] = r.stage;
                }
            }
            if (trackHz > 0 && std::fmod(t, 5.0) < 0.5)
                sk.forEachTracked([&](const std::string&, const vibevoice::Voice& v) {
                    if (std::fabs(v.centreHz - trackHz) > 2500) return;
                    std::printf("  track %6.1f s %.0f–%.0f st %d%s frames %d syll %.1f shape %.1f (n %d) spread %.1f side %+.2f conf %d\n", t, v.loHz, v.hiHz,
                                (int)v.stage, v.steady ? " STEADY" : "", v.frames, v.syllDb, v.shapeDb, v.shapeN, v.spreadDb, v.sideScore, v.conf);
                });
            auto& pm = perMin[(int)(t / 60)];
            pm.first = std::max(pm.first, act); pm.second = std::max(pm.second, conf);
        }
        if (t >= secs) break;
    }
    std::fclose(f);
    const double inSec = n / rate;
    std::sort(aggs.begin(), aggs.end(), [](const Agg& a, const Agg& b) { return a.car < b.car; });
    int nConf = 0, nFast = 0;
    std::printf("# every voice listed (merged by carrier ±400 Hz):\n#   band   carrier kHz  side   FAST s   CONF s  active s  conf%%  snr\n");
    for (const auto& a : aggs) {
        if (a.stage == 2) ++nConf; else ++nFast;
        std::printf("  %-5s %11.3f  %s%s  %7.1f  %7.1f  %7.1f   %3d  %4.1f%s\n", a.band.c_str(), a.car / 1e3, a.lsb ? "LSB" : "USB",
                    a.sure ? " " : "?", a.firstFast, a.firstConf, a.activeSec, a.bestConf, a.snrN ? a.snrSum / a.snrN : 0.0,
                    a.stage == 2 ? "" : "   (FAST only)");
    }
    std::printf("# per minute: max active listed / max active CONFIRMED\n");
    for (auto& kv : perMin) std::printf("  min %2d: %3d / %3d\n", kv.first, kv.second.first, kv.second.second);
    std::printf("# %d CONFIRMED, %d FAST only, over %.0f s; skimmer cost %.4f %% of one core here\n", nConf, nFast, inSec, 100.0 * work / inSec);
    return 0;
}
