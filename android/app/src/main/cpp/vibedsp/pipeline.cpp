// VibeSDR V5 — RxPipeline: IQ -> {spectrum, audio}. Original VibeSDR code.
#include <chrono>
#include "vibedsp.h"
#include "het_notch.h"   // ★★ b101 the whistle notch
#include "mains_notch.h" // ★★ b101 ELECTRIC NOTCH
#include "vibe_denormals.h"
#if defined(__linux__)
#include <pthread.h>
#endif
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include "simd_internal.h"   // stereoMatrixBlend / interleave2 (NEON)
#include <cmath>
#include <algorithm>

namespace vibedsp {

/**
 * Move a filter corner toward its target — slowly, and not at all for small changes.
 *
 * ★★★ THE MOVEMENT IS AUDIBLE, WHICH IS THE ONE THING THIS MUST NOT BE. Stuart, listening to a
 *     weak station: "every now and again you hear the NR allowing slightly higher frequencies
 *     through, I'm assuming as the noise drops a little". Exactly that — the corner was tracking
 *     every dip and swell in the signal, and a treble control operating itself is more
 *     objectionable than the hiss it removes, because the ear locks on to CHANGE where it will
 *     happily ignore a steady state.
 *
 * ★★★ SO: A DEADBAND FIRST. Nothing moves for a difference smaller than kSlack. Most of what was
 *     heard is ordinary flutter about a stable average, and the honest response to it is to do
 *     nothing at all rather than to chase it more smoothly. A slower filter still moves; a
 *     deadband genuinely stops.
 *
 * ★★ AND ASYMMETRIC WHEN IT DOES MOVE. Closing down is what removes hiss the listener can already
 *    hear, so it may happen at a reasonable pace. OPENING UP is the audible direction — the top
 *    coming back — and nobody is harmed by it arriving late, so it is four times slower. The same
 *    reasoning as the noise meter's own attack and release, and the opposite way round from a
 *    compressor, deliberately.
 *
 * ★★★ IN TIME, NOT IN BLOCKS (2026-11-03). The design was "at ~8 ms a block, 0.02 is roughly half a second to close
 *     and 0.005 about two seconds to open" — but the rates were applied per CALL. A call is one radio packet: an RTL hands over 32 ms
 *     (rtlBufLenForRate), an RSP or an Airspy a millisecond or two. So the same station on a small-packet radio
 *     closed and opened its corners 10-30x faster, chasing the wobble of the S/N reading — measured with
 *     bench-wsp-strong on real programme: 81 corner moves in 27 s at 1 ms packets against 2 at 32 ms, on the SAME
 *     signal. That is pumping, and it is what a listener hears as the NR making "weird audio". The coefficients now mean
 *     what the design said, in TIME, on every radio: ~0.4 s to close, ~1.6 s to open, and the S/N they steer by
 *     smoothed over ~0.16 s. After the fix the same run moves the corner 0-4 times in 27 s at any packet size.
 *  ★ The 8 ms reference is also the block the WFM tests are written at (test-gain-step, test-multipath-meter), so
 *    their measured behaviour is unchanged; an RTL (32 ms) now glides at the designed speed rather than 4x slower.
 */
constexpr float kRefBlockSec = 0.008f;
/** ★★★ b101 THE WFM METERS' WINDOW — AN RTL's CALL, 32 ms (rtlBufLenForRate). The multipath and MPX-noise meters, the
 *  CEQ dwell and the shadow receiver's duty cycle were written per CALL, and the only radio they were ever proven clean
 *  on, live, is an RTL — whose call is 32 ms. An RSP's call is one USB packet (0.04-0.4 ms) and on it they read high
 *  (see MultipathMeter::process). So they now run per 32 ms of SIGNAL on every radio: an RTL's behaviour is unchanged to
 *  the sample (bar MultipathMeter's 100 ms warm-up after a tune), and every other radio gets exactly that. ✗ Not the 8 ms kRefBlockSec above: tried first — the shorter
 *  window is a noisier reading, the meters' fast attack turns noise into a higher figure, and on a replay of Heart
 *  through an RTL-sized path CEQ then engaged where the live V4 never does. */
constexpr float kMeterWindowSec = 0.032f;
/** ★ b101: how far the WFM anti-alias stages keep flat, as a multiple of the channel half-width — see wideMp_. */
constexpr double kWfmMeterHalfX = 1.4;
/** ★ b101: CEQ's engage/release dwell — its "20 calls", at an RTL's 32 ms call. */
constexpr float kCeqDwellSec = 20.0f * kMeterWindowSec;
/** A per-call coefficient designed for a call of `refSec`, for a call of `blockSec`. */
inline float perTimeAt(float kAtRef, float blockSec, float refSec) {
    if (!(blockSec > 0.0f)) return kAtRef;
    return 1.0f - std::pow(1.0f - kAtRef, blockSec / refSec);
}
/** A per-call smoothing coefficient designed for an 8 ms call, for a call of `blockSec`. */
inline float perTime(float kAtRef, float blockSec) {
    if (!(blockSec > 0.0f)) return kAtRef;
    return 1.0f - std::pow(1.0f - kAtRef, blockSec / kRefBlockSec);
}
inline float glideCorner(float now, float want, float blockSec) {
    constexpr float kSlack = 600.0f;    // Hz — below this, hold still
    if (std::fabs(want - now) < kSlack) return now;
    const float k = perTime((want < now) ? 0.02f : 0.005f, blockSec);
    return now + k * (want - now);
}


void RxPipeline::start(double sampleRate, int fftSize, double fftRate,
                       int outRate, const Callbacks& cb) {
    sampleRate_ = sampleRate;
    fftSize_    = fftSize;
    fftRate_    = fftRate;
    outRate_    = outRate;
    cb_         = cb;

    // Spectrum: window + FFT, one frame every (sampleRate/fftRate) input samples.
    stopSpecThread_();                       // ★ it owns cfft_ while it runs — never replace it underneath
    stopDemodThread_();                      // ★ and this one owns the demod chain rebuildAudio() replaces
    cfft_ = std::make_unique<ComplexFFT>(fftSize_);
    win_.resize(fftSize_);
    nuttallWindow(win_.data(), fftSize_);
    specBuf_.assign(fftSize_ * 2, 0.0f);   // interleaved? no — store cf32 below
    specDb_.assign(fftSize_, 0.0f);
    specStride_ = std::max(1, (int)std::llround(sampleRate_ / fftRate_));
    specFill_   = 0;
    sinceFrame_ = 0;

    dirty_ = true;
    rebuildAudio();
    meas_.configure(sampleRate_);            // ★ stops its worker first; restarts on the next open
    if (const char* e = std::getenv("VIBE_SPEC_THREAD")) if (e[0] == '1') specThreadWant_ = true;
    if (const char* e = std::getenv("VIBE_DEMOD_THREAD")) if (e[0] == '1') demodThreadWant_ = true;
    if (const char* e = std::getenv("VIBE_DSP_THREADS")) if (e[0] == '1') specThreadWant_ = demodThreadWant_ = true;
    if (specThreadWant_ && cb_.spectrum) startSpecThread_();
    if (demodThreadWant_ && cb_.audio) startDemodThread_();
}

std::function<void(const char*)>& RxPipeline::workerInit() {
    static std::function<void(const char*)> f;
    return f;
}

void RxPipeline::startDemodThread_() {
    if (demodOn_) return;
    demodHead_ = demodCount_ = 0; demodBusy_ = demodStop_ = false;
    demodOn_ = true;
    demodThread_ = std::thread([this] {
        vibe::vibeFlushDenormals();   // ★ ours, whatever the host's workerInit does — see vibe_denormals.h
        const char* wname = background_ ? "vibe-bgdemod" : "vibe-demod";   // ★ setBackground: the background rung
        if (workerInit()) workerInit()(wname);
#if defined(__linux__)
        else pthread_setname_np(pthread_self(), wname);
#endif
        std::unique_lock<std::mutex> lk(demodM_);
        for (;;) {
            demodCv_.wait(lk, [this] { return demodCount_ > 0 || demodStop_; });
            if (demodCount_ == 0) return;                   // stopping, nothing left
            // ★ The head slot is never the one the DSP thread writes (that is head+count), so
            //   swapping it out under the lock is safe and costs no copy.
            demodIn_.swap(demodQ_[demodHead_]);
            const int nc = demodQn_[demodHead_];
            const bool gap = demodQGap_[demodHead_];
            const float guard = demodQGuard_[demodHead_];
            outUtc_ = demodQUtc_[demodHead_];   // ★★★ b101-bg-stall the block's capture time, for cb.audio (outUtc)
            demodBusy_ = true;
            lk.unlock();
            demodTail_(demodIn_, nc, gap, guard);
            lk.lock();
            demodBusy_ = false;
            demodHead_ = (demodHead_ + 1) % kDemodQ;
            --demodCount_;
            // ★ Only when somebody waits AND what they wait for is now true (the feeder's resume point, or a flush's
            //   empty queue) — a wake that finds its condition false is a context switch for nothing.
            if (demodIdleWaiters_ > 0 && (demodCount_ <= demodResume_() || demodCount_ == 0)) demodIdleCv_.notify_all();
        }
    });
}

void RxPipeline::enqueueDemod_(const cf32* ch, int nc, bool gap, float guardSec) {
    std::unique_lock<std::mutex> lk(demodM_);
    if (demodCount_ >= demodDepth_) {
        demodWaits_.fetch_add(1, std::memory_order_relaxed);
        const int resume = demodResume_();   // ★ depth 4: one free slot, as always; deeper: half the queue (setDemodQueueDepth)
        ++demodIdleWaiters_;
        const auto w0 = std::chrono::steady_clock::now();
        demodIdleCv_.wait(lk, [this, resume] { return demodCount_ <= resume; });
        demodWaitNs_.fetch_add((uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - w0).count(),
                               std::memory_order_relaxed);
        --demodIdleWaiters_;
    }
    const int slot = (demodHead_ + demodCount_) % kDemodQ;
    demodQ_[slot].assign(ch, ch + nc);
    demodQn_[slot] = nc;
    demodQGap_[slot] = gap;
    demodQGuard_[slot] = guardSec;
    demodQUtc_[slot] = feedUtc_;
    // ★ The worker sleeps only on an EMPTY queue (its predicate, under this lock), so only the push that makes it
    //   non-empty needs to wake it; while it works it takes the next block without being told.
    const bool wake = demodCount_ == 0;
    ++demodCount_;
    lk.unlock();
    if (wake) demodCv_.notify_one();
}

void RxPipeline::flushDemod_() {
    if (!demodOn_) return;
    std::unique_lock<std::mutex> lk(demodM_);
    ++demodIdleWaiters_;
    demodIdleCv_.wait(lk, [this] { return demodCount_ == 0 && !demodBusy_; });
    --demodIdleWaiters_;
}

void RxPipeline::stopDemodThread_() {
    if (!demodOn_) return;
    flushDemod_();
    { std::lock_guard<std::mutex> lk(demodM_); demodStop_ = true; }
    demodCv_.notify_all();
    if (demodThread_.joinable()) demodThread_.join();
    demodOn_ = false;
}

RxPipeline::~RxPipeline() { meas_.stop(); stopDemodThread_(); stopSpecThread_(); }

/** ★ The host's name for this pipeline (setLogLabel), then what the pipeline itself knows: its input rate and where
 *  in it the channel sits — enough to tell two pipelines apart even when the host gave no name. */
std::string RxPipeline::logLabelNow_() {
    std::string who;
    { std::lock_guard<std::mutex> lk(logLabelMtx_); if (logLabel_) who = logLabel_(); }
    if (who.empty()) who = "a pipeline";
    char b[96];
    std::snprintf(b, sizeof b, " (in %.0f kS/s, channel at %+.1f kHz)", sampleRate_ / 1e3, offsetHz_ / 1e3);
    return who + b;
}

void RxPipeline::startSpecThread_() {
    if (specThreadOn_) return;
    for (int i = 0; i < kSpecQ; ++i) {
        specWorkQ_[i].assign((size_t)fftSize_, cf32{0.0f, 0.0f});
        specDoneQ_[i].assign((size_t)fftSize_, 0.0f);
    }
    specFilled_ = specComputed_ = specDelivered_ = 0;
    specStop_ = false;
    specThreadOn_ = true;
    specThread_ = std::thread([this] {
        vibe::vibeFlushDenormals();
        const char* wname = background_ ? "vibe-bgspec" : "vibe-spec";   // ★ setBackground: the background rung
        if (workerInit()) workerInit()(wname);
#if defined(__linux__)
        else pthread_setname_np(pthread_self(), wname);
#endif
        const float scale = 1.0f / (float)((double)fftSize_ * (double)fftSize_);
        std::unique_lock<std::mutex> lk(specM_);
        for (;;) {
            specCv_.wait(lk, [this] { return specComputed_ < specFilled_ || specStop_; });
            if (specStop_) return;
            const int slot = (int)(specComputed_ % kSpecQ);
            lk.unlock();
            // ★ Outside the lock: this slot's window and result, and cfft_, are this thread's alone
            //   between fill and compute — the DSP thread neither writes a filled slot nor reads an
            //   uncomputed one.
            cfft_->powerDbShifted(specWorkQ_[slot].data(), win_.data(), specDoneQ_[slot].data(), scale);
            lk.lock();
            ++specComputed_;
        }
    });
}

void RxPipeline::stopSpecThread_() {
    if (!specThreadOn_) return;
    { std::lock_guard<std::mutex> lk(specM_); specStop_ = true; }
    specCv_.notify_all();
    if (specThread_.joinable()) specThread_.join();
    specThreadOn_ = false;
    specFilled_ = specComputed_ = specDelivered_ = 0;
}

/** ★ On the DSP thread only: hand every finished frame to cb.spectrum, oldest first. The callback
 *  runs with no lock held, so the worker carries on with the next window meanwhile. */
void RxPipeline::deliverSpecFrames_() {
    for (;;) {
        int slot;
        {
            std::lock_guard<std::mutex> lk(specM_);
            if (specDelivered_ >= specComputed_) return;
            slot = (int)(specDelivered_ % kSpecQ);
        }
        // ★ Swapped, not copied: specDb_ takes the frame, the slot takes back an equal-sized buffer
        //   the worker will overwrite whole. Done outside the lock — a computed, undelivered slot
        //   belongs to this thread.
        specDb_.swap(specDoneQ_[slot]);
        cb_.spectrum(cb_.ctx, specDb_.data(), fftSize_);
        std::lock_guard<std::mutex> lk(specM_);
        ++specDelivered_;
    }
}

// ── The AM chain-width ladder ────────────────────────────────────────────────
// ★★★ WHY A BAND AND NOT THE EXACT WIDTH. chFs_ is derived from the width (max(bw*3, 12000)), so
//     letting the chain follow the width exactly means chDecim_ moves on most steps — and a new
//     chDecim_ is a new cascade: redesigned, reallocated and cleared, on the DSP thread. Building
//     for a BAND pins chFs_ across the whole range a listener drags through, so the only thing
//     left to change is the final filter's cutoff, which can be swapped in place.
// ★★ AND THE BENEFIT IS KEPT, WHICH IS THE WHOLE POINT. Pinning one channel rate across all of AM
//    would have been simpler and would have thrown away the reason the rate is derived at all: a
//    narrow AM channel is cheap, and the low rate IS the saving (see the pi-bench figures above).
//    A ladder keeps a narrow signal on a narrow chain — it only stops the rate twitching per step.
// ★ Edges, not centres: the chain is built for the TOP of the band so the filter can always
//   narrow to the user's exact width, never widen past what the chain physically carries.
static bool pickBand(const double* e, int n, double bwHz, double& lo, double& hi) {
    // Outside the ladder there is no band to hold on to, so the caller keeps the old exact
    // behaviour — a rebuild per step. Those are widths nobody drags through.
    if (bwHz < e[0] || bwHz > e[n - 1]) return false;
    for (int i = 1; i < n; ++i)
        if (bwHz <= e[i]) { lo = e[i - 1]; hi = e[i]; return true; }
    return false;
}

// ★ Per mode, because the widths a listener actually drags through are nothing like each other:
//   SSB lives in hundreds of Hz, AM in single-digit kHz, NFM in tens. One shared ladder would
//   put the whole of SSB inside a single band (no selectivity control left) or split AM so
//   finely that every step crossed an edge and rebuilt anyway.
static bool chainBand(RxPipeline::Mode mode, double bwHz, double& lo, double& hi) {
    using M = RxPipeline::Mode;
    // ★★★ THE TOP OF EACH LADDER MUST CLEAR WHAT THE UI CAN ASK FOR, or the widest settings fall
    //     off the end and silently get the old rebuild — which is precisely how the first version
    //     of this shipped: AM stopped at 24 kHz while the client offers 40, so the top of the
    //     range still popped and stuttered on every step (Stuart, on air, 2026-08-25). The client's
    //     BW_EDGE_MAX is per EDGE, so the total width is twice it: SSB 12 k, AM 40 k, NFM 60 k,
    //     WFM 500 k. These ladders clear all four with a band to spare.
    switch (mode) {
        case M::AM: case M::SAM: case M::SAM_U: case M::SAM_L: case M::AM_STEREO: case M::DSB:
                     { static const double e[] = { 1000.0, 6000.0, 12000.0, 24000.0, 48000.0 };
                       return pickBand(e, 5, bwHz, lo, hi); }
        case M::NFM: { static const double e[] = { 4000.0, 8000.0, 16000.0, 32000.0, 64000.0 };
                       return pickBand(e, 5, bwHz, lo, hi); }
        case M::SSB_USB: case M::SSB_LSB: case M::CW: case M::ECSS_U: case M::ECSS_L:
                     { static const double e[] = { 200.0, 1500.0, 3000.0, 6000.0, 12000.0 };
                       return pickBand(e, 5, bwHz, lo, hi); }
        // ★★★ WFM IS ON THIS PATH TOO, AND EXCLUDING IT WAS A MISREADING OF AdaptiveIf. That
        //     filter serves the AUTOMATIC narrowing (IMS and auto-bandwidth, via ifBwReq_/
        //     autoBwReq_) and never sees the listener's MANUAL width — which went through
        //     setTune, failed sameChain, and rebuilt the chain like every other mode. So dragging
        //     the WFM filter tore down the pilot PLL and RDS on every step, which is the same
        //     "tune away and RDS never comes back" family this file keeps fighting.
        // ★★ Its channel rate is floored at 150 kHz, so every width below ~100 kHz already shares
        //    one chain — the bottom band is deliberately wide because nothing there moves chFs_,
        //    and only the wide end needs banding at all.
        // ★★★ BUT THE BOTTOM EDGE IS NOT A PLACEHOLDER — IT SETS THE FILTER LENGTH FOR THE WHOLE
        //     BAND. rebuildAudio() designs the selectivity filter's transition from the band's LOW
        //     edge (chHalfLo/2), so that one tap count serves every width in the band. The edge
        //     was 1 kHz, which asked for a 250 Hz transition at a ~256 kS/s stage: 5501 taps, where
        //     the band above uses 113. Any WFM width under 100 kHz therefore cost ~4.7x the whole
        //     WFM chain on a Mac, and on Stuart's 32-bit A53 Sony took the shared DSP from 34 % of
        //     real time to 161-276 % — "bursts of fast noisy audio with about a 1 second gap",
        //     IQ overruns, a 256 ms backlog (2026-09-29, ±28 kHz on 99.7, V11 b4). Widening
        //     crossed back into the [100k, 200k] band and recovered, which is why it looked like
        //     the narrowing itself. The edge is now the real floor (kWfmMinBwHz, which setTune
        //     clamps to): a 10 kHz transition, ~141 taps, the same cost as the wide band.
        // ★ Guarded by vibeserver/test-wfm-narrow-cost.cpp (CPU per second of signal, narrow vs
        //   wide, relative so it holds on any machine).
        // ★★ The TOP is the ceiling (kWfmMaxBwHz), not 800 kHz: WFM's channel rate is now sized
        //    from the band top (see rebuildAudio), and a band reaching to 800 kHz would have built
        //    every width over 400 kHz at the full capture rate — 3.5x the default.
        case M::WFM: { static const double e[] = { RxPipeline::kWfmMinBwHz, 100000.0, 200000.0,
                                                   400000.0, RxPipeline::kWfmMaxBwHz };
                       return pickBand(e, 5, bwHz, lo, hi); }
    }
    return false;
}

void RxPipeline::setTune(double offsetHz, Mode mode, double bwHz) {
    // ★★★ A RETUNE INSIDE THE SAME MODE AND BANDWIDTH MOVES ONE THING: THE NCO.
    // Everything rebuildAudio() does is a function of mode/bw/sampleRate — filter
    // design, the pilot PLL, the resampler tables, the AGC rate. None of them move
    // when the dial does. Rebuilding anyway cost a full audio BREAK on every step:
    //   - baseBuf_/chBuf_/demodBuf_/audioBuf_ are cleared, so the stream stops for as
    //     long as the chain takes to refill — the gap the jitter buffer has to cover,
    //     and why thinning it to 150 ms produced silence and a re-arm on every tune.
    //   - agc_.reset() puts env_ back to kTarget, i.e. gain EXACTLY 1.0. On a weak HF
    //     signal the converged gain is far higher, so the audio drops hard and crawls
    //     back over the 400 ms release. That is "tuning attenuates the audio" (Stuart,
    //     2026-08-03, Pi demo). FM was never affected because it has no audio AGC.
    // So: same chain -> just re-point the oscillator. The NCO is a recursive rotator,
    // so its phase stays continuous across the change and there is no click.
    //
    // ★ A REQUEST, not a retune: this is called from a socket/control thread and the
    // NCO is owned by the DSP thread. Same discipline as `dirty_` and `resetReq_`.
    // ★ WFM has a floor — see kWfmMinBwHz. Clamped HERE, before the sameChain/sameBand tests, so
    //   every width under it is the same chain and a drag through them rebuilds nothing.
    // ★★ And every mode has a ceiling — see kSsbMaxBwHz. Same place for the same reason, and
    //    because this is the one door every caller (shared, per-listener, benchmark) comes through.
    bwHz = clampBwHz(mode, bwHz);
    const bool sameChain = (mode == mode_ && bwHz == bwHz_);
    // ★★★ A WIDTH CHANGE IS NOT A NEW CHAIN, and treating it as one is the dip. When the chain was
    //     built for a band that still contains the new width, the selectivity filter can simply be
    //     retuned — so this is a request to the DSP thread, exactly like tuneReq_, not a teardown.
    //     The NCO still has to move, so tuneReq_ is set alongside it rather than instead of it.
    // ★ Reads smoothBw_/chainBw*, which the DSP thread owns. Same discipline (and same accepted
    //   race) as the mode_/bwHz_ reads on the line above: the worst case is a needless rebuild or
    //   a refused retune, and applySmoothBandwidth() re-checks the band before it acts.
    const bool sameBand = !sameChain && mode == mode_ && smoothBw_ &&
                          bwHz >= chainBwLo_ && bwHz <= chainBwHi_;
    // ★ b101 an AM-family chain built for AUTO does not depend on the listener's width at all — nothing to rebuild
    const bool autoKeep = !sameChain && mode == mode_ && amAutoChain_ && isAmFamily(mode);
    const double prevOff = offsetHz_;
    offsetHz_ = offsetHz;
    mode_     = mode;
    bwHz_     = bwHz;
    if (sameChain)     tuneReq_.store(true, std::memory_order_relaxed);
    else if (autoKeep) { if (offsetHz_ != prevOff) tuneReq_.store(true, std::memory_order_relaxed); }
    else if (sameBand) { bwReq_.store(true, std::memory_order_relaxed);
                         tuneReq_.store(true, std::memory_order_relaxed); }
    else               dirty_ = true;
}

void RxPipeline::copyListenerSettings(const RxPipeline& o) {
    if (stereoEnabled_.load() != o.stereoEnabled_.load()) setStereoEnabled(o.stereoEnabled_.load());
    if (deempTau_.load() != o.deempTau_.load()) setDeemphasis(o.deempTau_.load());
    setNfmVoice(o.nfmVoice());
    setWeakSignalProc(o.weakSignalProc()); setIms(o.ims()); setCeq(o.ceq());
    setNoiseBlanker(o.noiseBlanker()); setNoiseBlankerHf(o.noiseBlankerHf());
    setIfBandwidth(o.ifBwReq_.load(std::memory_order_relaxed)); setAutoBandwidth(o.autoBandwidth());
    setAmAutoBandwidth(o.amAutoBandwidth());
    setAmAutoStyle(o.amAutoStyle());   // ★★★ b103
    setAutoPassbandKeep(o.apbKeep_.load(std::memory_order_relaxed));
    setAutoPassbandOpen(o.apbOpenHz_.load(std::memory_order_relaxed));   // ★★★ b101
    setAutoPassbandForce(o.apbForceLo_.load(), o.apbForceHi_.load());
    setAmAutoArms(o.amArms_.load(std::memory_order_relaxed));
    setAmInterfRatio(o.amIRatio_.load(std::memory_order_relaxed));
    setSnrFlatFrac(o.snrFlatFrac_.load(std::memory_order_relaxed));
    setBinauralAm(o.binauralAm());
    setHissEase(o.hissEase()); setHissEaseAdvise(o.hissAdvise_.load(std::memory_order_relaxed)); setHissEaseHold(o.hissEaseHold());
    setHetNotch(o.hetNotch());   // ★★ b101
    setMainsNotch(o.mainsNotch(), o.mainsNotchGrid());   // ★★ b101 ELECTRIC NOTCH
}

bool RxPipeline::applySmoothBandwidth() {
    // Re-checked on the DSP thread: setTune's test read state this thread owns, and the band may
    // have moved under it between the request and this block.
    if (amAutoChain_ && isAmFamily(mode_)) return true;   // ★ b101 AUTO's channel: the listener's width is not in it
    if (!smoothBw_ || decs_.empty() || lastFs_ <= 0.0) return false;
    const double chainW = ssbChainBw_();   // ★★★ b101 = bwHz_, except SSB AUTO opened past it (setAutoPassbandOpen)
    if (chainW < chainBwLo_ || chainW > chainBwHi_)     return false;
    const bool ssbLike = (mode_ == Mode::SSB_USB || mode_ == Mode::SSB_LSB || mode_ == Mode::CW);
    const double chHalf = std::max(1.0, (ssbLike || isEcss(mode_)) ? chainW : bwHz_ * 0.5);
    const double cutoff = std::min(0.45 / lastDecim_, chHalf / lastFs_);
    // Same transition the chain was built with, so the design comes out the same length and the
    // swap is accepted; deepStop matches the last stage — this IS the adjacent-channel rejection.
    if (!decs_.back()->retune(designLowpass(cutoff, lastTrans_, /*deepStop=*/true))) return false;

    // ★★★ THE CHANNEL FILTER IS NOT THE WHOLE WIDTH. Each mode has its own thing derived from
    //     bwHz_, and leaving it stale is worse than the rebuild: SSB's Weaver sub-carrier sits at
    //     bw/2, so a stale one puts the sideband in the wrong place and the image comes back;
    //     NFM's discriminator gain scales the audio, so a stale one is a level error. If either
    //     refuses, say so and let the caller rebuild — the channel filter above has already
    //     moved, and a rebuild is what puts the whole chain back in agreement.
    if (ssbLike) {
        if (!ssb_) return false;
        // ★ V12 auto bandwidth: the listener's width is its ceiling — ★★★ b101 or AUTO's open one, the listener's top its base
        if (apb_) { apb_->setUserHi(chainW); apb_->setBase(chainW > bwHz_ ? bwHz_ : 0.0); }
        return ssb_->retune(mode_ == Mode::SSB_LSB ? SsbDemod::Side::LSB : SsbDemod::Side::USB,
                            chainW);
    }
    if (mode_ == Mode::NFM) {
        if (!fm_) return false;
        fm_->setGain((float)(chFs_ / (2.0 * M_PI * std::max(1.0, bwHz_ * 0.5))));
    }
    // ★ V12 the AM family: the listener's width is auto bandwidth's ceiling — it moves with the drag
    if (isAmFamily(mode_)) {
        if (!sync_) return false;
        sync_->setUserEdge(audioEdgeHz(mode_, bwHz_));
        if (syncP_) syncP_->setUserEdge(audioEdgeHz(mode_, bwHz_));   // ★★ b102 the side pair
    }
    return true;
}

void RxPipeline::rebuildAudio() {
    hetRetune_.store(true, std::memory_order_relaxed);   // ★★ b101 a new chain (mode / width): the whistle notch starts afresh
    mainsRetune_.store(true, std::memory_order_relaxed); // ★★ b101 …and ELECTRIC NOTCH (another station, another hum)
    // Channel decimation: bring the IQ down to a manageable channel rate that
    // comfortably holds the demod bandwidth, then resample to exactly outRate.
    // 1.5x covers the RF channel while keeping the per-sample MPX/PLL/RDS work as
    // cheap as possible. Narrow modes are unaffected (floored by outRate).
    //
    // WFM needs a floor of its own: the MPX runs to 57 kHz (RDS) + sidebands, so
    // the channel must hold ~120 kHz of Nyquist regardless of how narrow the user
    // sets the RF bandwidth — otherwise RDS folds and stereo dies.
    //
    // This used to be bwHz*3, which cost 2-7x more CPU for no benefit. Worst at
    // LOW sample rates: at 1.024 MSPS the target (540 kHz) exceeded fs/2, so
    // floor(fs/target) came out as 1 — no decimation at all, and the entire MPX
    // chain ran at the full 1.024 MSPS. That is why lowering the sample rate made
    // WFM *more* expensive instead of less.
    // The channel rate does NOT have to be the audio rate. It used to be floored at
    // outRate_ (48 kHz) — but a 2.8 kHz SSB signal does not need a 48 kHz channel, and
    // that floor was the single most expensive line in the engine.
    //
    // Why: SsbDemod's Weaver filters use a deliberately SHARP ~80 Hz transition to
    // reject the wrong sideband, and tap count is 3.3/(transition/fs). At 48 kHz that
    // is ~2000 taps — TWICE (I and Q). Filter cost then scales with fs SQUARED: more
    // taps AND more samples through them. Dropping the channel to 12 kHz cuts it ~16x.
    // The demodulated audio (<=3 kHz) is resampled up to 48 kHz afterwards as always,
    // so nothing about the output changes.
    //
    // 12 kHz floor: enough for the widest narrow mode's audio plus filter transition
    // room, and enough for CW's beat note. 3x bandwidth keeps AM/NFM comfortable.
    // ★★★ THE CHAIN IS BUILT FOR A BAND so a width change inside it costs nothing — see
    //     chainBand(). AM, SSB/CW and NFM all take this path; each has its own follow-up work
    //     inside applySmoothBandwidth() (SSB's Weaver pair, NFM's demod gain), and WFM is
    //     excluded because AdaptiveIf already does this job better for it.
    /* ★★★ b101 AM-FAMILY AUTO BUILDS ITS OWN CHANNEL. AUTO chooses the width (2.5…9 kHz a side), so the channel must hold
     *  its widest choice AND show the measurement a neighbour 9/10 kHz away: ±10 kHz (ECSS, one-sided: ±6.5 kHz), the
     *  cut itself being SyncAm's. Sized at 2.6× that edge, not the band-top rule below — the Hilbert's cost goes as the
     *  channel rate squared, and 2.6× holds ±10 kHz under the selectivity filter's 0.45 cap. */
    amAutoChain_ = isAmFamily(mode_) && amAutoBw_.load(std::memory_order_relaxed);
    const double autoEdge = isEcss(mode_) ? kEcssAutoChanHz : kAmAutoChanHz;
    const double ssbW = ssbChainBw_();   // ★★★ b101 = bwHz_ except SSB AUTO opened past it (setAutoPassbandOpen)
    const double bwBuild = amAutoChain_ ? audioEdgeWidth(mode_, autoEdge) : ssbW;
    smoothBw_ = amAutoChain_ ? false : chainBand(mode_, ssbW, chainBwLo_, chainBwHi_);
    if (!smoothBw_) { chainBwLo_ = chainBwHi_ = 0.0; }
    const double chainBw = smoothBw_ ? chainBwHi_ : bwBuild;
    double targetCh = std::max(chainBw * 3.0, 12000.0);
    /* ★★ V12 THE SYNCHRONOUS AM FAMILY RUNS ITS CHANNEL AT 2x, NOT 3x (2026-10-31, measured on the Pi 2's build under
     *  qemu). Its sideband split is a Hilbert FIR whose length is set by its LOWEST audio frequency (~150 Hz), so its
     *  cost goes as the channel rate SQUARED: SAM-U at a 48 kHz channel was +68 M instructions/s over AM — about 10 %
     *  of a Pi 2 core for one listener. Twice the band top still holds the whole channel (the selectivity filter caps
     *  at 0.45 of the rate) and the audio is resampled to 48 kHz afterwards as always. Envelope AM keeps 3x: its
     *  shipping behaviour is not touched. */
    if (isAmFamily(mode_) && mode_ != Mode::AM) targetCh = std::max(chainBw * 2.0, 12000.0);
    if (amAutoChain_) targetCh = std::max(autoEdge * 2.6, 12000.0);
    // WFM is the exception: its MPX runs to 57 kHz (RDS) + sidebands, so it needs a
    // real channel regardless of the RF bandwidth the user picked.
    // ★★★ FM-DX NO LONGER WIDENS THE CHANNEL — the premise was wrong, and measurement killed
    // it. See the chHalf note below: widening recovers subcarrier AMPLITUDE and destroys
    // subcarrier SNR, which is the thing that actually decodes.
    // ★★★ FROM THE BAND TOP, LIKE EVERY OTHER MODE — chainBw, not bwHz_. This read bwHz_, so a
    //     WFM chain was sized for the width it was BUILT at and then dragged across the band: built
    //     at ±55 kHz (band [100k, 200k]) the channel came out at 146 kHz, and dragging back out to
    //     ±100 kHz kept it — the selectivity filter's cutoff is capped at 0.45 of the channel rate,
    //     so the listener asked for ±100 kHz and got ±66 kHz, clipping the deviation peaks and the
    //     RDS sidebands, until something forced a rebuild. Found by test-passband-cost's audit
    //     (2026-09-29); pinned by its "dragged builds what a fresh build builds" rule.
    if (mode_ == Mode::WFM) targetCh = std::max(chainBw * 1.5, 150000.0);
    // ★ A floor on the channel rate (DRM's 24 kHz). ★★ V12: raw IQ out no longer comes here — it has its own tap
    //   (setRawIqRate) off the baseband, and the listener's channel is never widened for it.
    { const double f = iqMinRate_.load(std::memory_order_relaxed); if (f > 0.0) targetCh = std::max(targetCh, f); }
    // ★★ V12 beta92 THE DECODER'S WIDE TAP (setDecoderTap): the channel must hold ±decHalf with room for its own filter's
    //    skirt — the planner lands between target/1.2 and 1.5·target, so 3.3× gives ≥ 2.75× the half-width.
    const double decHalf = decTapHz_.load(std::memory_order_relaxed);
    const bool decFlat = decTapFlat_.load(std::memory_order_relaxed);
    // ★★★ b101 the HF data tap (flat): 3 × its half-width — under SSB's 12 kHz floor at ±3.2 kHz, so no wider chain
    if (decHalf > 0.0) targetCh = std::max(targetCh, decHalf * (decFlat ? 3.0 : 3.3));
    chDecim_ = std::max(1, (int)std::floor(sampleRate_ / targetCh));
    chFs_    = sampleRate_ / chDecim_;

    // ── Channel low-pass: a CASCADE, not one long filter ──────────────────────
    //
    // Tap count goes as 3.3/transition (designLowpass), and transition is normalised
    // to the rate the filter RUNS AT. So the same real-world filter costs ~25x more
    // taps at 2.4 MSPS than at 96 kHz. Decimating by 50 in ONE step therefore forced
    // a ~750-tap filter at the full input rate — 36M complex MACs/sec, which was
    // most of a core on a Pi 3 and a big slice of one on a budget phone.
    //
    // Instead, factor the decimation (50 -> 5x5x2) and give the early stages only
    // the job they actually have: stop anything folding INTO the final channel. That
    // is a hugely relaxed spec, so they cost ~9-17 taps each even though they run at
    // the high rates. The narrow, expensive, selectivity-defining filter then runs
    // LAST, at the lowest rate, where its taps are cheap.
    //
    // Same filter shape out, ~3x less work. Measured (tools/pi-bench, one user):
    //   SSB @ 2.4 MSPS   4.4% -> 1.6% of a core     AM   1.8% -> 0.9%
    // Channel half-width. For AM/FM the signal straddles the carrier, so it is bw/2.
    // For SSB and CW it is NOT: the wanted sideband runs from the carrier out to the
    // FULL bandwidth on one side (that is the premise SsbDemod's Weaver mixer is built
    // on — it down-mixes by bw/2 to centre a sideband that spans 0..bw). Using bw/2
    // here cut the sideband in half: for a 2.8 kHz SSB channel the filter closed at
    // 1.4 kHz and took the consonants with it.
    //
    // This was masked for years: the old single-stage filter had a ~10.6 kHz transition
    // and sloppily leaked 1.4-2.8 kHz back through. Tightening the filter did its job
    // properly and made the missing top half of the voice audible — measured against
    // an UberSDR recording of the same signal, we were 37 dB down over 2.0-2.7 kHz.
    // ★ V12 ECSS is one-sided like SSB: its width is the sideband's, so the channel holds ±bw (the carrier at 0)
    const bool ssbLike = (mode_ == Mode::SSB_USB || mode_ == Mode::SSB_LSB ||
                          mode_ == Mode::CW || isEcss(mode_));
    // ★★★ bw/2, AND THE ATTEMPT TO WIDEN IT IS RECORDED HERE SO IT IS NOT REPEATED.
    //
    // The observation that started it is real: at bw/2 the recovered RDS subcarrier is 1.86 dB
    // down while the pilot is untouched, because the filter clips the outer FM sidebands and
    // that takes the TOP of the MPX. It is why our RDS deviation reads low against a Pira
    // analyser (HansVanEijsden's six stations, 2026-07-27).
    //
    // ★★ THE FIX WAS WRONG BECAUSE THE MEASUREMENT WAS OF THE WRONG QUANTITY. Widening was
    // justified by RDS AMPLITUDE recovered. What decides whether RDS decodes is subcarrier
    // SNR, and FM's noise triangle puts noise power up as the SQUARE of baseband frequency —
    // so a wider IF dumps disproportionately more noise at exactly 57 kHz. Numerator measured,
    // denominator ignored.
    //
    // Measured properly (tools/wfm_mpx_loss.cpp, RDS SNR column):
    //                        2.4 MSPS        768 kHz (Airspy HF+)
    //     bw/2               +32.9 dB        +36.5 dB
    //     0.60 (was FM-DX)   +33.1 dB        +26.5 dB   <-- TEN dB worse
    //
    // ★ It looked harmless on a dongle, which is why simulation passed it. On a narrow-band
    // radio it is a catastrophe, and Stuart found it in one A/B on a strong local: constellation
    // scatter 16% -> 39%, block sync lost entirely, on a station WFM decodes instantly.
    // ★★ SO THE CHANNEL FILTER COSTS US READOUT ACCURACY, NOT DECODE MARGIN. An earlier version
    // of this comment claimed we were "RECEIVING RDS weak and losing decode margin" — that was
    // inferred from the amplitude figure and is not true. Do not re-derive it.
    const double chHalf = std::max(1.0, ssbLike ? bwBuild : bwBuild * 0.5);
    // The absolute transition width the old single-stage design worked out to. Keep it
    // identical so the audible filter shape does not change.
    double transHz = std::max(chHalf * 0.5, chFs_ * 0.25 - chHalf);   // re-derived below for the chosen channel rate

    decs_.clear();
    std::vector<int> stages;
    /* ★★★ THE DECIMATION IS CHOSEN BY COST, NOT BY floor(fs / target) (2026-09-16).
     *
     *  Each stage costs roughly (its output rate × its taps), and the last stage — the deep
     *  stopband channel filter, whose length is set by the transition at ITS input rate — is
     *  most of it. floor(fs/target) is blind to that: WFM at 1.024 MS/s got chDecim 3, ONE stage
     *  of 227 taps at the full rate (77 M MACs/s), where decimating by 4 gives [2, 2] with the
     *  113-tap deep filter at 512 kHz (35 M); NFM at 250 kS/s got a prime 5 (688 taps at the
     *  input rate, 34 M) where 8 gives [4, 2] (6.5 M). "Lowering the sample rate made WFM MORE
     *  expensive" — the note above — was this.
     *
     *  So every decimation between fs/(1.5·target) and 1.2·fs/target is planned with the SAME
     *  formulas the build loop uses, costed, and the cheapest taken (ties to the larger, i.e.
     *  the lower channel rate). The channel therefore lands between target/1.2 and 1.5·target —
     *  never below 2.5× the mode's band. Each stage's own spec is unchanged, so the channel
     *  filter out has the same shape; the adjacent-channel and passband tests pin the rejection.
     *
     *  ★★ The plan for a given decimation: the LAST stage is the smallest prime factor (it must
     *     run at the lowest rate and decimate by the least); the anti-alias stages before it are
     *     the other factors, 2s paired into 4s (one 20-tap stage at the input rate beats two
     *     10-tap ones — "4 then 2", measured 2026-09-14), largest first. Prime factors are
     *     otherwise the wrong tool — 64 as six stages of 2 drags the expensive high-rate samples
     *     through stage after stage (measured: NFM 40 % dearer than doing nothing). */
    const auto planFor = [&](int d, std::vector<int>& st, double& cost, double& trans_out) {
        st.clear();
        std::vector<int> primes;
        { int r = d; for (int q = 2; q * q <= r; ++q) while (r % q == 0) { primes.push_back(q); r /= q; } if (r > 1) primes.push_back(r); }
        if (primes.empty()) primes.push_back(1);
        std::sort(primes.begin(), primes.end());
        const int lastStage = primes.front();
        primes.erase(primes.begin());
        int twos = 0;
        for (int q : primes) { if (q == 2) ++twos; else st.push_back(q); }
        for (; twos >= 2; twos -= 2) st.push_back(4);
        if (twos) st.push_back(2);
        std::sort(st.begin(), st.end(), [](int x, int y) { return x > y; });
        st.push_back(lastStage);
        // cost, with the build loop's own spec
        const double chFsC = sampleRate_ / d;
        trans_out = std::max(chHalf * 0.5, chFsC * 0.25 - chHalf);
        cost = 0.0;
        double fsC = sampleRate_;
        for (size_t i = 0; i < st.size(); ++i) {
            const int D = st[i];
            const double fsOut = fsC / D;
            const bool last = (i + 1 == st.size());
            double cutoff, trans;
            if (last) {
                cutoff = std::min(0.45 / D, chHalf / fsC);
                trans  = std::max(cutoff * 0.5, trans_out / fsC);
                if (smoothBw_) { const double chHalfLo = ssbLike ? chainBwLo_ : chainBwLo_ * 0.5; trans = (chHalfLo * 0.5) / fsC; }
            } else {
                const double protC = mode_ == Mode::WFM ? chHalf * kWfmMeterHalfX : chHalf;   // ★ b101: as the build loop
                cutoff = protC / fsC;
                trans  = std::max((fsOut - protC) / fsC - cutoff, cutoff * 0.5);
            }
            trans = std::max(trans, 1e-3);
            int n = (int)std::ceil((last ? 5.5 : 3.3) / std::max(trans, 1e-4));
            if ((n & 1) == 0) ++n;
            if (n < 9) n = 9;
            cost += (double)n * fsOut;
            fsC = fsOut;
        }
    };
    {
        const int dFloor = chDecim_;
        const int dLo = std::max(1, (int)std::ceil(sampleRate_ / (1.5 * targetCh)));
        const int dHi = std::max(dFloor, (int)std::floor(1.2 * sampleRate_ / targetCh));
        double bestCost = -1.0, bestTrans = transHz;
        std::vector<int> st;
        for (int d = dLo; d <= dHi; ++d) {
            double c, t;
            planFor(d, st, c, t);
            if (bestCost < 0.0 || c < bestCost * 0.999 || (c <= bestCost * 1.001 && d > chDecim_)) {
                bestCost = c; chDecim_ = d; stages = st; bestTrans = t;
            }
        }
        chFs_   = sampleRate_ / chDecim_;
        transHz = bestTrans;
    }
    // ★★★ b101 A CHANNEL-INPUT TWIN (setChannelInput): the input IS the parent's channel — no cascade, no second filter.
    if (channelInput_) { stages.clear(); chDecim_ = 1; chFs_ = sampleRate_; lastFs_ = sampleRate_; lastDecim_ = 1; decTap_.reset(); }

    double fs = sampleRate_;
    for (size_t i = 0; i < stages.size(); ++i) {
        const int D = stages[i];
        const double fsOut = fs / D;
        const bool last = (i + 1 == stages.size());

        double cutoff, trans;
        if (last) {
            // The real channel filter: defines selectivity. Cheap here because fs is low.
            cutoff = std::min(0.45 / D, chHalf / fs);
            trans  = std::max(cutoff * 0.5, transHz / fs);
            if (smoothBw_) {
                // ★★★ FIX THE TRANSITION ACROSS THE BAND, BECAUSE THE TAP COUNT IS THE CONTRACT.
                //     designLowpass takes its length from the transition alone (3.3 or 5.5 over
                //     it), so a transition that tracks the cutoff gives a different length at
                //     every width — and a different length cannot be swapped into a running
                //     filter. Designing for the NARROWEST width in the band fixes the length and
                //     is the safe direction: every wider width in the band then gets a filter
                //     that is, if anything, sharper than it strictly needed.
                // The band bottom expressed the SAME way chHalf is — full width for SSB/CW,
                // half for AM/FM — or the length would be designed for the wrong filter.
                const double chHalfLo = ssbLike ? chainBwLo_ : chainBwLo_ * 0.5;
                trans = (chHalfLo * 0.5) / fs;
            }
            // Remembered so applySmoothBandwidth() can redesign against exactly this geometry.
            lastFs_ = fs; lastDecim_ = D; lastTrans_ = std::max(trans, 1e-3);
        } else {
            // Anti-alias only: protect the final channel from what folds at fsOut.
            // Everything between chHalf and (fsOut - chHalf) is allowed to be ugly —
            // a later stage will remove it — so the transition is enormous and the
            // filter is tiny.
            // ★★ beta92: with a decoder tap on, they protect ITS band too (±decHalf, wider than an NFM listener's) —
            //    still the relaxed spec, a few taps more, and only while the tap runs.
            /* ★★ b101 WFM: the anti-alias stages keep ±1.4 x the half-width FLAT, not ±1 x at -6 dB. The multipath meter
             *  reads this stage's output (wideMp_), and a skirt at ±100 kHz puts a strong station's own deviation peaks
             *  into its envelope — the false "multipath" the meter exists to tell apart from the real thing. The
             *  channel filter after this is unchanged, so what the listener hears is unchanged. */
            const double prot = std::max(mode_ == Mode::WFM ? chHalf * kWfmMeterHalfX : chHalf, decHalf);
            cutoff = prot / fs;
            trans  = std::max((fsOut - prot) / fs - cutoff, cutoff * 0.5);
        }
        if (last) {
            // ★★ beta92 the decoder's own last stage, beside the listener's: the same decimation from the same input, cut
            //    to ±decHalf (deep stopband; whatever folds lands outside ±decHalf).
            decTap_.reset();
            if (decHalf > 0.0 && decFlat) {
                // ★★★ b101 FLAT to ±decHalf, stopped from fsOut − decHalf (what folds lands outside ±decHalf): the cut
                //     halfway, the whole gap between as its transition. Blackman, ~74 dB, as the listener's own last stage.
                const double gap = std::max(fsOut - 2.0 * decHalf, 0.1 * decHalf);
                const double dc = std::min(0.5 / D, (decHalf + 0.5 * gap) / fs);
                decTap_ = std::make_unique<FirDecimator>(designLowpass(dc, std::max(gap / fs, 1e-3), /*deepStop=*/true), D);
            } else if (decHalf > 0.0) {
                const double dc = std::min(0.45 / D, decHalf / fs);
                const double dt = std::max(fsOut - 2.0 * decHalf, 0.25 * decHalf) / fs;
                decTap_ = std::make_unique<FirDecimator>(designLowpass(dc, std::max(dt, 1e-3), /*deepStop=*/true), D);
            }
        }
        // DEEP STOPBAND on the last stage. Whatever it fails to attenuate folds
        // straight into the audio and can never be removed afterwards — and the
        // fold lands at (channel rate +/- passband), which for a 12 kHz channel is
        // only ~10 kHz off tune. On a crowded band that neighbour can be 60 dB
        // louder than the signal you are trying to hear, and Hamming's ~53 dB is
        // not enough. Blackman's ~74 dB is, and the extra taps are nearly free at
        // the slowest rate in the chain. THIS IS THE ADJACENT-CHANNEL REJECTION —
        // see test_demod's alias-rejection case before touching it.
        decs_.push_back(std::make_unique<FirDecimator>(
            designLowpass(cutoff, std::max(trans, 1e-3), /*deepStop=*/last), D));
        fs = fsOut;
    }

    /* ★ VIBE_DSP_PLAN=1 prints the chain the planner built — stage decimations and tap counts,
     *  the channel rate — so a cost can be read off instead of guessed (2026-09-16). */
    if (std::getenv("VIBE_DSP_PLAN")) {
        std::fprintf(stderr, "[vibedsp] fs=%.0f mode=%d bw=%.0f target=%.0f chDecim=%d chFs=%.1f stages:",
                     sampleRate_, (int)mode_, bwHz_, targetCh, chDecim_, chFs_);
        for (size_t i = 0; i < stages.size(); ++i) std::fprintf(stderr, " /%d(%d taps)", stages[i], decs_[i]->taps());
        std::fprintf(stderr, "\n");
    }
    nco_.setFreq(offsetHz_ / sampleRate_);   // tune the channel to baseband

    // Construct the demod for the active mode. FM gain maps radians/sample to a
    // unit-ish audio level at the channel rate.
    am_.reset(); fm_.reset(); ssb_.reset(); sync_.reset(); audioLpf_.reset(); lmrLpf_.reset(); apb_.reset();
    syncP_.reset(); resampPL_.reset(); resampPR_.reset(); binPairActive_ = false; pairN_ = 0;   // ★★ b102 the side pair
    binCoh_.reset(); binCohP_.reset();   // ★★ b102 the Binaural AM coherence hiss filter: built below only for a binaural chain
    // ★ Was the audio AGC already running and converged? If so its envelope is still a
    // good estimate of the signal we are listening to, and wiping it costs a full
    // re-acquisition (gain 1.0, then a 400 ms climb) — audible as a hard attenuation.
    // Only re-acquire when arriving from a mode that had NO audio AGC, where env_ is
    // genuinely stale. A bandwidth change inside AM/SSB is not a new signal.
    // env_ is a level, not a rate, so it stays valid across a configure() to a new chFs_.
    const bool hadAgc = useAgc_;
    useDeemph_ = false; stereo_ = false; useAgc_ = false; binAmActive_ = false;
    audioGainDb_.store(0.0f, std::memory_order_relaxed); carrierDb_.store(NAN, std::memory_order_relaxed);   // NR readouts
    // Only WFM decimates inside its audio filters; every other mode's post-chain
    // runs at the channel rate, which is already as low as that mode needs.
    audioDecim_ = 1; audFs_ = chFs_;
    /* ★★★ b101 THE CHANNEL BLANKER, CONFIGURED FOR EVERY MODE. It was configured only inside the WFM case, so the
     *  audio-menu NOISE BLANKER (nbxOn_, every mode but WFM — added 2026-09-10) did NOTHING on a pipeline that had never
     *  been on WFM: ImpulseBlanker::process returns at once while its rate is 0 (found 2026-12-03 measuring the NB twin —
     *  0.0 % blanked, the output bit-identical with it on). And one that HAD been on WFM blanked with WFM's channel rate
     *  in its time constants. Same parameters as WFM always had: 20 ms average, 4×, runs up to 8 samples. */
    nb_.configure(chFs_, 0.020, 4.0f, 8.0 / std::max(1.0, chFs_)); nbRate_ = 0.0f;
    useFmDc_ = false;   // FM-only; must not survive a switch to AM/SSB
    switch (mode_) {
        /* ★★ V12 THE AM FAMILY IS ONE DETECTOR (SyncAm). Plain AM with auto bandwidth off is AmDemod inside it,
         *  sample for sample; everything else starts from the carrier PLL. The synchronous modes arrive levelled
         *  against the carrier, so the AGC behind them is held to 12 dB of lift (see Agc::setMaxGain). */
        case Mode::AM: case Mode::SAM: case Mode::SAM_U: case Mode::SAM_L:
        case Mode::ECSS_U: case Mode::ECSS_L: case Mode::AM_STEREO: case Mode::DSB:
            sync_ = std::make_unique<SyncAm>();
            // ★★ b101 BINAURAL AM: the two-sided coherent detector whatever the AM-family mode (see setBinauralAm)
            // ★★★ b103 never in a ONE-SIDED mode (SAM-U/L, ECSS-U/L): Binaural is both sidebands, and would undo the choice of one
            binAmActive_ = mode_ != Mode::AM_STEREO && !isEcss(mode_) && mode_ != Mode::SAM_U && mode_ != Mode::SAM_L
                           && binAm_.load(std::memory_order_relaxed);
            sync_->setBinaural(binAmActive_);   // ★ before setAutoRange: its first applyWide_ designs the per-ear cuts
            sync_->configure(binAmActive_ ? SyncAm::Det::SAM : syncDet(mode_), chFs_, audioEdgeHz(mode_, bwBuild));
            sync_->setAutoBw(amAutoBw_.load(std::memory_order_relaxed));
            if (amAutoChain_)   // ★ b101 AUTO picks the width, starting from the listener's own
                sync_->setAutoRange(kAmAutoMinHz, isEcss(mode_) ? kEcssAutoMaxHz : kAmAutoMaxHz, audioEdgeHz(mode_, bwHz_));
            useAgc_ = true; agc_.configure(chFs_);
            agc_.setMaxGain(sync_->carrierLevelled() && !(amBench_ & 1) ? 4.0f : 256.0f);
            if (amBench_ & 2) sync_->setCarrierLevel(false);
            if (amBench_ & 4) sync_->setSafetyNet(false);
            if (!hadAgc) agc_.reset();
            agc_.guard();
            if (mode_ == Mode::AM_STEREO || binAmActive_) {
                resampR_ = std::make_unique<RationalResampler>(audFs_, outRate_, RationalResampler::ExactRate{});
                lastAmStereo_ = false;
            }
            if (binAmActive_) binCoh_ = makeBinCoh_(outRate_);   // ★★ b102 PART OF Binaural AM — never any other chain
            lev_.newStation();   // ★★ b102 a rebuilt chain (mode, width, Binaural) may sit at another level: re-learn, fast
            /* ★★ b102 THE BINAURAL PAIR AS A SIDE OUTPUT (setBinauralPair): a second detector built exactly as Binaural AM
             *  builds the first (above), its own linked AGC and resamplers. The mono above is untouched. */
            binPairActive_ = mode_ != Mode::AM_STEREO && !isEcss(mode_) && mode_ != Mode::SAM_U && mode_ != Mode::SAM_L   // ★★★ b103 two-sided only
                             && !binAmActive_ && binPair_.load(std::memory_order_relaxed);
            if (binPairActive_) {
                syncP_ = std::make_unique<SyncAm>();
                syncP_->setBinaural(true);
                syncP_->configure(SyncAm::Det::SAM, chFs_, audioEdgeHz(mode_, bwBuild));
                syncP_->setAutoBw(amAutoBw_.load(std::memory_order_relaxed));
                if (amAutoChain_)
                    syncP_->setAutoRange(kAmAutoMinHz, isEcss(mode_) ? kEcssAutoMaxHz : kAmAutoMaxHz, audioEdgeHz(mode_, bwHz_));
                agcP_.configure(chFs_);
                agcP_.setMaxGain(syncP_->carrierLevelled() && !(amBench_ & 1) ? 4.0f : 256.0f);
                if (amBench_ & 2) syncP_->setCarrierLevel(false);
                if (amBench_ & 4) syncP_->setSafetyNet(false);
                agcP_.reset();
                resampPL_ = std::make_unique<RationalResampler>(audFs_, outRate_, RationalResampler::ExactRate{});
                resampPR_ = std::make_unique<RationalResampler>(audFs_, outRate_, RationalResampler::ExactRate{});
                if (hetP_) hetP_->reset();
                if (mainsP_) mainsP_->reset();
                hissP_.reset();
                binCohP_ = makeBinCoh_(outRate_);   // ★★ b102 …and of the side pair
                levP_.newStation();
            }
            break;
        case Mode::SSB_USB: case Mode::SSB_LSB:
        case Mode::CW:
            agc_.setMaxGain(256.0f);
            ssb_ = std::make_unique<SsbDemod>();
            ssb_->configure(mode_ == Mode::SSB_LSB ? SsbDemod::Side::LSB : SsbDemod::Side::USB,
                            ssbW, chFs_, smoothBw_ ? chainBwLo_ : 0.0);
            /* ★★ V12 auto bandwidth for SSB and CW (AutoPassband): built here, run before the AGC while it is on.
             *  The demodulated audio runs 0..bw (0 Hz = the dial / zero beat), the CW tone at bw/2. */
            apb_ = std::make_unique<AutoPassband>();
            apb_->configure(mode_ == Mode::CW ? AutoPassband::Kind::CW : AutoPassband::Kind::SSB, chFs_, ssbW);
            if (ssbW > bwHz_) apb_->setBase(bwHz_);   // ★★★ b101 opened: the listener's top is where AUTO starts
            apbWasOn_ = false;
            useAgc_ = true; agc_.configure(chFs_);
            if (!hadAgc) agc_.reset();
            agc_.guard(); break;
        case Mode::NFM:
            fm_ = std::make_unique<FmDemod>((float)(chFs_ / (2.0 * M_PI * std::max(1.0, bwHz_ * 0.5))));
            fmDc_.configure(chFs_); useFmDc_ = true;
            if (deempTau_.load() > 0.0) { deemph_.configure(deempTau_.load(), chFs_); deemph_.reset(); useDeemph_ = true; }
            break;
        case Mode::WFM: {
            // Wideband FM. Discriminator -> MPX. Mono path = 15 kHz L+R LPF +
            // de-emphasis. Stereo path adds a 19 kHz pilot PLL, 38 kHz coherent
            // L-R recovery, a second 15 kHz LPF, and per-channel de-emphasis.
            fm_ = std::make_unique<FmDemod>((float)(chFs_ / (2.0 * M_PI * 75000.0)));
            fmDc_.configure(chFs_); useFmDc_ = true;
            // ── DECIMATE INSIDE THE 15 kHz FILTERS ────────────────────────────
            // These two FIRs were the single most expensive thing in WFM: ~176
            // taps each, computed for every one of the ~320k channel samples a
            // second, to produce audio that is only 15 kHz wide. A FIR that
            // decimates only evaluates the outputs it keeps, so dropping to an
            // ~80 kHz audio rate here costs a quarter of the MACs for exactly the
            // same filter shape — and de-emphasis, the stereo matrix and the
            // resampler all then run at a quarter of the rate too.
            //
            // The catch is folding: after decimation everything above audFs/2
            // aliases in, and the MPX above 15 kHz is FULL of things we must not
            // hear (19 kHz pilot, the 23-53 kHz L-R subcarrier, RDS at 57 kHz).
            // So (a) keep the audio rate high enough that the pilot never folds,
            // and (b) give these filters the DEEP (Blackman, ~74 dB) stopband —
            // whatever leaks through folds into the audio permanently. The
            // pilot-rejection and stereo-separation cases in test_pipeline guard
            // both; check them before changing the 64 kHz floor.
            // Take the LARGEST decimation that keeps the audio rate above 64 kHz —
            // comfortably above twice the 15 kHz audio, and high enough that the
            // 19 kHz pilot can never fold back down into it. Prefer a factor that
            // divides the channel rate exactly: a non-integer audio rate leaves the
            // resampler with a coprime L/M and a polyphase tap table megabytes wide,
            // which costs more in cache misses than the decimation saves. Where no
            // exact factor exists, the largest one still wins — it shrinks M, and
            // therefore that table, by the same factor.
            const int maxDec = std::max(1, (int)std::floor(chFs_ / 64000.0));
            const long long chI = std::llround(chFs_);
            audioDecim_ = maxDec;
            for (int d = maxDec; d >= 2; --d) if (chI % d == 0) { audioDecim_ = d; break; }
            audFs_ = chFs_ / audioDecim_;

            const double tau = deempTau_.load();   // 0=off / 50us EU/UK / 75us US
            useDeemph_ = (tau > 0.0);
            if (useDeemph_) { deemph_.configure(tau, audFs_); deemph_.reset();
                              deemphR_.configure(tau, audFs_); deemphR_.reset(); }
            // ★ Two stages when the decimation is even — see RealFir2. The half-band stage only
            //   has to protect 15 kHz from what folds at chFs/2, so its transition is enormous
            //   and it is 9 taps; the deep 15 kHz design then runs at half the rate.
            auto makeAudioLpf = [&]() {
                if (audioDecim_ >= 2 && (audioDecim_ % 2) == 0) {
                    const double preCut = 15000.0 / chFs_;
                    const double preTrans = std::max((chFs_ * 0.5 - 15000.0) / chFs_ - preCut, preCut * 0.5);
                    const double cut2 = 15000.0 / (chFs_ * 0.5);
                    return std::make_unique<RealFir2>(
                        std::make_unique<RealFir>(designLowpass(preCut, preTrans, /*deepStop=*/false), 2),
                        std::make_unique<RealFir>(designLowpass(cut2, cut2 * 0.4, /*deepStop=*/true), audioDecim_ / 2));
                }
                const double cut = 15000.0 / chFs_;
                return std::make_unique<RealFir2>(nullptr,
                        std::make_unique<RealFir>(designLowpass(cut, cut * 0.4, /*deepStop=*/true), audioDecim_));
            };
            audioLpf_ = makeAudioLpf();
            lmrLpf_   = makeAudioLpf();
            pll_.configure(19000.0, chFs_); pll_.reset();
            stereoBlend_ = 0.0f;               // new tune starts mono, blends up
            // ★ The noise meter reads the MPX at the CHANNEL rate (where 17 kHz still exists),
            //   not the audio rate. Starting wide open matters: a new station must be given the
            //   benefit of the doubt and narrowed if it earns it, not opened up from mono —
            //   which would be audible as a swell on every retune.
            // ★★★ b101: these meters read per WINDOW OF TIME (kMeterWindowSec, an RTL's 32 ms call), not per call — an
            //     RSP's call is one USB packet, and per call they read high on it (MultipathMeter::process).
            mpxNoise_.configure(chFs_, 17000.0, kMeterWindowSec);
            fmGapRestart_.store(true, std::memory_order_relaxed);   // ★★★ 12-11 and WFM's channel SNR with it
            fmHi_.configure(chFs_); fmHiCal_ = fmHi_.f2Cal(mpxNoise_);   // ★★★ 12-11 …and its upper gap (MpxUpperGap)
            // ★ b101: on the last stage's INPUT (lastFs_), not the channel — see wideMp_
            wideMpFs_ = lastFs_ > 0.0 ? lastFs_ : sampleRate_;
            wideMp_.configure(wideMpFs_, kMeterWindowSec);
            wideMpDepth_.store(0.0f, std::memory_order_relaxed); wideMpOk_.store(true, std::memory_order_relaxed);
            wideGuardLeft_ = 0;
            adaptIf_.configure(chFs_); adaptIf_.setBandwidth(ifBwHz_);
            // ★ the blanker is configured for EVERY mode now — above the switch (b101)
            /* ★ The deviation peak-hold's tune-in guard ("THE DEVIATION PEAK-HOLD MUST NOT COUNT THE
             *  TUNE-IN TRANSIENT") moved with the meter to MpxMeasure: it restarts on every retune,
             *  which is what measGen_ (bumped at the end of this function) tells it. */
            ceq_.configure(9); ceqOut_.configure(chFs_, kMeterWindowSec);
            ceqEngaged_ = false; ceqDwellSec_ = 0.0f; ceqEffort_ = 0.0f;
            shadowIf_.configure(chFs_); shadowIf_.setBandwidth(shadowBwHz_);
            shadowFm_.reset();
            shadowNoise_.configure(chFs_, 17000.0, kMeterWindowSec);
            shadowPilot_.configure(chFs_, 19000.0, kMeterWindowSec);
            widePilot_.configure(chFs_, 19000.0, kMeterWindowSec);
            // ★ Same rule on a rebuild: a rate or mode change is not a reason to keep a narrowing
            //   the new configuration has not earned.
            ifBwReq_.store(0.0, std::memory_order_relaxed);
            ifGainDb_ = 0.0f; shadowOn_ = false; shadowRunSec_ = 0.0f; shadowIdleSec_ = 0.0f; shadowIdleNeed_ = 0.0f;
            ifWarm_ = 0; ifDwell_ = 0;
            lmrHiCutHz_ = 15000.0f; lmrHiCutY_ = 0.0f; blendSnrDb_ = 99.0f;
            imsBlendHz_ = 0.0f; imsWhy_ = 1;
            audioHiCutHz_ = 15000.0f; hiCutYL_ = hiCutYR_ = hiCutYM_ = 0.0f;
            // ★ The SAME exact rate as the left/mono resampler below, or L and R drift apart.
            resampR_ = std::make_unique<RationalResampler>(audFs_, outRate_, RationalResampler::ExactRate{});
            // ★ VIBE_WFM_MONO=1 takes the plain mono path (discriminator, low-pass, de-emphasis — no
            //   pilot PLL, no L-R, no noise meter): the cost figure for a Pi Zero W class box (2026-09-16).
            stereo_ = !std::getenv("VIBE_WFM_MONO"); lastStereo_ = false;

            // RDS: coherent 57 kHz demod -> parallel-phase data-link decoders.
            RdsDecoder::Callbacks rcb; rcb.ctx = this;
            rcb.ps = [](void* c, uint16_t pi, const char* ps) {
                auto* self = (RxPipeline*)c;
                if (self->cb_.rdsPs) self->cb_.rdsPs(self->cb_.ctx, pi, ps);
            };
            rcb.radiotext = [](void* c, const char* rt) {
                auto* self = (RxPipeline*)c;
                if (self->cb_.rdsText) self->cb_.rdsText(self->cb_.ctx, rt);
            };
            rcb.ecc = [](void* c, uint16_t, uint8_t ecc) {
                auto* self = (RxPipeline*)c;
                if (self->cb_.rdsEcc) self->cb_.rdsEcc(self->cb_.ctx, ecc);
            };
            rcb.pi = [](void* c, uint16_t pi) {
                auto* self = (RxPipeline*)c;
                if (self->cb_.rdsPi) self->cb_.rdsPi(self->cb_.ctx, pi);
            };
            rdsDemod_.configure(chFs_, rcb);
            /* ★ The listener's decoder no longer measures deviation, so it no longer needs the guard
             *  band (a second filter pair per sample) — see setRdsNoiseCorrection. */
            rdsDemod_.setNoiseCorrection(false);
            break;
        }
    }
    /* ★★★ THE EXACT AUDIO RATE, NOT IT ROUNDED (2026-10-07). audFs_ is sampleRate / decimation and is
     *  rarely a whole number — 3 MS/s / 296 = 10135.135 Hz (the Lenovo RSP1A in LSB), a per-listener
     *  31.25 kHz channel / 3 = 10416.667 Hz (the Pi 500 RSP1B in USB). llround() then the L ≤ 256
     *  approximation made those −31.9 and −33.9 ppm: every listener's stream ran SHORT, the playout
     *  buffer drained, and the audio stepped. Measured on the Lenovo, −31.7 ppm, to the predicted
     *  figure. See RationalResampler::ExactRate; test_resampler_rate pins every mode at every rate. */
    resamp_ = std::make_unique<RationalResampler>(audFs_, outRate_, RationalResampler::ExactRate{});

    baseBuf_.clear(); chBuf_.clear(); demodBuf_.clear(); audioBuf_.clear();
    dirty_ = false;
    ++rebuilds_;
    ++measGen_;                          // a new chain is a new measurement
}

void RxPipeline::feed(const cf32* iq, int n) {
    // ★ Every request below rebuilds or re-seeds state the demod worker owns. Let it finish the
    //   blocks it has first, so the code below stays single-threaded exactly as it was written.
    //   A retune is rare; one block of waiting for it is nothing.
    if (demodOn_ && (dirty_ || resetReq_.load(std::memory_order_relaxed)
                     || rdsResyncReq_.load(std::memory_order_relaxed)
                     || bwReq_.load(std::memory_order_relaxed)
                     || tuneReq_.load(std::memory_order_relaxed)))
        flushDemod_();
    // ★★ A GAP IN THE STREAM INVALIDATES EVERY RECURSIVE STATE. Honoured HERE because
    // this is the thread that owns them (see requestReset). The RDS decoder is the one
    // that mattered in the field: its timing hypotheses kept their scores across an
    // idle pause, so a stale one could out-score the correctly-aligned one for good.
    if (amAutoFresh_.exchange(false, std::memory_order_relaxed) && sync_ && sync_->autoWide()) {
        sync_->restartWidth(isEcss(mode_) ? audioEdgeHz(mode_, bwHz_) : 5000.0);
        if (syncP_ && syncP_->autoWide()) syncP_->restartWidth(isEcss(mode_) ? audioEdgeHz(mode_, bwHz_) : 5000.0);
    }
    if (resetReq_.exchange(false, std::memory_order_relaxed)) {
        rdsDemod_.reset();
        // ★ A FULL reset genuinely does want the loop rebuilt: a gap in the stream invalidates
        //   every recursive state, the PLL's included, and this path already rebuilds the audio
        //   chain around it. That is NOT true of the narrow resync below.
        pll_.configure(19000.0, chFs_);      // re-seed the pilot loop from scratch
        deemph_.reset();
        deemphR_.reset();
        dirty_ = true;                       // and rebuild the audio chain around them
    }
    // ★ Narrow resync: drop the previous station's RDS state, but leave the audio chain (and its
    //   AGC) alone. Ordered after the full reset above so the two do not fight.
    // ★★★ AND LEAVE THE PILOT LOCK ALONE TOO. This called pll_.configure(), which resets the
    //     phase, the loop integrator, lockAmp and lockState — so every RDS resync DESTROYED a
    //     perfectly good stereo lock and forced a full re-acquisition. The listener heard stereo
    //     drop and return together with the RDS data, and it had done so for as long as the
    //     feature existed: "stereo always dropped when switching between standard and advanced
    //     RDS too" (Stuart, 2026-08-14). A resync is asked for on every retune AND whenever a
    //     decoder is attached or detached — constantly, while somebody is listening.
    // ★★ The BIT CLOCK is all RDS needed re-timing, and that is a counter — (cycle*2pi + phase)/16
    //    — not the loop tracking the pilot. The decoder re-acquires its own symbol timing anyway;
    //    rdsDemod_.reset() is what clears its hypotheses.
    if (rdsResyncReq_.exchange(false, std::memory_order_relaxed) && chFs_ > 0.0) {
        rdsDemod_.reset();
        pll_.resyncBitClock();
        ++measGen_;                      // the instrument re-acquires with the decoder
    }
    // ★★★ A HOLE UPSTREAM — see noteInputGap(). Taken once, here, and carried with THIS block to
    //     the two readers that care, so it lands on the samples that follow the hole and no others.
    const bool gap = gapReq_.exchange(false, std::memory_order_relaxed);
    if (gap) inputGaps_.fetch_add(1, std::memory_order_relaxed);
    // ★★ A GAIN STEP'S HOLD — see noteGainStep(). Taken here like the hole above and carried with the
    //    block, so it covers the samples that follow it and no others.
    const float guardSec = gainGuardReq_.exchange(0.0f, std::memory_order_relaxed);
    bool rebuilt = false;
    if (dirty_) {
        rebuildAudio();                  // rebuildAudio() re-points the NCO itself
        rebuilt = true;
        // The rebuild designed for the exact current width, so a queued smooth request is
        // already satisfied; leaving it set would retune on the next block for nothing.
        bwReq_.store(false, std::memory_order_relaxed);
    }
    // ★ A width change the chain was built to absorb: swap the selectivity filter's taps and
    //   leave everything else running — no cleared buffers, so no gap in the audio and no stalled
    //   spectrum frame. If the chain cannot take it after all, fall back to the honest rebuild
    //   rather than run a block on a filter that no longer matches the requested width.
    else if (bwReq_.exchange(false, std::memory_order_relaxed) && !applySmoothBandwidth()) {
        rebuildAudio();
        rebuilt = true;
    }
    // A same-chain retune: nothing to rebuild, just move the oscillator. Skipped when a
    // rebuild already ran this block, since that has applied the newer offset anyway.
    if (!rebuilt && tuneReq_.exchange(false, std::memory_order_relaxed)) {
        nco_.setFreq(offsetHz_ / sampleRate_);
        // ★★★ AND RE-ACQUIRE THE PILOT, BECAUSE THIS IS A DIFFERENT STATION. Moving the NCO puts a
        //     step through the whole chain, and the pilot PLL is second-order with a deliberately
        //     narrow loop bandwidth (1% of the pilot frequency) — so its integrator can be kicked
        //     outside the pull-in range and simply never come back. The pilot is plainly present in
        //     the MPX and the loop sits there not finding it.
        // ★★★ THIS IS THE HALF I DELETED IN 3.0.0-92. The old code did it from the RDS resync,
        //     which was doing TWO jobs with one call: re-acquiring after a retune (essential) and
        //     tearing down a perfectly good lock whenever a decoder was attached (gratuitous). I
        //     removed the call to stop the second and lost the first with it — "RDS worked when I
        //     first switched to advanced, then I tuned away and tuned back and it never came back"
        //     (Stuart, 2026-08-14). One call, two purposes, and only one of them was in the comment.
        // ★ Here rather than in the resync, because THIS is the event that means "different
        //   signal". A decoder being attached does not.
        if (chFs_ > 0.0) pll_.configure(19000.0, chFs_);
        // ★★ V12 and the AM family re-finds ITS carrier, and forgets every auto-bandwidth verdict — a limit
        //    decided for the last station must never travel with the dial ([[never_limit_permanently]])
        if (sync_) sync_->retune();
        if (syncP_) { syncP_->retune(); if (hetP_) hetP_->reset(); }   // ★★ b102 the side pair: the same "different station"
        if (binCoh_) binCoh_->reset();   // ★★ b102 the coherence filter: back to 0 dB, its statistics and fade references rebuilt
        if (binCohP_) binCohP_->reset();
        lev_.newStation(); levP_.newStation();   // ★★ b102 the loudness leveller re-learns the level, fast (gain carried)
        if (apb_) apb_->retune();        // ★ V12 SSB / CW auto bandwidth: the same rule
        ++measGen_;                      // …and so does the instrument: a different station
        snrPk_.retune();                 // ★ b101 and the display SNR's floor (SnrPeakMeter)
        fmGapRestart_.store(true, std::memory_order_relaxed);   // ★★★ 12-11 and WFM's channel SNR (fmGapStep_)
        psnr_.reset();                   // ★★★ b102 and the programme SNR: a different station's programme
        hissRetune_.store(true, std::memory_order_relaxed);   // ★★ b101 …and the hiss ease starts again at 0 dB
        hetRetune_.store(true, std::memory_order_relaxed);    // ★★ b101 …and the whistle notch forgets every carrier
        mainsRetune_.store(true, std::memory_order_relaxed);  // ★★ b101 …and ELECTRIC NOTCH every hum line
        // ★★★ AND THE IF GOES BACK TO WIDE, BECAUSE NARROWING IS A DECISION ABOUT A STATION.
        //     The engage rule needs 3 dB of benefit in EITHER direction — deliberately, so it
        //     cannot chatter on the boundary — and the consequence is that BOTH states are stable.
        //     So a filter earned on one station was carried into the next one: "tune from 103.8
        //     which needs the IMS up to 104.2, the super strong Radio Northampton, and the IMS
        //     stays on; tune DOWN to 104.2 from above and it doesn't activate, which is the
        //     expected behaviour" (Stuart, 2026-08-15). Two routes to the same dial reading, two
        //     different receivers.
        // ★★ WIDE IS THE SAFE DEFAULT, and the design already says so: the cost of narrowing is
        //    distortion on deviation peaks, "which is why it must be earned rather than applied by
        //    default". Carrying it over is applying it by default to a station that never earned
        //    it — and on a strong local one there is nothing to earn it with.
        // ★ The warm-up is restarted too. The measurement now concerns a different signal, and
        //   deciding from an average of the previous one is the same fault as deciding from an
        //   unsettled one.
        ifBwReq_.store(0.0, std::memory_order_relaxed);
        ifGainDb_ = 0.0f; ifDwell_ = 0; ifWarm_ = 0;
    }

    // ── Spectrum ───────────────────────────────────────────────────────────
    // Gather fftSize contiguous samples for a frame, then skip to the next slot.
    if (cb_.spectrum) {
        // Gather fftSize contiguous samples into a frame, FFT + emit, then DROP the
        // remaining (specStride - fftSize) samples to honour the frame rate. This is
        // O(n) — never the per-sample buffer shift (O(n*fftSize)) that can't keep up
        // at MS/s. `sinceFrame_` doubles as the inter-frame drop countdown.
        if ((int)specRing_.size() != fftSize_ * 2) {
            specRing_.assign((size_t)fftSize_ * 2, 0.0f);
            specRingW_ = 0; specRingFill_ = 0; sinceEmit_ = 0;
        }
        cf32* ring = reinterpret_cast<cf32*>(specRing_.data());
        cf32* sb   = reinterpret_cast<cf32*>(specBuf_.data());
        // ★ A frame the worker finished since the last block is delivered HERE, on the DSP thread —
        //   the callback never runs anywhere else. See setSpectrumThread.
        if (specThreadOn_) deliverSpecFrames_();
        const long long stride = std::max(1, specStride_.load(std::memory_order_relaxed));
        /* ★ BLOCK COPIES, NOT A PER-SAMPLE LOOP (2026-09-16). This walked every IQ sample of
         *  every mode with four counters and two branches each — 3 % of a Pi 3's WFM budget for
         *  what is a memcpy. Each chunk is bounded by the ring wrap and by the next emit point,
         *  so the emit happens at exactly the same sample as before. */
        for (int i = 0; i < n; ) {
            const int room   = fftSize_ - specRingW_;
            /* ★★★ THE STRIDE CAN SHRINK UNDER US (2026-09-17, the XCover crashing every two hours):
             *     a listener arriving lifts the frame rate from the 2 fps idle floor to 10, so
             *     `stride` drops below the samples already counted since the last frame, and
             *     stride − sinceEmit_ went NEGATIVE — memmove with a length of 0xffffffffffe2ab80,
             *     SIGSEGV in vibe-dsp, and the auto-restore hiding it as a "blank spectrum, off the
             *     tunnel, back in a few minutes" cycle. The per-sample loop this replaced could not
             *     do that: it only ever compared. Clamp to at least one sample, so an overdue frame
             *     is emitted on the very next sample. */
            long long toEmit = stride - sinceEmit_;
            if (toEmit < 1) toEmit = 1;
            const int chunk = (int)std::min<long long>({(long long)(n - i), (long long)room, toEmit});
            std::memcpy(ring + specRingW_, iq + i, (size_t)chunk * sizeof(cf32));
            i += chunk;
            specRingW_ += chunk; if (specRingW_ >= fftSize_) specRingW_ = 0;
            specRingFill_ += chunk;
            sinceEmit_ += chunk;
            if (sinceEmit_ < stride) continue;   // ★ >=, not ==: the overdue case above lands here too
            sinceEmit_ = 0;
            if (specRingFill_ < fftSize_) continue;      // warm-up: not a full window yet
            // Unwrap oldest-first so the window is time-ordered; specRingW_ is the oldest
            // sample now that it has advanced past the newest.
            const int tail = fftSize_ - specRingW_;
            std::memcpy(sb,        ring + specRingW_, (size_t)tail       * sizeof(cf32));
            std::memcpy(sb + tail, ring,              (size_t)specRingW_ * sizeof(cf32));
            if (specThreadOn_) {
                // ★ Whatever the worker has finished goes out first, here and not only at the top
                //   of the next feed — that is what frees its slot for this window (see kSpecQ).
                deliverSpecFrames_();
                int slot = -1;
                {
                    std::lock_guard<std::mutex> lk(specM_);
                    if (specFilled_ - specDelivered_ < (unsigned long long)kSpecQ)
                        slot = (int)(specFilled_ % kSpecQ);
                }
                if (slot < 0) { specDropped_.fetch_add(1, std::memory_order_relaxed); continue; }   // all in flight: drop, never wait
                // ★ A free slot is neither the worker's nor awaiting delivery, so it is written unlocked.
                std::memcpy(specWorkQ_[slot].data(), sb, (size_t)fftSize_ * sizeof(cf32));
                { std::lock_guard<std::mutex> lk(specM_); ++specFilled_; }
                specCv_.notify_one();
                continue;
            }
            const float scale = 1.0f / (float)(fftSize_ * fftSize_);
            cfft_->powerDbShifted(sb, win_.data(), specDb_.data(), scale);
            cb_.spectrum(cb_.ctx, specDb_.data(), fftSize_);
        }
    }

    // ── Zoom spectrum ──────────────────────────────────────────────────────
    // Runs only while a view is set (i.e. the user has zoomed past what the wide FFT can
    // resolve), so it costs nothing in the common case. Configured HERE, on the DSP thread,
    // rather than from whichever thread moved the view: it rebuilds filter state.
    if (cb_.zoomSpectrum) {
        if (zoomDirty_.exchange(false, std::memory_order_acq_rel)) {
            const double span = zoomSpanReq_.load(std::memory_order_relaxed);
            if (span <= 0.0) {
                if (zoom_) zoom_->disable();
                zoomSpanOut_.store(0.0, std::memory_order_relaxed);
                zoomPrimedOut_.store(false, std::memory_order_relaxed);
            } else {
                // Rebuild on a width change too — and do it HERE, on the DSP thread. Destroying
                // it from the caller's thread would free buffers a feed() in flight is reading.
                const int wantBins = zoomBins_.load(std::memory_order_relaxed);
                if (zoom_ && zoom_->bins() != wantBins) zoom_.reset();
                if (!zoom_)
                    zoom_ = std::make_unique<ZoomSpectrum>(
                        sampleRate_,
                        sharedChannels_ ? ZoomSpectrum::Method::Shared
                                        : ZoomSpectrum::Method::Direct,
                        zoomBins_.load(std::memory_order_relaxed));
                if (zoomLog_) zoom_->setLog(zoomLog_);
                zoom_->configure(zoomOffReq_.load(std::memory_order_relaxed), span,
                                 zoomRateReq_.load(std::memory_order_relaxed));
                zoomSpanOut_.store(zoom_->spanHz(), std::memory_order_relaxed);
                zoomPrimedOut_.store(zoom_->primed(), std::memory_order_relaxed);   // false after a rebuild
                zoomOffOut_.store(zoomOffReq_.load(std::memory_order_relaxed), std::memory_order_relaxed);
            }
        }
        if (zoom_ && zoom_->enabled())
            zoom_->feed(iq, n, [&](const float* db, int nb) {
                zoomPrimedOut_.store(true, std::memory_order_relaxed);
                cb_.zoomSpectrum(cb_.ctx, db, nb);
            });
    }

    /* ★★★ SPECTRUM ONLY — FOR A SIGNAL THIS PIPELINE CANNOT DEMODULATE ANYWAY.
     *  In DAB the shim still feeds this pipeline, because the waterfall, the frame rate, the link
     *  meter and the view state all ride on the spectrum socket — without it the whole UI
     *  degrades. But it was running the ENTIRE audio chain as well: nco_.mix() over every sample
     *  at 2.4 MS/s, the full decimation cascade, the demodulator, RDS — and then the shim threw
     *  the audio away at the far end (see the g_dabMode early-returns in onAudio/onDecoders).
     *  ★★★ THE PI ABSORBED IT AND THE PHONE DID NOT. Measured on the Xcover, 2026-09-05: USB
     *      delivering a perfect 100% of 2.4 MS/s while iqDrops climbed at 5.71/s — 18% of the
     *      stream thrown away for want of DSP time — and 1981 of 2016 MP2 frames failing. The
     *      holes are punched in the IQ before the DAB receiver ever sees it.
     *  ★ The spectrum and zoom blocks above still run; only the audio half is skipped. */
    if (spectrumOnly_.load(std::memory_order_relaxed)) {
        snrPkOff_.store(true, std::memory_order_relaxed);
        // ★ 12-11 and no channel SNR either (DAB): the last analogue reading must not stand in for the multiplex
        if (!chanOff_.load(std::memory_order_relaxed)) { if (snrPk_.enabled()) snrPk_.disable(); chanOff_.store(true, std::memory_order_relaxed); }
        return;
    }

    // ── Audio (DDC -> demod -> resample) ─────────────────────────────────────
    if (cb_.audio) {
        baseBuf_.resize(n);
        nco_.mix(iq, baseBuf_.data(), n);

        /* ★★★ b101 THE METER'S DISPLAY SNR (SnrPeakMeter — `sig.snrPk`): the dial at DC, BEFORE the cascade cuts the
         *  channel, because the noise floor is read in a guard band beside the passband as well as inside it (an AM
         *  station's sidebands fill its own). Gapped frames — the cost is a few % of the samples, never all of them. Reads
         *  baseBuf_ only. ★★★ 12-11 WFM too, at its own resolution and floor rule (the else branch) — a peak over floor of a
         *  200 kHz FM channel at 100 Hz meant nothing; peak DENSITY over the gaps' floor density is what the eye reads. */
        if (mode_ != Mode::WFM) {
            const double bw = bwHz_;
            double lo = -0.5 * bw, hi = 0.5 * bw;                                  // AM-shaped, NFM, DSB
            if (mode_ == Mode::SSB_USB || mode_ == Mode::ECSS_U || mode_ == Mode::CW) { lo = 0.0; hi = bw; }   // CW: 0..bw, the tone at bw/2 (SsbDemod USB)
            else if (mode_ == Mode::SSB_LSB || mode_ == Mode::ECSS_L) { lo = -bw; hi = 0.0; }
            snrPk_.setFloorQuantile(0.10); snrPk_.setSpread(false);
            snrPk_.setup(sampleRate_, lo, hi, snrFlatFrac_.load(std::memory_order_relaxed) * sampleRate_);
            snrPk_.feed(baseBuf_.data(), n);
            snrPkOff_.store(false, std::memory_order_relaxed);
        } else {
            /* ★★★ 12-11 WFM's DISPLAY SNR (SnrPeakMeter::kWfmRbwHz — the dial; Stuart: BBC Northampton 104.2, −32 over −89 on
             *  the waterfall, read 34): peak density in ±bw/2 over the floor density of the real gaps across ±kWfmGuardHz.
             *  The CHANNEL SNR stays the MPX gap's (fmGapStep_) — Adaptive NR follows that, never this. Held through a
             *  front-end step like the gap (pkHold_ — gain / IF / centre writes, holes; at most 2 s an episode). */
            const double half = 0.5 * std::max(bwHz_, 150000.0);
            snrPk_.setFloorQuantile(SnrPeakMeter::kWfmFloorQ); snrPk_.setSpread(true);
            // ★ the flat band is the CAPTURE's (±flatFrac of the rate about ITS centre): an off-centre dial sees only as far as
            //   the nearer edge, or the floor would come off the anti-alias roll-off (or wrap round to the far one)
            const double flat = std::max(half + 30000.0, snrFlatFrac_.load(std::memory_order_relaxed) * sampleRate_ - std::fabs(offsetHz_));
            snrPk_.setup(sampleRate_, -half, half, flat, SnrPeakMeter::kWfmRbwHz, SnrPeakMeter::kWfmGuardHz);
            if (pkHold_.step(gap, guardSec, n, sampleRate_)) snrPk_.dropFrame();
            else snrPk_.feed(baseBuf_.data(), n);
            snrPkOff_.store(false, std::memory_order_relaxed);
        }
        wfmChan_.store(mode_ == Mode::WFM, std::memory_order_relaxed);
        chanOff_.store(false, std::memory_order_relaxed);

        /* ★★★ V12 RAW IQ OUT's OWN TAP (setRawIqRate, docs/v12/IQOUT-WIDE.md) — the dial at DC, BEFORE the cascade below
         *  cuts it to the listener's passband. Its own decimator (half-bands + short Blackman stages to an integer rate in
         *  [rate, 2·rate)); the sharp filter and the exact rate are the stream's writer thread's (IqOutResampler). Reads
         *  baseBuf_, writes its own buffer: the listener's chain below is not touched. One relaxed load when off. */
        {
            const int want = rawIqWant_.load(std::memory_order_relaxed);
            if (want != rawIqBuilt_ || (want > 0 && rawIqFs_ != sampleRate_)) {
                rawIqBuilt_ = want; rawIqFs_ = sampleRate_;
                if (want > 0) rawTap_.configure(sampleRate_, want);
            }
            if (want > 0 && cb_.rawIq) {
                const size_t need = (size_t)rawTap_.maxOut(n);
                if (rawBuf_.size() < need) rawBuf_.resize(need);
                const int m = rawTap_.process(baseBuf_.data(), n, rawBuf_.data());
                if (m > 0) cb_.rawIq(cb_.ctx, rawBuf_.data(), m, rawTap_.outRate());
            }
        }

        /* ★★★ THE INSTRUMENT'S TAP — the station at DC, BEFORE the cascade below applies the
         *  listener's passband. Taken only while somebody has Advanced RDS open (the same condition
         *  that used to gate the eye), so normal listening pays nothing. What it costs HERE is one
         *  copy of the block; the work runs on `vibe-mpx` at decoder priority and is dropped, never
         *  waited for, if it falls behind (see MpxMeasure). Per channel, not per listener: on a
         *  shared dial only the listener that decodes RDS for a frequency has rdsEnabled_ set. */
        {
            const bool extWanted = !rdsExtWantedFlag_ || rdsExtWantedFlag_->load(std::memory_order_relaxed);
            const bool want = mode_ == Mode::WFM && stereo_ && cb_.rdsExt && extWanted
                           && rdsEnabled_.load(std::memory_order_relaxed);
            if (want) {
                if (!measWas_) ++measGen_;       // opened afresh: nothing measured before counts
                meas_.feed(baseBuf_.data(), n, measGen_, gap);
            }
            measWas_ = want;
        }

        // Run the decimation cascade, ping-ponging between two buffers. Each stage
        // drops the rate by its own factor; the last one is the channel filter.
        int nc = n;
        const cf32* src = baseBuf_.data();
        for (auto& d : decs_) {
            // ★★★ b101 THE MULTIPATH METER, on the last stage's input — before the channel filter's skirt can put its own
            //     envelope dips into the reading (see wideMp_). Our own gain step's hold carried as the demod side does.
            if (mode_ == Mode::WFM && &d == &decs_.back()) {
                if (guardSec > 0.0f) wideGuardLeft_ = std::max(wideGuardLeft_, (long)(guardSec * wideMpFs_));
                wideMp_.process(src, nc, /*measure=*/wideGuardLeft_ <= 0);
                if (wideGuardLeft_ > 0) wideGuardLeft_ = std::max(0L, wideGuardLeft_ - (long)nc);
                wideMpDepth_.store(wideMp_.depth(), std::memory_order_relaxed);
                wideMpOk_.store(wideMp_.plausible(), std::memory_order_relaxed);
            }
            // ★★ beta92 THE DECODER'S TAP: the last stage's INPUT through the decoder's own filter (setDecoderTap)
            if (decTap_ && cb_.decIq && &d == &decs_.back()) {
                decBuf_.resize(decTap_->maxOut(nc));
                const int nd = decTap_->process(src, nc, decBuf_.data());
                if (nd > 0) cb_.decIq(cb_.ctx, decBuf_.data(), nd, chFs_);
            }
            std::vector<cf32>& dst = (src == baseBuf_.data()) ? chBuf_ : baseBuf_;
            dst.resize(d->maxOut(nc));
            nc = d->process(src, nc, dst.data());
            src = dst.data();
        }
        // Make sure the demods below always read from chBuf_, whichever buffer the
        // cascade happened to land in (an even number of stages ends on baseBuf_).
        if (src != chBuf_.data()) {
            chBuf_.assign(src, src + nc);
        }
        // ★ The channel IQ callback (cb_.iq, the decoders' — DRM, M17, …) fires in demodTail_, before the demod.
        // ★ THE CUT (setDemodThread): everything above is the DSP thread's, everything below may run
        //   on vibe-demod. The channel block is handed over whole; a full queue is WAITED for, never
        //   dropped — a hole in the channel is a click, and a late block is only a late block.
        if (demodOn_) { enqueueDemod_(chBuf_.data(), nc, gap, guardSec); return; }
        outUtc_ = feedUtc_;
        demodTail_(chBuf_, nc, gap, guardSec);
    }
}

/** ★ The second half of the audio path: channel IQ in, audio (and every RDS/stereo/meter callback)
 *  out. On the DSP thread by default; on vibe-demod with setDemodThread. `chB` is the channel buffer
 *  it owns for this call — the DSP thread keeps writing its own chBuf_ meanwhile. */
void RxPipeline::demodTail_(std::vector<cf32>& chB, int nc, bool gap, float guardSec) {
    // ★★ The RDS decoder hears about a hole BEFORE it decodes the samples after it — see
    //    RdsDemod::noteGap. Harmless when RDS is off: it only forgets a grid it is not using.
    if (gap) { rdsDemod_.noteGap(); pll_.noteGap(); }
    /* ★★★ OUR OWN GAIN STEP: the level estimators sit this out — see noteGainStep(). Measured before
     *     (vibeserver/test-gain-step.cpp): even with the IQ level put back and glided, the multipath
     *     meter read the glide as 10-26 % and CEQ engaged on a marginal station for 1.8-6 s. The
     *     hold is in CHANNEL samples, so it means the same time at every rate and on every thread. */
    if (guardSec > 0.0f && chFs_ > 0.0) {
        const long g = (long)(guardSec * chFs_);
        if (gainGuardLeft_ <= 0) {
            gainSteps_.fetch_add(1, std::memory_order_relaxed);
            gainOnsetLeft_ = (long)(0.05 * chFs_);
            pll_.noteGap(0.05);
            rdsDemod_.holdMeasurements(0.1);   // ★ 11.0.9: RDS figures sit the step out too (decoding carries on)
        }
        if (g > gainGuardLeft_) gainGuardLeft_ = g;
    }
    const bool gainGuard = gainGuardLeft_ > 0, gainOnset = gainOnsetLeft_ > 0;
    if (gainGuardLeft_ > 0) gainGuardLeft_ = std::max(0L, gainGuardLeft_ - (long)nc);
    if (gainOnsetLeft_ > 0) gainOnsetLeft_ = std::max(0L, gainOnsetLeft_ - (long)nc);
    {
        faultStage_ = nullptr;          // per-block: trace_() records the FIRST bad stage
        if (cb_.iq && nc > 0) cb_.iq(cb_.ctx, chB.data(), nc, chFs_);

        demodBuf_.resize(nc);
        // ★★★ MEASURED ON THE IQ, BEFORE DEMODULATION — this is the ONLY place the information
        //     exists. The FM demodulator throws amplitude away by design (that is what makes FM
        //     immune to AM noise), so after this line the envelope wobble that reveals multipath
        //     is simply gone. Read-only; chB is untouched.
        // ★ The adaptive IF sits BEFORE the multipath meter and the demod, because it is part of
        //   the receiver, not part of the measurement — everything downstream should see the
        //   signal as filtered, exactly as it would with a narrower crystal filter.
        // ★★★ THE SHADOW COPY IS TAKEN BEFORE THE ADAPTIVE FILTER, ALWAYS. If it were taken after,
        //     the comparison would depend on what the filter is currently doing and the control
        //     would be steering by its own output — the feedback trap this whole design is built to
        //     avoid ("a probe is part of the system it measures").
        /* ★★★ b101 ONE QUARTER OF THE TIME, IN CONTIGUOUS STRETCHES — NOT "ONE CALL IN FOUR". On an RTL a call is 32 ms,
         *     so one in four was a 32 ms stretch of shadow every 128 ms; on an RSP a call is one USB packet, so it was a
         *     few dozen samples, three dropped, a few dozen more — the shadow's IIR filters and its FM demod fed a signal
         *     with a hole every packet. Now: run for at least kMeterWindowSec of consecutive calls, then rest three times
         *     as long. An RTL's 32 ms call is one stretch and three calls of rest, exactly as before. */
        const float callSec = chFs_ > 0.0 ? (float)(nc / chFs_) : 0.032f;
        bool shadowNow = false;
        if (mode_ == Mode::WFM) {
            if (!shadowOn_) {
                shadowIdleSec_ += callSec;
                if (shadowIdleSec_ > shadowIdleNeed_ - 1e-6f) { shadowOn_ = true; shadowIdleSec_ = 0.0f; shadowRunSec_ = 0.0f; }
            }
            shadowNow = shadowOn_;
        }
        if (shadowNow) {
            shadowBuf_.assign(chB.begin(), chB.begin() + nc);
        }
        if (mode_ == Mode::WFM) {
            // ★★★ THE NARROWER OF THE TWO REQUESTS — see setAutoBandwidth for why there are two.
            //     0 means "no request from me", not "open the filter", so it must never win a
            //     comparison; only a real width can.
            const double imsWant  = ifBwReq_.load(std::memory_order_relaxed);
            const double autoWant = autoBwReq_.load(std::memory_order_relaxed);
            const double want = (imsWant > 0.0 && autoWant > 0.0) ? std::min(imsWant, autoWant)
                              : (imsWant > 0.0 ? imsWant : autoWant);
            if (want != ifBwHz_) { ifBwHz_ = want; adaptIf_.setBandwidth(want); }
            adaptIf_.process(chB.data(), nc);
        }
        // ── NOISE BLANKER ────────────────────────────────────────────────────────────────────
        // ★★★ FIRST IN THE CHAIN, because everything after it AVERAGES. The noise meters, the
        //     multipath meter and the equaliser all integrate, so an impulse left in place is
        //     smeared across their readings and pulls every one of them the wrong way — and the
        //     equaliser would then try to "correct" a channel it had been told about wrongly.
        // ★★ AN HONEST LIMITATION, RECORDED: this runs at the CHANNEL rate, after decimation, and
        //    an impulse is wideband and microseconds long. The decimation filters have already
        //    smeared it into a short ring by the time we see it, so we excise the ring rather than
        //    the spike. Blanking on the raw input would be more effective and costs a magnitude
        //    per sample at the full rate — real money on a Pi that already runs its DSP near real
        //    time. If the measured benefit is not there, this belongs earlier, not tuned harder.
        // ★★ TWO SWITCHES, ONE BLANKER. On WFM this is the TEF6686-style NB in the Broadcast FM
        //    processing row (nbOn_), untouched. On every other mode it is the listener's own
        //    NOISE BLANKER in the audio menu (nbxOn_), which did not exist before — on HF, where
        //    the impulses are, a listener had no blanker at all (Stuart, 2026-09-10). Same
        //    vectorised engine either way (iqclean.cpp).
        const bool on = (mode_ == Mode::WFM) ? nbOn_.load(std::memory_order_relaxed)
                                             : nbxOn_.load(std::memory_order_relaxed);
        if (on) {
            nb_.process(chB.data(), nc);
            nbRate_ += perTimeAt(0.1f, callSec, kMeterWindowSec) * (nb_.rate() - nbRate_);   // ★ b101 in time (a readout; an RTL unchanged)
            if (!std::isfinite(nbRate_)) nbRate_ = 0.0f;
        } else {
            nbRate_ = 0.0f;
        }

        // ★ The RAW reading first — what arrived, before we touch it. It is both the trigger for
        //   the equaliser and half of its scorecard, so it must never see the equaliser's output.
        // ★ b101: measured on the DSP thread, BEFORE the channel filter — see wideMp_ (feed)

        // ── CEQ ──────────────────────────────────────────────────────────────────────────────
        // ★★★ GATED ON A GOOD SIGNAL WITH REAL MULTIPATH, because those are the only conditions in
        //     which it can help. A CMA equaliser fed NOISE will happily contort itself trying to
        //     correct randomness and end up amplifying it — the same trap as the adaptive IF, where
        //     the right treatment applied to the wrong fault is a regression. multipathValid_ is
        //     what makes this decidable: below ~12 dB we do not even claim to know whether the
        //     trouble is a reflection.
        if (mode_ == Mode::WFM) {
            const bool ceqAllowed = ceqOn_.load(std::memory_order_relaxed);
            const bool strongEnough = blendSnrDb_ > 18.0f;
            /* ★★★ HYSTERESIS, BECAUSE ONE THRESHOLD ON A WANDERING MEASUREMENT IS A FLAP. This
             *     engaged above 6 % multipath and disengaged below the same 6 %, so a signal
             *     sitting near that figure walks in and out of equalisation for ever — and every
             *     crossing calls ceq_.reset(), which restarts a blind CMA equaliser from nothing
             *     in the middle of a composite that was perfectly good. The damage is done by the
             *     TRANSITIONS, not by the steady state, which is why the readout can honestly say
             *     "standing by · nothing to correct" while the audio is being wrecked.
             *  ★ Stuart's A/B on 96.6 MHz, his strongest local signal, seconds apart — multipath
             *     5.0 % with CEQ on and 5.4 % with it off, both within a whisker of the 6 % line:
             *         CEQ on — RDS errors 12 %, RDS deviation 0.0 kHz (no subcarrier at all),
             *                  pilot 5.5 kHz "low", 80 % constellation scatter, blend down to 13.7 k
             *         CEQ off — RDS errors 0 %, deviation 0.6 kHz, pilot 6.6 kHz nominal,
             *                  38 % scatter, "clean · no treatment"
             *     The RDS constellation told it plainest: two clean BPSK lobes became a rotating
             *     smear, and the RDS-to-pilot rotation went from 3°/s to 7°/s. An equaliser that
             *     rotates the composite is adding group delay, not removing it.
             *  ★★ So: engage only at 12 %, where a reflection is not in doubt, and do not let go
             *     until 5 %. Two thresholds that cannot meet, on a measurement that wanders by a
             *     point either way. "The CEQ we built and tested on RTL-SDR's is damaging here"
             *     (Stuart, 2026-09-12) — it was built against a front end whose multipath figure
             *     sat somewhere else entirely.
             *  ★★★ The same fault shape as the AGC window narrower than one LNA step, and the
             *      SECOND time today a single threshold on a noisy quantity has produced an
             *      oscillation nobody could see from the logs. */
            const bool worthIt = multipathValid_ &&
                (ceqEngaged_ ? multipathCorr_ > 0.05f : multipathCorr_ > 0.12f);
            const bool want = ceqAllowed && worthIt && strongEnough;
            // ★★ SAY WHICH CONDITION FAILED. "Standing by" is honest but useless on its own: the
            //    owner cannot tell whether the equaliser has declined, is broken, or is waiting for
            //    something. The S/N gate is the one that surprises people, because a signal being
            //    FOUGHT OVER reads as severe multipath while sitting well under 18 dB.
            ceqWhy_ = !ceqAllowed ? 1 : (!strongEnough ? 2 : (!worthIt ? 3 : 0));
            /* ★★★ IMS'S VERDICT BELONGS HERE TOO — NOT INSIDE THE BLEND BRANCH. It was assigned
             *     only where the L-R corner is computed, and that branch needs a LOCKED PILOT. So
             *     on exactly the signals worth asking about — Stuart's 105.4, 46% multipath,
             *     constellation reading "no lock" — the branch never ran, imsWhy_ kept its initial
             *     value of 1 ("switched off"), and the readout stayed silent however many times
             *     the message was fixed. Three rounds of "still not seeing any IMS status" came
             *     from this one line's position.
             *  ★★ THE LESSON IS THE ONE ceqWhy_ ALREADY LEARNED: a status must be produced on the
             *     same schedule as the thing it describes, not as a side effect of the code that
             *     happens to act. CEQ computes its verdict here, unconditionally, and has never
             *     had this problem.
             *  ★ The acting case (0) is set later, where the corner is actually taken. */
            imsBlendHz_ = 0.0f;
            imsWhy_ = !imsOn_.load(std::memory_order_relaxed) ? 1 : ceqEngaged_ ? 2
                    : !multipathValid_ ? 5 : multipathCorr_ <= 0.06f ? 3 : 4;
            // ★★ Not while our own gain step settles (noteGainStep): the reading it would decide on is
            //    held, and a decision taken on a held reading is a decision taken on the step.
            /* ★★★ b101 THE DWELL IS TIME, NOT CALLS: "20 calls" was 0.64 s on an RTL and ~4 ms on an RSP (one USB
             *     packet a call) — no hysteresis at all, so every wobble of the reading was a flip and every flip a
             *     ceq_.reset() of a blind equaliser in the middle of the composite. 0.64 s, an RTL's 20 calls. */
            if (gainGuard) {
            } else if (want && !ceqEngaged_) {
                ceqDwellSec_ += callSec;
                if (ceqDwellSec_ > kCeqDwellSec) { ceqEngaged_ = true; ceqDwellSec_ = 0.0f; ceq_.reset(); }
            } else if (!want && ceqEngaged_) {
                ceqDwellSec_ += callSec;
                if (ceqDwellSec_ > kCeqDwellSec) { ceqEngaged_ = false; ceqDwellSec_ = 0.0f; ceq_.reset(); }
            } else ceqDwellSec_ = 0.0f;

            if (ceqEngaged_) {
                // ★ A small step size. This runs at the channel rate, and a fast CMA on anything
                //   less than a clean signal is exactly how the algorithm goes wrong.
                ceq_.process(chB.data(), nc, 2.0e-4f);
                ceqEffort_ = ceq_.effort();
                ceqOut_.process(chB.data(), nc);   // ...and score ourselves on the result
            } else {
                ceqEffort_ = 0.0f;
                ceqOut_.reset();
            }
        }
        // ★★★ THE SHADOW RECEIVER — one block in four, a narrower copy demodulated in parallel so
        //     the BENEFIT of narrowing can be read off the panel instead of guessed at. Compared
        //     like with like: the same pilot-to-guard-band ratio, measured the same way on both,
        //     because the running PLL's lockAmp describes the WIDE signal and would flatter the
        //     narrow one. Nothing here touches the audio — it is a measurement, not a path.
        if (shadowNow) {
            // ★★★ THE SHADOW EVALUATES THE OTHER OPTION, not a fixed one. Wide open while the
            //     audio path is narrowed; narrowed while the audio path is wide. So ifGainDb_
            //     always answers ONE question — "would switching be better?" — and it answers it
            //     about a signal that has not been touched by the control it is steering.
            shadowIf_.setBandwidth(ifBwHz_ > 0.0 ? 0.0 : shadowBwHz_);
            shadowIf_.process(shadowBuf_.data(), nc);
            shadowMpx_.resize(nc);
            shadowFm_.process(shadowBuf_.data(), shadowMpx_.data(), nc);
            shadowNoise_.process(shadowMpx_.data(), nc);
            shadowPilot_.process(shadowMpx_.data(), nc);
            widePilot_.process(demodBuf_.data(), nc);
            const float sn = shadowNoise_.level(), sp = shadowPilot_.level();
            const float wn = mpxNoise_.level(),    wp = widePilot_.level();
            if (sn > 1e-9f && wn > 1e-9f && sp > 1e-9f && wp > 1e-9f) {
                const float narrowDb = 20.0f * std::log10(sp / sn);
                const float wideDb   = 20.0f * std::log10(wp / wn);
                const float g = narrowDb - wideDb;
                // ★ b101: 0.05 per evaluation of an RTL's 32 ms shadow call — now per time, so a stretch of small calls
                //   moves it as far as one 32 ms call did (an RTL: unchanged)
                if (std::isfinite(g)) ifGainDb_ += perTimeAt(0.05f, callSec, kMeterWindowSec) * (g - ifGainDb_);
            }
            if (!std::isfinite(ifGainDb_)) ifGainDb_ = 0.0f;

            // ★★★ THE POLICY, AND IT IS DRIVEN BY THE MEASURED BENEFIT — not by the noise figure.
            //     Measured at 110 kHz: alone and clean -9.8 dB, alone and hissy -1.0 dB, weak
            //     neighbour -1.1 dB, STRONG neighbour +10.7 dB. Narrowing does not help against
            //     noise at all; it trades noise for distortion and loses. It helps against an
            //     adjacent CHANNEL, and there it is worth ten decibels. Steering this from MPX S/N
            //     — the original plan — would have narrowed on exactly the signals it cannot help.
            // ★★ A LONG DWELL, because switching is audible and a wrong switch is worse than a
            //    late one. Three dB of margin and several seconds of agreement before it moves,
            //    and the SAME margin in both directions so it cannot sit on the boundary
            //    chattering between two states.
            // ★★★ NOTHING IS DECIDED UNTIL THE MEASUREMENT HAS SETTLED. ~5 s at one evaluation
            //     per 4 blocks; the averages behind it use a 0.05 coefficient, so they need
            //     roughly that long to mean anything at all.
            /* ★★★ IMS NO LONGER COMMANDS THE IF FILTER — AUTO BANDWIDTH OWNS IT NOW.
             *  ★★★ THE TWO WERE THE SAME FEATURE WEARING DIFFERENT NAMES, and Stuart saw it from
             *      the outside before the code admitted it: "auto bw and IMS seem to be the same
             *      thing", "IMS just seems to be an auto narrowing of the passband". Both narrowed
             *      this one filter; they differed only in what steered them, so they fought over
             *      the slot and whichever wrote last won.
             *  ★★★ AND OUR "IMS" WAS MISNAMED AGAINST THE PART WE COPIED IT FROM. On a TEF6686,
             *      iMS is Intelligent Multipath Suppression — a treatment for REFLECTIONS. Its
             *      bandwidth control is a separate feature, which is our auto bandwidth. So the
             *      name goes back to the job it describes (see the L-R corner below) and the
             *      bandwidth logic goes to the control that was already doing it.
             *  ★★ THE SHADOW MEASUREMENT STAYS AND STILL RUNS. It is what puts "wide would cost
             *     2.1 dB" in the IF NARROW readout, and it remains the only honest answer to
             *     "would narrowing actually help here?" — it just no longer commands anything. */
            if (ifWarm_ < 64) ++ifWarm_;
            // ★ b101: the stretch ends once it holds kMeterWindowSec of signal; the rest is three times its length
            shadowRunSec_ += callSec;
            if (shadowRunSec_ > kMeterWindowSec - 1e-6f) { shadowOn_ = false; shadowIdleNeed_ = 3.0f * shadowRunSec_; shadowIdleSec_ = 0.0f; }
        }
        // ★★★ TAKE THE NOISE BACK OUT, OR THIS METER LIES WHERE IT MATTERS MOST. Noise shakes the
        //     envelope exactly as a reflection does, and the first version reported the sum. On
        //     air at 107.8 (S8, MPX S/N 6 dB) it showed 25.7% — "severe" — which would have sent
        //     the owner rotating an aerial to cure a reflection that was very likely not there
        //     (Stuart, 2026-08-14). The lab had only ever demonstrated the discrimination at
        //     MODERATE noise, and 6 dB is far outside that.
        // ★★ MEASURED, NOT ASSUMED. test-multipath-meter sweeps noise with NO echo at all and
        //    prints what the meter reads: 34 dB -> 0.001, 28 -> 0.074, 24 -> 0.117, 12 -> 0.166,
        //    3 -> 0.208. That curve is this table. It must be re-read whenever the meter's filters
        //    change — the printout exists so it cannot quietly go stale.
        // ★★★ SUBTRACTED IN THE POWER DOMAIN, because the two contributions are UNCORRELATED and
        //     therefore add as powers, not as amplitudes. Subtracting linearly would over-remove
        //     and report clean paths as pristine while hiding real reflections.
        if (mode_ == Mode::WFM) {
            static constexpr float kSnr[]   = { 34.3f, 28.0f, 23.8f, 12.5f, 3.0f, -15.0f };
            static constexpr float kDepth[] = { 0.001f, 0.074f, 0.117f, 0.166f, 0.208f, 0.241f };
            const float s = blendSnrDb_;
            float expect = kDepth[0];
            if (s <= kSnr[5]) expect = kDepth[5];
            else if (s < kSnr[0]) {
                for (int i = 0; i < 5; ++i) {
                    if (s <= kSnr[i] && s > kSnr[i + 1]) {
                        const float t = (kSnr[i] - s) / (kSnr[i] - kSnr[i + 1]);
                        expect = kDepth[i] + t * (kDepth[i + 1] - kDepth[i]);
                        break;
                    }
                }
            }
            const float d = wideMpDepth_.load(std::memory_order_relaxed);
            const float p = d * d - expect * expect;
            multipathCorr_ = (p > 0.0f) ? std::sqrt(p) : 0.0f;
            // ★★ AND SAY WHEN WE CANNOT TELL. Below ~12 dB the correction is subtracting nearly
            //    everything it measured, so the residual is the small difference of two large
            //    numbers — the classic way to produce a confident-looking figure that means
            //    nothing. Better to report "cannot tell" than to invent a verdict.
            // ★ ...and multipath is only knowable when the S/N figure driving its noise correction
            //   is itself trustworthy, and when the raw reading was physically possible.
            // ★★★ HYSTERESIS, OR THE READING FLASHES IN AND OUT. A single threshold at 12 dB meant
            //     a signal sitting near it flipped between a figure and "too noisy to judge"
            //     several times a second — unreadable, and it makes a stable measurement look
            //     unstable (Stuart, 2026-08-14: "can you make the multipath % stay on as it keeps
            //     flashing in and out"). Becoming trustworthy needs 13 dB; ceasing to be needs a
            //     fall to 10. The gap is the point: a boundary crossed by noise alone is not a
            //     change of state.
            const float need = multipathValid_ ? 10.0f : 13.0f;
            multipathValid_ = snrValid_ && wideMpOk_.load(std::memory_order_relaxed) && (blendSnrDb_ > need);
        } else { multipathCorr_ = 0.0f; multipathValid_ = false; }
        hetFeed_(chB.data(), nc);   // ★★ b101 the whistle notch reads the channel IQ (the AM family only)
        /* ★★★ b102 THE PROGRAMME SNR (ProgrammeSnrMeter) — the channel IQ, every carrier-shaped AM mode (plain AM too: SyncAm's
         *  own measurement runs only with auto bandwidth). ✗ Not ECSS (one sideband: nothing mirrored) nor AM stereo (its L−R
         *  is in quadrature and would read as noise): there the consumers keep the carrier-based figures. Reads chB only. */
        if (sync_ && progSnrMode_(mode_)) {
            psnr_.setup(chFs_, 0.5 * bwHz_);
            {   // the receiver's floor beside the channel (SnrPeakMeter: noise per bin, ENBW wide) → a density
                const float fl = snrPk_.lastFloorDb(); const double enbw = snrPk_.enbwHz();
                psnr_.setFloorHint(std::isfinite(fl) && enbw > 0.0 && snrPk_.enabled() ? std::pow(10.0, fl / 10.0) / enbw : 0.0);
            }
            psnr_.feed(chB.data(), nc);
        } else if (psnr_.enabled()) psnr_.disable();
        if (sync_) {
            sync_->setAutoBw(amAutoBw_.load(std::memory_order_relaxed));
            { const unsigned a = amArms_.load(std::memory_order_relaxed); sync_->setArms(a & 1, a & 2, a & 4, a & 8); }
            { const float r = amIRatio_.load(std::memory_order_relaxed); if (r > 1.0f) sync_->setInterfRatio(r); }
            const bool two = mode_ == Mode::AM_STEREO || binAmActive_;   // ★★ b101 Binaural AM: two ears, as AM stereo
            if (two) amR_.resize((size_t)nc);
            sync_->setAutoStyle(amAutoStyle_.load(std::memory_order_relaxed));   // ★★★ b103
            sync_->process(chB.data(), demodBuf_.data(), two ? amR_.data() : nullptr, nc);
            { std::lock_guard<std::mutex> lk(amStMtx_); amSt_ = sync_->status(); }
            if (syncP_) {   // ★★ b102 the side pair — the same channel IQ, the same listener controls
                syncP_->setAutoBw(amAutoBw_.load(std::memory_order_relaxed));
                { const unsigned a = amArms_.load(std::memory_order_relaxed); syncP_->setArms(a & 1, a & 2, a & 4, a & 8); }
                { const float r = amIRatio_.load(std::memory_order_relaxed); if (r > 1.0f) syncP_->setInterfRatio(r); }
                pairL_.resize((size_t)nc); pairR_.resize((size_t)nc);
                syncP_->setAutoStyle(amAutoStyle_.load(std::memory_order_relaxed));   // ★★★ b103
                syncP_->process(chB.data(), pairL_.data(), pairR_.data(), nc);
                if (hetOn_.load(std::memory_order_relaxed)) {
                    if (!hetP_) { hetP_.reset(new HetNotch()); hetP_->configure((double)outRate_); }
                    hetP_->feedIq(chB.data(), nc, chFs_);
                }
            }
        }
        else if (am_)  am_->process(chB.data(), demodBuf_.data(), nc);
        else if (fm_)  fm_->process(chB.data(), demodBuf_.data(), nc);
        else if (ssb_) ssb_->process(chB.data(), demodBuf_.data(), nc);
        trace_("demod", demodBuf_.data(), nc);

        // ★★★ Strip the discriminator's DC before ANYTHING downstream sees it. That DC is
        // the tuning error, and left in place it eats the headroom and mutes an off-tune
        // station outright — see DcBlocker. It has to happen here, on the MPX, so that the
        // mono path, the stereo matrix and the resampler all inherit a centred signal.
        // ★★ KEEP THIS AFTER THE WHOLE if/else DEMOD CHAIN. Placed in the middle of it (as it
        // first was) `else if (ssb_)` binds to THIS if instead of the demod selection — which
        // compiles, and happens to behave because useFmDc_ is false in SSB. An accident that
        // works is still a trap for the next edit; it broke the moment a line was added.
        if (useFmDc_) fmDc_.process(demodBuf_.data(), nc);
        trace_("fmDc", demodBuf_.data(), nc);

        // ★★★ MEASURED FOR BOTH PATHS, ABOVE THE BRANCH. This lived inside the stereo branch when
        //     it only fed the high-blend, but the hiss it measures is in MONO too — Stuart tuned
        //     107.4 to mono and found "noise in mono too", which high-blend cannot touch by
        //     construction (it only ever acts on L-R). The audio high-cut below needs the same
        //     number, and a station listened to in forced mono has to get it as well.
        // ★ Still WFM-only: the 15-19 kHz gap it reads is a property of the FM multiplex and
        //   means nothing on AM or SSB.
        if (mode_ == Mode::WFM) {
            blockSec_ = chFs_ > 0.0 ? (float)(nc / chFs_) : 0.032f;   // ★ this call's length in TIME — see glideCorner
            mpxNoise_.process(demodBuf_.data(), nc, /*measure=*/!gainOnset);   // ★ a gain step is not noise
            /* ★★★ 12-11 THE UPPER GAP (MpxUpperGap), in the shadow receiver's stretches (¼ of the time, contiguous ≥ 32 ms):
             *  on THIS demodulator's multiplex while the audio IF is wide enough to pass 60–72 kHz of noise (kFmGapHiMinBwHz),
             *  else on the SHADOW's, which is wide exactly when the audio path is narrowed (the AUTO filter at 80.9 kHz on
             *  Horizon) — both after the listener's own channel filter, so neighbours outside it count in neither. A
             *  listener width under kFmGapHiMinBwHz cuts it everywhere: then the 15–19 kHz gap alone, as before. */
            {
                const bool hiOk = fmHi_.ready() && bwHz_ >= kFmGapHiMinBwHz;
                const int src = (ifBwHz_ > 0.0 && ifBwHz_ < kFmGapHiMinBwHz) ? 2 : 1;   // 1 this demodulator, 2 the shadow's
                if (!hiOk) { if (fmHi_.active()) fmHi_.end(false); fmHiP_ = 0.0; }
                else if (shadowNow) {
                    if (fmHi_.active() && src != fmHiSrc_) fmHi_.end(false);
                    if (!fmHi_.active()) { fmHi_.begin(); fmHiSrc_ = src; }
                    if (src == 1) fmHi_.feed(demodBuf_.data(), nc);
                    else fmHi_.feed(shadowMpx_.data(), nc, (float)(chFs_ / (2.0 * M_PI * 75000.0)));
                } else if (fmHi_.active()) fmHi_.end();
            }
            fmGapStep_(fmGapHoldNow_(gap, gainGuard, nc));                        // ★★★ 12-11 WFM's channel SNR (held over a front-end step)
            if (mpxNoise_.ready()) {
                const float noise = mpxNoise_.level();
                const float pilot = std::fabs(pll_.lockAmp());
                // ★ In MONO the pilot PLL still runs, so the reference survives; but if it is not
                //   tracking at all we have no yardstick and must not invent one — hold the last
                //   figure rather than reporting a signal as perfect or as hopeless.
                // ★★★ NO PILOT, NO MEASUREMENT. Both of these figures are ratios against the
                //     19 kHz pilot, so when the pilot collapses the denominators do too and the
                //     numbers become nonsense: 70 dB of "MPX S/N" on a meter whose leakage floor
                //     caps it near 34, beside 580.9% "multipath", on a station reading 1.0 kHz of
                //     pilot deviation with its encoder unlocked (Stuart, 2026-08-14). A real pilot
                //     is 6.0-7.5 kHz by specification; below about 2 kHz there is nothing to
                //     measure against and the honest output is to say so and HOLD the last figure.
                // ★ lockAmp is deviation/75 kHz, so 2 kHz is ~0.027.
                const bool pilotUsable = (pilot > 0.027f);
                snrValid_ = pilotUsable;
                /* ★★★ A PROBE FOR THE FAULT NOBODY HAS PINNED DOWN: no stereo and no RDS on a
                 *     station that is plainly audible, cured only by tuning one click away and
                 *     back (Stuart, for months — 105.4, 97.2, and 104.7 beside the beacons).
                 *  ★★★ WHY A LIVE PROBE AND NOT A TEST. I hypothesised a runaway in the PLL's
                 *      frequency integrator and bounded it — then ran the controlled experiment
                 *      (same signal, fresh pipeline vs after 12 s of static) and it made NO
                 *      DIFFERENCE. The harness cannot produce whatever the real fault needs, and
                 *      the cure rules the integrator out anyway: a one-click retune keeps the mode
                 *      and bandwidth, so it takes setTune's same-chain path and never resets the
                 *      PLL at all. So the next move is to watch the real thing.
                 *  ★★ FIRES ONLY IN THE FAULT'S OWN SHAPE — a pilot present and usable by the
                 *     deviation meter, while the lock says otherwise. On a healthy station or a
                 *     dead one it says nothing, so this is not a log that has to be read past.
                 *  ★ Once a second at most. Delete when the cause is found.
                 *  ★★★ COUNTED IN TIME, NOT IN CALLS, AND NEVER DURING AN ACQUISITION (2026-10-30). It
                 *      counted 40 calls of this block, and a call is one CHANNEL BLOCK — on an RSP, whose
                 *      packets are small, 40 of them are ~20 ms. So every ordinary tune printed it: the
                 *      metric climbs through 2-3 kHz for the ~100 ms its 110 ms average takes to cross
                 *      the 3.1 kHz engage level, and the Lenovo's journal filled with bursts of "dev 2.2,
                 *      2.4, 2.6, 2.8, 2.9 kHz" that looked like a second pipeline on another station.
                 *      They were the shared dial's own pilot being acquired. Now the fault's shape has
                 *      to HOLD for a second of signal before it is reported — far past any acquisition —
                 *      and then once a second, with the pipeline's name and frequency (setLogLabel). */
                if (pilotUsable && !pll_.locked() && !gainOnset) {
                    pilotOddSamples_ += nc;
                    if (pilotOddSamples_ >= (long)chFs_ && pilotOddSamples_ - pilotOddLogged_ >= (long)chFs_) {
                        pilotOddLogged_ = pilotOddSamples_;
                        const std::string who = logLabelNow_();
                        std::fprintf(stderr,
                            "[pilot] %s: present but NOT LOCKED for %.1f s — dev %.1f kHz, lockAmp %.4f, "
                            "trackable %d, mpxS/N %.1f dB, lmrCut %.0f Hz\n",
                            who.c_str(), pilotOddSamples_ / chFs_,
                            pll_.pilotDeviationKHz(), pll_.lockAmp(), (int)pll_.trackable(),
                            blendSnrDb_, lmrHiCutHz_);
                    }
                } else if (!gainOnset) { pilotOddSamples_ = 0; pilotOddLogged_ = 0; }
                if (pilotUsable && !gainOnset) {
                    const float snr = (noise > 1e-9f) ? (pilot / noise) : 1e6f;
                    const float db  = 20.0f * std::log10(std::max(snr, 1e-6f));
                    // ★ In TIME — see glideCorner: 0.05 per 8 ms, ~0.16 s, whatever the radio's packet size
                    blendSnrDb_ += perTime(0.05f, blockSec_) * (db - blendSnrDb_);
                    if (!std::isfinite(blendSnrDb_)) blendSnrDb_ = 99.0f;
                }
            }
            // ★★★ ADAPTIVE HIGH-CUT — "weak signal processing", and the answer to hiss that
            //     survives a switch to mono. Baseband noise sits in the audio band itself, so no
            //     amount of stereo treatment reaches it; the only honest cure is to stop
            //     reproducing the part of the band that is more noise than programme. This is what
            //     every broadcast receiver has always done, and it is musically benign — a moving
            //     low-pass has no artefacts, no pumping and no spectral holes, unlike a spectral
            //     denoiser, which is also why speech-tuned NR was never usable on music.
            // ★★ IT MUST STAY ABOVE THE L-R CORNER, ALWAYS. high-blend has already narrowed L-R;
            //    if this cut below it, it would silently make that work irrelevant and we would be
            //    running two filters to do one filter's job. Held a comfortable margin clear.
            // ★ Switched OFF -> glide the corner back to wide open rather than jumping. An A/B
            //   test wants to hear the DIFFERENCE, not a click, and a step change in a filter
            //   corner is audible in its own right — which would colour the very comparison the
            //   switch exists to make.
            const bool wsp = weakProcOn_.load(std::memory_order_relaxed);
            constexpr float kClean = 30.0f, kRough = 14.0f;     // the same window as the blend
            constexpr float kWide  = 15000.0f, kNarrow = 4500.0f;
            float t = (blendSnrDb_ - kRough) / (kClean - kRough);
            t = std::min(1.0f, std::max(0.0f, t));
            float wantCut = wsp ? (kNarrow + t * (kWide - kNarrow)) : 15000.0f;
            // ★★★ ONLY WHEN THE BLEND IS ACTUALLY ACTING — and getting this wrong DISABLED THE
            //     HIGH-CUT IN MONO ENTIRELY. The guard exists so the two filters do not fight: the
            //     audio cut must not sit below the L-R corner, or it would make high-blend
            //     irrelevant. But in forced mono there is no L-R to protect, so lmrHiCutHz_ glides
            //     back to 15 kHz — and `max(want, 15000 * 1.25)` then pinned the audio filter WIDE
            //     OPEN. A listener who pressed MONO to escape the hiss got LESS help than one who
            //     stayed in stereo, which is precisely backwards.
            // ★★ FOUND FROM TWO ON-AIR RECORDINGS, not from reading this code: the mono take rolled
            //    off at ~8 kHz and the stereo take at ~4 kHz, one minute apart on the same station.
            //    The innocent explanation (a better signal for the second) was plausible enough
            //    that only a test could separate them — and the test failed immediately.
            if (lmrHiCutHz_ < 14000.0f) wantCut = std::max(wantCut, lmrHiCutHz_ * 1.25f);
            wantCut = std::min(wantCut, 15000.0f);
            audioHiCutHz_ = glideCorner(audioHiCutHz_, wantCut, blockSec_);
            if (!std::isfinite(audioHiCutHz_)) audioHiCutHz_ = 15000.0f;
        } else {
            audioHiCutHz_ = 15000.0f;
        }

        if ((mode_ == Mode::AM_STEREO || binAmActive_) && sync_ && resampR_) {
            /* ★★ b101 BINAURAL AM shares AM stereo's two-channel tail: ONE AGC linked across both ears (the gain from the
             *  louder ear, applied to both — two AGCs would pan the image as one side faded), the hiss ease the same on both. */
            // ── ★★ V12 AM STEREO (C-QUAM compatible): L and R from SyncAm, one LINKED level for both ──
            //    (an AGC per channel would pan the image whenever one side is louder)
            float* l = demodBuf_.data(); float* r = amR_.data();
            if (useAgc_) {
                tmpLink_.resize((size_t)nc);
                for (int i = 0; i < nc; ++i) tmpLink_[i] = std::max(std::fabs(l[i]), std::fabs(r[i]));
                agc_.gainsFor(tmpLink_.data(), nc);
                for (int i = 0; i < nc; ++i) { l[i] *= tmpLink_[i]; r[i] *= tmpLink_[i]; }
                agc_.guard();
            }
            publishNrLevels_(useAgc_ ? agc_.takeMeanGain() : 1.0f);
            audioBuf_.resize(resamp_->maxOut(nc));
            rOutBuf_.resize(resampR_->maxOut(nc));
            const int na = resamp_->process(l, nc, audioBuf_.data());
            const int nb = resampR_->process(r, nc, rOutBuf_.data());
            const int no = std::min(na, nb);
            if (no > 0) {
                ilvBuf_.resize(no * 2);
                cleanOut_(audioBuf_.data(), rOutBuf_.data(), no);   // ★★ V12 EXPORT FOR ANALYSIS — before every treatment below
                hetStep_(audioBuf_.data(), rOutBuf_.data(), no);   // ★★ b101 the whistle notch, before the hiss ease
                mainsStep_(audioBuf_.data(), rOutBuf_.data(), no); // ★★ b101 ELECTRIC NOTCH, next (mains_notch.h)
                hissStep_(audioBuf_.data(), rOutBuf_.data(), no);   // ★★ b101 the same shelf on both channels
                if (binAmActive_) cohStep_(binCoh_.get(), sync_.get(), audioBuf_.data(), rOutBuf_.data(), no);   // ★★ b102
                if (binAmActive_) widthStep_(widthS_, audioBuf_.data(), rOutBuf_.data(), no);   // ★★★ b103 the width's treble cut (width_shelf.h)
                levStep_(lev_, levLive_, sync_.get(), audioBuf_.data(), rOutBuf_.data(), no);   // ★★ b102 the loudness leveller, last
                interleave2(audioBuf_.data(), rOutBuf_.data(), ilvBuf_.data(), no);
                cb_.audio(cb_.ctx, ilvBuf_.data(), no, 2, outRate_);
            }
            const bool lk = mode_ == Mode::AM_STEREO && sync_->status().pilot;   // ★ Binaural AM is not a stereo PILOT
            const bool forced = stereoReport_.exchange(false, std::memory_order_relaxed);
            if (cb_.stereo && (lk != lastAmStereo_ || forced)) { lastAmStereo_ = lk; cb_.stereo(cb_.ctx, lk); }
        } else if (stereo_) {
            // ── WFM stereo MPX decode ────────────────────────────────────────
            // demodBuf_ is the MPX. L+R = LPF(mpx); L-R = LPF(mpx * 38kHz_ref).
            // Only generate the 57 kHz reference and bit clock when something is
            // actually listening for RDS — that is a third of the PLL's per-sample
            // work, and with no subscriber it was being computed and thrown away.
            const bool wantRds = rdsEnabled_.load(std::memory_order_relaxed)
                              && (cb_.rdsPs || cb_.rdsText || cb_.rdsPi || cb_.rdsSig || cb_.rdsExt || cb_.rdsFlags);
            lprBuf_.assign(demodBuf_.begin(), demodBuf_.begin() + nc);   // L+R = MPX
            lmrBuf_.resize(nc);
            if (wantRds) { ref57Buf_.resize(nc); ref57qBuf_.resize(nc); bitClkBuf_.resize(nc); }
            pll_.processBlock(demodBuf_.data(), nc, lmrBuf_.data(),
                              wantRds ? ref57Buf_.data()  : nullptr,
                              wantRds ? ref57qBuf_.data() : nullptr,
                              wantRds ? bitClkBuf_.data() : nullptr);
            // ── THE COMPOSITE EYE ───────────────────────────────────────────────────────
            // ★★★ THE PILOT PLL IS THE TRIGGER. A scope needs an edge detector and its
            //     trigger jitters; we already have the recovered pilot phase, so every sweep
            //     is aligned by construction. bitClk = (cycle*2pi + phase)/16, so multiplying
            //     back by 16 recovers a phase that runs continuously across cycles — no extra
            //     per-sample work in the PLL loop, which is the hottest loop in WFM.
            // ★ Nobody reading the scope ⇒ none of it runs — see setRdsExtWantedFlag.
            const bool rdsExtWanted = !rdsExtWantedFlag_ || rdsExtWantedFlag_->load(std::memory_order_relaxed);
            // ★★ TWO CYCLES, because the cycle counter wraps at 16 and 16 is divisible by 2.
            //    Three cycles would leave one sweep in sixteen starting at the wrong phase and
            //    smear the whole picture.
            /* ★★★ THE COMPOSITE EYE, THE MPX DEVIATION METER, THE MPX SPECTRUM AND THE PANEL'S 1.5 s
             *  AVERAGES MOVED TO MpxMeasure (2026-09-29). They were computed here, on the LISTENER's
             *  multiplex, so they read whatever the listener's passband and the capture rate's
             *  decimation plan left of the signal — see the class note on MpxMeasure. What stays here
             *  is the RDS DECODER (names, text, AF, groups, constellation, BER): it keeps the
             *  listener's filters exactly, because those are the ones that maximise its SNR. */

            // RDS (only meaningful once the pilot is locked).
            rdsDemod_.setPilotRef(pll_.lockAmp());
            if (wantRds && cb_.rdsBer)
                cb_.rdsBer(cb_.ctx, pll_.trackable() ? rdsDemod_.blockErrorPercent() : -1);
            if (wantRds && cb_.rdsSig)
                cb_.rdsSig(cb_.ctx, rdsDemod_.subcarrierRelDb());
            /* ★★ TP · TA · AF FOR THE STATION STRIP — see Callbacks::rdsFlags. At most every 250 ms, and only
             *  when one of them changed. mergedAf() refreshes the sticky aggregate, so it runs first. */
            if (wantRds && cb_.rdsFlags) {
                const double now = std::chrono::duration<double>(
                    std::chrono::steady_clock::now().time_since_epoch()).count();
                if (now - rdsFlagAt_ >= 0.25) {
                    rdsFlagAt_ = now;
                    int afTmp[RdsDecoder::kMaxAf]; int afSeenTmp = 0;
                    const int nAf = rdsDemod_.mergedAf(afTmp, RdsDecoder::kMaxAf, &afSeenTmp);
                    const RdsDemod::Agg& ag = rdsDemod_.aggregate();
                    if (ag.tp != rdsFlagTp_ || ag.ta != rdsFlagTa_ || nAf != rdsFlagAf_) {
                        rdsFlagTp_ = ag.tp; rdsFlagTa_ = ag.ta; rdsFlagAf_ = nAf;
                        cb_.rdsFlags(cb_.ctx, ag.tp, ag.ta, nAf);
                    }
                }
            }
            /* ★★ AT THE PANEL'S PACE, NOT THE BLOCK'S (2026-10-16, the Portable: a Pi 3A+ read dspCpu 100 the
             *  moment Advanced RDS opened, and the audio crackled). This snapshot — AF/EON/ODA merges, the eye
             *  grids, the MPX spectrum, every vector copied again under rdsMtx by the shim — ran on EVERY demod
             *  block, ~30 a second, on the audio thread, while the shim sends the panel at 6 Hz (rdsxLastAt).
             *  Twelve a second keeps every sent panel at most one snapshot old; the rest was thrown away. */
            rdsExtSince_ += nc;
            const bool rdsExtDue = rdsExtSince_ >= (long long)(chFs_ / 12.0);
            if (wantRds && cb_.rdsExt && rdsExtWanted && rdsExtDue) {
                rdsExtSince_ = 0;
                const RdsDecoder* d = rdsDemod_.best();
                float xy[RdsDemod::kConstPts * 2];
                const int np = rdsDemod_.constellation(xy, RdsDemod::kConstPts);
                int af[RdsDecoder::kMaxAf]; int afSeen = 0;
                // ★ mergedAf() also refreshes the sticky aggregate, so it must run first.
                const int nAf = rdsDemod_.mergedAf(af, RdsDecoder::kMaxAf, &afSeen);
                static RdsDecoder::Eon eons[RdsDecoder::kMaxEon];
                static RdsDecoder::Oda odas[RdsDecoder::kMaxOda];
                const int nEon = rdsDemod_.mergedEon(eons, RdsDecoder::kMaxEon);
                const int nOda = rdsDemod_.mergedOda(odas, RdsDecoder::kMaxOda);
                // ★★ EVERYTHING BELOW COMES FROM THE STICKY AGGREGATE, never straight from
                // the winning hypothesis — otherwise every field blinks out whenever
                // arbitration changes its mind, which is precisely the fault that made the
                // AF list appear and disappear (Stuart, 2026-07-26).
                const RdsDemod::Agg& a = rdsDemod_.aggregate();
                Callbacks::RdsExt x{};
                x.pty = a.pty; x.tp = a.tp; x.ta = a.ta; x.ms = a.ms; x.di = a.di;
                // ★ RAW comes straight from the WINNING hypothesis, deliberately bypassing the
                // sticky aggregate: "what is arriving right now", not "what we have ever known".
                // No winner yet = nothing is arriving, which -1 says honestly.
                if (const RdsDecoder* w = rdsDemod_.best()) {
                    x.ptyRaw = w->ptyRaw(); x.tpRaw = w->tpRaw();
                    x.taRaw  = w->taRaw();  x.msRaw = w->msRaw(); x.diRaw = w->diRaw();
                } else {
                    x.ptyRaw = x.tpRaw = x.taRaw = x.msRaw = x.diRaw = -1;
                }
                x.ctMinutes = a.ctMinutes;
                x.ctOffsetHalfHours = a.ctOffsetHalfHours;
                x.afKhz = af; x.nAf = nAf; x.afSeen = afSeen;
                // ★ ...and the full list with per-frequency confirmation. Taken AFTER mergedAf(),
                //   which is the call that rebuilds it.
                x.nAfAll = rdsDemod_.allAf(&x.afAllKhz, &x.afAllOk);
                x.groupCounts = a.groupCounts; x.groupTotal = a.groupTotal;
                x.rtpTitle = a.rtpTitle; x.rtpArtist = a.rtpArtist; x.longPs = a.longPs;
                x.ptyn = a.ptyn; x.language = a.language;
                x.pinDay = a.pinDay; x.pinHour = a.pinHour; x.pinMinute = a.pinMinute;
                x.eon = eons; x.nEon = nEon;
                x.oda = odas; x.nOda = nOda;
                x.constXY = xy; x.nPts = np;
                /* ★★★ EVERY MEASUREMENT BELOW IS THE INSTRUMENT'S — MpxMeasure, fed from this pipeline's
                 *  own baseband ahead of the passband filter (see feed()). Its 1.5 s panel window, the
                 *  one-clock rule ("ONE OBSERVATION WINDOW FOR THE WHOLE PANEL"), moved with it. */
                meas_.snapshot(measOut_, measEye_, measEyeW_, &measMpx_, measSeq_);
                const MpxMeasure::Out& m = measOut_;
                x.measured = m.valid ? 1 : 0;
                x.pilotPhaseDeg = m.valid ? m.phaseDeg : -1.0f;
                x.pilotPhaseSignedDeg = m.valid ? m.phaseSignedDeg : -999.0f;
                x.lDevKHz = m.valid ? m.lDevKHz : -1.0f; x.rDevKHz = m.valid ? m.rDevKHz : -1.0f; x.lrNoiseKHz = m.valid ? m.lrNoiseKHz : 0.0f;
                x.pilotPhaseCoherence = m.coherence;
                x.pilotPhaseDriftDegPerSec = m.driftDegPerSec;
                x.pilotDevKHz = m.pilotKHz;
                x.mpx = measMpx_.empty() ? nullptr : measMpx_.data();
                x.nMpx = (int)measMpx_.size();
                const bool haveEye = !measEye_[0].empty() && measEyeW_ > 0;
                for (int b = 0; b < 3; ++b) x.eyeBand[b] = haveEye ? measEye_[b].data() : nullptr;
                x.eyeW = haveEye ? measEyeW_ : 0;
                x.eyeH = haveEye ? MpxMeasure::kEyeH : 0;
                x.eyeDevKHz = m.eyeDevKHz;
                for (int b = 0; b < 3; ++b) x.eyeBandKHz[b] = m.eyeBandKHz[b];
                x.mpxDevKHz      = m.mpxDevKHz;
                x.mpxDevAvgKHz   = m.mpxDevAvgKHz;
                x.mpxDevNoiseKHz = m.mpxDevNoiseKHz;
                x.mpxDevHoldKHz  = m.mpxDevHoldKHz;
                x.mpxPowerDb     = m.mpxPowerDb;
                x.mpxPowerSecs   = m.mpxPowerSecs;
                x.rdsDevKHz      = m.valid ? m.rdsAvgKHz : -1.0f;
                x.rdsDevPeakKHz  = m.valid ? m.rdsPeakKHz : -1.0f;
                x.rdsDevRawKHz   = m.valid ? m.rdsRawKHz : -1.0f;
                x.mpxSnrDb = m.snrDb; x.snrOk = m.snrOk ? 1 : 0;
                x.multipath = m.multipath; x.multipathOk = m.multipathOk ? 1 : 0;
                cb_.rdsExt(cb_.ctx, x);
            }
            if (wantRds && pll_.trackable())
                rdsDemod_.process(demodBuf_.data(), ref57Buf_.data(), ref57qBuf_.data(),
                                  bitClkBuf_.data(), nc);
            leftBuf_.resize(audioLpf_->maxOut(nc));
            rightBuf_.resize(lmrLpf_->maxOut(nc));
            trace_("pll_lmr", lmrBuf_.data(), nc);
            // ★ The noise meter now runs ABOVE THE BRANCH (it feeds the mono high-cut too). It ran
            //   here as well for one revision, so every block was fed to it TWICE — which is not a
            //   harmless duplicate: the filter integrates, and the asymmetric smoothing ran twice
            //   per block, so a clean signal measured 26 dB instead of 34 and the blend engaged on
            //   a perfect station. Caught by the clean-signal assertion, which is exactly the one
            //   written to catch this class of thing.
            const int n1 = audioLpf_->process(lprBuf_.data(), nc, leftBuf_.data()); // L+R
            const int n2 = lmrLpf_->process(lmrBuf_.data(),  nc, rightBuf_.data()); // L-R
            const int nm = std::min(n1, n2);
            trace_("lpf_lpr", leftBuf_.data(), nm);
            trace_("lpf_lmr", rightBuf_.data(), nm);
            // Stereo BLEND (anti-screech): fade the L-R in/out by a smoothed
            // pilot-lock confidence rather than hard-switching. forceMono or no
            // lock -> target 0 (clean mono); solid lock -> 1. The per-sample ramp
            // (~ a few ms) stops the harsh on/off when an edge signal flickers.
            const bool wantStereo = stereoEnabled_.load();
            // Target full stereo when the pilot is locked (locked() has hysteresis
            // so it won't chatter on an edge signal), else mono. The ramp does the
            // smoothing so the transition fades instead of screeching.
            const float target = (wantStereo && pll_.locked()) ? 1.0f : 0.0f;

            // ★★★ HIGH-BLEND — roll the TOP off L-R in proportion to how noisy the signal is.
            //     The measurement is the pilot (a fixed-injection reference the PLL recovers even
            //     in noise) against the 15-19 kHz guard band (transmitted silence, so anything
            //     there is noise). Their ratio is a real signal-to-noise figure; pilot amplitude
            //     ALONE is not, which is why a hissy S8 station still reads a nominal pilot
            //     deviation and why blending on that would have done nothing at all.
            // ★★ Only the HIGHS go. Bass and mid separation survive, so the station still sounds
            //    stereo instead of just narrow — see the note on lmrHiCutHz_.
            // ★ blendSnrDb_ is computed ABOVE THE BRANCH now — once, for both paths — because the
            //   mono high-cut needs the same figure. Smoothing it in two places would have made
            //   the time constant depend on which path was running, which is the sort of thing
            //   that is invisible until a station sounds different in mono for no stated reason.
            /* ★★★ EITHER SWITCH EARNS THIS BRANCH, NOT NR ALONE. NR treats noise and IMS treats
             *     a reflection; requiring weakProcOn_ here would have made IMS invisible whenever
             *     NR was off, which is precisely the A/B a listener reaches for when deciding
             *     what each control does. Each contributes its own target below and neither is
             *     allowed to act on the other's behalf. */
            const bool wspOn_ = weakProcOn_.load(std::memory_order_relaxed);
            const bool imsNow_ = imsOn_.load(std::memory_order_relaxed);
            if (mpxNoise_.ready() && wantStereo && pll_.locked() && (wspOn_ || imsNow_)) {
                // ★★ THE CURVE. Above kClean the signal is good and nothing is touched — a strong
                //    station must be bit-for-bit what it was before this existed, or the feature
                //    is a tone control that fires on everybody. Below kRough the image is held at
                //    a floor rather than taken to zero: even 2 kHz of separation reads as "stereo,
                //    quietly" and sounds better than a hard collapse to mono.
                // ★★★ CALIBRATED AGAINST THE METER, NOT AGAINST THEORY. This ratio is NOT a
                //     textbook SNR: it is pilot amplitude against what leaks into a 17 kHz window,
                //     and the measuring filter's own leakage puts a CEILING on it — a perfect
                //     synthetic signal reads about 34 dB and cannot read higher. So kClean sits
                //     below that ceiling (or a flawless station would still be narrowed) and
                //     kRough above the floor. Both figures come from test-stereo-highblend, which
                //     prints them; change the filter and these must be re-read, not reasoned about.
                // ★★★ CALIBRATED BY EAR, AND I NEARLY BROKE IT BY REASONING INSTEAD. Real readings:
                //     6 dB (107.8, very noisy), 11 and 13 dB (107.4/105.4, weak and hissy), 27 and
                //     30 dB (106.0/106.9 — "fairly weak stations normally", and fine to listen to).
                //     Seeing the first three all pinned at the FLOOR, I decided that must be wrong
                //     and widened the window to 5-28 so they would spread out.
                // ★★★ THEY WERE NOT WRONG. Stuart, listening to exactly those stations at exactly
                //     that floor: "this one is SIGNIFICANTLY cleaner to listen to", "sounds a lot
                //     cleaner to me". Widening would have handed back a good part of the hiss he
                //     had just gained. The shape of a set of numbers is NOT evidence that they are
                //     mis-scaled — the ear is the instrument here, and it had already answered.
                // ★★ So the window stays 14-30, and it maps well: everything below 14 dB is bad
                //    enough to want the full treatment, 27 dB gets a light touch (blend ~12.6k),
                //    30 dB gets nothing at all.
                constexpr float kClean = 30.0f, kRough = 14.0f;
                constexpr float kWide  = 15000.0f, kNarrow = 2000.0f;
                float t = (blendSnrDb_ - kRough) / (kClean - kRough);
                t = std::min(1.0f, std::max(0.0f, t));
                float want = wspOn_ ? (kNarrow + t * (kWide - kNarrow)) : kWide;
                /* ★★★ IMS: SUPPRESS THE MULTIPATH THAT CEQ CANNOT CORRECT. CEQ undoes a reflection
                 *      properly, but only above 18 dB MPX S/N — below that a CMA equaliser
                 *      contorts itself around noise and makes things worse, so it correctly
                 *      declines. That left a real hole: between "too weak for CEQ" and "clean",
                 *      NOTHING treated multipath AS multipath. The blend above is steered purely
                 *      by MPX S/N — by NOISE — so a station being fought over by two transmitters
                 *      got the wrong medicine entirely.
                 *  ★★★ WHY THE L-R CORNER IS THE RIGHT LEVER. Multipath is phase distortion, and
                 *      the stereo subcarrier at 38 kHz suffers it far worse than the mono sum:
                 *      L-R is recovered by multiplying against a pilot-derived reference, so a
                 *      phase error there lands directly in the difference signal. Blending toward
                 *      mono therefore SUPPRESSES multipath distortion specifically — it is not a
                 *      general-purpose retreat, it is the treatment that matches the fault.
                 *  ★★ SUPPRESSION IS THE SECOND CHOICE, ALWAYS. When CEQ is engaged it is actually
                 *     CORRECTING the reflection, and throwing stereo away on top of that would be
                 *     paying twice for one fault — so this stands down while CEQ has the job.
                 *  ★ The narrower of the two wants wins, the same rule the IF filter uses: noise
                 *    and multipath are different faults and either is reason enough to blend. */
                /* ★★★ WHERE THIS CAN ACTUALLY BE HEARD, STATED HONESTLY. Below about 14 dB the
                 *      NOISE curve above has already taken L-R to its floor, so on a signal that
                 *      is both weak and reflected this adds nothing measurable — the blend is
                 *      already as far as it goes. The window where IMS is the only thing acting
                 *      is roughly 14-18 dB MPX S/N: above the point where noise-blend backs off,
                 *      below the point where CEQ will take the job. It also acts at ANY S/N when
                 *      NR is switched off, because then nothing else is blending at all.
                 *  ★★ That window is narrow, and it is the truthful description of the feature.
                 *     Do not widen kMpSevere to make the control feel busier: a blend that fires
                 *     on a station that does not need it is a tone control, which is the exact
                 *     mistake the NR curve above was calibrated by ear to avoid. */
                /* ★★★ SAY WHICH CONDITION FAILED, exactly as ceqWhy_ does — and for the same
                 *     reason. "Not acting" is honest but useless on its own: the listener cannot
                 *     tell whether IMS declined, is waiting, or is broken. Stuart, looking at a
                 *     station with 9.5% multipath: "not seeing the IMS status".
                 *  ★ 0 acting · 1 switched off · 2 CEQ has the job · 3 no multipath worth treating
                 *    · 4 the noise blend is already narrower, so IMS would change nothing. */
                if (imsNow_ && multipathValid_ && !ceqEngaged_ && multipathCorr_ > 0.06f) {
                    constexpr float kMpLight = 0.06f, kMpSevere = 0.30f;
                    float m = (multipathCorr_ - kMpLight) / (kMpSevere - kMpLight);
                    m = std::min(1.0f, std::max(0.0f, m));
                    const float mpWant = kWide + m * (kNarrow - kWide);
                    /* ★★★ REPORT ONLY WHAT IMS IS THE REASON FOR. If the noise curve had already
                     *     asked for something narrower, IMS changed nothing — and a readout that
                     *     claimed otherwise would be crediting this control with the blend NR was
                     *     already doing. That is the whole reason it is hard to tell these two
                     *     apart by ear, so the panel must not add to the confusion. */
                    if (mpWant < want) { imsBlendHz_ = mpWant; imsWhy_ = 0; }
                    want = std::min(want, mpWant);
                }
                // ★★★ MOVE SLOWLY. A corner that chases the signal sample-by-sample turns fading
                //     into PUMPING, which listeners notice far more readily than the hiss it is
                //     removing — the same lesson as the audio jitter buffer. Roughly a second.
                lmrHiCutHz_ = glideCorner(lmrHiCutHz_, want, blockSec_);
                if (!std::isfinite(lmrHiCutHz_)) lmrHiCutHz_ = kWide;
            } else if (!weakProcOn_.load(std::memory_order_relaxed)
                       && !imsOn_.load(std::memory_order_relaxed)) {
                // Both switched off by the listener — glide open, because that IS the instruction.
                lmrHiCutHz_ = glideCorner(lmrHiCutHz_, 15000.0f, blockSec_);
            } else {
                // ★★★ HOLD. DO NOT OPEN. This branch used to rush the corner to 15 kHz at full
                //     speed whenever the pilot was not locked — and on a marginal signal the lock
                //     FLICKERS. Every flicker threw the L-R filter wide open, so the moment lock
                //     returned the listener got the entire unfiltered difference band back, hiss
                //     and all: "a couple of times in quick succession I just got a load of treble
                //     come back", at 4-7 dB MPX S/N (Stuart, 2026-08-14) — where the curve is
                //     pinned at its floor and NOTHING should have been moving.
                // ★★ Losing pilot lock is not evidence that the signal improved. It is usually
                //    evidence of the opposite, so the honest response is to keep the treatment we
                //    had and let the normal curve re-decide once there is something to measure.
                //    Reopening on the way DOWN was exactly backwards.
                // ★ The old reasoning — "so the next lock does not start half-shut" — had it the
                //   wrong way round too: on a signal this weak, starting half-shut is right.
            }
            // ★ Applied to the FILTERED L-R (rightBuf_), before the matrix turns L+R/L-R into L/R
            //   — after that point the noise is in both channels and cannot be told from music.
            if (lmrHiCutHz_ < 14000.0f && audFs_ > 0.0) {
                const float dt = (float)(1.0 / audFs_);
                const float rc = 1.0f / (2.0f * (float)M_PI * std::max(lmrHiCutHz_, 200.0f));
                const float a  = dt / (rc + dt);
                float y = lmrHiCutY_;
                for (int i = 0; i < nm; ++i) { y += a * (rightBuf_[i] - y); rightBuf_[i] = y; }
                lmrHiCutY_ = std::isfinite(y) ? y : 0.0f;
            } else {
                /* ★★ BYPASSED, THE STATE FOLLOWS THE SIGNAL — it was zeroed, so the block the corner first
                 *    glided under 14 kHz started its one-pole from 0 V: a step of the programme's whole
                 *    instantaneous level, a −20 dB click on every engagement. Found by test-gain-step's
                 *    no-step twin, 2026-10-19 — the click was in the run WITHOUT the gain step. */
                lmrHiCutY_ = (nm > 0 && std::isfinite(rightBuf_[nm - 1])) ? rightBuf_[nm - 1] : 0.0f;
            }
            const float ramp = (float)(1.0 / (audFs_ * 0.04));   // ~40 ms blend time constant
            stereoBlend_ = stereoMatrixBlend(leftBuf_.data(), rightBuf_.data(),
                                             lprBuf_.data(), lmrBuf_.data(),
                                             nm, stereoBlend_, ramp, target);
            // ★★★ stereoBlend_ IS RECURSIVE STATE — it is fed back into the next block. A NaN
            // in it makes every subsequent sample NaN through `target - e`, which is one of the
            // two ways the FM mute latched. Same treatment as the other IIR states.
            if (!std::isfinite(stereoBlend_)) stereoBlend_ = 0.0f;
            // ★ The audio high-cut, on BOTH channels with the SAME corner. Identical treatment is
            //   not a detail: give L and R different corners and the stereo image shifts with the
            //   signal, which is far more objectionable than the hiss.
            if (audioHiCutHz_ < 14000.0f && audFs_ > 0.0) {
                const float dt = (float)(1.0 / audFs_);
                const float rc = 1.0f / (2.0f * (float)M_PI * std::max(audioHiCutHz_, 500.0f));
                const float a  = dt / (rc + dt);
                float yl = hiCutYL_, yr = hiCutYR_;
                for (int i = 0; i < nm; ++i) {
                    yl += a * (lprBuf_[i] - yl); lprBuf_[i] = yl;
                    yr += a * (lmrBuf_[i] - yr); lmrBuf_[i] = yr;
                }
                hiCutYL_ = std::isfinite(yl) ? yl : 0.0f;
                hiCutYR_ = std::isfinite(yr) ? yr : 0.0f;
            } else if (nm > 0) {   // ★★ bypassed: follow the signal, so engaging is seamless (see lmrHiCutY_)
                hiCutYL_ = std::isfinite(lprBuf_[nm - 1]) ? lprBuf_[nm - 1] : 0.0f;
                hiCutYR_ = std::isfinite(lmrBuf_[nm - 1]) ? lmrBuf_[nm - 1] : 0.0f;
            }
            trace_("matrix_l", lprBuf_.data(), nm);
            trace_("matrix_r", lmrBuf_.data(), nm);
            const bool lk = stereoBlend_ > 0.5f;   // indicator follows audible state
            if (useDeemph_) {                  // off -> skip (tau=0)
                deemph_.process(lprBuf_.data(), nm);
                deemphR_.process(lmrBuf_.data(), nm);
                trace_("deemph_l", lprBuf_.data(), nm);
                trace_("deemph_r", lmrBuf_.data(), nm);
            }
            audioBuf_.resize(resamp_->maxOut(nm));
            rOutBuf_.resize(resampR_->maxOut(nm));
            const int na = resamp_->process(lprBuf_.data(), nm, audioBuf_.data());
            const int nb = resampR_->process(lmrBuf_.data(), nm, rOutBuf_.data());
            const int no = std::min(na, nb);
            if (no > 0) {
                ilvBuf_.resize(no * 2);
                interleave2(audioBuf_.data(), rOutBuf_.data(), ilvBuf_.data(), no);
                // ★★ V12 EXPORT FOR ANALYSIS: WFM stereo has no listener treatment in the pipeline — the block itself
                if (cb_.clean && cleanTap_.load(std::memory_order_relaxed)) cb_.clean(cb_.ctx, ilvBuf_.data(), no, 2, outRate_);
                cb_.audio(cb_.ctx, ilvBuf_.data(), no, 2, outRate_);
            }
            const bool forced = stereoReport_.exchange(false, std::memory_order_relaxed);
            if (cb_.stereo && (lk != lastStereo_ || forced)) { lastStereo_ = lk; cb_.stereo(cb_.ctx, lk); }
        } else {
            // ── Mono post-chain (AM/SSB/CW/NFM + WFM-mono fallback) ───────────
            int nd = nc;
            float* audioIn = demodBuf_.data();
            if (useDeemph_) deemph_.process(demodBuf_.data(), nc);
            if (audioLpf_) {
                lpfBuf_.resize(audioLpf_->maxOut(nc));
                nd = audioLpf_->process(demodBuf_.data(), nc, lpfBuf_.data());
                audioIn = lpfBuf_.data();
            }
            // ★★★ NFM VOICE: 300 Hz - 3 kHz, 6th order each way (see setNfmVoice). Raw skips this and
            //     is byte-for-byte the old path. Re-designed on a rate change or on switching back on,
            //     which also clears the state, so a stale tail never plays into fresh audio.
            if (mode_ == Mode::NFM && nfmVoice_.load(std::memory_order_relaxed) && audFs_ > 0.0 && nd > 0) {
                if (nfmFiltFs_ != audFs_) {
                    static const double kQ6[3] = { 0.5176, 0.7071, 1.9319 };
                    for (int k = 0; k < 3; ++k) {
                        nfmHp_[k].designHp(audFs_, 300.0, kQ6[k]);
                        nfmLp_[k].designLp(audFs_, 3000.0, kQ6[k]);
                    }
                    nfmFiltFs_ = audFs_;
                }
                float* w = const_cast<float*>(audioIn);
                for (int i = 0; i < nd; ++i) {
                    float v = w[i];
                    for (int k = 0; k < 3; ++k) v = nfmHp_[k].step(v);
                    for (int k = 0; k < 3; ++k) v = nfmLp_[k].step(v);
                    w[i] = v;
                }
            } else {
                nfmFiltFs_ = 0.0;   // ★ next time Voice runs it starts from a clean design
            }
            // ★★ AND THE SAME CUT IN MONO — this is the path Stuart was listening on when he found
            //    the hiss that high-blend could not reach. `audioIn` may be lpfBuf_ or demodBuf_
            //    depending on whether the 15 kHz filter ran, so it is written through the pointer.
            if (mode_ == Mode::WFM && audioHiCutHz_ < 14000.0f && audFs_ > 0.0 && nd > 0) {
                const float dt = (float)(1.0 / audFs_);
                const float rc = 1.0f / (2.0f * (float)M_PI * std::max(audioHiCutHz_, 500.0f));
                const float a  = dt / (rc + dt);
                float* w = const_cast<float*>(audioIn);
                float y = hiCutYM_;
                for (int i = 0; i < nd; ++i) { y += a * (w[i] - y); w[i] = y; }
                hiCutYM_ = std::isfinite(y) ? y : 0.0f;
            } else if (nd > 0) {   // ★★ bypassed: follow the signal (see lmrHiCutY_)
                hiCutYM_ = std::isfinite(audioIn[nd - 1]) ? audioIn[nd - 1] : 0.0f;
            }
            /* ★★ V12 SSB / CW AUTO BANDWIDTH — before the AGC, so the AGC levels on what is kept. Off: bypassed
             *  entirely (byte for byte the old path). Switched on: starts from a clean slate. */
            if (apb_ && nd > 0) {
                const bool on = amAutoBw_.load(std::memory_order_relaxed);
                if (on) {
                    if (!apbWasOn_) apb_->retune();
                    apb_->forceEdges(apbForceLo_.load(std::memory_order_relaxed), apbForceHi_.load(std::memory_order_relaxed));
                    if (apbKeep_.load(std::memory_order_relaxed)) apb_->setKeep(300.0f, 2700.0f); else apb_->setKeep(0.0f, 0.0f);   // ★★★ b101
                    apb_->setStyle(amAutoStyle_.load(std::memory_order_relaxed));   // ★★★ b103 CLEANER narrows SSB voice too
                    apb_->process(const_cast<float*>(audioIn), nd);
                }
                apbWasOn_ = on;
                AutoPassband::Status s = on ? apb_->status() : AutoPassband::Status{};
                if (!on) { s.cut = false; s.hiHz = (float)bwHz_; }
                std::lock_guard<std::mutex> lk(amStMtx_); apbSt_ = s;
            }
            if (useAgc_) { agc_.process(audioIn, nd); agc_.guard(); }  // AM/SSB/CW level + anti-clip
            publishNrLevels_(useAgc_ ? agc_.takeMeanGain() : 1.0f);
            trace_("mono_out", audioIn, nd);
            audioBuf_.resize(resamp_->maxOut(nd));
            const int na = resamp_->process(audioIn, nd, audioBuf_.data());
            cleanOut_(audioBuf_.data(), nullptr, na);   // ★★ V12 EXPORT FOR ANALYSIS — before every treatment below
            hetStep_(audioBuf_.data(), nullptr, na);    // ★★ b101 the whistle notch — after the AGC, before the hiss ease and NR
            mainsStep_(audioBuf_.data(), nullptr, na);  // ★★ b101 ELECTRIC NOTCH — next: before the hiss ease, the LMS notch, NR
            hissStep_(audioBuf_.data(), nullptr, na);   // ★★ b101 hiss ease — after the AGC, before any NR (the host's)
            levStep_(lev_, levLive_, sync_.get(), audioBuf_.data(), nullptr, na);   // ★★ b102 the loudness leveller (AM family), last
            if (syncP_) pairTail_(nc, na);              // ★★ b102 the side pair, ready for binauralPair() in the callback
            if (na > 0) cb_.audio(cb_.ctx, audioBuf_.data(), na, 1, outRate_);
            pairN_ = 0;
        }
        // A fault is "in progress" for as long as blocks keep arriving bad; faultSeq_ only
        // moves on a fresh onset, so a reader can tell a new event from a continuing one.
        inFault_ = (faultStage_ != nullptr);
    }
}

void HetNotchDel::operator()(HetNotch* p) const { delete p; }

/** ★★ b101 THE WHISTLE NOTCH (het_notch.h). The channel IQ, as the demodulator is about to see it — the AM family only, while
 *  the listener has it on. */
/** ★★ b102 THE BINAURAL AM COHERENCE HISS FILTER (binaural_coherence.h) — Stronger, ALWAYS ON as part of Binaural AM (Stuart
 *  12-05: "its very subtle so I'd say go for stronger"), no control of its own. Built only for a binaural chain (the own
 *  pipeline's setBinauralAm, the shared dial's side pair), so no other mode, and never the mono, can reach it. */
std::unique_ptr<BinauralCoherence> RxPipeline::makeBinCoh_(int rate) {
    auto c = std::make_unique<BinauralCoherence>(rate);
    c->setMode(BinauralCoherence::sShipMode);   // ★★ b102 the SIDE BLEND (Stuart 12-05: "only work on the hiss like the FM L+R blend")
    c->setBinauralAmChain(true);
    return c;
}
/** Runs it on the two ears at the output rate, LAST (after the hiss ease), fed the detector's carrier envelope for the fade
 *  guard. A rate change (never expected mid-chain) reconfigures it. */
void RxPipeline::cohStep_(BinauralCoherence* c, const SyncAm* s, float* l, float* r, int n) {
    if (!c || n <= 0 || binCohOff_.load(std::memory_order_relaxed)) return;
    if (c->rate() != outRate_) { c->configure(outRate_); c->setMode(BinauralCoherence::sShipMode); c->setBinauralAmChain(true); }
    if (s) {
        const float e = s->carrierEnvelope(); c->setCarrierDb(e > 0.0f ? 20.0f * std::log10(e) : NAN);
        if (c->isComparator()) { const auto st = s->status(); c->setEarEdgesHz(st.appLoHz, st.appHiHz); }   // ★★ AUTO BW: an ear cut is empty, not clean
    }
    c->process(l, r, n);
}

/** ★★ b102 THE PROGRAMME LOUDNESS LEVELLER (loudness_leveller.h) — one slow, gentle volume number per station, LAST in the
 *  pipeline's chain: after the AGC (it never fights it: the AGC is done before it looks), the whistle / electric notches,
 *  the hiss ease and the Binaural AM coherence filter (they see the station exactly as before), and BEFORE the listener's
 *  NR, which the host runs after the callback — the NR is told this gain with the AGC's (audioGainDb), so its noise
 *  estimate moves with it in the same frame (VoiceNR::compensateGain_).
 *  The listening modes only: the AM family (fade guard on the carrier), SSB and CW (held between overs and on an empty
 *  channel: the audio before the AGC against its floor), NFM VOICE (a quieted carrier only). NOT WFM, NFM RAW (data),
 *  DAB, DRM, FreeDV — none of them reach this (their audio is not this branch's, or the kind is Off).
 *  The same object type, the same place, on every path that makes listener audio: the own pipeline (mono, Binaural AM,
 *  AM stereo — one gain on both ears) and the shared dial's binaural pair (its own instance, as the coherence filter). Out
 *  of those modes, or with the bench switch: not one sample is touched, and the state is forgotten. A decoder reading
 *  this receiver (the hiss ease's hold): unity, untouched. */
LoudnessLeveller::Kind RxPipeline::levKind_() const {
    if (isAmFamily(mode_)) return LoudnessLeveller::Kind::Am;
    if (mode_ == Mode::SSB_USB || mode_ == Mode::SSB_LSB || mode_ == Mode::CW) return LoudnessLeveller::Kind::Voice;
    if (mode_ == Mode::NFM && nfmVoice_.load(std::memory_order_relaxed)) return LoudnessLeveller::Kind::Nfm;
    return LoudnessLeveller::Kind::Off;
}
void RxPipeline::levStep_(LoudnessLeveller& lv, bool& live, const SyncAm* s, float* l, float* r, int n) {
    const bool own = &lv == &lev_;
    const LoudnessLeveller::Kind kind = levKind_();
    if (kind == LoudnessLeveller::Kind::Off || n <= 0 || levOff_.load(std::memory_order_relaxed)) {
        if (live) { lv.reset(); live = false; }
        if (own) { levGainDb_.store(0.0f, std::memory_order_relaxed); levLufs_.store(NAN, std::memory_order_relaxed); levState_.store(0, std::memory_order_relaxed); }
        return;
    }
    if (lv.rate() != outRate_) lv.configure(outRate_);
    lv.setKind(kind);
    if (s && kind == LoudnessLeveller::Kind::Am) { const float e = s->carrierEnvelope(); lv.setCarrierDb(e > 0.0f ? 20.0f * std::log10(e) : NAN); }
    else lv.setCarrierDb(NAN);
    const bool snrOff = snrPkOff_.load(std::memory_order_relaxed);
    // ★★★ b102 the AM boost cap judges the PROGRAMME SNR (display scale, dispSnrForDsp_ — as curve D); SSB / NFM never read it
    lv.setSnrDb(snrOff ? NAN : kind == LoudnessLeveller::Kind::Am ? dispSnrForDsp_() : snrPk_.snrDb());
    lv.setChanSnrDb(snrOff ? NAN : snrPk_.chanSnrDb());
    if (own) lv.setAgcGainDb(audioGainDb_.load(std::memory_order_relaxed));   // this block's AGC gain (published before)
    lv.setHold(hissHold_.load(std::memory_order_relaxed));
    // ★ the whistle notch's estimate (a shared dial's per-listener OFF adds it back) gets the same gain, so
    //   "output + estimate" is still the un-notched audio
    float* also = nullptr;
    if (own && !r && hetEst_ && hetEstN_ == n) {
        hetEstLev_.assign(hetEst_, hetEst_ + n);
        also = hetEstLev_.data(); hetEst_ = also;
    }
    lv.process(l, r, n, also);
    live = true;
    if (own) {
        const float g = lv.gainDb();
        // ★ the NR's input-gain readout carries this gain too (published for this block before the leveller ran)
        audioGainDb_.store(audioGainDb_.load(std::memory_order_relaxed) + g, std::memory_order_relaxed);
        levGainDb_.store(g, std::memory_order_relaxed);
        levLufs_.store(lv.levelLufs(), std::memory_order_relaxed);
        levState_.store((lv.held() ? 1 : 0) | (lv.fast() ? 2 : 0), std::memory_order_relaxed);
    }
}

/** ★★ b102 THE SIDE PAIR'S TAIL — b101 Binaural AM's two-channel tail (the AM-stereo branch above) on the second detector's
 *  L/R, with its own instances throughout: ONE linked AGC (the louder ear's gain on both), the resamplers, the whistle
 *  notch, the electric notch, the hiss ease. Ends in pairIlv_ with the MONO's frame count (same rate, same input count:
 *  the resamplers agree; were they ever to differ the pair is skipped for that block). */
void RxPipeline::pairTail_(int nc, int monoN) {
    pairN_ = 0;
    if (!syncP_ || !resampPL_ || !resampPR_ || nc <= 0) return;
    float* l = pairL_.data(); float* r = pairR_.data();
    pairLink_.resize((size_t)nc);
    for (int i = 0; i < nc; ++i) pairLink_[i] = std::max(std::fabs(l[i]), std::fabs(r[i]));
    agcP_.gainsFor(pairLink_.data(), nc);
    for (int i = 0; i < nc; ++i) { l[i] *= pairLink_[i]; r[i] *= pairLink_[i]; }
    agcP_.guard();
    {   // ★★ b102 the pair's own gain readout (the NR on its ears must follow this, not the mono's AGC)
        float gp = agcP_.takeMeanGain();
        if (syncP_) gp *= syncP_->levelGain();
        const float gdbP = gp > 0.0f ? 20.0f * std::log10(gp) : 0.0f;
        pairAudioGainDb_.store(std::isfinite(gdbP) ? gdbP : 0.0f, std::memory_order_relaxed);
    }
    pairOutL_.resize(resampPL_->maxOut(nc)); pairOutR_.resize(resampPR_->maxOut(nc));
    const int na = resampPL_->process(l, nc, pairOutL_.data());
    const int nb = resampPR_->process(r, nc, pairOutR_.data());
    const int no = std::min(na, nb);
    if (no <= 0 || no != monoN) return;
    float* L = pairOutL_.data(); float* R = pairOutR_.data();
    if (hetOn_.load(std::memory_order_relaxed) && hetP_) {
        // ★ the sides as hetStep_ sets them for b101's Binaural AM on the listener's own pipeline (the pair IS that)
        hetP_->setSides(mode_ == Mode::SAM_U || mode_ == Mode::ECSS_U ? HetNotch::Sides::Upper
                      : mode_ == Mode::SAM_L || mode_ == Mode::ECSS_L ? HetNotch::Sides::Lower : HetNotch::Sides::Both);
        hetP_->setAudioEdgeHz((float)audioEdgeHz(mode_, bwHz_));
        hetP_->process(L, R, no);
        hetPLive_ = true;
    } else if (hetPLive_) { if (hetP_) hetP_->reset(); hetPLive_ = false; }
    const bool mainsWant = mainsOn_.load(std::memory_order_relaxed) && !hissHold_.load(std::memory_order_relaxed);
    if (mainsWant) {
        if (!mainsP_) { mainsP_.reset(new MainsNotch()); mainsP_->configure((double)outRate_); }
        mainsP_->setGridHz(mainsGrid_.load(std::memory_order_relaxed));
        mainsP_->setWide(true);
        mainsP_->process(L, R, no);
        mainsPLive_ = true;
    } else if (mainsPLive_) { if (mainsP_) mainsP_->reset(); mainsPLive_ = false; }
    if (hissOn_.load(std::memory_order_relaxed) && !snrPkOff_.load(std::memory_order_relaxed)) {
        if (hissP_.rate() != (double)outRate_) hissP_.configure((double)outRate_);
        hissP_.setFamily(HissEase::Family::Music);
        hissP_.setHold(hissHold_.load(std::memory_order_relaxed));
        hissP_.setSnrDb(dispSnrForDsp_());   // ★★★ b102 the programme SNR, as hissStep_
        hissP_.process(L, no, true, R);
    } else if (hissP_.family() != HissEase::Family::Off) hissP_.setFamily(HissEase::Family::Off);
    cohStep_(binCohP_.get(), syncP_.get(), L, R, no);   // ★★ b102 the coherence hiss filter — as on the own pipeline
    widthStep_(widthP_, L, R, no);   // ★★★ b103 the width's treble cut — as on the own pipeline
    levStep_(levP_, levPLive_, syncP_.get(), L, R, no);
    if (levPLive_) pairAudioGainDb_.store(pairAudioGainDb_.load(std::memory_order_relaxed) + levP_.gainDb(), std::memory_order_relaxed);   // ★★ b102 the loudness leveller, last — as on the own pipeline
    pairIlv_.resize((size_t)no * 2);
    interleave2(L, R, pairIlv_.data(), no);
    pairN_ = no;
}

/** ★★ V12 EXPORT FOR ANALYSIS — the clean tap (Callbacks::clean): this block as it leaves the resampler, before the whistle
 *  notch, ELECTRIC NOTCH, the hiss ease and everything after. Mono: the block as it is (no copy). Two ears: interleaved into
 *  its own buffer — the treatments below run in place on audioBuf_ / rOutBuf_. */
void RxPipeline::cleanOut_(const float* l, const float* r, int n) {
    if (!cb_.clean || n <= 0 || !cleanTap_.load(std::memory_order_relaxed)) return;
    if (!r) { cb_.clean(cb_.ctx, l, n, 1, outRate_); return; }
    cleanIlv_.resize((size_t)n * 2);
    interleave2(l, r, cleanIlv_.data(), n);
    cb_.clean(cb_.ctx, cleanIlv_.data(), n, 2, outRate_);
}

void RxPipeline::hetFeed_(const cf32* ch, int nc) {
    if (!hetOn_.load(std::memory_order_relaxed) || !isAmFamily(mode_) || nc <= 0 || chFs_ <= 0.0) return;
    if (!het_) { het_.reset(new HetNotch()); het_->configure((double)outRate_); }
    if (hetRetune_.exchange(false, std::memory_order_relaxed)) het_->reset();
    het_->feedIq(ch, nc, chFs_);
    hetLive_ = true;
}
/** …and the audio about to be handed to the callback (after the AGC and the resampler, before the hiss ease and any NR).
 *  Off, or out of the AM family: not one sample is touched, and the state is forgotten. */
void RxPipeline::hetStep_(float* l, float* r, int n) {
    hetEstN_ = 0; hetEst_ = nullptr;
    if (!hetOn_.load(std::memory_order_relaxed) || !isAmFamily(mode_) || !het_ || n <= 0) {
        if (hetLive_) {
            if (het_) het_->reset();
            hetLive_ = false;
            hetHz_.store(0.0f, std::memory_order_relaxed); hetTones_.store(0, std::memory_order_relaxed);
        }
        return;
    }
    if (hetRetune_.exchange(false, std::memory_order_relaxed)) het_->reset();
    het_->setSides(mode_ == Mode::SAM_U || mode_ == Mode::ECSS_U ? HetNotch::Sides::Upper
                 : mode_ == Mode::SAM_L || mode_ == Mode::ECSS_L ? HetNotch::Sides::Lower : HetNotch::Sides::Both);
    het_->setAudioEdgeHz((float)audioEdgeHz(mode_, bwHz_));   // the listener's width (AUTO only ever narrows inside it)
    if (het_->process(l, r, n) && !r) { hetEst_ = het_->estimate(); hetEstN_ = n; }
    hetHz_.store(het_->strongestHz(), std::memory_order_relaxed);
    hetTones_.store(het_->activeTones(), std::memory_order_relaxed);
}

void MainsNotchDel::operator()(MainsNotch* p) const { delete p; }

/** ★★ b101 ELECTRIC NOTCH (mains_notch.h) on the block about to be handed to the callback — after the whistle notch, before
 *  the hiss ease and anything the host runs (the LMS auto notch, NR), so neither of those spends itself on a mains line.
 *  Voice listening only: the AM family and SSB. Off, out of those modes, or while a decoder reads this receiver (the hiss
 *  ease's hold: data tones are never touched): not one sample is touched, and the state is forgotten. */
/** ★★★ b103 BINAURAL WIDTH TREBLE CUT (width_shelf.h): the side (L−R) shelved −20 dB above 1.2 kHz, the centre untouched.
 *  After the coherence filter (and the host's MID NR is gain on the centre that the side follows — the shelf, linear,
 *  commutes with it). Bench: VIBE_NO_WIDTHCUT=1. */
void RxPipeline::widthStep_(WidthShelf& w, float* l, float* r, int n) {
    static const bool off = std::getenv("VIBE_NO_WIDTHCUT") != nullptr;
    if (off || !r || n <= 0) return;
    if (w.rate() != (double)outRate_) w.configure((double)outRate_);
    w.process(l, r, n);
}

void RxPipeline::mainsStep_(float* l, float* r, int n) {
    const bool want = mainsOn_.load(std::memory_order_relaxed) && n > 0 && !hissHold_.load(std::memory_order_relaxed)
                   && (isAmFamily(mode_) || mode_ == Mode::SSB_USB || mode_ == Mode::SSB_LSB);
    if (!want) {
        if (mainsLive_) { if (mains_) mains_->reset(); mainsLive_ = false; mainsActive_.store(0, std::memory_order_relaxed); }
        return;
    }
    if (!mains_) { mains_.reset(new MainsNotch()); mains_->configure((double)outRate_); mainsRate_ = outRate_; }
    if (mainsRate_ != outRate_) { mains_->configure((double)outRate_); mainsRate_ = outRate_; }
    mains_->setGridHz(mainsGrid_.load(std::memory_order_relaxed));
    mains_->setWide(isAmFamily(mode_));   // ★★ v2: the AM family's hum rides the carrier, fading and wandering — the wide band-stop
    if (mainsRetune_.exchange(false, std::memory_order_relaxed)) mains_->reset();
    mains_->process(l, r, n);
    mainsLive_ = true;
    mainsActive_.store(mains_->activeHarmonics(), std::memory_order_relaxed);
}

/** ★★ b101 HISS EASE (hiss_ease.h) on the block about to be handed to the audio callback, at the output rate. The
 *  listener's switch applies it; a shared dial's advisory mode only tracks it (each client applies its own from the side
 *  info). Neither: nothing runs and the readout is 0 dB. Off-family modes (WFM, NFM RAW, CW) cost one compare.
 *  ★★ NFM VOICE (12-04) reads the CHANNEL SNR, referred to 12.5 kHz (HissEase::kNfm): the display SNR's peak bin sinks
 *  as the deviation spreads the carrier; the channel SNR is the carrier-to-noise the discriminator's quieting follows.
 *  ★★★ b102 THE AM FAMILY reads the PROGRAMME SNR (ProgrammeSnrMeter, Stuart 12-05: "switch it to programme please as that
 *  is what it needs to work on") + kProgDispOffDb — the curve stays on the display scale it was set on, and Caroline 648
 *  as captured gets the same −3.9 dB; a strong carrier over a weak programme now gets the cut a weak station gets. SSB /
 *  NFM / modes without a programme reading: exactly as before (dispSnrForDsp_ is the display SNR there). */
void RxPipeline::hissStep_(float* l, float* r, int n) {
    const bool on = hissOn_.load(std::memory_order_relaxed), adv = hissAdvise_.load(std::memory_order_relaxed);
    const HissEase::Family fam = hissFamily(mode_, nfmVoice_.load(std::memory_order_relaxed));
    if ((!on && !adv) || fam == HissEase::Family::Off || n <= 0) {
        if (hiss_.gainDb() != 0.0f || hiss_.family() != HissEase::Family::Off) hiss_.setFamily(HissEase::Family::Off);
        hissDb_.store(0.0f, std::memory_order_relaxed);
        hissCorner_.store(fam == HissEase::Family::Off ? 0.0f : HissEase::curveOf(fam)->cornerHz, std::memory_order_relaxed);
        return;
    }
    if (hiss_.rate() != (double)outRate_) hiss_.configure((double)outRate_);
    hiss_.setFamily(fam);
    if (hissRetune_.exchange(false, std::memory_order_relaxed)) hiss_.reset();
    hiss_.setHold(hissHold_.load(std::memory_order_relaxed));
    if (snrPkOff_.load(std::memory_order_relaxed)) hiss_.setSnrDb(NAN);
    else if (fam == HissEase::Family::Nfm) {
        const float ch = snrPk_.chanSnrDb();
        hiss_.setSnrDb(std::isfinite(ch) ? ch + (float)(10.0 * std::log10(std::max(1000.0, bwHz_) / HissEase::kNfmRefBwHz)) : NAN);
    } else hiss_.setSnrDb(dispSnrForDsp_());   // ★★★ b102 AM: the PROGRAMME SNR on the display scale (else the display SNR)
    hiss_.process(l, n, on, r);
    hissDb_.store(hiss_.gainDb(), std::memory_order_relaxed);
    hissCorner_.store(hiss_.cornerHz(), std::memory_order_relaxed);
}

/* ★★★ 12-11 WFM's CHANNEL SNR — `sig.snr` in WFM, what Adaptive NR follows (Stuart: Radio 1 99.7 on the Pi 500 V4 read
 *  47 / 37 / 25 dB at three zooms and then "swung wildly" at one, with the AGC still — the host's estimate came off the
 *  WATERFALL's bins, which move with every zoom, span and FFT size, and only the AM family had a meter of its own).
 *  The MPX GAP: the 15–19 kHz slot of the demodulated multiplex carries nothing by construction (mono audio stops at 15 kHz,
 *  the pilot is at 19 — MpxNoiseMeter's five-section band-pass keeps its skirts out), so what is there is the hiss, in the
 *  domain the listener hears it. Against FULL deviation, not the pilot (the panel's MPX S/N): the discriminator's output
 *  is in deviation units whatever the RF level (75 kHz = 1), so this needs no pilot — mono, stereo, pirates, no RDS — and
 *  it keeps going on a weak signal, where it just falls (below FM threshold the clicks count too: that is what is heard).
 *  ✓ zoom-proof: it is this listener's own demodulator; ✓ the same on a ClientDsp and the shared dial (both are an
 *  RxPipeline); ✓ free: MpxNoiseMeter already runs for every WFM listener (the stereo blend and the high-cut read it).
 *  Smoothing: the window powers (32 ms each) through a one-pole in POWER — τ 0.2 s when the noise rises (a fade: Adaptive
 *  NR must follow it within its own 0.25 s), 0.8 s when it falls (no pumping) — published after 0.5 s of a station, on
 *  the C/N scale (− kFmGapCnDb: a clean WFM signal then reads its C/N in the passband, mono or stereo). */
/* ★★★ 12-11 THE HOLD THROUGH A FRONT-END STEP (Stuart, Pi 500 V4: "zoom in rapidly and it drops to a low dB, then it
 *  recovers"). On an RTL the tuner's IF filter follows the zoom and VibeClarity re-centres the tuner under the view; each
 *  write (and every gain step) puts a few ms of garbage into the IQ — the R82xx re-locks its PLL as it sets the filter — and
 *  the discriminator turns that into a burst of wideband noise that fills the 15–19 kHz gap. τ 0.2 s up read it within one
 *  window, τ 0.8 s down took ~1–2 s to give it back, and rapid zooming chained them.
 *  The host already says when its front end moves: noteGainStep() (every gain write, and — 12-11 — every IF-filter, centre
 *  and rate write: the shim folds g_frontEndSteps into the same guard, 0.3 s after the write is stamped on the capture) and
 *  noteInputGap() (a hole). While either is in force the gap windows are DROPPED (not averaged) and the published figure
 *  stays where it was. A hole holds kFmGapHoleHoldSec.
 *  ★★ NEVER HIDES A REAL FADE: only those host events hold it, and an episode holds at most kFmGapMaxHoldSec in total —
 *     past that (holds still coming, e.g. VibeAGC stepping or a long rapid zoom) it measures through them as before, until
 *     kFmGapQuietSec passes with no event at all. vibeserver/test-wfm-chan-snr §9. */
bool RxPipeline::fmGapHoldNow_(bool gap, bool gainGuard, int nc) {
    const double sec = chFs_ > 0.0 ? nc / chFs_ : 0.0;
    if (gap && chFs_ > 0.0) fmGapHoleLeft_ = std::max(fmGapHoleLeft_, (long)(kFmGapHoleHoldSec * chFs_));
    const bool trig = gainGuard || fmGapHoleLeft_ > 0;
    if (fmGapHoleLeft_ > 0) fmGapHoleLeft_ = std::max(0L, fmGapHoleLeft_ - (long)nc);
    if (!trig) {
        fmGapQuietSec_ += sec;
        if (fmGapQuietSec_ >= kFmGapQuietSec) fmGapHeldSec_ = 0.0;
        return false;
    }
    fmGapQuietSec_ = 0.0;
    if (fmGapHeldSec_ >= kFmGapMaxHoldSec) return false;   // ★ the cap: measure through it
    fmGapHeldSec_ += sec;
    fmGapHolds_.fetch_add(1, std::memory_order_relaxed);
    return true;
}

void RxPipeline::fmGapStep_(bool hold) {
    if (fmGapRestart_.exchange(false, std::memory_order_relaxed)) {
        fmGapP_ = 0.0; fmGapSec_ = 0.0; fmHiP_ = 0.0; fmHiAt_ = 0.0;
        { double d; fmHi_.take(d); }
        fmGapSnr_.store(NAN, std::memory_order_relaxed); fmGapRaw_.store(NAN, std::memory_order_relaxed);
        double drop; mpxNoise_.take(drop);
    }
    if (!mpxNoise_.ready()) return;
    double sum = 0.0;
    const int k = mpxNoise_.take(sum);
    double hSum = 0.0;
    const int hk = fmHi_.take(hSum);
    if (hold) return;   // ★ 12-11 a front-end step's windows are dropped; the published figure stays (fmGapHoldNow_)
    if (k <= 0 || !(sum > 0.0) || !std::isfinite(sum)) return;
    for (int i = 0; i < k; ++i) {   // each window in turn (a big call holds several)
        const double p = sum / k;
        if (!(fmGapP_ > 0.0)) fmGapP_ = p;
        else {
            // ★ the first 0.6 s of a station: τ 0.1 s both ways — the demodulator's start-up transient fills the gap, and
            //   at τ 0.8 s down it took ~3 s to clear (a strong station climbed 26 → 34 dB after every tune)
            const double kk = fmGapSec_ < 0.6 ? 0.274 : (p > fmGapP_ ? 0.148 : 0.039);   // 1 − e^(−0.032/τ): τ 0.1 / 0.2 up / 0.8 down
            fmGapP_ += kk * (p - fmGapP_);
        }
        fmGapSec_ += kMeterWindowSec;
    }
    // ★★★ 12-11 the upper gap's readings (one per shadow stretch, ~0.13 s apart): the same one-pole, per elapsed time
    if (hk > 0 && hSum > 0.0 && std::isfinite(hSum)) {
        const double p = hSum / hk;
        if (!(fmHiP_ > 0.0)) fmHiP_ = p;
        else {
            const double dt = std::max((double)kMeterWindowSec, fmGapSec_ - fmHiAt_);
            const double tau = fmGapSec_ < 0.6 ? 0.1 : (p > fmHiP_ ? 0.2 : 0.8);
            fmHiP_ += (1.0 - std::exp(-dt / tau)) * (p - fmHiP_);
        }
        fmHiAt_ = fmGapSec_;
    }
    if (fmGapSec_ < 0.5) return;
    /* ★★ THE PILOT'S OWN LEAK OUT. The band-pass at 17 kHz still passes the 19 kHz pilot ~34 dB down (powerGainAt) — the
     *  ceiling the panel's MPX S/N sits on (Radio 1 "locked at 34"), and with a 10 % pilot it held this figure under a C/N
     *  of ~20 dB on a stereo station whatever the signal. The pilot is a steady tone the PLL measures (lockAmp = its
     *  amplitude, 75 kHz = 1), so its leak is known — A²/2 · |H(19 kHz)|² — and comes off the power; at most 13 dB of it
     *  (an estimate a few % out must never leave "no noise"). A mono station, or no pilot: nothing taken. */
    const double a = std::fabs((double)pll_.lockAmp());
    const double leak = 0.5 * a * a * mpxNoise_.powerGainAt(19000.0);
    const double noiseLo = std::max(fmGapP_ - leak, 0.05 * fmGapP_);
    /* ★★★ 12-11 THE TWO GAPS (MpxUpperGap::combine): hiss is in both, on the same scale once the f² slope is out (fmHiCal_);
     *  a processor's clipper products are in 15–19 kHz only — so when the upper gap says the RF is clean, they no longer
     *  read as noise. No upper reading (a narrow listener width, a slow rate, none yet): the 15–19 kHz gap alone. */
    static_assert(MpxUpperGap::kCnDb == (double)kFmGapCnDb, "one C/N scale");
    static_assert(WfmBinsMeter::kMaxHoldSec == kFmGapMaxHoldSec && WfmBinsMeter::kQuietSec == kFmGapQuietSec
                  && WfmBinsMeter::kHoleHoldSec == kFmGapHoleHoldSec, "one front-end hold rule");
    const double noiseHi = fmHiP_ > 0.0 && fmHiCal_ > 0.0 ? fmHiP_ / fmHiCal_ : 0.0;
    const double noise = MpxUpperGap::combine(noiseLo, noiseHi);
    fmGapLoRaw_.store((float)(-10.0 * std::log10(noiseLo)), std::memory_order_relaxed);
    fmGapHiRaw_.store(noiseHi > 0.0 ? (float)(-10.0 * std::log10(noiseHi)) : NAN, std::memory_order_relaxed);
    const float raw = (float)(-10.0 * std::log10(noise));
    fmGapRaw_.store(raw, std::memory_order_relaxed);
    fmGapSnr_.store(std::max(0.0f, std::min(SnrPeakMeter::kMaxDb, raw - kFmGapCnDb)), std::memory_order_relaxed);
}

/** ★★ The NR's readouts for the block about to be handed to the audio callback (audioGainDb / carrierDb). */
void RxPipeline::publishNrLevels_(float agcGain) {
    const bool amFam = isAmFamily(mode_);
    float g = agcGain;
    float car = NAN;
    if (amFam && sync_) {
        g *= sync_->levelGain();
        const float lv = sync_->carrierLevel();
        car = lv > 0.0f ? 20.0f * std::log10(lv) : -200.0f;
    }
    const float gdb = g > 0.0f ? 20.0f * std::log10(g) : 0.0f;
    audioGainDb_.store(std::isfinite(gdb) ? gdb : 0.0f, std::memory_order_relaxed);
    carrierDb_.store(car, std::memory_order_relaxed);
}

void RxPipeline::stop() {
    meas_.stop();
    stopDemodThread_();
    stopSpecThread_();
    cfft_.reset(); zoom_.reset(); decs_.clear(); am_.reset(); sync_.reset(); syncP_.reset(); resamp_.reset();
}

/** Thread-safe request; the DSP thread applies it in feed(). Only a CHANGE marks dirty, so a
 *  client that resends its view every frame does not rebuild filters 20 times a second. */
void RxPipeline::setZoomView(double offsetHz, double spanHz, double rateHz) {
    if (rateHz > 0.0) {
        const double old = zoomRateReq_.exchange(rateHz, std::memory_order_relaxed);
        if (old != rateHz) zoomDirty_.store(true, std::memory_order_release);
    }
    if (spanHz <= 0.0) {
        if (zoomSpanReq_.exchange(0.0, std::memory_order_relaxed) != 0.0)
            zoomDirty_.store(true, std::memory_order_release);
        return;
    }
    const double oldOff  = zoomOffReq_.exchange(offsetHz, std::memory_order_relaxed);
    const double oldSpan = zoomSpanReq_.exchange(spanHz,  std::memory_order_relaxed);
    if (oldOff != offsetHz || oldSpan != spanHz)
        zoomDirty_.store(true, std::memory_order_release);
}

} // namespace vibedsp
