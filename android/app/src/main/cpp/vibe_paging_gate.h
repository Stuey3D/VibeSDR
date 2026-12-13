// vibe_paging_gate.h — WHERE PAGING MAY RUN, as one pure rule. V12 2026-11-16; ★★★ b104 2026-12-13 SERVERS TOO, FOR THEIR
// OWNER (Stuart 12-13, reversing the 11-16 local-hardware-only rule: "POCSAG/FLEX paging comes to VibeServers"). The shim
// asks it three times: may this engine run paging at all (pagingGateEngine), may THIS listener see the PAGE key
// (pagingGateOffer — hwinfo `paging`, per socket), and may THIS decoder socket start it (pagingGateAttach).
// test-paging-gate.cpp walks every combination.
//
// ★★★ THE WAYS IN, NOTHING ELSE:
//   1. THE USER'S OWN DEVICE (as before): the Android app on the phone's own USB radio, or the R36S handheld's radio
//      process — the engine not serving (bound to 127.0.0.1: no LAN, tunnel or proxy client can exist), a radio plugged
//      into this device, and a loopback decoder socket. The Setup choice below does not apply: it is not a server;
//   2. ★ A SERVER (Linux, Mac, VibeServer Lite) whose radio gives us IQ, by the owner's ONE choice on the Setup page —
//      "Paging decoder: Off / Admin only / Everybody" (local_sdr_shim.cpp vsPagingRunGroup; default Off, the legal warning
//      and a confirm on Everybody). No middle ground (Stuart 12-13): whoever may run it sees everything, text included.
//        · Off — nobody, the owner included (Setup is where it is switched on);
//        · Admin only — a socket SIGNED IN AS ADMIN with an admin password set (a server with none has nobody who proved
//          anything; a Simple server's LAN listener is the owner). Checked from the socket's own session, never the
//          client's say-so. NOBODY ELSE SEES A TRACE (Stuart 12-13: "don't dangle the carrot in front of users then pull
//          the rug"): no key, no greyed key, no hint, nothing in vibeserver.json, not a frame of the decoder on a shared
//          dial (DecoderHost Env::pagingReach);
//        · Everybody — every listener gets the key, may run it, and sees what it decodes.
// ★★ ALWAYS: never on VFO B (one receiver, the dial the person is looking at); never to the gallery, the directory, PSK
//    Reporter or a disk log; every stream the paging listener hears is silent while it runs, and raw IQ out is refused.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace vibe {

/** May this engine run paging at all? Built in, and a radio whose IQ we demodulate (not an Icom / TEF / audio radio). */
inline bool pagingGateEngine(bool built, bool iqRadio) { return built && iqRadio; }

/** The OWN-DEVICE way in: this device's own app or handheld, not serving, a radio plugged into it (not rtl_tcp /
 *  SpyServer — somebody else's receiver). `loopbackPeer` = the asking socket is 127.0.0.1 / ::1. */
inline bool pagingGateLocal(bool ownDevice, bool serving, bool usbRadio, bool loopbackPeer) {
    return ownDevice && !serving && usbRadio && loopbackPeer;
}

/** The OWNER way in: an admin password is set AND this socket's session proved it. */
inline bool pagingGateOwner(bool adminPasswordSet, bool adminSocket) { return adminPasswordSet && adminSocket; }

/** The SERVER way in, by the owner's choice `reach` (0 Off, 1 Admin only, 2 Everybody) and whether this socket is the
 *  owner (pagingGateOwner). */
inline bool pagingGateServer(int reach, bool owner) { return reach >= 2 || (reach == 1 && owner); }

/** Is the PAGE key drawn for this listener? (hwinfo / vibeserver.json `paging` + `pagingModes` — absent otherwise.) */
inline bool pagingGateOffer(bool engineOk, bool local, bool owner) { return engineOk && (local || owner); }

/** May this decoder socket start paging? The key's rule, AND never on VFO B. */
inline bool pagingGateAttach(bool engineOk, bool local, bool owner, bool vfoB) {
    return pagingGateOffer(engineOk, local, owner) && !vfoB;
}

/** The refusal's words. ★ To a listener who is not the owner: nothing that names paging — a hand-rolled client asking for
 *  it learns no more than a typo would (the same "not available" every unknown decoder gets). */
inline const char* pagingRefusalText(bool vfoB) {
    return vfoB ? "This decoder runs on VFO A only." : "This decoder is not available on this server.";
}

/** ★★★ THE SPEAKER WHILE PAGING RUNS (the R36S engine's speaker, local_sdr_shim.cpp sendWs): silence while any paging
 *  receiver runs in this process, the person's own level otherwise — which is never changed, so it comes back as it was
 *  whenever paging stops. */
inline float pagingSpeakerLevel(float level, int pagingRunning) { return pagingRunning > 0 ? 0.0f : level; }

/* ★★★ EVERY RECORDING IS SILENT WHILE PAGING RUNS (Stuart, 2026-11-16: "Recording should be silent for pager that way
 *     nobody can record and decode again later"). Not the speaker alone: while a paging receiver runs in this process,
 *     NO audio leaves the engine — every stream it sends (the shared one, a listener's own, a VFO A/B mix, a VFO's own
 *     recording stream, format 5) carries silence. So whatever records it records silence: the Android app's recorder
 *     and its record buffer, a VFO's own track, the R36S's REC tap and record buffer, the web page's recorder on the
 *     handheld. It is decided HERE, at the source, so no client has to remember the rule — and no client can skip it.
 *     It is lifted the moment the receiver stops (the counter drops), so normal audio comes back by itself.
 *   ★ Raw IQ out (an rtl_tcp stream another app could record) is REFUSED while paging runs, and a stream already on is
 *     closed when PAGE starts (local_sdr_shim.cpp iqOffForPaging); not a sample of IQ is queued while the counter is up. */
/** Does a running paging receiver silence what leaves the engine? (One relaxed atomic read by the caller.) */
inline bool pagingSilencesOutput(int pagingRunning) { return pagingRunning > 0; }
/** The block as it may leave the engine: `pcm` itself, or `n` zeros (in `zeros`) while paging runs. */
inline const int16_t* pagingAudioOut(const int16_t* pcm, size_t n, int pagingRunning, std::vector<int16_t>& zeros) {
    if (!pagingSilencesOutput(pagingRunning)) return pcm;
    zeros.assign(n, 0);
    return zeros.data();
}
inline const float* pagingAudioOut(const float* pcm, size_t n, int pagingRunning, std::vector<float>& zeros) {
    if (!pagingSilencesOutput(pagingRunning)) return pcm;
    zeros.assign(n, 0.0f);
    return zeros.data();
}
/** ★★★ b104 WHOSE AUDIO (Stuart 12-13): on a radio with one pipeline (a shared dial, or one listener) every stream is the
 *  paging listener's own dial, so all of it is silent, as before. On a PER-LISTENER radio (range-locked, each listener their
 *  own channel) only the streams of the listener who runs PAGE are silent — the others are listening to something else.
 *  `running` = DecoderHost::pagingRunning(); `mine` = this stream's listener runs paging. One relaxed load when 0. */
inline bool pagingSilencesFor(int running, bool perListener, bool mine) {
    return running > 0 && (!perListener || mine);
}
template <class T> inline const T* pagingAudioOutFor(const T* pcm, size_t n, bool silence, std::vector<T>& zeros) {
    if (!silence) return pcm;
    zeros.assign(n, T(0));
    return zeros.data();
}
/** May raw IQ out start (or keep sending)? Never while a paging receiver runs. */
inline bool pagingAllowsIqOut(int pagingRunning) { return pagingRunning <= 0; }
/** ★★★ b104 the same refusal for a listener PAGE is NOT offered to — it does not name paging (no trace, Stuart 12-13). */
inline const char* pagingIqOutRefusalPlain() { return "Raw IQ out is not available on this receiver right now."; }
/** The words a refused (or closed) raw IQ stream gets — for a listener PAGE is offered to. */
inline const char* pagingIqOutRefusal() {
    return "Raw IQ out is off while PAGE runs \xe2\x80\x94 nothing from the radio leaves this device to be recorded. "
           "It can be switched on again when PAGE stops.";
}

}  // namespace vibe
