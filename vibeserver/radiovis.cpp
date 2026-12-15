// radiovis.cpp — RadioVIS over STOMP: the programme image + NOW text for the tuned FM station. Why and how: radiovis.h.
#include "radiovis.h"
#include "radiodns.h"
#include "radiospi.h"
#include "vibe_thread.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <set>
#include <thread>

#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

namespace vsradiovis {

// ══ the pure parts ════════════════════════════════════════════════════════════════════════════

std::string Frame::header(const std::string& name) const {
    for (const auto& h : headers) if (h.first == name) return h.second;
    return {};
}

static std::string unescapeHeader(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            const char c = s[++i];
            o += c == 'n' ? '\n' : c == 'r' ? '\r' : c == 'c' ? ':' : c;   // \\ → '\'
        } else o += s[i];
    }
    return o;
}

void FrameParser::feed(const char* p, size_t n) {
    if (broken_) return;
    buf_.append(p, n);
}

bool FrameParser::next(Frame& out) {
    if (broken_) return false;
    // ★ Heart-beats: EOLs between frames (STOMP 1.1+). Counted, then dropped. A stray NUL (some 1.0 brokers end a frame
    //   with NUL + newline) is skipped the same way.
    size_t i = 0;
    while (i < buf_.size() && (buf_[i] == '\n' || buf_[i] == '\r' || buf_[i] == '\0')) { if (buf_[i] == '\n') ++beats_; ++i; }
    if (i) buf_.erase(0, i);
    if (buf_.empty()) return false;
    // The headers end at the first blank line (\n\n, or \r\n\r\n from a 1.2 broker).
    size_t hdrEnd = std::string::npos, bodyAt = 0;
    for (size_t k = 0; k + 1 < buf_.size(); ++k) {
        if (buf_[k] != '\n') continue;
        if (buf_[k + 1] == '\n') { hdrEnd = k; bodyAt = k + 2; break; }
        if (buf_[k + 1] == '\r' && k + 2 < buf_.size() && buf_[k + 2] == '\n') { hdrEnd = k; bodyAt = k + 3; break; }
    }
    if (hdrEnd == std::string::npos) {
        if (buf_.size() > kMaxFrame) broken_ = true;
        return false;
    }
    Frame f;
    {
        size_t ls = 0;
        bool first = true;
        const bool raw = buf_.compare(0, 9, "CONNECTED") == 0;   // ★ CONNECTED's headers are never escaped
        while (ls <= hdrEnd) {
            size_t le = buf_.find('\n', ls);
            if (le == std::string::npos || le > hdrEnd) le = hdrEnd;
            std::string line = buf_.substr(ls, le - ls);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (first) { f.command = line; first = false; }
            else if (!line.empty()) {
                const size_t c = line.find(':');
                if (c != std::string::npos)
                    f.headers.emplace_back(raw ? line.substr(0, c) : unescapeHeader(line.substr(0, c)),
                                           raw ? line.substr(c + 1) : unescapeHeader(line.substr(c + 1)));
            }
            if (le >= hdrEnd) break;
            ls = le + 1;
        }
    }
    const std::string cl = f.header("content-length");
    size_t end;
    if (!cl.empty()) {
        char* e = nullptr;
        const unsigned long len = std::strtoul(cl.c_str(), &e, 10);
        if (e == cl.c_str() || len > kMaxFrame) { broken_ = true; return false; }
        if (buf_.size() < bodyAt + len + 1) {
            if (bodyAt + len + 1 > kMaxFrame + 4096) broken_ = true;
            return false;
        }
        end = bodyAt + len;
        /* ★★ 12-12 A LENGTH THAT COUNTS CHARACTERS, NOT BYTES. A broker that counts a UTF-8 text (an accented name) in
         *  characters declares fewer bytes than it sends, so no NUL sits at bodyAt + len. That frame was "broken", and the
         *  broker replays its last message on every reconnect, so the connection looped every 5 s and nothing arrived (the Pi
         *  500, 12B, 14:38–14:40). Now the frame runs on to the next NUL; still broken only past kMaxFrame. */
        if (buf_[end] != '\0') {
            end = buf_.find('\0', bodyAt + len);
            if (end == std::string::npos) {
                if (buf_.size() > kMaxFrame + 4096) broken_ = true;
                return false;
            }
        }
    } else {
        end = buf_.find('\0', bodyAt);
        if (end == std::string::npos) {
            if (buf_.size() > kMaxFrame) broken_ = true;
            return false;
        }
    }
    f.body = buf_.substr(bodyAt, end - bodyAt);
    buf_.erase(0, end + 1);
    out = std::move(f);
    return true;
}

bool parseBody(const std::string& body, std::string& kind, std::string& value) {
    size_t a = 0;
    while (a < body.size() && std::isspace((unsigned char)body[a])) ++a;
    if (body.size() < a + 4) return false;
    const std::string k = body.substr(a, 4);
    if (k != "SHOW" && k != "TEXT") return false;
    if (body.size() > a + 4 && !std::isspace((unsigned char)body[a + 4])) return false;   // "SHOWX" is not SHOW
    size_t v = a + 4;
    while (v < body.size() && (body[v] == ' ' || body[v] == '\t')) ++v;
    std::string val = body.substr(v);
    while (!val.empty() && std::isspace((unsigned char)val.back())) val.pop_back();
    kind = k;
    value = val;
    return true;
}

std::string topicBase(const std::string& piHex, const std::string& ecc, double freqHz) {
    if (piHex.size() != 4 || ecc.size() < 2 || !(freqHz > 0)) return {};
    std::string pi = piHex;
    for (auto& c : pi) { c = (char)std::tolower((unsigned char)c); if (!std::isxdigit((unsigned char)c)) return {}; }
    std::string e = ecc.substr(ecc.size() - 2);
    for (auto& c : e) { c = (char)std::tolower((unsigned char)c); if (!std::isxdigit((unsigned char)c)) return {}; }
    char f[16];
    std::snprintf(f, sizeof f, "%05lld", (long long)std::llround(freqHz / 10000.0));   // ★ 10 kHz units, as fqdnFor
    return "/topic/fm/" + std::string(1, pi[0]) + e + "/" + pi + "/" + f;
}

static std::string hexLower(uint32_t v, int width) {
    char b[16]; std::snprintf(b, sizeof b, "%0*x", width, (unsigned)v); return b;
}
std::string dabTopicBase(int ecc, uint16_t eid, uint32_t sid, int scids) {
    if (ecc < 0 || ecc > 0xFF || !eid || !sid || scids < 0 || scids > 15) return {};
    const std::string sidH = hexLower(sid, sid > 0xFFFF ? 8 : 4);
    return "/topic/dab/" + std::string(1, sidH[0]) + hexLower(ecc, 2) + "/" + hexLower(eid, 4) + "/" + sidH + "/" + hexLower(scids, 1);
}
std::string dabFqdn(int ecc, uint16_t eid, uint32_t sid, int scids) {
    if (ecc < 0 || ecc > 0xFF || !eid || !sid || scids < 0 || scids > 15) return {};
    const std::string sidH = hexLower(sid, sid > 0xFFFF ? 8 : 4);
    return hexLower(scids, 1) + "." + sidH + "." + hexLower(eid, 4) + "." + std::string(1, sidH[0]) + hexLower(ecc, 2) + ".dab.radiodns.org";
}
static std::string jsonEsc(const std::string& t) {
    std::string o; o.reserve(t.size() + 8);
    for (unsigned char c : t) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else if (c == '<') o += "\\u003c";   // ★ never a literal tag in a JSON a page may log or inline
        else o += (char)c;
    }
    return o;
}
std::string dabProgJson(const std::string& img, const std::string& text, const std::string& src) {
    const std::string u = cleanUrl(img), t = cleanText(text);
    if (u.empty() && t.empty()) return {};
    return ",\"prog\":{\"img\":\"" + jsonEsc(u) + "\",\"text\":\"" + jsonEsc(t) + "\",\"src\":\"" + (src == "SPI" ? "SPI" : "RadioVIS") + "\"}";
}

std::string encodeConnect(const std::string& host) {
    // ★ heart-beat 0,30000: we send none (the broker need not watch us), it beats every 30 s if it can — so a connection a
    //   NAT dropped is noticed (3 missed = gone). A 1.0 broker ignores the header; TCP keepalive covers that one.
    return "CONNECT\naccept-version:1.0,1.1,1.2\nhost:" + host + "\nheart-beat:0,30000\n\n" + std::string(1, '\0');
}
std::string encodeSubscribe(int id, const std::string& destination) {
    return "SUBSCRIBE\nid:" + std::to_string(id) + "\ndestination:" + destination + "\nack:auto\n\n" + std::string(1, '\0');
}
std::string encodeUnsubscribe(int id, const std::string& destination) {
    // ★ id for 1.1+, destination as well for a 1.0 broker (which unsubscribes by either)
    return "UNSUBSCRIBE\nid:" + std::to_string(id) + "\ndestination:" + destination + "\n\n" + std::string(1, '\0');
}
std::string encodeDisconnect() { return "DISCONNECT\n\n" + std::string(1, '\0'); }

std::string cleanText(const std::string& s) {
    std::string o;
    o.reserve(s.size());
    bool space = false;
    for (unsigned char c : s) {
        if (c < 0x20 || c == 0x7f || c == ' ') { space = !o.empty(); continue; }
        if (space) { o += ' '; space = false; }
        o += (char)c;
    }
    if (o.size() > 300) {
        size_t cut = 300;
        while (cut > 0 && ((unsigned char)o[cut] & 0xC0) == 0x80) --cut;   // never inside a UTF-8 sequence
        o.resize(cut);
    }
    return o;
}

std::string cleanUrl(const std::string& s) {
    if (s.size() > 1000) return {};
    if (s.rfind("http://", 0) != 0 && s.rfind("https://", 0) != 0) return {};
    for (unsigned char c : s)
        if (c <= 0x20 || c == 0x7f || c == '"' || c == '\'' || c == '<' || c == '>' || c == '\\' || c == '`') return {};
    return s;
}

int Registry::acquire(const std::string& host, const std::string& topic) {
    Sub& s = byHost_[host][topic];
    if (s.refs++ == 0) s.id = nextId_++;
    return s.refs == 1 ? s.id : 0;
}
int Registry::release(const std::string& host, const std::string& topic) {
    auto h = byHost_.find(host);
    if (h == byHost_.end()) return 0;
    auto t = h->second.find(topic);
    if (t == h->second.end()) return 0;
    if (--t->second.refs > 0) return 0;
    const int id = t->second.id;
    h->second.erase(t);
    if (h->second.empty()) byHost_.erase(h);
    return id;
}
size_t Registry::topicsOn(const std::string& host) const {
    auto h = byHost_.find(host);
    return h == byHost_.end() ? 0 : h->second.size();
}
std::vector<std::pair<std::string, int>> Registry::subscriptions(const std::string& host) const {
    std::vector<std::pair<std::string, int>> v;
    auto h = byHost_.find(host);
    if (h != byHost_.end()) for (const auto& [t, s] : h->second) v.emplace_back(t, s.id);
    return v;
}
int Registry::idFor(const std::string& host, const std::string& topic) const {
    auto h = byHost_.find(host);
    if (h == byHost_.end()) return 0;
    auto t = h->second.find(topic);
    return t == h->second.end() ? 0 : t->second.id;
}
std::vector<std::string> Registry::hosts() const {
    std::vector<std::string> v;
    for (const auto& [h, _] : byHost_) v.push_back(h);
    return v;
}

// ══ the service ═══════════════════════════════════════════════════════════════════════════════
namespace {

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** The default resolver: RadioDNS CNAME → SRV _radiovis._tcp. ECC worked out as the logos do when the station sends none. */
bool radiodnsResolve(const std::string& pi, const std::string& ecc, double hz, const std::string& iso,
                     std::string& hostPort, std::string& topic, bool& transient) {
    transient = false;
    const bool haveEcc = ecc.size() >= 2 && ecc != "00" && ecc != "0";
    const std::vector<std::string> cands = haveEcc ? std::vector<std::string>{ecc} : vsradiodns::eccCandidates(pi, iso);
    for (const auto& c : cands) {
        const std::string fqdn = vsradiodns::fmFqdn(pi, c, hz);
        if (fqdn.empty()) continue;
        const std::string cname = vsradiodns::cnameOf(fqdn);
        if (cname.empty()) { if (vsradiodns::lastQueryTransient()) transient = true; continue; }
        // ★ the station IS in RadioDNS under this ECC: either it has VIS or it has none — no other candidate is it
        const std::string srv = vsradiodns::srvOf("_radiovis._tcp." + cname);
        if (srv.empty()) { transient = vsradiodns::lastQueryTransient(); return false; }
        hostPort = srv;
        topic = topicBase(pi, c, hz);
        return !topic.empty();
    }
    return false;
}

/** ★ 12-12 a DAB service: its RadioDNS name's CNAME → SRV _radiovis._tcp. The topic is the caller's (dabTopicBase). */
bool radiodnsResolveDab(const std::string& fqdn, std::string& hostPort, bool& transient) {
    transient = false;
    const std::string cname = vsradiodns::cnameOf(fqdn);
    if (cname.empty()) { transient = vsradiodns::lastQueryTransient(); return false; }
    const std::string srv = vsradiodns::srvOf("_radiovis._tcp." + cname);
    if (srv.empty()) { transient = vsradiodns::lastQueryTransient(); return false; }
    hostPort = srv;
    return true;
}

struct Watch {
    uint64_t cookie = 0;
    std::string key;            // pi|ecc|khz|iso — the station asked for
    std::string pi, ecc, iso;
    double hz = 0;
    std::string host, topic;    // what it resolved to ("" = no VIS / not yet)
    // ★★ 12-14 the SPI schedule fall-back (radiospi.h) — the thread's own
    std::string spiFqdn;        // the station's RadioDNS name for its PI file ("" = not worked out yet)
    std::string dabTopic;       // a DAB service's topic base as asked (kept when it has no VIS: the SPI path is the same)
    int64_t spiDueMs = 0;       // steady ms: the next look at the schedule (the grace first, then the hand-over)
    int64_t spiStopEpochMs = 0; // the shown programme's end (epoch ms) — past it the value is never offered
    std::string spiImg, spiText;
};
struct Req { uint64_t cookie; std::string pi, ecc, iso; double hz; bool dab = false; std::string fqdn, topic; };
/** ★ 12-12 a DAB lease (dabWant): when a report last asked, and what the broker last said. Under State::mtx. */
struct DabLease { int64_t askedMs = 0; std::string img, text, src; bool said = false; };
struct Conn {
    int fd = -1;
    enum { Idle, AwaitConnected, Ready } st = Idle;
    FrameParser parser;
    int64_t nextTryMs = 0, graceUntilMs = 0, sinceMs = 0, lastRxMs = 0;
    int retryMs = 0, hbMs = 0;
};
struct Vals { std::string img, text; };
struct Cached { std::string hostPort, topic; int64_t atMs = 0, ttlMs = 0; };

/** ★ Leaked on purpose: the thread may still be in poll() when static destructors run at exit. */
struct State {
    std::mutex mtx;                              // guards reqs, sink, resolver, timings, thread start/stop
    std::map<std::string, Req> reqs;             // who → the latest request not yet taken by the thread
    Sink sink;
    ResolveFn resolver;
    int graceMs = 30000, retryMs = 5000, dabLeaseMs = kDabLeaseMs;
    std::thread* th = nullptr;
    bool stop = false;
    int wakeR = -1, wakeW = -1;
    // ── the thread's own (no lock) ──
    std::map<std::string, Watch> watches;
    Registry reg;
    std::map<std::string, Conn> conns;           // "host:port" → connection
    std::map<std::string, Vals> vals;            // "host:port topicBase" → last image / text
    std::map<std::string, Cached> cache;         // station key → resolution
    std::map<std::string, DabLease> dab;         // ★ 12-12 "dab:<fqdn>" / "fm:<pi|ecc|khz|iso>" → its lease (under mtx)
    // ★★ 12-14 the SPI schedule fall-back: the transport/clock (under mtx), the cache (the thread's own)
    vsradiospi::GetFn spiGet;
    vsradiospi::BaseFn spiBase;
    std::function<int64_t()> spiClock;
    int spiGraceMs = kSpiGraceMs;
    vsradiospi::Schedules* spi = nullptr;
    std::map<std::string, Cached> spiFm;         // FM station key → its RadioDNS name (topic = the fqdn), when it has no VIS
};
State& S() { static State* s = new State; return *s; }

void wake() {
    State& s = S();
    if (s.wakeW >= 0) { const char c = 1; (void)!::write(s.wakeW, &c, 1); }
}

bool splitHostPort(const std::string& hp, std::string& host, std::string& port) {
    const size_t c = hp.rfind(':');
    if (c == std::string::npos || c == 0 || c + 1 >= hp.size()) return false;
    host = hp.substr(0, c); port = hp.substr(c + 1);
    return true;
}

bool sendAll(int fd, const std::string& d) {
    size_t off = 0;
    while (off < d.size()) {
#ifdef MSG_NOSIGNAL
        const ssize_t n = ::send(fd, d.data() + off, d.size() - off, MSG_NOSIGNAL);
#else
        const ssize_t n = ::send(fd, d.data() + off, d.size() - off, 0);
#endif
        if (n > 0) { off += (size_t)n; continue; }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            pollfd p{fd, POLLOUT, 0};
            if (::poll(&p, 1, 5000) <= 0) return false;
            continue;
        }
        return false;
    }
    return true;
}

/** TCP connect with an 8 s ceiling; the socket is left non-blocking. -1 on failure. */
int tcpConnect(const std::string& hp) {
    std::string host, port;
    if (!splitHostPort(hp, host, port)) return -1;
    addrinfo hints{}; hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    if (::getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) return -1;
    int fd = -1;
    for (addrinfo* a = res; a; a = a->ai_next) {
        fd = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) continue;
        ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        ::fcntl(fd, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
        { int one = 1; ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one); }
#endif
        int ok = ::connect(fd, a->ai_addr, a->ai_addrlen);
        if (ok != 0 && errno == EINPROGRESS) {
            pollfd p{fd, POLLOUT, 0};
            if (::poll(&p, 1, 8000) == 1) {
                int err = 0; socklen_t l = sizeof err;
                ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &l);
                ok = err == 0 ? 0 : -1;
            } else ok = -1;
        }
        if (ok == 0) break;
        ::close(fd); fd = -1;
    }
    ::freeaddrinfo(res);
    if (fd < 0) return -1;
    // ★ keepalive: a 1.0 broker sends no heart-beats, so a dead path is found by TCP (≈ 2 min here, not the 2 h default)
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof one);
#if defined(TCP_KEEPIDLE)
    int idle = 60, intvl = 20, cnt = 3;
    ::setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);
    ::setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof intvl);
    ::setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof cnt);
#elif defined(TCP_KEEPALIVE)
    int idle = 60;
    ::setsockopt(fd, IPPROTO_TCP, TCP_KEEPALIVE, &idle, sizeof idle);
#endif
    return fd;
}

struct Note { std::string who; uint64_t cookie; std::string img, text, src; };

int64_t epochMs(State& s) {
    std::function<int64_t()> clk;
    { std::lock_guard<std::mutex> lk(s.mtx); clk = s.spiClock; }
    if (clk) return clk();
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

/** ★★ 12-14 What a watcher is shown: the broker's value whenever it has said anything (live RadioVIS always wins), else
 *  the schedule's programme while it is on. */
Note effective(State& s, const std::string& who, const Watch& w, int64_t epoch) {
    Note n{who, w.cookie, {}, {}, "RadioVIS"};
    if (!w.host.empty()) {
        auto it = s.vals.find(w.host + " " + w.topic);
        if (it != s.vals.end() && (!it->second.img.empty() || !it->second.text.empty())) { n.img = it->second.img; n.text = it->second.text; return n; }
    }
    if ((!w.spiImg.empty() || !w.spiText.empty()) && epoch < w.spiStopEpochMs) { n.img = w.spiImg; n.text = w.spiText; n.src = "SPI"; }
    return n;
}

void closeConn(Conn& c) {
    if (c.fd >= 0) ::close(c.fd);
    c.fd = -1; c.st = Conn::Idle; c.parser.reset(); c.hbMs = 0;
}
void failConn(State& s, const std::string& hp, Conn& c, const char* why) {
    std::fprintf(stderr, "[radiovis] %s: %s — retry in %.1f s\n", hp.c_str(), why, (c.retryMs ? c.retryMs : s.retryMs) / 1000.0);
    closeConn(c);
    if (!c.retryMs) c.retryMs = s.retryMs;
    c.nextTryMs = nowMs() + c.retryMs;
    c.retryMs = std::min(c.retryMs * 2, 300000);
}

/** Tell every watcher of (host, topic) the current value. */
void notifyTopic(State& s, const std::string& hp, const std::string& topic, std::vector<Note>& out) {
    (void)s.vals[hp + " " + topic];
    const int64_t epoch = epochMs(s);
    for (const auto& [who, w] : s.watches)
        if (w.host == hp && w.topic == topic) out.push_back(effective(s, who, w, epoch));
}
/** ★ 12-14 the value for one watcher whatever it rides on (a station with no VIS has only its schedule). */
void notifyWatch(State& s, const std::string& who, const Watch& w, std::vector<Note>& out) {
    if (!w.host.empty()) { notifyTopic(s, w.host, w.topic, out); return; }
    out.push_back(effective(s, who, w, epochMs(s)));
}

void subscribeStation(State& s, const std::string& hp, const std::string& topic) {
    Conn& c = s.conns[hp];
    c.graceUntilMs = 0;
    for (const char* leaf : {"/image", "/text"}) {
        const std::string dest = topic + leaf;
        const int id = s.reg.acquire(hp, dest);
        if (id && c.fd >= 0 && c.st == Conn::Ready && !sendAll(c.fd, encodeSubscribe(id, dest))) failConn(s, hp, c, "send failed");
    }
}
void unsubscribeStation(State& s, const std::string& hp, const std::string& topic) {
    auto it = s.conns.find(hp);
    for (const char* leaf : {"/image", "/text"}) {
        const std::string dest = topic + leaf;
        const int id = s.reg.release(hp, dest);
        if (id && it != s.conns.end() && it->second.fd >= 0 && it->second.st == Conn::Ready)
            (void)sendAll(it->second.fd, encodeUnsubscribe(id, dest));
    }
    // ★ the value goes when nobody holds the station (the broker resends it on the next SUBSCRIBE anyway)
    if (!s.reg.idFor(hp, topic + "/image")) s.vals.erase(hp + " " + topic);
    if (it != s.conns.end() && s.reg.topicsOn(hp) == 0) it->second.graceUntilMs = nowMs() + s.graceMs;
}

/** A request for `who`: resolve (cached) and move its subscription. Runs on the thread; may block on DNS. */
void applyReq(State& s, const std::string& who, const Req& r, std::vector<Note>& out) {
    if (r.dab) {   // ★ 12-12 a DAB service — the same moves as an FM station, keyed on its RadioDNS name
        auto wit = s.watches.find(who);
        if (r.fqdn.empty()) {
            if (wit != s.watches.end()) {
                if (!wit->second.host.empty()) unsubscribeStation(s, wit->second.host, wit->second.topic);
                s.watches.erase(wit);
            }
            return;
        }
        const std::string key = "dab|" + r.fqdn;
        if (wit != s.watches.end() && wit->second.key == key) {
            wit->second.cookie = r.cookie;
            notifyWatch(s, who, wit->second, out);
            return;
        }
        std::string hp, topic = r.topic;
        const int64_t now = nowMs();
        auto cit = s.cache.find(key);
        if (cit != s.cache.end() && now - cit->second.atMs < cit->second.ttlMs) { hp = cit->second.hostPort; topic = cit->second.topic; }
        else {
            ResolveFn res;
            { std::lock_guard<std::mutex> lk(s.mtx); res = s.resolver; }
            bool transient = false;
            const bool ok = res ? res(r.fqdn, "dab", 0, "", hp, topic, transient) : radiodnsResolveDab(r.fqdn, hp, transient);
            if (!ok || topic.empty()) { hp.clear(); topic.clear(); }
            if (s.cache.size() >= 1024) s.cache.clear();
            s.cache[key] = Cached{hp, topic, now, ok ? 24LL * 3600 * 1000 : transient ? 45LL * 1000 : 3600LL * 1000};
            std::fprintf(stderr, "[radiovis] DAB %s: %s\n", r.fqdn.c_str(),
                         ok ? (hp + " " + topic).c_str() : transient ? "no answer (retry later)" : "no RadioVIS");
        }
        Watch w;
        if (wit != s.watches.end()) w = wit->second;
        const std::string oldHost = w.host, oldTopic = w.topic;
        w.cookie = r.cookie; w.key = key; w.host = hp; w.topic = topic;
        // ★ 12-14 a new service: its schedule starts again after the grace (the broker's last value comes at SUBSCRIBE)
        w.spiFqdn = r.fqdn; w.dabTopic = r.topic; w.spiImg.clear(); w.spiText.clear(); w.spiStopEpochMs = 0;
        { std::lock_guard<std::mutex> lk(s.mtx); w.spiDueMs = now + s.spiGraceMs; }
        s.watches[who] = w;
        if (oldHost == hp && oldTopic == topic) { if (!hp.empty()) notifyTopic(s, hp, topic, out); return; }
        if (!hp.empty()) subscribeStation(s, hp, topic);
        if (!oldHost.empty()) unsubscribeStation(s, oldHost, oldTopic);
        if (!hp.empty()) notifyTopic(s, hp, topic, out);
        return;
    }
    std::string pi = r.pi;
    for (auto& ch : pi) ch = (char)std::tolower((unsigned char)ch);
    std::string ecc = r.ecc;
    for (auto& ch : ecc) ch = (char)std::tolower((unsigned char)ch);
    if (ecc == "00" || ecc == "0") ecc.clear();
    const std::string key = pi + "|" + ecc + "|" + std::to_string((long long)std::llround(r.hz / 1000.0)) + "|" + r.iso;
    auto wit = s.watches.find(who);
    if (pi.empty()) {   // stop following
        if (wit != s.watches.end()) {
            if (!wit->second.host.empty()) unsubscribeStation(s, wit->second.host, wit->second.topic);
            s.watches.erase(wit);
        }
        return;
    }
    if (wit != s.watches.end() && wit->second.key == key) {   // same station: a new cookie at most
        wit->second.cookie = r.cookie;
        notifyWatch(s, who, wit->second, out);
        return;
    }
    // ── resolve, through the cache ──
    std::string hp, topic;
    const int64_t now = nowMs();
    auto cit = s.cache.find(key);
    if (cit != s.cache.end() && now - cit->second.atMs < cit->second.ttlMs) { hp = cit->second.hostPort; topic = cit->second.topic; }
    else {
        ResolveFn res;
        { std::lock_guard<std::mutex> lk(s.mtx); res = s.resolver; }
        bool transient = false;
        const bool ok = res ? res(r.pi, r.ecc, r.hz, r.iso, hp, topic, transient)
                            : radiodnsResolve(r.pi, r.ecc, r.hz, r.iso, hp, topic, transient);
        if (!ok) { hp.clear(); topic.clear(); }
        // ★ a day for a broker, an hour for "no VIS", 45 s for "the network did not answer"
        if (s.cache.size() >= 1024) s.cache.clear();
        s.cache[key] = Cached{hp, topic, now, ok ? 24LL * 3600 * 1000 : transient ? 45LL * 1000 : 3600LL * 1000};
        std::fprintf(stderr, "[radiovis] %s %s %.1f MHz: %s\n", r.pi.c_str(), r.ecc.empty() ? "(no ECC)" : r.ecc.c_str(),
                     r.hz / 1e6, ok ? (hp + " " + topic).c_str() : transient ? "no answer (retry later)" : "no RadioVIS");
        // ★ the watcher may have moved on while DNS ran — the newer request is in reqs and will be applied next
    }
    Watch w;
    if (wit != s.watches.end()) w = wit->second;
    const std::string oldHost = w.host, oldTopic = w.topic;
    w.cookie = r.cookie; w.key = key; w.pi = pi; w.ecc = ecc; w.iso = r.iso; w.hz = r.hz;
    w.host = hp; w.topic = topic;
    // ★ 12-14 a new station: its schedule is worked out (and read) after the grace, if the broker stays silent
    w.spiFqdn.clear(); w.dabTopic.clear(); w.spiImg.clear(); w.spiText.clear(); w.spiStopEpochMs = 0;
    { std::lock_guard<std::mutex> lk(s.mtx); w.spiDueMs = now + s.spiGraceMs; }
    s.watches[who] = w;
    if (oldHost == hp && oldTopic == topic) {   // e.g. the ECC arrived for a station already resolved by candidates
        if (!hp.empty()) notifyTopic(s, hp, topic, out);
        return;
    }
    if (!hp.empty()) subscribeStation(s, hp, topic);       // ★ new first, so a shared connection is never closed between
    if (!oldHost.empty()) unsubscribeStation(s, oldHost, oldTopic);
    if (!hp.empty()) notifyTopic(s, hp, topic, out);       // the value the broker already gave (or empty: none yet)
}

void handleFrame(State& s, const std::string& hp, Conn& c, const Frame& f, std::vector<Note>& out) {
    if (f.command == "CONNECTED") {
        c.st = Conn::Ready;
        c.retryMs = 0;
        // heart-beat:sx,sy — the broker beats every max(sx, 30000) ms when sx > 0
        const std::string hb = f.header("heart-beat");
        long sx = 0, sy = 0;
        if (!hb.empty() && std::sscanf(hb.c_str(), "%ld,%ld", &sx, &sy) == 2 && sx > 0) c.hbMs = (int)std::max(sx, 30000L);
        std::fprintf(stderr, "[radiovis] %s: connected (STOMP %s)\n", hp.c_str(), f.header("version").empty() ? "1.0" : f.header("version").c_str());
        for (const auto& [dest, id] : s.reg.subscriptions(hp))
            if (!sendAll(c.fd, encodeSubscribe(id, dest))) { failConn(s, hp, c, "send failed"); return; }
        return;
    }
    if (f.command == "MESSAGE") {
        const std::string dest = f.header("destination");
        const size_t slash = dest.rfind('/');
        if (slash == std::string::npos) return;
        const std::string topic = dest.substr(0, slash), leaf = dest.substr(slash + 1);
        std::string kind, value;
        if (!parseBody(f.body, kind, value)) return;
        if (!s.reg.idFor(hp, dest)) return;   // an UNSUBSCRIBE in flight: not ours any more
        Vals& v = s.vals[hp + " " + topic];
        bool changed = false;
        if (kind == "SHOW" && leaf == "image") { const std::string u = cleanUrl(value); if (u != v.img) { v.img = u; changed = true; } }
        if (kind == "TEXT" && leaf == "text")  { const std::string t = cleanText(value); if (t != v.text) { v.text = t; changed = true; } }
        if (changed) notifyTopic(s, hp, topic, out);
        return;
    }
    if (f.command == "ERROR") {
        std::string m = cleanText(f.header("message"));
        if (m.empty()) m = cleanText(f.body.substr(0, 120));
        failConn(s, hp, c, ("broker ERROR: " + m).c_str());
    }
}

void readConn(State& s, const std::string& hp, Conn& c, std::vector<Note>& out) {
    char buf[8192];
    for (;;) {
        const ssize_t n = ::recv(c.fd, buf, sizeof buf, 0);
        if (n > 0) { c.lastRxMs = nowMs(); c.parser.feed(buf, (size_t)n); if ((size_t)n < sizeof buf) break; continue; }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (n < 0 && errno == EINTR) continue;
        failConn(s, hp, c, n == 0 ? "closed by the broker" : "read failed");
        return;
    }
    Frame f;
    while (c.fd >= 0 && c.parser.next(f)) handleFrame(s, hp, c, f, out);
    if (c.fd >= 0 && c.parser.broken()) failConn(s, hp, c, "malformed frame");
}

/** Hand the notes on: a DAB lease's go into its slot (dabWant reads it), the rest to the sink (the TEF). No lock held. */
void deliver(State& s, const std::vector<Note>& out) {
    Sink sink;
    {
        std::lock_guard<std::mutex> lk(s.mtx);
        sink = s.sink;
        for (const auto& n : out) {
            if (n.who.rfind("dab:", 0) != 0 && n.who.rfind("fm:", 0) != 0) continue;
            auto it = s.dab.find(n.who);
            if (it != s.dab.end()) { it->second.img = n.img; it->second.text = n.text; it->second.src = n.src; it->second.said = true; }
        }
    }
    if (sink) for (const auto& n : out) if (n.who.rfind("dab:", 0) != 0 && n.who.rfind("fm:", 0) != 0) sink(n.who, n.cookie, n.img, n.text, n.src);
}

/** ★ 12-12 leases nobody has asked for in kDabLeaseMs: stop following them. Returns the next expiry (-1 = none). */
int64_t expireDab(State& s, std::vector<Note>& out) {
    std::vector<std::string> gone;
    int64_t next = -1;
    const int64_t now = nowMs();
    {
        std::lock_guard<std::mutex> lk(s.mtx);
        for (auto it = s.dab.begin(); it != s.dab.end();) {
            const int64_t until = it->second.askedMs + s.dabLeaseMs;
            if (now >= until) { gone.push_back(it->first); it = s.dab.erase(it); continue; }
            if (next < 0 || until < next) next = until;
            ++it;
        }
    }
    for (const auto& who : gone) { Req stop{}; stop.dab = who.rfind("dab:", 0) == 0; applyReq(s, who, stop, out); }   // fm: pi "" = stop
    return next;
}

/** ★★ 12-14 An FM station's RadioDNS name for its schedule. With a broker, its topic already names the GCC that resolved;
 *  without one, the ECC as sent, else the candidates (the receiver's country first) — the first whose name resolves.
 *  Cached per station: a day for a name, an hour for none, 45 s for "the network did not answer". "" = none (yet). */
std::string spiFqdnForFm(State& s, const Watch& w) {
    if (!w.topic.empty() && w.topic.rfind("/topic/", 0) == 0) return vsradiospi::fqdnFromPath(w.topic.substr(7));
    if (w.pi.size() != 4 || !(w.hz > 0)) return {};
    if (!w.ecc.empty()) return vsradiodns::fmFqdn(w.pi, w.ecc, w.hz);
    const int64_t now = nowMs();
    auto it = s.spiFm.find(w.key);
    if (it != s.spiFm.end() && now - it->second.atMs < it->second.ttlMs) return it->second.topic;
    std::string found;
    bool transient = false;
    for (const auto& c : vsradiodns::eccCandidates(w.pi, w.iso)) {
        const std::string fq = vsradiodns::fmFqdn(w.pi, c, w.hz);
        if (fq.empty()) continue;
        if (!vsradiodns::cnameOf(fq).empty()) { found = fq; break; }
        if (vsradiodns::lastQueryTransient()) transient = true;
    }
    if (s.spiFm.size() >= 256) s.spiFm.clear();
    s.spiFm[w.key] = Cached{{}, found, now, !found.empty() ? 24LL * 3600 * 1000 : transient ? 45LL * 1000 : 3600LL * 1000};
    return found;
}

/** ★★ 12-14 THE SCHEDULE FALL-BACK, once per pass: every watcher whose broker has said nothing (or that has none) past its
 *  grace gets the programme on now from its station's SPI file (fetched once a day, radiospi.h's cache), and a deadline at
 *  that programme's end for the hand-over. Blocking (DNS + one HTTP GET, rarely) — this thread only, never a DSP one.
 *  Returns the next steady deadline, -1 = none. */
int64_t spiStep(State& s, std::vector<Note>& out) {
    vsradiospi::GetFn get; vsradiospi::BaseFn base;
    {
        std::lock_guard<std::mutex> lk(s.mtx);
        if (s.stop) return -1;
        get = s.spiGet; base = s.spiBase;
    }
    if (!s.spi) {
        if (!get) get = [](const std::string& url) {
            vsradiospi::Fetched f;
            // ★★ 12-14 a broadcaster's SI.xml (taglines) may be larger than a day's schedule — kMaxSi
            const bool si = url.size() >= 6 && url.compare(url.size() - 6, 6, "SI.xml") == 0;
            f.status = vsradiodns::httpGetStatus(url, si ? vsradiospi::kMaxSi : vsradiospi::kMaxDoc, f.body);
            return f;
        };
        if (!base) base = [](const std::string& fqdn, bool& transient) { return vsradiodns::spiBaseOf(fqdn, transient); };
        s.spi = new vsradiospi::Schedules(get, base);
    }
    int64_t due = -1;
    auto soon = [&](int64_t t) { if (due < 0 || t < due) due = t; };
    for (auto& [who, w] : s.watches) {
        if (w.key.empty()) continue;
        if (!w.host.empty()) {
            auto v = s.vals.find(w.host + " " + w.topic);
            if (v != s.vals.end() && (!v->second.img.empty() || !v->second.text.empty())) continue;   // ★ live RadioVIS wins
        }
        if (nowMs() < w.spiDueMs) { soon(w.spiDueMs); continue; }
        if (w.spiFqdn.empty()) w.spiFqdn = w.key.rfind("dab|", 0) == 0 ? w.key.substr(4) : spiFqdnForFm(s, w);
        if (w.spiFqdn.empty()) { w.spiDueMs = nowMs() + 600000; soon(w.spiDueMs); continue; }   // look again in 10 min
        const int64_t epoch = epochMs(s);
        vsradiospi::Programme p;
        int64_t nextEpoch = epoch + 3600000;
        bool fetched = false;
        const bool on = s.spi->current(w.spiFqdn, epoch, p, nextEpoch, &fetched);
        {
            std::lock_guard<std::mutex> lk(s.mtx);
            if (s.stop) return -1;
        }
        const std::string img = on ? cleanUrl(p.img) : std::string(), text = on ? cleanText(p.text) : std::string();
        const int64_t stop = on ? p.stopMs : 0;
        if (img != w.spiImg || text != w.spiText || stop != w.spiStopEpochMs) {
            const bool changed = img != w.spiImg || text != w.spiText;
            w.spiImg = img; w.spiText = text; w.spiStopEpochMs = stop;
            if (changed) {
                if (on) {
                    const int64_t secs = stop / 1000;
                    std::fprintf(stderr, "[radiospi] %s (%s): %s \"%s\" until %02d:%02dZ%s%s\n", w.spiFqdn.c_str(), who.substr(0, who.find(':')).c_str(), p.tagline ? "tagline" : "on now",
                                 text.c_str(), (int)((secs / 3600) % 24), (int)((secs / 60) % 60), img.empty() ? "" : ", image ", img.c_str());
                } else std::fprintf(stderr, "[radiospi] %s (%s): no programme on now\n", w.spiFqdn.c_str(), who.substr(0, who.find(':')).c_str());
                out.push_back(effective(s, who, w, epoch));
            }
        }
        w.spiDueMs = nowMs() + std::max<int64_t>(1000, nextEpoch - epoch);
        soon(w.spiDueMs);
    }
    return due;
}

void run() {
    vibeBulkThread("vibe-radiovis");   // ★ nobody waits on it: below every listener's thread, holds no radio lock
    State& s = S();
    for (;;) {
        std::vector<Note> out;
        // 1. requests — one at a time, re-checking stop between (a DNS lookup can take seconds)
        for (;;) {
            std::string who; Req r{};
            {
                std::lock_guard<std::mutex> lk(s.mtx);
                if (s.stop) break;
                if (s.reqs.empty()) break;
                who = s.reqs.begin()->first; r = s.reqs.begin()->second;
                s.reqs.erase(s.reqs.begin());
            }
            applyReq(s, who, r, out);
        }
        // 2. connections: open what is wanted, close what has been idle past its grace, notice silence
        const int64_t leaseDue = expireDab(s, out);
        const int64_t spiDue = spiStep(s, out);   // ★ 12-14 the schedule fall-back (rarely a fetch; mostly a deadline)
        const int64_t now = nowMs();
        int64_t due = -1;
        auto soon = [&](int64_t t) { if (due < 0 || t < due) due = t; };
        if (leaseDue >= 0) soon(leaseDue);
        if (spiDue >= 0) soon(spiDue);
        for (auto it = s.conns.begin(); it != s.conns.end();) {
            const std::string& hp = it->first;
            Conn& c = it->second;
            const bool wanted = s.reg.topicsOn(hp) > 0;
            if (!wanted && (c.graceUntilMs == 0 || now >= c.graceUntilMs)) {
                if (c.fd >= 0) {
                    if (c.st == Conn::Ready) (void)sendAll(c.fd, encodeDisconnect());
                    std::fprintf(stderr, "[radiovis] %s: nobody on its stations — closed\n", hp.c_str());
                }
                closeConn(c);
                for (auto v = s.vals.begin(); v != s.vals.end();) v = v->first.rfind(hp + " ", 0) == 0 ? s.vals.erase(v) : std::next(v);
                it = s.conns.erase(it);
                continue;
            }
            if (!wanted) soon(c.graceUntilMs);
            if (wanted && c.fd < 0) {
                if (now >= c.nextTryMs) {
                    c.fd = tcpConnect(hp);
                    if (c.fd < 0) failConn(s, hp, c, "cannot connect");
                    else {
                        std::string host, port; splitHostPort(hp, host, port);
                        c.st = Conn::AwaitConnected; c.sinceMs = c.lastRxMs = nowMs();
                        if (!sendAll(c.fd, encodeConnect(host))) failConn(s, hp, c, "send failed");
                    }
                }
                if (c.fd < 0) soon(c.nextTryMs);
            }
            if (c.fd >= 0 && c.st == Conn::AwaitConnected) {
                if (now - c.sinceMs > 15000) { failConn(s, hp, c, "no CONNECTED"); soon(c.nextTryMs); }
                else soon(c.sinceMs + 15001);
            } else if (c.fd >= 0 && c.st == Conn::Ready && c.hbMs > 0) {
                if (now - c.lastRxMs > 3LL * c.hbMs) { failConn(s, hp, c, "silent past 3 heart-beats"); soon(c.nextTryMs); }
                else soon(c.lastRxMs + 3LL * c.hbMs + 1);
            }
            ++it;
        }
        // 3. tell the callers (no lock held)
        if (!out.empty()) { deliver(s, out); out.clear(); }
        {
            std::lock_guard<std::mutex> lk(s.mtx);
            if (s.stop) break;
            if (!s.reqs.empty()) continue;
        }
        // 4. sleep until a broker speaks, a request arrives, or the next deadline
        std::vector<pollfd> pf;
        std::vector<std::string> who;
        pf.push_back(pollfd{s.wakeR, POLLIN, 0});
        for (auto& [hp, c] : s.conns) if (c.fd >= 0) { pf.push_back(pollfd{c.fd, POLLIN, 0}); who.push_back(hp); }
        const int64_t wait = due < 0 ? -1 : std::max<int64_t>(0, due - nowMs());
        const int r = ::poll(pf.data(), (nfds_t)pf.size(), wait < 0 ? -1 : (int)std::min<int64_t>(wait, 3600000));
        if (r <= 0) continue;
        if (pf[0].revents) { char b[64]; while (::read(s.wakeR, b, sizeof b) > 0) {} }
        for (size_t i = 1; i < pf.size(); ++i) {
            if (!pf[i].revents) continue;
            auto it = s.conns.find(who[i - 1]);
            if (it == s.conns.end() || it->second.fd != pf[i].fd) continue;
            readConn(s, it->first, it->second, out);
        }
        if (!out.empty()) deliver(s, out);
    }
    // shutdown: close everything
    for (auto& [hp, c] : s.conns) { if (c.fd >= 0 && c.st == Conn::Ready) (void)sendAll(c.fd, encodeDisconnect()); closeConn(c); }
    s.conns.clear(); s.watches.clear(); s.vals.clear(); s.reg = Registry{};
}

void ensureThreadLocked(State& s) {
    if (s.th) return;
    if (s.wakeR < 0) {
        int p[2];
        if (::pipe(p) != 0) return;
        for (int fd : p) { ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL, 0) | O_NONBLOCK); ::fcntl(fd, F_SETFD, FD_CLOEXEC); }
        s.wakeR = p[0]; s.wakeW = p[1];
    }
    s.stop = false;
    s.th = new std::thread(run);
}

}  // namespace

void setSink(Sink fn) { State& s = S(); std::lock_guard<std::mutex> lk(s.mtx); s.sink = std::move(fn); }
void setResolver(ResolveFn fn) { State& s = S(); std::lock_guard<std::mutex> lk(s.mtx); s.resolver = std::move(fn); }
void setTimings(int graceMs, int retryMs) {
    State& s = S(); std::lock_guard<std::mutex> lk(s.mtx);
    s.graceMs = std::max(0, graceMs); s.retryMs = std::max(100, retryMs);
}

void watch(const std::string& who, uint64_t cookie, const std::string& piHex, const std::string& ecc, double freqHz,
           const std::string& preferIso) {
    State& s = S();
    {
        std::lock_guard<std::mutex> lk(s.mtx);
        if (piHex.empty() && !s.th) return;          // nothing to stop
        s.reqs[who] = Req{cookie, piHex, ecc, preferIso, freqHz};   // ★ the latest wins: a fast spin of the dial resolves once
        ensureThreadLocked(s);
    }
    wake();
}

/** A lease: `who` ("dab:…" / "fm:…") asked for now; the first ask files `first` for the thread. */
static bool leaseWant(const std::string& who, const Req& first, std::string& img, std::string& text, std::string* src) {
    State& s = S();
    bool start = false;
    {
        std::lock_guard<std::mutex> lk(s.mtx);
        if (s.stop && s.th) return false;
        auto it = s.dab.find(who);
        if (it == s.dab.end()) {
            if (s.dab.size() >= 64) return false;   // ★ bounded: 64 services followed at once is far past any real server
            it = s.dab.emplace(who, DabLease{}).first;
            s.reqs[who] = first;
            ensureThreadLocked(s);
            start = true;
        }
        it->second.askedMs = nowMs();
        img = it->second.img; text = it->second.text;
        if (src) *src = it->second.src.empty() ? std::string("RadioVIS") : it->second.src;
        if (!it->second.said) { img.clear(); text.clear(); }
    }
    if (start) wake();
    return !img.empty() || !text.empty();
}
bool dabWant(int ecc, uint16_t eid, uint32_t sid, int scids, std::string& img, std::string& text, std::string* src) {
    img.clear(); text.clear();
    const std::string fqdn = dabFqdn(ecc, eid, sid, scids);
    if (fqdn.empty()) return false;
    Req r{}; r.cookie = 1; r.dab = true; r.fqdn = fqdn; r.topic = dabTopicBase(ecc, eid, sid, scids);
    return leaseWant("dab:" + fqdn, r, img, text, src);
}
bool fmWant(const std::string& piHex, const std::string& ecc, double freqHz, const std::string& preferIso,
            std::string& img, std::string& text, std::string* src) {
    img.clear(); text.clear();
    if (piHex.size() != 4 || !(freqHz > 0)) return false;
    std::string pi = piHex, e = ecc;
    for (auto& c : pi) c = (char)std::tolower((unsigned char)c);
    for (auto& c : e) c = (char)std::tolower((unsigned char)c);
    if (e == "00" || e == "0") e.clear();
    Req r{}; r.cookie = 1; r.pi = piHex; r.ecc = ecc; r.iso = preferIso; r.hz = freqHz;
    return leaseWant("fm:" + pi + "|" + e + "|" + std::to_string((long long)std::llround(freqHz / 1000.0)) + "|" + preferIso, r, img, text, src);
}
void setSpi(vsradiospi::GetFn get, vsradiospi::BaseFn base, int graceMs, std::function<int64_t()> clockMs) {
    State& s = S();
    std::lock_guard<std::mutex> lk(s.mtx);
    s.spiGet = std::move(get); s.spiBase = std::move(base); s.spiClock = std::move(clockMs);
    s.spiGraceMs = std::max(0, graceMs);
    // ★ the cache is the thread's; a new transport starts a new one (tests — the thread is stopped between them)
    if (!s.th) { delete s.spi; s.spi = nullptr; s.spiFm.clear(); }
}
void setDabLeaseMs(int ms) { State& s = S(); std::lock_guard<std::mutex> lk(s.mtx); s.dabLeaseMs = std::max(100, ms); }

void shutdown() {
    State& s = S();
    std::thread* th = nullptr;
    {
        std::lock_guard<std::mutex> lk(s.mtx);
        s.stop = true; th = s.th; s.th = nullptr; s.reqs.clear(); s.dab.clear();
    }
    wake();
    if (th) { th->join(); delete th; }
}

}  // namespace vsradiovis
