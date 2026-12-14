// test_shipping_map.ts — V12 2026-11-02 THE SHIPPING MAP's client rules (src/services/shippingMap.ts, navtexWind.ts — the web
// client and the app both draw from them): which layers are present (no dead controls), the ships from the live report
// and the store, the DSC pins from the box and the gallery, the time filter, the KEY, and the weather arrows.
//   npx tsx scripts/test_shipping_map.ts
import { shipLayersPresent, shipToggles, shipOn, shipLayersOf, storeSanitise, shipShips, shipItems, shipRows, dscPinsFromCalls, dscPinsFromGallery,
         dscPinsMerge, dscInRange, dscPinItems, dscIcon, shipLegendRows, windLegendRows, SHIPPING_TITLE, dscGalSummary, DSC_SHIP_EMPTY, dscPinRows,
         type ShipHave } from '../src/services/shippingMap';
import { navWindSanitise, windSvg, windLabel, windColour, windLength, windWords, windBox } from '../src/services/navtexWind';
import { navMetSanitise, navMetIcon, navMetCard, navMetAria } from '../src/services/navtexWarn';

let passes = 0, fails = 0;
const eq = (what: string, got: unknown, want: unknown) => {
  const ok = JSON.stringify(got) === JSON.stringify(want);
  ok ? passes++ : fails++;
  console.log(`  ${ok ? 'ok  ' : 'FAIL'} ${what}${ok ? '' : `\n     got  ${JSON.stringify(got)}\n     want ${JSON.stringify(want)}`}`);
};
const yes = (what: string, c: boolean) => eq(what, c, true);

console.log('── the layers present (no dead controls; beta96: SEA AREAS on every server, last) ──');
const none: ShipHave = { ships: 0, dsc: 0, stations: 0, warnings: 0, weather: 0, aisMode: false };
eq('NAVTEX only: the NAVTEX layers present, no SHIPS or DSC', shipLayersPresent({ ...none, stations: 3, warnings: 2, weather: 5 }, 'navtex'), ['stations', 'warnings', 'weather', 'areas']);
eq('NAVTEX with no warnings: WARNINGS absent', shipLayersPresent({ ...none, stations: 3, weather: 5 }, 'navtex'), ['stations', 'weather', 'areas']);
eq('NAVTEX + a ship store + DSC alerts: all five, NAVTEX first', shipLayersPresent({ ...none, stations: 3, warnings: 1, weather: 1, ships: 12, dsc: 2 }, 'navtex'),
   ['stations', 'warnings', 'weather', 'ships', 'dsc', 'areas']);
eq('AIS mode with nothing heard yet: SHIPS is there (the mode is the map)', shipLayersPresent({ ...none, aisMode: true }, 'ships'), ['ships', 'areas']);
eq('AIS mode on a NAVTEX server: SHIPS first, then the NAVTEX layers with data', shipLayersPresent({ ...none, aisMode: true, stations: 4, weather: 9 }, 'ships'),
   ['ships', 'stations', 'weather', 'areas']);
eq("DSC's MAP: DSC first, its coast stations (HFDL's stations rule), ships from the store next", shipLayersPresent({ ...none, dsc: 1, ships: 3 }, 'dsc'), ['dsc', 'coast', 'ships', 'areas']);
eq('coast stations heard on a ships map: the layer after DSC', shipLayersPresent({ ...none, ships: 3, coast: 2 }, 'ships'), ['ships', 'coast', 'areas']);
eq('one layer alone: no toggle row at all', shipToggles(['ships']), []);
eq('the toggles in the order present', shipToggles(['dsc', 'ships', 'weather']).map((t) => t.label), ['DSC', 'SHIPS', 'WEATHER']);
const L = shipLayersOf('{"ships":false}', '{"weather":false}');
eq('saved toggles: the shipping map\'s and the old NAVTEX map\'s', [L.ships, L.weather, L.dsc, L.stations], [false, false, true, true]);
yes('a layer alone is drawn even when its toggle was saved off', shipOn('ships', ['ships'], L));
yes('an absent layer is never drawn', !shipOn('dsc', ['ships', 'stations'], L));
eq('the title', SHIPPING_TITLE, 'SHIPPING MAP');

console.log('── SHIPS: the live report and the store ──');
const store = storeSanitise({ now: 1000, count: 3, total: 3, vessels: [
  { mmsi: 235000001, kind: 'A', name: 'LIVE ONE (stored)', lat: 50.8, lon: -1.3, seen: 30, age: 900, posAge: 30, count: 9, pts: [[50.79, -1.31, 600], [50.8, -1.3, 30]] },
  { mmsi: 235000002, kind: 'A', name: 'OLD SHIP', lat: 50.9, lon: -1.2, seen: 7200, age: 9000, posAge: 7200, count: 3 },
  { mmsi: 235000003, kind: 'B', name: 'DAY OLD', lat: 50.95, lon: -1.1, seen: 90000, age: 99000, posAge: 90000, count: 2 },
  { mmsi: -4, kind: 'A' }, { mmsi: 'x' },
] })!;
eq('the store sanitised: three ships, the broken ones dropped, the track kept', [store.vessels.length, store.pts.get(235000001)?.length], [3, 2]);
const live = { type: 'ais', vessels: [{ mmsi: 235000001, kind: 'A', name: 'LIVE ONE', lat: 50.81, lon: -1.29, seen: 2, age: 950, posAge: 2, count: 12 }] } as any;
// ★★ Ships keep their OWN rule — never the NAVTEX time filter (Stuart, 2026-11-02): the store's ships heard within 6 h.
let v = shipShips(live, store);
eq('the live ship wins over its stored copy, then the store within 6 h (DAY OLD is not drawn)', v.map((x) => x.name), ['LIVE ONE', 'OLD SHIP']);
v = shipShips(null, store);
eq('no AIS here: the store alone, the same 6 h', v.map((x) => x.name), ['LIVE ONE (stored)', 'OLD SHIP']);
const it = shipItems(shipShips(null, store), { lat: 50.8, lon: -1.3 });
yes('a ship heard over an hour ago is drawn faded', it[1]._ic.html.startsWith('<div style="opacity:.45">') && !it[0]._ic.html.startsWith('<div style="opacity'));
yes('ship keys never collide with the NAVTEX keys', it.every((x) => x.key.startsWith('s:')));
eq('the rows: nearest first', shipRows(shipShips(null, store), { lat: 50.8, lon: -1.3 }).map((r) => r.name), ['LIVE ONE (stored)', 'OLD SHIP']);
eq('a server with the store switched off', storeSanitise({ vessels: [], count: 0, total: 0, off: 1 })?.off, true);

// ★★ beta96 the store keeps each ship's last SNR (vibe_ais_store.h, snrv 2): the stored row shows the same chip; an older
//    store (no snrv) gives none
{ const j = { now: 1, count: 2, total: 2, snrv: 2, vessels: [{ mmsi: 235000009, kind: 'A', name: 'KEPT', lat: 50, lon: -1, snr: 18, seen: 600, age: 900, posAge: 600, count: 3 },
                                                    { mmsi: 235000010, kind: 'A', name: 'OLDREC', lat: 50.1, lon: -1, seen: 600, age: 900, posAge: 600, count: 1 }] };
  const st = storeSanitise(j)!;
  eq('stored SNR kept from a snrv 2 store', st.vessels.map((v) => v.snr), [18, undefined]);
  eq('the stored ship row carries the chip', shipRows(st.vessels, null).map((r) => [r.snr, r.snrMode]), [[18, 'ais'], [undefined, undefined]]);
  eq('an older store (no snrv): no SNR', storeSanitise({ ...j, snrv: undefined })!.vessels.map((v) => v.snr), [undefined, undefined]); }
console.log('── DSC: the box and the gallery ──');
const calls = [{ id: 1, utc: 999_000, rf: 2187500, lat: 50.1, lon: -4.2, level: 3, line: 'DISTRESS 232001234 sinking', self: '232001234', distressId: '232001234' },
               { id: 2, utc: 500_000, rf: 2187500, lat: null, lon: null, level: 0, line: 'no position', self: '1', distressId: '' }] as any;
const live2 = dscPinsFromCalls(calls);
eq('the box: only calls with a position', live2.map((p) => [p.who, p.level, p.t]), [['232001234', 3, 999]]);
const gal = dscPinsFromGallery({ items: [
  { f: 'dsc-1.txt', k: 'dsc', t: 1000, title: 'DISTRESS 232001234 sinking', plat: 50.1, plon: -4.2, lv: 3 },
  { f: 'dsc-2.txt', k: 'dsc', t: 400, title: 'URGENCY 227000001 medical', plat: 47.3, plon: -3.1, lv: 2 },
  { f: 'nav.txt', k: 'navtex', t: 900, title: 'x', plat: 1, plon: 1 },
  { f: 'dsc-3.txt', k: 'dsc', t: 800, title: 'no pin' },
  { f: '../evil', k: 'dsc', t: 801, title: 'bad name', plat: 10, plon: 10, lv: 0 },
] });
eq('the gallery: the pinned DSC items only', gal.map((p) => [p.who, p.level, p.f]), [['232001234', 3, 'dsc-1.txt'], ['227000001', 2, 'dsc-2.txt'], ['', 0, '']]);
const both = dscPinsMerge(live2, gal);
eq('the same call heard both ways is ONE pin (box + gallery alert within 2 min)', both.length, 3);
// ★★ DSC's OWN rule, never the NAVTEX filter: a call for a day, a distress / urgency call for a week.
eq('within the day: every call', dscInRange(both, 1000).map((p) => p.t), [999, 801, 400]);
eq('two days on: the ordinary call has gone, the distress and the urgency stay', dscInRange(both, 1000 + 2 * 86400).map((p) => p.t), [999, 400]);
eq('eight days on: none', dscInRange(both, 1000 + 8 * 86400).length, 0);
const dItems = dscPinItems(both, null, 1000);
yes('a distress pin is bigger and ringed, ranked above everything', dItems[0]._ic.w === 30 && dItems[0]._ic.html.includes('SOS') && (dItems[0] as any)._rk > 2e13);
yes('the DSC glyph is a pin, not a ship', dscIcon(0).html.includes('<path d="M11 2 C7 2'));

console.log('── the KEY ──');
const keyAll = shipLegendRows(['ships', 'dsc']).map((r) => r[1]);
yes('ships and DSC glyphs in the KEY', keyAll.some((w) => w.startsWith('Ship under way')) && keyAll.some((w) => w.startsWith('DSC DISTRESS')));
eq('no ship rows when SHIPS is absent', shipLegendRows(['dsc']).some((r) => r[1].startsWith('Ship')), false);
eq('the weather arrows have their own KEY rows', windLegendRows().length, 6);

console.log('── the weather arrows ──');
const w1 = navWindSanitise({ k: 'a', bf: 8, sev: 2, from: 225, to: 45, chg: 'veer', k2: 'a', bf2: 9, sev2: 2, from2: 270, to2: 90 })!;
eq('sanitised', [w1.k, w1.bf, w1.to, w1.chg, w1.k2, w1.to2], ['a', 8, 45, 'veer', 'a', 90]);
eq('a broken wind is null', navWindSanitise({ k: 'zz' }), null);
eq('an arrow with no direction is drawn as none', navWindSanitise({ k: 'a', bf: 5, sev: 0 })!.k, 'n');
yes('bigger for a stronger wind', windLength(8) > windLength(4) && windLength(4) > windLength(0));
eq('colours: ink · amber · red', [windColour(0), windColour(1), windColour(2)], ['#cfe6ff', '#ffb74d', '#ff5a4a']);
const s1 = windSvg(w1);
yes('the arrow points downwind: rotated to 45° (SW wind)', s1.svg.includes('rotate(45 '));
yes('the later wind faint and dashed, BEHIND the first', s1.svg.indexOf('opacity="0.5"') >= 0 && s1.svg.indexOf('stroke-dasharray="3 3"') < s1.svg.lastIndexOf('rotate(45 '));
yes('the box fits the longest arrow', s1.size === windBox(w1) && s1.size >= windLength(9));
const vrb = windSvg(navWindSanitise({ k: 'v', bf: 3, sev: 0 })!), cyc = windSvg(navWindSanitise({ k: 'c', bf: 9, sev: 2 })!);
yes('VARIABLE: a dashed ring, no arrow', vrb.svg.includes('<circle') && vrb.svg.includes('VRB') && !vrb.svg.includes('rotate('));
yes('CYCLONIC: a curling arrow (an arc), red', cyc.svg.includes(' A') && cyc.svg.includes('#ff5a4a') && !cyc.svg.includes('rotate('));
eq('the compact label: "6–8 · ROUGH"', windLabel({ fmin: 6, fmax: 8, sea: 5, vis: 3 }, w1), '6–8 · ROUGH');
eq('…with fog', windLabel({ fmin: 4, fmax: 4, sea: 3, vis: 0 }, w1), '4 · SLIGHT · FOG');
eq('the words', windWords(w1), 'wind from the south-west, force 8, veering from the west, force 9 later — gale');
const met = navMetSanitise({ now: 2000, stale: 86400, areas: [{ id: 'thames', name: 'Thames', lat: 52.2, lon: 2.3, kind: 's', repeats: 0, fc: [
  { t: 1990, dir: 'SW', fmin: 6, fmax: 8, gale: 8, sea: 5, vis: 3, wx: 'rain', f: 'a.txt', txt: 'SW 6 TO 8. ROUGH.', wind: { k: 'a', bf: 8, sev: 2, from: 225, to: 45 } }] },
  { id: 'dover', name: 'Dover', lat: 51, lon: 1.4, kind: 's', repeats: 0, fc: [{ t: 1990, dir: 'E', fmin: 3, fmax: 4, gale: 0, sea: 3, vis: 4, wx: '', f: 'b.txt', txt: 'E 3 OR 4.' }] }] })!;
const ic = navMetIcon(met.areas[0]);
yes('the met marker IS the arrow + "6–8 · ROUGH" + the name', ic.html.includes('rotate(45 ') && ic.html.includes('6–8 · ROUGH') && ic.html.includes('THAMES'));
yes('the marker is centred on the arrow (name and label the same height)', ic.h === windBox(met.areas[0].fc[0].wind!) + 28);
yes('an older server (no wind): the pill as before', !navMetIcon(met.areas[1]).html.includes('<svg') && navMetIcon(met.areas[1]).html.includes('DOVER'));
yes('the card says what the arrows show', navMetCard(met.areas[0], 2000).includes('from the south-west, force 8'));
yes('…and the screen reader', navMetAria(met.areas[0]).includes('wind from the south-west'));

console.log('── beta88 the gallery\'s DSC row: a routine call with a position is on the map ──');
const T0 = 1800000000;
const gal88 = dscPinsFromGallery({ items: [
  { k: 'dsc', f: 'dsc-pos.txt', t: T0, title: 'ROUTINE POSITION · 366123450 (United States) · 36°51\'N 076°18\'W at 09:41 UTC', lv: 0, plat: 36.85, plon: -76.3 },
  { k: 'dsc', f: 'dsc-saf.txt', t: T0 - 60, title: 'SAFETY · 235000111 · 50°N 001°W', lv: 1, plat: 50, plon: -1 },
  { k: 'dsc', f: 'dsc-day.txt', t: T0 - 3600, title: 'DSC 8414.5 kHz · 20 Nov · 23 calls', lv: -1 },   // the day's log: no pin
] });
eq('the positioned routine and safety calls are pins (the day\'s log is not)', gal88.map((p) => [p.key, p.level]), [['d:g:dsc-pos.txt', 0], ['d:g:dsc-saf.txt', 1]]);
eq('…the row\'s words', dscGalSummary(gal88), 'AVIATION & MARITIME MAP · DSC calls with a position: 2');
eq('…with alerts counted', dscGalSummary([...gal88, { ...gal88[0], key: 'd:g:x', level: 3 }]), 'AVIATION & MARITIME MAP · DSC calls with a position: 3 · 1 distress');
eq('no pinned DSC call in the gallery: no row (no dead control)', dscGalSummary(dscPinsFromGallery({ items: [{ k: 'dsc', f: 'd.txt', t: T0, title: 'DSC log', lv: -1 }] })), null);
eq('…nor from the box\'s live calls alone (the row is the gallery\'s)', dscGalSummary([{ ...gal88[0], from: 'live' }]), null);
yes('the routine pin is on the map within the day', dscInRange(gal88, T0 + 3600).some((p) => p.key === 'd:g:dsc-pos.txt'));
yes('…its item and row, coloured routine', dscPinItems(gal88, null, T0).length === 2 && dscPinRows(gal88, null, T0)[0].colour === '#9fb3c8');
eq('…gone after a day (the shipping map\'s time rule): the empty text', dscInRange(gal88, T0 + 2 * 86400).length, 0);
eq('the empty text', DSC_SHIP_EMPTY, 'No DSC call with a position in this time.');

console.log(`\n${passes} passed, ${fails} failed`);
process.exit(fails ? 1 : 0);
