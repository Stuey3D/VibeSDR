#pragma once
#include <functional>
#include <string>
#include <vector>

/**
 * RadioDNS — the broadcaster's OWN station logo, found from what the transmitter tells us.
 *
 * ★★★ WHY THIS EXISTS. Every other logo source guesses from the station's NAME, and the name is
 *     the one thing RDS is bad at: the PS field is eight characters, so "BBC Radio 2" arrives as
 *     "BBC R2" and no database matches it. RadioDNS goes the other way — it looks the station up
 *     by the PI CODE, ECC and frequency, which is exactly what a receiver already knows and what
 *     uniquely identifies a service. The answer comes from the broadcaster, so it is their real
 *     artwork rather than a user-submitted favicon that may be a dead link.
 *     ★ Free, no patents, no licence, no account (radiodns.org) — which is what makes it usable
 *       here at all, unlike the commercial PI databases.
 *
 * ★★ AND IT HAS TO LIVE IN THE SERVER, not the web client. Two things stop a browser doing it:
 *    a page cannot make a raw DNS CNAME query, and the broadcaster's SPI host sends no CORS
 *    headers so the XML cannot be fetched cross-origin either. The daemon has neither problem —
 *    and doing it here fixes it once for EVERY client (browser, phone, watch) instead of three
 *    implementations of the same guessing game.
 *
 * The lookup, per the RadioDNS specification:
 *   1. Build   <freq>.<pi>.<gcc>.fm.radiodns.org
 *      freq = 5 digits in 100 kHz units ("08810" for 88.1 MHz), pi = 4 lowercase hex,
 *      gcc  = the PI's country nibble followed by the ECC ("c" + "e1" = "ce1").
 *   2. Resolve its CNAME — that is the broadcaster's own service host.
 *   3. Fetch  http://<host>/radiodns/spi/3.1/SI.xml  and take the logo from the service entry.
 */
namespace vsradiodns {

/** Look up the logo for one FM service.
 *  @param piHex  the RDS PI as four hex digits ("C202"); case-insensitive.
 *  @param ecc    the Extended Country Code as hex ("E1"); may be empty, in which case the lookup
 *                cannot be made — the country is part of the identity, not decoration.
 *  @param freqHz the tuned frequency in Hz.
 *  @return an https URL, or empty when the station publishes nothing (which is the common case —
 *          most stations are not in RadioDNS, and that must degrade quietly to the name search).
 *  ★ Cached in memory per service, including NEGATIVE results: a station that is not in RadioDNS
 *    must not cost a DNS query and an HTTP fetch every time somebody tunes past it. */
/** ★★★ `nameOut`, when given, also returns the BROADCASTER'S OWN STATION NAME from the same SI.xml
 *  <service> block — mediumName, else shortName, else longName. It costs NOTHING: the document is
 *  already fetched and already cached for the logo, and the name was previously parsed past and
 *  discarded. It is authoritative and PI-keyed, so it beats reassembling a rotating PS.
 *  ★ Optional so every existing caller keeps compiling and keeps its current behaviour. */
std::string logoFor(const std::string& piHex, const std::string& ecc, double freqHz,
                    std::string* nameOut = nullptr);
/** ★ The same lookup for a DAB service: <scids>.<sid>.<eid>.<gcc>.dab.radiodns.org, bearer
 *  dab:<gcc>.<eid>.<sid>.<scids> (RadioDNS TS 103 270). This is how a DAB radio gets its logos
 *  when the multiplex carries no slideshow — and neither multiplex here does (2026-09-07). */
std::string logoForDab(const std::string& ecc, const std::string& eidHex, const std::string& sidHex, int scids,
                       std::string* nameOut = nullptr);

/**
 * The ECC a station's country and PI nibble imply — for the stations that never send one.
 *
 * ★★★ MOST STATIONS DO NOT TRANSMIT AN ECC, AND WITHOUT IT THIS WHOLE FEATURE NEVER FIRES. It
 *     rides in RDS group 1A, which many encoders simply never send: BBC Radio 1 broadcasts 1A
 *     (11% of its groups) and gets its real artwork, while Heart on the same receiver sends only
 *     0A and 2A, so `ecc` was empty, the FQDN could not be built, and the page fell back to a
 *     generic favicon from the name database. Two stations, one receiver, and the only difference
 *     was whether the transmitter volunteered its country (Stuart, 2026-08-14, with both panels
 *     side by side).
 * ★★ A LOOKUP, NOT A GUESS. Given a country and the PI's country nibble, the ECC is whichever
 *    table row puts that country at that nibble — one answer or none. Pass the RECEIVER's own
 *    country: if the station's nibble does not correspond to it, this returns empty rather than
 *    inventing one, which is the same safety the app relies on. A wrong GCC resolves to no
 *    station anyway, which is indistinguishable from "not in RadioDNS".
 * ★ Ambiguity (one country at the same nibble in two rows) returns empty on purpose.
 *
 * @param iso   two-letter country, e.g. "GB"
 * @param piHex the PI as hex; only its first nibble is used
 */
std::string eccForIso(const std::string& iso, const std::string& piHex);

/** Every ECC that could go with this PI's country nibble, the receiver's own country first.
 *  Exposed so it can be tested WITHOUT a country — the case that shipped broken. */
std::vector<std::string> eccCandidates(const std::string& piHex, const std::string& preferIso);

/** The logo for a service, working the ECC out when the station transmits none — which is most of
 *  them. Prefer this over logoFor(): deriving from the receiver's configured country fails
 *  whenever that country is unset, which on the demo server meant the whole feature did nothing.
 *  @param preferIso the receiver's own country, tried first; may be empty.
 *  @param nameOut  if given, also receives the broadcaster's own station name — see logoFor(). */
std::string logoForAuto(const std::string& piHex, const std::string& ecc, double freqHz,
                        const std::string& preferIso, std::string* nameOut = nullptr);

/** ★★ Empty the lookup cache. Answers are remembered — hits for a day, misses for an hour — so a
 *  WRONG logo is remembered exactly as confidently as a right one, and there is otherwise no way
 *  for the owner to say "that is not the station". Exposed for the admin page's Clear button. */
void clearCache();

/** Where the cache lives, for the same reason the other data directories are settable. */
void setDir(const std::string& dir);

/**
 * ★★★ HOW THIS FETCHES, so the lookup can run somewhere curl does not exist.
 *
 *  Every network call here went through one popen()+curl helper — right for the daemon, which has
 *  no TLS stack of its own, and IMPOSSIBLE on Android, which has no curl. So RadioDNS was compiled
 *  into the daemon only, nothing on a phone ever registered a station-logo handler, and
 *  /vibeserver/stationlogo answered {} for ever: logos still appeared, but from the NAME ladder,
 *  which is the guessing game RadioDNS exists to replace (Stuart, 2026-08-22: "RadioDNS hasnt been
 *  working on android again").
 *
 * ★★ THE LOGIC MUST NOT BE COPIED TO FIX THAT. The ECC-candidate work — trying each plausible
 *    country for the stations that never transmit one — is the part that took the effort and the
 *    part that would silently drift if there were two of it. So the TRANSPORT is injected and
 *    everything else stays exactly where it is, once.
 *
 * ★ Unset = the curl path, unchanged, so the daemon behaves identically to before.
 *  @param accept  a value for the Accept header, or empty. DoH needs application/dns-json.
 *  @return the response body, or empty on any failure. Must be SYNCHRONOUS: the lookup already
 *          runs off the DSP thread and is cached, hits for a day and misses for an hour.
 */
using FetchFn = std::function<std::string(const std::string& url, const std::string& accept)>;
void setFetcher(FetchFn fn);
/** ★ A raw GET for BYTES (a logo file). Only where the transport is binary-safe — curl is, the
 *  Android string hook is not; ask first. */
bool fetchIsBinarySafe();
std::string httpGetRaw(const std::string& url);

/** ★★ THE BUILDING BLOCKS, for RadioVIS (radiovis.cpp, 12-08): its broker is found from the SAME CNAME as the logo's SPI
 *  host, under a different SRV name (_radiovis._tcp). Exposed rather than copied — the FQDN rule (10 kHz units, the GCC
 *  is nibble + ECC) is the part that was got wrong once already.
 *  fmFqdn: <freq>.<pi>.<gcc>.fm.radiodns.org, empty when a part is missing.
 *  cnameOf / srvOf: DoH lookups, uncached ("host:port" for srvOf), empty on none or failure.
 *  lastQueryTransient: the last lookup ON THIS THREAD failed for want of an answer, not because there is none. */
std::string fmFqdn(const std::string& piHex, const std::string& ecc, double freqHz);
std::string cnameOf(const std::string& fqdn);
std::string srvOf(const std::string& name);
bool lastQueryTransient();

/** ★★ 12-14 THE SPI HOST for a RadioDNS name, for the programme SCHEDULE (radiospi.h): CNAME → SRV _radiospi._tcp, else
 *  _radioepg._tcp (the same order as the logo's SI.xml) → "http://host:port", or "https://host" for port 443. Uncached
 *  (the schedule cache is the caller's). "" with `transient` = the network did not answer. */
std::string spiBaseOf(const std::string& fqdn, bool& transient);
/** ★★ 12-14 A GET that says what happened: the HTTP status (0 = no answer at all; 413 = the body was over `maxBytes`,
 *  refused), the body in `body` only for a 2xx. Through the same transport as everything here (curl via vibeproc, no
 *  shell; or the injected fetcher, which can only say 200 / 0). Redirects followed, http/https only, 12 s. */
int httpGetStatus(const std::string& url, size_t maxBytes, std::string& body);

}  // namespace vsradiodns
