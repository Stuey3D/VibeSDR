// vibe_usrp_vibeagc.h — ★★★ VibeAGC FOR THE USRP (B2xx / AD9361), 12-19.
//
// Stuart, 12-19, Almere's B210 (56 MS/s, every Dutch multiplex 5A…12D in one capture): "I remember almere's AGC going up
// and down I think being driven by an out of band signal, so we may have to make VibeAGC for the B210 because each time
// AGC drops the DAB looses signal" — the waterfall banded dark across EVERY block at once, and 9C at MER 16 showed
// "errors corrected". AUTO used to mean the AD9361's own AGC: a fast loop built for one signal on a radio link. It chases
// the PEAK of everything in the 56 MHz (a fade or burst on the local 10C transmitter, anything out of band inside the
// analogue filter) and pulls the gain down at once — every multiplex in the capture loses its lock together.
//
// ★★ WHAT THIS DOES INSTEAD. AUTO now means OUR loop: the chip's AGC off, a fixed gain WE write, moved rarely and slowly.
//    · THE MEASURE IS OUR OWN: the peak of the samples we receive (|I|, |Q| against full scale) and how many sat on the
//      rail, per half-second window. Nothing is read back from the chip.
//    · CLIPPING IS THE ONLY FAST RULE: the rail touched in two windows running (1 s) → down kHotStepDb at once.
//    · TOO HOT, NOT CLIPPING: the peak over kHiDbfs for kHiWins windows (3 s) → down 1 dB.
//    · ROOM TO CLIMB: the LOUDEST window of the last kLoWins (10 s) still under kLoDbfs, and kLoWins since the last
//      change → up 1 dB. The loudest, so a fade never climbs; the 10 s, so a burst never sets the pace.
//    · Inside the dead band (kLoDbfs … kHiDbfs) nothing moves, ever. A steady band = a gain that never changes.
//    · At most one write a second (the hot rule), one a few seconds otherwise.
//  ★ The figures are for a wideband capture full of OFDM: thousands of carriers sum to Gaussian-like noise whose highest
//    sample in half a second (tens of millions of samples) sits ~14–15 dB over its RMS. A −4 dBFS peak is an RMS near
//    −19 dBFS — 12-bit ADC headroom kept, the noise floor well clear of quantisation. Rare single-sample clips in OFDM
//    are harmless; a run of them (kRailFrac) is the overload.
// ★ Pure: usrp_source.cpp measures and writes; tick() decides. VIBE_USRP_HWAGC=1 hands AUTO back to the chip's AGC.
#pragma once
#include <algorithm>
#include <cstdio>
#include <deque>

namespace vibeusrpagc {

constexpr double kWinS      = 0.5;    ///< one measurement window
constexpr double kRailFrac  = 1e-6;   ///< of the samples on the rail in a window = clipping
constexpr int    kHotWins   = 2;      ///< windows running with clipping before the fast step
constexpr int    kHotStepDb = 3;
constexpr double kHiDbfs    = -4.0;   ///< peak over this for kHiWins = too hot
constexpr int    kHiWins    = 6;      ///< 3 s
constexpr double kLoDbfs    = -16.0;  ///< the loudest of kLoWins under this = room to climb
constexpr int    kLoWins    = 20;     ///< 10 s
constexpr double kHoldAfterDownS = 2.0;
constexpr double kStartDb   = 40.0;   ///< AUTO with no gain of its own yet: mid-range, the hot rule finds the rest

struct Step { int tenth = -1; const char* why = ""; };

class Loop {
public:
    void reset(double now) { hot_ = hi_ = 0; since_ = 0; lastChange_ = now; peaks_.clear(); }
    /** One window's figures. `cur` the gain in force (tenths), `lo`/`hi` the radio's range. A step to write, or tenth −1. */
    Step tick(double now, double peakDbfs, double railFrac, int cur, int lo, int hi) {
        Step s;
        peaks_.push_back(peakDbfs);
        while ((int)peaks_.size() > kLoWins) peaks_.pop_front();
        ++since_;
        hot_ = railFrac >= kRailFrac ? hot_ + 1 : 0;
        hi_  = peakDbfs > kHiDbfs ? hi_ + 1 : 0;
        if (hot_ >= kHotWins && cur > lo && now - lastChange_ >= 1.0) {
            s.tenth = std::max(lo, cur - kHotStepDb * 10); s.why = "clipping";
        } else if (hi_ >= kHiWins && cur > lo && now - lastChange_ >= kHoldAfterDownS) {
            s.tenth = std::max(lo, cur - 10); s.why = "too hot";
        } else if ((int)peaks_.size() >= kLoWins && since_ >= kLoWins && cur < hi
                   && *std::max_element(peaks_.begin(), peaks_.end()) < kLoDbfs) {
            s.tenth = std::min(hi, cur + 10); s.why = "room to climb";
        }
        if (s.tenth >= 0) { lastChange_ = now; since_ = 0; hot_ = hi_ = 0; if (s.tenth > cur) peaks_.clear(); }
        return s;
    }
private:
    int hot_ = 0, hi_ = 0, since_ = 0;
    double lastChange_ = 0;
    std::deque<double> peaks_;
};

}  // namespace vibeusrpagc
