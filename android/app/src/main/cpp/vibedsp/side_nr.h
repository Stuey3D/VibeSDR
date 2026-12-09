#pragma once
// ★★★ FM STEREO SIDE NR (Stuart 12-09, the Radio 2 off-air ladder) — "E is what I imagine MONO would sound like,
//     just with width and depth".
//
// FM stereo's hiss lives in the SIDE: S = (L−R)/2 rides the 38 kHz subcarrier, whose noise is ~20 dB worse than the
// mono channel's. The MID, M = (L+R)/2 — the vocals, the kick, the cymbals' and hi-hats' treble — is nearly clean. A
// linked NR (one gain on both ears, VoiceNR::processLinked) has to judge the mid and the side together, so it dulls
// the mid's treble and still leaves the side's hiss: on 88.9 at ~NR25 it cut the mid 1.4 dB at 10–15 kHz and left
// +5.3 dB of side hiss at 3–6 kHz, and Stuart heard "the Bikini bottom sound and more noise".
//
// This class cleans the SIDE ONLY and never touches the mid:
//   1. STFT on S (N 2048, hop 512 at 48 kHz, √Hann analysis + synthesis — 75 % overlap sums flat).
//   2. NOISE per bin, tracked LIVE by minimum statistics: the smoothed side power's minimum over ~3 s, times a bias
//      factor. Music's side content comes and goes per bin, so the minimum finds the hiss floor beneath it.
//   3. DECISION-DIRECTED gain (Ephraim–Malah, α 0.98): on noise-only bins the gain sits steady at its floor instead of
//      flickering — the flicker WAS the "Bikini bottom" warble on the DJ's voice (Stuart 12-09, versions A/B vs C).
//   4. A HIGH BLEND on the result: the side low-passed (4th-order Butterworth) above a corner — the top of the side
//      is almost all hiss; "less harsh" (Stuart), and the mid keeps every hi-hat.
//
// ONE CONTROL, level 0…1 (the NR slider × Adaptive):
//   0          nothing (bit-exact pass-through, no latency change — the caller still delays the mid by latency()).
//   0 → 0.6    toward "E": β 1.2 / floor −12 dB in 1–6 kHz, β 1.0 / −9 dB elsewhere, blend 8 kHz (the tuned point).
//   0.6 → 0.85 deeper: floors toward −20 dB, the blend corner sliding 8 → 3 kHz.
//   0.85 → 1   the side faded to nothing — MONO. (The caller adds its voice NR on the mid up here, to isolate a DJ on
//              a truly weak signal — Stuart 12-09: "so it can still be cranked up".)
//
// Offline proof on 88.9 (light hiss) vs clean 88.6, side power per band 0.2–1 / 1–3 / 3–6 / 6–10 kHz:
//   as received +1.3 / +3.6 / +7.2 / +6.4 dB → E (offline, whole-file noise) −1.3 / −3.3 / −3.0 / −3.2 dB, mid exact.
//
// Header-only (no build list to touch). One instance per stereo stream, audio thread only. Not thread-safe.
#include <cmath>
#include <cstring>
#include <vector>
#include <algorithm>
#include "third_party/pffft/pffft.h"

namespace vibedsp {

class SideNR {
public:
    static constexpr int kN = 2048, kHop = 512, kK = kN / 2 + 1;

    explicit SideNR(double fs = 48000.0) { configure(fs); }
    ~SideNR() { release(); }
    SideNR(const SideNR&) = delete;
    SideNR& operator=(const SideNR&) = delete;

    void configure(double fs) {
        release();
        fs_ = fs;
        fft_ = pffft_new_setup(kN, PFFFT_REAL);
        buf_ = (float*)pffft_aligned_malloc(sizeof(float) * kN);
        spec_ = (float*)pffft_aligned_malloc(sizeof(float) * kN);
        specM_ = (float*)pffft_aligned_malloc(sizeof(float) * kN);
        work_ = (float*)pffft_aligned_malloc(sizeof(float) * kN);
        win_.resize(kN);
        for (int i = 0; i < kN; i++) win_[i] = (float)std::sin(M_PI * (i + 0.5) / kN);   // √Hann; ×2 at 75 % = flat
        // minimum-statistics window: kSub sub-windows of kSubLen frames each (~3 s in all)
        subLen_ = std::max(8, (int)std::lround(0.375 * fs / kHop));
        reset();
        setLevel(level_);
    }
    void reset() {
        inS_.assign(kR, 0.f); outS_.assign(kR, 0.f); inM_.assign(kR, 0.f);
        fill_ = 0;
        P_.assign(kK, 0.f); prevG2P_.assign(kK, 0.f); G_.assign(kK, 1.f);
        Cr_.assign(kK, 0.f); Ci_.assign(kK, 0.f); Pmm_.assign(kK, 0.f);
        minCur_.assign(kK, 1e30f); minSub_.assign(kSub * kK, 1e30f); noise_.assign(kK, 0.f);
        subFrames_ = 0; subIdx_ = 0; frames_ = 0;
        for (auto& z : bz_) z[0] = z[1] = 0.0;
        haveNoise_ = false;
    }

    /** 0…1 — see the header. Cheap; call every block. */
    void setLevel(float lv) {
        lv = std::max(0.f, std::min(1.f, lv));
        level_ = lv;
        // 0 → 0.6: scale toward E
        const float e = std::min(1.f, lv / 0.6f);
        // 0.6 → 0.85: deeper
        const float d = lv <= 0.6f ? 0.f : std::min(1.f, (lv - 0.6f) / 0.25f);
        betaMid_ = 1.2f * e;  betaOut_ = 1.0f * e;
        floorMidDb_ = -12.f * e - 8.f * d;  floorOutDb_ = -9.f * e - 11.f * d;
        const double corner = lv <= 0.f ? 0.0 : (e < 1.f ? 15000.0 - 7000.0 * e : 8000.0 - 5000.0 * d);
        if (std::fabs(corner - cornerHz_) > 1.0) designBlend(corner);
        // 0.85 → 1: the side fades out
        sideKeep_ = lv <= 0.85f ? 1.f : std::max(0.f, 1.f - (lv - 0.85f) / 0.15f);
    }
    float level() const { return level_; }
    /** Samples of delay this adds (the whole stereo path is delayed by this, mid and side alike). */
    int latency() const { return kN - 1; }   // sample j leaves at fill_ = j + 1 + (kN − 1)

    /** In place on n stereo samples (separate L and R). Mid untouched apart from the shared delay. */
    void process(float* L, float* R, int n) {
        for (int i = 0; i < n; i++) {
            const float m = 0.5f * (L[i] + R[i]), s = 0.5f * (L[i] - R[i]);
            // ★ rings of kR; sample t is final once every frame holding it has been added — at fill_ = t + kN
            inM_[fill_ % kR] = m; inS_[fill_ % kR] = s;
            fill_++;
            if (fill_ % kHop == 0 && fill_ >= kN) frame();
            float so = 0.f, mo = 0.f;
            if (fill_ >= kN) { const long long t = fill_ - kN; so = outS_[t % kR]; outS_[t % kR] = 0.f; mo = inM_[t % kR]; }
            so *= sideKeep_;   // (the high blend acts on the residual only, in frame())
            L[i] = mo + so; R[i] = mo - so;
        }
    }

    /** Diagnostics: the tracked noise floor and gain, per bin (for tests). */
    const std::vector<float>& noise() const { return noise_; }
    const std::vector<float>& gain() const { return G_; }

private:
    static constexpr int kSub = 8, kR = 4 * kN;

    void frame() {
        // the last kN side samples, oldest first, windowed
        const long long start = fill_ - kN;
        for (int i = 0; i < kN; i++) buf_[i] = inS_[(start + i) % kR] * win_[i];
        pffft_transform_ordered((PFFFT_Setup*)fft_, buf_, spec_, work_, PFFFT_FORWARD);
        // pffft ordered real: [0]=DC, [1]=Nyquist, then (re,im) pairs for bins 1…N/2−1
        // ★★★ 12-09 THE MID'S SPECTRUM, for the PREDICTION (Stuart: "a high hat or tambourine in the far LEFT ear that is
        //     gone"): a hard-panned source is in the mid AND the side, identically; the hiss of the two comes from different
        //     parts of the multiplex and is independent. So per bin the side's part that follows the mid,
        //     Ŝ = a·M with a = <S·M*> / <|M|²> (~120 ms), is PROGRAMME — kept untouched; only the residual S − Ŝ (the hiss,
        //     plus genuinely decorrelated width) is cleaned and high-blended. Panned instruments keep their place.
        for (int i = 0; i < kN; i++) buf_[i] = inM_[(start + i) % kR] * win_[i];
        pffft_transform_ordered((PFFFT_Setup*)fft_, buf_, specM_, work_, PFFFT_FORWARD);
        frames_++;
        const bool on = level_ > 0.f;
        /* ★★★ 12-09 A SILENT SIDE IS NOT A NOISE FLOOR (Stuart's In2Beats clip on the TEF): the TEF blends a weak station to
         *  MONO by itself, so most of the time the side is ~zero and the minimum learned "noise = 0" — then the hiss bursts
         *  when the blend opens (the DJ's loud phrases) were never recognised as noise (−0.6 dB on clip 1). A frame whose
         *  whole side sits > 30 dB under its mid is a blended-to-mono frame: it does not feed the minimum, and the last real
         *  noise floor is held. (An SDR's own WFM has no such blend; there the side is never that quiet, so nothing changes.) */
        float sTot = 0.f, mTot = 0.f;
        for (int k = 1; k < kK - 1; k++) { float re, im, mr, mi; bin(k, re, im); binM(k, mr, mi); sTot += re * re + im * im; mTot += mr * mr + mi * mi; }
        const bool blended = sTot < 1e-3f * mTot;   // ★ −30 dB: the TEF's mono measured −33…−43 dB, its stereo bursts −11…−18
        for (int k = 0; k < kK; k++) {
            float re, im;
            bin(k, re, im);
            const float p = re * re + im * im;
            P_[k] = frames_ == 1 ? p : 0.8f * P_[k] + 0.2f * p;   // smoothed power (~50 ms)
            if (!blended) minCur_[k] = std::min(minCur_[k], P_[k]);
        }
        if (++subFrames_ >= subLen_) {   // a sub-window closes: roll the minimum
            for (int k = 0; k < kK; k++) { minSub_[subIdx_ * kK + k] = minCur_[k]; minCur_[k] = 1e30f; }
            subIdx_ = (subIdx_ + 1) % kSub; subFrames_ = 0;
            bool any = false;
            for (int k = 0; k < kK; k++) {
                float mn = 1e30f; for (int j = 0; j < kSub; j++) mn = std::min(mn, minSub_[j * kK + k]);
                if (mn < 1e29f) { noise_[k] = kBias * mn; any = true; }   // ★ else HOLD the last real floor (all-blended window)
            }
            if (any) haveNoise_ = true;
        }
        // the prediction (always tracked, so it is warm when the level comes up)
        for (int k = 0; k < kK; k++) {
            float sr, si, mr, mi; bin(k, sr, si); binM(k, mr, mi);
            const float cr = sr * mr + si * mi, ci = si * mr - sr * mi, pm = mr * mr + mi * mi;
            Cr_[k] = 0.92f * Cr_[k] + 0.08f * cr; Ci_[k] = 0.92f * Ci_[k] + 0.08f * ci; Pmm_[k] = 0.92f * Pmm_[k] + 0.08f * pm;
        }
        auto pred = [&](int k, float& ar, float& ai) {
            const float d = Pmm_[k] + 1e-12f; ar = Cr_[k] / d; ai = Ci_[k] / d;
            const float mag = std::sqrt(ar * ar + ai * ai); if (mag > 1.f) { ar /= mag; ai /= mag; }   // |S| <= |M| for any pan
        };
        if (!on || !haveNoise_) {
            // pass the side through untouched (still windowed + overlap-added, so the path is identical in delay)
            for (int k = 0; k < kK; k++) G_[k] = 1.f;
        } else {
            const float binHz = (float)(fs_ / kN);
            std::vector<float>& g0 = g0_; g0.resize(kK);
            for (int k = 0; k < kK; k++) {
                const float hz = k * binHz; const bool mid = hz >= 1000.f && hz <= 6000.f;
                const float beta = mid ? betaMid_ : betaOut_;
                const float fl = std::pow(10.f, (mid ? floorMidDb_ : floorOutDb_) / 20.f);
                float re, im, mr, mi, ar, ai; bin(k, re, im); binM(k, mr, mi); pred(k, ar, ai);
                re -= ar * mr - ai * mi; im -= ar * mi + ai * mr;   // the residual
                const float v = re * re + im * im, nk = std::max(1e-12f, beta * noise_[k]);
                const float post = v / nk;
                const float prio = 0.98f * prevG2P_[k] / nk + 0.02f * std::max(post - 1.f, 0.f);
                g0[k] = std::max(fl, prio / (1.f + prio));
                prevG2P_[k] = v;   // multiplied by G² below once G is known
            }
            for (int k = 0; k < kK; k++) {
                G_[k] = (g0[std::max(0, k - 1)] + g0[k] + g0[std::min(kK - 1, k + 1)]) / 3.f;
                prevG2P_[k] *= G_[k] * G_[k];
            }
        }
        // apply: S' = Ŝ + G·Hblend·(S − Ŝ). At level 0 (G = 1, no blend) that is S exactly.
        const float binHz2 = (float)(fs_ / kN);
        for (int k = 0; k < kK; k++) {
            float sr, si, mr, mi, ar = 0.f, ai = 0.f; bin(k, sr, si); binM(k, mr, mi);
            if (on && haveNoise_) pred(k, ar, ai);
            const float pr = ar * mr - ai * mi, pi = ar * mi + ai * mr;
            float g = G_[k];
            if (on && cornerHz_ > 0.0) { const double x = k * binHz2 / cornerHz_, x2 = x * x, x4 = x2 * x2; g *= (float)(1.0 / std::sqrt(1.0 + x4 * x4)); }
            const float orr = pr + g * (sr - pr), oi = pi + g * (si - pi);
            if (k == 0) spec_[0] = orr; else if (k == kK - 1) spec_[1] = orr; else { spec_[2 * k] = orr; spec_[2 * k + 1] = oi; }
        }
        pffft_transform_ordered((PFFFT_Setup*)fft_, spec_, buf_, work_, PFFFT_BACKWARD);
        const float sc = 1.f / kN * 0.5f;   // pffft unscaled inverse; √Hann² at 75 % sums to 2
        for (int i = 0; i < kN; i++) outS_[(start + i) % kR] += buf_[i] * win_[i] * sc;
    }
    void binM(int k, float& re, float& im) const {
        if (k == 0) { re = specM_[0]; im = 0.f; }
        else if (k == kK - 1) { re = specM_[1]; im = 0.f; }
        else { re = specM_[2 * k]; im = specM_[2 * k + 1]; }
    }
    void bin(int k, float& re, float& im) const {
        if (k == 0) { re = spec_[0]; im = 0.f; }
        else if (k == kK - 1) { re = spec_[1]; im = 0.f; }
        else { re = spec_[2 * k]; im = spec_[2 * k + 1]; }
    }
    void designBlend(double fc) {
        cornerHz_ = fc;
        if (fc <= 0.0) return;
        const double q[2] = { 0.5412, 1.3066 };
        for (int s = 0; s < 2; s++) {
            const double w = 2.0 * M_PI * fc / fs_, al = std::sin(w) / (2.0 * q[s]), c = std::cos(w), a0 = 1.0 + al;
            bc_[s][0] = (1.0 - c) / 2.0 / a0; bc_[s][1] = (1.0 - c) / a0; bc_[s][2] = (1.0 - c) / 2.0 / a0;
            bc_[s][3] = -2.0 * c / a0; bc_[s][4] = (1.0 - al) / a0;
        }
    }
    float blend(float x) {
        double v = x;
        for (int s = 0; s < 2; s++) {
            const double y = bc_[s][0] * v + bz_[s][0];
            bz_[s][0] = bc_[s][1] * v - bc_[s][3] * y + bz_[s][1];
            bz_[s][1] = bc_[s][2] * v - bc_[s][4] * y;
            v = y;
        }
        return (float)v;
    }
    void release() {
        if (fft_) { pffft_destroy_setup((PFFFT_Setup*)fft_); fft_ = nullptr; }
        if (buf_) { pffft_aligned_free(buf_); buf_ = nullptr; }
        if (spec_) { pffft_aligned_free(spec_); spec_ = nullptr; }
        if (specM_) { pffft_aligned_free(specM_); specM_ = nullptr; }
        if (work_) { pffft_aligned_free(work_); work_ = nullptr; }
    }

    // minimum-statistics bias: the minimum of ~3 s of 50 ms-smoothed noise power sits well under its mean
    static constexpr float kBias = 2.5f;

    double fs_ = 48000.0;
    void* fft_ = nullptr; float* buf_ = nullptr; float* spec_ = nullptr; float* specM_ = nullptr; float* work_ = nullptr;
    std::vector<float> win_, inS_, outS_, inM_;
    long long fill_ = 0;
    std::vector<float> P_, prevG2P_, G_, minCur_, minSub_, noise_, g0_, Cr_, Ci_, Pmm_;
    int subLen_ = 35, subFrames_ = 0, subIdx_ = 0; long long frames_ = 0; bool haveNoise_ = false;
    float level_ = 0.f, betaMid_ = 0.f, betaOut_ = 0.f, floorMidDb_ = 0.f, floorOutDb_ = 0.f, sideKeep_ = 1.f;
    double cornerHz_ = -1.0, bc_[2][5] = {}, bz_[2][2] = {};
};

}  // namespace vibedsp
