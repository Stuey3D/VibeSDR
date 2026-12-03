// rtty_auto — RTTY that sets itself up: the shift, centre, baud rate and polarity found from the signal.
//
// ★★ WHY (Stuart, 2026-10-04): "is there a way of having it auto config the baud and shift etc so again its a one click
//    use for users" — after a DWD session that printed nothing because the decoder had been left on the ham preset.
//
// How:
//  • TONES — RTTY is two steady tones, so the audio spectrum (averaged over a couple of seconds) shows two peaks. Their
//    midpoint is the centre and their spacing the shift; a spacing within 12 % of a standard shift (85, 170, 200, 425,
//    450, 850 Hz) is snapped to it. (85 Hz: DWD DDH47 on 147.3 kHz, b101.)
//  • BAUD + POLARITY + STOP — twelve FskDecoders run side by side on the same audio (45.45, 50, 75 baud × normal,
//    reverse × 1.5 or 1 stop bit) and
//    are scored on frames that pass the start/stop check against frames that fail it (FskDecoder::goodFrames /
//    framingErrors). The winner's text is shown, starting with what it had already decoded while the choice was made.
//  • It says what it chose, IN THE TEXT ("[RTTY auto: 50 baud, 450 Hz shift, reverse]"), so the app and the web client
//    both show it with no protocol change.
//  • It keeps watching: tones that move (a retune) or a winner whose errors climb start the search again.
#pragma once
#include "fsk_rx.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace vibe {

/** ★★ THE SEARCH'S RULES, SHARED (V12, 2026-11-14): the one-signal decoder (RttyAuto) and the RTTY skimmer
 *  (decoders/rtty_skimmer.h) try the same settings, score them the same way and pick a winner by the same rule — so a
 *  fix to one improves both (Stuart: "shared with the one-signal decoder so both improve together"). */
namespace rttyscore {
struct Setting { double baud; bool inv; bool oneStop; };
/** The standard speeds (45.45, 50, 75 baud) and shifts (170, 200, 425, 450, 850 Hz). */
const std::vector<double>& bauds();
const std::vector<double>& shifts();
/** ★★ b101 (Stuart 12-03): DWD DDH47 on 147.3 kHz LONGWAVE — 50 baud, 85 Hz shift, ITA2, 1.5 stop — the narrow shift
 *  RTTY AUTO also looks for. Not in shifts(): the skimmer works the amateur HF segments, where nothing sends 85 Hz and a
 *  45-baud signal's keying sidebands stand 70–100 Hz from its tones (they would pair as false "85 Hz" signals). */
constexpr double kNarrowShift = 85.0;
/** ★ …snapped from a measured spacing of 85 ± 18 Hz, not ± 12 %: at a modulation index of 1.7 (85 Hz / 50 Bd) the two
 *  spectral peaks stand INSIDE the tones, by an amount that depends on the text (measured 74–80 Hz on synthetic DDH47). */
constexpr double kNarrowTolHz = 18.0;
/** The twelve settings a full search tries — every speed × 1.5 or 1 stop bit × normal or reverse, in RttyAuto's order. */
const std::vector<Setting>& all();
/** ★ The NEAREST standard shift within 12 % of a measured spacing (445 Hz measured is DWD's 450, not 425); 0 = none.
 *  `narrow` (RTTY AUTO): 85 Hz (kNarrowShift) is a standard shift too. */
double snapShift(double measuredHz, bool narrow = false);
/** A candidate's score for a stretch: frames that passed the start/stop check, less three for each that failed. */
inline double frameScore(double good, double bad) { return good - 3.0 * bad; }
/** ★ THE WINNER RULE: the best score, at least `minScore`, and at least `margin` ahead of every candidate with a
 *  DIFFERENT speed or polarity (a 1-stop decoder that waits for each start bit reads a 1.5-stop signal too, so the two
 *  stop lengths of the right speed tie — between them the higher score wins). Returns its index, or -1. */
int pickWinner(const Setting* s, const double* score, int n, double minScore = 12, double margin = 6);
/** ★★ V12 2026-11-30 SYNCHRONOUS FSK (Stuart, 850 Hz / 50 Bd on 2.065 MHz: "ive tried to read this signal for years and
 *  never understood why i couldnt until now"). From the run lengths (samples) of the hard tone decisions: the bit is the
 *  shortest common run, snapped to a standard speed; asynchronous ITA2 with 1.5 stop bits leaves runs HALF a bit off a
 *  whole number (≈ 25 % of them, measured), a synchronous stream none (≈ 1 %). `sync` = whole-bit fit ≥ 85 %, half-bit
 *  runs ≤ 4 %, tones 35–65 % each. (1-stop async also has no half bits — RttyAuto asks only when every framing, 1-stop
 *  included, has failed to lock.) */
struct SyncVerdict { bool sync = false; double baud = 0, bitSec = 0, whole = 0, half = 0, balance = 0; int runs = 0; };
SyncVerdict syncVerdict(const int* runs, const bool* upper, int n, int sampleRate);

/** "45" / "50" / "75" — how a speed is written to a person. */
const char* baudWord(double baud);
}

/** ★★ b101 MANUAL RTTY FINDS ITS TONES (Stuart 12-03: DDH47 on 147.3 kHz, dial 146.0 USB, SHIFT 85 / BAUD 50 / 1.5 /
 *  INVERTED → garbage). Both clients send the manual decoder a fixed centre_frequency of 1000 Hz and there is no centre
 *  control, so tones anywhere else — DDH47's sit at ≈ 1257 / 1343 Hz on that dial — were never read: an 85 Hz pair 300 Hz
 *  off the filters is invisible to them. This finds the pair the listener's OWN shift describes in the audio spectrum
 *  (8192-point FFT twice a second, ~2 s of smoothing, the same measure RTTY AUTO uses) and says where its centre is;
 *  the decoder host retunes the manual decoder there. The listener's shift, speed, framing and polarity are never
 *  changed. No clear pair (both tones ≥ ~15 dB over the noise, within 15 dB of each other, spaced the shift ± max(18 Hz,
 *  12 %)) → no answer, and the decoder stays where it is (1000 Hz, as before). */
class RttyCentre {
public:
    RttyCentre(int sampleRate, double shiftHz);
    /** Feeds audio; returns a centre (Hz) when one is measured and has held for two looks (~1 s) — else 0. */
    double process(const int16_t* samples, int count);
    /** The last steady centre found (0 = none yet). */
    double centre() const { return held_; }
private:
    static constexpr int kN = 8192;
    int sr_; double shift_;
    std::vector<float> ring_; int ringPos_ = 0, since_ = 0, frames_ = 0;
    std::vector<double> psd_;
    double last_ = 0, held_ = 0;
    double look_();
};

class RttyAuto {
public:
    explicit RttyAuto(int sampleRate);
    void process(const int16_t* samples, int count);
    std::function<void(char32_t)> onChar;
    std::function<void(int)>      onState;
    /** ★★ TUNING GUIDE (Stuart, 2026-10-04: "something like < 100Hz or 500Hz >"): how far the tones should move IN AUDIO
     *  PITCH (+ = higher) to sit comfortably in the passband, rounded to 100 Hz; 0 = fine (clears it). Sent only when
     *  it changes. The client turns it into a dial direction from its mode (USB: lower the dial to raise the pitch). */
    std::function<void(int)>      onTuneHint;
    /** ★★ b101 WHAT AUTO IS DOING, FOR THE LISTENER (Stuart 12-03: DDH47 took 30 s to lock and the box sat blank — "a
     *  status in the box saying that its searching for tones and tones found at xxxKHz and xxxKHz"). Display only: the
     *  search is unchanged. `phase` 0 = no tone pair heard (searching), 1 = a pair heard, the speed not yet chosen,
     *  2 = locked (a winner decoding cleanly). Tones in AUDIO Hz (lo < hi; 0 while searching); baud / polarity / stop
     *  only when locked. Called at most once a second, and only when something a person would see has changed. */
    struct ToneReport { int phase = 0; double loHz = 0, hiHz = 0, shiftHz = 0, baud = 0; bool inv = false, oneStop = false; };
    std::function<void(const ToneReport&)> onTones;
    // Health, as FskDecoder's (the admin page): the WINNER's, or the first candidate's while searching.
    unsigned long resyncs() const;
    double        audioLevel() const;
    double        audioThreshold() const;
    int           stateNow() const;
    /** What it settled on, for tests and logs ("" while searching). */
    std::string   chosen() const { return chosenText_; }

private:
    struct Cand {
        std::unique_ptr<FskDecoder> d; double baud; bool inv; bool oneStop = false;
        std::string pending;                       // text decoded before the choice (replayed to the winner)
        unsigned long lastGood = 0, lastBad = 0;
        double score = 0;                          // recent good − 3 × bad, decayed
    };
    void spectrumStep_();
    void startCandidates_(double centre, double shift);
    void evaluate_();
    void say_(const std::string& s);

    int sr_;
    // spectrum
    static constexpr int kN = 8192;               // 5.9 Hz bins at 48 kHz
    std::vector<float> ring_;                      // last kN samples
    int ringPos_ = 0, sinceFft_ = 0;
    std::vector<double> psd_;                      // smoothed power, bins 0..kN/2
    int psdFrames_ = 0;
    double centre_ = 0, shift_ = 0;                // what the candidates were started with (0 = none)
    double lastCentre_ = 0, lastShift_ = 0;        // ★ the tones as last measured — a look-again starts there (AFC)
    // candidates
    std::vector<Cand> cands_;
    int winner_ = -1;
    long samplesSinceEval_ = 0, searchSamples_ = 0, badWinnerSec_ = 0;
    std::string chosenText_;
    int lastState_ = -1;
    int lastHint_ = 0, hintVotes_ = 0, pendingHint_ = 0;
    // ★★ 11-30 the synchronous-FSK check (rttyscore::syncVerdict): two tone mixers on the found pair, hard decisions,
    //    run lengths (bounded), asked once a second after kSyncAfterSec with nothing locked; said once per tone pair
    static constexpr int kSyncRuns = 4096, kSyncAfterSec = 20;
    double syPhLo_ = 0, syPhHi_ = 0, syLo_ = 0, syHi_ = 0;          // phases, and the two tones' smoothed levels
    double syReLo_ = 0, syImLo_ = 0, syReHi_ = 0, syImHi_ = 0;
    int sySign_ = 0, syRun_ = 0, syN_ = 0, syPos_ = 0, sySec_ = 0;
    bool sySaid_ = false;
    int syRuns_[kSyncRuns] = {}; bool syUp_[kSyncRuns] = {};
    void syncFeed_(const int16_t* s, int count);
    void syncCheck_();
    void hint_(int audioHz);
    // ★★ b101 the listener's tone status (onTones): spectrum looks since a tone PAIR was last seen, and what was last said
    int pairMiss_ = 1000;
    ToneReport lastTones_; bool tonesSaid_ = false;
    void reportTones_();
};

} // namespace vibe
