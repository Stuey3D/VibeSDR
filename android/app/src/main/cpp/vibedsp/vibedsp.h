// VibeSDR V5 — clean-room, GPL-free on-device DSP.
//
// This module replaces the SDR++ Brown / FFTW / VOLK DSP used by
// local_sdr_shim.cpp. It is platform-independent C++17 (Android + iOS) and
// depends only on permissively-licensed code (KissFFT, BSD-3, vendored under
// third_party/). Everything here is original VibeSDR code unless noted.
//
// Build order (see Reference/VibeSDR_v5_Clean_DSP_Brief.md):
//   Phase 1  RealFFT (waterfall)            <-- this file starts here
//   Phase 2  DDC (NCO + decimate) + AM/SSB/CW/NFM
//   Phase 3  WFM mono + de-emphasis
//   Phase 4  WFM stereo (MPX)
//   Phase 5  RDS (redsea)
#pragma once
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <cmath>
#include <cstdint>
#include <limits>
#include <cstddef>
#include <complex>
#include <memory>
#include <map>
#include <functional>
#include <vector>
#include <string>
#include "width_shelf.h" // ★★★ b103 binaural width treble cut (header-only)
#include "hiss_ease.h"   // ★★ b101 hiss ease (header-only — no build list to touch)
#include "slice_pool.h"  // ★ rx888-multicore: the Channelizer's block-parallel forward FFT (header-only)
#include "binaural_coherence.h"   // ★★ b102 the Binaural AM coherence hiss filter
#include "loudness_leveller.h"    // ★★ b102 the AM family's programme loudness leveller (header-only)

namespace vibedsp {


// Sample types. Match the layout the shim already uses (interleaved float I/Q,
// stereo float L/R) so the swap into local_sdr_shim.cpp is mechanical.
using cf32 = std::complex<float>;
/** |z| for n samples, vectorised where the build allows (ddc.cpp). */
void complexMagnitudes(const cf32* z, float* out, int n);
struct stereo { float l, r; };

// ── RealFFT ────────────────────────────────────────────────────────────────
// Forward real-to-complex FFT for the waterfall. Wraps KissFFT's kiss_fftr.
// `size` must be even (we always use powers of two). Not thread-safe; one
// instance per pipeline thread.
// ★ `inverse` builds the complex-to-real transform instead (kiss_fftri) — V12 binaural SPREAD's
//   overlap-add filter bank resynthesises through it. Unnormalised, like KissFFT: a forward and an
//   inverse in a row scale by size().
class RealFFT {
public:
    explicit RealFFT(int size, bool inverse = false);
    ~RealFFT();
    RealFFT(const RealFFT&) = delete;
    RealFFT& operator=(const RealFFT&) = delete;

    int size() const { return n_; }
    int bins() const { return n_ / 2 + 1; } // unique non-negative-freq bins

    // Transform `n` real input samples -> `bins()` complex outputs.
    // Caller supplies input length == size(); out length == bins().
    void forward(const float* in, cf32* out);
    // Inverse only (built with inverse=true): `bins()` complex inputs -> size() real outputs.
    void inverse(const cf32* in, float* out);

    // Convenience: power spectrum in dB (10*log10(|X|^2)), length bins().
    // `scale` normalises for FFT size + window gain (caller-computed).
    void powerDb(const float* in, float* outDb, float scale = 1.0f);

private:
    int n_;
    void* cfg_ = nullptr;            // kiss_fftr_cfg
    std::vector<cf32> scratch_;      // bins() complex outputs
};

// ── ComplexFFT ───────────────────────────────────────────────────────────--
// Forward complex-to-complex FFT for the IQ WATERFALL. Output spans the full
// band -fs/2 .. +fs/2 (positive AND negative frequencies), so this — not RealFFT
// — is what the spectrum display uses. `size` is the bin count (power of two).
class ComplexFFT {
public:
    /** `inverse` builds an inverse transform instead — needed by the Channelizer, which
     *  forward-transforms the wide band once and inverse-transforms each channel's slice. */
    /** `accel` (★ mac-vdsp-test, Stuart 12-08): on a Mac server built with VIBE_VDSP, this transform runs on Apple's
     *  Accelerate (vDSP_DFT_zop — AMX/NEON, measured 1.3–1.7x PFFFT on an M5 Pro incl. the split/join). Only the
     *  channelizer's STAGE-1 forward transform asks for it; everything else, and every other platform, is unchanged. */
    explicit ComplexFFT(int size, bool inverse = false, bool accel = false);
    ~ComplexFFT();
    ComplexFFT(const ComplexFFT&) = delete;
    ComplexFFT& operator=(const ComplexFFT&) = delete;

    int size() const { return n_; }
    bool accelerated() const { return vd_ != nullptr; }   // ★ mac-vdsp-test
    void forward(const cf32* in, cf32* out);  // raw, DC at bin 0

    // Power spectrum in dB, fftshifted so bin 0 = -fs/2 and bin n/2 = DC (the
    // layout a waterfall expects). `win` (length size) is applied if non-null.
    void powerDbShifted(const cf32* in, const float* win, float* outDb, float scale = 1.0f);

private:
    void freePffft();
    void freeVdsp();
    int n_;
    bool  inverse_ = false;
    void* cfg_ = nullptr;            // kiss_fft_cfg — the reference path, and sizes pffft cannot do
    /* ★ PFFFT: 4.3x KissFFT at N=32768 on the Pi (measured). See the note at the top of fft.cpp
     *  for why the kiss path stays. The three buffers are 16-byte aligned because PFFFT reads and
     *  writes through SIMD loads; alignedIn_/alignedOut_ are only touched when a CALLER hands us
     *  an unaligned pointer, which the channelizer can. */
    void* pf_         = nullptr;     // PFFFT_Setup*
    void* work_       = nullptr;
    void* alignedIn_  = nullptr;
    void* alignedOut_ = nullptr;
    void* vd_  = nullptr;            // ★ VIBE_VDSP: vDSP_DFT_Setup (null = not in use)
    float* vre_ = nullptr; float* vim_ = nullptr; float* vore_ = nullptr; float* voim_ = nullptr;   // split planes
    std::vector<cf32> in_, out_;     // working buffers (length n_)
};

// ── Channelizer (fast convolution / overlap-save) ────────────────────────--
//
// ★★★ ONE FORWARD FFT, MANY CHANNELS. The architecture ka9q-radio uses, and the reason it runs
// dozens of receivers on modest hardware: the expensive full-rate work — the forward FFT — is
// done ONCE for the whole band, and every channel is then just a slice of those bins, multiplied
// by its own frequency-domain filter and inverse-transformed at its OWN (much lower) rate.
//
// The alternative, one DDC per channel, puts a complex multiply per INPUT sample on every
// channel: at 8 MSPS that is 8 million multiplies per second per listener before any filtering.
// Here, a listener costs one small inverse FFT at the channel rate. That is the difference
// between a handful of listeners and a lot of them — and on a single-user LOCAL session it
// removes the full-rate mixer the audio path currently runs alongside the spectrum FFT.
//
// ── How overlap-save works here ──
// Blocks of `fftSize` input samples overlap by `fftSize/OVERLAP_DIV`. Each block is transformed
// once. For a channel of `chanBins` bins (decimation D = fftSize/chanBins) we take the bins
// covering it, apply the transfer function, inverse-transform to `chanBins` samples, and DISCARD
// the first `chanBins/OVERLAP_DIV` — those are the ones circular convolution corrupted. What is
// left is genuine linear filtering, and it costs one small FFT.
//
// ★ THE CONSTRAINT, and it is the number to design around: the channel filter's impulse response
// must be SHORTER than the overlap. With OVERLAP_DIV = 4 that is fftSize/4 taps, which is
// generous — but it is why the overlap cannot simply be made tiny to save work.
class Channelizer {
public:
    /** Fraction of the block kept as overlap: 1/OVERLAP_DIV. Also the fraction of each
     *  channel's output discarded per block, so 4 means 75% of the work is useful. */
    static constexpr int OVERLAP_DIV = 4;

    explicit Channelizer(int fftSize);

    int fftSize() const { return n_; }
    /** New samples consumed per block — the rest is carried over as overlap. */
    int hop() const { return n_ - n_ / OVERLAP_DIV; }

    /** Push input; calls back once per completed block with the transformed bins (DC at 0).
     *  Bins stay valid only for the duration of the callback. */
    void feed(const cf32* in, int n, const std::function<void(const cf32* bins, int nbins)>& onBlock);

    /** ★★ rx888-multicore (2026-12-08): BLOCK-PARALLEL forward FFTs. When one feed() completes two or more blocks (a wide
     *  radio: an RX888 buffer of 131072 samples is 5⅓ blocks of a 32768-point FFT), their transforms are independent —
     *  each is the same FFT of its own window of the input — so they run on the caller + `workers` threads (a SlicePool,
     *  each participant its own transform object), and onBlock is then called for each IN ORDER on the calling thread,
     *  with blockIndex() exactly as before. The bins are BIT-IDENTICAL (the same transform, the same input, the same
     *  setup; test-channelizer-par checks it). A feed that completes fewer than two blocks takes the single-thread path.
     *  ★ Memory: one transform per worker (~1 MB at 32768 points) and a spectrum per block of the largest feed.
     *  `init(i, arg)` runs first on worker i (its name and rank). 0 = off (the default; frees the workers). */
    void setParallel(int workers, SlicePool::Init init = nullptr, void* arg = nullptr);
    int parallelWorkers() const { return pool_ ? pool_->workers() : 0; }

    /** ★ gpu-front-proto (2026-12-10, Mac server only, VIBE_GPU_FRONT=1): an OFFLOADED batch forward FFT. When set, a feed
     *  that completes two or more blocks hands their windows to it instead of the CPU transforms: lin(total) gives a
     *  buffer (unified memory) the input is laid out in exactly as lin_ is, run(n, hop, k) transforms the k windows and
     *  returns their spectra back to back (n each), valid until the next lin(). nullptr from either = failed: the
     *  channelizer drops the backend (the backend logs it) and does this feed, and every later one, on the CPU. Unset (the
     *  default, and everywhere but the Mac server) = the code path below, untouched. */
    struct BatchFft {
        virtual ~BatchFft() {}
        virtual cf32* lin(size_t samples) = 0;
        virtual const cf32* run(int n, int hop, int k) = 0;
        /** ★★ 12-16 THE WIDE ROW, EVERY BLOCK (Stuart: one zoom click out the waterfall "become[s] really low detail").
         *  On: run() also writes each block's WIDE-ROW dB — the 4-term Blackman-Harris applied in frequency
         *  (vibe_wide_window.h bhPower), × `scale`, 10·log10, + `calDb`, FFTSHIFTED (index 0 = −fs/2) — and rowDb()
         *  returns them back to back (n each) until the next run(). nullptr = not offered (the CPU computes it). */
        virtual void setRowDb(bool /*on*/, float /*scale*/, float /*calDb*/) {}
        virtual const float* rowDb() const { return nullptr; }
        /** ★★ 12-19 measured cost of one block on this GPU (ms, including the wide row's dB), from a short probe when it
         *  was made — 0 = not measured (the Metal path: proven on every Apple GPU it runs on). The caller compares it with
         *  the blocks a second its rate needs and does not hand the work to a GPU that cannot keep up. */
        virtual double msPerBlock() const { return 0.0; }
        /** ★★★ 12-19 PIPELINED (Vulkan): the DSP thread never waits on the GPU while the GPU works. submit(n, hop, k)
         *  starts the transforms of lin()'s windows and returns at once; collect(k, db) then hands back the PREVIOUS
         *  submission's spectra (k blocks, `db` its wide-row dB or nullptr), waiting only if the GPU is still on them —
         *  k = 0: nothing was pending; nullptr with k > 0: failed. So the blocks come out one feed late (~5 ms), in order.
         *  Two slots: lin() after collect() is never the buffer the GPU is reading. */
        virtual bool pipelined() const { return false; }
        virtual bool submit(int /*n*/, int /*hop*/, int /*k*/) { return false; }
        virtual const cf32* collect(int& k, const float*& db) { k = 0; db = nullptr; return nullptr; }
    };
    void setBatchFft(std::unique_ptr<BatchFft> b) { batch_ = std::move(b); }
    bool hasBatchFft() const { return (bool)batch_; }
    bool batchPipelined() const { return batch_ && batch_->pipelined(); }   // ★★ 12-19 its blocks come out one feed late
    /** ★★ 12-16 the offload's wide-row dB for the block onBlock() is being handed right now (see BatchFft::setRowDb);
     *  nullptr when this block came off the CPU or the offload does not offer it — the caller computes it then. */
    const float* blockRowDb() const { return blockRowDb_; }
    void setBatchRowDb(bool on, float scale, float calDb) { if (batch_) batch_->setRowDb(on, scale, calDb); }

    /** ★★★ PER-CALLER SCRATCH, so several threads can extract from the SAME block at once.
     *  extract() used to use members for its slice buffer and its cache of inverse transforms.
     *  That is fine for one caller and a data race for two: the slice is overwritten under the
     *  other thread's feet, and the plan cache is a std::map being INSERTED INTO while another
     *  thread reads it. VibeServer now runs a DSP thread per listener, all extracting channels
     *  from one shared forward FFT, so the scratch has to belong to the caller.
     *  ★ It failed exactly as the comment inside extract() warns a mistake here would: not a
     *    crash, but channels tuned somewhere other than asked for. */
    struct ExtractCtx {
        std::vector<cf32> slice;
        std::map<int, std::unique_ptr<ComplexFFT>> inv;
        std::vector<cf32> lin;   ///< ★ the causal shift's per-bin phases (narrow roll-off only — see extract)
        /** ★★★ beta98 make the quarter roll-off CAUSAL too (the delay a narrow roll-off always gets — see extract). For a
         *  ZOOM VIEW's channel: without it the zero-phase filter's anti-causal half wraps onto the kept tail of each block,
         *  and at a deep zoom (5–20 kHz views: 32–128-bin channels) a strong signal just outside the view came through as
         *  a skirt across it at −54…−58 dBc (test_view_channel). Causal: −90 dBc or better. A pure delay (chanBins/8
         *  samples): same magnitude, same placement, one complex multiply a bin.
         *  ★★★ 12-10 ON FOR EVERY CHANNEL (was: zoom views only — "the listeners' AUDIO channels leave it off"). The RX888 on
         *  MW: a 1318.36 Hz comb (= fs/hop, the block rate) up to +50 dB in the audio of EMPTY channels (Stuart's 819/855/864
         *  kHz recordings; it moved to exactly 2636.7 Hz at 129.6 MS/s). Offline (scratchpad comb harness, a carrier on every
         *  MW channel, 819 empty): zero-phase 1318 +25.8 dB, 3955 +30.3, the whole floor +21; causal 3.5 / 5.9 / 7.6 — the
         *  noise. Strong stations OUTSIDE the channel wrap in at every join; noise alone never showed it. The delay is N/(8·fs)
         *  whatever the width (126 µs at 32.4 MS/s), so every channel stays aligned with every other. */
        bool causal = true;
    };

    /** One channel taken from a transformed block.
     *  @param bins       the block handed to the feed() callback
     *  @param centreBin  channel centre as a SIGNED offset from DC (may be negative; wraps)
     *  @param chanBins   output size, a power of two dividing fftSize — decimation = fftSize/chanBins
     *  @param out        receives (chanBins - chanBins/OVERLAP_DIV) samples
     *  @return number of samples written */
    /** @param blockIndex WHICH block these bins came from — see below. */
    int extract(const cf32* bins, int centreBin, int chanBins, cf32* out, ExtractCtx& ctx,
                long long blockIndex) const;
    /** ★ V12 (2026-10-27): the same, with the roll-off over chanBins/`taperDiv` bins at each edge instead of a quarter
     *  (taperDiv 4 = the listeners' channels, unchanged). Band spots' slice uses 16 — flat over 7/8 of its rate, so every
     *  mode's passband sits in the flat part; its impulse response is still far inside the overlap (test-band-slice
     *  measures the block-rate spurs). */
    int extract(const cf32* bins, int centreBin, int chanBins, cf32* out, ExtractCtx& ctx,
                long long blockIndex, int taperDiv) const;
    int extract(const cf32* bins, int centreBin, int chanBins, cf32* out, ExtractCtx& ctx) const;
    /** ★★★ THE INDEX OF THE BLOCK CURRENTLY IN THE feed() CALLBACK.
     *  A channel's phase reference restarts every block, and extract() puts it back using this
     *  counter. That is correct only while extraction happens INSIDE the callback. Hand a block to
     *  another thread and the counter moves on before that thread gets to it, so it applies the
     *  rotation for the WRONG block — a phase discontinuity at every boundary, which is a comb of
     *  spurs and audibly broken audio.
     *  ★★ It bites SELECTIVELY, which is what makes it so confusing: the correction is exactly
     *  zero whenever centreBin is a multiple of OVERLAP_DIV, so roughly one frequency in four
     *  sounds perfect and the rest are distorted. Reported from the air as "tune to 7074 and it is
     *  broken, 7073.5 or 7074.5 is fine" (Stuart, 2026-08-05).
     *  ★ So: capture this WITH the block, and pass it back to extract(). */
    long long blockIndex() const { return blocks_; }
    /** Convenience for single-threaded callers — uses the channelizer's own scratch. ★ NOT safe
     *  to call from more than one thread; pass your own ExtractCtx if you might. */
    int extract(const cf32* bins, int centreBin, int chanBins, cf32* out);

private:
    int n_;
    ComplexFFT fwd_;
    std::vector<cf32> hist_;                       // [overlap][hop] assembled block
    int have_ = 0;                                 // samples currently in hist_ beyond the overlap
    long long blocks_ = 0;                         // blocks transformed — the channel phase reference
    std::vector<cf32> block_, spec_;
    ExtractCtx own_;                               // scratch for the single-threaded extract()
    // ★ rx888-multicore: setParallel's state
    std::unique_ptr<SlicePool> pool_;
    std::vector<std::unique_ptr<ComplexFFT>> pfwd_; // participant 1…N's transforms (0 = fwd_)
    std::vector<cf32> lin_;                        // [overlap + carried][this feed's input], contiguous
    std::vector<std::vector<cf32>> specs_;         // one spectrum per block of the feed
    std::unique_ptr<BatchFft> batch_;              // ★ gpu-front-proto: the offloaded transforms (nullptr = the CPU)
    const float* blockRowDb_ = nullptr;            // ★★ 12-16 the offload's wide-row dB for the block in onBlock()
    static void blockTask(void* ctx, int task, int who);
};

// ── Windows ──────────────────────────────────────────────────────────────--
// Fill `w` (length n) with the named window. Nuttall matches the current
// IQFrontEnd::FFTWindow::NUTTALL used by the shim so waterfall look is preserved.
void nuttallWindow(float* w, int n);
double windowCoherentGain(const float* w, int n); // sum(w)/n, for normalisation

// ── NCO / complex mixer ──────────────────────────────────────────────────--
// Frequency translation: multiplies the input by exp(-j*2*pi*f*n), i.e. shifts
// a signal at normalised frequency +f (cycles/sample, Hz/fs) down to 0 Hz.
// This is the "tune" stage of the DDC. Streaming; keeps phase across calls.
class NCO {
public:
    explicit NCO(double normFreq = 0.0) { setFreq(normFreq); }
    void setFreq(double normFreq);               // cycles/sample
    void mix(const cf32* in, cf32* out, int n);  // out[i] = in[i]*exp(-j*phase)
    void reset() { cur_ = cf32(1.0f, 0.0f); sinceNorm_ = 0; }
private:
    // Recursive complex rotator: cur_ holds exp(-j*phase), advanced by a constant
    // multiply per sample (no per-sample trig — this runs at the full input rate,
    // so it's the hottest loop). Renormalised periodically to fight drift.
    cf32 cur_ = cf32(1.0f, 0.0f);
    cf32 rot_ = cf32(1.0f, 0.0f);                // exp(-j*step)
    int  sinceNorm_ = 0;
};

// ── FIR low-pass design ──────────────────────────────────────────────────--
// Windowed-sinc real low-pass. `cutoff` and `transition` are normalised
// (cycles/sample). Returns unity-DC-gain taps. Used as the DDC anti-alias /
// channel filter ahead of decimation, and reusable for audio shaping.
// `deepStop` swaps the Hamming window (~53 dB stopband) for a Blackman (~74 dB).
// Costs ~1.7x the taps for the same transition. Worth it for the LAST decimation
// stage: whatever it fails to attenuate FOLDS into the audio, and on a crowded band
// a neighbour 10 kHz away can be 60 dB louder than the signal you actually want.
std::vector<float> designLowpass(double cutoff, double transition, bool deepStop = false);

// ── FIR decimator (complex) ──────────────────────────────────────────────--
// Applies a real-tap low-pass to a complex stream and keeps every Dth sample.
// Streaming: state persists across process() calls. Only computes the outputs
// it keeps (no wasted MACs on discarded samples).
class FirDecimator {
public:
    FirDecimator(std::vector<float> taps, int decim);
    int taps() const { return K_; }   // ★ for the VIBE_DSP_PLAN diagnostic
    // Filters `n` inputs; writes up to n/D (+/-1) outputs; returns the count.
    // `out` must hold at least n/decim + 1 samples.
    int process(const cf32* in, int n, cf32* out);
    int decim() const { return decim_; }
    int maxOut(int n) const { return n / decim_ + 1; }
    void reset();
    /** ★★★ MOVE THE CORNER WITHOUT LOSING THE HISTORY. Replacing a FirDecimator to change its
     *  cutoff throws buf_ away, and a filter that restarts from zeros emits its own startup
     *  transient — a CLICK in an audio path, and a bogus reading in a measurement one (see
     *  AdaptiveIf::setBandwidth, where exactly that made the narrowing decision chatter).
     *  Swapping only the coefficients keeps the delay line AND the decimation phase, so the
     *  output stays continuous across the change and nothing downstream desynchronises.
     *  ★★ SAME LENGTH ONLY. buf_ is sized against K-1 and phase_ counts against decim_, so a
     *  different tap count is a different filter, not a retune. Returns false and changes
     *  NOTHING in that case — a caller that cannot guarantee the length must handle the
     *  refusal rather than assume it worked. */
    bool retune(const std::vector<float>& taps);
private:
    // Block-contiguous convolution: buf_ holds the K-1 history followed by the
    // current block, so each output is a forward dot product over contiguous
    // samples with the reversed taps — vectorisable (NEON). phase_ counts down to
    // the next kept (decimated) output.
    std::vector<float> rtaps_;   // reversed taps
    std::vector<cf32>  buf_;     // [K-1 history][block][slack] — never shrunk (see ddc.cpp)
    int decim_, phase_, K_;
    // ★ x86 only (empty elsewhere): the taps PAIR-DUPLICATED and laid out in two phase-shifted banks
    //   so every load of the delay line is ALIGNED — see FirDecimator::buildBank_ in ddc.cpp.
    std::vector<float> bank_;
    int Lp_ = 0, bankOff_ = 0;
    void buildBank_();
};

// ── Half-band decimator (complex, by 2) ─────────────────────────────────────────────────────────────────────────
/** ★ V12 (2026-10-27, v12-band-dc): Band's tap front end on the Pi 2 — see vibe_wide_tap.h. A HALF-BAND low-pass (cutoff
 *  at a quarter of the input rate) has every even-offset tap but the centre at ZERO, so y[m] = c·x[2m] +
 *  Σ_j h_j·(x[2m−(2j−1)] + x[2m+(2j−1)]): the odd input samples form one stream, the even another, and four outputs are
 *  computed at once with contiguous loads (NEON on both ARMs, SSE2 on x86, scalar elsewhere) — no horizontal sums, half
 *  the multiplies of a plain FIR. FirDecimator's per-output dot product of 13–31 taps was 66 instructions per input
 *  sample on the Pi 2's build; this is a few.
 *  `halfTaps` P = non-zero taps either side of the centre (the filter is 4P−1 long, Blackman-windowed: ~74 dB). Streams:
 *  an odd-length block keeps its last sample for the next. */
class HalfbandDecimator {
public:
    explicit HalfbandDecimator(int halfTaps);
    /** P for a transition `trans` (cycles/sample of the INPUT, centred on 0.25): the same length rule as designLowpass. */
    static int halfTapsFor(double trans);
    int halfTaps() const { return P_; }
    /** Input samples by which an output lags the last input consumed (for capture stamps). */
    int delaySamples() const { return 2 * P_ - 1; }
    /** ★ b101 forget the history: the next sample starts a fresh stream (the filter's own start-up — SnrPeakMeter's
     *  gapped frames). Keeps the storage. */
    void reset();
    /** Writes up to (n + 1) / 2 outputs; returns the count. */
    int process(const cf32* in, int n, cf32* out);
    float tap(int j) const { return h_[(size_t)j]; }   ///< j = 0: the centre; 1…P: the pairs (tests)
private:
    int P_;
    std::vector<float> h_;                  // [0] centre, [j] the pair at ±(2j−1)
    std::vector<float> eR_, eI_, oR_, oI_;   // planar even / odd history (+ the new block) — grow-only storage
    size_t len_ = 0;                         // pairs held (the vectors' sizes are capacity, never zero-filled per call)
    bool carry_ = false; cf32 carried_{0, 0};
};

// ── Display SNR: peak over the noise floor, at ONE fixed resolution bandwidth ───────────────────────────────────────
/** ★★★ b101 THE METER'S DISPLAYED SNR (`sig.snrPk`, Stuart 2026-12-02). The server's `sig.snr` is a CHANNEL SNR — the
 *  power in the listener's passband over the noise in the same bandwidth — and it is what Adaptive NR, the decoders and
 *  every gate use; it stays exactly as it is. But it is not what a listener means by "SNR": BBC Radio 5 on 909 kHz
 *  (RX888) read "SNR 32" while the carrier stood 52–60 dB clear of the floor by eye, and every other SDR program puts it
 *  near 60. The old meter (chan − floor) read like that too, but off whatever FFT the radio ran, so it moved with the FFT
 *  size and the capture-wide floor.
 *  So, for DISPLAY: the strongest component in the passband over the noise floor, BOTH in one fixed resolution
 *  bandwidth (kRbwHz, an equivalent noise bandwidth), measured on the listener's OWN baseband — the dial at DC, before
 *  the channel filter — never on the waterfall's FFT, so no zoom, span or FFT size can move it.
 *   · Frames: a Hann FFT of ~kRbwHz/1.5 bin spacing, kFramesPerSec of them a second, GAPPED — each frame is cut from a
 *     fresh run of input (half-band decimators reset, a warm-up discarded), and the input between frames is not touched.
 *     On a 2.4 MS/s capture that is ~20 % of the samples through a 2-tap half-band and almost nothing after it.
 *   · Every kFramesPerUpdate frames (~0.75 s) the averaged power gives: PEAK = the strongest bin inside the passband
 *     (the carrier on AM, the strongest component on SSB/CW), parabola-interpolated so a tone between bins reads true;
 *     FLOOR = the 10th percentile of every usable bin — the passband AND a guard band either side of it — bar the
 *     peak's own ±2 bins, the lower of this reading and the last (~1.5 s; see update_), corrected from a 10th percentile
 *     to the mean of the noise (Wilson–Hilferty on the frames averaged). The guard band is what makes it work on AM:
 *     inside a broadcast channel the sidebands cover the passband and a floor taken there reads ~16 dB high (measured,
 *     RX888 909 kHz, 12-02).
 *   · Display = peak − floor + 10·log10(ENBW / kRbwHz) — exact for a tone over white noise whatever FFT size the rate
 *     forced — clamped 0…kMaxDb. NaN until the first window, and for WFM (not run).
 *  Threads: everything but snrDb() and retune() on the caller's DSP thread. */
class SnrPeakMeter {
public:
    static constexpr double kRbwHz = 100.0;        ///< the bandwidth the figure is quoted in (ENBW), Hz — see setup()
    static constexpr double kFramesPerSec = 16.0;
    static constexpr int    kFramesPerUpdate = 12; ///< ~0.75 s of frames in each reading's average
    /** ★★ 12-11 SLIDING (Stuart: "the SNR meter … so the analogue dial in the app responds better again"): the same 12-frame
     *  average, but a reading every kFramesPerBlock frames (~0.19 s) instead of every 12 — the window slides a block at a
     *  time. The floor keeps its ~1.5 s minimum (the last kBlocks + 1 readings span two whole windows), so it never flickers. */
    static constexpr int    kFramesPerBlock = 3;
    static constexpr int    kBlocks = kFramesPerUpdate / kFramesPerBlock;
    static constexpr int    kFramesPerChan = 4;    ///< ~0.25 s a channel-SNR reading (chanSnrDb)
    static constexpr float  kMaxDb = 80.0f;
    SnrPeakMeter();
    ~SnrPeakMeter();
    /** (Re)build for this input: `inRate` Hz with the dial at DC, the passband [pbLoHz, pbHiHz] relative to the dial, the
     *  input flat to ±flatHz (a slice's taper, a capture's anti-alias edge). Cheap when nothing changed. */
    void setup(double inRate, double pbLoHz, double pbHiHz, double flatHz) { setup(inRate, pbLoHz, pbHiHz, flatHz, kRbwHz, 0.0); }
    /** ★★★ 12-11 THE SAME METER AT ANOTHER RESOLUTION (WFM — see kWfmRbwHz): `rbwHz` the bandwidth the frames are cut to
     *  (the display figure is quoted in it), `guardHz` the guard band either side of the passband (≤ 0 = the default rule,
     *  half the passband, at least 3 kHz). A change of either starts the meter again with no readings (a different scale). */
    void setup(double inRate, double pbLoHz, double pbHiHz, double flatHz, double rbwHz, double guardHz);
    /** ★ 12-11 THE RF ALTERNATIVE FOR WFM, MEASURED AND NOT WIRED: this meter at ~1.2 kHz bins with a guard band of
     *  kWfmGuardX × the passband either side reads a clean FM channel's C/N to < 0.5 dB, but on a crowded band (stations every
     *  200 kHz) its guard band is all neighbours and it reads ~10 dB for a 20 / 35 dB station — as the waterfall window does.
     *  WFM's channel SNR is the MPX gap instead (RxPipeline::fmGapStep_); vibeserver/test-wfm-chan-snr compares the three. */
    static constexpr double kWfmRbwHz = 2000.0;
    static constexpr double kWfmGuardX = 1.5;
    /** ★★★ 12-11 WFM's DISPLAY SNR (sig.snrPk in WFM — what the dial shows; Adaptive NR keeps the MPX gap's sig.snr). Stuart,
     *  Pi 500 V4: BBC Northampton 104.2 peak −32 over a band floor of −89 on the waterfall read 34 on the dial ("should be
     *  about 50"). The eye reads PEAK DENSITY over FLOOR DENSITY, so this does too: kWfmRbwHz bins (2 kHz), the strongest in
     *  the ±100 kHz channel over a floor taken across a guard band as wide as the input holds (kWfmGuardHz either side;
     *  a shared dial sees ±1 MHz, a listener's slice its own ±0.27·rate) at a LOW percentile (kWfmFloorQ) — the real
     *  gaps between stations, not the neighbours' skirts, which filled the 10th percentile on a crowded band. No ENBW
     *  correction (setSpread): an FM channel is a density, not a tone. */
    static constexpr double kWfmGuardHz = 1.0e6;
    static constexpr double kWfmFloorQ = 0.03;
    static constexpr double kWfmPeakSmoothHz = 5000.0;   ///< WFM's peak is the strongest ±this mean (update_)
    static constexpr double kWfmMinGapHz = 12000.0;      ///< WFM: this much of flat floor in view, or no reading (update_)
    int gapBinsDiag() const { return gapBins_; }          ///< WFM: bins within 2 dB of the floor at the last reading
    /** The floor's percentile (0.10 = the default) — the bias correction follows it. Call before setup(). */
    void setFloorQuantile(double q) { floorQ_ = std::max(0.005, std::min(0.5, q)); }
    /** True = a spread signal (WFM): the display figure is peak density over floor density, no tone correction. */
    void setSpread(bool on) { spread_ = on; }
    /** ★ A front-end step is going through (RxPipeline's hold): drop the frame being collected; the next feed() starts a
     *  fresh one. The published figure stands. */
    void dropFrame() { inFrame_ = false; skipLeft_ = 0; }
    void disable();
    bool enabled() const { return on_; }
    void feed(const cf32* x, int n);
    /** A different station (any thread): the floor's minimum statistic starts again at the next reading (the last floor
     *  stands until then). The averaging window carries on, so a Doppler lock re-pointing the NCO 25 times a second still
     *  gets readings. */
    void retune() { retuneReq_.store(true, std::memory_order_relaxed); }
    /** The display SNR, dB (any thread). NaN = none yet / not running. */
    float snrDb() const { return out_.load(std::memory_order_relaxed); }
    /** ★★★ The CHANNEL SNR (any thread): the passband's power over the noise in the same bandwidth, the noise from this
     *  meter's floor — accurate on a crowded band, where a window of the waterfall's bins has no gaps. NaN until the
     *  first floor. See chanUpdate_(). */
    float chanSnrDb() const { return chan_.load(std::memory_order_relaxed); }
    // ── diagnostics / tests ──
    double rateHz() const { return fsM_; }
    double rbwHz() const { return rbw_; }
    int    fftN() const { return n_; }
    double enbwHz() const { return n_ > 0 ? 1.5 * fsM_ / n_ : 0.0; }
    double usableHz() const { return fUse_; }
    int    stages() const { return (int)hb_.size(); }
    float  lastPeakDb() const { return lastPk_; }      ///< per-bin power, dB (tone amplitude² units)
    float  lastFloorDb() const { return lastFloor_; }  ///< the noise MEAN per bin, dB, after the bias correction
private:
    void startFrame_();
    void frameDone_();
    void update_();
    void chanUpdate_();
    bool on_ = false;
    double inRate_ = 0, pbLo_ = 0, pbHi_ = 0, flat_ = 0;   // what setup() was last given
    double rbw_ = kRbwHz, guard_ = 0;                      // ★ 12-11 the resolution and guard band (kWfmRbwHz: the RF comparison)
    double floorQ_ = 0.10; bool spread_ = false; int gapBins_ = 0;           // ★ 12-11 WFM's display: a low percentile, no tone correction
    double fsM_ = 0, fUse_ = 0;
    int n_ = 0;
    std::vector<std::unique_ptr<HalfbandDecimator>> hb_;
    std::vector<cf32> s0_, s1_;          // cascade scratch (ping-pong)
    std::vector<cf32> frame_;            // the frame being collected
    int filled_ = 0, warm_ = 0, warmLeft_ = 0;
    long long skipLeft_ = 0, period_ = 0, used_ = 0;   // input samples: before the next frame / between starts / this frame
    bool inFrame_ = false;
    std::unique_ptr<ComplexFFT> fft_;
    std::vector<float> win_;
    float winNorm_ = 1.0f;               // 1 / (Σw)²: a tone of amplitude A reads A² in its bin
    std::vector<cf32> fftIn_, fftOut_;
    std::vector<double> acc_, accS_;
    int accN_ = 0, accSN_ = 0;
    std::vector<float> scratch_;
    float floorMin_ = NAN, floorPrev_ = NAN, biasDb_ = 0.0f;
    bool floorFresh_ = false;
    std::vector<double> blk_;            // ★ 12-11 kBlocks blocks of kFramesPerBlock frames each (the sliding window)
    int blkCur_ = 0, blkN_ = 0, blkFull_ = 0;
    float floorHist_[kBlocks + 1] = {};  // the last kBlocks + 1 floor readings (≈ 1.5 s): the floor's minimum
    int floorHistN_ = 0, floorHistPos_ = 0;
    float lastPk_ = NAN, lastFloor_ = NAN;
    std::atomic<bool> retuneReq_{false};
    std::atomic<float> out_{NAN};
    std::atomic<float> chan_{NAN};
};

/** ★★★ 12-11 WFM's DISPLAY SNR FOR A LISTENER'S OWN CHANNEL (a ClientDsp) — the same figure as SnrPeakMeter's WFM mode
 *  (peak density over ±kWfmPeakSmoothHz in the channel, over the kWfmFloorQ floor of 2 kHz bins, minimum over ~1.5 s), but
 *  read off the SHARED forward FFT the channeliser already made of the whole capture, not off the listener's slice: a
 *  slice is ±0.27 of its rate (±162 kHz at 600 kS/s), and with stations 200 kHz either side there is no gap in it at all
 *  — measured, its floor was the neighbours' skirts and a C/N 30 station read 24 (equal neighbours) or 15 (+20 dB)
 *  instead of 36. Here the floor is taken across ±kWfmGuardHz of the capture (its outer 1/16 left out — the anti-alias
 *  roll-off). Units cancel: peak and floor come off the same bins.
 *  The bins are the channeliser's rectangular-window transform; a Hann is applied in frequency (X[k] − ½(X[k−1] + X[k+1]))
 *  so a strong station's leakage stays out of the gaps. Fed one block in `every` (~16 a second — the cost is the bins
 *  of ±1.1 MHz once per fed block); a front-end step's hold drops the blocks it covers. One listener's thread. */
class WfmBinsMeter {
public:
    void configure(int fftSize, double binHz) {
        if (fftSize == n_ && binHz == binHz_) return;
        n_ = fftSize; binHz_ = binHz;
        g_ = std::max(1, (int)std::lround(SnrPeakMeter::kWfmRbwHz / binHz));
        reset();
    }
    void reset() { acc_.clear(); blk_.clear(); blkN_ = 0; blkCur_ = 0; filled_ = 0; hist_.clear(); centre_ = INT32_MIN; out_ = NAN; }
    /** ★ EVERY block, fed or not: a hole (holds kHoleHoldSec) or a gain / front-end guard on it (RxPipeline::noteGainStep's
     *  — the shim's block flag) holds the meter; an episode at most kMaxHoldSec, ended by kQuietSec with no event (the
     *  same rule as RxPipeline's gap meter). True = hold this block. */
    bool holdStep(bool hole, bool guard, double sec) {
        if (hole) holeLeft_ = std::max(holeLeft_, kHoleHoldSec);
        const bool trig = guard || holeLeft_ > 0.0;
        holeLeft_ = std::max(0.0, holeLeft_ - sec);
        if (!trig) { quiet_ += sec; if (quiet_ >= kQuietSec) held_ = 0.0; return false; }
        quiet_ = 0.0;
        if (held_ >= kMaxHoldSec) return false;
        held_ += sec; return true;
    }
    static constexpr double kHoleHoldSec = 0.1, kMaxHoldSec = 2.0, kQuietSec = 1.0;
    /** The dial moved (another station): the floor's minimum starts again, the window empties. */
    void retune() { reset(); }
    /** One block's bins (natural FFT order), the dial at signed bin `cb`, the channel ±`halfHz`. */
    void feed(const cf32* X, int cb, double halfHz) {
        if (n_ <= 0 || !X) return;
        const int edge = n_ / 2 - n_ / 16 - 1;
        const int w = std::min((int)(SnrPeakMeter::kWfmGuardHz / binHz_), edge);
        int lo = std::max(-edge, cb - w), hi = std::min(edge, cb + w);
        const int G = (hi - lo + 1) / g_;
        if (G < 16) return;
        if (cb != centre_ || G != (int)acc_.size()) { reset(); centre_ = cb; acc_.assign((size_t)G, 0.0); blk_.assign((size_t)G * kBlocks, 0.0); }
        lo_ = lo; half_ = halfHz;
        double* b = blk_.data() + (size_t)blkCur_ * G;
        auto at = [&](int k) { return X[(size_t)((k % n_ + n_) % n_)]; };
        for (int j = 0; j < G; ++j) {
            double s = 0.0;
            for (int i = 0; i < g_; ++i) {
                const int k = lo + j * g_ + i;
                const cf32 h = at(k) - 0.5f * (at(k - 1) + at(k + 1));
                s += (double)std::norm(h);
            }
            b[j] += s;
        }
        if (++blkN_ < SnrPeakMeter::kFramesPerBlock) return;
        blkN_ = 0;
        if (++filled_ < kBlocks) { blkCur_ = (blkCur_ + 1) % kBlocks; return; }
        filled_ = kBlocks - 1;
        std::fill(acc_.begin(), acc_.end(), 0.0);
        for (int q = 0; q < kBlocks; ++q) { const double* s = blk_.data() + (size_t)q * G; for (int j = 0; j < G; ++j) acc_[(size_t)j] += s[j]; }
        read_(G);
        blkCur_ = (blkCur_ + 1) % kBlocks;
        std::fill(blk_.begin() + (size_t)blkCur_ * G, blk_.begin() + (size_t)(blkCur_ + 1) * G, 0.0);
    }
    float snrDb() const { return out_; }
private:
    static constexpr int kBlocks = SnrPeakMeter::kBlocks;
    void read_(int G) {
        const double gHz = g_ * binHz_;
        // the channel's groups (signed bins → group index) and the peak: the strongest ±kWfmPeakSmoothHz mean
        const int c0 = (int)std::floor(((centre_ - half_ / binHz_) - lo_) / g_), c1 = (int)std::ceil(((centre_ + half_ / binHz_) - lo_) / g_);
        const int sm = std::max(0, (int)std::lround(SnrPeakMeter::kWfmPeakSmoothHz / gHz));
        double best = -1.0;
        for (int j = std::max(0, c0); j <= std::min(G - 1, c1); ++j) {
            double a = 0.0; int c = 0;
            for (int q = std::max(0, j - sm); q <= std::min(G - 1, j + sm); ++q) { a += acc_[(size_t)q]; ++c; }
            if (c && a / c > best) best = a / c;
        }
        if (!(best > 0.0)) return;
        std::vector<double>& f = scratch_; f.assign(acc_.begin(), acc_.end());
        const int q = std::min(G - 1, (int)(G * SnrPeakMeter::kWfmFloorQ));
        std::nth_element(f.begin(), f.begin() + q, f.end());
        if (!(f[(size_t)q] > 0.0)) return;
        const double fNow = 10.0 * std::log10(f[(size_t)q]);
        hist_.push_back(fNow); if ((int)hist_.size() > kBlocks + 1) hist_.erase(hist_.begin());
        double fMin = fNow; for (double v : hist_) fMin = std::min(fMin, v);
        // the percentile's bias to the noise MEAN (Wilson–Hilferty, as SnrPeakMeter): ν = 2 × the independent bins summed —
        // a group's g bins through the frequency-domain Hann (ENBW 1.5 bins), kFramesPerUpdate frames
        const double nu = 2.0 * SnrPeakMeter::kFramesPerUpdate * std::max(1.0, g_ / 1.5);
        const double p = SnrPeakMeter::kWfmFloorQ, t = std::sqrt(-2.0 * std::log(p));
        const double z = -(t - (2.515517 + 0.802853 * t + 0.010328 * t * t) / (1.0 + 1.432788 * t + 0.189269 * t * t + 0.001308 * t * t * t));
        const double c = 2.0 / (9.0 * nu), qq = std::pow(1.0 - c + z * std::sqrt(c), 3.0);
        const double floorMean = fMin - 10.0 * std::log10(qq);
        out_ = (float)std::max(0.0, std::min((double)SnrPeakMeter::kMaxDb, 10.0 * std::log10(best) - floorMean));
    }
    int n_ = 0, g_ = 1, lo_ = 0, centre_ = INT32_MIN, blkCur_ = 0, blkN_ = 0, filled_ = 0;
    double holeLeft_ = 0.0, held_ = 0.0, quiet_ = 0.0;
    double binHz_ = 0.0, half_ = 100000.0;
    std::vector<double> acc_, blk_, scratch_, hist_;
    float out_ = NAN;
};

/** ★★★ b102 THE AM PROGRAMME SNR (Stuart 12-05: "switch it to programme please as that is what it needs to work on").
 *  The display SNR (SnrPeakMeter) of an AM station is its CARRIER over the floor, and a strong carrier can carry weak
 *  sidebands: 630 kHz reads 28 dB on the page with its programme ~10 dB over the noise, so curve D, Adaptive NR and the
 *  leveller's boost cap treated it as a strong station. This measures what the listener hears: the PROGRAMME against the
 *  noise, on the channel IQ, in every carrier-shaped AM mode (plain AM's envelope detector included — SyncAm's own
 *  measurement only runs with auto bandwidth).
 *  · The station's programme modulates BOTH sidebands with the same audio, mirrored about the carrier: it is all IN PHASE
 *    with the carrier. Receiver noise is circular — as much in quadrature as in phase. Per frame (a Hann FFT ~10 times a
 *    second) the carrier is found and derotated to DC (its frequency tracked from frame to frame, so plain AM needs no
 *    PLL) and removed (the frame's weighted mean); for each pair of mirrored bins U = Y(+f), L = Y(−f) the cross-spectrum
 *    with its phase referenced to the carrier c, Re{U·L·c*²}/|c|², is P_I − P_Q, so P − Re{…} = 2·P_Q: the QUADRATURE
 *    power, which on a clean AM channel is the noise alone however loud the programme (SyncAm::measure_ in amsync.cpp
 *    uses the same cross-spectrum on its tracker's output).
 *  · NOISE = the quadrature power's floor: smoothed 0.3 s, a minimum per second, the lowest of the last 8 s (× kMinBias:
 *    minimum → mean, from synthetic AM in white noise: ±0.5 dB from 0 to 30 dB). The minimum because the quadrature also
 *    carries what a coherent or envelope detector never hears and that rises and falls with the programme — a skywave
 *    path's or a synchronous network's unmirrored sidebands (1368 kHz at night, 693 BBC 5 Live), a transmitter's
 *    incidental PM. ★ Where even its floor stands over the receiver's own floor beside the channel (SnrPeakMeter, handed
 *    in by setFloorHint) by more than kFloorGrace, that floor (+3 dB) is the noise: on 693 the quadrature never falls
 *    below ~10 dB over the floor (5 Live has no pauses), and read as noise it made a 60 dB station "as weak as Caroline".
 *  · PROGRAMME = the band's total power (~4 s mean) − the noise. Absolute units: a fade lowers the programme against a
 *    steady floor, and the reading follows it over its 4 s.
 *  · Per band — < 1.5, 1.5–3, > 3 kHz to the passband edge, from 150 Hz — and overall. NaN until 1.5 s of frames, and in
 *    modes it cannot measure (the host falls back).
 *  Threads: feed / setup / disable on the DSP thread; the readings and reset() from any. */
class ProgrammeSnrMeter {
public:
    static constexpr int kBands = 3;
    static constexpr double kLowHz = 150.0, kB1Hz = 1500.0, kB2Hz = 3000.0;
    ProgrammeSnrMeter();
    ~ProgrammeSnrMeter();
    /** (Re)build for this channel: `rate` Hz with the carrier near DC, the passband's one-sided edge `edgeHz`. Cheap when
     *  nothing changed (a change of edge keeps the averages; a change of rate starts again). */
    void setup(double rate, double edgeHz);
    void disable();
    bool enabled() const { return on_; }
    /** A different station (any thread): the averages and the carrier search start again at the next frame. */
    void reset() { resetReq_.store(true, std::memory_order_relaxed); }
    void feed(const cf32* x, int n);
    /** The receiver's noise floor beside the channel, as a density (input amplitude² per Hz, the same units as feed's
     *  input) — SnrPeakMeter's floor. ≤ 0 = none. Any thread. */
    void setFloorHint(double densPerHz) { floorDens_.store(densPerHz > 0.0 && std::isfinite(densPerHz) ? densPerHz : 0.0, std::memory_order_relaxed); }
    /** The overall programme SNR, dB (programme power over noise power in the same bins, per sideband). NaN = none yet. */
    float snrDb() const { return out_.load(std::memory_order_relaxed); }
    float bandSnrDb(int b) const { return b >= 0 && b < kBands ? band_[b].load(std::memory_order_relaxed) : NAN; }
    // ── diagnostics / tests ──
    float carrierOffsetHz() const { return (float)offHz_; }
    /** The quadrature floor over the receiver's floor (dB, all bands); > 3 dB = the receiver's floor was the noise. */
    float quadOverFloorDb() const { return quadOverFloor_.load(std::memory_order_relaxed); }
    int   fftN() const { return n_; }
    long  frames() const { return frames_; }
private:
    void frame_();
    void acquire_();
    void clear_();
    static float snrOf_(double s, double n);
    static constexpr int kHist = 8;                 ///< the quadrature floor's history, s (a minimum per second)
    static constexpr double kMinBias = 1.25;        ///< minimum → mean of the smoothed noise (synthetic AM + white noise)
    static constexpr double kFloorGrace = 2.0;      ///< the receiver floor's cap on the quadrature floor (+3 dB)
    bool on_ = false;
    double rate_ = 0, edge_ = 0;
    int n_ = 0, hop_ = 0, fill_ = 0, skip_ = 0;
    std::unique_ptr<ComplexFFT> fft_;
    std::vector<float> win_;
    double winSum_ = 0, winSq_ = 0;
    std::vector<cf32> buf_, tmp_, out_f_;
    int kLo_ = 0, kB1_ = 0, kB2_ = 0, kHi_ = 0, nBin_[kBands]{};
    bool acq_ = false;
    double offHz_ = 0, ph_ = 0;            // the carrier's tracked offset, and the derotator's phase at the next frame start
    std::complex<double> cPrev_{0.0, 0.0};
    int lost_ = 0;
    double P_[kBands]{};                    // total power per band (per sideband), ~4 s
    double Qs_[kBands]{}, Qmin_[kBands]{};  // the quadrature power (0.3 s smoothing) and this second's minimum
    double Qh_[kHist][kBands]{};
    int sub_ = 0, histPos_ = 0, histN_ = 0;
    long frames_ = 0;
    std::atomic<double> floorDens_{0.0};
    std::atomic<float> quadOverFloor_{NAN};
    std::atomic<bool> resetReq_{false};
    std::atomic<float> out_{NAN};
    std::atomic<float> band_[kBands];
};

// ── Zoom spectrum ────────────────────────────────────────────────────────--
//
// ★★★ WHY THIS EXISTS. Cropping a wide FFT cannot add resolution. At 8 MSPS a 32768-point FFT
// has 244 Hz bins, so a 16 kHz view is ~65 real bins stretched across 1024 output ones — 16x
// interpolation, which is the blocky zoom. The fix is NARROWER BINS, not more of them: shift the
// view centre to DC, decimate to the view span, and FFT *that*. 1024 points of a 16 kHz stream is
// ~16 Hz per bin. Cost barely moves with zoom depth, because the FFT never grows.
//
// ★★ TWO METHODS, SAME OUTPUT, DIFFERENT COST CURVE. Both hand back a narrow decimated stream, so
// they give the SAME detail — the choice is entirely about how the cost scales with listeners:
//
//   Direct  — NCO + decimating FIR cascade. Cheapest for one listener (measured ~2.4x lighter
//             than Shared on a Pi 500 at 8 MSPS), but the NCO runs at the FULL input rate, so
//             every extra listener pays it again: +13% of a core each, out of road at ~8.
//   Shared  — a slice of the Channelizer's shared forward FFT. High fixed cost, then ~FLAT:
//             +0.02% per extra listener. Pays from about three listeners upward.
//
// ★★★ THE METHOD IS CHOSEN AT SETUP AND HELD FOR THE PROCESS (Stuart, 2026-08-02: *"never switch
// methods live, it is in the setup"*). It is not adaptive and must not become adaptive: switching
// mid-stream means swapping filter state under a running demodulator, which is the same
// discontinuity that leaves RDS half-dead after an idle resume.
class ZoomSpectrum {
public:
    enum class Method { Direct, Shared };

    /** @param sampleRate input IQ rate  @param bins output FFT size (waterfall width) */
    ZoomSpectrum(double sampleRate, Method m, int bins = 1024);
    ~ZoomSpectrum();

    Method method() const { return method_; }

    /** Ask for a view: `offsetHz` from band centre, `spanHz` wide, at `rateHz` frames/sec.
     *  The delivered span is the next achievable one at or above `spanHz` (decimation is a
     *  power of two), so read it back with spanHz() — a caller that assumes it got exactly
     *  what it asked for will draw the frequency scale wrong. */
    void configure(double offsetHz, double spanHz, double rateHz);
    /** Diagnostics: called on each (re)configure with what this object actually derived. */
    using LogFn = std::function<void(double fs, double offHz, double reqSpan, double rawSpan,
                                     int decim, int centreBin, int chanBins)>;
    void setLog(LogFn f) { logCb_ = std::move(f); }
    void disable();
    bool enabled() const { return enabled_; }
    /** ★★ PRIMED: a frame has come out since the last rebuild_() (a change of decimation empties the window and the
     *  filters, and the new view must collect a whole window of decimated samples first — a few ms shallow, hundreds
     *  deep). Until then the caller keeps the wide spectrum going (RxPipeline::zoomPrimed) so frames never stop. */
    bool primed() const { return primed_; }

    /** ★★★ The span the FRAME covers — exactly what configure() was asked for. Decimation is a
     *  power of two, so the DSP works at a slightly wider span internally and the frame is
     *  cropped back to the request. It has to be exact: the client scales the frame by the span
     *  IT asked for, so delivering a wider one draws every signal progressively further from
     *  centre the deeper you zoom (Stuart, 2026-08-02: "when zoomed out the spectrum is in the
     *  correct spot, when zooming in it shifts"). 0 when disabled. */
    double spanHz()  const { return reqSpanHz_; }
    /** The wider span the DSP actually runs at, before the crop. Diagnostics only. */
    double rawSpanHz() const { return spanHz_; }
    /** View centre actually being delivered, as an offset from band centre, Hz. */
    double offsetHz() const { return offsetHz_; }
    int    bins() const { return bins_; }

    /** Feed the same IQ the wide path sees. Calls back at ~the configured rate with a
     *  fftshifted dB row of `bins()` entries covering `offsetHz() +/- spanHz()/2`.
     *  Cheap and allocation-free when disabled. */
    void feed(const cf32* iq, int n,
              const std::function<void(const float* db, int bins)>& onFrame);

private:
    void rebuild_();
    void push_(const cf32* x, int n, const std::function<void(const float*, int)>& cb);

    double sampleRate_;
    Method method_;
    int    bins_;
    bool   enabled_ = false;
    bool   primed_  = false;   // see primed()
    double offsetHz_ = 0.0, spanHz_ = 0.0, reqSpanHz_ = 0.0, rateHz_ = 15.0;
    int    decim_ = 1;

    // Output stage, shared by both methods: collect `bins_` decimated samples, FFT, emit.
    // ★ The internal FFT is 2x the output width. Cropping to the requested span keeps between
    //   bins_ and 2*bins_ of it (the ratio is always > 1/2, since decimation steps by two), so
    //   the crop is then DOWNsampled to bins_ — never stretched. Downsampling cannot invent
    //   detail; interpolating back up to width would have quietly undone the point of all this.
    std::unique_ptr<ComplexFFT> fft_;
    int fftN_ = 0;
    std::vector<float> win_, db_, out_;
    std::vector<float> acc2_;      // dB accumulator between emits — see push_()
    int    avgN_ = 0;              // windows summed into acc2_
    std::vector<cf32>  acc_;
    int    accN_ = 0;
    // ★ Frames leave every `winPerFrame_` windows, and each window advances by `hop_` samples.
    //   COUNTING WINDOWS, not samples: a sample-count gate has to be compared against a stride that
    //   integer division cannot express exactly, and the gate then waits one whole extra hop.
    long long emitStride_ = 1;      // decimated samples per frame — the TARGET, used to derive both
    int  hop_ = 1;                  // samples the window slides between transforms
    int  winPerFrame_ = 1;          // windows averaged into each emitted frame
    int  winCount_ = 0;             // windows since the last frame left

    // Direct
    NCO nco_;
    std::vector<std::unique_ptr<FirDecimator>> decs_;
    std::vector<cf32> mixBuf_, aBuf_, bBuf_;

    // Shared
    LogFn logCb_;
    std::unique_ptr<Channelizer> chan_;
    int chanBins_ = 0, centreBin_ = 0;
    std::vector<cf32> chanOut_;
    Channelizer::ExtractCtx ectx_;   ///< ★★★ beta98 the Shared view's own scratch, CAUSAL (see ExtractCtx::causal)
    bool sharedResid_ = false;       ///< ★★★ beta98 the view centre is off the bank's bin grid: nco_ mixes the residual out
};

// ── Rational resampler (real/mono) ───────────────────────────────────────--
// Polyphase up-by-L / down-by-M resampler giving an output rate of exactly
// inRate*L/M, with L/M = outRate/inRate reduced. Used to land demod audio on an
// exact 48 kHz so playback pitch is correct regardless of channel rate.
class RationalResampler {
public:
    /** ★ Integer rates. Beyond kMaxL branches the RATIO is approximated (parts per million) — kept
     *  for the raw-IQ tap, whose caller already rounds its rate to an integer. Audio uses ExactRate. */
    RationalResampler(int inRate, int outRate);
    /** ★★★ AN EXACT LONG-TERM RATE FROM A NON-INTEGER INPUT RATE (2026-10-07).
     *  The demod chain's audio rate is `sampleRate / decimation` — 3 MS/s / 296 = 10135.135… Hz on
     *  the Lenovo RSP1A in LSB. Rounding that to 10135 and then capping L at 256 picked 251/53, an
     *  output rate 31.9 ppm SLOW; the audio fed every listener ~1.5 ms a minute short, and the
     *  client's playout buffer ran dry and stepped. Measured −31.7 ppm on the live radio against
     *  this prediction of −31.87. "Parts per million is inaudible" was true of the PITCH and false
     *  of the STREAM: a buffer that never refills is not inaudible.
     *  ★★ Here the input rate is recovered as an exact fraction (a continued fraction of the
     *     double, so 3e6/296 comes back as 375000/37), the step between outputs is carried in exact
     *     integer arithmetic, and only the FILTER PHASE is quantised to at most kMaxL branches
     *     (nearest of 512, ≤ 1/1024 of an input sample) when the exact L is larger. The rate can
     *     no longer drift; the cost of a coprime ratio is a sub-sample timing quantisation (better
     *     than −55 dB at the top of a 3 kHz passband from a 10 kHz channel), never a lost sample.
     *  ★ When the exact L fits in kMaxL the result is bit-identical to an integer-rate resampler
     *    of that L/M: same table, same branches. */
    struct ExactRate {};
    RationalResampler(double inRateHz, int outRate, ExactRate);
    /** ★★ V12 RAW IQ OUT (IQOUT-WIDE): ExactRate with a filter DESIGNED FOR A BAND rather than the audio default —
     *  passband flat to `passHz`, Blackman stopband (≥ 70 dB) from `stopHz`, both in Hz. The default design puts the
     *  -6 dB point at 0.45 of the lower rate with a 0.2-wide transition (flat only to ~0.35) and a Hamming stopband
     *  (~53 dB) — right for audio, wrong for an IQ recorder that promises ±0.45 of its rate flat. */
    RationalResampler(double inRateHz, int outRate, ExactRate, double passHz, double stopHz);
    int process(const float* in, int n, float* out);   // returns #outputs
    int maxOut(int n) const { return (int)((double)n * (double)L_ / (double)M_) + 3; }
    /** The exact ratio out/in = L/M (reduced). May exceed the branch count — see branches(). */
    long long L() const { return L_; }
    long long M() const { return M_; }
    /** Polyphase branches actually built: == L() when the ratio is exact in the table. */
    int branches() const { return Lt_; }
    /** Taps per output (one polyphase branch). */
    int phaseLen() const { return phaseLen_; }
    void reset();
    static constexpr int kMaxL = 256;          ///< integer-rate constructor: ratio approximated beyond
    static constexpr int kMaxBranches = 512;   ///< ExactRate: filter phase quantised beyond
private:
    void build_();                             // design the table for Lt_ branches at ratio L_/M_
    void initExact_(double inRateHz, int outRate);
    double inHz_ = 0.0, passHz_ = 0.0, stopHz_ = 0.0;   // ★ the band design (stopHz_ 0 = the default design)
    long long L_ = 1, M_ = 1;
    int Lt_ = 1, phaseLen_ = 1;
    long long inCount_ = 0, outCount_ = 0;
    long long outBase_ = 0;   // newest input index the next output uses (carried, not divided)
    // ★ The output's EXACT phase between inputs is ph/L_ (ph in [0, L_)); the branch used is
    //   round(ph·Lt_/L_), carried as quotient bq_ and remainder br_ so no output divides (see the
    //   32-bit ARM note in process()). bq_ == Lt_ means "branch 0 of the next input".
    long long ph_ = 0, bq_ = 0, br_ = 0;
    long long qStep_ = 0, rStep_ = 0;          // M_ = qStep_·L_ + rStep_
    long long sQ_ = 0, sR_ = 0;                // rStep_·Lt_ = sQ_·L_ + sR_
    // Polyphase branches stored CONTIGUOUSLY and reversed (rBranch_[b*phaseLen+m]),
    // so each output is a forward NEON dot over a contiguous window of buf_ =
    // [phaseLen history][block]. (Was a strided prototype + circular history.)
    std::vector<float> rBranch_; // L_ branches x phaseLen_ taps, reversed
    std::vector<float> buf_;     // [phaseLen_ history][block]
};

// ── Raw IQ out: its own wide tap (IQOUT-WIDE, V12) ─────────────────────────────────────────────────────────────────
/* ★★★ RAW IQ OUT IS THE REAL IQ, NOT THE LISTENER'S CHANNEL (2026-11-24, docs/v12/IQOUT-WIDE.md).
 *  Up to beta92 the stream was the listener's demodulator channel AFTER its channel filter, resampled up: a 250 kHz request
 *  delivered ±3 kHz of USB (or ±7 kHz of NFM) inside 250 kHz of nothing, and raising the channel rate to feed it ran the
 *  whole audio chain at 250 kHz+ — one Pi 500 core at 99.5 %, 29–44 % of the samples lost. Now the stream has a tap of its
 *  own, in two halves:
 *   • IqOutDecimator — on the thread that owns the samples (the DSP thread / a listener's thread): from the dial-at-DC
 *     baseband straight down to an INTEGER decimation Fd = fs/D in [R, 2R), through cheap anti-alias stages (half-bands
 *     for the twos, short Blackman FIRs for the rest) that each only have to keep ±0.45 R clean of anything folding in.
 *   • IqOutResampler — on the stream's own writer thread (vibe-iqout, network rung): Fd → the consumer's exact R with a
 *     polyphase filter flat to ±0.45 R and ≥ 70 dB down from ±0.55 R (Blackman). The sharp filter lives HERE, off the DSP
 *     thread. When Fd == R it is not needed (the decimator's last stage already stops from 0.55 R) and is skipped.
 *  The listener's channel is never touched: their chain, rate and output are bit-identical with IQ out on or off. */
class IqOutDecimator {
public:
    /** Plan the stages for `inRateHz` → ≥ `outRate`. Cheap; call again only when either changes (state is reset). */
    void configure(double inRateHz, int outRate);
    bool configured() const { return inHz_ > 0.0; }
    double inRate() const { return inHz_; }
    int requested() const { return want_; }
    /** The rate process() delivers: inRate / decim() — an integer decimation, so exact. */
    double outRate() const { return D_ > 0 ? inHz_ / D_ : 0.0; }
    int decim() const { return D_; }
    /** Optional shift ahead of the stages, Hz: a signal at +hz lands on DC (NCO::mix). For a per-listener slice, whose
     *  centre is a whole FFT bin from the dial. 0 = none (no pass over the samples at all). */
    void setShiftHz(double hz);
    int maxOut(int n) const { return n / std::max(1, D_) + 2 * (int)st_.size() + 2; }
    /** `in` is not modified. Returns the outputs written to `out` (≥ maxOut(n) room). */
    int process(const cf32* in, int n, cf32* out);
    void reset();
    /** Complex MACs per second the stages cost (the planner's figure) — for the log and the tests. */
    double macsPerSec() const { return cost_; }
    /** e.g. "/4(hb 6) /3(fir 23)" — the stages, for the log and the tests. */
    std::string plan() const;
private:
    struct Stage { int D = 1; std::unique_ptr<HalfbandDecimator> hb; std::unique_ptr<FirDecimator> fir; int taps = 0; };
    std::vector<Stage> st_;
    double inHz_ = 0.0, cost_ = 0.0, shiftHz_ = 0.0;
    int want_ = 0, D_ = 1;
    NCO nco_;
    std::vector<cf32> mix_, a_, b_;
};
class IqOutResampler {
public:
    /** Fd → R with IqOutDecimator's contract (flat ±0.45 R, stop from ±0.55 R). Rebuilds only when either changes. */
    void configure(double inRateHz, int outRate);
    /** De-interleaves and resamples: `oi`/`oq` are resized and hold the outputs; returns their count. */
    int process(const cf32* in, int n, std::vector<float>& oi, std::vector<float>& oq);
    bool passThrough() const { return same_; }
    /** Real taps per output per rail (0 = passing through) — for the log and the tests. */
    int tapsPerOutput() const { return taps_; }
private:
    double inHz_ = 0.0; int out_ = 0; bool same_ = true; int taps_ = 0;
    std::unique_ptr<RationalResampler> ri_, rq_;
    std::vector<float> fi_, fq_;
};

// ── IQ cleaner: DC block + I/Q imbalance + rotation, one SIMD pass ─────────────
/** ★ See iqclean.cpp. Applied to the RAW capture on every radio (DC and the I/Q image), and to
 *  the full-rate raw IQ stream with `setRotation(+hwOffset)` so a consumer's centre is clean and
 *  exact. Correction happens BEFORE rotation, at the true DC. Fail-safe: a wild estimate applies
 *  nothing. Coefficients are one block behind the statistics. */
class IqCleaner {
public:
    void configure(double rate, double dcTauSec = 1.0, double imbTauSec = 2.0);
    void reset();
    void setDc(bool on)        { dcOn_ = on; }
    void setImbalance(bool on) { imbOn_ = on; }
    /** Positive = the stream moves UP in frequency (a signal at −hz lands on 0). 0 = off. */
    void setRotation(double hz);
    void process(cf32* z, int n);          // in place
    float dcI() const { return dcI_; }
    float dcQ() const { return dcQ_; }
    /** Applied correction q' = A·q + B·i — A ≈ 1/α, B ≈ −φ; both 1/0 when nothing is applied. */
    float coefA() const { return A_; }
    float coefB() const { return B_; }
private:
    double rate_ = 0.0, dcTau_ = 1.0, imbTau_ = 2.0;
    bool dcOn_ = true, imbOn_ = true;
    float dcI_ = 0.0f, dcQ_ = 0.0f; bool dcSeeded_ = false;
    double sII_ = 0.0, sQQ_ = 0.0, sIQ_ = 0.0; bool imbSeeded_ = false;
    double imbWarmSec_ = 0.0;               // seconds of statistics so far — nothing applied before 1 s
    float A_ = 1.0f, B_ = 0.0f;
    float Aprev_ = 1.0f, Bprev_ = 0.0f;     // last block's coefficients — the ramp's start
    float dcPrevI_ = 0.0f, dcPrevQ_ = 0.0f; bool dcPrevSeeded_ = false;
    double rotHz_ = 0.0, phase_ = 0.0;
};

// ── Wide-stream impulse blanker (owner-level, capture rate) ────────────────────
/** ★ The classic hold blanker on the RAW capture, vectorised in two passes — see iqclean.cpp.
 *  Distinct from NoiseBlanker, which is per listener on their own WFM channel. This one is the
 *  owner's, for HF (sferics, power-line hash), and blanks BEFORE the FFT so every listener and
 *  the waterfall benefit. `k` is the amplitude threshold over the running reference; a run longer
 *  than maxRunSec is let through — that is a signal, not a click. */
class ImpulseBlanker {
public:
    void configure(double rate, double tauSec = 0.020, float k = 4.0f, double maxRunSec = 20e-6);
    void reset();
    void process(cf32* z, int n);          // in place
    /** Fraction of samples blanked since the last call (0..1). */
    float rate();
private:
    void blankOne(cf32* z, int i, bool hit);
    double rate_ = 0.0, tau_ = 0.020;
    float k2_ = 16.0f, avgP_ = 0.0f; bool seeded_ = false;
    int maxRun_ = 8, run_ = 0;
    // ★ Stood down after a run longer than maxRun_, and re-armed only by a sample genuinely
    //   below the threshold. Without this the escape sample reset run_ and the blanker held
    //   8 samples in every 9 for ever — see blankOne() in iqclean.cpp.
    bool armed_ = true;
    cf32 last_{0.0f, 0.0f};
    long long blanked_ = 0, seen_ = 0;
    std::vector<float> p_;
};

// ── AM demodulator ───────────────────────────────────────────────────────--
// Envelope detector: audio = |z| with the carrier DC removed (one-pole DC
// blocker), then a fixed gain. Input is the DDC'd baseband channel; output is
// mono float audio at the channel rate. Streaming.
class AmDemod {
public:
    AmDemod() = default;
    void process(const cf32* in, float* out, int n);
    void reset() { dc_ = 0.0f; }
private:
    float dc_ = 0.0f;                  // DC-blocker state (running carrier level)
    static constexpr float kPole = 0.9995f;  // DC-blocker pole (~carrier removal)
    static constexpr float kGain = 2.0f;
};

// ── FM demodulator (NFM/quadrature discriminator) ────────────────────────--
// out[n] = gain * arg(z[n] * conj(z[n-1])): the instantaneous frequency, which
// is the FM audio. Used for narrowband FM; wideband FM (stereo/RDS) is a later
// phase built on the same discriminator.
class FmDemod {
public:
    explicit FmDemod(float gain = 1.0f) : gain_(gain) {}
    void setGain(float g) { gain_ = g; }
    void process(const cf32* in, float* out, int n);
    void reset() { prev_ = cf32(1.0f, 0.0f); }
private:
    cf32 prev_ = cf32(1.0f, 0.0f);
    float gain_;
};

// ── FM discriminator DC blocker ──────────────────────────────────────────--
// ★★★ THE OFF-TUNE MUTE (Stuart, 2026-08-02: "100 kHz off mutes"). An FM
// discriminator's DC output IS the tuning error — it is the very quantity a
// receiver's centre-tune meter displays. FmDemod is scaled so 75 kHz of deviation
// reaches full scale, which puts a CONSTANT offset of (error / 75 kHz) underneath
// the programme. The int16 conversion clamps, the waveform pins flat against the
// limit, and a rail is INAUDIBLE: you do not hear distortion, you hear silence.
//
// ★ MONO IS TWICE AS BAD AS STEREO, which is worth knowing before reading the
// numbers: stereoMatrixBlend() applies the 0.5 matrix gain, so a stereo listener
// sees error/150 kHz and a mono one the full error/75 kHz. 100 kHz off centre is
// therefore 0.67 in stereo — which programme peaks (+/-0.5 at full deviation)
// then push to 1.17, clipping hard — and a hopeless 1.33 in mono, past the rail
// before any audio is added at all. Measured on a full-strength station: 50 kHz
// off played with a little hiss, 100 kHz off was dead silent (Stuart).
//
// ★ Weak signals mute at SMALLER offsets, which is what made this look like a
// weak-signal bug for so long: a carrier that has lost capture slews across the
// full +/-pi, so its peaks rail once DC has eaten most of the headroom, and it
// comes and goes as the signal fades. Weakness was never the cause; it only
// lowers the offset that triggers it.
//
// Removing DC costs nothing real: FM programme audio starts around 30 Hz, the
// pilot is at 19 kHz and RDS at 57 kHz, so nothing we want lives at DC. The
// corner is set very low (~1 Hz) so bass is untouched — the price is that it
// GLIDES to a new offset over a second or so rather than stepping, which is the
// right trade: a fast blocker would thin the audio to fix a rare case.
//
// ★★ Do NOT "fix" this by clamping harder or by scaling the audio down. Both
// preserve the fault — the wanted audio is still riding on an offset that has
// consumed the dynamic range. The offset has to go.
class DcBlocker {
public:
    void configure(double rate, double cornerHz = 1.0) {
        r_ = (float)std::max(0.0, 1.0 - 2.0 * M_PI * cornerHz / std::max(1.0, rate));
        reset();
    }
    void process(float* x, int n) {
        // ★★★ THIS FILTER IS RECURSIVE, SO A NaN HERE WOULD BE FOREVER — the same trap the
        // stereo PLL documents (stereo.cpp): one non-finite sample from anywhere upstream
        // multiplies through every subsequent one and never leaves, and the audible result is
        // permanent silence that only a restart clears. Checking once per BLOCK (not per sample)
        // keeps it free, and re-seeding costs nothing: a DC blocker re-settles in ~a second.
        for (int i = 0; i < n; ++i) {
            const float in = x[i];
            y_ = in - x1_ + r_ * y_;
            x1_ = in;
            x[i] = y_;
        }
        if (!std::isfinite(y_) || !std::isfinite(x1_)) reset();
    }
    void reset() { x1_ = 0.0f; y_ = 0.0f; }
    /** The removed offset, in units of full-scale deviation — i.e. the tuning error. */
    float offset() const { return x1_ - y_; }
private:
    float r_ = 0.99998f, x1_ = 0.0f, y_ = 0.0f;
};

// ── Adaptive IF filter (what NXP calls PACS) ─────────────────────────────--
/**
 * A narrower IF, applied WITHOUT rebuilding the chain.
 *
 * ★★★ IT CANNOT WORK BY CHANGING bwHz_. That path calls rebuildAudio(), which clears every buffer,
 *     redesigns the filters, resets the AGC and re-locks the pilot — an audible BREAK, plus an RDS
 *     resync, every time the bandwidth moved. A control that adapts must not cost what a retune
 *     costs, so this is an extra filter on the complex baseband that can change its corner
 *     smoothly and be bypassed entirely when it is not wanted.
 *
 * ★★ WHY NARROWING HELPS AT ALL: it admits less noise and less of the neighbour. It is what a DXer
 *    does by hand with a 110 or 84 kHz filter, and what the TEF automates. The cost is distortion
 *    on high deviation peaks, which is why it must be earned rather than applied by default.
 *
 * ★ A cascade of one-poles on the complex signal — gentle, cheap, and phase-benign. The channel
 *   filter ahead of it already provides the sharp selectivity; this only has to take the edges in.
 */
class AdaptiveIf {
public:
    void configure(double rate) { rate_ = rate; fir_.reset(); bw_ = -1.0; rebuilds_ = 0; }
    /** @param fullBwHz total width (both sides). <=0, or wide enough to be pointless, = bypass. */
    void setBandwidth(double fullBwHz) {
        // ★★★ NOTHING TO DO IF NOTHING CHANGED, and this is not a micro-optimisation. The SHADOW
        //     filter is set from the audio path's current state on EVERY evaluation — about
        //     fifteen times a second, forever, with the same value each time — and without this
        //     guard each call designed a fresh windowed-sinc and heap-allocated a new FirDecimator
        //     ON THE DSP THREAD.
        // ★★★ THE ALLOCATION IS THE LESSER HALF. Replacing fir_ DESTROYS ITS HISTORY, so the
        //     shadow measurement was taken, every single time, on a filter that had just been
        //     reset — measuring its own startup transient as if it were the signal. That is what
        //     steers the narrowing decision, so a noisy measurement makes the decision chatter,
        //     and every chatter rebuilds the REAL filter in the audio path and is audible.
        // ★★ The same shape as the zoom-FFT stall (see setZoomBins): a setter that does expensive
        //    work when nothing changed is a glitch generator, and it is invisible in a profile
        //    because no single call is slow.
        // ★ bw_ starts at -1, not 0, so an explicit request for 0 (bypass) is still honoured once.
        if (fullBwHz == bw_) return;
        bw_ = fullBwHz;
        ++rebuilds_;
        if (rate_ <= 0.0 || fullBwHz <= 0.0 || fullBwHz >= rate_ * 0.8) { fir_.reset(); return; }
        // ★★★ A PROPER FIR, NOT AN IIR CASCADE — and the difference is not academic. The first
        //     version used four one-poles, which begin attenuating a decade below their corner and
        //     smear the group delay of a signal that genuinely occupies +/-75 kHz. The shadow
        //     measurement caught it immediately: a CLEAN station measured -31 dB "benefit",
        //     because the filter's own distortion products landed squarely in the 15-19 kHz guard
        //     band the meter reads. A filter that ruins the thing it is meant to clean up is worse
        //     than no filter, and this is exactly what the benefit measurement was built to expose.
        // ★★ Flat across the multiplex, steep outside it. The transition is a quarter of the
        //    passband: wide enough to keep the tap count sane at this rate, narrow enough that the
        //    skirt is doing real work by the time it reaches the neighbour.
        const double cut = (fullBwHz * 0.5) / rate_;
        fir_ = std::make_unique<FirDecimator>(designLowpass(cut, cut * 0.25, /*deepStop=*/false), 1);
    }
    void process(cf32* z, int n) {
        if (!fir_ || n <= 0) return;
        scratch_.resize((size_t)fir_->maxOut(n));
        const int m = fir_->process(z, n, scratch_.data());
        // ★ The FIR is decim-1 so it returns n samples; copy back in place. A short return would
        //   mean a design change, and silently shortening the block would desynchronise everything
        //   downstream — so take the min rather than trusting the count.
        const int k = std::min(n, m);
        for (int i = 0; i < k; ++i) z[i] = scratch_[(size_t)i];
    }
    bool bypassed() const { return !fir_; }
    void reset() { if (fir_) fir_->reset(); }
    /** How many times the filter has actually been designed. The test asserts this stays at one
     *  while the shadow asks for the same bandwidth over and over. */
    unsigned rebuilds() const { return rebuilds_; }
private:
    double rate_ = 0.0, bw_ = -1.0;
    unsigned rebuilds_ = 0;
    std::unique_ptr<FirDecimator> fir_;
    std::vector<cf32> scratch_;
};

// ── Noise blanker (impulse noise) ────────────────────────────────────────--
/**
 * Excise impulse noise — ignition, thermostats, switch-mode supplies, electric fences.
 *
 * ★★★ A DIFFERENT FAULT AGAIN, AND THE FOURTH IN THIS FAMILY. Noise is continuous and cured by
 *     throwing bandwidth away; a neighbour is cured by narrowing; a reflection is cured by
 *     equalising. IMPULSE noise is none of those: it is brief, enormous and wideband, and the cure
 *     is to remove the moments it occupies and leave the rest of the signal alone. Averaging it,
 *     filtering it or equalising it all fail, because between the impulses the signal is perfect.
 *
 * ★★ AN FM CARRIER'S AMPLITUDE IS CONSTANT — the same property CEQ exploits — so an impulse is
 *    trivially visible as a sample far above the running mean. No spectral analysis, no training:
 *    if it is ten times the average envelope, the transmitter did not send it.
 *
 * ★★★ HOLD, DO NOT ZERO. Blanking to zero replaces an impulse with a step, and a step is itself
 *     wideband — it trades a click for a different click, which is the classic way a blanker makes
 *     a receiver sound worse. Holding the last good sample keeps the envelope constant and the
 *     phase continuous, which is what an FM demodulator wants.
 * ★★ AND A LIMIT ON CONSECUTIVE SAMPLES. If the "impulse" lasts, it is not an impulse — it is the
 *    signal, or a fade, or the AGC moving — and blanking it would mute the station. After the
 *    limit the blanker gives up and lets it through, which fails safe rather than silent.
 */
class NoiseBlanker {
public:
    void configure(double rate) {
        rate_ = rate;
        // A slow envelope average: the reference must not follow the impulses it is detecting.
        a_ = (rate > 0.0) ? (float)(1.0 / (rate * 0.020)) : 0.0f;
        reset();
    }
    void reset() { avg_ = 0.0f; run_ = 0; blanked_ = 0; seen_ = 0; last_ = cf32{0.0f, 0.0f}; }
    std::vector<float> mag_;   // scratch for the vectorised magnitudes
    /** @param k how far above the running mean counts as an impulse. */
    void process(cf32* z, int n, float k) {
        if (n <= 0 || a_ <= 0.0f) return;
        // ★ Magnitudes four at a time first (the sqrt was this loop's cost); the hold/average
        //   decision below is inherently serial and stays so (2026-09-16).
        mag_.resize((size_t)n);
        complexMagnitudes(z, mag_.data(), n);
        for (int i = 0; i < n; ++i) {
            const float m = mag_[i];
            if (avg_ <= 0.0f) avg_ = m;                       // first sample: seed, do not blank
            const bool hit = (m > k * avg_) && (run_ < kMaxRun);
            if (hit) {
                z[i] = last_;                                 // hold — see the note above
                ++run_; ++blanked_;
            } else {
                run_ = 0;
                last_ = z[i];
                // ★ The average is updated ONLY on samples we kept. Feeding the impulses back into
                //   it would raise the threshold until the loudest interference defined "normal",
                //   and the blanker would quietly stop blanking exactly when it was needed most.
                avg_ += a_ * (m - avg_);
                if (!std::isfinite(avg_)) avg_ = m;
            }
            ++seen_;
        }
    }
    /** Fraction of samples blanked since the last read, 0..1 — and the reading resets the count so
     *  the panel shows a RATE rather than an ever-growing total. */
    float rate() {
        const float r = (seen_ > 0) ? (float)blanked_ / (float)seen_ : 0.0f;
        blanked_ = 0; seen_ = 0;
        return r;
    }
private:
    static constexpr int kMaxRun = 8;   // consecutive samples; beyond this it is not an impulse
    double rate_ = 0.0;
    float a_ = 0.0f, avg_ = 0.0f;
    int run_ = 0;
    long long blanked_ = 0, seen_ = 0;
    cf32 last_{0.0f, 0.0f};
};

// ── CEQ: a blind channel equaliser for FM ────────────────────────────────--
/**
 * Undo a reflection, rather than merely hide it.
 *
 * ★★★ FM IS A CONSTANT-MODULUS SIGNAL, AND THAT IS THE WHOLE KEY. The transmitter sends a carrier
 *     of constant amplitude; a reflection arriving late adds to it and destroys that constancy.
 *     So the error signal is free: however far the envelope departs from constant is how wrong the
 *     channel is, and no training sequence, pilot or prior knowledge of the programme is needed.
 *     That is the Constant Modulus Algorithm, and FM broadcast is close to its ideal case.
 *
 * ★★ IT CANNOT HELP NOISE, AND WILL HAPPILY AMPLIFY IT. Noise also makes the envelope wander, so a
 *    CMA equaliser fed a weak signal will contort itself trying to "correct" randomness and end up
 *    with a high-gain filter that makes things worse. It must therefore be gated on a GOOD signal
 *    with REAL multipath — which is exactly what the two meters already distinguish. This is the
 *    same lesson as the adaptive IF: the right treatment applied to the wrong fault is a
 *    regression, not a feature.
 *
 * ★ Centre-spike initialisation (one tap = 1, the rest 0) means it starts as a pass-through: at
 *   worst it does nothing, and it can be switched in without a step in the audio.
 */
class CmaEqualiser {
public:
    void configure(int taps = 9) {
        n_ = std::max(3, taps | 1);              // odd, so there is a true centre
        w_.assign((size_t)n_, cf32{0.0f, 0.0f});
        w_[(size_t)(n_ / 2)] = cf32{1.0f, 0.0f}; // pass-through until it learns otherwise
        /* ★★★ THE HISTORY IS STORED TWICE, SO THE TAP LOOPS NEVER TAKE A MODULO (2026-09-18).
         *  This used to be a ring indexed `(pos_ - k + 2n) % n_` INSIDE both per-tap loops — two
         *  integer divides per tap per channel sample. On AArch64 and x86 that is one instruction
         *  and nobody noticed; on a 32-bit ARMv7 build (`-march=armv7-a` assumes no divider) each
         *  one is a call into libgcc. `perf` on a Pi 2, WFM: __divsi3 + __aeabi_idivmod = 24 % of
         *  vibe-demod the moment the CEQ engaged — "clean for a minute, then it stutters", cured
         *  for another minute by anything that rebuilt the chain (Stuart toggling de-emphasis).
         *  ★ Each sample is written at p and p + n with p counting DOWN, so the last n samples are
         *    always hist_[p .. p+n-1], newest first — exactly the old u_k, read in a straight line.
         *    Same arithmetic in the same order: the output is bit-identical (checked against the
         *    old code on a million random samples). */
        hist_.assign((size_t)n_ * 2, cf32{0.0f, 0.0f});
        pos_ = 0;
        p_ = 0.0f; pSeeded_ = false;             // the level is re-learned, never assumed
    }
    void reset() { configure(n_); }
    /** Adapt and filter in place. `mu` is the step size — small, because this runs at the channel
     *  rate and a fast equaliser on a noisy signal is precisely how CMA goes wrong. */
    void process(cf32* z, int n, float mu) {
        if (w_.empty() || n <= 0) return;
        for (int i = 0; i < n; ++i) {
            pos_ = (pos_ == 0) ? n_ - 1 : pos_ - 1;
            hist_[(size_t)pos_] = z[i];
            hist_[(size_t)(pos_ + n_)] = z[i];
            const cf32* hp = hist_.data() + pos_;     // hp[k] = the sample k steps ago
            // y = w . history (most recent first)
            cf32 y{0.0f, 0.0f};
            for (int k = 0; k < n_; ++k) {
                const cf32& u = hp[k];
                y = cf32{ y.real() + w_[(size_t)k].real() * u.real() - w_[(size_t)k].imag() * u.imag(),
                          y.imag() + w_[(size_t)k].real() * u.imag() + w_[(size_t)k].imag() * u.real() };
            }
            // ★★★ THE DISPERSION CONSTANT IS THE MEASURED INPUT POWER, NOT 1.
            //     It used to read `e = p - 1.0f`, with a comment saying that for a
            //     constant-envelope carrier the dispersion constant IS the modulus so there is
            //     nothing to estimate. True — and the modulus is NOT 1. Samples reach here
            //     scaled so that ADC full scale is 1.0, and the AGC parks a station near
            //     -26 dBFS, so the real modulus is about 0.05. Driving |y| to 1 asked the taps
            //     for 20x of GAIN, which is not equalisation at all.
            // ★★★ AND THE STEP MUST BE NORMALISED BY IT. The update is proportional to
            //     e * y * conj(u), which scales as the FOURTH power of amplitude — so a step
            //     size tuned at one level is wrong by orders of magnitude at another. Dividing
            //     by p_^2 makes convergence amplitude-invariant, which is what mu = 2e-4 always
            //     assumed it was.
            // ★★★ MEASURED, 2-ray echo of 0.45 at 3 samples, envelope ripple in = 0.293:
            //         amplitude   before this fix   after
            //           1.000         0.016         0.017
            //           0.250         0.041         0.017
            //           0.050         0.854         0.017     <- THREE TIMES WORSE THAN NOTHING
            //           0.015         0.428         0.017     <- worse than nothing
            //     So on an RTL running near full scale it worked, and on an RSP at -26 dBFS it
            //     AMPLIFIED the very distortion it exists to remove. "The CEQ we built and
            //     tested on RTL-SDR's is damaging here" (Stuart, 2026-09-12) — this is the
            //     mechanism, and it is the same fault shape as the noise blanker's k = 4.0:
            //     a constant that was only ever true on the radio it was tuned on.
            // ★★ IT ALSO STOPS BEING AN AGC. Targeting the input level means the output leaves
            //    at the level it arrived, so the taps sit at pass-through (energy ~1) and the
            //    runaway guard below is meaningful again rather than a level detector.
            const float pin = z[i].real() * z[i].real() + z[i].imag() * z[i].imag();
            if (!pSeeded_) { p_ = pin; pSeeded_ = true; }
            p_ += 1.0e-4f * (pin - p_);
            const float p = y.real() * y.real() + y.imag() * y.imag();
            /* ★★★ THE RUNAWAY GUARD HAS TO BE PER SAMPLE, NOT PER BLOCK (2026-10-30). The block guard
             *     below runs after the whole block has been written — and a CMA that diverges does it
             *     exponentially, inside one block: on the Lenovo RSP1A's 6 MS/s capture of 96.1 the
             *     output went from a sane level to Inf to NaN 1081 samples into a 2730-sample block
             *     (p_ 7e-6, i.e. the station at -51 dBFS). The NaN went on into the discriminator and
             *     killed the pilot PLL for good (see StereoPLL's guard). So: an output more than 40 dB
             *     above the running input power — far past anything taps of energy ≤ 16 can make
             *     (≤ 16 × 9 = 22 dB) — or a non-finite one, is a diverged equaliser. Back to
             *     pass-through on the spot, THIS sample passed through unchanged (the history is kept,
             *     so there is no hole), and the level estimate kept: it is the input's, still true.
             *  ★ One compare per sample, on a path that only runs while the CEQ is engaged. */
            if (!(p <= 1.0e4f * p_ + 1.0e-20f)) {
                w_.assign((size_t)n_, cf32{0.0f, 0.0f});
                w_[(size_t)(n_ / 2)] = cf32{1.0f, 0.0f};
                z[i] = hp[n_ / 2];
                ++runaways_;
                continue;
            }
            const float e = p - p_;
            const float g = mu * e / (p_ * p_ + 1.0e-20f);
            for (int k = 0; k < n_; ++k) {
                const cf32& u = hp[k];
                // w -= mu * e * y * conj(u)
                const cf32 yu{ y.real() * u.real() + y.imag() * u.imag(),
                               y.imag() * u.real() - y.real() * u.imag() };
                w_[(size_t)k] = cf32{ w_[(size_t)k].real() - g * yu.real(),
                                      w_[(size_t)k].imag() - g * yu.imag() };
            }
            z[i] = y;
        }
        // ★★★ RUNAWAY GUARD. CMA is an unconstrained gradient descent: on a signal it cannot fix
        //     it will keep growing the taps, and a diverged equaliser is far worse than none —
        //     loud, distorted, and self-sustaining because its own output feeds the next update.
        float energy = 0.0f;
        for (const auto& c : w_) energy += c.real() * c.real() + c.imag() * c.imag();
        if (!std::isfinite(energy) || energy > 16.0f) reset();
    }
    /** How far from pass-through the equaliser has moved — 0 means it is doing nothing. */
    float effort() const {
        float e = 0.0f;
        for (int k = 0; k < n_; ++k) {
            const float re = w_[(size_t)k].real() - (k == n_ / 2 ? 1.0f : 0.0f);
            const float im = w_[(size_t)k].imag();
            e += re * re + im * im;
        }
        return std::sqrt(e);
    }
    /** How many times the per-sample guard has put the taps back to pass-through (a diverged equaliser). */
    long runaways() const { return runaways_; }
private:
    int n_ = 9, pos_ = 0;
    long runaways_ = 0;
    float p_ = 0.0f;                 // running input power — the dispersion constant
    bool  pSeeded_ = false;
    std::vector<cf32> w_, hist_;
};

// ── Multipath meter (the detector an "IMS" needs) ────────────────────────--
/**
 * How much of what is wrong with this signal is MULTIPATH, as distinct from noise.
 *
 * ★★★ WHY A SEPARATE METER AT ALL — THEY WANT OPPOSITE RESPONSES. Noise is cured by throwing
 *     bandwidth away: blend the stereo, cut the top, narrow the IF. Multipath is a DISTORTION, and
 *     narrowing the IF can make it worse rather than better while also dulling a signal that may be
 *     perfectly strong. A receiver that cannot tell them apart must treat every bad signal as a
 *     weak one, which is exactly the compromise that makes ordinary SDRs sound worse than a TEF.
 *
 * ★★★ ON A FIXED AERIAL THE MULTIPATH IS STATIC, SO THERE IS NO FLUTTER TO LOOK FOR. Car radios
 *     detect the picket-fencing of a moving antenna; a rooftop aerial sees a reflection that does
 *     not move. What it does instead is make the channel FREQUENCY-SELECTIVE — a notch at some
 *     offset — and FM's instantaneous frequency sweeps +/-75 kHz straight through that notch many
 *     times a second. The notch is therefore converted into AMPLITUDE modulation of the received
 *     envelope, at MODULATION rates, correlated with the programme. That is why static multipath
 *     sounds like distortion rather than fading, and it is what makes it measurable here.
 *
 * ★★ AN FM CARRIER HAS CONSTANT AMPLITUDE. That is the whole basis of this: whatever amplitude
 *    variation arrives did not come from the transmitter. It came from the channel.
 *
 * ★★ NOISE ALSO SHAKES THE ENVELOPE, which is the trap. The discrimination is bandwidth: additive
 *    noise spreads its envelope disturbance across the WHOLE channel (hundreds of kHz), while
 *    multipath AM is concentrated down at audio rates. Measuring the envelope's wobble only in a
 *    low band therefore keeps most of the multipath and rejects most of the noise. The test proves
 *    this rather than assuming it — a noise-only signal must NOT read as multipath.
 *
 * ★ Scale-invariant by construction: the wobble is divided by the mean power, so gain, AGC drift
 *   and signal strength all cancel. A strong multipath signal and a weak one read the same.
 */
class MultipathMeter {
public:
    /** @param windowSec 0 = one reading per CALL (the original behaviour, and MpxMeasure's); > 0 = one reading per
     *   fixed WINDOW of that many seconds of samples, however the samples arrive — see process(). */
    void configure(double rate, double windowSec = 0.0) {
        rate_ = rate;
        win_ = (windowSec > 0.0 && rate > 0.0) ? std::max(1L, std::lround(rate * windowSec)) : 0L;
        // ★ b101 (window mode): no reading until the 30 ms mean has settled — see warmLeft_
        warmN_ = win_ > 0 ? std::lround(rate * 0.1) : 0L;
        ready_ = (rate > 100000.0);       // needs a real channel rate to mean anything
        if (!ready_) { reset(); return; }
        // ★ The mean must be slow enough to be a DC reference and not follow the very wobble we
        //   are trying to measure — a few tens of ms, i.e. well below audio rates.
        aMean_ = (float)(1.0 / (rate * 0.030));
        // ★★★ AND THE WOBBLE IS KEPT BELOW 5 kHz — THIS IS THE DISCRIMINATION. Multipath AM is
        //     driven by the modulation, so it sits at audio rates; additive noise spreads its
        //     envelope disturbance across the WHOLE 250 kHz channel. Listening in a narrow low
        //     band therefore keeps nearly all the multipath and throws away most of the noise.
        //     Measured (test-multipath-meter): at 20 kHz a noise-only signal read 0.134 against a
        //     -6 dB reflection's 0.231 — a margin of only 1.7x; at 5 kHz it reads 0.074 against
        //     0.216, i.e. 2.9x, with the reflection barely affected.
        // ★★ NOT NARROWED FURTHER ON PURPOSE. The test signal is a single 1 kHz tone, and real
        //    programme material spreads its modulation — and therefore its multipath AM — much
        //    wider. Squeezing this band until the synthetic numbers look their best would be
        //    tuning to the test rather than to the air, which is the exact trap that let the MSF
        //    and WWV decoders ship agreeing with their own bugs.
        const double dt = 1.0 / rate, rc = 1.0 / (2.0 * M_PI * 5000.0);
        aLp_ = (float)(dt / (rc + dt));
        reset();
    }
    /** Feed channelised complex samples. Read-only. */
    /** ★ `measure` false = run the envelope filters (so their state stays current) but leave the
     *  published depth alone — MpxMeasure's hold after a hole in the input. Default: as ever. */
    /* ★★★ b101 (12-01) ONE READING PER WINDOW OF TIME, NOT PER CALL — THE RSP's STRONG-STATION STEREO/RDS FAULT.
     *  The depth is an RMS over the samples it was given, then smoothed with a FAST ATTACK and a SLOW RELEASE. Per call,
     *  that made the reading depend on the RADIO: an RTL hands the pipeline 32 ms a call (rtlBufLenForRate), an SDRplay
     *  RSP one USB packet — 336-1344 samples, 0.04-0.4 ms, a few dozen CHANNEL samples. An RMS of a few dozen samples of a
     *  5 kHz-wide wobble is one or two independent values, i.e. noise; and an asymmetric smoother fed noise is a PEAK
     *  DETECTOR. So the same Heart 96.6 read as "multipath" on the Lenovo's RSP1A and not on the Pi's V4: CEQ engaged and
     *  flapped (each flip a ceq_.reset() — the pilot sagging to 5.5 kHz, 74-87 % RDS scatter, RDS errors) and IMS took
     *  the L-R corner down to ~13 kHz, on a clean 60 dB carrier (Stuart, weeks; replayed with iq_replay
     *  VIBE_REPLAY_BLK=1344). The channel IQ is bit-identical at every packet size — the DDC was never the fault.
     *  ★ With a window the reading is the same whatever the packet size: a window that closes mid-call publishes there,
     *    a window spanning many calls publishes when it fills. The pipeline uses an RTL's 32 ms call (kMeterWindowSec,
     *    pipeline.cpp) — the only size these readings were ever proven clean at on air — so an RTL is unchanged.
     *  ★ `measure` false anywhere in a window discards that window's reading (its filters still run). */
    void process(const cf32* z, int n, bool measure = true) {
        if (!ready_ || n <= 0) return;
        if (win_ <= 0) {                      // ★ per call, as ever
            double acc = 0.0, meanAcc = 0.0;
            run_(z, n, acc, meanAcc);
            if (!std::isfinite(mean_) || !std::isfinite(lp_)) { reset(); return; }
            if (!measure) return;
            publish_(acc, meanAcc, n);
            return;
        }
        if (!measure) wTaint_ = true;
        while (n > 0) {
            const int m = (int)std::min<long>((long)n, win_ - wN_);
            run_(z, m, wAcc_, wMean_);
            if (!std::isfinite(mean_) || !std::isfinite(lp_)) { reset(); return; }
            z += m; n -= m; wN_ += m;
            if (wN_ >= win_) {
                if (warmLeft_ > 0) { warmLeft_ -= wN_; wTaint_ = true; }
                if (!wTaint_) publish_(wAcc_, wMean_, (int)wN_);
                wAcc_ = wMean_ = 0.0; wN_ = 0; wTaint_ = !measure;
            }
        }
    }
    /** 0 = constant envelope (no multipath), rising with the depth of the reflection. */
    float depth() const { return depth_; }
    /** False when the last block produced a figure that cannot be physical — see process(). */
    bool  plausible() const { return valid_; }
    bool  ready() const { return ready_; }
    void reset() { mean_ = 0.0f; lp_ = 0.0f; depth_ = 0.0f; valid_ = true; wAcc_ = wMean_ = 0.0; wN_ = 0; wTaint_ = false;
                   warmLeft_ = warmN_; }
private:
    void run_(const cf32* z, int n, double& acc, double& meanAcc) {
        for (int i = 0; i < n; ++i) {
            const float p = z[i].real() * z[i].real() + z[i].imag() * z[i].imag();
            mean_ += aMean_ * (p - mean_);
            lp_   += aLp_   * ((p - mean_) - lp_);     // the audio-rate part of the wobble
            acc     += (double)lp_ * lp_;
            meanAcc += (double)mean_;
        }
    }
    void publish_(double acc, double meanAcc, int n) {
        const double m = meanAcc / (double)n;
        if (!(m > 1e-20)) return;
        // Depth = RMS wobble / mean power. Dimensionless, and 0 for a perfect constant-envelope
        // carrier however loud or quiet it is.
        const float depth = (float)(std::sqrt(acc / (double)n) / m);
        if (!std::isfinite(depth)) return;
        // ★ Slow, and asymmetric the same way the noise meter is: react to a problem appearing,
        //   but do not let a momentary clean patch declare the multipath solved.
        // ★★★ A DEPTH ABOVE 1 IS NOT A MEASUREMENT, IT IS A COLLAPSED DENOMINATOR. This is RMS
        //     wobble over MEAN POWER, so a physical signal sits well under 1 — a -2 dB reflection,
        //     about as bad as multipath gets, reads 0.25. On air it once showed 580.9% "severe",
        //     on a station whose pilot had fallen to 1.0 kHz and whose encoder was unlocked
        //     (Stuart, 2026-08-14, BBC R1 at 98.5): with almost no carrier the mean goes to
        //     nothing and the ratio explodes. Reporting that as multipath is worse than reporting
        //     nothing, because it is a confident number about a signal we cannot measure.
        if (!(depth < 1.0f)) { valid_ = false; return; }
        valid_ = true;
        const float k = (depth > depth_) ? 0.20f : 0.02f;
        depth_ += k * (depth - depth_);
    }
    double rate_ = 0.0;
    bool ready_ = false;
    float aMean_ = 0.0f, aLp_ = 0.0f;
    float mean_ = 0.0f, lp_ = 0.0f, depth_ = 0.0f;
    bool  valid_ = true;
    long   win_ = 0, wN_ = 0;          // ★ b101: the window (0 = per call) and how much of it is filled
    /** ★★ b101 THE WARM-UP. mean_ starts at 0 and takes ~30 ms to reach the carrier's power, and until it has the
     *  "wobble over mean" is the mean arriving, not the channel — a reading of several tenths that the fast attack
     *  takes at once and the slow release holds for a second. With CEQ's dwell now in TIME that was long enough to
     *  engage it on every tune-in (and the release threshold kept it there). 100 ms of samples, then readings. */
    long   warmN_ = 0, warmLeft_ = 0;
    double wAcc_ = 0.0, wMean_ = 0.0;
    bool   wTaint_ = false;
};

// ── MPX guard-band noise meter ───────────────────────────────────────────--
/**
 * How noisy is this signal, measured where nothing is transmitted.
 *
 * ★★★ THE PILOT CANNOT ANSWER THIS. The obvious candidate — pilot amplitude — measures the
 *     SIGNAL, not the noise on it: a hissy S8 station reads "PILOT DEV 6.7 kHz · nominal", the
 *     same as a clean one, because the pilot is transmitted at a fixed injection and the PLL
 *     correlates it out of the noise perfectly well (Stuart, 2026-08-14, 107.4 MHz). Anything
 *     blended on pilot level alone would therefore do nothing on exactly the stations that hiss.
 *
 * ★★★ SO MEASURE THE GAP. The MPX carries audio to 15 kHz and the pilot at 19 kHz, and BETWEEN
 *     them nothing is transmitted at all. Whatever we find in that 1.5 kHz-wide slot is noise, by
 *     construction — no program material, no subcarrier, no assumptions. Referring it to the pilot
 *     gives a ratio that means the same thing on a loud station and a quiet one.
 *
 * ★★ AND FM NOISE IS TRIANGULAR — its power rises with the square of frequency — which is the
 *    whole reason stereo hisses and mono does not: L-R is recovered from a subcarrier at 38 kHz,
 *    up where the noise is worst, while L+R sits at baseband where it is least. A slot at 17 kHz
 *    is close enough to the L-R band to track what is happening up there.
 *
 * ★ It only ever MEASURES. Nothing downstream is filtered by this — it reads a copy.
 */
class MpxNoiseMeter {
public:
    /** A band-pass at 17 kHz, in THREE cascaded sections.
     *
     * ★★★ ONE SECTION IS NOT REMOTELY ENOUGH, AND THE TEST IS WHAT PROVED IT. A single 2-pole
     *     band-pass at Q=6 spans roughly 15.6-18.4 kHz, which puts the 19 kHz PILOT — a
     *     fixed 10% -injection tone, one of the largest things in the MPX — barely outside the
     *     skirt. Leakage from it then dominated the reading, so a PERFECT synthetic signal
     *     measured 6.5 dB and the blend clamped every station to its narrowest setting. The
     *     feature would have shipped as a permanent treble cut on the stereo image.
     * ★★ Selectivity here is about FRACTIONAL offset, not absolute: the pilot is only 12% above
     *    the centre, so no realistic single section will do. Three identical sections triple the
     *    stop-band rejection in dB for three multiply-adds a sample, which is nothing beside the
     *    filters either side of it.
     * ★ Q stays moderate per section. Very high Q would ring on impulses and read a click as
     *   noise; the selectivity is bought with ORDER instead, which does not ring the same way.
     */
    /** @param centreHz what to measure. 17 kHz = the transmitted-silence gap (noise); 19 kHz =
     *   the PILOT itself, which the shadow path needs as its own reference — the running PLL's
     *   lockAmp belongs to the WIDE signal and would not describe a narrowed copy. */
    /** @param windowSec 0 = one reading per CALL (as ever; MpxMeasure); > 0 = one per fixed window of time — the
     *   same packet-size fault, and the same cure, as MultipathMeter::process (b101). */
    void configure(double rate, double centreHz = 17000.0, double windowSec = 0.0) {
        rate_ = rate;
        win_ = (windowSec > 0.0 && rate > 0.0) ? std::max(1L, std::lround(rate * windowSec)) : 0L;
        ready_ = (rate > 44000.0);         // needs room for 17 kHz well inside Nyquist
        if (!ready_) { reset(); return; }
        const double f0 = centreHz, q = 8.0;
        const double w = 2.0 * M_PI * f0 / rate, a = std::sin(w) / (2.0 * q), c = std::cos(w);
        const double b0 = a, b1 = 0.0, b2 = -a, a0 = 1.0 + a, a1 = -2.0 * c, a2 = 1.0 - a;
        b0_ = (float)(b0 / a0); b1_ = (float)(b1 / a0); b2_ = (float)(b2 / a0);
        a1_ = (float)(a1 / a0); a2_ = (float)(a2 / a0);
        reset();
    }
    /** Feed one block of MPX. Read-only: `x` is not modified. */
    /** ★ `measure` false = run the band-pass (state current) but leave level() alone — see
     *  MultipathMeter::process. Default: as ever. */
    void process(const float* x, int n, bool measure = true) {
        if (!ready_ || n <= 0) return;
        if (win_ <= 0) {                      // ★ per call, as ever
            double acc = 0.0;
            if (!run_(x, n, acc)) return;
            if (!measure) return;
            publish_(acc, n);
            return;
        }
        // ★★★ b101: per WINDOW of time — a few dozen samples of a 2 kHz-wide band-pass is noise, and the fast-attack
        //     smoother below turned that noise into a HIGH reading on every small-packet radio (an RSP): the blend's
        //     S/N read low and the L-R corner closed on a clean station. See MultipathMeter::process.
        if (!measure) wTaint_ = true;
        while (n > 0) {
            const int m = (int)std::min<long>((long)n, win_ - wN_);
            if (!run_(x, m, wAcc_)) return;
            x += m; n -= m; wN_ += m;
            if (wN_ >= win_) {
                if (!wTaint_) publish_(wAcc_, (int)wN_);
                wAcc_ = 0.0; wN_ = 0; wTaint_ = !measure;
            }
        }
    }
    float level() const { return level_; }
    bool  ready() const { return ready_; }
    /** ★★★ 12-11 THE WINDOWS' OWN POWERS since the last call (mean square of the band-pass output, summed), and how many —
     *  unsmoothed: level()'s asymmetric smoothing suits the stereo blend, the channel SNR wants its own (pipeline
     *  fmGapStep_). Same thread as process(). */
    /** ★★★ 12-11 the band-pass's POWER gain at `hz` (all five sections) — what a tone there leaks into level(): the 19 kHz
     *  pilot's leak is what caps the panel's MPX S/N near 34 dB, and fmGapStep_ takes it out. */
    double powerGainAt(double hz) const {
        if (!ready_ || !(rate_ > 0.0)) return 0.0;
        const std::complex<double> z1 = std::polar(1.0, -2.0 * M_PI * hz / rate_), z2 = z1 * z1;
        const double h = std::norm((double)b0_ * (1.0 - z2) / (1.0 + (double)a1_ * z1 + (double)a2_ * z2));
        return std::pow(h, (double)kSections);
    }
    int take(double& sumMeanSq) { sumMeanSq = takeSum_; const int k = takeN_; takeSum_ = 0.0; takeN_ = 0; return k; }
    void reset() {
        for (int s = 0; s < kSections; ++s) x1_[s] = x2_[s] = y1_[s] = y2_[s] = 0.0f;
        level_ = 0.0f;
        takeSum_ = 0.0; takeN_ = 0;
        wAcc_ = 0.0; wN_ = 0; wTaint_ = false;
    }
private:
    /** The band-pass over `n` samples, its output power added to `acc`. False = the state went non-finite (reset). */
    bool run_(const float* x, int n, double& acc) {
        /* ★★ b1 = 0 AND b2 = −b0, ALWAYS — the constant-skirt band-pass configure() builds. Written
         *  as the general biquad it spent five multiplies and four adds per section per sample, and
         *  this is FIVE sections at the MPX rate: 7.8 % of the whole server's CPU in the Lenovo's
         *  WFM profile (2026-10-18), the biggest single line in the demod thread. b0·(in − x2) is
         *  three multiplies and three adds, and a shorter dependency chain per section, which is
         *  what an in-order Atom actually waits on. Same filter; the rounding differs in the last
         *  bit, on a level meter. */
        for (int i = 0; i < n; ++i) {
            float v = x[i];
            for (int s = 0; s < kSections; ++s) {
                const float in = v;
                const float y = b0_ * (in - x2_[s]) - a1_ * y1_[s] - a2_ * y2_[s];
                x2_[s] = x1_[s]; x1_[s] = in; y2_[s] = y1_[s]; y1_[s] = y;
                v = y;
            }
            acc += (double)v * v;
        }
        // ★★★ RECURSIVE STATE — the same trap as Deemphasis and DcBlocker. A single non-finite
        //     sample would otherwise poison this filter for ever, and because the blend reads it,
        //     a permanently NaN noise figure would collapse every station to mono with no way back
        //     but a retune.
        for (int s = 0; s < kSections; ++s)
            if (!std::isfinite(y1_[s]) || !std::isfinite(y2_[s])) { reset(); return false; }
        return true;
    }
    void publish_(double acc, int n) {
        const float rms = (float)std::sqrt(acc / (double)n);
        if (!std::isfinite(rms)) return;
        takeSum_ += acc / (double)n; ++takeN_;   // ★ 12-11 the raw window powers, for WFM's channel SNR (take())
        // ★ Slow, and deliberately ASYMMETRIC: rise quickly when noise appears (the hiss is
        //   already audible, so act), fall slowly when it clears (so a momentary lull does not
        //   snap the stereo image wide open and back again — that pumping is more objectionable
        //   than the hiss itself).
        const float k = (rms > level_) ? 0.25f : 0.02f;
        level_ += k * (rms - level_);
    }
    static constexpr int kSections = 5;
    long   win_ = 0, wN_ = 0;          // ★ b101: the window (0 = per call) and how much of it is filled
    double wAcc_ = 0.0;
    bool   wTaint_ = false;
    double rate_ = 0.0;
    bool ready_ = false;
    float b0_ = 0, b1_ = 0, b2_ = 0, a1_ = 0, a2_ = 0;
    float x1_[kSections] = {0}, x2_[kSections] = {0}, y1_[kSections] = {0}, y2_[kSections] = {0};
    float level_ = 0.0f;
    double takeSum_ = 0.0;
    int takeN_ = 0;
};

/** ★★★ 12-11 THE UPPER GAP — 60–72 kHz of the multiplex, above RDS (57 ± 2.4 kHz) and below 76 (Stuart, Pi 500 V4: Horizon
 *  104.7 "fine without NR" read sig.snr 1 dB and the panel's MPX S/N 16 dB — a loud, composite-clipped station: deviation
 *  72 avg / 77 peak, "Stereo · Compressed" — while Diverse 102.8 and 98.8, which DO want NR, read 0 and 4). A processor's
 *  clipper / overshoot products land in 15–19 kHz, where nothing is transmitted, and the gap meter counted them as hiss.
 *  Up here nothing is transmitted either (an SCA at 67 kHz is the one exception, and it can only make this gap read
 *  HIGH — the lower-of-two below then ignores it), and the clipper's products are cut by the stereo coder's MPX low-pass
 *  before RDS goes in. The FM discriminator's noise rises with f², so white RF noise reads ~17 dB higher here than at
 *  17 kHz: f2Cal() is that ratio for the two band-passes, exactly, from their responses.
 *  The SAME band-pass as MpxNoiseMeter (five sections, Q 8), centred kFmGapHiHz; fed in STRETCHES (the pipeline's shadow
 *  receiver's — ¼ of the time), one reading per stretch, the first 1 ms of each a warm-up (the band-pass's state is from
 *  the stretch before). Same thread throughout. */
class MpxUpperGap {
public:
    static constexpr double kHz = 66000.0;
    void configure(double rate, double centreHz = kHz) {
        rate_ = rate; ready_ = rate > 2.0 * (centreHz + 12000.0);
        if (!ready_) return;
        const double q = 8.0, w = 2.0 * M_PI * centreHz / rate, a = std::sin(w) / (2.0 * q), c = std::cos(w);
        b0_ = (float)(a / (1.0 + a)); a1_ = (float)(-2.0 * c / (1.0 + a)); a2_ = (float)((1.0 - a) / (1.0 + a));
        reset();
    }
    bool ready() const { return ready_; }
    void reset() { for (int s = 0; s < kS; ++s) x1_[s] = x2_[s] = y1_[s] = y2_[s] = 0.0f; on_ = false; acc_ = 0; n_ = 0; warm_ = 0; sum_ = 0; k_ = 0; }
    /** A stretch begins: the state is stale, so the first 1 ms only settles the filter. */
    void begin() { if (!ready_) return; on_ = true; acc_ = 0.0; n_ = 0; warm_ = (long)(0.001 * rate_); }
    /** `scale` multiplies the input (a demodulator in other units — the shadow's radians per sample). */
    void feed(const float* x, int n, float scale = 1.0f) {
        if (!ready_ || !on_) return;
        for (int i = 0; i < n; ++i) {
            float v = x[i] * scale;
            for (int s = 0; s < kS; ++s) {
                const float y = b0_ * (v - x2_[s]) - a1_ * y1_[s] - a2_ * y2_[s];
                x2_[s] = x1_[s]; x1_[s] = v; y2_[s] = y1_[s]; y1_[s] = y; v = y;
            }
            if (warm_ > 0) { --warm_; continue; }
            acc_ += (double)v * v; ++n_;
        }
        for (int s = 0; s < kS; ++s) if (!std::isfinite(y1_[s]) || !std::isfinite(y2_[s])) { reset(); return; }
    }
    /** The stretch ends: its mean power becomes one reading (≥ 16 ms of it, else dropped). */
    void end(bool keep = true) {
        if (!ready_ || !on_) return;
        on_ = false;
        if (keep && n_ >= (long)(0.016 * rate_) && acc_ > 0.0 && std::isfinite(acc_)) { sum_ += acc_ / (double)n_; ++k_; }
    }
    bool active() const { return on_; }
    int take(double& sumMeanSq) { sumMeanSq = sum_; const int k = k_; sum_ = 0.0; k_ = 0; return k; }
    double powerGainAt(double hz) const {
        if (!ready_) return 0.0;
        const std::complex<double> z1 = std::polar(1.0, -2.0 * M_PI * hz / rate_), z2 = z1 * z1;
        return std::pow(std::norm((double)b0_ * (1.0 - z2) / (1.0 + (double)a1_ * z1 + (double)a2_ * z2)), (double)kS);
    }
    /** ★ What WHITE RF noise reads here over what it reads through `lo` (both fed the same discriminator at `rate`): the
     *  f²-weighted noise power each band-pass passes — ∫|H(f)|²·f²·sinc²(f/rate) df, the sinc being a phase-difference
     *  discriminator's own response (set `sinc` false for an MPX the sinc was equalised out of — MpxMeasure). */
    /** ★★★ THE TWO NOISES, COMBINED (powers in deviation units, 75 kHz = 1; hi already f²-calibrated; 0 = no upper gap).
     *  NOT simply the lower — measured (test-wfm-chan-snr §10): every impairment that reaches the ear fills BOTH gaps, but
     *  not equally — FM clicks below threshold read up to 8 dB worse at 17 kHz, multipath (a 20–45 % echo) 6–8 dB, a
     *  +26…+35 dB neighbour 200 kHz off 12–14 dB — and taking the lower lifted Flex 96.1 (buried, multipath) 2.5 → 8.5 and
     *  a crunched Diverse 0 → 12. A clipper's products (Horizon 104.7) are 16–24 dB worse at 17 kHz, with the upper gap
     *  itself CLEAN. So the upper gap is TRUSTED ONLY WHEN IT SAYS THE RF IS CLEAN: from kTrustFromDb (14) on its own C/N
     *  scale, fully by kTrustFullDb (20) — where Adaptive NR stops anyway (≥ ~19 dB none) — interpolated in dB between the
     *  two; below it the 15–19 kHz gap stands, so a buried or crunched station keeps its NR. An upper gap NOISIER than the
     *  lower (an SCA, a splatter line) is never used. */
    /** ★ kHiTrimDb: white noise through the real chain reads 1.0–1.7 dB CLEANER in the upper gap than f2Cal predicts
     *  (C/N 9–25 dB, mono and stereo — test-wfm-chan-snr §1); the measured mean comes off, so the two agree on hiss. */
    static constexpr double kCnDb = 36.0, kTrustFromDb = 14.0, kTrustFullDb = 20.0, kHiTrimDb = 1.3;
    static double combine(double lo, double hi) {
        hi *= std::pow(10.0, 0.1 * kHiTrimDb);
        if (!(hi > 0.0) || !(lo > 0.0) || hi >= lo) return lo;
        const double hiCn = -10.0 * std::log10(hi) - kCnDb;
        const double w = std::max(0.0, std::min(1.0, (hiCn - kTrustFromDb) / (kTrustFullDb - kTrustFromDb)));
        return w > 0.0 ? lo * std::pow(hi / lo, w) : lo;
    }
    template <class Lo> double f2Cal(const Lo& lo, bool sinc = true) const {
        if (!ready_ || !lo.ready()) return 1.0;
        double hi = 0.0, lw = 0.0;
        const double df = 25.0;
        for (double f = df; f < 0.5 * rate_; f += df) {
            double w = f * f;
            if (sinc) { const double x = M_PI * f / rate_; const double s = std::sin(x) / x; w *= s * s; }
            hi += powerGainAt(f) * w; lw += lo.powerGainAt(f) * w;
        }
        return lw > 0.0 ? hi / lw : 1.0;
    }
private:
    static constexpr int kS = 5;
    double rate_ = 0.0; bool ready_ = false, on_ = false;
    float b0_ = 0, a1_ = 0, a2_ = 0;
    float x1_[kS] = {0}, x2_[kS] = {0}, y1_[kS] = {0}, y2_[kS] = {0};
    double acc_ = 0.0, sum_ = 0.0; long n_ = 0, warm_ = 0; int k_ = 0;
};

// ── De-emphasis (one-pole, real) ─────────────────────────────────────────--
// FM de-emphasis: y[n] = y[n-1] + a*(x[n]-y[n-1]), a = dt/(tau+dt). 50 us (EU)
// or 75 us (US). Reconstructs the audio's HF balance after FM and helps reject
// the 19 kHz pilot in mono.
class Deemphasis {
public:
    void configure(double tauSec, double rate) {
        const double dt = 1.0 / rate;
        a_ = (tauSec > 0.0) ? (float)(dt / (tauSec + dt)) : 1.0f;
    }
    void process(float* x, int n) {
        for (int i = 0; i < n; ++i) { y_ += a_ * (x[i] - y_); x[i] = y_; }
        // ★★★ RECURSIVE — a NaN here is FOREVER (see DcBlocker / stereo.cpp). This is one of
        // the two states that latched the FM mute: y_ feeds itself every sample, so a single
        // non-finite input silences the channel permanently and only a retune (which calls
        // configure() -> reset()) clears it. One check per block; re-settling is inaudible.
        if (!std::isfinite(y_)) y_ = 0.0f;
    }
    void reset() { y_ = 0.0f; }
private:
    float a_ = 1.0f, y_ = 0.0f;
};

// ── Real FIR (low-pass / optional decimate) ──────────────────────────────--
// Real-input FIR for audio shaping (e.g. the 15 kHz mono low-pass that removes
// the 19 kHz pilot). decim=1 = plain filter. Streaming.
class RealFir {
public:
    RealFir(std::vector<float> taps, int decim = 1);
    int process(const float* in, int n, float* out);  // returns #outputs
    int maxOut(int n) const { return n / decim_ + 1; }
    void reset();
    /** Swap the coefficients, keep the history — see FirDecimator::retune for why that matters
     *  and why a different tap count is refused rather than accommodated. */
    bool retune(const std::vector<float>& taps);
    int taps() const { return K_; }   // ★ diagnostics (RxPipeline::chainShape)
private:
    // Same block-contiguous + NEON scheme as FirDecimator, real samples.
    std::vector<float> rtaps_;   // reversed taps
    std::vector<float> buf_;     // [K-1 history][block][slack] — never shrunk (see ddc.cpp)
    int decim_, phase_, K_;
    // ★ x86 only (empty elsewhere): four phase-shifted tap banks so every load is ALIGNED — see
    //   RealFir::buildBank_ in ddc.cpp.
    std::vector<float> bank_;
    int Lp_ = 0, bankOff_ = 0;
    void buildBank_();
};

/** ★★★ A REAL FIR IN TWO STAGES — a cheap anti-alias decimate-by-2 in front of the deep one.
 *  The 15 kHz audio low-pass with its 6 kHz transition is 275 Blackman taps when designed at a
 *  300 kHz channel rate, and it runs twice (L+R and L−R). On the XCover that was 14 % of the
 *  app's core (simpleperf, 2026-09-14) with the NEON dot product already in place. A 9-tap
 *  Hamming half-band decimator first, then the same deep filter designed at half the rate
 *  (138 taps) and decimating the rest of the way, is ~11.7M MACs/s per filter against 20.6M —
 *  the same shape of win as the channel cascade. Same API as RealFir so call sites do not change.
 *  ★ Only used when the audio decimation is even; otherwise it degrades to one stage. */
class RealFir2 {
public:
    RealFir2(std::unique_ptr<RealFir> pre, std::unique_ptr<RealFir> main)
        : pre_(std::move(pre)), main_(std::move(main)) {}
    int maxOut(int n) const { return main_->maxOut(pre_ ? pre_->maxOut(n) : n); }
    int process(const float* in, int n, float* out) {
        if (!pre_) return main_->process(in, n, out);
        tmp_.resize((size_t)pre_->maxOut(n));
        const int m = pre_->process(in, n, tmp_.data());
        return main_->process(tmp_.data(), m, out);
    }
    void reset() { if (pre_) pre_->reset(); main_->reset(); }
private:
    std::unique_ptr<RealFir> pre_, main_;
    std::vector<float> tmp_;
};

// ── Stereo pilot PLL ─────────────────────────────────────────────────────--
// Locks to the 19 kHz FM stereo pilot in the MPX and generates phase-coherent
// 38 kHz (for L-R coherent detection) and 57 kHz (for RDS) references. Reports
// lock via a smoothed in-phase pilot amplitude.
class StereoPLL {
public:
    /** `loopFrac`: the loop bandwidth as a fraction of the pilot frequency. 0.01 (~190 Hz) is the LISTENER's loop —
     *  quick to acquire, and what stereo decoding has always used. ★ The measurement path (MpxMeasure) asks for a much
     *  narrower one: a wide loop is pulled by programme audio, which biased the RDS-to-pilot phase in proportion to
     *  programme POWER (+1.2° at full mono level, +2.2° at 1.4×; ≈0 with pilot + RDS alone — 2026-10-10). */
    void configure(double pilotHz, double rate, double loopFrac = 0.01);
    /** ★ Change the loop bandwidth WITHOUT disturbing the lock (phase, frequency and lock state kept) — the
     *  measurement path's gear shift: acquire wide, then narrow (MpxMeasure). */
    void setLoopFrac(double loopFrac);
    // Advance one MPX sample; outputs coherent references (any may be null):
    // ref38 (L-R detection), ref57 (RDS carrier), bitClk (RDS 1187.5 Hz data
    // clock = pilot/16, phase in [0,2*pi)).
    void step(float mpx, float* ref38, float* ref57, float* bitClk = nullptr);
    // Block form — what the pipeline actually calls. Advances n MPX samples and
    // writes the coherently-detected L-R (mpx * ref38 * 2), plus the RDS 57 kHz
    // reference and bit clock (both may be null to skip the RDS work entirely).
    // Same maths as step(), just without the per-sample call and null checks.
    // ref57/ref57q are the IN-PHASE and QUADRATURE 57 kHz references. RDS detection
    // needs both: with only the in-phase term, any phase error between our pilot-derived
    // carrier and the station's subcarrier scales the recovered data by cos(theta) — and
    // kills it outright at 90 degrees. All four may be null to skip that work.
    void processBlock(const float* mpx, int n, float* lmr,
                      float* ref57, float* ref57q, float* bitClk, float* lmrQ = nullptr);
    /** ★★★ A KNOWN HOLE IN THE INPUT: the pilot's phase has jumped by whatever the hole cost, and
     *  the loop re-acquires it in a few milliseconds. What does NOT recover quickly is lockAmp_ —
     *  the 110 ms average of mpx x cos that IS the pilot deviation reading and gates stereo and RDS:
     *  it integrates the few mis-phased milliseconds as a dent that takes ~a quarter second to fill
     *  (measured: 6.72 -> 6.64 kHz with one 2 ms hole a second). So for `holdSec` the LOOP runs as
     *  ever and the metric and the two hysteretic states are held where they were. Only processBlock
     *  honours it. */
    void noteGap(double holdSec = 0.04) { lockHold_ = (rate_ > 0.0) ? (long)(holdSec * rate_) : 0; }
private:
    void processBlock_(const float* mpx, int n, float* lmr,
                       float* ref57, float* ref57q, float* bitClk, float* lmrQ);
    double rate_ = 0.0;
    long   lockHold_ = 0;                    // samples left in the hold — see noteGap()
    inline void advance(float mpx);          // one loop iteration (no trig)
public:
    // Hysteretic lock: engages only on a sustained pilot, releases on loss — so
    // static noise (whose smoothed correlation occasionally spikes) can't toggle
    // stereo on/off. lockAmp() is the raw smoothed metric (for blend/diagnostics).
    bool locked() const { return lockState_; }
    // ★★ A SEPARATE, MUCH LOWER BAR FOR RDS — because it is a different question.
    // locked() answers "is the pilot strong enough for stereo AUDIO", where the noisy
    // L-R sideband is added straight into what you hear, so the threshold is deliberately
    // cautious. RDS asks only "is the PLL TRACKING well enough to give a coherent
    // reference", and its differential detector cancels carrier phase algebraically, so
    // it tolerates far more phase noise than a stereo decoder ever could.
    // Gating RDS on the stereo threshold switched it OFF ENTIRELY on any station too weak
    // for clean stereo — not degraded, off — and on a marginal pilot the state flickers,
    // so RDS arrived in bursts with block sync discarded in between. That is why a strong
    // station was instant and everything else struggled (Stuart, on air, 2026-07-26).
    bool trackable() const { return trackState_; }
    float lockAmp() const { return lockAmp_; }
    /** ★★ PILOT DEVIATION IN kHz — the number a broadcast analyser shows, and the one an
     *  FM-DXer already reads fluently. The MPX is scaled so ±1 is ±75 kHz (see the FmDemod
     *  gain in pipeline.cpp), so this is simply the pilot's amplitude in those units.
     *  Spec is 8-10% of 75 kHz, i.e. 6.0-7.5 kHz — and the lock threshold's own comment,
     *  written long before this, notes a real pilot measures ~0.08, which is 6 kHz. The
     *  calibration was already right; we had just never expressed it in the units the
     *  industry uses (2026-07-26, prompted by a Pira reading 6.8 kHz). */
    float pilotDeviationKHz() const { return std::fabs(lockAmp_) * 75.0f; }
    /**
     * Re-time the RDS BIT CLOCK without disturbing the stereo lock.
     *
     * ★★★ AN RDS RESYNC USED TO CALL configure(), WHICH RESETS EVERYTHING — phase, the loop
     *     integrator, lockAmp, lockState. So every resync DESTROYED a perfectly good pilot lock and
     *     forced a full re-acquisition, and the listener heard stereo drop and come back with the
     *     RDS data. Stuart, 2026-08-14: "a load of the RDS data drops and the stereo drops for a
     *     second with it then it all comes back" — and, decisively, "stereo always dropped when
     *     switching between standard and advanced RDS too". Longstanding, and nothing to do with
     *     the weak-signal work it was reported against.
     * ★★ THE BIT CLOCK IS ALL RDS NEEDED. It is derived from the pilot phase as
     *    (cycle*2pi + phase)/16, so re-timing it means restarting the CYCLE COUNTER — not tearing
     *    down the loop that is tracking the pilot perfectly well. The RDS decoder re-acquires its
     *    own symbol timing regardless; it scores competing hypotheses and rdsDemod_.reset() is what
     *    clears those.
     * ★ A resync is asked for on retune and whenever a decoder is attached or detached. Those are
     *   exactly the moments a listener is most likely to be listening to the audio.
     */
    void resyncBitClock() { cycle_ = 0; }
    /** TEST ONLY: push the loop's frequency integrator (and its phase) somewhere, to prove recovery
     *  from it. Never called by the receiver. */
    void debugKick(double offsetHz, double phaseRad) { df_ = w0_ * (offsetHz / 19000.0); phase_ += phaseRad;
        const float c = std::cos((float)phaseRad), s = std::sin((float)phaseRad);
        const float oc = oscC_ * c - oscS_ * s, os = oscS_ * c + oscC_ * s; oscC_ = oc; oscS_ = os; }
    void reset() { phase_ = 0.0; df_ = 0.0; lockAmp_ = 0.0f; cycle_ = 0; lockState_ = false; trackState_ = false;
                   oscC_ = 1.0f; oscS_ = 0.0f; sinceNorm_ = 0; }
private:
    // The oscillator is a RECURSIVE ROTATOR (same trick as Nco/SsbDemod), not a
    // sin/cos pair: it used to call std::sin AND std::cos in double precision on
    // every MPX sample at the channel rate, which was the single most expensive
    // thing in WFM. Now each sample is a complex multiply by exp(j*w0) times a
    // small-angle correction, renormalised periodically to fight float drift.
    double w0_ = 0.0, phase_ = 0.0, df_ = 0.0;   // df_ = VCO deviation from w0_
    double alpha_ = 0.0, beta_ = 0.0;
    float rotC_ = 1.0f, rotS_ = 0.0f;   // exp(j*w0), the nominal per-sample step
    float oscC_ = 1.0f, oscS_ = 0.0f;   // cos(phase_), sin(phase_) — running state
    // The oscillator AT the sample just processed, i.e. before advance() rotated
    // it on. The coherent references must be taken at the phase the MPX sample was
    // observed at; using the post-advance phase lags the 38 kHz subcarrier by a
    // whole channel sample (~43 degrees at 320 kHz) and wrecks stereo separation.
    float outC_ = 1.0f, outS_ = 0.0f;
    int   sinceNorm_ = 0;
    int cycle_ = 0;            // pilot-cycle counter within a bit (0..15)
    float lockAmp_ = 0.0f;
    /** ★★★ A RELEASE HOLD-OFF: how many samples the metric has been UNDER the release level.
     *  Stereo only drops once it has stayed there — a brief dip on a fade is not a lost pilot, and
     *  dropping on one is audible as a stutter between stereo and mono. It CANNOT cause
     *  stereo-on-static, because engaging still needs the full threshold and the full averaging;
     *  this only ever makes UNLOCKING slower, and something that never locked cannot be held. */
    int   belowRelease_ = 0;
    int   releaseHold_ = 0;      // samples ~= 1 s, set in configure()
    float lockSmooth_ = 0.0005f;     // lock-metric 1-pole coeff (set by rate ~50ms)
    bool  lockState_ = false;        // hysteretic lock state (stereo audio)
    bool  trackState_ = false;       // hysteretic PLL-is-tracking state (RDS)
    // ★★★ LOWERED FOR UNDER-INJECTED PILOTS — AND PAID FOR WITH LONGER AVERAGING, NOT WITH RISK.
    //     lockAmp is deviation/75 kHz, so the old 0.060 engage meant 4.5 kHz of pilot. The spec is
    //     6.0-7.5, but stations do not always comply: H F M on 102.3 transmits 4.7 kHz (Stuart,
    //     2026-08-14) — a whisker above the threshold — so its stereo dropped in and out on an
    //     otherwise clean 26 dB signal. The pilot was the fault, and no amount of processing adds
    //     pilot that was never sent.
    // ★★★ THE ONE THING THIS MUST NOT DO IS GIVE STEREO ON STATIC ("we must not risk it going back
    //     to how it was in the early days" — Stuart). So the threshold is NOT simply lowered. A
    //     real pilot is COHERENT: correlated against the VCO it accumulates in proportion to N,
    //     while noise accumulates only as sqrt(N). Averaging for longer therefore lowers the
    //     metric's noise floor faster than it lowers a real pilot's reading — the margin, measured
    //     in standard deviations of the noise, is what actually decides false locks.
    //     Threshold x0.70 (0.060 -> 0.042, i.e. 3.1 kHz) against averaging x2.2 (50 -> 110 ms),
    //     which shrinks the noise sigma by x0.674. Margin: 0.70/0.674 = 1.04 — very slightly
    //     BETTER than before, not worse. The cost is 60 ms more to acquire, which is inaudible.
    static constexpr float kLockEngage = 0.042f;   // ~3.1 kHz of pilot; spec is 6.0-7.5
    static constexpr float kLockRelease = 0.025f;  // pilot lost (~1.9 kHz)
    // Tracking-only thresholds: well below the stereo bar, with wide hysteresis so a
    // fade cannot chatter the gate and cost RDS its block sync.
    static constexpr float kTrackEngage = 0.015f;
    static constexpr float kTrackRelease = 0.007f;
};

// ── SSB / CW demodulator (Weaver / third method — true single-sideband) ────--
// Taking just Re{baseband} folds BOTH sidebands together (= DSB). The Weaver
// method gives real image rejection without a near-DC Hilbert: mix the complex
// baseband DOWN by bw/2 so the wanted sideband centres on 0, low-pass at bw/2
// (the unwanted sideband moves out of the passband and is rejected), then mix
// back UP by bw/2 and take the real part. USB up-mixes by +bw/2, LSB by -bw/2.
// CW is treated as USB (a BFO offset upstream gives the audible beat).
class SsbDemod {
public:
    enum class Side { USB, LSB };
    /** @param designBwHz when >0, the width the Weaver filters' LENGTH is designed for, so that
     *  retune() can move the corner in place across a whole band. Pass the NARROWEST width in
     *  that band; 0 means "design for bwHz" (the old exact behaviour). */
    void configure(Side side, double bwHz, double rate, double designBwHz = 0.0);
    /** ★★★ CHANGE THE WIDTH WITHOUT REBUILDING. Weaver is the expensive mode to rebuild — two
     *  ~2000-tap FIRs designed on the DSP thread — so a width change here was the worst stall of
     *  the three. Moves the sub-carrier and redesigns the two filters in place; the rotator keeps
     *  cur_, so its PHASE is continuous across the change and only its frequency steps.
     *  False = the design came out a different length; the caller must rebuild. */
    bool retune(Side side, double bwHz);
    void process(const cf32* in, float* out, int n);
    void reset();
    int taps() const { return lpfI_ ? lpfI_->taps() : 0; }   // each of the pair; diagnostics
private:
    Side side_ = Side::USB;
    double rate_ = 0.0, trans_ = 0.0;   // remembered so retune() can hold the tap count
    // Fixed-frequency bw/2 mix via a recursive rotator (no per-sample trig).
    cf32 rot_ = cf32(1.0f, 0.0f), cur_ = cf32(1.0f, 0.0f);
    int  sinceNorm_ = 0;
    std::unique_ptr<RealFir> lpfI_, lpfQ_; // matched complex low-pass at bw/2
    std::vector<float> aI_, aQ_, cbuf_, sbuf_, fI_, fQ_;
};

// ── Audio AGC (AM/SSB/CW) ──────────────────────────────────────────────────--
// Feed-forward envelope AGC on the demodulated audio. FAST attack catches peaks
// (no clipping/crackle) while SLOW release avoids pumping, and a max-gain cap
// stops it blowing up noise in the gaps. Without it SSB/CW fade up and down with
// the signal and crackle on peaks (FM modes don't need it — they're amplitude
// limited). Operates in place on real mono audio at the channel rate.
class Agc {
public:
    void configure(double rate) {
        atk_ = (float)(1.0 - std::exp(-1.0 / (rate * 0.002)));   // ~2 ms attack
        rel_ = (float)(1.0 - std::exp(-1.0 / (rate * 0.400)));   // ~400 ms release
    }
    void process(float* x, int n) {
        for (int i = 0; i < n; ++i) {
            const float a = std::fabs(x[i]);
            env_ += (a > env_ ? atk_ : rel_) * (a - env_);
            float g = kTarget / (env_ + 1e-6f);
            if (g > maxGain_) g = maxGain_;
            x[i] *= g;
            gSum_ += g;
        }
        gN_ += n;
    }
    /** ★★ The mean gain applied since the last call (linear; 1 when nothing ran) — the NR's input-gain readout
     *  (RxPipeline::audioGainDb → VoiceNR::setInputGainDb), so the noise estimate follows every AGC move. */
    float takeMeanGain() { const float m = gN_ > 0 ? (float)(gSum_ / gN_) : 1.0f; gSum_ = 0; gN_ = 0; return m; }
    void reset() { env_ = kTarget; }
    /** Same latch risk as Deemphasis/DcBlocker: env_ is recursive. Checked per block. */
    void guard() { if (!std::isfinite(env_)) env_ = kTarget; }
    /** ★★ V12 AM SYNC: the ceiling is the mode's to choose. Envelope AM/SSB/CW keep 256 (unchanged).
     *  The synchronous AM detectors arrive already LEVELLED against the tracked carrier (SyncAm), so
     *  this AGC is only a gentle leveller + anti-clip there: a ceiling of 4 (12 dB) stops it lifting
     *  the noise in every programme pause, which is the "pumping" SAM is meant to cure. */
    void setMaxGain(float g) { maxGain_ = g > 1.0f ? g : 1.0f; }
    /** The same AGC, but x[] holds a LEVEL per sample (max |L|,|R|) and gets the GAIN back — so two
     *  channels share one gain (AM stereo: per-channel gains would pan the image). */
    void gainsFor(float* x, int n) {
        for (int i = 0; i < n; ++i) {
            const float a = x[i];
            env_ += (a > env_ ? atk_ : rel_) * (a - env_);
            float g = kTarget / (env_ + 1e-6f);
            if (g > maxGain_) g = maxGain_;
            x[i] = g;
            gSum_ += g;
        }
        gN_ += n;
    }
private:
    float env_ = kTarget, atk_ = 0.05f, rel_ = 1e-4f;
    double gSum_ = 0; long gN_ = 0;            // takeMeanGain
    float maxGain_ = 256.0f;                   // ceiling (don't amplify silence)
    static constexpr float kTarget  = 0.25f;   // output setpoint
};

// ── RDS data-link decoder ────────────────────────────────────────────────--
// Recovered RDS data bits -> block sync (syndrome + offset words) -> group
// parsing (PI, PS name, RadioText). Clean-room implementation of EN 50067 /
// IEC 62106; no GPL. The DSP front-end (57 kHz coherent demod + biphase symbol
// recovery) feeds pushBit().
class RdsDecoder {
public:
    struct Callbacks {
        void* ctx = nullptr;
        void (*ps)(void* ctx, uint16_t pi, const char* ps8) = nullptr;        // 8-char station name
        void (*radiotext)(void* ctx, const char* rt64) = nullptr;             // up to 64 chars
        void (*ecc)(void* ctx, uint16_t pi, uint8_t ecc) = nullptr;           // Extended Country Code (group 1A)
        // ★ PI FIRST. PI rides in block A of EVERY group (~11 times a second) and is a
        // fixed 16-bit value, so it is confirmable by simple repetition — no assembly
        // across groups, no addressing, nothing to corrupt. It is therefore the FIRST
        // thing that becomes trustworthy on a weak signal, often long before a name can
        // be assembled, and on its own it identifies the station to a database lookup.
        // Reporting it separately means a DXer sees an identification where the old
        // all-or-nothing path showed an empty box (Stuart, 2026-07-26).
        void (*pi)(void* ctx, uint16_t pi) = nullptr;
        /** ★ V12 DX SCANNER (vibe_dxscan_fm.h): EVERY group whose block A passed its checkword, with that PI — `clean` is 1
         *  when block A needed no correction. Before any trust or confirmation, so a caller can apply its OWN rule (the DX
         *  log's "PI in at least 3 CRC-valid groups in one dwell"). Unset everywhere else: one null test per group. */
        void (*group)(void* ctx, uint16_t pi, int clean) = nullptr;
    };
    void setCallbacks(const Callbacks& c) { cb_ = c; }
    void reset();
    /** ★★★ THE STREAM HAS A HOLE IN IT — forget WHERE THE BLOCKS ARE, and nothing else.
     *  A gap upstream (a USB buffer the radio library dropped, a block a listener's thread had to
     *  throw away) removes a number of bits that is almost never a multiple of 26. The decoder does
     *  not know, stays "synced" on the old grid, and every block after it fails its checkword —
     *  counted as a LINK error — until kRateDrop of the last kRateWindow have failed: about 25
     *  blocks, half a second of 100 % errors, per hole. On a loaded Pi that was a hole every few
     *  seconds and the panel's ERRORS read ~25 % on a clean signal.
     *  ★ So a hole the caller KNOWS about drops block sync at once and lets acquisition find the
     *    new grid (three agreeing offsets, ~3 blocks). Unlike reset() it keeps everything decoded —
     *    PS, RT, PI, AF, the counts — and the BER history, which is a property of the link. */
    void dropSync();
    // Arbitration support: RdsDemod runs NPH timing hypotheses, and a MISALIGNED one can
    // still stumble into block sync and emit rubbish through the shared callbacks — which
    // is how a good station ends up reporting a two-character name. So only the best
    // hypothesis is allowed to speak, judged on these.
    bool synced() const { return synced_; }
    /** ★ V12 DX scanner: a whole PS has been assembled on this station (all four segments — never one group). */
    bool psComplete() const { return psCommitted_; }
    int  recentGood() const;          // good blocks within the last kRateWindow
    void pushBit(int bit);            // one recovered data bit (post differential)

    // ── Reporting (the DX numbers) ───────────────────────────────────────────
    // ★ BLOCK ERROR RATE, defined as redsea defines it: the percentage of blocks that
    // arrived with a non-zero syndrome BEFORE correction, over the last kBerGroups
    // groups. Errors before correction — not after — is the honest measure, because it
    // describes the LINK rather than how hard we worked on it, and it stays meaningful
    // as the correction table widens. -1 until a full window has been seen.
    // This is the instrument this decoder has always lacked: it separates "the blocks
    // are damaged" from "we are throwing good blocks away", which are opposite faults
    // with opposite fixes.
    int blockErrorPercent() const;
    /** Last CONFIRMED PI (two agreeing receptions), or 0 if none yet. */
    uint16_t confirmedPi() const { return piConfirmedVal_; }

    // ── ★★ FIELDS THAT COST NOTHING ──────────────────────────────────────────
    // PTY and TP ride in BLOCK B, which every group we parse already requires and has
    // already error-checked — we were reading four of its sixteen bits and discarding the
    // rest. TA/MS/DI likewise, in type 0 groups. Same shape as the PI bug: recovered,
    // validated, then thrown away at the door (2026-07-26).
    int  pty() const { return pty_; }        // -1 = not yet seen
    int  tp()  const { return tp_; }         // traffic programme, -1 unknown
    int  ta()  const { return ta_; }         // traffic announcement now, -1 unknown
    int  ms()  const { return ms_; }         // 1 = music, 0 = speech, -1 unknown
    /** Alternative frequencies, kHz, de-duplicated. Rides in 0A block C, which we already
     *  receive. More than a display field: a list of where else the same PI can be found
     *  feeds the FM-DX dial and learned stations directly (Stuart). */
    /** DI — decoder identification: bit0 stereo, bit1 artificial head, bit2 compressed,
     *  bit3 dynamic PTY. Assembled across the four type-0 addresses. -1 = none yet. */
    int  di() const { return diSeen_ == 0xF ? di_ : -1; }
    /** ★ THE SAME FIELDS BEFORE CONFIRMATION — what was last seen on air, accepted or not.
     *  For the client's RAW view: the flicker is evidence about the signal path, so it is
     *  offered rather than hidden. Never mix these into the sticky aggregate. */
    int  ptyRaw() const { return ptyRaw_; }
    int  tpRaw()  const { return tpRaw_; }
    int  taRaw()  const { return taRaw_; }
    int  msRaw()  const { return msRaw_; }
    int  diRaw()  const { return diSeenRaw_ == 0xF ? diRaw_ : -1; }
    /** Clock time from group 4A: minutes since UTC midnight, and the local offset in
     *  half-hours. -1 = not received. ★ A DXer's favourite: CT is transmitted once a
     *  minute, so receiving one at all proves the link is carrying whole groups intact,
     *  and its VALUE identifies the network's timezone. */
    int  ctMinutes() const { return ctMin_; }
    int  ctOffsetHalfHours() const { return ctOff_; }
    /** How many groups of each type/version (0A=0, 0B=1, 1A=2 ... ) have been decoded.
     *  ★ Identifies a transmitter's configuration at a glance, and shows whether a weak
     *  signal is delivering a representative mix or only the easy groups. */
    int  groupCount(int idx) const { return (idx >= 0 && idx < 32) ? grpCount_[idx] : 0; }
    int  groupTotal() const { return grpTotal_; }
    // ── ★★ RT+ and LONG PS — asked for directly by the FM-DX community ────────
    // Both ride on the 57 kHz subcarrier; neither needs any network access.
    /** RT+ tagging (ODA 4BD7, announced in group 3A): the artist and title carved out of
     *  RadioText by start/length pointers. This is what turns a scrolling message into
     *  now-playing metadata — and it feeds the OS media card we already publish. */
    const char* rtPlusTitle()  const { return rtpTitle_; }
    const char* rtPlusArtist() const { return rtpArtist_; }
    /** Long PS — 32 UTF-8 characters in group 15A, where ordinary PS is 8. Stations use it
     *  to send a full name instead of an abbreviation squeezed into eight slots. */
    const char* longPs() const { return lpsSeen_ ? longPs_ : ""; }
    // ── ★ The rest of the standard, so nothing a station transmits is thrown away ──
    /** PTYN (10A) — the station's OWN words for its programme type ("Rock Show" rather
     *  than the generic "Pop Music"), 8 characters. */
    const char* ptyn() const { return ptynSeen_ == 0x3 ? ptyn_ : ""; }
    /** Language code (1A, slow labelling variant 3). 0 = not received. */
    int  languageCode() const { return lang_; }
    /** PIN (1A block D) — programme item number: day of month, hour, minute. */
    int  pinDay() const { return pinDay_; }
    int  pinHour() const { return pinHour_; }
    int  pinMinute() const { return pinMin_; }
    /** ★★ EON (14A) — OTHER NETWORKS: what the sister stations are called, where they are,
     *  and whether one of them has a traffic announcement running. BBC Northampton spends
     *  30% of its groups on this and we were binning every one. */
    struct Eon { uint16_t pi; char ps[9]; int afKhz; int ta; };
    /** ★ Which ODAs (Open Data Applications) this station announces in 3A, and in which
     *  group each rides. RT+ is only ONE of these — a station can announce eRT, TMC or an
     *  in-house application instead, so "3A present" does NOT mean "RT+ present". Listing
     *  them turns "why is Now Playing empty?" from a guess into a reading (2026-07-26). */
    struct Oda { uint16_t aid; uint8_t group; };
    int  odaCount() const { return odaN_; }
    const Oda& oda(int i) const { return oda_[i]; }
    static constexpr int kMaxOda = 8;
    int  eonCount() const { return eonN_; }
    const Eon& eon(int i) const { return eon_[i]; }
    static constexpr int kMaxEon = 8;
    int  afCount() const { return afN_; }
    int  afKhz(int i) const { return (i >= 0 && i < afN_) ? afKhz_[i] : 0; }
    int  afHits(int i) const { return (i >= 0 && i < afN_) ? afHits_[i] : 0; }
    /** Sightings before an AF is believed. The list repeats endlessly, so a genuine entry
     *  returns within seconds while a mis-corrected block's invention does not. */
    static constexpr int kAfConfirm = 2;
    static constexpr int kMaxAf = 25;

    // ── Correction strength (the "advanced RDS" lever) ───────────────────────
    // Longest burst, in bits, the correction table will attempt to repair. The standard
    // permits 5. Wider means more blocks recovered on a weak signal AND more chances to
    // "repair" noise into something that looks valid, so it is a genuine trade rather
    // than a free win — which is exactly why it belongs to the user on a DX receiver and
    // not to us. Downstream trust is weighted by how many bits a block needed, so a wide
    // setting degrades confidence rather than silently corrupting the display.
    static void setMaxBurstBits(int bits);   // clamped to 1..5; default kDefaultBurst
    // ★★ DEFAULT 2, NOT 5 — measured on air 2026-07-26. Widening to the standard's full
    // 5-bit burst was tried and REGRESSED badly: BBC Radio 4, in solid stereo, produced no
    // RDS whatsoever. A false correction on block A yields a WRONG PI; the parser compares
    // it with the previous PI, they disagree, and because piLast_ is overwritten with each
    // invention, two readings never agree — so PI never confirms and, with PI gating
    // repaired groups, NOTHING gets through. A strong station needing no corrections was
    // unaffected, which is exactly the pattern observed.
    // ★ The old 2-bit cap was not timidity; the file said why, and it was right. The
    // synthetic probe could not see this at all — Gaussian noise does not produce the
    // burst patterns that make a wide table dangerous. Keep the lever for the FM-DX
    // toggle, where a user can accept the trade knowingly and watch the BER.
    static constexpr int kDefaultBurst = 2;

    // Exposed for the DSP layer / tests (encoder round-trip).
    static uint16_t checkword(uint16_t data);           // 10-bit, no offset
    static const uint16_t OFFSET[5];                    // A, B, C, C', D
    static uint16_t syndrome(uint32_t block26);

private:
    void parseGroup();
    /** TA/MS/DI out of block B, confirmed by the same rule as PTY and TP. `addr` is the
     *  segment address, which selects WHICH DI bit this group carries. */
    void acceptBlockBFlags(int addr);
    void applyRtPlus(int type, int start, int len);
    void endRadioTextAtCr();
    // ── Weak-signal block recovery ───────────────────────────────────────────
    // Sync used to LATCH on a single block-A syndrome, and any one bad bit threw a
    // block away. Both are costly on a marginal signal, and both have standard
    // answers (EN 50067 / IEC 62106); the shape of the fix here follows the approach
    // taken by redsea (Oona Räisänen, MIT) — see the notes in rds.cpp. Our own code.
    //
    // 1. Burst-error correction. The 10-bit checkword is a shortened cyclic code, so
    //    a syndrome identifies a correctable error PATTERN, not merely "bad". We
    //    precompute syndrome -> error-vector for 1- and 2-bit bursts at every offset.
    // 2. Rhythm sync. A real block stream arrives on a 26-bit grid in the cyclic
    //    order A,B,C/C',D — so require several pulses that agree on that grid before
    //    declaring sync, instead of trusting one match that noise can fake.
    struct SyncPulse { uint8_t seq; uint64_t bitPos; };
    static const uint32_t* errorTable();     // 1024 syndromes -> error vector (0 = none)
    static int seqOfOffset(uint16_t offsetIdx);
    // Returns whether the block is trustworthy. `repairBits` reports HOW MANY bits had
    // to be flipped — 0 for a clean checkword match.
    // ★★ It used to report a bare bool, and that single bit of lost information is why
    // the group parser had to be so blunt: unable to tell a pristine block from one
    // rebuilt out of a 2-bit patch, its only safe policy was to distrust the WHOLE group
    // if anything anywhere had been touched. A count lets the parser WEIGH evidence
    // instead of VETOING it — the same thing a hardware RDS decoder gives its host,
    // which is how those parsers afford to be decisive (2026-07-26).
    bool tryCorrect(uint16_t offsetIdx, uint32_t& block26, int& repairBits) const;
    void notePulse(int seq);                 // candidate block boundary while unsynced
    static constexpr int kSyncPulses = 6;    // ring of recent candidates
    static constexpr int kSyncNeeded = 3;    // agreeing pulses required to declare sync
    static constexpr int kRateWindow = 50;   // blocks considered when dropping sync
    static constexpr int kRateDrop   = 25;   // ...and how many may be bad
    SyncPulse pulses_[kSyncPulses] = {};
    int pulseCount_ = 0;
    uint64_t bitPos_ = 0;                    // bits pushed since reset (the grid)
    uint64_t badHist_ = 0;                   // 1 = block failed, newest in bit 0
    int blocksSeen_ = 0;
    uint32_t reg_ = 0;
    bool synced_ = false;
    int bitsLeft_ = 0, nextBlk_ = 0;
    uint16_t blk_[4] = {0, 0, 0, 0};
    bool blkOk_[4] = {false, false, false, false};
    char ps_[9] = {0};
    /* ★★★ A PS IS COMMITTED WHOLE (2026-10-08, Stuart: a US station's display read "LAZER WLZX-FM NIR FM NNIRV M
     *  NIRVANA IIN IN BBLOO FMM …"). PS arrives two characters per group, and stations that flip it word by word
     *  ("LAZER", "NIRVANA", "IN", "BLOOM") leave the 8-character buffer HALF OLD, HALF NEW for most of a cycle — and the
     *  server samples the buffer once a second, so those mixtures reached every client and every bookmark. The
     *  segments go into psPend_; ps_ takes it only once all four have arrived UNCHANGED since the last change (one
     *  clean pass). Before the first commit on a station, ps_ still fills segment by segment (the name appears
     *  as it is heard, as before). */
    char psPend_[8] = {0};
    uint8_t psStable_ = 0;      // segments received unchanged since psPend_ last changed
    bool psCommitted_ = false;  // a whole PS has been committed on this station
    int8_t psPassNext_ = -1;    // the next segment of an in-order pass 0,1,2,3 (-1 = none running)
    bool psPassAllNew_ = false; // …and every segment so far in it CHANGED (a whole new frame, e.g. a fast scroller)
    void psSegment(int addr, uint16_t v, uint16_t pi);
    char rt_[65] = {0};
    uint8_t ecc_ = 0;                 // last decoded Extended Country Code (0 = none)
    int pty_ = -1, tp_ = -1, ta_ = -1, ms_ = -1;
    // Confirmation state for the block-B fields — see the note in parseGroup.
    // ★★ TA, MS and DI ride in the SAME block B and were accepted unconditionally long after
    // PTY and TP were fixed. That is where "Artificial head · Compressed" came from on a
    // station at 87% block errors (Hans/Stuart, 2026-07-27) — DI is four single bits, so one
    // bad group flips a flag and the sticky aggregate keeps it forever.
    int ptyCand_ = -1, tpCand_ = -1, taCand_ = -1, msCand_ = -1;
    int diCandBit_[4] = { -1, -1, -1, -1 };   // per SEGMENT ADDRESS, not per DI bit number
    bool ptySeen_ = false, trustedB_ = false;
    // ★★ THE UNCONFIRMED READING, KEPT DELIBERATELY. Confirmation happens here in the decoder,
    // so a rejected value is normally discarded and no amount of UI could show it. A DXer
    // working a marginal signal wants to SEE that flicker — it is evidence about the path, not
    // noise to be hidden — so every confirmed field keeps its last raw sighting alongside.
    // ★ These are LIVE, not sticky: raw is "what just arrived", and its coming and going is
    // the whole point. The confirmed values remain the sticky ones.
    // ★ Both are always published; choosing between them is entirely the CLIENT's business, so
    // one listener switching to raw cannot affect what anyone else on a shared receiver sees.
    int ptyRaw_ = -1, tpRaw_ = -1, taRaw_ = -1, msRaw_ = -1;
    int diRaw_ = 0, diSeenRaw_ = 0;
    // ★ CONFIRMATION BY REPETITION, as everything else here uses. An AF that arrived once
    // could be a mis-corrected block; the list repeats endlessly, so a real one comes back
    // within seconds. Nothing is published until it has been seen kAfConfirm times.
    int afKhz_[kMaxAf] = {0};
    int afHits_[kMaxAf] = {0};
    int afN_ = 0;
    int di_ = 0, diSeen_ = 0;
    // ★ The local-time OFFSET is constant for a station, so unlike the time itself it can
    // be confirmed by repetition. See the note in parseGroup's 4A branch.
    int ctOffCand_ = 0; bool ctOffSeen_ = false;
    // RT+ : group 3A names which group type carries the tags (commonly 11A), so we cannot
    // parse them until that announcement arrives. -1 = not yet announced.
    int  rtpGroup_ = -1;
    int  rtAb_ = 0; bool rtAbSeen_ = false;   // RadioText A/B flag — see parseGroup
    // ★ A REPAIRED block B may carry a WRONG A/B bit, and acting on it wipes the whole
    //   RadioText buffer. Confirmation state, so a flipped bit has to be seen twice.
    int  rtAbCand_ = -1;
    // UTF-8 renderings handed to callers — RDS G0 never escapes this class.
    std::string psU8_, rtU8_;
    char ptyn_[9] = {0};
    int  ptynSeen_ = 0;
    int  lang_ = 0;
    int  pinDay_ = 0, pinHour_ = -1, pinMin_ = 0;
    Oda  oda_[kMaxOda] = {};
    int  odaN_ = 0;
    Eon  eon_[kMaxEon] = {};
    int  eonN_ = 0;
    Eon* eonFor(uint16_t pi);
    char rtpTitle_[65] = {0};
    char rtpArtist_[65] = {0};
    char longPs_[33] = {0};
    int  lpsSeen_ = 0;          // bitmask of the 8 segments received
    int ctMin_ = -1, ctOff_ = 0;
    int grpCount_[32] = {0};
    int grpTotal_ = 0;
    // ── Confirmation by repetition ────────────────────────────────────────────
    // Burst correction buys extra blocks, but a MIS-correction produces a block that
    // looks valid and isn't — and a wrong station name on screen is worse than no name
    // at all. RDS repeats everything continuously, so nothing is committed until the
    // same value arrives twice: PI (present in every group) gates the whole group, and
    // each PS/RadioText segment gates itself. Costs one extra group (~87 ms) on first
    // lock and makes a single bad block invisible instead of visible.
    // ★ Confirmation is only charged where it is EARNED. A block whose checkword
    // matches exactly is already strongly verified, so it commits at once; only a block
    // that needed burst correction has to wait for a repeat. Taxing every update made
    // strong stations visibly sluggish to refresh RadioText for no safety gain, because
    // on a strong station nothing is being corrected in the first place.
    int  grpRepairBits_ = 0;          // bits repaired across the current group
    int  blkRepair_[4] = {0, 0, 0, 0};// ...and per block, so the parser can weigh
    uint16_t piLast_ = 0;   bool piSeen_ = false;
    uint16_t piConfirmedVal_ = 0;     // last PI seen twice running (0 = none)
    // BER window: one bit per block, 1 = arrived with a non-zero syndrome (pre-correction).
    static constexpr int kBerGroups = 12;                 // redsea's averaging window
    static constexpr int kBerBlocks = kBerGroups * 4;
    uint64_t errHist_ = 0;
    int errSeen_ = 0;
    uint16_t psCand_[4] = {0, 0, 0, 0};       bool psSeen_[4] = {false, false, false, false};
    uint32_t rtCand_[16] = {0};               bool rtSeen_[16] = {false};
    uint8_t  eccCand_ = 0;  bool eccSeen_ = false;
    Callbacks cb_{};
};

// ── RDS DSP front-end ────────────────────────────────────────────────────--
// Coherent 57 kHz demod of the MPX -> biphase symbol recovery -> differential
// decode -> data bits into an RdsDecoder. Uses the StereoPLL's coherent 57 kHz
// reference and pilot-locked bit clock (no separate timing loop). Original code.
class RdsDemod {
public:
    // Complex (I/Q) coherent downconvert of the 57 kHz subcarrier, a decimating
    // baseband filter, an early/late timing loop that tracks the symbol phase, and
    // differential detection — feeding ONE RdsDecoder.
    void configure(double mpxRate, const RdsDecoder::Callbacks& cb);
    void reset();
    using Callbacks = RdsDecoder::Callbacks;
    // Per-block: mpx samples + the PLL's coherent 57 kHz references (in-phase AND
    // quadrature) and the bit clock.
    void process(const float* mpx, const float* ref57, const float* ref57q,
                 const float* bitClk, int n);
    /** Block error rate of whichever hypothesis is currently winning; -1 = none synced.
     *  ★ -1 is itself the answer that matters: it means NOTHING is in block sync, which is
     *  a completely different fault from a high error rate, and the two were indistinguishable
     *  from outside until this existed. */
    int blockErrorPercent() const;
    /** ★★★ A KNOWN HOLE IN THE INPUT — see RdsDecoder::dropSync for why this matters so much.
     *  Every hypothesis drops block sync and its differential detector forgets the symbol before
     *  the hole, and for `holdSec` of input the MEASUREMENTS (level, deviation, phase, the
     *  constellation) stop accumulating while the filters flush the splice and the pilot loop
     *  re-settles: a hole must make a figure late, never wrong. Decoding carries on throughout.
     *  ★ The block error rate the winner last reported is held (blockErrorPercent) until a
     *    hypothesis has a full window again, so a re-sync reads as the link it is, not as "-1, no
     *    RDS". Called on the thread that runs process(). */
    void noteGap(double holdSec = 0.25);
    /** ★★ OUR OWN GAIN STEP — not a hole (11.0.9). The signal never stopped and the bit stream is continuous, so
     *  sync, the symbol reference and decoding all carry on; only the MEASUREMENTS (level, deviation, phase, the
     *  constellation) stop accumulating for `holdSec`, so the step's wake is never counted as the station. */
    void holdMeasurements(double holdSec) {
        const long hold = (mpxRate_ > 0.0) ? (long)(holdSec * mpxRate_) : 0;
        measHold_ = std::max(measHold_, hold);
    }
    /** How many holes noteGap() has been told about since configure(). Diagnostics. */
    unsigned gapsNoted() const { return gaps_; }
    /** ★★ RMS of the recovered 57 kHz baseband, relative to the pilot's own lock
     *  amplitude, in dB. THE decisive measurement: it separates "the subcarrier is not
     *  reaching us" from "it is reaching us and we are wasting it" — opposite faults with
     *  opposite fixes, and every other reading we have looks identical for both.
     *  RDS is injected at ~2-4% of MPX deviation against the pilot's ~8-10%, so a healthy
     *  station should land very roughly -6 to -12 dB below the pilot. Far below that means
     *  the subcarrier is being lost UPSTREAM — channel filter, deviation, or the 8-bit
     *  dongle's quantisation floor, which is a real candidate: at 2-4% injection the RDS
     *  subcarrier sits ~30 dB down, and an 8-bit ADC only gives ~48 dB of range, so the
     *  audio can sound perfect while RDS drowns in quantisation noise (2026-07-26). */
    float subcarrierRelDb() const;
    /** ★ RDS DEVIATION IN kHz, on the same ±1 = ±75 kHz scale as the pilot. Typical is
     *  2-4 kHz with 7.5% (5.6 kHz) the ceiling — a station pushing 4.9 is being generous,
     *  which is good for reception and worth being able to see.
     *  ★ Derived from the mean envelope of the recovered baseband and scaled to a peak by a
     *  SIMULATED crest factor, so treat it as indicative rather than calibrated: an analyser
     *  measures the deviation directly, we infer it after filtering.
     *
     *  ★★★ THE ~1.3 dB IT READS LOW AGAINST A PIRA IS **NOT** A SIGNAL-PATH LOSS. This comment
     *  used to say the residual was "believed to be a real signal-path loss rather than a scaling
     *  error", and that belief was wrong. 1.3 dB is x1.162, and Hans's own table implies the true
     *  crest factor is **1.770 +/- 0.048** where this uses **1.520** — a 16.4 % under-read, which
     *  is the same 1.3 dB. The residual was the ASSUMED CONSTANT all along, and calling it a path
     *  loss is what stopped anyone looking at the constant again.
     *  ★★ Confirmed from a second direction on 2026-09-26: Onfliner measured the same deficit
     *  against MpxTool across eleven stations, and Stuart named the pattern — an average being
     *  published where the instrument publishes a peak, exactly as the MPX deviation meter did.
     *  ★ THIS FUNCTION IS DELIBERATELY UNCHANGED so nothing validated against Hans's analyser
     *  regresses. The measured answer is rdsDeviationPeakKHz(), published beside it.
     *  ★★★ 2026-09-29 — THE PATH LOSS WAS REAL AFTER ALL, AND IT MOVED. A synthetic subcarrier of
     *  known level through the LISTENER's chain read 0.75-0.90 of what an ideal demodulator reads,
     *  depending on the passband and the capture rate (test-mpx-measure). So both halves of the old
     *  argument were partly right, and the constant that absorbed the loss (kRdsChainGain) could only
     *  ever be right at one configuration. Every deviation figure is now taken on MpxMeasure's fixed
     *  path, whose measured transfer is 1.000 — see the calibration note in rds.cpp. */
    float rdsDeviationKHz() const;
    /** ★★★ RDS DEVIATION, MEASURED AS A PEAK — no crest factor, nothing assumed. The envelope of
     *  the recovered baseband IS the deviation the subcarrier contributes (1.0 = 75 kHz), so its
     *  peak is the figure an analyser shows. Instant attack, then a 3 s DWELL so the number can
     *  be read (see rdsEnvPk_). Expected to land on the PIRA column where rdsDeviationKHz() sits
     *  ~16 % under it — that agreement is the test of this whole change. 0 = nothing measured. */
    float rdsDeviationPeakKHz() const;
    /** ★★★ THE UNCORRECTED AVERAGE — A DIAGNOSTIC, NOT A THIRD READING. `rdsDeviationKHz()`
     *  does two separable things: it applies the 1.520 crest factor, and (when the guard band is
     *  on) it subtracts a noise floor in power. Both are suspects for the ~16 % deficit against
     *  MpxTool, and while they are bundled together NEITHER can be tested. This returns the same
     *  estimate with the noise subtraction SKIPPED — identical maths otherwise, identical gate.
     *  ★★ So the reading is a one-line experiment on a live station: if `raw` matches MpxTool and
     *  the corrected figure does not, the guard band is eating signal (which the four-radio
     *  wide/narrow result in rds.cpp already hints at) and the crest factor is innocent. If both
     *  sit ~16 % low together, the subtraction is fine and the constant is wrong — and THAT case
     *  needs a known MPX input, not a curve fit against six of Hans's stations.
     *  ★ Equals rdsDeviationKHz() exactly when the guard is off. -1 = no station, as with both
     *  of the above. ✗ Do NOT surface this as a user-facing deviation: it is the control arm. */
    float rdsDeviationRawKHz() const;
    /** ★ Turn on the guard-band noise measurement. Costs a second decimating filter pair on the
     *  RDS front end, so it is the operator's call — see the note on guardPow_. Without it the
     *  deviation figure is reported uncorrected and can read high on a weak signal. */
    void setNoiseCorrection(bool on);
    bool noiseCorrection() const { return guardOn_; }
    /** ★★★ RDS-TO-PILOT PHASE, in degrees — the measurement HansVanEijsden (FMDX.org,
     *  2026-07-26) called "one verrrrry much requested thing… as far as I know, no software
     *  solution yet", and carries a Pira broadcast analyser to get. A correctly encoded
     *  station sits near 0 degrees, or near 90 for quadrature encoding; anything between is
     *  a transmitter fault worth knowing about.
     *  ★ We were already measuring it and throwing it away. Our 57 kHz reference is the
     *  PILOT tripled, so the angle the constellation sits at IS the phase between the
     *  station's subcarrier and its own pilot. It was removed an hour earlier purely to make
     *  the plot look conventional.
     *  ★ BPSK is 180-degree ambiguous, so the raw estimate is modulo 180 — but this returns
     *  it folded into [0,90], an unsigned angular DISTANCE, which is what an analyser reports
     *  and what "8 degrees out" means. ★★ It used to return the raw [0,180) value, so every
     *  station read as its own reflection (8->172, 45->131); it looked right only because the
     *  0 and 90 cases are the two the error cannot affect. See pilotPhaseDeg() in rds.cpp.
     *  Heavily smoothed: it is a transmitter characteristic, not something that should
     *  flicker. -1 = no lock. */
    float pilotPhaseDeg() const;
    /** ★ The same, SIGNED: (−90, +90], −999 = no lock. See pilotPhaseSignedDeg() in rds.cpp. */
    float pilotPhaseSignedDeg() const;
    /** ★ Degrees per second the RDS-to-pilot phase is turning. Our 57 kHz reference IS the
     *  station's own pilot tripled, so a locked encoder sits still no matter how weak the
     *  signal — a steady march means the station's subcarrier is genuinely not 3x its pilot,
     *  which is a transmitter fault and not a reception one. -1 = not measurable. */
    /* ★ SIGNED INSIDE, MAGNITUDE OUT. phDriftDeg_ accumulates a SIGNED rate so that wander
     *  cancels and only a consistent direction survives (see measurePhaseDrift — the absolute
     *  value used to rectify noise into rotation). Readers want "how fast", not "which way",
     *  so the sign is spent doing the one job it exists for and dropped here. */
    float pilotPhaseDriftDegPerSec() const { return std::fabs(phDriftDeg_); }
private:
    void measurePhaseDrift();
public:
    /** ★★ HOW COHERENT that phase estimate is, 0..1 — and the reason the number above must
     *  never be shown without it. The estimate averages a unit vector at twice the symbol
     *  angle: if the phase is STEADY the vectors agree and the average keeps its length, but
     *  if our 57 kHz reference has even a slight frequency error the angle ROTATES, the
     *  vectors cancel, and the average collapses towards zero while still yielding a
     *  perfectly plausible-looking angle.
     *  ★ That is exactly what was observed on air: Classic FM cycling red/amber/green, Heart
     *  reading 45 then 27 degrees. A phase cannot be measured against a reference that is
     *  itself turning, and a confident wrong number is worse than no number — this one would
     *  have told broadcasters their transmitters were faulty (Stuart, 2026-07-26). */
    float pilotPhaseCoherence() const;
    /** Pilot amplitude at the same instant, so the ratio means something. */
    void setPilotRef(float amp) { pilotRef_ = amp; }
    /** ★★ RECENT SYMBOL POINTS — the RDS constellation, as every serious FM receiver
     *  displays it. Each decoded symbol already produces a complex value in the
     *  differential detector; we simply kept throwing them away. Two tight clusters means
     *  a healthy subcarrier, a diffuse cloud means it is buried in noise — which is the
     *  distinction that took an entire evening and three separate instruments to establish
     *  on 2026-07-26, and which this shows at a glance.
     *  Copies up to `maxPts` normalised x,y pairs; returns how many were written. */
    int constellation(float* xy, int maxPts) const;
    // ★ 256 symbols (~220 ms), not 64. At 64 the plot was SPARSE — sparse reads as noisy
    // whatever the signal is doing, because you are seeing a small sample rather than a
    // distribution. More points do not change what the plot MEANS; they make what it means
    // visible (Stuart's comparison against SDR++ Brown, 2026-07-26).
    static constexpr int kConstPts = 256;
    /** Extended fields from whichever hypothesis is winning; -1 / 0 when none is. */
    const RdsDecoder* best() const;

    // ★★ EVERY FIELD IS STICKY AND STATION-SCOPED, exactly as AF is.
    // Reading these straight off best() had the same fault the AF list had: each of the
    // sixteen hypotheses keeps its OWN copy, so an arbitration switch swapped the whole set
    // for a different receiver's partial knowledge, and fields that had been decoded
    // perfectly well flicked back to dashes. Anything a user watches must not blink out
    // because the decoder changed its mind about which timing phase it prefers.
    // So: accumulate above the bank, accept only values that are KNOWN, never overwrite
    // something known with something unknown, and clear the lot only when the PI changes —
    // because that, and only that, means a different station (Stuart, 2026-07-26).
    struct Agg {
        int pty = -1, tp = -1, ta = -1, ms = -1, di = -1;
        int ctMinutes = -1, ctOffsetHalfHours = 0;
        int language = 0, pinDay = 0, pinHour = -1, pinMinute = 0;
        char ptyn[9] = {0};
        char rtpTitle[65] = {0};
        char rtpArtist[65] = {0};
        char longPs[33] = {0};
        // ★ Group counts belong here too. Taken from the winner they JUMP whenever
        // arbitration switches — and a rate computed from successive totals read that jump
        // as throughput, reporting 16.7 groups/sec against a physical maximum of 11.4
        // (Stuart, 2026-07-26). Monotonic per station, like everything else here.
        int groupCounts[32] = {0};
        int groupTotal = 0;
    };
    const Agg& aggregate() const { return agg_; }
    /** Merged EON and ODA, same stickiness. */
    int mergedEon(RdsDecoder::Eon* out, int maxOut);
    int mergedOda(RdsDecoder::Oda* out, int maxOut);
    /** ★★ AF merged ACROSS hypotheses. Each of the sixteen has its own decoder and its own
     *  partial list, so when arbitration switched winner the reported AFs visibly vanished
     *  and reappeared — nothing was forgotten, we were simply reading a different receiver's
     *  notes (Stuart, on air 2026-07-26: "some kept arriving then disappearing"). Merging
     *  above the bank makes the list monotonic within a station, and only a retune or a PI
     *  change clears it. Entries appear only once CONFIRMED by repetition.  */
    int mergedAf(int* khzOut, int maxOut, int* seenOut = nullptr);
    /** Every AF glimpsed since this PI's list began, with a confirmed flag each. Valid until the
     *  next mergedAf() call, which is what rebuilds it. */
    int allAf(const int** khz, const unsigned char** ok) const {
        *khz = allAf_; *ok = allAfOk_; return allAfN_;
    }
private:
    std::unique_ptr<RealFir> lpfI_, lpfQ_;  // complex RDS baseband (decimating)
    double groupDelayPhase_ = 0.0;     // LPF delay expressed in bit-clock phase
    double mpxRate_ = 0.0;             // channel rate, for the sample-derived clock
    // RDS baseband is +/-2.4 kHz but arrives at the CHANNEL rate (~300 kHz) — over a
    // hundred times oversampled. The LPF decimates by this, so both it and the biphase
    // loop below run at ~40 kHz instead. bclk_ is the bit clock subsampled to match.
    int   decim_ = 1;
    int   bphase_ = 1;                 // mirrors RealFir's decimation phase
    std::vector<float> bclk_;

    // ── Why the phase hypotheses stayed ──────────────────────────────────────
    // The bit clock is FREQUENCY-accurate (the pilot divided by 16) but its symbol
    // boundary PHASE is unknown, so NPH integrators run at NPH fixed phases and only the
    // aligned one achieves block sync. That looks wasteful, and on 2026-07-25 it was
    // replaced by three early/late gates driving a timing loop and a single decoder. It
    // measured beautifully on synthetic signals and was a DISASTER on air: a strong
    // station took ~30 SECONDS to produce a name instead of being immediate.
    //
    // ★ The brute force has a virtue worth more than the cycles: ZERO ACQUISITION TIME.
    // One hypothesis is always already aligned — no loop to pull in, no transient, and
    // nothing to re-acquire after a fade. A timing loop must find the phase before the
    // first bit is right, and every slip while it hunts breaks the differential chain and
    // costs block sync. Do not "optimise" this away again without measuring TIME TO FIRST
    // NAME on a real station: the synthetic tests cannot see this failure at all.
    //
    // What DID survive that attempt, because it is a real win: detection is now complex
    // (I/Q) and DIFFERENTIAL — the decision is Re{A_k * conj(A_(k-1))}, so the carrier
    // phase cancels algebraically. The old real-only detector scaled by cos(theta) against
    // the station's actual subcarrier phase and died completely near 90 degrees. Measured
    // in rds_snr_probe: total failure at 80-90 degrees where this is flat. That, not noise,
    // is why some perfectly strong stations produced nothing.
    // ── Why there are sixteen, and why a timing loop cannot help ─────────────
    // ★★ The bit clock is the PILOT DIVIDED BY 16 (19000/16 = 1187.5 exactly, see
    // stereo.cpp). Its FREQUENCY is therefore perfect — locked, through the pilot, to the
    // transmitter's own clock — and the only unknown is the divider's starting state,
    // which has exactly SIXTEEN possible values. So this bank is not a brute-force stand-in
    // for symbol timing recovery: it is an exhaustive enumeration of a discrete ambiguity,
    // and precisely one hypothesis is EXACTLY right rather than approximately right.
    //
    // ★★ That is why a timing loop has now failed TWICE. 2026-07-25 replaced the bank with
    // early/late gates: it measured well synthetically and took ~30 s to name a strong
    // station on air, because a loop must pull in while an exact clock never has to.
    // 2026-07-26 kept the bank for acquisition and seeded a tracked loop from it, removing
    // the pull-in objection entirely — and the probe still said 23 groups against the
    // bank's 35. Both attempts substituted an ESTIMATE for a value that was already EXACT.
    // There is no sampling instant better than the right one, so there is nothing here for
    // a loop to win, at any bandwidth, with any seeding. Do not try a third time.
    //
    // ★ What the pilot does NOT give us is the SUBCARRIER's phase — 19 kHz and 57 kHz take
    // different group delays through a multipath channel. That is the open problem, and it
    // is a CARRIER problem, not a clock one.
    static constexpr int NPH = 16;
    // Per-hypothesis callback trampoline: carries which hypothesis spoke, so the demod
    // can drop everything except the winner.
    struct Slot { RdsDemod* self; int idx; };
    Slot slots_[NPH] = {};
    Callbacks user_{};                 // where the winner's output actually goes
    int bestIdx() const;
    float accI_[NPH] = {0};
    float accQ_[NPH] = {0};
    float prevPh_[NPH] = {0};
    float prevAI_[NPH] = {0};
    float prevAQ_[NPH] = {0};
    bool  havePrev_[NPH] = {false};
    bool  started_ = false;
    // ★ See noteGap(): input samples left in the measurement hold, the BER to report while no
    //   hypothesis has a full window after a hole, and for how many more input samples.
    long  measHold_ = 0;
    int   berAtGap_ = -1;
    long  berHold_ = 0;
    unsigned gaps_ = 0;
    RdsDecoder dec_[NPH];
    std::vector<float> xI_, xQ_, sI_, sQ_;
    float rdsRms_ = 0.0f;              // smoothed |baseband|, for subcarrierRelDb()
    // ★★★ NOISE-SUBTRACTED DEVIATION. The ±2.4 kHz RDS baseband is never empty: with no
    // subcarrier it still holds NOISE, and scaling that into a deviation produced confident
    // nonsense — 12.9 kHz on a dead carrier and 10.5 kHz on a weak one, both past the 5.6 kHz
    // spec ceiling, and the reading went UP as the signal got WORSE (Stuart, 2026-07-27).
    // An estimate that rises as the station weakens is measuring the wrong thing.
    // ★ So measure a GUARD BAND too — the same filter, offset clear of the subcarrier — and
    // subtract it in POWER. What is left is the subcarrier alone, and it now degrades toward
    // zero on a weak signal instead of inflating.
    // ★ POWER, hence mean-square rather than mean-envelope: noise adds and removes as power,
    // and only a mean-square is one. The peak/RMS crest factor differs accordingly (1.381 vs
    // the 1.520 peak/mean-envelope) — both measured by tools/rdsdev_cal.
    float rdsPow_ = 0.0f;              // smoothed mean-square of the RDS baseband
    float guardPow_ = 0.0f;            // ...and of the guard band beside it
    float sigPowSlow_ = 0.0f;          // (rds - guard), smoothed over SECONDS
    /** ★★★ THE MEASURED PEAK ENVELOPE — the RDS deviation WITHOUT an assumed crest factor.
     *
     *  ★★★ WHY THIS EXISTS. `rdsDeviationKHz()` estimates the peak as `rdsRms_ * 1.520`: a
     *  smoothed MEAN of the envelope multiplied by an ASSUMED crest factor. RDS is not a
     *  sinusoid — it is data-modulated biphase — so that factor is only right for the
     *  synthetic envelope `tools/rdsdev_cal.cpp` measured. Hans's PIRA table implies the real
     *  figure is **1.770 +/- 0.048** across six stations, so the constant under-reads by 16.4%,
     *  and Onfliner's MpxTool comparison saw the same direction again in 2026-09-26.
     *  ★★ IT IS THE SAME FAULT AS THE MPX DEVIATION METER, IN A SECOND PLACE: publishing an
     *  average where the instrument publishes a peak. Stuart spotted the pattern — "Average and
     *  Peak for all readings ... maybe applying the same average/peak for all readings may help".
     *  ★ AND IT EXPLAINS WHY THE PILOT WAS NEVER WRONG: `pilotDeviationKHz()` is the coherent
     *  PLL lock AMPLITUDE of a pure 19 kHz tone, which IS the peak — no crest factor is assumed,
     *  so nothing could be assumed wrongly. Six of Hans's six match exactly.
     *
     *  ★★ The envelope of the complex RDS baseband IS the instantaneous deviation the subcarrier
     *  contributes, in MPX units where 1.0 = 75 kHz. So its PEAK is the peak deviation directly,
     *  with no constant of any kind. Measuring beats assuming.
     *
     *  ★ BALLISTICS MATCH THE MPX METER (see mpxDevSm_/mpxDevHold_ in this file): instant
     *    attack with a ~0.6 s decay for the live figure, and a 3 s DWELL for the published one,
     *    because a decaying "hold" is a number that cannot be read. */
    /* ★★★ A PERCENTILE, NEVER THE MAXIMUM. The first cut took the absolute peak of the envelope
     *  and read **21.75 kHz against an averaged 1.57** on a live station — a peak-to-mean of 21
     *  where a biphase envelope's is about 1.77. Over a three-second window the maximum simply
     *  finds the worst noise spike, and a peak detector is a far more efficient collector of
     *  noise than a mean.
     *  ★★ THE MPX DEVIATION METER ALREADY SOLVED THIS and I did not carry it across: its own note
     *  records the unfiltered maximum reading "106 kHz, OVERMODULATED" on a clean station, and
     *  the answer there was a percentile off a histogram. ONE RULE, TWO READERS — the second
     *  reader being written by the same person an hour later is no protection at all.
     *  ★ kRdsHistN bins over 0..kRdsHistTop in MPX units (1.0 = 75 kHz); 0.15 = 11.25 kHz, twice
     *    the 5.6 kHz spec ceiling, so a legitimate reading can never clip the top bin. */
    static constexpr int   kRdsHistN   = 512;
    static constexpr float kRdsHistTop = 0.15f;
    std::vector<uint32_t>  rdsHist_;   // envelope histogram for the dwell window
    uint32_t rdsHistN_   = 0;          // samples accumulated into it
    float  rdsPkHold_   = 0.0f;        // the published peak — flat between 3 s steps
    double rdsDwellT_   = 0.0;         // seconds into the current dwell
    double guardPhase_ = 0.0;          // guard NCO phase, carried across blocks (unused since the rotator)
    float  guardCos_ = 1.0f, guardSin_ = 0.0f;   // the guard oscillator, carried across blocks
    double guardStep_ = 0.0;           // radians per sample for the guard offset
    bool  guardOn_ = false;            // costs a second filter pair — operator opt-in
    std::unique_ptr<RealFir> lpfGI_, lpfGQ_;
    std::vector<float> xGI_, xGQ_, sGI_, sGQ_;
    // Doubled-angle accumulator: doubling folds the two BPSK lobes onto one, so they can be
    // averaged without cancelling. Slow, because this describes the transmitter.
    float phCos2_ = 0.0f, phSin2_ = 0.0f;
    // ★★★ HOW FAST THE PHASE IS TURNING, deg/s. Coherence alone cannot answer this: it
    // collapses only when rotation is FAST relative to the averaging window, so a slowly
    // rotating station keeps a high "steady" figure while the angle marches all the way round
    // underneath it. Both are the same transmitter fault seen at two speeds — Classic FM
    // rotates fast (constellation draws a CIRCLE, coherence dies, already detected) and
    // Harborough FM rotates slowly (67% steady, phase walking 0->82 deg in six seconds, and
    // the old detector said nothing). Stuart caught the slow one on air, 2026-07-27.
    float phDriftDeg_ = 0.0f;      // smoothed SIGNED drift, deg/s (sign cancels wander)
    float phLastDeg_  = -1.0f;     // previous sample of the RAW (unfolded) angle
    double phLastAt_  = 0.0;       // seconds, for dt
    double phClock_   = 0.0;       // sample-derived clock; no wall time in the DSP layer
    // Constellation ring — written by whichever hypothesis is currently winning, so the
    // plot shows what the DECODER is actually working with rather than an also-ran.
    Agg agg_{};
    RdsDecoder::Eon aggEon_[RdsDecoder::kMaxEon] = {};
    int aggEonN_ = 0;
    RdsDecoder::Oda aggOda_[RdsDecoder::kMaxOda] = {};
    int aggOdaN_ = 0;
    void updateAggregate();
    int mergedAf_[RdsDecoder::kMaxAf] = {0};
    int mergedAfN_ = 0;
    // ★ Every AF glimpsed and whether it is confirmed — see the note on afAllKhz.
    int allAf_[RdsDecoder::kMaxAf] = {0};
    unsigned char allAfOk_[RdsDecoder::kMaxAf] = {0};
    int allAfN_ = 0;
    uint16_t mergedAfPi_ = 0;          // whose list this is; a new PI starts a new list
    float constXY_[kConstPts * 2] = {0};
    int   constHead_ = 0;
    int   constBest_ = -1;             // refreshed once per process(), not per sample
    float pilotRef_ = 0.0f;            // pilot lock amplitude at the same instant
};

/** ★★ A 2-POLE RESONATOR PER COMPONENT. A one-pole pair is far too broad — the bands are at
 *  19, 38 and 57 kHz and would leak into each other, which would defeat the whole point of
 *  colouring them. Q is chosen from what each component actually occupies: the pilot is a
 *  tone (narrow), L-R carries the stereo sidebands (wide), RDS is +/-2.4 kHz (narrow-ish). */
struct EyeBiquad {
    float b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    float x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    void design(double fs, double f0, double q) {
        if (!(fs > 0.0) || !(f0 > 0.0) || f0 >= fs * 0.5) { b0 = b1 = b2 = a1 = a2 = 0; return; }
        const double w0 = 2.0 * M_PI * f0 / fs;
        const double alpha = std::sin(w0) / (2.0 * q);
        const double a0 = 1.0 + alpha;
        b0 = (float)( alpha / a0);          // band-pass, unity peak gain
        b1 = 0.0f;
        b2 = (float)(-alpha / a0);
        a1 = (float)(-2.0 * std::cos(w0) / a0);
        a2 = (float)((1.0 - alpha) / a0);
        x1 = x2 = y1 = y2 = 0.0f;
    }
    /** Notch (RBJ), unity gain away from f0 — the L/R meter's pilot trap. */
    void designNotch(double fs, double f0, double q) {
        if (!(fs > 0.0) || !(f0 > 0.0) || f0 >= fs * 0.5) { b0 = 1; b1 = b2 = a1 = a2 = 0; return; }
        const double w0 = 2.0 * M_PI * f0 / fs;
        const double c = std::cos(w0), alpha = std::sin(w0) / (2.0 * q);
        const double a0 = 1.0 + alpha;
        b0 = (float)(1.0 / a0); b1 = (float)(-2.0 * c / a0); b2 = b0;
        a1 = (float)(-2.0 * c / a0); a2 = (float)((1.0 - alpha) / a0);
        x1 = x2 = y1 = y2 = 0.0f;
    }
    /** Low-pass section (RBJ), for the deviation cascade. Q per section from the Butterworth
     *  table; three sections at 0.5176, 0.7071 and 1.9319 make a 6th-order response. */
    void designLp(double fs, double f0, double q) {
        if (!(fs > 0.0) || !(f0 > 0.0) || f0 >= fs * 0.5) { b0 = b1 = b2 = a1 = a2 = 0; return; }
        const double w0 = 2.0 * M_PI * f0 / fs;
        const double c = std::cos(w0), alpha = std::sin(w0) / (2.0 * q);
        const double a0 = 1.0 + alpha;
        b0 = (float)((1.0 - c) * 0.5 / a0);
        b1 = (float)((1.0 - c) / a0);
        b2 = b0;
        a1 = (float)(-2.0 * c / a0);
        a2 = (float)((1.0 - alpha) / a0);
        x1 = x2 = y1 = y2 = 0.0f;
    }
    /** High-pass section (RBJ) -- the NFM voice filter's CTCSS cut. Butterworth Q per section,
     *  as designLp. */
    void designHp(double fs, double f0, double q) {
        if (!(fs > 0.0) || !(f0 > 0.0) || f0 >= fs * 0.5) { b0 = b1 = b2 = a1 = a2 = 0; return; }
        const double w0 = 2.0 * M_PI * f0 / fs;
        const double c = std::cos(w0), alpha = std::sin(w0) / (2.0 * q);
        const double a0 = 1.0 + alpha;
        b0 = (float)((1.0 + c) * 0.5 / a0);
        b1 = (float)(-(1.0 + c) / a0);
        b2 = b0;
        a1 = (float)(-2.0 * c / a0);
        a2 = (float)((1.0 - alpha) / a0);
        x1 = x2 = y1 = y2 = 0.0f;
    }
    /** |H(e^{jw})|² of this section — for the noise integrals, computed once at design time. */
    double mag2(double w) const {
        const double c1 = std::cos(w), s1 = std::sin(w), c2 = std::cos(2 * w), s2 = std::sin(2 * w);
        const double nr = b0 + b1 * c1 + b2 * c2, ni = -(b1 * s1 + b2 * s2);
        const double dr = 1.0 + a1 * c1 + a2 * c2, di = -(a1 * s1 + a2 * s2);
        const double dd = dr * dr + di * di;
        return dd > 0.0 ? (nr * nr + ni * ni) / dd : 0.0;
    }
    inline float step(float x) {
        const float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x; y2 = y1; y1 = y;
        /* ★★★ NaN IN AN IIR IS PERMANENT. These are high-Q resonators (14 and 9, cascaded),
         *   and rapid retuning slams a step into them — big enough to overflow to inf, which
         *   becomes NaN, and NaN then propagates through the state FOR EVER. The filter
         *   never recovers, so the eye stayed blank and the deviation stayed at zero long
         *   after the signal was fine again (Stuart, 2026-09-14: "caused the eye to crash
         *   with rapid tuning").
         * ★★ The rest of this file already guards its filters this way — see the isfinite
         *   checks in NoiseBlanker and ImpulseBlanker. Mine did not, which is the whole bug:
         *   a state that can never clear itself needs a way out. */
        if (!std::isfinite(y)) { x1 = x2 = y1 = y2 = 0.0f; return 0.0f; }
        return y;
    }
};

#define VIBEDSP_HAS_MPXMEASURE 1   // ★ tests build against both sides of the 2026-09-29 change
// ── MpxMeasure — the Advanced RDS instrument's OWN receiver ─────────────────────────────────
/**
 * ★★★ WHY THE MEASUREMENTS HAVE THEIR OWN SIGNAL PATH (2026-09-29).
 *
 *  Every figure on the Advanced RDS panel — pilot deviation, RDS deviation (avg / peak / raw),
 *  RDS-to-pilot phase / coherence / drift, MPX S/N, multipath, the composite eye and the MPX
 *  deviation meter — used to be read off the LISTENER's demodulator. That path is built for
 *  LISTENING: its channel filter follows the passband the listener chose (and AUTO BANDWIDTH
 *  narrows it further), and its decimation cascade is planned per capture rate, each plan with its
 *  own roll-off. So a transmitter constant moved when the listener moved a slider. Onfliner proved
 *  it with his own transmitter set to a KNOWN 3.0 kHz of RDS (Airspy, 2026-09-29):
 *
 *        ±100 kHz @ 3 MS/s  RDS 2.7   pilot 6.6        ±100 kHz @ 6 MS/s  RDS 2.8   pilot 6.5
 *        ±150 kHz @ 3 MS/s  RDS 3.0   pilot 5.9-6.6    ±125 kHz @ 6 MS/s  RDS 2.8   pilot 5.7-6.3
 *
 *  ★★ THREE LOSSES, ALL IN THE LISTENER'S CHAIN, ALL MEASURED (vibeserver/test-mpx-measure.cpp):
 *     1. the channel filter clips the outer FM sidebands, which carry the TOP of the multiplex —
 *        57 kHz RDS most, the 19 kHz pilot a little;
 *     2. the early anti-alias stages are designed with their −6 dB point AT the channel edge and an
 *        enormous transition, so the passband is not flat — it droops from DC upward, by an amount
 *        that depends on the plan the capture rate produced;
 *     3. the discriminator itself: a phase difference per sample is the frequency AVERAGED over one
 *        sample, a sinc(f/fs) response — 6 % at 57 kHz on a 300 kHz channel, 23 % at 150 kHz. The
 *        channel rate follows the passband AND the capture rate, so this moved too.
 *     The constant kRdsChainGain (1.205) was the calibrated sum of these at ONE configuration — the
 *     honest note beside it said so ("measured at ONE IF width … re-measure across widths").
 *
 *  ★★★ SO: A FIXED INSTRUMENT. The same post-NCO baseband the listener's cascade starts from —
 *     BEFORE any passband filter — is resampled to ONE complex rate (kChanRate, 384 kS/s) through
 *     ONE flat channel filter (flat to ±150 kHz, rejecting from ±200 kHz), demodulated by its own
 *     discriminator whose sinc is equalised exactly, and decimated to ONE MPX rate (kMpxRate,
 *     192 kS/s) for the meters. Nothing about it depends on the listener's passband, auto
 *     bandwidth, IMS or the capture rate, so no reading can either.
 *  ★★ MEASUREMENT ONLY. The RDS DECODER (PS, RadioText, AF, groups, the constellation, BER) and the
 *     audio stay on the listener's filters exactly as they were: widening the channel the decoder
 *     uses was MEASURED to cost 10 dB of RDS SNR on an Airspy (+36.5 → +26.5 dB, 2026-07-27 — FM's
 *     noise triangle puts noise up as f² at 57 kHz). Amplitude is what a deviation reading needs;
 *     SNR is what decoding needs; they want opposite filters, so they get separate ones.
 *  ★★ THE RATES. 384 kS/s complex holds ±150 kHz with room for the 150→200 kHz transition, and
 *     every alias of what the filter passes lands outside ±184 kHz — never in the band measured.
 *     ±150 kHz covers Carson's bandwidth for 75 kHz deviation of a 60 kHz multiplex (±135 kHz).
 *     192 kS/s real holds the multiplex to 85 kHz flat: RDS to 59.4 kHz, the RDS guard at 63 kHz,
 *     the deviation meter's noise guard at 80 kHz. The MPX spectrum (0-100 kHz) is taken at 384k.
 *  ★ RUNS ONLY WHILE SOMEBODY HAS ADVANCED RDS OPEN, on its own thread (`vibe-mpx`) at DECODER
 *    priority — the bottom of Network > Audio > Spectrum > Decoders. The DSP thread's only cost is
 *    a copy of each block; if the instrument falls behind, a block is DROPPED and the deviation
 *    window that straddles the gap is discarded. Audio never waits for a measurement.
 */
class MpxMeasure {
public:
    static constexpr double kChanRate = 384000.0;   // complex channel — see the note above
    static constexpr double kMpxRate  = 192000.0;   // real multiplex for the meters
    static constexpr double kPassHz   = 150000.0;   // channel flat to here…
    static constexpr double kStopHz   = 200000.0;   // …and rejecting from here
    static constexpr int kMpxFft = 1024, kMpxBins = 128;
    static constexpr double kMpxSpanHz = 100000.0;
    static constexpr int kEyeWMax = 96, kEyeH = 48, kEyeBands = 3;

    MpxMeasure() = default;
    ~MpxMeasure();
    MpxMeasure(const MpxMeasure&) = delete;
    MpxMeasure& operator=(const MpxMeasure&) = delete;

    /** Set the input rate. Stops the worker first; safe from the feeding thread. Cheap: the chain
     *  itself is designed by build(), on first use. */
    void configure(double inRate);
    /** Design the chain now (normally the first processed block does it, on the worker). Tests
     *  call it before reading channelGain()/mpxGain(). */
    void build();
    double inRate() const { return inRate_; }
    /** The channel rate actually produced — kChanRate to within a few ppm when the input rate is
     *  not a tidy multiple (the rational resampler's L is capped). Diagnostics and tests. */
    double chanRate() const { return rc_; }

    /** ★ The feeding side. `iq` is the post-NCO baseband at inRate, the station at DC. A block the
     *  worker cannot take is dropped (never waited for) unless setBlocking(true). `gen` changes on
     *  every retune / reset — the worker restarts its state when it sees a new one. */
    void feed(const cf32* iq, int n, unsigned gen, bool gap = false);
    /** ★ Run inline on the caller's thread instead of on `vibe-mpx` — deterministic, for tests. */
    void setThreaded(bool on) { threadedWant_ = on; }
    /** ★ Wait for room rather than drop. The benchmark needs it: fed faster than real time, a
     *  dropping worker would score a fraction of its true cost. Never on a live server. */
    void setBlocking(bool on) { blocking_.store(on, std::memory_order_relaxed); }
    /** Stop the worker and wait for it. Idempotent. */
    void stop();
    /** Blocks dropped because the worker was behind — the priority rule doing its job, counted. */
    unsigned dropped() const { return dropped_.load(std::memory_order_relaxed); }
    /** Holes the worker has seen (its own drops, and holes upstream of the pipeline). Tests. */
    unsigned gapsSeen() const { return gapsSeen_; }
    /** ★ CHARACTERISATION — the designed responses, evaluated from the actual taps (tests + the
     *  report): |H| of the whole complex front end at `hz` from the carrier, and of the multiplex
     *  path (discriminator sinc x the 2:1 equaliser) at baseband `hz`. 1.0 = flat. */
    double channelGain(double hz) const;
    double mpxGain(double hz) const;

    /** The published figures. Scalars are refreshed every processed chunk; the eye grids and the
     *  MPX spectrum at the panel's 6 Hz, with `gridSeq` bumped each time. */
    struct Out {
        bool  valid = false;             // anything measured since the last restart
        float pilotKHz = 0.0f;
        float rdsAvgKHz = -1.0f, rdsPeakKHz = -1.0f, rdsRawKHz = -1.0f;
        float phaseDeg = -1.0f, coherence = 0.0f, driftDegPerSec = 0.0f;
        float phaseSignedDeg = -999.0f;  // ★ the same, signed (−90, +90]; −999 = none
        /** ★ LEFT and RIGHT peak deviation, kHz — what each channel alone puts on the carrier, the robust peak of
         *  the last second (2026-10-10, Stuart: L/R meters, "especially useful on distorted stations"). −1 = none
         *  (not tracking a pilot: no stereo to split). See MpxMeasure::lrMeter_. */
        float lDevKHz = -1.0f, rDevKHz = -1.0f;
        float lrNoiseKHz = 0.0f;   // σ_L the L/R figures had removed (bench only)
        float eyeDevKHz = 0.0f, eyeBandKHz[3] = { 0, 0, 0 };
        float mpxDevKHz = 0.0f, mpxDevAvgKHz = 0.0f, mpxDevHoldKHz = 0.0f, mpxDevNoiseKHz = 0.0f;
        float mpxPowerDb = 0.0f, mpxPowerSecs = 0.0f;   // BS.412 — see devWinP_
        float snrDb = 0.0f; bool snrOk = false;
        float multipath = 0.0f; bool multipathOk = false;
        float multipathRaw = 0.0f;       // before the noise floor is removed — for re-deriving kMpDepth
        unsigned gridSeq = 0;
    };
    /** Copy the latest figures. The grids are copied only when `gridSeq` differs from `haveSeq`
     *  (then updated) — they are 14 kB and change six times a second. */
    void snapshot(Out& o, std::vector<unsigned char>* eye3, int& eyeW, std::vector<float>* mpx,
                  unsigned& haveSeq);

    /** The measurement demod's RDS guard-band noise correction (see RdsDemod::setNoiseCorrection). */
    void setNoiseCorrection(bool on) { noiseCorr_.store(on, std::memory_order_relaxed); }

private:
    // ── the worker ──
    static constexpr int kQ = 6;                     // blocks in flight; a full queue DROPS
    /** ★ The least a queued block may hold, in seconds — the feeder accumulates the radio's blocks to
     *  this first, so kQ means time and not a callback count (see feed()). */
    static constexpr double kMinBlockSec = 0.02;
    std::thread thr_;
    std::mutex qM_;
    std::condition_variable qCv_, qIdleCv_;
    std::vector<cf32> q_[kQ];
    int  qN_[kQ] = {};
    unsigned qGen_[kQ] = {};
    bool qGap_[kQ] = {};
    int  qHead_ = 0, qCount_ = 0;
    bool qStop_ = false, running_ = false, threadedWant_ = true;
    bool gapPending_ = false;                        // a block was dropped before the next one queued
    bool draining_ = false;                          // dropping until the queue is half empty — see feed()
    std::atomic<bool> blocking_{false};
    std::atomic<unsigned> dropped_{0};
    std::vector<cf32> work_;
    unsigned spareGen_ = 0;                          // the measurement spare_ is accumulating for
    bool spareGap_ = false;                          // spare_ begins just after a hole
    void enqueue_();                                 // spare_ -> the queue (or dropped); feeder side
    void startWorker_();
    void process_(const cf32* iq, int n, unsigned gen, bool gap);   // worker (or inline) side

    // ── front end: capture rate -> kChanRate ──
    double inRate_ = 0.0, fs1_ = 0.0, rc_ = 0.0;
    bool built_ = false;
    /** ★★ THE INSTRUMENT'S OWN DECIMATING FIR — FirDecimator / RealFir's exact arithmetic, two
     *  outputs per pass so each tap is loaded once for both (dotCplx2 / dotReal2 in
     *  simd_internal.h). Bit-identical output, so no figure and no calibration can move; it exists
     *  only because this path is load-bound on the A53. See mpxmeasure.cpp. */
    template <typename T> struct PairDec {
        PairDec(const std::vector<float>& taps, int decim);
        int process(const T* in, int n, T* out);
        int decim() const { return D_; }
        int taps() const { return K_; }
        int maxOut(int n) const { return n / D_ + 1; }
        void reset();
        std::vector<float> rtaps_;                   // reversed taps
        std::vector<T> buf_;                         // [K-1 history][block]
        int D_, phase_, K_;
    };
    std::vector<std::unique_ptr<PairDec<cf32>>> decs_;
    // Complex rational resampler (L up, M down) whose prototype IS the flat channel filter.
    int rsL_ = 1, rsM_ = 1, rsK_ = 1;                // K taps per polyphase branch
    std::vector<float> rsTaps_;                      // L branches x K, reversed per branch
    std::vector<cf32> rsBuf_;                        // [K-1 history][block]
    long long rsT_ = 0;                              // next output, in 1/L input samples, from block start
    std::vector<cf32> fe0_, fe1_, chanQ_;            // ping-pong + the channel samples awaiting a chunk
    int resample_(const cf32* in, int n, std::vector<cf32>& out);

    // ── back end, per fixed chunk ──
    static constexpr int kChunk = 3840;              // 10 ms at 384 kS/s — every smoother's clock
    unsigned gen_ = ~0u;
    std::atomic<bool> noiseCorr_{true};
    FmDemod fm_{1.0f};
    DcBlocker dc_;
    std::unique_ptr<PairDec<float>> dec2_;           // 384k -> 192k, with the discriminator's sinc undone
    std::vector<float> dec2Taps_, rsProto_;          // kept for channelGain()/mpxGain()
    std::vector<std::pair<std::vector<float>, double>> stageTaps_;   // each integer stage + its input rate
    std::vector<float> sincDbCorr_;                  // per MPX-FFT bin, the same correction in dB
    std::vector<float> mpx384_, mpx_, lmr_, ref57_, ref57q_, bitClk_, lmrQ_;
    StereoPLL pll_;
    /** ★ The gear shift (see reset_ / process_): seconds tracked on the wide loop, and whether it has narrowed. */
    double pllTrackedSec_ = 0.0;
    bool   pllNarrow_ = false;
    RdsDemod rds_;
    MpxNoiseMeter noise_;
    // ★★★ 12-11 the upper gap (60–72 kHz — MpxUpperGap): MPX S/N takes the lower of the two noises, f² slope out (noiseHiCal_)
    MpxNoiseMeter noiseHi_;
    double noiseHiCal_ = 1.0;
    MultipathMeter multipath_;
    float snrDb_ = 99.0f; bool snrOk_ = false;
    float multipathCorr_ = 0.0f; bool multipathOk_ = false;
    bool  winTainted_ = false;                       // the current deviation window saw a dropped block
    bool  gridsReady_ = false;                       // the eye maintenance ran this chunk: publish grids
    double extSettle_ = 0.0;                         // seconds tracked before the panel window opens
    int   mpxSkip_ = 0;                              // samples to rest before the next MPX spectrum
    std::vector<cf32> feOut_, spare_;                // resampler output; the feeder's copy buffer
    /* ★★★ THE MULTIPATH METER'S NOISE FLOOR, FOR THIS PATH. The envelope of a noisy signal wobbles
     *  with no reflection at all, and how much depends on how much noise the CHANNEL admits — so the
     *  listener's table (measured on its own, narrower channel) does not transfer. Re-measured the
     *  same way, on this path: FM plus white noise, NO echo, depth read against the S/N it reports
     *  (test-mpx-measure --multipath). Re-read it whenever kPassHz/kStopHz change.
     *  ★ Measured 2026-09-29 at 3 MS/s (the path is the same at every rate): the S/N meter's clean
     *    ceiling is 36.0 dB here (34.3 on the listener's path), and past about −2 dB the pilot is
     *    gone and the depth saturates near 0.214 (0.241 on the listener's narrower channel). */
    static constexpr int kMpN = 8;
    static constexpr float kMpSnr[kMpN]   = { 36.0f, 34.2f, 30.5f, 25.4f, 19.5f, 10.5f, 0.7f, -15.0f };
    static constexpr float kMpDepth[kMpN] = { 0.0001f, 0.023f, 0.052f, 0.095f, 0.126f, 0.157f, 0.185f, 0.214f };
    void reset_();
    void chunk_(const cf32* ch, int n);
    void eyeAndDeviation_(const float* x, int n, bool hold);
    /* ★ L/R meters (lrMeter_): mono and L-R through steep 15 kHz low-passes (8th-order Butterworth — the pilot 33 dB
     *  down), L = M + S, R = M − S in composite units ×75 = kHz. Each 50 ms window's 99.5th percentile (a histogram,
     *  0–150 kHz in 0.5 kHz bins), the last second's highest window published. */
    void lrMeter_(const float* x, const float* lmr, const float* lmrQ, int n, bool hold);
    /* ★★ A LINEAR-PHASE FIR, NOT AN IIR (2026-10-10). The 8th-order Butterworth (+ a 19 kHz trap) read sine tones to 0.6 %
     *  but a hard-clipped, 15 kHz band-limited programme +11.5 % HIGH: its phase near the corner re-shapes an already
     *  band-limited waveform and adds overshoot that was never transmitted — Heart read L = R = 74 kHz under a 74 kHz
     *  total (Stuart's screenshot). A symmetric FIR adds none: flat to 15 kHz, ≥ 60 dB down by 18.5 kHz (the pilot gone
     *  with no trap), evaluated on every 2nd sample (96 kHz). */
    std::vector<float> lrTaps_, lrHistM_, lrHistS_, lrHistQ_;
    int lrPos_ = 0, lrPhase_ = 0;
    double lrFs_ = 0.0;
    int lrWinN_ = 0, lrWinCnt_ = 0;
    std::vector<uint32_t> lrHist_[2];
    std::vector<float> lrWinPk_[2];      // the last 20 windows (1 s), per channel
    int lrWinHead_ = 0, lrWinFill_ = 0;
    float lrPub_[2] = { -1.0f, -1.0f };
    /** ★★★ THE L/R NOISE, MEASURED, NOT GUESSED (2026-10-10). Stuart: on a weaker station (Flex, 96.1) L 96 / R 90 under an
     *  84 kHz total — impossible, since each channel's share of the carrier is part of the total. The deviation figure takes
     *  its noise out ("4 kHz noise removed"); these took none, and they carry MORE: L = M + S, and S is the 38 kHz
     *  subcarrier brought down to audio, so it holds FM's triangular (∝ f²) noise from 23–53 kHz.
     *  ★★ WHY NOT THE DEVIATION'S 80 kHz GUARD BAND. Scaled by the f² law it predicted σ_L 3.1 kHz on a recording of Flex;
     *     the excess needed ~6. The real channel is not flat out at 80 kHz, so that band under-reads what sits at 38.
     *  ★★★ SO IT IS MEASURED WHERE IT LIVES: THE QUADRATURE OF THE 38 kHz SUBCARRIER. A broadcast's L−R is all in phase with
     *     the pilot; the detector at 90° (StereoPLL lmrQ) therefore carries only noise and distortion, folded from both sides
     *     of 38 kHz exactly as they fold into L−R. Through the SAME FIR (the pilot lands at 19 kHz there and only the FIR's
     *     60 dB keeps it out), evaluated on every 8th output — a power needs no more — and any programme leaking in through a
     *     small carrier phase error regressed out against the in-phase output, so a clean wide-stereo station is not
     *     mistaken for a noisy one. σ²_L = σ²_S (1 + K_M/K_S), the main channel's small share from the f² law (lrNoiseKM_).
     *  ★ The removal is fitted on the bench for THIS statistic (see kLrNoiseA/B/C in mpxmeasure.cpp: the lift is a function of σ/A, solved for A). */
    double lrNoiseKM_ = 0.0;             // K_M / K_S for this FIR — the main channel's noise as a share of the subcarrier's
    int lrQPhase_ = 0;                   // every 8th evaluated sample feeds the quadrature power
    double lrQQ_ = 0.0, lrQI_ = 0.0, lrII_ = 0.0; int lrQN_ = 0;   // this window's sums
    double lrSigS2_ = -1.0;              // σ²_S, smoothed over ~1 s (−1 = none yet)
    float lrSigKHz_ = 0.0f;              // σ_L last used, kHz — for the bench (Out::lrNoiseKHz), not the wire
    /** ★★★ CHUNKS LEFT IN THE HOLD AFTER A HOLE. A dropped block splices two stretches of signal
     *  that were never adjacent: the carrier phase jumps, the discriminator emits a spike up to half
     *  the sample rate, and every filter rings with it. Measured through, that spike was a WRONG
     *  figure, not a late one — the S/N and multipath smoothers attack fast and decay slowly, so one
     *  splice read as a dip in S/N and a burst of multipath for a second or more, and the pilot
     *  loop's slip dented the deviation and phase. So for kGapHoldSec after a hole every filter and
     *  the pilot loop keep running (to flush it) while nothing accumulates and nothing is published:
     *  the panel shows the figures from before the hole, a little late.
     *  ★ 60 ms, MEASURED (test-mpx-measure, holes in the stream): with the pilot loop's own lock
     *    metric held for 40 ms (StereoPLL::noteGap) every figure matches the hole-free run from
     *    20 ms up; without that, the pilot needed 250 ms. Longer costs availability for nothing —
     *    a worker dropping a third of its blocks must still publish. */
    static constexpr double kGapHoldSec = 0.06;
    int   holdChunks_ = 0;
    unsigned gapsSeen_ = 0;
    void mpxSpectrum_(const float* x384, int n);
    void panelAverage_(double dt);
    void publish_(bool grids);

    // ── published ──
    std::mutex outM_;
    Out out_;
    std::vector<unsigned char> pubEye_[3];
    std::vector<float> pubMpx_;

    /* ════ Everything below MOVED HERE UNCHANGED from RxPipeline (2026-09-29) — the eye, the MPX
     *  deviation meter, the panel's 1.5 s averages and the MPX spectrum. Their notes still say
     *  "chFs_" and "demodBuf_" in places: read those as this class's kMpxRate and multiplex. ════ */
    // ── The composite eye (see Callbacks::RdsExt::eye) ──────────────────────────────────────
    /** ★★★ 96x48 PER COMPONENT — RESOLUTION IS LIMITED BY THE WIRE, NOT THE CPU.
     *  Stuart, 2026-09-13: "you could increase the resolution if you wanted, it will use less CPU
     *  than DAB which the Xcover can handle with ease" — correct, and the eye measured 0.3 % of a
     *  core for one band. What actually constrained it was BYTES: this shares a socket with the
     *  spectrum stream, and 96x48x3 sent raw would be ~83 KB/s against the waterfall's own needs.
     *  ★★ So the grids are RUN-LENGTH ENCODED instead of shrunk. An eye grid is mostly empty, so
     *  the zeros compress hard and the picture is paid for out of the empty space rather than out
     *  of its own detail. See the encoder in local_sdr_shim.cpp. */
    /** ★★★ THE GRID IS 96 COLUMNS, FIXED — AND IT WAS BRIEFLY SIZED TO THE CHANNEL RATE, WHICH
     *  WAS A MISTAKE (5.5.7/5.5.8). The reasoning was that a sweep spans two pilot cycles and so
     *  carries only chFs_/9500 samples (~32 on a 300 kHz channel), and that asking for more columns
     *  than that leaves most of them empty. That is true of ONE sweep and irrelevant to the plot: it
     *  is a persistence display, ~14000 sweeps fall inside its 1.5 s window, and the sample phase
     *  drifts across every column because chFs_ is not a multiple of 9.5 kHz. What the sizing
     *  actually did was cut the grid to 30 columns on both the RSP1A and the V4, painting the
     *  pilot as eight fat blocks per cycle — Stuart, 2026-09-14: "composite eye is now really low
     *  resolution". Measured on the wire, not inferred: eyeW=30 from both boxes.
     *  ★★ RESOLUTION NOW COMES FROM SPLATTING, NOT FROM MORE CELLS. Each sample is deposited into
     *  the four cells around its exact (x, y) with bilinear weights, so the grid carries sub-cell
     *  position and the client's bilinear upscale reconstructs a smooth trace from it. Four adds
     *  per band per sample instead of one; measured, not guessed — see bench_eye.
     *  ★ kEyeWMax bounds the allocation; eyeW_ is what is sent, and the wire carries it. */
    // (kEyeWMax / kEyeH are declared in the public section — the pipeline sizes its copies by them.)
    int eyeW_ = kEyeWMax;
    /** ★★★ THE EYE IS SPLIT INTO ITS THREE COHERENT COMPONENTS so the plot can be drawn in three
     *  colours ADDITIVELY — the same composite picture as before, with the colour saying what is
     *  making each part of it. Stuart, 2026-09-13: "so it looks the same as it does now, just made
     *  up of the 3 component colours", and "if you see little green speckles you know the RDS is
     *  getting scattered, but a strong amber line is good stereo and a strong red line is good
     *  pilot". That is the real value: one plot, three simultaneous verdicts.
     *  ★ Index 0 = pilot (19 kHz), 1 = stereo L-R (38 kHz), 2 = RDS (57 kHz). */
    // (kEyeBands: public, above.)
    std::vector<float>         eyeAcc_[kEyeBands];   // intensity, decayed each block = persistence
    std::vector<unsigned char> eyeOut_[kEyeBands];   // the same grids scaled to 0..255 for the wire
    float                      eyePeak_ = 0.0f;      // ONE peak for all three: they share an axis
    float                      eyeBmxSm_[kEyeBands] = { 0.0f, 0.0f, 0.0f };   // smoothed brightness reference per band
    /** ★★★ EACH BAND ON ITS OWN VERTICAL SCALE, STRENGTH IN THE BRIGHTNESS. A shared axis drew
     *  whichever component was loudest at full height and squashed the rest into the centre —
     *  on a strong-stereo station the pilot was a near-white line and the RDS invisible.
     *  Stuart, 2026-09-14: "keep the box and zoom level the same size then make the waveform
     *  grow to the edge of the box and then increase the intensity so it indicates the
     *  strength, that way it will also preserve the pilot view". So each band tracks its own
     *  peak (2 s decay) and fills the box with it; its brightness is scaled by its strength
     *  relative to the strongest band, floored so a weak one stays readable. */
    float                      eyeBandPk_[kEyeBands] = { 0.0f, 0.0f, 0.0f };   // per-band peak, decayed in time
    float                      eyeHpGain_[kEyeBands] = { 1.0f, 1.0f, 1.0f };   // |H_hp| at 19/38/57 kHz, to report true kHz
    /** ★★★ THE GRID WORK IS A DISPLAY COST, NOT AN AUDIO COST — DO IT AT THE FRAME RATE.
     *  Accumulating samples has to happen every block, but DECAYING, scanning for the maximum and
     *  converting to bytes are needed once per frame SENT. Doing all three every audio block over
     *  13824 cells took a listener to 110 % of a core and dropped audio (Stuart, 2026-09-13) —
     *  about twenty-five times the work required. This counts samples so the maintenance runs at
     *  ~12 Hz, comfortably ahead of the 6 Hz the frames actually go out at. */
    double                     eyeSince_ = 0.0;      // samples since the last grid maintenance
    /** ★★★ THREE FIGURES FROM ONE 50 ms WINDOW ARRAY — PEAK, AVERAGE, HOLD. A modulation monitor,
     *  not a sample of whatever the last block happened to contain.
     *
     *  ★★★ THE HISTORY MATTERS, BECAUSE THIS NOTE ITSELF WAS THE BUG. It first shipped with one
     *  value driving both the bar and the hold, and on speech it swung 39 -> 74 kHz syllable to
     *  syllable, which is unreadable (Stuart, 2026-09-13: "going up and down like a yoyo ... looks
     *  like it needs the same smoothing as the rest of the box"). The fix made mpxDevSm_ a
     *  SYMMETRIC 1.5 s average — and THIS COMMENT WAS NOT UPDATED. It went on claiming a fast
     *  attack for weeks, so every audit of the source concluded the meter was already a peak
     *  meter and looked elsewhere, while an average was being published as peak deviation. It
     *  took two outside testers contradicting each other to find it (2026-09-25): within 1 kHz of
     *  MPX Tool on processed programme, ~half the true peak on classical and speech. Both reports
     *  were correct; only the averaging explains both. ★ ONE RULE, TWO READERS — and here the
     *  stale reader was the DESIGN NOTE. If you change the ballistics, change these lines.
     *
     *  ★★ mpxDevSm_  — the BAR. Instant attack, ~0.9 s decay. A true peak: a peak that arrives is
     *     published at once. Movement here is information, and a bar is readable while it moves
     *     because you read its extent.
     *  ★★ mpxDevAvg_ — the STEADY figure beside it. The 1.5 s symmetric average, on the same clock
     *     as pilotDev, rdsDev and the eye, so the panel can still be read together
     *     [[panel_readouts_need_one_clock]]. This is the number Stuart asked for and the one
     *     tgcfabian validated against MPX Tool; it is relabelled here, never removed.
     *  ★★ mpxDevHold_ — the DIGITS. Instant attack, then a 3 s DWELL: FLAT between steps, never a
     *     decay. Stuart, 2026-09-25: "if it is bouncing up and down like a yoyo then the number
     *     looks like a stopwatch, how do you read that?" — and, of the first attempt at this,
     *     "deviation now changes far too quick I cannot see it to read it". An exponential decay
     *     IS a continuously changing number, repainted at the frame rate; only a dwell holds.
     *     ★ A peak HIGHER than the displayed figure still appears at once — an overmodulation
     *       that waited 3 s would be the one failure this instrument must not have.
     *
     *  ★ PIRA's analysers take a 50 ms window 20x/s and publish MAX, AVE and MIN. Our window is
     *    already exactly theirs; we simply used to publish the AVE alone. */
    /** ★★★ AND IT MUST BE BAND-LIMITED FIRST. Taking the peak of the raw demodulator output
     *  across the WHOLE channel counts everything above the composite — noise and filter ringing
     *  — as deviation, which inflates it badly: Heart 96.6 at 59 dB SNR and 32 dB MPX S/N read
     *  "106 kHz peak, OVERMODULATED" when nothing legitimate can exceed 75 (Stuart, 2026-09-13).
     *  The PILOT reads correctly at the same moment because it is measured COHERENTLY and
     *  ignores noise; a broadband peak cannot. Three cascaded one-poles at 110 kHz keep the
     *  composite and drop what is above it. */
    double                     mpxDevSettle_ = 0.0;  // seconds since retune; the transient is not the station
    float                      mpxDevSm_ = 0.0f;     // the BAR, a true peak — see RdsExt::mpxDevKHz
    float                      mpxDevAvg_ = 0.0f;    // the steady figure beside it — RdsExt::mpxDevAvgKHz
    float                      mpxDevHold_ = 0.0f;   // the DIGITS — a DWELLING peak hold, RdsExt::mpxDevHoldKHz
    /** ★★ The dwell's own accumulator and clock. The displayed hold is the maximum of the window
     *  that just closed, held FLAT until the next one closes — a DECAYING "hold" is a number that
     *  cannot be read (see the dwell note in pipeline.cpp). */
    float                      mpxDevDwellMax_ = 0.0f;
    double                     mpxDevDwellT_ = 0.0;

    /** ★★★ TWO SECTIONS PER BAND, NOT ONE. A single 2-pole band-pass wide enough for the L-R
     *  sidebands (23-53 kHz) has skirts gentle enough to pass a great deal of the 19 kHz PILOT,
     *  so the stereo trace drew the pilot's own sine and the two colours added to white — the
     *  plot looked like one bleached waveform instead of three components (seen on air,
     *  2026-09-13). Cascading a second section steepens the skirts and separates them, which is
     *  the entire point of colouring the bands in the first place. Six biquads at the channel
     *  rate is nothing next to the FFT beside it. */
    EyeBiquad eyeBand_[kEyeBands][2];
    double    eyeBandFs_ = 0.0;                      // what they were designed for
    /** ★★★ 6th-ORDER BUTTERWORTH AT 66 kHz, NOT THREE ONE-POLES AT 110. The one-poles were
     *  −1.5 dB at 38 kHz and −2.7 dB at 53 — they shaved the L−R sidebands off the peak they
     *  were measuring — while passing 1.2–1.9x the noise power of an ideal 66 kHz wall (computed
     *  against FM's triangular noise spectrum, 2026-09-14). Three biquads are flat to −0.3 dB at
     *  53 kHz and pass 1.1x. 66 kHz is what MPXtool measures with, so the two agree by design. */
    EyeBiquad mpxLp_[3];
    double    mpxLpFs_ = 0.0;                        // what mpxLp_ and mpxGuard_ were designed for
    /** ★★★ THE STATISTIC IS THE MAXIMUM OVER A FIXED 50 ms WINDOW, NOT OVER WHATEVER BLOCK THE
     *  RADIO HANDED US. It was the per-block maximum, and the block is the radio's business:
     *  168 samples from an RTL at 2.4 MS/s, something else again from an SDRplay. Simulated on the
     *  same 75 kHz composite, an average of 10 ms maxima reads 63 kHz and an average of
     *  168-sample maxima reads 55 — two radios on one station gave two answers, and neither was
     *  the deviation. A window measured in TIME is the same instrument on every radio. */
    int    devWinN_   = 0;                           // samples per window (chFs_ * 0.05)
    int    devWinCnt_ = 0;
    /** ★★★ THE 99.97th PERCENTILE OF |LP| IN THE WINDOW, NOT ITS MAXIMUM. Below the FM threshold
     *  the discriminator's noise stops being Gaussian and becomes CLICKS — a 2π phase slip is a
     *  spike of most of full scale, a few samples wide after the 66 kHz low-pass — and a maximum
     *  reports the tallest click in the window as deviation, which no noise-power subtraction can
     *  undo (bench: +17 kHz left at 7 dB in-channel CNR with the max). Ignoring the top 0.03 % of
     *  samples — 5 of a 50 ms window — drops a few clicks per window and nothing else: a
     *  processed composite sits at its peak for far more than that. Bench, spiky multi-tone:
     *  +2.1/+3.6/+8.5 kHz at 13/9/7 dB in-channel CNR against the max's +2.5/+6.7/+17, for
     *  4 kHz under the max on a clean spiky signal and ~0 on a processed one. Skipping 0.1 %
     *  held to +1.9 at 9 dB but sat 8 kHz under the max, which would move tgcfabian's six exact
     *  stations. A 512-bin histogram of |x| makes it one increment per sample and a short walk
     *  per window. */
    static constexpr int kDevHistN = 512;            // bins over 0..1.28 of full scale (0.19 kHz each)
    std::vector<uint32_t> devHist_;                  // the window's histogram of |LP(x)|
    double devWinGp_  = 0.0;                         // running guard-band power in this window
    /** ★★★ MPX POWER (ITU-R BS.412) — the mean POWER of the whole composite over a rolling 60 s, in dB
     *  against a sine of ±19 kHz peak deviation (0 dBr). Asked for 2026-10-02 as a second figure to set
     *  against MPXtool's "Power" column: a peak can disagree for reasons of detector ballistics, an
     *  average power cannot, so if both agree the scale is right.
     *  ★ Measured on `d` — the same 66 kHz-band-limited composite the deviation meter reads — so it is the
     *    COMPLETE multiplex as BS.412 defines it: audio, pilot, L−R and RDS (57 kHz is inside the band).
     *    SCA above 66 kHz is not, which on a broadcast station is nothing.
     *  ★ Power is ADDITIVE, so the measured noise power (σ² in the same band, see mpxDevNoise_) is simply
     *    subtracted — unless the guard band holds a neighbour, the same verdict the deviation uses.
     *  ★ A TRUE rolling mean: one slot per 50 ms window (Σd²/n and its duration), 1200 slots = 60 s.
     *    A held, tainted or settling window is not a slot. Published from 5 s in, with the seconds it
     *    covers, so "(24 s)" says how much of the minute is behind the number. */
    double devWinP_   = 0.0;                         // Σ d² in this window
    static constexpr int kPowSlots = 1200;
    std::vector<float> powMean_, powDt_;             // per-window mean power and its duration
    int    powHead_ = 0, powN_ = 0;
    double powSumPdt_ = 0.0, powSumDt_ = 0.0;        // Σ mean·dt and Σ dt over the slots held
    float  mpxPowerDb_ = 0.0f, mpxPowerSecs_ = 0.0f; // what publish_ hands out (secs 0 = none yet)
    /** ★★★ THE NOISE IS MEASURED, THEN REMOVED IN QUADRATURE. The maximum of signal+noise is
     *  biased high, and tgcfabian's 12-station MPXtool dataset showed the bias tracking received
     *  level: exact above −60 dBFS, +19 and +24 kHz at −70 — two compliant stations reported as
     *  overmodulated. Simulated with the real statistic the bias fits sqrt(P² + (c·σ)²) − P with
     *  c ≈ 4.5 across processing styles and S/N, NOT a linear c·σ (it grows with σ²; at 0.75 kHz
     *  rms it is 0.1 kHz, at 7.5 it is 11).
     *  ★★ σ comes from a GUARD BAND at 80 kHz where nothing is broadcast, folded through the
     *  triangular (∝ f²) noise law and both filters' responses: σ² = P_guard · K / G, where K and
     *  G are ∫ f²|H|² df for the measurement low-pass and the guard band-pass, computed
     *  numerically from the digital filters at design time. No fitted constant except c. */
    EyeBiquad mpxGuard_[3];                          // band-pass at 80 kHz, Q 12, three sections
    float  devNoiseK_  = 0.0f;                       // K/G — 0 when the guard band is off the channel
    float  mpxNoiseSm_ = 0.0f;                       // guard power, smoothed on the panel's clock
    float  mpxDevNoise_ = 0.0f;                      // σ in the measurement band, ±1 = ±75 kHz
    float  mpxDevOut_  = 0.0f;                       // the corrected PEAK the wire gets (the bar)
    float  mpxDevAvgOut_ = 0.0f;                     // the corrected AVERAGE the wire gets (beside it)
    // ★★★ THE EYE IS TAKEN ABOVE THE AUDIO. L+R has no fixed relationship to the pilot, so
    //     folding the FULL composite onto the pilot phase smears the audio into a featureless
    //     band and buries the three things that ARE coherent with the trigger — the 19 kHz
    //     pilot, the 38 kHz L-R sidebands and 57 kHz RDS. Three cascaded one-pole high-passes
    //     at 15 kHz leave the pilot at about half amplitude while cutting 5 kHz audio by 30x,
    //     which is what turns the band back into a braid. DISPLAY ONLY: this filters a copy,
    //     never demodBuf_, so audio and every other measurement are untouched.
    float eyeHpA_ = 0.0f;                          // one-pole coefficient for the cascade
    float eyeHp1_ = 0.0f, eyeHp2_ = 0.0f, eyeHp3_ = 0.0f;   // the three low-pass states
    // ★ No filtered copy any more: high-pass, bands, deviation and fold run in ONE pass per
    //   sample (see the eye block in pipeline.cpp) — five sweeps over the block became one.

    /* ★ The advanced-RDS panel's common observation window — see the note where these are
     *   filled. Every scalar the panel shows is averaged over the same 1.5 s so that one frame
     *   describes one interval rather than a mosaic of several. */
    bool  extAvgInit_  = false;
    float extPilotDev_ = 0.0f;
    float extRdsDev_   = 0.0f;
    /* ★ The uncorrected twin of extRdsDev_, same coefficient, same sentinel — the control arm
     *  for the 16 % deficit. See RdsDemod::rdsDeviationRawKHz(). Diagnostic only. */
    float extRdsDevRaw_ = 0.0f;
    float extCoh_      = 0.0f;
    float extDrift_    = 0.0f;
    int   extRdsBad_   = 0;   // consecutive unmeasurable RDS ticks

    // MPX spectrum for the Advanced RDS panel. Only computed while somebody is looking at
    // it — an extra FFT per block otherwise buys nothing.
    std::unique_ptr<RealFFT> mpxFft_;
    std::vector<float> mpxWin_, mpxIn_, mpxDb_, mpxOut_;
    std::vector<float> mpxAcc_;      // fills across blocks — see the note in pipeline.cpp
    int mpxAccN_ = 0;
};


// ── V12 SYNCHRONOUS AM: SAM, SAM-U/L, ECSS-U/L, AM STEREO (C-QUAM compatible) + AM AUTO BANDWIDTH ──
/**
 * ★★★ ONE CARRIER TRACKER, SIX DETECTORS. Every one of these modes starts from the same thing: the
 *     station's carrier, found and followed by a phase-locked loop, so the channel can be rotated
 *     until the carrier sits still at 0 Hz and 0 degrees. From that one rotated signal y = I + jQ:
 *       · SAM     both sidebands, coherently (I) — or, when one side is dirtier, weighted toward the
 *                 cleaner one (maximum-ratio combining of the two sidebands);
 *       · SAM-U/L one sideband (I ∓ Hilbert(Q)), the other side's splatter rejected;
 *       · ECSS-U/L the same detector with an SSB-shaped passband (one-sided width, as a DXer sets an
 *                 SSB filter when zero-beating a carrier) — see docs/v12/AM-SYNC.md for why both exist;
 *       · STEREO  AM stereo, C-QUAM compatible: L+R from the envelope, L−R from the carrier phase with
 *                 the 1/cos correction, the 25 Hz pilot detected and removed, stereo only while it is;
 *       · ENV     ordinary envelope AM (AmDemod, unchanged) — the tracker runs only so AM AUTO
 *                 BANDWIDTH can measure the station; with auto bandwidth off nothing here runs at all.
 *
 * ★★★ WHAT MAKES SAM BETTER, NOT JUST DIFFERENT (Stuart: "whenever I've enabled it on other servers
 *     it either makes no difference or makes the signal worse"). The cases where SAM sounds worse are
 *     all loop faults, so the loop is built around them:
 *       1. THE LOOP LISTENS TO THE CARRIER ONLY. The phase detector reads a two-pole low-pass of y
 *          (30 Hz tracking), never the per-sample phase — the sidebands, a neighbour and the noise
 *          barely reach it. A loop that hears modulation turns it into phase noise = distortion.
 *       2. FLYWHEEL THROUGH CARRIER FADES. The error is weighted by (carrier / its 0.5 s average)²,
 *          so when selective fading takes the carrier down the loop simply coasts on its frequency
 *          integrator — exactly the moment envelope detection distorts and SAM must hold.
 *       3. NARROW (5 Hz natural frequency) once locked, wide (20 Hz) only to pull in, after a coarse
 *          FFT search of ±1 kHz has put the oscillator on the carrier — fast acquire, no hunting.
 *       4. CARRIER-REFERENCED LEVEL. Audio is divided by a 1 s average of the received amplitude, so
 *          it does not swing with the fades, and the AGC behind it is capped at 12 dB (Agc::setMaxGain)
 *          so it cannot lift the noise in every pause.
 *       5. A SAFETY NET. Lock quality (the amplitude-weighted mean of cos 2φ) drives a blend toward the
 *          envelope detector; poor lock eases to plain AM, it never produces garbage. No squeal: the
 *          oscillator is never heard, it only rotates.
 *
 * ★★ AM AUTO BANDWIDTH, judged while WIDE, always. The measurement is an FFT of y BEFORE any cut, so
 *    a narrowing can never confirm itself ([[never_limit_permanently]]). For DSB AM the two sidebands
 *    carry the same programme mirrored, so Re(Y(f)·Y(−f)) averages to the PROGRAMME power at f while
 *    noise and a neighbour (which are not mirrored) average to zero: S(f), and each side's own
 *    noise+interference N±(f) = |Y(±f)|² − S(f). That is a per-frequency, PER-SIDEBAND S/N from one
 *    FFT — the edge per side is the highest 250 Hz band still above +3 dB, and a side whose
 *    interference rises 6 dB over the other's is cut below it. Coherent modes cut each sideband on its
 *    own (an asymmetric passband — narrow only the side the neighbour is on); envelope AM and stereo
 *    cut symmetrically on the RF (AdaptiveIf). A steady carrier on ONE side only is a heterodyne and
 *    gets a notch. The user's width is always the ceiling: auto only ever narrows under it, and a
 *    retune clears every verdict.
 *
 * ★ SIMD: the rotator (rotateBlockIlv), the magnitudes, the Hilbert kernel (four outputs per tap,
 *   contiguous loads — NEON / SSE2 / scalar), the sideband sums, the C-QUAM decode and the FFT
 *   (pffft) are vectorised. The loop itself runs once per 32 samples, so it costs nothing. The
 *   sideband low-passes are biquads (recursive; not vectorisable along time) — documented in the doc.
 * ★ Not C-QUAM: "C-QUAM" is Motorola's trademark. This decodes signals compatible with it, built from
 *   the published description (envelope = 1+L+R, tan φ = (L−R)/(1+L+R), 25 Hz pilot on L−R).
 */
class SyncAm {
public:
    /** ★★ V12 b101 DSB (Stuart 12-02): "SAM and ECSS rely on a carrier, and if the carrier is damaged that is where DSB
     *  mode comes in." The carrier is recovered FROM THE SIDEBANDS: a squaring (Costas-equivalent) loop — y² of a
     *  double-sideband signal is m(t)²·e^{j2φ}, and m² has a DC term whatever the programme, so the phase of a low-pass of
     *  y² is 2φ with NO self-noise from the modulation (the programme moves its magnitude, never its angle). A carrier,
     *  when there is one, adds to the same line, so the loop uses everything the station sends and needs none of it in
     *  particular. Acquisition is the same idea in frequency: the FFT of y² has its line at 2·Δf (y² is the sum over f of
     *  Y(Δf+f)·Y(Δf−f) — the sideband symmetry), searched over ±250 Hz of the dial. Output = the in-phase arm (both
     *  sidebands, coherent: the quadrature noise is thrown away), carrier DC removed. The 180° ambiguity only inverts the
     *  audio. NO envelope fallback (the envelope of DSB-SC is |m|, garbage): when the lock goes it keeps demodulating at
     *  the last good frequency, never mutes. Auto bandwidth cuts it symmetrically, like AM. */
    enum class Det { ENV, SAM, SAM_U, SAM_L, ECSS_U, ECSS_L, STEREO, DSB };
    struct Status {
        bool  locked = false;      // carrier PLL locked (and blended in)
        float offsetHz = 0.0f;     // carrier frequency relative to the tuned frequency (Hz)
        float lockQ = 0.0f;        // 0..1 lock quality
        float blend = 0.0f;        // 0 = envelope fallback, 1 = fully synchronous
        bool  pilot = false;       // STEREO: 25 Hz pilot present → stereo
        float pilotLevel = 0.0f;   // STEREO: pilot amplitude relative to the carrier
        float sep = 0.0f;          // STEREO: L−R blend 0..1
        float edgeLoHz = 0.0f;     // applied audio edge, LOWER sideband (Hz) — 0 = not applicable
        float edgeHiHz = 0.0f;     // applied audio edge, UPPER sideband (Hz)
        bool  autoCut = false;     // auto bandwidth is narrower than the listener's width on some side
        float notchHz = 0.0f;      // heterodyne notch frequency (audio Hz; <0 = lower sideband), 0 = none
        float mrcUpper = 0.5f;     // SAM: weight given to the upper sideband below the split (0.5 = plain DSB)
        float mrcUpperHi = 0.5f;   // SAM: …and above it (where a neighbour is)
        bool  autoWide = false;    // ★ b101 AUTO owns the width (setAutoRange): edgeLoHz/edgeHiHz are AUTO's, always reported
        float appLoHz = 0.0f, appHiHz = 0.0f;   // ★ b101 the cut ACTUALLY applied now (gliding to edgeLo/HiHz) — tests check the two meet
    };
    SyncAm();
    ~SyncAm();
    SyncAm(const SyncAm&) = delete;
    SyncAm& operator=(const SyncAm&) = delete;
    /** @param userEdgeHz the listener's one-sided audio edge (AM-shaped modes: width/2; ECSS: width). */
    void configure(Det d, double rate, double userEdgeHz);
    void setUserEdge(double userEdgeHz);
    void setAutoBw(bool on) { autoBw_ = on; }
    bool autoBw() const { return autoBw_; }
    /** ★★★ b101 AUTO CHOOSES THE WIDTH (Stuart 12-02: "Lower Auto 7 kHz / Upper Auto 7 kHz" in SAM on a weak 6130 and
     *  nothing adapted). With a range set, auto bandwidth no longer only narrows under the listener's width against a
     *  neighbour: it picks each side's audio width inside [minHz, maxHz] from what is actually useful — where the
     *  programme stops standing ≥ 10 dB clear of the noise + interference on that side (§13 of docs/v12/AM-SYNC.md).
     *  The channel the pipeline builds is then AUTO's (userEdgeHz = that channel's edge, the measurement's reach), and
     *  startHz (the listener's own width) is where it starts. maxHz ≤ 0 = the old behaviour. */
    void setAutoRange(double minHz, double maxHz, double startHz);
    /** A new station (RxPipeline::amAutoNewStation): every verdict forgotten (retune) AND the width back to startHz. */
    void restartWidth(double startHz);
    bool autoWide() const { return autoWide_(); }
    /** Bench: the wide AUTO's spur stop (b101, on by default) off — the A/B for test-auto-bw and the replays. */
    void setSpurStop(bool on) { spurOn_ = on; }
    /** ★ A RETUNE: re-acquire the carrier and forget every auto-bandwidth verdict (a limit must never
     *  travel with the dial). */
    void retune();
    void reset();
    /** outR may be null except in STEREO. Output: mono (or L/R) audio at the channel rate. */
    void process(const cf32* in, float* outL, float* outR, int n);
    Det det() const { return det_; }
    bool stereo() const { return det_ == Det::STEREO; }
    bool coherent() const { return det_ != Det::ENV && det_ != Det::STEREO; }
    /** True when the detector levels its own output against the carrier (everything but ENV). */
    bool carrierLevelled() const { return det_ != Det::ENV; }
    /** ★★ The tracked carrier amplitude (input units) and the gain the detector applies to its audio (0.5/carrier when
     *  carrier-levelled, else fixed) — RxPipeline's NR readouts (audioGainDb, carrierDb). */
    float carrierLevel() const { return lvl_; }
    /** ★★ b102 The carrier's envelope NOW (mean |z|, two-pole 20 Hz — input units): unlike carrierLevel() (falls over 2 s)
     *  it follows a fade as it happens — the Binaural AM coherence filter's fade guard reads it (BinauralCoherence::
     *  setCarrierDb). */
    float carrierEnvelope() const { return dcE2_; }
    float levelGain() const { return gb_; }
    Status status() const;
    // ── test / bench hooks ─────────────────────────────────────────────────
    /** Force the per-sideband audio edges (Hz, ≤0 = auto). Bypasses the measurement. */
    void forceEdges(float loHz, float hiHz) { forceLo_ = loHz; forceHi_ = hiHz; }
    /** Disable individual auto-bandwidth arms for A/B measurement. */
    void setArms(bool noise, bool interference, bool mrc, bool notch) {
        armNoise_ = noise; armInterf_ = interference; armMrc_ = mrc; armNotch_ = notch; }
    /** Disable the envelope safety net (bench only: measure the raw coherent detector). */
    void setSafetyNet(bool on) { safety_ = on; }
    /** Disable carrier-referenced levelling (bench only). */
    void setCarrierLevel(bool on) { carrierLevel_ = on; }
    int hilbertTaps() const { return 2 * hM_ + 1; }
    /** Bench: how much dirtier (power ratio) one sideband must be than the other to count as a neighbour. */
    void setInterfRatio(float r) { if (r > 1.0f) interfRatio_ = r; }
    /** ★★ b101 BINAURAL AM (Stuart 12-04): with Det::SAM and an outR, the LOWER sideband goes to the LEFT ear and the UPPER
     *  to the RIGHT, each demodulated coherently from the same carrier lock — two clean single-sideband copies of the
     *  programme (the maximum-ratio weighting is not applied: each ear keeps its own side; AUTO's wide cut runs per ear at
     *  that side's own edge). Each copy is at the DSB output's own level, so (L + R) / 2 is exactly SAM's plain mono. Off:
     *  byte-for-byte the shipping detector. Any thread before process(); the pipeline sets it while it builds the chain. */
    void setBinaural(bool on) { binaural_ = on; }
    /** ★★★ b103 AUTO BANDWIDTH STYLE (Stuart 12-06, promised on Discord): 0 = DEFAULT (b102's behaviour, exactly),
     *  1 = CLEANER (prefers 3–5 kHz; wide only on a rock-solid station), 2 = FIDELITY (stays wide and rides the fades;
     *  still cuts for a neighbour, a spur or a carrier). Every style keeps the walls and SAM's per-side cuts. Any thread
     *  (read at the next decision). */
    void setAutoStyle(int s) { autoStyle_ = s < 0 || s > 2 ? 0 : s; }
    int autoStyle() const { return autoStyle_; }
    bool binaural() const { return binaural_; }
private:
    struct Biq { float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
                 void lp(double fs, double f, double q); void notch(double fs, double f, double q);
                 inline float step(float x) { const float y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
                 void clear() { z1 = z2 = 0; } };
    struct Lp8 { Biq s[4]; float f = -1.0f; void design(double fs, double fc); void run(float* x, int n);
                 void clear() { for (auto& b : s) b.clear(); } };
    /** ★★ b101 AUTO's cut: a 12th-order Chebyshev type I (0.1 dB ripple), flat to fc — as steep as the listener's own
     *  channel filter at the same label (see LpCut::design). */
    struct LpCut { Biq s[6]; float f = -1.0f; void design(double fs, double fc); void run(float* x, int n);
                   void clear() { for (auto& b : s) b.clear(); }
                   static constexpr int kOrder = 12; static constexpr double kRippleDb = 0.1;
                   /** the attenuation (dB) at f for a cut at fc */
                   static double attenDb(double f, double fc);
                   /** the cut that puts a line at f `db` down */
                   static double edgeFor(double f, double db);
                   static double eps2(); };
    void loopUpdate_();
    void acquire_(const cf32* in, int n);
    void acquireDsb_(const cf32* in, int n);   // DSB: the line of y² at 2·Δf
    void loopDsb_(float meanMag);              // DSB: the squaring loop
    void measure_(const float* yI, const float* yQ, int n);
    void decide_();
    void hilbert_(const float* x, int n, float* out, bool compute, float* outLow = nullptr);   // out[i] = H{x} delayed by hM_
    void hilbertLow_(int n, float* out);   // the band-limited Hilbert (|f| < hLowF_), same delay — SAM's region split
    void designHilbertLow_(double fSplit);
    void applyEdges_();
    // ── b101 wide auto (setAutoRange) ──
    bool autoWide_() const { return autoMax_ > 0.0f && autoBw_; }
    void decideWide_();
    void applyWide_();
    void measureBands_();
    void findSpurs_();
    void findNeighbours_(const double* Pl, const double* Pu, double floorP, int nb);
    double noiseEdgeOf_(const double* S, const double* Nl, const double* Nu, int nb);
    double spurWall_(int sd) const;
    double edgeUnderWall_(double wall, int nb) const;
    void spurEdges_(int nb, double* e) const;
    void snapToWall_(int sd, double e);
    static constexpr double kFidelityFloorHz = 4000.0;   // ★★★ b103 FIDELITY: the noise edge never under 4 kHz (walls still may)
    static constexpr double kNoiseFloorHz = 3000.0;   // the noise edge's floor (walls keep autoMin_'s 2.5 kHz); Stuart 12-03: "say 3K"
    float autoMin_ = 0.0f, autoMax_ = 0.0f, autoStart_ = 0.0f;
    int autoStyle_ = 0;   // ★★★ b103 setAutoStyle
    double styleCap_(double midDb) const;   // ★★★ b103 CLEANER's ceiling by the station's strength
    float tgt_[2] = {0, 0}, app_[2] = {0, 0};   // [0] lower, [1] upper: AUTO's verdict, and the edge applied (glides to it)
    float wExt_[2] = {0, 0}; int wVotes_[2] = {0, 0}, wDir_[2] = {0, 0}, holdDec_ = 0; bool wFirst_ = true;
    LpCut lpS_, lpYI_, lpYQ_;               // the audio cut (coherent family) / the symmetric RF cut on y (envelope, stereo)
    LpCut lpSR_;                            // ★★ b101 Binaural AM: the RIGHT ear's (upper side's) cut; lpS_ is then the left's
    bool binaural_ = false;
    int nbM_ = 0, subFrames_ = 0, histPos_ = 0, histFill_ = 0;
    std::vector<float> bSt_[2], bMin_[2], bHist_[2];   // per 250 Hz band: short-term power, this second's minimum, 6 s of minima
    std::vector<int> binBand_;
    float coreSt_ = 0.0f, coreLt_ = 0.0f;
    /* ★★ b101 SPURS ARE OBSTACLES, NOT PROGRAMME (Stuart 12-03, 630 kHz: a ±4.85 kHz pair took AUTO to 5–5.5 kHz). Per
     *  FFT bin and side, a leaky count (~16 s) of the decisions that found a narrow line standing clear of its own
     *  shoulders there — a fixed frequency accumulates, a moving note does not; the level is not asked (theirs swung
     *  25 dB). spurF_: each side's lowest such line in the scan's range, 0 = none (decideWide_). */
    std::vector<float> lineHits_[2];
    float spurF_[2] = {0.0f, 0.0f}, spurLvl_[2] = {0.0f, 0.0f};
    static constexpr double kCarrierCutDb = 30.0;   // a carrier's attenuation at the edge (spurWall_; see there)   // spurLvl_: that line's 8 s power, carrier-referenced
    bool spurOn_ = true;                  // bench: setSpurStop
    /* an OFF-raster line stronger than this (spurLvl_, the 8 s peak bin on pU_/pL_'s scale, ≈ dBc + 46 dB) is treated as
     *  a carrier, not a spur: its guard is 16 % of its frequency, not 300 Hz (decideWide_; a line on the 5/9/10 kHz raster
     *  is a carrier whatever its level). Measured in the trace: 630's ±4.83 kHz spurs 9…19 dB; 549's carriers at ±9 kHz
     *  — 540 (−16 dBc) 23…32 dB as it faded, 558 (+1 dBc) 46…47 dB. 30 dB ≈ −16 dBc: as strong as a neighbour's carrier. */
    static constexpr float kStrongLine = 1000.0f;
    int spurGone_[2] = {0, 0};            // decisions since a held line was last seen (findSpurs_)
    /* ★★ b101 GENTLE NOISE EDGE (Stuart 12-03 08:20): per 250 Hz band, the last kNoiseHist decisions' band S/N (the
     *  station's programme over the noise floor) — a band is cut only when even its high percentile says noise. */
    static constexpr int kNoiseHist = 96;       // 48 s of decisions
    std::vector<float> nHist_; int nHistPos_ = 0, nHistFill_ = 0;
    float noiseEdge_ = 0.0f;                    // the noise verdict (Hz, held between its two bars), 0 = not yet
    float noiseHissDb_ = -99.0f;                // the hiss it would cut against the programme kept, dB
    float midP90Db_ = 99.0f;                    // 1.5–3.5 kHz bands' p90 S/N (median), dB: a whole sideband this weak acts sooner
    static constexpr float kWeakMidDb = 6.0f;
    static constexpr int kShortDec = 12;        // the noise edge's "now": the last 6 s
    static constexpr double kTalkFloorHz = 3500.0;   // talk between songs never takes it under this
    float talkEdge_ = 0.0f;                     // the trace: the noise edge after the talk rule
    std::vector<float> nHistS_; int nHistSPos_ = 0, nHistSFill_ = 0;   // the last kShortDec decisions' SHORT-term band S/N
    float weak_ = 0.0f;                         // 0 strong … 1 weak (noiseEdgeOf_): how far talk may take it in
    float xtalk_[2] = {0.0f, 0.0f};             // per side: where another station's signal starts NOW (noiseEdgeOf_), 0 = none
    float xHits_[2][64] = {};                   // per side and band: a leaky count of decisions it stood 6 dB over its mirror
    bool talkMode_ = false; int talkCnt_ = 0, talkAge_ = 0;                     // the talk rule is engaged (the programme now well under the songs' width)
    static constexpr float kHissDb = -25.0f;    // under this the cut is not worth making (a strong station stays wide)
    /* per band, the two sides' 0.1 s band powers in 2 s blocks (sums, squares, cross), and per block their correlation
     *  and each side's spread (var/mean²), averaged over ~16 s of blocks — in blocks, so a level STEP (a neighbour going
     *  off air, a fade) spoils one block, not the long average (as one EMA of the raw moments did, for minutes) */
    double bs_[2][64] = {}, bq_[2][64] = {}, bx_[64] = {}; int bN_ = 0, blocks_ = 0;
    float corrE_[64] = {}, modE_[2][64] = {};
    double sideCorr_(int b) const { return corrE_[b]; }
    int wideDec_ = 0;                     // decisions since the tune (decideWide_: no widening before every test has looked)
    /* ★★ b101 ADJACENT CHANNELS ARE A WALL on their own side (Stuart 12-03, 549 kHz beside Panjab Radio on 558 —
     *  findNeighbours_). nbrF_: each side's held wall (the trough's frequency), 0 = none; the counters are its hold. */
    float nbrF_[2] = {0.0f, 0.0f}, nbrCand_[2] = {0.0f, 0.0f};
    int nbrSeen_[2] = {0, 0}, nbrGone_[2] = {0, 0}, nbrMove_[2] = {0, 0}, nbrN_ = 0;
    float nbrR_[2][64] = {};              // per 250 Hz band: the side's excess over its mirror, dB, ~30 s mean
    float nbrTo_[2] = {0.0f, 0.0f};
    float nbrStart_[2] = {0.0f, 0.0f};    // the held wall's interpolated start (Hz) — the edge sits kNbrFineGuardHz under it
    bool nbrMirror_[2] = {true, true};    // that wall was found by the mirror test (else the whose-band test)
    static constexpr double kNbrFineGuardHz = 200.0;       // the candidate a move's streak is counting (findNeighbours_)
    static constexpr double kForeignCorr = 0.25;   // findNeighbours_: under this, a band's two sides are not one programme
    bool nbrOn_ = true;
    static constexpr double kNbrGuardHz = 250.0;   // under b*: the crossover is inside the band below it (549: +2 dB there, +7 in b*)
    // config
    Det det_ = Det::ENV;
    double fs_ = 0.0, userEdge_ = 5000.0;
    /* ★★★ THE NOISE ARM IS OFF — MEASURED, NOT ASSUMED (2026-10-31, docs/v12/AM-SYNC.md). On real skywave the
     *  two sidebands lose their mirror coherence (selective fading turns H(f) and H(−f) different), so the
     *  mirror estimator under-reads the programme and called a healthy station noise above 2 kHz: 6060 kHz cut to
     *  2 kHz, −1.8 dB on the coherence score; 7350 −1.3 dB. The interference arm (one side 6 dB dirtier than the
     *  other) does not depend on that coherence and won +3.5 dB (AM) / +2.8 dB (SAM) on 7355 under a 5 kHz
     *  neighbour. Kept as a bench switch (setArms). */
    bool autoBw_ = true, armNoise_ = false, armInterf_ = true, armMrc_ = true, armNotch_ = true;
    bool safety_ = true, carrierLevel_ = true;
    float forceLo_ = 0.0f, forceHi_ = 0.0f;
    float interfRatio_ = 16.0f;
    // tracker
    static constexpr int K = 32;          // samples per loop update
    int   pos_ = 0;
    float cr_ = 1.0f, ci_ = 0.0f;         // oscillator phasor e^{jθ}
    float stepC_ = 1.0f, stepS_ = 0.0f;   // per-sample rotation
    double omega_ = 0.0;                  // rad per UPDATE (K samples)
    double maxOmega_ = 0.0;
    float sI_ = 0, sQ_ = 0, sM_ = 0;      // sub-block sums of y and |z|
    // DSB: sub-block sums of y² (re, im) and |y|², its two-pole low-pass, its 0.5 s magnitude reference, and the
    // frequency the loop last held while well locked (restored when the lock goes — "keep the last good")
    float sA_ = 0, sB_ = 0, sP_ = 0, q1r_ = 0, q1i_ = 0, q2r_ = 0, q2i_ = 0, qRef_ = 0;
    double goodOmega_ = 0.0; bool goodSet_ = false;
    int acqAvg_ = 0;                      // DSB: power spectra averaged so far (acqPow_)
    std::vector<float> acqPow_;
    float s1r_ = 0, s1i_ = 0, s2r_ = 0, s2i_ = 0;   // two-pole carrier low-pass
    float aLp_ = 0, aLpAcq_ = 0, aLpTrk_ = 0;
    float kp_ = 0, ki_ = 0, kpAcq_ = 0, kiAcq_ = 0, kpTrk_ = 0, kiTrk_ = 0;
    float ampRef_ = 0;                    // 0.5 s average of the carrier amplitude (loop weighting)
    float aRef_ = 0;
    float lockNum_ = 0, lockDen_ = 0, aLock_ = 0;
    float dcE1_ = 0, dcE2_ = 0, aDc_ = 0; // envelope DC (two-pole on mean |z|)
    float lvl_ = 0, aLvl_ = 0, aLvlUp_ = 0;   // level reference (mean |z|: up 0.3 s, down 2 s)
    float blend_ = 0, aBlUp_ = 0, aBlDn_ = 0;
    // ramps (start → end over the current sub-block)
    float dcIa_ = 0, dcIb_ = 0, dcEa_ = 0, dcEb_ = 0, ga_ = 0, gb_ = 0, bla_ = 0, blb_ = 0;
    enum class St { ACQ, PULL, TRACK } st_ = St::ACQ;
    int   stCount_ = 0, badCount_ = 0;
    bool  everLocked_ = false;
    // acquisition
    std::unique_ptr<ComplexFFT> acqFft_;
    std::vector<cf32> acqBuf_, acqOut_;
    int acqN_ = 0, acqFill_ = 0;
    // detector buffers
    std::vector<float> yI_, yQ_, mag_, dcI_, dcE_, g_, bl_, hq_, tmpA_, tmpB_, tmpC_;
    std::vector<float> dI_, dE_;          // delay lines [hM_ history][block]
    std::vector<float> hBuf_;             // Hilbert history [2hM history][block]
    std::vector<float> hTaps_;            // h[1], h[3], … (odd taps, positive side)
    std::vector<float> hLowTaps_, hqLow_; // the band-limited Hilbert's h[1..M], and its output
    float hLowF_ = -1.0f;
    int hM_ = 0;
    // sideband filters / cut
    Lp8 lpA_, lpW1_, lpW2_;               // SAM-U/L, ECSS: the sideband's cut (lpA_); SAM: the region split (lpW1_)
    float edgeU_ = 0, edgeL_ = 0;         // applied edges
    /* ★★ SAM's two-region sideband combining: below splitF_ the upper sideband gets weight mrcA_, above it mrcHi_
     *  (maximum-ratio weights from each side's measured noise+interference). No neighbour: one region, 0.5 = DSB. */
    float mrcA_ = 0.5f, mrcTarget_ = 0.5f, mrcHi_ = 0.5f, mrcHiT_ = 0.5f, splitF_ = 0.0f;
    Biq notch_[2], notchR_[2]; float notchF_[2] = {0, 0}, notchPend_[2] = {0, 0};
    std::unique_ptr<AmDemod> env_;        // ENV path — the shipping AM detector, unchanged
    std::unique_ptr<AdaptiveIf> rfCut_;   // ENV / STEREO symmetric RF cut
    std::vector<cf32> yc_;
    // measurement
    std::unique_ptr<ComplexFFT> mFft_;
    int mN_ = 0, mFill_ = 0, mSkip_ = 0, mHop_ = 0;
    std::vector<cf32> mBuf_, mOut_;
    std::vector<float> mWin_, pU_, pL_, pX_, pXi_;   // pXi_: Im(U·L) — b101 wide AUTO's spur test (the mirror's coherence)
    int mFrames_ = 0, sinceDecide_ = 0, decideEvery_ = 0, narrowVotes_[2] = {0, 0}, widenVotes_[2] = {0, 0};
    float narrowMax_[2] = {0, 0}, widenMin_[2] = {0, 0};
    float mAlpha_ = 0.05f;
    // stereo
    float pilotPh_ = 0, pilotStep_ = 0, p1r_ = 0, p1i_ = 0, p2r_ = 0, p2i_ = 0, aPil_ = 0;
    float pilotAmp_ = 0, pilotPrevPh_ = 0, pilotDrift_ = 0;
    bool  pilotOn_ = false; int pilotCount_ = 0;
    float sep_ = 0, sepA_ = 0, sepB_ = 0, aSep_ = 0;
    float pilA_r_ = 0, pilA_i_ = 0, pilB_r_ = 0, pilB_i_ = 0;   // pilot phasor ramp (subtraction)
    float dSum_ = 0; int dPos_ = 0;
    std::vector<float> d_;
};

// ── AutoPassband — V12 auto bandwidth for SSB and CW ─────────────────────────────────────────
/** ★★ V12 AUTO BANDWIDTH FOR SSB AND CW (autobw.cpp; docs/v12/AM-SYNC.md §11, with every measurement).
 *  The AM family has its own (SyncAm) and WFM has the shim's TEF-style one; this is the third: it works on the
 *  DEMODULATED audio of USB/LSB/CW, which for those modes is a linear image of the RF passband (0 Hz = the dial's
 *  suppressed carrier), so cutting the audio IS cutting the RF passband — before the AGC, so the AGC no longer
 *  levels on what was cut.
 *
 *  ★★★ MEASURED ON THE UNCUT AUDIO, ALWAYS, then filtered — so a cut can never confirm itself.
 *
 *  SSB — "fit the passband to the voice that is there". Per 100 Hz band, the CORRELATION of that band's log power
 *  over time with the log power of the voice's core (500–1500 Hz), over ~5 s. A band carrying THIS talker rises and
 *  falls with the core syllable by syllable; a band of noise, another talker splattering in, or a steady carrier
 *  does not. The passband is trimmed from each edge to the outermost band that still correlates — the top never
 *  below 2 kHz, the bottom never above 300 Hz — and the listener's width is always the ceiling.
 *  CW — "narrow round the keyed tone". The strongest tone within ±250 Hz of the beat note the dial puts a signal on
 *  (the middle of the listener's CW passband), confirmed on two decisions running, gets a ±150 Hz passband — less
 *  where another signal is closer than that. Widens again when the tone has gone for 3 s.
 *  Time rules (both): 3 s of evidence before any cut; narrowing needs four decisions (2 s) and goes to the widest of
 *  them; widening is at once; a retune clears everything.
 *  ★ The filter is a linear-phase FIR (RealFir: NEON / SSE2 / scalar — the same kernel the Weaver pair uses),
 *    redesigned in place (retune keeps the history) when the edges move. While auto is on and not cutting it is a
 *    pure delay, so the audio does not jump in time when a cut comes and goes. */
class AutoPassband {
public:
    enum class Kind { SSB, CW };
    struct Status {
        bool  cut = false;       // narrower than the listener's passband right now
        float loHz = 0.0f;       // applied audio passband (0 Hz = the dial / BFO zero), lower edge
        float hiHz = 0.0f;       // … upper edge
        float toneHz = 0.0f;     // CW: the tone it is centred on (audio Hz), 0 = none
        bool  fadeHold = false;  // SSB: a fade (or its recovery) is holding the top — narrowing is not voted on
        float coreDb = 0.0f;     // SSB: the voice core's (500–1500 Hz) level over the last decision, dB (bench / plots)
        float baseHz = 0.0f;     // ★★★ b101 SSB: the listener's top as THIS applied it (setBase; = hiHz's ceiling when not opened)
        bool  music = false;     // ★★ b102 SSB: judged a MUSIC programme — the top held steady (decideSsb_; the bottom is open for all)
    };
    AutoPassband();
    ~AutoPassband();
    AutoPassband(const AutoPassband&) = delete;
    AutoPassband& operator=(const AutoPassband&) = delete;
    /** @param userHiHz the listener's audio passband top (SSB: its width; CW: the CW filter, tone at the middle). */
    void configure(Kind k, double fs, double userHiHz);
    void setUserHi(double userHiHz);
    /** A retune: every verdict forgotten (a limit must never travel with the dial). */
    void retune();
    /** Measures x (uncut), then filters it in place. Delay: (taps − 1) / 2 samples. */
    void process(float* x, int n);
    Status status() const { return st_; }
    Kind kind() const { return kind_; }
    int taps() const { return taps_; }
    /** Bench: pin the passband (Hz; hi ≤ 0 = back to automatic). */
    void forceEdges(float loHz, float hiHz) { forceLo_ = loHz; forceHi_ = hiHz; }
    /** ★★★ b101 A band AUTO never cuts into (SSB; Hz, hi ≤ 0 = none) — 300–2700 Hz while a decoder reads this listener's
     *  audio (Stuart 12-02: SSB AUTO cut a weak WEFAX chart's 2175–2275 Hz phasing to 2000 Hz → the chart started 11 lines
     *  late, its header gone). Applied at once if the cut now lies inside it. */
    void setKeep(float loHz, float hiHz);
    /** ★★★ b103 the AUTO style (Stuart 12-06: "the aggressive setting can also apply to SSB voice too, they can narrow if
     *  lots of noise or weak signals"): 1 = CLEANER — a top band must follow the voice more firmly to be kept
     *  (kSsbCorrThrClean), so hissy / weak voice narrows towards the 2 kHz floor and strong speech stays wide. 0 and 2
     *  are b102's SSB exactly. CW untouched. DSP thread. */
    void setStyle(int s) { style_ = s; }
    /** ★★★ b101 (Stuart 12-04) SSB AUTO MAY OPEN PAST THE LISTENER'S TOP — anywhere but an amateur band (the server
     *  decides: RxPipeline::setAutoPassbandOpen). The pipeline then demodulates to a wider width (the measurement
     *  ceiling, configure/setUserHi) and this is the LISTENER'S top: where AUTO starts, where it falls back with nothing
     *  to fit to, and what it holds until the correlation rule shows the voice above it. 0 (or ≥ the ceiling) = none —
     *  every decision exactly as before. */
    void setBase(double hz);
    double base() const { return base_; }
    /** ★★★ b101 the ceiling SSB AUTO may open to by itself where the server allows it (anywhere but an amateur band). */
    static constexpr double kOpenHz = 4500.0;
    /** Bench only: the b101 SSB fade hold (autobw.cpp fadeCheckSsb_). OFF BY DEFAULT and nothing in the app or server
     *  sets it — Stuart 12-04: SSB AUTO's behaviour is not to change (congested bands); measured on the 6190 kHz fade it
     *  changed nothing that mattered. Off = exactly the code before it. Kept for test-auto-bw-fade / tool-apb-replay. */
    void setFadeHold(bool on) { fadeHoldOn_ = on; }
private:
    bool fadeHoldOn_ = false;
    double base_ = 0.0;
    int openVotes_ = 0; float openHi_ = 0.0f;
    int style_ = 0;   // ★★★ b103 setStyle
    int nMeas_ = 0;   // SSB frames taken into the moments since the last retune (= frames_ unless opened)   // ★★★ b101 widening above the base, confirmed (propose_)
    /** The listener's own top: base_ when it is under the ceiling, else the ceiling (userHi_) — no difference at all. */
    double baseHi_() const { return base_ > 0.0 && base_ < userHi_ - 1.0 ? base_ : userHi_; }
    float keepLo_ = 0.0f, keepHi_ = 0.0f;
    void measureSsb_(const cf32* X);
    void measureCw_(const cf32* X);
    void decideSsb_();
    void decideCw_();
    void propose_(float lo, float hi, float tone);
    void apply_(float lo, float hi);
    Kind kind_ = Kind::SSB;
    double fs_ = 0.0, userHi_ = 2700.0;
    int taps_ = 0;
    std::unique_ptr<RealFir> fir_;
    std::vector<float> out_;
    float curLo_ = 0.0f, curHi_ = 0.0f;   // the passband the FIR has now (curHi_ ≤ 0 = pure delay)
    Status st_{};
    float forceLo_ = 0.0f, forceHi_ = 0.0f;
    // measurement
    std::unique_ptr<RealFFT> fft_;
    int N_ = 0, fill_ = 0, frames_ = 0, sinceDecide_ = 0, decideEvery_ = 1;
    float fps_ = 1.0f;
    std::vector<float> buf_, win_, frame_;
    std::vector<cf32> spec_;
    // SSB: per-band log-power moments against the core's (double: E[x²] − E[x]² cancels badly in float)
    int nBands_ = 0, coreLo_ = 0, coreHi_ = 0;
    std::vector<int> bandOf_;
    std::vector<float> bandP_;
    std::vector<double> mB_, mBB_, mBC_;
    double mC_ = 0.0, mCC_ = 0.0, aMom_ = 0.0;
    // CW: per-bin average power
    std::vector<float> avg_;
    float aAvg_ = 0.0f;
    float pendTone_ = 0.0f; int pendCount_ = 0, lostCount_ = 0;
    // decisions
    int narrowVotes_ = 0; float narrowLo_ = 0.0f, narrowHi_ = 0.0f;
    // ★★ b101 SSB FADE HOLD (autobw.cpp, fadeCheckSsb_): per decision block (0.5 s) the core's peak and its 20th
    //    percentile, a ring of the last few blocks, the moments as they stood at the start of each of the last three
    //    blocks (a fade is rolled back out of them), and how many decisions the hold has left.
    void fadeCheckSsb_();
    void musicCheck_(const std::vector<double>& rho);   // ★★ b102 SSB music (autobw.cpp)
    void musicEdges_(double& lo, double& hi);
    struct Moments { std::vector<double> b, bb, bc; double c = 0.0, cc = 0.0; };
    void saveMoments_(Moments& m) const { m.b = mB_; m.bb = mBB_; m.bc = mBC_; m.c = mC_; m.cc = mCC_; }
    void loadMoments_(const Moments& m) { mB_ = m.b; mBB_ = m.bb; mBC_ = m.bc; mC_ = m.c; mCC_ = m.cc; }
    std::vector<double> blkEc_;
    double blkMax_[12] = {}, blkLow_[12] = {};
    int blkN_ = 0, blkPos_ = 0, holdLeft_ = 0;
    bool prevFaded_ = false;
    Moments snap_[3];   // [0] = the start of this block, [1] the one before, [2] the one before that
    // ★★ b102 SSB MUSIC (autobw.cpp, decideSsb_): the core's syllabic modulation (log power, band-passed ~0.3–3 Hz and
    //    averaged), the verdict's score, and the last 20 s of top proposals the music rule reads.
    double musE1_ = 0.0, musE2_ = 0.0, musMod2_ = 0.0;
    int musN_ = 0, musRun_ = 0, musMove_ = 0;   // musRun_ = the verdict's score
    bool music_ = false;
    float musHeldHi_ = 0.0f;
    std::vector<float> musHi_;
    int musPos_ = 0, musFill_ = 0;
    // ★★ b102 SSB LOW EDGE (autobw.cpp lowEdge_): bins per band, each band's 0.25 s level and its slow minimum (the
    //    floor), the low bands' own syllabic modulation, and how often each low bin is a steady spectral peak (a carrier).
    std::vector<int> bandBins_;
    std::vector<double> lowSm_, lowMn_, lowE1_, lowE2_, lowMod2_, lowPeak_;
    int lowNbrHold_[5] = {};   // decisions a band stays judged a neighbour's after the last such verdict
    double lowEdge_(const std::vector<double>& rho, bool dbg);
};

// ── RxPipeline (the native engine) ───────────────────────────────────────--
// The complete IQ -> {spectrum, audio} chain that the shim's "Local Hardware
// (Native)" path runs, replacing the SDR++ Brown graph. Feed it raw IQ from the
// same source the shim already has (USB/rtl_tcp); it calls back with fftshifted
// spectrum dB rows and exact-48 kHz mono PCM. Phase 2 supports AM; more modes
// land in later phases behind the same interface.
class HetNotch;   // ★★ b101 the whistle notch (het_notch.h)
/** Deletes a HetNotch where it is complete (pipeline.cpp) — RxPipeline's implicit constructor must not need it. */
struct HetNotchDel { void operator()(HetNotch* p) const; };
class MainsNotch;   // ★★ b101 ELECTRIC NOTCH (mains_notch.h)
struct MainsNotchDel { void operator()(MainsNotch* p) const; };
class RxPipeline {
public:
    /** ★★ V12: SAM … AM_STEREO (and b101's DSB) are the synchronous AM family (SyncAm). They are APPENDED so every existing
     *  integer value (VIBE_DSP_PLAN's mode=%d, any stored enum) keeps its meaning. */
    enum class Mode { AM, SSB_USB, SSB_LSB, CW, NFM, WFM, SAM, SAM_U, SAM_L, ECSS_U, ECSS_L, AM_STEREO, DSB };
    /** AM-shaped: the passband straddles the carrier, width = both sides (AM, SAM, SAM-U/L, AM stereo). */
    static bool isAmShaped(Mode m) {
        return m == Mode::AM || m == Mode::SAM || m == Mode::SAM_U || m == Mode::SAM_L || m == Mode::AM_STEREO || m == Mode::DSB;
    }
    /** ECSS: one carrier-locked sideband, the width given ONE-SIDED like an SSB filter. */
    static bool isEcss(Mode m) { return m == Mode::ECSS_U || m == Mode::ECSS_L; }
    /** Every mode SyncAm demodulates (all of the AM family, AM itself included). */
    static bool isAmFamily(Mode m) { return isAmShaped(m) || isEcss(m); }
    static bool isSsbSide(Mode m) { return m == Mode::SSB_USB || m == Mode::SSB_LSB; }
    /** The SyncAm detector for a mode (ENV for plain AM). */
    static SyncAm::Det syncDet(Mode m) {
        switch (m) {
            case Mode::SAM: return SyncAm::Det::SAM;       case Mode::SAM_U: return SyncAm::Det::SAM_U;
            case Mode::SAM_L: return SyncAm::Det::SAM_L;   case Mode::ECSS_U: return SyncAm::Det::ECSS_U;
            case Mode::ECSS_L: return SyncAm::Det::ECSS_L; case Mode::AM_STEREO: return SyncAm::Det::STEREO;
            case Mode::DSB: return SyncAm::Det::DSB;
            default: return SyncAm::Det::ENV;
        }
    }
    /** The listener's ONE-SIDED audio edge for a width in mode m. */
    static double audioEdgeHz(Mode m, double bwHz) { return isEcss(m) ? bwHz : bwHz * 0.5; }
    static double audioEdgeWidth(Mode m, double edgeHz) { return isEcss(m) ? edgeHz : edgeHz * 2.0; }   // the inverse
    /** ★★★ THE NARROWEST WFM PASSBAND (total width, both sides). setTune() clamps to it, and it
     *  is the bottom edge of WFM's width ladder (chainBand in pipeline.cpp).
     *  ★ Why 40 kHz: a broadcast carrier swings ±75 kHz, and the narrowest IF anyone listens to
     *    broadcast FM through is the FM-DXer's ~55-56 kHz (TEF668x, XDR-F1HD). 40 kHz sits below
     *    that, so no real setting is touched; under it the discriminator is producing distortion,
     *    not audio. The web and app sliders run to 0, so this is reachable by a drag.
     *  ★★ THE CLAMP IS NOT THE CPU FIX — the ladder edge is. See chainBand(). */
    static constexpr double kWfmMinBwHz = 40000.0;
    /** ★★★ THE WIDEST PASSBAND EACH MODE WILL BUILD (total width, both sides). setTune() clamps
     *  to it, so no request — a hostile client, a bookmark from another receiver, a typed width, a
     *  `bandwidthLow/High` pair a long way apart — can build a chain dearer than the widest one a
     *  client slider can reach.
     *  ★★ MEASURED, NOT ASSUMED (vibeserver/test-passband-cost.cpp, 2026-09-29): nothing clamped
     *     the TOP, and the cost of a width past the sliders is not linear. USB at 500 kHz rebuilt
     *     the Weaver pair at the full capture rate — 55x its default cost at 2.4 MS/s; CW 45x; WFM
     *     at 1 MHz 6x; AM and NFM at 500 kHz 6-8x. The per-listener path clamped nothing at all
     *     (the shared one only to 0.8 x the sample rate, which is exactly where USB is dearest).
     *  ★ The figures: the top of each chainBand() ladder for AM, NFM and SSB/CW — which already
     *    clears every client slider (web BW_EDGE_MAX, app maxBandwidth) with a band to spare — and
     *    the sliders' own ±250 kHz for WFM (its ladder ran on to 800 kHz, 3.5x the default; it now
     *    stops here). */
    static constexpr double kSsbMaxBwHz = 12000.0;    // USB, LSB and CW
    static constexpr double kAmMaxBwHz  = 48000.0;
    static constexpr double kNfmMaxBwHz = 64000.0;
    static constexpr double kWfmMaxBwHz = 500000.0;
    static double maxBwHz(Mode m) {
        switch (m) {
            case Mode::AM:  case Mode::SAM: case Mode::SAM_U: case Mode::SAM_L: case Mode::AM_STEREO: case Mode::DSB:
                            return kAmMaxBwHz;
            case Mode::NFM: return kNfmMaxBwHz;
            case Mode::WFM: return kWfmMaxBwHz;
            case Mode::SSB_USB: case Mode::SSB_LSB: case Mode::CW: case Mode::ECSS_U: case Mode::ECSS_L: break;
        }
        return kSsbMaxBwHz;
    }
    /** The width setTune() will actually build for `bwHz` in mode `m` — WFM's floor, every mode's
     *  ceiling. ★ Not a number (NaN, a width <= 0) is the ceiling too: strtod reads "nan" and
     *  "inf" happily, NaN slips through every std::min/std::max, and a NaN Weaver sub-carrier is
     *  silence for good. Callers that report the width back (the shim's vfoBwHz, a per-listener
     *  channel) use this so the figure they state is the one running. */
    static double clampBwHz(Mode m, double bwHz) {
        const double hi = maxBwHz(m);
        if (!(bwHz > 0.0) || !std::isfinite(bwHz)) return hi;
        if (m == Mode::WFM && bwHz < kWfmMinBwHz) return kWfmMinBwHz;
        return bwHz > hi ? hi : bwHz;
    }
    /** MPX spectrum geometry — DC to 100 kHz, which covers L+R, pilot, L-R and RDS with a
     *  little room above for anything unusual a station is carrying. */
    static constexpr int    kMpxFft  = 1024;
    static constexpr int    kMpxBins = 128;
    static constexpr double kMpxSpanHz = 100000.0;

    struct Callbacks {
        void* ctx = nullptr;
        // fftshifted dB row, length == fftSize (bin 0 = -fs/2, fftSize/2 = DC).
        void (*spectrum)(void* ctx, const float* dbRow, int bins) = nullptr;
        /** ★★ THE ZOOM SPECTRUM — honest bins once the view is narrower than the wide FFT can
         *  resolve. Only fires while setZoomView() has a span set; see ZoomSpectrum. */
        void (*zoomSpectrum)(void* ctx, const float* dbRow, int bins) = nullptr;
        // float audio at exactly outRate Hz. channels=1 -> mono (length frames);
        // channels=2 -> interleaved L,R (length 2*frames). WFM stereo uses 2.
        void (*audio)(void* ctx, const float* pcm, int frames, int channels, int outRate) = nullptr;
        /** ★★ V12 EXPORT FOR ANALYSIS — THE CLEAN TAP (setCleanTap): the same block as `audio`, at the same rate and channel
         *  count, taken AFTER the demodulator, the AGC and the resampler and BEFORE every listener treatment this pipeline
         *  applies (whistle notch, ELECTRIC NOTCH, hiss ease, Binaural coherence / width, loudness leveller). The host's
         *  NR, LMS notch and squelch come after `audio`, so they are not in it either. Fires just before `audio`, on the same
         *  thread, only while setCleanTap(true). ★ NOT before the NOISE BLANKER: that acts on the channel IQ, before the
         *  demodulator (demodTail_), so a blanked block is blanked here too. */
        void (*clean)(void* ctx, const float* pcm, int frames, int channels, int outRate) = nullptr;
        // Optional: WFM RDS programme-service name (8 chars) + station PI code.
        void (*rdsPs)(void* ctx, uint16_t pi, const char* ps8) = nullptr;
        // Optional: WFM RDS RadioText (up to 64 chars).
        void (*rdsText)(void* ctx, const char* rt64) = nullptr;
        // Optional: WFM RDS Extended Country Code (group 1A) → station country.
        void (*rdsEcc)(void* ctx, uint8_t ecc) = nullptr;
        // ★ Optional: the station's PI code ALONE, the moment it is confirmed.
        // PI used to reach the host only as a parameter of rdsPs, so a station whose
        // name had not yet assembled reported NO IDENTITY AT ALL — even though its PI
        // had been arriving, error-protected, eleven times a second. On a weak signal
        // that is the difference between "C06F, Pride Radio, 11 km" and a blank box.
        void (*rdsPi)(void* ctx, uint16_t pi) = nullptr;
        // Optional: RDS block error rate, 0-100 (-1 = not enough data yet).
        void (*rdsBer)(void* ctx, int percent) = nullptr;
        /** Recovered 57 kHz level relative to the pilot, dB. See subcarrierRelDb(). */
        void (*rdsSig)(void* ctx, float relDb) = nullptr;
        /** ★★ THE CAR-STEREO ANNUNCIATORS (2026-10-02): TP, TA (each -1 unknown / 0 / 1) and how many AFs
         *  the station lists, from the decoder's sticky aggregate — ALWAYS, whenever RDS is decoded, not
         *  only while Advanced RDS is open (rdsExt is gated on that). On a change only, at most 4×/s. */
        void (*rdsFlags)(void* ctx, int tp, int ta, int nAf) = nullptr;
        // ★ The Advanced RDS decoder's payload: the fields we used to discard, plus the
        // constellation. Only emitted when a client has the decoder OPEN — selecting it IS
        // the toggle, so nothing here is paid for while nobody is looking.
        // ★ A STRUCT, not a parameter list. It reached fifteen arguments and every new RDS
        // field meant editing four signatures in three files — the kind of friction that
        // quietly argues against adding the next field, which is the opposite of what this
        // work needs (2026-07-26).
        struct RdsExt {
            int pty, tp, ta, ms, di;
            /** ★★ THE SAME FIELDS UNCONFIRMED — the client's RAW view. LIVE, not sticky: these
             *  are the last thing seen on air whether or not it passed confirmation, so they
             *  flicker on a marginal signal, which is exactly the diagnostic. Both sets are
             *  always sent; which to show is purely the client's choice, so one listener in
             *  RAW cannot change what anyone else on a shared receiver sees.
             *  ★ -1 = nothing seen at all yet, same convention as the confirmed fields. */
            int ptyRaw, tpRaw, taRaw, msRaw, diRaw;
            int ctMinutes, ctOffsetHalfHours;
            const int* afKhz; int nAf; int afSeen;
            /** ★★ EVERY AF GLIMPSED, confirmed or not, with a flag each — so a client can draw the
             *  LIST with a tick against the ones that have been confirmed, exactly as the FM-DX
             *  Webserver does, instead of only a bare "3/7". A frequency that keeps appearing
             *  unconfirmed is the interesting case: it is either a real AF arriving damaged or a
             *  phantom manufactured by block errors, and only the list shows which frequencies
             *  they are. */
            const int* afAllKhz; const unsigned char* afAllOk; int nAfAll;
            const int* groupCounts; int groupTotal;
            const char* rtpTitle; const char* rtpArtist; const char* longPs;
            const char* ptyn; int language;
            int pinDay, pinHour, pinMinute;
            const RdsDecoder::Eon* eon; int nEon;
            const RdsDecoder::Oda* oda; int nOda;
            const float* constXY; int nPts;
            float pilotPhaseDeg;
            float pilotPhaseSignedDeg;        // ★ (−90, +90], −999 = none — pilotPhaseDeg with its sign
            float lDevKHz, rDevKHz;           // ★ LEFT / RIGHT peak deviation, kHz (−1 = none) — MpxMeasure::lrMeter_
            float lrNoiseKHz;                 // σ the L/R figures had removed, kHz — the bench reads it; not on the wire
            float pilotPhaseCoherence;
            float pilotPhaseDriftDegPerSec;   // >0 = the phase is turning; see the note on it
            float pilotDevKHz;      // pilot injection, kHz deviation
            float rdsDevKHz;        // RDS injection, kHz deviation (AVERAGED — see rdsDeviationKHz)
            /** ★★ The MEASURED PEAK RDS deviation — no assumed crest factor. `rdsDevKHz` beside it
             *  is the long-standing averaged estimate, kept unchanged so the readings validated
             *  against Hans's Pira cannot regress. Where they disagree, THIS is the one an
             *  analyser would agree with. 0 = not measured (draw a dash, never a zero). */
            float rdsDevPeakKHz;
            /** ★★ THE UNCORRECTED average, for calibration only — see rdsDeviationRawKHz(). It is
             *  `rdsDevKHz` with the guard-band subtraction skipped, so the two differ ONLY by that
             *  subtraction and the difference is directly readable. Equal to `rdsDevKHz` when the
             *  operator has the guard off. ✗ Not a user-facing figure. */
            float rdsDevRawKHz;
            /** ★★ THE MPX SPECTRUM, 0-100 kHz — the view SDRconnect calls "MPX SP" and the
             *  most analyser-like display there is: L+R at the bottom, the 19 kHz pilot, the
             *  L-R sidebands around 38 kHz, RDS at 57 kHz, and anything else a station is
             *  carrying up there. We already compute the MPX for the stereo and RDS
             *  decoders, so this is one FFT away (Stuart, 2026-07-26).
             *  dB, one entry per bin, 0 Hz to kMpxSpanHz. */
            const float* mpx; int nMpx;
            /** ★★ THE COMPOSITE EYE — the oscillogram the pira.cz MPX photographs show, except
             *  triggered on the pilot PLL's own phase rather than on a scope's edge detector,
             *  which is strictly better: the trigger cannot jitter because it IS the recovered
             *  pilot. Two pilot cycles wide (16 divides by 2, so the cycle counter's wrap
             *  cannot misalign a sweep), every composite sample folded onto that span and
             *  accumulated into an intensity histogram so PERSISTENCE is free and the wire cost
             *  is one small byte grid instead of thousands of sample pairs.
             *  Row 0 is the TOP (+peak). eyeDevKHz is what full scale currently represents, so
             *  the plot can autoscale and still say what it is showing. */
            /** Three grids, one per component: [0] pilot 19 kHz, [1] stereo L-R 38 kHz,
             *  [2] RDS 57 kHz. Drawn ADDITIVELY they reproduce the composite picture, with the
             *  colour saying what is making each part of it. All three share one scale. */
            const unsigned char* eyeBand[3]; int eyeW, eyeH;
            float eyeDevKHz;
            /** Per-component deviation, kHz: [0] pilot, [1] stereo L-R, [2] RDS — corrected for the
             *  eye's 15 kHz high-pass, so the pilot figure agrees with pilotDevKHz. */
            float eyeBandKHz[3];
            /** ★★ TOTAL PEAK DEVIATION of the whole composite INCLUDING the audio, in kHz — the
             *  headline broadcast measurement, and the one this panel was missing. 75 kHz is the
             *  limit; above it a station is overmodulating. Suggested by tgcfabian, 2026-09-13, and
             *  it is the number the eye has been DRAWING all along (flattened peaks) while
             *  nothing reported it. Peak-held with a slow decay so a transient is not missed
             *  between frames. */
            float mpxDevKHz;
            /** ★★★ THE STEADY FIGURE BESIDE THE PEAK — the 1.5 s average of the same window
             *  maxima. Until 2026-09-25 THIS was what `mpxDevKHz` carried, labelled as peak, which
             *  is why the meter agreed with MPX Tool on processed programme and read roughly half
             *  the true peak on classical and speech (see mpxDevAvg_). Sent alongside rather than
             *  dropped: it is the number Stuart asked for, and the one an engineer compares with a
             *  station's average modulation. Display as "peak N · avg M kHz". */
            float mpxDevAvgKHz;
            /** ★ The PEAK HOLD — a much slower decay, so a brief excursion is still there when
             *  you look up. ★★ THE DIGITS SHOW THIS, not mpxDevKHz: a true peak moves too fast to
             *  read as a number ("the number looks like a stopwatch" — Stuart, 2026-09-25). The
             *  bar follows mpxDevKHz; this is the figure that sits still. */
            float mpxDevHoldKHz;
            /** ★ The NOISE the deviation reading had to remove, in kHz rms in its own
             *  measurement band — see mpxDevNoise_. Zero when the guard band cannot be measured.
             *  Shown so a corrected reading can say what it corrected for. */
            float mpxDevNoiseKHz;
            /** ★★ MPX POWER, ITU-R BS.412 — the composite's mean power over a rolling 60 s in dB
             *  against a ±19 kHz sine (0 dBr; the regulators' limit, +3 in some countries). The figure
             *  MPXtool shows as "Power". `mpxPowerSecs` is how many seconds the mean covers (≤ 60);
             *  0 = not enough yet (under 5 s since the tune), and mpxPowerDb means nothing then. */
            float mpxPowerDb;
            float mpxPowerSecs;
            /** ★★ MPX S/N AND MULTIPATH AS THE INSTRUMENT SEES THEM — from MpxMeasure's fixed, flat
             *  ±150 kHz path, like every other figure in this struct (2026-09-29). The listener's own
             *  S/N (what drives the blend, the high-cut and auto bandwidth) is still blendSnrDb().
             *  snrOk / multipathOk: 1 = meaningful, 0 = no pilot / too noisy to judge. */
            float mpxSnrDb;
            int   snrOk;
            float multipath;
            int   multipathOk;
            /** ★ 1 when the measurement fields above came from a running MpxMeasure; 0 while it is
             *  still starting (they then read as "nothing measured": 0 / -1). */
            int   measured;
        };
        void (*rdsExt)(void* ctx, const RdsExt& x) = nullptr;
        // Optional: WFM stereo-pilot lock state for the UI stereo indicator.
        void (*stereo)(void* ctx, bool locked) = nullptr;
        /** ★ THE CHANNEL IQ (the decoders that read the listener's channel — DRM, M17, DV, tone, paging, …): the channel
         *  after the decimation cascade, BEFORE any demodulation — complex samples at rateHz (= chFs_). Split, not
         *  diverted: the demod runs on the same buffer afterwards. Only fires while set, so it costs nothing off.
         *  ★★ V12: NOT raw IQ out any more — that is rawIq below (this is cut to the listener's passband). */
        void (*iq)(void* ctx, const cf32* x, int n, double rateHz) = nullptr;
        /** ★★ V12 beta92 THE DECODER'S OWN WIDE TAP (setDecoderTap): the dial at DC, cut to ±decoderTapHz by a filter of
         *  its own from the cascade's anti-alias stages — BEFORE the listener's channel filter, so the listener's width,
         *  mode, de-emphasis and squelch never reach it. Only fires while a tap is set. */
        void (*decIq)(void* ctx, const cf32* x, int n, double rateHz) = nullptr;
        /** ★★★ V12 RAW IQ OUT's OWN TAP (setRawIqRate, docs/v12/IQOUT-WIDE.md): the dial at DC, straight from the
         *  baseband through IqOutDecimator — ±0.45 of the consumer's rate kept, at an integer decimation of the input in
         *  [rate, 2·rate). Never the listener's channel; fires only while a rate is set. */
        void (*rawIq)(void* ctx, const cf32* x, int n, double rateHz) = nullptr;
    };

    // sampleRate = input IQ rate; fftSize = waterfall bins; fftRate = frames/sec;
    // outRate = audio rate (48000). Safe to call once before feed().
    void start(double sampleRate, int fftSize, double fftRate, int outRate,
               const Callbacks& cb);
    // Tune the demod channel: offsetHz from band centre, mode, channel bandwidth.
    void setTune(double offsetHz, Mode mode, double bwHz);
    /** ★★ WHO THIS PIPELINE IS, for its own log lines (the "[pilot]" probe). A server runs several — the shared
     *  dial, a listener's own channel, a background decoder's VFO — and a line that does not say which one, or on
     *  what frequency, sends the reader to the wrong station (Lenovo, 2026-10-30). Called only when a line is
     *  written (at most once a second), on the DSP/demod thread, so it may read the host's atomics; it must not
     *  take a lock the feeding thread holds. Set before start(); unset = "a pipeline" plus its own offset. */
    void setLogLabel(std::function<std::string()> f) { std::lock_guard<std::mutex> lk(logLabelMtx_); logLabel_ = std::move(f); }
    void feed(const cf32* iq, int n);   // raw IQ from the source

    /** ★★★ Channel extraction method. MUST be called before start() and never changed after:
     *  switching live swaps filter state under a running demodulator. false = Direct (per-client
     *  DDC, cheapest for one listener), true = Shared (fast convolution, flat cost per listener,
     *  and only meaningful when the hardware centre is LOCKED). */
    /** ★★★ RUN THE SPECTRUM AND SKIP THE AUDIO CHAIN ENTIRELY. For DAB, where this pipeline is
     *  fed only so the waterfall and the spectrum socket keep working — its demodulated audio is
     *  discarded by the caller, and computing it costs an nco mix plus the whole decimation
     *  cascade on every sample at the capture rate. See the note at the return in feed(). */
    void setSpectrumOnly(bool on) { spectrumOnly_.store(on, std::memory_order_relaxed); }
    bool spectrumOnly() const { return spectrumOnly_.load(std::memory_order_relaxed); }
    void setSharedChannels(bool shared) { sharedChannels_ = shared; }
    /** ★★★ b101 THE NB TWIN (local_sdr_shim.cpp NbTwin): this pipeline is fed ANOTHER pipeline's CHANNEL IQ (its cb.iq,
     *  at its channel rate — after the owner's wide NB on the capture, the channel filter and the decoders' taps) instead
     *  of raw IQ. No decimation cascade and no second channel filter: start() it at the parent's channel rate and the
     *  chain begins where the parent's demodTail_ begins (adaptive IF, the listener's blanker, CEQ, demod, AGC). Before
     *  start(); never changed after. */
    void setChannelInput(bool on) { channelInput_ = on; }
    /** ★★★ b101 Every LISTENER-facing setting of `o` onto this one (stereo, de-emphasis, NFM voice, the FM row, IF / AUTO
     *  widths, the AM / SSB AUTO switches), so a twin cannot drift from the pipeline it doubles. The blankers too — the
     *  caller then flips the one the twin exists for. Cheap (atomic loads/stores); call per block. ★ A new listener-facing
     *  setting on RxPipeline belongs HERE as well, or the NB twin plays it at its default. */
    void copyListenerSettings(const RxPipeline& o);
    bool sharedChannels() const { return sharedChannels_; }

    /** Ask for a narrow spectrum view: `offsetHz` from band centre, `spanHz` wide. spanHz <= 0
     *  turns it off (and costs nothing when off). Thread-safe: applied on the DSP thread. */
    /** @param rateHz frames/sec WANTED ON THE WIRE. Pass the CLIENT-facing rate, not the engine's
     *  FFT rate: the engine runs at FFT_AVG x the client rate and the wide path averages that back
     *  down, so handing the engine rate to a path that does NOT average emits FFT_AVG times too
     *  many frames (Stuart, 2026-08-02: 40 fps for a requested 20). 0 keeps the previous rate. */
    void setZoomView(double offsetHz, double spanHz, double rateHz = 0.0);
    /** Output width of the zoom FFT. MUST match the bin count the client is sent, or the frame
     *  would be resampled on the way out — reintroducing the interpolation this exists to remove.
     *  Takes effect on the next view change. */
    void setZoomLog(ZoomSpectrum::LogFn f) { zoomLog_ = std::move(f); }
    void setZoomBins(int n) {
        // ★★★ ONLY ON A REAL CHANGE. This used to mark the DSP dirty unconditionally, and
        //     updateZoomView() calls it on every pan, zoom and frame-rate message — so each one
        //     rebuilt the zoom chain, which clears the sample accumulator. Refilling a 16384-sample
        //     window at the decimated rate takes about HALF A SECOND, so the waterfall simply held
        //     and then carried on: "a little hold for about 0.5 second" (Stuart, 2026-08-03).
        //     A setter that marks work dirty when nothing changed is a stall generator.
        if (n < 64 || n == zoomBins_.load(std::memory_order_relaxed)) return;
        zoomBins_.store(n, std::memory_order_relaxed);
        zoomDirty_.store(true, std::memory_order_release);
    }
    /** The span actually delivered — decimation is a power of two, so it is the next achievable
     *  span AT OR ABOVE what was asked for. A caller that assumes otherwise draws the scale wrong. */
    double zoomSpanHz() const { return zoomSpanOut_.load(std::memory_order_relaxed); }
    /** ★★ The zoom view is DELIVERING (it has emitted since its last rebuild). The shim lets the wide spectrum through
     *  until then — Stuart, 2026-10-28: rapid zooming stuttered even on the Lenovo, the feed dipping to 9 fps, because
     *  each change of decimation left the waterfall with NO frames while the new window filled. */
    bool zoomPrimed() const { return zoomPrimedOut_.load(std::memory_order_relaxed); }
    /** ★★ The view offset the zoom channel was actually BUILT for (set on the DSP thread when it is
     *  configured) — not the last one asked for. A frame's centre must come from this: the request
     *  lands a block or more later, and stamping frames with the request labelled old data with the
     *  new view (Nick's shared dial, 2026-10-02: one picture under two scales). */
    double zoomOffsetHz() const { return zoomOffOut_.load(std::memory_order_relaxed); }
    void stop();
    ~RxPipeline();
    /** ★★★ THE SPECTRUM FFT ON ITS OWN THREAD — OFF BY DEFAULT HERE, ON IN EVERY MULTI-CORE SERVER (2026-09-18,
     *  VibeServer Lite; every server since 2026-10-16 via VIBE_DSP_THREADS — g_vsSplitDefault in local_sdr_shim.cpp).
     *  `perf` on a Cortex-A7 put the wide FFT + dB conversion at ~11 % of vibe-dsp, the thread that
     *  also makes the audio, while two of four cores sat idle and the audio surged. With this on,
     *  the DSP thread still gathers the window and still CALLS cb.spectrum — so everything a host
     *  does in that callback (a VibeServer runs its whole AGC there) stays on the thread it was
     *  written for. Only the arithmetic moves: the window is copied (8 KB) to a worker, and the
     *  finished frame is delivered at the next emit point or the next feed(), whichever comes first.
     *  ★★ The spectrum is lossy-tolerant and the audio is not: a frame that arrives while all
     *     kSpecQ windows are still in flight is DROPPED, never waited for.
     *  ★ Also seeded by VIBE_SPEC_THREAD=1 at start(), so a bench can try it with no host change.
     *    Call from the thread that calls start()/feed(), or before either. */
    void setSpectrumThread(bool on) { specThreadWant_ = on; }
    unsigned spectrumFramesDropped() const { return specDropped_.load(std::memory_order_relaxed); }
    /** ★★★ THE DEMODULATOR ON ITS OWN THREAD — OFF BY DEFAULT HERE, ON IN EVERY MULTI-CORE SERVER (2026-09-18,
     *  VibeServer Lite; every server since 2026-10-16 — see setSpectrumThread).
     *  `perf` on a Cortex-A7 (Pi 2 = Fire 7's core): WFM stereo pinned vibe-dsp at 99.9 % with two
     *  cores idle, and the audio surged. feed() is cut at the channel buffer: the NCO and the
     *  decimators (and the spectrum) stay on the caller's thread, everything after — IF filter,
     *  blanker, CEQ, demod, stereo, RDS, audio filters, resampler AND every callback they make,
     *  cb.audio included — runs on vibe-demod. Two stages, two cores.
     *  ★★ The callbacks move with it, so a host must not assume cb.audio and cb.spectrum share a
     *     thread. A VibeServer never did: its shared-dial listeners already ran their audio on
     *     their own threads.
     *  ★ Any tune/rebuild request drains the worker first — see the top of feed().
     *  ★ Also seeded by VIBE_DEMOD_THREAD=1 (or VIBE_DSP_THREADS=1 for every split) at start(). */
    void setDemodThread(bool on) { demodThreadWant_ = on; }
    /** ★★ HOW MANY CHANNEL BLOCKS THE DEMOD WORKER MAY HAVE QUEUED (2026-11-30, a listener's batched wake —
     *  vibe_listener_queue.h). 4 by default, as always. A listener's pipeline is fed a whole batch (~25 ms of blocks) at
     *  once, and with 4 slots its thread and its vibe-demod worker woke each other for every block — the wake cost the
     *  batching took off the shared thread, paid again on the listener's own two. Deeper than 4, a full queue lets the
     *  feeder resume only once it has drained to half, so they trade half a queue per wake. Same blocks, same order, same
     *  output; only the hand-off's signalling changes. 1…kDemodQ; set before start(). */
    void setDemodQueueDepth(int d) { demodDepth_ = d < 1 ? 1 : (d > kDemodQ ? kDemodQ : d); }
    /** ★★★ A BACKGROUND PIPELINE (beta92, 2026-11-23) — an owner's background-decoding VFO, which nobody here is
     *  listening to. Its worker threads are named vibe-bgdemod / vibe-bgspec instead of vibe-demod / vibe-spec, and a
     *  host's workerInit() ranks them by that name: the background rung, not the audio one. Before this every
     *  background VFO's demodulator took the AUDIO priority a listener's chain takes (workerInit saw "vibe-demod"), so
     *  a profile of busy VFOs competed level with the listener's DSP, demod and raw IQ out (Pi 500 V4L, beta91: audio
     *  breaking up, "IQ overrun" every 2 s, raw IQ out at 11 % of its rate). Set before start(). */
    void setBackground(bool on) { background_ = on; }
    bool background() const { return background_; }
    /** ★ The Advanced RDS instrument (MpxMeasure) on its own `vibe-mpx` thread — the default — or
     *  inline on the feeding thread (tests: deterministic). See the class note on MpxMeasure. */
    void setMeasureThread(bool on) { meas_.setThreaded(on); }
    /** ★ Make the instrument WAIT for room instead of dropping. For the benchmark only: fed faster
     *  than real time, a dropping instrument would score a fraction of its real cost. */
    void setMeasureBlocking(bool on) { meas_.setBlocking(on); }
    /** Blocks the instrument dropped because it was behind — see MpxMeasure::feed. */
    unsigned measureDropped() const { return meas_.dropped(); }
    unsigned demodQueueWaits() const { return demodWaits_.load(std::memory_order_relaxed); }
    /** ★★★ b101-bg-stall …and how long the feeder spent in those waits, all told (ns). The background worker feeds every
     *  VFO's pipeline in turn, so one VFO's slow demodulator thread holds every other VFO up: measured, not guessed. */
    uint64_t demodQueueWaitNs() const { return demodWaitNs_.load(std::memory_order_relaxed); }
    /** ★★★ b101-bg-stall THE CAPTURE TIME RIDES WITH THE SAMPLES. setFeedUtc (the feeder, before feed()): the capture time
     *  (UTC s) of the last sample about to be fed; outUtc (inside cb.audio, on whichever thread makes it): that time for
     *  the block whose audio this is — carried through the demod worker's queue, so a consumer that cuts time slots (FT8
     *  on audio) reads when the IQ was CAPTURED, never when a queue behind it got round to it. NaN = never set. */
    void setFeedUtc(double utc) { feedUtc_ = utc; }
    double outUtc() const { return outUtc_; }
    /** Run first on every worker thread this class starts (name + priority are the HOST's business:
     *  a VibeServer raises them as it does vibe-dsp). Set once, before any start(). */
    static std::function<void(const char*)>& workerInit();
    int outRate() const { return outRate_; }
    // WFM: force mono (off) vs allow stereo (on, default). When on, the L-R is
    // blended in by pilot-lock confidence so weak/edge signals fade smoothly
    // instead of screeching as lock flickers. Thread-safe to call any time.
    void setStereoEnabled(bool on) { stereoEnabled_ = on; }
    /** ★★★ RE-ANNOUNCE THE STEREO STATE EVEN THOUGH IT HAS NOT CHANGED.
     *  The stereo report is edge-triggered, which is right: it drives a UI indicator and nobody
     *  wants it every block. But the CALLER caches it, and the shim clears its cache on every
     *  retune (the next station may be mono). A retune inside the same mode deliberately does not
     *  rebuild the chain — that is what keeps the audio from breaking — so the pilot never
     *  unlocks, there is no edge, and the cleared cache is never refilled. The listener then sees
     *  mono on an obviously-stereo station until something else rebuilds the chain, which is why
     *  opening and closing the Advanced RDS box "fixed" it (Stuart, 2026-08-08).
     *  ★ Whoever clears a cached state must be able to ask for it again. */
    void requestStereoReport() { stereoReport_.store(true, std::memory_order_relaxed); }
    /** ★★★ RUN THE RDS DEMOD, OR DO NOT. Generating the 57 kHz reference and the bit clock is
     *  about a third of the stereo PLL's per-sample work, and on a SHARED receiver most listeners
     *  do not need it done AGAIN: RDS is a property of the CARRIER, so everyone on one station
     *  decodes byte-identical data. Measured on a Pi: 20 WFM listeners each decoding cost 61-102%
     *  of real time against 35-38% with it off — roughly TRIPLE.
     *  ★ Live, because it is read per block: ownership of a station's decode moves as listeners
     *    come and go, and rebuilding a pipeline to change it would duck their audio. */
    void setRdsEnabled(bool on) { rdsEnabled_ = on; }
    // Spectrum frame rate (frames/sec), changeable LIVE. This is a real power
    // lever, not just a bandwidth one: the rate sets how many input samples pass
    // between FFTs, so lowering it genuinely skips FFT work on the serving phone
    // (unlike the client's set_rate divisor, which only drops frames at send
    // time — the FFTs are still computed). Audio is untouched, so a throttled
    // server still sounds identical. Thread-safe to call any time.
    void setFftRate(double r) {
        if (r <= 0.0 || sampleRate_ <= 0.0) return;
        fftRate_ = r;
        specStride_.store(std::max(1, (int)std::llround(sampleRate_ / r)),
                          std::memory_order_relaxed);
    }
    double fftRate() const { return fftRate_; }

    // FM de-emphasis time constant (seconds): 0 = off, 50e-6 (EU/UK), 75e-6 (US).
    // Applies to WFM and NFM. Takes effect on the next tune/rebuild.
    void setDeemphasis(double tauSec) { deempTau_ = tauSec; dirty_ = true; }
    /** ★★★ NFM VOICE vs RAW. Voice (the default) band-limits NFM audio to 300 Hz - 3 kHz, as every
     *  NFM radio does; Raw is the flat discriminator output, unchanged, for external decoders.
     *  Stuart, 2026-09-27, A/B on his own recording of a 2 m repeater: the 67 Hz CTCSS tone he had
     *  been hearing as "ground hum" goes entirely, and the band-limited version "sounds better and
     *  actually would maybe make the noise when no signal nicer to tolerate as NFM is harsh". We had
     *  NO audio filtering on NFM at all -- DC removal and an optional de-emphasis, nothing else.
     *  ★ Raw must stay EXACTLY the old path: pagers (POCSAG) and 9600-baud packet need response
     *    down to near DC, and a 300 Hz high-pass would break them silently.
     *  ★ Live, no rebuild: the filters are designed on the DSP thread when first needed. */
    void setNfmVoice(bool on) { nfmVoice_.store(on, std::memory_order_relaxed); }
    bool nfmVoice() const { return nfmVoice_.load(std::memory_order_relaxed); }
    /** ★ A FLOOR ON THE CHANNEL RATE (Hz) — DRM's 24 kHz. 0 = no constraint. Rebuilds the chain (same discipline as
     *  dirty_). ★★ V12: no longer raw IQ out's — that has its own tap (setRawIqRate) and never touches the channel. */
    /*  ★★ AND ONLY WHEN IT CHANGES. Every per-listener retune re-states the floor (24 kHz for DRM), and each restatement
     *  rebuilt the whole chain — buffers cleared, a hole in the IQ the DRM receiver is reading (2026-10-29, the zoom that
     *  dropped the DRM lock). Same rule as the fftRate handler: the same value is not a change. */
    void setIqMinRate(double hz) {
        if (iqMinRate_.load(std::memory_order_relaxed) == hz) return;
        iqMinRate_ = hz; dirty_ = true;
    }
    /** ★★ V12 beta92 (APRS from IQ, Stuart 11-23: "aprs needs to be iq based and bypass the nfm processing completely"):
     *  a second channel out of the same cascade for a DECODER — ±halfHz, flat, at the channel rate (held at ≥ 2.7 ×
     *  halfHz while the tap is on), delivered through Callbacks::decIq. The anti-alias stages protect ±halfHz instead of
     *  only the listener's passband (they are the cheap, relaxed ones — a few taps more), and the decoder's last stage is
     *  its own FIR beside the listener's. 0 = off. Rebuilds the chain ONLY when it changes (setIqMinRate's rule). */
    void setDecoderTap(double halfHz) { setDecoderTap(halfHz, false); }
    /** ★★★ V12 b101 THE HF DATA DECODERS' TAP (Stuart 12-01: "any decoder like hfdl/dsc should be fed iq"): `flat` = the
     *  tap is FLAT to ±halfHz and stops from (channel rate − halfHz), so whatever folds lands outside ±halfHz — rather than
     *  packet's −6 dB edge at ±halfHz on a channel widened to 3.3 × it. The channel rate is held at ≥ 3 × halfHz only, so
     *  an SSB listener's chain (12 kHz floor) is NOT rebuilt wider for HFDL / DSC / SITOR at ±3.2 kHz: their demodulator
     *  costs what it did; the tap is one short FIR at the last stage's input rate. The anti-alias stages protect ±halfHz
     *  as they do for packet, so a listener's narrow CW filter cannot let aliases into it. */
    void setDecoderTap(double halfHz, bool flat) {
        if (halfHz < 0) halfHz = 0;
        if (decTapHz_.load(std::memory_order_relaxed) == halfHz && decTapFlat_.load(std::memory_order_relaxed) == flat) return;
        decTapHz_ = halfHz; decTapFlat_ = flat; dirty_ = true;
    }
    double decoderTapHz() const { return decTapHz_.load(std::memory_order_relaxed); }
    bool decoderTapFlat() const { return decTapFlat_.load(std::memory_order_relaxed); }
    /** ★★★ V12 RAW IQ OUT (docs/v12/IQOUT-WIDE.md): a tap of its own off the baseband (the dial at DC, the full input
     *  rate), decimated for a consumer at `hz` and delivered through Callbacks::rawIq. NOTHING ELSE CHANGES: no rebuild,
     *  no wider channel — the listener's chain, its cost and its output are exactly what they are with it off (beta92 and
     *  before raised the channel rate instead — setIqMinRate — and ran the whole audio chain at 250 kHz). The tap is built
     *  on the DSP thread at its next block. 0 = off. */
    void setRawIqRate(int hz) { rawIqWant_.store(hz > 0 ? hz : 0, std::memory_order_relaxed); }
    int rawIqRate() const { return rawIqWant_.load(std::memory_order_relaxed); }
    /** The rate the tap delivers (0 = off / not built yet) and its stages — for the log and the tests. DSP thread / tests. */
    double rawIqTapRate() const { return rawIqBuilt_ > 0 ? rawTap_.outRate() : 0.0; }
    std::string rawIqTapPlan() const { return rawIqBuilt_ > 0 ? rawTap_.plan() : std::string(); }
    /** ★ The decoder tap's rate (0 = off / not built yet) — for tests. */
    double decoderTapRate() const { return decTap_ ? chFs_ : 0.0; }
    /** ★ Turn on the RDS guard-band noise measurement — the second filter pair that makes the
     *  DEVIATION READOUT honest on a weak signal. Costs CPU, and buys nothing but accuracy of a
     *  number, so it is driven by whether anyone has the analyser OPEN rather than by a setting.
     *  ★ It does NOT touch the channel filter. Widening that was tried and measured to cost
     *  10 dB of RDS SNR — see the chHalf note in pipeline.cpp before considering it again. */
    /**
     * ★★★ NO REBUILD. THIS SET dirty_ = true, WHICH TEARS DOWN THE WHOLE AUDIO CHAIN — every filter
     *     redesigned, the AGC reset, the pilot PLL reconfigured. And it is called every time the
     *     Advanced RDS panel is opened or closed, because the panel being open IS the switch. So
     *     switching RDS modes dropped the stereo and cleared the RDS for about a second, every
     *     time: "stereo always dropped when switching between standard and advanced RDS too"
     *     (Stuart, 2026-08-14 — reported against 3.0.0-92, which had already fixed the OTHER path
     *     that did the same damage. Two independent causes, one symptom, and fixing the first
     *     proved nothing about the second).
     * ★★ IT NEVER NEEDED ONE. RdsDemod::setNoiseCorrection sets a flag and zeroes an accumulator —
     *    no filters, no allocation, nothing that a rebuild would provide. The rebuild was pure
     *    collateral: the flag happened to be applied inside rebuildAudio(), so marking the chain
     *    dirty was the laziest way to make it take effect.
     * ★ Applied live (a flag the instrument reads per chunk) — no rebuild, no request to queue.
     */
    /* ★★ AND IT NOW BELONGS TO THE INSTRUMENT (2026-09-29). The guard band only ever served the
     *  deviation READOUT, and every readout is taken on MpxMeasure's path now — so the switch goes
     *  there, and the listener's decoder no longer pays for a filter pair nobody reads. */
    void setRdsNoiseCorrection(bool on) { meas_.setNoiseCorrection(on); }
    /** ★★★ THE SCOPE AND THE DEVIATION METER RUN ONLY WHILE SOMEBODY IS LOOKING (2026-09-18).
     *  Everything the extended-RDS block produces — the three-band eye, the MPX deviation figures,
     *  the MPX spectrum — leaves through cb.rdsExt and nowhere else, and a VibeServer's callback
     *  DROPS it unless a listener has Advanced RDS open. But the pipeline ran it regardless, on
     *  every MPX sample: three high-pass poles, six eye resonators and six deviation biquads, each
     *  with its NaN guard. `perf` on a Pi 2 (Cortex-A7, the Fire 7's core) put that at ~16 % of
     *  vibe-dsp for EVERY WFM listener — the difference between clean audio and a surging one
     *  there, and Stuart's "FM stereo went from 60 % to 80 % on the XCover".
     *  ★★ A POINTER TO THE HOST'S OWN FLAG, not a setter to remember: a server has one main
     *     pipeline and one per shared-dial listener, built and rebuilt at different times, and a
     *     copied boolean would need every one of them told on every change. Read each block.
     *  ★ nullptr (the default) means WANTED — a host that never calls this, the phone's local
     *    path included, behaves exactly as before.
     *  ★★ Since 2026-09-29 the same flag starts and stops the whole instrument (MpxMeasure): while it
     *    is false nothing of it runs and nothing is copied. */
    void setRdsExtWantedFlag(const std::atomic<bool>* f) { rdsExtWantedFlag_ = f; }

    /** ★★ DROP STALE STATE AFTER A BREAK IN THE SAMPLE STREAM.
     *
     *  A pause (VibeServer stops capture when the last listener leaves) puts a hard
     *  discontinuity in the middle of every recursive filter, the pilot PLL and — the
     *  one that bites — the RDS decoder's timing hypotheses and their scores. Nothing
     *  reset them, so on resume a STALE hypothesis could hold the best-score slot:
     *  enough to keep the group counter, AF and PTY alive while the correctly-aligned
     *  one never won, so PI and the station name never appeared. Perfect RDS before
     *  the idle, half-dead after it (Stuart, 2026-07-28, Heart at 61 dB SNR).
     *
     *  ★ A REQUEST, not a reset: feed() runs on the DSP thread and this is called from
     *  a socket thread, so the flag is honoured where the state is owned. Same
     *  discipline as `dirty_`.
     */
    void requestReset() { resetReq_.store(true, std::memory_order_relaxed); }
    /** ★★★ A NEW CARRIER INVALIDATES WHAT THE RDS DECODER LEARNED — WITHOUT REBUILDING THE AUDIO.
     *  requestReset() would do it, but it also sets `dirty_`, and a full rebuildAudio() resets the
     *  audio AGC: that is the "tuning attenuates the audio" bug, so it must not run on every
     *  retune. This resets ONLY the RDS decoder and re-seeds the pilot loop.
     *  ★★ Why it matters on WEAK stations specifically: the decoder scores competing timing
     *  hypotheses, and those scores SURVIVED a retune. A hypothesis that fitted the previous
     *  (strong) station could out-score the correct one on the new (weak) one indefinitely, so
     *  RDS and stereo never arrived until something forced a rebuild — which is what opening and
     *  closing the Advanced RDS box did (Stuart, 2026-08-08: "it works on the stronger signals
     *  but the weaker ones ... are struggling"). */
    void requestRdsResync() { rdsResyncReq_.store(true, std::memory_order_relaxed); }
    /** ★★★ THE NEXT BLOCK fed() FOLLOWS A HOLE IN THE INPUT — samples upstream were lost (a radio
     *  library dropped a USB buffer, our IQ queue overran, this listener's thread dropped a block).
     *  The chain cannot see a hole: the samples either side simply abut. So the caller who KNOWS
     *  says so, and the next feed() tells the two things a hole can fool:
     *    · the RDS decoder, which would otherwise stay "synced" on a grid the hole shifted and
     *      count ~25 blocks of its own confusion as link errors (RdsDemod::noteGap), and
     *    · the Advanced RDS instrument, which holds its figures while the splice clears
     *      (MpxMeasure — a hole makes a figure late, never wrong).
     *  ★ Nothing else changes: no rebuild, no audio reset, no pilot re-seed. Unlike requestReset()
     *    this is safe to call every time, from any thread; it is honoured on the one that feeds. */
    void noteInputGap() { gapReq_.store(true, std::memory_order_relaxed); }
    /** ★★★ THE FRONT END'S GAIN JUST MOVED, AND THE LEVEL IS STILL SETTLING (2026-10-19). The caller
     *  (the shim, from GainStepSmoother) says so on every block while its correction is still
     *  gliding; for `holdSec` after the last call the estimators that integrate LEVEL stop judging:
     *    · the multipath meter keeps its filters running but does not take a reading — a level
     *      gliding back over a second reads 10-26 % "multipath" through its 30 ms mean, and a raw step
     *      read 60-75 %, which engaged CEQ on a clean station and sent IMS narrowing the L−R corner;
     *    · CEQ neither engages nor lets go — its dwell is frozen, so the decision it had stands;
     *    · for the first 50 ms the MPX noise meter takes no reading and the blend S/N does not move,
     *      and the pilot lock metric is held as it is for a hole (StereoPLL::noteGap) — so whatever
     *      the step itself did to the composite can never be counted as noise or as a lost pilot.
     *  ★ Nothing is reset and nothing is rebuilt: when the hold ends every meter carries on from
     *    where it was, exactly as if the step had never happened. Any thread; honoured on the feeding one. */
    void noteGainStep(double holdSec = 0.1) {
        const float h = (float)holdSec;
        float cur = gainGuardReq_.load(std::memory_order_relaxed);
        while (h > cur && !gainGuardReq_.compare_exchange_weak(cur, h, std::memory_order_relaxed)) {}
    }
    /** TEST ONLY — see StereoPLL::debugKick. Call between feeds, on the feeding thread. */
    void debugKickPilotLoop(double offsetHz, double phaseRad = 0.0) { pll_.debugKick(offsetHz, phaseRad); }
    /** Gain-step onsets that reached a feed(). Diagnostics. */
    unsigned gainSteps() const { return gainSteps_.load(std::memory_order_relaxed); }
    /** True while the guard above is holding the level estimators. */
    bool gainGuarded() const { return gainGuardLeft_ > 0; }
    /** Holes noteInputGap() has reported that reached a feed(). Diagnostics (rdsx `gaps`). */
    unsigned inputGaps() const { return inputGaps_.load(std::memory_order_relaxed); }
    /** How many times the audio chain has been rebuilt. Diagnostics only — but it is what
     *  the retune test asserts on, because "did tuning tear the chain down?" is otherwise
     *  only observable as a level/continuity artefact that varies with the signal. */
    unsigned rebuildCount() const { return rebuilds_; }
    /** ★ Diagnostics: the chain as last BUILT — channel rate, the whole channel cascade's taps and
     *  the last (selectivity) stage's, and each Weaver filter's (SSB/CW, else 0). A width's cost can
     *  then be read as a length rather than inferred from a timing (test-passband-cost). Read it on
     *  the thread that calls feed(); a setTune() takes effect on the next feed. */
    struct ChainShape { double chFs = 0.0; int stages = 0, chanTaps = 0, lastTaps = 0, weaverTaps = 0; };
    ChainShape chainShape() const {
        ChainShape s; s.chFs = chFs_; s.stages = (int)decs_.size();
        for (const auto& d : decs_) s.chanTaps += d->taps();
        if (!decs_.empty()) s.lastTaps = decs_.back()->taps();
        if (ssb_) s.weaverTaps = ssb_->taps();
        return s;
    }
    // Diagnostics: smoothed 19 kHz pilot lock amplitude + current blend (0..1).
    float pilotLockAmp() const { return pll_.lockAmp(); }
    /** ★ Is the stereo pilot actually LOCKED — i.e. is there stereo (and realistically RDS)
     *  to lose? Auto bandwidth's adjacent-channel arm prices its cut against this: at 110 kHz
     *  the 57 kHz RDS subcarrier does not fit and the top of the L-R subcarrier is clipped,
     *  which is expensive on a locked station and FREE on one that has neither. */
    bool  pilotLocked()  const { return pll_.locked(); }
    float stereoBlend()  const { return stereoBlend_; }
    /** High-blend diagnostics: the L-R corner now in use (Hz, 15000 = untouched) and the
     *  pilot-to-guard-band ratio driving it (dB). Reported so "why is this station not in full
     *  stereo?" has an answer other than guessing — the same rule as every other sticky control. */
    float lmrHiCutHz()   const { return lmrHiCutHz_; }
    float blendSnrDb()   const { return blendSnrDb_; }
    /** False when there is no usable pilot — the S/N and multipath figures are both ratios against
     *  it, so without one they are arithmetic rather than measurement. */
    bool  snrValid()     const { return snrValid_; }
    /** Envelope-AM depth: how MULTIPATH-damaged this signal is, as opposed to how weak. An FM
     *  carrier arrives at constant amplitude, so anything here was done by the channel. */
    /** Raw envelope-AM depth — reflection AND noise together. Diagnostics; prefer the corrected
     *  figure for anything a user reads. */
    float multipathRaw() const { return wideMpDepth_.load(std::memory_order_relaxed); }
    /** Envelope AM with the measured noise contribution subtracted in the power domain: what is
     *  left is a REFLECTION. Only meaningful when multipathValid() — below ~12 dB S/N the
     *  correction removes nearly everything and the residual is noise about noise. */
    float multipathDepth() const { return multipathCorr_; }
    bool  multipathValid() const { return multipathValid_; }
    /** CEQ — the blind channel equaliser. Reports whether it is ENGAGED (it only engages on a good
     *  signal with real multipath), how hard it is working, and what the multipath depth looks
     *  like AFTER it. Engaged plus no improvement is a failure the panel can show. */
    /** Noise blanker — impulse noise only. ON by default: on a clean signal it blanks nothing. */
    void  setNoiseBlanker(bool on) { nbOn_.store(on, std::memory_order_relaxed); }
    bool  noiseBlanker() const { return nbOn_.load(std::memory_order_relaxed); }
    /** The listener's blanker for every mode BUT WFM (the audio-menu NOISE BLANKER). OFF by
     *  default until it has been measured on speech: the run limit keeps it safe, but a blanker
     *  that clips a syllable onset is a fault a listener should opt into, not discover. */
    void  setNoiseBlankerHf(bool on) { nbxOn_.store(on, std::memory_order_relaxed); }
    bool  noiseBlankerHf() const { return nbxOn_.load(std::memory_order_relaxed); }
    /** Fraction of samples being blanked, 0..1. This is the DIAGNOSTIC that matters: it tells an
     *  owner whether they have an impulse-noise problem at all, which is otherwise guesswork. */
    float noiseBlankRate() const { return nbRate_; }
    void  setCeq(bool on) { ceqOn_.store(on, std::memory_order_relaxed); }
    bool  ceq() const { return ceqOn_.load(std::memory_order_relaxed); }
    bool  ceqEngaged() const { return ceqEngaged_; }
    float ceqEffort() const { return ceqEffort_; }
    int   ceqWhy() const { return ceqWhy_; }
    float multipathAfterCeq() const { return ceqOut_.depth(); }
    /** ★ What IMS's multipath suppression is asking of the L-R corner, in Hz — 0 when it is not
     *    acting, or when the noise curve had already asked for something narrower (in which case
     *    IMS is not the reason for the blend and must not be credited with it). */
    float imsBlendHz() const { return imsBlendHz_; }
    /** Why IMS is not acting — see the note by imsWhy_'s assignment. 0 = it IS acting. */
    int   imsWhy() const { return imsWhy_; }
    /** The audio high-cut corner now in use (Hz; 15000 = untouched). */
    float audioHiCutHz() const { return audioHiCutHz_; }
    /** Weak-signal processing (high-blend + audio high-cut). ON by default: it only ever acts on
     *  a signal that needs it, and a listener who never touches it should get the better sound. */
    void setWeakSignalProc(bool on) { weakProcOn_.store(on, std::memory_order_relaxed); }
    bool weakSignalProc() const { return weakProcOn_.load(std::memory_order_relaxed); }
    /** IMS — the adaptive IF, and where the multipath responses will live. ON by default: like the
     *  noise treatment it only acts when the evidence says it will help. */
    void setIms(bool on) { imsOn_.store(on, std::memory_order_relaxed); }
    bool ims() const { return imsOn_.load(std::memory_order_relaxed); }
    /** Adaptive IF width in Hz (0 = wide open). Settable directly so a test can measure whether
     *  narrowing actually BUYS anything before any policy is built on top of it. */
    void setIfBandwidth(double hz) { ifBwReq_.store(hz, std::memory_order_relaxed); }
    double ifBandwidth() const { return ifBwHz_; }
    /** ★★★ AUTO BANDWIDTH IS A SECOND REQUESTER OF THE SAME FILTER, AND IT MUST NOT SHARE THE
     *      SAME SLOT. Both IMS and the TEF-style auto bandwidth narrow the adaptive IF, and both
     *      used to write ifBwReq_ — so IMS overwrote every auto request on the very next pass.
     *      With IMS OFF it is worse still: that branch stores 0.0 ("wide open") continuously, so
     *      auto bandwidth was cancelled about fifteen times a second and the applied width read
     *      back as 0 for ever. Stuart spotted it from the outside: "i see what youve done, its in
     *      with the IMS narrowing."
     *  ★★ THEY ANSWER DIFFERENT QUESTIONS AND BOTH ANSWERS ARE VALID. IMS narrows against a strong
     *     NEIGHBOUR; auto bandwidth narrows a WEAK SIGNAL toward its own occupied width. So they
     *     are combined rather than arbitrated — the narrower request wins, which is the only
     *     answer that satisfies both. */
    void setAutoBandwidth(double hz) { autoBwReq_.store(hz, std::memory_order_relaxed); }
    /** ★★ V12 AM AUTO BANDWIDTH (AM, SAM, SAM-U/L, ECSS-U/L, AM stereo) — SyncAm measures and cuts by itself;
     *  this is only the switch. ON by default, like the FM one. The listener's width stays the ceiling. */
    /*  ★★★ b101: in the AM family AUTO CHOOSES THE WIDTH (SyncAm::setAutoRange, 2.5…9 kHz a side; ECSS 2.5…6 kHz), so
     *  switching it rebuilds the chain: ON builds AUTO's own channel (±10 kHz, ECSS ±6.5 kHz — wide enough to SEE a
     *  neighbour, the cut is SyncAm's), OFF builds the listener's width again. */
    /** ★★★ b103 AUTO BANDWIDTH STYLE — SyncAm::setAutoStyle (0 DEFAULT, 1 CLEANER, 2 FIDELITY). The listener's own; applied
     *  to the detector (and the binaural pair's) at the next block. Any thread. */
    void setAmAutoStyle(int s) { amAutoStyle_.store(s < 0 || s > 2 ? 0 : s, std::memory_order_relaxed); }
    int amAutoStyle() const { return amAutoStyle_.load(std::memory_order_relaxed); }
    void setAmAutoBandwidth(bool on) {
        const bool was = amAutoBw_.exchange(on, std::memory_order_relaxed);
        if (was != on && isAmFamily(mode_)) dirty_ = true;
        // ★★★ b101 SSB opened past the listener's top: the chain's width follows the switch (ssbChainBw_)
        if (was != on && isSsbSide(mode_) && apbOpenHz_.load(std::memory_order_relaxed) > bwHz_) requestChainWidth_();
    }
    /** ★★★ b101 (Stuart 12-04) WHERE SSB AUTO MAY OPEN PAST THE LISTENER'S TOP BY ITSELF — the server says, when the dial
     *  moves (vibebands::ssbAutoMayOpen: anywhere but an amateur band of its band plan — Stuart 12-04): the
     *  measurement ceiling in Hz (AutoPassband::kOpenHz), 0 = not here. While AUTO is on in USB/LSB and this is wider than
     *  the listener's width, the chain demodulates to it and AutoPassband keeps the listener's top until the voice's own
     *  correlation shows more. Anything else — AUTO off, another mode, 0, or a listener already as wide — is exactly the
     *  chain it always was. Any thread; applied at the next block. */
    void setAutoPassbandOpen(double hz) {
        const double was = apbOpenHz_.exchange(hz > 0.0 ? hz : 0.0, std::memory_order_relaxed);
        if (was != hz && isSsbSide(mode_) && amAutoBw_.load(std::memory_order_relaxed)
            && (was > bwHz_ || hz > bwHz_)) requestChainWidth_();
    }
    double autoPassbandOpen() const { return apbOpenHz_.load(std::memory_order_relaxed); }
    /** True while the SSB chain runs wider than the listener's width for AUTO (the report draws AUTO's top from it). */
    bool autoPassbandOpenNow() const { return ssbChainBw_() > bwHz_ + 0.5; }
    /** ★★ b101 A LARGE JUMP — a typed or clicked frequency, a bookmark, a band change (the caller decides: the server
     *  calls it when the dial moves more than kAmAutoJumpHz) — starts AM-family AUTO afresh at the mode's default width
     *  (±5 kHz; ECSS the listener's own) instead of carrying the last station's (Stuart 12-03: tuned from 549 to 6130 and
     *  AUTO kept 549's 3.8 kHz — "when doing large jumps like that, starting from 5 kHz should be the default. If tuning
     *  up and down neighbouring stations with the tuning keys … auto BW can stay as it is today"). Applied by the DSP
     *  thread at the next block. */
    void amAutoNewStation() { amAutoFresh_.store(true, std::memory_order_relaxed); }
    static constexpr double kAmAutoJumpHz = 20000.0;
    static constexpr double kAmAutoMinHz = 2500.0, kAmAutoMaxHz = 9000.0, kAmAutoChanHz = 10000.0;
    static constexpr double kEcssAutoMaxHz = 6000.0, kEcssAutoChanHz = 6500.0;
    /** True while the chain is AUTO's (built with AM-family AUTO on). */
    bool amAutoChain() const { return amAutoChain_; }
    bool amAutoBandwidth() const { return amAutoBw_.load(std::memory_order_relaxed); }
    /** The AM family's lock / carrier offset / applied edges / pilot — a copy taken once per block. */
    /** ★★ b101 the AM family's status; `notchHz` also reports the WHISTLE NOTCH (setHetNotch) while it cancels a tone and
     *  SyncAm's own auto-bandwidth notch is not set — the readout every client already draws ("NOTCH 5015 Hz"). */
    SyncAm::Status amSyncStatus() const {
        SyncAm::Status s; { std::lock_guard<std::mutex> lk(amStMtx_); s = amSt_; }
        if (s.notchHz == 0.0f) s.notchHz = hetHz_.load(std::memory_order_relaxed);
        return s;
    }
    /** ★★ b101 THE WHISTLE NOTCH (het_notch.h): the AM family's carrier-aware heterodyne canceller — only where the channel
     *  IQ shows a neighbour's carrier AND its beat stands out in the audio; otherwise the samples are not touched. ON by
     *  default; the host sets each listener's choice. Applied after the AGC and the resampler, before the hiss ease and any
     *  NR. Read at the next block. */
    void setHetNotch(bool on) { hetOn_.store(on, std::memory_order_relaxed); }
    bool hetNotch() const { return hetOn_.load(std::memory_order_relaxed); }
    /** The most prominent tone being cancelled (audio Hz, negative = a neighbour below our carrier), 0 = none; and how many. */
    float hetNotchHz() const { return hetHz_.load(std::memory_order_relaxed); }
    int hetNotchTones() const { return hetTones_.load(std::memory_order_relaxed); }
    /** INSIDE THE AUDIO CALLBACK ONLY: what the whistle notch subtracted from this (mono) block — `n` samples — or nullptr
     *  when it changed nothing. A shared dial adds it back for a listener who switched the notch off. */
    const float* hetEstimate(int& n) const { n = hetEstN_; return hetEstN_ > 0 ? hetEst_ : nullptr; }
    /** ★★ b101 ELECTRIC NOTCH (mains_notch.h): the listener's mains hum / buzz canceller — 50 or 60 Hz and only the harmonics
     *  measured present. OFF by default; the AM family and SSB only; stands aside while a decoder reads this receiver
     *  (setHissEaseHold). After the whistle notch, before the hiss ease and any NR. Read at the next block. */
    void setMainsNotch(bool on, int gridHz) { mainsGrid_.store(gridHz == 60 ? 60 : 50, std::memory_order_relaxed); mainsOn_.store(on, std::memory_order_relaxed); }
    bool mainsNotch() const { return mainsOn_.load(std::memory_order_relaxed); }
    /** ★★ V12 EXPORT FOR ANALYSIS: Callbacks::clean fires while on (one copy of the block on the AM-stereo path, nothing
     *  extra on the others). Off by default — off costs one relaxed load per block. Read at the next block. */
    void setCleanTap(bool on) { cleanTap_.store(on, std::memory_order_relaxed); }
    bool cleanTap() const { return cleanTap_.load(std::memory_order_relaxed); }
    int mainsNotchGrid() const { return mainsGrid_.load(std::memory_order_relaxed); }
    /** Harmonics being subtracted now (0 = none). */
    int mainsNotchActive() const { return mainsActive_.load(std::memory_order_relaxed); }
    /** ★★ V12 SSB / CW auto bandwidth (AutoPassband) — the SAME switch as the AM family's (setAmAutoBandwidth): one
     *  AUTO per listener, acting in whichever mode can use it. The applied AUDIO passband (0 Hz = the dial's zero beat). */
    AutoPassband::Status autoPassbandStatus() const { std::lock_guard<std::mutex> lk(amStMtx_); return apbSt_; }
    bool autoPassbandActive() const { return mode_ == Mode::SSB_USB || mode_ == Mode::SSB_LSB || mode_ == Mode::CW; }
    /** Bench only: pin SSB/CW auto's passband (audio Hz; hi ≤ 0 = automatic). Read at the next block. */
    void setAutoPassbandForce(float lo, float hi) { apbForceLo_.store(lo); apbForceHi_.store(hi); }
    /** ★★★ b101 While a decoder reads this pipeline's audio: SSB AUTO keeps 300–2700 Hz (AutoPassband::setKeep). Read at
     *  the next block. */
    void setAutoPassbandKeep(bool on) {
        const bool was = apbKeep_.exchange(on, std::memory_order_relaxed);
        // ★★★ b101 a decoder arriving / leaving takes the opened SSB chain back to / away from the listener's width
        if (was != on && isSsbSide(mode_) && amAutoBw_.load(std::memory_order_relaxed)
            && apbOpenHz_.load(std::memory_order_relaxed) > bwHz_) requestChainWidth_();
    }
    /** ★★ b101 HISS EASE (hiss_ease.h): this listener's SNR-driven treble ease — USB/LSB, the AM family and NFM Voice, applied after
     *  the AGC and the resampler (before any NR the host runs on the callback's audio). Off by default here; the host
     *  sets the listener's choice. Read at the next block. */
    /** ★★ b101 BINAURAL AM (Stuart 12-04) — this listener's choice: in the AM family (not AM stereo, which is already
     *  two channels) the detector becomes the two-sideband coherent split, LOWER sideband LEFT, UPPER RIGHT (SyncAm::
     *  setBinaural), and the audio callback gets STEREO. One linked AGC across both ears (never two that pan), the hiss
     *  ease the same on both. Plain AM, DSB, SAM-U/L and ECSS go to the carrier-locked two-sided detector while it is on.
     *  Switching it rebuilds the chain (only while in the AM family). Any thread. */
    void setBinauralAm(bool on) {
        const bool was = binAm_.exchange(on, std::memory_order_relaxed);
        if (was != on && isAmFamily(mode_) && mode_ != Mode::AM_STEREO) dirty_ = true;
    }
    bool binauralAm() const { return binAm_.load(std::memory_order_relaxed); }
    /** True while the chain built is Binaural AM (the callback's audio is L = lower side, R = upper). */
    bool binauralAmActive() const { return binAmActive_; }
    /** ★★ b102 BINAURAL AM ON A SHARED DIAL (Stuart 12-05: "decode binaural as the default and then fold back to mono for
     *  listeners who dont want it") — the BINAURAL PAIR AS A SIDE OUTPUT. The callback's audio stays exactly today's mono
     *  (every non-binaural listener bit-identical to b101); alongside it a second detector (SyncAm, two-sided SAM, set up
     *  exactly as setBinauralAm's) on the same channel IQ makes L = lower sideband, R = upper, through its own linked AGC,
     *  resamplers, whistle notch, electric notch and hiss ease — the very pair a listener with their own pipeline hears.
     *  binauralPair() hands it out INSIDE the audio callback (as hetEstimate). The AM family only (not AM stereo, not while
     *  setBinauralAm already makes the callback's audio the pair). Switching it rebuilds the chain. Any thread. */
    void setBinauralPair(bool on) {
        const bool was = binPair_.exchange(on, std::memory_order_relaxed);
        if (was != on && isAmFamily(mode_) && mode_ != Mode::AM_STEREO) dirty_ = true;
    }
    bool binauralPairWanted() const { return binPair_.load(std::memory_order_relaxed); }
    bool binauralPairActive() const { return binPairActive_; }
    /** ★★ b102 BENCH ONLY (tool-binaural-coherence, tests): bypass the Binaural AM coherence hiss filter, to hear / measure
     *  Binaural AM as b101 shipped it. Never a listener control — in Binaural AM the filter is always on. */
    void setBinauralCoherenceBench(bool bypass) { binCohOff_.store(bypass, std::memory_order_relaxed); }
    /** ★★ b102 The coherence filter's per-bin gain on the audio this callback is handing out (the own pipeline's Binaural AM /
     *  the shared dial's pair) — for the listener's linked NR to cap the combined cut (VoiceNR::setPriorGain). nullptr when
     *  the chain is not Binaural AM (AM stereo, mono, any other mode) or the filter is bypassed. Inside the audio callback. */
    const float* binauralCoherenceGain(int& k) const {
        k = 0; return binAmActive_ && binCoh_ && !binCohOff_.load(std::memory_order_relaxed) ? binCoh_->gains(k) : nullptr; }
    /** ★★ True when that gain is the side blend's hiss-only figure (BinauralCoherence::gainsHissOnly): credit, no cap. */
    bool binauralCoherenceHissOnly() const { return BinauralCoherence::sShipMode == BinauralCoherence::Mode::SideBlend || BinauralCoherence::sShipMode == BinauralCoherence::Mode::Comparator || BinauralCoherence::sShipMode == BinauralCoherence::Mode::ComparatorBlend; }
    const float* binauralPairCoherenceGain(int& k) const {
        k = 0; return pairN_ > 0 && binCohP_ && !binCohOff_.load(std::memory_order_relaxed) ? binCohP_->gains(k) : nullptr; }
    /** ★★ b102 BENCH ONLY (tool-loudness-level, tests): bypass the loudness leveller (= the audio before b102).
     *  Never a listener control — it is part of the AM audio chain. */
    void setLoudnessLevellerBench(bool bypass) { levOff_.store(bypass, std::memory_order_relaxed); }
    /** The leveller's gain (dB) for the block just handed to the audio callback (0 outside the AM family), the station's
     *  level it has learned (K-weighted, gated, dBFS; NaN = not yet), and its state (bit 0 = held in a fade, bit 1 = the
     *  new-station fast rules). Readouts for the bench and tests. */
    float levellerGainDb() const { return levGainDb_.load(std::memory_order_relaxed); }
    float levellerLufs() const { return levLufs_.load(std::memory_order_relaxed); }
    int levellerState() const { return levState_.load(std::memory_order_relaxed); }
    /** The pair for the block being handed to the audio callback — interleaved L,R at the output rate, `n` frames (the
     *  callback's own count). nullptr / 0 outside the callback, or while the pair is not being made. */
    const float* binauralPair(int& n) const { n = pairN_; return pairN_ > 0 ? pairIlv_.data() : nullptr; }
    void setHissEase(bool on) { hissOn_.store(on, std::memory_order_relaxed); }
    bool hissEase() const { return hissOn_.load(std::memory_order_relaxed); }
    /** Compute the shelf without applying it (a SHARED dial: each listener's client applies it from the side info). */
    void setHissEaseAdvise(bool on) { hissAdvise_.store(on, std::memory_order_relaxed); }
    /** A decoder runs on this receiver: the ease stands aside (0 dB, the samples untouched). */
    void setHissEaseHold(bool on) { hissHold_.store(on, std::memory_order_relaxed); }
    bool hissEaseHold() const { return hissHold_.load(std::memory_order_relaxed); }
    /** The shelf for the block just handed to the audio callback: gain (dB, ≤ 0; 0 = none) and corner (Hz; 0 = no
     *  family) — applied when hissEase(), advisory otherwise. Any thread. */
    float hissEaseDb() const { return hissDb_.load(std::memory_order_relaxed); }
    float hissEaseCornerHz() const { return hissCorner_.load(std::memory_order_relaxed); }
    /** Which family a mode is in: NFM only in VOICE (Stuart 12-04 — RAW stays exact for the decoders downstream); Off for
     *  WFM, NFM RAW, CW. */
    static HissEase::Family hissFamily(Mode m, bool nfmVoice = false) {
        if (m == Mode::SSB_USB || m == Mode::SSB_LSB) return HissEase::Family::Voice;
        if (isAmFamily(m)) return HissEase::Family::Music;
        if (m == Mode::NFM && nfmVoice) return HissEase::Family::Nfm;
        return HissEase::Family::Off;
    }
    bool amSyncActive() const { return isAmFamily(mode_); }
    /** Bench only: switch auto bandwidth's arms (1 noise, 2 interference, 4 MRC, 8 notch); default 0xE. */
    void setAmAutoArms(unsigned mask) { amArms_.store(mask, std::memory_order_relaxed); }
    /** Bench only (A/B of SAM's own parts): 1 = AGC ceiling 256 as envelope AM, 2 = no carrier levelling,
     *  4 = no envelope safety net. Read at the next rebuild. */
    void setAmBenchFlags(unsigned f) { amBench_ = f; dirty_ = true; }
    void setAmInterfRatio(float r) { amIRatio_.store(r, std::memory_order_relaxed); }
    double autoBandwidth() const { return autoBwReq_.load(std::memory_order_relaxed); }
    /** How much better (dB) the signal would measure with the IF narrowed to ifCandidateHz().
     *  Positive = narrowing helps. Measured continuously on a shadow copy of the real signal. */
    float  ifGainDb() const { return ifGainDb_; }
    /** ★★ FOR THE LISTENER'S NR (VoiceNR::setInputGainDb / setCarrierDb), read by the audio callback for the block it is
     *  handed: the total gain (dB) the AGC — and in synchronous AM the carrier levelling — applied to that block's audio,
     *  and the AM family's carrier level (dB, input units; NaN for every other mode). */
    float  audioGainDb() const { return audioGainDb_.load(std::memory_order_relaxed); }
    /** ★★ b102 the same readout for the Binaural AM SIDE PAIR (setBinauralPair): its own linked AGC × detector level ×
     *  its own leveller — the gain the listener NR on the pair's ears must be told, not the mono's. */
    float  pairAudioGainDb() const { return pairAudioGainDb_.load(std::memory_order_relaxed); }
    float  carrierDb() const { return carrierDb_.load(std::memory_order_relaxed); }
    /** ★★★ b101 THE METER'S DISPLAY SNR (SnrPeakMeter: peak over floor at a fixed 100 Hz RBW, off this pipeline's own
     *  baseband) — `sig.snrPk`. Display only: squelch, Adaptive NR and the decoders keep the channel SNR. NaN = none yet
     *  (or WFM). Any thread. */
    float  snrPkDb() const { return snrPk_.snrDb(); }
    /** ★★★ b101 the CHANNEL SNR off the same meter (SnrPeakMeter::chanSnrDb) — `sig.snr` where it has one: what Adaptive
     *  NR, the scanner and auto squelch decide on. NaN = none yet (the host falls back to its own estimator). ★★★ 12-11
     *  measured in WFM too — there it is the MPX gap's (fmGapStep_), not this meter's. ★★★ 12-11 snrPkDb() runs in WFM
     *  too now (the DISPLAY figure, SnrPeakMeter's WFM rule), so snrPkOff() is false there. */
    float  chanSnrDb() const { return wfmChan_.load(std::memory_order_relaxed) ? fmGapSnr_.load(std::memory_order_relaxed) : snrPk_.chanSnrDb(); }
    /** ★★★ 12-11 WFM's CHANNEL SNR, raw: the MPX gap's noise against FULL deviation, dB (−10·log10 of the 15–19 kHz gap's
     *  mean square, the multiplex scaled 75 kHz = 1) — before kFmGapCnDb. NaN = none yet / not WFM. Tests + diagnostics. */
    float  fmGapRawDb() const { return fmGapRaw_.load(std::memory_order_relaxed); }
    /** ★★★ 12-11 THE GAP-TO-C/N CALIBRATION: a WFM signal over white noise above threshold reads fmGapRawDb = C/N in the
     *  passband (200 kHz) + this, mono or stereo (vibeserver/test-wfm-chan-snr). chanSnrDb() in WFM = raw − this. */
    static constexpr float kFmGapCnDb = 36.0f;
    /** ★★★ 12-11 the gap meter's hold through a front-end step (fmGapHoldNow_): after a hole; the most an episode may hold
     *  in total; the event-free time that ends an episode. */
    static constexpr double kFmGapHoleHoldSec = 0.1, kFmGapMaxHoldSec = 2.0, kFmGapQuietSec = 1.0;
    /** Blocks the gap meter held (dropped) through a front-end step. Diagnostics / tests. */
    unsigned fmGapHolds() const { return fmGapHolds_.load(std::memory_order_relaxed); }
    /** ★★★ 12-11 the two gaps' own raw figures (as fmGapRawDb, each on the 17 kHz scale): fmGapRawDb is the higher (the
     *  lower noise). Hi NaN = no upper gap (narrow width / none yet). Tests + diagnostics. */
    float fmGapLoRawDb() const { return fmGapLoRaw_.load(std::memory_order_relaxed); }
    float fmGapHiRawDb() const { return fmGapHiRaw_.load(std::memory_order_relaxed); }
    /** The listener width (and the audio IF, else the shadow's wide copy is used) the upper gap needs: 60–72 kHz of noise
     *  each side of the carrier inside it. */
    static constexpr double kFmGapHiMinBwHz = 150000.0;
    /** ★★★ b102 THE AM PROGRAMME SNR (ProgrammeSnrMeter, Stuart 12-05): the programme over the noise, mirrored sidebands on
     *  the channel IQ — what curve D, Adaptive NR and the leveller's boost cap judge "how weak" by in the AM family. NaN =
     *  none yet, or a mode it does not run in (everything but AM / SAM / SAM-U/L / DSB / Binaural AM). Any thread. */
    float  programmeSnrDb() const { return psnr_.snrDb(); }
    float  programmeBandSnrDb(int b) const { return psnr_.bandSnrDb(b); }
    float  programmeQuadOverFloorDb() const { return psnr_.quadOverFloorDb(); }   ///< diagnostics (ProgrammeSnrMeter)
    /** ★★★ b102 the SNR ADAPTIVE NR decides on (VoiceNR::setChannelSnrDb) — the host passes its channel SNR (sig.snr); in a
     *  mode with a programme SNR that reading, referred to the channel-SNR scale (+kProgNrOffDb), replaces it. Any thread. */
    float  nrSnrDb(float chanSnr) const {
        if (!sProgSnrNr.load(std::memory_order_relaxed)) return chanSnr;   // ★ OFF by default: NR's input exactly as b101
        const float p = psnrOff_.load(std::memory_order_relaxed) ? NAN : psnr_.snrDb();
        return std::isfinite(p) ? p + kProgNrOffDb : chanSnr;
    }
    /** ★★★ b102 THE SWITCH for Adaptive NR on the programme SNR — process-wide, OFF by default (Stuart 12-05: "revert NR
     *  back to how it was yesterday" — NR's input stays b101's until he asks). On: nrSnrDb as above. Any thread. */
    static inline std::atomic<bool> sProgSnrNr{false};
    /** ★★★ b102 the CALIBRATION (an offset per consumer): Radio Caroline 648 kHz as captured
     *  (~/VibeSDR-test-audio/am-hiss-caroline-648 — display SNR 41–42, the station curve D was set on) makes the SAME
     *  decisions as on the carrier figures: strong clean stations unchanged, a weak programme under a strong carrier now acts
     *  weak. Display-SNR scale (curve D, the leveller's boost cap) and channel-SNR scale (Adaptive NR). */
    static constexpr float kProgDispOffDb = 29.3f;   // Caroline: display 41.8 − programme 12.5
    static constexpr float kProgNrOffDb = 10.2f;     // Caroline: channel 22.7 − programme 12.5
    static bool progSnrMode_(Mode m) { return isAmShaped(m) && m != Mode::AM_STEREO; }
    /** ★★★ b102 BENCH ONLY (tool-programme-snr, tests): the consumers back on the carrier-based figures (= b101's
     *  decisions). The meter keeps measuring. Never a listener control. */
    void setProgrammeSnrBench(bool bypass) { psnrOff_.store(bypass, std::memory_order_relaxed); }
    /** ★ True while the display SNR is deliberately NOT measured (WFM, or spectrum only — DAB) — so a host holding the last reading across a
     *  pipeline rebuild knows when to let it go. Any thread. */
    bool   snrPkOff() const { return snrPkOff_.load(std::memory_order_relaxed); }
    /** ★ How much of the INPUT is flat, as a fraction of its rate (the guard band's limit): 0.45 for a capture (the
     *  default), less for a channelizer slice whose outer quarter is tapered. Any thread; applied at the next block. */
    void   setSnrFlatFrac(double f) { snrFlatFrac_.store(f, std::memory_order_relaxed); }
    /** ★★★ 12-11 True while there is NO channel SNR to hold (spectrum only — DAB): the host lets its held reading go. In
     *  every demodulated mode, WFM included, chanSnrDb() is measured. Any thread. */
    bool   chanSnrOff() const { return chanOff_.load(std::memory_order_relaxed); }
    /** ★ Diagnostics for the test: how many times each IF filter has actually been DESIGNED. The
     *  shadow is told its bandwidth on every evaluation, so without an early-out these climb
     *  forever — an allocation and a discarded filter history, on the DSP thread, about fifteen
     *  times a second. */
    unsigned ifRebuilds() const { return adaptIf_.rebuilds(); }
    unsigned shadowRebuilds() const { return shadowIf_.rebuilds(); }
    double ifCandidateHz() const { return shadowBwHz_; }

private:
    void rebuildAudio();
    /** Apply bwHz_ by retuning the final (selectivity) filter in place — no rebuild, no
     *  reallocation, no cleared buffers. False means the chain cannot absorb this width and
     *  the caller must fall back to rebuildAudio(). */
    bool applySmoothBandwidth();
    // config
    std::atomic<bool> spectrumOnly_{false};
    double sampleRate_ = 0.0, fftRate_ = 20.0, offsetHz_ = 0.0, bwHz_ = 10000.0;
    int fftSize_ = 1024, outRate_ = 48000;
    Mode mode_ = Mode::AM;
    Callbacks cb_{};
    bool dirty_ = true;
    unsigned rebuilds_ = 0;                  // see rebuildCount()

    // spectrum
    std::unique_ptr<ComplexFFT> cfft_;
    std::vector<float> win_, specBuf_, specDb_;
    // ── the optional spectrum worker — see setSpectrumThread ──
    bool specThreadWant_ = false;            // asked for (or VIBE_SPEC_THREAD=1)
    bool specThreadOn_   = false;            // running; while true ONLY the worker touches cfft_
    std::thread specThread_;
    std::mutex  specM_;
    std::condition_variable specCv_;
    /* ★★★ A SMALL FIFO, NOT ONE SLOT (2026-10-16). With one slot a frame could only be handed over once
     *  per feed(): the finished frame was collected at the TOP of the next feed, so every further emit
     *  point inside the same block found the slot still busy or still full and was dropped. Any block
     *  longer than one spectrum stride lost frames — measured with a 2.048 MS/s capture at 80 FFT/s:
     *  32768-sample blocks 62 FFT/s, 65536 31, 131072 15.5, on an idle Mac. The server logged it
     *  ("SPEC RATE: engine emitting 9.4 fps, asked 20.0"). Now finished frames are delivered at every
     *  emit point too, and up to kSpecQ windows may be in flight; a frame is dropped only when all are.
     *  ★ Cost: kSpecQ × fftSize × 12 bytes (1.5 MB at 32768), on the one pipeline that has a spectrum.
     *  Slot i holds window/result number i % kSpecQ; specFilled_ ≥ specComputed_ ≥ specDelivered_. */
    static constexpr int kSpecQ = 4;
    std::vector<cf32>  specWorkQ_[kSpecQ];   // a window in flight — the worker's from fill to compute
    std::vector<float> specDoneQ_[kSpecQ];   // its result — the DSP thread's from compute to delivery
    unsigned long long specFilled_ = 0, specComputed_ = 0, specDelivered_ = 0;   // under specM_
    bool  specStop_ = false;
    std::atomic<unsigned> specDropped_{0};
    void startSpecThread_();
    void stopSpecThread_();
    void deliverSpecFrames_();               // DSP thread: every finished frame, oldest first
    // ── the optional demod worker — see setDemodThread ──
    static constexpr int kDemodQ = 32;       // ★ ring slots — the most a deep queue may hold (setDemodQueueDepth)
    int  demodDepth_ = 4;                    // channel blocks in flight (4 = every pipeline's own, as always)
    int  demodIdleWaiters_ = 0;              // ★ threads waiting on demodIdleCv_ (under demodM_) — nobody waits, nobody is woken
    int  demodResume_() const { return demodDepth_ > 4 ? demodDepth_ / 2 : demodDepth_ - 1; }
    bool demodThreadWant_ = false, demodOn_ = false;
    bool background_ = false;                // ★ setBackground: the workers' names (and so their rung)
    std::thread demodThread_;
    std::mutex  demodM_;
    std::condition_variable demodCv_, demodIdleCv_;
    std::vector<cf32> demodQ_[kDemodQ];
    int  demodQn_[kDemodQ] = {};
    bool demodQGap_[kDemodQ] = {};           // ★ the hole travels WITH its block — see noteInputGap
    float demodQGuard_[kDemodQ] = {};        // ★ …and so does a gain step's hold — see noteGainStep
    std::vector<cf32> demodIn_;              // the worker's channel buffer for the block in hand
    int  demodHead_ = 0, demodCount_ = 0;
    bool demodBusy_ = false, demodStop_ = false;
    std::atomic<unsigned> demodWaits_{0};
    void startDemodThread_();
    void stopDemodThread_();
    void flushDemod_();
    void enqueueDemod_(const cf32* ch, int nc, bool gap, float guardSec = 0.0f);
    void demodTail_(std::vector<cf32>& chB, int nc, bool gap, float guardSec = 0.0f);
    int specFill_ = 0;          // samples gathered toward the next frame
    // ── Overlapping spectrum window ────────────────────────────────────────
    // ★★★ WHY THIS IS A RING AND NOT A GATHER. Disjoint blocks cap the frame rate at
    // sampleRate/fftSize, because each frame consumes fftSize fresh samples and there are
    // only so many per second. At 912 kHz with a 16384-point FFT that ceiling is 55.7
    // FFTs/s, which after FFT_AVG=4 emits 13.9 fps — and it is exactly why 20 fps was asked
    // for and ~14 arrived on every client, for months, looking like a throttle. Nothing was
    // throttling: we were asking for 1.31 M samples/s from a radio that supplies 912 k.
    // Overlapping decouples the two — a frame every `stride` samples, each one FFT-ing the
    // most recent fftSize, so the rate is limited by CPU rather than by arithmetic.
    // ★ The cost is one copy per FRAME (not per sample — that is the O(n*fftSize) trap the
    // original comment rightly avoided): ~2.6 MB/s at 20 fps, next to nothing.
    std::vector<float> specRing_;   // fftSize complex samples, most-recent-wins
    int       specRingW_    = 0;    // write cursor (in complex samples)
    long long specRingFill_ = 0;    // samples seen since reset — warm-up guard
    long long sinceEmit_    = 0;    // samples since the last frame
    // Input samples between emitted frames. Atomic: setFftRate() writes it from
    // the control thread while feed() reads it on the DSP thread.
    std::atomic<int> specStride_{0};
    long long sinceFrame_ = 0;

    // audio DDC chain
    // ── Zoom spectrum ──────────────────────────────────────────────────────
    std::unique_ptr<ZoomSpectrum> zoom_;
    bool sharedChannels_ = false;
    bool channelInput_ = false;   // ★ b101 setChannelInput
    std::atomic<double> zoomOffReq_{0.0}, zoomSpanReq_{0.0};
    std::atomic<double> zoomSpanOut_{0.0}, zoomOffOut_{0.0};
    std::atomic<bool>   zoomPrimedOut_{false};
    std::atomic<double> zoomRateReq_{15.0};
    std::atomic<bool>   zoomDirty_{false};
    std::atomic<int>    zoomBins_{1024};
    ZoomSpectrum::LogFn zoomLog_;

    NCO nco_;
    // Decimation CASCADE, not one filter. Filter cost scales with the rate it runs
    // at, so decimating 50:1 in one step needs ~750 taps at the full input rate;
    // split into 5x5x2 the early stages need only ~9-17 (they just stop aliases
    // folding into the channel) and the narrow channel filter runs last, slowest,
    // and cheapest. Same audio, ~3x less CPU. See rebuildAudio().
    std::vector<std::unique_ptr<FirDecimator>> decs_;
    std::unique_ptr<AmDemod> am_;
    /** ★★ V12 the AM family's detector (plain AM included — with auto bandwidth off it IS AmDemod). */
    std::unique_ptr<SyncAm> sync_;
    std::atomic<float> audioGainDb_{0.0f}, carrierDb_{NAN};   // see audioGainDb()
    std::atomic<float> pairAudioGainDb_{0.0f};               // see pairAudioGainDb()
    void publishNrLevels_(float agcGain);
    std::atomic<double> apbOpenHz_{0.0};   // ★★★ b101 setAutoPassbandOpen
    /** The width the SSB chain is built / retuned for: the listener's, or AUTO's open ceiling (setAutoPassbandOpen). */
    double ssbChainBw_() const {
        const double o = apbOpenHz_.load(std::memory_order_relaxed);
        /* ★★★ NEVER WHILE A DECODER READS THIS LISTENER (its IQ tap or its audio: setDecoderTap / setAutoPassbandKeep). The
         *  wider chain runs at another channel rate (NAVTEX 518, measured: 12 → 16 kS/s), so the tap a decoder reads would
         *  no longer be bit for bit the one it reads with AUTO capped — 2450 → 2429 characters, FEC repaired 254 → 195,
         *  the pipeline's CPU 0.12 → 0.23 %. Data modes keep exactly today's chain; opening is for listening. */
        if (decTapHz_.load(std::memory_order_relaxed) > 0.0 || apbKeep_.load(std::memory_order_relaxed)) return bwHz_;
        return isSsbSide(mode_) && amAutoBw_.load(std::memory_order_relaxed) && o > bwHz_ ? clampBwHz(mode_, o) : bwHz_;
    }
    /** A change of that width: the selectivity retune if the chain was built to take it, else a rebuild (feed decides). */
    void requestChainWidth_() { bwReq_.store(true, std::memory_order_relaxed); tuneReq_.store(true, std::memory_order_relaxed); }
    std::atomic<bool> amAutoBw_{false};   // ★★ OFF by default on every mode (Stuart, 2026-10-31) — the AUTO key switches it on
    unsigned amBench_ = 0;
    std::atomic<float> amIRatio_{0.0f};
    std::atomic<unsigned> amArms_{0xE};      // ★ the noise arm off by default — see SyncAm::armNoise_
    mutable std::mutex amStMtx_;
    SyncAm::Status amSt_{};
    std::vector<float> amR_, tmpLink_;     // AM stereo: the right channel; the linked AGC's level/gain
    std::atomic<bool> binAm_{false};       // ★★ b101 Binaural AM: the listener's switch
    bool binAmActive_ = false;             // …and whether the chain was BUILT for it (DSP thread)
    // ★★ b102 the binaural pair as a side output (setBinauralPair) — DSP thread only, except the flag
    std::atomic<bool> binPair_{false};
    bool binPairActive_ = false;
    std::unique_ptr<SyncAm> syncP_;
    WidthShelf widthS_, widthP_;   // ★★★ b103 the binaural width's treble cut: own pipeline / the pair (DSP thread)
    Agc agcP_;
    std::unique_ptr<RationalResampler> resampPL_, resampPR_;
    std::vector<float> pairL_, pairR_, pairLink_, pairOutL_, pairOutR_, pairIlv_;
    int pairN_ = 0;
    bool hetPLive_ = false, mainsPLive_ = false;
    HissEase hissP_;
    void pairTail_(int nc, int monoN);     // the pair's AGC → resamplers → notches → hiss ease, into pairIlv_
    // ★★ b102 the Binaural AM coherence hiss filter (Stronger, always on in Binaural AM): the own pipeline's, the pair's
    std::unique_ptr<BinauralCoherence> binCoh_, binCohP_;
    std::atomic<bool> binCohOff_{false};
    static std::unique_ptr<BinauralCoherence> makeBinCoh_(int rate);
    void cohStep_(BinauralCoherence* c, const SyncAm* s, float* l, float* r, int n);
    // ★★ b102 the programme loudness leveller (loudness_leveller.h; AM family, SSB/CW, NFM voice): the own pipeline's, the pair's. Demod
    //    thread's objects; the bench switch and readouts are atomics.
    LoudnessLeveller lev_, levP_;
    bool levLive_ = false, levPLive_ = false;
    std::atomic<bool> levOff_{false};
    std::atomic<float> levGainDb_{0.0f}, levLufs_{NAN};
    std::atomic<int> levState_{0};
    void levStep_(LoudnessLeveller& lv, bool& live, const SyncAm* s, float* l, float* r, int n);
    LoudnessLeveller::Kind levKind_() const;
    /** ★★ V12 SSB / CW auto bandwidth — built with the SSB demod, run only while amAutoBw_ is on. */
    std::unique_ptr<AutoPassband> apb_;
    bool apbWasOn_ = false;
    AutoPassband::Status apbSt_{};
    std::atomic<float> apbForceLo_{0.0f}, apbForceHi_{0.0f};
    std::atomic<bool> apbKeep_{false};   // ★★★ b101 a decoder reads this audio: AUTO keeps 300–2700 Hz
    // ★★ b101 hiss ease — the object is the demod thread's; the switches and readouts are atomics
    HissEase hiss_;
    std::atomic<bool> hissOn_{false}, hissAdvise_{false}, hissHold_{false}, hissRetune_{false};
    std::atomic<float> hissDb_{0.0f}, hissCorner_{0.0f};
    void hissStep_(float* l, float* r, int n);
    // ★★ b101 the whistle notch — the object is the demod thread's; the switch and readouts are atomics
    std::unique_ptr<HetNotch, HetNotchDel> het_;
    std::atomic<bool> hetOn_{true}, hetRetune_{false};
    std::atomic<float> hetHz_{0.0f};
    std::atomic<int> hetTones_{0};
    const float* hetEst_ = nullptr;
    std::vector<float> hetEstLev_;   // ★★ b102 the estimate with the loudness leveller's gain (levStep_)
    int hetEstN_ = 0;
    bool hetLive_ = false;
    void hetFeed_(const cf32* ch, int nc);
    void hetStep_(float* l, float* r, int n);
    // ★★ b101 ELECTRIC NOTCH — the object is the demod thread's; the switch, grid and readout are atomics
    std::unique_ptr<MainsNotch, MainsNotchDel> mains_;
    std::unique_ptr<HetNotch, HetNotchDel> hetP_;        // ★★ b102 the binaural pair's own (setBinauralPair)
    std::unique_ptr<MainsNotch, MainsNotchDel> mainsP_;
    std::atomic<bool> mainsOn_{false}, mainsRetune_{false};
    std::atomic<bool> cleanTap_{false};   // ★★ V12 EXPORT FOR ANALYSIS (setCleanTap)
    std::vector<float> cleanIlv_;         // the AM-stereo path's interleaved clean block (demod thread only)
    void cleanOut_(const float* l, const float* r, int n);
    std::atomic<int> mainsGrid_{50}, mainsActive_{0};
    bool mainsLive_ = false;
    int mainsRate_ = 0;
    void widthStep_(WidthShelf& w, float* l, float* r, int n);   // ★★★ b103
    void mainsStep_(float* l, float* r, int n);
    bool lastAmStereo_ = false;
    std::unique_ptr<FmDemod> fm_;
    std::unique_ptr<SsbDemod> ssb_;
    Agc  agc_;                              // audio AGC (AM/SSB/CW)
    bool useAgc_ = false;
    DcBlocker fmDc_;                        // discriminator DC = tuning error (FM only)
    bool useFmDc_ = false;

    // ── Non-finite stage tracer ────────────────────────────────────────────
    // ★★★ A NaN anywhere in the audio chain latches into the first recursive stage it
    // reaches and silences the radio until a retune. The guards make that self-healing, but
    // healing a fault is not the same as knowing where it comes from — so this records WHICH
    // STAGE first went non-finite, which is the only way to fix the source rather than the
    // symptom. Summing a block is the cheapest complete test (NaN and Inf both propagate
    // through addition) and costs a rounding error's worth of time next to the FIRs.
    // Reported on the TRANSITION only, so it cannot spam.
    const char* faultStage_ = nullptr;      // stage that first went bad, or nullptr
    unsigned    faultSeq_   = 0;            // bumps on each new onset
    bool        inFault_    = false;
    bool blockFinite_(const float* x, int n) const {
        float acc = 0.0f;
        for (int i = 0; i < n; ++i) acc += x[i];
        return std::isfinite(acc);
    }
    // Returns x unchanged; notes the first bad stage of this block.
    void trace_(const char* stage, const float* x, int n) {
        if (faultStage_ || n <= 0) return;              // already flagged this block
        if (!blockFinite_(x, n)) { faultStage_ = stage; lastFault_ = stage; ++faultSeq_; }
    }
    const char* lastFault_ = nullptr;   // ★ STICKY — see faultStage()

public:
    /** ★★ Name of the stage that most recently went non-finite, STICKY until the next one.
     *  It must not be per-block: the guards heal the fault within a block or two, while the
     *  reporter runs once a SECOND, so a live flag is always nullptr by the time anyone reads
     *  it — which is exactly how the first version printed no origin at all for a real event.
     *  A reporter that can only observe a state shorter than its own period sees nothing. */
    const char* faultStage() const { return lastFault_; }
    /** Increments once per fault ONSET — a change means a new event, not a continuing one. */
    unsigned faultSeq() const { return faultSeq_; }
private:
    std::unique_ptr<RealFir2> audioLpf_;    // WFM: 15 kHz (L+R / mono) LPF, two stages
    Deemphasis deemph_;                     // mono / L+R de-emphasis
    bool useDeemph_ = false;
    std::unique_ptr<RationalResampler> resamp_;     // mono / left
    // WFM stereo
    bool stereo_ = false;
    StereoPLL pll_;
    std::unique_ptr<RealFir2> lmrLpf_;      // L-R 15 kHz LPF after 38 kHz mix, two stages
    Deemphasis deemphR_;
    std::unique_ptr<RationalResampler> resampR_;    // right channel
    std::vector<float> lprBuf_, lmrBuf_, leftBuf_, rightBuf_, rOutBuf_, ilvBuf_;
    bool lastStereo_ = false;
    std::atomic<bool> stereoReport_{false};  // force one report even with no edge
    std::atomic<bool> stereoEnabled_{true};  // user force-mono toggle (off = mono)
    // ★★★ THE WEAK-SIGNAL PROCESSING SWITCH — high-blend and the audio high-cut together.
    //     Requested from the FM-DX community (tgcfabian, via Stuart, 2026-08-14) so it can be A/B'd:
    //     a DXer judging a marginal catch needs to hear what the receiver is DOING to it, and
    //     "off" is a legitimate reference point when comparing receivers. It was left automatic
    //     originally because a switch that does nothing on a strong signal is close to the control
    //     AGENTS.md forbids — but A/B is a real use, not a hypothetical one.
    std::atomic<bool> weakProcOn_{true};
    std::atomic<double> ifBwReq_{0.0};       // requested adaptive IF width, 0 = wide
    std::atomic<double> autoBwReq_{0.0};     // ★ the OTHER requester — see setAutoBandwidth
    // ★★★ IMS IS ITS OWN SWITCH, SEPARATE FROM THE NOISE TREATMENT. They answer different faults:
    //     NR (high-blend + high-cut) works on NOISE; this works on a NEIGHBOUR. Measured, they
    //     even want opposite actions — narrowing costs up to 10 dB against noise and gains 10 dB
    //     against a strong adjacent channel — so folding them into one button would mean a
    //     listener could not tell which of the two was helping (Stuart: "where is the IMS button").
    std::atomic<bool> imsOn_{true};
    std::atomic<bool> rdsEnabled_{true};     // see setRdsEnabled — shared-receiver economy
    float stereoBlend_ = 0.0f;               // smoothed L-R blend 0..1 (anti-screech)
    // ── HIGH-BLEND: the stereo hiss cure ─────────────────────────────────────────────────────
    // ★★★ A PLAIN BLEND WOULD THROW AWAY THE SEPARATION IT IS TRYING TO SAVE. Scaling L-R down
    //     broadband does remove the hiss, but it also collapses the image at ALL frequencies —
    //     mono by degrees. The hiss, though, is not spread evenly: FM noise power rises with the
    //     square of frequency, so it is concentrated at the top. So roll the TOP of L-R away and
    //     keep the bottom, which is where the ear places instruments anyway. That is the whole
    //     trick, and it is why a weak station can still sound stereo rather than merely quiet
    //     (Stuart, 2026-08-14: "blending the mono signal ... whilst hopefully preserving the
    //     stereo separation" — the frequency-selective form is how you get both).
    MpxNoiseMeter mpxNoise_;                 // measures the 15-19 kHz gap; see the class note
    /** ★★★ b101 THE MULTIPATH METER READS THE LAST STAGE's INPUT, NOT THE CHANNEL. It sat on the channel
     *  filter's OUTPUT, and that filter is -6 dB at ±100 kHz with a 50 kHz skirt: a strong, fully-modulated station
     *  (Heart, 75 kHz deviation plus RDS) swings into that skirt on every peak, and the envelope dips that makes ARE
     *  "multipath" to this meter. Our own selectivity read as a reflection: 0.10 on Heart through a 200 kHz channel,
     *  0.055 through 280 kHz, 0.025 through the gentle 250 kHz-rate filter — and IMS (> 0.06) blended L-R to ~14.5 kHz
     *  on a station the Advanced RDS instrument (wide, MpxMeasure) called "2.6 % · clean" (Stuart, rx33, 12-01).
     *  So it reads the input of the last decimation stage — only the anti-alias stages before it, ±(2-3) x the
     *  channel rate — on the DSP thread (feed), and hands its reading to the demod side through these atomics. */
    MultipathMeter wideMp_;
    std::atomic<float> wideMpDepth_{0.0f};
    std::atomic<bool>  wideMpOk_{true};
    long   wideGuardLeft_ = 0;              // DSP thread: our own gain step's hold, in tap samples
    double wideMpFs_ = 0.0;
    // ── CEQ ───────────────────────────────────────────────────────────────────────────────────
    // ★★★ MEASURED BEFORE AND AFTER, ALWAYS. multipath_ reads the signal as it ARRIVES; ceqOut_
    //     reads it as the equaliser leaves it. Two meters mean the feature scores itself on every
    //     real signal instead of being trusted — and a CMA equaliser that is making things worse
    //     is not a hypothetical: fed noise it will contort itself trying to correct randomness.
    ImpulseBlanker nb_;                     // ★ vectorised, every mode (was NoiseBlanker, WFM only)
    std::atomic<bool> nbOn_{true};
    std::atomic<bool> nbxOn_{false};        // ★ the audio-menu blanker, every mode but WFM
    float          nbRate_ = 0.0f;          // fraction of samples blanked, smoothed
    CmaEqualiser   ceq_;
    MultipathMeter ceqOut_;
    std::atomic<bool> ceqOn_{true};
    bool           ceqEngaged_ = false;
    float          ceqDwellSec_ = 0.0f;     // ★ b101 in time — see kCeqDwellSec
    float          ceqEffort_ = 0.0f;
    /** WHY the equaliser is not engaged: 0 running, 1 switched off, 2 signal too weak to equalise
     *  blindly, 3 nothing to correct. "Standing by" on its own left the owner unable to tell
     *  whether it had declined or failed (Stuart, 2026-08-14). */
    int            ceqWhy_ = 3;
    AdaptiveIf     adaptIf_;                 // PACS-alike: a narrower IF without a rebuild
    double         ifBwHz_ = 0.0;            // 0 = wide open / bypassed
    // ── The SHADOW receiver: would a narrower IF actually help THIS signal? ───────────────────
    // ★★★ MEASURED ON AIR RATHER THAN ASSERTED IN A LAB. Whether narrowing helps depends on the
    //     station, the neighbour and the noise, so the honest place to answer it is the listener's
    //     own aerial (Stuart, 2026-08-14: "add the benefit measurement in to the advanced rds
    //     box"). A second, narrower copy of the signal is demodulated alongside the real one and
    //     the two are compared — which also means the answer is visible BEFORE anything acts on
    //     it, so a policy can be judged rather than trusted.
    // ★★ DUTY-CYCLED. This is a whole extra front end; run on every block it would be a real cost
    //    on a Pi, where the RSP already runs the DSP near real time. One block in four is plenty
    //    for a figure that is smoothed over seconds anyway.
    AdaptiveIf     shadowIf_;
    FmDemod        shadowFm_;
    MpxNoiseMeter  shadowNoise_, shadowPilot_;   // 17 kHz gap, and the 19 kHz pilot
    MpxNoiseMeter  widePilot_;                   // the same pilot measure on the UNnarrowed signal
    std::vector<cf32> shadowBuf_;
    std::vector<float> shadowMpx_;
    // ★ b101 the shadow's duty cycle, in time (see demodTail_): on for >= kRefBlockSec of calls, then idle 3x as long
    bool           shadowOn_ = false;
    float          shadowRunSec_ = 0.0f, shadowIdleSec_ = 0.0f, shadowIdleNeed_ = 0.0f;
    int            ifDwell_ = 0;                 // evaluations agreeing before the IF may switch
    /** ★★★ EVALUATIONS SINCE THE MEASUREMENT STARTED. ifGainDb_ is an exponential average seeded
     *  at zero, and both sides of the comparison — the running wide meters and the freshly
     *  configured shadow — are still settling for the first few seconds after a retune. Acting on
     *  that decides from an average of almost nothing: held wide, a clean signal settles to
     *  -9.5 dB (matching the -9.8 measured on air), but during the settle it can read positive for
     *  long enough to satisfy the dwell, and the receiver narrows a signal it should have left
     *  alone — which measurably worsens it, multipath going 0.0003 -> 0.052 in the bench test.
     *  ★★ A dwell counts AGREEMENT; it cannot tell agreement from a shared transient. This is the
     *     separate question of whether there is yet anything to agree about. */
    int            ifWarm_ = 0;
    float          ifGainDb_ = 0.0f;             // narrow minus wide, dB. >0 = narrowing helps
    double         shadowBwHz_ = 110000.0;       // the candidate width being evaluated
    float lmrHiCutHz_ = 15000.0f;            // current L-R corner, smoothed toward the target
    float lmrHiCutY_  = 0.0f;                // one-pole state for the L-R high-cut
    float blendSnrDb_ = 99.0f;               // smoothed pilot-to-guard-band ratio, dB
    float blockSec_   = 0.032f;              // ★ this call's length in seconds — the smoothers run in TIME (glideCorner)
    float imsBlendHz_ = 0.0f;                // ★ IMS's own contribution — see imsBlendHz()
    long  pilotOddSamples_ = 0;              // ★ live probe — channel samples present-but-unlocked, see pipeline.cpp
    long  pilotOddLogged_ = 0;               // ★ …and where the last line was written, so it is once a second
    std::mutex logLabelMtx_;
    std::function<std::string()> logLabel_;
    std::string logLabelNow_();
    int   imsWhy_ = 1;                       // ★ and why not, when it is not
    // ★ The audio (L+R and mono) high-cut — the cure for hiss that survives a switch to mono,
    //   which high-blend cannot touch because it only ever acts on L-R.
    float audioHiCutHz_ = 15000.0f;
    float hiCutYL_ = 0.0f, hiCutYR_ = 0.0f, hiCutYM_ = 0.0f;
    float multipathCorr_ = 0.0f;   // envelope AM with the measured noise contribution removed
    bool  multipathValid_ = false; // ...and whether that residual means anything at this S/N
    bool  snrValid_ = false;       // is there a real pilot to measure the S/N against at all?
    const std::atomic<bool>* rdsExtWantedFlag_ = nullptr;   // see setRdsExtWantedFlag — nullptr = wanted
    long long rdsExtSince_ = 0;   // channel samples since the last Advanced RDS snapshot — see demodTail_
    int    rdsFlagTp_ = -2, rdsFlagTa_ = -2, rdsFlagAf_ = -2;   // last rdsFlags sent (-2 = none yet)
    double rdsFlagAt_ = 0.0;                                     // when, steady seconds — see Callbacks::rdsFlags
    std::atomic<bool> resetReq_{false};      // see requestReset()
    std::atomic<bool> amAutoFresh_{false};   // see amAutoNewStation()
    std::atomic<bool> gapReq_{false};        // see noteInputGap()
    std::atomic<float> gainGuardReq_{0.0f};  // see noteGainStep() — seconds of hold asked for
    std::atomic<unsigned> gainSteps_{0};
    long gainGuardLeft_ = 0;                 // channel samples left in the hold (demod side)
    long gainOnsetLeft_ = 0;                 // …and in its first 50 ms
    std::atomic<unsigned> inputGaps_{0};
    std::atomic<bool> rdsResyncReq_{false};  // see requestRdsResync()
    std::atomic<bool> tuneReq_{false};       // same-chain retune: move the NCO, rebuild nothing
    // ── Smooth AM width ────────────────────────────────────────────────────────────────────
    // ★★★ A WIDTH CHANGE USED TO COST A FULL REBUILD, IN EVERY MODE. setTune()'s sameChain test
    //     is (mode && bw), so moving the IF filter tore the chain down: buffers cleared, cascade
    //     redesigned and reallocated ON THE DSP THREAD. Audible in AM as a dip, and visible on
    //     every client as a waterfall freeze, because the spectrum comes off the same block loop
    //     — one stall, two symptoms, and the audio one is hidden wherever a jitter buffer is deep
    //     enough to cover it. WFM never showed it only because it routes width changes to
    //     AdaptiveIf instead (vibedsp.h:452 says exactly why).
    // ★★ SO THE CHAIN IS BUILT FOR A BAND, NOT FOR THE EXACT WIDTH, and the exact width is set by
    //    retuning the final filter's coefficients in place. Within a band nothing is rebuilt,
    //    reallocated or cleared, so there is no stall to hear or see.
    // ★ AM ONLY, and deliberately. AM's width touches just the channel rate and the final cutoff.
    //   SSB also rebuilds its Weaver filters from bwHz_ and NFM its demod gain, so neither can
    //   take this path without more work — see applySmoothBandwidth().
    std::atomic<bool> bwReq_{false};         // control thread asked for an absorbable width
    double chainBwLo_ = 0.0, chainBwHi_ = 0.0;   // the band the chain was BUILT for
    std::atomic<int> amAutoStyle_{0};              // ★★★ b103 setAmAutoStyle
    bool amAutoChain_ = false;                     // ★ b101 the chain is AM-family AUTO's (setAmAutoBandwidth)
    double lastTrans_ = 0.0;                 // normalised transition of the selectivity filter
    double lastFs_    = 0.0;                 // the rate that filter runs at
    int    lastDecim_ = 1;                   // and its decimation factor
    bool   smoothBw_  = false;               // chain can absorb width changes in place
    std::atomic<double> deempTau_{50e-6};    // FM de-emphasis tau (0=off / 50us / 75us)
    /* ★ NFM voice filter -- see setNfmVoice. 6th-order Butterworth each way: UK repeater tones run
     *   67-118.8 Hz, and 6th order puts even 118.8 Hz ~48 dB down (4th order: ~32). Designed lazily
     *   at the rate the mono chain actually runs at; `nfmFiltFs_` 0 = not designed. */
    std::atomic<bool> nfmVoice_{true};
    EyeBiquad nfmHp_[3], nfmLp_[3];
    double nfmFiltFs_ = 0.0;
    // WFM RDS
    RdsDemod rdsDemod_;
    // ── The Advanced RDS instrument — see MpxMeasure. The pipeline feeds it and reads its figures. ──
    // ★★★ b101 the display SNR (snrPkDb) — fed the dial-at-DC baseband in process(), before the cascade
    SnrPeakMeter snrPk_;
    ProgrammeSnrMeter psnr_;                 // ★★★ b102 the AM programme SNR (programmeSnrDb) — fed the channel IQ in process()
    /** The display-scale SNR curve D and the leveller judge by: the programme SNR (+kProgDispOffDb) where there is one,
     *  else the display SNR as before. */
    float dispSnrForDsp_() const {
        const float p = psnrOff_.load(std::memory_order_relaxed) ? NAN : psnr_.snrDb();
        return std::isfinite(p) ? p + kProgDispOffDb : snrPk_.snrDb();
    }
    std::atomic<bool> psnrOff_{false};
    std::atomic<double> snrFlatFrac_{0.45};
    std::atomic<bool> snrPkOff_{false};
    std::atomic<bool> chanOff_{false};
    // ★★★ 12-11 WFM's channel SNR off the MPX gap (fmGapStep_): published figure + raw, the smoother, a retune's restart
    std::atomic<bool> wfmChan_{false};
    std::atomic<float> fmGapSnr_{NAN}, fmGapRaw_{NAN};
    std::atomic<bool> fmGapRestart_{true};
    double fmGapP_ = 0.0, fmGapSec_ = 0.0;
    void fmGapStep_(bool hold);
    // ★★★ 12-11 the hold through a front-end step (fmGapHoldNow_) — demod thread only, but the count
    bool fmGapHoldNow_(bool gap, bool gainGuard, int nc);
    long fmGapHoleLeft_ = 0;
    double fmGapHeldSec_ = 0.0, fmGapQuietSec_ = 0.0;
    std::atomic<unsigned> fmGapHolds_{0};
    /** ★★★ 12-11 the same hold for WFM's display SNR (SnrPeakMeter), on the feeding thread: a hole holds kFmGapHoleHoldSec,
     *  a gain / front-end guard (noteGainStep's seconds) its length; an episode at most kFmGapMaxHoldSec, ended by
     *  kFmGapQuietSec with no event. */
    struct FrontEndHold {
        long hole = 0, guard = 0; double held = 0.0, quiet = 0.0;
        bool step(bool gap, float guardSec, int n, double fs) {
            if (!(fs > 0.0) || n <= 0) return false;
            if (gap) hole = std::max(hole, (long)(kFmGapHoleHoldSec * fs));
            if (guardSec > 0.0f) guard = std::max(guard, (long)(guardSec * fs));
            const bool trig = hole > 0 || guard > 0;
            hole = std::max(0L, hole - (long)n); guard = std::max(0L, guard - (long)n);
            const double sec = n / fs;
            if (!trig) { quiet += sec; if (quiet >= kFmGapQuietSec) held = 0.0; return false; }
            quiet = 0.0;
            if (held >= kFmGapMaxHoldSec) return false;
            held += sec; return true;
        }
    } pkHold_;
    // ★★★ 12-11 the upper gap (MpxUpperGap): the meter, the f² calibration, its smoother, which multiplex feeds it
    MpxUpperGap fmHi_;
    double fmHiCal_ = 1.0, fmHiP_ = 0.0, fmHiAt_ = 0.0;
    int fmHiSrc_ = 0;
    std::atomic<float> fmGapLoRaw_{NAN}, fmGapHiRaw_{NAN};
    MpxMeasure meas_;
    unsigned measGen_ = 1;                   // bumped on every retune / reset: the instrument restarts
    bool     measWas_ = false;               // was it being fed last block (a fresh open restarts it)
    MpxMeasure::Out measOut_;
    std::vector<unsigned char> measEye_[3];  // the grids the last snapshot copied — rdsExt points here
    int      measEyeW_ = 0;
    std::vector<float> measMpx_;
    unsigned measSeq_ = ~0u;
    std::vector<float> ref57Buf_, ref57qBuf_, bitClkBuf_;
    int chDecim_ = 1;
    double chFs_ = 0.0;
    std::atomic<double> iqMinRate_{0.0};     // a floor on chFs_ — DRM's (see setIqMinRate)
    std::atomic<double> decTapHz_{0.0};      // ★ beta92 the decoder's wide tap, ±Hz (setDecoderTap); 0 = off
    std::atomic<bool> decTapFlat_{false};    // ★ b101 …flat to ±decTapHz_ (the HF data decoders' tap), not packet's edge
    std::unique_ptr<FirDecimator> decTap_;   // …its own last stage, beside the listener's channel filter
    std::vector<cf32> decBuf_;
    std::atomic<int> rawIqWant_{0};          // ★ V12 raw IQ out's own tap: the consumer's rate (setRawIqRate); 0 = off
    int rawIqBuilt_ = 0; double rawIqFs_ = 0.0;   // …what rawTap_ was built for (DSP thread)
    IqOutDecimator rawTap_;
    std::vector<cf32> rawBuf_;
    // WFM only: the rate the stereo audio post-chain runs at, = chFs_/audioDecim_.
    // The 15 kHz filters decimate as they filter, so everything after them (blend,
    // de-emphasis, resampling) costs a fraction of what it did at the channel rate.
    double audFs_ = 0.0;
    int    audioDecim_ = 1;
    std::vector<cf32> baseBuf_, chBuf_;
    std::vector<float> demodBuf_, lpfBuf_, audioBuf_;
    // ★★★ b101-bg-stall — LAST, so every member before keeps its offset (a prebuilt DSP library of the old layout still
    //     reads the rest right; rebuild it anyway: build_ios.sh)
    std::atomic<uint64_t> demodWaitNs_{0};
    double feedUtc_ = std::numeric_limits<double>::quiet_NaN();   // the feeder's (setFeedUtc)
    double outUtc_ = std::numeric_limits<double>::quiet_NaN();    // …the audio callback's (the demod side)
    double demodQUtc_[kDemodQ] = {};                              // …each demod queue slot's
};

} // namespace vibedsp
