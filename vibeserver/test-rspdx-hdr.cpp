// test-rspdx-hdr.cpp — the RSPdx HDR rule (vibe_rspdx_hdr.h), against a fake SDRplay API that records every Update
// and models what the API does with HDR (as read from OpenRSP 3.15.2-20's RSPdx path):
//   · HDR is active when hdrEnable == 1 and rfHz < 2 MHz;
//   · while active the API delivers fs/4 (fs/3 at 6 MHz) and is centred on rfHz only when fs == 8 MHz;
//   · otherwise it delivers fs.
//
// ★★ The fault this pins (Sloper's RSPdx, 2026-12-03): HDR on at FM, retune to 600 kHz → beta100 sent Update(Frf)
//    alone, the converter stayed at 2 MS/s, the API handed back 500 kS/s of mis-tuned IQ and the server "locked up".
//    The first case below replays that sequence and shows the fake reproduces it; the rest drive the fixed sequence
//    (the same plan() calls SdrplaySource makes) and check what the radio would deliver.
//
//   g++ -std=c++17 -I android/app/src/main/cpp vibeserver/test-rspdx-hdr.cpp -o /tmp/t && /tmp/t
#include "vibe_rspdx_hdr.h"
#include <cstdio>
#include <string>
#include <vector>

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { std::printf("  FAIL: " __VA_ARGS__); std::printf("\n"); ++fails; } } while (0)

using namespace vibe::rspdxhdr;

// The update reasons we use, by name (values are irrelevant to the model).
enum : unsigned { kFs = 1, kFrf = 2, kHdr = 4 /* Ext1 HdrEnable */ };

struct FakeApi {
    // the parameter block the caller writes
    double fsHz = 2.0e6, rfHz = 90.9e6; uint8_t hdrEnable = 0;
    // what the radio has applied (latched on Update, as the API does)
    double hwFs = 2.0e6, hwRf = 90.9e6; uint8_t hwHdr = 0;
    std::vector<unsigned> calls;
    void update(unsigned why) {
        calls.push_back(why);
        hwFs = fsHz; hwRf = rfHz; hwHdr = hdrEnable;   // one Update latches the whole block
    }
    bool hdrActive() const { return hwHdr == 1 && hwRf < 2.0e6; }
    double delivered() const { return hdrActive() ? (hwFs == 6.0e6 ? hwFs / 3 : hwFs / 4) : hwFs; }
    bool centred() const { return !hdrActive() || hwFs == 8.0e6 || hwFs == 6.0e6; }
};

// The fixed sequence, as SdrplaySource::setFrequency does it.
static void tuneFixed(FakeApi& a, bool wanted, double hz, double rate) {
    a.rfHz = hz;
    const Plan p = plan(wanted, hz, rate, /*ordinaryFs*/ rate, a.fsHz, a.hdrEnable);
    if (p.fsChange || p.hdrChange) {
        a.fsHz = p.fsHz; a.hdrEnable = p.hdrEnable;
        a.update((p.fsChange ? kFs : 0) | kFrf | (p.hdrChange ? kHdr : 0));
    } else {
        a.update(kFrf);
    }
}
// And SdrplaySource::setHdr.
static void setHdrFixed(FakeApi& a, bool on, double rate) {
    const Plan p = plan(on, a.rfHz, rate, rate, a.fsHz, a.hdrEnable);
    if (p.fsChange || p.hdrChange) {
        a.fsHz = p.fsHz; a.hdrEnable = p.hdrEnable;
        a.update((p.fsChange ? kFs : 0) | (p.hdrChange ? kHdr : 0));
    }
}

int main() {
    std::printf("RSPdx HDR — when it may run, and what the radio delivers\n");

    {   // ── beta100's sequence: HDR written straight through at FM, then Update(Frf) alone to 600 kHz
        FakeApi a;
        a.hdrEnable = 1; a.update(kHdr);              // setHdr(true) at 90.9 MHz
        CHECK(!a.hdrActive() && a.delivered() == 2.0e6, "beta100: HDR inert at FM");
        a.rfHz = 600e3; a.update(kFrf);               // setFrequency(600 kHz)
        CHECK(a.hdrActive(), "beta100: the retune engages HDR");
        CHECK(a.delivered() == 500e3, "beta100: the radio delivers a quarter of the rate (%.0f)", a.delivered());
        CHECK(!a.centred(), "beta100: and the NCO is not centred at a 2 MHz converter");
        std::printf("  beta100 replay: HDR engaged by Frf alone -> %.0f S/s, centred=%d (the lock-up)\n",
                    a.delivered(), (int)a.centred());
    }

    {   // ── fixed: HDR wanted at FM — the API never sees hdrEnable=1 above 2 MHz
        FakeApi a;
        setHdrFixed(a, true, 2.0e6);
        CHECK(a.hdrEnable == 0 && a.calls.empty(), "fixed: switching HDR on at FM writes nothing");
        tuneFixed(a, true, 27.0e6, 2.0e6);
        CHECK(a.hwHdr == 0 && a.delivered() == 2.0e6, "fixed: 27 MHz untouched");
        tuneFixed(a, true, 2.1e6, 2.0e6);
        CHECK(a.hwHdr == 0 && a.delivered() == 2.0e6, "fixed: 2.100 MHz untouched (Sloper's boundary)");
        // FM -> MW: ONE Update carrying the rate, the frequency and HDR
        a.calls.clear();
        tuneFixed(a, true, 600e3, 2.0e6);
        CHECK(a.calls.size() == 1 && a.calls[0] == (kFs | kFrf | kHdr), "fixed: one Update(Fs|Frf, HdrEnable) into MW");
        CHECK(a.hdrActive() && a.hwFs == 8.0e6, "fixed: HDR live with the converter at 8 MHz");
        CHECK(a.delivered() == 2.0e6 && a.centred(), "fixed: delivers the server's 2 MS/s, centred (%.0f)", a.delivered());
        // within MW / to 160 m: ordinary retunes
        a.calls.clear();
        tuneFixed(a, true, 1.215e6, 2.0e6);
        tuneFixed(a, true, 1.85e6, 2.0e6);
        CHECK(a.calls.size() == 2 && a.calls[0] == kFrf && a.calls[1] == kFrf, "fixed: retunes inside HDR are Frf only");
        CHECK(a.delivered() == 2.0e6 && a.centred(), "fixed: 160 m in HDR still 2 MS/s");
        // back up to 7.074: released in one Update, converter back to 2 MHz
        a.calls.clear();
        tuneFixed(a, true, 7.074e6, 2.0e6);
        CHECK(a.calls.size() == 1 && a.calls[0] == (kFs | kFrf | kHdr), "fixed: one Update out of HDR");
        CHECK(!a.hdrActive() && a.hwHdr == 0 && a.hwFs == 2.0e6 && a.delivered() == 2.0e6, "fixed: released cleanly");
    }

    {   // ── a rate HDR cannot deliver: HDR stays off in the hardware, the stream keeps its rate
        for (double rate : {2.4e6, 3.0e6, 6.0e6, 8.0e6}) {
            FakeApi a; a.fsHz = a.hwFs = rate;
            setHdrFixed(a, true, rate);
            tuneFixed(a, true, 600e3, rate);
            CHECK(a.hwHdr == 0 && a.delivered() == rate, "fixed: at %.0f S/s HDR is held off (delivers %.0f)",
                  rate, a.delivered());
            CHECK(whyNotLive(true, 600e3, rate) != nullptr, "fixed: and says why at %.0f", rate);
        }
    }

    {   // ── switching HDR on/off while already below 2 MHz
        FakeApi a;
        tuneFixed(a, false, 999e3, 2.0e6);
        CHECK(!a.hdrActive() && a.delivered() == 2.0e6, "off at MW: ordinary path");
        a.calls.clear();
        setHdrFixed(a, true, 2.0e6);
        CHECK(a.calls.size() == 1 && a.calls[0] == (kFs | kHdr), "on at MW: one Update(Fs, HdrEnable)");
        CHECK(a.delivered() == 2.0e6 && a.centred(), "on at MW: 2 MS/s centred");
        a.calls.clear();
        setHdrFixed(a, false, 2.0e6);
        CHECK(a.calls.size() == 1 && !a.hdrActive() && a.hwFs == 2.0e6, "off again at MW: one Update back");
    }

    {   // ── the LNA ladder (states 0..n-1), per band and on the HDR path
        struct { double hz; bool hdr; int n; } t[] = {
            {600e3, true, 22}, {600e3, false, 19}, {7.074e6, false, 19}, {27e6, false, 20}, {55e6, false, 25},
            {90.9e6, false, 27}, {300e6, false, 28}, {433e6, false, 21}, {1296e6, false, 19},
        };
        for (auto& c : t) CHECK(lnaStates(c.hz, c.hdr) == c.n, "LNA states at %.3f MHz%s = %d (want %d)",
                                c.hz / 1e6, c.hdr ? " HDR" : "", lnaStates(c.hz, c.hdr), c.n);
        // Sloper's LNA 18 at FM is legal at MW on both paths — the clamp leaves it alone
        CHECK(18 < lnaStates(600e3, true) && 18 < lnaStates(600e3, false), "LNA 18 is legal below 2 MHz");
    }

    std::printf(fails ? "FAILED: %d\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
