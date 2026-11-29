#!/usr/bin/env node
/* ══════════════════════════════════════════════════════════════════════════════════════════════
 * test-place-labels.mjs — THE PLACE-NAME HIERARCHY holds on every map (beta98, Stuart 11-29).
 *
 *   node scripts/test-place-labels.mjs
 *
 * Stuart's two cases, on the style itself (its expressions evaluated here, the way MapLibre reads them):
 *   • Bristol over its suburbs — Kingswood, Mangotsfield, Keynsham, Stoke Gifford, Bishopsworth, Portishead
 *   • Northampton over Moulton and Brixworth
 * bigger, bolder, brighter and PLACED FIRST at every zoom from 6 to 13, with and without High Detail Maps (the basic
 * pack's Natural Earth row for Bristol — scalerank 8 — and the detail pack's GeoNames one). Then: every tier above
 * every lower tier at every zoom, no size shrinking as you zoom in, the style's expressions equal to the table's JS
 * twin, and every other reader's copy (vibemap.js, the R36S's map_render.h, the app's and the directory's style
 * copies, the data's population bands, the item layers' city threshold) equal to scripts/lib/place-labels.mjs.
 * ══════════════════════════════════════════════════════════════════════════════════════════════ */
import { readFileSync, existsSync } from 'node:fs';
import { execFileSync } from 'node:child_process';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import * as PL from './lib/place-labels.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
let pass = 0, fail = 0;
const ok = (c, m) => { if (c) pass++; else { fail++; console.error('  FAIL  ' + m); } };

/* ── A small evaluator for the expression subset the place layers use ─────────────────────── */
function ev(e, f, z) {
  if (!Array.isArray(e)) return e;
  const [op, ...a] = e;
  const v = (x) => ev(x, f, z);
  switch (op) {
    case 'literal': return a[0];
    case 'get': return f[a[0]] === undefined ? null : f[a[0]];
    case 'zoom': return z;
    case 'coalesce': for (const x of a) { const r = v(x); if (r !== null && r !== undefined) return r; } return null;
    case '==': return v(a[0]) === v(a[1]);
    case '!=': return v(a[0]) !== v(a[1]);
    case '!': return !v(a[0]);
    case '<=': return v(a[0]) <= v(a[1]);
    case '>': return v(a[0]) > v(a[1]);
    case '>=': return v(a[0]) >= v(a[1]);
    case '+': return a.reduce((s, x) => s + v(x), 0);
    case '*': return a.reduce((s, x) => s * v(x), 1);
    case 'any': return a.some((x) => v(x));
    case 'all': return a.every((x) => v(x));
    case 'case': { for (let i = 0; i + 1 < a.length; i += 2) if (v(a[i])) return v(a[i + 1]); return v(a[a.length - 1]); }
    case 'match': { const x = v(a[0]); for (let i = 1; i + 1 < a.length; i += 2) if ((Array.isArray(a[i]) ? a[i] : [a[i]]).includes(x)) return v(a[i + 1]); return v(a[a.length - 1]); }
    case 'step': { const x = v(a[0]); let out = v(a[1]); for (let i = 2; i < a.length; i += 2) if (x >= a[i]) out = v(a[i + 1]); return out; }
    case 'interpolate': {
      const x = v(a[1]), stops = a.slice(2);
      if (x <= stops[0]) return v(stops[1]);
      for (let i = 2; i < stops.length; i += 2) if (x <= stops[i]) {
        const z0 = stops[i - 2], z1 = stops[i], y0 = v(stops[i - 1]), y1 = v(stops[i + 1]);
        return y0 + (y1 - y0) * (x - z0) / (z1 - z0);
      }
      return v(stops[stops.length - 1]);
    }
    default: throw new Error('evaluator: no ' + op);
  }
}
const alphaOf = (c) => { const m = /rgba\([^)]*,([\d.]+)\)/.exec(c); return m ? Number(m[1]) : 1; };

const styleText = readFileSync(path.join(root, 'web/mapkit/vibemap-style.json'), 'utf8');
const style = JSON.parse(styleText);
const K = style.metadata['vibesdr:textScale'] || 1;
const layer = (id) => style.layers.find((l) => l.id === id);
/** What MapLibre would draw for feature f in layer id at zoom z: shown?, px, bold?, alpha, sort key. */
function look(id, f, z) {
  const l = layer(id);
  const shown = (l.minzoom == null || z >= l.minzoom) && (!l.filter || ev(l.filter, f, z));
  const font = ev(l.layout['text-font'], f, z);
  return { shown, px: ev(l.layout['text-size'], f, z) * K, bold: /Bold/.test(font[0]),
           alpha: alphaOf(ev(l.paint['text-color'], f, z)), key: ev(l.layout['symbol-sort-key'], f, z),
           halo: ev(l.paint['text-halo-width'], f, z) };
}

/* ── 1. Stuart's two cases ────────────────────────────────────────────────────────────────── */
// Rows as the packs carry them (assets/mapdata/v1): detail = GeoNames (rank IS the population band), basic = NE (+ pr).
const detail = {
  Bristol: { rank: 3, kind: 0 }, Kingswood: { rank: 5, kind: 0 }, Mangotsfield: { rank: 5, kind: 0 },
  Keynsham: { rank: 6, kind: 0 }, 'Stoke Gifford': { rank: 6, kind: 0 }, Bishopsworth: { rank: 6, kind: 0 },
  Portishead: { rank: 5, kind: 0 }, Northampton: { rank: 3, kind: 0 }, Brixworth: { rank: 7, kind: 0 },
  Moulton: { rank: 8, kind: 0 }, Kettering: { rank: 4, kind: 0 },
};
for (const [city, subs] of [['Bristol', ['Kingswood', 'Mangotsfield', 'Keynsham', 'Stoke Gifford', 'Bishopsworth', 'Portishead']],
                            ['Northampton', ['Moulton', 'Brixworth', 'Kettering']]]) {
  for (let z = 6; z <= 13; z++) {
    const id = z >= 7 ? 'places-d' : 'places-c';
    const c = look(id, detail[city], z);
    ok(c.shown, `${city} shown at z${z}`);
    ok(c.bold, `${city} bold at z${z}`);
    for (const s of subs) {
      const t = look(id, detail[s], z);
      if (!t.shown) continue;
      ok(c.px > t.px, `z${z}: ${city} ${c.px.toFixed(1)} px > ${s} ${t.px.toFixed(1)} px`);
      ok(c.key < t.key, `z${z}: ${city} placed before ${s} (sort ${c.key} < ${t.key})`);
      ok(c.alpha >= t.alpha && !t.bold, `z${z}: ${city} brighter / bolder than ${s}`);
    }
  }
  // ★ the margin Stuart can SEE at z10-13: a city at least 1.35x the size of its suburbs and villages (a large town
  //   like Kettering, 56k, sits between: bigger than a suburb, smaller than the city — checked strictly above)
  const small = subs.filter((s) => PL.placeTier(detail[s]) >= 4);
  for (let z = 10; z <= 13; z++) {
    const c = look('places-d', detail[city], z), worst = Math.max(...small.map((s) => look('places-d', detail[s], z).px));
    ok(c.px >= worst * 1.35, `z${z}: ${city} ${c.px.toFixed(1)} px is >= 1.35x its largest neighbour (${worst.toFixed(1)} px)`);
  }
}
// Without High Detail Maps (the directory, an app without the download): Bristol is Natural Earth's row, scalerank 8.
const tier1 = JSON.parse(readFileSync(path.join(root, 'assets/mapdata/v1/tier1-places.json'), 'utf8'));
const row = (n, lon) => tier1.find((r) => r[0] === n && Math.abs(r[1] - lon) < 0.5);
const neBristol = row('Bristol', -2.58), neBath = row('Bath', -2.35), neDover = row('Dover', 1.3), neCardiff = row('Cardiff', -3.17);
ok(neBristol && neBristol[5] === 3, `tier1 Bristol carries population band 3 (got ${neBristol && neBristol[5]})`);
ok(neCardiff && neCardiff[5] === 3, `tier1 Cardiff carries population band 3 (got ${neCardiff && neCardiff[5]})`);
ok(neBath && neBath[5] === 4, `tier1 Bath carries population band 4 (got ${neBath && neBath[5]})`);
ok(neDover && neDover[5] >= 5, `tier1 Dover carries a town's band (got ${neDover && neDover[5]})`);
const nef = (r) => ({ rank: r[3], kind: r[4] ?? 0, pr: r[5] });
for (let z = 6; z <= 13; z++) {
  const b = look('places-c', nef(neBristol), z), a = look('places-c', nef(neBath), z), d = look('places-c', nef(neDover), z);
  ok(b.shown && b.px > a.px && b.px > d.px && b.key < a.key && b.key < d.key,
     `basic pack z${z}: Bristol (scalerank 8) ${b.px.toFixed(1)} px outranks Bath ${a.px.toFixed(1)} / Dover ${d.px.toFixed(1)}`);
}
// ★ The 'major' maps (aviation, AIR & SEA, marine, the community map) keep cities by POPULATION: Bristol's NE row
//   (scalerank 8) passes; Bath / Dover (towns) and Kingswood do not; a capital always does
const MF = style.metadata['vibesdr:profiles']._majorFilter;
ok(JSON.stringify(MF) === JSON.stringify(PL.majorFilter()), 'style _majorFilter == the table\'s');
ok(ev(MF, nef(neBristol), 8) && ev(MF, nef(neCardiff), 8) && ev(MF, detail.Northampton, 10), "major maps keep Bristol (NE row), Cardiff, Northampton");
ok(!ev(MF, nef(neBath), 8) && !ev(MF, nef(neDover), 8) && !ev(MF, detail.Kingswood, 10) && !ev(MF, detail.Brixworth, 10), 'major maps drop Bath (NE), Dover, Kingswood, Brixworth');
ok(ev(MF, { rank: 9, kind: 1, pr: 8 }, 8), 'major maps keep a small national capital');
ok(!ev(MF, nef(neBristol), 5) && ev(MF, { rank: 4, kind: 0, pr: 2 }, 5), 'major maps below z6: > 500k only (the world view as sparse as before)');
ok(/P\.places === 'major' \? \(band \?\? rank \?\? 9\) : \(rank \?\? 9\)\) > \(P\.places === 'major' && z < 7 \? 2 : rankCut\)/.test(readFileSync(path.join(root, 'web/mapkit/vibemap.js'), 'utf8')), "vibemap.js 'major' cut by population band");
ok(/\(P_\.places == 1 \? band : rank\) > \(P_\.places == 1 && z < 7 \? 2 : rankCut\)/.test(readFileSync(path.join(root, 'handheld-ui/src/map_render.h'), 'utf8')), "map_render.h 'major' cut by population band");
// ★ Aircraft / ship maps: airfields and ports are lifted above the names (vibemapgl.js liftPoi); the rest keep names first
const PRF = style.metadata['vibesdr:profiles'];
for (const [n, p] of Object.entries(PRF)) if (!n.startsWith('_')) ok(!!p.poiOverPlaces === PL.POI_OVER_PLACES.includes(n), `profile ${n}: poiOverPlaces ${!!p.poiOverPlaces}`);
{
  const vg = readFileSync(path.join(root, 'web/mapkit/vibemapgl.js'), 'utf8');
  const lift = new Function(/function liftPoi\(layers, P\) \{[\s\S]*?\n  \}/.exec(vg)[0] + '; return liftPoi;')();
  const ls = JSON.parse(JSON.stringify(style.layers)); lift(ls, PRF);
  const ix = (id) => ls.findIndex((l) => l.id === id);
  ok(PRF._poiLayers.every((id) => ix(id) > ix('places-d') && ix(id) < ix('places-a-top')), 'liftPoi: airports and ports above the tier 1-5 names, below the capitals (-top)');
  // ★ every place is drawn by exactly one of <id> / <id>-top: tier 0 by -top, the rest by the base layer
  for (const id of ['places-a', 'places-b', 'places-c', 'places-d']) for (let band = 0; band <= 9; band++) for (const kind of [0, 1, 2]) {
    const f = { rank: Math.min(band, 4), kind, pr: band }, z = 8;
    const a = ev(layer(id).filter, f, z), b = ev(layer(id + '-top').filter, f, z);
    ok(a !== b && b === (PL.placeTier(f) === 0), `${id} band ${band} kind ${kind}: drawn once (${a ? id : id + '-top'})`);
    const lt = layer(id + '-top'), lb = layer(id);
    ok(JSON.stringify(lt.layout) === JSON.stringify(lb.layout) && JSON.stringify(lt.paint) === JSON.stringify(lb.paint) && lt.minzoom === lb.minzoom && lt.maxzoom === lb.maxzoom && lt.source === lb.source, `${id}-top looks like ${id}`);
    // a 'major' profile ANDs its filter with the layer's tier clause (vibemapgl.js majorFor)
    const mf = (l) => ['all', PRF._majorFilter, l.metadata['vibesdr:tierClause']];
    ok(!(ev(mf(lb), f, z) && ev(mf(lt), f, z)), `${id} band ${band} kind ${kind}: major profile still draws it once`);
  }
  ok(/function majorFor\(l, P\)/.test(vg) && /l\.filter = majorFor\(l, P\)/.test(vg), 'vibemapgl.js ANDs the major filter with the tier clause');
  ok(PRF.admin.hide.includes('places-a-top') && style.metadata['vibesdr:basicOnlyExtend'].includes('places-c-top'), '-top layers hidden / extended with their base layers');
  ok(PRF._poiLayers.every((id) => style.layers.findIndex((l) => l.id === id) < style.layers.findIndex((l) => l.id === 'place-dots-a')), 'the style itself keeps the names above the airports (spots, mesh, directory)');
}
// An old basic pack without pr: falls back to rank — a label, never a hole
ok(look('places-c', { rank: 8, kind: 0 }, 8).px > 0, 'a row without pr still gets a size (falls back to rank)');

/* ── 2. The hierarchy itself: every tier above every lower one, never shrinking with zoom ─── */
for (let z = 4; z <= 14; z += 0.5) {
  for (let t = 0; t + 1 < PL.TIERS.length; t++) ok(PL.tierSize(t, z) > PL.tierSize(t + 1, z), `z${z}: tier ${t} larger than tier ${t + 1}`);
  for (let t = 0; t < PL.TIERS.length; t++) ok(PL.tierSize(t, z + 0.5) >= PL.tierSize(t, z), `tier ${t} never shrinks z${z} -> z${z + 0.5}`);
}
for (let t = 0; t + 1 < PL.TIERS.length; t++) ok(alphaOf(PL.TIERS[t].colour) >= alphaOf(PL.TIERS[t + 1].colour), `tier ${t} at least as bright as tier ${t + 1}`);
ok(PL.TIERS.slice(0, PL.CITY_TIER + 1).every((t) => t.bold) && PL.TIERS.slice(PL.CITY_TIER + 1).every((t) => !t.bold), 'cities bold, towns and villages regular');

/* ── 3. The style's expressions == the table's JS twin, for every band / kind / zoom ───────── */
for (const id of ['places-a', 'places-b', 'places-c', 'places-d']) {
  for (let band = 0; band <= 9; band++) for (const kind of [0, 1, 2]) for (const pr of [undefined, band]) {
    const f = { rank: pr === undefined ? band : 8, kind, ...(pr === undefined ? {} : { pr }) };
    const tier = PL.placeTier(f);
    for (const z of [4, 5, 6.5, 8, 9.3, 11, 12, 13]) {
      const l = layer(id);
      const px = ev(l.layout['text-size'], f, z);
      if (Math.abs(px - PL.tierSize(tier, z)) > 1e-9) { ok(false, `${id} band ${band} kind ${kind} z${z}: style ${px} != table ${PL.tierSize(tier, z)}`); }
      else pass++;
    }
    ok(ev(layer(id).layout['symbol-sort-key'], f, 8) === PL.sortKey(f), `${id} band ${band} kind ${kind}: sort key equals the table's`);
  }
}
const gen = (() => { try { execFileSync(process.execPath, [path.join(root, 'scripts/gen-place-labels.mjs'), '--check'], { stdio: 'pipe' }); return true; } catch { return false; } })();
ok(gen, 'gen-place-labels.mjs --check: the style\'s place layers are the table\'s');

/* ── 4. Every copy ─────────────────────────────────────────────────────────────────────────── */
const app = path.join(root, 'assets/mapgl/vibemap-style.json');
ok(existsSync(app) && readFileSync(app, 'utf8') === styleText, 'assets/mapgl/vibemap-style.json is the web style (sync-mapgl-assets.mjs --scripts)');
const dirJs = path.join(root, 'directory/public/mapgl/vibemap-style.js');
if (existsSync(dirJs)) {
  const m = /window\.VM_STYLE = (.*);\s*$/s.exec(readFileSync(dirJs, 'utf8'));
  ok(m && JSON.stringify(JSON.parse(m[1])) === JSON.stringify(style), 'directory/public/mapgl/vibemap-style.js is the web style');
}
// vibemap.js (Leaflet fallback)
const vm = readFileSync(path.join(root, 'web/mapkit/vibemap.js'), 'utf8');
const vmTiers = new Function('return ' + /const PLACE_TIERS = (\[[\s\S]*?\]);/.exec(vm)[1])();
const vmZooms = JSON.parse(/const PLACE_ZOOMS = (\[[^\]]*\]);/.exec(vm)[1]);
ok(JSON.stringify(vmZooms) === JSON.stringify(PL.ZOOMS), 'vibemap.js PLACE_ZOOMS == the table');
ok(vmTiers.length === PL.TIERS.length && vmTiers.every((t, i) => JSON.stringify(t.sizes) === JSON.stringify(PL.TIERS[i].sizes)
   && t.bold === PL.TIERS[i].bold && t.colour === PL.TIERS[i].colour && t.dot === PL.TIERS[i].dot), 'vibemap.js PLACE_TIERS == the table');
const vmTierFn = new Function(/function placeTier\(band, cap\) \{[\s\S]*?\n  \}/.exec(vm)[0] + '; return placeTier;')();
for (let band = 0; band <= 9; band++) for (const cap of [0, 1, 2]) ok(vmTierFn(band, cap) === PL.placeTier({ pr: band, kind: cap }), `vibemap.js placeTier(${band}, ${cap})`);
for (const src of ['src/generated/vibemapSource.ts', 'web/client/src/generated/vibemapSource.ts'])
  ok(readFileSync(path.join(root, src), 'utf8').includes(JSON.stringify(/const PLACE_TIERS = \[[\s\S]*?\];/.exec(vm)[0]).slice(1, -1)), `${src} carries this vibemap.js (gen-vibemap-source.mjs)`);
// The R36S
const hh = readFileSync(path.join(root, 'handheld-ui/src/map_render.h'), 'utf8');
const hhT = [...(/kPlaceTier\[6\] = \{([\s\S]*?)\};/.exec(hh)[1]).matchAll(/\{0x([0-9a-f]{6}), ([\d.]+)f\}/g)].map((m) => [m[1], Number(m[2])]);
ok(hhT.length === 6 && hhT.every(([hex, a], i) => {
  const m = /rgba\((\d+),(\d+),(\d+),([\d.]+)\)/.exec(PL.TIERS[i].colour);
  return hex === [m[1], m[2], m[3]].map((x) => Number(x).toString(16).padStart(2, '0')).join('') && a === Number(m[4]);
}), 'handheld map_render.h kPlaceTier == the table\'s colours');
const hhTierFn = new Function('band', 'cap', /inline int placeTier\(float band, int cap\) \{([\s\S]*?)\n\}/.exec(hh)[1]);
for (let band = 0; band <= 9; band++) for (const cap of [0, 1, 2]) ok(hhTierFn(band, cap) === PL.placeTier({ pr: band, kind: cap }), `map_render.h placeTier(${band}, ${cap})`);
// The item layers' "city" threshold: band <= 3 or a national capital == tiers 0..CITY_TIER
ok(PL.tierOfBand(3) === PL.CITY_TIER && PL.tierOfBand(4) === PL.CITY_TIER + 1, 'band 3 is the last city band');
for (const f of ['web/mapkit/tracklayer.js', 'web/mapkit/adsblayer.js'])
  ok(/Number\(pr\.kind\) === 1 \|\| band <= 3/.test(readFileSync(path.join(root, f), 'utf8')), `${f}: item labels give way to the city tiers`);

console.log(`test-place-labels: ${pass} pass, ${fail} fail`);
process.exit(fail ? 1 : 0);
