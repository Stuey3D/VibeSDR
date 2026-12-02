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

void SnrPeakMeter::setup(double inRate, double pbLoHz, double pbHiHz, double flatHz) {
    if (on_ && inRate == inRate_ && pbLoHz == pbLo_ && pbHiHz == pbHi_ && flatHz == flat_) return;
    if (!(inRate > 0.0) || !(pbHiHz > pbLoHz) || !(flatHz > 0.0)) { disable(); return; }
    const bool sameRate = on_ && inRate == inRate_ && flatHz == flat_;
    inRate_ = inRate; pbLo_ = pbLoHz; pbHi_ = pbHiHz; flat_ = flatHz;
    // ★ The band we want to see: the passband plus a guard band either side — half the passband's width, at least 3 kHz.
    //   On AM the guard band is the ONLY place the noise shows (the sidebands fill the passband); on SSB the opposite
    //   sideband helps too. Bounded by what the input holds flat.
    const double edge = std::max(std::fabs(pbLoHz), std::fabs(pbHiHz));
    const double need = edge + std::max(3000.0, 0.5 * (pbHiHz - pbLoHz));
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
    const double nWant = fsM * 1.5 / kRbwHz;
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
        accS_.assign((size_t)n_, 0.0);
        accSN_ = 0;
        floorMin_ = NAN; floorPrev_ = NAN;
        // ★ out_ is KEPT until the next reading: a mode or width change must not drop the meter to its fallback scale
        // ★ 10th percentile of the mean of kFramesPerUpdate exponentials (χ² with 2K dof / 2K), Wilson–Hilferty: the
        //   noise MEAN sits this far above the percentile the floor reads. K = 12 → 1.85 dB (checked in test_snrpeak).
        const double nu = 2.0 * kFramesPerUpdate, z = -1.2815516;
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
    for (int i = 0; i < n_; ++i) { const double p = (double)std::norm(fftOut_[(size_t)i]); acc_[(size_t)i] += p; accS_[(size_t)i] += p; }
    if (++accN_ >= kFramesPerUpdate) update_();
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
    std::fill(acc_.begin(), acc_.end(), 0.0);
    accN_ = 0;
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
    // ★ the floor: every usable bin — passband AND guard band — but the peak's own skirt
    float* fl = db + N;
    int nf = 0;
    for (int i = N / 2 - use; i <= N / 2 + use; ++i) if (i < ip - 2 || i > ip + 2) fl[nf++] = db[i];
    if (nf < 8) { out_.store(NAN, std::memory_order_relaxed); return; }
    const int q = nf / 10;
    std::nth_element(fl, fl + q, fl + nf);
    const float fNow = fl[q];
    if (fNow <= -299.0f) { out_.store(NAN, std::memory_order_relaxed); return; }   // nothing there (an all-zero input)
    /* ★★ A SHORT MINIMUM — this reading and the one before (~1.5 s), NO slow rise. The guard band already gives the
     *  percentile its noise bins, so the minimum only has to ride out one window full of a burst. A slow rise (1 dB/s, as
     *  the waterfall-window estimate has) LAGS EVERY LEVEL CHANGE: on the RX888's raw IQ out, whose 8-bit normaliser
     *  climbs at 3 dB/s on an empty channel, the floor fell behind and pure noise read a "channel SNR" of 11 dB (23.5 MHz,
     *  12-02); the same shape follows any gain step up. */
    floorMin_ = std::isfinite(floorPrev_) && !floorFresh_ ? std::min(fNow, floorPrev_) : fNow;
    floorPrev_ = fNow;
    floorFresh_ = false;
    const float floorMean = floorMin_ + biasDb_;
    lastPk_ = pk; lastFloor_ = floorMean;
    const float snr = pk - floorMean + (float)(10.0 * std::log10(enbwHz() / kRbwHz));
    out_.store(std::max(0.0f, std::min(kMaxDb, snr)), std::memory_order_relaxed);
}

}  // namespace vibedsp
