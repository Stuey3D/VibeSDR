#pragma once
// ★★★ THE BITRATE FOLLOWS THE CONTENT (b102, 12-05). The Opus wire is always two channels (one stream shape for the life
//     of a socket — see sendClientAudio), and opusBitrateFor() pays 1.5× for two channels of CONTENT. Every path that
//     handed the encoder two channels was billed as stereo, whether or not the two differed: the RX888 Beast sent a
//     plain SAM listener (Binaural AM / I/Q / Tuning all off) 12.3 KB/s where a mono listener gets 8.1 — e.g. VFO A/B's
//     mix with STEREO off (the mixer places every VFO in the centre: L == R, sample for sample, sent as ch 2).
//     So the channel count that sets the BITRATE is measured: two channels whose every sample pair is within 1 LSB are
//     MONO (the mixer's centre is √2·cos(π/4) on one ear and √2·sin(π/4) on the other — a float ulp apart, which can round
//     one int16 a step differently; a real stereo image is never that close for a whole 20 ms).
//     One pass of int16 compares per block (~1 µs for 20 ms) — nothing beside an Opus encode.
#include <cstdint>

namespace vibe {

/** True when `ch` is 2 and every L is within 1 LSB of its R in the `frames` interleaved samples — mono content in a stereo wrapper.
 *  An empty block or ch != 2 is false (nothing to downgrade). */
inline bool pcmIsDualMono(const int16_t* pcm, int frames, int ch) {
    if (ch != 2 || !pcm || frames <= 0) return false;
    for (int i = 0; i < frames; ++i) { const int d = (int)pcm[2 * i] - (int)pcm[2 * i + 1]; if (d > 1 || d < -1) return false; }
    return true;
}

/** The channel count the bitrate should be paid for: 1 for mono content whatever the wrapper, else `ch`. */
inline int pcmContentChannels(const int16_t* pcm, int frames, int ch) { return pcmIsDualMono(pcm, frames, ch) ? 1 : ch; }

}  // namespace vibe
