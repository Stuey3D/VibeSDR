// ★★★ b101 THE SIGNAL BAR'S ADC-OVERLOAD WARNING, DEBOUNCED AND HELD (`sig.adcOvl` — Stuart 12-02).
//
// Before this the flag went out on ANY clip the server saw (RX888: the clip counter moved in the last 0.5 s) and every
// client painted the bar red for 1 s. On Stuart's RX888 at night that was a red flash every few minutes — each one a
// single clipped window that the headroom loop had ALREADY cut 3–6 dB for ("gain step −6.3 dB … gliding back",
// 20:43:18 and 20:45:05 UTC). Stuart: "if it's clipping within tolerance of the AGC ignore it, but if it's clipping for
// too long then show it; and in manual gain mode too, but only when it will stay on screen long enough for a user to be
// able to tell it's an overload warning."
//
// So the flag is a judgement, made here, once, on the server:
//   · AUTOMATIC GAIN (the RX888 headroom loop, VibeAGC on an RTL, the RSP's IF AGC / VibeAGC): a clip the loop is
//     handling is not shown. The flag rises only when clipping PERSISTS past the time that loop needs to cure it
//     (autoHot of the last autoOf buckets), OR the loop is at its own floor (least gain / most attenuation) and the
//     converter still clips — then nothing else will fix it, and the manual rule applies.
//   · MANUAL GAIN: real clipping shows, but not a single burst — manualHot of the last manualOf buckets.
//   · ONCE UP it is HELD: on for at least kHoldS, and down only after kClearS with no clipping at all. A flag that goes
//     out is on screen long enough to be read, and intermittent clipping never flickers it.
// Time is bucketed (kBucketS) so the answer does not depend on how often the caller asks (the meter frame rate varies
// with the FFT rate); a bucket is "hot" if any clip evidence landed in it.
// Pure, no globals: vibeserver/test-adc-ovl-gate.cpp drives it with synthetic sequences and tonight's RX888 log.
#pragma once
#include <cmath>
#include <cstdint>

namespace vibe::adcovl {

constexpr double kBucketS = 0.25;   ///< one bucket of clip evidence
constexpr int    kRing    = 32;     ///< 8 s of history — longer than any profile's window
constexpr double kHoldS   = 3.0;    ///< once raised, on for at least this long (readable — Stuart: "long enough to tell")
constexpr double kClearS  = 3.0;    ///< and down only after this long with no clipping at all

/** Thresholds per radio, in buckets of kBucketS. "Hot ≥ N of the last M". */
struct Profile {
    int manualHot, manualOf;   ///< manual gain, or an automatic loop already at its floor
    int autoHot, autoOf;       ///< an automatic loop with gain left to give
};

/* ★ RX888 (vibe_rx888_caps.h Agc, b101): the loop runs on an over-range BUDGET — isolated clipping windows are normal
 *   and not acted on. So under VibeAGC the shim passes clip evidence only when the budget was BROKEN (the loop cut within
 *   0.5 s: ≥ 3 clipping windows in 10 s, > 1e-5 of the samples, or a protect window), or the loop is at its floor —
 *   "the AGC is handling it" = within budget. Breaking it for 2 s out of 3 means a cut every ~0.3 s that cures nothing:
 *   a loop that cannot cope. Manual (raw clip counter): 0.75 s of clipping within 1.5 s — a 100 ms burst is one bucket
 *   (two if it straddles), a second of clipping is four or five. */
constexpr Profile kRx888 { 3, 6,  8, 12 };
/* ★ SDRplay RSP (vibe_rsp_vibeagc.h; the API IF AGC at SDRconnect's 500 ms attack): VibeAGC writes the IF at most every
 *   250 ms and the LNA at most every 1.5 s, so a big overload that needs an RF rung can legitimately stay corroborated
 *   (overloadReal) for ~1.5 s plus a measurement window. Auto: 2.5 s of 3.5 s — past one LNA move and its settle.
 *   Manual: as the RX888. */
constexpr Profile kRsp   { 3, 6, 10, 14 };
/* ★ RTL-SDR (VibeAGC, local_sdr_shim.cpp): the evidence is g_adcClipRun ≥ 1 — a whole 1 s window with more than
 *   kAdcRailNoise samples on the rail, so it arrives in one-second lumps (4 buckets). One such second is a spark plug
 *   (the file's own rule: "two consecutive seconds, because one is a spark plug"), so manual = 7 of 8 buckets: two
 *   consecutive clipping seconds. VibeAGC cuts one rung at clipRun ≥ 2 and one more for each further clipping second;
 *   auto = 15 of 16: four seconds of unbroken clipping, i.e. two cuts that did not cure it. */
constexpr Profile kRtl   { 7, 8, 15, 16 };

class Gate {
public:
    /** One meter frame. `clip` = clip evidence now; `autoGain` = a gain loop owns the gain; `atFloor` = that loop (or
     *  the manual setting) is already at least gain — only read when it matters, so the caller may pass a cheap guess
     *  when clip is false. Returns whether to send `sig.adcOvl`. */
    bool update(double now, bool clip, bool autoGain, bool atFloor, const Profile& p) {
        const int64_t b = (int64_t)std::floor(now / kBucketS);
        if (cur_ == INT64_MIN || b - cur_ >= kRing || b < cur_) { for (auto& h : hot_) h = false; cur_ = b; }
        while (cur_ < b) { ++cur_; hot_[idx(cur_)] = false; }
        if (clip) { hot_[idx(cur_)] = true; lastClip_ = now; if (autoGain && atFloor) floorClipAt_ = now; }
        if (!on_) {
            // ★ a loop at its floor that still clips gets the manual rule (nothing left to cure it); otherwise its own
            const bool floorNow = autoGain && now - floorClipAt_ < kBucketS * p.manualOf;
            const bool raise = (!autoGain || floorNow) ? hotIn(p.manualOf) >= p.manualHot
                                                       : hotIn(p.autoOf) >= p.autoHot;
            if (raise) { on_ = true; onAt_ = now; ++raises_; }
        } else if (now - onAt_ >= kHoldS && now - lastClip_ >= kClearS) {
            on_ = false;
        }
        return on_;
    }
    bool on() const { return on_; }
    unsigned raises() const { return raises_; }   ///< how many times it has gone up (tests, diagnostics)
    void reset() { *this = Gate{}; }
private:
    static int idx(int64_t b) { return (int)(((b % kRing) + kRing) % kRing); }
    int hotIn(int n) const { int c = 0; for (int i = 0; i < n && i < kRing; ++i) c += hot_[idx(cur_ - i)] ? 1 : 0; return c; }
    bool hot_[kRing] = {};
    int64_t cur_ = INT64_MIN;
    bool on_ = false;
    double onAt_ = -1e9, lastClip_ = -1e9, floorClipAt_ = -1e9;
    unsigned raises_ = 0;
};

}  // namespace vibe::adcovl
