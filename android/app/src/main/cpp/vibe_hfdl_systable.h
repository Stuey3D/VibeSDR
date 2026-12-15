// vibe_hfdl_systable.h — the HFDL frequency list LEARNT FROM THE AIR (Stuart 12-13: a ground station that moves to a
// frequency not in our table must not be missed). Header-only, no DSP: the decoder (vibe_hfdl.h) hands in what it has
// already frame-checked, and the background plan (vibe_bg_everything.h) reads current().
//
// ★★★ WHAT THE GROUND STATIONS SEND, AND WHAT OF IT IS PROVEN HERE
//   1. THE SQUITTER (SPDU, every 32 s on every active frequency) — PROVEN ON AIR 12-13: the Air's RX888 capture of
//      2026-12-11 07:55Z, 5720 kHz, our decoder's frame-checked squitter bytes against dumphfdl 1.7.0's decode of the same IQ
//      (a black-box comparison, no code read). It carries the SYSTEM TABLE VERSION the network is using (52 on that day)
//      and, for the sender and two other stations, WHICH OF EACH STATION'S TABLE FREQUENCIES ARE IN USE — as a bit mask
//      over that station's list, never as kHz. So a squitter says WHEN the table changed, never what the new kHz are.
//      Layout (bytes, bits LSB first, as every HFDL field): [0] bit 0 = 0 (an SPDU) · [1] the sender's ID (bits 0–6), UTC
//      sync (bit 7) · [2–3] TDMA frame index (12 bits), frame offset (4) · [4–52] slot data (not read) · from byte 53: the
//      system table version (12 bits), the sender's in-use mask (20), then twice { station ID (7), UTC sync (1), mask (20) }
//      (ID 0 = no entry) · [64–65] the frame check.
//   2. THE SYSTEM TABLE (HFNPDU 0xD0, uplinked in parts) — the only PDU that carries frequencies in kHz. ⚠ NOT SEEN IN ANY
//      CAPTURE HERE (3.5 h of four bands on 12-11, dumphfdl and our decoder alike): a station broadcasts it when the table
//      changes or an aircraft asks, and v52 has stood for years. Its field layout below (kAssumed…) is ASSUMED from the
//      public descriptions of its content (per station: ID, position, squitter version, frequency count, each frequency and
//      its master frame slot; the whole table versioned and split into numbered parts) with the field widths the squitter
//      and the performance report use; it is UNPROVEN ON AIR. Every CRC-good 0xD0 is therefore also KEPT RAW
//      (<gallery>/.hfdl/systable-raw.txt, bounded) so the first real one settles the layout.
//
// ★★★ ZERO FALSE UPDATES. v52 (dumphfdl's etc/systable.conf, read for the facts — a frequency table, no code) is the
//     starting table. A learned table replaces it only when ALL of these hold:
//       • every part arrived, each inside a frame-checked LPDU, all the same version and part count, no station twice;
//       • it parses EXACTLY (no bits left over but the final byte's zero padding), every frequency 2–30 MHz, at least 8
//         stations and 40 frequencies — never an empty or a part table;
//       • it is NEWER than the table in use (a version never goes back);
//       • the SQUITTERS AGREE: at least two different ground stations announced this very version, and every in-use bit
//         any of them sent for a station points inside that station's list in the new table (a mis-parsed table fails this).
//     Accepted → saved (<gallery>/.hfdl/systable.txt, written whole then renamed, with its own check line) and read back
//     after a restart only if it is still newer than v52 and its check matches. Every radio process of the server reads the
//     same file (re-checked at most once a minute), so one radio hearing the table serves them all.
#pragma once
#include "vibe_hfdl_stations.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace vibehfdl {
namespace systable {

struct Station { int id = 0; std::string name; std::vector<double> khz; };
struct Table { int version = 0; bool learned = false; std::vector<Station> stations; };

/** v52 — dumphfdl etc/systable.conf (github.com/szpajder/dumphfdl, READ for the facts). Each station's frequencies are in
 *  the table's order: a squitter's in-use bit n is the n-th (proven on air: Reykjavik's bits 3 and 5 = 8977 and 5720 kHz,
 *  the squitter itself heard on 5720). ID 12 is out of service and not in the table. */
inline std::shared_ptr<const Table> baseline() {
    static const std::shared_ptr<const Table> t = [] {
        auto b = std::make_shared<Table>();
        b->version = 52;
        b->stations = {
            {  1, "San Francisco", { 21934, 17919, 13276, 11327, 10081, 8927, 6559, 5508 } },
            {  2, "Molokai",       { 21937, 17919, 13324, 13312, 13276, 11348, 11312, 10027, 8936, 8912, 6565, 5514 } },
            {  3, "Reykjavik",     { 17985, 15025, 11184, 8977, 6712, 5720, 3900 } },
            {  4, "Riverhead",     { 21931, 17919, 13276, 11387, 8912, 6661, 5652 } },
            {  5, "Auckland",      { 17916, 13351, 10084, 8921, 6535, 5583 } },
            {  6, "Hat Yai",       { 21949, 17928, 13270, 10066, 8825, 6535, 5655 } },
            {  7, "Shannon",       { 11384, 10081, 8942, 8843, 6532, 5547, 3455, 2998 } },
            {  8, "Johannesburg",  { 21949, 17922, 13321, 11321, 8834, 5529, 4681, 3016 } },
            {  9, "Barrow",        { 21937, 21928, 17934, 17919, 11354, 10093, 10027, 8936, 8927, 6646, 5544, 5538, 5529, 4687, 4654,
                                     3497, 3007, 2992, 2944 } },
            { 10, "Muan",          { 21931, 17958, 13342, 10060, 8939, 6619, 5502, 2941 } },
            { 11, "Albrook",       { 17901, 13264, 10063, 8894, 6589, 5589 } },
            { 13, "Santa Cruz",    { 21997, 17916, 13315, 11318, 8957, 6628, 4660 } },
            { 14, "Krasnoyarsk",   { 21990, 17912, 13321, 10087, 8886, 6596, 5622 } },
            { 15, "Al Muharraq",   { 21982, 17967, 13312, 10030, 8885, 6646, 5544, 2986 } },
            { 16, "Agana (Guam)",  { 21928, 17919, 13312, 11306, 8927, 6652, 5451 } },
            { 17, "Canarias",      { 21955, 17928, 13303, 11348, 8948, 6529 } },
        };
        return std::shared_ptr<const Table>(b);
    }();
    return t;
}
/** A station's display name: v52's, else the stations file's, else "Station N". */
inline std::string nameOf(int id) {
    for (const auto& s : baseline()->stations) if (s.id == id) return s.name;
    for (const auto& s : kGroundStations) if (s.id == id && *s.name) return s.name;
    return "Station " + std::to_string(id);
}

/** LSB-first bit reader (HFDL packs every field low bit first, across byte boundaries). */
struct Bits {
    const uint8_t* p; size_t nbits; size_t at = 0;
    Bits(const uint8_t* b, size_t nbytes) : p(b), nbits(nbytes * 8) {}
    bool take(int w, uint32_t& v) {
        if (w < 0 || w > 32 || at + size_t(w) > nbits) return false;
        v = 0;
        for (int i = 0; i < w; ++i, ++at) if ((p[at / 8] >> (at % 8)) & 1) v |= 1u << i;
        return true;
    }
    size_t left() const { return nbits - at; }
};

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  THE SQUITTER (proven on air — see the file note)
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
struct GsStatus { int gs = 0; bool utcSync = false; uint32_t mask = 0; };
struct Squitter { int gs = 0; bool utcSync = false; int frameIndex = 0, frameOffset = 0, version = 0; std::vector<GsStatus> status; };

/** A squitter's 64 bytes (+ 2 check bytes) whose frame check the DECODER HAS ALREADY PASSED (vibe_hfdl.h spduSink gives
 *  only those). False = not a squitter or a field out of range. */
inline bool parseSquitter(const uint8_t* b, size_t n, Squitter& q) {
    if (n < 64 || (b[0] & 1)) return false;
    q = Squitter{};
    q.gs = b[1] & 0x7F; q.utcSync = (b[1] & 0x80) != 0;
    q.frameIndex = b[2] | (b[3] & 0x0F) << 8; q.frameOffset = b[3] >> 4;
    if (q.gs < 1) return false;
    Bits r(b + 53, 11);
    uint32_t ver = 0, mask = 0;
    if (!r.take(12, ver) || !r.take(20, mask) || ver == 0) return false;
    q.version = int(ver);
    q.status.push_back({ q.gs, q.utcSync, mask });
    for (int k = 0; k < 2; ++k) {
        uint32_t id = 0, utc = 0, m = 0;
        if (!r.take(7, id) || !r.take(1, utc) || !r.take(20, m)) return false;
        if (id) q.status.push_back({ int(id), utc != 0, m });
    }
    return true;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  THE SYSTEM TABLE PDU — ⚠ ASSUMED LAYOUT, UNPROVEN ON AIR (see the file note). Everything about it lives here.
//  After 0xFF 0xD0, bits LSB first: version (12) · part count (4, 1–15) · this part (4, 1-based) · stations in this part
//  (4, ≥ 1) · per station: ID (7), UTC sync (1), latitude (20), longitude (20), squitter version (4), frequency count (5,
//  1–20), and per frequency: the frequency in 100 Hz (20), its master frame slot (4). Then zero padding to the byte.
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
static constexpr int kMaxFreqs = 20;   ///< a squitter's in-use mask is 20 bits: no station has more
struct Part { int version = 0, parts = 0, part = 0; std::vector<Station> stations; };

/** An HFNPDU (`h` from its 0xFF, `n` bytes, inside an LPDU whose frame check passed). False = not a system table part, or
 *  anything about it not exactly as the layout says. */
inline bool parsePart(const uint8_t* h, size_t n, Part& p) {
    if (n < 5 || h[0] != 0xFF || h[1] != 0xD0) return false;
    p = Part{};
    Bits r(h + 2, n - 2);
    uint32_t ver, parts, part, ns;
    if (!r.take(12, ver) || !r.take(4, parts) || !r.take(4, part) || !r.take(4, ns)) return false;
    if (!ver || !parts || !part || part > parts || !ns) return false;
    p.version = int(ver); p.parts = int(parts); p.part = int(part);
    for (uint32_t s = 0; s < ns; ++s) {
        uint32_t id, utc, lat, lon, sv, nf;
        if (!r.take(7, id) || !r.take(1, utc) || !r.take(20, lat) || !r.take(20, lon) || !r.take(4, sv) || !r.take(5, nf)) return false;
        if (!id || !nf || nf > uint32_t(kMaxFreqs)) return false;
        Station st; st.id = int(id); st.name = nameOf(int(id));
        for (uint32_t f = 0; f < nf; ++f) {
            uint32_t hz100, slot;
            if (!r.take(20, hz100) || !r.take(4, slot)) return false;
            const double khz = hz100 / 10.0;
            if (khz < 2000 || khz > 30000 || std::find(st.khz.begin(), st.khz.end(), khz) != st.khz.end()) return false;
            st.khz.push_back(khz);
        }
        p.stations.push_back(std::move(st));
    }
    if (r.left() >= 8) return false;                       // ★ exact: only the last byte's padding may remain …
    uint32_t pad = 0;
    if (r.left() && (!r.take(int(r.left()), pad) || pad)) return false;   // … and it is zero
    return true;
}
/** The other way (tests, and the layout's own documentation): one part's HFNPDU bytes, from 0xFF. */
inline std::vector<uint8_t> encodePart(int version, int parts, int part, const std::vector<Station>& st) {
    std::vector<uint8_t> o = { 0xFF, 0xD0 };
    size_t at = 16;
    auto put = [&](uint32_t v, int w) {
        for (int i = 0; i < w; ++i, ++at) {
            if (at / 8 >= o.size()) o.push_back(0);
            if ((v >> i) & 1) o[at / 8] = uint8_t(o[at / 8] | 1 << (at % 8));
        }
    };
    put(uint32_t(version), 12); put(uint32_t(parts), 4); put(uint32_t(part), 4); put(uint32_t(st.size()), 4);
    for (const auto& s : st) {
        put(uint32_t(s.id), 7); put(1, 1); put(0, 20); put(0, 20); put(0, 4); put(uint32_t(s.khz.size()), 5);
        for (double k : s.khz) { put(uint32_t(k * 10 + 0.5), 20); put(0, 4); }
    }
    return o;
}

/** A table fit to replace another: 8+ stations, unique IDs, 1–20 frequencies each in 2–30 MHz, 40+ frequencies. */
inline bool usable(const Table& t, std::string* why = nullptr) {
    auto no = [&](const char* w) { if (why) *why = w; return false; };
    if (t.version < 1 || t.version > 4095) return no("version out of range");
    if (t.stations.size() < 8) return no("fewer than 8 stations");
    std::set<int> ids; std::set<double> all;
    for (const auto& s : t.stations) {
        if (s.id < 1 || s.id > 127 || !ids.insert(s.id).second) return no("a station twice or out of range");
        if (s.khz.empty() || s.khz.size() > size_t(kMaxFreqs)) return no("a station without frequencies");
        for (double k : s.khz) { if (k < 2000 || k > 30000) return no("a frequency outside 2-30 MHz"); all.insert(k); }
    }
    if (all.size() < 40) return no("fewer than 40 frequencies");
    return true;
}

// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  THE STORE — one per process; the decoders feed it, the plan reads it
// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
inline uint64_t fnv64(const std::string& s) { uint64_t h = 1469598103934665603ull; for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; } return h; }
/** The saved form (our own): "version N", one "station ID kHz kHz …" a line, then "check <fnv64 of those lines>". */
inline std::string toText(const Table& t) {
    std::string body = "version " + std::to_string(t.version) + "\n";
    for (const auto& s : t.stations) {
        body += "station " + std::to_string(s.id);
        for (double k : s.khz) { char b[24]; std::snprintf(b, sizeof b, " %.1f", k); body += b; }
        body += "\n";
    }
    char c[40]; std::snprintf(c, sizeof c, "check %016llx\n", (unsigned long long)fnv64(body));
    return "# VibeSDR: the HFDL system table learnt from the ground stations' own broadcast (vibe_hfdl_systable.h)\n" + body + c;
}
inline bool fromText(const std::string& txt, Table& t) {
    t = Table{}; t.learned = true;
    std::string body; bool checked = false;
    size_t at = 0;
    while (at < txt.size()) {
        size_t e = txt.find('\n', at); if (e == std::string::npos) e = txt.size();
        const std::string l = txt.substr(at, e - at);
        at = e + 1;
        if (l.empty() || l[0] == '#') continue;
        if (l.rfind("check ", 0) == 0) { char b[40]; std::snprintf(b, sizeof b, "%016llx", (unsigned long long)fnv64(body)); checked = l.substr(6) == b; break; }
        body += l + "\n";
        if (l.rfind("version ", 0) == 0) { t.version = std::atoi(l.c_str() + 8); continue; }
        if (l.rfind("station ", 0) != 0) return false;
        Station s; char* p = const_cast<char*>(l.c_str()) + 8; char* q = nullptr;
        s.id = int(std::strtol(p, &q, 10)); if (q == p) return false; p = q;
        for (;;) { const double k = std::strtod(p, &q); if (q == p) break; s.khz.push_back(k); p = q; }
        s.name = nameOf(s.id);
        t.stations.push_back(std::move(s));
    }
    return checked && usable(t);
}

class Store {
public:
    using Log = std::function<void(const std::string&)>;
    void setLog(Log l) { std::lock_guard<std::mutex> lk(mu_); log_ = std::move(l); }
    /** The server's data dir (the gallery's, shared by every radio process); "" = this process only, nothing saved. */
    void setDir(const std::string& dir) {
        std::vector<std::string> said;
        { std::lock_guard<std::mutex> lk(mu_); dir_ = dir; poll_(said, true); }
        say_(said);
    }
    /** The table in use now (v52 until a newer one is learnt here or by another radio of this server). Cheap: a lock, and a
     *  stat of the saved file at most once a minute. */
    std::shared_ptr<const Table> current() {
        std::vector<std::string> said; std::shared_ptr<const Table> t;
        { std::lock_guard<std::mutex> lk(mu_); poll_(said, false); t = cur_; }
        say_(said);
        return t;
    }
    int version() { return current()->version; }
    /** The newest version two or more stations' squitters announced (0 = none heard). */
    int airVersion() { std::lock_guard<std::mutex> lk(mu_); int v = 0; for (const auto& [ver, s] : seen_) if (s.gs.size() >= 2) v = std::max(v, ver); return v; }

    /** A frame-checked squitter's bytes (vibe_hfdl.h spduSink). */
    void onSquitter(const uint8_t* b, size_t n, double nowS) {
        Squitter q;
        if (!parseSquitter(b, n, q)) return;
        std::vector<std::string> said;
        {
            std::lock_guard<std::mutex> lk(mu_);
            auto& s = seen_[q.version];
            s.gs.insert(q.gs); s.last = nowS;
            for (const auto& g : q.status) s.mask[g.gs] |= g.mask;
            while (seen_.size() > 6) seen_.erase(seen_.begin());   // ★ bounded: the oldest versions go
            if (s.gs.size() >= 2 && q.version > cur_->version && q.version > saidAir_) {
                saidAir_ = q.version;
                said.push_back("HFDL: the ground stations announce system table " + std::to_string(q.version) + " (this server has " +
                               std::to_string(cur_->version) + "); its frequencies are taken up when a station broadcasts the table");
            }
            tryAll_(said, nowS);
        }
        say_(said);
    }
    /** A system table HFNPDU from a frame-checked LPDU (Message::raw). `hz` = the dial it was heard on (the raw record). */
    void onPdu(const uint8_t* h, size_t n, double nowS, double hz) {
        std::vector<std::string> said;
        {
            std::lock_guard<std::mutex> lk(mu_);
            keepRaw_(h, n, nowS, hz);
            Part p;
            if (!parsePart(h, n, p)) { said.push_back("HFDL: a system table part (" + std::to_string(n) + " bytes) did not parse; kept raw"); }
            else if (p.version > cur_->version) {
                auto& pd = pend_[p.version];
                if (pd.parts && pd.parts != p.parts) pd = Pending{};   // ★ disagreeing part counts: start this version again
                if (!pd.parts) { pd.parts = p.parts; pd.got.assign(size_t(p.parts), {}); pd.have.assign(size_t(p.parts), false); pd.first = nowS; }
                pd.got[size_t(p.part - 1)] = std::move(p.stations); pd.have[size_t(p.part - 1)] = true;
                while (pend_.size() > 4) pend_.erase(pend_.begin());
                tryAll_(said, nowS);
            }
        }
        say_(said);
    }
    /** Tests: forget everything (the table back to v52, nothing pending, no squitters). */
    void reset() { std::lock_guard<std::mutex> lk(mu_); cur_ = baseline(); dir_.clear(); seen_.clear(); pend_.clear(); saidAir_ = 0; stamp_ = 0; lastPoll_ = 0; }

private:
    struct Seen { std::set<int> gs; std::map<int, uint32_t> mask; double last = 0; };
    struct Pending { int parts = 0; std::vector<std::vector<Station>> got; std::vector<bool> have; double first = 0; };

    std::string path_() const { return dir_.empty() ? std::string() : dir_ + "/.hfdl/systable.txt"; }
    void mkdir_() const { if (!dir_.empty()) { ::mkdir(dir_.c_str(), 0755); ::mkdir((dir_ + "/.hfdl").c_str(), 0755); } }
    static double steadyS() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

    /** Every complete pending table: adopted when the squitters agree (else it waits for them, 6 h at most). */
    void tryAll_(std::vector<std::string>& said, double nowS) {
        for (auto it = pend_.begin(); it != pend_.end();) {
            auto& pd = it->second;
            const int ver = it->first;
            if (ver <= cur_->version || nowS - pd.first > 6 * 3600) { it = pend_.erase(it); continue; }
            if (std::find(pd.have.begin(), pd.have.end(), false) != pd.have.end()) { ++it; continue; }
            Table t; t.version = ver; t.learned = true;
            std::set<int> ids; bool twice = false;
            for (const auto& part : pd.got) for (const auto& s : part) { if (!ids.insert(s.id).second) twice = true; t.stations.push_back(s); }
            std::sort(t.stations.begin(), t.stations.end(), [](const Station& a, const Station& b) { return a.id < b.id; });
            std::string why;
            if (twice) why = "a station in two parts";
            else if (!usable(t, &why)) {}
            else {
                const auto s = seen_.find(ver);
                if (s == seen_.end() || s->second.gs.size() < 2) { ++it; continue; }   // ★ wait for the squitters to name it
                for (const auto& [gs, mask] : s->second.mask) {
                    const Station* st = nullptr;
                    for (const auto& x : t.stations) if (x.id == gs) st = &x;
                    if (!st) { why = "station " + std::to_string(gs) + " squitters but is not in it"; break; }
                    if (mask >> st->khz.size()) { why = "station " + std::to_string(gs) + "'s squitters use a frequency it does not list"; break; }
                }
            }
            if (!why.empty()) {
                said.push_back("HFDL: system table " + std::to_string(ver) + " heard complete but NOT used (" + why + "); still on " + std::to_string(cur_->version));
                it = pend_.erase(it); continue;
            }
            adopt_(std::make_shared<const Table>(std::move(t)), said, true);
            it = pend_.erase(it);
        }
    }
    void adopt_(std::shared_ptr<const Table> t, std::vector<std::string>& said, bool save) {
        std::set<double> before, after;
        for (const auto& s : cur_->stations) before.insert(s.khz.begin(), s.khz.end());
        for (const auto& s : t->stations) after.insert(s.khz.begin(), s.khz.end());
        int added = 0, gone = 0;
        for (double k : after) added += !before.count(k);
        for (double k : before) gone += !after.count(k);
        said.push_back("HFDL: system table " + std::to_string(t->version) + (save ? " learnt from the air" : " read back from " + path_()) + " (was " +
                       std::to_string(cur_->version) + "): " + std::to_string(t->stations.size()) + " stations, " + std::to_string(after.size()) +
                       " frequencies, " + std::to_string(added) + " new, " + std::to_string(gone) + " no longer used");
        cur_ = std::move(t);
        if (save && !dir_.empty()) {
            mkdir_();
            const std::string p = path_(), tmp = p + ".tmp";
            const std::string txt = toText(*cur_);
            FILE* f = std::fopen(tmp.c_str(), "w");
            const bool ok = f && std::fwrite(txt.data(), 1, txt.size(), f) == txt.size();
            if (f) std::fclose(f);
            if (ok && std::rename(tmp.c_str(), p.c_str()) == 0) { struct stat st{}; if (::stat(p.c_str(), &st) == 0) stamp_ = (long long)st.st_mtime * 1000000000LL + (long long)mtimeNs_(st); }
            else said.push_back("HFDL: could not save the system table to " + p);
        }
    }
    static long mtimeNs_(const struct stat& st) {
#if defined(__APPLE__)
        return st.st_mtimespec.tv_nsec;
#else
        return st.st_mtim.tv_nsec;
#endif
    }
    /** The saved table (another radio of this server may have learnt one): read when the file changed, at most once a minute. */
    void poll_(std::vector<std::string>& said, bool now) {
        if (dir_.empty()) return;
        const double t = steadyS();
        if (!now && t - lastPoll_ < 60) return;
        lastPoll_ = t;
        struct stat st{};
        if (::stat(path_().c_str(), &st) != 0) return;
        const long long stamp = (long long)st.st_mtime * 1000000000LL + (long long)mtimeNs_(st);
        if (stamp == stamp_) return;
        stamp_ = stamp;
        FILE* f = std::fopen(path_().c_str(), "r");
        if (!f) return;
        std::string txt; char buf[4096]; size_t r;
        while ((r = std::fread(buf, 1, sizeof buf, f)) > 0 && txt.size() < 65536) txt.append(buf, r);
        std::fclose(f);
        Table tb;
        if (!fromText(txt, tb)) { said.push_back("HFDL: " + path_() + " is not a whole system table (its check fails); not used"); return; }
        if (tb.version <= cur_->version) return;
        adopt_(std::make_shared<const Table>(std::move(tb)), said, false);
    }
    /** Every system table HFNPDU as heard, hex, one a line — bounded (256 KB): the first real one settles the layout. */
    void keepRaw_(const uint8_t* h, size_t n, double nowS, double hz) {
        if (dir_.empty()) return;
        mkdir_();
        const std::string p = dir_ + "/.hfdl/systable-raw.txt";
        struct stat st{};
        if (::stat(p.c_str(), &st) == 0 && st.st_size > 256 * 1024) return;
        FILE* f = std::fopen(p.c_str(), "a");
        if (!f) return;
        std::fprintf(f, "%.0f %.0f ", nowS, hz);
        for (size_t i = 0; i < n; ++i) std::fprintf(f, "%02x", h[i]);
        std::fprintf(f, "\n");
        std::fclose(f);
    }
    void say_(const std::vector<std::string>& said) {
        Log l; { std::lock_guard<std::mutex> lk(mu_); l = log_; }
        for (const auto& s : said) { if (l) l(s); }
    }

    std::mutex mu_;
    Log log_;
    std::shared_ptr<const Table> cur_ = baseline();
    std::string dir_;
    double lastPoll_ = 0; long long stamp_ = 0;
    std::map<int, Seen> seen_;
    std::map<int, Pending> pend_;
    int saidAir_ = 0;
};
inline Store& store() { static Store s; return s; }

} // namespace systable
} // namespace vibehfdl
