// test_wefax_clean.ts — ★★ b100 WEFAX CLEAN on the LIVE picture (src/utils/wefaxClean.ts, the server's vibe_wefax_clean.h in
// TypeScript). The same promises as test-wefax-clean.cpp on a synthetic chart — ink never lighter, lines / dashes / a 3×3 dot /
// a serif kept, lone specks gone, haze lighter, noise not harsher — plus: band by band (as the live picture arrives) is
// exactly the whole picture's clean; the input is never changed; the gallery URL. (Pixel-identical to the C++ on 22 real
// charts: ~/VibeSDR-test-audio/wefax-despeckle/tools/parity_ts_vs_cpp.ts, 11-29: 0 pixels differ.)
import { wefaxClean, cleanBand, cleanUrl, cleanKeyLabel, CLEAN_INK, CLEAN_SPECK, BAND_MARGIN } from '../src/utils/wefaxClean';
let pass = 0, fail = 0;
const ok = (c: unknown, what: string) => { if (c) pass++; else fail++; console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); };
let seed = 7; const rnd = (lo: number, hi: number) => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return lo + (seed % (hi - lo + 1)); };

const W = 400, H = 300;
const g = new Uint8Array(W * H);
for (let i = 0; i < g.length; i++) g[i] = rnd(205, 250);
for (let y = 260; y < 300; y++) for (let x = 0; x < 120; x++) g[y * W + x] = rnd(150, 199);
const px = (y: number, x: number, v: number) => { if (y >= 0 && y < H && x >= 0 && x < W) g[y * W + x] = v; };
for (let x = 10; x < 390; x++) { px(50, x, 20); px(80, x, 15); px(81, x, 15); }
for (let x = 10; x < 390; x += 8) for (let d = 0; d < 4; d++) px(110, x + d, 25);
for (let y = 150; y < 162; y++) for (let x = 30; x < 38; x++) px(y, x, 10);
for (let y = 160; y < 163; y++) for (let x = 42; x < 45; x++) px(y, x, 10);
px(150, 38, 10);
const specks: [number, number][] = [[200, 100], [220, 140], [240, 180], [260, 220]];
for (const [y, x] of specks) px(y, x, 30);
for (let y = 205; y < 207; y++) for (let x = 300; x < 302; x++) px(y, x, 40);
const before = g.slice();
const c = wefaxClean(g, W, H);
ok(g.every((v, i) => v === before[i]), 'the received picture is never changed (a new array comes back)');
const lone = (y: number, x: number) => specks.some(([sy, sx]) => sy === y && sx === x) || (y >= 205 && y < 207 && x >= 300 && x < 302);
let inkLighter = 0, farDarker = 0;
for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
  const i = y * W + x;
  let near = false;
  for (let dy = -2; dy <= 2 && !near; dy++) for (let dx = -2; dx <= 2; dx++) { const yy = y + dy, xx = x + dx; if (yy >= 0 && yy < H && xx >= 0 && xx < W && before[yy * W + xx] < CLEAN_SPECK) { near = true; break; } }
  if (before[i] < CLEAN_INK && !lone(y, x) && c[i] > before[i]) inkLighter++;
  if (!near && c[i] < before[i]) farDarker++;
}
ok(inkLighter === 0, `no ink made lighter (${inkLighter})`);
ok(farDarker === 0, `nothing away from ink made darker (${farDarker})`);
const ink = (y: number, x: number) => c[y * W + x] < CLEAN_INK;
let keep = true;
for (let x = 12; x < 388; x++) keep &&= ink(50, x) && ink(80, x) && ink(81, x);
for (let x = 10; x < 386; x += 8) for (let d = 0; d < 4; d++) keep &&= ink(110, x + d);
for (let y = 150; y < 162; y++) for (let x = 30; x < 38; x++) keep &&= ink(y, x);
for (let y = 160; y < 163; y++) for (let x = 42; x < 45; x++) keep &&= ink(y, x);
ok(keep && ink(150, 38), 'lines, every dash, the letter block, its serif and a 3×3 dot are kept');
let gone = specks.every(([y, x]) => c[y * W + x] >= CLEAN_SPECK);
for (let y = 205; y < 207; y++) for (let x = 300; x < 302; x++) gone &&= c[y * W + x] >= CLEAN_SPECK;
ok(gone, 'the lone specks are gone');
// noise not harsher
const NW = 200, NH = 120, n = new Uint8Array(NW * NH).map(() => rnd(0, 255));
const nc = wefaxClean(n, NW, NH);
const spread = (a: Uint8Array) => { let m = 0, q = 0, k = 0; for (let y = 4; y < NH - 4; y++) for (let x = 4; x < NW - 4; x++) { const v = a[y * NW + x]; m += v; q += v * v; k++; } m /= k; return Math.sqrt(q / k - m * m); };
ok(spread(nc) <= spread(n) * 1.02, `a pure-noise field is not made harsher (${spread(n).toFixed(0)} → ${spread(nc).toFixed(0)})`);
// band by band = whole
const rows = (j: number) => (j >= 0 && j < H ? before.subarray(j * W, (j + 1) * W) : undefined);
let bandBad = 0;
for (let y0 = 0; y0 < H; y0 += 23) cleanBand(rows, y0, Math.min(H - 1, y0 + 22), W, (y, line) => { for (let x = 0; x < W; x++) if (line[x] !== c[y * W + x]) bandBad++; });
ok(bandBad === 0, `band by band (BAND_MARGIN ${BAND_MARGIN}) is exactly the whole picture's clean (${bandBad} pixels differ)`);
ok(cleanUrl('/vibeserver/gallery/file/a.png', true) === '/vibeserver/gallery/file/a.png?clean=1' && cleanUrl('/x?download=1', true) === '/x?download=1&clean=1' && cleanUrl('/x', false) === '/x', 'the gallery URL (?clean=1 only when ON)');
ok(cleanKeyLabel(true) === 'CLEAN: ON' && cleanKeyLabel(false) === 'CLEAN: OFF', 'the switch says ON / OFF (MAP OUTLINE\'s form)');
// ── the clients' wiring (source checks — the app is not run here) ──
import fs from 'node:fs';
const rd = (f: string) => fs.readFileSync(new URL(`../${f}`, import.meta.url), 'utf8');
const canvas = rd('src/components/DecoderImageCanvas.tsx'), panel = rd('src/components/DecoderPanel.tsx'), gal = rd('src/components/GalleryOverlay.tsx'), web = rd('web/client/src/main.ts'), html = rd('web/client/index.html');
ok(/crisp\.set\(out\.subarray\(0, w\), y \* w\)/.test(canvas) && /if \(wefaxCleanNow\(\)\)[\s\S]{0,300}cleanBand\(crow, Math\.max\(0, y0 - BAND_MARGIN\)/.test(canvas), 'app live: the crisp rows kept, the band re-cleaned when ON');
ok(/\}, \[clean\.on\]\);/.test(canvas) && /redrawAll\(buf, effAlign\(buf\)\);\s*if \(!viewingPrev\) rebuild\(buf, true\);/.test(canvas), 'app live: switching repaints the whole chart');
// ★★ b101 (Stuart 12-01 "pressing CLEAN does nothing visible"): …and the PREVIOUS chart, the one usually being looked at
ok(/const pb = prev\.current;\s*if \(pb\?\.al && pb !== buf\) \{\s*paintRows\(pb, 0, pb\.maxLine\);\s*if \(viewingPrev\) rebuild\(pb, true\);[\s\S]{0,200}\}, \[clean\.on\]\)/.test(canvas),
   'app: switching repaints PREV too (its own aligned rows), shown when PREV is on screen');
ok(/decPrevCrisp = decIsRgb \? \[\] : decLiveCrisp;/.test(web) && /\$\('decClean'\)\.onclick = \(\) => \{[\s\S]{0,250}repaintDecPrev\(\);/.test(web)
   && /function repaintDecPrev\(\) \{[\s\S]{0,900}if \(wefaxCleanOn\(\)\) cleanBand\([\s\S]{0,300}if \(decViewingPrev\) blitToVisible\(decPrevCv\);/.test(web),
   'web: PREV keeps its crisp rows and CLEAN repaints it (cleaned or as drawn), shown when PREV is on screen');
ok(/isImageMode && isWefax && \(\s*\/\* ★★ b100 WEFAX CLEAN/.test(panel), 'app: the live CLEAN key only for WEFAX, beside ADJ');
ok(/const openFax = !!open && open\.k === 'wefax'/.test(gal) && /cleanUrl\(fileUrl\(open\), openFax && wc\.on\)/.test(gal) && /cleanUrl\(outlineDownloadUrl\(fileUrl\(open\), ol\.on, !!openOutline\), openFax && wc\.on\)/.test(gal), 'app gallery: a WEFAX chart only; the picture and OPEN / SAVE follow the switch');
ok(/decLiveCrisp\[y\] = out\.slice\(0, w\)/.test(web) && /if \(wefaxCleanOn\(\)\) \{\s*const ca = Math\.max\(0, ys - BAND_MARGIN\)/.test(web) && /id="decClean"/.test(html) && /id="galClean"/.test(html), 'web: the live rows kept and re-cleaned; both keys in the page');
console.log(`test_wefax_clean: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
