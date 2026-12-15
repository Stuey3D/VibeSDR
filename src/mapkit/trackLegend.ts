/**
 * trackLegend.ts — ★★★ 12-15 THE TRACK MAPS' KEY, one copy: the legend HTML the WebView page draws in its #legbody (MapOverlay
 * buildHtml imports these very strings) and, for the NATIVE track map, the same HTML read into the MAP card's KEY rows
 * (legendFromHtml — the page's LEGEND_READ_JS legItems, run on the string instead of the DOM: the same sections, rows,
 * swatches, glyphs and SVG icons, in the same order).
 * ★ Pure (no React Native): scripts/test_native_trackmaps.ts reads it in Node.
 */
import { AIS_COLOURS } from '../services/tracks';
import { NAV_HAZARDS, NAV_HAZARD_COLOURS, NAV_MARK_ROWS, navGlyphSvg, navMarkRowSvg } from '../services/navtexIcons';
import { shipLegendRows, windLegendRows } from '../services/shippingMap';
import { seaLegendRows, seaAttributionAll } from '../services/seaAreas';
import { legendClean, type LegendItem } from '../utils/mapLegend';
import type { TrackKind } from './trackKinds';

const esc = (v: string) => v.replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c] as string));

/* ★★ the page's ⓘ legend sections — shared by their own maps and (beta96) the AIR & SEA map, which shows the aviation and
 *  maritime ones always and NDB / VOR / SONDES only while that mode is live (__legLive) */
export const legAv = (): string => `
      <div class="lg-sec">AVIATION MAP (ADS-B · ACARS · VDL2 · HFDL · ADS-C)</div>
      <div class="lg-row"><span style="color:rgb(80,255,120)">&#9992;</span><span>a fresh position &mdash; under 10 s (ADS-B) or 2 min (datalink)</span></div>
      <div class="lg-row"><span style="color:rgb(180,255,80)">&#9992;</span><span>ageing &mdash; 10&ndash;30 s (ADS-B) or 2&ndash;10 min (datalink)</span></div>
      <div class="lg-row"><span style="color:rgb(255,190,40)">&#9992;</span><span>old &mdash; it has flown on</span></div>
      <div class="lg-row"><span>&#10138;</span><span>pointing the way it is going: its track, or the line between its last two fixes; each new fix glides in</span></div>
      <div class="lg-row"><span>&#9678;</span><span>RINGS in NM &middot; AUTO / FIT keep every aircraft in view &middot; the card says which sources heard it</span></div>
      <div class="lg-row"><span>&#8962;</span><span>Your receiver</span></div>
`;
export const legVor = (): string => `
      <div class="lg-sec">VOR / ILS MAP</div>
      <div class="lg-row"><span style="color:#ffb000">&#11041;</span><span>a VOR, its radial drawn towards you (true bearing)</span></div>
      <div class="lg-row"><span style="color:#ffb000">&#9650;</span><span>an ILS localiser</span></div>
      <div class="lg-row"><span style="color:#7cff8a">&#8853;</span><span>FIX &mdash; where radials from two stations cross, and its circle of uncertainty</span></div>
      <div class="lg-row"><span>&#9711;</span><span>Faded = not heard this sweep</span></div>
      <div class="lg-row"><span>&#8962;</span><span>Your receiver</span></div>
`;
export const legSd = (): string => `
      <div class="lg-sec">RADIOSONDES (RS41 · DFM · M10 · M20)</div>
      <div class="lg-row"><span class="lg-dot" style="background:#7fd4ff;"></span><span>climbing (or level)</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#ff8a4d;"></span><span>falling &mdash; after the balloon burst</span></div>
      <div class="lg-row"><span>&#9711;</span><span>Pick one for its track</span></div>
      <div class="lg-row"><span>&#8962;</span><span>Your receiver</span></div>
`;
export const legShip = (): string => `
      <div class="lg-sec">SHIPS (AIS)</div>
      ${Object.entries(AIS_COLOURS).map(([f, c]) => `<div class="lg-row"><span class="lg-dot" style="background:${c};"></span><span>${f === 'hsc' ? 'high-speed craft' : f}</span></div>`).join('')}
      ${shipLegendRows(['ships']).map(([g, w]) => `<div class="lg-row"><span>${g}</span><span>${esc(w)}</span></div>`).join('')}
      <div class="lg-sec">DSC POSITIONS</div>
      ${shipLegendRows(['dsc']).map(([g, w]) => `<div class="lg-row"><span>${g}</span><span>${esc(w)}</span></div>`).join('')}
      <div class="lg-sec">NAVTEX · STATIONS RECEIVED</div>
      <div class="lg-row"><span class="lg-dot" style="background:#4fc3f7;"></span><span>518 kHz (international)</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#c792ea;"></span><span>490 kHz (national)</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#ffb74d;"></span><span>4209.5 kHz (HF)</span></div>
      <div class="lg-row"><span>?</span><span>Not certain which station</span></div>
      <div class="lg-row"><span>&#9711;</span><span>Dashed rim = likely</span></div>
      <div class="lg-row"><span>&#8962;</span><span>Your receiver</span></div>
      <div class="lg-sec">WARNINGS</div>
      ${NAV_HAZARDS.map((h) => `<div class="lg-row"><span>${navGlyphSvg(h.id, 14, NAV_HAZARD_COLOURS[h.id])}</span><span>${esc(h.words)}</span></div>`).join('')}
      ${NAV_MARK_ROWS.map((h) => `<div class="lg-row"><span>${navMarkRowSvg(h, 14)}</span><span>${esc(h.words)}</span></div>`).join('')}
      <div class="lg-row"><span>&#9675;</span><span>Faded = expired or cancelled (ALL only)</span></div>
      <div class="lg-row"><span>&#9312;</span><span>A number = warnings gathered; tap to zoom in</span></div>
      <div class="lg-sec">WEATHER</div>
      ${windLegendRows().map(([g, w]) => `<div class="lg-row"><span>${g}</span><span>${esc(w)}</span></div>`).join('')}
      <div class="lg-row"><span style="color:#cfe6ff">&#9645;</span><span>Latest forecast per sea area (an older server: no arrow)</span></div>
      <div class="lg-row"><span style="color:#ff6b5a">&#9645;</span><span>Gale or worse</span></div>
      <div class="lg-sec">SEA AREAS</div>
      ${seaLegendRows(true).map(([g, w]) => `<div class="lg-row"><span>${g}</span><span>${esc(w)}</span></div>`).join('')}
      <div class="lg-row"><span></span><span style="opacity:.7">${esc(seaAttributionAll())}</span></div>
`;
export const legNdb = (): string => `
      <div class="lg-sec">NDB BEACONS</div>
      <div class="lg-row"><span>&#8962;</span><span>Your receiver</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#ffb000;"></span><span>&#10003; identified, at its published place</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#ffe066;"></span><span>&#8776; read one letter off the published ident</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:rgba(255,184,51,0.55);"></span><span>? not read yet &mdash; the likeliest beacon</span></div>
      <div class="lg-row"><span class="lg-dot" style="width:5px;height:5px;background:rgba(170,170,170,0.6);"></span><span>published, not heard</span></div>
      <div class="lg-sec">SIGNAL</div>
      <div class="lg-row"><span style="color:#e04040">&#9646;</span><span>&lt; 10 dB</span></div>
      <div class="lg-row"><span style="color:#e0b020">&#9646;&#9646;</span><span>&lt; 20 dB</span></div>
      <div class="lg-row"><span style="color:#33cc44">&#9646;&#9646;&#9646;</span><span>20 dB and over &middot; dim = not heard this minute</span></div>
      <div class="lg-row"><span>&#9711;</span><span>Range rings in nautical miles</span></div>
`;

/** ★ APRS STATIONS (kind 'aprs') */
export const legAprs = (): string => `
      <div class="lg-sec">APRS STATIONS</div>
      <div class="lg-row"><span class="lg-dot" style="background:#59c26b;"></span><span>station</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#4fa3ff;"></span><span>moving</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#39d0d8;"></span><span>weather</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#ffad42;"></span><span>object / item</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#c58cff;border-radius:3px;"></span><span>digipeater / gateway (square)</span></div>
      <div class="lg-row"><span>&#9711;</span><span>Dashed rim = alternate symbol table</span></div>
      <div class="lg-row"><span>?</span><span>A character = a symbol not drawn here</span></div>
`;
/** ★ ISM · MESH NODES (kind 'ism') */
export const legIsm = (): string => `
      <div class="lg-sec">ISM · MESH NODES</div>
      <div class="lg-row"><span class="lg-dot" style="background:#67ea94;"></span><span>Meshtastic</span></div>
      <div class="lg-row"><span class="lg-dot" style="background:#ff9f43;"></span><span>MeshCore</span></div>
      <div class="lg-row"><span>&#9711;</span><span>Hollow = not heard for 15 min</span></div>
      <div class="lg-row"><span>&#8962;</span><span>Your receiver</span></div>
`;

/** ★ The legend HTML a track kind's page draws in #legbody ('' = none of its own; 'airsea' builds its own, MapOverlay). */
export function kindLegendHtml(kind: TrackKind): string {
  switch (kind) {
    case 'aprs': return legAprs();
    case 'avdata': return `\n${legAv()}\n      `;
    case 'vormap': return `\n${legVor()}\n      `;
    case 'sondes': return `\n${legSd()}\n      `;
    case 'ism': return legIsm();
    case 'navtex': case 'ais': case 'dsc': return `\n${legShip()}\n      `;
    default: return '';
  }
}

// ── THE NATIVE MAP's KEY: the same HTML read into the MAP card's rows ────────────────────────────────────────────────────
interface El { tag: string; attrs: Record<string, string>; kids: Array<El | string>; start: number; end: number }
const VOID = new Set(['br', 'img', 'hr', 'input', 'meta', 'wbr', 'path', 'circle', 'rect', 'line', 'polygon', 'polyline', 'ellipse', 'stop']);
const NAMED: Record<string, string> = { lt: '<', gt: '>', amp: '&', quot: '"', apos: "'", nbsp: ' ', middot: '·', mdash: '—', ndash: '–',
  ge: '≥', le: '≤', deg: '°', times: '×', rarr: '→', larr: '←', hellip: '…', uarr: '↑', darr: '↓' };
const unesc = (t: string) => t.replace(/&(#x?[0-9a-f]+|[a-z]+);/gi, (m, e: string) => {
  const k = e.toLowerCase();
  if (k[0] === '#') { const n = k[1] === 'x' ? parseInt(k.slice(2), 16) : parseInt(k.slice(1), 10); return Number.isFinite(n) && n > 0 && n < 0x110000 ? String.fromCodePoint(n) : ''; }
  return NAMED[k] ?? m;
});
/** HTML → elements, each with its source range (its outerHTML). Tolerant; an unclosed element ends at its parent's end. */
function parse(html: string): El {
  const root: El = { tag: 'root', attrs: {}, kids: [], start: 0, end: html.length };
  const stack: El[] = [root];
  const re = /<!--[\s\S]*?-->|<\/([a-zA-Z0-9]+)\s*>|<([a-zA-Z][a-zA-Z0-9]*)((?:\s+[^\s=>/]+(?:\s*=\s*(?:"[^"]*"|'[^']*'|[^\s>]+))?)*)\s*(\/?)>|([^<]+)|</g;
  let m: RegExpExecArray | null;
  while ((m = re.exec(html))) {
    if (m[0].startsWith('<!--')) continue;
    if (m[1]) {
      const t = m[1].toLowerCase();
      for (let i = stack.length - 1; i > 0; i--) if (stack[i].tag === t) { for (let j = i; j < stack.length; j++) stack[j].end = re.lastIndex; stack.length = i; break; }
      continue;
    }
    if (m[2]) {
      const t = m[2].toLowerCase(), attrs: Record<string, string> = {};
      (m[3] || '').replace(/([^\s=>/]+)(?:\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s>]+)))?/g, (_a, k: string, d1, d2, d3) => { attrs[k.toLowerCase()] = d1 ?? d2 ?? d3 ?? ''; return ''; });
      const el: El = { tag: t, attrs, kids: [], start: m.index, end: re.lastIndex };
      stack[stack.length - 1].kids.push(el);
      if (!m[4] && !VOID.has(t)) stack.push(el);
      continue;
    }
    stack[stack.length - 1].kids.push(m[5] != null ? m[5] : m[0]);
  }
  for (const el of stack.slice(1)) el.end = html.length;
  return root;
}
const elKids = (e: El) => e.kids.filter((k): k is El => typeof k !== 'string');
const cls = (e: El) => (e.attrs.class || '').split(/\s+/).filter(Boolean);
const has = (e: El, c: string[]) => cls(e).some((x) => c.includes(x));
const txt = (e: El | string): string => (typeof e === 'string' ? unesc(e) : e.kids.map(txt).join(''));
const norm = (s: string) => s.replace(/\s+/g, ' ').trim();
const css = (e: El, k: string) => ((e.attrs.style || '').match(new RegExp('(?:^|;)\\s*' + k + '\\s*:\\s*([^;]+)')) || [])[1]?.trim() ?? '';
const hidden = (e: El) => 'hidden' in e.attrs || /display\s*:\s*none/.test(e.attrs.style || '') || has(e, ['scroll-arrow']);

/** ★★ The page's legItems (mapLegend.ts LEGEND_READ_JS) on an HTML string: .lg-sec → a heading, .lg-row → a row (its first
 *  span the swatch: an SVG, a .lg-dot, or a glyph), .bar / .ax; hidden parts skipped. Then legendClean, as the page's are. */
export function legendFromHtml(html: string): LegendItem[] {
  const out: Array<Record<string, unknown>> = [];
  const row = (el: El) => {
    const ks = elKids(el), sw = ks[0], it: Record<string, unknown> = { k: 'row', text: '' };
    const full = norm(txt(el));
    if (sw && sw.tag === 'span' && ks.length > 1) {
      const svg = (function find(e: El): El | null { for (const c of elKids(e)) { if (c.tag === 'svg') return c; const f = find(c); if (f) return f; } return null; })(sw);
      const col = css(sw, 'color');
      if (svg) { it.svg = html.slice(svg.start, svg.end); if (col) it.gc = col; }
      else if (has(sw, ['lg-dot', 'sw', 'mk'])) {
        it.dot = css(sw, 'background') || css(sw, 'background-color'); if (col) it.ink = col;
        it.letter = norm(txt(sw)).slice(0, 2); it.size = parseFloat(css(sw, 'width')) || 0;
        it.sq = has(sw, ['mk']) || /^[1-4]px/.test(css(sw, 'border-radius'));
      } else { it.glyph = norm(txt(sw)).slice(0, 3); if (col) it.gc = col; }
      const s = norm(txt(sw));
      it.text = s && full.indexOf(s) === 0 ? full.slice(s.length).trim() : full;
    } else it.text = full;
    if (it.text || it.svg || it.dot) out.push(it);
  };
  const walk = (e: El) => {
    for (const c of elKids(e)) {
      if (hidden(c)) continue;
      if (has(c, ['lg-sec', 't', 'sect'])) out.push({ k: 'h', text: norm(txt(c)) });
      else if (has(c, ['lg-row', 'r', 'lrow'])) row(c);
      else if (has(c, ['bar'])) { const st = css(c, 'background') || css(c, 'background-image'); const m = st.match(/(hsla?|rgba?)\([^)]*\)|#[0-9a-f]{3,8}/gi); if (m && m.length > 1) out.push({ k: 'bar', stops: m.slice(0, 24) }); }
      else if (has(c, ['ax'])) out.push({ k: 'axis', labels: elKids(c).map((q) => norm(txt(q))) });
      else walk(c);
    }
  };
  walk(parse(html));
  return legendClean(out);
}

/** ★ A track kind's KEY rows (the page's own legend for that kind); [] for 'airsea' (the native map builds its own). */
export function trackLegendItems(kind: TrackKind): LegendItem[] {
  const h = kindLegendHtml(kind);
  return h ? legendFromHtml(h) : [];
}
