// vibe_handheld_fmg.h — ★★★ G ON THE R36S HANDHELD (Stuart 12-12: "the r36s should get the new SDR based FM NR").
//
// The web runs G (vibedsp/fm_g_nr.h = web/wasm/voicenr_wasm.cpp vnr_side) on every two-ear broadcast-FM frame an SDR
// sends, in the listener's browser (clientNr.ts / audio.ts). The handheld has no browser in the audio path: its engine
// plays the session's PCM on the R36S's own codec (the speaker socket, vibe_local_speaker.h), in the same process that
// demodulates it. So G runs THERE — in the engine's one-listener audio path, on the block about to be played — with
// exactly the page's per-frame inputs:
//   vnr_set(strength, auto, the AGC gain, the carrier, sig.snr AS RECEIVED, broadcast = 1 (WFM))
//   vnr_side(strength, auto, gSnr = clamp(3.1 + 1.6·sig.snr, 0, 60))     — an SDR's figure (no kClientFx)
// where sig.snr is the server's WFM two-gap MPX SNR (RxPipeline::chanSnrDb, the meter's figure).
// ★ Mono WFM follows the web too: plain VoiceNR (vnr_process) with the broadcast hint ON and the raw sig.snr — the shim's
//   mono branch, with the hint set for WFM on the handheld (see onAudio).
// ★ NR in exactly ONE place: the speaker socket never asks for the per-frame values (nrside), so no client runs a second
//   NR on these frames; and the old FM 'NR' (wsp: high-blend + high-cut) is held off on the handheld.
// Header-only and free of the shim, so the rule is tested on its own (vibeserver/test-handheld-fmg.cpp).
#pragma once

#include "vibedsp/fm_g_nr.h"

#include <algorithm>
#include <cmath>

namespace vibehh {

/** ★ The web's SDR figure on G's scale (clientNr.ts: Math.min(60, Math.max(0, 3.1 + 1.6 * snr))) — and its NaN, as JS's
 *  Math.min / Math.max pass it through (an unknown SNR = the whole slider, as on the web). */
inline float gSnrFromSdr(float sigSnrDb) {
    if (!std::isfinite(sigSnrDb)) return NAN;
    return std::min(60.0f, std::max(0.0f, 3.1f + 1.6f * sigSnrDb));
}

/** ★ Does this block go through G? Two ears of broadcast FM (not the AM family's stereo / Binaural AM, which keep the
 *  LINKED NR), not folded to mono for the listener. */
inline bool runsG(int ch, bool wfm, bool amSync, bool forceMono) { return ch == 2 && wfm && !amSync && !forceMono; }

/** ★ One block of the handheld's WFM stereo through G, in place on L / R (n each), exactly as the page does it per frame
 *  (vnr_set, then vnr_side). Returns G's level in use as a strength (the badge's NRnn ×1.25 scale). */
inline float processWfmStereo(vibedsp::FmGNr& g, float* L, float* R, int n, float strength, bool autoOn,
                              float gainDb, float carrierDb, float sigSnrDb) {
    g.set(strength, autoOn, gainDb, carrierDb, sigSnrDb, /*broadcast=*/true);
    return g.process(L, R, n, strength, autoOn, gSnrFromSdr(sigSnrDb));
}

}  // namespace vibehh
