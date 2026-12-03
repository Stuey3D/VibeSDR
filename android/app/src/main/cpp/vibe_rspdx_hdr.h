// vibe_rspdx_hdr.h — WHEN THE RSPdx's HDR PATH MAY ACTUALLY RUN, and the LNA ladder it and the ordinary path have.
//
// ★★★ THE FAULT (Sloper's RSPdx on OpenRSP, 2026-12-03): HDR sat ON as a standing setting while the radio was on FM,
//     where it does nothing. The first retune below 2 MHz (MW at 600 kHz, and 160 m just the same) engaged it, and the
//     radio "locked up": audio and waterfall stopped, listeners dropped, and the stall watchdog never fired.
//
//  What HDR does inside the API (read from OpenRSP 3.15.2-20, vendor/openrsp/src/core/device/rspdx):
//   · hdrActive = hdrEnable && rfHz < 2 MHz (RspdxCalc::hdrActive). Crossing 2 MHz with hdrEnable=1 is a BAND CHANGE:
//     register 8's HDR bit, a different front end, no tuner PLL at all (programRf's HDR branch).
//   · The stream then goes through a digital down-converter: a real input at the converter rate, an NCO that moves
//     Frf to DC with a phase step of Frf·2π / 8 MHz (kHdrDecim4NcoFs), and a decimate-by-4 (any rate but 6 MHz) or
//     by-3 (6 MHz). So the API delivers fs/4 samples, and they are centred on Frf ONLY when the converter runs at 8 MHz.
//   · Nothing in the stream callback says the rate changed (fsChanged is raised only by a Dev_Fs update).
//  VibeServer ran the converter at the SERVER's rate (2 MS/s by default) and never changed it: below 2 MHz the radio
//  delivered 500 kS/s of mis-tuned, aliased IQ into a pipeline built for 2 MS/s. Every consumer starved to a quarter
//  speed — which looks exactly like a hang, while IQ still arrives so no silence detector trips.
//
// ★★ THE RULE THIS FILE HOLDS: the API is told hdrEnable=1 ONLY while HDR can be served whole — tuned below 2 MHz AND a
//    server rate HDR can deliver (2 MS/s, from the converter at 8 MS/s). Everywhere else the API sees hdrEnable=0, so
//    a standing HDR setting is inert above 2 MHz (as it always was in effect) and never re-shapes the stream behind our
//    back. Crossing the boundary is ONE Update carrying the converter rate, the frequency and HDR together, so the API
//    never sees half of the change.
//  ✗ Not verified against the official SDRplay API 3.15 PDF (sdrplay.com/docs returned 404 on 2026-12-03); built on
//    OpenRSP's implementation, which states it matches the official API's behaviour. No antenna rule is enforced here:
//    OpenRSP has none, and none could be confirmed for the official API.
#pragma once
#include <cmath>
#include <cstdint>

namespace vibe {
namespace rspdxhdr {

constexpr double kHdrBelowHz     = 2.0e6;   // HDR exists only below this (RspdxCalc::hdrActive)
constexpr double kHdrConverterHz = 8.0e6;   // the API's HDR NCO is built for this converter rate
constexpr double kHdrOutputHz    = 2.0e6;   // = 8 MHz / 4: what the API hands back in HDR

/** True when a server running at `outRate` S/s can be served by HDR (the API's output is 2 MS/s, full stop). */
inline bool rateServesHdr(double outRate) { return std::fabs(outRate - kHdrOutputHz) < 1.0; }

/** Whether HDR should be LIVE in the hardware: the owner wants it, the radio is below 2 MHz, the rate fits. */
inline bool live(bool wanted, double rfHz, double outRate) {
    return wanted && rfHz > 0.0 && rfHz < kHdrBelowHz && rateServesHdr(outRate);
}

/** Why a wanted HDR is not live — for the one log line that says so. nullptr when it is live (or not wanted). */
inline const char* whyNotLive(bool wanted, double rfHz, double outRate) {
    if (!wanted || live(wanted, rfHz, outRate)) return nullptr;
    if (!(rfHz < kHdrBelowHz)) return "above 2 MHz (HDR applies below 2 MHz only)";
    return "the server's sample rate is not 2 MS/s (HDR delivers 2 MS/s only)";
}

/** The converter rate to program: 8 MHz while HDR is live, otherwise whatever the ordinary path asked for. */
inline double converterFs(bool hdrLive, double ordinaryFs) { return hdrLive ? kHdrConverterHz : ordinaryFs; }

/** ★★ THE RSPdx's LNA LADDER, per band — the count of states 0..n-1. The old table said 27 for everything under
 *  250 MHz; the API has 19 below 12 MHz, 20 to 50, 25 to 60 and 22 on the HDR path (OpenRSP RspdxCalc::lnaValid and
 *  kHdrMaxLna; the same numbers stand in the API header's RSPDX_NUM_LNA_STATES_*). A state past the end is refused
 *  ("LNAstate out of range"), so a gain loop that believed 27 had a dead zone it could not tell from a rail. */
inline int lnaStates(double hz, bool hdrLive) {
    if (hdrLive)          return 22;
    if (hz < 12.0e6)      return 19;
    if (hz < 50.0e6)      return 20;
    if (hz < 60.0e6)      return 25;
    if (hz < 250.0e6)     return 27;
    if (hz < 420.0e6)     return 28;
    if (hz < 1000.0e6)    return 21;
    return 19;
}

/** ★ What one retune / rate change / HDR toggle must send. `fsChange` and `hdrChange` say which parts moved; the
 *  caller ORs Dev_Fs / Tuner_Frf / Ext1 HdrEnable into ONE Update from these. */
struct Plan {
    double  fsHz = 0.0;         // converter rate to program
    uint8_t hdrEnable = 0;      // value for rspDxParams.hdrEnable
    bool    fsChange = false;   // fsHz differs from what the API holds
    bool    hdrChange = false;  // hdrEnable differs from what the API holds
    bool    hdrLive = false;
};

/** Plan the state for (rfHz, outRate) given what the API currently holds (curFs, curHdr). */
inline Plan plan(bool wanted, double rfHz, double outRate, double ordinaryFs, double curFs, uint8_t curHdr) {
    Plan p;
    p.hdrLive   = live(wanted, rfHz, outRate);
    p.hdrEnable = p.hdrLive ? 1 : 0;
    p.fsHz      = converterFs(p.hdrLive, ordinaryFs);
    p.fsChange  = std::fabs(p.fsHz - curFs) > 0.5;
    p.hdrChange = p.hdrEnable != curHdr;
    return p;
}

}  // namespace rspdxhdr
}  // namespace vibe
