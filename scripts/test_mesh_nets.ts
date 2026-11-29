// test_mesh_nets.ts — ★★ beta98 THE MESH MAPS' MESHCORE / MESHTASTIC PAIR (src/services/meshNets.ts; Stuart 11-29: "a filter
//   to switch between Meshtastic and MeshCore") and the nodes card's POSITION PRECISION section, both card readers (web + app).
//   · offered ONLY when both networks have nodes (AGENTS.md: no control that only works in one scenario)
//   · both on = ALL; one off = the other only; a remembered "off" never hides the only network there is
//   · non-mesh kinds are never filtered; the choice parses / serialises, a damaged value = both
//   · the web and app pages are wired: the live and the gallery map, markers / list / routes filtered, remembered per viewer
//   npx tsx scripts/test_mesh_nets.ts
import { readFileSync } from 'node:fs';
import * as web from '../web/client/src/ism.ts';
import * as app from '../src/services/ism.ts';
import { meshNetsParse, meshNetsSerial, meshNetFilter, meshNetToggles, meshNetsToggle, meshNetsOffered, MESH_NETS_KEY } from '../src/services/meshNets.ts';

let pass = 0, fail = 0;
const eq = (what: string, got: unknown, want: unknown) => {
  const g = JSON.stringify(got), w = JSON.stringify(want);
  if (g === w) pass++; else { fail++; console.log(`FAIL ${what}\n     got  ${g}\n     want ${w}`); }
};
const ok = (what: string, c: boolean) => eq(what, c, true);

const mc = (k: string) => ({ kind: 'meshcore', key: k });
const mt = (k: string) => ({ kind: 'meshtastic', key: k });
const both = [mc('a'), mc('b'), mt('c'), { kind: 'fanet', key: 'g' }];

console.log('── the pair: offered only when both networks are on the map ──');
ok('both networks → offered', meshNetsOffered(both));
ok('MeshCore alone → not offered', !meshNetsOffered([mc('a'), mc('b')]));
ok('Meshtastic alone → not offered', !meshNetsOffered([mt('c')]));
eq('no rows with one network', meshNetToggles([mc('a')]), []);
const t = meshNetToggles(both);
eq('two rows, MeshCore first, counts per network', t.map((x) => [x.id, x.label, x.n, x.colour, x.glyph]),
   [['meshcore', 'MESHCORE', 2, '#ff9f43', 'mesh'], ['meshtastic', 'MESHTASTIC', 1, '#67ea94', 'meshtastic']]);

console.log('── the filter ──');
const all = meshNetsParse(null);
eq('default: both on', all, { meshcore: true, meshtastic: true });
eq('both on = ALL (every node)', meshNetFilter(both, all).map((d) => d.key), ['a', 'b', 'c', 'g']);
const onlyMt = meshNetsToggle(all, 'meshcore', false)!;
eq('MeshCore off = Meshtastic only (the glider stays)', meshNetFilter(both, onlyMt).map((d) => d.key), ['c', 'g']);
const onlyMc = meshNetsToggle(all, 'meshtastic', false)!;
eq('Meshtastic off = MeshCore only', meshNetFilter(both, onlyMc).map((d) => d.key), ['a', 'b', 'g']);
eq('★ a remembered off never hides the only network there is', meshNetFilter([mt('c')], onlyMt).map((d) => d.key), ['c']);
eq('another toggle id is not ours', meshNetsToggle(all, 'others', false), null);

console.log('── remembered per viewer ──');
eq('round trip', meshNetsParse(meshNetsSerial(onlyMt)), onlyMt);
eq('a damaged value: both', meshNetsParse('{oops'), all);
eq('the key', MESH_NETS_KEY, 'vibesdr.meshNets');

console.log('── the nodes card: the Position precision section, both readers ──');
const D = ' · ';
const day = 1764028800;
const card = 'LoRa nodes heard · 868 · x\n\nEach node, most recent first (…):\n'
  + ['11:50:00', '08:00:00', '4×', 'live', 'Meshtastic', 'repeater', 'Coarse RTR', '!0c0ffee0', '52.240123, -0.895456', '0', '3.0', '869.525'].join(D) + '\n'
  + ['11:49:00', '08:00:00', '2×', 'live', 'Meshtastic', 'repeater', 'Exact RTR', '!0e0e0e0e', '52.300000, -0.700000', '0', '1.0', '869.525'].join(D) + '\n'
  + ['11:48:00', '08:00:00', '2×', 'live', 'MeshCore', 'repeater', 'MC RPT', 'abcd', '52.100000, -0.700000', '0', '1.0', '869.525'].join(D) + '\n'
  + '\nPosition precision (id · bits):\n!0c0ffee0 · 13\nabcd · 12\n';
for (const [name, m] of [['web', web], ['app', app]] as const) {
  const p = m.ismNodesParse(card, day, day + 43000);
  const c = p.nodes.find((n) => n.node === '!0c0ffee0'), e = p.nodes.find((n) => n.node === '!0e0e0e0e'), k = p.nodes.find((n) => n.node === 'abcd');
  eq(`${name}: the coarse node's precision`, c?.prec, 13);
  eq(`${name}: a full-precision node has none`, e?.prec, undefined);
  eq(`${name}: a MeshCore id in the section is ignored`, k?.prec, undefined);
  ok(`${name}: its card says the position is deliberately approximate`, !!c && m.ismGalCard(c, null).includes('position deliberately approximate'));
  ok(`${name}: the exact router's card does not`, !!e && !m.ismGalCard(e, null).includes('approximate'));
}

console.log('── the pages are wired ──');
const main = readFileSync(new URL('../web/client/src/main.ts', import.meta.url), 'utf8');
const sdr = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
const chrome = readFileSync(new URL('../web/client/src/mapChrome.ts', import.meta.url), 'utf8');
ok('web live map: LAYERS rows + filter', /ismMapView\.setToggles\(netT/.test(main) && /devices: meshNetFilter\(r1\.devices, meshNets\)/.test(main));
ok('web gallery map: LAYERS rows + filter', /ismGalView\?\.setToggles\(netT/.test(main) && /meshNetFilter\(inR, meshNets\)/.test(main));
ok('web: the routes see only the chosen networks', (main.match(/ismRouteKnown\(netT\.length \? meshNetFilter/g) || []).length === 2);
ok('web: both maps toggle it (and remember it)', (main.match(/meshNetsOnToggle\(id, on,/g) || []).length === 2 && /lsSet\(MESH_NETS_KEY/.test(main));
ok('app live + gallery maps: rows + filter + remembered', (sdr.match(/meshNetToggles\(/g) || []).length === 2 && (sdr.match(/meshNetsToggle\(meshNets, id, v\)/g) || []).length === 2
   && /AsyncStorage\.setItem\(MESH_NETS_KEY/.test(sdr) && /devices: meshNetFilter\(r0\.devices, meshNets\)/.test(sdr) && /meshNetFilter\(nodes0, meshNets\)/.test(sdr));
ok('LAYERS: Meshtastic wears its own marker (the green box)', /meshtastic: markerSvg16\(ismMapIcon\(\{ kind: 'meshtastic'/.test(chrome) && /new Set<LayerGlyph>\(\['mesh', 'meshtastic'\]\)/.test(chrome));

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
