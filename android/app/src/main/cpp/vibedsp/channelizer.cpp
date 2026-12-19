// VibeSDR — Channelizer: fast convolution (overlap-save) channel extraction.
//
// See the class note in vibedsp.h for WHY. This file is the how.
//
// The architecture is ka9q-radio's: one forward FFT of the whole band, and every channel is a
// slice of those bins inverse-transformed at its own rate. Written 2026-08-02 for VibeServer's
// multi-listener mode, where a per-client DDC would put a complex multiply per INPUT sample on
// every listener.
#include "vibedsp.h"
#include <cmath>
#include <cstring>

namespace vibedsp {

Channelizer::Channelizer(int fftSize)
    : n_(fftSize), fwd_(fftSize, /*inverse=*/false, /*accel=*/true) {   // ★ mac-vdsp-test: stage 1 on vDSP where built
    hist_.assign(n_, cf32(0.0f, 0.0f));
    block_.assign(n_, cf32(0.0f, 0.0f));
    spec_.assign(n_, cf32(0.0f, 0.0f));
    have_ = 0;
}

void Channelizer::setParallel(int workers, SlicePool::Init init, void* arg) {
    pool_.reset();
    pfwd_.clear();
    if (workers <= 0) { lin_.clear(); lin_.shrink_to_fit(); specs_.clear(); return; }
    for (int w = 0; w < workers; ++w) pfwd_.emplace_back(new ComplexFFT(n_, /*inverse=*/false, /*accel=*/true));
    pool_.reset(new SlicePool);
    pool_->start(workers, init, arg);
}

void Channelizer::blockTask(void* ctx, int j, int who) {
    Channelizer& C = *static_cast<Channelizer*>(ctx);
    const int hop = C.n_ - C.n_ / OVERLAP_DIV;
    ComplexFFT& f = who == 0 ? C.fwd_ : *C.pfwd_[(size_t)who - 1];
    f.forward(C.lin_.data() + (size_t)j * (size_t)hop, C.specs_[(size_t)j].data());
}

void Channelizer::feed(const cf32* in, int n,
                       const std::function<void(const cf32*, int)>& onBlock) {
    const int ov  = n_ / OVERLAP_DIV;      // samples carried between blocks
    const int hop = n_ - ov;               // new samples needed to complete a block
    /* ★★ rx888-multicore: two or more blocks in this feed → their FFTs side by side (setParallel), then the callbacks in
     *  order. Block j's window is lin_[j·hop, j·hop + n_) — [the carried overlap + partial][this input] laid end to end is
     *  exactly the sequence of windows the loop below assembles one at a time. */
    /* ★★★ 12-19 PIPELINED offload (BatchFft::pipelined — Vulkan): this feed's windows go to the GPU, and the PREVIOUS
     *  feed's spectra come back while it works — the blocks one feed late, in order. The carry is taken from the slot at
     *  once (the CPU only reads it; the GPU only reads it). A failure loses the feed in flight and this one (~10 ms, logged
     *  by the backend) and the CPU takes over from the next feed. */
    //  ★ one block is enough here (not two, as below): a feed the CPU took instead would overtake the one in flight
    if (batch_ && batch_->pipelined() && n > 0 && (have_ + n) / hop >= 1) {
        const int k = (have_ + n) / hop;
        const size_t lead = (size_t)(ov + have_), total = lead + (size_t)n;
        cf32* L = batch_->lin(total);
        if (L) {
            std::memcpy(L, hist_.data(), lead * sizeof(cf32));
            std::memcpy(L + lead, in, (size_t)n * sizeof(cf32));
            if (batch_->submit(n_, hop, k)) {
                const size_t used = (size_t)k * (size_t)hop;
                have_ = (int)(total - used - (size_t)ov);
                std::memcpy(hist_.data(), L + used, (size_t)(ov + have_) * sizeof(cf32));
                int kp = 0; const float* D = nullptr;
                const cf32* S = batch_->collect(kp, D);
                if (kp > 0 && !S) { batch_.reset(); return; }
                for (int j = 0; j < kp; ++j) {
                    blockRowDb_ = D ? D + (size_t)j * (size_t)n_ : nullptr;
                    onBlock(S + (size_t)j * (size_t)n_, n_); ++blocks_;
                }
                blockRowDb_ = nullptr;
                return;
            }
        }
        batch_.reset();   // lin/submit failed: this feed on the CPU below (hist_/have_ untouched)
    }
    if (batch_ && n > 0 && (have_ + n) / hop >= 2) {   // ★ gpu-front-proto: the k windows on the offload (see setBatchFft)
        const int k = (have_ + n) / hop;
        const size_t lead = (size_t)(ov + have_), total = lead + (size_t)n;
        cf32* L = batch_->lin(total);
        const cf32* S = nullptr;
        if (L) {
            std::memcpy(L, hist_.data(), lead * sizeof(cf32));
            std::memcpy(L + lead, in, (size_t)n * sizeof(cf32));
            S = batch_->run(n_, hop, k);
        }
        if (S) {
            const float* D = batch_->rowDb();   // ★★ 12-16 each block's wide-row dB, when the offload made them
            for (int j = 0; j < k; ++j) {
                blockRowDb_ = D ? D + (size_t)j * (size_t)n_ : nullptr;
                onBlock(S + (size_t)j * (size_t)n_, n_); ++blocks_;
            }
            blockRowDb_ = nullptr;
            const size_t used = (size_t)k * (size_t)hop;
            have_ = (int)(total - used - (size_t)ov);
            std::memcpy(hist_.data(), L + used, (size_t)(ov + have_) * sizeof(cf32));
            return;
        }
        batch_.reset();   // failed: the CPU from here on (hist_/have_ are untouched, so this feed is simply redone below)
    }
    if (pool_ && n > 0 && (have_ + n) / hop >= 2) {
        const int k = (have_ + n) / hop;
        const size_t lead = (size_t)(ov + have_), total = lead + (size_t)n;
        if (lin_.size() < total) lin_.resize(total);                 // grows once, to the largest feed
        if ((int)specs_.size() < k) specs_.resize((size_t)k);
        for (int j = 0; j < k; ++j) if ((int)specs_[(size_t)j].size() != n_) specs_[(size_t)j].assign((size_t)n_, cf32(0.0f, 0.0f));
        std::memcpy(lin_.data(), hist_.data(), lead * sizeof(cf32));
        std::memcpy(lin_.data() + lead, in, (size_t)n * sizeof(cf32));
        pool_->run(k, &Channelizer::blockTask, this);
        for (int j = 0; j < k; ++j) { onBlock(specs_[(size_t)j].data(), n_); ++blocks_; }
        // carry: the last block's overlap + whatever is left past it, as the serial path would hold it
        const size_t used = (size_t)k * (size_t)hop;
        have_ = (int)(total - used - (size_t)ov);
        std::memcpy(hist_.data(), lin_.data() + used, (size_t)(ov + have_) * sizeof(cf32));
        return;
    }
    int i = 0;
    while (i < n) {
        const int want = hop - have_;
        const int take = (n - i) < want ? (n - i) : want;
        std::memcpy(&hist_[ov + have_], in + i, (size_t)take * sizeof(cf32));
        have_ += take;
        i     += take;
        if (have_ < hop) return;           // not a full block yet

        // ★ The block is [overlap from last time][hop new samples] — that IS overlap-save: the
        //   history is what makes the convolution linear rather than circular once the first
        //   `ov/D` output samples of each channel are thrown away.
        fwd_.forward(hist_.data(), spec_.data());
        onBlock(spec_.data(), n_);
        ++blocks_;

        // Carry the LAST `ov` samples of this block forward as the next block's history.
        std::memmove(hist_.data(), &hist_[n_ - ov], (size_t)ov * sizeof(cf32));
        have_ = 0;
    }
}

int Channelizer::extract(const cf32* bins, int centreBin, int chanBins, cf32* out) {
    return extract(bins, centreBin, chanBins, out, own_);
}

int Channelizer::extract(const cf32* bins, int centreBin, int chanBins, cf32* out,
                         ExtractCtx& ctx) const {
    return extract(bins, centreBin, chanBins, out, ctx, blocks_);
}

int Channelizer::extract(const cf32* bins, int centreBin, int chanBins, cf32* out,
                         ExtractCtx& ctx, long long blockIndex) const {
    return extract(bins, centreBin, chanBins, out, ctx, blockIndex, 4);
}

int Channelizer::extract(const cf32* bins, int centreBin, int chanBins, cf32* out,
                         ExtractCtx& ctx, long long blockIndex, int taperDiv) const {
    if (taperDiv < 2) taperDiv = 2;
    if (chanBins <= 0 || chanBins > n_ || (n_ % chanBins) != 0) return 0;

    auto it = ctx.inv.find(chanBins);
    if (it == ctx.inv.end())
        it = ctx.inv.emplace(chanBins, std::make_unique<ComplexFFT>(chanBins, /*inverse=*/true)).first;
    ComplexFFT& inv = *it->second;

    if ((int)ctx.slice.size() < chanBins) ctx.slice.resize(chanBins);

    // ★★ GATHER THE CHANNEL'S BINS, WRAPPING. The slice is centred on `centreBin` and laid out
    //    for the inverse transform in the SAME convention the forward one produced: DC of the
    //    channel at slice index 0, positive frequencies ascending, negatives at the top. Getting
    //    this wrong does not fail loudly — it produces a channel tuned somewhere else, which is
    //    why test_channelizer checks the recovered tone's FREQUENCY and not just its presence.
    const int half = chanBins / 2;
    /* ★ V12 (2026-10-27): a power-of-two FFT wraps with a MASK. The `%` per bin was 6 % of the Band tap's instructions on
     *  the Pi 2's build (ARMv7 has no integer divide in the -march=armv7-a baseline: __divsi3 / __aeabi_idivmod calls). */
    if ((n_ & (n_ - 1)) == 0) {
        const int m = n_ - 1;
        for (int k = 0; k < chanBins; ++k) ctx.slice[k] = bins[(centreBin + ((k < half) ? k : k - chanBins)) & m];
    } else
    for (int k = 0; k < chanBins; ++k) {
        // k: 0..half-1 = positive offsets, half..chanBins-1 = negative offsets
        const int off = (k < half) ? k : k - chanBins;
        int src = centreBin + off;
        src %= n_;
        if (src < 0) src += n_;
        ctx.slice[k] = bins[src];
    }

    // ★★★ THE CHANNEL'S TRANSFER FUNCTION — NOT AN OPTIONAL POLISH. ka9q's constraint is that the
    //     channel filter's impulse response must be SHORTER THAN THE OVERLAP. A rectangular block
    //     of bins is a brick wall in frequency, whose impulse response is a SINC — infinitely long
    //     — so the constraint is violated outright and consecutive blocks can never join cleanly,
    //     however well their phase is matched. The join discontinuity then radiates spurs at the
    //     BLOCK RATE, fs/(hop) = a fixed 325 Hz here, which is invisible on a wide view and becomes
    //     a picket fence once the span is narrow enough to resolve it (Stuart, 2026-08-02: "when
    //     you zoom right in at the final 2 zoom levels you get these noise lines").
    //     ★ A raised-cosine roll-off over the outer quarter of the slice shortens the impulse
    //       response into the overlap. The caller asks for a WIDER channel than it needs and crops
    //       the tapered edges away, so nothing the user sees is attenuated.
    {
        const int edge = chanBins / taperDiv;          // bins of roll-off at each band edge (4: a quarter)
        for (int e = 0; e < edge; ++e) {
            const float w = 0.5f * (1.0f - std::cos((float)M_PI * (float)(e + 1) / (float)(edge + 1)));
            // The slice is laid out DC-first, so the band edges are the two sides of its middle.
            const int hi = chanBins / 2 - 1 - e;       // top of the positive half
            const int lo = chanBins / 2 + e;           // bottom of the negative half
            if (hi >= 0)        ctx.slice[hi] *= w;
            if (lo < chanBins)  ctx.slice[lo] *= w;
        }
    }

    /* ★★ A NARROW ROLL-OFF IS MADE CAUSAL (V12, 2026-10-27). The filter above is ZERO-PHASE: its impulse response runs
     *  BOTH ways from t = 0, and the anti-causal half wraps onto the LAST samples of the block, which overlap-save never
     *  discards (only the first chanBins/OVERLAP_DIV). A quarter's roll-off keeps that half short enough not to matter
     *  much; a sixteenth's (Band spots' slice, flat over 7/8 of its rate) left block-rate spurs and images at −56…−63 dB
     *  (test-band-slice). So for any narrower roll-off the response is DELAYED by half the overlap — a linear phase,
     *  e^(−j2π·k·d/chanBins), d = chanBins/(2·OVERLAP_DIV) — and both halves land inside the discarded head. Cost: one
     *  complex multiply a bin (cached per size), and d output samples of constant latency (1.7 ms at 75 kHz). ★★★ 12-10 every
     *  channel asks for it now (ExtractCtx::causal defaults true — the RX888 MW block-rate comb, see vibedsp.h). */
    // ★★★ beta98 …and a quarter's roll-off too when the caller asks (ExtractCtx::causal — the zoom VIEWS): "short enough not
    //     to matter much" was −54 dBc of a strong signal just outside a deep-zoom view, smeared across the picture.
    if (taperDiv != 4 || ctx.causal) {
        if ((int)ctx.lin.size() != chanBins) {
            ctx.lin.resize((size_t)chanBins);
            const int d = chanBins / (2 * OVERLAP_DIV);
            for (int k = 0; k < chanBins; ++k) {
                const int off = (k < half) ? k : k - chanBins;
                const double a = -2.0 * M_PI * (double)off * (double)d / (double)chanBins;
                ctx.lin[(size_t)k] = cf32((float)std::cos(a), (float)std::sin(a));
            }
        }
        for (int k = 0; k < chanBins; ++k) ctx.slice[k] *= ctx.lin[(size_t)k];
    }

    // ★ SCALE. KissFFT normalises neither direction, so a forward of n_ followed by an inverse of
    //   chanBins leaves a gain of n_. Dividing by n_ makes a unit-amplitude input tone come back
    //   out at unit amplitude, which is what every caller expects and what the test asserts.
    const float g = 1.0f / (float)n_;
    for (int k = 0; k < chanBins; ++k) ctx.slice[k] *= g;

    // ★★★ PHASE-CONTINUE THE CHANNEL ACROSS BLOCKS. Each block is transformed independently, so
    //     the extracted channel's phase reference RESTARTS every block. The true signal at
    //     `centreBin` advances by 2*pi*centreBin*hop/n_ between blocks, and unless that is put
    //     back, every block boundary is a phase DISCONTINUITY. Repeating at the block rate, that
    //     radiates a COMB OF SPURS either side of any strong signal — which is what it looked
    //     like on air: a picket fence spreading +/-10 kHz around DDK (Stuart, 2026-08-02, "the
    //     detail is terrible"). It also puts a small error on the recovered frequency, and THAT
    //     is how it was first caught — by sweeping centreBin in the tests. Judging it by the
    //     frequency error alone badly understated it: the audible/visible damage is the comb.
    //     ★ Zero whenever centreBin is a multiple of OVERLAP_DIV, which is why the original
    //       test — centre bin 512 — never saw it. Sweep, do not sample.
    {
        // ★ blockIndex, NOT blocks_: the caller may be a different thread working on an older
        //   block, and the rotation belongs to the block the SAMPLES came from.
        const double turns = std::fmod((double)centreBin * (double)blockIndex
                                       * (double)hop() / (double)n_, 1.0);
        if (turns != 0.0) {
            const double a = -2.0 * M_PI * turns;
            const cf32 rot((float)std::cos(a), (float)std::sin(a));
            for (int k = 0; k < chanBins; ++k) ctx.slice[k] *= rot;
        }
    }

    inv.forward(ctx.slice.data(), out);       // cfg was built inverse — this IS the inverse transform

    // ★★★ DISCARD THE CORRUPTED HEAD. Overlap-save's whole trick: the first `ov/D` output samples
    //     of every block are the circular-convolution wrap-around, and only what follows is the
    //     linear result. Keeping them would put a click at every block boundary.
    const int drop = chanBins / OVERLAP_DIV;
    const int keep = chanBins - drop;
    std::memmove(out, out + drop, (size_t)keep * sizeof(cf32));
    return keep;
}

}  // namespace vibedsp
