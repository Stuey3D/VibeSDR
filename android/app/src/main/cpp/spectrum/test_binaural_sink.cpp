// test_binaural_sink.cpp — CBinauralSink hands the tracker's calls to the registered BinauralTuning handle with the RN
// bridge's own conversions (VibePowerModule.swift / VibeStreamModule.kt: float for offset / dead / full / spread edges,
// int for source / hint / kind, double for dial and the two SSB hints), nothing before a handle is registered, and a
// registered function table (Android: the owning library's) is the one called. The vibe_binaural_* here are stubs.
#include "binaural_sink.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static std::vector<std::string> gLog;
static void logIt(const char* who, void* h, const char* fmt, double a, double b, double c) {
    char buf[256]; std::snprintf(buf, sizeof buf, fmt, a, b, c);
    gLog.push_back(std::string(who) + (h == (void*)0x1234 ? "@h " : "@? ") + buf);
}
extern "C" {
void vibe_binaural_set_source(void* h, int s, float d, float f) { logIt("own", h, "source %g %.9g %.9g", s, d, f); }
void vibe_binaural_set_offset(void* h, float hz, int v) { logIt("own", h, "offset %.9g %g%g", hz, v, 0); }
void vibe_binaural_set_stereo(void* h, int x) { logIt("own", h, "stereo %g%g%g", x, 0, 0); }
void vibe_binaural_set_dial(void* h, double hz) { logIt("own", h, "dial %.17g%g%g", hz, 0, 0); }
void vibe_binaural_set_ssb_hint(void* h, double hz, int v) { logIt("own", h, "hint %.17g %g%g", hz, v, 0); }
void vibe_binaural_set_ssb_hint2(void* h, double hz, int v) { logIt("own", h, "hint2 %.17g %g%g", hz, v, 0); }
void vibe_binaural_set_spread(void* h, int k, float lo, float hi) { logIt("own", h, "spread %g %.9g %.9g", k, lo, hi); }
}
static void otherOffset(void* h, float hz, int v) { logIt("other", h, "offset %.9g %g%g", hz, v, 0); }

int main() {
    using vibespec::CBinauralSink;
    int fails = 0;
    auto expect = [&](const char* what, const std::string& want) {
        const std::string got = gLog.empty() ? "(none)" : gLog.back();
        if (got != want) { fails++; std::printf("  ✗ %s: want '%s' got '%s'\n", what, want.c_str(), got.c_str()); }
        else std::printf("  ✓ %s\n", what);
        gLog.clear();
    };
    CBinauralSink& s = CBinauralSink::shared();
    s.setBinauralDial(7074000.5);
    if (!gLog.empty()) { fails++; std::printf("  ✗ a call before registration reached the engine\n"); } else std::printf("  ✓ nothing before a handle is registered\n");
    vibe_binaural_register_tracker_handle((void*)0x1234);
    const double hz = 123.456789012345;   // not a float: the bridge narrows it
    s.setBinauralOffset(hz, true);
    char want[128]; std::snprintf(want, sizeof want, "own@h offset %.9g 10", (double)(float)hz);
    expect("offset → float, valid → 1", want);
    s.setBinauralSource(2, 50, 1000.0000001);
    std::snprintf(want, sizeof want, "own@h source 2 50 %.9g", (double)(float)1000.0000001);
    expect("source → int, dead/full → float", want);
    s.setBinauralDial(7074000.123456789);
    std::snprintf(want, sizeof want, "own@h dial %.17g00", 7074000.123456789);
    expect("dial stays double", want);
    s.setBinauralSsbHint(7073819.987654321, false);
    expect("ssb hint stays double, valid → 0", "own@h hint 7073819.9876543209 00");
    s.setBinauralSsbHint2(7075000.25, true);
    expect("ssb hint2", "own@h hint2 7075000.25 10");
    s.setBinauralStereo(7);
    expect("stereo hint", "own@h stereo 700");
    s.setBinauralSpread(2, 50, 2700);
    expect("spread", "own@h spread 2 50 2700");
    VibeBinauralApi t = *vibe_binaural_api();
    t.set_offset = otherOffset;
    vibe_binaural_register_tracker((void*)0x1234, &t);
    s.setBinauralOffset(-40, false);
    expect("a registered table is the one called", "other@h offset -40 00");
    vibe_binaural_register_tracker(nullptr, nullptr);
    s.setBinauralOffset(1, true);
    if (!gLog.empty()) { fails++; std::printf("  ✗ a call after unregistering reached the engine\n"); } else std::printf("  ✓ unregistered: nothing\n");
    std::printf("── CBinauralSink: %s\n", fails ? "FAILED" : "ok");
    return fails ? 1 : 0;
}
