// test_binaural_live.cpp — the per-frame binaural path as the app runs it (binaural_live.h: the config JS pushes, the
// frame from the socket thread, the reset / stereo entry points) replayed over scripts/parity_trackers_dump.ts's
// binaural.bin: the audio engine must get the JS's sink calls, same order, bit-identical. Then: live → off states the
// off position (setBinauralSource(0, 15, 300) + setBinauralSpread(0, 50, 2700)), and nothing runs while not live.
// The vibe_binaural_* below are stubs (CBinauralSink is linked but a recording sink is swapped in).
// Run: test_binaural_live <dir>/binaural.bin
#include "binaural_live.h"
#include "test_parity_reader.h"

#include <cstdio>

extern "C" {
void vibe_binaural_set_source(void*, int, float, float) {}
void vibe_binaural_set_offset(void*, float, int) {}
void vibe_binaural_set_stereo(void*, int) {}
void vibe_binaural_set_dial(void*, double) {}
void vibe_binaural_set_ssb_hint(void*, double, int) {}
void vibe_binaural_set_ssb_hint2(void*, double, int) {}
void vibe_binaural_set_spread(void*, int, float, float) {}
}

using namespace vibespec;

namespace {
struct Call { int id; double a[3]; int n; };
struct RecSink final : BinauralSink {
    std::vector<Call> calls;
    void setBinauralSource(int s, double d, double f) override { calls.push_back({0, {(double)s, d, f}, 3}); }
    void setBinauralOffset(double hz, bool v) override { calls.push_back({1, {hz, v ? 1.0 : 0.0}, 2}); }
    void setBinauralStereo(int h) override { calls.push_back({2, {(double)h}, 1}); }
    void setBinauralDial(double hz) override { calls.push_back({3, {hz}, 1}); }
    void setBinauralSsbHint(double hz, bool v) override { calls.push_back({4, {hz, v ? 1.0 : 0.0}, 2}); }
    void setBinauralSsbHint2(double hz, bool v) override { calls.push_back({5, {hz, v ? 1.0 : 0.0}, 2}); }
    void setBinauralSpread(int k, double lo, double hi) override { calls.push_back({6, {(double)k, lo, hi}, 3}); }
};
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: test_binaural_live <binaural.bin>\n"); return 2; }
    ParityReader R;
    if (!R.open(argv[1])) { std::printf("cannot read %s\n", argv[1]); return 2; }
    RecSink sink;
    binauralLiveSetSink(&sink);
    BinauralLiveConfig k; k.live = true;
    binauralLiveConfig(k);
    std::vector<float> bins;
    long frames = 0, calls = 0, bad = 0;
    while (R.more()) {
        const uint8_t tag = R.u8();
        sink.calls.clear();
        if (tag == 'R') binauralLiveReset();
        else if (tag == 'S') binauralLiveStereo((int)R.f64());
        else if (tag == 'F') {
            R.f32s(bins);
            const double c = R.f64(), bw = R.f64(), tune = R.f64(), lo = R.f64(), hi = R.f64();
            const std::string tMode = R.str(), sMode = R.str();
            const double dial = R.f64(); const bool sl = R.b(), siq = R.b(); const double now = R.f64();
            R.b(); R.f64(); R.b(); R.f64(); R.f64(); R.b(); R.b(); R.b(); R.f64(); R.b(); R.f64();   // the direct test's expectations
            (void)dial;
            k.live = true; k.serverLive = sl; k.serverIq = siq; k.dabOn = tMode == "dab"; k.mode = sMode; k.statusMode = sMode;
            k.dialHz = tune; k.lo = lo; k.hi = hi;
            binauralLiveConfig(k);   // what JS pushes on a change (here every frame: the same values are no change)
            binauralLiveFrame(bins.data(), bins.size(), c, bw, now);
            frames++;
        } else { std::printf("bad record tag %d\n", tag); return 1; }
        const uint32_t nc = R.u32();
        if (nc != sink.calls.size() && ++bad <= 10) std::printf("  ✗ frame %ld: JS %u calls, native %zu\n", frames, nc, sink.calls.size());
        for (uint32_t i = 0; i < nc; i++) {
            const int id = R.u8(); const int na = R.u8();
            double a[8]; for (int j = 0; j < na && j < 8; j++) a[j] = R.f64();
            if (i >= sink.calls.size()) continue;
            calls++;
            const Call& cl = sink.calls[i];
            bool same = cl.id == id && cl.n == na;
            for (int j = 0; same && j < na; j++) same = sameBits(cl.a[j], a[j]);
            if (!same && ++bad <= 10) std::printf("  ✗ frame %ld call %u differs (JS id %d, native id %d)\n", frames, i, id, cl.id);
        }
        if (R.bad) { std::printf("truncated\n"); return 1; }
    }
    // live → off: the off position, once; then frames do nothing
    sink.calls.clear();
    k.live = false; binauralLiveConfig(k);
    const bool offOk = sink.calls.size() == 2 && sink.calls[0].id == 0 && sink.calls[0].a[0] == 0 && sink.calls[0].a[1] == 15
        && sink.calls[0].a[2] == 300 && sink.calls[1].id == 6 && sink.calls[1].a[0] == 0 && sink.calls[1].a[1] == 50 && sink.calls[1].a[2] == 2700;
    if (!offOk) { bad++; std::printf("  ✗ going off did not state source(0,15,300) + spread(0,50,2700)\n"); }
    sink.calls.clear();
    binauralLiveFrame(bins.data(), bins.size(), 7e6, 48000, 1e12);
    if (!sink.calls.empty()) { bad++; std::printf("  ✗ a frame while not live reached the engine\n"); }
    binauralLiveConfig(k);
    if (!sink.calls.empty()) { bad++; std::printf("  ✗ off restated with no change\n"); }
    std::printf("── native binaural LIVE path (config + socket frames) vs the JS: %ld frames, %ld sink calls compared; off state %s — %ld differ\n",
                frames, calls, offOk ? "ok" : "WRONG", bad);
    return bad || frames < 1000 ? 1 : 0;
}
