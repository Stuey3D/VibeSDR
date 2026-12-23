// vibe_dab_limiter.h — DAB+ PEAK LIMITER, after FAAD2's float and before the 16-bit step that feeds Opus.
//
// ★★★ 12-23 WHY (Stuart, on IQ captures decoded once with FAAD2): heavily processed stations come out of the decoder OVER
//     FULL SCALE — 11A's Radio X Classic Rock / Absolute 90s / KISSTORY peak +3.0…+3.7 dBFS (about 10 samples a second over),
//     7D's FLEX FM +5.3 dBFS (1.85×, ~266 samples a second over). The server clamped them at ±1.0 before int16 → Opus: hard
//     clipping, 36 dB below the music on Flex FM and 29 dB below its real stereo in the side. "If we can feed the analog side a
//     clean digital encode we have a cleaner wider signal before any spatial."
// ★★ WHAT IT DOES: nothing at all below the ceiling (−1 dBFS) — the loudness is untouched, every client gets finished audio
//     and needs to know nothing. A peak that would pass the ceiling is met by a smooth dip in gain that starts 3 ms BEFORE it
//     (the lookahead) and lets go over ~50 ms. ONE gain for both channels, so the stereo image never moves.
// ★ GUARANTEE (min-hold then box average, Kiesel's lookahead limiter): every output sample is ≤ the ceiling. The gain the box
//   average gives a sample is a mean of window minima that each include that sample's own need, so it can never be above it.
//   The release only slows the gain's RISE, so it cannot break that either.
// ★ Cost: per stereo frame a deque push/pop and a running sum — nothing next to the Opus encode. Latency: kLook frames (3 ms).
#pragma once

#include <cmath>
#include <cstddef>
#include <vector>

namespace vibedab {

class PeakLimiter {
public:
    static constexpr int   kLook = 144;          // 3 ms at 48 kHz: the lookahead and the attack
    static constexpr float kCeiling = 0.891251f; // −1 dBFS
    explicit PeakLimiter(float releaseSec = 0.050f, float rate = 48000.f)
        : rel_(1.f - std::exp(-1.f / (releaseSec * rate))),
          dl_(kLook * 2, 0.f), need_(kLook + 1, 1.f), minQ_(kLook + 1), box_(kLook, 1.f) {}

    void reset() {
        std::fill(dl_.begin(), dl_.end(), 0.f); std::fill(need_.begin(), need_.end(), 1.f);
        std::fill(box_.begin(), box_.end(), 1.f); qh_ = qt_ = 0; t_ = 0; boxSum_ = double(kLook); g_ = 1.f; pos_ = 0;
        overs_ = 0; worst_ = 1.f;
    }

    /** In place, interleaved stereo, `frames` frames. */
    void process(float* st, size_t frames) {
        for (size_t i = 0; i < frames; ++i) {
            const float l = st[2 * i], r = st[2 * i + 1];
            const float pk = std::fmax(std::fabs(l), std::fabs(r));
            const float need = pk > kCeiling ? kCeiling / pk : 1.f;
            if (pk > kCeiling) { ++overs_; if (need < worst_) worst_ = need; }
            // sliding MINIMUM of `need` over the last kLook+1 inputs (a monotonic queue, indices into a ring)
            const long long t = t_++;
            while (qt_ > qh_ && minQ_[size_t(qh_ % (kLook + 1))] < t - kLook) ++qh_;   // expired first: room for the new one
            need_[size_t(t % (kLook + 1))] = need;
            while (qt_ > qh_ && need_[size_t(minQ_[size_t((qt_ - 1) % (kLook + 1))] % (kLook + 1))] >= need) --qt_;
            minQ_[size_t(qt_ % (kLook + 1))] = t; ++qt_;
            const float m = need_[size_t(minQ_[size_t(qh_ % (kLook + 1))] % (kLook + 1))];
            // box average of the minima over kLook → a smooth dip that is complete when the peak leaves the delay
            const size_t bi = size_t(t % kLook);
            boxSum_ += double(m) - double(box_[bi]); box_[bi] = m;
            const float b = float(boxSum_ / double(kLook));
            g_ = b < g_ ? b : g_ + (b - g_) * rel_;   // falls with the box, rises no faster than the release
            // the delay: out = in from kLook frames ago, times this gain
            float& dL = dl_[size_t(2 * pos_)]; float& dR = dl_[size_t(2 * pos_ + 1)];
            const float oL = dL, oR = dR; dL = l; dR = r;
            pos_ = (pos_ + 1) % kLook;
            st[2 * i] = oL * g_; st[2 * i + 1] = oR * g_;
        }
    }
    /** Frames whose peak needed the limiter since the last call, and the deepest gain it needed (1 = none). */
    long long takeOvers() { const long long o = overs_; overs_ = 0; return o; }
    float takeWorst() { const float w = worst_; worst_ = 1.f; return w; }

private:
    float rel_;
    std::vector<float> dl_;           // kLook stereo frames
    std::vector<float> need_;         // the last kLook+1 needs (ring)
    std::vector<long long> minQ_;     // the queue of indices (ring of kLook+1)
    std::vector<float> box_;          // the last kLook minima (ring)
    long long qh_ = 0, qt_ = 0, t_ = 0;
    double boxSum_ = double(kLook);
    float g_ = 1.f;
    int pos_ = 0;
    long long overs_ = 0; float worst_ = 1.f;
};

}  // namespace vibedab
