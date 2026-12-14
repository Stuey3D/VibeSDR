#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

/**
 * RadioDNS SPI PROGRAMME SCHEDULE — the fall-back for a station whose RadioVIS broker says nothing (Stuart 12-14).
 *
 * ★★★ WHY. RadioVIS (radiovis.h) is live and wins whenever it speaks. But Global's broker sent NOTHING for Radio X on
 *     D1 National (subscribed /topic/dab/ce1/c181/c4cd/0, silent), while the same broadcaster publishes the SPI
 *     schedule (_radioepg._tcp.rdns.musicradio.com → epg.musicradio.com:80):
 *       …/radiodns/spi/3.1/dab/ce1/c181/c4cd/0/<YYYYMMDD>_PI.xml   (12 KB, 200)
 *     — and the app already shows "Radio X Chilled with Sarah Gosling" plus its picture on an FM-DX server from exactly
 *     that file (src/services/radioDnsProg.ts). This is the same logic, ported, with the same limits, so a VibeServer
 *     listener sees what an FM-DX listener sees.
 *
 * ★★ LIGHT (Pi 2), the app's limits unchanged:
 *    - ONE document per station per UTC day (two at most, when the day's file does not cover now), cached per station;
 *      the current programme is picked from it locally and the hand-over to the next is a local deadline — no polling;
 *    - a good schedule is re-read at most every 6 h (late changes), or when it runs out;
 *    - a station with no PI file (404 / 401 — the BBC's) is remembered for an hour; a failure backs off 1 min doubling
 *      to 30 min;
 *    - documents over 512 KB are refused; ONE image per programme, the smallest ≥ 320 px wide (never the 2048 px one).
 *    The server relays the image URL only; it never downloads a picture.
 *
 * The fetching is the RadioVIS thread's (radiovis.cpp); this file is the pure part plus the cache, with the network and
 * the clock injected so test-radiospi.cpp needs neither.
 */
namespace vsradiospi {

constexpr size_t kMaxDoc = 512 * 1024;
/** ★★ 12-14 WORLDWIDE (Stuart: "if radioDNS has a basic station tagline for worldwide can we do the same worldwide"): a
 *  broadcaster's SI.xml lists EVERY service it runs (Global's: 399 KB, 161 services), so a bigger group anywhere would
 *  cross kMaxDoc. Read once a day per broadcaster, only the taglines kept — 4 MB is safe on a Pi 2. */
constexpr size_t kMaxSi = 4 * 1024 * 1024;
constexpr int64_t kHitTtlMs = 6LL * 3600 * 1000;
constexpr int64_t kMissTtlMs = 3600LL * 1000;
constexpr int64_t kFailBaseMs = 60LL * 1000;
constexpr int64_t kFailMaxMs = 30LL * 60 * 1000;

struct Programme {
    int64_t startMs = 0, stopMs = 0;    // epoch ms (UTC)
    std::string text;                   // "Title — description" (the app's NOW row), ≤ 200 bytes
    std::string img;                    // one http(s) URL, or ""
    /** ★★ 12-14 not a programme: the station's TAGLINE from its broadcaster's SI.xml (<shortDescription>), shown when
     *  there is no schedule and no RadioVIS (Bauer publishes SI only — Stuart: "display the station tagline to at least
     *  make it not look so empty"). */
    bool tagline = false;
};

/** ISO 8601 duration ("PT2H", "PT1H30M", "PT45M30S", "P1D") → ms; 0 when unreadable. */
int64_t isoDurationMs(const std::string& d);
/** ISO 8601 date-time ("2026-12-14T19:00:00+00:00", "…Z", fractional seconds) → epoch ms; -1 when unreadable.
 *  No offset = UTC. */
int64_t isoTimeMs(const std::string& t);
/** XML text → display text: CDATA, entities, control characters out, spaces folded, ≤ 200 bytes (never mid-UTF-8). */
std::string cleanText(const std::string& s);

/** The programmes in a PI document, in time order. Empty for a document over kMaxDoc. */
std::vector<Programme> parseSchedule(const std::string& xml);
/** ★★ 12-14 SI.xml → bearer id ("dab:ce1.c181.c5c0.0", "fm:ce1.c474.10490") → the service's tagline (<shortDescription>,
 *  else <longDescription>), cleaned. Only services that have one. Empty for a document over kMaxSi. */
std::map<std::string, std::string> parseTaglines(const std::string& siXml);
/** "dab/ce1/c181/c5c0/0" → "dab:ce1.c181.c5c0.0"; "fm/ce1/c474/10490" → "fm:ce1.c474.10490". */
std::string bearerFromPath(const std::string& path);
/** The programme on air at `nowMs`, or nullptr. */
const Programme* progAt(const std::vector<Programme>& list, int64_t nowMs);

/** The SPI bearer path of a RadioDNS name: "0.c4cd.c181.ce1.dab.radiodns.org" → "dab/ce1/c181/c4cd/0",
 *  "10490.c474.ce1.fm.radiodns.org" → "fm/ce1/c474/10490". "" when it is neither. */
std::string pathFromFqdn(const std::string& fqdn);
/** …and back. */
std::string fqdnFromPath(const std::string& path);
/** "<base>/radiodns/spi/3.1/<path>/<YYYYMMDD>_PI.xml" for the UTC day holding `dayMs`. "" when a part is missing. */
std::string piUrl(const std::string& base, const std::string& path, int64_t dayMs);

/** An HTTP answer: status 0 = the network did not answer (a failure, backed off); 413 = refused as too large. */
struct Fetched { int status = 0; std::string body; };
using GetFn = std::function<Fetched(const std::string& url)>;
/** The SPI base ("http://host:port" / "https://host") for a RadioDNS name; "" with transient=false = the station has no
 *  SPI service, "" with transient=true = could not ask. */
using BaseFn = std::function<std::string(const std::string& fqdn, bool& transient)>;

/**
 * The schedule cache, one entry per station (RadioDNS name). Not thread-safe: the RadioVIS thread owns it.
 */
class Schedules {
public:
    Schedules(GetFn get, BaseFn base) : get_(std::move(get)), base_(std::move(base)) {}
    /**
     * What is on for `fqdn` at `nowMs` (epoch ms), fetching only when the cache says to. True with `out` when a programme
     * is on. `nextMs` (epoch ms) is when to ask again: the programme's end (+1 s, the hand-over), a miss's expiry, or a
     * failure's back-off — never sooner than 30 s, never later than an hour. `fetched` (optional) says a request was made.
     */
    bool current(const std::string& fqdn, int64_t nowMs, Programme& out, int64_t& nextMs, bool* fetched = nullptr);
    /** Tests: the cache's view of a station: "hit" / "miss" / "fail" / "". */
    std::string kindOf(const std::string& fqdn) const;
    size_t size() const { return cache_.size(); }
private:
    enum Kind { Hit, Miss, Fail };
    struct Entry { std::vector<Programme> list; int64_t atMs = 0; Kind kind = Miss; int fails = 0; int64_t retryAtMs = 0;
                   std::string tagline; };
    /** ★★ 12-14 one SI.xml per broadcaster (SPI base), read at most once a day — only the taglines are kept. */
    struct Si { int64_t atMs = 0; std::map<std::string, std::string> taglines; };
    std::string taglineFor(const std::string& base, const std::string& path, int64_t nowMs);
    std::map<std::string, Si> si_;
    Entry fetch(const std::string& fqdn, int64_t nowMs);
    GetFn get_;
    BaseFn base_;
    std::map<std::string, Entry> cache_;
};

}  // namespace vsradiospi
