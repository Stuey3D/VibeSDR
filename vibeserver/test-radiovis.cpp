// test-radiovis.cpp — RadioVIS (radiovis.h): the STOMP frame reader, the RadioVIS bodies and topics, the subscription
// counting, and the whole service against a fake broker on 127.0.0.1 (subscribe on tune, the broker's last value at once,
// a live change, unsubscribe on retune, close after the grace, no second DNS lookup for a station already resolved).
//
// ★ No network: the resolver is injected. The live check against the BBC/Global brokers is a separate probe (by hand).

#include "radiovis.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace vsradiovis;

static int fails = 0, passes = 0;
static void ck(bool ok, const std::string& what) {
    if (ok) ++passes; else ++fails;
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
}
static const std::string NUL(1, '\0');

static void testParser() {
    std::printf("frame parser\n");
    // two frames and heart-beats in one read
    {
        FrameParser p;
        const std::string in = "\n\nMESSAGE\ndestination:/topic/fm/ce1/c201/09970/text\nmessage-id:1\n\nTEXT Hello" + NUL +
                               "\nMESSAGE\ndestination:/topic/fm/ce1/c201/09970/image\n\nSHOW https://x/y.jpg" + NUL + "\n";
        p.feed(in.data(), in.size());
        Frame a, b, c;
        ck(p.next(a) && a.command == "MESSAGE" && a.body == "TEXT Hello" && a.header("message-id") == "1", "first of two frames in one read");
        ck(p.next(b) && b.header("destination") == "/topic/fm/ce1/c201/09970/image" && b.body == "SHOW https://x/y.jpg", "second of two frames");
        ck(!p.next(c), "nothing more");
        ck(p.heartbeats() == 4, "heart-beat newlines counted (" + std::to_string(p.heartbeats()) + ")");
    }
    // split byte by byte
    {
        FrameParser p;
        const std::string in = "CONNECTED\r\nversion:1.2\r\nheart-beat:0,30000\r\n\r\n" + NUL + "MESSAGE\ndestination:/t/text\n\nTEXT split read" + NUL;
        std::vector<Frame> got;
        for (char ch : in) { p.feed(&ch, 1); Frame f; while (p.next(f)) got.push_back(f); }
        ck(got.size() == 2, "byte-by-byte: two frames");
        ck(got.size() == 2 && got[0].command == "CONNECTED" && got[0].header("version") == "1.2" && got[0].header("heart-beat") == "0,30000",
           "CRLF headers (STOMP 1.2)");
        ck(got.size() == 2 && got[1].body == "TEXT split read", "body across reads");
    }
    // content-length: a body holding a NUL, then a second frame straight after
    {
        FrameParser p;
        const std::string body = std::string("TEXT a") + NUL + "b";
        const std::string in = "MESSAGE\ncontent-length:" + std::to_string(body.size()) + "\ndestination:/t/text\n\n" + body + NUL +
                               "MESSAGE\ndestination:/t/text\n\nTEXT next" + NUL;
        p.feed(in.data(), 10);
        Frame f;
        ck(!p.next(f), "content-length frame incomplete → wait");
        p.feed(in.data() + 10, in.size() - 10);
        ck(p.next(f) && f.body == body && f.body.size() == 8, "content-length body with a NUL inside");
        ck(p.next(f) && f.body == "TEXT next", "frame after a content-length frame");
    }
    // header escapes, repeated header (first wins)
    {
        FrameParser p;
        const std::string in = "MESSAGE\nk\\cx:a\\nb\\\\c\nk\\cx:second\n\n" + NUL;
        p.feed(in.data(), in.size());
        Frame f;
        ck(p.next(f) && f.header("k:x") == "a\nb\\c", "STOMP 1.2 header escapes; first repeated header wins");
    }
    // a frame that never ends is bounded
    {
        FrameParser p;
        std::string junk(FrameParser::kMaxFrame + 10, 'x');
        const std::string in = "MESSAGE\n\n" + junk;
        p.feed(in.data(), in.size());
        Frame f;
        ck(!p.next(f) && p.broken(), "an endless frame marks the stream broken");
    }
    // ★★ 12-12 a content-length that counted CHARACTERS (UTF-8 body longer in bytes): the frame runs to its NUL, not broken
    {
        FrameParser p;
        const std::string body = "TEXT Now Playing: Beyonc\xc3\xa9 - Dvo\xc5\x99\xc3\xa1k";
        const std::string in = "MESSAGE\ncontent-length:" + std::to_string(body.size() - 3) + "\ndestination:/t/text\n\n" + body + NUL +
                               "MESSAGE\ndestination:/t/text\n\nTEXT next" + NUL;
        p.feed(in.data(), in.size());
        Frame f;
        ck(p.next(f) && f.body == body && !p.broken(), "a char-counted content-length runs to the NUL");
        ck(p.next(f) && f.body == "TEXT next", "and the frame after it parses");
    }
    // a content-length frame with no NUL yet waits (not broken)
    {
        FrameParser p;
        const std::string in = "MESSAGE\ncontent-length:3\n\nabcX";
        p.feed(in.data(), in.size());
        Frame f;
        ck(!p.next(f) && !p.broken(), "content-length frame without its NUL yet waits");
    }
}

static void testBodies() {
    std::printf("bodies, topics, frames out\n");
    std::string k, v;
    ck(parseBody("SHOW https://ichef.bbci.co.uk/images/ic/320x240/p0hd0p5x.jpg", k, v) && k == "SHOW" &&
       v == "https://ichef.bbci.co.uk/images/ic/320x240/p0hd0p5x.jpg", "SHOW <url>");
    ck(parseBody("TEXT Now on Radio 1: Greg James\n", k, v) && k == "TEXT" && v == "Now on Radio 1: Greg James", "TEXT <string>, EOL trimmed");
    ck(parseBody("TEXT", k, v) && k == "TEXT" && v.empty(), "TEXT with nothing");
    ck(!parseBody("SHOWX y", k, v), "SHOWX is not SHOW");
    ck(!parseBody("HELLO", k, v), "unknown body refused");
    ck(topicBase("C201", "E1", 99.7e6) == "/topic/fm/ce1/c201/09970", "BBC Radio 1 99.7 C201 E1 → /topic/fm/ce1/c201/09970 (" + topicBase("C201", "E1", 99.7e6) + ")");
    ck(topicBase("c3e0", "e1", 106.2e6) == "/topic/fm/ce1/c3e0/10620", "106.2 MHz → 10620");
    ck(topicBase("C201", "", 99.7e6).empty() && topicBase("C20", "E1", 99.7e6).empty() && topicBase("C2G1", "E1", 99.7e6).empty(),
       "missing / bad PI or ECC → empty");
    ck(encodeSubscribe(3, "/topic/fm/ce1/c201/09970/image") == "SUBSCRIBE\nid:3\ndestination:/topic/fm/ce1/c201/09970/image\nack:auto\n\n" + NUL,
       "SUBSCRIBE frame");
    ck(encodeUnsubscribe(3, "/d") == "UNSUBSCRIBE\nid:3\ndestination:/d\n\n" + NUL, "UNSUBSCRIBE frame");
    ck(encodeConnect("h").rfind("CONNECT\naccept-version:1.0,1.1,1.2\nhost:h\n", 0) == 0 && encodeConnect("h").back() == '\0', "CONNECT frame");
    ck(cleanUrl("https://a/b.jpg") == "https://a/b.jpg" && cleanUrl("http://a/b.jpg") == "http://a/b.jpg", "cleanUrl keeps http(s)");
    ck(cleanUrl("javascript:alert(1)").empty() && cleanUrl("https://a/b c").empty() && cleanUrl("https://a/\"x").empty(),
       "cleanUrl refuses other schemes, spaces, quotes");
    ck(cleanText("  a\tb\r\n  c  ") == "a b c", "cleanText folds controls/space");
    std::string longUtf8;
    for (int i = 0; i < 200; ++i) longUtf8 += "\xC3\xA9";   // é ×200 = 400 bytes
    const std::string ct = cleanText(longUtf8);
    ck(ct.size() == 300 && ((unsigned char)ct[ct.size() - 2] == 0xC3), "cleanText caps at 300 bytes on a UTF-8 boundary");
}

static void testRegistry() {
    std::printf("subscription counting\n");
    Registry r;
    const int a = r.acquire("bbc:61613", "/t/a/image");
    ck(a > 0, "first holder → SUBSCRIBE");
    ck(r.acquire("bbc:61613", "/t/a/image") == 0, "second holder of the same topic → nothing to send");
    const int b = r.acquire("bbc:61613", "/t/b/image");
    ck(b > 0 && b != a && r.topicsOn("bbc:61613") == 2, "a second topic on the same connection");
    ck(r.release("bbc:61613", "/t/a/image") == 0, "one of two holders lets go → still subscribed");
    ck(r.release("bbc:61613", "/t/a/image") == a, "last holder lets go → UNSUBSCRIBE its id");
    ck(r.release("bbc:61613", "/t/a/image") == 0, "an extra release is harmless");
    ck(r.topicsOn("bbc:61613") == 1, "one topic left");
    ck(r.release("bbc:61613", "/t/b/image") == b && r.topicsOn("bbc:61613") == 0 && r.hosts().empty(), "empty → the host is gone (close)");
    const int c = r.acquire("bbc:61613", "/t/a/image");
    ck(c > 0 && c != a, "a re-subscription takes a fresh id");
}

// ── a fake broker ──────────────────────────────────────────────────────────────────────────────
struct Broker {
    int lfd = -1, port = 0;
    std::thread th;
    std::mutex m;
    std::condition_variable cv;
    std::vector<std::string> log;      // "CONNECT", "SUBSCRIBE <dest>", "UNSUBSCRIBE <dest>", "DISCONNECT", "CLOSE"
    int cfd = -1;
    std::atomic<int> accepts{0};
    void start() {
        lfd = ::socket(AF_INET, SOCK_STREAM, 0);
        int one = 1; ::setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = 0;
        ::bind(lfd, (sockaddr*)&a, sizeof a);
        ::listen(lfd, 4);
        socklen_t l = sizeof a; ::getsockname(lfd, (sockaddr*)&a, &l); port = ntohs(a.sin_port);
        th = std::thread([this] { loop(); });
    }
    void note(const std::string& s) { std::lock_guard<std::mutex> lk(m); log.push_back(s); cv.notify_all(); }
    void send(const std::string& s) { std::lock_guard<std::mutex> lk(m); if (cfd >= 0) (void)!::write(cfd, s.data(), s.size()); }
    bool waitFor(const std::string& s, int ms = 3000) {
        std::unique_lock<std::mutex> lk(m);
        return cv.wait_for(lk, std::chrono::milliseconds(ms), [&] { for (auto& x : log) if (x == s) return true; return false; });
    }
    void loop() {
        for (;;) {
            const int fd = ::accept(lfd, nullptr, nullptr);
            if (fd < 0) return;
            ++accepts;
            { std::lock_guard<std::mutex> lk(m); cfd = fd; }
            FrameParser p;
            char buf[4096];
            for (;;) {
                const ssize_t n = ::read(fd, buf, sizeof buf);
                if (n <= 0) break;
                p.feed(buf, (size_t)n);
                Frame f;
                while (p.next(f)) {
                    if (f.command == "CONNECT") {
                        note("CONNECT");
                        send("CONNECTED\nversion:1.2\nheart-beat:0,0\n\n" + NUL);
                    } else if (f.command == "SUBSCRIBE") {
                        const std::string d = f.header("destination");
                        note("SUBSCRIBE " + d);
                        // ★ as the real brokers do: the last value straight after SUBSCRIBE — except a SILENT station's
                        //   (Global's Radio X, 12-14: subscribed, nothing ever sent)
                        if (d.find("/c4cd/") != std::string::npos) continue;
                        const std::string body = d.size() > 6 && d.substr(d.size() - 6) == "/image" ? "SHOW https://img/" + d.substr(10, 8) + ".jpg"
                                                                                                    : "TEXT show on " + d.substr(10, 8);
                        send("MESSAGE\ndestination:" + d + "\nmessage-id:1\nsubscription:" + f.header("id") + "\n\n" + body + NUL + "\n");
                    } else if (f.command == "UNSUBSCRIBE") note("UNSUBSCRIBE " + f.header("destination"));
                    else if (f.command == "DISCONNECT") note("DISCONNECT");
                }
            }
            { std::lock_guard<std::mutex> lk(m); cfd = -1; }
            ::close(fd);
            note("CLOSE");
        }
    }
};

struct Got { std::string who; uint64_t cookie; std::string img, text; };
static std::mutex gm;
static std::condition_variable gcv;
static std::vector<Got> got;
static bool waitGot(uint64_t cookie, const std::string& img, const std::string& text, int ms = 3000) {
    std::unique_lock<std::mutex> lk(gm);
    return gcv.wait_for(lk, std::chrono::milliseconds(ms), [&] {
        for (auto& g : got) if (g.cookie == cookie && g.img == img && g.text == text) return true;
        return false;
    });
}

static void testService() {
    std::printf("the service, against a fake broker\n");
    Broker b; b.start();
    std::atomic<int> resolves{0};
    const std::string hp = "127.0.0.1:" + std::to_string(b.port);
    setResolver([&](const std::string& pi, const std::string& ecc, double hz, const std::string& iso, std::string& hostPort,
                    std::string& topic, bool& transient) {
        ++resolves;
        transient = false;
        if (pi == "C999") return false;   // a station with no VIS
        // ★ an ECC worked out from the country when none is sent (the real resolver uses eccCandidates)
        const std::string e = ecc.empty() ? (iso == "GB" ? "E1" : "") : ecc;
        hostPort = hp; topic = topicBase(pi, e, hz);
        return !topic.empty();
    });
    setTimings(400, 200);
    setSink([](const std::string& who, uint64_t cookie, const std::string& img, const std::string& text, const std::string&) {
        std::lock_guard<std::mutex> lk(gm); got.push_back(Got{who, cookie, img, text}); gcv.notify_all();
    });

    watch("tef", 1, "C201", "E1", 99.7e6, "GB");
    ck(b.waitFor("SUBSCRIBE /topic/fm/ce1/c201/09970/image") && b.waitFor("SUBSCRIBE /topic/fm/ce1/c201/09970/text"),
       "tune: one connection, image + text subscribed");
    ck(waitGot(1, "https://img/ce1/c201.jpg", "show on ce1/c201"), "the broker's last value reaches the page at once");
    b.send("MESSAGE\ndestination:/topic/fm/ce1/c201/09970/text\nmessage-id:2\n\nTEXT Greg James" + NUL);
    ck(waitGot(1, "https://img/ce1/c201.jpg", "Greg James"), "a live TEXT change");
    b.send("MESSAGE\ndestination:/topic/fm/ce1/c201/09970/image\nmessage-id:3\n\nSHOW javascript:alert(1)" + NUL);
    ck(waitGot(1, "", "Greg James"), "a non-http SHOW is dropped (image cleared, never relayed)");

    // the ECC arrives later for the same station: no resubscribe, the value repeats for the (same) cookie
    watch("tef", 1, "C201", "", 99.7e6, "GB");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    int subs = 0;
    { std::lock_guard<std::mutex> lk(b.m); for (auto& x : b.log) if (x.rfind("SUBSCRIBE /topic/fm/ce1/c201", 0) == 0) ++subs; }
    ck(subs == 2, "same station, ECC from the country → no second SUBSCRIBE (" + std::to_string(subs) + ")");

    // retune to another station on the same broker
    watch("tef", 2, "C202", "E1", 89.1e6, "GB");
    ck(b.waitFor("SUBSCRIBE /topic/fm/ce1/c202/08910/image") && b.waitFor("UNSUBSCRIBE /topic/fm/ce1/c201/09970/image") &&
       b.waitFor("UNSUBSCRIBE /topic/fm/ce1/c201/09970/text"), "retune: new station subscribed, old one unsubscribed");
    ck(waitGot(2, "https://img/ce1/c202.jpg", "show on ce1/c202"), "the new station's value, under the new cookie");
    ck(b.accepts.load() == 1, "the one connection was shared across the retune");

    // a station with no VIS, twice: one lookup
    const int before = resolves.load();
    watch("tef", 3, "C999", "E1", 95.8e6, "GB");
    ck(b.waitFor("UNSUBSCRIBE /topic/fm/ce1/c202/08910/image"), "tuned to a station with no VIS → the last one unsubscribed");
    ck(b.waitFor("DISCONNECT") && b.waitFor("CLOSE", 2000), "nothing left → DISCONNECT and close after the grace");
    watch("tef", 4, "C201", "E1", 99.7e6, "GB");
    ck(waitGot(4, "https://img/ce1/c201.jpg", "show on ce1/c201"), "back to Radio 1 → reconnects, value at once");
    watch("tef", 5, "C999", "E1", 95.8e6, "GB");
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    ck(resolves.load() - before == 1, "no-VIS station resolved once, Radio 1 from the cache (" + std::to_string(resolves.load() - before) + " lookups)");

    // a broker that drops the connection → reconnect + resubscribe
    watch("tef", 6, "C201", "E1", 99.7e6, "GB");
    ck(waitGot(6, "https://img/ce1/c201.jpg", "show on ce1/c201"), "Radio 1 again");
    const int acc = b.accepts.load();
    { std::lock_guard<std::mutex> lk(b.m); if (b.cfd >= 0) ::shutdown(b.cfd, SHUT_RDWR); }
    for (int i = 0; i < 40 && b.accepts.load() == acc; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    ck(b.accepts.load() == acc + 1, "dropped by the broker → reconnected after the backoff");

    // stop
    watch("tef", 7, "", "", 0, "");
    ck(b.waitFor("UNSUBSCRIBE /topic/fm/ce1/c201/09970/text"), "stop → unsubscribed");
    shutdown();
    ::shutdown(b.lfd, SHUT_RDWR); ::close(b.lfd);
    b.th.join();
}

// ── ★ 12-12 DAB: the topic, the RadioDNS name, the report fragment, and the lease against the fake broker ──
static void testDab() {
    std::printf("DAB\n");
    ck(dabTopicBase(0xE1, 0xCE15, 0xC238, 0) == "/topic/dab/ce1/ce15/c238/0", "BBC World Service on 12B → /topic/dab/ce1/ce15/c238/0");
    ck(dabFqdn(0xE1, 0xCE15, 0xC238, 0) == "0.c238.ce15.ce1.dab.radiodns.org", "…and its RadioDNS name");
    ck(dabFqdn(0xE1, 0xC181, 0xC245, 0) == "0.c245.c181.ce1.dab.radiodns.org", "the name radiodns.cpp's note measured (planetradio)");
    ck(dabTopicBase(-1, 0xCE15, 0xC238, 0).empty() && dabTopicBase(0xE1, 0, 0xC238, 0).empty() && dabTopicBase(0xE1, 0xCE15, 0xC238, 16).empty(),
       "no ECC / no EId / a bad SCIdS → nothing");
    ck(dabProgJson("", "").empty(), "nothing said → no fragment");
    ck(dabProgJson("https://a/b.jpg", "Hi \"there\" <b>") == ",\"prog\":{\"img\":\"https://a/b.jpg\",\"text\":\"Hi \\\"there\\\" \\u003cb>\",\"src\":\"RadioVIS\"}",
       "★★ the fragment is JSON-escaped (quotes, and no literal <)");
    ck(dabProgJson("https://a/b\" onerror=\"x.jpg", "") .empty(), "★★ an image URL that could break an attribute is dropped");
    ck(dabProgJson("javascript:alert(1)", "t").find("javascript") == std::string::npos, "a non-http image never reaches the fragment");

    Broker b; b.start();
    const std::string hp = "127.0.0.1:" + std::to_string(b.port);
    std::atomic<int> resolves{0};
    setResolver([&](const std::string& fqdn, const std::string& kind, double, const std::string&, std::string& hostPort,
                    std::string& topic, bool& transient) {
        ++resolves; transient = false;
        if (kind == "E1" || kind.empty()) {   // ★ an FM ask (fmWant): pi, ecc, hz, iso — the topic from the PI
            if (fqdn == "C999") return false;
            hostPort = hp; topic = topicBase(fqdn, "E1", 97700000.0); return !topic.empty();
        }
        if (kind != "dab") return false;
        if (fqdn.rfind("0.c999.", 0) == 0) return false;   // a service with no VIS
        hostPort = hp;   // the topic is the caller's
        return !topic.empty();
    });
    setTimings(300, 200);
    setDabLeaseMs(700);
    std::string img, text;
    const auto ask = [&](uint32_t sid, int ms) {   // a report twice a second… faster here
        bool any = false;
        for (int t = 0; t < ms; t += 50) { any = dabWant(0xE1, 0xCE15, sid, 0, img, text) || any; std::this_thread::sleep_for(std::chrono::milliseconds(50)); }
        return any;
    };
    ck(!dabWant(0xE1, 0xCE15, 0xC238, 0, img, text) && img.empty(), "the first ask returns nothing yet (DNS + broker on the thread)");
    ck(b.waitFor("SUBSCRIBE /topic/dab/ce1/ce15/c238/0/image") && b.waitFor("SUBSCRIBE /topic/dab/ce1/ce15/c238/0/text"),
       "★ the tuned DAB service is subscribed, image + text");
    ck(ask(0xC238, 400) && img == "https://img//ce1/ce1.jpg" && text == "show on /ce1/ce1", "★ the broker's value comes back through dabWant");
    b.send("MESSAGE\ndestination:/topic/dab/ce1/ce15/c238/0/text\nmessage-id:9\n\nTEXT Business Daily" + NUL);
    ask(0xC238, 300);
    ck(text == "Business Daily", "a live TEXT change");
    // asked continuously: the lease holds well past its length
    ck(ask(0xC238, 1200) && !b.waitFor("UNSUBSCRIBE /topic/dab/ce1/ce15/c238/0/image", 10), "★ asked for → the lease holds past its length");
    // another listener's own station on the same broker: its own lease
    ask(0xC222, 300);
    ck(b.waitFor("SUBSCRIBE /topic/dab/ce1/ce15/c222/0/image"), "another service asked for → its own subscription");
    ck(b.accepts.load() == 1, "one connection to the broker for both");
    // nobody asks any more: both let go, then the connection after its grace
    ck(b.waitFor("UNSUBSCRIBE /topic/dab/ce1/ce15/c238/0/image", 3000) && b.waitFor("UNSUBSCRIBE /topic/dab/ce1/ce15/c222/0/text", 3000),
       "★★ not asked for past the lease → unsubscribed");
    ck(b.waitFor("DISCONNECT", 3000), "…and the connection closed after its grace");
    // a service with no VIS: one lookup however often it is asked
    const int before = resolves.load();
    ask(0xC999, 400);
    ck(resolves.load() - before == 1 && img.empty() && text.empty(), "no VIS → nothing, looked up once");

    // ★★ 12-12 SDR FM (each listener's ADVANCED RDS): the same lease, keyed on the station
    std::printf("FM lease (SDR WFM)\n");
    const auto askFm = [&](const char* pi, int ms) {
        bool any = false;
        for (int t = 0; t < ms; t += 50) { any = fmWant(pi, "E1", 97700000.0, "GB", img, text) || any; std::this_thread::sleep_for(std::chrono::milliseconds(50)); }
        return any;
    };
    ck(!fmWant("C201", "E1", 97700000.0, "GB", img, text), "the first FM ask returns nothing yet");
    const std::string fmTopic = topicBase("C201", "E1", 97700000.0);
    ck(b.waitFor("SUBSCRIBE " + fmTopic + "/image", 3000), "★ the listener's FM station is subscribed (" + fmTopic + ")");
    ck(askFm("C201", 500) && !img.empty(), "★ its value comes back through fmWant");
    ck(!fmWant("C20", "E1", 97700000.0, "GB", img, text) && !fmWant("C201", "E1", 0, "GB", img, text), "a bad PI / no frequency → nothing asked");
    ck(b.waitFor("UNSUBSCRIBE " + fmTopic + "/image", 3000), "★★ nobody asks past the lease → unsubscribed");
    shutdown();
    ::shutdown(b.lfd, SHUT_RDWR); ::close(b.lfd);
    b.th.join();
}

// ── ★★ 12-14 the SPI schedule fall-back: a silent broker → the schedule's programme (src SPI); the broker speaks → it wins ──
static void testSpiFallback() {
    std::printf("SPI schedule fall-back\n");
    std::string xml;
    if (FILE* f = std::fopen("test/fixtures/radiodns-spi/radiox-dab-20261214_PI.xml", "rb")) {
        char buf[4096]; size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) xml.append(buf, n);
        std::fclose(f);
    }
    ck(!xml.empty(), "the Radio X fixture is there (run from the repo root)");
    Broker b; b.start();
    const std::string hp = "127.0.0.1:" + std::to_string(b.port);
    setResolver([&](const std::string& fqdn, const std::string& kind, double, const std::string&, std::string& hostPort,
                    std::string& topic, bool& transient) {
        transient = false;
        if (kind != "dab") return false;
        if (fqdn.rfind("0.c4ce.", 0) == 0) return false;   // a service with NO RadioVIS at all, but a schedule
        hostPort = hp;
        return !topic.empty();
    });
    std::atomic<int> gets{0};
    std::mutex um; std::vector<std::string> urls;
    setSpi([&](const std::string& url) {
               ++gets; { std::lock_guard<std::mutex> lk(um); urls.push_back(url); }
               vsradiospi::Fetched f; f.status = 200; f.body = xml; return f;
           },
           [](const std::string& fqdn, bool& transient) { transient = false; return fqdn.rfind("0.c238.", 0) == 0 ? std::string() : std::string("http://epg.test:80"); },
           300, [] { return 1797206400000LL + 30 * 60000LL; });   // 2026-12-14T00:30Z
    setTimings(300, 200);
    setDabLeaseMs(5000);
    std::string img, text, src;
    const auto ask = [&](uint32_t sid, int ms) {
        bool any = false;
        for (int t = 0; t < ms; t += 50) { any = dabWant(0xE1, 0xC181, sid, 0, img, text, &src) || any; std::this_thread::sleep_for(std::chrono::milliseconds(50)); }
        return any;
    };
    // Radio X: subscribed, the broker says nothing
    ask(0xC4CD, 150);
    ck(b.waitFor("SUBSCRIBE /topic/dab/ce1/c181/c4cd/0/text"), "Radio X subscribed on the broker (which stays silent)");
    ck(img.empty() && text.empty() && gets.load() == 0, "★ inside the grace: nothing fetched yet (the broker might still speak)");
    ask(0xC4CD, 800);
    ck(text.rfind("Radio X Chilled with Sarah Gosling \xE2\x80\x94 ", 0) == 0 && src == "SPI",
       "★★ silent broker → the schedule's programme, labelled SPI: " + text);
    ck(img == "http://mediaweb.musicradio.com/ArtWork/SES/eece1a7a-278a-44bb-bfc9-583ddf7071dd", "…with its one image");
    { std::lock_guard<std::mutex> lk(um);
      ck(!urls.empty() && urls[0] == "http://epg.test:80/radiodns/spi/3.1/dab/ce1/c181/c4cd/0/20261214_PI.xml", "the dab/<gcc>/<eid>/<sid>/<scids> PI file"); }
    ck(dabProgJson(img, text, src).find("\"src\":\"SPI\"") != std::string::npos, "the report fragment says src SPI");
    const int g1 = gets.load();
    ask(0xC4CD, 400);
    ck(gets.load() == g1, "asked on and on → no second request (one document a station a day)");
    // the broker speaks: live RadioVIS wins at once
    b.send("MESSAGE\ndestination:/topic/dab/ce1/c181/c4cd/0/text\nmessage-id:7\n\nTEXT Live from the broker" + NUL);
    ask(0xC4CD, 300);
    ck(text == "Live from the broker" && src == "RadioVIS", "★★ the broker speaks → live RadioVIS wins over the schedule");
    // a service with no RadioVIS at all: the schedule alone
    ask(0xC4CE, 900);
    ck(text.rfind("Radio X Chilled", 0) == 0 && src == "SPI", "★ no RadioVIS at all → the schedule still fills in");
    // a service with no SPI service: nothing, no request
    const int g2 = gets.load();
    setResolver([&](const std::string&, const std::string&, double, const std::string&, std::string&, std::string&, bool& t) { t = false; return false; });
    dabWant(0xE1, 0xCE15, 0xC238, 0, img, text, &src);
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    dabWant(0xE1, 0xCE15, 0xC238, 0, img, text, &src);
    ck(img.empty() && text.empty() && gets.load() == g2, "no SPI service (the BBC's) → nothing shown, no PI request");
    shutdown();
    ::shutdown(b.lfd, SHUT_RDWR); ::close(b.lfd);
    b.th.join();
}

int main() {
    testParser();
    testBodies();
    testRegistry();
    // ★ 12-14 no network in the older parts: the schedule fall-back answers "no SPI service" there (testSpiFallback sets its own)
    setSpi([](const std::string&) { return vsradiospi::Fetched{}; },
           [](const std::string&, bool& transient) { transient = false; return std::string(); }, kSpiGraceMs);
    testService();
    testDab();
    testSpiFallback();
    std::printf("\n%d passed, %d failed\n", passes, fails);
    return fails ? 1 : 0;
}
