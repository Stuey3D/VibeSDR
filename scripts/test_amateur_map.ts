/* test_amateur_map.ts — ★★★ beta96 stage 7, THE AMATEUR MAP (src/utils/amateurMap.ts, docs/v12/ONE-MAP.md).
 *
 * Stuart's rule (11-26): the map shows ANY station heard in the HEARD IN window — background decoding's and every
 * listener's decoders' alike — and APRS, MESH and BEACONS follow the SAME window; the live layer is only emphasised.
 * The store side is test-station-store (one background FT8 spot and one listener CW skimmer spot both in 1 h, both gone
 * two hours later, both in 24 h). This is the map side: the window rule (TS and the page text alike), a background and a
 * listener spot both shown inside the window and gone outside it, the same for APRS, MESH and BEACONS, the live layer,
 * the MESH and BEACONS points, the tabs, and the two map pages wired to it.
 *   npx tsx scripts/test_amateur_map.ts
 */
import { readFileSync } from 'node:fs';
import vm from 'node:vm';
import { amKeep, amWinSec, amLiveOf, amMeshPoints, amBeaconPoints, amTabs, amSrcWords, AMATEUR_JS, AM_SRC_BACKGROUND, AM_SRC_LIVE,
         amTabNow, amListRows, amCountsOf, amSpotKey, amAgoShort, amEmptyWords,
         amMeshCardPick, amMeshLoader, AM_MESH_CARDS_MAX, AM_MESH_NODES_MAX } from '../src/utils/amateurMap';

let pass = 0, fail = 0;
const ok = (c: unknown, what: string) => { if (c) pass++; else { fail++; console.log(`FAIL ${what}`); } };
const eq = (a: unknown, b: unknown, what: string) => ok(JSON.stringify(a) === JSON.stringify(b), `${what}: ${JSON.stringify(a)} ≠ ${JSON.stringify(b)}`);

/* ── the window ── */
eq(['1h', '24h', '7d', '30d', 'all'].map(amWinSec), [3600, 86400, 8 * 86400, 31 * 86400, 0], 'the windows (7D / 30D = today and the N days before)');
eq(['2m', '15m', 'ALL'].map(amWinSec), [120, 900, 0], 'the app\'s live-only windows');

/* ── the page text is the same rule ── */
const ctx: Record<string, unknown> = { esc: (v: unknown) => String(v), RIM: '#111', L: null };
vm.createContext(ctx);
vm.runInContext(AMATEUR_JS, ctx);
const keepJs = ctx.amKeep as (a: number, w: string) => boolean;
for (const w of ['2m', '15m', '1h', '24h', '7d', '30d', 'all', 'ALL', ''])
  for (const a of [0, 60, 119, 121, 3599, 3601, 86399, 86401, 8 * 86400 + 1, 31 * 86400 + 1, 1e9, -1, NaN])
    eq(keepJs(a, w), amKeep(a, w), `page text = TS: ${a} s in ${w || '(none)'}`);
ok(!/`/.test(AMATEUR_JS) && !/\\/.test(AMATEUR_JS), 'the page text has no backticks or backslashes (it sits in template literals)');

/* ── ★★ a BACKGROUND and a LISTENER spot: both inside the window, both gone outside it ── */
{
  const now = 1_764_000_000;
  // the window page's stored stations: { src, timestamp (ms) } — background FT8 heard 30 min ago, a listener's CW skimmer 40 min ago
  const spots = [{ call: 'G4BGD', src: AM_SRC_BACKGROUND, t: now - 1800 }, { call: 'DL1LIS', src: AM_SRC_LIVE, t: now - 2400 }];
  const shown = (atNow: number, win: string) => spots.filter((s) => amKeep(atNow - s.t, win)).map((s) => s.call);
  eq(shown(now, '1h'), ['G4BGD', 'DL1LIS'], 'SPOTS: background and listener both shown in 1 H');
  eq(shown(now + 7200, '1h'), [], 'SPOTS: both gone two hours later (1 H)');
  eq(shown(now + 7200, '24h'), ['G4BGD', 'DL1LIS'], 'SPOTS: both still in 24 H');
  eq([amSrcWords(AM_SRC_BACKGROUND), amSrcWords(AM_SRC_LIVE), amSrcWords(3)],
     ['Heard by background decoding', 'Heard by a listener’s decoder', 'Heard by background decoding and a listener’s decoder'], 'who heard it, in words');
  // APRS: the box's stations carry `age` (since last heard); one decoded in the background session, one by this listener
  const aprs = [{ call: 'G4ABC-9', age: 600 }, { call: 'MB7UH', age: 3000 }];
  const aprsIn = (dt: number, win: string) => aprs.filter((a) => amKeep(a.age + dt, win)).map((a) => a.call);
  eq(aprsIn(0, '1h'), ['G4ABC-9', 'MB7UH'], 'APRS: both in 1 H');
  eq(aprsIn(7200, '1h'), [], 'APRS: both gone two hours later (1 H) — the SAME window as the spots');
  eq(aprsIn(7200, '24h'), ['G4ABC-9', 'MB7UH'], 'APRS: both in 24 H');
}

/* ── the live layer ── */
eq(['spots', 'cw', 'psk', 'aprs', 'ncdxf', 'navtex', null].map((d) => amLiveOf(d)), ['spots', 'spots', 'spots', 'aprs', 'beacons', '', ''], 'the live layer from the decoder');
eq(amLiveOf('aprs', true), 'mesh', 'ISM mode: MESH is live');

/* ── MESH ── */
{
  const now = 1_764_000_000;
  const live = [{ kind: 'meshcore', node: 'ab12', name: 'Hill repeater', lat: 51.5, lon: -1.2, age: 30, ntype: 'repeater' },
                { kind: 'meshtastic', node: '!0f', long: 'Bob mobile', lat: 51.6, lon: -1.1, age: 5, approx: 1 },
                { kind: 'lorawan', node: 'x', lat: 1, lon: 1, age: 1 },                       // not mesh
                { kind: 'meshcore', node: 'nopos', age: 1 }];                                  // no position
  const stored = [{ kind: 'meshcore', node: 'ab12', name: 'Hill repeater', lat: 51.5, lon: -1.2, last: now - 7200 },   // the live one wins
                  { kind: 'meshtastic', node: '!aa', long: 'Old <b>', lat: 52, lon: 0, last: now - 3 * 86400 }];
  const m = amMeshPoints(live, stored, now);
  eq(m.map((x) => `${x.key}:${x.net}:${x.live}:${x.age}`), ['mesh:!0f:Meshtastic:true:5', 'mesh:ab12:MeshCore:true:30', `mesh:!aa:Meshtastic:false:${3 * 86400}`], 'MESH: live + remembered, once each, newest first');
  // ★★ beta96 a node's name is kept as advertised (meshRoute.ts meshName — "t::1" stays "t::1"); the pages escape it
  eq(m[2].name, 'Old <b>', 'MESH: a printable name is kept as advertised (escaped where shown)');
  eq(m.filter((x) => amKeep(x.age, '24h')).length, 2, 'MESH follows the window (the 3-day-old node out of 24 H)');
  eq(m.filter((x) => amKeep(x.age, '7d')).length, 3, '…and in 7 D');
}

/* ── BEACONS ── */
{
  const r = { beacons: [{ call: '4U1UN', where: 'New York', lat: 40.75, lon: -73.97 }, { call: 'OH2B', where: 'Lohja', lat: 60.32, lon: 24.13 }, { call: 'CS3B', where: 'Madeira', lat: 32.82, lon: -17.2 }],
              cells: [{ beacon: 1, band: 0, heardAgo: 120, steps: 3 }, { beacon: 1, band: 2, heardAgo: 4000, steps: 1 }, { beacon: 2, band: 0, heardAgo: -1, steps: 0 }] };
  const b = amBeaconPoints(r, ['20 m', '17 m', '15 m', '12 m', '10 m']);
  eq(b.map((x) => [x.call, x.age, x.bands.join('+'), x.best]), [['OH2B', 120, '20 m+15 m', 3]], 'BEACONS: only those heard, the newest heard, bands and the deepest step');
  eq(b.filter((x) => amKeep(x.age, '1h')).length, 1, 'BEACONS follow the window');
  eq(amBeaconPoints(null, []), [], 'BEACONS: no report, nothing');
}

/* ── the tabs ── */
eq(amTabs({ spots: 3, aprs: 0, mesh: 2 }, '', ''), ['spots', 'mesh'], 'tabs: those with something');
eq(amTabs({}, 'beacons', 'aprs'), ['aprs', 'beacons'], 'tabs: the live one and the one opened on, even empty');

/* ── ★★★ beta96 maps2: THE APP's LIST IN TABS (amListRows — the web window's amList rows, TrackLiveList draws them) ── */
{
  const nowMs = 1_764_000_000_000;
  const col = (m: string) => (m.toUpperCase() === 'FT8' ? '#f00' : '#0f0');
  const spots = [
    { call: 'G4BGD', mode: 'ft8', band: '20m', time: nowMs - 1800e3, distKm: 512.4, country: 'England', src: AM_SRC_BACKGROUND },   // background decoding
    { call: 'DL1LIS', mode: 'CW', band: '40m', time: nowMs - 2400e3, country: 'Germany', src: AM_SRC_LIVE },                        // a listener's skimmer
    { call: 'G4BGD', mode: 'FT8', band: '20m', time: nowMs - 60e3, distKm: 512.4, country: 'England' },                             // the same, heard just now by this app
    { call: 'OLD1', mode: 'FT8', band: '20m', time: nowMs - 7200e3, src: AM_SRC_BACKGROUND },                                      // outside 1 H
  ];
  const aprs = [{ key: 'G4ABC-9', call: 'G4ABC-9', age: 600, km: 12.2, symName: 'Car', comment: 'mobile' }, { key: 'MB7UH', call: 'MB7UH', age: 9000, km: null, symName: 'Digi', comment: '' }];
  const mesh = amMeshPoints([{ kind: 'meshcore', node: 'ab12', name: 'Hill repeater', lat: 51.5, lon: -1.2, age: 30, ntype: 'repeater' }], [], 1_764_000_000);
  const beacons = amBeaconPoints({ beacons: [{ call: 'OH2B', where: 'Lohja', lat: 60.32, lon: 24.13 }], cells: [{ beacon: 0, band: 0, heardAgo: 120, steps: 3 }] }, ['20 m']);
  const d = { spots, aprs, mesh, beacons };
  eq(amCountsOf(d, '1h', nowMs), { spots: 2, aprs: 1, mesh: 1, beacons: 1 }, 'counts in 1 H (a spot heard twice counts once; the 2-h-old spot and the 2.5-h APRS out)');
  eq(amCountsOf(d, '24h', nowMs), { spots: 3, aprs: 2, mesh: 1, beacons: 1 }, 'counts in 24 H');
  const sr = amListRows('spots', d, '1h', nowMs, col);
  eq(sr.map((r) => r.key), [amSpotKey('G4BGD', '20m', 'FT8'), amSpotKey('DL1LIS', '40m', 'CW')], 'SPOTS rows: newest first, one per station-band-mode');
  // ★★ 12-14 one entry per call (the web's mergeSpots): the newest report wins the row, the store's origin stays on it (the web's
  //   Object.assign keeps the stored src) — and the counts add up
  eq(sr[0].second, 'FT8 · 20m · England · Heard by background decoding', 'a station the store holds keeps who heard it when this app hears it again');
  eq(sr[0].gs, undefined, 'no SNR given: none beside the km');
  eq(sr[1].second, 'CW · 40m · Germany · Heard by a listener’s decoder', 'a listener\'s stored spot says who heard it');
  eq([sr[0].range, sr[0].age, sr[0].colour], ['512 km', '60 s', '#f00'], 'range, age and the mode\'s colour');
  const bgOnly = amListRows('spots', { spots: [spots[0]] }, '24h', nowMs, col);
  eq(bgOnly[0].second, 'FT8 · 20m · England · Heard by background decoding', 'a background spot says background decoding');
  eq(amSpotKey('G4BGD', '20m', 'ft8'), 'spot:G4BGD|20m|FT8', 'the spot key is the page\'s key(s) (call|band|MODE)');
  const ar = amListRows('aprs', d, '1h', nowMs, col);
  eq(ar.map((r) => [r.key, r.name, r.second, r.range, r.age]), [['aprs:G4ABC-9', 'G4ABC-9', 'Car · mobile', '12 km', '10 min']], 'APRS rows through the window');
  eq(amListRows('mesh', d, '1h', nowMs, col).map((r) => [r.key, r.second]), [['mesh:ab12', 'MeshCore · repeater · heard now']], 'MESH rows');
  eq(amListRows('beacons', d, '1h', nowMs, col).map((r) => [r.key, r.second]), [['bcn:OH2B', 'Lohja · 20 m']], 'BEACONS rows');
  const many = Array.from({ length: 400 }, (_, i) => ({ call: `M${i}`, mode: 'FT8', band: '20m', time: nowMs - i * 1000 }));
  eq(amListRows('spots', { spots: many }, 'all', nowMs, col).length, many.length, '★★★ 11-30 every row — no cap (the LIST draws a page of 100)');
  eq([amAgoShort(45), amAgoShort(720), amAgoShort(3 * 3600), amAgoShort(3 * 86400)], ['45 s', '12 min', '3 h', '3 days'], 'the row\'s age words');
  ok(/ISM mode hears/.test(amEmptyWords('mesh')) && /NCDXF/.test(amEmptyWords('beacons')), 'an empty tab says why (the web\'s words)');
  // the tab: the pick while offered, else the live layer's, else the one opened on, else the first
  eq(amTabNow(['spots', 'aprs'], 'aprs', 'spots', ''), 'aprs', 'tab: the viewer\'s pick wins');
  eq(amTabNow(['spots', 'aprs'], 'mesh', 'spots', 'aprs'), 'spots', 'tab: a pick no longer offered → the live layer');
  eq(amTabNow(['spots', 'aprs'], '', '', 'aprs'), 'aprs', 'tab: nothing live → the one opened on');
  eq(amTabNow([], '', '', ''), 'spots', 'tab: none at all → SPOTS');
}

/* ── ★★★ beta96 maps2: MESH REMEMBERS EVERY ISM BAND (Stuart 11-26) — every band's day cards over the window, bounded ── */
const meshDone = (async () => {
  const now = 1_764_000_000, day = Math.floor(now / 86400) * 86400;
  const card = (band: string, d: number) => ({ s: `ismnodes-${band}-2026-11-${String(26 - d).padStart(2, '0')}`, t: day - d * 86400, f: `${band}-${d}.txt` });
  const items = [card('433', 0), card('868', 0), card('868', 1), card('915', 3), card('868', 9),
                 { s: 'ismsum-868-2026-11-26', t: day, f: 'sum.txt' }, { s: 'ismlog-433-2026-11-26', t: day, f: 'log.txt' }];
  eq(amMeshCardPick(items, '24h', now).map((c) => c.f), ['433-0.txt', '868-0.txt', '868-1.txt'], '24 H: today\'s and yesterday\'s cards of EVERY band (not the summary or the log)');
  eq(amMeshCardPick(items, '7d', now).map((c) => c.f), ['433-0.txt', '868-0.txt', '868-1.txt', '915-3.txt'], '7 D: back to the window\'s first day');
  eq(amMeshCardPick(items, 'all', now).length, 5, 'ALL: the gallery\'s 31 days');
  const lots = Array.from({ length: 40 }, (_, i) => card(String(400 + i), i % 5));
  eq(amMeshCardPick(lots, '30d', now).length, AM_MESH_CARDS_MAX, 'at most 16 cards (bounded)');
  // the loader: one fetch at a time, a card older than yesterday kept (never fetched twice), today's and yesterday's fetched again
  const fetched: string[] = [];
  const nodesOf: Record<string, Array<{ key: string; last: number }>> = {
    '433-0.txt': [{ key: 'a433', last: now - 600 }], '868-0.txt': [{ key: 'b868', last: now - 60 }], '868-1.txt': [{ key: 'c868', last: now - 80000 }],
    '915-3.txt': [{ key: 'd915', last: now - 3 * 86400 + 100 }],
  };
  let inFlight = 0, most = 0;
  const load = amMeshLoader<{ key: string; last: number }>({
    list: async () => items,
    card: async (f) => { inFlight++; most = Math.max(most, inFlight); fetched.push(f); await new Promise((r) => setTimeout(r, 1)); inFlight--; return nodesOf[f] ?? null; },
    merge: (per) => per.flat(),
  });
  const a = await load('7d', now);
  eq(a?.map((n) => n.key), ['b868', 'a433', 'c868', 'd915'], 'every band\'s nodes, newest first');
  eq(most, 1, 'one card at a time (a live server)');
  fetched.length = 0;
  await load('7d', now + 60);
  eq(fetched, ['433-0.txt', '868-0.txt', '868-1.txt'], 'again: today\'s and yesterday\'s fetched, the older day kept');
  const b = await load('1h', now);
  eq(b?.map((n) => n.key), ['b868', 'a433'], 'the loader\'s answer follows the window');
  const busy = load('7d', now), again = await load('7d', now);
  eq(again, null, 'a second load while one runs answers null (keep what is drawn)');
  await busy;
  const big = amMeshLoader<{ key: string; last: number }>({ list: async () => [card('868', 0)], card: async () => Array.from({ length: 1500 }, (_, i) => ({ key: `n${i}`, last: now - i })), merge: (per) => per.flat() });
  eq((await big('24h', now))?.length, 1500, 'all 1500 nodes (beta98-2: no 1000 cap)');
  eq(AM_MESH_NODES_MAX >= 20000, true, 'the backstop is the server\'s own ceiling (20000)');
  const none = amMeshLoader({ list: async () => null, card: async () => null, merge: () => [] });
  eq(await none('24h', now), null, 'no gallery: null (the band\'s remembered ones stay)');
})();

/* ── the page text keeps each MESH / BEACONS marker by its key (a row opens it) ── */
{
  const made: Array<{ ll: number[]; popup?: string }> = [];
  const mk = (ll: number[]) => { const m: any = { ll, addTo: () => m, bindPopup: (h: string) => { m.popup = h; return m; } }; made.push(m); return m; };
  const c2: Record<string, unknown> = { esc: (v: unknown) => String(v), RIM: '#111', L: { circleMarker: mk, polyline: () => ({ addTo: () => ({}) }) } };
  vm.createContext(c2);
  vm.runInContext(AMATEUR_JS, c2);
  const group = { clearLayers: () => {} };
  (c2.amDrawMesh as Function)(group, [{ key: 'mesh:ab12', name: 'Hill', net: 'MeshCore', lat: 51.5, lon: -1.2, age: 30, live: true, what: '', approx: false }], '1h', false);
  (c2.amDrawBeacons as Function)(group, [{ key: 'bcn:OH2B', call: 'OH2B', where: 'Lohja', lat: 60, lon: 24, age: 9000, bands: ['20 m'], best: 2 }], '1h', false, null);
  const AM = c2.AM_MK as Record<string, any>;
  ok(!!AM['mesh:ab12'] && AM['mesh:ab12'].ll[0] === 51.5, 'page: the mesh marker is kept by its key');
  ok(!AM['bcn:OH2B'], 'page: a beacon outside the window has no marker');
  (c2.amDrawMesh as Function)(group, [], '1h', false);
  ok(!AM['mesh:ab12'], 'page: a redraw forgets the markers it no longer draws');
}

/* ── the pages ── */
{
  const main = readFileSync('web/client/src/main.ts', 'utf8') + readFileSync('web/client/src/digiMapPage.ts', 'utf8');   // ★ b100 the window's page moved to digiMapPage.ts
  ok(/<title>VibeSDR — Amateur Map<\/title>/.test(main) && /title: 'AMATEUR MAP', exitLabel: 'Close the map'/.test(main), 'web: the window is the AMATEUR MAP (b97: the card system\'s title, ✕ closes it)');
  ok(/\$\{AMATEUR_JS\}/.test(main) && /function aprsIn\(\) \{ return aprs\.filter\(\(a\) => \{ const f = firstAt\('aprs:' \+ a\.key, null\); return scopeR\(a\.radios\) && \(sess \? sessOk\(f\) : amKeep\(a\.age, win\)\); \}\); \}/.test(main), 'web: APRS through the window rule (★ b101 and, remembered, the OTHER RADIOS scope as MESH)');
  ok(/for \(const a of aprsIn\(\)\) \{/.test(main) && /const aw = aprsIn\(\);/.test(main), 'web: APRS drawn and counted from the window');
  ok(/amDrawMesh\(meshLayer, mesh, win/.test(main) && /amDrawBeacons\(beaconLayer, beacons, win/.test(main), 'web: MESH and BEACONS drawn through the window');
  ok(/const wOn = srvOk \|\| aprs\.length \|\| mesh\.length \|\| beacons\.length;/.test(main), 'web: the TIME keys (MAP CONTROLS) stand for every layer');
  ok(/live: h\[0\] === liveLayer,/.test(main), 'web: the live layer marked LIVE in LAYERS');
  ok(/MC\.listTabs\(tabs\.length > 1 \? tabs\.map\(\(t\) => \(\{ id: t, label: LBL\[t\], n: n\[t\] \}\)\) : \[\], tab,/.test(main) && /function listSync\(\)/.test(main), 'web: the LIST\'s tabs (the card system)');
  const mo = readFileSync('src/components/MapOverlay.tsx', 'utf8');
  ok(/AMATEUR_JS/.test(mo), 'app: the page carries the same rules');
  // ★★★ beta96 maps2 the app's tabs: TrackLiveList (React Native — the pad walks it) over the 'digi' page, its rows amListRows
  // ★★★ beta97 the AMATEUR list is the MAP CARDS' LIST drawer (MapChrome), fed by amListRows
  ok(/rows: amSortRows\(amList\.rows as unknown as TrackRow\[\], amSort\)/.test(mo) && /list=\{\{ \.\.\.amListIn!/.test(mo) && /amListRows\(tab, d, win, now/.test(mo), 'app: the AMATEUR list is the cards\' LIST fed by amListRows (latest ⇄ nearest)');
  ok(/tabs: amListIn!\.tabs \?\? amList\.tabs, tab: amLive && skOk \? 'live' : amList\.tab, onTab:/.test(mo) && /amTabNow\(tabs\.filter\(\(t\): t is AmLayer => t !== 'messages'\), amPick === 'messages' \? '' : amPick, amateur\.live/.test(mo), 'app: the tabs and the tab rule');
  ok(/const d = \{ spots: amSpotsShown, aprs: amData\.aprs,/.test(mo) && /amCountsOf\(d, win, now\)/.test(mo) && /const now = Date\.now\(\), win = amSc\.t0 \? 'all' : digiWinShown;/.test(mo), 'app: the rows follow the HEARD IN window (the window keys)');
  ok(/window\.__amFocus=function\(k\)/.test(mo) && /onPick: \(row\) => \{ if \(!row\.key\.startsWith\('noloc:'\)\) amFocus\(row\.key\);/.test(mo), 'app: a row centres its station (__amFocus)');
  ok(!/amNav|amKeysNav/.test(mo), 'app: ONE pad order — the cards\' (the window keys and the old list\'s shared order deleted)');
  ok(/window\.__amListWH=function/.test(mo) && /body\.amL #toast\{bottom:calc\(var\(--amH,0px\) \+ 18px\);\}/.test(mo), 'app: the toast stands clear of the cards\u2019 LIST drawer (the summary strip went to STATS)');
  ok(/amMeshPoints\(ismReport\?\.devices \?\? \[\], amMeshStored \?\? ismStored,/.test(main) && /savePref\('digiMapWindow', digiWindowOf\((?:ev\.data|d)\.window\)\);\n\s*amMeshRefresh\(\);/.test(main),
     'web: MESH remembers every band (amMeshLoader), and follows the window');
  const sdr = readFileSync('src/screens/SDRScreen.tsx', 'utf8');
  ok(/amMeshPoints\(ismReport\?\.devices \?\? \[\], amMeshStored \?\? ismStored\?\.nodes \?\? \[\]/.test(sdr) && /amMeshLoad\(digiWin,/.test(sdr), 'app: MESH remembers every band, and follows the window');
  const sd = readFileSync('src/services/digiStations.ts', 'utf8');
  ok(/src: s\.src, \.\.\.\(s\.first \? \{ first: s\.first \* 1000 \} : \{\}\),\s*count: s\.count,/.test(sd), 'app: a stored station carries who heard it (src) to the row');
}

void meshDone.catch((e) => { fail++; console.log('FAIL the mesh loader threw', e); }).then(() => {
  console.log(`test_amateur_map: ${pass} passed, ${fail} failed`);
  process.exit(fail ? 1 : 0);
});
