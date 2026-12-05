// vibe_ipclass.h — what kind of address a client has, for IPv6 as well as IPv4 (2026-10-25).
//
// ★★★ WHY THIS EXISTS. Until 11.0.11 the server listened on IPv4 only, so every client address was an IPv4 address
//     (or ::ffff:-wrapped one, unwrapped where it is first read — net::Socket::socketPeerAddress). Nick (G4IRX) on a
//     real Orange Pi One, 2026-10-25: "vibeserversetup.local resolves to a link local ipv6, then a public ipv6, but no
//     ipv4 … 'site not found'". The listener is dual-stack now, so a real IPv6 client arrives — and "is this client on
//     the LAN?" can no longer be answered from the address text alone:
//       · fe80::/10 (link-local) and fc00::/7 (ULA) are always the local network;
//       · a GLOBAL IPv6 address (2a02:…) is the local network when it is inside one of the box's OWN on-link
//         prefixes — on IPv6 there is no NAT, so the laptop beside the box has a public address in the same /64.
//         Without this, the person setting up a box over IPv6 would be told "the first password can only be set from
//         the box's own network" while standing next to it.
//     ★ IPv4 is NOT changed by any of this: callers keep their own IPv4 rules exactly as they were. (beta94: the shim's
//       isPrivateIp reads its IPv4 rule from isPrivateV4 below, which adds 169.254/16 link-local.)
// ★★ THE BRUTE-FORCE LOCKOUT KEY. One IPv6 subscriber holds a whole /64 (2^64 addresses) and a client can pick a new
//    one per attempt, so a lockout keyed on the full address would never bite. lockKey() turns a global IPv6
//    address into its /64; IPv4 (and everything else) keys exactly as before.
// Header-only: pocket.cpp, the shim and the tests use it without pulling in the shim.
#pragma once

#include <arpa/inet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#if !(defined(__ANDROID__) && __ANDROID_API__ < 24)
#include <ifaddrs.h>
#endif

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace vibeip {

struct Net6 { uint8_t addr[16]; uint8_t mask[16]; };

/** Parse an IPv6 text address (a "%zone" suffix is dropped). False for IPv4 or rubbish. */
inline bool parse6(const std::string& s, uint8_t out[16]) {
    if (s.find(':') == std::string::npos) return false;
    std::string t = s.substr(0, s.find('%'));
    in6_addr a{};
    if (::inet_pton(AF_INET6, t.c_str(), &a) != 1) return false;
    std::memcpy(out, &a, 16);
    return true;
}

inline bool isV4Mapped(const uint8_t a[16]) {
    static const uint8_t pre[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    return std::memcmp(a, pre, 12) == 0;
}

/** ★★ beta94 (Stuart 11-25) an IPv4 address on the LOCAL network for RAW IQ OUT's "Local only" and the RTL-TCP door
 *  (the shim's isPrivateIp): 10/8, 172.16/12, 192.168/16 — and 169.254/16 LINK-LOCAL, which no router forwards, so it
 *  cannot arrive from the internet (a laptop cabled straight to the box with no DHCP gets one). A "::ffff:" prefix is
 *  read through. Loopback is the caller's own test. Anything else — a public address, rubbish — is not local. */
inline bool isPrivateV4(const std::string& ip) {
    const std::string v = ip.rfind("::ffff:", 0) == 0 ? ip.substr(7) : ip;
    in_addr a{};
    if (::inet_pton(AF_INET, v.c_str(), &a) != 1) return false;
    const uint32_t h = ntohl(a.s_addr);
    return (h >> 24) == 10 || (h >> 20) == 0xAC1 || (h >> 16) == 0xC0A8 || (h >> 16) == 0xA9FE;
}

/** fe80::/10 link-local or fc00::/7 unique-local — the local network by definition. */
inline bool isLinkLocalOrUla(const std::string& ip) {
    uint8_t a[16];
    if (!parse6(ip, a) || isV4Mapped(a)) return false;
    if (a[0] == 0xfe && (a[1] & 0xc0) == 0x80) return true;   // fe80::/10
    if ((a[0] & 0xfe) == 0xfc) return true;                   // fc00::/7
    return false;
}

/** Is `ip` inside one of `nets`? (An IPv4 or v4-mapped address never is.) */
inline bool onLinkV6(const std::string& ip, const std::vector<Net6>& nets) {
    uint8_t a[16];
    if (!parse6(ip, a) || isV4Mapped(a)) return false;
    for (const auto& n : nets) {
        bool in = true;
        bool any = false;
        for (int k = 0; k < 16 && in; k++) {
            if (n.mask[k]) any = true;
            if ((a[k] & n.mask[k]) != (n.addr[k] & n.mask[k])) in = false;
        }
        if (in && any) return true;
    }
    return false;
}

/** The box's own IPv6 prefixes, loopback excluded (::1 is "the box itself", not "the LAN" — callers that want it
 *  ask isLoopback). Cached for 5 s: it is asked per request, and the interfaces change rarely. */
inline std::vector<Net6> localNets6() {
    static std::mutex mtx;
    static std::vector<Net6> cache;
    static std::chrono::steady_clock::time_point at{};
    std::lock_guard<std::mutex> lk(mtx);
    const auto now = std::chrono::steady_clock::now();
    if (at.time_since_epoch().count() != 0 && now - at < std::chrono::seconds(5)) return cache;
    std::vector<Net6> out;
#if !(defined(__ANDROID__) && __ANDROID_API__ < 24)
    struct ifaddrs* ifa = nullptr;
    if (::getifaddrs(&ifa) == 0) {
        for (auto* p = ifa; p; p = p->ifa_next) {
            if (!p->ifa_addr || !p->ifa_netmask || p->ifa_addr->sa_family != AF_INET6) continue;
            if (p->ifa_flags & IFF_LOOPBACK) continue;
            Net6 n{};
            std::memcpy(n.addr, &reinterpret_cast<const sockaddr_in6*>(p->ifa_addr)->sin6_addr, 16);
            std::memcpy(n.mask, &reinterpret_cast<const sockaddr_in6*>(p->ifa_netmask)->sin6_addr, 16);
            out.push_back(n);
        }
        ::freeifaddrs(ifa);
    }
#endif
    cache = out;
    at = now;
    return cache;
}

inline bool onLinkV6(const std::string& ip) { return onLinkV6(ip, localNets6()); }

/* ── ★★ b101 TAILSCALE / A VPN ON THE BOX (Stuart 12-01: Simple and RTL-TCP are "effectively the same mode, different
 *  protocol, local network only" — one rule for both, and for RAW IQ OUT's "Local only") ─────────────────────────────
 *  A Tailscale peer arrives from 100.64.0.0/10 (CGNAT space). That range can NOT simply be called local: carriers give it
 *  to their mobile subscribers, so on cellular data another subscriber of the same carrier would be "local". So a
 *  100.64/10 peer counts as local ONLY when the connection came in on a VPN interface of THIS box — the accepted socket's
 *  own address (getsockname) is the address of an interface named tun* / tailscale* / utun* / wg* that is itself in
 *  100.64/10. A cellular interface (rmnet*, ccmni*, …) never is. Tailscale's IPv6 (fd7a:115c:a1e0::/48) is ULA and
 *  already local (isLinkLocalOrUla). ★ A Tailscale Funnel or a reverse proxy ON the box arrives from loopback — local by
 *  the caller's own test, and the owner's deliberate choice (Stuart 12-01: worst case gain / bias-T). */
struct IfAddr4 { std::string name, addr; };
inline bool isCgnatV4(const std::string& ip) {
    const std::string v = ip.rfind("::ffff:", 0) == 0 ? ip.substr(7) : ip;
    in_addr a{};
    if (::inet_pton(AF_INET, v.c_str(), &a) != 1) return false;
    return (ntohl(a.s_addr) >> 22) == (0x64400000u >> 22);   // 100.64.0.0/10
}
inline bool isVpnIfName(const std::string& n) {
    for (const char* p : {"tun", "tailscale", "utun", "wg"}) if (n.rfind(p, 0) == 0) return true;
    return false;
}
/** Pure: `peer` is a VPN peer of this box — both ends in 100.64/10 and `local` is a VPN interface's own address. */
inline bool vpnLocal(const std::string& peer, const std::string& local, const std::vector<IfAddr4>& ifs) {
    if (!isCgnatV4(peer) || !isCgnatV4(local)) return false;
    const std::string l = local.rfind("::ffff:", 0) == 0 ? local.substr(7) : local;
    for (const auto& i : ifs) if (i.addr == l && isVpnIfName(i.name)) return true;
    return false;
}
/** The box's IPv4 interface addresses (name + address), cached 10 s, at most 64 — asked per connection. */
inline std::vector<IfAddr4> ifAddrs4() {
    static std::mutex mtx;
    static std::vector<IfAddr4> cache;
    static std::chrono::steady_clock::time_point at{};
    std::lock_guard<std::mutex> lk(mtx);
    const auto now = std::chrono::steady_clock::now();
    if (at.time_since_epoch().count() != 0 && now - at < std::chrono::seconds(10)) return cache;
    std::vector<IfAddr4> out;
#if !(defined(__ANDROID__) && __ANDROID_API__ < 24)
    struct ifaddrs* ifa = nullptr;
    if (::getifaddrs(&ifa) == 0) {
        for (auto* p = ifa; p && out.size() < 64; p = p->ifa_next) {
            if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET || !p->ifa_name) continue;
            char buf[INET_ADDRSTRLEN] = {0};
            if (!::inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(p->ifa_addr)->sin_addr, buf, sizeof buf)) continue;
            out.push_back({p->ifa_name, buf});
        }
        ::freeifaddrs(ifa);
    }
#endif
    cache = out;
    at = now;
    return cache;
}
inline bool vpnLocal(const std::string& peer, const std::string& local) {
    if (!isCgnatV4(peer)) return false;   // ★ the common case: no interface walk at all
    return vpnLocal(peer, local, ifAddrs4());
}

/** The key a per-client lockout should count under: a REMOTE global IPv6 address → its /64 ("2a02:1:2:3::/64").
 *  ★ A LAN address (link-local, ULA, or in one of the box's own prefixes) keys on the whole address, as an IPv4
 *    LAN address does: every device in the house shares the /64, and one mistyped PIN must not lock them all out.
 *  Anything else (IPv4, a browser key, "") unchanged. `nets` = localNets6() unless a test supplies its own. */
inline std::string lockKey(const std::string& ip, const std::vector<Net6>& nets) {
    uint8_t a[16];
    if (!parse6(ip, a) || isV4Mapped(a)) return ip;
    if (isLinkLocalOrUla(ip) || onLinkV6(ip, nets)) return ip;
    std::memset(a + 8, 0, 8);
    char buf[INET6_ADDRSTRLEN + 4] = {0};
    if (!::inet_ntop(AF_INET6, a, buf, INET6_ADDRSTRLEN)) return ip;
    return std::string(buf) + "/64";
}
inline std::string lockKey(const std::string& ip) {
    if (ip.find(':') == std::string::npos) return ip;      // ★ IPv4: no interface walk at all
    return lockKey(ip, localNets6());
}

} // namespace vibeip
