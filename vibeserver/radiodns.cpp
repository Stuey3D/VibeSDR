#include "radiodns.h"
#include "proc.h"

#include <algorithm>
#include <array>
#include <cctype>
// ★★★ <cmath> FOR llround, AND ITS ABSENCE ONLY BROKE THE PI. libc++ (the Mac) pulls it in
//     transitively through <string>, libstdc++ (bookworm/GCC) does not — so this file built
//     cleanly here and failed the publish with "'llround' was not declared in this scope".
//     That failed build is WHY the demo Pi answered 404 for /vibeserver/stationlogo: the
//     endpoint was never in a package. A Mac-only compile is not evidence that the release
//     builds (2026-08-11).
#include <cmath>
#include <cstdio>
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <unistd.h>
#include <cstdlib>
#include <cstdio>
#include <sys/stat.h>

namespace vsradiodns {
namespace {

std::mutex g_mtx;
std::string g_dir = "/var/lib/vibeserver";

/** ★ `name` rides along with the url because they come from the SAME SI.xml fetch and the same
 *  <service> block — caching one and not the other would mean a second identical lookup for a
 *  value we already had in hand, and the two could then disagree. */
struct Entry { std::string url; std::string name; time_t at = 0; bool transient = false; };
/** ★ Set by the resolvers when the NETWORK answered nothing at all — a DoH query that returned no
 *  document is not "this station has no logo", it is "we could not ask". Remembering that for an
 *  hour as a miss is exactly the unreliability Stuart has always seen on the Xcover: one slow
 *  wifi moment on first tune and the station stays logo-less until the cache expires. */
static thread_local bool g_lastQueryTransient = false;
constexpr time_t kTransientTtl = 45;
std::map<std::string, Entry> g_cache;
// ★ A day for a hit, an hour for a miss. Logos change rarely; a station JOINING RadioDNS is worth
//   noticing sooner than that, but not at the cost of a lookup every time somebody tunes past.
constexpr time_t kHitTtl  = 24 * 3600;
constexpr time_t kMissTtl = 3600;

std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

/** ★ curl, exactly as eibi/geoip/asndb do it — the daemon has no TLS stack of its own and this is
 *  a rare fetch. Run through vibeproc, never a shell: see the note on httpGet below. */
FetchFn g_fetch;



/** Extract a JSON string value for `key` — enough for the DoH answer, which is flat and small. */
/** ★★ ONE PLACE THAT FETCHES. It was three curl command lines with their own timeouts and
 *  quoting; now the URL and the Accept header are the only things a caller supplies, which is what
 *  makes the transport swappable at all — and what made it a one-line job to take the shell out. */
std::string httpGet(const std::string& url, const std::string& accept) {
    if (g_fetch) return g_fetch(url, accept);
    /* ★★★ NO SHELL, AND ON THIS PATH THAT IS A SECURITY FIX, NOT A TIDY-UP. This built a command
     *  line and wrapped the URL in single quotes. The DAB lookup composes its FQDN from the
     *  service and ensemble identifiers, which are DECODED OFF THE AIR, and the later fetches use
     *  a hostname that came out of a DNS answer — so a single quote in any of them closed ours and
     *  handed the remainder to /bin/sh as commands, running as the vibeserver user on the
     *  receiver. CodeQL called it cpp/command-line-injection and it was right.
     *  ★★ An argument vector cannot have this bug: one argument is one argument whatever bytes are
     *     in it. There is nothing to escape, so there is nothing to escape WRONGLY — which matters
     *     because the old code believed it was quoting correctly. */
    /* ★★★ FOLLOW REDIRECTS, OR HALF THE BROADCASTERS ARE UNREACHABLE. The SRV record gives a
     *  host AND A PORT, and plenty of broadcasters advertise port 80 and then 301 you to HTTPS.
     *  Without -L curl returns the redirect's body — a few bytes of nothing — and the chain dies
     *  one step from the answer.
     *
     *  ★★★ MEASURED, 2026-09-13. Hits Radio 90s / 00s and Magic Radio on D1 National all had
     *      logos in RadioDNS's own bundle and none in our list. Every step of the chain was fine:
     *        0.c245.c181.ce1.dab.radiodns.org  CNAME planetradio.co.uk
     *        _radioepg._tcp.planetradio.co.uk  SRV   listenapi.planetradio.co.uk:80
     *        http://listenapi.planetradio.co.uk/radiodns/spi/3.1/SI.xml
     *            -> 301 https://listenapi.planetradio.co.uk:443/radiodns/spi/3.1/SI.xml
     *            -> 200, 295,469 bytes, containing C245, C246 AND C0C6.
     *      The document was there the whole time. Stuart asked the right question — "are we being
     *      too strict with the lookup?" — and this was the strictness: taking the SRV's port as
     *      final and refusing the redirect it answers with.
     *
     *  ★★ IT ALSO EXPLAINS WHY THE APP LOOKED BETTER THAN THE SERVER. radiodns.ts uses fetch(),
     *     which follows redirects by default — but on a VibeServer the app deliberately PREFERS
     *     the server's cached answer, so the server's stricter fetch is the one that decides.
     *
     *  ★ BOUNDED, because this URL is built from identifiers decoded OFF THE AIR and a hostname
     *    that came out of a DNS answer — the same reasoning as the no-shell note above. Three hops
     *    maximum, and http/https only, so a redirect cannot walk us onto file:// or any other
     *    scheme curl happens to support. No --location-trusted: we send no credentials and a
     *    redirect must never be able to acquire any. */
    std::vector<std::string> argv{"curl", "-fsS", "--max-time", "12",
                                  "-L", "--max-redirs", "3", "--proto", "=http,https"};
    if (!accept.empty()) { argv.push_back("-H"); argv.push_back("accept: " + accept); }
    argv.push_back(url);
    std::string out;
    vibeproc::run(argv, &out);
    return out;
}

std::string jsonStr(const std::string& s, const std::string& key) {
    const std::string k = "\"" + key + "\"";
    size_t i = s.find(k);
    while (i != std::string::npos) {
        size_t c = s.find(':', i + k.size());
        if (c == std::string::npos) return {};
        size_t q1 = s.find('"', c);
        if (q1 == std::string::npos) return {};
        size_t q2 = s.find('"', q1 + 1);
        if (q2 == std::string::npos) return {};
        return s.substr(q1 + 1, q2 - q1 - 1);
    }
    return {};
}

/**
 * The RadioDNS FM FQDN.
 *
 * ★★ THE GCC IS NOT THE ECC. It is the PI's COUNTRY NIBBLE followed by the ECC — "c" from PI
 *    C202 plus ECC E1 gives "ce1". Using the ECC alone resolves nothing, and it is the kind of
 *    mistake that looks like "RadioDNS has no entry for this station" rather than like a bug.
 * ★ Frequency is MHz x 100, five digits, zero padded: 88.1 MHz -> "08810". (Units of 10 kHz — my
 *   first cut divided by 100 kHz and produced "00881", which resolves nothing; the comment beside
 *   it already had the right answer, which is the useful kind of disagreement to notice.)
 */
std::string fqdnFor(const std::string& piHex, const std::string& ecc, double freqHz) {
    if (piHex.size() != 4 || ecc.size() < 2 || freqHz <= 0) return {};
    const std::string pi = lower(piHex);
    const std::string gcc = std::string(1, pi[0]) + lower(ecc.substr(ecc.size() - 2));
    char f[16];
    std::snprintf(f, sizeof f, "%05d", (int)std::llround(freqHz / 10000.0));
    return std::string(f) + "." + pi + "." + gcc + ".fm.radiodns.org";
}

/** Resolve an SRV record over DoH. Returns "host:port", or empty.
 *  ★★★ THE CNAME TARGET IS NOT A WEB SERVER — it is a naming anchor, and this step is what I
 *      missed first time round: 08810.c202.ce1.fm.radiodns.org resolves to
 *      radiodns.api.bbci.co.uk, which HAS NO ADDRESS RECORD AT ALL ("could not resolve host").
 *      The service itself is found with an SRV lookup under that name — _radiospi._tcp — which
 *      gives the real host AND the port, and the port is what says whether to speak http or
 *      https. The BBC answers 443 (https); the spec's older _radioepg._tcp answers 80. */
std::string resolveSrv(const std::string& name) {
    const std::string js = httpGet(
        "https://cloudflare-dns.com/dns-query?name=" + name + "&type=SRV", "application/dns-json");
    if (js.empty()) g_lastQueryTransient = true;
    const size_t a = js.find("\"Answer\"");
    if (a == std::string::npos) return {};
    // "data":"<prio> <weight> <port> <target>"
    const std::string rec = jsonStr(js.substr(a), "data");
    int prio = 0, weight = 0, port = 0;
    char host[256] = {0};
    if (std::sscanf(rec.c_str(), "%d %d %d %255s", &prio, &weight, &port, host) != 4) return {};
    std::string h(host);
    if (!h.empty() && h.back() == '.') h.pop_back();
    if (h.empty() || port <= 0) return {};
    return h + ":" + std::to_string(port);
}

/** Resolve a CNAME over DNS-over-HTTPS. ★ A page cannot do this and neither can plain curl, but
 *  the JSON DoH API is an ordinary HTTPS GET — which is why this is a server-side feature. */
std::string resolveCname(const std::string& fqdn) {
    const std::string js = httpGet(
        "https://cloudflare-dns.com/dns-query?name=" + fqdn + "&type=CNAME", "application/dns-json");
    g_lastQueryTransient = js.empty();
    if (js.empty()) return {};
    // The answer's "data" is the target, with a trailing dot.
    const size_t a = js.find("\"Answer\"");
    if (a == std::string::npos) return {};
    std::string host = jsonStr(js.substr(a), "data");
    if (!host.empty() && host.back() == '.') host.pop_back();
    return host;
}

/** Pull the logo out of an SPI document for OUR bearer.
 *  ★★ The document lists every service the broadcaster runs, so taking the first <multimedia> in
 *     the file would hand back a SIBLING STATION'S logo — Radio 1's artwork on Radio 4. The bearer
 *     id is what says which service is ours, so the search is scoped to the <service> block that
 *     contains it. */
/** ★★★ AND THE BROADCASTER'S OWN NAME, WHICH WE FETCHED ALL ALONG AND THREW AWAY.
 *
 *  SI.xml carries <shortName>/<mediumName>/<longName> in the same <service> block as the logo, and
 *  this function parsed straight past them. That is the whole of the "we already query radiodns for
 *  the logos anyway" fix (Stuart, 2026-09-20): for any station whose logo resolves we are one return
 *  value away from an AUTHORITATIVE station name, PI-keyed, already cached, no extra network call
 *  and no third-party terms.
 *  ★★ It is why a marquee PS need not be reassembled at all for these stations — the broadcaster has
 *     already told us what they are called, in the right word order.
 *  ★ mediumName first: shortName is 8 characters (the same cramped field as PS, often "MASSA"),
 *    longName can be a legal entity ("Radio Massa Umuarama Ltda"). mediumName (≈16) is the one
 *    humans would write on the tin. Fall back in both directions rather than return nothing. */
static std::string nameFromServiceBlock(const std::string& block) {
    auto tagText = [&](const char* tag) -> std::string {
        const std::string openTag = std::string("<") + tag;
        size_t i = block.find(openTag);
        if (i == std::string::npos) return {};
        // ★ Tolerate attributes and namespace prefixes: match "<mediumName" then its own '>'.
        const size_t gt = block.find('>', i);
        if (gt == std::string::npos) return {};
        const std::string closeTag = std::string("</") + tag + ">";
        const size_t e = block.find(closeTag, gt);
        if (e == std::string::npos) return {};
        std::string t = block.substr(gt + 1, e - gt - 1);
        // Trim whitespace the pretty-printers leave behind.
        const size_t a = t.find_first_not_of(" \t\r\n");
        const size_t z = t.find_last_not_of(" \t\r\n");
        if (a == std::string::npos) return {};
        t = t.substr(a, z - a + 1);
        // ★ An empty or entity-only name is not a name; let the caller fall down the ladder.
        return t.find('<') == std::string::npos ? t : std::string();
    };
    for (const char* tag : { "mediumName", "shortName", "longName" }) {
        const std::string n = tagText(tag);
        if (!n.empty()) return n;
    }
    return {};
}

std::string logoFromSpi(const std::string& xml, const std::string& bearerId, std::string* nameOut) {
    const size_t b = xml.find(bearerId);
    if (b == std::string::npos) return {};
    /* Walk back to this service's opening tag, forward to its close.
     * ★★ THE TAG MUST MATCH EXACTLY. "<service" is a PREFIX of "<serviceProvider",
     *    "<serviceGroup" and "<serviceGroupMember", and a plain rfind would happily stop on any of
     *    them — handing back the PROVIDER's name ("Global Media & Entertainment") instead of the
     *    station's ("Capital Birmingham"), which is the sibling-station mix-up this scoping exists
     *    to prevent, one level up. Measured on Global's real SI.xml (411 KB, 1159 bearers): none
     *    would misresolve today, so this is latent rather than live — but it costs one predicate. */
    size_t open = std::string::npos;
    for (size_t k = b; k != std::string::npos; ) {
        k = xml.rfind("<service", k);
        if (k == std::string::npos) break;
        const char after = (k + 8 < xml.size()) ? xml[k + 8] : '\0';
        if (after == '>' || after == ' ' || after == '\t' || after == '\r' || after == '\n') { open = k; break; }
        if (k == 0) break;
        k--;
    }
    size_t close = xml.find("</service>", b);
    if (open == std::string::npos) return {};
    if (close == std::string::npos) close = xml.size();
    const std::string block = xml.substr(open, close - open);

    // ★ Prefer a bigger logo: these are offered at several sizes and the bar can scale down far
    //   more gracefully than it can scale up.
    std::string best; int bestW = -1;
    size_t i = 0;
    while ((i = block.find("<multimedia", i)) != std::string::npos) {
        const size_t end = block.find('>', i);
        if (end == std::string::npos) break;
        const std::string tag = block.substr(i, end - i);
        i = end;
        const size_t u = tag.find("url=\"");
        if (u == std::string::npos) continue;
        const size_t u2 = tag.find('"', u + 5);
        if (u2 == std::string::npos) continue;
        std::string url = tag.substr(u + 5, u2 - u - 5);
        if (url.rfind("http", 0) != 0) continue;
        // ★★★ https OR THE BROWSER WILL NOT LOAD IT AT ALL. SPI documents still carry plain http
        //     urls — Global's Classic FM entry does — and a page served over https (the demo, and
        //     any tunnelled server) BLOCKS mixed content before a request is made. The failure is
        //     silent and looks exactly like "this station has no logo", which is the case we just
        //     went to some trouble to fix. Both schemes answered 200 for every host tested, so
        //     the upgrade costs nothing; a host that genuinely cannot do TLS simply fails to load
        //     and the client falls back, as it does for a station with no SPI entry at all.
        if (url.rfind("http://", 0) == 0) url = "https://" + url.substr(7);
        int w = 0;
        const size_t wp = tag.find("width=\"");
        if (wp != std::string::npos) w = atoi(tag.c_str() + wp + 7);
        if (w > bestW) { bestW = w; best = url; }
    }
    // ★ The name is taken from the SAME <service> block as the logo, so it can never be a sibling
    //   station's — the bearer id scoped both.
    if (nameOut) *nameOut = nameFromServiceBlock(block);
    return best;
}

}  // namespace

/** The ECC country table: row = ECC, column = the PI's country nibble 1..F.
 *  ★ Mirrored from src/services/rdsCountry.ts and kept in the SAME order and shape so the two can
 *    be diffed by eye — a divergence shows up as a station whose logo works in the app and not in
 *    the browser, which is miserable to chase from either end alone.
 *  ★ A function rather than two copies: eccForIso() and eccCandidates() both need it, and a second
 *    transcription of 22 rows of country codes is a typo waiting to happen. */
const std::map<std::string, std::array<const char*, 15>>& kEccTable() {
    static const std::map<std::string, std::array<const char*, 15>> kTable = {
        {"A1", {{"",   "",   "",   "",   "",   "",   "",   "",   "",   "",   "CA", "CA", "CA", "CA", "GL"}}},
        {"A2", {{"AI", "AG", "",   "FK", "BB", "BZ", "KY", "CR", "CU", "AR", "BR", "",   "",   "GP", "BS"}}},
        {"A3", {{"BO", "CO", "JM", "MQ", "",   "PY", "NI", "",   "PA", "DM", "DO", "CL", "GD", "TB", "GY"}}},
        {"A4", {{"GT", "HN", "AW", "",   "MS", "TT", "PE", "SR", "UY", "KN", "LC", "SN", "HT", "VE", "VG"}}},
        {"A5", {{"",   "",   "",   "",   "",   "",   "",   "",   "",   "",   "MX", "VC", "MX", "MX", "MX"}}},
        {"A6", {{"",   "",   "",   "",   "",   "",   "",   "",   "",   "",   "",   "",   "",   "",   "PM"}}},
        {"D0", {{"CM", "CF", "DJ", "MG", "ML", "AO", "GQ", "GA", "GN", "ZA", "BF", "CG", "TG", "BJ", "MW"}}},
        {"D1", {{"NA", "LR", "GH", "MR", "ST", "CV", "SN", "GM", "BI", "SH", "BW", "KM", "TZ", "ET", "NG"}}},
        {"D2", {{"SL", "ZW", "MZ", "UG", "SZ", "KE", "SO", "NE", "TD", "GW", "CD", "CI", "",   "ZM", "ER"}}},
        {"D3", {{"",   "",   "EH", "",   "RW", "LS", "",   "SC", "",   "MU", "",   "SD", "",   "",   ""}}},
        {"D4", {{"",   "",   "",   "",   "",   "",   "",   "",   "",   "SS", "",   "",   "",   "",   ""}}},
        {"E0", {{"DE", "DZ", "AD", "IL", "IT", "BE", "RU", "PS", "AL", "AT", "HU", "MT", "DE", "",   "EG"}}},
        {"E1", {{"GR", "CY", "SM", "CH", "JO", "FI", "LU", "BG", "DK", "GI", "IQ", "GB", "LY", "RO", "FR"}}},
        {"E2", {{"MA", "CZ", "PL", "VA", "SK", "SY", "TN", "",   "LI", "IS", "MC", "LT", "RS", "ES", "NO"}}},
        {"E3", {{"ME", "IE", "TR", "",   "TJ", "",   "",   "NL", "LV", "LB", "AZ", "HR", "KZ", "SE", "BY"}}},
        {"E4", {{"MD", "EE", "MK", "",   "",   "UA", "XK", "PT", "SI", "AM", "UZ", "GE", "",   "TM", "BA"}}},
        {"E5", {{"",   "",   "KG", "",   "",   "",   "",   "",   "",   "",   "",   "",   "",   "",   ""}}},
        {"F0", {{"AU", "AU", "AU", "AU", "AU", "AU", "AU", "AU", "SA", "AF", "MM", "CN", "KP", "BH", "MY"}}},
        {"F1", {{"KI", "BT", "BD", "PK", "FJ", "OM", "NR", "IR", "NZ", "SB", "BN", "LK", "TW", "KR", "HK"}}},
        {"F2", {{"KW", "QA", "KH", "WS", "IN", "MO", "VN", "PH", "JP", "SG", "MV", "ID", "AE", "NP", "VU"}}},
        {"F3", {{"LA", "TH", "TO", "",   "",   "",   "",   "CN", "PG", "",   "YE", "",   "",   "FM", "MN"}}},
        {"F4", {{"",   "",   "",   "",   "",   "",   "",   "",   "CN", "",   "MH", "",   "",   "",   ""}}},
    };
    return kTable;
}

std::string eccForIso(const std::string& iso, const std::string& piHex);

/** Every ECC that could possibly go with this PI's country nibble, best guess first.
 *
 * ★★★ BECAUSE DERIVING FROM THE RECEIVER'S COUNTRY DOES NOT WORK WHEN THERE IS NO COUNTRY. The
 *     demo server has none configured, so eccForIso() returned nothing and the whole feature
 *     silently did nothing at all: "RadioDNS is not showing up any icons anymore" (Stuart,
 *     2026-08-14). A lookup that depends on a setting most owners will never fill in is a lookup
 *     that mostly will not happen.
 * ★★★ SO ASK RADIODNS INSTEAD OF ASKING THE CONFIG. A wrong GCC does not resolve — that is the
 *     whole point of a DNS-backed identity — so the candidates can simply be TRIED. The nibble
 *     narrows it to about ten, each answer is cached for a day (misses for an hour), and it costs
 *     nothing at all for the many stations that do transmit an ECC.
 * ★★ It also fixes the case the config approach could never handle: a station from ACROSS A
 *    BORDER, whose country is not the receiver's. The old derivation would refuse those by design.
 * ★ The receiver's own country still goes FIRST when it is known, so the common case is one
 *   lookup rather than ten.
 */
std::vector<std::string> eccCandidates(const std::string& piHex, const std::string& preferIso) {
    std::vector<std::string> out;
    const std::string first = eccForIso(preferIso, piHex);
    if (!first.empty()) out.push_back(first);
    if (piHex.empty()) return out;
    const char c = (char)std::toupper((unsigned char)piHex[0]);
    int nibble = -1;
    if (c >= '0' && c <= '9')      nibble = c - '0';
    else if (c >= 'A' && c <= 'F') nibble = 10 + (c - 'A');
    if (nibble < 1 || nibble > 15) return out;
    for (const auto& [ecc, row] : kEccTable()) {
        if (!row[nibble - 1] || !*row[nibble - 1]) continue;   // no country at this nibble
        if (std::find(out.begin(), out.end(), ecc) == out.end()) out.push_back(ecc);
    }
    return out;
}

std::string eccForIso(const std::string& iso, const std::string& piHex) {
    if (iso.size() != 2 || piHex.empty()) return {};
    // ★ The ECC country table, mirrored from src/services/rdsCountry.ts. Row = ECC, column = the
    //   PI's country nibble 1..F. Kept in the SAME order and shape as the TypeScript so the two
    //   can be diffed by eye; a divergence here shows up as a station whose logo works in the app
    //   and not in the browser, which is a miserable thing to chase from either end alone.
    const auto& kTable = kEccTable();

    const char c = (char)std::toupper((unsigned char)piHex[0]);
    int nibble = -1;
    if (c >= '0' && c <= '9')      nibble = c - '0';
    else if (c >= 'A' && c <= 'F') nibble = 10 + (c - 'A');
    if (nibble < 1 || nibble > 15) return {};

    std::string want = iso;
    for (auto& ch : want) ch = (char)std::toupper((unsigned char)ch);

    std::string found;
    for (const auto& [ecc, row] : kTable) {
        if (want != row[nibble - 1]) continue;
        if (!found.empty()) return {};      // two rows claim it — say nothing rather than pick
        found = ecc;
    }
    return found;
}

bool fetchIsBinarySafe() { return !g_fetch; }
/* ★ BYTES GO THROUGH A FILE, NOT THROUGH STDOUT. The text capture used for the JSON and XML
 *  answers stops at the first NUL — measured: a 15,493-byte JPEG stored with zero NUL bytes and
 *  no end marker, which the browser refused. curl writes the file; we read it back. */
std::string httpGetRaw(const std::string& url) {
    if (g_fetch) return {};
    if (url.find('\'') != std::string::npos) return {};
    char tmpl[] = "/tmp/vibe-logo-XXXXXX";
    const int fd = mkstemp(tmpl);
    if (fd < 0) return {};
    close(fd);
    /* ★★ NO SHELL, AND BOUNDED like httpGet (audit 2026-10-03). This URL comes from a broadcaster's SI.xml; it
     *  went through system() guarded only by refusing a single quote, followed any redirect to any scheme, and
     *  had no size limit — so an SI.xml publisher could stream gigabytes into /tmp and RAM. Now: argv (no
     *  shell), http/https only (redirects too), three hops, a 1 MB ceiling (a station logo is a few KB). */
    std::string ignored;
    const int rc = vibeproc::run({"curl", "-fsS", "--max-time", "15", "-L", "--max-redirs", "3",
                                  "--proto", "=http,https", "--proto-redir", "=http,https",
                                  "--max-filesize", "1048576", "-o", std::string(tmpl), url}, &ignored);
    std::string out;
    if (rc == 0) {
        if (FILE* f = fopen(tmpl, "rb")) { char buf[8192]; size_t r; while ((r = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, r); fclose(f); }
    }
    unlink(tmpl);
    return out;
}
void setFetcher(FetchFn fn) {
    // ★ No lock: set once at startup, before any lookup can run. Same contract as setDir.
    g_fetch = std::move(fn);
}

void setDir(const std::string& dir) {
    std::lock_guard<std::mutex> lk(g_mtx);
    if (!dir.empty()) g_dir = dir;
}

/** The shared half: cache, CNAME, SRV, SPI document, bearer match. FM and DAB differ only in
 *  the name they ask for and the bearer they look for. */
static std::string logoViaFqdn(const std::string& fqdn, const std::string& bearer,
                               std::string* nameOut = nullptr);

/** CNAME anchor → the SPI base URL. ★ _radiospi first (the modern name for this service), _radioepg as the older
 *  fallback — plenty of broadcasters still publish only the latter (Global: _radioepg → epg.musicradio.com:80).
 *  ★ The PORT decides the scheme: 443 is https, anything else plain http. Hardcoding either one fails half the
 *  broadcasters. */
static std::string spiBaseFromAnchor(const std::string& anchor) {
    std::string hostPort = resolveSrv("_radiospi._tcp." + anchor);
    if (hostPort.empty()) hostPort = resolveSrv("_radioepg._tcp." + anchor);
    if (hostPort.empty()) return {};
    const bool tls = hostPort.size() > 4 && hostPort.substr(hostPort.size() - 4) == ":443";
    return tls ? "https://" + hostPort.substr(0, hostPort.size() - 4) : "http://" + hostPort;
}

std::string logoForDab(const std::string& ecc, const std::string& eidHex, const std::string& sidHex, int scids,
                       std::string* nameOut) {
    if (ecc.size() < 2 || eidHex.size() != 4 || (sidHex.size() != 4 && sidHex.size() != 8) || scids < 0 || scids > 15) return {};
    const std::string sid = lower(sidHex), eid = lower(eidHex);
    // ★ The GCC is the SId's country nibble plus the ECC, exactly as for FM (see fqdnFor).
    const std::string gcc = std::string(1, sid[0]) + lower(ecc.substr(ecc.size() - 2));
    char sc[4]; std::snprintf(sc, sizeof sc, "%x", scids);
    const std::string fqdn = std::string(sc) + "." + sid + "." + eid + "." + gcc + ".dab.radiodns.org";
    return logoViaFqdn(fqdn, "dab:" + gcc + "." + eid + "." + sid + "." + std::string(sc), nameOut);
}

std::string logoFor(const std::string& piHex, const std::string& ecc, double freqHz, std::string* nameOut) {
    const std::string fqdn = fqdnFor(piHex, ecc, freqHz);
    if (fqdn.empty()) return {};
    const std::string pi = lower(piHex);
    const std::string gcc = std::string(1, pi[0]) + lower(ecc.substr(ecc.size() - 2));
    char f[16];
    std::snprintf(f, sizeof f, "%05d", (int)std::llround(freqHz / 10000.0));
    // fm:<gcc>.<pi>.<freq> — the same three fields, in the order the SPI uses.
    return logoViaFqdn(fqdn, "fm:" + gcc + "." + pi + "." + std::string(f), nameOut);
}

static std::string logoViaFqdn(const std::string& fqdn, const std::string& bearer,
                               std::string* nameOut) {
    const time_t now = time(nullptr);
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        auto it = g_cache.find(fqdn);
        if (it != g_cache.end()) {
            const time_t ttl = it->second.transient ? kTransientTtl : it->second.url.empty() ? kMissTtl : kHitTtl;
            if (now - it->second.at < ttl) {
                if (nameOut) *nameOut = it->second.name;
                return it->second.url;
            }
        }
    }

    std::string url, name;
    g_lastQueryTransient = false;
    const std::string anchor = resolveCname(fqdn);
    // ★ _radiospi first (the modern name for this service), _radioepg as the older fallback —
    //   plenty of broadcasters still publish only the latter.
    const std::string base = anchor.empty() ? std::string() : spiBaseFromAnchor(anchor);
    if (!base.empty()) {
        const std::string xml = httpGet(base + "/radiodns/spi/3.1/SI.xml", "");
        if (xml.empty()) g_lastQueryTransient = true;     // the broadcaster's server did not answer
        else url = logoFromSpi(xml, bearer, &name);
    }

    std::lock_guard<std::mutex> lk(g_mtx);
    // ★ BOUNDED (audit 2026-10-03): keyed on identifiers anyone can invent in a request, so it grew forever.
    //   Real receivers hear a few hundred stations; past 4096 the cache simply starts again.
    if (g_cache.size() >= 4096) g_cache.clear();
    g_cache[fqdn] = Entry{ url, name, now, url.empty() && g_lastQueryTransient };
    if (nameOut) *nameOut = name;
    return url;
}

/**
 * The logo for an FM service, deriving the ECC when the station does not transmit one.
 *
 * ★★★ THIS IS THE ENTRY POINT THE SERVER SHOULD USE. Deriving from the receiver's configured
 *     COUNTRY was the first attempt and it failed in the field for the most ordinary reason
 *     possible: the demo server has no country configured, so nothing could be derived and the
 *     feature silently did nothing at all. A lookup that depends on a setting most owners will
 *     never fill in is a lookup that mostly will not happen.
 * ★★ RadioDNS is the authority, so ASK IT. A wrong GCC does not resolve; the nibble narrows the
 *    field to about ten; every answer, hit or miss, is cached. The receiver's country still goes
 *    first when it is known, so the common case is one lookup rather than ten — and a station from
 *    across a BORDER now works too, which the country-derived version refused by design.
 */
std::string logoForAuto(const std::string& piHex, const std::string& ecc, double freqHz,
                        const std::string& preferIso, std::string* nameOut) {
    const bool haveEcc = ecc.size() >= 2 && ecc != "00" && ecc != "0";
    if (haveEcc) return logoFor(piHex, ecc, freqHz, nameOut);
    for (const auto& cand : eccCandidates(piHex, preferIso)) {
        const std::string url = logoFor(piHex, cand, freqHz, nameOut);
        if (!url.empty()) return url;
    }
    return {};
}


void clearCache() {
    std::lock_guard<std::mutex> lk(g_mtx);
    g_cache.clear();
}

std::string fmFqdn(const std::string& piHex, const std::string& ecc, double freqHz) { return fqdnFor(piHex, ecc, freqHz); }
std::string cnameOf(const std::string& fqdn) { g_lastQueryTransient = false; return resolveCname(fqdn); }
std::string srvOf(const std::string& name) { g_lastQueryTransient = false; return resolveSrv(name); }
bool lastQueryTransient() { return g_lastQueryTransient; }

std::string spiBaseOf(const std::string& fqdn, bool& transient) {
    g_lastQueryTransient = false;
    const std::string anchor = resolveCname(fqdn);
    const std::string base = anchor.empty() ? std::string() : spiBaseFromAnchor(anchor);
    transient = base.empty() && g_lastQueryTransient;
    return base;
}

int httpGetStatus(const std::string& url, size_t maxBytes, std::string& body) {
    body.clear();
    if (g_fetch) {   // ★ the injected transport says only "a body" or "nothing"
        std::string b = g_fetch(url, "");
        if (b.empty()) return 0;
        if (b.size() > maxBytes) return 413;
        body = std::move(b);
        return 200;
    }
    /* ★ Not -f: a 404 must be told from "no answer" (a station with no PI file is a one-hour miss; a dead network is a
     *  1-minute back-off). The status rides on the last line (-w). --max-filesize refuses a large document unread when the
     *  server says its size; the size is checked again below for one that does not. */
    std::vector<std::string> argv{"curl", "-sS", "--max-time", "12", "-L", "--max-redirs", "3", "--proto", "=http,https",
                                  "--max-filesize", std::to_string(maxBytes), "-w", "\n%{http_code}", url};
    std::string out;
    const int rc = vibeproc::run(argv, &out);
    if (rc == 63) return 413;                        // CURLE_FILESIZE_EXCEEDED
    const size_t nl = out.rfind('\n');
    if (nl == std::string::npos) return 0;
    const int status = std::atoi(out.c_str() + nl + 1);
    if (rc != 0 || status <= 0) return 0;
    out.resize(nl);
    if (out.size() > maxBytes) return 413;
    if (status >= 200 && status < 300) body = std::move(out);
    return status;
}
}  // namespace vsradiodns
