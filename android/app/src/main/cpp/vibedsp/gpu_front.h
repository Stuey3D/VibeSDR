// vibedsp/gpu_front.h — PROTOTYPE (gpu-front-proto, 2026-12-10): the RX888 front end on the Apple GPU (Metal).
// docs/v12/RX888-GPU-PLAN.md §6. A MEASUREMENT build for the Mac server: power / heat / per-core load against the CPU path.
//
// ★★ OFF unless VIBE_GPU_FRONT=1 in the environment. Off = the CPU code path exactly as before (nothing here is called).
// ★★ What moves (gpu_front.mm): the RX888 half-band (de-randomise, fs/4 mix, 215-tap half-band, the gain loop's Stats as
//    per-thread partials summed on the CPU — exact integers) and the channelizer's overlap-save forward FFTs (four-step,
//    radix-2 in threadgroup memory; one command buffer per feed = the 5–6 blocks of one RX888 transfer). The bins land in
//    shared (unified) memory, so every consumer (listeners, background cuts, wide row, voice skimmer) reads them in place,
//    as before, on the CPU — the per-channel extracts (and so the causal delay of 60495ce81) are UNCHANGED.
// ★★ With it on, the CPU workers it replaces are NOT created (rx888 converter slices, vibe-dsp-fftN), so their cores idle.
// ★★ Any Metal failure (no device, pipeline, command-buffer error, a command buffer hung for 2 s, or 5 over kTimeoutMs in a minute) = the CPU
//    path from then on, for both stages, logged once. The wait is a blocking semaphore (completion handler), never a spin.
// ★★★ 12-19 AND ON LINUX THROUGH VULKAN COMPUTE (gpu_front_vk.cpp): the same interface, the same kernels in SPIR-V, any GPU
//    with a Vulkan 1.1 compute queue (Intel/AMD integrated preferred — shared memory, no copies; a discrete card copies over
//    PCIe). Lenovo 12-19: ingest CPU 96 % → 28 % (Iris Xe) / 22 % (GTX 1650, but +19 W at P0); every check within −106 dB.
#pragma once
#include <cstdint>
#include <memory>
#include "vibedsp.h"

namespace vibe { namespace rx888dsp { struct Stats; } }

namespace vibedsp {
namespace gpufront {

constexpr int kTimeoutMs = 60;   // a command buffer later than this = a STRIKE (logged); the data is still waited for
constexpr int kHangMs = 2000;    // ...up to this much longer: not done by then = hung → the CPU from here on
constexpr int kStrikes = 5;      // this many late buffers inside a minute = the GPU is too slow now → the CPU from here on

#if defined(VIBE_GPU_FRONT_BUILD)
/** VIBE_GPU_FRONT=1 and Metal not (yet) failed. Cheap (cached env + one atomic). */
bool enabled();
/** Sticky: the GPU path is off for the rest of the run. Logs `why` once. */
void fail(const char* why);

/** The half-band on the GPU. One per RX888 source, used from its converter thread only. */
class R2C {
public:
    virtual ~R2C() {}
    /** `n` int16 ADC samples → complex float at half the rate, same contract as rx888dsp::RealToComplex::process.
     *  `*out` = interleaved I/Q in shared memory, valid until the next call. Returns the complex count; −1 = failed (the
     *  caller goes back to its CPU converter; fail() has been called). */
    virtual int process(const int16_t* in, int n, bool randomiser, const float** out, vibe::rx888dsp::Stats& st) = 0;
};
std::unique_ptr<R2C> makeR2C();                                  // nullptr = not available (logged)
/** ★★★ 12-18 THE USRP's INGEST ON THE GPU (Stuart: "the GPU needs to handle the whole ingest exactly like the RX888").
 *  UHD hands over the wire's int16 I/Q untouched (host format sc16 — no CPU conversion); this turns it into interleaved
 *  float I/Q ×1/32768 (exactly UHD's sc16→fc32) in shared memory, which the channelizer and the DAB bank read in place.
 *  One per USRP stream, used from its hand-off thread only. */
class S16 {
public:
    virtual ~S16() {}
    /** `n` complex int16 samples → `*out` (valid until the next call). Returns n; −1 = failed (fail() called — the caller
     *  converts on the CPU from then on). */
    virtual int process(const int16_t* in, int n, const float** out) = 0;
};
std::unique_ptr<S16> makeS16();                                  // nullptr = not available (logged)
std::unique_ptr<Channelizer::BatchFft> makeBatchFft(int fftSize); // nullptr = not available / unsupported size
#else
inline bool enabled() { return false; }
inline void fail(const char*) {}
#endif

}  // namespace gpufront
}  // namespace vibedsp
