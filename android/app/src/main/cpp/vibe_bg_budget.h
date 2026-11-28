// vibe_bg_budget.h — ONE CPU BUDGET FOR THE WHOLE BOX: background decoding on every radio sheds in the OWNER'S ORDER
// (V12 b97-cpu-budget, 2026-11-28, the Pi 500).
//
// ★★★ WHY. The Pi 500 runs four radio processes on four cores: the RSP1B's all-band skimmer (80/60/40/30 m, 8 MS/s), the
//     V4's (20 m) and a V4L's (17 m), ISM 868 / LoRa and the Meteor passes on the other V4L. From 11-26 14:09 the box sat
//     at load 20, 0 % idle, and the RSP1B's background channeliser dropped 30-43 s of IQ a MINUTE. Each process shed (or
//     did not) on its own view; none could see that ANOTHER radio's background work was what starved it.
// ★★★ THE OWNER'S RULES. "Depth before bands" (Stuart 11-25): a decoder gives up decode depth first, then its extra
//     modes, then it pauses. And (Stuart 11-28) the SERVER's performance card carries a DRAG-TO-ORDER list of every
//     background decoder set up on the box's radios ("RSP1B · Band skimmer 40 m", "V4L 00000001 · ISM 868"): under load
//     the LOWEST row sheds first, the top keeps its full depth longest. A fixed first row says listeners (and satellite
//     passes) always come first. DSC and NAVTEX (distress watches) are listed but never cut.
//
// ── The items (the list's rows) — one per background VFO, and one for a radio's kept-running mode ───────────────────
//   key   "<serial>:<decoder>@<kHz>" (a VFO) or "<serial>:keep" (the kept mode, e.g. ISM 868) — stable across restarts
//         and edits that do not move the VFO; never a comma, a tab or a newline.
//   steps a Band VFO: depth (the radio's load ladder, shared by its Band VFOs — up to five), then its extra modes (CW,
//         RTTY, wide PSK), then the VFO paused; any other VFO: paused; the kept mode: paused (it comes back by itself).
//   class each radio's line also says what it is doing: a satellite pass (never a victim), a listener on, background only.
//
// ── The ledger (files beside the decoder slots, the BgRegistry way) ───────────────────────────────────────────────
//   <dir>/bgbudget-<id>.state   each radio's lines, flock-held while its process lives (a crashed one counts for nothing).
//   <dir>/bgbudget.step         the last step anyone took ("<ms>"): one step box-wide per kShedStepMs.
//   <dir>/bg-priority           the owner's order, as the front door last saved it (item keys, comma-separated).
//   Every process runs the SAME pure decision on the SAME ledger, so they agree on the victim; only the victim acts.
//
// ── Over budget (any one) ─────────────────────────────────────────────────────────────────────────────────────────
//   • a radio's background front end dropping more than kFrontDropSecPerMin of IQ a minute WITH the box at least
//     kDropsNeedBusy busy (drops with CPU to spare are not cured by shedding — live, 11-28 16:12);
//   • a satellite pass's decoder dropping input (urgent, any load: a step every kUrgentStepMs);
//   • the box at kBusyHigh % (kBusyHighPass % while a pass is on anywhere: headroom for the pass).
//   Calm for kCalmMs (busy under kBusyLow, no drops) → one step back per kRestoreStepMs, the TOP of the list first.
//   ★ Measured, never the benchmark's word (the Pi 500's was 15 rows short of what runs now).
//
// ★ Pure apart from Board (a few small files); test-bg-budget.cpp drives Policy with a simulated 4-core box.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace vibe {
namespace bg {
namespace budget {

// ── Kinds (the DEFAULT order on a fresh box, and what a row may do) ───────────────────────────────────────────────
enum Cat : int { kBand = 0, kSkim = 1, kKeep = 2, kText = 3, kPictures = 4, kSafety = 5, kCatN = 6 };
/** A VFO's decoder id → its kind. DSC / NAVTEX are distress watches: listed, never cut. */
inline int catOf(const std::string& dec) {
    if (dec == "dsc" || dec == "dsc-vhf" || dec == "navtex") return kSafety;
    if (dec == "spots-band") return kBand;
    if (dec == "wefax" || dec == "wefax-stations" || dec == "sstv") return kPictures;
    if (dec == "ft8" || dec == "ndb-skim" || dec.rfind("cw-skim", 0) == 0 || dec.rfind("psk-skim", 0) == 0 || dec.rfind("rtty-skim", 0) == 0)
        return kSkim;
    return kText;
}
/** The default rank of a kind (lower = higher priority): the all-band skimmers keep their depth longest (Stuart's goal:
 *  the best all-band skimmer), pictures give way first (a chart is the cheapest loss to the PSK Reporter feed). */
inline int defaultRankOf(int cat) {
    switch (cat) { case kBand: return 0; case kSkim: return 1; case kKeep: return 2; case kText: return 3; case kPictures: return 4; }
    return 5;
}
/** "<serial>:<dec>@<kHz>" — cleaned so it can never break the order string or the ledger. */
inline std::string itemKey(const std::string& serial, const std::string& what, double hz = NAN) {
    std::string k = serial + ":" + what;
    if (std::isfinite(hz)) { char b[32]; std::snprintf(b, sizeof b, "@%.1f", hz / 1e3); k += b; }
    for (auto& ch : k) if (ch == ',' || ch == '\t' || ch == '\n' || ch == '\r' || ch == ' ' || ch == '"' || ch == '\\') ch = '_';
    if (k.size() > 80) k.resize(80);
    return k;
}

// ── One radio's line in the ledger ────────────────────────────────────────────────────────────────────────────────
struct Item {
    std::string key, label;  ///< label: "Band skimmer 40 m (7.074 MHz)" — the radio's name is the entry's
    int cat = kText;
    int level = 0;           ///< budget steps taken on it
    int maxLevel = 0;        ///< steps it could take in all (level + what is left)
    int nextKind = 2;        ///< its next step: 0 depth, 1 extra modes, 2 paused
    double costPct = 0;      ///< what it costs now, % of one core (its threads' own clocks)
    std::string state;       ///< in words, for the card ("full depth", "CW / RTTY / PSK off", "paused by the CPU budget")
};
enum Cls : int { kIdle = 0, kListener = 1, kPass = 2 };
struct Entry {
    std::string id;              ///< the file's id (the process)
    std::string name;            ///< the radio, for the words ("RSP1B")
    int cls = kIdle;
    double bgCores = 0;          ///< its background decoding's CPU, cores
    double frontDropPerMin = 0;  ///< s of IQ a minute its background front end dropped
    bool urgentDrop = false;     ///< its satellite pass's decoder dropped input since the last tick
    std::string passName;        ///< the pass on it ("Meteor-M2-4 LRPT"), "" = none
    std::vector<Item> items;
};
inline std::string cleanField(std::string s, size_t max = 80) {
    for (auto& ch : s) if (ch == '\n' || ch == '\t' || ch == '\r') ch = ' ';
    if (s.size() > max) s.resize(max);
    return s;
}
/** Lines of tab-separated fields: the radio's, then one per item. */
inline std::string serialize(const Entry& e) {
    char b[200];
    std::snprintf(b, sizeof b, "v2\t%d\t%.3f\t%.3f\t%d\t", e.cls, e.bgCores, e.frontDropPerMin, e.urgentDrop ? 1 : 0);
    std::string s = b + cleanField(e.name, 60) + "\t" + cleanField(e.passName, 60) + "\n";
    for (const auto& it : e.items) {
        std::snprintf(b, sizeof b, "i\t%d\t%d\t%d\t%d\t%.2f\t", it.cat, it.level, it.maxLevel, it.nextKind, it.costPct);
        s += b + cleanField(it.key) + "\t" + cleanField(it.label) + "\t" + cleanField(it.state) + "\n";
    }
    return s;
}
inline std::vector<std::string> splitTabs(const std::string& line) {
    std::vector<std::string> f;
    size_t p = 0;
    for (;;) { size_t q = line.find('\t', p); f.push_back(line.substr(p, q == std::string::npos ? std::string::npos : q - p)); if (q == std::string::npos) break; p = q + 1; }
    return f;
}
inline bool deserialize(const std::string& text, Entry& e) {
    size_t p = 0; bool head = false;
    while (p < text.size()) {
        size_t q = text.find('\n', p); if (q == std::string::npos) q = text.size();
        const std::string line = text.substr(p, q - p);
        p = q + 1;
        if (line.empty()) continue;
        const auto f = splitTabs(line);
        if (f[0] == "v2" && f.size() >= 7) {
            e.cls = std::atoi(f[1].c_str()); e.bgCores = std::atof(f[2].c_str()); e.frontDropPerMin = std::atof(f[3].c_str());
            e.urgentDrop = f[4] == "1"; e.name = f[5]; e.passName = f[6]; head = true;
        } else if (f[0] == "i" && f.size() >= 9 && head) {
            Item it; it.cat = std::atoi(f[1].c_str()); it.level = std::atoi(f[2].c_str()); it.maxLevel = std::atoi(f[3].c_str());
            it.nextKind = std::atoi(f[4].c_str()); it.costPct = std::atof(f[5].c_str()); it.key = f[6]; it.label = f[7]; it.state = f[8];
            e.items.push_back(it);
        }
    }
    return head;
}

// ── The owner's order ─────────────────────────────────────────────────────────────────────────────────────────────
/** Item keys, top first. Empty = never saved: every item takes its kind's default rank. */
struct Order {
    std::vector<std::string> keys;
    std::string str() const { std::string s; for (size_t i = 0; i < keys.size(); ++i) { if (i) s += ","; s += keys[i]; } return s; }
};
inline Order parseOrder(const std::string& s) {
    Order o;
    size_t p = 0;
    while (p < s.size()) {
        size_t q = s.find(',', p); if (q == std::string::npos) q = s.size();
        std::string id = s.substr(p, q - p);
        while (!id.empty() && (id.front() == ' ' || id.front() == '"')) id.erase(id.begin());
        while (!id.empty() && (id.back() == ' ' || id.back() == '"' || id.back() == '\n' || id.back() == '\r')) id.pop_back();
        if (!id.empty() && id.size() <= 80 && id.find(':') != std::string::npos
            && std::find(o.keys.begin(), o.keys.end(), id) == o.keys.end() && o.keys.size() < 256) o.keys.push_back(id);
        p = q + 1;
    }
    return o;
}
/** One row as the box lists it (an item and the radio it is on). */
struct Row { const Entry* e = nullptr; const Item* it = nullptr; };
/** ★★ THE BOX'S LIST, top first: items the owner placed, in his order; then the rest (new since he saved, or all of them
 *  on a fresh box) by their kind's default rank, then radio, then key. Distress watches last (they are never cut, and the
 *  card shows them fixed). Deterministic: every process builds the same list from the same ledger. */
inline std::vector<Row> ordered(const std::vector<Entry>& entries, const Order& order) {
    std::map<std::string, size_t> pos;
    for (size_t i = 0; i < order.keys.size(); ++i) pos[order.keys[i]] = i;
    std::vector<Row> rows;
    for (const auto& e : entries) for (const auto& it : e.items) rows.push_back({ &e, &it });
    auto rankKey = [&](const Row& r) {
        const bool safety = r.it->cat == kSafety;
        const auto f = pos.find(r.it->key);
        return std::make_tuple(safety ? 2 : (f != pos.end() ? 0 : 1), f != pos.end() ? (long)f->second : (long)defaultRankOf(r.it->cat),
                               r.e->name, r.it->key);
    };
    std::stable_sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) { return rankKey(a) < rankKey(b); });
    return rows;
}

// ── The box, as measured this tick ────────────────────────────────────────────────────────────────────────────────
struct Box {
    int64_t nowMs = 0;
    int cores = 1;
    double busyPct = -1;        ///< /proc/stat, 0..100 (-1 unknown: only the drop signals count)
    double clockFrac = 1.0;     ///< the clock the CPU is ALLOWED / its maximum (a capped Pi runs slower)
    double curGHz = 0, maxGHz = 0;
    bool throttled = false;     ///< throttled now (heat or power)
    int64_t lastStepMs = -1;    ///< the last budget step anyone on the box took (bgbudget.step), -1 never
};

// ── The thresholds, with their reasons ────────────────────────────────────────────────────────────────────────────
constexpr double kFrontDropSecPerMin = 1.5;  ///< BG-EASE's allowance (2.5 % of the capture): above it slots start going
constexpr double kBusyHigh = 95.0;           ///< nothing dropping but the box this busy: no headroom left for anyone
constexpr double kBusyHighPass = 85.0;       ///< …while a pass is on anywhere: keep a core's worth free for it
constexpr double kBusyLow = 80.0;            ///< a step comes back only below this (the gap is the hysteresis)
/** ★★ (live on the Pi 500, 16:12 11-28) DROPS ARE A CPU PROBLEM ONLY WHEN THE CPU IS SHORT. The first test build shed the
 *  WEFAX and RTTY VFOs for 1.5-9 s/min of front-end drops with the box 35 % busy — drops shedding could not cure. */
constexpr double kDropsNeedBusy = 85.0;
constexpr int64_t kShedStepMs = 15000;       ///< one step box-wide per FT8 slot — its effect shows before the next
constexpr int64_t kRestoreStepMs = 30000;    ///< and back half as fast
constexpr int64_t kUrgentStepMs = 4000;      ///< a pass's decoder dropping: a step every other tick — its harm is now
constexpr int64_t kCalmMs = 180000;          ///< 3 calm minutes before anything comes back (BG-EASE's restore wait)

enum class Act { None, Shed, Restore };
struct Decision {
    Act act = Act::None;
    std::string id;     ///< the radio (ledger id) that acts
    std::string key;    ///< the item it acts on
    int row = 0;        ///< its place in the box's list (1 = the top of the owner's rows)
    int rows = 0;
    std::string why;    ///< in plain words ("to keep the Meteor-M2-4 LRPT pass whole")
};

/** ★ The box's capacity in words, "" unless it IS limited: throttled now, or its clock capped below the chip's maximum.
 *  ★★ Never from the current clock alone — an ondemand / schedutil governor idles it down (live 11-28: "1.7 of 2.2"). */
inline std::string powerWords(const Box& b) {
    if (!(b.clockFrac < 0.95) && !b.throttled) return std::string();
    char t[160];
    if (b.maxGHz > 0 && b.curGHz > 0 && b.clockFrac < 0.95)
        std::snprintf(t, sizeof t, "this machine is power-limited or hot: running at %.1f GHz of %.1f", b.curGHz, b.maxGHz);
    else std::snprintf(t, sizeof t, "this machine is power-limited or hot (throttled)");
    return t;
}

class Policy {
public:
    /** ★ One tick, the same on every radio process. `entries` = every live radio's line (this one included). */
    Decision tick(const Box& b, const std::vector<Entry>& entries, const Order& order) {
        Decision d;
        if (firstMs_ < 0) firstMs_ = b.nowMs;
        // ── what is wrong, worst first ──
        std::string pass;
        for (auto& e : entries) if (e.cls == kPass && !e.passName.empty()) { pass = e.passName; break; }
        std::string why;
        bool urgent = false;
        for (auto& e : entries) if (e.urgentDrop) {
            urgent = true;
            why = "to keep the " + (e.passName.empty() ? std::string("satellite") : e.passName) + " pass whole (its decoder fell behind)";
            break;
        }
        if (why.empty() && (b.busyPct < 0 || b.busyPct >= kDropsNeedBusy)) {
            const Entry* worst = nullptr;
            for (auto& e : entries) if (e.frontDropPerMin > kFrontDropSecPerMin && (!worst || e.frontDropPerMin > worst->frontDropPerMin)) worst = &e;
            if (worst) {
                char t[200];
                std::snprintf(t, sizeof t, "to keep %s's background channels fed (it dropped %.1f s of IQ a minute)", worst->name.c_str(), worst->frontDropPerMin);
                why = t;
            }
        }
        const double high = pass.empty() ? kBusyHigh : kBusyHighPass;
        if (why.empty() && b.busyPct >= high) {
            char t[200];
            if (!pass.empty()) std::snprintf(t, sizeof t, "to keep the %s pass whole (the machine is %.0f %% busy)", pass.c_str(), b.busyPct);
            else std::snprintf(t, sizeof t, "the machine is %.0f %% busy", b.busyPct);
            why = t;
        }
        const std::string pw = powerWords(b);
        if (!why.empty() && !pw.empty()) why += " \xe2\x80\x94 " + pw;
        const auto rows = ordered(entries, order);
        int nOwner = 0; for (auto& r : rows) if (r.it->cat != kSafety) ++nOwner;
        if (!why.empty()) {
            lastOverMs_ = b.nowMs;
            if (b.lastStepMs >= 0 && b.nowMs - b.lastStepMs < (urgent ? kUrgentStepMs : kShedStepMs)) return d;
            // ── the victim: the LOWEST row with anything left to give (never a pass's radio, never a distress watch) ──
            for (int i = (int)rows.size() - 1; i >= 0; --i) {
                const Row& r = rows[(size_t)i];
                if (r.it->cat == kSafety || r.e->cls == kPass || r.it->level >= r.it->maxLevel) continue;
                d.act = Act::Shed; d.id = r.e->id; d.key = r.it->key; d.row = i + 1; d.rows = nOwner; d.why = why;
                return d;
            }
            return d;   // ★ nothing left to shed: the health card says TOO HEAVY
        }
        // ── calm: give back, the TOP of the list first (a process just started has seen no calm yet: it waits too) ──
        const int64_t since = std::max(lastOverMs_, firstMs_);
        const bool calm = (b.busyPct < 0 || b.busyPct < kBusyLow) && b.nowMs - since >= kCalmMs;
        if (!calm || (b.lastStepMs >= 0 && b.nowMs - b.lastStepMs < kRestoreStepMs)) return d;
        for (size_t i = 0; i < rows.size(); ++i) {
            const Row& r = rows[i];
            if (r.it->level <= 0) continue;
            d.act = Act::Restore; d.id = r.e->id; d.key = r.it->key; d.row = (int)i + 1; d.rows = nOwner; d.why = "calm for 3 minutes";
            return d;
        }
        return d;
    }
    void setLastOver(int64_t ms) { lastOverMs_ = ms; }
private:
    int64_t lastOverMs_ = -1, firstMs_ = -1;
};

// ── The ledger's files ────────────────────────────────────────────────────────────────────────────────────────────
class Board {
public:
    ~Board() { close(); }
    void open(const std::string& dir, const std::string& id) {
        if (fd_ >= 0 || dir.empty()) return;
        dir_ = dir; id_ = id;
        fd_ = ::open(path().c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (fd_ >= 0 && ::flock(fd_, LOCK_EX | LOCK_NB) != 0) { ::close(fd_); fd_ = -1; }
    }
    void close() {
        if (fd_ < 0) return;
        ::unlink(path().c_str());
        ::flock(fd_, LOCK_UN); ::close(fd_); fd_ = -1; last_.clear();
    }
    bool isOpen() const { return fd_ >= 0; }
    void publish(const Entry& e) {
        if (fd_ < 0) return;
        const std::string s = serialize(e);
        if (s == last_) return;
        last_ = s;
        if (::ftruncate(fd_, 0) == 0) (void)!::pwrite(fd_, s.data(), s.size(), 0);
    }
    /** Every live radio's line (a dead process's file is unlocked: it counts for nothing). */
    static std::vector<Entry> all(const std::string& dir) {
        std::vector<Entry> out;
        if (dir.empty()) return out;
        DIR* d = ::opendir(dir.c_str());
        if (!d) return out;
        while (dirent* de = ::readdir(d)) {
            const std::string f = de->d_name;
            if (f.rfind("bgbudget-", 0) != 0 || f.size() < 16 || f.compare(f.size() - 6, 6, ".state") != 0) continue;
            const int fd = ::open((dir + "/" + f).c_str(), O_RDONLY | O_CLOEXEC);
            if (fd < 0) continue;
            const bool alive = ::flock(fd, LOCK_SH | LOCK_NB) != 0;
            if (!alive) ::flock(fd, LOCK_UN);
            std::string text;
            if (alive) { char b[8192]; ssize_t got = ::pread(fd, b, sizeof b, 0); if (got > 0) text.assign(b, (size_t)got); }
            ::close(fd);
            if (text.empty()) continue;
            Entry e;
            if (!deserialize(text, e)) continue;
            e.id = f.substr(9, f.size() - 15);
            out.push_back(e);
        }
        ::closedir(d);
        std::sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) { return a.id < b.id; });
        return out;
    }
    static int64_t lastStep(const std::string& dir) {
        if (dir.empty()) return -1;
        const int fd = ::open((dir + "/bgbudget.step").c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return -1;
        char b[32] = {0};
        const ssize_t got = ::pread(fd, b, sizeof b - 1, 0);
        ::close(fd);
        return got > 0 ? std::atoll(b) : -1;
    }
    static void noteStep(const std::string& dir, int64_t ms) { writeFile(dir, "bgbudget.step", std::to_string((long long)ms)); }
    /** ★ The owner's order as the front door last saved it ("" = never saved: the default). */
    static std::string readOrder(const std::string& dir) {
        if (dir.empty()) return std::string();
        const int fd = ::open((dir + "/bg-priority").c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return std::string();
        std::string s; char b[4096]; ssize_t got;
        off_t at = 0;
        while ((got = ::pread(fd, b, sizeof b, at)) > 0 && s.size() < 32768) { s.append(b, (size_t)got); at += got; }
        ::close(fd);
        return s;
    }
    static bool writeOrder(const std::string& dir, const Order& o) { return writeFile(dir, "bg-priority", o.str()); }
private:
    static bool writeFile(const std::string& dir, const char* name, const std::string& s) {
        if (dir.empty()) return false;
        const std::string p = dir + "/" + name, t = p + ".tmp" + std::to_string((long long)::getpid());
        const int fd = ::open(t.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (fd < 0) return false;
        const bool ok = ::write(fd, s.data(), s.size()) == (ssize_t)s.size();
        ::close(fd);
        return ok && ::rename(t.c_str(), p.c_str()) == 0;
    }
    std::string path() const { return dir_ + "/bgbudget-" + id_ + ".state"; }
    std::string dir_, id_, last_;
    int fd_ = -1;
};

/** ★ curGHz = the clock the CPU is ALLOWED now (scaling_max_freq — lowered by a thermal / power cap), maxGHz = the chip's
 *  maximum (cpuinfo_max_freq). Never scaling_cur_freq: that is the governor's idea of the moment, not a limit. */
inline void readClock(double& curGHz, double& maxGHz) {
    curGHz = maxGHz = 0;
    auto rd = [](const char* p) -> double {
        FILE* f = std::fopen(p, "r");
        if (!f) return 0;
        long long v = 0;
        const int k = std::fscanf(f, "%lld", &v);
        std::fclose(f);
        return k == 1 ? (double)v / 1e6 : 0;   // kHz → GHz
    };
    curGHz = rd("/sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq");
    maxGHz = rd("/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq");
}

}  // namespace budget
}  // namespace bg
}  // namespace vibe
