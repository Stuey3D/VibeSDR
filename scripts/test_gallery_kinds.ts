// test_gallery_kinds.ts — the gallery's kind keys show only what this server has (Stuart 12-03, the RX888: METEOR,
// FUNCUBE, ORBCOMM, SONDES, VOR, BALLOONS… "this server will never have"). src/utils/galleryPager.ts, both clients.
//   node --no-warnings scripts/test_gallery_kinds.ts
import { readFileSync } from 'node:fs';
import { galleryKindsOf, galleryKindShown, galleryKindKeep, galleryKindCount, GALLERY_KIND_GROUPS } from '../src/utils/galleryPager.ts';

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
ok(/KINDS\.filter\(\(k\) => galleryKindShown\(k\.id, kinds\)\)/.test(app) && /galleryKindKeep\(kind, ks\)/.test(app), 'app: filtered keys, fallback to ALL');
const web = readFileSync(new URL('../web/client/src/galleryPanel.ts', import.meta.url), 'utf8');
ok(/galleryKindShown\(id, ks\)/.test(web) && /galleryKindKeep\(galKind, ks\)/.test(web), 'web: filtered keys, fallback to ALL');
ok(/dataset\.label/.test(web), "web: the footer and the clean-up's words read the key's own word, never its count");

console.log(`\ntest_gallery_kinds: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
