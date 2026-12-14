/**
 * iconRaster.ts — the native AIR & SEA map's MARKER PICTURES: the SVG (and the few text boxes) the WebView page draws as
 * HTML, rasterised ONCE each with Skia into a PNG data: URI that MapLibre Native's <Images> loads (both platforms read
 * data: URIs). The page's CSS on a marker is baked in:
 *   · every item icon: drop-shadow(0 1px 1.5px rgba(0,0,0,.75)) (tracklayer .vtl-ic);
 *   · the selected item: drop-shadow(0 0 4px #fff) drop-shadow(0 0 2px #ffd34d) (.vtl-sel) — its own picture;
 *   · the AIS DX halo: the wrapper's gold drop-shadows;
 *   · the selected aircraft: the layer's glow (shadow rgba(tone,.85), blur 5) — adsblayer iconImage.
 * Rotation and opacity are NOT baked: they are icon-rotate / icon-opacity, so 360 headings share one picture.
 * ★ Cached by name for the process (a few hundred pictures at most: kinds × tones, and the distinct item markups).
 */
import { Skia, ImageFormat, type SkCanvas, type SkPaint } from '@shopify/react-native-skia';
import type { IconSpec } from '../../mapkit/airSeaFeatures';

export interface Raster { uri: string; scale: number }
const cache = new Map<string, Raster | null>();

function parseColour(c: string) { try { return Skia.Color(c); } catch { return Skia.Color('#000'); } }

function shadowPaint(layers: Array<{ dy: number; blur: number; colour: string }>): SkPaint {
  const p = Skia.Paint();
  let f = null as ReturnType<typeof Skia.ImageFilter.MakeDropShadow> | null;
  for (const l of layers) f = Skia.ImageFilter.MakeDropShadow(0, l.dy, l.blur / 2, l.blur / 2, parseColour(l.colour), f);
  if (f) p.setImageFilter(f);
  return p;
}

function svgSize(svg: string, w: number, h: number): { sw: number; sh: number } {
  const ww = Number((svg.match(/<svg[^>]*\swidth="([0-9.]+)"/) || [])[1]), hh = Number((svg.match(/<svg[^>]*\sheight="([0-9.]+)"/) || [])[1]);
  return { sw: ww > 0 ? ww : w, sh: hh > 0 ? hh : h };
}

/** Draw into a w×h point box at `scale` px/pt with `pad` points round it for the shadows; null if Skia refused. */
function render(w: number, h: number, scale: number, pad: number, draw: (c: SkCanvas) => void): Raster | null {
  const pw = Math.ceil((w + 2 * pad) * scale), ph = Math.ceil((h + 2 * pad) * scale);
  if (pw <= 0 || ph <= 0 || pw > 512 || ph > 512) return null;
  const surf = Skia.Surface.Make(pw, ph);
  if (!surf) return null;
  const c = surf.getCanvas();
  c.scale(scale, scale);
  c.translate(pad, pad);
  draw(c);
  surf.flush();
  const img = surf.makeImageSnapshot();
  const b64 = img.encodeToBase64(ImageFormat.PNG, 100);
  img.dispose(); surf.dispose();
  return b64 ? { uri: 'data:image/png;base64,' + b64, scale } : null;
}

function drawSvgIn(c: SkCanvas, svg: string, w: number, h: number, paint: SkPaint | null): boolean {
  const dom = Skia.SVG.MakeFromString(svg);
  if (!dom) return false;
  const { sw, sh } = svgSize(svg, w, h);
  c.save();
  if (paint) c.saveLayer(paint);
  c.translate((w - sw) / 2, (h - sh) / 2);   // ★ the page centres the svg in its box (.vtl-ic flex)
  c.drawSvg(dom, sw, sh);
  if (paint) c.restore();
  c.restore();
  return true;
}

/* ── THE TEXT BOXES (the NAVTEX met areas, the sea-area names): their inline style, drawn as the browser draws it ── */
const styleOf = (s: string, k: string) => (s.match(new RegExp('(?:^|;)\\s*' + k + ':\\s*([^;]+)')) || [])[1]?.trim();
let mono: ReturnType<ReturnType<typeof Skia.FontMgr.System>['matchFamilyStyle']> | null | undefined;
function monoFace() {
  if (mono !== undefined) return mono;
  try {
    const fm = Skia.FontMgr.System();
    mono = fm.matchFamilyStyle('Menlo', { weight: 600 } as never) ?? fm.matchFamilyStyle('monospace', { weight: 600 } as never) ?? null;
  } catch { mono = null; }
  return mono;
}
const unesc = (t: string) => t.replace(/&lt;/g, '<').replace(/&gt;/g, '>').replace(/&quot;/g, '"').replace(/&#39;/g, "'").replace(/&amp;/g, '&');
function drawBox(c: SkCanvas, html: string, w: number, h: number): boolean {
  const m = html.match(/^<div[^>]*style="([^"]*)"[^>]*>([\s\S]*)<\/div>$/);
  if (!m) return false;
  const st = m[1];
  const op = Number(styleOf(st, 'opacity') ?? 1);
  const bg = styleOf(st, 'background'), bd = styleOf(st, 'border'), rad = parseFloat(styleOf(st, 'border-radius') ?? '0') || 0;
  const font = styleOf(st, 'font') ?? '600 10px/12px monospace';
  const fm = font.match(/(\d+)?\s*([0-9.]+)px(?:\/([0-9.]+)px)?/);
  const baseSize = fm ? Number(fm[2]) : 10, lh = fm && fm[3] ? Number(fm[3]) : baseSize * 1.2;
  const colour = styleOf(st, 'color') ?? '#cfe6ff';
  const shadow = /text-shadow/.test(st);
  if (op < 1) { const p = Skia.Paint(); p.setAlphaf(Math.max(0, Math.min(1, op))); c.saveLayer(p); }
  const r = Skia.XYWHRect(0.5, 0.5, w - 1, h - 1), rr = Skia.RRectXY(r, rad, rad);
  if (bg) { const p = Skia.Paint(); p.setColor(parseColour(bg)); c.drawRRect(rr, p); }
  if (bd) {
    const bm = bd.match(/([0-9.]+)px\s+(solid|dashed)\s+(.+)/);
    if (bm) {
      const p = Skia.Paint(); p.setStyle(1 /* stroke */); p.setStrokeWidth(Number(bm[1])); p.setColor(parseColour(bm[3]));
      if (bm[2] === 'dashed') { const pe = Skia.PathEffect.MakeDash([3, 2], 0); p.setPathEffect(pe); }
      c.drawRRect(rr, p);
    }
  }
  // ★ the lines: each inner <div> one line in its own size / colour / opacity; text outside them one line in the box's
  const lines: Array<{ t: string; size: number; col: string; op: number }> = [];
  const body = m[2];
  const re = /<div([^>]*)>([\s\S]*?)<\/div>|([^<]+)/g;
  let mm: RegExpExecArray | null;
  while ((mm = re.exec(body))) {
    if (mm[3] != null) { const t = unesc(mm[3]).trim(); if (t) lines.push({ t, size: baseSize, col: colour, op: 1 }); continue; }
    const s2 = (mm[1].match(/style="([^"]*)"/) || [])[1] ?? '';
    const t = unesc(mm[2].replace(/<[^>]+>/g, '')).trim();
    if (!t) continue;
    const f2 = (styleOf(s2, 'font') ?? '').match(/([0-9.]+)px/);
    lines.push({ t, size: Number(styleOf(s2, 'font-size')?.replace('px', '')) || (f2 ? Number(f2[1]) : baseSize), col: styleOf(s2, 'color') ?? colour, op: Number(styleOf(s2, 'opacity') ?? 1) });
  }
  const face = monoFace();
  const total = lines.length * lh, y0 = (h - total) / 2;
  lines.forEach((l, i) => {
    const f = Skia.Font(face ?? undefined, l.size);
    const tw = f.getTextWidth(l.t);
    const x = (w - tw) / 2, y = y0 + i * lh + lh * 0.75;
    if (shadow) { const sp = Skia.Paint(); sp.setColor(parseColour('#04101c')); sp.setMaskFilter(Skia.MaskFilter.MakeBlur(0 /* normal */, 1.5, true)); c.drawText(l.t, x, y, sp, f); }
    const p = Skia.Paint(); p.setColor(parseColour(l.col)); p.setAlphaf(Math.max(0, Math.min(1, l.op)) * p.getAlphaf());
    c.drawText(l.t, x, y, p, f);
  });
  if (op < 1) c.restore();
  return true;
}

/** ★ An item's picture (its spec) — `sel` = the selected item's glow. null when the markup is not one we can draw
 *  (the item then shows as its label alone, never a wrong picture). */
export function itemRaster(sp: IconSpec, scale: number, sel: boolean): Raster | null {
  const id = sp.key + (sel ? '-s' : '') + '@' + scale;
  if (cache.has(id)) return cache.get(id) ?? null;
  let out: Raster | null = null;
  try {
    const sh = sel ? [{ dy: 0, blur: 4, colour: '#ffffff' }, { dy: 0, blur: 2, colour: '#ffd34d' }]
      : sp.halo ? [{ dy: 0, blur: 2, colour: sp.halo }, { dy: 0, blur: 3, colour: sp.halo }]
      : [{ dy: 1, blur: 1.5, colour: 'rgba(0,0,0,0.75)' }];
    out = render(sp.w, sp.h, scale, 5, (c) => {
      if (sp.svg) drawSvgIn(c, sp.svg, sp.w, sp.h, shadowPaint(sh));
      else if (sp.box) drawBox(c, sp.box, sp.w, sp.h);
    });
  } catch { out = null; }
  cache.set(id, out);
  return out;
}

/** ★ An aircraft's picture: the layer's own glyph SVG, and the glow for the selected one (shadow rgba(tone,.85), blur 5). */
export function acRaster(id: string, svg: string, rgb: string, glow: boolean, scale: number): Raster | null {
  const key = id + '@' + scale;
  if (cache.has(key)) return cache.get(key) ?? null;
  let out: Raster | null = null;
  try {
    out = render(40, 40, scale, 0, (c) => {
      // ★ adsblayer iconImage: with glow, drawn once WITH the shadow, then once more crisp on top
      if (glow) drawSvgIn(c, svg, 40, 40, shadowPaint([{ dy: 0, blur: 5, colour: `rgba(${rgb},0.85)` }]));
      drawSvgIn(c, svg, 40, 40, null);
    });
  } catch { out = null; }
  cache.set(key, out);
  return out;
}

/** The receiver's house (adsblayer RX_SVG, 22 pt). */
export function svgRaster(id: string, svg: string, w: number, h: number, scale: number): Raster | null {
  const key = id + '@' + scale;
  if (cache.has(key)) return cache.get(key) ?? null;
  let out: Raster | null = null;
  try { out = render(w, h, scale, 0, (c) => { drawSvgIn(c, svg, w, h, null); }); } catch { out = null; }
  cache.set(key, out);
  return out;
}

/** ★ A bundled PNG (the basemap's SDF glyphs, drawn at 2 px a point on the web) as a data: URI — MapLibre Native's iOS
 *  loader honours `scale` for data: URIs but not for a bundled file, which then drew at twice the web's size. */
export async function assetAsData(uri: string): Promise<string | null> {
  try {
    const d = await Skia.Data.fromURI(uri);
    const img = Skia.Image.MakeImageFromEncoded(d);
    if (!img) return null;
    const b64 = img.encodeToBase64(ImageFormat.PNG, 100);
    img.dispose();
    return b64 ? 'data:image/png;base64,' + b64 : null;
  } catch { return null; }
}
