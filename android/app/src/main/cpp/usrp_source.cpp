// Ettus USRP B2xx capture source — EXPERIMENTAL, desktop VibeServer only (Linux amd64/arm64, macOS). See usrp_source.h.
// ★ Compiled ONLY when VIBE_HAVE_USRP (vibeserver/CMakeLists.txt); every other build uses the header's inline stub.
// ★ Clean-room: written from UHD's published API (uhd::usrp::multi_usrp, uhd::rx_streamer, uhd::device::find) and
//   libusb's; UHD is used as a library, nothing is copied from any SDR application.
#include <functional>
#include "usrp_source.h"

#if defined(VIBE_HAVE_USRP)
#include "vibe_usrp_caps.h"
#include "vibe_usrp_images.h"   // ★ 12-18 kindOfFile, for READ THIS BOARD
#include "vibe_thread.h"
#include "vibe_iq_slot_ring.h"
#include "vibe_gain_worker.h"   // ★★★ b101 the gain written off the caller (setGainTenthDb)

#include <uhd/device.hpp>
#include <uhd/exception.hpp>
#include <uhd/property_tree.hpp>
#include <uhd/stream.hpp>
#include <uhd/types/tune_request.hpp>
#include <uhd/usrp/multi_usrp.hpp>
#include <uhd/utils/log.hpp>
#include <uhd/utils/log_add.hpp>

#include <libusb.h>
#if defined(__APPLE__)
#include <libproc.h>
#include <mach/mach.h>
#include <mach/thread_policy.h>
#include <mach/mach_time.h>
#include <unistd.h>
#elif defined(__linux__)
#include <dirent.h>
#include <sys/resource.h>
#endif
#include <cerrno>
#include <vector>
#include <string>

#include <algorithm>
#include <cmath>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include "vibe_usrp_vibeagc.h"   // ★★★ 12-19 VibeAGC for the USRP — AUTO is our loop, not the AD9361's AGC
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(VIBE_GPU_FRONT_BUILD)
#include "vibedsp/gpu_front.h"
#endif
#if defined(__APPLE__)
#  include <mach-o/dyld.h>
#  include <climits>
#endif

#ifndef VIBE_UHD_IMAGES_DIR
#  define VIBE_UHD_IMAGES_DIR "/usr/share/vibeserver/uhd-images"
#endif

namespace vibe {
namespace {

double nowSecsMono() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

/* ★★ THE DESCRIPTOR WALK — our own, not uhd::device::find(). find() LOADS FIRMWARE into every B2xx it meets, claims
 *    interface 0 to do it and then waits for the radio to re-enumerate: seconds, and a USB reset under any process
 *    holding one. detectRadios() runs on every setup-page refresh, so it must be the same cheap, claim-free walk the
 *    other drivers' presence code uses (radios.cpp usbBusCounts). Only open() calls find(). */
struct Found { uint8_t bus = 0, addr = 0; uint16_t vid = 0, pid = 0; std::string serial; int speed = 0; };
/* ★★★ 12-18 the firmware-load lock (see walkReal): its path, and whether THIS thread holds it — a listing that opens a
 *  B2xx to read its serial while another process is downloading firmware into it can break the download, so a listing
 *  reads no B2xx serial while somebody else holds the lock. */
static const char* fwLockPath() {
#if defined(__APPLE__)
    return "/tmp/vibeserver-usrp-fw.lock";
#else
    return "/dev/shm/vibeserver-usrp-fw.lock";
#endif
}
static thread_local bool t_fwLockHeld = false;
static bool fwLoadInProgressElsewhere() {
    if (t_fwLockHeld) return false;
    const int fd = ::open(fwLockPath(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const bool busy = ::flock(fd, LOCK_SH | LOCK_NB) != 0;
    if (!busy) ::flock(fd, LOCK_UN);
    ::close(fd);
    return busy;
}
std::vector<Found> walk(bool readSerials) {
    std::vector<Found> out;
    libusb_context* ctx = nullptr;
    if (libusb_init(&ctx) != 0) return out;
    libusb_device** list = nullptr;
    const ssize_t n = libusb_get_device_list(ctx, &list);
    for (ssize_t i = 0; i < n; i++) {
        libusb_device_descriptor d{};
        if (libusb_get_device_descriptor(list[i], &d) != 0) continue;
        if (!usrpcaps::nameForUsbId(d.idVendor, d.idProduct)) continue;
        Found f;
        f.bus = libusb_get_bus_number(list[i]); f.addr = libusb_get_device_address(list[i]);
        f.vid = d.idVendor; f.pid = d.idProduct;
        const int sp = libusb_get_device_speed(list[i]);
        f.speed = sp >= LIBUSB_SPEED_SUPER ? 3 : sp == LIBUSB_SPEED_HIGH ? 2 : sp > 0 ? 1 : 0;
        /* ★ The serial is a string descriptor, which needs an OPEN (never a claim). An open fails on a radio another
         *   program holds on some systems — then the serial is "" and sdr_presence.h's bus count still sees it. */
        if (readSerials && d.iSerialNumber && !(d.idVendor == 0x2500 && fwLoadInProgressElsewhere())) {
            libusb_device_handle* h = nullptr;
            if (libusb_open(list[i], &h) == 0 && h) {
                unsigned char buf[128] = {0};
                const int k = libusb_get_string_descriptor_ascii(h, d.iSerialNumber, buf, sizeof buf - 1);
                if (k > 0) f.serial = usrpcaps::cleanSerial(std::string((const char*)buf, (size_t)k));   // ★ "31A0B7C ?" → "31A0B7C"
                libusb_close(h);
            }
        }
        out.push_back(f);
    }
    if (n >= 0) libusb_free_device_list(list, 1);
    libusb_exit(ctx);
    // ★ A stable order (bus, address) so "the second USRP" means the same radio on two calls a second apart.
    std::sort(out.begin(), out.end(), [](const Found& a, const Found& b) {
        return a.bus != b.bus ? a.bus < b.bus : a.addr < b.addr; });
    return out;
}

/** ★★★ V12 A B2xx THAT IS ON THE BUS BUT WILL NOT ANSWER (2026-11-17, a tester's B210 clone on beta80): our walk saw
 *  it (2500:0020 — firmware already loaded), nobody held it (OpenWebRX+ was not running), and UHD's find came back
 *  empty for 90 minutes and across a warm reboot, which keeps the board powered and its firmware in the FX3. UHD answers
 *  "nothing found" both when another program has the radio and when the FX3 is running firmware it cannot talk to
 *  (another UHD's, or one that has wedged) — so we were telling the owner to stop a program that was not there.
 *  What this does, in that order and never more:
 *    · open + CLAIM interface 0. BUSY = another program really has it → leave it alone (never reset a radio somebody
 *      is using: that would pull it out from under OpenWebRX+). ACCESS = we are not allowed to open it (udev rule).
 *    · claimed = nobody holds it → the FX3's own reset request (UHD's B200_VREQ_FX3_RESET, 0x99, vendor OUT, 4 zero
 *      bytes — what b2xx_fx3_utils --reset-device sends). The FX3 drops back to its Cypress bootloader (04b4:00f3) and
 *      re-enumerates; UHD's find then loads OUR firmware from the hint, as on a cold plug. */
enum class Fx3Rescue { Reset, Busy, NoAccess, Gone, Failed };
Fx3Rescue rescueFx3(const Found& f, std::string& why) {
    libusb_context* ctx = nullptr;
    if (libusb_init(&ctx) != 0) { why = "libusb would not start"; return Fx3Rescue::Failed; }
    libusb_device** list = nullptr;
    const ssize_t n = libusb_get_device_list(ctx, &list);
    libusb_device* dev = nullptr;
    for (ssize_t i = 0; i < n; i++)
        if (libusb_get_bus_number(list[i]) == f.bus && libusb_get_device_address(list[i]) == f.addr) { dev = list[i]; break; }
    Fx3Rescue out = Fx3Rescue::Gone;
    if (dev) {
        libusb_device_handle* h = nullptr;
        const int o = libusb_open(dev, &h);
        if (o == LIBUSB_ERROR_ACCESS) { out = Fx3Rescue::NoAccess; why = "libusb: access denied opening the device"; }
        else if (o != 0 || !h) { out = Fx3Rescue::Failed; why = std::string("libusb_open: ") + libusb_error_name(o); }
        else {
            const int c = libusb_claim_interface(h, 0);
            if (c == LIBUSB_ERROR_BUSY) { out = Fx3Rescue::Busy; why = "libusb: interface 0 is claimed by another program"; }
            else if (c == LIBUSB_ERROR_ACCESS) { out = Fx3Rescue::NoAccess; why = "libusb: access denied claiming the device"; }
            else if (c != 0) { out = Fx3Rescue::Failed; why = std::string("libusb_claim_interface: ") + libusb_error_name(c); }
            else {
                unsigned char data[4] = {0, 0, 0, 0};
                const int r = libusb_control_transfer(h, LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_ENDPOINT_OUT, 0x99, 0, 0, data, 4, 1000);
                // ★ The FX3 may go before it acknowledges: NO_DEVICE / PIPE / IO there is the reset happening, not a failure.
                if (r >= 0 || r == LIBUSB_ERROR_NO_DEVICE || r == LIBUSB_ERROR_PIPE || r == LIBUSB_ERROR_IO) out = Fx3Rescue::Reset;
                else { out = Fx3Rescue::Failed; why = std::string("FX3 reset request: ") + libusb_error_name(r); }
                libusb_release_interface(h, 0);
            }
            libusb_close(h);
        }
    }
    if (n >= 0) libusb_free_device_list(list, 1);
    libusb_exit(ctx);
    return out;
}

/** Where our images are, most specific first — see usrpcaps::resolveImage. */
std::vector<std::string> imageDirs() {
    std::vector<std::string> d;
    if (const char* e = std::getenv("VIBE_UHD_IMAGES_DIR")) if (*e) d.push_back(e);   // tests / a developer
    // ★ The owner's override folder (a clone's own FPGA image, uploaded from the Setup page) — usrpcaps::ownerImageDir:
    //   /etc/vibeserver/uhd-images on Linux, Application Support on the Mac.
    d.push_back(usrpcaps::ownerImageDir());
#if defined(__APPLE__)
    char exe[PATH_MAX] = {0}; uint32_t sz = sizeof exe;
    if (_NSGetExecutablePath(exe, &sz) == 0) {
        std::string dir(exe); dir = dir.substr(0, dir.find_last_of('/'));
        d.push_back(dir + "/../Resources/uhd-images");   // VibeServer.app/Contents/MacOS → Contents/Resources
        d.push_back(dir + "/uhd-images");                // a bare build-tree binary
    }
#endif
    d.push_back(VIBE_UHD_IMAGES_DIR);                    // what the package ships
#if !defined(__APPLE__)
    // ★★ Both Linux homes, whatever was compiled in: the package's /usr/share, and a source install's /usr/local/share.
    //    A binary that looked only in /usr/local/share failed on every packaged install (2026-11-03, the first B210).
    for (const char* alt : { "/usr/share/vibeserver/uhd-images", "/usr/local/share/vibeserver/uhd-images" })
        if (std::find(d.begin(), d.end(), std::string(alt)) == d.end()) d.push_back(alt);
#endif
    return d;
}

/* ★★ UHD's LOG GOES TO OUR stderr AT WARNING. Its default console level is INFO, which prints a banner and a line per
 *    setting change into the journal; warnings (overflows, a failed image) are what an owner's log needs. Set once,
 *    before the first UHD call. UHD_LOG_CONSOLE_LEVEL in the environment still overrides it for a test. */
std::once_flag g_logOnce;
void quietUhdLog() {
    std::call_once(g_logOnce, [] {
        if (!std::getenv("UHD_LOG_CONSOLE_LEVEL")) uhd::log::set_console_level(uhd::log::warning);
    });
}


/* ★★★ 12-18 A B2xx's SERIAL BEFORE ITS FIRMWARE IS NOT ITS SERIAL (Stuart's own B210 clone on the M5 Pro; Almere's since
 *  11-18). With no firmware in the FX3 the board answers with a GENERIC serial — 0000000004BE on these clones — and only
 *  once the firmware is loaded (UHD's find loads it) does it give its own, from the EEPROM (Stuart's: 31B92DD). So the same
 *  radio had TWO names, depending on whether a power cut, a replug or a cold boot had cleared the firmware since the server
 *  last looked: saved under one, it came back as the other — "the driver did not list this serial", never opened again
 *  (since 03b15723e a different serial is a different radio). OpenWebRX+ keys nothing on serials, so it carried on.
 *  Now: any B2xx showing the generic serial is given its firmware FIRST (what UHD's own find does, and only to a board
 *  with none — nobody can be using it), and listed by the serial it then reports. Never more than once in 30 s. */
std::vector<Found> walkReal() {
    auto l = walk(true);
    auto generic = [](const std::vector<Found>& v) {
        for (const auto& f : v) if (usrpcaps::isPreFirmwareSerial(f.serial)) return true;
        return false;
    };
    if (!generic(l)) return l;
    static std::mutex m;
    static std::chrono::steady_clock::time_point lastTry{};
    /* ★★★ 12-18 A BOARD WHOSE FIRMWARE IS ALREADY RUNNING (2500:0020) AND STILL SAYS 0000000004BE is not waiting for its
     *  firmware: the firmware read the EEPROM and found no serial there (Almere, 12-18 — blank or unreadable chip, or a
     *  board starved of power on a USB 2 hub). Loading firmware again cannot change that, so after one try that changed
     *  nothing, it is tried every 10 minutes, not every 30 s — and said once, in words, in the log. READ THIS BOARD tells
     *  the owner the same. */
    static bool stuck = false;
    std::lock_guard<std::mutex> lk(m);
    const auto now = std::chrono::steady_clock::now();
    const bool fwRunning = [&] { for (const auto& f : l) if (usrpcaps::isPreFirmwareSerial(f.serial) && f.vid == 0x2500) return true; return false; }();
    const auto gap = (stuck && fwRunning) ? std::chrono::seconds(600) : std::chrono::seconds(30);
    if (lastTry.time_since_epoch().count() != 0 && now - lastTry < gap) return l;
    lastTry = now;
    const std::string fw = usrpcaps::resolveImage(usrpcaps::firmwareFile(), imageDirs());
    if (fw.empty()) return l;
    quietUhdLog();
    /* ★★★ 12-18 ONE LOADER ACROSS EVERY PROCESS (the Lenovo, Stuart's B210 clone): every radio process and the front door
     *  walk for USRPs, and each one that saw the loader (0000000004BE) started a firmware download into it AT ONCE — seven
     *  downloads interleaved and none finished ("still reports the generic serial", forever). Alone, the same UHD loads it
     *  in a second and the board comes back on SuperSpeed as itself. So: a non-blocking flock on a file every process can
     *  reach (/dev/shm on Linux — the units run PrivateTmp — /tmp on a Mac). The holder loads; the rest only wait for the
     *  board to come back under its own serial. */
    const int lockFd = ::open(fwLockPath(), O_RDWR | O_CREAT | O_CLOEXEC, 0666);
    if (lockFd >= 0) (void)::fchmod(lockFd, 0666);   // ★ every user's processes (vibeserver, an owner's own run) share it
    const bool loader = lockFd < 0 || ::flock(lockFd, LOCK_EX | LOCK_NB) == 0;
    // ★ not the loader: wait for the one that is (its find has UHD's own timeouts), then only look
    if (!loader) ::flock(lockFd, LOCK_EX);
    t_fwLockHeld = true;
    struct Unlock { int fd; ~Unlock() { t_fwLockHeld = false; if (fd >= 0) { ::flock(fd, LOCK_UN); ::close(fd); } } } unlock{lockFd};
    if (loader) try {
        uhd::device_addr_t hint;
        hint["type"] = "b200";
        hint["fw"] = fw;
        (void)uhd::device::find(hint, uhd::device::USRP);   // ★ loads the firmware into every B2xx that has none, waits
    } catch (const std::exception& e) {
        std::fprintf(stderr, "VibeServer: USRP firmware load to read its own serial: %s\n", e.what());
    } catch (...) {}
    for (int i = 0; i < 48; i++) {   // ★ up to ~12 s for the re-enumeration (or for another process's load to finish)
        auto again = walk(true);
        if (!again.empty() && !generic(again)) {
            for (const auto& f : again) std::fprintf(stderr, "VibeServer: USRP firmware loaded — its own serial is %s\n", f.serial.c_str());
            stuck = false;
            return again;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    auto last = walk(true);
    if (generic(last) && !stuck) {
        stuck = true;
        std::fprintf(stderr, "VibeServer: the USRP is still showing its loader (serial 0000000004BE) after our firmware was sent "
                             "to it — unplug it for 5 s and plug it back in, on its own power if it has a socket. Retrying every "
                             "10 minutes, not every 30 s.\n");
    }
    return last;
}
}  // namespace

struct UsrpSource::Impl {
    uhd::usrp::multi_usrp::sptr usrp;
    uhd::rx_streamer::sptr      rx;
    std::vector<usrpcaps::Port> ports;
    size_t                      nChans = 1;
    usrpcaps::Port              port{0, "RX2"};
    double                      rate = 0, centre = 0;
    std::recursive_mutex        mtx;          // every UHD call on the device
    std::thread                 thr;
    std::thread                 handThr;      // ★ hands full slots of `ring` to the DSP — see vibe_iq_slot_ring.h
    vibe::IqSlotRing            ring;
    std::atomic<bool>           s16{false};   // ★★★ 12-18 the stream carries raw int16 (sc16 host) — the GPU converts (gpufront::S16)
    std::atomic<bool>           run{false};
    std::atomic<bool>           rxEnded{false};   // ★ the recv thread left its loop on its own (a recv exception) — see start()
    std::atomic<bool>           paused{false};
    std::atomic<double>         lastRx{0.0};
    std::atomic<uint64_t>       overflows{0};
    std::atomic<uint64_t>       overflowsTotal{0};   // ★ b101 cumulative, for the step-down judge (takeOverflows resets the other)
    std::vector<float>          buf;
    // ★ V12 the owner's options (setOptions) — what was asked, what the radio can do, what was refused
    usrpcaps::Options           opts;
    usrpcaps::OptionCaps        oc;
    std::string                 note;               // refusals, in words; "" = everything asked for is in force
    bool                        dcOn = false, iqOn = false;
    // ★ sensor reads are USB control transfers (the GPSDO's go through its UART): cached, not read per hwinfo
    mutable double              sensAt = -1e9;
    mutable int                 refL = -1, gpsL = -1;
    bool                        hwAgcOn = false;    // ★ b101 what the AD9361's AGC IS (under mtx) — agcOn_ is what was asked
    /* ★★★ 12-19 VibeAGC (vibe_usrp_vibeagc.h): AUTO = our loop on a fixed gain we write. `vagc` = the loop owns the gain
     *  (set by writeGain on the gain thread); `vagcReset` = start afresh (read by the hand thread, which owns the loop
     *  and the window figures below). VIBE_USRP_HWAGC=1 = AUTO is the chip's own AGC, as before. */
    std::atomic<bool>           vagc{false}, vagcReset{false};
    vibeusrpagc::Loop           vloop;
    float                       vPk = 0; uint64_t vRails = 0, vTotal = 0; double vWinAt = 0; unsigned vBufN = 0;
    double                      vLogAt = 0;        // ★ 12-19 one status line a minute: a loop that holds still says so
    double                      vLogPk = -200;     // the loudest window peak (dBFS) since the last one
    // ★★★ b101 the gain writes' own thread (vibe_gain_worker.h) — LAST, so it is joined before anything it touches goes
    vibe::GainWorker            gain{"vibe-usrp-gain"};
};

UsrpSource::UsrpSource() : impl_(new Impl) {}

std::string UsrpSource::shippedImageDir() {
    // ★ The images the PACKAGE ships — the search list without the test variable and the owner's override folder.
    const std::string owner = usrpcaps::ownerImageDir();
    const char* env = std::getenv("VIBE_UHD_IMAGES_DIR");
    for (const auto& d : imageDirs()) {
        if (d == owner || (env && d == env)) continue;
        if (usrpcaps::fileExists(d + "/" + usrpcaps::firmwareFile())) return d;
    }
    return "";
}
UsrpSource::~UsrpSource() { impl_->gain.stop(); close(); delete impl_; }

int UsrpSource::deviceCount() { return (int)walk(false).size(); }

std::string UsrpSource::deviceSerial(int index) {
    const auto l = walkReal();
    return (index >= 0 && index < (int)l.size()) ? l[(size_t)index].serial : std::string();
}

std::string UsrpSource::deviceName(int index) {
    const auto l = walkReal();
    if (index < 0 || index >= (int)l.size()) return "";
    return usrpcaps::displayName(usrpcaps::nameForUsbId(l[(size_t)index].vid, l[(size_t)index].pid), l[(size_t)index].serial);
}

/* ★★★ 12-18 READ THIS BOARD (Stuart, Almere's B210: "I only have VibeServer access"). Everything this machine can learn
 *  about its B2xx boards WITHOUT holding one — for a radio that will not open, from the Setup page, no shell:
 *    · what each board says on USB: its IDs, link speed, and the three descriptor strings — a Cypress FX3 bootloader
 *      (04b4:00f3) is a board with NO firmware; 2500:0020 with the generic 0000000004BE is firmware that could not read
 *      the board's EEPROM;
 *    · whether something holds it (BUSY: another program; then it is left strictly alone);
 *    · the images an open would load, and what each file is;
 *    · UHD's own search — every line it logs while it looks (debug level, captured, not the journal) and what it
 *      reports for each board it answers: serial, name and PRODUCT, which come from the EEPROM. A blank product is a
 *      blank or unreadable EEPROM, and that is the thing an owner cannot see any other way.
 *  `reset` first sends the FX3 its own reset (rescueFx3 — only when nobody holds the board), as an open does. */
namespace {
std::mutex g_probeLogMtx;
std::string g_probeLog;
std::atomic<bool> g_probeCapture{false};
std::once_flag g_probeLoggerOnce;
const char* sevWord(uhd::log::severity_level v) {
    switch (v) { case uhd::log::trace: return "TRACE"; case uhd::log::debug: return "DEBUG"; case uhd::log::info: return "INFO";
                 case uhd::log::warning: return "WARNING"; case uhd::log::error: return "ERROR"; case uhd::log::fatal: return "FATAL";
                 default: return "?"; }
}
std::string descString(libusb_device_handle* h, uint8_t idx) {
    if (!h || !idx) return "";
    unsigned char buf[256] = {0};
    const int k = libusb_get_string_descriptor_ascii(h, idx, buf, sizeof buf - 1);
    return k > 0 ? std::string((const char*)buf, (size_t)k) : std::string();
}
}  // namespace

/** ★ 12-18 Linux's USB transfer memory (usbfs_memory_mb) for the Setup page's READ THIS BOARD: -1 = not Linux / unreadable. */
static long usbfsMemoryMb() {
#if defined(__linux__)
    long mb = -1;
    if (FILE* uf = std::fopen("/sys/module/usbcore/parameters/usbfs_memory_mb", "r")) { if (std::fscanf(uf, "%ld", &mb) != 1) mb = -1; std::fclose(uf); }
    return mb;
#else
    return -1;
#endif
}

std::string UsrpSource::probeJson(bool reset) {
    quietUhdLog();
    std::call_once(g_probeLoggerOnce, [] {
        uhd::log::add_logger("vibe-probe", [](const uhd::log::logging_info& i) {
            if (!g_probeCapture.load()) return;
            std::lock_guard<std::mutex> lk(g_probeLogMtx);
            if (g_probeLog.size() > 48 * 1024) return;
            g_probeLog += std::string("[") + sevWord(i.verbosity) + "] [" + i.component + "] " + i.message + "\n";
        });
    });
    std::string j = "{\"usb\":[";
    std::string resetNote;
    // ── 1. the bus: every B2xx, and every FX3 bootloader (a B2xx with no firmware at all) ──────────────────────────────
    {
        libusb_context* ctx = nullptr;
        if (libusb_init(&ctx) == 0) {
            libusb_device** list = nullptr;
            const ssize_t n = libusb_get_device_list(ctx, &list);
            bool first = true;
            for (ssize_t i = 0; i < n; i++) {
                libusb_device_descriptor d{};
                if (libusb_get_device_descriptor(list[i], &d) != 0) continue;
                const bool boot = d.idVendor == 0x04b4 && d.idProduct == 0x00f3;
                const char* nm = usrpcaps::nameForUsbId(d.idVendor, d.idProduct);
                if (!nm && !boot) continue;
                const int sp = libusb_get_device_speed(list[i]);
                const char* speed = sp >= LIBUSB_SPEED_SUPER ? "USB 3 (5 Gb/s or faster)" : sp == LIBUSB_SPEED_HIGH ? "USB 2 (480 Mb/s)"
                                  : sp > 0 ? "USB 1 (12 Mb/s or slower)" : "unknown";
                std::string man, prod, ser, hold;
                libusb_device_handle* h = nullptr;
                const int o = libusb_open(list[i], &h);
                if (o == 0 && h) {
                    man = descString(h, d.iManufacturer); prod = descString(h, d.iProduct); ser = descString(h, d.iSerialNumber);
                    const int c = libusb_claim_interface(h, 0);
                    hold = c == 0 ? "free" : c == LIBUSB_ERROR_BUSY ? "held by another program" : c == LIBUSB_ERROR_ACCESS ? "not allowed (udev rule)"
                         : std::string("claim failed: ") + libusb_error_name(c);
                    if (c == 0) libusb_release_interface(h, 0);
                    libusb_close(h);
                } else hold = o == LIBUSB_ERROR_ACCESS ? "not allowed (udev rule)" : std::string("open failed: ") + libusb_error_name(o);
                char id[16]; std::snprintf(id, sizeof id, "%04x:%04x", d.idVendor, d.idProduct);
                const std::string clean = usrpcaps::cleanSerial(ser);
                const std::string state = boot ? "FX3 bootloader: no firmware loaded"
                                        : usrpcaps::isPreFirmwareSerial(clean) ? "in its own loader (serial 0000000004BE, USB 2 only) - our firmware has not been loaded into it yet; START loads it and it comes back on USB 3 under its own serial"
                                        : "firmware running";
                if (!first) j += ',';
                first = false;
                j += "{\"bus\":" + std::to_string(libusb_get_bus_number(list[i])) + ",\"addr\":" + std::to_string(libusb_get_device_address(list[i]))
                   + ",\"id\":" + usrpcaps::jsonQ(id) + ",\"name\":" + usrpcaps::jsonQ(nm ? nm : "Cypress FX3 bootloader")
                   + ",\"speed\":" + usrpcaps::jsonQ(speed) + ",\"manufacturer\":" + usrpcaps::jsonQ(man) + ",\"product\":" + usrpcaps::jsonQ(prod)
                   + ",\"serial\":" + usrpcaps::jsonQ(clean.empty() ? ser : clean) + ",\"held\":" + usrpcaps::jsonQ(hold)
                   + ",\"state\":" + usrpcaps::jsonQ(state) + "}";
            }
            if (n >= 0) libusb_free_device_list(list, 1);
            libusb_exit(ctx);
        }
    }
    j += "]";
    // ── 2. the optional reset — the FX3's own, only for a board nobody holds ───────────────────────────────────────────
    if (reset) {
        const auto l = walk(true);
        if (l.empty()) resetNote = "no B2xx with firmware on the bus, so there was nothing to reset";
        for (const auto& f : l) {
            std::string why;
            const Fx3Rescue r = rescueFx3(f, why);
            resetNote += (resetNote.empty() ? "" : "; ") + std::string(r == Fx3Rescue::Reset ? "reset sent"
                       : r == Fx3Rescue::Busy ? "not reset: another program holds it" : r == Fx3Rescue::NoAccess ? "not reset: not allowed"
                       : r == Fx3Rescue::Gone ? "not reset: it had gone" : "reset failed: " + why);
        }
        std::this_thread::sleep_for(std::chrono::seconds(3));   // ★ the re-enumeration
    }
    j += ",\"reset\":" + usrpcaps::jsonQ(resetNote);
    // ── 3. the images an open would load ────────────────────────────────────────────────────────────────────────────
    const auto dirs = imageDirs();
    const std::string fw = usrpcaps::resolveImage(usrpcaps::firmwareFile(), dirs);
    j += ",\"images\":[";
    {
        bool first = true;
        for (const std::string name : { std::string(usrpcaps::firmwareFile()), std::string("usrp_b210_fpga.bin"), std::string("usrp_b200_fpga.bin") }) {
            const std::string path = usrpcaps::resolveImage(name, dirs);
            if (!first) j += ',';
            first = false;
            j += "{\"name\":" + usrpcaps::jsonQ(name) + ",\"path\":" + usrpcaps::jsonQ(path)
               + ",\"owner\":" + std::string(!path.empty() && path.rfind(usrpcaps::ownerImageDir(), 0) == 0 ? "true" : "false")
               + ",\"kind\":" + usrpcaps::jsonQ(path.empty() ? "missing" : usrpcaps::imageKindWords(usrpimages::kindOfFile(path))) + "}";
        }
    }
    j += "]";
    // ── 4. UHD's own search, with everything it says captured ───────────────────────────────────────────────────────
    std::string foundJ = "[";
    std::string uhdErr;
    const bool anyHeld = j.find("held by another program") != std::string::npos;
    if (anyHeld) uhdErr = "not asked: another program holds a B2xx, and UHD's search could disturb it";
    else {
        { std::lock_guard<std::mutex> lk(g_probeLogMtx); g_probeLog.clear(); }
        uhd::log::set_logger_level("vibe-probe", uhd::log::debug);
        uhd::log::set_log_level(uhd::log::debug);
        g_probeCapture = true;
        try {
            uhd::device_addr_t hint;
            hint["type"] = "b200";
            if (!fw.empty()) hint["fw"] = fw;
            const uhd::device_addrs_t found = uhd::device::find(hint, uhd::device::USRP);
            bool first = true;
            for (const auto& a : found) {
                if (!first) foundJ += ',';
                first = false;
                foundJ += "{";
                bool f2 = true;
                for (const auto& k : a.keys()) {
                    if (!f2) foundJ += ',';
                    f2 = false;
                    foundJ += usrpcaps::jsonQ(k) + ":" + usrpcaps::jsonQ(a[k]);
                }
                foundJ += "}";
            }
        } catch (const std::exception& e) { uhdErr = e.what(); } catch (...) { uhdErr = "unknown error"; }
        std::this_thread::sleep_for(std::chrono::milliseconds(300));   // ★ UHD logs from its own thread
        g_probeCapture = false;
        uhd::log::set_log_level(uhd::log::info);
    }
    foundJ += "]";
    std::string log;
    { std::lock_guard<std::mutex> lk(g_probeLogMtx); log.swap(g_probeLog); }
    j += ",\"found\":" + foundJ + ",\"uhdError\":" + usrpcaps::jsonQ(uhdErr) + ",\"uhdLog\":" + usrpcaps::jsonQ(log) + ",\"usbfsMb\":" + std::to_string(usbfsMemoryMb()) + "}";
    return j;
}

/* ★★★ 12-18 STEP 1 OF A RADIO'S SETUP (Stuart: "load firmware, start radio, THEN setup detects it in USB 3 mode and can
 *  offer all modes"). The open radio's own account of what setup needs: model, real serial, link, sockets, rates, range. */
std::string UsrpSource::capsJson() const {
    std::string j = "\"model\":" + usrpcaps::jsonQ(model_) + ",\"serial\":" + usrpcaps::jsonQ(serial_)
                  + ",\"usbSpeed\":" + std::to_string(usbSpeed_) + ",\"fmin\":" + std::to_string((long long)fmin_)
                  + ",\"fmax\":" + std::to_string((long long)fmax_) + ",\"antennas\":[";
    for (size_t i = 0; i < antennas_.size(); i++) j += (i ? "," : "") + usrpcaps::jsonQ(antennas_[i]);
    j += "],\"rates\":[";
    for (size_t i = 0; i < rates_.size(); i++) j += (i ? "," : "") + std::to_string(rates_[i]);
    return j + "]";
}
/** ★★★ 12-18 the front door starts a radio that is not set up yet: firmware, FPGA, a real open at 8 MS/s, its account, then
 *  closed again — nothing streams, nothing is saved. Picks the board by its (cleaned) serial; with one board on the bus,
 *  that one whatever it calls itself. */
std::string UsrpSource::startCheckJson(const std::string& serial) {
    const auto l = walkReal();
    int idx = -1;
    for (size_t i = 0; i < l.size(); i++) if (l[i].serial == serial) { idx = (int)i; break; }
    if (idx < 0 && l.size() == 1) idx = 0;
    if (idx < 0) return std::string("{\"started\":false,\"error\":") + usrpcaps::jsonQ(l.empty()
        ? "no B2xx is on USB" : "that board is not on USB (" + std::to_string(l.size()) + " other B2xx found)") + "}";
    UsrpSource u;
    std::string err;
    const auto t0 = std::chrono::steady_clock::now();
    if (!u.open(idx, 8e6, 100e6, 0, err)) return "{\"started\":false,\"error\":" + usrpcaps::jsonQ(err) + "}";
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::string j = "{\"started\":true,\"secs\":" + std::to_string((int)std::lround(secs)) + "," + u.capsJson() + "}";
    u.close();
    return j;
}

/* ★★★ 12-18 CHECK USB CONNECTION / the Receiver Benchmark's USB half for a radio that is NOT running (Stuart: "a check USB
 *  connection button would be useful — I've just had my new cable delivered"). The board streams at `hz` for `settle` s,
 *  then its samples and UHD's overflows are counted for `meas` s — the same verdict (vibe_bench_profiles.h usbVerdict) the
 *  running radio's test feeds. Nothing else touches the samples: this is the link and the driver, not our DSP. */
bool UsrpSource::usbTest(const std::string& serial, double hz, double settle, double meas, UsbTestResult& out, std::string& err) {
    const auto l = walkReal();
    int idx = -1;
    for (size_t i = 0; i < l.size(); i++) if (l[i].serial == serial) { idx = (int)i; break; }
    if (idx < 0 && l.size() == 1) idx = 0;
    if (idx < 0) { err = l.empty() ? "no B2xx is on USB" : "that board is not on USB"; return false; }
    UsrpSource u;
    if (!u.open(idx, hz, 100e6, 0, err)) return false;
    std::atomic<unsigned long long> cnt{0};
    u.setSink([&cnt](const float*, int n) { cnt.fetch_add((unsigned long long)n, std::memory_order_relaxed); });
    if (!u.start(err)) { u.close(); return false; }
    std::this_thread::sleep_for(std::chrono::milliseconds((long long)(settle * 1000)));
    (void)u.takeOverflows();
    const auto t0 = std::chrono::steady_clock::now();
    const unsigned long long a = cnt.load();
    std::this_thread::sleep_for(std::chrono::milliseconds((long long)(meas * 1000)));
    const unsigned long long b = cnt.load();
    out.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    out.samples = b - a;
    out.overflows = u.takeOverflows();
    out.usbSpeed = u.usbSpeed();
    out.rateHz = u.rateHz();
    u.close();
    return true;
}

/* ★★★ 12-18 READ THIS BOARD on a RUNNING radio: what the open radio says (the EEPROM's fields as UHD read them). */
std::string UsrpSource::liveJson() const {
    std::string j = "{\"running\":true," + capsJson();
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    if (impl_->usrp) {
        try {
            const auto info = impl_->usrp->get_usrp_rx_info(impl_->port.chan);
            j += ",\"info\":{";
            bool first = true;
            for (const auto& k : info.keys()) { if (!first) j += ','; first = false; j += usrpcaps::jsonQ(k) + ":" + usrpcaps::jsonQ(info[k]); }
            j += "}";
        } catch (const std::exception&) {}
    }
    return j + ",\"usbfsMb\":" + std::to_string(usbfsMemoryMb()) + "}";
}


/* ★★★ 12-18 UHD's AND libusb's OWN USB THREADS ON THE IQ RUNG (Stuart: "when you hammer the CPU the B210 loses USB samples
 *  — not the CPU reported as overloaded but the USB samples"; Almere had the same). Our recv thread was already real-time
 *  (vibeIqThread, pri 97) — but the threads that actually resubmit the USB transfers are not ours: libusb's macOS event
 *  thread ("org.libusb.device-hotplug": the transfer completions arrive on its run loop) and UHD's libusb event loop
 *  (unnamed). Both sat at the default priority (31) — level with every compiler of a build — so under load the transfers
 *  waited, the B210's FIFO filled, and samples were lost while our own threads looked idle. Measured on the M5 Pro 12-18:
 *  hotplug 90 s of CPU, the unnamed loop 154 s, both pri 31.
 *  ★ Which threads: those that appeared between open() and the stream starting (UHD's), plus libusb's by name; never one
 *    of ours (named vibe-*), never a thread already ranked. Linux: the same rung as vibeIqThread (vibeprio::kNet). */
namespace {
#if defined(__APPLE__)
std::vector<uint64_t> threadIds() {
    std::vector<uint64_t> out;
    thread_act_array_t th = nullptr; mach_msg_type_number_t n = 0;
    if (task_threads(mach_task_self(), &th, &n) != KERN_SUCCESS) return out;
    for (mach_msg_type_number_t i = 0; i < n; i++) {
        thread_identifier_info_data_t id{}; mach_msg_type_number_t c = THREAD_IDENTIFIER_INFO_COUNT;
        if (thread_info(th[i], THREAD_IDENTIFIER_INFO, (thread_info_t)&id, &c) == KERN_SUCCESS) out.push_back(id.thread_id);
        mach_port_deallocate(mach_task_self(), th[i]);
    }
    vm_deallocate(mach_task_self(), (vm_address_t)th, n * sizeof(thread_act_t));
    return out;
}
void raiseUsbThreads(const std::vector<uint64_t>& before) {
    thread_act_array_t th = nullptr; mach_msg_type_number_t n = 0;
    if (task_threads(mach_task_self(), &th, &n) != KERN_SUCCESS) return;
    mach_timebase_info_data_t tb{}; mach_timebase_info(&tb);
    const auto abs = [&](double ms) { return uint32_t(ms * 1e6 * double(tb.denom) / double(tb.numer ? tb.numer : 1)); };
    int raised = 0;
    for (mach_msg_type_number_t i = 0; i < n; i++) {
        thread_identifier_info_data_t id{}; mach_msg_type_number_t c = THREAD_IDENTIFIER_INFO_COUNT;
        if (thread_info(th[i], THREAD_IDENTIFIER_INFO, (thread_info_t)&id, &c) == KERN_SUCCESS) {
            proc_threadinfo ti{};
            std::string name;
            if (proc_pidinfo(getpid(), PROC_PIDTHREADINFO, id.thread_handle, &ti, sizeof ti) > 0) name = ti.pth_name;
            const bool isNew = std::find(before.begin(), before.end(), id.thread_id) == before.end();
            const bool libusb = name.rfind("org.libusb", 0) == 0;
            if ((libusb || (isNew && name.empty())) && name.rfind("vibe", 0) != 0) {
                thread_time_constraint_policy_data_t cur{}; mach_msg_type_number_t k = THREAD_TIME_CONSTRAINT_POLICY_COUNT; boolean_t def = TRUE;
                const bool already = thread_policy_get(th[i], THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&cur, &k, &def) == KERN_SUCCESS && !def;
                if (!already) {
                    thread_time_constraint_policy_data_t p{}; p.period = 0; p.computation = abs(10.0); p.constraint = abs(20.0); p.preemptible = TRUE;
                    if (thread_policy_set(th[i], THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&p, THREAD_TIME_CONSTRAINT_POLICY_COUNT) == KERN_SUCCESS) raised++;
                }
            }
        }
        mach_port_deallocate(mach_task_self(), th[i]);
    }
    vm_deallocate(mach_task_self(), (vm_address_t)th, n * sizeof(thread_act_t));
    if (raised) std::fprintf(stderr, "VibeServer: USRP: %d USB thread(s) of UHD/libusb put on the IQ rung (real-time)\n", raised);
}
#elif defined(__linux__)
std::vector<uint64_t> threadIds() {
    std::vector<uint64_t> out;
    if (DIR* d = opendir("/proc/self/task")) { while (dirent* e = readdir(d)) if (e->d_name[0] != '.') out.push_back(std::strtoull(e->d_name, nullptr, 10)); closedir(d); }
    return out;
}
void raiseUsbThreads(const std::vector<uint64_t>& before) {
    int raised = 0;
    for (uint64_t tid : threadIds()) {
        char path[64]; std::snprintf(path, sizeof path, "/proc/self/task/%llu/comm", (unsigned long long)tid);
        std::string name;
        if (FILE* f = std::fopen(path, "r")) { char b[32] = {0}; if (std::fgets(b, sizeof b, f)) name = b; std::fclose(f); }
        while (!name.empty() && (name.back() == '\n' || name.back() == ' ')) name.pop_back();
        if (name.rfind("vibe", 0) == 0) continue;
        const bool isNew = std::find(before.begin(), before.end(), tid) == before.end();
        if (!isNew && name.rfind("libusb", 0) != 0) continue;
        errno = 0;
        const int cur = getpriority(PRIO_PROCESS, (id_t)tid);
        if (errno == 0 && cur <= vibeprio::kNet) continue;
        if (setpriority(PRIO_PROCESS, (id_t)tid, vibeprio::kNet) == 0) raised++;
    }
    if (raised) std::fprintf(stderr, "VibeServer: USRP: %d USB thread(s) of UHD/libusb put on the IQ rung (nice %d)\n", raised, vibeprio::kNet);
}
#else
std::vector<uint64_t> threadIds() { return {}; }
void raiseUsbThreads(const std::vector<uint64_t>&) {}
#endif
}  // namespace

bool UsrpSource::open(int index, double sampleRateHz, double centreHz, int gainTenthDb, std::string& err) {
    threadsBefore_ = threadIds();
    close();
    quietUhdLog();
    const auto l = walkReal();
    if (index < 0 || index >= (int)l.size()) { err = "no USRP at that index"; return false; }
    const Found f = l[(size_t)index];
    const auto dirs = imageDirs();
    const std::string fw = usrpcaps::resolveImage(usrpcaps::firmwareFile(), dirs);
    if (fw.empty()) { err = "the USRP firmware (usrp_b200_fw.hex) is missing from this install — reinstall VibeServer"; return false; }
    /* ★ NO setenv("UHD_IMAGES_DIR") here, deliberately: both images are passed by ABSOLUTE path below (UHD takes an
     *   existing path as-is, before any search), and setenv in a running multi-threaded server races every getenv.
     *   The directory UHD would search otherwise is compiled into libuhd (build-uhd.sh) as ours. */
    std::string product;   // ★ outside the try: a failed FPGA load names the file the board needs (cloneFpgaAdvice)
    try {
        /* ★★ find() BY SERIAL, with our firmware: it loads the FX3 firmware if the radio has none yet, waits for the
         *    re-enumeration, and reports the PRODUCT (B200 / B210 / B200mini / B205mini) from the EEPROM — which is
         *    what picks the FPGA image. A radio with no readable serial is found by type alone (the first one). */
        uhd::device_addr_t hint;
        hint["type"] = "b200";
        hint["fw"] = fw;
        /* ★★ Matched by the CLEANED serial, never by handing UHD ours: UHD reads the descriptor itself and a clone's may
         *    carry junk after the serial ("31A0B7C ?"), which an exact hint would never match. Every B2xx is found, then
         *    the one whose cleaned serial is ours is taken; with no serial (or a single radio) the first. */
        uhd::device_addrs_t found = uhd::device::find(hint, uhd::device::USRP);
        if (found.empty()) {
            /* ★★★ V12 NOT NECESSARILY ANOTHER PROGRAM — see rescueFx3. Ask the device itself; reset it only when nobody
             *     holds it, then look again with UHD's own messages showing, so a failure says what UHD said. */
            std::string why;
            const Fx3Rescue r = rescueFx3(f, why);
            if (r == Fx3Rescue::Busy) { err = usrpcaps::busyAdvice(why, true); return false; }
            if (r == Fx3Rescue::NoAccess) {
                err = "VibeServer is not allowed to open this USRP's USB device (" + why + ") \xe2\x80\x94 its udev rule is "
                      "missing or was replaced; reinstalling VibeServer puts it back, then unplug and replug the radio.";
                return false;
            }
            if (r == Fx3Rescue::Reset) {
                std::fprintf(stderr, "VibeServer: the USRP was on the bus but would not answer and nobody held it \xe2\x80\x94 "
                                     "reset it to its bootloader to load our firmware\n");
                uhd::log::set_console_level(uhd::log::info);   // ★ this time, UHD says what it is doing
                for (int i = 0; i < 20 && found.empty(); i++) {   // ★ up to ~10 s for the re-enumeration and the firmware
                    std::this_thread::sleep_for(std::chrono::milliseconds(500));
                    found = uhd::device::find(hint, uhd::device::USRP);
                }
                if (!std::getenv("UHD_LOG_CONSOLE_LEVEL")) uhd::log::set_console_level(uhd::log::warning);
            }
            if (found.empty()) {
                err = r == Fx3Rescue::Reset
                    ? "This USRP is on the USB bus but did not answer even after VibeServer reset it to load its firmware "
                      "\xe2\x80\x94 unplug it for five seconds (a warm reboot keeps it powered) and plug it back in."
                    : "UHD could not open this USRP although it is on the USB bus (" + (why.empty() ? std::string("no reason given") : why)
                      + ") \xe2\x80\x94 unplug it for five seconds and plug it back in.";
                return false;
            }
        }
        uhd::device_addr_t addr = found.front();
        if (!f.serial.empty())
            for (const auto& a : found)
                if (a.has_key("serial") && usrpcaps::cleanSerial(a["serial"]) == f.serial) { addr = a; break; }
        product = addr.has_key("product") ? addr["product"] : "";
        const char* fpgaName = usrpcaps::fpgaFileFor(product);
        if (!fpgaName) { err = "this USRP reports itself as '" + product + "', which VibeServer has no FPGA image for"; return false; }
        const std::string fpga = usrpcaps::resolveImage(fpgaName, dirs);
        if (fpga.empty()) { err = std::string("the USRP FPGA image (") + fpgaName + ") is missing from this install — reinstall VibeServer"; return false; }
        addr["fw"] = fw;
        addr["fpga"] = fpga;
        /* ★★★ ROOM FOR A HICCUP ON THE HOST (2026-11-14, the B210 at 56 MS/s: ~2 overflows a second with our CPU at 17 %,
         *  and "on 32 it was breaking a bit as well"). UHD's B200 default is 16 USB receive frames of ~8 KB — 128 KB in
         *  flight, 0.6 ms of samples at 56 MS/s and 1 ms at 32. Our recv thread also hands each ~5 ms block to the DSP
         *  queue before it calls recv() again, so any pause longer than that on the host (a page fault, the scheduler, the
         *  hand-off itself) overflowed the radio's FIFO — an 'O', a hole, a torn DAB frame. 256 frames is ~2 MB: 9 ms at
         *  56 MS/s, 16 ms at 32 — Ettus's own advice for high rates. Costs 2 MB of RAM on a box that runs a USRP, and no
         *  latency anyone can hear (samples are only buffered when the host is late). An owner's own value is kept. */
        int linkSpeed = 0;   // ★ 12-18 the link as walk() last saw it (3 = USB 3) — the frame size and count both follow it
        for (const auto& g : walk(false)) if (g.vid == f.vid && g.pid == f.pid) linkSpeed = std::max(linkSpeed, g.speed);
        /* ★★★ 12-18 AND MORE OF THEM ON USB 3, WHERE THE HOST ALLOWS (Stuart: "I dont want to sacrifice 16bit or 56MHz").
         *  256 × 16360 bytes is 18 ms at 56 MS/s — a compile on the Lenovo starved the reader longer than that and the radio's
         *  FIFO overflowed. 1024 frames = ~16 MB = ~75 ms. On Linux that needs the kernel's USB transfer memory raised
         *  (usbfs_memory_mb, 16 MB by default and shared with every dongle) — the service's root step does it
         *  (vibeserver-governor); if it is still below 64 MB here, the 256 stays rather than fail the stream. */
        if (!addr.has_key("num_recv_frames")) {
            int frames = 256;
            if (linkSpeed >= 3) {
#if defined(__linux__)
                long mb = -1;
                if (FILE* uf = std::fopen("/sys/module/usbcore/parameters/usbfs_memory_mb", "r")) { if (std::fscanf(uf, "%ld", &mb) != 1) mb = -1; std::fclose(uf); }
                if (mb == 0 || mb >= 64) frames = 1024;
                std::fprintf(stderr, "VibeServer: USRP USB transfer memory %ld MB (usbfs) — %d receive frames in flight\n", mb, frames);
#else
                frames = 1024;
#endif
            }
            addr["num_recv_frames"] = std::to_string(frames);
        }
        /* ★★★ 12-18 AND BIGGER FRAMES ON A USB 3 LINK. UHD's B200 default recv frame is 8176 bytes — ~27 000 packets a
         *  second at 56 MS/s, each unpacked and copied by UHD's transport on vibe-usrp (27 % of a core on the M5 Pro with
         *  the conversion already on the GPU, so it is the PACKETS, not the arithmetic). 16360 is the B2xx's USB 3 maximum
         *  (Ettus's own figure for high rates): half the packets, and 256 frames then hold ~4 MB = 18 ms at 56 MS/s. Only on
         *  a link already seen at USB 3 (walk), so a USB 2 board keeps UHD's default; an owner's own value is kept. */
        if (!addr.has_key("recv_frame_size") && linkSpeed >= 3) addr["recv_frame_size"] = "16360";
        // ★★ 12-18 the frames are only half of it: the threads that resubmit them are now ranked too (raiseUsbThreads)
        std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
        impl_->usrp = uhd::usrp::multi_usrp::make(addr);
        auto& u = *impl_->usrp;
        model_  = product;
        serial_ = addr.has_key("serial") ? usrpcaps::cleanSerial(addr["serial"]) : f.serial;
        if (serial_.empty()) serial_ = f.serial;
        impl_->nChans = std::max<size_t>(1, u.get_rx_num_channels());
        std::vector<std::vector<std::string>> socks;
        for (size_t c = 0; c < impl_->nChans; c++) socks.push_back(u.get_rx_antennas(c));
        impl_->ports = usrpcaps::ports(socks);
        if (impl_->ports.empty()) impl_->ports.push_back({0, "RX2"});
        impl_->port = impl_->ports.front();
        antennas_ = usrpcaps::labels(impl_->ports, impl_->nChans);
        const size_t c = impl_->port.chan;
        const uhd::freq_range_t fr = u.get_rx_freq_range(c);
        fmin_ = fr.start(); fmax_ = fr.stop();
        const uhd::gain_range_t gr = u.get_rx_gain_range(c);
        gains_ = usrpcaps::gainList(gr.start(), gr.stop(), gr.step());
        // ★ Link speed AFTER find(): the firmware has re-enumerated the radio by now, so this is the real link.
        usbSpeed_ = 0;
        for (const auto& g : walk(false)) if (g.vid == f.vid && g.pid == f.pid) { usbSpeed_ = std::max(usbSpeed_, g.speed); }
        usrpcaps::openSpeed() = usbSpeed_;   // ★ b101 for the host's step-down cap file (any link — the owner's autoStepDown)
        /* ★★ V12 THE RATE GATE (vibe_usrp_caps.h ratesFor): on USB 3, the rates above 16 MS/s that THIS machine's saved
         *  benchmark passed — and the rate asked for, kept offered whatever the benchmark says (never hide one in use). */
        rates_ = usrpcaps::ratesFor(usbSpeed_, usrpcaps::gateHzFor(usrpcaps::rateGate()), sampleRateHz);
        // ★ AGC: present on a B2xx, but asked, not assumed — a refusal simply means no AUTO is offered.
        hasAgc_ = false;
        try { u.set_rx_agc(false, c); hasAgc_ = true; } catch (const std::exception&) { hasAgc_ = false; }
        /* ★★ V12 WHAT THIS RADIO OFFERS THE OWNER, asked of the radio and never assumed (AGENTS.md: no dead control).
         *    · clock / time sources: get_clock_sources / get_time_sources — and "gpsdo" kept only when a GPSDO is FITTED
         *      (the gps_locked sensor exists; UHD lists the source on every full-size B2xx, board or no board);
         *    · the DC-offset / IQ-balance switches: the property UHD itself sets (multi_usrp::set_rx_dc_offset looks for
         *      it and only WARNS when it is missing, so the call alone cannot tell us);
         *    · the analogue bandwidth: get_rx_bandwidth_range, offered only when it is a range worth having. */
        {
            usrpcaps::OptionCaps oc;
            try {
                const auto sn = u.get_mboard_sensor_names(0);
                oc.gpsdo = usrpcaps::hasGpsdo(sn);
                for (const auto& n : sn) if (n == "ref_locked") oc.refSensor = true;
            } catch (const std::exception&) {}
            try { oc.clockSources = usrpcaps::sourceChoices(u.get_clock_sources(0), oc.gpsdo); } catch (const std::exception&) {}
            try { oc.timeSources  = usrpcaps::sourceChoices(u.get_time_sources(0), oc.gpsdo); } catch (const std::exception&) {}
            try {
                const uhd::meta_range_t br = u.get_rx_bandwidth_range(c);
                oc.bwLo = br.start(); oc.bwHi = br.stop();
                oc.bwAdjustable = usrpcaps::bwRangeUseful(oc.bwLo, oc.bwHi);
            } catch (const std::exception&) {}
            try {
                const auto tree = u.get_tree();
                const auto spec = u.get_rx_subdev_spec(0).at(c);
                const uhd::fs_path rf = uhd::fs_path("/mboards/0/dboards") / spec.db_name / "rx_frontends" / spec.sd_name;
                const uhd::fs_path fe = uhd::fs_path("/mboards/0/rx_frontends") / spec.db_name;
                oc.dcOffset  = tree->exists(rf / "dc_offset" / "enable") || tree->exists(fe / "dc_offset" / "enable");
                oc.iqBalance = tree->exists(rf / "iq_balance" / "enable") || tree->exists(fe / "iq_balance" / "enable");
            } catch (const std::exception&) {}
            impl_->oc = oc;
        }
        // ★ The reference first (before any tuning), then the corrections; the bandwidth rides setSampleRate below.
        applyOptionsLocked(/*atOpen=*/true);
    } catch (const std::exception& e) {
        /* ★★ A CLONE'S FPGA LOAD FAILING is said as what to do (upload its maker's image, and which file), not as
         *    UHD's internals; anything else keeps UHD's own words. Either way it reaches the radio's status. */
        std::string advice = usrpcaps::cloneFpgaAdvice(e.what(), product);
        if (advice.empty()) advice = usrpcaps::busyAdvice(e.what(), false);
        err = advice.empty() ? std::string("USRP: ") + e.what() : advice;
        impl_->usrp.reset();
        return false;
    }
    open_ = true;
    if (!setSampleRate(sampleRateHz)) { err = "USRP: the sample rate was refused"; close(); return false; }
    setFrequency(centreHz);
    {   // ★★ b101 at open the gain is written HERE, before the stream (as it always was) — not posted to the worker
        const int g0 = gainTenthDb < 0 && !hasAgc_ ? 0 : gainTenthDb;
        agcOn_ = g0 < 0 && hasAgc_;
        if (!agcOn_) gainTenth_ = usrpcaps::nearestGain(gains_, g0 < 0 ? 0 : g0);
        writeGain(g0);
    }
    std::fprintf(stderr, "VibeServer: USRP %s (%s) open — USB %d, %.3f MS/s, %s, %zu channel(s), images from %s\n",
                 model_.c_str(), serial_.c_str(), usbSpeed_, impl_->rate / 1e6, impl_->port.socket.c_str(),
                 impl_->nChans, fw.substr(0, fw.find_last_of('/')).c_str());
    {
        std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
        const auto& oc = impl_->oc;
        std::string cs, ts;
        for (const auto& x : oc.clockSources) cs += (cs.empty() ? "" : "/") + x;
        for (const auto& x : oc.timeSources)  ts += (ts.empty() ? "" : "/") + x;
        std::fprintf(stderr, "VibeServer: USRP options — clock %s [%s], time %s [%s], GPSDO %s, DC offset %s, IQ balance %s, "
                             "analogue bandwidth %s (%.3f-%.3f MHz)\n",
                     impl_->opts.clock.empty() ? "internal" : impl_->opts.clock.c_str(), cs.empty() ? "no choice" : cs.c_str(),
                     impl_->opts.time.empty() ? "internal" : impl_->opts.time.c_str(), ts.empty() ? "no choice" : ts.c_str(),
                     oc.gpsdo ? "fitted" : "none", oc.dcOffset ? (impl_->dcOn ? "auto" : "off") : "n/a",
                     oc.iqBalance ? (impl_->iqOn ? "auto" : "off") : "n/a",
                     !oc.bwAdjustable ? "fixed by the radio" : impl_->opts.rxBwHz > 0 ? "fixed" : "AUTO", oc.bwLo / 1e6, oc.bwHi / 1e6);
        if (!impl_->note.empty()) std::fprintf(stderr, "VibeServer: USRP: %s\n", impl_->note.c_str());
    }
    if (usbSpeed_ > 0 && usbSpeed_ < 3)   // ★★ b101 the same words the Setup page shows (vibe_usrp_caps.h usbNote)
        std::fprintf(stderr, "VibeServer: USRP: %s%s\n",
                     usrpcaps::usbNote(usbSpeed_, rates_.empty() ? 8e6 : (double)rates_.back()).c_str(),
                     usrpcaps::linkCapApplies(usbSpeed_) ? " (a step-down remembered for this link is in force)" : "");
    return true;
}

bool UsrpSource::rebuildStream(std::string& err) {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    if (!impl_->usrp) { err = "not open"; return false; }
    try {
        impl_->rx.reset();
        /* ★★★ 12-18 ON A GPU SERVER THE WIRE'S int16 COMES THROUGH UNTOUCHED (host sc16) and the GPU converts it, as the
         *  RX888's raw samples go to the GPU (Stuart: "the GPU needs to handle the whole ingest … like the RX888 on the
         *  Air"). Otherwise host float, wire int16 — UHD's SIMD converter does the step on the CPU. */
        bool s16 = false;
#if defined(VIBE_GPU_FRONT_BUILD)
        s16 = vibedsp::gpufront::enabled();
#endif
        impl_->s16.store(s16);
        uhd::stream_args_t sa(s16 ? "sc16" : "fc32", "sc16");
        sa.channels = { impl_->port.chan };
        impl_->rx = impl_->usrp->get_rx_stream(sa);
    } catch (const std::exception& e) { err = std::string("USRP stream: ") + e.what(); return false; }
    return true;
}

bool UsrpSource::start(std::string& err) {
    if (!open_) { err = "not open"; return false; }
    /* ★★ A RECV THREAD THAT DIED IS NOT A RUNNING STREAM (V12, 2026-11-04). A recv() exception ends the thread but left
     *    `run` set, so every start() after it — a rate change, a port change, the watchdog's shallow restart — answered
     *    "already running" and did nothing; only stop() (which the watchdog happens to call first) could clear it. Now a
     *    start() on a dead thread stops it properly (stream command, join, drain) and starts afresh. */
    if (impl_->run.load()) {
        if (!impl_->rxEnded.load()) return true;
        std::fprintf(stderr, "VibeServer: USRP: the receive thread had stopped — restarting the stream\n");
        stop();
    }
    if (!rebuildStream(err)) return false;
    impl_->rxEnded.store(false);
    wantStreaming_ = true;
    impl_->run.store(true);
    {
        std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
        try {
            uhd::stream_cmd_t cmd(uhd::stream_cmd_t::STREAM_MODE_START_CONTINUOUS);
            cmd.stream_now = true;
            impl_->rx->issue_stream_cmd(cmd);
        } catch (const std::exception& e) { impl_->run.store(false); err = std::string("USRP start: ") + e.what(); return false; }
    }
    raiseUsbThreads(threadsBefore_);   // ★★★ 12-18 UHD/libusb USB threads on the IQ rung — see raiseUsbThreads
    impl_->thr = std::thread([this] {
        /* ★★★ THE IQ RUNG — the same one every other radio's USB thread takes (vibeIqThread): above spectrum and
         *     decoders, below audio and the network (Network > Audio > Spectrum > Decoders). */
        vibeIqThread("vibe-usrp");
        struct Ended { std::atomic<bool>& f; ~Ended() { f.store(true); } } ended{impl_->rxEnded};   // ★ however it leaves
        uhd::rx_streamer::sptr rx;
        { std::lock_guard<std::recursive_mutex> lk(impl_->mtx); rx = impl_->rx; }
        if (!rx) return;
        /* ★★ ~5 ms A HAND-OFF, SIZED TO THE RATE (V12, 2026-11-03 — the wide rates). One packet's worth (~2000 samples)
         *  per recv was 15 000 hand-offs a second at 30.72 MS/s, each a queue push and a whole DSP-loop iteration (its
         *  lock, its ticks, the capture cleaner's call) — overhead that grows with the rate and buys nothing. recv() fills
         *  the buffer across packets (one_packet false), so a bigger buffer is simply fewer, larger hand-offs. Bounded:
         *  at most 262144 samples (2 MB), never fewer than one packet. */
        const size_t pkt = std::max<size_t>(rx->get_max_num_samps(), 1024);
        const size_t want = impl_->rate > 0 ? (size_t)(impl_->rate * 0.005) : pkt;
        const size_t maxN = std::max(pkt, std::min<size_t>(want, 262144));
        // ★ 12-18 PROVE THE PACKET SIZE (Stuart: "increasing the data packet size over USB") — 4086 samples = the 16360-byte
        //   USB 3 maximum in force; ~2040 = UHD's 8176-byte default (a USB 2 link, or the owner's own recv_frame_size)
        std::fprintf(stderr, "VibeServer: USRP USB packets of %zu samples (%zu bytes on the wire), %zu-sample hand-offs\n",
                     rx->get_max_num_samps(), rx->get_max_num_samps() * 4 + 16, maxN);
        /* ★★★ THE OVER-BUFFER (Stuart, 2026-11-14: "can we make an over buffer?"). recv() writes straight into a slot of
         *  the ring and this thread goes straight back to recv(); the DSP hand-off runs on its own thread (below). ~100 ms
         *  of slots, at most 64 MB (56 MS/s: 21 slots of 2 MB). The radio is never kept waiting by the DSP. */
        const double slotSecs = impl_->rate > 0 ? double(maxN) / impl_->rate : 0.005;
        const size_t bytesPerSlot = maxN * 2 * sizeof(float);
        size_t nSlots = (size_t)std::ceil(0.1 / std::max(slotSecs, 1e-4));
        nSlots = std::max<size_t>(4, std::min<size_t>(nSlots, std::max<size_t>(4, (64u << 20) / bytesPerSlot)));
        impl_->ring.init(nSlots, maxN * 2);
        impl_->buf.assign(pkt * 2, 0.0f);   // ★ only stop()'s drain uses this now
        std::fprintf(stderr, "VibeServer: USRP: receive over-buffer %zu x %.1f ms (%.0f MB)\n",
                     nSlots, slotSecs * 1e3, double(nSlots * bytesPerSlot) / 1048576.0);
        impl_->handThr = std::thread([this] {
            vibeIqThread("vibe-usrp-hand");
            const float* data = nullptr; size_t n = 0; uint64_t holes = 0;
#if defined(VIBE_GPU_FRONT_BUILD)
            std::unique_ptr<vibedsp::gpufront::S16> gpu;
            bool gpuTried = false;
#endif
            std::vector<float> cpuConv;   // ★ the CPU's conversion, only when the GPU is unavailable / has failed
            while (impl_->run.load(std::memory_order_relaxed)) {
                if (!impl_->ring.pop(data, n, holes, 200)) continue;
                // ★ the hole is counted just BEFORE the block after it, so the sink's takeOverflows() marks that block
                if (holes) { impl_->overflows.fetch_add(holes, std::memory_order_relaxed);
                             impl_->overflowsTotal.fetch_add(holes, std::memory_order_relaxed); }
                if (sink_ && n) {
                    if (impl_->s16.load(std::memory_order_relaxed)) {
                        const int16_t* raw = reinterpret_cast<const int16_t*>(data);
                        const float* f = nullptr;
#if defined(VIBE_GPU_FRONT_BUILD)
                        if (!gpuTried) {
                            gpuTried = true; gpu = vibedsp::gpufront::makeS16();
                            std::fprintf(stderr, "VibeServer: USRP: the int16 → float ingest %s\n", gpu ? "on the GPU" : "on the CPU (no GPU kernel)");
                        }
                        if (gpu && gpu->process(raw, (int)n, &f) != (int)n) { gpu.reset(); f = nullptr; }
#endif
                        if (!f) {
                            cpuConv.resize(2 * n);
                            for (size_t i = 0; i < 2 * n; ++i) cpuConv[i] = (float)raw[i] * (1.0f / 32768.0f);
                            f = cpuConv.data();
                        }
                        sink_(f, (int)n);
                        if (impl_->vagc.load(std::memory_order_relaxed)) vagcMeasureS16(raw, n);
                    } else {
                        sink_(data, (int)n);
                        if (impl_->vagc.load(std::memory_order_relaxed)) vagcMeasureF32(data, n);
                    }
                }
                impl_->ring.release();
            }
        });
        uhd::rx_metadata_t md;
        uint64_t lastFull = 0;
        while (impl_->run.load(std::memory_order_relaxed)) {
            /* ★★★ THE BUFFER ITSELF, NEVER &pointer (the first real B210, 2026-11-03 — found by the memory-check build:
             *     "SEGV … usrp_source.cpp:353", every start, within a second). recv() takes uhd::ref_vector<void*>, and its
             *     one-pointer constructor treats ITS ARGUMENT as the channel's buffer: given `&bp` (a void**) it took the
             *     address of the local `bp` as the buffer and wrote each block of samples over this thread's STACK —
             *     smashing the locals (the streamer's shared_ptr among them) and the heap beside them. The float*
             *     goes straight in. */
            float* const bp = impl_->ring.acquire();
            size_t n = 0;
            try { n = rx->recv(bp, maxN, md, 0.2); }
            catch (const std::exception& e) { std::fprintf(stderr, "VibeServer: USRP recv: %s\n", e.what()); break; }
            if (md.error_code == uhd::rx_metadata_t::ERROR_CODE_OVERFLOW) { impl_->ring.noteHole(); continue; }
            if (md.error_code == uhd::rx_metadata_t::ERROR_CODE_TIMEOUT) continue;
            if (md.error_code != uhd::rx_metadata_t::ERROR_CODE_NONE) continue;
            if (n == 0) continue;
            // ★ Liveness before the drop — this buffer proves the radio is alive whether or not we keep it.
            impl_->lastRx.store(nowSecsMono(), std::memory_order_relaxed);
            if (impl_->paused.load(std::memory_order_relaxed)) continue;
            impl_->ring.commit(n, 0);
            const uint64_t full = impl_->ring.fullDrops();
            if (full != lastFull && (full & (full - 1)) == 0)   // ★ 1, 2, 4, 8 … — the owner's log, never a flood
                std::fprintf(stderr, "VibeServer: USRP: the DSP fell a whole over-buffer behind — %llu blocks dropped\n",
                             (unsigned long long)full);
            lastFull = full;
        }
    });
    return true;
}

void UsrpSource::stop() {
    wantStreaming_ = false;
    if (!impl_->run.exchange(false)) {
        impl_->ring.stop();
        if (impl_->thr.joinable()) impl_->thr.join();
        if (impl_->handThr.joinable()) impl_->handThr.join();
        return;
    }
    {
        std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
        try {
            if (impl_->rx) impl_->rx->issue_stream_cmd(uhd::stream_cmd_t(uhd::stream_cmd_t::STREAM_MODE_STOP_CONTINUOUS));
        } catch (const std::exception&) {}
    }
    impl_->ring.stop();
    if (impl_->thr.joinable()) impl_->thr.join();
    if (impl_->handThr.joinable()) impl_->handThr.join();
    // ★ Drain what is in flight, so a restart does not begin with a stale buffer and an overflow.
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    if (impl_->rx) {
        try {
            uhd::rx_metadata_t md; float* const bp = impl_->buf.data();   // ★ the buffer itself — see the loop above
            const size_t maxN = impl_->buf.size() / 2;
            for (int i = 0; i < 50 && maxN && impl_->rx->recv(bp, maxN, md, 0.01) > 0; i++) {}
        } catch (const std::exception&) {}
    }
}

void UsrpSource::close() {
    stop();
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    impl_->rx.reset();
    impl_->usrp.reset();
    impl_->oc = usrpcaps::OptionCaps{};   // ★ capabilities belong to an OPEN radio; the owner's options are kept
    impl_->refL = impl_->gpsL = -1; impl_->sensAt = -1e9;
    open_ = false;
}

void UsrpSource::setFrequency(double hz) {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    if (!impl_->usrp) return;
    if (fmax_ > 0) hz = std::min(std::max(hz, fmin_), fmax_);
    try { impl_->usrp->set_rx_freq(uhd::tune_request_t(hz), impl_->port.chan); impl_->centre = hz; }
    catch (const std::exception& e) { std::fprintf(stderr, "VibeServer: USRP tune %.0f Hz: %s\n", hz, e.what()); }
}

uint32_t UsrpSource::nearestRate(double hz) const { return usrpcaps::nearestRate(rates_, hz, usrpcaps::thisHost()); }

bool UsrpSource::setSampleRate(double hz) {
    const uint32_t r = nearestRate(hz);
    if (!r) return false;
    const bool wasRunning = impl_->run.load();
    if (wasRunning) stop();
    bool ok = false;
    {
        std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
        if (!impl_->usrp) return false;
        try {
            const size_t c = impl_->port.chan;
            impl_->usrp->set_rx_rate((double)r, c);
            impl_->rate = impl_->usrp->get_rx_rate(c);
            /* ★ The analogue filter follows the rate (AUTO): the AD9361's RX bandwidth set to the span, so nothing
             *   outside what is drawn folds in. UHD clips it to the part's own range (about 200 kHz – 56 MHz).
             * ★ V12: or the owner's fixed figure, when this radio's range allows it (usrpcaps::bwFor). */
            try { impl_->usrp->set_rx_bandwidth(usrpcaps::bwFor(impl_->opts, impl_->rate, impl_->oc), c); } catch (const std::exception&) {}
            ok = true;
        } catch (const std::exception& e) { std::fprintf(stderr, "VibeServer: USRP rate %u: %s\n", r, e.what()); }
    }
    if (wasRunning) { std::string e; start(e); }
    return ok;
}

/* ★★★ b101 POSTED, NOT WRITTEN ON THE CALLER (2026-12-04, vibe_gain_worker.h). The shim calls this holding modeMtx, which the
 *  DSP thread takes once per buffer, and set_rx_gain / set_rx_agc are control transfers to the AD9361 — a slow one was
 *  DSP time lost with the IQ queue filling behind it. What was asked is recorded now (the slider and hwinfo read it at
 *  once); "vibe-usrp-gain" makes the calls, the latest wins, under impl_->mtx (which close() also takes). */
void UsrpSource::setGainTenthDb(int tenthDb) {
    if (tenthDb < 0 && hasAgc_) agcOn_ = true;
    else { agcOn_ = false; gainTenth_ = gains_.empty() ? (tenthDb < 0 ? 0 : tenthDb) : usrpcaps::nearestGain(gains_, tenthDb < 0 ? 0 : tenthDb); }
    impl_->gain.post(0, [this, tenthDb] { writeGain(tenthDb); });
}

/* ★★★ 12-19 VibeAGC (vibe_usrp_vibeagc.h) */
bool UsrpSource::vagcWanted() {
    static const bool hw = [] { const char* e = std::getenv("VIBE_USRP_HWAGC"); return e && e[0] == '1'; }();
    return !hw;
}
void UsrpSource::vagcMeasureF32(const float* d, size_t n) {
    if ((++impl_->vBufN & 3u) != 0u) { vagcWindow(); return; }   // ★ one buffer in four: the peak and the rail need no more
    float pk = impl_->vPk; uint64_t rails = 0;
    for (size_t i = 0; i < 2 * n; ++i) { const float a = std::fabs(d[i]); if (a > pk) pk = a; if (a >= 0.999f) ++rails; }
    impl_->vPk = pk; impl_->vRails += rails; impl_->vTotal += 2 * n;
    vagcWindow();
}
void UsrpSource::vagcMeasureS16(const int16_t* d, size_t n) {
    if ((++impl_->vBufN & 3u) != 0u) { vagcWindow(); return; }
    int pk = int(impl_->vPk * 32768.0f); uint64_t rails = 0;
    for (size_t i = 0; i < 2 * n; ++i) { const int a = d[i] < 0 ? -int(d[i]) : int(d[i]); if (a > pk) pk = a; if (a >= 32736) ++rails; }
    impl_->vPk = pk / 32768.0f; impl_->vRails += rails; impl_->vTotal += 2 * n;
    vagcWindow();
}
/** The hand thread, every buffer: at the end of a window, judge it and post any step to the gain thread. */
void UsrpSource::vagcWindow() {
    const double now = nowSecsMono();
    if (impl_->vagcReset.exchange(false)) {
        impl_->vloop.reset(now); impl_->vPk = 0; impl_->vRails = impl_->vTotal = 0; impl_->vWinAt = now; return;
    }
    if (impl_->vWinAt == 0) impl_->vWinAt = now;
    if (now - impl_->vWinAt < vibeusrpagc::kWinS || impl_->vTotal == 0) return;
    const double pkDb = impl_->vPk > 0 ? 20.0 * std::log10(impl_->vPk) : -99.0;
    const double rf = double(impl_->vRails) / double(impl_->vTotal);
    impl_->vLogPk = std::max(impl_->vLogPk, pkDb);
    if (impl_->vLogAt == 0) impl_->vLogAt = now;
    if (now - impl_->vLogAt >= 60.0) {
        std::fprintf(stderr, "VibeServer: USRP VibeAGC: holding %.0f dB (loudest peak in the last minute %.1f dBFS; it steps above "
                             "-4 or under -16, or on clipping)\n", gainTenth_.load() / 10.0, impl_->vLogPk);
        impl_->vLogAt = now; impl_->vLogPk = -200;
    }
    impl_->vPk = 0; impl_->vRails = impl_->vTotal = 0; impl_->vWinAt = now;
    if (gains_.empty()) return;
    const int cur = gainTenth_.load();
    const auto st = impl_->vloop.tick(now, pkDb, rf, cur, gains_.front(), gains_.back());
    if (st.tenth < 0) return;
    const int g = usrpcaps::nearestGain(gains_, st.tenth);
    if (g == cur) return;
    gainTenth_ = g;
    std::fprintf(stderr, "VibeServer: USRP VibeAGC: %.0f -> %.0f dB (%s; peak %.1f dBFS, rail %.4f %%)\n",
                 cur / 10.0, g / 10.0, st.why, pkDb, rf * 100.0);
    impl_->gain.post(0, [this, g] {
        std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
        if (!impl_->usrp || !agcOn_.load() || !impl_->vagc.load()) return;   // ★ the owner took the gain meanwhile
        try { impl_->usrp->set_rx_gain(g / 10.0, impl_->port.chan); }
        catch (const std::exception& e) { std::fprintf(stderr, "VibeServer: USRP VibeAGC gain: %s\n", e.what()); }
    });
}

void UsrpSource::setGainLandedHook(std::function<void()> landed) { impl_->gain.setLanded(std::move(landed)); }

void UsrpSource::writeGain(int tenthDb) {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    if (!impl_->usrp) return;
    const size_t c = impl_->port.chan;
    try {
        if (tenthDb < 0 && hasAgc_) {
            if (vagcWanted()) {   // ★★★ 12-19 AUTO = VibeAGC: the chip's AGC off, our fixed gain, our loop
                if (impl_->hwAgcOn) { impl_->usrp->set_rx_agc(false, c); impl_->hwAgcOn = false; }
                int g = gainTenth_.load();
                if (!impl_->vagc.load()) g = usrpcaps::nearestGain(gains_, g > 0 ? g : int(vibeusrpagc::kStartDb * 10));
                gainTenth_ = g;
                impl_->usrp->set_rx_gain(g / 10.0, c);
                if (!impl_->vagc.exchange(true)) {
                    impl_->vagcReset.store(true);
                    std::fprintf(stderr, "VibeServer: USRP VibeAGC: AUTO is ours — the AD9361's AGC off, starting at %.0f dB\n", g / 10.0);
                }
                return;
            }
            impl_->usrp->set_rx_agc(true, c);
            impl_->hwAgcOn = true;
            return;
        }
        impl_->vagc.store(false);
        if (hasAgc_ && impl_->hwAgcOn) { impl_->usrp->set_rx_agc(false, c); impl_->hwAgcOn = false; }
        const int g = usrpcaps::nearestGain(gains_, tenthDb < 0 ? 0 : tenthDb);
        impl_->usrp->set_rx_gain(g / 10.0, c);
    } catch (const std::exception& e) { std::fprintf(stderr, "VibeServer: USRP gain: %s\n", e.what()); }
}

std::string UsrpSource::antenna() const {
    if (antennas_.empty()) return "";
    return usrpcaps::portLabel(impl_->port.chan, impl_->nChans, impl_->port.socket);
}

/* ★★★ A PORT CHANGE ON A RUNNING RADIO IS DONE THE WAY AN OPEN DOES IT (V12, 2026-11-03 — a tester's B210 clone: "I see
 *     it in the menu, but selecting does not work"; after a restart the same port worked).
 *  What the live path did differently from start-up, and what this now does instead:
 *   1. ★ A SOCKET change (RX2 <-> TX/RX on one channel) went to set_rx_antenna UNDER THE RUNNING STREAMER and nothing
 *      else. On the B2xx the socket is an RF switch driven by the FPGA's ATR registers (b200_impl::update_atrs), and
 *      the cases that work — a cold open after a restart, an idle release taken back — set the port before (or while
 *      re-creating) the streamer (get_rx_stream -> update_enables -> update_atrs). So the stream is now stopped and
 *      released, the port set, the radio re-tuned on it, and the stream made again: one path, the proven one.
 *   2. ★ A CHANNEL move (A <-> B on a B210) ran its whole re-statement — antenna, rate, bandwidth, tune, gain — in ONE
 *      try block, so the first refusal skipped every later step and the new channel came up on UHD's defaults (not
 *      tuned, no gain). At start-up the open sequence and the landing tune that follow re-state the same things and
 *      hid it; live, nothing came after. Each step now stands on its own and says what failed.
 *   3. ★ And the radio is ASKED which socket it is on afterwards (get_rx_antenna), so the journal says what the
 *      hardware reports rather than what was requested.
 *  Costs one short gap in the IQ on a deliberate port change — the gap a channel move always had. Choosing the port
 *  already in use never restarts anything (applyDesiredDsp re-states the saved port after every open). */
bool UsrpSource::setAntenna(const std::string& label) {
    usrpcaps::Port want;
    if (!usrpcaps::portFor(impl_->ports, impl_->nChans, label, want)) return false;
    {
        std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
        if (!impl_->usrp) return false;
        if (want.chan == impl_->port.chan && want.socket == impl_->port.socket) {
            // ★ Already there by our account — tell the radio anyway (cheap, no stream change); never a restart.
            try { impl_->usrp->set_rx_antenna(want.socket, want.chan); } catch (const std::exception&) {}
            return true;
        }
    }
    const bool chanMoves = want.chan != impl_->port.chan;
    const bool wasRunning = impl_->run.load();
    if (wasRunning) stop();
    {
        std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
        if (!impl_->usrp) return false;
        // ★ Release the old streamer before anything is set: UHD counts a live streamer's channel as streaming
        //   (max_chan_count, update_enables), so the old channel must not still be "on" while the new one is set up.
        impl_->rx.reset();
        impl_->port = want;
        const size_t c = want.chan;
        auto step = [&](const char* what, const std::function<void()>& fn) {
            try { fn(); }
            catch (const std::exception& e) { std::fprintf(stderr, "VibeServer: USRP %s for %s: %s\n", what, label.c_str(), e.what()); }
        };
        step("antenna", [&] { impl_->usrp->set_rx_antenna(want.socket, c); });
        if (chanMoves) {
            // ★ The other channel starts from nothing: put rate, bandwidth, gain and the corrections back on IT.
            step("rate", [&] { impl_->usrp->set_rx_rate(impl_->rate, c); });
            step("bandwidth", [&] { impl_->usrp->set_rx_bandwidth(usrpcaps::bwFor(impl_->opts, impl_->rate, impl_->oc), c); });
            step("gain", [&] {
                // ★★★ 12-19 AUTO is VibeAGC here too. This used to switch the chip's AGC ON for the new channel while our
                //   loop went on owning the gain: UHD then ignored every write ("AGC enabled for channel 1. Setting will
                //   be ignored"), and the loop walked its figure to 0 dB without moving anything (Stuart's B210, 17:11).
                if (agcOn_ && hasAgc_ && !vagcWanted()) { impl_->usrp->set_rx_agc(true, c); impl_->hwAgcOn = true; }
                else { if (hasAgc_) { impl_->usrp->set_rx_agc(false, c); impl_->hwAgcOn = false; }
                       impl_->usrp->set_rx_gain(gainTenth_.load() / 10.0, c); }
            });
            // ★ The owner's corrections, on the new channel too (only where the radio has the switch).
            if (impl_->oc.dcOffset)  step("DC offset",  [&] { impl_->usrp->set_rx_dc_offset(impl_->opts.dcOffset, c); });
            if (impl_->oc.iqBalance) step("IQ balance", [&] { impl_->usrp->set_rx_iq_balance(impl_->opts.iqBalance, c); });
        }
        // ★★ 12-19 Another port is another aerial: in AUTO the loop starts afresh from its mid-range gain. Carrying the old
        //   aerial's figure over meant climbing 1 dB every 10 s — minutes, from a hot aerial to a quiet one.
        if (agcOn_ && impl_->vagc.load()) step("VibeAGC start", [&] {
            const int g = usrpcaps::nearestGain(gains_, int(vibeusrpagc::kStartDb * 10));
            gainTenth_ = g;
            impl_->usrp->set_rx_gain(g / 10.0, c);
            impl_->vagcReset.store(true);
            std::fprintf(stderr, "VibeServer: USRP VibeAGC: a new port — starting again at %.0f dB\n", g / 10.0);
        });
        // ★ Re-tuned on every port change: the front end's band and LO follow a tune, on whichever channel is now in use.
        if (impl_->centre > 0) step("tune", [&] { impl_->usrp->set_rx_freq(uhd::tune_request_t(impl_->centre), c); });
        std::string now;
        try { now = impl_->usrp->get_rx_antenna(c); } catch (const std::exception&) {}
        std::fprintf(stderr, "VibeServer: USRP RX port -> %s (the radio reports %s on channel %c)\n", label.c_str(),
                     now.empty() ? "nothing" : now.c_str(), (char)('A' + (c < 26 ? c : 25)));
    }
    if (wasRunning) {
        std::string e;
        if (!start(e)) std::fprintf(stderr, "VibeServer: USRP stream after the port change: %s\n", e.c_str());
    }
    return true;
}

uint64_t UsrpSource::takeOverflows() { return impl_->overflows.exchange(0, std::memory_order_relaxed); }
uint64_t UsrpSource::overflowsTotal() const { return impl_ ? impl_->overflowsTotal.load(std::memory_order_relaxed) : 0; }
double UsrpSource::rateHz() const { return impl_ ? impl_->rate : 0; }

double UsrpSource::secondsSinceLastRx() const {
    const double t = impl_->lastRx.load(std::memory_order_relaxed);
    return t <= 0 ? 1e9 : nowSecsMono() - t;
}

void UsrpSource::setPaused(bool paused) { impl_->paused.store(paused, std::memory_order_relaxed); }

// ── ★ V12 the owner's options ─────────────────────────────────────────────────────────────────────────────────
void UsrpSource::applyOptionsLocked(bool atOpen) {
    if (!impl_->usrp) return;
    auto& u = *impl_->usrp;
    const auto& o  = impl_->opts;
    const auto& oc = impl_->oc;
    const size_t c = impl_->port.chan;
    std::string notes;
    auto addNote = [&](const std::string& s) { if (s.empty()) return; if (!notes.empty()) notes += "; "; notes += s; };

    /* ★★ THE REFERENCE. Refused in words when the radio did not list it (refuseSource); a mini cannot take external
     *    for both (refuseCombination). Only touched where the radio offers a choice at all — a radio with one source
     *    is never written to. Time first unless it is going external, so a mini never passes through the one pairing
     *    UHD refuses. */
    std::string clk = o.clock.empty() ? "internal" : o.clock;
    std::string tim = o.time.empty() ? "internal" : o.time;
    { const std::string r = usrpcaps::refuseSource(o.clock, oc.clockSources, "reference clock"); if (!r.empty()) { addNote(r); clk = "internal"; } }
    { const std::string r = usrpcaps::refuseSource(o.time, oc.timeSources, "time source"); if (!r.empty()) { addNote(r); tim = "internal"; } }
    { const std::string r = usrpcaps::refuseCombination(model_, clk, tim); if (!r.empty()) { addNote(r); tim = "internal"; } }
    bool clockMoved = false;
    auto setClock = [&] {
        if (oc.clockSources.empty()) return;
        try {
            if (u.get_clock_source(0) != clk) { u.set_clock_source(clk, 0); clockMoved = true; }
        } catch (const std::exception& e) {
            addNote(std::string("the radio refused ") + usrpcaps::sourceWords(clk) + " as its reference clock (" + e.what() + ")");
            try { u.set_clock_source("internal", 0); } catch (const std::exception&) {}
        }
    };
    auto setTime = [&] {
        if (oc.timeSources.empty()) return;
        try {
            if (u.get_time_source(0) != tim) u.set_time_source(tim, 0);
        } catch (const std::exception& e) {
            addNote(std::string("the radio refused ") + usrpcaps::sourceWords(tim) + " as its time source (" + e.what() + ")");
            try { u.set_time_source("internal", 0); } catch (const std::exception&) {}
        }
    };
    if (tim == "external") { setClock(); setTime(); } else { setTime(); setClock(); }

    /* ★ The AD9361's automatic corrections — where the radio has the switch. A switch-off asked of a radio without
     *   one is said; leaving them at UHD's default (on) needs no words. */
    impl_->dcOn = impl_->iqOn = false;
    if (oc.dcOffset) { try { u.set_rx_dc_offset(o.dcOffset, c); impl_->dcOn = o.dcOffset; } catch (const std::exception& e) { addNote(std::string("DC offset: ") + e.what()); } }
    else if (!o.dcOffset) addNote("this radio has no automatic DC-offset switch");
    if (oc.iqBalance) { try { u.set_rx_iq_balance(o.iqBalance, c); impl_->iqOn = o.iqBalance; } catch (const std::exception& e) { addNote(std::string("IQ balance: ") + e.what()); } }
    else if (!o.iqBalance) addNote("this radio has no automatic IQ-balance switch");

    // ★ The analogue bandwidth. At open the rate is not set yet — setSampleRate applies it there.
    addNote(usrpcaps::refuseBw(o.rxBwHz, oc));
    if (!atOpen && impl_->rate > 0) {
        try { u.set_rx_bandwidth(usrpcaps::bwFor(o, impl_->rate, oc), c); } catch (const std::exception& e) { addNote(std::string("bandwidth: ") + e.what()); }
    }
    // ★ A new reference moves the LO's synthesiser: re-tune so it relocks against it (open tunes after this anyway).
    if (clockMoved && !atOpen && impl_->centre > 0) {
        try { u.set_rx_freq(uhd::tune_request_t(impl_->centre), c); } catch (const std::exception&) {}
    }
    impl_->note = notes;
    impl_->sensAt = -1e9;   // ★ the lock state changes with the reference: read it afresh
}

void UsrpSource::setOptions(const usrpcaps::Options& o) {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    const bool same = impl_->opts == o;
    impl_->opts = o;
    if (!impl_->usrp || same) return;
    applyOptionsLocked(/*atOpen=*/false);
    const std::string bw = o.rxBwHz > 0 ? std::to_string((long long)o.rxBwHz) + " Hz" : std::string("AUTO");
    std::fprintf(stderr, "VibeServer: USRP options applied — clock %s, time %s, DC offset %s, IQ balance %s, bandwidth %s%s%s\n",
                 o.clock.empty() ? "internal" : o.clock.c_str(), o.time.empty() ? "internal" : o.time.c_str(),
                 o.dcOffset ? "auto" : "off", o.iqBalance ? "auto" : "off", bw.c_str(),
                 impl_->note.empty() ? "" : " — ", impl_->note.c_str());
}

usrpcaps::Options UsrpSource::options() const {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    return impl_->opts;
}

usrpcaps::OptionCaps UsrpSource::optionCaps() const {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    return impl_->oc;
}

void UsrpSource::fillOptionView(usrpcaps::CapsView& v) const {
    std::lock_guard<std::recursive_mutex> lk(impl_->mtx);
    v.oc = impl_->oc;
    v.optionsNote = impl_->note;
    v.dcOffsetOn = impl_->dcOn; v.iqBalanceOn = impl_->iqOn;
    v.rxBwAuto = !(impl_->opts.rxBwHz > 0 && usrpcaps::refuseBw(impl_->opts.rxBwHz, impl_->oc).empty());
    if (!impl_->usrp) return;
    auto& u = *impl_->usrp;
    const size_t c = impl_->port.chan;
    try { if (!impl_->oc.clockSources.empty()) v.clock = u.get_clock_source(0); } catch (const std::exception&) {}
    try { if (!impl_->oc.timeSources.empty())  v.time  = u.get_time_source(0); }  catch (const std::exception&) {}
    try { v.rxBwHz = u.get_rx_bandwidth(c); } catch (const std::exception&) {}
    /* ★★ THE LOCK STATE — ref_locked only when the reference is not the internal one (on an internal reference the
     *    sensor reports the external-lock PLL, which means nothing there), gps_locked only with a GPSDO fitted.
     *    Cached ~3 s: each read is a USB control transfer, the GPSDO's a UART query. */
    const double now = nowSecsMono();
    if (now - impl_->sensAt > 3.0) {
        impl_->sensAt = now;
        impl_->refL = impl_->gpsL = -1;
        std::string clk; try { clk = u.get_clock_source(0); } catch (const std::exception&) {}
        if (impl_->oc.refSensor && !clk.empty() && clk != "internal")
            try { impl_->refL = u.get_mboard_sensor("ref_locked", 0).to_bool() ? 1 : 0; } catch (const std::exception&) {}
        if (impl_->oc.gpsdo)
            try { impl_->gpsL = u.get_mboard_sensor("gps_locked", 0).to_bool() ? 1 : 0; } catch (const std::exception&) {}
    }
    v.refLocked = impl_->refL; v.gpsLocked = impl_->gpsL;
}

}  // namespace vibe
#endif  // VIBE_HAVE_USRP
