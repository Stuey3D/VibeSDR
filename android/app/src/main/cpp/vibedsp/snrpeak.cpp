// VibeSDR — SnrPeakMeter: the meter's DISPLAYED SNR, peak over floor at one fixed resolution bandwidth.
//
// See the class note in vibedsp.h for WHAT and WHY (b101, Stuart 2026-12-02). This file is the how.
#include "vibedsp.h"
#include <algorithm>
#include <cmath>

namespace vibedsp {

SnrPeakMeter::SnrPeakMeter() = default;
SnrPeakMeter::~SnrPeakMeter() = default;

void SnrPeakMeter::disable() {
    on_ = false; inRate_ = 0;
    hb_.clear(); fft_.reset();
    out_.store(NAN, std::memory_order_relaxed);
    chan_.store(NAN, std::memory_order_relaxed);
}

void SnrPeakMeter::setup(double inRate, double pbLoHz, double pbHiHz, double flatHz, double rbwHz, double guardHz) {
    if (!(rbwHz > 0.0)) rbwHz = kRbwHz;
    if (!(guardHz > 0.0)) guardHz = 0.0;
    if (on_ && inRate == inRate_ && pbLoHz == pbLo_ && pbHiHz == pbHi_ && flatHz == flat_ && rbwHz == rbw_ && guardHz == guard_) return;
    if (!(inRate > 0.0) || !(pbHiHz > pbLoHz) || !(flatHz > 0.0)) { disable(); return; }
    // ★ 12-11 another resolution or guard = another scale (AM ⟷ WFM): no reading carried across
    const bool sameScale = rbwHz == rbw_ && guardHz == guard_;
    if (!sameScale) { out_.store(NAN, std::memory_order_relaxed); chan_.store(NAN, std::memory_order_relaxed); }
    const bool sameRate = on_ && sameScale && inRate == inRate_ && flatHz == flat_;
    inRate_ = inRate; pbLo_ = pbLoHz; pbHi_ = pbHiHz; flat_ = flatHz; rbw_ = rbwHz; guard_ = guardHz;
    // ★ The band we want to see: the passband plus a guard band either side — half the passband's width, at least 3 kHz.
    //   On AM the guard band is the ONLY place the noise shows (the sidebands fill the passband); on SSB the opposite
    //   sideband helps too. Bounded by what the input holds flat. (The WFM comparison gives its own — kWfmGuardX.)
    const double edge = std::max(std::fabs(pbLoHz), std::fabs(pbHiHz));
    const double need = edge + (guardHz > 0.0 ? guardHz : std::max(3000.0, 0.5 * (pbHiHz - pbLoHz)));
    const double want = std::min(need, flatHz);
    // ★ Halve while the next rate still shows `want` inside 0.4 of itself (the last half-band's protected band).
    int k = 0;
    while (k < 14 && inRate / (double)(2 << k) * 0.4 >= want) ++k;
    const double fsM = inRate / (double)(1 << k);
    const double fUse = std::min(want, k > 0 ? 0.4 * fsM : flatHz);
    const bool sameUse = fUse == fUse_;
    fUse_ = fUse;
    // ★ The FFT: Hann's ENBW is 1.5 bins, so kRbwHz/1.5 spacing; the nearest power of two (the reading is corrected to
    //   kRbwHz exactly — see update_), 64…8192.
    const double nWant = fsM * 1.5 / rbw_;
    int n = 64;
    while (n < 8192 && std::fabs(std::log2((double)(n * 2) / nWant)) < std::fabs(std::log2((double)n / nWant))) n *= 2;
    const bool rebuildFft = !fft_ || n != n_;
    if (!sameRate || !sameUse || fsM != fsM_ || (int)hb_.size() != k || rebuildFft) {
        fsM_ = fsM; n_ = n;
        hb_.clear();
        double warm = 0.0;
        for (int j = 0; j < k; ++j) {
            const double rIn = inRate / (double)(1 << j);
            // the half-band is symmetric about a quarter of its input rate: pass ±fUse, stop what would fold onto it
            const double t = std::max(0.02, 2.0 * (0.25 - fUse_ / rIn));
            hb_.push_back(std::make_unique<HalfbandDecimator>(HalfbandDecimator::halfTapsFor(t)));
            warm += (2.0 * hb_.back()->halfTaps() - 1.0) / (double)(1 << (k - j));   // its delay, in output samples
        }
        warm_ = (int)std::ceil(2.0 * warm) + 4;   // the whole impulse response, both sides of the delay
        if (rebuildFft) {
            fft_ = std::make_unique<ComplexFFT>(n_);
            win_.resize((size_t)n_);
            double sw = 0.0;
            for (int i = 0; i < n_; ++i) { win_[(size_t)i] = (float)(0.5 - 0.5 * std::cos(2.0 * M_PI * i / n_)); sw += win_[(size_t)i]; }
            winNorm_ = (float)(1.0 / (sw * sw));
            fftIn_.resize((size_t)n_); fftOut_.resize((size_t)n_);
        }
        frame_.assign((size_t)n_, cf32{0.0f, 0.0f});
        acc_.assign((size_t)n_, 0.0);
        accN_ = 0;
        blk_.assign((size_t)n_ * kBlocks, 0.0); blkCur_ = 0; blkN_ = 0; blkFull_ = 0;
        floorHistN_ = 0; floorHistPos_ = 0;
        accS_.assign((size_t)n_, 0.0);
        accSN_ = 0;
        floorMin_ = NAN; floorPrev_ = NAN;
        // ★ out_ is KEPT until the next reading: a mode or width change must not drop the meter to its fallback scale
    }
    {
        // ★ the floor's percentile (floorQ_: 10th, WFM 3rd) of the mean of kFramesPerUpdate exponentials (χ² with 2K dof /
        //   2K), Wilson–Hilferty: the noise MEAN sits this far above the percentile the floor reads. K = 12, 10th → 1.85 dB
        //   (checked in test_snrpeak). z from the quantile: Abramowitz–Stegun 26.2.23 (|error| < 4.5e-4).
        const double p = floorQ_, t = std::sqrt(-2.0 * std::log(p));
        const double z = -(t - (2.515517 + 0.802853 * t + 0.010328 * t * t) / (1.0 + 1.432788 * t + 0.189269 * t * t + 0.001308 * t * t * t));
        const double nu = 2.0 * kFramesPerUpdate;
        const double c = 2.0 / (9.0 * nu);
        const double q = std::pow(1.0 - c + z * std::sqrt(c), 3.0);
        biasDb_ = (float)(-10.0 * std::log10(q));
    }
    // A passband change only re-reads the bins; the floor carries on (it is the same place).
    period_ = std::max<long long>(1, std::llround(inRate / kFramesPerSec));
    inFrame_ = false; skipLeft_ = 0;
    on_ = true;
}

void SnrPeakMeter::startFrame_() {
    for (auto& h : hb_) h->reset();
    filled_ = 0; warmLeft_ = hb_.empty() ? 0 : warm_; used_ = 0;
    inFrame_ = true;
}

void SnrPeakMeter::feed(const cf32* x, int n) {
    if (!on_ || n <= 0) return;
    // ★ a retune restarts the minimum at the NEXT reading; until then the last floor stands (the channel SNR keeps going)
    if (retuneReq_.exchange(false, std::memory_order_relaxed)) floorFresh_ = true;
    int i = 0;
    while (i < n) {
        if (!inFrame_) {
            const long long skip = std::min<long long>(skipLeft_, n - i);
            i += (int)skip; skipLeft_ -= skip;
            if (skipLeft_ > 0) return;
            startFrame_();
            if (i >= n) return;
        }
        // Only as much input as the frame can still use (plus what the cascade's halving rounds up to).
        const long long perOut = 1LL << hb_.size();
        const long long needIn = (long long)(n_ - filled_ + warmLeft_) * perOut + perOut;
        const int take = (int)std::min<long long>(std::min<long long>(n - i, needIn), 1 << 14);
        const cf32* src = x + i;
        int m = take;
        if (!hb_.empty()) {
            if ((int)s0_.size() < take) { s0_.resize((size_t)take); s1_.resize((size_t)take); }
            for (size_t j = 0; j < hb_.size(); ++j) {
                cf32* dst = (j & 1) ? s1_.data() : s0_.data();
                m = hb_[j]->process(src, m, dst);
                src = dst;
            }
        }
        i += take; used_ += take;
        int o = 0;
        if (warmLeft_ > 0) { const int d = std::min(warmLeft_, m); warmLeft_ -= d; o = d; }
        const int c = std::min(m - o, n_ - filled_);
        if (c > 0) { std::copy(src + o, src + o + c, frame_.begin() + filled_); filled_ += c; }
        if (filled_ >= n_) frameDone_();
    }
}

void SnrPeakMeter::frameDone_() {
    inFrame_ = false;
    skipLeft_ = std::max<long long>(0, period_ - used_);
    for (int i = 0; i < n_; ++i) fftIn_[(size_t)i] = frame_[(size_t)i] * win_[(size_t)i];
    fft_->forward(fftIn_.data(), fftOut_.data());
    double* b = blk_.data() + (size_t)blkCur_ * n_;
    for (int i = 0; i < n_; ++i) { const double p = (double)std::norm(fftOut_[(size_t)i]); acc_[(size_t)i] += p; accS_[(size_t)i] += p; b[i] += p; }
    ++accN_;
    // ★★ 12-11 the window SLIDES a block at a time: a reading every kFramesPerBlock frames once it holds kFramesPerUpdate
    if (++blkN_ >= kFramesPerBlock) {
        blkN_ = 0;
        if (++blkFull_ >= kBlocks) {
            update_();
            // drop the oldest block (the next one round the ring) and rebuild the sum from the rest — exact, no drift
            const int old = (blkCur_ + 1) % kBlocks;
            std::fill(blk_.begin() + (size_t)old * n_, blk_.begin() + (size_t)(old + 1) * n_, 0.0);
            std::fill(acc_.begin(), acc_.end(), 0.0);
            for (int k = 0; k < kBlocks; ++k) if (k != old) { const double* s = blk_.data() + (size_t)k * n_; for (int i = 0; i < n_; ++i) acc_[(size_t)i] += s[i]; }
            accN_ -= kFramesPerBlock; --blkFull_;
            blkCur_ = old;
        } else {
            blkCur_ = (blkCur_ + 1) % kBlocks;
        }
    }
    if (++accSN_ >= kFramesPerChan) chanUpdate_();
}

/* ★★★ THE CHANNEL SNR (sig.snr — what Adaptive NR, the scanner and auto squelch decide on), every kFramesPerChan
 *  frames (~0.25 s, so NR still catches a fade): the passband's total power over the noise in the same bandwidth, the
 *  noise from THIS meter's floor (guard band + passband gaps, minimum statistics, bias-corrected to the mean). Hann's
 *  bins sum to 1.5× the band power for noise and tones alike (Parseval), and the floor's per-bin mean is N0·1.5·Δf, so
 *  the factors cancel: S/N = (Σ P − M·n̄) / (M·n̄) over the M passband bins. Clamped 0…kMaxDb (the field never went
 *  below 0 — it was (S+N)/N; at the thresholds anything decides on, 10 dB and up, the two differ by < 0.5 dB). */
void SnrPeakMeter::chanUpdate_() {
    const int N = n_;
    const double df = fsM_ / N;
    const double k = (double)winNorm_ / (double)accSN_;
    accSN_ = 0;
    const int use = std::max(1, std::min(N / 2 - 1, (int)std::floor(fUse_ / df)));
    const int iLo = std::max(N / 2 - use, N / 2 + (int)std::ceil(pbLo_ / df));
    const int iHi = std::min(N / 2 + use, N / 2 + (int)std::floor(pbHi_ / df));
    double sum = 0.0;
    for (int i = iLo; i <= iHi; ++i) sum += accS_[(size_t)((i + N / 2) % N)];
    std::fill(accS_.begin(), accS_.end(), 0.0);
    if (iHi < iLo || !std::isfinite(floorMin_)) return;   // no floor yet: the host keeps its old estimator
    const double nb = std::pow(10.0, (floorMin_ + biasDb_) / 10.0);
    const double noise = nb * (iHi - iLo + 1);
    const double s = sum * k - noise;
    const double db = s > noise * 1e-6 ? 10.0 * std::log10(s / noise) : -60.0;
    chan_.store((float)std::max(0.0, std::min((double)kMaxDb, db)), std::memory_order_relaxed);
}

void SnrPeakMeter::update_() {
    const int N = n_;
    const double df = fsM_ / N;
    const double k = (double)winNorm_ / (double)accN_;
    // dB per bin, fftshifted: index i ↔ (i − N/2)·df
    if ((int)scratch_.size() < 2 * N) scratch_.resize((size_t)(2 * N));
    float* db = scratch_.data();
    for (int i = 0; i < N; ++i) {
        const double p = acc_[(size_t)((i + N / 2) % N)] * k;
        db[i] = p > 1e-30 ? (float)(10.0 * std::log10(p)) : -300.0f;
    }
    const int use = std::max(1, std::min(N / 2 - 1, (int)std::floor(fUse_ / df)));
    const int iLo = std::max(N / 2 - use, N / 2 + (int)std::ceil(pbLo_ / df));
    const int iHi = std::min(N / 2 + use, N / 2 + (int)std::floor(pbHi_ / df));
    if (iHi < iLo) { out_.store(NAN, std::memory_order_relaxed); return; }
    int ip = iLo;
    for (int i = iLo; i <= iHi; ++i) if (db[i] > db[ip]) ip = i;
    float pk = db[ip];
    // ★ a tone between bins: the parabola through the peak and its neighbours (Hann, in dB: ≤ ~0.2 dB left)
    if (ip > 0 && ip < N - 1) {
        const double a = db[ip - 1], b = db[ip], c = db[ip + 1], den = a - 2.0 * b + c;
        if (den < 0.0) { const double d = 0.5 * (a - c) / den; if (std::fabs(d) <= 0.5) pk = (float)(b - 0.25 * (a - c) * d); }
    }
    /* ★★★ 12-11 WFM (spread_): the peak DENSITY over kWfmPeakSmoothHz — the strongest ±5 kHz mean in the passband, in
     *  power. An FM programme's spectrum has lines in it (a sustained tone puts Bessel lines every f_m), and a single bin's
     *  peak then moves with the bin width the rate forced (1.0–1.6 kHz: 1.3 dB across capture rates) and with the programme
     *  from one window to the next; the eye reads the envelope of the hump, which this is. */
    if (spread_) {
        const int h = std::max(0, (int)std::lround(kWfmPeakSmoothHz / df));
        double best = -1.0;
        for (int i = iLo; i <= iHi; ++i) {
            double a = 0.0; int c = 0;
            for (int j = std::max(0, i - h); j <= std::min(N - 1, i + h); ++j) { a += acc_[(size_t)((j + N / 2) % N)]; ++c; }
            if (c > 0 && a / c > best) { best = a / c; ip = i; }
        }
        pk = best > 0.0 ? (float)(10.0 * std::log10(best * k)) : -300.0f;
    }
    // ★ the floor: every usable bin — passband AND guard band — but the peak's own skirt
    float* fl = db + N;
    int nf = 0;
    for (int i = N / 2 - use; i <= N / 2 + use; ++i) if (i < ip - 2 || i > ip + 2) fl[nf++] = db[i];
    if (nf < 8) { out_.store(NAN, std::memory_order_relaxed); return; }
    const int q = std::min(nf - 1, (int)(nf * floorQ_));
    std::nth_element(fl, fl + q, fl + nf);
    const float fNow = fl[q];
    if (fNow <= -299.0f) { out_.store(NAN, std::memory_order_relaxed); return; }   // nothing there (an all-zero input)
    /* ★★★ 12-11 WFM: IS THERE A GAP AT ALL? A real gap between stations is FLAT — a run of bins at the floor, ±1.3 dB of
     *  averaging scatter; with no gap in view (a listener's slice, ±0.27 of its rate, between two stations 200 kHz off) the
     *  lowest bins are the bottom of a V between two skirts, and only a few sit near it. Fewer than kWfmMinGapHz of bins
     *  within 2 dB of the percentile = no floor in view: NO reading (the host keeps its last one; with none, the dial shows
     *  sig.snr) — never the neighbours' skirts read as noise. */
    if (spread_) {
        int near = 0;
        for (int j = 0; j < nf; ++j) if (fl[j] <= fNow + 2.0f) ++near;
        gapBins_ = near;
        if (near * df < kWfmMinGapHz) { out_.store(NAN, std::memory_order_relaxed); return; }
    }
    /* ★★ A SHORT MINIMUM — this reading and the one before (~1.5 s), NO slow rise. The guard band already gives the
     *  percentile its noise bins, so the minimum only has to ride out one window full of a burst. A slow rise (1 dB/s, as
     *  the waterfall-window estimate has) LAGS EVERY LEVEL CHANGE: on the RX888's raw IQ out, whose 8-bit normaliser
     *  climbs at 3 dB/s on an empty channel, the floor fell behind and pure noise read a "channel SNR" of 11 dB (23.5 MHz,
     *  12-02); the same shape follows any gain step up. */
    // ★★ 12-11 with a reading every ~0.19 s, "this and the one before" is the last kBlocks + 1 readings — the same ~1.5 s
    if (floorFresh_) { floorHistN_ = 0; floorHistPos_ = 0; }
    floorHist_[floorHistPos_] = fNow;
    floorHistPos_ = (floorHistPos_ + 1) % (kBlocks + 1);
    if (floorHistN_ < kBlocks + 1) ++floorHistN_;
    floorMin_ = fNow;
    for (int k = 0; k < floorHistN_; ++k) floorMin_ = std::min(floorMin_, floorHist_[k]);
    floorPrev_ = fNow;
    floorFresh_ = false;
    const float floorMean = floorMin_ + biasDb_;
    lastPk_ = pk; lastFloor_ = floorMean;
    const float snr = pk - floorMean + (spread_ ? 0.0f : (float)(10.0 * std::log10(enbwHz() / rbw_)));
    out_.store(std::max(0.0f, std::min(kMaxDb, snr)), std::memory_order_relaxed);
}

// ══ ProgrammeSnrMeter — ★★★ b102 the AM programme SNR (see the class note in vibedsp.h) ══════════════════════════════════
ProgrammeSnrMeter::ProgrammeSnrMeter() { for (auto& b : band_) b.store(NAN, std::memory_order_relaxed); }
ProgrammeSnrMeter::~ProgrammeSnrMeter() = default;

void ProgrammeSnrMeter::disable() {
    on_ = false; rate_ = 0; edge_ = 0; fft_.reset();
    clear_();
}

void ProgrammeSnrMeter::clear_() {
    acq_ = false; fill_ = 0; skip_ = 0; offHz_ = 0; ph_ = 0; cPrev_ = { 0.0, 0.0 }; lost_ = 0; frames_ = 0; sub_ = 0; histPos_ = 0; histN_ = 0;
    for (int b = 0; b < kBands; ++b) { P_[b] = Qs_[b] = 0.0; Qmin_[b] = 1e300; band_[b].store(NAN, std::memory_order_relaxed); }
    out_.store(NAN, std::memory_order_relaxed);
}

void ProgrammeSnrMeter::setup(double rate, double edgeHz) {
    if (on_ && rate == rate_ && edgeHz == edge_) return;
    if (!(rate > 0.0) || !(edgeHz > kLowHz)) { if (on_) disable(); return; }
    if (!on_ || rate != rate_) {
        rate_ = rate;
        n_ = rate > 24000.0 ? 1024 : 512;               // ~12–47 Hz bins, a frame of 43–85 ms (SyncAm's measurement's size)
        hop_ = std::max(n_, (int)(rate / 10.0));         // ~10 frames a second
        win_.resize((size_t)n_); winSum_ = 0.0; winSq_ = 0.0;
        for (int i = 0; i < n_; ++i) { win_[i] = (float)(0.5 - 0.5 * std::cos(2.0 * M_PI * i / n_)); winSum_ += win_[i]; winSq_ += (double)win_[i] * win_[i]; }
        fft_ = std::make_unique<ComplexFFT>(n_);
        buf_.assign((size_t)n_, cf32(0.0f, 0.0f)); tmp_.assign((size_t)n_, cf32(0.0f, 0.0f)); out_f_.assign((size_t)n_, cf32(0.0f, 0.0f));
        clear_();
    }
    edge_ = edgeHz;
    const double bin = rate_ / n_;
    kLo_ = std::max(2, (int)std::ceil(kLowHz / bin));
    kB1_ = (int)std::lround(kB1Hz / bin);
    kB2_ = (int)std::lround(kB2Hz / bin);
    kHi_ = std::min(n_ / 2 - 1, (int)std::floor(std::min(edgeHz, 0.45 * rate_) / bin));
    on_ = kHi_ > kLo_;
    for (int b = 0; b < kBands; ++b) nBin_[b] = 0;
    for (int k = kLo_; k <= kHi_; ++k) ++nBin_[k < kB1_ ? 0 : k < kB2_ ? 1 : 2];
}

void ProgrammeSnrMeter::feed(const cf32* x, int n) {
    if (!on_ || n <= 0) return;
    if (resetReq_.exchange(false, std::memory_order_relaxed)) clear_();
    int i = 0;
    while (i < n) {
        if (skip_ > 0) { const int k = std::min(skip_, n - i); skip_ -= k; i += k; continue; }
        const int k = std::min(n_ - fill_, n - i);
        std::copy(x + i, x + i + k, buf_.begin() + fill_);
        fill_ += k; i += k;
        if (fill_ < n_) break;
        fill_ = 0; skip_ = hop_ - n_;
        frame_();
    }
}

/** The carrier: the strongest bin within ±300 Hz (or half the passband) of the dial, parabola-interpolated, and only if it
 *  stands 10 dB over the passband's median — no carrier (DSB-SC, a dead channel) = no measurement. */
void ProgrammeSnrMeter::acquire_() {
    for (int j = 0; j < n_; ++j) tmp_[(size_t)j] = buf_[(size_t)j] * win_[(size_t)j];
    fft_->forward(tmp_.data(), out_f_.data());
    const double bin = rate_ / n_;
    const int K = std::max(1, std::min((int)(300.0 / bin), kHi_ / 2));
    auto pw = [&](int k) { return std::norm(out_f_[(size_t)((k + n_) % n_)]); };
    int best = 0; float bp = -1.0f;
    for (int k = -K; k <= K; ++k) { const float p = pw(k); if (p > bp) { bp = p; best = k; } }
    std::vector<float> m; m.reserve((size_t)(2 * kHi_));
    for (int k = kLo_; k <= kHi_; ++k) { m.push_back(pw(k)); m.push_back(pw(-k)); }
    std::nth_element(m.begin(), m.begin() + (long)(m.size() / 2), m.end());
    if (!(bp > 10.0f * std::max(m[m.size() / 2], 1e-30f))) return;
    const double a = std::log(pw(best - 1) + 1e-30), b = std::log((double)bp + 1e-30), c = std::log(pw(best + 1) + 1e-30);
    const double den = a - 2.0 * b + c;
    const double d = den < 0.0 ? std::max(-0.5, std::min(0.5, 0.5 * (a - c) / den)) : 0.0;
    offHz_ = (best + d) * bin;
    ph_ = 0.0; cPrev_ = { 0.0, 0.0 }; lost_ = 0;
    acq_ = true;
}

void ProgrammeSnrMeter::frame_() {
    if (!acq_) { acquire_(); return; }
    // 1. derotate the carrier to DC; its phasor = the frame's window-weighted mean
    const double w = -2.0 * M_PI * offHz_ / rate_;
    std::complex<double> rot(std::cos(ph_), std::sin(ph_));
    const std::complex<double> step(std::cos(w), std::sin(w));
    std::complex<double> cs(0.0, 0.0);
    double pt = 0.0;
    for (int j = 0; j < n_; ++j) {
        const std::complex<double> z = std::complex<double>(buf_[(size_t)j]) * rot;
        tmp_[(size_t)j] = cf32((float)z.real(), (float)z.imag());
        cs += (double)win_[(size_t)j] * z; pt += win_[(size_t)j] * std::norm(z);
        rot *= step;
    }
    ph_ = std::remainder(ph_ + w * hop_, 2.0 * M_PI);
    const std::complex<double> c = cs / winSum_;
    const double pc = std::norm(c);
    pt /= winSum_;
    // 2. track it: the phase step between frames is the frequency error (unambiguous to ±rate/(2·hop) = ±5 Hz)
    if (!(pc > 0.1 * pt)) {                              // ★ a carrier this weak is no reference: skip, and re-find it if it stays gone
        if (++lost_ >= 10) { acq_ = false; lost_ = 0; }
        cPrev_ = { 0.0, 0.0 };
        return;
    }
    lost_ = 0;
    if (std::abs(cPrev_) > 0.0) offHz_ += 0.3 * std::arg(c * std::conj(cPrev_)) * rate_ / (2.0 * M_PI * hop_);
    cPrev_ = c;
    // 3. the carrier out, the window on, the FFT
    const cf32 cf((float)c.real(), (float)c.imag());
    for (int j = 0; j < n_; ++j) tmp_[(size_t)j] = (tmp_[(size_t)j] - cf) * win_[(size_t)j];
    fft_->forward(tmp_.data(), out_f_.data());
    // 4. per band: the total P and the QUADRATURE power 2·P_Q = P − Re{U·L·c*²}/|c|² — the mirrored cross-spectrum with its
    //    phase referenced to the carrier is P_I − P_Q (the programme is all in phase: an AM station's sidebands mirror)
    const std::complex<double> e = std::conj(c) * std::conj(c) / pc;
    const float er = (float)e.real(), ei = (float)e.imag();
    double q[kBands] = { 0, 0, 0 }, p[kBands] = { 0, 0, 0 };
    for (int k = kLo_; k <= kHi_; ++k) {
        const cf32 U = out_f_[(size_t)k], L = out_f_[(size_t)(n_ - k)];
        const float xr = U.real() * L.real() - U.imag() * L.imag(), xi = U.real() * L.imag() + U.imag() * L.real();
        const int bd = k < kB1_ ? 0 : k < kB2_ ? 1 : 2;
        const float pp = 0.5f * (std::norm(U) + std::norm(L));
        p[bd] += pp; q[bd] += pp - (xr * er - xi * ei);
    }
    const double a = std::max(0.025, 1.0 / (double)(frames_ + 1));    // ~4 s (10 frames/s); a running mean while it warms up
    for (int b = 0; b < kBands; ++b) {
        P_[b] += a * (p[b] - P_[b]);
        const double qb = std::max(q[b], 1e-6 * p[b]);
        Qs_[b] = frames_ == 0 ? qb : Qs_[b] + 0.3 * (qb - Qs_[b]);
        Qmin_[b] = std::min(Qmin_[b], Qs_[b]);
    }
    if (++sub_ >= 10) {                                                 // one second's minimum into the 8 s history
        for (int b = 0; b < kBands; ++b) { Qh_[histPos_][b] = Qmin_[b]; Qmin_[b] = 1e300; }
        histPos_ = (histPos_ + 1) % kHist; histN_ = std::min(kHist, histN_ + 1); sub_ = 0;
    }
    ++frames_;
    if (frames_ < 15) return;                                           // ★ 1.5 s of evidence before any reading
    double PT = 0, NT = 0, QT = 0, FT = 0;
    const double fl = floorDens_.load(std::memory_order_relaxed);
    for (int b = 0; b < kBands; ++b) {
        if (nBin_[b] <= 0) { band_[b].store(NAN, std::memory_order_relaxed); continue; }
        double nq = Qmin_[b];
        for (int h = 0; h < histN_; ++h) nq = std::min(nq, Qh_[h][b]);
        double nb = kMinBias * nq;                                      // the quadrature's floor = the noise, unless…
        // …the band's quadrature carries more than noise (a transmitter's incidental PM, a synchronous network's or a
        // skywave path's unmirrored sidebands — none of it reaches a coherent or envelope detector): the receiver's own
        // floor beside the channel (SnrPeakMeter), 3 dB of grace for in-band splatter, caps it
        QT += nb;
        if (fl > 0.0) { FT += fl * rate_ * winSq_ * nBin_[b]; nb = std::min(nb, kFloorGrace * fl * rate_ * winSq_ * nBin_[b]); }
        nb = std::max(nb, 1e-12 * P_[b] + 1e-30);
        band_[b].store(snrOf_(P_[b] - nb, nb), std::memory_order_relaxed);
        PT += P_[b]; NT += nb;
    }
    out_.store(NT > 0.0 ? snrOf_(PT - NT, NT) : NAN, std::memory_order_relaxed);
    quadOverFloor_.store(FT > 0.0 && QT > 0.0 ? (float)(10.0 * std::log10(QT / FT)) : NAN, std::memory_order_relaxed);
}

float ProgrammeSnrMeter::snrOf_(double s, double n) {
    if (!(n > 0.0)) return NAN;
    return (float)std::max(-20.0, std::min(80.0, 10.0 * std::log10(std::max(s, 1e-2 * n) / n)));
}

}  // namespace vibedsp
