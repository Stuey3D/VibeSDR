// Airspy R2 / Mini capture source for VibeServer.
//
// ★★★ A DIFFERENT LIBRARY FROM THE HF+, AND A DIFFERENT RADIO. The HF+ speaks libairspyhf; an
// R2 or Mini speaks libairspy (airspy/airspyone_host). Both are VENDORED and both are
// permissive — libairspy's airspy.c/.h/airspy_commands.h are BSD-3-Clause and its
// iqconverter*/filters.h are MIT (libairspy/LICENSE). The note in airspyhf_source.h claiming
// libairspy is GPL-2.0 was wrong and is corrected there; the licence file says otherwise, which
// is what made this driver possible (Stuart, 2026-09-22, for a user request).
// ★ BSD clause 3: the Airspy name may not be used to endorse or promote VibeSDR. Naming the
//   hardware we support is fine; implying Airspy endorses us is not. Both notices ship in the
//   app's credits.
//
// ★★ UPSTREAM ALREADY HAS THE ANDROID DOOR. libairspyhf had to be patched to add an fd entry
// point; libairspy ships airspy_open_fd() on libusb_wrap_sys_device(), so it needed no door.
// ★ It is NO LONGER UNMODIFIED (2026-09-30): marked VibeSDR patches — a deeper raw ring
//   (RAW_BUFFER_COUNT 8 -> 16) and airspy_set_thread_hook(), so its two streaming threads take the
//   IQ priority instead of the default. Both exist because the library DROPS USB buffers when its
//   consumer is late, and ours was starved under load. And (V12 beta92) airspy_vibe_set_adc_stats():
//   the RAW converter's min / max / rail count, which the float IQ cannot give (the satellite gain
//   hold). See the notes in airspy.c.
//
// Shape, against the other sources:
//   1. Samples arrive as INTERLEAVED COMPLEX FLOAT (AIRSPY_SAMPLE_FLOAT32_IQ), already the
//      engine's native format — as the HF+ does, and unlike the dongle's int16.
//   2. Streaming is a callback started with airspy_start_rx(), not a blocking read loop.
//   3. Gain is THREE stages (LNA, mixer, VGA), or one of two 0-21 PRESET curves that set all
//      three: "linearity" and "sensitivity". The single slider every client has drives the
//      linearity curve — see setGainTenthDb.
//
// ★ COVERAGE: 24 - 1800 MHz. No HF without an upconverter, and NO direct-sampling branch — so
//   unlike a dongle there is nothing to switch out below 24 MHz, and the app must not offer it.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>
#include "vibe_sat_gain_airspy.h"   // ★ V12 beta92 the satellite gain hold's state + raw-ADC meter (pure, header-only)
#include "vibe_gain_worker.h"      // ★★★ b101 the gain written off the caller (applyGainMode)

struct airspy_device;

namespace vibe {

class AirspySource {
public:
    /** Interleaved complex float IQ, +/-1.0 nominal — the engine's native format. */
    using IqSink = std::function<void(const float* interleavedIq, int sampleCount)>;

    AirspySource();
    ~AirspySource();
    AirspySource(const AirspySource&) = delete;
    AirspySource& operator=(const AirspySource&) = delete;

    static int  deviceCount();
    static std::string deviceName(int index);
    /** ★ 24-1800 MHz, and nothing below it. Asked rather than discovered as silence. */
    static bool tuneRangeContains(double hz);

    bool open(int index, double sampleRateHz, double centreHz, int gainTenthDb, std::string& err);
    /** ★★ Android hands out an already-open USB fd and forbids enumeration. Upstream libairspy
     *  provides this entry point (see the header note).
     *  ★★★ We open on our OWN dup() of it (2026-10-05): libusb_wrap_sys_device does NOT take
     *      ownership (this comment used to say it did), so the caller keeps and closes its fd and
     *      ours is closed in close(), after airspy_close(). Same rule as the RTL, HF+ and HackRF. */
    bool openFd(int fd, double sampleRateHz, double centreHz, int gainTenthDb, std::string& err);
    void close();
    bool isOpen() const { return open_; }
    /** ★ Did this radio come in by an Android descriptor? Such a radio has no index to reopen by:
     *  the shim must PARK it rather than release it, and a re-plug needs a fresh fd (reopenOnFd). */
    bool fdOpened() const { return fdOpened_; }

    /** ★★★ ANDROID RE-PLUG RECOVERY (2026-10-05) — the R2/Mini half of the shim's usbFdDead/freshUsbFd,
     *  the same three calls the HF+ and HackRF have.
     *  fdAlive(): is the descriptor we opened on still attached (usbfs read of the device descriptor)?
     *  releaseDeadHandle(): stop + close the dead handle and our fd, on a deadline; settings kept.
     *  reopenOnFd(): close whatever is left, open on a FRESH descriptor (our own dup — the caller keeps
     *  `fd`), put back rate, tuning, gain mode + stages, bias-T and packing, restart a wanted stream.
     *  ★ No mutex of its own, like every other call here: the shim calls these under devMtx + modeMtx. */
    bool fdAlive() const;
    void releaseDeadHandle();
    bool reopenOnFd(int fd, std::string& err);

    void setSink(IqSink sink) { sink_ = std::move(sink); }
    bool start(std::string& err);
    /** ★★★ Re-state every setting onto the LIVE stream. This radio does not reliably keep what it
     *  is told before airspy_start_rx — frequency, gains and bias-T were all being written into
     *  the void at open, which is three of the four faults our first tester found. Called by
     *  start(), including the restart inside setSampleRate(). See the .cpp for the evidence. */
    void applyAll();
    void stop();

    void setFrequency(double hz);

    /** The rates THIS radio offers, ascending, enumerated from the device: a Mini does
     *  3/6 MSPS and an R2 2.5/10, so a hard-coded list would offer rates it cannot do. */
    const std::vector<uint32_t>& sampleRates() const { return rates_; }
    uint32_t nearestRate(double hz) const;
    bool setSampleRate(double hz);

    /** ★ The one slider every client has, mapped onto the LINEARITY preset (0-21) — Airspy's own
     *  recommended curve for general listening. tenths of a dB in, 0..210, so the existing
     *  "gain in tenths" contract is unchanged; each step is one preset position.
     *  ★ Negative = the radio's own LNA+mixer AGC, which is the nearest thing an R2/Mini has to
     *    "auto". VibeAGC is RTL-only for now (Stuart, 2026-09-22). */
    void setGainTenthDb(int tenthDb);
    int  gainTenthDb() const { return gainTenth_; }
    /** The pseudo gain list the clients' slider is drawn from: 0, 10, … 210 (the 22 presets). */
    static std::vector<int> gainListTenthDb();

    // ── Airspy R2 / Mini specific ───────────────────────────────────────────
    /** ★★★ THREE GAIN MODES, THE WAY SDR++ PRESENTS THEM — Sensitive, Linear, Free. Asked for by
     *  the first person to run this driver on real hardware (Onfliner, 2026-09-22): "I would add
     *  3 gain modes, as in sdr++ - sensitive, linear, and free. In the case of sensitive and
     *  linear, there should be one slider."
     *  ★★ IT IS NOT JUST A TIDIER LAYOUT, it removes an ambiguity we had built in. With a
     *     Linearity/Sensitivity switch AND three always-visible stage sliders, moving a stage
     *     silently left preset mode with nothing on screen saying so — the radio was then in a
     *     state neither control described. A mode you choose cannot be left by accident.
     *  ★★ MATCHED TO THE REFERENCE, clause by clause (source_modules/airspy_source/src/main.cpp):
     *     Sensitive and Linear both force BOTH stage AGCs off and set their curve; Free honours
     *     the per-stage AGC switches and sets the stages by hand, with the VGA always manual
     *     because it has no AGC. Deviating from the client his users already know would be a
     *     difference to explain rather than a feature.
     *  ★ Each preset mode keeps its OWN gain, as SDR++ does (sensitiveGain / linearGain): the two
     *    curves reach a given signal at different positions, so carrying one across is a jump the
     *    user did not ask for. */
    enum GainMode { GainSensitive = 0, GainLinear = 1, GainFree = 2 };
    void setGainMode(int mode);
    int  gainMode() const { return mode_; }
    /** Which preset curve the slider drives: false = linearity (default), true = sensitivity.
     *  ★ Kept because build 479 shipped with it and its `curve` message is already in the wild —
     *    it now simply selects between the two preset MODES. */
    void setSensitivityCurve(bool sensitivity);
    bool sensitivityCurve() const { return mode_ == GainSensitive; }
    /** ★★ A CURVE AND A POSITION ON IT, IN ONE WRITE — for the owner's per-band limit
     *  (vibe_airspy_limit.h). setGainMode() then setGainTenthDb() would put the radio on the new
     *  curve at whatever position THAT curve last held — possibly above the owner's ceiling — for
     *  the moment between the two calls. mode = GainSensitive or GainLinear. */
    void setPreset(int mode, int tenthDb);
    /** The position this preset curve remembers, tenths; -1 = never set on it. */
    int  presetTenth(int mode) const {
        return mode == GainSensitive ? presetTenth_[0] : mode == GainLinear ? presetTenth_[1] : -1;
    }
    /** Manual stages, each 0-15. Only obeyed in Free mode. */
    void setLnaGain(int v);
    void setMixerGain(int v);
    void setVgaGain(int v);
    int  lnaGain()   const { return lna_; }
    int  mixerGain() const { return mixer_; }
    int  vgaGain()   const { return vga_; }
    /** The radio's own per-stage AGC. */
    void setLnaAgc(bool on);
    void setMixerAgc(bool on);
    bool lnaAgc()   const { return lnaAgc_; }
    bool mixerAgc() const { return mixerAgc_; }
    /** 4.5 V on the aerial socket. Off at open, as every other source here. */
    void setBiasTee(bool on);
    bool biasTee() const { return bias_; }
    /** 12-bit sample packing over USB: less bandwidth, a little more CPU. */
    void setPacking(bool on);
    bool packing() const { return packing_; }
    /** ★★★ b101 THE GAIN IS WRITTEN BY A WORKER OF THIS RADIO'S OWN (vibe_gain_worker.h, 2026-12-04). Every gain setter
     *  above records the state and returns; "vibe-asp-gain" writes the latest whole gain state (mode, curve position,
     *  stages, stage AGCs) — a drag is one write, not one per step. The getters answer with what was ASKED at once.
     *  `landed` runs on the worker after each write reaches the radio (the shim: noteOwnGainWrite). */
    void setGainLandedHook(std::function<void()> landed) { gainWorker_.setLanded(std::move(landed)); }

    /* ── ★★★ V12 beta92 THE SATELLITE-PASS GAIN HOLD (vibe_sat_gain_airspy.h) ─────────────────────────────
     *  gainState / restoreGainState: the WHOLE gain state, read and put back exactly — mode, both remembered preset
     *  positions, the slider figure, the three stages (−1 = never set, kept as −1) and both AGC switches — so a pass
     *  hands the owner back precisely what they had. restoreGainState writes the radio once (applyGainMode).
     *  setAdcStats: the raw converter's statistics (the VibeSDR libairspy patch airspy_vibe_set_adc_stats, one buffer
     *  in four), on only while a pass is held; every call with on = true starts the meter afresh after a 0.25 s settle.
     *  takeAdc: the whole seconds measured since the last take. */
    vibesatgain::AirspyState gainState() const;
    void restoreGainState(const vibesatgain::AirspyState& st);
    void setAdcStats(bool on, double now = 0);
    vibesatgain::AdcTake takeAdc();
    /** The library's consumer thread: one scanned buffer's raw figures. */
    void noteAdc(uint16_t lo, uint16_t hi, uint32_t rails, uint32_t total);

    /** ★ Drop buffers without stopping the stream, for the idle saver — the same contract as
     *  AirspyHfSource / HackRfSource::setPaused. Stopping and restarting is what re-states every
     *  setting (applyAll) and costs a settle; the idle saver only wants the DSP quiet. */
    void setPaused(bool p) { paused_.store(p, std::memory_order_relaxed); }
    /** Seconds since the radio last delivered a buffer — stamped BEFORE the pause drop, so an
     *  idle-parked radio is not mistaken for an unplugged one. 1e9 if none ever has. */
    double secondsSinceLastRx() const;

    /** ★ Called by the library's RX callback (a free function in the .cpp — its signature needs
     *  libairspy's own types, which this header deliberately does not include). Stamps liveness,
     *  then drops the buffer if paused. */
    void deliver(const float* iq, int sampleCount);

    /** ★★★ SAMPLES libairspy THREW AWAY BEFORE THEY REACHED US — the same count, the same silence
     *  and the same reason as AirspyHfSource::noteUsbDropped() (read that note). libairspy reports
     *  it as airspy_transfer.dropped_samples on the buffer AFTER the hole. */
    void noteUsbDropped(uint64_t n) {
        if (!n) return;
        usbDropped_.fetch_add(n, std::memory_order_relaxed);
        usbDropEvents_.fetch_add(1, std::memory_order_relaxed);
        usbDropPending_.fetch_add(n, std::memory_order_relaxed);
    }
    uint64_t takeUsbDropped() { return usbDropPending_.exchange(0, std::memory_order_relaxed); }
    uint64_t usbDroppedSamples() const { return usbDropped_.load(std::memory_order_relaxed); }
    uint64_t usbDropEvents() const { return usbDropEvents_.load(std::memory_order_relaxed); }

    const std::string& model()  const { return model_; }
    const std::string& serial() const { return serial_; }

private:
    bool finishOpen(double sampleRateHz, double centreHz, int gainTenthDb, std::string& err);
    void applyGain();
    /** The one place the three gain modes are turned into libairspy calls. */
    void applyGainMode();
    /** ★ b101 the whole gain state, copied on the setter's thread, and its libairspy calls (hwMtx_ held, on the worker). */
    struct GainSnap { int mode, lna, mixer, vga; bool lnaAgc, mixerAgc; int preset[2]; };
    GainSnap gainSnap() const;
    void writeGain(const GainSnap& g);
    /** Close the held handle on a 3 s deadline, our fd after it. False = timed out (abandoned). */
    bool closeHandleOnDeadline();

    airspy_device* dev_ = nullptr;
    IqSink sink_;
    std::vector<uint32_t> rates_;
    std::string model_  = "Airspy";
    std::string serial_;
    double centreHz_ = 100e6;
    double rateHz_   = 0;      // ★ what the device is actually set to, for a rate change that restarts
    int  gainTenth_  = 150;      // ★ preset 15 of 21 — Airspy's own "start here" for linearity
    int  lna_ = -1, mixer_ = -1, vga_ = -1;   // -1 = never set by the user
    int  mode_ = GainLinear;                  // ★ Linear is the safer default on a busy band
    /** ★ One remembered position per preset curve — see the GainMode note. Tenths of a dB, so
     *  they share the slider's contract with every other radio here. */
    int  presetTenth_[2] = { -1, -1 };        // [0] = sensitive, [1] = linear
    bool lnaAgc_ = false, mixerAgc_ = false;
    bool bias_ = false, packing_ = false;
    bool open_ = false, streaming_ = false;
    bool wantStreaming_ = false;   // start() sets, stop() clears — survives a dead handle (reopenOnFd)
    int  fd_ = -1;                 // our dup of the Android USB descriptor; -1 = none (see openFd)
    bool fdOpened_ = false;
    std::atomic<bool>   paused_{false};
    std::atomic<double> lastRx_{0.0};   // steady-clock seconds of the last buffer; 0 = never
    std::atomic<uint64_t> usbDropped_{0}, usbDropEvents_{0}, usbDropPending_{0};   // see noteUsbDropped()
    std::mutex adcMtx_;                    // ★ beta92: the consumer thread adds, the gain thread takes
    vibesatgain::AdcMeter adc_;
    uint32_t adcEvery_ = 0;                // 0 = the raw meter is off (re-stated onto a reopened handle by applyAll)
    /** ★★★ b101 `dev_` against the gain worker: held by the worker's write and by everything that opens, closes or
     *  abandons the handle — never by the DSP's calls (that would put the stall back). Recursive: reopenOnFd → close. */
    std::recursive_mutex hwMtx_;
    GainWorker gainWorker_{"vibe-asp-gain"};   // ★ LAST: joined (by ~AirspySource) before anything it touches goes
};

} // namespace vibe
