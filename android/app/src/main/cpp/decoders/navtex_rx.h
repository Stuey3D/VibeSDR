// decoders/navtex_rx.h — VibeSDR's NAVTEX receiver: SITOR-B / mode B forward error correction (ITU-R M.476, M.625)
// as used by NAVTEX (ITU-R M.540: 518, 490 and 4209.5 kHz, 100 baud, 170 Hz shift, messages ZCZC … NNNN). Written for
// VibeSDR in December 2026 from those standards and the general DSP literature (docs/v12/CLEAN-FSK.md).
//
// ── The standard, as used here ─────────────────────────────────────────────────────────────────────────────────────
//  Every character is a 7-unit word with exactly four MARK elements (35 such words exist; the ITU table assigns 26
//  letters, figures through a LETTERS/FIGURES shift, CR, LF, space, the two shifts and four service signals). Each is
//  sent twice: the DX copy, then the RX copy five character positions (35 elements) later, the two streams
//  interleaved — DX, RX, DX, RX … Phasing fills the DX positions with phasing signal 1 and the RX positions with
//  phasing signal 2 (α).
//
// ── The receiver ───────────────────────────────────────────────────────────────────────────────────────────────────
//  • Bits: fsk::Front + fsk::Atc (fsk_common.h) give the soft decision every final-rate sample; a timing-error
//    detector of Gardner's form (F. M. Gardner, "A BPSK/QPSK timing-error detector for sampled receivers", IEEE Trans.
//    Commun., 1986 — it works on any two-level eye) with a proportional-integral loop places the strobe at the eye's
//    centre. At the strobe the soft value is recomputed with the noise of THAT bit: if the two tones together carry
//    more energy than the trackers expect (an impulse, a crash), the excess is counted as noise, so the bit's
//    log-likelihood shrinks instead of shouting a confident wrong value into the combiner.
//  • Character phase: every element ends a candidate word for one of seven phases; for each phase, each DX/RX parity
//    and each polarity (28 hypotheses) a decaying score collects the evidence the standard builds in — a word equal
//    to the one 35 elements earlier (an RX copy matching its DX), a phasing-1 / α pair in the right positions — and
//    loses a little for every invalid word. Lock = the best score past a threshold and clear of every other. So it
//    joins mid-message (no phasing needed), finds the polarity itself, never locks on noise, and moves to another
//    phase only when that one's evidence clearly wins (a slip, or a new message phased in the other parity).
//  • FEC, per character, at the RX copy: both copies valid and equal → it; both valid but different → a copy that
//    reads as a phasing signal while the other is a character is a misread, else the word the summed soft values
//    favour; one valid → it; none → the most likely of the 35 words over the summed soft values of both copies,
//    '_' when the runner-up is too close (ITU-R M.476: the error symbol), and nothing at all in phasing.
//  • ★★ THE END OF A TRANSMISSION (12-04, Istanbul 4209 kHz): the input falling silent before the RX copies of the last
//    characters arrive no longer loses them — each is printed from the single copy that came (its DX), as one repaired.
//    And a message whose last line is NNN (three N's, then the station's phasing or idle, or the lock gone) is ended as
//    one ending NNNN is: Istanbul, sending messages back to back, puts the next message's phasing where the fourth N's
//    two copies would be — nothing of it is on the air to decode.
//  • Letters/figures shift back to letters after 5 s without a character; FIGURES + the bell code prints an apostrophe
//    (French NAVTEX uses it so).
//  • Counts (clean / repaired / failed, both-copies agreed / disagreed) and the SNR: per message (ZCZC … NNNN) and
//    in total; the SNR is measured on the transmitted bits as the FEC decoded them (fsk::Front::measure — no tone
//    leakage, no decision bias), and once a second on the bit decisions as they stand (the slices).
#pragma once
#include "fsk_common.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace vibe {

/** CCIR 476 (ITU-R M.476 table): the 35 valid words and what they print. */
namespace ccir476 {
enum : uint8_t { kLtrs = 0x5A, kFigs = 0x36, kPhase1 = 0x66, kAlpha = 0x0F, kBeta = 0x33, kIdle = 0x6A };
bool valid(uint8_t w);                  ///< exactly four of seven elements MARK
char letter(uint8_t w);                 ///< 0 if none
char figure(uint8_t w);                 ///< 0 if none (the bell is returned as '\'')
const uint8_t* words();                 ///< the 35 valid words
bool isPhasing(uint8_t w);              ///< phasing 1 or α
bool isService(uint8_t w);              ///< phasing 1, α, β, idle
}

/** Features that can be switched off for an A/B on the benches (tools/rtty-bench, NAVTEX_OPTS). */
struct NavtexOptions {
    bool autoInvert = true;   ///< try both polarities (else only the one configured)
    bool afc = false;         ///< follow a mistuned or drifting station (off: it costs nothing on a station on tune)
    bool atc = true;          ///< the per-tone log-likelihood soft decision (off: |U| − |L| scaled to the noise)
    bool impulse = true;      ///< a bit's soft value shrinks when its energy says an impulse hit it
    bool mlFec = true;        ///< neither copy valid → the most likely word over both (off: '_')
    bool backfill = true;     ///< at lock, print the characters already heard whose copies agree
};

class NavtexRx {
public:
    enum State { NoSignal = 0, Hunting = 1, ReadData = 3 };
    struct Counts {
        unsigned long clean = 0, repaired = 0, failed = 0, agreed = 0, disagreed = 0;
        double on = 0, off = 0, ga = 0; unsigned long bits = 0;   ///< the SNR's sums (see snrOf)
    };
    NavtexRx(int sampleRate, double centre, double shift, double baud, bool inverted, const NavtexOptions& o = NavtexOptions());
    void process(const int16_t* x, int n);
    void processIq(const fsk::cf32* z, int n, float scale);
    /** One soft bit (+ = MARK) straight into the character layer: ±1 is a firm decision, smaller less sure (it is
     *  taken as a log-likelihood ratio of 4·soft). For tests on exact bit streams. */
    void pushBit(double soft);

    std::function<void(char32_t)> onChar;
    std::function<void(int)> onState;
    /** Once per NNNN, after its last N reached onChar: the message's counts. ★ Also once per message whose last line is
     *  NNN when the station moves on (a phasing or idle signal, or the lock lost) — see the header's END OF A TRANSMISSION. */
    std::function<void(const Counts&)> onMessageEnd;
    /** Once a second (audio input): signal and noise, dBFS, the noise in the bit bandwidth (baud Hz). */
    std::function<void(double, double)> onSlice;
    /** Every soft bit as the bit clock strobes it (+ = MARK under the configured polarity) — for benches and tests. */
    std::function<void(float)> onBit;

    Counts total, message, lastMessage;
    /** Signal (int16 full-scale sine = 0 dBFS) and noise in the bit bandwidth, from a Counts; false without enough
     *  measured bits or without a usable calibration. */
    bool snrOf(const Counts& c, double& sigDbfs, double& noiseDbfs) const;

    unsigned long resyncs() const { return resyncs_; }
    double audioLevel() const { return level_.rms(); }
    double audioThreshold() const { return fsk::Level::kThreshold; }
    int stateNow() const { return state_ < 0 ? 0 : state_; }
    bool invertedNow() const { return inverted_ != (locked_ && lpol_ == 1); }
    double afcOffsetHz() const { return afcOff_; }

private:
    void run_(const fsk::Block& b);
    int chunk_() const;
    void strobe_(double t, long long upto);   // upto: samples stored so far
    void bit_(float soft, const float* meas);
    void hypotheses_();
    void decodePair_(long long bD, long long bR, bool backfill);
    void decodeSingle_(long long bD, long long bR);   // the RX copy will never come: the DX copy alone
    void flushSingles_();                             // every pair whose DX copy is in and whose RX copy is not
    void endAtNnn_();                                 // a last line of NNN, and the station has moved on: the end
    void emit_(uint8_t w, int kind, bool agreed, bool disagreed, long long bR);
    void print_(char32_t c);
    void setState_(int s);
    void lock_(int pol, int p, int q);
    void unlock_();
    void measureBits_(long long bR, uint8_t w, long long bD);
    void slice_();
    void afcWindow_();

    NavtexOptions opt_;
    bool inverted_;
    double baud_;
    fsk::Front front_;
    fsk::Atc atc_;
    int hitRun_ = 0;                     // strobed bits in a row that read as impulses (see strobe_)
    fsk::Level level_;
    bool complexIn_ = false;
    // final-rate history
    static constexpr int kRing = 1024;
    float soft_[kRing] = {}, pu_[kRing] = {}, pl_[kRing] = {};
    fsk::cf32 zu_[kRing] = {}, zl_[kRing] = {};
    std::vector<float> llr_;
    long long have_ = 0;
    // the bit clock
    double P_ = 0, tNext_ = 0;
    static constexpr int kEye = 16;
    static constexpr float kEyeAlpha = 1.0f / 24;
    float eye_[kEye] = {};
    void eyeAdd_(long long n, float mag);
    int Km_ = 0;
    // bits
    static constexpr int kBits = 1024;   // a power of two
    float bs_[kBits] = {};               // soft bits, + = MARK under the configured polarity
    float lg_[kBits][2] = {};            // per bit: log(1 + t), log(1 − t), t = tanh(soft / 2) (the lock's evidence)
    float meas_[kBits][4] = {};          // per bit: |a|² and residual for the upper and lower tone fits (NaN: none)
    long long nb_ = 0;                   // bits so far
    // hypotheses: [pol][phase][parity]
    float score_[2][7][2] = {};
    bool locked_ = false; int lpol_ = 0, lp_ = 0, lq_ = 0;
    long long lastGoodBit_ = -100000; int lowRun_ = 0;
    long long nextFrom_ = 0;             // the first RX word (bit index) not yet decoded
    // characters
    bool fig_ = false, inPhasing_ = true;
    long long lastCharBit_ = -100000;
    int failRun_ = 0;
    float quality_ = 0.5f;
    char last4_[4] = {0, 0, 0, 0};
    int lineN_ = -1;                     // N's since the last line break (-1: the line holds something else)
    bool prevNnn_ = false;               // the last line with anything on it was exactly NNN, only line breaks since
    int state_ = -1;
    unsigned long resyncs_ = 0;
    // slices (a second of bit decisions)
    double slOn_ = 0, slOff_ = 0, slGa_ = 0; unsigned long slBits_ = 0, slCount_ = 0;
    // AFC
    double nominal_ = 0, afcOff_ = 0, afcWinBits_ = 0;
    fsk::cf32 afcAcc_{}; double afcHist_[3] = {0, 0, 0}; int afcN_ = 0;
};

} // namespace vibe
