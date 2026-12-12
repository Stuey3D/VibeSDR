/**
 * test-dab-now-row.ts — the tuned DAB station's expanding row (Stuart 12-12; src/services/dabNowRow.ts), shared by the web
 * client and the app:
 *   · FLAP PROTECTION: opens only after the info is steady; a short gap neither restarts the count nor closes it; closes
 *     only after a long absence; a new image/text replaces the old in place; a retune resets (the new row starts closed);
 *   · SOURCE ORDER: the multiplex first (slideshow > the SPI programme picture > RadioVIS for the image; the SPI "on now" >
 *     RadioVIS for the text), a VIS text that repeats the RadioText dropped;
 *   · ESCAPING: unsafe URLs refused, control characters out of text; the web writer escapes what it writes into HTML and
 *     the app draws only <Text>/<Image>;
 *   · the copy: the web and app both use this module (one rule, two readers).
 * Run: npx tsx scripts/test-dab-now-row.ts
 */
import { readFileSync } from 'node:fs';
import {
  DabRowFlap, dabChooseProg, dabProgUrl, dabProgClean, dabProgSourceLabel, dabProgHttps,
  DAB_ROW_OPEN_STEADY_MS as OPEN, DAB_ROW_ABSENT_COLLAPSE_MS as CLOSE, DAB_ROW_GAP_TOLERANCE_MS as GAP,
  type DabProgInfo,
} from '../src/services/dabNowRow';

let fails = 0, passes = 0;
const ok = (c: boolean, what: string) => { if (c) passes++; else { fails++; console.log('  FAIL ' + what); } };
const read = (p: string) => readFileSync(new URL('../' + p, import.meta.url), 'utf8');

const A: DabProgInfo = { img: 'https://x/a.jpg', imgSrc: 'radiovis', text: 'Show A', textSrc: 'radiovis' };
const B: DabProgInfo = { img: 'https://x/b.jpg', imgSrc: 'radiovis', text: 'Show B', textSrc: 'radiovis' };

// ── the constants are sensible ──
ok(OPEN >= 2000 && OPEN <= 5000, 'open after ~3 s of steady info');
ok(CLOSE >= 60000 && CLOSE <= 300000, 'close after ~2 min absent');
ok(GAP > 1000 && GAP < OPEN, 'the gap tolerance is longer than a missed report or two, shorter than the open delay');

// ── steady open ──
{
  const f = new DabRowFlap();
  let t = 1000;
  ok(!f.step(t, 'k', null).open, 'nothing → closed');
  let v = f.step(t, 'k', A);
  ok(!v.open && v.shown === null, 'info for 0 s → still closed');
  for (t = 1500; t < 1000 + OPEN; t += 500) ok(!f.step(t, 'k', A).open, `still closed at ${t - 1000} ms`);
  v = f.step(1000 + OPEN, 'k', A);
  ok(v.open && v.shown?.img === A.img && v.shown?.text === A.text, '★ opens once steady for OPEN ms');
}
// ── a single stray report never opens ──
{
  const f = new DabRowFlap();
  f.step(0, 'k', A);
  let opened = false;
  for (let t = 500; t <= 20000; t += 500) opened = opened || f.step(t, 'k', null).open;
  ok(!opened, '★ one stray report followed by nothing never opens');
}
// ── gap-tolerant before opening: a missed report does not restart the count ──
{
  const f = new DabRowFlap();
  f.step(0, 'k', A); f.step(500, 'k', A);
  f.step(1000, 'k', null); f.step(1500, 'k', null);            // two missed reports
  f.step(2000, 'k', A); f.step(2500, 'k', A);
  ok(f.step(OPEN, 'k', A).open, '★ a short gap before opening does not restart the steady count');
}
// ── a long gap before opening DOES restart it ──
{
  const f = new DabRowFlap();
  f.step(0, 'k', A);
  const back = GAP + 1000;
  let early = false;
  for (let t = back; t < back + OPEN; t += 500) early = early || f.step(t, 'k', A).open;
  ok(!early, 'a gap longer than the tolerance restarts the count');
  ok(f.step(back + OPEN, 'k', A).open, '…and it opens OPEN ms after the info came back');
}
// ── gap-tolerant once open, and collapse only after a long absence ──
{
  const f = new DabRowFlap();
  for (let t = 0; t <= OPEN; t += 500) f.step(t, 'k', A);
  ok(f.step(OPEN, 'k', A).open, 'open');
  const last = OPEN;
  let shut = false;
  for (let t = last + 500; t < last + CLOSE; t += 500) {
    const v = f.step(t, 'k', null);
    shut = shut || !v.open;
    if (t === last + 1000) ok(v.shown?.img === A.img && v.shown?.text === A.text, '★ the last info stays shown through a gap');
  }
  ok(!shut, '★★ absent for just under CLOSE ms → still open (never at the first gap)');
  const v = f.step(last + CLOSE, 'k', null);
  ok(!v.open && v.shown === null, '★★ closes after CLOSE ms absent');
  ok(!f.step(last + CLOSE + 500, 'k', A).open, 'after closing it needs the steady time again');
}
// ── data that comes and goes (on 2 s, off 4 s) never flaps once open ──
{
  const f = new DabRowFlap();
  let changes = 0, prev = false;
  for (let t = 0; t <= 600000; t += 500) {
    const phase = t % 6000;
    const v = f.step(t, 'k', t < 4000 || phase < 2000 ? A : null);
    if (v.open !== prev) { changes++; prev = v.open; }
  }
  ok(changes === 1, `★★ intermittent data: opened once, never flapped (${changes} changes)`);
}
// ── image / text swap in place ──
{
  const f = new DabRowFlap();
  for (let t = 0; t <= OPEN; t += 500) f.step(t, 'k', A);
  const v = f.step(OPEN + 500, 'k', B);
  ok(v.open && v.shown?.img === B.img && v.shown?.text === B.text, '★ a new image + text replace the old in place, still open');
  const v2 = f.step(OPEN + 1000, 'k', { img: 'https://x/c.jpg', text: '' });
  ok(v2.open && v2.shown?.img === 'https://x/c.jpg' && v2.shown?.text === B.text, 'a new image alone keeps the last text');
  const v3 = f.step(OPEN + 1500, 'k', { img: '', text: 'Only text' });
  ok(v3.open && v3.shown?.img === 'https://x/c.jpg' && v3.shown?.text === 'Only text', 'new text alone keeps the last image');
  // the image stops coming for the whole close window while the text keeps coming → the image goes, the row stays
  let v4 = v3;
  for (let t = OPEN + 2000; t <= OPEN + 1000 + CLOSE + 500; t += 1000) v4 = f.step(t, 'k', { img: '', text: 'Only text' });
  ok(v4.open && !v4.shown?.img && v4.shown?.text === 'Only text', 'a field absent for the whole close window goes on its own');
}
// ── retune resets ──
{
  const f = new DabRowFlap();
  for (let t = 0; t <= OPEN; t += 500) f.step(t, 'ce15|c221', A);
  ok(f.step(OPEN, 'ce15|c221', A).open, 'open on Radio 1');
  const v = f.step(OPEN + 500, 'ce15|c222', B);
  ok(!v.open && v.shown === null, '★★ a retune: the new row starts closed, nothing of the last station shown');
  for (let t = OPEN + 1000; t < OPEN + 500 + OPEN; t += 500) f.step(t, 'ce15|c222', B);
  ok(f.step(OPEN + 500 + OPEN, 'ce15|c222', B).open, '…and opens on its own steady info');
  ok(!f.step(OPEN + 600 + OPEN, 'ce15|c221', null).open, 'retuning back starts closed again');
}

// ── source order ──
{
  const all = dabChooseProg({
    slideUrl: '/vibeserver/dabslide?h=ab', guideImgUrl: '/vibeserver/dabmot?name=p.jpg',
    guide: { name: 'Essential Mix', desc: 'Carlita brings the beats', at: '23:00' },
    vis: { img: 'https://vis/x.jpg', text: 'VIS text' }, dls: 'Now: a song',
  });
  ok(all?.img === '/vibeserver/dabslide?h=ab' && all.imgSrc === 'slideshow', '★ (a) the on-air slideshow wins the image');
  ok(all?.text === '23:00 · Essential Mix — Carlita brings the beats' && all.textSrc === 'guide', '★ (b) the SPI "on now" wins the text');
  const noSlide = dabChooseProg({ guideImgUrl: '/vibeserver/dabmot?name=p.jpg', vis: { img: 'https://vis/x.jpg', text: 'V' } });
  ok(noSlide?.img === '/vibeserver/dabmot?name=p.jpg' && noSlide.imgSrc === 'guide', '(b) the programme picture before RadioVIS');
  ok(noSlide?.text === 'V' && noSlide.textSrc === 'radiovis', '(c) RadioVIS text when no schedule');
  const vis = dabChooseProg({ vis: { img: 'https://vis/x.jpg', text: 'Now: a song' }, dls: 'NOW:  a song ' });
  ok(vis?.img === 'https://vis/x.jpg' && vis.text === '', 'a VIS text that repeats the RadioText is dropped (case/spacing aside)');
  ok(dabChooseProg({}) === null && dabChooseProg({ vis: { img: '', text: '' }, guide: null }) === null, '(d) nothing → null (the row stays large, unexpanded)');
  const g = dabChooseProg({ guide: { name: 'News', desc: 'News', at: '' } });
  ok(g?.text === 'News', 'a description equal to the name is not repeated; no time → no prefix');
  const slideOnly = dabChooseProg({ slideUrl: '/vibeserver/dabslide?h=1', dls: 'x' });
  ok(slideOnly?.img === '/vibeserver/dabslide?h=1' && slideOnly.text === '', 'a slideshow alone: an image and no second text');
  ok(dabProgSourceLabel('radiovis') === 'RADIODNS' && dabProgSourceLabel('guide') === 'ON NOW', 'internet text is labelled as RadioDNS');
}

// ── escaping ──
{
  ok(dabProgUrl('https://x/a" onerror="alert(1)') === '', '★★★ a quote in a URL refuses it (the dabLogoTag XSS)');
  ok(dabProgUrl('javascript:alert(1)') === '' && dabProgUrl('data:image/png;base64,AA') === '', 'javascript: / data: refused');
  ok(dabProgUrl('https://x/a b.jpg') === '' && dabProgUrl('https://x/<b>.jpg') === '', 'space / angle bracket refused');
  ok(dabProgUrl('http://bbc.co.uk/a.jpg') === 'http://bbc.co.uk/a.jpg' && dabProgUrl('/vibeserver/dabmot?name=a.jpg') === '/vibeserver/dabmot?name=a.jpg', 'http(s) and our own path kept');
  ok(dabChooseProg({ vis: { img: 'https://x/"><script>', text: '' } }) === null, 'an unsafe VIS image is never chosen');
  ok(dabChooseProg({ vis: { img: 'http://cdn.radiovis.api.bbci.co.uk/images/a.jpg', text: '' } })?.img === 'https://cdn.radiovis.api.bbci.co.uk/images/a.jpg',
     '★ the BBC\'s http VIS image (measured on 12B, 12-12) is asked for over https');
  ok(dabProgHttps('http://example.org/a.jpg') === 'http://example.org/a.jpg', 'an unknown host is left alone');
  ok(dabProgClean('a\u0000b\u001bc‮d') === 'a b cd', 'control characters and bidi overrides out of text');
  ok(dabProgClean('x'.repeat(400)).length === 300, 'text bounded');
  // the web writes the text via textContent/escapeHtml, never raw innerHTML; the app via <Text>
  const web = read('web/client/src/lazy/dabNowRowLazy.ts');
  ok(/export function paintNowRow/.test(web) && /dabRowMod\.need/.test(read('web/client/src/main.ts')), 'the web paints the tuned row (lazy/dabNowRowLazy.ts, fetched on first DAB draw)');
  const inner = web.match(/innerHTML\s*=\s*[^;]*;/g) ?? [];
  ok(inner.length === 1 && !/\$\{|\+\s*[a-z]/i.test(inner[0].replace(/'[^']*'/g, "''")), '★★ the only innerHTML is fixed markup — no data in it');
  ok(/inner\.textContent\s*=\s*shown\.text/.test(web) && /me\.src\s*=\s*u/.test(web), 'the text goes in by textContent, the URL by .src');
}

// ── one rule, two readers ──
{
  const main = read('web/client/src/main.ts') + read('web/client/src/lazy/dabNowRowLazy.ts');
  const app = read('src/components/DabPanel.tsx');
  ok(/from '\.\.\/\.\.\/\.\.\/\.\.\/src\/services\/dabNowRow/.test(main), 'the web client imports the shared module');
  ok(/from '\.\.\/services\/dabNowRow'/.test(app), 'the app imports the shared module');
  ok(!/const DAB_ROW_|ABSENT_COLLAPSE_MS\s*=|OPEN_STEADY_MS\s*=/.test(main + app), 'neither reader keeps its own copy of the constants');
}

console.log(`test-dab-now-row: ${passes} passed, ${fails} failed`);
if (fails) process.exit(1);
