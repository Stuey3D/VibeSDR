// decoders/navtex_rx.cpp — see navtex_rx.h. Written for VibeSDR (clean room, docs/v12/CLEAN-FSK.md).
#include "navtex_rx.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace vibe {

// ── CCIR 476 / ITU-R M.476 code table ──────────────────────────────────────────────────────────────────────────────
//  Words are written with element 1 (the first sent) as the least significant bit and MARK as 1. Each entry: the word,
//  what it prints in LETTERS and in FIGURES (0: nothing). Figures as the international table, the bell shown as an
//  apostrophe; CR, LF and space print the same in both cases.
namespace ccir476 {
namespace {
struct Entry { uint8_t w; char l, f; };
const Entry kTable[] = {
    {0x47, 'A', '-'}, {0x72, 'B', '?'}, {0x1D, 'C', ':'}, {0x53, 'D', '$'}, {0x56, 'E', '3'}, {0x1B, 'F', '!'},
    {0x35, 'G', '&'}, {0x69, 'H', '#'}, {0x4D, 'I', '8'}, {0x17, 'J', '\''}, {0x1E, 'K', '('}, {0x65, 'L', ')'},
    {0x39, 'M', '.'}, {0x59, 'N', ','}, {0x71, 'O', '9'}, {0x2D, 'P', '0'}, {0x2E, 'Q', '1'}, {0x55, 'R', '4'},
    {0x4B, 'S', '\''},  // FIGURES S is the bell: printed as an apostrophe, never as a control byte
    {0x74, 'T', '5'}, {0x4E, 'U', '7'}, {0x3C, 'V', ';'}, {0x27, 'W', '2'}, {0x3A, 'X', '/'}, {0x2B, 'Y', '6'},
    {0x63, 'Z', '"'}, {0x78, '\r', '\r'}, {0x6C, '\n', '\n'}, {0x5C, ' ', ' '},
    {kLtrs, 0, 0}, {kFigs, 0, 0}, {kPhase1, 0, 0}, {kAlpha, 0, 0}, {kBeta, 0, 0}, {kIdle, 0, 0},
};
struct Lut { char l[128] = {}, f[128] = {}; bool v[128] = {}; uint8_t words[35] = {}; };
const Lut& lut() {
    static const Lut t = [] {
        Lut x; int n = 0;
        for (const Entry& e : kTable) { x.l[e.w] = e.l; x.f[e.w] = e.f; x.v[e.w] = true; x.words[n++] = e.w; }
        return x;
    }();
    return t;
}
}
bool valid(uint8_t w) { return w < 128 && lut().v[w]; }
char letter(uint8_t w) { return w < 128 ? lut().l[w] : 0; }
char figure(uint8_t w) { return w < 128 ? lut().f[w] : 0; }
const uint8_t* words() { return lut().words; }
bool isPhasing(uint8_t w) { return w == kPhase1 || w == kAlpha; }
bool isService(uint8_t w) { return w == kPhase1 || w == kAlpha || w == kBeta || w == kIdle; }
}

namespace {
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
inline float tanhHalf(float s) { const float t = std::tanh(0.5f * s); return std::max(-0.95f, std::min(0.95f, t)); }
// ★ Every constant below was chosen by measurement on tools/rtty-bench/navtex_bench.sh and the 518 kHz recording.
constexpr float kDecay = 0.93f;       // a hypothesis's score, per word of its phase
constexpr float kPenInvalid = 0.3f;   // a word with other than four MARKs
constexpr float kFloor = -4.0f;       // a hypothesis's score never sinks below this (it can come back quickly)
constexpr float kLock = 16.0f, kLockMargin = 6.0f, kSwitch = 8.0f, kLose = 2.0f;   // hypothesis scores (log-likelihood units)
constexpr int kLoseBits = 150;         // the locked hypothesis below kLose this long: the lock is lost
constexpr float kPushScale = 4.0f;    // pushBit: ±1 is a firm decision (error odds about e^-4)
constexpr float kMlMargin = 0.1f;     // the ML word must beat the runner-up by this (log-likelihood), else '_'
constexpr float kQualityPrint = 0.07f;  // below this share of agreeing pairs nothing is printed
constexpr float kQualityAlpha = 1.0f / 24;
constexpr float kPhasingPrior = 2.0f;  // log-odds for "still phasing" while the stream is phasing
constexpr double kEyeGain = 0.7, kEyeGainLocked = 0.3;   // the share of the timing error corrected per bit
constexpr int kHitRun = 25;           // this many "impulse" bits in a row (250 ms at 100 Bd) is a new level, not a crash
}

NavtexRx::NavtexRx(int sampleRate, double centre, double shift, double baud, bool inverted, const NavtexOptions& o)
    : opt_(o), inverted_(inverted), baud_(std::isfinite(baud) && baud > 1 ? baud : 100.0),
      front_(sampleRate > 0 ? sampleRate : 48000, std::isfinite(centre) ? centre : 500.0, std::isfinite(shift) ? shift : 170.0, baud_),
      level_(sampleRate > 0 ? sampleRate : 48000) {
    P_ = front_.samplesPerBit();
    front_.setBank(2, 0.25 * baud_);   // ★ ±2 tone-filter pairs a quarter-baud apart: ±50 Hz of mistuning at 100 Bd
    tNext_ = P_;
    Km_ = std::max(4, front_.boxLen() - front_.firSpan() - 4);
    atc_.configure(0.1f, 0.03f);
    nominal_ = front_.centre();
    for (auto& m : meas_) for (float& v : m) v = kNaN;
}

void NavtexRx::setState_(int s) {
    if (s == state_) return;
    state_ = s;
    if (onState) onState(s);
}

// ★ In pieces of at most a quarter of the history ring (at the final rate) — a caller may hand over seconds at once.
int NavtexRx::chunk_() const { return std::max(64, (int)(kRing / 4 * front_.inputRate() / front_.rate())); }

void NavtexRx::process(const int16_t* x, int n) {
    if (n <= 0 || !x) return;
    complexIn_ = false;
    for (int at = 0, c = chunk_(); at < n; at += c) {
        const int m = std::min(c, n - at);
        level_.addS16(x + at, m);
        run_(front_.process(x + at, m));
    }
}

void NavtexRx::processIq(const fsk::cf32* z, int n, float scale) {
    if (n <= 0 || !z) return;
    complexIn_ = true;
    for (int at = 0, c = chunk_(); at < n; at += c) {
        const int m = std::min(c, n - at);
        level_.addC(z + at, m, scale);
        run_(front_.processC(z + at, m, 0.5f * scale));
    }
}

void NavtexRx::run_(const fsk::Block& b) {
    // ★★ 12-04: the input gone silent — the RX copies of the last characters will not come; each prints from its DX copy
    if (level_.quietSec() >= 0.1) { if (locked_) { flushSingles_(); unlock_(); } setState_(0); }
    else if (state_ <= 0) setState_(locked_ ? ReadData : Hunting);
    if (b.n <= 0) return;
    front_.measCal(Km_, complexIn_);
    llr_.resize((size_t)b.n);
    // ★ in short runs, the trackers' constants afresh for each, and the strobes due run between them (the trackers learn
    //   at the strobes) — frozen over a long block they lagged behind a signal that had just begun
    constexpr int kSub = 8;
    for (int i0 = 0; i0 < b.n; i0 += kSub) {
        const int m = std::min(kSub, b.n - i0);
        float cu = 1, cl = 1, bias = 0;
        if (atc_.ready()) {
            atc_.coeffs(cu, cl, bias);
            if (!opt_.atc) { const float a = 0.5f * (cu + cl); cu = cl = a; bias = 0; }
        }
        fsk::llr(b.pu + i0, b.pl + i0, m, cu, cl, bias, llr_.data() + i0);
        for (int i = i0; i < i0 + m; ++i) {
            const size_t r = (size_t)((have_ + i) & (kRing - 1));
            soft_[r] = llr_[(size_t)i]; pu_[r] = b.pu[i]; pl_[r] = b.pl[i];
            zu_[r] = fsk::cf32(b.u[2 * i], b.u[2 * i + 1]); zl_[r] = fsk::cf32(b.l[2 * i], b.l[2 * i + 1]);
            eyeAdd_(have_ + i, std::fabs(llr_[(size_t)i]));
        }
        const long long upto = have_ + i0 + m;
        while (tNext_ + 1 < (double)upto) strobe_(tNext_, upto);
    }
    have_ += b.n;
}

void NavtexRx::strobe_(double t, long long upto) {
    auto at = [&](const float* a, double u) {
        if (u < (double)(upto - kRing + 2)) u = (double)(upto - kRing + 2);
        const long long i0 = (long long)std::floor(u); const float f = (float)(u - (double)i0);
        const float x0 = a[(size_t)(i0 & (kRing - 1))], x1 = a[(size_t)((i0 + 1) & (kRing - 1))];
        return x0 + f * (x1 - x0);
    };
    // ── the bit clock: steer the next strobe towards the eye's widest opening (see eyeAdd_) ──
    const float xs = at(soft_, t);
    {
        int m = 0;
        for (int k = 1; k < kEye; ++k) if (eye_[k] > eye_[m]) m = k;
        const float a = eye_[(m + kEye - 1) % kEye], c = eye_[m], d = eye_[(m + 1) % kEye];
        const float den = a - 2 * c + d;
        const double fb = m + (den < 0 ? 0.5 * (a - d) / den : 0.0);
        const double want = (fb + 0.5) / kEye * P_;               // where in the bit period the eye is widest
        const double now = std::fmod(t + P_, P_);
        double err = want - now;
        while (err > 0.5 * P_) err -= P_;
        while (err <= -0.5 * P_) err += P_;
        const double g = locked_ ? kEyeGainLocked : kEyeGain;
        tNext_ = t + P_ + std::max(-0.25 * P_, std::min(0.25 * P_, g * err));
    }
    // ── the bit's own soft value ──
    float pu = at(pu_, t), pl = at(pl_, t);
    float soft = xs;
    /* ★★★ A LEVEL CHANGE IS NOT AN IMPULSE (12-02, Stuart's RX888: no NAVTEX for hours on live air). A bit whose energy
     *  is well above what the trackers expect is taken as an impulse, and an impulse never teaches the trackers — so when
     *  a station keyed up out of the noise (or came back out of a deep fade) every bit after was an "impulse", the
     *  trackers never learned the new level, every soft value was ~0 and nothing ever locked. A crash lasts a few tens of
     *  milliseconds (the bench's bursts: 20-200 ms); kHitRun bits in a row of it is the signal itself: the trackers start
     *  afresh on it. (Noise alone runs past 3× its mean on ~2 % of bits: 25 in a row never happens by chance.) */
    if (atc_.ready() && opt_.impulse) {
        const float expect = 0.5f * (atc_.ampU2() + atc_.ampL2()) + 2 * std::max(atc_.noise(), 1e-12f);
        if (pu + pl > 3 * expect) { if (++hitRun_ >= kHitRun) { atc_.reset(); hitRun_ = 0; } }
        else hitRun_ = 0;
    }
    if (atc_.ready()) {
        const float s2 = std::max(atc_.noise(), 1e-12f), au2 = atc_.ampU2(), al2 = atc_.ampL2();
        const float tot = pu + pl, expect = 0.5f * (au2 + al2) + 2 * s2;
        float s2e = s2;
        const bool hit = opt_.impulse && tot > 3 * expect;
        if (hit) s2e = s2 + 0.5f * (tot - expect);
        float au = std::sqrt(au2), al = std::sqrt(al2), b2 = au2 - al2;
        if (!opt_.atc) { au = al = 0.5f * (au + al); b2 = 0; }
        soft = fsk::lnI0(2 * au * std::sqrt(pu) / s2e) - fsk::lnI0(2 * al * std::sqrt(pl) / s2e) - b2 / s2e;
        if (!hit) atc_.update(pu, pl, pu > pl);   // taught by the energies, never by the decision it shapes
    } else atc_.update(pu, pl, pu > pl);
    // ── its measurement window (display only) ──
    float m[4] = { kNaN, kNaN, kNaN, kNaN };
    const int K = front_.boxLen();
    const long long start = (long long)std::lround(t - 0.5 * (K - 1) - 0.5 * (Km_ - 1));
    double a2, res;
    if (front_.measure(0, start, a2, res)) { m[0] = (float)a2; m[1] = (float)res; }
    if (front_.measure(1, start, a2, res)) { m[2] = (float)a2; m[3] = (float)res; }
    // ── AFC (option): the ON tone's rotation between adjacent samples ──
    if (opt_.afc && locked_) {
        const long long i = (long long)std::lround(t);
        const fsk::cf32* z = soft > 0 ? zu_ : zl_;
        afcAcc_ += z[(size_t)(i & (kRing - 1))] * std::conj(z[(size_t)((i - 1) & (kRing - 1))]);
    }
    if (onBit) onBit(inverted_ ? -soft : soft);
    bit_(inverted_ ? -soft : soft, m);
    if (opt_.afc && ++afcWinBits_ >= 2 * baud_) afcWindow_();
}

/** The eye: the soft decision's magnitude averaged at each of kEye positions across the bit period (absolute sample
 *  index modulo the period). It is largest where the bits are steadiest — the centre of the eye, where the matched
 *  filter has summed exactly one element — and every bit, with or without a transition, adds to the estimate. */
void NavtexRx::eyeAdd_(long long n, float mag) {
    const int k = std::min(kEye - 1, (int)(std::fmod((double)n, P_) / P_ * kEye));
    eye_[k] += kEyeAlpha * (mag - eye_[k]);
}

void NavtexRx::pushBit(double soft) {
    const float m[4] = { kNaN, kNaN, kNaN, kNaN };
    bit_(kPushScale * (float)soft, m);
}

void NavtexRx::bit_(float soft, const float* meas) {
    const long long b = nb_++;
    const size_t r = (size_t)(b & (kBits - 1));
    bs_[r] = soft;
    { const float t = tanhHalf(soft); lg_[r][0] = std::log1p(t); lg_[r][1] = std::log1p(-t); }
    for (int k = 0; k < 4; ++k) meas_[r][k] = meas[k];
    // the slice: this bit as decided now
    {
        const bool upper = (soft > 0) != inverted_;
        const int tt = upper ? 0 : 1;
        const auto& c = front_.measCal(Km_, complexIn_);
        if (c.ok && !std::isnan(meas[2 * tt])) {
            const double h2 = c.H[tt] * c.H[tt] / 4;
            slOn_ += meas[2 * tt] / h2; slOff_ += meas[2 * tt + 1] / c.Gr[tt]; slGa_ += c.Ga[tt] / h2; ++slBits_;
        }
        if (++slCount_ >= (unsigned long)std::lround(baud_)) slice_();
    }
    if (b >= 6) hypotheses_();
    if (locked_) {
        const long long p = b % 7, j = b / 7;
        if (p == lp_ && (j & 1) == lq_ && b - 35 >= 0 && b > nextFrom_ - 1) decodePair_(b - 35, b, false);
        lowRun_ = score_[lpol_][lp_][lq_] < kLose ? lowRun_ + 1 : 0;
        if (lowRun_ >= kLoseBits) unlock_();
    }
}

static inline uint8_t hardWord(const float* bs, long long b, bool neg) {
    uint8_t w = 0;
    for (int i = 0; i < 7; ++i) {
        const float s = bs[(size_t)((b - 6 + i) & 1023)];
        if ((s > 0) != neg) w |= (uint8_t)(1 << i);
    }
    return w;
}

/* ★ The evidence, soft. With t = tanh(s/2) for a soft bit s (a log-likelihood ratio), the log-likelihood that two
 * elements carry the SAME bit, against two independent bits, is log(1 + t₁t₂); that a word is a known pattern c (±1
 * per element), against a random word, Σ log(1 + c·t). Summed over the 7 elements of a word they weigh "this word
 * repeats the one 35 elements earlier" (an RX copy and its DX) and "these are the phasing signals" exactly as strongly
 * as the bits deserve — so the lock works where single words are mostly wrong, and noise (small |s|) moves nothing. */
/* ★ Per bit, once, kept beside it: lg[0] = log(1 + t), lg[1] = log(1 − t). The other polarity swaps them, a word's
 * evidence is sums of them — no transcendental per word but the 35 exponentials of the log-sum below. */
static inline float lgOf(const float (*lg)[2], long long b, int i, int pol, bool mark) {
    return lg[(size_t)((b - 6 + i) & 1023)][(mark != (pol == 1)) ? 0 : 1];
}
/** "Both are the same VALID word": log of (1/35)·Σ over the 35 words of Π(1 + c·t_a)(1 + c·t_b) — against two
 *  independent random words. A stuck or biased bit stream repeats itself too, but repeats no valid word. */
static inline float pairEv(const float (*lg)[2], long long a, long long b, int pol) {
    float lp[7], lm[7];
    for (int i = 0; i < 7; ++i) {
        lp[i] = lgOf(lg, a, i, pol, true) + lgOf(lg, b, i, pol, true);
        lm[i] = lgOf(lg, a, i, pol, false) + lgOf(lg, b, i, pol, false);
    }
    const uint8_t* ws = ccir476::words();
    float v[35], mx = -1e30f;
    for (int k = 0; k < 35; ++k) {
        float e = 0;
        for (int i = 0; i < 7; ++i) e += (ws[k] >> i & 1) ? lp[i] : lm[i];
        v[k] = e; mx = std::max(mx, e);
    }
    float sum = 0;
    for (int k = 0; k < 35; ++k) sum += std::exp(v[k] - mx);
    return mx + std::log(sum / 35.0f);
}
static inline float patternEv(const float (*lg)[2], long long a, uint8_t w, int pol) {
    float e = 0;
    for (int i = 0; i < 7; ++i) e += lgOf(lg, a, i, pol, (w >> i & 1) != 0);
    return e;
}

void NavtexRx::hypotheses_() {
    const long long b = nb_ - 1;
    const int p = (int)(b % 7), j = (int)((b / 7) & 1);
    if (b < 41) return;
    for (int pol = 0; pol < 2; ++pol) {
        if (pol == 1 && !opt_.autoInvert) break;
        const uint8_t w = hardWord(bs_, b, pol == 1);
        const float pen = ccir476::valid(w) ? 0.0f : -kPenInvalid;
        // this word in an RX position: a repetition of the word 35 elements back, or α with phasing 1 there
        const float rep = pairEv(lg_, b, b - 35, pol);
        const float phR = patternEv(lg_, b, ccir476::kAlpha, pol) + patternEv(lg_, b - 35, ccir476::kPhase1, pol);
        // in a DX position: phasing 1 with α 35 elements back (in text a DX word carries no such evidence)
        const float phD = patternEv(lg_, b, ccir476::kPhase1, pol) + patternEv(lg_, b - 35, ccir476::kAlpha, pol);
        const float evRx = std::max(rep, phR), evDx = std::max(0.0f, phD);
        float* sc = score_[pol][p];
        sc[j] = std::max(kFloor, sc[j] * kDecay + evRx + pen);
        sc[1 - j] = std::max(kFloor, sc[1 - j] * kDecay + evDx + pen);
    }
    // the best hypothesis and the runner-up
    int bp = 0, bph = 0, bq = 0; float best = -1, second = -1;
    for (int pol = 0; pol < 2; ++pol) for (int ph = 0; ph < 7; ++ph) for (int q = 0; q < 2; ++q) {
        const float s = score_[pol][ph][q];
        if (s > best) { second = best; best = s; bp = pol; bph = ph; bq = q; }
        else if (s > second) second = s;
    }
    if (!locked_) {
        /* ★★ 12-04 NEVER WHILE THE INPUT IS SILENT. A quiet input unlocks (run_) but leaves the scores, so the next bit
         *  locked again on the old evidence and the backfill printed the message's last seconds a second time — over and
         *  over, a block at a time ("ZCZC MA66 DENIZ" four times on a transmission cut off into silence). */
        if (best >= kLock && best - second >= kLockMargin && level_.quietSec() < 0.1) lock_(bp, bph, bq);
    } else if (!(bp == lpol_ && bph == lp_ && bq == lq_)) {
        const float cur = score_[lpol_][lp_][lq_];
        if (best >= kLock && best - cur >= kSwitch) { ++resyncs_; lock_(bp, bph, bq); }
    }
}

void NavtexRx::lock_(int pol, int p, int q) {
    const bool wasLocked = locked_;
    locked_ = true; lpol_ = pol; lp_ = p; lq_ = q; lowRun_ = 0;
    if (!wasLocked) quality_ = 0.15f;   // a fresh lock starts just above the print line: its pairs must agree to stay
    lastGoodBit_ = nb_ - 1;
    setState_(ReadData);
    // the newest RX word of this phase
    const long long b = nb_ - 1;
    long long bR = b - ((b - p) % 7 + 7) % 7;
    if (((bR / 7) & 1) != q) bR -= 7;
    if (bR - 35 < 0) { nextFrom_ = bR + 14; return; }
    // ★ backfill: the RX words already heard whose two copies agree, back to the first that does not (so nothing from
    //   before the signal is printed), and never before what an earlier lock already printed
    long long from = bR;
    if (opt_.backfill) {
        const long long floorBit = std::max<long long>(nb_ - kBits + 48, wasLocked ? nextFrom_ : 0);
        for (long long r = bR; r - 35 >= 6 && r - 35 >= floorBit; r -= 14) {
            const uint8_t wr = hardWord(bs_, r, pol == 1), wd = hardWord(bs_, r - 35, pol == 1);
            const bool agree = (ccir476::valid(wr) && wr == wd) || (wr == ccir476::kAlpha && wd == ccir476::kPhase1);
            if (!agree) break;
            from = r;
        }
    }
    for (long long r = from; r <= bR; r += 14) decodePair_(r - 35, r, true);
    nextFrom_ = bR + 14;
}

void NavtexRx::unlock_() {
    if (!locked_) return;
    endAtNnn_();   // ★ a last line of NNN, and the signal gone: that message has ended
    locked_ = false; ++resyncs_;
    inPhasing_ = true; failRun_ = 0;
    setState_(level_.quietSec() >= 0.1 ? NoSignal : Hunting);
}

void NavtexRx::decodePair_(long long bD, long long bR, bool) {
    nextFrom_ = bR + 14;
    const float sg = lpol_ == 1 ? -1.0f : 1.0f;
    float sD[7], sR[7], s[7];
    uint8_t wD = 0, wR = 0;
    for (int i = 0; i < 7; ++i) {
        sD[i] = sg * bs_[(size_t)((bD - 6 + i) & (kBits - 1))];
        sR[i] = sg * bs_[(size_t)((bR - 6 + i) & (kBits - 1))];
        s[i] = sD[i] + sR[i];
        if (sD[i] > 0) wD |= (uint8_t)(1 << i);
        if (sR[i] > 0) wR |= (uint8_t)(1 << i);
    }
    auto metric = [&](uint8_t w) { float m = 0; for (int i = 0; i < 7; ++i) if (w >> i & 1) m += s[i]; return m; };
    const bool vD = ccir476::valid(wD), vR = ccir476::valid(wR);
    uint8_t w = 0; int kind = 2; bool agreed = false, disagreed = false;   // kind: 0 clean (the RX copy), 1 repaired, 2 failed
    // the most likely of the 35 words given both copies (their soft values summed), and how far ahead of the next
    const uint8_t* ws = ccir476::words();
    float b1 = -1e30f, b2 = -1e30f; uint8_t ml = 0;
    for (int k = 0; k < 35; ++k) { const float m = metric(ws[k]); if (m > b1) { b2 = b1; b1 = m; ml = ws[k]; } else if (m > b2) b2 = m; }
    // ★ the phasing pair itself (phasing 1 in the DX position, α in the RX) as one more candidate — favoured while the
    //   stream is phasing — so a phasing pair misread in both copies is not taken for a character
    float lph = 0;
    for (int i = 0; i < 7; ++i) { if (ccir476::kPhase1 >> i & 1) lph += sD[i]; if (ccir476::kAlpha >> i & 1) lph += sR[i]; }
    if (inPhasing_) lph += kPhasingPrior;
    if (vR && vD && wR == wD) { w = wR; kind = 0; agreed = true; }
    else if (opt_.mlFec && inPhasing_ && lph > b1) { w = ccir476::kAlpha; kind = 0; }
    else if (vR && vD && ccir476::isPhasing(wR) != ccir476::isPhasing(wD)) {
        // ★ one copy reads as a phasing signal next to a real character in the other: the phasing one is a misread
        if (ccir476::isPhasing(wR)) { w = wD; kind = 1; } else { w = wR; kind = 0; }
    }
    else if (vR && vD && ccir476::isPhasing(wR)) { w = wR; kind = 0; }   // phasing in both positions
    else if (opt_.mlFec && lph > b1) { w = ccir476::kAlpha; kind = 0; }
    else {
        disagreed = vR && vD;
        if (!opt_.mlFec) { if (vR) { w = wR; kind = 0; } else if (vD) { w = wD; kind = 1; } }
        else if (vR || vD || b1 - b2 >= kMlMargin) { w = ml; kind = (vR && ml == wR) ? 0 : 1; }
    }
    if (!opt_.mlFec && vR && vD && !agreed && !ccir476::isPhasing(wR) && !ccir476::isPhasing(wD)) {
        if (metric(wR) >= metric(wD)) { w = wR; kind = 0; } else { w = wD; kind = 1; }
    }
    // ★ the stream's quality: the share of recent pairs whose two copies agree (a phasing pair read right counts)
    const bool good = agreed || (wD == ccir476::kPhase1 && wR == ccir476::kAlpha);
    quality_ += kQualityAlpha * ((good ? 1.0f : 0.0f) - quality_);
    emit_(w, kind, agreed, disagreed, bR);
    (void)bD;
}

void NavtexRx::measureBits_(long long bR, uint8_t w, long long bD) {
    const auto& c = front_.measCal(Km_, complexIn_);
    if (!c.ok) return;
    const bool physInv = inverted_ != (lpol_ == 1);
    for (long long base : { bD, bR }) {
        if (base < nb_ - kBits + 8 || base > nb_ - 1) continue;   // ★ a copy that never came (decodeSingle_) is not measured
        for (int i = 0; i < 7; ++i) {
            const float* m = meas_[(size_t)((base - 6 + i) & (kBits - 1))];
            const bool mark = (w >> i) & 1, upper = mark != physInv;
            const int t = upper ? 0 : 1;
            if (std::isnan(m[2 * t])) continue;
            const double h2 = c.H[t] * c.H[t] / 4, on = m[2 * t] / h2, off = m[2 * t + 1] / c.Gr[t], ga = c.Ga[t] / h2;
            for (Counts* k : { &total, &message }) { k->on += on; k->off += off; k->ga += ga; ++k->bits; }
        }
    }
}

void NavtexRx::emit_(uint8_t w, int kind, bool agreed, bool disagreed, long long bR) {
    if (kind != 2 && ccir476::isService(w)) {   // phasing and idle signals: nothing printed, nothing counted
        if (ccir476::isPhasing(w)) inPhasing_ = true;
        lastGoodBit_ = bR;
        endAtNnn_();   // ★ phasing or idle after a last line of NNN: the station has moved on — that message has ended
        return;
    }
    if (kind == 2) {
        if (inPhasing_) return;                  // ★ a lost word in phasing prints nothing
        ++total.failed; ++message.failed;
        if (failRun_++ < 4) print_(U'_');
        return;
    }
    failRun_ = 0; inPhasing_ = false; lastGoodBit_ = bR;
    for (Counts* k : { &total, &message }) {
        if (kind == 0) ++k->clean; else ++k->repaired;
        if (agreed) ++k->agreed;
        if (disagreed) ++k->disagreed;
    }
    measureBits_(bR, w, bR - 35);
    if (bR - lastCharBit_ > (long long)(5 * baud_)) fig_ = false;   // 5 s without a character: back to letters
    lastCharBit_ = bR;
    if (w == ccir476::kLtrs) { fig_ = false; return; }
    if (w == ccir476::kFigs) { fig_ = true; return; }
    const char c = fig_ ? ccir476::figure(w) : ccir476::letter(w);
    if (c) print_((char32_t)(unsigned char)c);
}

void NavtexRx::print_(char32_t c) {
    // ★ below this quality what would print is mostly guesswork: nothing is printed (the counts still see it)
    if (quality_ < kQualityPrint) return;
    if (onChar) onChar(c);
    if (c == U'\r' || c == U'\n') {               // ZCZC / NNNN are read on the characters, line ends aside
        if (lineN_ != 0) prevNnn_ = lineN_ == 3;   // ★ an empty line keeps what the last full one was
        lineN_ = 0;
        return;
    }
    lineN_ = (c == U'N' && lineN_ >= 0) ? lineN_ + 1 : -1;
    prevNnn_ = false;
    last4_[0] = last4_[1]; last4_[1] = last4_[2]; last4_[2] = last4_[3]; last4_[3] = (char)c;
    if (last4_[0] == 'Z' && last4_[1] == 'C' && last4_[2] == 'Z' && last4_[3] == 'C') {
        message = Counts();
    } else if (last4_[0] == 'N' && last4_[1] == 'N' && last4_[2] == 'N' && last4_[3] == 'N') {
        lastMessage = message;
        message = Counts();
        last4_[3] = 0;
        if (onMessageEnd) onMessageEnd(lastMessage);
    }
}

/* ★★ NNN — AN END ALL THE SAME (12-04). Istanbul (M, 4209 kHz) sends its messages back to back, and the fourth N of every
 * one but the last of a run is not on the air: the next message's phasing takes the place of both its copies (a lone DX
 * copy would print — see decodeSingle_ and the FEC rules). So a message whose last line is exactly NNN, with nothing but
 * line breaks after it, ends when the station moves on: a phasing or idle signal decoded, or the lock lost. Nothing is
 * printed for the missing N — the text stays what was received; the counts go out exactly as at an NNNN. */
void NavtexRx::endAtNnn_() {
    if (!(lineN_ == 3 || (lineN_ == 0 && prevNnn_))) return;
    lineN_ = -1; prevNnn_ = false;
    last4_[0] = last4_[1] = last4_[2] = last4_[3] = 0;
    lastMessage = message;
    message = Counts();
    if (onMessageEnd) onMessageEnd(lastMessage);
}

/** ★★ The RX copy of this character will never come (the input fell silent): the DX copy alone — it, if valid, as one
 *  repaired; else the most likely word over its soft values when clear of the runner-up; else lost. */
void NavtexRx::decodeSingle_(long long bD, long long bR) {
    nextFrom_ = bR + 14;
    const float sg = lpol_ == 1 ? -1.0f : 1.0f;
    float sD[7]; uint8_t wD = 0;
    for (int i = 0; i < 7; ++i) {
        sD[i] = sg * bs_[(size_t)((bD - 6 + i) & (kBits - 1))];
        if (sD[i] > 0) wD |= (uint8_t)(1 << i);
    }
    uint8_t w = 0; int kind = 2;
    if (ccir476::valid(wD)) { w = wD; kind = 1; }
    else if (opt_.mlFec) {
        const uint8_t* ws = ccir476::words();
        float b1 = -1e30f, b2 = -1e30f; uint8_t ml = 0;
        for (int k = 0; k < 35; ++k) {
            float m = 0; for (int i = 0; i < 7; ++i) if (ws[k] >> i & 1) m += sD[i];
            if (m > b1) { b2 = b1; b1 = m; ml = ws[k]; } else if (m > b2) b2 = m;
        }
        if (b1 - b2 >= kMlMargin) { w = ml; kind = 1; }
    }
    emit_(w, kind, false, false, bR);
}

/** Every character whose DX copy is in and whose RX copy is not — at most the last three (the RX copy trails by 35 bits). */
void NavtexRx::flushSingles_() {
    for (long long r = nextFrom_; r - 35 <= nb_ - 1; r += 14) {
        if (r - 35 < 6 || r - 35 < nb_ - kBits + 8) continue;
        if (r <= nb_ - 1) continue;   // its RX copy is in: decodePair_ has had it
        decodeSingle_(r - 35, r);
    }
}

bool NavtexRx::snrOf(const Counts& c, double& sig, double& noise) const {
    if (c.bits < 20) return false;
    const double s2 = c.off / (double)c.bits;
    if (!(s2 > 0)) return false;
    const double fs = front_.inputRate(), fsc = 32767.0 * 32767.0;
    const double nPow = 4 * s2 * baud_ / fs;                     // the noise in baud Hz, one-sided, in A² units
    double a2 = (c.on - s2 * c.ga) / (double)c.bits;             // a real tone of peak A: A²
    if (!(a2 > 0.01 * nPow)) a2 = 0.01 * nPow;                   // nothing measurable: −20 dB, not minus infinity
    sig = 10 * std::log10(a2 / fsc);                             // A²/2 against a full-scale sine's FS²/2
    noise = 10 * std::log10(nPow / fsc);                         // 2σ²·B/fs against FS²/2
    return std::isfinite(sig) && std::isfinite(noise);
}

void NavtexRx::slice_() {
    slCount_ = 0;
    Counts c; c.on = slOn_; c.off = slOff_; c.ga = slGa_; c.bits = slBits_;
    slOn_ = slOff_ = slGa_ = 0; slBits_ = 0;
    double s, n;
    if (onSlice && snrOf(c, s, n)) onSlice(s, n);
}

void NavtexRx::afcWindow_() {
    afcWinBits_ = 0;
    const fsk::cf32 acc = afcAcc_; afcAcc_ = fsk::cf32();
    if (!locked_ || std::abs(acc) <= 0) { afcN_ = 0; return; }
    const double est = std::arg(acc) * front_.rate() / (2 * M_PI);
    afcHist_[0] = afcHist_[1]; afcHist_[1] = afcHist_[2]; afcHist_[2] = est;
    if (++afcN_ < 3) return;
    afcN_ = 3;
    double lo = afcHist_[0], hi = lo, sum = 0;
    for (double e : afcHist_) { lo = std::min(lo, e); hi = std::max(hi, e); sum += e; }
    const double mean = sum / 3;
    if (!((lo > 2.0 || hi < -2.0) && hi - lo < std::max(3.0, 0.5 * std::fabs(mean)))) return;
    const double lim = front_.shift() / 2;
    const double off = std::max(-lim, std::min(lim, afcOff_ + 0.5 * mean)), moved = off - afcOff_;
    if (moved == 0) return;
    afcOff_ = off;
    front_.setCentre(nominal_ + afcOff_);
    for (double& e : afcHist_) e -= moved;
}

} // namespace vibe
