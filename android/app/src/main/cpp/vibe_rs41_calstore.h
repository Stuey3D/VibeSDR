// vibe_rs41_calstore.h — ★★★ b101 THE RS41 CALIBRATION FRAGMENTS SURVIVE A RESTART (Stuart 12-02: after an update he has to
// "watch them all come back").
//
// ★★★ WHY: an RS41 sends its 51 calibration subframes one a frame, and the PTU (temperature, humidity, pressure) needs ALL
//     51 (vibe_rs41.h Calibration — never a guessed PTU). On weak reception (the Pi 500's loop: a frame every few minutes)
//     a sonde sits at "calibration 17 of 51" for an hour — and a restart threw that hour away. Same spirit as the mesh
//     node lists (never wiped by a restart).
//
// ── What is kept ─────────────────────────────────────────────────────────────────────────────────────────────────
//   Per RS41 SERIAL: the 816-byte block, the mask of the subframes received, when first and last heard. Nothing else (the
//   sonde's position, track and PTU are the live table's, and the gallery's day card keeps the positions).
//   ★★★ NEVER MIXED: a fragment is stored only from a frame the receiver PROVED — Reed–Solomon corrected, the status
//       block's CRC good, a plausible serial (vibe_rs41_rx.h finish_ / vibe_rs41.h parse) — under that frame's own serial.
//       The key is the serial alone (RS41 serials are unique); a set completes only from that serial's own fragments.
//   ★ The block's subframe 50 (0x320, the burst-kill COUNTDOWN) is run-time, not calibration: a restored copy is never shown
//     as the countdown (Calibration::live) until the sonde sends it again.
//
// ── Where, and how often (★★★ SD-card wear — Stuart 12-02) ────────────────────────────────────────────────────────
//   ONE file per server: <gallery>/.sondes-cal.dat — every radio process of the machine reads and writes the same one,
//   under an exclusive flock on <gallery>/.sondes-cal.lock, read-merge-write (two radios hearing one sonde pool their
//   fragments). Written atomically (temp + fsync + rename + directory fsync — vibedabscan::writeAtomic).
//   • Never a write per frame: the table is in RAM; the file is written only when a NEW fragment arrived (dirty), at most
//     once a minute (kMinGapS), plus at once when a set COMPLETES, plus on the service's stop (SONDES off, a clean
//     shutdown — an update) so a restart loses nothing.
//   • A sonde whose set is already whole writes nothing more (its fragments repeat; nothing new).
//   • Bounded: serials unheard for kKeepS (3 days) are dropped; at most kMaxSerials (the oldest go). 848 B a serial.
//
// ── The file (little-endian) ─────────────────────────────────────────────────────────────────────────────────────
//   "RSC1" · u32 count · count × { char serial[8] · u64 have · f64 first · f64 last · u8 block[816] }
#pragma once
#include "vibe_rs41.h"
#include "vibe_dab_scan_store.h"   // vibedabscan::writeAtomic — temp + fsync + rename + directory sync

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace vibers41 {

class CalStore {
public:
    static constexpr uint32_t kMagic = 0x31435352;      // "RSC1"
    static constexpr double kKeepS = 3 * 86400.0;       ///< a serial unheard this long is dropped
    static constexpr double kMinGapS = 60.0;            ///< at most one write a minute (a completed set goes at once)
    static constexpr size_t kMaxSerials = 512;          ///< ≈ 430 KB at most; a busy launch-site day is a dozen
    static constexpr size_t kRec = 8 + 8 + 8 + 8 + kCalLen;

    struct Entry { uint64_t have = 0; double first = 0, last = 0; uint8_t bytes[kCalLen] = {0}; };

    /** The file ('' = RAM only: fragments still survive the SONDES mode going off and on, and a row's eviction). Reads it
     *  at once and merges it into what RAM holds. */
    void setPath(const std::string& path, double now) {
        std::lock_guard<std::mutex> lk(m_);
        path_ = path;
        if (path_.empty()) return;
        LockFile l(path_ + ".lock");
        std::map<std::string, Entry> disk;
        readFile_(disk);
        mergeIn_(disk, now);
    }
    std::string path() { std::lock_guard<std::mutex> lk(m_); return path_; }

    /** Copy what is stored for `serial` into `cal` (the subframes `cal` lacks). @return the subframes it gained. */
    int seed(const std::string& serial, Calibration& cal) {
        std::lock_guard<std::mutex> lk(m_);
        auto it = map_.find(serial);
        if (it == map_.end()) return 0;
        int n = 0;
        for (int i = 0; i < kCalSubframes; ++i)
            if ((it->second.have >> i & 1) && !(cal.have >> i & 1)) { std::memcpy(cal.bytes + 16 * i, it->second.bytes + 16 * i, 16); cal.have |= 1ull << i; ++n; }
        return n;
    }

    /** A proven frame of `serial` carried subframe `idx` (its 16 bytes `b`). Marks the store dirty only when the subframe is
     *  new for this serial (the bytes of a subframe already held are refreshed in RAM — subframe 50 changes — not written). */
    void note(const std::string& serial, int idx, const uint8_t* b, double now) {
        if (idx < 0 || idx >= kCalSubframes || !serialPlausible(serial)) return;
        std::lock_guard<std::mutex> lk(m_);
        auto it = map_.find(serial);
        if (it == map_.end()) {
            if (map_.size() >= kMaxSerials) dropOldest_();
            it = map_.emplace(serial, Entry()).first;
            it->second.first = now;
        }
        Entry& e = it->second;
        e.last = std::max(e.last, now);
        std::memcpy(e.bytes + 16 * idx, b, 16);
        if (e.have >> idx & 1) return;
        e.have |= 1ull << idx;
        dirty_ = true;
        if (__builtin_popcountll(e.have) == kCalSubframes) completed_ = true;
    }

    /** From the service's thread, often: writes when dirty and a minute has passed since the last write, or at once when a
     *  set completed. @return whether it wrote. */
    bool flushIfDue(double now) {
        {
            std::lock_guard<std::mutex> lk(m_);
            if (!dirty_ || path_.empty()) return false;
            if (!completed_ && now - lastWrite_ < kMinGapS) return false;
        }
        return flush(now);
    }
    /** Write now if anything new (the service's stop, a clean shutdown). */
    bool flush(double now) {
        std::lock_guard<std::mutex> lk(m_);
        if (!dirty_ || path_.empty()) return false;
        LockFile l(path_ + ".lock");
        std::map<std::string, Entry> disk;
        readFile_(disk);
        mergeIn_(disk, now);   // ★ another radio's fragments of the same sondes (and its other sondes) are kept
        std::string out;
        out.reserve(8 + map_.size() * kRec);
        auto put = [&](const void* p, size_t n) { out.append(static_cast<const char*>(p), n); };
        const uint32_t magic = kMagic, n = uint32_t(map_.size());
        put(&magic, 4); put(&n, 4);
        for (const auto& kv : map_) {
            char s[8] = {0}; std::memcpy(s, kv.first.data(), std::min<size_t>(8, kv.first.size()));
            put(s, 8); put(&kv.second.have, 8); put(&kv.second.first, 8); put(&kv.second.last, 8); put(kv.second.bytes, kCalLen);
        }
        const bool ok = vibedabscan::writeAtomic(path_, out);
        lastWrite_ = now;
        if (ok) { dirty_ = false; completed_ = false; ++writes_; bytes_ += out.size(); }
        return ok;
    }
    size_t size() { std::lock_guard<std::mutex> lk(m_); return map_.size(); }
    int count(const std::string& serial) { std::lock_guard<std::mutex> lk(m_); auto it = map_.find(serial); return it == map_.end() ? 0 : __builtin_popcountll(it->second.have); }
    uint64_t writes() { std::lock_guard<std::mutex> lk(m_); return writes_; }
    uint64_t bytesWritten() { std::lock_guard<std::mutex> lk(m_); return bytes_; }
    bool dirty() { std::lock_guard<std::mutex> lk(m_); return dirty_; }

private:
    struct LockFile {
        int fd = -1;
        explicit LockFile(const std::string& p) {
            fd = ::open(p.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
            if (fd >= 0) while (::flock(fd, LOCK_EX) != 0 && errno == EINTR) {}
        }
        ~LockFile() { if (fd >= 0) { ::flock(fd, LOCK_UN); ::close(fd); } }
    };
    /** The file's entries (a bad or short file reads as nothing more than its whole records — never a partial one). */
    void readFile_(std::map<std::string, Entry>& out) {
        FILE* f = std::fopen(path_.c_str(), "rb");
        if (!f) return;
        uint32_t magic = 0, n = 0;
        if (std::fread(&magic, 4, 1, f) == 1 && magic == kMagic && std::fread(&n, 4, 1, f) == 1) {
            for (uint32_t i = 0; i < n && i < 4 * kMaxSerials; ++i) {
                char s[8]; Entry e;
                if (std::fread(s, 8, 1, f) != 1 || std::fread(&e.have, 8, 1, f) != 1 || std::fread(&e.first, 8, 1, f) != 1
                    || std::fread(&e.last, 8, 1, f) != 1 || std::fread(e.bytes, kCalLen, 1, f) != 1) break;
                const std::string serial(s, 8);
                if (!serialPlausible(serial)) continue;            // ★ never a row of rubbish
                e.have &= (1ull << kCalSubframes) - 1;
                out[serial] = e;
            }
        }
        std::fclose(f);
    }
    /** Union per serial: subframes RAM lacks come from `disk`; RAM's own bytes win where both have one. Expired dropped. */
    void mergeIn_(const std::map<std::string, Entry>& disk, double now) {
        for (const auto& kv : disk) {
            if (now - kv.second.last > kKeepS) continue;
            auto it = map_.find(kv.first);
            if (it == map_.end()) {
                if (map_.size() >= kMaxSerials) dropOldest_();
                map_[kv.first] = kv.second;
                continue;
            }
            Entry& e = it->second;
            for (int i = 0; i < kCalSubframes; ++i)
                if ((kv.second.have >> i & 1) && !(e.have >> i & 1)) { std::memcpy(e.bytes + 16 * i, kv.second.bytes + 16 * i, 16); e.have |= 1ull << i; }
            e.first = e.first > 0 ? std::min(e.first, kv.second.first) : kv.second.first;
            e.last = std::max(e.last, kv.second.last);
        }
        for (auto it = map_.begin(); it != map_.end();) { if (now - it->second.last > kKeepS) { it = map_.erase(it); dirty_ = true; } else ++it; }
    }
    void dropOldest_() {
        auto old = map_.begin();
        for (auto it = map_.begin(); it != map_.end(); ++it) if (it->second.last < old->second.last) old = it;
        if (old != map_.end()) map_.erase(old);
    }
    std::mutex m_;
    std::string path_;
    std::map<std::string, Entry> map_;
    bool dirty_ = false, completed_ = false;
    double lastWrite_ = -1e18;
    uint64_t writes_ = 0, bytes_ = 0;
};

}  // namespace vibers41
