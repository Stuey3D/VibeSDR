/**
 * mapWfModel.ts — ★★★ V12 WHAT THE MAP DRAWER'S LIVE WATERFALL SHOWS (Stuart, 2026-11-27): the span, the markers and the
 * ident stamps for what the radio is doing now. One rule for both clients (the web's web/client/src/mapWf.ts draws it;
 * the app's port reads the same). Pure — no DOM — so scripts/test_map_wf.ts proves it.
 *
 *  • a single channel: a modest slice centred on the dial, ~5× the filter wide (12 kHz … 1.2 MHz), one marker + passband
 *  • a multichannel decoder (VDL2, ACARS): every channel the SERVER's table lists (hwinfo avdataBands[].chans) plus a
 *    margin, one labelled marker each ("Ch1 136.700") — never a frequency of our own
 *  • a scan (the VOR / ILS map): the radio's WHOLE window for this dwell, fresh at each step (`key` changes → the history
 *    breaks; Stuart reversed a band-wide composite — a 2 MHz step only leaves narrow smears); the stations heard in it,
 *    and each DECODED ident stamped into the history as it is read (never a listed ident: the list is never the judge)
 *  • NDB: the band the radio holds, each beacon whose ident was decoded on air, stamped likewise
 */

export interface MapWfMark {
  hz: number;
  /** "VDL2 Ch1 136.700", "DTY 116.40", "NFM 145.500"; '' = a faint line only */
  label: string;
  /** bright (the channel being dwelt on / tuned now) or faint */
  active?: boolean;
  /** the passband, shaded (single-channel modes) */
  loHz?: number;
  hiHz?: number;
  /** ★★ b98 shorter forms for a crowded drawer, longest first ("MC 868.163", "868.163"); absent = mapWfShortLabel's */
  alts?: readonly string[];
}
export interface MapWfModel {
  lo: number;
  hi: number;
  marks: MapWfMark[];
  /** changes when a scan retunes (its window): the history breaks */
  key: string;
  /** the drawer's bottom bar in words */
  info: string;
  /** decoded idents to stamp into the history now, at their frequency */
  stamps: Array<{ hz: number; text: string }>;
}
/** A station's last ident reading, so only a NEW reading is stamped. Kept by the caller, fresh each time the view opens. */
export type WfSeen = Map<string, string>;

import { ismChannels, ismChannelDrawerAlts, type IsmChannelSource } from './ismChannels';
import { labelLayout, type KnownSignal } from './knownSignals';

const mhz3 = (hz: number) => (hz / 1e6).toFixed(3);

function noter(seen: WfSeen, prime: boolean, stamps: MapWfModel['stamps']) {
  return (key: string, sig: string, hz: number, text: string) => {
    if (seen.get(key) === sig) return;
    seen.set(key, sig);
    if (!prime && text) stamps.push({ hz, text });   // ★ prime: what was read before the view opened is not "now"
  };
}

export interface WfVorBeacon { hz: number; ident: string; reads: number; votes: number; last: number; fresh: boolean }
export interface WfVorReport { now: number; window: number; windows: number; wins: Array<[number, number]>; wlo: number; whi: number; dwell: number; beacons: WfVorBeacon[] }
/** ★★ b100 a station this server has LOGGED (the gallery's VOR day cards — storedLayers.ts GalPos, id "IDENT/khz"). */
export interface WfVorLearnt { id: string; mhz: number | null }
/* ★★ b100 (Stuart 11-29: "on stuff without defined channels then show the frequency such as vor/ils and then show learnt vor
 *  stations on the waterfall after we have logged them"): VOR / ILS has no channel numbers, so its labels keep the frequency —
 *  a beacon heard but not yet identified says its frequency ("113.90") instead of nothing, and a station the gallery has
 *  logged on a channel in this window is labelled from the log ("DTY 116.40", quiet) until this run reads it again. */
export function wfModelVor(r: WfVorReport, seen: WfSeen, prime: boolean, learnt: readonly WfVorLearnt[] = []): MapWfModel {
  const stamps: MapWfModel['stamps'] = [], note = noter(seen, prime, stamps);
  const w = r.wins[r.window];
  const lo = w ? w[0] : r.wlo, hi = w ? w[1] : r.whi;
  const marks: MapWfMark[] = [];
  const f2 = (hz: number) => (hz / 1e6).toFixed(2);
  const logged = new Map<number, string>();   // kHz → the logged ident (the newest card's first: storedMerge's order)
  for (const l of learnt) {
    const ident = String(l.id ?? '').split('/')[0], khz = l.mhz && l.mhz > 0 ? Math.round(l.mhz * 1000) : 0;
    if (ident && khz && !logged.has(khz)) logged.set(khz, ident);
  }
  const named = new Set<number>();
  for (const b of r.beacons) {
    if (b.hz < lo || b.hz > hi) continue;
    const khz = Math.round(b.hz / 1000), ident = b.ident || logged.get(khz) || '';
    marks.push({ hz: b.hz, label: ident ? `${ident} ${f2(b.hz)}` : f2(b.hz), active: b.fresh && r.now - b.last < Math.max(5, r.dwell) });
    named.add(khz);
    if (b.ident) note(`vor${b.hz}`, `${b.ident}|${b.reads}|${b.votes}|${b.last}`, b.hz, b.ident);
  }
  for (const [khz, ident] of logged) {
    const hz = khz * 1000;
    if (named.has(khz) || hz < lo || hz > hi) continue;
    marks.push({ hz, label: `${ident} ${f2(hz)}`, active: false });
  }
  marks.sort((a, b) => a.hz - b.hz);
  return { lo, hi, marks, key: `vor${r.window}|${lo}`, stamps,
           info: `VOR / ILS · window ${r.window + 1} of ${r.windows || r.wins.length || 1} · ${(lo / 1e6).toFixed(2)}–${(hi / 1e6).toFixed(2)} MHz` };
}

export interface WfNdbBeacon { id: number; hz: number; ident: string; active: boolean; lastId: number }
export interface WfNdbReport { centre: number; lo: number; hi: number; identified: number; beacons: WfNdbBeacon[] }
export function wfModelNdb(r: WfNdbReport, seen: WfSeen, prime: boolean): MapWfModel {
  const stamps: MapWfModel['stamps'] = [], note = noter(seen, prime, stamps);
  const marks: MapWfMark[] = [];
  for (const b of r.beacons) {
    marks.push({ hz: b.hz, label: b.ident ? `${b.ident} ${(b.hz / 1e3).toFixed(1)}` : '', active: b.active });
    if (b.ident) note(`ndb${b.id}`, `${b.ident}|${b.lastId}`, b.hz, b.ident);
  }
  return { lo: r.lo, hi: r.hi, marks, key: `ndb${Math.round(r.centre)}`, stamps,
           info: `NDB · ${(r.lo / 1e3).toFixed(0)}–${(r.hi / 1e3).toFixed(0)} kHz · ${r.identified} identified` };
}

/** The datalink band (hwinfo avdataBands[]): null when the server lists no channels (an older server) — the dial's slice then. */
/** ★★★ beta97 (Stuart, build 587: the VDL2 map's waterfall said "USB 136.863 MHz · 13 kHz shown" with one marker) the live
 *  band from the report — by its id, else its name, else the band whose channels hold the report's frequency — so the drawer
 *  fits the DECODER's channels, never the dial's passband. */
export function avBandFor<B extends { id: string; name: string; hz?: number; chLo?: number; chHi?: number; chans?: number[] }>(bands: readonly B[] | undefined, rep: { band: string; bandName?: string; hz?: number } | null | undefined): B | undefined {
  if (!bands?.length || !rep) return undefined;
  return bands.find((b) => b.id === rep.band)
    ?? (rep.bandName ? bands.find((b) => b.name === rep.bandName) : undefined)
    ?? (rep.hz ? bands.find((b) => (b.chans?.includes(rep.hz!)) || (b.chLo != null && b.chHi != null && rep.hz! >= b.chLo - 1 && rep.hz! <= b.chHi + 1) || b.hz === rep.hz) : undefined);
}
export function wfModelChannels(band: { id: string; name: string; chans?: number[]; chLo?: number; chHi?: number; channels?: number }): MapWfModel | null {
  // ★ an older server's band has no channel list: its first / last channel and the count make the even grid it decodes
  const grid = !band.chans?.length && band.chLo && band.chHi && (band.channels ?? 0) >= 2
    ? Array.from({ length: band.channels! }, (_, i) => Math.round(band.chLo! + ((band.chHi! - band.chLo!) * i) / (band.channels! - 1))) : null;
  const ch = (band.chans?.length ? band.chans : grid ?? []).filter((c) => c > 0).sort((p, q) => p - q);
  if (!ch.length) return null;
  const a = ch[0], z = ch[ch.length - 1], pad = Math.max(25e3, (z - a) * 0.08);
  // ★ the combined band holds both sets: each channel named by its own kind (VDL2 lives at 136 MHz and up)
  const combined = /\+|&/.test(band.name) || band.id === 'both';
  const kind = (hz: number) => (combined ? (hz >= 136e6 ? 'VDL2' : 'ACARS') : band.name);
  const n = new Map<string, number>();
  // ★ Stuart 16:11: the bar already says "VDL2 · 12 channels" — a label is "Ch1 136.700"; only the combined band names its kind
  const marks = ch.map((hz) => { const k = kind(hz), i = (n.get(k) ?? 0) + 1; n.set(k, i); return { hz, label: `${combined ? k + ' ' : ''}Ch${i} ${mhz3(hz)}`, active: true }; });
  return { lo: a - pad, hi: z + pad, marks, key: `ch${band.id}`, stamps: [],
           info: `${band.name} · ${ch.length} channel${ch.length === 1 ? '' : 's'} · ${mhz3(a)}–${mhz3(z)} MHz` };
}

/** ★★★ beta97 hotfix (Stuart, the MeshCore map at 868.600: the waterfall was the dial's "USB 868.600 · 13 kHz" — four flat
 *  bins of a 2.4 MHz capture): ISM / LoRa fits the DECODER's channels — the report's `lora.chs` (each running channel's centre,
 *  width and network; beta97 hotfix server) with one labelled marker each; an older server (no list): the capture it
 *  decodes (centre ± rate / 2), never the dial's passband. */
/* ★★ b98 the channels, their names and "heard" come from ismChannels.ts — the SAME list the radio's own spectrum labels
 *  while ISM runs (one source of truth). A channel a packet was decoded on in the last minute is the bright ("active") one. */
export function wfModelIsm(r: IsmChannelSource & { band?: string; bandName?: string; centre: number; rate?: number }): MapWfModel | null {
  const chs = ismChannels(r);
  if (chs.length) {
    const lo0 = Math.min(...chs.map((c) => c.hz - c.bw / 2)), hi0 = Math.max(...chs.map((c) => c.hz + c.bw / 2));
    const pad = Math.max(25e3, (hi0 - lo0) * 0.08);
    /* ★★ b100 "MeshCore Ch1", "LoRa Ch2" — no frequencies: the span under the drawer says where the band is (Stuart 11-29) */
    const marks = chs.map((c) => ({ hz: c.hz, label: c.chLabel, alts: ismChannelDrawerAlts(c), active: c.heard, loHz: c.hz - c.bw / 2, hiHz: c.hz + c.bw / 2 }));
    /* ★★ b98-2 keyed on the SPAN, never on how many channels: a found channel coming or going inside the span is a marker,
     *  not a retune — the key's change clears the history (mapWf.ts), and the count changing cleared it every few seconds */
    return { lo: lo0 - pad, hi: hi0 + pad, marks, key: `ism${r.band ?? ''}:${Math.round(lo0 - pad)}-${Math.round(hi0 + pad)}`, stamps: [],
             info: `${r.bandName ?? 'ISM'} · ${chs.length} LoRa channel${chs.length === 1 ? '' : 's'} · ${mhz3(lo0)}–${mhz3(hi0)} MHz` };
  }
  if (!(r.centre > 0) || !(r.rate && r.rate > 0)) return null;
  const half = r.rate / 2;
  return { lo: r.centre - half, hi: r.centre + half, marks: [], key: `ism${r.band ?? ''}`, stamps: [],
           info: `${r.bandName ?? 'ISM'} · ${mhz3(r.centre - half)}–${mhz3(r.centre + half)} MHz (the capture)` };
}

/** A label's short form when crowded: "Ch12 136.975" → "12", "DTY 116.40" → "DTY". */
export function mapWfShortLabel(l: string): string { const t = l.split(' ')[0] || l; return /^Ch\d+$/.test(t) ? t.slice(2) : t; }

/** ★★ b98 THE DRAWER'S LABELS, LAID OUT (Stuart 11-28, the MESH map: "FAI LoRaWAN", "MeshCor|Meshtastic", "Me Mesh
 *  MeshCore" — labels over labels). The SAME rule as the radio's spectrum labels (knownSignals.ts labelLayout): each box
 *  centred on its channel (moved inward at an edge, still over its own channel), stacked onto the first of `rows` rows
 *  where it overlaps nothing and crosses no other label's line; only then its shorter forms (`alts`, else
 *  mapWfShortLabel's); a label with no room even so is left off — its line stays. Never two boxes overlapping, never one
 *  past the panel's edge. Row 0 is the TOP row (the drawer's lines run DOWN to the waterfall — labelLayout's line rule
 *  read the other way up holds the same). `measure(text)` = the box's width in the caller's px; the bright ("active")
 *  channels are placed first, then the nearer the middle. */
export interface MapWfPlaced { mark: MapWfMark; x: number; lx: number; w: number; row: number; text: string }
export const MWF_LABEL_ROWS = 3;
export function mapWfLabelLayout(marks: readonly MapWfMark[], lo: number, hi: number, width: number,
                                 measure: (text: string) => number, rows = MWF_LABEL_ROWS, gap = 4): MapWfPlaced[] {
  if (!(hi > lo) || !(width > 0)) return [];
  const by = new Map<KnownSignal, MapWfMark>();
  const sigs: KnownSignal[] = [];
  for (const m of marks) {
    if (!m.label || m.hz < lo || m.hz > hi) continue;
    const short = mapWfShortLabel(m.label);
    const alts = m.alts ?? (short && short !== m.label ? [short] : []);
    const s: KnownSignal = { hz: m.hz, label: m.label, alts, dec: '', dialHz: m.hz, mode: '', prio: m.active ? 1 : 0, src: 'table' };
    by.set(s, m); sigs.push(s);
  }
  if (!sigs.length) return [];
  sigs.sort((a, b) => a.hz - b.hz);
  return labelLayout(sigs, lo, hi - lo, width, measure, (lo + hi) / 2, [], 0, rows, gap, sigs.length)
    .map((p) => ({ mark: by.get(p.sig)!, x: p.x, lx: p.lx, w: p.w, row: p.row, text: p.lines ? p.lines[0] : p.sig.label }))
    .sort((a, b) => a.x - b.x);
}

export const WF_SPAN_MIN = 12e3, WF_SPAN_MAX = 1.2e6, WF_SPAN_X = 5;
/** `minSpan` (beta97 hotfix): never narrower than this — the caller passes 16 of the radio's spectrum bins, so a slice of
 *  a wide capture is never a few flat bins drawn as blocks (the MeshCore map's "USB 868.600 · 13 kHz"). */
export function wfModelVfo(v: { frequency: number; mode: string; bandwidthLow: number; bandwidthHigh: number }, minSpan = 0): MapWfModel {
  const pbLo = v.frequency + v.bandwidthLow, pbHi = v.frequency + v.bandwidthHigh;
  const bw = Math.max(500, pbHi - pbLo);
  const span = Math.max(WF_SPAN_MIN, Math.min(WF_SPAN_MAX, bw * WF_SPAN_X), minSpan > 0 ? minSpan : 0);
  const mode = String(v.mode || '').toUpperCase();
  return { lo: v.frequency - span / 2, hi: v.frequency + span / 2, key: 'vfo', stamps: [],
           marks: [{ hz: v.frequency, label: `${mode} ${mhz3(v.frequency)}`, active: true, loHz: pbLo, hiHz: pbHi }],
           info: `${mode} ${mhz3(v.frequency)} MHz · ${span >= 1e6 ? (span / 1e6).toFixed(1) + ' MHz' : Math.round(span / 1e3) + ' kHz'} shown` };
}
