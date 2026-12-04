// Airspy HF+ capture source (HF+ Discovery, HF+ Dual Port) for VibeServer.
//
// ★★ THIS ONE IS GENUINELY BUNDLED, and that is the difference from the RSP. libairspyhf is
// BSD-3-Clause and ships a static archive, so it links straight into the binary: plug the
// radio in and it works, with nothing for the user to install. SdrplaySource has to dlopen a
// closed-source dylib that the user installs separately, which is why it carries all the
// "is the API even present" machinery this file does not need.
//
// ★ NOT the same library as an Airspy R2 or Mini. Those speak libairspy, which is a different
// API, GPL-2.0, and deprecated upstream after its code was relicensed. Supporting them is a
// separate decision, not a small extension of this file.
//
// Three differences from librtlsdr shape the code here:
//   1. Samples arrive as INTERLEAVED COMPLEX FLOAT, already scaled to roughly +/-1. The dongle
//      and RSP paths both hand the shim int16, so this one feeds the cf32 path directly rather
//      than quantising down and back up again.
//   2. Streaming is a callback started with airspyhf_start(), not a blocking read loop.
//   3. Gain is not a single index: an HF+ has a switchable +6 dB LNA, a 0-48 dB attenuator in
//      6 dB steps, and its own AGC with a low/high threshold. See setGainTenthDb for how the
//      one slider every client already has is mapped onto that.
//
// ★ COVERAGE HAS A HOLE IN IT. An HF+ Discovery tunes 0.5 kHz - 31 MHz and 60 - 260 MHz, and
// NOTHING between: 31-60 MHz is not a weak spot, it is absent. Anything offering a dial has to
// know that, or it will silently sit on a dead frequency. See tuneRangeContains().
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>
#include "vibe_airspyhf_fw.h"   // ★ b100 the firmware rules: R6's rates and crop (pure, tested without a radio)

namespace vibe {

class AirspyHfSource {
public:
    /** Interleaved complex float IQ, +/-1.0 nominal — the engine's native format. */
    using IqSink = std::function<void(const float* interleavedIq, int sampleCount)>;

    AirspyHfSource();
    ~AirspyHfSource();
    AirspyHfSource(const AirspyHfSource&) = delete;
    AirspyHfSource& operator=(const AirspyHfSource&) = delete;

    /** How many HF+ radios are attached. Cheap, and safe to call with none. */
    static int  deviceCount();
    /** Display name for the picker, e.g. "Airspy HF+ (0x1234ABCD)". "" if there is no such
     *  device. ★ The serial is part of the name because two HF+ units are otherwise
     *  indistinguishable, and an operator with two needs to know which one they picked. */
    static std::string deviceName(int index);

    /** ★ THE TUNING HOLE, as a predicate. 31-60 MHz does not exist on this hardware, so a
     *  caller must be able to ASK rather than discover it as silence. */
    static bool tuneRangeContains(double hz);

    bool open(int index, double sampleRateHz, double centreHz, int gainTenthDb, std::string& err);
    /** ★★ OPEN AN ALREADY-OPEN USB FILE DESCRIPTOR — the only way in on Android, where
     *  UsbManager hands you an fd and forbids enumeration entirely. Needs the vendored
     *  libairspyhf (VIBE_AIRSPYHF_HAS_FD); Homebrew's build has no such entry point, so this
     *  fails cleanly on a desktop rather than pretending.
     *  ★ We open on our OWN dup() of `fd` and close it ourselves (2026-10-05); the caller keeps and
     *    closes its own descriptor whenever it likes. See dupForLibusb in the .cpp. */
    bool openFd(int fd, double sampleRateHz, double centreHz, int gainTenthDb, std::string& err);
    void close();
    bool isOpen() const { return open_; }
    /** True once this source has been opened from a USB descriptor (Android) — it stays true after
     *  a close, because such a radio can only ever come back through a fresh descriptor. */
    bool fdOpened() const { return fdOpened_; }

    void setSink(IqSink sink) { sink_ = std::move(sink); }
    bool start(std::string& err);
    void stop();

    void setFrequency(double hz);
    /** The sample rates THIS radio offers, ascending. Enumerated from the device rather than
     *  assumed: an HF+ Discovery tops out around 912 kHz where a dongle does 2.4 MSPS, so a
     *  hard-coded list would offer rates it cannot do. Empty until open(). */
    const std::vector<uint32_t>& sampleRates() const { return rates_; }
    /** Nearest supported rate to `hz` — the picker offers only real ones, but a saved
     *  preference from a different radio can still ask for something impossible. */
    uint32_t nearestRate(double hz) const;
    bool setSampleRate(double hz);
    /** ★★ b100 THE RATE THIS HANDLE RUNS AT — the one every request resolves to (setSampleRate). The DSP must be built
     *  for THIS, never for nearestRate(request): on a radio pinned to one rate the two differ. 0 before an open. */
    uint32_t rateInForce() const { return hwRate_ ? hwRate_ : runRate_; }

    /** ★★★ b100 THE FIRMWARE, read from the radio at open (airspyhf_version_string_read) — see vibe_airspyhf_fw.h.
     *  Unreadable = `known` false = the old rules. `firmwareR6()` is cached for the shim's crop, which asks per frame.
     *  ★ Copies under their own small lock: a reopen rewrites them while hwinfo reads them from another thread. */
    ahffw::Fw firmware() const { std::lock_guard<std::mutex> lk(infoMtx_); return fw_; }
    bool firmwareR6() const { return fwR6_.load(std::memory_order_relaxed); }
    /** The choice made at open: its rate, why, and (R6 only) what Automatic picks. */
    ahffw::Choice rateChoice() const { std::lock_guard<std::mutex> lk(infoMtx_); return choice_; }
    /** ★ What the owner may pick (R6 only — widest first); EMPTY on older firmware, where there is no choice to draw. */
    /** ★★ b100 DEVELOPER SWITCH, FIRMWARE R6 ONLY: the library's host-side IQ correction (its image balancer) on/off —
     *  the IF shift and fine tuning stay. For the A/B in docs/v12/AIRSPY-HF-R6.md; the default stays ON until that
     *  measurement decides. Set by VIBE_AHF_HOST_IQ=0 in the environment (read at every open) or live by the admin's
     *  {"type":"ahf_control","hostIq":0|1}. Refused (false) on older firmware or a library without the switch. */
    bool setHostIqCorrection(bool on);
    bool hostIqCorrection() const { return hostIq_.load(std::memory_order_relaxed); }
    std::vector<uint32_t> rateOffer() const {
        std::lock_guard<std::mutex> lk(infoMtx_);
        return fwR6_.load(std::memory_order_relaxed) ? ahffw::r6Offer(rates_) : std::vector<uint32_t>{};
    }

    /** ★ The single gain slider every client already has, mapped onto this radio's controls.
     *  See the note in the .cpp: it drives the ATTENUATOR, because on an HF+ the useful range
     *  is attenuation rather than gain. Negative = let the radio's own AGC decide. */
    void setGainTenthDb(int tenthDb);

    // ── HF+ specific, surfaced only when one of these is the running radio ────
    // ★ NOTE ON NAMING: libairspyhf calls these hf_agc / hf_att / hf_lna, but the "hf" is the
    // PRODUCT (HF+), not the HF band — every one of them acts on the whole device and works
    // identically in the 60-260 MHz window. Do not carry that prefix into user-facing text; it
    // reads as "HF only" and is simply untrue.
    /** The radio's own AGC. On by default, and the right answer for most listening. */
    void setAgc(bool on);
    /** AGC threshold: false = low, true = high. The HF+'s only AGC tuning knob. */
    void setAgcThreshold(bool high);
    /** Attenuator, 0-8 in 6 dB steps (0-48 dB). Ignored while the AGC is on. */
    void setAttenuation(int steps);
    /** +6 dB preamp, compensated in the digital path. */
    void setLna(bool on);
    /** Frequency calibration in PARTS PER BILLION — not ppm. The HF+ is a far better
     *  reference than a dongle, so ppm would be too coarse a control to express it. */
    void setCalibrationPpb(int ppb);

    int  attenuation() const { return att_; }
    bool agc() const { return agc_; }
    bool agcThresholdHigh() const { return agcHigh_; }
    bool lna() const { return lna_; }
    /** ★★★ b101 GAIN WRITES ARE MADE BY A WORKER OF THIS RADIO'S OWN (vibe_gain_worker.h, 2026-12-04). The four setters
     *  above record what was asked and return; the control transfer goes out on "vibe-ahf-gain" — the latest per
     *  register, in the order asked. The getters answer with what was ASKED at once (hwinfo is sent straight after).
     *  `landed` runs on the worker after each write reaches the radio (the shim: noteOwnGainWrite). */
    void setGainLandedHook(std::function<void()> landed);
    std::string model() const;

    /** ★ IDLE PARK WITHOUT TOUCHING THE LIBRARY, the same trade SdrplaySource makes: with no
     *  listeners we drop samples rather than stop the device. Stopping and restarting a stream
     *  to save power is how a power optimisation ends up taking the server down; dropping costs
     *  the host nothing measurable and cannot fail. */
    void setPaused(bool p) { paused_ = p; }
    bool paused() const { return paused_; }

    /** Set when the radio stops delivering or disappears — polled by the shim's watchdog
     *  exactly as the dongle and RSP paths are. */
    bool deviceLost() const { return lost_; }

    /** ★★ WHEN THE RADIO LAST DELIVERED, regardless of whether we KEPT the samples.
     *  The silence watchdog asks "is the radio still producing?", and while idle-parked the
     *  answer is YES — we are simply throwing the samples away. Timing liveness off the shim's
     *  sink instead meant a parked Airspy looked identical to an unplugged one: after three
     *  seconds with no listener the server declared the radio lost, and the next client to
     *  connect (or REFRESH) was told "no radio connected" over perfectly working audio
     *  (Stuart, 2026-07-27).
     *  ★ Seconds on the same monotonic clock the shim uses. 0 = nothing yet. */
    double lastRxSecs() const;

    /** ★★★ RECOVER A STALLED STREAM IN PLACE — the Airspy equivalent of
     *  SdrplaySource::restartStream(). Nudging the phone was enough to make the HF+ stop
     *  delivering IQ while its LEDs stayed lit and the device stayed enumerated: nothing had
     *  been unplugged, so the watchdog's `deviceCount() > 0` said the radio was present and
     *  cleared `deviceLost` — leaving the server reporting a healthy radio while delivering no
     *  samples at all, until the operator restarted it (Stuart, 2026-07-31).
     *
     *  Two escalating attempts, because a USB glitch leaves one of two states:
     *    1. the stream stalled but the handle is still good -> stop + start fixes it;
     *    2. the handle itself is stale                      -> only close + reopen will.
     *  `deep` selects the second. Rate, tuning and every gain setting are re-applied from the
     *  members we already hold, so a listener sees a gap and nothing else.
     *
     *  ★★ SAFE FROM THE WATCHDOG THREAD, and this is the crucial difference from the RTL
     *  path, which deliberately does NOT reopen: `dev` there is touched unlocked from the
     *  control threads, so closing underneath them crashed the whole server on replug. Every
     *  library call on THIS object already takes impl_->mtx — the same property that made the
     *  RSP's in-place restart safe — and so does this.
     *
     *  ★ `deep` CANNOT WORK ON ANDROID when the device genuinely re-enumerated: the handle
     *  came from a USB file descriptor owned by the Java layer (openFd), and a re-enumerated
     *  device needs a fresh one that only Java can hand us. Reopening by serial is right on
     *  desktop and is the best we can do here; if it fails we report honestly rather than
     *  pretend. */
    bool restartStream(bool deep, std::string& err);

    /** ★★★ ANDROID RE-PLUG RECOVERY (2026-10-05) — the HF+ half of the shim's usbFdDead/freshUsbFd.
     *  fdAlive(): is the descriptor we opened on still attached (usbfs read of the device descriptor)?
     *  releaseDeadHandle(): stop + close the dead handle and our fd, on a deadline; settings kept.
     *  reopenOnFd(): close whatever is left, open on a FRESH descriptor from UsbManager (our own dup —
     *  the caller keeps its fd), re-apply rate/tuning/gain/threshold/preamp, restart a wanted stream. */
    bool fdAlive() const;
    void releaseDeadHandle();
    bool reopenOnFd(int fd, std::string& err);

    /** ★★★ SAMPLES libairspyhf THREW AWAY BEFORE THEY REACHED US. The library parks each USB buffer
     *  in a small ring for its own consumer thread; when that thread is late and the ring is full,
     *  the next buffer is DROPPED and the count rides on the following transfer as
     *  `dropped_samples`. Nothing read it, so a hole in the IQ — inaudible, but fatal to RDS block
     *  sync — was invisible from outside: iqDrops only counts OUR queue, which on this radio never
     *  drops (2026-09-30, RDS errors tracking load on the Pi 500 with iqDrops at 0 all night).
     *  ★ Two views of one count: the running total for /vibeserver.json, and "since you last
     *    asked", which the shim's sink takes on the SAME thread straight after the callback noted
     *    it — so the block it flags as following a hole is exactly the block that does. */
    void noteUsbDropped(uint64_t n) {
        if (!n) return;
        usbDropped_.fetch_add(n, std::memory_order_relaxed);
        usbDropEvents_.fetch_add(1, std::memory_order_relaxed);
        usbDropPending_.fetch_add(n, std::memory_order_relaxed);
    }
    uint64_t takeUsbDropped() { return usbDropPending_.exchange(0, std::memory_order_relaxed); }
    uint64_t usbDroppedSamples() const { return usbDropped_.load(std::memory_order_relaxed); }
    uint64_t usbDropEvents() const { return usbDropEvents_.load(std::memory_order_relaxed); }

private:
    std::atomic<uint64_t> usbDropped_{0}, usbDropEvents_{0}, usbDropPending_{0};
    bool finishOpen(double sampleRateHz, double centreHz, int gainTenthDb, std::string& err);
    /** Stop + start on the held handle, on a deadline. Caller holds impl_->mtx. See the .cpp. */
    bool restartOnHandle(std::string& err);
    void abandonHandle();
    bool closeHandleOnDeadline();
    struct Impl;
    Impl* impl_ = nullptr;
    IqSink sink_;
    std::vector<uint32_t> rates_;
    bool open_ = false, streaming_ = false, lost_ = false, paused_ = false;
    uint32_t hwRate_ = 0;        // the rate THIS handle is programmed at; 0 = none yet (setSampleRate)
    uint32_t runRate_ = 0;       // ★ b100 the rate chosen at open (chooseRate) — every request resolves to it
    ahffw::Fw fw_;               // ★ b100 the radio's firmware, read at open (under infoMtx_)
    std::atomic<bool> fwR6_{false};
    std::atomic<bool> hostIq_{true};   // ★ b100 the library's IQ correction (setHostIqCorrection) — survives a reopen
    ahffw::Choice choice_;       // (under infoMtx_)
    mutable std::mutex infoMtx_;
    int  fd_ = -1;             // our dup of the Android USB descriptor; -1 = none (see openFd)
    bool fdOpened_ = false;
    bool wantStreaming_ = false; // start() sets, stop() clears — survives a dead handle (reopenOnFd)
    // ★ b101 atomics: written by the setters (no device lock — that is the point), read by the worker's job
    std::atomic<bool> agc_{true}, agcHigh_{false}, lna_{false};
    std::atomic<int>  att_{0};
    /** The register `key` (kGain* in the .cpp), written NOW from the members above. Takes impl_->mtx. */
    void writeGainReg(int key);
    /** setGainTenthDb's mapping onto the members, nothing written; the registers it moved, in order (AGC first). */
    int  gainStateFor(int tenthDb, int keys[2]);
    void postGainReg(int key);
    // ★ WHAT WE WERE LAST ASKED FOR — kept solely so restartStream(deep) can put the radio
    //   back exactly as the operator had it. Everything else (agc_, lna_, att_) is already
    //   mirrored above; only these three were passed in and forgotten.
    double curRate_ = 0.0, curCentre_ = 0.0;
    std::atomic<int> curGainTenth_{-1};
};

}  // namespace vibe
