#pragma once
#include <cstdint>

/** ★★★ THE MP2 SQUEAL GUARD'S LEVEL TEST (vibe-mp2; the measurement and the reasons: DabService's mp2 loop). A frame is
 *  passed, or concealed (silenced): a peak no valid frame can reach (> 1.5), or a level 6× this service's running average.
 *  ★★★ 12-13 THE REFERENCE MUST NOT LATCH (Stuart, Pi 2 12B: Radio 2 picked before the lock — slides and text, NO audio for
 *  23 s until Radio 1 and back; "I'd rather it fixed than have users met with silence"). The average learns only from
 *  frames it passes: seeded from the near-silent / garbage frames of an unlocked start, EVERY real frame was "6× too loud",
 *  silenced, and the reference could never move again. A squeal is an isolated frame (15 of 2439 measured); kRelearn in a
 *  row is the REFERENCE being wrong — relearn from that frame and pass it. */
struct Mp2LevelGuard {
    static constexpr int kRelearn = 8;   ///< 8 frames (192 ms) all "6× too loud"
    double ref = 0.0; int run = 0; uint32_t relearned = 0;
    /** True: pass the frame. `relearnedFrom` (optional): set to the old reference when this frame relearned it, else 0. */
    bool pass(float pk, double rms, double* relearnedFrom = nullptr) {
        if (relearnedFrom) *relearnedFrom = 0.0;
        const bool impossible = pk > 1.5f;
        bool wayOut = ref > 0.0 && rms > ref * 6.0;
        if (wayOut && !impossible && ++run >= kRelearn) { if (relearnedFrom) *relearnedFrom = ref; ref = rms; wayOut = false; ++relearned; }
        if (!wayOut) run = 0;
        if (impossible || wayOut) return false;
        if (rms > 0.0) ref = ref > 0.0 ? ref * 0.98 + rms * 0.02 : rms;
        return true;
    }
};

