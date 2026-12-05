// vibe_usb_link.h — ★★★ b101 ONE RULE FOR "THIS USB LINK → THESE RATES → THESE WORDS" (Stuart 12-05: "RX888 offer
// limited rates same for the B210 and other USB 3 WideBand SDR's").
//
// A wideband radio built for USB 3 (the RX888 MkII, the Ettus USRP B2xx) still works on a USB 2 port, but only at the
// rates a USB 2 link can carry. Before b101 the RX888 was refused on USB 2 and the USRP's cap was said only in the
// journal. Now both:
//   1. ask libusb what speed the radio linked at (after its firmware has re-enumerated it — a bootloader is always USB 2);
//   2. offer only the rates whose byte rate fits that link (plan());
//   3. say so — the link, why the rate is limited, and what to do (each radio words its own sentence from the plan);
//   4. never drop samples silently: a DropJudge watches the radio's own drop counters and its delivered sample rate,
//      and when the link cannot carry the chosen rate the server steps down to the next rate (stepDown()) and says so.
//      The step is remembered beside the config (writeCap / readCap) for this link and this saved rate only, so moving
//      the radio to USB 3 or choosing another rate in Setup forgets it.
//
// Header-only and free of libusb.h — the speed is libusb's enum as an int — so vibeserver/test-rx888.cpp drives every
// value. Radio-specific words (the RX888's alias warning, the B210's power note) live with each radio's caps.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace vibe {
namespace usblink {

/** libusb_speed as an int: 0 unknown, 1 low (1.5 Mb/s), 2 full (12 Mb/s), 3 high (480 Mb/s, USB 2),
 *  4 super (5 Gb/s), 5 super-plus (10 Gb/s), 6 super-plus x2 (20 Gb/s). */
enum Speed : int { kUnknown = 0, kLow = 1, kFull = 2, kHigh = 3, kSuper = 4, kSuperPlus = 5, kSuperPlusX2 = 6 };

inline const char* speedName(int s) {
    switch (s) { case kLow: return "USB 1.1 low speed"; case kFull: return "USB 1.1"; case kHigh: return "USB 2";
                 case kSuper: return "USB 3 (5 Gb/s)"; case kSuperPlus: return "USB 3 (10 Gb/s)"; case kSuperPlusX2: return "USB 3 (20 Gb/s)";
                 default: return "unknown"; }
}
/** Below USB 3 (and known). */
inline bool slow(int s) { return s > kUnknown && s < kSuper; }

/** ★ WHAT A LINK CARRIES, SUSTAINED, as bulk IN to one device — the figure the rates are judged against.
 *   · USB 2: 480 Mb/s on the wire, ~53 MB/s theoretical bulk (UHD's own b200 figure), ~35–40 MB/s in practice on a real
 *     host with other devices on the bus. 35 MB/s is the budget: a rate that only fits the theoretical figure is a rate
 *     that drops samples the first time a mouse or a disk shares the controller.
 *   · USB 3 5 Gb/s: ~400 MB/s practical; 350 is used (the RX888's 259 MB/s at 129.6 MS/s fits, as it does on real hosts).
 *   · USB 1.1: ~1 MB/s — nothing wideband fits.
 *  0 = unknown (the caller decides: allowed, unverified). */
constexpr double kHighSpeedBytesPerSec = 35e6;
inline double budgetBytesPerSec(int s) {
    switch (s) { case kLow: return 0.15e6; case kFull: return 1.0e6; case kHigh: return kHighSpeedBytesPerSec;
                 case kSuper: return 350e6; case kSuperPlus: return 700e6; case kSuperPlusX2: return 1400e6;
                 default: return 0; }
}
inline bool fits(double rateHz, double bytesPerSample, int s) {
    const double b = budgetBytesPerSec(s);
    return b > 0 && rateHz * bytesPerSample <= b + 0.5;
}
/** The share of the link a rate uses (0 when the speed is unknown). */
inline double linkShare(double rateHz, double bytesPerSample, int s) {
    const double b = budgetBytesPerSec(s);
    return b > 0 ? rateHz * bytesPerSample / b : 0;
}

/** ★ THE PLAN FOR ONE RADIO ON ONE LINK.
 *  `full`    — the rates it is offered on a link fast enough for them (default first);
 *  `reduced` — the rates it falls back to on a slow link when none of `full` fits (default = the first that fits);
 *  `bytesPerSample` — what one sample costs on the wire (RX888: 2, one int16 real; USRP sc16: 4, I + Q).
 *  → `rates` the ones to offer, in the radio's order; `limited` = a slow link took rates away; `ok` false = nothing fits
 *    (refuse, with the radio's own sentence). Unknown speed = `full`, unverified (`checked` false): refusing a radio that
 *    may well be on USB 3 would be worse than the drop counters that would then say so. */
struct Plan {
    bool ok = true;
    bool checked = true;
    bool limited = false;
    int speed = kUnknown;
    std::vector<double> rates;
};
inline Plan plan(int s, const std::vector<double>& full, const std::vector<double>& reduced, double bytesPerSample) {
    Plan p; p.speed = s;
    if (s <= kUnknown) { p.checked = false; p.rates = full; return p; }
    for (double r : full) if (fits(r, bytesPerSample, s)) p.rates.push_back(r);
    if (!p.rates.empty()) { p.limited = slow(s) && p.rates.size() < full.size(); return p; }
    for (double r : reduced) if (fits(r, bytesPerSample, s)) p.rates.push_back(r);
    p.limited = true;
    p.ok = !p.rates.empty();
    return p;
}
/** Only the rates at or below a cap (a step-down remembered for this link); `cap` 0 = none. Never empties the list:
 *  a cap below every rate leaves the lowest. */
inline std::vector<double> capped(const std::vector<double>& rates, double cap) {
    if (!(cap > 0)) return rates;
    std::vector<double> o;
    for (double r : rates) if (r <= cap + 0.5) o.push_back(r);
    if (o.empty() && !rates.empty()) o.push_back(*std::min_element(rates.begin(), rates.end()));
    return o;
}
/** ★ THE RATE TO RUN: the one asked for if it is offered; else the highest offered below it (a USB 2 link asked for
 *  64.8 MS/s runs the highest reduced rate); else the list's default (its first: a USB 3 link asked for a reduced rate
 *  saved on USB 2 runs the normal default). 0 = nothing offered. */
inline double pick(const std::vector<double>& rates, double asked) {
    if (rates.empty()) return 0;
    for (double r : rates) if (std::fabs(r - asked) < 1.0) return r;
    double best = 0;
    for (double r : rates) if (r < asked && r > best) best = r;
    return best > 0 ? best : rates.front();
}
/** The next offered rate below `current`, 0 if there is none. */
inline double stepDown(const std::vector<double>& rates, double current) {
    double best = 0;
    for (double r : rates) if (r < current - 0.5 && r > best) best = r;
    return best;
}
/** ★ IS THIS RATE BOUND BY THE LINK? Over half of a slow link's budget. A drop below that is the host's or the
 *  converter's business (CPU, a stalled thread), not the cable's — stepping the rate down again would only shrink the
 *  span without curing it, so the server says so instead. */
inline bool linkBound(double rateHz, double bytesPerSample, int s) {
    return slow(s) && linkShare(rateHz, bytesPerSample, s) > 0.5;
}

/** ★★★ b101 WHAT TO DO WHEN THE JUDGE FIRES — AN OWNER'S CHOICE (Stuart 12-05: "Make it a setting if a SDR drops samples
 *  at the set rate do you want it to drop to a lower rate automatically?" … "Make it an owner toggle").
 *  The Setup page's per-radio `autoStepDown` (RX888 / USRP only — the radios with a rate ladder judged here), OFF by
 *  default: a step-down restarts the radio for a few seconds for every listener, so it never happens by surprise.
 *    · kStep         — the owner opted in and a lower rate exists: remember it (the cap file) and restart there. On ANY
 *                      link: on USB 3 (or a USB 2 rate below the link-bound share) a lower rate cures a busy host too,
 *                      so the link-bound test of the first b101 cut no longer gates an opted-in step.
 *    · kAdvise       — a lower rate exists but the owner has not opted in: never restart; SAY it (the radio's hwinfo /
 *                      Setup card) and log it — "a lower rate would cure it: choose one, or tick the box".
 *    · kNothingLower — already at the lowest offered rate: said, never hidden; nothing restarts either way.
 *  Pure: test-rx888 / test-usrp-caps drive every branch. */
enum class DropAction { kStep, kAdvise, kNothingLower };
struct DropDecision { DropAction action = DropAction::kNothingLower; double toHz = 0; };
inline DropDecision onDrops(bool autoStepDown, const std::vector<double>& offered, double currentHz) {
    DropDecision d;
    d.toHz = stepDown(offered, currentHz);
    if (!(d.toHz > 0)) { d.toHz = 0; d.action = DropAction::kNothingLower; return d; }
    d.action = autoStepDown ? DropAction::kStep : DropAction::kAdvise;
    return d;
}
/** ★ The words when the owner has NOT opted in (kAdvise) — one sentence, plain ASCII (hwinfo JSON, the status file).
 *  `what` names the radio ("It"), `why` what the judge saw. */
inline std::string adviseNote(double currentHz, double lowerHz, const std::string& why);

/** ★★ "NEVER SILENTLY DROP SAMPLES" — THE JUDGE. Fed about once a second with the radio's cumulative drop count (buffers
 *  lost: USB errors + the converter's oldest-dropped), its cumulative sample count and the rate it runs at. Fires ONCE
 *  (until reset) when the stream is losing samples:
 *    · `maxEvents` or more drop events inside `windowS`, or
 *    · fewer than `minDeliveredPct` % of the expected samples over the last `rateWindowS` (the FX3 / AD9361 overflowing
 *      inside the radio shows up as samples that never arrive — no error is reported for them).
 *  Nothing is judged for `settleS` after a (re)start: the first second of a stream is the radio filling its buffers.
 *  A gap in feeding (paused radio, a release while idle) or a counter that went backwards (a reopen) starts again.
 *  Once fired it stays fired until reset() (the caller resets it when the radio stops being judged, or the owner's
 *  setting changes) — but it keeps reporting short seconds (shortSamples) for the health pill. */
struct DropJudge {
    double settleS = 20, windowS = 60, rateWindowS = 10, minDeliveredPct = 98.0;
    int maxEvents = 3;
    /** ★★ b101 A SHORT SECOND, for the health pill's USB slot (Stuart 12-05: "warn users SDR is dropping samples with a
     *  breathing USB icon in the health card"). An RX888's FIFO overflowing inside the radio loses samples with NO buffer
     *  counted — the judge's under-delivery case — and nothing else would light the slot. After settling, every feed
     *  whose own interval (≥ 0.5 s) delivered fewer than `tickPct` % of the rate sets `shortSamples` (how many were
     *  missing; 0 otherwise), fired or not, so the caller counts it as one reported hole (noteUsbDrop): sustained
     *  under-delivery = one a second = UsbWatch's CRIT (≥ 60 a minute), the breathing icon. 95 % per tick, not 98: one
     *  512 KB transfer is 32 ms at 8.1 MS/s, so a whole second legitimately wobbles by ~3 %. */
    double tickPct = 95.0;
    uint64_t shortSamples = 0;
    std::string why;   // what it saw, in words, when it fired

    void reset() { started_ = false; fired_ = false; events_.clear(); why.clear(); shortSamples = 0; }
    bool fired() const { return fired_; }
    bool feed(double t, uint64_t drops, uint64_t samples, double rateHz) {
        shortSamples = 0;
        if (!started_ || t - lastT_ > 3.0 || drops < lastDrops_ || samples < lastSamples_ || rateHz != rate_) {
            started_ = true; t0_ = t; lastT_ = t; lastDrops_ = drops; lastSamples_ = samples; rate_ = rateHz;
            events_.clear(); winT_ = t; winSamples_ = samples;
            return false;
        }
        const uint64_t newDrops = drops - lastDrops_;
        const double dt = t - lastT_;
        const uint64_t got = samples - lastSamples_;
        lastT_ = t; lastDrops_ = drops; lastSamples_ = samples;
        if (t - t0_ < settleS) { winT_ = t; winSamples_ = samples; return false; }
        if (dt >= 0.5 && rateHz > 0) {
            const double want = dt * rateHz;
            if ((double)got < want * tickPct / 100.0) shortSamples = (uint64_t)(want - (double)got);
        }
        if (fired_) return false;
        if (newDrops) events_.push_back({ t, newDrops });
        while (!events_.empty() && t - events_.front().t > windowS) events_.erase(events_.begin());
        uint64_t inWindow = 0; for (const auto& e : events_) inWindow += e.n;
        if ((int)inWindow >= maxEvents) {
            char b[160]; std::snprintf(b, sizeof b, "%llu buffers were lost in the last minute", (unsigned long long)inWindow);
            why = b; fired_ = true; return true;
        }
        if (t - winT_ >= rateWindowS) {
            const double want = (t - winT_) * rateHz;
            const double pct = want > 0 ? 100.0 * (double)(samples - winSamples_) / want : 100.0;
            winT_ = t; winSamples_ = samples;
            if (pct < minDeliveredPct) {
                char b[160]; std::snprintf(b, sizeof b, "only %.1f %% of the samples arrived over %.0f s", pct, rateWindowS);
                why = b; fired_ = true; return true;
            }
        }
        return false;
    }
private:
    struct Ev { double t; uint64_t n; };
    bool started_ = false, fired_ = false;
    double t0_ = 0, lastT_ = 0, winT_ = 0, rate_ = 0;
    uint64_t lastDrops_ = 0, lastSamples_ = 0, winSamples_ = 0;
    std::vector<Ev> events_;
};

/** ★ THE REMEMBERED STEP-DOWN, beside the config — one small file per radio:
 *    "<capHz> <fromHz> <linkSpeed> <savedRate>\n"
 *  It applies only while the radio is on the SAME link speed and the owner's saved rate is the SAME one it was made
 *  under; anything else = it is forgotten (readCap returns 0 and removes the file). */
struct Cap { double capHz = 0, fromHz = 0; int speed = 0; double savedRate = 0; };
inline bool writeCap(const std::string& path, const Cap& c) {
    if (path.empty()) return false;
    const std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "w");
    if (!f) return false;
    std::fprintf(f, "%.0f %.0f %d %.0f\n", c.capHz, c.fromHz, c.speed, c.savedRate);
    const bool ok = std::fclose(f) == 0;
    if (!ok || std::rename(tmp.c_str(), path.c_str()) != 0) { std::remove(tmp.c_str()); return false; }
    return true;
}
inline Cap readCap(const std::string& path, int speed, double savedRate) {
    Cap c;
    if (path.empty()) return c;
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return c;
    double cap = 0, from = 0, saved = 0; int sp = 0;
    const int n = std::fscanf(f, "%lf %lf %d %lf", &cap, &from, &sp, &saved);
    std::fclose(f);
    if (n != 4 || !(cap > 0) || sp != speed || std::fabs(saved - savedRate) > 1.0) { std::remove(path.c_str()); return Cap{}; }
    c.capHz = cap; c.fromHz = from; c.speed = sp; c.savedRate = saved;
    return c;
}
/** ★ b101 the cap file read BEFORE the link speed is known (the USRP: UHD tells the speed only at open). Forgotten (removed)
 *  only when the owner's saved rate differs; the caller applies it only on the speed it records (usrpcaps::linkCapApplies),
 *  so on another link it simply does not apply until a step there replaces it. */
inline Cap readCapAnySpeed(const std::string& path, double savedRate) {
    Cap c;
    if (path.empty()) return c;
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return c;
    double cap = 0, from = 0, saved = 0; int sp = 0;
    const int n = std::fscanf(f, "%lf %lf %d %lf", &cap, &from, &sp, &saved);
    std::fclose(f);
    if (n != 4 || !(cap > 0) || std::fabs(saved - savedRate) > 1.0) { std::remove(path.c_str()); return Cap{}; }
    c.capHz = cap; c.fromHz = from; c.speed = sp; c.savedRate = saved;
    return c;
}
/** "16.2" / "8.1" / "4.05" — a rate in MS/s, no trailing zeros. */
inline std::string msps(double hz) {
    char b[32]; std::snprintf(b, sizeof b, "%.3f", hz / 1e6);
    std::string s = b;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

inline std::string adviseNote(double currentHz, double lowerHz, const std::string& why) {
    return std::string("It is losing samples at ") + msps(currentHz) + " MS/s"
         + (why.empty() ? std::string() : " (" + why + ")")
         + ". A lower rate (" + msps(lowerHz) + " MS/s) would cure it - choose one above, or tick 'If this radio drops "
           "samples at the set rate, drop to a lower rate automatically'.";
}

}  // namespace usblink
}  // namespace vibe
