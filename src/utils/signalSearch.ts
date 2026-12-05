/**
 * signalSearch.ts — ★★★ b101 SEARCH THE KNOWN SIGNALS, WITH PARAMETERS. ONE pure module for the app's frequency card
 * (FreqModal.tsx) and the web client's (main.ts initSearch). Tested by scripts/test_signal_search.ts.
 *
 * ★★★ THE ASK (Mac Ha, Discord 12-05, about the labels on the spectrum — "NAT · Shanwick", "WEFAX · Northwood"…):
 *     "what are these labels, where do they come from? Is it possible to search them, say all WEFAX, then just click in
 *     the list to tune? I tried to add bookmarks, but they show as duplicates to those". Stuart: "can we also add some
 *     parameters to the search please".
 *  • WHAT IS SEARCHED (buildSignalIndex): the curated table (knownSignals.ts KNOWN_SIGNALS — DWD, Northwood, NAVTEX,
 *    DSC, VOLMET, HFGCS, NAT, time stations, the FT8/WSPR… dials), EVERY EiBi utility row (on air now or not — the row
 *    says which), EiBi's broadcasts, and the bookmarks (yours, the server's saved and learnt).
 *  • ONE ROW A SIGNAL: an EiBi row on a curated signal adds its schedule to it; a bookmark on a known signal is that
 *    signal marked ★ with the bookmark's name (knownSignals.ts mergeBookmarkLabels — the spectrum shows one label too).
 *  • A ROW TAPS AS ITS LABEL DOES: `sig` is a KnownSignal, handed to the callers' own label tap (SDRScreen onKnownTap /
 *    main.ts knownTap — knownTapPlan: the dial, the mode, the decoder with its published preset). A plain bookmark or a
 *    broadcast carries its original row (`row`) so the caller can tune it the way its own list does (passband, DAB).
 *  • PARAMETERS: a TYPE (chips, or a word typed: "wefax", "mode:navtex"), a BAND (chips, or "4-9 MHz", "40m", "8.4M"),
 *    ON AIR NOW (EiBi's schedule), and free text over name, station, frequency, ITU and notes. NEVER what this radio
 *    cannot tune: the caller passes what it reaches (the locked window, the owner's ranges, the hardware's).
 *  • PLAIN vs PARAMETERS (isPlainFilter): text alone keeps the card's old list (stations, bookmarks, band plan) and adds
 *    the known signals that match above it; once any parameter is set, this module's list is the whole answer.
 */
import { KNOWN_SIGNALS, eibiClass, eibiOnAir, eibiSignal, knownIndexAt, PRIO_EIBI, PRIO_PERSONAL, PRIO_SERVER, PRIO_LEARNT,
         bookmarkLabel, isLearntFm, type KnownSignal, type BookmarkRow } from './knownSignals.ts';

export type SigKind = 'wefax' | 'rtty' | 'navtex' | 'dsc' | 'voice' | 'hfdl' | 'cw' | 'time' | 'digi' | 'broadcast' | 'bookmark';

/** The type chips, in the order drawn and the order results are grouped in. */
export const SIG_KINDS: readonly { k: SigKind; label: string }[] = [
  { k: 'wefax', label: 'WEFAX' }, { k: 'rtty', label: 'RTTY' }, { k: 'navtex', label: 'NAVTEX' }, { k: 'dsc', label: 'DSC' },
  { k: 'voice', label: 'Voice' }, { k: 'hfdl', label: 'HFDL' }, { k: 'cw', label: 'CW' }, { k: 'time', label: 'Time' },
  { k: 'digi', label: 'FT8 · digi' }, { k: 'broadcast', label: 'Broadcast' }, { k: 'bookmark', label: '★ Bookmarks' },
];
const KIND_ORDER: Record<SigKind, number> = Object.fromEntries(SIG_KINDS.map((c, i) => [c.k, i])) as Record<SigKind, number>;
/** The short tag a result row shows for its type. */
export const SIG_KIND_TAG: Record<SigKind, string> = {
  wefax: 'WEFAX', rtty: 'RTTY', navtex: 'NAVTEX', dsc: 'DSC', voice: 'VOICE', hfdl: 'HFDL', cw: 'CW', time: 'TIME',
  digi: 'DIGI', broadcast: 'BC', bookmark: '★',
};
/** Words that mean a type when typed on their own, or after "mode:" / "type:" / "kind:" / "dec:". */
const KIND_WORDS: Record<string, SigKind> = {
  wefax: 'wefax', fax: 'wefax', weatherfax: 'wefax', meteofax: 'wefax', hf_fax: 'wefax',
  rtty: 'rtty', teletype: 'rtty', fsk: 'rtty', navtex: 'navtex', dsc: 'dsc',
  voice: 'voice', volmet: 'voice', ssb: 'voice', hfdl: 'hfdl', acars: 'hfdl', cw: 'cw', morse: 'cw',
  time: 'time', clock: 'time', digi: 'digi', digital: 'digi', spots: 'digi',
  broadcast: 'broadcast', broadcasts: 'broadcast', bc: 'broadcast', swbc: 'broadcast',
  bookmark: 'bookmark', bookmarks: 'bookmark', bm: 'bookmark', '★': 'bookmark', fav: 'bookmark', favourites: 'bookmark',
};
/** ★ "volmet" as a TYPE would also list HFGCS and NAT, so a typed "volmet" is text (it matches the VOLMET labels), and
 *  only "voice" / "mode:volmet" mean the type. Same for "ssb". */
const TEXT_TOO = new Set(['volmet', 'ssb']);

/** The band chips: HF in the slices utility stations cluster in, and VHF/UHF as one. Only those this radio reaches show. */
export const SEARCH_BANDS: readonly { id: string; label: string; lo: number; hi: number }[] = [
  { id: 'lfmf', label: 'LF · MF', lo: 0, hi: 3e6 },
  { id: '3-5', label: '3–5', lo: 3e6, hi: 5e6 }, { id: '5-8', label: '5–8', lo: 5e6, hi: 8e6 },
  { id: '8-11', label: '8–11', lo: 8e6, hi: 11e6 }, { id: '11-15', label: '11–15', lo: 11e6, hi: 15e6 },
  { id: '15-22', label: '15–22', lo: 15e6, hi: 22e6 }, { id: '22-30', label: '22–30', lo: 22e6, hi: 30e6 },
  { id: 'vu', label: 'VHF · UHF', lo: 30e6, hi: 6e9 },
];
/** Amateur bands by metres ("40m") — a typed band. */
const HAM_M: Record<string, [number, number]> = {
  '2200': [135.7e3, 137.8e3], '630': [472e3, 479e3], '160': [1.8e6, 2.0e6], '80': [3.5e6, 4.0e6], '60': [5.25e6, 5.45e6],
  '40': [7.0e6, 7.3e6], '30': [10.1e6, 10.15e6], '20': [14.0e6, 14.35e6], '17': [18.068e6, 18.168e6], '15': [21.0e6, 21.45e6],
  '12': [24.89e6, 24.99e6], '10': [28.0e6, 29.7e6], '6': [50e6, 54e6], '4': [70e6, 70.5e6], '2': [144e6, 148e6],
};

/** The list's cap — the "N of M" line says when it bites (never a silent truncation). */
export const SIGNAL_SEARCH_LIMIT = 200;
/** ★ What the labels are, said where they are searched (Mac Ha: "what are these labels, where do they come from?"). */
export const KNOWN_SEARCH_HINT = 'Known signals: well-known utility stations and EiBi\'s schedule — tap to tune and open the right decoder.';
/** The typed shortcuts, for the hint under the chips. */
export const SIGNAL_SEARCH_SYNTAX = 'Try “wefax 4-9 MHz”, “rtty dwd”, “mode:navtex”, “8.4M”, “40m” or “on air”.';

export type ReachRanges = readonly (readonly [number, number])[] | null | undefined;

export interface SigEntry {
  kind: SigKind;
  /** Tap target — the label's own KnownSignal (dial, mode, decoder, preset). */
  sig: KnownSignal;
  /** The frequency the row shows: the PUBLISHED one (a fax / teletype / NAVTEX / DSC carrier; a voice, HFDL, digital or
   *  broadcast dial). The tap tunes `sig.dialHz`. */
  hz: number;
  /** The row's name: a bookmark's own (★), else the label ("WEFAX · Northwood") or the broadcaster. */
  name: string;
  /** A second line: EiBi's full station name, the label a bookmark sits on, a group / notes. */
  detail?: string;
  /** ★ a bookmark sits on this known signal (or IS the row). */
  star?: boolean;
  /** EiBi's word on now: true on air, false off air, null = no schedule known (the curated table). */
  onAir: boolean | null;
  /** EiBi's times ("0600-0800"), where known. */
  sched?: string;
  /** EiBi transmitter-country code, where known. */
  itu?: string;
  /** The original bookmark / station row (bookmarks and broadcasts) — the caller's own tune path takes it. */
  row?: unknown;
  /** Lower-case text the free text matches. */
  hay: string;
}

export interface SignalIndex {
  entries: SigEntry[];
  /** Bookmark frequencies merged into a known signal's row (★) — the card's old list drops those rows. */
  starHz: Set<number>;
}

/** A schedule / station row as either client holds it (stations.ts ServerBookmark, web search.ts ServerStation). */
export interface StationRow { name: string; frequency: number; mode?: string; comment?: string; source?: string;
                              group?: string; itu?: string; flag?: string; manual?: boolean; repeater?: boolean; }

const CARRIER: ReadonlySet<SigKind> = new Set<SigKind>(['wefax', 'rtty', 'navtex', 'dsc']);
function kindOf(s: KnownSignal): SigKind {
  switch (s.dec) {
    case 'wefax': case 'rtty': case 'navtex': case 'dsc': case 'hfdl': case 'cw': case 'time': return s.dec;
    case 'spots': return 'digi';
    default: return s.src === 'personal' || s.src === 'server' || s.src === 'learnt' ? 'bookmark' : 'voice';
  }
}
const pubHz = (k: SigKind, s: KnownSignal) => (CARRIER.has(k) ? s.hz : s.dialHz);
const SCHED_RE = /(\d{4})-(\d{4})/;

/** "4610 kHz", "2618.5 kHz", "10100.8 kHz" below 30 MHz; "144.174 MHz" above. */
export function fmtSigHz(hz: number): string {
  if (hz < 30e6) return `${String(+(hz / 1e3).toFixed(1))} kHz`;
  return `${(hz / 1e6).toFixed(3)} MHz`;
}
function hayOf(...parts: (string | number | undefined | null)[]): string {
  return parts.filter((p) => p !== undefined && p !== null && p !== '').map(String).join(' ').toLowerCase();
}
function freqHay(hz: number): string {
  const k = +(hz / 1e3).toFixed(1), m = +(hz / 1e6).toFixed(4);
  return `${k} ${k}k ${k}khz ${m} ${m}m ${m}mhz`;
}

export interface IndexInput {
  /** The curated table (default KNOWN_SIGNALS). */
  curated?: readonly KnownSignal[];
  /** Every schedule row (EiBi) the client holds — on air or not, utility and broadcast. */
  stations?: readonly StationRow[];
  /** The user's own bookmarks for this server, and the server's list (saved, learnt). */
  personal?: readonly BookmarkRow[];
  server?: readonly (BookmarkRow & StationRow)[];
  /** True where the server's unmarked rows are the owner's (bookmarkSignals' rule — not an UberSDR's mixed list). */
  unmarkedIsSaved?: boolean;
  /** Minutes past 00:00 UTC. */
  nowMin: number;
}

/** Build the searchable list. Cheap enough to rebuild when its inputs change (≈ the EiBi row count); callers memoise. */
export function buildSignalIndex(inp: IndexInput): SignalIndex {
  const curated = inp.curated ?? KNOWN_SIGNALS;
  const known: { sig: KnownSignal; onAir: boolean | null; sched: string[]; station: string[]; itu?: string }[] =
    curated.map((sig) => ({ sig, onAir: null, sched: [], station: [] }));
  const broadcasts = new Map<string, { row: StationRow; onAir: boolean; sched: string[] }>();
  for (const r of inp.stations ?? []) {
    if (!r || !(r.frequency > 0) || !Number.isFinite(r.frequency)) continue;
    if (r.source === 'user' || r.source === 'server') continue;          // a bookmark, not the schedule
    const air = eibiOnAir(r.comment, inp.nowMin);
    const t = SCHED_RE.exec(r.comment || '')?.[0];
    if (eibiClass(r)) {
      const sig = eibiSignal({ ...r, source: 'eibi' });
      if (!sig) continue;
      // ★ one row a signal: an EiBi row within 1 kHz of a curated one, or of an earlier EiBi one of the same kind, joins it
      const kind = sig.label.split(' · ')[0];
      let at = -1;
      for (let i = 0; i < known.length; i++) {
        const k = known[i].sig;
        if (Math.abs(k.hz - sig.hz) <= 1000 && (k.src === 'table' || k.label.startsWith(kind))) { at = i; break; }
      }
      if (at < 0) { known.push({ sig, onAir: air, sched: [], station: [], itu: r.itu }); at = known.length - 1; }
      else known[at].onAir = (known[at].onAir === true) || air;
      if (t && !known[at].sched.includes(t)) known[at].sched.push(t);
      if (r.name && !known[at].station.includes(r.name)) known[at].station.push(r.name);
      if (!known[at].itu && r.itu) known[at].itu = r.itu;
      continue;
    }
    const key = `${Math.round(r.frequency)}|${(r.name || '').toLowerCase()}`;
    const b = broadcasts.get(key);
    if (b) { b.onAir = b.onAir || air; if (t && !b.sched.includes(t)) b.sched.push(t); }
    else broadcasts.set(key, { row: r, onAir: air, sched: t ? [t] : [] });
  }

  // ★ the bookmarks: personal > server saved > learnt; one a frequency (bookmarkSignals' rule), the full name kept
  type Bm = { row: BookmarkRow; prio: number; src: 'personal' | 'server' | 'learnt' };
  const bms: Bm[] = [];
  for (const b of inp.personal ?? []) bms.push({ row: b, prio: PRIO_PERSONAL, src: 'personal' });
  for (const b of inp.server ?? []) {
    if (b.source === 'eibi' || b.repeater) continue;
    if (b.manual === true || (b.manual === undefined && inp.unmarkedIsSaved)) bms.push({ row: b, prio: PRIO_SERVER, src: 'server' });
    else if (isLearntFm(b)) bms.push({ row: b, prio: PRIO_LEARNT, src: 'learnt' });
  }
  bms.sort((a, b) => b.prio - a.prio);
  const entries: SigEntry[] = [];
  const starHz = new Set<number>();
  const starred = new Map<number, Bm>();
  const kept: Bm[] = [];
  const knownSigs = known.map((k) => k.sig);
  for (const b of bms) {
    const f = b.row.frequency;
    if (!(f > 0) || !Number.isFinite(f) || !String(b.row.name || '').trim()) continue;
    const i = knownIndexAt(knownSigs, f);
    if (i >= 0) {
      starHz.add(f);
      if (!starred.has(i)) starred.set(i, b);
      continue;
    }
    if (kept.some((o) => Math.abs(o.row.frequency - f) <= 1000)) continue;
    kept.push(b);
  }

  known.forEach((k, i) => {
    const kind = kindOf(k.sig);
    const bm = starred.get(i);
    const hz = pubHz(kind, k.sig);
    const station = k.station.join(' / ');
    const name = bm ? String(bm.row.name).trim() : k.sig.label;
    const sig: KnownSignal = bm ? { ...k.sig, label: bookmarkLabel(bm.row.name), bm: { name: bookmarkLabel(bm.row.name), src: bm.src } } : k.sig;
    entries.push({
      kind, sig, hz, name, star: !!bm,
      detail: bm ? k.sig.label : station && station !== name ? station : undefined,
      onAir: k.onAir, sched: k.sched.length ? k.sched.join(', ') : undefined, itu: k.itu,
      hay: hayOf(name, k.sig.label, station, k.itu, SIG_KIND_TAG[kind], kind, k.sig.mode, freqHay(hz), freqHay(k.sig.dialHz),
                 bm ? '★ bookmark' : ''),
    });
  });
  for (const b of kept) {
    const r = b.row as BookmarkRow & StationRow;
    const f = Math.round(r.frequency);
    const mode = String(r.mode || 'am').toLowerCase();
    const sig: KnownSignal = { hz: f, dialHz: f, label: bookmarkLabel(r.name), dec: '', mode, prio: b.prio, src: b.src };
    entries.push({ kind: 'bookmark', sig, hz: f, name: String(r.name).trim(), star: true, onAir: null, row: r,
                   detail: r.group || r.comment || undefined,
                   hay: hayOf(r.name, r.group, r.comment, mode, 'bookmark ★', freqHay(f)) });
  }
  for (const { row: r, onAir, sched } of broadcasts.values()) {
    const f = Math.round(r.frequency);
    const mode = String(r.mode || 'am').toLowerCase();
    const sig: KnownSignal = { hz: f, dialHz: f, label: r.name, dec: '', mode, prio: PRIO_EIBI, src: 'eibi' };
    entries.push({ kind: 'broadcast', sig, hz: f, name: String(r.name || '').trim(), onAir, row: r,
                   sched: sched.length ? sched.join(', ') : undefined, itu: r.itu, detail: r.group || undefined,
                   hay: hayOf(r.name, r.group, r.comment, r.itu, 'broadcast', mode, freqHay(f)) });
  }
  return { entries, starHz };
}

// ── The query ─────────────────────────────────────────────────────────────────────────────────────────────────────────
export type CardUnit = 'hz' | 'khz' | 'mhz';
export interface ParsedQuery {
  /** Free text left after the parameters came out (lower case, AND of its words). */
  text: string;
  kinds: SigKind[];
  /** A range typed ("4-9 MHz", "40m"). */
  lo?: number; hi?: number;
  /** A single frequency typed ("8.4M", "4610") and the window it means (± half its last digit, ≥ 2 kHz). */
  hz?: number; win?: number;
  onAir: boolean;
}

const UNIT = '(hz|khz|k|mhz|m|ghz|g)';
function unitMul(u: string | undefined): number | null {
  if (!u) return null;
  const s = u.toLowerCase();
  if (s === 'hz') return 1;
  if (s.startsWith('k')) return 1e3;
  if (s.startsWith('m')) return 1e6;
  if (s.startsWith('g')) return 1e9;
  return null;
}
/** A bare number's unit: the card's MHz takes anything under 2000 ("144"); its kHz takes 30 and up ("8040"); otherwise
 *  the ham's guess (under 30 = MHz, under 30 000 = kHz, else Hz) — "4-9" is MHz and "4610" kHz whatever the card shows. */
function guessMul(n: number, card?: CardUnit): number {
  if (card === 'mhz' && n < 2000) return 1e6;
  if (card === 'khz' && n >= 30 && n < 30e6) return 1e3;
  return n < 30 ? 1e6 : n < 30000 ? 1e3 : 1;
}
const num = (s: string) => parseFloat(s.replace(',', '.'));

/** Parse the box. Forgiving: anything it does not understand is text. */
export function parseSignalQuery(raw: string, card?: CardUnit): ParsedQuery {
  const out: ParsedQuery = { text: '', kinds: [], onAir: false };
  let q = ` ${String(raw || '').trim()} `;
  // ON AIR NOW
  q = q.replace(/\s(on[\s-]?air(\s+now)?|onair|live|now)(?=\s)/gi, () => { out.onAir = true; return ' '; });
  // a RANGE: "4-9 MHz", "4–9MHz", "4000 to 9000 kHz", "4..9"
  const rg = new RegExp(`\\s(\\d+(?:[.,]\\d+)?)\\s*${UNIT}?\\s*(?:-|–|—|\\.\\.|to)\\s*(\\d+(?:[.,]\\d+)?)\\s*${UNIT}?(?=\\s)`, 'i');
  q = q.replace(rg, (_m, a: string, ua: string | undefined, b: string, ub: string | undefined) => {
    const A = num(a), B = num(b);
    const mb = unitMul(ub) ?? unitMul(ua) ?? guessMul(Math.max(A, B), card);
    const ma = unitMul(ua) ?? mb;
    const lo = A * ma, hi = B * mb;
    out.lo = Math.round(Math.min(lo, hi)); out.hi = Math.round(Math.max(lo, hi));
    return ' ';
  });
  // a HAM BAND by metres: "40m", "20 m" (lower-case m, a whole number that is a band)
  q = q.replace(/\s(\d{1,4})\s?m(?=\s)/g, (m, d: string) => {
    const b = HAM_M[d];
    if (!b || out.lo !== undefined) return m;
    out.lo = b[0]; out.hi = b[1];
    return ' ';
  });
  const words = q.trim().split(/\s+/).filter(Boolean);
  const text: string[] = [];
  for (let i = 0; i < words.length; i++) {
    const w = words[i];
    const lw = w.toLowerCase();
    // "mode:navtex", "type:wefax", "band:40m"
    const kv = /^(mode|type|kind|dec|decoder|band):(.+)$/i.exec(w);
    if (kv) {
      const key = kv[1].toLowerCase(), val = kv[2].toLowerCase();
      if (key === 'band') {
        const b = HAM_M[val.replace(/m$/, '')] ?? (() => { const c = SEARCH_BANDS.find((x) => x.id === val); return c ? [c.lo, c.hi] as [number, number] : undefined; })();
        if (b) { out.lo = b[0]; out.hi = b[1]; continue; }
      } else if (KIND_WORDS[val]) { if (!out.kinds.includes(KIND_WORDS[val])) out.kinds.push(KIND_WORDS[val]); continue; }
      text.push(lw); continue;
    }
    if (KIND_WORDS[lw] && !TEXT_TOO.has(lw)) { if (!out.kinds.includes(KIND_WORDS[lw])) out.kinds.push(KIND_WORDS[lw]); continue; }
    // a FREQUENCY: "8.4M", "4610", "14.074 MHz", "7150k"
    const fm = new RegExp(`^(\\d+(?:[.,]\\d+)?)${UNIT}?$`, 'i').exec(w);
    let unitWord: string | undefined;
    if (fm && !fm[2] && i + 1 < words.length && new RegExp(`^${UNIT}$`, 'i').test(words[i + 1])) { unitWord = words[i + 1]; i++; }
    if (fm && out.hz === undefined) {
      const n = num(fm[1]);
      const mul = unitMul(fm[2] ?? unitWord) ?? guessMul(n, card);
      if (n > 0 && Number.isFinite(n)) {
        const dec = (fm[1].split(/[.,]/)[1] || '').length;
        out.hz = Math.round(n * mul);
        out.win = Math.max(2000, (mul / 10 ** dec) / 2);
        continue;
      }
    }
    text.push(lw);
  }
  out.text = text.join(' ');
  return out;
}

export interface SignalChips { kind?: SigKind | null; band?: string | null; onAir?: boolean }
export interface SignalFilter extends ParsedQuery {}
/** The box and the chips as one filter: kinds are the union (a chip and a typed word both count), a typed range wins
 *  over a band chip, ON AIR is either. */
export function signalFilter(parsed: ParsedQuery, chips: SignalChips = {}): SignalFilter {
  const f: SignalFilter = { ...parsed, kinds: [...parsed.kinds] };
  if (chips.kind && !f.kinds.includes(chips.kind)) f.kinds.push(chips.kind);
  if (chips.band && f.lo === undefined) {
    const b = SEARCH_BANDS.find((x) => x.id === chips.band);
    if (b) { f.lo = b.lo; f.hi = b.hi; }
  }
  if (chips.onAir) f.onAir = true;
  return f;
}
/** True when only free text is set: the card keeps its old list and adds the known signals that match above it. */
export function isPlainFilter(f: SignalFilter): boolean {
  return !f.kinds.length && f.lo === undefined && f.hz === undefined && !f.onAir;
}
/** True when there is anything to search for at all. */
export function hasSignalQuery(f: SignalFilter): boolean {
  return !isPlainFilter(f) || !!f.text;
}

/** Inside what the radio reaches (null / empty = no limit known). */
export function inReach(hz: number, reach: ReachRanges): boolean {
  if (!reach || !reach.length) return true;
  return reach.some(([lo, hi]) => hz >= lo && hz <= hi);
}
/** The band chips this radio reaches. */
export function bandChipsFor(reach: ReachRanges): typeof SEARCH_BANDS[number][] {
  if (!reach || !reach.length) return SEARCH_BANDS.slice();
  return SEARCH_BANDS.filter((b) => reach.some(([lo, hi]) => b.hi > lo && b.lo < hi));
}

function passesBut(e: SigEntry, f: SignalFilter, reach: ReachRanges, plain: boolean): boolean {
  if (!inReach(e.sig.dialHz, reach)) return false;
  // ★ plain text: the old list already shows broadcasts and bookmarks; this section adds only the known signals (★ ones too)
  if (plain && (e.kind === 'broadcast' || (e.kind === 'bookmark' && !e.sig.dec && e.row))) return false;
  if (f.lo !== undefined && f.hi !== undefined && !(e.hz >= f.lo && e.hz <= f.hi) && !(e.sig.dialHz >= f.lo && e.sig.dialHz <= f.hi)) return false;
  if (f.hz !== undefined) {
    const w = f.win ?? 2000;
    if (Math.abs(e.hz - f.hz) > w && Math.abs(e.sig.dialHz - f.hz) > w) return false;
  }
  if (f.onAir && e.onAir === false) return false;
  if (f.text) for (const t of f.text.split(' ')) if (t && !e.hay.includes(t)) return false;
  return true;
}
const kindHit = (e: SigEntry, kinds: readonly SigKind[]) =>
  !kinds.length || kinds.includes(e.kind) || (kinds.includes('bookmark') && !!e.star);

export interface SignalResults {
  rows: SigEntry[];
  /** How many matched before the cap. */
  total: number;
  /** Per chip, what it would show with every OTHER parameter as set. */
  counts: Record<SigKind, number>;
  plain: boolean;
}
/** Search: filtered, grouped by type (chip order), by frequency within a type, capped at `limit` ("N of M"). */
export function searchSignals(index: SignalIndex, f: SignalFilter, reach: ReachRanges, limit = SIGNAL_SEARCH_LIMIT): SignalResults {
  const plain = isPlainFilter(f);
  const counts = Object.fromEntries(SIG_KINDS.map((c) => [c.k, 0])) as Record<SigKind, number>;
  const hits: SigEntry[] = [];
  if (!hasSignalQuery(f)) return { rows: [], total: 0, counts, plain };
  for (const e of index.entries) {
    if (!passesBut(e, f, reach, false)) continue;
    counts[e.kind]++;
    if (e.star && e.kind !== 'bookmark') counts.bookmark++;
    if (plain && !passesBut(e, f, reach, true)) continue;
    if (kindHit(e, f.kinds)) hits.push(e);
  }
  hits.sort((a, b) => (KIND_ORDER[a.kind] - KIND_ORDER[b.kind]) || (a.hz - b.hz));
  return { rows: hits.slice(0, limit), total: hits.length, counts, plain };
}

/** "200 of 340" / "12 known signals" — the count line. */
export function signalCountLine(r: SignalResults): string {
  if (!r.total) return '';
  return r.rows.length < r.total ? `${r.rows.length} of ${r.total} — narrow it with a type or band` :
    `${r.total} ${r.plain ? 'known signal' : 'result'}${r.total === 1 ? '' : 's'}`;
}
/** The on-air words a row shows: "ON AIR", "off air · 0600-0800", or nothing (no schedule known). */
export function onAirText(e: SigEntry): string {
  if (e.onAir === true) return 'ON AIR';
  if (e.onAir === false) return e.sched ? `off air · ${e.sched}` : 'off air';
  return '';
}
/** ★ A row of the card's OLD list that this section already shows: a bookmark merged into a ★ known row, or an EiBi
 *  utility row (it is a known signal here). The callers drop these so nothing is listed twice. */
export function oldRowShownHere(index: SignalIndex, row: { frequency: number; name?: string; comment?: string; source?: string },
                                isBookmark: boolean): boolean {
  if (isBookmark) return index.starHz.has(row.frequency);
  if (row.source === 'user' || row.source === 'server') return false;
  return !!eibiClass({ name: row.name || '', frequency: row.frequency, comment: row.comment, source: 'eibi' });
}
