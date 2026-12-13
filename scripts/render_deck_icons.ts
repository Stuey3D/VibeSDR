/**
 * RENDER HARNESS (b101-app-deck-icons, 12-02) — not the app: a browser mock of the deck's frequency window, status row,
 * spectrum edge labels and the menu, drawn with the app's own fonts (assets/fonts) and the app's own WORDS — every string
 * comes from the code it shows (constants/deckSupplement, ControlsBar nrGlassTag, statusTags, utils/edgeLabels). The
 * VFD's 60° mesh and the glow sprites are approximated with CSS; layout proportions follow ControlsBar's rules (the
 * label column = max(unit, supplementWidth)). Headless Edge, silent. PNGs to $OUT (default ~/Desktop/app-deck-icons).
 *
 * Run: node --no-warnings scripts/render_deck_icons.ts
 */
import { readFileSync, writeFileSync, mkdirSync, existsSync } from 'node:fs';
import { spawnSync } from 'node:child_process';
import os from 'node:os';
import path from 'node:path';
import { deckSupplement, satSupplement, syncSupplement, type Supplement } from '../src/constants/deckSupplement.ts';
import { dspGlassParts, nrBadgePlain, SERVER_NR } from '../src/constants/nrBadge.ts';
import { edgeInfoFor, edgeLabelPlan } from '../src/utils/edgeLabels.ts';

const root = path.resolve(path.dirname(new URL(import.meta.url).pathname), '..');
const OUT = process.env.OUT ?? path.join(os.homedir(), 'Desktop', 'app-deck-icons');
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
mkdirSync(OUT, { recursive: true });
const tmp = path.join(os.tmpdir(), 'deck-icons-harness'); mkdirSync(tmp, { recursive: true });


const font = (f: string) => `url(file://${path.join(root, 'assets/fonts', f)})`;
const CSS = `
@font-face { font-family: Atk; src: ${font('AtkinsonHyperlegible-Regular.ttf')}; }
@font-face { font-family: Atk; font-weight: 700; src: ${font('AtkinsonHyperlegible-Bold.ttf')}; }
@font-face { font-family: Doto; src: ${font('Doto-Black.ttf')}; }
@font-face { font-family: Seg; src: ${font('DSEG14Classic-BoldItalic.ttf')}; }
@font-face { font-family: Nixie; src: ${font('NixieOne-Regular.ttf')}; }
* { box-sizing: border-box; margin: 0; }
body { background: #111; color: #ddd; font-family: Atk; padding: 16px; }
h2 { font: 700 13px Atk; color: #9ab; margin: 14px 0 6px; letter-spacing: .5px; }
.chassis { border-radius: 14px; padding: 10px; display: inline-block; margin: 0 12px 12px 0; vertical-align: top; }
.default { background: rgba(28,32,40,.85); border: 1px solid #3a4250; }
.silver { background: linear-gradient(#c9ccd1,#9a9ea6); border: 1px solid #777; }
.black { background: linear-gradient(#202022,#0b0b0c); border: 1px solid #333; }
.win { display: flex; align-items: flex-end; gap: 6px; padding: 6px 10px; border-radius: 6px; background: #050505; height: 58px; }
.win.hyper { background: rgba(0,0,0,.55); }
.win.nixie { background: #060403; }
.digits { flex: 1; text-align: center; line-height: 46px; }
.col { display: flex; flex-direction: column; align-items: flex-end; justify-content: flex-end; flex-shrink: 0; padding-bottom: 4px; }
.sup { font: 700 10px Atk; letter-spacing: .5px; color: rgba(255,255,255,.55); white-space: nowrap; text-align: right; }
.cells { position: relative; font-family: Seg; white-space: pre; }
.cells .g { position: absolute; left: 0; top: 0; opacity: .10; }
.mode { width: 110px; height: 58px; border-radius: 6px; background: #050505; margin-left: 8px; display: flex; align-items: center; justify-content: center; }
.row { display: flex; align-items: center; gap: 10px; padding: 6px 8px; border-radius: 6px; background: #050505; height: 22px; }
.tag { border: 1px solid; padding: 0 4px; border-radius: 3px; font: 700 11px Atk; letter-spacing: 1px; }
.note { font: 11px Atk; color: #888; margin: 4px 0 12px; max-width: 900px; }
`;

type Face = 'hyper' | 'nixie' | 'dot' | 'seg';
const COL: Record<string, { core: string; glow: string; rgb: string }> = {
  green: { core: '#3dff72', glow: 'rgba(61,255,114,0.70)', rgb: '61,255,114' },
  amber: { core: '#ffae1a', glow: 'rgba(255,174,26,0.80)', rgb: '255,174,26' },
  neon:  { core: '#ff7a26', glow: 'rgba(255,100,16,0.80)', rgb: '255,106,20' },
  white: { core: '#f4f1ea', glow: 'rgba(0,0,0,0)', rgb: '215,228,255' },
};

/** Seg cells: lit text over all-on ghosts ('~' = DSEG14's every-segment glyph), each cell one char wide. */
function segCells(text: string, size: number, c: { core: string; glow: string }, ghostN = [...text.replace(/\./g, '')].length) {
  const ghost = '~'.repeat(ghostN);
  return `<span class="cells" style="font-size:${size}px;color:${c.core};text-shadow:0 0 4px ${c.glow}"><span class="g">${ghost}</span>${text.replace(/ /g, '!')}</span>`;
}

function freqWindow(face: Face, chassis: string, colour: string, sup: Supplement | null, phone: boolean) {
  const c = face === 'nixie' ? COL.neon : face === 'hyper' && chassis === 'default' ? COL.white : COL[colour];
  const W = phone ? 360 : 640;
  const unitFont = phone ? 13 : 16;
  const unitW = Math.round(unitFont * 2.6);
  const supH = Math.max(8, Math.round(unitFont * 0.72));
  const supW = sup ? Math.ceil(supH * 0.62 * ({ sat: 11, sync: 11, air: 11 } as const)[sup.kind]) : 0;
  const labelW = Math.max(unitW, supW);
  const digits = face === 'seg'
    ? `<span style="font: ${phone ? 32 : 40}px Seg; color:${c.core}; text-shadow:0 0 6px ${c.glow}">145.80000</span>`
    : face === 'dot' ? `<span style="font: ${phone ? 30 : 38}px Doto; color:${c.core}; text-shadow:0 0 5px ${c.glow}">145.800.00</span>`
    : face === 'nixie' ? `<span style="font: ${phone ? 34 : 42}px Nixie; color:${c.core}; text-shadow:0 0 8px ${c.glow}">145.80000</span>`
    : `<span style="font: 700 ${phone ? 30 : 38}px Atk; color:${c.core}; letter-spacing:1.5px">145.800.00</span>`;
  const unit = face === 'seg' ? segCells('KHZ', unitFont * 0.66 * 1.4, c, 3)
    : face === 'dot' ? `<span style="font:${unitFont}px Doto;color:${c.core}">kHz</span>`
    : `<span style="font:700 ${unitFont}px Atk;color:rgba(255,255,255,.55)">kHz</span>`;
  const supEl = sup ? `<div class="sup" style="font-size:${supH}px;max-width:${supW}px;font-family:Atk;opacity:${sup.dim ? .5 : 1}">${sup.text}</div>` : '';
  const mode = face === 'seg' ? segCells('USB', 14, c, 3) : `<span style="font:700 14px ${face === 'dot' ? 'Doto' : face === 'nixie' ? 'Nixie' : 'Atk'};color:${c.core}">USB</span>`;
  return `<div class="chassis ${chassis}"><div style="display:flex;width:${W}px">
    <div class="win ${face}" style="flex:1"><div class="digits">${digits}</div>
      <div class="col" style="width:${labelW}px">${supEl}${unit}</div></div>
    <div class="mode">${mode}</div></div></div>`;
}

const NODE = (c: string, px: number) => `<svg width="${px}" height="${px}" viewBox="0 0 24 24" style="vertical-align:-1px"><g fill="none" stroke="${c}" stroke-width="1.7"><circle cx="6" cy="7" r="2"/><circle cx="18" cy="7" r="2"/><circle cx="12" cy="18" r="2"/><path d="M8 7h8M7 9l4 7M17 9l-4 7"/></g></svg>`;
function statusRow(face: Face, chassis: string, colour: string, tags: string[]) {
  const c = face === 'nixie' ? COL.neon : COL[colour];
  const rate = '20K/S 10FPS';
  const nr = tags[0]?.startsWith('NR') || tags[0] === SERVER_NR ? (tags[0] === 'NR' ? '' : tags[0]) : null;
  const rest = nr === null ? tags : tags.slice(1);
  if (face === 'seg' || face === 'dot') {
    const g = dspGlassParts(nr, rest, face);
    const cell = (p: (typeof g.parts)[number]) => typeof p === 'string'
      ? (face === 'seg' ? segCells(p, 10, c, p.length) : `<span style="white-space:pre">${p}</span>`)
      : `<span style="display:inline-block;width:${face === 'seg' ? 16 : 14}px;text-align:center">${NODE(c.core, 11)}</span>`;
    let html = '';
    if (face === 'seg') {
      // group parts per frame: walk cells
      let at = 0, k = 0, cur = '';
      for (const p of g.parts) {
        const n = typeof p === 'string' ? p.length : 2;
        const f = g.frames[k];
        if (f && at >= f[0] && at + n - 1 <= f[1]) cur += cell(p);
        else html += cell(p);
        at += n;
        if (f && at - 1 === f[1]) { html += `<span style="border:1.2px solid ${c.core};box-shadow:0 0 3px ${c.glow};padding:1px 3px">${cur}</span>`; cur = ''; k++; }
      }
    } else html = g.parts.map(cell).join('');
    const body = face === 'seg' ? segCells(rate, 10, c, rate.length) : `<span style="white-space:pre">${rate}</span>`;
    return `<div class="chassis ${chassis}"><div class="row" style="width:360px;${face === 'dot' ? `font:12px Doto;color:${c.core};text-shadow:0 0 4px ${c.glow}` : ''}">${body}<span style="flex:1"></span>${html}</div></div>`;
  }
  const f = face === 'nixie' ? 'Nixie' : 'Atk';
  const boxes = tags.map(t => `<span class="tag" style="font-family:${f};color:${c.core};border-color:rgba(${c.rgb},.55);background:rgba(${c.rgb},.12)">${t === SERVER_NR ? NODE(c.core, 11) + 'NR' : nrBadgePlain(t)}</span>`).join('');
  return `<div class="chassis ${chassis}"><div class="row" style="width:360px;font:11px ${f};color:${c.core}">${rate}<span style="flex:1"></span>${boxes}</div></div>`;
}

function spectrum(mode: string, auto: boolean, cut: boolean, lo: number, hi: number, W: number, withLabel: boolean) {
  const H = 170, base = 140, bw = 24000, tune = W / 2, pxHz = W / bw;
  const loX = tune + lo * pxHz, hiX = tune + hi * pxHz;
  const info = edgeInfoFor({ low: lo, high: hi }, mode, auto, auto ? { on: true, cut } : null, false);
  const rowTop = (r: number) => base - 14 * r;
  const vfo = { x0: tune - 48, x1: tune + 48, r0: 0, r1: 0 };
  const placed = withLabel ? [{ lx: hiX + 6, w: 90, row: 0, span: 1 }] : null;
  const plan = edgeLabelPlan(info, loX, hiX, W, (t) => Math.ceil(t.length * 9 * 0.62), 0, [vfo], placed, (r) => rowTop(r + 2) >= 2);
  let html = `<div style="position:relative;width:${W}px;height:${H}px;background:linear-gradient(#0a1630,#04070f);overflow:hidden;border-radius:6px">`;
  // noise trace
  let d = ''; for (let x = 0; x <= W; x += 3) d += `${x ? 'L' : 'M'}${x},${120 + Math.sin(x * 0.7) * 6 + Math.cos(x * 0.13) * 8}`;
  html += `<svg width="${W}" height="${H}" style="position:absolute"><path d="${d}" stroke="#4fb0ff" fill="none" stroke-width="1"/></svg>`;
  html += `<div style="position:absolute;left:${loX}px;top:0;width:${hiX - loX}px;height:${H}px;background:rgba(255,214,10,.13);border-left:1px solid rgba(255,214,10,.5);border-right:1px solid rgba(255,214,10,.5)"></div>`;
  html += `<div style="position:absolute;left:${tune}px;top:0;width:1px;height:${H}px;background:#ffd60a"></div>`;
  html += `<div style="position:absolute;left:${vfo.x0}px;top:${rowTop(0)}px;width:96px;height:13px;background:rgba(0,0,0,.65);font:9px Atk;color:#ffd60a;text-align:center">LISTEN 7.074M</div>`;
  if (placed) html += `<div style="position:absolute;left:${placed[0].lx}px;top:${rowTop(0)}px;width:90px;height:13px;background:rgba(0,0,0,.7);font:bold 9px Atk;color:#9fe;text-align:center">FT8 · 7074</div>`;
  if (plan) for (const b of [plan.lower, plan.upper]) {
    html += `<div style="position:absolute;left:${b.x - 3}px;top:${rowTop(plan.r + 2)}px;width:${b.w + 6}px;height:41px;background:rgba(0,0,0,.65);padding:0 3px">`
      + b.lines.map((t, i) => `<div style="font:9px Atk;line-height:14px;height:14px;color:#ffd60a;text-align:${b.flushRight ? 'right' : 'left'};opacity:${i === 1 && !info?.cutting ? .75 : 1}">${t}</div>`).join('') + '</div>';
  }
  return html + '</div>';
}

function menu(after: boolean) {
  const btn = (t: string) => `<div style="border:1px solid #555;border-radius:8px;padding:9px;margin:5px 0;text-align:center;font:700 13px Atk;color:#eee;background:#1d2128">${t}</div>`;
  const sec = (t: string) => `<div style="font:700 11px Atk;color:#8fa3bf;letter-spacing:1px;margin:12px 0 4px">${t}</div>`;
  const ctl = ['⌨ KEYBOARD', 'CONTROLLER GUIDE', 'CONTROLLERS…'];
  return `<div style="width:340px;background:#14171c;border-radius:12px;padding:12px">`
    + sec('SPECTRUM / WATERFALL')
    + `<div style="display:flex;gap:6px">${['MIN', '−', '+', 'MAX'].map(t => `<div style="flex:1">${btn(t)}</div>`).join('')}</div>`
    + btn('🔒 LOCKED') + btn('DISPLAY SETTINGS') + (after ? '' : ctl.map(btn).join('')) + btn('▼ HIDE CONTROLS')
    + sec('CONTROLS') + btn('CONTROL CUSTOMISATION  ›') + (after ? ctl.map(btn).join('') : '') + '</div>';
}

function shoot(name: string, body: string, w: number, h: number) {
  const f = path.join(tmp, `${name}.html`);
  writeFileSync(f, `<!doctype html><meta charset="utf-8"><style>${CSS}</style><body>${body}</body>`);
  const out = path.join(OUT, `${name}.png`);
  const r = spawnSync(EDGE, ['--headless=new', '--mute-audio', '--disable-gpu', '--hide-scrollbars', `--window-size=${w},${h}`,
    `--screenshot=${out}`, '--allow-file-access-from-files', `file://${f}`], { stdio: 'ignore', timeout: 60000 });
  console.log(existsSync(out) ? `  ${out}` : `  FAILED ${name} (${r.status})`);
}

if (!existsSync(EDGE)) { console.log('Edge not found'); process.exit(3); }

const st = (lock: boolean, off: number) => ({ lock, offHz: off, q: 1, loHz: 0, hiHz: 0, auto: false, cut: false, pilot: false, notchHz: 0 });
const SUPS: Array<[string, Supplement | null]> = [
  ['doppler-up', deckSupplement({ sat: { dir: 1, dim: false, offHz: 8460, label: '' }, sync: null, airTag: null })],
  ['doppler-down', deckSupplement({ sat: { dir: -1, dim: false, offHz: -840, label: '' }, sync: null, airTag: null })],
  ['doppler-armed', satSupplement({ dir: 0, dim: true, label: '' })],
  ['sync', syncSupplement(st(true, 5.4), 'sam', true)],
  ['sync-search', syncSupplement(st(false, 0), 'sam', true)],
  ['dsb', syncSupplement(st(true, -12.3), 'dsb', true)],
  ['airband', deckSupplement({ sat: null, sync: null, airTag: 'CH 128.590' })],
];
const FACES: Array<[Face, string, string]> = [
  ['hyper', 'default', 'white'], ['hyper', 'silver', 'green'], ['hyper', 'black', 'amber'],
  ['nixie', 'black', 'neon'], ['dot', 'black', 'green'], ['dot', 'silver', 'amber'], ['seg', 'black', 'green'], ['seg', 'default', 'amber'],
];
console.log('deck supplemental line:');
for (const phone of [true, false]) {
  let body = `<h2>SUPPLEMENTAL LINE — ${phone ? 'PHONE (390 pt)' : 'iPad / Mac window'}</h2><div class="note">Harness mock: app fonts and the app's own strings (deckSupplement). Each row: one state on every face.</div>`;
  for (const [name, sup] of SUPS) {
    body += `<h2>${name}: “${sup?.text}”</h2>` + FACES.map(([f, ch, c]) => freqWindow(f, ch, c, sup, phone)).join('');
  }
  shoot(`deck-supplement-${phone ? 'phone' : 'wide'}`, body, phone ? 1700 : 2800, 2500);
}
console.log('status row NR / NB / AN:');
{
  let body = '<h2>STATUS ROW — NR badge with Adaptive NR level (VCR / DOT: NR + three FIXED cells)</h2>';
  for (const tags of [['NR72', 'NB', 'AN'], ['NR75'], ['NR100', 'NB'], [SERVER_NR, 'NB', 'AN'], [SERVER_NR]]) {
    body += `<h2>${tags.map(t => t === SERVER_NR ? '[server] NR' : t).join(' ')}</h2>` + FACES.map(([f, ch, c]) => statusRow(f, ch, c === 'white' ? 'green' : c, tags)).join('');
  }
  shoot('status-nr-badges', body, 1700, 1300);
}
console.log('spectrum edge labels:');
{
  let body = '<h2>PASSBAND EDGE READOUTS (edgeLabelPlan)</h2>';
  body += '<h2>USB manual, 2.7 kHz</h2>' + spectrum('usb', false, false, 0, 2700, 390, false);
  body += '<h2>AM, AUTO cutting (Auto bright)</h2>' + spectrum('am', true, true, -2500, 2700, 390, false);
  body += '<h2>CW manual 50 Hz each side — too narrow on screen at this zoom: none drawn</h2>' + spectrum('cwu', false, false, -50, 50, 390, false);
  body += '<h2>LSB with a signal label at the edge — lifted clear</h2>' + spectrum('lsb', false, false, -2800, 0, 390, true);
  body += '<h2>Wide window (iPad)</h2>' + spectrum('am', true, false, -4500, 4500, 820, true);
  shoot('spectrum-edge-labels', body, 900, 1150);
}
console.log('menu move:');
shoot('menu-before', `<h2>BEFORE</h2>${menu(false)}`, 400, 760);
shoot('menu-after', `<h2>AFTER</h2>${menu(true)}`, 400, 760);
