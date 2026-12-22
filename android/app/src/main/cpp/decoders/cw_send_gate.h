#pragma once
/* ★★★ 12-21 THE CW / RTTY SEND GATE (Stuart: "do all of them"; measured on 19 h of the Air against UberSDR's skimmer on the
 *  same antenna, scratchpad cw/gate.py "RECOMMENDED"). PSK Reporter stopped taking our CW on 12-11 for "the same signals,
 *  heard by nobody else, again and again": the skimmer's CUT-SHORT calls (OK1D for OK1DOL, M0P for M0PKD, PA3B for
 *  PA3BYW) — 55 station-band-hours a day, UberSDR's own skimmer 5. Unconfirmed calls in general are not the signal (both
 *  skimmers have ~12 %); truncation is.
 *
 *  A spot passes when:
 *   · it is the station's own transmission: CQ, DE or TEST. Never RPT — that is the RUNNER echoing a caller's call
 *     ("DK8QY 5NN"): the signal heard was the runner's.
 *   · the call is TRUSTED: in MASTER.SCP, or heard in a mode with a checksum (FT8/FT4/FT2/WSPR/JS8/FST4/Q65/MSK144/JT65/JT9)
 *     in the last 7 days, or spotted here at least twice within ±200 Hz in 15 minutes. Calls learnt from our own CW are
 *     NOT trusted — that path is exactly how the 12-11 truncations were repeated.
 *   · a one-letter-suffix call (M0P, S5E) is trusted by the list alone, and waits 10 minutes unless a checksummed mode
 *     vouches for it; every other spot waits 60 s;
 *   · a keyword run into an untrusted call (CQE2ERW, DEH9DQP) is dropped;
 *   · and at release: no LONGER callsign-shaped word read within ±1 kHz, from 15 minutes before the spot until its release,
 *     starts or ends with it (the truncation rule — it needs the TEXT words, not just the spots).
 *  On the Monday sample: truncation busts 55 → 6 a day (UberSDR 5), station-band-hours kept ≈ 0.41 of UberSDR's.
 *  The gate only decides; whether CW/RTTY then goes anywhere is the reporter's (adifMode) — still nothing, 12-21. Every
 *  decision goes to a day file (.cwgate/YYYYMMDD.tsv) so the live result can be scored against UberSDR before any send. */
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <ctime>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include <sys/stat.h>

namespace vibe { namespace cwgate {

struct Spot { std::string mode, call, how; double rfHz = 0; int snr = 0; double utc = 0; };

/** "^(PFX/)?[A-Z0-9]{1,3}[0-9][A-Z]{1,4}(/SFX)?$" — the analysis's callsign shape, by hand (no <regex> on the hot path). */
inline bool callShaped(const std::string& w) {
    if (w.size() < 3 || w.size() > 14) return false;
    std::vector<std::string> parts; size_t a = 0;
    for (size_t b; (b = w.find('/', a)) != std::string::npos; a = b + 1) parts.push_back(w.substr(a, b - a));
    parts.push_back(w.substr(a));
    if (parts.size() > 3) return false;
    for (const auto& p : parts) { if (p.empty() || p.size() > 7) return false; for (char c : p) if (!std::isalnum((unsigned char)c) || std::islower((unsigned char)c)) return false; }
    // the main part: the one that fits [A-Z0-9]{1,3}[0-9][A-Z]{1,4}
    auto mainOk = [](const std::string& p) {
        int n = (int)p.size(), i = n - 1, letters = 0;
        while (i >= 0 && std::isalpha((unsigned char)p[i])) { ++letters; --i; }
        if (letters < 1 || letters > 4 || i < 1 || !std::isdigit((unsigned char)p[i])) return false;
        return i >= 1 && i <= 3;   // 1-3 characters before the digit
    };
    if (parts.size() == 1) return mainOk(parts[0]);
    if (parts.size() == 2) return (mainOk(parts[0]) && parts[1].size() <= 4) || (parts[0].size() <= 4 && mainOk(parts[1]));
    return parts[0].size() <= 4 && mainOk(parts[1]) && parts[2].size() <= 4;
}
/** Letters after the last digit of the call's main part (M0P → 1). */
inline int suffixLetters(const std::string& call) {
    std::string m; size_t a = 0;
    for (size_t b; ; a = b + 1) { b = call.find('/', a); std::string p = call.substr(a, b == std::string::npos ? std::string::npos : b - a); if (p.size() > m.size()) m = p; if (b == std::string::npos) break; }
    int n = 0; for (int i = (int)m.size() - 1; i >= 0 && std::isalpha((unsigned char)m[i]); --i) ++n;
    return (n < (int)m.size() && n > 0 && std::isdigit((unsigned char)m[m.size() - n - 1])) ? n : 0;
}
inline bool truncOf(const std::string& s, const std::string& l) {
    return l.size() > s.size() && (l.compare(0, s.size(), s) == 0 || l.compare(l.size() - s.size(), s.size(), s) == 0);
}
inline bool sendKind(const std::string& how) { return how == "CQ" || how == "DE" || how == "TEST"; }

class Gate {
public:
    static constexpr double kHoldS = 60, kHoldShortS = 600, kTruncBeforeS = 900, kTruncHz = 1000, kRepS = 900, kRepHz = 200;
    using Pred = std::function<bool(const std::string&)>;
    using Release = std::function<void(const Spot&)>;

    void setLists(Pred scp, Pred checked) { std::lock_guard<std::mutex> l(m_); scp_ = std::move(scp); checked_ = std::move(checked); }
    void setRelease(Release r) { std::lock_guard<std::mutex> l(m_); release_ = std::move(r); }
    /** The decision log's folder (one day file each UTC day, kept 14 days); "" = no log. */
    void setLogDir(const std::string& d) { std::lock_guard<std::mutex> l(m_); dir_ = d; if (!d.empty()) ::mkdir(d.c_str(), 0755); }

    /** Every callsign-shaped word the skimmer read (a spot's call, a TEXT over's words). */
    void noteWord(const std::string& w, double hz, double t) {
        if (!callShaped(w)) return;
        std::lock_guard<std::mutex> l(m_);
        words_.push_back(Word{w, hz, t});
        trimLocked_(t);
    }
    void noteText(const std::string& text, double hz, double t) {
        std::string w;
        for (size_t i = 0; i <= text.size(); ++i) {
            const char c = i < text.size() ? text[i] : ' ';
            if (c == ' ' || c == '\n' || c == '\t') { if (!w.empty()) noteWord(w, hz, t); w.clear(); }
            else w += (char)std::toupper((unsigned char)c);
        }
    }
    /** A spot from the CW or RTTY skimmer. Decides what it can now; the rest waits for release (drain). */
    void offer(const Spot& s) {
        std::vector<Spot> out;
        {
            std::lock_guard<std::mutex> l(m_);
            const std::string& c = s.call;
            auto& h = hist_[s.mode + "|" + c];
            int prior = 0;
            for (const auto& p : h) if (s.utc - kRepS <= p.first && p.first < s.utc && std::fabs(p.second - s.rfHz) <= kRepHz) ++prior;
            h.push_back({s.utc, s.rfHz});
            while (!h.empty() && h.front().first < s.utc - kRepS) h.pop_front();
            const bool inScp = scp_ && scp_(c), checked = checked_ && checked_(c);
            const bool listed = inScp || checked;
            const char* why = nullptr;
            if (!sendKind(s.how)) why = "kind";
            else if (!listed && prior + 1 < 2) why = "untrusted";
            else if (!listed && suffixLetters(c) == 1) why = "short";
            else if (!listed && runOn_(c)) why = "runon";
            if (why) logLocked_(s, why);
            else {
                const double hold = (suffixLetters(c) == 1 && !checked) ? kHoldShortS : kHoldS;
                held_.push_back(Held{s, s.utc + hold});
            }
            drainLocked_(s.utc, out);
        }
        emit_(out);
    }
    /** Release what is due (the reporter's tick calls it every few seconds). */
    void drain(double now) {
        std::vector<Spot> out;
        { std::lock_guard<std::mutex> l(m_); drainLocked_(now, out); }
        emit_(out);
    }
    size_t held() const { std::lock_guard<std::mutex> l(m_); return held_.size(); }

private:
    struct Word { std::string w; double hz, t; };
    struct Held { Spot s; double due; };
    static bool runOn_(const std::string& c) {
        for (const char* k : {"CQ", "DE", "TU", "TEST", "QRZ", "5NN", "R"}) {
            const size_t n = std::strlen(k);
            if (c.size() > n && c.compare(0, n, k) == 0 && callShaped(c.substr(n))) return true;
        }
        return false;
    }
    /** ★★ 12-22 THE CALL WITH A PROSIGN RUN ON IS NOT A LONGER CALL (the Air's first 4.6 h of the gate, scored against UberSDR:
     *  96 truncation holds, the most common F5IN beside "F5INK", ON7PQ beside "ON7PQDX", F5MMX beside "DEF5MMX" — the over's K,
     *  a DX call or the DE before it read without the gap). A word that is the call + K/KN/DX/AR/BK, or DE + the call, does not
     *  count as the longer call — unless it is itself a listed call — and only for calls of 2+ suffix letters: M0P beside M0PK
     *  stays held (the one-letter calls are the classic cut-short ones). 63 holds released, 62 of them heard by UberSDR too. */
    bool glueOnLocked_(const std::string& call, const std::string& w) const {
        if (suffixLetters(call) < 2) return false;
        if ((scp_ && scp_(w)) || (checked_ && checked_(w))) return false;
        if (w.compare(0, call.size(), call) == 0) {
            const std::string x = w.substr(call.size());
            return x == "K" || x == "KN" || x == "DX" || x == "AR" || x == "BK";
        }
        return w.size() == call.size() + 2 && w.compare(0, 2, "DE") == 0;
    }
    void trimLocked_(double now) {
        while (!words_.empty() && words_.front().t < now - kTruncBeforeS - kHoldShortS - 60) words_.pop_front();
        if (hist_.size() > 20000) hist_.clear();
    }
    void drainLocked_(double now, std::vector<Spot>& out) {
        for (size_t i = 0; i < held_.size();) {
            if (held_[i].due > now) { ++i; continue; }
            const Spot s = held_[i].s; const double due = held_[i].due;
            held_.erase(held_.begin() + (long)i);
            bool cut = false;
            for (const auto& w : words_) {
                if (w.t < s.utc - kTruncBeforeS || w.t > due) continue;
                if (std::fabs(w.hz - s.rfHz) > kTruncHz) continue;
                if (truncOf(s.call, w.w) && !glueOnLocked_(s.call, w.w)) { cut = true; logLocked_(s, ("trunc:" + w.w).c_str()); break; }
            }
            if (!cut) { logLocked_(s, "send"); out.push_back(s); }
        }
        if (held_.size() > 5000) held_.erase(held_.begin(), held_.begin() + 1000);   // ★ bounded whatever happens
    }
    void emit_(const std::vector<Spot>& out) {
        Release r; { std::lock_guard<std::mutex> l(m_); r = release_; }
        if (r) for (const auto& s : out) r(s);
    }
    void logLocked_(const Spot& s, const char* verdict) {
        if (dir_.empty()) return;
        const time_t t = (time_t)s.utc; struct tm g{}; gmtime_r(&t, &g);
        char name[32]; std::snprintf(name, sizeof name, "/%04d%02d%02d.tsv", g.tm_year + 1900, g.tm_mon + 1, g.tm_mday);
        const std::string path = dir_ + name;
        if (path != logPath_) {
            if (log_) std::fclose(log_);
            log_ = std::fopen(path.c_str(), "a"); logPath_ = path; logBytes_ = 0;
            pruneLocked_(s.utc);
        }
        if (!log_ || logBytes_ > (32u << 20)) return;   // ★ 32 MB a day at most
        const int n = std::fprintf(log_, "%.0f\t%s\t%s\t%s\t%.0f\t%d\t%s\n", s.utc, s.mode.c_str(), s.call.c_str(), s.how.c_str(), s.rfHz, s.snr, verdict);
        if (n > 0) logBytes_ += (size_t)n;
        std::fflush(log_);
    }
    void pruneLocked_(double now) {
        for (int k = 14; k < 40; ++k) {
            const time_t t = (time_t)now - (time_t)k * 86400; struct tm g{}; gmtime_r(&t, &g);
            char name[32]; std::snprintf(name, sizeof name, "/%04d%02d%02d.tsv", g.tm_year + 1900, g.tm_mon + 1, g.tm_mday);
            std::remove((dir_ + name).c_str());
        }
    }
    mutable std::mutex m_;
    Pred scp_, checked_;
    Release release_;
    std::deque<Word> words_;
    std::vector<Held> held_;
    std::unordered_map<std::string, std::deque<std::pair<double, double>>> hist_;
    std::string dir_, logPath_;
    FILE* log_ = nullptr;
    size_t logBytes_ = 0;
};

inline Gate& shared() { static Gate* g = new Gate(); return *g; }

}}  // namespace vibe::cwgate
