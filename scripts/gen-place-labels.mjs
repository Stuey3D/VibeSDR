#!/usr/bin/env node
/* ══════════════════════════════════════════════════════════════════════════════════════════════
 * gen-place-labels.mjs — write the PLACE-NAME HIERARCHY (scripts/lib/place-labels.mjs) into the GPU style.
 *
 *   node scripts/gen-place-labels.mjs            -> rewrites the place layers of web/mapkit/vibemap-style.json
 *   node scripts/gen-place-labels.mjs --check    -> exit 1 if the style has drifted from the table
 *   node scripts/sync-mapgl-assets.mjs --scripts -> then copy the style to the app (assets/mapgl) and the directory
 *
 * ★ The place layers' LOOK is written (size, font, colour, halo, sort key, anchors, dot radius) and the 'major'
 *   profiles' filter (vibesdr:profiles._majorFilter: a capital or a city by population). The layers' ids, zooms,
 *   sources and own filters — WHICH places each zoom shows on the 'all' maps — stay as the style has them.
 * ══════════════════════════════════════════════════════════════════════════════════════════════ */
import { readFileSync, writeFileSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { applyToSymbolLayer, applyToDotLayer, majorFilter, POI_OVER_PLACES, POI_LAYERS, TOP_SUFFIX, TIER0, NOT_TIER0 } from './lib/place-labels.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const STYLE = path.join(root, 'web/mapkit/vibemap-style.json');
const CHECK = process.argv.includes('--check');

const before = readFileSync(STYLE, 'utf8');
const st = JSON.parse(before);
const PR = st.metadata['vibesdr:profiles'];
// the 8 base layers (dots + names per tier pack); the -top copies are derived below, every run
const ids = (PR._placeLayers || []).filter((id) => !id.endsWith(TOP_SUFFIX));
if (ids.length !== 8) { console.error(`expected 8 place layers in _placeLayers, found ${ids.length}`); process.exit(1); }
st.layers = st.layers.filter((l) => !l.id.endsWith(TOP_SUFFIX) || !ids.includes(l.id.slice(0, -TOP_SUFFIX.length)));
for (const id of ids) {
  const l = st.layers.find((x) => x.id === id);
  if (!l) { console.error(`style has no layer ${id}`); process.exit(1); }
  if (l.type === 'symbol') applyToSymbolLayer(l);
  else if (l.type === 'circle') applyToDotLayer(l);
  else { console.error(`${id}: unexpected type ${l.type}`); process.exit(1); }
}
// ★ tier 0 in its own layer above the airports (see TOP_SUFFIX): <id> = tiers 1-5, <id>-top = tier 0
const tops = [];
for (const id of ids) {
  const l = st.layers.find((x) => x.id === id);
  if (l.type !== 'symbol') continue;
  l.metadata = l.metadata || {};
  if (!('vibesdr:baseFilter' in l.metadata)) l.metadata['vibesdr:baseFilter'] = l.filter ?? null;
  const base = l.metadata['vibesdr:baseFilter'];
  const top = JSON.parse(JSON.stringify(l));
  top.id = id + TOP_SUFFIX;
  l.metadata['vibesdr:tierClause'] = NOT_TIER0;
  top.metadata['vibesdr:tierClause'] = TIER0;
  l.filter = base ? ['all', base, NOT_TIER0] : NOT_TIER0;
  top.filter = base ? ['all', base, TIER0] : TIER0;
  tops.push(top);
}
const lastPlace = Math.max(...ids.map((id) => st.layers.findIndex((l) => l.id === id)));
st.layers.splice(lastPlace + 1, 0, ...tops);
PR._placeLayers = [...ids, ...tops.map((t) => t.id)];
for (const [name, p] of Object.entries(PR)) {
  if (name.startsWith('_') || !Array.isArray(p.hide)) continue;
  p.hide = p.hide.filter((h) => !h.endsWith(TOP_SUFFIX) || !ids.includes(h.slice(0, -TOP_SUFFIX.length)));
  for (const t of tops) if (p.hide.includes(t.id.slice(0, -TOP_SUFFIX.length))) p.hide.push(t.id);
}
for (const key of ['vibesdr:basicOnlyExtend']) {
  const list = (st.metadata[key] || []).filter((h) => !h.endsWith(TOP_SUFFIX));
  for (const t of tops) if (list.includes(t.id.slice(0, -TOP_SUFFIX.length))) list.push(t.id);
  st.metadata[key] = list;
}
PR._majorFilter = majorFilter();
for (const [name, p] of Object.entries(PR)) if (!name.startsWith('_')) { if (POI_OVER_PLACES.includes(name)) p.poiOverPlaces = true; else delete p.poiOverPlaces; }
PR._poiLayers = POI_LAYERS.filter((id) => st.layers.some((l) => l.id === id));
st.metadata['vibesdr:places'] = 'Place-name hierarchy (size, weight, colour, priority by population tier) is GENERATED from scripts/lib/place-labels.mjs by scripts/gen-place-labels.mjs — do not hand-edit the place layers\' look.';
const after = JSON.stringify(st, null, 1) + '\n';
if (CHECK) {
  if (after !== before) { console.error('web/mapkit/vibemap-style.json: place layers drifted from scripts/lib/place-labels.mjs — run node scripts/gen-place-labels.mjs'); process.exit(1); }
  console.log('place layers match scripts/lib/place-labels.mjs');
} else {
  writeFileSync(STYLE, after);
  console.log(after === before ? 'place layers already current' : `web/mapkit/vibemap-style.json: ${ids.length} place layers written`);
}
