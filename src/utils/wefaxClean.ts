/**
 * wefaxClean.ts — ★★ b100 WEFAX's CLEAN view on the LIVE picture (Stuart 11-29: "in the gallery/live view for wefax a clean
 * button"). The same three passes as the server's gallery copy (android/app/src/main/cpp/vibe_wefax_clean.h — keep the two
 * in step; scripts/test_wefax_clean.ts proves them pixel-identical on real charts):
 *   1. lone dark specks ≤ 2×2 with a clean ring all round → paper (cascaded 1×1, then 2×2);
 *   2. the paper's light-grey haze → its 3×3 median, only on light pixels with no ink within two, only ever lighter;
 *   3. a mild edge sharpen beside ink, tapering off in busy ground (a noise field is not made harsher).
 * Nothing that touches anything is removed and ink is never made lighter — by construction. The received picture is never
 * changed: this makes a separate cleaned copy of what is DRAWN, for the CLEAN switch (off by default, like MAP OUTLINE).
 * LIVE: cleanBand() cleans a run of rows from the rows round it — exact once BAND_MARGIN rows below have arrived.
 * Pure (no DOM, no React) — web main.ts and the app's DecoderImageCanvas both call it.
 */
export const CLEAN_SPECK = 200, CLEAN_INK = 120, CLEAN_HAZE = 150, CLEAN_SHARPEN = 1.0, CLEAN_PAPER = 245;
export const CLEAN_BUSY_FULL_PCT = 50, CLEAN_BUSY_NONE_PCT = 70;
// ★ integer arithmetic in the sharpen, as the server's — pixel-identical on every platform (test_wefax_clean.ts)
/** Rows of context a cleaned row depends on, either side (each pass reaches ≤ 4 rows; four passes). */
export const BAND_MARGIN = 16;

function integral(g: Uint8Array, w: number, h: number, thr: number): Int32Array {
  const W = w + 1, I = new Int32Array(W * (h + 1));
  for (let y = 0; y < h; y++) {
    let run = 0;
    const r = y * w, o = (y + 1) * W + 1, u = y * W + 1;
    for (let x = 0; x < w; x++) { run += g[r + x] < thr ? 1 : 0; I[o + x] = I[u + x] + run; }
  }
  return I;
}
function boxAt(I: Int32Array, w: number, h: number, y: number, x: number, k: number): number {
  const y0 = Math.max(0, Math.min(y, h)), x0 = Math.max(0, Math.min(x, w));
  const y1 = Math.max(0, Math.min(y + k, h)), x1 = Math.max(0, Math.min(x + k, w));
  const W = w + 1;
  return I[y1 * W + x1] - I[y0 * W + x1] - I[y1 * W + x0] + I[y0 * W + x0];
}
function lone(g: Uint8Array, w: number, h: number, k: number): number {
  const I = integral(g, w, h, CLEAN_SPECK);
  const hit = new Uint8Array(w * h);
  for (let y = -1; y < h; y++)
    for (let x = -1; x < w; x++) {
      const inn = boxAt(I, w, h, y + 1, x + 1, k);
      if (inn === 0 || boxAt(I, w, h, y, x, k + 2) !== inn) continue;
      for (let yy = y + 1; yy < Math.min(h, y + 1 + k); yy++)
        for (let xx = x + 1; xx < Math.min(w, x + 1 + k); xx++) hit[yy * w + xx] = 1;
    }
  let n = 0;
  for (let i = 0; i < hit.length; i++) if (hit[i] && g[i] < CLEAN_SPECK) { g[i] = CLEAN_PAPER; n++; }
  return n;
}
const at = (g: Uint8Array, w: number, h: number, y: number, x: number) =>
  g[Math.max(0, Math.min(h - 1, y)) * w + Math.max(0, Math.min(w - 1, x))];
function median9(v: number[]): number { v.sort((a, b) => a - b); return v[4]; }
function haze(g: Uint8Array, w: number, h: number): Uint8Array {
  const I = integral(g, w, h, CLEAN_INK);
  const out = g.slice();
  const v = new Array<number>(9);
  for (let y = 0; y < h; y++)
    for (let x = 0; x < w; x++) {
      const p = g[y * w + x];
      if (p < CLEAN_HAZE || boxAt(I, w, h, y - 2, x - 2, 5) !== 0) continue;
      let i = 0;
      for (let dy = -1; dy <= 1; dy++) for (let dx = -1; dx <= 1; dx++) v[i++] = at(g, w, h, y + dy, x + dx);
      const m = median9(v);
      if (m > p) out[y * w + x] = m;
    }
  return out;
}
function edges(g: Uint8Array, w: number, h: number, amount: number): Uint8Array {
  if (amount <= 0) return g;
  const I = integral(g, w, h, CLEAN_INK), B = integral(g, w, h, CLEAN_SPECK);
  const out = g.slice();
  const a256max = Math.trunc(Math.fround(Math.fround(amount) * 256 + 0.5));
  for (let y = 0; y < h; y++)
    for (let x = 0; x < w; x++) {
      if (boxAt(I, w, h, y - 1, x - 1, 3) === 0) continue;
      const ay = Math.min(h, y + 4) - Math.max(0, y - 3), ax = Math.min(w, x + 4) - Math.max(0, x - 3);
      const area = ay * ax, cnt = boxAt(B, w, h, y - 3, x - 3, 7);
      const num = CLEAN_BUSY_NONE_PCT * area - 100 * cnt, den = (CLEAN_BUSY_NONE_PCT - CLEAN_BUSY_FULL_PCT) * area;
      if (num <= 0) continue;
      const a256 = num >= den ? a256max : Math.trunc((a256max * num) / den);
      if (a256 <= 0) continue;
      let s = 0;
      for (let dy = -1; dy <= 1; dy++) for (let dx = -1; dx <= 1; dx++) s += at(g, w, h, y + dy, x + dx);
      const p = g[y * w + x];
      const v = p + Math.trunc((a256 * (9 * p - s)) / (9 * 256));
      out[y * w + x] = Math.max(0, Math.min(255, v));
    }
  return out;
}

/** All three passes on 8-bit grey (w × h); returns a NEW array — the input is left alone. */
export function wefaxClean(src: Uint8Array, w: number, h: number, sharpen = CLEAN_SHARPEN): Uint8Array {
  if (w <= 0 || h <= 0 || src.length < w * h) return src;
  const g = src.slice(0, w * h);
  lone(g, w, h, 1); lone(g, w, h, 2);
  return edges(haze(g, w, h), w, h, sharpen);
}

/**
 * ★ LIVE: the cleaned rows y0..y1 of a picture whose drawn rows come from `row(j)` (undefined = not there yet / off the
 * picture). Cleans rows y0−BAND_MARGIN … y1+BAND_MARGIN and keeps the middle, so a row is exactly what the whole picture's
 * clean would give once BAND_MARGIN rows below it exist (at the picture's top and bottom it IS the edge). `put(y, line)`
 * receives each cleaned row (a view — copy it if kept).
 */
export function cleanBand(row: (j: number) => ArrayLike<number> | undefined, y0: number, y1: number, w: number,
                          put: (y: number, line: Uint8Array) => void): void {
  let a = Math.max(0, y0 - BAND_MARGIN), b = y1 + BAND_MARGIN;
  while (a < y0 && !row(a)) a++;                 // ★ only rows that exist: a gap above is the picture's edge
  while (b > y1 && !row(b)) b--;
  const h = b - a + 1;
  if (h <= 0 || w <= 0) return;
  const g = new Uint8Array(w * h).fill(255);
  for (let j = a; j <= b; j++) { const r = row(j); if (r) for (let x = 0; x < w; x++) g[(j - a) * w + x] = r[x]; }
  const c = wefaxClean(g, w, h);
  for (let y = Math.max(y0, a); y <= Math.min(y1, b); y++) put(y, c.subarray((y - a) * w, (y - a + 1) * w));
}

/** The switch's words (MAP OUTLINE's form). */
export function cleanKeyLabel(on: boolean): string { return on ? 'CLEAN: ON' : 'CLEAN: OFF'; }
export const CLEAN_KEY_TITLE = 'CLEAN: lone specks and the paper’s grey haze removed, edges sharpened — nothing that touches the chart is erased, and the received picture is kept as it is';
/** The gallery picture / its download with CLEAN on (the server makes the copy: ?clean=1). */
export function cleanUrl(fileUrl: string, on: boolean): string {
  if (!on) return fileUrl;
  return `${fileUrl}${fileUrl.includes('?') ? '&' : '?'}clean=1`;
}
/** Remembered per browser / app, like MAP OUTLINE (key). */
export const CLEAN_PREF_KEY = 'vibe.wefaxClean';
