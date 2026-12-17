// VibeSDR — BINAURAL TUNING per spectrum frame, natively: SDRScreen onSpectrum's block (L10741–10754) driven from the
// spectrum socket's thread (SpecSocketSink::feedEngine, after the meter), through BinauralFrameDriver (binaural_tracker.h)
// into the audio engine (CBinauralSink → the registered BinauralTuning handle).
//
// JS pushes what only changes on a user action / status change (__vibeBinauralConfig), and SDRScreen's effects call
// __vibeBinauralReset (binauralLive changed: gate + tracker reset) and __vibeBinauralStereo(hint) (the stereo-hint effect).
// Going not-live states the off position natively (setBinauralSource(0, 15, 300) + setBinauralSpread(0, 50, 2700) —
// SDRScreen L4878). All under one mutex: config from the JS thread, frames on the socket thread.
#pragma once
#include <cstddef>
#include <string>

#include "binaural_tracker.h"

namespace vibespec {

struct BinauralLiveConfig {
    bool live = false;          // binauralRef.current (binaural && !abAudio)
    bool serverLive = false;    // binServerRef.current.live
    bool serverIq = false;      // binServerRef.current.iq
    bool dabOn = false;         // dabOnRef.current → the tracker's mode is 'dab'
    std::string mode;           // s.mode — the tracker's mode (unless DAB) — and statusMode, sigFamily's
    std::string statusMode;     // s.mode as sigFamily reads it (defaults to `mode` when JS does not send it)
    double dialHz = 0;          // s.frequency (Number(s.frequency))
    double lo = 0, hi = 0;      // s.bandwidthLow / s.bandwidthHigh
};

/** The sink the live driver calls (default CBinauralSink::shared(); a test may swap it). Takes the lock. */
void binauralLiveSetSink(BinauralSink* s);
/** __vibeBinauralConfig: any subset — pass the whole struct with `has*` handled by the JSI layer. A live → not-live change
 *  states the off position (source 0/15/300, spread 0/50/2700). */
void binauralLiveConfig(const BinauralLiveConfig& c);
BinauralLiveConfig binauralLiveConfigNow();
/** __vibeBinauralReset — gate.reset() + tracker.reset() (SDRScreen L4875–4876). */
void binauralLiveReset();
/** __vibeBinauralStereo(hint) — tracker.setStereo(hint) (SDRScreen L4894 / L4898). */
void binauralLiveStereo(int hint);
/** One frame (socket thread): bins in DISPLAY order; centre = trueCenterHz ?? centerHz, span = trueBwHz ?? bwHz.
 *  No-op unless live. */
void binauralLiveFrame(const float* bins, size_t n, double centerHz, double bwHz, double nowMs);

}  // namespace vibespec
