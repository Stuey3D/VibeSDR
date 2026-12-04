// radiofax.cpp — VibeSDR's radiofacsimile (WEFAX) receiver. See radiofax.h for the standards it is written from, the
// signal path and the contract; docs/v12/CLEAN-WEFAX-SSTV.md for the design notes, measurements and the clean-room
// statement. Written for VibeSDR, 2026-12-02.
#include "radiofax.h"
#include "radiofax_kernels.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace vibe {

namespace {

constexpr double kPi = 3.14159265358979323846;

/** Zeroth-order modified Bessel function of the first kind (power series) — for the Kaiser window. */
double besselI0(double x) {
    double s = 1.0, t = 1.0;
    for (int k = 1; k < 40; ++k) { t *= (x / (2.0 * k)) * (x / (2.0 * k)); s += t; if (t < 1e-12 * s) break; }
    return s;
}

int pop(uint16_t b) { int n = 0; while (b) { n += b & 1; b >>= 1; } return n; }

/** Circular distance between two fractions of a line. */
float cdist(float a, float b) { float d = std::fabs(a - b); d -= std::floor(d); return std::min(d, 1.0f - d); }

int sanitiseLpm(int l) { return (l == 60 || l == 90 || l == 100 || l == 120 || l == 180 || l == 240) ? l : 120; }

// ── line reading thresholds (grey 0 black … 1 white) ──
constexpr float kBright = 0.55f;                  // a bin this light is white (paper)
constexpr float kFlatStd = 0.04f;                 // bins this even …
constexpr float kFlatPx = 0.06f;                  // … and pixels this even say nothing about chart or noise
constexpr float kChartCorr = 0.30f;               // a line this like the one above continues it (a chart)
constexpr float kPhRest = 0.25f, kPhLift = 0.45f, kPhFlank = 0.12f;   // a phasing line: rest dark, pulse clear, narrow (0 dB SNR: rest ~0.13, lift ~0.7; a dark satellite picture: 0.38, 0.35)
constexpr float kAgree = 0.02f;                   // phasing pulses within ±2 % of a line agree
constexpr int   kLookLen = 16, kLookOn = 10, kLookOff = 4, kLookMin = 12;   // chart / noise verdict (lines)
// ★★★ b101 (12-04) the 360-line noise END (3 min at 120 LPM) is gone: a background chart gone to noise is PAUSED after
//     WefaxDecoder::kPauseSec() of it and resumes if the picture returns (radiofax.h, "A FADE IS NOT AN END")
constexpr int   kBackfill = 30;                   // at most this many lines drawn from before a chart was recognised
// ★★ b101 a chart OUT OF THE NOISE (no start tone, no phasing) must be lighter than this on the line that begins it. A
//    chart is paper with ink (a line's mean grey 0.5 … 0.95; a satellite picture's 0.3 … 0.6). Northwood 8040 at night
//    is a steady carrier at 1424 Hz — BELOW black — whose lines read ~0.0 grey with a wavy texture that continues from
//    line to line (corr ≈ 0.30): it began a "chart" every few hours and ran it to the 3000-line cap (Stuart 12-02).
constexpr float kOutOfNoiseMean = 0.15f;
// ★★★ b101 WHY STATIC BECAME CHARTS (Stuart 12-03: "we need to figure out why the decoder is triggering on static").
//    291 of the 292 static pages deleted from the galleries on 12-03 were PARTIAL and 286 were never marked by a start
//    tone or phasing: they were begun "out of the noise" (or "after the stop tone"), and the VFOs' hourly lines read
//    start tone 0 of 10, phasing 0 of 20. The line-to-line likeness that says "chart" (kChartCorr) was being made by
//    patterns that repeat ALONG the line: Boston's radar pulses (40 Hz = 20 bars a line, 31 % of its static lines read
//    as chart) and the wavy texture of a carrier or heterodyne (Northwood 8040: 25 %). A chart's strokes continue
//    straight down — its likeness peaks at shift 0 and nowhere else; a repeating pattern's peaks again at its period.
//    So a line continues the chart only if its likeness at shift 0 also stands above its likeness at every other shift
//    (psr ≥ kChartPsr). Measured (docs/v12/CLEAN-WEFAX-SSTV.md, "Why static became charts"): Boston radar static 0.31 →
//    0.03 of lines, 8040 0.25 → 0.00, real and synthetic charts unchanged (0 dB late join 0.87 → 0.86, −3 dB 0.22 → 0.21).
constexpr float kChartPsr = 0.05f;
constexpr float kPeriodicPsr = -0.15f;              // what a line of a repeating pattern counts as in the psr mean
constexpr float kStartPsr = 0.0f;                // out of the noise: the mean psr of the last kLookLen lines, at least
constexpr float kHoldPsr = -0.05f;                // a picture holds while its mean psr is at least this (a faint chart at
                                                  // −3 dB reads ~0.0, −6 dB −0.09; static −0.10 … −0.15)
constexpr int   kProbation = 120;                 // a chart out of the noise is on probation for its first minute: …
constexpr int   kProbationNoise = 20;             // … this many lines of noise in a row, and …
constexpr int   kProbationChart = 40;             // … fewer than this many chart lines since it began → abandoned

} // namespace

WefaxDecoder::WefaxDecoder(int sampleRate, const Config& c) {
    fs_ = sampleRate > 1000 ? sampleRate : 48000;
    lpm_ = sanitiseLpm(c.lpm);
    W_ = (c.imageWidth <= 0) ? 1809 : std::max(64, std::min(4096, c.imageWidth));
    carrier_ = (std::isfinite(c.carrier) && c.carrier >= 600 && c.carrier <= 3000) ? c.carrier : 1900.0;
    dev_ = (std::isfinite(c.deviation) && c.deviation >= 100 && c.deviation <= 1000) ? c.deviation : 400.0;
    usePhasing_ = c.usePhasing; autoStart_ = c.autoStart; autoStop_ = c.autoStop;
    const int bw = (c.bandwidth >= 0 && c.bandwidth <= 2) ? c.bandwidth : 1;

    // ── the band-pass: a Kaiser-windowed low-pass, shifted up to the carrier, run at every D-th sample ──
    // Its half-width = the deviation + a share of the picture's video bandwidth (half the pixel rate: 1809 Hz at 120 lpm,
    // IOC 576). The share was measured, not assumed (tools/wefax-bench/wefax_synth.py + wefax_score.py, NOAA charts
    // through SSB noise, docs/v12/CLEAN-WEFAX-SSTV.md): 0.20 → 760 Hz either side of the carrier. Wider keeps a clean
    // chart a little sharper (SSIM 0.961 → 0.969 at 0.30) but lets in noise the eye sees first (3 dB: finished SSIM
    // 0.64 → 0.53); narrower is quieter at 3 dB and softer everywhere else.
    D_ = std::max(1, (int)std::lround(fs_ / 12000.0));
    const double fsd = (double)fs_ / D_;
    const double video = (double)lpm_ / 60.0 * W_ / 2.0;               // Hz: half the pixel rate
    const double share[3] = { 0.10, 0.20, 0.35 };
    const double half = std::min(dev_ + share[bw] * video, 0.42 * fsd);
    K_ = std::max(16, (int)std::lround(0.004 * fs_)) | 1;                // ~4 ms, odd (a centre tap)
    const double beta = 6.5;                                            // Kaiser β: ~−65 dB side lobes
    std::vector<double> h((size_t)K_);
    double hs = 0;
    const double fc = half / fs_, mid = (K_ - 1) / 2.0, i0b = besselI0(beta);
    for (int n = 0; n < K_; ++n) {
        const double x = n - mid, r = x / mid;
        const double sinc = x == 0 ? 2 * fc : std::sin(2 * kPi * fc * x) / (kPi * x);
        h[(size_t)n] = sinc * besselI0(beta * std::sqrt(std::max(0.0, 1 - r * r))) / i0b;
        hs += h[(size_t)n];
    }
    taps_.assign((size_t)K_ * 2, 0.0f);
    const double w0 = 2 * kPi * carrier_ / fs_;
    for (int n = 0; n < K_; ++n) {                                      // c[n] = h[n]·e^{jω n}, stored newest-last
        const double v = h[(size_t)n] / hs;
        const size_t i = (size_t)(K_ - 1 - n);
        taps_[2 * i] = (float)(v * std::cos(w0 * n));
        taps_[2 * i + 1] = (float)(v * std::sin(w0 * n));
    }
    in_.assign((size_t)(K_ - 1), 0.0f);                                 // history: silence before the first sample
    inHead_ = 0;
    zbuf_.assign(2, 0.0f);
    // phase step (rad / output) → Hz → grey: f = step·fsd/2π; grey = (f − (carrier − dev)) / 2dev
    gScale_ = (float)(fsd / (2 * kPi) / (2 * dev_));
    gOffset_ = (float)(-(carrier_ - dev_) / (2 * dev_));

    // ── the pixel clock ──
    sppNum_ = fsd * 60.0 / lpm_;                                        // decimated samples a line
    pxEnd_ = sppNum_ / W_;
    line_.assign((size_t)W_, 0.0f);

    // ── line reading: the Hann window and the three tone projections (start 300 / 675 Hz, stop 450 Hz) ──
    win_.resize((size_t)W_);
    for (int j = 0; j < W_; ++j) win_[(size_t)j] = (float)(0.5 - 0.5 * std::cos(2 * kPi * (j + 0.5) / W_));
    const double tone[3] = { 300.0, 675.0, 450.0 };
    for (int t = 0; t < 3; ++t) {
        cosT_[t].resize((size_t)W_); sinT_[t].resize((size_t)W_);
        const double cyc = tone[t] * 60.0 / lpm_;                     // cycles a line
        for (int j = 0; j < W_; ++j) {
            const double a = 2 * kPi * cyc * j / W_;
            cosT_[t][(size_t)j] = (float)std::cos(a); sinT_[t][(size_t)j] = (float)std::sin(a);
        }
    }
    work_.resize((size_t)W_); cur_.assign((size_t)W_, 0.0f); prevC_.assign((size_t)W_, 0.0f); ones_.assign((size_t)W_, 1.0f);
    NB_ = std::max(16, std::min(200, W_ / 4));
    bins_.assign((size_t)NB_, 0.0f); prevBins_.assign((size_t)NB_, 0.0f); colEma_.assign((size_t)NB_, 0.0f); colVar_.assign((size_t)NB_, 0.0f); stripe_.assign((size_t)NB_, 0);
    cbins_.assign((size_t)NB_, 0.0f); pbins2_.assign((size_t)NB_ * 2, 0.0f);

    // ── ★★★ b101 the control stream's band-pass (processControl): the same Kaiser design at kCtlRate as a real low-pass,
    //    applied after the carrier is mixed down (the input is analytic — nothing to reject below 0 Hz). Same length in
    //    time as the picture's (~4 ms) and so the same group delay: the two streams stay in step. ──
    ctlOk_ = std::fabs(fsd - (double)kCtlRate) < 1e-6 * kCtlRate;
    if (ctlOk_) {
        Kc_ = std::max(16, (int)std::lround(0.004 * kCtlRate)) | 1;
        const double fcc = half / kCtlRate, midc = (Kc_ - 1) / 2.0;
        std::vector<double> hc((size_t)Kc_);
        double hcs = 0;
        for (int n = 0; n < Kc_; ++n) {
            const double x = n - midc, r = x / midc;
            const double sinc = x == 0 ? 2 * fcc : std::sin(2 * kPi * fcc * x) / (kPi * x);
            hc[(size_t)n] = sinc * besselI0(beta * std::sqrt(std::max(0.0, 1 - r * r))) / i0b;
            hcs += hc[(size_t)n];
        }
        ctlTaps_.resize((size_t)Kc_);
        for (int n = 0; n < Kc_; ++n) ctlTaps_[(size_t)(Kc_ - 1 - n)] = (float)(hc[(size_t)n] / hcs);
        ctlRot_ = std::polar(1.0, -2 * kPi * carrier_ / kCtlRate);
        ctlScale_ = (float)(kCtlRate / (2 * kPi) / (2 * dev_));     // phase step about the carrier → grey (+ ½)
        lineC_.assign((size_t)W_, 0.5f);
        ctlBins_.assign((size_t)NB_, 0.0f);
    }

    ring_.assign((size_t)kRing * (size_t)W_, 255);
    info_.assign((size_t)kRing, LineInfo());
    out_.resize((size_t)W_);
    st_ = autoStart_ ? St::Wait : St::Free;
}

WefaxDecoder::WefaxDecoder(int sampleRate) : WefaxDecoder(sampleRate, Config()) {}
WefaxDecoder::~WefaxDecoder() = default;

WefaxDecoder::Stats WefaxDecoder::takeStats() { Stats s = stats_; stats_ = Stats(); return s; }

// ── audio in ───────────────────────────────────────────────────────────────────────────────────────────────────────
void WefaxDecoder::process(const int16_t* pcm, int n) {
    if (!pcm || n <= 0) return;
    for (int i = 0; i < n; ++i) {
        const double a = std::abs((int)pcm[i]);
        if (a > stats_.peak) stats_.peak = a;
    }
    const size_t old = in_.size();
    in_.resize(old + (size_t)n);
    vibedsp::convI16ToF32(pcm, in_.data() + old, n, 1.0f / 32768.0f);
    stats_.samples += (uint64_t)n;
    stats_.sumSq += (double)vibedsp::dotReal(in_.data() + old, in_.data() + old, n);
    demodBlock_();
}

void WefaxDecoder::demodBlock_() {
    // every output needs K_ samples: the newest at inHead_ + K_ − 1
    const size_t avail = in_.size();
    size_t outs = 0;
    if (avail >= inHead_ + (size_t)K_) outs = (avail - inHead_ - (size_t)K_) / (size_t)D_ + 1;
    if (outs == 0) return;
    zbuf_.resize(2 + 2 * outs);
    for (size_t m = 0; m < outs; ++m) {
        const vibedsp::cf32 z = vibedsp::dotCplx(in_.data() + inHead_ + m * (size_t)D_, taps_.data(), K_);
        zbuf_[2 + 2 * m] = z.real(); zbuf_[3 + 2 * m] = z.imag();
    }
    inHead_ += outs * (size_t)D_;
    fbuf_.resize(outs);
    rfx::phaseSteps(zbuf_.data(), fbuf_.data(), (int)outs);
    // ★ a click (an FM threshold spike) is limited to a quarter of the black…white range beyond either end
    rfx::stepsToGrey(fbuf_.data(), fbuf_.data(), (int)outs, gScale_, gOffset_, -0.25f, 1.25f);
    zbuf_[0] = zbuf_[2 * outs]; zbuf_[1] = zbuf_[2 * outs + 1];
    zbuf_.resize(2);
    for (size_t m = 0; m < outs; ++m) pixel_(fbuf_[m]);
    // drop what no output needs any more
    if (inHead_ > 65536) { in_.erase(in_.begin(), in_.begin() + (std::ptrdiff_t)inHead_); inHead_ = 0; }
}

/** One decimated sample's grey, constant over [dsamp_, dsamp_ + 1): integrated into the pixels it overlaps. */
void WefaxDecoder::pixel_(float g) {
    const double t1 = (double)dsamp_ + 1.0;
    double cur = (double)dsamp_;
    const double pxLen = sppNum_ / W_;
    if (ctlOn_) {   // ★★★ b101 the uncancelled copy's grey for this same instant (a whole sample to the pixel it ends in)
        ++lineSamp_;
        if (ctlFifoHead_ < ctlFifo_.size()) {
            const float gc = ctlFifo_[ctlFifoHead_++];
            if (gc == gc) { ctlAcc_ += gc; ++ctlAccN_; ++ctlValid_; }
        }
    }
    while (pxEnd_ <= t1 + 1e-7) {
        acc_ += g * (pxEnd_ - cur);
        cur = pxEnd_;
        line_[(size_t)linePos_] = (float)(acc_ / pxLen);
        acc_ = 0;
        if (ctlOn_) {
            lineC_[(size_t)linePos_] = ctlAccN_ ? (float)(ctlAcc_ / ctlAccN_) : (linePos_ ? lineC_[(size_t)linePos_ - 1] : 0.5f);
            ctlAcc_ = 0; ctlAccN_ = 0;
        }
        ++pixel_n_;
        pxEnd_ = (double)(pixel_n_ + 1) * sppNum_ / W_;
        if (++linePos_ == W_) { linePos_ = 0; rawLine_(); }
    }
    acc_ += g * (t1 - cur);
    ++dsamp_;
}

// ── one raw line ───────────────────────────────────────────────────────────────────────────────────────────────────
void WefaxDecoder::rawLine_() {
    const uint64_t k = rawLines_++;
    ++stats_.lines;
    uint8_t* row = row_(k);
    for (int j = 0; j < W_; ++j) {
        const float g = line_[(size_t)j];
        row[j] = (uint8_t)(g <= 0 ? 0 : g >= 1 ? 255 : (int)(g * 255.0f + 0.5f));
    }
    LineInfo& li = infoAt_(k);
    li = LineInfo();
    // ★★★ b101 the uncancelled copy covered (nearly) the whole of this line: read its tones and phasing too
    LineInfo ctl;
    const bool useCtl = ctlOn_ && lineSamp_ >= (int)(0.9 * sppNum_) && ctlValid_ >= (int)(0.9 * lineSamp_);
    lineSamp_ = 0; ctlValid_ = 0;
    if (useCtl) readControl_(ctl);
    readLine_(line_.data(), li, useCtl ? &ctl : nullptr);
    step_(k, li);
}

// ── ★★★ b101 the control stream: the uncancelled copy, analytic audio at kCtlRate ────────────────────────────────────
void WefaxDecoder::processControl(const std::complex<float>* z, int n, int leadSamples) {
    if (!ctlOk_ || !z || n <= 0) return;
    if (!ctlOn_) {
        ctlOn_ = true;
        ctlI_.assign((size_t)(Kc_ - 1), 0.0f); ctlQ_.assign((size_t)(Kc_ - 1), 0.0f); ctlHead_ = 0;
        ctlCur_ = std::complex<double>(1, 0);
        ctlZ_.assign(2, 0.0f);
        ctlFifo_.clear(); ctlFifoHead_ = 0;
        // the picture's audio lags this stream by the host's audio chain: its first instants line up with control this late
        // (and the filter's own fill, Kc_ − 1 samples of nothing, is no reading either)
        ctlFifo_.assign((size_t)std::max(0, std::min(leadSamples, kCtlRate)), std::nanf(""));
        ctlAcc_ = 0; ctlAccN_ = 0; lineSamp_ = 0; ctlValid_ = 0;
    }
    const size_t old = ctlI_.size();
    ctlI_.resize(old + (size_t)n); ctlQ_.resize(old + (size_t)n);
    for (int i = 0; i < n; ++i) {   // the carrier mixed down to 0 Hz
        const std::complex<double> v = std::complex<double>(z[i]) * ctlCur_;
        ctlI_[old + (size_t)i] = (float)v.real(); ctlQ_[old + (size_t)i] = (float)v.imag();
        ctlCur_ *= ctlRot_;
    }
    ctlCur_ /= std::abs(ctlCur_);
    const size_t avail = ctlI_.size();
    if (avail < ctlHead_ + (size_t)Kc_) return;
    const size_t outs = avail - ctlHead_ - (size_t)Kc_ + 1;
    ctlZ_.resize(2 + 2 * outs);
    for (size_t m = 0; m < outs; ++m) {
        ctlZ_[2 + 2 * m] = vibedsp::dotReal(ctlI_.data() + ctlHead_ + m, ctlTaps_.data(), Kc_);
        ctlZ_[3 + 2 * m] = vibedsp::dotReal(ctlQ_.data() + ctlHead_ + m, ctlTaps_.data(), Kc_);
    }
    ctlHead_ += outs;
    ctlF_.resize(outs);
    rfx::phaseSteps(ctlZ_.data(), ctlF_.data(), (int)outs);
    rfx::stepsToGrey(ctlF_.data(), ctlF_.data(), (int)outs, ctlScale_, 0.5f, -0.25f, 1.25f);
    ctlZ_[0] = ctlZ_[2 * outs]; ctlZ_[1] = ctlZ_[2 * outs + 1];
    ctlZ_.resize(2);
    if (ctlFifoHead_ > 0 && ctlFifoHead_ >= ctlFifo_.size() / 2) {
        ctlFifo_.erase(ctlFifo_.begin(), ctlFifo_.begin() + (std::ptrdiff_t)ctlFifoHead_); ctlFifoHead_ = 0;
    }
    ctlFifo_.insert(ctlFifo_.end(), ctlF_.begin(), ctlF_.end());
    if (ctlHead_ > 16384) {
        ctlI_.erase(ctlI_.begin(), ctlI_.begin() + (std::ptrdiff_t)ctlHead_);
        ctlQ_.erase(ctlQ_.begin(), ctlQ_.begin() + (std::ptrdiff_t)ctlHead_);
        ctlHead_ = 0;
    }
    // more than 4 s ahead of the picture: the two streams are no longer in step (a caller's bug, or picture audio lost) —
    // start again rather than read the wrong instants
    if (ctlFifo_.size() - ctlFifoHead_ > (size_t)(4 * kCtlRate)) { controlOff(); diag_("control stream: out of step with the picture \xe2\x80\x94 restarted"); }
}

void WefaxDecoder::controlOff() {
    if (!ctlOn_) return;
    ctlOn_ = false;
    ctlFifo_.clear(); ctlFifo_.shrink_to_fit(); ctlFifoHead_ = 0;
    ctlI_.clear(); ctlI_.shrink_to_fit(); ctlQ_.clear(); ctlQ_.shrink_to_fit(); ctlHead_ = 0;
    ctlAcc_ = 0; ctlAccN_ = 0; lineSamp_ = 0; ctlValid_ = 0;
}

void WefaxDecoder::readControl_(LineInfo& li) {
    const float mean = rfx::sum(lineC_.data(), W_) / (float)W_;
    float lvl[3];
    toneLevels_(lineC_.data(), mean, lvl);
    li.ioc288 = lvl[1] > lvl[0];
    li.startLvl = std::max(lvl[0], lvl[1]);
    li.stopLvl = lvl[2];
    binsOf_(lineC_.data(), ctlBins_);
    phasingOf_(lineC_.data(), ctlBins_, li);
    li.mean = mean;
}

void WefaxDecoder::toneLevels_(const float* g, float mean, float lvl[3]) {
    rfx::centreWindow(g, win_.data(), mean, work_.data(), W_);
    const float e = vibedsp::dotReal(work_.data(), work_.data(), W_);
    lvl[0] = lvl[1] = lvl[2] = 0;
    // ★ a tone swings black to white: a line whose (windowed) spread is under ~0.08 grey carries none
    if (e > 0.0064f * 0.375f * (float)W_) {
        for (int t = 0; t < 3; ++t) {
            const float c = vibedsp::dotReal(work_.data(), cosT_[t].data(), W_);
            const float s = vibedsp::dotReal(work_.data(), sinT_[t].data(), W_);
            lvl[t] = 30.0f * (c * c + s * s) / ((float)W_ * e);
        }
    }
}

void WefaxDecoder::binsOf_(const float* g, std::vector<float>& bins) const {
    for (int b = 0; b < NB_; ++b) {
        const int a = (int)((int64_t)b * W_ / NB_), z = (int)((int64_t)(b + 1) * W_ / NB_);
        bins[(size_t)b] = rfx::sum(g + a, z - a) / (float)(z - a);
    }
}

/** ★★★ b101 A phasing line seen only on the uncancelled copy: its pulse is placed on the PICTURE's own line — the brightest
 *  pulse-wide window within ±3 % of the line of where the control copy put it (the two streams agree to well under that),
 *  its centroid as phasingOf_ takes it — so the picture is aligned on the picture. No pulse there at all: the control's. */
float WefaxDecoder::pulseNear_(const float* g, const std::vector<float>& bins, float near) const {
    const int P = std::max(2, (NB_ * 5 + 50) / 100);
    const int reach = std::max(1, (int)std::lround(0.03 * NB_));
    const int c0 = (int)std::lround(near * NB_);
    float tot = 0; for (float v : bins) tot += v;
    float best = -1; int at = 0;
    for (int d = -reach; d <= reach; ++d) {
        const int a = ((c0 + d - P / 2) % NB_ + NB_) % NB_;
        float w = 0; for (int i = 0; i < P; ++i) w += bins[(size_t)((a + i) % NB_)];
        if (w > best) { best = w; at = a; }
    }
    const float pulse = best / P, rest = (tot - best) / (NB_ - P);
    if (pulse - rest < 0.5f * kPhLift) return near;
    const float thr = 0.5f * (pulse + rest);
    const int a0 = (int)((int64_t)((at - P / 2 + NB_) % NB_) * W_ / NB_);
    const int n = (int)((int64_t)(2 * P) * W_ / NB_) + 1;
    double sw = 0, sx = 0;
    for (int i = 0; i < n; ++i) {
        const float w = std::max(0.0f, g[(a0 + i) % W_] - thr);
        sw += w; sx += w * (i + 0.5);
    }
    if (!(sw > 0)) return near;
    double c = (a0 + sx / sw) / W_;
    c -= std::floor(c);
    return (float)c;
}

void WefaxDecoder::readLine_(const float* g, LineInfo& li, const LineInfo* ctl) {
    // ── tones: the windowed line's energy at 300 / 675 / 450 Hz against all its (mean-removed) energy. A pure tone
    //    reads 10, a black/white square wave ~8, noise a few hundredths. ──
    const float mean = rfx::sum(g, W_) / (float)W_;
    float lvl[3];
    toneLevels_(g, mean, lvl);
    li.ioc288 = lvl[1] > lvl[0];
    li.startLvl = std::max(lvl[0], lvl[1]);
    li.stopLvl = lvl[2];

    // ── bins: NB_ means across the line ──
    binsOf_(g, bins_);
    float bm = 0; for (float v : bins_) bm += v; bm /= NB_;
    float bv = 0; for (float v : bins_) bv += (v - bm) * (v - bm);
    const float bstd = std::sqrt(bv / NB_);
    int bright = 0;
    for (float v : bins_) bright += v > kBright;
    li.flat = bstd < kFlatStd;
    li.paper = bright >= (NB_ * 2) / 5;

    phasingOf_(g, bins_, li);

    // ── ★★★ b101 the uncancelled copy (processControl): a tone is as strong as the stronger copy says, a phasing line is
    //    one on either. The canceller may weaken a control signal (they are periodic too), never invent one; the raw copy
    //    is what this decoder always read before the canceller existed. ──
    if (ctl) {
        ++stats_.ctlLines;
        const bool hadStart = li.startLvl >= (float)kToneLevel() && li.startLvl > li.stopLvl;
        const bool hadStop = li.stopLvl >= (float)kToneLevel() && li.stopLvl > li.startLvl;
        const bool hadPh = li.phasing;
        if (ctl->startLvl > li.startLvl) { li.startLvl = ctl->startLvl; li.ioc288 = ctl->ioc288; }
        li.stopLvl = std::max(li.stopLvl, ctl->stopLvl);
        static const bool dbgC = std::getenv("WEFAX_DEBUG") != nullptr;
        if (dbgC && ctl->phasing && li.phasing) {   // ★ the two copies' alignment (the hosts' leads), for the bench
            float d = ctl->pulse - li.pulse; d -= std::round(d);
            std::fprintf(stderr, "control pulse − picture pulse: %+.4f of a line (%+.1f ms)\n", d, d * 60000.0 / lpm_);
        }
        if (ctl->phasing && !li.phasing) { li.phasing = true; li.pulse = pulseNear_(g, bins_, ctl->pulse);
            if (dbgC) std::fprintf(stderr, "phasing on the control copy only: its pulse %.4f, placed at %.4f\n", ctl->pulse, li.pulse); }
        const bool st = li.startLvl >= (float)kToneLevel() && li.startLvl > li.stopLvl;
        const bool sp = li.stopLvl >= (float)kToneLevel() && li.stopLvl > li.startLvl;
        if ((st && !hadStart) || (sp && !hadStop) || (li.phasing && !hadPh)) ++stats_.ctlSaved;
    }
    li.startTone = li.startLvl >= (float)kToneLevel() && li.startLvl > li.stopLvl;
    li.stopTone = li.stopLvl >= (float)kToneLevel() && li.stopLvl > li.startLvl;
    li.mean = mean;

    // ★★★ b101 A LONE STRIPE IS NOT A CHART (Guangzhou XSQ 12629.25, 12-02, −3 dB: the margin bar, dark in every line, ran on
    //     down 1,200 lines of noise to the 3,000-line cap — a column dark in every line looks "like the line above" at shift
    //     0 and at no other, the very signature of a chart). Each bin's long-run level (≈ 60 lines) is taken out of this
    //     line before the likeness is judged, so structure that merely persists down the page (a margin bar, a dark band)
    //     counts for nothing, while a chart's strokes — which change from line to line — count as before. Bins are ~9 px:
    //     a thin meridian or grid line hardly moves its bin's level, and the pixels keep it.
    //     Only a LONE stripe: a bin is a stripe when its long-run level stands well off the line's mean AND it barely varies
    //     from line to line; and only when such bins are few (≤ 15 % of the line — a margin bar, a dark band). A chart whose
    //     content persists down the page has many: then nothing is taken out. The stripe's bins are left out of the likeness.
    float bvL = 0;
    {
        static constexpr float kStripeA = 1.0f / 60.0f;
        int nStripe = 0;
        for (int b = 0; b < NB_; ++b) {
            const float dev = bins_[(size_t)b] - bm, m = colEma_[(size_t)b];
            colEma_[(size_t)b] += kStripeA * (dev - m);
            colVar_[(size_t)b] += kStripeA * ((dev - m) * (dev - m) - colVar_[(size_t)b]);
            stripe_[(size_t)b] = std::fabs(m) > 0.15f && std::sqrt(colVar_[(size_t)b]) < 0.5f * std::fabs(m) && rawLines_ > 60;
            nStripe += stripe_[(size_t)b];
        }
        // …and ONE or two of them (a margin bar; never radar bars, 20 or 25 to a line — those the psr already reads as static)
        int clusters = 0; for (int b = 0; b < NB_; ++b) clusters += stripe_[(size_t)b] && !stripe_[(size_t)((b + NB_ - 1) % NB_)];
        const bool use = nStripe > 0 && nStripe * 100 <= NB_ * 15 && clusters <= 2;
        if (!use) std::fill(stripe_.begin(), stripe_.end(), (uint8_t)0);
        float sm = 0; int sn = 0;
        for (int b = 0; b < NB_; ++b) if (!stripe_[(size_t)b]) { sm += bins_[(size_t)b]; ++sn; }
        sm = sn ? sm / sn : bm;
        for (int b = 0; b < NB_; ++b) {
            if (stripe_[(size_t)b]) bins_[(size_t)b] = sm;                     // out of the likeness: the line's own level
            bvL += (bins_[(size_t)b] - bm) * (bins_[(size_t)b] - bm);
        }
    }
    // ── does it continue the line above? Pearson correlation with it, the best of a few small shifts, both of the
    //    bins (coarse strokes under heavy noise) and of the pixels (fine detail the bins average away) ──
    rfx::centreWindow(g, ones_.data(), mean, cur_.data(), W_);
    for (int b = 0; b < NB_; ++b) {   // …and the stripe's pixels likewise (centred: 0 says nothing)
        if (!stripe_[(size_t)b]) continue;
        const int a = (int)((int64_t)b * W_ / NB_), z = (int)((int64_t)(b + 1) * W_ / NB_);
        for (int x = a; x < z; ++x) cur_[(size_t)x] = 0.0f;
    }
    const float pn = vibedsp::dotReal(cur_.data(), cur_.data(), W_);
    const float pxStd = std::sqrt(pn / (float)W_);
    li.flat = bstd < kFlatStd && pxStd < kFlatPx;
    const bool special = li.startTone || li.stopTone || li.phasing;
    float best = -1;
    if (!li.flat && !special && prevSays_) {
        // (whether the bins can say is judged as before, with the stripe; the likeness itself without it, however little is
        //  left: a stripe over plain noise leaves noise, and noise reads psr ≈ −0.12, as it should)
        if (bstd >= kFlatStd && prevBinStd_ >= kFlatStd && prevBinStdL_ > 1e-4f && bvL > 1e-8f) {
            // ★★ b101 the correlation with the line above at EVERY circular shift of the bins (NB² multiply-adds, ~40 k a
            //    line): the best at ≤ 1 bin is the likeness, the best anywhere else (≥ 4 bins off) is what a pattern
            //    repeating along the line would also give — psr is the one less the other
            float pm = 0; for (float v : prevBins_) pm += v; pm /= NB_;
            for (int b = 0; b < NB_; ++b) {
                cbins_[(size_t)b] = bins_[(size_t)b] - bm;
                pbins2_[(size_t)b] = pbins2_[(size_t)(b + NB_)] = prevBins_[(size_t)b] - pm;
            }
            const float den = std::sqrt(bvL) * prevBinStdL_ * std::sqrt((float)NB_);
            float pk = -1, side = -1;
            for (int sh = 0; sh < NB_; ++sh) {
                const float r = vibedsp::dotReal(cbins_.data(), pbins2_.data() + sh, NB_) / den;
                if (sh <= 1 || sh >= NB_ - 1) pk = std::max(pk, r);
                else if (sh >= 4 && sh <= NB_ - 4) side = std::max(side, r);
            }
            best = std::max(best, pk);
            li.psr = pk - side; li.psrOk = true;
        }
        if (pn > 0 && prevPn_ > 0) {
            const float den = std::sqrt(pn * prevPn_);
            for (int sh = -2; sh <= 2; ++sh) {
                const int n = W_ - std::abs(sh);
                const float c = sh >= 0 ? vibedsp::dotReal(cur_.data() + sh, prevC_.data(), n)
                                        : vibedsp::dotReal(cur_.data(), prevC_.data() - sh, n);
                best = std::max(best, c / den);
            }
        }
        li.corr = best;
        // ★★ b101 a chart line continues the line above, and that likeness is the chart's: peaked at shift 0. Bins too
        //    even to measure psr (detail finer than a bin — rare on real charts: 0 of 1270 Northwood lines): the pixels'
        //    likeness alone, as before. Such lines never reach psrWin_, so on their own they cannot start a chart out
        //    of the noise (lookStart needs kLookMin measured lines) — only carry one begun on its start tone or phasing.
        li.chart = best >= kChartCorr && (!li.psrOk || li.psr >= kChartPsr);
    } else li.flat = true;                                          // nothing to compare with, or a tone / phasing
    static const bool dbg = std::getenv("WEFAX_DEBUG") != nullptr;   // ★ every line's reading, for the bench
    if (dbg)
        std::fprintf(stderr, "line %llu: start %.2f stop %.2f bstd %.3f pxstd %.3f corr %.2f rest %.2f lift %.2f flank %.2f psr %.2f mean %.2f%s%s%s%s\n", (unsigned long long)rawLines_ - 1,
                     li.startLvl, li.stopLvl, bstd, pxStd, best, li.phRest, li.phLift, li.phFlank, li.psrOk ? li.psr : -9.0f, mean, li.flat ? " flat" : "", li.chart ? " CHART" : "", li.phasing ? " PHASING" : "", li.paper ? " paper" : "");
    prevSays_ = !(bstd < kFlatStd && pxStd < kFlatPx) && !special;
    prevBins_.swap(bins_);
    prevBinStd_ = bstd;
    prevBinStdL_ = std::sqrt(bvL / NB_);   // ★★★ b101 the stripe-free bins' spread (what the next line's likeness divides by)
    prevC_.swap(cur_);
    prevPn_ = pn;
}

void WefaxDecoder::phasingOf_(const float* g, const std::vector<float>& bins, LineInfo& li) const {
    // ── a phasing line: dark but for one white pulse (5 % of the line sent). The brightest window of a pulse's width
    //    round the line (the seam is no matter) is the candidate; the line is a phasing line when that window stands
    //    well clear of the rest, the rest is dark, and the pulse is narrow (the windows either side are as dark as the
    //    rest). Window averages, not single bins: under heavy noise a bin misleads, 5 % of a line does not. ──
    const int P = std::max(2, (NB_ * 5 + 50) / 100);
    float tot = 0; for (float v : bins) tot += v;
    float win = 0; for (int b = 0; b < P; ++b) win += bins[(size_t)b];
    float best = win; int at = 0;
    for (int b = 1; b < NB_; ++b) {
        win += bins[(size_t)((b + P - 1) % NB_)] - bins[(size_t)(b - 1)];
        if (win > best) { best = win; at = b; }
    }
    const float pulse = best / P, rest = (tot - best) / (NB_ - P);
    float flank = 0;
    for (int d = 1; d <= P; ++d) flank += bins[(size_t)((at - d + NB_) % NB_)] + bins[(size_t)((at + P - 1 + d) % NB_)];
    flank /= 2 * P;
    li.phRest = rest; li.phLift = pulse - rest; li.phFlank = flank - rest;
    if (rest <= kPhRest && pulse - rest >= kPhLift && flank <= rest + kPhFlank) {
        // the centre to a fraction of a pixel: pixels above half-way between the rest and the pulse, weighted by
        // how far above, over the window and half a window either side (pixel j's centre is j + ½)
        const float thr = 0.5f * (pulse + rest);
        const int a0 = (int)((int64_t)((at - P / 2 + NB_) % NB_) * W_ / NB_);
        const int n = (int)((int64_t)(2 * P) * W_ / NB_) + 1;
        double sw = 0, sx = 0;
        for (int i = 0; i < n; ++i) {
            const float w = std::max(0.0f, g[(a0 + i) % W_] - thr);
            sw += w; sx += w * (i + 0.5);
        }
        if (sw > 0) {
            double c = (a0 + sx / sw) / W_;
            c -= std::floor(c);
            li.phasing = true; li.pulse = (float)c;
        }
    }
}

// ── the state machine ──────────────────────────────────────────────────────────────────────────────────────────────
void WefaxDecoder::setPhase_(int p) {
    if (p == phase_) return;
    phase_ = p;
    if (onPhase) onPhase(p);
}

void WefaxDecoder::lookPush_(int v) {
    look_.push_back((int8_t)v);
    if ((int)look_.size() > kLookLen) look_.erase(look_.begin());
    const int n = lookCount_();
    if (!lookOn_ && n >= kLookOn) lookOn_ = true;
    else if (lookOn_ && (int)look_.size() >= kLookMin && n <= kLookOff) lookOn_ = false;
}
int WefaxDecoder::lookCount_() const { int n = 0; for (int8_t v : look_) n += v; return n; }
float WefaxDecoder::psrMean_() const {
    if ((int)psrWin_.size() < kLookMin) return -1.0f;
    float s = 0; for (float v : psrWin_) s += v;
    return s / (float)psrWin_.size();
}
/** ★★ b101 the picture is still there: the chart verdict is on, or the line-to-line likeness is still the chart's on
 *  average (a faint chart whose lines seldom reach kChartCorr one by one, but whose psr stays near or above 0). */
bool WefaxDecoder::holding_() const { return lookOn_ || psrMean_() >= kHoldPsr; }

/** The most pulse positions within ±kAgree of one another (round the seam), and their centre. */
int WefaxDecoder::phasingAgree_(const std::vector<float>& pos, float& centre) const {
    int best = 0; centre = -1;
    for (float p : pos) {
        if (p < 0) continue;
        int n = 0; double sx = 0;
        for (float q : pos) {
            if (q < 0 || cdist(p, q) > kAgree) continue;
            double d = q - p; d -= std::round(d);                    // q relative to p, in (−½, ½]
            sx += d; ++n;
        }
        if (n > best) { best = n; double c = p + sx / n; c -= std::floor(c); centre = (float)c; }
    }
    return best;
}

void WefaxDecoder::beginPicture_() {
    if (paused_ && !pauseHard_) flushKept_(keepHold_.size());   // ★★★ b101 the faded chart's kept lines are its own: drawn first
    ++stats_.starts;
    inPicture_ = true; postStop_ = false; fromNoise_ = false; picChart_ = 0;
    outLine_ = 0; picOther_ = 0; noiseRun_ = 0; paused_ = false; pauseHard_ = false; quietDark_ = 0; darkBand_ = false; dropKept_();
    picBase_ = rawLines_ ? rawLines_ - 1 : 0;   // ★★★ b101 (until its first line is drawn: emit_ sets it)
    look_.clear(); lookOn_ = true;
    blank_.reset();
    if (onStart) onStart();
}

void WefaxDecoder::emit_(uint64_t raw) {
    const uint8_t* a = row_(raw);
    if (shift_ == 0) std::memcpy(out_.data(), a, (size_t)W_);
    else {
        const uint8_t* b = row_(raw + 1);
        std::memcpy(out_.data(), a + shift_, (size_t)(W_ - shift_));
        std::memcpy(out_.data() + (W_ - shift_), b, (size_t)shift_);
    }
    picBase_ = raw - outLine_;   // ★★★ b101 (drawn lines run on with the raw lines: one line a line period)
    if (paused_ && !pauseHard_) {   // ★★★ b101 a SOFT pause: kept, not shown (radiofax.h)
        if (keepHold_.empty()) { keepLine0_ = outLine_; keepRaw0_ = raw; }
        keep_.insert(keep_.end(), out_.begin(), out_.end());
        keepHold_.push_back(holding_() ? 1 : 0);
        ++outLine_;
        if ((int)keepHold_.size() >= kPauseKeepMax()) flushKept_(keepHold_.size());   // (bounded: drawn as they would have been)
        return;
    }
    if (onLine) onLine(outLine_, (uint32_t)W_, out_.data());
    if (autoStart_) blank_.push(out_.data(), W_);   // ★★★ b101 (a listener's free run never ends on it: nothing kept)
    ++outLine_;
}

/** ★★★ b101 a faded row of a resumed chart: plain grey, so the picture after the fade lands on the row its time says. Not a
 *  blank row for the blank-tail rule (it is ours, not the station's). */
void WefaxDecoder::emitFade_() {
    std::memset(out_.data(), kFadeGrey(), (size_t)W_);
    if (onLine) onLine(outLine_, (uint32_t)W_, out_.data());
    ++outLine_;
}

/** ★★★ b101 draw the first `rows` lines a SOFT pause kept, each with the phase it was read under (3 the chart held, 0 not) —
 *  exactly the rows and phase reports the decoder gave before pauses existed, so the gallery trims its foot the same way. */
void WefaxDecoder::flushKept_(size_t rows) {
    rows = std::min(rows, keepHold_.size());
    for (size_t i = 0; i < rows; ++i) {
        setPhase_(keepHold_[i] ? 3 : 0);
        const uint8_t* r = keep_.data() + i * (size_t)W_;
        if (onLine) onLine(keepLine0_ + (uint32_t)i, (uint32_t)W_, r);
        blank_.push(r, W_);
    }
    keep_.erase(keep_.begin(), keep_.begin() + (std::ptrdiff_t)(rows * (size_t)W_));
    keepHold_.erase(keepHold_.begin(), keepHold_.begin() + (std::ptrdiff_t)rows);
    keepLine0_ += (uint32_t)rows; keepRaw0_ += rows;
    if (paused_ && !pauseHard_) setPhase_(5);
}
void WefaxDecoder::dropKept_() { keep_.clear(); keep_.shrink_to_fit(); keepHold_.clear(); keepHold_.shrink_to_fit(); }

/** ★★★ b101 a background chart over without its stop tone: said, onEnd (the gallery saves it PARTIAL), back to waiting. */
void WefaxDecoder::endBackground_(const std::string& why) {
    if (paused_ && !pauseHard_) flushKept_(keepHold_.size());
    dropKept_();
    diag_(why);
    st_ = St::Wait; inPicture_ = false; fromNoise_ = false; paused_ = false; pauseHard_ = false;
    look_.clear(); lookOn_ = false;
    blank_.reset();
    if (onEnd) onEnd();
}

void WefaxDecoder::emitUpTo_(uint64_t k) {
    // a drawn line starting `shift_` pixels into raw line r runs into raw line r + 1
    if (shift_ > 0 && k == 0) return;
    int64_t last = (int64_t)(shift_ > 0 ? k - 1 : k);
    const uint64_t oldest = k + 2 > (uint64_t)kRing ? k + 2 - (uint64_t)kRing : 0;
    if (nextEmit_ < oldest) nextEmit_ = oldest;
    // ★ hold back a run of tone lines at the end: a stop (or start) tone that has not fired yet. If it fires they are
    //   never drawn (no 450 Hz stripes under a finished chart); if it does not, they are drawn a few lines late.
    for (int held = 0; held < kToneWindow() && last >= (int64_t)nextEmit_; ++held) {
        const LineInfo& q = infoAt_((uint64_t)last);
        if (!q.startTone && !q.stopTone) break;
        --last;
    }
    while ((int64_t)nextEmit_ <= last) emit_(nextEmit_++);
}

/** End the phasing period at line k: the verdict, then draw from raw line `from`. */
bool WefaxDecoder::finishPhasing_(uint64_t k, uint64_t from, const char* why) {
    char b[240];
    const uint64_t n = phAny_ ? phLast_ - phFrom_ + 1 : k - phFrom_ + 1;
    float centre = -1;
    const int agree = phasingAgree_(phPos_, centre);
    if (agree >= 5 && 3 * (uint64_t)agree >= n) {
        // drawn pixel 0 is the one whose span [−½, ½) is centred on the pulse's centre
        shift_ = (int)(((std::lround(centre * W_ - 0.5) % W_) + W_) % W_);
        ++stats_.phasedUsed;
        std::snprintf(b, sizeof b, "phasing: pulse at %.1f%% of the line, %d of %llu lines agree within \xc2\xb1%d%% \xe2\x80\x94 used (%s)",
                      centre * 100.0, agree, (unsigned long long)n, (int)std::lround(kAgree * 100), why);
    } else {
        ++stats_.phasedRejected;
        if (agree == 0)
            std::snprintf(b, sizeof b, "phasing: no phasing pulse in %llu lines \xe2\x80\x94 rejected, the chart is drawn without it (%s)",
                          (unsigned long long)n, why);
        else
            std::snprintf(b, sizeof b, "phasing: pulse at %.1f%% of the line, only %d of %llu lines agree within \xc2\xb1%d%% \xe2\x80\x94 "
                          "rejected (fewer than a third), the chart is drawn without it (%s)",
                          centre * 100.0, agree, (unsigned long long)n, (int)std::lround(kAgree * 100), why);
    }
    diag_(b);
    st_ = St::Image;
    phPos_.clear();
    psrWin_.clear();                                              // ★★ b101 the picture's own lines from here
    nextEmit_ = from;
    look_.clear(); lookOn_ = true;
    setPhase_(3);
    emitUpTo_(k);
    return true;
}

void WefaxDecoder::step_(uint64_t k, const LineInfo& li) {
    char b[240];
    // ── the tone windows ──
    startBits_ = (uint16_t)(((startBits_ << 1) | (li.startTone ? 1 : 0)) & ((1u << kToneWindow()) - 1));
    stopBits_ = (uint16_t)(((stopBits_ << 1) | (li.stopTone ? 1 : 0)) & ((1u << kToneWindow()) - 1));
    const int sh = pop(startBits_), ph = pop(stopBits_);
    stats_.bestStartHits = std::max(stats_.bestStartHits, sh);
    stats_.bestStopHits = std::max(stats_.bestStopHits, ph);
    stats_.bestStartLevel = std::max(stats_.bestStartLevel, (double)li.startLvl);
    if (sh <= 2) startArmed_ = true;
    if (ph <= 2) stopArmed_ = true;

    // ── the chart / noise verdict ──
    if (!li.flat) lookPush_(li.chart ? 1 : 0);
    if (!li.flat && li.psrOk) {
        // a line that IS like the one above but whose likeness repeats along it (bars, a wavy texture: psr ≈ 0 with corr
        // high) says "static" as plainly as noise does (psr ≈ −0.12) — it must not pass for a faint chart (psr ≈ 0, corr low)
        psrWin_.push_back(li.corr >= kChartCorr && li.psr < kChartPsr ? kPeriodicPsr : li.psr);
        if ((int)psrWin_.size() > kLookLen) psrWin_.erase(psrWin_.begin());
    }
    if (fromNoise_ && li.chart) ++picChart_;

    // ── the toneless-phasing window ──
    phWin_.push_back(li.phasing ? li.pulse : -1.0f);
    if ((int)phWin_.size() > kLookWindow()) phWin_.erase(phWin_.begin());
    int lookAgree = 0; float lookCentre = -1;
    if (li.phasing) { lookAgree = phasingAgree_(phWin_, lookCentre); stats_.bestLookAgree = std::max(stats_.bestLookAgree, lookAgree); }

    const bool drawing = st_ == St::Free || st_ == St::Image;
    bool stopNow = false;

    // ── START: kToneHits of the last kToneWindow lines carry the start tone ──
    if (sh >= kToneHits() && startArmed_ && st_ != St::Tone && st_ != St::Phasing) {
        startArmed_ = false;
        std::snprintf(b, sizeof b, "start tone on %d of the last %d lines%s \xe2\x80\x94 new chart%s", sh, kToneWindow(),
                      li.ioc288 ? " (675 Hz: IOC 288)" : "", usePhasing_ ? ", looking for its phasing" : "");
        diag_(b);
        setPhase_(1);
        beginPicture_();
        st_ = St::Tone; toneAt_ = k; toneQuiet_ = 0;
    } else if (st_ == St::Tone) {
        // the tone is over after two lines without it (or 30 s on, whatever it is)
        toneQuiet_ = li.startTone ? 0 : toneQuiet_ + 1;
        if (toneQuiet_ >= 2 || k - toneAt_ > (uint64_t)(lpm_ / 2)) {
            phFrom_ = toneQuiet_ >= 2 ? k - 1 : k + 1;
            phAny_ = false; phPos_.clear(); chartRun_ = 0;
            if (!usePhasing_) {
                st_ = St::Image; nextEmit_ = phFrom_; look_.clear(); lookOn_ = true;
                setPhase_(3);
                emitUpTo_(k);
            } else {
                st_ = St::Phasing;
                setPhase_(2);
                for (uint64_t j = phFrom_; j <= k && st_ == St::Phasing; ++j) {
                    const LineInfo& q = infoAt_(j);
                    if (q.phasing) { phPos_.push_back(q.pulse); phLast_ = j; phAny_ = true; chartRun_ = 0; }
                    else chartRun_ = (q.paper || (q.chart && q.mean >= 0.35f)) ? chartRun_ + 1 : 0;
                }
            }
        }
    } else if (st_ == St::Phasing && li.startTone && !phAny_) {
        st_ = St::Tone; toneQuiet_ = 0;                            // the start tone came back (a line or two lost in it)
    } else if (st_ == St::Phasing) {
        if (li.phasing) { phPos_.push_back(li.pulse); phLast_ = k; phAny_ = true; chartRun_ = 0; }
        else chartRun_ = (li.paper || (li.chart && li.mean >= 0.35f)) ? chartRun_ + 1 : 0;
    }
    if (st_ == St::Phasing) {
        // the period ends where the chart begins (three chart lines in a row), after 10 lines with no pulse at all,
        // or after a minute of it
        const uint64_t len = k + 1 - phFrom_;
        if (chartRun_ >= 3) finishPhasing_(k, k - 2, "the chart began");
        else if (!phAny_ && len >= 10) finishPhasing_(k, phFrom_, "none after the start tone");
        else if (len >= (uint64_t)lpm_) finishPhasing_(k, k + 1, "a minute of it");
    }

    // ── PHASING WITHOUT A START TONE: kLookHits of the last kLookWindow lines carry pulses that agree ──
    if (usePhasing_ && li.phasing && lookAgree >= kLookHits() && (st_ == St::Free || st_ == St::Wait || (st_ == St::Image && picOther_ >= 20))) {
        std::snprintf(b, sizeof b, "no start tone \xe2\x80\x94 it looks like phasing (%d of the last %d lines agree) \xe2\x80\x94 new chart",
                      lookAgree, kLookWindow());
        diag_(b);
        setPhase_(2);
        beginPicture_();
        st_ = St::Phasing;
        phPos_.clear(); phAny_ = false; chartRun_ = 0;
        const uint64_t first = k + 1 - (uint64_t)phWin_.size();
        phFrom_ = k;
        for (size_t i = 0; i < phWin_.size(); ++i)
            if (phWin_[i] >= 0 && cdist(phWin_[i], lookCentre) <= kAgree) { phFrom_ = first + i; break; }
        for (uint64_t j = phFrom_; j <= k; ++j) {
            const LineInfo& q = infoAt_(j);
            if (q.phasing) { phPos_.push_back(q.pulse); phLast_ = j; phAny_ = true; }
        }
        phWin_.clear();
    }

    // ── STOP: kToneHits of the last kToneWindow lines carry the stop tone ──
    if (ph >= kToneHits() && stopArmed_ && (drawing || st_ == St::Wait)) {
        stopArmed_ = false;
        if (drawing) {
            std::snprintf(b, sizeof b, "stop tone on %d of the last %d lines%s", ph, kToneWindow(),
                          autoStop_ ? " \xe2\x80\x94 chart complete, waiting for the next" : " \xe2\x80\x94 chart complete");
            diag_(b);
            ++stats_.stops;
            setPhase_(4);
            stopNow = true;
            if (paused_ && !pauseHard_) flushKept_(keepHold_.size());   // ★★★ b101 a faded chart's kept lines first
            dropKept_();
            nextEmit_ = k + 1;                                    // the stop tone's own lines are not drawn
            if (onStop) onStop();
            inPicture_ = false; fromNoise_ = false; paused_ = false; pauseHard_ = false;
            look_.clear(); lookOn_ = false;
            if (autoStop_) st_ = St::Wait;
            else { st_ = St::Free; postStop_ = true; }
            stopShow_ = 1;
        }
    }
    if (stopShow_ && !li.stopTone && !stopNow) stopShow_ = 0;

    // ── A CHART WITHOUT A START TONE OR PHASING: waiting (background), or free-running after a stop tone ──
    // ★★ b101 …and the last lines' likeness, on average, is the chart's (psr): not a pattern repeating along the line
    const bool lookStart = lookOn_ && !li.flat && li.chart && li.mean >= kOutOfNoiseMean && psrMean_() >= kStartPsr
                           && (st_ == St::Wait || (st_ == St::Free && postStop_));
    if (lookStart) {
        const bool afterStop = postStop_ || stats_.stops > 0;
        char ev[96];
        std::snprintf(ev, sizeof ev, " (%d of the last %d lines continue the line above; likeness peaked %+.2f)",
                      lookCount_(), (int)look_.size(), psrMean_());
        std::snprintf(b, sizeof b, st_ == St::Wait
                      ? (afterStop ? "a chart after the stop tone, no start tone or phasing heard%s \xe2\x80\x94 new chart"
                                   : "a chart out of the noise, no start tone or phasing heard (joined part-way)%s \xe2\x80\x94 new chart")
                      : "a chart after the stop tone, no start tone or phasing heard%s \xe2\x80\x94 new chart", ev);
        diag_(b);
        // draw it from where it began: back over the lines that read as chart (or said nothing), one noise line forgiven
        uint64_t from = k; int miss = 0;
        for (uint64_t j = k; j > 0 && k - (j - 1) <= (uint64_t)kBackfill && j - 1 + kRing > k + 1; --j) {
            const LineInfo& q = infoAt_(j - 1);
            if (q.startTone || q.stopTone || q.phasing) break;
            if (q.chart || q.paper) { from = j - 1; miss = 0; }
            else if (!q.flat && ++miss > 1) break;
        }
        const int evidence = lookCount_();
        beginPicture_();
        fromNoise_ = true; picChart_ = evidence; ++stats_.noiseStarts;
        st_ = St::Image;
        nextEmit_ = from;
    }

    // ── draw ──
    if (st_ == St::Free || (st_ == St::Image && !(paused_ && pauseHard_))) {
        emitUpTo_(k);
        if (st_ == St::Image && !li.phasing) ++picOther_;
    }

    // ── background: a picture that has gone back to noise is PAUSED, and resumes if it returns (radiofax.h) ──
    if (autoStart_ && st_ == St::Image) {
        // ★★ b101 leaky, not reset by one held line: a static window's psr mean strays over kHoldPsr now and then (~1 % of
        //    lines measured on the RX888 captures), which must not restart the count
        noiseRun_ = holding_() ? std::max(0, noiseRun_ - 2) : noiseRun_ + 1;
        // ★★★ b101 A DARK BAND AFTER THE CHART IS THE STATION, NOT A FADE (Boston NMF 6340.5 under its radar, 12-03,
        //     wefax-6340-radar: a chart, the black after its stop tone, static, then the next chart's phasing — both bands
        //     ~0.2 grey under the bars, neither tone nor pulse readable — then the next chart, which a pause would have taken
        //     for the first one coming back). Static reads ~0.4–0.5 grey; the black after a stop tone and phasing ~0–0.25.
        //     Counted only since the chart last held: a chart's own dark ground holds it.
        if (holding_()) { quietDark_ = 0; darkBand_ = false; }
        else {
            quietDark_ = (uint16_t)(((quietDark_ << 1) | (li.mean <= (float)kDarkMean() ? 1 : 0)) & 0x0fff);
            if (pop(quietDark_) >= kDarkHits()) darkBand_ = true;
        }
        const int pauseLines = std::max(8, (int)std::lround(kPauseSec() * lpm_ / 60.0));
        const uint64_t age = k + 1 > picBase_ ? k + 1 - picBase_ : 0;   // lines since the chart's line 0 (time-locked)
        const uint64_t resumeLines = (uint64_t)std::lround((fromNoise_ ? kResumeJoinedMin() : kResumeMarkedMin()) * lpm_);
        // ★★ b101 a chart out of the noise that does not hold up in its first minute is abandoned at once — a burst of
        //    structure in the static, not a chart. (A real one that fades after its first 20 s of chart is not: it has
        //    kProbationChart chart lines, and is paused like any other.) It is not drawn on, and the gallery drops it
        //    (unmarked and under kChartLines, vibe_bgdecode.h).
        if (!paused_ && fromNoise_ && outLine_ < (uint32_t)kProbation && noiseRun_ >= kProbationNoise && picChart_ < kProbationChart) {
            std::snprintf(b, sizeof b, "the chart out of the noise did not hold up (%d chart lines in its first %u, then %d of noise) "
                          "\xe2\x80\x94 abandoned as static, waiting for the next", picChart_, outLine_, noiseRun_);
            ++stats_.abandoned;
            endBackground_(b);   // ★★★ b101 the gallery's copy ends with it (it drops one this short)
        } else if (!paused_ && noiseRun_ >= pauseLines) {
            // ★★★ b101 A FADE IS NOT AN END (Stuart 12-04): kPauseSec of sustained noise PAUSES the chart (SOFT: its lines are
            //     kept, not shown; the live view says "faded — waiting"). After a dark band (the station's black / phasing) it
            //     is a boundary, not a fade: over now.
            if (darkBand_) {
                std::snprintf(b, sizeof b, "the chart has been noise for %d s, after a dark band (the station's black after a stop "
                              "tone, or phasing) \xe2\x80\x94 ended, waiting for the next", (int)std::lround(noiseRun_ * 60.0 / lpm_));
                endBackground_(b);
            } else {
                paused_ = true; pauseHard_ = false; dropKept_(); keepLine0_ = outLine_; keepRaw0_ = nextEmit_;
                std::snprintf(b, sizeof b, "the chart has faded (%d s of noise) \xe2\x80\x94 paused at line %u (its lines kept until it "
                              "holds again or ends)", (int)std::lround(noiseRun_ * 60.0 / lpm_), outLine_);
                diag_(b);
            }
        } else if (paused_) {
            int agree = 0; float centre = -1;
            if (li.phasing) agree = phasingAgree_(phWin_, centre);
            const bool chartBack = lookOn_ && !li.flat && li.chart && li.mean >= kOutOfNoiseMean && psrMean_() >= kStartPsr;
            if (sh >= kPauseStartHits() || ph >= kPauseStartHits() || agree >= kPausePhasingAgree() || darkBand_) {
                // ★★★ b101 a START or STOP TONE, PHASING or a DARK BAND while the chart is faded: the station's end / next
                //     chart — this one is over (a lower bar than in a chart: nothing is being drawn for picture content to
                //     fake it). If a full start tone or phasing run follows, that begins the new chart as usual; if not, the
                //     new chart still begins on its picture (out of the noise) — never appended to this one.
                std::snprintf(b, sizeof b, "%s while the chart was faded (paused at line %u) \xe2\x80\x94 this chart is over",
                              sh >= kPauseStartHits() ? "a start tone heard" : ph >= kPauseStartHits() ? "a stop tone heard"
                              : agree >= kPausePhasingAgree() ? "phasing heard" : "a dark band (the station's black or phasing)",
                              pauseHard_ ? (uint32_t)(pauseRaw_ - picBase_) : keepLine0_);
                endBackground_(b);
            } else if (!pauseHard_ && (chartBack || (holding_() && noiseRun_ == 0))) {
                // ★★★ b101 SOFT: the chart holds again — every kept line drawn, on as before
                std::snprintf(b, sizeof b, "the chart is back after %.0f s \xe2\x80\x94 its %zu kept lines drawn, on as before",
                              keepHold_.size() * 60.0 / lpm_, keepHold_.size());
                diag_(b);
                paused_ = false;
                flushKept_(keepHold_.size()); dropKept_();
                noiseRun_ = 0;
            } else if (!pauseHard_ && noiseRun_ >= kNoiseEndLines()) {
                // ★★★ b101 HARD (where the chart used to END, 3 minutes of noise at 120 LPM): the kept lines are drawn to the
                //     picture's last line (+8, the gallery's trim keeps as many), the static after them dropped; from here a
                //     return is drawn on the row its time says, the gap grey — or, past its expected length, it is over.
                size_t last = 0;
                for (size_t i = 0; i < keepHold_.size(); ++i) if (keepHold_[i]) last = i + 1;
                const size_t draw = std::min(keepHold_.size(), last + 8);
                flushKept_(draw);
                pauseRaw_ = keepRaw0_; outLine_ = keepLine0_;   // (the first line not drawn, and its picture line)
                dropKept_();
                pauseHard_ = true;
                setPhase_(5);
                if (age >= resumeLines) {
                    std::snprintf(b, sizeof b, "the chart has been noise for %d lines, %.1f min after its first line (past a chart's "
                                  "length) \xe2\x80\x94 ended, waiting for the next", kNoiseEndLines(), age / (double)lpm_);
                    endBackground_(b);
                } else {
                    std::snprintf(b, sizeof b, "the chart has been noise for %d lines \xe2\x80\x94 its static dropped after line %u; "
                                  "waiting up to %.0f min from its first line for it to return", kNoiseEndLines(), outLine_,
                                  (resumeLines - std::min(resumeLines, age)) / (double)lpm_);
                    diag_(b);
                }
            } else if (pauseHard_ && chartBack) {
                // ★★★ b101 HARD: THE PICTURE IS BACK, within the chart's expected length: resume on the row its time says —
                //     back over the lines that read as chart (as a chart out of the noise is begun), the faded rows before
                //     them drawn plain grey. One chart with a gap, not two strips.
                uint64_t from = k; int miss = 0;
                for (uint64_t j = k; j > pauseRaw_ && k - (j - 1) <= (uint64_t)kBackfill && j - 1 + kRing > k + 1; --j) {
                    const LineInfo& q = infoAt_(j - 1);
                    if (q.startTone || q.stopTone || q.phasing) break;
                    if (q.chart || q.paper) { from = j - 1; miss = 0; }
                    else if (!q.flat && ++miss > 1) break;
                }
                const uint64_t gap = from - pauseRaw_;
                for (uint64_t j = pauseRaw_; j < from; ++j) emitFade_();
                std::snprintf(b, sizeof b, "the chart is back after %.0f s \xe2\x80\x94 resumed at line %u (%llu faded lines left grey)",
                              (k - pauseRaw_) * 60.0 / lpm_, outLine_, (unsigned long long)gap);
                diag_(b);
                paused_ = false; pauseHard_ = false; noiseRun_ = 0; nextEmit_ = from;
                emitUpTo_(k);
            } else if (pauseHard_ && age >= resumeLines) {
                std::snprintf(b, sizeof b, "the chart did not return within %.0f min of its first line \xe2\x80\x94 ended, waiting for the next",
                              resumeLines / (double)lpm_);
                endBackground_(b);
            }
        } else if (blank_.ended()) {
            // ★★★ b101 A BLANK TAIL (radiofax_blank.h — Pinneberg 7880, 12-04 08:17: 1670 lines of plain white to the 3000-line
            //     cap). A blank line is FLAT, so the noise rule never hears it; DWD's idle carrier (2320 Hz, whiter than white)
            //     after a stop tone not acted on is page after page of it. kEndRows of nothing after the chart: it is over. The
            //     gallery trims the blank rows (wefaxblank::cutAt, the same rows read the same way).
            std::snprintf(b, sizeof b, "the chart has been blank for %u lines (plain paper or a steady carrier, no stop tone) "
                          "\xe2\x80\x94 ended at line %u, waiting for the next", blank_.runRows(), blank_.from());
            endBackground_(b);
        }
    }

    // ── what is arriving ──
    int p;
    if (stopShow_) p = 4;
    else if (st_ == St::Tone) p = 1;
    else if (st_ == St::Phasing) p = 2;
    else if (li.startTone && sh >= 2) p = 1;
    else if (st_ == St::Wait) p = 0;
    else if (st_ == St::Image && autoStart_ && paused_) p = 5;          // ★★★ b101 faded — waiting (resumes if it returns)
    else if (st_ == St::Image && autoStart_) p = holding_() ? 3 : 0;   // ★★ b101 the gallery trims a picture's tail at its last 3 → 0
    else p = lookOn_ ? 3 : 0;
    setPhase_(p);
}

void WefaxDecoder::endPicture(const std::string& why) {
    if (!inPicture_) return;
    diag_(why);
    if (paused_ && !pauseHard_) flushKept_(keepHold_.size());
    dropKept_();
    inPicture_ = false; fromNoise_ = false; paused_ = false; pauseHard_ = false;
    look_.clear(); lookOn_ = false;
    if (autoStart_) st_ = St::Wait;   // background: back to waiting for a start tone (or a chart out of the noise)
    setPhase_(0);
    if (onEnd) onEnd();
}

} // namespace vibe
