// vibe_dab_agc.h — ★★★ b101 THE RTL DAB AGC (Stuart 12-03 22:12: "make it the new DAB standard and make it apply to Multiplex
// scan and DX Log too"). Pure, header-only: the shim (vibe_dab_agc_impl.inc) feeds it and writes the gain and the filter.
//
//   · a TIGHT IF FILTER (kDabTightIfHz) around the 1.536 MHz ensemble, keeping strong neighbouring blocks out of the 8-bit ADC;
//   · each block ENTERED AT ITS OWN GAIN — the one it settled at here, else a safe low-middle start — and HELD until the lock;
//   · a HOT CONVERTER (over −6 dBFS or on the rail) trimmed at once, before or after the lock, a rung every 0.5 s to under −8;
//   · once the service decodes (a real BER), the gain CLIMBED a rung at a time into the freed headroom, each step judged on
//     MER / BER and stepped back if worse (DabClimb);
//   · only a SETTLED gain remembered (SettledGain).
// ★ On an RTL whose tuner can narrow its IF filter (R820T / R828D). Every other radio and tuner runs the previous DAB path.
// ★ RETIRED 12-03: the burst-tolerant AGC for AIS / VDL2 / ADS-B / airband / FM — the modes' own rules won live on the Pi 500
//   (ADS-B 7633 vs 4844 msg/min; VDL2 64 vs 55–57). Kept in git (b101-dab-exp-gain, 1ee76af6e).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace vibedabagc {

/* ══ ★★ b101 DAB: TIGHT IF FILTER (RTL with an R820T / R828D) ══
 *  10D (Heart Four Counties, MER ~9 on the Pi 500's V4L) sits between strong 10C and 11A, 1.712 MHz each side. At a
 *  2.048 MS/s capture the R820T/R828D's 2.048 MHz IF filter (applyAutoIf's standard DAB figure, its −3 dB corner at
 *  ±1.024 MHz) lets part of both neighbours reach the 8-bit converter, and the peak VibeAGC holds the gain down for them.
 *  The DAB AGC asks the tuner for 1.6 MHz instead: the ensemble is 1.536 MHz, so the corner lands just past its edge
 *  (±800 kHz vs ±768) and a neighbour's near edge, 944 kHz out, sits further down the skirt. The R820T quantises the
 *  request to its own steps — the log says what was ASKED; what the chip did is not readable back. The trade-off,
 *  stated: the outermost carriers sit nearer the shoulder (applyAutoIf's note on 1.537 MHz: −3 dB AT the edge was worse
 *  on a clean multiplex), so it could cost MER on a multiplex with no strong neighbour; measured live (12-03) it did not —
 *  11A 23.5 vs 23.6 dB, 10C 22 dB, with fewer audio errors — and the climb then uses the headroom. NO OFFSET TUNING: the DAB chain's frequency correction is not touched.
 *  VibeAGC itself is unchanged. */
constexpr int kDabTightIfHz = 1600000;

/* ══ ★★ b101 DAB: USE THE HEADROOM THE TIGHT FILTER FREES ══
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
    /* ★★★ 12-12 evening (Stuart, Pi 500 10D at 16.6 dB, MER 13.6, peak −5.8 dBFS, NOTHING on the rail: stepped to 14.4 dB —
     *  "multiplex moderate, was strong"; 10C at MER 23 "broke up as the gain was turned down"). −6 sat 2 dB above the climb's
     *  −8 limit: a fading multiplex's one-second peak wanders more than that, so a block the climb had settled at −6.9 was
     *  cut on the next swell. The harm measured on 12-03 was at −2.2 (11D) and −2.9 (11A); −4 keeps 1.8 dB clear of those
     *  and gives a 4 dB band between "climb no further" (−8) and "too hot" (−4). The rail still steps down at once. */
    static constexpr double kPreHotDbfs = -4.0;
    static constexpr double kPreStepS = 0.5;
    /* ★★ 12-12 (Stuart, the V4 on 11A: "slammed its gain right down and its MER dropped to 14 … not climbing slowly back
     *  up"): a hot block stepped down until under −8, the CLIMB's limit — far under the −4 hot line, every extra rung to be
     *  climbed back at ~6 s each. Now down only until under −6 (still 2 dB clear of the line). */
    static constexpr double kTrimToDbfs = -6.0;
    static constexpr double kFastBelowDbfs = -14.0;   ///< ★ 12-12 the climb takes two rungs a trial while under this
    /* ★★★ 12-12 night (Stuart: "yes that sounds good" — after the AbracaDABra check, which ran this V4 at 44–48 dB): the −8
     *  line stopped the climb on the converter's peak alone, whatever MER said. Past it, now, the climb goes on ONE rung a
     *  trial while the step makes MER CLEARLY better (by more than kMerNoiseDb, BER no worse) — never on "no worse" — up to
     *  kClimbStopDbfs; after the lock the converter counts as hot only on HEAVY clipping (kHeavyClipPct of samples on the
     *  rail) or a peak over kHotAfterDbfs (the harm measured on 12-03 was at −2.9 / −2.2 dBFS with RS losses). Fixed-gain
     *  test 12-12, V4 + YouLoop: MER peaks at 25–30 dB and falls 9 dB by 40 dB — the MER judgement finds that knee itself. */
    static constexpr double kClimbStopDbfs = -4.0;
    static constexpr double kHotAfterDbfs = -3.0;
    static constexpr double kHeavyClipPct = 0.1;
    static constexpr double kDescendMer = 20.0;      ///< ★ 12-12 under this at the headroom limit: try a rung down (MER-judged)
    static constexpr double kPreQuietDbfs = -16.0;   ///< ★ 12-12 before the lock, under this = room to climb
    static constexpr double kPreQuietAfterS = 3.0;   ///< ★ 12-12 …after this long without a lock
    static constexpr double kPreQuietStepS = 1.0;
    static constexpr double kMaxRungDb = 3.3;       ///< ★ 12-12 the R82xx's largest gain step: a quiet jump never overshoots    ///< ★ 12-12 …a rung a second (a write + the one-second peak)
    static constexpr double kPeakWindowS = 1.6;   ///< ★ 12-12 the shim's one-second peak + the gain write landing: a fresh reading
    static constexpr double kFollowDb = 0.5;      ///< ★ 12-12 a rung down that moves the peak less than this did not move it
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
                bool berValid = true;
                bool climbOk = true;   ///< false while the band scan dwells (dabClimbAllowed): hold + trim only, no climb
    };
    struct Out { int idx = -1; std::string log; };   ///< idx ≥ 0 = write this rung

    void reset() { safeIdx_ = -1; coolStopIdx_ = -1; ph_ = Phase::Wait; lockSince_ = -1; n_ = 0; merSum_ = berSum_ = 0; from_ = -1; berN_ = 0; remeasure_ = 0; merOnly_ = false; pre_ = false; trimmed_ = false; cooling_ = false; peakNotOurs_ = false; coolPeak_ = 0; prePeakNotOurs_ = false; prePeak_ = 0; trimming_ = false; descending_ = false; pastRoom_ = false; pastKept_ = false; triedUpPast_ = false; basePeak_ = -99; preAt_ = preStep_ = coolStep_ = -1e9; }
    /* ★★ A BLOCK IS ENTERED AT ITS OWN GAIN (Stuart 12-03: "if the gain holds steady rather than climb and drop then that slight
     *  drop should only be once" — 7D was entered at 32.8 dB left over from 9A). The shim writes the block's remembered gain (or
     *  a safe low-middle one, dabSafeStartIdx) the moment it is tuned, then calls hold(): the gain is held (the shim owns it,
     *  VibeAGC's acquisition does not move it) until the lock settles, the pre-lock trim still guarding it — not judged for
     *  kSeedSettleS, while the converter's one-second peak still reads the last block. */
    /* ★★★ 12-12 evening (Stuart: "switched back and it was overload trying to drop the gain" — 10C and 7D, both opened at their
     *  saved gain, "on the rail" 1 s after the tune, stepped down): the shim publishes the converter's peak and rail share
     *  ONCE A SECOND, for the whole second just gone — and the second in which the block changed holds the retune at the
     *  LAST block's gain (10D's 15.7 dB on 10C). 1.2 s judged that stale second. 2.2 s = the first whole second measured
     *  at this block's own gain. */
    static constexpr double kSeedSettleS = 2.2;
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
            /* ★★★ 12-12 evening (Stuart, Pi 500 10D: "the gain is trying to increase and hitting your limit and then dropping
             *  which then caused an audio dropout"): the converter's peak is a ONE-SECOND maximum, and this stepped every 0.5 s,
             *  so each rung down was judged on the reading from BEFORE it — 16.6 → 15.7 → 14.4 → 12.5 → 8.7 dB on readings of
             *  −5.9, −5.9, −7.5, −7.5 with nothing on the rail, MER 13.6 → 12.8 and 8 bad audio frames. Now, with nothing on
             *  the rail: the next rung waits until the reading has come down (or a whole window has been measured at the new
             *  gain), and a peak that does NOT come down with the gain is not the multiplex — the rule stands aside for it
             *  (peakNotOurs_) and holds; a sample on the rail still steps down at once, as before. */
            const bool hot = in.clipPct >= kHeavyClipPct || (!peakNotOurs_ && in.peakDbfs > (cooling_ ? kTrimToDbfs : kHotAfterDbfs));
            /* ★★ 12-13 (Stuart, Pi 500 V4L on 7D, 01:35): a trial 14.4 -> 15.7 dB ran hot (-2.3), one rung down — and then a
             *  SECOND rung, off 14.4 dB itself, because cooling aims under -6 and 14.4 sat at -4.8: the rung the climb had just
             *  measured and KEPT (peak -4.6, MER 22.9 -> 23.8). When OUR trial step up made it hot, cooling ends back on the rung
             *  the trial came from, if that rung was measured safe (a whole window under the hot line, nothing heavy on the
             *  rail) and reads now what it read then (within kSameDb). A block that SWELLS hot — even mid-trial — reads far
             *  above its old figure there and still cools under -6. */
            if (hot && cooling_ && in.idx == coolStopIdx_ && in.clipPct < kHeavyClipPct && in.peakDbfs <= kHotAfterDbfs
                && in.peakDbfs - safePeak_ <= kSameDb) {
                cooling_ = false;
                std::snprintf(b, sizeof b, "back on the rung it had measured and kept (peak %.1f dBFS, under %.0f) — holding here",
                              in.peakDbfs, kHotAfterDbfs);
                o.log = b; return o;
            }
            if (hot && in.idx > 0) {
                if (in.t - coolStep_ < kPreStepS) return o;   // ★ between steps: hold
                if (cooling_ && in.clipPct < kHeavyClipPct && coolPeak_ - in.peakDbfs < kFollowDb) {
                    if (in.t - coolStep_ < kPeakWindowS) return o;   // ★ the reading still holds the old gain's peak: wait for it
                    peakNotOurs_ = true; cooling_ = false;
                    std::snprintf(b, sizeof b, "the peak did not come down with the gain (%.1f -> %.1f dBFS a rung lower, nothing on the rail) "
                                  "— not the multiplex; holding here", coolPeak_, in.peakDbfs);
                    o.log = b; return o;
                }
                std::snprintf(b, sizeof b, "converter hot (peak %.1f dBFS, %.3f %% on the rail) — one rung down%s, climb stopped",
                              in.peakDbfs, in.clipPct, cooling_ ? " again" : ", on until under -8 dBFS");
                if (!cooling_) coolStopIdx_ = (ph_ == Phase::Trial && in.idx > from_ && from_ == safeIdx_) ? from_ : -1;   // ★ 12-13
                cooling_ = true; coolStep_ = in.t; coolPeak_ = in.peakDbfs; o.idx = in.idx - 1; ph_ = Phase::Done;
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
            // ★ 12-12 the −8 "on down" line only once a trim has begun (trimming_) — hold() sets pre_ from the start, so the
            //   first step of a held block was taken at −8 (10D pre-lock at −6.9), not at kPreHotDbfs
            const bool hot = in.clipPct >= 0.01 || (!prePeakNotOurs_ && in.peakDbfs > (trimming_ ? kTrimToDbfs : kPreHotDbfs));
            if (!hot && trimming_ && in.t - preStep_ >= kPeakWindowS) trimming_ = false;   // ★ under −8 on a fresh reading: the trim is over
            /* ★★★ 12-12 the same one-second peak before the lock (Pi 500 10D: 16.6 → 15.7 → 14.4 → 12.5 dB on −6.9, −6.6, −6.6):
             *  with nothing on the rail, the next rung waits for the reading to come down (or a fresh window), and a peak that
             *  does not follow the gain is not the multiplex — held there, and the climb judges it after the lock. */
            if (hot && in.idx > 0 && in.t - preStep_ >= kPreStepS && pre_ && in.clipPct < 0.01 && prePeak_ - in.peakDbfs < kFollowDb) {
                if (in.t - preStep_ < kPeakWindowS) return o;
                prePeakNotOurs_ = true;
                std::snprintf(b, sizeof b, "pre-lock: the peak did not come down with the gain (%.1f -> %.1f dBFS a rung lower, nothing on the rail) — holding here", prePeak_, in.peakDbfs);
                o.log = b; return o;
            }
            if (hot && in.idx > 0 && in.t - preStep_ >= kPreStepS) {
                prePeak_ = in.peakDbfs; trimming_ = true;
                if (!pre_) preAt_ = in.t;
                pre_ = true; trimmed_ = true; preStep_ = in.t; o.idx = in.idx - 1; lockSince_ = -1;   // ★ the lock's settle counts from the new gain
                std::snprintf(b, sizeof b, "pre-lock hot: peak %.1f dBFS%s — one rung down (holding under %.0f dBFS until the lock)",
                              in.peakDbfs, in.clipPct >= 0.01 ? ", on the rail" : "", kTrimToDbfs);
                o.log = b; return o;
            }
            /* ★★ 12-12 (Stuart, 9B at 16.6 dB with the converter at −22 dBFS: "it has plenty of room … or it is extremely
             *  slowly"): held 15 s, then VibeAGC's slow acquisition. A QUIET converter before the lock now climbs a rung a
             *  second after kPreQuietAfterS, while under kPreQuietDbfs and nothing on the rail, until a lock or the peak
             *  reaches it — never on a block the trim has cooled (trimmed_), never in the band scan's dwell (climbOk). */
            /* ★★ 12-12 (the V4L on 9A: synced at 22.9 dB with 9–11 % FIBs, the converter at −17.5 dBFS, and stuck there — the
             *  climb after the lock waits for 90 % FIBs, this one stopped at the first sync): "locked" here = a USABLE lock. */
            const bool usable = in.locked && in.fib >= 0.9;
            if (pre_ && !usable && !trimmed_ && in.climbOk && in.clipPct < 0.01 && in.peakDbfs < kPreQuietDbfs
                && in.idx < in.ceil && in.t - preAt_ >= kPreQuietAfterS && in.t - preStep_ >= kPreQuietStepS) {
                /* ★★ 12-12 (the V4 on 9A: −28 dBFS, a rung at a time, the FIC lock 42 s after the tune; AbracaDABra goes
                 *  straight up and had half the FIBs): as many rungs as the room under kPreQuietDbfs + 2 allows at kMaxRungDb a
                 *  rung (the R82xx steps are 0.4–3.3 dB — never past −14 dBFS), at least one. */
                const int jump = std::max(1, std::min(in.ceil - in.idx, (int)std::floor((kPreQuietDbfs + 2.0 - in.peakDbfs) / kMaxRungDb)));
                preStep_ = in.t; o.idx = in.idx + jump; lockSince_ = -1;
                std::snprintf(b, sizeof b, "pre-lock: no usable lock and the converter quiet (peak %.1f dBFS) — %d rung%s up", in.peakDbfs, jump, jump > 1 ? "s" : "");
                o.log = b; return o;
            }
            if (pre_ && !usable && in.t - preAt_ > kPreHoldS && in.t - preStep_ > kPreHoldS) {
                pre_ = false; o.log = "pre-lock hold: no lock in 15 s — the gain goes back to VibeAGC"; return o;
            }
            if (!(in.locked && in.fib >= 0.9)) { lockSince_ = -1; return o; }
            if (lockSince_ < 0) lockSince_ = in.t;
            if (in.climbOk && in.t - lockSince_ >= kSettleLockS && (in.berValid || in.t - lockSince_ >= kNoBerS)) {
                startWindow(in.t); ph_ = Phase::Base; pre_ = false; merOnly_ = !in.berValid; remeasure_ = 0;
                if (merOnly_) o.log = "no valid BER after 20 s locked (a data-only service?) — judged on MER alone";
            }
            return o;
        }
        case Phase::Base: {
            if (in.t < winFrom_) return o;
            add(in);
            if (in.t - winFrom_ < kJudgeS) return o;
            if (in.peakDbfs <= kHotAfterDbfs && in.clipPct < kHeavyClipPct) { safeIdx_ = in.idx; safePeak_ = in.peakDbfs; }   // ★ 12-13 see the cooling stop
            if (merOnly_ && berWhole()) merOnly_ = false;   // ★ the BER came good: judged on it from here
            if (!merOnly_ && !berWhole()) {                  // ★ a window with no / partial BER: measure again, do not decide
                if (++remeasure_ > kRemeasure) { merOnly_ = true; o.log = "BER not valid for 4 windows — judged on MER alone"; }
                else { startWindow(in.t); return o; }
            }
            remeasure_ = 0;
            merB_ = mer(); berB_ = berWhole() ? ber() : -1;
            /* ★★★ 12-12 evening (Stuart, 12B on the Pi 500: 16.6 dB, converter −4.5 dBFS — under every peak line — and MER 9.4,
             *  where 0.0 dB gave 24.5): the tuner's own stages overload BEFORE the converter, so its peak says nothing. Judged
             *  by MER, as the climb is: at the headroom limit (or while already going down) with MER under kDescendMer, a rung
             *  DOWN on trial, kept only if MER is clearly better (and BER no worse) — and on down while it keeps helping. */
            if (in.idx > 0 && (descending_ || (!pastKept_ && !triedUpPast_ && merB_ < kDescendMer && in.idx < in.ceil && (in.peakDbfs >= kPeakRoomDbfs || in.clipPct > 0)))) {
                descending_ = true;
                from_ = in.idx; o.idx = in.idx - 1; ph_ = Phase::Trial; stepAt_ = in.t; startWindow(in.t);
                std::snprintf(b, sizeof b, "step DOWN on trial (MER %.1f dB at the headroom limit) — before: BER %.2f %%, peak %.1f dBFS",
                              merB_, berB_ >= 0 ? berB_ * 100 : -1.0, in.peakDbfs);
                o.log = b; return o;
            }
            basePeak_ = in.peakDbfs;
            const bool pastRoom = in.peakDbfs >= kPeakRoomDbfs || in.clipPct > 0;
            const bool roomToTry = in.peakDbfs < kClimbStopDbfs && in.clipPct < kHeavyClipPct;   // ★ 12-12 past −8, MER-judged
            if (descending_ || in.idx >= in.ceil || (pastRoom && !roomToTry)) {
                ph_ = Phase::Done;
                std::snprintf(b, sizeof b, "holding — MER %.1f dB, BER %.2f %%, peak %.1f dBFS%s", merB_, berB_ >= 0 ? berB_ * 100 : -1.0, in.peakDbfs,
                              in.idx >= in.ceil ? " (at the ceiling)" : " (no more headroom)");
                o.log = b; return o;
            }
            /* ★★ 12-12 (Stuart: "the step up is too cautious" — 11A on the V4 slammed down, MER 14, a minute back): two rungs
             *  a trial while the converter is quiet (under kFastBelowDbfs — 6 dB clear of the −8 limit), still judged on MER. */
            pastRoom_ = pastRoom;
            from_ = in.idx; o.idx = std::min(in.ceil, in.idx + (in.peakDbfs < kFastBelowDbfs ? 2 : 1)); ph_ = Phase::Trial; stepAt_ = in.t; startWindow(in.t);
            std::snprintf(b, sizeof b, "step up%s — before: MER %.1f dB, BER %.2f %%, peak %.1f dBFS", o.idx - in.idx > 1 ? " two rungs (converter quiet)"
                          : pastRoom ? " past -8 dBFS (kept only if MER is clearly better)" : "", merB_, berB_ >= 0 ? berB_ * 100 : -1.0, in.peakDbfs);
            o.log = b; return o;
        }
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
            const bool keep = (descending_ || pastRoom_) ? ma > merB_ + kMerNoiseDb && (!berBoth || ba <= berB_ + kBerSlack)   // ★ 12-12 down / past −8: only if clearly better
                                          : ma >= merB_ - kMerNoiseDb && (!berBoth || ba <= berB_ + kBerSlack);
            if (berBoth)
                std::snprintf(b, sizeof b, "%s — MER %.1f -> %.1f dB, BER %.2f -> %.2f %%", keep ? "kept" : descending_ ? "no better: back, held" : "worse: back, climb stopped",
                              merB_, ma, berB_ * 100, ba * 100);
            else
                std::snprintf(b, sizeof b, "%s — MER %.1f -> %.1f dB (BER not valid: judged on MER alone)", keep ? "kept" : descending_ ? "no better: back, held" : "worse: back, climb stopped",
                              merB_, ma);
            // ★ 12-12 a two-rung step that was worse: try the one rung between before going back (the best may be there)
            if (!keep && !descending_ && in.idx - from_ >= 2) {
                std::snprintf(b, sizeof b, "two rungs no better (MER %.1f -> %.1f dB) — trying one", merB_, ma);
                o.log = b; o.idx = from_ + 1; stepAt_ = in.t; startWindow(in.t); remeasure_ = 0; return o;
            }
            /* ★ 12-12 night: a rung DOWN that was no better, at the −8 line with room under the stop line: the knee may be ABOVE —
             *  one rung up from the start on trial, kept only if MER is clearly better (10C on the V4: the slam-down case). */
            if (!keep && descending_ && !triedUpPast_ && in.idx < from_ && from_ < in.ceil && basePeak_ < kClimbStopDbfs && in.clipPct < kHeavyClipPct) {
                triedUpPast_ = true; descending_ = false; pastRoom_ = true;
                std::snprintf(b, sizeof b, "a rung down no better (MER %.1f -> %.1f dB) — trying a rung UP past -8 dBFS instead", merB_, ma);
                o.log = b; o.idx = from_ + 1; stepAt_ = in.t; startWindow(in.t); remeasure_ = 0; return o;
            }
            o.log = b;
            if (keep) { if (pastRoom_) pastKept_ = true; merB_ = ma; berB_ = ba; startWindow(in.t); ph_ = Phase::Base; best_ = in.idx; }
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
    bool pastRoom_ = false, pastKept_ = false, triedUpPast_ = false;   ///< ★ 12-12 night: the MER-judged climb past −8
    double basePeak_ = -99;
    int safeIdx_ = -1;   ///< ★ 12-13 the last rung a whole Base window measured under the hot line (-1 = none)
    double safePeak_ = -99;   ///< ★ 12-13 safeIdx_'s peak when measured
    static constexpr double kSameDb = 1.5;   ///< ★ 12-13 "reads what it read": a one-second peak wanders ~1 dB on a steady block
    int coolStopIdx_ = -1;   ///< ★ 12-13 where cooling ends: the safe rung a hot TRIAL came from (-1 = aim under -6)
    bool descending_ = false;   ///< ★ 12-12 MER-judged steps DOWN (the tuner overloads before the converter)
    bool peakNotOurs_ = false, prePeakNotOurs_ = false, trimming_ = false;   ///< ★ 12-12 prePeakNotOurs_: the same, before the lock
    double prePeak_ = 0;   ///< ★ 12-12 the peak did not follow a rung down: the peak rule stands aside (the rail still counts)
    double preAt_ = -1e9, preStep_ = -1e9, coolStep_ = -1e9, coolPeak_ = 0;
};

/* ★★ THE BAND SCAN AND THE DX SWEEP (Stuart 12-03). The owner's multiplex scan dwells a few seconds per block to read the
 *  ensemble: it gets the tight filter, the block's own gain on tune and the pre-lock trim, but NOT the slow climb (judged in
 *  4 s windows after a valid BER — longer than a scan dwells; a dwell must not grow for a block that locks normally). The
 *  owner's scan leaves a block that locks without decoding after 3 s (a false lock), so "locked but did not decode" never
 *  waits for a climb there. The DX sweep (the DX log) is the same scan in DX mode and gets the WHOLE AGC, climb included;
 *  for a WEAK block (MER under kDxWeakMerDb) whose climb is still under way it waits for the climb, up to the sweep's own
 *  per-block limit, before logging — so a weak multiplex like 12D Coventry gets its best chance. */
constexpr double kDxWeakMerDb = 15.0;
inline bool dabClimbAllowed(bool scanning, bool dxSweep) { return !scanning || dxSweep; }
/** The DX sweep's "done with this block" is held while a weak block's climb is still under way (and within its limit). */
inline bool dabDxWaitForClimb(bool dxSweep, bool climbBusy, double merDb, double t, double maxS) {
    return dxSweep && climbBusy && merDb < kDxWeakMerDb && t < maxS;
}

/** A block with no remembered gain starts here: 35 % up the radio's list (an R820T's 16.6 dB) — low-middle, so a strong block
 *  is not hot at the start and a weak one is not deaf; the trim and the climb take it from there. Never the last block's. */
inline int dabSafeStartIdx(int n) { return n <= 0 ? -1 : std::min(n - 1, n * 35 / 100); }

/* ★★ ONLY A SETTLED GAIN IS REMEMBERED (Stuart 12-03): never a hot or an interim one (11D would have kept 1.4 dB at −4.3 dBFS).
 *  A block's gain is stored once it has held kSettleS with the climb not cooling or on trial, the converter's peak under
 *  −8 dBFS and nothing on the rail; and then only when it differs from what was stored. */
class SettledGain {
public:
    static constexpr double kSettleS = 10.0;
    /* ★★★ 12-12 evening (Stuart: "the gain is not being saved"): this was −8, the climb's own limit — but since the hot line
     *  moved to −4 (DabClimb::kPreHotDbfs) a strong block HOLDS between −8 and −4 (7D −6.7, 10C −6.0), so it was never
     *  remembered and stepped down again on every visit. Settled now = under the hot line; and at the lowest rung (nothing
     *  lower to go to: 12B −1.9 dBFS at 0.0 dB) settled as long as nothing is on the rail. */
    static constexpr double kPeakDbfs = DabClimb::kPreHotDbfs;
    void reset() { gain_ = -999; since_ = -1; stored_ = -999; }
    void setStored(int g) { stored_ = g; }
    /** Returns the gain (tenths) to store now, else -1. `steady`: the climb is holding or measuring (not cooling, not on trial). */
    int feed(double t, int gainTenth, double peakDbfs, double clipPct, bool steady, bool atFloor = false) {
        const bool good = steady && (peakDbfs < kPeakDbfs || atFloor) && clipPct <= 0;
        if (!good || gainTenth != gain_) { gain_ = gainTenth; since_ = good ? t : -1; return -1; }
        if (since_ < 0) { since_ = t; return -1; }
        if (t - since_ >= kSettleS && gainTenth != stored_) { stored_ = gainTenth; return gainTenth; }
        return -1;
    }
private:
    int gain_ = -999, stored_ = -999;
    double since_ = -1;
};


}  // namespace vibedabagc
