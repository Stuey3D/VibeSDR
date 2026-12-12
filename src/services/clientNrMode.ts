/**
 * clientNrMode.ts — WHERE THE APP'S NOISE REDUCTION RUNS, for every kind of server (b101, 2026-12-02).
 *
 * ★★★ THE DECISION TABLE (Stuart 12-02). The app meets every server version, so it chooses from what the server says:
 *   1. A NEW VibeServer on a SHARED TUNER — hwinfo `clientNr: {v: 1}` — runs NR ON THE PHONE (VoiceNR, AGC-aware: the
 *      server sends the AGC gain, the AM carrier and the channel SNR with every audio frame, format 6 —
 *      android/app/src/main/cpp/vibe_nr_side.h). One listener's NR is never another's.
 *   2. An OLDER VibeServer (no `clientNr`) — the slider drives the SERVER's NR exactly as before: the old `nr` message,
 *      no `at`, nothing new.
 *   3. A LOCKED-RANGE radio (the server runs per-listener DSP; it never sends `clientNr`) — as row 2, EXCEPT while its
 *      frames carry the values: since 12-09 its broadcast-FM STEREO frames do (52af55a40 — the server runs no NR on two
 *      channels of WFM), and the web runs G on them. ★★★ 12-12 so does the app now (Stuart: "the app's NR match the web on
 *      ALL paths") — route 'client' while the values arrive, as the web's ClientNrMode decides from the values alone. The
 *      own-VFO server ignores `at` and runs its NR on MONO only, so: stereo WFM = the phone's G, every mono = the server's
 *      (no values on those frames → stale → back to row 2's message). Never both, never neither.
 *   4. Kiwi / UberSDR / OWRX and the rest — the existing on-device path, untouched by any of this.
 * ★★★ NEVER BLIND NR. Client NR run without the server's per-block AGC gain left "a roar of noise between the passages"
 *     on Shannon VOLMET (Stuart 12-02). So on row 1 the phone runs its NR only on frames that CARRY the values, and if
 *     audio keeps arriving without them for more than a second it asks the server to run this listener's NR instead
 *     (`nr` … at:'server'), flagged in the audio log; when the values come back it takes it back (at:'client').
 *     at:'client' is never sent before values have actually arrived on this connection.
 * Pure: no React, no native — the screen, the ws client and the native pumps all follow it; scripts/test_client_nr.ts.
 */

/** The format byte of an audio frame carrying the NR values (vibe_nr_side.h kFormat). */
export const NR_SIDE_FORMAT = 6;
export const NR_SIDE_FLAG = { broadcast: 1, mono: 2, serverNr: 4, serverNotch: 8 } as const;
/** Audio arriving without values this long → the server's NR for this listener (vibe_nr_side.h kStaleMs). */
export const CLIENT_NR_STALE_MS = 1000;

export interface NrSide { gainDb: number; carrierDb: number; snrDb: number; flags: number; version: number }

/** A format-6 frame: its values, the inner format (3 Opus / 0 PCM) and where the inner payload starts. Null when the
 *  frame is not format 6 or is too short to trust. */
export function parseNrSideFrame(buf: ArrayBuffer | Uint8Array): { side: NrSide; inner: number; payloadOffset: number } | null {
  const b = buf instanceof Uint8Array ? buf : new Uint8Array(buf);
  if (b.length < 8 || b[1] !== NR_SIDE_FORMAT) return null;
  const len = b[7];
  if (len < 8 || b.length < 8 + len) return null;
  const i16 = (o: number) => { const v = b[8 + o] | (b[9 + o] << 8); return v >= 0x8000 ? v - 0x10000 : v; };
  const nanOr = (v: number) => (v === -32768 ? NaN : v / 100);
  return {
    side: { gainDb: i16(0) / 100, carrierDb: nanOr(i16(2)), snrDb: nanOr(i16(4)), flags: b[14], version: b[15] },
    inner: b[6],
    payloadOffset: 8 + len,
  };
}

/** hwinfo `clientNr.v` — 0 when absent (an older server, a locked-range radio, any other backend). */
export function clientNrOffered(hwinfo: unknown): number {
  const c = (hwinfo as { clientNr?: { v?: unknown } } | null)?.clientNr;
  const v = c && typeof c.v === 'number' && Number.isFinite(c.v) ? Math.floor(c.v) : 0;
  return v > 0 ? v : 0;
}

export type NrBackend = 'vibeserver' | 'other';
/** client = NR on the phone (row 1, values fresh) · server = this listener's NR on the server (row 1, values missing)
 *  · server-legacy = the old `nr` message exactly as before (rows 2 and 3) · on-device = the existing path (row 4). */
export type NrRoute = 'client' | 'server' | 'server-legacy' | 'on-device';

export function nrRoute(backend: NrBackend, offeredV: number, valuesFresh: boolean): NrRoute {
  if (backend !== 'vibeserver') return 'on-device';
  if (valuesFresh) return 'client';   // ★★★ 12-12 values on the frames = the client's, offered or not (row 3's WFM stereo)
  return offeredV < 1 ? 'server-legacy' : 'server';
}

/** The `nr` message for a route. Legacy is byte-for-byte the old one (no `at`); null = nothing goes to a server. */
/** ★★★ b103 `stereo` — this native build NRs two ears LINKED itself (a TEF's FM): only then does the server stand aside
 *  for them. An older build never says so, and keeps the server's NR on two ears. */
export function nrMessage(route: NrRoute, on: boolean, strength?: number, auto?: boolean, stereo = false): Record<string, unknown> | null {
  if (route === 'on-device') return null;
  const m: Record<string, unknown> = { type: 'nr', on };
  if (typeof strength === 'number' && Number.isFinite(strength)) m.strength = strength;
  if (typeof auto === 'boolean') m.auto = auto;
  if (route !== 'server-legacy') { m.at = route; if (stereo) m.stereo = 1; }
  return m;
}
/** ★★★ b103 ELECTRIC NOTCH with its route: 'client' only where this build runs it itself (a TEF's plain audio; the server
 *  ignores `at` elsewhere and runs it as before). */
export function mainsMessage(route: NrRoute, on: boolean, hz: 50 | 60 | undefined, canClient: boolean): Record<string, unknown> {
  const m: Record<string, unknown> = { type: 'mainsnotch', on };
  if (hz) m.hz = hz;
  if (route !== 'server-legacy' && route !== 'on-device') m.at = canClient && route === 'client' ? 'client' : 'server';
  return m;
}
export function notchMessage(route: NrRoute, on: boolean): Record<string, unknown> | null {
  if (route === 'on-device') return null;
  return route === 'server-legacy' ? { type: 'notch', on } : { type: 'notch', on, at: route };
}

/** ★★★ The per-frame rule (vibe_nr_side.h clientShouldRunNr): the frame carried the values, the content is mono, and
 *  the server did not already run this listener's NR on it. No values → NO NR — never blind. */
export function clientShouldRunNr(side: NrSide | null | undefined): boolean {
  return !!side && (side.flags & NR_SIDE_FLAG.mono) !== 0 && (side.flags & NR_SIDE_FLAG.serverNr) === 0;
}
export function clientShouldRunNotch(side: NrSide | null | undefined): boolean {
  return !!side && (side.flags & NR_SIDE_FLAG.mono) !== 0 && (side.flags & NR_SIDE_FLAG.serverNotch) === 0;
}

/** Are the values arriving? Fresh from the first frame that carries them; stale once AUDIO has kept arriving without
 *  them for CLIENT_NR_STALE_MS (no audio at all — ADS-B, a pause — is not evidence either way). The native pumps
 *  (VibeClientNr.kt, VibePowerModule.swift) implement exactly this; reset() on every new audio connection. */
export class NrValuesFreshness {
  fresh = false;
  private lastAt = -Infinity;
  /** Returns true when `fresh` changed. */
  noteFrame(hasValues: boolean, nowMs: number): boolean {
    if (hasValues) { this.lastAt = nowMs; if (!this.fresh) { this.fresh = true; return true; } return false; }
    if (this.fresh && nowMs - this.lastAt > CLIENT_NR_STALE_MS) { this.fresh = false; return true; }
    return false;
  }
  reset(): boolean { const was = this.fresh; this.fresh = false; this.lastAt = -Infinity; return was; }
}

/* ── What the native pump last said, per listener session (LocalAudioPlayer writes it from the VibeClientNrState
 *    event; VibeServerWsClient reads it to choose `at`). ─────────────────────────────────────────────────────────── */
/** `liveAt`: when the pump last reported a live level (ms) — it reports only while it RUNS the NR, so a stale one means the
 *  phone's engine is idle on these frames (stereo AM, or the server's own NR on them — kServerNr). */
export interface ClientNrState { fresh: boolean; live: number; liveAt: number }
const states = new Map<string, ClientNrState>();
const subs = new Map<string, Set<(s: ClientNrState) => void>>();
export function clientNrState(session: string): ClientNrState { return states.get(session) ?? { fresh: false, live: NaN, liveAt: 0 }; }
export function setClientNrState(session: string, s: Partial<ClientNrState>) {
  const prev = clientNrState(session);
  const live = s.live ?? prev.live;
  const next = { fresh: s.fresh ?? prev.fresh, live, liveAt: s.live !== undefined && Number.isFinite(s.live) ? Date.now() : prev.liveAt };
  states.set(session, next);
  if (next.fresh !== prev.fresh) for (const f of subs.get(session) ?? []) f(next);
}
/** Called when `fresh` changes for this session. Returns the unsubscribe. */
export function onClientNrFresh(session: string, f: (s: ClientNrState) => void): () => void {
  let set = subs.get(session);
  if (!set) { set = new Set(); subs.set(session, set); }
  set.add(f);
  return () => { set!.delete(f); };
}

/** ★★★ b101 (audit 12-05 #14b) ADAPTIVE NR's LEVEL IN USE for the badge (NRxx), on either route. On the CLIENT route the
 *  phone's / page's own engine adapts — but it runs on MONO frames only and stands down where the server already ran this
 *  listener's NR (kServerNr: the linked stereo NR on Binaural AM / AM stereo). There its level freezes at the last mono value
 *  while the server's `sig.nrLive` is the live one. So: the client engine's level while it is fresh (reported within
 *  `maxAgeMs`), else the server's (fresh, as the caller checked it), else NaN. One rule for the app (VibeServerAdapter
 *  nrLive) and the web page (main.ts onSigStat). */
export function nrLiveShown(route: NrRoute, client: { live: number; at: number }, server: number, nowMs: number, maxAgeMs = 1500): number {
  if (route === 'client' && Number.isFinite(client.live) && client.live >= 0 && nowMs - client.at <= maxAgeMs) return client.live;
  return Number.isFinite(server) ? server : NaN;
}

/* ── ★★★ 12-12 THE PHONE's FRAME PLAN — the rule VibePowerModule.swift clientNrProcess and VibeClientNr.kt process carry,
 *  written once here so scripts/test_nr_one_place.ts can hold it against the web's clientNrPlan (web/client/src/clientNr.ts)
 *  and the server's side of "who runs NR". ONE RULE, THREE READERS (this, Swift, Kotlin) + the web's, which it copies. ── */
export const NR_FLAG_STEREO_OK = 32, NR_FLAG_AUTO_ASIDE = 64, NR_FLAG_CLIENT_FX = 128;
export interface AppNrWant { nr: boolean; auto: boolean; notch: boolean; mains: boolean; /** an SDR's broadcast FM (setVibeClientWfm) */ wfm: boolean }
/** What the pump runs on one frame: `engine` 'g' (FM two ears), 'linked' (AM stereo / Binaural AM), 'mono', or null. */
export function appFramePlan(flags: number, ch: number, w: AppNrWant): { engine: 'g' | 'linked' | 'mono' | null; notch: boolean; mains: boolean } {
  const F = NR_SIDE_FLAG;
  const mono = (flags & F.mono) !== 0;
  const two = !mono && ch === 2 && ((flags & NR_FLAG_STEREO_OK) !== 0 || (w.wfm && (flags & (F.serverNr | F.serverNotch)) === 0));
  const doNr = (mono || two) && w.nr && (flags & F.serverNr) === 0 && !(w.auto && (flags & NR_FLAG_AUTO_ASIDE) !== 0);
  return {
    engine: !doNr ? null : mono ? 'mono' : (flags & F.serverNotch) === 0 ? 'g' : 'linked',
    notch: mono && w.notch && (flags & F.serverNotch) === 0,
    mains: (mono || two) && w.mains && (flags & NR_FLAG_CLIENT_FX) !== 0,
  };
}
/** G's figure on a frame (clientNr.ts gSnr): a TEF's (kClientFx) as is, an SDR's clamp(3.1 + 1.6·snr, 0, 60); NaN stays NaN. */
export function gSnrOf(flags: number, snrDb: number): number {
  return (flags & NR_FLAG_CLIENT_FX) !== 0 || !Number.isFinite(snrDb) ? snrDb : Math.min(60, Math.max(0, 3.1 + 1.6 * snrDb));
}
