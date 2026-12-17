// test_binaural_tracker.cpp — replays scripts/parity_trackers_dump.ts's binaural.bin through binaural_tracker.h: the native
// tracker + on-signal gate (SDRScreen onSpectrum's binaural block) must make the JS's sink calls — the same calls, in the
// same order, with BIT-IDENTICAL arguments — and give the same reading, presence, voices and gate state on every frame;
// spectrumOffset (peak, centroid) the same stateless. The float32 the bridge then passes (offset / dead / full / spread
// edges) is checked too, though it can only agree once the doubles do.
// Run: test_binaural_tracker <dir>/binaural.bin
#include "binaural_tracker.h"
#include "test_parity_reader.h"

#include <cmath>
#include <cstdio>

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
const char* kNames[] = {"setBinauralSource", "setBinauralOffset", "setBinauralStereo", "setBinauralDial",
                        "setBinauralSsbHint", "setBinauralSsbHint2", "setBinauralSpread"};
// Which arguments the bridge narrows to float32 (VibePowerModule.swift floatValue / VibeStreamModule.kt toFloat()).
bool isFloatArg(int id, int i) { return (id == 0 && i > 0) || (id == 1 && i == 0) || (id == 6 && i > 0); }
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: test_binaural_tracker <binaural.bin>\n"); return 2; }
    ParityReader R;
    if (!R.open(argv[1])) { std::printf("cannot read %s\n", argv[1]); return 2; }
    RecSink sink;
    BinauralFrameDriver drv(&sink);
    std::vector<float> bins;
    long frames = 0, events = 0, callsCmp = 0, values = 0, bad = 0, perId[7] = {0};
    auto fail = [&](const char* what, double want, double got) {
        if (++bad <= 15) std::printf("  ✗ frame %ld %s: JS %.17g, native %.17g\n", frames, what, want, got);
    };
    while (R.more()) {
        const uint8_t tag = R.u8();
        sink.calls.clear();
        if (tag == 'R') { drv.tracker.reset(); drv.gate.reset(); events++; }
        else if (tag == 'S') { drv.tracker.setStereo((int)R.f64()); events++; }
        else if (tag == 'F') {
            BinauralFrameIn in;
            R.f32s(bins); in.bins = bins.data(); in.nBins = bins.size();
            in.geom.centerHz = R.f64(); in.geom.bwHz = R.f64(); in.geom.tuneHz = R.f64(); in.geom.lo = R.f64(); in.geom.hi = R.f64();
            const std::string tMode = R.str(), sMode = R.str();
            in.trackerMode = tMode; in.statusMode = sMode;
            in.dialHz = R.f64(); in.serverLive = R.b(); in.serverIq = R.b(); in.nowMs = R.f64();
            const bool eOk = R.b(); const double eHz = R.f64(); const bool ePresent = R.b();
            const double eFirst = R.f64(), eSecond = R.f64(); const bool eGateRan = R.b(), eGateOn = R.b();
            const bool ePkOk = R.b(); const double ePkHz = R.f64(); const bool eCeOk = R.b(); const double eCeHz = R.f64();
            const OffsetReading r = drv.step(in);
            frames++;
            values += 10;
            if (r.ok != eOk) fail("reading ok", eOk, r.ok);
            if (!sameBits(r.hz, eHz)) fail("reading hz", eHz, r.hz);
            if (drv.tracker.present != ePresent) fail("present", ePresent, drv.tracker.present);
            if (!sameBits(drv.tracker.firstHz, eFirst)) fail("firstHz", eFirst, drv.tracker.firstHz);
            if (!sameBits(drv.tracker.secondHz, eSecond)) fail("secondHz", eSecond, drv.tracker.secondHz);
            if (eGateRan && drv.gate.on != eGateOn) fail("gate on", eGateOn, drv.gate.on);
            const OffsetReading pk = spectrumOffset(in.bins, in.nBins, in.geom, BinauralKind::Peak, 0);
            const OffsetReading ce = spectrumOffset(in.bins, in.nBins, in.geom, BinauralKind::Centroid, 0);
            if (pk.ok != ePkOk || !sameBits(pk.hz, ePkHz)) fail("spectrumOffset peak", ePkHz, pk.hz);
            if (ce.ok != eCeOk || !sameBits(ce.hz, eCeHz)) fail("spectrumOffset centroid", eCeHz, ce.hz);
        } else { std::printf("bad record tag %d at %zu\n", tag, R.p); return 1; }
        // the JS's sink calls for this record, in order
        const uint32_t nc = R.u32();
        if (nc != sink.calls.size()) {
            fail("number of sink calls", nc, (double)sink.calls.size());
        }
        for (uint32_t i = 0; i < nc; i++) {
            const int id = R.u8(); const int na = R.u8();
            double a[8]; for (int j = 0; j < na && j < 8; j++) a[j] = R.f64();
            if (i >= sink.calls.size()) continue;
            const Call& c = sink.calls[i];
            callsCmp++; perId[id < 7 ? id : 0]++;
            if (c.id != id || c.n != na) { if (++bad <= 15) std::printf("  ✗ frame %ld call %u: JS %s, native %s\n", frames, i, kNames[id], kNames[c.id]); continue; }
            for (int j = 0; j < na; j++) {
                values++;
                if (!sameBits(c.a[j], a[j])) { if (++bad <= 15) std::printf("  ✗ frame %ld %s arg %d: JS %.17g, native %.17g\n", frames, kNames[id], j, a[j], c.a[j]); }
                else if (isFloatArg(id, j) && !sameBits((double)(float)c.a[j], (double)(float)a[j])) { if (++bad <= 15) std::printf("  ✗ float32\n"); }
            }
        }
        if (R.bad) { std::printf("truncated record\n"); return 1; }
    }
    std::printf("── native BINAURAL tracker vs binauralOffset.ts/binauralModes.ts: %ld frames + %ld events, %ld sink calls compared "
                "(source %ld, offset %ld, stereo %ld, dial %ld, ssbHint %ld, ssbHint2 %ld, spread %ld), %ld values — %ld differ\n",
                frames, events, callsCmp, perId[0], perId[1], perId[2], perId[3], perId[4], perId[5], perId[6], values, bad);
    if (frames < 1000 || callsCmp < 1000) { std::printf("  ✗ too little compared — the dump is wrong\n"); return 1; }
    return bad ? 1 : 0;
}
