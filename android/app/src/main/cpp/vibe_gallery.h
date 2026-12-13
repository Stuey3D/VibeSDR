// vibe_gallery.h — THE GALLERY: what the server's decoders heard, kept on disk for anyone to read back (V12, 2026-10-22).
//
// ★★★ WHY (Stuart, 2026-10-22, the night Storm Austen came in): "lets get it up and running so nick can use Navtex
//     overnight". Background decoding (vibe_bgdecode.h) decodes while nobody listens — so its output has to land
//     somewhere a person can read in the morning. And a LISTENER who ran a decoder by hand gets the same: "decodes from a
//     listener who manually ran a decoder are saved to the gallery too" — each item says which it was.
//
// ── What is kept, and when it is written ───────────────────────────────────────────────────────────────────────
//  • NAVTEX: one .txt per MESSAGE, written when it COMPLETES (ZCZC … NNNN) — the same message boundaries the web client
//    and the app draw (src/utils/navtex.ts, ported below as NavtexAsm), so a saved file is what the box showed.
//  • RTTY (continuous): held in RAM and APPENDED every minute or 8 KB, and at once when the decoder stops (a profile
//    switch, a listener arriving, a clean shutdown). One file per UTC day per run, and never more than kRunMaxBytes,
//    so none grows for ever.
//  ★★ NEVER A WRITE PER CHARACTER. A Pi 2's SD card is the target hardware; a decoder printing 6 characters a second
//     must cost a write a minute, not six a second.
//
// ── Bounded ───────────────────────────────────────────────────────────────────────────────────────────────────
//  ★★ The owner sets the size (Setup → Server, beside the free space on the disk) and THAT is the limit: everything is
//     kept until the space is full, then the OLDEST items go first — the newest night's NAVTEX always fits. No item count
//     evicts anything (2026-11-01; the old 5,000-item cap did). The index is append-only and counted inside the space —
//     see "The store" below.
//  ★ Every radio on a machine is its own process (main.cpp), and they share ONE gallery directory — so every change to
//    the index is under an flock() on <dir>/.lock, the same kernel-released lock the decoder slots use.
//
// ── Read-only over HTTP, and path-traversal-proof ─────────────────────────────────────────────────────────────
//  ★★★ A name from the network is only ever looked up: it must be [A-Za-z0-9._-] with no leading dot, AND it must be in
//      the index, AND it is opened O_NOFOLLOW. Three independent refusals; any one of them stops "../config.json".
//  ★★ V12 beta92 WHICH RADIO HEARD IT (vibe_log_radio.h, docs/v12/LOG-RADIO-FILTER.md): every index line this build
//     writes carries "ri":"<radio id>[,…]" — the writer's id, and on a shared item (FUNcube's day log, every radio's) each
//     radio that rewrote it, unioned. The gallery stays ONE for the machine; listJson takes radio= as a VIEW and answers
//     "radios" (the radios the list holds, named). A line with no "ri" (older builds) = unknown, shown under every radio.
//  ★ No location beyond what the decoders printed (a NAVTEX message names its own sea area); the server's own position
//    is never written into an item.
#pragma once
#include <algorithm>
#include <map>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <functional>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "vibe_station_store.h"
#include "vibe_navtex_stations.h"
#include "vibe_gallery_dx.h"         // ★★ b101 an item's DX distance (the gallery's DX key)
#include "vibe_capture_quality.h"   // ★★ beta98 the record's scale edges (the quality filters)

#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace vibe {
namespace gallery {

// ── tiny helpers ────────────────────────────────────────────────────────────────────────────────────────────────
inline std::string jsonEsc(const std::string& s) {
    std::string o; o.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else if (c == '\t') o += "\\t";
        else if (c < 0x20 || c == 0x7f) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o;
}
/** Printable ASCII only, capped — for anything off the air that goes into a TITLE or a file NAME. */
inline std::string printable(const std::string& s, size_t cap) {
    // ★ Bytes ≥ 0x80 pass (our titles carry '·'; an owner's radio label may be in any script) — control characters,
    //   which would break a line of the index or a JSON reader, never do.
    // ★★ beta98 the cut is on a CODE POINT boundary (the Pi 500's DSC title, 11-29, ended in half a "·" — the community
    //   feed and every JSON reader saw invalid UTF-8): a multi-byte character that would pass `cap` is left out whole.
    std::string o;
    for (unsigned char c : s) { if (o.size() >= cap && (c & 0xC0) != 0x80) break; if (c >= 0x20 && c != 0x7f) o += (char)c; }
    if (o.size() > cap) {   // ★ the last character ran past the cap: drop it whole
        size_t k = o.size();
        while (k > 0 && ((unsigned char)o[k - 1] & 0xC0) == 0x80) --k;
        o.resize(k > 0 && (unsigned char)o[k - 1] >= 0xC0 ? k - 1 : std::min(k, cap));
    }
    return o;
}
inline std::string utcStamp(int64_t t, const char* fmt) {
    std::time_t tt = (std::time_t)t; std::tm g{}; gmtime_r(&tt, &g);
    char b[48]; std::strftime(b, sizeof b, fmt, &g); return b;
}
inline int64_t nowUtc() { return (int64_t)std::time(nullptr); }
inline int64_t nowUtcMs() {
    return (int64_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
/** "518.000 kHz" / "14.0740 MHz" — how the item names its frequency. */
inline std::string freqText(double hz) {
    char b[32];
    if (hz < 30e6) std::snprintf(b, sizeof b, "%.3f kHz", hz / 1e3);
    else std::snprintf(b, sizeof b, "%.4f MHz", hz / 1e6);
    return b;
}
/** The value of "key":"…" or "key":number in ONE index line (our own writer's shape — not a general parser). */
inline std::string lineStr(const std::string& l, const char* key) {
    const std::string k = std::string("\"") + key + "\":\"";
    size_t p = l.find(k); if (p == std::string::npos) return "";
    p += k.size();
    std::string o;
    for (size_t i = p; i < l.size(); i++) {
        if (l[i] == '\\' && i + 1 < l.size()) { o += l[i]; o += l[++i]; continue; }
        if (l[i] == '"') return o;
        o += l[i];
    }
    return "";
}
inline double lineNum(const std::string& l, const char* key) {
    const std::string k = std::string("\"") + key + "\":";
    size_t p = l.find(k); if (p == std::string::npos) return 0;
    return std::strtod(l.c_str() + p + k.size(), nullptr);
}

/** ★★★ A RADIO'S SERIAL NEVER REACHES THE GALLERY (Lenovo, 2026-10-22: every item said "SDRplay RSP1A 2235030199" — the
 *  gallery is public, and serials are kept out of public view; the radio URLs were changed to hide them). Each token is
 *  removed wherever it appears, and the spaces it leaves are tidied. */
inline std::string stripTokens(std::string s, const std::vector<std::string>& tokens) {
    for (const auto& t : tokens) {
        if (t.size() < 3) continue;
        for (size_t p; (p = s.find(t)) != std::string::npos;) s.erase(p, t.size());
    }
    std::string o;
    for (char c : s) { if (c == ' ' && (o.empty() || o.back() == ' ')) continue; o += c; }
    while (!o.empty() && (o.back() == ' ' || o.back() == '-' || o.back() == '(')) o.pop_back();
    for (size_t p; (p = o.find(" ()")) != std::string::npos;) o.erase(p, 3);
    return o;
}

// ── What an item is ─────────────────────────────────────────────────────────────────────────────────────────────
struct Meta {
    std::string kind;        ///< "navtex" | "rtty" (phase 2: "wefax", "sstv", "ft8")
    std::string origin;      ///< "background" | "live"
    double      freqHz = 0;  ///< the DIAL the decoder listened through
    std::string mode;        ///< "usb" | "lsb" | …
    std::string decoder;     ///< what ran: "navtex", "rtty", "rtty-auto" …
    std::string profile;     ///< "Profile 1" for background decoding, "" for a listener's
    std::string radio;       ///< this radio's label, for a machine with several
    std::string title;       ///< what the list shows ("Station G · Met warning · #98")
    bool        partial = false;   ///< cut off (a listener arrived, the profile changed) — said, never hidden
    int64_t     utc = 0;     ///< when it began, seconds
    /** ★ Background decoding that ran ON while a listener was here (Stuart, 2026-10-22: "Keep decoding stations still in
     *  range while listeners are on") — read when the item is written, so a message that saw one is marked. */
    std::shared_ptr<std::atomic<bool>> listenerOn;
    /** ★ V12 beta 4: THIS server's position (NaN = none set) — with the dial, what names a NAVTEX station
     *  (vibe_navtex_stations.h). Not written to the index. */
    double      lat = NAN, lon = NAN;
    /** ★ V12 beta 4: stamped (UTC seconds) whenever this meta's decoder writes a new item — the admin page's "last
     *  message 22:53" for a background VFO. */
    std::shared_ptr<std::atomic<int64_t>> lastItemAt;
    /** ★ V12 beta 4: an FT8/FT4 summary's running count — spots and countries so far — for the admin page's live line. */
    std::shared_ptr<std::atomic<uint64_t>> liveSpots, liveCountries;
    /** ★ 2026-10-23: a STANDING card ("last10" — the FT8 summary's rolling last 10 minutes): one per radio, origin,
     *  profile and dial, found again by the next run (Store::adoptSlot). Written to the index as "s". */
    std::string slot;
    /** ★ V12 2026-10-25 (ISM's daily items): the name a DOWNLOAD is saved as — "ISM 433.92 2026-10-25.txt" — written to
     *  the index as "dn". Letters, digits, spaces, '.', '-', '_' and '(' ')' only (downloadSafe), so it cannot break a
     *  Content-Disposition header or name a path. Empty = the item's own file name. */
    std::string dlName;
    /** ★ V12 2026-10-26 (DSC): a position the item is ABOUT — a ship's distress position — for the gallery's map pin
     *  ("plat"/"plon"); NaN = none. And how urgent it is ("lv": 3 distress, 2 urgency, 1 safety; -1 = not said). */
    double pinLat = NAN, pinLon = NAN;
    int level = -1;
    /** ★ V12 2026-11-22: the STATION a picture came from ("Northwood GYA 4610.0 kHz" — a WEFAX-stations VFO's channel),
     *  put in its title by the picture tap. Not written to the index on its own. Empty = none. */
    std::string station;
    /** ★ V12 2026-11-24 METEOR LRPT's MAP OUTLINE (vibe_lrpt_overlay.h): the name of the pass's outline item (kind
     *  "lrptgeo", JSON — the clients draw it over this picture when their MAP OUTLINE toggle is on) as "geo", or why the
     *  pass has none as "gw" (a caption line). Both empty = not attempted (an older build's picture: plain). */
    std::string geo, geoWhy;
    /** ★★ beta98 THE PASS RECORD (vibe_constellation.h PassRecord): the name of the pass's record item (kind "sathealth",
     *  JSON — its health timeline and constellation snapshots, drawn by the item viewer) as "hl". Empty = none. */
    std::string hl;
    /** ★★ beta96 NAVTEX decode quality + SNR (Stuart 11-26): JSON members ALREADY FORMED (",\"nqc\":…") appended to the
     *  index line as they are — navtexQualityJson(). Empty = an older build's message, or no measure: the clients show
     *  nothing for what is not there. */
    std::string qualJson;
    /** ★★ beta98 WAS IT THE SIGNAL OR US? (vibe_capture_quality.h Quality::json): ",\"cq\":{…}" — the SNR, the strip and
     *  OUR capture losses during the item, appended as formed. Empty = an older build's item, or nothing measured. */
    std::string capJson;
};

/** ★★ 12-10 AMATEUR SPOTS (vibe_spot_history.h): a spot SUMMARY card — ft8 / rttyskim hold nothing else; cw / psk also hold
 *  a listener's decoded text runs (listed as before). Rows carry Store::kSpotSum; gallery.json ?nosum=1 leaves them out. */
/** A summary card's title: "<LABEL> HH:MM–HH:MM UTC · …" (hourly) or "<LABEL> last 10 min …" (standing). */
inline bool summaryTitle(const std::string& t) {
    if (t.find(" last 10 min") != std::string::npos) return true;
    const size_t sp = t.find(' ');
    if (sp == std::string::npos || t.size() < sp + 1 + 5 + 3 + 5) return false;
    auto hhmm = [&t](size_t p) { return p + 5 <= t.size() && isdigit((unsigned char)t[p]) && isdigit((unsigned char)t[p + 1]) && t[p + 2] == ':'
                                        && isdigit((unsigned char)t[p + 3]) && isdigit((unsigned char)t[p + 4]); };
    return hhmm(sp + 1) && t.compare(sp + 6, 3, "\xe2\x80\x93") == 0 && hhmm(sp + 9) && t.compare(sp + 14, 4, " UTC") == 0;
}
/** Is this index line a spot summary card? */
inline bool spotSummaryLine(const std::string& kind, const std::string& l) {
    if (kind == "ft8" || kind == "rttyskim") return true;
    if (kind != "cw" && kind != "psk") return false;
    const std::string d = lineStr(l, "d");
    return d == "cwskim" || d == "pskskim" || summaryTitle(lineStr(l, "title"));
}
/** ★★ beta98 the kinds that are DATA for another item, not things to list in "all" (listJson): a METEOR pass's map outline
 *  and a satellite pass's record. */
inline bool dataKind(const std::string& k) { return k == "lrptgeo" || k == "sathealth"; }

// ── Who started a decoder: a listener, or the server on its own ────────────────────────────────────────────────
/* ★★ beta97 (Stuart, Sony beta96, METEOR filter): EVERY Meteor picture read LISTENER — the 02:44 UTC pass too, caught by
 *  the unattended satellite-pass scheduler with nobody connected. The pass starts its decoder through the very attach a
 *  listener's SATELLITE pick uses (satAttach → the shared DecoderHost), and that host's gallery tap is made when the
 *  decoder starts, from the host's Env — which only knew listeners, so it wrote "live" whoever had asked.
 *  The tap is made ON THE THREAD THAT STARTS THE DECODER (DecoderHost::start → Env::tap, synchronously), so the server's
 *  own start says so for exactly that call: an UnattendedStart in scope → the tap's Meta reads "background" (the gallery's
 *  BACKGROUND, as background decoding's items) and names the work in its profile. Nothing else changes: a listener who
 *  joins the pass's decoder later joins the pass's item; a listener's own pick is still LISTENER. */
inline const char*& unattendedStartWho() { static thread_local const char* who = nullptr; return who; }
/** In scope while the SERVER (not a listener) starts a decoder: `who` is the profile its items carry ("Satellite pass"). */
struct UnattendedStart {
    explicit UnattendedStart(const char* who) : prev_(unattendedStartWho()) { unattendedStartWho() = who ? who : ""; }
    ~UnattendedStart() { unattendedStartWho() = prev_; }
    UnattendedStart(const UnattendedStart&) = delete;
    UnattendedStart& operator=(const UnattendedStart&) = delete;
private:
    const char* prev_;
};
/** ★★ b101 LIVE NOW (vibe_gallery_live.h): who hears of an item Store::add writes ON THIS THREAD — the live view's tee sets
 *  it around its forwarded call to a gallery tap, so a chart or message the tap has just saved is matched to the live item it
 *  was. Null (everywhere else) = nobody; nothing changes for any other writer. */
inline std::vector<std::string>*& addedNames() { static thread_local std::vector<std::string>* v = nullptr; return v; }
/** ★★★ b102 LATE NAMES (Stuart 12-06: an SSTV came in live, he watched it, then "Reception stopped and it was not kept" —
 *  and it WAS in the gallery). b101-bg-stall moved a background picture's save off the decode thread (the TapFinisher),
 *  where addedNames is not listened to, so the live item heard nothing and called itself not kept a moment before the save
 *  landed. Now the tap numbers each save it hands over (`posted`), the finisher reports what came of it (the name, or ""
 *  when it was dropped), and the live view's item waits for THAT save's word — whichever side arrives first. */
struct LateNames {
    std::mutex m;
    uint64_t posted = 0;                                                     ///< saves handed to the finisher (this tee's)
    std::map<uint64_t, std::function<void(const std::string&)>> waiting;   ///< save № → its live item's answer
    std::map<uint64_t, std::string> early;                                  ///< saves that finished before anyone waited
    /** The finisher thread: save `seq` came to `name` ("" = not kept). */
    void report(uint64_t seq, const std::string& name) {
        std::function<void(const std::string&)> f;
        {
            std::lock_guard<std::mutex> lk(m);
            auto it = waiting.find(seq);
            if (it == waiting.end()) {
                early[seq] = name;
                while (early.size() > 32) early.erase(early.begin());   // ★ a save nobody is watching for: forgotten, bounded
                return;
            }
            f = std::move(it->second); waiting.erase(it);
        }
        f(name);
    }
    /** The live view: call `f` with save `seq`'s outcome — now when it is already known, else when it comes. */
    void await(uint64_t seq, std::function<void(const std::string&)> f) {
        std::string name; bool known = false;
        {
            std::lock_guard<std::mutex> lk(m);
            auto it = early.find(seq);
            if (it != early.end()) { name = it->second; early.erase(it); known = true; }
            else waiting[seq] = std::move(f);
        }
        if (known) f(name);
    }
    uint64_t postedNow() { std::lock_guard<std::mutex> lk(m); return posted; }
};
/** Who hears of a save handed off THIS thread (set by the live view's tee around its forwarded call, like addedNames). */
inline std::shared_ptr<LateNames>*& lateNames() { static thread_local std::shared_ptr<LateNames>* v = nullptr; return v; }
/** A decoder tap's origin for a start on THIS thread: "background" inside an UnattendedStart (its profile filled in),
 *  else "live" — a listener's. */
inline void stampStartOrigin(Meta& m) {
    if (const char* who = unattendedStartWho()) { m.origin = "background"; m.profile = who; }
    else m.origin = "live";
}

/** What a download name may hold (Meta::dlName). Anything else is dropped. */
inline std::string downloadSafe(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (o.size() >= 100) break;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '.' || c == '-'
            || c == '_' || c == '(' || c == ')') o += (char)c;
    }
    while (!o.empty() && (o[0] == '.' || o[0] == ' ')) o.erase(0, 1);
    return o;
}

// ── The store ───────────────────────────────────────────────────────────────────────────────────────────────────
// ★★★ THE INDEX IS APPEND-ONLY, AND NEVER HELD WHOLE IN RAM (2026-11-01, the Lenovo: "5000 items on this server · 9.7 MB"
//     whatever the filter — the old 5,000-item cap was throwing NAVTEX history away long before the owner's 100 MB).
//     index.jsonl is one JSON line per change, only ever APPENDED:
//       • an item:        {"f":"…","k":"navtex",…}                  (add / create)
//       • a replacement:  the item's whole line again, ending ,"re":1}  — the item's NEW line where it stands (retag,
//                         replace) — or ,"re":2}  — and it moves to the newest (replace toNewest, the rolling cards)
//       • a removal:      {"x":"<file name>"}                        (eviction)
//     What is live is worked out by reading the file through ONCE, in 64 KB pieces, into a COMPACT TABLE (Cache): 16
//     bytes an item — the line's offset and length, a hash of the name, its kind and its bytes — never the lines. A
//     page is then the table walked newest first and ONE pread() per item shown. A change by any process on the box is
//     an append, so the table reads just the new tail; a rewrite (compaction, the serial redaction) is a new inode, so
//     it reads the file again. And every kRefreshSec it reads it all again anyway, for files grown or deleted behind it.
//     ★ Compaction: when the dead lines (old versions, removals, removed items' lines) pass reserve() — an eighth of
//       the live index — the file is rewritten, streamed line by line under the lock, with only the live lines.
//     ★ Measured (vibeserver/bench-gallery.cpp, Mac, -O2; a Pi 2 is perhaps 10–20× slower): ~217 bytes an item on
//       disk, 16 in RAM. 5k / 50k / 200k items: peak RSS 3.2 / 4.9 / 10.3 MB; the first list (the whole index read)
//       10 / 104 / 385 ms, then a page 0.07 ms at any size; a full gallery's add (evicting one) 0.2 / 0.3 / 0.9 ms.
//       The old store at its 5k cap: 15 MB, and 10.6 ms an add (the index read, every file stat'ed, rewritten).
//  ★★★ THE OWNER'S SIZE IS THE LIMIT (Stuart, 2026-11-01: "we dont want a hard limit of 5000 items, we want the limit
//      to be the assigned space"). The gallery keeps everything until the assigned space is full, then the oldest go
//      first — and the space counts the index file itself, not just the items. kMaxItems (1,000,000) is NOT a limit:
//      it is a backstop against a corrupt or runaway index that normal use never reaches (a 100 MB gallery of ~2 KB
//      NAVTEX texts is ~50,000 items), and hitting it is logged loudly.
//  ★★ FAIR EVICTION: oldest first, but never a kind below its newest kKindFloor items while anything else can go — a
//     night of NAVTEX texts cannot push out the last WEFAX charts. Only when everything left is at its floor does the
//     oldest go regardless (the size limit is the owner's, and it holds).
/* ★★★ THE HANDHELD'S CARD LAYOUT (R36S, docs/v12/R36S-HANDHELD-IMAGE.md §0.1 "The card", 2026-11-05).
 *  A server keeps its flat gallery directory exactly as it was. On the handheld the ITEMS go to the owner's exFAT card,
 *  one folder per decoder, named for a person — "Gallery/NAVTEX/2026-11-05 1423 - 518.000 kHz NAVTEX.txt" — while the
 *  INDEX (index.jsonl, the lock, side stores) stays in the engine's own data directory on the root file system: it is
 *  written a line at a time, which a FAT file system without a journal is the worst place for.
 *  ★★ EVERY ITEM WRITE IS A TEMP FILE + RENAME there (Stuart: "the safest option") — an append included: the run is
 *     copied, extended and renamed over itself (a run file is ≤ kRunMaxBytes, written once a minute).
 *  ★ Set ONCE, before any writer starts (main.cpp, handheld profile); off = every line below behaves as before.
 *  ★ A name in this layout is "FOLDER/file name.ext" — exactly one '/', the folder [A-Z0-9-], the file FAT-safe. */
struct CardLayout { bool on = false; std::string files; };
inline CardLayout& cardLayout() { static CardLayout c; return c; }
/** "NAVTEX", "ADS-B", "DAB-SLIDES" … — a decoder's folder on the card. */
inline std::string cardFolder(const std::string& kind) {
    static const char* const map[][2] = { {"ft8","FT8"}, {"spots","FT8"}, {"adsb","ADS-B"}, {"dabslide","DAB-SLIDES"},
                                          {"dab","DAB-SLIDES"}, {"sitora","SITOR-A"}, {"cwskim","CW"}, {"pskskim","PSK"} };
    for (auto& m : map) if (kind == m[0]) return m[1];
    std::string o;
    for (unsigned char c : kind) {
        if (c >= 'a' && c <= 'z') o += (char)(c - 32);
        else if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-') o += (char)c;
    }
    if (o.size() > 24) o.resize(24);
    return o.empty() ? "OTHER" : o;
}
/** ★ FAT-safe: none of : \ / * ? " < > |, no control characters, no leading/trailing dot or space. */
inline std::string cardSafe(const std::string& in, size_t cap) {
    std::string o;
    for (unsigned char c : in) {
        if (c < 0x20 || c == 0x7F) continue;
        char r = (char)c;
        if (c == ':') r = '.'; else if (c == '/' || c == '\\' || c == '|') r = '-';
        else if (c == '*' || c == '?' || c == '"' || c == '<' || c == '>') continue;
        if (r == ' ' && (o.empty() || o.back() == ' ')) continue;
        o += r;
    }
    while (!o.empty() && (o.back() == ' ' || o.back() == '.')) o.pop_back();
    while (!o.empty() && (o.front() == ' ' || o.front() == '.')) o.erase(0, 1);
    if (o.size() > cap) { size_t k = cap; while (k > 0 && ((unsigned char)o[k] & 0xC0) == 0x80) k--; o.resize(k); }
    while (!o.empty() && (o.back() == ' ' || o.back() == '.')) o.pop_back();
    return o;
}
inline bool cardSegmentOk(const std::string& n) {
    if (n.empty() || n.size() > 200 || n[0] == '.' || n.find("..") != std::string::npos || n.back() == ' ' || n.back() == '.') return false;
    for (unsigned char c : n) {
        if (c < 0x20 || c == 0x7F) return false;
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return false;
    }
    return true;
}

/** ★★ b101 THIS SERVER'S PLACE for the DX distance (vibe_gallery_dx.h) — the receiver position the owner set (Setup's
 *  locator; LocalSdrShim::setReceiverPosition → Store::setHome). One per process, as the gallery's Store is. NaN = not
 *  set: nothing is measured (a WEFAX chart says no distance rather than one from nowhere). */
struct Home { std::atomic<double> lat{NAN}, lon{NAN}; };
inline Home& home() { static Home h; return h; }
/** ★★ b101 Store::View — the DX key, the search and furthest-first (defined out here so its defaults can be used as a
 *  default argument inside Store). */
struct ListView {
    int dxMin = 0;
    std::vector<std::string> words;   ///< lower-case, from Store::findWords()
    bool sortDx = false;
    /** ★★ 12-13 STRONGEST FIRST (?sort=snr — Stuart: "I am having to scroll to find the ones with a decent image"): by the
     *  record's mean SNR over what its decoder needs (Row::q10), best first; newest first among equals; no record last. */
    bool sortSnr = false;
    bool any() const { return dxMin > 0 || !words.empty() || sortDx || sortSnr; }
};

class Store {
public:
    /* ★★ beta98 THE QUALITY FILTERS (gallery.json ?complete=1 &clean=1 &q=good|moderate|poor) — a table row's bits beside kDead / kSlot:
     *  from the line's "partial" and its record ("cq": the SNR on its own scale, OUR losses), so a filtered page reads nothing. */
    static constexpr uint8_t kPartial = 4, kSnr = 8, kAmber = 16, kGreen = 32, kOurs = 64;
    static constexpr uint8_t kSpotSum = 128;   ///< ★★ 12-10 a spot summary card (spotSummaryLine) — ?nosum=1 leaves it out
    static constexpr size_t   kMaxItems    = 1000000;           // ★ a BACKSTOP only (logged if hit): the SIZE governs
    static constexpr size_t   kKindFloor   = 50;                // ★ each kind keeps its newest 50 while anything else can go
    static constexpr uint64_t kRunMaxBytes = 1024 * 1024;       // ★ one RTTY run file — then a new one
    static constexpr uint64_t kDefaultLimit = 100ull * 1024 * 1024;
    static constexpr int      kRefreshSec  = 3600;              // ★ the whole index re-read at most this often

    void setDir(const std::string& d) {
        std::lock_guard<std::mutex> lk(m_);
        dir_ = d;
        if (!dir_.empty()) { ::mkdir(dir_.c_str(), 0755); if (::access(dir_.c_str(), W_OK | X_OK) != 0) dir_.clear(); }
    }
    std::string dir() const { std::lock_guard<std::mutex> lk(m_); return dir_; }
    /** ★★ b101 the receiver's place (home()) — a new one re-reads the table, so items saved before a place was set (or an
     *  older build's, with no "dx" in their line) are measured from it. An item that carries its own "dx" keeps it: the
     *  distance it was heard over (a server on tour moves; what it heard does not). */
    void setHome(double lat, double lon) {
        Home& h = home();
        const double ola = h.lat.load(), olo = h.lon.load();
        if ((ola == lat || (std::isnan(ola) && std::isnan(lat))) && (olo == lon || (std::isnan(olo) && std::isnan(lon)))) return;
        h.lat.store(lat); h.lon.store(lon);
        std::lock_guard<std::mutex> ck(cacheMtx_);
        cache_.valid = false;
    }
    /* ★★ b101 THE DX KEY AND THE SEARCH (Stuart 12-04: "add a DX button") — views beside kind / radio / since / quality:
     *  `dxMin` (gallery.json ?dx=<km>) only items whose transmitter was at least that far (the table's dx; 0 = off),
     *  `find` (?find=<words>) only items whose title, frequency or WEFAX station's country hold EVERY word (any case),
     *  `sortDx` (?sort=dx) furthest first (newest first among equals). The delete's sweep reads the same view. */
    using View = ListView;
    /** "Tokyo  7795" → {"tokyo","7795"}: lower-case ASCII, split on spaces, at most 6 words of 40 bytes, 80 in all. */
    static std::vector<std::string> findWords(const std::string& q) {
        std::vector<std::string> w; std::string cur;
        const std::string in = q.substr(0, 80);
        for (size_t i = 0; i <= in.size(); i++) {
            const char c = i < in.size() ? in[i] : ' ';
            if (c == ' ' || c == '\t' || c == '+') { if (!cur.empty() && w.size() < 6) w.push_back(cur.substr(0, 40)); cur.clear(); continue; }
            if ((unsigned char)c < 0x20 || c == 0x7f) continue;
            cur += (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
        }
        return w;
    }
    /** Does an index line hold every search word? Its title (as the index holds it), its frequency in the gallery's words
     *  ("7793.100 kHz") and in kHz to a tenth ("7793.1"), and a WEFAX chart's station country ("Japan"). */
    static bool findOk(const std::string& l, const std::vector<std::string>& words) {
        if (words.empty()) return true;
        const double hz = lineNum(l, "hz");
        const std::string title = lineStr(l, "title");
        std::string hay = title;
        if (hz > 0) { char b[32]; std::snprintf(b, sizeof b, " %.1f ", hz / 1e3); hay += " " + freqText(hz) + b; }
        if (lineStr(l, "k") == "wefax") if (const auto* st = gallerydx::wefaxStation(title, hz)) hay += std::string(" ") + st->country;
        for (auto& c : hay) if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        for (const auto& w : words) if (hay.find(w) == std::string::npos) return false;
        return true;
    }
    /** 0 = the gallery keeps nothing (saving is off); the owner's figure otherwise. */
    void setLimitBytes(uint64_t b) { std::lock_guard<std::mutex> lk(m_); limit_ = b; }
    uint64_t limitBytes() const { std::lock_guard<std::mutex> lk(m_); return limit_; }
    /** ★ Test seam: the backstop (kMaxItems unless a test lowers it). */
    void setMaxItems(size_t n) { std::lock_guard<std::mutex> lk(m_); maxItems_ = n ? n : kMaxItems; }
    void setRadioLabel(const std::string& r) { std::lock_guard<std::mutex> lk(m_); radio_ = stripTokens(printable(r, 60), redact_); }
    /** ★★★ The machine's radio SERIALS: never written into an item, and stripped from any item an older build wrote
     *  (the index is rewritten once, here, under the lock — streamed line by line, never read whole). */
    void setRedact(const std::vector<std::string>& serials) {
        std::string dir;
        { std::lock_guard<std::mutex> lk(m_); redact_.clear(); for (auto& t : serials) if (t.size() >= 3) redact_.push_back(t);
          radio_ = stripTokens(radio_, redact_); dir = dir_; }
        if (dir.empty() || serials.empty()) return;
        Lock fl(dir);
        const std::string tmp = dir + "/index.jsonl.tmp";
        FILE* out = std::fopen(tmp.c_str(), "w");
        if (!out) return;
        bool changed = false, okw = true;
        eachLine(dir, [&](uint64_t, const std::string& l) {
            const std::string c = redactLine(l);
            if (c != l) changed = true;
            okw = okw && std::fwrite(c.data(), 1, c.size(), out) == c.size() && std::fputc('\n', out) != EOF;
        });
        okw = (std::fclose(out) == 0) && okw;
        if (changed && okw) ::rename(tmp.c_str(), (dir + "/index.jsonl").c_str());
        else ::unlink(tmp.c_str());
    }
    std::string radioLabel() const { std::lock_guard<std::mutex> lk(m_); return radio_; }
    bool enabled() const { std::lock_guard<std::mutex> lk(m_); return !dir_.empty() && limit_ > 0; }

    /** ★★★ THE ONLY NAMES THIS WILL EVER SERVE OR TOUCH. Our writer makes nothing else. */
    static bool safeName(const std::string& n) {
        if (cardLayout().on) {
            // ★ The card's "FOLDER/file" — one separator, a folder of our own making, a FAT-safe file name.
            const size_t sl = n.find('/');
            if (sl == std::string::npos || sl == 0 || n.find('/', sl + 1) != std::string::npos) return false;
            const std::string folder = n.substr(0, sl), file = n.substr(sl + 1);
            if (folder.size() > 24) return false;
            for (unsigned char c : folder) if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-')) return false;
            return cardSegmentOk(file);
        }
        if (n.empty() || n.size() > 128 || n[0] == '.' || n == "index.jsonl") return false;
        for (unsigned char c : n)
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'))
                return false;
        return n.find("..") == std::string::npos;
    }

    /** A complete item (a NAVTEX message, later a picture). @return its file name, or "" when not saved. */
    std::string add(const Meta& m, const std::string& ext, const std::string& body) {
        std::string dir; uint64_t limit; std::string radio;
        { std::lock_guard<std::mutex> lk(m_); dir = dir_; limit = limit_; radio = radio_; }
        if (dir.empty() || limit == 0) return "";
        Lock fl(dir);
        const std::string name = newName(m, ext);
        if (!writeFile(itemPath(dir, name), body, false)) return "";
        appendIndex(dir, m, name, radio, vibe::logradio::mine());
        evictLocked(dir, limit, std::set<std::string>{ name });
        if (auto* v = addedNames()) v->push_back(name);   // ★★ b101 LIVE NOW: the live item becomes this one
        return name;
    }
    /** An item written in pieces (an RTTY run): created with its first text. */
    std::string create(const Meta& m, const std::string& ext, const std::string& first) {
        std::string dir; uint64_t limit; std::string radio;
        { std::lock_guard<std::mutex> lk(m_); dir = dir_; limit = limit_; radio = radio_; }
        if (dir.empty() || limit == 0) return "";
        Lock fl(dir);
        const std::string name = newName(m, ext);
        if (!writeFile(itemPath(dir, name), first, false)) return "";
        appendIndex(dir, m, name, radio, vibe::logradio::mine());
        { std::lock_guard<std::mutex> lk(m_); open_.insert(name); }
        evictLocked(dir, limit, openNames());
        return name;
    }
    /** More of an item made by create(). False when it is gone (evicted, or the owner cleared the folder) — the caller
     *  starts a new one. */
    bool append(const std::string& name, const std::string& text) {
        if (!safeName(name)) return false;
        std::string dir; uint64_t limit;
        { std::lock_guard<std::mutex> lk(m_); dir = dir_; limit = limit_; }
        if (dir.empty() || limit == 0) return false;
        Lock fl(dir);
        struct stat st{};
        if (::stat(itemPath(dir, name).c_str(), &st) != 0) return false;
        if (!writeFile(itemPath(dir, name), text, true)) return false;
        {   // ★ the table's bytes follow the run as it grows (no index line is written for an append)
            std::lock_guard<std::mutex> ck(cacheMtx_);
            if (refresh(dir)) {
                const long i = findLive(dir, name, /*fromNewest=*/true);
                if (i >= 0) { Row& r = cache_.rows[(size_t)i]; const uint64_t nb = (uint64_t)st.st_size + text.size();
                              setBytes(r, nb); }
            }
        }
        evictLocked(dir, limit, openNames());
        return true;
    }
    /** ★★★ beta97 A FEW BYTES OF AN ITEM REWRITTEN IN PLACE at `offset` (a WAV header's sizes, once its data is complete —
     *  the satellite skimmer's kept IQ). Never on the handheld's card (every write there is a temp file + rename; the
     *  kept IQ is not offered there). False when the item is gone. */
    bool patch(const std::string& name, uint64_t offset, const std::string& bytes) {
        if (!safeName(name) || cardLayout().on || bytes.empty()) return false;
        std::string dir;
        { std::lock_guard<std::mutex> lk(m_); dir = dir_; }
        if (dir.empty()) return false;
        Lock fl(dir);
        const int fd = ::open(itemPath(dir, name).c_str(), O_WRONLY | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) return false;
        const bool okw = ::pwrite(fd, bytes.data(), bytes.size(), (off_t)offset) == (ssize_t)bytes.size();
        ::close(fd);
        return okw;
    }
    /** ★★ V12 beta 4: an item REWRITTEN IN PLACE (the FT8 summary's last-10-minutes card: one card, not one per
     *  rewrite). The file is replaced whole (tmp + rename, so a reader never sees half of it) and its new index line is
     *  APPENDED (",\"re\":1" — it takes the item's place in the list). False when it is gone (evicted, the folder
     *  cleared) — the caller starts a new one. */
    /** `toNewest`: the item also MOVES to the newest (",\"re\":2"), so the card lists first (the rolling FT8 card).
     *  ★ The cost of a replace: the file, and ONE index line appended (~300 bytes) — never the index rewritten. */
    bool replace(const std::string& name, const Meta& m, const std::string& body, bool toNewest = false) {
        if (!safeName(name)) return false;
        std::string dir; uint64_t limit; std::string radio;
        { std::lock_guard<std::mutex> lk(m_); dir = dir_; limit = limit_; radio = radio_; }
        if (dir.empty() || limit == 0) return false;
        Lock fl(dir);
        bool listed;
        std::string ri;   // ★ beta92: the radios its current line names, and this one
        { std::lock_guard<std::mutex> ck(cacheMtx_); listed = refresh(dir) && liveRadiosLocked(dir, name, ri); }
        struct stat st{};
        if (!listed || ::stat(itemPath(dir, name).c_str(), &st) != 0) return false;
        ri = vibe::logradio::unionIds(ri, vibe::logradio::mine());
        const std::string tmpf = tempPath(dir, name);
        if (!writeFile(tmpf, body, false) || ::rename(tmpf.c_str(), itemPath(dir, name).c_str()) != 0) { ::unlink(tmpf.c_str()); return false; }
        appendLine(dir, indexLine(m, name, radio, toNewest ? 2 : 1, ri));
        if (m.lastItemAt) m.lastItemAt->store(nowUtc(), std::memory_order_relaxed);
        evictLocked(dir, limit, openNames());
        return true;
    }
    /** The run is finished: it may now be evicted like anything else. */
    void close(const std::string& name) { std::lock_guard<std::mutex> lk(m_); open_.erase(name); }
    /** ★★ V12 2026-11-02: a side store grew (sideBytes — the AIS ship store): the oldest items go until the gallery fits
     *  the owner's space again. The same eviction an add runs, with nothing new to keep. */
    void fit() {
        std::string dir; uint64_t limit;
        { std::lock_guard<std::mutex> lk(m_); dir = dir_; limit = limit_; }
        if (dir.empty() || limit == 0) return;
        Lock fl(dir);
        evictLocked(dir, limit, openNames());
    }
    /** ★ 2026-10-23: the standing card for `m.slot` on this radio, origin, profile and dial — the newest if a crash left
     *  more than one — HELD OPEN (never evicted) until close(). "" when there is none (the caller creates it). */
    /** `anyOrigin` (ISM's daily log and summary, 2026-10-25: "one file per UTC day per band"): background decoding and
     *  a listener write into the SAME day's item, so its origin is not part of what finds it. */
    /** `anyWriter` (V12 beta91, FUNcube's day log and pass files — Stuart: "all radios on same server should feed the same
     *  log for the satellite, it is the same satellite after all"): nor the profile, nor the dial, nor the RADIO — every
     *  radio process on the box, background or listener, writes into the same item; the slot alone (which names the
     *  satellite and the day / pass) finds it. Implies anyOrigin. The caller serialises find-or-create across processes. */
    std::string adoptSlot(const Meta& m, bool anyOrigin = false, bool anyWriter = false) {
        if (anyWriter) anyOrigin = true;
        if (m.slot.empty()) return "";
        std::string dir, radio;
        { std::lock_guard<std::mutex> lk(m_); dir = dir_; radio = radio_; }
        if (dir.empty()) return "";
        std::string found;
        {
            Lock fl(dir, /*shared=*/true);
            std::lock_guard<std::mutex> ck(cacheMtx_);
            if (!refresh(dir)) return "";
            char hz[32]; std::snprintf(hz, sizeof hz, "%.0f", m.freqHz);
            const int fd = openIndex(dir);
            std::string l;
            for (size_t i = cache_.rows.size(); i-- > cache_.firstLive && fd >= 0;) {   // ★ newest first: the first match
                const Row& r = cache_.rows[i];
                if ((r.flags & (kDead | kSlot)) != kSlot || !lineAt(fd, r, l)) continue;
                if (lineStr(l, "s") == jsonEsc(m.slot) && lineStr(l, "k") == jsonEsc(m.kind) && (anyOrigin || lineStr(l, "o") == jsonEsc(m.origin))
                    && (anyWriter || (lineNum(l, "hz") == std::strtod(hz, nullptr) && lineStr(l, "p") == jsonEsc(printable(m.profile, 40))
                                      && lineStr(l, "r") == jsonEsc(radio)))) { found = lineStr(l, "f"); break; }
            }
            if (fd >= 0) ::close(fd);
            struct stat st{};
            if (!found.empty() && (!safeName(found) || ::stat(itemPath(dir, found).c_str(), &st) != 0)) found.clear();
        }
        if (!found.empty()) { std::lock_guard<std::mutex> lk(m_); open_.insert(found); }
        return found;
    }
    /** ★ One field of an item's index line ("o", "title" …), as the index holds it (JSON-escaped). "" if absent. */
    std::string field(const std::string& name, const char* key) const {
        std::string l;
        return liveLine(name, l) ? lineStr(l, key) : "";
    }
    /** ★ beta92 a numeric field of an item's index line ("t", "hz"); 0 if absent. */
    double fieldNum(const std::string& name, const char* key) const {
        std::string l;
        return liveLine(name, l) ? lineNum(l, key) : 0;
    }
    /** ★ An item's index line rewritten from `m` where it stands — its file untouched (ISM's daily log, whose origin
     *  becomes "both" the first time the other side writes into it). False when it is gone. One line appended. */
    bool retag(const std::string& name, const Meta& m) {
        if (!safeName(name)) return false;
        std::string dir, radio;
        { std::lock_guard<std::mutex> lk(m_); dir = dir_; radio = radio_; }
        if (dir.empty()) return false;
        Lock fl(dir);
        std::string ri;
        { std::lock_guard<std::mutex> ck(cacheMtx_); if (!refresh(dir) || !liveRadiosLocked(dir, name, ri)) return false; }
        return appendLine(dir, indexLine(m, name, radio, 1, vibe::logradio::unionIds(ri, vibe::logradio::mine())));
    }
    /** ★ The items a writer in THIS process holds open (create / adoptSlot, until close) — a migration leaves them be. */
    std::set<std::string> heldOpen() const { return openNames(); }
    /** ★ V12 2026-11-04 (the NDB clean-up, vibe_ndb_gallery_clean.h): the live items of one kind, OLDEST FIRST — their
     *  names only (~40 bytes each), so a migration can then read and rewrite them one at a time. */
    std::vector<std::string> names(const std::string& kind) const {
        std::vector<std::string> out;
        const std::string dir = this->dir();
        if (dir.empty()) return out;
        Lock fl(dir, true);
        std::lock_guard<std::mutex> ck(cacheMtx_);
        if (!refresh(dir)) return out;
        int want = -1;
        for (size_t k = 0; k < cache_.kinds.size(); k++) if (cache_.kinds[k] == kind) want = (int)k;
        if (want < 0) return out;
        const int fd = openIndex(dir);
        if (fd < 0) return out;
        std::string l;
        for (size_t i = cache_.firstLive; i < cache_.rows.size(); i++) {
            const Row& r = cache_.rows[i];
            if ((r.flags & kDead) || r.kind != (uint8_t)want || !lineAt(fd, r, l)) continue;
            const std::string f = lineStr(l, "f");
            if (safeName(f)) out.push_back(f);
        }
        ::close(fd);
        return out;
    }
    /* ── ★★★ b101 THE OWNER'S CLEAN-UP (Mac Ha, Discord 12-03: "delete unwanted/bad Meteor images, without affecting whoever
     *  is listening or the background decoding"; Stuart: the landing page's ADMIN unlocks it). POST /vibeserver/gallery/delete
     *  (local_sdr_shim.cpp) is the only caller, behind the admin proof. ──────────────────────────────────────────────────
     *  ★★ THE SAME ROAD AS EVICTION: the file unlinked, ONE {"x":name} line appended for it (batched — one write per 64 KB
     *     of removals, never one per item: a Pi's SD card), the row killed in this process's table. Every other process on
     *     the box (each radio, the front door) reads the appended tail on its next look and drops the item too, so every
     *     listener's gallery, the NAVTEX map's index (it keys on the live set) and the per-kind counts follow.
     *  ★★ A NAME IS ONLY EVER LOOKED UP: safeName() first (refused names are counted, never touched), then it must be a
     *     LIVE row of the index. Nothing outside the index can be named, so "../config.json" removes nothing.
     *  ★ A removed picture's COMPANIONS go with it — its METEOR map outline ("geo") and its pass record ("hl") — but only
     *    when no remaining item still names them (one pass's channels and composite share one outline).
     *  ★ An item a writer still holds open (an RTTY run, a day log) may be removed: every writer already treats "gone" as
     *    "start a new one" (append / replace return false), exactly as when the owner empties the folder by hand. */
    struct RemoveResult {
        size_t removed = 0;      ///< items removed (the ones asked for)
        size_t companions = 0;   ///< outlines / pass records removed with them
        size_t missing = 0;      ///< safe names that are not (or no longer) in the index
        size_t refused = 0;      ///< names that failed safeName() — never looked up
        uint64_t bytes = 0;      ///< bytes freed (items + companions)
        std::vector<std::string> names;   ///< what was removed, companions included (for the log)
        std::vector<std::string> kinds;   ///< each removed name's kind, same order
    };
    RemoveResult remove(const std::vector<std::string>& asked) {
        RemoveResult res;
        std::string dir; uint64_t limit;
        { std::lock_guard<std::mutex> lk(m_); dir = dir_; limit = limit_; }
        std::set<std::string> want;
        for (const auto& n : asked) { if (safeName(n)) want.insert(n); else res.refused++; }
        if (dir.empty() || want.empty()) { res.missing = want.size(); return res; }
        Lock fl(dir);
        std::lock_guard<std::mutex> ck(cacheMtx_);
        if (!refresh(dir)) { res.missing = want.size(); return res; }
        std::string tomb;
        std::set<std::string> comp;
        removeLocked(dir, want, tomb, res, &comp, false);
        res.missing = want.size();   // ★ what removeLocked did not find
        if (!comp.empty() && cache_.valid) {
            // ★ a companion stays while any remaining item still names it (one outline for a whole pass)
            const int fd = openIndex(dir);
            std::string l;
            for (size_t i = cache_.firstLive; fd >= 0 && i < cache_.rows.size() && !comp.empty(); i++) {
                const Row& r = cache_.rows[i];
                if ((r.flags & kDead) || !lineAt(fd, r, l)) continue;
                if (l.find(",\"geo\":\"") != std::string::npos) comp.erase(lineStr(l, "geo"));
                if (l.find(",\"hl\":\"") != std::string::npos) comp.erase(lineStr(l, "hl"));
            }
            if (fd >= 0) ::close(fd);
            if (!comp.empty()) removeLocked(dir, comp, tomb, res, nullptr, true);
        }
        if (!tomb.empty()) appendTombs(dir, tomb);
        if (cache_.valid && cache_.parsed > cache_.liveIdx + reserve(limit)) compactLocked(dir);
        { std::lock_guard<std::mutex> lk(m_); for (const auto& n : res.names) open_.erase(n); }
        return res;
    }
    /** ★★★ b101 the names a FILTERED delete ("DELETE ALL SHOWN") removes: exactly listJson's view — kind ("" = all, data
     *  items hidden as there), radio, sinceSec, the quality bits — plus `untilT` (> 0: only items whose time is at or before
     *  it, so an item saved after the owner saw the count is never swept up; a row with no time is listed under ALL and
     *  goes with it). Newest first, at most `cap`; `total` (if given) = how many match in all, `bytes` their size. */
    std::vector<std::string> matching(const std::string& kind, const std::string& radio, long sinceSec, uint8_t need, uint8_t none,
                                      int64_t untilT, size_t cap, size_t* total = nullptr, uint64_t* bytes = nullptr,
                                      const View& view = View()) const {
        std::vector<std::string> out;
        if (total) *total = 0;
        if (bytes) *bytes = 0;
        if (sinceSec < 0 || sinceSec > 400L * 86400) sinceSec = 0;
        const int64_t cutoff = sinceSec ? nowUtc() - sinceSec : 0;
        const std::string dir = this->dir();
        if (dir.empty()) return out;
        Lock fl(dir, true);
        std::lock_guard<std::mutex> ck(cacheMtx_);
        if (!refresh(dir)) return out;
        const Cache& c = cache_;
        int want = -2;
        if (!kind.empty()) { want = -1; for (size_t k = 0; k < c.kinds.size(); k++) if (c.kinds[k] == kind) want = (int)k; }
        if (want == -1) return out;
        uint32_t rbit = 0; bool rfilter = false;
        if (vibe::logradio::validId(radio)) {
            rfilter = true;
            for (size_t b = 0; b < c.rids.size(); b++) if (c.rids[b] == radio) rbit = 1u << b;
        }
        const int fd = (cap || !view.words.empty()) ? openIndex(dir) : -1;
        if (!view.words.empty() && fd < 0) return out;   // ★ a search that cannot read the titles matches nothing, never all
        std::string l;
        size_t n = 0; uint64_t nb = 0;
        for (size_t i = c.rows.size(); i-- > c.firstLive;) {
            const Row& r = c.rows[i];
            if ((r.flags & kDead) || (want >= 0 && r.kind != want)) continue;
            if (want == -2 && dataKind(c.kinds[r.kind])) continue;
            if (rfilter && r.radios && !(r.radios & rbit)) continue;
            if (cutoff && !(r.t && (int64_t)r.t >= cutoff)) continue;
            if (untilT > 0 && r.t && (int64_t)r.t > untilT) continue;
            if ((r.flags & need) != need || (r.flags & none)) continue;
            if (view.dxMin > 0 && r.dx < view.dxMin) continue;                       // ★★ b101 the DX key
            bool have = false;
            if (!view.words.empty()) { if (!lineAt(fd, r, l) || !findOk(l, view.words)) continue; have = true; }   // ★★ b101 the search
            ++n; nb += r.bytes;
            if (out.size() < cap && fd >= 0 && (have || lineAt(fd, r, l))) { const std::string f = lineStr(l, "f"); if (safeName(f)) out.push_back(f); }
        }
        if (fd >= 0) ::close(fd);
        if (total) *total = n;
        if (bytes) *bytes = nb;
        return out;
    }
    /** ★ V12 2026-11-20 (the NAVTEX warm-up, vibe_navtex_warm.h): a fingerprint of ONE kind's live items — their count and
     *  each row's name hash, line length and bytes — from the in-memory table, no file read. It changes when an item of
     *  that kind is added, evicted, removed or replaced, and NOT when another kind is saved (an FT8 spot must not make the
     *  shipping map rescan every NAVTEX message) nor when the index is compacted (offsets move, rows do not). 0 = none. */
    uint64_t kindStamp(const std::string& kind) const {
        const std::string dir = this->dir();
        if (dir.empty()) return 0;
        Lock fl(dir, true);
        std::lock_guard<std::mutex> ck(cacheMtx_);
        if (!refresh(dir)) return 0;
        int want = -1;
        for (size_t k = 0; k < cache_.kinds.size(); k++) if (cache_.kinds[k] == kind) want = (int)k;
        if (want < 0) return 0;
        uint64_t s = 1469598103934665603ull, n = 0;
        auto mix = [&s](uint64_t v) { s ^= v; s *= 1099511628211ull; };
        for (size_t i = cache_.firstLive; i < cache_.rows.size(); i++) {
            const Row& r = cache_.rows[i];
            if ((r.flags & kDead) || r.kind != (uint8_t)want) continue;
            mix(r.h); mix(((uint64_t)r.len << 32) | r.bytes); n++;
        }
        mix(n);
        return n ? s : 0;
    }
    /** ★ V12 2026-11-04: an item's text rewritten WHERE IT STANDS with a new title, every other field of its index line
     *  kept exactly as its writer made it — time, origin, profile, radio, slot, download name, partial (a migration
     *  must not need the writer's Meta, nor this process's radio label). tmp + rename, ONE line appended (",\"re\":1").
     *  False when it is gone. */
    bool rewrite(const std::string& name, const std::string& title, const std::string& body) {
        if (!safeName(name)) return false;
        std::string dir; uint64_t limit;
        { std::lock_guard<std::mutex> lk(m_); dir = dir_; limit = limit_; }
        if (dir.empty() || limit == 0) return false;
        Lock fl(dir);
        std::string l;
        {
            std::lock_guard<std::mutex> ck(cacheMtx_);
            if (!refresh(dir)) return false;
            const long i = findLive(dir, name, true);
            const int fd = i >= 0 ? openIndex(dir) : -1;
            const bool got = fd >= 0 && lineAt(fd, cache_.rows[(size_t)i], l);
            if (fd >= 0) ::close(fd);
            if (!got) return false;
        }
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
        l = stripRe(l);
        const size_t t = l.find("\"title\":\"");
        if (t == std::string::npos || l.empty() || l.back() != '}') return false;
        size_t e = t + 9;
        while (e < l.size() && l[e] != '"') e += l[e] == '\\' ? 2 : 1;
        if (e >= l.size()) return false;
        l = l.substr(0, t + 9) + jsonEsc(printable(title, 120)) + l.substr(e);
        l = l.substr(0, l.size() - 1) + ",\"re\":1}\n";
        struct stat st{};
        if (::stat(itemPath(dir, name).c_str(), &st) != 0) return false;
        const std::string tmpf = tempPath(dir, name);
        if (!writeFile(tmpf, body, false) || ::rename(tmpf.c_str(), itemPath(dir, name).c_str()) != 0) { ::unlink(tmpf.c_str()); return false; }
        appendLine(dir, l);
        evictLocked(dir, limit, openNames());
        return true;
    }
    /** ★ An item's whole text, for a writer that rebuilds its state from what it wrote (ISM's summary after a restart).
     *  Capped at `cap` bytes. False when it is not ours or not there. */
    bool readItem(const std::string& name, std::string& out, size_t cap = 4u << 20) const {
        std::string path, ctype;
        if (!resolve(name, path, ctype)) return false;
        const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) return false;
        out.clear();
        char b[8192];
        for (;;) {
            const ssize_t n = ::read(fd, b, sizeof b);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            out.append(b, (size_t)n);
            if (out.size() >= cap) { out.resize(cap); break; }
        }
        ::close(fd);
        return true;
    }
    /** Bytes in one item, 0 if absent. */
    uint64_t sizeOf(const std::string& name) const {
        if (!safeName(name)) return 0;
        struct stat st{};
        return ::stat(itemPath(dir(), name).c_str(), &st) == 0 ? (uint64_t)st.st_size : 0;
    }

    /** ★ The list, NEWEST FIRST, for /vibeserver/gallery.json. `kind` filters ("" = all); at most `limit` items.
     *  ★★ V12 beta 4 — PAGES: `offset` ≥ 0 skips that many of the FILTERED list and adds "total" (how many match the
     *  filter) and "offset", so a client draws "Page 2 of 14". offset < 0 is the old request, answered exactly as before
     *  (an older app asks for limit=300 and gets the newest 300).
     *  ★★ 2026-11-01: "kinds" — each kind's count and bytes ({"navtex":{"n":1234,"b":2202009},…}), so the footer can say
     *  "1,234 NAVTEX items · 2.1 MB — 5,000 items on this server · 9.7 MB". From the table, no extra file scan.
     *  ★ From the compact table (Cache): the page costs a pread() and a stat() per item SHOWN, never one per item kept. */
    /** ★★ beta92 `radio` — one radio's id (vibe_log_radio.h): only the items it heard, plus every item with no radio
     *  (older builds' — unknown, shown under every radio); "total" is then that view's. "" = every item. The answer's
     *  "radios" lists the radios the list (this kind) holds, named as the machine names them, with their counts. */
    /** ★★ beta92 `sinceSec` — THE TIME RANGE (Stuart, 2026-11-23: "last hour last day last week last month"): only the
     *  items whose time ("t", UTC seconds) is within the last `sinceSec` seconds; 0 = every item (the old request,
     *  answered exactly as before). It narrows the page AND "total" (the view's count, kind + radio + range), and the
     *  answer says "since". ★ "kinds" stays the WHOLE store's (it is the footer's storage line: count and bytes kept),
     *  and "radios" stays the kind's whole list — so the radio chips never vanish because one hour was quiet. A row
     *  with no time (t 0) shows only under ALL. Kept 400 days at most, as the other since= params (more = all). */
    /** ★★ b101 `view` — the DX key, the search and furthest-first (View, above): they narrow the page AND "total" as the
     *  other views do. The answer always says "dxMax" (the furthest measured item in the whole store, km; 0 = none) and
     *  "find":true — a client draws its DX key and its search box only for a server that says them — and echoes what it
     *  applied ("dx", "sort":"dx"). Each item whose transmitter distance is known carries "dx" (km). */
    std::string listJson(const std::string& kind, size_t limit, long offset = -1, const std::string& radio = std::string(),
                         long sinceSec = 0, uint8_t need = 0, uint8_t none = 0, const View& view = View()) const {
        // ★★ beta98 `need` / `none`: quality bits every listed item must have / must not have (kPartial, kAmber, kGreen, kOurs)
        const bool qfilter = need || none;
        auto qOk = [need, none](const Row& r) { return (r.flags & need) == need && !(r.flags & none); };
        if (sinceSec < 0 || sinceSec > 400L * 86400) sinceSec = 0;
        const int64_t cutoff = sinceSec ? nowUtc() - sinceSec : 0;
        auto inRange = [cutoff](const Row& r) { return !cutoff || (r.t && (int64_t)r.t >= cutoff); };
        const std::string dir = this->dir();
        std::string items, kinds, radios = "[]";
        uint64_t used = 0, indexBytes = 0; size_t total = 0, matched = 0;
        int dxMax = 0;
        if (!dir.empty()) {
            Lock fl(dir, /*shared=*/true);
            std::lock_guard<std::mutex> ck(cacheMtx_);
            if (refresh(dir)) {
                const Cache& c = cache_;
                indexBytes = c.parsed;
                total = c.live; used = c.used + c.parsed + sideBytes(dir);   // ★ the index (and V12 the ship store) count inside the assigned space
                int want = -2;                                                // -2 = all
                if (!kind.empty()) { want = -1; for (size_t k = 0; k < c.kinds.size(); k++) if (c.kinds[k] == kind) want = (int)k; }
                matched = want == -2 ? c.live : want < 0 ? 0 : c.kindN[(size_t)want];
                /* ★★ beta98 DATA ITEMS ARE NOT LISTED IN "ALL" (dataKind: a pass's map outline, a pass record) — they are read
                 *  by the items that name them. The clients already left the outline out themselves; an older client would
                 *  have listed a pass record as a row of JSON. Asked for by kind, they list as any item. */
                std::vector<bool> hide(c.kinds.size(), false);
                if (want == -2) for (size_t k = 0; k < c.kinds.size(); k++) if (dataKind(c.kinds[k])) { hide[k] = true; matched -= std::min<size_t>(matched, c.kindN[k]); }
                // ★ beta92 the radios this view holds (from the table — no file read), and the filter's bit
                uint32_t rbit = 0; bool rfilter = false;
                if (vibe::logradio::validId(radio)) {
                    rfilter = true;
                    for (size_t b = 0; b < c.rids.size(); b++) if (c.rids[b] == radio) rbit = 1u << b;
                }
                {
                    std::vector<uint64_t> per(c.rids.size(), 0);
                    uint64_t unknown = 0; size_t inView = 0, inTime = 0;
                    for (size_t i = c.firstLive; want != -1 && i < c.rows.size(); i++) {
                        const Row& r = c.rows[i];
                        if ((r.flags & kDead) || (want >= 0 && r.kind != want)) continue;
                        if (r.kind < hide.size() && hide[r.kind]) continue;   // ★ beta98
                        if (!r.radios) ++unknown;
                        for (size_t b = 0; b < per.size(); b++) if ((r.radios >> b) & 1u) ++per[b];
                        const bool timeOk = inRange(r);
                        if (timeOk && qOk(r) && (!rfilter || !r.radios || (r.radios & rbit))) ++inView;
                        if (timeOk) ++inTime;
                    }
                    std::vector<std::pair<std::string, uint64_t>> counts;
                    for (size_t b = 0; b < per.size(); b++) counts.push_back({ c.rids[b], per[b] });
                    radios = vibe::logradio::radiosJson(counts, unknown);
                    if (rfilter || qfilter) matched = inView;
                    else if (cutoff) matched = inTime;
                }
                for (size_t i = c.firstLive; i < c.rows.size(); i++)   // ★★ b101 the furthest measured item (the DX key's gate)
                    if (!(c.rows[i].flags & kDead) && c.rows[i].dx > dxMax) dxMax = c.rows[i].dx;
                // ★★ 12-10 "s": how many of a kind's items are spot summary cards (kSpotSum) — a client that leaves them out
                //    (?nosum=1, the AMATEUR SPOTS tab) counts a key by n − s
                std::vector<size_t> sumN(c.kinds.size(), 0);
                for (size_t i = c.firstLive; i < c.rows.size(); i++)
                    if (!(c.rows[i].flags & kDead) && (c.rows[i].flags & kSpotSum) && c.rows[i].kind < sumN.size()) ++sumN[c.rows[i].kind];
                for (size_t k = 0; k < c.kinds.size(); k++) {
                    if (!c.kindN[k]) continue;
                    if (!kinds.empty()) kinds += ',';
                    kinds += "\"" + jsonEsc(c.kinds[k]) + "\":{\"n\":" + std::to_string(c.kindN[k]) + ",\"b\":"
                           + std::to_string((unsigned long long)c.kindB[k]) + (sumN[k] ? ",\"s\":" + std::to_string(sumN[k]) : std::string()) + "}";
                }
                size_t skip = offset > 0 ? (size_t)offset : 0;
                const int fd = (want == -1 || (limit == 0 && view.words.empty())) ? -1 : openIndex(dir);
                std::string l;
                // ★ one item out: its line, the radio tokens redacted, its bytes and (an older line) its measured distance
                auto emit = [&](const Row& r) {
                    if (!lineAt(fd, r, l)) return;
                    const std::string f = lineStr(l, "f");
                    struct stat st{};
                    if (!safeName(f) || ::stat(itemPath(dir, f).c_str(), &st) != 0) return;   // ★ gone since the table was read
                    --limit;
                    l = redactLine(stripRe(l));
                    if (!l.empty() && l.back() == '}') l.pop_back();
                    if (!items.empty()) items += ',';
                    items += l + ",\"bytes\":" + std::to_string((unsigned long long)st.st_size)
                           + (r.dx && l.find(",\"dx\":") == std::string::npos ? ",\"dx\":" + std::to_string(r.dx) : std::string()) + "}";
                };
                if (view.any()) {
                    /* ★★ b101 DX / search / furthest first: the matching rows first (newest first — a search reads each
                     *  candidate's line, one pread from the page cache), then furthest first if asked, then the page. */
                    std::vector<uint32_t> hit;
                    for (size_t i = c.rows.size(); want != -1 && i-- > c.firstLive;) {
                        const Row& r = c.rows[i];
                        if ((r.flags & kDead) || (want >= 0 && r.kind != want)) continue;
                        if (r.kind < hide.size() && hide[r.kind]) continue;
                        if (rfilter && r.radios && !(r.radios & rbit)) continue;
                        if (!inRange(r) || !qOk(r)) continue;
                        if (view.dxMin > 0 && r.dx < view.dxMin) continue;
                        if (!view.words.empty() && (!lineAt(fd, r, l) || !findOk(l, view.words))) continue;
                        hit.push_back((uint32_t)i);
                    }
                    if (view.sortSnr)
                        std::stable_sort(hit.begin(), hit.end(), [&c](uint32_t a, uint32_t b) { return c.rows[a].q10 > c.rows[b].q10; });
                    else if (view.sortDx)
                        std::stable_sort(hit.begin(), hit.end(), [&c](uint32_t a, uint32_t b) { return c.rows[a].dx > c.rows[b].dx; });
                    matched = want == -1 ? 0 : hit.size();
                    for (size_t h = skip; fd >= 0 && limit > 0 && h < hit.size(); h++) emit(c.rows[hit[h]]);
                }
                for (size_t i = c.rows.size(); !view.any() && fd >= 0 && limit > 0 && i-- > c.firstLive;) {
                    const Row& r = c.rows[i];
                    if ((r.flags & kDead) || (want >= 0 && r.kind != want)) continue;
                    if (r.kind < hide.size() && hide[r.kind]) continue;         // ★ beta98 a data item (dataKind)
                    if (rfilter && r.radios && !(r.radios & rbit)) continue;   // ★ beta92 the radio filter (a view)
                    if (!inRange(r)) continue;                                  // ★ beta92 the time range (a view)
                    if (!qOk(r)) continue;                                      // ★★ beta98 the quality filters (a view)
                    if (skip) { --skip; continue; }
                    emit(r);
                }
                if (fd >= 0) ::close(fd);
            }
        }
        std::string j = "{\"items\":[" + items + "],\"count\":" + std::to_string(total) + ",\"usedBytes\":"
             + std::to_string((unsigned long long)used) + ",\"limitBytes\":" + std::to_string((unsigned long long)limitBytes())
             + ",\"indexBytes\":" + std::to_string((unsigned long long)indexBytes) + ",\"kinds\":{" + kinds + "}"
             + ",\"radios\":" + radios + (vibe::logradio::validId(radio) ? ",\"radio\":\"" + radio + "\"" : std::string())
             + (sinceSec ? ",\"since\":" + std::to_string(sinceSec) : std::string())
             + ",\"dxMax\":" + std::to_string(dxMax) + ",\"find\":true"
             + (view.dxMin > 0 ? ",\"dx\":" + std::to_string(view.dxMin) : std::string())
             + ",\"snrSort\":true"   // ★★ 12-13 this server knows ?sort=snr (the clients' NEWEST | STRONGEST key)
             + (view.sortSnr ? ",\"sort\":\"snr\"" : view.sortDx ? ",\"sort\":\"dx\"" : std::string());
        if (offset >= 0) j += ",\"total\":" + std::to_string(matched) + ",\"offset\":" + std::to_string(offset);
        return j + "}";
    }
    /** ★ Test seam: how many times the index has been read (whole, or its new tail) into the table. */
    unsigned long cacheBuilds() const { return cacheBuilds_.load(); }
    /** ★ Test seam: how many times the whole index has been read. */
    unsigned long fullReads() const { return fullReads_.load(); }
    /** ★ The live index as text, oldest first — each item's CURRENT line (no replacements or removals): what the old
     *  rewritten-in-place index.jsonl held. For tests and diagnostics. */
    std::string indexText() const {
        const std::string dir = this->dir();
        std::string out;
        if (dir.empty()) return out;
        Lock fl(dir, true);
        std::lock_guard<std::mutex> ck(cacheMtx_);
        if (!refresh(dir)) return out;
        const int fd = openIndex(dir);
        std::string l;
        for (size_t i = cache_.firstLive; fd >= 0 && i < cache_.rows.size(); i++)
            if (!(cache_.rows[i].flags & kDead) && lineAt(fd, cache_.rows[i], l)) out += stripRe(l) + "\n";
        if (fd >= 0) ::close(fd);
        return out;
    }
    /** ★★ V12 2026-11-01 (the NAVTEX map): every LIVE item of `kind` ("" = all), oldest first, as its CURRENT line —
     *  replacements and removals already applied (the append-only index read through the table, never raw). Streamed:
     *  one pread an item, under the read lock — so `fn` must NOT call back into the Store (resolve, field …); collect
     *  what needs it and ask after. Returns false when there is no gallery. */
    template <class Fn> bool forEachLive(const std::string& kind, Fn&& fn) const {
        const std::string dir = this->dir();
        if (dir.empty()) return false;
        Lock fl(dir, true);
        std::lock_guard<std::mutex> ck(cacheMtx_);
        if (!refresh(dir)) return false;
        int want = -2;
        if (!kind.empty()) { want = -1; for (size_t k = 0; k < cache_.kinds.size(); k++) if (cache_.kinds[k] == kind) want = (int)k; }
        if (want == -1) return true;
        const int fd = openIndex(dir);
        std::string l;
        for (size_t i = cache_.firstLive; fd >= 0 && i < cache_.rows.size(); i++) {
            const Row& r = cache_.rows[i];
            if ((r.flags & kDead) || (want >= 0 && r.kind != want)) continue;
            if (lineAt(fd, r, l)) fn(stripRe(l));
        }
        if (fd >= 0) ::close(fd);
        return true;
    }
    /** ★★★ A NAME FROM THE NETWORK → a path, only if it is one of ours. */
    bool resolve(const std::string& name, std::string& path, std::string& ctype) const {
        std::string l;
        if (!liveLine(name, l)) return false;
        path = itemPath(dir(), name);
        const size_t dot = name.rfind('.');
        const std::string ext = dot == std::string::npos ? "" : name.substr(dot + 1);
        ctype = ext == "txt" ? "text/plain; charset=utf-8" : ext == "png" ? "image/png" : ext == "jpg" ? "image/jpeg" : ext == "json" ? "application/json"
              : ext == "csv" ? "text/csv; charset=utf-8"   // ★ V12 beta91 FUNcube telemetry, a CSV per pass
              : "application/octet-stream";
        return true;
    }
    /** Bytes the gallery holds now: every indexed file that exists, AND the index itself (it is in the space too). */
    uint64_t usedBytes() const {
        const std::string dir = this->dir();
        if (dir.empty()) return 0;
        Lock fl(dir, true);
        std::lock_guard<std::mutex> ck(cacheMtx_);
        return refresh(dir) ? cache_.used + cache_.parsed + sideBytes(dir) : 0;
    }
    /** ★★ V12 2026-11-02 — the gallery's SIDE STORES: files beside the index that are not items but are the owner's space
     *  all the same (vibe_ais_store.h's ais-ships.dat, bounded by construction to a 32nd of the space). Counted by
     *  usedBytes() and by eviction, so items + index + side stores never pass the owner's size. */
    static uint64_t sideBytes(const std::string& dir) {
        if (dir.empty()) return 0;
        uint64_t n = 0;
        for (const char* f : { "ais-ships.dat" }) { struct stat st{}; if (::stat(itemPath(dir, f).c_str(), &st) == 0 && S_ISREG(st.st_mode)) n += (uint64_t)st.st_size; }
        n += vibestations::Store::bytesIn(dir);   // ★ V12 beta90 the station store's day files (a 16th of the space at most)
        // ★★★ b101 the RS41 calibration fragments and each radio's HFDL state (≤ ~0.4 MB + a few tens of KB a radio)
        { struct stat st{}; if (::stat((dir + "/.sondes-cal.dat").c_str(), &st) == 0 && S_ISREG(st.st_mode)) n += (uint64_t)st.st_size; }
        if (DIR* dp = ::opendir((dir + "/.hfdl").c_str())) {
            while (dirent* e = ::readdir(dp)) {
                if (e->d_name[0] == '.') continue;
                struct stat st{};
                if (::stat((dir + "/.hfdl/" + e->d_name).c_str(), &st) == 0 && S_ISREG(st.st_mode)) n += (uint64_t)st.st_size;
            }
            ::closedir(dp);
        }
        // ★ V12 beta92 the shared day items' card states (vibe_gallery_shared.h, <dir>/.shared/*.state)
        if (DIR* dp = ::opendir((dir + "/.shared").c_str())) {
            while (dirent* e = ::readdir(dp)) {
                if (e->d_name[0] == '.') continue;
                struct stat st{};
                if (::stat((dir + "/.shared/" + e->d_name).c_str(), &st) == 0 && S_ISREG(st.st_mode)) n += (uint64_t)st.st_size;
            }
            ::closedir(dp);
        }
        return n;
    }
    /** Items the gallery holds now. */
    size_t itemCount() const {
        const std::string dir = this->dir();
        if (dir.empty()) return 0;
        Lock fl(dir, true);
        std::lock_guard<std::mutex> ck(cacheMtx_);
        return refresh(dir) ? cache_.live : 0;
    }
    /** ★★ 12-11 the time (UTC) of the OLDEST item the gallery still holds — 0 when it holds none. The AMATEUR SPOTS band
     *  ledger (vibe_spot_ledger.h) is kept as long as the gallery keeps anything that old, so it rotates with the space. */
    int64_t oldestUtc() const {
        const std::string dir = this->dir();
        if (dir.empty()) return 0;
        Lock fl(dir, true);
        std::lock_guard<std::mutex> ck(cacheMtx_);
        if (!refresh(dir)) return 0;
        uint32_t o = 0;
        for (size_t i = cache_.firstLive; i < cache_.rows.size(); i++) {
            const Row& r = cache_.rows[i];
            if (!(r.flags & kDead) && r.t && (!o || r.t < o)) o = r.t;
        }
        return (int64_t)o;
    }
    /** Space left on the disk the gallery is on — shown beside the size setting. 0 when unknown. */
    static uint64_t freeBytesAt(const std::string& path) {
        struct statvfs v{};
        if (path.empty() || ::statvfs(path.c_str(), &v) != 0) return 0;
        return (uint64_t)v.f_bavail * (uint64_t)v.f_frsize;
    }

private:
    /** The machine-wide lock: every process on the box that touches this gallery takes it (flock — released by the
     *  kernel if a radio process dies holding it). ★ Taken BEFORE cacheMtx_, always. */
    struct Lock {
        int fd = -1;
        Lock(const std::string& dir, bool shared = false) {
            fd = ::open((dir + "/.lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
            if (fd >= 0) ::flock(fd, shared ? LOCK_SH : LOCK_EX);
        }
        ~Lock() { if (fd >= 0) { ::flock(fd, LOCK_UN); ::close(fd); } }
    };
    std::set<std::string> openNames() const { std::lock_guard<std::mutex> lk(m_); return open_; }
    /** One index line with every serial removed from its radio and title. */
    std::string redactLine(const std::string& l) const {
        std::vector<std::string> red; { std::lock_guard<std::mutex> lk(m_); red = redact_; }
        if (red.empty()) return l;
        bool any = false; for (auto& t : red) if (l.find(t) != std::string::npos) { any = true; break; }
        if (!any) return l;
        std::string o = l;
        for (const char* key : { "r", "title" }) {
            const std::string k = std::string("\"") + key + "\":\"";
            const size_t p = o.find(k); if (p == std::string::npos) continue;
            const size_t a = p + k.size();
            size_t e = a; while (e < o.size() && !(o[e] == '"' && o[e - 1] != '\\')) e++;
            o.replace(a, e - a, stripTokens(o.substr(a, e - a), red));
        }
        return o;
    }
    static std::string kindToken(const std::string& k) {
        std::string o; for (char c : k) if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) o += c;
        return o.empty() ? "item" : o.substr(0, 12);
    }
    /** ★ Where an item's FILE is: beside the index, or — on the handheld — on the card (see CardLayout). */
    static std::string itemPath(const std::string& dir, const std::string& name) {
        const CardLayout& c = cardLayout();
        return (c.on ? c.files : dir) + "/" + name;
    }
    /** The temp name a rewrite goes through: ".<file>.tmp" in the item's own folder (".part" on the card, which a
     *  start-up sweep removes if a write was cut off). */
    static std::string tempPath(const std::string& dir, const std::string& name) {
        const std::string full = itemPath(dir, name);
        const size_t sl = full.find_last_of('/');
        return full.substr(0, sl + 1) + "." + full.substr(sl + 1) + (cardLayout().on ? ".part" : ".tmp");
    }
    std::string newName(const Meta& m, const std::string& ext) {
        if (cardLayout().on) {
            // ★ "NAVTEX/2026-11-05 1423 - 518.000 kHz NAVTEX.txt" — UTC, kHz to 3 dp, FAT-safe, never a clash.
            const std::string folder = cardFolder(m.kind);
            const std::string root = cardLayout().files + "/" + folder;
            ::mkdir(cardLayout().files.c_str(), 0755); ::mkdir(root.c_str(), 0755);
            std::string e; for (char c : ext) if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) e += c;
            if (e.empty()) e = "txt";
            const int64_t t = m.utc ? m.utc : nowUtc();
            std::string detail = folder; for (auto& c : detail) if (c == '-') c = ' ';
            if (!m.profile.empty()) detail += " " + m.profile;
            std::string mid;
            if (std::isfinite(m.freqHz) && m.freqHz > 0) { char k[32]; std::snprintf(k, sizeof k, "%.3f kHz ", m.freqHz / 1e3); mid = k; }
            const std::string stem = cardSafe(utcStamp(t, "%Y-%m-%d %H%M") + " - " + mid + detail, 150);
            std::string file = stem + "." + e;
            struct stat st{};
            for (int k = 2; ::lstat((root + "/" + file).c_str(), &st) == 0 && k < 1000; k++)
                file = stem + " (" + std::to_string(k) + ")." + e;
            return folder + "/" + file;
        }
        // 20261022-231500-navtex-518k0-3f2a.txt — sortable, readable, and nothing a path could hide in.
        char f[24]; std::snprintf(f, sizeof f, "%.1f", m.freqHz / 1e3);
        std::string fk = f; for (auto& c : fk) if (c == '.') c = 'k';
        static thread_local std::mt19937 rng{ std::random_device{}() ^ (unsigned)::getpid() };
        char r[8]; std::snprintf(r, sizeof r, "%04x", (unsigned)(rng() & 0xffff));
        std::string e; for (char c : ext) if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) e += c;
        return utcStamp(m.utc ? m.utc : nowUtc(), "%Y%m%d-%H%M%S") + "-" + kindToken(m.kind) + "-" + fk + "-" + r + "." + (e.empty() ? "txt" : e);
    }
    static bool writeFile(const std::string& path, const std::string& body, bool append) {
        const CardLayout& cl = cardLayout();
        if (cl.on && path.compare(0, cl.files.size() + 1, cl.files + "/") == 0) {
            // ★★★ ON THE CARD, A TEMP FILE AND A RENAME — never a write in place (see CardLayout). An append copies first.
            const size_t sl = path.find_last_of('/');
            const std::string base = path.substr(sl + 1);
            if (!base.empty() && base[0] == '.') return writePlain(path, body, append);   // ★ already a temp (replace/rewrite)
            std::string all;
            if (append) {
                const int rf = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
                if (rf < 0) return false;
                char b[16384]; ssize_t n;
                while ((n = ::read(rf, b, sizeof b)) > 0) all.append(b, (size_t)n);
                ::close(rf);
            }
            all += body;
            const std::string tmp = path.substr(0, sl + 1) + "." + base + ".part";
            if (!writePlain(tmp, all, false)) { ::unlink(tmp.c_str()); return false; }
            if (::rename(tmp.c_str(), path.c_str()) != 0) { ::unlink(tmp.c_str()); return false; }
            return true;
        }
        return writePlain(path, body, append);
    }
    static bool writePlain(const std::string& path, const std::string& body, bool append) {
        const int fd = ::open(path.c_str(), O_WRONLY | O_CLOEXEC | O_NOFOLLOW | (append ? O_APPEND : (O_CREAT | O_TRUNC)), 0644);
        if (fd < 0) return false;
        size_t off = 0;
        while (off < body.size()) {
            const ssize_t n = ::write(fd, body.data() + off, body.size() - off);
            if (n < 0) { if (errno == EINTR) continue; ::close(fd); return false; }
            off += (size_t)n;
        }
        if (cardLayout().on) ::fsync(fd);   // ★ on the handheld the rename must never land ahead of the data
        ::close(fd);
        return true;
    }
    /** ★ Lines appended to the index (each ends "\n"). If a crash left the last line without its newline, one is put
     *  first, so the half line stays alone (and is skipped) instead of swallowing this one. Caller holds the lock. */
    static bool appendLine(const std::string& dir, std::string l) {
        const std::string p = dir + "/index.jsonl";
        const int fd = ::open(p.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (fd >= 0) {
            struct stat st{}; char last = '\n';
            if (::fstat(fd, &st) == 0 && st.st_size > 0 && ::pread(fd, &last, 1, st.st_size - 1) == 1 && last != '\n') l = "\n" + l;
            ::close(fd);
        }
        return writeFile(p, l, true) || writeFile(p, l, false);
    }
    static void appendIndex(const std::string& dir, const Meta& m, const std::string& name, const std::string& radio,
                            const std::string& ri = std::string()) {
        if (m.lastItemAt) m.lastItemAt->store(nowUtc(), std::memory_order_relaxed);
        appendLine(dir, indexLine(m, name, radio, 0, ri));
    }
    /** ★ beta92: is `name` live, and the radios ("ri") its current line names. Caller holds the lock and cacheMtx_. */
    bool liveRadiosLocked(const std::string& dir, const std::string& name, std::string& ri) const {
        ri.clear();
        const long i = findLive(dir, name, true);
        if (i < 0) return false;
        const int fd = openIndex(dir);
        std::string l;
        if (fd >= 0 && lineAt(fd, cache_.rows[(size_t)i], l)) ri = lineStr(l, "ri");
        if (fd >= 0) ::close(fd);
        return true;
    }
    static std::string pinText(const Meta& m) {
        if (!std::isfinite(m.pinLat) || !std::isfinite(m.pinLon) || std::fabs(m.pinLat) > 90 || std::fabs(m.pinLon) > 180) return "";
        char b[64]; std::snprintf(b, sizeof b, ",\"plat\":%.5f,\"plon\":%.5f", m.pinLat, m.pinLon);
        return b;
    }
    /** `re`: 0 = a new item; 1 = the item's new line where it stands; 2 = …and it moves to the newest. ★ Always LAST in
     *  the line, so stripRe() can take it off what is served. */
    /** `ri` (beta92): the radio ids that heard it, "a1b2c3d4[,…]" (vibe_log_radio.h) — "" writes none (unknown). */
    static std::string indexLine(const Meta& m, const std::string& name, const std::string& radio, int re = 0,
                                 const std::string& ri = std::string()) {
        char hz[32]; std::snprintf(hz, sizeof hz, "%.0f", m.freqHz);
        std::string l = "{\"f\":\"" + jsonEsc(name) + "\",\"k\":\"" + jsonEsc(m.kind) + "\",\"o\":\"" + jsonEsc(m.origin)
            + "\",\"t\":" + std::to_string((long long)(m.utc ? m.utc : nowUtc())) + ",\"hz\":" + hz
            + ",\"m\":\"" + jsonEsc(m.mode) + "\",\"d\":\"" + jsonEsc(m.decoder) + "\",\"p\":\"" + jsonEsc(printable(m.profile, 40))
            + "\",\"r\":\"" + jsonEsc(radio) + "\",\"title\":\"" + jsonEsc(printable(m.title, 120)) + "\""
            + (m.partial ? ",\"partial\":true" : "") + (m.listenerOn && m.listenerOn->load() ? ",\"wl\":true" : "")
            + (m.slot.empty() ? std::string() : ",\"s\":\"" + jsonEsc(m.slot) + "\"")
            + (m.dlName.empty() ? std::string() : ",\"dn\":\"" + jsonEsc(downloadSafe(m.dlName)) + "\"")
            + pinText(m) + (m.level >= 0 ? ",\"lv\":" + std::to_string(m.level) : std::string())
            + (m.geo.empty() ? std::string() : ",\"geo\":\"" + jsonEsc(m.geo) + "\"")
            + (m.geoWhy.empty() ? std::string() : ",\"gw\":\"" + jsonEsc(printable(m.geoWhy, 160)) + "\"")
            + (m.hl.empty() ? std::string() : ",\"hl\":\"" + jsonEsc(m.hl) + "\"")
            + [&m] {   // ★★ b101 the transmitter's distance, from where this server was when it heard it (vibe_gallery_dx.h)
                  const bool own = gallerydx::placeOk(m.lat, m.lon);
                  const int d = gallerydx::dxKm(m.kind, m.freqHz, printable(m.title, 120), own ? m.lat : home().lat.load(), own ? m.lon : home().lon.load());
                  return d > 0 ? ",\"dx\":" + std::to_string(d) : std::string(); }()
            + m.qualJson + m.capJson
            + [&ri] { const std::string r = vibe::logradio::joinIds(vibe::logradio::splitIds(ri)); return r.empty() ? std::string() : ",\"ri\":\"" + r + "\""; }()
            + (re ? ",\"re\":" + std::to_string(re) : std::string()) + "}\n";
        return l;
    }
    static std::string stripRe(const std::string& l) {
        if (l.size() > 8 && l.compare(l.size() - 8, 7, ",\"re\":1") == 0) return l.substr(0, l.size() - 8) + "}";
        if (l.size() > 8 && l.compare(l.size() - 8, 7, ",\"re\":2") == 0) return l.substr(0, l.size() - 8) + "}";
        return l;
    }

    // ── the compact table ─────────────────────────────────────────────────────────────────────────────────────────
    enum : uint8_t { kDead = 1, kSlot = 2 };   // ★★ beta98 + the public quality bits (kPartial … kOurs, above)
    /** ★ 16 bytes an item: where its CURRENT line is in index.jsonl, a hash of its name (a match is always confirmed by
     *  reading the line), its kind, its bytes. Never the line itself.
     *  ★ beta92: + `radios` — which radios heard it, as bits of THIS process's Cache::rids (never written anywhere; 0 =
     *    unknown). 20 bytes an item now: 200,000 items = 4 MB of table, was 3.2.
     *  ★ beta92: + `t` — the item's time ("t", UTC seconds; 0 = none), for the gallery's time range (listJson sinceSec).
     *    24 bytes an item: 200,000 items = 4.8 MB. uint32 seconds hold until 2106.
     *  ★★ b101: + `dx` — the transmitter's distance in km (vibe_gallery_dx.h; 0 = not measured), for the DX key and
     *    furthest-first. 28 bytes an item (26 padded): 200,000 items = 5.6 MB of table, was 4.8.
     */
    struct Row { uint32_t h = 0, off = 0, bytes = 0; uint16_t len = 0; uint8_t kind = 0, flags = 0; uint32_t radios = 0, t = 0; uint16_t dx = 0;
                 int16_t q10 = INT16_MIN; };   ///< ★★ 12-13 the record's mean SNR over its decoder's need, ×10 (qualityMargin10); INT16_MIN = none
    struct Cache {
        std::string dir;
        bool valid = false;
        dev_t dev = 0; ino_t ino = 0;
        uint64_t parsed = 0;                   ///< the index is read up to here (the end of its last whole line)
        std::chrono::steady_clock::time_point built;
        std::vector<Row> rows;                 ///< oldest first; dead rows stay until compaction or a re-read
        size_t live = 0, firstLive = 0;
        uint64_t liveIdx = 0;                  ///< bytes of the live items' current lines; parsed − liveIdx = dead lines
        uint64_t used = 0;
        std::vector<std::string> kinds; std::vector<size_t> kindN; std::vector<uint64_t> kindB;
        std::vector<std::string> rids;         ///< ★ beta92: radio ids seen in the index, bit n = rids[n] (≤ 32)
    };
    /** ★ beta92: a line's "ri" → this table's bits (new ids get the next bit; past 32 they read as unknown). */
    uint32_t radioBits(const std::string& l) const {
        const size_t p = l.find(",\"ri\":\"");
        if (p == std::string::npos) return 0;
        Cache& c = cache_;
        uint32_t m = 0;
        for (const auto& id : vibe::logradio::splitIds(lineStr(l, "ri"))) {
            size_t b = 0;
            while (b < c.rids.size() && c.rids[b] != id) ++b;
            if (b == c.rids.size()) { if (c.rids.size() >= vibe::logradio::kMaxRadios) continue; c.rids.push_back(id); }
            m |= 1u << b;
        }
        return m;
    }
    static uint32_t nameHash(const std::string& s) {
        uint32_t h = 2166136261u;
        for (unsigned char c : s) { h ^= c; h *= 16777619u; }
        return h;
    }
    static int openIndex(const std::string& dir) { return ::open((dir + "/index.jsonl").c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW); }
    static bool lineAt(int fd, const Row& r, std::string& out) {
        out.resize(r.len);
        size_t got = 0;
        while (got < r.len) {
            const ssize_t n = ::pread(fd, &out[got], r.len - got, (off_t)r.off + (off_t)got);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return false;
            got += (size_t)n;
        }
        return !out.empty() && out[0] == '{';
    }
    /** ★ Every whole line of the index from `from`, in 64 KB pieces — never the file in RAM. @return the offset after
     *  the last whole line. */
    static uint64_t eachLine(const std::string& dir, const std::function<void(uint64_t, const std::string&)>& fn, uint64_t from = 0) {
        const int fd = openIndex(dir);
        if (fd < 0) return from;
        std::vector<char> buf(65536);
        std::string cur; uint64_t at = from, lineStart = from;
        for (;;) {
            const ssize_t n = ::pread(fd, buf.data(), buf.size(), (off_t)at);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            size_t s = 0;
            for (size_t i = 0; i < (size_t)n; i++) {
                if (buf[i] != '\n') continue;
                cur.append(buf.data() + s, i - s);
                fn(lineStart, cur);
                cur.clear(); s = i + 1; lineStart = at + i + 1;
            }
            cur.append(buf.data() + s, (size_t)n - s);
            if (cur.size() > (1u << 20)) cur.clear();   // ★ not a line of ours: never let one grow without bound
            at += (uint64_t)n;
        }
        ::close(fd);
        return lineStart;
    }
    uint8_t kindId(const std::string& k) const {
        Cache& c = cache_;
        for (size_t i = 0; i < c.kinds.size(); i++) if (c.kinds[i] == k) return (uint8_t)i;
        if (c.kinds.size() >= 255) return 254;                       // ★ more kinds than any build has: lumped together
        c.kinds.push_back(k); c.kindN.push_back(0); c.kindB.push_back(0);
        return (uint8_t)(c.kinds.size() - 1);
    }
    void setBytes(Row& r, uint64_t nb) const {
        Cache& c = cache_;
        const uint32_t b = (uint32_t)std::min<uint64_t>(nb, 0xffffffffu);
        if (!(r.flags & kDead)) { c.used = c.used - r.bytes + b; c.kindB[r.kind] = c.kindB[r.kind] - r.bytes + b; }
        r.bytes = b;
    }
    void kill(size_t i) const {
        Cache& c = cache_;
        Row& r = c.rows[i];
        if (r.flags & kDead) return;
        r.flags |= kDead;
        c.live--; c.used -= r.bytes; c.kindN[r.kind]--; c.kindB[r.kind] -= r.bytes; c.liveIdx -= (uint64_t)r.len + 1;
        while (c.firstLive < c.rows.size() && (c.rows[c.firstLive].flags & kDead)) c.firstLive++;
    }
    /** The live row for `name`, or -1. `fromNewest`: replacements are found near the newest, removals near the oldest. */
    long findLive(const std::string& dir, const std::string& name, bool fromNewest) const {
        const Cache& c = cache_;
        const uint32_t h = nameHash(name);
        int fd = -1; std::string l; long hit = -1;
        auto check = [&](size_t i) {
            const Row& r = c.rows[i];
            if ((r.flags & kDead) || r.h != h) return false;
            if (fd < 0) fd = openIndex(dir);
            return fd >= 0 && lineAt(fd, r, l) && lineStr(l, "f") == name;
        };
        if (fromNewest) { for (size_t i = c.rows.size(); i-- > c.firstLive;) if (check(i)) { hit = (long)i; break; } }
        else { for (size_t i = c.firstLive; i < c.rows.size(); i++) if (check(i)) { hit = (long)i; break; } }
        if (fd >= 0) ::close(fd);
        return hit;
    }
    /** One line of the index, at `off`, into the table. */
    /** ★★ beta98 a line's quality bits: kPartial; kSnr (+ kAmber from the amber band, + kGreen) from its record's mean on its
     *  own scale (capq::scaleThr — the clients' snrColour edges); kOurs when OUR side lost ≥ capq::kOursBadSec. */
    static uint8_t qualityFlags(const std::string& l) {
        uint8_t f = l.find(",\"partial\":true") != std::string::npos ? kPartial : 0;
        const size_t c = l.find(",\"cq\":{");
        if (c == std::string::npos) return f;
        const size_t e = l.find('}', c);
        const std::string q = l.substr(c + 6, e == std::string::npos ? std::string::npos : e - c - 5);
        double thr = 0;
        if (q.find("\"a\":") != std::string::npos && capq::scaleThr(lineStr(q, "sm"), thr)) {
            const double m = lineNum(q, "a") - thr;
            f |= kSnr;
            if (m >= 3) f |= kAmber;
            if (m >= 6) f |= kGreen;
        }
        if (lineNum(q, "ls") >= capq::kOursBadSec) f |= kOurs;
        return f;
    }
    /** ★★ 12-13 a line's record SNR over what its decoder needs (the "a" mean less its scale's threshold — the same margin
     *  the quality bits read), in tenths of a dB; INT16_MIN when it has no record. Ranks every kind on one footing. */
    static int16_t qualityMargin10(const std::string& l) {
        const size_t c = l.find(",\"cq\":{");
        if (c == std::string::npos) return INT16_MIN;
        const size_t e = l.find('}', c);
        const std::string q = l.substr(c + 6, e == std::string::npos ? std::string::npos : e - c - 5);
        double thr = 0;
        if (q.find("\"a\":") == std::string::npos || !capq::scaleThr(lineStr(q, "sm"), thr)) return INT16_MIN;
        const double m = std::round((lineNum(q, "a") - thr) * 10.0);
        return (int16_t)std::max(-32000.0, std::min(32000.0, m));
    }
    /** ★★ b101 a line's DX distance (km, 0 = not measured): its own "dx" (written when it was saved), else measured now
     *  from its title and this server's place (an older build's line) — only for the kinds that can be measured, so the
     *  whole-index read pays the title lookup for WEFAX / NAVTEX lines alone. */
    static int lineDx(const std::string& l, const std::string& k) {
        const size_t p = l.find(",\"dx\":");
        if (p != std::string::npos) return gallerydx::whole(std::strtod(l.c_str() + p + 6, nullptr));
        if (k != "wefax" && k != "navtex") return 0;   // ★ NDB left out of DX (Stuart 12-04)
        return gallerydx::dxKm(k, lineNum(l, "hz"), lineStr(l, "title"), home().lat.load(), home().lon.load());
    }
    void ingest(const std::string& dir, uint64_t off, const std::string& l) const {
        Cache& c = cache_;
        if (l.empty() || l[0] != '{') return;
        // ★ Our writer's shape first ({"f":"…","k":"…" — names are the safe alphabet, so no escapes), the general
        //   lookup only for anything else: the whole-index read is ~1/3 parsing, so it matters at 100,000 lines.
        std::string f, k;
        if (l.compare(0, 6, "{\"f\":\"") == 0) {
            const size_t e = l.find('"', 6);
            if (e != std::string::npos) {
                f = l.substr(6, e - 6);
                if (l.compare(e, 8, "\",\"k\":\"") == 0) { const size_t ke = l.find('"', e + 8); if (ke != std::string::npos) k = l.substr(e + 8, ke - e - 8); }
            }
        } else f = lineStr(l, "f");
        if (f.empty()) {
            const std::string x = l.compare(0, 6, "{\"x\":\"") == 0 ? lineStr(l, "x") : std::string();
            if (!x.empty()) { const long i = findLive(dir, x, false); if (i >= 0) kill((size_t)i); }
            return;
        }
        if (!safeName(f) || l.size() > 0xffff || off > 0xffffffffull) return;
        if (k.empty()) k = lineStr(l, "k");
        const int re = l.size() > 8 && l.compare(l.size() - 8, 6, ",\"re\":") == 0 ? l[l.size() - 2] - '0' : 0;
        const long prev = re ? findLive(dir, f, true) : -1;
        struct stat st{};
        if (::stat(itemPath(dir, f).c_str(), &st) != 0) { if (prev >= 0) kill((size_t)prev); return; }
        Row n; n.h = nameHash(f); n.off = (uint32_t)off; n.len = (uint16_t)l.size();
        n.kind = kindId(k); n.flags = (uint8_t)((l.find(",\"s\":\"") == std::string::npos ? 0 : kSlot) | qualityFlags(l)
                                                | (spotSummaryLine(k, l) ? kSpotSum : 0));
        n.bytes = (uint32_t)std::min<uint64_t>((uint64_t)st.st_size, 0xffffffffu);
        n.radios = radioBits(l);
        n.q10 = qualityMargin10(l);   // ★★ 12-13 strongest first
        { const double t = lineNum(l, "t"); n.t = t > 0 && t < 4294967295.0 ? (uint32_t)t : 0; }   // ★ beta92 the time range
        n.dx = (uint16_t)lineDx(l, k);                                                                 // ★★ b101 the DX key
        if (prev >= 0 && re == 1) {                       // ★ the item's new line, where it stands
            Row& r = c.rows[(size_t)prev];
            c.used -= r.bytes; c.kindN[r.kind]--; c.kindB[r.kind] -= r.bytes; c.liveIdx -= (uint64_t)r.len + 1;
            r = n;
            c.used += r.bytes; c.kindN[r.kind]++; c.kindB[r.kind] += r.bytes; c.liveIdx += (uint64_t)r.len + 1;
            return;
        }
        if (prev >= 0) kill((size_t)prev);                // ★ re 2: it moves to the newest
        c.rows.push_back(n);
        c.live++; c.used += n.bytes; c.kindN[n.kind]++; c.kindB[n.kind] += n.bytes; c.liveIdx += (uint64_t)n.len + 1;
    }
    /** ★ The table brought up to date with index.jsonl. Caller holds the directory lock (shared is enough) and
     *  cacheMtx_. A grown file: just its new tail. A new inode, a shorter file, another directory, or kRefreshSec
     *  since the whole was read: the whole again. */
    bool refresh(const std::string& dir) const {
        Cache& c = cache_;
        struct stat st{};
        const bool have = ::stat((dir + "/index.jsonl").c_str(), &st) == 0;
        const auto now = std::chrono::steady_clock::now();
        const bool whole = !c.valid || c.dir != dir || (have && (c.dev != st.st_dev || c.ino != st.st_ino))
            || (!have && c.ino != 0) || (have && (uint64_t)st.st_size < c.parsed) || now - c.built > std::chrono::seconds(kRefreshSec);
        if (whole) {
            c = Cache();
            c.dir = dir; c.valid = true; c.built = now;
            if (have) { c.dev = st.st_dev; c.ino = st.st_ino; c.rows.reserve((size_t)std::min<uint64_t>((uint64_t)st.st_size / 200 + 64, 2000000)); }
            ++fullReads_;
        }
        if (have && (uint64_t)st.st_size > c.parsed) {
            c.parsed = eachLine(dir, [&](uint64_t off, const std::string& l) { ingest(dir, off, l); }, c.parsed);
            ++cacheBuilds_;
        } else if (whole) ++cacheBuilds_;
        // ★ dead rows dropped from RAM once they are a quarter of the table (their lines stay in the file till compaction)
        if (c.rows.size() - c.live > std::max<size_t>(256, c.live / 4)) {
            c.rows.erase(std::remove_if(c.rows.begin(), c.rows.end(), [](const Row& r) { return (r.flags & kDead) != 0; }), c.rows.end());
            c.firstLive = 0;
        }
        return true;
    }
    /** The live line for `name` (a shared lock, the table, ONE pread). */
    bool liveLine(const std::string& name, std::string& l) const {
        if (!safeName(name)) return false;
        const std::string dir = this->dir();
        if (dir.empty()) return false;
        Lock fl(dir, true);
        std::lock_guard<std::mutex> ck(cacheMtx_);
        if (!refresh(dir)) return false;
        const long i = findLive(dir, name, true);
        if (i < 0) return false;
        const int fd = openIndex(dir);
        const bool got = fd >= 0 && lineAt(fd, cache_.rows[(size_t)i], l);
        if (fd >= 0) ::close(fd);
        return got;
    }

    /** ★★ OLDEST OUT until the gallery — its items AND its index — fits the assigned space; never one of `keep` (the item just written, an RTTY run still open), and
     *  never a kind below its newest kKindFloor while anything else can go. Each removal is ONE line appended
     *  ({"x":name}); the index is compacted (streamed) once its dead lines pass reserve() bytes.
     *  ★★ THE INDEX IS INSIDE THE SPACE: the live lines AND a reserve for dead lines (an eighth of the live index) are
     *     counted, and the file is compacted before its dead lines outgrow that reserve — so items + index file never
     *     pass the owner's size, at any item count. */
    void evictLocked(const std::string& dir, uint64_t limit, const std::set<std::string>& keep) {
        size_t maxItems; { std::lock_guard<std::mutex> lk(m_); maxItems = maxItems_; }
        std::lock_guard<std::mutex> ck(cacheMtx_);
        if (!refresh(dir)) return;
        Cache& c = cache_;
        std::set<uint32_t> keepH; for (auto& k : keep) keepH.insert(nameHash(k));
        std::string tomb;
        // ★★ V12 2026-11-02: the side stores beside the index (the AIS ship store) are inside the owner's space too
        const uint64_t side = sideBytes(dir);
        auto over = [&] { return c.used + c.liveIdx + side + reserve(limit) > limit || c.live > maxItems; };
        if (c.live > maxItems && !backstopLogged_.exchange(true))
            std::fprintf(stderr, "[gallery] !!!! BACKSTOP HIT: %zu items in %s (backstop %zu) — the index is corrupt or a writer is"
                                 " running away; the oldest are being removed. Normal use never gets here: the size limit governs.\n",
                         c.live, dir.c_str(), maxItems);
        const int fd = openIndex(dir);
        std::string l;
        for (int pass = 0; pass < 2 && fd >= 0 && over(); pass++) {
            for (size_t i = c.firstLive; i < c.rows.size() && over(); i++) {
                const Row& r = c.rows[i];
                if (r.flags & kDead) continue;
                if (pass == 0 && c.kindN[r.kind] <= kKindFloor) continue;   // ★ fair: this kind keeps its newest
                if (!lineAt(fd, r, l)) continue;
                const std::string f = lineStr(l, "f");
                if (keepH.count(r.h) && keep.count(f)) continue;
                if (safeName(f)) ::unlink(itemPath(dir, f).c_str());
                tomb += "{\"x\":\"" + jsonEsc(f) + "\"}\n";
                kill(i);
                if (tomb.size() >= 65536) { appendTombs(dir, tomb); tomb.clear(); if (!c.valid) break; }   // ★ RAM bounded
            }
            if (!c.valid) break;
        }
        if (fd >= 0) ::close(fd);
        if (!tomb.empty()) appendTombs(dir, tomb);
        if (c.valid && c.parsed > c.liveIdx + reserve(limit)) compactLocked(dir);
    }
    /** ★★★ b101 the owner's removal (remove()): every live row named in `want` — ONE pass over the table, a pread only for
     *  a row whose name hash matches — its file unlinked, {"x":name} added to `tomb` (flushed every 64 KB), the row killed.
     *  Found names leave `want`. `comp` (if given) collects the companions ("geo", "hl") the removed lines name. Caller
     *  holds the EXCLUSIVE lock and cacheMtx_. */
    void removeLocked(const std::string& dir, std::set<std::string>& want, std::string& tomb, RemoveResult& res,
                      std::set<std::string>* comp, bool companions) {
        Cache& c = cache_;
        std::set<uint32_t> wantH; for (auto& w : want) wantH.insert(nameHash(w));
        const int fd = openIndex(dir);
        std::string l;
        for (size_t i = c.firstLive; fd >= 0 && i < c.rows.size() && !want.empty(); i++) {
            const Row& r = c.rows[i];
            if ((r.flags & kDead) || !wantH.count(r.h) || !lineAt(fd, r, l)) continue;
            const std::string f = lineStr(l, "f");
            auto it = want.find(f);
            if (it == want.end()) continue;
            want.erase(it);
            if (comp) {
                const std::string g = lineStr(l, "geo"), h = lineStr(l, "hl");
                if (safeName(g)) comp->insert(g);
                if (safeName(h)) comp->insert(h);
            }
            ::unlink(itemPath(dir, f).c_str());
            tomb += "{\"x\":\"" + jsonEsc(f) + "\"}\n";
            (companions ? res.companions : res.removed)++;
            res.bytes += r.bytes;
            res.names.push_back(f);
            res.kinds.push_back(r.kind < c.kinds.size() ? c.kinds[r.kind] : std::string());
            kill(i);
            if (tomb.size() >= 65536) { appendTombs(dir, tomb); tomb.clear(); if (!c.valid) break; }   // ★ RAM bounded
        }
        if (fd >= 0) ::close(fd);
    }
    /** ★ Bytes kept for dead lines in the index (old versions, removals) between compactions: an eighth of the live
     *  index, at least min(64 KB, a sixteenth of the space). Caller holds cacheMtx_. */
    uint64_t reserve(uint64_t limit) const { return std::max<uint64_t>(cache_.liveIdx / 8, std::min<uint64_t>(65536, limit / 16)); }
    /** Removal lines appended. ★ We hold the exclusive lock, so what we appended is exactly the new tail — the table
     *  (which already killed those rows) just moves past it. */
    void appendTombs(const std::string& dir, const std::string& tomb) {
        Cache& c = cache_;
        struct stat before{}, after{};
        const bool had = ::stat((dir + "/index.jsonl").c_str(), &before) == 0;
        appendLine(dir, tomb);
        if (had && (uint64_t)before.st_size == c.parsed && ::stat((dir + "/index.jsonl").c_str(), &after) == 0
            && (uint64_t)after.st_size == c.parsed + tomb.size()) c.parsed = (uint64_t)after.st_size;
        else c.valid = false;
    }
    /** ★ The index rewritten with only its live lines, in list order — streamed (a pread per line, buffered writes),
     *  tmp + rename. Caller holds the EXCLUSIVE lock and cacheMtx_. */
    void compactLocked(const std::string& dir) {
        Cache& c = cache_;
        const std::string tmp = dir + "/index.jsonl.tmp";
        const int fd = openIndex(dir);
        FILE* out = fd >= 0 ? std::fopen(tmp.c_str(), "w") : nullptr;
        if (!out) { if (fd >= 0) ::close(fd); return; }
        std::vector<Row> rows; rows.reserve(c.live);
        uint64_t at = 0; bool okw = true; std::string l;
        for (size_t i = c.firstLive; i < c.rows.size() && okw; i++) {
            Row r = c.rows[i];
            if (r.flags & kDead) continue;
            if (!lineAt(fd, r, l)) { okw = false; break; }
            l = stripRe(l);
            okw = std::fwrite(l.data(), 1, l.size(), out) == l.size() && std::fputc('\n', out) != EOF;
            r.off = (uint32_t)at; r.len = (uint16_t)l.size();
            at += l.size() + 1;
            rows.push_back(r);
        }
        ::close(fd);
        okw = (std::fclose(out) == 0) && okw;
        struct stat st{};
        if (!okw || ::rename(tmp.c_str(), (dir + "/index.jsonl").c_str()) != 0 || ::stat((dir + "/index.jsonl").c_str(), &st) != 0) {
            ::unlink(tmp.c_str()); c.valid = false; return;
        }
        c.rows.swap(rows); c.firstLive = 0; c.parsed = at; c.liveIdx = at; c.dev = st.st_dev; c.ino = st.st_ino;
        ++compactions_;
    }
public:
    /** ★ Test seam: compactions this Store has done. */
    unsigned long compactions() const { return compactions_.load(); }
private:
    mutable std::mutex cacheMtx_;
    mutable Cache cache_;
    mutable std::atomic<unsigned long> cacheBuilds_{0}, fullReads_{0};
    std::atomic<unsigned long> compactions_{0};
    std::atomic<bool> backstopLogged_{false};

    mutable std::mutex m_;
    std::string dir_, radio_;
    std::vector<std::string> redact_;
    uint64_t limit_ = kDefaultLimit;
    size_t maxItems_ = kMaxItems;
    std::set<std::string> open_;
};

/** The one store this process writes to (the shim's background decoding and its listeners' decoders). */
inline Store& shared() { static Store s; return s; }

// ── NAVTEX messages, as the web client and the app cut them ─────────────────────────────────────────────────────
// ★★ A PORT OF src/utils/navtex.ts's NavtexAssembler (2026-10-05) — same matching rules, so the server saves exactly the
//    messages the box shows: ZCZC with ≥ 3 of 4 letters, a 4-character id with ≤ 2 lost; NNNN with ≥ 3 N's and the
//    4th LOST ('_'); no NNNN → closed "[end lost]" by the next header, a lost lock, or 75 s of quiet; text before any
//    header is a "[start lost]" message once it holds 16 letters/digits.
// ★★ 12-04 …unless its last line is NNN: then it is COMPLETE, closed as an NNNN closes it (Istanbul, M on 4209 kHz, sends
//    its messages back to back and the next one's phasing takes the fourth N's place — every message was "[end lost]"
//    and PARTIAL at 20 dB). The decoder's own count (op 0x07) arrives as the station moves on (NavtexRx::endAtNnn_), and
//    closes it at once (endAtNnn). A message cut off anywhere else is still "[end lost]".
// ★ Bounded: a segment that never meets a boundary is closed at kSegMax (a stuck decoder printing noise all night).
struct NavtexMsg {
    std::string id;           // B1B2B3B4, '_' where lost; empty = start lost
    std::string text;
    bool startLost = false, endLost = false;
    int64_t startedAt = 0;    // UTC seconds
    int lost = 0, chars = 0;
    bool haveFec = false; unsigned long fecClean = 0, fecRepaired = 0, fecLost = 0;
    int gaps = 0; int64_t gapMs = 0;   // ★ fades survived (navtex.ts navtexGapMarker) — shown in the text and the title
    /** ★ V12 beta 4: "B · Oostende, Belgium 🇧🇪" when the station could be named (navtex::label), else empty → "Station B". */
    std::string station;
    /** ★ 2026-11-01: why that station — plain English, this message's evidence (navtex::Resolution::why), in the file. */
    std::vector<std::string> why;
    /** ★★ beta96 (Stuart 11-26) — DISPLAY ONLY. The FEC split from op 0x07's longer form: both copies agreed, and both valid
     *  but different (counted in fecClean + fecRepaired already). */
    bool haveSplit = false; unsigned long fecAgreed = 0, fecDisagreed = 0;
    /** ★★ beta96 SNR TIMELINE: one slice per `sliceSec` seconds while the message arrived (≤ kMaxSlices, pairs merged
     *  when longer) — `tl` the slice's SNR (dB, whole), `tc` the CHARACTER INDEX in `text` where the slice ENDED (the
     *  slice covers tc[i-1]..tc[i]; text after the last one is the last one's). Empty = no measure (an older server). */
    std::vector<int> tl, tc; int sliceSec = 1;
    bool haveSnr = false; double snr = 0, sigDbfs = 0, noiseDbfs = 0;   ///< over the message (mean powers)
    int minSnr = 0, redPct = 0;   ///< the lowest slice; the share of characters decoded under 5 dB
};

/** ★★ beta96: the SNR colour scale (src/utils/snrColour.ts — the colour is the margin over NAVTEX's ~6 dB decode threshold
 *  in the bit bandwidth): < 9 dB red (at the edge: that text may be junk), 9–12 amber, ≥ 12 green. Keep with the TS. */
static constexpr double kSnrRed = 9, kSnrGreen = 12;
static constexpr size_t kMaxSlices = 120;

/** ★★ beta96: the index-line members for a NAVTEX message's quality (Meta::qualJson) — what is there, nothing else.
 *  "nqc"/"nqf"/"nql" characters clean (both copies agreed) / FEC / lost, "nqd" copies disagreed; "snr" mean SNR (dB, bit
 *  bandwidth), "sdb"/"ndb" signal / noise dBFS, "smin" the lowest slice, "red" % of characters under kSnrRed (9 dB), "ts" slice
 *  seconds, "tl" slice SNRs, "tc" their character ends. */
inline std::string navtexQualityJson(const NavtexMsg& m) {
    std::string o; char b[96];
    if (m.haveFec && m.haveSplit) {
        const unsigned long fec = m.fecClean + m.fecRepaired - std::min(m.fecAgreed, m.fecClean + m.fecRepaired);
        std::snprintf(b, sizeof b, ",\"nqc\":%lu,\"nqf\":%lu,\"nql\":%lu,\"nqd\":%lu", m.fecAgreed, fec, m.fecLost, m.fecDisagreed);
        o += b;
    }
    if (m.haveSnr && !m.tl.empty()) {
        std::snprintf(b, sizeof b, ",\"snr\":%.1f,\"sdb\":%.1f,\"ndb\":%.1f,\"smin\":%d,\"red\":%d,\"ts\":%d",
                      m.snr, m.sigDbfs, m.noiseDbfs, m.minSnr, m.redPct, m.sliceSec);
        o += b;
        o += ",\"tl\":["; for (size_t i = 0; i < m.tl.size(); i++) o += (i ? "," : "") + std::to_string(m.tl[i]); o += "]";
        o += ",\"tc\":["; for (size_t i = 0; i < m.tc.size(); i++) o += (i ? "," : "") + std::to_string(m.tc[i]); o += "]";
    }
    return o;
}
/** "Decode quality: 98.6 % clean · 1.2 % FEC · 0.2 % lost (512 characters; copies disagreed 0.4 %)" — "" without the split. */
inline std::string navtexQualityLine(const NavtexMsg& m) {
    if (!m.haveFec || !m.haveSplit) return "";
    const unsigned long n = m.fecClean + m.fecRepaired + m.fecLost;
    if (!n) return "";
    const unsigned long fec = m.fecClean + m.fecRepaired - std::min(m.fecAgreed, m.fecClean + m.fecRepaired);
    char b[200];
    std::snprintf(b, sizeof b, "Decode quality: %.1f %% clean \xc2\xb7 %.1f %% FEC \xc2\xb7 %.1f %% lost (%lu characters%s",
                  100.0 * m.fecAgreed / n, 100.0 * fec / n, 100.0 * m.fecLost / n, n, m.fecDisagreed ? "; copies disagreed " : ")");
    std::string o = b;
    if (m.fecDisagreed) { std::snprintf(b, sizeof b, "%.1f %%)", 100.0 * m.fecDisagreed / n); o += b; }
    return o;
}
/** "SNR 14 dB avg · lowest 3 dB · 22 % weak (signal -34 dBFS, noise -48 dBFS in 100 Hz)" — "" without a measure. */
inline std::string navtexSnrLine(const NavtexMsg& m) {
    if (!m.haveSnr || m.tl.empty()) return "";
    char b[200];
    std::snprintf(b, sizeof b, "SNR %.0f dB avg \xc2\xb7 lowest %d dB \xc2\xb7 %d %% weak (signal %.0f dBFS, noise %.0f dBFS in 100 Hz)",
                  m.snr, m.minSnr, m.redPct, m.sigDbfs, m.noiseDbfs);
    return b;
}

class NavtexAsm {
public:
    static constexpr int64_t kEndLostMs = 75000;
    /** ★★ A LOCK LOST FOR LESS THAN THIS IS A BLIP, NOT AN END — navtex.ts LOCK_BLIP_MS, the same rule (2026-10-22: NickB's
     *  clean 490 kHz messages came out as "[end lost]" + "[start lost]" pieces, each relock ~1 s after a resync). */
    static constexpr int64_t kLockBlipMs = 1500;
    static constexpr size_t  kOrphanMin = 16, kSegMax = 16384;
    std::function<void(const NavtexMsg&)> onMessage;

    /** All times are UTC MILLISECONDS (the message's startedAt is stored in seconds). */
    void push(const std::string& chunk, int64_t now) {
        if (chunk.empty()) return;
        if (seg_.empty()) segStartedAt_ = now;
        seg_ += chunk; lastTextAt_ = now;
        scan(now);
        if (seg_.size() > kSegMax) {      // ★ the bound: whatever this is, it is not a message any more
            if (inMsg_ || alnum(seg_) >= kOrphanMin) finish(build(seg_, true));
            seg_.clear(); sl_.clear(); sliceSec_ = 1; pend_ = Sl{ 0, 0, 0 }; pendN_ = 0; inMsg_ = false; scanFrom_ = 0; segStartedAt_ = now; cut_ = Cut();
        }
    }
    /** 75 s of nothing: an unfinished message ends "[end lost]". A lock lost and not regained within kLockBlipMs: the
     *  message ends where it was lost. */
    void tick(int64_t now) {
        if (!lastTextAt_ || now - lastTextAt_ < kEndLostMs) return;
        if (cut_.on && !cut_.relocked) { closeAtCut(now); return; }   // ★ silent for good while unlocked: ends at the loss
        if (inMsg_ || alnum(seg_) >= kOrphanMin) finish(build(seg_, true));
        seg_.clear(); sl_.clear(); sliceSec_ = 1; pend_ = Sl{ 0, 0, 0 }; pendN_ = 0; inMsg_ = false; scanFrom_ = 0; lastTextAt_ = 0; cut_ = Cut();
    }
    /** The decoder's lock (op 0x03, state 3 = reading). A loss is not an end until it outlasts a blip (see navtex.ts). */
    void lockState(int st, int64_t now) {
        const bool was = locked_;
        locked_ = st >= 3;
        if (was && !locked_) {
            lockLosses_++;
            if (inMsg_ || alnum(seg_) >= kOrphanMin) { if (!cut_.on || cut_.relocked) cut_ = Cut{ true, seg_.size(), now, false }; return; }
            seg_.clear(); sl_.clear(); sliceSec_ = 1; pend_ = Sl{ 0, 0, 0 }; pendN_ = 0; inMsg_ = false; scanFrom_ = 0; segStartedAt_ = now;
            return;
        }
        // ★★★ A FADE IS NOT AN END (Lenovo, beta3: 517.5 kHz lost lock 5–15 s at a time): carry on in the same message, the
        //     gap shown where it was ("[… signal lost 12 s …]") and the hunting garbage dropped. Only NNNN, a new ZCZC or
        //     75 s of silence close a message — navtex.ts, the same rule.
        if (!was && locked_ && cut_.on && !cut_.relocked) {
            const int64_t lost = now - cut_.atMs;
            if (lost >= kLockBlipMs) {
                const size_t at = std::min(cut_.at, seg_.size());
                char m[64]; std::snprintf(m, sizeof m, "\n[\xe2\x80\xa6 signal lost %lld s \xe2\x80\xa6]\n", (long long)std::max<int64_t>(1, (lost + 500) / 1000));
                seg_ = seg_.substr(0, at) + m;
                // ★ beta96: the slices of the fade (and the hunting garbage) cover the gap marker — that line reads red
                for (auto& x : sl_) if (x.at > at) x.at = seg_.size();
                if (pend_.at > at) pend_.at = seg_.size();
                gaps_++; gapMs_ += lost;
                scanFrom_ = std::min(scanFrom_, at);
            }
            cut_.relocked = true;
        }
    }
    /** ★★ 12-04 The decoder says a message has ended (its op 0x07) while the one arriving ends in a line of NNN — Istanbul's
     *  ending (see above): it is closed now, complete, so the count that follows attaches to it. True when one was closed. */
    bool endAtNnn(int64_t now) {
        if (cut_.on && !cut_.relocked) return false;   // a lock loss in this stretch: its own rules decide
        size_t at = 0;
        if (!nnnLast(seg_, at) || !(inMsg_ || alnum(seg_.substr(0, at)) >= kOrphanMin)) return false;
        finish(build(seg_.substr(0, at), false, at + 3));   // ★ its slices: up to the last N, as at an NNNN
        seg_.clear(); sl_.clear(); sliceSec_ = 1; pend_ = Sl{ 0, 0, 0 }; pendN_ = 0; inMsg_ = false; scanFrom_ = 0; segStartedAt_ = now; cut_ = Cut();
        return true;
    }
    /** The decoder stopped: what was arriving is saved as far as it got (end lost). */
    void flush() {
        if (inMsg_ || alnum(seg_) >= kOrphanMin) finish(build(seg_, true));
        seg_.clear(); sl_.clear(); sliceSec_ = 1; pend_ = Sl{ 0, 0, 0 }; pendN_ = 0; inMsg_ = false; scanFrom_ = 0; cut_ = Cut();
    }
    /** A retune: the text from here is another transmission — drop what was arriving (as the client's clearLive). */
    void clearLive() { seg_.clear(); sl_.clear(); sliceSec_ = 1; pend_ = Sl{ 0, 0, 0 }; pendN_ = 0; inMsg_ = false; scanFrom_ = 0; lastTextAt_ = 0; locked_ = false; cut_ = Cut(); gaps_ = 0; gapMs_ = 0; }
    /** ★★ beta96: one SNR SLICE from the decoder (op 0x08, a second's signal and noise, dBFS). Kept while a message — or
     *  text that may become one — is arriving, at the character count so far: the timeline is tied to the text. */
    void slice(double sigDbfs, double noiseDbfs) {
        if (!inMsg_ && seg_.empty()) return;          // between messages: nothing to tie it to
        // ★ every slice the same length: after a merge, `sliceSec_` decoder seconds make one
        pend_.sig += std::pow(10.0, sigDbfs / 10); pend_.noise += std::pow(10.0, noiseDbfs / 10); pend_.at = seg_.size();
        if (++pendN_ < sliceSec_) return;
        sl_.push_back({ pend_.sig / pendN_, pend_.noise / pendN_, pend_.at });
        pend_ = Sl{ 0, 0, 0 }; pendN_ = 0;
        if (sl_.size() > kMaxSlices) {                // ★ bounded: pairs merged, each slice twice as long
            std::vector<Sl> m;
            for (size_t i = 0; i + 1 < sl_.size(); i += 2) m.push_back({ (sl_[i].sig + sl_[i + 1].sig) / 2, (sl_[i].noise + sl_[i + 1].noise) / 2, sl_[i + 1].at });
            if (sl_.size() % 2) { const Sl& l = sl_.back(); pend_ = Sl{ l.sig * sliceSec_, l.noise * sliceSec_, l.at }; pendN_ = sliceSec_; }
            sl_.swap(m); sliceSec_ *= 2;              // ★ an odd last slice is half of the next one, not a short one
        }
    }
    /** Lock losses seen (blips included) — for the log. */
    unsigned long lockLosses() const { return lockLosses_; }

    static std::string subject(char b2) {
        switch (b2) {
            case 'A': return "Nav warning"; case 'B': return "Met warning"; case 'C': return "Ice report";
            case 'D': return "SAR / piracy"; case 'E': return "Weather forecast"; case 'F': return "Pilot / VTS";
            case 'G': return "AIS"; case 'H': return "LORAN"; case 'J': return "SATNAV"; case 'K': return "Other navaid";
            case 'L': return "Nav warning (more)"; case 'T': return "Test"; case 'Z': return "No messages on hand";
            case 'V': case 'W': case 'X': case 'Y': return "Special service";
            default: return b2 >= 'A' && b2 <= 'Z' ? std::string("Subject ") + b2 : "Subject ?";
        }
    }
    /** ★★ 12-04 "M · Istanbul, Turkey 🇹🇷 · DX 2,600 km" → "M · Istanbul, Turkey 🇹🇷". The gallery item carries the measured
     *  distance itself ("dx", vibe_gallery_dx.h — 2,570 km) and the clients draw it as the DX badge; the label's own
     *  rounded figure beside it read as a second, different distance. The label keeps it where no badge is (the box). */
    static std::string withoutDx(const std::string& label) {
        static const std::string kSeg = " \xc2\xb7 DX ";
        const size_t p = label.find(kSeg);
        if (p == std::string::npos) return label;
        size_t e = p + kSeg.size();
        while (e < label.size() && (std::isdigit((unsigned char)label[e]) || label[e] == ',')) e++;
        if (e == p + kSeg.size() || label.compare(e, 3, " km") != 0) return label;
        return label.substr(0, p) + label.substr(e + 3);
    }
    /** "Station G · Met warning · #98 · 2 repaired" — navtexTitle(); "B · Oostende, Belgium 🇧🇪 · …" once m.station is set. */
    static std::string title(const NavtexMsg& m) {
        const std::string mid = "\xc2\xb7";
        const std::string station = withoutDx(m.station);
        // ★ 2026-11-01: a start-lost message its own text names (navtex::startLostLabel) — "Start lost · N · Suspected Piombino…"
        if (m.startLost) return station.empty() ? std::string("Start lost") : "Start lost " + mid + " " + station;
        std::string t = !station.empty() ? station
                      : std::string("Station ") + (m.id.size() == 4 && m.id[0] >= 'A' && m.id[0] <= 'Z' ? std::string(1, m.id[0]) : "?");
        t += " " + mid + " " + subject(m.id.size() == 4 ? m.id[1] : '?');
        const bool serial = m.id.size() == 4 && std::isdigit((unsigned char)m.id[2]) && std::isdigit((unsigned char)m.id[3]);
        t += " " + mid + " #" + (serial ? m.id.substr(2) : "??");
        if (m.gaps) t += " " + mid + " gaps: " + std::to_string(m.gaps) + " (" + std::to_string((long long)((m.gapMs + 500) / 1000)) + " s)";
        if (m.haveFec) {
            if (m.fecRepaired) t += " " + mid + " " + std::to_string(m.fecRepaired) + " repaired";
            if (m.fecLost) t += " " + mid + " " + std::to_string(m.fecLost) + " lost";
            if (!m.fecRepaired && !m.fecLost) t += " " + mid + " no errors";
        }
        return t;
    }
    /** navtexBody() + navtexFileText()'s head — the file a listener's SAVE would have written. */
    static std::string fileText(const NavtexMsg& m, const std::string& where) {
        std::string head = "NAVTEX \xc2\xb7 " + title(m) + "\nReceived " + utcStamp(m.startedAt, "%Y-%m-%d %H:%M UTC");
        if (!m.haveFec && m.chars > 0) head += " \xc2\xb7 " + std::to_string((int)std::lround(100.0 * m.lost / m.chars)) + "% of characters lost";
        // ★ beta96: the FEC split and the SNR, each only when measured
        { const std::string q = navtexQualityLine(m), r = navtexSnrLine(m);
          if (!q.empty()) head += "\n" + q;
          if (!r.empty()) head += "\n" + r; }
        if (!where.empty()) head += "\n" + where;
        if (!m.why.empty()) { head += "\nWhy: "; for (size_t i = 0; i < m.why.size(); i++) head += (i ? "; " : "") + m.why[i]; }
        std::string body = m.startLost ? "[start lost]" : "ZCZC " + (m.id.empty() ? std::string("????") : m.id);
        if (!m.text.empty()) body += "\n" + m.text;
        body += m.endLost ? "\n[end lost]" : "\nNNNN";
        return head + "\n\n" + body + "\n";
    }

private:
    static bool upperOrLost(char c) { return (c >= 'A' && c <= 'Z') || c == '_'; }
    static bool digitOrLost(char c) { return (c >= '0' && c <= '9') || c == '_'; }
    static bool spaceCh(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
    static size_t alnum(const std::string& s) { size_t n = 0; for (char c : s) if (std::isalnum((unsigned char)c)) ++n; return n; }
    static bool zczcAt(const std::string& s, size_t i) {
        int hit = 0;
        for (int k = 0; k < 4; k++) {
            const char c = s[i + k];
            if (c == "ZCZC"[k]) hit++;
            else if (!(c == '_' || (c >= 'A' && c <= 'Z'))) return false;
        }
        return hit >= 3;
    }
    /** 1 = header (at..end, id), 0 = none, -1 = wait (the stream ends inside it). */
    static int headerAt(const std::string& s, size_t i, size_t& end, std::string& id) {
        if (i + 4 > s.size() || !zczcAt(s, i)) return 0;
        size_t j = i + 4; int sp = 0;
        while (j < s.size() && (s[j] == ' ' || s[j] == '\t') && sp < 3) { j++; sp++; }
        if (j + 4 > s.size()) {
            for (size_t k = j; k < s.size(); k++) if (!(k - j < 2 ? upperOrLost(s[k]) : digitOrLost(s[k]))) return 0;
            return -1;
        }
        id = s.substr(j, 4);
        if (!upperOrLost(id[0]) || !upperOrLost(id[1]) || !digitOrLost(id[2]) || !digitOrLost(id[3])) return 0;
        int lostInId = 0; for (char c : id) if (c == '_') lostInId++;
        if (lostInId > 2) return 0;
        if (s.compare(i, 4, "ZCZC") != 0) {
            if (j + 4 >= s.size()) return -1;
            const char after = s[j + 4];
            if (!spaceCh(after) && after != '_') return 0;
        }
        end = j + 4;
        return 1;
    }
    /** ★★ 12-04 The text's last line (trailing blanks aside) is exactly NNN: `at` = where that line's NNN begins. */
    static bool nnnLast(const std::string& s, size_t& at) {
        size_t e = s.size();
        while (e > 0 && spaceCh(s[e - 1])) e--;
        if (e < 3 || s.compare(e - 3, 3, "NNN") != 0) return false;
        if (e > 3 && s[e - 4] != '\r' && s[e - 4] != '\n') return false;
        at = e - 3;
        return true;
    }
    static bool nnnnAt(const std::string& s, size_t i) {
        if (i + 4 > s.size()) return false;
        int n = 0;
        for (int k = 0; k < 4; k++) { const char c = s[i + k]; if (c == 'N') n++; else if (c != '_') return false; }
        return n >= 3;
    }
    static std::string cleanText(const std::string& raw) {
        std::string o;
        for (size_t i = 0; i < raw.size(); i++) {
            if (raw[i] == '\r') { while (i + 1 < raw.size() && raw[i + 1] == '\r') i++; if (i + 1 < raw.size() && raw[i + 1] == '\n') i++; o += '\n'; }
            else o += raw[i];
        }
        size_t a = 0;
        // leading blank lines (spaces/tabs then a newline) trimmed
        for (;;) {
            size_t k = a; while (k < o.size() && (o[k] == ' ' || o[k] == '\t')) k++;
            if (k < o.size() && o[k] == '\n') a = k + 1; else break;
        }
        size_t b = o.size(); while (b > a && std::isspace((unsigned char)o[b - 1])) b--;
        return o.substr(a, b - a);
    }
    /** ★★ beta96: the slices of `body` (those that ended within its first `upto` raw characters — all of them when
     *  upto = npos), mapped onto the CLEANED text, and the message's SNR figures from them. */
    void quality(NavtexMsg& m, const std::string& body, size_t upto) const {
        std::vector<Sl> sv = sl_;
        if (pendN_) sv.push_back({ pend_.sig / pendN_, pend_.noise / pendN_, pend_.at });   // a part-made last slice counts
        size_t n = 0; while (n < sv.size() && (upto == std::string::npos || sv[n].at <= upto)) n++;
        if (!n) return;
        // raw offset → cleaned offset: cleanText's own walk (CR runs + optional LF → one '\n'), then its leading trim
        std::vector<size_t> map(body.size() + 1, 0);
        size_t o = 0;
        for (size_t i = 0; i < body.size(); i++) {
            map[i] = o;
            if (body[i] == '\r') { size_t j = i; while (j + 1 < body.size() && body[j + 1] == '\r') map[++j] = o; if (j + 1 < body.size() && body[j + 1] == '\n') map[++j] = o; i = j; o++; }
            else o++;
        }
        map[body.size()] = o;
        size_t lead = 0;   // the leading blank lines cleanText trims, in cleaned characters
        { std::string c; for (size_t i = 0; i < body.size(); i++) { if (body[i] == '\r') { while (i + 1 < body.size() && body[i + 1] == '\r') i++; if (i + 1 < body.size() && body[i + 1] == '\n') i++; c += '\n'; } else c += body[i]; }
          for (;;) { size_t k = lead; while (k < c.size() && (c[k] == ' ' || c[k] == '\t')) k++; if (k < c.size() && c[k] == '\n') lead = k + 1; else break; } }
        double ss = 0, nn = 0, lo = 1e9; size_t red = 0, all = 0, prev = 0;
        for (size_t i = 0; i < n; i++) {
            const double db = 10 * std::log10(std::max(1e-30, sv[i].sig) / std::max(1e-30, sv[i].noise));
            size_t e = map[std::min(sv[i].at, body.size())];
            e = e > lead ? e - lead : 0; e = std::min(e, m.text.size());
            if (i + 1 == n) e = m.text.size();        // what came after the last slice is the last slice's
            for (size_t k = prev; k < e; k++) if (!std::isspace((unsigned char)m.text[k])) { all++; if (db < kSnrRed) red++; }
            prev = std::max(prev, e);
            m.tl.push_back((int)std::lround(std::max(-99.0, std::min(99.0, db))));
            m.tc.push_back((int)e);
            ss += sv[i].sig; nn += sv[i].noise; lo = std::min(lo, db);
        }
        m.haveSnr = true; m.sliceSec = sliceSec_;
        m.sigDbfs = 10 * std::log10(std::max(1e-30, ss / n)); m.noiseDbfs = 10 * std::log10(std::max(1e-30, nn / n));
        m.snr = m.sigDbfs - m.noiseDbfs; m.minSnr = (int)std::lround(std::max(-99.0, lo));
        m.redPct = all ? (int)std::lround(100.0 * red / all) : 0;
    }
    NavtexMsg build(const std::string& raw, bool endLost, size_t upto = std::string::npos) {
        // ★★ 12-04 an end "lost" whose last line is NNN is no loss: complete, the NNN read as its NNNN (see above)
        size_t nnn = 0;
        const bool atNnn = endLost && nnnLast(raw, nnn);
        if (atNnn) endLost = false;
        const std::string body = atNnn ? raw.substr(0, nnn) : raw;
        NavtexMsg m;
        m.text = cleanText(body);
        quality(m, body, upto);
        for (char c : m.text) { if (c == '_') { m.lost++; m.chars++; } else if (std::isalnum((unsigned char)c)) m.chars++; }
        m.endLost = endLost;
        m.gaps = gaps_; m.gapMs = gapMs_;
        if (inMsg_) { m.id = hdrId_; m.startedAt = hdrAt_ / 1000; }
        else { m.startLost = true; m.startedAt = segStartedAt_ / 1000; }
        return m;
    }
    void closeAtCut(int64_t now) {
        const std::string body = seg_.substr(0, std::min(cut_.at, seg_.size()));
        cut_ = Cut();
        for (auto& x : sl_) x.at = std::min(x.at, body.size());   // ★ the lost stretch's slices end the message
        pend_.at = std::min(pend_.at, body.size());
        if (inMsg_ || alnum(body) >= kOrphanMin) finish(build(body, true));
        seg_.clear(); sl_.clear(); sliceSec_ = 1; pend_ = Sl{ 0, 0, 0 }; pendN_ = 0; inMsg_ = false; scanFrom_ = 0; segStartedAt_ = now;
    }
    void finish(const NavtexMsg& m) { gaps_ = 0; gapMs_ = 0; if (onMessage) onMessage(m); }
    void scan(int64_t now) {
        for (;;) {
            int kind = 0; size_t at = 0, end = 0; std::string id; long waitAt = -1;
            for (size_t i = scanFrom_; i + 4 <= seg_.size(); i++) {
                size_t e = 0; std::string hid;
                const int h = headerAt(seg_, i, e, hid);
                if (h < 0) { waitAt = (long)i; break; }
                if (h > 0) { kind = 1; at = i; end = e; id = hid; break; }
                if (nnnnAt(seg_, i)) { kind = 2; at = i; end = i + 4; break; }
            }
            if (!kind) { scanFrom_ = waitAt >= 0 ? (size_t)waitAt : (seg_.size() > 3 ? seg_.size() - 3 : 0); return; }
            // ★ A lock lost in this segment: a new HEADER = a takeover, the message ends at the cut; NNNN = it was a blip.
            const size_t upto = (cut_.on && kind == 1) ? std::min(cut_.at, at) : at;
            cut_ = Cut();
            const std::string before = seg_.substr(0, upto);
            // ★ beta96: the slices that ended inside `before` are its (an NNNN's slice up to its last N); the rest move on
            const size_t sUpto = kind == 2 ? end : upto;
            if (kind == 2) {
                if (inMsg_ || alnum(before) >= kOrphanMin) finish(build(before, false, sUpto));
                inMsg_ = false;
            } else {
                if (inMsg_ || alnum(before) >= kOrphanMin) finish(build(before, true, sUpto));
                inMsg_ = true; hdrId_ = id; hdrAt_ = now; gaps_ = 0; gapMs_ = 0;
            }
            { size_t k = 0; while (k < sl_.size() && sl_[k].at <= sUpto) k++;
              sl_.erase(sl_.begin(), sl_.begin() + (long)k);
              for (auto& x : sl_) x.at = x.at > end ? x.at - end : 0;
              pend_.at = pend_.at > end ? pend_.at - end : 0;
              if (kind == 2 || sl_.empty()) { sl_.clear(); sliceSec_ = 1; pend_ = Sl{ 0, 0, 0 }; pendN_ = 0; } }   // after NNNN: between messages
            seg_.erase(0, end);
            segStartedAt_ = now; scanFrom_ = 0;
        }
    }
    std::string seg_;
    bool inMsg_ = false, locked_ = false;
    std::string hdrId_;
    int64_t hdrAt_ = 0, segStartedAt_ = 0, lastTextAt_ = 0;
    size_t scanFrom_ = 0;
    struct Cut { bool on = false; size_t at = 0; int64_t atMs = 0; bool relocked = false; } cut_;
    unsigned long lockLosses_ = 0;
    int gaps_ = 0; int64_t gapMs_ = 0;
    struct Sl { double sig, noise; size_t at; };     // ★ beta96: linear powers; `at` = seg_ length when it ENDED
    std::vector<Sl> sl_; int sliceSec_ = 1;
    Sl pend_{ 0, 0, 0 }; int pendN_ = 0;           // the decoder seconds of the slice being made (after a merge)
};

} // namespace gallery
} // namespace vibe
