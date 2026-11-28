// vibe_constellation.h — V12 beta98 THE CONSTELLATION + DECODER-HEALTH VIEW for the PSK satellite decoders (Stuart,
// 2026-11-28: METEOR LRPT, FUNcube BPSK, ORBCOMM SDPSK). Our own code.
//
// ★★★ WHAT IT IS. A decimated copy of a demodulator's symbol points AFTER timing (and carrier) recovery — the points the
//     decoder decides on — plus the decoder's health (SNR now / peak / average, the carrier offset, which stage holds lock,
//     the Viterbi's channel bit-error rate, Reed–Solomon per block, frames good / failed). Four clusters for QPSK / OQPSK,
//     two for BPSK (and for ORBCOMM's differential symbol steps): a person sees at once whether the satellite was heard but
//     never locked (a ring / a smear), locked but too weak (fat clusters touching), or clean (tight dots).
//
// ★★★ ZERO COST UNLESS SOMEONE LOOKS (the 256 MB / Pi 2 rule, docs/v12/CONSTELLATION.md):
//   · nothing is copied while no client has the view open — Tap::push is one relaxed atomic load and a return;
//   · while one is open, ONE point in `decim` is written to a fixed 512-point ring (1 KB) — never an allocation;
//   · the decode thread NEVER WAITS: the ring is guarded by a try-lock; if a reader holds it the point is dropped (counted).
//     A reader holds it only for a 1 KB copy. Network > Audio > Spectrum > Decoders — and this is below the decoder.
//   · the frame (~0.6–1.3 KB) is built 4× a second on the decode thread from the ring and sent ONLY to the sockets that
//     asked ({"type":"constellation","on":true}) — never broadcast, never replayed, never in the gallery tap.
//
// ★★ THE FRAME (binary, on the decoder socket):
//     0  u8   kOp (0xC5)          4  u16 BE  n points
//     1  u8   kVersion (1)        6  u16 BE  JSON length
//     2  u8   clusters (2 | 4)    8  n × (i8 I, i8 Q)  — newest last
//     3  u8   scale: int8 units per nominal symbol amplitude (a clean point sits at ±scale)
//     8+2n    the health, JSON (UTF-8) — see Health::json
//   A client that never subscribed never receives one (so an older client never sees the opcode).
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace vibe {
namespace constel {

constexpr uint8_t kOp = 0xC5;
constexpr uint8_t kVersion = 1;
constexpr int kMaxPoints = 512;          ///< the ring, and the most a subscriber may ask for
constexpr int kMinPoints = 64;
constexpr int kDefaultPoints = 256;      ///< what a client asks for unless it says (4 frames a second: ≈ 3 KB/s)
constexpr double kFrameSec = 0.25;       ///< 4 frames a second while subscribed
constexpr int kHistSec = 60;             ///< the sparkline: the last minute's per-second SNR, once a second

inline int clampPoints(int n) { return n <= 0 ? 0 : std::max(kMinPoints, std::min(kMaxPoints, n)); }

/** The point ring. ONE producer (the decode thread: push / pushRaw / configure / arm), any number of readers (snapshot). */
class Tap {
public:
    /** `symbolRate`: decided symbols a second; `points`: how many fresh points a kFrameSec frame should hold; `scale`:
     *  int8 units per nominal amplitude for push(float). Decimation = one point in max(1, rate × kFrameSec / points). */
    void configure(double symbolRate, int points, float scale = 48.f) {
        const int p = clampPoints(points > 0 ? points : kDefaultPoints);
        const double per = symbolRate * kFrameSec;
        decim_ = std::max<uint32_t>(1, uint32_t(per / p));
        scale_ = scale > 1.f && scale < 127.f ? scale : 48.f;
        skip_ = 0;
    }
    bool armed() const { return armed_.load(std::memory_order_relaxed); }
    void arm(bool on) { armed_.store(on, std::memory_order_relaxed); }
    uint32_t decim() const { return decim_; }
    uint8_t scale() const { return uint8_t(std::lround(scale_)); }
    /** One decided point, nominal amplitude 1. Hot: a relaxed load and a return when nobody looks. */
    inline void push(float i, float q) {
        if (!armed_.load(std::memory_order_relaxed)) return;
        if (++skip_ < decim_) return;
        skip_ = 0;
        put(q8(i * scale_), q8(q * scale_));
    }
    /** One point already in int8 units (LRPT's soft pairs: ±45 nominal — configure with scale 45). */
    inline void pushRaw(int8_t i, int8_t q) {
        if (!armed_.load(std::memory_order_relaxed)) return;
        if (++skip_ < decim_) return;
        skip_ = 0;
        put(i, q);
    }
    /** Interleaved int8 pairs (I, Q, I, Q …) — one call per demodulator block. */
    inline void pushPairs(const int8_t* s, size_t nValues) {
        if (!armed_.load(std::memory_order_relaxed)) return;
        for (size_t k = 0; k + 1 < nValues; k += 2) {
            if (++skip_ < decim_) continue;
            skip_ = 0;
            put(s[k], s[k + 1]);
        }
    }
    /** Points written since the start (a reader's "has the ring refilled since I armed it?"). */
    uint64_t total() const { return total_.load(std::memory_order_acquire); }
    /** Points dropped because a reader held the ring (tests: the writer never waited). */
    uint64_t dropped() const { return dropped_.load(std::memory_order_relaxed); }
    /** The newest ≤ `maxPts` points, oldest first, into `out` (2 bytes a point). A reader may spin briefly for the
     *  writer (which holds the lock for one store); it gives up after a bounded number of tries and returns 0. */
    int snapshot(int8_t* out, int maxPts) const {
        for (int tries = 0; lock_.test_and_set(std::memory_order_acquire); ++tries) if (tries > 4096) return 0;
        const int n = std::min<int>(std::min(maxPts, kMaxPoints), int(count_));
        int start = int(pos_) - n; if (start < 0) start += kMaxPoints;
        for (int k = 0; k < n; k++) { const int s = (start + k) % kMaxPoints; out[2 * k] = ring_[2 * s]; out[2 * k + 1] = ring_[2 * s + 1]; }
        lock_.clear(std::memory_order_release);
        return n;
    }
    /** Forget the points (a new receiver: the old one's clusters are not this one's). Producer thread. */
    void clear() {
        for (int tries = 0; lock_.test_and_set(std::memory_order_acquire); ++tries) if (tries > 4096) return;
        count_ = 0; pos_ = 0;
        lock_.clear(std::memory_order_release);
    }

private:
    static int8_t q8(float v) {
        if (!(v == v)) return 0;
        const float r = v > 127.f ? 127.f : v < -127.f ? -127.f : v;
        return int8_t(std::lrint(r));
    }
    inline void put(int8_t i, int8_t q) {
        if (lock_.test_and_set(std::memory_order_acquire)) { dropped_.fetch_add(1, std::memory_order_relaxed); return; }   // ★ never wait
        ring_[2 * pos_] = i; ring_[2 * pos_ + 1] = q;
        pos_ = (pos_ + 1) % kMaxPoints;
        if (count_ < uint32_t(kMaxPoints)) count_++;
        lock_.clear(std::memory_order_release);
        total_.fetch_add(1, std::memory_order_release);
    }
    std::atomic<bool> armed_{false};
    mutable std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
    int8_t ring_[2 * kMaxPoints] = {};
    uint32_t pos_ = 0, count_ = 0;
    uint32_t decim_ = 1, skip_ = 0;
    float scale_ = 48.f;
    std::atomic<uint64_t> total_{0}, dropped_{0};
};

// ── The health ────────────────────────────────────────────────────────────────────────────────────────────────────
/** A stage's light: 0 off (nothing), 1 trying (amber — part of the way), 2 locked (green). −1 = the decoder has no such
 *  stage (FUNcube has no frame-sync search apart from its sync vector, ORBCOMM no Viterbi): the client draws no light. */
struct Health {
    const char* dec = "";            ///< "lrpt" | "fctlm" | "orbcomm"
    std::string mod;                 ///< "QPSK" | "OQPSK" | "BPSK" | "SDPSK"
    double symbolRate = 0;
    double snrDb = NAN, snrPeakDb = NAN, snrAvgDb = NAN, needDb = NAN;   ///< NaN = not measured
    double offsetHz = NAN;           ///< carrier offset from where the receiver was told to look
    double lockMetric = NAN;         ///< 0–1, the demodulator's own (LRPT)
    int demod = 0, vit = -1, sync = 0, rs = -1;
    /** The four lights' names as the decoder calls its stages (the client draws what it is told — no decoder knowledge). */
    std::string names = "DEMOD,VITERBI,SYNC,RS";
    double ber = NAN;                ///< the Viterbi's channel bit-error rate over the last second (re-encoded vs hard decisions)
    int vitMetric = -1;              ///< the Viterbi's path metric per step ×100 (LRPT's lastVit; lower is cleaner)
    int rsBlocks = 0;                ///< Reed–Solomon blocks a frame (LRPT 4 interleaved, FUNcube 2)
    uint64_t rsOk[4] = {0, 0, 0, 0}, rsFail[4] = {0, 0, 0, 0};
    uint64_t frames = 0, failed = 0;
    int carriers = -1;               ///< ORBCOMM: carriers being demodulated (−1 = not a multi-carrier decoder)
    std::string carrierName;         ///< ORBCOMM: which carrier the points are from ("137.4600 MHz")
    std::vector<float> hist;         ///< the sparkline (per-second SNR, oldest first) — sent once a second, else empty

    std::string json() const {
        std::string j = "{\"dec\":\"" + std::string(dec) + "\",\"mod\":\"" + mod + "\"";
        char b[160];
        auto num = [&](const char* k, double v, const char* f) {
            if (!std::isfinite(v)) return;
            std::snprintf(b, sizeof b, f, v); j += std::string(",\"") + k + "\":" + b;
        };
        num("sym", symbolRate, "%.0f");
        num("snr", snrDb, "%.1f"); num("snrPk", snrPeakDb, "%.1f"); num("snrAvg", snrAvgDb, "%.1f"); num("need", needDb, "%.1f");
        num("off", offsetHz, "%.0f"); num("lock", lockMetric, "%.2f"); num("ber", ber, "%.4f");
        std::snprintf(b, sizeof b, ",\"lk\":[%d,%d,%d,%d]", demod, vit, sync, rs); j += b;
        j += ",\"lkn\":\"" + names + "\"";
        if (vitMetric >= 0) { std::snprintf(b, sizeof b, ",\"vm\":%d", vitMetric); j += b; }
        if (rsBlocks > 0) {
            j += ",\"rsb\":[";
            for (int k = 0; k < rsBlocks && k < 4; k++) {
                std::snprintf(b, sizeof b, "%s[%llu,%llu]", k ? "," : "", (unsigned long long)rsOk[k], (unsigned long long)rsFail[k]); j += b;
            }
            j += "]";
        }
        std::snprintf(b, sizeof b, ",\"fr\":%llu,\"bad\":%llu", (unsigned long long)frames, (unsigned long long)failed); j += b;
        if (carriers >= 0) { std::snprintf(b, sizeof b, ",\"carriers\":%d", carriers); j += b; }
        if (!carrierName.empty()) j += ",\"cn\":\"" + carrierName + "\"";
        if (!hist.empty()) {
            j += ",\"hist\":[";
            for (size_t k = 0; k < hist.size(); k++) {
                if (std::isfinite(hist[k])) std::snprintf(b, sizeof b, "%s%.1f", k ? "," : "", double(hist[k]));
                else std::snprintf(b, sizeof b, "%snull", k ? "," : "");
                j += b;
            }
            j += "]";
        }
        return j + "}";
    }
};

/** The binary frame (see the file head). */
inline std::vector<uint8_t> frame(const int8_t* pts, int n, int clusters, uint8_t scale, const std::string& healthJson) {
    std::vector<uint8_t> f;
    const size_t jl = std::min<size_t>(healthJson.size(), 65535);
    n = std::max(0, std::min(n, kMaxPoints));
    f.reserve(8 + size_t(n) * 2 + jl);
    f.push_back(kOp); f.push_back(kVersion); f.push_back(uint8_t(clusters)); f.push_back(scale);
    f.push_back(uint8_t(n >> 8)); f.push_back(uint8_t(n));
    f.push_back(uint8_t(jl >> 8)); f.push_back(uint8_t(jl));
    f.insert(f.end(), reinterpret_cast<const uint8_t*>(pts), reinterpret_cast<const uint8_t*>(pts) + size_t(n) * 2);
    f.insert(f.end(), healthJson.begin(), healthJson.begin() + long(jl));
    return f;
}

// ── Cluster statistics (tests, and the pass snapshot's caption) ──────────────────────────────────────────────────────
/** How the points sit against the modulation's ideal: every point folded onto the first cluster (QPSK: |I|, |Q|; BPSK:
 *  |I|, Q·sign(I)), its centroid and the spread round it. evmDb = 10·log10(|centroid|² / spread) — a clean QPSK at Es/N0
 *  10 dB reads ≈ 10, a ring (heard, not locked) or noise reads ≈ 0–3. `balance`: the smallest cluster's share × M (1 =
 *  the clusters equally full; ≈ 0 = one or more empty — a BPSK signal on a QPSK view, or a carrier spinning slowly). */
struct ClusterStats { double cI = 0, cQ = 0, spread = 0, evmDb = 0, balance = 0; int n = 0; };
inline ClusterStats clusterStats(const int8_t* pts, int n, int clusters) {
    ClusterStats s; s.n = n;
    if (n <= 0) return s;
    double sx = 0, sy = 0;
    int q[4] = {0, 0, 0, 0};
    for (int k = 0; k < n; k++) {
        const double i = pts[2 * k], v = pts[2 * k + 1];
        if (clusters == 4) { sx += std::fabs(i); sy += std::fabs(v); q[(i >= 0 ? 0 : 1) + (v >= 0 ? 0 : 2)]++; }
        else { sx += std::fabs(i); sy += i >= 0 ? v : -v; q[i >= 0 ? 0 : 1]++; }
    }
    s.cI = sx / n; s.cQ = sy / n;
    double e = 0;
    for (int k = 0; k < n; k++) {
        const double i = pts[2 * k], v = pts[2 * k + 1];
        const double fi = std::fabs(i), fq = clusters == 4 ? std::fabs(v) : (i >= 0 ? v : -v);
        e += (fi - s.cI) * (fi - s.cI) + (fq - s.cQ) * (fq - s.cQ);
    }
    s.spread = e / n;
    const double c2 = s.cI * s.cI + s.cQ * s.cQ;
    s.evmDb = 10 * std::log10(std::max(1e-9, c2) / std::max(1e-9, s.spread));
    const int m = clusters == 4 ? 4 : 2;
    int mn = n; for (int k = 0; k < m; k++) mn = std::min(mn, q[k]);
    s.balance = double(mn) * m / n;
    return s;
}

// ── base64 (the pass snapshot's points inside its JSON) ─────────────────────────────────────────────────────────────
inline std::string base64(const uint8_t* d, size_t n) {
    static const char* A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o; o.reserve((n + 2) / 3 * 4);
    for (size_t i = 0; i < n; i += 3) {
        const uint32_t v = uint32_t(d[i]) << 16 | (i + 1 < n ? uint32_t(d[i + 1]) << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
        o += A[(v >> 18) & 63]; o += A[(v >> 12) & 63];
        o += i + 1 < n ? A[(v >> 6) & 63] : '='; o += i + 2 < n ? A[v & 63] : '=';
    }
    return o;
}

// ── The per-run emitter: when to build a frame, and the sparkline ───────────────────────────────────────────────────
/** Held by each decoder's Run (decode thread only). The host says how many points its subscribers want (0 = nobody: the
 *  tap is disarmed and nothing at all happens); every kFrameSec of the run's own clock a frame is built and handed out. */
class Emitter {
public:
    Tap tap;
    /** Each IQ / audio block: `points` the subscribers' ask (0 = none), the run's clock. True = build a frame now. */
    bool due(int points, double clockSec, double symbolRate, float scale, bool keepArmed = false) {
        const int p = clampPoints(points);
        if (p != points_ || std::fabs(symbolRate - rate_) > 0.5 || scale != scale_) {
            points_ = p; rate_ = symbolRate; scale_ = scale;
            tap.configure(symbolRate > 0 ? symbolRate : 1000, p > 0 ? p : kDefaultPoints, scale);
        }
        tap.arm(p > 0 || keepArmed);
        if (p <= 0) { last_ = -1; return false; }
        if (last_ >= 0 && clockSec - last_ < kFrameSec && clockSec >= last_) return false;
        last_ = clockSec;
        return true;
    }
    int points() const { return points_; }
    /** The sparkline: one SNR a second (NaN = none heard). */
    void second(double snrDb) {
        hist_.push_back(std::isfinite(snrDb) ? float(snrDb) : NAN);
        if (hist_.size() > size_t(kHistSec)) hist_.erase(hist_.begin());
        histDue_ = true;
    }
    /** The sparkline to send with this frame — once a second (after second()), else nothing. */
    std::vector<float> takeHist() { if (!histDue_) return {}; histDue_ = false; return hist_; }
    /** Build the frame from the tap's newest points. */
    std::vector<uint8_t> build(int clusters, const Health& h) {
        int8_t pts[2 * kMaxPoints];
        const int n = tap.snapshot(pts, points_ > 0 ? points_ : kDefaultPoints);
        return frame(pts, n, clusters, tap.scale(), h.json());
    }
private:
    int points_ = -1;
    double rate_ = 0, last_ = -1;
    float scale_ = 0;
    std::vector<float> hist_;
    bool histDue_ = false;
};

// ── ★★ The pass record: the health timeline + two constellation snapshots (docs/v12/CONSTELLATION.md §Pass) ────────
/** For a pass the decoder runs unattended (or anyone's), what it heard each second and what the points looked like —
 *  filed beside the pass's pictures (or alone, for a pass that decoded nothing) so a failed pass shows WHY: heard but
 *  never locked (a ring), locked but too weak (fat clusters), a gain step, a fade.
 *  Bounded: ≤ kMaxSecs seconds (3 bytes each) and ≤ kMaxSnaps snapshots held (thinned evenly when full), two filed. */
class PassRecord {
public:
    static constexpr int kMaxSecs = 1800;     ///< 30 min — longer than any LEO pass
    static constexpr int kMaxSnaps = 24;      ///< held during the pass (1 KB each); the peak + the middle are filed
    static constexpr int kSnapPoints = 512;
    double snapEverySec = 20;                 ///< doubles each time the held snapshots are thinned (a long pass)

    struct Sec { int8_t snr2 = -128; uint8_t flags = 0; uint8_t frames = 0; };   // snr ×2 dB (−128 none); flags: lights
    struct Snap { double t = 0; float snrDb = NAN; int n = 0; int8_t pts[2 * kSnapPoints] = {}; };

    void reset(double unixStart) { secs_.clear(); snaps_.clear(); t0_ = unixStart; lastSnap_ = -1e9; capturing_ = false; snapEverySec = 20; }
    bool empty() const { return secs_.empty(); }
    /** The pass's first second is here: its start (UTC) — a record is reset at the last pass's summary, long before. */
    void setStart(double unixStart) { t0_ = unixStart; }
    int seconds() const { return int(secs_.size()); }
    double startUnix() const { return t0_; }
    /** One second: the SNR (dB, NaN none), the stage lights (bit 0 demod, 1 Viterbi, 2 sync, 3 RS — each "locked"), the
     *  good frames in it. */
    void second(double snrDb, unsigned lights, unsigned frames) {
        if (int(secs_.size()) >= kMaxSecs) return;
        Sec s;
        if (std::isfinite(snrDb)) s.snr2 = int8_t(std::max(-127.0, std::min(127.0, std::round(snrDb * 2))));
        s.flags = uint8_t(lights & 0x0F); s.frames = uint8_t(std::min(255u, frames));
        secs_.push_back(s);
    }
    /** Should the tap be armed for a snapshot now (the run's clock)? Arms once every snapEverySec. */
    bool wantSnap(double clockSec) {
        if (capturing_) return true;
        if (clockSec - lastSnap_ < snapEverySec) return false;
        capturing_ = true; capStart_ = clockSec; return true;
    }
    bool capturing() const { return capturing_; }
    /** ★ The signal has reached a new best: take a snapshot now (not within kMinGapSec of the last) — the periodic ones
     *  alone can miss a short strong stretch. True = a capture has begun. */
    static constexpr double kMinGapSec = 3.0;
    bool forceSnap(double clockSec) {
        if (capturing_ || clockSec - lastSnap_ < kMinGapSec) return false;
        capturing_ = true; capStart_ = clockSec; return true;
    }
    /** The snapshot is in (the tap has `kSnapPoints` fresh points since wantSnap armed it): keep it. */
    void takeSnap(const Tap& tap, double clockSec, double snrDb, uint64_t totalAtArm) {
        if (!capturing_) return;
        if (tap.total() - totalAtArm < uint64_t(kSnapPoints) && clockSec - capStart_ < 3.0) return;   // not refilled yet
        capturing_ = false; lastSnap_ = clockSec;
        Snap s; s.t = double(secs_.size()); s.snrDb = float(snrDb);
        s.n = tap.snapshot(s.pts, kSnapPoints);
        if (s.n <= 0) return;
        if (int(snaps_.size()) >= kMaxSnaps) {   // thin evenly: every other one goes (never the best), and they come half as often
            size_t best = 0;
            for (size_t k = 1; k < snaps_.size(); k++) if (std::isfinite(snaps_[k].snrDb) && (!std::isfinite(snaps_[best].snrDb) || snaps_[k].snrDb > snaps_[best].snrDb)) best = k;
            std::vector<Snap> keep;
            for (size_t k = 0; k < snaps_.size(); k++) if (k % 2 == 0 || k == best) keep.push_back(snaps_[k]);
            snaps_.swap(keep); snapEverySec *= 2;
        }
        snaps_.push_back(s);
    }
    size_t snapCount() const { return snaps_.size(); }
    /** The pass as JSON (a few KB): {"v":1,"dec","mod","clusters","scale","t0","secs","snr":"<b64 int8 ×2 dB>",
     *  "fl":"<b64 flags>","fr":"<b64 frames>","snaps":[{"why":"peak"|"mid","t","snr","n","pts":"<b64>"}…],"verdict","need"}. */
    std::string json(const char* dec, const std::string& mod, int clusters, uint8_t scale, double needDb, const std::string& verdict) const {
        std::vector<uint8_t> a(secs_.size()), f(secs_.size()), r(secs_.size());
        for (size_t k = 0; k < secs_.size(); k++) { a[k] = uint8_t(secs_[k].snr2); f[k] = secs_[k].flags; r[k] = secs_[k].frames; }
        char b[200];
        std::snprintf(b, sizeof b, "{\"v\":1,\"dec\":\"%s\",\"mod\":\"%s\",\"clusters\":%d,\"scale\":%d,\"t0\":%.0f,\"secs\":%zu",
                      dec, mod.c_str(), clusters, int(scale), t0_, secs_.size());
        std::string j = b;
        if (std::isfinite(needDb)) { std::snprintf(b, sizeof b, ",\"need\":%.1f", needDb); j += b; }
        j += ",\"snr\":\"" + base64(a.data(), a.size()) + "\",\"fl\":\"" + base64(f.data(), f.size()) + "\",\"fr\":\"" + base64(r.data(), r.size()) + "\"";
        j += ",\"snaps\":[";
        const auto pick = filed();
        for (size_t k = 0; k < pick.size(); k++) {
            const Snap& s = snaps_[pick[k].first];
            char sn[24];
            if (std::isfinite(s.snrDb)) std::snprintf(sn, sizeof sn, "%.1f", double(s.snrDb)); else std::snprintf(sn, sizeof sn, "null");
            std::snprintf(b, sizeof b, "%s{\"why\":\"%s\",\"t\":%.0f,\"snr\":%s,\"n\":%d,\"pts\":\"", k ? "," : "", pick[k].second, s.t, sn, s.n);
            j += b;
            j += base64(reinterpret_cast<const uint8_t*>(s.pts), size_t(s.n) * 2) + "\"}";
        }
        j += "]";
        std::string v; for (char c : verdict) { if (c == '"' || c == '\\') v += '\\'; if (uint8_t(c) >= 0x20) v += c; }
        j += ",\"verdict\":\"" + v + "\"}";
        return j;
    }
    /** Which snapshots are filed: the best SNR ("peak") and the one nearest the middle of the heard span ("mid") — the
     *  middle of the pass when nothing was heard. One only when they are the same. */
    std::vector<std::pair<size_t, const char*>> filed() const {
        std::vector<std::pair<size_t, const char*>> out;
        if (snaps_.empty()) return out;
        size_t pk = 0;
        for (size_t k = 1; k < snaps_.size(); k++) {
            const float a = snaps_[k].snrDb, b = snaps_[pk].snrDb;
            if (std::isfinite(a) && (!std::isfinite(b) || a > b)) pk = k;
        }
        int h0 = -1, h1 = -1;
        for (size_t k = 0; k < secs_.size(); k++) if (secs_[k].snr2 != -128 && secs_[k].snr2 >= 3) { if (h0 < 0) h0 = int(k); h1 = int(k); }
        const double mid = h0 >= 0 ? (h0 + h1) / 2.0 : secs_.size() / 2.0;
        size_t md = 0;
        for (size_t k = 1; k < snaps_.size(); k++) if (std::fabs(snaps_[k].t - mid) < std::fabs(snaps_[md].t - mid)) md = k;
        out.push_back({ pk, "peak" });
        if (md != pk) out.push_back({ md, "mid" });
        return out;
    }
private:
    std::vector<Sec> secs_;
    std::vector<Snap> snaps_;
    double t0_ = 0, lastSnap_ = -1e9, capStart_ = 0;
    bool capturing_ = false;
};

}   // namespace constel
}   // namespace vibe
