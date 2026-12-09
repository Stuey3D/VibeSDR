// voicenr_wasm.cpp — ★★★ b101 the web client's NR + auto notch on a SHARED TUNER, as WebAssembly (web/client/src/clientNr.ts).
//
// The SAME VoiceNR (vibedsp/voice_clean.cpp) and AutoNotch (decoders/auto_notch.cpp) the server, the iOS app and the
// Android app run — compiled, not rewritten. One engine per audio stream; the Worker drives it once per decoded Opus
// frame with the values that frame carried (vibe_nr_side.h), the way the server's FxStream does per block.
// Built by scripts/build-voicenr-wasm.sh, twice: wasm simd128 (auto-vectorised -msimd128) and scalar — the page picks
// the SIMD one where WebAssembly.validate says the browser has it. The output is committed as
// web/client/src/generated/voicenrWasm.ts (base64), so build-web needs no WebAssembly toolchain.
#include "vibedsp/voice_clean.h"
#include "decoders/auto_notch.h"
#include "vibedsp/mains_notch.h"
#include "vibedsp/side_nr.h"
#include <cmath>
#include <cstdlib>
#include <vector>
#include <algorithm>

// ★ No stdio in the module: libc++'s verbose abort and libc++abi's operator new would pull in printf, stderr and four WASI
//   imports (~20 KB) for messages nobody can read. A broken invariant traps instead (the Worker reports the fault), and
//   allocation is plain malloc — only vnr_create / vnr_buffer allocate.
namespace std { inline namespace __2 {
[[noreturn]] void __libcpp_verbose_abort(const char*, ...) noexcept { __builtin_trap(); }
} }
void* operator new(size_t n) { void* p = std::malloc(n ? n : 1); if (!p) __builtin_trap(); return p; }
void* operator new[](size_t n) { return operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
void operator delete[](void* p, size_t) noexcept { std::free(p); }

namespace {
struct Engine {
    vibedsp::VoiceNR nr;
    vibe::AutoNotch notch;
    vibedsp::MainsNotch mains;   // ★★★ b103 ELECTRIC NOTCH in the browser (a TEF: the server sends plain audio)
    vibedsp::SideNR side;        // ★★★ 12-09 FM STEREO: the side-only NR (vibedsp/side_nr.h) in place of the linked NR
    float centreLv = 0.0f;       // ★ G: the centre NR's Adaptive level (0…1)
    float sideLv = 0.0f;         // its level in use (0…1), Adaptive-driven like VoiceNR's strength
    std::vector<float> mid, dl; size_t dp = 0;     // ★ G: the RAW mid for VoiceNR; dl = the delay that lines the two up
    int mainsHz = 0, mainsWide = -1;
    float* buf = nullptr;
    int cap = 0;
    float strength = -1.0f;
    explicit Engine(int sr) : nr(sr), side(sr) { mains.configure(sr); }
};
}

extern "C" {
__attribute__((export_name("vnr_create"))) Engine* vnr_create(int sampleRate) { return new Engine(sampleRate); }
__attribute__((export_name("vnr_destroy"))) void vnr_destroy(Engine* e) { if (e) { std::free(e->buf); delete e; } }
/** The engine's sample buffer, at least n floats — the Worker writes the decoded mono into it, calls vnr_process, reads it back. */
__attribute__((export_name("vnr_buffer"))) float* vnr_buffer(Engine* e, int n) {
    if (!e || n <= 0) return nullptr;
    if (n > e->cap) { std::free(e->buf); e->buf = (float*)std::malloc(sizeof(float) * (size_t)n); e->cap = e->buf ? n : 0; }
    return e->buf;
}
/** This frame's settings and values (NaN = unknown for the carrier and the SNR). */
__attribute__((export_name("vnr_set"))) void vnr_set(Engine* e, float strength, int autoOn, float gainDb, float carrierDb,
                                                     float snrDb, int broadcast) {
    if (!e) return;
    if (strength != e->strength) { e->nr.setStrength(strength); e->strength = strength; }
    e->nr.setAuto(autoOn != 0);
    e->nr.setInputGainDb(gainDb);
    e->nr.setCarrierDb(carrierDb);
    e->nr.setChannelSnrDb(snrDb);
    e->nr.setBroadcastHint(broadcast != 0);
}
/** In place on the first n samples of the buffer: the notch first (it removes steady carriers NR would learn as the noise
 *  floor), then NR — the server's order. */
__attribute__((export_name("vnr_process"))) void vnr_process(Engine* e, int n, int doNr, int doNotch) {
    if (!e || !e->buf || n <= 0 || n > e->cap) return;
    if (doNotch) e->notch.process(e->buf, n);
    if (doNr) e->nr.process(e->buf, n);
}
/** ★★★ b103 TWO EARS, LINKED (Stuart 12-07: "move the NR to the browser for all modes including FM"): the server's own
 *  stereo NR (VoiceNR::processLinked — one gain per bin from the two ears' mean power, the same on both, so the image is
 *  kept) on a frame whose kStereoOk flag says it may run here. The buffer holds L (n floats) then R (n floats) — ask
 *  vnr_buffer for 2n. No notch: the LMS hunter is mono, and the server never ran it on two ears either. */
__attribute__((export_name("vnr_process_linked"))) void vnr_process_linked(Engine* e, int n) {
    if (!e || !e->buf || n <= 0 || 2 * n > e->cap) return;
    e->nr.processLinked(e->buf, e->buf + n, n);
}
/** ★★★ b103 ELECTRIC NOTCH (vibedsp/mains_notch.h — the server's own, first of all as there): in place on the buffer —
 *  mono (n floats) or two ears (L then R, n each). hz 50 / 60, wide = the AM family's band-stop. A grid or width change
 *  resets (the class does that itself); off → vnr_reset(…) is not needed: a later on starts from the evidence. */
__attribute__((export_name("vnr_mains"))) void vnr_mains(Engine* e, int n, int stereo, int hz, int wide) {
    if (!e || !e->buf || n <= 0 || (stereo ? 2 * n : n) > e->cap) return;
    if (hz != e->mainsHz) { e->mains.setGridHz(hz); e->mainsHz = hz; }
    if (wide != e->mainsWide) { e->mains.setWide(wide != 0); e->mainsWide = wide; }
    e->mains.process(e->buf, stereo ? e->buf + n : nullptr, n);
}
__attribute__((export_name("vnr_live"))) float vnr_live(Engine* e) { return e ? e->nr.strengthInUse() : -1.0f; }
/** ★★★ 12-09 FM STEREO SIDE NR on two ears (L then R, n each — ask vnr_buffer for 2n), in place, in place of
 *  vnr_process_linked (Stuart 12-09 on the Radio 2 ladder: the linked NR gave "the Bikini bottom sound and more noise";
 *  this one "90 % of the way there without neural DSP"). The slider's strength (0…1.25, NR100 = 1.25) is the CEILING; with
 *  Adaptive on, VoiceNR's own curve on the frame's SNR (VoiceNR::autoFactor) sets how much of it is used — up fast
 *  (0.25 s), down slow (4 s), as VoiceNR glides. Returns the level in use as a STRENGTH (×1.25), for the NRnn badge. */
static constexpr float kGNudgeDb = 5.5f, kCentreAutoMax = 0.5f, kCentreOffDb = 18.0f, kCentreFullDb = 8.0f, kSlideDbPer25 = 4.0f, kGFadeDb = 34.0f, kGZeroDb = 38.0f;
__attribute__((export_name("vnr_side"))) float vnr_side(Engine* e, int n, float strength, int autoOn, float snrDb) {
    if (!e || !e->buf || n <= 0 || 2 * n > e->cap) return -1.0f;
    const float user = std::max(0.0f, std::min(1.0f, strength / 1.25f));
    // ★★ G's ADAPTIVE NUDGE (Stuart 12-09): 97.2 Smooth at 27 dBf / USN 5 % was "extremely subtle"; by ear fixed NR50 is "an
    //    ideal setting for In2Beats and Smooth" ("In2Beats sounds good at 50 % still"). G judges the station 5.5 dB noisier
    //    than the frame says — both engines. Slider 75: Smooth 97.2 (27 dBf, USN 5 %) → NR50, In2Beats (23 dBf, USN ~10 %) → stereo ~NR68 / centre 50, Corby stays at the
    //    ceiling (75). Mono / AM frames (vnr_process) keep the plain figure.
    const float rawSnr = snrDb;   // ★ 12-09 the big-signal cutoff (below) reads the figure as received — no nudge, no slide
    snrDb -= kGNudgeDb;
    // ★★ THE SLIDER MOVES THE CURVE, not only its ceiling (Stuart 12-09: "these recordings assume I am NR75 Adaptive; if
    //    someone went NR100 Adaptive the NR intensity should ramp up EARLIER"). Tuned by ear at 75; every 25 points above
    //    it reads the station 4 dB noisier (both engines), every 25 below, 4 dB cleaner. 75 = exactly the tuning above.
    snrDb -= kSlideDbPer25 * (user - 0.75f) / 0.25f;
    /* ★★ 12-09 A BIG SIGNAL GETS NONE (Stuart: Heart 96.6 at SNR 46 on the Pi's V4 — "not backing off enough, still NR15"):
     *    Adaptive's floor (kAutoFloor, 20 % of the slider at ≥ kAutoHiDb) is "a little hiss shaping stays" — on FM stereo there
     *    is no hiss left to shape up there. G fades that floor to NOTHING from kGFadeDb to kGZeroDb, on the RAW figure (no
     *    nudge, no slide — a cutoff that moved with the slider did: the first try left Heart at NR11, meter 44, Stuart 23:04).
     *    Smooth / In2Beats / Corby sit far below it — unchanged. AM / SSB (vnr_process) keep their floor. */
    float af = vibedsp::VoiceNR::autoFactor(snrDb);
    af *= std::max(0.0f, std::min(1.0f, (kGZeroDb - rawSnr) / (kGZeroDb - kGFadeDb)));
    const float target = autoOn ? user * af : user;
    const float dt = (float)n / 48000.0f;
    const float a = target > e->sideLv ? 1.0f - std::exp(-dt / 0.25f) : 1.0f - std::exp(-dt / 4.0f);
    e->sideLv = std::min(user, e->sideLv + a * (target - e->sideLv));
    if (std::fabs(target - e->sideLv) < 0.005f) e->sideLv = target;
    // ★★★ THE TOP COLLAPSES TO MONO (Stuart 12-09, after hearing both: "collapsing to mono at higher depths is a good idea as
    //     it keeps the DJ crisp") — F's own 0.85 → 1 fade: NR100 = mono + the full voice NR on the centre. (Briefly capped at
    //     0.85, "stereo kept", the same afternoon; reverted on his second listen.)
    // ★ G: the MID goes to VoiceNR straight from the input, never through SideNR (which leaves the mid alone anyway): SideNR's
    //   latency is 2047 samples of silence at start, and silence pins VoiceNR's noise floor at zero — measured 12-09, it
    //   cleaned NOTHING for ~4 s, ~3 dB short at 8 s (Stuart's 4.9 s 107.6 ident: "no change at all").
    if ((int)e->mid.size() < n) e->mid.resize(n);
    float* M = e->mid.data();
    for (int i = 0; i < n; i++) M[i] = 0.5f * (e->buf[i] + e->buf[n + i]);
    // ★★★ THE CENTRE'S MUSICAL LIMIT (Stuart 12-09: "50 % was the limit at which our old NR preserved musicality, after 50 %
    //     it started to introduce noise" — "not noise, underwater sounds"): the centre NR runs at G's own level (Adaptive-smoothed, nudged above), and under
    //     Adaptive it never passes NR50 — the stereo cleanup may climb to the slider (Corby: 75), the centre stops at 50.
    //     Adaptive OFF = the slider, all the way: NR100 is still the full voice isolation. vnr_set re-arms the next frame.
    e->nr.setAuto(false);
    //     ★★ Then (Stuart, Smooth 97.2 17:10: centre 40 / 30 / 20 all left "shrill highs"; "NO centre NR is more natural";
    //        In2Beats: "a TINY amount of centre just to clean the mono crunch up"): under Adaptive the centre follows the
    //        station's (nudged) SNR, not G's level — In2Beats and Corby both sit near the top of G's level, their SNRs do not.
    //        Off at ≥ 18 dB (Smooth ~20), rising to the cap by 8 dB (Corby ~5, a weak mono station); In2Beats (~14) → ~NR18 ("slightly higher centre on In2Beats", from 16 dB / NR10).
    //        Never above G's own level (the slider); smoothed like it (up 0.25 s, down 4 s), so it never jumps.
    {
        const float want = std::min(e->sideLv, kCentreAutoMax * std::max(0.0f, std::min(1.0f, (kCentreOffDb - snrDb) / (kCentreOffDb - kCentreFullDb))));
        const float ac = want > e->centreLv ? 1.0f - std::exp(-dt / 0.25f) : 1.0f - std::exp(-dt / 4.0f);
        e->centreLv += ac * (want - e->centreLv);
    }
    const float centreAuto = e->centreLv;
    e->nr.setStrength((autoOn ? centreAuto : e->sideLv) * 1.25f);
    // ★★★ 12-09 (Stuart: NR00 on AM after FM until Adaptive was toggled) the centre's strength is set HERE, past vnr_set's cache:
    //     mark it stale, or leaving G (FM → AM) keeps the centre's level (0 on a clean station) as the AM NR's ceiling
    e->strength = NAN;
    e->nr.process(M, n);
    e->side.setLevel(e->sideLv);
    e->side.process(e->buf, e->buf + n, n);
    /* ★★★ G — TWO ENGINES, ONE SLIDER (Stuart's design 12-09): "run our existing music tuned NR at the same time as the
     *  stereo cleanup … keep the voice isolation when adaptive is overridden, but keep musicality when adaptive is on and it's
     *  running at a lower level" — and "it may take that final crunch out of the centre and mono". F (above) cleans the SIDE;
     *  our VoiceNR now cleans the MID ONLY — never linked: linked, it judged the side's hiss too, and that was the warble.
     *  VoiceNR runs on the frame's own settings (vnr_set: the slider as its ceiling, Adaptive on the frame's SNR, the
     *  broadcast hint), so at NR100 + Adaptive off it is the full voice NR on a mono result (F at 1.0) — the DJ and idents
     *  isolated as before. Measured offline (12-09): 88.3's mid hiss +1.4 dB → −0.7 / −1.3; Stuart: "88.3 is now at 88.9 as
     *  received". The side waits VoiceNR's latency, so the two stay aligned. */
    {
        // The mid out of VoiceNR is late by its latency, the side out of SideNR by SideNR's: delay whichever is earlier.
        const int dM = e->side.latency() - e->nr.latency();           // > 0: the mid waits (48 kHz: 2047 − 1024)
        const int d = dM >= 0 ? dM : -dM;
        if ((int)e->dl.size() != d + e->cap) { e->dl.assign(d + e->cap, 0.0f); e->dp = 0; }
        const size_t D = e->dl.size();
        float* L = e->buf; float* R = e->buf + n;
        for (int i = 0; i < n; i++) {
            const float s = 0.5f * (L[i] - R[i]);
            const float x = dM >= 0 ? M[i] : s;                          // what waits
            e->dl[(e->dp + d) % D] = x; const float y = e->dl[e->dp % D]; e->dp++;
            const float mid = dM >= 0 ? y : M[i], side = dM >= 0 ? s : y;
            L[i] = mid + side; R[i] = mid - side;
        }
    }
    return e->sideLv * 1.25f;
}
__attribute__((export_name("vnr_reset"))) void vnr_reset(Engine* e, int nr, int notch) {
    if (!e) return;
    if (nr) e->nr.reset();
    if (notch) e->notch.reset();
}
}
