// VibeSDR V5 — clean-room, GPL-free TCP socket wrapper (POSIX). See net_shim.h.
#include "net_shim.h"

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include "vibe_sock.h"   // ★ close / errno / EINPROGRESS / SO_REUSEADDR — the four that differ on Windows
#include <chrono>
#include <cstring>
#include <cctype>
#include <string>
#include <string_view>
#include <stdexcept>

namespace net {

// ── Socket ──────────────────────────────────────────────────────────────────
Socket::~Socket() { close(); }

/* ★★★ open_ IS "STILL USABLE", NOT "STILL HOLDS AN fd" (12-17, the Air stopped taking listeners).
 *  recvRaw/sendRaw set open_=false when the PEER goes first — EOF, a failed send, POLLHUP — and leave
 *  the descriptor for the owner to close. close(), closeAfterFlush() and so ~Socket() all returned on
 *  !open_, so that descriptor was NEVER closed: 162 of them reached the 256-fd limit in 3½ h of tunnel
 *  traffic, and the radio could then neither adopt the front door's connections nor reach the directory.
 *  Both now close whatever fd is still held; only the shutdown / flush is skipped for a dead connection.
 *  test_net_shim_close.cpp. */
void Socket::closeAfterFlush() {
    if (!open_) {                        // the peer went first: nothing to flush, but the fd is still ours
        if (fd_ >= 0) { vibesock::close(fd_); fd_ = -1; }
        return;
    }
    open_ = false;
    if (fd_ < 0) return;
    ::shutdown(fd_, SHUT_WR);            // flush what is queued, then FIN — not an abort
    // Drain whatever the peer had already sent, so the close cannot become a reset. Bounded:
    // 8 KB or ~20 ms, whichever comes first.
    char sink[1024];
    const auto start = std::chrono::steady_clock::now();
    int drained = 0;
    for (;;) {
        struct pollfd pf { fd_, POLLIN, 0 };
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - start).count();
        if (ms >= 20 || drained >= 8192) break;
        const int pr = ::poll(&pf, 1, (int)(20 - ms));
        if (pr <= 0) break;
        const ssize_t n = ::recv(fd_, sink, sizeof sink, MSG_DONTWAIT);
        if (n <= 0) break;               // EOF or would-block: nothing left worth draining
        drained += (int)n;
    }
    vibesock::close(fd_); fd_ = -1;
}

void Socket::shutdownBoth() {
    if (open_ && fd_ >= 0) ::shutdown(fd_, SHUT_RDWR);
}

void Socket::close() {
    const bool wasOpen = open_;
    open_ = false;
    if (fd_ >= 0) { if (wasOpen) ::shutdown(fd_, SHUT_RDWR); vibesock::close(fd_); fd_ = -1; }
}

std::string Socket::peerAddress() {
    if (!effAddr_.empty()) return effAddr_;   // real client, via a trusted proxy
    return socketPeerAddress();
}

std::string Socket::socketPeerAddress() {
    // ★★★ ASKED ONCE AND REMEMBERED. This called getpeername() EVERY time, and getpeername fails
    //     with ENOTCONN the moment the peer has gone — so a connection that closed quickly was
    //     logged with NO ADDRESS AT ALL. The owner's connection history filled with rows reading
    //     "—", 0s, no client: unattributable entries on a public receiver, where the whole point
    //     of the log is being able to see who was here and block them by name (Stuart, 2026-08-15,
    //     looking at his own admin page: "look at all these with no IP address").
    // ★★ The address is a FACT ABOUT THE CONNECTION, fixed the moment it is accepted, so caching
    //    it is not an optimisation — it is the difference between recording what happened and
    //    recording what was still true when we got round to asking.
    // ★ IPv6-aware: a v4-mapped address (::ffff:a.b.c.d) is unwrapped to its IPv4 form, which is
    //   what the ban list, the geo lookup and the loopback test all expect. Reading a v6 peer
    //   through a sockaddr_in used to yield a plausible-looking WRONG address.
    if (!cachedAddr_.empty()) return cachedAddr_;
    if (fd_ < 0) return "";
    struct sockaddr_storage ss {};
    socklen_t len = sizeof(ss);
    if (::getpeername(fd_, (struct sockaddr*)&ss, &len) != 0) return "";
    char buf[INET6_ADDRSTRLEN] = {0};
    if (ss.ss_family == AF_INET) {
        const auto* a4 = reinterpret_cast<const sockaddr_in*>(&ss);
        if (!::inet_ntop(AF_INET, &a4->sin_addr, buf, sizeof buf)) return "";
    } else if (ss.ss_family == AF_INET6) {
        const auto* a6 = reinterpret_cast<const sockaddr_in6*>(&ss);
        if (IN6_IS_ADDR_V4MAPPED(&a6->sin6_addr)) {
            struct in_addr v4 {};
            std::memcpy(&v4, reinterpret_cast<const uint8_t*>(&a6->sin6_addr) + 12, 4);
            if (!::inet_ntop(AF_INET, &v4, buf, sizeof buf)) return "";
        } else if (!::inet_ntop(AF_INET6, &a6->sin6_addr, buf, sizeof buf)) {
            return "";
        }
    } else {
        return "";
    }
    cachedAddr_ = buf;
    return cachedAddr_;
}

std::string Socket::socketLocalAddress() {
    if (!cachedLocal_.empty()) return cachedLocal_;
    if (fd_ < 0) return "";
    struct sockaddr_storage ss {};
    socklen_t len = sizeof(ss);
    if (::getsockname(fd_, (struct sockaddr*)&ss, &len) != 0) return "";
    char buf[INET6_ADDRSTRLEN] = {0};
    if (ss.ss_family == AF_INET) {
        if (!::inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(&ss)->sin_addr, buf, sizeof buf)) return "";
    } else if (ss.ss_family == AF_INET6) {
        const auto* a6 = reinterpret_cast<const sockaddr_in6*>(&ss);
        if (IN6_IS_ADDR_V4MAPPED(&a6->sin6_addr)) {
            struct in_addr v4 {};
            std::memcpy(&v4, reinterpret_cast<const uint8_t*>(&a6->sin6_addr) + 12, 4);
            if (!::inet_ntop(AF_INET, &v4, buf, sizeof buf)) return "";
        } else if (!::inet_ntop(AF_INET6, &a6->sin6_addr, buf, sizeof buf)) {
            return "";
        }
    } else {
        return "";
    }
    cachedLocal_ = buf;
    return cachedLocal_;
}

bool Socket::setSendBufferSize(int bytes) {
    if (fd_ < 0) return false;
    return ::setsockopt(fd_, SOL_SOCKET, SO_SNDBUF, &bytes, sizeof(bytes)) == 0;
}

bool Socket::setRecvBufferSize(int bytes) {
    if (fd_ < 0) return false;
    return ::setsockopt(fd_, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof(bytes)) == 0;
}

int Socket::send(const uint8_t* data, size_t len, const Address*) {
    // ★★ beta93 — the CORS head rewrite (see setCorsHead in net_shim.h). Once, on the answer's head only.
    if (corsOn_ && !corsDone_ && len >= 5 && std::memcmp(data, "HTTP/", 5) == 0) {
        corsDone_ = true;
        const char* p = reinterpret_cast<const char*>(data);
        const std::string_view all(p, len);
        size_t headEnd = all.find("\r\n\r\n");
        headEnd = headEnd == std::string_view::npos ? len : headEnd + 2;    // ★ keep the blank line with the body
        const size_t statusEnd = all.find("\r\n");
        if (statusEnd != std::string_view::npos && statusEnd < headEnd) {
            std::string head;
            head.reserve(headEnd + corsLine_.size());
            head.append(p, statusEnd + 2);
            head += corsLine_;
            size_t at = statusEnd + 2;
            while (at < headEnd) {
                size_t e = all.find("\r\n", at);
                if (e == std::string_view::npos || e >= headEnd) e = headEnd; else e += 2;
                static const char kAcao[] = "access-control-allow-origin:";
                const size_t n = sizeof kAcao - 1;
                bool acao = e - at >= n;
                for (size_t k = 0; acao && k < n; k++) acao = (char)std::tolower((unsigned char)p[at + k]) == kAcao[k];
                if (!acao) head.append(p + at, e - at);
                at = e;
            }
            if (sendRaw(reinterpret_cast<const uint8_t*>(head.data()), head.size()) < 0) return -1;
            if (headEnd < len && sendRaw(data + headEnd, len - headEnd) < 0) return -1;
            tx_.fetch_add(head.size() + (len - headEnd), std::memory_order_relaxed);
            return (int)len;
        }
    }
    if (sendRaw(data, len) < 0) return -1;
    tx_.fetch_add(len, std::memory_order_relaxed);   // see txBytes() in the header
    return (int)len;
}

int Socket::sendRaw(const uint8_t* data, size_t len) {
    if (!open_ || fd_ < 0) return -1;
    size_t off = 0;
    while (off < len) {
        ssize_t w = ::send(fd_, data + off, len - off, MSG_NOSIGNAL);
        if (w < 0) {
            if (vibesock::lastError() == EINTR) continue;
            open_ = false;
            return -1;
        }
        if (w == 0) { open_ = false; return -1; }
        off += (size_t)w;
    }
    return (int)len;
}

/** Seconds since this socket was constructed. 0 if the clock was never taken. */
double Socket::ageSecs() const {
    if (openedAt_ <= 0.0) return 0.0;
    const double now = (double)std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count() / 1000.0;
    return now - openedAt_;
}

int Socket::sendstr(const std::string& str, const Address* dest) {
    return send((const uint8_t*)str.data(), str.size(), dest);
}

// One recv() call, honouring a millisecond timeout via poll().
int Socket::recvRaw(uint8_t* data, size_t maxLen, int timeout) {
    if (!open_ || fd_ < 0) return -1;
    if (timeout != NO_TIMEOUT) {
        struct pollfd pfd { fd_, POLLIN, 0 };
        int pr = ::poll(&pfd, 1, timeout);
        if (pr == 0) return 0;                      // timed out, nothing ready
        if (pr < 0) { if (vibesock::lastError() == EINTR) return 0; open_ = false; return -1; }
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) { open_ = false; return -1; }
    }
    ssize_t r = ::recv(fd_, data, maxLen, 0);
    if (r < 0) {
        const int e = vibesock::lastError();
        if (e == EINTR || e == EAGAIN || e == EWOULDBLOCK) return 0;
        open_ = false;
        return -1;
    }
    if (r == 0) { open_ = false; return 0; }        // peer closed
    return (int)r;
}

int Socket::recv(uint8_t* data, size_t maxLen, bool forceLen, int timeout, Address*) {
    if (!forceLen) return recvRaw(data, maxLen, timeout);
    // forceLen: loop until exactly maxLen bytes (or error/close).
    size_t got = 0;
    while (got < maxLen) {
        int r = recvRaw(data + got, maxLen - got, timeout);
        if (r < 0) return -1;
        if (r == 0) {
            if (!open_) return (got > 0) ? (int)got : 0;   // closed
            continue;                                       // timeout slice; keep waiting
        }
        got += (size_t)r;
    }
    return (int)got;
}

int Socket::recvline(std::string& str, int maxLen, int timeout, Address*) {
    str.clear();
    uint8_t c;
    while (maxLen <= 0 || (int)str.size() < maxLen) {
        int r = recvRaw(&c, 1, timeout);
        if (r < 0) return -1;
        if (r == 0) { if (!open_) return str.empty() ? -1 : (int)str.size(); else return -1; }
        if (c == '\n') return (int)str.size();      // newline stripped, '\r' kept
        str.push_back((char)c);
    }
    return (int)str.size();
}

int Socket::recvlineUntil(std::string& str, int maxLen, int perByteTimeout, long long deadlineSteadyMs) {
    str.clear();
    uint8_t c;
    while (maxLen <= 0 || (int)str.size() < maxLen) {
        const long long now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        const long long left = deadlineSteadyMs - now;
        if (left <= 0) return -1;
        int r = recvRaw(&c, 1, (int)std::min<long long>(perByteTimeout, left));
        if (r < 0) return -1;
        if (r == 0) { if (!open_) return str.empty() ? -1 : (int)str.size(); else return -1; }
        if (c == '\n') return (int)str.size();      // newline stripped, '\r' kept
        str.push_back((char)c);
    }
    return (int)str.size();
}

// ── Listener ────────────────────────────────────────────────────────────────
Listener::~Listener() { stop(); }

void Listener::stop() {
    if (!open_) return;
    open_ = false;
    if (fd_ >= 0) { vibesock::close(fd_); fd_ = -1; }
}

std::shared_ptr<Socket> Listener::accept(Address*, int timeout) {
    if (!open_ || fd_ < 0) return nullptr;
    if (timeout != NO_TIMEOUT) {
        struct pollfd pfd { fd_, POLLIN, 0 };
        int pr = ::poll(&pfd, 1, timeout);
        if (pr <= 0) return nullptr;                // timeout, would-block, or error
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) return nullptr;
    }
    int cfd = ::accept(fd_, nullptr, nullptr);
    // ★ Close-on-exec (audit 2026-10-03): otherwise every child we spawn (curl, cloudflared) inherits
    //   listeners' sockets. fcntl rather than accept4 — the same code builds for macOS, which has no accept4.
    if (cfd >= 0) ::fcntl(cfd, F_SETFD, FD_CLOEXEC);
    if (cfd < 0) return nullptr;
    int one = 1;
    ::setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

    // ★ AGGRESSIVE TCP KEEPALIVE — so a client that VANISHES is noticed in ~10s, not the OS
    // default of ~2 HOURS. The audio socket is server→client only: the client never sends on it,
    // so our recv loop blocks there, and TCP happily buffers our outbound audio to a silently-dead
    // peer (no clean FIN over a flaky watch link) — so `send()` doesn't error either. The server
    // then sat on a phantom "1 connection" long after the listener had gone (Stuart, 2026-07-23).
    // Keepalive probes make the OS surface ECONNRESET on both recv and send, flipping the socket
    // closed and freeing the single-occupant slot promptly. Idle 5s + 2s×2 probes ≈ 9s to detect.
    ::setsockopt(cfd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
    int idle = 5, intvl = 2, cnt = 2;
#if defined(TCP_KEEPIDLE)          // Linux / Android
    ::setsockopt(cfd, IPPROTO_TCP, TCP_KEEPIDLE,  &idle,  sizeof(idle));
#elif defined(TCP_KEEPALIVE)       // macOS/BSD: seconds of idle before the first probe
    ::setsockopt(cfd, IPPROTO_TCP, TCP_KEEPALIVE, &idle,  sizeof(idle));
#endif
#if defined(TCP_KEEPINTVL)
    ::setsockopt(cfd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof(intvl));
#endif
#if defined(TCP_KEEPCNT)
    ::setsockopt(cfd, IPPROTO_TCP, TCP_KEEPCNT,   &cnt,   sizeof(cnt));
#endif
    // Keepalive only probes an IDLE connection — but the audio socket is CONTINUOUSLY SENDING to
    // the client, so when that client dies the OS retransmits our unacked audio instead, and the
    // default retransmit budget is minutes. Bound it so a dead active peer is dropped in ~10s too.
#if defined(TCP_USER_TIMEOUT)      // Linux / Android: ms of unacked data before forced close
    int uto = 10000;
    ::setsockopt(cfd, IPPROTO_TCP, TCP_USER_TIMEOUT, &uto, sizeof(uto));
#elif defined(TCP_RXT_CONNDROPTIME) // macOS/BSD: seconds of retransmit before dropping
    int rxt = 10;
    ::setsockopt(cfd, IPPROTO_TCP, TCP_RXT_CONNDROPTIME, &rxt, sizeof(rxt));
#elif defined(TCP_MAXRT)           // ★ Windows: seconds of retransmission before the connection is dropped
    int maxrt = 10;
    ::setsockopt(cfd, IPPROTO_TCP, TCP_MAXRT, &maxrt, sizeof(maxrt));
#endif
    return std::make_shared<Socket>(cfd);
}

// ── Factories ───────────────────────────────────────────────────────────────
std::shared_ptr<Listener> listen(const std::string& host, int port) {
    /* ★★★ DUAL-STACK (2026-10-25). Nick (G4IRX), a real Orange Pi One: "vibeserversetup.local resolves to a link local
     *  ipv6, then a public ipv6, but no ipv4 … 'site not found'" — while http://<its IPv4>:48000/ worked. The server
     *  listened on AF_INET only, so a browser that was handed only IPv6 addresses (an mDNS answer without an A record,
     *  an IPv6-first network) had nowhere to connect. "Any address" (0.0.0.0, "" or "::") is now ONE AF_INET6 socket
     *  with IPV6_V6ONLY=0 on in6addr_any: IPv6 clients directly, IPv4 clients as ::ffff:a.b.c.d — which
     *  socketPeerAddress() has always unwrapped to a.b.c.d, so every ban, log line, LAN test and lockout sees exactly
     *  the text it saw before for an IPv4 client.
     *  ★ FALLBACK: a host with IPv6 switched off (ipv6.disable=1 → no AF_INET6 socket; or a bind that cannot be made)
     *    gets the old IPv4 listener. EADDRINUSE is NOT a reason to fall back: the port is taken for both families, and
     *    the callers' port scans (48000-48049, 50001-50100) need to hear exactly that.
     *  ★ A named address is bound as named: "127.0.0.1" stays IPv4 loopback (local-only mode), "::1" IPv6 loopback. */
    const bool anyHost = host.empty() || host == "0.0.0.0" || host == "::";
    struct in6_addr a6named {};
    const bool named6 = !anyHost && ::inet_pton(AF_INET6, host.c_str(), &a6named) == 1;
    if (anyHost || named6) {
        int fd6 = ::socket(AF_INET6, SOCK_STREAM, 0);
        if (fd6 >= 0) {
            { const int fl = ::fcntl(fd6, F_GETFD, 0); if (fl >= 0) ::fcntl(fd6, F_SETFD, fl | FD_CLOEXEC); }
            int v6only = named6 ? 1 : 0;
            vibesock::reuseListenAddr(fd6);
            const bool dual = ::setsockopt(fd6, IPPROTO_IPV6, IPV6_V6ONLY, &v6only, sizeof(v6only)) == 0;
            struct sockaddr_in6 a {};
            a.sin6_family = AF_INET6;
            a.sin6_port   = htons((uint16_t)port);
            a.sin6_addr   = named6 ? a6named : in6addr_any;
            if ((dual || named6) && ::bind(fd6, (struct sockaddr*)&a, sizeof(a)) == 0) {
                if (::listen(fd6, 8) < 0) { vibesock::close(fd6); throw std::runtime_error("listen() failed"); }
                return std::make_shared<Listener>(fd6);
            }
            const int e = vibesock::lastError();
            vibesock::close(fd6);
            if (named6 || (dual && e == EADDRINUSE))
                throw std::runtime_error("bind() failed on " + host + ":" + std::to_string(port));
        } else if (named6) {
            throw std::runtime_error("socket() failed");
        }
        // ★ No IPv6 here: the IPv4 listener below, exactly as before.
    }
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) throw std::runtime_error("socket() failed");
    /* ★★★ NO CHILD MAY INHERIT THE LISTENING SOCKET, AND ONE DID — WITH THE PORT.
     *
     *  We spawn cloudflared through popen(), which forks a shell; without CLOEXEC that child
     *  inherits every open fd, this listener included. Measured on Stuart's OWRX box,
     *  2026-09-13, after the front door tried to restart itself:
     *      LISTEN 0.0.0.0:48000  users:(("cloudflared",pid=11317,fd=3),("sh",pid=11316,fd=3))
     *  The TUNNEL HELPER was holding the front door's port. `ss` still says LISTEN, so the
     *  machine looks healthy and nothing can be bound there — but the process answering is a
     *  tunnel client that speaks no HTTP, so a connection is accepted by nobody and simply
     *  hangs. A fresh instance cannot take the port back either, however many times systemd
     *  restarts it.
     *
     *  ★★ IT IS INVISIBLE ON A LAN, which is why this survived. The inherited fd only exists on a
     *     box that spawned a tunnel, and it only bites when the door restarts — which is what a
     *     settings save does. Set up over the tunnel, it strands you; set up on the LAN, you
     *     never see it. Stuart, comparing against the two boxes he configured remotely: "I'm
     *     pretty sure this is not a problem I have had with my Pi and tgcfabian's box."
     *
     *  ★ FD_CLOEXEC after the fact rather than SOCK_CLOEXEC in the socket() call, deliberately:
     *    this file is shared with the Android build and macOS, and the flag spelling is portable
     *    where the socket-type flag is not. It is set before bind/listen, so there is no window
     *    in which a fork could inherit it. */
    { const int fl = ::fcntl(fd, F_GETFD, 0); if (fl >= 0) ::fcntl(fd, F_SETFD, fl | FD_CLOEXEC); }
    vibesock::reuseListenAddr(fd);
    struct sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons((uint16_t)port);
    if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1)
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (::bind(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        vibesock::close(fd);
        throw std::runtime_error("bind() failed on " + host + ":" + std::to_string(port));
    }
    if (::listen(fd, 8) < 0) {
        vibesock::close(fd);
        throw std::runtime_error("listen() failed");
    }
    return std::make_shared<Listener>(fd);
}

std::shared_ptr<Socket> connect(const std::string& host, int port, int timeoutMs) {
    struct addrinfo hints {}, *res = nullptr;
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (::getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res)
        throw std::runtime_error("getaddrinfo() failed for " + host);
    int fd = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) { ::freeaddrinfo(res); throw std::runtime_error("socket() failed"); }

    if (timeoutMs > 0) {
        // Non-blocking connect + poll, so an unreachable host fails in `timeoutMs`
        // instead of after the kernel's ~75 s. Restore blocking mode afterwards —
        // the rest of Socket assumes it.
        const int flags = ::fcntl(fd, F_GETFL, 0);
        ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int r = ::connect(fd, res->ai_addr, res->ai_addrlen);
        if (r < 0 && vibesock::connectPending(vibesock::lastError())) {
            struct pollfd pfd { fd, POLLOUT, 0 };
            const int pr = ::poll(&pfd, 1, timeoutMs);
            if (pr <= 0) {
                vibesock::close(fd); ::freeaddrinfo(res);
                throw std::runtime_error("connect() timed out to " + host + ":" + std::to_string(port));
            }
            int soErr = 0; socklen_t len = sizeof(soErr);
            ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &soErr, &len);
            if (soErr != 0) {
                vibesock::close(fd); ::freeaddrinfo(res);
                throw std::runtime_error("connect() failed to " + host + ":" + std::to_string(port));
            }
        } else if (r < 0) {
            vibesock::close(fd); ::freeaddrinfo(res);
            throw std::runtime_error("connect() failed to " + host + ":" + std::to_string(port));
        }
        ::fcntl(fd, F_SETFL, flags);
    } else if (::connect(fd, res->ai_addr, res->ai_addrlen) < 0) {
        vibesock::close(fd); ::freeaddrinfo(res);
        throw std::runtime_error("connect() failed to " + host + ":" + std::to_string(port));
    }
    ::freeaddrinfo(res);
    int one = 1;
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return std::make_shared<Socket>(fd);
}

} // namespace net
