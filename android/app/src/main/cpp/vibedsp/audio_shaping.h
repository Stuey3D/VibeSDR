// audio_shaping.h — ★★★ 12-24 AUDIO SHAPING: the listener's own EQ, preamp, compressor and limiter, LAST before the
// headphones (Stuart 12-07 / 12-22 / 12-24 — memory client_eq_plan). One implementation for every client: the Mac / iOS
// app (Swift, through the C API in audio_shaping.cpp), Android (the NDK build) and the web client (WebAssembly, in the
// playout worklet). Never on a server: "the EQ should work on the finalised signal", "user side always".
//
// ★★★ THE CHAIN, in order:  EQ (15 bands) → preamp → compressor (Off / Light / Heavy) → limiter (ceiling −1 dBFS).
//     It is the last thing before the headphones. The recorder and the transcriber are BEFORE it: a recording is the received audio, not the tone a
//     listener chose for their headphones.
// ★★★ NEUTRAL = UNTOUCHED. Every band 0 dB, preamp 0 dB, compressor off → active() is false and process() returns without
//     touching a sample (no filter runs, no delay). Leaving neutral or returning to it crossfades over kFadeMs between the
//     untouched input and the shaped output (which runs kLookMs behind it — a 20 ms comb, never a gap or a click); once
//     faded out the state is dropped.
// ★★ THE BANDS ARE THE ANALYSER'S COLUMNS (src/utils/hifiAnalyser.ts SA_BANDS, the TEF screen's 15 columns): the slider
//    under a column moves exactly what that column shows. Peaking filters (RBJ cookbook), ±12 dB, Q for 2/3-octave spacing.
//    ★ The bands OVERLAP, so fifteen sliders at +6 would give +9 between some of them: the filters' own gains are SOLVED
//      (solve_) so the response AT EACH CENTRE equals its slider — what the slider says is what you get.
//    Gains GLIDE (kGlideDbPerSub per kSub samples) — a slider dragged fast never steps the filter, so it never zips.
//    Double-precision state: a 25 Hz peak at 48 kHz in float is noisy.
// ★★ LEVEL MATCHED: a preset carries a trim (presets in audio_shaping_presets.h, measured by test-audio-shaping) so picking
//    one does not simply sound LOUDER — louder always reads as better. A listener's own curve gets no trim: what they
//    push up, they hear up, and the limiter is the guard.
// ★★ THE LIMITER: a look-ahead peak limiter (kLookMs) on the linked pair (one gain on both ears — the image never moves),
//    release kRelMs, then a hard ceiling for anything the look-ahead could not catch. It only engages when shaping is
//    active; it caps what this app sends, it cannot override the device's own volume.
// ★ Not thread-safe as an object: set*() from any thread are atomics read at the start of each block; process() on the
//   one audio thread.
#pragma once
#include <atomic>
#include <cmath>
#include <cstring>
#include <algorithm>

namespace vibedsp {

class AudioShaper {
public:
    static constexpr int   kBands = 15;
    static constexpr float kMaxDb = 12.0f, kMinDb = -12.0f;
    static constexpr float kPreMinDb = -6.0f, kPreMaxDb = 12.0f;
    static constexpr float kQ = 1.2f;               ///< wider than 2/3-octave's 2.15: with the solve, ±0.6 dB between centres (bench: Q 1.2–2.15)
    static constexpr float kProtoDb = 12.0f;        ///< the gain the interaction matrix is measured at
    static constexpr float kSolveMaxDb = 24.0f;     ///< a solved filter gain never beyond this
    static constexpr int   kSub = 32;               ///< samples per glide step / coefficient update
    static constexpr float kGlideDbPerSub = 0.4f;   ///< ≈ 600 dB/s: a 24 dB swing in 40 ms, never a step
    static constexpr float kFadeMs = 20.0f;         ///< neutral ↔ shaped crossfade
    static constexpr float kCeiling = 0.891251f;    ///< −1 dBFS
    static constexpr float kLookMs = 1.5f;          ///< limiter look-ahead (also its attack)
    static constexpr float kRelMs = 120.0f;         ///< limiter release
    static constexpr int   kMaxLook = 256;          ///< up to 96 kHz × 1.5 ms with room

    /** The 15 centres — must equal SA_BANDS (hifiAnalyser.ts) and the web's / Swift's copies. */
    static constexpr float kHz[kBands] = { 25, 40, 63, 100, 160, 250, 400, 630, 1000, 1600, 2500, 4000, 6300, 10000, 16000 };

    enum Comp { CompOff = 0, CompLight = 1, CompHeavy = 2 };

    AudioShaper() { for (auto& b : want_) b.store(0.0f); reset_(); }

    // ── Settings (any thread) ───────────────────────────────────────────────────────────────────────────
    void setBand(int i, float db) { if (i >= 0 && i < kBands) want_[i].store(clampf(db, kMinDb, kMaxDb), std::memory_order_relaxed); }
    float band(int i) const { return (i >= 0 && i < kBands) ? want_[i].load(std::memory_order_relaxed) : 0.0f; }
    void setPreamp(float db) { preWant_.store(clampf(db, kPreMinDb, kPreMaxDb), std::memory_order_relaxed); }
    /** The preset's level match (dB, added to the preamp; 0 for a listener's own curve). */
    void setTrim(float db) { trimWant_.store(clampf(db, -12.0f, 12.0f), std::memory_order_relaxed); }
    void setCompressor(int mode) { comp_.store(mode < 0 ? 0 : (mode > 2 ? 2 : mode), std::memory_order_relaxed); }

    /** True while the settings ask for anything (or it is still fading out). */
    bool wanted() const {
        if (comp_.load(std::memory_order_relaxed) != CompOff) return true;
        if (std::fabs(preWant_.load(std::memory_order_relaxed) + trimWant_.load(std::memory_order_relaxed)) > 0.01f) return true;
        for (auto& b : want_) if (std::fabs(b.load(std::memory_order_relaxed)) > 0.01f) return true;
        return false;
    }
    bool active() const { return wanted() || mix_ > 0.0f; }

    // ── Meters (any thread; advisory) ───────────────────────────────────────────────────────────────────
    /** The limiter's gain reduction right now, dB (≤ 0). The card's "limiting" light. */
    float limiterDb() const { return limDb_.load(std::memory_order_relaxed); }
    /** The compressor's gain reduction, dB (≤ 0). */
    float compressorDb() const { return compDb_.load(std::memory_order_relaxed); }

    // ── Audio (the audio thread) ────────────────────────────────────────────────────────────────────────
    /** In place, planar. r may be null (mono) or equal to l. fs in Hz; a change of rate resets the state. */
    void process(float* l, float* r, int n, float fs) {
        if (n <= 0 || !l) return;
        const bool want = wanted();
        if (!want && mix_ <= 0.0f) { if (live_) reset_(); return; }
        if (fs != fs_) { fs_ = fs; reset_(); setupRate_(); }
        if (!live_) { live_ = true; primeFilters_(); }
        const bool stereo = r && r != l;
        const float fadeStep = 1.0f / std::max(1.0f, kFadeMs * 0.001f * fs_);
        for (int off = 0; off < n; off += kSub) {
            const int m = std::min(kSub, n - off);
            glide_();
            float* L = l + off; float* R = stereo ? r + off : nullptr;
            for (int i = 0; i < m; i++) {
                const float dl = L[i], dr = R ? R[i] : dl;
                double xl = dl, xr = dr;
                for (int b = 0; b < kBands; b++) {
                    if (!on_[b]) continue;
                    xl = bq_[b][0].run(xl, co_[b]);
                    if (R) xr = bq_[b][1].run(xr, co_[b]);
                }
                float yl = (float)xl * preLin_, yr = R ? (float)xr * preLin_ : yl;
                compress_(yl, yr);
                limit_(yl, yr);   // → kLookMs late, limited
                /* crossfade toward / away from the shaped sound. ★ The dry side is the UNDELAYED input — the sound that
                 *  was playing — so engaging never inserts the look-ahead's empty buffer as a gap; the 1.5 ms offset
                 *  between the two is a comb for the 20 ms of the fade only. */
                if (want) { if (mix_ < 1.0f) mix_ = std::min(1.0f, mix_ + fadeStep); }
                else mix_ = std::max(0.0f, mix_ - fadeStep);
                L[i] = mix_ >= 1.0f ? yl : dl + (yl - dl) * mix_;
                if (R) R[i] = mix_ >= 1.0f ? yr : dr + (yr - dr) * mix_;
            }
            flushDenormals_();
        }
        limDb_.store(limGr_ < 1.0f ? 20.0f * std::log10(std::max(1e-6f, limGr_)) : 0.0f, std::memory_order_relaxed);
        compDb_.store(compGrDb_, std::memory_order_relaxed);
        if (!want && mix_ <= 0.0f) reset_();
    }

    /** The EQ's own response at hz (dB, excluding preamp/trim) for the current CURRENT (glided) gains — for tests. */
    double responseDb(double hz) const {
        const double w = 2.0 * M_PI * hz / (fs_ > 0 ? fs_ : 48000.0);
        double tot = 0;
        for (int b = 0; b < kBands; b++) {
            if (!on_[b]) continue;
            const Co& c = co_[b];
            const double cr = std::cos(w), ci = -std::sin(w), c2r = std::cos(2 * w), c2i = -std::sin(2 * w);
            const double nr = c.b0 + c.b1 * cr + c.b2 * c2r, ni = c.b1 * ci + c.b2 * c2i;
            const double dr = 1 + c.a1 * cr + c.a2 * c2r, di = c.a1 * ci + c.a2 * c2i;
            tot += 10.0 * std::log10((nr * nr + ni * ni) / (dr * dr + di * di));
        }
        return tot;
    }
    /** Look-ahead latency in samples while active (0 when neutral). */
    int latency() const { return live_ ? look_ : 0; }

private:
    static float clampf(float x, float a, float b) { return x < a ? a : (x > b ? b : x); }
    struct Co { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
    struct Bq {
        double z1 = 0, z2 = 0;   // TDF-II
        inline double run(double x, const Co& c) {
            const double y = c.b0 * x + z1;
            z1 = c.b1 * x - c.a1 * y + z2;
            z2 = c.b2 * x - c.a2 * y;
            return y;
        }
    };

    void setupRate_() {
        look_ = std::min(kMaxLook - 1, std::max(1, (int)std::lround(kLookMs * 0.001f * fs_)));
        relCoef_ = std::exp(-1.0f / (kRelMs * 0.001f * fs_));
        atkStep_ = 1.0f / (float)look_;
        buildInteraction_();
        atkLight_ = std::exp(-1.0f / (15.0f * 0.001f * fs_));  relLight_ = std::exp(-1.0f / (300.0f * 0.001f * fs_));
        atkHeavy_ = std::exp(-1.0f / (6.0f * 0.001f * fs_));   relHeavy_ = std::exp(-1.0f / (180.0f * 0.001f * fs_));
    }
    void reset_() {
        for (auto& p : bq_) for (auto& q : p) q = Bq{};
        for (int b = 0; b < kBands; b++) { cur_[b] = 0.0f; on_[b] = false; co_[b] = Co{}; seen_[b] = 0.0f; eff_[b] = 0.0f; }
        preCurDb_ = 0.0f; preLin_ = 1.0f;
        compGrDb_ = 0.0f; makeCur_ = 0.0f;
        std::memset(dlyL_, 0, sizeof dlyL_); std::memset(dlyR_, 0, sizeof dlyR_);
        std::fill(pk_, pk_ + kMaxLook, 1.0f);   // ★ "no reduction wanted" — zeros here ducked every engage for ~120 ms
        pos_ = 0; limGr_ = 1.0f;
        mix_ = 0.0f; live_ = false;
        limDb_.store(0.0f, std::memory_order_relaxed); compDb_.store(0.0f, std::memory_order_relaxed);
        if (fs_ > 0) setupRate_();
    }
    /** First block after neutral: start the gains AT their targets (the crossfade does the softening). */
    void primeFilters_() {
        readSliders_();
        for (int b = 0; b < kBands; b++) { cur_[b] = eff_[b]; design_(b); }
        preCurDb_ = preWant_.load(std::memory_order_relaxed) + trimWant_.load(std::memory_order_relaxed);
        preLin_ = std::pow(10.0f, preCurDb_ / 20.0f);
        makeCur_ = makeupFor_(comp_.load(std::memory_order_relaxed));
    }
    /* ★★ THE INTERACTION SOLVE (the accurate cascade graphic EQ — Välimäki & Liski 2016): each filter's response in dB is close
     *    to linear in its gain, so the 15 × 15 INTERACTION MATRIX B (band b's response at centre k per dB of its gain, measured
     *    once per rate at kProtoDb) maps filter gains to the response at the centres. g = B⁻¹·s, then two refinements on the
     *    real filters' error (g += B⁻¹·(s − H(g))) — < 0.2 dB at every centre, even with neighbours pulling opposite ways.
     *    Only when a slider moved: three 15 × 15 evaluations and products, at block rate. */
    void solve_() {
        double g[kBands], e[kBands];
        for (int k = 0; k < kBands; k++) { double a = 0; for (int b = 0; b < kBands; b++) a += binv_[k][b] * seen_[b]; g[k] = a; }
        for (int it = 0; it < 2; it++) {
            Co c[kBands];
            for (int b = 0; b < kBands; b++) c[b] = designCo_(b, (float)g[b]);
            for (int k = 0; k < kBands; k++) { double h = 0; for (int b = 0; b < kBands; b++) if (std::fabs(g[b]) > 1e-4) h += magDb_(c[b], kHz[k]); e[k] = seen_[k] - h; }
            for (int k = 0; k < kBands; k++) { double a = 0; for (int b = 0; b < kBands; b++) a += binv_[k][b] * e[b]; g[k] += a; }
        }
        const bool flat = allFlat_();
        for (int b = 0; b < kBands; b++) eff_[b] = flat ? 0.0f : clampf((float)g[b], -kSolveMaxDb, kSolveMaxDb);
    }
    /** B and its inverse for this rate (setupRate_). Gauss-Jordan with partial pivoting; B is well conditioned at this Q. */
    void buildInteraction_() {
        double m[kBands][2 * kBands];
        for (int k = 0; k < kBands; k++) for (int b = 0; b < kBands; b++) {
            m[k][b] = magDb_(designCo_(b, kProtoDb), kHz[k]) / kProtoDb;
            m[k][kBands + b] = k == b ? 1.0 : 0.0;
        }
        for (int c = 0; c < kBands; c++) {
            int piv = c; for (int r = c + 1; r < kBands; r++) if (std::fabs(m[r][c]) > std::fabs(m[piv][c])) piv = r;
            if (piv != c) for (int j = 0; j < 2 * kBands; j++) std::swap(m[c][j], m[piv][j]);
            const double d = m[c][c];
            for (int j = 0; j < 2 * kBands; j++) m[c][j] /= d;
            for (int r = 0; r < kBands; r++) if (r != c) { const double f = m[r][c]; if (f != 0) for (int j = 0; j < 2 * kBands; j++) m[r][j] -= f * m[c][j]; }
        }
        for (int k = 0; k < kBands; k++) for (int b = 0; b < kBands; b++) binv_[k][b] = m[k][kBands + b];
    }
    bool allFlat_() const { for (int b = 0; b < kBands; b++) if (std::fabs(seen_[b]) > 0.001f) return false; return true; }
    double magDb_(const Co& c, double hz) const {
        const double w = 2.0 * M_PI * std::min(hz, 0.49 * fs_) / fs_;
        const double cr = std::cos(w), ci = -std::sin(w), c2r = std::cos(2 * w), c2i = -std::sin(2 * w);
        const double nr = c.b0 + c.b1 * cr + c.b2 * c2r, ni = c.b1 * ci + c.b2 * c2i;
        const double dr = 1 + c.a1 * cr + c.a2 * c2r, di = c.a1 * ci + c.a2 * c2i;
        return 10.0 * std::log10((nr * nr + ni * ni) / (dr * dr + di * di));
    }
    bool readSliders_() {
        bool ch = false;
        for (int b = 0; b < kBands; b++) { const float t = want_[b].load(std::memory_order_relaxed); if (t != seen_[b]) { seen_[b] = t; ch = true; } }
        if (ch) solve_();
        return ch;
    }
    void glide_() {
        readSliders_();
        for (int b = 0; b < kBands; b++) {
            const float t = eff_[b];
            if (t == cur_[b]) continue;
            const float d = t - cur_[b];
            cur_[b] = std::fabs(d) <= kGlideDbPerSub ? t : cur_[b] + (d > 0 ? kGlideDbPerSub : -kGlideDbPerSub);
            design_(b);
        }
        const float pt = preWant_.load(std::memory_order_relaxed) + trimWant_.load(std::memory_order_relaxed);
        if (pt != preCurDb_) {
            const float d = pt - preCurDb_;
            preCurDb_ = std::fabs(d) <= kGlideDbPerSub ? pt : preCurDb_ + (d > 0 ? kGlideDbPerSub : -kGlideDbPerSub);
            preLin_ = std::pow(10.0f, preCurDb_ / 20.0f);
        }
        const float mt = makeupFor_(comp_.load(std::memory_order_relaxed));
        if (mt != makeCur_) { const float d = mt - makeCur_; makeCur_ = std::fabs(d) <= kGlideDbPerSub * 0.25f ? mt : makeCur_ + (d > 0 ? 0.1f : -0.1f); }
    }
    void design_(int b) {
        const float g = cur_[b];
        const bool was = on_[b];
        on_[b] = std::fabs(g) > 0.001f;
        if (!on_[b]) { if (was) { bq_[b][0] = Bq{}; bq_[b][1] = Bq{}; } co_[b] = Co{}; return; }
        co_[b] = designCo_(b, g);
    }
    Co designCo_(int b, float g) const {
        const double A = std::pow(10.0, g / 40.0), w0 = 2.0 * M_PI * std::min((double)kHz[b], 0.45 * fs_) / fs_;
        const double cw = std::cos(w0), al = std::sin(w0) / (2.0 * kQ);
        const double a0 = 1.0 + al / A;
        Co c;
        c.b0 = (1.0 + al * A) / a0; c.b1 = (-2.0 * cw) / a0; c.b2 = (1.0 - al * A) / a0;
        c.a1 = (-2.0 * cw) / a0;    c.a2 = (1.0 - al / A) / a0;
        return c;
    }

    /* ★★ THE COMPRESSOR — feed-forward, the linked peak of the pair, soft knee, in dB. LIGHT evens QSB and a loud
     *    station after a quiet one without being heard working; HEAVY is for a noisy cab or speech in a fade. Its
     *    make-up is fixed (the limiter after it is the guard), so its loudness does not breathe with the programme. */
    void compress_(float& l, float& r) {
        const int mode = comp_.load(std::memory_order_relaxed);
        if (mode == CompOff && compGrDb_ == 0.0f && makeCur_ == 0.0f) return;
        const bool lightM = mode != CompHeavy;   // Off releases with Light's timing
        const float thr = lightM ? -20.0f : -30.0f, ratio = lightM ? 2.0f : 4.0f, knee = 6.0f;
        const float atk = lightM ? atkLight_ : atkHeavy_, rel = lightM ? relLight_ : relHeavy_;
        float grT = 0.0f;   // the static curve's gain reduction for this sample, dB (≤ 0)
        if (mode != CompOff) {
            const float a = std::max(std::fabs(l), std::fabs(r));
            const float over = 20.0f * std::log10(std::max(a, 1e-6f)) - thr;
            if (over >= knee / 2) grT = over * (1.0f / ratio - 1.0f);
            else if (over > -knee / 2) { const float t = over + knee / 2; grT = (1.0f / ratio - 1.0f) * t * t / (2.0f * knee); }
        }
        // the GAIN is smoothed (attack down, release up), so a waveform's own cycle never modulates it
        compGrDb_ = grT < compGrDb_ ? atk * compGrDb_ + (1.0f - atk) * grT : rel * compGrDb_ + (1.0f - rel) * grT;
        if (mode == CompOff && compGrDb_ > -0.005f && makeCur_ == 0.0f) compGrDb_ = 0.0f;
        const float g = std::pow(10.0f, (compGrDb_ + makeCur_) / 20.0f);
        l *= g; r *= g;
    }
    /** The compressor's make-up, glided with the other gains (never a step when its setting changes). */
    float makeupFor_(int mode) const { return mode == CompLight ? 3.0f : (mode == CompHeavy ? 9.0f : 0.0f); }

    /* ★★ THE LIMITER — look-ahead: the input is delayed look_ samples while its peak is seen arriving, so the gain is
     *    already down when the peak plays (no clipped edge). The gain wanted for each incoming sample is
     *    min(1, ceiling / peak); the running minimum over the window is approached linearly within the window (attack)
     *    and recovered exponentially (release). A final ceiling catches anything a fast release let through. The dry
     *    pair is delayed by the same amount so the neutral crossfade never combs. */
    void limit_(float& l, float& r) {
        const int L = look_;
        const float pk = std::max(std::fabs(l), std::fabs(r));
        const float g = pk > kCeiling ? kCeiling / pk : 1.0f;
        dlyL_[pos_] = l; dlyR_[pos_] = r; pk_[pos_] = g;
        // the minimum wanted gain over the window (L+1 values; L ≤ 72 at 48 kHz, cheap enough and branch-light)
        float gmin = 1.0f;
        for (int k = 0; k <= L; k++) { const float v = pk_[(pos_ - k + kMaxLook) % kMaxLook]; if (v < gmin) gmin = v; }
        if (gmin < limGr_) limGr_ = std::max(gmin, limGr_ - (1.0f - gmin) * atkStep_ - 1e-4f);
        else limGr_ = gmin + (limGr_ - gmin) * relCoef_;
        const int rd = (pos_ - L + kMaxLook) % kMaxLook;
        float ol = dlyL_[rd] * limGr_, orr = dlyR_[rd] * limGr_;
        ol = clampf(ol, -kCeiling, kCeiling); orr = clampf(orr, -kCeiling, kCeiling);
        l = ol; r = orr;
        pos_ = (pos_ + 1) % kMaxLook;
    }
    void flushDenormals_() {
        for (int b = 0; b < kBands; b++) for (auto& q : bq_[b]) {
            if (std::fabs(q.z1) < 1e-25) q.z1 = 0; if (std::fabs(q.z2) < 1e-25) q.z2 = 0;
        }
    }

    std::atomic<float> want_[kBands];
    std::atomic<float> preWant_{0.0f}, trimWant_{0.0f};
    std::atomic<int>   comp_{CompOff};
    std::atomic<float> limDb_{0.0f}, compDb_{0.0f};

    float fs_ = 48000.0f;
    bool live_ = false;
    float mix_ = 0.0f;
    float cur_[kBands] = {};
    float seen_[kBands] = {};   ///< the sliders as last read
    float eff_[kBands] = {};    ///< the filters' solved gains (solve_)
    double binv_[kBands][kBands] = {};   ///< the interaction matrix's inverse for this rate
    bool on_[kBands] = {};
    Co co_[kBands];
    Bq bq_[kBands][2];
    float preCurDb_ = 0.0f, preLin_ = 1.0f;
    float compGrDb_ = 0.0f, makeCur_ = 0.0f;
    float atkLight_ = 0.99f, relLight_ = 0.9999f, atkHeavy_ = 0.99f, relHeavy_ = 0.9999f;
    int look_ = 72, pos_ = 0;
    float relCoef_ = 0.9998f, atkStep_ = 1.0f / 72.0f;
    float limGr_ = 1.0f;
    float dlyL_[kMaxLook], dlyR_[kMaxLook], pk_[kMaxLook];
};

}  // namespace vibedsp
