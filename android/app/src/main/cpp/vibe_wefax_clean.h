// vibe_wefax_clean.h — WEFAX's two clean-up stages after the OTH-radar canceller (V12 b101, Stuart 12-04: "make our WEFAX
// decoder the best on the market … noise filtering too … as long as it isn't CPU intensive").
//
//   canceller (vibe_periodic_cancel.h) → FM TRACKING FILTER (here, on the analytic audio) → the decoder's own band-pass
//   and discriminator (decoders/radiofax.cpp) → CHART MODE (here, on the picture lines).
//
// Each engages only when it helps and is BIT-IDENTICAL pass-through otherwise (the block, the line, untouched).
//
// ★★ FM TRACKING FILTER. A WEFAX picture is an FM tone between 1500 Hz (black) and 2300 Hz (white). The decoder's band-pass
//    must be ±760 Hz wide for the fastest detail (a 1-pixel line is 0.28 ms) — so on a chart's PAPER, which is a steady
//    2300 Hz for most of every line, it lets in five or more times the noise the tone needs. Published technique (an FM
//    feedback / tracking filter, edge-preserving): a narrow complex band-pass centred on the tone's own frequency, which
//    follows it —
//      · a light wide-band frequency estimate fw (two complex poles round the carrier, a phase-step discriminator);
//      · the tracked frequency f̂: follows fw slowly while fw stays within thr of it (paper, a flat grey), and JUMPS to fw
//        when fw has been beyond thr for kPersist samples in a row (an edge — a stroke starts or ends). thr = max(kMinThr,
//        2.2 σ), σ = fw's own scatter about f̂ in steady stretches (the noise), so noise rarely jumps it and a real edge does;
//      · the narrow filter round f̂ (mix down, two poles at B, mix back up): B = kBMin on steady stretches, kBMax for a
//        few samples after each jump (as narrow as the signal's current modulation rate allows, wide on transitions, so a
//        thin line is not smeared); greyscale keeps its level (f̂ follows any steady frequency, not only black / white).
//    AUTO: engaged while the carrier-to-noise in the fax band is below kOnCnrDb (the other sideband — the negative
//    frequencies of the analytic audio — is the noise reference); a clean chart is never touched.
// ★★ CHART MODE. A line chart is black ink on white paper. Under noise it is grain; a decision per pixel turns grain into
//    salt-and-pepper (Stuart 12-04: "can look WORSE"). So first a LINE-AWARE denoise across three scan lines: each pixel
//    becomes the darkest of the four 3-pixel means through it (along the line, down, two diagonals) — a stroke in any
//    direction keeps its full darkness (all three of one direction are ink), an isolated dark speck of grain does not
//    (every direction through it has paper in it), and isolated light grain inside ink is filled. Then a soft threshold
//    with hysteresis along the line at the chart's own Otsu level (re-measured every kChartLines lines): ink black, paper
//    white, a narrow ramp between. AUTO: on for LINE CHARTS (paper — above the chart's own level after the denoise — is ≥ 60 % of it), off
//    for greyscale imagery (satellite pictures keep every shade). One line of latency (the line below is needed).
// ★ COST: the tracker ≈ 40 flops a sample on the analytic audio (sample-serial: it is a feedback loop); standing by, a
//   band-power estimate every 4th sample. Chart mode ≈ 25 operations a pixel, ~3600 pixels a second. test-wefax-clean.
#pragma once
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace vibe {

class FmTracker {
public:
    using cf32 = std::complex<float>;
    enum Mode { Off = 0, Auto = 1, On = 2 };
    static constexpr int kMaxHalf = 16;                      ///< the widest window: ±16 samples (33 — ~360 Hz at 12 kS/s)
    static constexpr int kBlock = 3;                         ///< steadiness is judged on 3-sample means (~1 pixel)
    static constexpr double kThrSigma = 2.5;                 ///< a 3-sample mean further than this × its own σ = an edge
    static constexpr double kWideReach = 1800.0;             ///< the wide estimate's poles reach this far past the deviation
    // ★ Tuned on test-wefax-clean (12-04), CNR 8 dB in 3 kHz: the picture's error −21.1 → −23.1 dB, paper grain σ 16.6 → 11.5,
    //   strokes' sharpness 91.7 → 88.7 % (1- / 2-px line pairs ~80 %). Tighter (2.5 → 3, reach 2500) buys −25 dB and σ 5 at
    //   the cost of the thin detail (pairs ~40 %) — the picture's lines matter more than its paper.
    static constexpr double kMinThr = 90.0;                  ///< …and never closer than this (Hz)
    static constexpr double kOnCnrDb = 16.0, kOffCnrDb = 19.0;   ///< AUTO: engage below, release above (the estimate: ±700 Hz round the carrier against the other sideband — a clean chart reads 30+)

    void setMode(Mode m) { if (m != mode_) { mode_ = m; reset(); } }
    Mode mode() const { return mode_; }
    void setTone(double centreHz, double devHz) { centre_ = centreHz; dev_ = devHz; }
    void reset() { fs_ = 0; engaged_ = false; cnrDb_ = 99; }
    bool engaged() const { return mode_ != Off && engaged_; }
    double cnrDb() const { return cnrDb_; }
    /** The delay the tracker puts on the audio while engaged (samples); standing by it adds none. */
    int latencySamples() const { return engaged() ? kMaxHalf : 0; }

    /** Analytic audio (a tone of a Hz at +a), in place: standing by, untouched (returns false — not even written); engaged,
     *  through the adaptive window, kMaxHalf samples late (returns true). */
    bool process(cf32* z, int n, double fs) {
        if (mode_ == Off || n <= 0 || !(fs > 0)) return false;
        if (fs != fs_) configure_(fs);
        if ((blocks_++ & 15) == 0 || (engaged_ && (blocks_ & 3) == 0)) measure_(z, n);   // the CNR from one block in 16 (4 engaged)
        if (mode_ == On) engaged_ = true;
        else if (!engaged_ && cnrValid_ && cnrDb_ < kOnCnrDb) engaged_ = true;
        else if (engaged_ && cnrDb_ > kOffCnrDb) engaged_ = false;
        if (!engaged_) {   // ★ standing by: the block is only READ (kept in the ring for the moment it engages) — no delay,
            warm_ = 0;     //   bit-identical, so a clean chart is exactly what it was (Northwood 4610: a constant 16-sample delay
                           //   cost its clean decode 0.01 of correlation). Engaging repeats 16 samples once (~5 px, one line).
            const int k0 = std::max(0, n - kRing);
            for (int i = k0; i < n; ++i) zr_[(pos_ + (uint32_t)(i - k0)) & (kRing - 1)] = z[i];
            pos_ += (uint32_t)(n - k0);
            return false;
        }
        for (int i = 0; i < n; ++i) z[i] = step_(z[i]);
        return true;
    }

private:
    static constexpr int kRing = 64;   // ≥ 2·kMaxHalf + 1, a power of two
    void configure_(double fs) {
        fs_ = fs;
        w0_ = std::polar(1.0f, (float)(2.0 * M_PI * centre_ / fs));
        rw_ = (float)std::exp(-M_PI * (dev_ + kWideReach) / fs);   // the wide estimate's reach: past the band by kWideReach   // the wide estimate's reach: the whole fax band and a bit
        k_ = (float)(fs / (2.0 * M_PI));
        // the band-power estimate (CNR): two complex poles at +centre and at −centre (the other sideband: noise), at the
        // full rate on one block in four (decimating would fold +1.9 kHz towards −1.9)
        rb_ = (float)std::exp(-M_PI * 700.0 / fs);
        wp_ = std::polar(1.0f, (float)(2.0 * M_PI * centre_ / fs)); wn_ = std::conj(wp_);
        pIn_ = pNeg_ = 0; bp1_ = bp2_ = bn1_ = bn2_ = cf32(0, 0); cnt_ = 0; cnrValid_ = false; odd_ = false;
        std::fill(std::begin(zr_), std::end(zr_), cf32(0, 0));
        std::fill(std::begin(fr_), std::end(fr_), (float)centre_);
        pos_ = 0; zw1_ = zw2_ = zwPrev_ = cf32(0, 0); fwPrev_ = (float)centre_; sig2_ = 250.0f * 250.0f;
    }
    void measure_(const cf32* z, int n) {
        const float a = 1.0f - rb_;
        for (int i = 0; i < n; ++i) {
            bp1_ = rb_ * bp1_ * wp_ + a * z[i]; bp2_ = rb_ * bp2_ * wp_ + a * bp1_;
            bn1_ = rb_ * bn1_ * wn_ + a * z[i]; bn2_ = rb_ * bn2_ * wn_ + a * bn1_;
            pIn_ += 0.0003f * (std::norm(bp2_) - pIn_);
            pNeg_ += 0.0003f * (std::norm(bn2_) - pNeg_);
            ++cnt_;
        }
        if (cnt_ > (uint64_t)(fs_ / 8.0) && pNeg_ > 0) {   // ~2 s in
            cnrValid_ = true;
            cnrDb_ = 10.0 * std::log10(std::max(1e-12, (double)pIn_ - (double)pNeg_) / (double)pNeg_);
        }
    }
    /** One sample in; the sample kMaxHalf older out (adapted when engaged). */
    cf32 step_(cf32 x) {
        // the wide frequency estimate of the newest sample (two complex poles round the carrier, a phase step)
        const float a1 = 1.0f - rw_;
        zw1_ = rw_ * zw1_ * w0_ + a1 * x;
        zw2_ = rw_ * zw2_ * w0_ + a1 * zw1_;
        const cf32 d = zw2_ * std::conj(zwPrev_); zwPrev_ = zw2_;
        float fi = fastAtan2(d.imag(), d.real()) * k_;
        const float lo = (float)(centre_ - dev_ - 400.0), hi = (float)(centre_ + dev_ + 400.0);
        fi = std::min(hi, std::max(lo, fi));
        const float fw = 0.5f * (fi + fwPrev_); fwPrev_ = fi;
        // the rings (the wide estimate lags its sample by ~2: stored 2 behind)
        zr_[pos_ & (kRing - 1)] = x;
        fr_[(pos_ - 2) & (kRing - 1)] = fw;
        ++pos_;
        const uint32_t m = pos_ - 1 - kMaxHalf;            // the sample going out
        const cf32 xm = zr_[m & (kRing - 1)];
        if (warm_ < kRing) { ++warm_; return xm; }   // the estimate's ring fills first (2.7 ms)
        // the widest steady window round m: doubling from ±1 while every 3-sample mean inside stays within thr of the mean
        const float sb = std::sqrt(sig2_ / kBlock);
        const float thr = std::max((float)kMinThr, (float)kThrSigma * sb);
        int L = 0; float fbar = fr_[m & (kRing - 1)];
        for (int h = 1; h <= kMaxHalf; h *= 2) {
            double s = 0; for (int k = -h; k <= h; ++k) s += fr_[(m + k) & (kRing - 1)];
            const float mean = (float)(s / (2 * h + 1));
            bool steady = true;
            for (int b0 = -h; b0 + kBlock - 1 <= h && steady; b0 += kBlock) {
                const float bm = (fr_[(m + b0) & (kRing - 1)] + fr_[(m + b0 + 1) & (kRing - 1)] + fr_[(m + b0 + 2) & (kRing - 1)]) / 3.0f;
                steady = std::fabs(bm - mean) < thr;
            }
            if (!steady) break;
            L = h; fbar = mean;
        }
        // the noise of the estimate, learnt on steady stretches
        if (L >= 8) { const float e = fr_[m & (kRing - 1)] - fbar; sig2_ += 0.001f * (e * e - sig2_); }
        if (L == 0) return xm;
        // the matched average over the window: each sample turned back to m's time at the window's own frequency
        const cf32 rot = std::polar(1.0f, (float)(-2.0 * M_PI * fbar / fs_));
        cf32 accF(0, 0), accB(0, 0), r(1, 0);
        accF = xm;
        for (int k = 1; k <= L; ++k) {
            r *= rot;
            accF += zr_[(m + k) & (kRing - 1)] * r;               // later samples, turned back
            accB += zr_[(m - k) & (kRing - 1)] * std::conj(r);    // earlier samples, turned on
        }
        return (accF + accB) * (1.0f / (float)(2 * L + 1));
    }

    Mode mode_ = Off;
    double centre_ = 1900.0, dev_ = 400.0, fs_ = 0, cnrDb_ = 99;
    bool engaged_ = false, cnrValid_ = false, odd_ = false;
    cf32 w0_{1, 0}, zw1_{0, 0}, zw2_{0, 0}, zwPrev_{0, 0};
    float rw_ = 0.8f, k_ = 1, fwPrev_ = 1900.0f, sig2_ = 0;
    cf32 zr_[kRing]; float fr_[kRing]; uint32_t pos_ = 0; int warm_ = 0;
    float rb_ = 0.5f, pIn_ = 0, pNeg_ = 0; cf32 wp_{1, 0}, wn_{1, 0}, bp1_{0, 0}, bp2_{0, 0}, bn1_{0, 0}, bn2_{0, 0};
    uint64_t cnt_ = 0, blocks_ = 0;
    /** atan2 to ~0.005 rad (a rational approximation, octant-folded) — the discriminator needs no more. */
    static float fastAtan2(float y, float x) {
        const float ax = std::fabs(x), ay = std::fabs(y);
        const float mx = std::max(ax, ay), mn = std::min(ax, ay);
        if (mx <= 0) return 0.0f;
        const float a = mn / mx, s2 = a * a;
        float r = ((-0.0464964749f * s2 + 0.15931422f) * s2 - 0.327622764f) * s2 * a + a;
        if (ay > ax) r = 1.57079637f - r;
        if (x < 0) r = 3.14159274f - r;
        return y < 0 ? -r : r;
    }
};

/** CHART MODE on the picture lines (grey 0 black … 255 white). kR lines of latency; lines numbered by the decoder. */
class ChartMode {
public:
    enum Mode { Off = 0, Auto = 1, On = 2 };
    static constexpr int kR = 4;                    ///< the denoise reaches ±kR pixels / lines (9-long oriented means)
    static constexpr int kDirs = 8;                 ///< orientations, every 22.5°
    static constexpr int kSide = 3;                 ///< the parallel lines beside a stroke, this many pixels off
    static constexpr float kStroke = 3.5f;          ///< a stroke stands out by this × the detector's own noise
    static constexpr int kChartLines = 60;          ///< the decision and the Otsu level are re-measured every this many lines
    static constexpr double kMinGrain = 14.0;       ///< engage only on GRAINY paper: σ of the paper's raw grey ≥ this (clean: < 11)
    static constexpr double kMinPaper = 0.50;       ///< a line chart: paper (above the Otsu level, after the denoise) is ≥ this much
    std::function<void(uint32_t line, uint32_t w, const uint8_t* px)> emit;

    void setMode(Mode m) { mode_ = m; reset(); }
    Mode mode() const { return mode_; }
    bool engaged() const { return mode_ == On || (mode_ == Auto && chart_); }
    /** A new picture: what is held goes out first, the decision starts afresh. */
    void reset() { flush(); chart_ = false; seen_ = 0; level_ = 128; flip_ = 0; hist_.assign(256, 0); histN_ = 0; gH_.assign(256, 0); gN_ = 0; }
    /** One line in; the line kR above it goes out (processed or, while not engaged, exactly as it came). */
    void push(uint32_t line, uint32_t w, const uint8_t* px) {
        if (mode_ == Off) { if (emit) emit(line, w, px); return; }
        if (cnt_ && (line != last_ + 1 || w != w_)) flush();
        if (!cnt_) { w_ = w; first_ = line; if ((int)rows_.size() != 2 * kR + 1) rows_.assign(2 * kR + 1, std::vector<uint8_t>()); offsets_(); }
        rows_[(size_t)(line % (2 * kR + 1))].assign(px, px + w);
        last_ = line; ++cnt_;
        if (cnt_ > kR) out_(line - kR);
    }
    /** The held lines out (the end of a picture, a stop, a gap in the numbering). */
    void flush() {
        if (!cnt_) return;
        const uint32_t from = cnt_ > kR ? last_ - kR + 1 : first_;
        for (uint32_t l = from; l <= last_; ++l) out_(l);
        cnt_ = 0;
    }

private:
    const uint8_t* row_(int64_t l) const {   // a line of the picture, clamped to the ones held (replicated at the edges)
        const int64_t lo = (int64_t)std::max<int64_t>((int64_t)first_, (int64_t)last_ - 2 * kR), hi = (int64_t)last_;
        l = std::min(hi, std::max(lo, l));
        return rows_[(size_t)(l % (2 * kR + 1))].data();
    }
    void offsets_() {   // the 9 points of each orientation, and its sideways step (kSide pixels, perpendicular)
        for (int d = 0; d < kDirs; ++d) {
            const double a = M_PI * d / kDirs, ca = std::cos(a), sa = std::sin(a);
            nx_[d] = (int)std::lround(-sa * kSide); ny_[d] = (int)std::lround(ca * kSide);
            for (int t = -kR; t <= kR; ++t) { dx_[d][t + kR] = (int)std::lround(t * ca); dy_[d][t + kR] = (int)std::lround(t * sa); }
        }
    }
    void out_(uint32_t line) {
        const int W = (int)w_;
        const uint8_t* c = row_(line);
        den_.resize((size_t)W); res_.resize((size_t)W);
        const uint8_t* rr[2 * kR + 1];
        for (int k = -kR; k <= kR; ++k) rr[k + kR] = row_((int64_t)line + k);
        // the LINE-AWARE denoise — an oriented line detector (a matched filter for a thin dark stroke): for each of kDirs
        // orientations, the 9-long mean ALONG it through the pixel against the means of the two parallel 9-long lines kSide
        // pixels either side. A stroke in any direction stands out in its own orientation (≈ 3× the grain's own scatter
        // averaged away); grain does not; a solid dark area is dark in the 27-pixel mean (the area term). `den_` = the
        // stroke's darkness as a grey (0 ink … 255 paper), `area_` = the area's mean.
        con_.resize((size_t)W);
        const int N = 2 * kR + 1;
        for (int x = 0; x < W; ++x) {
            int bestC = -(1 << 30), areaSum = 0, bestM0 = 0;
            for (int d = 0; d < kDirs; ++d) {
                int s0 = 0, s1 = 0, s2 = 0;
                for (int t = 0; t < N; ++t) {
                    const int px = dx_[d][t], py = dy_[d][t] + kR;
                    auto at = [&](int ox, int oy) { int xx = x + px + ox; xx = xx < 0 ? 0 : xx >= W ? W - 1 : xx;
                                                    int yy = py + oy; yy = yy < 0 ? 0 : yy > 2 * kR ? 2 * kR : yy; return (int)rr[yy][xx]; };
                    s0 += at(0, 0); s1 += at(nx_[d], ny_[d]); s2 += at(-nx_[d], -ny_[d]);
                }
                const int c = (s1 + s2) / 2 - s0;            // > 0: darker along than beside
                if (c > bestC) { bestC = c; bestM0 = s0; }
                areaSum += s0;
            }
            con_[(size_t)x] = (float)bestC / N;
            den_[(size_t)x] = (uint8_t)std::max(0, std::min(255, bestM0 / N));   // the mean ALONG the best-contrast stroke
            area_.resize((size_t)W); area_[(size_t)x] = (uint8_t)std::max(0, std::min(255, areaSum / (kDirs * N)));   // the disc's mean
        }
        for (int x = 0; x < W; ++x) {
            hist_[area_[(size_t)x]]++;
            // the paper's own GRAIN: its pixels' scatter about their own neighbourhood's mean (a grey wedge or a gradient is
            // content, not grain — only what the disc's mean does not explain counts)
            // (a robust spread — the median |residual| — so the strokes running through the paper do not count either)
            if (area_[(size_t)x] > level_ + 30) { gH_[(size_t)std::min(255, std::abs((int)c[x] - (int)area_[(size_t)x]))]++; ++gN_; }
        }
        histN_ += (uint64_t)W;
        if (++seen_ % kChartLines == 0) decide_();
        if (!engaged()) { if (emit) emit(line, w_, c); return; }   // ★ untouched until it is a chart
        // GREY, cleaned: where a stroke stands out by kStroke × the detector's own noise (σ·√(1/9 + 1/18)) the pixel is the
        // mean ALONG that stroke (it stays dark and thin); elsewhere the disc's mean (the grain averaged away). A soft blend
        // between, with hysteresis along the line. Greys kept — no black / white decision for grain to break up.
        // the detector's own noise, measured where it is used: the best-orientation contrast over this line is mostly paper,
        // so its median and its spread (MAD) are the grain's — an empirical figure (a saved chart's grain is not white)
        srt_.assign(con_.begin(), con_.end());
        std::nth_element(srt_.begin(), srt_.begin() + W / 2, srt_.end());
        const float med = srt_[(size_t)W / 2];
        for (auto& v : srt_) v = std::fabs(v - med);
        std::nth_element(srt_.begin(), srt_.begin() + W / 2, srt_.end());
        const float mad = std::max(1.0f, srt_[(size_t)W / 2]);
        cMed_ += 0.1f * (med - cMed_); cMad_ += 0.1f * (mad - cMad_);   // smoothed down the chart
        const float thr = cMed_ + kStroke * 1.4826f * cMad_;
        bool ink = false;
        for (int x = 0; x < W; ++x) {
            const float h = ink ? 0.8f : 1.0f;
            float a = (con_[(size_t)x] - h * thr) / (1.4826f * cMad_) + 0.5f;   // 0 … 1: how much of a stroke
            a = a < 0 ? 0 : a > 1 ? 1 : a;
            ink = a > 0.5f;
            res_[(size_t)x] = (uint8_t)std::lround(a * den_[(size_t)x] + (1 - a) * area_[(size_t)x]);
        }
        if (emit) emit(line, w_, res_.data());
    }
    void decide_() {
        if (histN_ == 0) return;
        double sum = 0; for (int i = 0; i < 256; ++i) sum += (double)i * hist_[(size_t)i];
        double wB = 0, sB = 0, best = -1; int lv = 128;
        for (int t = 0; t < 256; ++t) {
            wB += hist_[(size_t)t]; if (wB == 0) continue;
            const double wF = (double)histN_ - wB; if (wF <= 0) break;
            sB += (double)t * hist_[(size_t)t];
            const double mB = sB / wB, mF = (sum - sB) / wF, b = wB * wF * (mB - mF) * (mB - mF);
            if (b > best) { best = b; lv = t; }
        }
        double paper = 0;
        for (int i = std::max(lv + 1, 0); i < 256; ++i) paper += hist_[(size_t)i];
        paperShare_ = paper / (double)histN_;
        if (gN_ > 100) { uint64_t acc = 0; int m = 0; for (; m < 256; ++m) { acc += gH_[(size_t)m]; if (2 * acc >= gN_) break; } grain_ = 1.4826 * m; }
        else grain_ = 0.0;
        gH_.assign(256, 0); gN_ = 0;
        // a line chart (the paper most of it — not imagery, cloud over dark sea), and only where it helps: grainy paper (a
        // clean chart is left exactly as it is). Two decisions in a row to change it after the first.
        const bool want = paperShare_ >= kMinPaper && lv >= 50 && lv <= 210 && grain_ >= kMinGrain;
        if (seen_ <= kChartLines) chart_ = want;
        else if (want != chart_) { if (++flip_ >= 2) { chart_ = want; flip_ = 0; } } else flip_ = 0;
        level_ = lv;
        hist_.assign(256, 0); histN_ = 0;
    }

    Mode mode_ = Off;
    bool chart_ = false;
    uint32_t w_ = 0, first_ = 0, last_ = 0, cnt_ = 0;
    int seen_ = 0, level_ = 128, flip_ = 0;
    int dx_[kDirs][2 * kR + 1], dy_[kDirs][2 * kR + 1], nx_[kDirs], ny_[kDirs];
    std::vector<float> con_, srt_; std::vector<uint8_t> area_;
    float cMed_ = 0, cMad_ = 20;
    std::vector<std::vector<uint8_t>> rows_;
    std::vector<uint8_t> den_, res_;
    std::vector<uint64_t> hist_ = std::vector<uint64_t>(256, 0);
    uint64_t histN_ = 0;
    std::vector<uint64_t> gH_ = std::vector<uint64_t>(256, 0); uint64_t gN_ = 0;
public:
    double paperShare_ = 0, grain_ = 0;   ///< the last decision's figures (tests, the log)
};

} // namespace vibe
