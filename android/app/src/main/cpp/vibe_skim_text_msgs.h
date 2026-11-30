// vibe_skim_text_msgs.h — ★★ V12 2026-11-30 THE CW / RTTY SKIMMERS' TEXT AS MESSAGES (Stuart: "also can we show the cw/rtty
// live messages in this list too?"). The AMATEUR map's MESSAGES tab (vibe_digi_msglog.h) held only the skimmers' SPOTS
// (call, band, SNR, "CQ"/"TEST"); this turns what each signal actually SENT into messages beside FT8's.
//
// ★ HOW: each skimmer lists its signals once a tick (id, the call spotted on it, its recent text — a bounded tail). The new
//   text since the last tick is found by OVERLAP (the previous text's last 24 characters located in the new one) — the
//   skimmers' character counters mean different things (CW counts valid characters, RTTY counts words), the text itself
//   is the common ground. A repeated run ("CQ CQ CQ …") can make a few characters look already seen: a message may lose
//   a repeat, it never doubles one.
// ★ A MESSAGE ENDS when the signal pauses (kIdleMs with nothing new), when it goes, or at kMsgChars (cut at a space).
// ★ CONFIRMED OR NOT: a message from a signal with a callsign spotted on it (the skimmer's own two-hearing rule, and the
//   host's false-call judge) is CONFIRMED, under that call. Text from a signal with no call is still kept, UNCONFIRMED
//   (Stuart: "maybe a toggle in that selection to view live cw/rtty including unconfirmed") — the list shows those only
//   when its UNCONFIRMED toggle is on. Noise makes E and T: a message needs kMinAlnum letters or digits (unconfirmed
//   kMinAlnumUnconf — there is no call to vouch for it).
// ★ RTTY's "[45 baud / 170 Hz / Reverse]" settings marks are the skimmer's, not the station's — taken out.
// ★ Bounded: at most kMaxSignals tracked; a signal unseen for kForgetMs is forgotten. Printable ASCII only.
#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>

namespace vibe {

class SkimTextMsgs {
public:
    static constexpr size_t kMsgChars = 120;      ///< one message's longest (an over is cut at a space before this)
    static constexpr int64_t kIdleMs = 5000;      ///< a pause this long ends a message
    static constexpr int64_t kForgetMs = 60000;   ///< a signal unseen this long is forgotten
    static constexpr size_t kMaxSignals = 512;
    static constexpr int kMinAlnum = 4;
    static constexpr int kMinAlnumUnconf = 10;

    /** call ("" = unconfirmed), RF Hz, SNR dB, the text — one finished message. */
    using Emit = std::function<void(const std::string&, double, float, const std::string&)>;

    /** One signal as listed this tick. */
    void see(int id, bool active, const std::string& call, const std::string& text, double rfHz, float snrDb, int64_t nowMs, const Emit& emit) {
        auto it = sig_.find(id);
        if (it == sig_.end()) {
            if (sig_.size() >= kMaxSignals) return;
            it = sig_.emplace(id, Sig()).first;
            it->second.prev = text;          // ★ what it decoded before we started watching is history, not a new message
            it->second.seenMs = it->second.newMs = nowMs;
        }
        Sig& s = it->second;
        s.seenMs = nowMs;
        if (!call.empty()) s.call = call;
        if (std::isfinite(rfHz) && rfHz > 0) s.hz = rfHz;
        if (std::isfinite(snrDb)) s.snr = snrDb;
        const std::string add = fresh(s.prev, text);
        s.prev = text;
        if (!add.empty()) {
            appendClean(s.buf, add);
            if (!s.buf.empty()) s.newMs = nowMs;
        }
        while (s.buf.size() >= kMsgChars) cutOne(s, emit);
        if (!active || nowMs - s.newMs >= kIdleMs) finish(s, emit);
    }
    /** After a tick's signals: the gone ones finish, the long-unseen ones are forgotten. */
    void sweep(int64_t nowMs, const Emit& emit) {
        for (auto it = sig_.begin(); it != sig_.end();) {
            Sig& s = it->second;
            if (nowMs - s.seenMs >= kIdleMs) finish(s, emit);
            if (nowMs - s.seenMs >= kForgetMs) it = sig_.erase(it); else ++it;
        }
    }
    void clear() { sig_.clear(); }
    size_t tracked() const { return sig_.size(); }

    /** The text added since `prev` (exposed for the tests). */
    static std::string fresh(const std::string& prev, const std::string& cur) {
        if (cur.empty() || cur == prev) return std::string();
        if (prev.empty()) return cur;
        const size_t k = std::min<size_t>(24, prev.size());
        const std::string tail = prev.substr(prev.size() - k);
        const size_t at = cur.rfind(tail);
        if (at != std::string::npos) return cur.substr(at + k);
        // ★ no overlap: the tail scrolled out entirely between two ticks (a fast burst), or the text was replaced — all new
        return cur;
    }

private:
    struct Sig { std::string prev, buf, call; double hz = 0; float snr = 0; int64_t seenMs = 0, newMs = 0; };
    std::unordered_map<int, Sig> sig_;

    static void appendClean(std::string& buf, const std::string& add) {
        bool inMark = false;
        for (char c : add) {
            const unsigned char u = (unsigned char)c;
            if (c == '[') { inMark = true; continue; }       // ★ RTTY's settings mark (and nothing a station sends in RTTY's ITA2)
            if (inMark) { if (c == ']') inMark = false; continue; }
            if (u == '\n' || u == '\r' || u == '\t' || u == ' ') { if (!buf.empty() && buf.back() != ' ') buf.push_back(' '); continue; }
            if (u < 0x20 || u >= 0x7f) continue;
            buf.push_back(c);
        }
    }
    static int alnum(const std::string& t) { int n = 0; for (char c : t) if (std::isalnum((unsigned char)c)) ++n; return n; }
    static std::string trim(const std::string& t) {
        size_t a = t.find_first_not_of(' '), b = t.find_last_not_of(' ');
        return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
    }
    void cutOne(Sig& s, const Emit& emit) {
        size_t cut = s.buf.rfind(' ', kMsgChars);
        if (cut == std::string::npos || cut < kMsgChars / 2) cut = kMsgChars;
        const std::string one = trim(s.buf.substr(0, cut));
        s.buf.erase(0, std::min(s.buf.size(), cut + (cut < s.buf.size() && s.buf[cut] == ' ' ? 1 : 0)));
        out(s, one, emit);
    }
    static void out(const Sig& s, const std::string& one, const Emit& emit) {
        if (emit && alnum(one) >= (s.call.empty() ? kMinAlnumUnconf : kMinAlnum)) emit(s.call, s.hz, s.snr, one);
    }
    void finish(Sig& s, const Emit& emit) {
        if (s.buf.empty()) return;
        while (s.buf.size() >= kMsgChars) cutOne(s, emit);
        const std::string one = trim(s.buf);
        s.buf.clear();
        out(s, one, emit);
    }
};

} // namespace vibe
