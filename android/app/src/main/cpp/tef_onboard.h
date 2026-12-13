// tef_onboard.h — SETUP's TEF6686 onboarding (Stuart 12-06: "no audio input choice, no test, no detected USB serial
// control"): find the USB serial devices, ask one whether it is a TEF6686 speaking XDR, list the sound inputs, put a
// line input's mixer right, and measure what an input is actually hearing. All of it answers the setup page through
// /vibeserver/admin/tef-* (admin only, local_sdr_shim.cpp).
//
// ★★★ NEVER DISTURB A PORT ANOTHER RADIO OWNS. A Linux tty is not exclusive: a second open succeeds and its bytes reach
//     the receiver. So before a probe the port is looked for among every process's open files (/proc/*/fd) — held =
//     refused, with who holds it. Serial ports are only ever opened when the owner presses TEST on one: never on a scan.
// ★★ The probe opens exactly as TefSource does (icom::makeTransport, DTR/RTS released — an ESP32 resets on DTR), says
//    `x` (XDR hello) until `OK`, reads the T and S lines, and says `X` (leave) before closing.
#pragma once
#include "icom_audio.h"
#include "icom_transport.h"
#include "tef_xdr.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <dirent.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

namespace tefonboard {

inline std::string jesc(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o;
}
inline std::string slurp(const std::string& p, size_t cap = 4096) {
    std::string s;
    if (FILE* f = std::fopen(p.c_str(), "r")) { char b[512]; size_t n; while (s.size() < cap && (n = std::fread(b, 1, sizeof b, f)) > 0) s.append(b, n); std::fclose(f); }
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    return s;
}
inline std::string realPath(const std::string& p) {
    char b[PATH_MAX];
    return ::realpath(p.c_str(), b) ? std::string(b) : p;
}

/** Who has this device open — "vibeserver (pid 123)" — or "" (Linux /proc; elsewhere always ""). */
/** ★★★ 103-2 — appended to every "the TEF did not answer" message (the probe here, the radio's status in tef_source.cpp). */
inline constexpr const char* kTefOtherProgram =
    " If XDR-GTK, FM-DX Webserver or any other program is connected to the TEF, close it and try again \xE2\x80\x94 only one "
    "program can talk to it at a time, and VibeServer cannot see programs started by other users.";

/** ★ Only finds a holder among the processes this server may see: under the package's unit (User=vibeserver,
 *  ProtectProc=invisible) that is its own — a desktop user's XDR-GTK is invisible, hence kTefOtherProgram. */
inline std::string heldBy(const std::string& dev) {
#if defined(__linux__)
    const std::string want = realPath(dev);
    const pid_t me = ::getpid();
    DIR* d = ::opendir("/proc");
    if (!d) return "";
    std::string out;
    while (dirent* e = ::readdir(d)) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        const long pid = std::atol(e->d_name);
        if (pid == me) continue;
        const std::string fdDir = std::string("/proc/") + e->d_name + "/fd";
        DIR* fd = ::opendir(fdDir.c_str());
        if (!fd) continue;
        while (dirent* f = ::readdir(fd)) {
            char b[PATH_MAX];
            const ssize_t n = ::readlink((fdDir + "/" + f->d_name).c_str(), b, sizeof b - 1);
            if (n <= 0) continue;
            b[n] = 0;
            if (want == b) {
                std::string comm = slurp(std::string("/proc/") + e->d_name + "/comm", 64);
                out = (comm.empty() ? "a program" : comm) + " (pid " + e->d_name + ")";
                break;
            }
        }
        ::closedir(fd);
        if (!out.empty()) break;
    }
    ::closedir(d);
    return out;
#else
    (void)dev; return "";
#endif
}

/** ★★ 12-10 BRLTTY TAKES THE TEF (Ubuntu/Debian desktops): the braille-display daemon's udev rule claims every CH340
 *  (1a86:7523) — it opens the "display", the ESP32 resets, and the port disappears or re-enumerates under VibeServer. Seen
 *  as: a CH340 on the USB bus with no /dev/ttyUSB* of its own, while a brltty process runs. Read-only: /sys and /proc. */
inline bool brlttyHoldsCh340() {
#if defined(__linux__) && !defined(__ANDROID__)
    bool brltty = false;
    if (DIR* d = ::opendir("/proc")) {
        while (dirent* e = ::readdir(d)) {
            if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
            std::string c = slurp(std::string("/proc/") + e->d_name + "/comm", 64);
            while (!c.empty() && (c.back() == '\n' || c.back() == ' ')) c.pop_back();
            if (c == "brltty") { brltty = true; break; }
        }
        ::closedir(d);
    }
    if (!brltty) return false;
    bool ch340 = false;
    if (DIR* d = ::opendir("/sys/bus/usb/devices")) {
        while (dirent* e = ::readdir(d)) {
            if (e->d_name[0] == '.') continue;
            const std::string b = std::string("/sys/bus/usb/devices/") + e->d_name;
            auto rd = [&](const char* f) { std::string v = slurp(b + "/" + f, 16); while (!v.empty() && (v.back() == '\n' || v.back() == ' ')) v.pop_back(); return v; };
            if (rd("idVendor") == "1a86" && rd("idProduct") == "7523") { ch340 = true; break; }
        }
        ::closedir(d);
    }
    if (!ch340) return false;
    // a CH340 that HAS its tty is working: brltty let it go (or never wanted it)
    if (DIR* d = ::opendir("/sys/class/tty")) {
        bool has = false;
        while (dirent* e = ::readdir(d)) {
            if (std::strncmp(e->d_name, "ttyUSB", 6) != 0) continue;
            std::string dev = realPath(std::string("/sys/class/tty/") + e->d_name + "/device");
            for (int up = 0; up < 3 && !dev.empty() && !has; ++up) {
                std::string v = slurp(dev + "/idVendor", 16);
                while (!v.empty() && (v.back() == '\n' || v.back() == ' ')) v.pop_back();
                if (!v.empty()) { has = v == "1a86"; break; }
                dev = dev.substr(0, dev.find_last_of('/'));
            }
        }
        ::closedir(d);
        if (has) return false;
    }
    return true;
#else
    return false;
#endif
}

/** The USB serial devices, as JSON: [{path, byId, vid, pid, chip, product, held}]. Nothing is opened. */
inline std::string listPortsJson() {
    struct P { std::string path, byId, vid, pid, product, held; };
    std::vector<P> ports;
#if defined(__linux__)
    const char* pre[] = { "ttyUSB", "ttyACM" };
    if (DIR* d = ::opendir("/dev")) {
        while (dirent* e = ::readdir(d)) for (const char* p : pre) if (std::strncmp(e->d_name, p, std::strlen(p)) == 0) ports.push_back({ std::string("/dev/") + e->d_name, "", "", "", "", "" });
        ::closedir(d);
    }
    for (auto& p : ports) {
        const std::string name = p.path.substr(5);
        // /sys/class/tty/ttyUSB0/device → the interface (…:1.0[/ttyUSB0]); idVendor sits on the USB device above it
        std::string dev = realPath("/sys/class/tty/" + name + "/device");
        for (int up = 0; up < 3 && !dev.empty(); ++up) {
            const std::string v = slurp(dev + "/idVendor", 16);
            if (!v.empty()) { p.vid = v; p.pid = slurp(dev + "/idProduct", 16); p.product = slurp(dev + "/product", 128); break; }
            dev = dev.substr(0, dev.find_last_of('/'));
        }
    }
    if (DIR* d = ::opendir("/dev/serial/by-id")) {
        while (dirent* e = ::readdir(d)) {
            if (e->d_name[0] == '.') continue;
            const std::string link = std::string("/dev/serial/by-id/") + e->d_name, to = realPath(link);
            for (auto& p : ports) if (realPath(p.path) == to) p.byId = link;
        }
        ::closedir(d);
    }
#elif defined(__APPLE__)
    if (DIR* d = ::opendir("/dev")) {
        while (dirent* e = ::readdir(d)) {
            const std::string n = e->d_name;
            if (n.rfind("cu.", 0) == 0 && (n.find("usbserial") != std::string::npos || n.find("wchusbserial") != std::string::npos
                                           || n.find("usbmodem") != std::string::npos || n.find("SLAB") != std::string::npos))
                ports.push_back({ "/dev/" + n, "", "", "", "", "" });
        }
        ::closedir(d);
    }
#endif
    std::sort(ports.begin(), ports.end(), [](const P& a, const P& b) { return a.path < b.path; });
    std::string j = "{\"ports\":[";
    bool first = true;
    for (auto& p : ports) {
        p.held = heldBy(p.path);
        std::string chip;
        if (p.vid == "1a86") chip = "CH340 (the usual TEF6686 board's ESP32)";
        else if (p.vid == "10c4") chip = "CP210x";
        else if (p.vid == "0403") chip = "FTDI";
        else if (p.vid == "303a") chip = "ESP32 native USB";
        j += std::string(first ? "" : ",") + "{\"path\":\"" + jesc(p.path) + "\",\"byId\":\"" + jesc(p.byId) + "\",\"vid\":\"" + jesc(p.vid)
           + "\",\"pid\":\"" + jesc(p.pid) + "\",\"chip\":\"" + jesc(chip) + "\",\"product\":\"" + jesc(p.product)
           + "\",\"held\":\"" + jesc(p.held) + "\"}";
        first = false;
    }
#if defined(__linux__)
    // ★ The server's own groups: no dialout = every TEST would fail with "permission denied" — say so up front.
    bool dialout = ::geteuid() == 0;
    {
        gid_t gs[64]; const int n = ::getgroups(64, gs);
        struct stat sb;
        for (const auto& p : ports) if (::stat(p.path.c_str(), &sb) == 0) { for (int i = 0; i < n; ++i) if (gs[i] == sb.st_gid) dialout = true; if (::getegid() == sb.st_gid) dialout = true; }
        if (ports.empty()) dialout = true;
    }
    j += std::string("],\"canOpen\":") + (dialout ? "true" : "false") + (brlttyHoldsCh340() ? ",\"brltty\":true" : "") + "}";
#else
    j += "],\"canOpen\":true}";
#endif
    return j;
}

/** ★ One probe at a time — two would fight over the same receiver. */
inline std::mutex& probeMtx() { static std::mutex m; return m; }

/** Ask `port` whether it is a TEF6686 on XDR. JSON: {ok, khz, fm, level, pi, ps, why}. Blocks ≤ ~5 s. */
inline std::string probeJson(const std::string& port) {
    auto fail = [&](const std::string& why) { return std::string("{\"ok\":false,\"port\":\"") + jesc(port) + "\",\"why\":\"" + jesc(why) + "\"}"; };
    if (port.empty() || port.size() > 200 || port.rfind("/dev/", 0) != 0 || port.find("..") != std::string::npos)
        return fail("Not a serial device path.");
    std::unique_lock<std::mutex> lk(probeMtx(), std::try_to_lock);
    if (!lk.owns_lock()) return fail("Another test is running \xE2\x80\x94 try again in a few seconds.");
    struct stat sb;
    if (::stat(port.c_str(), &sb) != 0) return fail("There is no " + port + " now \xE2\x80\x94 unplugged? Press SEARCH again.");
    const std::string held = heldBy(port);
    if (!held.empty())
        return fail("In use by " + held + " \xE2\x80\x94 not touched. If that is a VibeServer radio already serving this TEF, it is "
                    "working; otherwise close that program (FM-DX Webserver, XDR-GTK) and test again.");
    if (::access(port.c_str(), R_OK | W_OK) != 0)
        return fail("Permission denied on " + port + ": the server needs the \"dialout\" group (the package and the Docker "
                    "image add it; restart VibeServer after adding it by hand).");
    std::string err;
    auto t = icom::makeTransport(port, 115200, true, err);
    if (!t || !t->open(err)) {
        const bool busy = err.find("busy") != std::string::npos || err.find("Busy") != std::string::npos;
        return fail(busy ? port + " is busy \xE2\x80\x94 another program has it open." : "Could not open " + port + ": " + err);
    }
    // ★ An ESP32 may still reset as the port opens (some boards wire the lines regardless): keep saying hello for 4 s.
    const auto t0 = std::chrono::steady_clock::now();
    auto secs = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    std::string buf, sample;
    bool ok = false, gotT = false, gotS = false, any = false, garbage = false;
    long khz = 0; double level = -99; unsigned pi = 0;
    double lastHello = -9, okAt = 0;
    uint8_t rb[512];
    char ps[9] = "        "; unsigned psSeen = 0;   // ★ group 0A/0B PS, clean B and D blocks only
    while (secs() < (ok ? okAt + 1.6 : 4.5)) {
        if (!ok && secs() - lastHello > 1.0) { lastHello = secs(); t->write((const uint8_t*)"x\n", 2); }
        const int n = t->read(rb, sizeof rb, 50);
        if (n < 0) break;
        if (n == 0) continue;
        any = true;
        buf.append((const char*)rb, (size_t)n);
        size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
            std::string line = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            if (sample.size() < 120) sample += line + " ";
            tef::Line L;
            if (!tef::parseLine(line, L)) { if (!line.empty()) garbage = true; continue; }
            if (L.kind == tef::Kind::Ok) { if (!ok) { ok = true; okAt = secs(); } }
            else if (L.kind == tef::Kind::Freq) { gotT = true; khz = L.value; }
            else if (L.kind == tef::Kind::Signal) { gotS = true; level = L.level; }
            else if (L.kind == tef::Kind::Pi) pi = L.pi;
            else if (L.kind == tef::Kind::Rds && L.errB < 3 && L.errD < 3 && (L.b >> 12) == 0) {
                const int seg = L.b & 3;
                const char c0 = (char)(L.d >> 8), c1 = (char)(L.d & 255);
                if (c0 >= 0x20 && c0 < 0x7f && c1 >= 0x20 && c1 < 0x7f) { ps[seg * 2] = c0; ps[seg * 2 + 1] = c1; psSeen |= 1u << seg; }
            }
        }
        if (buf.size() > 4096) { buf.clear(); garbage = true; }
        if (ok && gotT && gotS && secs() > okAt + 0.8) break;
    }
    if (ok) { t->write((const uint8_t*)"X\n", 2); t->drain(200); }
    t->close();
    if (!ok) {
        std::string why = !any ? "Nothing came back at 115200 baud. Is it a TEF6686 with PE5PVB (or Megatron) firmware, switched on? "
                                 "An ESP32 that resets as the port opens needs a few seconds \xE2\x80\x94 test again."
                    : garbage ? "Something answered, but not in XDR (" + sample.substr(0, 60) + "\xE2\x80\xA6) \xE2\x80\x94 another device, or the wrong baud rate."
                    : "It answered but never said OK to the XDR hello.";
        // ★★★ 103-2 (Stuart 12-07, a user's first TEF: "otherwise TEF support is dead without an AI to set it up for you"):
        //     the usual reason is a program the server CANNOT SEE — XDR-GTK or FM-DX Webserver run by the desktop user. The
        //     unit's ProtectProc=invisible hides other users' processes, so heldBy() finds nothing and the TEF's answers go to
        //     whichever program reads first. Say so, every time it fails.
        why += kTefOtherProgram;
        return fail(why);
    }
    const bool fm = khz >= 64000;
    std::string j = "{\"ok\":true,\"port\":\"" + jesc(port) + "\",\"khz\":" + std::to_string(khz) + ",\"fm\":" + (fm ? "true" : "false");
    if (gotS) { char b[32]; std::snprintf(b, sizeof b, "%.1f", level); j += std::string(",\"level\":") + b; }
    if (pi) { char b[8]; std::snprintf(b, sizeof b, "%04X", pi); j += std::string(",\"pi\":\"") + b + "\""; }
    j += ",\"ps\":\"" + jesc(psSeen == 15 ? std::string(ps) : std::string()) + "\"}";
    return j;
}

#if defined(__linux__) && !defined(__ANDROID__)
}  // namespace tefonboard
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sound/asound.h>
namespace tefonboard {
/* ★★★ THE SOUND INPUTS FROM THE ALSA CONTROL DEVICES THEMSELVES (Stuart 12-06, the Beast: "No sound inputs found").
 *  Docker masks /proc/asound and the image has no arecord / amixer, but /dev/snd is passed through — so the cards, their
 *  capture devices and their input selector are read with the control ioctls (CARD_INFO, PCM_NEXT_DEVICE + PCM_INFO,
 *  ELEM_LIST / ELEM_INFO), and the selector and levels are set with ELEM_WRITE. Same on a plain apt install. */
struct AlsaCtl {
    int fd = -1, card = -1;
    explicit AlsaCtl(int c) : card(c) { char p[40]; std::snprintf(p, sizeof p, "/dev/snd/controlC%d", c); fd = ::open(p, O_RDWR | O_CLOEXEC); if (fd < 0) fd = ::open(p, O_RDONLY | O_CLOEXEC); }
    ~AlsaCtl() { if (fd >= 0) ::close(fd); }
    bool ok() const { return fd >= 0; }
    std::vector<snd_ctl_elem_id> ids() const {
        std::vector<snd_ctl_elem_id> out;
        snd_ctl_elem_list l; std::memset(&l, 0, sizeof l);
        if (::ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &l) != 0 || l.count == 0 || l.count > 4096) return out;
        out.resize(l.count);
        l.space = l.count; l.pids = out.data();
        if (::ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &l) != 0) out.clear(); else out.resize(l.used);
        return out;
    }
    static std::string nameOf(const snd_ctl_elem_id& id) { return std::string((const char*)id.name, strnlen((const char*)id.name, sizeof id.name)); }
    bool info(const snd_ctl_elem_id& id, snd_ctl_elem_info& in) const { std::memset(&in, 0, sizeof in); in.id = id; return ::ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &in) == 0; }
    std::vector<std::string> enumItems(const snd_ctl_elem_id& id) const {
        std::vector<std::string> v;
        snd_ctl_elem_info in;
        if (!info(id, in) || in.type != SNDRV_CTL_ELEM_TYPE_ENUMERATED) return v;
        const unsigned n = std::min(in.value.enumerated.items, 32u);
        for (unsigned i = 0; i < n; ++i) {
            snd_ctl_elem_info e; std::memset(&e, 0, sizeof e); e.id = id; e.value.enumerated.item = i;
            if (::ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &e) == 0) v.emplace_back(e.value.enumerated.name, strnlen(e.value.enumerated.name, sizeof e.value.enumerated.name));
        }
        return v;
    }
    bool write(const snd_ctl_elem_id& id, const snd_ctl_elem_info& in, long v, bool isEnum) const {
        snd_ctl_elem_value val; std::memset(&val, 0, sizeof val); val.id = id;
        for (unsigned c = 0; c < std::min(in.count, 32u); ++c) { if (isEnum) val.value.enumerated.item[c] = (unsigned)v; else val.value.integer.value[c] = v; }
        return ::ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &val) == 0;
    }
    /** The raw value nearest 0 dB, from the element's dB TLV (DB_SCALE / DB_MINMAX); false if it has none. */
    bool zeroDbRaw(const snd_ctl_elem_id& id, const snd_ctl_elem_info& in, long& raw) const {
        alignas(snd_ctl_tlv) unsigned char buf[sizeof(snd_ctl_tlv) + 64 * sizeof(unsigned)];
        snd_ctl_tlv* t = (snd_ctl_tlv*)buf; std::memset(buf, 0, sizeof buf);
        t->numid = in.id.numid ? in.id.numid : id.numid; t->length = 64 * sizeof(unsigned);
        if (::ioctl(fd, SNDRV_CTL_IOCTL_TLV_READ, t) != 0) return false;
        const unsigned* d = t->tlv;
        const long lo = in.value.integer.min, hi = in.value.integer.max;
        if (d[0] == 1 /* DB_SCALE */) {
            const int minCdb = (int)d[2], step = (int)(d[3] & 0xFFFF);
            if (step <= 0) return false;
            raw = std::max(lo, std::min(hi, lo + (long)std::lround(-minCdb / (double)step)));
            return true;
        }
        if (d[0] == 4 || d[0] == 5 /* DB_MINMAX(_MUTE) */) {
            const int a = (int)d[2], b = (int)d[3];
            if (b == a) return false;
            raw = std::max(lo, std::min(hi, lo + (long)std::lround((0 - a) / (double)(b - a) * (hi - lo))));
            return true;
        }
        return false;
    }
};
inline bool isSelector(const std::string& n) { return n == "Input Source" || n == "Capture Source"; }
inline std::string plainInput(const std::string& item) {
    std::string l; for (char c : item) l += (char)std::tolower((unsigned char)c);
    if (l == "line" || l == "line in" || l == "rear line" || l == "line-in") return "Line In";
    if (l == "front line") return "Front Line In";
    if (l == "front mic") return "Front Microphone";
    if (l == "rear mic" || l == "mic" || l == "microphone") return "Microphone";
    if (l == "internal mic") return "Internal Microphone";
    if (l == "cd") return "CD In";
    return item;
}
#endif

/** ★★ STEP 3, TUNE A STRONG LOCAL STATION, with no radio running: the onboarding's own XDR session — hello, T<kHz>, leave.
 *  The receiver stays there, so the audio levelled next is real programme. Refused while anything holds the port. */
inline std::string tuneOnceJson(const std::string& port, long khz) {
    auto fail = [&](const std::string& why, bool held = false) {
        return std::string("{\"ok\":false,") + (held ? "\"held\":true," : "") + "\"why\":\"" + jesc(why) + "\"}"; };
    if (!tef::khzTunable(khz)) return fail("Not a frequency this receiver tunes (FM 64\xE2\x80\x93" "108 MHz, AM 144\xE2\x80\x93" "27 000 kHz).");
    if (port.empty() || port.rfind("/dev/", 0) != 0 || port.find("..") != std::string::npos) return fail("Choose the receiver's port first (step 1).");
    std::unique_lock<std::mutex> lk(probeMtx(), std::try_to_lock);
    if (!lk.owns_lock()) return fail("Another test is running \xE2\x80\x94 try again in a few seconds.");
    const std::string held = heldBy(port);
    if (!held.empty()) return fail("In use by " + held, true);
    std::string err;
    auto t = icom::makeTransport(port, 115200, true, err);
    if (!t || !t->open(err)) return fail("Could not open " + port + ": " + err);
    const auto t0 = std::chrono::steady_clock::now();
    auto secs = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    std::string buf; bool ok = false, tuned = false; double lastHello = -9, tunedAt = 0; long now = 0;
    double level = -99; bool gotS = false; uint16_t pi = 0;
    char ps[9] = "        "; char psPrev[9] = "        "; unsigned psSeen = 0, psTwice = 0;   // each segment confirmed twice
    uint8_t rb[512];
    while (secs() < 9.0) {
        if (!ok && secs() - lastHello > 1.0) { lastHello = secs(); t->write((const uint8_t*)"x\n", 2); }
        const int n = t->read(rb, sizeof rb, 50);
        if (n < 0) break;
        if (n > 0) buf.append((const char*)rb, (size_t)n);
        size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
            tef::Line L; const std::string line = buf.substr(0, nl); buf.erase(0, nl + 1);
            if (!tef::parseLine(line, L)) continue;
            if (L.kind == tef::Kind::Ok && !ok) { ok = true; const std::string c = tef::cmdSquelchOpen() + tef::cmdTune(khz); t->write((const uint8_t*)c.data(), (int)c.size()); }
            else if (ok && L.kind == tef::Kind::Freq) { now = L.value; if (now == khz && !tuned) { tuned = true; tunedAt = secs(); } }
            else if (tuned && secs() > tunedAt + 0.3 && L.kind == tef::Kind::Signal) { gotS = true; level = L.level; }
            else if (tuned && L.kind == tef::Kind::Pi && L.piDoubt == 0) pi = L.pi;
            else if (tuned && L.kind == tef::Kind::Rds && L.errB < 2 && L.errD < 2 && (L.b >> 12) == 0) {
                const int seg = L.b & 3;
                const char c0 = (char)(L.d >> 8), c1 = (char)(L.d & 255);
                if (c0 >= 0x20 && c0 < 0x7f && c1 >= 0x20 && c1 < 0x7f) {
                    if ((psSeen >> seg & 1) && psPrev[seg * 2] == c0 && psPrev[seg * 2 + 1] == c1) psTwice |= 1u << seg;
                    psPrev[seg * 2] = ps[seg * 2] = c0; psPrev[seg * 2 + 1] = ps[seg * 2 + 1] = c1; psSeen |= 1u << seg;
                }
            }
        }
        if (tuned && gotS) {
            const double since = secs() - tunedAt;
            const bool fm = khz >= 64000;
            if (!fm && since > 1.2) break;                               // AM: frequency + signal only
            if (fm && (psTwice == 15 || (level < 20 && since > 2.0) || since > 6.0)) break;   // FM: the name, or give up
        }
    }
    if (ok) { t->write((const uint8_t*)"X\n", 2); t->drain(200); }
    t->close();
    if (!ok) return fail("The receiver did not answer \xE2\x80\x94 TEST it in step 1.");
    if (!tuned) return fail("It answered but did not confirm the frequency.");
    std::string ps8 = psTwice == 15 ? std::string(ps, 8) : "";
    while (!ps8.empty() && ps8.back() == ' ') ps8.pop_back();
    while (!ps8.empty() && ps8.front() == ' ') ps8.erase(0, 1);
    char x[64]; std::snprintf(x, sizeof x, ",\"level\":%.1f,\"pi\":%u", gotS ? level : -99.0, (unsigned)pi);
    return "{\"ok\":true,\"khz\":" + std::to_string(now) + x + ",\"ps\":\"" + jesc(ps8) + "\"}";
}

/** The sound inputs, as JSON: [{spec, input, name, card, usb}] — ONE ENTRY PER REAL INPUT, in plain words ("Realtek Line
 *  In", "Creative Sound Blaster Digital In", "USB Audio CODEC Line In"). `input` is the selector item to set (or ""). */
inline std::string listAudioJson() {
    std::string j = "{\"devices\":[";
#if defined(__linux__) && !defined(__ANDROID__)
    bool first = true, anyUsb = false;
    for (int c = 0; c < 32; ++c) {
        AlsaCtl ctl(c);
        if (!ctl.ok()) continue;
        snd_ctl_card_info ci; std::memset(&ci, 0, sizeof ci);
        if (::ioctl(ctl.fd, SNDRV_CTL_IOCTL_CARD_INFO, &ci) != 0) continue;
        const std::string cname((const char*)ci.name), mixer((const char*)ci.mixername), driver((const char*)ci.driver);
        const bool usb = driver == "USB-Audio";
        anyUsb |= usb;
        // ★ the maker, in the words a person knows the card by: an HDA codec's mixer name ("Realtek ALC887-VD" → Realtek),
        //   a USB card's own name ("USB Audio CODEC"), else the card's name
        std::string vendor = cname;
        if (!usb && !mixer.empty()) { vendor = mixer.substr(0, mixer.find(' ')); if (vendor == "HDA" || vendor == "Generic") vendor = cname; }
        std::vector<std::string> sel; std::vector<std::string> names; std::string selNow;
        for (const auto& id : ctl.ids()) {
            const std::string n = AlsaCtl::nameOf(id);
            names.push_back(n);
            if (sel.empty() && id.index == 0 && isSelector(n)) {
                sel = ctl.enumItems(id);
                // ★★ b103: the input the card is ON right now — the page preselects it when nothing is saved (the Beast showed
                //    "Microphone", the list's first entry, while the card was really on Line: Stuart nearly "fixed" it)
                snd_ctl_elem_value v; std::memset(&v, 0, sizeof v); v.id = id;
                if (::ioctl(ctl.fd, SNDRV_CTL_IOCTL_ELEM_READ, &v) == 0 && v.value.enumerated.item[0] < sel.size())
                    selNow = sel[v.value.enumerated.item[0]];
            }
        }
        auto has = [&](const char* w) { for (auto& n : names) if (n.find(w) != std::string::npos) return true; return false; };
        int dev = -1;
        bool firstAnalog = true;
        while (::ioctl(ctl.fd, SNDRV_CTL_IOCTL_PCM_NEXT_DEVICE, &dev) == 0 && dev >= 0) {
            snd_pcm_info pi; std::memset(&pi, 0, sizeof pi);
            pi.device = (unsigned)dev; pi.subdevice = 0; pi.stream = SNDRV_PCM_STREAM_CAPTURE;
            if (::ioctl(ctl.fd, SNDRV_CTL_IOCTL_PCM_INFO, &pi) != 0) continue;   // no capture on this device
            const std::string pname((const char*)pi.name);
            const std::string spec = "alsa:hw:" + std::to_string(c) + "," + std::to_string(dev);
            std::string lp; for (char ch : pname) lp += (char)std::tolower((unsigned char)ch);
            auto add = [&](const std::string& label, const std::string& input) {
                j += std::string(first ? "" : ",") + "{\"spec\":\"" + jesc(spec) + "\",\"input\":\"" + jesc(input) + "\",\"name\":\""
                   + jesc(label) + "\",\"detail\":\"" + jesc(cname + " \xE2\x80\x94 " + pname + " (hw:" + std::to_string(c) + "," + std::to_string(dev) + ")")
                   + "\",\"card\":" + std::to_string(c) + ",\"usb\":" + (usb ? "true" : "false")
                   + (!input.empty() && input == selNow ? ",\"current\":true" : "") + "}";
                first = false;
            };
            if (lp.find("digital") != std::string::npos || lp.find("iec958") != std::string::npos || lp.find("spdif") != std::string::npos) {
                add(vendor + " Digital In", ""); continue;
            }
            if (firstAnalog && !sel.empty()) {
                std::vector<std::string> seen;
                for (const auto& it : sel) { const std::string p = plainInput(it); if (std::find(seen.begin(), seen.end(), p) != seen.end()) continue; seen.push_back(p); add(vendor + " " + p, it); }
            } else if (sel.empty()) add(vendor + " " + (has("Line") ? "Line In" : has("Mic") ? "Microphone" : "Input"), "");
            // ★★ b103 (Stuart 12-07: "2 line ins are listed"): an HDA card's SECOND capture converter (hw:N,2) reads the same
            //    sockets through a second selector Setup never sets — listed, it was a second "Line In" that picked the wrong
            //    input. A card whose first device names its inputs lists them once, there.
            firstAnalog = false;
        }
    }
    j += std::string("],\"anyUsb\":") + (anyUsb ? "true" : "false") + ",\"note\":\"\"}";
#elif defined(__APPLE__)
    /* ★★ b104 THE MAC's SOUND INPUTS, LISTED (it was a note asking the owner to TYPE coreaudio:<name> — never a terminal-style
     *  step: GUI + wizard always). Every CoreAudio input by its own name, USB first; spec "coreaudio:<name>" is what the
     *  capture matches. ★ The Mac's built-in MICROPHONE is left out: a TEF's line-out cannot be wired to it, and streaming
     *  the room is the one failure this must never have (so is any non-USB input named a microphone). A built-in LINE input (older Macs) stays. No card number (-1):
     *  macOS has no ALSA mixer for the page to set, so the line-in fix and the level sliders are not offered here. */
    {
        auto devs = icom::listInputDevices();
        std::stable_sort(devs.begin(), devs.end(), [](const icom::InputDevice& a, const icom::InputDevice& b) { return a.usb && !b.usb; });
        bool first = true;
        for (const auto& d : devs) {
            std::string low; for (char ch : d.name) low += (char)std::tolower((unsigned char)ch);
            // ★ also an iPhone's Continuity microphone ("…'s iPhone Microphone") and other non-USB microphones — seen on this Mac
            if (!d.usb && low.find("microphone") != std::string::npos) continue;
            j += std::string(first ? "" : ",") + "{\"spec\":\"" + jesc("coreaudio:" + d.name) + "\",\"input\":\"\",\"name\":\"" + jesc(d.name)
               + "\",\"detail\":\"" + jesc(d.name + (d.usb ? " \xE2\x80\x94 USB" : "") + " (" + std::to_string(d.channels) + " ch)")
               + "\",\"card\":-1,\"usb\":" + (d.usb ? "true" : "false") + "}";
            first = false;
        }
    }
    // ★ anyUsb false: "auto" on a Mac means a device named "USB Audio CODEC" (an Icom's), not "the USB sound card" — the list
    //   names the real one instead. The first start asks for the microphone permission (macOS calls every input that).
    j += "],\"anyUsb\":false,\"note\":\"No sound inputs found \xE2\x80\x94 plug in the USB sound card the receiver is wired to, then REFRESH.\"}";
#else
    j += "],\"anyUsb\":false,\"note\":\"\"}";
#endif
    return j;
}

/** ★★ SET A CARD'S INPUT: the selector to `input` (an item name; "" = leave it), Capture on at 0 dB, and for a LINE input
 *  the boosts to 0 — through ELEM_WRITE (no amixer). Returns what was done, in words; "" = nothing to set. */
inline std::string applyInput(int card, const std::string& input, bool& ok) {
    ok = false;
#if defined(__linux__) && !defined(__ANDROID__)
    AlsaCtl ctl(card);
    if (!ctl.ok()) return "the card's control device could not be opened (the audio group?)";
    std::string said;
    const bool line = plainInput(input).find("Line") != std::string::npos;
    for (const auto& id : ctl.ids()) {
        const std::string n = AlsaCtl::nameOf(id);
        snd_ctl_elem_info in;
        if (!ctl.info(id, in) || !(in.access & SNDRV_CTL_ELEM_ACCESS_WRITE)) continue;
        if (isSelector(n) && id.index == 0 && !input.empty()) {
            const auto items = ctl.enumItems(id);
            for (size_t i = 0; i < items.size(); ++i) if (items[i] == input) { if (ctl.write(id, in, (long)i, true)) { said += n + " = " + input + "; "; ok = true; } }
        } else if (n == "Capture Switch" && in.type == SNDRV_CTL_ELEM_TYPE_BOOLEAN) {
            if (ctl.write(id, in, 1, false)) said += "Capture on; ";
        } else if (n == "Capture Volume" && in.type == SNDRV_CTL_ELEM_TYPE_INTEGER) {
            long raw;
            if (ctl.zeroDbRaw(id, in, raw) && ctl.write(id, in, raw, false)) said += "Capture 0 dB; ";
        } else if (line && in.type == SNDRV_CTL_ELEM_TYPE_INTEGER && n.find("Boost") != std::string::npos) {
            if (ctl.write(id, in, in.value.integer.min, false)) said += n + " 0; ";
        }
    }
    if (!said.empty()) ok = true;
    return said;
#else
    (void)card; (void)input; return "";
#endif
}

/* ★★ THE INPUT'S OWN LEVEL CONTROLS (Stuart 12-06, "like the Windows Line In slider"): the card's capture volume(s),
 *  boost(s) and capture switch — only elements the card really has, each in its own range (dB from its TLV where it has
 *  one). Set live from the page while LISTEN's meters run; kept in the radio's config (tefMixer, by element NAME — numids
 *  are not stable across boots) and set again before every capture start. */
inline bool mixerElemWanted(const std::string& n) {
    return n.find("Capture Volume") != std::string::npos || n.find("Capture Switch") != std::string::npos || n.find("Boost") != std::string::npos;
}
inline std::string mixerCtlsJson(int card) {
#if defined(__linux__) && !defined(__ANDROID__)
    AlsaCtl ctl(card);
    if (!ctl.ok()) return "{\"ctls\":[],\"why\":\"the card's control device could not be opened (the audio group?)\"}";
    std::string j = "{\"ctls\":[";
    bool first = true;
    for (const auto& id : ctl.ids()) {
        const std::string n = AlsaCtl::nameOf(id);
        if (!mixerElemWanted(n) || id.iface != SNDRV_CTL_ELEM_IFACE_MIXER) continue;
        snd_ctl_elem_info in;
        if (!ctl.info(id, in) || !(in.access & SNDRV_CTL_ELEM_ACCESS_WRITE)) continue;
        const bool isBool = in.type == SNDRV_CTL_ELEM_TYPE_BOOLEAN;
        if (!isBool && in.type != SNDRV_CTL_ELEM_TYPE_INTEGER) continue;
        snd_ctl_elem_value v; std::memset(&v, 0, sizeof v); v.id = id;
        if (::ioctl(ctl.fd, SNDRV_CTL_IOCTL_ELEM_READ, &v) != 0) continue;
        const long cur = v.value.integer.value[0];
        long lo = isBool ? 0 : in.value.integer.min, hi = isBool ? 1 : in.value.integer.max;
        // dB of the ends, where the element has a dB scale
        std::string dbs;
        if (!isBool) {
            alignas(snd_ctl_tlv) unsigned char buf[sizeof(snd_ctl_tlv) + 64 * sizeof(unsigned)];
            snd_ctl_tlv* t = (snd_ctl_tlv*)buf; std::memset(buf, 0, sizeof buf);
            t->numid = in.id.numid; t->length = 64 * sizeof(unsigned);
            if (::ioctl(ctl.fd, SNDRV_CTL_IOCTL_TLV_READ, t) == 0) {
                const unsigned* d = t->tlv;
                double a = NAN, b = NAN;
                if (d[0] == 1) { a = (int)d[2] / 100.0; b = a + (hi - lo) * (int)(d[3] & 0xFFFF) / 100.0; }
                else if (d[0] == 4 || d[0] == 5) { a = (int)d[2] / 100.0; b = (int)d[3] / 100.0; }
                if (std::isfinite(a) && std::isfinite(b)) { char x[64]; std::snprintf(x, sizeof x, ",\"dbLo\":%.2f,\"dbHi\":%.2f", a, b); dbs = x; }
            }
        }
        j += std::string(first ? "" : ",") + "{\"name\":\"" + jesc(n) + "\",\"bool\":" + (isBool ? "true" : "false") + ",\"min\":" + std::to_string(lo)
           + ",\"max\":" + std::to_string(hi) + ",\"value\":" + std::to_string(cur) + dbs + "}";
        first = false;
    }
    return j + "]}";
#else
    (void)card; return "{\"ctls\":[]}";
#endif
}
/** Set one wanted element by NAME, clamped to its own range. False = not there / refused. */
inline bool mixerSet(int card, const std::string& name, long value) {
#if defined(__linux__) && !defined(__ANDROID__)
    if (!mixerElemWanted(name)) return false;
    AlsaCtl ctl(card);
    if (!ctl.ok()) return false;
    for (const auto& id : ctl.ids()) {
        if (AlsaCtl::nameOf(id) != name || id.iface != SNDRV_CTL_ELEM_IFACE_MIXER) continue;
        snd_ctl_elem_info in;
        if (!ctl.info(id, in) || !(in.access & SNDRV_CTL_ELEM_ACCESS_WRITE)) return false;
        const bool isBool = in.type == SNDRV_CTL_ELEM_TYPE_BOOLEAN;
        if (!isBool && in.type != SNDRV_CTL_ELEM_TYPE_INTEGER) return false;
        const long v = isBool ? (value ? 1 : 0) : std::max((long)in.value.integer.min, std::min((long)in.value.integer.max, value));
        return ctl.write(id, in, v, false);
    }
    return false;
#else
    (void)card; (void)name; (void)value; return false;
#endif
}
/** "Name=value;Name=value" (the config's tefMixer) applied in order; names the card lacks are skipped. */
inline void mixerApplySaved(int card, const std::string& saved) {
    size_t p = 0;
    while (p < saved.size()) {
        size_t e = saved.find(';', p); if (e == std::string::npos) e = saved.size();
        const std::string kv = saved.substr(p, e - p);
        const size_t eq = kv.find('=');
        if (eq != std::string::npos) mixerSet(card, kv.substr(0, eq), std::atol(kv.c_str() + eq + 1));
        p = e + 1;
    }
}
/* ★★ 12-10 THE CAPTURE VOLUME, IN dB — what the AUTO SETUP sets and the CLIPPING PROTECTION steps (tef_level.h). One
 *  element: "Capture Volume" where the card has it, else the first "… Capture Volume" with a dB scale (a USB card's "Mic
 *  Capture Volume"). Only a LINEAR dB scale (DB_SCALE / DB_MINMAX) counts: without one a raw step means nothing in dB, and
 *  neither the auto level nor the protection is offered on that card (no dead controls — AGENTS.md). */
struct CapCtl {
    bool ok = false;
    std::string name, why;
    long raw = 0, min = 0, max = 0;
    double dbMin = 0, dbMax = 0;
    double stepDb() const { return max > min ? (dbMax - dbMin) / (double)(max - min) : 0.0; }
    double dbAt(long r) const { return dbMin + (double)(r - min) * stepDb(); }
    long rawFor(double db) const {
        const double s = stepDb();
        if (!(s > 0)) return raw;
        return std::max(min, std::min(max, min + (long)std::lround((db - dbMin) / s)));
    }
};
/** "alsa:hw:2,0" or a capture's description ("ALSA hw:2,0 …") → 2; −1 if neither names a card. */
inline int cardOf(const std::string& specOrDesc) {
    size_t at = specOrDesc.find("hw:");
    int c = -1;
    if (at != std::string::npos && std::sscanf(specOrDesc.c_str() + at + 3, "%d", &c) == 1 && c >= 0 && c < 32) return c;
    return -1;
}
inline bool captureFind(int card, CapCtl& out) {
    out = CapCtl{};
#if defined(__linux__) && !defined(__ANDROID__)
    if (card < 0) { out.why = "the input is not an ALSA sound card"; return false; }
    AlsaCtl ctl(card);
    if (!ctl.ok()) { out.why = "the card's control device could not be opened (the audio group?)"; return false; }
    CapCtl best; int bestRank = 99;
    bool anyCapture = false;
    for (const auto& id : ctl.ids()) {
        const std::string n = AlsaCtl::nameOf(id);
        if (n.find("Capture Volume") == std::string::npos || id.iface != SNDRV_CTL_ELEM_IFACE_MIXER || id.index != 0) continue;
        snd_ctl_elem_info in;
        if (!ctl.info(id, in) || !(in.access & SNDRV_CTL_ELEM_ACCESS_WRITE) || in.type != SNDRV_CTL_ELEM_TYPE_INTEGER) continue;
        anyCapture = true;
        alignas(snd_ctl_tlv) unsigned char buf[sizeof(snd_ctl_tlv) + 64 * sizeof(unsigned)];
        snd_ctl_tlv* t = (snd_ctl_tlv*)buf; std::memset(buf, 0, sizeof buf);
        t->numid = in.id.numid; t->length = 64 * sizeof(unsigned);
        if (::ioctl(ctl.fd, SNDRV_CTL_IOCTL_TLV_READ, t) != 0) continue;
        const unsigned* d = t->tlv;
        if (d[0] == 0 /* CONTAINER */ && d[1] >= 16) d += 2;   // one item inside a container
        const long lo = in.value.integer.min, hi = in.value.integer.max;
        double a = NAN, b = NAN;
        if (d[0] == 1) { a = (int)d[2] / 100.0; b = a + (hi - lo) * (int)(d[3] & 0xFFFF) / 100.0; }
        else if (d[0] == 4 || d[0] == 5) { a = (int)d[2] / 100.0; b = (int)d[3] / 100.0; }
        if (!std::isfinite(a) || !std::isfinite(b) || hi <= lo || b <= a) continue;
        snd_ctl_elem_value v; std::memset(&v, 0, sizeof v); v.id = id;
        if (::ioctl(ctl.fd, SNDRV_CTL_IOCTL_ELEM_READ, &v) != 0) continue;
        const int rank = n == "Capture Volume" ? 0 : 1;
        if (rank >= bestRank) continue;
        bestRank = rank;
        best.ok = true; best.name = n; best.min = lo; best.max = hi; best.dbMin = a; best.dbMax = b; best.raw = v.value.integer.value[0];
    }
    if (best.ok) { out = best; return true; }
    out.why = anyCapture ? "this card's capture level has no dB scale" : "this card has no capture level to set";
    return false;
#else
    (void)card; out.why = "only on a Linux server's ALSA sound card"; return false;
#endif
}
/** "Name=value;…" with `name` set to `value` (added if missing) — the radio's tefMixer after the level moved. */
inline std::string mixerWith(const std::string& saved, const std::string& name, long value) {
    std::string out; bool done = false;
    size_t p = 0;
    while (p < saved.size()) {
        size_t e = saved.find(';', p); if (e == std::string::npos) e = saved.size();
        const std::string kv = saved.substr(p, e - p);
        const size_t eq = kv.find('=');
        if (!kv.empty()) {
            if (!out.empty()) out += ";";
            if (eq != std::string::npos && kv.substr(0, eq) == name) { out += name + "=" + std::to_string(value); done = true; }
            else out += kv;
        }
        p = e + 1;
    }
    if (!done) { if (!out.empty()) out += ";"; out += name + "=" + std::to_string(value); }
    return out;
}

/** Before a TEF's capture starts: its chosen input (selector + line defaults), then the owner's saved levels. */
inline void prepareCapture(const std::string& spec, const std::string& input, const std::string& saved) {
    int c = -1, d = 0;
    if (spec.rfind("alsa:hw:", 0) != 0 || std::sscanf(spec.c_str() + 8, "%d,%d", &c, &d) < 1 || c < 0) return;
    bool ok = false;
    if (!input.empty()) (void)applyInput(c, input, ok);
    if (!saved.empty()) mixerApplySaved(c, saved);
}

/** The LINE-IN FIX for the setup page: ELEM_WRITE first; amixer only where the ioctls set nothing. JSON {ok, said}. */
inline std::string mixerFixJson(int card, const std::string& input = "") {
#if defined(__linux__) && !defined(__ANDROID__)
    if (card < 0 || card > 31) return "{\"ok\":false,\"said\":\"no such card\"}";
    bool ok = false;
    const std::string said = applyInput(card, input, ok);
    if (ok) return "{\"ok\":true,\"said\":\"" + jesc(said) + "\"}";
    if (::access("/usr/bin/amixer", X_OK) == 0 || ::access("/bin/amixer", X_OK) == 0) {
        const std::string c = std::to_string(card);
        const int a = ::system(("amixer -q -c " + c + " sset 'Input Source' Line 2>/dev/null; amixer -q -c " + c + " sset Capture 0dB cap 2>/dev/null; amixer -q -c " + c + " sset 'Line Boost' 0 2>/dev/null").c_str());
        (void)a;
        return "{\"ok\":true,\"said\":\"set through amixer\"}";
    }
    return "{\"ok\":false,\"said\":\"" + jesc(said.empty() ? "This card has no input selector or capture level to set." : said) + "\"}";
#else
    (void)card; (void)input; return "{\"ok\":false,\"said\":\"Only on Linux.\"}";
#endif
}

inline std::string audioStatsJson(const std::vector<int16_t>& pcm, int rate, int ch, const std::string& device, bool wav);
/** ★★ WHAT AN INPUT IS HEARING: `secs` (0.2–5) of capture from `spec`. JSON: peaks and RMS per channel in dBFS, and
 *  the flags an owner needs — silence, clipping (> −1 dBFS), mono-only (L = R or one side dead), hum (50/60 Hz) — and,
 *  with `wav`, the capture as a base64 16-bit stereo WAV for the page to play. */
inline std::string audioTestJson(const std::string& spec, double secs, bool wav) {
    auto fail = [&](const std::string& why) { return "{\"ok\":false,\"why\":\"" + jesc(why) + "\"}"; };
    if (spec.empty() || spec.size() > 200 || spec == "none") return fail("Choose an input first.");
    secs = std::max(0.2, std::min(5.0, secs));
    std::string err;
    auto cap = icom::makeAudio(spec, "", err);
    if (!cap) return fail(err.empty() ? "That input could not be opened." : err);
    std::mutex m;
    std::vector<int16_t> pcm;
    int ch = 2, rate = 48000;
    const size_t want = (size_t)(secs * 48000) * 2;
    std::atomic<bool> full{false};
    if (!cap->start([&](const int16_t* p, int frames, int c, int r) {
            std::lock_guard<std::mutex> lk(m);
            ch = c; rate = r;
            for (int i = 0; i < frames && pcm.size() < want; ++i) {
                pcm.push_back(p[i * c]);
                pcm.push_back(c > 1 ? p[i * c + 1] : p[i * c]);
            }
            if (pcm.size() >= want) full.store(true);
        }, err)) {
        const bool busy = err.find("busy") != std::string::npos || err.find("Busy") != std::string::npos;
        return fail(busy ? "The input is busy \xE2\x80\x94 a running TEF radio (or PulseAudio / PipeWire) holds it. If that radio is this "
                           "TEF, its audio already reaches listeners; pause the radio to test here."
                         : "The input did not start: " + err);
    }
    const auto t0 = std::chrono::steady_clock::now();
    while (!full.load() && std::chrono::steady_clock::now() - t0 < std::chrono::duration<double>(secs + 1.5))
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    cap->stop();
    std::lock_guard<std::mutex> lk(m);
    return audioStatsJson(pcm, rate, ch, cap->describe(), wav);
}
/** Levels, flags and (with `wav`) the WAV of interleaved stereo int16 — shared by the device test above and a running
 *  TEF radio's own live audio (local_sdr_shim.cpp tef-audiotest: the radio holds the input, so it measures its own). */
inline std::string audioStatsJson(const std::vector<int16_t>& pcm, int rate, int ch, const std::string& device, bool wav) {
    auto fail = [&](const std::string& why) { return "{\"ok\":false,\"why\":\"" + jesc(why) + "\"}"; };
    const size_t n = pcm.size() / 2;
    if (n < 2000) return fail("The input opened but sent no audio.");
    double pk[2] = {0, 0}, ss[2] = {0, 0}, sd = 0;
    for (size_t i = 0; i < n; ++i)
        for (int c = 0; c < 2; ++c) { const double v = pcm[i * 2 + c] / 32768.0; pk[c] = std::max(pk[c], std::fabs(v)); ss[c] += v * v; if (c == 1) sd += std::pow(pcm[i * 2] / 32768.0 - v, 2); }
    auto db = [](double v) { return v > 1e-7 ? 20 * std::log10(v) : -140.0; };
    const double rms[2] = { std::sqrt(ss[0] / n), std::sqrt(ss[1] / n) };
    // ★ hum: the 50 / 60 Hz bins (and their 2nd harmonic) against the whole signal, on the L+R sum (Goertzel)
    auto goertzel = [&](double f) {
        const double w = 2 * M_PI * f / rate, cw = 2 * std::cos(w);
        double s1 = 0, s2 = 0;
        for (size_t i = 0; i < n; ++i) { const double x = (pcm[i * 2] + pcm[i * 2 + 1]) / 65536.0, s0 = x + cw * s1 - s2; s2 = s1; s1 = s0; }
        return std::sqrt(std::max(0.0, s1 * s1 + s2 * s2 - cw * s1 * s2)) * 2 / n;
    };
    const double hum = std::max(goertzel(50) + goertzel(100), goertzel(60) + goertzel(120));
    const double sumRms = std::max(1e-9, (rms[0] + rms[1]) / 2);
    const bool silent = std::max(pk[0], pk[1]) < 0.003;                    // ≈ −50 dBFS
    size_t clips = 0;
    for (size_t i = 0; i < n * 2; ++i) if (pcm[i] >= 32700 || pcm[i] <= -32700) ++clips;
    const bool clip = std::max(pk[0], pk[1]) > 0.891 || clips > 2;         // > −1 dBFS, or samples at full scale
    const bool oneSide = !silent && (db(rms[0]) - db(rms[1]) > 30 || db(rms[1]) - db(rms[0]) > 30);
    const bool same = !silent && !oneSide && std::sqrt(sd / n) < sumRms * 0.01;   // L and R the same: mono in, or a mono cable
    const bool humBad = !silent && hum > sumRms * 0.3 && hum > 0.001;
    char b[512];
    std::snprintf(b, sizeof b, "{\"ok\":true,\"secs\":%.2f,\"rate\":%d,\"channels\":%d,\"peakL\":%.1f,\"peakR\":%.1f,\"rmsL\":%.1f,\"rmsR\":%.1f,"
                  "\"silent\":%s,\"clip\":%s,\"oneSide\":%s,\"mono\":%s,\"hum\":%s,\"device\":\"%s\"",
                  n / (double)rate, rate, ch, db(pk[0]), db(pk[1]), db(rms[0]), db(rms[1]), silent ? "true" : "false", clip ? "true" : "false",
                  oneSide ? "true" : "false", same ? "true" : "false", humBad ? "true" : "false", jesc(device).c_str());
    std::string j = b;
    if (wav) {
        std::string w(44, '\0');
        auto put32 = [&](size_t at, uint32_t v) { for (int i = 0; i < 4; ++i) w[at + i] = (char)((v >> (8 * i)) & 255); };
        auto put16 = [&](size_t at, uint16_t v) { w[at] = (char)(v & 255); w[at + 1] = (char)(v >> 8); };
        std::memcpy(&w[0], "RIFF", 4); put32(4, (uint32_t)(36 + n * 4)); std::memcpy(&w[8], "WAVEfmt ", 8);
        put32(16, 16); put16(20, 1); put16(22, 2); put32(24, (uint32_t)rate); put32(28, (uint32_t)rate * 4); put16(32, 4); put16(34, 16);
        std::memcpy(&w[36], "data", 4); put32(40, (uint32_t)(n * 4));
        for (size_t i = 0; i < n * 2; ++i) { w += (char)(pcm[i] & 255); w += (char)((pcm[i] >> 8) & 255); }
        static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string e; e.reserve(w.size() * 4 / 3 + 4);
        for (size_t i = 0; i < w.size(); i += 3) {
            const uint32_t v = ((uint8_t)w[i] << 16) | ((i + 1 < w.size() ? (uint8_t)w[i + 1] : 0) << 8) | (i + 2 < w.size() ? (uint8_t)w[i + 2] : 0);
            e += T[(v >> 18) & 63]; e += T[(v >> 12) & 63];
            e += i + 1 < w.size() ? T[(v >> 6) & 63] : '='; e += i + 2 < w.size() ? T[v & 63] : '=';
        }
        j += ",\"wav\":\"" + e + "\"";
    }
    return j + "}";
}

}  // namespace tefonboard
