// test_gallery_dx.ts — ★★ b101 THE GALLERY'S DX KEY AND SEARCH in both clients (src/utils/galleryDx.ts; Stuart 12-04 "add a DX
// button"): the threshold and its memory, the badge, the query (only what the server knows), the hidden-on-an-older-server
// rule (no dead keys — AGENTS.md), the delete sweeping exactly the view, and that the web and the app both wire it.
// The server half (distances, ?dx= / ?find= / sort=dx, pages): vibeserver/test-gallery-dx.cpp.
//   node --no-warnings scripts/test_gallery_dx.ts
import { readFileSync } from 'node:fs';
import { GALLERY_DX_STEPS, GALLERY_DX_DEFAULT, galleryDxOf, galleryKm, galleryKnowsDx, galleryDxShown, galleryKnowsFind, galleryKnowsSnrSort, galleryFindClean,
         galleryViewQuery, galleryDxBadge, galleryDistChip, galleryTitleText, galleryDxLabel, galleryViewWords, galleryViewEmpty, galleryViewFooter, type GalleryDxView } from '../src/utils/galleryDx.ts';
import { galleryFilterQuery, galleryFilterWords } from '../src/utils/galleryAdmin.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };

// ── the threshold ──
ok(GALLERY_DX_STEPS.join(',') === '1000,2000,5000' && GALLERY_DX_DEFAULT === 2000, 'the menu: 1,000 / 2,000 / 5,000 km, default 2,000');
ok(galleryDxOf('5000') === 5000 && galleryDxOf(1000) === 1000, 'a remembered threshold is kept');
ok(galleryDxOf(null) === 2000 && galleryDxOf('') === 2000 && galleryDxOf('3000') === 2000 && galleryDxOf('junk') === 2000,
   'nothing / not a step = 2,000');
ok(galleryKm(9560) === '9,560' && galleryKm(412) === '412' && galleryKm(12345.6) === '12,346', 'km in words: 9,560');

// ── the badge (DX on or off, by the threshold) ──
ok(galleryDxBadge(9560, 2000) === 'DX 9,560 km', 'Tokyo at 9,560 km: "DX 9,560 km"');
ok(galleryDxBadge(1672, 2000) === '' && galleryDxBadge(1672, 1000) === 'DX 1,672 km', 'an item at 1,672 km: a badge only under 1,000 km');
ok(galleryDxBadge(2000, 2000) === 'DX 2,000 km', 'exactly the threshold counts (the server\'s ≥)');
ok(galleryDxBadge(undefined, 1000) === '' && galleryDxBadge(0, 1000) === '' && galleryDxBadge('x', 1000) === '', 'not measured: no badge');
ok(galleryDxLabel(5000) === 'DX ≥ 5,000 KM', 'the key while on: "DX ≥ 5,000 KM"');

// ── an older server: no dead keys ──
ok(!galleryKnowsDx({}) && !galleryDxShown({}) && !galleryKnowsFind({}), 'an older server (no dxMax, no find): no DX key, no search box');
ok(!galleryDxShown(null) && !galleryDxShown(undefined), '…nor with no answer');
ok(galleryKnowsDx({ dxMax: 0 }) && !galleryDxShown({ dxMax: 0 }), 'a new server that measured nothing (no place set): no DX key');
ok(!galleryDxShown({ dxMax: 729 }), '…nor when the furthest is local (Pinneberg, 729 km): every choice would be empty');
ok(galleryDxShown({ dxMax: 1000 }) && galleryDxShown({ dxMax: 9495 }), 'a catch past 1,000 km: the DX key');
ok(galleryKnowsFind({ find: true }) && !galleryKnowsFind({ find: 'yes' }), 'the search box on "find":true only');

// ── the query ──
const v = (o: Partial<GalleryDxView>): GalleryDxView => ({ dx: false, dxKm: 2000, far: false, find: '', ...o });
ok(galleryViewQuery(v({}), true, true) === '', 'nothing on: nothing sent (the list exactly as before)');
ok(galleryViewQuery(v({ dx: true }), true, true) === '&dx=2000', 'DX on: &dx=2000');
ok(galleryViewQuery(v({ dx: true, dxKm: 5000, far: true }), true, true) === '&dx=5000&sort=dx', 'DX 5,000 furthest first: &dx=5000&sort=dx');
ok(galleryViewQuery(v({ far: true }), true, true) === '', 'furthest first alone (DX off): not sent');
// ★★ 12-13 STRONGEST FIRST
ok(galleryViewQuery(v({ strong: true }), true, true, true) === '&sort=snr', 'STRONGEST: &sort=snr');
ok(galleryViewQuery(v({ strong: true }), true, true) === '', 'STRONGEST to a server that does not order by signal: not sent');
ok(galleryViewQuery(v({ dx: true, far: true, strong: true }), true, true, true) === '&dx=2000&sort=snr', 'STRONGEST wins over furthest first (one sort)');
ok(galleryKnowsSnrSort({ snrSort: true }) && !galleryKnowsSnrSort({}) && !galleryKnowsSnrSort(null), 'snrSort:true is the only yes');
ok(galleryFilterQuery({ kind: '', radio: '', range: '', qf: '', complete: false, noLoss: false, view: v({ strong: true }), dxOk: true, findOk: true } as any).indexOf('sort=') < 0,
   'the filtered DELETE never carries the order');
ok(galleryViewQuery(v({ dx: true, find: 'Tokyo' }), false, true) === '&find=Tokyo', 'DX on but the server cannot: not sent');
ok(galleryViewQuery(v({ find: '  Tokyo   JMH ' }), true, true) === '&find=Tokyo%20JMH', 'the search, trimmed and encoded');
ok(galleryViewQuery(v({ find: 'Tokyo' }), true, false) === '', 'the search to a server that cannot: not sent');
ok(galleryViewQuery(v({ find: '7795&dx=1' }), true, true) === '&find=7795%26dx%3D1', 'a typed & cannot add a param');
ok(galleryFindClean('x'.repeat(200)).length === 80 && galleryFindClean(null) === '', 'at most 80 characters; nothing = ""');

// ── words ──
ok(galleryViewWords(v({ dx: true, find: 'tokyo' }), true, true) === 'DX ≥ 2,000 km · matching “tokyo”', 'the view in words');
ok(galleryViewEmpty(v({ dx: true, dxKm: 5000 }), true, true).includes('try a shorter DX distance'), 'empty at 5,000 km: try a shorter distance');
ok(galleryViewEmpty(v({ dx: true, dxKm: 1000 }), true, true) === 'Nothing DX ≥ 1,000 km here.', '…but not at the shortest');
ok(galleryViewEmpty(v({}), true, true) === '', 'no view: the caller\'s own empty words');
ok(galleryViewFooter(3, v({ dx: true }), true, true, 'BASE') === '3 items DX ≥ 2,000 km — BASE', 'the footer: the view\'s count first');
ok(galleryViewFooter(undefined, v({ dx: true }), true, true, 'BASE') === 'BASE' && galleryViewFooter(3, v({}), true, true, 'BASE') === 'BASE',
   'no total / no view: the usual footer');

// ── DELETE ALL SHOWN sweeps exactly the view (never sort: a delete has no order) ──
const base = { kind: 'wefax', radio: '', range: 'all', qfOk: false, qf: '' as const, complete: false, noLoss: false };
ok(galleryFilterQuery(base) === 'kind=wefax&since=0', 'no view: the delete query as before');
ok(galleryFilterQuery({ ...base, view: v({ dx: true, far: true, find: 'tokyo' }), dxOk: true, findOk: true }) === 'kind=wefax&since=0&dx=2000&find=tokyo',
   'the delete carries dx= and find= (and no sort=)');
ok(galleryFilterQuery({ ...base, view: v({ dx: true }), dxOk: false, findOk: false }) === 'kind=wefax&since=0', '…only what the server knows');
ok(galleryFilterWords({ kindLabel: 'WEFAX', radioLabel: '', range: 'all', rangeOk: true, qfOk: false, qf: '', complete: false, noLoss: false,
                        view: v({ dx: true }), dxOk: true, findOk: true }) === 'WEFAX · DX ≥ 2,000 km', 'the confirm says the DX view');

// ── ★★ 12-04 one distance: the title's own "· DX n km" goes where the item carries its measured dx (the badge) ──
{
  const t = 'M · Istanbul, Turkey 🇹🇷 · DX 2,600 km · Nav warning · #58';
  ok(galleryTitleText(t, 2570) === 'M · Istanbul, Turkey 🇹🇷 · Nav warning · #58', 'an older server\'s title loses its "· DX 2,600 km" beside dx 2,570');
  ok(galleryTitleText('S · Irakleio, Greece 🇬🇷 · DX 2,800 km', 2822) === 'S · Irakleio, Greece 🇬🇷', '…at the end of a title too');
  ok(galleryTitleText(t, undefined) === t && galleryTitleText(t, 0) === t, '…kept where the item has no dx (no badge could say it)');
  ok(galleryTitleText('Station M · Nav warning · #66', 2570) === 'Station M · Nav warning · #66', '…a title without one untouched');
  ok(galleryTitleText('RTTY · DX pedition 14080 kHz', 900) === 'RTTY · DX pedition 14080 kHz', '…and nothing that only starts "DX"');
}

// ── ★★ 12-04 the distance on every measured item, once: DX badge at/over the threshold, a plain chip under it ──
{
  const a = galleryDistChip(1638, 2000), b = galleryDistChip(9555, 2000), c = galleryDistChip(2000, 2000);
  ok(a?.text === '1,638 km' && a.dx === false, 'under the threshold: a plain "1,638 km" chip');
  ok(b?.text === 'DX 9,555 km' && b.dx === true && c?.dx === true, '…at or over it: the DX badge ("DX 9,555 km"), never both');
  ok(galleryDistChip(1638, 1000)?.dx === true, '…the threshold is the chosen one (1,000 km: Split is DX)');
  ok(galleryDistChip(undefined, 2000) === null && galleryDistChip(0, 2000) === null, '…an unmeasured item: no chip at all');
}

// ── both clients wire it ──
const web = readFileSync(new URL('../web/client/src/galleryPanel.ts', import.meta.url), 'utf8');
const html = readFileSync(new URL('../web/client/index.html', import.meta.url), 'utf8');
const app = readFileSync(new URL('../src/components/GalleryOverlay.tsx', import.meta.url), 'utf8');
for (const [name, src] of [['web', web], ['app', app]] as const) {
  ok(src.includes('galleryDxShown(j)') && src.includes('galleryKnowsFind(j)'), `${name}: the keys follow what the server says`);
  ok(src.includes('galleryDistChip(it.dx') && src.includes('galleryDistChip(') && src.includes('galleryViewQuery('), `${name}: the distance chip / DX badge on each card and the view in the query`);
  ok(!src.includes('galleryDxBadge('), `${name}: no second, badge-only path left`);
  ok(src.includes('GALLERY_DX_KEY'), `${name}: the threshold remembered`);
  ok(src.includes('galleryTitleText(it.title, it.dx)'), `${name}: the list line's title without its own DX distance`);
  ok(/galleryFilterQuery\(\{[^}]*view/.test(src), `${name}: DELETE ALL SHOWN reads the view`);
}
ok(html.includes('id="galDx"') && html.includes('.dxTag'), 'web: the #galDx row and the badge style');

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
