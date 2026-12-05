// binaural_coherence.cpp — ★★ b102 Binaural AM coherence hiss filter. Design, rules and the reasons: binaural_coherence.h.
#include "binaural_coherence.h"
#include "third_party/pffft/pffft.h"

#include <algorithm>
#include <cstring>

namespace vibedsp {

namespace {
inline float clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
inline float onePole(double tauS, double stepS) { return tauS > 0.0 ? (float)(1.0 - std::exp(-stepS / tauS)) : 1.0f; }
// [1 2 1] / 4 across bins, edges mirrored — one pass, in → out (no aliasing between them)
void smooth121(const float* in, float* out, int k) {
    if (k < 3) { std::memcpy(out, in, sizeof(float) * (size_t)k); return; }
    out[0] = 0.5f * (in[0] + in[1]);
    for (int b = 1; b < k - 1; ++b) out[b] = 0.25f * (in[b - 1] + 2.0f * in[b] + in[b + 1]);
    out[k - 1] = 0.5f * (in[k - 2] + in[k - 1]);
}
// the larger of each bin and its two neighbours — a gain peak (a programme line) widened by one bin each side, so the
// smoothing after it cannot pull the line's own gain down toward its hissy neighbours'
void dilate1(const float* in, float* out, int k) {
    if (k < 2) { std::memcpy(out, in, sizeof(float) * (size_t)k); return; }
    out[0] = std::max(in[0], in[1]);
    for (int b = 1; b < k - 1; ++b) out[b] = std::max(in[b], std::max(in[b - 1], in[b + 1]));
    out[k - 1] = std::max(in[k - 2], in[k - 1]);
}
// a sliding ±w sum over bins (clamped at the ends), divided by the count — the frequency smoothing of the statistics
void boxMean(const float* in, float* out, int k, int w) {
    double s = 0.0; int lo = 0, hi = -1;
    for (int b = 0; b < k; ++b) {
        const int nlo = std::max(0, b - w), nhi = std::min(k - 1, b + w);
        while (hi < nhi) s += in[++hi];
        while (lo < nlo) s -= in[lo++];
        out[b] = (float)(s / (double)(hi - lo + 1));
    }
}
} // namespace

BinauralCoherence::BinauralCoherence(int sampleRate) { configure(sampleRate); }
BinauralCoherence::~BinauralCoherence() { freeAll_(); }

void BinauralCoherence::freeAll_() {
    if (fft_) { pffft_destroy_setup((PFFFT_Setup*)fft_); fft_ = nullptr; }
    if (mem_) { pffft_aligned_free(mem_); mem_ = nullptr; }
}

void BinauralCoherence::configure(int sampleRate) {
    freeAll_();
    rate_ = std::max(8000, std::min(192000, sampleRate));
    int n = 64;
    while (n < (int)std::lround(rate_ * 0.020)) n *= 2;   // ≈ 21 ms: 1024 at 48 kHz (VoiceNR's frame)
    n_ = n; h_ = n / 2; k_ = n / 2 + 1; kp_ = (k_ + 3) & ~3;
    fft_ = pffft_new_setup(n_, PFFFT_REAL);
    const size_t total = (size_t)n_ * 9 + (size_t)h_ * 2 + (size_t)kp_ * 20 + 64;
    mem_ = (float*)pffft_aligned_malloc(total * sizeof(float));
    std::memset(mem_, 0, total * sizeof(float));
    float* q = mem_;
    auto take = [&](size_t c) { float* r = q; q += (c + 3) & ~size_t(3); return r; };
    win_ = take(n_); inL_ = take(n_); inR_ = take(n_); olaL_ = take(n_); olaR_ = take(n_);
    fr_ = take(n_); spL_ = take(n_); spR_ = take(n_); work_ = take(n_);
    outL_ = take(h_); outR_ = take(h_);
    lRe_ = take(kp_); lIm_ = take(kp_); rRe_ = take(kp_); rIm_ = take(kp_);
    pLL_ = take(kp_); pRR_ = take(kp_); xRe_ = take(kp_); xIm_ = take(kp_);
    sLL_ = take(kp_); sRR_ = take(kp_); sRe_ = take(kp_); sIm_ = take(kp_);
    c_ = take(kp_); g_ = take(kp_); gt_ = take(kp_); ga_ = take(kp_); gs_ = take(kp_); gw_ = take(kp_); lc_ = take(kp_); wl_ = take(kp_);
    for (int i = 0; i < n_; ++i) win_[i] = (float)std::sqrt(0.5 - 0.5 * std::cos(2.0 * M_PI * i / n_));   // √Hann: PR at 50 %
    setParams(mode_ == Mode::Stronger ? kStronger : kGentle);
    custom_ = false;
    sideK_ = std::pow(10.0f, kSideReduceDb / 20.0f);
    reset();
}

void BinauralCoherence::setParams(const Params& p) {
    p_ = p; custom_ = true;
    const double hop = (double)h_ / rate_;
    aT_ = onePole(p_.tauS, hop);
    aUp_ = onePole(p_.upS, hop);
    aDn_ = onePole(p_.downS, hop);
    aRelIn_ = onePole(0.02, hop);
    aRelOut_ = onePole(1.2, hop);
    aRef_ = onePole(4.0, hop);
    aRefUp_ = onePole(0.5, hop);
    aRefSlow_ = onePole(20.0, hop);
    aWarm_ = onePole(0.3, hop);
    aWeak_ = onePole(kWeakTauS, hop);
    aGs_ = onePole(kWeakSmoothS, hop);
    floorLin_ = std::pow(10.0f, p_.floorDb / 20.0f);
    // de-bias: √C of pure noise averages ≈ 0.89 / √Neff; Neff = independent looks in the estimate — the one-pole's
    // equivalent length × the bins averaged, ÷ 1.5 for the √Hann frames' 50 % overlap / leakage correlation.
    const double nT = (2.0 - aT_) / aT_;
    const double neff = std::max(1.0, nT * (2 * p_.halfBins + 1) / 1.5);
    bias_ = (float)std::min(0.5, 0.89 / std::sqrt(neff));
    biasT_ = (float)std::min(0.6, 0.89 / std::sqrt(std::max(1.0, nT / 1.5)));   // the guard's band coherence: time-smoothed only
}

void BinauralCoherence::setMode(Mode m) {
    if (m == mode_) return;
    const bool wasCoh = mode_ == Mode::Gentle || mode_ == Mode::Stronger;
    mode_ = m;
    if (m == Mode::Gentle) setParams(kGentle);
    else if (m == Mode::Stronger) setParams(kStronger);
    custom_ = false;
    if (!wasCoh) reset();
}

void BinauralCoherence::setBinauralAmChain(bool on) {
    if (on == chain_) return;
    chain_ = on;
    reset();
}

void BinauralCoherence::reset() {
    if (!mem_) return;
    std::memset(inL_, 0, sizeof(float) * n_); std::memset(inR_, 0, sizeof(float) * n_);
    std::memset(olaL_, 0, sizeof(float) * n_); std::memset(olaR_, 0, sizeof(float) * n_);
    std::memset(outL_, 0, sizeof(float) * h_); std::memset(outR_, 0, sizeof(float) * h_);
    for (int b = 0; b < kp_; ++b) { pLL_[b] = pRR_[b] = xRe_[b] = xIm_[b] = 0.0f; g_[b] = ga_[b] = gs_[b] = 1.0f; lc_[b] = -1.0f; }
    cohBins_ = NAN; weak_ = 0.0f;
    pos_ = 0; frames_ = 0;
    carRef_ = balRef_ = NAN;
    relax_ = 0.0f; meanGainDb_ = progGainDb_ = 0.0f; cohNow_ = 0.0f;
}

void BinauralCoherence::process(float* l, float* r, int n) {
    if (!chain_ || mode_ == Mode::Off || n <= 0) return;   // ★★★ not Binaural AM → bit-identical
    if (mode_ == Mode::SideReduce) {
        const float k = sideK_;
        for (int i = 0; i < n; ++i) {
            const float m = 0.5f * (l[i] + r[i]), s = 0.5f * (l[i] - r[i]) * k;
            l[i] = m + s; r[i] = m - s;
        }
        return;
    }
    const int base = n_ - h_;
    for (int i = 0; i < n; ++i) {
        inL_[base + pos_] = l[i]; inR_[base + pos_] = r[i];
        l[i] = outL_[pos_]; r[i] = outR_[pos_];
        if (++pos_ == h_) { frame_(); pos_ = 0; }
    }
}

void BinauralCoherence::frame_() {
    const int N = n_, H = h_, K = k_;
    // ── analysis (√Hann), both ears ──
    for (int i = 0; i < N; ++i) fr_[i] = inL_[i] * win_[i];
    pffft_transform_ordered((PFFFT_Setup*)fft_, fr_, spL_, work_, PFFFT_FORWARD);
    for (int i = 0; i < N; ++i) fr_[i] = inR_[i] * win_[i];
    pffft_transform_ordered((PFFFT_Setup*)fft_, fr_, spR_, work_, PFFFT_FORWARD);
    std::memmove(inL_, inL_ + H, sizeof(float) * (N - H));
    std::memmove(inR_, inR_ + H, sizeof(float) * (N - H));
    // ordered real layout: [DC, Nyq, r1, i1, r2, i2, …]
    lRe_[0] = spL_[0]; lIm_[0] = 0.0f; lRe_[K - 1] = spL_[1]; lIm_[K - 1] = 0.0f;
    rRe_[0] = spR_[0]; rIm_[0] = 0.0f; rRe_[K - 1] = spR_[1]; rIm_[K - 1] = 0.0f;
    for (int b = 1; b < K - 1; ++b) {
        lRe_[b] = spL_[2 * b]; lIm_[b] = spL_[2 * b + 1];
        rRe_[b] = spR_[2 * b]; rIm_[b] = spR_[2 * b + 1];
    }
    // ── time-smoothed auto and cross spectra (plain loops over split arrays: they vectorise) ──
    const float a = frames_ == 0 ? 1.0f : aT_;
    for (int b = 0; b < K; ++b) {
        const float ll = lRe_[b] * lRe_[b] + lIm_[b] * lIm_[b];
        const float rr = rRe_[b] * rRe_[b] + rIm_[b] * rIm_[b];
        const float xr = lRe_[b] * rRe_[b] + lIm_[b] * rIm_[b];   // L · R*
        const float xi = lIm_[b] * rRe_[b] - lRe_[b] * rIm_[b];
        pLL_[b] += a * (ll - pLL_[b]); pRR_[b] += a * (rr - pRR_[b]);
        xRe_[b] += a * (xr - xRe_[b]); xIm_[b] += a * (xi - xIm_[b]);
    }
    // ── …and across ±halfBins ──
    const int w = p_.halfBins;
    boxMean(pLL_, sLL_, K, w); boxMean(pRR_, sRR_, K, w); boxMean(xRe_, sRe_, K, w); boxMean(xIm_, sIm_, K, w);
    // ── √C, de-biased, → target gain → asymmetric time smoothing ──
    const float ib = 1.0f / (1.0f - bias_);
    const int b0 = std::max(1, (int)std::lround(300.0 * N / rate_)), b1 = std::min(K - 1, (int)std::lround(3500.0 * N / rate_));
    double cSum = 0.0;
    for (int b = 0; b < K; ++b) {
        const float den = sLL_[b] * sRR_[b];
        const float num = sRe_[b] * sRe_[b] + sIm_[b] * sIm_[b];
        float c = den > 1e-30f ? std::sqrt(std::min(1.0f, num / den)) : 1.0f;   // silence: no evidence → no cut
        c_[b] = c;
        c = std::max(0.0f, (c - bias_) * ib);
        if (b >= b0 && b <= b1) cSum += c;
        lc_[b] = lc_[b] < 0.0f ? c : lc_[b] + aWeak_ * (c - lc_[b]);   // ★★ the bin's own long-term √C (~2 s): the local weakness
        float t = p_.beta == 1.0f ? c : (p_.beta == 0.5f ? std::sqrt(c) : std::pow(c, p_.beta));
        t = std::max(floorLin_, t);
        gt_[b] = t;
        g_[b] += (t > g_[b] ? aUp_ : aDn_) * (t - g_[b]);
    }
    /* ★ DILATE, THEN SMOOTH — not [1 2 1] twice. Twice pulled a steady tone's gain to ~0.75 (−2.5 dB) from its
     *  floor-gain neighbours (test-binaural-coherence §4, 12-05): music is lines. Widening each gain peak by a bin first
     *  keeps a line at its own gain; the [1 2 1] still rounds every edge, so no lone bin flickers (musical noise). */
    dilate1(g_, gt_, K);         // gt_ is free now: reuse it as the scratch
    smooth121(gt_, ga_, K);
    weakStep_((float)(cSum / (double)(b1 - b0 + 1)));
    // ── the fade guard: back off toward unity ──
    guardStep_(b0, b1);
    if (relax_ > 1e-4f) {
        const float e = 1.0f - relax_;
        for (int b = 0; b < K; ++b) ga_[b] = std::exp(e * std::log(std::max(ga_[b], 1e-6f)));
    }
    // diagnostics over the programme band
    {
        double pw = 0, pg = 0, xw = 0, xg = 0;
        for (int b = b0; b <= b1; ++b) {
            const double p = (double)pLL_[b] + pRR_[b], x = std::sqrt((double)xRe_[b] * xRe_[b] + (double)xIm_[b] * xIm_[b]);
            const double g2 = (double)ga_[b] * ga_[b];
            pw += p; pg += p * g2; xw += x; xg += x * g2;
        }
        meanGainDb_ = pw > 0 ? (float)(10.0 * std::log10(pg / pw)) : 0.0f;
        progGainDb_ = xw > 0 ? (float)(10.0 * std::log10(xg / xw)) : 0.0f;
    }
    // ── the same gain on both ears, synthesis, overlap-add ──
    spL_[0] *= ga_[0]; spL_[1] *= ga_[K - 1]; spR_[0] *= ga_[0]; spR_[1] *= ga_[K - 1];
    for (int b = 1; b < K - 1; ++b) {
        const float g = ga_[b];
        spL_[2 * b] *= g; spL_[2 * b + 1] *= g; spR_[2 * b] *= g; spR_[2 * b + 1] *= g;
    }
    const float sc = 1.0f / (float)N;
    pffft_transform_ordered((PFFFT_Setup*)fft_, spL_, fr_, work_, PFFFT_BACKWARD);
    for (int i = 0; i < N; ++i) olaL_[i] += fr_[i] * sc * win_[i];
    pffft_transform_ordered((PFFFT_Setup*)fft_, spR_, fr_, work_, PFFFT_BACKWARD);
    for (int i = 0; i < N; ++i) olaR_[i] += fr_[i] * sc * win_[i];
    std::memcpy(outL_, olaL_, sizeof(float) * H); std::memcpy(outR_, olaR_, sizeof(float) * H);
    std::memmove(olaL_, olaL_ + H, sizeof(float) * (N - H)); std::memset(olaL_ + (N - H), 0, sizeof(float) * H);
    std::memmove(olaR_, olaR_ + H, sizeof(float) * (N - H)); std::memset(olaR_ + (N - H), 0, sizeof(float) * H);
    ++frames_;
}

/* ★★ THE WEAK-SIGNAL BACK-OFF (Stuart 12-05, local5, a really weak AM station in Binaural + NR: "the underwater sound has
 * come back … its the binaural that is doing too much"). Below a certain SNR the coherence estimate is mostly its own
 * noise: per-bin gains wander from frame to frame (swirl, musical noise) and the cut stops telling programme from hiss —
 * measured on Caroline 648 with a +14 dB floor: programme −12.0 dB, hiss −12.0 dB, i.e. a pure level cut, no gain. So as
 * the signal weakens the filter, in turn:
 *   1. smooths its gain far harder — in time (up to kWeakSmoothS) and across frequency (up to ±kWeakBins), so nothing can
 *      flicker,
 *   2. cuts less deep (gain^(1 − w)),
 *   3. steps aside entirely (unity) and leaves the hiss to the listener's NR.
 * The measure, w (weakness() 0..1): the band's mean per-bin de-biased √C (binCoh(), ~2 s) — the share of the band the
 * filter can actually read — kWeakHi → 0 (as before), kWeakLo → 1 (aside). Strong and medium stations read well above
 * kWeakHi (Caroline 648 as captured, 6130): bit-for-bit the same path, w = 0. */
void BinauralCoherence::weakStep_(float cBins) {
    if (std::isnan(cohBins_)) cohBins_ = cBins;
    cohBins_ += (frames_ < (int)(1.5 * rate_ / h_) ? aWarm_ : aWeak_) * (cBins - cohBins_);
    weak_ = sWeakBackoffOffBench ? 0.0f : clamp01((kWeakHi - cohBins_) / (kWeakHi - kWeakLo));
    const int K = k_;
    if (sWeakBackoffOffBench) return;
    // the LOCAL weakness: each bin's long-term √C, ±kWeakBins wide — where the programme ends (a weak station's even
    // sidebands ~10 dB over the hiss to ±1.5 kHz, at the floor beyond: 630 kHz, Stuart 12-05) the upper bins read low
    // and their gain is HELD (smoothed hard) instead of flickering between kept and cut — the underwater swirl. The cut
    // there stays (it is hiss); only its wander goes. The band's weakness (weak_) is the floor of every bin's.
    boxMean(lc_, gw_, K, (int)kWeakBins);
    bool any = weak_ > 0.0f;
    const int bTop = std::min(K - 1, (int)std::lround(kWeakTopHz * n_ / rate_));   // above the AM audio band: nothing to hold
    for (int b = 0; b < K; ++b) {
        wl_[b] = b > bTop ? weak_ : std::max(weak_, clamp01((kWeakHi - gw_[b]) / (kWeakHi - kWeakLo)));
        any = any || wl_[b] > 0.0f;
    }
    if (!any) { for (int b = 0; b < K; ++b) gs_[b] = ga_[b]; return; }   // a strong station: as before, the smoother tracks
    // 1. time: a one-pole on the gain, its time constant growing with the bin's weakness (none at 0)
    for (int b = 0; b < K; ++b) gs_[b] += (1.0f + wl_[b] * (aGs_ - 1.0f)) * (ga_[b] - gs_[b]);
    // …and frequency: a box of ±kWeakBins, blended in by the bin's weakness
    boxMean(gs_, gw_, K, (int)kWeakBins);
    // 2–3. depth, by the BAND's weakness: gain^(1 − w) — unity at w = 1 (stepped aside: the listener's NR has it)
    const float e = 1.0f - weak_;
    for (int b = 0; b < K; ++b) {
        const float g = gs_[b] + wl_[b] * (gw_[b] - gs_[b]);
        ga_[b] = e <= 0.0f ? 1.0f : (e >= 1.0f ? g : std::exp(e * std::log(std::max(g, 1e-6f))));
    }
}

void BinauralCoherence::guardStep_(int b0, int b1) {
    // programme-band statistics from the time-smoothed spectra
    double plc = 0, prc = 0, xs = 0, gs = 0;
    for (int b = b0; b <= b1; ++b) {
        const double ll = pLL_[b], rr = pRR_[b];
        const double x = std::sqrt((double)xRe_[b] * xRe_[b] + (double)xIm_[b] * xIm_[b]);
        const double c2 = (double)c_[b] * c_[b];   // the bin's coherence (frequency-smoothed), not de-biased
        plc += c2 * ll; prc += c2 * rr; xs += x; gs += std::sqrt(ll * rr);
    }
    // power-weighted √C over the band, DE-BIASED for the time smoothing alone (pure noise reads ~0.2 raw — and a gate at
    // 0.25 on the raw value let noise's random balance trip the guard: the pure-noise run, 12-05)
    const float cohRaw = gs > 0 ? (float)(xs / gs) : 1.0f;
    const float coh = std::max(0.0f, (cohRaw - biasT_) / (1.0f - biasT_));
    const float bal = (float)(10.0 * std::log10((plc + 1e-20) / (prc + 1e-20)));
    cohNow_ = coh;
    if (!guard_) { relax_ = 0.0f; return; }
    // ★ WARM-UP (~1.5 s after a reset): the references learn fast (~0.3 s) and the guard does not vote — the first frames'
    //   statistics are a frame or two deep (their coherence reads high), and a reference taken from them made the guard
    //   see a "fade" on steady noise (found by the pure-noise run, 12-05)
    const bool warm = frames_ > (int)(1.5 * rate_ / h_);
    if (std::isnan(balRef_)) balRef_ = bal;
    // (1) the carrier, against its own recent level (rises in ~0.5 s, falls in ~4 s, frozen in a fade)
    float rc = 0.0f;
    if (std::isfinite(carrierDb_)) {
        if (std::isnan(carRef_)) carRef_ = carrierDb_;
        if (warm) rc = clamp01((carRef_ - carrierDb_ - 2.0f) / 4.0f);   // 2 dB down → starts; 6 dB down → fully off
        const float ac = !warm ? aWarm_ : relax_ < 0.5f ? (carrierDb_ > carRef_ ? aRefUp_ : aRef_) : aRefSlow_;
        carRef_ += ac * (carrierDb_ - carRef_);
    }
    // (2) the sidebands' PROGRAMME balance moving off its own recent balance — a selective fade (only with programme)
    float rb = 0.0f;
    if (warm && coh > 0.3f) rb = clamp01((std::fabs(bal - balRef_) - 1.0f) / 2.0f);   // 1 dB off → starts; 3 dB → fully off
    /* ✗ NOT a third sign: "coherence collapsing while the power holds". Tried 12-05 and dropped — the PLL's acquisition
     *  (unlocked = the envelope in both ears = coherence 1, then locked = the true split) and the envelope fallback in a
     *  deep fade both swing the band coherence with no fade of the programme, and it latched the guard on for 20 s on
     *  plain noise. A flat fade IS the carrier falling — (1) sees it directly. */
    const float tgt = std::max(rc, rb);
    relax_ += (tgt > relax_ ? aRelIn_ : aRelOut_) * (tgt - relax_);
    // the references learn at full speed only outside a fade (a fade must not become the new normal) — inside one, at
    // ~20 s, so a lasting change (a new path, a retimed carrier) is accepted in the end and the filter comes back
    const float ar = !warm ? aWarm_ : relax_ < 0.5f ? aRef_ : aRefSlow_;
    if (coh > 0.3f || !warm) balRef_ += ar * (bal - balRef_);
}

} // namespace vibedsp
