// vibe_airm_auto.h — WHETHER "AUTO INTERFERENCE REMOVAL" (the OTH-radar canceller, vibe_periodic_cancel.h) RUNS ON THIS BOX.
//
// ★★★ Stuart, 2026-12-04: an owner option in Setup › Modes and decoders, like FT8 dig deeper — THE BENCHMARK SETS THE
//     DEFAULT, NEVER HIDES: on for Pi 4 / Pi 5 / x86-class boxes, off on Pi 2-class ones, and the owner's word always wins.
//   1. The OWNER's word, once given: "wefax+airm" (on) or "wefax-airm" (off) in the radio's mode list.
//   2. Otherwise from what this box measured: the benchmark's "dec_airm" row (pcbench::activePct — a centred canceller
//      removing a fractional-period radar on a 12 kS/s tap) below kGreenPct of a core = on. Pi 2 (12-04, before the
//      12-04 speed-ups): 4.8 %; after them ≈ 2.4 % (estimated from the M5 at the measured ×113): off. A Pi 4 ≈ 0.7 %: on.
//   3. No benchmark row (a benchmark from before b101, or none): the server measures the row once by itself (it is a
//      fraction of a second of one core, even on a Pi 2) and that decides. Off until then.
// Standing by (no radar) costs well under 0.1 % of a Pi 2 core per decoder either way; "off" means no canceller at all.
// Pure: the shim, the setup page's reading of it and test-periodic-cancel use the same rule.
#pragma once
#include "decoders/ft8_deep_auto.h"   // rowPct, Choice, ownerChoice — the same shapes

#include <string>

namespace vibe {
namespace airm {

constexpr double kGreenPct = 1.5;   ///< the dec_airm row below this = on (== AIRM_GREEN in vibe_setup_page.h)
using Choice = ft8deep::Choice;
inline Choice ownerChoice(bool hasOn, bool hasOff) { return ft8deep::ownerChoice(hasOn, hasOff); }

/** −1 = the benchmark says nothing (measure), 0 = off, 1 = on. */
inline int fromBench(const std::string& j) {
    if (j.empty()) return -1;
    double p = -1;
    const int f = ft8deep::rowPct(j, "dec_airm", &p);
    if (f == 1 && p >= 0) return p < kGreenPct ? 1 : 0;
    return -1;
}
/** ★★ THE DECISION. `probePct` = the server's own measurement (−1 = none yet); `needProbe` set when nothing decides yet. */
inline bool decide(Choice owner, const std::string& benchJson, double probePct, bool& needProbe) {
    needProbe = false;
    if (owner == Choice::On) return true;
    if (owner == Choice::Off) return false;
    const int b = fromBench(benchJson);
    if (b >= 0) return b == 1;
    if (probePct >= 0) return probePct < kGreenPct;
    needProbe = true;
    return false;
}

} // namespace airm
} // namespace vibe
