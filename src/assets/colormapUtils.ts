// Colour map utilities — converts packed hex strings and stop arrays
// into Uint8Array LUTs (256 × RGBA) for use in Skia shaders.

import { COLORMAPS_256, COLORMAPS_STOPS, COLORMAPS_POS } from './colormaps';

// ── Build 256-entry RGBA LUT from packed 6-char hex string ──────────────────
function lut256(packed: string): Uint8Array {
  const lut = new Uint8Array(256 * 4);
  for (let i = 0; i < 256; i++) {
    const h = packed.slice(i * 6, i * 6 + 6);
    lut[i * 4 + 0] = parseInt(h.slice(0, 2), 16);
    lut[i * 4 + 1] = parseInt(h.slice(2, 4), 16);
    lut[i * 4 + 2] = parseInt(h.slice(4, 6), 16);
    lut[i * 4 + 3] = 255;
  }
  return lut;
}

// ── Build 256-entry RGBA LUT from an array of CSS hex colour stops ──────────
function lutStops(stops: string[]): Uint8Array {
  const lut = new Uint8Array(256 * 4);
  const n = stops.length - 1;

  const parseHex = (hex: string): [number, number, number] => {
    const h = hex.replace('#', '');
    return [parseInt(h.slice(0, 2), 16), parseInt(h.slice(2, 4), 16), parseInt(h.slice(4, 6), 16)];
  };

  for (let i = 0; i < 256; i++) {
    const t   = i / 255;
    const seg = Math.min(Math.floor(t * n), n - 1);
    const f   = t * n - seg;
    const [r0, g0, b0] = parseHex(stops[seg]);
    const [r1, g1, b1] = parseHex(stops[seg + 1]);
    lut[i * 4 + 0] = Math.round(r0 + (r1 - r0) * f);
    lut[i * 4 + 1] = Math.round(g0 + (g1 - g0) * f);
    lut[i * 4 + 2] = Math.round(b0 + (b1 - b0) * f);
    lut[i * 4 + 3] = 255;
  }
  return lut;
}

// ── Build 256-entry RGBA LUT from positioned stops [index 0-255, hex] ───────
function lutPos(stops: Array<[number, string]>): Uint8Array {
  const lut = new Uint8Array(256 * 4);
  const parseHex = (hex: string): [number, number, number] => {
    const h = hex.replace('#', '');
    return [parseInt(h.slice(0, 2), 16), parseInt(h.slice(2, 4), 16), parseInt(h.slice(4, 6), 16)];
  };
  let seg = 0;
  for (let i = 0; i < 256; i++) {
    while (seg < stops.length - 2 && i > stops[seg + 1][0]) seg++;
    const [p0, c0] = stops[seg];
    const [p1, c1] = stops[seg + 1];
    const f = p1 > p0 ? Math.max(0, Math.min(1, (i - p0) / (p1 - p0))) : 0;
    const [r0, g0, b0] = parseHex(c0);
    const [r1, g1, b1] = parseHex(c1);
    lut[i * 4 + 0] = Math.round(r0 + (r1 - r0) * f);
    lut[i * 4 + 1] = Math.round(g0 + (g1 - g0) * f);
    lut[i * 4 + 2] = Math.round(b0 + (b1 - b0) * f);
    lut[i * 4 + 3] = 255;
  }
  return lut;
}

// Back-compat: the old picker passed names that never existed in the tables
// ('sonar', 'green' — they silently fell back to gqrx), and 'Sonar' was
// renamed 'Sonar Green' for v1 parity. Resolve them so persisted prefs work.
const NAME_ALIASES: Record<string, string> = {
  'Sonar': 'Sonar Green',
  'sonar': 'Sonar Green',
  'green': 'Classic Green',
};

/** ★★ 12-02 (Stuart) THE DEFAULT PALETTE, EVERYWHERE: Jet — the app's default since v1, now the web page's and every
 *  fallback's too (it was 'gqrx' on the web). Only where nothing is saved: a chosen palette, gqrx included, is kept. */
export const DEFAULT_PALETTE = 'Jet';

/** ★★ 12-02 (Stuart) WHAT A PALETTE IS CALLED ON SCREEN. The key stays (saved settings, portable views, settings files and
 *  older clients all say 'gqrx'); only the label changes. 'gqrx' is VibeSDR's own gradient now, so it must not carry
 *  another project's name: it reads BLUE FLAME. Mirrored: handheld-ui/src/wf/wf_palette.cpp paletteLabel, Jr's
 *  tools/gen-watch-palettes.mjs LABEL. */
const PALETTE_LABELS: Record<string, string> = { gqrx: 'Blue Flame' };
export function paletteLabel(name: string): string {
  return PALETTE_LABELS[name] ?? (name.charAt(0).toUpperCase() + name.slice(1));
}
/** The picker's order: by what it SAYS, not by its key. */
export function paletteNamesByLabel(): string[] {
  return [...COLORMAP_NAMES].sort((a, b) => paletteLabel(a).localeCompare(paletteLabel(b), undefined, { sensitivity: 'base' }));
}

// ── Cache ────────────────────────────────────────────────────────────────────
const _cache = new Map<string, Uint8Array>();

export function getColorLUT(rawName: string): Uint8Array {
  const name = NAME_ALIASES[rawName] ?? rawName;
  if (_cache.has(name)) return _cache.get(name)!;

  let lut: Uint8Array;
  if (name in COLORMAPS_256) {
    lut = lut256(COLORMAPS_256[name]);
  } else if (name in COLORMAPS_POS) {
    lut = lutPos(COLORMAPS_POS[name]);
  } else if (name in COLORMAPS_STOPS) {
    lut = lutStops(COLORMAPS_STOPS[name]);
  } else {
    // ★★ 12-02 an unknown name falls back to the DEFAULT palette (Jet — Stuart: "Jet everywhere"), no longer gqrx
    lut = lutStops(COLORMAPS_STOPS[DEFAULT_PALETTE]);
  }

  _cache.set(name, lut);
  return lut;
}

export const COLORMAP_NAMES = [
  'gqrx', 'inferno', 'turbo', 'plasma', 'viridis', 'magma',
  'Classic', 'Classic Green', 'Teejeez', 'Ha7ilm', 'Zoran',
  'Kiwi', 'CuteSDR', 'SdrDx', 'Kiwi Linear',
  'Electric', 'Jet', 'WebSDR', 'Vivid', 'Temper', 'Smoke',
  'Greyscale', 'Black Hot',
  'Night Vision', 'Sonar Green', 'Sonar Orange',
  'Traffic Light',   // ★★ 12-02 appended, never inserted: the handheld and Jr list palettes in this order
];

// Map dBFS value to LUT index (0-255)
export function dbToLut(db: number, dbMin: number, dbMax: number): number {
  const t = (db - dbMin) / (dbMax - dbMin);
  return Math.max(0, Math.min(255, Math.round(t * 255)));
}
