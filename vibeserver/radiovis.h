#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "radiospi.h"

/**
 * RadioVIS — the broadcaster's own PROGRAMME IMAGE and NOW text for the tuned FM station (Stuart 12-08).
 *
 * ★★★ WHAT IT IS. RadioDNS (radiodns.h) finds a station's broadcaster from PI + ECC + frequency. The same CNAME
 *     answers an SRV `_radiovis._tcp.<cname>`, which names a STOMP broker (BBC: stomp.radiovis.api.bbci.co.uk:61613,
 *     Global: vis.musicradio.com:61613). Subscribe to /topic/fm/<gcc>/<pi>/<freq>/image and /text and the broker sends
 *     `SHOW <url>` (the programme / song image) and `TEXT <string>` (show or now-playing) — the LAST value at once on
 *     SUBSCRIBE, then each change. Measured 2026-12-08: BBC sends programme images and show text, Global now-playing.
 *
 * ★★ SERVER SIDE, because a browser can speak neither STOMP over raw TCP nor DNS. And LIGHT, because Pi 2-class servers
 *    run it: the server NEVER downloads an image — it relays the URL and the text, and the browser fetches the picture.
 *
 * ★★ ONE CONNECTION PER BROKER HOST, SHARED, subscribed ONLY to the stations somebody is on right now. A station nobody
 *    is on is UNSUBSCRIBED; a connection with nothing left is closed after a short grace (a retune between two BBC
 *    stations keeps it). Reconnects back off (5 s doubling to 5 min). A station with no VIS is remembered for an hour, so
 *    tuning past it again costs no DNS.
 *
 * ★ One thread (vibe-radiovis, bulk priority — nobody waits on it), blocking I/O with timeouts, poll() with a wake pipe:
 *   it sleeps until a broker sends something, a watch changes, or a reconnect/grace deadline comes. Linux + macOS.
 */
namespace vsradiovis {

// ── the pure parts (tested in test-radiovis.cpp) ─────────────────────────────────────────────

/** One STOMP frame. Header values are unescaped (STOMP 1.2: \\c \\n \\r \\\\) except in CONNECTED. */
struct Frame {
    std::string command;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    /** The FIRST value of a header (STOMP: a repeated header's first occurrence wins), or empty. */
    std::string header(const std::string& name) const;
};

/** A STOMP frame reader fed with whatever a TCP read returned — half a frame, three frames, heart-beat newlines between
 *  them. Bodies end at their NUL, or after `content-length` bytes when the header is present (a body may then hold NULs).
 *  ★ Bounded: a frame larger than kMaxFrame marks the stream broken (the caller drops the connection). */
class FrameParser {
public:
    static constexpr size_t kMaxFrame = 64 * 1024;
    void feed(const char* p, size_t n);
    /** The next whole frame, if one has arrived. */
    bool next(Frame& out);
    /** Heart-beats (bare EOLs between frames) seen so far. */
    uint64_t heartbeats() const { return beats_; }
    bool broken() const { return broken_; }
    void reset() { buf_.clear(); beats_ = 0; broken_ = false; }
private:
    std::string buf_;
    uint64_t beats_ = 0;
    bool broken_ = false;
};

/** A RadioVIS body: "SHOW <url>" → kind "SHOW", "TEXT <string>" → kind "TEXT". False for anything else. */
bool parseBody(const std::string& body, std::string& kind, std::string& value);

/** "/topic/fm/<gcc>/<pi>/<freq>" for an FM service — gcc = the PI's country nibble + the ECC, pi lowercase hex, freq
 *  5 digits in 10 kHz units (BBC Radio 1 99.7 MHz, PI C201, ECC E1 → /topic/fm/ce1/c201/09970). Append /image or /text.
 *  Empty when any part is missing. */
std::string topicBase(const std::string& piHex, const std::string& ecc, double freqHz);

/** ★ 12-12 DAB: "/topic/dab/<gcc>/<eid>/<sid>/<scids>" — gcc = the SId's country nibble + the ECC, all lowercase hex
 *  (BBC World Service on 12B: ECC E1, EId CE15, SId C238, SCIdS 0 → /topic/dab/ce1/ce15/c238/0). Empty when a part is bad. */
std::string dabTopicBase(int ecc, uint16_t eid, uint32_t sid, int scids);
/** ★ 12-12 the RadioDNS name of a DAB service: <scids>.<sid>.<eid>.<gcc>.dab.radiodns.org (radiodns.cpp logoForDab's). */
std::string dabFqdn(int ecc, uint16_t eid, uint32_t sid, int scids);
/** ★ 12-12 the `,"prog":{…}` fragment a DAB report (or an FM `rds` message) carries — JSON-escaped, "" when both are empty.
 *  ★ 12-14 `src` says where it came from: "RadioVIS" (the live broker) or "SPI" (the broadcaster's published schedule,
 *  radiospi.h). Both are RadioDNS, internet data; the clients label either one the same way ("RADIODNS" / "NOW · RadioDNS"). */
std::string dabProgJson(const std::string& img, const std::string& text, const std::string& src = "RadioVIS");

/** The frames this client sends. */
std::string encodeConnect(const std::string& host);
std::string encodeSubscribe(int id, const std::string& destination);
std::string encodeUnsubscribe(int id, const std::string& destination);
std::string encodeDisconnect();

/** Text for a page: control characters out, runs of space folded, at most 300 bytes (never cut inside a UTF-8 char). */
std::string cleanText(const std::string& s);
/** An image URL fit to hand to a browser: http(s) only, no space / quote / angle bracket / control, ≤ 1000 bytes; else "". */
std::string cleanUrl(const std::string& s);

/** Which topics each broker connection carries, counted — a topic is SUBSCRIBEd on its first holder and UNSUBSCRIBEd when
 *  its last lets go. Pure bookkeeping, no I/O. */
class Registry {
public:
    /** Hold `topic` on `host`. Returns the new subscription id when this is its first holder (send SUBSCRIBE), else 0. */
    int acquire(const std::string& host, const std::string& topic);
    /** Let go. Returns the subscription id when that was the last holder (send UNSUBSCRIBE), else 0 (also for an unknown). */
    int release(const std::string& host, const std::string& topic);
    /** Distinct topics held on `host` (0 = the connection may close). */
    size_t topicsOn(const std::string& host) const;
    /** Every topic held on `host` with its id — what a (re)connect must SUBSCRIBE. */
    std::vector<std::pair<std::string, int>> subscriptions(const std::string& host) const;
    /** The host carrying a subscription id… */
    int idFor(const std::string& host, const std::string& topic) const;
    std::vector<std::string> hosts() const;
private:
    struct Sub { int id = 0; int refs = 0; };
    std::map<std::string, std::map<std::string, Sub>> byHost_;
    int nextId_ = 1;
};

// ── the service ──────────────────────────────────────────────────────────────────────────────

/** Called (on the RadioVIS thread, no lock held) with the station's current image URL and text whenever either changes —
 *  both empty = nothing (yet / any more). `cookie` is what watch() was given, so a caller can drop a late answer.
 *  `src` = "RadioVIS" (live) or "SPI" (the schedule's programme, when the broker has said nothing — radiospi.h). */
using Sink = std::function<void(const std::string& who, uint64_t cookie, const std::string& img, const std::string& text,
                                const std::string& src)>;
void setSink(Sink fn);

/**
 * Follow one FM station for `who` (a listener, or "tef" for the TEF's one dial) — replacing whatever `who` followed. Returns
 * at once: the DNS work and the broker run on the RadioVIS thread. An ECC that is empty / "00" is worked out the way logos
 * do it (vsradiodns::eccCandidates, the receiver's country `preferIso` first). An empty `piHex` = stop following.
 * ★ Calling again with the same station and a new cookie only changes the cookie (and repeats the current value to it).
 */
void watch(const std::string& who, uint64_t cookie, const std::string& piHex, const std::string& ecc, double freqHz,
           const std::string& preferIso);

/**
 * ★★ 12-12 RADIOVIS FOR A DAB SERVICE, BY LEASE — for the TUNED service's row in the DAB station list (the multiplex's own
 * slideshow and schedule come first; this fills in, labelled as from the internet). Called from the DAB report builder
 * with every report (twice a second): it only touches a timestamp and copies out the current value, so it is free on a
 * Pi 2. The first call starts following the service (RadioDNS CNAME → SRV _radiovis._tcp → SUBSCRIBE, on the RadioVIS
 * thread); a service no report has asked for in kDabLeaseMs is let go (UNSUBSCRIBE; the connection's own grace follows).
 * Each own-station listener's service is its own lease, so a listener only ever triggers the service they are on.
 * Returns true with the image URL / text (either may be empty) when the broker has said something.
 */
bool dabWant(int ecc, uint16_t eid, uint32_t sid, int scids, std::string& img, std::string& text, std::string* src = nullptr);
/** ★★ 12-12 The same lease for an SDR's FM station (each listener's ADVANCED RDS): PI hex, ECC hex ("" = work it out from
 *  `preferIso`, as watch() does), the frequency in Hz. Asked by the FM metadata sender once a second while on WFM. */
bool fmWant(const std::string& piHex, const std::string& ecc, double freqHz, const std::string& preferIso,
            std::string& img, std::string& text, std::string* src = nullptr);
constexpr int kDabLeaseMs = 60000;
/** Tests: a shorter lease. */
void setDabLeaseMs(int ms);

/** For tests and the probe: how a station resolves to "host:port" of its VIS broker and its topic base (empty = no VIS).
 *  Default = RadioDNS (CNAME, then SRV _radiovis._tcp). `transient` = the network did not answer (cache it briefly). */
/*  ★ 12-12 a DAB service comes through the same hook as piHex = its RadioDNS fqdn, ecc = "dab", freqHz = 0, with `topic`
 *  already set to its topic base (the resolver may leave it). */
using ResolveFn = std::function<bool(const std::string& piHex, const std::string& ecc, double freqHz,
                                     const std::string& preferIso, std::string& hostPort, std::string& topic,
                                     bool& transient)>;
void setResolver(ResolveFn fn);
/** The grace before an unused connection closes (default 30 s) and the first reconnect delay (default 5 s) — tests. */
void setTimings(int graceMs, int retryMs);

/**
 * ★★ 12-14 THE SCHEDULE FALL-BACK (radiospi.h). Every station followed here (watch / dabWant / fmWant) whose broker has
 * given no text and no image `graceMs` after the station was taken up — or that has no RadioVIS at all — has its SPI
 * programme-information file read (once a UTC day, cached per station) and the programme on now is supplied instead,
 * with src "SPI"; the hand-over to the next programme is a local deadline on this thread. Live RadioVIS always wins.
 * Tests inject the transport and the clock here; unset = RadioDNS (vsradiodns::spiBaseOf + httpGetStatus) and the system
 * clock. `clockMs` returns epoch ms.
 */
void setSpi(vsradiospi::GetFn get, vsradiospi::BaseFn base, int graceMs, std::function<int64_t()> clockMs = {});
constexpr int kSpiGraceMs = 8000;

/** Stop the thread and close every connection (tests, shutdown). */
void shutdown();

}  // namespace vsradiovis
