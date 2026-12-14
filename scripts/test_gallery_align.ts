// test_gallery_align.ts — ★★ b101 SHIFT + SLANT for a WEFAX chart in the gallery viewer (src/utils/galleryAlign.ts; Stuart 12-04:
// a weak chart the server could not align is saved split round its margin bar, or leaning): the nudges and their bounds, the
// per-item memory (bounded, junk-proof), the URL the picture AND every download use, offered only on a WEFAX PNG from a server
// that says "al":true, and both clients + the server wired. The server's move itself: vibeserver/test-gallery-dx.cpp SHIFT.
//   node --no-warnings scripts/test_gallery_align.ts
import { readFileSync } from 'node:fs';
import { GALLERY_ALIGN_KEEP, GALLERY_ALIGN_NONE, GALLERY_SHIFT_MAX, GALLERY_SLANT_MAX, galleryAlignsOf, galleryAlignOf, galleryAlignSet,
         galleryAlignNudge, galleryAlignOk, galleryAlignQuery, galleryAlignUrl, galleryAlignLabel, galleryAlignDownloadName,
         galleryAlignIsNone } from '../src/utils/galleryAlign.ts';
import { galleryRotUrl } from '../src/utils/galleryRotate.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };

const f = '20261203-122752-wefax-12627k4-1361.png';
let a = galleryAlignNudge(GALLERY_ALIGN_NONE, 's', 100);
a = galleryAlignNudge(a, 's', 10); a = galleryAlignNudge(a, 'k', -1);
ok(a.s === 110 && a.k === -1, 'nudges add up: SHIFT +100 +10, SLANT −1');
ok(galleryAlignNudge({ s: GALLERY_SHIFT_MAX, k: 0 }, 's', 100).s === GALLERY_SHIFT_MAX
   && galleryAlignNudge({ s: 0, k: -GALLERY_SLANT_MAX }, 'k', -10).k === -GALLERY_SLANT_MAX, 'bounded (shift ±8000, slant ±300)');
let m = galleryAlignsOf(null);
ok(galleryAlignIsNone(galleryAlignOf(m, f)), 'nothing remembered: as saved');
m = galleryAlignSet(m, f, a);
ok(JSON.stringify(galleryAlignOf(galleryAlignsOf(JSON.stringify(m)), f)) === '{"s":110,"k":-1}', 'remembered per item, through storage');
m = galleryAlignSet(m, f, GALLERY_ALIGN_NONE);
ok(!(f in m), 'back to none: forgotten');
ok(Object.keys(galleryAlignsOf('{"a.png":{"s":"x"},"b.png":5,"c.png":{"s":3.4,"k":1e9},"d.png":{"s":0,"k":0},"":{"s":1}}')).join() === 'c.png'
   && galleryAlignsOf('{"c.png":{"s":3.4,"k":1e9}}')['c.png'].k === GALLERY_SLANT_MAX, 'junk in storage dropped, numbers rounded and clamped');
ok(Object.keys(galleryAlignsOf('nope')).length === 0 && Object.keys(galleryAlignsOf('[1]')).length === 0, 'unreadable storage = nothing');
{ let big = {} as ReturnType<typeof galleryAlignsOf>;
  for (let i = 0; i < GALLERY_ALIGN_KEEP + 20; i++) big = galleryAlignSet(big, `p${i}.png`, { s: 5, k: 0 });
  ok(Object.keys(big).length === GALLERY_ALIGN_KEEP && !('p0.png' in big), `at most ${GALLERY_ALIGN_KEEP}, the oldest forgotten`); }
ok(galleryAlignOk({ f, k: 'wefax' }, { al: true }), 'a WEFAX chart on a server that can: offered');
ok(!galleryAlignOk({ f, k: 'wefax' }, {}) && !galleryAlignOk({ f, k: 'wefax' }, null), 'an older server (no "al"): no keys');
ok(!galleryAlignOk({ f: '20261203-1-sstv-14230k0.png', k: 'sstv' }, { al: true }) && !galleryAlignOk({ f: 'x.txt', k: 'navtex' }, { al: true }),
   'an SSTV picture or a text item: none');
ok(galleryAlignQuery(GALLERY_ALIGN_NONE) === '' && galleryAlignQuery({ s: 110, k: -1 }) === 'shift=110&slant=-1' && galleryAlignQuery({ s: 0, k: 4 }) === 'slant=4',
   'the query: shift= / slant= only when set');
ok(galleryRotUrl(galleryAlignUrl('/g/file/a.png?vs=1', { s: 7, k: 0 }), 90) === '/g/file/a.png?vs=1&shift=7&rot=90', 'with ROTATE: both in the one URL');
ok(galleryAlignUrl('/g/file/a.png', GALLERY_ALIGN_NONE) === '/g/file/a.png', 'as saved: the URL as before');
ok(galleryAlignLabel(GALLERY_ALIGN_NONE) === 'as saved' && galleryAlignLabel({ s: 110, k: -1 }) === 'SHIFT +110 px · SLANT −1', 'the readout');
ok(galleryAlignDownloadName('x.png', { s: 1, k: 0 }) === 'x aligned.png' && galleryAlignDownloadName('x.png', GALLERY_ALIGN_NONE) === 'x.png', 'the download name');

const web = readFileSync(new URL('../web/client/src/galleryPanel.ts', import.meta.url), 'utf8');
const html = readFileSync(new URL('../web/client/index.html', import.meta.url), 'utf8');
const app = readFileSync(new URL('../src/components/GalleryOverlay.tsx', import.meta.url), 'utf8');
const shim = readFileSync(new URL('../android/app/src/main/cpp/local_sdr_shim.cpp', import.meta.url), 'utf8');
ok(html.includes('id="galAlign"') && web.includes('galAlignPaint(it, base)') && web.includes("galAlServer = r.ok && j.al === true"), 'web: the row, from the server\'s "al"');
ok(web.includes('const url = galleryAlignUrl(base, galAlNow)') && web.includes('GALLERY_ALIGN_KEY'), 'web: shown + downloaded shifted, remembered');
ok(app.includes('setAlServer(j?.al === true)') && app.includes('galleryAlignUrl(fileUrl(open), alUse)') && app.includes('outlineDownloadUrl(galleryAlignUrl(u, alUse)')
   && app.includes('GALLERY_ALIGN_KEY'), 'app: the row, shown + OPEN / SAVE shifted, remembered');
ok(shim.includes('\\"al\\":true') && shim.includes('vibe::galshift::shifted(') && shim.includes('g.field(name, "k") == "wefax"'),
   'the server says "al":true and shifts ?shift=&slant= on a WEFAX chart only');
ok(shim.indexOf('vibe::galshift::shifted(') < shim.indexOf('vibe::stripburn::withStrip(') && shim.indexOf('vibe::galshift::shifted(') < shim.indexOf('vibe::galrot::rotated('),
   'the server shifts FIRST (a strip or a turn carries it)');

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
