// mains_notch.cpp — ★★ b101 ELECTRIC NOTCH (mains_notch.h has the why). Our own code, written from the method alone
// (synchronous detection of a harmonic series against one tracked reference phase; no third-party source consulted).
#include "mains_notch.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace vibedsp {

namespace {
constexpr double kTwoPi = 6.283185307179586;
inline double wrap(double p) { p = std::fmod(p, kTwoPi); return p < 0.0 ? p + kTwoPi : p; }
} // namespace

MainsNotch::MainsNotch() { configure(48000.0); }
MainsNotch::~MainsNotch() = default;

void MainsNotch::configure(double audioFs) {
    fs_ = audioFs >= 8000.0 ? audioFs : 48000.0;
    D_ = std::max(1, (int)std::lround(fs_ / 8000.0));
    fsd_ = fs_ / D_;
    // the analysis' decimating low-pass: Hann-windowed sinc, passband past kTopHz
    const double fc = std::min(3500.0, 0.44 * fsd_) / fs_;
    fir_.assign(kTaps, 0.0f);
    double sum = 0.0;
    for (int i = 0; i < kTaps; ++i) {
        const double m = i - (kTaps - 1) / 2.0;
        const double s = m == 0.0 ? 2.0 * fc : std::sin(kTwoPi * fc * m) / (M_PI * m);
        const double w = 0.5 - 0.5 * std::cos(kTwoPi * (i + 1) / (kTaps + 1));
        fir_[i] = (float)(s * w); sum += s * w;
    }
    for (auto& v : fir_) v = (float)(v / sum);
    hl_.assign(2 * kTaps, 0.0f);
    nA_ = 1024;
    while (nA_ < 1.6 * fsd_) nA_ <<= 1;       // ≈ 2 s at 8 kHz: 0.49 Hz bins
    hopA_ = nA_ / 2;
    ring_.assign(nA_, 0.0f); lin_.assign(nA_, 0.0f); win_.resize(nA_); pw_.assign(nA_ / 2 + 1, 0.0f);
    spec_.assign(nA_ / 2 + 1, cf32{});
    for (int i = 0; i < nA_; ++i) win_[i] = (float)(0.5 - 0.5 * std::cos(kTwoPi * i / nA_));
    fft_.reset(new RealFFT(nA_));
    alpha_ = (float)(1.0 - std::exp(-kTwoPi * kLpHz / fs_));
    dg_ = (float)(1.0 / (kRampS * fs_));
    beta_ = (float)(1.0 - std::exp(-kTwoPi * kPdHz / fs_));
    pllN_ = std::max(1, (int)std::lround(0.01 * fs_));
    tmp_.reserve(512);
    reset();
}

void MainsNotch::setGridHz(int hz) {
    const int g = hz == 60 ? 60 : 50;
    if (g == grid_) return;
    grid_ = g;
    reset();
}

void MainsNotch::reset() {
    for (auto& h : h_) h = Harm{};
    K_ = std::max(1, std::min(kMaxHarm, (int)std::floor(std::min((double)kTopHz, 0.42 * fsd_) / grid_)));
    f0_ = grid_; fl_ = 0.0; phi_ = 0.0; bootN_ = 0;
    std::fill(hl_.begin(), hl_.end(), 0.0f);
    hPos_ = 0; dPhase_ = 0;
    std::fill(ring_.begin(), ring_.end(), 0.0f);
    rPos_ = 0; rSince_ = 0; rFill_ = 0;
    pwFresh_ = true;
    pllCount_ = 0;
    nP_ = 0;
}

int MainsNotch::activeHarmonics() const {
    int k = 0;
    for (int q = 0; q < nP_; ++q) k += pk_[q] >= 0 && g_[q] > 0.0f;
    return k;
}

/** The lanes' state back into h_ (their estimates and gains). */
void MainsNotch::unpack_() {
    for (int q = 0; q < nP_; ++q) {
        if (pk_[q] < 0) continue;
        Harm& h = h_[pk_[q]];
        h.aLr = aLr_[q]; h.aLi = aLi_[q]; h.aRr = aRr_[q]; h.aRi = aRi_[q]; h.g = g_[q]; h.bLr = bLr_[q]; h.bLi = bLi_[q]; h.bRr = bRr_[q]; h.bRi = bRi_[q];
    }
}
/** Every harmonic estimating or still ramping down, into the lanes. A harmonic that has finished ramping out is idle. */
void MainsNotch::pack_() {
    unpack_();
    nP_ = 0;
    for (int i = 0; i < K_; ++i) {
        Harm& h = h_[i];
        if (h.state == 3 && h.g <= 0.0f) { h.state = 0; }
        if (h.state == 0) { h.aLr = h.aLi = h.aRr = h.aRi = h.bLr = h.bLi = h.bRr = h.bRi = 0.0f; h.g = 0.0f; continue; }
        const int q = nP_++;
        pk_[q] = i;
        aLr_[q] = h.aLr; aLi_[q] = h.aLi; aRr_[q] = h.aRr; aRi_[q] = h.aRi; g_[q] = h.g; bLr_[q] = h.bLr; bLi_[q] = h.bLi; bRr_[q] = h.bRr; bRi_[q] = h.bRi;
        step_[q] = h.state == 2 ? dg_ : -dg_;
    }
    while (nP_ & 3) {
        const int q = nP_++;
        pk_[q] = -1; aLr_[q] = aLi_[q] = aRr_[q] = aRi_[q] = bLr_[q] = bLi_[q] = bRr_[q] = bRi_[q] = 0.0f; g_[q] = 0.0f; step_[q] = 0.0f;
        zr_[q] = 1.0f; zi_[q] = 0.0f; wr_[q] = 1.0f; wi_[q] = 0.0f;
    }
}

/** ★★ THE PHASE-LOCKED LOOP (every ~10 ms). A received hum's phase WANDERS — multipath changes the path delay, and 50 Hz
 *  turns a millisecond into 0.3 rad (Stuart's 7.335: ±0.1…0.3 Hz over seconds, a line ±0.6 Hz wide). A fixed reference
 *  would need a wide notch to catch it; instead the reference FOLLOWS the line, and the notch stays narrow around it.
 *  Detector: each harmonic's fast (kPdHz) estimate against its slow one, arg(b·conj(A)) / k — how far the line has turned
 *  since the slow estimate saw it — weighted by SNR·k². Only lines standing ≥ 10 dB over the noise their estimate carries
 *  steer; with none (a fade), the reference COASTS at its last frequency. */
void MainsNotch::pll_(double T) {
    double num = 0.0, den = 0.0;
    for (int q = 0; q < nP_; ++q) {
        if (pk_[q] < 0) continue;
        const Harm& h = h_[pk_[q]];
        if (h.state != 2 || h.noise <= 0.0f) continue;
        const double ar = aLr_[q], ai = aLi_[q], br = bLr_[q], bi = bLi_[q];
        const double m2 = ar * ar + ai * ai;
        if (m2 < 10.0 * h.noise) continue;
        const double k = pk_[q] + 1;
        const double e = std::atan2(bi * ar - br * ai, br * ar + bi * ai) / k;
        const double w = std::min(m2 / h.noise, 1000.0) * k * k;
        num += w * e; den += w;
    }
    if (den <= 0.0) { fl_ *= 1.0 - std::min(1.0, T / 5.0); return; }   // nothing to steer by (a fade): coast, easing back to f0
    const double e = num / den;
    // second order, ζ = 0.707 — but its FREQUENCY is the loop's own offset (fl_), not f0: f0 is the grid's, which the
    // harmonics are FOUND by, and must not chase the wander (a loop that moved f0 itself walked it 0.3 Hz in a fade and
    // found "harmonic 43" in a steady 2.1 kHz tone). The offset hands itself to f0 over ~20 s, so a real grid drift
    // ends up in f0 and the wander does not.
    const double wn = kTwoPi * kPllHz * T;
    phi_ = wrap(phi_ + 1.414 * wn * e);
    fl_ += wn * wn * e / (kTwoPi * T);
    fl_ = std::max(-(double)kMaxDevHz, std::min((double)kMaxDevHz, fl_));
    const double hand = fl_ * std::min(1.0, T / 20.0);
    f0_ += hand; fl_ -= hand;
    f0_ = std::max(grid_ - (double)kMaxDevHz, std::min(grid_ + (double)kMaxDevHz, f0_));
}

// ── the analysis: which harmonics are there, and where f0 is ────────────────────────────────────────────────────────
void MainsNotch::analyse_() {
    for (int i = 0; i < nA_; ++i) lin_[i] = ring_[(rPos_ + i) % nA_] * win_[i];
    fft_->forward(lin_.data(), spec_.data());
    const int nb = nA_ / 2 + 1;
    /* ★★ THE JUDGEMENT IS MADE ON A RUNNING AVERAGE (τ ≈ kAvgS) of the spectrum, not on one window. A hum is there on
     *  average even while it fades in and out with the station (7.335: +21.7 dB over 70 s; one 2 s window ranged −1…+31);
     *  a voice's 100 Hz, a held note, a burst of programme near a harmonic is not (100 Hz on the same file: +1.7 dB on
     *  average, yet +12 dB in single windows for seconds at a time). Averaging also shrinks the noise's spread, so the
     *  threshold can sit where only a real line crosses it. */
    const float aw = pwFresh_ ? 1.0f : (float)std::min(1.0, (double)hopA_ / fsd_ / kAvgS);
    for (int b = 0; b < nb; ++b) {
        const float p = spec_[b].real() * spec_[b].real() + spec_[b].imag() * spec_[b].imag();
        pw_[b] += aw * (p - pw_[b]);
    }
    pwFresh_ = false;
    const double binHz = fsd_ / nA_;
    // each harmonic's own background: the median over ±22 Hz around it (the line is a few bins of ~90)
    double bg[kMaxHarm];
    const int half = (int)std::lround(22.0 / binHz);
    for (int i = 0; i < K_; ++i) {
        const int c = (int)std::lround((i + 1) * grid_ / binHz);
        const int lo = std::max(1, c - half), hi = std::min(nb - 1, c + half);
        tmp_.assign(pw_.begin() + lo, pw_.begin() + hi + 1);
        std::nth_element(tmp_.begin(), tmp_.begin() + tmp_.size() / 2, tmp_.end());
        bg[i] = std::max((double)tmp_[tmp_.size() / 2], 1e-30);
        // the same background in the canceller's own units (|A|², A = half a line's amplitude): a Hann FFT gives a line
        // of amplitude a a peak of (a·N/4)², the median of noise bins is 0.69 of their mean, and the one-pole's noise
        // bandwidth (π/2·kLpHz) is that fraction of the window's (1.5 bins)
        h_[i].noise = (float)(bg[i] / 0.69 * (4.0 / ((double)nA_ * nA_)) * (1.5707963 * kLpHz) / (1.5 * binHz) * (8.0 / 3.0));
    }
    const auto peakNear = [&](double fq, int span, int& at) -> double {
        const int c = (int)std::lround(fq / binHz);
        double p = 0.0; at = c;
        for (int b = std::max(1, c - span); b <= std::min(nb - 2, c + span); ++b) if (pw_[b] > p) { p = pw_[b]; at = b; }
        return p;
    };
    bool locked = false;
    for (int i = 0; i < K_; ++i) locked |= h_[i].state == 2;
    // 1) each harmonic's line: its strongest bin near k·f0 (the low harmonics ± the grid's possible drift, always — they are
    //    what f0 is measured by, so they must be found even where f0 is wrong; the high ones ±1 bin once locked), its
    //    prominence over its own background, and its interpolated frequency
    double fk[kMaxHarm], pk[kMaxHarm];
    unpack_();   // the estimates as they stand, for the coherence test below
    for (int i = 0; i < K_; ++i) {
        Harm& h = h_[i];
        const double k = i + 1;
        int at;
        const int span = (locked && i >= kLowK) ? 1 + (int)std::floor((0.1 + 0.02 * k) / binHz) : 1 + (int)std::floor(k * kMaxDevHz / binHz);
        const double p = peakNear(k * (f0_ + fl_), span, at);
        pk[i] = p;
        h.promDb = (float)(10.0 * std::log10(std::max(p, 1e-30) / bg[i]));
        fk[i] = 0.0;
        if (at >= 1 && at + 1 < nb) {
            const double a = std::log(pw_[at - 1] + 1e-30), b = std::log(pw_[at] + 1e-30), c = std::log(pw_[at + 1] + 1e-30);
            const double dd = a - 2.0 * b + c;
            const double off = dd < 0.0 ? std::max(-0.5, std::min(0.5, 0.5 * (a - c) / dd)) : 0.0;
            fk[i] = (at + off) * binHz;
        }
    }
    // 2) is each line a MAINS line? Strong, AND where a harmonic of the grid can be. The low harmonics (k ≤ kLowK): anywhere
    //    the grid's drift allows (k·grid ± k·kMaxDevHz) — they also MEASURE f0, so they must not depend on it; whether a
    //    candidate really sits on the reference is the coherence test's job (step 4). The high ones only once locked, and
    //    within ±(0.1 + 0.02·k) Hz of k·f0 (and coherent, with a lower one on — step 4).
    bool isLine[kMaxHarm];
    double num = 0.0, den = 0.0, best = 0.0;
    for (int i = 0; i < K_; ++i) {
        const double k = i + 1;
        const bool low = i < kLowK;
        const double tol = low ? k * kMaxDevHz : 0.1 + 0.02 * k;   // the average lags a drifting grid ~3 s (×k up here)
        const double ref = low ? k * grid_ : k * (f0_ + fl_);   // where the reference IS (the loop's offset included)
        isLine[i] = h_[i].promDb >= kEngageDb && fk[i] > 0.0 && std::fabs(fk[i] - ref) <= tol && (low || locked);
        if (isLine[i] && (low || h_[i].state >= 1)) {
            const double w = k * k * std::pow(10.0, h_[i].promDb / 10.0);
            num += w * fk[i] / k; den += w;
            best = std::max(best, (double)h_[i].promDb);
        }
    }
    // 3) f0: before a lock, the lines found say where it is; after, the loop holds it and the spectrum (~1 s late) only nudges
    //    its frequency
    if (den > 0.0) {
        const double fm = std::max(grid_ - (double)kMaxDevHz, std::min(grid_ + (double)kMaxDevHz, num / den));
        f0_ = locked ? f0_ + (best >= 15.0 ? 0.2 : 0.05) * (fm - f0_) : (bootN_ ? 0.5 * (f0_ + fm) : fm);
        bootN_ = locked ? 0 : bootN_ + 1;
    }
    // 4) each harmonic on its own, with hysteresis. ★ A HIGH harmonic (k > kLowK) alone is not hum: mains hum and buzz
    //    always carry low lines, while music in A440 puts exact lines ON the grid up high (A110's 5th harmonic is 550 Hz
    //    = 11 × 50; E's 660 Hz = 11 × 60). So above kLowK a harmonic may only switch IN while a low one is on.
    bool lowOn = false;
    for (int i = 0; i < std::min(K_, kLowK); ++i) lowOn |= h_[i].state == 2;
    for (int i = 0; i < K_; ++i) {
        Harm& h = h_[i];
        const bool hi = isLine[i], lo = h.promDb < kReleaseDb;
        switch (h.state) {
            case 0: if (hi) { h.state = 1; h.hits = 1; h.aLr = h.aLi = h.aRr = h.aRi = h.bLr = h.bLi = h.bRr = h.bRi = 0.0f; } break;
            case 1: {
                /* ★★ COHERENT WITH THE REFERENCE? A mains line sits ON k·f0 and holds its phase there, so its canceller's
                 *  estimate converges to the line's own amplitude (a/2: |A|² = 4·P/N² for a Hann peak P). A steady tone
                 *  NEAR k·f0 — a heterodyne, a held note a few tenths of a hertz off — spins the estimate and leaves it
                 *  small (< −6 dB of the line; −3 dB and two more hits above kLowK, where music's partials live). Only a coherent line
                 *  counts as a hit (held, not reset, while a fade hides it). */
                const double want = 4.0 * pk[i] / ((double)nA_ * nA_);
                const double got = (double)h.aLr * h.aLr + (double)h.aLi * h.aLi;
                if (!hi) h.state = 0;
                else if (i < kLowK ? got >= 0.25 * want && ++h.hits >= kEngageHits
                                   : lowOn && got >= 0.5 * want && ++h.hits >= kEngageHits + 2) { h.state = 2; h.miss = 0; }
                break;
            }
            case 2: {
                // gone from the average, OR gone from the canceller's own estimate (< 6 dB over the noise it carries — the
                // average remembers a line for tens of seconds; the estimate knows within a second). A leaky count: a
                // programme burst on the line (a voice's 100 Hz) only delays the release, it does not restart it
                const double got = (double)h.aLr * h.aLr + (double)h.aLi * h.aLi;
                if (lo || got < 4.0 * h.noise) { if (++h.miss >= kReleaseMiss) h.state = 3; } else h.miss = std::max(0, h.miss - 1);
                break;
            }
            case 3: if (hi) { h.state = 2; h.miss = 0; } break;
        }
    }
    pack_();
}

// ── the audio ───────────────────────────────────────────────────────────────────────────────────────────────────────
bool MainsNotch::process(float* l, float* r, int n) {
    if (!l || n <= 0) return false;
    const bool st = r != nullptr;
    bool wrote = false;
    const float al = alpha_, be = beta_;
    int i0 = 0;
    while (i0 < n) {
        const int B = std::min(64, n - i0);
        const double w = kTwoPi * (f0_ + fl_) / fs_;
        const double phi0 = phi_;
        if (nP_ > 0) {
            // the lanes' oscillators from the one reference phase (k·φ): exact at every chunk, coherent across harmonics
            bool any = false;
            for (int q = 0; q < nP_; ++q) {
                if (pk_[q] < 0) continue;
                const double k = pk_[q] + 1;
                const double p = wrap(k * phi0), wk = k * w;
                zr_[q] = (float)std::cos(p); zi_[q] = (float)std::sin(p);
                wr_[q] = (float)std::cos(wk); wi_[q] = (float)std::sin(wk);
                any |= g_[q] > 0.0f || step_[q] > 0.0f;
            }
            const int np = nP_;
            for (int s = 0; s < B; ++s) {
                const float x = l[i0 + s];
                const float y = st ? r[i0 + s] : 0.0f;
                float eL[4] = { 0, 0, 0, 0 }, eR[4] = { 0, 0, 0, 0 };
                for (int q = 0; q < np; q += 4) {
                    for (int j = 0; j < 4; ++j) {
                        const int u = q + j;
                        const float zr = zr_[u], zi = zi_[u];
                        // estimate: x·conj(z) through the one-pole low-pass — this sample included (no lag)
                        aLr_[u] += al * ( x * zr - aLr_[u]);
                        aLi_[u] += al * (-x * zi - aLi_[u]);
                        bLr_[u] += be * ( x * zr - bLr_[u]);   // …and the loop's fast one
                        bLi_[u] += be * (-x * zi - bLi_[u]);
                        const float g = std::min(1.0f, std::max(0.0f, g_[u] + step_[u]));
                        g_[u] = g;
                        eL[j] += g * (aLr_[u] * zr - aLi_[u] * zi);
                        if (st) {
                            aRr_[u] += al * ( y * zr - aRr_[u]);
                            aRi_[u] += al * (-y * zi - aRi_[u]);
                            bRr_[u] += be * ( y * zr - bRr_[u]);
                            bRi_[u] += be * (-y * zi - bRi_[u]);
                            eR[j] += g * (aRr_[u] * zr - aRi_[u] * zi);
                        }
                        zr_[u] = zr * wr_[u] - zi * wi_[u];
                        zi_[u] = zr * wi_[u] + zi * wr_[u];
                    }
                }
                if (any) {
                    l[i0 + s] = x - 2.0f * ((eL[0] + eL[1]) + (eL[2] + eL[3]));
                    if (st) r[i0 + s] = y - 2.0f * ((eR[0] + eR[1]) + (eR[2] + eR[3]));
                }
                // the analysis reads the INPUT, before anything was subtracted
                hl_[hPos_] = x; hl_[hPos_ + kTaps] = x;
                hPos_ = hPos_ + 1 == kTaps ? 0 : hPos_ + 1;
                if (++dPhase_ >= D_) {
                    dPhase_ = 0;
                    const float* hp = hl_.data() + hPos_;
                    float yd = 0.0f;
                    for (int t = 0; t < kTaps; ++t) yd += fir_[t] * hp[t];
                    ring_[rPos_] = yd; rPos_ = rPos_ + 1 == nA_ ? 0 : rPos_ + 1;
                    if (rFill_ < nA_) ++rFill_;
                    ++rSince_;
                }
            }
            wrote |= any;
            if ((pllCount_ += B) >= pllN_) { pll_(pllCount_ / fs_); pllCount_ = 0; }
        } else {
            // nothing estimating: only the analysis' decimator — not one sample is written
            for (int s = 0; s < B; ++s) {
                const float x = l[i0 + s];
                hl_[hPos_] = x; hl_[hPos_ + kTaps] = x;
                hPos_ = hPos_ + 1 == kTaps ? 0 : hPos_ + 1;
                if (++dPhase_ >= D_) {
                    dPhase_ = 0;
                    const float* hp = hl_.data() + hPos_;
                    float yd = 0.0f;
                    for (int t = 0; t < kTaps; ++t) yd += fir_[t] * hp[t];
                    ring_[rPos_] = yd; rPos_ = rPos_ + 1 == nA_ ? 0 : rPos_ + 1;
                    if (rFill_ < nA_) ++rFill_;
                    ++rSince_;
                }
            }
        }
        phi_ = wrap(phi0 + w * B);
        i0 += B;
        if (rSince_ >= hopA_ && rFill_ >= nA_) { rSince_ = 0; analyse_(); }
        // a harmonic that has ramped all the way out is dropped from the lanes at once
        if (nP_ > 0) { bool done = false; for (int q = 0; q < nP_; ++q) done |= pk_[q] >= 0 && step_[q] < 0.0f && g_[q] <= 0.0f && h_[pk_[q]].state == 3; if (done) pack_(); }
    }
    return wrote;
}

} // namespace vibedsp
