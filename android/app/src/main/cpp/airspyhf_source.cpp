// Airspy HF+ capture source — see airspyhf_source.h for why this exists and how it differs
// from the dongle and RSP paths.
#include "airspyhf_source.h"
#include "vibe_gain_worker.h"   // ★★★ b101 gain writes off the caller (see setGainTenthDb)
#include <memory>
#include <thread>
#include <future>
#include <atomic>
#include <chrono>

#ifdef VIBE_HAVE_AIRSPYHF
#ifdef VIBE_AIRSPYHF_HAS_FD
#include "airspyhf.h"          /* vendored + patched (Android) */
#else
#include <libairspyhf/airspyhf.h>   /* system/Homebrew (desktop) */
#endif
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <unistd.h>
#include <algorithm>
#include <cmath>
#include <mutex>
#include "vibe_thread.h"

namespace vibe {

namespace {
// The callback runs on libairspyhf's own streaming thread, so it may touch only what is
// listed here — never the object's public state.
struct CbCtx {
    AirspyHfSource::IqSink* sink;
    bool* lost;
    bool* paused;
    /** ★ Stamped on EVERY buffer, before the idle-park drop — see lastRxSecs(). */
    std::atomic<double>* lastRx;
    /** ★ Where the library's own dropped-sample count goes — see noteUsbDropped(). */
    AirspyHfSource* self;
};
}  // namespace

struct AirspyHfSource::Impl {
    airspyhf_device_t* dev = nullptr;
    uint64_t serial = 0;
    CbCtx ctx{};
    std::atomic<double> lastRx{0.0};   // see AirspyHfSource::lastRxSecs()
    // ★ Serialises every library call on this device. The shim's watchdog and the control
    // sockets both reach in, and libairspyhf makes no promise about concurrent use of one
    // handle. Cheap: these are configuration calls, not the sample path.
    std::recursive_mutex mtx;
    // ★★★ b101 the gain writes' own thread (vibe_gain_worker.h) — LAST, so it is joined before anything it touches goes
    GainWorker gain{"vibe-ahf-gain"};
};
/** ★★★ b101 the gain registers, as the worker's keys (latest per key wins) — see setGainTenthDb. */
enum { kGainAgc = 0, kGainThresh = 1, kGainAtt = 2, kGainLna = 3 };

// ── Enumeration ─────────────────────────────────────────────────────────────
// ★ airspyhf_list_devices(NULL, 0) returns the COUNT — the standard two-call form. Asking for
// serials up front would need a buffer sized from a number we do not have yet.
int AirspyHfSource::deviceCount() {
    const int n = airspyhf_list_devices(nullptr, 0);
    return n > 0 ? n : 0;
}

static uint64_t serialAt(int index) {
    const int n = airspyhf_list_devices(nullptr, 0);
    if (index < 0 || index >= n) return 0;
    std::vector<uint64_t> serials((size_t)n, 0);
    if (airspyhf_list_devices(serials.data(), (uint32_t)n) < 0) return 0;
    return serials[(size_t)index];
}

std::string AirspyHfSource::deviceName(int index) {
    const uint64_t sn = serialAt(index);
    if (!sn) return "";
    // ★ THE SERIAL IS PART OF THE NAME, not decoration. Two HF+ units are otherwise
    // identical in a picker, and an operator with two needs to know which one they chose.
    char buf[64];
    std::snprintf(buf, sizeof buf, "Airspy HF+ (%08X%08X)",
                  (unsigned)(sn >> 32), (unsigned)(sn & 0xFFFFFFFFu));
    return buf;
}

// ★ The two windows an HF+ Discovery actually has. The gap between them is REAL: 31-60 MHz is
// not merely poor, the hardware does not go there. A tolerance is allowed at the edges because
// a dial lands on round numbers and refusing 31.000 MHz exactly would be pedantic.
bool AirspyHfSource::tuneRangeContains(double hz) {
    return (hz >= 500.0 && hz <= 31.0e6) || (hz >= 60.0e6 && hz <= 260.0e6);
}

AirspyHfSource::AirspyHfSource() : impl_(new Impl) {}
AirspyHfSource::~AirspyHfSource() { impl_->gain.stop(); close(); delete impl_; }

// ── Streaming callback ──────────────────────────────────────────────────────
// ★ Samples are ALREADY interleaved complex float at roughly +/-1 — the engine's own format.
// The dongle and RSP paths hand the shim int16 and it converts; going through int16 here would
// quantise an 18-bit-effective radio down to 16 and back for no reason at all.
static double nowSecsMono() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

static int streamCb(airspyhf_transfer_t* t) {
    if (!t || !t->ctx) return 0;
    auto* c = (CbCtx*)t->ctx;
    if (!c->sink || !*c->sink || t->sample_count <= 0) return 0;
    // ★★ LIVENESS FIRST, BEFORE THE DROP. This buffer is proof the radio is alive; whether we
    // keep it is our decision, not the hardware's. Stamping after the pause check made an
    // idle-parked radio indistinguishable from an unplugged one.
    if (c->lastRx) c->lastRx->store(nowSecsMono(), std::memory_order_relaxed);
    // ★★★ AND WHAT THE LIBRARY LOST BEFORE THIS BUFFER — counted before the idle drop too: it is a
    //     fact about the USB path, not about whether anyone is listening. See noteUsbDropped().
    if (c->self && t->dropped_samples) c->self->noteUsbDropped((uint64_t)t->dropped_samples);
    if (c->paused && *c->paused) return 0;   // idle: drop, never tear the device down
    (*c->sink)(reinterpret_cast<const float*>(t->samples), t->sample_count);
    return 0;   // non-zero would ask the library to STOP streaming
}

/* ★★★ THE LIBRARY'S OWN THREADS TAKE THE IQ PRIORITY. libairspyhf runs two: the libusb event thread
 *  that completes and resubmits the transfers, and the consumer that converts each buffer and calls
 *  streamCb. Both used to run nameless at the default priority beneath every thread we raise, and
 *  a late consumer is not a late sample — it is a DROPPED one (see noteUsbDropped). Upstream raises
 *  both to HIGHEST on Windows and nowhere else; this is our equivalent, through the one hook our
 *  vendored copy adds (airspyhf_set_thread_hook).
 *  ★ Names fit Linux's 15 characters. */
#ifdef VIBE_AIRSPYHF_HAS_FD
static void ahfThreadHook(int role) {
    vibeIqThread(role == AIRSPYHF_THREAD_USB ? "vibe-ahf-usb" : "vibe-ahf-iq");
}
#endif

// ── Lifecycle ───────────────────────────────────────────────────────────────
bool AirspyHfSource::open(int index, double sampleRateHz, double centreHz,
                          int gainTenthDb, std::string& err) {
    if (open_) return true;
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);

    const uint64_t sn = serialAt(index);
    if (!sn) { err = "no Airspy HF+ at that index"; return false; }
    if (airspyhf_open_sn(&impl_->dev, sn) != AIRSPYHF_SUCCESS || !impl_->dev) {
        impl_->dev = nullptr;
        err = "could not open the Airspy HF+ (is another program using it?)";
        return false;
    }
    impl_->serial = sn;
    return finishOpen(sampleRateHz, centreHz, gainTenthDb, err);
}

double AirspyHfSource::lastRxSecs() const { return impl_->lastRx.load(std::memory_order_relaxed); }

/* ★★★ WE OPEN ON OUR OWN dup() OF THE DESCRIPTOR, NOT ON KOTLIN'S (2026-10-05) — the RTL path has done
 *  this since the use-after-free it documents in local_sdr_shim.cpp (`usbFd`). libusb_wrap_sys_device
 *  does NOT take ownership: libusb_close() leaves the fd open, so whoever closes it decides when the
 *  kernel's handle goes. Wrapping Kotlin's fd directly meant the UsbDeviceConnection's close() (a stop,
 *  or the re-attach recovery replacing a dead connection) could pull the descriptor out from under a
 *  libusb handle still in use — and a recycled fd number under a live handle sends our ioctls to some
 *  other file. Our dup is an independent descriptor on the same open file: Kotlin closes its copy when
 *  it likes, and we close ours in close(), AFTER airspyhf_close(). */
static int dupForLibusb(int fd) {
#ifdef VIBE_AIRSPYHF_HAS_FD
    return fd >= 0 ? ::dup(fd) : -1;
#else
    (void)fd; return -1;
#endif
}

bool AirspyHfSource::openFd(int fd, double sampleRateHz, double centreHz,
                            int gainTenthDb, std::string& err) {
#ifndef VIBE_AIRSPYHF_HAS_FD
    (void)fd; (void)sampleRateHz; (void)centreHz; (void)gainTenthDb;
    err = "this build's libairspyhf has no file-descriptor entry point";
    return false;
#else
    if (open_) return true;
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    if (fd < 0) { err = "invalid USB file descriptor"; return false; }
    const int own = dupForLibusb(fd);   // ★ see dupForLibusb
    if (own < 0) {
        err = "could not duplicate the Airspy HF+ USB descriptor (errno " + std::to_string(errno) + ")";
        std::fprintf(stderr, "airspyhf: %s\n", err.c_str());
        return false;
    }
    if (airspyhf_open_fd(&impl_->dev, own) != AIRSPYHF_SUCCESS || !impl_->dev) {
        impl_->dev = nullptr;
        ::close(own);
        err = "could not open the Airspy HF+ from the USB descriptor";
        return false;
    }
    fd_ = own;
    fdOpened_ = true;
    impl_->serial = 0;   // enumeration is unavailable here, so there is no serial to read
    return finishOpen(sampleRateHz, centreHz, gainTenthDb, err);
#endif
}

/** Everything after the handle exists — identical whichever way it was obtained. */
bool AirspyHfSource::finishOpen(double sampleRateHz, double centreHz,
                                int gainTenthDb, std::string& err) {
    hwRate_ = 0;   // ★ a new handle has no rate programmed yet — see setSampleRate
    // ★ ASK THE RADIO what rates it has. An HF+ Discovery tops out near 912 kHz where a dongle
    // does 2.4 MSPS, so a hard-coded list would offer rates it cannot do — and the failure
    // would be a stream that never starts rather than an error anyone could read.
    std::vector<uint32_t> rl;
    uint32_t n = 0;
    if (airspyhf_get_samplerates(impl_->dev, &n, 0) == AIRSPYHF_SUCCESS && n > 0 && n <= 100) {
        rl.assign(n, 0);
        if (airspyhf_get_samplerates(impl_->dev, rl.data(), n) != AIRSPYHF_SUCCESS)
            rl.clear();
        rl.erase(std::remove(rl.begin(), rl.end(), 0u), rl.end());
        std::sort(rl.begin(), rl.end());
    }
    // ★ A LAST RESORT ONLY — the real list comes from the radio. 912 kHz is the Discovery's
    // top rate (measured on hardware 2026-07-27; earlier comments here said 768, which is
    // the older HF+ Dual Port's ceiling, not this one).
    if (rl.empty()) rl = { 912000 };

    /* ★★★ b100 THE FIRMWARE DECIDES THE RULES — see vibe_airspyhf_fw.h. Airspy's R6.0.0 (2026-11-28) replaced the rate list
     *  (1475 / 1024 / 768 / 650 / 512 / 256 / 192 kS/s, "80 % alias-free"; no 912), so the version is read BEFORE the rate
     *  is chosen. ★ The reply buffer is zeroed and the call's own result checked: an old radio that answers nothing, or
     *  junk, parses as unknown — and unknown is the old firmware's rules, exactly as shipped. Read on every open (a radio
     *  re-flashed between a close and a reopen is a different radio). */
    char ver[64];
    std::memset(ver, 0, sizeof ver);
    const int vrc = airspyhf_version_string_read(impl_->dev, ver, (uint8_t)sizeof ver);
    ahffw::Fw fw = vrc == AIRSPYHF_SUCCESS ? ahffw::parseFw(std::string(ver, strnlen(ver, sizeof ver))) : ahffw::Fw{};
    /* ★★ THE RATE: chosen once per open, never re-rated live. `sampleRateHz` is what was asked — the owner's saved rate on
     *  a first open, the rate in force on a reopen (restartStream / reopenOnFd / the shim's reacquire all pass it back), so a
     *  reopen keeps the rate the DSP was built for. Old firmware ignores it: the top rate, as before. */
    ahffw::Choice ch = ahffw::chooseRate(rl, fw, ahffw::benchVerdict(), sampleRateHz);
    {
        std::lock_guard<std::mutex> lk(infoMtx_);
        rates_ = rl;
        fw_ = fw;
        choice_ = ch;
        fwR6_.store(ahffw::r6Plus(fw), std::memory_order_relaxed);
    }
    runRate_ = ch.rate;
#ifdef AIRSPYHF_HAS_VIBE_IQ_SWITCH
    /* ★★ b100 WHAT THE RADIO SAYS EACH RATE IS — Zero-IF (the library runs its IQ balancer and the 5 kHz IF shift on the
     *  host) or Low-IF (neither). Logged once per open, on every HF+, so R6's answer is on record. */
    {
        std::string arch;
        // ★ in the DEVICE's order — the library indexes the architecture table by it, not by our sorted copy
        std::vector<uint32_t> dev(n > 0 && n <= 100 ? n : 0, 0);
        if (!dev.empty() && airspyhf_get_samplerates(impl_->dev, dev.data(), n) != AIRSPYHF_SUCCESS) dev.clear();
        for (uint32_t i = 0; i < dev.size(); ++i) {
            const uint32_t r = dev[i];
            const int a = airspyhf_get_samplerate_architecture(impl_->dev, i);
            if (!arch.empty()) arch += ", ";
            arch += std::to_string(r / 1000) + "k " + (a < 0 ? "?" : a ? "low-IF" : "zero-IF");
        }
        std::fprintf(stderr, "airspyhf: firmware \"%s\" reports each rate's architecture: %s\n",
                     fw.raw.empty() ? "?" : fw.raw.c_str(), arch.empty() ? "(none)" : arch.c_str());
    }
    // ★★ the developer switch (setHostIqCorrection): the environment's word at open, else what was set before a reopen
    if (const char* e = std::getenv("VIBE_AHF_HOST_IQ")) hostIq_.store(!(e[0] == '0' || e[0] == 'n' || e[0] == 'N' || e[0] == 'f'));
    if (!ahffw::r6Plus(fw)) hostIq_.store(true);   // ★ older firmware: never off — the switch is R6's question
    airspyhf_set_iq_correction(impl_->dev, hostIq_.load() ? 1 : 0);
    if (!hostIq_.load())
        std::fprintf(stderr, "airspyhf: HOST IQ CORRECTION OFF (developer switch, R6 only) — IF shift and fine tuning stay on\n");
#endif

    // ★★★ ENABLE THE LIBRARY'S OWN DSP EXPLICITLY, never by inheriting a default. It does the
    // IQ correction AND — the part that matters — the IF SHIFT: an HF+ runs LOW-IF at some
    // sample rates (airspyhf_is_low_if reports which), and without this the tuned signal does
    // not arrive at baseband at all. Everything downstream assumes zero-IF, so a wrong default
    // here would be a quiet, whole-system sensitivity fault rather than an error anyone sees.
    // ★ Upstream does default it on, so this is belt-and-braces — but a default we depend on
    // this heavily should be stated, not assumed.
    airspyhf_set_lib_dsp(impl_->dev, 1);
    /* ★★★ THE LIGHT IQ BALANCER ON 64-BIT ARM LINUX TOO. libairspyhf picks its balancer's workload with
     *  `#if defined(__arm__)` (iqbalancer.h) — a macro only 32-bit ARM defines. So a Pi 2 on armhf has always had the
     *  light settings (every 5th buffer, FFT integration 2, overlap 1, correlation 4), and the SAME class of board on a
     *  64-bit OS — the R36S, a Pi 3/4/5 on arm64 — got the desktop ones (every buffer, 4 / 2 / 16): measured on the R36S
     *  (2026-11-06, 912 kS/s) the HF+ IQ thread alone took 44 % of an A35 core.
     *  ★ Trade-off: the image-rejection search converges more slowly after a retune (the same as every armhf host,
     *    where nobody has reported it); the correction it settles on is the same. Macs, x86 and Android keep the
     *    library's own choice. */
    // ★ b100: the override itself lives in vibe_airspyhf_fw.h balancerOverride(), so the benchmark's ahf_iq_1475 row
    //   (vibe_benchmark_ahf.h) applies exactly what this does. It is set only on 64-bit ARM Linux, as before.
    if (const ahffw::BalancerCfg bc = ahffw::balancerOverride(); bc.apply)
        airspyhf_iq_balancer_configure(impl_->dev, bc.buffersToSkip, bc.fftIntegration, bc.fftOverlap, bc.corrIntegration);

    if (!setSampleRate(sampleRateHz)) {
        err = "the Airspy HF+ refused that sample rate";
        close();
        return false;
    }
    setFrequency(centreHz);
    // ★★ b101 at open the gain is written HERE, before the stream starts (as it always was) — not posted to the worker
    { int keys[2]; const int n = gainStateFor(gainTenthDb, keys); for (int i = 0; i < n; ++i) writeGainReg(keys[i]); }

    open_ = true;
    lost_ = false;
    // ★ Say what we actually got. The requested rate is a hint (the radio's list wins) and
    // low-IF vs zero-IF changes what the library is doing internally — both are worth having in
    // a log when someone reports the radio being deafer than it should be.
    /* ★★★ b100 THE ONE LINE A TESTER SENDS BACK: firmware, the rate and why, the crop and the span shown, the IF
     *  architecture the radio reported for that rate, and every rate it listed. docs/v12/AIRSPY-HF-R6.md asks for it. */
    {
        std::string list;
        for (uint32_t r : rl) { if (!list.empty()) list += ","; list += std::to_string(r); }
        const double edge = ahffw::edgeCutoffHz((double)runRate_, ahffw::r6Plus(fw));
        std::fprintf(stderr, "airspyhf: open ok — firmware \"%s\" (%s), rate %u Hz: %s; crop %.0f Hz per side, "
                             "%.0f Hz shown; %s-IF; radio lists [%s]\n",
                     fw.raw.empty() ? "?" : fw.raw.c_str(),
                     !fw.known ? "version unreadable: pre-R6 rules" : ahffw::r6Plus(fw) ? "R6+ rules" : "pre-R6 rules",
                     (unsigned)runRate_, ch.why.c_str(), edge, ahffw::shownSpanHz((double)runRate_, ahffw::r6Plus(fw)),
                     airspyhf_is_low_if(impl_->dev) ? "LOW" : "zero", list.c_str());
    }
    return true;
}

bool AirspyHfSource::start(std::string& err) {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    if (!open_ || !impl_->dev) { err = "device not open"; return false; }
    if (streaming_) return true;
    impl_->ctx = CbCtx{ &sink_, &lost_, &paused_, &impl_->lastRx, this };
#ifdef VIBE_AIRSPYHF_HAS_FD
    airspyhf_set_thread_hook(&ahfThreadHook);   // ★ before start: the threads are made there
#endif
    if (airspyhf_start(impl_->dev, &streamCb, &impl_->ctx) != AIRSPYHF_SUCCESS) {
        err = "the Airspy HF+ would not start streaming";
        return false;
    }
    streaming_ = true;
    wantStreaming_ = true;
    return true;
}

void AirspyHfSource::stop() {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    wantStreaming_ = false;   // ★ an explicit stop — a dead handle being let go is not one
    if (!streaming_ || !impl_->dev) return;
    airspyhf_stop(impl_->dev);
    streaming_ = false;
}

void AirspyHfSource::close() {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    stop();
    if (impl_->dev) { airspyhf_close(impl_->dev); impl_->dev = nullptr; }
    // ★ Our dup, and only AFTER the handle that used it is closed — see dupForLibusb.
    if (fd_ >= 0) { ::close(fd_); fd_ = -1; }
    open_ = false;
}

/* ★★★ STOP + START ON THE HANDLE WE HOLD — ON A DEADLINE (2026-10-05). The shallow and the fd-opened
 *  restarts used to run airspyhf_stop/airspyhf_start INLINE, holding impl_->mtx, with none of the
 *  deep path's guard. On a wedged-but-present HF+ (Nick's Pixel 6, overnight) a control transfer that
 *  never answered then held the mutex for ever: every control thread queued behind it, shutdown
 *  queued behind them, and on Android that is an ANR rather than a radio the watchdog can retry.
 *  libairspyhf's control transfers now time out at 1 s each, so this SHOULD always return — the
 *  deadline is the belt to those braces, because "should" is what the last hang said too.
 *  ★ 5 s, not the close's 3: a stop + start is several bounded transfers plus the transfer reap
 *    (up to 1 s), and a slow-but-alive radio must not be abandoned for being slow.
 *  ★★ ON A TIMEOUT THE HANDLE IS ABANDONED, NOT REUSED — the worker is still inside the library with
 *     it, and a second call on the same handle is how a stuck radio becomes a stuck process. The
 *     worker is detached (joining would inherit the hang), exactly as the deep path's close is, and
 *     the radio needs a fresh handle: a deep reopen by serial on a desktop, a fresh fd from
 *     UsbManager on Android. */
bool AirspyHfSource::restartOnHandle(std::string& err) {
    airspyhf_device* dev = impl_->dev;
    if (!dev) { err = "device not open"; return false; }
    const bool wasStreaming = streaming_;
    streaming_ = false;
    impl_->ctx = CbCtx{ &sink_, &lost_, &paused_, &impl_->lastRx, this };
#ifdef VIBE_AIRSPYHF_HAS_FD
    airspyhf_set_thread_hook(&ahfThreadHook);   // ★ before start: the threads are made there
#endif
    CbCtx* ctx = &impl_->ctx;
    auto done = std::make_shared<std::promise<int>>();
    auto fut  = done->get_future();
    std::thread([done, dev, wasStreaming, ctx]() {
        // ★ A failure to stop is EXPECTED and must not abort the restart — see restartStream.
        if (wasStreaming) airspyhf_stop(dev);
        done->set_value(airspyhf_start(dev, &streamCb, ctx));
    }).detach();
    if (fut.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
        abandonHandle();
        err = "the Airspy HF+ did not answer a stream restart within 5 s — handle abandoned, it needs a fresh one";
        std::fprintf(stderr, "airspyhf: stream restart TIMED OUT after 5 s — abandoning the handle "
                             "(the radio is wedged; it needs reopening, or replugging on Android)\n");
        return false;
    }
    if (fut.get() != AIRSPYHF_SUCCESS) {
        err = "the Airspy HF+ would not start streaming";
        std::fprintf(stderr, "airspyhf: stream restart: start FAILED on the held handle\n");
        return false;
    }
    streaming_ = true;
    lost_ = false;
    return true;
}

/** ★★★ CLOSE THE HELD HANDLE ON A 3 s DEADLINE — the deep restart's close, now shared with the Android
 *  dead-fd release below. See the long note in restartStream for why it is a detached worker.
 *  ★ OUR FD IS CLOSED IN THE WORKER, AFTER airspyhf_close — so a close that never returns never has its
 *    descriptor pulled from under it (see abandonHandle). Caller holds impl_->mtx. False = timed out. */
bool AirspyHfSource::closeHandleOnDeadline() {
    airspyhf_device* dying = impl_->dev;
    const bool wasStreamingNow = streaming_;
    const int fd = fd_;
    streaming_ = false;
    impl_->dev = nullptr;
    open_ = false;
    fd_ = -1;
    hwRate_ = 0;
    if (!dying) { if (fd >= 0) ::close(fd); return true; }
    auto done = std::make_shared<std::promise<void>>();
    auto fut  = done->get_future();
    std::thread([done, dying, wasStreamingNow, fd]() {
        if (wasStreamingNow) airspyhf_stop(dying);
        airspyhf_close(dying);
        if (fd >= 0) ::close(fd);
        done->set_value();
    }).detach();
    return fut.wait_for(std::chrono::seconds(3)) == std::future_status::ready;
}

/** ★ Is the USB descriptor we opened on still attached to a device? usbfs answers a read with the
 *  device descriptor while it is, and -ENODEV for ever once it has gone or re-enumerated — the same
 *  presence test the shim's RTL path uses (findOurDevice). True when there is no fd to ask. */
bool AirspyHfSource::fdAlive() const {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    if (fd_ < 0) return !fdOpened_ || impl_->dev != nullptr;
    uint8_t d[18];
    return ::pread(fd_, d, sizeof d, 0) == (ssize_t)sizeof d;
}

/** ★★★ LET GO OF A DEAD fd-OPENED HANDLE (Android, 2026-10-05). Stop + close on the deadline, then our
 *  dup, so nothing is ever issued on it again and the kernel can free the old device instance. The
 *  settings, and whether the stream was WANTED, are kept for reopenOnFd. Idempotent. */
void AirspyHfSource::releaseDeadHandle() {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    lost_ = true;
    if (!impl_->dev && fd_ < 0) return;
    if (closeHandleOnDeadline())
        std::fprintf(stderr, "airspyhf: released the dead USB handle — nothing will be sent to it again\n");
    else
        std::fprintf(stderr, "airspyhf: closing the dead USB handle TIMED OUT after 3 s — abandoned to its worker\n");
}

/** ★★★ ADOPT A FRESH USB DESCRIPTOR AFTER A RE-PLUG (Android, 2026-10-05) — the HF+ half of what the RTL
 *  path does in reopenDevice() with freshUsbFd. Nick's HF+ "couldn't be found" after a crash until it was
 *  unplugged and re-plugged, and even then the running server never took it back: the fd path only ever
 *  retried on the DEAD handle, and the Kotlin recovery only knew how to find a dongle.
 *  ★ SAFE ORDER: the old handle (if any) is closed first — on the deadline, fd after handle — and only
 *    then is the new descriptor opened (on our own dup; the caller keeps `fd`). Rate, tuning and gain
 *    come back through finishOpen from the members we hold, then the AGC threshold and preamp; the shim
 *    re-states the owner's per-radio switches (attenuator, AGC, calibration) after this returns. */
bool AirspyHfSource::reopenOnFd(int fd, std::string& err) {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    const double rate   = curRate_ > 0.0 ? curRate_ : 0.0;
    const double centre = curCentre_;
    const int    gain   = curGainTenth_;
    const bool   wanted = wantStreaming_;
    if (impl_->dev || fd_ >= 0) {
        if (!closeHandleOnDeadline()) {
            err = "the old Airspy HF+ handle did not close — not opening a second one on the same radio";
            std::fprintf(stderr, "airspyhf: fresh fd NOT adopted: %s\n", err.c_str());
            return false;
        }
    }
    open_ = false;
    if (!openFd(fd, rate, centre, gain, err)) {
        wantStreaming_ = wanted;   // ★ a failed open's close() cleared it; the next fresh fd must still stream
        std::fprintf(stderr, "airspyhf: opening on the fresh USB fd FAILED: %s\n", err.c_str());
        return false;
    }
    writeGainReg(kGainThresh);   // ★ b101 written here, on the reopen (the handle is new), not posted
    writeGainReg(kGainLna);
    if (wanted && !start(err)) {
        std::fprintf(stderr, "airspyhf: fresh USB fd opened but the stream would not start: %s\n", err.c_str());
        return false;
    }
    lost_ = false;
    std::fprintf(stderr, "airspyhf: radio back on a fresh USB fd (rate %u, centre %.0f Hz, %s)\n",
                 hwRate_, centre, wanted ? "streaming" : "not streaming");
    return true;
}

/** ★ Forget a handle a timed-out worker still holds. Never closed from here — see restartOnHandle.
 *  ★ Its fd (our dup) is LEAKED with it, on purpose: closing a descriptor a stuck ioctl may still be
 *    using lets the number be reused, and the library's next call would land on some other file. */
void AirspyHfSource::abandonHandle() {
    if (fd_ >= 0) std::fprintf(stderr, "airspyhf: leaking fd %d with the abandoned handle\n", fd_);
    fd_ = -1;
    impl_->dev = nullptr;
    streaming_ = false;
    open_ = false;
    lost_ = true;
}

// ★★★ See the header for why this is safe here and deliberately absent on the RTL path.
bool AirspyHfSource::restartStream(bool deep, std::string& err) {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    // ★★★ A DEEP RESTART MUST BE ALLOWED WITH NO HANDLE — that is the ONLY state it can help in.
    // This guard used to cover both paths, and it turned one failed attempt into a permanently
    // dead radio: a nudged USB plug re-enumerates the device, attempts 1-2 (shallow) fail because
    // the handle is stale, attempt 3 goes deep, closes the handle and sets dev=nullptr — and if the
    // reopen misses by a second, because the device has not finished re-enumerating, EVERY later
    // attempt returns "device not open" here without going near the radio. The back-off kept
    // ticking and the log kept saying it was retrying; nothing ever did. Only killing the process
    // cured it (Stuart, 2026-08-02: "a little nudge of the USB port is enough to kill it").
    // ★★ The serial survives in impl_->serial, which is what a deep restart reopens by, so a
    // handle-less device is recoverable — it just has to be ALLOWED to try.
    if (!deep && (!open_ || !impl_->dev)) { err = "device not open"; return false; }

    if (!deep) {
        // ── Shallow: the handle is still good, the stream just stopped delivering. ──
        // ★ A failure to stop is EXPECTED and must not abort the restart — we are here
        //   precisely because the device is misbehaving, and refusing to re-start because the
        //   teardown of an already-broken stream complained would leave the radio dead for
        //   good. Same reasoning as the RSP's Uninit.
        // ★ On a deadline since 2026-10-05 — see restartOnHandle.
        if (!restartOnHandle(err)) return false;
        std::fprintf(stderr, "airspyhf: stream restarted after a stall\n");
        return true;
    }

    // ★★★ NOT WHERE THE HANDLE CAME FROM AN fd (Android). openFd leaves impl_->serial at 0, so the reopen
    //     below could never succeed: the deep path only ever CLOSED the radio for good — and on Nick's
    //     Pixel 6 that close was the SIGABRT (Play vitals, 2026-10-04). A fresh fd has to come from the Java
    //     layer, which this cannot ask for, so keep the handle and let the shallow restart (which now really
    //     restarts a stream that died on its own — see libairspyhf kill_io_threads) keep trying.
    if (impl_->serial == 0) {
        err = "the Airspy HF+ stream stalled; retrying on the same handle (an fd-opened radio cannot be reopened here)";
        if (!open_ || !impl_->dev) return false;
        if (!restartOnHandle(err)) return false;
        std::fprintf(stderr, "airspyhf: stream restarted on the same handle (fd-opened; no deep reopen)\n");
        return true;
    }

    // ── Deep: the handle itself is suspect, so throw it away and open a fresh one. ──
    // ★ BY SERIAL, NOT BY INDEX. Enumeration order is not stable across a re-plug, and this
    //   box may well have more than one radio on it — reopening "device 0" could hand us a
    //   different radio than the operator was listening to.
    const uint64_t serial = impl_->serial;
    const double   rate   = curRate_ > 0.0 ? curRate_ : 912000.0;
    const double   centre = curCentre_;
    const int      gain   = curGainTenth_;
    const bool     wasStreaming = streaming_;

    // ★★★ CLOSE ON A DEADLINE — airspyhf_close() CAN HANG FOR EVER, and it took the whole
    //     recovery thread with it. Caught with gdb on the Pi (2026-08-08): with three radios
    //     running, this thread sat in airspyhf_close() called from here, and the watchdog's log
    //     simply STOPPED mid-ladder. The radio was down, and so was the only thing that could have
    //     brought it back — a hang is worse than the fault it was trying to cure.
    //
    // ★★ THE WORKER IS DETACHED DELIBERATELY, exactly as SdrplaySource::withTimeout does for the
    //    same reason: joining would inherit the hang we are escaping. A leaked blocked thread is a
    //    far smaller problem than a frozen watchdog, and it unwinds itself if the library ever
    //    returns.
    // ★ We do NOT then reopen after a timed-out close: the library still owns that handle, and
    //   opening a second one on the same device is how you turn a stuck radio into a stuck
    //   PROCESS. Report it, keep the server up, and let the ladder try again later.
    if (!closeHandleOnDeadline()) {
        err = "the Airspy HF+ did not respond to being closed — it needs replugging";
        std::fprintf(stderr, "airspyhf: close timed out; not reopening\n");
        return false;
    }

    if (serial == 0 ||
        airspyhf_open_sn(&impl_->dev, serial) != AIRSPYHF_SUCCESS || !impl_->dev) {
        impl_->dev = nullptr;
        // ★ Report the truth. On Android a genuinely re-enumerated device needs a fresh USB
        //   fd that only the Java layer can obtain — see the header.
        err = "could not reopen the Airspy HF+ (it may have re-enumerated)";
        std::fprintf(stderr, "airspyhf: deep restart FAILED: %s\n", err.c_str());
        return false;
    }
    if (!finishOpen(rate, centre, gain, err)) {
        std::fprintf(stderr, "airspyhf: deep restart re-open FAILED: %s\n", err.c_str());
        return false;
    }
    // Put the HF+-specific switches back — finishOpen only replays rate/tune/gain.
    writeGainReg(kGainThresh);   // ★ b101 written here, on the reopen (the handle is new), not posted
    writeGainReg(kGainLna);
    if (wasStreaming && !start(err)) {
        std::fprintf(stderr, "airspyhf: deep restart could not stream: %s\n", err.c_str());
        return false;
    }
    lost_ = false;
    std::fprintf(stderr, "airspyhf: device reopened after a stall (serial %016llx)\n",
                 (unsigned long long)serial);
    return true;
}

// ── Tuning and rate ─────────────────────────────────────────────────────────
void AirspyHfSource::setFrequency(double hz) {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    // ★ Remembered FIRST (2026-10-05): a tune that lands while the handle is dead (waiting for a fresh
    //   fd on Android) is where the listener wants the radio when it comes back — see reopenOnFd.
    curCentre_ = hz;           // remembered for restartStream(deep) / reopenOnFd
    if (!impl_->dev) return;
    airspyhf_set_freq(impl_->dev, (uint32_t)std::llround(hz));
}

uint32_t AirspyHfSource::nearestRate(double hz) const {
    if (rates_.empty()) return 0;
    // ★★★ 0 MEANS "THE RATE THIS RADIO SHOULD RUN AT" — its highest, which is its default.
    // The HF+ is now opened at exactly one rate and never re-rated (see the header), so this is
    // the only rate that ever reaches the hardware in normal use. Two things depend on it and
    // BOTH break at any other rate: the dead-lobe crop is a per-rate table whose numbers are
    // measured at 912 and merely inherited from SDR++ Brown elsewhere, and 228 kHz tunes some
    // 7.8 kHz off frequency on this firmware (2026-08-02, open). Stuart: "I think we just offer
    // the default on the server too otherwise that breaks all the dead space fix we added."
    // ★★ b100: "the rate it should run at" is now the one chosen at open (chooseRate) — the top rate on old firmware,
    //    exactly as before; on R6 the benchmark's or the owner's. Before an open, still the highest.
    if (hz <= 0.0) return runRate_ ? runRate_ : *std::max_element(rates_.begin(), rates_.end());
    uint32_t best = rates_.front();
    double bestErr = std::fabs((double)best - hz);
    for (uint32_t r : rates_) {
        const double e = std::fabs((double)r - hz);
        if (e < bestErr) { bestErr = e; best = r; }
    }
    return best;
}

bool AirspyHfSource::setSampleRate(double hz) {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    if (!impl_->dev) return false;
    // ★★★ THE HF+ RUNS AT ITS DEFAULT RATE, WHATEVER IT IS ASKED FOR — and this is the line that
    //     finally makes that true. nearestRate() has said "the HF+ is now opened at exactly one
    //     rate and never re-rated" for months, but it only honoured that for hz <= 0: a config
    //     carrying 768000 asked for 768000 and got it exactly.
    //
    // ★★★ AND THE ARCHITECTURE CHANGES WITH THE RATE. In libairspyhf, `is_low_if` is indexed BY
    //     SAMPLE RATE (`samplerate_architectures[samplerate]`), so different rates put the tuner in
    //     genuinely different modes — with a different IF and a different digital correction. At
    //     768 kHz Stuart's radio was tuning exactly 15.00 kHz high across the whole of medium wave
    //     (measured against the 9 kHz raster, 12/12 carriers agreeing to within 70 Hz) while being
    //     spot on at 9.4 MHz. At its default rate it is correct. Stuart, 2026-08-09: "if the radio
    //     is at 768 that was always broken, it needs to run at 912 truly."
    //
    // ★ An owner upgrading carries a stored 768000 that nothing rewrites, so refusing it HERE is
    //   what fixes an existing install — the setup page no longer offers it, but the config file
    //   still holds it.
    // ★★ b100: "its own rate" is the one chosen at open — see chooseRate in vibe_airspyhf_fw.h. Chosen ONCE per open;
    //    a live request never re-rates the radio (the shim builds its DSP from rateInForce(), so they cannot disagree).
    // ★ The MW note above is history: the 15.00 kHz error turned out, eleven hours later, to be the DONGLE's 15 kHz offset
    //   tuning applied to every radio (9882df1b3, "at every sample rate"), not the rate. The single-rate rule stays for
    //   the crop and for the still-unexplained 7.8 kHz at 228 kS/s on old firmware. docs/v12/AIRSPY-HF-R6.md has the rest.
    const uint32_t r = nearestRate(0);
    if (hz > 0 && (uint32_t)hz != r && hwRate_)   // ★ a live request; at open the "open ok" line says why
        std::fprintf(stderr, "airspyhf: asked for %.0f Hz, using the rate chosen at open, %u Hz "
                             "(the HF+ is never re-rated live)\n", hz, r);
    if (!r) return false;
    /* ★★★ AN UNCHANGED RATE NEVER REACHES THE LIBRARY (2026-10-05). airspyhf_set_samplerate() begins
     *     with libusb_clear_halt() on the bulk endpoint the stream is reading — a known way to kill a
     *     live stream — and the shim calls this on EVERY rate change it handles, while streaming, with
     *     a rate that (see above) can only ever resolve to the one this handle already runs at. So it
     *     was all risk and no change. hwRate_ is per HANDLE: 0 after any open, so a fresh handle is
     *     always programmed. */
    if (r == hwRate_) { curRate_ = (double)r; return true; }
    // ★ A REAL change on a live stream: stop, set, start — never clear_halt under running transfers.
    //   (Unreachable today, since every request resolves to the top rate; here so it stays safe.)
    const bool wasStreaming = streaming_;
    if (wasStreaming) { airspyhf_stop(impl_->dev); streaming_ = false; }
    const bool ok = airspyhf_set_samplerate(impl_->dev, r) == AIRSPYHF_SUCCESS;
    if (ok) { hwRate_ = r; curRate_ = (double)r; }   // curRate_ remembered for restartStream(deep)
    else std::fprintf(stderr, "airspyhf: set sample rate %u FAILED\n", r);
    if (wasStreaming) { std::string e; if (!start(e)) std::fprintf(stderr, "airspyhf: restart after the rate change FAILED: %s\n", e.c_str()); }
    return ok;
}

/** ★★ b100 see the header. R6 only; the IF shift and fine tuning are untouched (airspyhf_set_iq_correction, ours). */
bool AirspyHfSource::setHostIqCorrection(bool on) {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    if (!fwR6_.load()) {
        std::fprintf(stderr, "airspyhf: host IQ correction switch refused — firmware is not R6 (it stays on)\n");
        return false;
    }
#ifdef AIRSPYHF_HAS_VIBE_IQ_SWITCH
    hostIq_.store(on);
    if (impl_->dev) airspyhf_set_iq_correction(impl_->dev, on ? 1 : 0);
    std::fprintf(stderr, "airspyhf: host IQ correction %s (developer switch)\n", on ? "ON" : "OFF");
    return true;
#else
    (void)on;
    std::fprintf(stderr, "airspyhf: host IQ correction switch refused — this libairspyhf has no such call\n");
    return false;
#endif
}

/* ★★★ b101 NONE OF THESE WRITES THE RADIO ON THE CALLER'S THREAD (2026-12-04, vibe_gain_worker.h). The shim calls them
 *  holding modeMtx — the lock the DSP thread takes once per buffer — and each is a USB control transfer; with ~9 ms of IQ
 *  queued ahead of the DSP at 912 kS/s, one slow transfer was a hole. They record what was asked and post the register;
 *  "vibe-ahf-gain" writes it (latest per register wins, in the order asked) under impl_->mtx, so a close cannot free the
 *  handle under it. Open and reopen still write in line (writeGainReg), before the stream runs. */

int AirspyHfSource::gainStateFor(int tenthDb, int keys[2]) {
    curGainTenth_ = tenthDb;   // remembered for restartStream(deep) / reopenOnFd — first, as setFrequency
    if (tenthDb < 0) { agc_ = true; keys[0] = kGainAgc; return 1; }
    agc_ = false;
    const int wantDb = std::min(480, tenthDb) / 10;      // 0..48 dB of wanted gain
    att_ = std::max(0, std::min(8, (48 - wantDb) / 6));
    keys[0] = kGainAgc; keys[1] = kGainAtt;               // ★ AGC off FIRST — the attenuator is ignored while it runs
    return 2;
}

void AirspyHfSource::writeGainReg(int key) {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    if (!impl_->dev) return;
    // ★ LOGGED, because "this control does nothing" is indistinguishable from "this control never arrived" — with the
    //   call visible in the log, a reported no-op is a fact about the RADIO rather than a guess about our plumbing.
    switch (key) {
    case kGainAgc: {
        const bool on = agc_.load();
        const int rc = airspyhf_set_hf_agc(impl_->dev, on ? 1 : 0);
        std::fprintf(stderr, "airspyhf: agc %s -> rc %d\n", on ? "ON" : "off", rc);
        break; }
    case kGainThresh: {
        const bool high = agcHigh_.load();
        const int rc = airspyhf_set_hf_agc_threshold(impl_->dev, high ? 1 : 0);
        std::fprintf(stderr, "airspyhf: agc threshold %s -> rc %d\n", high ? "HIGH" : "low", rc);
        break; }
    case kGainAtt: {
        const int a = att_.load();
        const int rc = airspyhf_set_hf_att(impl_->dev, (uint8_t)a);
        std::fprintf(stderr, "airspyhf: attenuation %d dB -> rc %d\n", a * 6, rc);
        break; }
    case kGainLna: {
        const bool on = lna_.load();
        const int rc = airspyhf_set_hf_lna(impl_->dev, on ? 1 : 0);
        std::fprintf(stderr, "airspyhf: preamp %s -> rc %d\n", on ? "ON" : "off", rc);
        break; }
    }
}

void AirspyHfSource::postGainReg(int key) {
    // ★ The job reads the member when it RUNS, so a register asked twice before the worker reached it is written once,
    //   with the second value.
    impl_->gain.post(key, [this, key] { writeGainReg(key); });
}

void AirspyHfSource::setGainLandedHook(std::function<void()> landed) { impl_->gain.setLanded(std::move(landed)); }

// ── Gain ────────────────────────────────────────────────────────────────────
// ★★ THE SLIDER DRIVES THE ATTENUATOR, and it runs BACKWARDS relative to a dongle. An HF+ has
// no variable gain to turn up — it has a fixed front end, a switchable +6 dB preamp and a
// 0-48 dB attenuator. So "more gain" means "less attenuation", and the useful operating range
// is almost entirely about backing the front end OFF on a crowded HF band.
// ★ Mapping: the client's tenth-dB value is treated as a desired gain from 0 (max attenuation)
// to 480 (none). Negative means "let the radio decide", which is what its own AGC is for and
// is the right default on an HF+ — unlike a dongle, its AGC is good.
void AirspyHfSource::setGainTenthDb(int tenthDb) {
    int keys[2];
    const int n = gainStateFor(tenthDb, keys);
    for (int i = 0; i < n; ++i) postGainReg(keys[i]);
}

// ── HF+ specific ────────────────────────────────────────────────────────────
void AirspyHfSource::setAgc(bool on) { agc_ = on; postGainReg(kGainAgc); }

// ★ Stuart reports the threshold making no audible difference (2026-07-27). Plumbing verified;
// whether it has any effect in the 60-260 MHz window is unknown — the API documents no
// semantics, and the VHF front end is different hardware from the HF one.
void AirspyHfSource::setAgcThreshold(bool high) { agcHigh_ = high; postGainReg(kGainThresh); }

void AirspyHfSource::setAttenuation(int steps) { att_ = std::max(0, std::min(8, steps)); postGainReg(kGainAtt); }

void AirspyHfSource::setLna(bool on) { lna_ = on; postGainReg(kGainLna); }

void AirspyHfSource::setCalibrationPpb(int ppb) {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    if (impl_->dev) airspyhf_set_calibration(impl_->dev, ppb);
}

std::string AirspyHfSource::model() const { return "Airspy HF+"; }

}  // namespace vibe

#else   // ── no libairspyhf in this build ─────────────────────────────────────
namespace vibe {
struct AirspyHfSource::Impl {};
AirspyHfSource::AirspyHfSource() = default;
AirspyHfSource::~AirspyHfSource() = default;
int  AirspyHfSource::deviceCount() { return 0; }
std::string AirspyHfSource::deviceName(int) { return ""; }
bool AirspyHfSource::tuneRangeContains(double) { return true; }
bool AirspyHfSource::open(int, double, double, int, std::string& err) {
    err = "this build has no Airspy HF+ support"; return false;
}
bool AirspyHfSource::openFd(int, double, double, int, std::string& err) {
    err = "this build has no Airspy HF+ support"; return false;
}
bool AirspyHfSource::finishOpen(double, double, int, std::string& err) {
    err = "this build has no Airspy HF+ support"; return false;
}
void AirspyHfSource::close() {}
bool AirspyHfSource::start(std::string& err) { err = "no Airspy HF+ support"; return false; }
void AirspyHfSource::stop() {}
void AirspyHfSource::setFrequency(double) {}
uint32_t AirspyHfSource::nearestRate(double) const { return 0; }
bool AirspyHfSource::setSampleRate(double) { return false; }
void AirspyHfSource::setGainTenthDb(int) {}
void AirspyHfSource::setAgc(bool) {}
void AirspyHfSource::setAgcThreshold(bool) {}
void AirspyHfSource::setAttenuation(int) {}
void AirspyHfSource::setLna(bool) {}
void AirspyHfSource::setGainLandedHook(std::function<void()>) {}
void AirspyHfSource::setCalibrationPpb(int) {}
std::string AirspyHfSource::model() const { return ""; }
double AirspyHfSource::lastRxSecs() const { return 0.0; }
bool AirspyHfSource::restartStream(bool, std::string& err) {
    err = "this build has no Airspy HF+ support"; return false;
}
bool AirspyHfSource::fdAlive() const { return true; }
void AirspyHfSource::releaseDeadHandle() {}
bool AirspyHfSource::reopenOnFd(int, std::string& err) {
    err = "this build has no Airspy HF+ support"; return false;
}
bool AirspyHfSource::setHostIqCorrection(bool) { return false; }
}  // namespace vibe
#endif
