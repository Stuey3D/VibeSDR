// test_map_snap.ts — ★★★ 12-15 SNAP on a VibeServer's own maps (src/mapkit/mapSnap.ts), in node (npx tsx), silent unless a
// check fails:
//   · which items it follows: HFDL positions and DSC calls — never ADS-B, VDL2, ACARS or ADS-C (the real builders);
//   · which decode flies: the opening's data is history; a new key or a moved one, newer than the latest and fresh; a
//     person's hand holds the camera for SNAP_HOLD_MS (the pill still follows);
//   · AUTO is SNAP only with something to follow (`any`), the framing (aircraft + its station / a ship alone / the point), the
//     pill's words and place;
//   · the native map, the chrome and the web view are wired to it (the source's own lines).
import { readFileSync } from 'fs';
import {
  SnapTracker, SnapHome, SNAP_FOCUS_MS, snapCands, snapFrame, snapPillWords, snapPillPlace, snapStored, hfdlViaStation, hfdlStationAt,
  AUTO_FOLLOW_LABEL, SNAP_HOLD_MS, SNAP_PRIME_MS, SNAP_FRESH_MS, SNAP_BOX_MS, SNAP_PT_MS, type SnapCand,
  autoChoiceStored, autoChoiceStore, autoChoicePress, autoLatestLabel, autoFitLabel,
} from '../src/mapkit/mapSnap';
import { HFDL_SNAP_MAX_GL, HFDL_FLY_GL, hfdlSnapBox } from '../src/mapkit/hfdlFeatures';
import { avPlaneItems, avCompose, type AvPlane, type AvStation } from '../src/services/aviationMap';
import { dscPinItems, type DscPin } from '../src/services/shippingMap';
import { dscItems, type DscCall } from '../src/services/dsc';
import { trackKindCfg, TRACK_KINDS } from '../src/mapkit/trackKinds';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; if (!c) console.log(`  FAIL ${what}`); };
const eq = (a: unknown, b: unknown, what: string) => ok(JSON.stringify(a) === JSON.stringify(b), `${what}: ${JSON.stringify(a)} ≠ ${JSON.stringify(b)}`);

// ── 1. what is followed (the real builders) ──
const plane = (key: string, posSrc: string, lat: number, lon: number, extra: Partial<AvPlane> = {}): AvPlane =>
  ({ key, flight: key.toUpperCase(), lat, lon, posSrc, posAge: 5, src: [posSrc], srcAge: {}, age: 5, n: 1, ...extra } as AvPlane);
const stations: AvStation[] = [{ id: 7, name: 'Reykjavik, Iceland', lat: 64.1, lon: -21.9, khz: 8977, age: 10 }];
const items = avPlaneItems([
  plane('eth758', 'HFDL', 40, -40, { via: 'HFDL 8977 Reykjavik, Iceland' }),
  plane('baw1', 'ADS-B', 51, -1), plane('dlh2', 'VDL2', 50, 8), plane('afr3', 'ACARS', 48, 2), plane('ual4', 'ADS-C', 30, -60),
], null, 'app', stations);
const c1 = snapCands(items);
eq(c1.map((c) => c.key), ['a:eth758'], 'only the HFDL position is followed (never ADS-B, VDL2, ACARS, ADS-C)');
eq(c1[0]?.via, 'Reykjavik, Iceland', 'the station named from via');
eq(c1[0]?.gs, { lat: 64.1, lon: -21.9 }, 'the station placed from the stations heard');
ok(c1[0]?.cs === 'ETH758' && c1[0].kind === 'hfdl', 'the callsign, kind hfdl');
ok(!snapCands(avPlaneItems([plane('x', 'HFDL', 1, 1, { lastSeen: '12:00' })], null)).length, 'a "last seen" position is not a decode');
const comp = avCompose(null, { now: 0, count: 1, off: false, aircraft: [plane('k1', 'HFDL', 10, 10, { via: 'HFDL 8977 Reykjavik, Iceland' })], stations, adsb: { live: null, last: 0, off: false }, feeds: [], feedWarn: '' } as never,
                       'hfdl', { adsb: true, acars: true, vdl2: true, hfdl: true, adsc: true, stations: true, airports: true }, null, 'app');
ok(snapCands(comp.items).some((c) => c.gs?.lat === 64.1), 'avCompose hands the stations to the aircraft (plane + station framed)');
eq(hfdlViaStation('HFDL 8977 Reykjavik, Iceland'), 'Reykjavik, Iceland', 'via → station');
eq(hfdlViaStation('HFDL 11184'), '', 'via without a station');
eq(hfdlViaStation('VDL2 136.975'), '', 'not HFDL');
eq(hfdlStationAt('Reykjavik', stations), { lat: 64.1, lon: -21.9 }, 'a station by its first part');
eq(hfdlStationAt('Nowhere', stations), null, 'an unknown station');
const pin: DscPin = { key: 'd:1:2', lat: 50, lon: -5, level: 0, line: 'x', t: 1_700_000_000, who: '235012345', from: 'live' };
const dc = snapCands(dscPinItems([pin], null, 1_700_000_100, 'app'));
ok(dc.length === 1 && dc[0].kind === 'dsc' && dc[0].cs === 'MMSI 235012345' && dc[0].t === 1_700_000_000_000, 'a DSC pin (Air & Sea) is followed: MMSI, its time');
const call = { id: 'c1', rf: 2187.5, lat: 51, lon: 1, level: 3, line: 'DISTRESS', utc: 1_700_000_000_000, self: '', distressId: '211000000' } as unknown as DscCall;
const dd = snapCands(dscItems([call]));
ok(dd.length === 1 && dd[0].cs === 'MMSI 211000000' && dd[0].rgb === '255,75,75', 'a DSC call (the DSC map) is followed, in its level\'s colour');

// ── 2. which decode flies ──
const cand = (key: string, t: number, lat = 10, lon = 10, kind: 'hfdl' | 'dsc' = 'hfdl'): SnapCand => ({ key, t, lat, lon, kind, cs: key });
const T0 = 1_000_000_000_000;
let tr = new SnapTracker();
let r = tr.update([cand('a', T0 - 5000), cand('b', T0 - 1000)], T0);
ok(!r.arrived && !r.fly && r.latest?.key === 'b' && r.any, 'opening: history — the pill shows the newest, nothing flies');
r = tr.update([cand('a', T0 - 5000), cand('b', T0 - 1000), cand('c', T0 + 500)], T0 + 1000);
ok(!r.arrived && r.latest?.key === 'c', 'inside the first seconds: still history');
r = tr.update([cand('a', T0 - 5000), cand('b', T0 - 1000), cand('c', T0 + 500)], T0 + SNAP_PRIME_MS + 10);
ok(!r.arrived && !r.fly, 'the same data again: nothing new');
r = tr.update([cand('a', T0 - 5000), cand('b', T0 - 1000), cand('c', T0 + 500), cand('d', T0 + 4000)], T0 + SNAP_PRIME_MS + 1100);
ok(r.arrived?.key === 'd' && r.fly && r.latest?.key === 'd', 'a new decode flies');
r = tr.update([cand('a', T0 + 5000, 11, 11), cand('b', T0 - 1000), cand('c', T0 + 500), cand('d', T0 + 4000)], T0 + 5100);
ok(r.arrived?.key === 'a' && r.fly, 'an aircraft MOVED by a new position flies');
r = tr.update([cand('a', T0 + 5000, 11, 11), cand('e', T0 + 1000)], T0 + 6000);
ok(!r.arrived && r.latest?.key === 'a', 'a new item OLDER than the latest does not fly');
r = tr.update([cand('a', T0 + 5000, 11, 11), cand('f', T0 + 6500 - SNAP_FRESH_MS - 1)], T0 + 6500);
ok(!r.arrived, 'a stale position (a layer switched on) does not fly');
tr.touch(T0 + 7000);
r = tr.update([cand('a', T0 + 5000, 11, 11), cand('g', T0 + 7500)], T0 + 7600);
ok(r.arrived?.key === 'g' && !r.fly && r.latest?.key === 'g', 'a hand on the map holds the camera — the pill still follows');
r = tr.update([cand('a', T0 + 5000, 11, 11), cand('g', T0 + 7500), cand('h', T0 + 7000 + SNAP_HOLD_MS + 50)], T0 + 7000 + SNAP_HOLD_MS + 100);
ok(r.arrived?.key === 'h' && r.fly, '…and the next decode after the hold flies again (as the UberSDR map)');
r = tr.update([], T0 + 30_000);
ok(!r.any && !r.arrived && r.latest?.key === 'h', 'nothing to follow: no key (any false); the pill keeps the last');
r = tr.update([cand('h', T0 + 7000 + SNAP_HOLD_MS + 50)], T0 + 31_000);
ok(!r.arrived, 'an item back after a layer was off and on is not news');
tr = new SnapTracker();
r = tr.update([], T0);
ok(!r.any && !r.latest, 'no HFDL / DSC on this map: AUTO stays the auto fit');

// ── 3. the framing, the pill ──
const hf: SnapCand = { ...cand('x', T0, 40, -40), gs: { lat: 64.1, lon: -21.9 } };
let f = snapFrame(hf);
eq(f.pts, hfdlSnapBox({ lat: 40, lon: -40 }, { lat: 64.1, lon: -21.9 }), 'HFDL: the aircraft AND its station (the UberSDR snap box)');
ok(f.maxZoom === HFDL_SNAP_MAX_GL && f.ms === SNAP_BOX_MS, 'no closer than the UberSDR map\'s SNAP zoom, its 0.9 s');
f = snapFrame(cand('y', T0, 40, -40));
ok(!f.pts && f.zoom === HFDL_FLY_GL && f.ms === SNAP_PT_MS, 'HFDL without a known station: the point at the UberSDR map\'s fly zoom');
f = snapFrame({ ...cand('z', T0, 50, -5, 'dsc'), gs: { lat: 51, lon: 0 } });
ok(!f.pts && f.zoom === HFDL_FLY_GL && f.at.lat === 50 && f.at.lon === -5 && f.ms === SNAP_PT_MS, 'DSC: the ship ALONE, zoomed in at the UberSDR fly zoom (Stuart 12-15)');
eq(snapPillWords({ ...hf, cs: 'ETH758', via: 'Riverhead, New York, USA', t: T0 - 7000 }, T0), 'ETH758 via Riverhead, New York, USA · 7s ago', 'the pill');
eq(snapPillWords({ ...hf, cs: 'ETH758', via: 'Riverhead, New York, USA', t: T0 - 7000 }, T0, 320), 'ETH758 via Riverhead · 7s ago', 'a narrow map: the station\'s first part');
eq(snapPillWords({ ...cand('d', T0 - 120_000, 0, 0, 'dsc'), cs: 'MMSI 235012345' }, T0), 'MMSI 235012345 · 2m ago', 'a DSC pill');
const ins = { left: 0, right: 0, bottom: 34 };
eq(snapPillPlace({ mapW: 400, mapH: 800, listW: 0, listH: 0, insets: ins }), { bottom: 34, left: 10, right: 52 }, 'no LIST: the foot, in the safe area, clear of the zoom stack');
eq(snapPillPlace({ mapW: 400, mapH: 800, listW: 400, listH: 300, insets: ins }), { bottom: 318, left: 10, right: 52 }, 'a drawer across the foot: above it');
eq(snapPillPlace({ mapW: 1400, mapH: 800, listW: 420, listH: 700, insets: ins }), { bottom: 34, left: 430, right: 52 }, 'a side-column LIST: beside it, at the foot (never mid-screen)');
eq(snapPillPlace({ mapW: 1190, mapH: 1400, listW: 620, listH: 300, insets: ins }), { bottom: 34, left: 630, right: 52 }, '12-17 a drawer LIST with room beside it (the Mac window): at the foot beside it, as the web');
ok(snapStored(null) && snapStored('1') && !snapStored('0'), 'AUTO follows by default, remembered');
ok(AUTO_FOLLOW_LABEL === 'AUTO \u00b7 follow latest' && /export const AUTO_FOLLOW_LABEL = 'AUTO \\u00b7 follow latest';/.test(readFileSync('src/components/MapChrome.tsx', 'utf8')), 'AUTO\'s label = the UberSDR HFDL map\'s, app and web');

// ── 4. wired where it must be (and nowhere it must not) ──
eq(TRACK_KINDS.filter((k) => trackKindCfg(k).snap), ['dsc', 'airsea'], 'SNAP on the Air & Sea map and the DSC map only');
// ★★★ 12-21 TWO AUTO KEYS, ONE OWNER (Stuart, the Lenovo's PiAware + UberSDR HFDL map)
eq([autoChoicePress('snap', 'fit'), autoChoicePress('fit', 'snap'), autoChoicePress('snap', 'snap'), autoChoicePress('fit', 'fit'), autoChoicePress('off', 'fit'), autoChoicePress('off', 'snap')],
   ['fit', 'snap', 'off', 'off', 'fit', 'snap'], 'one owner: the other key takes over, the lit one = neither');
eq([autoChoiceStored(null), autoChoiceStored('1'), autoChoiceStored('0'), autoChoiceStored('fit')], ['snap', 'snap', 'off', 'fit'], 'stored: default follow (as before), old 1/0 still read');
eq(['snap', 'fit', 'off'].map((c) => autoChoiceStored(autoChoiceStore(c as 'snap' | 'fit' | 'off'))), ['snap', 'fit', 'off'], 'stored round trip');
ok(autoChoiceStore('fit') !== '1', 'an older build reads fit as not-following (never an unasked flight)');
eq([autoLatestLabel({ hfdl: true, dsc: false }), autoLatestLabel({ hfdl: false, dsc: true }), autoLatestLabel({ hfdl: true, dsc: true }), autoFitLabel('ADS-B'), autoFitLabel('')],
   ['AUTO \u00b7 latest HFDL', 'AUTO \u00b7 latest DSC', 'AUTO \u00b7 latest HFDL / DSC', 'AUTO \u00b7 fit to ADS-B', 'AUTO \u00b7 fit'], 'the keys\' words (Stuart\'s)');
const ntm = readFileSync('src/components/nativemap/NativeTrackMap.tsx', 'utf8');
ok(/if \(Date\.now\(\) < snapFlyUntil\.current\) return;/.test(ntm), 'native: no rebuild during a SNAP flight');
// ★★★ 12-21 TWO AUTO KEYS, ONE OWNER (Stuart): the fit is held only while SNAP is the chosen owner
ok(/if \(snapOwns\(\) && !firstFit\.current\) return;/.test(ntm) && /const snapOwns = \(\) => snapMode\(\) && choiceRef\.current !== 'fit';/.test(ntm), 'native: while AUTO · latest owns the camera the auto fit never moves it (its opening frame excepted); AUTO · fit to … runs it');
ok(/if \(\(k === 'auto' \|\| k === 'snap'\) && snapMode\(\)\)/.test(ntm) && /autoChoicePress\(choiceRef\.current, k === 'snap' \? 'snap' : 'fit'\)/.test(ntm), 'native: the two keys pick ONE owner (auto = fit to …, snap = latest)');
ok(/snapTr\.current\.touch\(Date\.now\(\)\)/.test(ntm), 'native: a hand on the map holds SNAP');
ok(/const sn = snapMode\(\) \? /.test(ntm) && /\.\.\.\(sn \? \{ snap: sn, choice: choiceRef\.current, snapKinds:/.test(ntm), 'native: the follow key (and the owner) only while there is something to follow');
ok(/glide\(center, zoom, false, ms\)/.test(ntm) && /easing: 'ease'/.test(ntm), 'native: MapLibre\'s own ease (the UberSDR map\'s)');
const chrome = readFileSync('src/components/MapChrome.tsx', 'utf8');
ok(/autoWords\(c\.auto, !!m\.autoFollow \|\| !!c\.snap, c\.snap \? SNAP_WHAT : 'flight'\)/.test(chrome) && !/SNAP_LABEL/.test(chrome), 'the MAP card: AUTO follows the latest HFDL / DSC, no separate SNAP key');
const web = readFileSync('web/client/src/mapChrome.ts', 'utf8'), webSnap = readFileSync('web/client/src/mapSnapWeb.ts', 'utf8');
ok(/snapCands\(items\)/.test(webSnap) && /map\.flyToBounds\(/.test(webSnap) && /map\.flyTo\(/.test(webSnap), 'web: the same rule, flown with the map\'s own animation');
ok(/if \(this\.snap\?\.deferFeed\(items\)\) return;/.test(web) && /this\.snap\?\.items\(items\)/.test(web), 'web: nothing is fed to the map under a flight');
ok(/btn: this\.fitBtn, snapBtn:/.test(web) && /class="btn fit snapKey" type="button" hidden/.test(web) && /this\.setMode\(r\.any\)/.test(webSnap) && /k\.hidden = !?true|k\.hidden = false/.test(webSnap), 'web: a second key, AUTO · latest, only while there is something to follow');
ok(/if \(!this\.mode \|\| !\(e\.target instanceof Node\)\) return;/.test(webSnap) && /e\.stopPropagation\(\); this\.press\('snap'\);/.test(webSnap) && /e\.stopPropagation\(\); this\.press\('fit'\);/.test(webSnap), 'web: either key is caught before the auto fit sees it and picks ONE owner');
ok(/this\.snap\?\.touch\(\)/.test(web), 'web: a hand on the map holds SNAP');
ok(/mixed: true, snap: true/.test(readFileSync('web/client/src/main.ts', 'utf8')), 'web: the Air & Sea view has SNAP');
ok(/ring\(/.test(readFileSync('web/mapkit/adsblayer.js', 'utf8')) && /ring: ring/.test(readFileSync('web/mapkit/tracklayer.js', 'utf8')), 'web: the layers\' own arrival rings, reused');

// ── ★★ 12-16 going HOME (Stuart: "time out after a few seconds and return to the full zoomed out level") ──
{
  const H = new SnapHome<string>();
  eq(H.dueIn(0), null, "home: nothing kept, nothing due");
  H.leave("overview"); eq(H.dueIn(0), null, "home: not due while flying");
  H.landed(1000); eq(H.dueIn(1000), SNAP_FOCUS_MS, "home: due SNAP_FOCUS_MS after landing");
  H.leave("aircraft A"); eq(H.home, "overview", "home: a second flight keeps the FIRST view (the overview, not the last aircraft)");
  eq(H.dueIn(2000), null, "home: a new flight restarts the wait");
  H.landed(3000); eq(H.dueIn(3000 + SNAP_FOCUS_MS + 5), 0, "home: overdue = now");
  eq(H.take(), "overview", "home: taken"); eq(H.dueIn(0), null, "home: forgotten once taken");
  H.leave("v2"); H.landed(0); H.touch(); eq(H.dueIn(0), null, "home: a hand on the map forgets it");
  ok(SNAP_FOCUS_MS >= 3000 && SNAP_FOCUS_MS <= 10000, "home: a few seconds");
  const ntm2 = readFileSync("src/components/nativemap/NativeTrackMap.tsx", "utf8"), hf2 = readFileSync("src/components/nativemap/NativeHfdlMap.tsx", "utf8"), ws2 = readFileSync("web/client/src/mapSnapWeb.ts", "utf8");
  ok(/snapHome\.current\.leave\(/.test(ntm2) && /snapHomeSoon\(\)/.test(ntm2) && /snapTr\.current\.touch\(Date\.now\(\)\); snapHomeOff\(\)/.test(ntm2), "native Air & Sea: goes home, a hand cancels");
  ok(/home\.current\.leave\(/.test(hf2) && /goHomeSoon\(\)/.test(hf2) && /if \(s\.userInteraction\) homeOff\(\)/.test(hf2), "native HFDL map: goes home, a hand cancels");
  ok(/this\.home\.leave\(this\.camNow\(\)\)/.test(ws2) && /this\.home\.landed\(Date\.now\(\)\); this\.homeSoon\(\)/.test(ws2) && /this\.home\.touch\(\); clearTimeout\(this\.homeT\)/.test(ws2), "web: goes home, a hand cancels");
  ok(/snapGo\(c, true, true\)/.test(ntm2) && /fitToLatest\(l\.key, l\.gsid, true\)/.test(hf2) && /if \(this\.selAfter\) this\.home\.touch\(\)/.test(ws2), "the PILL pressed: it stays");
}

console.log(`test_map_snap: ${pass} passed, ${fail} failed`);
if (fail) process.exit(1);
