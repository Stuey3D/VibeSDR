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
    const size_t total = (size_t)n_ * 9 + (size_t)h_ * 2 + (size_t)kp_ * 21 + 64;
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
    c_ = take(kp_); g_ = take(kp_); gt_ = take(kp_); ga_ = take(kp_); gs_ = take(kp_); gw_ = take(kp_); flL_ = take(kp_); flR_ = take(kp_); nf_ = take(kp_);
    for (int i = 0; i < n_; ++i) win_[i] = (float)std::sqrt(0.5 - 0.5 * std::cos(2.0 * M_PI * i / n_));   // √Hann: PR at 50 %
    setParams(mode_ == Mode::Gentle ? kGentle : kStronger);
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
    aGs_ = onePole(kBlendS, hop);
    aCAtt_ = onePole(kCompAttS, hop); aCRel_ = onePole(kCompRelS, hop);
    floorRise_ = std::pow(10.0f, (float)(kCompFloorRiseDbS * hop / 10.0));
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
    const bool wasCoh = mode_ == Mode::Gentle || mode_ == Mode::Stronger || mode_ == Mode::SideBlend || mode_ == Mode::Comparator || mode_ == Mode::ComparatorBlend;
    mode_ = m;
    if (m == Mode::Gentle) setParams(kGentle);
    else if (m == Mode::Stronger || m == Mode::SideBlend || m == Mode::Comparator || m == Mode::ComparatorBlend) setParams(kStronger);   // the blend: Stronger's statistics
    custom_ = false;
    if (!wasCoh || m == Mode::Comparator || m == Mode::ComparatorBlend) reset();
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
    for (int b = 0; b < kp_; ++b) { pLL_[b] = pRR_[b] = xRe_[b] = xIm_[b] = 0.0f; g_[b] = ga_[b] = gs_[b] = 1.0f; }
    if (isComparator()) for (int b = 0; b < kp_; ++b) gs_[b] = 0.5f;
    compR_ = 0.5f; xPh_ = 0.0f;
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
        float t = p_.beta == 1.0f ? c : (p_.beta == 0.5f ? std::sqrt(c) : std::pow(c, p_.beta));
        t = std::max(floorLin_, t);
        gt_[b] = t;
        g_[b] += (t > g_[b] ? aUp_ : aDn_) * (t - g_[b]);
    }
    if (mode_ == Mode::SideBlend) { sideBlend_(b0, b1, (float)(cSum / (double)(b1 - b0 + 1))); return; }
    if (isComparator()) { weakStep_((float)(cSum / (double)(b1 - b0 + 1))); comparator_(b0, b1); return; }
    /* ★ DILATE, THEN SMOOTH — not [1 2 1] twice. Twice pulled a steady tone's gain to ~0.75 (−2.5 dB) from its
     *  floor-gain neighbours (test-binaural-coherence §4, 12-05): music is lines. Widening each gain peak by a bin first
     *  keeps a line at its own gain; the [1 2 1] still rounds every edge, so no lone bin flickers (musical noise). */
    dilate1(g_, gt_, K);         // gt_ is free now: reuse it as the scratch
    smooth121(gt_, ga_, K);
    weakStep_((float)(cSum / (double)(b1 - b0 + 1)));   // the measurement only (binCoh / weakness): Gentle / Stronger as ever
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
    synth_();
}

void BinauralCoherence::synth_() {
    const int N = n_, H = h_;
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
    weak_ = clamp01((kWeakHi - cohBins_) / (kWeakHi - kWeakLo));
}

/* ★★★ THE SIDE BLEND (Stuart 12-05: "coherence should only work on the hiss like the FM L+R blend for Noise Reduction").
 * Per bin, the MIDDLE M = (L + R) / 2 — where the programme is, the same in both sidebands — is NEVER touched; only the
 * SIDE S = (L − R) / 2, where the binaural hiss's difference lives, is blended toward mono: S × b, b 0 (mono) … 1 (as
 * received), like an FM stereo decoder's blend at low SNR. So no programme can be muffled or go underwater: the most
 * this can do to the programme is make a bin mono.
 *   b's target, per bin: the bin's de-biased √C (programme share) from kBlendLo (→ mono) to kBlendHi (→ full side),
 *   × (1 − the band's weakness) — a very weak programme blends the whole band to mono.
 *   b is slow (kBlendS both ways) and ±kBlendBins wide, so it never flickers; the fade guard eases it back to 1 (a
 *   fade stays binaural, as received).
 * The cost, honestly: hiss in the middle stays (half of the two ears' independent hiss — that is the listener's NR's,
 * NR last); a bin fully blended loses 3 dB of hiss per ear and its spread. */
void BinauralCoherence::sideBlend_(int b0, int b1, float cBins) {
    const int K = k_;
    weakStep_(cBins);
    guardStep_(b0, b1);
    const float ib = 1.0f / (1.0f - bias_), keep = 1.0f - weak_;
    for (int b = 0; b < K; ++b) {
        const float cd = std::max(0.0f, (c_[b] - bias_) * ib);
        const float t0 = clamp01((cd - kBlendLo) / (kBlendHi - kBlendLo)) * keep;
        // ★ frequency-weighted (Stuart 12-05: "lower frequency hiss is easier on the ears … aiming to remove the harsher
        //   stuff"): no blend under kBlendFLoHz, the full blend from kBlendFHiHz up, a ramp between
        const float hz = (float)b * rate_ / n_;
        const float wf = clamp01((hz - kBlendFLoHz) / (kBlendFHiHz - kBlendFLoHz));
        const float t = 1.0f - wf * (1.0f - t0);
        gs_[b] += (frames_ == 0 ? 1.0f : aGs_) * (t - gs_[b]);
    }
    boxMean(gs_, gw_, K, kBlendBins);
    double sb = 0.0;
    for (int b = 0; b < K; ++b) {
        gw_[b] += relax_ * (1.0f - gw_[b]);
        ga_[b] = std::sqrt(0.5f * (1.0f + gw_[b] * gw_[b]));   // the hiss each ear keeps (gainsHissOnly): Adaptive's credit
        if (b >= b0 && b <= b1) sb += gw_[b];
    }
    blendMean_ = (float)(sb / (double)(b1 - b0 + 1));
    meanGainDb_ = progGainDb_ = 0.0f;
    // M untouched, S × b: L' = M + bS, R' = M − bS  (DC and Nyquist packed in [0], [1])
    auto mix = [](float& l, float& r, float g) { const float m = 0.5f * (l + r), d = 0.5f * (l - r) * g; l = m + d; r = m - d; };
    mix(spL_[0], spR_[0], gw_[0]); mix(spL_[1], spR_[1], gw_[K - 1]);
    for (int b = 1; b < K - 1; ++b) { mix(spL_[2 * b], spR_[2 * b], gw_[b]); mix(spL_[2 * b + 1], spR_[2 * b + 1], gw_[b]); }
    synth_();
}

/* ★★★ THE SIDEBAND COMPARATOR (Stuart 12-05: "enhance the same thing in both sidebands, discard the stuff splattering
 * from the top and bottom" — and: a sideband can be PARTLY damaged, so it is an ATTENUATOR, never a switch; and a genuine
 * signal can fade deeper in one sideband than the other, so it is decided on COHERENCE, never on level).
 * Binaural AM: L = the lower sideband, R = the upper. Per bin, both ears get ONE combined bin:
 *     Y = (1 − w)·L + w·R,   w = the upper sideband's weight (soft, 0 … 1)
 * from a per-bin model of each ear: L = a·S + hiss + splatterL, R = b·S + hiss + splatterR —
 *   · hiss: the SAME floor N in both ears (one receiver, one filter): the lower of the two ears' slow minimum-tracked
 *     powers (kCompFloorRiseDbS), smoothed ±kCompRatioBins;
 *   · programme: what the two sidebands SHARE — the de-biased cross power |X|² = a²b²σ²; above-floor powers A = Pll − N,
 *     B = Prr − N. A pure selective fade has |X|² = A·B (coherence is scale-free: the faded side is still the same
 *     programme); anything short of that is power only ONE sideband carries — splatter or one-sided noise — and is put on
 *     the sideband with the larger above-floor power (the only consistent place: the identity Ir − Il = (B − A)(1 + |X|²/AB));
 *     it is scaled by the bin's INCOHERENCE (none above √C kCompIncHi), so a coherent unequal pair is always read as a fade;
 *   · weights: maximum-ratio combining, each ear ∝ its programme amplitude / its own residual power (hiss + its splatter):
 *     equal → ½ (the coherent average, −3 dB hiss, = mono SAM); a damaged sideband turned DOWN in proportion to the damage
 *     and still contributing what is usable; a sideband faded deeper → weight toward the STRONGER one (the programme's level
 *     holds through the fade). Programme amplitudes carry +N (regularised): a bin of hiss alone sits at ½.
 *   · w kept within [kCompWMin, 1 − kCompWMin] (no ear to zero unless it is essentially all interference: that is the
 *     floor's job too), toward an extreme in kCompAttS, back in kCompRelS, smoothed ±kCompWBins: no flicker, no pumping;
 *   · above an ear's own detector cut (AUTO BW — setEarEdgesHz) that ear is empty, not clean: the open ear is taken;
 *   · the fade guard (carrier dip / programme balance jump) reads every bin as a fade (no splatter is believed): the
 *     output stays combined, co-phased and leaning to the stronger sideband — never back to the ears as received. Every
 *     audio frequency.
 * NO Adaptive credit (gains() = unity): mono SAM halves the hiss the same way and is never credited. */
void BinauralCoherence::comparator_(int b0, int b1) {
    const int K = k_;
    guardStep_(b0, b1);
    const float ib = 1.0f / (1.0f - bias_);
    // the hiss floor: each ear's minimum-tracked smoothed power (falls fast, rises kCompFloorRiseDbS), the lower of the two
    for (int b = 0; b < K; ++b) {
        if (frames_ == 0) { flL_[b] = sLL_[b]; flR_[b] = sRR_[b]; }
        flL_[b] = sLL_[b] < flL_[b] ? flL_[b] + 0.3f * (sLL_[b] - flL_[b]) : flL_[b] * floorRise_;
        flR_[b] = sRR_[b] < flR_[b] ? flR_[b] + 0.3f * (sRR_[b] - flR_[b]) : flR_[b] * floorRise_;
        gt_[b] = kCompFloorK * std::min(flL_[b], flR_[b]);   // ★ over, never under: an underestimated floor reads a deep fade as splatter
    }
    for (int b = 0; b < K; ++b) {   // ★ the floor's minimum across ±kCompFloorBins (programme is lines, hiss is smooth) …
        float m = gt_[b];
        for (int j = std::max(0, b - kCompFloorBins); j <= std::min(K - 1, b + kCompFloorBins); ++j) m = std::min(m, gt_[j]);
        g_[b] = m;
    }
    boxMean(g_, nf_, K, kCompRatioBins);   // … then smoothed
    /* ★ …and never above the CLEANER ear's own incoherent power right now (min(Pll, Prr) − the shared part): under a strong
     *  programme the minimum tracker sits on the programme's quiet moments, far above the real hiss, and a floor that high
     *  hides a neighbour's splatter inside "hiss". Not below kCompFloorMinFrac of the tracker either (a deep selective fade
     *  makes the faded ear's residual read low; the fade guard and the coherence gate cover the rest). */
    {
        const float ib2 = 1.0f / (1.0f - bias_);
        for (int b = 0; b < K; ++b) {
            const float cd = std::max(0.0f, (c_[b] - bias_) * ib2);
            gt_[b] = std::max(0.0f, std::min(sLL_[b], sRR_[b]) - cd * std::sqrt(sLL_[b] * sRR_[b]));
        }
        boxMean(gt_, g_, K, kCompRatioBins);
        for (int b = 0; b < K; ++b) nf_[b] = std::min(nf_[b], std::max(g_[b], kCompFloorMinFrac * nf_[b]));
    }
    const float hzPerBin = (float)rate_ / n_;
    double wSum = 0.0, pxr = 0.0, pxi = 0.0;
    int nRej = 0, nMrc = 0;
    for (int b = 0; b < K; ++b) {
        const float pl = sLL_[b], pr = sRR_[b], N = std::max(nf_[b], 1e-30f);
        const float A = std::max(0.0f, pl - N), B = std::max(0.0f, pr - N);
        const float cd = std::max(0.0f, (c_[b] - bias_) * ib);
        const float x = cd * std::sqrt(pl * pr);                // de-biased |X|
        const float x2 = std::min(x * x, A * B);
        const float inc = clamp01((kCompIncHi - cd) / (kCompIncHi - kCompIncLo)) * (1.0f - relax_);   // the fade guard: all read as fade
        float a2, b2, il = 0.0f, ir = 0.0f;
        if (B >= A) { a2 = A; b2 = A > 0.0f ? x2 / A : 0.0f; ir = (B - b2) * inc; b2 = B - ir; }
        else        { b2 = B; a2 = B > 0.0f ? x2 / B : 0.0f; il = (A - a2) * inc; a2 = A - il; }
        const float al = std::sqrt(a2 + N), ar = std::sqrt(b2 + N);          // programme amplitudes, regularised
        const float wl = al / (N + il), wr = ar / (N + ir);
        float tgt = wr / (wl + wr);
        tgt = std::min(1.0f - kCompWMin, std::max(kCompWMin, tgt));
        const float hz = b * hzPerBin;
        const bool loCut = edgeLo_ > 0.0f && hz > edgeLo_ - 150.0f, hiCut = edgeHi_ > 0.0f && hz > edgeHi_ - 150.0f;
        if (loCut && !hiCut) tgt = 1.0f; else if (hiCut && !loCut) tgt = 0.0f;
        const float a = frames_ == 0 ? 1.0f : (std::fabs(tgt - 0.5f) > std::fabs(gs_[b] - 0.5f) ? aCAtt_ : aCRel_);
        gs_[b] += a * (tgt - gs_[b]);
        if (b >= b0 && b <= b1) {
            pxr += xRe_[b]; pxi += xIm_[b];
            // decisions (diagnostic): leaning AWAY from the louder ear = splatter rejection; TOWARD it = a fade's ratio combining
            if (std::fabs(gs_[b] - 0.5f) > 0.1f) { const bool towardLouder = (gs_[b] > 0.5f) == (pr > pl); if (towardLouder) ++nMrc; else ++nRej; }
        }
    }
    boxMean(gs_, gw_, K, kCompWBins);
    xPh_ = (float)(std::atan2(pxi, pxr) * 180.0 / M_PI);
    for (int b = 0; b < K; ++b) { ga_[b] = 1.0f; if (b >= b0 && b <= b1) wSum += gw_[b]; }
    compR_ = (float)(wSum / (double)(b1 - b0 + 1));
    fracRej_ = (float)nRej / (float)(b1 - b0 + 1); fracMrc_ = (float)nMrc / (float)(b1 - b0 + 1);
    blendMean_ = 1.0f; meanGainDb_ = progGainDb_ = 0.0f;
    /* ★★★ THE OUTPUT (Stuart 12-05: "the station should be anchored in the centre and any hiss / remaining artefacts from
     *  splatter etc goes to the individual ears"):
     *    Y = (1 − w)·L + w·R·u          the programme, combined — to BOTH ears equally: always centred, never wandering
     *    rL = L − βL·Y,  rR = R·u − βR·Y each ear minus its own programme share (β = ⟨ear·Y*⟩ / ⟨|Y|²⟩ from the smoothed
     *                                   spectra: what is left is uncorrelated with the programme — hiss, splatter leftovers)
     *    L' = Y + gL·rL,  R' = Y + gR·rR·u*   each residual back to its OWN ear, at its sideband's weight
     *                                   (g = width · min(1, 2·its weight): an ear turned down for splatter keeps its
     *                                   leftovers turned down by as much; a balanced bin is the ears as received)
     *  ★★ CO-PHASED: R is turned to L's phase (u, the smoothed L·R* phase) before it is combined — in a selective fade the
     *  two sidebands' programme drifts out of phase and a plain sum cancels it (mono SAM's "phasey" sound). The turn is
     *  only as sure as the bin's coherence: a hiss bin's phase is noise, so it is barely turned (u → 1). */
    const bool rb = mode_ == Mode::ComparatorBlend;
    const float hzB = (float)rate_ / n_;
    auto cmix = [this, rb, hzB](float& lr, float& li, float& rr, float& ri, int b, bool real) {
        const float w = gw_[b];
        const float cd = std::max(0.0f, (c_[b] - bias_) / (1.0f - bias_));
        float ur = 1.0f, ui = 0.0f;
        const float mag = std::sqrt(sRe_[b] * sRe_[b] + sIm_[b] * sIm_[b]);
        if (!real && mag > 1e-30f) {
            ur = (1.0f - cd) + cd * sRe_[b] / mag; ui = cd * sIm_[b] / mag;
            const float m = std::sqrt(ur * ur + ui * ui); if (m > 1e-12f) { ur /= m; ui /= m; } else { ur = 1.0f; ui = 0.0f; }
        }
        const float rur = rr * ur - ri * ui, rui = rr * ui + ri * ur;            // R·u
        const float yr = (1.0f - w) * lr + w * rur, yi = (1.0f - w) * li + w * rui;
        // smoothed statistics: X·u* (complex), Pll, Prr
        const float xr = sRe_[b] * ur + sIm_[b] * ui, xi = sIm_[b] * ur - sRe_[b] * ui;
        const float pll = sLL_[b], prr = sRR_[b];
        const float pyy = (1.0f - w) * (1.0f - w) * pll + w * w * prr + 2.0f * w * (1.0f - w) * xr + 1e-30f;
        const float blr = ((1.0f - w) * pll + w * xr) / pyy, bli = (w * xi) / pyy;                // ⟨L·Y*⟩ / ⟨|Y|²⟩
        const float brr = ((1.0f - w) * xr + w * prr) / pyy, bri = (-(1.0f - w) * xi) / pyy;      // ⟨Ru·Y*⟩ / ⟨|Y|²⟩
        const float rlr = lr - (blr * yr - bli * yi), rli = li - (blr * yi + bli * yr);
        const float rrr = rur - (brr * yr - bri * yi), rri = rui - (brr * yi + bri * yr);
        const float gL = width_ * std::min(1.0f, 2.0f * (1.0f - w)), gR = width_ * std::min(1.0f, 2.0f * w);
        const float bR = rrr * ur + rri * ui, bI = rri * ur - rrr * ui;            // rR · u*: back to R's own phase
        float elr = gL * rlr, eli = gL * rli, err = gR * bR, eri = gR * bI;        // each ear's residual, weighted
        if (rb) {   // ★★ ComparatorBlend: the residual's side × k — none under kBlendFLoHz, all of it (mono) from kBlendFHiHz up
            const float k = 1.0f - clamp01((b * hzB - kBlendFLoHz) / (kBlendFHiHz - kBlendFLoHz));
            const float mr = 0.5f * (elr + err), mi = 0.5f * (eli + eri), sr = 0.5f * (elr - err) * k, si = 0.5f * (eli - eri) * k;
            elr = mr + sr; eli = mi + si; err = mr - sr; eri = mi - si;
        }
        lr = yr + elr; li = yi + eli;
        rr = yr + err; ri = yi + eri;
    };
    { float z0 = 0.0f, z1 = 0.0f, z2 = 0.0f, z3 = 0.0f;
      cmix(spL_[0], z0, spR_[0], z1, 0, true); cmix(spL_[1], z2, spR_[1], z3, K - 1, true); }   // DC, Nyquist: real
    for (int b = 1; b < K - 1; ++b) cmix(spL_[2 * b], spL_[2 * b + 1], spR_[2 * b], spR_[2 * b + 1], b, false);
    synth_();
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
