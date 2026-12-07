/**
 * The app's ISM (src/services/ism.ts) against the web client's (web/client/src/ism.ts) — ONE RULE, TWO READERS
 * (2026-10-25): the same reports through both sanitisers, lines in every unit, ages, status lines, the filter (KEY FOB
 * includes suspected fobs), the capability and the band neighbours.
 *
 * Run: npx tsx scripts/test_ism_app.ts   (run-tests.sh does)
 */
import * as web from '../web/client/src/ism.ts';
import * as app from '../src/services/ism.ts';
import { needleGeometry } from '../src/utils/needleGeometry.ts';
import { readFileSync } from 'node:fs';

let fails = 0, passes = 0;
const eq = (what: string, got: unknown, want: unknown) => {
  if (JSON.stringify(got) === JSON.stringify(want)) { passes++; return; }
  fails++; console.error(`FAIL ${what}\n   got  ${JSON.stringify(got)}\n   want ${JSON.stringify(want)}`);
};

const report = {
  type: 'ism', band: '433', bandName: '433.92 MHz ISM', centre: 433_920_000, custom: 0, bursts: 41, unknown: 3, gain: 33.8, gainAuto: 1,
  capture: 100,
  devices: [
    { key: 'd1', kind: 'weather', make: 'Oregon', model: 'THGR122NX', name: 'Oregon THGR122NX', line: 'Oregon THGR122NX · 12.4 °C · 81 % RH · ch 2',
      temp: 12.43, hum: 81, ch: 2, wind: 18, gust: 29.4, dir: 250, rain: 3.25, rainRate: 1.2, batt: 1, freq: 433_910_000, snr: 18, seen: 4, count: 9 },
    { key: 'd2', kind: 'tpms', make: '', model: 'type A', name: 'TPMS #2', line: 'TPMS #2 · type A · 33 PSI · 18 °C', kpa: 228, temp: 18.4, nick: 2,
      freq: 433_920_000, snr: 11, seen: 75, count: 2 },
    { key: 'd3', kind: 'suspectfob', make: '', model: '', name: 'Suspected key fob #1', line: 'Suspected key fob #1 · button press',
      freq: 434_134_000, snr: 14, seen: 3700, count: 1 },
    { key: 'd4', kind: 'keyfob', make: 'KeeLoq', model: '', name: 'Key fob #3', line: 'Key fob #3 · KeeLoq · button 2', button: '2',
      freq: 433_920_000, snr: 20, seen: 1, count: 4 },
    { key: 'd5', kind: 'energy', name: 'Owl CM180', line: 'Owl CM180 · 1.23 kW', watts: 1234, freq: 433_900_000, seen: 30 },
    { key: 'd6', kind: 'meter', make: 'Kamstrup', model: 'Cold water meter', name: 'Cold water meter · Kamstrup · 87654321', id: '87654321',
      line: 'Cold water meter · Kamstrup · 87654321 · v0x1B · 123.456 m³ · flow 0.012 m³/h · 30 Sep 120.111 m³ · no alarms · every 16 s · signal 18 dB',
      extra: 'v0x1B · 123.456 m³ · flow 0.012 m³/h · 30 Sep 120.111 m³ · no alarms · every 16 s', mfr: 'KAM', wm: 'C1-A', ver: 27, devType: 22,
      sec: 0, secText: 'not encrypted', acc: 12, sts: 0, every: 16, rx: 92, vol: 123.456, flow: 0.012,
      records: [{ q: 'volume', v: 123.456, u: 'm³', st: 0, fn: 'inst' }, { q: 'date', t: '2026-09-30', st: 1, fn: 'inst' }, { q: 'nonsense' , st: 'x' }, 7],
      freq: 868_950_000, snr: 18, seen: 2, count: 3 },
    { key: 'd7', kind: 'meter', make: 'Sensus', model: 'Water meter', name: 'Water meter · Sensus · 12345678', id: '12345678',
      line: 'Water meter · Sensus · 12345678 · v0x68 · encrypted (AES) · every 16 s · signal 24 dB', mfr: 'SEN', wm: 'T1', ver: 104, devType: 7,
      sec: 5, secText: 'encrypted (AES)', encBlocks: 2, encLen: 32, acc: 42, sts: 4, batt: 0, freq: 868_951_000, snr: 24, seen: 9, count: 12 },
    { kind: 'sensor', name: 'no line — dropped' },
    'not an object',
  ],
};

const w = web.ismSanitise(report), a = app.ismSanitise(report);
eq('the same report through both sanitisers', a, w);
eq('a non-device is dropped', a?.devices.length, 7);
eq('not a report', app.ismSanitise({ type: 'adsb' }), null);

for (const u of [{ mph: false, pressure: 'psi' }, { mph: true, pressure: 'kpa' }, { mph: true, pressure: 'bar' }, { mph: false, pressure: 'bar' }] as const) {
  for (const d of a!.devices) eq(`line ${d.key} in ${u.mph ? 'mph' : 'km/h'} / ${u.pressure}`, app.ismLine(d, u), web.ismLine(d as any, u));
}
for (const s of [-1, 0, 1.9, 2, 59, 61, 3599, 3600, 3900, 7200]) eq(`ago ${s}`, app.ismAgo(s), web.ismAgo(s));
eq('status', app.ismStatus(a!), web.ismStatus(w!));
// ★ V12 meters: the detail, the line in every unit (none applies), the status's meter count and the 0.9 MS/s gap
for (const d of a!.devices.filter((x) => x.kind === 'meter')) eq(`meter detail ${d.key}`, app.ismMeterDetail(d), web.ismMeterDetail(d as any));
eq('a meter line ignores units', app.ismLine(a!.devices[5], { mph: true, pressure: 'bar' }), a!.devices[5].line);
eq('meter detail', app.ismMeterDetail(a!.devices[6]), ['T1 · 868.951 MHz · 24 dB over the noise · access number 42', 'encrypted (AES) · 2 blocks · 32 bytes']);
eq('meter detail with readings', app.ismMeterDetail(a!.devices[5]),
   ['C1-A · 868.950 MHz · 18 dB over the noise · heard 92 % · access number 12', 'not encrypted', 'volume: 123.456 m³', 'date: 2026-09-30 (stored 1)', 'nonsense: — ']
     .map((x) => x.trimEnd()));
const r868 = { ...report, band: '868', bandName: '868 MHz SRD', rate: 900_000, meters: 2, wmGap: 1 };
eq('status: meters and the 0.9 MS/s gap', app.ismStatus(app.ismSanitise(r868)!), web.ismStatus(web.ismSanitise(r868)!));
eq('status words', app.ismStatus(app.ismSanitise(r868)!).includes('2 meters · 868.95 not covered at 0.9 MS/s'), true);
eq('the meter filter', app.ismRows(a, 'meter').map((d) => d.key), ['d6', 'd7']);
eq('the empty meter line', app.ismEmptyText('meter'), web.ismEmptyText('meter'));
eq('ages tick on between reports', app.ismAged(a!, 4).devices.map((d) => d.seen), web.ismAged(w!, 4).devices.map((d) => d.seen));
eq('…by the seconds since the report', app.ismAged(a!, 4).devices[0].seen, a!.devices[0].seen + 4);
eq('…and not at all at 0', app.ismAged(a!, 0), a);
const custom = app.ismSanitise({ ...report, custom: 1, centre: 433_420_000 })!;
eq('status on an exact frequency', app.ismStatus(custom), web.ismStatus(web.ismSanitise({ ...report, custom: 1, centre: 433_420_000 })!));
eq('band text on an exact frequency', app.ismBandText(custom), '433.420 MHz');
eq('kinds offered', app.ISM_KINDS, web.ISM_KINDS);

// ★ The filter — the web draws rows from ismListHtml; the same rows in the same order (data-key) here.
for (const k of app.ISM_KINDS) {
  const html = web.ismListHtml(w!, k.id, app.ISM_UNITS_DEFAULT);
  const webKeys = [...html.matchAll(/data-key="([^"]*)"/g)].map((m) => m[1]);
  eq(`filter ${k.id}: the web's rows`, app.ismRows(a, k.id).map((d) => d.key), webKeys);
  if (!webKeys.length) eq(`filter ${k.id}: the empty line`, html.includes(app.ismEmptyText(k.id)), true);
}
eq('KEY FOB shows the suspected ones', app.ismRows(a, 'keyfob').map((d) => d.kind), ['suspectfob', 'keyfob']);

// ── The capability ──
eq('no field: no control', app.parseIsmCapability({ dab: true }), undefined);
eq('true without bands: no control', app.parseIsmCapability({ ism: true }), undefined);
const cap = app.parseIsmCapability({ ism: true, ismBands: [{ id: '433', name: '433.92 MHz ISM', hz: 433_920_000 },
  { id: '868', name: '868 MHz SRD', hz: 868_600_000 }, { id: 9 }], ismLanding: '433' });
eq('live, the bands this radio reaches', cap, { ok: true, why: '', bands: [{ id: '433', name: '433.92 MHz ISM', hz: 433_920_000 },
  { id: '868', name: '868 MHz SRD', hz: 868_600_000 }], landing: '433' });
{ // ★ the band list is BOUNDED, not capped at a design number — beta71 filled the old 8 exactly (315…923); the worldwide
  //   LoRa blocks need more. The three clients must agree (the web page and the R36S read the same vibeserver.json).
  const many = (n: number) => Array.from({ length: n }, (_, i) => ({ id: `b${i}`, name: `Band ${i}`, hz: 300_000_000 + i * 1_000_000 }));
  eq('20 bands: all kept, in order', app.parseIsmCapability({ ism: true, ismBands: many(20) })!.bands.map((b: any) => b.id), many(20).map((b) => b.id));
  eq('a runaway list stops at ISM_MAX_BANDS', app.parseIsmCapability({ ism: true, ismBands: many(5000) })!.bands.length, app.ISM_MAX_BANDS);
  eq('the bound is generous (> 8)', app.ISM_MAX_BANDS > 8, true);
  const webSrc = readFileSync(new URL('../web/client/src/main.ts', import.meta.url), 'utf8');
  const hhSrc = readFileSync(new URL('../handheld-ui/src/map_modes.h', import.meta.url), 'utf8');
  eq('web page: same bound', (webSrc.match(/typeof b\.hz === 'number'\)\.slice\(0, (\d+)\)/) || [])[1], String(app.ISM_MAX_BANDS));
  eq('R36S: same bound', (hhSrc.match(/b\["hz"\]\.kind == Json::Num && out\.size\(\) < (\d+)\)/) || [])[1], String(app.ISM_MAX_BANDS));
}
eq('refused: greyed with the reason', app.parseIsmCapability({ ism: false, ismWhy: 'Locked centre on a shared dial', ismBands: [{ id: '433', name: 'x', hz: 1 }] }),
   { ok: false, why: 'Locked centre on a shared dial', bands: [{ id: '433', name: 'x', hz: 1 }], landing: '433' });
eq('neighbours at the bottom', app.ismNeighbours(cap, a).prev, null);
eq('neighbours: up is 868', app.ismNeighbours(cap, a).next?.id, '868');
eq('neighbours: unknown band', app.ismNeighbours(cap, { ...a!, band: 'zz' }), { prev: null, next: null });

// ── The listener's choices ──
eq('prefs default', app.parseIsmPrefs(null), { filter: 'all', units: { mph: false, pressure: 'psi' } });
eq('prefs kept', app.parseIsmPrefs('{"filter":"tpms","mph":true,"pressure":"bar"}'), { filter: 'tpms', units: { mph: true, pressure: 'bar' } });
eq('prefs junk', app.parseIsmPrefs('{"filter":"evil","pressure":"atm"}'), { filter: 'all', units: { mph: false, pressure: 'psi' } });
eq('pressure cycles psi → kPa → bar → psi', [app.nextPressure('psi'), app.nextPressure('kpa'), app.nextPressure('bar')], ['kpa', 'bar', 'psi']);

// ── ★ beta72 BANDS (Stuart 11-13): one key replaces ◀ ▶; the list carries each band's region; no stop with one band ──
{
  eq('one band: no BANDS stop', app.ismNavKeys({ on: true, bands: false, big: false, chips: false, rows: 0 }).map((k) => k.key), ['exit']);
  const cap = app.parseIsmCapability({ ism: true, ismBands: [{ id: '433', name: '433.92 MHz ISM', region: ' Europe, UK ', hz: 433_920_000 },
    { id: '868', name: '868 MHz SRD', hz: 868_600_000 }] })!;
  eq('region read and trimmed', cap.bands[0].region, 'Europe, UK');
  eq('no region from an older server: none invented', 'region' in cap.bands[1], false);
  const panelSrc = readFileSync(new URL('../src/components/IsmPanel.tsx', import.meta.url), 'utf8');
  eq('the box has no ◀ ▶ any more', /label="◀"|label="▶"/.test(panelSrc), false);
  eq('…and a BANDS key opening IsmBandSheet', /label="BANDS"/.test(panelSrc) && /<IsmBandSheet/.test(panelSrc), true);
  const sheetSrc = readFileSync(new URL('../src/components/IsmBandSheet.tsx', import.meta.url), 'utf8');
  eq('the list scrolls and shows the region', /<ScrollView/.test(sheetSrc) && /b\.region/.test(sheetSrc), true);
}
// ── The box by pad and keyboard: every key and chip is a stop, in the order drawn, on its visual row ──
{
  const k = app.ismNavKeys({ on: true, big: true, chips: true, rows: 3 });
  eq('the stops, in order', k.map((x) => x.key), ['bands', 'big', 'exit', ...app.ISM_KINDS.map((c) => `k:${c.id}`), 'u:speed', 'u:pressure', 'r:0', 'r:1', 'r:2']);
  eq('rows: header 0, chips 1, the list 2…', k.map((x) => x.row), [0, 0, 0, ...app.ISM_KINDS.map(() => 1), 1, 1, 2, 3, 4]);
  eq('after a refusal: CLOSE only (no arrows, no chips)', app.ismNavKeys({ on: false, big: false, chips: false, rows: 0 }).map((x) => x.key), ['exit']);
  eq('every chip drawn is a stop', app.ismNavKeys({ on: true, big: false, chips: true, rows: 0 }).filter((x) => x.row === 1).length, app.ISM_KINDS.length + 2);
  const panel = readFileSync(new URL('../src/components/IsmPanel.tsx', import.meta.url), 'utf8');
  eq('the panel walks ismNavKeys with useListNav', /ismNavKeys\(/.test(panel) && /useListNav\(/.test(panel), true);
  eq('the screen highlight can land on the box', panel.includes("screenNavRef('ismBox'"), true);
  for (const c of ['k:${k.id}', 'u:speed', 'u:pressure', 'bands', 'exit', 'big'])
    eq(`the ${c} key draws the highlight`, panel.includes(`hl(${c.startsWith('k:') ? '`' + c + '`' : "'" + c + "'"})`), true);
}

// ── No LISTEN needle in ISM (the web's wf.vfoHidden) ──
{
  const base = { bwHz: 2_400_000, tuneHz: 433_920_000, filterLow: -5000, filterHigh: 5000, width: 400, pxPerHz: 400 / 2.4e6,
                 hzToX: (hz: number) => ((hz - 432_720_000) / 2.4e6) * 400 };
  const n = needleGeometry(base);
  eq('the needle at the dial', n && Math.round(n.nX), 200);
  eq('hidden: no needle, no passband, no label', needleGeometry({ ...base, hidden: true }), null);
  const wv = readFileSync(new URL('../src/components/WaterfallView.tsx', import.meta.url), 'utf8');
  eq('WaterfallView takes its needle from needleGeometry with needleHidden', /needleGeometry\(\{ hidden: needleHidden/.test(wv), true);
  // ★ every renderer path reads `needle` — the needle canvas (iOS), the in-waterfall group (Android), the LISTEN label
  eq('no renderer places the needle from tuneHz itself', (wv.match(/hzToX\(tuneHz\)/g) ?? []).length, 0);
  // ★ v12-vfocentre: the LISTEN text is needleReadout (centred on the VFO above the label stack), still behind `needle &&`
  eq('the LISTEN label is behind `needle &&`', /needleReadout = needle && needleReadoutOn \?/.test(wv), true);   // ★ 103-2: gated by needleReadoutOn (every VibeServer radio)
  const scr = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
  eq('the receiver screen hides it while ISM is on', /needleHidden=\{ismOn\}/.test(scr), true);
  eq('one waterfall (phone, iPad and Mac share it)', (scr.match(/<WaterfallView\b/g) ?? []).length, 1);
}

// ── ★ V12 LoRa (docs/v12/LORA-MESH.md): the mesh / LoRaWAN rows, the public messages, the MAP's items — both readers ──
{
  const lr = {
    type: 'ism', band: '868', bandName: '868 MHz SRD', centre: 868_600_000, bursts: 10,
    lora: { chans: 13, plan: 16, dets: 42, frames: 31, badCrc: 1, texts: 2, mapped: 2, dropped: 0, found: 2, foundKnown: 3 },
    msgs: [{ ago: 14, net: 'meshcore', from: 'Alice', node: '', ch: 'Public', freq: 869_617_000, text: 'anyone on the mesh tonight?' },
           { ago: 40, net: 'meshtastic', from: '!55667788', node: '!55667788', ch: 'LongFast', freq: 869_521_000, text: 'Hello <b>Racecourse</b>' },
           { ago: 'x', text: 5 }],
    devices: [
      { key: 'm1', kind: 'meshtastic', make: 'Meshtastic', model: 'Heltec V3', name: 'Northampton Base (NBAS)',
        line: 'Meshtastic · Northampton Base (NBAS) · Heltec V3 · router · 52.2400, -0.8950 · 1 hop', node: '!1a2b3c4d', short: 'NBAS',
        long: 'Northampton Base', hw: 'Heltec V3', role: 'router', chan: 'LongFast', lat: 52.24, lon: -0.895, alt: 68, prec: 32, hops: 1,
        battPct: 87, sf: 11, bw: 250000, cr: 1, sync: '2B', freq: 869_527_000, snr: 9.8, seen: 20, count: 2,
        msgs: [{ ago: 12, from: 'Northampton Base', text: 'net check' }] },
      { key: 'm2', kind: 'meshcore', make: 'MeshCore', model: 'repeater', name: 'Moulton Rptr', line: 'MeshCore · Moulton Rptr · repeater · 52.2900, -0.8400 · heard first-hand',
        node: '5a5b5c5d', long: 'Moulton Rptr', role: 'repeater', lat: 52.29, lon: -0.84, hops: 0, sf: 8, bw: 62500, cr: 4, freq: 869_619_000, snr: 9.5, seen: 1200, count: 3 },
      { key: 'm3', kind: 'lorawan', make: 'LoRaWAN', model: 'Unconfirmed up', name: 'TTN 260B1234',
        line: 'LoRaWAN · TTN 260B1234 · Unconfirmed up · FCnt 4211 · port 2 · 12 bytes encrypted · ADR · SF9', node: '260B1234', net: 'The Things Network',
        fcnt: 4211, fport: 2, encLen: 12, sf: 9, bw: 125000, freq: 868_103_000, snr: 9.2, seen: 5, count: 1 },
      { key: 'm4', kind: 'meshtastic', name: '!99aabbcc', line: 'Meshtastic · !99aabbcc · heard first-hand · private channel', node: '!99aabbcc', priv: 1,
        lat: 0, lon: 0, freq: 869_526_000, snr: 9.7, seen: 30, count: 1 },
      { key: 'm5', kind: 'lora', name: 'LoRa SF9', line: 'LoRa · SF9 · 125 kHz · sync 0x12 · 20 bytes', sf: 9, freq: 868_300_000, snr: 3, seen: 40, count: 1 },
    ],
  };
  const w = web.ismSanitise(lr)!, a2 = app.ismSanitise(lr)!;
  eq('LoRa: both sanitisers agree', a2, w);
  eq('the lora block', w.lora, lr.lora);
  eq('messages: the broken one dropped, text kept as text', w.msgs!.map((m) => m.text), ['anyone on the mesh tonight?', 'Hello <b>Racecourse</b>']);
  eq('0,0 is not a position', w.devices.find((d) => d.key === 'm4')!.lat, undefined);
  eq('two on the map', w.devices.filter(web.ismOnMap).map((d) => d.key), ['m1', 'm2']);
  eq('app: the same two', a2.devices.filter(app.ismOnMap).map((d) => d.key), ['m1', 'm2']);
  eq('the status line, both', app.ismStatus(a2), web.ismStatus(w));
  eq('…which counts the LoRa frames and channels', /LoRa 31 frames · 13 of 16 channels/.test(web.ismStatus(w)), true);
  // ★ V12 2026-11-12: the channels found on air, and the one the CPU budget holds back, said honestly
  eq('…and the channels found on air', / \+ 2 found on air \(1 more found, waiting for CPU\)/.test(web.ismStatus(w)), true);
  const u = { mph: true, pressure: 'bar' as const };
  for (const d of w.devices) eq(`a LoRa line has no unit choice: ${d.key}`, web.ismLine(d, u), d.line);
  const rx = { lat: 52.2405, lon: -0.9025 };
  for (const d of w.devices) eq(`the detail, both: ${d.key}`, app.ismLoraDetail(a2.devices.find((x) => x.key === d.key)!, rx), web.ismLoraDetail(d, rx));
  const det = web.ismLoraDetail(w.devices[0], rx).join(' | ');
  eq('a node\'s detail: SF, hops, hardware, battery, range', /SF11 · 250 kHz · CR 4\/5 · SNR 9.8 dB · 1 hop/.test(det) && /Heltec V3 · router · channel LongFast · battery 87 %/.test(det)
     && /km [NESW]/.test(det) && /net check/.test(det), true);
  eq('LoRaWAN detail says encrypted, never bytes', web.ismLoraDetail(w.devices[2], rx).some((l) => /never its bytes/.test(l)), true);
  eq('LORAWAN chip shows unnamed LoRa too', app.ismRows(a2, 'lorawan').map((d) => d.key), ['m3', 'm5']);
  eq('MESHTASTIC chip', app.ismRows(a2, 'meshtastic').map((d) => d.key), ['m1', 'm4']);
  eq('MESSAGES chip: messages, not rows', app.ismRows(a2, 'msgs'), []);
  eq('the messages, app lines', app.ismMsgLines(a2).map((m) => m.text), ['MeshCore Public · Alice: anyone on the mesh tonight?', 'Meshtastic LongFast · !55667788: Hello <b>Racecourse</b>']);
  eq('the web\'s messages escape what came off the air', /Hello &lt;b&gt;Racecourse&lt;\/b&gt;/.test(web.ismListHtml(w, 'msgs', { mph: false, pressure: 'psi' })), true);
  eq('MESSAGES empty text, both', app.ismEmptyText('msgs'), web.ismEmptyText('msgs'));
  eq('the map status, both', app.ismMapStatus(a2, rx), web.ismMapStatus(w, rx));
  // ★★ beta96 the furthest is said by how it was heard: Moulton first-hand → "furthest direct:" (meshRoute.ts meshFarText)
  eq('…furthest named', /2 on the map · 2 repeaters · furthest direct: Moulton Rptr \d/.test(web.ismMapStatus(w, rx)), true);
  eq('the map icon, both', app.ismMapIcon(a2.devices[0]), web.ismMapIcon(w.devices[0]));
  eq('the map card escapes', /&lt;|<b>Northampton Base<\/b>/.test(app.ismMapCard(a2.devices[0], rx)), true);
  const items = app.ismMapItems(a2, rx);
  eq('the app\'s pins', items.map((i) => [i.key, i.lat, i.lon, i._lb]), [['m1', 52.24, -0.895, 'Northampton Base'], ['m2', 52.29, -0.84, 'Moulton Rptr']]);
  eq('the app\'s rows nearest first', app.ismMapRows(a2, rx).map((r) => r.key), ['m1', 'm2']);
  eq('the MAP key is a stop only when offered', app.ismNavKeys({ on: true, big: false, chips: false, rows: 0, map: true }).map((k) => k.key), ['bands', 'map', 'exit']);
  eq('…and not otherwise', app.ismNavKeys({ on: true, big: false, chips: false, rows: 0 }).map((k) => k.key), ['bands', 'exit']);
  eq('the chips, both', app.ISM_KINDS, web.ISM_KINDS);

  // ── ★★ V12 2026-11-01 THE ISM MAP: types, privacy, no messages, position links, the gallery's card ──
  const nodes = { type: 'ism', centre: 868.6e6, devices: [
    { key: 'n1', kind: 'meshcore', make: 'MeshCore', model: 'repeater', name: 'Benson', long: 'Benson', role: 'repeater', ntype: 'repeater',
      line: 'MeshCore · Benson · repeater · 51.6223, -1.1028 · 7 hops', lat: 51.6223, lon: -1.1028, hops: 7, freq: 869.618e6, snr: 6.5, seen: 30, age: 600, count: 4,
      msgs: [{ ago: 20, from: 'Benson', text: 'SECRET-ON-THE-MAP' }] },
    { key: 'n2', kind: 'meshcore', make: 'MeshCore', model: 'chat node', name: 'Alice', long: 'Alice', role: 'chat node', ntype: 'companion', approx: 1,
      line: 'MeshCore · Alice · chat node · 52.24, -0.89 approx. · 1 hop', lat: 52.24, lon: -0.89, hops: 1, freq: 869.618e6, snr: 3, seen: 40000, age: 50000, count: 2 },
    { key: 'n3', kind: 'meshtastic', make: 'Meshtastic', model: 'x', name: 'Room', long: 'Room', role: 'router', line: 'Meshtastic · Room · 52.1000, -1.0000', lat: 52.1, lon: -1, freq: 869.525e6, snr: 1, seen: 5, age: 5, count: 1 },
  ] };
  const wn = web.ismSanitise(nodes)!, an = app.ismSanitise(nodes)!;
  eq('approx and ntype survive the sanitiser, both', [wn.devices[1].approx, wn.devices[1].ntype, an.devices[1].approx, an.devices[0].ntype], [1, 'companion', 1, 'repeater']);
  eq('a bogus ntype is dropped', web.ismSanitise({ ...nodes, devices: [{ ...nodes.devices[0], ntype: '<x>' }] })!.devices[0].ntype, undefined);
  eq('node type from the role when an older server sends no ntype', [web.ismNodeType(wn.devices[2]), app.ismNodeType(an.devices[2])], ['repeater', 'repeater']);
  for (const d of wn.devices) eq(`the icon, both: ${d.key}`, app.ismMapIcon(an.devices.find((x) => x.key === d.key)!), web.ismMapIcon(d));
  eq('a repeater is a square with the mast; a companion a circle with a person and a dashed ring',
     /<rect[^>]*fill="#ff9f43"/.test(web.ismMapIcon(wn.devices[0]).html) && /<circle cx="11" cy="11" r="9.5" fill="#ff9f43"/.test(web.ismMapIcon(wn.devices[1]).html)
     && /stroke-dasharray/.test(web.ismMapIcon(wn.devices[1]).html) && !/stroke-dasharray/.test(web.ismMapIcon(wn.devices[0]).html), true);
  eq('MeshCore orange, Meshtastic green', /#67ea94/.test(web.ismMapIcon(wn.devices[2]).html), true);
  eq('fades with age: fresh 1, 11 h ~0.7, 24 h 0.35, past 24 h 0.25 (kept 7 days)', [web.ismAgeOpacity(30), Math.round(web.ismAgeOpacity(40000) * 100) / 100, web.ismAgeOpacity(86400), web.ismAgeOpacity(90000), app.ismAgeOpacity(90000)], [1, 0.7, 0.35, 0.25, 0.25]);
  eq('a person is labelled approximate', [web.ismMapLabel(wn.devices[1]), app.ismMapLabel(an.devices[1])], ['Alice (approximate)', 'Alice (approximate)']);
  eq('NO MESSAGE ON THE MAP — web card', web.ismMapCard(wn.devices[0], rx).includes('SECRET-ON-THE-MAP'), false);
  eq('NO MESSAGE ON THE MAP — app card', app.ismMapCard(an.devices[0], rx).includes('SECRET-ON-THE-MAP'), false);
  eq('…but the list\'s detail still has it', web.ismLoraDetail(wn.devices[0], rx).join('|').includes('SECRET-ON-THE-MAP'), true);
  eq('the card says approximate for a person', /approximate \(~1 km\)/.test(web.ismMapCard(wn.devices[1], rx)), true);
  eq('map status counts repeaters, both', [web.ismMapStatus(wn, rx), app.ismMapStatus(an, rx)].map((x) => /^3 on the map · 2 repeaters · furthest/.test(x)), [true, true]);
  // the position link
  eq('position split', web.ismPosSplit('MeshCore · Benson · repeater · 51.6223, -1.1028 · 7 hops'), { pre: 'MeshCore · Benson · repeater · ', pos: '51.6223, -1.1028', post: ' · 7 hops' });
  eq('…a person\'s takes "approx." with it', web.ismPosSplit('MeshCore · Alice · 52.24, -0.89 approx. · 1 hop')!.pos, '52.24, -0.89 approx.');
  eq('…the app the same', app.ismPosSplit('Meshtastic · Room · 52.1000, -1.0000'), web.ismPosSplit('Meshtastic · Room · 52.1000, -1.0000'));
  eq('…no false match on a temperature or a frequency', [web.ismPosSplit('Oregon · 10.5 °C · 869.618 MHz'), web.ismPosSplit('battery 87 %, 3.91 V')], [null, null]);
  const html = web.ismListHtml(wn, 'all', { mph: false, pressure: 'psi' });
  eq('the list draws the position as a link with an aria-label', /<a class="qrz ismPos" href="#" role="button" data-pos="n1" aria-label="Show Benson on the map"[^>]*>51\.6223, -1\.1028<\/a>/.test(html), true);
  eq('…three links, one per positioned node', (html.match(/class="qrz ismPos"/g) || []).length, 3);
  eq('pad stops: each positioned row gets a p:i stop after its row', app.ismNavKeys({ on: false, big: false, chips: false, rows: 3, pos: [0, 2] }).map((k) => k.key), ['exit', 'r:0', 'p:0', 'r:1', 'r:2', 'p:2']);
  // the gallery's card
  const D = 20393 * 86400;
  const card = 'LoRa nodes heard · 868 MHz SRD · 2025-11-01 (UTC)\nReceiver:     52.2405, -0.9027\n\n'
    + 'Each node, most recent first (last heard · first heard · times heard · heard by · network · type · name · id · position · hops · SNR dB · MHz):\n'
    + '12:01:02 · 09:00:01 · 14× · both · MeshCore · repeater · Benson · 01020304 · 51.622300, -1.102800 · 7 · 6.5 · 869.618\n'
    + '11:00:00 · 10:00:00 · 2× · live · Meshtastic · companion · Bob · !55667788 · 52.21871, -0.94420 · 2 · 2.5 · 869.525\n'
    + '10:00:00 · 10:00:00 · 1× · background · MeshCore · room server · Daventry Room · - · 52.257000, -1.161000 · - · 4.0 · 869.618\n'
    + 'garbage line\n10:00:00 · 10:00:00 · 1× · background · MeshCore · repeater · Far · - · 91.0, 0.0 · - · 4.0 · 869.618\n';
  const gw = web.ismNodesParse(card, D + 50000, D + 86000), ga = app.ismNodesParse(card, D + 50000, D + 86000);
  eq('the card parses, both the same', JSON.stringify(gw), JSON.stringify(ga));
  eq('…3 nodes (garbage and a bad latitude skipped), the receiver read', [gw.nodes.length, gw.rx], [3, { lat: 52.2405, lon: -0.9027 }]);
  eq('…first/last heard, times, origin', [gw.nodes[0].first - D, gw.nodes[0].last - D, gw.nodes[0].count, gw.nodes[0].origin], [9 * 3600 + 1, 12 * 3600 + 62, 14, 'both']);
  eq('…a companion written exactly is rounded anyway', [gw.nodes[1].lat, gw.nodes[1].lon, gw.nodes[1].approx], [52.22, -0.94, 1]);
  eq('…room server type', web.ismNodeType(gw.nodes[2]), 'room');
  eq('the gallery card: first / last heard, times, background-and-live', /heard in the background and live[\s\S]*first heard 09:00 · last heard 12:01 UTC · 14 times/.test(web.ismGalCard(gw.nodes[0], gw.rx)), true);
  eq('gallery status', web.ismGalStatus(gw.nodes, gw.rx), app.ismGalStatus(ga.nodes, ga.rx));
  eq('…words', /^3 nodes heard · 1 repeater · furthest via mesh: Benson 7\d km$/.test(web.ismGalStatus(gw.nodes, gw.rx)), true);   // ★★ beta96 Benson at 7 hops
  // ── the time filter ──
  eq('ranges, both', [app.ISM_RANGES.map((r) => r.id), app.ISM_LIVE_RANGES.map((r) => r.id)], [web.ISM_RANGES.map((r) => r.id), ['1h', '24h', '7d']]);
  eq('in range: 1 h keeps the fresh, 24 h the day', [web.ismInRange(wn.devices, '1h').map((d) => d.key), web.ismInRange(wn.devices, '24h').map((d) => d.key)], [['n1', 'n3'], ['n1', 'n2', 'n3']]);
  eq('defaults: 7 days live (beta98-2, the receiver\'s keep), ALL in the gallery; a live map takes 7 days, never 30', [web.ismRangeOf(null, true), app.ismRangeOf(null, true), web.ismRangeOf(null, false), web.ismRangeOf('7d', true), web.ismRangeOf('30d', true), app.ismRangeOf('30d', false)], ['7d', '7d', 'all', '7d', '7d', '30d']);
  const day2 = '11:00:00 · 08:00:00 · 3× · background · MeshCore · repeater · Benson · 01020304 · 51.622300, -1.102800 · 6 · 7.0 · 869.618\n';
  const c2 = web.ismNodesParse('Each node, most recent first (…):\n' + day2, D - 86400, D + 86000).nodes;
  const mg = web.ismGalMerge([gw.nodes, c2], D + 86000);
  const bm = mg.find((n) => n.name === 'Benson')!;
  eq('merging two days: one Benson, 17 times, first heard the day before, background + live', [mg.length, bm.count, bm.first - D, bm.origin], [3, 17, -86400 + 8 * 3600, 'both']);
  eq('…a stable key from network + id', bm.key, 'c:01020304');
  eq('…the app merges the same', JSON.stringify(app.ismGalMerge([ga.nodes, app.ismNodesParse('Each node, most recent first (…):\n' + day2, D - 86400, D + 86000).nodes], D + 86000)), JSON.stringify(mg));
  eq('the band of a card', [web.ismNodeCardBand('ismnodes-868-2026-11-01'), web.ismNodeCardBand('ismsum-868-2026-11-01')], ['868', '']);
  eq('the MAP key is drawn for ismnodes- items only', [web.ismIsNodeCard({ s: 'ismnodes-868-2025-11-01' }), web.ismIsNodeCard({ s: 'ismsum-868-x' }), web.ismIsNodeCard({})], [true, false, false]);
}

// ── ★ beta73 (Stuart's video, 2026-11-13): his own BANDS picks said "Another user has tuned to …" on a one-listener radio,
//    and every return from the background put ISM back on 867.197 (the native pump replayed a stale hello) ──
{
  const scr = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
  const moved = scr.slice(scr.indexOf('onDialMoved: (hz: number) => {'), scr.indexOf('onDialRefused: () => {'));
  eq('onDialMoved: no dial state (a one-listener radio sends none) says nothing', /if \(!d \|\| d\.mine/.test(moved), true);
  eq('…the banner is still there for somebody else on a shared dial', /Another user has tuned to/.test(moved), true);
  eq('a new connection forgets the last server\'s dial state in the REF too', /setDialState\(null\);\s*\n\s*dialStateRef\.current = null;/.test(scr), true);
  const lap = readFileSync(new URL('../src/components/LocalAudioPlayer.tsx', import.meta.url), 'utf8');
  const fx = lap.slice(lap.indexOf('THE PUMP\'S HELLO FOLLOWS THE SERVER\'S DIAL'));
  eq('LocalAudioPlayer keeps the pump\'s hello on the server\'s dial (noteLocalTune, never sendLocalTune)',
     /Vibe\?\.noteLocalTune\?\.\(tuneJson\(serverDial\.frequency/.test(fx) && !/sendLocalTune/.test(fx.slice(0, fx.indexOf('}, [serverDial'))), true);
  const swift = readFileSync(new URL('../ios/VibeSDR/VibePowerModule.swift', import.meta.url), 'utf8');
  const objc = readFileSync(new URL('../ios/VibeSDR/VibePowerModule.m', import.meta.url), 'utf8');
  const kmod = readFileSync(new URL('../android/app/src/main/java/com/vibesdr/app/VibeStreamModule.kt', import.meta.url), 'utf8');
  const ksvc = readFileSync(new URL('../android/app/src/main/java/com/vibesdr/app/VibeStreamService.kt', import.meta.url), 'utf8');
  eq('iOS: noteLocalTune stores the hello and sends nothing',
     /@objc func noteLocalTune\(_ json: String\) \{\s*\n\s*if !json\.isEmpty && laAssert \{ laTune = json \}/.test(swift) && /RCT_EXTERN_METHOD\(noteLocalTune:/.test(objc), true);
  eq('Android: noteLocalTune stores the hello and sends nothing',
     /@ReactMethod\s*\n\s*fun noteLocalTune\(json: String\)/.test(kmod) && /fun noteLocalTune\(json: String\) \{\s*\n\s*if \(json\.isNotEmpty\(\) && laWanted && laAssert\) lastLocalTune = json/.test(ksvc), true);
}

// ★★ THE BAND COLUMN (Stuart, 2026-11-14: "3sec ago | 868 | Meshcore Message") — one rule in the web and the app
{
  const bands = [{ id: '433', name: '433.92 MHz ISM', hz: 433.92e6 }, { id: '867', name: '867', hz: 867.2e6 },
                 { id: '868', name: '868 MHz SRD', hz: 868.6e6 }, { id: '915', name: '915', hz: 915e6 }];
  for (const [freq, want] of [[433.92e6, '433'], [869.618e6, '868'], [868.1e6, '868'], [867.1e6, '867'], [915.2e6, '915'], [315e6, '315'], [0, '']] as Array<[number, string]>) {
    eq(`band of ${freq / 1e6} MHz → "${want}" (app)`, app.ismBandLabel(freq, bands), want);
    eq(`band of ${freq / 1e6} MHz → "${want}" (web)`, web.ismBandLabel(freq, bands), want);
  }
  const w = web.ismSanitise({ type: 'ism', band: '868', centre: 868.6e6, devices: [{ key: 'k', kind: 'weather', make: 'X', model: 'Y', name: 'n', line: 'Garden 12.1 °C', freq: 433.92e6, level: -40, snr: 20, seen: 3, age: 3, count: 2 }], lora: { chans: 1 }, msgs: [{ ago: 3, from: 'Bob', text: 'hi', net: 'meshcore', freq: 869.618e6 }] });
  eq('the web row carries its band column', /class="ismBand">433</.test(web.ismListHtml(w!, 'all', app.ISM_UNITS_DEFAULT, '', null, bands)), true);
  eq('a message row carries its band column', /class="ismBand">868</.test(web.ismListHtml(w!, 'msgs', app.ISM_UNITS_DEFAULT, '', null, bands)), true);
}

// ── V12 LoRa-APRS, MeshCom, FANET rows (vibe_lora_ham.h / vibe_lora_track.h): both readers keep their fields alike ──
{
  const r = { type: 'ism', band: '868', centre: 868_800_000, devices: [
    { key: 'm1', kind: 'fanet', make: 'FANET', model: 'paraglider', name: 'Anna B', line: 'FANET · Anna B · paraglider · 2448 m', node: '11:1234',
      role: 'paraglider', lat: 46.68, lon: 7.86, alt: 2448, speed: 36, course: 225, climb: 1.8, online: 1, ntype: 'aircraft', freq: 868_200_000, snr: 3, seen: 2, count: 4 },
    { key: 'm2', kind: 'fanet', make: 'FANET', model: 'glider', name: '11:5555', line: 'FANET · 11:5555 · glider', node: '11:5555',
      role: 'glider', lat: 46.69, lon: 7.87, approx: 1, ntype: 'aircraft', freq: 868_200_000, snr: 3, seen: 2, count: 1 },
    { key: 'm3', kind: 'loraaprs', make: 'LoRa APRS', model: 'jogger', name: 'M0ABC-7', line: 'LoRa APRS · M0ABC-7 · jogger', node: 'M0ABC-7',
      lat: 52.24, lon: -0.87, sym: '/[', path: 'WIDE1-1', ntype: 'companion', freq: 433_775_000, snr: -0.4, seen: 9, count: 2 },
    { key: 'm4', kind: 'meshcom', make: 'MeshCom', model: '', name: 'OE1KBC-12', line: 'MeshCom · OE1KBC-12 → all: “Servus”', node: 'OE1KBC-12',
      freq: 433_175_000, snr: -0.1, seen: 30, count: 1 } ] };
  const wa = web.ismSanitise(r)!, aa = app.ismSanitise(r)!;
  eq('the new kinds: the two sanitisers agree', aa.devices, wa.devices);
  eq('FANET fields kept', [aa.devices[0].speed, aa.devices[0].climb, aa.devices[0].online, aa.devices[0].ntype], [36, 1.8, 1, 'aircraft']);
  eq('APRS symbol and path kept', [aa.devices[2].sym, aa.devices[2].path], ['/[', 'WIDE1-1']);
  eq('network names', ['loraaprs', 'meshcom', 'fanet'].map(app.ismNetName), ['LoRa APRS', 'MeshCom', 'FANET']);
  eq('filter tabs offer them', ['loraaprs', 'meshcom', 'fanet'].every((k) => app.ISM_KINDS.some((x) => x.id === k) && web.ISM_KINDS.some((x) => x.id === k)), true);
  eq('a FANET flyer on the map is an aircraft', [web.ismNodeType(wa.devices[0]), app.ismNodeType(aa.devices[0])], ['aircraft', 'aircraft']);
  eq('its detail: speed, climb', web.ismLoraDetail(wa.devices[0]).some((l) => l.includes('36 km/h') && l.includes('+1.8 m/s')), true);
  eq('a pilot without public tracking is said to be approximate', web.ismLoraDetail(wa.devices[1]).some((l) => l.includes('has not chosen public tracking')), true);
  eq('LoRa APRS detail says the path', app.ismLoraDetail(aa.devices[2]).some((l) => l.includes('via WIDE1-1')), true);
  eq('details agree', aa.devices.map((d) => app.ismLoraDetail(d)), wa.devices.map((d) => web.ismLoraDetail(d)));
}

// ★★ beta94 unidentified bursts, steady carriers and the ISM AUTO chip — one rule, two readers
{
  const r = { ...report, bursts: 65, unknown: 60, steadyN: 5, gain: 29.7, gainAuto: 1, peak: -8.14, clipPct: 0,
    unk: [{ id: 7, ago: 2.1, hz: 868_271_500, mod: 'OOK', code: 'PWM', rate: 999, unit: 250, n: 64, ms: 63.3, lvl: -10.4, snr: 24.6 },
          { id: 6, ago: 9, hz: 868_300_000, mod: 'FSK', code: 'NRZ/Manchester', rate: 4808, unit: 208, n: 36, ms: 33.7, lvl: -22, snr: 9, dev: 30286, clipped: 1 },
          { id: 5, hz: 1, mod: 'nonsense' }, { mod: 'OOK' }, 'x'],
    steady: [{ hz: 868_100_000, lvl: -31.2, lo: 868_095_000, hi: 868_112_000, age: 1, for: 42 }, { hz: 868_270_000, lvl: -40, lo: 868_270_000, hi: 868_270_000, age: 3, for: 9 }, { lvl: 1 }] };
  const w = web.ismSanitise(r)!, a = app.ismSanitise(r)!;
  eq('unidentified: the sanitisers agree', a.unk, w.unk);
  eq('unidentified: junk dropped', a.unk!.map((u) => u.id), [7, 6]);
  eq('steady: the sanitisers agree', a.steady, w.steady);
  eq('steady: junk dropped', a.steady!.length, 2);
  eq('a burst described', web.ismUnkLine(w.unk![0]), 'OOK · PWM · 999 bit/s · 64 pulses · 63 ms · 868.271 MHz · -10 dBFS');
  eq('an FSK burst described', web.ismUnkLine(w.unk![1]), 'FSK ±30 kHz · NRZ/Manchester · 4.8 kBd · 36 high tones · 34 ms · 868.300 MHz · -22 dBFS (clipped)');
  eq('burst lines agree', a.unk!.map(app.ismUnkLine), w.unk!.map(web.ismUnkLine));
  eq('a drifting carrier', web.ismSteadyLine(w.steady![0]), '868.100 MHz · steady carrier · -31 dBFS · drifting 868.095–868.112 MHz · probably local interference, not a device');
  eq('carrier lines agree', a.steady!.map(app.ismSteadyLine), w.steady!.map(web.ismSteadyLine));
  eq('status says carriers apart', web.ismStatus(w).includes('65 bursts (60 unidentified, 5 carriers)'), true);
  eq('status agrees', app.ismStatus(a), web.ismStatus(w));
  eq('the UNIDENTIFIED chip', [app.ISM_KINDS.at(-1), web.ISM_KINDS.at(-1)], [{ id: 'unk', label: 'UNIDENTIFIED' }, { id: 'unk', label: 'UNIDENTIFIED' }]);
  eq('UNIDENTIFIED lists no devices', app.ismRows(a, 'unk'), []);
  const rows = app.ismUnkRows(a);
  eq('app rows: carriers first, then bursts', rows.map((x) => x.key), ['c868095000', 'c868270000', 'u7', 'u6']);
  eq('app rows carry no sample download', rows.some((x) => 'clip' in x || 'kb' in x), false);
  eq('web list: no IQ link for anybody (removed before beta94 shipped)', (web.ismListHtml(w, 'unk', { mph: false, pressure: 'psi' }, '', null, []).match(/ismIq|ism-clip|data-clip/g) || []).length, 0);
  eq('empty words agree', app.ismEmptyText('unk'), web.ismEmptyText('unk'));
  eq('aged: the bursts and carriers age too', [web.ismAged(w, 5).unk![0].ago, app.ismAged(a, 5).steady![0].age], [7.1, 6]);
  // the chip
  eq('ISM AUTO chip', web.ismGainChip(w), 'ISM AUTO 29.7 dB · pk -8.1 dBFS');
  eq('chip agrees', app.ismGainChip(a), web.ismGainChip(w));
  eq('near full scale', web.ismGainChip(web.ismSanitise({ ...r, clipPct: 3 })), 'ISM AUTO 29.7 dB · 3.0% NEAR FULL SCALE');
  eq('a hand-set gain', app.ismGainChip(app.ismSanitise({ ...r, gainAuto: 0 })), 'ISM GAIN 29.7 dB (manual) · pk -8.1 dBFS');
  eq('no gain on the report (no gain list for ISM to walk) = nothing claimed', [web.ismGainChip(web.ismSanitise({ ...r, gain: undefined })), app.ismGainChip(null)], ['', '']);
}

// ★★ beta96 a LoRa message keeps its frame's SNR + SF (vibe_lora_track.h snrJson); both sanitisers alike; the rows' chips
{ const rep = { type: 'ism', devices: [], lora: { on: 1 }, msgs: [{ ago: 3, net: 'meshtastic', from: 'Bob', text: 'hi', freq: 869525000, snr: -12.5, sf: 11 },
                                                 { ago: 9, net: 'meshcore', from: 'Al', text: 'yo', snr: 4 }] };
  const aa = app.ismSanitise(rep)!, ww = web.ismSanitise(rep)!;
  eq('message SNR + SF: app = web', aa.msgs, ww.msgs);
  eq('message SNR + SF read; an SNR without its SF is dropped (no scale)', aa.msgs!.map((m) => [m.snr, m.sf]), [[-12.5, 11], [undefined, undefined]]);
  eq('the app\'s message lines carry them', app.ismMsgLines(aa).map((m) => [m.snr, m.sf]), [[-12.5, 11], [undefined, undefined]]);
  const h = web.ismMsgsHtml(ww);
  eq('the web\'s message rows: a chip for the measured one only', [(h.match(/class="snrChip /g) || []).length, h.includes('>\u221213 dB</span>') || h.includes('>\u221212 dB</span>')], [1, true]);
}

console.log(`ism app: ${passes} passed, ${fails} failed`);
if (fails) process.exit(1);
