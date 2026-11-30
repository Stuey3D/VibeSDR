// vibe_skim_live.h — ★★ V12 2026-11-30 THE LIVE CW / RTTY SKIMMER VIEW (Stuart: "when in live cw/rtty the list switches …
// to a live view that is simply the cw/rtty skimmer view in that list box" — "keep the main list and map to the confirmed
// spots and the live to the cw/rtty being decoded").
//
// Every CW / RTTY skimmer run in this process (background decoding's and a listener's) already builds its signal list once
// a second when it changed (vibe_cw_run.h / vibe_rtty_skim_run.h sendList — the decoder box's skimmer view). Each list's
// "data" object is kept here, by its host, and GET /vibeserver/skimlive.json returns the fresh ones:
//   {"v":1,"t":<ms>,"lists":[{"kind":"cw","band":"40m", …the list's data (centre, width, signals[…])…}]}
// ★ Bounded: one list per host+kind (≤ 60 signals each, their text already capped by the runs), dropped when its run ends,
//   older than kFreshMs never answered. Text came off the air: the runs already whitelisted it to printable ASCII and
//   escaped it for JSON. No listener data in it.
#pragma once
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <utility>

namespace vibe::skimlive {

constexpr int64_t kFreshMs = 30000;   // a list is re-sent only when it changed: a quiet band's stays this long

struct Entry { std::string kind, band, data; int64_t ms = 0; };

class Registry {
public:
    /** A run's list frame ({"type":"cw_signals"|"rtty_signals","data":{…}}) — kept as its data object. Others ignored. */
    void put(const void* owner, const char* kind, const std::string& band, const std::string& frame, int64_t nowMs) {
        const size_t at = frame.find("\"data\":");
        if (at == std::string::npos || frame.size() < at + 9 || frame.back() != '}') return;
        std::string data = frame.substr(at + 7, frame.size() - (at + 7) - 1);   // {…} without the frame's closing brace
        if (data.empty() || data.front() != '{') return;
        std::lock_guard<std::mutex> lk(m_);
        Entry& e = map_[{ owner, kind }];
        e.kind = kind; e.band = band; e.data = std::move(data); e.ms = nowMs;
    }
    void drop(const void* owner) {
        std::lock_guard<std::mutex> lk(m_);
        for (auto it = map_.begin(); it != map_.end();) it = it->first.first == owner ? map_.erase(it) : std::next(it);
    }
    std::string json(int64_t nowMs) {
        std::string o = "{\"v\":1,\"t\":" + std::to_string((long long)nowMs) + ",\"lists\":[";
        bool first = true;
        std::lock_guard<std::mutex> lk(m_);
        for (auto it = map_.begin(); it != map_.end();) {
            if (nowMs - it->second.ms > 4 * kFreshMs) { it = map_.erase(it); continue; }   // a run that never said goodbye
            const Entry& e = it->second;
            if (nowMs - e.ms <= kFreshMs && e.data.size() > 2) {
                if (!first) o += ',';
                first = false;
                // {"kind":"cw","band":"40m", + the data's own fields
                o += "{\"kind\":\"" + e.kind + "\",\"band\":\"" + e.band + "\"," + e.data.substr(1);
            }
            ++it;
        }
        o += "]}";
        return o;
    }
private:
    std::mutex m_;
    std::map<std::pair<const void*, std::string>, Entry> map_;
};

inline Registry& shared() { static Registry r; return r; }

} // namespace vibe::skimlive
