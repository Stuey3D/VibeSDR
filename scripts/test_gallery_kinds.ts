// test_gallery_kinds.ts — the gallery's kind keys show only what this server has (Stuart 12-03, the RX888: METEOR,
// FUNCUBE, ORBCOMM, SONDES, VOR, BALLOONS… "this server will never have"). src/utils/galleryPager.ts, both clients.
//   node --no-warnings scripts/test_gallery_kinds.ts
import { readFileSync } from 'node:fs';
import { galleryKindsOf, galleryKindShown, galleryKindKeep, galleryKindCount, GALLERY_KIND_GROUPS, galleryLessSums } from '../src/utils/galleryPager.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };

const ks = galleryKindsOf({ wefax: { n: 43, b: 9000 }, navtex: { n: 1234, b: 1 }, ft8: { n: 0, b: 0 }, rtty: { n: 'x' }, cw: { n: 5 } });
ok(!!ks && ks.wefax.n === 43 && !('rtty' in ks) && ks.cw.b === 0, 'a clean map (a malformed count dropped, a missing size 0)');
ok(galleryKindsOf(undefined) === null && galleryKindsOf([1]) === null && galleryKindsOf('x') === null, 'absent / malformed = null');
ok(galleryKindShown('', ks) && galleryKindShown('', {}), 'ALL is always drawn (even on an empty gallery)');
ok(galleryKindShown('wefax', ks) && galleryKindShown('cw', ks), 'a kind with items is drawn');
ok(!galleryKindShown('lrpt', ks) && !galleryKindShown('orbcomm', ks) && !galleryKindShown('balloon', ks), 'kinds this server has none of are not');
ok(!galleryKindShown('ft8', ks), 'a group key (DIGITAL SPOTS) with no member items is hidden');
ok(Object.keys(GALLERY_KIND_GROUPS).includes('ft8'), 'DIGITAL SPOTS is a group key');
ok(galleryKindShown('lrpt', null) && galleryKindShown('anything', undefined), 'an older server (no kinds): every key');
ok(galleryKindCount('wefax', ks) === 43 && galleryKindCount('', ks) === -1 && galleryKindCount('wefax', null) === -1, 'the count (-1 unknown / ALL)');
ok(galleryKindKeep('wefax', ks) === 'wefax' && galleryKindKeep('lrpt', ks) === '' && galleryKindKeep('lrpt', null) === 'lrpt',
   'a pick emptied by a clean-up falls back to ALL; an older server keeps it');

const app = readFileSync(new URL('../src/components/GalleryOverlay.tsx', import.meta.url), 'utf8');
// ★★ 12-14 the app counts as the web does (AMATEUR SPOTS: the summary cards, on a server that sends "sum":true)
ok(/galleryKindShown\(k\.id, kinds, sumOk\)/.test(app) && /galleryKindKeep\(kind, ks, sOk\)/.test(app) && /galleryKindCount\(k\.id, kinds, sumOk\)/.test(app),
   'app: filtered keys (AMATEUR SPOTS counting), fallback to ALL');
ok(/label: 'AMATEUR SPOTS'/.test(app) && !/label: 'DIGITAL SPOTS'/.test(app) && /'&nosum=1'/.test(app) && /galleryLessSums\(j\)/.test(app),
   'app: AMATEUR SPOTS (was DIGITAL SPOTS), every list asks nosum=1, the footer without the summary cards');
const web = readFileSync(new URL('../web/client/src/galleryPanel.ts', import.meta.url), 'utf8');
ok(/galleryKindShown\(id, ks, galSumOk\)/.test(web) && /galleryKindKeep\(galKind, ks, galSumOk\)/.test(web), 'web: filtered keys (AMATEUR SPOTS counting), fallback to ALL');
ok(/dataset\.label/.test(web), "web: the footer and the clean-up's words read the key's own word, never its count");

// ★★ 12-10 AMATEUR SPOTS (the web): with nosum the ft8 key counts every spot summary card ("s") — ft8, cw, psk, rttyskim —
//    and cw / psk only their text runs; without (the app, an older server) nothing changes
{
  const k2 = galleryKindsOf({ ft8: { n: 40, b: 1, s: 40 }, cw: { n: 12, b: 1, s: 10 }, psk: { n: 3, b: 1, s: 3 }, rttyskim: { n: 5, b: 1, s: 5 }, rtty: { n: 234, b: 1 } });
  ok(!!k2 && k2.cw.s === 10 && k2.rtty.s === undefined, '"s" kept (and absent where there are none)');
  ok(galleryKindCount('ft8', k2, true) === 58, 'AMATEUR SPOTS: 40 + 10 + 3 + 5 summary cards');
  ok(galleryKindCount('cw', k2, true) === 2 && !galleryKindShown('psk', k2, true), 'CW: its 2 text runs; PSK with only summaries: hidden');
  ok(galleryKindCount('rtty', k2, true) === 234, 'the weather RTTY key: unchanged');
  ok(galleryKindCount('ft8', k2) === 40 && galleryKindCount('cw', k2) === 12, 'without nosum (the app): as before');
  ok(galleryKindCount('ft8', ks, true) === 0 && galleryKindCount('cw', ks, true) === 5, 'an older server (no "s"): as before');
  const lj = galleryLessSums({ count: 300, kinds: k2 });
  ok(lj.count === 242 && lj.kinds!.cw.n === 2 && lj.kinds!.rtty.n === 234, 'the footer\'s counts without the summary cards');
}

console.log(`\ntest_gallery_kinds: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
