// vibe_voice_band.h — ★★★ B105 THE BAND VOICE DETECTOR: EVIDENCE OVER TIME (Stuart 12-20: the voice labels "need a big
// sensitivity boost and have done since they were put in"). Our own; no outside code or model. Pure, like vibe_voice_core.h:
// one averaged power row a frame in, a list of vibevoice::Voice out.
//
// ── WHY ──────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  vibe_voice_core's Tracker asks ONE 0.25 s row to show 1.5 kHz of bins all 6 dB over the floor. A weak or fading voice
//  breaks into short runs, every piece is refused, and nothing is added up — while the eye follows it down the waterfall. On
//  ten recorded minutes of 40 m + 80 m (the Air, 12-20) it listed 6 of 17 voices a speech recogniser confirmed, and spent
//  nearly as long on broadcasters. It stays for the satellites and for the scanner's watch windows (an EAM's first second).
//
// ── HOW ──────────────────────────────────────────────────────────────────────────────────────────────────────────────────
//  1. The floor is LOCAL (25th percentile over ~14 kHz, smoothed); each bin's level is clipped at 10 dB (no bin decides).
//  2. WHAT STANDS STILL FADES: each bin's own slow 20th percentile is taken off, so carriers and steady blocks go in seconds.
//  3. A VOICE-WIDE WINDOW (2.3 kHz) at every bin, less the row's median (band-wide noise bursts), averaged ~1.5 s: the best
//     non-overlapping windows are the candidates. 38 bins × 6 rows: half a dB of mean excess is far outside the noise.
//  4. IS IT SPEECH? Energy in most of the window (act), not in a few bins (peak), coming and going (mod, rel), and ★ THE SHAPE
//     INSIDE IT CHANGING ROW TO ROW faster than the band's own noise does (dz, as a ratio to the measured noise): every real voice
//     was ≥ 1.31, nearly all data, radar and fading carriers below.
//  5. ★ BROADCASTERS BY THEIR MIRROR: an AM station's two sidebands are the same bins mirrored about a standing carrier. The
//     bin-by-bin correlation over 10 s is 0.25–0.85 for them and 0.00–0.08 for a bare carrier. Nothing is listed within
//     5.2 kHz of one, nor beside a strong carrier until it has been judged.
//  6. Each voice keeps a score that rises with good rows and falls without: one list entry a voice (windows that OVERLAP are
//     one voice), held through pauses.
#pragma once

#include "vibe_voice_core.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <vector>

namespace vibevoice {

class BandVoices {
public:
    explicit BandVoices(bool usbConvention, double keepSec = 300.0) : usb_(usbConvention), keep_(keepSec) {}

    void frame(const float* pw, int n, double hz0, double binHz, double t) {
        if (n < 64 || !(binHz > 0)) return;
        if (n != n_ || binHz != bh_ || hz0 != hz0_) reset_(n, hz0, binHz);
        if (n_ < w_ * 3) return;
        t_ = t; ++frames_;
        level_(pw);
        if (frames_ < kWarm) return;
        if (frames_ % 4 == 0) { broadcasters_(); edgeBroadcaster_(); }
        candidates_();
        follow_();
    }
    std::vector<Voice> voices(Stage minStage = Stage::Fast) const {
        std::vector<Voice> out;
        for (const auto& x : vs_) if (x.listed && (int)x.v.stage >= (int)minStage) { Voice y = x.v; y.active = x.on; out.push_back(y); }
        std::sort(out.begin(), out.end(), [](const Voice& a, const Voice& b) {
            if (a.active != b.active) return a.active;
            return a.active ? a.snrDb > b.snrDb : a.lastT > b.lastT; });
        return out;
    }
    std::vector<Voice> all() const { std::vector<Voice> o; for (const auto& x : vs_) o.push_back(x.v); return o; }
    /** Beside a broadcaster (or a strong carrier not judged yet)? */
    bool nearBroadcast(double lo, double hi) const {
        for (const auto& kv : am_) if (t_ - kv.second.saidT < kAmHoldSec && lo < kv.second.hz + kAmReachHz && hi > kv.second.hz - kAmReachHz) return true;
        return false;
    }
    /** Watched for a while here and its shape does not change as speech does: data, radar, a fading carrier. */
    bool plainlyNot(double lo, double hi, double dz = kNotSpeechDz) const {
        for (const auto& x : vs_) if (std::min(x.hi, hi) - std::max(x.lo, lo) > 700.0 && x.v.frames >= 12 && x.f.dz < dz) return true;
        return false;
    }
    bool warm() const { return frames_ >= kWarm; }
    struct Level { double step = -1, narrow = 0; int rows = 0; };
    /** The last ~4 s of a span, as powers (nothing clipped): how far the level moves row to row while it is on, and how much of
     *  it sits in one 250 Hz stretch. */
    Level level(double lo, double hi) {
        Level out; if (frames_ < kWarm) return out;
        const int a = std::max(0, (int)std::floor((lo - hz0_) / bh_)), b = std::min(n_ - 1, (int)std::ceil((hi - hz0_) / bh_)), w = b - a + 1; if (w < 6) return out;
        // ★ a standing carrier beside the voice is not part of it (its power would read as a steady level, or as a lone tone)
        skip_.assign((size_t)w, 0);
        for (int i = 0; i < w; ++i) { const int j = a + i; if (q_[(size_t)j] < 4.f || !stands_(j) || j < 5 || j + 5 >= n_) continue;
            if (mean_[(size_t)j] - std::max(mean_[(size_t)j - 4], mean_[(size_t)j + 4]) > 6.f) for (int k = std::max(0, i - 3); k <= std::min(w - 1, i + 3); ++k) skip_[(size_t)k] = 1; }
        float p[kHist]; prof_.assign((size_t)w, 0.f); float top = 0;
        for (int r = 0; r < kHist; ++r) { const float* L = row_(lin_, kHist, r, n_) + a; float s = 0; for (int i = 0; i < w; ++i) if (!skip_[(size_t)i]) { s += L[i]; prof_[(size_t)i] += L[i]; } p[r] = s; top = std::max(top, s); }
        std::vector<float> st; const float on = std::max(top * 0.02f, 0.6f * w);
        for (int r = 0; r + 1 < kHist; ++r) if (p[r] > on || p[r + 1] > on) st.push_back(10.f * std::fabs(std::log10(std::max(p[r], on * 0.5f) / std::max(p[r + 1], on * 0.5f))));
        out.rows = (int)st.size(); if (out.rows >= 5) out.step = median_(st);
        const int k = std::max(3, (int)std::lround(250.0 / bh_)); float sum = 0, best = 0, all = 0;
        for (int i = 0; i < w; ++i) { const float v = std::max(0.f, prof_[(size_t)i]); all += v; sum += v; if (i >= k) sum -= std::max(0.f, prof_[(size_t)(i - k)]); best = std::max(best, sum); }
        out.narrow = all > 0 ? best / all : 0; return out;
    }
    static constexpr double kNotSpeechDz = 1.1;
    /** The broadcasters found (RF Hz of their carriers) — the tests. */
    std::vector<double> broadcastCarriers() const { std::vector<double> o; for (const auto& kv : am_) if (t_ - kv.second.saidT < kAmHoldSec) o.push_back(kv.second.hz); return o; }

private:
    static constexpr int kWarm = 16, kHist = 16, kLong = 40;
    static constexpr double kAmHoldSec = 60.0, kAmReachHz = 5200.0;
    struct Feat { double act = 0, rel = 0, dz = 0, lean = 0; };
    struct Cand { int s = 0; double y = 0, snr = 0; Feat f; bool good = false, am = false; };
    struct Track { Voice v; Feat f; double lo = 0, hi = 0, ev = 0; bool on = false, listed = false, seen = false; std::vector<float> prof; };
    struct Carrier { double hz = 0, score = 0, saidT = -1e9, seenT = 0; int judged = 0; };

    void reset_(int n, double hz0, double bh) {
        n_ = n; hz0_ = hz0; bh_ = bh; frames_ = 0; nz_ = 0;
        w_ = std::max(12, (int)std::lround(2300.0 / bh)); blk_ = std::max(8, (int)std::lround(2000.0 / bh));
        ya_.assign((size_t)std::max(1, n - w_ + 1), 0.f); q_.assign((size_t)n, -1.5f); mean_.assign((size_t)n, 0.f); slow_.assign((size_t)n, 0.f); dev_.assign((size_t)n, 0.f); gone_.assign((size_t)n, 0.f); floorB_.clear();
        lw_.assign((size_t)kHist * n, 0.f); lraw_.assign((size_t)kLong * n, 0.f); lin_.assign((size_t)kHist * n, 0.f); x_.assign((size_t)kHist * ya_.size(), 0.f);
        lv_.assign((size_t)n, 0.f); cs_.assign((size_t)n + 1, 0.0);
        vs_.clear(); am_.clear();
    }
    float* row_(std::vector<float>& r, int depth, int back, int width) { const int i = ((frames_ - 1 - back) % depth + depth) % depth; return r.data() + (size_t)i * width; }
    static float median_(std::vector<float>& v) { const size_t k = v.size() / 2; std::nth_element(v.begin(), v.begin() + (long)k, v.end()); return v[k]; }

    void level_(const float* pw) {
        // the local floor: one figure a ~2 kHz block over ~14 kHz, smoothed in time, interpolated between blocks
        const int nb = std::max(1, n_ / blk_);
        const bool first = floorB_.empty(); if (first) floorB_.assign((size_t)nb, 0.f);
        for (int j = 0; j < nb; ++j) {
            const int a = std::max(0, (j - 3) * blk_), b = std::min(n_, (j + 4) * blk_);
            tmp_.clear(); for (int i = a; i < b; i += 3) tmp_.push_back(pw[i]);   // (every third bin: ~75 of them)
            const size_t k = tmp_.size() / 4; std::nth_element(tmp_.begin(), tmp_.begin() + (long)k, tmp_.end());
            const float f = std::max(1e-30f, tmp_[k]);
            floorB_[(size_t)j] = first ? f : floorB_[(size_t)j] + 0.35f * (f - floorB_[(size_t)j]);
        }
        float* li = row_(lin_, kHist, 0, n_); float* lr = row_(lraw_, kLong, 0, n_); float* lw = row_(lw_, kHist, 0, n_);
        const float ma = 1.f / (float)std::min(frames_, kLong);
        for (int i = 0; i < n_; ++i) {
            const double p = (i + 0.5) / blk_ - 0.5; const int j = std::max(0, std::min(nb - 1, (int)std::floor(p))), j2 = std::min(nb - 1, j + 1);
            const double u = std::max(0.0, std::min(1.0, p - j)), fl = floorB_[(size_t)j] * (1 - u) + floorB_[(size_t)j2] * u;
            const float d = (10.f * std::log10(std::max(1e-30f, pw[i]) / (float)fl));
            mean_[(size_t)i] += (d - mean_[(size_t)i]) * ma;
            gone_[(size_t)i] += ((d < 8.f ? 1.f : 0.f) - gone_[(size_t)i]) * ma;
            li[i] = pw[i] / (float)fl - 1.39f;   // (the mean of the noise is that much over its 25th percentile's floor)
            dev_[(size_t)i] += (std::fabs(d - mean_[(size_t)i]) - dev_[(size_t)i]) * ma;
            lv_[(size_t)i] = d - 1.45f;
            slow_[(size_t)i] += (std::max(-3.f, d) - slow_[(size_t)i]) * std::max(0.12f, 1.f / (float)frames_);
        }
        // ★★ A LOUD VOICE IS MEASURED AGAINST ITSELF: clipped at 10 dB over the noise it would be a solid, steady block and be
        //   thrown out as one. Where the whole neighbourhood (±1 kHz, the mean of the dB — a lone carrier barely counts) runs more than
        //   5 dB up, the levels there are taken down by the excess; steady data stays steady, speech shows its syllables.
        cs_[0] = 0; for (int i = 0; i < n_; ++i) cs_[(size_t)i + 1] = cs_[(size_t)i] + slow_[(size_t)i];
        const int hw = std::max(4, (int)std::lround(1000.0 / bh_));
        for (int i = 0; i < n_; ++i) {
            const int a = std::max(0, i - hw), b = std::min(n_, i + hw + 1);
            const float up = std::max(0.f, (float)((cs_[(size_t)b] - cs_[(size_t)a]) / (b - a)) - 5.f);
            lv_[(size_t)i] = std::max(-3.f, std::min(10.f, lv_[(size_t)i] - up));
        }
        tmp_.clear(); for (int i = 0; i < n_; i += 4) tmp_.push_back(lv_[(size_t)i]);
        const float med = median_(tmp_);
        for (int i = 0; i < n_; ++i) lr[i] = lv_[(size_t)i] - med;
        if (frames_ == kWarm) for (int i = 0; i < n_; ++i) {   // ★ the standing level, from what has been heard so far
            float s[kWarm]; for (int k = 0; k < kWarm; ++k) s[k] = row_(lraw_, kLong, k, n_)[i];
            std::nth_element(s, s + 3, s + kWarm); q_[(size_t)i] = s[3];
        }
        cs_[0] = 0;
        for (int i = 0; i < n_; ++i) {
            float& q = q_[(size_t)i]; const float l = lv_[(size_t)i];
            q = std::max(-3.f, std::min(10.f, q + (l > q ? 0.08f : -0.32f)));   // ★ settles on the 20th percentile
            const float st = std::max(0.f, q + 0.8f); lw[i] = st > 3.f ? 0.f : l - st;
            cs_[(size_t)i + 1] = cs_[(size_t)i] + lw[i];
        }
        const int m = (int)ya_.size(); float* x = row_(x_, kHist, 0, m);
        for (int i = 0; i < m; ++i) x[i] = (float)((cs_[(size_t)(i + w_)] - cs_[(size_t)i]) / w_);
        tmp_.clear(); for (int i = 0; i < m; i += 4) tmp_.push_back(x[i]);
        const float xm = median_(tmp_); const float a = 1.f / (float)std::min(frames_, 6);
        for (int i = 0; i < m; ++i) { x[i] -= xm; ya_[(size_t)i] += (x[i] - ya_[(size_t)i]) * a; }
        if (frames_ > 1) {   // how much the band's own noise changes row to row
            const float* p = row_(lw_, kHist, 1, n_); tmp_.clear(); for (int i = 0; i < n_; i += 4) tmp_.push_back(std::fabs(lw[i] - p[i]));
            const float d = median_(tmp_); nz_ += (d - nz_) * (frames_ > kWarm ? 0.05 : 1.0);
        }
    }

    /** A carrier is there the whole time: steady, or a strong one that FADES (7240 kHz 12-20: ±7 dB) but is never gone, as a
     *  voice's strongest tone is in every pause. */
    bool stands_(int j) const { return dev_[(size_t)j] <= 5.f || (mean_[(size_t)j] > 20.f && gone_[(size_t)j] < 0.02f); }
    void broadcasters_() {
        const int w = (int)(2500.0 / bh_), z = std::max(3, (int)(350.0 / bh_)), rows = std::min(frames_, kLong);
        for (int j = w; j + w + 2 < n_; ++j) {
            const float m = mean_[(size_t)j];
            if (m < 7.f || m < mean_[(size_t)j - 1] || m <= mean_[(size_t)j + 1] || q_[(size_t)j] < 6.f
                || !stands_(j)) continue;   // ★ a carrier is there the whole time; a loud voice's strongest tone stops when it does
            auto av = [&](int a) { return (mean_[(size_t)a] + mean_[(size_t)a + 1] + mean_[(size_t)a + 2]) / 3.f; };
            if (m - std::max(av(j - 5), av(j + 3)) < 6.f) continue;   // ★ a narrow standing carrier, not a strong voice's middle
            double best = 0;
            for (int o = -1; o <= 1; ++o) {
                double sab = 0, saa = 0, sbb = 0;
                for (int k = z; k < w; ++k) {
                    double a = 0, b = 0, ab = 0, aa = 0, bb = 0;
                    const float* L = lraw_.data(); float fa = 0, fb = 0, fab = 0, faa = 0, fbb = 0;   // (every row kept: their order does not matter)
                    for (int r = 0; r < rows; ++r, L += n_) { const float u = L[j - k], v = L[j + k + o]; fa += u; fb += v; fab += u * v; faa += u * u; fbb += v * v; }
                    a = fa; b = fb; ab = fab; aa = faa; bb = fbb;
                    sab += ab - a * b / rows; saa += aa - a * a / rows; sbb += bb - b * b / rows;
                }
                best = std::max(best, sab / std::sqrt(saa * sbb + 1e-9));
            }
            const int key = (int)std::lround((hz0_ + j * bh_) / 180.0);
            auto it = am_.find(key); if (it == am_.end()) it = am_.find(key - 1); if (it == am_.end()) it = am_.find(key + 1);
            Carrier& c = it == am_.end() ? am_[key] : it->second;
            ++c.judged; c.hz = hz0_ + j * bh_; c.seenT = t_;
            c.score += (best - c.score) * std::max(0.12, 1.0 / c.judged);
            if (c.judged >= 3 && c.score > 0.15) c.saidT = t_;
            else if (c.judged < 8 && m > 15.f) c.saidT = std::max(c.saidT, t_ - kAmHoldSec + 3.0);   // strong, not judged yet: wait
        }
        for (auto it = am_.begin(); it != am_.end();) it = t_ - it->second.seenT > 2 * kAmHoldSec ? am_.erase(it) : std::next(it);
    }

    /** ★ 7300 kHz, the top of the 40 m segment, is a broadcast channel with only its lower half in sight: no mirror to judge. */
    void edgeBroadcaster_() {
        const double top = hz0_ + (n_ - 1) * bh_; if (top < 7298.0e3 || top > 7302.0e3) return;
        for (int j = n_ - std::max(3, (int)(1000.0 / bh_)); j < n_; ++j) if (mean_[(size_t)j] > 10.f && q_[(size_t)j] >= 6.f && stands_(j)) { Carrier& c = am_[(int)std::lround(7300.0e3 / 180.0)]; c.hz = 7300.0e3; c.seenT = c.saidT = t_; return; }
    }
    void candidates_() {
        // ★ the best window, then the best outside it… : a running maximum a 64-bin block, only the blocks touched looked at again
        cand_.clear(); const int m = (int)ya_.size(), B = 64, nb = (m + B - 1) / B; pick_ = ya_; top_.resize((size_t)nb);
        auto scan = [&](int b) { const auto a = pick_.begin() + b * B, e = pick_.begin() + std::min(m, (b + 1) * B); top_[(size_t)b] = (int)(std::max_element(a, e) - pick_.begin()); };
        for (int b = 0; b < nb; ++b) scan(b);
        while (cand_.size() < 64) {
            int s = top_[0]; for (int b = 1; b < nb; ++b) if (pick_[(size_t)top_[(size_t)b]] > pick_[(size_t)s]) s = top_[(size_t)b];
            if (pick_[(size_t)s] < 0.7f) break;
            Cand c; c.s = s; c.y = ya_[(size_t)s];
            const int a = std::max(0, s - w_), e = std::min(m, s + w_); std::fill(pick_.begin() + a, pick_.begin() + e, -9.f);
            for (int b = a / B; b <= (e - 1) / B; ++b) scan(b);
            judge_(c); cand_.push_back(c);
        }
    }
    void judge_(Cand& c) {
        const int s = c.s, m = (int)ya_.size();
        float d[kHist]; int nd = 0;
        for (int r = 0; r + 1 < kHist; ++r) d[nd++] = std::fabs(row_(x_, kHist, r, m)[s] - row_(x_, kHist, r + 1, m)[s]);
        std::nth_element(d, d + nd / 2, d + nd); const double mod = d[nd / 2];
        std::vector<float>& mp = prof_; mp.assign((size_t)w_, 0.f); double dz = 0;
        for (int r = 0; r < kHist; ++r) {
            const float* a = row_(lw_, kHist, r, n_) + s; double ma = 0; for (int i = 0; i < w_; ++i) { ma += a[i]; mp[(size_t)i] += a[i] / kHist; } ma /= w_;
            if (r + 1 < kHist) { const float* b = row_(lw_, kHist, r + 1, n_) + s; double mb = 0; for (int i = 0; i < w_; ++i) mb += b[i]; mb /= w_;
                for (int i = 0; i < w_; ++i) dz += std::fabs((a[i] - ma) - (b[i] - mb)); }
        }
        dz /= (double)(kHist - 1) * w_; c.f.dz = dz / std::max(0.5, nz_);
        int act = 0; const int third = w_ / 3; double lo = 0, hi = 0, pk = 0, tot = 0, sn = 0;
        for (int k = 0; k < 6; ++k) { const int a = w_ * k / 6, b = w_ * (k + 1) / 6; double e = 0; for (int i = a; i < b; ++i) e += mp[(size_t)i]; if (e / (b - a) > 0.3) ++act; }
        for (int i = 0; i < third; ++i) { lo += mp[(size_t)i]; hi += mp[(size_t)(w_ - 1 - i)]; }
        for (int i = 0; i < w_; ++i) sn += std::exp(0.230258509f * mean_[(size_t)(s + i)]);
        c.f.lean = (hi - lo) / third; c.f.act = act; c.f.rel = mod / std::max(0.7, c.y); c.snr = 10.0 * std::log10(std::max(1.0, sn / w_));
        tmp_ = mp; for (float& v : tmp_) v = std::max(0.f, v); std::sort(tmp_.begin(), tmp_.end(), [](float a, float b) { return a > b; });
        const int top = std::max(2, (int)std::lround(305.0 / bh_)); for (int i = 0; i < w_; ++i) { tot += tmp_[(size_t)i]; if (i < top) pk += tmp_[(size_t)i]; }
        const double f0 = hz0_ + s * bh_, f1 = f0 + (w_ - 1) * bh_;
        for (const auto& kv : am_) if (t_ - kv.second.saidT < kAmHoldSec && f0 < kv.second.hz + kAmReachHz && f1 > kv.second.hz - kAmReachHz) c.am = true;
        c.good = act >= 4 && mod >= 0.33 && c.f.rel >= 0.22 && pk < 0.6 * std::max(1e-9, tot) && !c.am;
    }

    void follow_() {
        for (auto& x : vs_) x.seen = false;
        for (Cand& c : cand_) {
            const double lo = hz0_ + c.s * bh_, hi = lo + (w_ - 1) * bh_; int best = -1;
            for (size_t k = 0; k < vs_.size(); ++k) if (std::min(vs_[k].hi, hi) - std::max(vs_[k].lo, lo) > 1000.0 && (best < 0 || vs_[k].ev > vs_[(size_t)best].ev)) best = (int)k;
            if (best < 0) {
                if (!c.good || vs_.size() >= 64) continue;
                Track x; x.v.id = ++nextId_; x.lo = lo; x.hi = hi; x.ev = std::min(2.0, c.y); x.f = c.f; x.v.firstT = x.v.lastT = t_; x.v.frames = 1; x.seen = true; x.v.snrDb = (float)c.snr; x.v.side = usb_ ? Side::Usb : Side::Lsb;
                vs_.push_back(x); continue;
            }
            Track& x = vs_[(size_t)best];
            auto mix = [](double& a, double b) { a += 0.06 * (b - a); };
            mix(x.f.act, c.f.act); mix(x.f.rel, c.f.rel); mix(x.f.dz, c.f.dz); mix(x.f.lean, c.f.lean);
            if (c.good) {
                const double a = x.v.frames < 8 ? 0.5 : 0.2;
                x.lo += a * (lo - x.lo); x.hi += a * (hi - x.hi); x.v.lastT = t_; ++x.v.frames; x.v.snrDb += 0.3f * ((float)c.snr - x.v.snrDb);
                learn_(x);
            }
            x.ev = std::min(14.0, x.ev + (c.good ? std::min(2.0, c.y) : c.am ? -2.0 : -1.0)); x.seen = true;
            const int id = x.v.id; const double a0 = x.lo, a1 = x.hi;   // ★ ONE VOICE, ONE ENTRY: what overlaps it is it
            vs_.erase(std::remove_if(vs_.begin(), vs_.end(), [&](const Track& o) { return o.v.id != id && std::min(o.hi, a1) - std::max(o.lo, a0) > 1000.0; }), vs_.end());
        }
        for (auto& x : vs_) {
            if (!x.seen) x.ev -= 0.5;
            x.ev = std::max(0.0, x.ev);
            if (x.ev >= 7.0) x.on = true; else if (x.ev <= 2.0) x.on = false;
            // ★ which side? the convention, unless it leans hard the other way AND is plainly speech
            const double lean = usb_ ? -x.f.lean : x.f.lean;
            const bool other = lean < -1.2, plain = x.f.dz >= 1.5;
            const bool speech = x.f.rel >= 0.3 && x.f.act >= 4.1 && x.f.dz >= 1.31 && (!other || plain);
            x.v.side = (usb_ != other) ? Side::Usb : Side::Lsb; x.v.sideMeasured = std::fabs(lean) >= 0.6; x.v.sideScore = (float)-x.f.lean;
            if (!speech) x.on = false;
            if (x.on) { x.listed = true; x.v.stage = Stage::Confirmed; }
            edges_(x);
            auto ramp = [](double v, double a, double b) { return v <= a ? 0.0 : v >= b ? 1.0 : (v - a) / (b - a); };
            const double c = 0.35 + 0.25 * ramp(x.f.dz, 1.31, 1.7) + 0.15 * ramp(x.v.snrDb, 2, 12) + 0.15 * ramp(x.v.frames, 8, 60) + (x.v.sideMeasured ? 0.1 : 0.0);
            x.v.conf = (int)std::lround(100 * std::min(0.99, c)); x.v.syllDb = (float)x.f.rel; x.v.shapeDb = (float)x.f.dz;
        }
        vs_.erase(std::remove_if(vs_.begin(), vs_.end(), [&](const Track& x) { return x.ev <= 0 && (!x.listed || t_ - x.v.lastT > keep_); }), vs_.end());
    }
    /** The voice's own spectrum, ±800 Hz beyond its window, learnt slowly — the edges are read off it. */
    void learn_(Track& x) {
        const int pad = (int)std::lround(800.0 / bh_), s = (int)std::lround((x.lo - hz0_) / bh_) - pad, len = w_ + 2 * pad;
        const float* a = row_(lw_, kHist, 0, n_);
        const double c = hz0_ + s * bh_;
        if (x.prof.empty() || std::fabs(c - x.v.measuredAt) > 400.0) { x.prof.assign((size_t)len, 0.f); x.v.measuredAt = c; x.v.shapeN = 0; }
        const int s0 = (int)std::lround((x.v.measuredAt - hz0_) / bh_); ++x.v.shapeN;
        const float k = std::max(0.04f, 1.f / (float)x.v.shapeN);
        for (int i = 0; i < len; ++i) { const int j = s0 + i; if (j >= 0 && j < n_) x.prof[(size_t)i] += (a[j] - x.prof[(size_t)i]) * k; }
    }
    void edges_(Track& x) {
        double lo = x.lo, hi = x.hi;
        if (x.v.shapeN >= 6) {   // ★ the carrier side's filter edge is steep: where the voice falls to 40 % of its level beside it
            const int len = (int)x.prof.size(), pad = (len - w_) / 2, third = w_ / 3; const bool lsb = x.v.side == Side::Lsb;
            auto at = [&](int i) { const int j = lsb ? len - 1 - i : i; return 0.5f * (x.prof[(size_t)j] + x.prof[(size_t)std::max(0, std::min(len - 1, lsb ? j - 1 : j + 1))]); };
            double ref = 0; for (int i = pad; i < pad + third; ++i) ref = std::max(ref, (double)at(i));
            for (int i = 0; i < pad + third; ++i) if (at(i) > 0.4 * ref && at(i + 1) > 0.4 * ref) {
                const double e = x.v.measuredAt + (lsb ? len - 1 - i : i) * bh_;
                if (lsb) hi = e; else lo = e;
                break; }
        }
        const double a = x.v.hiHz > 0 ? 0.2 : 1.0;
        x.v.loHz += a * (lo - x.v.loHz); x.v.hiHz += a * (hi - x.v.hiHz); x.v.centreHz = 0.5 * (x.v.loHz + x.v.hiHz);
        x.v.carrierHz = x.v.side == Side::Usb ? x.v.loHz - 300.0 : x.v.hiHz + 300.0;
    }

    const bool usb_; const double keep_;
    int n_ = 0, w_ = 0, blk_ = 0, frames_ = 0, nextId_ = 0; double hz0_ = 0, bh_ = 0, t_ = 0, nz_ = 0;
    std::vector<float> ya_, q_, mean_, slow_, dev_, gone_, floorB_, lw_, lraw_, lin_, x_, lv_, tmp_, pick_, prof_; std::vector<double> cs_;
    std::vector<Cand> cand_; std::vector<int> top_; std::vector<char> skip_; std::vector<Track> vs_; std::map<int, Carrier> am_;
};

/** ★★★ A PHONE SEGMENT'S LIST: the two detectors, each where it is good. The Tracker (vibe_voice_core.h) hears a LOUD voice
 *  within a second and measures its sideband; BandVoices finds the weak and fading ones, and says what is a broadcaster or data
 *  — and the Tracker's word is not taken there. One voice is ONE entry, and keeps the id it was first shown with. */
class SegmentVoices {
public:
    explicit SegmentVoices(const Params& p) : tr_(p), bv_(p.usbConvention, p.keepSec) {}
    void frame(const float* pw, int n, double hz0, double binHz, double t) {
        tr_.frame(pw, n, hz0, binHz, t); bv_.frame(pw, n, hz0, binHz, t);
        out_ = bv_.voices();
        std::map<int, int> keep;
        for (auto& v : out_) { const auto it = as_.find(v.id); if (it != as_.end()) { keep[v.id] = it->second; v.id = it->second; } else { keep[v.id] = v.id; } }
        for (Voice v : tr_.voices(Stage::Fast)) {
            if (bv_.nearBroadcast(v.loHz, v.hiHz) || (v.snrDb < 35.f && bv_.plainlyNot(v.loHz, v.hiHz))) continue;   // (far over the noise its figure is the clipping's)
            v.id += kTrackerIds; Voice* same = nullptr;
            for (auto& o : out_) if (std::min(o.hiHz, v.hiHz) - std::max(o.loHz, v.loHz) > 700.0) { same = &o; break; }
            if (!same) { out_.push_back(v); continue; }
            if (same->id >= kTrackerIds && same->id != v.id) continue;
            if (same->id < kTrackerIds && shown_.count(v.id) && !shown_.count(same->id)) { for (auto& k : keep) if (k.second == same->id) k.second = v.id; same->id = v.id; }
            if (v.stage == Stage::Confirmed && v.sideMeasured && v.active && v.snrDb >= 10.f) {   // loud and measured: its figures
                same->side = v.side; same->sideMeasured = true; same->carrierHz = v.carrierHz; same->loHz = v.loHz; same->hiHz = v.hiHz; same->centreHz = v.centreHz; same->conf = std::max(same->conf, v.conf); }
            same->firstT = std::min(same->firstT, v.firstT); same->lastT = std::max(same->lastT, v.lastT); same->active = same->active || v.active;
        }
        // ★★ MORSE, SSTV AND DATA (Stuart 12-20: a CW marker at 3881 kHz and SSTV labelled as voices). Measured on the Air's own band:
        //   a voice's level jumps 2–9 dB row to row and fills its width (0.25–0.7 in its strongest 250 Hz); SSTV, data and radar hold
        //   within ~1.5 dB, a keyed tone has > 0.9 in one place. A new entry waits until that can be told (~1.3 s of it).
        std::map<int, Seen> seen;
        for (auto i = out_.begin(); i != out_.end();) {
            const auto was = seen_.find(i->id); Seen x = was == seen_.end() ? Seen{} : was->second;
            if (i->active) {
                const auto l = bv_.level(i->loHz, i->hiHz);
                if (l.step >= 0) { const double a = x.n ? 0.12 : 1.0; x.step += a * (l.step - x.step); x.narrow += a * (std::max(l.narrow, bv_.level(i->loHz - 250, i->hiHz + 250).narrow) - x.narrow); ++x.n; }   // (±250 Hz: the tone can sit just outside what was listed)
            }
            if (x.n) x.no = x.no ? x.step < 2.0 || x.narrow > 0.80 : x.step < 1.6 || x.narrow > 0.86;
            seen[i->id] = x;
            if (x.no || (!x.n && bv_.warm())) i = out_.erase(i); else ++i;
        }
        seen_.swap(seen);
        as_.swap(keep); shown_.clear(); for (const auto& v : out_) shown_.insert(v.id);
    }
    std::vector<Voice> voices(Stage minStage = Stage::Fast) const { std::vector<Voice> o; for (const auto& v : out_) if ((int)v.stage >= (int)minStage) o.push_back(v); return o; }
    std::vector<Voice> all() const { auto a = tr_.all(), b = bv_.all(); a.insert(a.end(), b.begin(), b.end()); return a; }
    const BandVoices& band() const { return bv_; }
private:
    static constexpr int kTrackerIds = 500000;   // (a tile's ids are under a million — vibe_voice_skim's rows())
    Tracker tr_; BandVoices bv_; std::vector<Voice> out_; std::map<int, int> as_; std::set<int> shown_;
    struct Seen { double step = 0, narrow = 0; int n = 0; bool no = false; }; std::map<int, Seen> seen_;
};

} // namespace vibevoice
