/* test_aprs_stored.ts — ★★ b101 HF APRS ON THE AMATEUR MAP (src/utils/aprsStored.ts; Stuart 12-03: "HF APRS stations on the
 * map, like the VHF ones").
 *
 * What was wrong: the map's APRS layer held only this listener's APRS box; background decoding's APRS (the RX888's HF
 * APRS on 10.1476 MHz, 300 Bd — and 2 m's) went to the gallery's day card and never reached the map. Here: synthetic APRS
 * day cards (the RX888's real HF card of 2026-12-03, cut down, and a 2 m card) → the loader → digiAprsPoints, as both hosts
 * run it: every positioned station on the map with its symbol, its track (a b101 card's "For the map"), the digipeater and
 * the channel ("HF 10147.6 kHz · via F1ZXR-3"), objects and weather stations included, no fixed count cut, the HEARD IN
 * window obeyed, a live station winning over its remembered self, and the hosts wired to it.
 *   npx tsx scripts/test_aprs_stored.ts
 */
import { readFileSync } from 'node:fs';
import { aprsCardParse, aprsStoredMerge, aprsStoredAsStations, aprsWithStored, aprsBandWords, aprsBandOf, aprsSymOfName,
         APRS_CARD_SLOT, APRS_CARDS_MAX, type AprsStoredStation } from '../src/utils/aprsStored';
import { amMeshLoader, amMeshCardPick, amListRows, amKeep } from '../src/utils/amateurMap';
import { digiAprsPoints } from '../src/utils/digiMapShared';
import { setClientMapRows } from '../src/utils/mapCeiling';
import { aprsIcon } from '../src/utils/aprsSymbols';

let pass = 0, fail = 0;
const ok = (c: unknown, what: string) => { if (c) pass++; else { fail++; console.log(`FAIL ${what}`); } };
const eq = (a: unknown, b: unknown, what: string) => ok(JSON.stringify(a) === JSON.stringify(b), `${what}: ${JSON.stringify(a)} ≠ ${JSON.stringify(b)}`);

const DAY = 1796256000;            // 2026-12-03 00:00 UTC (the RX888's card)
const NOW = DAY + 16 * 3600 + 30 * 60;   // 16:30 UTC that day

// ── the RX888's HF card (a b100 server: no "For the map" section) ──
const HF_CARD_OLD = `APRS 2026-12-03 · 35 stations: 1 station on the move or fixed, 5 objects, 19 stations with positions, 5 statuses, 1 other, 4 weather stations
316 messages logged · every radio on this server · updated 16:24 UTC

Most heard: F5NVY (74)
Newest: F5ZWS-3

last   first  count  station
16:23  08:09      3  F5ZWS-3 · digipeater · (BOULOC 1038m JN14KD) 2 · 44.1497 2.8793 · via F1ZXR-3
16:23  07:57     10  F4GCF-3 · status: No stations have been heard except via a digipeater. · via F1ZXR-3
16:23  07:55     74  F5NVY · house · digipeteur VHF 144,800 mhz {UIV32} · 45.5270 2.1638
16:22  07:55      6  F6KBR-4 · digipeater (overlay) · Digi APRS66 * Tautavel * 512m · 42.8308 2.7698 · via F1ZXR-3
16:22  08:02     21  F5NVY-3 · house (HF) · -GATEWAY HF/VHF YAGUI au 240 deg {UIV32} · 45.5200 2.1670
16:22  08:08      8  F5ZQC-13 · weather station · 14.4 °C · 32 % RH · wind 2 km/h NW · gust 2 km/h · 0.0 mm today · 1027.5 hPa · V136OTW1 · 42.9928 1.3937 · via F1ZXR-3
16:21  07:51     41  F1ZXR-3 · telemetry
16:20  08:00      5  439.850-T (F1ZXR-3) · repeater · 1750---R-430.450 -T-439.850 · 42.9187 1.5872
16:20  16:20      1  F4GCF · weather station · 11.1 °C · 61 % RH · wind 3 km/h E · gust 3 km/h · 0.0 mm today · 1035.0 hPa · via F4GCF-3 · 43.6382 0.5273 · via F1ZXR-3
16:08  16:08      1  F4EWZ-9 · car · 130 km/h SE · 154 m · Seb JN19PT AP510 1w 4.25V 22.9C X · 43.4513 1.5997 · via F1ZXR-3
08:05  08:05      1  F5ZQC-3 · status: SysOp F6DEV -  f6dev@free.fr  73! · via F1ZXR-3
`;
const HF_ITEM = { f: '20261203-000000-aprs-10147k6-306c.txt', s: 'aprs-20790-10148-card', t: DAY, hz: 10147600, m: 'usb', ri: 'cf90608c' };

// ── 1. an older card: positions, via, the symbol read back from its name ──
const old = aprsCardParse(HF_CARD_OLD, HF_ITEM);
eq(old.length, 8, 'the old card: every row WITH A POSITION (8 of 11 — statuses and telemetry have none)');
const zws = old.find((s) => s.key === 'F5ZWS-3')!;
ok(zws && zws.lat === 44.1497 && zws.lon === 2.8793 && zws.via === 'F1ZXR-3' && zws.sym === '/#' && zws.hz === 10147600, 'F5ZWS-3: 44.1497 2.8793, via F1ZXR-3, a digipeater, on 10147.6 kHz');
ok(zws.last === DAY + 16 * 3600 + 23 * 60 && zws.first === DAY + 8 * 3600 + 9 * 60 && zws.count === 3, 'its last / first heard and count');
const nvy = old.find((s) => s.key === 'F5NVY')!;
ok(nvy && nvy.lat === 45.527 && nvy.lon === 2.1638 && nvy.via === '' && nvy.sym === '/-', 'F5NVY heard direct: no via, a house');
eq(old.find((s) => s.key === 'F6KBR-4')?.sym, '\\#', 'a digipeater with an overlay → the alternate table');
eq(old.find((s) => s.key === 'F5NVY-3')?.sym, '\\-', 'house (HF) → \\-');
const obj = old.find((s) => s.key === 'obj:439.850-T')!;
ok(obj && obj.kind === 'object' && obj.name === '439.850-T' && obj.from === 'F1ZXR-3' && obj.sym === '/r', 'an OBJECT (a repeater) with its owner');
const wx = old.find((s) => s.key === 'F5ZQC-13')!;
ok(wx && wx.kind === 'weather' && wx.sym === '/_' && wx.comment.includes('14.4 °C') && wx.comment.includes('1027.5 hPa'), 'a WEATHER STATION, its report in the card');
eq(old.find((s) => s.key === 'F4GCF')?.via, 'F1ZXR-3', 'the LAST via after the position is the path (a comment saying "via F4GCF-3" is not)');
ok(!old.some((s) => s.key === 'F4GCF-3' || s.key === 'F1ZXR-3' || s.key === 'F5ZQC-3'), 'no position, not on the map');
eq(old.find((s) => s.key === 'F4EWZ-9')?.trail, [[43.4513, 1.5997]], 'an old card: one point (no track on it)');

// ── 2. a b101 card: "For the map" — the exact symbol and the track ──
const HF_CARD_NEW = HF_CARD_OLD + `
For the map (station · symbol · track):
F5ZWS-3 · /# · 44.1497,2.8793
F6KBR-4 · 6# · 42.8308,2.7698
F4EWZ-9 · /> · 43.5000,1.5000 43.4800,1.5500 43.4513,1.5997
439.850-T (F1ZXR-3) · /r · 42.9187,1.5872
NOBODY · /> · 1,1
`;
const nw = aprsCardParse(HF_CARD_NEW, HF_ITEM);
eq(nw.length, 8, 'the b101 card: the same stations');
eq(nw.find((s) => s.key === 'F6KBR-4')?.sym, '6#', 'the overlay digit kept (a digi with overlay 6)');
eq(nw.find((s) => s.key === 'F4EWZ-9')?.trail, [[43.5, 1.5], [43.48, 1.55], [43.4513, 1.5997]], 'the car: its TRACK');
eq(nw.find((s) => s.key === 'obj:439.850-T')?.sym, '/r', 'an object found by its row name');

// ── 3. the band words ──
eq(aprsBandWords(10147600), 'HF 10147.6 kHz', 'HF words');
eq(aprsBandWords(144800000), 'VHF 144.800 MHz', 'VHF words');
eq(aprsBandWords(432500000), 'UHF 432.500 MHz', 'UHF words');
eq([aprsBandOf(0), aprsBandOf(7e6), aprsBandOf(145e6)], ['', 'HF', 'VHF'], 'bands');
eq(aprsSymOfName('weather station'), '/_', 'a name → its symbol'); eq(aprsSymOfName('nonsense'), '', 'an unknown name → none');

// ── 4. the loader over HF + VHF cards → the map's points (as both hosts run it) ──
const VHF_CARD = `APRS 2026-12-03 · 2 stations
4 messages logged · every radio on this server · updated 16:25 UTC

last   first  count  station
16:25  12:00      3  G4ABC-9 · car · 50 km/h N · 51.5000 -0.1000 · via MB7UH
16:10  16:10      1  F5NVY · house · VHF side · 45.5270 2.1638
`;
const VHF_ITEM = { f: '20261203-000000-aprs-144800k-aa11.txt', s: 'aprs-20790-144800-card', t: DAY, hz: 144800000, m: 'nfm', ri: 'cc33dd44' };
const items = [HF_ITEM, VHF_ITEM, { f: '20261203-000000-aprs-10147k6-986a.txt', s: 'aprs-20790-10148-log1', t: DAY, hz: 10147600 },
               { f: 'x.txt', s: 'ismnodes-868-2026-12-03', t: DAY }];
eq(amMeshCardPick(items, '24h', NOW, APRS_CARDS_MAX, APRS_CARD_SLOT).map((c) => c.f).sort(), [HF_ITEM.f, VHF_ITEM.f].sort(), 'the APRS CARDS only (not the log, not ISM)');
const reads: string[] = [];
const load = amMeshLoader<AprsStoredStation>({
  list: async () => items,
  card: async (f, _t, it) => { reads.push(f); return aprsCardParse(f === HF_ITEM.f ? HF_CARD_NEW : VHF_CARD, it); },
  merge: aprsStoredMerge, slot: APRS_CARD_SLOT, cards: APRS_CARDS_MAX,
});
(async () => {
  const stored = (await load('24h', NOW))!;
  ok(Array.isArray(stored) && reads.length === 2, `both cards read (${reads.length})`);
  eq(stored.length, 9, 'HF and VHF together: one per station (F5NVY on both is one)');
  const both = stored.find((s) => s.key === 'F5NVY')!;
  ok(both.hz === 10147600 && both.count === 75 && both.radios?.includes('cf90608c') && both.radios?.includes('cc33dd44'),
     `heard on both: the newest (HF, 16:23) wins; counts add; both radios (${both.hz} ${both.count} ${both.radios})`);
  // the map's points, as the hosts build them (a live box with one station of its own on 2 m)
  const liveList = [{ key: 'M0LIVE-7', from: 'M0LIVE', kind: 'position', sym: '/[', symName: 'jogger', lat: 51.6, lon: -1.2, seen: 5, count: 2, via: 'MB7UK' },
                    { key: 'G4ABC-9', from: 'G4ABC', kind: 'position', sym: '/>', symName: 'car', lat: 51.51, lon: -0.11, seen: 2, count: 4 }];
  const pts = digiAprsPoints(aprsWithStored(liveList, 144800000, stored, NOW), (st) => aprsIcon(st).html, () => undefined, () => null);
  eq(pts.length, 10, 'the live box\'s two + the remembered eight others');
  const p = pts.find((x) => x.key === 'F5ZWS-3')!;
  ok(p && p.band === 'HF 10147.6 kHz' && p.via === 'F1ZXR-3' && p.heard === 'HF 10147.6 kHz · via F1ZXR-3' && p.stored === true,
     `the HF station's popup line: "${p?.heard}"`);
  ok(p.svg.startsWith('<svg ') && p.symName === 'digipeater', 'its own symbol (our SVG), the same as a live one');
  const car = pts.find((x) => x.key === 'F4EWZ-9')!;
  eq(car.trail.length, 3, 'the HF car\'s track reaches the map');
  ok(pts.find((x) => x.key === 'obj:439.850-T')?.call === '439.850-T', 'the object is drawn under its name');
  ok(pts.find((x) => x.key === 'F5ZQC-13')?.kind === 'weather', 'the weather station is drawn');
  const g = pts.find((x) => x.key === 'G4ABC-9')!;
  ok(g.age === 2 && g.band === 'VHF 144.800 MHz' && !g.stored, 'LIVE wins over its remembered self (age 2 s, the box\'s channel)');
  ok(pts.find((x) => x.key === 'M0LIVE-7')?.heard === 'VHF 144.800 MHz · via MB7UK', 'a live station: its channel and via');
  // the APRS list (both hosts' amListRows) says HF first
  const rows = amListRows('aprs', { aprs: pts.map((x) => ({ key: x.key, call: x.call, age: x.age, km: x.km, symName: x.symName, comment: x.comment, band: x.band })) }, '24h');
  ok(rows.some((r) => r.key === 'aprs:F5ZWS-3' && r.second.startsWith('HF 10147.6 kHz · digipeater')), 'the list row says HF 10147.6 kHz first');

  // ── 5. the HEARD IN window: 1 h at 16:30 keeps the 16:08+ rows, drops the morning's ──
  ok(amKeep(pts.find((x) => x.key === 'F4EWZ-9')!.age, '1h') && !amKeep(NOW - (DAY + 8 * 3600), '1h'), 'the window rule applies to remembered APRS');
  const morning = (await load('1h', NOW + 7 * 86400)) ?? [];
  eq(morning.length, 0, 'a week later, the 1 h window: nothing (the day cards are out of it)');

  // ── 6. NO FIXED COUNT CUT: 5000 stations → all 5000 (the map's ceiling, not 1000) ──
  setClientMapRows(8192);
  const many = Array.from({ length: 5000 }, (_, i) => ({ key: `S${i}`, from: `S${i}`, kind: 'position', sym: '/-', lat: 40 + i / 1e4, lon: 2, seen: i, count: 1 }));
  eq(digiAprsPoints(many, (st) => aprsIcon(st).html, () => undefined, () => null).length, 5000, 'every station drawn (no 1000 cut)');
  eq(aprsStoredAsStations([{ ...zws }], NOW)[0].seen, NOW - zws.last, 'a remembered station\'s age = since last heard');

  // ── 7. the hosts are wired to it ──
  const web = readFileSync('web/client/src/main.ts', 'utf8'), app = readFileSync('src/screens/SDRScreen.tsx', 'utf8');
  const page = readFileSync('web/client/src/digiMapPage.ts', 'utf8'), ov = readFileSync('src/components/MapOverlay.tsx', 'utf8');
  ok(/amMeshLoader<AprsStoredStation>\(\{[^]*kind=aprs[^]*aprsCardParse[^]*APRS_CARD_SLOT/.test(web) && /aprsWithStored\(aprsLast\?\.stations/.test(web), 'web: the APRS cards loaded, merged with the box');
  ok(/amMeshLoader<AprsStoredStation>\(\{[^]*kind=aprs[^]*aprsCardParse[^]*APRS_CARD_SLOT/.test(app) && /aprsWithStored\(aprsList\?\.stations/.test(app), 'app: the same');
  ok(/esc\(a\.heard\)/.test(page) && /slice\(0, \$\{mapRows\(\)\}\)\.filter\(\(a\) => a && typeof a === 'object'/.test(page), 'web map page: the popup says where; the ceiling, not 1000');
  ok(/esc\(a\.heard\)/.test(ov) && /heard:String\(x\.heard/.test(ov), 'app map page: the popup says where');

  console.log(`test_aprs_stored: ${pass} passed, ${fail} failed`);
  process.exit(fail ? 1 : 0);
})();
