// vibe_spot_report.h — V12 beta90: THIS SERVER'S DIGITAL SPOTS TO PSK REPORTER (and its WSPR spots to WSPRnet), and the
// server's own RANKING read back from the directory (docs/v12/PSK-REPORTER.md).
//
// ★★★ WRITTEN FROM THE PUBLISHED INTERFACES, OUR OWN CODE:
//   · PSK Reporter: the developer page https://pskreporter.info/pskdev.html (read 2026-11-21) — IPFIX (RFC 5101 / 7011)
//     over UDP to report.pskreporter.info:4739. The header, the template sets, the variable-length strings, the 4-byte
//     padding and the enterprise number 30351 are as that page lays them out; test-spot-report checks our encoder
//     byte for byte against the page's own complete example datagram.
//   · WSPRnet: the upload form on wsprnet.org/olddb and its published "How can I automate this?" note
//     (wsprnet.org/automate.txt): an HTTP POST of a file element "allmept" with "call" and "grid", to
//     http://wsprnet.org/meptspots.php. No account. The lines are the ALL_MEPT / ALL_WSPR text format.
//
// ★★★ THE PAGE'S RULES ARE THE DESIGN:
//   · "each callsign should be reported no more than once per five minute period. Ideally … only once per hour if it has
//     not 'changed' … A change might be a move to a different band" → one record per callsign per batch, batches at least
//     five minutes apart — so never more than once in five minutes. ★★ V12 beta91 (Stuart 2026-11-22: "5 minute rule
//     otherwise we cannot compete with numbers"): a station still heard is reported again in the NEXT batch (the page's
//     limit), not only after an hour (its "ideally") — the hourly rule sent ~770 an hour from four bands where a
//     five-minute skimmer sent ~19,000 from eleven, and PSK Reporter's rankings count reports.
//   · "no more than one [datagram] every five minutes (unless the packet becomes full)" and "Timed sends … must not be
//     synchronized to the system clock … based on when the program started" → a batch every 5 minutes from when the
//     reporter started, plus a random 0–60 s, never on the clock's minute; a full datagram splits into several.
//   · "The record format descriptors … in the first three datagrams … and then once per hour" → as written.
//   · "the same UDP source port number should be used" → one socket for the reporter's life.
//   · "informationSource … must be set to the value 1 ('automatically extracted')" → 1.
//   · "The receiver information record should appear in each datagram" → it does.
//
// ★★★ NEVER ANYTHING ABOUT LISTENERS. A record names the station HEARD (callsign, its own locator if it sent one, mode,
//     frequency, SNR, slot time) and the receiver (the owner's callsign, the server's grid, the software, the antenna).
//     Who was listening, from where, or whether anyone was, is never in a datagram — the spots come from the decoders.
//
// ★ Header-only, no dependencies beyond POSIX sockets: the Android app's server, the Linux/Mac daemon and the tests
//   compile it as it is. HTTPS (the ranking) goes through a fetcher the host sets (curl on the daemon, VibeHttp on Android).
#pragma once

#include "vibe_thread.h"   // ★ 12-18 thread ranks
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <unistd.h>
#include <dirent.h>

#include "decoders/cw_send_gate.h"   // ★★★ 12-21 the CW / RTTY send gate, drained on the reporter's tick
#include "vibe_callsign_entity.h"   // ★ beta92 the false-decode filter (docs/v12/DIGI-MAP-FILTER.md)

namespace vibe {
namespace spotreport {

// ══ IPFIX, AS pskdev.html LAYS IT OUT ═════════════════════════════════════════════════════════════════════════════
constexpr uint32_t kPen = 30351;              ///< PSK Reporter's enterprise number ("registered to me", the page)
constexpr uint16_t kVar = 0xFFFF;             ///< variable length: a length byte, then the bytes
// The page's attribute ids (enterprise-specific unless noted).
enum : uint16_t {
    F_SENDER_CALL = 1, F_RECEIVER_CALL = 2, F_SENDER_LOC = 3, F_RECEIVER_LOC = 4, F_FREQ = 5, F_SNR = 6, F_IMD = 7,
    F_SOFTWARE = 8, F_ANTENNA = 9, F_MODE = 10, F_INFO_SOURCE = 11,
    F_FLOW_START = 150,                       ///< IANA flowStartSeconds — NOT enterprise-specific
};
struct Field { uint16_t id; uint16_t len; bool ent; };
/** A record format descriptor. `options`: the receiver's — an options template set (set id 3, one scope field). */
struct Template { uint16_t id = 0; bool options = false; std::vector<Field> fields; };

/** ★ Our template ids. "arbitrary two byte values in the range 256 to 65535 … advisable to have distinct values for
 *  different record format descriptors" — not the page's example 0x9992 / 0x9993, so a machine running another program
 *  with those never has its descriptors confused with ours. */
constexpr uint16_t kRxTemplateId = 0x5652;    // "VR"
constexpr uint16_t kTxTemplateId = 0x5653;    // "VS"

/** The receiver record: receiverCallsign, receiverLocator, decoderSoftware, antennaInformation (the page's second). */
inline Template receiverTemplate(uint16_t id = kRxTemplateId, bool antenna = true) {
    Template t; t.id = id; t.options = true;
    t.fields = { {F_RECEIVER_CALL, kVar, true}, {F_RECEIVER_LOC, kVar, true}, {F_SOFTWARE, kVar, true} };
    if (antenna) t.fields.push_back({F_ANTENNA, kVar, true});
    return t;
}
/** ★ The sender record: senderCallsign, frequency (4 bytes), sNR (1 byte), mode, informationSource (1 byte),
 *  senderLocator, flowStartSeconds. The page's fourth descriptor without iMD: the page's field definitions and layout,
 *  and the starred (optional) fields left out where we have no measurement — we never send an IMD we did not measure.
 *  (IPFIX is self-describing; the page invites a descriptor that fits the software. docs/v12/PSK-REPORTER.md.) */
inline Template senderTemplate(uint16_t id = kTxTemplateId) {
    Template t; t.id = id;
    t.fields = { {F_SENDER_CALL, kVar, true}, {F_FREQ, 4, true}, {F_SNR, 1, true}, {F_MODE, kVar, true},
                 {F_INFO_SOURCE, 1, true}, {F_SENDER_LOC, kVar, true}, {F_FLOW_START, 4, false} };
    return t;
}

struct Receiver { std::string call, locator, software, antenna; };
/** One reception record. */
struct Report {
    std::string call, locator, mode;
    uint64_t hz = 0;
    int snr = 0;
    uint32_t t = 0;                 ///< flowStartSeconds: when the transmission was heard (its slot's start)
    uint8_t infoSource = 1;         ///< 1 = automatically extracted (the page: "really must be" 1)
};

inline void put8(std::vector<uint8_t>& o, uint32_t v) { o.push_back(uint8_t(v)); }
inline void put16(std::vector<uint8_t>& o, uint32_t v) { o.push_back(uint8_t(v >> 8)); o.push_back(uint8_t(v)); }
inline void put32(std::vector<uint8_t>& o, uint32_t v) { put16(o, v >> 16); put16(o, v & 0xFFFF); }
inline void set16(std::vector<uint8_t>& o, size_t at, uint32_t v) { o[at] = uint8_t(v >> 8); o[at + 1] = uint8_t(v); }
inline void pad4(std::vector<uint8_t>& o, size_t from) { while ((o.size() - from) % 4) o.push_back(0); }
/** "fields of byte length code followed by UTF-8 … limited to a length code of no more than 254 bytes". */
inline void putStr(std::vector<uint8_t>& o, const std::string& s) {
    const size_t n = std::min<size_t>(s.size(), 254);
    o.push_back(uint8_t(n));
    o.insert(o.end(), s.begin(), s.begin() + (long)n);
}
inline void putUint(std::vector<uint8_t>& o, uint64_t v, uint16_t len) {
    for (int i = len - 1; i >= 0; --i) o.push_back(uint8_t(v >> (8 * i)));
}

/** A template set: "00 02" (or "00 03" with one scope field for the receiver's), its length, the template id, the field
 *  count, then each field — an enterprise field's id has the top bit set and is followed by the enterprise number. */
inline void putTemplateSet(std::vector<uint8_t>& o, const Template& t) {
    const size_t at = o.size();
    put16(o, t.options ? 3 : 2); put16(o, 0);
    put16(o, t.id); put16(o, (uint32_t)t.fields.size());
    if (t.options) put16(o, 1);
    for (const auto& f : t.fields) {
        put16(o, f.ent ? (0x8000u | f.id) : f.id); put16(o, f.len);
        if (f.ent) put32(o, kPen);
    }
    pad4(o, at);
    set16(o, at + 2, (uint32_t)(o.size() - at));
}
inline void putField(std::vector<uint8_t>& o, const Field& f, const Receiver* rx, const Report* r) {
    auto str = [&](const std::string& s) { putStr(o, s); };
    switch (f.id) {
        case F_RECEIVER_CALL: str(rx ? rx->call : ""); return;
        case F_RECEIVER_LOC:  str(rx ? rx->locator : ""); return;
        case F_SOFTWARE:      str(rx ? rx->software : ""); return;
        case F_ANTENNA:       str(rx ? rx->antenna : ""); return;
        case F_SENDER_CALL:   str(r ? r->call : ""); return;
        case F_SENDER_LOC:    str(r ? r->locator : ""); return;
        case F_MODE:          str(r ? r->mode : ""); return;
        case F_FREQ:          putUint(o, r ? r->hz : 0, f.len); return;
        case F_SNR:           putUint(o, r ? (uint64_t)(uint8_t)(int8_t)std::max(-128, std::min(127, r->snr)) : 0, f.len); return;
        case F_IMD:           putUint(o, 0, f.len); return;
        case F_INFO_SOURCE:   putUint(o, r ? r->infoSource : 1, f.len); return;
        case F_FLOW_START:    putUint(o, r ? r->t : 0, f.len); return;
        default:              if (f.len == kVar) str(""); else putUint(o, 0, f.len); return;
    }
}
inline size_t recordBytes(const Template& t, const Report& r) {
    std::vector<uint8_t> tmp; for (const auto& f : t.fields) putField(tmp, f, nullptr, &r); return tmp.size();
}

/** ONE datagram: the 16-byte header ("00 0A ll ll tt tt tt tt ss ss ss ss ii ii ii ii"), the two descriptors when
 *  `templates`, the receiver record block, then the sender records block. `seq` is the header's sequence number. */
inline std::vector<uint8_t> encodeDatagram(const Template& rxT, const Receiver& rx, const Template& txT,
                                           const std::vector<Report>& reports, uint32_t exportTime, uint32_t seq,
                                           uint32_t domain, bool templates) {
    std::vector<uint8_t> o;
    put16(o, 10); put16(o, 0); put32(o, exportTime); put32(o, seq); put32(o, domain);
    if (templates) { putTemplateSet(o, rxT); putTemplateSet(o, txT); }
    { const size_t at = o.size(); put16(o, rxT.id); put16(o, 0);
      for (const auto& f : rxT.fields) putField(o, f, &rx, nullptr);
      pad4(o, at); set16(o, at + 2, (uint32_t)(o.size() - at)); }
    if (!reports.empty()) {
        const size_t at = o.size(); put16(o, txT.id); put16(o, 0);
        for (const auto& r : reports) for (const auto& f : txT.fields) putField(o, f, nullptr, &r);
        pad4(o, at); set16(o, at + 2, (uint32_t)(o.size() - at));
    }
    set16(o, 2, (uint32_t)o.size());
    return o;
}

/** A batch → datagrams of at most `maxBytes` each (the records split across them, each carrying the receiver record).
 *  `seq` is advanced by the DATA RECORDS sent (RFC 7011: "all IPFIX Data Records sent … prior to … this Message"; the
 *  page: "the count of reports and not the count of packets"). `templatesLeft`: how many of the datagrams from here
 *  carry the descriptors (the first three ever, then one an hour — the caller decides). */
inline std::vector<std::vector<uint8_t>> buildDatagrams(const Receiver& rx, const std::vector<Report>& reports, uint32_t exportTime,
                                                        uint32_t& seq, uint32_t domain, int& templatesLeft, size_t maxBytes = 1400) {
    const Template rxT = receiverTemplate(), txT = senderTemplate();
    std::vector<std::vector<uint8_t>> out;
    size_t i = 0;
    do {
        const bool tpl = templatesLeft > 0;
        std::vector<Report> part;
        // the fixed part's size, then records while they fit
        size_t used = encodeDatagram(rxT, rx, txT, {}, exportTime, seq, domain, tpl).size() + 4 + 3;
        while (i < reports.size()) {
            const size_t b = recordBytes(txT, reports[i]);
            if (!part.empty() && used + b > maxBytes) break;
            part.push_back(reports[i++]); used += b;
        }
        out.push_back(encodeDatagram(rxT, rx, txT, part, exportTime, seq, domain, tpl));
        seq += (uint32_t)part.size() + 1;   // the receiver record is a data record too
        if (tpl) --templatesLeft;
    } while (i < reports.size());
    return out;
}

// ══ WHAT IS SENT, AND WHAT IS NOT ═════════════════════════════════════════════════════════════════════════════════
/** "One of the ADIF values for MODE or SUBMODE" (the page). Our decoders' names → ADIF; "" = never sent. CW is ADIF "CW".
 *  ★★ b100 FT2 AND JTTY ARE SENT (Stuart 11-29: "yes can do"). They were held back because ADIF has no name for them yet
 *  ("a made-up mode would be stored as junk"), but PSK Reporter stores and shows both: its own "Modes over last 2 hours"
 *  table lists FT2 and JTTY reports from other software (WSJT-X 3.2's JTTY, Decodium's FT2), under exactly these names.
 *  The page says "should be" an ADIF value and gives no list; these are the names that service already uses. */
inline std::string adifMode(const std::string& m) {
    std::string u; for (char c : m) u += (char)std::toupper((unsigned char)c);
    /* ★★★ 12-11 CW IS NOT SENT (Stuart 01:12: "leave it in for the viewers to see the messages but disable the PSKR").
     *  PSK Reporter (Vijay, via MadPsy) flagged b103 for "reports the same signals, heard by nobody else, again and again";
     *  the CW skimmer's truncated calls (SQ3M beside SQ3MZU, SP2H beside SP2HEA) were learnt as known and repeated. CW
     *  spots still show to listeners; none go to PSK Reporter until the skimmer is proven clean. (beta90 sent them.) */
    if (u == "CW") return "";
    if (u == "RTTY") return "";   // ★★★ 12-11 not sent: no error correction (MadPsy: "it'll be CW/RTTY"); beta90 sent them
    // ★ V12 beta90: the PSK skimmer names its spots BPSK31 / BPSK63 (decoders/psk_skimmer.h) — PSK Reporter's PSK31 / PSK63
    if (u == "BPSK31") return "";
    if (u == "BPSK63") return "";
    // ★ V12 beta91: PSK125 and QPSK31 / QPSK63 — ADIF submodes of PSK, the names PSK Reporter files them under
    if (u == "BPSK125" || u == "PSK125") return "";   // ★★★ 12-11 BPSK has no error correction: not sent
    if (u == "QPSK31" || u == "QPSK63") return u;      // QPSK carries a convolutional code
    if (u == "PSK31" || u == "PSK63") return "";   // ★★★ 12-11 plain PSK31/63 (the wide-PSK spots' names) is BPSK: no FEC
    if (u == "FT8" || u == "FT4" || u == "JS8" || u == "WSPR" || u == "MSK144"
        || u == "FST4" || u == "FST4W" || u == "JT65" || u == "JT9") return u;
    if (u == "JTTY") return "";   // ★★★ 12-11 not sent (MadPsy: "I wouldn't spend time on CW reporting, or RTTY, or JTTY")
    if (u == "FT2") return u;   // ★★ b100 the names PSK Reporter already files them under (see above)
    if (u.rfind("Q65", 0) == 0) return "Q65";
    if (u.rfind("FST4W", 0) == 0) return "FST4W";
    if (u.rfind("FST4", 0) == 0) return "FST4";
    return "";
}
/** A callsign as the ITU shapes them, loosely: 3–15 of A–Z 0–9 /, at least one letter and one digit, not all digits
 *  around the slash. Spots are off the air: anything else is not a callsign and is not reported. */
inline bool plausibleCall(const std::string& c) {
    if (c.size() < 3 || c.size() > 15) return false;
    bool letter = false, digit = false;
    for (char ch : c) {
        if (ch >= 'A' && ch <= 'Z') letter = true;
        else if (ch >= '0' && ch <= '9') digit = true;
        else if (ch != '/') return false;
    }
    if (c.front() == '/' || c.back() == '/' || c.find("//") != std::string::npos) return false;
    return letter && digit;
}
/** A 4- or 6-character Maidenhead locator (AA00 / AA00aa, any case), or "". */
inline std::string cleanGrid(const std::string& g) {
    if (g.size() != 4 && g.size() != 6) return "";
    auto up = [](char c) { return (char)std::toupper((unsigned char)c); };
    auto lo = [](char c) { return (char)std::tolower((unsigned char)c); };
    std::string o;
    const char a = up(g[0]), b = up(g[1]);
    if (a < 'A' || a > 'R' || b < 'A' || b > 'R' || !std::isdigit((unsigned char)g[2]) || !std::isdigit((unsigned char)g[3])) return "";
    o += a; o += b; o += g[2]; o += g[3];
    if (g.size() == 6) {
        const char c = lo(g[4]), d = lo(g[5]);
        if (c < 'a' || c > 'x' || d < 'a' || d > 'x') return "";
        o += c; o += d;
    }
    if (o == "RR73") return "";
    return o;
}
/** Maidenhead to 6 characters from a position ("" off the globe). */
inline std::string gridOf(double lat, double lon) {
    if (!(lat >= -90 && lat <= 90 && lon >= -180 && lon <= 180)) return "";
    double x = std::min(359.9999, lon + 180), y = std::min(179.9999, lat + 90);
    std::string g;
    g += char('A' + int(x / 20)); g += char('A' + int(y / 10));
    g += char('0' + int(std::fmod(x, 20) / 2)); g += char('0' + int(std::fmod(y, 10)));
    g += char('a' + int(std::fmod(x, 2) * 12)); g += char('a' + int(std::fmod(y, 1) * 24));
    return g;
}
/** The amateur band name a frequency is in ("40m"), for the once-an-hour rule and the ranks; "" outside them. */
inline const char* bandOf(double hz) {
    struct B { double lo, hi; const char* n; };
    static const B b[] = {
        {135.7e3, 137.8e3, "2200m"}, {472e3, 479e3, "630m"}, {1.8e6, 2.0e6, "160m"}, {3.5e6, 4.0e6, "80m"},
        {5.25e6, 5.45e6, "60m"}, {7.0e6, 7.3e6, "40m"}, {10.1e6, 10.15e6, "30m"}, {14.0e6, 14.35e6, "20m"},
        {18.068e6, 18.168e6, "17m"}, {21.0e6, 21.45e6, "15m"}, {24.89e6, 24.99e6, "12m"}, {28.0e6, 29.7e6, "10m"},
        {50e6, 54e6, "6m"}, {70e6, 71e6, "4m"}, {144e6, 148e6, "2m"}, {420e6, 450e6, "70cm"}, {1240e6, 1300e6, "23cm"},
    };
    for (const auto& x : b) if (hz >= x.lo && hz <= x.hi) return x.n;
    return "";
}
/** ★★ 12-10 a band's place low → high frequency in bandOf's table (-1 = not a band name). */
inline int bandIndex(const std::string& name) {
    static const char* const n[] = { "2200m", "630m", "160m", "80m", "60m", "40m", "30m", "20m", "17m", "15m", "12m", "10m",
                                     "6m", "4m", "2m", "70cm", "23cm" };
    for (int i = 0; i < (int)(sizeof n / sizeof n[0]); ++i) if (name == n[i]) return i;
    return -1;
}
/** ★★ 12-10 a BACKGROUND DECODING decoder (vibe_bgdecode_config.h id) whose spots go to PSK Reporter: the FT8/FT4 spotter, the
 *  band skimmer (FT8, FT4, WSPR, JS8, PSK… — every mode with an ADIF name) and the CW / PSK / RTTY skimmers. */
inline bool bgDecoderReports(const std::string& dec) {
    return dec == "ft8" || dec == "spots-band" || dec.rfind("cw-skim-", 0) == 0 || dec.rfind("psk-skim-", 0) == 0 || dec.rfind("rtty-skim-", 0) == 0;
}
/** The RECEIVER's name, as the owner typed it: letters (case kept), digits, '/' and '-', ≤ 20. ★★ Not a callsign check —
 *  that is plausibleCall, for the stations HEARD. PSK Reporter lists monitors by any name (its own top lists carry
 *  "WESSEX", "CMWEBSDR", "PI4NOS/LPK"), and Stuart reports as "Stuey3D-VibeSDR" beside "stuey3d" from his UberSDR
 *  (2026-11-21) — this used to upper-case it and strip the '-' silently ("STUEY3DVIBESDR"). */
constexpr size_t kMaxReceiverName = 20;
/** ★★★ beta96 a receiver name the uploader will send under (the Setup page's pskrWhy rule): 3–20 of A–Z a–z 0–9 / -, with a
 *  letter. Anything else — empty, "X", "123" — sends nothing. */
inline bool receiverNameOk(const std::string& n) {
    if (n.size() < 3 || n.size() > kMaxReceiverName) return false;
    bool letter = false;
    for (char c : n) {
        const unsigned char u = (unsigned char)c;
        if (std::isalpha(u)) letter = true;
        else if (!(std::isdigit(u) || c == '/' || c == '-')) return false;
    }
    return letter;
}
/** A HEARD station's call, before plausibleCall judges it: upper case, A–Z 0–9 / only, ≤ 15 (the strict rule stays for
 *  what came off the air — only the receiver's own name is free text, cleanCall). */
inline std::string cleanHeardCall(const std::string& s) {
    std::string o;
    for (char c : s) { const char u = (char)std::toupper((unsigned char)c); if (((u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '/') && o.size() < 15) o += u; }
    return o;
}
inline std::string cleanCall(const std::string& s) {
    std::string o;
    for (char c : s) {
        const unsigned char u = (unsigned char)c;
        if ((std::isalnum(u) || c == '/' || c == '-') && o.size() < kMaxReceiverName) o += c;
    }
    return o;
}
/** Free text for a datagram field (the antenna, the software): printable ASCII, ≤ 64. */
inline std::string cleanText(const std::string& s, size_t cap = 64) {
    std::string o;
    for (char c : s) { const unsigned char u = (unsigned char)c; if (u >= 0x20 && u < 0x7F && o.size() < cap) o += c; }
    while (!o.empty() && o.back() == ' ') o.pop_back();
    size_t a = 0; while (a < o.size() && o[a] == ' ') ++a;
    return o.substr(a);
}

/** A spot as the decoders hand it over (vibe_decoder_host.h emitSpot). */
struct Spot {
    std::string mode, call, grid;
    int snr = 0;
    double rfHz = 0;
    double slotUtc = 0;             ///< s; 0 = now
    float dt = 0, drift = 0;
    int dbm = -1000;                ///< WSPR: the power the station sent (dBm); -1000 = not WSPR / unknown
};

/** ★ One WSPR spot as a line of an ALL_MEPT / ALL_WSPR file — the format WSPRnet's upload reads:
 *  "YYMMDD HHMM sync snr dt freqMHz call grid dBm drift" (QRP Labs AN002 shows the same columns). `sync` is our fine
 *  sync score scaled to 0–10 — the column the old WSPR program wrote as its quality figure. */
inline std::string wsprLine(const Spot& s, int sync10) {
    std::time_t t = (std::time_t)(s.slotUtc > 0 ? s.slotUtc : 0);
    std::tm tm{}; gmtime_r(&t, &tm);
    char b[160];
    std::snprintf(b, sizeof b, "%02d%02d%02d %02d%02d %3d %3d %4.1f %11.6f  %s %s %d %d",
                  tm.tm_year % 100, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min,
                  std::max(0, std::min(10, sync10)), std::max(-99, std::min(99, s.snr)), (double)s.dt, s.rfHz / 1e6,
                  s.call.c_str(), s.grid.c_str(), s.dbm, (int)std::lround(s.drift));
    return b;
}

/** The callsign WSPRnet uploads go under: the owner's WSPRnet callsign, else the PSK Reporter name when that is a
 *  callsign, else "" (nothing is sent to WSPRnet). Upper case, A–Z 0–9 / — the strict rule (cleanHeardCall). */
inline std::string wsprCallOf(const std::string& wsprCall, const std::string& receiverName) {
    const std::string w = cleanHeardCall(wsprCall);
    if (!w.empty()) return plausibleCall(w) ? w : std::string();
    const std::string r = cleanHeardCall(receiverName);
    return receiverName.size() == r.size() && plausibleCall(r) ? r : std::string();   // ★ no '-' or other character dropped
}

// ══ THE REPORTER ═══════════════════════════════════════════════════════════════════════════════════════════════════
struct Config {
    bool on = false;                ///< PSK Reporter (the owner's switch, OFF by default)
    bool wsprnet = false;           ///< ★ also WSPR spots to WSPRnet (a second switch, OFF by default; needs `on`)
    std::string call;               ///< the receiver's NAME on PSK Reporter (required — nothing is sent without one)
    /** ★★ WSPRnet's own callsign (Stuart 2026-11-21: "add a separate wsprnet one anyway just to be safe") — WSPRnet takes
     *  a callsign, and the PSK Reporter name may be a name of the owner's own ("Stuey3D-VibeSDR"). "" = the PSK Reporter
     *  name, but only when that is shaped like a callsign (wsprCallOf); else no WSPRnet upload, said in the status. */
    std::string wsprCall;
    std::string grid;               ///< the server's grid (from its location)
    std::string antenna;            ///< free text; the owner's, else the radio's port name / antenna
    std::string software;           ///< "VibeServer <version>"
    /** ★★ 12-10 PSK REPORTER'S OWN 24 h TOTALS (Stuart): once an hour, ask PSK Reporter for this receiver's report and
     *  country totals (the figures its map page shows). OFF by default — a few hundred KB an hour from PSK Reporter. */
    bool stats = false;
    // ── where (tests point these at local sinks) ──
    std::string pskHost = "report.pskreporter.info";
    int pskPort = 4739;
    std::string wsprHost = "wsprnet.org";
    int wsprPort = 80;
    std::string wsprPath = "/meptspots.php";
};

constexpr int kBatchSec = 300;              ///< "no more than one every five minutes"
constexpr int kStartJitterSec = 60;         ///< + a random 0–60 s from start, then 0–30 s each batch
/** ★ The same call + band + mode again once this long has passed since its last report. 240 s, not 300: batches are
 *  300–330 s apart and carry a call at most once, so the five-minute limit holds by the batches themselves; a 300 s
 *  window would miss the next batch whenever it fell a few seconds early against the last report, and report every
 *  OTHER batch. */
constexpr int kRepeatSec = 240;
constexpr int kTemplateEverySec = 3600;
/** ★★ beta94 reports waiting for the next batch: 8000 (was 2000 — an all-band contest batch passed it and the rest went
 *  unreported, silently). PSK Reporter's limit is one report per call + band + mode per five minutes, so a batch holds
 *  every distinct call|band|mode heard in five minutes (a station on two bands = two entries); 8000 is about four times
 *  the busiest batch we have seen (~2000 calls), with room for the stations heard on more than one band or mode.
 *  ★ THE MEMORY (the 256 MB floor): a waiting spot is one map node — the call|band|mode key, the Spot (three short
 *  strings, SNR, frequency, times) and the mode + band strings — about 270 bytes on 64-bit (24-byte strings on 32-bit:
 *  ~200), the strings inside the small-string buffer (a long call's key spills past it: +32). Full = ~2.2 MB; the flush adds ~0.9 MB of reports, ~0.9 MB of repeat memory
 *  and ~0.3 MB of datagrams, ~4.3 MB at the peak for a full batch, per radio process. A box that can hear 8000
 *  stations in five minutes is a wide all-band one; a 2.4 MHz RTL on a Pi 3A+ never comes near it, so the bound costs a
 *  small board nothing it would ever use. What does not fit is COUNTED (droppedHour on the setup page's line). */
constexpr size_t kMaxPending = 8000;
constexpr size_t kMaxDroppedTracked = kMaxPending;   ///< distinct call|band|mode counted as dropped in one batch (bounded too)
constexpr size_t kMaxRecent = 2 * kMaxPending;       ///< the repeat memory (pruned every batch; ≥ a full batch, so no churn)
constexpr size_t kMaxWspr = 600;            ///< WSPR lines waiting (a busy band is ~60 per two minutes)
constexpr size_t kDatagramBytes = 1400;     ///< under every path MTU we will meet
/** ★★ 12-10 THE RANKING'S HISTORY (the gallery's PSK REPORTER tab: trends, best in 24 h, held for, dropped-out bands): one
 *  snapshot per hourly fetch, kept 49 h (the tab reads 24 h, plus the start anchor and a margin for a late fetch), at most
 *  kRankHistMax entries and kRankHistBytes in all (an answer is ~0.3–1 KB, so ~50 KB at most in practice). */
constexpr long kRankHistSec = 49 * 3600;
/** ★★ 12-10 the "currently sending" rate's window: the whole batches of the last 20 minutes (about four, five minutes apart). */
constexpr long kRateWindowSec = 20 * 60;
constexpr size_t kRankHistMax = 64;
constexpr size_t kRankHistBytes = 256 * 1024;

using UdpSend = std::function<bool(const std::string& host, int port, const std::vector<uint8_t>& bytes, std::string& err)>;
/** An HTTP POST; returns the status code (0 = no answer), `err` the words. */
using HttpPost = std::function<int(const std::string& host, int port, const std::string& path, const std::string& contentType,
                                   const std::string& body, const std::string& userAgent, std::string& err)>;
/** An HTTPS GET for the ranking; returns the body ("" = failed). */
using HttpGet = std::function<std::string(const std::string& url)>;

/* ══ ★★ 12-10 PSK REPORTER'S OWN 24 h TOTALS (docs/v12/PSK-REPORTER.md "Own totals") ═════════════════════════════════════
 * PSK Reporter's map page shows "58551 reports, 159 countries last 24 hours" for a receiver. It gets them from the query
 * service (retrieve.pskreporter.info/query, the map's own parameters: statistics=1 & callback=…), whose JSONP answer has
 *   "rawReports":[{"last24hours":58551,"lastweek":335466}]   and   "countriesSeen":[{"last24hours":159,"lastweek":175}].
 * ★ They are PSK Reporter's OWN figures — the same as the top-50 tables count — so the tab may set them against No. 50.
 * ★ The answer also carries "activeReceiver" (every active monitor, ~1.6 MB raw; noactive=1 does not drop it on the
 *   JSON path), so it is STREAMED through StatsScanner: only a 512-byte window is ever held, the two small arrays are
 *   taken as they pass, and the download stops at kStatsMaxBytes. */
constexpr size_t kStatsMaxBytes = 6 * 1024 * 1024;   ///< decompressed bytes read at most (today's answer: ~1.6 MB)
/** ★★ 12-12 THE RANKS FETCH FOLLOWS THE DIRECTORY'S ROUND (Stuart 12-12: the tab said "Not in the top 50" while PSK
 *  Reporter already had us at No. 50; "do our fetch a few mins later to give it a chance to update … so we arent adding
 *  extra load"). PSK Reporter's top monitors update at :17 each hour ("updated 15:17"); the directory asks at :30
 *  (directory/wrangler.jsonc crons "30 * * * *"); every server used to ask the directory an hour after its own start, so
 *  its copy could be nearly an hour older than the directory's. Now each asks at :33 plus its own 0–5 min spread: the
 *  same one request an hour, a few minutes after the directory has the new table. */
constexpr long kRankSlotSec = 33 * 60;
inline long nextRankSlot(long now, long jitterSec) {
    long base = now - (now % 3600) + kRankSlotSec;   // ★ this hour's slot, before the spread
    if (base <= now) base += 3600;   // ★ at or past it (just fetched): the next hour's
    return base + jitterSec;
}
constexpr long kStatsEverySec = 3600;                ///< hourly (PSK Reporter: "no more often than once every five minutes")
constexpr long kStatsJitterSec = 600;                ///< + 0–10 min each time
constexpr long kStatsStaleSec = 2 * 3600;            ///< older than this, the figure is not shown
/** ★★ 12-10 (Stuart) only the totals are kept, and for 24 h: older figures are DELETED from the file, never shown. The
 *  answer itself is never kept — it streams through StatsScanner and is gone. */
constexpr long kStatsKeepSec = 24 * 3600;

/** The figures. -1 = not in the answer. */
struct OwnStats {
    long fetched = 0;            ///< when the good answer came (unix s); 0 = never
    long reports24 = -1, reportsWeek = -1, countries24 = -1, countriesWeek = -1;
    std::string call;            ///< the receiver name it was asked for
    long attemptAt = 0;          ///< the last try, good or not (shared between radio processes: one fetch a machine)
    std::string error;           ///< the last try's failure in words ("" = it worked)
    bool ok() const { return fetched > 0 && reports24 >= 0 && countries24 >= 0; }
    /** Past kStatsKeepSec (or from the future): the figures go. True = something was dropped. */
    bool expire(long now) {
        if (fetched <= 0 || (now - fetched <= kStatsKeepSec && fetched <= now + 300)) return false;
        fetched = 0; reports24 = reportsWeek = countries24 = countriesWeek = -1;
        return true;
    }
};

/** Takes "rawReports" and "countriesSeen" out of the answer as it streams past (chunks of any size). */
class StatsScanner {
public:
    /** Feed the next chunk. False once the answer is too big (stop reading). */
    bool feed(const char* p, size_t n) {
        total_ += n;
        if (total_ > kStatsMaxBytes) { tooBig_ = true; return false; }
        if (done()) return true;
        win_.append(p, n);
        scan_();
        if (win_.size() > kKeep) win_.erase(0, win_.size() - kKeep);
        return true;
    }
    bool done() const { return rep24_ >= 0 && cty24_ >= 0; }
    bool tooBig() const { return tooBig_; }
    size_t total() const { return total_; }
    OwnStats result() const { OwnStats s; s.reports24 = rep24_; s.reportsWeek = repWk_; s.countries24 = cty24_; s.countriesWeek = ctyWk_; return s; }

private:
    static constexpr size_t kKeep = 512;   ///< ≥ the longest array we take ({"last24hours":…,"lastweek":…} is ~45 bytes)
    void scan_() {
        take_("\"rawReports\":[", rep24_, repWk_);
        take_("\"countriesSeen\":[", cty24_, ctyWk_);   // ★ the closing ":[" keeps "countriesSeenDetail" out
    }
    void take_(const char* key, long& d, long& w) {
        if (d >= 0) return;
        const size_t k = win_.find(key);
        if (k == std::string::npos) return;
        const size_t a = k + std::strlen(key), e = win_.find(']', a);
        if (e == std::string::npos) return;   // ★ not all here yet: the window keeps it for the next chunk
        const std::string arr = win_.substr(a, e - a);
        long dd = num_(arr, "\"last24hours\":"), ww = num_(arr, "\"lastweek\":");
        if (dd >= 0) { d = dd; w = ww; }
        win_.erase(0, e);   // ★ consumed: never matched twice
    }
    static long num_(const std::string& s, const char* key) {
        const size_t k = s.find(key);
        if (k == std::string::npos) return -1;
        size_t i = k + std::strlen(key);
        while (i < s.size() && s[i] == ' ') ++i;
        if (i >= s.size() || !std::isdigit((unsigned char)s[i])) return -1;
        long v = 0; int digits = 0;
        while (i < s.size() && std::isdigit((unsigned char)s[i]) && digits < 10) { v = v * 10 + (s[i] - '0'); ++i; ++digits; }
        return digits < 10 ? v : -1;   // ★ ≥ 10 digits is not a count we believe
    }
    std::string win_;
    size_t total_ = 0;
    bool tooBig_ = false;
    long rep24_ = -1, repWk_ = -1, cty24_ = -1, ctyWk_ = -1;
};

/** A streaming GET: `sink` gets each chunk of the (decompressed) body and returns false to stop. Returns true when the
 *  answer was a 200 that was read (to the end or until the sink stopped); `err` = the words otherwise. */
using StreamGet = std::function<bool(const std::string& url, const std::function<bool(const char*, size_t)>& sink, std::string& err)>;

/** The query (the map page's own parameters, for this receiver). appcontact: a generic name, never a person's address. */
inline std::string statsUrl(const std::string& call) {
    std::string u = "https://retrieve.pskreporter.info/query?callback=doNothing&statistics=1&noactive=1&nolocator=1"
                    "&flowStartSeconds=-300&rptlimit=1&receiverCallsign=";
    static const char* hex = "0123456789ABCDEF";
    for (unsigned char c : call) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.') u += (char)c;
        else { u += '%'; u += hex[c >> 4]; u += hex[c & 15]; }
    }
    return u + "&appcontact=VibeSDR";
}

/** ★ The plain HTTP/1.1 POST WSPRnet's upload takes (http, as its note gives it) — our own, over a socket, with
 *  deadlines: 10 s to connect, 20 s for the answer. Returns the status code. */
inline int postHttp(const std::string& host, int port, const std::string& path, const std::string& contentType,
                    const std::string& body, const std::string& userAgent, std::string& err) {
    addrinfo hints{}; hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    const std::string ps = std::to_string(port);
    if (getaddrinfo(host.c_str(), ps.c_str(), &hints, &res) != 0 || !res) { err = "could not look up " + host; return 0; }
    int fd = -1;
    for (addrinfo* a = res; a && fd < 0; a = a->ai_next) {
        fd = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) continue;
        const int fl = fcntl(fd, F_GETFL, 0); fcntl(fd, F_SETFL, fl | O_NONBLOCK);
        int rc = ::connect(fd, a->ai_addr, a->ai_addrlen);
        if (rc != 0 && errno == EINPROGRESS) {
            pollfd p{fd, POLLOUT, 0};
            int so = 0; socklen_t sl = sizeof so;
            rc = (::poll(&p, 1, 10000) == 1 && getsockopt(fd, SOL_SOCKET, SO_ERROR, &so, &sl) == 0 && so == 0) ? 0 : -1;
        }
        if (rc != 0) { ::close(fd); fd = -1; continue; }
        fcntl(fd, F_SETFL, fl);
    }
    freeaddrinfo(res);
    if (fd < 0) { err = "could not connect to " + host; return 0; }
    timeval tv{20, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#ifdef SO_NOSIGPIPE
    { int one = 1; setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one); }
#endif
    std::string req = "POST " + path + " HTTP/1.1\r\nHost: " + host + (port != 80 ? ":" + ps : std::string()) +
                      "\r\nUser-Agent: " + userAgent + "\r\nContent-Type: " + contentType +
                      "\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    size_t off = 0;
    while (off < req.size()) {
#ifdef MSG_NOSIGNAL
        const ssize_t n = ::send(fd, req.data() + off, req.size() - off, MSG_NOSIGNAL);
#else
        const ssize_t n = ::send(fd, req.data() + off, req.size() - off, 0);
#endif
        if (n <= 0) { ::close(fd); err = "the upload was cut off"; return 0; }
        off += (size_t)n;
    }
    std::string head;
    char buf[1024];
    while (head.find("\r\n") == std::string::npos && head.size() < 4096) {
        const ssize_t n = ::recv(fd, buf, sizeof buf, 0);
        if (n <= 0) break;
        head.append(buf, (size_t)n);
    }
    ::close(fd);
    // "HTTP/1.1 200 OK"
    const size_t sp = head.find(' ');
    if (head.rfind("HTTP/", 0) != 0 || sp == std::string::npos) { err = "no answer from " + host; return 0; }
    return std::atoi(head.c_str() + sp + 1);
}

/** UDP to host:port from ONE socket (the same source port for every datagram — the page asks for it). */
class UdpSocket {
public:
    ~UdpSocket() { if (fd_ >= 0) ::close(fd_); }
    bool send(const std::string& host, int port, const std::vector<uint8_t>& bytes, std::string& err) {
        addrinfo hints{}; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_DGRAM;
        addrinfo* res = nullptr;
        const std::string ps = std::to_string(port);
        if (getaddrinfo(host.c_str(), ps.c_str(), &hints, &res) != 0 || !res) { err = "could not look up " + host; return false; }
        if (fd_ < 0) fd_ = ::socket(AF_INET, SOCK_DGRAM, 0);
        bool ok = fd_ >= 0 && ::sendto(fd_, bytes.data(), bytes.size(), 0, res->ai_addr, res->ai_addrlen) == (ssize_t)bytes.size();
        freeaddrinfo(res);
        if (!ok) err = "the datagram could not be sent";
        return ok;
    }
private:
    int fd_ = -1;
};

class Reporter {
public:
    /** The process's one reporter (the decoders' spots land here). */
    static Reporter& shared() { static Reporter r; return r; }

    Reporter() {
        std::random_device rd;
        rng_.seed(((uint64_t)rd() << 32) ^ rd());
        domain_ = (uint32_t)rng_();
        started_ = nowS();
        nextFlush_ = started_ + kBatchSec + (long)(rng_() % (kStartJitterSec + 1));
    }
    ~Reporter() { stop(); }

    // ── test seams ──
    void setClock(std::function<long()> fn) { std::lock_guard<std::mutex> l(m_); clock_ = std::move(fn); started_ = nowS(); nextFlush_ = started_ + kBatchSec; }
    void setUdp(UdpSend fn) { std::lock_guard<std::mutex> l(m_); udp_ = std::move(fn); }
    void setPost(HttpPost fn) { std::lock_guard<std::mutex> l(m_); post_ = std::move(fn); }
    void setHttpGet(HttpGet fn) { std::lock_guard<std::mutex> l(m_); get_ = std::move(fn); }
    /** ★★ 12-10 the streaming GET for PSK Reporter's own totals (curl on the daemon, VibeHttp on Android). */
    void setStatsGet(StreamGet fn) { std::lock_guard<std::mutex> l(m_); statsGet_ = std::move(fn); }
    void setRandomSeed(uint64_t s) { std::lock_guard<std::mutex> l(m_); rng_.seed(s); }
    /** ★ beta92 told the number of reports each batch delivered (the station store's spotsSent). */
    using SentHook = std::function<void(long utc, size_t reports)>;
    void setSentHook(SentHook h) { std::lock_guard<std::mutex> l(m_); sentHook_ = std::move(h); }
    /** ★ Where this process writes its status line for the setup page (the runtime dir every radio process shares). */
    void setStatusDir(const std::string& d) { std::lock_guard<std::mutex> l(m_); statusDir_ = d; }
    void setRadioLabel(const std::string& s) { std::lock_guard<std::mutex> l(m_); label_ = cleanText(s, 40); }

    /** The owner's settings. ★ Off, or no callsign: nothing waits and nothing is sent. */
    void configure(Config c) {
        c.call = cleanCall(c.call);
        // ★★★ beta96 (Stuart 11-26): NO SPOTS until a VALID receiver name — the Setup page's own rule (3–20 characters, at
        //     least one letter). A name too short or with no letter is no name: active_() is false, nothing is queued or sent.
        if (!receiverNameOk(c.call)) c.call.clear();
        c.wsprCall = cleanHeardCall(c.wsprCall);
        c.grid = cleanGrid(c.grid);
        c.antenna = cleanText(c.antenna);
        c.software = cleanText(c.software);
        if (c.software.empty()) c.software = "VibeServer";
        std::lock_guard<std::mutex> l(m_);
        const bool wasOn = active_(), wasStats = active_() && cfg_.stats;
        cfg_ = c;
        if (!c.wsprnet || !active_() || wsprCallOf(c.wsprCall, c.call).empty()) wspr_.clear();
        if (!active_()) { pending_.clear(); dropped_.clear(); }
        if (active_() && !wasOn) { ranksDue_ = nowS() + 60 + (long)(rng_() % 240); }   // first ranking a few minutes in
        /* ★★ 12-10 own totals: 2–12 min after the switch (or a start) — never at once, never every process together; the
         *  shared file then holds it to one fetch an hour for the whole machine, restarts included (statsFetchShared_). */
        if (wasStats && !(active_() && cfg_.stats)) {   // ★ switched off: nothing of it is kept
            own_ = OwnStats();
            if (!statsFile_.empty()) std::remove(statsFile_.c_str());
        }
        if (active_() && cfg_.stats && !wasStats) statsDue_ = nowS() + 120 + (long)(rng_() % (kStatsJitterSec + 1));
        writeStatusLocked_();
    }
    Config config() const { std::lock_guard<std::mutex> l(m_); return cfg_; }
    bool active() const { std::lock_guard<std::mutex> l(m_); return active_(); }

    /** ★ A decoder heard a station (any thread; cheap — no I/O here). */
    void note(const Spot& sIn) {
        std::lock_guard<std::mutex> l(m_);
        if (!active_()) return;
        Spot s = sIn;
        s.call = cleanHeardCall(s.call);
        const std::string mode = adifMode(s.mode);
        if (mode.empty() || !plausibleCall(s.call) || !(s.rfHz > 0) || s.rfHz >= 4294967295.0) return;
        s.grid = cleanGrid(s.grid);
        int admin = -1;   // ★★ 12-10 the call's administration (its country), for the sent-by-band counts
        /* ★★ beta92 THE FALSE-DECODE FILTER (vibe_callsign_entity.h): a call no administration was allocated is never
         *  reported; a grid the call's administration cannot be at goes without it (the station is still reported). */
        {
            const vibe::callentity::Verdict v = vibe::callentity::judge(s.call, s.grid, &admin);
            if (v == vibe::callentity::kNoEntity) return;
            if (v == vibe::callentity::kImplausible) s.grid.clear();
        }
        if (!(s.slotUtc > 0)) s.slotUtc = (double)nowS();
        const std::string band = bandOf(s.rfHz);
        /* ★★ beta94 ONCE PER BATCH PER CALL + BAND + MODE (was per call: a station on 40 m and 30 m, or in FT8 and FT4,
         *  within one batch was reported once and the other lost). PSK Reporter's limit is per call + band + mode every five
         *  minutes — build to the limit, not the "ideally". Not again within kRepeatSec of its last report either. */
        const std::string rk = s.call + "|" + band + "|" + mode;
        auto it = recent_.find(rk);
        const bool repeat = it != recent_.end() && nowS() - it->second < kRepeatSec;
        if (!repeat) {
            auto p = pending_.find(rk);              // ★ each call + band + mode at most once per batch
            if (p == pending_.end()) {
                if (pending_.size() < kMaxPending) pending_[rk] = Pending{s, mode, band, admin};
                else if (dropped_.size() < kMaxDroppedTracked && dropped_.insert(rk).second) {
                    // ★★ beta94 the queue was full: counted once per station per batch, never silently. The first drop of a
                    //    batch shows at once; later ones at most every 10 s (a file write, not one per decode).
                    const long t = nowS();
                    if (dropped_.size() == 1 || t - dropWrittenAt_ >= 10) { dropWrittenAt_ = t; writeStatusLocked_(); }
                }
            } else {
                // keep the record, take a locator if this one has one (per call + band + mode)
                if (p->second.spot.grid.empty() && !s.grid.empty()) p->second.spot.grid = s.grid;
            }
        }
        // ★ WSPRnet takes every WSPR transmission (one a station per two-minute slot), when its switch is on
        if (cfg_.wsprnet && mode == "WSPR" && s.dbm > -1000 && !wsprCallOf(cfg_.wsprCall, cfg_.call).empty()) {
            const std::string wk = s.call + "|" + std::to_string((long long)s.slotUtc);
            if (wsprKeys_.insert(wk).second && wspr_.size() < kMaxWspr) wspr_.push_back(s);
        }
    }

    /** Run a batch if one is due (the thread calls it every few seconds; tests call it with a fake clock). */
    void tick() {
        vibe::cwgate::shared().drain((double)nowS());   // ★★★ 12-21 release the CW / RTTY spots that have waited their hold (outside m_)
        std::unique_lock<std::mutex> l(m_);
        const long now = nowS();
        if (active_() && now >= nextFlush_) {
            nextFlush_ = now + kBatchSec + (long)(rng_() % 31);
            flushLocked_(l, now);
        }
        if (active_() && get_ && now >= ranksDue_) {
            ranksDue_ = nextRankSlot(now, (long)(rng_() % 300));   // ★★ 12-12 hourly, just after the directory's own round
            const std::string call = cfg_.call;
            HttpGet g = get_;
            l.unlock();
            const std::string body = g(rankUrl(call));
            l.lock();
            if (validRanks_(body)) { ranksBody_ = body; ranksAt_ = now; ranksCall_ = call; histAddLocked_(now, call, body); }
        }
        if (own_.fetched > 0 && now - own_.fetched > kStatsKeepSec) statsScrubLocked_();
        if (active_() && cfg_.stats && statsGet_ && now >= statsDue_) {
            statsDue_ = now + kStatsEverySec + (long)(rng_() % (kStatsJitterSec + 1));
            const std::string call = cfg_.call, file = statsFile_;
            StreamGet g = statsGet_;
            l.unlock();
            OwnStats got = statsFetchShared_(file, g, call, now);
            l.lock();
            own_ = std::move(got);
        }
    }
    /** Force the batch now (tests, and a switch turned off with spots waiting). */
    void flushNow() { std::unique_lock<std::mutex> l(m_); flushLocked_(l, nowS()); }

    void start() {
        std::lock_guard<std::mutex> l(tm_);
        if (th_.joinable()) return;
        stop_ = false;
        th_ = std::thread([this] {
            vibeBackgroundThread("vibe-pskr");   // ★ 12-18 rank audit: PSK Reporter / WSPRnet uploads were UNRANKED (nice 0, above decoders)
            std::unique_lock<std::mutex> l(tm_);
            while (!stop_) {
                l.unlock(); tick(); l.lock();
                tcv_.wait_for(l, std::chrono::seconds(5), [this] { return stop_; });
            }
        });
    }
    void stop() {
        { std::lock_guard<std::mutex> l(tm_); stop_ = true; }
        tcv_.notify_all();
        if (th_.joinable()) th_.join();
    }

    /** The setup page's line: {"on","wsprnet","call","grid","sentHour","lastSent","lastError","wsprHour","wsprLast",
     *  "wsprError","droppedHour","droppedTotal","pending","label"}. droppedHour = call|band|mode reports the full queue turned away (beta94). */
    std::string statusJson() const { std::lock_guard<std::mutex> l(m_); return statusJsonLocked_(); }

    /** ★ The ranking for the gallery: {"on":true,"call":…,"fetched":<unix s>,"ranks":<the directory's answer>} —
     *  only while reporting is on and the answer is for this callsign; else {"on":false}. */
    std::string ranksJson() const {
        std::lock_guard<std::mutex> l(m_);
        if (!active_()) return "{\"on\":false}";
        std::string sent = ",\"sent\":" + sentJsonLocked_();
        if (cfg_.stats) sent += ",\"own\":" + ownJsonLocked_();   // ★★ 12-10 PSK Reporter's own 24 h totals (opt-in)
        { std::vector<std::string> rb; if (reportBandsLocked_(rb)) sent += ",\"reportBands\":" + bandsJson_(rb); }
        if (ranksBody_.empty() || ranksCall_ != cfg_.call) return "{\"on\":true" + sent + "}";
        return "{\"on\":true,\"call\":\"" + cfg_.call + "\",\"fetched\":" + std::to_string(ranksAt_) + sent + ",\"ranks\":" + ranksBody_ + "}";
    }
    /** ★★ 12-10 THE RANKING'S HISTORY for the gallery's PSK REPORTER tab: {"on":true,"call":…,"snaps":[{"t":<unix s, our
     *  fetch>,"r":<the directory's answer>},…]} oldest first, this callsign's only; {"on":false} while reporting is off. */
    std::string ranksHistoryJson() const {
        std::lock_guard<std::mutex> l(m_);
        if (!active_()) return "{\"on\":false}";
        std::string j = "{\"on\":true,\"call\":\"" + cfg_.call + "\",\"snaps\":[";
        bool first = true;
        for (const auto& h : hist_) {
            if (h.call != cfg_.call) continue;
            if (!first) j += ',';
            first = false;
            j += "{\"t\":" + std::to_string(h.t) + ",\"r\":" + h.body + "}";
        }
        return j + "]}";
    }
    /** ★★ 12-10 Where the history persists (the server's data dir), so a restart does not lose the day. Read now; the newest
     *  snapshot also stands in for ranks.json until the first fetch (it is at most an hour or two old — its age is shown).
     *  ★ Every radio process on a machine shares the one file: each re-reads it before adding its snapshot, and an answer
     *    identical to the newest one kept (the same directory round, asked by another process) is not added twice. */
    void setDataDir(const std::string& dir) {
        std::lock_guard<std::mutex> l(m_);
        histFile_ = dir.empty() ? dir : dir + "/pskr-rank-history.txt";
        sentFile_ = dir.empty() ? dir : dir + "/pskr-sent-24h.txt";
        statsFile_ = dir.empty() ? dir : dir + "/pskr-own-24h.txt";
        if (!statsFile_.empty()) { own_ = statsRead_(statsFile_); statsScrubLocked_(); }
        histLoadLocked_();
        if (!hist_.empty() && ranksBody_.empty() && nowS() - hist_.back().t < 2 * 3600) {
            ranksBody_ = hist_.back().body; ranksAt_ = hist_.back().t; ranksCall_ = hist_.back().call;
        }
    }
    /** ★★ 12-10 THE BANDS THIS PROCESS'S BACKGROUND DECODING REPORTS (Stuart: the tab shows exactly those — a band decoded
     *  but rarely spotted, his 2200 m, still gets its card; a band never decoded, the Lenovo's 20 m, never does). Set by
     *  the shim from the effective background profiles (bgTick); kept in this process's status line ("reportBands"), so
     *  the process that serves the gallery (the front door on a multi-radio box) can join every radio's. Cheap when
     *  unchanged (it is called every tick). */
    void setReportBands(std::vector<std::string> b) {
        b.erase(std::remove_if(b.begin(), b.end(), [](const std::string& x) { return bandIndex(x) < 0; }), b.end());
        std::sort(b.begin(), b.end(), [](const std::string& x, const std::string& y) { return bandIndex(x) < bandIndex(y); });
        b.erase(std::unique(b.begin(), b.end()), b.end());
        std::lock_guard<std::mutex> l(m_);
        if (reportBandsSet_ && b == reportBands_) return;
        reportBands_ = std::move(b); reportBandsSet_ = true;
        writeStatusLocked_();
    }
    /** ★★ 12-10 where the radio processes' status lines are, for a process that sends nothing itself (the front door). */
    void setPeerDir(const std::string& d) { std::lock_guard<std::mutex> l(m_); peerDir_ = d; }
    /** ★★ 12-10 "CURRENTLY SENDING" (Stuart, as UberSDR's skimmer admin shows it): reports a minute to PSK Reporter, by
     *  mode, every radio process on the machine together — {"on":true,"total":N,"modes":{"FT8":n,…},"windowMin":M}; only
     *  modes above 0. ★ Reports go in BATCHES every five minutes, so a 60 s window would read 0, then thousands: the rate
     *  is the reports of the whole batches in the last 20 minutes over the time they span (one batch: over five minutes).
     *  Small and cheap: this process's own figure + the other radios' status lines (written each batch). */
    std::string rateJson() const {
        std::lock_guard<std::mutex> l(m_);
        if (!active_()) return "{\"on\":false}";
        const long now = nowS();
        std::map<std::string, double> m = rateLocked_(now);
        const std::string dir = peerDir_.empty() ? statusDir_ : peerDir_;
        const std::string mine = "spotreport-" + std::to_string((long)::getpid()) + ".json";
        if (DIR* d = dir.empty() ? nullptr : ::opendir(dir.c_str())) {
            const long wall = (long)std::time(nullptr);
            while (dirent* e = ::readdir(d)) {
                const std::string n = e->d_name;
                if (n == mine || n.rfind("spotreport-", 0) != 0 || n.size() < 17 || n.compare(n.size() - 5, 5, ".json") != 0) continue;
                const std::string p = dir + "/" + n;
                struct stat st{};
                // ★ a running reporter writes its line every batch: older than 15 minutes = a radio that stopped
                if (::stat(p.c_str(), &st) != 0 || st.st_size > 4096 || wall - (long)st.st_mtime > 15 * 60) continue;
                FILE* f = std::fopen(p.c_str(), "r");
                if (!f) continue;
                char buf[4097]; const size_t k = std::fread(buf, 1, 4096, f); std::fclose(f);
                const std::string j(buf, k);
                const size_t at = j.find("\"rate\":{");
                const size_t end = at == std::string::npos ? at : j.find('}', at);
                if (end == std::string::npos) continue;
                const std::string obj = j.substr(at + 8, end - at - 8);   // "FT8":12.5,"CW":3
                for (size_t q = obj.find('"'); q != std::string::npos; ) {
                    const size_t r = obj.find('"', q + 1); if (r == std::string::npos || r + 2 > obj.size()) break;
                    const double v = std::atof(obj.c_str() + r + 2);
                    if (v > 0 && v < 1e7 && r - q - 1 <= 12) m[obj.substr(q + 1, r - q - 1)] += v;
                    q = obj.find('"', r + 1);
                }
            }
            ::closedir(d);
        }
        double total = 0;
        for (const auto& x : m) total += x.second;
        return "{\"on\":true,\"total\":" + num1_(total) + ",\"modes\":" + modesJson_(m) + ",\"windowMin\":" + std::to_string(kRateWindowSec / 60) + "}";
    }
    size_t historyCount() const { std::lock_guard<std::mutex> l(m_); return hist_.size(); }
    /** ★★ 12-14 WHAT THE DAY'S CLOSE IS MADE FROM (vibe_pskr_days.h, Stuart 12-14 "close of play"): this callsign's ranking
     *  snapshots — the shared history file re-read first, so a snapshot another radio process fetched counts — PSK
     *  Reporter's own totals as the shared stats file holds them (opt-in; never expired here, the caller judges their
     *  time), and the bands background decoding reports now. on=false while reporting is off: no day is closed. */
    struct DaySource {
        bool on = false, stats = false, bandsKnown = false;
        std::string call;
        std::vector<std::pair<long, std::string>> snaps;   ///< our fetch time, the directory's answer — oldest first
        OwnStats own;
        std::vector<std::string> bands;
    };
    DaySource daySource() {
        std::lock_guard<std::mutex> l(m_);
        DaySource d;
        d.on = active_();
        if (!d.on) return d;
        d.call = cfg_.call;
        d.stats = cfg_.stats;
        histLoadLocked_();
        for (const auto& h : hist_) if (h.call == cfg_.call) d.snaps.emplace_back(h.t, h.body);
        if (d.stats) { d.own = statsFile_.empty() ? own_ : statsRead_(statsFile_); if (d.own.call != cfg_.call) d.own = OwnStats(); }
        d.bandsKnown = reportBandsLocked_(d.bands);
        return d;
    }
    static std::string rankUrl(const std::string& call) {
        std::string u = "https://vibeserver.vibesdr.net/api/ranks?call=";
        for (char c : call) { if (c == '/') u += "%2F"; else u += c; }
        return u;
    }
    std::string userAgent() const { return cfg_.software.empty() ? std::string("VibeServer") : cfg_.software; }

    // ── tests ──
    size_t pendingCount() const { std::lock_guard<std::mutex> l(m_); return pending_.size(); }
    size_t droppedThisBatch() const { std::lock_guard<std::mutex> l(m_); return dropped_.size(); }
    size_t wsprPendingCount() const { std::lock_guard<std::mutex> l(m_); return wspr_.size(); }
    long nextFlushAt() const { std::lock_guard<std::mutex> l(m_); return nextFlush_; }
    uint32_t sequence() const { std::lock_guard<std::mutex> l(m_); return seq_; }
    void forceRanksDue() { std::lock_guard<std::mutex> l(m_); ranksDue_ = 0; }
    void forceStatsDue() { std::lock_guard<std::mutex> l(m_); statsDue_ = 0; }
    long statsDueAt() const { std::lock_guard<std::mutex> l(m_); return statsDue_; }
    OwnStats ownStats() const { std::lock_guard<std::mutex> l(m_); return own_; }
    /** ★★ 12-10 one fetch of PSK Reporter's own totals through `g` (no lock, no file) — the scanner's verdict in words. */
    static OwnStats statsFetch(const StreamGet& g, const std::string& call, long now) {
        OwnStats o; o.call = call; o.attemptAt = now;
        StatsScanner sc;
        std::string err;
        const bool ok = g && g(statsUrl(call), [&](const char* p, size_t n) { return sc.feed(p, n) && !sc.done(); }, err);
        if (sc.done()) {
            const OwnStats r = sc.result();
            o.reports24 = r.reports24; o.reportsWeek = r.reportsWeek; o.countries24 = r.countries24; o.countriesWeek = r.countriesWeek;
            o.fetched = now;
        } else if (sc.tooBig()) o.error = "PSK Reporter's answer was over " + std::to_string(kStatsMaxBytes >> 20) + " MB, so it was not read";
        else if (!ok) o.error = err.empty() ? std::string("PSK Reporter did not answer") : err;
        else o.error = "PSK Reporter's answer had no 24-hour totals";
        return o;
    }

private:
    struct Pending { Spot spot; std::string mode, band; int admin = -1; };
    bool active_() const { return cfg_.on && !cfg_.call.empty(); }
    long nowS() const { return clock_ ? clock_() : (long)std::time(nullptr); }

    void flushLocked_(std::unique_lock<std::mutex>& l, long now) {
        // ── PSK Reporter ──
        std::vector<Report> reps;
        SentTable inc;   // ★★ 12-10 this batch's reports and countries by band (counted only if the whole batch is sent)
        std::map<std::string, long> modeInc;   // ★★ 12-10 …and by mode, for the "currently sending" rate
        const long hour = now - now % 3600;
        for (auto& kv : pending_) {
            const Pending& p = kv.second;
            ++modeInc[p.mode];
            if (!p.band.empty()) { SentCell& c = inc[hour][p.band]; ++c.reports; if (p.admin >= 0) c.cty.insert(p.admin); }
            Report r; r.call = p.spot.call; r.locator = p.spot.grid; r.mode = p.mode; r.hz = (uint64_t)std::llround(p.spot.rfHz);
            r.snr = p.spot.snr; r.t = (uint32_t)(p.spot.slotUtc > 0 ? p.spot.slotUtc : now);
            reps.push_back(r);
            recent_[kv.first] = now;   // the same call|band|mode key
        }
        pending_.clear();
        if (!dropped_.empty()) { droppedHourQ_.push_back({now, (long)dropped_.size()}); droppedTotal_ += (long)dropped_.size(); }
        dropped_.clear();
        // prune the hour's memory (and bound it)
        for (auto it = recent_.begin(); it != recent_.end();) { if (now - it->second >= kRepeatSec) it = recent_.erase(it); else ++it; }
        while (recent_.size() > kMaxRecent) recent_.erase(std::min_element(recent_.begin(), recent_.end(),
            [](const std::pair<const std::string, long>& a, const std::pair<const std::string, long>& b) { return a.second < b.second; }));
        std::vector<Spot> wl;
        wl.swap(wspr_);
        wsprKeys_.clear();
        const Config cfg = cfg_;
        if (!active_()) { writeStatusLocked_(); return; }
        std::vector<std::vector<uint8_t>> grams;
        if (!reps.empty()) {
            int tpl = 0;
            if (gramsEver_ < 3 || now - lastTemplate_ >= kTemplateEverySec) { tpl = gramsEver_ < 3 ? (int)(3 - gramsEver_) : 1; lastTemplate_ = now; }
            Receiver rx{cfg.call, cfg.grid, cfg.software, cfg.antenna};
            grams = buildDatagrams(rx, reps, (uint32_t)now, seq_, domain_, tpl, kDatagramBytes);
            gramsEver_ += grams.size();
        }
        UdpSend udp = udp_;
        HttpPost post = post_;
        l.unlock();
        // ── the network, unlocked ──
        size_t sent = 0; std::string err;
        for (const auto& g : grams) {
            std::string e;
            const bool ok = udp ? udp(cfg.pskHost, cfg.pskPort, g, e) : sock_.send(cfg.pskHost, cfg.pskPort, g, e);
            if (!ok) { err = e; break; }
            ++sent;
        }
        // ★★ 12-10 the sent-by-band counts: every report of a batch that went out whole (one shared file for every process)
        SentTable merged;
        const bool counted = !grams.empty() && sent == grams.size() && err.empty();
        if (counted && !sentFile_.empty()) merged = sentMergeFile_(sentFile_, inc, now);
        int wcode = -1; std::string werr; size_t wcount = 0;
        const std::string wcall = wsprCallOf(cfg.wsprCall, cfg.call);
        if (cfg.wsprnet && !wl.empty() && !cfg.grid.empty() && !wcall.empty()) {
            std::string file;
            for (const auto& s : wl) file += wsprLine(s, 5) + "\r\n";
            const std::string bnd = "----VibeServerWsprnet" + std::to_string(now);
            std::string body;
            auto part = [&](const std::string& name, const std::string& val, const char* fname) {
                body += "--" + bnd + "\r\nContent-Disposition: form-data; name=\"" + name + "\"";
                if (fname) body += std::string("; filename=\"") + fname + "\"\r\nContent-Type: text/plain";
                body += "\r\n\r\n" + val + "\r\n";
            };
            part("call", wcall, nullptr);
            part("grid", cfg.grid, nullptr);
            part("allmept", file, "ALL_MEPT.TXT");
            body += "--" + bnd + "--\r\n";
            wcode = (post ? post : HttpPost(postHttp))(cfg.wsprHost, cfg.wsprPort, cfg.wsprPath,
                                                      "multipart/form-data; boundary=" + bnd, body, cfg.software, werr);
            wcount = wl.size();
        }
        l.lock();
        // ── the status ──
        size_t recs = 0;
        if (sent == grams.size()) recs = reps.size();
        else { recs = 0; }   // a partial send: count nothing we cannot be sure of
        if (counted || grams.empty()) {   // ★★ 12-10 a whole batch (or an empty one: 0 sent is a figure too) into the rate
            rateLog_.push_back({now, counted ? modeInc : std::map<std::string, long>()});
            while (!rateLog_.empty() && (now - rateLog_.front().first > kRateWindowSec || rateLog_.size() > 16)) rateLog_.pop_front();
        }
        if (counted) {
            if (!sentFile_.empty()) sent_ = std::move(merged);
            else { sentAdd_(sent_, inc); sentPrune_(sent_, now); }
        }
        if (!grams.empty()) {
            if (err.empty()) { hour_.push_back({now, (long)recs}); lastSent_ = now; lastError_.clear(); }
            else { lastError_ = err; lastErrorAt_ = now; }
        }
        if (wcode >= 0) {
            if (wcode == 200) { whour_.push_back({now, (long)wcount}); wLast_ = now; wError_.clear(); }
            else {
                wError_ = werr.empty() ? "WSPRnet answered " + std::to_string(wcode) : werr; wErrorAt_ = now;
                // ★ one retry next batch, never more (bounded)
                for (const auto& s : wl) if (wspr_.size() < kMaxWspr && wsprKeys_.insert(s.call + "|" + std::to_string((long long)s.slotUtc)).second) wspr_.push_back(s);
            }
        }
        while (!hour_.empty() && now - hour_.front().first >= 3600) hour_.pop_front();
        while (!whour_.empty() && now - whour_.front().first >= 3600) whour_.pop_front();
        while (!droppedHourQ_.empty() && now - droppedHourQ_.front().first >= 3600) droppedHourQ_.pop_front();
        writeStatusLocked_();
        // ★★ beta92 the map's SPOTS: what this batch carried, told AFTER our lock is released (the store calls into us)
        if (recs && err.empty() && sentHook_) { const SentHook h = sentHook_; l.unlock(); h(now, recs); l.lock(); }   // ★ the caller goes on holding it
    }

    std::string statusJsonLocked_() const {
        long h = 0, w = 0;
        const long now = nowS();
        for (const auto& x : hour_) if (now - x.first < 3600) h += x.second;
        for (const auto& x : whour_) if (now - x.first < 3600) w += x.second;
        long dh = (long)dropped_.size();   // ★ beta94 this batch's so far + the hour's batches
        for (const auto& x : droppedHourQ_) if (now - x.first < 3600) dh += x.second;
        auto esc = [](const std::string& s) { std::string o; for (char c : s) { if (c == '"' || c == '\\') o += '\\'; if ((unsigned char)c >= 0x20) o += c; } return o; };
        std::string j = "{\"on\":"; j += active_() ? "true" : "false";
        j += ",\"wsprnet\":"; j += (active_() && cfg_.wsprnet) ? "true" : "false";
        j += ",\"call\":\"" + esc(cfg_.call) + "\",\"grid\":\"" + esc(cfg_.grid) + "\",\"label\":\"" + esc(label_) + "\"";
        j += ",\"sentHour\":" + std::to_string(h) + ",\"lastSent\":" + std::to_string(lastSent_);
        j += ",\"lastError\":\"" + esc(lastError_) + "\",\"lastErrorAt\":" + std::to_string(lastErrorAt_);
        j += ",\"wsprHour\":" + std::to_string(w) + ",\"wsprLast\":" + std::to_string(wLast_);
        const std::string wcallNow = wsprCallOf(cfg_.wsprCall, cfg_.call);
        j += ",\"wsprCall\":\"" + esc(wcallNow) + "\"";
        // ★ WSPRnet on with no callsign to send under: said, not silently skipped
        const std::string wErrNow = active_() && cfg_.wsprnet && wcallNow.empty()
            ? std::string("No callsign for WSPRnet: the PSK Reporter name is not a callsign — enter one for WSPRnet") : wError_;
        j += ",\"wsprError\":\"" + esc(wErrNow) + "\",\"wsprErrorAt\":" + std::to_string(wErrorAt_);
        j += ",\"droppedHour\":" + std::to_string(dh) + ",\"droppedTotal\":" + std::to_string(droppedTotal_ + (long)dropped_.size());
        j += ",\"pending\":" + std::to_string(pending_.size()) + ",\"updated\":" + std::to_string(now);
        if (reportBandsSet_) j += ",\"reportBands\":" + bandsJson_(reportBands_);
        j += ",\"rate\":" + modesJson_(rateLocked_(now));   // ★★ 12-10 this process's reports a minute, by mode
        return j + "}";
        return j;
    }
    void writeStatusLocked_() const {
        if (statusDir_.empty()) return;
        const std::string path = statusDir_ + "/spotreport-" + std::to_string((long)::getpid()) + ".json";
        const std::string tmp = path + ".tmp";
        if (FILE* f = std::fopen(tmp.c_str(), "w")) {
            const std::string j = statusJsonLocked_();
            std::fwrite(j.data(), 1, j.size(), f);
            std::fclose(f);
            std::rename(tmp.c_str(), path.c_str());
        }
    }
    /* ★★ 12-10 the history file: one line a snapshot, "<t>\t<call>\t<the directory's answer>\n" (the answer is compact JSON;
     *  any line break in it is dropped before it is kept — insignificant between JSON tokens, and never valid inside one). */
    struct Snap { long t; std::string call, body; };
    static std::string num1_(double v) { char b[32]; std::snprintf(b, sizeof b, "%.1f", v); return b; }
    static std::string modesJson_(const std::map<std::string, double>& m) {
        std::string j = "{";
        for (const auto& x : m) {
            if (!(x.second > 0)) continue;
            if (j.size() > 1) j += ',';
            j += "\"" + x.first + "\":" + num1_(x.second);
        }
        return j + "}";
    }
    /** This process's reports a minute by mode: the whole batches in the window — after the first, over the time from the
     *  first to the last (so N batches five minutes apart = N−1 intervals); a single batch over one batch interval. */
    std::map<std::string, double> rateLocked_(long now) const {
        std::map<std::string, double> out;
        std::vector<const std::pair<long, std::map<std::string, long>>*> b;
        for (const auto& x : rateLog_) if (now - x.first <= kRateWindowSec) b.push_back(&x);
        if (b.empty()) return out;
        const double span = b.size() >= 2 ? (double)(b.back()->first - b.front()->first) : (double)kBatchSec;
        if (!(span > 0)) return out;
        for (size_t i = b.size() >= 2 ? 1 : 0; i < b.size(); ++i) for (const auto& m : b[i]->second) out[m.first] += m.second * 60.0 / span;
        return out;
    }
    static std::string bandsJson_(const std::vector<std::string>& b) {
        std::string j = "[";
        for (size_t i = 0; i < b.size(); ++i) j += (i ? ",\"" : "\"") + b[i] + "\"";
        return j + "]";
    }
    /** This process's bands joined with every radio process's status line (fresh within 2 h) in the peer / status dir.
     *  False = nobody has said (an older radio process): the field is left out and the tab shows every band, as before. */
    bool reportBandsLocked_(std::vector<std::string>& out) const {
        bool any = reportBandsSet_;
        out = reportBands_;
        const std::string dir = peerDir_.empty() ? statusDir_ : peerDir_;
        if (DIR* d = dir.empty() ? nullptr : ::opendir(dir.c_str())) {
            const long now = (long)std::time(nullptr);
            while (dirent* e = ::readdir(d)) {
                const std::string n = e->d_name;
                if (n.rfind("spotreport-", 0) != 0 || n.size() < 17 || n.compare(n.size() - 5, 5, ".json") != 0) continue;
                const std::string p = dir + "/" + n;
                struct stat st{};
                if (::stat(p.c_str(), &st) != 0 || st.st_size > 4096 || now - (long)st.st_mtime > 2 * 3600) continue;
                FILE* f = std::fopen(p.c_str(), "r");
                if (!f) continue;
                char buf[4097]; const size_t k = std::fread(buf, 1, 4096, f); std::fclose(f);
                const std::string j(buf, k);
                size_t at = j.find("\"reportBands\":[");
                if (at == std::string::npos) continue;
                any = true;
                at += 15;
                const size_t end = j.find(']', at);
                if (end == std::string::npos) continue;
                const std::string arr = j.substr(at, end - at);   // ["2200m","40m"] — band names carry no ']' or '"'
                for (size_t q = arr.find('"'); q != std::string::npos; ) {
                    const size_t r = arr.find('"', q + 1); if (r == std::string::npos) break;
                    const std::string b = arr.substr(q + 1, r - q - 1);
                    if (bandIndex(b) >= 0) out.push_back(b);
                    q = arr.find('"', r + 1);
                }
            }
            ::closedir(d);
        }
        std::sort(out.begin(), out.end(), [](const std::string& x, const std::string& y) { return bandIndex(x) < bandIndex(y); });
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return any;
    }
    /* ★★ 12-10 THIS SERVER'S OWN 24 h, BY BAND (Stuart: "how is my 20 m doing" outside PSK Reporter's top 50): the reports
     *  we SENT (one a call + band + mode a batch — PSK Reporter de-duplicates, so its count of ours can differ a little)
     *  and the distinct countries they came from (the call's administration, vibe_callsign_entity.h — near PSK Reporter's
     *  DXCC entities, not the same list). Hourly cells, the last 24 hours; ≤ ~20 bands × 24 cells, a few hundred indices.
     *  ★ One file for every radio process on the machine ("<hour>\t<band>\t<reports>\t<admin,admin,…>\n"), merged under
     *    flock: counts add, countries union. The front door (which sends nothing) reads it for the gallery. */
    struct SentCell { long reports = 0; std::set<int> cty; };
    using SentTable = std::map<long, std::map<std::string, SentCell>>;   ///< hour start → band → cell
    static void sentAdd_(SentTable& into, const SentTable& add) {
        for (const auto& h : add) for (const auto& b : h.second) {
            SentCell& c = into[h.first][b.first]; c.reports += b.second.reports; c.cty.insert(b.second.cty.begin(), b.second.cty.end());
        }
    }
    static void sentPrune_(SentTable& t, long now) {
        const long keep = now - now % 3600 - 23 * 3600;   // ★ this hour and the 23 before it
        while (!t.empty() && t.begin()->first < keep) t.erase(t.begin());
        while (t.size() > 25) t.erase(t.begin());
    }
    static SentTable sentParse_(const std::string& text) {
        SentTable t;
        size_t at = 0;
        while (at < text.size()) {
            size_t e = text.find('\n', at); if (e == std::string::npos) e = text.size();
            const std::string ln = text.substr(at, e - at);
            at = e + 1;
            const size_t a = ln.find('\t'), b = a == std::string::npos ? a : ln.find('\t', a + 1), c = b == std::string::npos ? b : ln.find('\t', b + 1);
            if (c == std::string::npos) continue;
            const long h = std::atol(ln.substr(0, a).c_str());
            const std::string band = ln.substr(a + 1, b - a - 1);
            if (h <= 0 || band.empty() || band.size() > 8 || t.size() > 30) continue;
            SentCell& cell = t[h][band];
            cell.reports += std::max(0L, std::atol(ln.substr(b + 1, c - b - 1).c_str()));
            const char* p = ln.c_str() + c + 1;
            while (*p) { char* q; const long v = std::strtol(p, &q, 10); if (q == p) break; if (v >= 0 && v < 4096) cell.cty.insert((int)v); p = *q == ',' ? q + 1 : q; }
        }
        return t;
    }
    static std::string sentText_(const SentTable& t) {
        std::string o;
        for (const auto& h : t) for (const auto& b : h.second) {
            o += std::to_string(h.first) + "\t" + b.first + "\t" + std::to_string(b.second.reports) + "\t";
            bool first = true;
            for (int i : b.second.cty) { if (!first) o += ','; first = false; o += std::to_string(i); }
            o += "\n";
        }
        return o;
    }
    static std::string readFd_(int fd) {
        std::string s; char buf[4096]; ssize_t n;
        ::lseek(fd, 0, SEEK_SET);
        while ((n = ::read(fd, buf, sizeof buf)) > 0 && s.size() < 512 * 1024) s.append(buf, (size_t)n);
        return s;
    }
    /** Add a batch into the shared file (under its lock) and give back the merged table. */
    static SentTable sentMergeFile_(const std::string& path, const SentTable& inc, long now) {
        SentTable t;
        const int fd = ::open(path.c_str(), O_RDWR | O_CREAT, 0644);
        if (fd < 0) { t = inc; return t; }
        ::flock(fd, LOCK_EX);
        t = sentParse_(readFd_(fd));
        sentAdd_(t, inc);
        sentPrune_(t, now);
        const std::string o = sentText_(t);
        if (::ftruncate(fd, 0) == 0) { ::lseek(fd, 0, SEEK_SET); (void)!::write(fd, o.data(), o.size()); }
        ::flock(fd, LOCK_UN);
        ::close(fd);
        return t;
    }
    /** {"since":<oldest hour kept>,"bands":{"40m":{"reports":N,"countries":M},…},"all":{…}} — the last 24 hours. */
    std::string sentJsonLocked_() const {
        SentTable t = sent_;
        if (!sentFile_.empty()) {
            const int fd = ::open(sentFile_.c_str(), O_RDONLY);
            if (fd >= 0) { ::flock(fd, LOCK_SH); t = sentParse_(readFd_(fd)); ::flock(fd, LOCK_UN); ::close(fd); }
        }
        const long now = nowS();
        sentPrune_(t, now);
        std::map<std::string, SentCell> sum;
        SentCell all;
        for (const auto& h : t) for (const auto& b : h.second) {
            SentCell& c = sum[b.first]; c.reports += b.second.reports; c.cty.insert(b.second.cty.begin(), b.second.cty.end());
            all.reports += b.second.reports; all.cty.insert(b.second.cty.begin(), b.second.cty.end());
        }
        std::string j = "{\"since\":" + std::to_string(t.empty() ? 0 : t.begin()->first) + ",\"bands\":{";
        bool first = true;
        for (const auto& b : sum) {
            if (!first) j += ',';
            first = false;
            j += "\"" + b.first + "\":{\"reports\":" + std::to_string(b.second.reports) + ",\"countries\":" + std::to_string(b.second.cty.size()) + "}";
        }
        return j + "},\"all\":{\"reports\":" + std::to_string(all.reports) + ",\"countries\":" + std::to_string(all.cty.size()) + "}}";
    }
    /* ★★ 12-10 PSK Reporter's own totals, shared by every radio process on the machine through one small file, so the
     *  machine asks once an hour whichever process gets there first: "<fetched>\t<r24>\t<rWeek>\t<c24>\t<cWeek>\t
     *  <attemptAt>\t<call>\t<error>\n". A failed try keeps the last good figures but carries its error (the tab then shows
     *  none of them). */
    static OwnStats statsParse_(const std::string& t) {
        OwnStats o;
        std::vector<std::string> f;
        size_t a = 0;
        const std::string ln = t.substr(0, t.find('\n'));
        while (f.size() < 8) { const size_t e = ln.find('\t', a); f.push_back(ln.substr(a, e == std::string::npos ? std::string::npos : e - a)); if (e == std::string::npos) break; a = e + 1; }
        if (f.size() < 7) return o;
        auto n = [](const std::string& x) { if (x.empty() || x.size() > 12) return -1L; for (char c : x) if (!std::isdigit((unsigned char)c) && c != '-') return -1L; return std::atol(x.c_str()); };
        o.fetched = std::max(0L, n(f[0])); o.reports24 = n(f[1]); o.reportsWeek = n(f[2]); o.countries24 = n(f[3]); o.countriesWeek = n(f[4]);
        o.attemptAt = std::max(0L, n(f[5])); o.call = cleanText(f[6], 24); o.error = f.size() > 7 ? cleanText(f[7], 200) : "";
        return o;
    }
    static std::string statsText_(const OwnStats& o) {
        auto cl = [](std::string x) { for (char& c : x) if (c == '\t' || c == '\n' || c == '\r') c = ' '; return x; };
        return std::to_string(o.fetched) + "\t" + std::to_string(o.reports24) + "\t" + std::to_string(o.reportsWeek) + "\t" +
               std::to_string(o.countries24) + "\t" + std::to_string(o.countriesWeek) + "\t" + std::to_string(o.attemptAt) + "\t" +
               cl(o.call) + "\t" + cl(o.error) + "\n";
    }
    /** Drop figures past kStatsKeepSec from memory and from the file (under its lock). */
    void statsScrubLocked_() {
        const long now = nowS();
        if (!statsFile_.empty()) {
            const int fd = ::open(statsFile_.c_str(), O_RDWR);
            if (fd >= 0) {
                ::flock(fd, LOCK_EX);
                OwnStats f = statsParse_(readFd_(fd));
                if (f.expire(now)) statsWriteFd_(fd, f);
                ::flock(fd, LOCK_UN); ::close(fd);
            }
        }
        own_.expire(now);
    }
    static OwnStats statsRead_(const std::string& path) {
        const int fd = ::open(path.c_str(), O_RDONLY);
        if (fd < 0) return OwnStats();
        ::flock(fd, LOCK_SH);
        const OwnStats o = statsParse_(readFd_(fd));
        ::flock(fd, LOCK_UN); ::close(fd);
        return o;
    }
    static void statsWriteFd_(int fd, const OwnStats& o) {
        const std::string t = statsText_(o);
        if (::ftruncate(fd, 0) == 0) { ::lseek(fd, 0, SEEK_SET); (void)!::write(fd, t.data(), t.size()); }
    }
    /** One machine-wide fetch: skipped (the file's answer kept) when another process tried within the hour or is trying now. */
    static OwnStats statsFetchShared_(const std::string& path, const StreamGet& g, const std::string& call, long now) {
        if (path.empty()) return statsFetch(g, call, now);
        int fd = ::open(path.c_str(), O_RDWR | O_CREAT, 0644);
        if (fd < 0) return statsFetch(g, call, now);
        if (::flock(fd, LOCK_EX | LOCK_NB) != 0) { ::close(fd); return statsRead_(path); }   // ★ another process is fetching
        OwnStats cur = statsParse_(readFd_(fd));
        cur.expire(now);
        if (cur.call == call && cur.attemptAt > 0 && now - cur.attemptAt < kStatsEverySec - 300 && now >= cur.attemptAt) {
            ::flock(fd, LOCK_UN); ::close(fd); return cur;   // ★ asked within the hour (this machine, any process, before a restart)
        }
        if (cur.call != call) cur = OwnStats();   // ★ another receiver name's figures are not ours
        cur.call = call; cur.attemptAt = now;
        statsWriteFd_(fd, cur);   // ★ claimed before the network, so no other process starts the same fetch
        ::flock(fd, LOCK_UN);
        OwnStats got = statsFetch(g, call, now);
        ::flock(fd, LOCK_EX);
        if (!got.ok()) {   // ★ a failure keeps the last good figures, with the error that hides them
            OwnStats keep = statsParse_(readFd_(fd));
            keep.expire(now);
            if (keep.call == call) { keep.attemptAt = now; keep.error = got.error; got = keep; }
        }
        statsWriteFd_(fd, got);
        ::flock(fd, LOCK_UN); ::close(fd);
        return got;
    }
    /** {"fetched":T,"reports24":N,"reportsWeek":N,"countries24":N,"countriesWeek":N,"attemptAt":T,"error":"…"} — the
     *  figures only when they are this name's, under kStatsStaleSec old and the last try worked; else none, with the why. */
    std::string ownJsonLocked_() const {
        OwnStats o = statsFile_.empty() ? own_ : statsRead_(statsFile_);
        const long now = nowS();
        o.expire(now);
        auto esc = [](const std::string& x) { std::string r; for (char c : x) { if (c == '"' || c == '\\') r += '\\'; if ((unsigned char)c >= 0x20) r += c; } return r; };
        std::string j = "{\"attemptAt\":" + std::to_string(o.call == cfg_.call ? o.attemptAt : 0);
        const bool mine = o.call == cfg_.call;
        if (mine && !o.error.empty()) j += ",\"error\":\"" + esc(o.error) + "\"";
        if (mine && o.error.empty() && o.ok() && now - o.fetched < kStatsStaleSec && o.fetched <= now + 300) {
            j += ",\"fetched\":" + std::to_string(o.fetched) + ",\"reports24\":" + std::to_string(o.reports24) +
                 ",\"countries24\":" + std::to_string(o.countries24);
            if (o.reportsWeek >= 0) j += ",\"reportsWeek\":" + std::to_string(o.reportsWeek);
            if (o.countriesWeek >= 0) j += ",\"countriesWeek\":" + std::to_string(o.countriesWeek);
        } else if (mine && o.error.empty() && o.ok()) j += ",\"staleSince\":" + std::to_string(o.fetched);
        return j + "}";
    }
    void histLoadLocked_() {
        if (histFile_.empty()) return;
        FILE* f = std::fopen(histFile_.c_str(), "r");
        if (!f) return;
        std::deque<Snap> got;
        std::string line;
        auto take = [&] {
            const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1);
            if (b != std::string::npos) {
                Snap s{std::atol(line.substr(0, a).c_str()), line.substr(a + 1, b - a - 1), line.substr(b + 1)};
                if (s.t > 0 && !s.call.empty() && validRanks_(s.body) && (got.empty() || s.t >= got.back().t)) got.push_back(std::move(s));
            }
            line.clear();
        };
        int c;
        size_t total = 0;
        while ((c = std::fgetc(f)) != EOF && ++total <= 2 * kRankHistBytes) { if (c == '\n') take(); else line += (char)c; }
        std::fclose(f);
        hist_.swap(got);
        histPruneLocked_(nowS());
    }
    void histPruneLocked_(long now) {
        size_t bytes = 0;
        for (const auto& h : hist_) bytes += h.body.size() + h.call.size() + 24;
        while (!hist_.empty() && (now - hist_.front().t > kRankHistSec || hist_.size() > kRankHistMax || bytes > kRankHistBytes)) {
            bytes -= hist_.front().body.size() + hist_.front().call.size() + 24;
            hist_.pop_front();
        }
    }
    void histAddLocked_(long now, const std::string& call, const std::string& bodyIn) {
        std::string body;
        for (char c : bodyIn) if (c != '\n' && c != '\r') body += c;
        histLoadLocked_();   // ★ another radio process may have added since (a missing file: what we hold stands)
        const Snap* last = nullptr;
        for (auto it = hist_.rbegin(); it != hist_.rend(); ++it) if (it->call == call) { last = &*it; break; }
        if (last && last->body == body) return;   // ★ the same directory round again: nothing new to keep
        hist_.push_back({now, call, body});
        histPruneLocked_(now);
        if (histFile_.empty()) return;
        const std::string tmp = histFile_ + ".tmp." + std::to_string((long)::getpid());
        if (FILE* f = std::fopen(tmp.c_str(), "w")) {
            bool ok = true;
            for (const auto& h : hist_) {
                const std::string ln = std::to_string(h.t) + "\t" + h.call + "\t" + h.body + "\n";
                ok = ok && std::fwrite(ln.data(), 1, ln.size(), f) == ln.size();
            }
            ok = (std::fclose(f) == 0) && ok;
            if (ok) std::rename(tmp.c_str(), histFile_.c_str()); else std::remove(tmp.c_str());
        }
    }
    static bool validRanks_(const std::string& b) {
        // ★ the directory's compact answer: a JSON object, small. Anything else (an error page, a proxy's HTML) is not kept.
        if (b.size() < 2 || b.size() > 16384 || b.front() != '{' || b.back() != '}') return false;
        for (char c : b) if ((unsigned char)c < 0x20 && c != '\n' && c != '\r' && c != '\t') return false;
        return b.find("<") == std::string::npos;
    }

    mutable std::mutex m_;
    SentHook sentHook_;
    Config cfg_;
    std::function<long()> clock_;
    UdpSend udp_;
    HttpPost post_;
    HttpGet get_;
    UdpSocket sock_;
    std::mt19937_64 rng_;
    uint32_t domain_ = 0, seq_ = 0;
    size_t gramsEver_ = 0;
    long started_ = 0, nextFlush_ = 0, lastTemplate_ = 0;
    std::map<std::string, Pending> pending_;
    std::map<std::string, long> recent_;
    std::set<std::string> dropped_;                 ///< ★ beta94 call|band|mode the full queue turned away this batch (≤ kMaxDroppedTracked)
    std::deque<std::pair<long, long>> droppedHourQ_;
    long droppedTotal_ = 0, dropWrittenAt_ = 0;
    std::vector<Spot> wspr_;
    std::set<std::string> wsprKeys_;
    std::deque<std::pair<long, long>> hour_, whour_;
    long lastSent_ = 0, lastErrorAt_ = 0, wLast_ = 0, wErrorAt_ = 0;
    std::string lastError_, wError_;
    std::string statusDir_, label_;
    long ranksDue_ = 0, ranksAt_ = 0;
    std::string ranksBody_, ranksCall_;
    std::deque<Snap> hist_;                         ///< ★★ 12-10 the ranking's history, oldest first (≤ kRankHistMax, 49 h)
    std::string histFile_;
    std::deque<std::pair<long, std::map<std::string, long>>> rateLog_;   ///< ★★ 12-10 whole batches: time, reports by mode
    std::vector<std::string> reportBands_;          ///< ★★ 12-10 this process's background decoding's reported bands
    bool reportBandsSet_ = false;
    std::string peerDir_;
    SentTable sent_;                                ///< ★★ 12-10 the sent-by-band counts (the file's copy when there is one)
    StreamGet statsGet_;                            ///< ★★ 12-10 PSK Reporter's own totals: the fetch, when it is due, the answer
    long statsDue_ = 0;
    OwnStats own_;
    std::string statsFile_;
    std::string sentFile_;
    // the thread
    std::mutex tm_;
    std::condition_variable tcv_;
    bool stop_ = false;
    std::thread th_;
};

/** ★ The setup page's one line, from every radio process's status file in `dir` (written within `maxAgeSec`):
 *  {"on","wsprnet","call","sentHour","droppedHour","lastSent","lastError","wsprHour","wsprLast","wsprError","radios":[…each…]}. */
inline std::string aggregateStatus(const std::string& dir, long now, long maxAgeSec = 2 * 3600) {
    std::vector<std::string> each;
    if (DIR* d = ::opendir(dir.c_str())) {
        while (dirent* e = ::readdir(d)) {
            const std::string n = e->d_name;
            if (n.rfind("spotreport-", 0) != 0 || n.size() < 17 || n.compare(n.size() - 5, 5, ".json") != 0) continue;
            const std::string p = dir + "/" + n;
            struct stat st{};
            if (::stat(p.c_str(), &st) != 0 || st.st_size > 4096) continue;
            if (now - (long)st.st_mtime > maxAgeSec) continue;
            if (FILE* f = std::fopen(p.c_str(), "r")) {
                char buf[4097]; const size_t k = std::fread(buf, 1, 4096, f); std::fclose(f);
                std::string j(buf, k);
                if (!j.empty() && j.front() == '{' && j.back() == '}') each.push_back(j);
            }
        }
        ::closedir(d);
    }
    auto num = [](const std::string& j, const char* k) -> long {
        const std::string key = std::string("\"") + k + "\":";
        const size_t p = j.find(key); return p == std::string::npos ? 0 : std::atol(j.c_str() + p + key.size());
    };
    auto str = [](const std::string& j, const char* k) -> std::string {
        const std::string key = std::string("\"") + k + "\":\"";
        size_t p = j.find(key); if (p == std::string::npos) return "";
        p += key.size(); std::string o;
        while (p < j.size() && j[p] != '"') { if (j[p] == '\\' && p + 1 < j.size()) ++p; o += j[p++]; }
        return o;
    };
    long h = 0, w = 0, dh = 0, last = 0, wlast = 0, errAt = 0, werrAt = 0; bool on = false, wn = false;
    std::string call, err, werr;
    for (const auto& j : each) {
        if (j.find("\"on\":true") != std::string::npos) on = true;
        if (j.find("\"wsprnet\":true") != std::string::npos) wn = true;
        h += num(j, "sentHour"); w += num(j, "wsprHour"); dh += num(j, "droppedHour");
        last = std::max(last, num(j, "lastSent")); wlast = std::max(wlast, num(j, "wsprLast"));
        if (call.empty()) call = str(j, "call");
        const std::string e = str(j, "lastError"); if (!e.empty() && num(j, "lastErrorAt") >= errAt) { err = e; errAt = num(j, "lastErrorAt"); }
        const std::string we = str(j, "wsprError"); if (!we.empty() && num(j, "wsprErrorAt") >= werrAt) { werr = we; werrAt = num(j, "wsprErrorAt"); }
    }
    auto esc = [](const std::string& s) { std::string o; for (char c : s) { if (c == '"' || c == '\\') o += '\\'; if ((unsigned char)c >= 0x20) o += c; } return o; };
    std::string o = "{\"on\":"; o += on ? "true" : "false"; o += ",\"wsprnet\":"; o += wn ? "true" : "false";
    o += ",\"call\":\"" + esc(call) + "\",\"sentHour\":" + std::to_string(h) + ",\"droppedHour\":" + std::to_string(dh) + ",\"lastSent\":" + std::to_string(last);
    o += ",\"lastError\":\"" + esc(err) + "\",\"wsprHour\":" + std::to_string(w) + ",\"wsprLast\":" + std::to_string(wlast);
    o += ",\"wsprError\":\"" + esc(werr) + "\",\"radios\":[";
    for (size_t i = 0; i < each.size(); ++i) { if (i) o += ","; o += each[i]; }
    o += "]}";
    return o;
}

}  // namespace spotreport
}  // namespace vibe
