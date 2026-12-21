// vibe_voice_skim.h — ★★★ b101 THE HF VOICE SKIMMER (Stuart 11-30, goal_best_allband_skimmer.md "HF VOICE SKIMMING") and the
// SCANNER's channel check ("watch, don't hop").
//
// ── WHAT IT DOES ─────────────────────────────────────────────────────────────────────────────────────────────────────────
//  Every band's SSB segment inside the radio's capture is searched for SPEECH by the combined detector (vibe_voice_core.h:
//  FAST "SSB Voice" in ~1 s, CONFIRMED "LSB Voice 87%" in a few, sideband measured per voice). The result is ONE live list
//  per radio — frequency (the suppressed carrier, where a dial goes), sideband, SNR, first / last heard, confidence — sent
//  to the listeners who ask for it ({"type":"voiceskim","on":1}): waterfall markers, tap to listen, and the scanner's FOUND
//  list without a single hop.
//
// ── THE CPU RULE (Stuart: "need to make sure its not too cpu intense"; Pi 2 must cope) ────────────────────────────────────
//  NO EXTRA IQ, NO TRANSFORM OF ITS OWN on a narrow capture: the rows are read off the server's OWN shared forward FFT
//  (the channeliser's — every listener's channel and the waterfall already come off it). Two ways, chosen by its bin width:
//   • TIER A — bins ≤ kTierAMaxBinHz (an RTL at 2.4 MS/s: 73 Hz; an HF+ 56 Hz; an RSP at 2 MS/s 61 Hz): each used block's
//     bins in the segments are Hann-windowed IN FREQUENCY (the transform is unwindowed for overlap-save; a Hann window is
//     the 3-tap kernel −¼ ½ −¼ across bins — no transform) and their power summed; every 0.25 s the sum is one row. The DSP
//     thread only COPIES those bins (every `stride`-th block, ~40 a second); the sums and the detector run on this file's
//     own thread at background priority. Pi 2, 40 m in a 2.4 MS/s capture: ≈ 0.1 % of a Cortex-A7 core (benchmark row
//     dec_voiceskim; test-voice-skim measures it).
//   • TIER B — a wide capture whose bins are too coarse for speech (the RX888's 32.4 MS/s: 989 Hz; an RSP at 8 MS/s: 244
//     Hz): each segment's bins are cut as a slice (the same overlap-save cut every listener's channel is — one small inverse
//     a block) DUTY-CYCLED: one burst of consecutive blocks a frame, long enough for kFineFfts half-overlapped fine FFTs
//     (~31 Hz bins), then nothing until the next frame. Measured on the RX888 box's figures in test-voice-skim.
//  One switch, "voiceskim" (Setup → Modes and decoders), on unless the owner switches it off; its benchmark row
//  (dec_voiceskim) sets it OFF on a fresh setup where it is not green — offered, never hidden.
//
// ── THE SEGMENTS ─────────────────────────────────────────────────────────────────────────────────────────────────────────
//  The amateur phone segments, the widest of the three IARU regions' plans (160 m 1840–2000 kHz … 10 m 28300–29000), tiled
//  at ≤ kTileHz with a little overlap; plus any WATCH WINDOWS a listener's scanner asks for (a range it scans, a priority
//  channel such as 4724 kHz USB — the US Air Force EAM channel Stuart named), merged, capped at kExtraMaxHz in all.
//
// PURE but for the Hub's one thread: test-voice-skim drives Skimmer directly with synthetic speech, carriers, data and AM.
#pragma once

#include "vibe_voice_core.h"
#include "vibe_voice_band.h"   // ★★★ B105 the phone segments' detector (evidence over time)
#include "vibe_band_slice.h"
#include "vibe_dab_fft.h"
#include "vibedsp/vibedsp.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <complex>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace vibe {
namespace voiceskim {

using cf32 = std::complex<float>;

constexpr double kTierAMaxBinHz = 80.0;   ///< finer than this: read the shared FFT's bins directly
constexpr double kFrameSec = 0.25;        ///< one detector row
constexpr double kTierABlocksPerSec = 20; ///< tier A uses about this many blocks a second (every `stride`-th) — ~5 a frame
constexpr double kFineBinHz = 70.0;       ///< tier B's fine FFT, at most this wide a bin (62 Hz on the RX888's 253 kHz slices — tier A's 61–73 Hz bins proved enough on air)
constexpr int kFineFfts = 6;              ///< tier B: fine FFTs a frame (half-overlapped) — the burst's length
constexpr double kTileHz = 240000.0;      ///< a segment wider than this is tiled
constexpr double kTileOverlapHz = 4000.0; ///< tiles overlap this much (a voice on a seam is whole in one of them)
constexpr double kExtraMaxHz = 1.5e6;     ///< every listener's watch windows together, at most
constexpr int kMaxListed = 240;           ///< voices in one message, at most

/** One amateur phone segment (Hz) and its sideband convention. */
struct Seg { const char* band; double lo, hi; bool usb; };
/** ★ The widest of the three IARU regions' phone segments (R1 2020 / R2 2020 / R3 2019 plans), where SSB voice lives. */
inline const std::vector<Seg>& segments() {
    static const std::vector<Seg> t = {
        {"160m", 1840e3, 2000e3, false}, {"80m", 3600e3, 4000e3, false}, {"60m", 5351.5e3, 5366.5e3, true},
        {"40m", 7050e3, 7300e3, false}, {"20m", 14100e3, 14350e3, true}, {"17m", 18110e3, 18168e3, true},
        {"15m", 21150e3, 21450e3, true}, {"12m", 24930e3, 24990e3, true}, {"10m", 28300e3, 29000e3, true},
    };
    return t;
}
/** The sideband a voice at `hz` is assumed to use until its own is measured: LSB below 10 MHz, USB above — and 60 m USB. */
inline bool usbConventionAt(double hz) { return hz >= 10e6 || (hz >= 5.25e6 && hz <= 5.45e6); }
/** The band name for a frequency ("" outside the amateur phone segments). */
inline const char* bandAt(double hz) {
    for (const auto& s : segments()) if (hz >= s.lo - 5e3 && hz <= s.hi + 5e3) return s.band;
    return "";
}

/** ★ FT8's own spots inside the phone segments (40 m, 60 m): a band full of overs in 15 s turns is never a voice there. */
inline bool ft8Spot(double lo, double hi) {
    const double c = 0.5 * (lo + hi);
    return (c > 7074.0e3 && c < 7077.2e3) || (c > 5357.0e3 && c < 5360.0e3);
}

/** The detector's HF settings (vibe_voice_core.h): 1.5 kHz minimum width; a tighter match (a crowded band's QSOs sit 3 kHz
 *  apart); kept 5 minutes after last heard; room for a packed tile. */
inline vibevoice::Params hfParams(bool usb) {
    vibevoice::Params p;
    p.minWideHz = 1500.0; p.matchHz = 1000.0; p.keepSec = 300.0; p.maxVoices = 64; p.usbConvention = usb;
    p.peakShare = 0.7;  // ★ a voiced harmonic on a formant can hold half a frame's energy in 100 Hz; a carrier holds ~all of it
    p.minEnergyHz = 600.0;   // ★ the speech's own width (3–97 % of its energy): RTTY's two tones and a carrier's skirts are narrower
    p.fastFrames = 3;   // ★ ~0.75–1 s of speech: an EAM's first words (Stuart: "our one confirms quick")
    return p;
}

/** A listed voice, in RF. */
struct Row {
    std::string band;
    long long id = 0;
    double carrierHz = 0, loHz = 0, hiHz = 0;
    float snrDb = 0;
    bool lsb = false, sure = false, active = false;
    int stage = 1, conf = 0;
    double ago = 0, age = 0;   ///< seconds since last / first heard
};

/** ★ One window to search (RF Hz). */
struct Window { std::string band; double lo, hi; bool usb; };

/** The windows for a capture: the amateur segments + `extras` (merged), clipped to what the capture holds flat, tiled. */
inline std::vector<Window> windowsFor(double hwCentre, double sampleRate, const std::vector<std::pair<double, double>>& extras) {
    std::vector<Window> raw;
    for (const auto& s : segments()) raw.push_back({ s.band, s.lo, s.hi, s.usb });
    // extras: merged among themselves; the parts not already inside a segment
    std::vector<std::pair<double, double>> ex = extras;
    std::sort(ex.begin(), ex.end());
    std::vector<std::pair<double, double>> merged;
    for (const auto& e : ex) {
        if (!(e.second > e.first)) continue;
        if (!merged.empty() && e.first <= merged.back().second + 3000) merged.back().second = std::max(merged.back().second, e.second);
        else merged.push_back(e);
    }
    double total = 0;
    for (auto& m : merged) {
        // minus every segment's span
        std::vector<std::pair<double, double>> parts = { m };
        for (const auto& s : segments()) {
            std::vector<std::pair<double, double>> next;
            for (const auto& p : parts) {
                if (p.second <= s.lo || p.first >= s.hi) { next.push_back(p); continue; }
                if (p.first < s.lo) next.push_back({ p.first, s.lo });
                if (p.second > s.hi) next.push_back({ s.hi, p.second });
            }
            parts.swap(next);
        }
        for (const auto& p : parts) {
            // ★ a narrow watch (a priority channel) is searched ±4 kHz round it: room for the run and the floor
            double lo = p.first, hi = p.second;
            if (hi - lo < 16000) { const double c = 0.5 * (lo + hi); lo = c - 8000; hi = c + 8000; }
            if (total + (hi - lo) > kExtraMaxHz) continue;
            total += hi - lo;
            raw.push_back({ "", lo, hi, usbConventionAt(0.5 * (lo + hi)) });
        }
    }
    const double half = 0.45 * sampleRate;
    std::vector<Window> out;
    for (const auto& w : raw) {
        const double lo = std::max(w.lo, hwCentre - half), hi = std::min(w.hi, hwCentre + half);
        if (hi - lo < 6000) continue;
        const int n = std::max(1, (int)std::ceil((hi - lo) / kTileHz));
        const double step = (hi - lo) / n;
        for (int i = 0; i < n; ++i) {
            const double a = std::max(lo, lo + i * step - (i ? kTileOverlapHz / 2 : 0)), b = std::min(hi, lo + (i + 1) * step + (i + 1 < n ? kTileOverlapHz / 2 : 0));
            out.push_back({ w.band, a, b, w.usb });
        }
    }
    return out;
}

/** ★★ THE SKIMMER — single-threaded and pure: the Hub calls gather() on the DSP thread and process() on its own. A test
 *  calls both in turn. */
class Skimmer {
public:
    struct Tile {
        Window w;
        int k0 = 0, k1 = 0;          ///< tier A: signed bins from DC (inclusive), gathered with one more each side
        int cb = 0, b = 0;           ///< tier B: the slice's centre bin and size
        size_t at = 0, n = 0;        ///< where its bins sit in a gathered block
    };
    struct Plan {
        uint64_t gen = 0;
        bool tierB = false;
        double rate = 0, binHz = 0, hwC = 0, hop = 0, blockRate = 0;
        int fft = 0;
        int stride = 1;              ///< tier A: every stride-th block
        int frameBlocks = 1, burst = 1;   ///< tier B: a frame's blocks, of which the first `burst` are used
        size_t gatherN = 0;
        std::vector<Tile> tiles;
    };

    /** (Re)plan for a capture. Cheap; call when the rate, FFT, centre or extras change. Returns true if it changed. */
    bool plan(double sampleRate, int fftSize, double hwCentre, const std::vector<std::pair<double, double>>& extras) {
        if (plan_ && plan_->rate == sampleRate && plan_->fft == fftSize && plan_->hwC == hwCentre && extras == extras_) return false;
        extras_ = extras;
        auto p = std::make_shared<Plan>();
        p->gen = ++gen_;
        p->rate = sampleRate; p->fft = fftSize; p->hwC = hwCentre;
        p->binHz = sampleRate / fftSize;
        p->hop = fftSize - fftSize / vibedsp::Channelizer::OVERLAP_DIV;
        p->blockRate = sampleRate / p->hop;
        p->tierB = p->binHz > kTierAMaxBinHz;
        p->stride = std::max(1, (int)std::lround(p->blockRate / kTierABlocksPerSec));
        p->frameBlocks = std::max(1, (int)std::lround(kFrameSec * p->blockRate));
        size_t at = 0;
        for (const auto& w : windowsFor(hwCentre, sampleRate, extras)) {
            Tile t; t.w = w;
            if (!p->tierB) {
                t.k0 = (int)std::floor((w.lo - hwCentre) / p->binHz); t.k1 = (int)std::ceil((w.hi - hwCentre) / p->binHz);
                t.n = (size_t)(t.k1 - t.k0 + 3);
            } else {
                t.b = vibe::bandSliceBins(sampleRate, fftSize, w.hi - w.lo + 2000);
                t.cb = (int)std::lround((0.5 * (w.lo + w.hi) - hwCentre) / p->binHz);
                t.n = (size_t)t.b;
            }
            t.at = at; at += t.n;
            p->tiles.push_back(t);
        }
        p->gatherN = at;
        if (p->tierB && !p->tiles.empty()) {
            // the burst: enough consecutive blocks for kFineFfts half-overlapped fine FFTs of the widest slice
            double need = 0;
            for (const auto& t : p->tiles) {
                const double r = sampleRate * t.b / fftSize;
                const int nf = fineSize(r);
                const double outPerBlock = t.b - t.b / vibedsp::Channelizer::OVERLAP_DIV;
                need = std::max(need, (nf * (kFineFfts + 1) / 2.0) / outPerBlock);
            }
            p->burst = std::min(p->frameBlocks, (int)std::ceil(need) + 1);
        }
        std::lock_guard<std::mutex> lk(planMtx_);
        plan_ = p;
        return true;
    }
    std::shared_ptr<const Plan> currentPlan() const { std::lock_guard<std::mutex> lk(planMtx_); return plan_; }

    /** Is block `bi` one the skimmer uses? (DSP thread — two integer operations.) */
    static bool wants(const Plan& p, long long bi) {
        if (p.tiles.empty()) return false;
        return p.tierB ? (int)(bi % p.frameBlocks) < p.burst : bi % p.stride == 0;
    }
    /** Copy the bins the skimmer needs from one forward-FFT block (natural order, DC at 0) into `out` (DSP thread). */
    static void gather(const Plan& p, const cf32* bins, int nfft, std::vector<cf32>& out) {
        out.resize(p.gatherN);
        const int m = nfft - 1;
        const bool pow2 = (nfft & m) == 0;
        auto at = [&](int k) { return pow2 ? bins[k & m] : bins[((k % nfft) + nfft) % nfft]; };
        for (const auto& t : p.tiles) {
            cf32* o = out.data() + t.at;
            if (!p.tierB) { for (int k = t.k0 - 1, i = 0; k <= t.k1 + 1; ++k, ++i) o[i] = at(k); }
            else { const int h = t.b / 2; for (int i = 0; i < t.b; ++i) o[i] = at(t.cb + (i < h ? i : i - t.b)); }
        }
    }

    /** One gathered block (worker thread). `gap`: blocks were lost before it. */
    void process(const Plan& p, const cf32* g, long long bi, bool gap) {
        if (p.gen != stateGen_) adopt_(p);
        const double t = (double)bi * p.hop / p.rate;
        tNow_ = t;
        if (!p.tierB) { processA_(p, g, t); return; }
        processB_(p, g, bi, t, gap);
    }

    /** Every listed voice (FAST and up, never steady) across the tiles, in RF — duplicates on tile seams folded. */
    std::vector<Row> rows() const {
        std::vector<Row> out;
        for (const auto& kv : st_) {
            const TileState& s = *kv.second;
            for (const auto& v : s.list(vibevoice::Stage::Fast)) {
                if (ft8Spot(v.loHz, v.hiHz)) continue;
                Row r; r.band = s.band; r.id = (long long)s.idBase * 1000000LL + v.id;
                r.carrierHz = v.carrierHz; r.loHz = v.loHz; r.hiHz = v.hiHz; r.snrDb = v.snrDb;
                r.lsb = v.side == vibevoice::Side::Lsb; r.sure = v.sideMeasured; r.active = v.active;
                r.stage = (int)v.stage; r.conf = v.conf;
                r.ago = std::max(0.0, tNow_ - v.lastT); r.age = std::max(0.0, tNow_ - v.firstT);
                bool dup = false;
                for (auto& o : out) if (std::fabs(o.loHz - r.loHz) < 600 && std::fabs(o.hiHz - r.hiHz) < 600) {
                    dup = true;
                    if (r.conf > o.conf) o = r;
                    break;
                }
                if (!dup) out.push_back(r);
            }
        }
        std::sort(out.begin(), out.end(), [](const Row& a, const Row& b) {
            if (a.active != b.active) return a.active;
            return a.carrierHz < b.carrierHz;
        });
        if (out.size() > (size_t)kMaxListed) out.resize((size_t)kMaxListed);
        return out;
    }
    double now() const { return tNow_; }
    /** Tests: every tracked voice of every tile, tentative and steady included. */
    template <class F> void forEachTracked(F f) const { for (const auto& kv : st_) for (const auto& v : kv.second->bv ? kv.second->bv->all() : kv.second->tr.all()) f(kv.second->band, v); }
    static int fineSize(double sliceRate) {
        int n = 256;
        while (n < 16384 && sliceRate / n > kFineBinHz) n <<= 1;
        return n;
    }

private:
    struct TileState {
        std::string band; double lo = 0, hi = 0; uint64_t idBase = 0;
        vibevoice::Tracker tr;                      ///< a watch window (band ""): FAST, an EAM's first second
        std::unique_ptr<vibevoice::SegmentVoices> bv;  ///< ★★★ B105 a phone segment: that and evidence over time
        void row_(const float* pw, int n, double hz0, double bh, double t) { if (bv) bv->frame(pw, n, hz0, bh, t); else tr.frame(pw, n, hz0, bh, t); }
        std::vector<vibevoice::Voice> list(vibevoice::Stage st) const { return bv ? bv->voices(st) : tr.voices(st); }
        // tier A
        std::vector<float> acc; int count = 0; double frameT0 = -1;
        // tier B
        vibedsp::Channelizer::ExtractCtx ctx;
        std::vector<cf32> out, fbuf, fwork;
        std::vector<float> win, facc, row;
        std::unique_ptr<vibedab::Fft> fft;
        int nf = 0, fill = 0, ffts = 0; long long lastBi = -10; double sliceC = 0, sliceRate = 0;
        explicit TileState(const vibevoice::Params& p) : tr(p) {}
    };
    static std::string key_(const Window& w) { char b[64]; std::snprintf(b, sizeof b, "%s@%.0f-%.0f", w.band.c_str(), w.lo, w.hi); return b; }

    void adopt_(const Plan& p) {
        // ★ keep a tile's voices across a re-plan when its window and the bin geometry are the same (a locked radio's
        //   listener joining or a priority window added must not forget 40 m)
        const bool sameGeom = p.tierB == stateTierB_ && p.binHz == stateBinHz_ && p.rate == stateRate_;
        std::map<std::string, std::unique_ptr<TileState>> next;
        for (const auto& t : p.tiles) {
            const std::string k = key_(t.w);
            auto it = st_.find(k);
            std::unique_ptr<TileState> s;
            if (sameGeom && it != st_.end()) s = std::move(it->second);
            else {
                s.reset(new TileState(hfParams(t.w.usb)));
                if (!t.w.band.empty()) s->bv.reset(new vibevoice::SegmentVoices(hfParams(t.w.usb)));
                s->band = t.w.band; s->lo = t.w.lo; s->hi = t.w.hi; s->idBase = ++tileIds_;
            }
            if (p.tierB) {
                s->sliceRate = p.rate * t.b / p.fft;
                s->sliceC = p.hwC + t.cb * p.binHz;
                const int nf = fineSize(s->sliceRate);
                if (nf != s->nf) {
                    s->nf = nf; s->fft.reset(new vibedab::Fft((size_t)nf));
                    s->win.resize((size_t)nf);
                    for (int i = 0; i < nf; ++i) s->win[(size_t)i] = (float)(0.5 - 0.5 * std::cos(2.0 * M_PI * i / nf));
                    s->fbuf.assign((size_t)nf, cf32{}); s->fwork.assign((size_t)nf, cf32{}); s->facc.assign((size_t)nf, 0.0f);
                }
                s->fill = 0; s->ffts = 0; s->lastBi = -10;
                s->out.resize((size_t)t.b);
            } else {
                s->acc.assign((size_t)(t.k1 - t.k0 + 1), 0.0f); s->count = 0; s->frameT0 = -1;
            }
            next[k] = std::move(s);
        }
        st_.swap(next);
        tileOf_.clear();
        for (const auto& t : p.tiles) tileOf_.push_back(st_[key_(t.w)].get());
        if (p.tierB && (!helper_ || helper_->fftSize() != p.fft)) {
            helper_.reset(new vibedsp::Channelizer(p.fft));
            scratch_.assign((size_t)p.fft, cf32{});
        }
        stateGen_ = p.gen; stateTierB_ = p.tierB; stateBinHz_ = p.binHz; stateRate_ = p.rate;
    }

    void processA_(const Plan& p, const cf32* g, double t) {
        for (size_t ti = 0; ti < p.tiles.size(); ++ti) {
            const Tile& tl = p.tiles[ti];
            TileState& s = *tileOf_[ti];
            const cf32* x = g + tl.at;
            float* a = s.acc.data();
            const int n = (int)s.acc.size();
            // ★ Hann in frequency: X[k]·½ − (X[k−1] + X[k+1])·¼ (×2 — a constant; the detector is relative)
            for (int i = 0; i < n; ++i) {
                const float re = x[i + 1].real() - 0.5f * (x[i].real() + x[i + 2].real());
                const float im = x[i + 1].imag() - 0.5f * (x[i].imag() + x[i + 2].imag());
                a[i] += re * re + im * im;
            }
            if (s.frameT0 < 0) s.frameT0 = t;
            ++s.count;
            if (t - s.frameT0 >= kFrameSec - 0.5 / p.blockRate * p.stride) {
                s.row.resize((size_t)n);
                const float k = 1.0f / (float)s.count;
                for (int i = 0; i < n; ++i) s.row[(size_t)i] = std::max(1e-30f, a[i] * k);
                // ★ only the window's own bins (the gathered span is rounded out to whole bins)
                s.row_(s.row.data(), n, p.hwC + tl.k0 * p.binHz, p.binHz, t);
                std::fill(s.acc.begin(), s.acc.end(), 0.0f); s.count = 0; s.frameT0 = -1;
            }
        }
    }

    void processB_(const Plan& p, const cf32* g, long long bi, double t, bool gap) {
        const int m = p.fft - 1;
        for (size_t ti = 0; ti < p.tiles.size(); ++ti) {
            const Tile& tl = p.tiles[ti];
            TileState& s = *tileOf_[ti];
            if (gap || bi != s.lastBi + 1) s.fill = 0;   // ★ continuity: a fine FFT never spans a hole
            s.lastBi = bi;
            const int h = tl.b / 2;
            for (int i = 0; i < tl.b; ++i) scratch_[(size_t)((tl.cb + (i < h ? i : i - tl.b)) & m)] = g[tl.at + (size_t)i];
            const int got = helper_->extract(scratch_.data(), tl.cb, tl.b, s.out.data(), s.ctx, bi, vibe::kBandTaperDiv);
            const int half = s.nf / 2;
            for (int i = 0; i < got; ++i) {
                s.fbuf[(size_t)s.fill++] = s.out[(size_t)i];
                if (s.fill < s.nf) continue;
                // one windowed fine FFT; then keep the second half (half overlap)
                float* w = reinterpret_cast<float*>(s.fwork.data());
                const float* b = reinterpret_cast<const float*>(s.fbuf.data());
                for (int k = 0; k < s.nf; ++k) { w[2 * k] = b[2 * k] * s.win[(size_t)k]; w[2 * k + 1] = b[2 * k + 1] * s.win[(size_t)k]; }
                s.fft->forward(s.fwork.data());
                float* a = s.facc.data();
                for (int k = 0; k < s.nf; ++k) a[k] += w[2 * k] * w[2 * k] + w[2 * k + 1] * w[2 * k + 1];
                ++s.ffts;
                std::copy(s.fbuf.begin() + half, s.fbuf.end(), s.fbuf.begin());
                s.fill = half;
            }
            // ★ the frame: at the burst's last block (or once enough fine FFTs are in)
            const bool burstEnd = (int)(bi % p.frameBlocks) == p.burst - 1;
            if (burstEnd && s.ffts > 0) {
                const double fb = s.sliceRate / s.nf;
                const int j0 = (int)std::ceil((s.lo - s.sliceC) / fb), j1 = (int)std::floor((s.hi - s.sliceC) / fb);
                if (j1 - j0 >= 16) {
                    s.row.resize((size_t)(j1 - j0 + 1));
                    const float k = 1.0f / (float)s.ffts;
                    for (int j = j0; j <= j1; ++j) {
                        const int idx = j < 0 ? j + s.nf : j;
                        s.row[(size_t)(j - j0)] = (idx >= 0 && idx < s.nf) ? std::max(1e-30f, s.facc[(size_t)idx] * k) : 0.0f;
                    }
                    s.row_(s.row.data(), (int)s.row.size(), s.sliceC + j0 * fb, fb, t);
                }
                std::fill(s.facc.begin(), s.facc.end(), 0.0f); s.ffts = 0;
                if (burstEnd) s.fill = 0;
            }
        }
    }

    mutable std::mutex planMtx_;
    std::shared_ptr<Plan> plan_;
    std::vector<std::pair<double, double>> extras_;
    uint64_t gen_ = 0, stateGen_ = 0, tileIds_ = 0;
    bool stateTierB_ = false; double stateBinHz_ = 0, stateRate_ = 0;
    std::map<std::string, std::unique_ptr<TileState>> st_;
    std::vector<TileState*> tileOf_;
    std::unique_ptr<vibedsp::Channelizer> helper_;
    std::vector<cf32> scratch_;
    double tNow_ = 0;
};

/** The voices message's `v` array for a range (all when lo ≥ hi). `{"type":"voices","data":{…}}`. */
inline std::string voicesJson(const std::vector<Row>& rows, bool on, const char* why, bool tierB, double binHz,
                              double capLo, double capHi, double lo = 0, double hi = 0, bool activeOnly = false) {
    std::string o;
    o.reserve(256 + rows.size() * 140);
    char b[320];
    std::snprintf(b, sizeof b, "{\"type\":\"voices\",\"data\":{\"on\":%s,\"why\":\"%s\",\"tier\":\"%s\",\"binHz\":%.1f,\"cap\":[%.0f,%.0f],\"v\":[",
                  on ? "true" : "false", why ? why : "", tierB ? "B" : "A", binHz, capLo, capHi);
    o += b;
    bool first = true;
    for (const auto& r : rows) {
        if (lo < hi && (r.carrierHz < lo || r.carrierHz > hi)) continue;
        if (activeOnly && !r.active) continue;   // ★★ b102 every client reads only the active rows (voiceSkim.ts voiceMarks, the scanner)
        std::snprintf(b, sizeof b,
            "%s{\"id\":%lld,\"band\":\"%s\",\"hz\":%.0f,\"lo\":%.0f,\"hi\":%.0f,\"sb\":\"%s\",\"sure\":%s,\"st\":%d,\"conf\":%d,"
            "\"snr\":%.1f,\"on\":%s,\"ago\":%.1f,\"age\":%.0f}",
            first ? "" : ",", r.id, r.band.c_str(), std::round(r.carrierHz / 10.0) * 10.0, r.loHz, r.hiHz, r.lsb ? "L" : "U",
            r.sure ? "true" : "false", r.stage, (r.conf / 5) * 5, (double)std::round(r.snrDb), r.active ? "true" : "false",
            std::round(r.ago * 2.0) / 2.0, r.age);
        o += b;
        first = false;
    }
    o += "]}}";
    return o;
}

/** ★★ THE HUB — one per radio: the Skimmer on its own background thread, fed copies from the DSP thread. */
class Hub {
public:
    ~Hub() { stop(); }
    /** The owner's switch and the capture's eligibility, re-evaluated by the caller (≤ once a second). */
    void setEnabled(bool on, const char* why = "") {
        why_ = why ? why : "";
        if (on == on_.load()) return;
        on_.store(on);
        if (on) start_(); else stop();
    }
    bool enabled() const { return on_.load(std::memory_order_relaxed); }
    const std::string& why() const { return why_; }
    /** The listeners' watch windows (merged by the Skimmer). Takes effect at the next block. */
    void setExtras(std::vector<std::pair<double, double>> ex) {
        std::lock_guard<std::mutex> lk(exMtx_);
        if (ex != extras_) { extras_ = std::move(ex); exDirty_ = true; }
    }

    /** DSP thread, every block. Two atomic loads when off. Never waits. */
    void onBlock(const cf32* bins, int nfft, long long bi, double sampleRate, double hwCentre, bool gap) {
        if (!on_.load(std::memory_order_relaxed)) return;
        const auto t0 = std::chrono::steady_clock::now();
        if (sampleRate != lastRate_ || nfft != lastFft_ || hwCentre != lastC_ || exDirty_.load(std::memory_order_relaxed)) {
            std::vector<std::pair<double, double>> ex;
            { std::lock_guard<std::mutex> lk(exMtx_); ex = extras_; exDirty_ = false; }
            sk_.plan(sampleRate, nfft, hwCentre, ex);
            lastRate_ = sampleRate; lastFft_ = nfft; lastC_ = hwCentre;
            plan_ = sk_.currentPlan();
        }
        if (gap) gapPending_ = true;
        if (!plan_ || !Skimmer::wants(*plan_, bi)) return;
        Job j;
        {
            std::lock_guard<std::mutex> lk(qMtx_);
            if (q_.size() >= kQueueMax) { dropped_++; gapPending_ = true; return; }   // ★ behind: drop, mark the hole
            if (!free_.empty()) { j.g.swap(free_.back()); free_.pop_back(); }
        }
        Skimmer::gather(*plan_, bins, nfft, j.g);
        j.bi = bi; j.plan = plan_; j.gap = gapPending_; gapPending_ = false;
        {
            std::lock_guard<std::mutex> lk(qMtx_);
            q_.push_back(std::move(j));
        }
        cv_.notify_one();
        dspNs_.fetch_add((uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(),
                         std::memory_order_relaxed);
    }

    /** The latest list (any thread). */
    std::vector<Row> rows() const { std::lock_guard<std::mutex> lk(outMtx_); return rows_; }
    uint64_t listGen() const { return listGen_.load(std::memory_order_relaxed); }
    std::shared_ptr<const Skimmer::Plan> plan() const { return sk_.currentPlan(); }
    struct Stats { double workPct = 0, dspPct = 0; unsigned long long dropped = 0; int tiles = 0; bool tierB = false; double binHz = 0; };
    /** Measured cost since the last call (% of one core): the worker's and the DSP thread's share. */
    Stats stats() {
        Stats s;
        const auto now = std::chrono::steady_clock::now();
        const double el = std::chrono::duration<double>(now - statAt_).count();
        statAt_ = now;
        const uint64_t w = workNs_.exchange(0), d = dspNs_.exchange(0);
        if (el > 0) { s.workPct = 100.0 * (w / 1e9) / el; s.dspPct = 100.0 * (d / 1e9) / el; }
        s.dropped = dropped_.load();
        if (auto p = sk_.currentPlan()) { s.tiles = (int)p->tiles.size(); s.tierB = p->tierB; s.binHz = p->binHz; }
        return s;
    }
    void stop() {
        { std::lock_guard<std::mutex> lk(qMtx_); quit_ = true; }
        cv_.notify_all();
        if (th_.joinable()) th_.join();
        { std::lock_guard<std::mutex> lk(qMtx_); q_.clear(); quit_ = false; }
        std::lock_guard<std::mutex> lk(outMtx_);
        rows_.clear(); listGen_++;
    }

    static constexpr size_t kQueueMax = 512;

private:
    struct Job { std::vector<cf32> g; long long bi = 0; bool gap = false; std::shared_ptr<const Skimmer::Plan> plan; };
    void start_() {
        if (th_.joinable()) return;
        statAt_ = std::chrono::steady_clock::now();
        th_ = std::thread([this] { run_(); });
    }
    void run_() {
        if (threadInit) threadInit();
        double lastList = -1;
        for (;;) {
            Job j;
            {
                std::unique_lock<std::mutex> lk(qMtx_);
                cv_.wait(lk, [&] { return quit_ || !q_.empty(); });
                if (quit_) return;
                j = std::move(q_.front()); q_.pop_front();
            }
            const auto t0 = std::chrono::steady_clock::now();
            sk_.process(*j.plan, j.g.data(), j.bi, j.gap);
            if (sk_.now() - lastList >= 1.0 || sk_.now() < lastList) {
                lastList = sk_.now();
                auto r = sk_.rows();
                std::lock_guard<std::mutex> lk(outMtx_);
                rows_.swap(r); listGen_++;
            }
            workNs_.fetch_add((uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(),
                              std::memory_order_relaxed);
            std::lock_guard<std::mutex> lk(qMtx_);
            if (free_.size() < 16) free_.push_back(std::move(j.g));
        }
    }

public:
    /** Called first on the worker thread (the server sets its priority: vibeBackgroundThread). */
    std::function<void()> threadInit;

private:
    Skimmer sk_;
    std::atomic<bool> on_{false};
    std::string why_;
    std::mutex exMtx_;
    std::vector<std::pair<double, double>> extras_;
    std::atomic<bool> exDirty_{false};
    // DSP-thread state
    double lastRate_ = 0, lastC_ = 0; int lastFft_ = 0;
    std::shared_ptr<const Skimmer::Plan> plan_;
    bool gapPending_ = false;
    // the queue
    std::mutex qMtx_;
    std::condition_variable cv_;
    std::deque<Job> q_;
    std::vector<std::vector<cf32>> free_;
    bool quit_ = false;
    std::thread th_;
    std::atomic<unsigned long long> dropped_{0};
    // out
    mutable std::mutex outMtx_;
    std::vector<Row> rows_;
    std::atomic<uint64_t> listGen_{0};
    std::atomic<uint64_t> workNs_{0}, dspNs_{0};
    std::chrono::steady_clock::time_point statAt_ = std::chrono::steady_clock::now();
};

// ── THE SCANNER's CHANNEL CHECK ("watch, don't hop") ──────────────────────────────────────────────────────────────────

/** One active channel: its dial and how far its power stands over the raster's floor (dB). */
struct Active { double hz; float snr; };
/** ★★ Every channel of a raster (`lo` + k·`step`, passband [dial + pbLo, dial + pbHi]) inside the capture, tested on ONE
 *  averaged spectrum row (dB, fftshifted: bin 0 = centre − rate/2) — the row the waterfall is drawn from. Floor = each
 *  channel's NEIGHBOURS' 40th percentile (±60 kHz), never below the capture's 20th (with fewer than 8 channels, the row's
 *  10th percentile). `floorOut` = the capture's figure.
 *  Returns the channels at least `minSnr` over it; `checked` = how many channels were tested. ~bw/binHz adds a channel. */
inline std::vector<Active> rasterActive(const float* db, int bins, double hwCentre, double sampleRate, double lo, double hi,
                                        double step, double pbLo, double pbHi, float minSnr, int& checked, float* floorOut = nullptr) {
    std::vector<Active> out;
    checked = 0;
    if (!db || bins < 64 || !(sampleRate > 0) || !(step > 0) || !(hi >= lo) || !(pbHi > pbLo)) return out;
    const double binHz = sampleRate / bins, capLo = hwCentre - 0.47 * sampleRate, capHi = hwCentre + 0.47 * sampleRate;
    const long long n0 = (long long)std::ceil((std::max(lo, capLo - pbLo) - lo) / step - 1e-9);
    const long long n1 = (long long)std::floor((std::min(hi, capHi - pbHi) - lo) / step + 1e-9);
    if (n1 < n0 || n1 - n0 > 200000) return out;
    thread_local std::vector<float> pw; thread_local std::vector<double> hz;
    pw.clear(); hz.clear();
    for (long long k = n0; k <= n1; ++k) {
        const double f = lo + (double)k * step;
        int a = (int)std::lround((f + pbLo - hwCentre) / binHz) + bins / 2, b = (int)std::lround((f + pbHi - hwCentre) / binHz) + bins / 2;
        a = std::max(0, a); b = std::min(bins - 1, std::max(a, b));
        double s = 0;
        for (int i = a; i <= b; ++i) s += std::pow(10.0, db[i] / 10.0);
        pw.push_back((float)(10.0 * std::log10(std::max(1e-30, s / (b - a + 1)))));
        hz.push_back(f);
    }
    checked = (int)pw.size();
    float fl;
    if (pw.size() >= 8) {
        std::vector<float> t = pw;
        const size_t q = t.size() / 5;
        std::nth_element(t.begin(), t.begin() + (long)q, t.end());
        fl = t[q];
    } else {
        std::vector<float> t(db, db + bins);
        const size_t q = t.size() / 10;
        std::nth_element(t.begin(), t.begin() + (long)q, t.end());
        fl = t[q];
    }
    if (floorOut) *floorOut = fl;
    /* ★★★ A LOCAL FLOOR, NOT ONE FOR THE WHOLE CAPTURE (Stuart 12-20, airband on the Pi 2's RTL V4: "functions like a real
     *  scanner... for snails"). One 20th percentile for 2 MHz put every channel on the high side of an RTL's ripple and
     *  slope "active": FOUND filled with 118.000, 118.008, 118.017 … and the app visited each in turn, heard noise, moved
     *  on — 0.7 s a channel. Each channel is now measured against the 40th percentile of its neighbours within ±60 kHz
     *  (at least ±6 channels, itself left out; ±150 kHz still let a 300 kHz ripple's crests through), so a floor that rises or ripples rises with it; the whole-capture figure
     *  is kept as a lower bound (a band full of carriers cannot raise its own floor past real signals there). */
    if (pw.size() >= 8) {
        const long W = std::max(6L, (long)std::lround(60000.0 / step));
        const long N = (long)pw.size();
        std::vector<float> nb; nb.reserve((size_t)(2 * W));
        for (long i = 0; i < N; ++i) {
            long a = std::max(0L, i - W), b = std::min(N - 1, i + W);
            if (b - a < 2 * W) { if (a == 0) b = std::min(N - 1, a + 2 * W); else a = std::max(0L, b - 2 * W); }   // ★ edges: a full window
            nb.clear();
            for (long j = a; j <= b; ++j) if (j != i) nb.push_back(pw[(size_t)j]);
            const size_t q = nb.size() * 4 / 10;
            std::nth_element(nb.begin(), nb.begin() + (long)q, nb.end());
            const float lf = std::max(fl, nb[q]);
            if (pw[(size_t)i] - lf >= minSnr) out.push_back({ hz[(size_t)i], pw[(size_t)i] - lf });
        }
        return out;
    }
    for (size_t i = 0; i < pw.size(); ++i) if (pw[i] - fl >= minSnr) out.push_back({ hz[i], pw[i] - fl });
    return out;
}

} // namespace voiceskim
} // namespace vibe
