// sstv_rx.h — VibeSDR's own SSTV receiver (b101 SSTV v2, docs/v12/SSTV-V2.md).
//
// Written for VibeSDR from the published mode specifications — JL Barber (N7CXI), "Proposal for SSTV Mode
// Specifications" (Dayton, 2000) and the SSTV Handbook (M. Bruchanov OK2MNM, 2012, chapter 4) — and textbook DSP: an
// analytic band-pass, the lag-product frequency estimator summed over each pixel's own slice of the line (an
// integrate-and-dump at a fractional pixel clock, weighted by signal power), soft-decision VIS decoding over every
// valid code, and a line clock fitted to the WHOLE sync-pulse train (a 2-D search over phase and period — a Hough
// transform of the pulse train — rather than pulse by pulse), which is also the slant correction.
//
// Public contract (unchanged for the callers — vibe_decoder_host.h, vibe_benchmark_decoders.h, the tools and tests):
//   · SstvDecoder(sampleRate, autoSync, adaptive); process(int16, n) — synchronous: every callback below is made from
//     inside process(), on the caller's thread. pendingSamples() / aheadWantedSamples() are 0 (nothing is queued).
//   · onMode(index, name) when a mode is decided (from the VIS, or from the sync train when there was none);
//     onSync() once the picture's sync train confirms it; onImageStart(w, h); onLine(row, w, rgb) as rows come in;
//     onRedrawStart() then every row again when the finished picture is re-laid on its fitted line clock (the slant
//     correction); onComplete() exactly ONCE per picture, after any redraw — what the gallery saves (b101 9817b9739).
//   · onStatus(text): "Waiting for signal...", "Decoding <mode>...", "ignored a <mode> VIS — no picture followed",
//     "Correcting slant...", "slant corrected — sender's clock ±N ppm", "aligned — signal ended",
//     "alignment skipped — sync too weak".
//   · autoSync = false: no redraw (the live picture is final). adaptive: the pixel window widens when the signal is weak.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace vibe {

class SstvDecoder {
public:
    explicit SstvDecoder(double sampleRate, bool autoSync = true, bool adaptive = true);
    ~SstvDecoder();
    SstvDecoder(const SstvDecoder&) = delete;
    SstvDecoder& operator=(const SstvDecoder&) = delete;

    /** Feed audio (mono int16 at the rate given to the constructor). */
    void process(const int16_t* pcm, int n);
    /** Samples accepted but not yet decoded — always 0: the decode is synchronous. */
    int pendingSamples() const { return 0; }
    /** How far ahead a paced feeder may run — 0 (see pendingSamples). */
    int aheadWantedSamples() const { return 0; }

    std::function<void(int w, int h)> onImageStart;
    std::function<void(int y, int w, const uint8_t* rgb)> onLine;
    std::function<void(uint8_t index, const std::string& name)> onMode;
    std::function<void(const std::string& text)> onStatus;
    std::function<void()> onSync;
    std::function<void()> onComplete;
    std::function<void()> onRedrawStart;
    /** ★★ b101 each sync line as it is drawn LIVE: its picture row(s) (PD: two), the line's sync score (≈ +1 a clean 1200 Hz
     *  pulse where the line clock puts it, ~0 noise) and the band SNR (dB, the M2M4 estimate) round it — for the gallery's
     *  quality strip (vibe_sstv_quality.h). Not sent again on the redraw. Optional. */
    std::function<void(int row, float sync, float snrDb)> onLineQuality;

    struct Impl;
private:
    std::unique_ptr<Impl> d_;
};

} // namespace vibe
