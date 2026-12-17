import { useEffect, useRef, useState } from 'react';
import { NativeEventEmitter, NativeModules, Platform } from 'react-native';
import { setClientNrState } from '../services/clientNrMode';
import { meterExternal } from '../services/nativeMeter';
import { decodeVibeAdpcmFrame } from '../services/imaAdpcm';
import { noteAudioEvent } from '../services/audioPathLog';
import { guard, noteFault } from '../services/faultLog';
import { shouldForwardTune, type ServerDial } from '../services/audioTuneForward';
import { listenerIdNow, loadListenerId } from '../services/listenerId';
import { auxClose, auxIsOpenFor, auxOpen, auxSend, claimNative, dualHolds, linkFor, nativeOwnedBy, noteLink,
         releaseNative, sameLink, setAuxOnBytes, auxRefreshUrl } from '../services/dualServer';

// VibeSDR V4 — local-hardware / RTL-TCP audio.
//
// The on-device local-SDR shim serves demodulated PCM on its /ws/audio endpoint.
//  - Android: consumed NATIVELY by the foreground service (startLocalAudio) so
//    audio + the media card survive backgrounding (the service keeps the in-process
//    shim alive). Tune changes ride the same WS via sendLocalTune.
//  - iOS: no native local-audio pump (and no foreground service), so we read
//    /ws/audio here in JS and push the PCM through the SAME external-PCM engine
//    OWRX/Kiwi use (startExternalAudio / pushExternalPcm). Tune changes are sent
//    on the WS directly.

const Vibe = NativeModules.VibePowerModule as {
  startLocalAudio?:   (host: string, port: number, initialTune: string, authSuffix: string,
                       wsBase: string) => void;
  pushExternalOpus?:  (b64: string, sampleRate: number, channels: number) => void;
  sendLocalTune?:     (json: string) => void;
  /** ★ beta73: replace the pump's remembered hello WITHOUT sending it — the server's own dial (see the effect below). */
  noteLocalTune?:     (json: string) => void;
  stopLocalAudio?:    () => void;
  /** A renewed admin credential for the pump's NEXT handshake; the open socket is left alone. */
  refreshLocalAudioAuth?: (authSuffix: string) => void;
  /** Is the pump's socket still delivering? Reopens it if not (VibePowerModule.swift / VibeStreamService.kt). */
  reviveLocalAudio?:  () => void;
  startExternalAudio?: (rate: number, pauseMode?: string) => void;
  pushExternalPcm?:   (b64: string, rate: number, channels?: number) => void;
  stopExternalAudio?: () => void;
  setInstanceName?:   (name: string) => void;
} | undefined;

// ★★★ BOTH PLATFORMS NOW. iOS used to read /ws/audio in JAVASCRIPT and base64 every packet across
// the bridge — ~50 crossings a second at Opus rates, and roughly 23x the bytes with uncompressed
// audio. Android never did: its service opens the socket in Kotlin. iOS now has the same pump
// (VibePowerModule.startLocalAudio), so on neither platform does an audio byte touch the JS thread.
// ★ Stuart, on why: "every time we have any real issues it always seems to be JS being starved…
//   gotta think of our users on ancient low end devices."
// ★★ The JS reader below is KEPT, and is not dead code: `startLocalAudio` is optional-chained, so
//   an older native side (or a future platform) still falls back to it rather than going silent.
const USE_NATIVE_PUMP = Platform.OS === 'android' || Platform.OS === 'ios';

const B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
/** ★★ A 4096-entry table of the 64x64 TWO-character pairs, built once. Encoding then handles
 *  12 bits per lookup instead of 6, which halves the indexing and the concatenations. */
const B64_PAIRS: string[] = (() => {
  const t = new Array<string>(4096);
  for (let i = 0; i < 64; i++) for (let j = 0; j < 64; j++) t[(i << 6) | j] = B64[i] + B64[j];
  return t;
})();
/**
 * ★★★ THIS IS ON THE AUDIO HOT PATH, AND UNCOMPRESSED AUDIO MADE IT ~23x BUSIER.
 * iOS reads /ws/audio in JS and hands each packet to native as base64 (Android never comes
 * through here — its native pump reads the socket in Kotlin). With Opus that is ~8 KB/s and the
 * cost is irrelevant; with raw PCM it is ~187 KB/s, so the encoder went from a rounding error to
 * a per-packet cost on the same JS thread everything else contends for.
 * ★ Two changes, both about the ALLOCATION rather than the arithmetic:
 *   • a 12-bit pair table, so each step emits two characters from one lookup;
 *   • chunked into an array joined at the end, so a long packet never builds one ever-growing
 *     string — the failure mode that turns an O(n) encode into something much worse.
 * ★★ The real fix is a NATIVE iOS audio pump, as Android has, so the bytes never reach JS at all.
 * That is a bigger piece of work and it cannot be compile-checked on this Mac; this is the safe
 * part of it. Measure before assuming this is enough for raw PCM.
 */
function bytesToBase64(b: Uint8Array): string {
  const n = b.length;
  const parts: string[] = [];
  const CHUNK = 3 * 2048;                 // a multiple of 3, so padding only ever occurs at the end
  for (let off = 0; off < n; off += CHUNK) {
    const end = Math.min(off + CHUNK, n);
    let out = '';
    let i = off;
    for (; i + 2 < end; i += 3) {
      const v = (b[i] << 16) | (b[i + 1] << 8) | b[i + 2];
      out += B64_PAIRS[v >> 12] + B64_PAIRS[v & 4095];
    }
    // Tail: 1 or 2 bytes left over — only ever at the very end of the packet.
    if (i < end) {
      const rem = end - i;
      const v = (b[i] << 16) | ((rem > 1 ? b[i + 1] : 0) << 8);
      out += B64_PAIRS[v >> 12] + (rem > 1 ? B64[(v >> 6) & 63] + '=' : '==');
    }
    parts.push(out);
  }
  return parts.join('');
}

/** ★★ ASK THE NATIVE PUMP WHETHER ITS SOCKET IS STILL DELIVERING, and let it reopen a dead one.
 *  Called when the app returns to the foreground: a suspension is exactly when the server drops the
 *  socket, and a half-open flow never says so. Both platforms: iOS VibePowerModule.swift, Android
 *  VibeStreamService.reviveLocalAudio (optional, so an older native build is a quiet no-op). */
export function reviveLocalAudio(): void {
  try { Vibe?.reviveLocalAudio?.(); } catch { /* an older native build — nothing to ask */ }
}

export interface LocalAudioPlayerProps {
  port:          number | null;
  frequency:     number;
  mode:          string;
  bandwidthLow:  number;
  bandwidthHigh: number;
  instanceName?: string;
  // VibeServer (remote shim): a LAN host + PIN auth query suffix. Defaults keep
  // the local-hardware path on loopback with no auth.
  host?:         string;
  authSuffix?:   string;
  /** ★★★ THE FULL ws BASE, when host+port cannot say enough. A multi-radio VibeServer puts every
   *  radio behind `/r/<id>/…` and a public one is served over https (so wss) — neither survives
   *  being rebuilt from a host and a port, and the audio then goes to the front door, which owns
   *  no radio. Perfect waterfall, no sound (Stuart, 2026-08-12). Empty for local hardware. */
  wsBase?:       string;
  // The client's session id — MUST match the spectrum socket's user_session_id so
  // VibeServer treats the audio + spectrum sockets as ONE occupant. Without it the
  // audio socket is filed as an anonymous "anon:IP" occupant and collides with the
  // spectrum socket's real id → the second socket is refused as "in use" (2026-07-24).
  sessionId?:    string;
  /** ★★★ THE OWNER'S ADMIN CREDENTIAL — "&vs_admin_ticket=…" or the nonce pair. It has to be on
   *  THIS socket as well as the spectrum one: the spectrum socket evicts the occupant, and without
   *  it here the audio socket is refused in the same breath ("audio WS refused — server busy … no
   *  credential"). The owner then holds their own radio in silence — and because TUNING AND EVERY
   *  CONTROL travel over this socket too, the VFO moves on screen while the radio ignores it
   *  (Stuart, 2026-08-16).
   *  ★★ This is the path a VibeServer actually uses. `route.params.isLocal` is TRUE for a remote
   *     VibeServer — it is the same shim, just somebody else's — so AudioPlayer is not mounted at
   *     all and the native engine's credential support, added the same night, was never reached.
   *     The same branch hid the server-bookmark fix a few hours earlier. */
  adminAuth?:    string;
  /**
   * ★★★ MAY WE ASSERT OUR OWN TUNE? False on a SHARED DIAL, where the frequency belongs to
   *  everybody listening. This socket sends a `tune` the instant it opens — and the frequency it
   *  sends is whatever the screen happens to hold, which before the server's own state has been
   *  adopted is the app's DEFAULT. So connecting to somebody else's shared receiver yanked the
   *  room to 14.074 MHz, a frequency that server does not even allow, before settling: "156 still
   *  Hijacks the dial and even takes the radio for a second outside of the allowed range" (Stuart,
   *  2026-08-23).
   * ★★ SUPPRESSING THE SAVED TUNE WAS NOT ENOUGH, and that is the lesson: the restore was only one
   *  of two ways a frequency leaves this app. The other is the audio socket saying hello.
   */
  assertTune?:   boolean;
  /** ★★★ A COUNTER THE SCREEN BUMPS WHEN A PERSON TUNES. With `assertTune` false this is the ONLY
   *  thing that unseals the socket's tongue. The first version released on "the values changed",
   *  and the screen's own state settles after connect — bandwidth defaults arriving, the server's
   *  dial being adopted — so the app announced its untouched default MODE to a room that had not
   *  asked for it. Values changing is not the same question as somebody asking. */
  userTuneSeq?:  number;
  /** ★★★ WHERE THE SERVER LAST SAID THE DIAL IS, in HARDWARE Hz like `frequency`, and from the SAME status
   *  snapshot (SDRStatus.serverDial). A frequency/mode/passband equal to it is the screen ADOPTING the room's
   *  dial, never a person — and is never sent back (src/services/audioTuneForward.ts; the Lenovo echo,
   *  2026-10-22). Absent = no opinion, the old rule stands. */
  serverDial?:   ServerDial | null;
  /** Every inbound audio byte, so the connection readout can show the TRUE total.
   *  ★★ Without this the meter reported SPECTRUM ONLY — it showed 12 KB/s while
   *  the link was actually carrying 198, because uncompressed audio was 186 of
   *  it. A bandwidth figure that omits the largest consumer is not half a
   *  measurement, it is a misleading one: it gave false confidence exactly where
   *  the problem was, and hid it for months. */
  onBytes?:      (n: number) => void;
  /** ★★★ BUMP TO REOPEN THE AUDIO SOCKET — the screen's connEpoch. A full reconnect (Connection
   *  Refresh, the reconnect banners, a data-saver resume) rebuilt the SPECTRUM client and left this
   *  socket exactly as it was, because nothing it was keyed on changed: same port, same session id
   *  (deliberately stable — see sessionUuid in SDRScreen). So the one connection a reconnect most
   *  needed to replace was the one it never touched, and "leave the server and come back" — a
   *  remount — was the only cure (Stuart, 2026-10-01, DAB on the Sony after an interruption).
   *  ★ Same id on the new socket, so the server re-affirms our slot rather than seeing a stranger. */
  restartKey?:   number;
  /** ★ Ask for uncompressed 16-bit PCM instead of Opus. Only ever true when the SERVER's policy
   *  says 'choice' — see ServerOccupancy.uncompressed. ~187 KB/s against Opus's ~8, so it is the
   *  listener's deliberate choice on a link that can carry it, never a default. */
  raw?:          boolean;
  /** ★★ V12 TWO SERVERS AT ONCE (src/services/dualServer.ts). Absent (null) = the ordinary single-server path, exactly
   *  as before. `id` is this screen's side of the pairing (= sessionId); `transport` which voice its audio rides:
   *  'native' — the main pump (server 1, or any server playing alone); 'aux' — the second voice (server 2), whose socket
   *  is read in JS by dualServer and outlives this component. */
  dual?:         { id: string; transport: 'native' | 'aux' } | null;
  /** ★★★ b101 CLIENT NR: a REMOTE VibeServer — ask for the per-frame NR values (`nrside=1`, vibe_nr_side.h). Harmless
   *  to an older server (an unknown query parameter). False for this phone's own hardware (its NR runs in the shim, set
   *  through LocalHw) and never on the second voice (aux), whose JS reader does not take format 6. */
  clientNr?:     boolean;
}

function tuneJson(frequency: number, mode: string, bandwidthLow: number, bandwidthHigh: number) {
  return JSON.stringify({ type: 'tune', frequency, mode, bandwidthLow, bandwidthHigh });
}

export default function LocalAudioPlayer(
  { port, frequency, mode, bandwidthLow, bandwidthHigh, instanceName,
    host = '127.0.0.1', authSuffix = '', sessionId = '', onBytes, raw = false,
    wsBase = '', adminAuth = '', assertTune = true, userTuneSeq = 0, restartKey = 0,
    serverDial = null, dual = null, clientNr = false }: LocalAudioPlayerProps,
) {
  const started = useRef(false);
  /** ★ V12 two servers: which voice the socket effect last opened, and whether it has run yet on this mount — the FIRST
   *  run may ADOPT audio that is already playing for this listener (a swap back, a return from the server list). */
  const transportRef = useRef<'native' | 'aux'>(dual?.transport ?? 'native');
  const prevTransport = useRef<'native' | 'aux' | null>(null);
  const runs = useRef(0);
  /** ★ V12: this mount is still ADOPTING audio a previous mount opened — see the run's facts below. */
  const adopting = useRef(false);
  const lastForceKey = useRef('');
  /* ★★★ A RENEWED TICKET IS NOT A NEW CREDENTIAL — IT MUST NOT OPEN A NEW SOCKET. The screen renews the admin ticket
   *     every four minutes (SDRScreen: mintAdminTicket), and each renewal is a new string. Keyed on that string, this
   *     effect tore the audio down and reopened it every 3m59s for as long as the owner was signed in: a gap in the
   *     sound each time, and — when the spectrum socket happened to be away at that moment — the server saw its last
   *     listener leave, switched DAB off, put the radio back on its FM carrier and resumed the block five seconds
   *     later. A retune nobody asked for, invisible in the admin log because nobody did it (Sony, Lite 11.0.15,
   *     2026-10-30: "the server tuned to a different multiplex and changed station").
   *  ★★ The server decides admin ONCE, when it accepts the socket (adminSocks / adminOk), and never re-reads the
   *     ticket. So what the socket needs re-opening for is a change of KIND — none → challenge pair → ticket, or the
   *     takeover answer — and the URL it builds simply uses the newest string, kept in a ref. */
  const adminAuthRef = useRef(adminAuth);
  adminAuthRef.current = adminAuth;
  const adminKind = !adminAuth ? ''
    : (/vs_admin_ticket=/.test(adminAuth) ? 'ticket' : 'pair') + (/vs_takeover=1/.test(adminAuth) ? '+takeover' : '');
  const dualId = dual?.id ?? null;
  const transport = dual?.transport ?? 'native';
  /** The pump's query WITHOUT the credential, while the native pump is this mount's socket; null otherwise. */
  const pumpSuffix = useRef<string | null>(null);
  /** The same for the second voice (dualServer), with the address it goes to. */
  const auxSuffix = useRef<{ root: string; base: string } | null>(null);
  // ★ A renewed ticket (same KIND — see adminKind) goes to the pump for its NEXT handshake: its own recovery reopen
  //   and Android's service revival rebuild from the URL it was started with, and that ticket expires in ten minutes.
  useEffect(() => {
    if (!adminAuth) return;
    const adminQ = adminAuth.startsWith('&') ? adminAuth : `&${adminAuth}`;
    if (pumpSuffix.current != null) Vibe?.refreshLocalAudioAuth?.(pumpSuffix.current + adminQ);
    const ax = auxSuffix.current;
    if (ax) auxRefreshUrl(dualId, `${ax.root}/ws/audio?${(ax.base + adminQ + '&channels=1').replace(/^&/, '')}`);
  // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [adminAuth]);
  transportRef.current = transport;
  const ws      = useRef<WebSocket | null>(null);
  const extStarted = useRef(false);

  // Latest tune, so start can send it immediately without a stale closure.
  const tune = useRef({ frequency, mode, bandwidthLow, bandwidthHigh });
  /** What we opened with, and whether the next forward is still that same hello — see the
   *  forwarding effect below. */
  const startTune = useRef<string>('');
  const suppressFirst = useRef(!assertTune);
  /** userTuneSeq as of the forwarding effect's last run — a move of it is a person asking (audioTuneForward). */
  const lastSeq = useRef(userTuneSeq);
  /** When this socket last said `tune` (ms epoch) — a match inside OWN_TUNE_WINDOW_MS is a person going back. */
  const lastSendAt = useRef(-Infinity);
  tune.current = { frequency, mode, bandwidthLow, bandwidthHigh };
  /** ★★★ THE LISTENER ID (listenerIdCore.ts) — `&bid=`, as the web's audio socket carries it, so the server judges this
   *  listener exactly as it judges a browser. Already loaded by the time a socket opens (start-up, and the spectrum
   *  client's connect awaits it); the gate below only covers the moment it is not, so the audio socket never opens
   *  under a different key from the spectrum socket beside it. */
  const [listenerId, setListenerId] = useState(listenerIdNow);
  useEffect(() => {
    if (listenerId) return;
    let live = true;
    loadListenerId().then((id) => { if (live) setListenerId(id); }).catch(() => {});
    return () => { live = false; };
  }, [listenerId]);

  useEffect(() => {
    // ★ THE MOST IMPORTANT LINE IN THE REPORT. A null port means the socket was never opened at
    //   all — the gate closed — and the server has nothing to log because nothing arrived. That
    //   silence is what four separate diagnoses were built on top of.
    if (port == null) { noteAudioEvent('NOT STARTED — port gate closed (refusal or tune not loaded)'); return; }
    if (!listenerId) { noteAudioEvent('waiting for the listener id'); return; }
    const { frequency: f, mode: m, bandwidthLow: bl, bandwidthHigh: bh } = tune.current;
    startTune.current = tuneJson(f, m, bl, bh);
    lastSeq.current = userTuneSeq;
    lastSendAt.current = -Infinity;
    suppressFirst.current = !assertTune;
    Vibe?.setInstanceName?.(instanceName ?? 'Local Hardware');

    // Carry the session id on the audio socket so VibeServer matches it to the spectrum socket and
    // counts the pair as ONE occupant (else the audio socket is an anonymous occupant and the second
    // socket is refused "in use"). Both platforms turn a "&key=val…" suffix into "?key=val…", so fold
    // the id in front of the PIN suffix and reuse the same string for the native pump and the JS WS.
    // ★★ ASK FOR COMPRESSED AUDIO. Without `codec=opus` VibeServer falls back to
    // raw PCM — 48 kHz stereo int16 is 187 KB/s, and it was measured at 186 on
    // the wire while the spectrum beside it got 8. The shim sends both sockets
    // under one blocking mutex, so that torrent also starved the spectrum
    // emitter down to ~58% of its configured frame rate. Opus is ~4x lighter
    // again than the ADPCM it replaced, and the decoder is already on the native
    // side (pushExternalOpus).
    // ★★★ UNCOMPRESSED IS THE ABSENCE OF `codec=opus`, not a codec name of its own. That is the
    // server's contract and the web client's too — and it means the choice is fixed at CONNECT,
    // because it is a query parameter on the socket URL. Hence `raw` is in this effect's deps:
    // toggling it tears the socket down and opens a new one, which is the app's equivalent of the
    // web client reloading the page.
    // ★ Both decode paths below already handle raw PCM — format 0 in the iOS reader's `else`, and
    // the same format byte in Android's native pump. Nothing had to be built to receive it; the
    // request was simply hardcoded (Hans identified Opus by ear on first listen, 2026-07-27, and
    // this is the setting that was built for him everywhere except the phone).
    // ★★★ NORMALISE THE LEADING '&' — I ASSERTED IT WAS ALREADY THERE AND IT WAS NOT. adminAuthQ
    //     is stored bare ("vs_admin_ticket=…"); only UberSDRClient.setAdminAuth() adds the '&', and
    //     that is the SPECTRUM socket's copy. Appended raw here it produced
    //     "…&codec=opusvs_admin_ticket=…" — the credential glued onto the codec value, so the
    //     server saw a nonsense codec and NO TICKET, and logged "no credential" while the app
    //     insisted it was sending one. Visible only in the front door's route line (2026-08-16).
    // ★★ THIS FILE ALREADY WARNS ABOUT IT, in UberSDRClient: "THE LEADING & IS NORMALISED HERE …
    //    one of the two would have produced '…&mode=binary8vs_admin_ticket=…': a malformed URL,
    //    refused at the handshake, which reads to a user as exactly the connection error they
    //    reported." I read that warning, wrote a comment claiming the normalisation had happened,
    //    and did not check. An assumption stated confidently in a comment is not evidence.
    const adminNow = adminAuthRef.current;
    const adminQ = !adminNow || adminNow.startsWith('&') ? (adminNow || '') : `&${adminNow}`;
    const baseSuffix = (sessionId ? `&user_session_id=${encodeURIComponent(sessionId)}` : '')
      + `&bid=${encodeURIComponent(listenerId)}`
      + (raw ? '' : '&codec=opus') + authSuffix;
    pumpSuffix.current = null;
    auxSuffix.current = null;
    const combinedSuffix = baseSuffix + adminQ;

    /* ★★ V12 TWO SERVERS: the run's facts. `firstRun` — this mount's first open, the only one that may ADOPT. `fromAux` —
     *  the last run was the second voice and this one is the main pump: the same listener moving voices (it is playing
     *  alone now), so the new socket says NOTHING — the server kept the dial (THE SHARED-DIAL CONTRACT). */
    const firstRun = runs.current++ === 0;
    const myRun = runs.current;
    const fromAux = prevTransport.current === 'aux' && transport === 'native';
    prevTransport.current = transport;
    const wsRootQ = (wsBase || `ws://${host}:${port}`).replace(/\/+$/, '');
    /* ★★★ ADOPTING SURVIVES THE SCREEN SETTLING. A screen coming back to a server whose audio never stopped opens on
     *  the address it was given — a multi-radio server's FRONT DOOR — and only reaches the radio's own address a round
     *  trip later (the wsBase note on this effect's deps). Reopened on each of those, the audio would go to the door
     *  (no radio, silence) and back: exactly the cut a swap must not make. So while the audio playing is THIS
     *  listener's (same session, same voice) and nothing has FORCED a new socket (a reconnect, raw/Opus, a credential),
     *  every run adopts it; once the screen's address matches the one it is playing on, adoption ends and the ordinary
     *  rules resume. Outside a pairing `dualId` is null, nothing is ever adopted, and this path is exactly as it was. */
    const forceKey = `${restartKey}|${raw ? 1 : 0}|${adminKind}`;
    const forced = !firstRun && forceKey !== lastForceKey.current;
    lastForceKey.current = forceKey;
    const desired = { host, port, suffix: combinedSuffix, wsBase: wsBase ?? '' };
    const runningHere = !!dualId && (transport === 'aux' ? auxIsOpenFor(dualId) : nativeOwnedBy(sessionId || null));
    if (firstRun) adopting.current = runningHere;
    const adoptNow = adopting.current && runningHere && !forced && !fromAux;
    adopting.current = adoptNow && !sameLink(linkFor(dualId), desired);
    // ★ Recorded only when a socket is actually OPENED — it is where the audio IS, not where the screen points.
    if (dualId && !adoptNow) noteLink(dualId, desired);
    /** A stop, decided late when this run was adopting: a cleanup cannot tell a re-run from an unmount, and a re-run
     *  that is still adopting must not stop what it is adopting. A plain run decides at once, as it always did. */
    const later = (stop: () => void) => {
      if (!adoptNow) { stop(); return; }
      setTimeout(() => { if (runs.current === myRun) stop(); }, 0);
    };

    if (transport === 'aux' && dualId) {
      /* ★★★ SERVER 2 RIDES THE SECOND VOICE (dualServer.ts). The socket belongs to dualServer, not to this component:
       *  it must outlive this screen when the server goes to the background. `channels=1` — the server folds to mono
       *  before encoding, which is what the second voice does anyway (each server owns ONE ear), so the whole 64 kb/s
       *  lands in one channel. The tune forwarder below sends through auxSend. */
      const url = `${wsRootQ}/ws/audio?${(combinedSuffix + '&channels=1').replace(/^&/, '')}`;
      auxSuffix.current = { root: wsRootQ, base: baseSuffix };
      noteAudioEvent(`second voice ${adoptNow ? 'adopted' : 'opening'} → ${wsRootQ}/ws/audio`);
      // ★ The hello is the main pump's rule exactly: on every OPEN when this listener may assert its tune (never adopting).
      if (!adoptNow) auxOpen({ id: dualId, url, hello: assertTune ? tuneJson(f, m, bl, bh) : null }, forced);
      setAuxOnBytes((n) => onBytes?.(n));
      started.current = true;
      return () => {
        setAuxOnBytes(null);
        started.current = false;
        // ★ Going to the background (a swap): dualServer still holds it — keep playing. Otherwise it is ours to close.
        later(() => { if (!dualHolds(dualId)) auxClose(dualId); });
      };
    }

    if (USE_NATIVE_PUMP) {
      // ★ V12 two servers: the pump is ALREADY playing this listener (it never stopped while its screen was away) —
      //   adopt it. Reopening would cut the audio and make the server meet a reconnect nobody asked for.
      if (adoptNow) {
        noteAudioEvent('native pump adopted — already playing this listener');
      } else {
      // ★ Log the SUFFIX, not a boolean. "[admin]" told me a credential was held and nothing about
      //   whether it was well formed — which is precisely what was wrong with it.
      noteAudioEvent(`native pump start → ${(wsBase || `ws://${host}:${port}`)}/ws/audio`
                     + (adminQ ? ` [admin ${adminQ.slice(0, 18)}…]` : ' [no admin]'));
      // ★ An EMPTY initial tune is the contract on both platforms for "say nothing": Swift keeps
      //   `laTune` empty and skips the send on ready, Kotlin stores null and never sends.
      Vibe?.startLocalAudio?.(host, port, assertTune && !fromAux ? tuneJson(f, m, bl, bh) : '',
                              combinedSuffix + (clientNr ? '&nrside=1' : ''), wsBase ?? '');
      }
      pumpSuffix.current = baseSuffix;
      // ★ V12: the pump is a singleton — say whose it is, so a screen that goes away later cannot stop another's.
      claimNative(sessionId);
      started.current = true;
      // ★★ THE LINK METER MUST STILL SEE THE AUDIO. The JS reader below counted every byte as it
      //    arrived; with the socket native, only native can count it — so the pump reports a tally
      //    at ~2 Hz and we forward it. Without this the readout would show SPECTRUM ONLY, which is
      //    the exact fault the note on onBytes describes: 12 KB/s displayed while the link carried
      //    198, and it hid the real problem for months.
      //    ★ BOTH platforms emit it now. Android's pump never had it — the JS reader that did the
      //      counting was always the iOS path — so its meter had been spectrum-only since the pump
      //      was written. Moving iOS native exposed that, and Android caught up the same day.
      let sub: { remove: () => void } | null = null;
      let stateSub: { remove: () => void } | null = null;
      let nrSub: { remove: () => void } | null = null;
      try {
        const em = new NativeEventEmitter(NativeModules.VibePowerModule);
        sub = em.addListener('VibeLocalAudioBytes', (e: { bytes?: number }) => {
          if (typeof e?.bytes === 'number') onBytes?.(e.bytes);
        });
        // ★ What the native socket is actually doing. Without this, "started" was the last thing
        //   anyone knew about it — and a socket stuck in .waiting looks identical to one that was
        //   never opened, from both ends.
        stateSub = em.addListener('VibeLocalAudioState', (e: { state?: string }) => {
          if (e?.state) noteAudioEvent(`native socket ${e.state}`);
        });
        /* ★★★ b101 CLIENT NR: the pump says whether the server's per-frame AGC values are arriving (and, with Adaptive,
         *  the level its VoiceNR is running at). VibeServerWsClient chooses at:'client' / at:'server' from it — keyed by
         *  this listener's session, so a second server's client is not moved by it (clientNrMode.ts). */
        if (clientNr && sessionId) nrSub = em.addListener('VibeClientNrState', (e: { fresh?: boolean; live?: number; why?: string }) => {
          if (typeof e?.why === 'string') { noteAudioEvent(`client NR on this phone: ${e.why}`); return; }   // ★★★ 12-09 diagnostics — a reason only, never a state
          const live = typeof e?.live === 'number' && e.live >= 0 ? e.live : NaN;
          setClientNrState(sessionId, { fresh: e?.fresh === true, live });
          meterExternal('clientNr', live);   // ★ 12-17 the native meter's NR badge (meter_core feeds)
        });
      } catch { sub = null; }
      return () => {
        try { sub?.remove(); } catch {}
        try { stateSub?.remove(); } catch {}
        try { nrSub?.remove(); } catch {}
        if (clientNr && sessionId) { setClientNrState(sessionId, { fresh: false, live: NaN }); meterExternal('clientNr', NaN); }   // ★ no pump, no values
        /* ★★ V12 TWO SERVERS: stop only what is still OURS and not wanted by the pairing. dualHolds — this server is
         *  going to the background and keeps playing. releaseNative — another screen's server has the pump now (a swap,
         *  or the survivor moved across), and an unconditional stop would silence it. Outside a pairing both answers
         *  are "stop", exactly as before. */
        const was = started.current;
        started.current = false;
        later(() => { if (was && !dualHolds(dualId) && releaseNative(sessionId)) Vibe?.stopLocalAudio?.(); });
      };
    }

    // iOS: read /ws/audio in JS, push PCM through the external-PCM engine. For a
    // VibeServer the URL points at a LAN host and carries the PIN auth suffix.
    let closed = false;
    // combinedSuffix is "&user_session_id=…&vs_nonce=…&vs_auth=…" (built to append to an existing
    // query). /ws/audio has no query, so it needs a leading "?" instead of "&".
    const authQ = combinedSuffix ? '?' + combinedSuffix.replace(/^&/, '') : '';
    // ★ Same rule as the native pump: the supplied base already carries scheme, host, port
    //   and any /r/<id> prefix. Only fall back to host:port when there is none.
    const wsRoot = (wsBase || `ws://${host}:${port}`).replace(/\/+$/, '');
    noteAudioEvent(`js socket opening → ${wsRoot}/ws/audio`
                   + (adminNow ? ' [admin]' : ' [no admin]'));
    const sock = new WebSocket(`${wsRoot}/ws/audio${authQ}`);
    sock.binaryType = 'arraybuffer';
    ws.current = sock;
    started.current = true;
    sock.onopen = () => {
      noteAudioEvent('js socket OPEN');
      if (!closed && assertTune) sock.send(tuneJson(f, m, bl, bh));
    };
    /* ★★★ ONE BAD FRAME COSTS ONE FRAME. A truncated ADPCM frame or a header the DataView cannot
     *  read threw straight out of onmessage; now it is dropped, counted and logged (faultLog) and
     *  the next frame plays. Audio is the one thing that must survive anything. */
    sock.onmessage = (e) => {
      if (closed) return;
      if (!(e.data instanceof ArrayBuffer)) {
        noteFault('local-audio', 'text-frame', new Error('unexpected non-binary frame'), typeof e.data);
        return;
      }
      const frame = e.data as ArrayBuffer;
      guard('local-audio', 'frame', () => onAudioFrame(frame), `len=${frame.byteLength}`);
    };
    const onAudioFrame = (buf: ArrayBuffer) => {
      onBytes?.(buf.byteLength);   // count BEFORE any early return — every byte crossed the link
      if (buf.byteLength <= 6) return;
      const dv = new DataView(buf);
      const format = dv.getUint8(1);
      let rate: number, channels: number, pcmBytes: Uint8Array;
      if (format === 3) {
        // OPUS — hand the packet straight to the native decoder. The base64 hop
        // was already happening for raw PCM; an Opus packet is ~20x smaller, so
        // this is LESS bridge traffic than before, not more.
        const rate3 = dv.getUint32(2, true);
        const ch3   = dv.getUint8(0);
        if (!extStarted.current) { Vibe?.startExternalAudio?.(rate3, 'resume'); extStarted.current = true; }
        Vibe?.pushExternalOpus?.(bytesToBase64(new Uint8Array(buf, 6)), rate3, ch3 === 2 ? 2 : 1);
        return;
      }
      /* ★★★ FORMAT 4 IS DAB+ AAC, AND THIS CLIENT MUST NEVER TOUCH IT. Stuart, 2026-09-08: "dab+
       *  audio should always be handled on the server the client shouldnt do anything other then
       *  play the Opus audio." The server decodes DAB+ with the platform's own decoder and sends
       *  PCM or Opus like everything else; a frame of AAC arriving here means that server has no
       *  working decoder, and the answer is to drop it, not to grow a second decoder in the app.
       *  ★★★ AND WITHOUT THIS IT WAS A BUG, NOT MERELY A GAP: format 4 fell into the `else` below
       *  and its COMPRESSED BYTES were pushed as samples — a loud buzz on a perfect waterfall.
       *  That is exactly the fault the native pump already carries a five-line note about ("ELSE
       *  MEANS DONGLE": an `else` meaning "the other one" cannot survive a third case), which
       *  Opus caused there in July. Same shape, different reader — AGENTS.md, "ONE RULE, TWO
       *  READERS". Silence is a bug you go and look for; a buzz is one you blame on the radio. */
      if (format === 4) return;
      // ★★★ V12 PER-VFO RECORDING (format 5): one VFO's own audio for the native recorder — never played. This JS reader
      //     is only the fallback (USE_NATIVE_PUMP), which has no per-VFO recorder: dropped, never pushed as samples (a buzz).
      if (format === 5) return;
      if (format === 1 || format === 2) {
        // VibeServer compressed audio (IMA-ADPCM). Decode to int16 PCM bytes.
        const d = decodeVibeAdpcmFrame(buf);
        rate = d.rate; channels = d.channels;
        pcmBytes = new Uint8Array(d.pcm.buffer, d.pcm.byteOffset, d.pcm.byteLength);
      } else {
        rate = dv.getUint32(2, true);
        channels = dv.getUint8(0);
        pcmBytes = new Uint8Array(buf, 6);
      }
      if (!extStarted.current) { Vibe?.startExternalAudio?.(rate, 'resume'); extStarted.current = true; }
      Vibe?.pushExternalPcm?.(bytesToBase64(pcmBytes), rate, channels === 2 ? 2 : 1);
    };
    return () => {
      closed = true;
      try { sock.close(); } catch {}
      ws.current = null;
      if (extStarted.current) { Vibe?.stopExternalAudio?.(); extStarted.current = false; }
      started.current = false;
    };
  // eslint-disable-next-line react-hooks/exhaustive-deps
  // ★ The credential's KIND is a dependency: it arrives AFTER the connection, because the password is
  //   typed on a receiver you are already looking at. Without it here the socket keeps the empty
  //   credential it opened with, which is the whole fault. Its VALUE is not — see adminAuthRef.
  // ★★★ AND SO IS wsBase — THE ADDRESS THIS SOCKET GOES TO ARRIVES LATE TOO. `connectBase` starts
  //     as the FRONT DOOR and only becomes `/r/<id>` when the door's radio list comes back, which
  //     is a round trip. With only [port, raw, adminAuth] here, a socket opened before that answer
  //     kept the door's address for ever: the door owns no radio, so there is no audio and — since
  //     TUNING RIDES THIS SAME SOCKET — no tuning either, while the spectrum (which re-subscribes
  //     on the resolved address) plays perfectly. Exactly the 2026-08-12 failure, back through a
  //     different door: on a LAN the port differed per server and re-ran the effect by accident,
  //     but every DIRECTORY listing is port 443, so nothing in the old dep list ever changed.
  // ★★ host/authSuffix/sessionId for the same reason — all three are resolved asynchronously, and
  //    a dep list is a list you must remember, so it WILL be wrong. Name everything the URL is
  //    built from.
  // ★ restartKey: a reconnect asked for a NEW socket — see the prop.
  // ★ V12: `transport` too — a server left playing alone on the second voice moves to the main pump (dualServer.ts).
  // ★ listenerId: only ever '' → the id, once, and the effect does not open a socket until it has it.
  }, [port, raw, adminKind, wsBase, host, authSuffix, sessionId, assertTune, restartKey, transport, dualId, listenerId, clientNr]);

  /* Forward tune/mode/bandwidth changes — native sends on its own WS on BOTH platforms now; the
   * JS branch remains for the fallback reader.
   * ★★★ AND ITS FIRST RUN IS A HELLO, NOT A TUNE. Effects run on mount as well as on change, and
   *     this one is declared after the start effect — so with `assertTune` false the socket would
   *     open saying nothing and this would immediately say it anyway, one tick later. Suppressing
   *     the initial tune in ONE of the two places is the same as not suppressing it at all.
   *  ★ Only while the values are still the ones we started with. The moment any of them differs, a
   *    person has moved something — and a person tuning a shared dial is exactly what it is for.
   */
  useEffect(() => {
    if (!started.current) return;
    const seqAdvanced = userTuneSeq !== lastSeq.current;
    lastSeq.current = userTuneSeq;
    /* ★★★ THE SERVER'S OWN DIAL IS NEVER SENT BACK TO IT — sealed or not (THE SHARED-DIAL CONTRACT).
     *  The unseal-on-values rule below is right about a person and wrong about the screen: ADOPTING another
     *  listener's tune changes `frequency` too, so this effect read every move somebody else made as a
     *  request and sent it back — a step behind when the render lagged the next config, dragging the radio
     *  back under the person tuning it. Measured on the Lenovo, 2026-10-22: Safari tuned 657 → 693 and the
     *  V12 iPhone answered every step, "666 after 675", "684 after 693". serverDial rides the same status
     *  snapshot as the frequency, so a stale render still matches its own stale serverDial. */
    const askedT = { frequency, mode, bandwidthLow, bandwidthHigh };
    const askedJ = tuneJson(frequency, mode, bandwidthLow, bandwidthHigh);
    const d = shouldForwardTune({ asked: askedT, serverDial, seqAdvanced,
                                  sealed: suppressFirst.current, helloTune: startTune.current, askedJson: askedJ,
                                  msSinceSend: Date.now() - lastSendAt.current });
    if (!d.send) return;
    lastSendAt.current = Date.now();
    if (d.unseal) suppressFirst.current = false;   // a person asked: this and everything after it is real
    // ★ Sealed until a person asks (the `sealed` arm of shouldForwardTune). `startTune` is the hello the socket
    //   opened with, and `lastSeq` was reset to the count at that moment, so a later bump means somebody reached
    //   for the dial or the mode — not that the screen settled.
    /* ★★ THE SEAL'S HISTORY — why the values count as well as the counter.
     * ★★★ UNSEAL ON THE VALUES, NOT ONLY ON THE COUNTER. `userTuneSeq` has to be bumped by hand
     *     at every site that tunes, and the note beside the prop in SDRScreen predicted exactly
     *     what happens when one is missed: "the prop will not update and the tune will be
     *     silently dropped". It was missed — there are five bump sites and many more ways to
     *     move the dial (spectrum drag, the step buttons, a sweep), so on a SHARED dial those
     *     gestures reached the screen and never reached the wire. Audio kept playing, the VFO
     *     moved on screen, the radio never budged, and a reconnect did not clear it because the
     *     seal is re-armed on every socket open (Stuart, 2026-08-25: "I'm on the airspy and can
     *     still hear flex but have lost all my tuning" — while the RTL, which is not a shared
     *     dial and so is never sealed, tuned perfectly from the same app).
     *  ★★ `startTune` already held the answer: it is the hello this socket opened with, and it
     *     has been computed and stored since the seal was written but NEVER READ. Comparing
     *     against it is what the comment above this effect always described — "only while the
     *     values are still the ones we started with; the moment any of them differs, a person
     *     has moved something". A changed frequency, mode or passband IS somebody asking,
     *     whoever forgot to bump the counter.
     *  ★ The counter is kept as the second arm, because it is the only thing that can tell a
     *    deliberate re-assert of the SAME values (tapping WFM when it is already WFM) from the
     *    socket merely restating its opening position — which is the case the seal exists for.
     *  ★★★ AND NOT ON A VALUE THE SERVER GAVE US (2026-10-22): an adopted dial differs from the hello too,
     *      and unsealed the socket for every listener who merely watched somebody else tune — so
     *      shouldForwardTune asks "is this the server's own dial?" before anything else. */
    if (transportRef.current === 'aux') {
      auxSend(dualId, tuneJson(frequency, mode, bandwidthLow, bandwidthHigh));   // ★ V12: server 2's own socket
    } else if (USE_NATIVE_PUMP) {
      Vibe?.sendLocalTune?.(tuneJson(frequency, mode, bandwidthLow, bandwidthHigh));
    } else {
      const sock = ws.current;
      if (sock && sock.readyState === WebSocket.OPEN) {
        sock.send(tuneJson(frequency, mode, bandwidthLow, bandwidthHigh));
      }
    }
  }, [frequency, mode, bandwidthLow, bandwidthHigh, userTuneSeq]);

  /* ★★★ THE PUMP'S HELLO FOLLOWS THE SERVER'S DIAL — SILENTLY (beta73, Stuart's video 2026-11-13). The native pump
   *  replays the last tune IT sent on every reconnect of a one-listener radio (laTune / lastLocalTune), and only a tune
   *  that went through it ever updated that. So whatever moved the radio from the server's side — an ISM band picked
   *  from BANDS, a whole-radio mode's own landing, the owner — left a stale hello behind, and each return from the
   *  background put the radio back on it: the Pi 500's V4L jumped from 868.600 to 867.197 three times in a minute.
   *  The server's word is the one value entitled to overwrite it (noteServerFreq's rule for the UberSDR engine), and it
   *  never reaches the wire from here. In the screen's tune shape, hardware Hz, the room's passband when it said one. */
  useEffect(() => {
    if (!serverDial || !(serverDial.frequency > 0)) return;
    if (!USE_NATIVE_PUMP || transportRef.current === 'aux') return;
    Vibe?.noteLocalTune?.(tuneJson(serverDial.frequency, serverDial.mode ?? mode,
                                   serverDial.bandwidthLow ?? bandwidthLow, serverDial.bandwidthHigh ?? bandwidthHigh));
  // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [serverDial?.frequency, serverDial?.mode, serverDial?.bandwidthLow, serverDial?.bandwidthHigh]);

  useEffect(() => {
    Vibe?.setInstanceName?.(instanceName ?? 'Local Hardware');
  }, [instanceName]);

  return null;
}
