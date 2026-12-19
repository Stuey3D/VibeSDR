// ★★★ VibeAGC FOR THE USRP (vibe_usrp_vibeagc.h, 12-19) — the loop's rules on made-up windows. Almere's B210: the AD9361's
// own AGC pumped every multiplex at once; a fixed 49 dB stopped the dark bands and the audio drops (Stuart 12-19). The loop
// must hold a steady band dead still, step down fast only on real clipping, and never climb on a fade or a burst.
#include "vibe_usrp_vibeagc.h"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

static int passes = 0, fails = 0;
static void ok(bool c, const std::string& what) { std::printf("  %s %s\n", c ? "[PASS]" : "[FAIL]", what.c_str()); (c ? passes : fails)++; }

using namespace vibeusrpagc;

// run `n` windows of (peak, rail) from gain `g`; returns the gain at the end and counts the writes
static int run(Loop& L, double& t, int g, int n, double pk, double rail, int* writes = nullptr) {
    for (int i = 0; i < n; ++i) {
        t += kWinS;
        const auto s = L.tick(t, pk, rail, g, 0, 760);
        if (s.tenth >= 0) { g = s.tenth; if (writes) ++*writes; }
    }
    return g;
}

int main() {
    {   Loop L; double t = 0; L.reset(t); int w = 0;
        const int g = run(L, t, 490, 7200, -9.0, 0, &w);   // an hour of a steady band inside the dead band
        ok(g == 490 && w == 0, "a steady band (peak -9 dBFS) for an hour: the gain never moves (49 dB, 0 writes)"); }
    {   Loop L; double t = 0; L.reset(t);
        int g = run(L, t, 490, 1, -0.1, 1e-4);
        ok(g == 490, "one window on the rail: nothing yet (a burst)");
        g = run(L, t, g, 1, -0.1, 1e-4);
        ok(g == 460, "two running: down 3 dB at once (clipping)"); }
    {   Loop L; double t = 0; L.reset(t); int w = 0;
        int g = run(L, t, 490, 5, -3.0, 0, &w);
        ok(g == 490, "hot but not clipping for 2.5 s: held");
        g = run(L, t, g, 1, -3.0, 0, &w);
        ok(g == 480 && w == 1, "…3 s: down 1 dB"); }
    {   Loop L; double t = 0; L.reset(t);
        int g = run(L, t, 300, 19, -20.0, 0);
        ok(g == 300, "quiet for 9.5 s: held");
        g = run(L, t, g, 1, -20.0, 0);
        ok(g == 310, "quiet for 10 s: up 1 dB");
        g = run(L, t, g, 19, -20.0, 0);
        ok(g == 310, "…and the next climb waits another 10 s"); }
    {   Loop L; double t = 0; L.reset(t);
        int g = 400;
        for (int i = 0; i < 40; ++i) g = run(L, t, g, 1, (i % 10 == 0) ? -8.0 : -25.0, 0);   // deep fades, the band's peaks return every 5 s
        ok(g == 400, "a fading band whose loudest returns inside 10 s: never climbs"); }
    {   Loop L; double t = 0; L.reset(t);
        const int g = run(L, t, 20, 200, -0.1, 1e-3);
        ok(g == 0, "clipping at the bottom of the range: stops at 0 dB, no lower"); }
    {   Loop L; double t = 0; L.reset(t);
        const int g = run(L, t, 750, 200, -40.0, 0);
        ok(g == 760, "silence at the top: stops at the radio's highest gain"); }
    {   // ★★ 12-19 the port change (Stuart's B210, A -> B): AUTO there must not hand the gain back to the chip. No radio here,
        //   so the driver's own lines are read.
        std::ifstream f("android/app/src/main/cpp/usrp_source.cpp");
        const std::string src((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        const size_t a = src.find("bool UsrpSource::setAntenna("), b = src.find("uint64_t UsrpSource::takeOverflows", a);
        ok(a != std::string::npos && b != std::string::npos, "the driver's port change found");
        const std::string fn = a == std::string::npos || b == std::string::npos ? "" : src.substr(a, b - a);
        const size_t on = fn.find("set_rx_agc(true"), guard = fn.find("!vagcWanted()");
        ok(on != std::string::npos && guard != std::string::npos && guard < on && fn.find("set_rx_agc(true", on + 1) == std::string::npos,
           "a port change turns the chip's AGC on only when VibeAGC is off");
        ok(fn.find("vagcReset.store(true)") != std::string::npos, "a new port starts the loop afresh"); }
    std::printf("test-usrp-vibeagc: %d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
