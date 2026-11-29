/**
 * ismChannels.ts — ★★ b98 THE ISM DECODER'S CHANNELS, NAMED (Stuart, 2026-11-28, Pi 500 V4L on ISM 868: "the ism band could
 * do with the frequency labels that the mini waterfall gets"). ONE source for both places they are drawn:
 *   • the map drawer's live waterfall (mapWfModel.ts wfModelIsm — web mapWf.ts, app MapMiniWaterfall.tsx);
 *   • the radio's own spectrum while ISM runs (ismChannelSignals → the known-signal label layer, knownSignals.ts labelLayout —
 *     web waterfall.ts _drawKnown, app WaterfallView.tsx), at each channel's exact frequency, following pan and zoom.
 * The list is the SERVER's — the ISM report's `lora.chs` [{hz, bw, net}] (vibe_ism_service.h, every running channel) —
 * never a copy of a band plan of our own. "Heard" comes from the same report's LoRa rows (each row's `freq` is the frame's
 * channel, `seen` the seconds since its last frame) and its public messages: nothing new is asked of the server.
 * Pure — no DOM, no React — so scripts/test_ism_channels.ts proves it.
 */
import type { KnownSignal } from './knownSignals';

/** The networks' names as the ISM list says them, and their short forms for a crowded view. */
export const ISM_NET_NAME: Readonly<Record<string, string>> = {
  meshcore: 'MeshCore', meshtastic: 'Meshtastic', lorawan: 'LoRaWAN', loraaprs: 'LoRa APRS', fanet: 'FANET', meshcom: 'MeshCom',
};
export const ISM_NET_SHORT: Readonly<Record<string, string>> = {
  meshcore: 'MC', meshtastic: 'MT', lorawan: 'LW', loraaprs: 'APRS', fanet: 'FN', meshcom: 'MCM',
};
/** A channel counts as HEARD for this long after a packet was decoded on it (s). */
export const ISM_HEARD_S = 60;
/** The report's LoRa device kinds (the clients' LORA_KINDS) — only these name a channel. */
const LORA_KINDS = new Set(['meshtastic', 'meshcore', 'lorawan', 'lora', 'loraaprs', 'meshcom', 'fanet']);
const DEF_BW = 125e3;

export interface IsmChannel {
  hz: number; bw: number; net: string;
  /** "MeshCore 868.163" — the full label; "MC 868.163" — short; "868.163" — the frequency alone */
  label: string; short: string; freq: string;
  /** a packet decoded on it in the last ISM_HEARD_S */
  heard: boolean;
  /** ★★ b100 THE MAP DRAWER'S NAME (Stuart 11-29, the Pi 500's 868 drawer: "it already shows the frequency span at the
   *  bottom so the labels just need to say lora ch1 meshcore ch1 etc"): the channel's number within its network, counted
   *  up the band (1-based), and "MeshCore Ch1" / "MC Ch1". The radio's own spectrum keeps the frequency (label / short). */
  ch: number; chLabel: string; chShort: string;
}
/** What is read from a report (the web's and the app's IsmReport both fit). */
export interface IsmChannelSource {
  lora?: { chs?: ReadonlyArray<{ hz: number; bw?: number; net?: string }> } | null;
  devices?: ReadonlyArray<{ kind: string; freq: number; seen: number }>;
  msgs?: ReadonlyArray<{ freq?: number; ago: number }>;
  /** ★★ b98-2 the list held over a report that came without one (ismChsHold) — read only when `lora.chs` is empty */
  heldChs?: ReadonlyArray<{ hz: number; bw?: number; net?: string }>;
}

const mhz3 = (hz: number) => (hz / 1e6).toFixed(3);

/** The running channels, sorted by frequency, each named and marked heard or not. [] = no list (an older server, no LoRa). */
export function ismChannels(r: IsmChannelSource | null | undefined): IsmChannel[] {
  const raw = (r?.lora?.chs?.length ? r.lora.chs : r?.heldChs ?? []).filter((c) => c && Number.isFinite(c.hz) && c.hz > 0);
  if (!raw.length) return [];
  const chs = raw.map((c) => ({ hz: c.hz, bw: c.bw && c.bw > 0 ? c.bw : DEF_BW, net: c.net ?? '' })).sort((a, b) => a.hz - b.hz);
  const heard = new Array<boolean>(chs.length).fill(false);
  /** the channel a frame at `hz` was on: the nearest whose passband holds it (a frame's offset is well inside half a width) */
  const mark = (hz: number | undefined) => {
    if (!(hz && hz > 0)) return;
    let best = -1, bd = Infinity;
    for (let i = 0; i < chs.length; i++) { const d = Math.abs(chs[i].hz - hz); if (d <= chs[i].bw / 2 && d < bd) { bd = d; best = i; } }
    if (best >= 0) heard[best] = true;
  };
  for (const d of r?.devices ?? []) if (LORA_KINDS.has(d.kind) && d.seen <= ISM_HEARD_S) mark(d.freq);
  for (const m of r?.msgs ?? []) if (m.ago <= ISM_HEARD_S) mark(m.freq);
  const perNet = new Map<string, number>();
  return chs.map((c, i) => {
    const f = mhz3(c.hz), name = ISM_NET_NAME[c.net] ?? 'LoRa', short = ISM_NET_SHORT[c.net] ?? 'LoRa';
    const ch = (perNet.get(name) ?? 0) + 1; perNet.set(name, ch);   // ★ by NAME: '' and 'lora' are both "LoRa"
    return { ...c, label: `${name} ${f}`, short: `${short} ${f}`, freq: f, heard: heard[i],
             ch, chLabel: `${name} Ch${ch}`, chShort: `${short} Ch${ch}` };
  });
}

/** The shorter forms a crowded view falls back to, in order (knownSignals.ts labelLayout `alts`). */
export function ismChannelAlts(c: IsmChannel): string[] { return [c.short, c.freq]; }
/** ★★ b100 the map drawer's shorter form when crowded: "MC Ch1" (the span under it says where the band is). */
export function ismChannelDrawerAlts(c: IsmChannel): string[] { return [c.chShort]; }

/** The channels as spectrum labels (sorted by hz): heard ones win a collision, display only (no tap, no decoder). */
export const ISM_PRIO_HEARD = 6, ISM_PRIO_QUIET = 5;
export function ismChannelSignals(r: IsmChannelSource | null | undefined): KnownSignal[] {
  return ismChannels(r).map((c) => ({
    hz: c.hz, lo: Math.round(c.hz - c.bw / 2), hi: Math.round(c.hz + c.bw / 2), label: c.label, alts: ismChannelAlts(c),
    dec: '', dialHz: c.hz, mode: 'usb', prio: c.heard ? ISM_PRIO_HEARD : ISM_PRIO_QUIET, src: 'ism',
    ism: { net: c.net, bw: c.bw, heard: c.heard },
  }));
}

/** A key that changes only when what is drawn changes (a channel added / gone / heard / quiet) — the callers rebuild the
 *  label list on a change of key, never on every report. */
export function ismChannelsKey(list: readonly KnownSignal[]): string {
  return list.map((s) => `${s.hz}:${s.ism?.net ?? ''}:${s.ism?.heard ? 1 : 0}`).join(',');
}

/** The spectrum labels plus the channels, one sorted list (null stays null when there are none). */
export function withIsmChannels(list: readonly KnownSignal[] | null, chs: readonly KnownSignal[]): KnownSignal[] | null {
  if (!chs.length) return list as KnownSignal[] | null;
  return [...(list ?? []), ...chs].sort((a, b) => a.hz - b.hz);
}

/* ★★ b98-2 THE CHANNEL LIST HELD THROUGH A DECODER RESTART (Stuart 11-29 10:56, Pi 500 V4L on ISM 868: "labels missing off
 * waterfall here even though they were there this morning"). The server's LoRa engine RESTARTS itself whenever its found-on-air
 * channels change (vibe_ism_service.h discoverStep → vibe_lora_service.h start(): stop() and join every lane, then build
 * again) — on a busy Pi that takes seconds, and every report sent meanwhile says lora_.running() false: NO `lora` section, NO
 * `chs`. Each such report took every channel label off the spectrum and the drawer, and changed the drawer waterfall's key,
 * which CLEARS ITS HISTORY (mapWf.ts "a retune breaks the history") — the drawer showed a few seconds of waterfall over a
 * black void, which read as an empty list. So: the last list the server sent stays for the SAME band at the SAME centre (a
 * typed frequency is another capture) for ISM_CHS_HOLD_MS after it was last sent. The server's list still rules: any report
 * that carries one replaces it at once; a different band, a typed frequency or ISM ending lets it go. */
export const ISM_CHS_HOLD_MS = 120_000;
export interface IsmChsHeld { band: string; centre: number; chs: ReadonlyArray<{ hz: number; bw?: number; net?: string }>; at: number }
export function ismChsHold<R extends IsmChannelSource & { band?: string; centre: number; custom?: number }>(
  held: IsmChsHeld | null, r: R, nowMs: number): { report: R; held: IsmChsHeld | null } {
  const band = r.band ?? '';
  if (r.lora?.chs?.length) return { report: r, held: { band, centre: r.centre, chs: r.lora.chs, at: nowMs } };
  if (!held || held.band !== band || held.centre !== r.centre || (r.custom ?? 0) > 0) return { report: r, held: null };
  if (nowMs - held.at > ISM_CHS_HOLD_MS) return { report: r, held };
  return { report: { ...r, heldChs: held.chs }, held };
}
