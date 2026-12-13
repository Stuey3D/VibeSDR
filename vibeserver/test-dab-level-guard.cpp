// The MP2 squeal guard's level test (android/app/src/main/cpp/vibe_dab_level_guard.h): isolated loud frames are still
// silenced; a reference learned from a near-silent unlocked start is relearned, never latched (Stuart, Pi 2 12B, 12-13:
// Radio 2 picked before the lock — slides and text, no audio for 23 s until another station and back).
#include "vibe_dab_level_guard.h"
#include <cstdio>
static int pass = 0, fail = 0;
static void ok(bool c, const char* what) { c ? ++pass : ++fail; std::printf("   %s %s\n", c ? "ok  " : "FAIL", what); }
int main() {
    std::printf("── the MP2 level guard\n");
    {   // a normal programme at RMS 0.15 with one squeal frame (RMS 2.0, peak 2.9 — impossible) and one 8x frame
        Mp2LevelGuard g; int silenced = 0;
        for (int i = 0; i < 200; ++i) {
            float pk = 0.5f; double rms = 0.15;
            if (i == 100) { pk = 2.9f; rms = 2.0; }
            if (i == 150) { pk = 1.2f; rms = 1.2; }
            if (!g.pass(pk, rms)) ++silenced;
        }
        ok(silenced == 2 && g.relearned == 0, "isolated squeals (impossible peak, 8x level): silenced, nothing relearned");
    }
    {   // the Pi 2 case: 20 near-silent frames at the unlocked start (RMS 0.001), then real audio at 0.15 for ever
        Mp2LevelGuard g; int silenced = 0, passedAfter = 0;
        for (int i = 0; i < 20; ++i) g.pass(0.003f, 0.001);
        for (int i = 0; i < 400; ++i) { if (g.pass(0.5f, 0.15)) ++passedAfter; else ++silenced; }
        ok(silenced == Mp2LevelGuard::kRelearn - 1 && g.relearned == 1, "a near-silent seed: 7 frames (168 ms) silenced, then relearned once");
        ok(passedAfter == 400 - silenced, "…and every frame after plays (was: all 400 silent)");
    }
    {   // a run of 7 loud frames (a burst of corruption) stays concealed and does not move the reference
        Mp2LevelGuard g;
        for (int i = 0; i < 50; ++i) g.pass(0.5f, 0.15);
        int silenced = 0; for (int i = 0; i < 7; ++i) if (!g.pass(1.4f, 1.3)) ++silenced;
        const bool after = g.pass(0.5f, 0.15);
        ok(silenced == 7 && g.relearned == 0 && after, "7 loud frames in a row: all silenced, no relearn, the programme then plays");
    }
    std::printf("\n%d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
