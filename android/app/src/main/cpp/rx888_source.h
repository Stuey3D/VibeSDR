// RX888 MkII capture source for VibeServer — EXPERIMENTAL (V12, 2026-11-30). docs/v12/RX888.md.
//
// ★★★ LINUX amd64 / arm64 AND (b101) THE MAC SERVER — Stuart's UberSDR box and its Docker image first. Compiled where CMake sets
//     VIBE_HAVE_RX888; everywhere else this header is the INLINE STUB at the bottom, which reports zero devices — so no
//     other build offers an RX888 (no dead control — AGENTS.md). Written against published facts (RX888-RESEARCH.md §4)
//     and NOT YET RUN AGAINST A RADIO: the first radio session (docs/v12/RX888.md "First radio session") runs
//     rx888-probe before any of this serves a listener.
//
// What shapes this source, against the radios already supported:
//   1. IT DOES NOT TUNE. A direct-sampling 16-bit ADC sees 0 … fs/2 at once. Our own real→complex stage
//      (vibe_rx888_dsp.h) hands the server COMPLEX float at fs/2 centred on fs/4 — 32.4 MS/s centred on 16.2 MHz at
//      the default 64.8 MS/s — and the server runs it as a LOCKED RANGE: one shared FFT, each listener's channel cut
//      from it, background slices off the same transform. setFrequency() does nothing; the centre is fixed.
//   2. OUR OWN FIRMWARE LOADER. The FX3 comes up as the Cypress ROM bootloader (04b4:00f3); we download the ringof
//      v0.1.0 image (fetched + sha256-pinned, or the owner's own) and wait for it to come back as 04b4:00f1 on the
//      SAME USB port. Never at enumeration: listing the radios loads nothing.
//   3. ASYNC USB WITHIN 16 MB. 16 × 512 KB bulk transfers in flight (8 MB; 24 at 129.6 MS/s = 12 MB) — inside the
//      kernel's default usbfs_memory_mb, never a host change. A reaper thread at the IQ input's priority only moves
//      buffers: a completed transfer is queued for the converter and a free one is resubmitted at once; if the
//      converter is behind, the OLDEST queued buffer is dropped (and counted) and resubmitted — the USB side never
//      waits for the DSP. b101: ~130 ms of queue for the converter (rx888::xfersSpare), the converter on the IQ rung,
//      and gain writes made by a worker of their own, never on the converter.
//   4. NO HARDWARE AGC. ATT (DAT-31) + VGA (AD8370) as one ladder of gain steps (vibe_rx888_caps.h), driven by our
//      loop from the converter's RMS and over-range counts (b101: RMS-steered with an over-range budget) — AUTO = a
//      negative gain, exactly as the USRP's AUTO.
//   5. THE HAND-BACK: resetToBootloader() sends RESETFX3, so the device drops back to 04b4:00f3 and the next program
//      (UberSDR's radiod, through its own rx888_boot) loads ITS firmware. Without it radiod would open whatever image
//      we left resident.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>
#include "vibe_rx888_caps.h"   // ★ header-only policy (rates, gain ladder, CapsView) — the stub needs it too

namespace vibe {

/** The owner's switches — stored for the next open() and applied at once when the radio is open. */
struct Rx888Options {
    bool randomiser = true;    // ★ Stuart: on (undone on the host)
    bool dither = false;       // owner / test toggle
    bool biasHf = false;       // the HF bias-tee (powers an active aerial — off unless the owner says so)
    double ppm = 0.0;          // the radio's 27 MHz crystal error, corrected in the Si5351 PLL
    /** ★★ b101 VibeAGC's target, dBFS RMS of the raw words (Agc::kTargetMin … kTargetMax, whole dB; Stuart: −18).
     *  Config rx888AgcTarget — persisted with the other switches, so it survives a restart. */
    int agcTargetDbfs = rx888::Agc::kTargetDefault;
};

#if defined(VIBE_HAVE_RX888)

class Rx888Source {
public:
    /** Interleaved complex float IQ, ±1.0 nominal — the engine's native format. */
    using IqSink = std::function<void(const float* interleavedIq, int sampleCount)>;

    Rx888Source();
    ~Rx888Source();
    Rx888Source(const Rx888Source&) = delete;
    Rx888Source& operator=(const Rx888Source&) = delete;

    static constexpr bool compiledIn() { return true; }

    /** One RX888 on the bus — a descriptor walk (plus a string read for the serial), no claim, no firmware. */
    struct Dev { bool boot = false; std::string serial, product; uint8_t bus = 0; std::vector<uint8_t> ports; int speed = 0; };
    static std::vector<Dev> list();
    static int  deviceCount();
    /** "RX888 MkII (0009070201012B2F)" — or, for a board still in the ROM bootloader, a name that says the firmware
     *  loads when the radio starts. "" if there is no such device. */
    static std::string deviceName(int index);
    static std::string deviceSerial(int index);

    /** ★ Load the firmware into every board in the ROM bootloader (04b4:00f3) and wait for each to come back.
     *  `log` gets one line a board. False only if there was one and it could not be loaded. */
    static bool primeColdDevices(std::string& log, std::string& err);
    /** ★ The image that would be loaded now (owner folder first, then the pinned download — fetched if missing).
     *  `source` = "owner:<file>" | "pinned". */
    static bool resolveFirmware(std::vector<uint8_t>& image, std::string& source, std::string& err);
    /** Fetch the pinned image into the cache (curl, then sha256 + size checked; nothing is kept if either is wrong). */
    static bool fetchFirmware(std::string& err);
    /** ★★ THE HAND-BACK: STOPFX3 + RESETFX3 on the board with this serial ("" = every RX888 with firmware), so it
     *  re-enumerates in the ROM bootloader and the next program loads its own image. */
    static bool resetToBootloader(const std::string& serial, std::string& err);
    /** ★★★ b101 THE LINK SPEED BEFORE THE OPEN (vibe_rx888_caps.h ratePlan — main.cpp and the Mac's Simple mode decide the
     *  rate, and so the locked range, before the radio opens). The board with this serial ("" = the one at `index` in
     *  list() order, or the only one); a board still in the ROM bootloader gets its firmware first (the bootloader is
     *  always USB 2, so only the firmware device's speed means anything) — the load open() would do a moment later.
     *  libusb's speed enum; 0 = unknown or not found. */
    static int linkSpeedFor(const std::string& serial, int index);

    /** Open by index (list() order). A board in the ROM bootloader is loaded first. `adcHz` 64.8e6 or 129.6e6 — or, b101,
     *  16.2e6 / 8.1e6 (rx888::reducedAdcRates — the only ones on USB 2, CPU savers on USB 3); a rate the link cannot carry is refused with words.
     *  `gainTenthDb` < 0 = AUTO (the headroom loop). */
    bool open(int index, double adcHz, int gainTenthDb, std::string& err);
    /** Open the board with this serial (loading a cold one first if the serial is not on the bus yet). */
    bool openSerial(const std::string& serial, double adcHz, int gainTenthDb, std::string& err);
    void close();
    bool isOpen() const { return open_; }

    void setSink(IqSink sink) { sink_ = std::move(sink); }
    /** ★ Called after each gain write of OUR loop (the shim's gain-step smoother glides the level step away). */
    void setGainWriteHook(std::function<void()> h) { gainHook_ = std::move(h); }
    bool start(std::string& err);
    void stop();

    // ── what the server sees ──
    double adcRate() const { return adcHz_; }
    double outputRate() const { return adcHz_ / 2.0; }
    double centreHz() const { return adcHz_ / 4.0; }
    /** The complex rates on offer (what the shim's rate list holds): 32.4e6 and, advanced, 64.8e6. */
    const std::vector<uint32_t>& sampleRates() const { return rates_; }
    uint32_t nearestRate(double hz) const;
    /** Stops, re-clocks the ADC, restarts. `complexHz` 32.4e6 or 64.8e6 (or the ADC figures). */
    bool setSampleRate(double complexHz);

    const std::vector<int>& gainListTenthDb() const { return gainList_; }
    void setGainTenthDb(int tenthDb);
    int  gainTenthDb() const;
    bool hasHwAgc() const { return true; }   // ★ ours, inside the driver — offered as AUTO
    bool hwAgc() const { return agcOn_; }

    void setOptions(const Rx888Options& o);
    Rx888Options options() const;
    void fillCaps(rx888::CapsView& c) const;

    std::string serial() const { return serial_; }
    std::string model() const { return "RX888 MkII"; }
    int fwMajor() const { return fwMajor_; }
    int fwMinor() const { return fwMinor_; }
    int hwModel() const { return hwModel_; }
    int linkSpeed() const { return linkSpeed_; }
    /** ★★ b101 the ADC rates this link offers (rx888::linkPlan), default first — adcRates() until opened. */
    const std::vector<double>& offeredAdcRates() const { return offeredAdc_; }
    bool linkLimited() const { return linkLimited_; }
    /** ★★ b101 a step-down or still-dropping sentence for hwinfo (the shim's DropJudge, or the host from a remembered cap). */
    void setStepNote(const std::string& n);
    std::string stepNote() const;
    std::string fwSource() const { return fwSource_; }
    double clockHz() const { return clockHz_; }
    bool clockByHost() const { return clockByHost_; }

    /** Buffers dropped since the last call (the converter fell behind, oldest dropped) + USB errors. */
    uint64_t takeOverflows();
    /** ★★ b101 THE HOLE JUST BEFORE THE BUFFER THE SINK IS BEING HANDED (call it inside the sink — the converter's thread):
     *  complex output samples lost there and how they were sized. A buffer the converter dropped is its own size, exactly;
     *  a failed USB transfer is MEASURED by the completion clock (vibe_iq_hole.h ClockMeter, rounded to whole transfers).
     *  Placed on the buffer that really follows the loss, not the one being converted when it happened. */
    struct Hole { uint64_t samples = 0; uint32_t convDrops = 0, usbErrs = 0; bool measured = false, unsized = false; };
    Hole takeHole();
    uint64_t samplesIn() const;     // int16 samples received since start
    uint64_t clipsTotal() const;
    /** ★ b101 the gain ladder's bottom rung (least gain, most attenuation) is in force — the headroom loop has nothing
     *  left to give, so a clip now is the overload warning's business (vibe_adc_ovl_gate.h). */
    bool     atLeastGain() const;
    double   peakDbfs() const;      // the last window's
    /** ★ b101 the over-range budget was breached (the loop cut) within `s` seconds — vibe_adc_ovl_gate.h's evidence. */
    bool     overBudgetWithin(double s) const;
    /** ★ b101 the front end's history (per minute 1 h, per hour 24 h) — FrontEndHistory::json(). */
    std::string historyJson() const;
    uint64_t usbErrors() const;
    double secondsSinceLastRx() const;
    /** CPU seconds the converter thread has used (Linux; 0 elsewhere) — for the probe's report. */
    double converterCpuSeconds() const;
    double reaperCpuSeconds() const;
    /** ★ Drop buffers at the converter without tearing the stream down, for the idle saver. */
    void setPaused(bool paused);
    /** ringof firmware's GETSTATS (raw bytes), "" when the firmware does not answer it. */
    std::string firmwareStatsHex();

private:
    struct Impl;
    Impl* impl_ = nullptr;
    IqSink sink_;
    std::function<void()> gainHook_;
    bool open_ = false;
    double adcHz_ = rx888::kRateDefault;
    std::vector<uint32_t> rates_;
    std::vector<int> gainList_;
    std::string serial_, fwSource_;
    int fwMajor_ = -1, fwMinor_ = -1, hwModel_ = -1;
    int linkSpeed_ = 0;   // ★ b101 libusb_get_device_speed of the firmware device (vibe_rx888_caps.h linkVerdict)
    std::vector<double> offeredAdc_ = rx888::adcRates();
    bool linkLimited_ = false;
    std::string stepNote_;
    mutable std::mutex noteMtx_;
    double clockHz_ = 0; bool clockByHost_ = false;
    std::atomic<bool> agcOn_{true};   // ★★ b101 read by the gain worker (rx888_source.cpp) as well
    Rx888Options opt_;   // ★ survives close()/open() — the watchdog's reopen keeps the owner's switches
};

#else   // ── not a Linux amd64/arm64 or Mac build: the inline stub ──────────────────────────────────────────────────────

class Rx888Source {
public:
    using IqSink = std::function<void(const float*, int)>;
    static constexpr bool compiledIn() { return false; }
    struct Dev { bool boot = false; std::string serial, product; uint8_t bus = 0; std::vector<uint8_t> ports; int speed = 0; };
    static std::vector<Dev> list() { return {}; }
    static int  deviceCount() { return 0; }
    static std::string deviceName(int) { return ""; }
    static std::string deviceSerial(int) { return ""; }
    static bool primeColdDevices(std::string&, std::string&) { return true; }
    static bool resolveFirmware(std::vector<uint8_t>&, std::string&, std::string& err) { err = "no RX888 support in this build"; return false; }
    static bool fetchFirmware(std::string& err) { err = "no RX888 support in this build"; return false; }
    static bool resetToBootloader(const std::string&, std::string& err) { err = "no RX888 support in this build"; return false; }
    static int linkSpeedFor(const std::string&, int) { return 0; }
    const std::vector<double>& offeredAdcRates() const { static const std::vector<double> e; return e; }
    bool linkLimited() const { return false; }
    void setStepNote(const std::string&) {}
    std::string stepNote() const { return ""; }
    int linkSpeed() const { return 0; }
    bool open(int, double, int, std::string& err) { err = "this VibeServer build has no RX888 support (Linux amd64 / arm64 and the Mac only)"; return false; }
    bool openSerial(const std::string&, double, int, std::string& err) { err = "this VibeServer build has no RX888 support (Linux amd64 / arm64 and the Mac only)"; return false; }
    void close() {}
    bool isOpen() const { return false; }
    void setSink(IqSink) {}
    void setGainWriteHook(std::function<void()>) {}
    bool start(std::string& err) { err = "no RX888 support"; return false; }
    void stop() {}
    double adcRate() const { return 0; }
    double outputRate() const { return 0; }
    double centreHz() const { return 0; }
    const std::vector<uint32_t>& sampleRates() const { static const std::vector<uint32_t> e; return e; }
    uint32_t nearestRate(double) const { return 0; }
    bool setSampleRate(double) { return false; }
    const std::vector<int>& gainListTenthDb() const { static const std::vector<int> e; return e; }
    void setGainTenthDb(int) {}
    int  gainTenthDb() const { return 0; }
    bool hasHwAgc() const { return false; }
    bool hwAgc() const { return false; }
    void setOptions(const Rx888Options&) {}
    Rx888Options options() const { return {}; }
    void fillCaps(rx888::CapsView&) const {}
    std::string serial() const { return ""; }
    std::string model() const { return ""; }
    int fwMajor() const { return -1; }
    int fwMinor() const { return -1; }
    int hwModel() const { return -1; }
    std::string fwSource() const { return ""; }
    double clockHz() const { return 0; }
    bool clockByHost() const { return false; }
    uint64_t takeOverflows() { return 0; }
    struct Hole { uint64_t samples = 0; uint32_t convDrops = 0, usbErrs = 0; bool measured = false, unsized = false; };
    Hole takeHole() { return {}; }
    uint64_t samplesIn() const { return 0; }
    uint64_t clipsTotal() const { return 0; }
    bool atLeastGain() const { return false; }
    double peakDbfs() const { return -200; }
    bool overBudgetWithin(double) const { return false; }
    std::string historyJson() const { return "{\"min\":[],\"hour\":[]}"; }
    uint64_t usbErrors() const { return 0; }
    double secondsSinceLastRx() const { return 1e9; }
    double converterCpuSeconds() const { return 0; }
    double reaperCpuSeconds() const { return 0; }
    void setPaused(bool) {}
    std::string firmwareStatsHex() { return ""; }
};

#endif

}  // namespace vibe
