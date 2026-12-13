/**
 * RENDER HARNESS (b101-ovl-debounce, 12-02) — not the app: a browser mock of the LED VU / ANALOGUE mode box's reading
 * while the converter overloads (sig.adcOvl), drawn with the app's own fonts (assets/fonts), the app's own deck colours
 * (resolveFaceplate — dk.reading, dk.sqlClosed + sqlGlow) and the app's own FIXED CELLS (segField segReadingCells /
 * SEG_READ_OVER over SEG_READ_GHOST, dotField dotReadingCells / DOT_READ_OVER, sigBar SIG_OVL_WORD). Each face: the
 * number, SQL (squelch shut), OVER (overload held) — side by side, so the cells can be seen not to move.
 * Headless Edge, silent. PNGs to $OUT (default ~/Desktop/app-ovl-readout).
 *
 * Run: node --no-warnings scripts/render_ovl_readout.ts
 */
import { writeFileSync, mkdirSync, existsSync } from 'node:fs';
import { spawnSync } from 'node:child_process';
import os from 'node:os';
import path from 'node:path';
import { parseSettings, resolveFaceplate, type DisplayStyle } from '../src/constants/faceplate.ts';
import { segReadingCells, SEG_READ_GHOST, SEG_READ_OVER } from '../src/constants/segField.ts';
import { dotReadingCells, DOT_READ_CELLS, DOT_READ_OVER, DOT_READ_SQL } from '../src/constants/dotField.ts';
import { SIG_OVL_WORD } from '../src/constants/sigBar.ts';

const root = path.resolve(path.dirname(new URL(import.meta.url).pathname), '..');
const OUT = process.env.OUT ?? path.join(os.homedir(), 'Desktop', 'app-ovl-readout');
const EDGE = (process.env.VIBE_TEST_CHROME || '/Users/stuey3d/Library/Caches/ms-playwright/chromium_headless_shell-1228/chrome-headless-shell-mac-arm64/chrome-headless-shell');
mkdirSync(OUT, { recursive: true });
const tmp = path.join(os.tmpdir(), 'ovl-readout-harness'); mkdirSync(tmp, { recursive: true });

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
.note { font: 11px Atk; color: #888; margin: 4px 0 12px; max-width: 1100px; }
.chassis { border-radius: 14px; padding: 10px; display: inline-flex; gap: 10px; margin: 0 12px 12px 0; vertical-align: top; }
.default { background: rgba(28,32,40,.85); border: 1px solid #3a4250; }
.silver { background: linear-gradient(#c9ccd1,#9a9ea6); border: 1px solid #777; }
.black { background: linear-gradient(#202022,#0b0b0c); border: 1px solid #333; }
.box { width: 118px; height: 62px; border-radius: 6px; background: #050505; display: flex; flex-direction: column;
       align-items: center; justify-content: center; gap: 4px; }
.cap { font: 9px Atk; color: #777; text-align: center; margin-top: 3px; }
.cells { display: inline-flex; }
.cell { position: relative; display: inline-block; text-align: center; }
.cell .g { position: absolute; left: 0; right: 0; top: 0; }
`;

type Face = { display: DisplayStyle; chassis: string; text: string };
const FACES: Face[] = [
  { display: 'hyper', chassis: 'default', text: 'white' }, { display: 'hyper', chassis: 'silver', text: 'green' },
  { display: 'hyper', chassis: 'black', text: 'amber' }, { display: 'nixie', chassis: 'black', text: 'amber' },
  { display: 'dot', chassis: 'black', text: 'green' }, { display: 'dot', chassis: 'silver', text: 'amber' },
  { display: 'seg', chassis: 'black', text: 'green' }, { display: 'seg', chassis: 'default', text: 'blue' },
  { display: 'seg', chassis: 'black', text: 'red' }, { display: 'dot', chassis: 'black', text: 'red' },
];
type State = 'num' | 'sql' | 'ovl';
const READING = 'S9+27';

function deckOf(f: Face) {
  return resolveFaceplate(parseSettings(JSON.stringify({ chassis: f.chassis, display: f.display, text: f.text, meter: 'vu' }))).deck;
}
const shadow = (glow: string | null | undefined, r = 4) => glow ? `text-shadow:0 0 ${r}px ${glow}` : '';

function readout(f: Face, st: State): string {
  const dk = deckOf(f);
  const warn = st !== 'num';
  const col = warn ? dk.sqlClosed : dk.reading;
  const glow = warn ? dk.sqlGlow : dk.modeGlow;
  const ghost = `rgba(${dk.rgb},0.10)`;
  if (f.display === 'seg') {
    const SQL = ['', 'S', 'Q', 'L', '', ''];
    const lit = st === 'ovl' ? SEG_READ_OVER : st === 'sql' ? SQL : segReadingCells(READING, 'smeter').cells;
    const fs = 15;
    return `<span class="cells" style="font:${fs}px Seg">${SEG_READ_GHOST.map((g, i) =>
      `<span class="cell" style="width:${Math.round(fs * 0.95)}px"><span class="g" style="color:${ghost}">${g === '-1' ? '~' : '~'}</span>`
      + `<span style="color:${col};${shadow(glow)}">${(lit[i] || '!').replace(/^-1$/, '1')}</span></span>`).join('')}</span>`;
  }
  if (f.display === 'dot') {
    const lit = st === 'ovl' ? DOT_READ_OVER : st === 'sql' ? DOT_READ_SQL : dotReadingCells(READING, 'smeter').cells;
    const fs = 14;
    return `<span class="cells" style="font:${fs}px Doto">${Array.from({ length: DOT_READ_CELLS }, (_, i) =>
      `<span class="cell" style="width:${Math.round(fs * 0.62)}px"><span class="g" style="color:${ghost}">█</span>`
      + `<span style="color:${col};${shadow(glow)}">${lit[i] || '&nbsp;'}</span></span>`).join('')}</span>`;
  }
  const fam = f.display === 'nixie' ? 'Nixie' : 'Atk';
  const w = f.display === 'nixie' ? 'normal' : st === 'num' ? 700 : 800;
  const txt = st === 'ovl' ? SIG_OVL_WORD : st === 'sql' ? 'SQL' : READING;
  return `<span style="font:${w} 13px ${fam};color:${col};${shadow(glow)};opacity:${st === 'sql' ? 0.65 : 1}">${txt}</span>`;
}
function modeLabel(f: Face): string {
  const dk = deckOf(f);
  const fam = f.display === 'seg' ? 'Seg' : f.display === 'dot' ? 'Doto' : f.display === 'nixie' ? 'Nixie' : 'Atk';
  return `<span style="font:${f.display === 'hyper' ? 700 : 'normal'} 14px ${fam};color:${dk.mode};${shadow(dk.modeGlow)}">USB</span>`;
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

let body = `<h2>LED VU / ANALOGUE MODE BOX — the reading while the converter overloads (sig.adcOvl, server-held ≥ 3 s)</h2>
<div class="note">Harness mock: app fonts, the app's deck colours (resolveFaceplate) and the app's FIXED reading cells
(segField / dotField). Left to right on each face: the number (${READING}), SQL (squelch shut, breathing), ${SIG_OVL_WORD} (overload —
the squelch's warning colour, steady). OVER is right-aligned in the same cells as the number; on VCR the dB / F / S legends go dark.
The bar meter needs none of this: its whole bar turns overload red.</div>`;
for (const f of FACES) {
  body += `<div class="chassis ${f.chassis}">` + (['num', 'sql', 'ovl'] as State[]).map(st =>
    `<div><div class="box">${modeLabel(f)}${readout(f, st)}</div><div class="cap">${f.display} · ${f.chassis} · ${f.text} — ${st === 'num' ? 'reading' : st === 'sql' ? 'SQL' : 'OVER'}</div></div>`).join('') + '</div>';
}
console.log('mode box overload word:');
shoot('ovl-readout-faces', body, 1700, 1050);
