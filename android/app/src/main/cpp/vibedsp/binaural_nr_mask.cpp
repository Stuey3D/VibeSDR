// binaural_nr_mask.cpp — ★★ b102 Binaural AM + NR: the NR's leftovers centred. Design, rules and reasons: binaural_nr_mask.h.
#include "binaural_nr_mask.h"
#include "third_party/pffft/pffft.h"

#include <algorithm>
#include <cstring>

namespace vibedsp {

namespace {
inline float clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }
inline float onePole(double tauS, double stepS) { return tauS > 0.0 ? (float)(1.0 - std::exp(-stepS / tauS)) : 1.0f; }
// a sliding ±w mean over bins (clamped at the ends)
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

BinauralNrMask::BinauralNrMask(int sampleRate, int nrLatency, int frame) { configure(sampleRate, nrLatency, frame); }
BinauralNrMask::~BinauralNrMask() { freeAll_(); }

void BinauralNrMask::freeAll_() {
    if (fft_) { pffft_destroy_setup((PFFFT_Setup*)fft_); fft_ = nullptr; }
    if (mem_) { pffft_aligned_free(mem_); mem_ = nullptr; }
}

void BinauralNrMask::configure(int sampleRate, int nrLatency, int frame) {
    freeAll_();
    rate_ = std::max(8000, std::min(192000, sampleRate));
    int n = 64;
    if (frame >= 64) { while (n < frame) n *= 2; }
    else while (n < (int)std::lround(rate_ * 0.0105)) n *= 2;   // ≈ 10.7 ms: 512 at 48 kHz
    n_ = n; h_ = n / 2; k_ = n / 2 + 1; kp_ = (k_ + 3) & ~3;
    d_ = std::max(0, nrLatency);
    fft_ = pffft_new_setup(n_, PFFFT_REAL);
    const size_t total = (size_t)n_ * 15 + (size_t)h_ * 2 + (size_t)(2 * d_ + 4) + (size_t)kp_ * 6 + 64;
    mem_ = (float*)pffft_aligned_malloc(total * sizeof(float));
    std::memset(mem_, 0, total * sizeof(float));
    float* q = mem_;
    auto take = [&](size_t c) { float* r = q; q += (c + 3) & ~size_t(3); return r; };
    win_ = take(n_); dl_ = take(2 * (size_t)d_ + 2);
    iL_ = take(n_); iR_ = take(n_); oL_ = take(n_); oR_ = take(n_); olaL_ = take(n_); olaR_ = take(n_);
    qL_ = take(h_); qR_ = take(h_);
    fr_ = take(n_); sA_ = take(n_); sB_ = take(n_); sL_ = take(n_); sR_ = take(n_); work_ = take(n_);
    pin_ = take(kp_); pout_ = take(kp_); bin_ = take(kp_); bout_ = take(kp_); st_ = take(kp_); sw_ = take(kp_);
    for (int i = 0; i < n_; ++i) win_[i] = (float)std::sqrt(0.5 - 0.5 * std::cos(2.0 * M_PI * i / n_));   // √Hann: PR at 50 %
    setParams(p_);
    reset();
}

void BinauralNrMask::setParams(const Params& p) {
    p_ = p;
    const double hop = (double)h_ / rate_;
    aG_ = onePole(p_.gainS, hop);
    aS_ = onePole(p_.sideS, hop);
}

void BinauralNrMask::setActive(bool on) {
    if (on == on_) return;
    on_ = on;
    reset();
}

void BinauralNrMask::reset() {
    if (!mem_) return;
    std::memset(dl_, 0, sizeof(float) * (2 * (size_t)d_ + 2));
    for (float* b : { iL_, iR_, oL_, oR_, olaL_, olaR_ }) std::memset(b, 0, sizeof(float) * n_);
    std::memset(qL_, 0, sizeof(float) * h_); std::memset(qR_, 0, sizeof(float) * h_);
    for (int b = 0; b < kp_; ++b) { pin_[b] = pout_[b] = 0.0f; st_[b] = sw_[b] = 1.0f; }
    pos_ = dpos_ = frames_ = 0;
    sideMean_ = 1.0f; gMeanDb_ = 0.0f;
}

void BinauralNrMask::processInterleaved(const float* pre, float* post, int n) {
    if (!on_ || n <= 0) return;   // ★★★ not Binaural AM + NR → bit-identical
    const int base = n_ - h_;
    for (int i = 0; i < n; ++i) {
        // the NR input, delayed by the NR's latency → in step with its output
        float il, ir;
        if (d_ > 0) {
            il = dl_[2 * dpos_]; ir = dl_[2 * dpos_ + 1];
            dl_[2 * dpos_] = pre[2 * i]; dl_[2 * dpos_ + 1] = pre[2 * i + 1];
            if (++dpos_ == d_) dpos_ = 0;
        } else { il = pre[2 * i]; ir = pre[2 * i + 1]; }
        iL_[base + pos_] = il; iR_[base + pos_] = ir;
        oL_[base + pos_] = post[2 * i]; oR_[base + pos_] = post[2 * i + 1];
        post[2 * i] = qL_[pos_]; post[2 * i + 1] = qR_[pos_];
        if (++pos_ == h_) { frame_(); pos_ = 0; }
    }
}

void BinauralNrMask::processMid(const float* pre, const float* mid, float* out, int n) {
    if (!on_ || n <= 0) { for (int i = 0; i < n; ++i) out[2 * i] = out[2 * i + 1] = mid[i]; return; }
    mid_ = true;
    const int base = n_ - h_;
    for (int i = 0; i < n; ++i) {
        float il, ir;
        if (d_ > 0) {
            il = dl_[2 * dpos_]; ir = dl_[2 * dpos_ + 1];
            dl_[2 * dpos_] = pre[2 * i]; dl_[2 * dpos_ + 1] = pre[2 * i + 1];
            if (++dpos_ == d_) dpos_ = 0;
        } else { il = pre[2 * i]; ir = pre[2 * i + 1]; }
        iL_[base + pos_] = 0.5f * (il + ir); iR_[base + pos_] = 0.5f * (il - ir);   // M, S of the NR's input
        oL_[base + pos_] = mid[i];                                                     // the NR's middle
        out[2 * i] = qL_[pos_]; out[2 * i + 1] = qR_[pos_];
        if (++pos_ == h_) { frame_(); pos_ = 0; }
    }
}

void BinauralNrMask::frame_() {
    if (mid_) { frameMid_(); return; }
    const int N = n_, H = h_, K = k_;
    auto fwd = [&](const float* x, float* sp) {
        for (int i = 0; i < N; ++i) fr_[i] = x[i] * win_[i];
        pffft_transform_ordered((PFFFT_Setup*)fft_, fr_, sp, work_, PFFFT_FORWARD);
    };
    // ordered real layout: [DC, Nyq, r1, i1, r2, i2, …]
    auto pw = [&](const float* sp, int b) {
        if (b == 0) return sp[0] * sp[0];
        if (b == K - 1) return sp[1] * sp[1];
        return sp[2 * b] * sp[2 * b] + sp[2 * b + 1] * sp[2 * b + 1];
    };
    fwd(iL_, sA_); fwd(iR_, sB_);
    for (int b = 0; b < K; ++b) bin_[b] = pw(sA_, b) + pw(sB_, b);
    fwd(oL_, sL_); fwd(oR_, sR_);
    for (int b = 0; b < K; ++b) bout_[b] = pw(sL_, b) + pw(sR_, b);
    for (float* x : { iL_, iR_, oL_, oR_ }) std::memmove(x, x + H, sizeof(float) * (N - H));
    // ── the NR's gain: both ears' power in and out, smoothed in time, then across ±bins ──
    const float a = frames_ == 0 ? 1.0f : aG_;
    for (int b = 0; b < K; ++b) { pin_[b] += a * (bin_[b] - pin_[b]); pout_[b] += a * (bout_[b] - pout_[b]); }
    boxMean(pin_, bin_, K, p_.bins); boxMean(pout_, bout_, K, p_.bins);   // bin_ / bout_ reused: the smoothed powers
    // ── → the side kept, slow ──
    const float span = std::max(0.1f, p_.hiDb - p_.loDb), as = frames_ == 0 ? 1.0f : aS_;
    const int b0 = std::max(1, (int)std::lround(300.0 * N / rate_)), b1 = std::min(K - 1, (int)std::lround(3500.0 * N / rate_));
    double gsum = 0.0;
    for (int b = 0; b < K; ++b) {
        const float gdb = bin_[b] > 1e-30f ? 10.0f * std::log10(std::max(bout_[b], 1e-30f) / bin_[b]) : 0.0f;   // silence: no fold
        if (b >= b0 && b <= b1) gsum += gdb;
        const float t = p_.sideMin + (1.0f - p_.sideMin) * clamp01((gdb - p_.loDb) / span);
        st_[b] += as * (t - st_[b]);
    }
    gMeanDb_ = (float)(gsum / (double)(b1 - b0 + 1));
    boxMean(st_, sw_, K, p_.bins);
    double sb = 0.0;
    for (int b = b0; b <= b1; ++b) sb += sw_[b];
    sideMean_ = (float)(sb / (double)(b1 - b0 + 1));
    // ── M untouched, S × s: L' = M + sS, R' = M − sS ──
    auto mix = [](float& l, float& r, float g) { const float m = 0.5f * (l + r), d = 0.5f * (l - r) * g; l = m + d; r = m - d; };
    mix(sL_[0], sR_[0], sw_[0]); mix(sL_[1], sR_[1], sw_[K - 1]);
    for (int b = 1; b < K - 1; ++b) { mix(sL_[2 * b], sR_[2 * b], sw_[b]); mix(sL_[2 * b + 1], sR_[2 * b + 1], sw_[b]); }
    // ── synthesis, overlap-add ──
    const float sc = 1.0f / (float)N;
    pffft_transform_ordered((PFFFT_Setup*)fft_, sL_, fr_, work_, PFFFT_BACKWARD);
    for (int i = 0; i < N; ++i) olaL_[i] += fr_[i] * sc * win_[i];
    pffft_transform_ordered((PFFFT_Setup*)fft_, sR_, fr_, work_, PFFFT_BACKWARD);
    for (int i = 0; i < N; ++i) olaR_[i] += fr_[i] * sc * win_[i];
    std::memcpy(qL_, olaL_, sizeof(float) * H); std::memcpy(qR_, olaR_, sizeof(float) * H);
    std::memmove(olaL_, olaL_ + H, sizeof(float) * (N - H)); std::memset(olaL_ + (N - H), 0, sizeof(float) * H);
    std::memmove(olaR_, olaR_ + H, sizeof(float) * (N - H)); std::memset(olaR_ + (N - H), 0, sizeof(float) * H);
    ++frames_;
}

void BinauralNrMask::frameMid_() {
    const int N = n_, H = h_, K = k_;
    auto fwd = [&](const float* x, float* sp) {
        for (int i = 0; i < N; ++i) fr_[i] = x[i] * win_[i];
        pffft_transform_ordered((PFFFT_Setup*)fft_, fr_, sp, work_, PFFFT_FORWARD);
    };
    auto pw = [&](const float* sp, int b) {
        if (b == 0) return sp[0] * sp[0];
        if (b == K - 1) return sp[1] * sp[1];
        return sp[2 * b] * sp[2 * b] + sp[2 * b + 1] * sp[2 * b + 1];
    };
    fwd(iL_, sA_);  // M in
    fwd(iR_, sB_);  // S in
    fwd(oL_, sL_);  // M out (the NR's)
    for (float* x : { iL_, iR_, oL_ }) std::memmove(x, x + H, sizeof(float) * (N - H));
    const float a = frames_ == 0 ? 1.0f : aG_;
    for (int b = 0; b < K; ++b) { pin_[b] += a * (pw(sA_, b) - pin_[b]); pout_[b] += a * (pw(sL_, b) - pout_[b]); }
    boxMean(pin_, bin_, K, p_.bins); boxMean(pout_, bout_, K, p_.bins);
    const float span = std::max(0.1f, p_.hiDb - p_.loDb), as = frames_ == 0 ? 1.0f : aS_;
    const int b0 = std::max(1, (int)std::lround(300.0 * N / rate_)), b1 = std::min(K - 1, (int)std::lround(3500.0 * N / rate_));
    double gsum = 0.0;
    for (int b = 0; b < K; ++b) {
        const float r = bin_[b] > 1e-30f ? std::min(1.0f, bout_[b] / bin_[b]) : 1.0f;   // the NR's smoothed power gain, ≤ 1
        const float gdb = 10.0f * std::log10(std::max(r, 1e-6f));
        if (b >= b0 && b <= b1) gsum += gdb;
        const float s = p_.sideMin + (1.0f - p_.sideMin) * clamp01((gdb - p_.loDb) / span);
        st_[b] += as * (std::sqrt(r) * s - st_[b]);   // the side's gain: the NR's (smoothed) × the fold
    }
    gMeanDb_ = (float)(gsum / (double)(b1 - b0 + 1));
    boxMean(st_, sw_, K, p_.bins);
    double sb = 0.0;
    for (int b = b0; b <= b1; ++b) sb += sw_[b];
    sideMean_ = (float)(sb / (double)(b1 - b0 + 1));
    // L = M_nr + g·S, R = M_nr − g·S
    auto mix = [](float m, float s, float g, float& l, float& r) { l = m + g * s; r = m - g * s; };
    float l0, r0, l1, r1;
    mix(sL_[0], sB_[0], sw_[0], l0, r0); mix(sL_[1], sB_[1], sw_[K - 1], l1, r1);
    for (int b = 1; b < K - 1; ++b) {
        float a1, a2, c1, c2;
        mix(sL_[2 * b], sB_[2 * b], sw_[b], a1, a2); mix(sL_[2 * b + 1], sB_[2 * b + 1], sw_[b], c1, c2);
        sL_[2 * b] = a1; sR_[2 * b] = a2; sL_[2 * b + 1] = c1; sR_[2 * b + 1] = c2;
    }
    sL_[0] = l0; sR_[0] = r0; sL_[1] = l1; sR_[1] = r1;
    const float sc = 1.0f / (float)N;
    pffft_transform_ordered((PFFFT_Setup*)fft_, sL_, fr_, work_, PFFFT_BACKWARD);
    for (int i = 0; i < N; ++i) olaL_[i] += fr_[i] * sc * win_[i];
    pffft_transform_ordered((PFFFT_Setup*)fft_, sR_, fr_, work_, PFFFT_BACKWARD);
    for (int i = 0; i < N; ++i) olaR_[i] += fr_[i] * sc * win_[i];
    std::memcpy(qL_, olaL_, sizeof(float) * H); std::memcpy(qR_, olaR_, sizeof(float) * H);
    std::memmove(olaL_, olaL_ + H, sizeof(float) * (N - H)); std::memset(olaL_ + (N - H), 0, sizeof(float) * H);
    std::memmove(olaR_, olaR_ + H, sizeof(float) * (N - H)); std::memset(olaR_ + (N - H), 0, sizeof(float) * H);
    ++frames_;
}

} // namespace vibedsp
