// vibe_iq_hole.h — ★★ b101 A HOLE IN THE IQ: HOW LONG IT WAS, AND SAYING SO (2026-12-04).
//
// The RX888 server, 08:35–08:59 UTC: five holes reached the DSP (iqGaps 5, usbDrops 6, usbDropSamples 0, iqDrops 0) and
// every background WEFAX chart received across one came out SLICED — Northwood 4610 kHz shifted ~150 px (≈ 41 ms of a
// 0.5 s line) at row ~700, Athens several times. The design bridges a hole with silence of its length so a picture keeps
// its shape (BgRunner::bridgePicture, DecoderHost::bridgeHole) — but only a hole whose length was KNOWN, and only a hole
// the background runner's own queue made: a hole from the radio side reached the runner as a bare flag (feedBlock's
// upstreamGap; feedIq had none at all), and the RX888's driver said THAT it lost buffers, never how many samples. So:
//   · every hole now carries its length to every consumer (vibe_bgdecode.h feedIq / feedBlock upGapN);
//   · a source that can count its loss does (the RX888 converter: the dropped transfer's own size, exactly; libairspy /
//     libairspyhf: dropped_samples);
//   · a source that cannot is MEASURED here (ClockMeter: the samples that should have arrived by the wall clock, against
//     those that did) rather than skipped;
//   · one line per second at most says what happened (HoleLog), so the next occurrence names its own cause.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>

namespace vibe {
namespace iqhole {

/** How a hole's length was known — IqBuf::gapHow (bits; holes merged into one buffer OR theirs together). */
enum How : uint8_t {
    kNone     = 0,
    kQueue    = 1,   ///< our own IQ queue dropped its oldest buffer (the DSP thread fell behind) — exact
    kCounted  = 2,   ///< the radio's driver counted the samples it lost (RX888 converter, libairspy, libairspyhf) — exact
    kMeasured = 4,   ///< the driver said only THAT it lost some; the length was measured by the clock (ClockMeter)
    kUnknown  = 8,   ///< …and could not be measured (no clock yet) — NOT bridged
};
inline std::string howText(uint8_t h) {
    std::string s;
    auto add = [&](const char* t) { if (!s.empty()) s += '+'; s += t; };
    if (h & kQueue) add("iq-queue");
    if (h & kCounted) add("driver-counted");
    if (h & kMeasured) add("driver-measured");
    if (h & kUnknown) add("driver-unsized");
    return s.empty() ? "unflagged" : s;
}

/** ★★ A HOLE OF UNKNOWN LENGTH, MEASURED BY THE CLOCK. A source delivers its samples at its rate; the wall clock says how
 *  many should have come by now. Each buffer's "offset" = its arrival time − (samples so far) / rate is the latency it
 *  arrived with; the SMALLEST offset over the last few seconds is the least-delayed delivery (the baseline). A hole of L
 *  samples moves every later offset up by L / rate, so the buffer after the hole says L = (t − baseline)·rate − (samples
 *  so far + its own). That over-reads by however late THIS buffer was beyond the least-delayed one — so a source that
 *  loses WHOLE buffers passes its buffer size as `quantum` and the figure is rounded to it (exact while the lateness is
 *  under half a buffer: the RX888's USB transfers are 4 ms at 64.8 MS/s, completed on the high-priority reaper).
 *  Units are the caller's (ADC samples, IQ samples). Single-threaded: the producer's own. */
class ClockMeter {
public:
    static constexpr double kWindowS = 2.0;   ///< the baseline is the minimum over the last 2–4 s
    static constexpr int kMinSeen = 8;        ///< buffers before a baseline is trusted
    void reset() { total_ = 0; seen_ = 0; minCur_ = minPrev_ = kInf; winT_ = -1; }
    /** A buffer of `n` (rate `rate`/s) arrived at `t` (seconds, a steady clock) with no hole before it. */
    void good(double t, double n, double rate) {
        if (!(rate > 0)) return;
        if (rate != rate_) { reset(); rate_ = rate; }
        total_ += n;
        note(t);
    }
    /** A buffer of `n` arrived at `t` after a hole of unknown length: the hole's length (≥ floor; rounded to `quantum`
     *  when > 0), or -1 when there is no baseline yet (the hole is then UNSIZED). Counts the buffer itself as good. */
    double hole(double t, double n, double rate, double quantum = 0, double floor = 0) {
        if (!(rate > 0)) return -1;
        if (rate != rate_) { reset(); rate_ = rate; }
        const double base = std::min(minCur_, minPrev_);
        if (seen_ < kMinSeen || !std::isfinite(base)) { total_ += n; note(t); return -1; }
        double L = (t - base) * rate_ - (total_ + n);
        if (quantum > 0) L = std::round(L / quantum) * quantum;
        L = std::max(std::max(L, floor), 0.0);
        L = std::round(L);
        total_ += L + n;
        note(t);
        return L;
    }
    /** A buffer of `n` after a hole whose length `L` the caller KNOWS (a driver counted it): the clock carries on. */
    void sized(double t, double n, double rate, double L) {
        if (!(rate > 0)) return;
        if (rate != rate_) { reset(); rate_ = rate; }
        total_ += std::max(L, 0.0) + n;
        note(t);
    }
    int seen() const { return seen_; }
private:
    static constexpr double kInf = std::numeric_limits<double>::infinity();
    void note(double t) {
        const double off = t - total_ / rate_;
        if (winT_ < 0) winT_ = t;
        if (t - winT_ > kWindowS) { minPrev_ = minCur_; minCur_ = kInf; winT_ = t; }
        minCur_ = std::min(minCur_, off);
        ++seen_;
    }
    double rate_ = 0, total_ = 0, minCur_ = kInf, minPrev_ = kInf, winT_ = -1;
    int seen_ = 0;
};

/** ★★ ONE LINE PER SECOND AT MOST (the DSP thread's): every hole that reached the DSP since the last line — how many,
 *  how their length was known, the samples and milliseconds, and whether they were bridged and into how many picture
 *  decoders. A burst of fifty holes is one line with a count, never fifty. */
class HoleLog {
public:
    static constexpr double kEveryS = 1.0;
    /** A hole of `samples` (0 = unsized), known as `how`. A sized hole up to kBridgeMaxS is given back to every picture
     *  decoder as silence of its length (bgdecode bridgePicture, DecoderHost::bridgeHole); an unsized one cannot be. */
    void add(double now, uint64_t samples, uint8_t how) {
        if (n_ == 0) firstT_ = now;
        ++n_; samples_ += samples; how_ |= how;
        if (samples == 0) ++unsized_;
        maxSamples_ = std::max(maxSamples_, samples);
    }
    bool due(double now) const { return n_ > 0 && now - lastLineT_ >= kEveryS; }
    /** The line, and the tally reset. The picture decoders running now (background VFOs, listeners' hosts) are the ones a
     *  sized hole was bridged into. */
    std::string take(double now, const std::string& radio, double rate, int bgPictures, int listenerPictures) {
        char b[512];
        const double ms = rate > 0 ? (double)samples_ * 1000.0 / rate : 0.0, maxMs = rate > 0 ? (double)maxSamples_ * 1000.0 / rate : 0.0;
        const int consumers = bgPictures + listenerPictures;
        std::snprintf(b, sizeof b,
                      "IQ hole: %s \xc3\x97%u in %.1f s, source %s, %llu samples = %.2f ms (largest %.2f ms); sized %u of %u, "
                      "into %d picture decoder(s) (background %d, listeners %d)",
                      radio.c_str(), n_, std::max(0.0, now - firstT_), howText(how_).c_str(),
                      (unsigned long long)samples_, ms, maxMs, n_ - unsized_, n_,
                      consumers, bgPictures, listenerPictures);
        lastLineT_ = now; n_ = 0; samples_ = 0; maxSamples_ = 0; how_ = 0; unsized_ = 0;
        return b;
    }
    unsigned pending() const { return n_; }
private:
    double firstT_ = 0, lastLineT_ = -1e9;
    unsigned n_ = 0, unsized_ = 0;
    uint64_t samples_ = 0, maxSamples_ = 0;
    uint8_t how_ = 0;
};

}  // namespace iqhole
}  // namespace vibe
