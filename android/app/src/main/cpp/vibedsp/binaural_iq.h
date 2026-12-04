// ★★ b101 BINAURAL I/Q (Stuart 12-04) — the classic phasing-receiver binaural for SSB and CW: the listener's audio as its
//    two quadrature channels, I to the LEFT ear and Q to the RIGHT, 90° apart at every audio frequency.
//
// WHY THIS CONSTRUCTION (and not the raw baseband I/Q with both sidebands open):
//   The pair is made from the FINISHED mono audio — after the SSB filter, AUTO, the AGC, the hiss ease, the notch and the NR —
//   so the sideband filtering the listener chose is kept (the opposite sideband does not come back, as it would through a
//   double-sided I/Q), and every one of those stages runs ONCE, on one channel: nothing can treat the two ears differently.
//   For a single-sideband signal this IS the I/Q of the filtered complex baseband (Q = the Hilbert transform of I), which is
//   what a phasing receiver's two audio channels carry (Thetis' BIN, KK7B's binaural receivers). With a constant 90°
//   interaural phase the time difference is 1/(4f): a low note (near zero beat) is placed well to one side (~830 µs at
//   300 Hz), a higher one nearer the middle (~250 µs at 1 kHz) — so two CW signals of different pitch, or a voice and a
//   heterodyne, sit in different places; and a steady tone is a point while the noise, spread over every frequency, is
//   heard as a wide diffuse field around it — the brain's own noise rejection does the rest.
//
// THE FILTER: two chains of four second-order allpass sections (Olli Niemitalo's 90° phase-difference network,
//   y[n] = a²·(x[n] + y[n−2]) − x[n−2]), one chain delayed one sample. Both are ALLPASS, so the two ears are EXACTLY the same
//   level at every frequency (level match by construction); the difference is 90° ± 0.7° from 0.0006·fs to 0.4994·fs
//   (30 Hz–24 kHz at 48 kHz). L + R summed is flat in magnitude (√2), so a mono fold loses nothing. Cost: 16 multiplies a
//   sample — at 48 kHz ~0.8 M/s, nothing on any server or phone.
//
// SIGN: the ear that LEADS is the side the note is heard on. The pair is signed so that a station ABOVE the dial leads in
//   the RIGHT ear (USB: R = −Q, which leads I by 90°) and one BELOW it in the LEFT (LSB: R = +Q, lagging) — higher RF to the
//   right, as Binaural Tuning places it. CW is demodulated as USB here, so CW is placed right of centre, lower notes
//   further out; the mono fold is the same either way.
#pragma once

#include <cstdint>

namespace vibedsp {

class BinauralIq {
public:
    /** lowerSideband: the audio is LSB's (the right ear lags instead of leading — see SIGN). */
    void setLowerSideband(bool lsb) { neg_ = !lsb; }
    void reset() {
        for (auto& s : a_) s = Sec{};
        for (auto& s : b_) s = Sec{};
        dA_ = 0.0f;
    }
    /** mono in → interleaved stereo out (L = I, R = Q). `out` holds 2·n floats; `in` may not alias `out`. */
    void process(const float* in, float* out, int n) {
        for (int i = 0; i < n; ++i) {
            const float x = in[i];
            float ya = x, yb = x;
            for (int k = 0; k < 4; ++k) ya = a_[k].step(ya, kA2[k]);
            for (int k = 0; k < 4; ++k) yb = b_[k].step(yb, kB2[k]);
            const float q = dA_; dA_ = ya;           // chain A, one sample late: Q (lags I by 90°)
            out[2 * i]     = yb;                     // chain B: I
            out[2 * i + 1] = neg_ ? -q : q;
        }
        // ★ denormal / NaN guard: a silent stream decays toward zero forever
        for (auto& s : a_) s.clean();
        for (auto& s : b_) s.clean();
        if (!(dA_ == dA_) || (dA_ > -1e-20f && dA_ < 1e-20f)) dA_ = 0.0f;
    }
    /** int16 mono → int16 interleaved stereo (the hosts' wire format). Clipped. */
    void processI16(const int16_t* in, int16_t* out, int n) {
        for (int i = 0; i < n; ++i) {
            float o[2];
            const float x = in[i] * (1.0f / 32768.0f);
            process(&x, o, 1);
            for (int c = 0; c < 2; ++c) {
                float v = o[c] * 32768.0f;
                v = v > 32767.0f ? 32767.0f : (v < -32768.0f ? -32768.0f : v);
                out[2 * i + c] = (int16_t)v;
            }
        }
    }

private:
    struct Sec {
        float x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        float step(float x, float a2) {
            const float y = a2 * (x + y2) - x2;
            x2 = x1; x1 = x; y2 = y1; y1 = y;
            return y;
        }
        void clean() {
            auto c = [](float& v) { if (!(v == v) || (v > -1e-20f && v < 1e-20f)) v = 0.0f; };
            c(x1); c(x2); c(y1); c(y2);
        }
    };
    // a² of Niemitalo's coefficients (path A: 0.6923878, 0.9360654322959, 0.9882295226860, 0.9987488452737;
    //                                  path B: 0.4021921162426, 0.8561710882420, 0.9722909545651, 0.9952884791278)
    static constexpr float kA2[4] = { 0.47940086f, 0.87621850f, 0.97659758f, 0.99749925f };
    static constexpr float kB2[4] = { 0.16175850f, 0.73302893f, 0.94534970f, 0.99059915f };
    Sec a_[4], b_[4];
    float dA_ = 0.0f;
    bool neg_ = true;   // USB: R = −Q (leads)
};

}  // namespace vibedsp
