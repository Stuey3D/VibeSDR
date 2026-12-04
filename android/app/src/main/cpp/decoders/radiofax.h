// radiofax.h — VibeSDR's radiofacsimile (WEFAX) receiver: an FM subcarrier in an SSB passband in, picture lines out.
//
// Written for VibeSDR from the published standards, clean-room (docs/v12/CLEAN-WEFAX-SSTV.md, 2026-12-02):
//   · WMO Manual on the Global Telecommunication System (WMO-No. 386), its radio-facsimile attachment, and the
//     NWS "Worldwide Marine Radiofacsimile Broadcast Schedules" technical notes: a frequency-modulated subcarrier,
//     black 1500 Hz and white 2300 Hz (1900 ± 400 Hz); 60 / 90 / 120 / 240 lines a minute; index of cooperation
//     (IOC) 576 or 288, so a line of π·IOC pixels (1809 at IOC 576); a START signal that alternates black and white
//     at 300 Hz (IOC 576) or 675 Hz (IOC 288) for 5–10 s; PHASING — black lines carrying a white pulse 5 % of a
//     line wide — for ~30 s; the picture; a STOP signal alternating at 450 Hz for ~5 s, then black.
//   · Station practice from the NWS, DWD and JMA radiofax schedules (docs/v12/WEFAX-STATIONS.md).
// No other decoder's source was read in writing it. Every number below is either from those texts or was
// measured on this decoder (tools/wefax-bench, vibeserver/test-wefax-phasing.cpp, test-wefax-demod.cpp).
//
// THE SIGNAL PATH (radiofax.cpp has the detail):
//   int16 audio → a complex band-pass round the carrier (a Kaiser-windowed low-pass shifted up to 1900 Hz),
//   evaluated only at every D-th sample (≈ 12 kHz out) → the instantaneous frequency (the phase step between
//   successive outputs, a 4-wide atan2) → grey 0 … 1 → each pixel the AVERAGE of the grey over exactly its own
//   slice of the line (an integrate-and-dump at a fractional pixel clock) → a raw line every 60/lpm seconds.
//   Every raw line is then READ: its start/stop tone levels (a windowed projection at 300 / 675 / 450 Hz), whether
//   it is a phasing line and where its pulse sits, and whether it continues the line above (a chart) or not (noise).
//   A small state machine turns those readings into START / STOP / phase reports and decides which lines are drawn
//   and where each drawn line begins (the phasing pulse's position).
//
// THE CONTRACT the callers rely on (vibe_decoder_host.h, vibe_bgdecode.h's gallery tap, the clients):
//   onLine(n, w, px)  a picture line, n from 0 at each START, w = width(), grey 0 black … 255 white;
//   onStart()         a new picture (0x02): start tone, phasing heard without one, or a chart out of the noise;
//   onStop()          the stop tone (0x03);
//   onPhase(p)        what is arriving, on change: 0 standing by · 1 start tone · 2 phasing · 3 receiving · 4 stop tone
//                     · 5 faded — waiting (a background chart paused, below);
//   onDiag(text)      why (into the server log and the client's decision log) — a few lines a chart.
//   autoStart: draw nothing until a picture begins (a background VFO). Off: free-run, draw whatever is on the dial.
//   autoStop:  stop drawing on the stop tone until the next picture begins. Off: the stop is reported, drawing goes on.
//
// ★★★ b101 A CHART ENDS WHERE THE STATION SAYS, AND A FADE IS NOT AN END (Stuart 12-04: Northwood 8040 14:12 saved TWO charts as
//     one; "3 minutes of noise is far too long as Northwood transmits 1 minute after the other"; "if we rely on the tones we
//     will lose our DX ones"). Like a recorder on a ship's bridge, the decoder listens for the start tone, the stop tone and
//     phasing at ALL times — a start tone or a phasing run heard while a chart is in progress ends that chart there and
//     begins the next — but never REQUIRES them: a chart joined part-way, or a DX chart whose tones are lost in the noise, is
//     drawn as before. A background chart that goes to noise for kPauseSec is PAUSED (phase 5, "faded — waiting"):
//     · SOFT, while the noise has lasted under kNoiseEnd lines: the lines are still read and KEPT (not shown) — a faint DX
//       chart that comes and goes loses nothing: when it holds again, or the chart ends, every kept line is drawn, exactly
//       as before the pause existed;
//     · HARD, past kNoiseEnd (where the chart used to END): the kept lines up to its last picture are drawn, the static
//       after them dropped; if the picture comes back within the chart's expected length it RESUMES on the row its time
//       says (lines are time-locked: the faded rows plain grey, kFadeGrey) — one chart with a gap, not strips.
//     A start or stop tone, phasing (a lower bar while paused — nothing is being drawn for picture content to fake it) or
//     a dark band (the station's black after a stop tone, or phasing, under interference) ends a paused chart; so does
//     its expected length passing with no return.
#pragma once

#include <complex>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "radiofax_blank.h"

namespace vibe {

class WefaxDecoder {
public:
    struct Config {
        int    lpm        = 120;     // lines a minute: 60, 90, 100, 120, 180 or 240 (anything else → 120)
        int    imageWidth = 1809;    // pixels a line (π × IOC; 1809 = IOC 576), clamped to 64 … 4096
        double carrier    = 1900.0;  // Hz, the centre of black … white
        double deviation  = 400.0;   // Hz, carrier − deviation = black, carrier + deviation = white
        int    bandwidth  = 1;       // the band-pass: 0 narrow, 1 middle, 2 wide
        bool   usePhasing = true;    // align the picture on its phasing pulse
        bool   autoStart  = false;   // draw only once a picture has begun (background)
        bool   autoStop   = false;   // stop drawing on the stop tone (background)
    };
    /** What the decoder heard since the last takeStats() — the background VFO's hourly log line. */
    struct Stats {
        uint64_t samples = 0;        // audio samples read
        double   sumSq = 0;          // Σ (sample / 32768)²
        double   peak = 0;           // largest |sample| (int16 units)
        uint64_t lines = 0;          // raw lines read
        int      bestStartHits = 0;  // most start-tone lines in any kToneWindow()
        double   bestStartLevel = 0; // strongest start-tone line (0 … 10; a tone line reads over kToneLevel())
        int      bestStopHits = 0;   // most stop-tone lines in any kToneWindow()
        int      bestLookAgree = 0;  // most phasing lines agreeing in any kLookWindow()
        int      starts = 0;         // pictures begun
        int      stops = 0;          // stop tones
        int      phasedUsed = 0;     // phasing verdicts: used …
        int      phasedRejected = 0; // … and rejected
        int      noiseStarts = 0;    // ★★ b101 pictures begun with no start tone or phasing (a chart out of the noise) …
        int      abandoned = 0;      // ★★ … and of those, dropped in their first minute as static (kProbation)
        uint64_t ctlLines = 0;       // ★★★ b101 lines also read on the uncancelled copy (processControl) …
        uint64_t ctlSaved = 0;       // … and of those, lines whose start / stop tone or phasing only that copy heard
    };

    static constexpr int    kToneWindow() { return 10; }   // lines in the start/stop tone window …
    static constexpr int    kToneHits()   { return 7; }    // … tone lines in it that make a start / a stop
    static constexpr int    kLookWindow() { return 20; }   // lines in the toneless-phasing window …
    static constexpr int    kLookHits()   { return 12; }   // … agreeing phasing lines in it that start a picture
    static constexpr double kToneLevel()  { return 1.5; }  // a line whose tone level reads over this is a tone line

    explicit WefaxDecoder(int sampleRate);
    WefaxDecoder(int sampleRate, const Config& cfg);
    ~WefaxDecoder();
    WefaxDecoder(const WefaxDecoder&) = delete;
    WefaxDecoder& operator=(const WefaxDecoder&) = delete;

    /** Mono audio at the constructor's rate, any block size. */
    void process(const int16_t* pcm, int n);

    /** ★★★ b101 THE CONTROL SIGNALS ARE READ BEFORE THE RADAR CANCELLER (Northwood GYA 8040 12-04 14:12: two charts saved as
     *  one ×2743 — the periodic canceller, engaged correctly on a real 40 Hz OTH radar and held ≥ 60 s, ran over the chart
     *  boundary, and the start tone (300 Hz), the stop tone (450 Hz) and the phasing — periodic themselves — were partly
     *  taken off with the radar; offline an engaged canceller with real 40 Hz radar erased an 8-line start tone). The
     *  canceller cleans the PICTURE, never the control signals: while it takes something off, the host also hands over the
     *  SAME instants UNCANCELLED (PeriodicCanceller::processRaw) as analytic audio at kCtlRate — a tone heard at audio a at
     *  +a Hz (vibe_hf_iq.h HfIqFront's form, the sideband already applied), so no second SSB receiver is needed. Here it
     *  goes through its own small band-pass (49 taps at 12 kS/s) and discriminator, sample for sample beside the picture's
     *  (kCtlRate is the picture's own decimated rate at 48 kS/s), and each raw line is read on BOTH copies: the start / stop
     *  tone levels are the stronger of the two, and a phasing line is one on either (its pulse placed on the picture's own
     *  line where that shows it). Picture lines, the chart / noise verdicts and everything drawn still come from process().
     *  `leadSamples`: how far (at kCtlRate) the host's picture audio lags this stream — the audio chain's group delay
     *  (TapAudio, RxPipeline) — taken at the start of each run of control blocks. Call before process() for the same block.
     *  controlOff(): the canceller is standing by (or a gap) — the control stream ends; resumed by the next processControl.
     *  Never fed (a listener with no radar, every caller but the canceller's): nothing changes, bit for bit. */
    static constexpr int kCtlRate = 12000;
    void processControl(const std::complex<float>* z, int n, int leadSamples = 0);
    void controlOff();
    bool controlOn() const { return ctlOn_; }

    int width() const { return W_; }
    int lpm() const { return lpm_; }
    /** The stats so far, and start counting afresh. */
    Stats takeStats();

    std::function<void(uint32_t line, uint32_t width, const uint8_t* px)> onLine;
    std::function<void()> onStart;
    std::function<void()> onStop;
    /** ★★★ b101 A PICTURE OVER WITHOUT ITS STOP TONE (12-04, Wiluna 7533.1 on the RX888: a background chart held open for 6 h
     *  20 min — the noise rule ended it inside the decoder, but nothing told the gallery, so it stayed open, its capture
     *  window running on to the next restart). Fired when a background chart goes back to noise (kNoiseEnd), when one out of
     *  the noise is abandoned, and by endPicture(). The host sends it on as 0x06; the gallery saves what was drawn, PARTIAL. */
    std::function<void()> onEnd;
    /** ★★★ b101 End the picture in progress NOW (the host's watchdog: no lines for a while — the audio stopped, the VFO was
     *  paused — or the longest a chart can be): `why` into the log, onEnd, and back to waiting for a start (background) or
     *  on drawing (a listener's free run — the next line begins the gallery's next picture). Nothing in progress: nothing. */
    void endPicture(const std::string& why);
    /** A picture in progress (started, not yet ended by a stop tone, noise or endPicture). */
    bool inPicture() const { return inPicture_; }
    /** ★★★ b101 a background chart PAUSED on a fade (nothing drawn; it resumes if the picture returns). The host's no-line
     *  watchdog then judges by the audio still arriving, not by lines drawn. */
    bool paused() const { return paused_; }
    /** ★★★ b101 the pause / resume rules (named for the tests and the notes). */
    static constexpr double kPauseSec() { return 30.0; }          // sustained noise this long pauses a background chart
    static constexpr double kResumeMarkedMin() { return 12.0; }   // a chart begun on its start tone / phasing may resume up to
                                                                  // this long after its first line (typical charts: 10–12 min)…
    static constexpr double kResumeJoinedMin() { return 15.0; }   // …one joined part-way (its top unknown) up to this long
    static constexpr int    kPauseStartHits() { return 3; }       // while paused: start-tone lines in kToneWindow() that end it
    static constexpr int    kPausePhasingAgree() { return 4; }    // while paused: phasing lines agreeing in kLookWindow() that end it
    static constexpr uint8_t kFadeGrey() { return 200; }          // a faded row of a resumed chart
    static constexpr int    kNoiseEndLines() { return 360; }      // lines of noise that make a pause HARD (where a chart used to end)
    static constexpr int    kPauseKeepMax() { return 720; }       // a soft pause keeps at most this many lines before drawing them
    static constexpr double kDarkMean() { return 0.28; }          // a line this dark (mean grey) after a chart has gone to noise …
    static constexpr int    kDarkHits() { return 10; }            // … this many of the last 12: the station's black / phasing band
    std::function<void(int phase)> onPhase;
    std::function<void(const std::string&)> onDiag;

private:
    // ── what one raw line was read as ──
    struct LineInfo {
        float startLvl = 0, stopLvl = 0;   // 0 … 10
        bool  startTone = false, stopTone = false;
        bool  phasing = false;             // a phasing line …
        float pulse = -1;                  // … with its pulse centre here (fraction of the line), else −1
        bool  flat = true;                 // too little contrast to say chart or noise
        bool  chart = false;               // continues the line above (vertical structure)
        bool  paper = false;               // mostly white — a chart's paper (or the steady white after phasing)
        bool  ioc288 = false;              // the start tone was at 675 Hz
        float mean = 0;                    // the line's mean grey
        // ★★ b101 (Stuart 12-03 "figure out why the decoder is triggering on static"): how much of the line-to-line
        //    likeness is the CHART's. corr = the best Pearson correlation with the line above at a shift of ≤ 1 bin
        //    (bins, or pixels at ≤ 2 px); psr = the bins' correlation at ≤ 1 bin MINUS the best at any other shift
        //    (4 … NB−4 bins round the line). A chart's strokes continue straight down: one peak, psr > 0. A pattern
        //    that repeats ALONG the line (radar bars 20 or 25 a line, the wavy texture of a carrier or heterodyne)
        //    correlates as well at its period as at 0: psr ≤ 0. White noise: psr ≈ −0.12 (the best of ~190 chance
        //    correlations is ~0.19). Measured: docs/v12/CLEAN-WEFAX-SSTV.md, "Why static became charts".
        float corr = -1, psr = -1;
        bool  psrOk = false;               // the bins had the contrast to measure psr
        float phRest = 1, phLift = 0, phFlank = 1;   // the phasing reading: the rest's grey, the pulse above it, its flanks above it
    };
    enum class St { Free, Wait, Tone, Phasing, Image };

    void demodBlock_();
    void pixel_(float g);
    void rawLine_();
    void readLine_(const float* g, LineInfo& li, const LineInfo* ctl = nullptr);
    void toneLevels_(const float* g, float mean, float lvl[3]);      // the tone projections (300 / 675 / 450 Hz)
    void binsOf_(const float* g, std::vector<float>& bins) const;    // NB_ means across the line
    void phasingOf_(const float* g, const std::vector<float>& bins, LineInfo& li) const;   // a phasing line? its pulse
    float pulseNear_(const float* g, const std::vector<float>& bins, float near) const;   // ★★★ b101 the picture's pulse by `near`
    void readControl_(LineInfo& li);                                 // ★★★ b101 the uncancelled copy's line: tones + phasing
    void step_(uint64_t k, const LineInfo& li);
    void beginPicture_();
    void emitUpTo_(uint64_t lastRaw);
    void emit_(uint64_t raw);
    void emitFade_();                                 // ★★★ b101 one faded row (kFadeGrey) of a resumed chart
    void flushKept_(size_t rows);                     // ★★★ b101 draw the first `rows` kept lines of a soft pause (phases as they held)
    void dropKept_();
    void endBackground_(const std::string& why);      // ★★★ b101 a background chart over without its stop tone: onEnd, Wait
    void setPhase_(int p);
    void diag_(const std::string& s) { if (onDiag) onDiag(s); }
    void lookPush_(int v);
    int  lookCount_() const;
    int  phasingAgree_(const std::vector<float>& pos, float& centre) const;
    bool finishPhasing_(uint64_t k, uint64_t imageFrom, const char* why);
    uint8_t* row_(uint64_t raw) { return ring_.data() + (size_t)(raw % kRing) * (size_t)W_; }
    LineInfo& infoAt_(uint64_t raw) { return info_.at((size_t)(raw % kRing)); }

    static constexpr int kRing = 48;     // raw lines kept (backfill + the phasing seam)

    // configuration
    int fs_, lpm_, W_, D_, K_, NB_;
    double carrier_, dev_;
    bool usePhasing_, autoStart_, autoStop_;

    // the band-pass + discriminator
    std::vector<float> taps_;            // K_ complex taps, interleaved, time-reversed (newest sample last)
    std::vector<float> in_;              // audio history + new samples (float)
    size_t inHead_ = 0;                  // first sample still needed
    std::vector<float> zbuf_;            // one block's complex outputs, interleaved, [0] = the previous block's last
    std::vector<float> fbuf_;            // one block's phase steps
    float gScale_ = 0, gOffset_ = 0;     // phase step → grey

    // the pixel clock
    double sppNum_ = 0;                  // decimated samples per line
    uint64_t dsamp_ = 0;                 // decimated samples consumed
    uint64_t pixel_n_ = 0;               // pixels completed (global)
    double pxEnd_ = 0;                   // where the current pixel ends (decimated samples, global)
    double acc_ = 0;                     // Σ grey × time in the current pixel
    std::vector<float> line_;            // the raw line being built (grey 0 … 1)
    int linePos_ = 0;

    // line reading
    std::vector<float> win_, ones_, cosT_[3], sinT_[3], bins_, prevBins_, work_, cur_, prevC_;
    std::vector<float> colEma_, colVar_;
    std::vector<uint8_t> stripe_;
    float prevBinStdL_ = 0;   // ★★★ b101 each bin's long-run level (a persistent stripe) — taken out before the likeness
    std::vector<float> cbins_, pbins2_;    // ★★ b101 this line's bins less their mean; the line above's, twice over (circular shifts)
    bool prevSays_ = false;                // the line above had something to compare with
    float prevBinStd_ = 0, prevPn_ = 0;

    // raw line history
    std::vector<uint8_t> ring_;
    std::vector<LineInfo> info_;
    uint64_t rawLines_ = 0;              // raw lines completed (the next raw line's index)

    // state
    St st_ = St::Free;
    int phase_ = -1;
    uint16_t startBits_ = 0, stopBits_ = 0;     // the last kToneWindow() lines, bit 0 = newest
    bool startArmed_ = true, stopArmed_ = true;
    int  stopShow_ = 0;                          // lines left to show "stop tone"
    std::vector<int8_t> look_;                   // chart (1) / noise (0) for the last non-flat lines, newest last
    bool lookOn_ = false;
    std::vector<float> phWin_;                   // pulse position (or −1) for the last kLookWindow() lines
    int  toneQuiet_ = 0;                         // non-tone lines since the start tone
    uint64_t toneAt_ = 0;                        // the line the start tone fired on
    uint64_t phFrom_ = 0, phLast_ = 0;           // the phasing period's first line, its last phasing line
    bool phAny_ = false;
    std::vector<float> phPos_;                   // pulse positions in the phasing period
    int  chartRun_ = 0;                          // chart lines in a row (ends the phasing period)
    bool postStop_ = false;                      // free-running after a stop tone: a chart may begin a picture
    bool inPicture_ = false;
    int  picOther_ = 0;                          // non-phasing lines drawn in this picture
    int  noiseRun_ = 0;                          // lines read as noise in a row (background: ends a false start)
    std::vector<float> psrWin_;                  // ★★ b101 psr of the last kLookLen measurable lines, newest last
    bool fromNoise_ = false;                     // ★★ b101 this picture began out of the noise (no start tone, no phasing)
    int  picChart_ = 0;                          //   …and this many of its lines have read as chart (its probation)
    float psrMean_() const;                      //   mean of psrWin_ (−1 when it holds fewer than kLookMin)
    bool holding_() const;                       //   the picture is still there: lookOn_, or a faint chart's psr
    int  shift_ = 0;                             // where a drawn line begins in the raw line (pixels)
    uint64_t nextEmit_ = 0;                      // the next raw line to draw
    uint32_t outLine_ = 0;                       // the next picture line number
    std::vector<uint8_t> out_;
    wefaxblank::Tail blank_;                     // ★★★ b101 background: the drawn rows, for a blank tail (radiofax_blank.h)
    bool paused_ = false;                        // ★★★ b101 background: the chart faded — paused, nothing shown
    bool pauseHard_ = false;                     //   …past kNoiseEndLines: nothing kept either (a resume draws grey)
    uint64_t pauseRaw_ = 0;                      //   HARD: the first raw line not drawn
    std::vector<uint8_t> keep_, keepHold_;       //   SOFT: the lines kept (drawn rows), and whether the chart held on each
    uint32_t keepLine0_ = 0;                     //   …the picture line of the first
    uint64_t keepRaw0_ = 0;                      //   …and its raw line
    uint64_t picBase_ = 0;                       //   the raw line drawn as picture line 0 (lines are time-locked)
    uint16_t quietDark_ = 0;                     //   since the chart last held: dark lines (bit 0 the newest), the last 12
    bool darkBand_ = false;                      //   …and a dark band (kDarkHits of 12) seen since: a boundary, not a fade

    // ★★★ b101 the control stream (processControl): the uncancelled copy's band-pass, discriminator and line, kept in step
    //     with the picture's pixel clock sample for sample (a FIFO of greys at kCtlRate, NaN = none for that instant)
    bool ctlOk_ = false;                 // the decimated rate is kCtlRate (48 kS/s audio): control can be used
    bool ctlOn_ = false;
    int Kc_ = 0;                         // the control band-pass's taps (odd)
    std::vector<float> ctlTaps_;         // real low-pass, applied after mixing the carrier down
    std::vector<float> ctlI_, ctlQ_;     // mixed-down history + new
    size_t ctlHead_ = 0;
    std::complex<double> ctlRot_{1, 0}, ctlCur_{1, 0};
    std::vector<float> ctlZ_, ctlF_;     // outputs (interleaved, [0] the previous block's last) and their greys
    std::vector<float> ctlFifo_;
    size_t ctlFifoHead_ = 0;
    float ctlScale_ = 0;
    double ctlAcc_ = 0; int ctlAccN_ = 0;
    int lineSamp_ = 0, ctlValid_ = 0;    // decimated samples in the current line, and how many had a control grey
    std::vector<float> lineC_, ctlBins_;

    Stats stats_;
};

} // namespace vibe
