// vibe_wefax_history.h — which WEFAX stations THIS server receives well: the gallery noise gate's per-station memory.
//
// ★★★ WHY (Stuart, 2026-12-03, after the gallery clean-up): the structure score (vibe_wefax_noise.h) cannot tell a FAINT
//     chart from static — Athens' thin coastlines, Boston's header under the radar bars, Tokyo's faint grid all scored
//     0.000–0.006, the same as the static pages. "Not too fussed about the tiny strips of Northwood, but Athens I am
//     wanting, and Boston … for stations we regularly receive good high-quality images from, we drop a static one, but
//     something like Athens, Boston, Bangkok get kept."
//     So the gate asks, for a page with no picture found: is this a station we receive WELL here?
//       • REGULAR — drop it, as before (a static page from Northwood or Pinneberg is just static; a real one is coming).
//       • RARE — HEARD here (at least one good chart in the window) but not regularly: keep it, titled "kept — Boston NMF
//         is rarely received here": a faint DX chart is worth a look.
//       • NEVER HEARD — no good chart from it here in the window: drop it. ★ Without this the rule would have kept 172
//         more of the 292 static pages deleted on 2026-12-03 — Charleville 65, Punta Arenas 42, Kodiak 23 … stations
//         that never put one readable chart into this gallery. Its first faint chart is the price (Tokyo JMH's faint
//         grid, 2026-12-02, was one); its first GOOD chart makes it rare, and its faint ones are kept from then on.
//       • no station (a listener's dial off the list) — drop, unless the page began with a start tone or phasing (then
//         it is kept for review: a real transmission was heard).
//
// ★★ WHAT "REGULAR" MEANS — STRONG GOOD CHARTS, not just good ones. A GOOD chart scores ≥ kGood (0.03, well clear of
//    the 0.008 keep line); a STRONG one is good AND its capture averaged ≥ kStrongSnrDb (+10 dB). Regular = at least
//    kRegularStrong strong charts in the window AND strong ≥ kRegularShare of its good charts. Why not a plain count:
//    Boston NMF made 81 good charts on Stuart's RX888 in two nights (2026-12-01/02) — as many as Northwood by count —
//    but only 2 of them strong (median capture −7 dB); Northwood 80 of 190, Pinneberg 102 of 146. A count of good
//    charts calls Boston regular; strong-and-a-share-of-good does not, and it does not depend on how many static pages
//    a station's weak starts left (the seed below cannot see pages already deleted).
//    Seeded from the three servers' galleries as they stood on 2026-12-03 (after the clean-up), N = 5 / share 25 %
//    (decayed strong of decayed good):
//      RX888:  Pinneberg 84.6/122.1 · Northwood 67.7/163.3 → REGULAR; Boston 1.6/70.4 · Athens 0/5.9 · Bangkok 0/0.9 ·
//              Guangzhou 0/0.9 → rare; Charleville, Kodiak, Tokyo, Seoul (no good chart) → never heard
//      Lenovo: Pinneberg 22.6/28.1 · Northwood 7.2/9.1 → REGULAR; Athens (no good chart) → never heard
//      Pi 500: Pinneberg 13.1/18.0 · Northwood 14.8/14.8 → REGULAR
//
// ★★ THE WINDOW: 14 days, DECAYING — a day's charts count 0.5^(age / 7 days), and older days are forgotten. A station
//    that fades out of reach becomes rare again within a fortnight; one that comes in strongly is regular in a night.
//
// ★★ SD-CARD FRIENDLY (the HFDL state's rules): one tiny text file in the gallery directory, `.wefax-stations` — a line a
//    station a day (≤ ~25 stations × 14 days), written ONLY when something changed and at most every kSaveSec (5 min),
//    by temp file + rename under its own flock. The box runs a process per radio, so a save READS the file, ADDS this
//    process's unsaved counts and writes the sum — two radios never overwrite each other's charts. Up to five minutes of
//    counts can be lost to a crash; the gate then keeps a page it might have dropped, never the reverse for long.
//
// ★★ SEEDED FROM THE GALLERY on first run (no file yet): the gallery's WEFAX charts of the last 14 days are read back
//    (our own PNGs: one grey IDAT, inflated by vibe_inflate.h), scored with the same structure() and counted with their
//    capture SNR from the index ("cq":{"a":…}). On its own thread at background priority (Network > Audio > Spectrum >
//    Decoders > background), once: measured on the Mac (-O2), RX888's 480 charts 68 s, Lenovo's 70 8.5 s, Pi 500's 43
//    4.6 s — a Pi 2 perhaps 15–20× longer, at nice 19. Pages already deleted are not in the index any more (compaction
//    drops removals), which is why "regular" is judged on STRONG charts, not on the share of attempts that were good. UNTIL THE SEED IS DONE EVERY
//    STATION IS RARE — the gate keeps rather than drops while it does not know.
#pragma once

#include "vibe_gallery.h"
#include "vibe_inflate.h"
#include "vibe_thread.h"
#include "vibe_wefax_noise.h"
#include "vibe_wefax_stations.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace vibe {
namespace wefaxhist {

constexpr double kGood          = 0.03;   // a chart scoring this (structure best tile) is a GOOD chart
constexpr double kStrongSnrDb   = 10.0;   // …and STRONG if its capture averaged this
constexpr double kRegularStrong = 5.0;    // decayed strong charts in the window for a REGULAR station
constexpr double kRegularShare  = 0.25;   // …and at least this share of its good charts strong
constexpr double kHeardGood     = 0.25;   // decayed good charts to count as HEARD here: one good chart in the window
                                          // (0.5^(13/7) = 0.28 on its last day) — Bangkok's one chart keeps it rare a fortnight
constexpr int    kWindowDays    = 14;
constexpr double kHalfLifeDays  = 7.0;
constexpr int    kSaveSec       = 300;

/** Who sent a chart heard on this USB dial (Hz): `key` "nmf" (two stations on one frequency: "nmg+cbv"), `name`
 *  "Boston NMF" — the gallery title's station without its frequency. Empty key: not a listed station. */
struct Who { std::string key, name; };
inline Who identify(double dialHz) {
    Who w;
    for (const wefaxst::Station* st : wefaxst::stationsOn(dialHz + wefaxst::kToneHz)) {
        w.key += (w.key.empty() ? "" : "+") + std::string(st->id);
        // ★ as wefaxst::label names it: a station whose call sign differs by frequency (DWD) without the call
        w.name += (w.name.empty() ? "" : " / ") + std::string(st->name)
                + (std::strchr(st->call, '/') ? std::string() : " " + std::string(st->call));
    }
    return w;
}

struct Counts { uint32_t total = 0, good = 0, strong = 0; };

/** One gallery directory's history (one per server: every radio's process shares the file). */
class History {
public:
    explicit History(std::string dir) : dir_(std::move(dir)), seeded_(dir_.empty()) {}

    /** The shared instance for a gallery directory, seeded on first use (its own thread). Lives for the process. */
    static History& forDir(const std::string& dir) {
        static std::mutex m;
        static std::map<std::string, History*>* all = new std::map<std::string, History*>();
        std::lock_guard<std::mutex> lk(m);
        auto it = all->find(dir);
        if (it != all->end()) return *it->second;
        History* h = new History(dir);   // ★ never freed: a seeding thread may still hold it at exit
        (*all)[dir] = h;
        h->load();
        if (!h->seeded() && !dir.empty()) h->seedAsync();
        return *h;
    }

    /** Read the file (if any). A file means the seed was done. */
    void load() {
        std::lock_guard<std::mutex> lk(m_);
        disk_.clear();
        seeded_ = readFile(disk_) || dir_.empty();
    }
    bool seeded() const { std::lock_guard<std::mutex> lk(m_); return seeded_; }

    /** A finished chart: its station, when it began (UTC s), its structure score and capture SNR (NaN = none). */
    void add(const Who& w, int64_t utc, double score, double snrDb) {
        if (w.key.empty()) return;
        std::lock_guard<std::mutex> lk(m_);
        Counts& c = delta_[w.key][day(utc)];
        c.total++;
        if (score >= kGood) { c.good++; if (std::isfinite(snrDb) && snrDb >= kStrongSnrDb) c.strong++; }
        names_[w.key] = w.name;
        dirty_ = true;
    }

    /** Decayed good / strong counts for a station at `now`. */
    void weights(const std::string& key, int64_t now, double& good, double& strong) const {
        std::lock_guard<std::mutex> lk(m_);
        good = strong = 0;
        const int today = day(now);
        auto sum = [&](const Book& b) {
            auto it = b.find(key);
            if (it == b.end()) return;
            for (const auto& d : it->second) {
                const int age = today - d.first;
                if (age < 0 || age >= kWindowDays) continue;
                const double wt = std::pow(0.5, age / kHalfLifeDays);
                good += wt * d.second.good; strong += wt * d.second.strong;
            }
        };
        sum(disk_); sum(delta_);
    }
    /** ★ REGULAR: a station this server receives well (see the file note). Before the seed is done: never. */
    bool regular(const std::string& key, int64_t now) const {
        if (key.empty() || !seeded()) return false;
        double g = 0, s = 0;
        weights(key, now, g, s);
        return s >= kRegularStrong && s >= kRegularShare * g;
    }

    /** ★ What the gate does with a page with no picture found from this station (see the file note). */
    enum class Class { Unseeded, Regular, Rare, Never };
    Class classify(const std::string& key, int64_t now) const {
        if (!seeded()) return Class::Unseeded;
        double g = 0, s = 0;
        weights(key, now, g, s);
        if (s >= kRegularStrong && s >= kRegularShare * g) return Class::Regular;
        return g >= kHeardGood ? Class::Rare : Class::Never;
    }

    /** Write the counts if they changed and kSaveSec has passed since the last write (`force`: now). */
    void maybeSave(int64_t now, bool force = false) {
        std::lock_guard<std::mutex> lk(m_);
        if (dir_.empty() || !seeded_ || !dirty_ || (!force && now - lastSave_ < kSaveSec)) return;
        saveLocked(now);
    }

    /** ★ Seed from the gallery now (the tests; seedAsync runs this on its own thread). */
    void seedNow(const gallery::Store& store) { seedFrom(store, gallery::nowUtc()); }
    void seedNow(int64_t now) { gallery::Store st; st.setDir(dir_); seedFrom(st, now); }

    std::string path() const { return dir_.empty() ? std::string() : dir_ + "/.wefax-stations"; }
    /** The stations named in the history and whether each is regular now — for the log and the tests. */
    std::string summary(int64_t now) const {
        std::map<std::string, std::string> keys;
        { std::lock_guard<std::mutex> lk(m_);
          for (const auto& k : disk_) keys[k.first]; for (const auto& k : delta_) keys[k.first];
          for (auto& k : keys) { auto n = names_.find(k.first); k.second = n != names_.end() ? n->second : k.first; } }
        std::string o;
        for (const auto& k : keys) {
            double g = 0, s = 0; weights(k.first, now, g, s);
            char b[200];
            const Class c = classify(k.first, now);
            std::snprintf(b, sizeof b, "%s%s %s (strong %.1f of good %.1f)", o.empty() ? "" : "; ", k.second.c_str(),
                          c == Class::Regular ? "REGULAR" : c == Class::Rare ? "rare" : c == Class::Never ? "never heard" : "unseeded", s, g);
            o += b;
        }
        return o;
    }

private:
    using Book = std::map<std::string, std::map<int, Counts>>;   // key → day → counts
    static int day(int64_t utc) { return (int)(utc / 86400); }

    /** The file: "# …" header, "seeded", then "key day total good strong name…" lines. False if absent. */
    bool readFile(Book& b) {
        if (dir_.empty()) return false;
        std::ifstream f(path());
        if (!f) return false;
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#' || line == "seeded") continue;
            char key[64] = {0}; int d = 0; unsigned t = 0, g = 0, s = 0; int used = 0;
            if (std::sscanf(line.c_str(), "%63s %d %u %u %u %n", key, &d, &t, &g, &s, &used) < 5) continue;
            Counts& c = b[key][d];
            c.total += t; c.good += g; c.strong += s;
            if (used > 0 && (size_t)used < line.size()) names_[key] = line.substr((size_t)used);
        }
        return true;
    }
    void saveLocked(int64_t now) {
        const std::string p = path(), tmp = p + ".tmp";
        const int lfd = ::open((p + ".lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (lfd >= 0) ::flock(lfd, LOCK_EX);
        Book cur;
        readFile(cur);                                   // ★ what the other radios' processes wrote since
        for (const auto& k : delta_) for (const auto& d : k.second) {
            Counts& c = cur[k.first][d.first];
            c.total += d.second.total; c.good += d.second.good; c.strong += d.second.strong;
        }
        const int today = day(now);
        bool ok = false;
        if (FILE* f = std::fopen(tmp.c_str(), "w")) {
            std::fprintf(f, "# VibeServer WEFAX station history (vibe_wefax_history.h): key day total good strong name\nseeded\n");
            for (const auto& k : cur) for (const auto& d : k.second) {
                if (today - d.first >= kWindowDays) continue;   // ★ forgotten
                auto n = names_.find(k.first);
                std::fprintf(f, "%s %d %u %u %u %s\n", k.first.c_str(), d.first, d.second.total, d.second.good, d.second.strong,
                             n != names_.end() ? n->second.c_str() : k.first.c_str());
            }
            ok = std::fclose(f) == 0;
        }
        if (ok && ::rename(tmp.c_str(), p.c_str()) == 0) {
            disk_.clear();
            for (auto& k : cur) for (auto& d : k.second) if (today - d.first < kWindowDays) disk_[k.first][d.first] = d.second;
            delta_.clear(); dirty_ = false; lastSave_ = now;
        } else ::unlink(tmp.c_str());
        if (lfd >= 0) { ::flock(lfd, LOCK_UN); ::close(lfd); }
    }

    void seedAsync() {
        const std::string dir = dir_;
        std::thread([this, dir] {
            vibeBackgroundThread("vibe-wfxhist");
            gallery::Store st; st.setDir(dir);
            seedFrom(st, gallery::nowUtc());
        }).detach();
    }

    /** Count the gallery's WEFAX charts of the last kWindowDays (see the file note), then write the file. */
    void seedFrom(const gallery::Store& store, int64_t now) {
        struct Item { double hz = 0; int64_t t = 0; double snr = NAN; };
        std::map<std::string, Item> items;
        {
            std::ifstream f(dir_ + "/index.jsonl");
            std::string l;
            while (std::getline(f, l)) {
                std::string name;
                if (str(l, "\"x\":\"", name)) { items.erase(name); continue; }        // a removal
                if (l.find("\"k\":\"wefax\"") == std::string::npos || !str(l, "\"f\":\"", name)) continue;
                Item it; it.hz = num(l, "\"hz\":"); it.t = (int64_t)num(l, "\"t\":");
                const size_t cq = l.find("\"cq\":{");
                if (cq != std::string::npos) it.snr = num(l.substr(cq), "\"a\":");
                if (it.t <= 0 || now - it.t >= (int64_t)kWindowDays * 86400) { items.erase(name); continue; }
                items[name] = it;
            }
        }
        Book seed; std::map<std::string, std::string> names;
        size_t n = 0;
        for (const auto& kv : items) {
            const Who w = identify(kv.second.hz);
            if (w.key.empty()) continue;
            std::string png;
            std::vector<uint8_t> px; int W = 0, H = 0;
            if (!store.readItem(kv.first, png, 32u << 20) || !decodeGrey(png, px, W, H)) continue;
            const wefaxnoise::Score s = wefaxnoise::structure(px.data(), W, H);
            if (!s.measured) continue;
            Counts& c = seed[w.key][day(kv.second.t)];
            c.total++;
            if (s.best >= kGood) { c.good++; if (std::isfinite(kv.second.snr) && kv.second.snr >= kStrongSnrDb) c.strong++; }
            names[w.key] = w.name;
            n++;
        }
        std::lock_guard<std::mutex> lk(m_);
        // ★ the seed goes in as unsaved counts and is written at once (merged with anything another process wrote)
        for (auto& k : seed) for (auto& d : k.second) {
            Counts& c = delta_[k.first][d.first];
            c.total += d.second.total; c.good += d.second.good; c.strong += d.second.strong;
        }
        for (auto& k : names) names_[k.first] = k.second;
        seeded_ = true; dirty_ = true; seededCharts_ = n;
        if (!dir_.empty()) {
            // another process may have seeded first: then its file holds the gallery already — do not count it twice
            Book other;
            if (readFile(other)) { for (auto& k : seed) for (auto& d : k.second) {
                Counts& c = delta_[k.first][d.first];
                c.total -= std::min(c.total, d.second.total); c.good -= std::min(c.good, d.second.good);
                c.strong -= std::min(c.strong, d.second.strong); }
              disk_ = other; }
            saveLocked(now);
        }
    }
public:
    size_t seededCharts() const { std::lock_guard<std::mutex> lk(m_); return seededCharts_; }
private:
    static bool str(const std::string& l, const char* key, std::string& out) {
        const size_t a = l.find(key);
        if (a == std::string::npos) return false;
        const size_t s = a + std::strlen(key), e = l.find('"', s);
        if (e == std::string::npos) return false;
        out = l.substr(s, e - s);
        return true;
    }
    static double num(const std::string& l, const char* key) {
        const size_t a = l.find(key);
        return a == std::string::npos ? NAN : std::strtod(l.c_str() + a + std::strlen(key), nullptr);
    }

    /** OUR OWN PNG back to grey (vibe_png.h: 8-bit grey, zlib IDAT). Any filter type is undone; anything else is refused. */
    static bool decodeGrey(const std::string& png, std::vector<uint8_t>& px, int& W, int& H) {
        if (png.size() < 33 || png.compare(0, 8, std::string("\x89PNG\r\n\x1a\n", 8)) != 0) return false;
        auto u32 = [&](size_t o) { return (uint32_t)(uint8_t)png[o] << 24 | (uint32_t)(uint8_t)png[o + 1] << 16
                                         | (uint32_t)(uint8_t)png[o + 2] << 8 | (uint8_t)png[o + 3]; };
        std::string z;
        for (size_t o = 8; o + 12 <= png.size();) {
            const uint32_t len = u32(o);
            if (o + 12 + (size_t)len > png.size()) return false;
            const std::string type = png.substr(o + 4, 4);
            if (type == "IHDR") {
                W = (int)u32(o + 8); H = (int)u32(o + 12);
                if (png[o + 16] != 8 || png[o + 17] != 0 || png[o + 20] != 0) return false;   // 8-bit grey, not interlaced
            } else if (type == "IDAT") z.append(png, o + 8, len);
            else if (type == "IEND") break;
            o += 12 + (size_t)len;
        }
        if (W <= 0 || H <= 0 || W > 8192 || H > 8192 || z.size() < 6) return false;
        const size_t row = (size_t)W + 1;
        std::vector<uint8_t> raw;
        raw.reserve(row * (size_t)H);
        {
            static std::mutex im;   // ★ vibe_inflate.h builds its fixed tables once, unguarded
            std::lock_guard<std::mutex> lk(im);
            vibeinflate::Inflater inf;
            const std::string err = inf.run(reinterpret_cast<const uint8_t*>(z.data()) + 2, z.size() - 2,
                                            [&](const uint8_t* p, size_t n) { raw.insert(raw.end(), p, p + n); return raw.size() <= row * (size_t)H; });
            if (!err.empty() && raw.size() < row * (size_t)H) return false;
        }
        if (raw.size() < row * (size_t)H) return false;
        px.assign((size_t)W * H, 0);
        for (int y = 0; y < H; y++) {
            const uint8_t f = raw[(size_t)y * row];
            const uint8_t* s = raw.data() + (size_t)y * row + 1;
            uint8_t* o = px.data() + (size_t)y * W;
            const uint8_t* up = y ? o - W : nullptr;
            for (int x = 0; x < W; x++) {
                const int a = x ? o[x - 1] : 0, b = up ? up[x] : 0, c = (x && up) ? up[x - 1] : 0;
                int pr;
                switch (f) {
                    case 0: pr = 0; break;
                    case 1: pr = a; break;
                    case 2: pr = b; break;
                    case 3: pr = (a + b) / 2; break;
                    case 4: { const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                              pr = (pa <= pb && pa <= pc) ? a : pb <= pc ? b : c; break; }
                    default: return false;
                }
                o[x] = (uint8_t)(s[x] + pr);
            }
        }
        return true;
    }

    const std::string dir_;
    mutable std::mutex m_;
    Book disk_, delta_;
    std::map<std::string, std::string> names_;
    bool seeded_, dirty_ = false;
    int64_t lastSave_ = 0;
    size_t seededCharts_ = 0;
};

}  // namespace wefaxhist
}  // namespace vibe
