#!/usr/bin/env node
/* ══════════════════════════════════════════════════════════════════════════════════════════════
 * gen-place-labels.mjs — write the PLACE-NAME HIERARCHY (scripts/lib/place-labels.mjs) into the GPU style.
 *
 *   node scripts/gen-place-labels.mjs            -> rewrites the place layers of web/mapkit/vibemap-style.json
 *   node scripts/gen-place-labels.mjs --check    -> exit 1 if the style has drifted from the table
 *   node scripts/sync-mapgl-assets.mjs --scripts -> then copy the style to the app (assets/mapgl) and the directory
 *
 * ★ Only the place layers' LOOK is written (size, font, colour, halo, sort key, anchors, dot radius). Their ids,
 *   zooms, sources and filters — WHICH places each zoom shows — stay as the style has them.
 * ══════════════════════════════════════════════════════════════════════════════════════════════ */
import { readFileSync, writeFileSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { applyToSymbolLayer, applyToDotLayer } from './lib/place-labels.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const STYLE = path.join(root, 'web/mapkit/vibemap-style.json');
const CHECK = process.argv.includes('--check');

const before = readFileSync(STYLE, 'utf8');
const st = JSON.parse(before);
const ids = (st.metadata['vibesdr:profiles'] || {})._placeLayers || [];
if (ids.length !== 8) { console.error(`expected 8 place layers in _placeLayers, found ${ids.length}`); process.exit(1); }
for (const id of ids) {
  const l = st.layers.find((x) => x.id === id);
  if (!l) { console.error(`style has no layer ${id}`); process.exit(1); }
  if (l.type === 'symbol') applyToSymbolLayer(l);
  else if (l.type === 'circle') applyToDotLayer(l);
  else { console.error(`${id}: unexpected type ${l.type}`); process.exit(1); }
}
st.metadata['vibesdr:places'] = 'Place-name hierarchy (size, weight, colour, priority by population tier) is GENERATED from scripts/lib/place-labels.mjs by scripts/gen-place-labels.mjs — do not hand-edit the place layers\' look.';
const after = JSON.stringify(st, null, 1) + '\n';
if (CHECK) {
  if (after !== before) { console.error('web/mapkit/vibemap-style.json: place layers drifted from scripts/lib/place-labels.mjs — run node scripts/gen-place-labels.mjs'); process.exit(1); }
  console.log('place layers match scripts/lib/place-labels.mjs');
} else {
  writeFileSync(STYLE, after);
  console.log(after === before ? 'place layers already current' : `web/mapkit/vibemap-style.json: ${ids.length} place layers written`);
}
