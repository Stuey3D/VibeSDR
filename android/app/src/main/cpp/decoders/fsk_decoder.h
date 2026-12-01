// VibeSDR V4 — FSK (RTTY / NAVTEX) decoder.
//
// C++ port of UberSDR's ka9q audio_extensions/fsk (decoder.go + fsk_demod.go +
// biquad.go + ita2.go). Takes mono int16 audio at a fixed sample rate and emits
// decoded characters (+ a coarse decoder state) via callbacks. The shim wraps
// this in the /ws/dxcluster audio-extension protocol so the existing VibeSDR
// decoder UI works unchanged. Encodings: ITA2 and ASCII (RTTY, below); CCIR476
// (NAVTEX) has its own receiver, NavtexRx (2026-10-05).
#pragma once
#include <complex>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <map>

namespace vibe {

// ── Biquad (RBJ cookbook) — only the bandpass + lowpass we need ──────────────
class BiQuad {
public:
    enum Type { Bandpass, Lowpass };
    void configure(Type type, double freq, double sampleRate, double q);
    double filter(double in);
    void reset() { x1 = x2 = y1 = y2 = 0; }
private:
    double b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
};

// ── ITA2 / Baudot (RTTY) with async framing ─────────────────────────────────
class Ita2 {
public:
    explicit Ita2(const std::string& framing);
    void reset() { shift = false; lastCode = 0; firstChar = true; provisional_ = false; }
    /** ★ A re-sync after a SHORT loss: the framing starts again, the sender's letters/figures shift is kept — see
     *  FskDecoder::processBit. A kept FIGURES shift is only PROVISIONAL: the LTRS that ended it may have been lost in
     *  the same fade, and the next printing character decides (processChar). */
    void resync() { lastCode = 0; firstChar = true; provisional_ = shift; }
    /** True while a figures shift kept across a re-sync has not yet been confirmed by a printing character. */
    bool provisional() const { return provisional_; }
    /** ★ The character held back for the shift look-ahead (processChar prints each one a character late), printed NOW —
     *  called just before a re-sync, which used to throw it away. 0 if nothing printable is held. See FskDecoder::processBit. */
    char32_t flushHeld();
    bool inFigures() const { return shift; }
    /** ★ UNSHIFT ON SPACE (2026-10-04): back to letters after every space, as many amateur machines send. OFF by
     *  default — DWD sends whole groups of figures under ONE FIGS shift, which this would turn into letters. */
    bool usos = false;
    /** ★ ASCII (2026-10-04, the full RTTY spec): 7 or 8 data bits, read as characters directly — no LTRS/FIGS shift. */
    bool ascii = false;
    int nbits() const { return nbits_; }
    uint16_t msb() const { return (uint16_t)(1 << (nbits_ - 1)); }
    bool checkBits(uint16_t code) const;
    /** ★ V12 balloons: a frame's data bits as a number (the character's code before any table) — 8-bit RTTY carries SSDV
     *  pictures as raw bytes, which processChar's printable-ASCII filter would drop. Not for the 5N1.5 doubled framing. */
    uint8_t dataOf(uint16_t code) const { return (uint8_t)((code >> 1) & ((1 << (unsigned)dataBits) - 1)); }
    // Returns decoded char (0 = none).
    char32_t processChar(uint16_t code);
private:
    char32_t codeToChar(uint8_t code, bool fig) const;
    char32_t ltrs[32], figs[32];
    std::map<uint8_t, char32_t> codeLtrs, codeFigs;
    bool shift = false, firstChar = true, provisional_ = false;
    uint8_t lastCode = 0;
    const uint8_t letters = 0x1f, figures = 0x1b;
    int dataBits = 5, nbits_ = 5;
    char parity_ = 'N';     // N none, E even, O odd, M mark (always 1), S space (always 0)
};

// ── CCIR476 (NAVTEX / SITOR-B) — 7-bit FEC, 4 mark bits per char ─────────────
// ★ SITOR-B sends every character twice: the DX copy, then the RX copy five character slots (35 bits) later, the two
//   streams interleaved. Phasing: DX slots carry 0x66 (rep), RX slots 0x0F (alpha).
// ★★ (2026-10-05) The coder works on SOFT words — seven bit values, sign = mark/space, size = how sure — so a character
//    neither copy of which reads cleanly can still be recovered from the two together (decodeSoft). The DX/RX phase
//    belongs to NavtexRx, which finds it in the bit stream itself. Ported from fldigi's navtex.cxx (process_bytes,
//    process_char) — Rémi Chateauneu F4ECW, Rik van Riel AB1KW; via madpsy/ubersdr_navtex (Franco Venturi's port). GPL-3.0+.
class Ccir476 {
public:
    Ccir476();
    void reset() { shift = false; lastCode = -1; }
    static bool fourMarkBits(uint8_t v);
    static uint8_t hardCode(const double* w);   // bit i = w[i] > 0 (least significant bit first, as sent)
    /** The tiers of fldigi's process_bytes, for one RX slot with (if `dx`) its DX copy 35 bits earlier:
     *    +1 the RX copy is a valid word · 0 the DX copy is (a straight repair) · -1 a SOFT repair (the two copies summed,
     *    or the least certain bit flipped in the RX copy, the DX copy, then the sum) · -2 nothing found.
     *  `code` gets the word to print (-1 = none). `softFec` false keeps only the first two tiers (the old decoder's);
     *  `ml` replaces the sum and flip tiers with the best of all 35 valid words on the summed copies (-1, or -2 on a tie).
     *  ★ An RX copy that reads as a PHASING code while its DX copy is a real character is a misread (phasing never
     *    puts a character in the DX slot): the DX copy is the one used (audit 2026-10-04, row 12). */
    static int decodeSoft(const double* rx, const double* dx, bool softFec, int& code, bool vote = true, bool ml = true);
    /** Print a word: shift codes and phasing print nothing (0); FIGS BEL prints '\''. `phaseWrong` is set when this is
     *  the SECOND phasing rep (0x66) in a row read in an RX slot — fldigi's process_char: the DX/RX phase is out by one. */
    char32_t emit(int code, bool& phaseWrong);
    bool shifted() const { return shift; }
private:
    char32_t codeToChar(uint8_t code, bool fig) const;
    char32_t ltrs[128], figs[128]; bool validCodes[128] = {false};
    std::map<uint8_t, char32_t> codeLtrs, codeFigs;
    bool shift = false;
    int lastCode = -1;
    static const uint8_t codeAlpha = 0x0f, codeBeta = 0x33, codeChar32 = 0x6a,
                         codeRep = 0x66, letters = 0x5a, figures = 0x36;
};

// ── NAVTEX receiver: demodulator, bit clock, character sync and FEC ─────────
/** ★★★ ONE SWITCH PER MEASURED CHANGE (2026-10-05). Each was kept only if the CER held or improved on BOTH the
 *  synthetic bench (tools/rtty-bench/navtex_bench.sh) and Stuart's 518 kHz recording; the defaults are the shipped
 *  decoder. They exist so the bench can take one away and show what it was worth. */
struct NavtexOptions {
    bool rcDemod    = true;   // tones mixed to baseband + raised-cosine lowpass (else the Q≈3 biquad bandpasses)
    bool earlyLate  = true;   // early/prompt/late bit clock (else the zero-crossing histogram)
    bool logSoft    = true;   // bit values from log-compressed ATC levels (else ±1 per sample)
    bool atcHalf    = false;  // W7AY ATC: ½ and clipped to the noise floor (else ¼, clipped to the envelope only) —
                              // -6 dB 41 → 68 % on the bench, level on real audio: OFF
    bool softFec    = true;   // the soft FEC tiers (else RX, then DX, then '_')
    bool fecVote    = true;   // RX and DX both valid but different: the one the summed soft bits favour (else RX)
    bool fecMl      = true;   // neither copy valid: the best of the 35 valid words on the summed copies (else fldigi's tiers)
    bool autoInvert = true;   // the character sync tries both polarities
    bool afc        = false;  // follow a mistuned signal — ±50 Hz at -3 dB 9.2/8.1 → 0.6/0.7 % CER on the bench, but the
                              // 518 kHz recording sat on tune (AFC settled at +2 Hz) and lost more (6 → 16 chars): OFF
};

class NavtexRx {
public:
    enum State { NoSignal = 0, Hunting = 1, ReadData = 3 };   // the FskDecoder::State numbers (Sync1 = hunting)
    NavtexRx(int sampleRate, double centerFreq, double shiftHz, double baudRate, bool inverted,
             const NavtexOptions& opts = NavtexOptions());
    void process(const int16_t* samples, int count);
    /** ★★★ b101 the decoder tap's ANALYTIC AUDIO at sampleRate (vibe_hf_iq.h), × `scale` into int16 units — the same
     *  receiver after a complex first mix. Fed this or process(), never both. */
    void processIq(const std::complex<float>* z, int count, float scale);
    /** One bit's soft value (> 0 mark) — the demodulator's output; public so the coder can be tested on exact streams. */
    void pushBit(double v);

    std::function<void(char32_t)> onChar;
    std::function<void(int)>      onState;

    /** ★ Per-character FEC outcome, for a later per-message report: clean (RX copy good), repaired (from the DX copy
     *  or the soft tiers), failed ('_'). `total` counts since start; `message` since the last ZCZC, and `lastMessage`
     *  is the finished one, frozen at its NNNN. */
    /** ★★ beta96 (Stuart 11-26, DISPLAY ONLY — nothing here changes what is printed or the lock): the same characters
     *  split the way SITOR-B's time diversity sees them —
     *    agreed    both copies valid and the same word (a subset of `clean`);
     *    disagreed both copies valid but DIFFERENT words — the decoder printed one of them (so these sit in clean or
     *              repaired, never in failed): honest evidence that one copy was hit;
     *  so CLEAN = agreed, FEC = clean + repaired − agreed (one copy, the other invalid / missing / overruled, or the soft
     *  tiers), LOST = failed. `on`/`off`/`bits`: the signal measured at each bit centre (see snrOf). */
    struct Counts { unsigned long clean = 0, repaired = 0, failed = 0, agreed = 0, disagreed = 0;
                    double on = 0, off = 0; unsigned long bits = 0; };
    Counts total, message, lastMessage;
    /** ★★ beta96: the signal and the noise of `c`, dBFS (int16 full-scale sine = 0 dBFS), the noise IN THE BIT BANDWIDTH
     *  (the baud rate, 100 Hz — as the SITOR-A status reports its SNR), so SNR = sig − noise. False with nothing measured
     *  (no bits yet, or the biquad front end, which has no exact noise bandwidth). */
    bool snrOf(const Counts& c, double& sigDbfs, double& noiseDbfs) const;
    /** ★★ beta96: one SNR SLICE every second (baud bits) of the decoder running — locked or not, so a fade reads as a
     *  fade — signal and noise dBFS as snrOf. The host streams them; the message assemblers keep the ones that fall
     *  inside a message (the SNR timeline). */
    std::function<void(double sigDbfs, double noiseDbfs)> onSlice;
    /** ★ Fired once per NNNN, AFTER its last 'N' has gone to onChar, with lastMessage (2026-10-05) — the host sends it
     *  to the message box behind the text, so the title can say "2 repaired · 1 lost" from the FEC, not from '_'s. */
    std::function<void(const Counts&)> onMessageEnd;

    unsigned long resyncs() const { return resyncs_; }
    double audioLevel() const { return audioAverage_; }
    double audioThreshold() const { return audioMinimum_; }
    int    stateNow() const { return (int)state_; }
    bool   invertedNow() const { return pol_ < 0; }
    double afcOffsetHz() const { return afcHz_; }

private:
    void setState(State s);
    void frontSample(double m, double s, double level);   // the two tone magnitudes at frontRate_, + the gate level
    void mixed_(const double* in, double gain);            // ★ b101 both tones mixed to 0 Hz (I, Q each) → the rest
    int  findAlpha(int& pol) const;
    void processRx(int pos);
    void retune();
    void measureBit(double bit);   // ★ beta96: the SNR at this bit's centre (display only)

    NavtexOptions o_;
    double fs_, cf_, shift_, baud_;
    int pol_ = 1;
    State state_ = NoSignal;
    unsigned long resyncs_ = 0;
    double audioAverage_ = 0.1, audioMinimum_ = 256.0, audioTC_ = 0;

    // ── front end ──
    int decim_ = 1, rcStep_ = 1, rcCount_ = 0; double mixRate_ = 0, frontRate_ = 0, bitSamples_ = 0;
    std::vector<double> decH_, decBuf_; int decPos_ = 0, decCount_ = 0;      // decimating lowpass (rcDemod)
    std::vector<double> decBufQ_;                                             // ★ b101 …its Q rail (processIq)
    std::vector<double> rcH_; std::vector<double> rcBuf_[4]; int rcPos_ = 0; // raised cosine, mark I/Q + space I/Q
    double mRe_ = 1, mIm_ = 0, sRe_ = 1, sIm_ = 0, mStepRe_ = 1, mStepIm_ = 0, sStepRe_ = 1, sStepIm_ = 0;
    long   oscCount_ = 0;
    BiQuad bpMark_, bpSpace_, lpMark_, lpSpace_;                            // !rcDemod
    double markEnv_ = 0, spaceEnv_ = 0, markNoise_ = 0, spaceNoise_ = 0, noiseFloor_ = 0;
    // ── AFC ──
    double afcHz_ = 0, afcRe_ = 0, afcIm_ = 0, afcPrev_[4] = {0}; int afcN_ = 0;
    // ── bit clock ──
    long long sampleCount_ = 0;
    double early_ = 0, prompt_ = 0, late_ = 0, nextEarly_ = 0, nextPrompt_ = 0, nextLate_ = 0;
    double avgEarly_ = 0, avgPrompt_ = 0, avgLate_ = 0;
    // zero-crossing clock (!earlyLate) — the old FskDecoder's
    int zcBitCount_ = 0, zcHalf_ = 0, zcDuration_ = 0, zcNext_ = 0, zcRounds_ = 0; double zcDelta_ = 0;
    std::vector<int> zcHist_; bool zcOld_ = false;
    // ── bits and characters ──
    static const int kBits = 100;                      // one second of bit values: 14 characters
    double bits_[kBits] = {0};
    long long absBit_ = 0, lastRxAbs_ = -1000, lostAt_ = 0;
    bool quiet_ = false;
    int cursor_ = 0, errorCount_ = 0;
    bool alphaPhase_ = false;
    Ccir476 coder_;
    // ── ★ beta96 SNR (display only): |mark|², |space|² of the last front samples, so a bit's CENTRE can be read when its
    //    prompt integral ends; the raised cosine's noise bandwidth Σh²·rate (two-sided); this second's slice sums ──
    static const int kRing = 256;
    double ringM_[kRing] = {0}, ringS_[kRing] = {0}; int ringPos_ = 0;
    double enbw_ = 0;
    Counts slice_; long sliceClock_ = 0;
    bool prevMark_[2] = {false, false}; double prevM_ = 0, prevS_ = 0; int prevBits_ = 0;   // the bit before, at its centre
    std::string tail_;                                 // the last four characters printed, for ZCZC / NNNN
};

// ── FSK demodulator + decoder ───────────────────────────────────────────────
class FskDecoder {
public:
    enum State { NoSignal, Sync1, Sync2, ReadData };
    FskDecoder(int sampleRate, double centerFreq, double shiftHz, double baudRate,
               const std::string& framing, const std::string& encoding, bool inverted,
               const NavtexOptions* navtexOpts = nullptr);
    ~FskDecoder();
    FskDecoder(const FskDecoder&) = delete; FskDecoder& operator=(const FskDecoder&) = delete;   // owns its coders
    void process(const int16_t* samples, int count);
    /** ★★★ b101 NAVTEX only: the decoder tap's analytic audio (NavtexRx::processIq). RTTY stays on audio. */
    void processIq(const std::complex<float>* z, int count, float scale) { if (navtex_) navtex_->processIq(z, count, scale); }
    /** ★ NAVTEX (CCIR476) runs its own receiver (2026-10-05) — null for RTTY. */
    NavtexRx* navtex() const { return navtex_; }

    std::function<void(char32_t)> onChar;   // decoded character
    std::function<void(int)>      onState;  // State change (0..3)
    /** ★ V12 balloons: every frame that passed its start/stop check, as its raw data bits (ASCII framings only) — the
     *  SSDV packet framer reads these. Empty = nothing (every existing decoder). */
    std::function<void(uint8_t)>  onData;

    // ── ★★★ HEALTH, for the admin page ─────────────────────────────────────────────────────
    // ★★ `resyncs` is the diagnostic that matters. Whenever the envelope falls below
    //    `audioMinimum` the decoder declares NoSignal and THROWS AWAY its whole state — bit
    //    count, code bits, sync history — then re-hunts for valid codes. Each one of those costs
    //    a burst of garbage while it re-acquires, which reads to a user as "it decodes clean for
    //    a bit then slips out" (Stuart, 2026-08-06) rather than as what it is: the decoder giving
    //    up and starting again because the signal dipped.
    // ★ `audioLevel` is what it is actually seeing, on the int16 scale the threshold uses, so the
    //   two can be compared directly instead of guessed at.
    unsigned long resyncs() const { return navtex_ ? navtex_->resyncs() : resyncCount_; }
    unsigned long framingErrors() const { return framingErrors_; }
    /** ★ Frames that passed the start/stop check while decoding (ITA2) — RttyAuto scores candidates on this. */
    unsigned long goodFrames() const { return goodFrames_; }
    /** Unshift on space (ITA2 only) — see Ita2::usos. */
    void setUsos(bool on) { if (ita2) ita2->usos = on; }
    double        audioLevel() const { return navtex_ ? navtex_->audioLevel() : audioAverage; }
    double        audioThreshold() const { return navtex_ ? navtex_->audioThreshold() : audioMinimum; }
    int           stateNow() const { return navtex_ ? navtex_->stateNow() : (int)state; }

    /** ★★ AFC (2026-10-05): follow a station that DRIFTS — a transmitter warming up, a receiver without a TCXO. Each
     *  tone is mixed to baseband and its rotation measured over a second, only while that tone is the one keyed; the
     *  centre is moved by half the error, no further than ±shift/2 from where it was set. While frames decode cleanly
     *  it moves only after three seconds in a row agree on the direction, so a clean decode is never pushed about by
     *  noise. ON by default for RTTY (measured, tools/rtty-bench); RttyAuto turns it on for its winner only. */
    void   setAfc(bool on) { afcOn_ = on && !navtex_; }
    double afcOffsetHz() const { return centerFrequency - centre0_; }
    double centreHz() const { return centerFrequency; }
    /** Move the tones' centre, keeping the decoder's state (bit clock, framing, shift) — AFC, and RttyAuto's candidates. */
    void   retune(double centreHz);

private:
    void afcStep_();
    void updateFilters();
    void setState(State s);
    void processBit(bool bit);
    void processCharacter(uint16_t code);

    double sampleRate, centerFrequency, shiftHz, deviationF, baudRate;
    bool inverted;
    std::string framing, encoding;

    double lowpassFilterF = 140.0, markSpaceFilterQ = 0, markF = 0, spaceF = 0;
    double bpBw_ = 0;   ///< ★ V12: the tone filters' width above 110 baud (0 = the 45–100 baud filters)
    double audioAverageTC = 0, audioMinimum = 256.0;
    int bitSampleCount = 0, halfBitSampleCount = 0;

    BiQuad biquadMark, biquadSpace, biquadLowpass;
    // ★★ OPTIMAL ATC (2026-10-04) — each tone's envelope smoothed on its own (biquadLpMark/Space), with a peak
    //    tracker per tone and a shared noise floor, so a tone fading on its own (HF selective fading) no longer
    //    tilts the mark/space decision. Kahn's diversity-combining rule, as fldigi's "optimal ATC". See process().
    BiQuad biquadLpMark, biquadLpSpace;
    double markEnv = 0, spaceEnv = 0, noiseFloor = 0, symLen = 0;
    // ★ Framing errors in ReadData (ITA2) — each one re-hunts the start bit instead of printing garbage on.
    unsigned long framingErrors_ = 0, goodFrames_ = 0;
    // ★ Bits clocked (every bit period, signal or not) and the bit of the last good frame — how long the signal was lost.
    long long bitsSeen_ = 0, lastGoodBit_ = -1;
    int lockRequired_ = 2;

    State state = NoSignal;
    double audioAverage = 0.1;
    unsigned long resyncCount_ = 0;
    int signalAccumulator = 0, bitDuration = 0, sampleCount = 0, nextEventCount = 0;
    int sampleInBit_ = 0;   ///< sampleCount % bitSampleCount, kept by counting (no divide per sample on 32-bit ARM)
    bool averagedMarkState = false, oldMarkState = false, pulseEdgeEvent = false;

    int zeroCrossingSamples = 16, zeroCrossingsDivisor = 4, zeroCrossingCount = 0;
    std::vector<int> zeroCrossings;
    double syncDelta = 0;

    int bitCount = 0; uint16_t codeBits = 0; int nbits = 0; uint16_t msb = 0;
    bool syncSetup = false; std::vector<uint16_t> syncChars; int validCount = 0, errorCount = 0;
    bool waiting = false, stopVariable = false;

    Ita2*     ita2 = nullptr;
    NavtexRx* navtex_ = nullptr;

    // ── AFC (see setAfc) ──
    bool   afcOn_ = true;
    double centre0_ = 0, afcLpK_ = 0, afcLastE_ = 0;
    double hiRe_ = 1, hiIm_ = 0, loRe_ = 1, loIm_ = 0, hiStRe_ = 1, hiStIm_ = 0, loStRe_ = 1, loStIm_ = 0;
    double zHi_[4] = {0}, zLo_[4] = {0};                     // two one-pole stages each: re1 im1 re2 im2
    double pHiRe_ = 0, pHiIm_ = 0, pLoRe_ = 0, pLoIm_ = 0;   // the previous stage-2 output
    double accHiRe_ = 0, accHiIm_ = 0, accLoRe_ = 0, accLoIm_ = 0;
    int    afcN_ = 0, afcStreak_ = 0;
    long   oscN_ = 0;
    unsigned long afcGood_ = 0, afcBad_ = 0;
};

} // namespace vibe
