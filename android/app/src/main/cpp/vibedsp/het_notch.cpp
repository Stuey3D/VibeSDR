// het_notch.cpp — ★★ b101 the whistle notch (het_notch.h has the why).
#include "het_notch.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace vibedsp {

namespace {
constexpr double kTwoPi = 6.283185307179586;
inline float db10(double r) { return (float)(10.0 * std::log10(std::max(r, 1e-30))); }
/** Parabolic peak offset (bins, ±0.5) on log power. */
inline double interpPeak(double a, double b, double c) {
    a = std::log(a + 1e-30); b = std::log(b + 1e-30); c = std::log(c + 1e-30);
    const double den = a - 2.0 * b + c;
    return den < 0.0 ? std::max(-0.5, std::min(0.5, 0.5 * (a - c) / den)) : 0.0;
}
} // namespace

HetNotch::HetNotch() { configure(48000.0); }
HetNotch::~HetNotch() = default;

void HetNotch::configure(double audioFs) {
    fs_ = audioFs > 0.0 ? audioFs : 48000.0;
    alpha_ = (float)(1.0 - std::exp(-kTwoPi * kLpHz / fs_));
    dgOn_ = (float)(1.0 / (0.040 * fs_));
    dgOff_ = (float)(1.0 / (0.100 * fs_));
    prerollN_ = (int)(0.08 * fs_);
    aRing_.assign(kNa, 0.0f); aLin_.assign(kNa, 0.0f); aWin_.resize(kNa); aP_.assign(kNa / 2 + 1, 0.0f);
    aOut_.assign(kNa / 2 + 1, cf32{});
    for (int i = 0; i < kNa; ++i) aWin_[i] = (float)(0.5 - 0.5 * std::cos(kTwoPi * i / kNa));
    if (!aFft_) aFft_.reset(new RealFFT(kNa));
    reset();
}

void HetNotch::reset() {
    for (auto& c : car_) c = Carrier{};
    for (auto& c : canc_) c = Canc{};
    iqFill_ = 0; aPos_ = 0; aSince_ = 0; aFilled_ = 0;
    estValid_ = false;
}

int HetNotch::activeTones() const { int k = 0; for (auto& c : canc_) k += (c.live && c.g > 0.0f); return k; }
float HetNotch::strongestHz() const {
    const Canc* b = nullptr;
    for (auto& c : canc_) if (c.live && c.state == 1 && (!b || c.promDb > b->promDb)) b = &c;
    return b ? (float)(b->side * b->omega * fs_ / kTwoPi) : 0.0f;
}
bool HetNotch::Carrier::confirmed() const {
    if (!live) return false;
    if (believed) return true;   // ★ sticky for the line's life: a carrier does not stop being one when two beats cross
    if (age < kConfirmS) return false;
    if (age < kStableS || offHi - offLo > kMaxWanderHz || maxStep > kMaxStepHz) return false;   // ★★ b102 a wandering line is a note, not a carrier
    if (asym >= 0.6f) return true;
    if (std::fabs(off) < kMirrorMinHz) return false;   // ★★ b102 a balanced mirrored pair this close in is our own programme
    return age >= kMirrorConfirmS && std::abs(q) < kMaxCoherence * std::max(qAbs, 1e-300);
}
int HetNotch::confirmedCarriers() const { int k = 0; for (auto& c : car_) k += c.confirmed(); return k; }

// ── the channel IQ ─────────────────────────────────────────────────────────────────────────────────────────────────
void HetNotch::initIq_(double chFs) {
    iqFs_ = chFs;
    int n = 2048;
    while (n < chFs / 5.0 && n < 16384) n <<= 1;    // ≤ 5 Hz bins (≈3 Hz at the usual 24–30 kHz AM channel)
    nIq_ = n; hopIq_ = n; iqFill_ = 0;   // ★ no overlap: a carrier does not need it, and it halves the cost
    iqBuf_.assign(n, cf32{}); iqIn_.assign(n, cf32{}); iqOut_.assign(n, cf32{});
    iqWin_.resize(n); iqP_.assign(n, 0.0f); tmp_.reserve(n);
    for (int i = 0; i < n; ++i) iqWin_[i] = (float)(0.5 - 0.5 * std::cos(kTwoPi * i / n));
    iqFft_.reset(new ComplexFFT(n));
    for (auto& c : car_) c = Carrier{};
}

void HetNotch::feedIq(const cf32* iq, int n, double chFs) {
    if (!iq || n <= 0 || chFs <= 0.0) return;
    if (chFs != iqFs_ || !iqFft_) initIq_(chFs);
    int i = 0;
    while (i < n) {
        const int k = std::min(nIq_ - iqFill_, n - i);
        std::memcpy(iqBuf_.data() + iqFill_, iq + i, sizeof(cf32) * (size_t)k);
        iqFill_ += k; i += k;
        if (iqFill_ == nIq_) {
            analyseIq_();
            std::memmove(iqBuf_.data(), iqBuf_.data() + hopIq_, sizeof(cf32) * (size_t)(nIq_ - hopIq_));
            iqFill_ = nIq_ - hopIq_;
        }
    }
}

void HetNotch::analyseIq_() {
    const int N = nIq_;
    const double bin = iqFs_ / N;
    for (int i = 0; i < N; ++i) iqIn_[i] = iqBuf_[i] * iqWin_[i];
    iqFft_->forward(iqIn_.data(), iqOut_.data());
    for (int k = 0; k < N; ++k) iqP_[k] = std::norm(iqOut_[k]);
    // ★ the neighbourhood floor: a running sum of ln P (circular, doubled so any ±300 Hz window is one difference) — a
    //   geometric mean, robust to the lines it surrounds and O(1) a bin (a median per candidate cost ~5 ms/s on AM music)
    lnSum_.resize((size_t)(2 * N + 1));
    lnSum_[0] = 0.0;
    for (int k = 0; k < 2 * N; ++k) lnSum_[(size_t)k + 1] = lnSum_[(size_t)k] + std::log((double)iqP_[(size_t)(k % N)] + 1e-30);
    auto P = [&](int s) { return (double)iqP_[(size_t)(s < 0 ? s + N : (s >= N ? s - N : s))]; };   // signed bin (|s| < N)
    tmp_.assign(iqP_.begin(), iqP_.end());
    std::nth_element(tmp_.begin(), tmp_.begin() + N / 2, tmp_.end());
    const double med = std::max(1e-30, (double)tmp_[N / 2]);
    // our carrier: the strongest line within ±300 Hz of the dial (none on a suppressed-carrier signal → the dial)
    const int rc = std::max(2, (int)(300.0 / bin));
    int sc = 0; double pc = -1.0;
    for (int s = -rc; s <= rc; ++s) if (P(s) > pc) { pc = P(s); sc = s; }
    const double fref = pc >= 100.0 * med ? (sc + interpPeak(P(sc - 1), P(sc), P(sc + 1))) * bin : 0.0;
    // neighbour lines
    struct Cand { float off; double p; bool asym; std::complex<double> q; };
    constexpr int kCand = 32;
    Cand cand[kCand]; int nc = 0;
    const double hiOff = std::min((double)kMaxOffHz, 0.47 * iqFs_);
    const int sLo = (int)std::floor((fref - hiOff) / bin), sHi = (int)std::ceil((fref + hiOff) / bin);
    const int w300 = std::max(6, (int)(300.0 / bin));
    for (int s = sLo + 2; s <= sHi - 2; ++s) {
        const double f = s * bin, off = f - fref;
        if (std::fabs(off) < kMinHz || std::fabs(off) > hiOff) continue;
        const double p = P(s);
        if (p < 31.6 * med || p < P(s - 1) || p < P(s + 1) || p < P(s - 2) || p < P(s + 2)) continue;
        // ln-mean over [s−w, s+w] minus [s−4, s+4], in the doubled index space (s may be negative)
        const auto lnRange = [&](int a, int b) { const int o = a < 0 ? N : 0; return lnSum_[(size_t)(b + o + 1)] - lnSum_[(size_t)(a + o)]; };
        const double lnFloor = (lnRange(s - w300, s + w300) - lnRange(s - 4, s + 4)) / (2.0 * w300 - 8.0);
        // ★ +2.5 dB: the geometric mean of exponentially-distributed bin powers sits 2.5 dB under their mean
        if (db10(p) - (float)(10.0 * lnFloor / std::log(10.0)) - 2.5f < kIqLineDb) continue;
        const double fi = (s + interpPeak(P(s - 1), p, P(s + 1))) * bin;
        const int sm = (int)std::lround((fref - (fi - fref)) / bin);
        double pm = -1.0; int tm = sm;
        for (int t = sm - 2; t <= sm + 2; ++t) if (P(t) > pm) { pm = P(t); tm = t; }
        // U·L·conj(C)²: still for our own double sideband, spinning for two independent carriers (normalised per frame)
        const auto X = [&](int t) { return std::complex<double>(iqOut_[(size_t)((t % N + N) % N)]); };
        std::complex<double> q = X(s) * X(tm) * std::conj(X(sc) * X(sc));
        const double qa = std::abs(q);
        q = qa > 0.0 ? q / qa : std::complex<double>{};
        const Cand c{ (float)(fi - fref), p, db10(p / std::max(pm, 1e-30)) >= kMirrorDb, q };
        if (nc < kCand) cand[nc++] = c;
        else { int w = 0; for (int j = 1; j < nc; ++j) if (cand[j].p < cand[w].p) w = j; if (cand[w].p < p) cand[w] = c; }
    }
    // strongest first (the slots go to the strongest lines), and a one-sided line must DOMINATE its own ±kDomHz: a
    // neighbour's carrier stands ≥ kDomDb over the notes of its own programme (each sideband ≤ −6 dB at 100 %), so a
    // one-sided line with a stronger one-sided line beside it is that neighbour's programme, not a carrier
    std::sort(cand, cand + nc, [](const Cand& x, const Cand& y) { return x.p > y.p; });
    bool drop[kCand] = {};
    for (int j = 0; j < nc; ++j) {
        if (!cand[j].asym) continue;
        for (int k = 0; k < j; ++k)
            if (cand[k].asym && !drop[k] && std::fabs(cand[k].off - cand[j].off) < kDomHz && cand[k].p > cand[j].p * kDomRatio) { drop[j] = true; break; }
    }
    // persistence: a carrier is a line that stays (±10 Hz from frame to frame); a confirmed one rides out ~2 s of QSB
    const float dt = (float)(hopIq_ / iqFs_);
    bool used[kCand] = {};
    for (auto& tr : car_) {
        if (!tr.live) continue;
        int best = -1; float bd = 10.0f;
        for (int j = 0; j < nc; ++j) if (!used[j] && !drop[j] && std::fabs(cand[j].off - tr.off) < bd) { bd = std::fabs(cand[j].off - tr.off); best = j; }
        if (best >= 0) {
            used[best] = true;
            if (!tr.believed) tr.maxStep = std::max(tr.maxStep, std::fabs(cand[best].off - tr.off));
            tr.off = cand[best].off; tr.age += dt; tr.miss = 0; tr.p = (float)cand[best].p;
            if (!tr.believed) { tr.offLo = std::min(tr.offLo, tr.off); tr.offHi = std::max(tr.offHi, tr.off); }
            tr.asym += 0.25f * ((cand[best].asym ? 1.0f : 0.0f) - tr.asym);
            tr.q += 0.15 * (cand[best].q - tr.q); tr.qAbs += 0.15 * (1.0 - tr.qAbs);
            if (!tr.believed && tr.confirmed()) tr.believed = true;
        } else if (++tr.miss > (tr.confirmed() ? (int)(2.0f / dt) : 3)) tr = Carrier{};
    }
    for (int j = 0; j < nc; ++j) {
        if (used[j] || drop[j]) continue;
        if (!cand[j].asym && std::fabs(cand[j].off) < kMirrorMinHz) continue;   // ★★ b102 can never be confirmed: no slot for it
        Carrier* slot = nullptr;
        for (auto& tr : car_) if (!tr.live) { slot = &tr; break; }
        if (!slot) {   // full: the weakest line not yet believed makes way for a stronger one
            for (auto& tr : car_) if (!tr.confirmed() && tr.p < cand[j].p && (!slot || tr.p < slot->p)) slot = &tr;
            if (!slot) continue;
        }
        *slot = Carrier{};
        slot->live = true; slot->off = cand[j].off; slot->offLo = slot->offHi = cand[j].off; slot->p = (float)cand[j].p; slot->asym = cand[j].asym ? 1.0f : 0.0f;
        slot->q = cand[j].q; slot->qAbs = 1.0;
    }
}

// ── the audio ──────────────────────────────────────────────────────────────────────────────────────────────────────
void HetNotch::analyseAudio_() {
    // the predictions: confirmed neighbour carriers on the sideband(s) this detector reproduces
    float pred[kMaxCarriers + 8]; int np = 0;
    if (forced_) {
        for (float h : forcedHz_) if (np < (int)(sizeof pred / sizeof pred[0])) pred[np++] = h;
    } else {
        for (auto& c : car_) {
            if (!c.confirmed()) continue;
            if (sides_ == Sides::Upper && c.off < 0) continue;
            if (sides_ == Sides::Lower && c.off > 0) continue;
            if (edgeHz_ > 0.0f && std::fabs(c.off) > edgeHz_) continue;   // beyond the passband: not heard, not touched
            pred[np++] = c.off;
        }
    }
    for (auto& c : canc_) c.seen = false;
    if (np > 0) {
        for (int i = 0; i < kNa; ++i) aLin_[i] = aRing_[(size_t)((aPos_ + i) % kNa)] * aWin_[i];
        aFft_->forward(aLin_.data(), aOut_.data());
        const int B = kNa / 2 + 1;
        for (int k = 0; k < B; ++k) aP_[k] = std::norm(aOut_[k]);
        const double bin = fs_ / kNa;
        for (int j = 0; j < np; ++j) {
            const double fa = std::fabs(pred[j]);
            const int side = pred[j] < 0 ? -1 : 1;
            const int k0 = std::max(2, (int)((fa - kSearchHz) / bin)), k1 = std::min(B - 3, (int)((fa + kSearchHz) / bin));
            if (k1 <= k0) continue;
            int kp = k0;
            for (int k = k0; k <= k1; ++k) if (aP_[k] > aP_[kp]) kp = k;
            if (kp == k0 || kp == k1) continue;                       // the rising edge of something else, not a line
            const double fpk = (kp + interpPeak(aP_[kp - 1], aP_[kp], aP_[kp + 1])) * bin;
            const int w = (int)(300.0 / bin), ex = (int)(20.0 / bin) + 1;
            tmp_.clear();
            for (int k = std::max(1, kp - w); k <= std::min(B - 1, kp + w); ++k) if (std::abs(k - kp) > ex) tmp_.push_back(aP_[k]);
            if (tmp_.size() < 8) continue;
            std::nth_element(tmp_.begin(), tmp_.begin() + tmp_.size() / 2, tmp_.end());
            const float prom = db10(aP_[kp] / std::max(1e-30, (double)tmp_[tmp_.size() / 2]));
            // match a running canceller (±20 Hz), else start one when the tone is plainly there
            Canc* m = nullptr; double bd = 20.0;
            for (auto& c : canc_) if (c.live && !c.seen && std::fabs(c.fMeas - fpk) < bd) { bd = std::fabs(c.fMeas - fpk); m = &c; }
            if (m) {
                m->seen = true; m->miss = 0; m->promDb = prom; m->fMeas = fpk; m->side = side;
                const double fNow = m->omega * fs_ / kTwoPi;
                if (std::fabs(fNow - fpk) > 6.0) { m->omega = kTwoPi * fpk / fs_; m->wr = std::cos(m->omega); m->wi = std::sin(m->omega); }
                if (prom >= kReleaseDb) m->low = 0;
                else if (++m->low >= 2 && m->state != 2) m->state = 2;
                if (m->state == 2 && prom >= kEngageDb) { m->state = 1; m->low = 0; }   // back before it was gone
            } else if (prom >= kEngageDb) {
                for (auto& c : canc_) if (!c.live) { startCanc_(c, fpk, side, prom); c.seen = true; break; }
            }
        }
    }
    // the gate closed (no carrier predicts it) or the tone was not found: release after ~0.5 s
    for (auto& c : canc_) if (c.live && !c.seen && ++c.miss >= 3 && c.state != 2) c.state = 2;
}

void HetNotch::startCanc_(Canc& c, double hz, int side, float prom) {
    c = Canc{};
    c.live = true; c.state = 0; c.fMeas = hz; c.side = side; c.promDb = prom;
    c.omega = kTwoPi * hz / fs_; c.wr = std::cos(c.omega); c.wi = std::sin(c.omega);
    c.preroll = prerollN_;
}

// ── the cancellers ─────────────────────────────────────────────────────────────────────────────────────────────────
bool HetNotch::process(float* l, float* r, int n) {
    estValid_ = false;
    if (!l || n <= 0) return false;
    // the audio analysis reads the INPUT (a tone being cancelled must stay visible to it)
    for (int i = 0; i < n; ++i) {
        aRing_[(size_t)aPos_] = r ? 0.5f * (l[i] + r[i]) : l[i];
        if (++aPos_ == kNa) aPos_ = 0;
    }
    aFilled_ = std::min(kNa, aFilled_ + n);
    aSince_ += n;
    if (aSince_ >= kHopA) {
        aSince_ = 0;
        if (aFilled_ >= kNa) analyseAudio_();
    }
    bool any = false;
    for (auto& c : canc_) if (c.live) { any = true; break; }
    if (!any) return false;
    bool touched = false;
    for (auto& c : canc_) if (c.live && (c.g > 0.0f || (c.state == 1 && c.preroll <= 0) || (c.state == 0 && c.preroll <= n))) { touched = true; break; }
    if (touched) { est_.resize((size_t)n); std::memcpy(est_.data(), l, sizeof(float) * (size_t)n); }
    const float a = alpha_;
    constexpr int kB = 32;
    for (auto& c : canc_) {
        if (!c.live) continue;
        double pr = c.pr, pi = c.pi;
        float aLr = c.aLr, aLi = c.aLi, aRr = c.aRr, aRi = c.aRi, g = c.g;
        for (int i = 0; i < n; ++i) {
            const float cr = (float)pr, ci = (float)pi;
            const float xl = l[i];
            aLr += a * (2.0f * xl * cr - aLr);
            aLi += a * (-2.0f * xl * ci - aLi);
            if (g > 0.0f) l[i] = xl - g * (aLr * cr - aLi * ci);
            if (r) {
                const float xr = r[i];
                aRr += a * (2.0f * xr * cr - aRr);
                aRi += a * (-2.0f * xr * ci - aRi);
                if (g > 0.0f) r[i] = xr - g * (aRr * cr - aRi * ci);
            }
            const double npr = pr * c.wr - pi * c.wi;
            pi = pr * c.wi + pi * c.wr; pr = npr;
            // the gain ramps: shadow → on → (releasing) → gone
            if (c.state == 0) { if (--c.preroll <= 0) c.state = 1; }
            else if (c.state == 1) { if (g < 1.0f) g = std::min(1.0f, g + dgOn_); }
            else { g -= dgOff_; if (g <= 0.0f) { g = 0.0f; c.live = false; break; } }
            if (++c.blk >= kB) {
                c.blk = 0;
                // the FLL: the amplitude's rotation over the block is the frequency error
                const float sr = r ? aLr + aRr : aLr, si = r ? aLi + aRi : aLi;
                const float xr = sr * c.prevR + si * c.prevI, xi = si * c.prevR - sr * c.prevI;
                const float m2 = sr * sr + si * si;
                if (m2 > 1e-14f && (c.prevR != 0.0f || c.prevI != 0.0f)) {
                    const double err = std::atan2((double)xi, (double)xr) / kB;
                    double om = c.omega + kFll * err;
                    const double lim = kTwoPi * 12.0 / fs_, f0 = kTwoPi * c.fMeas / fs_;
                    om = std::min(f0 + lim, std::max(f0 - lim, om));
                    if (om != c.omega) { c.omega = om; c.wr = std::cos(om); c.wi = std::sin(om); }
                }
                c.prevR = sr; c.prevI = si;
                const double mag = std::sqrt(pr * pr + pi * pi);
                pr /= mag; pi /= mag;
            }
        }
        if (!c.live) { c = Canc{}; continue; }
        c.pr = pr; c.pi = pi; c.aLr = aLr; c.aLi = aLi; c.aRr = aRr; c.aRi = aRi; c.g = g;
    }
    if (!touched) return false;
    for (int i = 0; i < n; ++i) est_[i] -= l[i];
    estValid_ = true;
    return true;
}

} // namespace vibedsp
