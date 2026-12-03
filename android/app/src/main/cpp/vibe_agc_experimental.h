// vibe_agc_experimental.h — ★★ b101 EXPERIMENTAL, OFF BY DEFAULT: DAB on an RTL-SDR with a TIGHT IF FILTER and the gain climbed
// into the headroom it frees (config dabTightIf; the DAB panel's EXP AGC, owner only). Stuart 12-03.
//
// ★★★ SEPARATE ON PURPOSE (Stuart's hard rule, 12-03). Nothing here is called by VibeAGC (vibe_agc_rules.h, the shim's
//     overloadTick) or by DAB's own path. The shim reaches it through ONE guarded call per place (vibe_agc_experimental_impl.inc):
//     with the switch off it is not taken and the existing code runs exactly as before (scripts/test-agc-experimental-guard.mjs).
//
// ★★ RETIRED 12-03: the BURST-TOLERANT AGC for ADS-B / AIS / VDL2 / airband / FM (agcStyle, agcBurstListen). Live on the Pi 500
//    V4L the modes' own rules won everywhere: ADS-B's message-count search 7633 msg/min, 21 aircraft, 149 km at 37.2 dB vs the
//    burst rule's 4844, 18, 93 km at 49.6 (and later 0 messages) — the overload is the tuner's / LNA's intermodulation, which no
//    ADC clip share sees; VDL2 64 msg/min at 37.2 dB vs 55–57 at 43–49 dB with 11–21 % near full scale. Those config keys are
//    ignored if a config.json still has them. The code is in git (b101-dab-exp-gain, 1ee76af6e) should the idea come back.
//
// ★ Pure, header-only, no shim state: the shim owns the gain and filter writes.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace vibeexpagc {

/* ══ ★★ b101 DAB: TIGHT IF FILTER (experimental, RTL only, config `dabTightIf`) ══
 *  10D (Heart Four Counties, MER ~9 on the Pi 500's V4L) sits between strong 10C and 11A, 1.712 MHz each side. At a
 *  2.048 MS/s capture the R820T/R828D's 2.048 MHz IF filter (applyAutoIf's standard DAB figure, its −3 dB corner at
 *  ±1.024 MHz) lets part of both neighbours reach the 8-bit converter, and the peak VibeAGC holds the gain down for them.
 *  The experiment asks the tuner for 1.6 MHz instead: the ensemble is 1.536 MHz, so the corner lands just past its edge
 *  (±800 kHz vs ±768) and a neighbour's near edge, 944 kHz out, sits further down the skirt. The R820T quantises the
 *  request to its own steps — the log says what was ASKED; what the chip did is not readable back. The trade-off,
 *  stated: the outermost carriers sit nearer the shoulder (applyAutoIf's note on 1.537 MHz: −3 dB AT the edge was worse
 *  on a clean multiplex), so it may cost MER on a multiplex with no strong neighbour — which is why it is the owner's
 *  switch, off by default, and logged per minute. NO OFFSET TUNING: the DAB chain's frequency correction is not touched.
 *  VibeAGC itself is unchanged. */
constexpr int kDabTightIfHz = 1600000;

/* ══ ★★ b101 DAB: USE THE HEADROOM THE TIGHT FILTER FREES (experimental, only while dabTightIf is on) ══
 *  The Pi 500's V4L on 10D (Stuart 12-03): with the 1.6 MHz filter 10C / 11A dropped away and the ADC peak fell from −14.2 to
 *  −16.6 dBFS — but the gain stayed at 8.7 dB, because DAB's own loop holds the gain it last decoded the block at. So once the
 *  block is locked, this climbs the RTL's gain ONE RUNG at a time while the converter has room (peak under −8 dBFS, nothing
 *  on the rail) and JUDGES each rung on the receiver's own figures over a few seconds: kept if MER held or improved (within
 *  its noise) and the BER did not worsen; otherwise stepped back, and the climb stops for that block. The rung it ends on is
 *  remembered per block — apart from DAB's own per-block memory, which is not touched. Any rail at any time: one rung down
 *  and stop. Pure: the shim feeds it once per AGC tick and writes the rung it returns. */
class DabClimb {
public:
    static constexpr double kSettleLockS = 3.0;    ///< FIB rate ≥ 0.9 this long before anything moves
    static constexpr double kStepSettleS = 1.5;    ///< after a gain write, before the figures count
    static constexpr double kJudgeS = 4.0;         ///< MER / BER averaged over this, before and after a step
    static constexpr double kPeakRoomDbfs = -8.0;  ///< climb only while the ADC peak is under this
    static constexpr double kPeakHotDbfs = -3.0;   ///< over this (or any rail): one rung down, stop
    static constexpr double kMerNoiseDb = 0.3;     ///< MER "held" = within this
    static constexpr double kBerSlack = 0.002;     ///< BER "not worse" = no more than this above (absolute, 0.2 %)
    /* ★★ PRE-LOCK HOT (Stuart 12-03, 11A on the Pi 500: locked at a −2.9 dBFS peak, and the climb only stepped it down 3 s
     *  after the lock — four frames erased / RS losses at the start). From the moment the tight filter is on, before any lock:
     *  a peak over kPreHotDbfs steps down a rung every kPreStepS until it is under kPeakRoomDbfs, and the gain is then HELD
     *  (VibeAGC's acquisition would climb straight back into it) until the lock settles and the climb takes over as before.
     *  A block that does not lock within kPreHoldS goes back to VibeAGC (it may need gain to be found at all). */
    static constexpr double kPreHotDbfs = -6.0;
    static constexpr double kPreStepS = 0.5;
    static constexpr double kPreHoldS = 15.0;

    enum class Phase { Wait, Base, Trial, Done };
    struct In { double t = 0; bool locked = false; double fib = 0, mer = 0, ber = 0, peakDbfs = -99, clipPct = 0; int idx = 0, ceil = 0; };
    struct Out { int idx = -1; std::string log; };   ///< idx ≥ 0 = write this rung

    void reset() { ph_ = Phase::Wait; lockSince_ = -1; n_ = 0; merSum_ = berSum_ = 0; from_ = -1; pre_ = false; trimmed_ = false; preAt_ = preStep_ = -1e9; }
    /** Before the lock, the pre-lock trim has the gain (stepped down for a hot converter, now held): the shim owns it. */
    bool preHeld() const { return ph_ == Phase::Wait && pre_; }
    /** The converter was hot before this lock (the trim ran): the block's remembered higher gain is not jumped back to. */
    bool trimmed() const { return trimmed_; }
    /** The shim moved the gain itself (a remembered rung for this block): measure afresh from there, after it settles. */
    void rebase(double t) { ph_ = Phase::Base; startWindow(t + kStepSettleS); }
    Phase phase() const { return ph_; }
    bool engaged() const { return ph_ != Phase::Wait; }

    Out tick(const In& in) {
        Out o;
        char b[200];
        // ★ the rail, at any phase once engaged: one rung down and stop
        if (engaged() && in.idx > 0 && (in.clipPct >= 0.01 || in.peakDbfs > kPeakHotDbfs)) {
            o.idx = in.idx - 1; ph_ = Phase::Done;
            std::snprintf(b, sizeof b, "converter hot (peak %.1f dBFS, %.3f %% on the rail) — one rung down, climb stopped", in.peakDbfs, in.clipPct);
            o.log = b; return o;
        }
        switch (ph_) {
        case Phase::Wait: {
            // ★★ pre-lock hot: down a rung every kPreStepS while over −6 dBFS (then on to under −8), then held until the lock
            const bool hot = in.peakDbfs > (pre_ ? kPeakRoomDbfs : kPreHotDbfs) || in.clipPct >= 0.01;
            if (hot && in.idx > 0 && in.t - preStep_ >= kPreStepS) {
                if (!pre_) preAt_ = in.t;
                pre_ = true; trimmed_ = true; preStep_ = in.t; o.idx = in.idx - 1; lockSince_ = -1;   // ★ the lock's settle counts from the new gain
                std::snprintf(b, sizeof b, "pre-lock hot: peak %.1f dBFS%s — one rung down (holding under %.0f dBFS until the lock)",
                              in.peakDbfs, in.clipPct >= 0.01 ? ", on the rail" : "", kPeakRoomDbfs);
                o.log = b; return o;
            }
            if (pre_ && !in.locked && in.t - preAt_ > kPreHoldS && in.t - preStep_ > kPreHoldS) {
                pre_ = false; o.log = "pre-lock hold: no lock in 15 s — the gain goes back to VibeAGC"; return o;
            }
            if (!(in.locked && in.fib >= 0.9)) { lockSince_ = -1; return o; }
            if (lockSince_ < 0) lockSince_ = in.t;
            if (in.t - lockSince_ >= kSettleLockS) { startWindow(in.t); ph_ = Phase::Base; pre_ = false; }
            return o;
        }
        case Phase::Base:
            if (in.t < winFrom_) return o;
            add(in);
            if (in.t - winFrom_ < kJudgeS) return o;
            merB_ = mer(); berB_ = ber();
            if (in.idx >= in.ceil || in.peakDbfs >= kPeakRoomDbfs || in.clipPct > 0) {
                ph_ = Phase::Done;
                std::snprintf(b, sizeof b, "holding — MER %.1f dB, BER %.2f %%, peak %.1f dBFS%s", merB_, berB_ * 100, in.peakDbfs,
                              in.idx >= in.ceil ? " (at the ceiling)" : " (no more headroom)");
                o.log = b; return o;
            }
            from_ = in.idx; o.idx = in.idx + 1; ph_ = Phase::Trial; stepAt_ = in.t; n_ = 0; merSum_ = berSum_ = 0;
            std::snprintf(b, sizeof b, "step up — before: MER %.1f dB, BER %.2f %%, peak %.1f dBFS", merB_, berB_ * 100, in.peakDbfs);
            o.log = b; return o;
        case Phase::Trial: {
            if (!in.locked || in.fib < 0.5) {   // ★ the step lost the lock: back, stop
                o.idx = from_; ph_ = Phase::Done; o.log = "lock lost after the step — back, climb stopped"; return o;
            }
            if (in.t - stepAt_ < kStepSettleS) return o;
            if (n_ == 0) winFrom_ = in.t;
            add(in);
            if (in.t - winFrom_ < kJudgeS) return o;
            const double ma = mer(), ba = ber();
            const bool keep = ma >= merB_ - kMerNoiseDb && ba <= berB_ + kBerSlack;
            std::snprintf(b, sizeof b, "%s — MER %.1f -> %.1f dB, BER %.2f -> %.2f %%", keep ? "kept" : "worse: back, climb stopped",
                          merB_, ma, berB_ * 100, ba * 100);
            o.log = b;
            if (keep) { merB_ = ma; berB_ = ba; startWindow(in.t); ph_ = Phase::Base; best_ = in.idx; }
            else { o.idx = from_; ph_ = Phase::Done; }
            return o;
        }
        case Phase::Done: return o;
        }
        return o;
    }

private:
    void startWindow(double t) { winFrom_ = t; n_ = 0; merSum_ = berSum_ = 0; }
    void add(const In& in) { if (in.locked) { merSum_ += in.mer; berSum_ += in.ber; ++n_; } }
    double mer() const { return n_ ? merSum_ / n_ : 0; }
    double ber() const { return n_ ? berSum_ / n_ : 1; }
    Phase ph_ = Phase::Wait;
    double lockSince_ = -1, winFrom_ = 0, stepAt_ = 0, merSum_ = 0, berSum_ = 0, merB_ = 0, berB_ = 0;
    int n_ = 0, from_ = -1, best_ = -1;
    bool pre_ = false, trimmed_ = false;
    double preAt_ = -1e9, preStep_ = -1e9;
};

/** The per-minute A/B line's fixed prefix — scripts/ab-rtl-agc.sh greps for it. */
constexpr const char* kAbTag = "[AGC-AB]";

}  // namespace vibeexpagc
