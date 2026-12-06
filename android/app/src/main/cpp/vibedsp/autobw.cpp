// VibeSDR V12 — auto bandwidth for SSB and CW (AutoPassband). Original VibeSDR code. See the class note in
// vibedsp.h for the design and docs/v12/AM-SYNC.md §11 for the measurements behind every constant here.
#include "vibedsp.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace vibedsp {

namespace {
// ★ The FIR's transition (Hz). Fixed, so the tap count never changes and every redesign is an in-place retune.
//   SSB: 150 Hz (264 Hamming taps at a 12 kHz channel). CW: 100 Hz (397 taps) — a CW skirt has to be steeper.
constexpr double kSsbTransHz = 150.0, kCwTransHz = 100.0;
constexpr double kSsbBandHz  = 100.0;     // SSB measurement band
constexpr double kSsbHiFloor = 2000.0;    // the top is never cut below this
constexpr double kSsbLoCeil  = 300.0;     // …and the bottom never above this
constexpr double kSsbCorrThr = 0.15;      // a band "belongs to this voice" at this envelope correlation (see the doc)
constexpr double kSsbCorrThrClean = 0.30; // ★★★ b103 CLEANER's top bands: twice the bar — a noise-filled band's correlation falls
constexpr double kCwSearchHz = 250.0;     // the tone is looked for this far either side of the beat note
constexpr double kCwHalfHz   = 150.0;     // ±150 Hz around it
constexpr float  kCwPeakOver = 4.0f;      // 6 dB over the median bin
// ★★ b101 SSB FADE HOLD (see fadeCheckSsb_). Levels are the core's log power (natural log; 1 = 4.34 dB).
constexpr int    kFadeRing    = 12;       // decision blocks (0.5 s each) the reference looks back over: 6 s
constexpr int    kFadeMinRing = 6;        // …and needs this many (3 s) before it judges anything
constexpr int    kFadeSpan    = 3;        // the core's envelope = its peak over the last 3 blocks (1.5 s): outlasts a pause
constexpr double kFadeDropDb  = 10.0;     // faded: that envelope this far under the reference peak…
constexpr double kFadeAboveDb = 8.0;      // …while still this far over the floor (voice there, but faded)
constexpr int    kFadeRecover = 2;        // decisions (1 s) the hold stays on after the last faded block
constexpr double kLnPerDb     = 0.230258509299;   // ln(10) / 10
/* ★★ b102 SSB MUSIC (see decideSsb_; Stuart 12-05, a music pirate in USB on 6110 kHz). Measured (tool-apb-replay, every
 * decision after the first 4 s): the core's syllabic modulation — RAF VOLMET 5450 p10 5.2 dB, 5505 p10 7.1, a weak QSO
 * on 5399 p10 1.4 (its noise-filled tail), test-auto-bw's pseudo-voices p1 2.3 (the S/N 0 dB case); the pirate p50 1.9,
 * p90 3.0. Low modulation alone is also weak speech in noise, so it is music only with a STRONG band pair under the core
 * that the core does not explain (≥ the core's own level per band, envelope correlation under kSsbCorrThr) — on the
 * pirate its bass, 0–200 Hz. */
constexpr int    kLowBands    = 5;        // the low edge is judged over 0–500 Hz
constexpr double kLowRiseDbS  = 2.0;      // the floor (each band's minimum) climbs back this fast, dB/s
constexpr double kLowOverDb   = 6.0;      // a low band holds something at this far over the floor (5 s mean, per bin)
constexpr double kLowCarrier  = 0.7;      // …a carrier: one bin a sharp peak in this share of the frames
constexpr double kLowNbrModDb = 5.0;      // …a neighbour: its own syllabic modulation this high (it and a band beside it)…
constexpr double kLowNbrRho   = 0.15;     // …while following the core less than this… (0.2 cut real 80 m voices' own bass, below)
constexpr int    kLowNbrHold  = 10;       // …and held so for 10 decisions (5 s) after: a neighbour does not leave between words
constexpr double kMusModLpS   = 0.06;     // the core's log power smoothed over 60 ms (frame noise out)…
constexpr double kMusModHpS   = 0.5;      // …less its own 0.5 s mean: what is left is syllables, not fades (~0.3–3 Hz)
constexpr double kMusModAvgS  = 4.0;      // its power averaged over 4 s
constexpr double kMusModDb    = 2.6;      // music under this (rms, dB)
constexpr double kMusStrongDb = 0.0;      // a band "strong" at the core's own level per band or above
constexpr int    kMusEnter    = 12;       // the verdict's score (+1 a music decision, −1 any other, 0…2×this): music at this (6 s net)…
constexpr int    kMusSpan     = 40;       // MUSIC: the edges read the last 40 decisions (20 s)
constexpr double kMusAboveDb  = 6.0;      // MUSIC: a top band kept by level when it stands this far over the floor (per bin)
constexpr double kMusTopStep  = 250.0;    // MUSIC: the top moves only when that 20 s median has moved this far…
constexpr int    kMusTopHold  = 20;       // …for this many decisions running (10 s)
int pow2Near(double x) { int n = 1; while (n * 2 <= x * 1.4142) n *= 2; return std::max(16, n); }
}

AutoPassband::AutoPassband() = default;
AutoPassband::~AutoPassband() = default;

void AutoPassband::configure(Kind k, double fs, double userHiHz) {
    kind_ = k; fs_ = fs;
    userHi_ = std::max(100.0, std::min(userHiHz, fs * 0.45));
    // the filter: one fixed length for this rate and kind
    const double tr = (k == Kind::CW ? kCwTransHz : kSsbTransHz) / fs;
    taps_ = (int)designLowpass(0.25, tr, false).size();
    std::vector<float> d((size_t)taps_, 0.0f); d[(size_t)taps_ / 2] = 1.0f;
    fir_ = std::make_unique<RealFir>(d, 1);
    curLo_ = 0.0f; curHi_ = 0.0f;
    // the measurement
    N_ = pow2Near(fs / (k == Kind::CW ? 12.0 : 50.0));
    fft_ = std::make_unique<RealFFT>(N_);
    buf_.assign((size_t)N_, 0.0f); frame_.assign((size_t)N_, 0.0f); spec_.assign((size_t)N_ / 2 + 1, cf32(0, 0));
    win_.resize((size_t)N_);
    for (int i = 0; i < N_; ++i) win_[(size_t)i] = (float)(0.5 - 0.5 * std::cos(2.0 * M_PI * i / N_));
    fps_ = (float)(fs / N_);
    decideEvery_ = std::max(1, (int)std::lround(0.5 * fps_));
    nBands_ = std::max(1, (int)std::ceil(std::min(userHi_, 6000.0) / kSsbBandHz));
    bandOf_.assign((size_t)N_ / 2 + 1, -1);
    for (int b = 0; b <= N_ / 2; ++b) {
        const double f = (double)b * fs / N_;
        const int band = (int)(f / kSsbBandHz);
        if (band < nBands_) bandOf_[(size_t)b] = band;
    }
    coreLo_ = 5; coreHi_ = std::min(nBands_, 15);            // 500–1500 Hz
    bandBins_.assign((size_t)nBands_, 0);
    for (int k : bandOf_) if (k >= 0) ++bandBins_[(size_t)k];
    aMom_ = 1.0 / (5.0 * fps_);
    aAvg_ = (float)(1.0 / (1.5 * fps_));
    retune();
}

void AutoPassband::setUserHi(double userHiHz) {
    const double u = std::max(100.0, std::min(userHiHz, fs_ * 0.45));
    if (std::fabs(u - userHi_) < 1.0) return;
    // ★ A new width is the listener's own act: the measurement is resized to it and every verdict starts again.
    configure(kind_, fs_, u);
}

void AutoPassband::retune() {
    fill_ = 0; frames_ = 0; sinceDecide_ = 0; nMeas_ = 0;
    bandP_.assign((size_t)nBands_, 0.0f);
    mB_.assign((size_t)nBands_, 0.0); mBB_.assign((size_t)nBands_, 0.0); mBC_.assign((size_t)nBands_, 0.0);
    mC_ = mCC_ = 0.0;
    avg_.assign((size_t)N_ / 2 + 1, 0.0f);
    pendTone_ = 0.0f; pendCount_ = 0; lostCount_ = 0;
    narrowVotes_ = 0; openVotes_ = 0;
    blkEc_.clear(); blkN_ = 0; blkPos_ = 0; holdLeft_ = 0; prevFaded_ = false;
    lowSm_.assign((size_t)nBands_, 0.0); lowMn_.assign((size_t)nBands_, 0.0);
    lowE1_.assign((size_t)kLowBands, 0.0); lowE2_.assign((size_t)kLowBands, 0.0); lowMod2_.assign((size_t)kLowBands, 0.0);
    lowPeak_.assign((size_t)N_ / 2 + 1, 0.0);
    for (int& h : lowNbrHold_) h = 0;
    musN_ = 0; musRun_ = 0; musMove_ = 0; musMod2_ = 0.0; music_ = false; musHeldHi_ = 0.0f; musPos_ = musFill_ = 0; st_.music = false;   // ★★ b102
    for (Moments& m : snap_) saveMoments_(m);
    st_.fadeHold = false; st_.coreDb = 0.0f;
    // ★★★ b101 opened past the listener's top (setBase): start AT their top, never at the wider ceiling
    if (kind_ == Kind::SSB && baseHi_() < userHi_) apply_(0.0f, (float)baseHi_());
    else apply_(0.0f, 0.0f);
}

void AutoPassband::setBase(double hz) {
    const double b = hz > 0.0 ? hz : 0.0;
    if (std::fabs(b - base_) < 1.0) return;
    const double before = baseHi_();
    base_ = b;
    // ★ the listener's own width moved under the ceiling: every verdict starts again, as setUserHi's do
    if (std::fabs(baseHi_() - before) >= 1.0 && fir_) retune();
}

void AutoPassband::apply_(float lo, float hi) {
    if (!fir_) return;
    const bool full = hi <= 0.0f || (hi >= (float)userHi_ - 1.0f && lo <= 0.0f);
    if (full) { lo = 0.0f; hi = 0.0f; }
    if (lo == curLo_ && hi == curHi_) return;
    std::vector<float> t;
    if (full) {
        t.assign((size_t)taps_, 0.0f); t[(size_t)taps_ / 2] = 1.0f;   // a pure delay — the same latency as a cut
    } else {
        const double tr = (kind_ == Kind::CW ? kCwTransHz : kSsbTransHz) / fs_;
        t = designLowpass(std::min(0.49, hi / fs_), tr, false);
        if (lo > 0.0f) {
            const std::vector<float> l = designLowpass(lo / fs_, tr, false);
            for (size_t i = 0; i < t.size() && i < l.size(); ++i) t[i] -= l[i];
        }
    }
    if ((int)t.size() != taps_ || !fir_->retune(t)) fir_ = std::make_unique<RealFir>(t, 1);
    curLo_ = lo; curHi_ = hi;
    st_.cut = !full;
    st_.baseHz = (float)baseHi_();
    st_.loHz = full ? 0.0f : lo;
    st_.hiHz = full ? (float)userHi_ : hi;
}

void AutoPassband::process(float* x, int n) {
    if (!fir_ || n <= 0) return;
    // ── measure the UNCUT audio ──
    int i = 0;
    while (i < n) {
        const int take = std::min(n - i, N_ - fill_);
        std::memcpy(buf_.data() + fill_, x + i, sizeof(float) * (size_t)take);
        fill_ += take; i += take;
        if (fill_ < N_) break;
        fill_ = 0;
        for (int k = 0; k < N_; ++k) frame_[(size_t)k] = buf_[(size_t)k] * win_[(size_t)k];
        fft_->forward(frame_.data(), spec_.data());
        if (kind_ == Kind::SSB) measureSsb_(spec_.data()); else measureCw_(spec_.data());
        ++frames_;
        if (++sinceDecide_ >= decideEvery_) {
            sinceDecide_ = 0;
            if (kind_ == Kind::SSB) fadeCheckSsb_();
            if (forceHi_ > 0.0f) apply_(forceLo_, forceHi_);
            else if (kind_ == Kind::SSB) decideSsb_(); else decideCw_();
        }
    }
    // ── then filter it ──
    if ((int)out_.size() < n + 1) out_.resize((size_t)n + 1);
    const int m = fir_->process(x, n, out_.data());
    std::memcpy(x, out_.data(), sizeof(float) * (size_t)std::min(m, n));
}

// ── SSB ──────────────────────────────────────────────────────────────────────────────────────────
void AutoPassband::measureSsb_(const cf32* X) {
    std::fill(bandP_.begin(), bandP_.end(), 0.0f);
    for (int b = 0; b <= N_ / 2; ++b) {
        const int band = bandOf_[(size_t)b];
        if (band >= 0) bandP_[(size_t)band] += X[b].real() * X[b].real() + X[b].imag() * X[b].imag();
    }
    float core = 0.0f;
    for (int b = coreLo_; b < coreHi_; ++b) core += bandP_[(size_t)b];
    const double eps = 1e-20;
    const double ec = std::log((double)core + eps);
    blkEc_.push_back(ec);
    /* ★★ b102 MUSIC: the core's SYLLABIC modulation. Speech is syllables and pauses (2–8 per second); a music programme
     *  is continuous. A fade is slower than the 0.5 s high-pass, so a deep QSB does not look like speech. The first
     *  second after a (re)start settles (a chain starts from silence). Read only by the music detector (decideSsb_). */
    {
        const int k = musN_++;
        if (k < (int)fps_) { musE1_ = musE2_ = ec; }
        else {
            musE1_ += (1.0 - std::exp(-1.0 / (kMusModLpS * fps_))) * (ec - musE1_);
            musE2_ += (1.0 - std::exp(-1.0 / (kMusModHpS * fps_))) * (musE1_ - musE2_);
            const double hp = musE1_ - musE2_;
            const int m = k - (int)fps_;
            const double am = m < 8 ? 1.0 / (m + 1) : std::max(1.0 / (kMusModAvgS * fps_), 1.0 / (m + 1));
            musMod2_ += am * (hp * hp - musMod2_);
        }
    }
    {   // ★★ b102 LOW EDGE measurements (lowEdge_)
        const int k = musN_ - 1;
        const double aS = 1.0 - std::exp(-1.0 / (0.25 * fps_)), rise = kLowRiseDbS * kLnPerDb / fps_;
        for (int b = 0; b < nBands_; ++b) {
            const double e = std::log((double)bandP_[(size_t)b] + eps);
            if (k == 0) { lowSm_[(size_t)b] = e; lowMn_[(size_t)b] = e; continue; }
            lowSm_[(size_t)b] += aS * (e - lowSm_[(size_t)b]);
            lowMn_[(size_t)b] = k <= (int)fps_ ? lowSm_[(size_t)b] : std::min(lowMn_[(size_t)b] + rise, lowSm_[(size_t)b]);
            if (b < kLowBands) {
                if (k < (int)fps_) { lowE1_[(size_t)b] = lowE2_[(size_t)b] = e; continue; }
                lowE1_[(size_t)b] += (1.0 - std::exp(-1.0 / (kMusModLpS * fps_))) * (e - lowE1_[(size_t)b]);
                lowE2_[(size_t)b] += (1.0 - std::exp(-1.0 / (kMusModHpS * fps_))) * (lowE1_[(size_t)b] - lowE2_[(size_t)b]);
                const double hp = lowE1_[(size_t)b] - lowE2_[(size_t)b];
                const int m = k - (int)fps_;
                const double am = m < 8 ? 1.0 / (m + 1) : std::max(1.0 / (kMusModAvgS * fps_), 1.0 / (m + 1));
                lowMod2_[(size_t)b] += am * (hp * hp - lowMod2_[(size_t)b]);
            }
        }
        const int kTop = std::min(N_ / 2 - 2, (int)(kLowBands * kSsbBandHz * N_ / fs_) + 1);
        const double aP = k < 8 ? 1.0 / (k + 1) : std::max(1.0 / (5.0 * fps_), 1.0 / (k + 1));
        auto P = [&](int j) { return (double)(X[j].real() * X[j].real() + X[j].imag() * X[j].imag()); };
        for (int j = 1; j <= kTop; ++j) {
            const double nb = std::max(j >= 2 ? P(j - 2) : P(j + 2), P(j + 2));
            const bool pk = P(j) >= P(j - 1) && P(j) >= P(j + 1) && P(j) > 10.0 * nb;
            lowPeak_[(size_t)j] += aP * ((pk ? 1.0 : 0.0) - lowPeak_[(size_t)j]);

        }
    }
    /* ★★★ b101 OPENED (setBase under a wider ceiling): the first 0.5 s after a (re)start stays out of the moments. A
     *  rebuilt chain starts from silence, and that rise from nothing is common to every band — measured: noise alone
     *  correlated 0.5–0.8 in every band for ~10 s after a start, which opened noise to 4.5 kHz. Capped, the old code
     *  exactly (nMeas_ == frames_). */
    if (baseHi_() < userHi_ && frames_ < (int)(0.5f * fps_)) return;
    const int fm = nMeas_++;
    const double a = fm < 8 ? 1.0 / (fm + 1) : std::max(aMom_, 1.0 / (fm + 1));
    mC_ += a * (ec - mC_); mCC_ += a * (ec * ec - mCC_);
    for (int b = 0; b < nBands_; ++b) {
        const double e = std::log((double)bandP_[(size_t)b] + eps);
        mB_[(size_t)b] += a * (e - mB_[(size_t)b]);
        mBB_[(size_t)b] += a * (e * e - mBB_[(size_t)b]);
        mBC_[(size_t)b] += a * (e * ec - mBC_[(size_t)b]);
    }
}

void AutoPassband::decideSsb_() {
    if (frames_ < (int)(3.0f * fps_)) return;                       // 3 s of evidence first
    const double vc = mCC_ - mC_ * mC_;
    if (!(vc > 1e-6)) return;
    std::vector<double> rho((size_t)nBands_, 0.0);
    for (int b = 0; b < nBands_; ++b) {
        const double vb = mBB_[(size_t)b] - mB_[(size_t)b] * mB_[(size_t)b];
        const double cv = mBC_[(size_t)b] - mB_[(size_t)b] * mC_;
        rho[(size_t)b] = vb > 1e-9 ? cv / std::sqrt(vb * vc) : 0.0;
    }
    /* ★★ NOTHING TO FIT TO, NOTHING CUT. With no voice the core's log power barely moves (noise alone: a variance
     *  of ~0.05 over a 1 kHz band; a talker's syllables and pauses: well over 1). Fitting a passband to noise would
     *  leave the next voice to arrive cut until the evidence caught up. */
    musicCheck_(rho);
    if (vc < 0.3) { propose_(0.0f, (float)baseHi_(), 0.0f); return; }   // ★★★ b101 the listener's own top (= userHi_ unless opened)
    /* ★★ A BAND COUNTS WHEN IT AND ITS INNER NEIGHBOUR BOTH CORRELATE. A three-band average leaked the voice
     *  outward — measured: 200–300 Hz kept for a 300 Hz transmitter, and a louder second talker's band at the top
     *  kept because the band below it was this voice's. Two in a row is as robust against one noisy band. */
    const int topFloor = (int)(kSsbHiFloor / kSsbBandHz);
    double hi = std::min(userHi_, kSsbHiFloor);
    const double thrTop = style_ == 1 ? kSsbCorrThrClean : kSsbCorrThr;   // ★★★ b103 the style (setStyle)
    for (int b = nBands_ - 1; b >= topFloor; --b)
        if (rho[(size_t)b] >= thrTop && rho[(size_t)b - 1] >= thrTop) { hi = std::min(userHi_, (b + 1) * kSsbBandHz + 75.0); break; }
    double lo = lowEdge_(rho, std::getenv("VIBE_APB_DEBUG") != nullptr);   // ★★★ b102 open unless something is in the way
    if (std::getenv("VIBE_APB_DEBUG")) {
        std::fprintf(stderr, "[apb] vc %.2f rho:", vc);
        for (int b = 0; b < nBands_; ++b) std::fprintf(stderr, " %d:%.2f", b, rho[(size_t)b]);
        std::fprintf(stderr, " -> %.0f-%.0f", lo, hi);
    }
    musicEdges_(lo, hi);
    if (std::getenv("VIBE_APB_DEBUG"))
        std::fprintf(stderr, " | music %d score %d mod %.2f dB -> %.0f-%.0f\n", music_ ? 1 : 0, musRun_, std::sqrt(musMod2_) / kLnPerDb, lo, hi);
    propose_((float)lo, (float)hi, 0.0f);
}

/* ★★★ b102 THE SSB LOW EDGE: OPEN UNLESS SOMETHING IS IN THE WAY (Stuart 12-05, after the 6110 kHz music pirate: "I'd
 *  say keep the bass unless something is right up against it like youd get in a congested SSB band" — "bass is the
 *  element that is most likely to stay on a fading signal"). Before b102 a bottom band was kept only while its envelope
 *  followed the voice core's; a fade breaks that, and a steady bass line never had it — the pirate's bass was cut to
 *  125–300 Hz 80 % of the time. Now a band under 500 Hz is KEPT unless one of these says it holds nothing of this
 *  station, or something else:
 *   • NOISE ONLY: its 5 s mean level (per FFT bin) under kLowOverDb over the floor — the lowest band's slow minimum
 *     (each band's 0.25 s level, its minimum climbing back kLowRiseDbS) — AND not following the core either. A voice
 *     transmitter's empty bottom. Correlation is only ever a reason to KEEP: a weak voice's skirt at 200–300 Hz is
 *     under 6 dB over the noise at S/N 6 and still this voice (test-auto-bw: cut to 300 Hz, 94 % kept, without it).
 *   • A CARRIER: a bin in it that is a sharp spectral peak (10 dB over the bins two away) in kLowCarrier of the frames
 *     (5 s) — a heterodyne or a carrier sat there. A bass line moves note to note; a pitch wanders.
 *   • A NEIGHBOUR: the band and one beside it speech-like by their OWN syllabic modulation (≥ kLowNbrModDb) yet not
 *     following this station's core (correlation under kLowNbrRho; the AGC alone lends unrelated speech 0.1–0.3) —
 *     someone else's audio crowding the bottom of a congested band. A fade cannot do this: a faded bass is steady (the
 *     pirate's 0–500 Hz bands: modulation never over 4.9 dB in 120 s, two side by side never over 4.4); a neighbour's
 *     speech 5–6 dB (test-auto-bw-music, 20 dB up). This station's own speech bands are 5.7–12 dB but follow the core.
 *     ★ CROWDED 80 m (Stuart 12-05, the Beast, LSB voices every few kHz, 13 dials over 3.640–3.732 MHz, 2848 decisions):
 *     real voices' OWN 0–300 Hz bands reach 5.0–5.6 dB of their own modulation at a correlation of 0.12–0.2 — at 0.2
 *     that cut two stations' own bass to 300 Hz for ~5 s, 3 times; at 0.15 never. No dial there had another station's
 *     audio in its bass region, so the neighbour half is proven only on the synthetic case: its margin is THIN (own bass
 *     up to 5.6 dB, a neighbour 5–6) and the correlation is what separates them.
 *  A carrier UNDER A BASS LINE is not seen (100 Hz bands of 1–2 FFT bins, the bass's harmonics beside it) — the bass is
 *  kept and the carrier left to the whistle notch, which is what Stuart's rule asks.
 *  The bottom is then where two kept bands in a row start (as before: 0 Hz under 100, never above 300 Hz), and at least
 *  100 Hz over a carrier / the top of a neighbour's band found under it.
 *  Measured, over the floor (p10/p50): the pirate's bass 0–200 Hz 10.6/12.5 and 10.2/15.4 dB; RAF VOLMET 5450 0–100 Hz
 *  −0.6/2.1 (its transmitter's empty bottom) then 100–500 Hz 8–21; the weak 5399 QSO 0–200 Hz −1.3…7.4. */
double AutoPassband::lowEdge_(const std::vector<double>& rho, bool dbg) {
    double F = 1e300;
    const int fTop = std::min(nBands_, (int)(baseHi_() / kSsbBandHz)) - 2;   // inside the passband (its skirt excluded)
    for (int b = 1; b < fTop; ++b) F = std::min(F, lowMn_[(size_t)b] - std::log((double)std::max(1, bandBins_[(size_t)b])));
    bool keep[kLowBands] = {};
    const bool settled = musN_ >= (int)((1.0 + kMusModAvgS) * fps_);   // the bands' own modulation has its 4 s (a start is no evidence)
    auto nbrLike = [&](int b) { return settled && b >= 0 && b < kLowBands && b < nBands_
                                       && std::sqrt(lowMod2_[(size_t)b]) / kLnPerDb >= kLowNbrModDb && rho[(size_t)b] < kLowNbrRho; };
    double above = 0.0;   // an interferer's top: the bottom goes at least 100 Hz over it (the FIR's skirt is 150 Hz wide)
    for (int b = 0; b < kLowBands && b < nBands_; ++b) {
        const double over = (mB_[(size_t)b] - std::log((double)std::max(1, bandBins_[(size_t)b])) - F) / kLnPerDb;
        double pk = 0.0, pkHz = 0.0;
        for (size_t j = 1; j < lowPeak_.size(); ++j)
            if (bandOf_[j] == b && lowPeak_[j] > pk) { pk = lowPeak_[j]; pkHz = (double)j * fs_ / N_; }
        const double mod = std::sqrt(lowMod2_[(size_t)b]) / kLnPerDb;
        const bool noise = (!(F < 1e299) || over < kLowOverDb) && rho[(size_t)b] < kSsbCorrThr, carrier = pk >= kLowCarrier,
                   nbrNow = nbrLike(b) && (nbrLike(b - 1) || nbrLike(b + 1));
        if (nbrNow) lowNbrHold_[b] = kLowNbrHold; else if (lowNbrHold_[b] > 0) --lowNbrHold_[b];
        const bool nbr = lowNbrHold_[b] > 0;
        keep[b] = !noise && !carrier && !nbr;
        if (carrier) above = std::max(above, pkHz + 100.0);
        if (nbr) above = std::max(above, (b + 1) * kSsbBandHz);
        if (dbg) std::fprintf(stderr, "%s %d: over %.1f pk %.2f mod %.1f rho %.2f%s%s%s |", b ? "" : "[low]", b, over, pk, mod,
                              rho[(size_t)b], noise ? " NOISE" : "", carrier ? " CARRIER" : "", nbr ? " NEIGHBOUR" : "");
    }
    double lo = kSsbLoCeil;
    for (int b = 0; b < (int)(kSsbLoCeil / kSsbBandHz) && b + 1 < kLowBands; ++b)
        if (keep[b] && keep[b + 1]) { lo = std::max(0.0, b * kSsbBandHz - 75.0); break; }
    if (lo < 100.0) lo = 0.0;
    if (lo > 0.0 || above > 0.0) lo = std::min(kSsbLoCeil, std::max(lo, above));
    if (dbg) std::fprintf(stderr, " -> %.0f\n", lo);
    return lo;
}

/* ★★ b102 IS THIS MUSIC? (Stuart 12-05: "Auto BW is opening and closing lots but its cutting the bass like it does for
 *  SSB Voice which on Voice is desired but on Music not so much" — a music pirate in USB on 6110 kHz, heavily fading,
 *  "the bass is the constant and its getting cut".) The voice rule keeps a band while its envelope follows the voice
 *  core's. A steady bass line does not follow the melody over it, so its correlation sits near zero (measured on the
 *  pirate: 0–300 Hz at −0.26…0.19 while 500–1500 Hz read 0.5–0.7 and the bass stood 4–10 dB over the core per band) —
 *  and it was cut to 300 Hz. The top, correlated only part of the time through the fading, was opened and cut again
 *  about 15 times a minute.
 *  Music, judged at each decision: the core's syllabic modulation under kMusModDb AND, UNDER the core (0–500 Hz), a pair
 *  of adjacent bands at least as strong as the core per band that the core does not explain (correlation under
 *  kSsbCorrThr) and STEADY (their own syllabic modulation under kLowNbrModDb) — a bass line. (Without "steady", a voice
 *  with a neighbour 20 dB up crowding 0–300 Hz was judged music: the AGC riding the neighbour flattens the core.) Only under the core: strong unexplained content ABOVE it is a neighbour, which the voice
 *  rule is there to cut (measured: a QSO on 5399 opened to 4.5 kHz, its noise tail beside a signal at 2.6–4 kHz, read
 *  as music for 7 s when the pair could be anywhere). Neither holds for speech: a talker's syllables set the
 *  modulation 5–8 dB, and speech's strong bands are its own (they correlate).
 *  The verdict is a SCORE, not a run: a fading bass dips under the core now and then (on the pirate a run of 12 broke
 *  four times in its first 30 s), so a music decision adds one and any other takes one away (0…24) — music at 12,
 *  speech again at 0 (6 s net either way). Speech never scores at all, and then every decision is exactly the code
 *  before: the voice recordings replay bit for bit, and test-auto-bw-music checks no speech case is ever judged music. */
void AutoPassband::musicCheck_(const std::vector<double>& rho) {
    const double coreBand = mC_ - std::log((double)std::max(1, coreHi_ - coreLo_));   // the core's level per band
    bool strong = false;
    for (int b = 0; b + 1 < std::min(coreLo_, nBands_) && !strong; ++b)   // ★ under the core only: a BASS LINE
        strong = rho[(size_t)b] < kSsbCorrThr && rho[(size_t)b + 1] < kSsbCorrThr
              && std::sqrt(lowMod2_[(size_t)b]) / kLnPerDb < kLowNbrModDb && std::sqrt(lowMod2_[(size_t)b + 1]) / kLnPerDb < kLowNbrModDb
              && mB_[(size_t)b] - coreBand >= kMusStrongDb * kLnPerDb && mB_[(size_t)b + 1] - coreBand >= kMusStrongDb * kLnPerDb;
    const bool cand = strong && musMod2_ < (kMusModDb * kLnPerDb) * (kMusModDb * kLnPerDb);
    musRun_ = std::max(0, std::min(2 * kMusEnter, musRun_ + (cand ? 1 : -1)));
    if (!music_ && musRun_ >= kMusEnter) { music_ = true; musHeldHi_ = 0.0f; musMove_ = 0; }
    else if (music_ && musRun_ == 0) music_ = false;
    st_.music = music_;
}

/* ★★ b102 MUSIC TOP. The voice rule's top is proposed as before; this only ever replaces it while music_. (The BOTTOM
 *  is lowEdge_'s for every programme — open unless something is in the way.)
 *   TOP, STEADY: the wider of the voice rule's top and a LEVEL top — the highest band that, with the one under it,
 *     stands kMusAboveDb over the floor (the quietest band above the core; levels per FFT bin, as a 100 Hz band holds
 *     one bin or two). The correlation alone wandered on a music programme: on test-auto-bw-music its 20 s median
 *     went 3.8 → 3.1 → 2.0 → 3.0 kHz with the melody's harmonics plainly there to 3.6 kHz. The level top only ever
 *     WIDENS it, and only over a floor that is the noise: where the programme fills the passband there is no band
 *     6 dB over the quietest one at the top, and where it is weak (the pirate: 2–4 dB over the noise above 1.2 kHz)
 *     the correlation's top stands. Then the median of that over the last 20 s, moved only when the median has stood
 *     kMusTopStep (250 Hz) or more from where the top is for 10 s running (on the pirate the median alone still
 *     swung 3975 ↔ 4275 Hz every 10–20 s). The correlation still decides where the programme ends, so the top
 *     never opens into noise or a neighbour the voice rule would not — it just stops chasing every fade.
 *  The record runs always (it costs 40 floats a side) so a verdict of music has its 20 s at once. */
void AutoPassband::musicEdges_(double& lo, double& hi) {
    if ((int)musHi_.size() != kMusSpan) { musHi_.assign(kMusSpan, 0.0f); musPos_ = musFill_ = 0; }
    (void)lo;   // the bottom is lowEdge_'s for every programme (b102 v2)
    double lvHi = hi;
    if (coreHi_ + 1 < nBands_) {
        std::vector<int> bins((size_t)nBands_, 0);
        for (int k : bandOf_) if (k >= 0) ++bins[(size_t)k];
        auto lev = [&](int b) { return mB_[(size_t)b] - std::log((double)std::max(1, bins[(size_t)b])); };
        double floorL = lev(coreHi_);
        for (int b = coreHi_ + 1; b < nBands_; ++b) floorL = std::min(floorL, lev(b));
        for (int b = nBands_ - 1; b > coreHi_; --b)
            if (lev(b) >= floorL + kMusAboveDb * kLnPerDb && lev(b - 1) >= floorL + kMusAboveDb * kLnPerDb) {
                lvHi = std::max(hi, std::min(userHi_, (b + 1) * kSsbBandHz + 75.0)); break;
            }
    }
    musHi_[(size_t)musPos_] = (float)lvHi;
    musPos_ = (musPos_ + 1) % kMusSpan; musFill_ = std::min(musFill_ + 1, kMusSpan);
    if (!music_) return;
    std::vector<float> h(musHi_.begin(), musHi_.begin() + musFill_);
    std::nth_element(h.begin(), h.begin() + (long)h.size() / 2, h.end());
    const float med = h[h.size() / 2];
    if (musHeldHi_ <= 0.0f) { musHeldHi_ = med; musMove_ = 0; }
    else if (std::fabs(med - musHeldHi_) < (float)kMusTopStep) musMove_ = 0;
    else if (++musMove_ >= kMusTopHold) { musHeldHi_ = med; musMove_ = 0; }
    hi = musHeldHi_;
}

/* ★★ NOT ON: a bench experiment, off unless setFadeHold(true) (Stuart 12-04: SSB AUTO's decisions stay as they are). On
 *  the 6190 kHz recordings it changed nothing that mattered: the cuts there were weak-signal ones, not fade-driven, and a
 *  flat fade correlates the top with the core rather than breaking it (test-auto-bw-fade has the figures).
 *  ★★★ b101 FADE HOLD (Stuart 12-04, a fading wide-audio SSB station on 6190 kHz). Each band is kept while its envelope
 *  correlates with the voice core's; in a fade the upper bands sink into the noise while the core is still heard, the
 *  correlation falls, four narrowing votes (2 s) cut the top — and after the fade the 5 s statistics take seconds more
 *  to recover, so the top stayed cut well past every fade.
 *  A FADE, judged at each decision (every 0.5 s block) on the core's own level: its ENVELOPE — the peak over the last
 *  three blocks (1.5 s) — ≥ 10 dB under the reference (the second-highest block peak of the last 6 s), while still
 *  ≥ 8 dB over the floor (the lowest block 20th percentile of those 6 s).
 *   • 1.5 s, not one block: a speech PAUSE is evidence — syllables and pauses are what the correlation is made of —
 *     and a single 0.5 s block straddling a pause looked faded (measured on RAF VOLMET 5450: 95 of 600 blocks). A
 *     pause seldom outlasts 1.5 s; a QSB fade that matters does.
 *   • over the floor: a fade (or a long pause) all the way to the floor puts the core AND the bands at the floor —
 *     harmless to the statistics. It is the PART fade that hurts: core still there, the top under the noise.
 *  The fade's blocks (all three of the first verdict, one per verdict after) are ROLLED BACK out of the moments, as if
 *  they never happened, and narrowing is not voted on while faded and for 1 s after (the edges, part-faded, are not
 *  caught). Widening is never held. The reference forgets in 6 s, so a station that simply gets quieter for good is
 *  held ~5 s at most. A signal that never fades this way runs exactly the old code: the moments and votes untouched. */
void AutoPassband::fadeCheckSsb_() {
    if (!fadeHoldOn_) { blkEc_.clear(); return; }
    if (blkEc_.empty()) return;
    double mx = blkEc_[0];
    for (double e : blkEc_) mx = std::max(mx, e);
    const size_t k = blkEc_.size() / 5;
    std::nth_element(blkEc_.begin(), blkEc_.begin() + (long)k, blkEc_.end());
    const double low = blkEc_[k];
    blkEc_.clear();
    bool faded = false;
    double ref = 0.0, floorL = 0.0, env = mx;
    const int n = std::min(blkN_, kFadeRing);
    if (n >= kFadeMinRing) {
        double hi1 = -1e300, hi2 = -1e300; floorL = 1e300;
        for (int i = 0; i < n; ++i) {
            const double m = blkMax_[i];
            if (m > hi1) { hi2 = hi1; hi1 = m; } else if (m > hi2) hi2 = m;
            floorL = std::min(floorL, blkLow_[i]);
        }
        ref = hi2;
        for (int j = 1; j < kFadeSpan; ++j) env = std::max(env, blkMax_[(blkPos_ - j + kFadeRing) % kFadeRing]);
        faded = ref - env >= kFadeDropDb * kLnPerDb && env - floorL >= kFadeAboveDb * kLnPerDb;
    }
    static const bool dbg = std::getenv("VIBE_APB_FADE_DEBUG") != nullptr;
    if (dbg) std::fprintf(stderr, "[apb-fade] max %.1f env %.1f low %.1f ref %.1f floor %.1f dB%s\n", mx / kLnPerDb, env / kLnPerDb,
                          low / kLnPerDb, ref / kLnPerDb, floorL / kLnPerDb, faded ? " FADED" : "");
    if (faded) {
        // the first verdict covers the whole envelope (3 blocks); later ones only this block (the rest is out already)
        loadMoments_(prevFaded_ ? snap_[0] : snap_[kFadeSpan - 1]);
        holdLeft_ = kFadeRecover + 1;
        narrowVotes_ = 0;
    } else if (holdLeft_ > 0) {
        --holdLeft_;
    }
    prevFaded_ = faded;
    blkMax_[blkPos_] = mx; blkLow_[blkPos_] = low;
    blkPos_ = (blkPos_ + 1) % kFadeRing; ++blkN_;
    st_.fadeHold = holdLeft_ > 0;
    st_.coreDb = (float)(mx / kLnPerDb);
    std::swap(snap_[2], snap_[1]); std::swap(snap_[1], snap_[0]);
    saveMoments_(snap_[0]);
}

/** ★ Widening is at once; narrowing needs four decisions running (2 s) and takes the widest of them. */
void AutoPassband::setKeep(float loHz, float hiHz) {
    if (loHz == keepLo_ && hiHz == keepHi_) return;
    keepLo_ = loHz; keepHi_ = hiHz;
    if (kind_ != Kind::SSB || keepHi_ <= 0.0f || !st_.cut) return;
    const float kHi = std::min(keepHi_, (float)userHi_);
    if (curLo_ > keepLo_ || (curHi_ > 0.0f && curHi_ < kHi)) apply_(std::min(curLo_, keepLo_), std::max(curHi_, kHi));
}

void AutoPassband::propose_(float lo, float hi, float tone) {
    if (kind_ == Kind::SSB && keepHi_ > 0.0f) {   // ★★★ b101 never inside the band a decoder needs
        lo = std::min(lo, keepLo_);
        hi = std::max(hi, std::min(keepHi_, (float)userHi_));
    }
    const float cLo = st_.cut ? curLo_ : 0.0f, cHi = st_.cut ? curHi_ : (float)userHi_;
    const bool wider = lo < cLo - 1.0f || hi > cHi + 1.0f;
    const bool narrower = lo > cLo + 1.0f || hi < cHi - 1.0f;
    st_.toneHz = tone;
    /* ★★★ b101 ABOVE THE LISTENER'S OWN TOP (opened outside the amateur bands, setBase): widening there is CONFIRMED like a
     *  narrowing — four decisions running (2 s), going to the narrowest of them. At once, noise alone opened 2.7 → 4.5 kHz
     *  for 12 s (a chance correlation of two top bands over the first seconds' short statistics; test-auto-bw-open).
     *  Widening up to the listener's top stays at once. Never reached when not opened (the base IS the ceiling). */
    const float baseHi = (float)baseHi_();
    if (kind_ == Kind::SSB && wider && hi > std::max(cHi, baseHi) + 1.0f) {
        if (openVotes_ == 0) openHi_ = hi; else openHi_ = std::min(openHi_, hi);
        if (++openVotes_ < 4) {
            const float upTo = std::max(cHi, std::min(hi, baseHi));
            if (lo < cLo - 1.0f || upTo > cHi + 1.0f) { apply_(std::min(lo, cLo), upTo); narrowVotes_ = 0; }
            return;
        }
        hi = std::max(openHi_, cHi);
        openVotes_ = 0;
    } else openVotes_ = 0;
    if (wider) {
        // widen the edge that asked at once; an edge that would narrow keeps its place
        apply_(std::min(lo, cLo), std::max(hi, cHi));
        narrowVotes_ = 0;
        return;
    }
    if (!narrower) { narrowVotes_ = 0; return; }
    if (st_.fadeHold) { narrowVotes_ = 0; return; }   // ★★★ b101 a fade is no evidence for a narrower voice
    if (narrowVotes_ == 0) { narrowLo_ = lo; narrowHi_ = hi; }
    else { narrowLo_ = std::min(narrowLo_, lo); narrowHi_ = std::max(narrowHi_, hi); }
    if (++narrowVotes_ >= 4) { apply_(narrowLo_, narrowHi_); narrowVotes_ = 0; }
}

// ── CW ───────────────────────────────────────────────────────────────────────────────────────────
void AutoPassband::measureCw_(const cf32* X) {
    const float a = frames_ < 4 ? 1.0f / (float)(frames_ + 1) : std::max(aAvg_, 1.0f / (float)(frames_ + 1));
    for (int b = 0; b <= N_ / 2; ++b) {
        const float p = X[b].real() * X[b].real() + X[b].imag() * X[b].imag();
        avg_[(size_t)b] += a * (p - avg_[(size_t)b]);
    }
}

void AutoPassband::decideCw_() {
    if (frames_ < (int)(2.0f * fps_)) return;
    const double binHz = fs_ / N_;
    const int kLo = std::max(1, (int)(100.0 / binHz)), kHi = std::min(N_ / 2 - 1, (int)((userHi_ - 100.0) / binHz));
    if (kHi - kLo < 8) return;
    std::vector<float> tmp(avg_.begin() + kLo, avg_.begin() + kHi + 1);
    std::nth_element(tmp.begin(), tmp.begin() + (long)tmp.size() / 2, tmp.end());
    const float floorP = std::max(tmp[tmp.size() / 2], 1e-30f);
    auto S = [&](int k) { return (avg_[(size_t)k - 1] + avg_[(size_t)k] + avg_[(size_t)k + 1]) * (1.0f / 3.0f); };
    const double centre = userHi_ * 0.5;
    const int sLo = std::max(kLo, (int)((centre - kCwSearchHz) / binHz)), sHi = std::min(kHi, (int)((centre + kCwSearchHz) / binHz) + 1);
    /* ★★★ THE PEAK NEAREST THE BEAT NOTE, NOT THE LOUDEST. The listener put the station they want on the beat
     *  note; the loudest tone in reach can be a neighbour. Measured: "strongest within ±250 Hz" locked onto a
     *  neighbour 6 dB louder 250 Hz away and scored −17.5 dB. A peak is a local maximum ≥ 6 dB over the median bin. */
    int best = -1; float bestS = 0.0f; double bestD = 1e9;
    for (int k = std::max(sLo, kLo + 1); k <= std::min(sHi, kHi - 1); ++k) {
        const float s = S(k);
        if (s < kCwPeakOver * floorP || s < S(k - 1) || s < S(k + 1)) continue;
        const double d = std::fabs(k * binHz - centre);
        if (d < bestD - 1e-9) { bestD = d; best = k; bestS = s; }
    }
    /* ★★ HOLD THE TONE YOU HAVE. While a cut is in place and its tone is still there (a peak within 40 Hz of it), it
     *  is kept — measured on 40 m at night: without this, a pause in the wanted signal re-centred the passband on a
     *  neighbour 300 Hz up for a few seconds. A cut tone that has gone for 3 s widens to the full passband first;
     *  only from there is a new tone taken. */
    if (st_.cut && st_.toneHz > 0.0f) {
        int keep = -1; float keepS = 0.0f;
        for (int k = std::max(kLo + 1, (int)((st_.toneHz - 40.0) / binHz)); k <= std::min(kHi - 1, (int)((st_.toneHz + 40.0) / binHz) + 1); ++k) {
            const float s = S(k);
            if (s >= kCwPeakOver * floorP && s >= S(k - 1) && s >= S(k + 1) && s > keepS) { keepS = s; keep = k; }
        }
        if (keep < 0) {
            if (++lostCount_ >= 6) { apply_(0.0f, 0.0f); lostCount_ = 0; st_.toneHz = 0.0f; pendCount_ = 0; }
            return;
        }
        best = keep; bestS = keepS; pendCount_ = std::max(pendCount_, 1); pendTone_ = st_.toneHz;
    }
    const bool here = best > 0 && bestS >= kCwPeakOver * floorP;
    if (!here) {
        pendCount_ = 0;
        // ★ the tone has gone: after 3 s, back to the listener's full CW passband
        if (st_.cut && ++lostCount_ >= 6) { apply_(0.0f, 0.0f); lostCount_ = 0; st_.toneHz = 0.0f; }
        return;
    }
    lostCount_ = 0;
    // parabolic peak on the smoothed spectrum
    double tone = best * binHz;
    { const double y0 = S(best - 1 > kLo ? best - 1 : best), y1 = bestS, y2 = S(best + 1 < kHi ? best + 1 : best);
      const double den = y0 - 2.0 * y1 + y2; if (den < 0.0) tone += binHz * 0.5 * (y0 - y2) / den; }
    if (pendCount_ > 0 && std::fabs(tone - pendTone_) <= 30.0) { ++pendCount_; pendTone_ = (float)(0.5 * (pendTone_ + tone)); }
    else { pendTone_ = (float)tone; pendCount_ = 1; return; }
    if (pendCount_ < 2) return;
    // ★ a neighbour closer than the half-width: narrow further so it stays out (never under ±60 Hz)
    double half = kCwHalfHz;
    for (int k = kLo + 1; k < kHi; ++k) {
        const float s = S(k);
        if (s < kCwPeakOver * floorP || s < S(k - 1) || s < S(k + 1)) continue;
        const double d = std::fabs(k * binHz - pendTone_);
        if (d > 50.0) half = std::min(half, std::max(60.0, d - 80.0));
    }
    const float lo = (float)std::max(0.0, pendTone_ - half), hi = (float)std::min(userHi_, pendTone_ + half);
    // ★ a confirmed tone (two decisions, 1 s) is applied at once: re-centring is not a narrowing to vote on
    if (!st_.cut || std::fabs(0.5f * (curLo_ + curHi_) - pendTone_) > 20.0f || std::fabs((curHi_ - curLo_) - (hi - lo)) > 20.0f)
        apply_(lo, hi);
    st_.toneHz = pendTone_;
}

} // namespace vibedsp
