// icom_transport.cpp — see icom_transport.h. ★ Read §3.3 of docs/ICOM-SUPPORT-PLAN.md before
// changing the ORDER of anything in open(): the order is the safety property.
#include "icom_transport.h"
#include "icom_models.h"
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#if __has_include(<libusb.h>)
#  include <libusb.h>
#  define VIBE_ICOM_LIBUSB 1
#endif
#if defined(__unix__) || defined(__APPLE__)
#  include <fcntl.h>
#  include <poll.h>
#  include <sys/ioctl.h>
#  include <termios.h>
#  include <unistd.h>
#  define VIBE_ICOM_TTY 1
#endif

namespace icom {

namespace {

constexpr uint16_t kSilabsVid = 0x10c4;
constexpr uint16_t kCp2102Pid = 0xea60;   // CP2102/CP2109 — the IC-7300's
constexpr uint16_t kCp2105Pid = 0xea70;   // dual CP2105 — some later Icoms [unverified]
constexpr uint16_t kIcomVid   = 0x0c26;   // native-USB Icoms [unverified per model]
// ★★ A TEF6686's ESP32 ("serialfd:", Android only): the WCH CH340/CH341 most boards carry. The CH9102 (1a86:55d4) and an
//    ESP32-S3's own USB (303a:…) are CDC-ACM and take the CDC path.
constexpr uint16_t kWchVid    = 0x1a86;
inline bool isCh34x(uint16_t vid, uint16_t pid) { return vid == kWchVid && (pid == 0x7523 || pid == 0x5523); }

#if VIBE_ICOM_LIBUSB
std::string portPath(libusb_device* d) {
    uint8_t ports[8]; const int n = libusb_get_port_numbers(d, ports, 8);
    std::string s = "usb:" + std::to_string(libusb_get_bus_number(d)) + "-";
    for (int i = 0; i < n; i++) { if (i) s += "."; s += std::to_string(ports[i]); }
    return s;
}
/** The device's serial WITHOUT touching it where we can (Linux sysfs), else a bare open. */
std::string readSerial(libusb_device* d, const libusb_device_descriptor& dd) {
#if defined(__linux__)
    const std::string p = "/sys/bus/usb/devices/" + portPath(d).substr(4) + "/serial";   // "usb:1-1.2" → 1-1.2
    if (FILE* f = std::fopen(p.c_str(), "r")) {
        char buf[128] = {0};
        const bool got = std::fgets(buf, sizeof buf, f) != nullptr;
        std::fclose(f);
        if (got) { std::string s(buf); while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back(); return s; }
    }
#endif
    if (!dd.iSerialNumber) return "";
    libusb_device_handle* h = nullptr;
    if (libusb_open(d, &h) != 0 || !h) return "";
    unsigned char buf[128] = {0};
    const int n = libusb_get_string_descriptor_ascii(h, dd.iSerialNumber, buf, sizeof buf - 1);
    libusb_close(h);
    return n > 0 ? std::string((const char*)buf, (size_t)n) : std::string();
}
#endif

// ── libusb: CP210x or CDC-ACM ──────────────────────────────────────────────────────────────
#if VIBE_ICOM_LIBUSB
class UsbTransport final : public CivTransport {
public:
    UsbTransport(std::string spec, int baud, int fd = -1) : spec_(std::move(spec)), baud_(baud), ownFd_(fd) {
        /* ★★ "serialfd:<n>" — A TEF6686's USB serial on Android (tef_source.h). Any USB serial chip, not only an Icom's,
         *    and the descriptor is BORROWED: TefSource opens a fresh transport on every reconnect (every 3 s while the
         *    receiver is silent), so the fd must outlive each one — TefSource::close() closes it (TefConfig::closeFd). */
        if (spec_.rfind("serialfd:", 0) == 0) { anySerial_ = true; borrowFd_ = true; }
    }
    ~UsbTransport() override {
        close();
        if (ownFd_ >= 0 && !borrowFd_) ::close(ownFd_);
        if (const int p = pendingFd_.exchange(-1); p >= 0) ::close(p);
    }

    bool open(std::string& err) override {
        if (spec_.rfind("fd:", 0) == 0 || anySerial_) return openFd(err);
        if (libusb_init(&ctx_) != 0) { err = "libusb could not start"; ctx_ = nullptr; return false; }
        libusb_device** list = nullptr;
        const ssize_t n = libusb_get_device_list(ctx_, &list);
        libusb_device* pick = nullptr;
        for (ssize_t i = 0; i < n && !pick; i++) {
            libusb_device_descriptor dd{};
            if (libusb_get_device_descriptor(list[i], &dd) != 0) continue;
            const bool cp = dd.idVendor == kSilabsVid && (dd.idProduct == kCp2102Pid || dd.idProduct == kCp2105Pid);
            const bool acm = dd.idVendor == kIcomVid;
            if (!cp && !acm) continue;
            const std::string path = portPath(list[i]);
            if (spec_ == "usb") {
                // ★ "usb" = the first device that SAYS it is an Icom. A plain CP2102 is never guessed at.
                if (cp && !modelBySerial(readSerial(list[i], dd).c_str())) continue;
            } else if (spec_ != path) continue;
            pick = list[i]; cdc_ = acm; path_ = path;
        }
        if (pick) libusb_ref_device(pick);
        if (list) libusb_free_device_list(list, 1);
        if (!pick) {
            err = spec_ == "usb" ? "no Icom radio found on USB (is it switched on and plugged in?)"
                                 : "no Icom radio at " + spec_;
            return false;
        }
        const int rc = libusb_open(pick, &h_);
        libusb_unref_device(pick);
        if (rc != 0 || !h_) { err = std::string("could not open the radio's USB port: ") + libusb_error_name(rc); h_ = nullptr; return false; }
        return claimAndSetup(err);
    }

    /** ★★ ANDROID: the radio's UsbManager descriptor, wrapped. No enumeration (Android forbids it), no sysfs. */
    bool openFd(std::string& err) {
        // ★ A fresh descriptor the app opened after a re-plug replaces the dead one (see offerFd).
        if (const int nf = pendingFd_.exchange(-1); nf >= 0) { if (ownFd_ >= 0) ::close(ownFd_); ownFd_ = nf; }
        if (ownFd_ < 0) { err = "the radio's USB connection is gone — waiting for Android to hand it back"; return false; }
#if defined(__ANDROID__)
        // ★ The same switch every vendored driver here throws (airspy.c, hackrf.c): libusb must not try to scan
        //   /dev/bus/usb, which an app may not read.
        libusb_set_option(nullptr, LIBUSB_OPTION_NO_DEVICE_DISCOVERY);
#endif
        if (libusb_init(&ctx_) != 0) { err = "libusb could not start"; ctx_ = nullptr; return false; }
        const int rc = libusb_wrap_sys_device(ctx_, (intptr_t)ownFd_, &h_);
        if (rc != 0 || !h_) {
            err = std::string("the radio's USB connection could not be used: ") + libusb_error_name(rc);
            h_ = nullptr; close(); return false;
        }
        libusb_device_descriptor dd{};
        if (libusb_get_device_descriptor(libusb_get_device(h_), &dd) != 0) { err = "the radio's USB descriptor could not be read"; close(); return false; }
        const bool cp = dd.idVendor == kSilabsVid && (dd.idProduct == kCp2102Pid || dd.idProduct == kCp2105Pid);
        const bool acm = dd.idVendor == kIcomVid;
        if (anySerial_) return openAnySerial(dd, cp, err);
        if (!cp && !acm) { err = "that USB device is not an Icom radio's CI-V port"; close(); return false; }
        if (cp) {
            // ★★ THE SECOND LOOK at the serial, BEFORE anything is claimed or written — a string-descriptor read is a
            //    control IN to the chip, never a byte on its UART. The app already checked; this file does not trust
            //    a caller to have done so (a CP2102 is somebody's GPS as often as it is a radio).
            unsigned char sn[128] = {0};
            const int n = dd.iSerialNumber ? libusb_get_string_descriptor_ascii(h_, dd.iSerialNumber, sn, sizeof sn - 1) : 0;
            const std::string serial = n > 0 ? std::string((const char*)sn, (size_t)n) : std::string();
            if (!modelBySerial(serial.c_str())) {
                err = "that USB serial chip does not name an Icom radio (serial \"" + serial + "\") — it was not touched";
                close(); return false;
            }
        }
        cdc_ = acm; path_ = "fd";
        return claimAndSetup(err);
    }

    /** ★★ "serialfd:" — a TEF6686's serial port: a CH340/CH341 by its vendor requests, a CP210x (never one whose serial names
     *  an Icom: that is a transceiver's CI-V port, and this path does not do the Icom's allow-listing), anything else as
     *  CDC-ACM (a CH9102, an ESP32-S3's own USB) — refused if it has no CDC data interface. DTR and RTS are held low on
     *  every chip, as for an Icom: an ESP32's auto-reset circuit is wired to them. */
    bool openAnySerial(const libusb_device_descriptor& dd, bool cp, std::string& err) {
        ch34x_ = isCh34x(dd.idVendor, dd.idProduct);
        if (cp) {
            unsigned char sn[128] = {0};
            const int n = dd.iSerialNumber ? libusb_get_string_descriptor_ascii(h_, dd.iSerialNumber, sn, sizeof sn - 1) : 0;
            if (n > 0 && modelBySerial(std::string((const char*)sn, (size_t)n).c_str())) {
                err = "that USB serial port is an Icom radio's, not a TEF6686 receiver's \xe2\x80\x94 it was not touched";
                close(); return false;
            }
        }
        cdc_ = !ch34x_ && !cp;
        path_ = "fd";
        return claimAndSetup(err);
    }

    bool offerFd(int fd) override {
        if (spec_.rfind("fd:", 0) != 0) return false;
        if (const int old = pendingFd_.exchange(fd); old >= 0) ::close(old);
        return true;
    }
    bool wantsFd() const override { return spec_.rfind("fd:", 0) == 0 && pendingFd_.load() < 0 && !live_.load(); }   // ★ never "serialfd:"

    bool claimAndSetup(std::string& err) {
        if (!findEndpoints(err)) { close(); return false; }
        // ★ The kernel driver (cp210x / cdc_acm) gives way for this session and comes back on close.
        //   It has NOT opened a tty unless another program holds one — see the plan's exclusive-port note.
        libusb_set_auto_detach_kernel_driver(h_, 1);
        for (int i = 0; i < nIfc_; i++) {
            const int c = libusb_claim_interface(h_, ifc_[i]);
            if (c != 0) {
                err = c == LIBUSB_ERROR_BUSY
                    ? (path_ == "fd" ? std::string("another app is using the radio's USB port — close it and start again")
                                     : std::string("another program is using the radio's USB port — close wfview, wfweb, WSJT-X or any logger that talks to it"))
                    : std::string("could not claim the radio's USB port: ") + libusb_error_name(c);
                close(); return false;
            }
            claimed_[i] = true;
        }
        if (!(cdc_ ? setupCdc(err) : ch34x_ ? setupCh34x(err) : setupCp210x(err))) { close(); return false; }
        live_.store(true);
        return true;
    }

    void close() override {
        live_.store(false);
        if (h_) {
            // ★★ What we wrote goes out FIRST (see drain): the UART-off below drops whatever the chip still holds.
            drain(kCloseDrainMs);
            // ★ Lines low on the way out too, then the UART off: nothing is left asserted for whoever
            //   opens it next (the kernel driver re-binds on release).
            if (ch34x_)     { ch34xLinesLow(); }
            else if (!cdc_) { mhsLow(); vendor(0x00, 0x0000, nullptr, 0); }
            else            { ctrlLines0(); }
            for (int i = nIfc_ - 1; i >= 0; i--) if (claimed_[i]) { libusb_release_interface(h_, ifc_[i]); claimed_[i] = false; }
            libusb_close(h_); h_ = nullptr;
            nIfc_ = 0;   // ★ see findEndpoints: the next open lists its interfaces afresh
        }
        if (ctx_) { libusb_exit(ctx_); ctx_ = nullptr; }
    }

    int read(uint8_t* b, int max, int timeoutMs) override {
        if (!h_) return -1;
        int got = 0;
        const int rc = libusb_bulk_transfer(h_, epIn_, b, max, &got, (unsigned)(timeoutMs > 0 ? timeoutMs : 1));
        if (rc == 0 || rc == LIBUSB_ERROR_TIMEOUT) return got;
        if (rc == LIBUSB_ERROR_NO_DEVICE || rc == LIBUSB_ERROR_IO || rc == LIBUSB_ERROR_PIPE) return -1;
        return got;
    }
    bool write(const uint8_t* b, int n) override {
        if (!h_) return false;
        int sent = 0;
        const int rc = libusb_bulk_transfer(h_, epOut_, const_cast<uint8_t*>(b), n, &sent, 500);
        if (sent > 0) {
            // ★ When the last of these bytes will be on the wire: the chip took them, the UART still has to send them.
            const auto t = std::chrono::steady_clock::now();
            if (txEnd_ < t) txEnd_ = t;
            txEnd_ += lineTime(sent);
        }
        return rc == 0 && sent == n;
    }
    /** ★★ THE CHIP'S BUFFER, EMPTIED ONTO THE WIRE (CivTransport::drain). Saber's IC-7300 (2026-11-05): ~90 power-ons
     *  sent, NONE answered — each was written and the port closed straight after, and the CP2102's UART-disable on
     *  close cut the 150-FE run short, so the 18 01 at its end never left the chip. 18 00 (15 bytes with the scope-off
     *  in front, 1.3 ms) fitted in before the close; the 157-byte wake (14 ms) never did.
     *  First the line time of what we wrote; then, on a CP210x, GET_COMM_STATUS until its out-queue is empty; then one
     *  character more for the shift register. A CDC-ACM chip has no such query: its line time plus a margin. */
    void drain(int maxMs) override {
        if (!h_ || maxMs <= 0) return;
        using clk = std::chrono::steady_clock;
        const auto deadline = clk::now() + std::chrono::milliseconds(maxMs);
        const auto lineEnd = txEnd_ + (cdc_ || ch34x_ ? std::chrono::milliseconds(20) : std::chrono::milliseconds(0));
        std::this_thread::sleep_until(lineEnd < deadline ? lineEnd : deadline);
        if (!cdc_ && !ch34x_) {   // ★ GET_COMM_STATUS is a CP210x request
            for (;;) {
                unsigned char st[19] = {0};   // AN571 SERIAL_STATUS: errors, hold reasons, in-queue, OUT-QUEUE, …
                const int r = libusb_control_transfer(h_, 0xC1, 0x10 /*GET_COMM_STATUS*/, 0, (uint16_t)ifc_[0], st, sizeof st, 100);
                if (r < 16) break;            // ★ not answered: the line time above is all we can do
                const uint32_t outQ = (uint32_t)st[12] | (uint32_t)st[13] << 8 | (uint32_t)st[14] << 16 | (uint32_t)st[15] << 24;
                if (outQ == 0 || clk::now() >= deadline) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }
        const auto tail = clk::now() + lineTime(1) + std::chrono::milliseconds(1);
        std::this_thread::sleep_until(tail < deadline ? tail : deadline);
    }
    const char* kind() const override { return cdc_ ? "cdc-acm" : ch34x_ ? "ch34x" : "cp210x"; }
    bool linesHeldLow() const override { return true; }
    const std::string& path() const { return path_; }

private:
    std::string spec_, path_;
    int baud_;
    int ownFd_ = -1;                        ///< "fd:" only — ours (a dup); libusb_close never closes a wrapped fd
    std::atomic<int> pendingFd_{-1};        ///< "fd:" only — a fresh descriptor waiting for the next open()
    std::atomic<bool> live_{false};         ///< claimed and set up — read from other threads by wantsFd()
    bool anySerial_ = false;                ///< "serialfd:" — a TEF6686's serial (any chip), see openAnySerial
    bool borrowFd_ = false;                 ///< "serialfd:" — the fd is NOT ours to close (TefConfig::closeFd)
    libusb_context* ctx_ = nullptr;
    libusb_device_handle* h_ = nullptr;
    bool cdc_ = false;
    bool ch34x_ = false;                    ///< a WCH CH340/CH341 ("serialfd:" only)
    int ifc_[2] = {0, 0}; bool claimed_[2] = {false, false}; int nIfc_ = 0;
    int ctrlIfc_ = 0;
    unsigned char epIn_ = 0x81, epOut_ = 0x01;
    std::chrono::steady_clock::time_point txEnd_{};   ///< when the last byte written is on the wire (drain)
    /** ★ close() drains this long at most: a whole power-on run at 4800 baud (330 ms) fits, with room. */
    static constexpr int kCloseDrainMs = 500;
    std::chrono::microseconds lineTime(int bytes) const {   // 10 bits a byte: start, 8 data, stop
        return std::chrono::microseconds((long long)bytes * 10 * 1000000LL / (baud_ > 0 ? baud_ : 115200));
    }

    bool findEndpoints(std::string& err) {
        /* ★★★ FROM ZERO ON EVERY OPEN (Saber's IC-7300, 2026-11-05). nIfc_ was never reset, so each reopen APPENDED the
         *  interface again: the first reopen claimed interface 0 twice (harmless), the next wrote ifc_[2] — past the end
         *  of a 2-element array, into claimed_ — and every claim after it failed LIBUSB_ERROR_INVALID_PARAM, 2 944 times
         *  in a row, the radio stuck on "USB connection lost — retrying". An IC-7300's USB chips are INSIDE the radio, so
         *  every automatic power-off/on is a reopen: the power option made it happen within ten minutes. */
        nIfc_ = 0; ctrlIfc_ = 0;
        for (bool& c : claimed_) c = false;
        libusb_config_descriptor* cfg = nullptr;
        if (libusb_get_active_config_descriptor(libusb_get_device(h_), &cfg) != 0 || !cfg) { err = "the radio's USB descriptor could not be read"; return false; }
        bool found = false;
        for (int i = 0; i < cfg->bNumInterfaces && !found; i++) {
            const libusb_interface_descriptor& id = cfg->interface[i].altsetting[0];
            if (cdc_ && id.bInterfaceClass == 0x02) { ctrlIfc_ = id.bInterfaceNumber; continue; }
            if (cdc_ && id.bInterfaceClass != 0x0A) continue;          // CDC data interface only
            unsigned char in = 0, out = 0;
            for (int e = 0; e < id.bNumEndpoints; e++) {
                const auto& ep = id.endpoint[e];
                if ((ep.bmAttributes & 3) != LIBUSB_TRANSFER_TYPE_BULK) continue;
                if (ep.bEndpointAddress & 0x80) in = ep.bEndpointAddress; else out = ep.bEndpointAddress;
            }
            if (in && out && nIfc_ < 2) { epIn_ = in; epOut_ = out; ifc_[nIfc_++] = id.bInterfaceNumber; found = true; }
        }
        libusb_free_config_descriptor(cfg);
        if (!found) { err = "the radio's USB port has no serial endpoints"; return false; }
        if (cdc_ && ctrlIfc_ != ifc_[0] && nIfc_ < 2) ifc_[nIfc_++] = ctrlIfc_;
        return true;
    }

    // CP210x vendor requests (Silicon Labs AN571). bmRequestType 0x41: host→device, vendor, interface.
    int vendor(uint8_t req, uint16_t value, unsigned char* data, uint16_t len) {
        return libusb_control_transfer(h_, 0x41, req, value, (uint16_t)ifc_[0], data, len, 500);
    }
    /** ★★★ DTR LOW, RTS LOW — with both MASK bits set, so the write actually applies to both. */
    bool mhsLow() { return vendor(0x07 /*SET_MHS*/, 0x0300, nullptr, 0) >= 0; }
    bool setupCp210x(std::string& err) {
        // ★★★ THE ORDER IS THE POINT. Lines low and flow control "held inactive" BEFORE the UART is
        //     enabled, so the enable cannot raise them; then again after each setting, belt and braces.
        unsigned char flow[16] = {0};   // ulControlHandshake=0 (DTR held inactive), ulFlowReplace=0 (RTS held inactive), no handshake
        bool okAll = mhsLow();
        okAll &= vendor(0x13 /*SET_FLOW*/, 0, flow, sizeof flow) >= 0;
        okAll &= vendor(0x00 /*IFC_ENABLE*/, 0x0001, nullptr, 0) >= 0;
        okAll &= mhsLow();
        unsigned char rate[4] = {(unsigned char)(baud_ & 0xFF), (unsigned char)((baud_ >> 8) & 0xFF),
                                 (unsigned char)((baud_ >> 16) & 0xFF), (unsigned char)((baud_ >> 24) & 0xFF)};
        okAll &= vendor(0x1E /*SET_BAUDRATE*/, 0, rate, 4) >= 0;
        okAll &= vendor(0x03 /*SET_LINE_CTL*/, 0x0800, nullptr, 0) >= 0;   // 8 data, no parity, 1 stop
        okAll &= vendor(0x13, 0, flow, sizeof flow) >= 0;
        okAll &= mhsLow();
        vendor(0x12 /*PURGE*/, 0x000F, nullptr, 0);
        if (!okAll) err = "the radio's USB serial chip refused its settings";
        return okAll;
    }
    // ★★ WCH CH340/CH341 vendor requests (bmRequestType 0x40 out / 0xC0 in) — the sequence of Linux's ch341.c and
    //    usb-serial-for-android's CH34xSerialDriver, the driver most Android serial apps run on these chips.
    int ch34x(uint8_t req, uint16_t value, uint16_t index) { return libusb_control_transfer(h_, 0x40, req, value, index, nullptr, 0, 500); }
    /** ★★★ DTR AND RTS OFF: MODEM_CTRL (0xA4) takes the lines INVERTED, so all-ones = both deasserted (ch341_set_handshake). */
    bool ch34xLinesLow() { return ch34x(0xA4, 0xFFFF, 0) >= 0; }
    bool setupCh34x(std::string& err) {
        unsigned char ver[2] = {0, 0};
        libusb_control_transfer(h_, 0xC0, 0x5F /*READ_VERSION*/, 0, 0, ver, 2, 500);   // ★ as both drivers do first
        bool okAll = ch34xLinesLow();
        okAll &= ch34x(0xA1 /*SERIAL_INIT*/, 0, 0) >= 0;
        okAll &= ch34xLinesLow();
        // baud: factor = 1532620800 / baud, scaled down by 8 per prescaler step; bit 7 = send at once (no 32-byte wait)
        long factor = 1532620800L / (baud_ > 0 ? baud_ : 115200);
        int divisor = 3;
        while (factor > 0xfff0 && divisor > 0) { factor >>= 3; divisor--; }
        if (factor > 0xfff0) { err = "the TEF's USB serial chip cannot run at that baud rate"; return false; }
        factor = 0x10000 - factor;
        okAll &= ch34x(0x9A /*WRITE_REG*/, 0x1312, (uint16_t)((factor & 0xff00) | divisor | 0x80)) >= 0;
        okAll &= ch34x(0x9A, 0x0F2C, (uint16_t)(factor & 0xff)) >= 0;
        okAll &= ch34x(0x9A, 0x2518, 0x00C3) >= 0;   // LCR: receive + transmit on, 8 data, no parity, 1 stop
        okAll &= ch34xLinesLow();
        if (!okAll) err = "the TEF's USB serial chip (CH340) refused its settings";
        return okAll;
    }
    // CDC-ACM class requests. bmRequestType 0x21: host→device, class, interface.
    bool ctrlLines0() { return libusb_control_transfer(h_, 0x21, 0x22 /*SET_CONTROL_LINE_STATE*/, 0x0000, (uint16_t)ctrlIfc_, nullptr, 0, 500) >= 0; }
    bool setupCdc(std::string& err) {
        bool okAll = ctrlLines0();      // ★ DTR=0 RTS=0 before anything else
        unsigned char lc[7] = {(unsigned char)(baud_ & 0xFF), (unsigned char)((baud_ >> 8) & 0xFF),
                               (unsigned char)((baud_ >> 16) & 0xFF), (unsigned char)((baud_ >> 24) & 0xFF), 0, 0, 8};
        okAll &= libusb_control_transfer(h_, 0x21, 0x20 /*SET_LINE_CODING*/, 0, (uint16_t)ctrlIfc_, lc, 7, 500) >= 0;
        okAll &= ctrlLines0();
        if (!okAll) err = "the radio's USB port refused its settings";
        return okAll;
    }
};
#endif

// ── termios: the owner's opt-in fallback ───────────────────────────────────────────────────
#if VIBE_ICOM_TTY
speed_t speedFor(int baud) {
    switch (baud) {
        case 4800: return B4800; case 9600: return B9600; case 19200: return B19200;
        case 38400: return B38400; case 57600: return B57600; case 115200: return B115200;
    }
    return B115200;
}
class TtyTransport final : public CivTransport {
public:
    TtyTransport(std::string path, int baud) : path_(std::move(path)), baud_(baud) {}
    ~TtyTransport() override { close(); }
    bool open(std::string& err) override {
        // ★★★ THE KERNEL RAISES DTR AND RTS INSIDE THIS open() — nothing in user space can get ahead
        //     of it. The very next syscall drops them, which shortens the glitch; it cannot remove it.
        //     That is why this path is behind the owner's switch (see the header).
        fd_ = ::open(path_.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
        if (fd_ < 0) { err = "could not open " + path_ + ": " + std::strerror(errno); return false; }
        int bits = TIOCM_DTR | TIOCM_RTS;
        ioctl(fd_, TIOCMBIC, &bits);
        termios t{};
        if (tcgetattr(fd_, &t) != 0) { err = "not a serial port: " + path_; close(); return false; }
        cfmakeraw(&t);
        t.c_cflag |= CLOCAL | CREAD;
        t.c_cflag &= ~(CRTSCTS | HUPCL);        // ★ no hardware flow (it drives RTS), no raise-on-close
        t.c_cc[VMIN] = 0; t.c_cc[VTIME] = 0;
        cfsetispeed(&t, speedFor(baud_)); cfsetospeed(&t, speedFor(baud_));
        tcsetattr(fd_, TCSANOW, &t);
        ioctl(fd_, TIOCMBIC, &bits);
        tcflush(fd_, TCIOFLUSH);
        return true;
    }
    void drain(int maxMs) override { (void)maxMs; if (fd_ >= 0) tcdrain(fd_); }   // ★ no flow control set: it cannot hang
    void close() override {
        if (fd_ >= 0) { int bits = TIOCM_DTR | TIOCM_RTS; ioctl(fd_, TIOCMBIC, &bits); ::close(fd_); fd_ = -1; }
    }
    int read(uint8_t* b, int max, int timeoutMs) override {
        if (fd_ < 0) return -1;
        pollfd p{fd_, POLLIN, 0};
        const int r = ::poll(&p, 1, timeoutMs);
        if (r < 0) return errno == EINTR ? 0 : -1;
        if (r == 0) return 0;
        if (p.revents & (POLLHUP | POLLERR | POLLNVAL)) return -1;
        const ssize_t n = ::read(fd_, b, (size_t)max);
        if (n < 0) return (errno == EAGAIN || errno == EINTR) ? 0 : -1;
        return (int)n;
    }
    bool write(const uint8_t* b, int n) override {
        if (fd_ < 0) return false;
        int off = 0;
        for (int tries = 0; off < n && tries < 50; tries++) {
            const ssize_t w = ::write(fd_, b + off, (size_t)(n - off));
            if (w > 0) off += (int)w;
            else if (w < 0 && errno != EAGAIN && errno != EINTR) return false;
            else std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return off == n;
    }
    const char* kind() const override { return "tty"; }
    bool linesHeldLow() const override { return false; }
private:
    std::string path_;
    int baud_;
    int fd_ = -1;
};
#endif

// ── memory: tests and the fake radio ───────────────────────────────────────────────────────
class MemoryTransport final : public CivTransport {
public:
    explicit MemoryTransport(CivPeer* p) : peer_(p) {}
    bool open(std::string&) override { open_ = true; return true; }
    void close() override { open_ = false; }
    int read(uint8_t* b, int max, int timeoutMs) override {
        if (!open_ || !peer_ || peer_->gone()) return -1;
        return peer_->toController(b, max, timeoutMs);
    }
    bool write(const uint8_t* b, int n) override {
        if (!open_ || !peer_ || peer_->gone()) return false;
        peer_->fromController(b, n); return true;
    }
    const char* kind() const override { return "memory"; }
    bool linesHeldLow() const override { return true; }
private:
    CivPeer* peer_;
    bool open_ = false;
};

}  // namespace

std::vector<UsbIcom> listUsbIcoms() {
    std::vector<UsbIcom> out;
#if VIBE_ICOM_LIBUSB
    libusb_context* ctx = nullptr;
    if (libusb_init(&ctx) != 0) return out;
    libusb_device** list = nullptr;
    const ssize_t n = libusb_get_device_list(ctx, &list);
    for (ssize_t i = 0; i < n; i++) {
        libusb_device_descriptor dd{};
        if (libusb_get_device_descriptor(list[i], &dd) != 0) continue;
        const bool cp = dd.idVendor == kSilabsVid && (dd.idProduct == kCp2102Pid || dd.idProduct == kCp2105Pid);
        const bool acm = dd.idVendor == kIcomVid;
        if (!cp && !acm) continue;
        UsbIcom u;
        u.path = portPath(list[i]); u.vid = dd.idVendor; u.pid = dd.idProduct; u.cdcAcm = acm;
        u.serial = readSerial(list[i], dd);
        if (const Model* m = modelBySerial(u.serial.c_str())) u.model = m->name;
        // ★ A CP210x that does not name an Icom is not ours to list (someone's GPS, a programming lead).
        if (cp && u.model.empty()) continue;
        out.push_back(u);
    }
    if (list) libusb_free_device_list(list, 1);
    libusb_exit(ctx);
#endif
    return out;
}

std::unique_ptr<CivTransport> makeTransport(const std::string& spec, int baud, bool ttyOk, std::string& err) {
    if (spec.rfind("fd:", 0) == 0 || spec.rfind("serialfd:", 0) == 0) {
        char* end = nullptr;
        const long fd = std::strtol(spec.c_str() + spec.find(':') + 1, &end, 10);
        if (!end || *end || fd < 0) { err = "icomPort fd:<n> needs a descriptor number"; return nullptr; }
#if VIBE_ICOM_LIBUSB && (defined(__linux__) || defined(__ANDROID__))
        return std::unique_ptr<CivTransport>(new UsbTransport(spec, baud, (int)fd));
#else
        // ★ libusb_wrap_sys_device is a Linux/Android usbfs feature — elsewhere there is no such descriptor.
        err = "a USB descriptor (fd:) can only be used on Android or Linux";
        return nullptr;
#endif
    }
    if (spec.empty() || spec == "usb" || spec.rfind("usb:", 0) == 0) {
#if VIBE_ICOM_LIBUSB
        return std::unique_ptr<CivTransport>(new UsbTransport(spec.empty() ? "usb" : spec, baud));
#else
        err = "this build has no USB support"; return nullptr;
#endif
    }
    if (spec[0] == '/') {
#if VIBE_ICOM_TTY
        if (!ttyOk) {
            err = "the radio is set to a serial device (" + spec + "), and opening a serial device raises its DTR and RTS lines — "
                  "which KEYS THE TRANSMITTER if the radio's USB SEND or USB Keying is set to DTR or RTS. Use the radio's USB "
                  "port directly (icomPort=usb), or, if those menu items are OFF, switch on \"Allow a serial device\" in setup";
            return nullptr;
        }
        return std::unique_ptr<CivTransport>(new TtyTransport(spec, baud));
#else
        err = "no serial support on this platform"; return nullptr;
#endif
    }
    err = "icomPort must be usb, usb:<bus>-<port>, or a /dev path";
    return nullptr;
}

std::unique_ptr<CivTransport> makeMemoryTransport(CivPeer* peer) {
    return std::unique_ptr<CivTransport>(new MemoryTransport(peer));
}

std::string transportUsbPath(const CivTransport* t) {
#if VIBE_ICOM_LIBUSB
    if (auto u = dynamic_cast<const UsbTransport*>(t)) return u->path().rfind("usb:", 0) == 0 ? u->path().substr(4) : u->path();
#endif
    (void)t;
    return "";
}

}  // namespace icom
