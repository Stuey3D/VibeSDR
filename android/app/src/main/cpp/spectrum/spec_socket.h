// VibeSDR — SpecSocketSink: the native end of the VibeServer / UberSDR spectrum socket (NATIVE-SPECTRUM-ENGINE stage 2).
//
// ★★★ WHY: the waterfall crawled whenever the JS thread was busy (XCover, DAB list, 2026-10-12) because React Native's
//   WebSocket delivers every message ON the JS thread — the native engine could only be fed when JS got round to it.
//   The socket is now OkHttp (VibeSpecSocket.kt, configured exactly as RN's) and every message lands HERE first, on
//   the socket's own thread:
//   · a SPEC frame is decoded (SpecDecoder), put in display order, given its geometry and pushed into the engine AT
//     ONCE — the waterfall no longer waits for JS;
//   · EVERY message — that frame (already decoded), text, gzip control, a frame the JS would count as a fault — is
//     also queued IN ORDER for JS, which drains the queue when it is free and runs the client exactly as before: the
//     meters' per-frame smoothing, squelch, link monitor, settle timers, config, DAB. Nothing is dropped or coalesced
//     (Stuart's meters step once per frame — see the spec in docs/NATIVE-SPECTRUM-ENGINE.md).
// ★★ Config messages that change binCount / binBandwidth are read HERE too (inflated with zlib), so the decoder resizes
//   in sequence with the frames — waiting for JS would decode deltas into the wrong array while JS was behind.
// ★ The engine's geometry follows _emitSpectrum's substitution rules from a MIRROR of the client's view state that JS
//   updates when it zooms, pans, settles or adopts (setViewMirror).
#pragma once
#include "spec_decoder.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace vibespec {

class SpectrumEngine;

struct SockItem {
    enum Kind { kText, kBinary, kSpec } kind = kText;
    std::string text;                // kText
    std::vector<uint8_t> bytes;      // kBinary (gzip control / anything the JS parser must see)
    std::vector<float> bins;         // kSpec: decoded bins in SERVER order (the client half-swaps, as before)
    double frequency = 0;            // kSpec
    double binHz = 0;                // kSpec: ★ V12 beta83 the frame's own Hz per bin (version 2), 0 = not stamped
    size_t wireBytes = 0;            // kSpec: the frame's size on the wire (specBytes)
    double atMs = 0;                 // kSpec: when it ARRIVED (epoch ms, Date.now()'s clock) — see takeCounts
    int binCount = 0;                // kSpec: ★ 12-17 the frame's bin count — `bins` is EMPTY when the JS did not ask for them
};

class SpecSocketSink {
public:
    explicit SpecSocketSink(bool vibeServer, int id = -1) : vibe_(vibeServer), id_(id) {}

    // ── Socket thread (JNI). Return TRUE when the queue went from empty to non-empty: tell JS. ──
    bool onText(const char* utf8, size_t len);
    bool onBinary(const uint8_t* p, size_t len);

    // ── JS thread ──
    std::deque<SockItem> drain();
    /** The client's view state, mirrored whenever it changes (WsClient._mirrorView). */
    void setViewMirror(bool inFlight, double viewCenterHz, double viewBinBw, bool sharedDial);
    /** ★★ The link meter's per-second counts, taken WHERE THE FRAMES ARRIVE: spectrum frames and binary bytes since
     *  the last call, and the time that covers (steady clock). Counted in JS they measured the JS thread: a rotation
     *  froze it for 1-2 s on the XCover 4s, the 1 s tick saw a "starved" second, the controller stepped a rung down
     *  and the bars fell to 2 of 3 with the network perfectly healthy (Stuart, 2026-10-12). */
    void takeCounts(uint32_t& frames, uint64_t& bytes, double& ms);
    /** ★★★ 12-17 POTATO: does the JS want each frame's BINS? The engine is fed here, natively, whatever this says; the JS
     *  still gets every frame (its meters, squelch and link timing run per frame, unchanged) but without the bins unless
     *  something it runs reads them (auto squelch, scanner, watch, binaural, export…). Until told, YES — as before. */
    void setWantBins(bool w) { wantBins_.store(w, std::memory_order_relaxed); }
    /** ★★★ 12-17 NATIVE METER (meter_core.h): every `sig` is parsed HERE and every spectrum frame steps the meter HERE, on
     *  this thread, as it arrives. Until the JS meter is retired the `sig` text is ALSO queued for JS (true); integration
     *  turns it off (__vibeSpecSockForwardSig) and the JS never wakes for a `sig` again. */
    void setForwardSig(bool f) { forwardSig_.store(f, std::memory_order_relaxed); }
    /** ★★★ 12-17 FRAME GATING (native-everything): with the meter, squelch, binaural and waterfall all native, a spectrum
     *  frame is queued for JS only when JS has something to do with it — bins wanted (scanner/watch/export/map drawer),
     *  a zoom/pan in flight, the frame's centre/span deviating from the view (settle / shared-dial adoption), the span
     *  stamp disagreeing with the config (_stampHeal), the socket's first frames, or a 1 s heartbeat. Off = every frame,
     *  as before. The link's gap history is kept HERE for both modes (linkStats) — the JS's frame-gap meter reads it. */
    void setGate(bool g) { gate_.store(g, std::memory_order_relaxed); }
    struct LinkStats { double lastAtMs = 0; uint32_t frames = 0; double medGap = 120; int stalls = 0; int n = 0; };
    /** The JS _evalLink's numbers, from ARRIVALS: median of the last 40 gaps (120 with fewer than 5), stalls = gaps above
     *  med·2.5+50, the last arrival (epoch ms), frames on this socket. Any thread. */
    LinkStats linkStats();
    /** Forget the gap history (the JS's `gapHist.length = 0`: a legit rate change / reconnect is not a stall). */
    void clearGaps() { std::lock_guard<std::mutex> lk(mx_); gapN_ = 0; gapAt_ = 0; lastArr_ = 0; }
    /** ★★★ 12-17 NO GARBAGE PER FRAME: the last drained batch's bins, by `seq` (the drain hands JS the seq, not a fresh
     *  Float32Array); binsInto copies one into the JS's OWN reused array. JS thread only. */
    std::vector<std::vector<float>> stash;

private:
    bool push(SockItem&& it);
    void readConfig(const std::string& json);   // binCount / binBandwidth, in sequence with the frames
    bool feedEngine(const std::vector<float>& bins, double frequency);   // ★ 12-17 returns: the frame deviates / in flight

    const bool vibe_;
    const int id_;                           // VibeSpecSocket's id (the meter's sinkId)
    std::atomic<bool> forwardSig_{true};
    std::atomic<bool> gate_{false};
    // ★ 12-17 link stats (mx_): arrival gaps, last arrival, frames on this socket, last frame handed to JS
    double gaps_[40] = {0}; int gapN_ = 0, gapAt_ = 0; double lastArr_ = 0, lastFwd_ = 0; uint32_t sockFrames_ = 0;
    double lastFwdFreq_ = -1e18, lastFwdStamp_ = 0;   // ★ 12-17 the geometry of the last frame JS was given (the gate)
    std::mutex mx_;
    std::deque<SockItem> q_;
    SpecDecoder dec_;
    double statusBinBw_ = 0;                 // status.binBandwidth (config)
    bool inFlight_ = false, sharedDial_ = false;
    double viewCenter_ = 0, viewBinBw_ = 0;
    std::vector<float> display_;             // half-swapped scratch for the engine
    std::atomic<uint32_t> nFrames_{0};
    std::atomic<bool> wantBins_{true};
    std::atomic<uint64_t> nBytes_{0};
    std::chrono::steady_clock::time_point countFrom_ = std::chrono::steady_clock::now();   // JS thread only
};

/** The engine the native socket feeds: the SDR screen's current WaterfallView (set by its host object). */
void setCurrentEngine(const std::shared_ptr<SpectrumEngine>& e);
void clearCurrentEngine(const SpectrumEngine* e);
/** ★★★ 12-17 the native GPU renderer finds its engine here (null = none). */
std::shared_ptr<SpectrumEngine> currentEngine();

/** ★ 12-17 the frame gate's reasons (spec_socket.cpp): 0 want · 1 in flight · 2 changed · 3 startup · 4 heartbeat · 5 held. */
void gateCount(int why);
void gateStats(uint32_t out[11], bool reset);   // + 6 text · 7 gzip · 8 wide · 9 spectrum · 10 other binary

}  // namespace vibespec
