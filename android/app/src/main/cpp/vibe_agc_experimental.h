// vibe_agc_experimental.h — ★★ b101 EXPERIMENTAL, OFF BY DEFAULT: a BURST-TOLERANT gain rule for an RTL-SDR, and the DAB
// tight IF filter, kept APART from the known-good code so an owner can A/B them (Stuart 12-03).
//
// ★★★ SEPARATE ON PURPOSE (Stuart's hard rule, 12-03). Nothing here is called by VibeAGC (vibe_agc_rules.h, the shim's
//     overloadTick), by ISM's vibeism::GainRule, or by DAB's own path. The shim reaches this file through ONE guarded branch
//     per place (vibe_agc_experimental_impl.inc): when the owner's setting is off, the branch is not taken and the existing
//     code runs exactly as before. test-agc-experimental.cpp holds that.
//
// ★★ THE HYPOTHESIS. A loop that steers the PEAK (VibeAGC keeps the loudest samples near −5 dBFS) backs off for the single
//    loudest nearby aircraft or ship — and that is range lost on every distant one. Dedicated ADS-B receivers instead pick
//    a gain and come down only when a real SHARE of what they hear is clipping. ISM already works that way
//    (vibeism::GainRule: 60 % up the list, one rung down past 2 % of frames near full scale, one back after 2 quiet
//    minutes). BurstLoop is that rule with its numbers as PARAMETERS, plus two things a pulsed mode needs:
//      · a WINDOW — the clip share is averaged over N seconds, so one close ship's 27 ms burst in one second is not "the
//        receiver is overloaded"; and
//      · a GROSS test on the latest second, so a real overload (a carrier, a transmitter next door) is still shed at once.
//    With ISM's numbers (window 0, gross = the share limit, one rung, quiet = no clipping at all, ceiling = start) it
//    takes exactly ISM's decisions — test-agc-experimental.cpp checks that against vibeism::GainRule step for step.
//
// ★ Pure, header-only, no shim state: the shim owns the gain writes.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <string>
#include <utility>

namespace vibeexpagc {

/** The owner's choice (config `agcStyle`). Peak = today's rules everywhere (the default). */
enum class Style { Peak = 0, Burst = 1 };
inline Style parseStyle(const std::string& s) { return s == "burst" ? Style::Burst : Style::Peak; }
inline const char* styleName(Style s) { return s == Style::Burst ? "burst" : "peak"; }

/** One mode's numbers. Shares are fractions (0.02 = 2 %). */
struct Params {
    const char* mode;      ///< "adsb" | "ais" | "vdl2" | "airband" | "fm" — the log's and the readout's name
    int    startPct;       ///< where it starts, % up the radio's gain list (integer maths, as ISM's n*6/10); -1 = the caller's
    int    ceilPct;        ///< the highest it climbs back to, % up the list; -1 = the caller's (the owner's ceiling)
    double windowSec;      ///< the clip share is averaged over this; 0 = the latest reading alone (ISM)
    double clipMax;        ///< averaged share over this → one rung down
    double grossMax;       ///< the LATEST reading over this → `grossRungs` down at once
    int    grossRungs;
    double quietMax;       ///< averaged share at or under this counts as quiet (0 = no clipping at all, ISM)
    double quietSec;       ///< quiet this long → one rung back up, never past the ceiling
};

/* ★★ THE NUMBERS, PER MODE — starting points for the A/B, not measured truths (say so in the log and the report).
 *  ADS-B  NOT HERE (Stuart 12-03, live on the Pi 500 V4L): the burst rule sat at 49.6 dB with no clipping — the front end's
 *         overload is the tuner's / LNA's intermodulation, which no clip share sees — and decoded a third fewer messages
 *         (4844 vs 7633 a minute), 18 vs 21 aircraft, 93 vs 149 km, against the mode's own message-count search (37.2 dB).
 *  AIS    input: AIS's own share of samples ≥ 0.93 of full scale (every 4th). Start at the TOP. One close ship's 26.7 ms
 *         burst clipped in a second is ~2.7 % — today's 2 %-in-one-second rule steps down for it; averaged over 30 s a
 *         ship calling every 2–10 s is 0.3–1.3 %. So 3 % over 30 s (several close ships, or a carrier), 25 % in one
 *         second at once, quiet = under 0.3 % for two minutes. AIS is GMSK (constant envelope) in TDMA slots: a clipped
 *         strong burst still decodes, and overlaps are rare.
 *  VDL2   input: the datalink's share of samples near full scale. D8PSK has an envelope (raised-cosine filtered), so it
 *         tolerates clipping LESS than AIS's GMSK, and the ground station — usually the loudest thing on the band — talks
 *         often: 2 % over 20 s, 15 % in one second at once, quiet = under 0.2 % for 90 s. Start at the TOP.
 *  AIRBAND / FM (listening; the owner's extra tick): input the ADC's share of samples ON THE RAIL (the shim's own
 *         measurement, g_adcClipPct). Starts where the gain IS (where VibeAGC left it) and never climbs past the owner's
 *         gain ceiling. A rail is audible on AM as splatter, so the shares are small: airband 0.05 % over 20 s, 1 % in one
 *         second sheds 3 rungs at once; FM (continuous, a dense band) 0.02 % over 10 s, 0.5 % sheds 3. Quiet = 0.001 %
 *         (the impulse level) for a minute. */
inline Params aisParams()     { return { "ais",     100, 100, 30.0, 0.03,  0.25,  1, 0.003,   120.0 }; }
inline Params vdl2Params()    { return { "vdl2",    100, 100, 20.0, 0.02,  0.15,  1, 0.002,    90.0 }; }
inline Params airbandParams() { return { "airband",  -1,  -1, 20.0, 0.0005, 0.01, 3, 0.00001,  60.0 }; }
inline Params fmParams()      { return { "fm",       -1,  -1, 10.0, 0.0002, 0.005, 3, 0.00001, 60.0 }; }
/** ISM's own numbers (vibeism::GainRule + ismTick), for the equivalence test only — ISM itself never calls this file. */
inline Params ismEquivalentParams() { return { "ism", 60, 60, 0.0, 0.02, 0.02, 1, 0.0, 120.0 }; }

/** The listening bands the owner's tick covers: airband (AM voice, 118–137 MHz) and broadcast FM (87.5–108 MHz). */
inline const Params* listenParamsFor(double hz) {
    static const Params air = airbandParams(), fm = fmParams();
    if (hz >= 118.0e6 && hz < 137.0e6) return &air;
    if (hz >= 87.5e6 && hz < 108.0e6) return &fm;
    return nullptr;
}

/** % up a list of n rungs, as ISM does it (n * pct / 100, integer), clamped to the list. */
inline int idxAtPct(int n, int pct) { return n <= 0 ? -1 : std::max(0, std::min(n - 1, n * pct / 100)); }

class BurstLoop {
public:
    struct Step { int d = 0; std::string why; };

    /** Begin on a list of `n` rungs. `startIdx` / `ceilIdx` ≥ 0 override the params' percentages. Returns the start. */
    int begin(const Params& p, int n, double t, int startIdx = -1, int ceilIdx = -1) {
        p_ = p; n_ = n;
        ceil_ = ceilIdx >= 0 ? std::min(ceilIdx, n - 1) : idxAtPct(n, p.ceilPct < 0 ? 100 : p.ceilPct);
        start_ = startIdx >= 0 ? std::min(startIdx, n - 1) : idxAtPct(n, p.startPct < 0 ? 100 : p.startPct);
        start_ = std::min(start_, ceil_);
        quietSince_ = t; windowFrom_ = t; win_.clear(); last_ = 0;
        return start_;
    }
    void setCeil(int c) { ceil_ = std::max(0, std::min(c, n_ - 1)); }
    int start() const { return start_; }
    int ceil() const { return ceil_; }
    const Params& params() const { return p_; }
    /** The averaged share the rule is judging now (the latest reading when the window is 0). */
    double level() const {
        if (p_.windowSec <= 0 || win_.empty()) return last_;
        double s = 0; for (const auto& e : win_) s += e.second;
        return s / double(win_.size());
    }

    /** One reading (the shims's 2 s cadence). `clip` = the mode's share of near-full-scale, `idx` = where the radio is.
     *  Returns −k / 0 / +1 rungs and why. The caller applies it (clamped) — and must call stepped() when it does. */
    Step tick(double t, bool valid, double clip, int idx) {
        Step s;
        last_ = clip;
        if (p_.windowSec > 0) {
            if (valid) win_.emplace_back(t, clip);
            while (!win_.empty() && t - win_.front().first > p_.windowSec) win_.pop_front();
        }
        const double q = level();
        if (q > p_.quietMax) quietSince_ = t;   // ★ ISM: `if (h.clipFrac > 0) quietSince = t`, before validity
        if (!valid || n_ <= 0) return s;
        const bool full = p_.windowSec <= 0 || t - windowFrom_ >= p_.windowSec;
        char b[160];
        if (idx > 0 && clip > p_.grossMax) {
            s.d = -std::min(p_.grossRungs, idx);
            std::snprintf(b, sizeof b, "%.2f %% near full scale in the last second (over %.2f %%)", clip * 100, p_.grossMax * 100);
            s.why = b;
        } else if (idx > 0 && full && q > p_.clipMax) {
            s.d = -1;
            std::snprintf(b, sizeof b, "%.2f %% near full scale over %.0f s (over %.2f %%)", q * 100, p_.windowSec, p_.clipMax * 100);
            s.why = b;
        } else if (q <= p_.quietMax && idx < ceil_ && t - quietSince_ > p_.quietSec) {
            s.d = +1;
            std::snprintf(b, sizeof b, "quiet for %.0f s (at most %.3f %% near full scale)", t - quietSince_, p_.quietMax * 100);
            s.why = b;
        }
        return s;
    }
    /** The caller moved the gain: measurements from the old gain say nothing about the new one. */
    void stepped(double t) { quietSince_ = t; windowFrom_ = t; win_.clear(); }

private:
    Params p_ = ismEquivalentParams();
    int n_ = 0, start_ = 0, ceil_ = 0;
    double quietSince_ = 0, windowFrom_ = 0, last_ = 0;
    std::deque<std::pair<double, double>> win_;
};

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

    enum class Phase { Wait, Base, Trial, Done };
    struct In { double t = 0; bool locked = false; double fib = 0, mer = 0, ber = 0, peakDbfs = -99, clipPct = 0; int idx = 0, ceil = 0; };
    struct Out { int idx = -1; std::string log; };   ///< idx ≥ 0 = write this rung

    void reset() { ph_ = Phase::Wait; lockSince_ = -1; n_ = 0; merSum_ = berSum_ = 0; from_ = -1; }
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
        case Phase::Wait:
            if (!(in.locked && in.fib >= 0.9)) { lockSince_ = -1; return o; }
            if (lockSince_ < 0) lockSince_ = in.t;
            if (in.t - lockSince_ >= kSettleLockS) { startWindow(in.t); ph_ = Phase::Base; }
            return o;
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
};

/** The per-minute A/B line's fixed prefix — scripts/ab-rtl-agc.sh greps for it. */
constexpr const char* kAbTag = "[AGC-AB]";

}  // namespace vibeexpagc
