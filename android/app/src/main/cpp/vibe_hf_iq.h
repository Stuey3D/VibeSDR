// vibe_hf_iq.h — THE HF DATA DECODERS' IQ FRONT (V12 b101, Stuart 12-01: "any decoder like hfdl/dsc should be fed iq").
//
// ★★★ WHY. HFDL, DSC and SITOR-A were fed the listener's (or a background VFO's) demodulated USB AUDIO: real, 48 kS/s,
//     after the listener's channel filter, AGC, noise reduction, notch and squelch — whatever the listener had on. A
//     modem wants the complex baseband. Real audio carries the lower sideband folded onto the upper one unless the SSB
//     filter was perfect (the 12-01 harness: without it half the HFDL frames were lost), a narrow filter or an auto-notch
//     takes a tone away, and a fast AGC pumps on every burst. None of that belongs in front of a demodulator.
//
// ★★ WHAT. The pipeline's DECODER TAP (RxPipeline::setDecoderTap(kTapHalfHz, flat)) — the dial at DC, cut from the
//    cascade BEFORE the listener's channel filter, flat to ±kTapHalfHz — is turned here into "ANALYTIC AUDIO": a complex
//    stream at exactly kRate (12 kS/s) in which a tone the decoder would have heard at audio frequency a sits at +a Hz.
//    So each decoder keeps its own notion of "the tones around 1700 Hz" (DSC, SITOR) or "the carrier at 1440 Hz" (HFDL),
//    and only its first mix changes: complex × complex instead of real × complex — no image, nothing folded.
//    • USB: audio a is RF dial + a → +a in the tap: nothing to do.
//    • LSB: audio a is RF dial − a → −a in the tap: conjugated (the decoders see the same sense they heard as audio —
//      their polarity searches are unchanged).
//    • CW (this server's BFO: audio a is RF dial + a − 600): shifted by +600 Hz first.
//    In general a = s·(f − b) where f = rfOfAudio(a) − dial is linear: s = the sideband's sign, b = the BFO offset.
//    The tap's own rate (the listener's channel rate, sampleRate / chDecim — anything from ~10 to ~20 kHz) is resampled to
//    exactly 12 kS/s (RationalResampler::ExactRate on I and Q — NEON / SSE dot products, scalar elsewhere), so every
//    decoder runs at one fixed rate whatever the radio.
// ★ LEVEL. No AGC here: HFDL, DSC and SITOR-A normalise to their own noise (DSC's soft bits, SITOR's ATC, HFDL's
//   correlator). Their thresholds are relative, so the IQ's absolute level does not matter (the harness checks it at
//   ±30 dB).
// ★ COST (x86, test-iq-decoders): the conjugate / shift and the resampler — a few hundred thousand real MACs a second.
#pragma once
#include "vibedsp/vibedsp.h"

#include <cmath>
#include <complex>
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace vibe {

class HfIqFront {
public:
    using cf32 = vibedsp::cf32;
    static constexpr int kRate = 12000;            ///< the analytic audio's rate, every decoder's input
    static constexpr double kTapHalfHz = 3200.0;   ///< the decoder tap: flat to ±3.2 kHz (HFDL's top is 2640 Hz)

    /** `sign`: +1 (USB-like: audio a at +a in the tap) or −1 (LSB: at −a). `bfoHz`: b in f = sign·a + b (CW: −600). */
    void setMapping(int sign, double bfoHz) {
        sign = sign < 0 ? -1 : 1;
        if (sign == sign_ && bfoHz == bfo_) return;
        sign_ = sign; bfo_ = bfoHz;
        nco_.setFreq(0.0); nco_.reset(); ncoRate_ = 0;   // rebuilt for the rate at the next block
    }
    /** ★★★ One tap block → analytic audio at the TAP'S OWN RATE (the sideband and BFO applied, nothing resampled) — for a
     *  decoder that resamples itself (HFDL's Demod: one interpolation, not two — measured 12-01, test-iq-decoders on
     *  6535 kHz with the dial nudged ±5 Hz: own rate 19–20 messages every time, via 12 kS/s 15–18, the audio 14–19). */
    void processNative(const cf32* x, int n, double rate, std::vector<cf32>& out) {
        out.clear();
        if (n <= 0 || !(rate > 0)) return;
        if (bfo_ != 0.0) {
            if (ncoRate_ != rate) { nco_.setFreq(bfo_ / rate); nco_.reset(); ncoRate_ = rate; }
            out.resize((size_t)n);
            nco_.mix(x, out.data(), n);
        } else out.assign(x, x + n);
        if (sign_ < 0) for (auto& v : out) v = std::conj(v);
    }
    /** One tap block (`rate` Hz) → `out` (cleared, then filled): analytic audio at kRate — for the decoders built for
     *  fixed rates (DSC's 100 Bd correlator wants 12 samples a bit at 1200 S/s). Rate changes rebuild. */
    void process(const cf32* x, int n, double rate, std::vector<cf32>& out) {
        out.clear();
        if (n <= 0 || !(rate > 0)) return;
        if (rate != inRate_) {
            inRate_ = rate;
            same_ = std::fabs(rate - kRate) < 1e-6 * kRate;
            ri_.reset(); rq_.reset();
            if (!same_) {
                // flat to ±3.4 kHz; what lies beyond 8.6 kHz folds to beyond ∓3.4 kHz at 12 kS/s (outside every decoder)
                ri_.reset(new vibedsp::RationalResampler(rate, kRate, vibedsp::RationalResampler::ExactRate{}, 3400.0, (double)kRate - 3400.0));
                rq_.reset(new vibedsp::RationalResampler(rate, kRate, vibedsp::RationalResampler::ExactRate{}, 3400.0, (double)kRate - 3400.0));
            }
            ncoRate_ = 0;
        }
        const cf32* src = x;
        if (bfo_ != 0.0) {   // ★ CW's BFO: f − b, so audio a sits at sign·a
            if (ncoRate_ != rate) { nco_.setFreq(bfo_ / rate); nco_.reset(); ncoRate_ = rate; }
            mix_.resize((size_t)n);
            nco_.mix(x, mix_.data(), n);
            src = mix_.data();
        }
        if (same_) {
            out.assign(src, src + n);
        } else {
            fi_.resize((size_t)n); fq_.resize((size_t)n);
            const float* f = reinterpret_cast<const float*>(src);
            for (int i = 0; i < n; ++i) { fi_[(size_t)i] = f[2 * i]; fq_[(size_t)i] = f[2 * i + 1]; }
            const int cap = ri_->maxOut(n);
            oi_.resize((size_t)cap); oq_.resize((size_t)cap);
            const int a = ri_->process(fi_.data(), n, oi_.data());
            const int b = rq_->process(fq_.data(), n, oq_.data());
            const int m = std::min(a, b);   // ★ the two rails are the same filter on the same count: always equal
            out.resize((size_t)m);
            for (int i = 0; i < m; ++i) out[(size_t)i] = cf32(oi_[(size_t)i], oq_[(size_t)i]);
        }
        if (sign_ < 0) for (auto& v : out) v = std::conj(v);   // ★ LSB: −a → +a
    }
    int sign() const { return sign_; }
    double bfoHz() const { return bfo_; }

private:
    int sign_ = 1;
    double bfo_ = 0.0, inRate_ = 0.0, ncoRate_ = 0.0;
    bool same_ = false;
    std::unique_ptr<vibedsp::RationalResampler> ri_, rq_;
    vibedsp::NCO nco_;
    std::vector<cf32> mix_;
    std::vector<float> fi_, fq_, oi_, oq_;
};

/** ★★★ b101 NAVTEX's LEVEL on the tap. NavtexRx (decoders/navtex_rx.h) was tuned on AGC'd audio: its quiet gate is an
 *  absolute level and its SNR readout is in dBFS of the audio it would have had — so, unlike HFDL / DSC / SITOR-A, its
 *  input level matters (its soft decisions themselves are normalised to the noise it measures). This is the audio AGC's own law
 *  (vibedsp::Agc: ~2 ms attack, ~400 ms release, setpoint 0.25, at most ×256) on the analytic signal's magnitude — a real
 *  tone of peak A and an analytic one of magnitude A meet the same setpoint — so the decoder sees the levels it was tuned
 *  on, while the listener's filter, noise reduction, notch and squelch are still not in front of it. In place. */
class HfIqLevel {
public:
    /** `centreHz` > 0: the level is measured on the decoder's own band only — the signal mixed down from centreHz and
     *  through a one-pole low-pass `halfBwHz` wide — so a strong neighbour elsewhere in the ±3.2 kHz tap (the other side
     *  of the dial included, which a USB listener's filter would have cut) does not set the gain. 0: the whole tap. */
    void configure(double rate, double centreHz = 0, double halfBwHz = 300) {
        atk_ = (float)(1.0 - std::exp(-1.0 / (rate * 0.002)));
        rel_ = (float)(1.0 - std::exp(-1.0 / (rate * 0.400)));
        band_ = centreHz > 0;
        if (band_) {
            rot_ = std::polar(1.0f, (float)(-2.0 * M_PI * centreHz / rate));
            lpA_ = (float)(1.0 - std::exp(-2.0 * M_PI * halfBwHz / rate));
        }
    }
    void process(vibedsp::cf32* z, int n) {
        for (int i = 0; i < n; ++i) {
            float a;
            if (band_) {
                lp_ += lpA_ * (z[i] * ph_ - lp_);
                ph_ *= rot_;
                if ((++nrm_ & 1023) == 0) ph_ /= std::abs(ph_);
                a = std::abs(lp_);
            } else a = std::abs(z[i]);
            env_ += (a > env_ ? atk_ : rel_) * (a - env_);
            if (!std::isfinite(env_)) env_ = kTarget;
            float g = kTarget / (env_ + 1e-6f);
            if (g > kMaxGain) g = kMaxGain;
            z[i] *= g;
        }
    }
private:
    static constexpr float kTarget = 0.25f, kMaxGain = 256.0f;
    float env_ = kTarget, atk_ = 0.05f, rel_ = 1e-4f;
    bool band_ = false;
    vibedsp::cf32 rot_{1.0f, 0.0f}, ph_{1.0f, 0.0f}, lp_{0.0f, 0.0f};
    float lpA_ = 0.1f;
    unsigned nrm_ = 0;
};

/** ★★★ b101-iq-decoders2 THE AUDIO DECODERS' OWN RECEIVER ON THE TAP (Stuart 12-02: "get the wefax/rtty/selcal etc onto
 *  IQ path … the auto BW / Adaptive NR can be for listener audio only — it's also protected from squelch and any user
 *  settings that may break the audio"). WEFAX, SSTV, RTTY, CW, PSK, the keyboard modes, FT8 / JS8 / WSPR spots … are
 *  built for 48 kS/s AUDIO and stay so (their tuning, levels and tests unchanged). Until b101 that audio was the
 *  listener's: after their channel filter and AUTO bandwidth (~/Desktop/WEFAX-compare/nr: AUTO cut the chart's title).
 *  This is a second, fixed SSB receiver for them, built on the same decoder tap as HFDL / DSC (HfIqFront's analytic
 *  audio, 12 kS/s, the dial's sideband and BFO already applied), so nothing the listener sets reaches it:
 *    analytic audio → shift the band's centre to DC → real-tap low-pass (the band's half width; NEON / SSE FIR) →
 *    LEVEL (HfIqLevel: the audio AGC's own law, the setpoint every decoder was tuned on) → back up → real part →
 *    ×4 to 48 kS/s (RationalResampler, NEON / SSE).
 *  The real part of an analytic tone of magnitude A is a tone of peak A: the level the listener's AGC would have given.
 *  ★ THE BAND, by the dial's mode: USB / LSB 250–3000 Hz (every SSB data mode lives inside it: WEFAX 1500–2300, SSTV
 *    1100–2300, RTTY / PSK / FT8 / JS8 / WSPR / Olivia / Hell / ALE …); CW ±450 Hz round the pitch (this server's CW: a
 *    carrier on the dial is a −bfo Hz tone). Edges 250 Hz wide (Hamming, ≥ 53 dB): the other sideband — the negative
 *    frequencies of the tap — is stopped from 0 Hz.
 *  ★ COST: ~160 complex×real taps at 12 kS/s (≈ 3.8 M MAC/s) + the ×4 interpolator — about what one listener's SSB
 *    channel filter costs, on the DECODE thread (never the listener's DSP thread). */
class TapAudio {
public:
    using cf32 = vibedsp::cf32;
    static constexpr int kOutRate = 48000;
    static constexpr double kSsbLo = 250.0, kSsbHi = 3000.0, kCwHalf = 450.0, kEdge = 250.0;
    /** ★★★ CW's narrowest window (Stuart 12-02, Option A: the window follows the listener's CW filter): ±50 Hz. The CW engine
     *  (decoders/cw_skimmer.h) reads ≈ 47 Hz FFT bins, so ±50 Hz is its tone's own bin and one either side — enough for a
     *  carrier mistuned by half a bin and for keying sidebands up to ~40 WPM (a dit rate of ~33 Hz), and no narrower than
     *  the engine can resolve anyway. A tighter filter than that would only ring the keying, not separate anything. */
    static constexpr double kCwMinHalf = 50.0;
    /** The band in audio Hz (lo < hi), its edges `edgeHz` wide (flat inside lo..hi, stopped from edgeHz beyond). A change
     *  rebuilds the filter (and its history) — a mode or CW filter change at most. */
    void setBand(double lo, double hi, double edgeHz = kEdge) {
        lo = std::max(50.0, lo); hi = std::min(3150.0, std::max(lo + 50.0, hi));
        edgeHz = std::max(50.0, std::min(kEdge, edgeHz));
        if (lp_ && lo == lo_ && hi == hi_ && edgeHz == edge_) return;
        lo_ = lo; hi_ = hi; edge_ = edgeHz;
        const double r = HfIqFront::kRate, c = 0.5 * (lo + hi), half = 0.5 * (hi - lo);
        lp_.reset(new vibedsp::FirDecimator(vibedsp::designLowpass((half + 0.5 * edgeHz) / r, edgeHz / r), 1));
        down_.setFreq(c / r); down_.reset();
        up_.setFreq(-c / r);  up_.reset();
        level_ = HfIqLevel(); level_.configure(r);
        if (!up4_) up4_.reset(new vibedsp::RationalResampler((double)HfIqFront::kRate, kOutRate, vibedsp::RationalResampler::ExactRate{},
                                                             3200.0, (double)HfIqFront::kRate - 3200.0));
    }
    /** For the dial's mode: "usb" / "lsb" → the SSB band; "cw*" → the CW band round `cwPitchHz`, ±`cwHalfHz` — the listener's
     *  CW filter (Option A), clamped to [kCwMinHalf, kCwHalf]; 0 / unknown = ±kCwHalf. A narrow window gets edges as narrow
     *  as itself (≥ 100 Hz) so a neighbour just outside it is really stopped: ±100 Hz stops from ±200 Hz. */
    void setForMode(bool cw, double cwPitchHz, double cwHalfHz = 0) {
        if (cw) {
            const double p = cwPitchHz > 50 && cwPitchHz < 2500 ? cwPitchHz : 600.0;
            const double h = cwHalfHz > 0 ? std::max(kCwMinHalf, std::min(kCwHalf, cwHalfHz)) : kCwHalf;
            setBand(p - h, p + h, std::max(100.0, std::min(kEdge, h)));
        } else setBand(kSsbLo, kSsbHi);
    }
    double lo() const { return lo_; }
    double hi() const { return hi_; }
    /** Analytic audio at HfIqFront::kRate → `out` (cleared, then filled) real audio at 48 kS/s. */
    void process(const cf32* z, int n, std::vector<float>& out) {
        out.clear();
        if (n <= 0) return;
        if (!lp_) setBand(kSsbLo, kSsbHi);
        a_.resize((size_t)n); b_.resize((size_t)lp_->maxOut(n));
        down_.mix(z, a_.data(), n);
        const int m = lp_->process(a_.data(), n, b_.data());
        if (m <= 0) return;
        level_.process(b_.data(), m);
        a_.resize((size_t)m);
        up_.mix(b_.data(), a_.data(), m);
        re_.resize((size_t)m);
        for (int i = 0; i < m; ++i) re_[(size_t)i] = a_[(size_t)i].real();
        out.resize((size_t)up4_->maxOut(m));
        const int k = up4_->process(re_.data(), m, out.data());
        out.resize((size_t)std::max(0, k));
    }
private:
    double lo_ = 0, hi_ = 0, edge_ = 0;
    std::unique_ptr<vibedsp::FirDecimator> lp_;
    std::unique_ptr<vibedsp::RationalResampler> up4_;
    vibedsp::NCO down_, up_;
    HfIqLevel level_;
    std::vector<cf32> a_, b_;
    std::vector<float> re_;
};

/** ★★★ b101-iq-decoders2 Does the dial's mode let the audio decoders read the tap (TapAudio)? The SSB family and CW — the
 *  modes whose audio IS the tap's sideband shifted. AM / SAM / FM / DSB / DRM keep the listener's audio: their audio is a
 *  different demodulator's (an AM envelope, an FM discriminator), and AUTO bandwidth's 300–2700 Hz keep only acts on SSB. */
inline bool tapAudioMode(const std::string& md) {
    return md == "usb" || md == "lsb" || md == "cw" || md == "cwu" || md == "cwl" || md == "cwr";
}
inline bool tapAudioCw(const std::string& md) { return md == "cw" || md == "cwu" || md == "cwl" || md == "cwr"; }

} // namespace vibe
