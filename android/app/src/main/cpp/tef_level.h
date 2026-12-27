// tef_level.h — a TEF's LINE-IN LEVEL: the AUTO SETUP's sum (from the FM scan's measured stations) and the AUDIO CLIPPING
// PROTECTION's state machine. Pure: no ALSA, no clocks, no threads — the shim feeds it numbers (local_sdr_shim.cpp, the TEF
// block) and applies what it answers to the card's CAPTURE VOLUME (tef_onboard.h captureFind / mixerSet). Tested by
// vibeserver/test-tef-level.cpp with simulated peak sequences.
//
// ★★★ STUART'S DESIGN (12-08, tef_line_in_auto_level_plan.md):
//  • AUDIO LEVEL ≠ SIGNAL STRENGTH. Heart is the strongest signal on his band; Flex's AUDIO is 2 dB hotter. So the level
//    comes from the audio each station SENDS, measured during the scan's dwell on it — never from dBf.
//  • THE MIDDLE (MEDIAN) STATION's peaks sit at the −9 dBFS TARGET (was −6 until 12-24); the LOUDEST may go above that but stays under the CEILING —
//    and the ceiling wins when the two disagree. (12-10: his rig was set by hand from FLEX FM, the most compressed and
//    loudest audio on the band, so every other station sat too quiet; this is the sum that fixes it.) ★★ A MEDIAN, NOT A
//    MEAN (Stuart 12-10: would Flex skew the average up? — yes: a mean of the peaks is pulled toward one loud flat
//    station, and a band of 3–4 locals feels it). The sorted peaks' middle one; an even count, the mean of the middle two.
//  • PROTECTION IS TEMPORARY and never pumps: one step down at once on a near-clip, HOLD while the audio is still loud,
//    back up in small steps a few seconds apart only after a quiet minute, and a RETUNE puts the set level back at once.
//    It is a guard on the hardware level — NOT an AGC (no second compressor: the VU and the analyser must keep moving)
//    and NOT NR (TEF NR runs in each listener's client, never on the server).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <string>
#include <vector>

namespace teflevel {

// ── the numbers ──────────────────────────────────────────────────────────────────────────────────────────────────────
/** ★★ 12-24 −9, was −6 (Stuart): the scan set his rig +8 dB from a −6 target, and the heavily processed locals (Smooth,
 *  104.0/104.4/104.6) hit 0 dBFS on bass 15 times in 6 h — clipped in the card, before anything could stop it. By ear and the
 *  meter the right level was +5 dB (music in the green, peaks just into the yellow): 3 dB lower, so the target is −9. The
 *  scan's few seconds on a station hear its music, not its loudest bass hits. */
constexpr double kTargetDbfs = -9.0;    ///< the AVERAGE station's peak
/** ★★★ THE CEILING for the LOUDEST station's measured peak: just below 0 dBFS (Stuart 12-10: "I thought we were doing an
 *  average which would allow flex to be a touch louder so that the other stations would gain"). The MEDIAN reaches the
 *  −6 target and Flex sits above it, up to −1 dBFS. ✗ A first cut put the ceiling under a −3 protection trigger: the
 *  middle station then stopped short of the target, held down by Flex — the very complaint. So the PROTECTION is a true
 *  near-clip (> −0.5 dBFS), above the ceiling: it answers what the scan did not hear, never the level the scan chose. */
constexpr double kGuardTriggerDbfs = -0.5;
constexpr double kCeilingDbfs = -1.0;
static_assert(kCeilingDbfs < kGuardTriggerDbfs, "the loudest station the scan sets must not trip the protection");
constexpr int kMinStations = 3;         ///< ★ 12-10 fewer measured (a stopped or one-range run): no level is set — too few to judge by
constexpr double kSilentDbfs = -45.0;   ///< a station peaking under this sent no programme worth measuring (a dead carrier)
constexpr double kClipDbfs = -0.3;      ///< a measured peak here is a clipped one: its real level is unknown (≥ this)

// ── the AUTO SETUP's sum ─────────────────────────────────────────────────────────────────────────────────────────────
/** One station as the scan heard it: its audio peak over the measuring window, and the capture level (dB) it was heard at.
 *  `peakDbfs − gainDb` is the station's own loudness, whatever the level was then — so the scan may lower the level
 *  mid-way (a clip) and every station still counts on the same scale. */
struct StationPeak {
    int khz = 0;
    std::string ps;            ///< the station's name if RDS gave one, else ""
    double peakDbfs = -140.0;
    double gainDb = 0.0;       ///< the capture volume's dB when measured
    double src() const { return peakDbfs - gainDb; }
    bool clipped() const { return peakDbfs >= kClipDbfs; }
};

struct Plan {
    bool ok = false;
    std::string why;           ///< when !ok: in words, for the owner
    int used = 0;              ///< stations in the sum (silent ones left out)
    int clipped = 0;           ///< of those, still clipped at the lowest level the scan could reach (a lower bound)
    double midSrc = 0, loudestSrc = 0;   ///< the MEDIAN station (peak − gain), the loudest
    int loudest = -1;          ///< index into the stations given
    double wantDb = 0;         ///< the capture level the sum asked for, before the card's limits and steps
    double gainDb = 0;         ///< the level chosen: on the card's step, inside its range
    double gainWasDb = 0;      ///< the level before the scan
    bool ceilingWon = false;   ///< the loudest station held the level down (below the median's target)
    bool atTop = false, atBottom = false;   ///< the card ran out of range
    double midAfter = 0, loudestAfter = 0;  ///< where the middle (median) and the loudest station now peak (dBFS)
    double deltaDb() const { return gainDb - gainWasDb; }
};

/** The station name in words: its PS, else its frequency. */
inline std::string stationName(int khz, const std::string& ps) {
    std::string p = ps;
    while (!p.empty() && p.back() == ' ') p.pop_back();
    while (!p.empty() && p.front() == ' ') p.erase(0, 1);
    if (!p.empty()) return p;
    char b[32];
    if (khz >= 30000) std::snprintf(b, sizeof b, "%.2f MHz", khz / 1000.0);
    else std::snprintf(b, sizeof b, "%d kHz", khz);
    std::string s = b;
    if (khz >= 30000 && s.size() > 5 && s[s.size() - 5] == '0') s.erase(s.size() - 5, 1);   // 96.10 MHz → 96.1 MHz
    return s;
}

/** ★★ THE SUM. `minDb`/`maxDb`/`stepDb` are the capture volume's own (its dB scale); `gainWasDb` where it stands now. */
inline Plan solve(const std::vector<StationPeak>& st, double gainWasDb, double minDb, double maxDb, double stepDb) {
    Plan p;
    p.gainWasDb = gainWasDb;
    std::vector<double> srcs;
    for (size_t i = 0; i < st.size(); ++i) {
        const StationPeak& s = st[i];
        if (!std::isfinite(s.peakDbfs) || s.peakDbfs < kSilentDbfs) continue;
        ++p.used;
        if (s.clipped()) ++p.clipped;
        srcs.push_back(s.src());
        if (p.loudest < 0 || s.src() > p.loudestSrc) { p.loudest = (int)i; p.loudestSrc = s.src(); }
    }
    if (!p.used) { p.why = "No station with programme audio was heard \xE2\x80\x94 is the receiver's line-out wired to this input, and its volume up?"; return p; }
    if (!(stepDb > 0) || !(maxDb >= minDb)) { p.why = "This card's capture level has no dB scale to set."; return p; }
    std::sort(srcs.begin(), srcs.end());
    const size_t n = srcs.size();
    p.midSrc = n % 2 ? srcs[n / 2] : (srcs[n / 2 - 1] + srcs[n / 2]) / 2;   // ★ the median: one loud flat station cannot pull it
    if (p.used < kMinStations) {
        char b[200];
        std::snprintf(b, sizeof b, "Only %d station%s with programme audio %s measured â at least %d are needed to set a level, so it was left as it was. "
                      "Tick more of the band and run it again.", p.used, p.used == 1 ? "" : "s", p.used == 1 ? "was" : "were", kMinStations);
        p.why = b;
        return p;
    }
    const double forAvg = kTargetDbfs - p.midSrc, forCeil = kCeilingDbfs - p.loudestSrc;
    p.ceilingWon = forCeil < forAvg;
    p.wantDb = std::min(forAvg, forCeil);
    // ★ onto the card's own steps — nearest, then one down if that put the loudest over the ceiling
    double g = minDb + std::round((p.wantDb - minDb) / stepDb) * stepDb;
    if (g + p.loudestSrc > kCeilingDbfs + 1e-6) g -= stepDb;
    if (g > maxDb + 1e-9) { g = maxDb; p.atTop = true; }
    if (g < minDb - 1e-9) { g = minDb; p.atBottom = true; }
    p.gainDb = g;
    p.midAfter = p.midSrc + g;
    p.loudestAfter = p.loudestSrc + g;
    p.ok = true;
    return p;
}

/** ★★ THE RESULT IN WORDS (the wizard's summary, and the radio's saved note) — the change and WHY it moved (12-10: "level
 *  +4 dB (was set from the loudest station, FLEX FM)"). A level that was set for the loudest station is recognised by that
 *  station having peaked near the target before the scan while the rest sat lower. */
inline std::string summary(const Plan& p, const std::vector<StationPeak>& st) {
    if (!p.ok) return p.why;
    char b[400];
    const double d = p.deltaDb();
    std::string out;
    if (std::fabs(d) < 0.25) out = "Level unchanged";
    else { std::snprintf(b, sizeof b, "Level %+.1f dB", d); out = b; if (out.size() > 3 && out.compare(out.size() - 2, 2, ".0") == 0) out.erase(out.size() - 2); }
    std::string why;
    if (p.loudest >= 0 && p.loudest < (int)st.size()) {
        const StationPeak& L = st[(size_t)p.loudest];
        const double loudWas = L.src() + p.gainWasDb, avgWas = p.midSrc + p.gainWasDb;
        const std::string nm = stationName(L.khz, L.ps);
        if (d > 0.9 && loudWas >= kTargetDbfs - 3.0 && avgWas < kTargetDbfs - 2.0)
            why = "was set from the loudest station, " + nm;
        else if (d > 0.9) { std::snprintf(b, sizeof b, "the middle station peaked at %.0f dBFS", avgWas); why = b; }
        else if (d < -0.9) { std::snprintf(b, sizeof b, "the middle station peaked at %.0f dBFS", avgWas); why = b; }
    }
    if (!why.empty()) out += " (" + why + ")";
    std::snprintf(b, sizeof b, ". The middle station now peaks at %.0f dBFS", p.midAfter);
    out += b;
    if (p.loudest >= 0 && p.loudest < (int)st.size()) {
        std::snprintf(b, sizeof b, "; the loudest, %s, at %.0f dBFS", stationName(st[(size_t)p.loudest].khz, st[(size_t)p.loudest].ps).c_str(), p.loudestAfter);
        out += b;
    }
    if (p.ceilingWon) out += " \xE2\x80\x94 held down by it, so it stays clear of clipping";
    out += ".";
    if (p.atTop) out += " The card's capture is at its top: turn the receiver's own volume up a little and run it again.";
    if (p.atBottom) out += " The card's capture is at its bottom: turn the receiver's own volume down a little and run it again.";
    if (p.clipped) out += " Some audio was still clipping at the lowest level \xE2\x80\x94 turn the receiver's volume down and run it again.";
    return out;
}

// ── the AUDIO CLIPPING PROTECTION ────────────────────────────────────────────────────────────────────────────────────
constexpr double kGuardDownDb = 3.0;      ///< one step down
constexpr double kGuardUpDb = 1.0;        ///< the small steps back up
constexpr double kGuardQuietSecs = 60.0;  ///< no near-clip (at the SET level) for this long before it climbs back
constexpr double kGuardUpEverySecs = 4.0; ///< …a step every few seconds
constexpr double kGuardSettleSecs = 0.5;  ///< after a step down, the next peak is judged at the new level only after this
constexpr double kGuardMaxCutDb = 12.0;
constexpr int kOffenderEvents = 3;        ///< a station triggering it this often…
constexpr int64_t kOffenderWindow = 24 * 3600;   ///< …within this, earns the admin note

struct GuardEvent {
    int64_t utc = 0;
    int khz = 0;
    std::string ps;
    double peakDbfs = 0;   ///< the loudest peak of the event (at the level it was heard at)
    double cutDb = 0;      ///< the deepest it went
};
struct Offender { int khz = 0; std::string ps; int count = 0; int64_t lastUtc = 0; };

class ClipGuard {
public:
    /** `stepDb` = the card's dB per raw step: every cut is a whole number of steps (at least one). */
    void configure(bool on, double stepDb) {
        stepDb_ = stepDb > 0 ? stepDb : 1.0;
        down_ = std::max(stepDb_, std::round(kGuardDownDb / stepDb_) * stepDb_);
        up_ = std::max(stepDb_, std::round(kGuardUpDb / stepDb_) * stepDb_);
        maxCut_ = std::max(down_, std::floor(kGuardMaxCutDb / stepDb_) * stepDb_);
        if (on_ && !on) { cut_ = 0; inEvent_ = false; }
        on_ = on;
    }
    bool on() const { return on_; }
    double cutDb() const { return cut_; }
    /** The station on the dial, for the log's names (a PS arriving after the tune updates it). */
    void station(int khz, const std::string& ps) {
        if (khz != khz_) { khz_ = khz; ps_.clear(); }
        if (!ps.empty()) { ps_ = ps; if (inEvent_ && !events_.empty() && events_.back().khz == khz) events_.back().ps = ps; }
    }
    /** ★ A RETUNE: back to the set level at once — the loud station is gone. @return true if the cut changed. */
    bool retune(int khz, const std::string& ps = std::string()) {
        const bool changed = cut_ != 0;
        cut_ = 0; inEvent_ = false; lastLoud_ = -1e9; lastUp_ = -1e9;
        khz_ = khz; ps_ = ps;
        return changed;
    }
    /** Paused (the auto scan measures the card as it is): the set level, nothing logged. */
    bool pause(bool p) { paused_ = p; if (p && cut_ != 0) { cut_ = 0; inEvent_ = false; return true; } return false; }
    bool paused() const { return paused_; }
    /** ★★ ONE BLOCK OF AUDIO: its peak (dBFS, at the level the card is at NOW) at monotonic time `t` (s).
     *  @return true when the cut changed (the caller sets the card to set level − cutDb()). */
    bool feed(double t, double peakDbfs, int64_t utc) {
        if (!on_ || paused_) return false;
        const bool nearClip = peakDbfs > kGuardTriggerDbfs;
        const double atSet = peakDbfs + cut_;   // what this peak would have been at the SET level
        bool changed = false;
        if (nearClip && t - lastDrop_ >= kGuardSettleSecs && cut_ + down_ <= maxCut_ + 1e-9) {
            // ★ DOWN ONE STEP, AT ONCE
            if (!inEvent_) {
                inEvent_ = true;
                GuardEvent e; e.utc = utc; e.khz = khz_; e.ps = ps_; e.peakDbfs = peakDbfs;
                events_.push_back(e);
                while (events_.size() > 200) events_.pop_front();
            }
            cut_ += down_; lastDrop_ = t; changed = true;
            if (!events_.empty()) { events_.back().cutDb = std::max(events_.back().cutDb, cut_); events_.back().peakDbfs = std::max(events_.back().peakDbfs, peakDbfs); }
        }
        // ★ HOLD while the audio is still loud — judged at the SET level, so the lower level does not fool it into climbing
        //   back mid-song (that climb-and-drop is the pumping an AGC makes)
        if (atSet > kGuardTriggerDbfs) lastLoud_ = t;
        if (!changed && cut_ > 0 && t - lastLoud_ >= kGuardQuietSecs && t - lastUp_ >= kGuardUpEverySecs) {
            cut_ = std::max(0.0, cut_ - up_);
            if (cut_ < 1e-9) { cut_ = 0; inEvent_ = false; }
            lastUp_ = t; changed = true;
        }
        return changed;
    }
    const std::deque<GuardEvent>& events() const { return events_; }
    /** ★ The stations that keep triggering it (≥ kOffenderEvents in the last kOffenderWindow), loudest habit first. */
    std::vector<Offender> offenders(int64_t now) const {
        std::vector<Offender> v;
        for (const auto& e : events_) {
            if (now - e.utc > kOffenderWindow) continue;
            auto it = std::find_if(v.begin(), v.end(), [&](const Offender& o) { return o.khz == e.khz; });
            if (it == v.end()) { v.push_back(Offender{e.khz, e.ps, 0, 0}); it = v.end() - 1; }
            ++it->count; it->lastUtc = std::max(it->lastUtc, e.utc);
            if (!e.ps.empty()) it->ps = e.ps;
        }
        v.erase(std::remove_if(v.begin(), v.end(), [](const Offender& o) { return o.count < kOffenderEvents; }), v.end());
        std::sort(v.begin(), v.end(), [](const Offender& a, const Offender& b) { return a.count > b.count; });
        return v;
    }
    /** The admin's note for one offender (Stuart's words, 12-08). */
    static std::string note(const Offender& o, bool automatic) {
        return stationName(o.khz, o.ps) + " keeps hitting the ceiling \xE2\x80\x94 "
             + (automatic ? "run the FM scan again?" : "set the level a little lower?");
    }
    void clearEvents() { events_.clear(); }

private:
    bool on_ = false, paused_ = false, inEvent_ = false;
    double stepDb_ = 1.0, down_ = kGuardDownDb, up_ = kGuardUpDb, maxCut_ = kGuardMaxCutDb;
    double cut_ = 0, lastDrop_ = -1e9, lastLoud_ = -1e9, lastUp_ = -1e9;
    int khz_ = 0;
    std::string ps_;
    std::deque<GuardEvent> events_;
};

}  // namespace teflevel
