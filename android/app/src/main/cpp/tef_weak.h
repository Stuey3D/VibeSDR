// tef_weak.h — THE TEF DX LOG's WEAK-SIGNAL PATH (Stuart 12-09, dxlog_no_rds_catches_plan.md): no-RDS stations heard just
// above the noise — Radio LaB 97.1 (25 W, 34 mi, 5.8 dBf) that Stuart caught by ear and the log never saw — WITHOUT filling
// the log with a strong local's splatter. Pure: audio in (mono float), verdicts out. The shim (tefDxHop) tunes, listens
// through the dwell tap (tef_dwell_audio.h) and commits; vibeserver/test-tef-weak.cpp drives it with synthetic audio.
//
//  1. CANDIDATE: a channel clearly above ITS OWN usual level (FloorTable — the band's per-channel history), not the flat
//     10 dBf floor Radio LaB failed.
//  2. PROGRAMME IN THE NOISE (programmeIn): measured on Stuart's 97.1 clip — the 200–1500 Hz band sits 9–13 dB over the
//     4–7 kHz hiss and SWINGS more than the hiss (syllables, beats); pure hiss is flat and steady. A few seconds, candidates
//     only, on the NARROW filter (56 kHz) when a strong local is ±100 kHz away.
//  3. SPILLOVER GUARD, only beside a STRONG station: SYMMETRY first (a skirt leaks about equally either side: the candidate
//     must stand clear of its mirror channel), then the HOP — learn the strong station's beat grid, alternate strong ↔
//     candidate ~0.5 s each, and compare: splatter carries the strong one's beats ON ITS GRID (tempo AND phase continuing
//     across the hops); another station has its own grid, or talks while the strong one plays music.
//  4. REPEATS across sweeps (Sightings) before it enters the log, as UNIDENTIFIED, no RDS — never a made-up name.
// ★★★ FAIL CLOSED (Stuart: "if 1 is deployed first it will pick up spill over and I will have a DX log full of false
//     positives"): beside a strong station a candidate is logged ONLY when the hop said "a different station". Not run,
//     inconclusive or splatter — not logged.
#pragma once
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace tefweak {

// ── the numbers ──────────────────────────────────────────────────────────────────────────────────────────────────────
constexpr double kRiseDb = 3.0;          ///< a candidate: this far above its channel's own floor (dBf) — the audio then decides
constexpr double kStrongDbf = 40.0;      ///< a STRONG neighbour (Heart 96.6 S9+16, Flex, 104.2): the hop check applies
constexpr double kSkirtDb = 15.0;        ///< …or a neighbour this much stronger (the DX Log's own skirt rule): symmetry applies
constexpr int    kNearKhz = 200;         ///< a neighbour's skirt reaches this far
constexpr int    kNarrowKhz = 100;       ///< a strong station this close: check on the narrow filter
constexpr int    kNarrowHz = 56000;      ///< the TEF's 56 kHz FM filter (Radio LaB only audible on it)
constexpr double kSymDb = 3.0;           ///< the candidate must stand this far over its mirror channel
constexpr int    kRepeatSweeps = 2;      ///< seen on this many separate sweeps…
constexpr int64_t kRepeatGapSec = 20 * 60;   ///< …at least this far apart
constexpr int64_t kRepeatWindowSec = 7 * 24 * 3600;
constexpr int    kMaxChecksPerHop = 3;   ///< the scan's cost stays bounded

// ── a little DSP: RBJ biquads, frame energies ────────────────────────────────────────────────────────────────────────
struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    static Biquad hp(double f, double fs) { return make(f, fs, true); }
    static Biquad lp(double f, double fs) { return make(f, fs, false); }
    static Biquad make(double f, double fs, bool high) {
        Biquad q; const double w = 2 * M_PI * f / fs, c = std::cos(w), s = std::sin(w), al = s / (2 * 0.7071), a0 = 1 + al;
        if (high) { q.b0 = (1 + c) / 2 / a0; q.b1 = -(1 + c) / a0; q.b2 = (1 + c) / 2 / a0; }
        else { q.b0 = (1 - c) / 2 / a0; q.b1 = (1 - c) / a0; q.b2 = (1 - c) / 2 / a0; }
        q.a1 = -2 * c / a0; q.a2 = (1 - al) / a0;
        return q;
    }
    double run(double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};
/** Energy (dB) of `x` band-passed to lo…hi Hz (2 + 2 sections each side), in frames of `frameSec`. */
inline std::vector<double> bandFrames(const std::vector<float>& x, int fs, double lo, double hi, double frameSec) {
    Biquad h1 = Biquad::hp(lo, fs), h2 = Biquad::hp(lo, fs), l1 = Biquad::lp(hi, fs), l2 = Biquad::lp(hi, fs);
    const size_t n = std::max<size_t>(1, (size_t)(frameSec * fs));
    std::vector<double> out;
    double acc = 0; size_t k = 0;
    for (float v : x) {
        const double y = l2.run(l1.run(h2.run(h1.run(v))));
        acc += y * y;
        if (++k == n) { out.push_back(10 * std::log10(acc / n + 1e-14)); acc = 0; k = 0; }
    }
    return out;
}
inline double median(std::vector<double> v) {
    if (v.empty()) return 0;
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    return v[v.size() / 2];
}
inline double stddev(const std::vector<double>& v) {
    if (v.size() < 2) return 0;
    double m = 0; for (double a : v) m += a; m /= v.size();
    double s = 0; for (double a : v) s += (a - m) * (a - m);
    return std::sqrt(s / (v.size() - 1));
}
inline double percentile(std::vector<double> v, double p) {
    if (v.empty()) return 0;
    const size_t i = std::min(v.size() - 1, (size_t)(p * (v.size() - 1) + 0.5));
    std::nth_element(v.begin(), v.begin() + i, v.end());
    return v[i];
}

// ── 2. PROGRAMME IN THE NOISE ────────────────────────────────────────────────────────────────────────────────────────
constexpr double kProgClearDb = 6.0;     ///< 200–1500 Hz this far over 4–7 kHz: programme on its own (Stuart's 97.1: 9–13)
constexpr double kProgMinDb = -10.0;     ///< …or, down to this far UNDER it, the speech band SWINGING more than the hiss by
constexpr double kProgSwingDb = 2.0;     ///<   (hiss is steady in both bands; a fade or flutter moves both alike)
constexpr double kProgFloorDbfs = -65.0; ///< a silent channel (soft mute, a dead carrier) is not programme

/* ★★★ 12-11 THE LINES IN THE SPECTRUM — what plain hiss never has. On the rig the old test let the DP-666's own hiss
 *  through: a dead 72.50 MHz read "+6.9 dB speech band over the hiss" (the receiver's weak-signal high cut tilts its hiss
 *  just as programme would), and ~45 dead channels were logged UNIDENTIFIED. Speech and music are made of HARMONICS: in a
 *  spectrum averaged over a fifth of a second they stand as lines over the spectrum around them; hiss averages SMOOTH.
 *  Count, over the 3 s, the 150–3000 Hz bins (2048-point, Hann, 50 % overlap, 8 frames averaged) standing ≥ kLineDb over
 *  the median of the ±12 bins around them. Measured 12-11 (this code, 3 s windows as the scan listens):
 *    · TEF hiss, captured off the rig with nobody listening — 19 dead and hump channels (66.65 67.10 70.13 70.55 72.11 72.50
 *      73.52 79.50 80.00 83.30 84.20 84.55 85.55 86.95 87.60 88.00 91.40 95.80 99.40 MHz), 55 windows: 0…9 lines, and all read
 *      +6.6…+7.3 dB "speech band over the hiss" — the old test's PASS (≥ 6) — so all of them used to be programme;
 *    · Heart's skirt on 96.50: 3…13 (the hop's to judge as before);
 *    · real stations on the TEF as received: Radio LaB 97.1 (live, 12-11) 24…41 on the wide filter, 49…86 on 56 kHz;
 *      107.6 at 10 dBf, 30 % multipath (12-09): 43…89; Corby 96.3 at 13.6 dBf: 96…168; Smooth 97.2: 17…338 (17 = a talk
 *      pause); In2Beats 106.5: 145…246.
 *  kLineBins = 15: over every hiss window (worst 9, beside a whistle), under every real station's (LaB's worst 24). */
constexpr int    kLineN = 2048;          ///< FFT size
constexpr int    kLineAvg = 8;           ///< frames averaged (~0.2 s at 48 kHz)
constexpr double kLineDb = 6.0;          ///< a line stands this far over the median around it
constexpr int    kLineBins = 15;         ///< …and at least this many such bin-blocks in the 3 s
/** ★★★ 12-11 18:40 …at at least this many DIFFERENT pitches (bins). A steady TONE is lines too: the rig's 70.10 MHz is
 *  hiss with a 2.56 kHz whistle on it (a beat — no station), 22…30 lines in 3 s, every one in the same 2–3 bins. Hiss,
 *  hump and whistle: at most 3 pitches in every window measured; Radio LaB 97.1 on the wide filter 7…16, 97.3 8…13,
 *  Smooth's talk pause 10, 107.6 at 10 dBf 19…42. */
constexpr int    kLinePitches = 6;
inline void fftInPlace(std::vector<std::complex<double>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) { size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap(a[i], a[j]); }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2 * M_PI / (double)len; const std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) { std::complex<double> w(1);
            for (size_t k = 0; k < len / 2; ++k) { const auto u = a[i + k], v = a[i + k + len / 2] * w; a[i + k] = u + v; a[i + k + len / 2] = u - v; w *= wl; } }
    }
}
/** How many (bin, block) pairs stand ≥ kLineDb over the median of the ±12 bins around them, 150–3000 Hz. */
inline int spectralLines(const std::vector<float>& x, int fs, int* pitches = nullptr) {
    if (pitches) *pitches = 0;
    if (fs <= 0 || x.size() < (size_t)kLineN * 2) return 0;
    const int b0 = std::max(1, (int)(150.0 * kLineN / fs)), b1 = std::min(kLineN / 2, (int)(3000.0 * kLineN / fs));
    if (b1 - b0 < 30) return 0;
    std::vector<double> win(kLineN);
    for (int i = 0; i < kLineN; ++i) win[i] = 0.5 - 0.5 * std::cos(2 * M_PI * i / kLineN);
    std::vector<std::complex<double>> a(kLineN);
    std::vector<double> acc((size_t)(b1 - b0), 0.0), tmp;
    int frames = 0, lines = 0;
    std::vector<char> hit((size_t)(b1 - b0), 0);   // the pitches (bins) that stood as a line in any block
    for (size_t o = 0; o + kLineN <= x.size(); o += kLineN / 2) {
        for (int i = 0; i < kLineN; ++i) a[i] = std::complex<double>(x[o + i] * win[i], 0);
        fftInPlace(a);
        for (int b = b0; b < b1; ++b) acc[(size_t)(b - b0)] += std::norm(a[b]);
        if (++frames < kLineAvg) continue;
        const int m = b1 - b0;
        for (int i = 0; i < m; ++i) {
            tmp.assign(acc.begin() + std::max(0, i - 12), acc.begin() + std::min(m, i + 13));
            std::nth_element(tmp.begin(), tmp.begin() + tmp.size() / 2, tmp.end());
            const double med = tmp[tmp.size() / 2];
            if (med > 0 && 10 * std::log10(acc[(size_t)i] / med) >= kLineDb) { ++lines; hit[(size_t)i] = 1; }
        }
        std::fill(acc.begin(), acc.end(), 0.0); frames = 0;
    }
    if (pitches) for (char h : hit) *pitches += h;
    return lines;
}

struct Programme {
    int lines = 0;             ///< ★★★ 12-11 spectralLines — hiss has none
    int pitches = 0;           ///< …at how many different pitches (a whistle: 2–3)
    bool programme = false;
    double ratioDb = 0;        ///< median of (200–1500 Hz) − (4–7 kHz), per 50 ms frame
    double swingLow = 0, swingHigh = 0;   ///< how much each band moves (std of its frames, dB)
    double lowDbfs = -140;
    std::string why;
};
inline Programme programmeIn(const std::vector<float>& x, int fs) {
    Programme p;
    if (fs < 16000 || x.size() < (size_t)fs) { p.why = "too little audio"; return p; }
    const auto lo = bandFrames(x, fs, 200, 1500, 0.05), hi = bandFrames(x, fs, 4000, 7000, 0.05);
    const size_t n = std::min(lo.size(), hi.size());
    if (n < 10) { p.why = "too little audio"; return p; }
    std::vector<double> l(lo.begin() + 2, lo.begin() + n), h(hi.begin() + 2, hi.begin() + n);   // the filters' first frames out
    // ★ the bands' MEAN power (a talker's gaps must not out-vote the syllables, as a median of frames let them)
    auto meanDb = [](const std::vector<double>& v) { double a = 0; for (double x : v) a += std::pow(10, x / 10); return 10 * std::log10(a / v.size() + 1e-14); };
    p.ratioDb = meanDb(l) - meanDb(h);
    p.swingLow = stddev(l); p.swingHigh = stddev(h);
    p.lowDbfs = median(l);
    char b[200];
    if (p.lowDbfs < kProgFloorDbfs) { p.why = "silence"; return p; }
    p.lines = spectralLines(x, fs, &p.pitches);
    // ★★★ 12-11 the band test alone passed the TEF's hiss: programme needs its LINES too (and never the reverse)
    p.programme = p.lines >= kLineBins && p.pitches >= kLinePitches && (p.ratioDb >= kProgClearDb || (p.ratioDb >= kProgMinDb && p.swingLow - p.swingHigh >= kProgSwingDb));
    std::snprintf(b, sizeof b, "speech band %+.1f dB over the hiss, swing %.1f vs %.1f dB, %d line%s at %d pitch%s (needs %d at %d)", p.ratioDb, p.swingLow,
                  p.swingHigh, p.lines, p.lines == 1 ? "" : "s", p.pitches, p.pitches == 1 ? "" : "es", kLineBins, kLinePitches);
    p.why = b;
    return p;
}

// ── 3. THE SPILLOVER HOP ─────────────────────────────────────────────────────────────────────────────────────────────
constexpr double kOnsetFrame = 0.01;     ///< 10 ms
constexpr double kBeatTol = 0.04;        ///< ±40 ms of a predicted beat
/** One stretch of audio heard at `t0` (s, the shared clock: strong and candidate segments on ONE timeline). */
struct Segment { double t0 = 0; std::vector<float> x; };
/** Onset strength per 10 ms frame: the rise of the 150–4000 Hz energy (dB), half-wave. */
inline std::vector<double> onsets(const std::vector<float>& x, int fs) {
    const auto e = bandFrames(x, fs, 150, 4000, kOnsetFrame);
    std::vector<double> o(e.size(), 0.0);
    for (size_t i = 3; i < e.size(); ++i) o[i] = std::max(0.0, e[i] - std::max(e[i - 1], e[i - 2]) - 1.0);   // the filters settle in 3 frames
    return o;
}
struct Grid { bool ok = false; double period = 0, phase = 0, strength = 0, conf = 0; };   // beats at phase + k·period (s)
/** The strong station's BEAT GRID from a contiguous listen (≥ 2.5 s): the autocorrelation's tempo, the folded phase. */
inline Grid learnGrid(const Segment& s, int fs) {
    Grid g;
    const auto o = onsets(s.x, fs);
    const int n = (int)o.size();
    if (n < 200) return g;
    double a0 = 0; for (double v : o) a0 += v * v;
    if (a0 <= 1e-9) return g;
    int best = -1; double bestV = 0;
    for (int lag = 30; lag <= 100 && lag < n / 2; ++lag) {   // 0.30–1.00 s: 60–200 BPM
        double a = 0; for (int i = lag; i < n; ++i) a += o[i] * o[i - lag];
        a /= a0 * (double)(n - lag) / n;
        if (a > bestV) { bestV = a; best = lag; }
    }
    if (best < 0) return g;
    // ★ the shortest lag nearly as strong (a half-tempo double is not the tempo)
    for (int div = 2; div <= 3; ++div) {
        const int l = (int)std::lround(best / (double)div);
        if (l < 30) break;
        double a = 0; for (int i = l; i < n; ++i) a += o[i] * o[i - l];
        a /= a0 * (double)(n - l) / n;
        if (a >= 0.8 * bestV) { best = l; bestV = a; }
    }
    // the phase: fold onto the period, the best ±4-frame window
    std::vector<double> fold(best, 0.0); double tot = 0;
    for (int i = 0; i < n; ++i) { fold[i % best] += o[i]; tot += o[i]; }
    auto at = [&](int k) { return fold[((k % best) + best) % best]; };
    int ph = 0; double peak = -1;
    for (int k = 0; k < best; ++k) { const double w = at(k - 1) + 2 * at(k) + at(k + 1); if (w > peak) { peak = w; ph = k; } }
    double m = 0, mw = 0, phV = 0;   // centre of mass ±3 frames: sub-frame phase
    for (int d = -3; d <= 3; ++d) { m += d * at(ph + d); mw += at(ph + d); }
    for (int d = -4; d <= 4; ++d) phV += at(ph + d);
    g.period = best * kOnsetFrame; g.phase = s.t0 + (ph + (mw > 0 ? m / mw : 0)) * kOnsetFrame; g.strength = bestV; g.conf = tot > 0 ? phV / tot : 0;
    g.ok = bestV >= 0.25 && g.conf >= 0.4;
    return g;
}
/** How much of the segments' onset energy falls ON the grid (±kBeatTol of a beat), and how much there is. */
inline double onGrid(const std::vector<Segment>& segs, int fs, double period, double phase, double* energy = nullptr) {
    double on = 0, all = 0;
    for (const auto& s : segs) {
        const auto o = onsets(s.x, fs);
        for (size_t i = 0; i < o.size(); ++i) {
            if (o[i] <= 0) continue;
            const double t = s.t0 + i * kOnsetFrame;
            double r = std::fmod(t - phase, period); if (r < 0) r += period;
            if (std::min(r, period - r) <= kBeatTol) on += o[i];
            all += o[i];
        }
    }
    if (energy) *energy = all;
    return all > 0 ? on / all : 0;
}
/** The best a FREE phase can do on the segments, at the given period — their own grid. Writes that phase. */
inline double ownGrid(const std::vector<Segment>& segs, int fs, double period, double& phaseOut) {
    double best = 0; phaseOut = 0;
    for (int k = 0; k < (int)std::lround(period / kOnsetFrame); ++k) {
        const double ph = k * kOnsetFrame, v = onGrid(segs, fs, period, ph);
        if (v > best) { best = v; phaseOut = ph; }
    }
    return best;
}
/** Speech-like stops: the share of 20 ms frames in long runs well under the stretch's loud frames (200–1500 Hz). Hiss can only FILL a
 *  pause, never make one — so this is evidence one way only (the candidate talking while the strong one plays music). */
inline double pauses(const std::vector<Segment>& segs, int fs) {
    std::vector<double> l;
    for (const auto& s : segs) { auto f = bandFrames(s.x, fs, 200, 1500, 0.02); if (f.size() > 3) l.insert(l.end(), f.begin() + 3, f.end()); }
    if (l.size() < 10) return 0;
    // ★ only a real STOP counts: ≥ 160 ms (8 frames) running well under the loud frames — a talker's breath and sentence
    //   ends; music's beats and struck notes dip for less (a stretch boundary ends a run)
    const double top = percentile(l, 0.9);
    int n = 0, run = 0;
    for (double v : l) { if (v < top - 12) ++run; else { if (run >= 8) n += run; run = 0; } }
    if (run >= 8) n += run;
    return n / (double)l.size();
}

enum class Spill { NotRun, Splatter, Different, Inconclusive };
inline const char* spillWord(Spill s) {
    return s == Spill::Splatter ? "splatter" : s == Spill::Different ? "different station" : s == Spill::Inconclusive ? "inconclusive" : "not run";
}
struct SpillCheck { Spill verdict = Spill::NotRun; std::string why; double gridS = 0, gridC = 0, ownC = 0, chance = 0, pauseS = 0, pauseC = 0; Grid grid; };
/** ★★ THE HOP's VERDICT. `learn`: the strong station, a few seconds straight; `s`, `c`: the alternating strong and candidate
 *  stretches that followed, all on one clock. Splatter = the candidate's beats land on the strong one's grid; a DIFFERENT
 *  station = its own clear grid elsewhere, or speech against the strong one's music. Anything less clear: inconclusive. */
inline SpillCheck spillCheck(const Segment& learn, const std::vector<Segment>& s, const std::vector<Segment>& c, int fs) {
    SpillCheck r;
    r.grid = learnGrid(learn, fs);
    r.pauseS = pauses(std::vector<Segment>{learn}, fs);
    r.pauseC = pauses(c, fs);
    char b[200];
    if (r.grid.ok) {
        double eS = 0, eC = 0;
        r.gridS = onGrid(s, fs, r.grid.period, r.grid.phase, &eS);
        r.gridC = onGrid(c, fs, r.grid.period, r.grid.phase, &eC);
        double ph = 0;
        r.ownC = ownGrid(c, fs, r.grid.period, ph);
        r.chance = 2 * kBeatTol / r.grid.period;
        double dph = std::fmod(std::fabs(ph - std::fmod(r.grid.phase, r.grid.period)), r.grid.period);
        dph = std::min(dph, r.grid.period - dph);
        const bool gridHolds = r.gridS >= std::max(0.45, 2.5 * r.chance);   // the strong one's beats continue across the hops
        std::snprintf(b, sizeof b, "beat %.0f BPM: strong %.0f%% on grid, candidate %.0f%% (own phase %.0f%%, %.0f ms off; chance %.0f%%)",
                      60 / r.grid.period, 100 * r.gridS, 100 * r.gridC, 100 * r.ownC, 1000 * dph, 100 * r.chance);
        r.why = b;
        if (gridHolds && r.gridC >= std::max(0.40, 2.5 * r.chance)) { r.verdict = Spill::Splatter; return r; }
        if (gridHolds && r.ownC >= std::max(0.45, 2.5 * r.chance) && dph > 2 * kBeatTol && r.gridC <= 1.6 * r.chance) {
            r.verdict = Spill::Different; return r;
        }
    }
    // ★ speech on the candidate while the strong one plays music (never the reverse: hiss fills pauses)
    if (r.pauseS <= 0.03 && r.pauseC >= 0.12) {
        std::snprintf(b, sizeof b, "%s%sspeech on the candidate (%.0f%% pauses) against music (%.0f%%)", r.why.c_str(), r.why.empty() ? "" : "; ",
                      100 * r.pauseC, 100 * r.pauseS);
        r.why = b; r.verdict = Spill::Different; return r;
    }
    if (r.why.empty()) { std::snprintf(b, sizeof b, "no beat to follow on the strong station, pauses %.0f%% / %.0f%%", 100 * r.pauseS, 100 * r.pauseC); r.why = b; }
    r.verdict = Spill::Inconclusive;
    return r;
}

// ── 1. THE CHANNEL's OWN FLOOR ───────────────────────────────────────────────────────────────────────────────────────
/** Each channel's usual EMPTY reading: a low percentile of its recent readings that were NOT programme — so a weak
 *  station that is usually there (Radio LaB) never becomes its own floor. Readings judged programme are not added. */
class FloorTable {
public:
    static constexpr int kKeep = 24;
    void add(int khz, double dbf) { auto& v = r_[khz]; v.push_back(dbf); if ((int)v.size() > kKeep) v.erase(v.begin()); }
    /** The floor, or NAN when the channel has fewer than 3 readings (then the band's — `bandFloor()` — stands in). */
    double floorOf(int khz) const {
        auto it = r_.find(khz);
        if (it == r_.end() || it->second.size() < 3) return NAN;
        return percentile(it->second, 0.25);
    }
    /** The band's typical empty channel: the median of the channels' floors (NAN with fewer than 10). */
    double bandFloor() const {
        std::vector<double> f;
        for (const auto& kv : r_) { const double v = floorOf(kv.first); if (std::isfinite(v)) f.push_back(v); }
        return f.size() >= 10 ? median(f) : NAN;
    }
    double floorOrBand(int khz) const { const double f = floorOf(khz); return std::isfinite(f) ? f : bandFloor(); }
    size_t size() const { return r_.size(); }
private:
    std::map<int, std::vector<double>> r_;
};

// ── 4. REPEATS ───────────────────────────────────────────────────────────────────────────────────────────────────────
class Sightings {
public:
    /** One positive check of `khz` on sweep `sweep` at `utc`. @return how many separate sweeps (≥ kRepeatGapSec apart, in
     *  the last kRepeatWindowSec) have now seen it. */
    int see(int khz, uint32_t sweep, int64_t utc) {
        auto& v = s_[khz];
        v.erase(std::remove_if(v.begin(), v.end(), [&](const std::pair<uint32_t, int64_t>& p) { return utc - p.second > kRepeatWindowSec; }), v.end());
        bool counted = false;
        for (const auto& p : v) if (p.first == sweep || utc - p.second < kRepeatGapSec) { counted = true; break; }
        if (!counted) v.push_back({ sweep, utc });
        return (int)v.size();
    }
    int seen(int khz) const { auto it = s_.find(khz); return it == s_.end() ? 0 : (int)it->second.size(); }
    void forget(int khz) { s_.erase(khz); }
private:
    std::map<int, std::vector<std::pair<uint32_t, int64_t>>> s_;
};

// ── THE RULES, together ──────────────────────────────────────────────────────────────────────────────────────────────
struct Neighbour { int khz = 0; double dbf = -99; bool known = false; };
/** The loudest channel within kNearKhz of `khz` in `levels` (khz → dBf), and the mirror of `khz` about it. */
inline Neighbour strongest(int khz, const std::map<int, double>& levels) {
    Neighbour n;
    for (const auto& kv : levels) {
        if (kv.first == khz || std::abs(kv.first - khz) > kNearKhz) continue;
        if (!n.known || kv.second > n.dbf) { n.khz = kv.first; n.dbf = kv.second; n.known = true; }
    }
    return n;
}
enum class Need { None, Symmetry, Hop };
/** What a candidate beside `nb` must pass: nothing (a clean rise in a quiet stretch), symmetry (a station well above it),
 *  or symmetry AND the hop (a STRONG station). */
inline Need needFor(double candDbf, const Neighbour& nb) {
    if (!nb.known) return Need::None;
    if (nb.dbf >= kStrongDbf) return Need::Hop;
    if (nb.dbf - candDbf >= kSkirtDb) return Need::Symmetry;
    return Need::None;
}
struct Decision { bool log = false; std::string why; };
/** ★★★ ONE SIGHTING's verdict (Repeats decide whether it is LOGGED). Fail closed: a candidate that needs the hop is
 *  never accepted unless the hop said Different. `mirrorDbf` NAN = the mirror channel never read: symmetry not shown. */
inline Decision decide(double candDbf, double floorDbf, const Programme& prog, const Neighbour& nb, double mirrorDbf, Spill hop) {
    Decision d;
    char b[200];
    if (!std::isfinite(floorDbf)) { d.why = "no floor known for the channel yet"; return d; }
    if (candDbf - floorDbf < kRiseDb) { std::snprintf(b, sizeof b, "%.1f dB over its own floor (needs %.0f)", candDbf - floorDbf, kRiseDb); d.why = b; return d; }
    if (!prog.programme) { d.why = "no programme in the noise (" + prog.why + ")"; return d; }
    const Need need = needFor(candDbf, nb);
    bool symProvedByHop = false;
    if (need != Need::None) {
        if (!std::isfinite(mirrorDbf) || candDbf - mirrorDbf < kSymDb) {
            // ★★ 12-11: beside a MODERATE station the mirror can be a weak station of its own (Radio LaB 97.1 beside Smooth
            //   97.2, mirror 97.3 another weak catch at 4–8 dBf) — symmetry then proves nothing either way, so the hop
            //   decides: a DIFFERENT programme from the neighbour is not its skirt. Beside a STRONG one it stays a hard no.
            if (need == Need::Symmetry && std::isfinite(mirrorDbf) && hop == Spill::Different) symProvedByHop = true;
            else {
                std::snprintf(b, sizeof b, "symmetric about %.1f MHz (%.1f vs its mirror %.1f dBf) \xe2\x80\x94 its skirt%s%s", nb.khz / 1000.0, candDbf, mirrorDbf,
                              need == Need::Symmetry && hop != Spill::NotRun ? "; the hop said " : "", need == Need::Symmetry && hop != Spill::NotRun ? spillWord(hop) : "");
                d.why = b; return d;
            }
        }
        if (need == Need::Hop && hop != Spill::Different) {
            std::snprintf(b, sizeof b, "beside strong %.1f MHz and the spillover check said %s", nb.khz / 1000.0, spillWord(hop));
            d.why = b; return d;
        }
    }
    d.log = true;
    std::snprintf(b, sizeof b, "%.1f dB over its own floor, programme in the noise%s", candDbf - floorDbf,
                  need == Need::Hop ? ", cleared of the strong neighbour's splatter"
                  : symProvedByHop ? ", a different programme from its neighbour (its mirror reads alike)"
                  : need == Need::Symmetry ? ", clear of its neighbour's skirt" : "");
    d.why = b;
    return d;
}

}  // namespace tefweak
