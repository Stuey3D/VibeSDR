// decoders/rtty_rx.h — VibeSDR's asynchronous FSK teleprinter receiver: RTTY in ITA2 (ITU-T S.2, five-unit Baudot–
// Murray code with LETTERS / FIGURES shifts) and 7/8-bit ASCII, start-stop framed. Written for VibeSDR in December
// 2026 from the published standards and general DSP literature (docs/v12/CLEAN-FSK.md: sources, measurements and
// the clean-room procedure).
//
// ── The receiver ───────────────────────────────────────────────────────────────────────────────────────────────────
//  • Front end and soft decision: fsk::Front (two matched filters, one per tone) and fsk::Atc (the per-tone amplitude
//    and noise tracking, and the log-likelihood ratio of mark against space) — see fsk_common.h.
//  • The UART: a start element is a MARK→SPACE crossing of the soft decision after at least a third of a bit of mark;
//    its time is interpolated between samples. Every element is then read at its centre (the matched filter's output
//    at the end of the element), the start element must read SPACE and the first stop element MARK, and the parity
//    (ASCII) must agree — else the frame is a FRAMING ERROR and the search for a start element begins again just
//    after the false one. After a good frame the search starts 0.3 element before the earliest the next start can
//    come (so a 1-stop decoder follows a 1.5-stop signal, but a 1.5-stop decoder does NOT read a 1-stop signal: what
//    RTTY AUTO's choice between them rests on).
//  • The lock: two good frames in a row before anything is printed (the first is held, not lost); three framing
//    errors in a row, or the input going quiet, lose it (counted in resyncs()).
//  • ITA2: after a lock lost for less than 5 s the LETTERS / FIGURES shift is kept, but a kept FIGURES is only
//    provisional: the first printing character decides it (a digit or / . - keeps figures; anything else — the
//    punctuation a letter's code gives in figures — means the LTRS was lost in the fade, and it prints as a letter).
//    A longer loss starts again in letters. Unshift-on-space is an option (off by default: DWD sends long figure
//    groups under one FIGS). Nothing is held back: every character prints as its frame completes.
//  • AFC (on by default): the ON tone's phase advance between adjacent matched-filter samples, at every element of
//    every good frame, summed over 2 s windows. The centre moves by half the measured error only when three windows
//    in a row agree (same sign, more than 2 Hz, close together) while at least 80 % of the frames were good, and
//    never more than half the shift from where it was put.
#pragma once
#include "fsk_common.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace vibe {

/** ITU-T S.2 (ITA2) five-unit code, US-teleprinter figures, with VibeSDR's shift rules (see the header). */
class Ita2 {
public:
    enum : int { kLtrs = 31, kFigs = 27 };
    /** One five-unit code (0..31) → the character it prints, or 0 for none (a shift, NUL). */
    char32_t code(int c);
    /** The lock was lost for a short time: keep the shift, but a kept FIGURES becomes provisional. */
    void resync() { if (fig_) prov_ = true; }
    /** A long loss: LETTERS, nothing provisional. */
    void reset() { fig_ = false; prov_ = false; }
    bool inFigures() const { return fig_; }
    bool provisional() const { return prov_; }
    void setUsos(bool on) { usos_ = on; }
    static char letterOf(int c);
    static char figureOf(int c);
private:
    bool fig_ = false, prov_ = false, usos_ = false;
};

struct RttyConfig {
    double fs = 48000, centre = 1000, shift = 170, baud = 45.45;
    int bits = 5; char parity = 'N'; double stop = 1.5;
    bool ascii = false;     ///< 7/8-bit ASCII (no shifts) instead of ITA2
    bool inverted = false;  ///< mark is the LOWER tone
};

class RttyRx {
public:
    explicit RttyRx(const RttyConfig& c);
    void process(const int16_t* x, int n);
    void processIq(const fsk::cf32* z, int n, float scale);

    std::function<void(char32_t)> onChar;
    std::function<void(int)>      onState;   ///< 0 no signal, 1 hunting, 2 one good frame, 3 reading
    std::function<void(uint8_t)>  onData;    ///< ASCII framings: every frame that passed start, stop and parity

    unsigned long resyncs() const { return resyncs_; }
    unsigned long framingErrors() const { return bad_; }
    unsigned long goodFrames() const { return good_; }
    double audioLevel() const { return level_.rms(); }
    double audioThreshold() const { return fsk::Level::kThreshold; }
    int stateNow() const { return state_; }
    void setUsos(bool on) { ita2_.setUsos(on); }
    void setAfc(bool on) { afc_ = on; }
    /** Read each frame at the offset (within ±0.15 element) where its elements read most clearly (on by default).
     *  Off = STRICT: read at the start crossing's own timing, and the start and stop elements must read clearly — RTTY
     *  AUTO and the skimmer turn it off while their candidates compete (the refinement would let a wrong speed or stop
     *  length pass frames too), and on for the one they choose. */
    void setRefine(bool on) { refine_ = on; }
    double afcOffsetHz() const { return afcOff_; }
    double centreHz() const { return nominal_ + afcOff_; }
    void retune(double centreHz);
    Ita2& coder() { return ita2_; }

private:
    void run_(const fsk::Block& b);
    int chunk_() const;
    void scan_();
    float softAt_(double t) const;                // interpolated soft decision, + = MARK
    void powersAt_(double t, float& pu, float& pl) const;
    void frameDone_(double start);
    void setState_(int s);
    void emitCode_(int v);
    void afcWindow_();

    RttyConfig cfg_;
    fsk::Front front_;
    fsk::Atc atc_;
    fsk::Level level_;
    Ita2 ita2_;
    double P_ = 0;                                // samples per element at the final rate
    double nominal_ = 0, afcOff_ = 0;
    bool afc_ = true, refine_ = true;
    // history at the final rate (absolute indices): soft decisions, energies, the matched outputs
    static constexpr int kRing = 4096;
    float soft_[kRing] = {}, pu_[kRing] = {}, pl_[kRing] = {};
    fsk::cf32 zu_[kRing] = {}, zl_[kRing] = {};
    std::vector<float> llr_;
    long long have_ = 0;                          // samples stored
    // the UART
    long long scan_i_ = 0;                        // next sample to examine while hunting
    double huntFrom_ = 0;
    int markRun_ = 0;
    bool inFrame_ = false; double frameT_ = 0;
    int consec_ = 0, errRun_ = 0, state_ = -1;
    bool lostBefore_ = false; double lostAtSec_ = -1e9, lastCharSec_ = -1e9;
    std::vector<int> held_;                       // the first good frame's value, printed once the lock confirms it
    unsigned long resyncs_ = 0, good_ = 0, bad_ = 0;
    float typ_ = 0; int typN_ = 0; bool atcWasReady_ = false;   // the typical |soft| of a frame's elements
    // AFC
    fsk::cf32 afcAcc_{}; double afcWinStart_ = 0; unsigned long afcGood_ = 0, afcBad_ = 0;
    double afcHist_[8] = {}; int afcN_ = 0;
};

} // namespace vibe
