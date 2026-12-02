// decoders/selcal_decoder.cpp — see selcal_decoder.h. SELCAL from ICAO Annex 10 Vol III Part II Ch 3 (Amendment 91).
#include "decoders/selcal_decoder.h"
#include "decoders/digimodes/q65_simd.h"
#include "vibedsp/third_party/pffft/pffft.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace vibe {

namespace {
constexpr double kWinSec = 0.2;
constexpr int kFft = 4096;               // 1600 samples zero-padded: 1.95 Hz bins at 8 kHz
constexpr double kDialStep = 2.0;        // Hz; offsets −20 … +20
constexpr float kStrictOver = 8.0f;      // 9 dB: the weaker tone over the floor (a strict window)
constexpr float kContOver = 4.0f;        // 6 dB: the weaker tone over the floor (a pulse going on)
constexpr float kBalance = 0.0316f;      // 15 dB: the weaker under the stronger (a strict window)
constexpr float kThird = 0.16f;          // 8 dB: the third under the weaker (a strict window)
constexpr double kGapMax = 0.65;         // between the pulses' windows' centres (≈ the gap ± 0.1 s): a gap ≤ 0.4 s and a little
constexpr float kHeld = 0.6f;            // a pulse: ≥ 60 % of its windows reading its pair (strict, or its two strongest) …
constexpr float kStrictShare = 0.4f;     // … and ≥ 40 % strict (a call: 85–100 %; AM music: ≤ 35 %)
constexpr double kMinPulse = 0.7, kMaxPulse = 1.6;   // ★ measured (≈ the true length): ICAO 1.0 ± 0.25 s, and a little
constexpr float kPure = 0.3f;            // ★ a strict window: the pair ≥ 30 % of the energy in 250–2700 Hz (see purity)
constexpr float kTie = 0.79f;            // 1 dB: offsets this close in evidence are a tie
constexpr int kContSpan = 2;             // a pulse going on: its pair looked for within ±2 offsets (±4 Hz)
constexpr int kCodeDials = 3;            // a code: its two pulses' offsets within 3 steps (6 Hz)
constexpr double kSpanOver = 0.13;       // ★ a pulse D s long is followed for D + 0.08 s of window centres (its pair is the two strongest while a window holds ≥ ≈ 40 ms of it): D ≈ span + hop − 0.13
constexpr double kGapUnder = 0.0;        // the gap reported = between the windows' centres (≈ the true gap − 0.05 … 0.1 s; 0 → 0.05)
constexpr int kHist = 13;                // windows of tone levels kept (0.65 s) — a pulse's onset
constexpr float kOnset = 0.25f;          // 6 dB: each tone of a pulse that much lower before it began
inline double dialOf(int d) { return (d - SelcalDecoder::kDials / 2) * kDialStep; }
}

// ★ Table 3-1, in its own order (Red A … Red S, then the SELCAL32 tones Red T … Red 9)
const double SelcalDecoder::kHz[kTones] = {
    312.6, 346.7, 384.6, 426.6, 473.2, 524.8, 582.1, 645.7, 716.1, 794.3, 881.0, 977.2, 1083.9, 1202.3, 1333.5, 1479.1,
    329.2, 365.2, 405.0, 449.3, 498.3, 552.7, 613.1, 680.0, 754.2, 836.6, 927.9, 1029.2, 1141.6, 1266.2, 1404.4, 1557.8 };
const char SelcalDecoder::kName[kTones] = {
    'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'J', 'K', 'L', 'M', 'P', 'Q', 'R', 'S',
    'T', 'U', 'V', 'W', 'X', 'Y', 'Z', '1', '2', '3', '4', '5', '6', '7', '8', '9' };

int SelcalDecoder::indexOf(char c) { for (int i = 0; i < kTones; ++i) if (kName[i] == c) return i; return -1; }

SelcalDecoder::SelcalDecoder(double rateHz) { setup_(rateHz, false); }

/** ★ Build for audio (real, box-averaged to ≈ 8 kHz, a 4096-point REAL FFT) or for the decoder tap's ANALYTIC audio
 *  (complex, at its own rate — 12 kS/s from HfIqFront — a 4096-point COMPLEX FFT, of which only the positive bins are
 *  read: the upper sideband alone, the lower never folded onto it). Resets everything. */
void SelcalDecoder::setup_(double rateHz, bool cplx) {
    if (fft_) { pffft_destroy_setup((PFFFT_Setup*)fft_); fft_ = nullptr; }
    pffft_aligned_free(fin_); pffft_aligned_free(fout_); pffft_aligned_free(work_);
    cplx_ = cplx; inRate_ = rateHz;
    dec_ = cplx ? 1 : std::max(1, (int)std::floor(rateHz / 8000.0 + 0.5));
    fs_ = rateHz / dec_;
    N_ = (int)std::floor(kWinSec * fs_ + 0.5);
    if (N_ > kFft) N_ = kFft;
    hop_ = (int)std::floor(0.05 * fs_ + 0.5);
    hann_.resize((size_t)N_); ring_.assign((size_t)N_ * (cplx ? 2 : 1), 0.f);
    rPos_ = filled_ = sinceHop_ = 0; decN_ = 0; decAcc_ = 0; t_ = 0;
    for (int i = 0; i < N_; ++i) hann_[(size_t)i] = (float)(0.5 - 0.5 * std::cos(2 * M_PI * (i + 0.5) / N_));
    const int fl = cplx ? 2 * kFft : kFft;
    fft_ = pffft_new_setup(kFft, cplx ? PFFFT_COMPLEX : PFFFT_REAL);
    fin_ = (float*)pffft_aligned_malloc((size_t)fl * sizeof(float));
    fout_ = (float*)pffft_aligned_malloc((size_t)fl * sizeof(float));
    work_ = (float*)pffft_aligned_malloc((size_t)fl * sizeof(float));
    std::fill(fin_, fin_ + fl, 0.f);
    pow_.assign(kFft / 2, 0.f);
    hist_.assign((size_t)kHist * kDials * kTones, 0.f); histPos_ = histN_ = 0;
    curA_ = curB_ = -1; havePulse_ = false; nVotes_ = 0; curStrict_ = 0; curPair_ = 0;
    // ★ each (dial offset, tone): the bin nearest the tone moved by the offset (≤ half a bin from it: 0.98 Hz real, 1.46 Hz
    //   complex — ≤ 0.2 / 0.4 dB lost) — the old receiver's Goertzel at the exact frequency, 21 offsets for one FFT.
    //   ★ NOT a range of bins: a range lets a strong tone's skirt, or a SELCAL32 neighbour, be read as a tone at some other
    //   offset (tried, 12-02: a quarter of clean synthetic codes lost to such "pairs").
    const double binHz = fs_ / kFft;
    bin_.resize((size_t)kDials * kTones);
    for (int d = 0; d < kDials; ++d)
        for (int k = 0; k < kTones; ++k)
            bin_[(size_t)(d * kTones + k)] = std::max(1, std::min(kFft / 2 - 2, (int)std::lround((kHz[k] + dialOf(d)) / binHz)));
}

SelcalDecoder::~SelcalDecoder() {
    if (fft_) pffft_destroy_setup((PFFFT_Setup*)fft_);
    pffft_aligned_free(fin_); pffft_aligned_free(fout_); pffft_aligned_free(work_);
}

void SelcalDecoder::feed(const float* x, int n) {
    if (cplx_ || inRate_ <= 0) setup_(inRate_ > 0 && !cplx_ ? inRate_ : 48000.0, false);
    const float inv = 1.0f / (float)dec_;
    for (int i = 0; i < n; ++i) {
        decAcc_ += x[i];
        if (++decN_ < dec_) continue;
        const float v = decAcc_ * inv; decAcc_ = 0; decN_ = 0;
        ring_[(size_t)rPos_] = v;
        if (++rPos_ == N_) rPos_ = 0;
        if (filled_ < N_) ++filled_;
        t_ += 1.0 / fs_;
        if (++sinceHop_ >= hop_) { sinceHop_ = 0; if (filled_ == N_) window(); }
    }
}

void SelcalDecoder::feedAnalytic(const std::complex<float>* z, int n, double rateHz) {
    if (!cplx_ || rateHz != inRate_) setup_(rateHz, true);
    for (int i = 0; i < n; ++i) {
        ring_[2 * (size_t)rPos_] = z[i].real(); ring_[2 * (size_t)rPos_ + 1] = z[i].imag();
        if (++rPos_ == N_) rPos_ = 0;
        if (filled_ < N_) ++filled_;
        t_ += 1.0 / fs_;
        if (++sinceHop_ >= hop_) { sinceHop_ = 0; if (filled_ == N_) window(); }
    }
}

/* ★★ PURITY: the share of the passband's energy (250–2700 Hz) in the pair's two main lobes (±5 bins, ≈ ±10 Hz). A call
 *  is two tones and nothing else — Shannon's held 95–97 % — while WEFAX (1500–2300 Hz: S, 8 and 9 within the dial's
 *  reach), music on AM and voice spread theirs: without it they made "codes" (S8-Q9 on a Northwood chart, BG-L8 on 6150
 *  AM). 30 % keeps a call down to ≈ −3 dB SNR in 3 kHz.
 *  ★★ b101 (12-02 evening, 45 min of Shannon 4651 kHz raw IQ): ★ OF THE ENERGY ABOVE THE NOISE. The band's noise is
 *  subtracted from both sides (its level per bin from the band's 20th percentile: |X|² of noise is exponential, P20 =
 *  0.223 × its mean). Measured on the whole band, a weak call's pair — tones 10–15 dB over the floor, real HF noise
 *  across 2450 Hz — held only 10–29 %, so its pulses opened late or not at all: GS-CR (18:56:58 UTC) and FK-EL
 *  (18:46:12) were missed on the tap, though the old receiver had GS-CR. Of the energy above the noise they hold
 *  60–100 %; WEFAX, AM music and voice spread theirs as before (the 31-min Northwood chart, six AM stations, 3 × 10
 *  min of ham SSB at 51 dials, the off-air WAVs: still 0 codes). */
float SelcalDecoder::purity_(int d, int a, int b) const {
    double e = 0;
    for (int k : {a, b}) { const int c = bin_[(size_t)(d * kTones + k)]; for (int i = std::max(1, c - 5); i <= c + 5; ++i) e += pow_[(size_t)i]; }
    const double pe = e - 22.0 * noiseBin_, be = (double)band_ - (double)bandBins_ * noiseBin_;   // 2 × 11 bins of the pair's lobes
    return be > 0 ? (float)(std::max(0.0, pe) / be) : 0.f;
}

SelcalDecoder::Pick SelcalDecoder::pick_(int m0, int m1, int m2, int m3) const {
    Pick r;
    for (int d = 0; d < kDials; ++d) {
        const float* q = &tone_[d * kTones];
        int a = -1, b = -1, c = -1;
        for (int k = 0; k < kTones; ++k) {
            if (k == m0 || k == m1 || k == m2 || k == m3) continue;
            if (a < 0 || q[k] > q[a]) { c = b; b = a; a = k; }
            else if (b < 0 || q[k] > q[b]) { c = b; b = k; }
            else if (c < 0 || q[k] > q[c]) c = k;
        }
        float srt[kTones]; std::copy(q, q + kTones, srt);
        std::nth_element(srt, srt + kTones / 2, srt + kTones);
        const float floor = srt[kTones / 2] + 1e-20f;
        r.x1[d] = a; r.x2[d] = b; r.q1s[d] = q[a] / floor; r.q2s[d] = q[b] / floor; r.weak[d] = q[b];
        r.strict[d] = q[b] >= kStrictOver * floor && q[b] >= kBalance * q[a] && q[c] <= kThird * q[b] && purity_(d, a, b) >= kPure;
    }
    /* ★ the strict window's offset: the best evidence. Offsets within 1 dB of it are a tie, broken by how well the pair
     *  fits ONE dial: a mistuned SSB dial moves both tones by the same Hz, so the two tones' errors (each read off its bin,
     *  parabola-interpolated, less its Table 3-1 frequency) agree — a SELCAL32 neighbour pair read through the wrong
     *  offset leaves them ≈ 2 Hz apart (A+10 / B+10 read as T−6.6 / U−8.5). Equal fits (the same pair at neighbouring
     *  offsets) → the offset nearest the last code's dial. */
    // ★ offsets compared by the weaker tone's own level — not by its ratio to that offset's floor, which differs between
    //   offsets (each reads other bins) and in a quiet band swings by dB for nothing
    float best = 0.f;
    for (int d = 0; d < kDials; ++d) if (r.strict[d] && r.weak[d] > best) { best = r.weak[d]; r.bestD = d; }
    if (r.bestD >= 0) {
        const double binHz = fs_ / kFft;
        auto errHz = [&](int d, int k) {
            const int b = bin_[(size_t)(d * kTones + k)];
            const float y0 = pow_[(size_t)b - 1], y1 = pow_[(size_t)b], y2 = pow_[(size_t)b + 1];
            const float den = y0 - 2 * y1 + y2;
            const double del = den < 0 ? std::max(-0.5, std::min(0.5, 0.5 * (y0 - y2) / den)) : 0.0;
            return (b + del) * binHz - kHz[k];
        };
        auto misfit = [&](int d) { return std::fabs(errHz(d, r.x1[d]) - errHz(d, r.x2[d])); };
        double bestFit = misfit(r.bestD);
        for (int d = 0; d < kDials; ++d) {
            if (!r.strict[d] || d == r.bestD || r.weak[d] < kTie * best) continue;
            const double f = misfit(d);
            if (f < bestFit - 0.5 || (f <= bestFit + 0.5 && std::fabs(dialOf(d) - dialEst_) < std::fabs(dialOf(r.bestD) - dialEst_))) {
                r.bestD = d; bestFit = std::min(bestFit, f);
            }
        }
    }
    return r;
}

void SelcalDecoder::window() {
    using namespace q65v;
    // unwrap the ring, remove the mean, weight (the rest of fin_ stays zero: the padding)
    if (!cplx_) {
        double mean = 0;
        for (int i = 0; i < N_; ++i) mean += ring_[(size_t)i];
        mean /= N_;
        for (int i = 0; i < N_; ++i) {
            const int j = rPos_ + i < N_ ? rPos_ + i : rPos_ + i - N_;
            fin_[i] = (ring_[(size_t)j] - (float)mean) * hann_[(size_t)i];
        }
    } else {
        double mr = 0, mi = 0;
        for (int i = 0; i < N_; ++i) { mr += ring_[2 * (size_t)i]; mi += ring_[2 * (size_t)i + 1]; }
        mr /= N_; mi /= N_;
        for (int i = 0; i < N_; ++i) {
            const size_t j = (size_t)(rPos_ + i < N_ ? rPos_ + i : rPos_ + i - N_);
            fin_[2 * i] = (ring_[2 * j] - (float)mr) * hann_[(size_t)i];
            fin_[2 * i + 1] = (ring_[2 * j + 1] - (float)mi) * hann_[(size_t)i];
        }
    }
    pffft_transform_ordered((PFFFT_Setup*)fft_, fin_, fout_, work_, PFFFT_FORWARD);
    // fout_: real [r0, r(N/2), r1, i1, …] / complex [r0, i0, r1, i1, …] — the positive bins 0 … N/2 − 1 either way, their
    // powers four a lane (bin 0 unused)
    for (int k = 0; k < kFft / 2; k += 4) {
        V re, im; ld2(fout_ + 2 * k, re, im);
        st(pow_.data() + k, add(mul(re, re), mul(im, im)));
    }
    // each (offset, tone): the strongest bin in its range
    for (int i = 0; i < kDials * kTones; ++i) tone_[i] = pow_[(size_t)bin_[(size_t)i]];
    {   // the energy in 250–2700 Hz (the SSB passband a call can be in)
        const double binHz = fs_ / kFft;
        const int b0 = (int)(250 / binHz), b1 = (int)(2700 / binHz);
        double e = 0; for (int b = b0; b <= b1; ++b) e += pow_[(size_t)b];
        band_ = (float)e + 1e-20f;
        // ★ the noise per bin (see purity_): the band's 20th percentile / 0.223
        bandBins_ = b1 - b0 + 1;
        noiseSort_.assign(pow_.begin() + b0, pow_.begin() + b1 + 1);
        std::nth_element(noiseSort_.begin(), noiseSort_.begin() + bandBins_ / 5, noiseSort_.end());
        noiseBin_ = noiseSort_[(size_t)bandBins_ / 5] / 0.223f;
    }
    // per offset: the three strongest tones and the floor (the median of the 32)
    /* ★ the window read twice, never counting the tones of a first pulse waiting for its second — a tone of it that
     *  rings on into the second (a tail: Stuart's 17:38 waterfall, the lowest tone one trace through both pulses) is then
     *  neither the second pulse's "third tone" nor half of a pair; a code never repeats a designation, so nothing is lost.
     *  `all` for the pulse being followed; `fresh` also without that pulse's tones, for the next to begin under its tail. */
    const int wA = havePulse_ ? pA_ : -1, wB = havePulse_ ? pB_ : -1;   // the first pulse, waiting for its second
    const Pick all = pick_(wA, wB, -1, -1);
    const Pick fresh = curA_ >= 0 ? pick_(wA, wB, curA_, curB_) : all;
    // ★ a pulse going on: its pair still the two strongest near its offset, the weaker ≥ 6 dB over the floor (any balance)
    /* ★ a pulse going on: cont 2 = its pair still the two strongest near its offset, the weaker ≥ 6 dB over the floor
     *  (any balance); cont 1 = one of its tones still the strongest, ≥ 9 dB over the floor — the other in a fade deeper
     *  than the noise (HF: one tone of a pulse can vanish for a few tenths of a second while the other holds). */
    int cont = 0;
    if (curA_ >= 0) {
        for (int d = std::max(0, curD_ - kContSpan); d <= std::min(kDials - 1, curD_ + kContSpan) && cont < 2; ++d) {
            const bool pair = (all.x1[d] == curA_ && all.x2[d] == curB_) || (all.x1[d] == curB_ && all.x2[d] == curA_);
            if (pair && all.q2s[d] >= kContOver) cont = 2;
            else if ((all.x1[d] == curA_ || all.x1[d] == curB_) && all.q1s[d] >= kStrictOver) cont = 1;
        }
    }
    Cand same{}, next{};
    if (all.bestD >= 0) { same.a = std::min(all.x1[all.bestD], all.x2[all.bestD]); same.b = std::max(all.x1[all.bestD], all.x2[all.bestD]); same.d = all.bestD; same.snr = 10.0f * std::log10(all.q2s[all.bestD]); }
    if (fresh.bestD >= 0) {
        next.a = std::min(fresh.x1[fresh.bestD], fresh.x2[fresh.bestD]); next.b = std::max(fresh.x1[fresh.bestD], fresh.x2[fresh.bestD]);
        next.d = fresh.bestD; next.snr = 10.0f * std::log10(fresh.q2s[fresh.bestD]);
        next.weak = std::min(tone_[next.d * kTones + next.a], tone_[next.d * kTones + next.b]);
    }
    step(same, next, cont);
    std::copy(tone_, tone_ + kDials * kTones, hist_.begin() + (ptrdiff_t)histPos_ * kDials * kTones);
    if (++histPos_ == kHist) histPos_ = 0;
    if (histN_ < kHist) ++histN_;
}

/* ★★ A PULSE IS KEYED: both its tones must have been ≥ 6 dB lower, at its offset, in some window that ended before it
 *  began (0.2–0.65 s back). Two steady carriers that happen to sit on two tones (a WSPR receiver's birdies: 1500 and
 *  1570 Hz = S and 9 at +20 / +12 Hz) are there before as well, and are never a pulse. A second pulse sent hard on the
 *  first passes: during the first its tones are off. */
bool SelcalDecoder::onsetOk(int a, int b, int d) const {
    const float* q = &tone_[d * kTones];
    for (int back = 4; back <= kHist && back <= histN_; ++back) {   // ★ the 3 newest windows overlap the onset
        const int slot = ((histPos_ - back) % kHist + kHist) % kHist;
        const float* h = &hist_[(size_t)slot * kDials * kTones + (size_t)d * kTones];
        if (h[a] <= kOnset * q[a] && h[b] <= kOnset * q[b]) return true;
    }
    return false;
}

void SelcalDecoder::vote(const Cand& c) {
    ++curStrict_; snrAcc_ += c.snr;
    for (int i = 0; i < nVotes_; ++i)
        if (votes_[i].a == c.a && votes_[i].b == c.b) {
            ++votes_[i].n; votes_[i].snr += c.snr;
            if (c.snr > votes_[i].best) { votes_[i].best = c.snr; votes_[i].d = c.d; }
            lead_();
            return;
        }
    if (nVotes_ < kVotes) { votes_[nVotes_++] = Vote{c.a, c.b, c.d, 1, c.snr, c.snr}; }
    lead_();
}

/** The run follows its leading reading (its pair and offset are what `cont` looks for). */
void SelcalDecoder::lead_() {
    int vi = 0; for (int i = 1; i < nVotes_; ++i) if (votes_[i].n > votes_[vi].n) vi = i;
    if (nVotes_ && (votes_[vi].a != curA_ || votes_[vi].b != curB_)) { curA_ = votes_[vi].a; curB_ = votes_[vi].b; curD_ = votes_[vi].d; curBest_ = votes_[vi].best; }
}

void SelcalDecoder::step(const Cand& same, const Cand& next, int cont) {
    const double tc = t_ - 0.5 * kWinSec;   // the window's centre
    const double hop = hop_ / fs_;
    auto closeRun = [&]() {
        if (curA_ < 0) return;
        const double dur = (curEnd_ - curStart_) + hop - kSpanOver;   // ★ see kSpanOver
        // ★ the run's label: the reading of its tones most of its strict windows chose (see vote)
        int vi = 0; for (int i = 1; i < nVotes_; ++i) if (votes_[i].n > votes_[vi].n) vi = i;
        const int ra = votes_[vi].a, rb = votes_[vi].b, rd = votes_[vi].d, rs = curStrict_;
        const double s0 = curStart_, s1 = curEnd_;
        const float snrMean = votes_[vi].n ? votes_[vi].snr / (float)votes_[vi].n : 0.f;
        curA_ = curB_ = -1; curStrict_ = 0; snrAcc_ = 0; nVotes_ = 0;
        // ★ a window spanning a short gap holds one tone of each pulse — a brief "pair" (≤ 0.4 s) there is the change-over,
        //   not a new pulse, and must not throw the first pulse away
        if (dur < kMinPulse) { if (dur > 0.4 + hop) havePulse_ = false; return; }
        /* ★ HELD: most of the pulse's windows read the SAME pair strictly (a call: 18–21 of ≈ 20; music on AM or a WEFAX
         *  chart: a third to a half, their "pair" changing under them) — or, in a fade, still its two strongest tones */
        const int spanW = (int)std::lround((s1 - s0) / hop) + 1;
        const int held = votes_[vi].n + curPair_;
        curPair_ = 0;
        if (dur > kMaxPulse || rs < 3 || held < kHeld * spanW || votes_[vi].n < kStrictShare * spanW) { havePulse_ = false; return; }
        if (havePulse_) {
            const double gap = s0 - pEnd_;   // between the windows' centres: the windows straddling the gap are neither pulse
            const bool disjoint = ra != pA_ && ra != pB_ && rb != pA_ && rb != pB_;
            if (gap > 0 && gap <= kGapMax && disjoint && std::abs(rd - pD_) <= kCodeDials) {
                Code c;
                c.code = std::string() + kName[pA_] + kName[pB_] + "-" + kName[ra] + kName[rb];
                c.pulse1 = (float)((pEnd_ - pStart_) + hop - kSpanOver); c.pulse2 = (float)dur; c.gap = (float)std::max(0.0, gap - kGapUnder);
                c.snrDb = 0.5f * (pSnr_ + snrMean);
                havePulse_ = false;
                dialEst_ = 0.5 * (dialOf(pD_) + dialOf(rd));
                if (c.code != last_ || t_ - lastT_ > 20.0) { last_ = c.code; lastT_ = t_; if (onCode) onCode(c); }
                else lastT_ = t_;
                return;
            }
        }
        pA_ = ra; pB_ = rb; pD_ = rd; pStart_ = s0; pEnd_ = s1; pSnr_ = snrMean; havePulse_ = true;
    };
    auto open = [&](const Cand& c) {
        if (c.a < 0 || !onsetOk(c.a, c.b, c.d)) return;
        curA_ = c.a; curB_ = c.b; curD_ = c.d; curBest_ = c.snr; curStart_ = curEnd_ = curSeen_ = tc; curStrict_ = 0; snrAcc_ = 0;
        nVotes_ = 0; curPair_ = 0; vote(c);
    };
    if (curA_ >= 0 && same.a == curA_ && same.b == curB_) {
        // a strict window of the pulse being followed — its offset follows the best evidence so far
        curEnd_ = curSeen_ = tc; vote(same);
        if (same.snr > curBest_) { curBest_ = same.snr; curD_ = same.d; }
    } else if (curA_ >= 0 && same.a >= 0 && (cont == 2 || same.a == curA_ || same.a == curB_ || same.b == curA_ || same.b == curB_)) {
        /* ★★ the same tones, read another way: the run's pair is still the two strongest near its offset, yet this window's
         *  best reading is another pair at another offset (B,D at the true dial = T,V at +18 Hz: a low pair and its SELCAL32
         *  neighbours) — or a reading that shares a tone with the run's (its first window, half in the pulse, read one tone
         *  at the wrong offset). Each strict window votes; the run follows, and is labelled by, the reading most chose. */
        curEnd_ = curSeen_ = tc; vote(same);
    } else if (curA_ >= 0 && next.a >= 0 && cont < 2 && onsetOk(next.a, next.b, next.d)) {
        // ★ a new pair, keyed, where the pulse being followed has gone (or left only a tail): the next pulse
        closeRun();
        if (havePulse_ && tc - pEnd_ > 0.9) havePulse_ = false;
        open(next);
    } else if (curA_ >= 0 && cont > 0) {   // the pulse goes on (a fade, an unbalanced pair, one tone in a deep fade)
        curEnd_ = curSeen_ = tc; if (cont == 2) ++curPair_;
    } else if (curA_ >= 0 && next.a < 0 && tc - curSeen_ <= hop * 2.5) {
        // ★ up to two windows lost to noise inside a pulse are bridged (the pulse's end is where it was last seen)
    } else {
        closeRun();
        if (havePulse_ && tc - pEnd_ > 0.9) havePulse_ = false;          // no second pulse came
        open(next);
    }
    const int st = curA_ >= 0 ? 1 : 0;
    if (st != state_) { state_ = st; if (onState) onState(st); }
}

} // namespace vibe
