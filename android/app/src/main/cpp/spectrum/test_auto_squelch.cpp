// test_auto_squelch.cpp — replays scripts/parity_trackers_dump.ts's squelch.bin through auto_squelch.h: on every frame the
// native AUTO SQUELCH must give the JS block's (SDRScreen onSpectrum) autoOk, decide, gate, send and tracker state —
// BIT-IDENTICAL doubles — and channelExcessDb the same on both geometries.
// Run: test_auto_squelch <dir>/squelch.bin
#include "auto_squelch.h"
#include "test_parity_reader.h"

#include <cmath>
#include <cstdio>

using namespace vibespec;

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: test_auto_squelch <squelch.bin>\n"); return 2; }
    ParityReader R;
    if (!R.open(argv[1])) { std::printf("cannot read %s\n", argv[1]); return 2; }
    AutoSquelch trk;
    std::vector<float> bins;
    long frames = 0, ran = 0, sends = 0, opens = 0, checks = 0, bad = 0, resets = 0;
    auto fail = [&](const char* what, double want, double got) {
        if (++bad <= 12) std::printf("  ✗ frame %ld %s: JS %.17g, native %.17g\n", frames, what, want, got);
    };
    while (R.more()) {
        const uint8_t tag = R.u8();
        if (tag == 'R') { trk.reset(); resets++; continue; }
        if (tag != 'F') { std::printf("bad record tag %d at %zu\n", tag, R.p); return 1; }
        AutoSquelchFrame f;
        f.enabled = R.b(); f.autoChan = R.f64();
        R.f32s(bins); f.bins = bins.data(); f.nBins = bins.size();
        const double sFreq = R.f64(); const std::string sMode = R.str(); const double sLo = R.f64(), sHi = R.f64();
        f.status = SqlChannel{sFreq, sMode, sLo, sHi};
        f.bwHz = R.f64(); f.viewCenterHz = R.f64(); f.viewBwHz = R.f64();
        const bool ab = R.b();
        const double aFreq = R.f64(); const std::string aMode = R.str(); const double aLo = R.f64(), aHi = R.f64();
        const SqlChannel other{aFreq, aMode, aLo, aHi};
        f.other = ab ? &other : nullptr;
        f.sqlSnr = R.f64(); f.margin = R.f64(); f.nowMs = R.f64();
        // expected
        const bool eOk = R.b(), eRan = R.b(); const double eDecide = R.f64(); const bool eOpen = R.b();
        const uint8_t eSend = R.u8(); const double eSendDb = R.f64();
        const double eBase = R.f64(), eNear = R.f64(), eOpenAt = R.f64(); const bool eEver = R.b(), eSentOpen = R.b();
        const double eSentDb = R.f64(), eShown = R.f64();
        const double eEx1 = R.f64(), eEx2 = R.f64();
        if (R.bad) { std::printf("truncated record\n"); return 1; }

        const AutoSquelchOut o = trk.step(f);
        frames++;
        if (o.ran) ran++;
        if (o.send != SqlSend::None) { sends++; if (o.send == SqlSend::Open) opens++; }
        checks += 16;
        if (o.autoOk != eOk) fail("autoOk", eOk, o.autoOk);
        if (o.ran != eRan) fail("ran", eRan, o.ran);
        if (eRan) {
            if (!sameBits(o.decide, eDecide)) fail("decide", eDecide, o.decide);
            if (o.gateOpen != eOpen) fail("gateOpen", eOpen, o.gateOpen);
        }
        if ((uint8_t)o.send != eSend) fail("send kind", eSend, (double)(uint8_t)o.send);
        if (eSend == 2 && !sameBits(o.sendDb, eSendDb)) fail("send dB", eSendDb, o.sendDb);
        if (!sameBits(trk.base, eBase)) fail("base", eBase, trk.base);
        if (!sameBits(trk.near, eNear)) fail("near", eNear, trk.near);
        if (!sameBits(trk.openAt, eOpenAt)) fail("openAt", eOpenAt, trk.openAt);
        if (trk.everShut != eEver) fail("everShut", eEver, trk.everShut);
        if (trk.sentOpen != eSentOpen) fail("sentOpen", eSentOpen, trk.sentOpen);
        if (!sameBits(trk.sentDb, eSentDb)) fail("sentDb", eSentDb, trk.sentDb);
        if (!sameBits(trk.shown, eShown)) fail("shown", eShown, trk.shown);
        const double x1 = channelExcessDb(f.bins, f.nBins, sFreq, f.bwHz, sFreq, sLo, sHi);
        const double x2 = channelExcessDb(f.bins, f.nBins, f.viewCenterHz, f.viewBwHz, aFreq, aLo, aHi);
        if (!sameBits(x1, eEx1)) fail("excess (status)", eEx1, x1);
        if (!sameBits(x2, eEx2)) fail("excess (A slot)", eEx2, x2);
    }
    std::printf("── native AUTO SQUELCH vs SDRScreen's JS: %ld frames (%ld tracked, %ld resets), %ld sends (%ld open), %ld values compared — %ld differ\n",
                frames, ran, resets, sends, opens, checks, bad);
    if (frames < 1000) { std::printf("  ✗ too few frames — the dump is wrong\n"); return 1; }
    return bad ? 1 : 0;
}
