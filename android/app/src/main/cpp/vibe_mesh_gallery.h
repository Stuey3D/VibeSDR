// vibe_mesh_gallery.h — THE MESH NETWORKS' PUBLIC MESSAGES IN THE GALLERY, one item per network per UTC clock hour (b98).
//
// ★★★ WHY (Stuart, 2026-11-28): "we log meshcore repeaters and can view public meshcore messages, i'd like to be able to
//     store these public messages in a time stamped list in the gallery split every hour. same with the other mesh network
//     public channel messages." ISM mode's LoRa decoders already show the public channels live (vibe_lora_track.h); this
//     keeps them, so a morning's reading of the night's mesh chat is possible.
//
// ── What an item is ─────────────────────────────────────────────────────────────────────────────────────────────
//  • ONE ITEM PER NETWORK PER UTC HOUR — kind "meshlog", slot "meshlog-<net>-YYYY-MM-DD-HH", titled
//      "MeshCore public · 14:00–15:00 UTC · 37 messages"
//    and listed at the hour's start ("t"). Its index line also carries ,"mnet":"meshcore","mn":37,"mx":0 (the network, the
//    messages kept, the ones past the cap) so the clients draw the title in the VIEWER's local time. An hour with nothing
//    heard has no item. The current hour's item grows (appended once a minute); the next message after the hour starts a
//    new item. UTC boundaries, so a clock change (BST ↔ GMT) never makes an hour of 0 or 120 minutes.
//  • A READABLE .txt, the house shape (" · " between fields, the time first), one message a line:
//        14:03:12 · Public · Alice · a1b2c3d4 · 2 · a3 9f · 7.5 · -42 · 869.525 · hello from the hill
//    time (UTC) · channel · sender · sender id · hops · route · SNR dB · level dBFS · MHz · the message ("-" = not known).
//    The message is the LAST field, so a " · " inside it is still the message. The clients parse it into their list
//    (src/utils/meshLog.ts — keep the two in step); an older client shows it as plain text, which reads fine.
//
// ★★★ PUBLIC ONLY. What reaches here passed vibelora::publicText: a broadcast on a published channel. A direct message, a
//     private channel's traffic, anything encrypted to someone else is never decoded, so it can never be written. Stuart
//     (2026-11-28): these are public messages — anyone who can open the gallery may read them; no redaction. The owner's
//     switch "Keep public mesh messages in the gallery" (blocked-modes token "lora-meshlog", under LoRa) turns the log off.
//
// ★★★ ONE LOG PER SERVER (feedback_logs_server_wide_except_dxlog): every radio process on the box writes the SAME hour's
//     item (vibe_gallery_shared.h: the shared flock, the item found by its slot alone). A message heard by two radios, or
//     relayed back by a repeater after a radio heard it first-hand, is ONE line: under the lock the item's tail (and, in
//     the hour's first 10 minutes, the previous hour's) is read and a line with the same channel, sender, id and text
//     within kDupSec is the same message — the first radio's line stands. The counts live in a shared state file
//     (<gallery>/.shared/<slot>.state), so every radio's title agrees and a restart carries on.
//
// ★★ NEVER A WRITE PER MESSAGE (the RAM-buffered rule of every continuous decoder): held in RAM, appended every minute or
//    8 KB, at the hour's end and when ISM stops (finish → flush). A power cut loses at most a minute.
// ★★ BOUNDED (256 MB boards, feedback_memory_floor_256mb): at most kMaxPerHour messages AND kMaxBytes an item; past
//    either they are counted ("… N more not stored"), never written.
//    ★ THE CAP IS MEASURED, NOT GUESSED (Stuart 11-28: "could be overkill or nowhere near enough"). The Pi 500's own daily
//      ISM logs (2026-11-23 → 11-28, 39 hours of ISM on 868, read over HTTP, nothing changed): MeshCore only — 548 public
//      messages in 34 hours, busiest hour 58, p95 39, median 13; the longest line 205 bytes. kMaxPerHour 500 is 8.6× the
//      busiest hour seen; kMaxBytes 256 KB holds 500 long messages (~500 B each at the line's own field caps). The RAM buffer holds at most kMaxPending lines. Every
//    item counts against the owner's gallery space like any other and goes oldest first.
#pragma once
#include "vibe_gallery.h"
#include "vibe_gallery_shared.h"
#include "vibe_ism_sink.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace vibe {
namespace meshgal {

static const char* const kDot = " \xc2\xb7 ";   // " · "

/** "MeshCore", "Meshtastic", "MeshCom", "FANET", "LoRa APRS" — the network as people name it. */
inline const char* netName(const std::string& n) {
    return n == "meshcore" ? "MeshCore" : n == "meshtastic" ? "Meshtastic" : n == "meshcom" ? "MeshCom"
         : n == "fanet" ? "FANET" : n == "loraaprs" ? "LoRa APRS" : "LoRa";
}
/** The networks whose public messages are kept (anything else is not a mesh network's public channel). */
inline bool knownNet(const std::string& n) {
    return n == "meshcore" || n == "meshtastic" || n == "meshcom" || n == "fanet" || n == "loraaprs";
}
/** A value as one field may hold it: printable, no " · " inside (the separator), no "-" alone ("not known"), capped. */
inline std::string fieldSafe(const std::string& s, size_t cap = 48) {
    std::string o = gallery::printable(s, cap), r;
    for (size_t i = 0; i < o.size(); ++i) {
        if ((unsigned char)o[i] == 0xC2 && i + 1 < o.size() && (unsigned char)o[i + 1] == 0xB7) { r += '-'; ++i; continue; }
        r += o[i];
    }
    while (!r.empty() && r.back() == ' ') r.pop_back();
    while (!r.empty() && r.front() == ' ') r.erase(0, 1);
    return r.empty() || r == "-" ? std::string("-") : r;
}
/** The message: printable, one line, at most 400 bytes (a MeshCore message is ≤ ~160, Meshtastic ≤ 237). */
inline std::string textSafe(const std::string& s) {
    std::string o = gallery::printable(s, 400);
    while (!o.empty() && o.back() == ' ') o.pop_back();
    return o.empty() ? std::string("-") : o;
}
inline std::string num(double v, int dp) {
    if (!std::isfinite(v)) return "-";
    char b[32]; std::snprintf(b, sizeof b, "%.*f", dp, v);
    if (std::strcmp(b, "-0") == 0 || std::strcmp(b, "-0.0") == 0) return dp ? "0.0" : "0";
    return b;
}

/** One message, as a line of the item (no newline). */
inline std::string lineOf(int64_t t, const vibeism::MeshText& m) {
    return gallery::utcStamp(t, "%H:%M:%S") + kDot + fieldSafe(m.channel, 32) + kDot + fieldSafe(m.from, 48) + kDot
         + fieldSafe(m.node, 24) + kDot + (m.hops >= 0 ? std::to_string(m.hops) : std::string("-")) + kDot
         + fieldSafe(m.route, 200) + kDot + num(m.snr, 1) + kDot + num(m.level, 0) + kDot
         + (m.freqHz > 0 ? num(m.freqHz / 1e6, 3) : std::string("-")) + kDot + textSafe(m.text);
}

/** A line of an item, parsed back. False for anything that is not a message line (the head, a note). */
struct Parsed { int secs = -1; std::string channel, from, node, text; };
inline bool parseLine(const std::string& l, Parsed& p) {
    const int s = gallery::sharedday::lineSecs(l);
    if (s < 0 || l.compare(8, 4, kDot) != 0) return false;
    std::vector<std::string> f; size_t q = 12;
    for (int i = 0; i < 8; ++i) { const size_t d = l.find(kDot, q); if (d == std::string::npos) return false; f.push_back(l.substr(q, d - q)); q = d + 4; }
    p.secs = s % 3600; p.channel = f[0]; p.from = f[1]; p.node = f[2]; p.text = l.substr(q);   // ★ secs: into ITS hour
    return true;
}
/** ★ What makes two lines ONE message: channel, sender, sender id and text (never the time, hops, route or SNR — two
 *  radios, or a relayed copy, differ in those). */
inline std::string keyOf(const Parsed& p) { return p.channel + "\x1f" + p.from + "\x1f" + p.node + "\x1f" + p.text; }

class HourLog {
public:
    static constexpr size_t  kMaxPerHour = 500;    ///< ★ messages kept in one network's hour (the rest are counted)
    static constexpr size_t  kMaxBytes   = 256 * 1024;   ///< ★ …and the bytes of its messages
    static constexpr size_t  kMaxPending = 1000;   ///< ★ lines held in RAM between writes (one network)
    static constexpr int64_t kFlushSec   = 60;
    static constexpr size_t  kFlushBytes = 8192;
    static constexpr int     kDupSec     = 600;    ///< ★ the same message within this = one (vibelora::MeshTable's fold)

    struct Options {
        std::function<int64_t()> clock;   ///< UTC seconds (tests); empty = the wall clock
        std::function<bool()> on;         ///< the owner's switch ("lora-meshlog" not in the list); empty = on
    };
    HourLog(gallery::Store& store, Options o) : store_(store), o_(std::move(o)) {}
    ~HourLog() { flush(); }

    /** A public message heard by THIS process for the first time. `origin` "background" | "live" (the ISM run's). */
    void add(const vibeism::MeshText& m, const std::string& origin, const std::string& profile = std::string()) {
        if (!knownNet(m.net) || m.text.empty()) return;
        if (o_.on && !o_.on()) return;
        std::lock_guard<std::mutex> lk(m_);
        const int64_t t = now();
        Pend& p = pend_[m.net];
        if (!p.lines.empty() && p.hour != t / 3600) flushNet(m.net, p, t);   // ★ the hour turned: the old one written first
        if (p.lines.empty()) { p.hour = t / 3600; p.origin.clear(); p.since = t; }
        p.origin = p.origin.empty() || p.origin == origin ? origin : "both";
        if (!profile.empty()) p.profile = profile;
        if (p.lines.size() >= kMaxPending) { p.over++; return; }
        p.lines.push_back(lineOf(t, m));
        p.bytes += p.lines.back().size() + 1;
        if (p.freqHz <= 0) p.freqHz = m.freqHz;
        if (p.bytes >= kFlushBytes) flushNet(m.net, p, t);
    }
    /** About once a second (the ISM run's tick): a minute's buffer written, or the hour's end. */
    void tick() {
        std::lock_guard<std::mutex> lk(m_);
        const int64_t t = now();
        for (auto& kv : pend_) {
            Pend& p = kv.second;
            if (p.lines.empty() && !p.over) continue;
            if (t - p.since >= kFlushSec || p.hour != t / 3600) flushNet(kv.first, p, t);
        }
        if (t - pruned_ >= 3600) { pruned_ = t; if (!store_.dir().empty()) gallery::sharedday::pruneStates(store_, t); }
        releasePast(t);
    }
    /** Everything held, written now (ISM stops, a clean shutdown). */
    void flush() {
        std::lock_guard<std::mutex> lk(m_);
        const int64_t t = now();
        for (auto& kv : pend_) if (!kv.second.lines.empty() || kv.second.over) flushNet(kv.first, kv.second, t);
        releasePast(t);
    }

    // ── test seams ──
    size_t pending() const { std::lock_guard<std::mutex> lk(m_); size_t n = 0; for (const auto& kv : pend_) n += kv.second.lines.size(); return n; }
    uint64_t dropped() const { std::lock_guard<std::mutex> lk(m_); return dupes_; }

    // ── the names ──
    static std::string slotOf(const std::string& net, int64_t hour) { return "meshlog-" + net + "-" + gallery::utcStamp(hour * 3600, "%Y-%m-%d-%H"); }
    static std::string hourWords(int64_t hour) {
        return gallery::utcStamp(hour * 3600, "%H:%M") + "\xe2\x80\x93" + gallery::utcStamp(hour * 3600 + 3600, "%H:%M") + " UTC";
    }
    static std::string titleOf(const std::string& net, int64_t hour, uint64_t n, uint64_t x) {
        return std::string(netName(net)) + " public" + kDot + hourWords(hour) + kDot + std::to_string((unsigned long long)n)
             + (n == 1 ? " message" : " messages") + (x ? kDot + std::to_string((unsigned long long)x) + " more not stored" : std::string());
    }

private:
    struct Pend {
        int64_t hour = 0, since = 0;
        std::string origin, profile;
        std::vector<std::string> lines;
        size_t bytes = 0;
        uint64_t over = 0;        ///< past kMaxPending before a write (counted as not stored)
        double freqHz = 0;
    };
    /** The hour's shared counts: messages kept, past the cap, the item's origin and frequency. */
    struct State { uint64_t n = 0, x = 0, b = 0; std::string o; double hz = 0; bool had = false; };

    int64_t now() const { return o_.clock ? o_.clock() : gallery::nowUtc(); }
    /** ★ An hour that has ended is let go (Store::close): evictable like anything else. The current hour's item stays held
     *  (never evicted while it grows). */
    void releasePast(int64_t t) {
        for (auto it = held_.begin(); it != held_.end();) {
            if (it->second.hour != t / 3600) { store_.close(it->second.name); it = held_.erase(it); } else ++it;
        }
    }
    static State readState(const gallery::Store& st, const std::string& slot) {
        State s;
        const std::string t = gallery::sharedday::readState(st, slot, 4096);
        if (t.empty()) return s;
        unsigned long long n = 0, x = 0, b = 0; char o[16] = {0}; double hz = 0;
        if (std::sscanf(t.c_str(), "n %llu x %llu o %15s hz %lf b %llu", &n, &x, o, &hz, &b) >= 3) { s.n = n; s.x = x; s.o = o; s.hz = hz; s.b = b; s.had = true; }
        return s;
    }
    static void writeState(const gallery::Store& st, const std::string& slot, const State& s) {
        char b[128];
        std::snprintf(b, sizeof b, "n %llu x %llu o %s hz %.0f b %llu\n", (unsigned long long)s.n, (unsigned long long)s.x,
                      s.o.empty() ? "live" : s.o.c_str(), s.hz, (unsigned long long)s.b);
        gallery::sharedday::writeState(st, slot, b);
    }
    gallery::Meta metaOf(const std::string& net, int64_t hour, const State& s, const std::string& profile) const {
        gallery::Meta m;
        m.kind = "meshlog"; m.origin = s.o.empty() ? "live" : s.o; m.freqHz = s.hz; m.decoder = "lora"; m.mode = "";
        m.profile = s.o == "background" ? profile : std::string();
        m.utc = hour * 3600;
        m.slot = slotOf(net, hour);
        m.title = titleOf(net, hour, s.n, s.x);
        m.dlName = std::string(netName(net)) + " public " + gallery::utcStamp(hour * 3600, "%Y-%m-%d %H00") + " UTC.txt";
        m.qualJson = ",\"mnet\":\"" + net + "\",\"mn\":" + std::to_string((unsigned long long)s.n) + ",\"mx\":" + std::to_string((unsigned long long)s.x);
        return m;
    }
    std::string headOf(const std::string& net, int64_t hour) const {
        return std::string(netName(net)) + " public messages" + kDot + gallery::utcStamp(hour * 3600, "%Y-%m-%d ") + hourWords(hour) + "\n"
             + "Every public-channel message this server's radios decoded in this hour, each once: a message heard by two radios, "
               "or relayed back by a repeater, is kept as first heard. Direct and private messages are never decoded, so never kept.\n"
             + "Columns: time (UTC) \xc2\xb7 channel \xc2\xb7 sender \xc2\xb7 sender id \xc2\xb7 hops \xc2\xb7 route \xc2\xb7 SNR dB "
               "\xc2\xb7 level dBFS \xc2\xb7 MHz \xc2\xb7 message (- = not known)\n\n";
    }
    /** The keys (and times) of the message lines in an item's tail — what another radio already wrote. */
    void recent(const std::string& name, int64_t hourStart, std::unordered_multimap<std::string, int64_t>& seen) const {
        std::string tail;
        if (name.empty() || !gallery::sharedday::readTail(store_, name, tail)) return;
        size_t p = 0; Parsed q;
        while (p < tail.size()) {
            size_t e = tail.find('\n', p); if (e == std::string::npos) e = tail.size();
            if (parseLine(tail.substr(p, e - p), q)) seen.emplace(keyOf(q), hourStart + q.secs);
            p = e + 1;
        }
    }
    static uint64_t countLines(const std::string& body) {
        uint64_t n = 0; size_t p = 0; Parsed q;
        while (p < body.size()) { size_t e = body.find('\n', p); if (e == std::string::npos) e = body.size(); if (parseLine(body.substr(p, e - p), q)) ++n; p = e + 1; }
        return n;
    }

    /** ★ Under the shared lock: the hour's item found (or made), this process's lines deduped against what every radio
     *  wrote, the cap applied, appended, the counts and the title shared. */
    void flushNet(const std::string& net, Pend& p, int64_t t) {
        namespace sh = gallery::sharedday;
        std::vector<std::string> lines; lines.swap(p.lines);
        const uint64_t over = p.over;
        const int64_t hour = p.hour;
        const std::string origin = p.origin.empty() ? "live" : p.origin, profile = p.profile;
        const double hz = p.freqHz;
        p.bytes = 0; p.over = 0; p.since = t; p.freqHz = 0;
        if ((lines.empty() && !over) || store_.dir().empty() || !store_.enabled()) return;
        sh::Lock fl(store_.dir());
        const std::string slot = slotOf(net, hour);
        gallery::Meta probe; probe.kind = "meshlog"; probe.slot = slot;
        // ★ the item this process already found (or made) for the hour, else the server's (another radio's), else none
        auto hit = held_.find(slot);
        std::string name = hit != held_.end() ? hit->second.name : sh::adopt(store_, probe);
        State s = readState(store_, slot);
        if (name.empty()) s = State{};                                   // ★ no item (new, or evicted): its counts start again
        else if (!s.had) { std::string body; if (store_.readItem(name, body)) { s.n = countLines(body); s.b = body.size(); } s.o = store_.field(name, "o"); }
        if (s.hz <= 0) s.hz = hz;
        s.o = s.o.empty() || s.o == origin ? origin : "both";
        // ★ the dedupe: this hour's tail, and the previous hour's when a message is within kDupSec of the turn
        std::unordered_multimap<std::string, int64_t> seen;
        recent(name, hour * 3600, seen);
        bool nearTurn = false;
        for (const auto& l : lines) { const int sec = sh::lineSecs(l); if (sec >= 0 && sec % 3600 < kDupSec) nearTurn = true; }
        if (nearTurn) {
            gallery::Meta prev; prev.kind = "meshlog"; prev.slot = slotOf(net, hour - 1);
            const std::string pn = sh::adopt(store_, prev);
            if (!pn.empty()) { recent(pn, (hour - 1) * 3600, seen); if (!held_.count(prev.slot)) store_.close(pn); }
        }
        std::string add;
        bool capped = false;
        Parsed q;
        for (const auto& l : lines) {
            if (parseLine(l, q)) {
                const int64_t at = hour * 3600 + q.secs;
                const std::string k = keyOf(q);
                bool dup = false;
                auto r = seen.equal_range(k);
                for (auto it = r.first; it != r.second; ++it) if (std::llabs(it->second - at) <= kDupSec) { dup = true; break; }
                if (dup) { dupes_++; continue; }
                seen.emplace(k, at);
            }
            const bool full = s.n >= kMaxPerHour || s.b + l.size() + 1 > kMaxBytes;
            if (full) { if (s.x == 0) capped = true; s.x++; continue; }   // ★ the note once, at the first refused
            add += l; add += '\n';
            ++s.n; s.b += l.size() + 1;
        }
        s.x += over;
        if (capped) add += "(This hour's list is full - it keeps " + std::to_string(kMaxPerHour) + " messages or " + std::to_string(kMaxBytes / 1024)
                         + " KB at most; any later ones are counted in the title, not stored.)\n";
        bool ok = false;
        if (!name.empty()) {
            ok = add.empty() || store_.append(name, add);
            if (!ok) { store_.close(name); held_.erase(slot); name.clear(); s = State{}; s.o = origin; s.hz = hz; s.n = countLines(add); s.b = add.size(); s.x = over; }
        }
        if (!ok) {
            if (add.empty()) { writeState(store_, slot, s); return; }    // ★ every line was another radio's: nothing to make
            name = store_.create(metaOf(net, hour, s, profile), "txt", headOf(net, hour) + add);
        } else {
            store_.retag(name, metaOf(net, hour, s, profile));          // ★ the counts and title; this radio joins its "ri"
        }
        writeState(store_, slot, s);
        if (!name.empty()) held_[slot] = Held{ name, hour };
        releasePast(t);   // ★ a past hour is done: evictable like anything else
    }

    gallery::Store& store_;
    Options o_;
    mutable std::mutex m_;
    std::map<std::string, Pend> pend_;
    struct Held { std::string name; int64_t hour = 0; };
    std::map<std::string, Held> held_;   ///< slot → the item this process holds open (≤ one per network)
    uint64_t dupes_ = 0;
    int64_t pruned_ = 0;
};

}  // namespace meshgal
}  // namespace vibe
