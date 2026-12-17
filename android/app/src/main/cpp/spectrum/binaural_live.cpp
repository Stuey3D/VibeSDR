// VibeSDR — BINAURAL TUNING per spectrum frame, natively (binaural_live.h).
#include "binaural_live.h"

#include <cmath>
#include <mutex>

#include "binaural_sink.h"

namespace vibespec {

namespace {
std::mutex gMx;
BinauralLiveConfig gCfg;
BinauralSink* gSink = nullptr;   // null = CBinauralSink::shared()
BinauralFrameDriver& driver() { static BinauralFrameDriver d(&CBinauralSink::shared()); return d; }
BinauralSink& sinkNow() { return gSink ? *gSink : static_cast<BinauralSink&>(CBinauralSink::shared()); }
}  // namespace

void binauralLiveSetSink(BinauralSink* s) {
    std::lock_guard<std::mutex> lk(gMx);
    gSink = s;
    driver().tracker.setSink(&sinkNow());
}

void binauralLiveConfig(const BinauralLiveConfig& c) {
    std::lock_guard<std::mutex> lk(gMx);
    const bool wasLive = gCfg.live;
    gCfg = c;
    if (gCfg.statusMode.empty()) gCfg.statusMode = gCfg.mode;
    if (wasLive != c.live) { driver().gate.reset(); driver().tracker.reset(); }   // SDRScreen L4875–4876, on every change
    if (wasLive && !c.live) {   // SDRScreen L4878: if (!binauralLive) { setBinauralSource(0, 15, 300); setBinauralSpread(0, 50, 2700) }
        BinauralSink& s = sinkNow();
        s.setBinauralSource(0, 15, 300);
        s.setBinauralSpread(0, 50, 2700);
    }
}

BinauralLiveConfig binauralLiveConfigNow() { std::lock_guard<std::mutex> lk(gMx); return gCfg; }

void binauralLiveReset() {
    std::lock_guard<std::mutex> lk(gMx);
    driver().gate.reset();
    driver().tracker.reset();
}

void binauralLiveStereo(int hint) {
    std::lock_guard<std::mutex> lk(gMx);
    driver().tracker.setStereo(hint);
}

void binauralLiveFrame(const float* bins, size_t n, double centerHz, double bwHz, double nowMs) {
    std::lock_guard<std::mutex> lk(gMx);
    if (!gCfg.live || !bins || n == 0) return;   // L10741: hasBins && binauralRef.current
    BinauralFrameIn in;
    in.bins = bins; in.nBins = n;
    in.geom.centerHz = centerHz; in.geom.bwHz = bwHz; in.geom.tuneHz = gCfg.dialHz; in.geom.lo = gCfg.lo; in.geom.hi = gCfg.hi;
    in.trackerMode = gCfg.dabOn ? std::string_view("dab") : std::string_view(gCfg.mode);
    in.statusMode = gCfg.statusMode;
    in.dialHz = gCfg.dialHz;
    in.serverLive = gCfg.serverLive; in.serverIq = gCfg.serverIq;
    in.nowMs = nowMs;
    driver().step(in);
}

}  // namespace vibespec
