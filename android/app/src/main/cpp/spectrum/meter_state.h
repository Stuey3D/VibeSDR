// VibeSDR — MeterState: the CONTRACT between the native signal core (meter_core.*) and whatever draws the live readouts
// (Apple: the Metal renderer in modules/vibe-spectrum/VibeGpuMeters.mm; Android later: its GLES/Vulkan renderer).
//
// ★★★ WHY (Stuart 12-17, "make EVERYTHING native in one big build … anything that can be palmed off to a GPU the better"):
//   the meters were the last thing waking JavaScript on every spectrum frame. React Native also ticks the JS thread every
//   display frame while any JS timer is due within 1 s (RCTTiming kMinimumSleepInterval), so S-cores stayed busy with the
//   window on screen (699: 25 % CPU visible vs 4.6 % minimised). Every value that moves while the user just LISTENS is now
//   computed natively (meter_core) and drawn on the GPU; JS only PUSHES settings when the user changes something.
// ★★★ FEEL IS SACRED ("I want to try and preserve the feel of the app whilst optimising it"; "the SNR bar can remain
//   fluid"): every constant and every step order is the JS's (SDRScreen onSpectrum, constants/meters.ts, sigBar.ts,
//   sigMeterModel.ts), proven by parity tests on recorded frames. Never throttle a readout to save CPU.
//
// Threading: the core runs on the spectrum socket's thread (one step per frame, as the JS did once per frame); the
// renderer reads on the display-link thread. MeterBoard is a seqlock: the writer never blocks, a reader retries.
#pragma once
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace vibespec {

enum : uint8_t { kBarMapLevel = 0, kBarMapSnr = 1, kBarMapSnrPk = 2, kBarMapDbf = 3 };   // constants/sigBar.ts SigBarMap

// One VFO's squelch row (the Audio menu's A/B rows) — MeterValues.ab.
struct MeterAbRow { float level = 0, raw = 0, sql = -1; bool gate = false; };

// Everything a meter / readout / status cell draws. Fixed-size, trivially copyable (the seqlock copies it whole).
struct MeterState {
    uint32_t seq = 0;          // bumps on every core step (renderers skip a frame when unchanged)
    double   atMs = 0;         // epoch ms of the step

    // ── MeterValues (ControlsBar.tsx) — the screen bus ──
    bool  on = false;          // a reading exists (false = meter dark, as `null` MeterValues)
    float level = 0;           // 0..1 smoothed bar fill (0.85 up / 0.35 down per frame)
    float raw = 0;             // 0..1 before smoothing (needle + VU sigma)
    float peak = 0;            // 0..1 peak tick (15-frame hold, then 0.02/frame)
    float snr = 0;             // dB
    float dbfs = 0;            // passband peak, dBFS
    bool  active = false;
    uint8_t link = 0;          // 0..3
    float sql = -1;            // bar position of the squelch line, -1 = none
    float sqlVal = NAN;        // the threshold in the readout's own quantity (NaN = not stated)
    int8_t gate = -1;          // -1 unknown (geometry), 0 open, 1 closed
    uint8_t barMap = kBarMapSnr;
    float ovlEdge = NAN;       // NaN = the map's fixed edge
    bool  adcOvl = false;      // held SIG_BAR_ADC_OVL_HOLD_MS
    bool  abOn = false; MeterAbRow a, b;

    // ── the scaled bus (useScaledMeterBus / scaleMeterValues) — VU + needle, on the printed scale ──
    float sLevel = 0, sRaw = 0, sPeak = 0, sSql = -1;

    // ── text the GPU draws (UTF-8, NUL-terminated). Formatted natively with the JS's own rules. ──
    char reading[24] = {0};    // mode-box reading: "S9+20", "32dB", "-73dB", "28 dBf" (meterText / formatReading)
    bool readingOver = false;  // "OVER" lamp
    bool readingSql = false;   // breathing "SQL"
    char nrBadge[12] = {0};    // "NR75" etc (constants/nrBadge, 5-point / 1 s hysteresis)
    float kbps = 0, fps = 0;   // connection meter (set ~1/s natively from the socket counters)
    // ── ★ added by meter_core (12-17) ──
    bool  sqlAutoOk = false;   // the backend has a channel figure auto squelch can steer from (SDRScreen sqlAutoOk)
};

// Single-writer seqlock. publish() from the core thread; read() from any thread.
class MeterBoard {
public:
    void publish(const MeterState& s) {
        const uint32_t v = ver_.load(std::memory_order_relaxed);
        ver_.store(v + 1, std::memory_order_release);           // odd = writing
        std::atomic_thread_fence(std::memory_order_release);
        std::memcpy(&st_, &s, sizeof s);
        std::atomic_thread_fence(std::memory_order_release);
        ver_.store(v + 2, std::memory_order_release);
    }
    // false only if the writer kept racing (caller keeps its last copy that frame).
    bool read(MeterState& out) const {
        for (int i = 0; i < 4; ++i) {
            const uint32_t v0 = ver_.load(std::memory_order_acquire);
            if (v0 & 1) continue;
            std::atomic_thread_fence(std::memory_order_acquire);
            std::memcpy(&out, &st_, sizeof out);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (ver_.load(std::memory_order_acquire) == v0) return true;
        }
        return false;
    }
private:
    std::atomic<uint32_t> ver_{0};
    MeterState st_;
};

// The one board per process the renderer reads (the core owns writing). Defined in meter_core.cpp.
MeterBoard& meterBoard();

}  // namespace vibespec
