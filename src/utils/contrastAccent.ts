/**
 * contrastAccent.ts — ★★ 12-11 (Stuart) a BRIGHT colour that stands out against the listener's own display colour: the
 * hue roughly OPPOSITE, snapped to the nearest of three bright lamps — yellow, cyan, magenta (blue → yellow, green →
 * magenta, amber → cyan; a white / grey display → yellow) — and made readable on the dark ground it is drawn over (the
 * web's controlColours.ts readableOn rule, WCAG ≥ 3:1, stepped towards white). Used where motion is not allowed to draw
 * the eye (Reduce Motion): the ServersChip's arrival lights up in it instead of breathing.
 */
type RGB = [number, number, number];

const LAMPS: Array<{ hue: number; rgb: RGB }> = [
  { hue: 55, rgb: [255, 230, 40] },    // yellow
  { hue: 185, rgb: [40, 230, 255] },   // cyan
  { hue: 300, rgb: [255, 80, 255] },   // magenta
];

function parse(c: string): RGB | null {
  const m = /^\s*(\d{1,3})\s*,\s*(\d{1,3})\s*,\s*(\d{1,3})\s*$/.exec(c)
    ?? /^\s*rgba?\(\s*(\d{1,3})\s*,\s*(\d{1,3})\s*,\s*(\d{1,3})/.exec(c);
  if (m) return [Number(m[1]), Number(m[2]), Number(m[3])];
  const h = /^#?([0-9a-f]{6})$/i.exec(c.trim());
  if (h) { const n = parseInt(h[1], 16); return [(n >> 16) & 255, (n >> 8) & 255, n & 255]; }
  return null;
}
/** Hue (0–360) and saturation (0–1) of an RGB colour. */
function hueSat([r, g, b]: RGB): { h: number; s: number } {
  const R = r / 255, G = g / 255, B = b / 255, mx = Math.max(R, G, B), mn = Math.min(R, G, B), d = mx - mn;
  if (d < 1e-6) return { h: 0, s: 0 };
  const l = (mx + mn) / 2, s = d / (1 - Math.abs(2 * l - 1));
  let h = mx === R ? ((G - B) / d) % 6 : mx === G ? (B - R) / d + 2 : (R - G) / d + 4;
  h *= 60; if (h < 0) h += 360;
  return { h, s };
}
function luminance(c: RGB): number {
  const f = (v: number) => { const x = v / 255; return x <= 0.03928 ? x / 12.92 : Math.pow((x + 0.055) / 1.055, 2.4); };
  return 0.2126 * f(c[0]) + 0.7152 * f(c[1]) + 0.0722 * f(c[2]);
}
export function contrastRatio(a: RGB, b: RGB): number {
  const la = luminance(a), lb = luminance(b);
  return (Math.max(la, lb) + 0.05) / (Math.min(la, lb) + 0.05);
}
const hueDist = (a: number, b: number) => { const d = Math.abs(a - b) % 360; return d > 180 ? 360 - d : d; };

/** The contrasting lamp for `display` ('r,g,b', rgb(), or #rrggbb), readable on `ground` (default: the chip's dark
 *  backing). Returns 'rgb(r,g,b)'. */
export function contrastAccent(display: string, ground: RGB = [14, 10, 4], min = 3): string {
  const c = parse(display);
  const hs = c ? hueSat(c) : { h: 0, s: 0 };
  const lamp = hs.s < 0.15 ? LAMPS[0]
    : LAMPS.reduce((best, l) => (hueDist(l.hue, (hs.h + 180) % 360) < hueDist(best.hue, (hs.h + 180) % 360) ? l : best));
  let out = lamp.rgb;
  for (let t = 0; t <= 1.0001 && contrastRatio(out, ground) < min; t += 0.05) {
    out = lamp.rgb.map((v) => Math.round(v + (255 - v) * t)) as RGB;
  }
  return `rgb(${out.join(',')})`;
}
