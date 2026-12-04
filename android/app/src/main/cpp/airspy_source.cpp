// See airspy_source.h — Airspy R2 / Mini, on the vendored libairspy (marked VibeSDR patches — see airspy.c).
#include "airspy_source.h"

#ifdef VIBE_HAVE_AIRSPY
#include "airspy.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cerrno>
#include <future>
#include <memory>
#include <thread>
#include <unistd.h>
#include <vector>
#include "vibe_thread.h"

#ifdef __ANDROID__
#include <android/log.h>
#define ASLOG(...) __android_log_print(ANDROID_LOG_INFO, "VibeLocalSDR", __VA_ARGS__)
#else
#define ASLOG(...) do { printf("[VibeLocalSDR] " __VA_ARGS__); printf("\n"); } while (0)
#endif

namespace vibe {

namespace {
/** ★ 0-21 on BOTH preset curves (airspy_set_linearity_gain / _sensitivity_gain). The slider
 *  speaks tenths of a dB to match every other radio here, so one preset step is 10. */
constexpr int kPresets = 22;
int presetFromTenth(int tenthDb) {
    int p = (tenthDb + 5) / 10;
    return p < 0 ? 0 : (p > kPresets - 1 ? kPresets - 1 : p);
}
}  // namespace

AirspySource::AirspySource() = default;
AirspySource::~AirspySource() { gainWorker_.stop(); close(); }   // ★ b101 the gain worker first: its job uses dev_

int AirspySource::deviceCount() {
    const int n = airspy_list_devices(nullptr, 0);
    return n > 0 ? n : 0;
}

std::string AirspySource::deviceName(int index) {
    const int n = airspy_list_devices(nullptr, 0);
    if (index < 0 || index >= n) return "";
    std::vector<uint64_t> serials((size_t)n, 0);
    if (airspy_list_devices(serials.data(), n) < 0) return "";
    char buf[64];
    snprintf(buf, sizeof buf, "Airspy (%016llX)", (unsigned long long)serials[(size_t)index]);
    return buf;
}

/** ★ 24-1800 MHz. An R2/Mini has no direct-sampling branch, so below 24 MHz there is nothing to
 *  switch out and nothing to hear without an upconverter — the app must not offer it. */
bool AirspySource::tuneRangeContains(double hz) { return hz >= 24e6 && hz <= 1800e6; }

std::vector<int> AirspySource::gainListTenthDb() {
    std::vector<int> g;
    g.reserve(kPresets);
    for (int i = 0; i < kPresets; i++) g.push_back(i * 10);
    return g;
}

namespace {
double nowSecsMono() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}
}  // namespace

/* ★★ LIVENESS FIRST, BEFORE THE DROP — the ordering AirspyHfSource and HackRfSource document. The
 *  buffer is proof the radio is alive; whether we keep it is our decision, not the hardware's. */
void AirspySource::deliver(const float* iq, int sampleCount) {
    lastRx_.store(nowSecsMono(), std::memory_order_relaxed);
    if (paused_.load(std::memory_order_relaxed)) return;
    if (sink_) sink_(iq, sampleCount);
}

double AirspySource::secondsSinceLastRx() const {
    const double t = lastRx_.load(std::memory_order_relaxed);
    return t <= 0.0 ? 1e9 : (nowSecsMono() - t);
}

namespace {
/** AIRSPY_SAMPLE_FLOAT32_IQ: interleaved float I,Q — the engine's own format, no conversion. */
int airspyRxCallback(airspy_transfer* t) {
    if (!t || t->sample_count <= 0) return 0;
    auto* self = static_cast<AirspySource*>(t->ctx);
    // ★★★ What the library lost before this buffer — see AirspySource::noteUsbDropped().
    if (self && t->dropped_samples) self->noteUsbDropped((uint64_t)t->dropped_samples);
    // ★ beta92 the raw converter's figures, when the satellite hold asked for them (airspy_vibe_set_adc_stats)
    if (self && t->vibe_adc_total) self->noteAdc(t->vibe_adc_min, t->vibe_adc_max, t->vibe_adc_rails, t->vibe_adc_total);
    if (self) self->deliver(static_cast<const float*>(t->samples), t->sample_count);
    return 0;
}
}  // namespace

bool AirspySource::open(int index, double sampleRateHz, double centreHz, int gainTenthDb,
                        std::string& err) {
    std::lock_guard<std::recursive_mutex> hw(hwMtx_);   // ★ b101 dev_ is assigned here — not under a gain write
    close();
    const int n = airspy_list_devices(nullptr, 0);
    if (n <= 0 || index < 0 || index >= n) { err = "no Airspy found"; return false; }
    std::vector<uint64_t> serials((size_t)n, 0);
    if (airspy_list_devices(serials.data(), n) < 0) { err = "could not list Airspy devices"; return false; }
    const int rc = airspy_open_sn(&dev_, serials[(size_t)index]);
    if (rc != AIRSPY_SUCCESS || !dev_) { err = std::string("airspy_open_sn: ") + airspy_error_name((airspy_error)rc); dev_ = nullptr; return false; }
    fdOpened_ = false;   // ★ by serial: reopenable from here, so release/restart may close it
    return finishOpen(sampleRateHz, centreHz, gainTenthDb, err);
}

bool AirspySource::openFd(int fd, double sampleRateHz, double centreHz, int gainTenthDb,
                          std::string& err) {
    std::lock_guard<std::recursive_mutex> hw(hwMtx_);   // ★ b101 dev_ is assigned here — not under a gain write
    close();
    /* ★★★ OUR OWN dup() OF THE DESCRIPTOR (2026-10-05). This said "libusb takes ownership of the fd"
     *  and it does not: libusb_wrap_sys_device leaves it to the caller, and libusb_close() leaves it
     *  open. Wrapping Kotlin's fd directly let the UsbDeviceConnection's close() — a stop, or the
     *  re-plug recovery replacing a dead connection — pull it from under a live handle. The RTL, HF+
     *  and HackRF paths all open on a dup for this reason; ours is closed in close(), after the handle. */
    if (fd < 0) { err = "invalid USB file descriptor"; return false; }
    const int own = ::dup(fd);
    if (own < 0) { err = "could not duplicate the Airspy USB descriptor (errno " + std::to_string(errno) + ")"; return false; }
    const int rc = airspy_open_fd(&dev_, own);
    if (rc != AIRSPY_SUCCESS || !dev_) {
        err = std::string("airspy_open_fd: ") + airspy_error_name((airspy_error)rc);
        dev_ = nullptr;
        ::close(own);
        return false;
    }
    fd_ = own;
    fdOpened_ = true;
    return finishOpen(sampleRateHz, centreHz, gainTenthDb, err);
}

bool AirspySource::finishOpen(double sampleRateHz, double centreHz, int gainTenthDb,
                              std::string& err) {
    // ── What this actually is: board id names the model, the serial tells two apart ──
    /* ★★★ libairspy CANNOT TELL A MINI FROM AN R2, and I assumed it could. Its
     *  airspy_board_id_name() has exactly one real case — AIRSPY_BOARD_ID_PROTO_AIRSPY ->
     *  "AIRSPY" — and everything else is "Unknown Board ID". So the old code produced
     *  "Airspy " + "AIRSPY" = "Airspy AIRSPY", which is what the panel headed itself with, and my
     *  first correction assumed a name like "AIRSPY MINI" that the library never returns.
     *  ★★ SO THE MODEL IS JUST "Airspy". The two boards ARE distinguishable by their sample rates
     *     (Mini 6/3 MS/s, R2 10/2.5) and it is tempting to name them from that — but that is an
     *     INFERENCE about hardware from an unrelated reading, and this project has a rule against
     *     exactly that (feedback_no_inferred_hardware_readouts): a future board with those rates
     *     would be named wrongly and confidently. The rates are published in the caps, so a
     *     listener can see which radio it is without us guessing on their behalf.
     *  ★ The serial still tells two apart, which is what it is for. */
    uint8_t board = 0;
    if (airspy_board_id_read(dev_, &board) == AIRSPY_SUCCESS) {
        /* ★★ THE BOARD ALREADY SAYS "AIRSPY". libairspy's board_id_name returns "AIRSPY MINI" or
         *  "AIRSPY R2", so prefixing our own "Airspy " produced "Airspy AIRSPY MINI" — which is
         *  what the panel heading showed our tester ("Airspy AIRSPY Controls", 2026-09-22).
         *  ★ Prefix only when the board's own name does NOT already carry it, so an unknown future
         *    board that reports something else is still identified as an Airspy. */
        const char* raw = airspy_board_id_name((airspy_board_id)board);
        const std::string bn = raw ? raw : "";
        /* ★ "AIRSPY" is the library's only real answer and it is the whole name — anything else it
         *  returns ("Unknown Board ID") describes the LIBRARY's ignorance, not the radio, so it
         *  does not belong in a heading a listener reads. */
        model_ = (bn == "AIRSPY" || bn.empty() || bn.compare(0, 7, "Unknown") == 0)
               ? "Airspy" : ("Airspy " + bn);
    }
    airspy_read_partid_serialno_t ps{};
    if (airspy_board_partid_serialno_read(dev_, &ps) == AIRSPY_SUCCESS) {
        char b[32];
        snprintf(b, sizeof b, "%08X%08X", ps.serial_no[2], ps.serial_no[3]);
        serial_ = b;
    }
    // ── The rates THIS radio has (a Mini and an R2 differ) ──
    uint32_t count = 0;
    airspy_get_samplerates(dev_, &count, 0);
    if (count > 0 && count < 64) {
        rates_.assign(count, 0);
        airspy_get_samplerates(dev_, rates_.data(), count);
        std::sort(rates_.begin(), rates_.end());
    }
    if (airspy_set_sample_type(dev_, AIRSPY_SAMPLE_FLOAT32_IQ) != AIRSPY_SUCCESS) {
        err = "airspy_set_sample_type failed"; close(); return false;
    }
    if (!setSampleRate(sampleRateHz)) { err = "airspy_set_samplerate failed"; close(); return false; }
    open_ = true;
    /* ★ RECORDED, NOT APPLIED. Nothing is written to the tuner here any more: applyAll() does it
     *  once the stream is running, which is the only time this radio reliably takes it. */
    centreHz_  = centreHz;
    gainTenth_ = gainTenthDb;
    if (gainTenthDb < 0) { lnaAgc_ = mixerAgc_ = true; mode_ = GainFree; }
    else                 { presetTenth_[1] = gainTenthDb; mode_ = GainLinear; }
    ASLOG("Airspy: %s serial %s, %zu rate(s), %.3f MS/s at %.3f MHz",
          model_.c_str(), serial_.c_str(), rates_.size(), sampleRateHz / 1e6, centreHz / 1e6);
    return true;
}

void AirspySource::close() {
    std::lock_guard<std::recursive_mutex> hw(hwMtx_);   // ★ b101 never while the gain worker is writing to dev_
    stop();
    if (dev_) { airspy_close(dev_); dev_ = nullptr; }
    // ★ Our dup, and only AFTER the handle that used it is closed — see openFd.
    if (fd_ >= 0) { ::close(fd_); fd_ = -1; }
    open_ = false;
}

/** ★★★ CLOSE THE HELD HANDLE ON A 3 s DEADLINE (2026-10-05) — the HF+'s closeHandleOnDeadline. A radio
 *  whose descriptor has gone can block in airspy_close (it stops the stream and joins libairspy's
 *  threads, which may be waiting on transfers that will never complete), and the watchdog calling this
 *  must not be parked with it. Past the deadline the handle is ABANDONED to the worker: never closed
 *  from here, and its fd (our dup) is closed by the worker only after airspy_close returns, so a stuck
 *  call never has its descriptor recycled under it. False = timed out. */
bool AirspySource::closeHandleOnDeadline() {
    std::unique_lock<std::recursive_mutex> hw(hwMtx_);   // ★ b101 the handle is taken from the gain worker's reach first
    airspy_device* dying = dev_;
    const int fd = fd_;
    dev_ = nullptr;
    streaming_ = false;
    open_ = false;
    fd_ = -1;
    hw.unlock();   // ★ the (possibly hanging) close below is the detached worker's, never under our lock
    if (!dying) { if (fd >= 0) ::close(fd); return true; }
    auto done = std::make_shared<std::promise<void>>();
    auto fut  = done->get_future();
    std::thread([done, dying, fd]() {
        airspy_close(dying);          // stops the stream itself first
        if (fd >= 0) ::close(fd);
        done->set_value();
    }).detach();
    return fut.wait_for(std::chrono::seconds(3)) == std::future_status::ready;
}

/** ★ Is the USB descriptor we opened on still attached? usbfs answers a read with the device
 *  descriptor while it is, and -ENODEV for ever once it has gone or re-enumerated — the presence test
 *  the RTL, HF+ and HackRF use. True when there is no fd to ask (a serial-opened radio). */
bool AirspySource::fdAlive() const {
    if (fd_ < 0) return !fdOpened_ || dev_ != nullptr;
    uint8_t d[18];
    return ::pread(fd_, d, sizeof d, 0) == (ssize_t)sizeof d;
}

/** ★★★ LET GO OF A DEAD fd-OPENED HANDLE (Android, 2026-10-05). Nothing is sent to it again and the
 *  kernel can free the old device instance. Every setting, and whether the stream was WANTED, is kept
 *  for reopenOnFd. Idempotent. */
void AirspySource::releaseDeadHandle() {
    if (!dev_ && fd_ < 0) return;
    if (closeHandleOnDeadline())
        ASLOG("Airspy: released the dead USB handle — nothing will be sent to it again");
    else
        ASLOG("Airspy: closing the dead USB handle TIMED OUT after 3 s — abandoned to its worker");
}

/** ★★★ ADOPT A FRESH USB DESCRIPTOR AFTER A RE-PLUG (Android, 2026-10-05) — the R2/Mini half of the
 *  HF+'s reopenOnFd, in the same safe order: the old handle (if any) closed first on the deadline, fd
 *  after handle; only then the new descriptor, on our own dup.
 *  ★★ finishOpen() RESETS the gain mode from the single number it is given (the first-open rule), so
 *     everything the owner chose — mode, both preset positions, the three stages and their AGCs — is
 *     taken before and put back after. start() then re-states it all on the live stream (applyAll). */
bool AirspySource::reopenOnFd(int fd, std::string& err) {
    std::lock_guard<std::recursive_mutex> hw(hwMtx_);   // ★ b101 the gain state is put back under it, below
    const double rate   = rateHz_ > 0 ? rateHz_ : 0.0;
    const double centre = centreHz_;
    const bool   wanted = wantStreaming_;
    const int  mode = mode_, gainTenth = gainTenth_, lna = lna_, mixer = mixer_, vga = vga_;
    const int  p0 = presetTenth_[0], p1 = presetTenth_[1];
    const bool lnaAgc = lnaAgc_, mixerAgc = mixerAgc_;
    if (dev_ || fd_ >= 0) {
        if (!closeHandleOnDeadline()) {
            err = "the old Airspy handle did not close — not opening a second one on the same radio";
            ASLOG("Airspy: fresh fd NOT adopted: %s", err.c_str());
            return false;
        }
    }
    const bool ok = openFd(fd, rate > 0 ? rate : (rates_.empty() ? 3e6 : (double)rates_.front()),
                           centre, gainTenth, err);
    // ★ Put back what finishOpen overwrote — on failure too, so the NEXT fresh fd gets it all.
    mode_ = mode; gainTenth_ = gainTenth; lna_ = lna; mixer_ = mixer; vga_ = vga;
    presetTenth_[0] = p0; presetTenth_[1] = p1; lnaAgc_ = lnaAgc; mixerAgc_ = mixerAgc;
    wantStreaming_ = wanted;
    centreHz_ = centre;
    if (!ok) { ASLOG("Airspy: opening on the fresh USB fd FAILED: %s", err.c_str()); return false; }
    if (wanted && !start(err)) {
        ASLOG("Airspy: fresh USB fd opened but the stream would not start: %s", err.c_str());
        return false;
    }
    ASLOG("Airspy: radio back on a fresh USB fd (%.3f MS/s, %.3f MHz, %s)",
          rateHz_ / 1e6, centre / 1e6, wanted ? "streaming" : "not streaming");
    return true;
}

/** ★★★ EVERY SETTING, RE-STATED, AFTER THE STREAM IS RUNNING.
 *
 *  Three of the four faults our first Airspy tester reported are one fault (Onfliner, 2026-09-22,
 *  an Airspy Mini — the first one this driver has ever met):
 *    · "Gain control isn't working at all and sliders reset after some time"
 *    · "If you go back to the main menu and reconnect, the frequency stays at whatever it was but
 *       the audio sounds as if you're tuned to 100.0. Changing the frequency and back fixes it"
 *    · "Bias-T is not working"
 *  Every one of those settings was written BEFORE airspy_start_rx. The frequency symptom is the
 *  proof and it is unambiguous: the UI and the DSP agree on the old frequency and the AUDIO is
 *  somewhere else entirely, which can only mean the tuner never took the value we sent it — and
 *  the cure he found, retuning and coming back, is simply the first write that lands AFTER the
 *  stream is up.
 *  ★★ THIS IS WHAT EVERY OTHER AIRSPY CLIENT DOES. SDR++ and gr-osmosdr both start the transfer
 *     and then set frequency and gains; our open() set them all first, when nothing was running.
 *  ★★ SO THE STATE LIVES IN THIS OBJECT AND THE DEVICE IS TOLD ABOUT IT, rather than the device
 *     being the record. That also makes a rate change safe (see setSampleRate, which must stop
 *     the stream) and a reconnect honest: whatever the user last chose is re-stated, once,
 *     from one place. ★ One function, so a setting added later cannot be forgotten by half of a
 *     pair of call sites — the hand-maintained-list fault this project keeps paying for. */
void AirspySource::applyAll() {
    if (!dev_) return;
    airspy_set_packing(dev_, packing_ ? 1 : 0);
    airspy_set_rf_bias(dev_, bias_ ? 1 : 0);
    airspy_set_freq(dev_, (uint32_t)llround(centreHz_));
    { std::lock_guard<std::recursive_mutex> hw(hwMtx_); writeGain(gainSnap()); }   // ★ b101 in line here: the start
    airspy_vibe_set_adc_stats(dev_, adcEvery_);   // ★ beta92 a reopened handle keeps measuring if a pass asked
    ASLOG("Airspy: settings re-stated on the live stream — %.3f MHz, bias-T %s, packing %s",
          centreHz_ / 1e6, bias_ ? "on" : "off", packing_ ? "on" : "off");
}

/* ★★★ THE LIBRARY'S OWN THREADS TAKE THE IQ PRIORITY — the same fix, for the same reason, as the
 *  HF+ (see ahfThreadHook in airspyhf_source.cpp): libairspy drops a USB buffer when its consumer
 *  is late, and that consumer ran at the default priority under all of ours. */
static void airspyThreadHook(int role) {
    vibeIqThread(role == AIRSPY_THREAD_USB ? "vibe-asp-usb" : "vibe-asp-iq");
}

bool AirspySource::start(std::string& err) {
    if (!dev_) { err = "Airspy not open"; return false; }
    if (streaming_) return true;
    airspy_set_thread_hook(&airspyThreadHook);   // ★ before start: the threads are made there
    const int rc = airspy_start_rx(dev_, &airspyRxCallback, this);
    if (rc != AIRSPY_SUCCESS) { err = std::string("airspy_start_rx: ") + airspy_error_name((airspy_error)rc); return false; }
    streaming_ = true;
    wantStreaming_ = true;
    // ★ A fresh clock, so the stall watchdog does not read the time before a restart as silence.
    lastRx_.store(nowSecsMono(), std::memory_order_relaxed);
    // ★★★ AFTER the stream, never before — see applyAll().
    applyAll();
    return true;
}

void AirspySource::stop() {
    wantStreaming_ = false;   // ★ an explicit stop — a dead handle being let go is not one
    if (dev_ && streaming_) airspy_stop_rx(dev_);
    streaming_ = false;
}

void AirspySource::setFrequency(double hz) {
    // ★ Remembered FIRST (2026-10-05): a tune that lands while the handle is dead is where the radio
    //   should come back — see reopenOnFd.
    centreHz_ = hz;
    if (!dev_) return;
    airspy_set_freq(dev_, (uint32_t)llround(hz));
}

uint32_t AirspySource::nearestRate(double hz) const {
    if (rates_.empty()) return (uint32_t)llround(hz);
    uint32_t best = rates_.front();
    double bestD = 1e18;
    for (uint32_t r : rates_) {
        const double d = std::fabs((double)r - hz);
        if (d < bestD) { bestD = d; best = r; }
    }
    return best;
}

bool AirspySource::setSampleRate(double hz) {
    if (!dev_) return false;
    const uint32_t want = nearestRate(hz);
    /* ★★★ THE STREAM HAS TO STOP FIRST — "the sample rate won't change, it's stuck at 3.0M"
     *  (Onfliner's Mini, 2026-09-22). airspy_set_samplerate reconfigures the USB transfer geometry
     *  and libairspy will not have it while a transfer is running: the call fails, we returned
     *  false, and the radio stayed on whatever rate open() had chosen. The rate PICKER worked
     *  perfectly, which is what made it look like the picker.
     *  ★★ Stop, set, start again — and start() re-states every setting, so the frequency and the
     *     gains survive the restart rather than coming back at the device's defaults.
     *  ★ A failed set leaves the stream STOPPED only if the restart also fails, and then the
     *    caller is told: coming back at the old rate silently would be a radio that says it
     *    changed and did not. */
    const bool wasStreaming = streaming_;
    if (wasStreaming) stop();
    const bool ok = airspy_set_samplerate(dev_, want) == AIRSPY_SUCCESS;
    if (ok) rateHz_ = (double)want;
    if (wasStreaming) { std::string e; if (!start(e)) ASLOG("Airspy: restart after rate change failed: %s", e.c_str()); }
    if (!ok) return false;
    ASLOG("Airspy: sample rate %.3f MS/s", want / 1e6);
    return true;
}

void AirspySource::setGainTenthDb(int tenthDb) {
    gainTenth_ = tenthDb;
    /* ★★ "AUTO" ON THIS RADIO IS FREE MODE WITH BOTH STAGE AGCs ON — it has no whole-device
     *  automatic gain, and the two stage AGCs are the nearest thing it has. Naming it as a MODE
     *  rather than a magic negative number is the point of the three-way control. */
    if (tenthDb < 0) {
        lnaAgc_ = mixerAgc_ = true;
        mode_   = GainFree;
        applyGainMode();
        return;
    }
    /* ★ The slider drives whichever preset curve is selected, and is REMEMBERED against it. Moving
     *  it while in Free mode is the app asking for a preset, so the mode follows the control the
     *  user actually touched rather than the two disagreeing. */
    if (mode_ == GainFree) mode_ = GainLinear;
    presetTenth_[mode_ == GainSensitive ? 0 : 1] = tenthDb;
    applyGainMode();
}

/** ★★★ THE WHOLE GAIN PATH, IN ONE PLACE, matching SDR++ clause by clause — see the GainMode note
 *  in the header. The two preset modes force BOTH stage AGCs off before setting their curve,
 *  because a curve sets all three stages and an AGC still running would immediately overwrite two
 *  of them; Free honours the AGC switches, and the VGA is always manual because it has none. */
/* ★★★ b101 POSTED, NOT WRITTEN (2026-12-04, vibe_gain_worker.h). The shim calls every gain setter here holding modeMtx —
 *  the lock the DSP thread takes once per buffer — and a preset is three control transfers, Free mode five. The state is
 *  copied now, on the caller's thread (where it is consistent), and "vibe-asp-gain" writes the newest copy; one still
 *  waiting when a newer one arrives is never written. start() (applyAll) still writes it in line. */
void AirspySource::applyGainMode() {
    const GainSnap g = gainSnap();
    gainWorker_.post(0, [this, g] { std::lock_guard<std::recursive_mutex> hw(hwMtx_); writeGain(g); });
}

AirspySource::GainSnap AirspySource::gainSnap() const {
    return GainSnap{mode_, lna_, mixer_, vga_, lnaAgc_, mixerAgc_, {presetTenth_[0], presetTenth_[1]}};
}

void AirspySource::writeGain(const GainSnap& g) {
    if (!dev_) return;
    if (g.mode == GainFree) {
        airspy_set_lna_agc(dev_, g.lnaAgc ? 1 : 0);
        if (!g.lnaAgc)   airspy_set_lna_gain(dev_,   (uint8_t)(g.lna   < 0 ? 0 : g.lna));
        airspy_set_mixer_agc(dev_, g.mixerAgc ? 1 : 0);
        if (!g.mixerAgc) airspy_set_mixer_gain(dev_, (uint8_t)(g.mixer < 0 ? 0 : g.mixer));
        airspy_set_vga_gain(dev_, (uint8_t)(g.vga < 0 ? 0 : g.vga));
        ASLOG("Airspy: free gain — LNA %d%s, mixer %d%s, VGA %d",
              g.lna < 0 ? 0 : g.lna, g.lnaAgc ? " (AGC)" : "",
              g.mixer < 0 ? 0 : g.mixer, g.mixerAgc ? " (AGC)" : "", g.vga < 0 ? 0 : g.vga);
        return;
    }
    airspy_set_lna_agc(dev_, 0);
    airspy_set_mixer_agc(dev_, 0);
    const int tenth = g.preset[g.mode == GainSensitive ? 0 : 1];
    if (tenth < 0) return;              // no position chosen yet — leave the radio as it opened
    const uint8_t p = (uint8_t)presetFromTenth(tenth);
    if (g.mode == GainSensitive) airspy_set_sensitivity_gain(dev_, p);
    else                         airspy_set_linearity_gain(dev_, p);
    ASLOG("Airspy: %s gain preset %u of %d",
          g.mode == GainSensitive ? "sensitivity" : "linearity", p, kPresets - 1);
}

void AirspySource::applyGain() { applyGainMode(); }

void AirspySource::setGainMode(int mode) {
    mode_ = (mode == GainSensitive || mode == GainFree) ? mode : GainLinear;
    /* ★ The slider must report the position THIS mode was left at, not the one the other curve
     *  was on — see the per-mode gains in the header. */
    if (mode_ != GainFree) gainTenth_ = presetTenth_[mode_ == GainSensitive ? 0 : 1];
    applyGainMode();
}

void AirspySource::setSensitivityCurve(bool sensitivity) {
    setGainMode(sensitivity ? GainSensitive : GainLinear);
}

void AirspySource::setPreset(int mode, int tenthDb) {
    mode_ = (mode == GainSensitive) ? GainSensitive : GainLinear;
    if (tenthDb < 0) tenthDb = 0;
    presetTenth_[mode_ == GainSensitive ? 0 : 1] = tenthDb;
    gainTenth_ = tenthDb;
    applyGainMode();
}

/* ★★ A STAGE IS A FREE-MODE CONTROL. Moving one used to leave the preset curve silently; now it
 *  selects the mode it belongs to, so the panel and the radio cannot disagree about which of the
 *  three is in force. */
void AirspySource::setLnaGain(int v) {
    lna_ = v < 0 ? 0 : (v > 15 ? 15 : v);
    mode_ = GainFree; lnaAgc_ = false;
    applyGainMode();
}
void AirspySource::setMixerGain(int v) {
    mixer_ = v < 0 ? 0 : (v > 15 ? 15 : v);
    mode_ = GainFree; mixerAgc_ = false;
    applyGainMode();
}
void AirspySource::setVgaGain(int v) {
    vga_ = v < 0 ? 0 : (v > 15 ? 15 : v);
    mode_ = GainFree;
    applyGainMode();
}
/* ★ The stage AGCs exist only in Free mode — a preset curve sets all three stages itself, so an
 *  AGC left running there would overwrite two of them the moment it moved. Switching one on
 *  therefore selects Free, exactly as moving a stage does. */
void AirspySource::setLnaAgc(bool on)   { lnaAgc_ = on;   mode_ = GainFree; applyGainMode(); }
void AirspySource::setMixerAgc(bool on) { mixerAgc_ = on; mode_ = GainFree; applyGainMode(); }
void AirspySource::setBiasTee(bool on)  { bias_ = on;     if (dev_) airspy_set_rf_bias(dev_, on ? 1 : 0); }

/* ── ★★★ V12 beta92 THE SATELLITE-PASS GAIN HOLD (vibe_sat_gain_airspy.h) ── */
vibesatgain::AirspyState AirspySource::gainState() const {
    vibesatgain::AirspyState s;
    s.mode = mode_; s.sensTenth = presetTenth_[0]; s.linTenth = presetTenth_[1]; s.gainTenth = gainTenth_;
    s.lna = lna_; s.mixer = mixer_; s.vga = vga_; s.lnaAgc = lnaAgc_; s.mixerAgc = mixerAgc_;
    return s;
}
void AirspySource::restoreGainState(const vibesatgain::AirspyState& st) {
    mode_ = (st.mode == GainSensitive || st.mode == GainFree) ? st.mode : GainLinear;
    presetTenth_[0] = st.sensTenth; presetTenth_[1] = st.linTenth; gainTenth_ = st.gainTenth;
    lna_ = st.lna; mixer_ = st.mixer; vga_ = st.vga; lnaAgc_ = st.lnaAgc; mixerAgc_ = st.mixerAgc;
    applyGainMode();
}
void AirspySource::setAdcStats(bool on, double) {
    {
        std::lock_guard<std::mutex> lk(adcMtx_);
        adc_.restart(nowSecsMono());
    }
    adcEvery_ = on ? 4u : 0u;   // ★ one buffer in four — the RTL path's own price (local_sdr_shim enqueueIq)
    if (dev_) airspy_vibe_set_adc_stats(dev_, adcEvery_);
}
vibesatgain::AdcTake AirspySource::takeAdc() {
    std::lock_guard<std::mutex> lk(adcMtx_);
    return adc_.take();
}
void AirspySource::noteAdc(uint16_t lo, uint16_t hi, uint32_t rails, uint32_t total) {
    std::lock_guard<std::mutex> lk(adcMtx_);
    adc_.add(lo, hi, rails, total, nowSecsMono());
}
void AirspySource::setPacking(bool on)  { packing_ = on;  if (dev_) airspy_set_packing(dev_, on ? 1 : 0); }

} // namespace vibe

#else   // !VIBE_HAVE_AIRSPY — the whole driver compiled out (no libairspy on this platform)
namespace vibe {
AirspySource::AirspySource() = default;
AirspySource::~AirspySource() = default;
int AirspySource::deviceCount() { return 0; }
std::string AirspySource::deviceName(int) { return ""; }
bool AirspySource::tuneRangeContains(double) { return false; }
std::vector<int> AirspySource::gainListTenthDb() { return {}; }
bool AirspySource::open(int, double, double, int, std::string& err) { err = "built without Airspy support"; return false; }
bool AirspySource::openFd(int, double, double, int, std::string& err) { err = "built without Airspy support"; return false; }
bool AirspySource::finishOpen(double, double, int, std::string& err) { err = "built without Airspy support"; return false; }
void AirspySource::close() {}
bool AirspySource::start(std::string& err) { err = "built without Airspy support"; return false; }
void AirspySource::stop() {}
void AirspySource::setFrequency(double) {}
uint32_t AirspySource::nearestRate(double hz) const { return (uint32_t)hz; }
bool AirspySource::setSampleRate(double) { return false; }
void AirspySource::setGainTenthDb(int) {}
void AirspySource::applyGain() {}
/* ★ THE STUB SIDE NEEDS EVERY NEW MEMBER TOO. iOS compiles this branch, and a member added to
 *  the class but not defined here is an undefined symbol at LINK time — which the Xcode Cloud
 *  build reports long after the trigger has returned a run id. setGainMode arrived with the three
 *  gain modes and was missed; the archive check in build_ios.sh caught it. */
void AirspySource::setGainMode(int) {}
void AirspySource::setSensitivityCurve(bool) {}
void AirspySource::setPreset(int, int) {}
void AirspySource::setLnaGain(int) {}
void AirspySource::setMixerGain(int) {}
void AirspySource::setVgaGain(int) {}
void AirspySource::setLnaAgc(bool) {}
void AirspySource::setMixerAgc(bool) {}
void AirspySource::setBiasTee(bool) {}
void AirspySource::setPacking(bool) {}
void AirspySource::applyGainMode() {}
AirspySource::GainSnap AirspySource::gainSnap() const { return {}; }
void AirspySource::writeGain(const GainSnap&) {}
bool AirspySource::fdAlive() const { return true; }
void AirspySource::releaseDeadHandle() {}
bool AirspySource::reopenOnFd(int, std::string& err) { err = "built without Airspy support"; return false; }
void AirspySource::deliver(const float*, int) {}
double AirspySource::secondsSinceLastRx() const { return 1e9; }
vibesatgain::AirspyState AirspySource::gainState() const { return {}; }
void AirspySource::restoreGainState(const vibesatgain::AirspyState&) {}
void AirspySource::setAdcStats(bool, double) {}
vibesatgain::AdcTake AirspySource::takeAdc() { return {}; }
void AirspySource::noteAdc(uint16_t, uint16_t, uint32_t, uint32_t) {}
} // namespace vibe
#endif
