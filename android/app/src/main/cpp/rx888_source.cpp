// RX888 MkII capture source — EXPERIMENTAL (V12, 2026-11-30). See rx888_source.h and docs/v12/RX888.md.
// Built only where CMake defines VIBE_HAVE_RX888 (Linux amd64 / arm64 and, since b101, the Mac server).
#include "rx888_source.h"

#if defined(VIBE_HAVE_RX888)

#include "vibe_rx888_dsp.h"
#include "vibe_rx888_fx3.h"
#include "vibe_lora_crypto.h"   // ★ SHA-256 (header-only, our own) — the pinned firmware's check
#include "vibe_thread.h"
#include "vibedsp/gpu_front.h"   // ★ gpu-front-proto: VIBE_GPU_FRONT=1 on the Mac server (inline "off" elsewhere)
#include "vibe_iq_hole.h"   // ★★ b101 a failed transfer's loss, measured by the completion clock

#include <libusb.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <dirent.h>
#include <mutex>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <time.h>
#include <unistd.h>
#include <utility>
#include <pthread.h>
#if defined(__APPLE__)
#  include <mach/mach.h>
#endif

#if defined(__ANDROID__)
#  include <android/log.h>
#  define RXLOG(...) __android_log_print(ANDROID_LOG_INFO, "rx888", __VA_ARGS__)
#else
#  define RXLOG(...) do { std::fprintf(stderr, "rx888: " __VA_ARGS__); std::fputc('\n', stderr); } while (0)
#endif

extern char** environ;

namespace vibe {

namespace {

constexpr uint8_t kOut = LIBUSB_ENDPOINT_OUT | LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_RECIPIENT_DEVICE;   // 0x40
constexpr uint8_t kIn  = LIBUSB_ENDPOINT_IN  | LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_RECIPIENT_DEVICE;   // 0xC0
constexpr unsigned kCtlTimeoutMs = 1000;

double nowSec() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
/** Wall-clock seconds — the front-end history's time axis (b101). */
double epochSec() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }
double threadCpu() { timespec t{}; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return (double)t.tv_sec + t.tv_nsec * 1e-9; }

/* ★★ rx888-multicore (12-08): the converter's WORKERS (vibe_rx888_dsp.h SlicePool). Each is named vibe-rx888-wN and takes
 *  the converter's own rank (vibeIqThread) — a slice that misses the buffer's deadline is IQ dropped for every listener
 *  and decoder, exactly as the converter missing it would be. Their CPU is read from the converter thread (a per-thread
 *  clock, no per-slice bookkeeping) so converterCpuSeconds() still means the WHOLE converter. */
struct ConvWorkerClocks {
    static constexpr int kMax = 64;
#if defined(__APPLE__)
    std::atomic<mach_port_t> port[kMax];
    ConvWorkerClocks() { for (auto& p : port) p.store(MACH_PORT_NULL); }
    void self(int i) { if (i > 0 && i < kMax) port[i].store(pthread_mach_thread_np(pthread_self())); }
    double sum(int n) const {
        double t = 0;
        for (int i = 1; i <= n && i < kMax; ++i) {
            const mach_port_t pt = port[i].load();
            if (pt == MACH_PORT_NULL) continue;
            thread_basic_info_data_t bi{}; mach_msg_type_number_t c = THREAD_BASIC_INFO_COUNT;
            if (thread_info(pt, THREAD_BASIC_INFO, (thread_info_t)&bi, &c) != KERN_SUCCESS) continue;
            t += bi.user_time.seconds + bi.user_time.microseconds * 1e-6 + bi.system_time.seconds + bi.system_time.microseconds * 1e-6;
        }
        return t;
    }
#else
    clockid_t id[kMax]{}; std::atomic<bool> ok[kMax];
    ConvWorkerClocks() { for (auto& o : ok) o.store(false); }
    void self(int i) { if (i > 0 && i < kMax && pthread_getcpuclockid(pthread_self(), &id[i]) == 0) ok[i].store(true); }
    double sum(int n) const {
        double t = 0;
        for (int i = 1; i <= n && i < kMax; ++i) {
            if (!ok[i].load()) continue;
            timespec ts{}; if (clock_gettime(id[i], &ts) == 0) t += (double)ts.tv_sec + ts.tv_nsec * 1e-9;
        }
        return t;
    }
#endif
};
void convWorkerInit(int i, void* arg) {
    char nm[16]; std::snprintf(nm, sizeof nm, "vibe-rx888-w%d", i);
    vibeIqThread(nm);
    vibeJoinIqWorkgroup();   // ★★★ 12-10 the converter's work interval (vibe_thread.h) — real-time AND P-core
    static_cast<ConvWorkerClocks*>(arg)->self(i);
}

bool isRx888(const libusb_device_descriptor& d) {
    return d.idVendor == rx888::kVid && (d.idProduct == rx888::kPidBoot || d.idProduct == rx888::kPidFw);
}

std::string readString(libusb_device_handle* h, uint8_t idx) {
    if (!idx) return "";
    unsigned char b[256] = {0};
    const int n = libusb_get_string_descriptor_ascii(h, idx, b, sizeof b);
    return n > 0 ? std::string((const char*)b, (size_t)n) : std::string();
}

/** Every RX888 on the bus, sorted by (bus, port path) so an index is stable while nothing is plugged. */
std::vector<Rx888Source::Dev> walk(libusb_context* ctx) {
    std::vector<Rx888Source::Dev> out;
    libusb_device** l = nullptr;
    const ssize_t n = libusb_get_device_list(ctx, &l);
    for (ssize_t i = 0; i < n; ++i) {
        libusb_device_descriptor d{};
        if (libusb_get_device_descriptor(l[i], &d) != 0 || !isRx888(d)) continue;
        Rx888Source::Dev v;
        v.boot = d.idProduct == rx888::kPidBoot;
        v.bus = libusb_get_bus_number(l[i]);
        uint8_t ports[8]; const int np = libusb_get_port_numbers(l[i], ports, 8);
        for (int k = 0; k < np; ++k) v.ports.push_back(ports[k]);
        v.speed = libusb_get_device_speed(l[i]);   // ★ b101 meaningful only for a firmware device (the bootloader is USB 2)
        if (!v.boot) {
            // ★ The string read needs an open, but no claim and no request of ours — harmless to a radio that some
            //   other process (or we) are streaming from.
            libusb_device_handle* h = nullptr;
            if (libusb_open(l[i], &h) == 0) {
                v.serial = readString(h, d.iSerialNumber);
                v.product = readString(h, d.iProduct);
                libusb_close(h);
            }
        }
        out.push_back(v);
    }
    if (l) libusb_free_device_list(l, 1);
    std::sort(out.begin(), out.end(), [](const Rx888Source::Dev& a, const Rx888Source::Dev& b) {
        return a.bus != b.bus ? a.bus < b.bus : a.ports < b.ports;
    });
    return out;
}

libusb_device* findDevice(libusb_context* ctx, const Rx888Source::Dev& want, bool wantBoot) {
    libusb_device** l = nullptr;
    libusb_device* hit = nullptr;
    const ssize_t n = libusb_get_device_list(ctx, &l);
    for (ssize_t i = 0; i < n && !hit; ++i) {
        libusb_device_descriptor d{};
        if (libusb_get_device_descriptor(l[i], &d) != 0 || !isRx888(d)) continue;
        if ((d.idProduct == rx888::kPidBoot) != wantBoot) continue;
        if (libusb_get_bus_number(l[i]) != want.bus) continue;
        uint8_t ports[8]; const int np = libusb_get_port_numbers(l[i], ports, 8);
        if (std::vector<uint8_t>(ports, ports + std::max(0, np)) != want.ports) continue;
        hit = libusb_ref_device(l[i]);
    }
    if (l) libusb_free_device_list(l, 1);
    return hit;
}

std::string hexOf(const uint8_t* d, size_t n) { static const char* x = "0123456789abcdef"; std::string s; for (size_t i = 0; i < n; ++i) { s += x[d[i] >> 4]; s += x[d[i] & 15]; } return s; }

bool readFile(const std::string& p, std::vector<uint8_t>& out, size_t maxBytes) {
    FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) return false;
    out.clear();
    uint8_t b[65536]; size_t g;
    while ((g = std::fread(b, 1, sizeof b, f)) > 0) {
        out.insert(out.end(), b, b + g);
        if (out.size() > maxBytes) { std::fclose(f); return false; }   // ★ bounded — never a whole stray file
    }
    std::fclose(f);
    return true;
}
void mkdirs(const std::string& p) {
    std::string cur;
    for (size_t i = 0; i < p.size(); ++i) { cur += p[i]; if (p[i] == '/' && cur.size() > 1) ::mkdir(cur.c_str(), 0755); }
    ::mkdir(p.c_str(), 0755);
}
std::string sha256Hex(const std::vector<uint8_t>& b) { uint8_t d[32]; vibelora::crypto::sha256(b.data(), b.size(), d); return hexOf(d, 32); }

/** curl, no shell, bounded in time; the package already depends on curl (EiBi, the ASN data). */
int runCurl(const std::string& url, const std::string& dest) {
    std::vector<std::string> a = { "curl", "-fsSL", "--max-time", "60", "--retry", "2", "-o", dest, url };
    std::vector<char*> av; for (auto& s : a) av.push_back(&s[0]); av.push_back(nullptr);
    pid_t pid = 0;
    if (posix_spawnp(&pid, "curl", nullptr, nullptr, av.data(), environ) != 0) return -1;
    int st = 0;
    if (waitpid(pid, &st, 0) < 0) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

bool loadIntoBoot(libusb_context* ctx, const Rx888Source::Dev& dev, const std::vector<uint8_t>& image, std::string& err) {
    const auto im = fx3::parse(image.data(), image.size());
    if (!im.ok) { err = "the firmware image is not usable: " + im.err; return false; }
    libusb_device* d = findDevice(ctx, dev, true);
    if (!d) { err = "the RX888 in the bootloader went away"; return false; }
    libusb_device_handle* h = nullptr;
    const int o = libusb_open(d, &h);
    libusb_unref_device(d);
    if (o != 0) { err = std::string("cannot open the RX888 bootloader: ") + libusb_error_name(o) + " (USB permissions?)"; return false; }
    fx3::ControlFn ctl = [h](uint8_t req, uint16_t v, uint16_t i, uint8_t* data, uint16_t len, bool in) -> int {
        return libusb_control_transfer(h, in ? kIn : kOut, req, v, i, data, len, kCtlTimeoutMs);
    };
    const auto r = fx3::load(image.data(), im, ctl, true);
    libusb_close(h);
    if (!r.ok) { err = "firmware load failed: " + r.err; return false; }
    RXLOG("firmware: %zu bytes in %d pieces%s, started at %s", r.written, r.chunks,
          r.verifySkipped ? " (the bootloader would not read back — not verified)" : " (each read back and compared)",
          fx3::hex32(im.entry).c_str());
    return true;
}

/** The firmware-running boards on the bus now — (bus, port path, serial) — so a wait can tell which one is NEW. */
std::vector<Rx888Source::Dev> firmwareBoards(libusb_context* ctx) {
    std::vector<Rx888Source::Dev> out;
    for (const auto& v : walk(ctx)) if (!v.boot) out.push_back(v);
    return out;
}
/** After a load: wait (≤ 10 s) for 04b4:00f1 on the SAME port path — the same board, with its own serial.
 *  ★★ b101 …OR THE ONE NEW 00f1 (the Mac). On Linux the ROM bootloader (USB 2 bus) and the firmware (USB 3 bus) share a
 *     port number, so the path matches. On macOS a USB 3 port's High-Speed and SuperSpeed halves are DIFFERENT ports
 *     to IOKit (their location IDs differ), and a USB 3 hub is two hubs — so the path can never match there. Then the
 *     board is the single firmware device that was not on the bus before the load (`before`); two new ones at once
 *     cannot be told apart and nothing is guessed. Linux keeps the exact rule first, so nothing changes there. */
bool waitForFirmware(libusb_context* ctx, const Rx888Source::Dev& boot, const std::vector<Rx888Source::Dev>& before,
                     Rx888Source::Dev& got) {
    auto known = [&](const Rx888Source::Dev& v) {
        for (const auto& b : before) if (b.bus == v.bus && b.ports == v.ports && b.serial == v.serial) return true;
        return false;
    };
    const double until = nowSec() + 10.0;
    while (nowSec() < until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const auto now = firmwareBoards(ctx);
        for (const auto& v : now)
            // ★ the ROM bootloader enumerates on the USB 2 bus and the firmware on the USB 3 bus of the SAME port (seen on the
            //   RX888 MkII, 11-30: 00f3 on bus 3, 00f1 on bus 4) — so the port path decides, never the bus number
            if (v.ports == boot.ports && !known(v)) { got = v; return true; }
        const Rx888Source::Dev* fresh = nullptr; int nFresh = 0;
        for (const auto& v : now) if (!known(v)) { fresh = &v; ++nFresh; }
        if (nFresh == 1) {
            got = *fresh;
            RXLOG("firmware: the board came back on a different port path (bus %d) — taken as the one new RX888", (int)got.bus);
            return true;
        }
    }
    return false;
}

}  // namespace

// ═══ the open radio ═══════════════════════════════════════════════════════════════════════════════════════════
struct Rx888Source::Impl {
    libusb_context* ctx = nullptr;
    libusb_device_handle* h = nullptr;
    bool claimed = false;
    Rx888Options opt;
    std::vector<rx888::GainStep> ladder;
    std::atomic<int> step{0};
    /* ★★ b101 the loop, its figures and the front end's history — the converter writes them once a window (~100 ms),
     *  hwinfo / rx888stat / the history endpoint read them: one small lock, taken ten times a second. */
    mutable std::mutex agcMtx;
    rx888::Agc agc;
    rx888::FrontEndHistory hist;
    std::atomic<int> agcTarget{rx888::Agc::kTargetDefault};
    mutable std::mutex optMtx;
    std::vector<int> ladderTenths() const { std::vector<int> v; for (const auto& g : ladder) v.push_back(g.tenthDb); return v; }

    // ── transfers ──
    /** ★★ b101 `loss*`: the hole just before this buffer (ADC samples) — set under qm when it goes to `ready`, read by the
     *  converter when it takes it (Rx888Source::takeHole). */
    struct LossBefore { uint64_t adc = 0; uint32_t conv = 0, usb = 0; bool measured = false, unsized = false;
                        void add(const LossBefore& o) { adc += o.adc; conv += o.conv; usb += o.usb; measured |= o.measured; unsized |= o.unsized; } };
    /** `seq`: the order good transfers completed in (the reaper's count, under qm) — b101, so the converter can tell
     *  the first buffer that completed AFTER a gain write (see gain worker below). */
    struct X { libusb_transfer* t = nullptr; uint8_t* buf = nullptr; int bytes = 0; LossBefore loss; uint64_t seq = 0; };
    std::vector<X> xs;
    int inflightWanted = 0;
    std::mutex qm; std::condition_variable qcv;
    rx888::XferQueue q;        // ★★ b101 ready (for the converter) + free (to resubmit) — vibe_rx888_caps.h, tested there
    uint64_t goodSeq = 0;      // under qm
    std::atomic<int> active{0};
    std::atomic<bool> streaming{false}, stopping{false}, gone{false}, paused{false};
    std::atomic<uint64_t> drops{0}, dropsTaken{0}, usbErr{0}, samples{0}, clips{0};
    std::atomic<double> lastRx{0}, peakDb{-200}, convCpu{0}, reapCpu{0};
    int consecutiveErr = 0;
    std::thread reaper, conv;

    /* ★★ b101 GAIN WRITES OFF THE CONVERTER (2026-12-04). A gain step is two SETARGFX3 control transfers with a 1 s
     *  timeout each; made on the converter thread, any slowness in them is time the converter is not converting — and
     *  the live server dropped 8 ms of IQ across one (12:15:03). The converter now only POSTS the step it wants; this
     *  worker writes it (the latest wins — a step superseded before it was written is never written) and records which
     *  completed transfer came last before the write. The converter fires the gain-write hook when it takes the first
     *  buffer that completed AFTER the write — so the shim's step finder (noteStepSoon, 0.3 s) is told on the buffer the
     *  step can first be in, even with a backlog queued ahead of it (before, the hook fired at write time, ahead of any
     *  backlog). `stepMtx` orders every ATT/VGA write: the loop's (here) and the owner's (setGainTenthDb). */
    std::thread gainThr;
    std::mutex gm; std::condition_variable gcv;
    int gainWant = -1;                         // under gm: the step the loop wants written, -1 none
    /* ★★★ b101 …AND THE OWNER'S TOO (2026-12-04, Stuart: "make sure all VibeAGC's do the same for all SDR's"). The owner's
     *  setGainTenthDb wrote ATT + VGA on the CALLER's thread — the shim's, holding modeMtx, which the DSP thread takes once
     *  per buffer — so a manual gain step stalled the DSP for both control transfers. While streaming it is now posted
     *  here (latest wins) and written by the gain worker, which never checks agcOn_ for it; `ownerStep` is what the
     *  readout says meanwhile. Not streaming (no worker), it is written in line as before. */
    int ownerWant = -1;                        // under gm: the owner's step to write, -1 none
    std::atomic<int> ownerStep{-1};            // the owner's step until the worker has written it (gainTenthDb reads it)
    bool gainRun = false;                      // under gm
    std::mutex stepMtx;
    std::atomic<uint64_t> hookAfterSeq{0};     // 0 = no hook pending; else fire on the first buffer with seq > this
    void postStep(int s) { { std::lock_guard<std::mutex> lk(gm); gainWant = s; } gcv.notify_one(); }
    void cancelPostedStep() { std::lock_guard<std::mutex> lk(gm); gainWant = -1; }
    /** The owner's step, for the worker. False = no worker running (not streaming): the caller writes it itself. */
    bool postOwnerStep(int s) {
        { std::lock_guard<std::mutex> lk(gm); if (!gainRun) return false; ownerWant = s; gainWant = -1; ownerStep.store(s); }
        gcv.notify_one(); return true;
    }
    // ★★ b101 the reaper's own (complete() runs on it alone): USB failures since the last good transfer, and the clock
    LossBefore pendingLoss;              // a loss with no buffer after it in `ready` yet (under qm)
    uint32_t errsSinceGood = 0;
    uint64_t errBytesSinceGood = 0;      // what the failed transfers did receive — lost with them
    vibe::iqhole::ClockMeter usbClock;   // ADC samples
    double adcHz = 0;                    // the ADC rate streaming (set by start)
    Rx888Source::Hole convHole;          // the converter's: what takeHole hands the sink

    bool ctlOut(uint8_t req, uint16_t v, uint16_t i, const void* data, uint16_t len) {
        const int r = libusb_control_transfer(h, kOut, req, v, i, (unsigned char*)data, len, kCtlTimeoutMs);
        return r == (int)len;
    }
    int ctlIn(uint8_t req, uint16_t v, uint16_t i, void* data, uint16_t len) {
        return libusb_control_transfer(h, kIn, req, v, i, (unsigned char*)data, len, kCtlTimeoutMs);
    }
    bool ctl32(uint8_t req, uint32_t word) {
        uint8_t b[4] = { (uint8_t)word, (uint8_t)(word >> 8), (uint8_t)(word >> 16), (uint8_t)(word >> 24) };
        return ctlOut(req, 0, 0, b, 4);
    }
    bool setArg(uint16_t id, uint16_t value) {
        // ★ wIndex = the argument id, wValue = its value; the payload is ignored but some firmware wants one byte
        uint8_t z = 0;
        return ctlOut(rx888::kSetArgFx3, value, id, &z, 1) || ctlOut(rx888::kSetArgFx3, value, id, nullptr, 0);
    }
    bool i2cWrite(uint8_t reg, uint8_t val) { return ctlOut(rx888::kI2cWFx3, reg, rx888::kSi5351I2c, &val, 1); }
    int  i2cRead(uint8_t reg) { uint8_t v = 0; return ctlIn(rx888::kI2cRFx3, reg, rx888::kSi5351I2c, &v, 1) == 1 ? v : -1; }

    bool applyGpio() {
        Rx888Options o; { std::lock_guard<std::mutex> lk(optMtx); o = opt; }
        return ctl32(rx888::kGpioFx3, rx888::gpioWord(o.randomiser, o.dither, o.biasHf));
    }
    bool applyStep(int s) {
        s = std::max(0, std::min((int)ladder.size() - 1, s));
        const auto& g = ladder[(size_t)s];
        const bool a = setArg(rx888::kArgAtt, (uint16_t)g.attCode);
        const bool v = setArg(rx888::kArgVga, (uint16_t)(rx888::kVgaHighMode | g.vgaCode));
        step.store(s);
        return a && v;
    }
    /** ★ The Si5351 over the FX3's I2C passthrough. Register 3 (output enables) is read-modify-written on CLK0's bit
     *  only, so the board's other clock outputs keep whatever the firmware gave them. */
    bool clockByHost(double adcHz, double ppm, double& outHz, std::string& why) {
        /* ★★ 11-30 FIRST RADIO SESSION: our own Si5351 programming acked every write but left the ADC with no clock — no
         *    samples, then the firmware fell back to its bootloader. The firmware's STARTADC streams (60+ MS/s measured
         *    from Python). So the FIRMWARE sets the clock (clockByFirmware, ppm applied to the frequency it is asked for:
         *    1 Hz in 64.8 MHz = 0.015 ppm); this path stays for study behind VIBE_RX888_HOST_CLOCK=1. */
        if (!std::getenv("VIBE_RX888_HOST_CLOCK")) { why = "the firmware sets the clock (STARTADC)"; return false; }
        const auto p = rx888::si5351Plan(adcHz, ppm);
        if (!p.ok) { why = p.err; return false; }
        int oe = i2cRead(3);
        if (oe < 0) oe = 0x00;
        for (const auto& rv : p.regs) {
            uint8_t val = rv.second;
            if (rv.first == 3) { val = (uint8_t)((oe & ~0x01) | (rv.second & 0x01)); }
            if (rv.first == 22) { const int cur = i2cRead(22); if (cur >= 0) val = (uint8_t)((cur & ~0x40) | (rv.second & 0x40)); }
            if (!i2cWrite(rv.first, val)) { why = "I2C write to the Si5351 register " + std::to_string(rv.first) + " failed"; return false; }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));   // PLL lock
        outHz = p.outHz;
        return true;
    }

    static void LIBUSB_CALL onXfer(libusb_transfer* t) {
        auto* self = (Impl*)t->user_data;
        self->complete(t);
    }
    int indexOf(libusb_transfer* t) const { for (size_t i = 0; i < xs.size(); ++i) if (xs[i].t == t) return (int)i; return -1; }
    void complete(libusb_transfer* t) {
        const int idx = indexOf(t);
        if (stopping.load(std::memory_order_relaxed) || idx < 0) { active.fetch_sub(1); return; }
        bool resubmit = true, good = false;
        switch (t->status) {
        case LIBUSB_TRANSFER_COMPLETED: good = t->actual_length > 0; consecutiveErr = 0; break;
        case LIBUSB_TRANSFER_NO_DEVICE: gone.store(true); resubmit = false; break;
        case LIBUSB_TRANSFER_CANCELLED: resubmit = false; break;
        default:   // ERROR / STALL / OVERFLOW / TIMED_OUT
            usbErr.fetch_add(1);
            ++errsSinceGood; errBytesSinceGood += (uint64_t)std::max(0, t->actual_length);   // ★★ b101 sized at the next good one
            if (++consecutiveErr > 100) { RXLOG("USB: %d failed transfers in a row — stopping the stream", consecutiveErr); resubmit = false; }
            break;
        }
        /* ★★ b101 A FAILED TRANSFER'S LOSS, MEASURED. libusb says only that it failed; what the stream lost is what the
         *  completion clock says should have arrived and did not, rounded to whole transfers (the FX3 streams into whichever
         *  transfer is pending: the failed one's data, and any the device could not place meanwhile), and never less than
         *  what the failed ones had received. The reaper is the top-priority thread, so its completion times are the
         *  stream's own. Every good transfer keeps the clock. */
        LossBefore usbLoss;
        if (good) {
            const double t0 = nowSec(), n = (double)t->actual_length / 2.0;
            if (errsSinceGood) {
                const double L = usbClock.hole(t0, n, adcHz, (double)rx888::kXferBytes / 2.0, (double)errBytesSinceGood / 2.0);
                usbLoss.usb = errsSinceGood;
                if (L > 0) { usbLoss.adc = (uint64_t)L; usbLoss.measured = true; }
                else if (errBytesSinceGood) usbLoss.adc = errBytesSinceGood / 2;   // ★ no clock yet: at least what they held
                else usbLoss.unsized = true;
                errsSinceGood = 0; errBytesSinceGood = 0;
            } else usbClock.good(t0, n, adcHz);
        }
        int next = -1;
        {
            std::lock_guard<std::mutex> lk(qm);
            if (good) {
                X& x = xs[(size_t)idx];
                x.bytes = t->actual_length;
                x.seq = ++goodSeq;
                x.loss = pendingLoss; pendingLoss = {};
                x.loss.add(usbLoss);
                q.ready.push_back(idx);
            }
            else q.pushFree(idx);
            if (resubmit) {
                int dropped = -1;
                next = q.nextForUsb(dropped);   // ★ never wait for the DSP: a free one, else the oldest ready is dropped
                if (dropped >= 0) {
                    drops.fetch_add(1);
                    /* ★★ b101 …and the dropped buffer is a hole of EXACTLY its own size, just before the one now first in
                     *  line (not before whichever the converter happens to be converting as it is dropped). */
                    LossBefore d = xs[(size_t)dropped].loss;
                    d.adc += (uint64_t)xs[(size_t)dropped].bytes / 2; d.conv += 1;
                    xs[(size_t)dropped].loss = {};
                    if (!q.ready.empty()) xs[(size_t)q.ready.front()].loss.add(d); else pendingLoss.add(d);
                }
            }
        }
        if (good) { lastRx.store(nowSec(), std::memory_order_relaxed); qcv.notify_one(); }
        if (next >= 0) {
            if (libusb_submit_transfer(xs[(size_t)next].t) != 0) {
                usbErr.fetch_add(1);
                std::lock_guard<std::mutex> lk(qm); q.pushFree(next);
                active.fetch_sub(1);
            }
        } else active.fetch_sub(1);
    }

    void reaperLoop() {
        vibeIqThread("vibe-rx888-usb");   // ★ the IQ input: the top of Network > Audio > Spectrum > Decoders. ★★★ 12-18 RANK AUDIT (Stuart: client/server order Network > Audio > Spectrum > Decoders(user) > Decoders(background)): vibeIqThread, as every
                                          //   other radio's reader — on a Mac it adds REAL-TIME (vibeMacRealtime); vibeNetThread did not (Linux: same -20)
        timeval tv{0, 100000};
        double lastCpu = 0;
        while (streaming.load() || active.load() > 0) {
            libusb_handle_events_timeout_completed(ctx, &tv, nullptr);
            const double c = threadCpu();
            if (c - lastCpu > 0.05) { reapCpu.store(c); lastCpu = c; }
            if (stopping.load() && active.load() <= 0) break;
        }
        reapCpu.store(threadCpu());
    }
};

// ═══ statics ═══════════════════════════════════════════════════════════════════════════════════════════════════
std::vector<Rx888Source::Dev> Rx888Source::list() {
    libusb_context* ctx = nullptr;
    if (libusb_init(&ctx) != 0) return {};
    auto v = walk(ctx);
    libusb_exit(ctx);
    return v;
}
int Rx888Source::deviceCount() { return (int)list().size(); }
std::string Rx888Source::deviceName(int index) {
    const auto v = list();
    if (index < 0 || index >= (int)v.size()) return "";
    const auto& d = v[(size_t)index];
    if (d.boot) return "RX888 (firmware loads when this radio starts)";
    std::string n = d.product.find("888") != std::string::npos ? "RX888 MkII" : (d.product.empty() ? "RX888 / SDDC radio" : d.product);
    return d.serial.empty() ? n : n + " (" + d.serial + ")";
}
std::string Rx888Source::deviceSerial(int index) {
    const auto v = list();
    return (index >= 0 && index < (int)v.size()) ? v[(size_t)index].serial : "";
}

bool Rx888Source::fetchFirmware(std::string& err) {
    const std::string dir = rx888::firmwareCacheDir();
    mkdirs(dir);
    const std::string dest = dir + "/" + rx888::kFwFile, tmp = dest + ".part";
    ::unlink(tmp.c_str());
    RXLOG("fetching the RX888 firmware (%s) from %s", rx888::kFwVersion, rx888::kFwUrl);
    const int rc = runCurl(rx888::kFwUrl, tmp);
    if (rc != 0) { ::unlink(tmp.c_str()); err = rc < 0 ? "curl could not be run (is it installed?)" : "the firmware download failed (curl exit " + std::to_string(rc) + ")"; return false; }
    std::vector<uint8_t> b;
    if (!readFile(tmp, b, 4 * 1024 * 1024) || b.size() != rx888::kFwBytes || sha256Hex(b) != rx888::kFwSha256) {
        ::unlink(tmp.c_str());
        err = "the downloaded firmware is not the pinned image (size or sha256 differs) — not used";
        return false;
    }
    if (::rename(tmp.c_str(), dest.c_str()) != 0) { ::unlink(tmp.c_str()); err = "cannot write " + dest; return false; }
    RXLOG("firmware cached at %s (sha256 checked)", dest.c_str());
    return true;
}

bool Rx888Source::resolveFirmware(std::vector<uint8_t>& image, std::string& source, std::string& err) {
    // 1. the owner's folder — any *.img, the last by name
    const std::string od = rx888::ownerFirmwareDir();
    if (!od.empty()) if (DIR* d = ::opendir(od.c_str())) {
        std::vector<std::string> names;
        while (dirent* e = ::readdir(d)) {
            std::string n = e->d_name;
            if (n.size() > 4) { std::string ext = n.substr(n.size() - 4); for (auto& c : ext) c = (char)std::tolower((unsigned char)c); if (ext == ".img") names.push_back(n); }
        }
        ::closedir(d);
        std::sort(names.begin(), names.end());
        if (!names.empty()) {
            if (readFile(od + "/" + names.back(), image, 1024 * 1024)) {
                const auto im = fx3::parse(image.data(), image.size());
                if (im.ok) { source = "owner:" + names.back(); return true; }
                RXLOG("the owner's firmware %s/%s is not a usable FX3 image (%s) — using the pinned one", od.c_str(), names.back().c_str(), im.err.c_str());
            }
        }
    }
    // 2. the pinned image, cached — 3. fetched
    const std::string cached = rx888::firmwareCacheDir() + "/" + rx888::kFwFile;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (readFile(cached, image, 4 * 1024 * 1024) && image.size() == rx888::kFwBytes && sha256Hex(image) == rx888::kFwSha256) {
            source = "pinned"; return true;
        }
        if (attempt == 0) {
            ::unlink(cached.c_str());   // a damaged cache is replaced, never used
            std::string e;
            if (!fetchFirmware(e)) { err = e + ". Put an RX888 FX3 image in " + od + " to use your own."; return false; }
        }
    }
    err = "the firmware cache could not be read back";
    return false;
}

/* ★★ b101 THE FIRMWARE A PRIME LOADED, BY SERIAL — so open() still says "pinned" / "owner:…" for a board linkSpeedFor
 *  loaded a moment before (it would otherwise find it running and call it "resident"). */
static std::mutex g_primedMtx;
static std::vector<std::pair<std::string, std::string>> g_primed;   // (serial, source)
static void notePrimed(const std::string& serial, const std::string& src) {
    std::lock_guard<std::mutex> lk(g_primedMtx);
    for (auto& p : g_primed) if (p.first == serial) { p.second = src; return; }
    if (g_primed.size() < 16) g_primed.push_back({ serial, src });
}
static std::string takePrimed(const std::string& serial) {
    std::lock_guard<std::mutex> lk(g_primedMtx);
    for (size_t i = 0; i < g_primed.size(); ++i)
        if (g_primed[i].first == serial) { const std::string s = g_primed[i].second; g_primed.erase(g_primed.begin() + (long)i); return s; }
    return "";
}

bool Rx888Source::primeColdDevices(std::string& log, std::string& err) {
    libusb_context* ctx = nullptr;
    if (libusb_init(&ctx) != 0) { err = "libusb_init failed"; return false; }
    bool all = true;
    std::vector<uint8_t> image; std::string src;
    for (const auto& d : walk(ctx)) {
        if (!d.boot) continue;
        if (image.empty() && !resolveFirmware(image, src, err)) { all = false; break; }
        std::string e;
        Dev got;
        const auto before = firmwareBoards(ctx);
        if (!loadIntoBoot(ctx, d, image, e)) { all = false; err = e; log += "RX888 on bus " + std::to_string(d.bus) + ": " + e + "\n"; continue; }
        if (!waitForFirmware(ctx, d, before, got)) { all = false; err = "the RX888 did not come back after its firmware load"; log += err + "\n"; continue; }
        log += "RX888 on bus " + std::to_string(d.bus) + ": firmware (" + src + ") loaded, serial " + got.serial
             + ", " + rx888::linkSpeedName(got.speed) + "\n";
        notePrimed(got.serial, src);
    }
    libusb_exit(ctx);
    return all;
}

int Rx888Source::linkSpeedFor(const std::string& serial, int index) {
    auto find = [&](const std::vector<Dev>& v) -> const Dev* {
        if (!serial.empty()) { for (const auto& d : v) if (!d.boot && d.serial == serial) return &d; return nullptr; }
        if (index >= 0 && index < (int)v.size() && !v[(size_t)index].boot) return &v[(size_t)index];
        int fw = 0; const Dev* one = nullptr;
        for (const auto& d : v) if (!d.boot) { ++fw; one = &d; }
        return fw == 1 ? one : nullptr;   // ★ after a prime the order can change (the firmware is on another bus): the only one
    };
    auto v = list();
    if (const Dev* d = find(v)) return d->speed;
    bool anyBoot = false; for (const auto& d : v) anyBoot |= d.boot;
    if (!anyBoot) return 0;
    std::string log, err;
    primeColdDevices(log, err);
    if (!log.empty()) RXLOG("%s", log.c_str());
    v = list();
    if (const Dev* d = find(v)) return d->speed;
    return 0;
}

void Rx888Source::setStepNote(const std::string& n) { std::lock_guard<std::mutex> lk(noteMtx_); stepNote_ = n; }
std::string Rx888Source::stepNote() const { std::lock_guard<std::mutex> lk(noteMtx_); return stepNote_; }

bool Rx888Source::resetToBootloader(const std::string& serial, std::string& err) {
    libusb_context* ctx = nullptr;
    if (libusb_init(&ctx) != 0) { err = "libusb_init failed"; return false; }
    int done = 0;
    for (const auto& d : walk(ctx)) {
        if (d.boot || (!serial.empty() && d.serial != serial)) continue;
        libusb_device* dev = findDevice(ctx, d, false);
        if (!dev) continue;
        libusb_device_handle* h = nullptr;
        if (libusb_open(dev, &h) == 0) {
            uint8_t z[4] = {0};
            libusb_control_transfer(h, kOut, rx888::kStopFx3, 0, 0, z, 4, kCtlTimeoutMs);
            // ★ The reset's own transfer may report an error as the device leaves the bus — expected.
            libusb_control_transfer(h, kOut, rx888::kResetFx3, 0, 0, z, 4, kCtlTimeoutMs);
            libusb_close(h);
            done++;
            RXLOG("RX888 %s sent back to its ROM bootloader (the next program loads its own firmware)", d.serial.c_str());
        }
        libusb_unref_device(dev);
    }
    libusb_exit(ctx);
    if (!done) { err = serial.empty() ? "no RX888 with firmware on the bus" : "no RX888 " + serial + " with firmware on the bus"; return false; }
    return true;
}

// ═══ the instance ═══════════════════════════════════════════════════════════════════════════════════════════
Rx888Source::Rx888Source() {
    for (double r : rx888::adcRates()) rates_.push_back((uint32_t)(r / 2));
    for (const auto& g : rx888::gainLadder()) gainList_.push_back(g.tenthDb);
}
Rx888Source::~Rx888Source() { close(); }

uint32_t Rx888Source::nearestRate(double hz) const {
    const double adc = hz > 100e6 ? rx888::adcRateFromConfig(hz) : rx888::adcForOutput(hz);
    return (uint32_t)(adc / 2);
}

bool Rx888Source::openSerial(const std::string& serial, double adcHz, int gainTenthDb, std::string& err) {
    auto v = list();
    for (size_t i = 0; i < v.size(); ++i) if (!v[i].boot && v[i].serial == serial) return open((int)i, adcHz, gainTenthDb, err);
    // not on the bus with firmware — load any cold board, then look again
    std::string log;
    bool anyBoot = false; for (auto& d : v) anyBoot |= d.boot;
    if (anyBoot) { primeColdDevices(log, err); if (!log.empty()) RXLOG("%s", log.c_str()); }
    v = list();
    for (size_t i = 0; i < v.size(); ++i) if (!v[i].boot && v[i].serial == serial) return open((int)i, adcHz, gainTenthDb, err);
    err = "RX888 " + serial + " is not on the USB bus";
    return false;
}

bool Rx888Source::open(int index, double adcHz, int gainTenthDb, std::string& err) {
    close();
    impl_ = new Impl();
    Impl& I = *impl_;
    I.opt = opt_;
    if (libusb_init(&I.ctx) != 0) { err = "libusb_init failed"; close(); return false; }
    auto v = walk(I.ctx);
    if (index < 0 || index >= (int)v.size()) { err = "no RX888 at index " + std::to_string(index); close(); return false; }
    Dev dev = v[(size_t)index];
    fwSource_ = "resident";
    if (!dev.boot && !dev.serial.empty()) { const std::string ps = takePrimed(dev.serial); if (!ps.empty()) fwSource_ = ps; }
    if (dev.boot) {
        std::vector<uint8_t> image; std::string src;
        if (!resolveFirmware(image, src, err)) { close(); return false; }
        const auto before = firmwareBoards(I.ctx);
        if (!loadIntoBoot(I.ctx, dev, image, err)) { close(); return false; }
        Dev got;
        if (!waitForFirmware(I.ctx, dev, before, got)) { err = "the RX888 did not come back within 10 s of its firmware load"; close(); return false; }
        dev = got; fwSource_ = src;
    }
    libusb_device* d = findDevice(I.ctx, dev, false);
    if (!d) { err = "the RX888 went away"; close(); return false; }
    /* ★★★ b101 THE USB LINK, BEFORE ANYTHING IS CLAIMED (vibe_rx888_caps.h linkVerdict). The firmware device's speed —
     *  never the bootloader's, which is always USB 2 even on a USB 3 port. On USB 2 the 130 MB/s stream cannot fit and
     *  the drop counters would climb from the first second; the owner gets one sentence on the Setup page instead. */
    linkSpeed_ = libusb_get_device_speed(d);
    {
        /* ★★★ b101 …AND ON A SLOW LINK, THE REDUCED RATES (Stuart 12-05). USB 2 now opens at rx888::reducedAdcRates();
         *  only USB 1.1 is refused. A rate the link cannot carry is refused in words — main.cpp / the Mac's Simple mode
         *  choose the rate from the same plan before the open, so this is only met when the radio moved ports between
         *  the two (the next start re-plans). */
        const auto lv = rx888::linkVerdict(linkSpeed_);
        if (!lv.ok) { libusb_unref_device(d); err = lv.message; RXLOG("%s", err.c_str()); close(); return false; }
        if (!lv.checked) RXLOG("libusb does not report this RX888's link speed — not checked (watch usbDrops)");
        const auto lp = rx888::linkPlan(linkSpeed_);
        offeredAdc_ = lp.rates; linkLimited_ = lp.limited;
        bool offered = false; for (double r : offeredAdc_) offered |= rx888::near1(r, adcHz);
        if (!offered) {
            libusb_unref_device(d);
            err = std::string("This RX888 is now connected at ") + rx888::linkSpeedName(linkSpeed_) + ", which cannot carry "
                + usblink::msps(adcHz) + " MS/s - VibeServer restarts it at a rate that fits.";
            RXLOG("%s", err.c_str()); close(); return false;
        }
        if (linkLimited_) RXLOG("%s", rx888::usbRateNote(linkSpeed_, adcHz).c_str());
        else if (rx888::isReducedRate(adcHz)) RXLOG("%s", rx888::reducedRateNote(adcHz).c_str());
    }
    const int o = libusb_open(d, &I.h);
    libusb_unref_device(d);
#if defined(__APPLE__)
    const char* accessHint = " (macOS refused the USB device — is another program holding it?)";
#else
    const char* accessHint = " (USB permissions — the udev rule, or the container's /dev/bus/usb)";
#endif
    if (o != 0) { err = std::string("cannot open the RX888: ") + libusb_error_name(o) + (o == LIBUSB_ERROR_ACCESS ? accessHint : ""); close(); return false; }
#if !defined(__APPLE__)
    /* ★ Linux only. macOS binds no kernel driver to the FX3's vendor-class interface, and libusb's darwin "detach" is a
     *   capture re-enumeration that needs root or an entitlement — asking for it could only do harm there. */
    libusb_set_auto_detach_kernel_driver(I.h, 1);
#endif
    const int c = libusb_claim_interface(I.h, rx888::kIface);
    if (c != 0) { err = std::string("the RX888 is in use by another program (") + libusb_error_name(c) + ") — is UberSDR's radiod still running?"; close(); return false; }
    I.claimed = true;
    serial_ = dev.serial;

    // ── who is it, and what firmware ──
    uint8_t t[4] = {0};
    if (I.ctlIn(rx888::kTestFx3, 0, 0, t, 4) != 4) { err = "the RX888's firmware does not answer TESTFX3 — power-cycle it"; close(); return false; }
    hwModel_ = t[0]; fwMajor_ = t[1]; fwMinor_ = t[2];
    if (hwModel_ != rx888::kModelRx888r2) {
        err = "this SDDC radio reports hardware model 0x" + std::to_string(hwModel_) + "; only the RX888 MkII (0x04) is supported";
        close(); return false;
    }
    I.ctl32(rx888::kStopFx3, 0);   // a stream left running by the last program
    adcHz_ = rx888::isAdcRate(adcHz) ? adcHz : rx888::kRateDefault;
    rates_.clear(); for (double r : offeredAdc_) rates_.push_back((uint32_t)(r / 2));   // ★ b101 this link's (complex)

    // ── front end ──
    if (!I.applyGpio()) RXLOG("GPIO write refused");
    std::string why;
    double out = 0;
    Rx888Options o2; { std::lock_guard<std::mutex> lk(I.optMtx); o2 = I.opt; }
    if (I.clockByHost(adcHz_, o2.ppm, out, why)) { clockHz_ = out; clockByHost_ = true; }
    else {
        const uint32_t hz = (uint32_t)std::llround(adcHz_ * (1.0 + o2.ppm * 1e-6));
        if (!I.ctl32(rx888::kStartAdc, hz)) { err = "the ADC clock could not be set: " + why; close(); return false; }
        clockHz_ = hz; clockByHost_ = false;
    }
    I.ladder = rx888::gainLadder();
    agcOn_ = gainTenthDb < 0;
    const int s0 = agcOn_ ? rx888::autoStartStep(I.ladder) : rx888::nearestStep(I.ladder, gainTenthDb);
    I.agcTarget.store(rx888::Agc::clampTarget(o2.agcTargetDbfs));
    { std::lock_guard<std::mutex> lk(I.agcMtx); I.agc.reset(s0, I.ladderTenths()); I.agc.setTarget(I.agcTarget.load()); }
    if (!I.applyStep(s0)) RXLOG("ATT/VGA write refused — the firmware may not know SETARGFX3 ids 10/11");

    // ── transfers (allocated once; ≤ 16 MB submitted) ──
    I.inflightWanted = rx888::xfersInFlight(adcHz_);
    const int total = I.inflightWanted + rx888::xfersSpare(adcHz_);   // ★★ b101 ~130 ms of converter slack
    I.xs.resize((size_t)total);
    for (auto& x : I.xs) {
        x.t = libusb_alloc_transfer(0);
        x.buf = (uint8_t*)std::malloc(rx888::kXferBytes);
        if (!x.t || !x.buf) { err = "out of memory for the USB buffers"; close(); return false; }
        libusb_fill_bulk_transfer(x.t, I.h, rx888::kEpIn, x.buf, rx888::kXferBytes, &Impl::onXfer, &I, 0);
    }
    open_ = true;
    RXLOG("RX888 %s open: hw 0x%02x, firmware %d.%d (%s), %s, %d × 512 KB in flight, ADC %.1f MS/s (%s %.3f Hz), gain %s",
          serial_.c_str(), hwModel_, fwMajor_, fwMinor_, fwSource_.c_str(), rx888::linkSpeedName(linkSpeed_),
          I.inflightWanted, adcHz_ / 1e6,
          clockByHost_ ? "Si5351 by host" : "STARTADC", clockHz_, agcOn_ ? "AUTO" : std::to_string(gainTenthDb / 10.0).c_str());
    return true;
}

bool Rx888Source::start(std::string& err) {
    if (!open_ || !impl_) { err = "not open"; return false; }
    Impl& I = *impl_;
    if (I.streaming.load()) return true;
    I.stopping = false; I.gone = false;
    {
        std::lock_guard<std::mutex> lk(I.qm);
        I.q.reset((int)I.xs.size(), I.inflightWanted);
        I.pendingLoss = {}; for (auto& x : I.xs) { x.loss = {}; x.seq = 0; }   // ★★ b101 no hole carried across a restart
        I.goodSeq = 0;
    }
    I.hookAfterSeq.store(0);
    { std::lock_guard<std::mutex> lk(I.gm); I.gainWant = -1; I.ownerWant = -1; I.gainRun = true; }
    I.errsSinceGood = 0; I.errBytesSinceGood = 0; I.usbClock.reset(); I.convHole = {}; I.adcHz = adcHz_;
    I.streaming = true;
    I.lastRx = nowSec();
    // the converter
    I.conv = std::thread([this] {
        Impl& J = *impl_;
        /* ★★ b101 THE IQ RUNG, not the audio chain's (2026-12-04). This thread is half of the IQ input — what it fails to
         *  take in time is DROPPED, for every listener and decoder at once — yet it sat at -19, level with every
         *  listener's thread, the DSP and the encoders it feeds; two listeners joining (their threads and channels set up
         *  at -19) cost a 4 ms hole. vibeIqThread = -20 (falling back to -19), as the USRP's hand-off thread and every
         *  other radio's USB thread already are: Network > Audio > Spectrum > Decoders, with the radio input above. */
        vibeIqThread("vibe-rx888");
        const bool wgJoined = vibeJoinIqWorkgroup();   // ★★★ 12-10 master of the IQ work interval: one cycle a USB buffer
        RXLOG("RX888 converter: IQ work group %s", wgJoined ? "joined (real-time on the P-cores)" : "not in use");
        VibeIqInterval wgCycle;
        rx888dsp::RealToComplex r2c;
        /* ★★ rx888-multicore: every core but this one's (≤ 7) takes slices of each buffer — the output is bit-identical to
         *  the single thread (test-rx888). One core, or VIBE_RX888_WORKERS=0, keeps the single-thread path. */
        ConvWorkerClocks wclk;
        /* ★ gpu-front-proto (Mac server, VIBE_GPU_FRONT=1): the half-band on the GPU — and then NO slice workers, so the
         *  cores they ran on can idle. A GPU failure brings the workers back (below) and the CPU converter takes over. */
#if defined(VIBE_GPU_FRONT_BUILD)
        std::unique_ptr<vibedsp::gpufront::R2C> gpuR2c;
        if (vibedsp::gpufront::enabled()) gpuR2c = vibedsp::gpufront::makeR2C();
        if (gpuR2c) RXLOG("RX888 converter: half-band on the GPU (VIBE_GPU_FRONT=1), no CPU slice workers");
        int nWorkers = gpuR2c ? 0 : rx888dsp::defaultWorkers();
#else
        const int nWorkers = rx888dsp::defaultWorkers();
#endif
        r2c.setThreads(nWorkers, &convWorkerInit, &wclk);
        RXLOG("RX888 converter: %s, %d worker thread%s beside it", rx888dsp::simdName(r2c.simd()), nWorkers, nWorkers == 1 ? "" : "s");
        std::vector<float> out((size_t)rx888::kXferBytes / 2 + 64);
        rx888dsp::Stats win;
        double winStart = nowSec(), lastCpu = 0;
        const double winSamples = adcHz_ * 0.1;
        for (;;) {
            int idx = -1;
            {
                std::unique_lock<std::mutex> lk(J.qm);
                J.qcv.wait_for(lk, std::chrono::milliseconds(200), [&] { return !J.q.ready.empty() || !J.streaming.load(); });
                if (!J.streaming.load() && J.q.ready.empty()) break;
                if (J.q.ready.empty()) continue;
                idx = J.q.take();
                // ★★ b101 the hole before this buffer goes with it to the sink (takeHole); a paused one's waits for the next
                const Impl::LossBefore& lb = J.xs[(size_t)idx].loss;
                if (lb.adc || lb.conv || lb.usb || lb.unsized) {
                    J.convHole.samples += lb.adc / 2;   // complex out = ADC samples / 2 (RealToComplex)
                    J.convHole.convDrops += lb.conv; J.convHole.usbErrs += lb.usb;
                    J.convHole.measured |= lb.measured; J.convHole.unsized |= lb.unsized;
                    J.xs[(size_t)idx].loss = {};
                }
            }
            const auto& x = J.xs[(size_t)idx];
            const int nS = x.bytes / 2;
            /* ★ gpu-front-proto: NO deadline cycle while the half-band is on the GPU. The cycle would include the wait for
             *  the GPU, so macOS saw a "slow" cycle and drove the P-cores to full clock (Stuart 12-10 03:12: 3.0 GHz, 3.9 W,
             *  76 °C — worse than the CPU path). The GPU does the work; there is nothing for a higher CPU clock to speed up. */
#if defined(VIBE_GPU_FRONT_BUILD)
            if (wgJoined && !gpuR2c) wgCycle.start((double)nS / adcHz_);
#else
            if (wgJoined) wgCycle.start((double)nS / adcHz_);   // ★★★ 12-10 the deadline = the time this buffer covers
#endif
            bool rnd; { std::lock_guard<std::mutex> lk(J.optMtx); rnd = J.opt.randomiser; }
            r2c.setRandomiser(rnd);
            int nOut = 0;
            const float* outP = out.data();
#if defined(VIBE_GPU_FRONT_BUILD)
            if (gpuR2c && !J.paused.load(std::memory_order_relaxed)) {
                const float* g = nullptr;
                const int r = gpuR2c->process((const int16_t*)x.buf, nS, rnd, &g, win);
                if (r >= 0) { nOut = r; outP = g; }
                else {   // ★ the GPU failed (logged once): the CPU converter, with its workers, from here on
                    gpuR2c.reset();
                    nWorkers = rx888dsp::defaultWorkers();
                    r2c.setThreads(nWorkers, &convWorkerInit, &wclk);
                    RXLOG("RX888 converter: back on the CPU (%d worker thread%s)", nWorkers, nWorkers == 1 ? "" : "s");
                    nOut = r2c.process((const int16_t*)x.buf, nS, out.data(), win);
                }
            } else
#endif
            if (!J.paused.load(std::memory_order_relaxed)) nOut = r2c.process((const int16_t*)x.buf, nS, out.data(), win);
            J.samples.fetch_add((uint64_t)nS, std::memory_order_relaxed);
            const uint64_t seq = x.seq;
            { std::lock_guard<std::mutex> lk(J.qm); J.q.pushFree(idx); }
            /* ★★ b101 a gain write has landed in this buffer or before it: tell the step finder NOW, before the sink hands
             *  it downstream (the worker recorded the last transfer completed before its write). */
            {
                uint64_t h = J.hookAfterSeq.load(std::memory_order_acquire);
                if (h && seq > h && J.hookAfterSeq.compare_exchange_strong(h, 0) && gainHook_) gainHook_();
            }
            if (nOut > 0 && sink_) sink_(outP, nOut);
            wgCycle.finish();
            // ── the gain loop (RMS-steered, over-range budget — vibe_rx888_caps.h Agc), every ~100 ms of samples ──
            if ((double)win.samples >= winSamples) {
                J.clips.fetch_add(win.clips, std::memory_order_relaxed);
                J.peakDb.store(win.peakDbfs(), std::memory_order_relaxed);
                rx888::AgcWindow aw; aw.clips = win.clips; aw.samples = win.samples;
                aw.rmsDbfs = win.rmsDbfs(); aw.peakDbfs = win.peakDbfs();
                int move = -1;
                {
                    std::lock_guard<std::mutex> lk(J.agcMtx);
                    const double tn = nowSec();
                    const int before = J.step.load();
                    if (agcOn_) {
                        J.agc.setTarget(J.agcTarget.load(std::memory_order_relaxed));
                        const int s = J.agc.update(tn, aw);
                        if (s != before) move = s;
                    } else {
                        J.agc.observe(tn, aw);
                    }
                    const double g = J.ladder.empty() ? 0.0 : J.ladder[(size_t)std::max(0, std::min((int)J.ladder.size() - 1, before))].tenthDb / 10.0;
                    J.hist.add(epochSec(), g, aw);
                }
                if (move >= 0) J.postStep(move);   // ★★ b101 written by the gain worker, never on this thread
                win.reset();
                (void)winStart; winStart = nowSec();
            }
            const double c = threadCpu();
            if (c - lastCpu > 0.05) { J.convCpu.store(c + wclk.sum(nWorkers)); lastCpu = c; }
        }
        J.convCpu.store(threadCpu() + wclk.sum(nWorkers));
    });
    // submit, then the reaper, then start the FX3 (the ADC clock is already running)
    int ok = 0;
    for (int i = 0; i < I.inflightWanted; ++i) {
        if (libusb_submit_transfer(I.xs[(size_t)i].t) == 0) { I.active.fetch_add(1); ok++; }
        else { std::lock_guard<std::mutex> lk(I.qm); I.q.pushFree(i); }
    }
    I.reaper = std::thread([this] { impl_->reaperLoop(); });
    I.gainThr = std::thread([this] {
        Impl& J = *impl_;
        vibeThreadName("vibe-rx888-gain");   // ★ asleep but for a gain write (~10/s at most); not real-time work
        for (;;) {
            int s = -1; bool owner = false;
            {
                std::unique_lock<std::mutex> lk(J.gm);
                J.gcv.wait(lk, [&] { return J.gainWant >= 0 || J.ownerWant >= 0 || !J.gainRun; });
                if (!J.gainRun) break;
                // ★ b101 the owner's step first (posting it cleared any loop step waiting); the loop's otherwise
                if (J.ownerWant >= 0) { s = std::exchange(J.ownerWant, -1); owner = true; }
                else s = std::exchange(J.gainWant, -1);
            }
            std::lock_guard<std::mutex> sl(J.stepMtx);
            // ★ b101 the readout goes back to `step` once the owner's step IS `step` — unless a newer one was posted meanwhile
            auto ownerDone = [&] { if (owner) { int mine = s; J.ownerStep.compare_exchange_strong(mine, -1); } };
            if (s == J.step.load()) { ownerDone(); continue; }
            // ★ the owner may have taken the gain over since the loop asked (setGainTenthDb clears agcOn_ first)
            if (!owner && !agcOn_.load()) continue;
            uint64_t before; { std::lock_guard<std::mutex> lk(J.qm); before = J.goodSeq; }
            J.applyStep(s);
            ownerDone();
            // ★ the EARLIEST pending landing wins: a second write before the first has reached the converter is inside
            //   the step finder's 0.3 s window that the first one opens
            uint64_t none = 0;
            J.hookAfterSeq.compare_exchange_strong(none, std::max<uint64_t>(before, 1));
        }
    });
    if (ok == 0) { err = rx888::kHostUsbfsCap ? "no USB transfer could be submitted (usbfs_memory_mb too small?)"
                                              : "no USB transfer could be submitted to the RX888"; stop(); return false; }
    if (ok < I.inflightWanted) RXLOG("only %d of %d USB transfers could be submitted — usbfs_memory_mb?", ok, I.inflightWanted);
    uint8_t z[4] = {0};
    if (!I.ctlOut(rx888::kStartFx3, 0, 0, z, 4) && !I.ctlOut(rx888::kStartFx3, 0, 0, nullptr, 0)) {
        err = "the RX888 refused STARTFX3"; stop(); return false;
    }
    return true;
}

void Rx888Source::stop() {
    if (!impl_) return;
    Impl& I = *impl_;
    if (!I.streaming.load() && !I.reaper.joinable() && !I.conv.joinable() && !I.gainThr.joinable()) return;
    // ★★ b101 a LOOP step not yet written is dropped; an owner's is written below, in line, so the radio is where the owner
    //    put it however soon after the move the stream stops (a reopen re-applies `step`, which must be the owner's)
    int ownerLeft = -1;
    { std::lock_guard<std::mutex> lk(I.gm); I.gainRun = false; I.gainWant = -1; ownerLeft = std::exchange(I.ownerWant, -1); }
    I.gcv.notify_all();
    if (I.gainThr.joinable()) I.gainThr.join();
    if (ownerLeft >= 0 && I.h) { std::lock_guard<std::mutex> sl(I.stepMtx); I.applyStep(ownerLeft); }
    I.ownerStep.store(-1);
    if (I.h) I.ctl32(rx888::kStopFx3, 0);
    I.stopping = true;
    for (auto& x : I.xs) if (x.t) libusb_cancel_transfer(x.t);
    const double until = nowSec() + 2.0;
    while (I.active.load() > 0 && nowSec() < until) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    I.streaming = false;
    I.qcv.notify_all();
    if (I.reaper.joinable()) I.reaper.join();
    if (I.conv.joinable()) I.conv.join();
    if (I.active.load() > 0) RXLOG("%d USB transfers did not come back on stop", I.active.load());
}

void Rx888Source::close() {
    if (!impl_) { open_ = false; return; }
    stop();
    Impl& I = *impl_;
    // ★ Freed only when none is still in the kernel (a transfer that never came back is leaked, not freed under it).
    if (I.active.load() <= 0)
        for (auto& x : I.xs) { if (x.t) libusb_free_transfer(x.t); std::free(x.buf); x.t = nullptr; x.buf = nullptr; }
    if (I.h) { if (I.claimed) libusb_release_interface(I.h, rx888::kIface); libusb_close(I.h); I.h = nullptr; }
    if (I.ctx) libusb_exit(I.ctx);
    delete impl_; impl_ = nullptr;
    open_ = false;
}

bool Rx888Source::setSampleRate(double hz) {
    if (!open_ || !impl_) return false;
    const double adc = hz > 100e6 ? rx888::adcRateFromConfig(hz) : rx888::adcForOutput(hz);
    if (adc == adcHz_) return true;
    const bool was = impl_->streaming.load();
    stop();
    for (auto& x : impl_->xs) { if (x.t) libusb_free_transfer(x.t); std::free(x.buf); }
    impl_->xs.clear();
    adcHz_ = adc;
    std::string why; double out = 0;
    Rx888Options o; { std::lock_guard<std::mutex> lk(impl_->optMtx); o = impl_->opt; }
    if (impl_->clockByHost(adcHz_, o.ppm, out, why)) { clockHz_ = out; clockByHost_ = true; }
    else { const uint32_t hz = (uint32_t)std::llround(adcHz_ * (1.0 + o.ppm * 1e-6)); impl_->ctl32(rx888::kStartAdc, hz); clockHz_ = hz; clockByHost_ = false; }
    impl_->inflightWanted = rx888::xfersInFlight(adcHz_);
    impl_->xs.resize((size_t)(impl_->inflightWanted + rx888::xfersSpare(adcHz_)));
    for (auto& x : impl_->xs) {
        x.t = libusb_alloc_transfer(0); x.buf = (uint8_t*)std::malloc(rx888::kXferBytes);
        libusb_fill_bulk_transfer(x.t, impl_->h, rx888::kEpIn, x.buf, rx888::kXferBytes, &Impl::onXfer, impl_, 0);
    }
    std::string e;
    return !was || start(e);
}

void Rx888Source::setGainTenthDb(int tenthDb) {
    if (!impl_) { agcOn_ = tenthDb < 0; return; }
    if (tenthDb < 0) {
        std::lock_guard<std::mutex> lk(impl_->agcMtx);
        impl_->agc.reset(impl_->step.load(), impl_->ladderTenths()); impl_->agc.setTarget(impl_->agcTarget.load());
        agcOn_ = true;
        return;
    }
    agcOn_ = false;
    impl_->cancelPostedStep();   // ★★ b101 a loop step still waiting for the gain worker is not written over the owner's
    if (!open_) return;
    const int want = rx888::nearestStep(impl_->ladder, tenthDb);
    // ★★★ b101 streaming: the gain worker writes it (never this thread — the shim's, holding modeMtx); otherwise in line
    if (impl_->postOwnerStep(want)) return;
    std::lock_guard<std::mutex> sl(impl_->stepMtx); impl_->applyStep(want);
}
int Rx888Source::gainTenthDb() const {
    if (!impl_ || impl_->ladder.empty()) return 0;
    const int o = impl_->ownerStep.load();   // ★ b101 the owner's step, before the worker has written it
    return impl_->ladder[(size_t)std::max(0, std::min((int)impl_->ladder.size() - 1, o >= 0 ? o : impl_->step.load()))].tenthDb;
}

void Rx888Source::setOptions(const Rx888Options& o) {
    const Rx888Options old = opt_;
    opt_ = o;
    if (!impl_) return;
    { std::lock_guard<std::mutex> lk(impl_->optMtx); impl_->opt = o; }
    impl_->agcTarget.store(rx888::Agc::clampTarget(o.agcTargetDbfs));   // ★ b101 the loop picks it up at its next window
    if (o.agcTargetDbfs != old.agcTargetDbfs) RXLOG("VibeAGC target %d dBFS RMS", rx888::Agc::clampTarget(o.agcTargetDbfs));
    if (!open_) return;
    if (old.randomiser != o.randomiser || old.dither != o.dither || old.biasHf != o.biasHf) impl_->applyGpio();
    if (old.ppm != o.ppm && clockByHost_) {
        std::string why; double out = 0;
        if (impl_->clockByHost(adcHz_, o.ppm, out, why)) clockHz_ = out;
        else RXLOG("ppm change not applied: %s", why.c_str());
    } else if (old.ppm != o.ppm) {   // ★ the firmware's clock: ask it for the corrected frequency (whole Hz = 0.015 ppm)
        const uint32_t hz = (uint32_t)std::llround(adcHz_ * (1.0 + o.ppm * 1e-6));
        if (impl_->ctl32(rx888::kStartAdc, hz)) clockHz_ = hz; else RXLOG("ppm change not applied: STARTADC refused");
    }
}
Rx888Options Rx888Source::options() const { return opt_; }
void Rx888Source::fillCaps(rx888::CapsView& c) const {
    c.adcRate = adcHz_;
    const auto o = options();
    c.randomiser = o.randomiser; c.dither = o.dither; c.biasHf = o.biasHf; c.ppm = o.ppm;
    c.fwMajor = fwMajor_; c.fwMinor = fwMinor_; c.hwModel = hwModel_; c.fwSource = fwSource_;
    c.agc = agcOn_; c.clockOutHz = clockHz_; c.linkSpeed = linkSpeed_;
    c.offeredAdc = offeredAdc_; c.linkLimited = linkLimited_;
    if (linkLimited_ && open_) c.rateNote = rx888::usbRateNote(linkSpeed_, adcHz_);
    else if (open_) c.rateNote = rx888::reducedRateNote(adcHz_);   // ★ b101 a CPU-saver rate chosen on USB 3 (empty at a full rate)
    c.stepNote = stepNote();
    c.agcTarget = rx888::Agc::clampTarget(o.agcTargetDbfs);
    if (impl_) {
        {
            std::lock_guard<std::mutex> lk(impl_->agcMtx);
            const double tn = nowSec();
            c.rmsDbfs = impl_->agc.rmsDbfs(); c.ovrPerSec = impl_->agc.overRangePerSec(tn);
            c.clipWinPerMin = impl_->agc.clipWindowsPerMin(tn); c.stableS = impl_->agc.stableFor(tn);
        }
        c.clips = impl_->clips.load(); c.peakDbfs = impl_->peakDb.load();
        c.usbDrops = impl_->usbErr.load(); c.convDrops = impl_->drops.load();
        if (!impl_->ladder.empty()) {
            const auto& g = impl_->ladder[(size_t)std::max(0, std::min((int)impl_->ladder.size() - 1, impl_->step.load()))];
            c.attCode = g.attCode; c.vgaCode = g.vgaCode;
        }
    }
}

Rx888Source::Hole Rx888Source::takeHole() {
    if (!impl_) return {};
    return std::exchange(impl_->convHole, Hole{});
}
uint64_t Rx888Source::takeOverflows() {
    if (!impl_) return 0;
    const uint64_t d = impl_->drops.load() + impl_->usbErr.load();
    const uint64_t prev = impl_->dropsTaken.exchange(d);
    return d - prev;
}
uint64_t Rx888Source::samplesIn() const { return impl_ ? impl_->samples.load() : 0; }
uint64_t Rx888Source::clipsTotal() const { return impl_ ? impl_->clips.load() : 0; }
bool Rx888Source::atLeastGain() const { return impl_ && impl_->step.load() <= 0; }
double Rx888Source::peakDbfs() const { return impl_ ? impl_->peakDb.load() : -200; }
bool Rx888Source::overBudgetWithin(double s) const {
    if (!impl_) return false;
    std::lock_guard<std::mutex> lk(impl_->agcMtx);
    return impl_->agc.overBudgetWithin(nowSec(), s);
}
std::string Rx888Source::historyJson() const {
    if (!impl_) return "{\"min\":[],\"hour\":[]}";
    std::lock_guard<std::mutex> lk(impl_->agcMtx);
    return impl_->hist.json();
}
uint64_t Rx888Source::usbErrors() const { return impl_ ? impl_->usbErr.load() : 0; }
double Rx888Source::secondsSinceLastRx() const { return impl_ && impl_->streaming.load() ? nowSec() - impl_->lastRx.load() : 1e9; }
double Rx888Source::converterCpuSeconds() const { return impl_ ? impl_->convCpu.load() : 0; }
double Rx888Source::reaperCpuSeconds() const { return impl_ ? impl_->reapCpu.load() : 0; }
void Rx888Source::setPaused(bool p) { if (impl_) impl_->paused.store(p); }
std::string Rx888Source::firmwareStatsHex() {
    if (!impl_ || !impl_->h) return "";
    uint8_t b[64] = {0};
    const int n = impl_->ctlIn(rx888::kGetStats, 0, 0, b, sizeof b);
    return n > 0 ? hexOf(b, (size_t)n) : std::string();
}

}  // namespace vibe

#endif  // VIBE_HAVE_RX888
