// vibe_avi_msglog.h — ★★★ b101 THE DATALINK MESSAGE LOG, IN RAM AND ON DISK, A FULL 24 HOURS (docs/v12/AVMSGS-24H.md).
//
// ★★★ WHY (Stuart, 2026-11-30, his XCover server on VDL2 at ~5.4 messages/s): the AIR & SEA map's MESSAGES tab said
//     "latest 500" and never went higher, and the history "appears to reset". The beta97 log (vibe_avi_service.h) kept the
//     newest 1500 in RAM — about 4.5 minutes at that rate. Stuart chose "RAM + disk, full 24 h":
//
//  • RAM: the newest messages, a RAM-SCALED ceiling (vibe::mapceil::rows, kBytesPerRow honest, never fewer than 1500).
//  • DISK: EVERY message, appended to one file per UTC clock hour in <gallery>/.avmsgs/ (YYYYMMDD-HH.tsv), 24 hours kept,
//    older hours removed, the whole folder bounded (kDiskMaxBytes, and it gives way before the disk fills).
//  • A RESTART loses nothing written: the files are read back (their index, and the newest messages into RAM) and the
//    message numbers carry on from the highest ever written (the files, else <dir>/.seq) — numbers never go backwards.
//  • ONE LOG PER SERVER (feedback_logs_server_wide_except_dxlog): every radio process on the box appends to the SAME files,
//    under an exclusive flock on <dir>/.lock, numbering under the same lock (the highest number in the files + 1), so the
//    file order IS the number order. Each process reads the others' lines back (only the bytes after what it has read).
//  • NEVER A WRITE PER MESSAGE: messages wait in RAM (pending) and go to disk in one append when 8 KB or 5 s old — by this
//    log's own thread (or the asker's, when it asks), never the decoder's or the audio's (Network > Audio > Spectrum >
//    Decoders). A message is numbered when it is written, so a client's cursor never skips one written late by another
//    radio; it is served from then on.
//  • BODIES: a message's text is kept only while the owner's bodies switch is on (vibe_avi_service.h, kLogTextMax), and
//    served only to an asker with the right — the same rule as before; on disk as in RAM.
//  • ASKING (msgsJson): newest first within a time window; after a cursor (since=), before a number (before= — paging
//    back), for one aircraft (key= ICAO address / registration / flight, the whole 24 h), with `total` (how many match the
//    window and the filter, RAM and disk) and `more` (older ones match past this page). Old clients' window / since / max
//    are unchanged; "v":2 marks this server for new clients.
//
// ── The file ─────────────────────────────────────────────────────────────────────────────────────────────────────
//   one message a line, tab-separated, 11 fields:  seq  t  icao  reg  flight  src  via  label  snr  snrMode  text
//   (t: UTC seconds with a tenth; icao: 6 hex or empty; snr: dB or empty; text: empty unless bodies were on; tabs and
//    line breaks inside a field become spaces). About 110 bytes a message without a body, up to ~330 with one.
//
// ── Bounds (★★★ NO OOM EVER — the 256 MB floor) ─────────────────────────────────────────────────────────────────────
//   RAM rows  = mapceil::rows(512 B, 1500, 65536): 256 MB → 4 096 · 1 GB → 16 384 · 3 GB → 49 152 · 8 GB+ → 65 536
//   index     = per hour: a mark every 64 lines (16 B) + each aircraft key's count (8 B) — a busy day ~0.3 MB
//   disk      = 24 h, at most kDiskMaxBytes (96 MB), and never past (free space − kDiskFloorBytes)
//   an answer = at most kPageMax messages; a filtered scan reads one hour file at a time, line by line.
#pragma once
#include "vibe_map_ceiling.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace vibeavi {

/** One message of the log. */
struct LogMsg {
    unsigned long long seq = 0;
    double t = 0;
    uint32_t icao = 0;
    std::string reg, flight, src, via, label, text, snrMode;
    float snr = NAN;
};

inline uint32_t logHash(const std::string& s) { uint32_t h = 2166136261u; for (unsigned char c : s) { h ^= c; h *= 16777619u; } return h; }
inline std::string icaoHex(uint32_t icao) { char b[8]; std::snprintf(b, sizeof b, "%06X", icao & 0xFFFFFF); return b; }
/** The keys an aircraft's message answers to (key=): its ICAO address (upper-case hex), registration, flight. */
inline bool logMsgHasKey(const LogMsg& m, const std::string& key) {
    if (key.empty()) return true;
    if (m.icao && key.size() == 6) { const std::string h = icaoHex(m.icao); bool eq = true; for (int i = 0; i < 6; ++i) if (std::toupper((unsigned char)key[i]) != h[i]) { eq = false; break; } if (eq) return true; }
    return (!m.reg.empty() && m.reg == key) || (!m.flight.empty() && m.flight == key);
}
/** A key as the index counts it: an ICAO address upper-cased, anything else as it is. */
inline std::string logKeyNorm(const std::string& k) {
    if (k.size() == 6 && std::all_of(k.begin(), k.end(), [](unsigned char c) { return std::isxdigit(c); })) { std::string u = k; for (char& c : u) c = (char)std::toupper((unsigned char)c); return u; }
    return k;
}

/** The log's options (0 RAM rows = the box's ceiling). Outside the class so it can be a default argument. */
struct MsgLogOpts { size_t ramMax = 0; uint64_t diskMax = 96ull << 20; double keepS = 86400; bool thread = true; };

class MsgLog {
public:
    static constexpr size_t kBytesPerRow = 512;                  ///< one RAM row, honestly: the struct, 7 strings, a body
    static constexpr size_t kRamFloor = 1500;                    ///< the beta97 log's whole size: never fewer
    static constexpr size_t kRamHardMax = 65536;                 ///< bounds the work of one answer on a big box
    static constexpr size_t kPageMax = 1500;                     ///< the most one answer carries (as before)
    static constexpr double kKeepS = 86400;                      ///< 24 h
    static constexpr uint64_t kDiskMaxBytes = 96ull << 20;       ///< the folder's ceiling (Stuart: 50–100 MB on a busy day)
    static constexpr uint64_t kDiskFloorBytes = 64ull << 20;     ///< never leave the disk with less than this free
    static constexpr size_t kFlushBytes = 8192;                  ///< pending → disk at 8 KB …
    static constexpr double kFlushAgeS = 5;                      ///< … or 5 s
    static constexpr size_t kPendingMax = 20000;                 ///< a disk that will not take them: RAM bounded all the same
    static constexpr int kMarkEvery = 64;                        ///< a mark (seq, t, offset) every 64 lines of a file

    using Opts = MsgLogOpts;
    explicit MsgLog(Opts o = Opts()) : o_(o) { if (!o_.ramMax) o_.ramMax = vibe::mapceil::rows(kBytesPerRow, kRamFloor, kRamHardMax); }
    ~MsgLog() { stop(); }

    size_t ramMax() const { return o_.ramMax; }
    /** The folder (made if missing); '' = RAM only. Read back lazily — the first message or the first question. */
    void setDir(const std::string& dir) {
        std::lock_guard<std::mutex> lk(m_);
        if (dir == dir_) return;
        dir_ = dir; loaded_ = false; files_.clear(); diskOk_ = false;
    }
    std::string dir() { std::lock_guard<std::mutex> lk(m_); return dir_; }
    /** For the tests: no thread, flush by hand. */
    void stop() {
        { std::lock_guard<std::mutex> lk(tm_); quit_ = true; }
        tcv_.notify_all();
        if (th_.joinable()) th_.join();
        bool any; { std::lock_guard<std::mutex> lk(pm_); any = !pend_.empty(); }
        if (any) flush(std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count());   // ★ the last seconds kept
    }

    /** A message heard (no number yet): into pending. Cheap — called with the aircraft table's lock held. */
    void add(LogMsg m) {
        {
            std::lock_guard<std::mutex> lk(pm_);
            if (pend_.size() >= kPendingMax) { pend_.pop_front(); ++lostPending_; }
            pendBytes_ += 110 + m.text.size();
            if (pend_.empty()) pendSince_ = m.t;
            pend_.push_back(std::move(m));
        }
        startThread_();
    }

    /** Pending → numbered → disk (when there is one) → RAM. `now`: the wall clock (the tests' own). */
    void flush(double now) {
        std::deque<LogMsg> batch;
        { std::lock_guard<std::mutex> lk(pm_); batch.swap(pend_); pendBytes_ = 0; }
        std::lock_guard<std::mutex> lk(m_);
        loadLocked_(now);
        if (batch.empty() && !diskOk_) return;
        if (!diskOk_) { for (auto& m : batch) { m.seq = ++seq_; ramPush_(std::move(m)); } trimRam_(now); return; }
        Flock fl(dir_ + "/.lock");
        ingestLocked_();                                   // the other radios' lines first: the numbers carry on from theirs
        if (!batch.empty()) {
            const int64_t hour = std::max<int64_t>((int64_t)std::floor(now / 3600), files_.empty() ? 0 : files_.back().hour);
            if (files_.empty() || files_.back().hour != hour) newFileLocked_(hour);
            std::string out; out.reserve(batch.size() * 140);
            for (auto& m : batch) { m.seq = ++seq_; lineOf_(m, out); }
            File& f = files_.back();
            const int fd = ::open((dir_ + "/" + f.name).c_str(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
            bool wrote = false;
            if (fd >= 0) {
                size_t off = 0;
                while (off < out.size()) { const ssize_t w = ::write(fd, out.data() + off, out.size() - off); if (w < 0 && errno == EINTR) continue; if (w <= 0) break; off += (size_t)w; }
                wrote = off == out.size();
                if (!wrote && off) { if (::ftruncate(fd, (off_t)f.bytes) != 0) {} }   // ★ never a half line
                ::close(fd);
            }
            if (wrote) { ingestLocked_(); ++flushes_; }        // ★ our own lines read back as everyone's are: one path
            else { ++writeFails_; for (auto& m : batch) ramPush_(std::move(m)); }   // RAM only; the numbers stay ours
        }
        trimDiskLocked_(now);
        trimRam_(now);
    }

    struct Query { unsigned long long since = 0, before = 0; double windowS = 3600; size_t max = 300; std::string key; bool withText = false; };
    /** {"v":2,"seq":<newest>,"keep":<s>,"max":<ram rows>,"total":N,"more":bool,"from":<oldest held t>,"disk":bool,
     *   "msgs":[…newest first…],"trunc":bool} — `trunc` = `more` (the old clients' cap bit). */
    template <class Name, class Esc>
    std::string json(double now, const Query& q, Name labelName, Esc esc) {
        flush(now);   // ★ what was heard is numbered before it is asked for (one small append at most)
        std::lock_guard<std::mutex> lk(m_);
        const double from = now - std::max(0.0, std::min(o_.keepS, q.windowS));
        const size_t cap = std::max<size_t>(1, std::min(q.max, kPageMax));
        const std::string key = logKeyNorm(q.key);
        std::vector<LogMsg> got; bool more = false;
        page_(from, q.since, q.before, key, cap, got, more);
        const unsigned long long total = total_(from, key);
        std::string o = "{\"v\":2,\"seq\":" + std::to_string(seq_) + ",\"keep\":" + std::to_string((long long)o_.keepS)
                      + ",\"max\":" + std::to_string(o_.ramMax) + ",\"total\":" + std::to_string(total) + ",\"more\":" + (more ? "true" : "false");
        { char b[64]; std::snprintf(b, sizeof b, ",\"from\":%.1f", heldFrom_()); o += b; }
        o += std::string(",\"disk\":") + (diskOk_ ? "true" : "false");
        if (trimmedForSpace_) o += ",\"spaceTrim\":true";   // ★ hours inside the 24 h removed for space (kDiskMaxBytes / the disk's floor)
        o += ",\"msgs\":[";
        for (size_t i = 0; i < got.size(); ++i) {
            const LogMsg& m = got[i];
            if (i) o += ',';
            char hd[96]; std::snprintf(hd, sizeof hd, "{\"id\":%llu,\"t\":%.1f", m.seq, m.t);
            o += hd;
            if (m.icao) o += ",\"icao\":\"" + icaoHex(m.icao) + "\"";
            if (!m.reg.empty()) o += ",\"reg\":\"" + esc(m.reg) + "\"";
            if (!m.flight.empty()) o += ",\"flight\":\"" + esc(m.flight) + "\"";
            o += ",\"src\":\"" + esc(m.src) + "\"";
            if (!m.via.empty()) o += ",\"via\":\"" + esc(m.via) + "\"";
            o += ",\"label\":\"" + esc(m.label) + "\"";
            { const char* nm = labelName(m.label); if (nm && *nm) o += ",\"name\":\"" + esc(nm) + "\""; }
            if (q.withText && !m.text.empty()) o += ",\"text\":\"" + esc(m.text) + "\"";
            if (!std::isnan(m.snr)) { char sn[64]; std::snprintf(sn, sizeof sn, ",\"snr\":%.1f,\"snrMode\":\"%s\"", m.snr, esc(m.snrMode).c_str()); o += sn; }
            o += '}';
        }
        o += "],\"trunc\":"; o += more ? "true" : "false"; o += '}';
        return o;
    }

    // ── for the tests and the admin line ──
    size_t ramSize() { std::lock_guard<std::mutex> lk(m_); return ram_.size(); }
    unsigned long long seq() { std::lock_guard<std::mutex> lk(m_); return seq_; }
    size_t pending() { std::lock_guard<std::mutex> lk(pm_); return pend_.size(); }
    uint64_t diskBytes() { std::lock_guard<std::mutex> lk(m_); uint64_t n = 0; for (const auto& f : files_) n += f.bytes; return n; }
    size_t files() { std::lock_guard<std::mutex> lk(m_); return files_.size(); }
    bool diskOk() { std::lock_guard<std::mutex> lk(m_); return diskOk_; }
    /** The index's own bytes (marks + key counts), for the 256 MB budget's test. */
    size_t indexBytes() { std::lock_guard<std::mutex> lk(m_); size_t n = 0; for (const auto& f : files_) n += f.marks.capacity() * sizeof(Mark) + f.keys.size() * 8 + f.keyMap.size() * 40; return n; }

private:
    struct Flock {
        int fd = -1;
        explicit Flock(const std::string& p) { fd = ::open(p.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644); if (fd >= 0) while (::flock(fd, LOCK_EX) != 0 && errno == EINTR) {} }
        ~Flock() { if (fd >= 0) { ::flock(fd, LOCK_UN); ::close(fd); } }
    };
    struct Mark { unsigned long long seq; float dt; uint32_t off; };   // a line's number, its time past the hour, its offset
    struct File {
        std::string name; int64_t hour = 0;
        uint64_t bytes = 0;                 ///< read up to here (whole lines)
        unsigned long long first = 0, last = 0; double tFirst = 0, tLast = 0; size_t count = 0;
        std::vector<Mark> marks;            ///< every kMarkEvery-th line (the first line always)
        std::unordered_map<uint32_t, uint32_t> keyMap;   ///< the hour still being written: key hash → messages
        std::vector<std::pair<uint32_t, uint32_t>> keys; ///< a finished hour's, sorted (8 B each)
        uint32_t keyCount(uint32_t h) const {
            if (!keyMap.empty()) { auto it = keyMap.find(h); return it == keyMap.end() ? 0 : it->second; }
            auto it = std::lower_bound(keys.begin(), keys.end(), std::make_pair(h, 0u));
            return it != keys.end() && it->first == h ? it->second : 0;
        }
        void seal() { if (keyMap.empty()) return; keys.assign(keyMap.begin(), keyMap.end()); std::sort(keys.begin(), keys.end()); keyMap.clear(); keyMap.rehash(0); marks.shrink_to_fit(); }
    };

    // ── the line ──
    static void field_(std::string& o, const std::string& s) { for (char c : s) o += (c == '\t' || c == '\n' || c == '\r') ? ' ' : c; }
    static void lineOf_(const LogMsg& m, std::string& o) {
        char b[64];
        std::snprintf(b, sizeof b, "%llu\t%.1f\t", m.seq, m.t); o += b;
        if (m.icao) o += icaoHex(m.icao);
        o += '\t'; field_(o, m.reg); o += '\t'; field_(o, m.flight); o += '\t'; field_(o, m.src); o += '\t'; field_(o, m.via);
        o += '\t'; field_(o, m.label); o += '\t';
        if (!std::isnan(m.snr)) { std::snprintf(b, sizeof b, "%.1f", m.snr); o += b; }
        o += '\t'; field_(o, m.snrMode); o += '\t'; field_(o, m.text); o += '\n';
    }
    /** A line back into a message (false: not one of ours — skipped). `full`: the strings too (else seq, t and the keys). */
    static bool parse_(const char* p, size_t n, LogMsg& m, bool full = true) {
        const char* f[11]; size_t len[11]; size_t k = 0; const char* s = p;
        for (size_t i = 0; i <= n && k < 11; ++i) if (i == n || p[i] == '\t') { f[k] = s; len[k] = (size_t)(p + i - s); ++k; s = p + i + 1; }
        if (k != 11) return false;
        char nb[32];
        auto num = [&](int i) -> const char* { const size_t l = std::min<size_t>(len[i], sizeof nb - 1); std::memcpy(nb, f[i], l); nb[l] = 0; return nb; };
        m.seq = std::strtoull(num(0), nullptr, 10); if (!m.seq) return false;
        m.t = std::atof(num(1));
        m.icao = len[2] ? (uint32_t)std::strtoul(num(2), nullptr, 16) : 0;
        m.reg.assign(f[3], len[3]); m.flight.assign(f[4], len[4]);
        if (!full) return true;
        m.src.assign(f[5], len[5]); m.via.assign(f[6], len[6]); m.label.assign(f[7], len[7]);
        m.snr = len[8] ? (float)std::atof(num(8)) : NAN;
        m.snrMode.assign(f[9], len[9]); m.text.assign(f[10], len[10]);
        return true;
    }
    static std::string hourName_(int64_t hour) {
        const time_t t = (time_t)(hour * 3600); struct tm g{}; gmtime_r(&t, &g);
        char b[32]; std::strftime(b, sizeof b, "%Y%m%d-%H.tsv", &g); return b;
    }
    static bool hourOf_(const std::string& n, int64_t& hour) {
        int y, mo, d, h; char tail[8] = {};
        if (n.size() != 15 || std::sscanf(n.c_str(), "%4d%2d%2d-%2d.%3s", &y, &mo, &d, &h, tail) != 5 || std::strcmp(tail, "tsv")) return false;
        struct tm g{}; g.tm_year = y - 1900; g.tm_mon = mo - 1; g.tm_mday = d; g.tm_hour = h;
        hour = (int64_t)timegm(&g) / 3600; return true;
    }
    // ── RAM ──
    void ramPush_(LogMsg&& m) {
        if (!ram_.empty() && m.seq <= ram_.back().seq) return;   // ★ never twice, never out of order
        ram_.push_back(std::move(m));
        while (ram_.size() > o_.ramMax) ram_.pop_front();
    }
    void trimRam_(double now) { while (!ram_.empty() && now - ram_.front().t > o_.keepS) ram_.pop_front(); }
    double heldFrom_() const {
        if (diskOk_) for (const auto& f : files_) if (f.count) return f.tFirst;
        return ram_.empty() ? 0 : ram_.front().t;
    }

    // ── disk ──
    void newFileLocked_(int64_t hour) {
        if (!files_.empty()) files_.back().seal();
        File f; f.hour = hour; f.name = hourName_(hour);
        files_.push_back(std::move(f));
        writeSeqLocked_();   // ★ the high-water mark once an hour (and before any hour is removed)
    }
    void writeSeqLocked_() {
        const std::string p = dir_ + "/.seq", tmp = p + ".tmp";
        if (FILE* fp = std::fopen(tmp.c_str(), "w")) { std::fprintf(fp, "%llu\n", seq_); if (std::fclose(fp) == 0) std::rename(tmp.c_str(), p.c_str()); }
    }
    /** Index the bytes of `f` after f.bytes (whole lines only); `toRam`: every message into RAM as well. */
    void indexFile_(File& f, bool toRam) {
        const int fd = ::open((dir_ + "/" + f.name).c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return;
        struct stat sb{};
        if (::fstat(fd, &sb) != 0 || (uint64_t)sb.st_size <= f.bytes) { ::close(fd); return; }
        std::vector<char> buf(64 * 1024);
        std::string carry;
        uint64_t off = f.bytes;
        const double hourT = (double)f.hour * 3600;
        for (;;) {
            const ssize_t r = ::pread(fd, buf.data(), buf.size(), (off_t)(off + carry.size()));
            if (r <= 0) break;
            carry.append(buf.data(), (size_t)r);
            size_t s = 0;
            for (size_t i = 0; i < carry.size(); ++i) {
                if (carry[i] != '\n') continue;
                const uint32_t lineOff = (uint32_t)(off + s);
                LogMsg m;
                if (parse_(carry.data() + s, i - s, m, toRam)) {
                    if (f.count % kMarkEvery == 0) f.marks.push_back({ m.seq, (float)(m.t - hourT), lineOff });
                    if (!f.count) { f.first = m.seq; f.tFirst = m.t; }
                    f.last = std::max(f.last, m.seq); f.tLast = std::max(f.tLast, m.t); ++f.count;
                    if (m.seq > seq_) seq_ = m.seq;
                    if (m.icao) ++f.keyMap[logHash(icaoHex(m.icao))];
                    if (!m.reg.empty()) ++f.keyMap[logHash(m.reg)];
                    if (!m.flight.empty() && m.flight != m.reg) ++f.keyMap[logHash(m.flight)];
                    if (toRam) ramPush_(std::move(m));
                }
                s = i + 1;
            }
            off += s; carry.erase(0, s);
            if ((size_t)r < buf.size()) break;
        }
        f.bytes = off;
        ::close(fd);
    }
    /** The other radios' new lines (and our own just written): the newest file's tail, and any newer hour's file. */
    void ingestLocked_() {
        const int64_t newest = files_.empty() ? INT64_MIN : files_.back().hour;
        std::vector<int64_t> fresh;
        if (DIR* dp = ::opendir(dir_.c_str())) {
            while (dirent* e = ::readdir(dp)) { int64_t h; if (hourOf_(e->d_name, h) && h > newest) fresh.push_back(h); }
            ::closedir(dp);
        }
        std::sort(fresh.begin(), fresh.end());
        if (!files_.empty()) indexFile_(files_.back(), true);
        for (int64_t h : fresh) {
            if (!files_.empty()) files_.back().seal();
            File f; f.hour = h; f.name = hourName_(h);
            files_.push_back(std::move(f));
            indexFile_(files_.back(), true);
        }
    }
    void loadLocked_(double now) {
        if (loaded_) return;
        loaded_ = true; diskOk_ = false;
        if (dir_.empty()) return;
        ::mkdir(dir_.c_str(), 0755);
        if (::access(dir_.c_str(), W_OK | X_OK) != 0) return;
        Flock fl(dir_ + "/.lock");
        std::vector<int64_t> hours;
        if (DIR* dp = ::opendir(dir_.c_str())) { while (dirent* e = ::readdir(dp)) { int64_t h; if (hourOf_(e->d_name, h)) hours.push_back(h); } ::closedir(dp); }
        std::sort(hours.begin(), hours.end());
        std::deque<LogMsg> before; ram_.swap(before);
        for (int64_t h : hours) {   // ★ every file indexed first (even one past the 24 h): its numbers count for the high-water
            File f; f.hour = h; f.name = hourName_(h);
            indexFile_(f, false);
            files_.push_back(std::move(f));
        }
        for (size_t i = 0; i + 1 < files_.size(); ++i) files_[i].seal();
        // the numbers carry on from the highest ever written
        if (FILE* fp = std::fopen((dir_ + "/.seq").c_str(), "r")) { unsigned long long v = 0; if (std::fscanf(fp, "%llu", &v) == 1 && v > seq_) seq_ = v; std::fclose(fp); }
        // the newest messages back into RAM
        const unsigned long long top = files_.empty() ? 0 : files_.back().last;
        const unsigned long long ramFrom = top >= o_.ramMax ? top - o_.ramMax + 1 : 1;
        for (auto& f : files_) if (f.count && f.last >= ramFrom)
            readRange_(f, offsetAtOrBefore_(f, ramFrom), f.bytes, [&](LogMsg&& m) { if (m.seq >= ramFrom) ramPush_(std::move(m)); return true; });
        for (auto& m : before) { if (m.seq > seq_) seq_ = m.seq; ramPush_(std::move(m)); }   // anything numbered before the disk was read
        diskOk_ = true;
        lastTrim_ = 0;
        trimDiskLocked_(now);
    }
    /** Every line of `f` in [a, b) (byte offsets), in file order; `fn` false stops. */
    template <class Fn> bool readRange_(const File& f, uint64_t a, uint64_t b, Fn fn, bool full = true) const {
        if (b <= a) return true;
        const int fd = ::open((dir_ + "/" + f.name).c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return true;
        std::vector<char> buf(64 * 1024);
        std::string carry; uint64_t off = a; bool go = true;
        while (go && off < b) {
            const size_t want = (size_t)std::min<uint64_t>(buf.size(), b - off);
            const ssize_t r = ::pread(fd, buf.data(), want, (off_t)off);
            if (r <= 0) break;
            off += (uint64_t)r;
            carry.append(buf.data(), (size_t)r);
            size_t s = 0;
            for (size_t i = 0; i < carry.size() && go; ++i) {
                if (carry[i] != '\n') continue;
                LogMsg m; if (parse_(carry.data() + s, i - s, m, full)) go = fn(std::move(m));
                s = i + 1;
            }
            carry.erase(0, s);
        }
        ::close(fd);
        return go;
    }
    /** The byte offset of a line numbered ≤ `seq` (the mark at or before it; the caller filters the rest). */
    static uint64_t offsetAtOrBefore_(const File& f, unsigned long long seq) {
        auto it = std::upper_bound(f.marks.begin(), f.marks.end(), seq, [](unsigned long long s, const Mark& mk) { return s < mk.seq; });
        return it == f.marks.begin() ? 0 : std::prev(it)->off;
    }
    void trimDiskLocked_(double now) {
        if (!diskOk_) return;
        if (lastTrim_ > 0 && now - lastTrim_ < 60 && now >= lastTrim_) return;
        lastTrim_ = now;
        uint64_t total = 0; for (const auto& f : files_) total += f.bytes;
        uint64_t cap = o_.diskMax;
        struct statvfs vs{};
        if (::statvfs(dir_.c_str(), &vs) == 0) {
            const uint64_t freeB = (uint64_t)vs.f_bavail * (uint64_t)vs.f_frsize;
            const uint64_t room = freeB > kDiskFloorBytes ? freeB - kDiskFloorBytes : 0;
            cap = std::min<uint64_t>(cap, total + room);   // ★ the disk's own floor: our oldest hours go before it fills
        }
        bool any = false;
        while (files_.size() > 1 && (files_.front().tLast < now - o_.keepS || total > cap)) {
            if (!any) { writeSeqLocked_(); any = true; }
            total -= files_.front().bytes;
            if (files_.front().tLast >= now - o_.keepS) ++trimmedForSpace_;
            ::unlink((dir_ + "/" + files_.front().name).c_str());
            files_.erase(files_.begin());
            edge_ = EdgeCache();
        }
        // a lone hour past the 24 h (a server off for a day): removed too, once the high-water is kept
        if (files_.size() == 1 && files_.front().count && files_.front().tLast < now - o_.keepS) {
            writeSeqLocked_();
            ::unlink((dir_ + "/" + files_.front().name).c_str());
            files_.clear(); edge_ = EdgeCache();
        }
    }

    // ── asking ──
    /** Newest first: seq in (since, before), t ≥ from, the key's; at most cap, `more` if another matches past them. */
    void page_(double from, unsigned long long since, unsigned long long before, const std::string& key, size_t cap, std::vector<LogMsg>& out, bool& more) {
        more = false;
        const unsigned long long hi = before ? before : ~0ull;
        auto fits = [&](const LogMsg& m) { return m.seq < hi && m.seq > since && m.t >= from && logMsgHasKey(m, key); };
        // RAM first (the newest)
        bool done = false;
        for (auto it = ram_.rbegin(); it != ram_.rend(); ++it) {
            if (it->seq <= since || it->t < from - 60) { done = true; break; }   // the cursor, or well past the window
            if (!fits(*it)) continue;
            if (out.size() >= cap) { more = true; return; }
            out.push_back(*it);
        }
        if (done || !diskOk_) return;
        const unsigned long long diskHi = ram_.empty() ? hi : std::min(hi, ram_.front().seq);   // only what RAM did not hold
        const uint32_t kh = key.empty() ? 0 : logHash(key);
        for (size_t i = files_.size(); i-- > 0;) {
            const File& f = files_[i];
            if (!f.count || f.first >= diskHi) continue;
            if (f.last <= since || f.tLast < from - 60) return;
            if (!key.empty() && !f.keyCount(kh)) continue;
            // this file's lines below diskHi, newest first: read forward from a mark, keep the newest `want` (bounded)
            const size_t want = cap + 1 - std::min(cap + 1, out.size());
            uint64_t a = 0;
            if (key.empty()) {
                const unsigned long long top = std::min<unsigned long long>(diskHi, f.last + 1);
                const unsigned long long startSeq = top > want + kMarkEvery ? top - want - kMarkEvery : 0;
                a = offsetAtOrBefore_(f, std::max(startSeq, since + 1));
            }
            std::deque<LogMsg> tail;
            readRange_(f, a, f.bytes, [&](LogMsg&& m) {
                if (m.seq >= diskHi) return false;
                if (!fits(m)) return true;
                tail.push_back(std::move(m)); if (tail.size() > want) tail.pop_front();
                return true;
            });
            for (auto it = tail.rbegin(); it != tail.rend(); ++it) {
                if (out.size() >= cap) { more = true; return; }
                out.push_back(std::move(*it));
            }
            if (out.size() >= cap) {
                // the page is full with no extra seen: is anything older still inside the window (this file's unread head,
                // an older file)?
                if (a > 0) { for (const auto& mk : f.marks) if (mk.off < a && mk.seq > since && (double)f.hour * 3600 + mk.dt >= from) { more = true; return; } }
                for (size_t j = i; j-- > 0;) { const File& g = files_[j]; if (g.count && g.last > since && g.tLast >= from && (key.empty() || g.keyCount(kh))) { more = true; break; } }
                return;
            }
        }
    }
    /** How many messages match the window and the key, in RAM and on disk: whole hours from the index, the hour the
     *  window's edge falls in counted line by line (cached a minute — a poll every 5 s never re-reads it). */
    struct EdgeCache { std::string name, key; int64_t fromMin = -1; uint64_t bytes = 0; unsigned long long n = 0; };
    EdgeCache edge_;
    unsigned long long total_(double from, const std::string& key) {
        const int64_t fromMin = (int64_t)std::floor(from / 60);
        from = (double)fromMin * 60;
        if (!diskOk_) {
            unsigned long long n = 0;
            for (auto it = ram_.rbegin(); it != ram_.rend(); ++it) { if (it->t < from - 60) break; if (it->t >= from && logMsgHasKey(*it, key)) ++n; }
            return n;
        }
        unsigned long long n = 0;
        const uint32_t kh = key.empty() ? 0 : logHash(key);
        const unsigned long long diskTop = files_.empty() ? 0 : files_.back().last;
        for (auto it = ram_.rbegin(); it != ram_.rend() && it->seq > diskTop; ++it) if (it->t >= from && logMsgHasKey(*it, key)) ++n;   // a failed write's
        for (size_t i = files_.size(); i-- > 0;) {
            const File& f = files_[i];
            if (!f.count) continue;
            if (f.tLast < from - 60) break;
            const uint32_t c = key.empty() ? (uint32_t)f.count : f.keyCount(kh);
            if (!c) continue;
            if (f.tFirst >= from + 60) { n += c; continue; }   // wholly inside (a minute's margin for the radios' interleave)
            if (edge_.name == f.name && edge_.key == key && edge_.fromMin == fromMin && edge_.bytes == f.bytes) { n += edge_.n; continue; }
            uint64_t a = 0;
            if (key.empty()) for (const auto& mk : f.marks) { if ((double)f.hour * 3600 + mk.dt < from - 60) a = mk.off; else break; }
            unsigned long long e = 0;
            readRange_(f, a, f.bytes, [&](LogMsg&& m) { if (m.t >= from && logMsgHasKey(m, key)) ++e; return true; }, false);
            edge_ = EdgeCache{ f.name, key, fromMin, f.bytes, e };
            n += e;
        }
        return n;
    }


    void startThread_() {
        if (!o_.thread) return;
        std::lock_guard<std::mutex> lk(tm_);
        if (started_ || quit_) return;
        started_ = true;
        th_ = std::thread([this] {
            std::unique_lock<std::mutex> lk(tm_);
            while (!quit_) {
                tcv_.wait_for(lk, std::chrono::seconds(1));
                if (quit_) break;
                lk.unlock();
                const double now = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
                bool due;
                { std::lock_guard<std::mutex> pl(pm_); due = !pend_.empty() && (pendBytes_ >= kFlushBytes || now - pendSince_ >= kFlushAgeS); }
                if (due) flush(now);
                lk.lock();
            }
        });
    }

    Opts o_;
    std::mutex m_;                       ///< RAM, the index, the files (disk reads of the index happen under it)
    std::string dir_;
    bool loaded_ = false, diskOk_ = false;
    std::deque<LogMsg> ram_;
    std::vector<File> files_;
    unsigned long long seq_ = 0;
    double lastTrim_ = 0;
    uint64_t flushes_ = 0, writeFails_ = 0, trimmedForSpace_ = 0;
    std::mutex pm_;                      ///< pending only — the decoders' side never waits on the disk
    std::deque<LogMsg> pend_;
    size_t pendBytes_ = 0; double pendSince_ = 0; uint64_t lostPending_ = 0;
    std::mutex tm_; std::condition_variable tcv_; std::thread th_; bool started_ = false, quit_ = false;
};

} // namespace vibeavi
