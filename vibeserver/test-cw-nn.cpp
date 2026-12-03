// test-cw-nn.cpp — ★★ V12 2026-12-02 the CW neural reader's engine (decoders/cw_nn.h) against tools/cw-nn/export.py's
// integer reference: the GOLDEN VECTORS (test/fixtures/cw-nn/golden-*.bin — 4,000 hops of one real contest signal, the
// class and hop of every kept frame, and an FNV-1a of every kept frame's 43 int64 logits). Bit-exact or it fails — on NEON,
// SSE2 and the scalar build (VIBE_FORCE_SCALAR) alike. Also: a file built for another architecture is refused, and the
// per-signal cost (hops per second on this machine, one core).
//
//   test-cw-nn [weights.vcwn golden.bin]      (default: the shipping v9b pair under test/fixtures/cw-nn; v8c kept for comparison)
#include "decoders/cw_nn.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace vibe::cw::nn;

static int fails = 0;
#define CHECK(c, ...) do { if (c) std::printf("   ok   " __VA_ARGS__); else { std::printf("   FAIL " __VA_ARGS__); ++fails; } std::printf("\n"); } while (0)

static std::vector<int32_t> gCls; static std::vector<uint64_t> gHop; static uint64_t gHash = 0xcbf29ce484222325ULL;
static void hook(uint64_t hop, int32_t cls, const int64_t* lg) {
    gCls.push_back(cls); gHop.push_back(hop); gHash = fnv1a(lg, sizeof(int64_t) * kClasses, gHash);
}

int main(int argc, char** argv) {
    const std::string wpath = argc > 2 ? argv[1] : "test/fixtures/cw-nn/cw-v9b.vcwn";
    const std::string gpath = argc > 2 ? argv[2] : "test/fixtures/cw-nn/golden-v9b.bin";
    std::printf("   kernels: %s\n", simdName());
    Model m; std::string err;
    if (!m.load(wpath, &err)) { std::printf("   NOT RUN: %s\n", err.c_str()); return 3; }
    std::printf("   weights %s (version %s)\n", wpath.c_str(), m.version.c_str());
    FILE* f = std::fopen(gpath.c_str(), "rb");
    if (!f) { std::printf("   NOT RUN: no golden file %s\n", gpath.c_str()); return 3; }
    char mg[4]; uint32_t ver, nh, nk;
    if (std::fread(mg, 1, 4, f) != 4 || std::memcmp(mg, "VCWG", 4) || std::fread(&ver, 4, 1, f) != 1 || std::fread(&nh, 4, 1, f) != 1 || std::fread(&nk, 4, 1, f) != 1) {
        std::printf("   FAIL bad golden file\n"); return 1;
    }
    std::vector<int8_t> rows((size_t)nh * kBins), cls(nk); std::vector<int32_t> hops(nk); uint64_t hash = 0;
    bool ok = std::fread(rows.data(), 1, rows.size(), f) == rows.size() && std::fread(cls.data(), 1, nk, f) == nk
           && std::fread(hops.data(), 4, nk, f) == nk && std::fread(&hash, 8, 1, f) == 1;
    std::fclose(f);
    if (!ok) { std::printf("   FAIL short golden file\n"); return 1; }

    // ── 1. bit-exact against the Python reference ──
    Stream s(&m); s.frameHook = hook;
    std::vector<Stream::Char> out;
    for (uint32_t i = 0; i < nh; ++i) s.push(&rows[(size_t)i * kBins], out);
    size_t same = 0;
    for (size_t i = 0; i < std::min<size_t>(nk, gCls.size()); ++i) same += gCls[i] == cls[i] && gHop[i] == (uint64_t)hops[i];
    CHECK(gCls.size() == nk && same == nk, "kept frames: %zu of %u match the reference (class and hop)", same, nk);
    CHECK(gHash == hash, "every kept frame's 43 logits bit-identical (FNV %016llx vs %016llx)", (unsigned long long)gHash, (unsigned long long)hash);
    std::string txt; for (auto& c : out) txt += c.c;
    std::printf("   read: \"%.100s\"\n", txt.c_str());

    // ── 2. a file for another architecture is refused ──
    {
        std::vector<unsigned char> b; FILE* g = std::fopen(wpath.c_str(), "rb"); unsigned char t[4096]; size_t n;
        while ((n = std::fread(t, 1, sizeof t, g)) > 0) b.insert(b.end(), t, t + n);
        std::fclose(g);
        b[8] ^= 1;
        const std::string bad = "/tmp/test-cw-nn-badarch.vcwn"; g = std::fopen(bad.c_str(), "wb"); std::fwrite(b.data(), 1, b.size(), g); std::fclose(g);
        Model m2; std::string e2;
        CHECK(!m2.load(bad, &e2) && e2.find("architecture") != std::string::npos, "another architecture's file refused (%s)", e2.c_str());
        std::remove(bad.c_str());
    }

    // ── 3. the cost: hops a second on one core (one signal = 187.5 hops a second) ──
    {
        Stream s2(&m); std::vector<Stream::Char> o2;
        const int reps = 20;
        const auto t0 = std::chrono::steady_clock::now();
        for (int r = 0; r < reps; ++r) for (uint32_t i = 0; i < nh; ++i) s2.push(&rows[(size_t)i * kBins], o2);
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const double hps = reps * (double)nh / sec;
        std::printf("   cost: %.0f hops/s on one core = %.2f %% of a core per signal (%.0f signals per core)\n", hps, 100.0 * 187.5 / hps, hps / 187.5);
    }
    std::printf("   %s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
