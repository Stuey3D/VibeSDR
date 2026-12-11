/**
 * tefDialLayout.ts — ★★ WHERE THE DIAL'S STATION NAMES GO, the app's port of the web's tefNamesPaint (lazy/tefDialLazy.ts,
 * tefband27 — feedback_tef_layout_canonical: THE TEF layout). Placement only; FmdxDial draws what this returns. Pure
 * (scripts/test_tef_dial_layout.ts). The rules, Stuart's 12-08 / 12-09 sketches, rule for rule:
 *   • EVERY name BELOW the scale, starting at its frequency's marker; the DX Log verdict on the SAME line: "Flex FM (L)".
 *   • A name in the LEFT half reads right of its marker, in the RIGHT half reads left — the other way only where its own
 *     side would run off the dial (never because a row is busy: it drops a row on its own side instead).
 *   • Each name takes the first row with room; who gets a row first when there is not room for all: SAVED (yours, the
 *     server's) → LOCALS "(L)" → other names → bare "PI: …" → EiBi. Placement never depends on what is TUNED.
 *   • Co-channel stations (one frequency, several lines) are ONE BLOCK in consecutive rows under one marker.
 *   • A DX catch with no name ("PI: …" tagged DX) is a POINTER on the scale in the DX colour, not a row — solid to 1 h,
 *     its fill fading out to 12 h, then the outline alone (dimming to 0.4 at a day); a fresh one glows. Tuned, it is a
 *     label again.
 *   • The TUNED block is boxed in the needle colour and drawn last; with no row free it still shows, in the first row.
 *   • What finds no row is left off — COUNTED (the footnote says "n more names"), and back as the dial zooms in.
 */
import type { TefSrc } from './tefDial';

/** ★★ 12-11 (Stuart: "loads of UNIDENTIFIED are appearing on the dial itself rather than the little red triangles to save
 *  space") A DX CATCH WITH NO NAME — a bare "PI: …" or an UNIDENTIFIED (no RDS, tefDialList's weak-signal catch) — is a
 *  POINTER on the scale in the DX colour, not a row (the key: "▼ ▽ DX: No RDS, fades with age"); tuned, it is a boxed
 *  label again. ONE test for both dials: the web's lazy/tefDialLazy tefNamesPaint imports it too. */
export const tefDialBare = (name: string) => name === 'UNIDENTIFIED' || /^PI[: ]/i.test(name);

export interface DialItem { hz: number; name: string; tag?: string; src?: TefSrc }
export interface DialPointer { hz: number; x: number; ageH: number; fillA: number; lineA: number; glow: boolean }
export interface DialLine { name: string; tag: string; src?: TefSrc; dx: boolean; w: number }
export interface DialBlock {
  hz: number; x: number; row: number;
  /** reads LEFT of its marker (right half) */
  flip: boolean;
  /** left / right edges of the block, marker and padding included */
  a: number; b: number;
  lines: DialLine[];
  tuned: boolean;
}
export interface DialLayout { pointers: DialPointer[]; blocks: DialBlock[]; hidden: number; wantRows: number; fit: number }

/** The web's constants: row pitch, marker width, gaps, the source icon's width and the per-name padding. */
export const DIAL_PITCH = 16, DIAL_MK = 5, DIAL_GAP = 3, DIAL_PAD = 4, DIAL_IW = 15, DIAL_MAX_ROWS = 24;

const isDxTag = (t?: string) => !!t && /^ ?\(DX/.test(t);
/** The age in hours from a "(DX n|age)" tag: now · 25m · 3h · 2d. */
export function dxAgeHours(tag?: string): number {
  const m = /\|(now|(\d+)([mhd]))\)/.exec(tag ?? '');
  return !m || m[1] === 'now' ? 0 : Number(m[2]) * (m[3] === 'm' ? 1 / 60 : m[3] === 'h' ? 1 : 24);
}
/** The pointer's fill and outline strength at an age (the web's 12-09 rule). */
export function pointerAlpha(ageH: number): { fillA: number; lineA: number; glow: boolean } {
  return { fillA: Math.max(0, Math.min(1, 1 - (ageH - 1) / 11)), lineA: Math.max(0.4, 1 - 0.6 * Math.min(1, ageH / 24)), glow: ageH < 1 };
}

export function tefDialLayout(o: {
  items: DialItem[];
  x: (hz: number) => number;
  w: number;
  tunedHz: number;
  /** rows that fit above the dial's foot (the web's `fit`) */
  fit: number;
  /** measure a name / a tag in their fonts */
  measureName: (t: string) => number;
  measureTag: (t: string) => number;
  /** LOCAL · DX · BOTH — applied only while the key shows (FM, the DX Log ready) */
  dxShow?: 'both' | 'local' | 'dx';
  keyShown?: boolean;
}): DialLayout {
  let items = o.items;
  if (o.keyShown && o.dxShow && o.dxShow !== 'both' && o.tunedHz >= 64e6) {
    items = items.filter((s) => s.hz === o.tunedHz || (o.dxShow === 'dx' ? isDxTag(s.tag) : !isDxTag(s.tag)));
  }
  const pointers: DialPointer[] = [];
  items = items.filter((s) => {
    if (s.hz === o.tunedHz || !tefDialBare(s.name) || !isDxTag(s.tag)) return true;
    const ageH = dxAgeHours(s.tag);
    pointers.push({ hz: s.hz, x: Math.round(o.x(s.hz)) + 0.5, ageH, ...pointerAlpha(ageH) });
    return false;
  });
  const tier = (s: DialItem) =>
    s.src === 'user' || s.src === 'server' ? 0 : /^ ?\(L\)/.test(s.tag ?? '') ? 1 : s.src === 'eibi' ? 4 : tefDialBare(s.name) ? 3 : 2;
  items = items.map((s, i) => ({ s, i, t: tier(s) })).sort((a, b) => a.t - b.t || a.i - b.i).map((x) => x.s);
  const groups = new Map<number, DialItem[]>();
  for (const s of items) { const g = groups.get(s.hz); if (g) g.push(s); else groups.set(s.hz, [s]); }
  const rows: Array<Array<[number, number]>> = Array.from({ length: DIAL_MAX_ROWS }, () => []);
  const blocks: DialBlock[] = [];
  let want = 0, hidden = 0;
  const W = o.w;
  for (const [hz, gr] of groups) {
    const xx = Math.round(o.x(hz));
    const lines: DialLine[] = gr.map((s) => {
      const tag = s.tag ? ' ' + s.tag : '';
      const nw = o.measureName(s.name), tw = tag ? o.measureTag(tag) : 0;
      return { name: s.name, tag, src: s.src, dx: isDxTag(s.tag), w: DIAL_IW + nw + tw };
    });
    const mw = Math.max(...lines.map((l) => l.w));
    const span = (fl: boolean): [number, number] => fl
      ? [xx - DIAL_MK / 2 - DIAL_GAP - mw - DIAL_PAD, xx + DIAL_MK / 2 + DIAL_PAD]
      : [xx - DIAL_MK / 2 - DIAL_PAD, xx + DIAL_MK / 2 + DIAL_GAP + mw + DIAL_PAD];
    const canR = xx + DIAL_MK / 2 + DIAL_GAP + mw + DIAL_PAD <= W - 2, canL = xx - DIAL_MK / 2 - DIAL_GAP - mw - DIAL_PAD >= 2;
    const own = xx > W / 2;
    const flip = (own ? canL : canR) ? own : !own;
    const sp = span(flip);
    const freeAt = (r: number) => r < rows.length && rows[r].every(([l, rr]) => sp[1] + 2 < l || sp[0] - 2 > rr);
    let r = -1;
    for (let i = 0; i + lines.length <= rows.length && r < 0; i++) if (lines.every((_, j) => freeAt(i + j))) r = i;
    const tuned = hz === o.tunedHz;
    if (r >= 0) { want = Math.max(want, r + lines.length); for (let j = 0; j < lines.length; j++) rows[r + j].push(sp); }
    if ((r < 0 || r + lines.length > o.fit) && !tuned) { hidden += lines.length; continue; }
    blocks.push({ hz, x: xx, row: r >= 0 && r + lines.length <= o.fit ? r : 0, flip, a: sp[0], b: sp[1], lines, tuned });
  }
  // ★ the tuned block last: drawn over everything else
  blocks.sort((p, q) => Number(p.tuned) - Number(q.tuned));
  return { pointers, blocks, hidden, wantRows: want, fit: o.fit };
}

/** The rows that fit between the scale and the dial's foot (the web's `fit`): names start 24 below the scale line. */
export function dialRowsFit(scaleY: number, bottom: number, foot: number): number {
  return Math.max(1, Math.floor((bottom - foot - scaleY - 24) / DIAL_PITCH) + 1);
}
/** ★★ THE DIAL IS AS TALL AS ITS NAMES (the web's dialFit): the rows wanted → a height, at most @p cap, never under
 *  @p floor; `strip` is the band strip's own height under the names (0 without one). */
export function dialHeightFor(rows: number, foot: number, strip: number, floor: number, cap: number): number {
  const n = Math.min(DIAL_MAX_ROWS, Math.max(3, rows));
  return Math.round(Math.max(floor, Math.min(cap, 58 + (n - 1) * DIAL_PITCH + 10 + foot + strip)));
}
