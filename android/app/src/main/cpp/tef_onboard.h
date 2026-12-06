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
    j += std::string("],\"canOpen\":") + (dialout ? "true" : "false") + "}";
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
        return fail(why);
    }
    const bool fm = khz >= 64000;
    std::string j = "{\"ok\":true,\"port\":\"" + jesc(port) + "\",\"khz\":" + std::to_string(khz) + ",\"fm\":" + (fm ? "true" : "false");
    if (gotS) { char b[32]; std::snprintf(b, sizeof b, "%.1f", level); j += std::string(",\"level\":") + b; }
    if (pi) { char b[8]; std::snprintf(b, sizeof b, "%04X", pi); j += std::string(",\"pi\":\"") + b + "\""; }
    j += ",\"ps\":\"" + jesc(psSeen == 15 ? std::string(ps) : std::string()) + "\"}";
    return j;
}

/** The sound inputs, as JSON: [{spec, name, mixer}] — Linux ALSA capture PCMs (/proc/asound/pcm). */
inline std::string listAudioJson() {
    std::string j = "{\"devices\":[";
#if defined(__linux__)
    std::string pcm = slurp("/proc/asound/pcm", 16384);
    bool first = true;
    size_t pos = 0;
    while (pos < pcm.size()) {
        size_t e = pcm.find('\n', pos);
        if (e == std::string::npos) e = pcm.size();
        const std::string line = pcm.substr(pos, e - pos);
        pos = e + 1;
        int card = -1, dev = -1;
        if (std::sscanf(line.c_str(), "%d-%d:", &card, &dev) != 2 || line.find("capture") == std::string::npos) continue;
        std::string devName;
        { size_t a = line.find(": "); if (a != std::string::npos) { size_t b = line.find(" :", a + 2); devName = line.substr(a + 2, b == std::string::npos ? std::string::npos : b - a - 2); } }
        const std::string cardName = slurp("/proc/asound/card" + std::to_string(card) + "/id", 64);
        std::string longName;
        { const std::string cards = slurp("/proc/asound/cards", 8192); char k[16]; std::snprintf(k, sizeof k, "%2d [", card);
          const size_t a = cards.find(k); if (a != std::string::npos) { const size_t b = cards.find("]: ", a); const size_t c = cards.find('\n', a);
            if (b != std::string::npos && c != std::string::npos && b < c) { longName = cards.substr(b + 3, c - b - 3); const size_t d = longName.find(" - "); if (d != std::string::npos) longName = longName.substr(d + 3); } } }
        const bool usb = slurp("/proc/asound/card" + std::to_string(card) + "/usbid", 32).size() > 0;
        const std::string spec = "alsa:hw:" + std::to_string(card) + "," + std::to_string(dev);
        const std::string name = (longName.empty() ? cardName : longName) + " \xE2\x80\x94 " + devName + " (hw:" + std::to_string(card) + "," + std::to_string(dev) + ")" + (usb ? " \xC2\xB7 USB" : "");
        j += std::string(first ? "" : ",") + "{\"spec\":\"" + jesc(spec) + "\",\"name\":\"" + jesc(name) + "\",\"card\":" + std::to_string(card)
           + ",\"usb\":" + (usb ? "true" : "false") + "}";
        first = false;
    }
    j += "],\"note\":\"\"}";
#elif defined(__APPLE__)
    j += "],\"note\":\"On a Mac type coreaudio:<part of the input's name> (e.g. coreaudio:USB Audio) and allow VibeServer the microphone.\"}";
#else
    j += "],\"note\":\"\"}";
#endif
    return j;
}

/** ★ The LINE-IN FIX on an ALSA card (Input Source = Line, Capture 0 dB / on, Line Boost 0) — through amixer, which a
 *  Linux box with sound usually has; where it is missing or the card has no such control, said so. JSON {ok, said}. */
inline std::string mixerFixJson(int card) {
#if defined(__linux__)
    if (card < 0 || card > 31) return "{\"ok\":false,\"said\":\"no such card\"}";
    if (::access("/usr/bin/amixer", X_OK) != 0 && ::access("/bin/amixer", X_OK) != 0)
        return "{\"ok\":false,\"said\":\"amixer is not installed here (apt install alsa-utils), so the mixer cannot be set from this page.\"}";
    const std::string c = std::to_string(card);
    std::string ctl;
    { FILE* p = ::popen(("amixer -c " + c + " scontrols 2>&1").c_str(), "r"); if (p) { char b[256]; while (std::fgets(b, sizeof b, p)) ctl += b; ::pclose(p); } }
    std::string said;
    auto run = [&](const std::string& name, const std::string& args) {
        if (ctl.find("'" + name + "'") == std::string::npos) return;
        const std::string cmd = "amixer -q -c " + c + " sset '" + name + "' " + args + " 2>&1";
        const int rc = ::system(cmd.c_str());
        said += name + (rc == 0 ? ": set" : ": refused") + "; ";
    };
    run("Input Source", "Line");
    run("Capture", "0dB cap");
    run("Line Boost", "0");
    run("Line Boost Volume", "0");
    run("Mic Boost", "0");
    if (said.empty()) return "{\"ok\":false,\"said\":\"This card has no Input Source / Capture / Line Boost controls \xE2\x80\x94 nothing to set.\"}";
    ::system(("alsactl store " + c + " >/dev/null 2>&1").c_str());   // ★ kept over a reboot where alsactl may write
    return "{\"ok\":true,\"said\":\"" + jesc(said) + "\"}";
#else
    (void)card; return "{\"ok\":false,\"said\":\"Only on Linux.\"}";
#endif
}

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
    const bool clip = std::max(pk[0], pk[1]) > 0.891;                      // > −1 dBFS
    const bool oneSide = !silent && (db(rms[0]) - db(rms[1]) > 30 || db(rms[1]) - db(rms[0]) > 30);
    const bool same = !silent && !oneSide && std::sqrt(sd / n) < sumRms * 0.01;   // L and R the same: mono in, or a mono cable
    const bool humBad = !silent && hum > sumRms * 0.3 && hum > 0.001;
    char b[512];
    std::snprintf(b, sizeof b, "{\"ok\":true,\"secs\":%.2f,\"rate\":%d,\"channels\":%d,\"peakL\":%.1f,\"peakR\":%.1f,\"rmsL\":%.1f,\"rmsR\":%.1f,"
                  "\"silent\":%s,\"clip\":%s,\"oneSide\":%s,\"mono\":%s,\"hum\":%s,\"device\":\"%s\"",
                  n / (double)rate, rate, ch, db(pk[0]), db(pk[1]), db(rms[0]), db(rms[1]), silent ? "true" : "false", clip ? "true" : "false",
                  oneSide ? "true" : "false", same ? "true" : "false", humBad ? "true" : "false", jesc(cap->describe()).c_str());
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
