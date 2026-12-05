// vibe_log_ring.h — b101 THE OWNER'S "DOWNLOAD LOG" (Stuart 12-01: a tester away from home could not send his log —
// "Can I do it remotely?"). Each process keeps the last part of its own log in memory so the Setup page can hand it over.
//
// ── How ─────────────────────────────────────────────────────────────────────────────────────────────────────────────
//   install(): stderr (fd 2) becomes a pipe; one thread reads it, writes every byte on to the ORIGINAL stderr (journald,
//   docker logs and the terminal see exactly what they saw before) and keeps a copy in a bounded ring (kCap). LOGI /
//   fprintf(stderr) need no change. origFd() is the real stderr — the crash handler writes THERE (a dying process must
//   never leave its crash report stuck in the pipe).
//   text(): the ring, oldest first, starting at a line boundary. Public IPv4 addresses are masked (a.b.x.x) — owners
//   paste these files into public chats; private / loopback / CGNAT addresses stay (they explain networks, not people).
//
// ── Bounds (★★★ NO OOM EVER — 256 MB boxes) ──────────────────────────────────────────────────────────────────────────
//   kCap = 512 KB per process, trimmed to 3/4 when full: at most ~512 KB plus one read (4 KB). Off on Windows and Android
//   (Windows has no tee here yet; Android logs go to logcat — logcatText() reads this app's own lines instead).
#pragma once
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace vibelogring {

constexpr size_t kCap = 512 * 1024;

struct Ring {
    std::mutex m;
    std::string buf;
    bool on = false;
    int orig = 2;
};
inline Ring& ring() { static Ring* r = new Ring(); return *r; }   // ★ never destroyed: the reader thread outlives main's statics

/** The real stderr (2 until install() runs). */
inline int origFd() { return ring().orig; }
inline bool active() { return ring().on; }

inline void append(const char* p, size_t n) {
    Ring& r = ring();
    std::lock_guard<std::mutex> l(r.m);
    r.buf.append(p, n);
    if (r.buf.size() > kCap) {
        size_t cut = r.buf.size() - kCap * 3 / 4;
        const size_t nl = r.buf.find('\n', cut);
        cut = nl == std::string::npos ? cut : nl + 1;
        r.buf.erase(0, cut);
    }
}

/** stderr through the ring. Once, early in main() — before any thread writes to stderr. False = left as it was. */
inline bool install() {
#if defined(_WIN32) || defined(__ANDROID__)
    return false;
#else
    Ring& r = ring();
    if (r.on) return true;
    int p[2];
    if (::pipe(p) != 0) return false;
    const int orig = ::dup(2);
    if (orig < 0) { ::close(p[0]); ::close(p[1]); return false; }
    std::fflush(stderr);
    if (::dup2(p[1], 2) < 0) { ::close(p[0]); ::close(p[1]); ::close(orig); return false; }
    ::close(p[1]);
    r.orig = orig;
    r.on = true;
    const int rd = p[0];
    std::thread([rd, orig] {
        char b[4096];
        for (;;) {
            const ssize_t n = ::read(rd, b, sizeof b);
            if (n <= 0) break;
            for (ssize_t off = 0; off < n;) {                       // ★ every byte on to the real stderr first
                const ssize_t w = ::write(orig, b + off, (size_t)(n - off));
                if (w <= 0) break;
                off += w;
            }
            append(b, (size_t)n);
        }
    }).detach();
    return true;
#endif
}

/** A public IPv4 address → a.b.x.x; private, loopback, link-local and CGNAT ranges kept. */
inline std::string maskIps(const std::string& s) {
    std::string out; out.reserve(s.size());
    size_t i = 0;
    auto digit = [](char c) { return c >= '0' && c <= '9'; };
    while (i < s.size()) {
        if (digit(s[i]) && (i == 0 || (!digit(s[i - 1]) && s[i - 1] != '.'))) {
            int oct[4]; size_t j = i; int k = 0; bool ok = true;
            for (; k < 4; ++k) {
                if (j >= s.size() || !digit(s[j])) { ok = false; break; }
                int v = 0, nd = 0;
                while (j < s.size() && digit(s[j]) && nd < 4) { v = v * 10 + (s[j] - '0'); ++j; ++nd; }
                if (nd > 3 || v > 255) { ok = false; break; }
                oct[k] = v;
                if (k < 3) { if (j < s.size() && s[j] == '.') ++j; else { ok = false; break; } }
            }
            if (ok && k == 4 && (j >= s.size() || (!digit(s[j]) && !(s[j] == '.' && j + 1 < s.size() && digit(s[j + 1]))))) {
                const bool priv = oct[0] == 10 || oct[0] == 127 || oct[0] == 0 || (oct[0] == 192 && oct[1] == 168)
                               || (oct[0] == 172 && oct[1] >= 16 && oct[1] <= 31) || (oct[0] == 169 && oct[1] == 254)
                               || (oct[0] == 100 && oct[1] >= 64 && oct[1] <= 127) || oct[0] >= 224;
                if (priv) out.append(s, i, j - i);
                else out += std::to_string(oct[0]) + "." + std::to_string(oct[1]) + ".x.x";
                i = j;
                continue;
            }
            // not an address: copy the digit run as it is
            while (i < s.size() && (digit(s[i]) || s[i] == '.')) out += s[i++];
            continue;
        }
        out += s[i++];
    }
    return out;
}

/** The ring, oldest first, from a whole line, IPs masked. Empty when install() never ran. */
inline std::string text() {
    std::string t;
    {
        Ring& r = ring();
        std::lock_guard<std::mutex> l(r.m);
        t = r.buf;
    }
    return maskIps(t);
}

}  // namespace vibelogring
