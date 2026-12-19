// dabBlocks.ts — Band III, and the two lookup tables that go with a multiplex.
//
// ★★★ MIRRORS vibe_dab_channels.h AND the web client's DAB_BLOCKS. Three readers of one table;
//     see AGENTS.md, "ONE RULE, TWO READERS". The one that gets missed is the OFFSET blocks —
//     10N, 11N and 12N sit 160 kHz above 10A/11A/12A, are easy to leave out of a hand-typed list,
//     and are genuinely on air.
//
// ★ The client needs its own copy because the block is what the USER picks: the server is told an
//   index, and the app has to draw the name and the frequency beside it before anything is tuned.

export interface DabBlock { name: string; hz: number }

export const DAB_BLOCKS: DabBlock[] = ([
  ['5A', 174928], ['5B', 176640], ['5C', 178352], ['5D', 180064],
  ['6A', 181936], ['6B', 183648], ['6C', 185360], ['6D', 187072],
  ['7A', 188928], ['7B', 190640], ['7C', 192352], ['7D', 194064],
  ['8A', 195936], ['8B', 197648], ['8C', 199360], ['8D', 201072],
  ['9A', 202928], ['9B', 204640], ['9C', 206352], ['9D', 208064],
  ['10A', 209936], ['10N', 210096], ['10B', 211648], ['10C', 213360], ['10D', 215072],
  ['11A', 216928], ['11N', 217088], ['11B', 218640], ['11C', 220352], ['11D', 222064],
  ['12A', 223936], ['12N', 224096], ['12B', 225648], ['12C', 227360], ['12D', 229072],
  ['13A', 230784], ['13B', 232496], ['13C', 234208], ['13D', 235776], ['13E', 237488],
  ['13F', 239200],
] as [string, number][]).map(([name, k]) => ({ name, hz: k * 1000 }));

/** Index of a block by name, or -1. */
export function dabBlockIndex(name: string): number {
  return DAB_BLOCKS.findIndex(b => b.name === name);
}

/** The block nearest a frequency (within 100 kHz), or -1 — used to name `altHz` from FIG 0/21. */
export function dabBlockAt(hz: number): number {
  return DAB_BLOCKS.findIndex(b => Math.abs(b.hz - hz) < 100_000);
}

/** TS 101 756 table 12 — the international programme types carried in FIG 0/17. */
export const DAB_PTY: string[] = [
  'None', 'News', 'Current Affairs', 'Information', 'Sport', 'Education', 'Drama', 'Culture',
  'Science', 'Varied', 'Pop Music', 'Rock Music', 'Easy Listening', 'Light Classical',
  'Serious Classical', 'Other Music', 'Weather', 'Finance', "Children's", 'Social Affairs',
  'Religion', 'Phone In', 'Travel', 'Leisure', 'Jazz', 'Country', 'National Music', 'Oldies',
  'Folk', 'Documentary',
];

/** ★★★ 12-19 NO WALLS IN DAB ON A WIDE CAPTURE (Stuart, Almere's B210: Paul's multiplexes run 5A…12D = 55.7 MHz of a 56 MHz
 *  capture — "leave it fully open no walls but put a red shading on the edges which warn of potential for weaker signal").
 *  Every block WHOLLY inside the capture is offered (DAB_USABLE, = vibe_dab_wide.h kFlat); the outer part, past DAB_FLAT
 *  (the old 42 % — inside every radio's anti-alias roll-off), is shaded red: a block there may come through weaker, or
 *  with what folds back from beyond the edge. Its own MER says how it really fares. */
export const DAB_USABLE = 0.5;
export const DAB_FLAT = 0.42;

/** ★★★ 12-18 Is block centre `hz` wholly inside a capture at `rfCentreHz` / `rfRateHz` (the `dab` report's
 *  diagnostics)? Then changing to it moves nothing on the radio (the server cuts the block out in software). THE SERVER'S
 *  OWN RULE (vibe_dab_wide.h blocksIn: half a block 800 kHz, WHOLLY INSIDE the capture — 50 % each side of centre, 12-19) — so the blocks drawn and
 *  stepped to are exactly the ones the server offers. Unknown capture, or below 4 MS/s = false. */
export function dabBlockInCapture(hz: number, rfCentreHz?: number, rfRateHz?: number): boolean {
  if (!(rfCentreHz && rfCentreHz > 0 && rfRateHz && rfRateHz >= 4e6 - 1000)) return false;
  return Math.abs(hz - rfCentreHz) + 800e3 <= rfRateHz * DAB_USABLE;   // ★ 12-19 was 0.42 — vibe_dab_wide.h kFlat
}

/** ★★★ 12-18 THE DAB RANGE OF A WIDE CAPTURE (Stuart: "we need to put the boundaries to frame the allowed DAB range"): from
 *  the lower edge of the first block inside it to the upper edge of the last (768 kHz = half the 1.536 MHz ensemble), or
 *  null when fewer than two blocks fit (not a wide range — the ordinary walls stand). Web walls and the app's alike. */
/** ★★★ 12-19 The red EDGE ZONES of a wide capture (DAB_FLAT → DAB_USABLE each side), or null when it is not a wide range
 *  (fewer than two blocks fit — the ordinary walls stand). Web and app draw the same. */
export function dabEdgeZones(rfCentreHz?: number, rfRateHz?: number): { loA: number; loB: number; hiA: number; hiB: number } | null {
  if (!(rfCentreHz && rfCentreHz > 0 && rfRateHz && rfRateHz >= 4e6 - 1000)) return null;
  if (DAB_BLOCKS.filter(b => dabBlockInCapture(b.hz, rfCentreHz, rfRateHz)).length < 2) return null;
  return { loA: rfCentreHz - rfRateHz * DAB_USABLE, loB: rfCentreHz - rfRateHz * DAB_FLAT,
           hiA: rfCentreHz + rfRateHz * DAB_FLAT, hiB: rfCentreHz + rfRateHz * DAB_USABLE };
}

export function dabRangeEdges(rfCentreHz?: number, rfRateHz?: number): { lo: number; hi: number; first: string; last: string } | null {
  const inside = DAB_BLOCKS.filter(b => dabBlockInCapture(b.hz, rfCentreHz, rfRateHz));
  if (inside.length < 2) return null;
  const a = inside[0], z = inside[inside.length - 1];
  return { lo: a.hz - 768e3, hi: z.hz + 768e3, first: a.name, last: z.name };
}
