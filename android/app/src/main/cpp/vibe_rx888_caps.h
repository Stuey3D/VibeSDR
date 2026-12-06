// vibe_rx888_caps.h — RX888 MkII: the decisions, the register maths and the gain loop, header-only so the unit tests
// (vibeserver/test-rx888.cpp) and the probe CLI (vibeserver/rx888-probe.cpp) see exactly what the driver does.
// EXPERIMENTAL (V12, 2026-11-30) — docs/v12/RX888.md, research in docs/v12/RX888-RESEARCH.md.
//
// ★★★ WHERE EVERY FACT HERE COMES FROM (no GPL code was copied — see feedback in RX888-RESEARCH.md §4):
//   · vendor requests, SETARGFX3 ids, GPIO bits: ExtIO_sddc's MIT Interface.h and the ringof/rx888-firmware API notes;
//   · the Si5351 registers: Silicon Labs AN619 ("Manually Generating an Si5351 Register Map");
//   · the AD8370 gain law: the Analog Devices AD8370 datasheet;
//   · the FX3 boot image and the 0xA0 download request: Cypress AN76405 / the FX3 Programmer's Manual.
//
// ★★★ DECISIONS (Stuart, 2026-11-30):
//   · 64.8 MS/s DEFAULT (0–32.4 MHz; his own choice for heat). 129.6 MS/s is an ADVANCED owner option with a heat/CPU
//     note — the benchmark never picks it.
//   · HF only. The R828D VHF path is not driven (VHF_EN stays low).
//   · Firmware: ringof v0.1.0 (MIT application + Cypress SDK object code, no GPL), FETCHED at install / first use and
//     sha256-pinned — never shipped in our package. An owner folder may hold another image, which then wins.
//   · Randomiser ON (undone on the host), dither an owner/test toggle (off by default).
//   · Gain: the attenuator and the VGA as ONE ladder of steps; our own loop (Agc below — RMS-steered with an over-range
//     budget since b101) drives it.
//   · Per-radio ppm correction by programming the Si5351 ourselves over the FX3's I2C passthrough.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cctype>
#include <cstdlib>
#include <deque>
#include <string>
#include <vector>
#include "vibe_usb_link.h"   // ★ b101 link speed → allowed rates → words (shared with the USRP)

namespace vibe {
namespace rx888 {

// ── USB ─────────────────────────────────────────────────────────────────────────────────────────────────────────
constexpr uint16_t kVid      = 0x04b4;   // Cypress
constexpr uint16_t kPidBoot  = 0x00f3;   // FX3 ROM bootloader — no firmware yet
constexpr uint16_t kPidFw    = 0x00f1;   // our firmware running (re-enumerated, the board's own serial)
constexpr uint8_t  kEpIn     = 0x81;     // the one bulk IN endpoint (wMaxPacketSize 1024, bMaxBurst 15)
constexpr int      kIface    = 0;

/** Vendor requests (bmRequestType vendor | device). 32-bit little-endian data words. */
enum Req : uint8_t {
    kFx3Load     = 0xA0,   // the ROM bootloader's RAM download / jump (AN76405)
    kStartFx3    = 0xAA,   // start GPIF + the stream — the ADC clock must already be running
    kStopFx3     = 0xAB,
    kTestFx3     = 0xAC,   // IN 4 B: [hw model, fw major, fw minor, request counter]
    kGpioFx3     = 0xAD,   // OUT 4 B: the WHOLE GPIO word each time
    kI2cWFx3     = 0xAE,   // OUT ≤64 B: wIndex = 8-bit slave address, wValue = register
    kI2cRFx3     = 0xAF,   // IN  ≤64 B
    kResetFx3    = 0xB1,   // back to the ROM bootloader (00f3) — the firmware must be loaded again
    kStartAdc    = 0xB2,   // OUT 4 B: the firmware sets the Si5351 to N Hz itself (our fallback)
    kGetStats    = 0xB3,   // ringof firmware only
    kSetArgFx3   = 0xB6,   // wIndex = argument id, wValue = value
    kReadInfoDbg = 0xBA,
};
/** SETARGFX3 ids on the RX888r2. ★ Unknown ids STALL on the ringof firmware — never send the SDDC-only ones. */
enum Arg : uint16_t { kArgAtt = 10, kArgVga = 11 };
constexpr uint8_t kModelRx888r2 = 0x04;

/** GPIO word bits on the RX888r2. */
enum Gpio : uint32_t {
    kGpioShutdown = 1u << 5,
    kGpioDither   = 1u << 6,
    kGpioRandom   = 1u << 7,
    kGpioBiasHf   = 1u << 8,
    kGpioBiasVhf  = 1u << 9,
    kGpioLedY     = 1u << 10, kGpioLedR = 1u << 11, kGpioLedB = 1u << 12,
    kGpioAttSel0  = 1u << 13, kGpioAttSel1 = 1u << 14,
    kGpioVhfEn    = 1u << 15,   // ★ never set here — HF only
    kGpioPgaEn    = 1u << 16,
};
/** The word for the HF path with the owner's switches. VHF_EN stays clear (HF only).
 *  ★★ UNVERIFIED ON A RADIO: whether ATT_SEL0/1 or PGA_EN must be set for the HF attenuator / VGA to be in circuit.
 *     The published notes give the bit positions but not the HF default, so the word carries only what is certain,
 *     and VIBE_RX888_GPIO_EXTRA (hex, ORed in — also rx888-probe --gpio-extra) lets the first radio session try the
 *     others against the noise floor. Settle it there, then fix the default here. */
inline uint32_t gpioWord(bool randomiser, bool dither, bool biasHf) {
    uint32_t w = 0;
    if (const char* e = std::getenv("VIBE_RX888_GPIO_EXTRA")) if (*e) w |= (uint32_t)std::strtoul(e, nullptr, 16);
    w &= ~(uint32_t)kGpioVhfEn;
    if (randomiser) w |= kGpioRandom;
    if (dither)     w |= kGpioDither;
    if (biasHf)     w |= kGpioBiasHf;
    return w;
}

// ── Rates ───────────────────────────────────────────────────────────────────────────────────────────────────────
constexpr double kRefHz       = 27e6;     // the board's crystal into the Si5351
constexpr double kRateDefault = 64.8e6;   // 0–32.4 MHz (VCO 648 MHz = 27 × 24 ÷ 10: integer PLL AND integer divider)
constexpr double kRateWide    = 129.6e6;  // 0–64.8 MHz — ADVANCED: twice the USB (259 MB/s), CPU and heat
/* ★★★ b101 THE REDUCED RATES FOR A USB 2 LINK (Stuart 12-05: "RX888 offer limited rates same for the B210 and other USB 3
 *  WideBand SDR's"). USB 2 carries ~35 MB/s sustained (vibe_usb_link.h); one RX888 sample is one int16 (2 bytes), so the
 *  ADC must run at ≤ 17.5 MS/s. Two rates, both a quarter / an eighth of the default so every figure stays exact:
 *    · 16.2 MS/s — 32.4 MB/s (93 % of the budget): 0–8.1 MHz — LW, MW, 160 / 80 / 60 / 40 m. The default on USB 2.
 *    · 8.1 MS/s  — 16.2 MB/s (46 %): 0–4.05 MHz — LW, MW, 160 / 80 m. Where 16.2 lost samples (the step-down).
 *  ★ The clock: both from the same 648 MHz VCO as 64.8 MS/s (27 MHz × 24), ÷ 40 and ÷ 80 — integer PLL and integer
 *    MultiSynth, the Si5351's lowest-jitter mode (si5351Plan picks them; the firmware's STARTADC is asked for the
 *    frequency the same way). The LTC2208 is specified from 1 MS/s, so both are inside its range.
 *  ★ The converter chain (vibe_rx888_dsp.h: fs/4 shift + half-band ÷ 2) is rate-relative — the output is complex fs/2 on
 *    fs/4 at any ADC rate (8.1 MS/s on 4.05 MHz; 4.05 MS/s on 2.025 MHz) with the same image rejection, scaled: ≥ 70 dB
 *    over 0.19–7.9 MHz at 16.2 MS/s. Transfers stay 512 KB (a whole number of USB 2's 512-byte packets): 16 ms each at
 *    16.2 MS/s, 32 ms at 8.1, with the Linux queue of 16 = 259 / 518 ms.
 *  ★★ THE ALIAS. The MkII's input filter is built for its full rate (~60 MHz); at a reduced ADC rate everything between
 *     fs/2 and ~60 MHz reaches the ADC and folds back, mirrored, onto 0–fs/2. So the owner is told the span AND to fit a
 *     low-pass filter at the span (usbRateNote) — without one, 20 m lands on 40 m's neighbours as mirrored ghosts.
 *  ★★ b101 ALSO OFFERED ON USB 3 (Stuart 12-05: "yes offer all rates for the rx888") — after 64.8 / 129.6, as a CPU saver
 *     for a weak machine (a quarter / an eighth of the front end's work). The alias is about the ADC rate, not the link,
 *     so the owner who chooses one on USB 3 gets the same span / low-pass words (reducedRateNote). On USB 2 only these
 *     two are offered: 64.8 / 129.6 cannot be carried there at all, and a control whose every use fails is not offered. */
constexpr double kRateUsb2    = 16.2e6;   // 0–8.1 MHz  — USB 2 (reduced)
constexpr double kRateUsb2Low = 8.1e6;    // 0–4.05 MHz — USB 2, stepped down
constexpr double kBytesPerSample = 2.0;   // one int16 real sample on the wire
/** The ADC rates an owner may choose on a fast link, default first. */
inline std::vector<double> adcRates() { return { kRateDefault, kRateWide }; }
/** ★ b101 the reduced ones, for a link that cannot carry adcRates() — default (the fastest that fits) first. */
inline std::vector<double> reducedAdcRates() { return { kRateUsb2, kRateUsb2Low }; }
inline bool near1(double a, double b) { return std::fabs(a - b) < 1.0; }
inline bool isAdcRate(double hz) {
    return near1(hz, kRateDefault) || near1(hz, kRateWide) || near1(hz, kRateUsb2) || near1(hz, kRateUsb2Low);
}
/** What the server sees after our real→complex stage: complex at fs/2, centred on fs/4, covering 0 … fs/2. */
struct Output { double rate, centreHz, lowHz, highHz; };
inline Output outputFor(double adcHz) { return { adcHz / 2.0, adcHz / 4.0, 0.0, adcHz / 2.0 }; }
/** The complex rate the server is given → the ADC rate behind it (the shim speaks complex rates). Any of the four. */
inline double adcForOutput(double complexHz) {
    for (double a : { kRateWide, kRateDefault, kRateUsb2, kRateUsb2Low }) if (std::fabs(complexHz - a / 2) < 1.0) return a;
    return kRateDefault;
}
/** ★ THE CONFIG's `rate` FOR AN RX888 IS THE COMPLEX RATE the server runs at (what hwinfo's `rates` lists and the Setup
 *  page sends back): 32 400 000 = the default ADC 64.8 MS/s, 64 800 000 = the advanced ADC 129.6 MS/s, and (b101, a USB 2
 *  link) 8 100 000 = ADC 16.2, 4 050 000 = ADC 8.1. 129 600 000 is accepted too (an owner who typed the ADC figure).
 *  Anything else — a stale rate from another radio — is the default. ★ The link still decides what runs (ratePlan):
 *  a reduced rate saved on USB 2 runs at the default on USB 3, and 32.4 MS/s on USB 2 runs at the reduced default. */
inline double adcRateFromConfig(double hz) {
    if (std::fabs(hz - kRateWide) < 1e3 || std::fabs(hz - kRateWide / 2) < 1e3) return kRateWide;
    if (std::fabs(hz - kRateUsb2 / 2) < 1e3) return kRateUsb2;
    if (std::fabs(hz - kRateUsb2Low / 2) < 1e3) return kRateUsb2Low;
    return kRateDefault;
}
/** ★ The heat/CPU note the Setup page shows beside 129.6 MS/s — the words live here, with the decision. */
inline const char* wideRateNote() {
    return "129.6 MS/s covers 0-64.8 MHz but doubles the USB traffic (259 MB/s), the front end's CPU and the radio's "
           "heat. 64.8 MS/s (0-32.4 MHz) covers all of HF and is the recommended setting.";
}

// ── USB transfer shape (★ within usbfs_memory_mb = 16, the kernel default — never a host change) ───────────────
constexpr int kXferBytes = 512 * 1024;   // 32 × 16 KB bursts — 4.05 ms at 64.8 MS/s
/** ★★ b101 WHETHER THIS HOST HAS LINUX's usbfs CAP. Linux (and Android, which is Linux) refuses submitted transfers past
 *  usbfs_memory_mb (16 MB by default); macOS has no such cap — its libusb backend hands each transfer to IOKit, which
 *  maps the buffer as it is. */
#if defined(__APPLE__)
constexpr bool kHostUsbfsCap = false;
#else
constexpr bool kHostUsbfsCap = true;
#endif
/** Transfers kept in flight: 8 MB at 64.8 MS/s (64 ms of slack), 12 MB at 129.6 (48 ms). Both under 16 MB.
 *  ★★ b101 THE MAC (no usbfs cap): 32 at 64.8 MS/s (16 MB, 129 ms) and 48 at 129.6 (24 MB, 97 ms). Same 512 KB size —
 *  a whole number of the FX3's 16 KB bursts, and what the Linux path has proven — but twice the queue: on macOS a
 *  completion travels IOKit → libusb's own run-loop thread → our reaper, one more hop than usbfs, and the FX3's own
 *  buffers last well under a millisecond at 130 MB/s, so a moment with nothing queued is lost samples. More requests
 *  queued is the cheap insurance; a Mac has the RAM. UNMEASURED on a radio — the first Mac session checks usbDrops. */
inline int xfersInFlight(double adcHz, bool usbfsCap = kHostUsbfsCap) {
    if (!usbfsCap) return adcHz > 100e6 ? 48 : 32;
    return adcHz > 100e6 ? 24 : 16;
}

/** ★★★ b101 THE USB LINK → THE RATES → THE WORDS (vibe_usb_link.h; Stuart 12-05: "RX888 offer limited rates same for the
 *  B210 and other USB 3 WideBand SDR's"). After the firmware has re-enumerated the radio the driver asks libusb what speed
 *  it linked at (the bootloader is always USB 2, even on a USB 3 port) and asks this what to offer.
 *  `libusbSpeed` is libusb's enum as an int (0 unknown, 1 low, 2 full, 3 high, 4 super, 5 super-plus, 6 super-plus x2),
 *  so this header stays free of libusb.h and the test can drive every value.
 *  ★ HISTORY: the first b101 cut REFUSED USB 2 outright ("no reduced rate" — the alias argument below). Stuart chose the
 *    other way: offer the reduced rates and SAY so, alias warning and filter advice included. USB 1.1 is still refused —
 *    nothing wideband fits ~1 MB/s.
 *  ★ UNKNOWN (a host libusb that cannot tell) is allowed at the full rates, with a note in the log: refusing a radio that
 *    may well be on USB 3 would be worse than the drop counters (and the step-down judge) that would then say so. */
struct LinkVerdict {
    bool ok = true;            // open it
    bool checked = true;       // false = the speed was not reported (ok, unverified)
    bool limited = false;      // ★ b101 a slow link: only reducedAdcRates()
    double maxAdcHz = kRateWide;
    std::string message;       // refused: the owner's sentence (Setup page radio status); limited: usbRateNote
};
inline const char* linkSpeedName(int s) { return usblink::speedName(s); }
/** The ADC rates this link can carry: on USB 3 (or unknown) adcRates() THEN reducedAdcRates() (★ b101 the CPU savers,
 *  Stuart 12-05 — the default and order otherwise unchanged); reducedAdcRates() alone on USB 2 (`limited`); none on
 *  USB 1.1. */
inline usblink::Plan linkPlan(int libusbSpeed) {
    auto p = usblink::plan(libusbSpeed, adcRates(), reducedAdcRates(), kBytesPerSample);
    if (p.ok && !p.limited)
        for (double r : reducedAdcRates()) {
            bool have = false; for (double x : p.rates) have |= near1(x, r);
            if (!have && (libusbSpeed <= usblink::kUnknown || usblink::fits(r, kBytesPerSample, libusbSpeed))) p.rates.push_back(r);
        }
    return p;
}
/** ★ b101 a reduced ADC rate (16.2 / 8.1 MS/s) — the ones that fold back without a low-pass filter. */
inline bool isReducedRate(double adcHz) { return near1(adcHz, kRateUsb2) || near1(adcHz, kRateUsb2Low); }
/** ★ THE OWNER'S SENTENCE FOR A REDUCED RATE — the link, why, the span, the alias and the filter, the fix. Pure ASCII
 *  (it travels in hwinfo JSON and the status file). */
inline std::string usbRateNote(int libusbSpeed, double adcHz) {
    const std::string span = usblink::msps(adcHz / 2);
    return std::string("This RX888 is connected at ") + linkSpeedName(libusbSpeed)
         + ", which carries about 35 MB/s - not enough for its full 64.8 MS/s (130 MB/s). It runs at a reduced "
         + usblink::msps(adcHz) + " MS/s instead and receives 0-" + span + " MHz. Its input filter is built for the full "
           "rate, so signals above " + span + " MHz still reach it and fold back into 0-" + span + " MHz, mirrored: fit a "
         + (adcHz > 12e6 ? "8 MHz" : "4 MHz") + " low-pass filter in front of it. For all of HF, plug it into a USB 3 port "
           "(usually blue or marked SS) with a USB 3 cable.";
}
/** ★★ b101 THE SAME WORDS WITHOUT THE LINK — a reduced rate CHOSEN on USB 3 (or an unknown link) to save CPU (Stuart
 *  12-05). The fold-back is the ADC rate's, not the cable's, so the span, the alias and the filter are said all the same.
 *  Empty for a full rate. Pure ASCII. */
inline std::string reducedRateNote(double adcHz) {
    if (!isReducedRate(adcHz)) return "";
    const std::string span = usblink::msps(adcHz / 2);
    return std::string("This RX888 runs at a reduced ") + usblink::msps(adcHz) + " MS/s, chosen to save CPU, and receives 0-"
         + span + " MHz. Its input filter is built for the full rate, so signals above " + span + " MHz still reach it "
           "and fold back into 0-" + span + " MHz, mirrored: fit a " + (adcHz > 12e6 ? "8 MHz" : "4 MHz")
         + " low-pass filter in front of it. Choose 64.8 MS/s for all of HF.";
}
/** ★ …AND WHEN THE LINK COULD NOT CARRY EVEN THAT: the step-down, said (DropJudge fired at `fromHz`). */
inline std::string stepDownNote(double fromHz, double toHz, const std::string& why) {
    return std::string("It lost samples at ") + usblink::msps(fromHz) + " MS/s on this link"
         + (why.empty() ? std::string() : " (" + why + ")") + ", so VibeServer stepped it down to " + usblink::msps(toHz)
         + " MS/s (0-" + usblink::msps(toHz / 2) + " MHz). Choosing another rate tries again.";
}
/** At the lowest rate and still losing samples: nothing lower to step to — said, never hidden. */
inline std::string stillDroppingNote(double adcHz, const std::string& why, int libusbSpeed = usblink::kHigh) {
    return std::string("It is still losing samples at ") + usblink::msps(adcHz) + " MS/s"
         + (why.empty() ? std::string() : " (" + why + ")")
         + (usblink::slow(libusbSpeed)
                ? " - the USB 2 port is shared with other devices or this computer is busy. A USB 3 port cures it."
                : " - there is no lower rate; this computer is busy or the USB port is shared with other devices. Fewer "
                  "background decoders, or a port of its own, cures it.");
}
inline LinkVerdict linkVerdict(int libusbSpeed) {
    LinkVerdict v;
    const auto p = linkPlan(libusbSpeed);
    v.checked = p.checked;
    if (!p.ok) {
        v.ok = false; v.maxAdcHz = 0;
        v.message = std::string("This RX888 is connected at ") + linkSpeedName(libusbSpeed)
                  + " speed, which cannot carry even its reduced USB 2 rate - plug it into a USB 3 port (usually blue or "
                    "marked SS) with a USB 3 cable, directly or through a USB 3 hub.";
        return v;
    }
    v.limited = p.limited;
    v.maxAdcHz = *std::max_element(p.rates.begin(), p.rates.end());
    if (v.limited) v.message = usbRateNote(libusbSpeed, p.rates.front());
    return v;
}
/** ★★★ THE RATE TO RUN, decided BEFORE the radio opens (main.cpp locks the range from it; the Mac's Simple mode the same):
 *  the link's offered rates, less a remembered step-down (`capAdcHz`, vibe_usb_link.h readCap), then the owner's saved
 *  rate if offered, else the highest offered below it, else the link's default. */
struct RatePlan {
    bool ok = true, checked = true, limited = false, stepped = false;
    int speed = 0;
    std::vector<double> adcRates;   // offered on this link (after the cap), default first
    double adcHz = kRateDefault;    // the one to run
    std::string note;               // empty, or the owner's words (limited / stepped / refused)
};
inline RatePlan ratePlan(int libusbSpeed, double configRate, const usblink::Cap& cap = usblink::Cap{}) {
    RatePlan r; r.speed = libusbSpeed;
    const auto p = linkPlan(libusbSpeed);
    r.checked = p.checked;
    if (!p.ok) { r.ok = false; r.adcRates.clear(); r.adcHz = 0; r.note = linkVerdict(libusbSpeed).message; return r; }
    r.limited = p.limited;
    r.adcRates = usblink::capped(p.rates, cap.capHz);
    r.stepped = cap.capHz > 0 && r.adcRates.size() < p.rates.size();
    r.adcHz = usblink::pick(r.adcRates, configRate > 0 ? adcRateFromConfig(configRate) : kRateDefault);
    if (r.limited) r.note = usbRateNote(libusbSpeed, r.adcHz);
    else r.note = reducedRateNote(r.adcHz);   // ★ b101 a CPU-saver rate chosen on USB 3: the alias words, link-neutral
    if (r.stepped) r.note += (r.note.empty() ? "" : " ") + stepDownNote(cap.fromHz, r.adcHz, "");
    return r;
}
/** The remembered step-down's file for a radio, beside the config (`dir`): rx888-rate-cap-<serial>. */
inline std::string capPath(const std::string& dir, const std::string& serial) {
    std::string tag;
    for (char c : serial) if (std::isalnum((unsigned char)c) || c == '-' || c == '_') tag += c;
    return dir.empty() ? std::string() : dir + "/rx888-rate-cap-" + (tag.empty() ? std::string("radio") : tag);
}
/** ★★ b101 THE CONVERTER'S SLACK, BY TIME (2026-12-04). Extra buffers for the converter's queue (not submitted, so not
 *  counted by usbfs): what lies between a completed transfer and the oldest-dropped rule. It was 8 at every rate — 32 ms
 *  at 64.8 MS/s and only 16 ms at 129.6 — and the live server (RX888 MkII, 32.4 MS/s locked, 72 background picture
 *  decoders, load ~6.7) dropped whole buffers four times in a morning: as two listeners joined, across a gain step, and
 *  twice with no trigger at all ("source driver-counted", 4–8 ms each). Now ~130 ms at either rate — the USRP's
 *  over-buffer is ~100 ms for the same reason.
 *  ★ RAM: 32 × 512 KB = 16 MB at 64.8 MS/s (was 4 MB), 64 × 512 KB = 32 MB at 129.6 (was 4 MB). Reserved, not resident:
 *    the free list is LIFO, so a converter that keeps up reuses the same few buffers and the rest are never touched —
 *    their pages are only faulted in the first time a backlog actually reaches them.
 *  ★ LATENCY: none while the converter keeps up — it takes each buffer the moment it is queued, so the queue sits empty.
 *    Depth is only spent while it is behind, which is exactly when the alternative was a hole. */
constexpr double kConvSlackS = 0.13;
inline int xfersSpare(double adcHz) {
    const double perXferS = (double)kXferBytes / 2.0 / (adcHz > 0 ? adcHz : kRateDefault);   // int16 words
    return std::max(8, (int)std::lround(kConvSlackS / perXferS / 8.0) * 8);   // whole eights: 32 at 64.8, 64 at 129.6
}

/** ★★ b101 THE TRANSFER QUEUE'S POLICY, header-only so test-rx888 can stall a consumer against it (the driver's reaper and
 *  converter use exactly this, under their own lock). Indices into the driver's transfer array:
 *    · `ready` — completed, waiting for the converter, oldest first;
 *    · `freeList` — converted (or never used), LIFO so the hot buffers stay hot.
 *  The USB side NEVER waits for the DSP: a transfer to resubmit comes from the free list, else the OLDEST ready buffer is
 *  dropped and reused (`dropped` says which, so the caller can carry its hole forward). */
struct XferQueue {
    std::vector<int> freeList;
    std::deque<int> ready;
    void reset(int total, int inflight) {
        freeList.clear(); ready.clear();
        for (int i = total - 1; i >= inflight; --i) freeList.push_back(i);   // back() = the lowest spare first
    }
    void pushFree(int idx) { freeList.push_back(idx); }
    /** The converter's take: the oldest ready buffer, or -1. */
    int take() { if (ready.empty()) return -1; const int i = ready.front(); ready.pop_front(); return i; }
    /** The reaper's: the transfer to resubmit now. `dropped` = the ready buffer sacrificed for it, else -1. */
    int nextForUsb(int& dropped) {
        dropped = -1;
        if (!freeList.empty()) { const int i = freeList.back(); freeList.pop_back(); return i; }
        if (!ready.empty()) { dropped = take(); return dropped; }
        return -1;
    }
};

// ── Si5351 (AN619) ──────────────────────────────────────────────────────────────────────────────────────────────
constexpr uint8_t kSi5351I2c = 0xC0;   // 8-bit address (0x60 << 1) — the FX3 passthrough wants it this way
/** A Si5351 fraction a + b/c in the AN619 P1/P2/P3 form. */
struct Si5351Frac { uint32_t a = 0, b = 0, c = 1; uint32_t p1 = 0, p2 = 0, p3 = 1; };
inline Si5351Frac si5351Encode(uint32_t a, uint32_t b, uint32_t c) {
    Si5351Frac f; f.a = a; f.b = b; f.c = c;
    const uint32_t fl = (uint32_t)((128ull * b) / c);
    f.p1 = 128u * a + fl - 512u;
    f.p2 = (uint32_t)(128ull * b - (uint64_t)c * fl);
    f.p3 = c;
    return f;
}
/** The best rational b/c ≈ x (0 ≤ x < 1) with c ≤ maxC — continued fractions (exact when x is a small fraction). */
inline void bestRational(double x, uint32_t maxC, uint32_t& b, uint32_t& c) {
    // convergents h/k of x
    uint64_t h0 = 0, h1 = 1, k0 = 1, k1 = 0;
    double r = x;
    b = 0; c = 1;
    for (int it = 0; it < 64; ++it) {
        const double ai = std::floor(r);
        const uint64_t a = (uint64_t)ai;
        const uint64_t h2 = a * h1 + h0, k2 = a * k1 + k0;
        if (k2 > maxC) {
            // the best semiconvergent within the bound
            const uint64_t t = (maxC - k0) / (k1 ? k1 : 1);
            const uint64_t hs = t * h1 + h0, ks = t * k1 + k0;
            if (ks > 0 && ks <= maxC && std::fabs((double)hs / ks - x) < std::fabs((double)h1 / (k1 ? k1 : 1) - x)) {
                b = (uint32_t)hs; c = (uint32_t)ks;
            } else if (k1 > 0) { b = (uint32_t)h1; c = (uint32_t)k1; }
            return;
        }
        h0 = h1; h1 = h2; k0 = k1; k1 = k2;
        b = (uint32_t)h1; c = (uint32_t)k1;
        const double frac = r - ai;
        if (frac < 1e-12) return;
        r = 1.0 / frac;
    }
}
/** ★ THE CLOCK PLAN for an ADC rate with a ppm correction. The output MultiSynth stays an even INTEGER (MS_INT, the
 *  lowest-jitter mode) and the correction goes into the PLL fraction, whose denominator allows ~1e-6 Hz of resolution
 *  on the VCO. The divider is chosen at the NOMINAL crystal, preferring one that makes the PLL an integer too
 *  (AN619: both integer = the lowest jitter): 64.8 MS/s = 27 × 24 = 648 MHz ÷ 10; 129.6 MS/s can only be 777.6 MHz ÷ 6
 *  (27 × 28.8, fractional). `ppm` is the CRYSTAL's error: +10 = the crystal runs 10 ppm fast. */
struct Si5351Plan {
    bool ok = false; std::string err;
    double refHz = 0, vcoHz = 0, outHz = 0;   // outHz = what the registers will actually produce
    uint32_t msDiv = 0;                         // the output divider (integer)
    Si5351Frac pll, ms;
    std::vector<std::pair<uint8_t, uint8_t>> regs;   // (register, value) in write order
};
inline Si5351Plan si5351Plan(double adcHz, double ppm, double nominalRefHz = kRefHz) {
    Si5351Plan p;
    p.refHz = nominalRefHz * (1.0 + ppm * 1e-6);
    // an even integer divider that puts the VCO in its 600–900 MHz range — one giving an integer PLL first
    uint32_t d = 0;
    for (uint32_t t = 6; t <= 900; t += 2) {
        const double vco = adcHz * t;
        if (vco < 600e6 || vco > 900e6) continue;
        const double r = vco / nominalRefHz;
        if (std::fabs(r - std::round(r)) < 1e-9) { d = t; break; }
        if (d == 0) d = t;
    }
    if (d == 0 || d < 6) { p.err = "no integer Si5351 divider puts the VCO in range for that rate"; return p; }
    p.msDiv = d;
    const double vco = adcHz * d;
    const double ratio = vco / p.refHz;
    const uint32_t a = (uint32_t)std::floor(ratio);
    if (a < 15 || a > 90) { p.err = "PLL multiplier out of range"; return p; }
    uint32_t b = 0, c = 1;
    bestRational(ratio - a, 1048575u, b, c);
    if (b >= c) { b = 0; c = 1; }
    p.pll = si5351Encode(a, b, c);
    p.ms  = si5351Encode(d, 0, 1);
    p.vcoHz = p.refHz * ((double)a + (double)b / (double)c);
    p.outHz = p.vcoHz / d;
    // ── registers (AN619): PLLA 26-33, MS0 42-49, CLK0 control 16, integer-mode bit in 22, reset 177 ──
    auto put = [&](uint8_t base, const Si5351Frac& f, uint8_t extra44) {
        p.regs.push_back({ (uint8_t)(base + 0), (uint8_t)((f.p3 >> 8) & 0xFF) });
        p.regs.push_back({ (uint8_t)(base + 1), (uint8_t)(f.p3 & 0xFF) });
        p.regs.push_back({ (uint8_t)(base + 2), (uint8_t)(extra44 | ((f.p1 >> 16) & 0x03)) });
        p.regs.push_back({ (uint8_t)(base + 3), (uint8_t)((f.p1 >> 8) & 0xFF) });
        p.regs.push_back({ (uint8_t)(base + 4), (uint8_t)(f.p1 & 0xFF) });
        p.regs.push_back({ (uint8_t)(base + 5), (uint8_t)(((f.p3 >> 12) & 0xF0) | ((f.p2 >> 16) & 0x0F)) });
        p.regs.push_back({ (uint8_t)(base + 6), (uint8_t)((f.p2 >> 8) & 0xFF) });
        p.regs.push_back({ (uint8_t)(base + 7), (uint8_t)(f.p2 & 0xFF) });
    };
    p.regs.push_back({ 3, 0xFF });                              // all outputs off while the PLL moves
    p.regs.push_back({ 16, 0x80 });                             // CLK0 powered down while it is written
    put(26, p.pll, 0);
    p.regs.push_back({ 22, (uint8_t)(b == 0 ? 0x40 : 0x00) });  // FBA_INT: integer PLL only when it is one
    put(42, p.ms, 0);                                           // R0_DIV = 1, DIVBY4 off
    p.regs.push_back({ 16, 0x4F });                             // CLK0 on, MS0_INT, PLLA, MultiSynth0, 8 mA
    p.regs.push_back({ 177, 0x20 });                            // reset PLLA
    p.regs.push_back({ 3, 0xFE });                              // CLK0 enabled (the others stay off — HF only)
    p.ok = true;
    return p;
}
/** What a register image produces — the inverse, for the tests. */
inline double si5351Decode(double refHz, const Si5351Frac& pll, const Si5351Frac& ms) {
    auto val = [](const Si5351Frac& f) {   // back from P1/P2/P3 (AN619 eq. 2)
        return ((double)f.p1 + 512.0 + (double)f.p2 / (double)f.p3) / 128.0;
    };
    return refHz * val(pll) / val(ms);
}

// ── Gain ────────────────────────────────────────────────────────────────────────────────────────────────────────
/** AD8370 high-gain mode: linear gain = code × 0.055744 × 7.079458 (datasheet). */
inline double vgaDb(int code) { return code <= 0 ? -99.0 : 20.0 * std::log10((double)code * 0.055744 * 7.079458); }
inline int vgaCodeFor(double db) {
    int c = (int)std::lround(std::pow(10.0, db / 20.0) / (0.055744 * 7.079458));
    return std::max(1, std::min(127, c));
}
constexpr uint16_t kVgaHighMode = 0x80;
/** One step of the ladder: the DAT-31 attenuator (0.5 dB codes) and the AD8370 code, and what they add up to. */
struct GainStep { int attCode = 0; int vgaCode = 0; int tenthDb = 0; };
/** ★★ THE LADDER, ascending, 0 … 34 dB in 1 dB steps. Above +17 dB only the VGA moves (the attenuator at 0 keeps the
 *  noise figure); below it the VGA holds at +17 dB (code 18 — below that its codes are more than 1 dB apart: 9→10 is
 *  0.9 dB, 11→12 is 0.8, and the log law gets coarser still) and the 0.5 dB attenuator takes over. A negative request is AUTO — so the ladder itself never goes below 0. Figures are NOMINAL (datasheet),
 *  not calibrated to dBm. */
inline std::vector<GainStep> gainLadder() {
    std::vector<GainStep> v;
    const int vgaFloor = vgaCodeFor(17.0);
    const double floorDb = vgaDb(vgaFloor);
    for (int g = 0; g <= 34; ++g) {
        GainStep s;
        if (g < 17) {
            s.vgaCode = vgaFloor;
            const double att = floorDb - g;                       // dB of attenuation needed
            s.attCode = std::max(0, std::min(63, (int)std::lround(att * 2.0)));
            s.tenthDb = (int)std::lround((floorDb - s.attCode * 0.5) * 10.0);
        } else {
            s.vgaCode = vgaCodeFor((double)g);
            s.attCode = 0;
            s.tenthDb = (int)std::lround(vgaDb(s.vgaCode) * 10.0);
        }
        if (!v.empty() && s.tenthDb <= v.back().tenthDb) continue;   // keep it strictly ascending
        v.push_back(s);
    }
    return v;
}
inline int nearestStep(const std::vector<GainStep>& l, int tenthDb) {
    int best = 0;
    for (int i = 1; i < (int)l.size(); ++i)
        if (std::abs(l[i].tenthDb - tenthDb) < std::abs(l[best].tenthDb - tenthDb)) best = i;
    return best;
}
/** AUTO starts here — the quiet side (~+11 dB: the VGA at its floor, 6 dB of attenuation) and climbs. */
inline int autoStartStep(const std::vector<GainStep>& l) { return nearestStep(l, 110); }

/** ★★★ THE GAIN LOOP — VibeAGC for a direct-sampling ADC (b101, 2026-12-02; Stuart: "go for −18").
 *
 *  WHAT CHANGED AND WHY. The first loop (11-30) steered by PEAK and cut 3–6 dB on ANY clipped sample. Measured on
 *  Stuart's aerial on 12-02 21:01–21:14 UTC (rx888stat, 1 s, silent session): about 23 clipping windows an hour, each a
 *  single isolated 100 ms window of 11–81 samples on the rail, and a clipped-sample fraction of 3e-9. Every one of them
 *  cost a 3–6 dB cut and ~20–40 s of climbing back, so the gain spent its night 3–6 dB under where it could sit, for
 *  clips nobody could hear (a few tens of samples a few % over the rail add ~1e-3 FS² of impulse to a whole window).
 *  The reference loop (docs/v12/RX888-GAIN-REFERENCE.md, a facts-only description — no code was read) steers by the
 *  RMS of the raw words and counts over-ranges without acting on them. This one does both halves its own way:
 *
 *    · STEERED BY RMS. Each ~100 ms window brings the DC-removed RMS of the int16 words (vibe_rx888_dsp.h Stats). Once
 *      a second (kActEveryS) the mean power of the windows since the last action is compared with the owner's target
 *      (default kTargetDefault = −18 dBFS RMS, settable kTargetMin … kTargetMax in whole dB). Inside ±kHoldBandDb it does
 *      nothing; outside it JUMPS to the target in one move (the ladder rung nearest the gain that would put the RMS
 *      there). The window just after a move is not used for steering (the write lands inside it).
 *    · AN OVER-RANGE BUDGET, NOT A TRIGGER. An isolated clipping window does nothing. Over the last kBudgetWindowS:
 *        - kBudgetWindows or more clipping windows, or more than kBudgetFraction of the samples over range
 *          → cut kBudgetCutDb, no climbing for kBudgetHoldS;
 *        - a single window with more than kProtectFraction over range (an ADC genuinely driven into the rails, not a
 *          crest touching it) → cut kProtectCutDb AT ONCE, the same hold. This is the ADC's protection and is kept.
 *      ★ One window cannot breach the fraction alone without also being a protect window (1e-5 of 10 s = 1e-3 of
 *        100 ms), so "isolated windows do nothing" holds for both halves of the budget.
 *    · THE CUT IS PAID BACK. What a budget/protect cut took (debtDb) is climbed back 1 dB every kRecoverEveryS once
 *      the hold is over and kRecoverQuietS have passed with no clipping window — never above the target. Without it a
 *      cut inside the hold band would stay for ever (nothing outside the band asks for a move).
 *
 *  Numbers for Stuart's aerial at −18 (12-02 report): ≈ +6–8 dB over the old loop's night average; projected ~700
 *  isolated clipping windows an hour (0.2 a second) and a clipped fraction ~6e-7 — 1,600× under the 0.1 % rule of
 *  thumb, and none of them acted on. Fed every ~100 ms from the converter thread. Pure — the tests drive it. */
struct AgcWindow {
    uint64_t clips = 0, samples = 0;   // over-range samples / samples in the window
    double rmsDbfs = -200, peakDbfs = -200;
};
struct Agc {
    static constexpr int    kTargetDefault   = -18;     // dBFS RMS (Stuart 12-02: "go for −18")
    static constexpr int    kTargetMin       = -25;     // the owner's range, whole dB
    static constexpr int    kTargetMax       = -14;
    static constexpr double kHoldBandDb      = 5.5;     // ± around the target: no move inside it (radiod: −26 … −15, 11 dB)
    /* ★★★ b102 CALM (Stuart 12-06, the Beast at 00:30: +4.7 +6.7 +5.1 −4.5 −2.7 +4.8 −4.8 dB in five minutes — "the entire
     *  noisefloor bouncing", and the station "fading exactly the same time as the bands"). Two loops were fighting: the RMS
     *  climb put crests on the rail, the over-range budget cut 2 dB, the debt climbed it back, the RMS jumped again.
     *  radiod (what UberSDR runs, docs/v12/RX888-GAIN-REFERENCE.md) only COUNTS over-ranges — its floor sits still. So:
     *    · the budget is EVIDENCE ONLY (overBudgetWithin, the rates, the chart) — it no longer moves the gain;
     *    · the ADC's protection stays (one window > 1e-3 over range = the rails genuinely driven): −6 dB at once;
     *    · after the first acquisition, a CLIMB is at most kClimbMaxDb and at most one per kClimbEveryS — a slow drift the
     *      audio AGC absorbs, never a 6 dB lurch. A cut for RMS (too loud) is still one jump. */
    static constexpr bool   kBudgetActs      = false;   // (the old 2 dB cut + payback — the hunting; kept off)
    /* ★★ …AND THE OVER-RANGES STILL HOLD IT DOWN, SLOWLY (Stuart 12-06 01:08 on local12 at −18: gain 24, level −16.4,
     *  60 over-ranges a minute — "at night the overload detection will knock it down and keep it down"): while the budget
     *  keeps breaking, −kSlowCutDb at most every kSlowCutEveryS; no climb for kNoClimbAfterBreachS after any breach;
     *  nothing is paid back — the gain returns only through the slow RMS climbs once the band has been quiet. */
    static constexpr double kSlowCutDb           = 1.0;
    static constexpr double kSlowCutEveryS       = 10.0;
    static constexpr double kNoClimbAfterBreachS = 60.0;
    static constexpr double kClimbMaxDb      = 3.0;
    static constexpr double kClimbEveryS     = 10.0;
    static constexpr double kActEveryS       = 1.0;     // at most one RMS move a second
    static constexpr double kBudgetWindowS   = 10.0;    // the budget's memory
    static constexpr int    kBudgetWindows   = 3;       // clipping windows in kBudgetWindowS that break the budget
    static constexpr double kBudgetFraction  = 1e-5;    // over-range samples / samples over kBudgetWindowS
    static constexpr double kBudgetCutDb     = 2.0;
    static constexpr double kBudgetHoldS     = 30.0;    // no climbing after a budget or protect cut
    static constexpr double kProtectFraction = 1e-3;    // one window this far over range = the ADC driven into the rails
    static constexpr double kProtectCutDb    = 6.0;
    static constexpr double kRecoverEveryS   = 10.0;    // paying a cut back: 1 dB this often…
    static constexpr double kRecoverQuietS   = 30.0;    // …after this long with no clipping window
    static constexpr int    kRing            = 128;     // windows remembered (≥ kBudgetWindowS of ~100 ms windows)
    /** ★ The signal bar's overload edge (local_sdr_shim meterOvlDbfs): a CHANNEL level 6 dB back from the rail. It is
     *  a display figure about the channel, not this loop's target (which is a whole-band RMS) — kept as it was. */
    static constexpr double kMeterOvlDbfs    = -6.0;

    static int clampTarget(int dbfs) { return std::max(kTargetMin, std::min(kTargetMax, dbfs)); }

    void reset(int startStep, const std::vector<int>& ladderTenthDb) {
        ladder_ = ladderTenthDb; if (ladder_.empty()) ladder_.push_back(0);
        step_ = std::max(0, std::min((int)ladder_.size() - 1, startStep));
        n_ = 0; head_ = 0; budgetFrom_ = -1e9; lastClimb_ = -1e9; lastSlowCut_ = -1e9; noClimbUntil_ = -1e9; acquired_ = false; slowCuts_ = 0; for (auto& b : secs_) b = Sec{}; lastAct_ = -1e9; lastRecover_ = -1e9; holdUntil_ = -1e9; lastClipWin_ = -1e9; overAt_ = -1e9;
        powSum_ = 0; powN_ = 0; skip_ = 0; debtDb_ = 0; lastRms_ = -200; started_ = false;
        budgetCuts_ = budgetBreaches_ = protectCuts_ = moves_ = 0;
    }
    void setTarget(int dbfs) { target_ = clampTarget(dbfs); }
    int  target() const { return target_; }
    int  step() const { return step_; }

    /** One window. Returns the rung to use (== step() when unchanged). */
    int update(double now, const AgcWindow& w) {
        if (!started_) { started_ = true; lastAct_ = now; }
        push(now, w);
        const bool clipWin = w.clips > 0;
        if (clipWin) lastClipWin_ = now;
        // ── the ADC's protection: one window driven into the rails ──
        if (w.samples > 0 && (double)w.clips > kProtectFraction * (double)w.samples) {
            overAt_ = now; ++protectCuts_;
            return cut(now, kProtectCutDb);
        }
        // ── the budget over the last kBudgetWindowS ──
        if (clipWin) {
            uint64_t cl = 0, sa = 0; int wins = 0;
            for (int i = 0; i < n_; ++i) {
                const Slot& s = ring_[(head_ - 1 - i + kRing) % kRing];
                if (now - s.t > kBudgetWindowS || s.t <= budgetFrom_) break;
                cl += s.clips; sa += s.samples; wins += s.clips > 0 ? 1 : 0;
            }
            // ★ the denominator is never less than a full memory's worth — the first seconds after a start cannot make
            //   one window look like a breach of the fraction
            const double full = (double)w.samples * (kBudgetWindowS / std::max(1e-3, windowS_));
            const double frac = (double)cl / std::max((double)sa, full);
            if (wins >= kBudgetWindows || frac > kBudgetFraction) {
                overAt_ = now; ++budgetBreaches_;
                if (kBudgetActs) { ++budgetCuts_; return cut(now, kBudgetCutDb); }
                budgetFrom_ = now;   // ★ counted once per breach; the ring stays for the rates
                noClimbUntil_ = now + kNoClimbAfterBreachS;
                if (now - lastSlowCut_ >= kSlowCutEveryS && step_ > 0) {
                    lastSlowCut_ = now; ++slowCuts_;
                    const int before = step_;
                    moveBy(now, -kSlowCutDb);
                    if (step_ == before) step_ = before - 1;
                    return step_;
                }
            }
        }
        // ── the RMS, once a second ──
        if (skip_ > 0) --skip_;
        else if (w.samples > 0 && w.rmsDbfs > -199.0) { powSum_ += std::pow(10.0, w.rmsDbfs / 10.0); ++powN_; }
        if (now - lastAct_ < kActEveryS || powN_ == 0) return step_;
        const double rms = 10.0 * std::log10(powSum_ / powN_);
        lastRms_ = rms; powSum_ = 0; powN_ = 0;
        const double err = target_ - rms;   // + = too quiet
        if (err > kHoldBandDb && now >= holdUntil_ && now >= noClimbUntil_) {
            if (!acquired_) { acquired_ = true; debtDb_ = 0; lastClimb_ = now; return moveBy(now, err); }   // the first: straight there
            if (now - lastClimb_ >= kClimbEveryS) {
                debtDb_ = 0; lastClimb_ = now;
                return moveBy(now, std::min(err, kClimbMaxDb));
            }
            lastAct_ = now;
            return step_;
        }
        if (err < -kHoldBandDb) { acquired_ = true; return moveBy(now, err); }
        acquired_ = true;
        lastAct_ = now;
        // ── paying a cut back, inside the band ──
        if (debtDb_ > 0 && now >= holdUntil_ && now - lastClipWin_ >= kRecoverQuietS && now - lastRecover_ >= kRecoverEveryS
            && err > 0.5 && now >= noClimbUntil_) {   // ★ still more than half a rung under the target
            lastRecover_ = now;
            const int before = step_;
            moveBy(now, 1.0);
            debtDb_ = std::max(0.0, debtDb_ - (ladder_[(size_t)step_] - ladder_[(size_t)before]) / 10.0);
            if (step_ == before) debtDb_ = 0;   // the top of the ladder: nothing left to pay back
        }
        return step_;
    }

    /** Manual gain: the window is only measured (the rates, "stable for", the RMS) — no move. */
    void observe(double now, const AgcWindow& w) {
        if (!started_) { started_ = true; lastAct_ = now; }
        push(now, w);
        if (w.clips > 0) lastClipWin_ = now;
        if (w.samples > 0 && w.rmsDbfs > -199.0) { powSum_ += std::pow(10.0, w.rmsDbfs / 10.0); ++powN_; }
        if (now - lastAct_ >= kActEveryS && powN_ > 0) { lastRms_ = 10.0 * std::log10(powSum_ / powN_); powSum_ = 0; powN_ = 0; lastAct_ = now; }
    }

    // ── what the owner sees ──
    double rmsDbfs() const { return lastRms_; }                 // the last second's, −200 until the first
    double debtDb() const { return debtDb_; }
    /** Over-range samples in the last second of windows. */
    double overRangePerSec(double now) const { return sumOver(now, 1.0, false) / 1.0; }
    /** Clipping windows in the last 60 s. */
    unsigned clipWindowsPerMin(double now) const {
        const int64_t s0 = (int64_t)std::floor(now);
        unsigned c = 0;
        for (const Sec& b : secs_) if (b.sec > s0 - 60 && b.sec <= s0) c += b.wins;
        return c;
    }
    /** Seconds since the last clipping window (−1: none since the loop started). */
    double stableFor(double now) const { return lastClipWin_ < -1e8 ? -1.0 : now - lastClipWin_; }
    /** ★ vibe_adc_ovl_gate.h: the budget was breached (a cut fired) within `s` seconds — what "the loop is NOT simply
     *  handling it" means now. A clip inside the budget is not overload evidence while the loop runs. */
    bool overBudgetWithin(double now, double s) const { return now - overAt_ <= s; }
    bool atLeastGain() const { return step_ == 0; }
    unsigned budgetCuts() const { return budgetCuts_; }
    unsigned budgetBreaches() const { return budgetBreaches_; }
    unsigned slowCuts() const { return slowCuts_; }
    unsigned protectCuts() const { return protectCuts_; }
    unsigned moves() const { return moves_; }

private:
    struct Slot { double t = 0; uint64_t clips = 0, samples = 0; };
    Slot ring_[kRing];
    int n_ = 0, head_ = 0;
    double budgetFrom_ = -1e9;
    struct Sec { int64_t sec = INT64_MIN; unsigned wins = 0; };
    Sec secs_[64];   // clipping windows per second, for the last minute (fixed memory)
    std::vector<int> ladder_{0};
    int step_ = 0, target_ = kTargetDefault;
    double lastAct_ = -1e9, lastRecover_ = -1e9, holdUntil_ = -1e9, lastClipWin_ = -1e9, overAt_ = -1e9, lastT_ = -1e9;
    double windowS_ = 0.1;
    double powSum_ = 0, lastRms_ = -200, debtDb_ = 0;
    int powN_ = 0, skip_ = 0;
    bool started_ = false;
    unsigned budgetCuts_ = 0, budgetBreaches_ = 0, protectCuts_ = 0, moves_ = 0;
    double lastClimb_ = -1e9, lastSlowCut_ = -1e9, noClimbUntil_ = -1e9; bool acquired_ = false; unsigned slowCuts_ = 0;

    void push(double now, const AgcWindow& w) {
        if (lastT_ > -1e8 && now > lastT_) windowS_ = 0.8 * windowS_ + 0.2 * std::min(1.0, now - lastT_);
        lastT_ = now;
        ring_[head_] = Slot{ now, w.clips, w.samples };
        head_ = (head_ + 1) % kRing; n_ = std::min(n_ + 1, kRing);
        const int64_t sec = (int64_t)std::floor(now);
        Sec& b = secs_[(size_t)(((sec % 64) + 64) % 64)];
        if (b.sec != sec) b = Sec{ sec, 0 };
        if (w.clips > 0) ++b.wins;
    }
    double sumOver(double now, double span, bool windows) const {
        double v = 0;
        for (int i = 0; i < n_; ++i) {
            const Slot& s = ring_[(head_ - 1 - i + kRing) % kRing];
            if (now - s.t >= span) break;
            v += windows ? (s.clips > 0 ? 1.0 : 0.0) : (double)s.clips;
        }
        return v;
    }
    int nearestTenths(int tenths) const {
        int best = 0;
        for (int i = 1; i < (int)ladder_.size(); ++i)
            if (std::abs(ladder_[(size_t)i] - tenths) < std::abs(ladder_[(size_t)best] - tenths)) best = i;
        return best;
    }
    int moveBy(double now, double db) {
        lastAct_ = now;
        const int to = nearestTenths(ladder_[(size_t)step_] + (int)std::lround(db * 10.0));
        if (to != step_) { step_ = to; ++moves_; skip_ = 1; powSum_ = 0; powN_ = 0; }
        return step_;
    }
    int cut(double now, double db) {
        const int before = step_;
        moveBy(now, -db);
        if (step_ == before && step_ > 0) step_ = before - 1;   // the ladder's rungs below 17 dB are 0.5 dB: always move
        debtDb_ += (ladder_[(size_t)before] - ladder_[(size_t)step_]) / 10.0;
        holdUntil_ = now + kBudgetHoldS;
        budgetFrom_ = now;   // ★ a fresh budget: the windows that broke it have been answered (the ring stays, for the rates)
        return step_;
    }
};

/** ★★ THE FRONT END'S HISTORY — the over-range chart (Stuart: "UberSDR showed a graph of the over-range rate").
 *  Per minute for the last hour, per hour for the last day: mean gain (dB), RMS (dBFS, power mean), over-range samples a
 *  second (mean), clipping windows, the highest peak. Fixed memory (60 + 24 records, ~3 KB), fed once a window from
 *  the converter. `epochS` = wall-clock seconds (the chart's time axis). Pure — tested. */
struct FrontEndHistory {
    struct Rec { int64_t t = 0; float gainDb = 0, rmsDbfs = -200, ovrPerSec = 0, peakDbfs = -200; uint32_t clipWins = 0; bool used = false; };
    static constexpr int kMin = 60, kHour = 24;
    Rec mins[kMin], hours[kHour];
    int minHead = 0, hourHead = 0;

    void add(double epochS, double gainDb, const AgcWindow& w) {
        const int64_t m = (int64_t)std::floor(epochS / 60.0);
        if (curMin_ != m) { if (curMin_ != INT64_MIN) closeMin(); curMin_ = m; mAcc_ = Acc{}; }
        mAcc_.add(gainDb, w);
    }
    std::string json() const {
        std::string j = "{\"min\":[";
        appendRing(j, mins, kMin, minHead, 60);
        j += "],\"hour\":[";
        appendRing(j, hours, kHour, hourHead, 3600);
        j += "]}";
        return j;
    }
private:
    struct Acc {
        double gain = 0, pow = 0, peak = -200, secs = 0; uint64_t clips = 0; uint32_t wins = 0; int n = 0, nPow = 0;
        void add(double g, const AgcWindow& w) {
            gain += g; ++n; peak = std::max(peak, w.peakDbfs); clips += w.clips; wins += w.clips > 0 ? 1 : 0;
            if (w.rmsDbfs > -199.0) { pow += std::pow(10.0, w.rmsDbfs / 10.0); ++nPow; }
        }
        void addRec(const Rec& r) {   // an hour from its minutes
            gain += r.gainDb; ++n; peak = std::max(peak, (double)r.peakDbfs); wins += r.clipWins;
            clips += (uint64_t)std::llround((double)r.ovrPerSec * 60.0);
            if (r.rmsDbfs > -199.0f) { pow += std::pow(10.0, r.rmsDbfs / 10.0); ++nPow; }
        }
        Rec rec(int64_t t, double spanS) const {
            Rec r; r.t = t; r.used = n > 0;
            r.gainDb = n ? (float)(gain / n) : 0.f;
            r.rmsDbfs = nPow ? (float)(10.0 * std::log10(pow / nPow)) : -200.f;
            r.ovrPerSec = (float)((double)clips / spanS); r.peakDbfs = (float)peak; r.clipWins = wins;
            return r;
        }
    };
    int64_t curMin_ = INT64_MIN, curHour_ = INT64_MIN;
    Acc mAcc_, hAcc_;
    void closeMin() {
        const Rec r = mAcc_.rec(curMin_ * 60, 60.0);
        mins[minHead] = r; minHead = (minHead + 1) % kMin;
        const int64_t h = (curMin_ * 60) / 3600;
        if (curHour_ != h) {
            if (curHour_ != INT64_MIN) { hours[hourHead] = hAcc_.rec(curHour_ * 3600, 3600.0); hourHead = (hourHead + 1) % kHour; }
            curHour_ = h; hAcc_ = Acc{};
        }
        hAcc_.addRec(r);
    }
    static void appendRing(std::string& j, const Rec* r, int n, int head, int /*spanS*/) {
        bool first = true;
        for (int i = 0; i < n; ++i) {
            const Rec& x = r[(head + i) % n];
            if (!x.used) continue;
            char b[160];
            std::snprintf(b, sizeof b, "%s[%lld,%.1f,%.1f,%.3g,%u,%.1f]", first ? "" : ",", (long long)x.t, x.gainDb,
                          x.rmsDbfs, x.ovrPerSec, x.clipWins, x.peakDbfs);
            j += b; first = false;
        }
    }
};

// ── Firmware (fetched, pinned — never shipped in our package) ──────────────────────────────────────────────────
constexpr const char* kFwVersion = "ringof v0.1.0";
constexpr const char* kFwUrl     = "https://github.com/ringof/rx888-firmware/releases/download/v0.1.0/SDDC_FX3.img";
constexpr const char* kFwSha256  = "f1c682293c5cb1714b75e8b8cfad0e6cfe86b5f83b987082d425404dc56e4a06";
constexpr size_t      kFwBytes   = 128744;
constexpr const char* kFwFile    = "SDDC_FX3-ringof-v0.1.0.img";   // the name it is cached under
constexpr const char* kFwLicence =
    "RX888 firmware: ringof/rx888-firmware v0.1.0 (https://github.com/ringof/rx888-firmware) - application code MIT "
    "(c) Oscar Steila IK1XPV 2017-20, David Goncalves 2024-26; linked with the Cypress FX3 SDK under the Cypress "
    "Software License Agreement (object code, for use with a Cypress IC). Downloaded from its release page and checked "
    "against the sha256 above; not part of the VibeServer package.";
/** ★ THE OWNER'S FOLDER: any *.img here is loaded INSTEAD of the pinned image (an SDDC build, a watchdog build…) —
 *  the newest by name if there are several. Not checked against a hash: the owner chose it. */
inline std::string ownerFirmwareDir() {
    if (const char* e = std::getenv("VIBE_RX888_FW_DIR")) if (*e) return e;
#if defined(__APPLE__)
    if (const char* h = std::getenv("HOME")) if (*h) return std::string(h) + "/Library/Application Support/VibeServer/rx888-firmware";
    return "";
#else
    return "/etc/vibeserver/rx888-firmware";
#endif
}
/** Where the pinned image is cached after its download (the service's StateDirectory on a package install). */
inline std::string firmwareCacheDir() {
    if (const char* e = std::getenv("VIBE_RX888_CACHE_DIR")) if (*e) return e;
#if defined(__APPLE__)
    if (const char* h = std::getenv("HOME")) if (*h) return std::string(h) + "/Library/Caches/VibeServer/rx888";
    return "/tmp/vibeserver-rx888";
#else
    return "/var/lib/vibeserver/rx888";
#endif
}

// ── hwinfo ──────────────────────────────────────────────────────────────────────────────────────────────────────
/** ★ THE RADIO'S OWN CARD, from the live radio (the Setup page and the app draw RX888-only controls from this and
 *  from nothing else — AGENTS.md: a control that only works on one radio appears only for it). */
struct CapsView {
    double adcRate = kRateDefault;
    bool randomiser = true, dither = false, biasHf = false;
    double ppm = 0;
    int fwMajor = -1, fwMinor = -1, hwModel = -1;
    std::string fwSource;          // "pinned" | "owner:<file>" | "resident" (already loaded when we came)
    uint64_t clips = 0, usbDrops = 0, convDrops = 0;
    double peakDbfs = -200;
    int attCode = 0, vgaCode = 0;
    bool agc = true;
    double clockOutHz = 0;
    // ★★ b101 the RMS-steered loop and its over-range budget (Agc above)
    int agcTarget = Agc::kTargetDefault;   // the owner's target, dBFS RMS
    double rmsDbfs = -200;                 // the last second's RMS
    double ovrPerSec = 0;                  // over-range samples in the last second
    unsigned clipWinPerMin = 0;            // clipping windows in the last minute
    double stableS = -1;                   // seconds since the last clipping window (−1 none yet)
    int linkSpeed = 0;                     // ★ b101 libusb's speed enum for the open radio (linkSpeedName)
    // ★★ b101 the link's rates and the owner's words (ratePlan / the step-down judge)
    std::vector<double> offeredAdc;        // empty = adcRates() (not open yet)
    bool linkLimited = false;
    std::string rateNote;                  // the reduced rate, said (usbRateNote; reducedRateNote on USB 3) — empty at a full rate
    std::string stepNote;                  // a step-down or still-dropping, said — empty when none
    bool dropping = false;                 // ★ b101 stepNote is a WARNING (losing samples, the owner's step-down off / nothing lower)
};
inline std::string fmt(const char* f, double v) { char b[64]; std::snprintf(b, sizeof b, f, v); return b; }
inline std::string capsJson(const CapsView& c) {
    std::string j = "{";
    j += "\"adcRate\":" + fmt("%.0f", c.adcRate);
    {   // ★★ b101 the rates THIS link offers (the reduced ones on USB 2), default first
        const std::vector<double> ar = c.offeredAdc.empty() ? adcRates() : c.offeredAdc;
        j += ",\"adcRates\":[";
        for (size_t i = 0; i < ar.size(); ++i) { if (i) j += ","; j += fmt("%.0f", ar[i]); }
        j += "]";
    }
    auto q = [](const std::string& in) { std::string o; for (char ch : in) { if (ch == '"' || ch == '\\') o += '\\'; if ((unsigned char)ch >= 0x20) o += ch; } return o; };
    j += ",\"linkLimited\":" + std::string(c.linkLimited ? "true" : "false");
    if (!c.rateNote.empty()) j += ",\"rateNote\":\"" + q(c.rateNote) + "\"";
    if (!c.stepNote.empty()) j += ",\"stepNote\":\"" + q(c.stepNote) + "\"";
    if (c.dropping) j += ",\"dropping\":true";
    j += ",\"wideRateNote\":\"" + std::string(wideRateNote()) + "\"";
    j += ",\"randomiser\":" + std::string(c.randomiser ? "true" : "false");
    j += ",\"dither\":" + std::string(c.dither ? "true" : "false");
    j += ",\"biasHf\":" + std::string(c.biasHf ? "true" : "false");
    j += ",\"ppm\":" + fmt("%.3f", c.ppm);
    j += ",\"clockHz\":" + fmt("%.3f", c.clockOutHz);
    j += ",\"fw\":\"" + (c.fwMajor >= 0 ? std::to_string(c.fwMajor) + "." + std::to_string(c.fwMinor) : std::string()) + "\"";
    j += ",\"fwSource\":\"" + c.fwSource + "\"";
    /* ★★ b101 THE OWNER'S FIRMWARE FOLDER ON THIS HOST — /etc/vibeserver/rx888-firmware on Linux, ~/Library/Application
     *  Support/VibeServer/rx888-firmware on a Mac — so the Setup page names the real one (it said the Linux path alone). */
    {
        std::string d; for (char ch : ownerFirmwareDir()) { if (ch == '"' || ch == '\\') d += '\\'; if ((unsigned char)ch >= 0x20) d += ch; }
        j += ",\"fwDir\":\"" + d + "\"";
    }
    j += ",\"hwModel\":" + std::to_string(c.hwModel);
    j += ",\"att\":" + fmt("%.1f", c.attCode * 0.5);
    j += ",\"vga\":" + fmt("%.1f", vgaDb(c.vgaCode));
    j += ",\"agc\":" + std::string(c.agc ? "true" : "false");
    j += ",\"clips\":" + std::to_string((unsigned long long)c.clips);
    j += ",\"peakDbfs\":" + fmt("%.1f", c.peakDbfs);
    j += ",\"agcTarget\":" + std::to_string(c.agcTarget);
    j += ",\"agcTargetMin\":" + std::to_string(Agc::kTargetMin) + ",\"agcTargetMax\":" + std::to_string(Agc::kTargetMax);
    j += ",\"agcTargetDefault\":" + std::to_string(Agc::kTargetDefault);
    j += ",\"rmsDbfs\":" + fmt("%.1f", c.rmsDbfs);
    j += ",\"ovrPerSec\":" + fmt("%.0f", c.ovrPerSec);
    j += ",\"clipWinPerMin\":" + std::to_string(c.clipWinPerMin);
    j += ",\"stableS\":" + fmt("%.0f", c.stableS);
    j += ",\"usbLink\":\"" + std::string(linkSpeedName(c.linkSpeed)) + "\"";
    j += ",\"usbDrops\":" + std::to_string((unsigned long long)c.usbDrops);
    j += ",\"convDrops\":" + std::to_string((unsigned long long)c.convDrops);
    j += "}";
    return j;
}

}  // namespace rx888
}  // namespace vibe
