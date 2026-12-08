// vibe_capture_quality.h — WAS IT THE SIGNAL OR US? A gallery item's SNR and CAPTURE HEALTH (beta98, Stuart 2026-11-28).
//
// ★★★ WHY. Stuart, looking at a noisy background SSTV picture (Martin M2, 14230 kHz USB, 15:17 UTC on the Pi 500's RSP1B —
//     which was, at that moment, dropping ~25 s of IQ a minute from a CPU bug since fixed): "colour coded snr for all gallery
//     items would be useful so i can see if poor images are us or the signal. on the open image page and the list". Then:
//     "give WEFAX the NAVTEX treatment, a colour-coded SNR BAR down the LEFT SIDE of the image, line by line", for EVERY
//     image decoder. A bad picture from a good signal must be obviously OURS.
//
// ── The pieces ────────────────────────────────────────────────────────────────────────────────────────────────────
//  • THE LEDGER — one per PROCESS (= one radio, vibeserver@<serial>): every place OUR side throws capture away notes the
//    seconds it lost, by where: the radio's library (a USB / driver hole it reported), our capture queue (the DSP thread
//    behind), background decoding's front end (its queue, busy hand-overs), an IQ slice tap. Atomics, nothing else.
//  • THE TICK — what a decoder host hands its gallery tap before each block it decodes: the ledger as it stands, the host's
//    OWN queue losses (the decoder fell behind), the block's capture time, and the SNR measured on it (when it has one).
//  • THE TONE METER — an SNR for the audio picture modes (SSTV, WEFAX) where the decoder measures none the gallery can use:
//    the power in the picture's tone band over the noise density beside it, as SNR IN 2500 Hz (the convention
//    tools/sstv_bench synthesises at, so its curve sets the colours). On the decode thread, ~0.4 M multiply-adds a second.
//  • THE RECORDER — one per item: SNR peak / average / lowest, a time graph, a STRIP (one byte per line group: the SNR of
//    those lines and whether WE lost capture there), lines received / expected, the seconds we lost by source.
//  • THE RECORD — compact JSON members on the item's index line (",\"cq\":{…}"). An item with none (older builds, a kind
//    that measures nothing) simply has none: the clients draw nothing, never a fake value.
//
// ★★ "OURS" IS COUNTED, NEVER GUESSED: only the seconds a counter here says were thrown away. A fade, QRM or a bad aerial is
//    the signal's (it shows in the SNR); a hole in the capture is ours (it shows as ⚠ and hatches its lines in the strip).
// ★ BOUNDED (feedback_memory_floor_256mb): a recorder holds ≤ kMaxRows row bytes + ≤ kMaxSecs second bytes (~11 KB); the
//   record is ≤ ~1 KB of text. Nothing here allocates per sample.
#pragma once

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace vibe {
namespace capq {

// ── 1. The ledger: what OUR side threw away, by where ───────────────────────────────────────────────────────────────
enum Src : int { kRadio = 0, kCapture = 1, kBackground = 2, kSlice = 3, kSrcN = 4 };
/** The words for a source, in the open item's detail ("the radio's driver dropped IQ" …). */
inline const char* srcWords(int s) {
    switch (s) {
        case kRadio: return "the radio's driver dropped IQ";
        case kCapture: return "our capture queue overflowed (the server was behind)";
        case kBackground: return "background decoding's front end was behind";
        case kSlice: return "the IQ slice tap was behind";
        default: return "?";
    }
}
/** The index key of a source's seconds. */
inline const char* srcKey(int s) { static const char* const k[kSrcN] = { "lr", "lc", "lb", "lt" }; return s >= 0 && s < kSrcN ? k[s] : "l?"; }

struct Ledger {
    std::atomic<uint64_t> lostUs[kSrcN]{};
    std::atomic<uint64_t> events[kSrcN]{};
    std::atomic<uint64_t> gaps{0};          ///< holes that reached the DSP (g_iqGaps' twin)
    std::atomic<double>   rate{0};          ///< the capture rate now (Hz) — samples → seconds
};
inline Ledger& ledger() { static Ledger l; return l; }
inline void setCaptureRate(double hz) { if (hz > 0 && std::isfinite(hz)) ledger().rate.store(hz, std::memory_order_relaxed); }
inline void noteLostSec(int src, double sec) {
    if (src < 0 || src >= kSrcN || !(sec > 0) || !std::isfinite(sec)) return;
    ledger().lostUs[src].fetch_add((uint64_t)std::llround(std::min(sec, 86400.0) * 1e6), std::memory_order_relaxed);
    ledger().events[src].fetch_add(1, std::memory_order_relaxed);
}
/** `rate` 0 = the capture rate (setCaptureRate); none known = nothing counted (never a guessed duration). */
inline void noteLostSamples(int src, uint64_t n, double rate = 0) {
    if (!n) return;
    const double r = rate > 0 ? rate : ledger().rate.load(std::memory_order_relaxed);
    if (r > 0) noteLostSec(src, (double)n / r);
}
inline void noteGap() { ledger().gaps.fetch_add(1, std::memory_order_relaxed); }
/** ★ Which sources an item counts: the radio and the capture queue feed EVERY decoder; background decoding's front end
 *  only its own items; an IQ slice tap only the decoders it feeds (Band spots, the skimmers, a satellite's IQ). */
inline bool counts(int src, bool background, bool sliceFed) {
    return src == kRadio || src == kCapture || (src == kBackground && background) || (src == kSlice && sliceFed);
}

struct Snap { double lost[kSrcN] = {}; uint64_t events[kSrcN] = {}; uint64_t gaps = 0; };
inline Snap snap() {
    Snap s; Ledger& l = ledger();
    for (int i = 0; i < kSrcN; i++) { s.lost[i] = l.lostUs[i].load(std::memory_order_relaxed) / 1e6; s.events[i] = l.events[i].load(std::memory_order_relaxed); }
    s.gaps = l.gaps.load(std::memory_order_relaxed);
    return s;
}

// ── 2. The tick a host hands its tap ────────────────────────────────────────────────────────────────────────────────
struct Tick {
    double   utc = 0;            ///< the block's capture time, UTC seconds (0 = now)
    double   hostLostSec = 0;    ///< this decoder host's OWN queue losses, cumulative (it fell behind)
    uint64_t hostEvents = 0;
    Snap     proc;               ///< the process ledger, cumulative
    bool     haveSnr = false;    ///< the block carried an SNR measurement (sig / noise, linear, noise in 2500 Hz)
    double   sig = 0, noise = 0;
};

// ── 3. The tone meter (SSTV, WEFAX): SNR in 2500 Hz from the picture's audio ────────────────────────────────────────
/** ★ Box-averaged 48 kHz → 12 kHz (the host's own SSTV decimation), a 256-point Hann DFT every 50 ms over the bins of the
 *  signal band and a NOISE band where the picture puts (almost) nothing: signal = band power − the noise density over its
 *  bins; noise = the density over 2500 Hz. Only the bins it needs are computed (≈ 45 of 128).
 *  ★ The noise band is BELOW the picture's tones (250–850 Hz) and never above 2.6 kHz: an SSB filter's top edge (2.4–3 kHz)
 *    would starve an upper band of noise and read a weak signal as strong — the wrong way to be wrong.
 *  ★ Its limits (docs/v12/GALLERY-SNR.md): the picture's own FM sidebands leak into the noise band on busy detail, so very
 *    strong signals read low (a ceiling, measured by test-gallery-quality); colours turn at 3 / 6 dB, far under it.
 *  ★★★ b101 WEFAX'S NOISE IS ITS NOISE BAND'S QUIET PART, NOT ITS MEAN (RX888 12-04: Guangzhou XSQ 8412.5, a readable
 *    chart saved at −42.9 dB avg, −47.3 lo — the meter's own floor: the signal clamped to 1e-3 of the noise all chart long).
 *    A STANAG 4285 modem sat at 8408.6–8411.2 kHz, i.e. 0–600 Hz of the fax's USB audio — inside the old 250–850 Hz noise
 *    band, ~11 dB over the floor, louder there than the weak fax in its tones. Now WEFAX's noise band is every OTHER bin of
 *    450–1000 Hz (6 bins; a Hann window's neighbours are correlated, power ρ ≈ 0.44, two apart 0.03; clear of an SSB filter's
 *    low edge), each bin's power smoothed over ~0.5 s (kNoiseEma), and the noise density is the SECOND SMALLEST of them,
 *    corrected by that order statistic's expectation for noise (Blom: the smoothed bins are near-normal, σ = √(α/(2−α))).
 *    A neighbour may cover four of the six bins and the floor is still read (test-gallery-quality: 12 dB over the floor at
 *    250–600 Hz, the reading within 0.8 dB of the same picture's without it; the old mean of 250–850 Hz read it 12–25 dB
 *    low). Without a neighbour it reads as the mean did to 0.7 dB, −3 … 30 dB.
 *    SSTV keeps the mean of 250–850 (its VIS 1100 / sync 1200 leave no room; test-sstv-snr's own cases). */
class ToneMeter {
public:
    static constexpr int kN = 256, kHop = 600;   // 21 ms window, an estimate every 50 ms at 12 kHz
    static constexpr double kFs = 12000.0;
    static constexpr double kNoiseEma = 0.1;     ///< WEFAX: each noise bin's smoothing per estimate (~0.5 s)
    static constexpr int kQuietK = 2;            ///< …and the noise is the k-th smallest smoothed bin
    ToneMeter(double sigLo, double sigHi, double noiseLo, double noiseHi, bool quiet = false) : quiet_(quiet) {
        const double bin = kFs / kN;
        auto add = [&](double lo, double hi, std::vector<int>& out, int step) { for (int k = (int)std::ceil(lo / bin); k <= (int)std::floor(hi / bin); k += step) out.push_back(k); };
        add(sigLo, sigHi, sigBins_, 1); add(noiseLo, noiseHi, noiseBins_, quiet ? 2 : 1);
        np_.assign(noiseBins_.size(), 0.0); ema_.assign(noiseBins_.size(), 0.0);
        if (quiet) {   // E[k-th smallest of n] ≈ mean·(1 + z·σ), z by Blom's formula
            const int n = (int)noiseBins_.size();
            quietK_ = std::max(1, std::min(n, kQuietK));
            const double z = invNorm((quietK_ - 0.375) / (n + 0.25)), sd = std::sqrt(kNoiseEma / (2.0 - kNoiseEma));
            quietE_ = std::max(0.3, 1.0 + z * sd);
        }
        win_.resize(kN);
        for (int i = 0; i < kN; i++) win_[(size_t)i] = 0.5 - 0.5 * std::cos(2 * M_PI * i / (kN - 1));
        std::vector<int> all = sigBins_; all.insert(all.end(), noiseBins_.begin(), noiseBins_.end());
        bins_ = all;
        cs_.resize(all.size() * kN); sn_.resize(all.size() * kN);
        for (size_t b = 0; b < all.size(); b++)
            for (int i = 0; i < kN; i++) { const double a = 2 * M_PI * all[b] * i / kN; cs_[b * kN + (size_t)i] = (float)std::cos(a); sn_[b * kN + (size_t)i] = (float)std::sin(a); }
        ring_.assign(kN, 0.f);
    }
    /** SSTV: VIS 1100 / sync 1200 … white 2300. WEFAX: black 1500 … white 2300 (its FM sidebands spill ±200 Hz). */
    static ToneMeter sstv() { return ToneMeter(1050, 2450, 250, 850); }
    static ToneMeter wefax() { return ToneMeter(1350, 2450, 450, 1000, true); }
    void feed48k(const float* x, int n) {
        for (int i = 0; i < n; i++) {
            acc_ += x[i];
            if (++dec_ < 4) continue;
            ring_[(size_t)pos_] = acc_ * 0.25f; pos_ = (pos_ + 1) % kN; acc_ = 0; dec_ = 0;
            if (filled_ < kN) filled_++;
            if (++hop_ >= kHop && filled_ >= kN) { hop_ = 0; estimate(); }
        }
    }
    /** The estimates since the last take, averaged (linear powers); false = none yet. */
    bool take(double& sig, double& noise) {
        if (!n_) return false;
        sig = sSum_ / n_; noise = nSum_ / n_; sSum_ = nSum_ = 0; n_ = 0;
        return true;
    }
    static double db(double sig, double noise) { return 10 * std::log10(std::max(1e-12, sig) / std::max(1e-30, noise)); }
    /** The standard normal quantile (Acklam's rational approximation, |error| < 1.2e-9). */
    static double invNorm(double p) {
        static const double a[] = { -3.969683028665376e+01, 2.209460984245205e+02, -2.759285104469687e+02, 1.383577518672690e+02, -3.066479806614716e+01, 2.506628277459239e+00 };
        static const double b[] = { -5.447609879822406e+01, 1.615858368580409e+02, -1.556989798598866e+02, 6.680131188771972e+01, -1.328068155288572e+01 };
        static const double c[] = { -7.784894002430293e-03, -3.223964580411365e-01, -2.400758277161838e+00, -2.549732539343734e+00, 4.374664141464968e+00, 2.938163982698783e+00 };
        static const double d[] = { 7.784695709041462e-03, 3.224671290700398e-01, 2.445134137142996e+00, 3.754408661907416e+00 };
        p = std::min(1.0 - 1e-12, std::max(1e-12, p));
        if (p < 0.02425) { const double q = std::sqrt(-2 * std::log(p)); return (((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) / ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1); }
        if (p > 1 - 0.02425) { const double q = std::sqrt(-2 * std::log(1 - p)); return -(((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) / ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1); }
        const double q = p - 0.5, r = q * q;
        return (((((a[0] * r + a[1]) * r + a[2]) * r + a[3]) * r + a[4]) * r + a[5]) * q / (((((b[0] * r + b[1]) * r + b[2]) * r + b[3]) * r + b[4]) * r + 1);
    }
private:
    void estimate() {
        double pS = 0;
        const size_t ns = sigBins_.size();
        // ★ 12-08 the windowed ring ONCE per estimate (the same doubles), not re-read through a modulo for every bin
        wv_.resize(kN);
        for (int i = 0; i < kN; i++) wv_[(size_t)i] = ring_[(size_t)((pos_ + i) % kN)] * win_[(size_t)i];
        const double* wv = wv_.data();
        for (size_t b = 0; b < bins_.size(); b++) {
            double re = 0, im = 0;
            const float* c = &cs_[b * kN]; const float* s = &sn_[b * kN];
            for (int i = 0; i < kN; i++) { const double v = wv[i]; re += v * c[i]; im += v * s[i]; }
            const double p = re * re + im * im;
            if (b < ns) pS += p; else np_[b - ns] = p;
        }
        double dens = 0;
        if (np_.empty()) {}
        else if (quiet_) {   // ★★★ b101 the quiet part of the noise band (see the class note)
            for (size_t b = 0; b < np_.size(); ++b) ema_[b] = emaN_ ? ema_[b] + kNoiseEma * (np_[b] - ema_[b]) : np_[b];
            ++emaN_;
            srt_ = ema_;
            std::nth_element(srt_.begin(), srt_.begin() + (quietK_ - 1), srt_.end());
            dens = srt_[(size_t)(quietK_ - 1)] / quietE_;
        } else { for (double v : np_) dens += v; dens /= (double)np_.size(); }   // SSTV: the mean, as it always was
        const double sig = std::max(pS - dens * (double)ns, dens * 1e-3);
        const double noise = std::max(dens * (2500.0 / (kFs / kN)), 1e-30);
        sSum_ += sig; nSum_ += noise; n_++;
    }
    std::vector<int> sigBins_, noiseBins_, bins_;
    std::vector<double> win_, np_, ema_, srt_, wv_;
    bool quiet_ = false; int quietK_ = 1; double quietE_ = 1; uint64_t emaN_ = 0;
    std::vector<float> cs_, sn_, ring_;
    int pos_ = 0, filled_ = 0, hop_ = 0, dec_ = 0;
    float acc_ = 0;
    double sSum_ = 0, nSum_ = 0; int n_ = 0;
};

// ── 4. One byte: an SNR (whole dB) and "we lost capture here" ───────────────────────────────────────────────────────
/** bit 7 = OUR side lost capture in this span; bits 0–6: 0 = no measure, else dB + 40 (−39 … +87). */
inline uint8_t packDb(double db, bool lost, bool have = true) {
    uint8_t v = 0;
    if (have && std::isfinite(db)) v = (uint8_t)std::max(1, std::min(127, (int)std::lround(db) + 40));
    return (uint8_t)(v | (lost ? 0x80 : 0));
}
inline bool packedHave(uint8_t b) { return (b & 0x7f) != 0; }
inline int packedDb(uint8_t b) { return (int)(b & 0x7f) - 40; }
inline bool packedLost(uint8_t b) { return (b & 0x80) != 0; }

inline std::string b64(const std::vector<uint8_t>& v) {
    static const char* A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";   // base64url, no padding
    std::string o; o.reserve((v.size() + 2) / 3 * 4);
    for (size_t i = 0; i < v.size(); i += 3) {
        const uint32_t x = (uint32_t)v[i] << 16 | (i + 1 < v.size() ? (uint32_t)v[i + 1] << 8 : 0) | (i + 2 < v.size() ? v[i + 2] : 0);
        o += A[(x >> 18) & 63]; o += A[(x >> 12) & 63];
        if (i + 1 < v.size()) o += A[(x >> 6) & 63];
        if (i + 2 < v.size()) o += A[x & 63];
    }
    return o;
}
inline std::vector<uint8_t> unb64(const std::string& s) {
    auto val = [](char c) -> int { if (c >= 'A' && c <= 'Z') return c - 'A'; if (c >= 'a' && c <= 'z') return c - 'a' + 26;
                                   if (c >= '0' && c <= '9') return c - '0' + 52; if (c == '-' || c == '+') return 62; if (c == '_' || c == '/') return 63; return -1; };
    std::vector<uint8_t> o; uint32_t acc = 0; int bits = 0;
    for (char c : s) { const int v = val(c); if (v < 0) break; acc = acc << 6 | (uint32_t)v; bits += 6; if (bits >= 8) { bits -= 8; o.push_back((uint8_t)(acc >> bits)); } }
    return o;
}

// ── 5. The record ───────────────────────────────────────────────────────────────────────────────────────────────────
/** ★ A capture is OURS-DEGRADED from this many seconds lost (≈ one WEFAX line, two SSTV lines): the ⚠ badge. Less is still
 *  counted and said in the detail ("0.2 s lost on our side, minor"). Keep with src/utils/captureQuality.ts. */
static constexpr double kOursBadSec = 0.5;
static constexpr size_t kMaxStrip = 256, kMaxGraph = 60, kMaxRows = 8192, kMaxSecs = 4 * 3600;

struct Quality {
    bool   have = false;          ///< anything at all (health alone counts: a kind with no SNR still says "clean capture")
    std::string sm;               ///< the SNR scale's key (src/utils/snrColour.ts): "sstv", "wefax", "lrpt", "navtex", "ft8" …
    bool   haveSnr = false;
    double avg = 0, lo = 0, hi = 0;   ///< dB: the mean (of powers), the lowest and highest SECOND
    int    n = 0;                 ///< seconds measured
    double t0 = 0, t1 = 0;        ///< UTC: received from / to
    double lost[kSrcN + 1] = {};  ///< seconds OUR side lost, by source; [kSrcN] = the decoder's own queue
    uint64_t gaps = 0;            ///< holes that reached the DSP during the item
    std::vector<uint8_t> strip;   ///< line groups top to bottom (packDb)
    int    rows = 0;              ///< the picture's lines the strip spans (it is stretched to the picture's height)
    int    got = -1, expect = -1; ///< lines received / expected (−1 = not known)
    std::vector<uint8_t> graph;   ///< the time graph: mean per point (packDb, lost bit = we lost capture then)
    std::vector<uint8_t> gLo, gHi;///< …the lowest / highest second in each point
    int    graphSec = 1;          ///< seconds a point
    std::vector<uint8_t> act;     ///< ★★ b101 the clean-up ACTIVE per strip group: bit 0 the radar canceller (bit 1 was the FM
                                  ///<   tracking filter, removed 12-04: never set now, old items keep it)
    double lostTotal() const { double s = 0; for (double v : lost) s += v; return s; }
    bool   ours() const { return lostTotal() >= kOursBadSec; }
    /** The members for the index line, ",\"cq\":{…}" — "" when there is nothing. */
    std::string json() const {
        if (!have) return "";
        std::string o = ",\"cq\":{\"v\":1"; char b[96];
        if (!sm.empty()) o += ",\"sm\":\"" + sm + "\"";
        if (haveSnr) { std::snprintf(b, sizeof b, ",\"a\":%.1f,\"lo\":%.1f,\"hi\":%.1f,\"n\":%d", avg, lo, hi, n); o += b; }
        if (t0 > 0) { std::snprintf(b, sizeof b, ",\"t0\":%.0f,\"t1\":%.0f", t0, std::max(t0, t1)); o += b; }
        std::snprintf(b, sizeof b, ",\"ls\":%.1f", lostTotal()); o += b;
        for (int s = 0; s < kSrcN; s++) if (lost[s] >= 0.05) { std::snprintf(b, sizeof b, ",\"%s\":%.1f", srcKey(s), lost[s]); o += b; }
        if (lost[kSrcN] >= 0.05) { std::snprintf(b, sizeof b, ",\"ld\":%.1f", lost[kSrcN]); o += b; }
        if (gaps) o += ",\"gp\":" + std::to_string((unsigned long long)gaps);
        if (!strip.empty() && rows > 0) o += ",\"st\":\"" + b64(strip) + "\",\"rows\":" + std::to_string(rows);
        if (got >= 0) o += ",\"lg\":" + std::to_string(got);
        if (expect > 0) o += ",\"le\":" + std::to_string(expect);
        if (!graph.empty()) o += ",\"tg\":\"" + b64(graph) + "\",\"tgn\":\"" + b64(gLo) + "\",\"tgx\":\"" + b64(gHi) + "\",\"tgs\":" + std::to_string(graphSec);
        // ★★ b101 "ca": where the interference clean-up worked (the strip's groups) — only when it ever did: an item it never
        //    touched (and every older one) has no bar
        bool anyAct = false; for (uint8_t b : act) anyAct |= (b & 3) != 0;
        if (anyAct) o += ",\"ca\":\"" + b64(act) + "\"";
        return o + "}";
    }
};

/** The scale's colour edges (dB) for the server's own words — the margins of src/utils/snrColour.ts (red under thr + 3,
 *  green from thr + 6). Unknown key: no colour words (the number alone). Keep with SNR_SCALES. */
inline bool scaleThr(const std::string& sm, double& thr) {
    struct K { const char* k; double t; };
    static const K ks[] = { {"sstv", 0}, {"wefax", 0}, {"lrpt", 4}, {"navtex", 6}, {"ft8", -21}, {"ft4", -16}, {"ft2", -13},
                            {"js8", -20}, {"wspr", -28}, {"aprs", 6}, {"ais", 9}, {"ism", 6.5}, {"orbcomm", 5.5} };
    for (const K& k : ks) if (sm == k.k) { thr = k.t; return true; }
    return false;
}
/** "Signal 18 dB · clean capture" / "Signal 4 dB · weak signal" / "Signal 19 dB · 22 s of IQ lost on our side" — the verdict
 *  in words (the file's head; the clients make the same from the record: src/utils/captureQuality.ts verdict). */
inline std::string verdict(const Quality& q) {
    if (!q.have) return "";
    char b[160];
    const double ls = q.lostTotal();
    std::string sig;
    if (q.haveSnr) { std::snprintf(b, sizeof b, "Signal %.0f dB", q.avg); sig = b; }
    if (ls >= kOursBadSec) {
        std::snprintf(b, sizeof b, "%s%.0f s of IQ lost on our side", sig.empty() ? "" : (sig + " \xc2\xb7 ").c_str(), std::max(1.0, std::round(ls)));
        return b;
    }
    std::string what = "clean capture";
    double thr = 0;
    if (q.haveSnr && scaleThr(q.sm, thr)) {
        const double m = q.avg - thr;
        what = m < 3 ? "weak signal" : m < 6 ? "marginal signal" : "clean capture";
    }
    if (sig.empty()) { what[0] = (char)std::toupper((unsigned char)what[0]); return what; }
    return sig + " \xc2\xb7 " + what;
}
/** The file's head line: the verdict, then the figures ("SNR 8.1 dB avg · −1.8 lowest · 15.7 highest (in 2500 Hz)"). */
inline std::string headLine(const Quality& q) {
    if (!q.have) return "";
    std::string o = "Capture: " + verdict(q);
    char b[200];
    if (q.haveSnr) { std::snprintf(b, sizeof b, "\nSNR %.1f dB avg \xc2\xb7 %.1f lowest \xc2\xb7 %.1f highest", q.avg, q.lo, q.hi); o += b; }
    if (q.got >= 0 && q.expect > 0) { std::snprintf(b, sizeof b, "\nLines %d of %d (%.0f %%)", q.got, q.expect, 100.0 * q.got / q.expect); o += b; }
    const double ls = q.lostTotal();
    if (ls >= 0.05) {
        std::snprintf(b, sizeof b, "\nLost on our side: %.1f s", ls); o += b;
        bool first = true;
        for (int s = 0; s <= kSrcN; s++) if (q.lost[s] >= 0.05) {
            std::snprintf(b, sizeof b, "%s%.1f s %s", first ? " (" : "; ", q.lost[s], s < kSrcN ? srcWords(s) : "the decoder fell behind"); o += b; first = false;
        }
        if (!first) o += ")";
    }
    return o;
}

// ── 5b. The loss clock: OUR losses over any span, for items assembled after the fact (a NAVTEX message, a run, a card) ─
/** ★ Keeps the cumulative losses only where they CHANGE (holes are rare), at most one point a second and ≤ kPoints of them
 *  (full: the older half thinned, so old spans read coarser but never wrong in total): 256 × 56 bytes = 14 KB a tap.
 *  `between(t0, t1)` = what was lost in [t0, t1]. */
class LossClock {
public:
    static constexpr size_t kPoints = 256;
    void tick(const Tick& t, bool background, bool sliceFed = false) {
        Pt p; p.utc = t.utc > 0 ? t.utc : 0;
        for (int i = 0; i < kSrcN; i++) p.lost[i] = counts(i, background, sliceFed) ? t.proc.lost[i] : 0;
        p.lost[kSrcN] = t.hostLostSec; p.gaps = t.proc.gaps;
        have_ = true; last_ = p;
        if (pts_.empty()) { pts_.push_back(p); return; }
        const Pt& b = pts_.back();
        bool changed = p.gaps != b.gaps;
        for (int i = 0; i <= kSrcN && !changed; i++) changed = p.lost[i] > b.lost[i] + 1e-6;
        if (!changed) return;
        // ★ a second's worth of drops is one change point (moved by under a second); full = the OLDER half thinned
        //   (every other point goes), so a busy hour keeps its shape and old spans stay readable, coarser
        if (pts_.size() > 1 && p.utc - pts_.back().utc < 1.0) { const double u = pts_.back().utc; pts_.back() = p; pts_.back().utc = u; return; }
        if (pts_.size() >= kPoints) {
            // the point whose neighbours are closest in time goes: the points stay spread over the whole span
            size_t best = 1; double gap = 1e300;
            for (size_t i = 1; i + 1 < pts_.size(); i++) { const double g = pts_[i + 1].utc - pts_[i - 1].utc; if (g < gap) { gap = g; best = i; } }
            pts_.erase(pts_.begin() + (long)best);
        }
        pts_.push_back(p);
    }
    bool have() const { return have_; }
    /** Fill `q.lost` / `q.gaps` with what was lost between t0 and t1 (UTC seconds), and mark it had. */
    void between(double t0, double t1, Quality& q) const {
        if (!have_) return;
        const Pt a = at(t0), b = at(t1 <= 0 ? last_.utc : t1);
        for (int i = 0; i <= kSrcN; i++) q.lost[i] = std::max(0.0, b.lost[i] - a.lost[i]);
        q.gaps = b.gaps >= a.gaps ? b.gaps - a.gaps : 0;
        q.have = true;
        if (q.t0 <= 0) { q.t0 = t0; q.t1 = std::max(t0, t1); }
    }
private:
    struct Pt { double utc = 0; double lost[kSrcN + 1] = {}; uint64_t gaps = 0; };
    /** The cumulative state as it stood at `utc`: the last change point at or before it (the first, if none). */
    Pt at(double utc) const {
        if (pts_.empty()) return last_;
        Pt r = pts_.front();
        for (const Pt& p : pts_) { if (p.utc <= utc) r = p; else break; }
        if (utc >= last_.utc) return last_;
        return r;
    }
    std::vector<Pt> pts_;
    Pt last_; bool have_ = false;
};

// ── 6. The recorder (one per item)──────────────────────────────────────────────────────────────────────────────────
class Recorder {
public:
    /** `sm` the scale key; `background` — an item of background decoding (its front end's losses are its own; a listener's
     *  decoder does not count them). Begun again for every item (a tap's next picture). */
    void begin(const std::string& sm, bool background, double utc, bool sliceFed = false) {
        sm_ = sm; bg_ = background; slice_ = sliceFed; on_ = true;
        t0_ = utc; t1_ = utc;
        rows_.clear(); secs_.clear(); secLo_.clear(); secHi_.clear(); secLost_.clear(); act_.clear();
        rowS_ = rowN_ = 0; rowK_ = 0; rowLost_ = false; lastRowHave_ = false;
        secS_ = secN_ = 0; secK_ = 0; secMin_ = 1e9; secMax_ = -1e9; secLostNow_ = false;
        secStart_ = utc; graphStart_ = 0;
        sumS_ = sumN_ = 0; nS_ = 0; lo_ = 1e9; hi_ = -1e9; got_ = 0;
        base_ = last_; have0_ = haveLast_;
    }
    bool on() const { return on_; }
    /** The host's tick (before each block). Notes OUR losses since the last tick; an SNR the block carried is measured now. */
    void tick(const Tick& t) {
        const double now = t.utc > 0 ? t.utc : t1_;
        if (haveLast_ && on_ && lostOf(t) > lostOf(last_) + 1e-6) { rowLost_ = true; secLostNow_ = true; }
        last_ = t; haveLast_ = true;
        if (!on_) return;
        if (!have0_) { base_ = t; have0_ = true; }
        if (t.haveSnr) snr(t.sig, t.noise, now); else roll(now);
        if (now > t1_) t1_ = now;
    }
    /** An SNR (linear powers) measured at `now` — into its second and the picture line being decoded. */
    void snr(double sig, double noise, double now) {
        if (!on_ || !(noise > 0) || !std::isfinite(sig) || !std::isfinite(now)) return;
        roll(now);
        const double db = ToneMeter::db(sig, noise);
        secS_ += sig; secN_ += noise; secK_++; secMin_ = std::min(secMin_, db); secMax_ = std::max(secMax_, db);
        rowS_ += sig; rowN_ += noise; rowK_++;
        if (now > t1_) t1_ = now;
    }
    /** An SNR known only in dB (LRPT's reading, a spot's SNR). */
    void snrDb(double db, double now) { if (std::isfinite(db)) snr(std::pow(10.0, std::max(-60.0, std::min(90.0, db)) / 10), 1.0, now); }
    /** A picture line arrived (decode order): it takes the SNR measured since the line before (or that line's, when the
     *  meter has not spoken since) and whether OUR side lost capture since. */
    void line(int row) {
        if (!on_ || row < 0 || row >= (int)kMaxRows) return;
        if ((size_t)row >= rows_.size()) rows_.resize((size_t)row + 1, 0);
        if ((size_t)row >= act_.size()) act_.resize((size_t)row + 1, 0);
        if (!(act_[(size_t)row] & 0x80)) act_[(size_t)row] = (uint8_t)(0x80 | actNow_);   // ★★ b101 first receipt only
        // ★ A REDRAW (SSTV's slant correction, a WEFAX re-send) sends a line again by index: it keeps the SNR it was
        //   RECEIVED with, and takes nothing measured since (that belongs to the line being received now).
        if (packedHave(rows_[(size_t)row])) return;
        const bool have = rowK_ > 0 || lastRowHave_;
        const double db = rowK_ > 0 ? ToneMeter::db(rowS_, rowN_) : lastRowDb_;
        if (!packedHave(rows_[(size_t)row]) && have) got_++;
        rows_[(size_t)row] = packDb(db, rowLost_ || packedLost(rows_[(size_t)row]), have);
        if (rowK_ > 0) { lastRowDb_ = db; lastRowHave_ = true; }
        rowS_ = rowN_ = 0; rowK_ = 0; rowLost_ = false;
    }
    /** ★★ b101 The interference clean-up's state from now on (bit 0 the radar canceller engaged; bit 1, the removed
     *  tracking filter, is never sent now):
     *  each picture line takes the state it was RECEIVED under (a redraw keeps it, as it keeps its SNR). */
    void active(uint8_t bits) { actNow_ = (uint8_t)(bits & 3); }
    /** Set a row's byte outright (LRPT maps its strips after the pass). */
    void setRow(int row, uint8_t b) {
        if (!on_ || row < 0 || row >= (int)kMaxRows) return;
        if ((size_t)row >= rows_.size()) rows_.resize((size_t)row + 1, 0);
        if (!packedHave(rows_[(size_t)row]) && packedHave(b)) got_++;
        rows_[(size_t)row] = b;
    }
    /** Whether OUR side lost capture in the second holding `utc`. */
    bool lostAt(double utc) const {
        if (secLost_.empty() || !(utc >= graphStart_)) return false;
        const size_t i = (size_t)(utc - graphStart_);
        return i < secLost_.size() && secLost_[i];
    }
    /** The mean SNR (dB) of the second holding `utc`; NaN = none measured then. */
    double snrAt(double utc) const {
        if (secs_.empty() || !(utc >= graphStart_)) return NAN;
        const size_t i = (size_t)(utc - graphStart_);
        return i < secs_.size() && packedHave(secs_[i]) ? (double)packedDb(secs_[i]) : NAN;
    }
    /** Close the open second now (LRPT reads snrAt / lostAt before end). */
    void flushSecond(double utc) { if (on_) { roll(utc); if (secK_ > 0 || secLostNow_) { closeSecond(); secStart_ += 1.0; } } }
    /** End the item: `rows` = the picture's height (0 = no strip), `expect` = lines it should have (−1 = not known). */
    Quality end(double utc, int rows = 0, int expect = -1) {
        Quality q;
        if (!on_) return q;
        if (utc > 0) roll(utc);
        if (secK_ > 0 || secLostNow_) closeSecond();
        on_ = false;
        q.have = true; q.sm = sm_; q.t0 = t0_; q.t1 = std::max(t1_, utc);
        if (nS_ > 0) { q.haveSnr = true; q.avg = ToneMeter::db(sumS_, sumN_); q.lo = lo_; q.hi = hi_; q.n = nS_; }
        if (haveLast_ && have0_) {
            for (int s = 0; s < kSrcN; s++) {
                if (!counts(s, bg_, slice_)) continue;
                q.lost[s] = std::max(0.0, last_.proc.lost[s] - base_.proc.lost[s]);
            }
            q.lost[kSrcN] = std::max(0.0, last_.hostLostSec - base_.hostLostSec);
            q.gaps = last_.proc.gaps >= base_.proc.gaps ? last_.proc.gaps - base_.proc.gaps : 0;
        }
        if (rows > 0 && !rows_.empty()) {
            rows_.resize((size_t)std::min<int>(rows, (int)kMaxRows), 0);
            const size_t n = rows_.size(), per = (n + kMaxStrip - 1) / kMaxStrip;
            for (size_t a = 0; a < n; a += per) {   // ★ a group takes its WORST line (NAVTEX's rule) and any loss in it
                const size_t e = std::min(n, a + per);
                bool lost = false, have = false; int worst = 999;
                for (size_t k = a; k < e; k++) { lost |= packedLost(rows_[k]); if (packedHave(rows_[k])) { have = true; worst = std::min(worst, packedDb(rows_[k])); } }
                q.strip.push_back(packDb(worst, lost, have));
            }
            q.rows = rows;
            q.got = std::min(got_, rows);
            // ★★ b101 the clean-up's activity in the strip's own groups (a group is active if any line in it was)
            bool any = false;
            for (size_t a = 0; a < n; a += per) {
                uint8_t b = 0;
                for (size_t k = a; k < std::min(n, a + per); k++) if (k < act_.size()) b |= (uint8_t)(act_[k] & 3);
                q.act.push_back(b); any |= b != 0;
            }
            if (!any) q.act.clear();
        }
        if (expect > 0) q.expect = expect;
        if (!secs_.empty()) {
            const size_t n = secs_.size(), per = (n + kMaxGraph - 1) / kMaxGraph;
            q.graphSec = (int)per;
            for (size_t a = 0; a < n; a += per) {
                const size_t e = std::min(n, a + per);
                double s = 0; int k = 0, lo = 999, hi = -999; bool lost = false;
                for (size_t i = a; i < e; i++) {
                    lost |= secLost_[i] != 0;
                    if (!packedHave(secs_[i])) continue;
                    s += std::pow(10.0, packedDb(secs_[i]) / 10.0); k++;
                    lo = std::min(lo, packedDb(secLo_[i])); hi = std::max(hi, packedDb(secHi_[i]));
                }
                q.graph.push_back(packDb(k ? 10 * std::log10(s / k) : 0, lost, k > 0));
                q.gLo.push_back(packDb(lo, false, k > 0)); q.gHi.push_back(packDb(hi, false, k > 0));
            }
        }
        return q;
    }
private:
    double lostOf(const Tick& t) const {
        double s = t.hostLostSec;
        for (int i = 0; i < kSrcN; i++) if (counts(i, bg_, slice_)) s += t.proc.lost[i];
        return s;
    }
    /** Close every whole second `now` has passed (bounded: a clock jump restarts the second, never loops for hours). */
    void roll(double now) {
        if (!(now >= secStart_)) { if (now + 5 < secStart_) secStart_ = now; return; }
        if (now - secStart_ > 7200) { closeSecond(); secStart_ = std::floor(now); return; }
        while (now >= secStart_ + 1.0) { closeSecond(); secStart_ += 1.0; }
    }
    void closeSecond() {
        const bool have = secK_ > 0;
        const double db = have ? ToneMeter::db(secS_, secN_) : 0;
        if (have) { sumS_ += secS_ / secK_; sumN_ += secN_ / secK_; nS_++; lo_ = std::min(lo_, db); hi_ = std::max(hi_, db); }
        // ★ the graph starts at the first second measured (or lost); after that every second has its byte
        if ((have || secLostNow_ || !secs_.empty()) && secs_.size() < kMaxSecs) {
            if (secs_.empty()) graphStart_ = secStart_;
            secs_.push_back(packDb(db, false, have));
            secLo_.push_back(packDb(have ? secMin_ : 0, false, have)); secHi_.push_back(packDb(have ? secMax_ : 0, false, have));
            secLost_.push_back(secLostNow_ ? 1 : 0);
        }
        secS_ = secN_ = 0; secK_ = 0; secMin_ = 1e9; secMax_ = -1e9; secLostNow_ = false;
    }
    std::string sm_;
    bool bg_ = false, slice_ = false, on_ = false;
    double t0_ = 0, t1_ = 0;
    Tick last_, base_; bool haveLast_ = false, have0_ = false;
    std::vector<uint8_t> rows_, secs_, secLo_, secHi_, secLost_;
    std::vector<uint8_t> act_; uint8_t actNow_ = 0;   // ★★ b101 per row: 0x80 = stamped, bits 0–1 the clean-up then
    double rowS_ = 0, rowN_ = 0; int rowK_ = 0; bool rowLost_ = false;
    double lastRowDb_ = 0; bool lastRowHave_ = false;
    double secS_ = 0, secN_ = 0, secMin_ = 1e9, secMax_ = -1e9; int secK_ = 0; bool secLostNow_ = false;
    double secStart_ = 0, graphStart_ = 0;
    double sumS_ = 0, sumN_ = 0, lo_ = 1e9, hi_ = -1e9; int nS_ = 0;
    int got_ = 0;
};

} // namespace capq
} // namespace vibe
