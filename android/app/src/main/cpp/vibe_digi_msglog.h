// vibe_digi_msglog.h — ★★★ b101 THE DIGITAL SPOTS' MESSAGE LOG: every FT8 / FT4 / FT2 / WSPR / JS8 / Q65 / FST4 / JTTY / PSK
// (and the band skimmers' CW / RTTY) decode this server makes, KEPT 24 h in RAM and on disk (docs/v12/DIGI-MSGS.md).
//
// ★★★ WHY (Stuart, 2026-11-30): "is it possible to save the ft8 etc messages and view them in the list on the map with the
//     expand and explain buttons?" — the AMATEUR map's list gets a MESSAGES tab (as the AIR & SEA map's datalink one), with the
//     decoder box's EXPAND and EXPLAIN. The station store (vibe_station_store.h) keeps one row per CALL; this keeps every
//     MESSAGE: "CQ DL7ARV JO62", "G4ABC DL7ARV -12", "DL7ARV G4ABC RR73" …
//
// ★ THE ENGINE IS THE DATALINK LOG's (vibe_msglog.h — RAM ceiling from the box's RAM, hourly files in <gallery>/.digimsgs,
//   one log per server under a flock, numbers never going back across restarts, the 24 h trim, the disk bound, paging back,
//   one key over the whole day, the total). This file is the RECORD and the de-duplication.
//
// ★ WHAT IS KEPT: what the station put on the air for everyone (amateur traffic is meant for anyone to hear) — the spot as
//   the decoder host already sends it to every listener (vibe_decoder_host.h emitSpot's digital_spot frame): mode, the
//   sender's call and locator, band, SNR, RF, DT, the decoded message (≤ 48 characters, printable ASCII), what a skimmer
//   heard it doing ("how"), the satellite it came through. NEVER anything about a listener. Only spots past the false-decode
//   filter (vibe_callsign_entity.h) — the same set the map draws.
//
// ★ KEYS (key=, "tap a station → its messages"): the sender's CALL, its LOCATOR (4 and 6 characters), and every call-like
//   word of the message — so a station's list holds what it SENT and what was SENT TO IT (the QSO both ways). Exact: the
//   index counts precisely the keys hasKey matches (kExactKeyIndex).
//
// ★ ONE DECODE, ONE MESSAGE: a listener's FT8 run and background decoding on the same band hear the same slot — the second
//   copy (same mode, band, slot and message) is dropped here (kDedup recent, bounded). Two RADIOS hearing it are two
//   processes and two receptions: both kept.
//
// ── The file ── one message a line, tab-separated, 12 fields:  seq  t  mode  call  grid  band  snr  hz  dt  via  how  msg
//   (t: the slot's start, UTC s with a tenth; snr: dB; hz: RF; dt: s or empty). ~70 bytes a typical FT8 message.
// ── Bounds ── RAM rows = mapceil::rows(384 B, 1500, 65536): 256 MB → 5 461 · 1 GB → 21 845 · 3 GB+ → 65 536 (2 / 8 / 24 MB);
//   disk 24 h, ≤ 128 MB (kDiskMaxBytes) and never the disk's last 64 MB; de-dup ring 8 192 × 8 B.
#pragma once
#include "vibe_msglog.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_set>

namespace vibedigi {

/** One decoded message. */
struct DigiMsg {
    unsigned long long seq = 0;
    double t = 0;                 ///< UTC s: the slot's start (the time WSJT-X shows), else when it was decoded
    std::string mode, call, grid, band, via, how, msg;
    int snr = 0;
    double hz = 0;                ///< RF (Hz)
    float dt = NAN;               ///< WSJT-X's DT (s); NaN = the mode has none
};

/** Off the air: printable ASCII only, runs of spaces as one, at most `cap` characters (no escaping — JSON escapes later). */
inline std::string cleanText(const std::string& in, size_t cap) {
    std::string o; bool space = false;
    for (char ch : in) {
        const unsigned char u = (unsigned char)ch;
        if (u < 0x20 || u >= 0x7f || u == ' ') { if (u == ' ' || u == '\t' || u == '\n' || u == '\r') space = !o.empty(); continue; }
        if (o.size() >= cap) break;
        if (space) { if (o.size() + 1 >= cap) break; o.push_back(' '); space = false; }
        o.push_back(ch);
    }
    return o;
}
/** A field of the whitelist the spot frames use (A–Z a–z 0–9 / - + .), at most `cap`. */
inline std::string cleanWord(const std::string& in, size_t cap) {
    std::string o;
    for (char ch : in) {
        if (o.size() >= cap) break;
        const unsigned char u = (unsigned char)ch;
        if (std::isalnum(u) || u == '/' || u == '-' || u == '+' || u == '.') o.push_back(ch);
    }
    return o;
}
inline std::string upper(std::string s) { for (char& c : s) c = (char)std::toupper((unsigned char)c); return s; }
/** A word of a message that names a station: letters AND a digit, 3–12 of A–Z 0–9 /, brackets of a hashed call dropped. */
inline std::string callWord(const std::string& w) {
    std::string s; for (char c : w) if (c != '<' && c != '>') s.push_back((char)std::toupper((unsigned char)c));
    if (s.size() < 3 || s.size() > 12) return std::string();
    bool letter = false, digit = false;
    for (char c : s) { if (c >= 'A' && c <= 'Z') letter = true; else if (c >= '0' && c <= '9') digit = true; else if (c != '/') return std::string(); }
    return letter && digit ? s : std::string();
}

struct DigiRec {
    using Msg = DigiMsg;
    static constexpr size_t kBytesPerRow = 384;                  ///< the struct (7 strings) + a message's heap block, honestly
    static constexpr size_t kRamFloor = 1500;
    static constexpr size_t kRamHardMax = 65536;
    static constexpr uint64_t kDiskMaxBytes = 128ull << 20;      ///< an all-band skimmer's day (~1.7 M messages) needs ~120 MB
    static constexpr bool kExactKeyIndex = true;

    static void field(std::string& o, const std::string& s) { for (char c : s) o += (c == '\t' || c == '\n' || c == '\r') ? ' ' : c; }
    static void line(const DigiMsg& m, std::string& o) {
        char b[96];
        std::snprintf(b, sizeof b, "%llu\t%.1f\t", m.seq, m.t); o += b;
        field(o, m.mode); o += '\t'; field(o, m.call); o += '\t'; field(o, m.grid); o += '\t'; field(o, m.band); o += '\t';
        std::snprintf(b, sizeof b, "%d\t%.0f\t", m.snr, m.hz); o += b;
        if (!std::isnan(m.dt)) { std::snprintf(b, sizeof b, "%.2f", (double)m.dt); o += b; }
        o += '\t'; field(o, m.via); o += '\t'; field(o, m.how); o += '\t'; field(o, m.msg); o += '\n';
    }
    static bool parse(const char* p, size_t n, DigiMsg& m, bool full = true) {
        const char* f[12]; size_t len[12]; size_t k = 0; const char* s = p;
        for (size_t i = 0; i <= n && k < 12; ++i) if (i == n || p[i] == '\t') { f[k] = s; len[k] = (size_t)(p + i - s); ++k; s = p + i + 1; }
        if (k != 12) return false;
        char nb[32];
        auto num = [&](int i) -> const char* { const size_t l = std::min<size_t>(len[i], sizeof nb - 1); std::memcpy(nb, f[i], l); nb[l] = 0; return nb; };
        m.seq = std::strtoull(num(0), nullptr, 10); if (!m.seq) return false;
        m.t = std::atof(num(1));
        // the keys (call, grid, msg) always — a key filter reads them on a !full scan
        m.call.assign(f[3], len[3]); m.grid.assign(f[4], len[4]); m.msg.assign(f[11], len[11]);
        if (!full) return true;
        m.mode.assign(f[2], len[2]); m.band.assign(f[5], len[5]);
        m.snr = std::atoi(num(6)); m.hz = std::atof(num(7));
        m.dt = len[8] ? (float)std::atof(num(8)) : NAN;
        m.via.assign(f[9], len[9]); m.how.assign(f[10], len[10]);
        return true;
    }
    /** Each key once: the call, the locator (4, and 6 where sent), the message's call-like words. */
    static constexpr const char* kConfirmedKey = "@C";
    template <class F> static void keys(const DigiMsg& m, F f) {
        std::string seen[16]; size_t n = 0;
        auto once = [&](const std::string& k) {
            if (k.empty()) return;
            for (size_t i = 0; i < n; ++i) if (seen[i] == k) return;
            if (n < 16) seen[n++] = k;
            f(k);
        };
        // ★★ V12 11-30 "@C" = CONFIRMED (everything but a skimmer's UNCONFIRMED text): the list's default asks key=@C, its
        //    UNCONFIRMED toggle asks for every message (key '') — counted from the index like any key, so pages and totals stay
        //    true. First, so the 16-key bound never drops it; rebuilt from the lines on load (older hours gain it too).
        if (m.how != "UNCONF") once(kConfirmedKey);
        once(upper(m.call));
        const std::string g = upper(m.grid);
        if (g.size() >= 4) once(g.substr(0, 4));
        if (g.size() > 4) once(g);
        size_t a = 0;
        while (a < m.msg.size()) {
            while (a < m.msg.size() && m.msg[a] == ' ') ++a;
            size_t b = a; while (b < m.msg.size() && m.msg[b] != ' ') ++b;
            if (b > a) once(callWord(m.msg.substr(a, b - a)));
            a = b;
        }
    }
    static bool hasKey(const DigiMsg& m, const std::string& key) {
        if (key.empty()) return true;
        bool hit = false;
        keys(m, [&](const std::string& k) { if (k == key) hit = true; });
        return hit;
    }
    static std::string keyNorm(const std::string& k) {
        std::string s; for (char c : k) if (c != '<' && c != '>' && c != ' ') s.push_back((char)std::toupper((unsigned char)c));
        return s.size() > 16 ? s.substr(0, 16) : s;
    }
    static uint32_t queryHash(const std::string& key) { return vibe::msglog::hash(key); }
    static size_t approxBytes(const DigiMsg& m) { return 40 + m.mode.size() + m.call.size() + m.grid.size() + m.band.size() + m.via.size() + m.how.size() + m.msg.size(); }
};

/** JSON's string body (", \\ and control bytes escaped). */
inline std::string jsonEsc(const std::string& s) {
    std::string o; o.reserve(s.size() + 4);
    for (char c : s) { const unsigned char u = (unsigned char)c; if (c == '"' || c == '\\') { o += '\\'; o += c; } else if (u < 0x20) o += ' '; else o += c; }
    return o;
}

/** The digital spots' message log: the engine, the de-duplication, and the JSON. */
class DigiLog : public vibe::msglog::Log<DigiRec> {
public:
    using Base = vibe::msglog::Log<DigiRec>;
    static constexpr size_t kTextMax = 120;      ///< ★★ V12 11-30 a CW / RTTY skimmer's over (how TEXT / UNCONF, vibe_skim_text_msgs.h)
    static constexpr size_t kMsgMax = 48;        ///< FT8's longest standard message is 22, ≤ 37 with a compound call; JS8's frame
    static constexpr size_t kDedup = 8192;       ///< the recent decodes remembered for the second copy (~2.7 min at 50/s)
    explicit DigiLog(Opts o = Opts()) : Base(o) {}

    /** ★ One decode heard (the decoder host's spot, after the false-decode filter): cleaned, the second copy of the same
     *  decode dropped, into the log's pending. Cheap — a hash, a set insert, a deque push; the disk is the log's thread's. */
    bool note(const std::string& mode, const std::string& call, const std::string& grid, const std::string& band, int snr, double hz,
              double t, float dt, const std::string& msg, const std::string& how = std::string(), const std::string& via = std::string()) {
        DigiMsg m;
        m.mode = cleanWord(mode, 16); m.call = upper(cleanWord(call, 16)); m.grid = cleanWord(grid, 8); m.band = cleanWord(band, 8);
        m.via = cleanText(via, 40); m.how = cleanWord(how, 8);
        const bool text = m.how == "TEXT" || m.how == "UNCONF";
        m.msg = cleanText(msg, text ? kTextMax : kMsgMax);
        // ★★ V12 11-30 an UNCONFIRMED over (a skimmer's text with no call yet) is the one message without a call
        if (m.mode.empty() || (m.call.empty() && !(m.how == "UNCONF" && !m.msg.empty())) || !std::isfinite(t) || t <= 0) return false;
        m.snr = std::max(-99, std::min(99, snr)); m.hz = std::isfinite(hz) && hz > 0 ? hz : 0; m.t = t;
        m.dt = std::isfinite(dt) ? dt : NAN;
        // the same decode twice (a listener's run and background decoding on one band, a re-spot of a slot): once
        const std::string id = m.mode + '|' + m.band + '|' + std::to_string((long long)std::llround(t)) + '|' + (m.msg.empty() ? m.call + '|' + m.how : m.msg);
        const uint64_t h = ((uint64_t)vibe::msglog::hash(id) << 32) | vibe::msglog::hash(id + "#");
        {
            std::lock_guard<std::mutex> lk(dm_);
            if (!seen_.insert(h).second) { ++dups_; return false; }
            ring_.push_back(h);
            while (ring_.size() > kDedup) { seen_.erase(ring_.front()); ring_.pop_front(); }
        }
        add(std::move(m));
        return true;
    }
    uint64_t dups() { std::lock_guard<std::mutex> lk(dm_); return dups_; }

    /** The answer: {"v":2, … "msgs":[{"id","t","mode","call","grid","band","snr","hz","dt","via","how","msg"}]} (empty ones left out). */
    std::string json(double now, const Query& q) {
        return jsonWith(now, q, [](std::string& o, const DigiMsg& m) {
            o += ",\"mode\":\"" + jsonEsc(m.mode) + "\",\"call\":\"" + jsonEsc(m.call) + "\"";
            if (!m.grid.empty()) o += ",\"grid\":\"" + jsonEsc(m.grid) + "\"";
            if (!m.band.empty()) o += ",\"band\":\"" + jsonEsc(m.band) + "\"";
            char b[96]; std::snprintf(b, sizeof b, ",\"snr\":%d,\"hz\":%.0f", m.snr, m.hz); o += b;
            if (!std::isnan(m.dt)) { std::snprintf(b, sizeof b, ",\"dt\":%.2f", (double)m.dt); o += b; }
            if (!m.via.empty()) o += ",\"via\":\"" + jsonEsc(m.via) + "\"";
            if (!m.how.empty()) o += ",\"how\":\"" + jsonEsc(m.how) + "\"";
            if (!m.msg.empty()) o += ",\"msg\":\"" + jsonEsc(m.msg) + "\"";
        });
    }

private:
    std::mutex dm_;
    std::unordered_set<uint64_t> seen_;
    std::deque<uint64_t> ring_;
    uint64_t dups_ = 0;
};

/** ★ The process's one log (the server sets its folder — setGallery: <gallery>/.digimsgs; '' = RAM only). */
inline DigiLog& sharedLog() { static DigiLog l; return l; }

} // namespace vibedigi
