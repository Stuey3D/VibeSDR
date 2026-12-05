// loudness_leveller.h — ★★ b102 PROGRAMME LOUDNESS LEVELLER: one slow, gentle volume number per station, so the listener
// does not reach for the volume control between stations and modes (Stuart 12-05, Radio Caroline 648 → BBC Radio 5 Live
// 693: "caroline is needing to be turned up louder in the headphones and then 5 live is too loud"; "take the audio output
// caroline gives us now and turn the volume up, and take the audio output from radio 5 and turn it down a touch"; "same
// with ssb etc"; "genuinely barely there doesnt need to be boosted … an average for all stations and signals so some are
// quieter and some can be louder").
//
// ★★★ WHAT. Today's finished audio × ONE slowly-moving number. No compression, no EQ, nothing that changes the sound.
//     The number nudges each station PART of the way (kFraction) toward one TARGET loudness, within ±kBoundDb, so the
//     natural loud/quiet differences between stations remain — only narrower. The level is measured the way broadcasters
//     measure it (ITU-R BS.1770: the K-weighting pre-filter, 400 ms blocks every 100 ms, an absolute gate and a relative
//     gate 10 LU under the running level, so pauses and silence never pull it), averaged over SECONDS.
// ★★★ WHY THE AGC DOES NOT DO THIS. The AGC holds the audio's PEAK envelope at one level. Two stations with the same peaks
//     can differ by several dB in how loud they SOUND: 5 Live is dense processed speech with its energy in 1–4.5 kHz,
//     where the ear is most sensitive; Caroline's power is in the bass, which the ear hears as far less loud.
// ★★ WHY K + 150 Hz. K-weighting's only bass cut is at 38 Hz: it counts a bass-heavy station's 50–150 Hz nearly in full,
//    and on AM through headphones at listening level the ear hears little of it. On Stuart's 18:27 page recording the
//    broadband RMS is 2.1 dB apart, K 3.5 LU, K + 150 Hz 4.9 LU — what he hears. So a 2nd-order high-pass at 150 Hz is
//    added to the MEASUREMENT only (the audio is untouched). Speech-led stations read the same either way.
// ★★★ NEVER PUMPS (Stuart's standing rule, NR STABLE > DEEP):
//       • the level is a power average of GATED 400 ms blocks over kTauS (8 s) — a word, a drum, a pause cannot move it;
//       • the gain follows it at ≤ kSlewDbS (0.5 dB/s), and only when its target has moved more than kDeadbandDb;
//       • HELD in a FADE (the AM family): the carrier's envelope (SyncAm::carrierEnvelope — the coherence filter's fade
//         guard's reading) 3 dB under its own recent level → nothing learned, the gain frozen, until kFadeHoldS after;
//       • HELD between overs / on an empty channel (SSB, CW): only blocks where a SIGNAL stands kVoiceGateDb over the
//         channel's own floor (the audio before the AGC: the AGC lifts the noise in every pause, so after it a pause
//         and a word look alike) teach anything; NFM: only a quieted carrier (channel SNR ≥ kNfmSnrLo) — a closed
//         squelch is silence (under the gates), squelch-open noise is not a carrier. An empty channel is never lifted.
// ★★ A NEW STATION (newStation(): the pipeline's retune, a rebuilt chain) converges FASTER: the level re-learns from the
//    first gated blocks (its average's time constant grows from 0.4 s to kTauS) and the gain moves at kFastSlewDbS for
//    kFastS of programme — a few seconds, then the slow rules. The gain is CARRIED across (no jump at the moment of tuning).
// ★★ WEAK SIGNALS ARE NOT LIFTED (Stuart: "barely there doesnt need to be boosted to the point it causes issues"). A boost
//    lifts the hiss with the programme, so the BOOST's ceiling scales with how clean the signal is — AM: the display SNR
//    (the hiss ease's reading; 0 dB at ≤ kBoostSnrLo … full at ≥ kBoostSnrHi); SSB / CW: the signal over the channel's
//    floor; NFM: the channel SNR. A cut is always allowed (it can only lower hiss).
// ★★ NEVER CLIPS, NO LIMITER: the boost is also capped so the station's loudest peak of the last ~20 s stays under
//    kPeakCeilDb. A station that has no headroom simply is not lifted.
// ★★ DATA. Bypassed at once (unity, samples untouched, state forgotten) while setHold (a decoder reads this receiver's
//    audio — the hiss ease's hold). Decoders on a VibeServer take IQ; this is listener audio only.
// ★ Two channels (Binaural AM, AM stereo, the shared dial's binaural pair): measured on the MEAN of the two channels'
//   powers (identical ears read exactly as mono) and ONE gain on both ears — the image never moves.
// ★ Self-contained (no vibedsp.h) like hiss_ease.h; not thread-safe: one object per audio stream, driven by its owner.
#pragma once
#include <algorithm>
#include <cmath>

namespace vibedsp {

class LoudnessLeveller {
public:
    enum class Kind { Off = 0, Am = 1, Voice = 2, Nfm = 3 };
    // ★ The calibration (tool-loudness-level.cpp — see the commit for the numbers).
    static constexpr float kTargetLufs  = -20.0f;   ///< BBC Radio 5 Live 693 as it comes out today (K + 150 Hz, gated)
    static constexpr float kFraction    = 0.5f;     ///< how much of a station's distance from the target is corrected
    static constexpr float kBoundDb     = 4.0f;     ///< …and at most this much either way
    static constexpr float kBassHpHz    = 150.0f;   ///< the measurement's extra high-pass (see WHY K + 150 Hz)
    static constexpr float kBoostSnrLo  = 26.0f;    ///< AM: display-scale SNR (b102: the PROGRAMME SNR + RxPipeline::kProgDispOffDb) at and below which no boost is allowed
    static constexpr float kBoostSnrHi  = 38.0f;    ///< … at and above which the full boost is (curve D's full-cut point)
    static constexpr float kVoiceSnrLo  = 12.0f;    ///< SSB / CW: signal over the floor (gated) at which a boost starts
    static constexpr float kVoiceSnrHi  = 24.0f;    ///< … and is full
    static constexpr float kVoiceGateDb = 8.0f;     ///< SSB / CW: a block counts as signal this far over the floor
    static constexpr float kNfmSnrLo    = 15.0f;    ///< NFM: channel SNR under which nothing is learned or boosted
    static constexpr float kNfmSnrHi    = 30.0f;    ///< … full boost at and above
    static constexpr float kPeakCeilDb  = -1.0f;    ///< a boost never takes the last ~20 s's loudest peak over this
    static constexpr float kSnrTauS     = 10.0f;    ///< the cleanliness the boost ceiling reads, smoothed
    static constexpr float kTauS        = 8.0f;     ///< the level's averaging time (gated blocks)
    static constexpr float kSlewDbS     = 0.5f;     ///< the gain's slew in a programme, dB/s
    static constexpr float kFastSlewDbS = 3.0f;     ///< …and for kFastS after a new station
    static constexpr float kFastS       = 6.0f;     ///< seconds of gated programme the fast rules last after newStation
    static constexpr float kDeadbandDb  = 0.5f;     ///< the gain's target moves only when it has moved this far
    static constexpr float kFadeDb      = 3.0f;     ///< carrier this far under its recent level = a fade: hold
    static constexpr float kFadeHoldS   = 1.0f;     ///< and for this long after it is back
    static constexpr float kAbsGateLufs = -60.0f;   ///< BS.1770's absolute gate (here: our dBFS scale)
    static constexpr float kRelGateLu   = 10.0f;    ///< BS.1770's relative gate
    static constexpr float kMinLearnS   = 1.5f;     ///< gated programme needed before the gain may move at all
    static constexpr float kSettleS     = 1.0f;     ///< after a reset / new station nothing is learned for this long (the
                                                    ///< PLL, the AGC and AUTO settle: a start-up ramp is not a quiet station)
    static constexpr int   kPeakRing    = 200;      ///< 100 ms peaks kept for the headroom cap (20 s)

    /** ★ BENCH ONLY (tool-loudness-level's gentler / stronger renders): override kFraction / kBoundDb for every instance.
     *  ≤ 0 = the shipped values. Never a listener control. */
    static void benchStrength(float fraction, float boundDb) { benchFrac_() = fraction; benchBound_() = boundDb; }

    LoudnessLeveller() { configure(48000); }
    void configure(int rate) {
        fs_ = rate > 0 ? rate : 48000;
        sub_ = std::max(1, fs_ / 10);   // 100 ms
        designK_();
        reset();
    }
    int rate() const { return fs_; }
    /** What is being levelled: the AM family, SSB / CW voice, NFM voice. A change of kind is a new station. */
    void setKind(Kind k) { if (k != kind_) { kind_ = k; newStation(); } }
    Kind kind() const { return kind_; }
    /** A fresh chain: unity gain, nothing learned, the fast rules on. */
    void reset() { gDb_ = 0.0f; gLin_ = 1.0f; clearStats_(); }
    /** A new station: everything learned is forgotten (fast rules); the gain is kept and glides from there. */
    void newStation() { clearStats_(); }
    /** AM: the carrier's envelope now (dB; NaN = none → no fade guard). Per block. */
    void setCarrierDb(float db) { carDb_ = db; }
    /** AM: the display SNR (dB; NaN = unknown → no boost). Per block. */
    void setSnrDb(float db) { snrDb_ = db; }
    /** NFM: the channel SNR (dB; NaN = unknown → nothing learned). Per block. */
    void setChanSnrDb(float db) { chanSnrDb_ = db; }
    /** SSB / CW: the AGC's mean gain over the block about to be processed (dB) — the audio before the AGC = out − this. */
    void setAgcGainDb(float db) { if (std::isfinite(db)) { agcAcc_ += db; ++agcN_; } }
    /** A decoder reads this audio: unity at once, untouched, forgotten. */
    void setHold(bool on) { if (on && !hold_) reset(); hold_ = on; }

    float gainDb() const { return gDb_; }            ///< the gain at the end of the last block
    float levelLufs() const { return estOk_() ? (float)(10.0 * std::log10(pEst_ + 1e-30) - 0.691) : NAN; }
    float targetGainDb() const { return tgtDb_; }
    bool  held() const { return fadeHold_ > 0.0f || fading_ || absent_; }
    bool  fast() const { return fastLeft_ > 0.0f; }

    /** n samples of mono (r == nullptr) or two channels, levelled in place. `also` (optional): n more samples given the SAME
     *  gain, not measured — the whistle notch's estimate on a shared dial, so "output + estimate" stays the un-notched audio. */
    void process(float* l, float* r, int n, float* also = nullptr) {
        if (n <= 0 || hold_ || kind_ == Kind::Off) return;
        int i = 0;
        while (i < n) {
            const int m = std::min(n - i, sub_ - subN_);
            // measure (K + 150 Hz) and the peak, before this stage's gain …
            double acc = 0.0; float pk = subPk_;
            for (int k = 0; k < m; ++k) {
                const float a = kw_(l[i + k], zl_);
                acc += (double)a * a;
                pk = std::max(pk, std::fabs(l[i + k]));
                if (r) { const float b = kw_(r[i + k], zr_); acc += (double)b * b; pk = std::max(pk, std::fabs(r[i + k])); }
            }
            subAcc_ += r ? 0.5 * acc : acc; subPk_ = pk;
            // … and apply, the gain ramped linearly across the sub-block from where the last one ended
            const float g0 = rampFrom_, g1 = gLin_;
            if (g0 != 1.0f || g1 != 1.0f)
                for (int k = 0; k < m; ++k) {
                    const float g = g0 + (g1 - g0) * ((float)(subN_ + k + 1) / (float)sub_);
                    l[i + k] *= g;
                    if (r) r[i + k] *= g;
                    if (also) also[i + k] *= g;
                }
            subN_ += m; i += m;
            if (subN_ >= sub_) { tick_(); subN_ = 0; }
        }
        if (!std::isfinite(zl_[0] + zl_[2] + zl_[4]) || !std::isfinite(zr_[0] + zr_[2] + zr_[4])) {
            for (double& z : zl_) z = 0.0;
            for (double& z : zr_) z = 0.0;
        }
    }

private:
    static float& benchFrac_() { static float f = 0.0f; return f; }
    static float& benchBound_() { static float b = 0.0f; return b; }
    static float frac_() { return benchFrac_() > 0.0f ? benchFrac_() : kFraction; }
    static float bound_() { return benchBound_() > 0.0f ? benchBound_() : kBoundDb; }
    static float ramp_(float x, float lo, float hi) { return std::min(1.0f, std::max(0.0f, (x - lo) / (hi - lo))); }

    // ── K-weighting (BS.1770 stage 1 high shelf + stage 2 RLB high-pass, the analogue prototypes, bilinear — at 48 kHz the
    //    standard's own coefficients) + the 150 Hz high-pass ──
    void designK_() {
        const double fs = fs_;
        {   // high shelf: f0 1681.97 Hz, G +4 dB, Q 0.7072
            const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
            const double K = std::tan(M_PI * std::min(f0, 0.45 * fs) / fs), Vh = std::pow(10.0, G / 20.0), Vb = std::pow(Vh, 0.4996667741545416);
            const double a0 = 1.0 + K / Q + K * K;
            b1_[0] = (Vh + Vb * K / Q + K * K) / a0; b1_[1] = 2.0 * (K * K - Vh) / a0; b1_[2] = (Vh - Vb * K / Q + K * K) / a0;
            a1_[0] = 2.0 * (K * K - 1.0) / a0; a1_[1] = (1.0 - K / Q + K * K) / a0;
        }
        {   // high-pass: f0 38.14 Hz, Q 0.5003
            const double f0 = 38.13547087602444, Q = 0.5003270373238773;
            const double K = std::tan(M_PI * f0 / fs);
            const double a0 = 1.0 + K / Q + K * K;
            b2_[0] = 1.0; b2_[1] = -2.0; b2_[2] = 1.0;
            a2_[0] = 2.0 * (K * K - 1.0) / a0; a2_[1] = (1.0 - K / Q + K * K) / a0;
        }
        {   // ★ + the bass the ear hardly hears at headphone level: 2nd-order Butterworth high-pass at kBassHpHz
            const double K = std::tan(M_PI * std::min<double>(kBassHpHz, 0.45 * fs) / fs), Q = std::sqrt(0.5);
            const double a0 = 1.0 + K / Q + K * K;
            b3_[0] = 1.0 / a0; b3_[1] = -2.0 / a0; b3_[2] = 1.0 / a0;
            a3_[0] = 2.0 * (K * K - 1.0) / a0; a3_[1] = (1.0 - K / Q + K * K) / a0;
        }
    }
    // three cascaded biquads (direct form II transposed), state z[0..5]
    float kw_(float x, double* z) const {
        const double y1 = b1_[0] * x + z[0];
        z[0] = b1_[1] * x - a1_[0] * y1 + z[1];
        z[1] = b1_[2] * x - a1_[1] * y1;
        const double y2 = b2_[0] * y1 + z[2];
        z[2] = b2_[1] * y1 - a2_[0] * y2 + z[3];
        z[3] = b2_[2] * y1 - a2_[1] * y2;
        const double y3 = b3_[0] * y2 + z[4];
        z[4] = b3_[1] * y2 - a3_[0] * y3 + z[5];
        z[5] = b3_[2] * y2 - a3_[1] * y3;
        return (float)y3;
    }
    bool estOk_() const { return learnS_ >= kMinLearnS && pEst_ > 0.0; }
    void clearStats_() {
        for (double& v : blk_) v = 0.0;
        for (float& v : pkRing_) v = 0.0f;
        blkN_ = 0; blkPos_ = 0; subAcc_ = 0.0; subN_ = 0; subPk_ = 0.0f; pkPos_ = 0;
        pEst_ = 0.0; learnS_ = 0.0f; fastLeft_ = kFastS; tgtDb_ = gDb_;
        carRef_ = NAN; fadeHold_ = 0.0f; fading_ = false; warm_ = 0.0f; cleanS_ = NAN;
        floorDb_ = NAN; absent_ = false; agcAcc_ = 0.0; agcN_ = 0;
        rampFrom_ = gLin_;
        for (double& z : zl_) z = 0.0;
        for (double& z : zr_) z = 0.0;
    }
    /** Every 100 ms: the 400 ms block, the gates, the guards, the level, the gain. */
    void tick_() {
        const float dt = (float)sub_ / (float)fs_;
        rampFrom_ = gLin_;
        const float subDb = (float)(10.0 * std::log10(subAcc_ / sub_ + 1e-30) - 0.691);
        blk_[blkPos_] = subAcc_ / sub_; blkPos_ = (blkPos_ + 1) & 3; if (blkN_ < 4) ++blkN_;
        pkRing_[pkPos_] = subPk_; pkPos_ = (pkPos_ + 1) % kPeakRing;
        subAcc_ = 0.0; subPk_ = 0.0f;
        const float agcDb = agcN_ > 0 ? (float)(agcAcc_ / agcN_) : 0.0f;
        agcAcc_ = 0.0; agcN_ = 0;
        warm_ += dt;
        // ── AM: the fade guard — the carrier against its own recent level (rises ~0.5 s, falls ~4 s; frozen in a fade) ──
        if (kind_ == Kind::Am && std::isfinite(carDb_)) {
            if (!std::isfinite(carRef_)) carRef_ = carDb_;
            fading_ = warm_ > 0.5f && carRef_ - carDb_ > kFadeDb;
            const float tau = carDb_ > carRef_ ? 0.5f : fading_ ? 30.0f : 4.0f;
            carRef_ += (1.0f - std::exp(-dt / tau)) * (carDb_ - carRef_);
            if (warm_ <= 0.5f) carRef_ = std::max(carRef_, carDb_);
        } else fading_ = false;
        if (fading_) fadeHold_ = kFadeHoldS; else if (fadeHold_ > 0.0f) fadeHold_ -= dt;
        // ── SSB / CW: is a signal there? The 100 ms block BEFORE the AGC against the channel's own floor (falls at once,
        //    rises 0.3 dB/s — a floor, not an average) ──
        float clean = NAN;
        if (kind_ == Kind::Voice) {
            const float pre = subDb - agcDb;
            if (!std::isfinite(floorDb_) || pre < floorDb_) floorDb_ = pre;
            else floorDb_ += 0.3f * dt;
            absent_ = !(pre > floorDb_ + kVoiceGateDb);
            clean = pre - floorDb_;
        } else if (kind_ == Kind::Nfm) {
            absent_ = !(std::isfinite(chanSnrDb_) && chanSnrDb_ >= kNfmSnrLo);
            clean = chanSnrDb_;
        } else {
            absent_ = false;
            clean = snrDb_;
        }
        if (blkN_ < 4 || warm_ < kSettleS) return;
        if (fading_ || fadeHold_ > 0.0f || absent_) return;   // ★ HELD: nothing learned, the gain where it is
        if (std::isfinite(clean)) {
            const float tau = std::min(kSnrTauS, std::max(0.5f, learnS_));
            cleanS_ = std::isfinite(cleanS_) ? cleanS_ + (1.0f - std::exp(-dt / tau)) * (clean - cleanS_) : clean;
        }
        const double pb = 0.25 * (blk_[0] + blk_[1] + blk_[2] + blk_[3]);   // the 400 ms block's mean square
        const float lb = (float)(10.0 * std::log10(pb + 1e-30) - 0.691);
        // ── the gates (the block is measured BEFORE this stage's gain: what the station sends us) ──
        const float cur = pEst_ > 0.0 ? (float)(10.0 * std::log10(pEst_ + 1e-30) - 0.691) : NAN;
        const bool gated = lb > kAbsGateLufs && (!std::isfinite(cur) || lb > cur - kRelGateLu);
        if (gated) {
            learnS_ += dt;
            const float tau = std::min(kTauS, std::max(0.4f, learnS_));   // a running mean until kTauS of evidence
            pEst_ = pEst_ <= 0.0 ? pb : pEst_ + (1.0 - std::exp(-dt / tau)) * (pb - pEst_);
            if (fastLeft_ > 0.0f) fastLeft_ -= dt;
        }
        if (!estOk_()) return;
        // ── the gain: part of the way to the target, bounded; a boost only on a clean signal and with headroom ──
        const float lev = (float)(10.0 * std::log10(pEst_ + 1e-30) - 0.691);
        const float b = bound_();
        float want = std::min(b, std::max(-b, frac_() * (kTargetLufs - lev)));
        float cleanCap = 0.0f;
        if (std::isfinite(cleanS_))
            cleanCap = b * (kind_ == Kind::Voice ? ramp_(cleanS_, kVoiceSnrLo, kVoiceSnrHi)
                          : kind_ == Kind::Nfm ? ramp_(cleanS_, kNfmSnrLo, kNfmSnrHi) : ramp_(cleanS_, kBoostSnrLo, kBoostSnrHi));
        float pk = 0.0f; for (float v : pkRing_) pk = std::max(pk, v);
        const float headroom = pk > 0.0f ? kPeakCeilDb - 20.0f * std::log10(pk) : 0.0f;
        want = std::min(want, std::max(0.0f, std::min(cleanCap, headroom)));
        // deadband on the target (or on the fast rules, at once) — inside a programme the gain sits still; a boost the
        // headroom no longer allows is given up at once
        if (fastLeft_ > 0.0f || std::fabs(want - tgtDb_) > kDeadbandDb || (tgtDb_ > 0.0f && headroom < tgtDb_)) tgtDb_ = want;
        const float slew = (fastLeft_ > 0.0f ? kFastSlewDbS : kSlewDbS) * dt;
        gDb_ += std::min(slew, std::max(-slew, tgtDb_ - gDb_));
        gLin_ = std::pow(10.0f, gDb_ / 20.0f);
    }

    Kind kind_ = Kind::Am;
    int fs_ = 48000, sub_ = 4800, subN_ = 0;
    double b1_[3]{}, a1_[2]{}, b2_[3]{}, a2_[2]{}, b3_[3]{}, a3_[2]{};
    double zl_[6]{}, zr_[6]{};
    double subAcc_ = 0.0, blk_[4]{}, pEst_ = 0.0, agcAcc_ = 0.0;
    int blkN_ = 0, blkPos_ = 0, pkPos_ = 0, agcN_ = 0;
    float pkRing_[kPeakRing]{}, subPk_ = 0.0f;
    float gDb_ = 0.0f, gLin_ = 1.0f, rampFrom_ = 1.0f, tgtDb_ = 0.0f;
    float learnS_ = 0.0f, fastLeft_ = kFastS, warm_ = 0.0f;
    float carDb_ = NAN, carRef_ = NAN, fadeHold_ = 0.0f, snrDb_ = NAN, chanSnrDb_ = NAN, cleanS_ = NAN, floorDb_ = NAN;
    bool fading_ = false, hold_ = false, absent_ = false;
};

} // namespace vibedsp
