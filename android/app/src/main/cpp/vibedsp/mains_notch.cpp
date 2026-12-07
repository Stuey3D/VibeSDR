// mains_notch.cpp — ★★ b101 ELECTRIC NOTCH (mains_notch.h has the why). Our own code, written from the method alone
// (synchronous detection of a harmonic series against one tracked reference phase; no third-party source consulted).
#include "mains_notch.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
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
    alpha_ = (float)(1.0 - std::exp(-kTwoPi * kJudgeHz / fs_));
    dg_ = (float)(1.0 / (kRampS * fs_));
    pSettle_ = (long)(1.5 * fs_);   // a re-centred band-stop settles 1.5 s beside the one heard
    beta_ = (float)(1.0 - std::exp(-kTwoPi * kPdHz / fs_));
    pllN_ = std::max(1, (int)std::lround(0.01 * fs_));
    tmp_.reserve(512);
    reset();
}

void MainsNotch::setWide(bool wide) {
    if (wide == wideAll_) return;
    wideAll_ = wide;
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
    std::fill(pN_, pN_ + kMaxHarm, -1L);
    nP_ = 0;
}

int MainsNotch::activeHarmonics() const {
    int k = 0;
    for (int q = 0; q < nP_; ++q) k += pk_[q] >= 0 && g_[q] > 0.0f;
    return k;
}

/** ★★ A lane's band-stop at fHz: the order-kOrder Butterworth low-pass prototype, low-pass → band-stop (edges ±kNotchHz),
 *  each s-plane pole matched to z (features of a hertz at 48 kHz: the mapping is exact to far below 0.01 dB); kSec
 *  biquads, zeros ON e^{±jω0T}, each normalised to unity at DC. Measured: −0.06 / −0.08 dB at ∓2 Hz, < −24 dB over
 *  ±0.6 Hz, 0.000 dB at the next harmonic. Re-designed only when the centre moves (the loop, a drifting grid). */
void MainsNotch::designBs_(int q, double fHz) {
    /* ★★ A RE-DESIGN IN PLACE JOLTS THE RESONANT STATES (a burst at the band's edges). So a band-stop being HEARD (g > 0)
     *  is never re-designed in place: once its line has moved kRedesignHz, a second one is designed at the new centre and
     *  run beside it (pending) until it has settled, and the two are swapped at a zero crossing of their difference —
     *  where they agree. In the shadow it is re-designed in place. */
    if (bqF_[q] > 0.0 && std::fabs(fHz - bqF_[q]) < (g_[q] > 0.0f ? kRedesignHz : 0.02)) return;
    if (bqF_[q] > 0.0 && g_[q] > 0.0f) {
        if (pN_[q] >= 0) return;   // one move at a time
        designInto_(fHz, pq0_[q], pq1_[q], pA1_[q], pA2_[q]);
        pF_[q] = fHz; pN_[q] = 0;
        std::memcpy(pL_[q], bqL_[q], sizeof pL_[q]); std::memcpy(pR_[q], bqR_[q], sizeof pR_[q]);   // a start near its own
        return;
    }
    bqF_[q] = fHz; pN_[q] = -1;
    designInto_(fHz, bq0_[q], bq1_[q], bqA1_[q], bqA2_[q]);
}

void MainsNotch::designInto_(double fHz, double* b0, double* b1, double* a1o, double* a2o) const {
    const double w0 = kTwoPi * fHz, bw = 2.0 * kTwoPi * kNotchHz, T = 1.0 / fs_;
    const double cz = std::cos(w0 * T);
    int k = 0;
    for (int i = 0; i < kOrder / 2; ++i) {
        const std::complex<double> p = std::polar(1.0, M_PI * (2.0 * i + kOrder + 1) / (2.0 * kOrder));
        const std::complex<double> a = bw / p, d = std::sqrt(a * a - 4.0 * w0 * w0);
        for (const std::complex<double> sp : { (a + d) * 0.5, (a - d) * 0.5 }) {
            const std::complex<double> zp = std::exp(sp * T);
            const double a1 = -2.0 * zp.real(), a2 = std::norm(zp);
            const double g = (1.0 + a1 + a2) / (2.0 - 2.0 * cz);
            b0[k] = g; b1[k] = -2.0 * cz * g; a1o[k] = a1; a2o[k] = a2;
            ++k;
        }
    }
}

/** The lanes' state back into h_ (their estimates and gains). */
void MainsNotch::unpack_() {
    for (int q = 0; q < nP_; ++q) {
        if (pk_[q] < 0) continue;
        Harm& h = h_[pk_[q]];
        h.aLr = aLr_[q]; h.aLi = aLi_[q]; h.aRr = aRr_[q]; h.aRi = aRi_[q]; h.g = g_[q]; h.nLr = nLr_[q]; h.nLi = nLi_[q];
        std::memcpy(h.bqL, bqL_[q], sizeof h.bqL); std::memcpy(h.bqR, bqR_[q], sizeof h.bqR); h.bqF = bqF_[q];
        h.pN = pN_[q]; h.pF = pF_[q]; h.pPrev = pPrev_[q];
        if (pN_[q] >= 0) { std::memcpy(h.pq[0], pq0_[q], sizeof h.pq[0]); std::memcpy(h.pq[1], pq1_[q], sizeof h.pq[1]); std::memcpy(h.pq[2], pA1_[q], sizeof h.pq[2]); std::memcpy(h.pq[3], pA2_[q], sizeof h.pq[3]); std::memcpy(h.pL, pL_[q], sizeof h.pL); std::memcpy(h.pR, pR_[q], sizeof h.pR); } h.bLr = bLr_[q]; h.bLi = bLi_[q]; h.bRr = bRr_[q]; h.bRi = bRi_[q];
    }
}
/** Every harmonic estimating or still ramping down, into the lanes. A harmonic that has finished ramping out is idle. */
void MainsNotch::pack_(bool fromLanes) {
    if (fromLanes) unpack_();   // (the analysis has unpacked already, and changed h_ since: its changes must stand)
    nP_ = 0;
    for (int i = 0; i < K_; ++i) {
        Harm& h = h_[i];
        if (h.state == 3 && h.g <= 0.0f) { h.state = 0; }
        if (h.state == 0) { const float pd = h.promDb; h = Harm{}; h.promDb = pd; continue; }
        const int q = nP_++;
        pk_[q] = i;
        aLr_[q] = h.aLr; aLi_[q] = h.aLi; aRr_[q] = h.aRr; aRi_[q] = h.aRi; g_[q] = h.g; nLr_[q] = h.nLr; nLi_[q] = h.nLi;
        std::memcpy(bqL_[q], h.bqL, sizeof h.bqL); std::memcpy(bqR_[q], h.bqR, sizeof h.bqR);
        bqF_[q] = -1.0; pN_[q] = -1; swapR_[q] = 0; if (h.bqF > 0.0) designBs_(q, h.bqF);
        pN_[q] = h.pN; pF_[q] = h.pF; pPrev_[q] = h.pPrev;   // a re-centring under way carries on
        if (h.pN >= 0) { std::memcpy(pq0_[q], h.pq[0], sizeof h.pq[0]); std::memcpy(pq1_[q], h.pq[1], sizeof h.pq[1]); std::memcpy(pA1_[q], h.pq[2], sizeof h.pq[2]); std::memcpy(pA2_[q], h.pq[3], sizeof h.pq[3]); std::memcpy(pL_[q], h.pL, sizeof h.pL); std::memcpy(pR_[q], h.pR, sizeof h.pR); }
        wide_[q] = wideAll_ ? 1 : 0; wideWant_[q] = wide_[q];   // the width is the mode's (setWide)   // ★ the SAME filter it had (a fresh design would jolt it) bLr_[q] = h.bLr; bLi_[q] = h.bLi; bRr_[q] = h.bRr; bRi_[q] = h.bRi;
        step_[q] = h.state == 2 ? dg_ : -dg_;
    }
    while (nP_ & 3) {
        const int q = nP_++;
        std::memset(bqL_[q], 0, sizeof bqL_[q]); std::memset(bqR_[q], 0, sizeof bqR_[q]); bqF_[q] = -1.0;
        pk_[q] = -1; nLr_[q] = nLi_[q] = 0.0f; wide_[q] = wideWant_[q] = 0; enL_[q] = enR_[q] = 0.0f; aLr_[q] = aLi_[q] = aRr_[q] = aRi_[q] = bLr_[q] = bLi_[q] = bRr_[q] = bRi_[q] = 0.0f; g_[q] = 0.0f; step_[q] = 0.0f;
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
        const double ar = nLr_[q], ai = nLi_[q], br = bLr_[q], bi = bLi_[q];   // the line's steady phase vs its fast one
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
    // (the loop's offset is NOT handed to f0 any more: the notch is centred on f0, and a wide band-stop needs a steady
    //  centre, not one that chases the wander — the analysis moves f0 with a real grid drift)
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
        // bandwidth (π/2·kJudgeHz — the narrow estimate's, which every judgement reads) is that fraction of the window's (1.5 bins)
        h_[i].noise = (float)(bg[i] / 0.69 * (4.0 / ((double)nA_ * nA_)) * (1.5707963 * kJudgeHz) / (1.5 * binHz) * (8.0 / 3.0));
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
        f0_ = locked ? f0_ + 0.2 * (fm - f0_) : (bootN_ ? 0.5 * (f0_ + fm) : fm);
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
            case 0: if (hi) { const float pd = h.promDb, nz = h.noise; h = Harm{}; h.promDb = pd; h.noise = nz; h.state = 1; h.hits = 1; } break;
            case 1: {
                /* ★★ COHERENT WITH THE REFERENCE? A mains line sits ON k·f0 and holds its phase there, so its canceller's
                 *  estimate converges to the line's own amplitude (a/2: |A|² = 4·P/N² for a Hann peak P). A steady tone
                 *  NEAR k·f0 — a heterodyne, a held note a few tenths of a hertz off — spins the estimate and leaves it
                 *  small (< −6 dB of the line; −3 dB and two more hits above kLowK, where music's partials live). Only a coherent line
                 *  counts as a hit (held, not reset, while a fade hides it). */
                const double want = 4.0 * pk[i] / ((double)nA_ * nA_);
                const double got = (double)h.nLr * h.nLr + (double)h.nLi * h.nLi;
                if (!hi) h.state = 0;
                else if (i < kLowK ? got >= 0.25 * want && ++h.hits >= kEngageHits
                                   : lowOn && got >= 0.5 * want && ++h.hits >= kEngageHits + 2) { h.state = 2; h.miss = 0; }
                break;
            }
            case 2: {
                // gone from the average, OR gone from the canceller's own estimate (< 6 dB over the noise it carries — the
                // average remembers a line for tens of seconds; the estimate knows within a second). A leaky count: a
                // programme burst on the line (a voice's 100 Hz) only delays the release, it does not restart it
                const double got = (double)h.nLr * h.nLr + (double)h.nLi * h.nLi;
                if (lo || got < 4.0 * h.noise) { if (++h.miss >= kReleaseMiss) h.state = 3; } else h.miss = std::max(0, h.miss - 1);
                break;
            }
            case 3: if (hi) { h.state = 2; h.miss = 0; } break;
        }
    }
    pack_(false);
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
            // each lane's band-stop, centred on k·(f0 + loop offset) (re-designed only when that moves)
            for (int q = 0; q < np; ++q) if (pk_[q] >= 0 && wide_[q]) designBs_(q, (pk_[q] + 1) * f0_);
            for (int s = 0; s < B; ++s) {
                const float x = l[i0 + s];
                const float y = st ? r[i0 + s] : 0.0f;
                // the JUDGES (from the input): the narrow estimate and the loop's fast one, four harmonics abreast
                for (int q = 0; q < np; q += 4) {
                    for (int j = 0; j < 4; ++j) {
                        const int u = q + j;
                        const float zr = zr_[u], zi = zi_[u];
                        nLr_[u] += al * ( x * zr - nLr_[u]);   // the NARROW one (kJudgeHz): coherence, release, the loop
                        nLi_[u] += al * (-x * zi - nLi_[u]);
                        bLr_[u] += be * ( x * zr - bLr_[u]);   // the loop's fast one
                        bLi_[u] += be * (-x * zi - bLi_[u]);
                        enL_[u] = 2.0f * (nLr_[u] * zr - nLi_[u] * zi);   // the NARROW canceller's line (a steady line's notch)
                        if (st) {
                            aRr_[u] += al * ( y * zr - aRr_[u]);         // (aR = the right channel's narrow estimate)
                            aRi_[u] += al * (-y * zi - aRi_[u]);
                            enR_[u] = 2.0f * (aRr_[u] * zr - aRi_[u] * zi);
                        }
                        zr_[u] = zr * wr_[u] - zi * wi_[u];
                        zi_[u] = zr * wi_[u] + zi * wr_[u];
                    }
                }
                /* THE NOTCH: each line's real band-stop, in SERIES (y ← y − g·(y − BS(y))) — a real filter on the real
                 *  signal, so its response is exactly the design (no image of the line through a baseband estimate, which
                 *  capped a complex canceller this wide at −30 dB and bent ±2 Hz by +0.24 dB). A lane still converging
                 *  (g = 0) filters in the shadow and changes nothing. */
                double yl = x, yr = y;
                for (int q = 0; q < np; ++q) {
                    if (pk_[q] < 0) continue;
                    const bool wide = wide_[q] != 0;
                    double v = yl;
                    if (wide) {
                        for (int k = 0; k < kSec; ++k) {
                            double* st2 = bqL_[q][k];
                            const double o = bq0_[q][k] * v + st2[0];
                            st2[0] = bq1_[q][k] * v - bqA1_[q][k] * o + st2[1];
                            st2[1] = bq0_[q][k] * v - bqA2_[q][k] * o;
                            v = o;
                        }
                        if (pN_[q] >= 0) {   // the re-centred band-stop, settling beside it (see designBs_)
                            double vp = yl;
                            for (int k = 0; k < kSec; ++k) {
                                double* st2 = pL_[q][k];
                                const double o = pq0_[q][k] * vp + st2[0];
                                st2[0] = pq1_[q][k] * vp - pA1_[q][k] * o + st2[1];
                                st2[1] = pq0_[q][k] * vp - pA2_[q][k] * o;
                                vp = o;
                            }
                            const double df = v - vp;
                            if (++pN_[q] > pSettle_ && (df == 0.0 || (df > 0.0) != (pPrev_[q] > 0.0))) {
                                std::memcpy(bq0_[q], pq0_[q], sizeof bq0_[q]); std::memcpy(bq1_[q], pq1_[q], sizeof bq1_[q]);
                                std::memcpy(bqA1_[q], pA1_[q], sizeof bqA1_[q]); std::memcpy(bqA2_[q], pA2_[q], sizeof bqA2_[q]);
                                std::memcpy(bqL_[q], pL_[q], sizeof bqL_[q]); std::memcpy(bqR_[q], pR_[q], sizeof bqR_[q]);
                                bqF_[q] = pF_[q]; pN_[q] = -1; v = vp; swapR_[q] = 1;
                            }
                            pPrev_[q] = df;
                        }
                    }
                    /* ★★ SWITCHED IN AND OUT AT A ZERO CROSSING of what it removes — not faded. A fade mixes the input with a
                     *  band-stop whose phase near its edges is far from the input's, and the mix dips there for as long as the
                     *  fade lasts (measured on 7.335: a 2 s fade left ±0.25 dB at ±2 Hz in a minute's average). At the instant
                     *  the removed part (the line, essentially) crosses zero the two signals agree: no click, no dip. */
                    {
                        const double dd = wide ? yl - v : (double)enL_[q];
                        if ((step_[q] > 0.0f && g_[q] < 1.0f) || (step_[q] < 0.0f && g_[q] > 0.0f)) {
                            if (dd == 0.0 || (dd > 0.0) != (bqPrev_[q] > 0.0)) g_[q] = step_[q] > 0.0f ? 1.0f : 0.0f;
                        }
                        bqPrev_[q] = dd;
                    }
                    const float g = g_[q];
                    if (!wide) {
                        // the NARROW canceller (a steady line): subtract its rebuilt line
                        yl -= g * enL_[q];
                        if (st) yr -= g * enR_[q];
                        continue;
                    }
                    yl -= g * (yl - v);
                    if (st) {
                        double vr = yr;
                        if (pN_[q] >= 0) {   // …the pending one's right channel settles too
                            double vp = yr;
                            for (int k = 0; k < kSec; ++k) {
                                double* st2 = pR_[q][k];
                                const double o = pq0_[q][k] * vp + st2[0];
                                st2[0] = pq1_[q][k] * vp - pA1_[q][k] * o + st2[1];
                                st2[1] = pq0_[q][k] * vp - pA2_[q][k] * o;
                                vp = o;
                            }
                        }
                        if (swapR_[q]) swapR_[q] = 0;   // (swapped this sample on the left's crossing: its states are the pending ones)
                        for (int k = 0; k < kSec; ++k) {
                            double* st2 = bqR_[q][k];
                            const double o = bq0_[q][k] * vr + st2[0];
                            st2[0] = bq1_[q][k] * vr - bqA1_[q][k] * o + st2[1];
                            st2[1] = bq0_[q][k] * vr - bqA2_[q][k] * o;
                            vr = o;
                        }
                        yr -= g * (yr - vr);
                    }
                }
                if (any) {
                    l[i0 + s] = (float)yl;
                    if (st) r[i0 + s] = (float)yr;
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

// ── C API (★★★ b103 — the apps' ELECTRIC NOTCH on a TEF's plain audio: VibeClientNr.kt / VibePowerModule.swift) ──────────
extern "C" {
void* vibe_mainsnotch_create(int sr) { auto* m = new vibedsp::MainsNotch(); m->configure(sr); return m; }
void  vibe_mainsnotch_destroy(void* h) { delete static_cast<vibedsp::MainsNotch*>(h); }
/** hz 50 / 60, wide 0 / 1 — a change resets (the class's own rule); r = nullptr for mono. */
void  vibe_mainsnotch_process(void* h, float* l, float* r, int n, int hz, int wide) {
    if (!h || !l || n <= 0) return;
    auto* m = static_cast<vibedsp::MainsNotch*>(h);
    if (m->gridHz() != hz) m->setGridHz(hz);
    if (m->wide() != (wide != 0)) m->setWide(wide != 0);
    m->process(l, r, n);
}
}
