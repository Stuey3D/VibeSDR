// test_gallery_rotate.ts — ★★ b101 ROTATE in the gallery viewer (src/utils/galleryRotate.ts; Stuart 12-04: the DWD schedule on
// 7880 kHz is sent sideways): 90° clockwise a press, the per-item memory (bounded, junk-proof), the URL the picture AND the
// download use, offered only on a PNG from a server that says "rot":true, and both clients wired.
// The server's turn itself (pixels, grey stays grey): vibeserver/test-gallery-dx.cpp ROTATE.
//   node --no-warnings scripts/test_gallery_rotate.ts
import { readFileSync } from 'node:fs';
import { GALLERY_ROT_KEEP, galleryRotNext, galleryRotsOf, galleryRotOf, galleryRotSet, galleryRotOk, galleryRotQuery, galleryRotUrl,
         galleryRotLabel } from '../src/utils/galleryRotate.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };

ok([0, 90, 180, 270].map(galleryRotNext).join(',') === '90,180,270,0', 'each press: 0 → 90 → 180 → 270 → 0');
ok(galleryRotNext(45) === 180 || galleryRotNext(45) === 90, 'an odd value still lands on a quarter turn');
const f = '20261204-001207-wefax-7878k1-1b7a.png';
let m = galleryRotsOf(null);
ok(galleryRotOf(m, f) === 0, 'nothing remembered: upright');
m = galleryRotSet(m, f, 90);
ok(galleryRotOf(galleryRotsOf(JSON.stringify(m)), f) === 90, 'remembered per item, through storage');
m = galleryRotSet(m, f, 0);
ok(!(f in m), 'back to 0: forgotten (nothing stored for an upright picture)');
ok(Object.keys(galleryRotsOf('{"a.png":45,"b.png":"90","c.png":180,"":90}')).join() === 'c.png', 'junk in storage is dropped');
ok(Object.keys(galleryRotsOf('not json')).length === 0 && Object.keys(galleryRotsOf('[1,2]')).length === 0, 'unreadable storage = nothing');
{ let big = {} as ReturnType<typeof galleryRotsOf>;
  for (let i = 0; i < GALLERY_ROT_KEEP + 20; i++) big = galleryRotSet(big, `p${i}.png`, 90);
  ok(Object.keys(big).length === GALLERY_ROT_KEEP && !('p0.png' in big) && 'p319.png' in big, `at most ${GALLERY_ROT_KEEP}, the oldest forgotten`);
  big = galleryRotSet(big, 'p20.png', 180); big = galleryRotSet(big, 'new.png', 90);
  ok('p20.png' in big && !('p21.png' in big), 'turning one again makes it the newest'); }
ok(galleryRotOk(f, { rot: true }), 'a PNG on a server that turns: offered');
ok(!galleryRotOk(f, {}) && !galleryRotOk(f, null), 'an older server (no "rot"): no ROTATE key');
ok(!galleryRotOk('x.jpg', { rot: true }) && !galleryRotOk('x.txt', { rot: true }), 'a JPEG or a text item: none');
ok(galleryRotQuery(0) === '' && galleryRotQuery(270) === 'rot=270' && galleryRotQuery(45) === '', 'the query: rot=90|180|270 only');
ok(galleryRotUrl('/g/file/a.png', 90) === '/g/file/a.png?rot=90' && galleryRotUrl('/g/file/a.png?vs=1&download=1', 180) === '/g/file/a.png?vs=1&download=1&rot=180',
   'the URL for showing and for DOWNLOAD (after strip= / outline=, so they turn too)');
ok(galleryRotUrl('/g/file/a.png', 0) === '/g/file/a.png', 'upright: the URL as before');
ok(galleryRotLabel(0) === 'ROTATE' && galleryRotLabel(90) === 'ROTATE 90°', 'the key: ROTATE / ROTATE 90°');

const web = readFileSync(new URL('../web/client/src/galleryPanel.ts', import.meta.url), 'utf8');
const html = readFileSync(new URL('../web/client/index.html', import.meta.url), 'utf8');
const app = readFileSync(new URL('../src/components/GalleryOverlay.tsx', import.meta.url), 'utf8');
ok(html.indexOf('id="galDl"') >= 0 && html.indexOf('id="galRot"') > html.indexOf('id="galDl"'), 'web: ROTATE next to DOWNLOAD');
ok(web.includes('galleryRotUrl(outlineDownloadUrl(') && web.includes('download=1&strip=1`, galRotNow)'), 'web: DOWNLOAD and WITH STRIP save it turned');
ok(app.includes('galleryRotUrl(outlineDownloadUrl(') && app.includes('download=1&strip=1`, rot)'), 'app: OPEN / SAVE and WITH STRIP save it turned');
ok(web.includes('GALLERY_ROT_KEY') && app.includes('GALLERY_ROT_KEY'), 'both remember it on the device');
const shim = readFileSync(new URL('../android/app/src/main/cpp/local_sdr_shim.cpp', import.meta.url), 'utf8');
ok(shim.includes('\\"rot\\":true') && shim.includes('vibe::galrot::rotated('), 'the server says "rot":true and turns ?rot=');

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
