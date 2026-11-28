// vibe_unlocked_bank.h — b98 PROTOTYPE: the SHARED ka9q-style bank on a radio whose centre MOVES (an unlocked RTL).
//
// ★★★ WHAT IT IS. The locked-range RSP1B already takes everything from ONE continuous forward FFT (the Channelizer):
//     the wide waterfall (emitWideFromBins), every listener's audio slice and every listener's VIEW slice — which is why
//     its zoomed waterfall is razor sharp and why a listener there zooms and pans on their own. An unlocked radio runs
//     DIRECT instead: the pipeline's own windowed display FFT at the frame clock, plus a full-rate NCO + decimator cascade
//     for the one shared zoom view (ZoomSpectrum::Direct), plus — when a skimmer or background decoding is on — a SECOND
//     channeliser of its own (vibe_wide_tap.h, vibe_bgdecode.h). This header is the bank half for the moving case:
//       · ONE Channelizer, FFT size fixed for the life of the bank (no rebuild on a retune);
//       · each block, every view's slice is recomputed from (viewHz − rfCentreHz) — the centre the block was CAPTURED
//         at, handed in with the samples, never read at emit time (the GitHub #57 lesson, onSpectrum's own note);
//       · a view's zoom row comes out of the SAME ZoomSpectrum the locked radios use, on its own sample clock, so the
//         wire cadence is the DIRECT path's (a frame per `fps` of decimated samples — no new clock, no holds);
//       · a view whose slice moved by whole bins keeps its pipeline (only the residual offset is re-pointed:
//         ZoomSpectrum::configure's sameShape path) — a retune never empties a window, so no frame is skipped;
//       · the wide row is the block's power spectrum, decimated to the engine rate exactly like emitWideFromBins.
// ★★ The shim owns policy (who may pan, the IF filter, hole marking upstream); this owns only the arithmetic, so the
//    bench (vibeserver/bench-unlocked-bank.cpp) and the tests (vibeserver/test-unlocked-bank.cpp) drive the REAL code.
// ★ Single-threaded by design: feed() and every View call happen on the thread that owns the bank (the DSP thread in
//   the prototype). The locked radios run each listener's view on that listener's own thread; doing the same here is the
//   obvious next step if the per-view cost on a Pi 2 says so (measured: it does not, see the bench header).
#pragma once
#include "vibedsp/vibedsp.h"

#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <vector>

namespace vibe {

class UnlockedBank {
public:
    using cf32 = vibedsp::cf32;
    /** The wide row: fftshifted dB (bin 0 = −fs/2), `n` bins, the RF centre of the PHYSICAL DC it was captured at, and
     *  `clean` = false when the block STRADDLES a retune (part of it captured at the old centre). The shim's onSpectrum
     *  already settles those by time (kTuneSettleS); a consumer without that rule should skip or blend them. */
    using WideFn = std::function<void(const float* db, int n, double rfCentreHz, bool clean)>;
    /** A view's zoom row: shifted dB, `nb` bins, the RF centre and span it was BUILT for (never "now"). */
    using ViewFn = std::function<void(int id, const float* db, int nb, double builtCentreHz, double builtSpanHz)>;

    /** Level offset that lines the unwindowed bank up with the windowed display FFT (the shim's kWideCalDb). */
    static constexpr float kWideCalDb = -8.0f;

    void configure(double sampleRate, int fftSize, double engineRowsPerSec) {
        if (chan_ && fs_ == sampleRate && fftSize == chan_->fftSize()) { rowRate_ = engineRowsPerSec; return; }
        fs_ = sampleRate; rowRate_ = engineRowsPerSec;
        chan_.reset(new vibedsp::Channelizer(fftSize));
        wide_.assign((size_t)fftSize, -200.0f);
        wideDecim_ = 0;
        for (auto& kv : views_) kv.second->rx.reset();   // rebuilt at the new rate on the next feed
    }
    void setRowRate(double engineRowsPerSec) { rowRate_ = engineRowsPerSec; }
    int    fftSize() const { return chan_ ? chan_->fftSize() : 0; }
    double binHz()   const { return chan_ ? fs_ / (double)chan_->fftSize() : 0.0; }
    long long blockIndex() const { return chan_ ? chan_->blockIndex() : 0; }
    vibedsp::Channelizer* channelizer() { return chan_.get(); }

    void onWide(WideFn f) { wideCb_ = std::move(f); }
    void onView(ViewFn f) { viewCb_ = std::move(f); }
    /** Every block's bins, for the other slice takers (a skimmer, background decoding): (bins, n, blockIndex, rf). */
    using BlockFn = std::function<void(const cf32* bins, int n, long long blockIndex, double rfCentreHz)>;
    void onBlock(BlockFn f) { blockCb_ = std::move(f); }

    /** Create or move a view. `bins` = the wire width of whoever looks at it, `fps` = their frame rate. A change of
     *  centre or of span inside the same decimation re-points the pipeline without emptying it. spanHz <= 0 removes. */
    void setView(int id, double centreHz, double spanHz, int bins, double fps) {
        if (spanHz <= 0) { views_.erase(id); return; }
        auto& v = views_[id];
        if (!v) { v.reset(new View); v->id = id; }
        const bool rebuild = !v->rx || v->bins != bins || v->fps != fps || chanBinsFor_(spanHz) != v->chanBins;
        v->centreHz = centreHz; v->spanHz = spanHz; v->bins = bins; v->fps = fps;
        if (rebuild) v->rx.reset();
        v->dirty = true;                     // re-pointed against the next block's centre
    }
    void removeView(int id) { views_.erase(id); }
    int  viewCount() const { return (int)views_.size(); }
    bool viewPrimed(int id) const { auto it = views_.find(id); return it != views_.end() && it->second->rx && it->second->rx->zoomPrimed(); }
    double viewSpan(int id) const { auto it = views_.find(id); return it != views_.end() && it->second->rx ? it->second->rx->zoomSpanHz() : 0.0; }

    /** Feed capture samples taken with the PHYSICAL DC at `rfCentreHz`. A change of centre between calls is a retune:
     *  every view's slice follows on the next block. */
    void feed(const cf32* iq, int n, double rfCentreHz) {
        if (!chan_ || n <= 0) return;
        if (rfCentreHz != rf_) { rf_ = rfCentreHz; blocksSinceMove_ = 0; }
        chan_->feed(iq, n, [&](const cf32* bins, int nb) { onBlock_(bins, nb); });
    }

    // ── the per-view arithmetic, public so a test can check it ──
    /** The channel a view needs: comfortably wider than its span (the view's own ZoomSpectrum halves and crops). Same
     *  rule as the shim's clientRetuneView (chanBinsFor(span × 1.25), 2.5× the asked width, ≥ 24 kHz, ≥ 64 bins). */
    int chanBinsFor_(double spanHz) const {
        if (!chan_) return 0;
        const int N = chan_->fftSize();
        const double need = std::max(spanHz * 1.25 * 2.5, 24000.0);
        int b = 64;
        while (b < N && fs_ * (double)b / (double)N < need) b <<= 1;
        return std::min(b, N);
    }

private:
    struct View {
        int id = 0; double centreHz = 0, spanHz = 0, fps = 15; int bins = 1024;
        std::unique_ptr<vibedsp::RxPipeline> rx;
        int chanBins = 0; double chanRate = 0;
        std::vector<cf32> slice;
        vibedsp::Channelizer::ExtractCtx ctx;
        int  cb = 0;                 // the slice's centre bin as last pointed
        double builtRf = 0;          // the rf centre it was pointed against
        double builtResid = 0;
        bool dirty = true, primed = false;
        UnlockedBank* owner = nullptr;
    };
    static void zoomCb_(void* ctx, const float* db, int nb) {
        auto* v = (View*)ctx;
        v->primed = true;
        if (v->owner && v->owner->viewCb_)
            v->owner->viewCb_(v->id, db, nb, v->builtRf + v->cb * v->owner->binHz() + v->rx->zoomOffsetHz(), v->rx->zoomSpanHz());
    }
    void point_(View& v) {
        const double bh = binHz();
        if (!v.rx) {
            v.chanBins = chanBinsFor_(v.spanHz);
            v.chanRate = fs_ * (double)v.chanBins / (double)chan_->fftSize();
            v.slice.assign((size_t)v.chanBins, cf32(0.0f, 0.0f));
            v.ctx = vibedsp::Channelizer::ExtractCtx{};
            v.rx.reset(new vibedsp::RxPipeline());
            vibedsp::RxPipeline::Callbacks vcb{};
            vcb.ctx = &v; vcb.zoomSpectrum = &UnlockedBank::zoomCb_;
            v.owner = this;
            v.rx->start(v.chanRate, 1024, v.fps, 48000, vcb);
            v.rx->setZoomBins(v.bins);
            v.primed = false;
        }
        const double off = v.centreHz - rf_;
        v.cb = (int)std::lround(off / bh);
        v.builtResid = off - v.cb * bh;
        v.builtRf = rf_;
        v.rx->setZoomView(v.builtResid, v.spanHz, v.fps);
        v.dirty = false;
    }
    void onBlock_(const cf32* bins, int nb) {
        // ★ a block is n samples, of which a hop are new: the first ceil(n / hop) blocks after a move hold old-centre IQ
        const int straddle = (nb + (nb - nb / vibedsp::Channelizer::OVERLAP_DIV) - 1) / (nb - nb / vibedsp::Channelizer::OVERLAP_DIV);
        const bool clean = ++blocksSinceMove_ > straddle;
        // 1. the wide row, at the engine rate (the shim's emitWideFromBins, verbatim arithmetic)
        if (wideCb_) {
            const double blockRate = fs_ / (double)(nb - nb / vibedsp::Channelizer::OVERLAP_DIV);
            int decim = (int)std::lround(blockRate / std::max(1.0, rowRate_));
            if (decim < 1) decim = 1;
            if (++wideDecim_ >= decim) {
                wideDecim_ = 0;
                const int half = nb / 2;
                const float scale = 1.0f / ((float)nb * (float)nb);
                for (int i = 0; i < nb; i++) {
                    const cf32& c = bins[(i + half) % nb];
                    wide_[i] = 10.0f * std::log10((c.real() * c.real() + c.imag() * c.imag()) * scale + 1e-30f) + kWideCalDb;
                }
                wideCb_(wide_.data(), nb, rf_, clean);
            }
        }
        // 2. the other slice takers (skimmer, background decoding) — one copy-free call
        if (blockCb_) blockCb_(bins, nb, chan_->blockIndex(), rf_);
        // 3. every view: its slice follows the centre THIS block was captured at
        for (auto& kv : views_) {
            View& v = *kv.second;
            // ★ a retune: whole bins move the slice, the residual re-points the view's NCO — same decimation, so
            //   ZoomSpectrum keeps its window and its sample clock (no frame skipped, none repeated)
            if (v.dirty || !v.rx || v.builtRf != rf_) point_(v);
            const int got = chan_->extract(bins, v.cb, v.chanBins, v.slice.data(), v.ctx, chan_->blockIndex());
            if (got > 0) v.rx->feed(v.slice.data(), got);
        }
    }

    double fs_ = 0, rowRate_ = 80, rf_ = 0;
    long long blocksSinceMove_ = 1 << 20;
    std::unique_ptr<vibedsp::Channelizer> chan_;
    std::vector<float> wide_;
    int wideDecim_ = 0;
    WideFn wideCb_; ViewFn viewCb_; BlockFn blockCb_;
    std::map<int, std::unique_ptr<View>> views_;
};

}  // namespace vibe
