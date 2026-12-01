// decoders/cw_callbook.h — b100 WHICH CW CALLS ARE LIKELY, AND WHICH ARE BUSTS OF A CALL ALREADY HEARD.
//
// ★★★ WHY (Stuart, 2026-11-29, the CQ WW CW weekend): "we dont want to fake it with duff readings on cw" … "do what the
//     other skimmers do". Our Pi reported 1,632 (80 m) and 1,402 (40 m) CW calls that the RX888 beside it never heard on
//     any band; ~70 % were reported once and 87 % are ONE EDIT from a call the Pi heard more (SP1DS for SP1DSP, UR5U for
//     UR5UE, N1K, M2M, Y4L, HF1E), and twelve of its "countries" (Midway, Palmyra, Comoros…) came only from such calls.
//     Two calls of the same misreading on one signal were enough to spot them. What the established skimmers do instead:
//
//  (A) COPIES BY HOW LIKELY THE CALL IS — CW Skimmer / the RBN ("How to get spotted"): "Skimmer may want to 'hear' two,
//      three, or four repetitions of the call before it will be spotted", by its three-character pattern (the first three
//      characters, then '#' for a digit and '@' for a letter) and its call database. Ours, from OUR OWN data (their
//      MASTER.SCP and patt3ch.lst are not ours to ship):
//        2 — the exact call is KNOWN: heard on this server in a CRC/FEC-checked mode (FT8, FT4, WSPR, JS8, FST4, Q65…) in
//            the last 30 days, or already spotted cleanly on CW (≥ 3 copies on one signal, not a bust);
//        3 — its pattern is COMMON: ≥ kCommonAt distinct calls share it (the built-in starter table, cw_patterns_builtin.h,
//            plus the calls this server has come to know);
//        4 — anything else.
//      ★ kCommonAt = 3, from the ADIF replay (2026-11-29: of the Pi's CW calls the RX888 also heard and our CRC modes did
//        not, a pattern held by ≥ 3 checked calls covers 41 %; of the never-heard ones, 13.5 % — the separation stops
//        improving past 3, and lower lets 3 % more junk through for 5 % more real calls).
//
//  (B) BUSTED — CT1BOH's cluster rule, for one receiver: "a similar spot already tagged Valid, spotted on the same frequency
//      ±0.1 kHz. 'Similar' = transformable by one character insertion, deletion or substitution." Here: a call ONE EDIT from
//      a call already SPOTTED within ±kBustHz and the last kBustMs, which has MORE copies than it (or is known and it is
//      not), is not spotted — yet. Its copies are still counted, so the real call that was read second (the bust got in
//      first) overtakes the bust and is spotted the moment it has more copies than the bust has. A KNOWN call is never a
//      bust (G4ABC and G4ABD may both be on the air).
//      ★ ±150 Hz, 15 min, from the same replay (bust_replay, 15,679 Pi CW reports): the share of junk caught is flat from
//        ±100 to ±300 Hz (29–30 % on report counts alone; live copies are far denser), while the window widens the
//        real-call losses: 2.6 % at 10 min, 3.4 % at 15, 5.9 % at 30. 150 Hz is three of the skimmer's 47 Hz bins — the
//        same station read on a neighbouring bin, or drifting, is still "the same frequency".
//
// ★ BOUNDED (the 256 MB floor): the known set is at most kMaxKnown calls (a call packed in 8 bytes, its last-heard time in
//   4: ~2 MB at the cap), the oldest dropped first; the recent-spot list is kMaxRecent entries. Persisted (setFile) as a
//   text file of "CALL SECONDS" lines (≤ ~1 MB at the cap), every kSaveEveryMs while it has changed — MERGED with the file
//   as it is on disk first, so the sibling radio processes of one server share what each has learnt.
// ★ THREADS: one mutex. Touched only when a call is IDENTIFIED (a few times a second on a busy band) and when a checked
//   mode spots — never per hop.
#pragma once
#include "cw_patterns_builtin.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <cstdlib>
#include <unordered_map>
#include <unordered_set>
#include <cctype>
#include <utility>
#include <vector>
#include <unistd.h>

namespace vibe {
namespace cw {

/** The call proper of a portable form: the longest '/' part ("EA8/G4ABC/P" → "G4ABC"). */
inline std::string callCore(const std::string& call) {
    std::string best, cur;
    for (size_t i = 0; i <= call.size(); ++i) {
        if (i == call.size() || call[i] == '/') { if (cur.size() > best.size()) best = cur; cur.clear(); }
        else cur += call[i];
    }
    return best;
}
/** ★ The RBN three-character pattern: the first three characters of the call, then '#' for each further digit and '@'
 *  for each further letter — "DL1ABC" → "DL1@@@", "EA5AB" → "EA5@@", "9A1AA" → "9A1@@", "G4ABC/P" → "G4A@@". */
inline std::string callPattern(const std::string& call) {
    const std::string c = callCore(call);
    std::string p = c.substr(0, std::min<size_t>(3, c.size()));
    for (size_t i = 3; i < c.size(); ++i) p += (c[i] >= '0' && c[i] <= '9') ? '#' : '@';
    return p;
}
/** ★ CT1BOH's "similar": b is a from ONE character inserted, deleted or substituted (never equal). */
inline bool oneEdit(const std::string& a, const std::string& b) {
    if (a == b) return false;
    const size_t la = a.size(), lb = b.size();
    if (la == lb) { int d = 0; for (size_t i = 0; i < la; ++i) d += a[i] != b[i]; return d == 1; }
    const std::string& s = la < lb ? a : b;   // the shorter
    const std::string& l = la < lb ? b : a;
    if (l.size() - s.size() != 1) return false;
    size_t i = 0; while (i < s.size() && s[i] == l[i]) ++i;
    return s.compare(i, std::string::npos, l, i + 1, std::string::npos) == 0;
}
/** ★ A mode whose decodes are CRC/FEC-checked, so a call it decodes is near-certainly real (the known set's source).
 *  Not CW, RTTY or PSK: those calls are what the book judges. */
inline bool checkedMode(const std::string& m) {
    static const char* const k[] = { "FT8", "FT4", "FT2", "WSPR", "FST4", "FST4W", "JS8", "Q65", "MSK144", "JTTY", "JT65", "JT9" };
    for (const char* x : k) if (m == x) return true;
    return false;
}
/** The built-in starter count for a pattern (0 = not in the table). */
inline int builtinPatternCount(const std::string& p) {
    unsigned n = 0; const BuiltinPattern* t = builtinPatterns(n);
    unsigned lo = 0, hi = n;
    while (lo < hi) {
        const unsigned mid = (lo + hi) / 2;
        const int c = std::strcmp(t[mid].p, p.c_str());
        if (c == 0) return t[mid].n;
        if (c < 0) lo = mid + 1; else hi = mid;
    }
    return 0;
}

struct CallBookRules {
    /** ★ VIBE_CW_RULES=old → b100's rules exactly (copies per signal, no run-on trim); anything else → 11-30's. */
    static bool fresh() { static const bool on = [] { const char* e = std::getenv("VIBE_CW_RULES"); return !(e && std::string(e) == "old"); }(); return on; }
    static const char* name() { return fresh() ? "11-30 (by context: 2 copies normal, b100 in contests; per frequency; run-on trim; SCP)" : "b100 (copies per signal)"; }
};

/** ★★ V12 2026-11-30 WHAT THE CW RULES HOLD BACK — one line a minute in the server log, for the whole process (every CW
 *  engine): of the calls IDENTIFIED 5–15 minutes ago (matured: time enough to be spotted), how many WERE spotted, how many
 *  were held for too few copies and how many as a bust; how many run-on calls were trimmed. Keyed call @ MHz. Bounded
 *  (kMax entries, 15 minutes). Measures the M9PSY gap: "834 stations to our 210". */
class CwStats {
public:
    static constexpr size_t kMax = 20000;
    static CwStats& shared() { static CwStats* s = new CwStats(); return *s; }
    void identified(const std::string& call, double hz, int64_t ms) { touch(call, hz, ms); }
    void spotted(const std::string& call, double hz, int64_t ms) { std::lock_guard<std::mutex> l(m_); key_(call, hz, ms).spotted = true; }
    void bust(const std::string& call, double hz, int64_t ms) { std::lock_guard<std::mutex> l(m_); key_(call, hz, ms).bust = true; }
    void runOn() { std::lock_guard<std::mutex> l(m_); ++runOn_; }
    /** Logs at most once a minute (whichever engine calls first). */
    void maybeLog(int64_t ms) {
        std::lock_guard<std::mutex> l(m_);
        if (ms - lastLog_ < 60000) return;
        lastLog_ = ms;
        int matured = 0, spotted = 0, bust = 0;
        for (auto it = e_.begin(); it != e_.end();) {
            const int64_t age = ms - it->second.first;
            if (age > 15 * 60000) { it = e_.erase(it); continue; }
            if (age >= 5 * 60000) { ++matured; if (it->second.spotted) ++spotted; else if (it->second.bust) ++bust; }
            ++it;
        }
        std::fprintf(stderr, "[cw] rules %s — calls identified 5-15 min ago: %d, spotted %d (%.0f %%), held for too few copies %d, held as a bust %d; run-on calls trimmed (last minute) %d\n",
                     CallBookRules::name(), matured, spotted, matured ? 100.0 * spotted / matured : 0.0, matured - spotted - bust, bust, runOn_);
        runOn_ = 0;
    }
private:
    struct E { int64_t first = 0; bool spotted = false, bust = false; };
    void touch(const std::string& call, double hz, int64_t ms) { std::lock_guard<std::mutex> l(m_); key_(call, hz, ms); }
    E& key_(const std::string& call, double hz, int64_t ms) {
        const std::string k = call + "@" + std::to_string((long long)(hz / 1e6));
        auto it = e_.find(k);
        if (it == e_.end()) {
            if (e_.size() >= kMax) e_.erase(e_.begin());
            it = e_.emplace(k, E{ ms, false, false }).first;
        }
        return it->second;
    }
    std::mutex m_;
    std::unordered_map<std::string, E> e_;
    int64_t lastLog_ = 0;
    int runOn_ = 0;
};

class CallBook {
public:
    static constexpr size_t  kMaxKnown    = 50000;                        ///< calls known at once (oldest dropped first)
    static constexpr int64_t kKnownTtlMs  = 30LL * 24 * 3600 * 1000;      ///< a call stays known this long after it was heard
    static constexpr int     kCommonAt    = 3;                            ///< distinct calls sharing a pattern → COMMON
    static constexpr int     kCleanCopies = 3;                            ///< copies on one signal that make a CW spot KNOWN
    static constexpr double  kBustHz      = 150;                          ///< "the same frequency" for the busted rule
    static constexpr int64_t kBustMs      = 15LL * 60 * 1000;             ///< …and how long a spot stays a reference
    static constexpr size_t  kMaxRecent   = 1024;                         ///< recent spots held for the busted rule
    static constexpr int64_t kSaveEveryMs = 10LL * 60 * 1000;             ///< the file is rewritten at most this often

    /** The process's book (never destroyed: no exit-time destructor racing a decoder thread). */
    static CallBook& shared() { static CallBook* b = new CallBook(); return *b; }

    /** How many copies a call needs: `base` (the skimmer's spotRepeats, 2) when it is KNOWN, base + 1 when its pattern is
     *  COMMON, base + 2 otherwise. */
    int copiesNeeded(const std::string& call, int64_t ms, int base = 2) const {
        std::lock_guard<std::mutex> l(m_);
        if (knownLocked_(call, ms)) return base;
        const std::string p = callPattern(call);
        return patternCountLocked_(p) >= kCommonAt ? base + 1 : base + 2;
    }
    /** ★ A call heard for certain: a CRC/FEC-checked decode, or a clean CW spot. `ms` = UTC ms it was heard. */
    void noteKnown(const std::string& call, int64_t ms) {
        bool save = false;
        {
            std::lock_guard<std::mutex> l(m_);
            if (!putLocked_(call, ms)) return;
            dirty_ = true;
            const int64_t w = wallMs_();
            if (!file_.empty() && !saving_ && w - savedAt_ >= kSaveEveryMs) { saving_ = true; save = true; }
        }
        if (save) saveNow();
    }
    bool known(const std::string& call, int64_t ms) const { std::lock_guard<std::mutex> l(m_); return knownLocked_(call, ms); }
    /** Distinct calls with this pattern: the built-in table's plus the known set's. */
    int patternCount(const std::string& pattern) const { std::lock_guard<std::mutex> l(m_); return patternCountLocked_(pattern); }
    size_t knownSize() const { std::lock_guard<std::mutex> l(m_); return known_.size(); }
    size_t recentSize() const { std::lock_guard<std::mutex> l(m_); return recent_.size(); }

    /** ★ (B) Would spotting `call` (with `copies` copies) at `hz` be a BUST of a call already spotted? `scope` keeps
     *  engines that know no RF apart (0 = RF Hz, shared by every engine of the process). */
    bool busted(uint64_t scope, double hz, const std::string& call, int copies, int64_t ms) const {
        std::lock_guard<std::mutex> l(m_);
        if (knownLocked_(call, ms)) return false;   // ★ a known call is never a bust (G4ABC and G4ABD both exist)
        for (const Recent& e : recent_) {
            if (e.scope != scope || std::fabs(e.hz - hz) > kBustHz || std::llabs(ms - e.ms) > kBustMs) continue;
            if (!oneEdit(e.call, call)) continue;
            if (e.copies > copies || knownLocked_(e.call, ms)) return true;
        }
        /* ★★ V12 11-30 …and against calls READ here with more copies, spotted or not (the contest replay: K9NS beside K9RS,
         *  OK7M beside OK7O — a real call's misreading, both on MASTER.SCP, the real one never spotted by us yet) */
        if (CallBookRules::fresh())
            for (const Copy& c : copies_) {
                if (c.scope != scope || std::fabs(c.hz - hz) > kBustHz || ms - c.ms > kBustMs || c.n <= copies) continue;
                if (oneEdit(c.call, call)) return true;
            }
        return false;
    }
    /** ★ A call spotted at `hz` (or another copy of one already spotted): it becomes — or stays — the reference the busted
     *  rule judges its neighbours against. One entry per scope + call + place; the copies are the most any engine had. */
    void noteSpotted(uint64_t scope, double hz, const std::string& call, int copies, int64_t ms) {
        std::lock_guard<std::mutex> l(m_);
        for (Recent& e : recent_)
            if (e.scope == scope && e.call == call && std::fabs(e.hz - hz) <= kBustHz) {
                e.hz = hz; e.ms = std::max(e.ms, ms); e.copies = std::max(e.copies, copies);
                return;
            }
        while (!recent_.empty() && (recent_.size() >= kMaxRecent || recent_.front().ms < ms - 2 * kBustMs)) recent_.pop_front();
        recent_.push_back(Recent{ scope, hz, call, copies, ms });
    }

    /* ★★ V12 2026-11-30 COPIES PER FREQUENCY, NOT PER SIGNAL (the M9PSY comparison: 834 CW stations to our 210 in the same
     *  3¼ h, ours never below ~11 dB). A signal is dropped after 20 s without keying, and its copies with it — so a station
     *  that sends "CQ CQ DE F6FLH F6FLH K" (2 copies) and listens for 30 s never reached the 3–4 copies b100 asks of an
     *  unknown call. Counted here per scope + call within ±kBustHz over kBustMs, as the RBN's skimmers accumulate them at a
     *  QRG. Only IDENTIFIED copies (CQ / DE / TEST / TU context) ever reach it, so a caller's call sent by the runner never
     *  counts on the runner's frequency. Bounded: kMaxCopies entries. Off with VIBE_CW_RULES=old. */
    static constexpr size_t kMaxCopies = 4096;
    /** One more identified copy of `call` at `hz`: the copies there now (this one included). */
    int noteCopy(uint64_t scope, double hz, const std::string& call, int64_t ms) {
        std::lock_guard<std::mutex> l(m_);
        for (Copy& c : copies_)
            if (c.scope == scope && c.call == call && std::fabs(c.hz - hz) <= kBustHz && ms - c.ms <= kBustMs) {
                c.hz = hz; c.ms = std::max(c.ms, ms); return ++c.n;
            }
        while (!copies_.empty() && (copies_.size() >= kMaxCopies || copies_.front().ms < ms - kBustMs)) copies_.pop_front();
        copies_.push_back(Copy{ scope, hz, call, 1, ms });
        return 1;
    }
    /** ★★ V12 11-30 PARTIAL CALLS (MadPsy: "It needs to know about partial callsigns"; the contest replay: K8M for K8MP,
     *  W1T for W1TO): is `call` the beginning of a LONGER call identified at `hz` lately, with at least as many copies? */
    bool partialOf(uint64_t scope, double hz, const std::string& call, int copies, int64_t ms) const {
        std::lock_guard<std::mutex> l(m_);
        for (const Copy& c : copies_)
            if (c.scope == scope && std::fabs(c.hz - hz) <= kBustHz && ms - c.ms <= kBustMs && c.call.size() > call.size()
                && c.call.compare(0, call.size(), call) == 0 && c.n >= copies) return true;
        return false;
    }
    /* ★★ V12 11-30 ONE LOST ELEMENT, PUT BACK (the contest replay: most misreadings lose one dit or dah under QRM — W read
     *  as M, A as E — or merge / split one letter gap). A read that is not trusted is tried with one element restored in any
     *  one character, or two letters joined, or one split; a candidate counts only if it is on MASTER.SCP AND was read
     *  exactly at this frequency lately. Exactly one such candidate → this read is a copy of THAT call. Measured on the
     *  recording: 89 % of such repairs right (every repair: 28 %). A copy, never a spot by itself — the rules still apply. */
    std::string repairOne(uint64_t scope, double hz, const std::string& call, int64_t ms) const {
        static const char* kM[37] = { ".-","-...","-.-.","-..",".","..-.","--.","....","..",".---","-.-",".-..","--","-.","---",".--.",
                                      "--.-",".-.","...","-","..-","...-",".--","-..-","-.--","--..","-----",".----","..---","...--",
                                      "....-",".....","-....","--...","---..","----.","-..-." };
        auto code = [&](char ch) -> const char* {
            if (ch >= 'A' && ch <= 'Z') return kM[ch - 'A'];
            if (ch >= '0' && ch <= '9') return kM[26 + ch - '0'];
            return ch == '/' ? kM[36] : nullptr;
        };
        auto charOf = [&](const std::string& c) -> char {
            for (int i = 0; i < 37; ++i) if (c == kM[i]) return i < 26 ? (char)('A' + i) : i < 36 ? (char)('0' + i - 26) : '/';
            return 0;
        };
        std::vector<std::string> cand;
        auto consider = [&](const std::string& x) {
            if (x == call || x.size() < 3) return;
            for (const auto& y : cand) if (y == x) return;
            cand.push_back(x);
        };
        for (size_t i = 0; i < call.size(); ++i) {
            const char* m = code(call[i]);
            if (!m) continue;
            const std::string mc(m);
            for (size_t p = 0; p <= mc.size(); ++p)
                for (char e : { '.', '-' }) { const char r = charOf(mc.substr(0, p) + e + mc.substr(p)); if (r) consider(call.substr(0, i) + r + call.substr(i + 1)); }
            if (i + 1 < call.size()) if (const char* m2 = code(call[i + 1])) { const char r = charOf(mc + m2); if (r) consider(call.substr(0, i) + r + call.substr(i + 2)); }
            for (size_t k = 1; k < mc.size(); ++k) { const char a = charOf(mc.substr(0, k)), b = charOf(mc.substr(k)); if (a && b) consider(call.substr(0, i) + a + b + call.substr(i + 1)); }
        }
        std::lock_guard<std::mutex> l(m_);
        std::string hit;
        for (const auto& x : cand) {
            if (!scpLocked_(x)) continue;
            bool here = false;
            for (const Copy& c : copies_) if (c.scope == scope && c.call == x && std::fabs(c.hz - hz) <= kBustHz && ms - c.ms <= kBustMs) { here = true; break; }
            if (!here) continue;
            if (!hit.empty()) return std::string();   // ★ two candidates: not sure — no repair
            hit = x;
        }
        return hit;
    }
    /** Has `call` been identified at `hz` lately (the run-on rule: "SD6MMWC" where SD6M was heard)? */
    bool heardAt(uint64_t scope, double hz, const std::string& call, int64_t ms) const {
        std::lock_guard<std::mutex> l(m_);
        for (const Copy& c : copies_)
            if (c.scope == scope && c.call == call && std::fabs(c.hz - hz) <= kBustHz && ms - c.ms <= kBustMs) return true;
        return false;
    }
    /** ★ Was `call` SPOTTED at `hz` lately (it passed every rule there) — the run-on trim's evidence, never a mere copy. */
    bool spottedAt(uint64_t scope, double hz, const std::string& call, int64_t ms) const {
        std::lock_guard<std::mutex> l(m_);
        for (const Recent& e : recent_)
            if (e.scope == scope && e.call == call && std::fabs(e.hz - hz) <= kBustHz && std::llabs(ms - e.ms) <= kBustMs) return true;
        return false;
    }
    /* ★★ V12 2026-11-30 (late) COPIES BY CONTEXT — what the UberSDR cluster's skimmers do (cluster.ubersdr.org, its last
     *  15 minutes of CW: 328 CQ/DE spots made on 2 copies, 92 on 3, 41 on 4; trusted calls "learned" 1,092, "SCP" 150,
     *  "cluster" 74), and MadPsy (M9PSY): "It's more for contests like on the weekend where there's runners and callers.
     *  Normal random CW QSOs aren't too risky." Our b100 rules asked 3–4 copies of ANY call not already known, and spotted
     *  15–20 % of the calls the skimmer read in CQ / DE context (the [cw] line, 11-30 evening).
     *   · NORMAL (a CQ / DE call on a band with no contest under way): base copies (2).
     *   · CONTEST (a TEST call, or a band where ≥ kContestCalls different calls were read with TEST in the last
     *     kContestMs): b100's rules exactly — 2 when known, 3 for a common pattern, 4 otherwise.
     *   · KNOWN includes the MASTER.SCP list now (loadScp — the contest community's list of active calls, fetched by the
     *     server weekly; never shipped): known calls are never held as a bust.
     *  VIBE_CW_RULES=old restores b100 in full. */
    static constexpr int     kContestCalls = 5;
    static constexpr int64_t kContestMs    = 10LL * 60 * 1000;
    /** A call read with TEST at `hz` — the contest detector's evidence. */
    void noteTest(uint64_t scope, double hz, const std::string& call, int64_t ms) {
        std::lock_guard<std::mutex> l(m_);
        const int bk = (int)(hz / 1e6);
        for (TestSeen& e : tests_) if (e.scope == scope && e.band == bk && e.call == call) { e.ms = std::max(e.ms, ms); return; }
        while (!tests_.empty() && (tests_.size() >= 2048 || tests_.front().ms < ms - kContestMs)) tests_.pop_front();
        tests_.push_back(TestSeen{ scope, bk, call, ms });
    }
    /** Is a contest under way on the band `hz` is in? */
    bool contestBand(uint64_t scope, double hz, int64_t ms) const {
        std::lock_guard<std::mutex> l(m_);
        return contestLocked_(scope, (int)(hz / 1e6), ms);
    }
    /** ★ The copies a call needs, by context (see above). `how` is the skimmer's CQ / DE / TEST. */
    int copiesNeededCtx(const std::string& call, const std::string& how, uint64_t scope, double hz, int64_t ms, int base = 2) const {
        std::lock_guard<std::mutex> l(m_);
        const bool contest = how == "TEST" || contestLocked_(scope, (int)(hz / 1e6), ms);
        /* ★★ V12 11-30 a ONE-LETTER suffix (K8M, W1T — the contest replay's partial reads of K8MP, W1TO) that is neither known
         *  nor on MASTER.SCP needs one copy more, so the full call has time to arrive and win */
        const bool trusted = knownLocked_(call, ms) || scpLocked_(call);
        int extra = 0;
        { size_t d = call.find_last_of("0123456789"); if (!trusted && d != std::string::npos && call.size() - d - 1 == 1 && call.find('/') == std::string::npos) extra = 1; }
        if (!contest) return base + extra;
        // ★★ V12 11-30 in a contest only a call THIS server learnt (FT8 / WSPR / clean CW) is worth the base: a MASTER.SCP call
        //    needs one more — a misreading that lands on another real call (K9NS for K9RS, OK7M for OK7O) is the contest bust
        if (knownLocked_(call, ms)) return base;
        // ★ 12-01 A/B: CW Skimmer's Normal level asks 2 copies of a common ("+") pattern; VIBE_CW_SCPC=2 asks 2 of a
        //   MASTER.SCP call in a contest (default stays 3 until measured)
        static const int scpC = [] { const char* e = std::getenv("VIBE_CW_SCPC"); return e ? std::max(1, std::atoi(e)) : 0; }();
        if (trusted) return scpC ? scpC : base + 1;
        return (patternCountLocked_(callPattern(call)) >= kCommonAt ? base + 1 : base + 2) + extra;
    }
    /** ★ MASTER.SCP (one call a line; '#' and '!' lines skipped). Returns the calls loaded; replaces any earlier list. */
    size_t loadScp(const std::string& path) {
        FILE* f = std::fopen(path.c_str(), "r");
        if (!f) return 0;
        std::unordered_set<uint64_t> s;
        char line[64];
        while (std::fgets(line, sizeof line, f)) {
            if (line[0] == '#' || line[0] == '!') continue;
            std::string c;
            for (const char* p = line; *p && *p != '\n' && *p != '\r' && *p != ' ' && *p != '\t'; ++p) c.push_back((char)std::toupper((unsigned char)*p));
            if (c.size() < 3 || c.size() > 12) continue;
            const uint64_t k = pack(c);
            if (k) s.insert(k);
        }
        std::fclose(f);
        std::lock_guard<std::mutex> l(m_);
        scp_.swap(s);
        return scp_.size();
    }
    bool scp(const std::string& call) const { std::lock_guard<std::mutex> l(m_); return scpLocked_(call); }
    size_t scpSize() const { std::lock_guard<std::mutex> l(m_); return scp_.size(); }

    /** ★ Which rules: the per-frequency copies and the run-on trim on, unless VIBE_CW_RULES=old (the A/B). */
    static bool newRules() { return CallBookRules::fresh(); }

    /** ★ Where the known set lives (the server's data dir). Loads it now (merged with anything already known). "" = RAM only. */
    void setFile(const std::string& path) {
        { std::lock_guard<std::mutex> l(m_); file_ = path; }
        if (path.empty()) return;
        std::vector<std::pair<uint64_t, uint32_t>> disk;
        readFile_(path, disk);
        std::lock_guard<std::mutex> l(m_);
        for (const auto& kv : disk) putKeyLocked_(kv.first, kv.second);
        savedAt_ = wallMs_();
    }
    /** Writes the known set now: the file as it is on disk merged in first (another radio's process may have written it),
     *  the newest kMaxKnown kept, written to a temporary file and renamed over (never half a file). */
    bool saveNow() {
        std::string path;
        std::vector<std::pair<uint64_t, uint32_t>> mine;
        {
            std::lock_guard<std::mutex> l(m_);
            path = file_; saving_ = true;
            mine.reserve(known_.size());
            for (const auto& kv : known_) mine.emplace_back(kv.first, kv.second);
        }
        bool ok = false;
        if (!path.empty()) {
            std::vector<std::pair<uint64_t, uint32_t>> disk;
            readFile_(path, disk);
            std::unordered_map<uint64_t, uint32_t> all(mine.begin(), mine.end());
            for (const auto& kv : disk) { auto& t = all[kv.first]; t = std::max(t, kv.second); }
            std::vector<std::pair<uint64_t, uint32_t>> v(all.begin(), all.end());
            if (v.size() > kMaxKnown) {
                std::nth_element(v.begin(), v.begin() + kMaxKnown, v.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
                v.resize(kMaxKnown);
            }
            std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
            const std::string tmp = path + ".tmp." + std::to_string((long)::getpid());
            if (FILE* f = std::fopen(tmp.c_str(), "w")) {
                std::fputs("# VibeServer CW known calls v1: CALL UNIX-SECONDS (decoders/cw_callbook.h)\n", f);
                char call[16];
                for (const auto& kv : v) { unpack_(kv.first, call); std::fprintf(f, "%s %u\n", call, kv.second); }
                ok = std::fflush(f) == 0;
                ok = std::fclose(f) == 0 && ok;
                if (ok) ok = std::rename(tmp.c_str(), path.c_str()) == 0;
                if (!ok) std::remove(tmp.c_str());
            }
            std::lock_guard<std::mutex> l(m_);
            for (const auto& kv : disk) putKeyLocked_(kv.first, kv.second);   // ★ what the other radios learnt, learnt here
        }
        std::lock_guard<std::mutex> l(m_);
        saving_ = false; savedAt_ = wallMs_();
        if (ok) dirty_ = false;
        return ok;
    }
    /** ★ Tests only: forget everything (the file name too). */
    void resetForTest() {
        std::lock_guard<std::mutex> l(m_);
        known_.clear(); pat_.clear(); recent_.clear(); copies_.clear(); tests_.clear(); scp_.clear(); file_.clear(); dirty_ = false; saving_ = false; savedAt_ = 0;
    }

    /** ★ A call as 8 bytes: base 38, digits 1–10, letters 11–36, '/' 37 (no character is 0, so no two calls collide), up
     *  to 12 characters (38^12 < 2^64). 0 = not packable (a longer portable form is simply never "known"). */
    static uint64_t pack(const std::string& call) {
        if (call.empty() || call.size() > 12) return 0;
        uint64_t k = 0;
        for (char c : call) {
            int v;
            if (c >= '0' && c <= '9') v = 1 + (c - '0');
            else if (c >= 'A' && c <= 'Z') v = 11 + (c - 'A');
            else if (c == '/') v = 37;
            else return 0;
            k = k * 38 + (uint64_t)v;
        }
        return k;
    }

private:
    struct Recent { uint64_t scope; double hz; std::string call; int copies; int64_t ms; };

    static int64_t wallMs_() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    }
    static void unpack_(uint64_t k, char out[16]) {
        char tmp[16]; int n = 0;
        while (k && n < 15) {
            const int v = (int)(k % 38); k /= 38;
            tmp[n++] = v == 37 ? '/' : v >= 11 ? (char)('A' + v - 11) : (char)('0' + v - 1);
        }
        for (int i = 0; i < n; ++i) out[i] = tmp[n - 1 - i];
        out[n] = 0;
    }
    bool scpLocked_(const std::string& call) const {
        if (scp_.empty()) return false;
        const uint64_t k = pack(call);
        if (k && scp_.count(k)) return true;
        const std::string core = callCore(call);
        const uint64_t kc = core == call ? 0 : pack(core);
        return kc && scp_.count(kc);
    }
    bool contestLocked_(uint64_t scope, int band, int64_t ms) const {
        int n = 0;
        for (const TestSeen& e : tests_) if (e.scope == scope && e.band == band && ms - e.ms <= kContestMs && ++n >= kContestCalls) return true;
        return false;
    }
    bool knownLocked_(const std::string& call, int64_t ms) const {
        auto ok = [&](const std::string& c) {
            const uint64_t k = pack(c);
            if (!k) return false;
            const auto it = known_.find(k);
            return it != known_.end() && ms - (int64_t)it->second * 1000 <= kKnownTtlMs;
        };
        if (ok(call)) return true;
        const std::string core = callCore(call);   // ★ G4ABC/P is G4ABC heard portable
        return core != call && ok(core);
    }
    int patternCountLocked_(const std::string& p) const {
        const auto it = pat_.find(p);
        return builtinPatternCount(p) + (it != pat_.end() ? it->second : 0);
    }
    bool putLocked_(const std::string& call, int64_t ms) {
        const uint64_t k = pack(call);
        if (!k || ms <= 0) return false;
        return putKeyLocked_(k, (uint32_t)std::min<int64_t>(ms / 1000, 0xffffffffLL));
    }
    /** Adds or refreshes one call; true when anything changed. Over the cap: the oldest twentieth (and the expired) go. */
    bool putKeyLocked_(uint64_t k, uint32_t sec) {
        auto it = known_.find(k);
        if (it != known_.end()) { if (sec <= it->second) return false; it->second = sec; return true; }
        char c[16]; unpack_(k, c);
        known_.emplace(k, sec);
        ++pat_[callPattern(c)];
        if (known_.size() > kMaxKnown) evictLocked_();
        return true;
    }
    void evictLocked_() {
        std::vector<uint32_t> t; t.reserve(known_.size());
        for (const auto& kv : known_) t.push_back(kv.second);
        const size_t drop = known_.size() - kMaxKnown * 19 / 20;
        std::nth_element(t.begin(), t.begin() + (long)(drop - 1), t.end());
        const uint32_t cut = t[drop - 1];
        size_t gone = 0;
        for (auto it = known_.begin(); it != known_.end();) {
            if (it->second <= cut && gone < drop) {
                char c[16]; unpack_(it->first, c);
                auto p = pat_.find(callPattern(c));
                if (p != pat_.end() && --p->second <= 0) pat_.erase(p);
                it = known_.erase(it); ++gone;
            } else ++it;
        }
    }
    static void readFile_(const std::string& path, std::vector<std::pair<uint64_t, uint32_t>>& out) {
        FILE* f = std::fopen(path.c_str(), "r");
        if (!f) return;
        char line[64];
        while (std::fgets(line, sizeof line, f) && out.size() < kMaxKnown * 2) {
            if (line[0] == '#') continue;
            char call[16]; unsigned sec = 0;
            if (std::sscanf(line, "%15s %u", call, &sec) != 2 || !sec) continue;
            const uint64_t k = pack(call);
            if (k) out.emplace_back(k, (uint32_t)sec);
        }
        std::fclose(f);
    }

    mutable std::mutex m_;
    std::unordered_map<uint64_t, uint32_t> known_;   ///< packed call → UTC seconds last heard
    std::unordered_map<std::string, int> pat_;       ///< pattern → known calls with it
    std::deque<Recent> recent_;
    struct Copy { uint64_t scope; double hz; std::string call; int n; int64_t ms; };
    struct TestSeen { uint64_t scope; int band; std::string call; int64_t ms; };
    std::deque<TestSeen> tests_;            // ★★ 11-30 the contest detector
    std::unordered_set<uint64_t> scp_;      // ★★ 11-30 MASTER.SCP
    std::deque<Copy> copies_;   // ★★ V12 11-30 noteCopy
    std::string file_;
    bool dirty_ = false, saving_ = false;
    int64_t savedAt_ = 0;
};

} // namespace cw
} // namespace vibe
