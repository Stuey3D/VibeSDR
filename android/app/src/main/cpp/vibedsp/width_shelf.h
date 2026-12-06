#pragma once
// ★★★ b103 BINAURAL WIDTH TREBLE CUT (Stuart 12-06, 648 / 630 SAM binaural recordings).
//
// Binaural AM puts the lower sideband in the left ear and the upper in the right. The programme is the
// same in both, so it sits in the MIDDLE (M = (L+R)/2); what differs between the ears — the WIDTH,
// S = (L−R)/2 — is the two sidebands' independent noise, plus any co-channel station's offset energy.
// With NR on (MID NR: the side follows the centre's gain) the width's hiss above ~1.5 kHz stood level
// with the centre's in quiet passages: "Binaural brings the hiss back but it's in the width".
//
// This is a high shelf on S only: −20 dB above 1200 Hz (RBJ, S = 1). The centre — the station's own
// audio, treble and all — is never touched. Measured on the recordings: −20 dB is within 0.3 dB of
// removing the treble width entirely; below 1.2 kHz the width (the voices' pitch and vowels, where
// binaural places a co-channel station) is kept. Stuart, on the 630 co-channel clip at −20 dB: "still
// really good … the country and western perhaps ended up more clear" — it no longer fights hiss for
// ear time. Linear and time-invariant: no pumping, nothing to judge, so it is simply part of binaural.
//
// Header-only (no build list to touch). One instance per stereo path, DSP thread only.
#include <cmath>

namespace vibedsp {

class WidthShelf {
public:
    static constexpr double kCornerHz = 1200.0;
    static constexpr double kCutDb = -20.0;

    void configure(double fs) {
        fs_ = fs;
        const double A = std::pow(10.0, kCutDb / 40.0);
        const double w0 = 2.0 * M_PI * kCornerHz / fs;
        const double c = std::cos(w0), al = std::sin(w0) / 2.0 * std::sqrt(2.0), sa = 2.0 * std::sqrt(A) * al;
        const double a0 = (A + 1) - (A - 1) * c + sa;
        b0_ = A * ((A + 1) + (A - 1) * c + sa) / a0;
        b1_ = -2 * A * ((A - 1) + (A + 1) * c) / a0;
        b2_ = A * ((A + 1) + (A - 1) * c - sa) / a0;
        a1_ = 2 * ((A - 1) - (A + 1) * c) / a0;
        a2_ = ((A + 1) - (A - 1) * c - sa) / a0;
        reset();
    }
    double rate() const { return fs_; }
    void reset() { x1_ = x2_ = y1_ = y2_ = 0.0; }

    /** L and R in place: M kept, S shelved. */
    void process(float* l, float* r, int n) {
        if (!l || !r || fs_ <= 0.0) return;
        for (int i = 0; i < n; ++i) {
            const double m = 0.5 * ((double)l[i] + r[i]), s = 0.5 * ((double)l[i] - r[i]);
            double y = b0_ * s + b1_ * x1_ + b2_ * x2_ - a1_ * y1_ - a2_ * y2_;
            if (std::fabs(y) < 1e-25) y = 0.0;   // no denormals in silence
            x2_ = x1_; x1_ = s; y2_ = y1_; y1_ = y;
            l[i] = (float)(m + y); r[i] = (float)(m - y);
        }
    }

private:
    double fs_ = 0.0, b0_ = 1, b1_ = 0, b2_ = 0, a1_ = 0, a2_ = 0;
    double x1_ = 0, x2_ = 0, y1_ = 0, y2_ = 0;
};

}  // namespace vibedsp
