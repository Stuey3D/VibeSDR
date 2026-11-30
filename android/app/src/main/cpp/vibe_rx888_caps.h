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
//   · Gain: the attenuator and the VGA as ONE ladder of steps; our own headroom loop (Agc below) drives it.
//   · Per-radio ppm correction by programming the Si5351 ourselves over the FX3's I2C passthrough.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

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
/** The ADC rates an owner may choose, default first. */
inline std::vector<double> adcRates() { return { kRateDefault, kRateWide }; }
inline bool isAdcRate(double hz) { return std::fabs(hz - kRateDefault) < 1.0 || std::fabs(hz - kRateWide) < 1.0; }
/** What the server sees after our real→complex stage: complex at fs/2, centred on fs/4, covering 0 … fs/2. */
struct Output { double rate, centreHz, lowHz, highHz; };
inline Output outputFor(double adcHz) { return { adcHz / 2.0, adcHz / 4.0, 0.0, adcHz / 2.0 }; }
/** The complex rate the server is given → the ADC rate behind it (the shim speaks complex rates). */
inline double adcForOutput(double complexHz) {
    if (std::fabs(complexHz - kRateWide / 2) < 1.0) return kRateWide;
    return kRateDefault;
}
/** ★ THE CONFIG's `rate` FOR AN RX888 IS THE COMPLEX RATE the server runs at (what hwinfo's `rates` lists and the Setup
 *  page sends back): 32 400 000 = the default ADC 64.8 MS/s, 64 800 000 = the advanced ADC 129.6 MS/s. 129 600 000 is
 *  accepted too (an owner who typed the ADC figure). Anything else — a stale rate from another radio — is the default. */
inline double adcRateFromConfig(double hz) {
    if (std::fabs(hz - kRateWide) < 1e3 || std::fabs(hz - kRateWide / 2) < 1e3) return kRateWide;
    return kRateDefault;
}
/** ★ The heat/CPU note the Setup page shows beside 129.6 MS/s — the words live here, with the decision. */
inline const char* wideRateNote() {
    return "129.6 MS/s covers 0-64.8 MHz but doubles the USB traffic (259 MB/s), the front end's CPU and the radio's "
           "heat. 64.8 MS/s (0-32.4 MHz) covers all of HF and is the recommended setting.";
}

// ── USB transfer shape (★ within usbfs_memory_mb = 16, the kernel default — never a host change) ───────────────
constexpr int kXferBytes = 512 * 1024;   // 32 × 16 KB bursts — 4.05 ms at 64.8 MS/s
/** Transfers kept in flight: 8 MB at 64.8 MS/s (64 ms of slack), 12 MB at 129.6 (48 ms). Both under 16 MB. */
inline int xfersInFlight(double adcHz) { return adcHz > 100e6 ? 24 : 16; }
/** Extra buffers for the converter's queue (not submitted, so not counted by usbfs). */
constexpr int kXferSpare = 8;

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

/** ★★★ THE HEADROOM LOOP (our VibeAGC for a direct-sampling ADC). The radio has no AGC of its own, and a 16-bit ADC
 *  that clips throws spurs across the WHOLE band — every listener's — so the loop is asymmetric on purpose:
 *    · any clipped sample in a window (≥ kClipFloor of them) → down at once, 3 dB (6 dB when it is heavy),
 *      and no climbing for kHoldAfterClip seconds;
 *    · it climbs 1 dB only after kClimbAfter seconds in which the PEAK stayed below kTargetPeakDbfs − margin,
 *      so a busy band's crest is respected — the peak is the max over the whole window, not an average;
 *    · a peak above kHighPeakDbfs without clips also steps down 1 dB (approaching the rail).
 *  Fed every ~100 ms from the converter's counters. Pure — the tests drive it with synthetic windows. */
struct Agc {
    static constexpr double kTargetPeakDbfs = -6.0;   // where the band's peaks may sit
    static constexpr double kHighPeakDbfs   = -2.0;   // closer than this to the rail: back off a step
    static constexpr double kClimbMargin    = 3.0;    // dB of headroom left after a climb
    static constexpr double kClimbAfter     = 3.0;    // s of quiet peaks before each 1 dB climb
    static constexpr double kHoldAfterClip  = 10.0;   // s with no climbing after a clip
    static constexpr double kHeavyFraction  = 1e-5;   // clipped samples / samples that counts as heavy
    static constexpr uint64_t kClipFloor    = 1;
    int step = 0, nSteps = 1;
    double quietSince = -1, lastClip = -1e9, windowPeak = -200;
    void reset(int start, int n) { step = start; nSteps = n; quietSince = -1; lastClip = -1e9; windowPeak = -200; }
    /** One window's figures. Returns the step to use (== step when unchanged). */
    int update(double now, uint64_t clips, uint64_t samples, double peakDbfs) {
        if (clips >= kClipFloor) {
            const bool heavy = samples > 0 && (double)clips / (double)samples > kHeavyFraction;
            step = std::max(0, step - (heavy ? 6 : 3));
            lastClip = now; quietSince = -1; windowPeak = -200;
            return step;
        }
        if (peakDbfs > kHighPeakDbfs) {
            step = std::max(0, step - 1);
            quietSince = -1; windowPeak = -200;
            return step;
        }
        if (now - lastClip < kHoldAfterClip) { quietSince = -1; windowPeak = -200; return step; }
        windowPeak = std::max(windowPeak, peakDbfs);
        if (quietSince < 0) quietSince = now;
        if (now - quietSince >= kClimbAfter) {
            // 1 dB up keeps the peak at least kClimbMargin under the target
            if (windowPeak + 1.0 <= kTargetPeakDbfs - kClimbMargin && step + 1 < nSteps) step++;
            quietSince = now; windowPeak = -200;
        }
        return step;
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
};
inline std::string fmt(const char* f, double v) { char b[64]; std::snprintf(b, sizeof b, f, v); return b; }
inline std::string capsJson(const CapsView& c) {
    std::string j = "{";
    j += "\"adcRate\":" + fmt("%.0f", c.adcRate);
    j += ",\"adcRates\":[" + fmt("%.0f", kRateDefault) + "," + fmt("%.0f", kRateWide) + "]";
    j += ",\"wideRateNote\":\"" + std::string(wideRateNote()) + "\"";
    j += ",\"randomiser\":" + std::string(c.randomiser ? "true" : "false");
    j += ",\"dither\":" + std::string(c.dither ? "true" : "false");
    j += ",\"biasHf\":" + std::string(c.biasHf ? "true" : "false");
    j += ",\"ppm\":" + fmt("%.3f", c.ppm);
    j += ",\"clockHz\":" + fmt("%.3f", c.clockOutHz);
    j += ",\"fw\":\"" + (c.fwMajor >= 0 ? std::to_string(c.fwMajor) + "." + std::to_string(c.fwMinor) : std::string()) + "\"";
    j += ",\"fwSource\":\"" + c.fwSource + "\"";
    j += ",\"hwModel\":" + std::to_string(c.hwModel);
    j += ",\"att\":" + fmt("%.1f", c.attCode * 0.5);
    j += ",\"vga\":" + fmt("%.1f", vgaDb(c.vgaCode));
    j += ",\"agc\":" + std::string(c.agc ? "true" : "false");
    j += ",\"clips\":" + std::to_string((unsigned long long)c.clips);
    j += ",\"peakDbfs\":" + fmt("%.1f", c.peakDbfs);
    j += ",\"usbDrops\":" + std::to_string((unsigned long long)c.usbDrops);
    j += ",\"convDrops\":" + std::to_string((unsigned long long)c.convDrops);
    j += "}";
    return j;
}

}  // namespace rx888
}  // namespace vibe
