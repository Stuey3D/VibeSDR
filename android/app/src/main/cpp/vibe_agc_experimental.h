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
    /* ★★ HOT AFTER THE LOCK (Stuart 12-03, 11D on the Pi 500: one rung down at −1.8 dBFS and then it STOPPED at −4.3 — 20 of 147
     *  super frames missing, RS 100 lost). Over kPreHotDbfs (or the rail) at any time once engaged — at the lock, or later as
     *  the signal strengthens: down a rung every kPreStepS until under kPeakRoomDbfs, the pre-lock trim's rule; then held. */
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
    /* ★★ THE BER MUST BE REAL (Stuart 12-03, 12D Coventry: "19.7 dB worse … BER 0.00 -> 8.80 %" — the 0.00 was the MSC not
     *  decoding yet). `berValid`: the service's audio has locked (the shim: good audio units since the block was entered), so
     *  the MSC BER means something. The climb does not start until it is, and a step is judged on BER only when BOTH windows
     *  had it throughout — otherwise the window is measured again (up to kRemeasure times, then MER alone). A service whose
     *  BER never becomes valid (data only) is judged on MER alone after kNoBerS of lock. */
    static constexpr double kNoBerS = 20.0;
    static constexpr int kRemeasure = 3;
    struct In { double t = 0; bool locked = false; double fib = 0, mer = 0, ber = 0, peakDbfs = -99, clipPct = 0; int idx = 0, ceil = 0;
                bool berValid = true; };
    struct Out { int idx = -1; std::string log; };   ///< idx ≥ 0 = write this rung

    void reset() { ph_ = Phase::Wait; lockSince_ = -1; n_ = 0; merSum_ = berSum_ = 0; from_ = -1; berN_ = 0; remeasure_ = 0; merOnly_ = false; pre_ = false; trimmed_ = false; cooling_ = false; preAt_ = preStep_ = coolStep_ = -1e9; }
    /* ★★ A BLOCK IS ENTERED AT ITS OWN GAIN (Stuart 12-03: "if the gain holds steady rather than climb and drop then that slight
     *  drop should only be once" — 7D was entered at 32.8 dB left over from 9A). The shim writes the block's remembered gain (or
     *  a safe low-middle one, dabSafeStartIdx) the moment it is tuned, then calls hold(): the gain is held (the shim owns it,
     *  VibeAGC's acquisition does not move it) until the lock settles, the pre-lock trim still guarding it — not judged for
     *  kSeedSettleS, while the converter's one-second peak still reads the last block. */
    static constexpr double kSeedSettleS = 1.2;
    void hold(double t) { reset(); pre_ = true; preAt_ = t; preStep_ = t + (kSeedSettleS - kPreStepS); }
    /** Before the lock, the pre-lock trim has the gain (stepped down for a hot converter, now held): the shim owns it. */
    bool preHeld() const { return ph_ == Phase::Wait && pre_; }
    /** The converter was hot before this lock (the trim ran): the block's remembered higher gain is not jumped back to. */
    bool trimmed() const { return trimmed_; }
    /** Stepping down a hot converter after the lock (it wants the 0.5 s cadence until under −8 dBFS). */
    bool cooling() const { return cooling_; }
    /** The shim moved the gain itself (a remembered rung for this block): measure afresh from there, after it settles. */
    void rebase(double t) { ph_ = Phase::Base; startWindow(t + kStepSettleS); }
    Phase phase() const { return ph_; }
    bool engaged() const { return ph_ != Phase::Wait; }

    Out tick(const In& in) {
        Out o;
        char b[200];
        // ★ hot at any phase once engaged: down a rung every 0.5 s until under −8 dBFS, then held (the climb stops)
        if (engaged()) {
            const bool hot = in.clipPct >= 0.01 || in.peakDbfs > (cooling_ ? kPeakRoomDbfs : kPreHotDbfs);
            if (hot && in.idx > 0) {
                if (in.t - coolStep_ < kPreStepS) return o;   // ★ between steps: hold
                std::snprintf(b, sizeof b, "converter hot (peak %.1f dBFS, %.3f %% on the rail) — one rung down%s, climb stopped",
                              in.peakDbfs, in.clipPct, cooling_ ? " again" : ", on until under -8 dBFS");
                cooling_ = true; coolStep_ = in.t; o.idx = in.idx - 1; ph_ = Phase::Done;
                o.log = b; return o;
            }
            if (cooling_ && !hot) {
                cooling_ = false;
                std::snprintf(b, sizeof b, "converter under -8 dBFS again (peak %.1f dBFS) — holding here", in.peakDbfs);
                o.log = b; return o;
            }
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
            if (in.t - lockSince_ >= kSettleLockS && (in.berValid || in.t - lockSince_ >= kNoBerS)) {
                startWindow(in.t); ph_ = Phase::Base; pre_ = false; merOnly_ = !in.berValid; remeasure_ = 0;
                if (merOnly_) o.log = "no valid BER after 20 s locked (a data-only service?) — judged on MER alone";
            }
            return o;
        }
        case Phase::Base:
            if (in.t < winFrom_) return o;
            add(in);
            if (in.t - winFrom_ < kJudgeS) return o;
            if (merOnly_ && berWhole()) merOnly_ = false;   // ★ the BER came good: judged on it from here
            if (!merOnly_ && !berWhole()) {                  // ★ a window with no / partial BER: measure again, do not decide
                if (++remeasure_ > kRemeasure) { merOnly_ = true; o.log = "BER not valid for 4 windows — judged on MER alone"; }
                else { startWindow(in.t); return o; }
            }
            remeasure_ = 0;
            merB_ = mer(); berB_ = berWhole() ? ber() : -1;
            if (in.idx >= in.ceil || in.peakDbfs >= kPeakRoomDbfs || in.clipPct > 0) {
                ph_ = Phase::Done;
                std::snprintf(b, sizeof b, "holding — MER %.1f dB, BER %.2f %%, peak %.1f dBFS%s", merB_, berB_ >= 0 ? berB_ * 100 : -1.0, in.peakDbfs,
                              in.idx >= in.ceil ? " (at the ceiling)" : " (no more headroom)");
                o.log = b; return o;
            }
            from_ = in.idx; o.idx = in.idx + 1; ph_ = Phase::Trial; stepAt_ = in.t; startWindow(in.t);
            std::snprintf(b, sizeof b, "step up — before: MER %.1f dB, BER %.2f %%, peak %.1f dBFS", merB_, berB_ >= 0 ? berB_ * 100 : -1.0, in.peakDbfs);
            o.log = b; return o;
        case Phase::Trial: {
            if (!in.locked || in.fib < 0.5) {   // ★ the step lost the lock: back, stop
                o.idx = from_; ph_ = Phase::Done; o.log = "lock lost after the step — back, climb stopped"; return o;
            }
            if (in.t - stepAt_ < kStepSettleS) return o;
            if (n_ == 0) winFrom_ = in.t;
            add(in);
            if (in.t - winFrom_ < kJudgeS) return o;
            const bool berBoth = !merOnly_ && berB_ >= 0 && berWhole();
            if (!merOnly_ && !berBoth && ++remeasure_ <= kRemeasure) { startWindow(in.t); return o; }   // ★ re-measure, do not decide
            remeasure_ = 0;
            const double ma = mer(), ba = berBoth ? ber() : -1;
            const bool keep = ma >= merB_ - kMerNoiseDb && (!berBoth || ba <= berB_ + kBerSlack);
            if (berBoth)
                std::snprintf(b, sizeof b, "%s — MER %.1f -> %.1f dB, BER %.2f -> %.2f %%", keep ? "kept" : "worse: back, climb stopped",
                              merB_, ma, berB_ * 100, ba * 100);
            else
                std::snprintf(b, sizeof b, "%s — MER %.1f -> %.1f dB (BER not valid: judged on MER alone)", keep ? "kept" : "worse: back, climb stopped",
                              merB_, ma);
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
    void startWindow(double t) { winFrom_ = t; n_ = 0; berN_ = 0; merSum_ = berSum_ = 0; }
    void add(const In& in) { if (in.locked) { merSum_ += in.mer; ++n_; if (in.berValid) { berSum_ += in.ber; ++berN_; } } }
    double mer() const { return n_ ? merSum_ / n_ : 0; }
    double ber() const { return berN_ ? berSum_ / berN_ : 1; }
    bool berWhole() const { return n_ > 0 && berN_ == n_; }   ///< every sample of the window had a valid BER
    Phase ph_ = Phase::Wait;
    double lockSince_ = -1, winFrom_ = 0, stepAt_ = 0, merSum_ = 0, berSum_ = 0, merB_ = 0, berB_ = 0;
    int n_ = 0, berN_ = 0, from_ = -1, best_ = -1, remeasure_ = 0;
    bool merOnly_ = false;
    bool pre_ = false, trimmed_ = false, cooling_ = false;
    double preAt_ = -1e9, preStep_ = -1e9, coolStep_ = -1e9;
};

/** A block with no remembered gain starts here: 35 % up the radio's list (an R820T's 16.6 dB) — low-middle, so a strong block
 *  is not hot at the start and a weak one is not deaf; the trim and the climb take it from there. Never the last block's. */
inline int dabSafeStartIdx(int n) { return n <= 0 ? -1 : std::min(n - 1, n * 35 / 100); }

/* ★★ ONLY A SETTLED GAIN IS REMEMBERED (Stuart 12-03): never a hot or an interim one (11D would have kept 1.4 dB at −4.3 dBFS).
 *  A block's gain is stored once it has held kSettleS with the climb not cooling or on trial, the converter's peak under
 *  −8 dBFS and nothing on the rail; and then only when it differs from what was stored. */
class SettledGain {
public:
    static constexpr double kSettleS = 10.0;
    static constexpr double kPeakDbfs = -8.0;
    void reset() { gain_ = -999; since_ = -1; stored_ = -999; }
    void setStored(int g) { stored_ = g; }
    /** Returns the gain (tenths) to store now, else -1. `steady`: the climb is holding or measuring (not cooling, not on trial). */
    int feed(double t, int gainTenth, double peakDbfs, double clipPct, bool steady) {
        const bool good = steady && peakDbfs < kPeakDbfs && clipPct <= 0;
        if (!good || gainTenth != gain_) { gain_ = gainTenth; since_ = good ? t : -1; return -1; }
        if (since_ < 0) { since_ = t; return -1; }
        if (t - since_ >= kSettleS && gainTenth != stored_) { stored_ = gainTenth; return gainTenth; }
        return -1;
    }
private:
    int gain_ = -999, stored_ = -999;
    double since_ = -1;
};

/** The per-minute A/B line's fixed prefix — scripts/ab-rtl-agc.sh greps for it. */
constexpr const char* kAbTag = "[AGC-AB]";

}  // namespace vibeexpagc
