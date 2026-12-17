// test_auto_squelch.cpp — replays scripts/parity_trackers_dump.ts's squelch.bin through auto_squelch.h: on every frame the
// native AUTO SQUELCH must give the JS block's (SDRScreen onSpectrum) autoOk, decide, gate, send and tracker state —
// BIT-IDENTICAL doubles — and channelExcessDb the same on both geometries.
// ★ 12-17 also VFO B (SqlAutoTrack, SDRScreen L11119–11125 with its send rule) and the meter core's HOOK
//   (auto_squelch_hook.h): A again through AutoSqlHookImpl::stepA with AutoSqlIn mapped as meter_core.cpp maps it — the
//   same decide and the same queued sends — and B only through the hook (stepB + the queue).
// Run: test_auto_squelch <dir>/squelch.bin
#include "auto_squelch.h"
#include "auto_squelch_hook.h"
#include "test_parity_reader.h"

#include <cmath>
#include <cstdio>

using namespace vibespec;

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: test_auto_squelch <squelch.bin>\n"); return 2; }
    ParityReader R;
    if (!R.open(argv[1])) { std::printf("cannot read %s\n", argv[1]); return 2; }
    AutoSquelch trk;
    AutoSqlHookImpl hook;
    std::vector<SqlSendEvent> ev;
    std::vector<float> bins;
    long frames = 0, ran = 0, sends = 0, opens = 0, checks = 0, bad = 0, resets = 0, bTicks = 0, bSends = 0, bResets = 0;
    auto mc = [](double f, const std::string& m, double lo, double hi) {
        MeterChan c; c.frequency = f; c.lo = lo; c.hi = hi; std::snprintf(c.mode, sizeof c.mode, "%s", m.c_str()); return c;
    };
    auto fail = [&](const char* what, double want, double got) {
        if (++bad <= 12) std::printf("  ✗ frame %ld %s: JS %.17g, native %.17g\n", frames, what, want, got);
    };
    while (R.more()) {
        const uint8_t tag = R.u8();
        if (tag == 'R') { trk.reset(); hook.resetA(); resets++; continue; }
        if (tag == 'b') { hook.resetB(); bResets++; continue; }
        if (tag == 'B') {
            AutoSqlIn in;
            in.backend = kBkVibe; in.chan = R.f64();
            const double f0 = R.f64(); const std::string m = R.str(); const double lo = R.f64(), hi = R.f64();
            in.chanSlot = mc(f0, m, lo, hi);
            in.binsCenterHz = R.f64(); in.binsBwHz = R.f64();
            in.excessCenterHz = in.binsCenterHz; in.excessBwHz = in.binsBwHz;   // meter_core.cpp: B's excess on the true geometry
            in.margin = R.f64(); in.nowMs = R.f64(); in.topRaw = R.f64(); in.vsSquelchB = R.f64();
            in.bins = bins.data(); in.n = (int)bins.size();
            const bool eGot = R.b(); const double eWant = R.f64(); const bool eSent = R.b(); const double eShown = R.f64();
            const double eBase = R.f64(), eNear = R.f64(), eOpenAt = R.f64(); const bool eEver = R.b(), eHas = R.b(); const double eSentV = R.f64();
            if (R.bad) { std::printf("truncated B record\n"); return 1; }
            hook.stepB(in);
            sqlSendsDrain(ev);
            bTicks++; checks += 9;
            const SqlAutoTrack& T = hook.b();
            (void)eGot;
            if ((ev.size() == 1) != eSent) fail("B sent", eSent, (double)ev.size());
            if (eSent && ev.size() == 1 && (ev[0].vfo != 'B' || !sameBits(ev[0].db, eWant))) fail("B want", eWant, ev[0].db);
            if (eSent) bSends++;
            if (!sameBits(T.shown, eShown)) fail("B shown", eShown, T.shown);
            if (!sameBits(T.base, eBase)) fail("B base", eBase, T.base);
            if (!sameBits(T.near, eNear)) fail("B near", eNear, T.near);
            if (!sameBits(T.openAt, eOpenAt)) fail("B openAt", eOpenAt, T.openAt);
            if (T.everShut != eEver) fail("B everShut", eEver, T.everShut);
            if (T.hasSent != eHas || (eHas && !sameBits(T.sent, eSentV))) fail("B sent value", eSentV, T.sent);
            if (hook.shownB() != T.shown && !(T.shown != T.shown)) fail("B shownB()", T.shown, hook.shownB());
            continue;
        }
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
        // …and through the meter core's hook, mapped as meter_core.cpp L351–367 maps it
        if (f.enabled && o.autoOk) {
            AutoSqlIn in;
            in.backend = kBkKiwi; in.chan = f.autoChan; in.margin = f.margin; in.nowMs = f.nowMs; in.sqlSnr = f.sqlSnr;
            in.bins = f.bins; in.n = (int)f.nBins;
            in.binsCenterHz = f.viewCenterHz; in.binsBwHz = f.viewBwHz;
            if (ab) { in.chanSlot = mc(aFreq, aMode, aLo, aHi); in.excessCenterHz = in.binsCenterHz; in.excessBwHz = in.binsBwHz; }
            else { in.chanSlot = mc(sFreq, sMode, sLo, sHi); in.excessCenterHz = sFreq; in.excessBwHz = f.bwHz; }
            const double d = hook.stepA(in);
            sqlSendsDrain(ev);
            checks += 2;
            if (!sameBits(d, eDecide)) fail("hook decide", eDecide, d);
            const bool want = eSend != 0;
            if ((ev.size() == 1) != want) fail("hook sends", want, (double)ev.size());
            else if (want && (ev[0].vfo != 'A' || ev[0].backend != kBkKiwi || ev[0].open != (eSend == 1)
                              || (eSend == 2 && !sameBits(ev[0].db, eSendDb)))) fail("hook send", eSendDb, ev[0].db);
        }
        const double x1 = channelExcessDb(f.bins, f.nBins, sFreq, f.bwHz, sFreq, sLo, sHi);
        const double x2 = channelExcessDb(f.bins, f.nBins, f.viewCenterHz, f.viewBwHz, aFreq, aLo, aHi);
        if (!sameBits(x1, eEx1)) fail("excess (status)", eEx1, x1);
        if (!sameBits(x2, eEx2)) fail("excess (A slot)", eEx2, x2);
    }
    std::printf("── native AUTO SQUELCH vs SDRScreen's JS: A %ld frames (%ld tracked, %ld resets), %ld sends (%ld open) — direct and "
                "through the meter hook; B (SqlAutoTrack) %ld ticks, %ld sends, %ld resets; %ld values compared — %ld differ\n",
                frames, ran, resets, sends, opens, bTicks, bSends, bResets, checks, bad);
    if (bTicks < 1000 || bSends < 50) { std::printf("  ✗ too little of VFO B compared — the dump is wrong\n"); return 1; }
    if (frames < 1000) { std::printf("  ✗ too few frames — the dump is wrong\n"); return 1; }
    return bad ? 1 : 0;
}
