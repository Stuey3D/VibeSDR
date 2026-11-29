// VibeSDR — the Airspy HF+ FIRMWARE RULES: which firmware a radio runs, the rate it runs at, and how much of the
// capture is shown (b100, 2026-11-29). Pure — no libairspyhf, no shim — so vibeserver/test-airspyhf-fw.cpp drives every
// decision here without a radio. airspyhf_source.cpp asks it at open; local_sdr_shim.cpp asks it for the crop.
//
// ★★★ WHY. Airspy's R6.0.0 (2026-11-28, hfplus_changelog.txt) replaced the rate list: "New sample rates with 80%
//     alias-free pass band: 1475, 1024, 768, 650, 512, 256 and 192 ksps." 912 ksps — the old firmware's top rate, and the
//     only rate VibeServer has run an HF+ at since August — is not in it. Run unchanged, an R6 radio would have opened at
//     its new HIGHEST rate (1475 kS/s, ~60 % more front-end CPU than 912) while the old crop table cut it back to 768 kHz
//     shown: the cost of the widest rate and the view of a narrow one.
// ★★★ THE RULE, BY FIRMWARE:
//     • R6 or later: the crop is AIRSPY'S OWN figure — 80 % alias-free, so 10 % off each side, at EVERY rate. The rate is
//       chosen (chooseRate): 1475 kS/s where the benchmark says the host has headroom, 1024 kS/s otherwise, or the
//       owner's pick from the R6 offer (1475 / 1024 / 768).
//     • older, or a version that cannot be read: EXACTLY what shipped before — the radio's top rate, the old per-rate crop
//       table, no choice offered (AGENTS.md: a control that works on one firmware must not appear on the other).
// ★ Nobody here has an R6 unit yet (NickB flashes a spare first). So every guess fails SAFE: an unreadable version is
//   old firmware; a rate list that does not hold the R6 rates falls back to the radio's top rate; no benchmark is the
//   cheaper rate. docs/v12/AIRSPY-HF-R6.md is the hardware check.
#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace vibe {
namespace ahffw {

/** What the radio said about its firmware. `known` = a version number was found in it. */
struct Fw {
    bool known = false;
    int major = 0, minor = 0, patch = 0;
    std::string variant;   ///< "CD" (Discovery, STA709 CD tuner) / "BB" (Dual Port + early Discovery) / "" if none
    std::string raw;       ///< the whole string, printable characters only — what the setup page shows
};

/** ★ "R6.0.0-CD", "R5.0.1-BB", "R3.0.7-CD", a bare "6.0.0", "HF+ R6.0.0-CD", or garbage. The first R<digits>.<digits>
 *  (optionally .<digits>) wins; a bare <digits>.<digits> counts only when the string has no R-form at all. The suffix
 *  after the version ("-CD"/"-BB") is the tuner die, kept as `variant`. ★ Never trusted further than that: the vendored
 *  library copies the reply into a fixed buffer, so the tail can be junk — `raw` keeps printable ASCII only. */
inline Fw parseFw(const std::string& s) {
    Fw f;
    for (char c : s) {
        if (c == '\0') break;
        if (c >= 0x20 && c < 0x7f) f.raw += c;
    }
    while (!f.raw.empty() && f.raw.back() == ' ') f.raw.pop_back();
    while (!f.raw.empty() && f.raw.front() == ' ') f.raw.erase(f.raw.begin());
    if (f.raw.size() > 48) f.raw.resize(48);
    const std::string& r = f.raw;
    auto num = [&](size_t& i, int& out) {
        if (i >= r.size() || !std::isdigit((unsigned char)r[i])) return false;
        long v = 0; size_t n = 0;
        while (i < r.size() && std::isdigit((unsigned char)r[i]) && n < 4) { v = v * 10 + (r[i] - '0'); ++i; ++n; }
        if (i < r.size() && std::isdigit((unsigned char)r[i])) return false;   // 5+ digits: not a version
        out = (int)v;
        return true;
    };
    auto tryAt = [&](size_t i) {
        int a = 0, b = 0, c = 0;
        if (!num(i, a)) return false;
        if (i >= r.size() || r[i] != '.') return false;
        ++i;
        if (!num(i, b)) return false;
        if (i < r.size() && r[i] == '.') { size_t j = i + 1; if (num(j, c)) i = j; }
        f.known = true; f.major = a; f.minor = b; f.patch = c;
        if (i < r.size() && (r[i] == '-' || r[i] == '_' || r[i] == ' ')) {
            size_t j = i + 1;
            while (j < r.size() && std::isalnum((unsigned char)r[j]) && f.variant.size() < 8) f.variant += (char)std::toupper((unsigned char)r[j++]);
        }
        return true;
    };
    for (size_t i = 0; i + 1 < r.size(); ++i)
        if ((r[i] == 'R' || r[i] == 'r') && std::isdigit((unsigned char)r[i + 1]) && (i == 0 || !std::isalnum((unsigned char)r[i - 1])))
            if (tryAt(i + 1)) return f;
    for (size_t i = 0; i < r.size(); ++i)
        if (std::isdigit((unsigned char)r[i]) && (i == 0 || (!std::isalnum((unsigned char)r[i - 1]) && r[i - 1] != '.')))
            if (tryAt(i)) return f;
    return f;
}

/** ★ R6.0.0 and every later major — the 80 % rates, the radio-side DSP. Unknown = false: the old rules, unchanged. */
inline bool r6Plus(const Fw& f) { return f.known && f.major >= 6; }
/** ★ The BB die (HF+ Dual Port and early Discoveries). Airspy: "some old BB dies may not be smooth at the highest sample
 *  rate" — so a BB radio is never AUTO-chosen onto 1475 (the owner can still pick it). */
inline bool bbDie(const Fw& f) { return f.variant == "BB"; }

/** ★★★ THE DEAD EDGES PER SIDE, in Hz — what the display crop removes from each end of the capture.
 *  OLD FIRMWARE: the table that shipped before b100, byte for byte (moved here from LocalSdrShim::edgeCutoffHz; the long
 *  reasoning is still there). At 912 kHz it crops to 768 shown — Stuart's choice, a rate Airspy advertise, the shoulder
 *  left visible. ★ Above 768 it is (rate - 768 k) / 2, so R6's 1475 would have been cut to 768: the reason for this file.
 *  R6+: Airspy's own "80 % alias-free pass band" — 10 % per side at every rate. Measured figures will replace this if the
 *  testers' captures disagree (docs/v12/AIRSPY-HF-R6.md); it is one line. */
inline double edgeCutoffHz(double sampleRate, bool r6) {
    if (r6) return sampleRate * 0.10;
    if (sampleRate <= 192001.0) return 30000.0;
    if (sampleRate <= 256001.0) return 40000.0;
    if (sampleRate <= 384001.0) return 50000.0;
    if (sampleRate <= 768001.0) return 60000.0;
    return (sampleRate - 768000.0) / 2.0;   // 72 kHz per side at 912
}
/** The span shown: the capture less both dead edges (the shim's usableSpan(), same floor of half the capture). */
inline double shownSpanHz(double sampleRate, bool r6) {
    return std::max(sampleRate * 0.5, sampleRate - 2.0 * edgeCutoffHz(sampleRate, r6));
}

// ── the rate ──────────────────────────────────────────────────────────────────────────────────────────────────────
constexpr uint32_t kR6Wide = 1475000, kR6Mid = 1024000, kR6Narrow = 768000;
/** ★ THE "AUTOMATIC" VALUE in a radio's saved `rate`: any figure that is not one of the R6 offer means "let the server
 *  choose". 912000 is what the setup page writes for Automatic, because it is what every HF+ config already holds (the
 *  old firmware's only rate, and the default a newly added HF+ is given — vibeserver_config.cpp) — so an existing install
 *  that flashes R6 lands on Automatic with nothing migrated, and the figure stays a sane number for everything else that
 *  reads `rate` (the directory's span, the locked-range coverage). */
constexpr uint32_t kAutoRate = 912000;

/** A reported rate within 1.5 % of `target` (the radio's own figure, which need not be the round number), or 0. */
inline uint32_t reported(const std::vector<uint32_t>& rates, uint32_t target) {
    uint32_t best = 0; double bd = 1e300;
    for (uint32_t r : rates) {
        const double d = std::fabs((double)r - (double)target);
        if (d <= target * 0.015 && d < bd) { bd = d; best = r; }
    }
    return best;
}
/** ★★ WHAT AN R6 RADIO IS OFFERED, widest first — only the rates the radio itself reports, of these three:
 *    1475 — the widest (1180 kHz shown), for a host with the headroom;
 *    1024 — the default on a weaker host or a BB die (819 kHz shown, MORE than the 768 the old firmware showed at 912,
 *           for ~12 % more front-end work than 912);
 *    768  — the escape hatch for a host that was already struggling at 912 (614 kHz shown, ~16 % cheaper than 912).
 *           Without it R6 would force such a host UP to 1024, since 912 no longer exists.
 *  ★ NOT 650 / 512 / 256 / 192: narrower than a shared server wants, and the old firmware's narrow rates are where the
 *    unexplained 7.8 kHz error at 228 was seen — a rate nobody has measured on R6 is not offered until somebody has. */
inline std::vector<uint32_t> r6Offer(const std::vector<uint32_t>& rates) {
    std::vector<uint32_t> out;
    for (uint32_t t : { kR6Wide, kR6Mid, kR6Narrow }) if (uint32_t r = reported(rates, t)) out.push_back(r);
    return out;
}

/** ★★ THE IQ BALANCER OVERRIDE THIS PLATFORM'S AirspyHfSource APPLIES (airspyhf_iq_balancer_configure), in one place so
 *  the benchmark's ahf_iq_1475 row measures exactly what the radio path runs. libairspyhf picks its balancer's workload at
 *  compile time with `#if defined(__arm__)` (iqbalancer.h) — a macro only 32-bit ARM defines — so armhf (a Pi 2) and
 *  32-bit Android get the light settings (every 5th buffer, FFT integration 2, overlap 1, correlation 4) and everything
 *  else the desktop ones (every buffer, 4 / 2 / 16). We put 64-bit ARM LINUX on the light ones too (the R36S measured
 *  44 % of an A35 core at 912 kS/s on the desktop settings, 2026-11-06). ★ 64-bit ANDROID keeps the library's own
 *  (desktop) settings — no override — and so does every Mac and x86 host. */
struct BalancerCfg { bool apply = false; int buffersToSkip = 0, fftIntegration = 0, fftOverlap = 0, corrIntegration = 0; };
inline BalancerCfg balancerOverride() {
    BalancerCfg c;
#if defined(__aarch64__) && defined(__linux__) && !defined(__ANDROID__)
    c.apply = true; c.buffersToSkip = 4; c.fftIntegration = 2; c.fftOverlap = 1; c.corrIntegration = 4;
#endif
    return c;
}

/** ★★ THE BENCHMARK'S VERDICT FOR AN HF+ ON THIS HOST. `pct1475` = the HOTTEST THREAD an HF+ at 1475 kS/s would put on
 *  this host, in % of one core — the worse of the two below; -1 = no benchmark (or none of the rows it reads). */
struct Bench {
    bool have = false;
    double pct1475 = -1;   ///< ★ the verdict's figure: max(demod1475, iq1475), or demod1475 x kNoIqRowFactor (estimated)
    int cores = 0;
    std::string from;      ///< the demod row it was projected from, for the log line
    double demod1475 = -1; ///< the demodulator rows' hottest thread, projected to 1475 (vibe-dsp / its workers)
    double iq1475 = -1;    ///< ★ the MEASURED ahf_iq_1475 row: libairspyhf's own sample thread (vibe-ahf-iq); -1 = absent
    bool estimated = false;///< no ahf_iq_1475 row in the file (a benchmark from before b100): the factor below was used
};
/** ★★★ WHEN THE FILE HAS NO ahf_iq_1475 ROW (every benchmark run before it existed): the demod projection x 3.5. The
 *  HF+'s sample thread (vibe-ahf-iq — int16 -> float, the IQ balancer, the rotator) is a SEPARATE thread no demod row
 *  measures, and on the owner's Samsung XCover (Cortex-A53 @ 1.59 GHz, R6.0.0-CD at 1475 kS/s, 2026-11-29) top -H showed
 *  it at 53 % of a core while the demod rows projected 15 % (wfm_1024): 53 / 15 = 3.5. A cautious figure from one
 *  measurement, said as an estimate in the log line until the benchmark is re-run and measures it. */
constexpr double kNoIqRowFactor = 3.5;
/** ★ Headroom = the projection grades GREEN (< 70 % of a core — the benchmark's own green line); a single-core host
 *  must leave room for everything else on that one core, so 50 % there. */
inline bool strongHost(const Bench& b) {
    if (!b.have || !(b.pct1475 >= 0)) return false;
    return b.pct1475 < (b.cores == 1 ? 50.0 : 70.0);
}
/** ★★★ READ IT FROM THE SAVED benchmark.json (vibe_benchmark.h's rows: {"id":…,"rate":…,"pct":…}). TWO THREADS:
 *   • the DEMOD — the narrow modes (nfm/am/ssb_2048 — on an HF+-only host they run at the HF+'s own rate, 912) and the
 *     WFM rate rows. The front end's work grows with the capture rate, so each row's hottest thread is scaled by
 *     1475 k / its rate, and the worst projection counts. ★ Pessimistic: the hottest thread also carries the
 *     demodulator, which does not grow with the rate — the right direction for a default.
 *   • the HF+'s OWN SAMPLE THREAD — the ahf_iq_1475 row (vibe_benchmark_ahf.h), libairspyhf's convert_samples measured
 *     on this host at 1475 kS/s. Absent (an older file): estimated as demod x kNoIqRowFactor, and marked so.
 *  The verdict is the WORSE of the two: each is one thread, and either one past a core loses samples.
 *  ★ One radio's chain: a box with several radios is judged as though this were its only one, the same as every other
 *    benchmark default. */
inline Bench benchFromJson(const std::string& j) {
    Bench b;
    auto rowsOf = [&](const char* id, const std::function<void(double rate, double pct)>& f) {
        const std::string key = std::string("{\"id\":\"") + id + "\"";
        for (size_t at = j.find(key); at != std::string::npos; at = j.find(key, at + 1)) {
            const size_t next = j.find("{\"id\":\"", at + 1);
            const size_t end = next == std::string::npos ? j.size() : next;
            auto num = [&](const char* k, double& out) {
                const size_t p = j.find(k, at);
                if (p == std::string::npos || p >= end) return false;
                out = std::atof(j.c_str() + p + std::strlen(k));
                return true;
            };
            double rate = 0, pct = -1;
            if (!num("\"rate\":", rate) || !num("\"pct\":", pct) || !(rate > 0) || !(pct > 0)) continue;
            f(rate, pct);
        }
    };
    static const char* ids[] = { "nfm_2048", "am_2048", "ssb_2048", "wfm_1024", "wfm_2048", "wfm_2400" };
    for (const char* id : ids)
        rowsOf(id, [&](double rate, double pct) {
            const double proj = pct * (double)kR6Wide / rate;
            if (!(b.demod1475 >= 0) || proj > b.demod1475) { b.demod1475 = proj; b.from = id; }
        });
    rowsOf("ahf_iq_1475", [&](double rate, double pct) {
        const double proj = pct * (double)kR6Wide / rate;   // ★ measured AT 1475; scaled only if a future row is not
        if (proj > b.iq1475) b.iq1475 = proj;
    });
    if (b.iq1475 >= 0) {
        b.have = true;
        b.pct1475 = std::max(b.iq1475, b.demod1475);
    } else if (b.demod1475 >= 0) {
        b.have = true;
        b.estimated = true;
        b.pct1475 = b.demod1475 * kNoIqRowFactor;
    }
    const size_t c = j.find("\"cores\":");
    if (c != std::string::npos) b.cores = std::atoi(j.c_str() + c + 8);
    return b;
}
/** ★ The benchmark's half of the log line: "benchmark: HF+ sample path 22% of a core at 1475 (measured), demod 15%
 *  (wfm_1024)" / "benchmark: demod 15% of a core at 1475 (wfm_1024), HF+ sample path not measured: x3.5 = 52%
 *  (estimated — re-run the benchmark)". */
inline std::string benchWords(const Bench& b) {
    if (!b.have) return "no benchmark result yet";
    char w[240];
    if (!b.estimated && !(b.iq1475 >= 0)) {   // ★ a verdict set by hand (a test), not read from a file: the figure alone
        std::snprintf(w, sizeof w, "benchmark: %.0f%% of a core at 1475%s%s%s", b.pct1475,
                      b.from.empty() ? "" : " (", b.from.c_str(), b.from.empty() ? "" : ")");
    } else if (!b.estimated) {
        if (b.demod1475 >= 0)
            std::snprintf(w, sizeof w, "benchmark: HF+ sample path %.0f%% of a core at 1475 (measured), demod %.0f%% (%s)",
                          b.iq1475, b.demod1475, b.from.c_str());
        else
            std::snprintf(w, sizeof w, "benchmark: HF+ sample path %.0f%% of a core at 1475 (measured), no demod row", b.iq1475);
    } else {
        std::snprintf(w, sizeof w, "benchmark: demod %.0f%% of a core at 1475 (%s), HF+ sample path not measured: x%.1f = %.0f%% "
                                   "(estimated \xe2\x80\x94 re-run the benchmark)",
                      b.demod1475, b.from.c_str(), kNoIqRowFactor, b.pct1475);
    }
    return w;
}
/** ★ THE VERDICT THIS PROCESS OPENS ITS HF+ WITH — set by the host from its saved benchmark (main.cpp at start-up and
 *  after every run; the Android JNI after a run in that session) and read by AirspyHfSource at open. A new verdict takes
 *  effect at the radio's next open: re-rating a live HF+ is the thing this driver never does. */
inline Bench benchVerdict(const Bench* set = nullptr) {
    static std::mutex m;
    static Bench v;
    std::lock_guard<std::mutex> lk(m);
    if (set) v = *set;
    return v;
}

/** The rate an HF+ runs at, and why — for the log, hwinfo and the setup page. */
struct Choice {
    uint32_t rate = 0;
    std::string why;
    bool pinned = false;   ///< the owner's (or a reopen's) explicit R6 rate, not the automatic one
    uint32_t autoRate = 0; ///< what Automatic would pick here (R6 only; 0 = no choice on this firmware)
};
/** ★★★ THE RULE.
 *   old / unknown firmware → the radio's highest rate, whatever was asked (exactly as before b100);
 *   R6, the radio's list lacks every R6 rate → its highest (a list we did not expect; the R6 crop still applies);
 *   R6, `askedHz` is in the offer → that rate (the owner's choice, or a reopen keeping the rate in force);
 *   R6, otherwise (Automatic: 912000, 0, a dongle's 2.4 M…) → 1475 on a strong host with a CD die, else 1024;
 *     the nearest offered rate below the target if the radio lacks it, else the widest offered. */
inline Choice chooseRate(const std::vector<uint32_t>& rates, const Fw& fw, const Bench& bench, double askedHz) {
    Choice c;
    if (rates.empty()) { c.why = "the radio reported no rates"; return c; }
    const uint32_t top = *std::max_element(rates.begin(), rates.end());
    char b[200];
    if (!r6Plus(fw)) {
        c.rate = top;
        std::snprintf(b, sizeof b, "%s firmware: its own top rate, the only one supported before R6",
                      fw.known ? "pre-R6" : "unreadable");
        c.why = b;
        return c;
    }
    const auto offer = r6Offer(rates);
    if (offer.empty()) {
        c.rate = top;
        c.why = "R6 firmware, but none of 1475/1024/768 kS/s in the radio's list: its own top rate";
        return c;
    }
    // Automatic first — reported alongside a pinned rate too, so the setup page can say what Automatic would do.
    const bool bb = bbDie(fw), strong = strongHost(bench);
    const uint32_t target = (strong && !bb) ? kR6Wide : kR6Mid;
    uint32_t pick = 0;
    for (uint32_t r : offer) if (r <= target * 1.015 && (!pick || r > pick)) pick = r;   // the widest at or below the target
    if (!pick) pick = offer.front();
    c.autoRate = pick;
    if (askedHz > 0) {
        for (uint32_t r : offer)
            if (std::fabs((double)r - askedHz) <= 1.0 || std::fabs((double)r - askedHz) <= r * 0.005) {
                c.rate = r; c.pinned = true;
                std::snprintf(b, sizeof b, "R6 firmware: %.0f kS/s as set (Automatic would be %.0f)", r / 1e3, pick / 1e3);
                c.why = b;
                return c;
            }
    }
    c.rate = pick;
    char w[400];
    if (bb && strong)
        std::snprintf(w, sizeof w, "R6 firmware, BB tuner die: %.0f kS/s (Airspy: old BB dies may not be smooth at the top rate); %s",
                      pick / 1e3, benchWords(bench).c_str());
    else if (strong)
        std::snprintf(w, sizeof w, "R6 firmware: %.0f kS/s, %s \xe2\x80\x94 headroom for 1475", pick / 1e3, benchWords(bench).c_str());
    else if (bench.have)
        std::snprintf(w, sizeof w, "R6 firmware: %.0f kS/s, %s \xe2\x80\x94 not enough headroom for 1475", pick / 1e3, benchWords(bench).c_str());
    else
        std::snprintf(w, sizeof w, "R6 firmware: %.0f kS/s, no benchmark result yet \xe2\x80\x94 the conservative choice", pick / 1e3);
    c.why = w;
    return c;
}

}  // namespace ahffw
}  // namespace vibe
