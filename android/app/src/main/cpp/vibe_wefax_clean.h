// vibe_wefax_clean.h — WEFAX's two clean-up stages after the OTH-radar canceller (V12 b101, Stuart 12-04: "make our WEFAX
// decoder the best on the market … noise filtering too … as long as it isn't CPU intensive").
//
//   canceller (vibe_periodic_cancel.h) → FM TRACKING FILTER (here, on the analytic audio) → the decoder's own band-pass
//   and discriminator (decoders/radiofax.cpp) → BAD-LINE REPAIR (here, on the gallery's chart).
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
// ★★ CHART MODE = BAD-LINE REPAIR (repairBadLines, below; the gallery runs it on a WEFAX chart before it is finished). Stuart
//    12-04 rejected a first form that denoised every pixel ("all it seems to do is reduce the contrast"): GOOD LINES ARE NEVER
//    TOUCHED; only lines a burst or fade ruined are replaced, from the good lines either side.
// ★ COST: the tracker — test-wefax-clean / tools/radar-bench/radar_cpu; the repair ≈ 2 passes over a finished chart.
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
    /** ★★ b101 AUTO's window, per decoder: engage while onLo ≤ CNR < onHi, release above offHi or under offLo. WEFAX (the
     *  default): under 16, released over 19, no floor. SSTV (test-sstv-snr's tracker sweep): 12 … 30 on this
     *  estimate (which reads ~3.3 dB over the CNR in 3 kHz — its band is 1400 Hz — wanders ±1.5 dB, and tops out near 33
     *  on a clean signal: its mirror band hears the signal's own skirt), released over 32 or under 10 — a true CNR of about
     *  9 … 27 dB. A clean signal is never touched. Under it, the decoder's own weak-signal reading (its tone bank, below
     *  ~18 dB) already does the tracker's work: at 5 dB the two together were worse (Martin M1's error 13.7 → 16.3); from
     *  8 to 30 dB the tracker cuts the picture's error by up to 5× (Martin M1 at 25 dB: 3.9 → 0.7). */
    void setAutoWindow(double onLo, double onHi, double offLo, double offHi) { onLo_ = onLo; onHi_ = onHi; offLo_ = offLo; offHi_ = offHi; }
    static FmTracker forSstv() { FmTracker t; t.setTone(1750.0, 550.0); t.setAutoWindow(12.0, 30.0, 10.0, 32.0); return t; }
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
        else if (!engaged_ && cnrValid_ && cnrDb_ < onHi_ && cnrDb_ >= onLo_) engaged_ = true;
        else if (engaged_ && (cnrDb_ > offHi_ || cnrDb_ < offLo_)) engaged_ = false;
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
    double onLo_ = -1e9, onHi_ = kOnCnrDb, offLo_ = -1e9, offHi_ = kOffCnrDb;   // ★★ b101 AUTO's window (setAutoWindow)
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

/** ★★★ b101 BAD-LINE REPAIR — chart mode as Stuart asked for it (12-04: "all it seems to do is reduce the contrast … the
 *  original … the text looks easier to read"). The noise on a weak chart is LINE-SHAPED: a burst or a fade hits whole scan
 *  lines. So nothing is smoothed and nothing is thresholded: GOOD LINES ARE NOT TOUCHED (bit-identical); a line is BAD when
 *  its grain (crossings of the page's mid-grey along the line) is far above the page's typical line, and a run of
 *  at most kMaxRun such lines is REPLACED by interpolating, column by column, between the nearest good lines above and below
 *  — which are in register, so isobars and text strokes run straight through it.
 *  A longer run is left alone (a real change, or a fade too long to invent). Rows marked missing in `got` (nullptr = all
 *  present) are neither judged nor used. Grey 0 … 255, row-major w × h, in place. Returns the lines repaired. */
inline int repairBadLines(uint8_t* px, uint32_t w, uint32_t h, const uint8_t* got = nullptr, int kMaxRun = 8) {
    if (w < 16 || h < 5) return 0;
    auto row = [&](uint32_t y) { return px + (size_t)y * w; };
    auto have = [&](int y) { return y >= 0 && (uint32_t)y < h && (!got || got[y]); };
    // each line's GRAIN: how often it crosses the page's own mid-grey along the line (the 10th / 90th percentile's midpoint)
    // — a noise burst flips black / white hundreds of times a line; paper, strokes and text a few dozen (Bangkok HSW64's text
    // page, 12-03: noise bands 200–270, text lines 50–100, the page's median 72)
    std::vector<uint32_t> hist(256, 0); uint64_t tot = 0;
    for (uint32_t y = 0; y < h; ++y) if (have((int)y)) { const uint8_t* r = row(y); for (uint32_t x = 0; x < w; x += 4) { hist[r[x]]++; ++tot; } }
    if (!tot) return 0;
    auto pct = [&](double q) { uint64_t acc = 0; for (int v = 0; v < 256; ++v) { acc += hist[(size_t)v]; if ((double)acc >= q * (double)tot) return v; } return 255; };
    const int mid = (pct(0.10) + pct(0.90)) / 2;
    std::vector<float> fl(h, 0.0f);
    for (uint32_t y = 0; y < h; ++y) {
        if (!have((int)y)) continue;
        const uint8_t* r = row(y); int n = 0; bool d = r[0] < mid;
        for (uint32_t x = 1; x < w; ++x) { const bool e = r[x] < mid; n += e != d; d = e; }
        fl[y] = (float)n;
    }
    std::vector<float> srt; for (uint32_t y = 0; y < h; ++y) if (have((int)y)) srt.push_back(fl[y]);
    if (srt.size() < 5) return 0;
    std::nth_element(srt.begin(), srt.begin() + srt.size() / 2, srt.end());
    const float med = srt[srt.size() / 2];
    // a BAD line: grain well over the page's typical line (2.5× its median, and at least 120 crossings — 1809 px)
    const float thr = std::max(2.5f * med, 120.0f * (float)w / 1809.0f);
    std::vector<uint8_t> bad(h, 0);
    for (uint32_t y = 0; y < h; ++y) bad[y] = have((int)y) && fl[y] > thr;
    int fixed = 0;
    for (uint32_t y = 0; y < h; ) {
        if (!bad[y]) { ++y; continue; }
        uint32_t e = y; while (e < h && bad[e]) ++e;           // the run [y, e)
        const int a = (int)y - 1, b = (int)e;                   // the good lines either side
        if ((int)(e - y) <= kMaxRun && have(a) && have(b) && !bad[(size_t)a] && !bad[(size_t)b]) {
            const uint8_t* A = row((uint32_t)a); const uint8_t* B = row((uint32_t)b);
            for (uint32_t k = y; k < e; ++k) {
                const double t = (double)((int)k - a) / (double)(b - a);
                uint8_t* R = row(k);
                for (uint32_t x = 0; x < w; ++x) R[x] = (uint8_t)std::lround((1 - t) * A[x] + t * B[x]);
                ++fixed;
            }
        }
        y = e;
    }
    return fixed;
}

} // namespace vibe
