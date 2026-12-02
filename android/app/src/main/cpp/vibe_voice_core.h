// vibe_voice_core.h — ★★★ b101 THE COMBINED VOICE DETECTOR (Stuart 11-30: "combine the 2 … i like that ours confirms quick it
// makes that EAM scenario much more feasable"). Pure: no threads, no sockets, no clock, no FFT — it is handed one averaged
// POWER ROW per frame (linear power per bin, in frequency order) and keeps the list of SSB voices in it.
//
// Two hosts, one detector:
//   • the HF VOICE SKIMMER (vibe_voice_skim.h) — every band's SSB segment inside the radio's capture, its rows read off the
//     server's own shared forward FFT (no extra IQ, no transform of its own on a narrow capture);
//   • the TRANSPONDER FINDER (vibe_xpdr.h VoiceFinder) — a satellite's passband, from its slice's own small FFT.
//
// ── THE TWO STAGES (Stuart 11-30, "THE COMBINED ('ultimate') VOICE SKIMMER") ──────────────────────────────────────────
//  FAST (~1 s, ours — beta94's VoiceFinder): single-frame tests on each run of occupied bins —
//     the floor = the 10th PERCENTILE of the row (a median rises on a packed band: half of 40 m on a Saturday night is
//     voices), occupied = ≥ kVoiceDb over it, gaps ≤ ~110 Hz bridged; width ≥ minWideHz (1.5 kHz on HF, 400 Hz on a
//     satellite — weak / narrow voices near a pass edge) and ≤ 4 kHz; ONE PEAK IS NOT SPEECH (a carrier's skirts); the
//     band FILLED (≥ 40 % occupied); and SPECTRAL SPREAD — the run's bins spread ≥ kMinSpreadDb in level (speech is lumpy
//     and lopsided; flat noise and digital blocks are flat). Four frames of that ≈ 1 s → STAGE FAST, label "SSB Voice".
//     PRIORITY channels act here (a false snap undone seconds later beats missing an EAM's first words), and so does a
//     satellite: on a ~10-minute pass a QSO is a call and a grid, so FAST drives its listing, LISTEN and the follow.
//  CONFIRMING (a few s, the idea of UberSDR's voice_activity.go — read for the idea only, never copied; ours is our own):
//     SYLLABIC power variation — the voice's band power measured EVERY frame (heard or not) and the mean frame-to-frame
//     change of it in dB: speech comes and goes in syllables and words (≥ ~2.5 dB a frame), a carrier, a data block or
//     steady noise does not (< ~1.2 dB). ≥ kConfirmSec heard with speech-like variation → STAGE CONFIRMED, "LSB Voice 87%";
//     a steady one is dropped and never gets past "SSB Voice" (it stays tracked, hidden, so it is not found afresh).
//     Band scanning and the waterfall labels act on CONFIRMED.
//  CONFIDENCE (0–99 %) — built as it is heard: time heard, syllabic variation, spread, SNR, and a measured sideband.
//
// ── THE SIDEBAND, PER VOICE, MEASURED (Stuart: "I've seen the odd user be in USB on 80m") ─────────────────────────────
//  SSB speech is lopsided: a transmitter's filter puts a steep edge ~300 Hz from the suppressed carrier and the speech's
//  energy piles up near it (300 Hz–1 kHz), tapering slowly towards ~2.7 kHz on the far side. Each frame scores the third of
//  the voice nearest each edge (energy ratio, dB) and the two edges' steepness; the score is averaged over the frames heard.
//  Piled at the LOW edge = USB (carrier below), at the HIGH edge = LSB (carrier above). Undecided → the band's convention
//  (LSB below 10 MHz, USB above; a satellite's own), and the label says so: "LSB? Voice 87%". LISTEN uses the measured
//  sideband and the carrier on ITS side (lo − 300 Hz for USB, hi + 300 Hz for LSB).
//
// ★ COST: per frame one nth_element over the row (the floor), one pass for the runs, a few passes over each run, and one
//   band sum per tracked voice — O(bins). 4 frames a second. No allocation in steady state (the scratch is kept).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace vibevoice {

/** A voice's stage — what it is labelled and what may act on it. */
enum class Stage : uint8_t { Tentative = 0, Fast = 1, Confirmed = 2 };
/** The sideband: measured, or the convention (unsure). */
enum class Side : uint8_t { Usb = 0, Lsb = 1 };

struct Params {
    double voiceDb = 6.0;          ///< a bin this far above the floor is "occupied"
    double floorPct = 0.10;        ///< ★ the floor: this percentile of the row (not the median — a packed band lifts that)
    double minWideHz = 1500.0;     ///< HF 1.5 kHz; a satellite 400 Hz
    double maxWideHz = 4000.0;     ///< wider = two voices touching, AM broadcast, or something else
    double bridgeHz = 110.0;       ///< gaps in speech this narrow are bridged
    double peakShare = 0.5;        ///< the strongest 100 Hz holding more of the run's energy = a carrier / CW
    double minFill = 0.4;          ///< a run must be this full of occupied bins
    double minSpreadDb = 3.0;      ///< ★ the run's bins must spread this much in level (flat noise / data blocks do not)
    double edgeShare = 0.03;       ///< the speech's edges: this share of its energy beyond each
    bool amReject = true;          ///< a strong carrier at the speech's edge = AM broadcast, not SSB
    double minEnergyHz = 0.0;      ///< the edges (by energy) at least this far apart (HF 600 Hz; a satellite: no limit)
    double matchHz = 1500.0;       ///< a run within this of a voice's centre is that voice (HF uses less: crowded bands)
    int fastFrames = 4;            ///< ≈ 1 s of speech → FAST
    double confirmSec = 2.5;       ///< heard this long, with syllabic variation → CONFIRMED
    int syllFrames = 8;            ///< frames of band power the syllabic test needs before it may judge
    double syllSpeechDb = 1.5;     ///< median |Δ dB| a frame at or above this = speech-like
    double syllSteadyDb = 0.8;     ///< …at or below this after steadyFrames = steady (carrier / data / noise): dropped
    int steadyFrames = 12;
    double shapeSpeechDb = 2.0;    ///< ★ the spectral SHAPE must change frame to frame this much (mean |Δ| of its 16 sub-bands)
    double shapeSteadyDb = 1.2;    ///< …a data block's shape repeats (≤ this) even while it keys on and off
    double tentativeSec = 3.0;     ///< an unconfirmed (tentative) voice not heard again within this goes
    double activeSec = 2.0;        ///< "on air now"
    double keepSec = 600.0;        ///< a FAST / CONFIRMED voice is kept this long after last heard
    double speechAboveCarrierHz = 300.0;
    int maxVoices = 32;
    bool usbConvention = true;     ///< the sideband assumed until one is measured
    bool hideSteady = true;        ///< ★ HF: a steady one is never listed. A satellite: CONFIRMING refines the label, never gates
    double sideSure = 0.5;         ///< |mean side score| at or above this (and ≥ sideFrames) = measured
    int sideFrames = 4;
};

struct Voice {
    int id = 0;
    double centreHz = 0;            ///< the energy centre (smoothed) — in the row's own frequency units (offset or RF)
    double loHz = 0, hiHz = 0;      ///< the speech's edges (smoothed)
    double carrierHz = 0;           ///< the suppressed carrier on the voice's sideband: where the listening dial goes
    float snrDb = 0;
    double firstT = 0, lastT = 0, measuredAt = 0;
    int frames = 0;                 ///< frames heard (a run matched)
    Stage stage = Stage::Tentative;
    bool steady = false;            ///< ★ judged steady (not speech): tracked, never listed
    bool active = false;            ///< heard in the last activeSec (filled by the list)
    Side side = Side::Usb;
    bool sideMeasured = false;      ///< false = the convention ("LSB?")
    float sideScore = 0;            ///< the mean side score (+ = USB, − = LSB)
    float syllDb = 0;               ///< mean |Δ dB| a frame of its band power
    float spreadDb = 0;             ///< the run's level spread (smoothed)
    float shapeDb = 0;              ///< ★ how much its spectral shape changes frame to frame (mean |Δ| dB, smoothed)
    int conf = 0;                   ///< 0–99
    // ── internal ──
    float powHist[16] = {};          ///< the band power (dB) every frame since first heard (a ring)
    int powN = 0, powAt = 0;
    double sideSum = 0; int sideN = 0, sidePos = 0;
    bool fastSeen = false;          ///< reached FAST once (a FAST voice that pauses stays listed)
    float prof[16] = {}; bool profSet = false; int shapeN = 0;
};

/** The label a reader shows: "SSB Voice" (FAST), "LSB Voice 87%" / "USB Voice 45%" (CONFIRMED), "LSB? Voice 87%" (the
 *  sideband not measured — the convention). Tentative / steady → "" (not shown). Writes into `out` (≥ 24 bytes). */
inline const char* labelOf(const Voice& v, char* out, size_t n) {
    if (v.steady || v.stage == Stage::Tentative) { if (n) out[0] = 0; return out; }
    if (v.stage == Stage::Fast) { std::snprintf(out, n, "SSB Voice"); return out; }
    std::snprintf(out, n, "%s%s Voice %d%%", v.side == Side::Lsb ? "LSB" : "USB", v.sideMeasured ? "" : "?", v.conf);
    return out;
}

class Tracker {
public:
    explicit Tracker(const Params& p = Params()) : p_(p) {}
    const Params& params() const { return p_; }
    void setUsbConvention(bool usb) { p_.usbConvention = usb; }

    /** One frame: `pw` = n bins of linear power (averaged), in frequency order; bin i is at `hz0 + i·binHz`; `t` = stream
     *  seconds. Bins ≤ 0 are "no data" (outside the capture) and are never part of a run or the floor. */
    void frame(const float* pw, int n, double hz0, double binHz, double t) {
        ++frames_;
        if (n < 16 || !(binHz > 0)) return;
        t_ = t;
        // ── the floor: the 10th percentile of the bins with data ──
        tmp_.clear();
        for (int i = 0; i < n; ++i) if (pw[i] > 0) tmp_.push_back(pw[i]);
        if (tmp_.size() < 16) return;
        const size_t q = std::min(tmp_.size() - 1, (size_t)(p_.floorPct * (double)tmp_.size()));
        std::nth_element(tmp_.begin(), tmp_.begin() + (long)q, tmp_.end());
        floor_ = std::max(1e-30, (double)tmp_[q]);
        const double thr = floor_ * std::pow(10.0, p_.voiceDb / 10.0);
        const int bridge = std::max(1, (int)std::lround(p_.bridgeHz / binHz));
        // ── runs of occupied bins, gaps ≤ bridge filled ──
        runs_.clear();
        int start = -1, lastOcc = -100;
        for (int i = 0; i < n; ++i) {
            if (!(pw[i] >= thr)) continue;
            if (start >= 0 && i - lastOcc <= bridge + 1) { lastOcc = i; continue; }
            if (start >= 0) runs_.push_back({start, lastOcc});
            start = i; lastOcc = i;
        }
        if (start >= 0) runs_.push_back({start, lastOcc});
        hit_.assign(vs_.size(), 0);
        const double lf = 10.0 * std::log10(floor_);
        for (const Run& r : runs_) {
            const int w = r.b - r.a + 1;
            const double wHz = w * binHz;
#ifdef VIBE_VOICE_DEBUG
            VIBE_VOICE_DEBUG(t, hz0 + r.a * binHz, hz0 + r.b * binHz, "run");
#endif
            // ★ the run's width must be speech-wide; its upper limit is judged on the ENERGY edges below (a strong voice's
            //   onsets splatter a little past its filter, 6 dB over the floor — the run grows, the speech does not)
            if (wHz < p_.minWideHz || wHz > 2.0 * p_.maxWideHz) continue;
            int occ = 0; double sw = 0, swf = 0, sp = 0;
            for (int i = r.a; i <= r.b; ++i) {
                const double v = pw[i];
                if (v >= thr) ++occ;
                const double e = std::max(0.0, v - floor_);
                sw += e; swf += e * (hz0 + i * binHz); sp += std::max(0.0, v);
            }
            if (occ < p_.minFill * w || !(sw > 0)) {
#ifdef VIBE_VOICE_DEBUG
                VIBE_VOICE_DEBUG(t, hz0 + r.a * binHz, hz0 + r.b * binHz, "fill");
#endif
                continue;
            }
            // ★ ONE PEAK IS NOT SPEECH: the run's strongest 100 Hz holding more than peakShare of its energy = a carrier / CW
            {
                const int pk = std::max(1, (int)std::lround(100.0 / binHz));
                double best = 0, cur = 0;
                for (int i = r.a; i <= r.b; ++i) {
                    cur += std::max(0.0, (double)pw[i] - floor_);
                    if (i - r.a >= pk) cur -= std::max(0.0, (double)pw[i - pk] - floor_);
                    best = std::max(best, cur);
                }
                if (best > p_.peakShare * sw) {
#ifdef VIBE_VOICE_DEBUG
                    VIBE_VOICE_DEBUG(t, hz0 + r.a * binHz, hz0 + r.b * binHz, "peak");
#endif
                    continue;
                }
            }
            // ★ SPECTRAL SPREAD: the standard deviation of the run's bin levels (dB). Flat noise / a data block ≈ the bins'
            //   own estimation noise (≈ 1–2 dB); speech's lopsided, formant-lumpy spectrum several times that.
            double spread;
            {
                double s1 = 0, s2 = 0; int m = 0;
                for (int i = r.a; i <= r.b; ++i) {
                    const double d = 10.0 * std::log10(std::max((double)pw[i], floor_ * 0.1)) - lf;
                    s1 += d; s2 += d * d; ++m;
                }
                const double mu = s1 / m;
                spread = std::sqrt(std::max(0.0, s2 / m - mu * mu));
                if (spread < p_.minSpreadDb) {
#ifdef VIBE_VOICE_DEBUG
                    VIBE_VOICE_DEBUG(t, hz0 + r.a * binHz, hz0 + r.b * binHz, "spread");
#endif
                    continue;
                }
            }
            // ★ the EDGES by energy (edgeShare and 1 − edgeShare of the run's energy above the floor)
            double lo = hz0 + r.a * binHz, hi = hz0 + r.b * binHz;
            {
                double c = 0; bool haveLo = false;
                for (int i = r.a; i <= r.b; ++i) {
                    c += std::max(0.0, (double)pw[i] - floor_);
                    if (!haveLo && c >= p_.edgeShare * sw) { lo = hz0 + i * binHz - 0.5 * binHz; haveLo = true; }
                    if (c >= (1.0 - p_.edgeShare) * sw) { hi = hz0 + i * binHz + 0.5 * binHz; break; }
                }
            }
            if (hi - lo < p_.minEnergyHz || hi - lo > p_.maxWideHz) {
#ifdef VIBE_VOICE_DEBUG
                VIBE_VOICE_DEBUG(t, lo, hi, "energy width");
#endif
                continue;
            }
            /* ★ A CARRIER BESIDE THE SPEECH, WITH THE SAME SPEECH MIRRORED ON ITS OTHER SIDE, IS AM — NOT SSB. An SSB
             *  transmitter suppresses its carrier; an AM broadcaster's carrier sits up to ~5 kHz from the far edge of each
             *  sideband, and a music station's lower sideband passed every other test on 40 m (7279.7–7282.5 kHz beside
             *  7285's carrier, 12-02 capture). The strongest bin within kCarrierLookHz outside the speech, kAmCarrierDb
             *  over the speech's mean level, whose MIRROR of the speech (2·fc − f) also stands kAmMirrorDb over the floor =
             *  AM. A lone spur beside a real voice has no mirrored sideband, so it does not end the voice. */
            if (p_.amReject) {
                const double mean = sp / w;
                int best = -1; double bv = mean * std::pow(10.0, kAmCarrierDb / 10.0);
                const int ia = std::max(0, (int)std::floor((lo - kCarrierLookHz - hz0) / binHz)), ib = std::min(n - 1, (int)std::ceil((hi + kCarrierLookHz - hz0) / binHz));
                const int ea = (int)std::floor((lo - hz0) / binHz), eb = (int)std::ceil((hi - hz0) / binHz);
                for (int i = ia; i <= ib; ++i) if ((i < ea || i > eb) && pw[i] > bv) { bv = pw[i]; best = i; }
                bool am = false;
                if (best >= 0) {
                    double ms = 0; int mn = 0;
                    for (int i = ea; i <= eb; ++i) {
                        const int j = 2 * best - i;
                        if (j >= 0 && j < n && pw[j] > 0) { ms += pw[j]; ++mn; }
                    }
                    // ★ the mirror off the row's end (a capture's or window's edge): the carrier alone decides, if it is very strong
                    am = mn > (eb - ea) / 2 ? ms / mn > floor_ * std::pow(10.0, kAmMirrorDb / 10.0)
                                            : bv > mean * std::pow(10.0, kAmAloneDb / 10.0);
                }
#ifdef VIBE_VOICE_DEBUG_AM
                VIBE_VOICE_DEBUG_AM(t, lo, hi, best, best >= 0 ? hz0 + best * binHz : 0.0, 10 * std::log10(bv / floor_), 10 * std::log10(mean / floor_), ia, ib, n);
#endif
                if (am) {
#ifdef VIBE_VOICE_DEBUG
                    VIBE_VOICE_DEBUG(t, lo, hi, "AM carrier");
#endif
                    continue;
                }
            }
            const double centre = swf / sw;
            const float snr = (float)(10.0 * std::log10(std::max(1e-12, sp / w / floor_)));
            const double side = sideScore_(pw, r.a, r.b, binHz);
            // match: the nearest voice by centre
            int best = -1; double bd = p_.matchHz;
            for (size_t j = 0; j < vs_.size(); ++j) {
                const double d = std::fabs(vs_[j].centreHz - centre);
                if (d < bd) { bd = d; best = (int)j; }
            }
            if (best < 0) {
                if ((int)vs_.size() >= p_.maxVoices) dropOldest_();
                if ((int)vs_.size() >= p_.maxVoices) continue;
                Voice v; v.id = ++nextId_; v.centreHz = centre; v.loHz = lo; v.hiHz = hi; v.snrDb = snr;
                v.firstT = v.lastT = v.measuredAt = t; v.frames = 1; v.spreadDb = (float)spread;
                v.side = p_.usbConvention ? Side::Usb : Side::Lsb;
                v.sideSum = side; v.sideN = 1; v.sidePos = side > 0;
                carrier_(v);
                shape_(v, pw, n, hz0, binHz, lo, hi);
                vs_.push_back(v); hit_.push_back(1);
                continue;
            }
            Voice& v = vs_[(size_t)best];
            if (hit_[(size_t)best]) continue;   // one run a voice a frame
            hit_[(size_t)best] = 1;
            shape_(v, pw, n, hz0, binHz, lo, hi);
            // ★ smoothed — speech's edges move syllable to syllable; the carrier is the slow part of them
            const double a = v.frames < p_.fastFrames ? 0.5 : 0.3;   // ★ ~0.7 s: follows a pass's Doppler rate with little lag
            v.centreHz += a * (centre - v.centreHz);
            v.loHz += a * (lo - v.loHz); v.hiHz += a * (hi - v.hiHz);
            v.snrDb += 0.3f * (snr - v.snrDb);
            v.spreadDb += 0.3f * ((float)spread - v.spreadDb);
            v.sideSum += side; ++v.sideN; v.sidePos += side > 0;
            v.lastT = v.measuredAt = t; ++v.frames;
            if (v.frames >= p_.fastFrames && v.stage == Stage::Tentative) { v.stage = Stage::Fast; v.fastSeen = true; }
            carrier_(v);
        }
        // ── every tracked voice: its band power this frame (heard or not) → the syllabic test, the stage, the confidence ──
        for (auto& v : vs_) {
            const int ia = (int)std::floor((v.loHz - hz0) / binHz), ib = (int)std::ceil((v.hiHz - hz0) / binHz);
            // ★ only while it is AROUND (heard within kAroundSec): a pause between overs is not steadiness, and a long
            //   silence measured at the floor would read as the flattest signal of all
            if (t - v.lastT <= kAroundSec && ia >= 0 && ib < n && ib > ia) {
                double s = 0; int m = 0;
                for (int i = ia; i <= ib; ++i) if (pw[i] > 0) { s += pw[i]; ++m; }
                if (m > 0) {
                    v.powHist[v.powAt] = (float)(10.0 * std::log10(std::max(1e-30, s / m)));
                    v.powAt = (v.powAt + 1) % 16;
                    if (v.powN < 16) ++v.powN;
                }
            }
            judge_(v);
        }
        // forget: tentative ones not heard again; the rest after keepSec
        vs_.erase(std::remove_if(vs_.begin(), vs_.end(), [&](const Voice& v) {
            return (v.stage == Stage::Tentative && t - v.lastT > p_.tentativeSec) || (t - v.lastT > p_.keepSec)
                || (v.steady && p_.hideSteady && t - v.lastT > p_.tentativeSec * 4);
        }), vs_.end());
    }

    /** Listed voices: FAST and CONFIRMED, never steady — active first (strongest first), then the most recently heard.
     *  `minStage`: Fast for everything listed; Confirmed for the band scan / labels' strict view. */
    std::vector<Voice> voices(Stage minStage = Stage::Fast) const {
        std::vector<Voice> v;
        for (const auto& x : vs_) {
            if ((x.steady && p_.hideSteady) || (int)x.stage < (int)minStage) continue;
            Voice y = x; y.active = t_ - x.lastT <= p_.activeSec; v.push_back(y);
        }
        std::sort(v.begin(), v.end(), [](const Voice& a, const Voice& b) {
            if (a.active != b.active) return a.active;
            return a.active ? a.snrDb > b.snrDb : a.lastT > b.lastT;
        });
        return v;
    }
    bool voice(int id, Voice& out) const {
        for (const auto& x : vs_) if (x.id == id && !(x.steady && p_.hideSteady) && x.stage != Stage::Tentative) { out = x; out.active = t_ - x.lastT <= p_.activeSec; return true; }
        return false;
    }
    /** Every tracked voice, tentative and steady included — the tests. */
    const std::vector<Voice>& all() const { return vs_; }
    double now() const { return t_; }
    double floorNow() const { return floor_; }
    uint64_t frames() const { return frames_; }
    void clear() { vs_.clear(); }

private:
    struct Run { int a, b; };
    static constexpr double kAroundSec = 0.6;
    static constexpr double kCarrierLookHz = 5500.0, kAmCarrierDb = 15.0, kAmMirrorDb = 4.0, kAmAloneDb = 25.0;

    /** ★ one frame's sideband score of a run (+ = USB, − = LSB): the energy (above nothing — speech's own) in the third
     *  nearest each edge, as a dB ratio / 6, plus the two edges' steepness (dB over ~150 Hz just inside each edge). */
    double sideScore_(const float* pw, int a, int b, double binHz) const {
        const int w = b - a + 1;
        if (w < 6) return 0;
        const int third = std::max(1, w / 3);
        double eLo = 0, eHi = 0;
        for (int i = 0; i < third; ++i) { eLo += std::max(0.0, (double)pw[a + i] - floor_); eHi += std::max(0.0, (double)pw[b - i] - floor_); }
        if (!(eLo > 0) || !(eHi > 0)) return eLo > eHi ? 1.0 : eHi > eLo ? -1.0 : 0.0;
        double s = 10.0 * std::log10(eLo / eHi) / 6.0;
        // ★ the edges' steepness, SMOOTHED: the energy of the ~150 Hz just inside each edge against the ~150 Hz inside that
        //   (a single bin's level is mostly its own estimation noise — on a tone comb it is which bin a tone fell in). The
        //   carrier side's filter edge is the steep one: its outer slice holds nearly as much as its inner one.
        const int k = std::max(1, std::min(third / 2, (int)std::lround(150.0 / binHz)));
        auto e = [&](int i0, int i1) { double x = 0; for (int i = i0; i < i1; ++i) x += std::max(0.0, (double)pw[i] - floor_); return x; };
        const double loOut = e(a, a + k), loIn = e(a + k, a + 2 * k), hiOut = e(b - k + 1, b + 1), hiIn = e(b - 2 * k + 1, b - k + 1);
        if (loIn > 0 && hiIn > 0 && loOut > 0 && hiOut > 0) s += 10.0 * std::log10((loOut / loIn) / (hiOut / hiIn)) / 12.0;
        return std::max(-2.0, std::min(2.0, s));
    }
    /** ★ THE SHAPE TEST (b101, after a keyed data block on 40 m passed everything else — 7074–7076.5 kHz, 12-02): the
     *  speech's 16 sub-bands, in dB relative to their own mean, against the last frame's. Speech's formants move syllable to
     *  syllable (several dB); a data mode's spectrum is the same every time it keys (≈ 1 dB), however it switches on and off. */
    void shape_(Voice& v, const float* pw, int n, double hz0, double binHz, double lo, double hi) const {
        float pr[16]; double mu = 0;
        for (int k = 0; k < 16; ++k) {
            const double a = lo + (hi - lo) * k / 16.0, b = lo + (hi - lo) * (k + 1) / 16.0;
            int ia = std::max(0, (int)std::floor((a - hz0) / binHz)), ib = std::min(n - 1, std::max(ia, (int)std::floor((b - hz0) / binHz)));
            double e = 0; int m = 0;
            for (int i = ia; i <= ib; ++i) { e += pw[i]; ++m; }
            pr[k] = (float)(10.0 * std::log10(std::max(1e-30, e / std::max(1, m)) / floor_));
            mu += pr[k];
        }
        mu /= 16;
        for (float& x : pr) x -= (float)mu;
        if (v.profSet) {
            double d = 0;
            for (int k = 0; k < 16; ++k) d += std::fabs(pr[k] - v.prof[k]);
            d /= 16;
            v.shapeDb = v.shapeN ? v.shapeDb + 0.25f * ((float)d - v.shapeDb) : (float)d;
            ++v.shapeN;
        }
        std::copy(pr, pr + 16, v.prof); v.profSet = true;
    }
    void carrier_(Voice& v) const {
        v.carrierHz = v.side == Side::Usb ? v.loHz - p_.speechAboveCarrierHz : v.hiHz + p_.speechAboveCarrierHz;
    }
    void judge_(Voice& v) const {
        // the sideband: measured once its mean is sure; else the convention
        if (v.sideN > 0) {
            const double m = v.sideSum / v.sideN;
            v.sideScore = (float)m;
            const double agree = m > 0 ? (double)v.sidePos / v.sideN : 1.0 - (double)v.sidePos / v.sideN;   // ★ most frames say so
            if (v.sideN >= p_.sideFrames && std::fabs(m) >= p_.sideSure && agree >= 0.7) { v.side = m > 0 ? Side::Usb : Side::Lsb; v.sideMeasured = true; }
            else { v.side = p_.usbConvention ? Side::Usb : Side::Lsb; v.sideMeasured = false; }
            carrier_(v);
        }
        // the syllabic variation: the MEDIAN |Δ| of the band power (dB), frame to frame — speech changes nearly every frame;
        // a keyed data mode sits still between its key edges, and a median does not let a few edges make it "speech"
        if (v.powN >= 2) {
            float d[16]; int m = 0;
            for (int k = 1; k < v.powN; ++k) {
                const float x1 = v.powHist[(v.powAt - k + 16) % 16], x0 = v.powHist[(v.powAt - k - 1 + 16) % 16];
                d[m++] = std::fabs(x1 - x0);
            }
            std::nth_element(d, d + m / 2, d + m);
            v.syllDb = d[m / 2];
        }
        // ★ steady: heard nearly every frame for steadyFrames with almost no change — a carrier, a data block, a noise hump.
        //   Reversible: speech-like variation later clears it.
        const bool flatPower = v.powN >= p_.steadyFrames && v.frames >= p_.steadyFrames && v.syllDb <= p_.syllSteadyDb;
        const bool sameShape = v.shapeN >= p_.steadyFrames && v.shapeDb <= p_.shapeSteadyDb;
        if (v.stage != Stage::Tentative && !v.steady && (flatPower || sameShape)) v.steady = true;
        else if (v.steady && v.syllDb >= p_.syllSpeechDb && v.shapeN >= 4 && v.shapeDb >= p_.shapeSpeechDb) v.steady = false;
        if (v.stage == Stage::Fast && !v.steady && v.powN >= p_.syllFrames && t_ - v.firstT >= p_.confirmSec
            && v.syllDb >= p_.syllSpeechDb && v.shapeN >= 4 && v.shapeDb >= p_.shapeSpeechDb) v.stage = Stage::Confirmed;
        // the confidence — built as it is heard
        auto ramp = [](double x, double a, double b) { return x <= a ? 0.0 : x >= b ? 1.0 : (x - a) / (b - a); };
        double c = 0.20 * ramp(v.frames, 2, 16)
                 + 0.35 * ramp(v.syllDb, p_.syllSteadyDb, 5.0) * ramp(v.powN, 2, p_.syllFrames)
                 + 0.15 * ramp(v.spreadDb, p_.minSpreadDb, 9.0)
                 + 0.15 * ramp(v.snrDb, 4.0, 18.0)
                 + 0.15 * (v.sideMeasured ? ramp(std::fabs(v.sideScore), p_.sideSure, 1.2) * 0.5 + 0.5 : 0.0);
        if (v.stage == Stage::Tentative) c = std::min(c, 0.3);
        v.conf = (int)std::lround(std::max(0.0, std::min(0.99, c)) * 100.0);
    }
    void dropOldest_() {
        auto it = std::min_element(vs_.begin(), vs_.end(), [](const Voice& a, const Voice& b) {
            // ★ steady and tentative ones go before real voices
            const int ra = a.steady ? 0 : a.stage == Stage::Tentative ? 1 : 2, rb = b.steady ? 0 : b.stage == Stage::Tentative ? 1 : 2;
            return ra != rb ? ra < rb : a.lastT < b.lastT;
        });
        if (it != vs_.end()) vs_.erase(it);
    }

    Params p_;
    std::vector<Voice> vs_;
    std::vector<float> tmp_;
    std::vector<Run> runs_;
    std::vector<uint8_t> hit_;
    double floor_ = 0, t_ = 0;
    uint64_t frames_ = 0;
    int nextId_ = 0;
};

} // namespace vibevoice
