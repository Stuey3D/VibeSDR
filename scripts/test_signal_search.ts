/**
 * KNOWN-SIGNAL SEARCH WITH PARAMETERS (src/utils/signalSearch.ts) — Mac Ha 12-05: "Is it possible to search them, say all
 * WEFAX, then just click in the list to tune? I tried to add bookmarks, but they show as duplicates"; Stuart: "can we
 * also add some parameters to the search please". Proves:
 *   • "WEFAX" lists every WEFAX station the table and EiBi hold (on air or not, the row says which), sorted by frequency;
 *   • a row's `sig` is the label's own (dial, mode, decoder, preset) — the tap path is the label's;
 *   • the parser: "wefax 4-9 MHz", "rtty dwd", "mode:navtex", "8.4M", "40m", "on air", the card's units;
 *   • chips merge with typed words; counts per chip; the radio's reach always applies; the cap says "N of M";
 *   • a bookmark on a known signal is ONE row (★, its name) and ONE spectrum label (knownSignalList), and the old list
 *     drops its copy; plain text keeps the old list's broadcasts/bookmarks out of this section.
 * Run: node --no-warnings scripts/test_signal_search.ts
 */
import { buildSignalIndex, parseSignalQuery, signalFilter, searchSignals, isPlainFilter, bandChipsFor, oldRowShownHere,
         signalCountLine, onAirText, fmtSigHz, SEARCH_BANDS, type SigEntry } from '../src/utils/signalSearch.ts';
import { KNOWN_SIGNALS, knownSignalList, bookmarkSignals, eibiKnownSignals, knownTapPlan } from '../src/utils/knownSignals.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };

const now = 10 * 60;   // 10:00 UTC
const stations = [
  { name: 'NMF Boston Meteo Fax', frequency: 6340500, comment: '0900-1100 · -TY', source: 'eibi', itu: 'USA' },
  { name: 'NMC Point Reyes Meteo Fax', frequency: 8682000, comment: '1400-1500', source: 'eibi', itu: 'USA' },
  { name: 'JMH Kyodo Meteo Fax', frequency: 7795000, comment: '0000-2400', source: 'eibi', itu: 'J' },
  { name: 'GYA Northwood Meteo Fax', frequency: 2618500, comment: '0000-2400', source: 'eibi', itu: 'G' },   // on a curated one
  { name: 'Shannon HFDL (ID7)', frequency: 8942000, comment: '0000-2400 · -HF', source: 'eibi' },
  { name: 'BBC World Service', frequency: 9410000, comment: '0900-1100 · E', source: 'eibi', itu: 'G' },
  { name: 'BBC World Service', frequency: 9410000, comment: '1700-1800 · E', source: 'eibi', itu: 'G' },
  { name: 'Radio Romania Int', frequency: 7325000, comment: '2000-2100 · E', source: 'eibi', itu: 'ROU' },
];
const personal = [{ name: 'Northwood fax 8 MHz', frequency: 8038100, mode: 'usb' }, { name: 'My net', frequency: 3615000, mode: 'lsb' }];
const idx = buildSignalIndex({ stations, personal, server: [], nowMin: now });
const run = (q: string, chips = {}, reach: [number, number][] | null = null, limit?: number) =>
  searchSignals(idx, signalFilter(parseSignalQuery(q), chips), reach, limit);

console.log('WEFAX — every station, one row a signal');
const wf = run('WEFAX');
const names = wf.rows.map((r) => r.name);
ok(wf.rows.every((r) => r.kind === 'wefax'), `"WEFAX" lists only WEFAX (${wf.rows.length})`);
ok(['WEFAX · DWD', 'WEFAX · Boston', 'WEFAX · Kyodo', 'WEFAX · Point Reyes'].every((n) => names.includes(n)),
   'DWD (table), Boston, Kyodo, Point Reyes (EiBi) are all listed');
ok(wf.rows.filter((r) => Math.abs(r.hz - 2618500) < 1000).length === 1, 'Northwood 2618.5 is ONE row (EiBi joins the curated one)');
const nw26 = wf.rows.find((r) => r.hz === 2618500)!;
ok(nw26.onAir === true && /GYA Northwood/.test(nw26.detail ?? ''), 'and carries EiBi\'s schedule + full station name');
ok(wf.rows.every((r, i) => i === 0 || wf.rows[i - 1].hz <= r.hz), 'sorted by frequency');
const pr = wf.rows.find((r) => r.name === 'WEFAX · Point Reyes')!;
ok(pr.onAir === false && onAirText(pr) === 'off air · 1400-1500', 'off air at 10:00, with its times');
ok(run('wefax on air').rows.every((r) => r.onAir !== false) && !run('wefax on air').rows.some((r) => r.name === 'WEFAX · Point Reyes'),
   '"on air" hides what EiBi says is off; keeps the table (schedule unknown)');

console.log('the tap is the label\'s');
const dwd = run('rtty dwd');
ok(dwd.rows.length === 6 && dwd.rows.every((r) => r.kind === 'rtty' && r.sig.preset?.rtty), `"rtty dwd": DWD's six RTTY, each with its preset (${dwd.rows.length})`);
const k4583 = dwd.rows.find((r) => r.hz === 4583000)!;
const plan = knownTapPlan(k4583.sig, { rtty: true });
ok(plan.hz === 4582000 && plan.mode === 'usb' && plan.dec === 'rtty', 'a row taps to 4582 USB and opens RTTY — knownTapPlan, the label\'s path');
ok(k4583.sig === KNOWN_SIGNALS.find((s) => s.hz === 4583000), 'the row\'s sig IS the curated label (no copy, no re-implementation)');

console.log('the parser');
const p1 = parseSignalQuery('wefax 4-9 MHz');
ok(p1.kinds.join() === 'wefax' && p1.lo === 4e6 && p1.hi === 9e6 && !p1.text, '"wefax 4-9 MHz" → type WEFAX, 4–9 MHz');
ok(run('wefax 4-9 MHz').rows.every((r) => r.hz >= 4e6 && r.hz <= 9e6) && run('wefax 4-9 MHz').rows.length >= 4, '…and lists only those');
const p2 = parseSignalQuery('mode:navtex');
ok(p2.kinds.join() === 'navtex' && !p2.text && run('mode:navtex').rows.every((r) => r.kind === 'navtex'), '"mode:navtex"');
const p3 = parseSignalQuery('8.4M');
ok(p3.hz === 8.4e6 && p3.win === 50000, '"8.4M" → 8.4 MHz ± 50 kHz (half its last digit)');
ok(run('8.4M').rows.every((r) => Math.abs(r.hz - 8.4e6) <= 50000 || Math.abs(r.sig.dialHz - 8.4e6) <= 50000), '…lists what is there');
const p4 = parseSignalQuery('40m');
ok(p4.lo === 7e6 && p4.hi === 7.3e6, '"40m" → the 40 m band');
ok(parseSignalQuery('ft8 20 m').lo === 14e6 && parseSignalQuery('ft8 20 m').text === 'ft8', '"ft8 20 m" → FT8 as text, 20 m');
ok(run('ft8 20m').rows.length === 1 && run('ft8 20m').rows[0].hz === 14074000, '…14.074 only');
ok(parseSignalQuery('4610').hz === 4610000 && parseSignalQuery('4610', 'mhz').hz === 4610000, '"4610" is kHz, even on a MHz card');
ok(parseSignalQuery('144', 'mhz').hz === 144e6 && parseSignalQuery('8040', 'khz').hz === 8040000, 'the card\'s units: 144 on MHz, 8040 on kHz');
ok(parseSignalQuery('14.074 MHz').hz === 14074000 && parseSignalQuery('4000 to 9000 kHz').lo === 4e6, '"14.074 MHz", "4000 to 9000 kHz"');
ok(run('4610').rows.some((r) => r.name === 'WEFAX · Northwood'), '"4610" finds Northwood (dial 4608.1 within the window)');
ok(parseSignalQuery('volmet').kinds.length === 0 && run('volmet').rows.every((r) => /VOLMET/.test(r.name)), '"volmet" is text: VOLMET only, not HFGCS');
ok(run('voice').rows.some((r) => /HFGCS/.test(r.name)) && run('voice').rows.some((r) => /VOLMET/.test(r.name)), '"voice" is the type: HFGCS, NAT, VOLMET');
ok(parseSignalQuery('Radio Caroline').text === 'radio caroline' && isPlainFilter(signalFilter(parseSignalQuery('radio caroline'))), 'unknown words are text — plain');
ok(run('usa').rows.some((r) => r.name === 'WEFAX · Boston'), 'ITU matches ("usa")');

console.log('chips, counts, reach, cap');
const c1 = run('', { kind: 'hfdl' });
ok(c1.rows.length === 1 && c1.rows[0].hz === 8942000 && c1.rows[0].sig.dialHz === 8942000, 'HFDL chip with an empty box lists Shannon HFDL, dial = listed');
ok(c1.counts.wefax > 0 && c1.counts.broadcast === 2, 'counts are per chip with every other parameter set (BBC 9410 is one row)');
const both = run('rtty', { kind: 'wefax' });
ok(both.rows.some((r) => r.kind === 'rtty') && both.rows.some((r) => r.kind === 'wefax'), 'a typed type and a chip add up');
ok(run('', { kind: 'wefax', band: '8-11' }).rows.every((r) => r.hz >= 8e6 && r.hz <= 11e6), 'band chip 8–11');
ok(run('wefax 4-9 MHz', { band: 'lfmf' }).rows.every((r) => r.hz >= 4e6), 'a typed range wins over a band chip');
const reach: [number, number][] = [[2.5e6, 10.5e6]];
ok(run('wefax', {}, reach).rows.every((r) => r.sig.dialHz >= 2.5e6 && r.sig.dialHz <= 10.5e6) && !run('wefax', {}, reach).rows.some((r) => r.hz === 13882500),
   'never what the radio cannot tune (locked 2.5–10.5 MHz: no 13882.5)');
ok(bandChipsFor(reach).map((b) => b.id).join() === 'lfmf,3-5,5-8,8-11' && bandChipsFor(null).length === SEARCH_BANDS.length, 'band chips: only those the radio reaches');
const capped = run('', { kind: 'digi' }, null, 5);
ok(capped.rows.length === 5 && capped.total > 5 && /^5 of \d+/.test(signalCountLine(capped)), `the cap says "N of M" (${signalCountLine(capped)})`);
ok(run('').rows.length === 0, 'nothing typed and nothing set: no list');
const bc = run('bbc', { onAir: true });
ok(bc.rows.length === 1 && bc.rows[0].kind === 'broadcast' && bc.rows[0].onAir === true && bc.rows[0].sched === '0900-1100, 1700-1800',
   'a broadcast is one row with its times joined; on air at 10:00');
ok(run('', { kind: 'broadcast', onAir: true }).rows.every((r) => r.name !== 'Radio Romania Int'), 'on air hides Romania (20:00)');
ok(fmtSigHz(2618500) === '2618.5 kHz' && fmtSigHz(4610000) === '4610 kHz' && fmtSigHz(144174000) === '144.174 MHz', 'frequency text');

console.log('duplicates (Mac Ha): a bookmark on a known signal');
const star = run('northwood').rows.filter((r) => Math.abs(r.sig.dialHz - 8038100) < 1500);
ok(star.length === 1 && star[0].star && star[0].name === 'Northwood fax 8 MHz' && star[0].sig.dec === 'wefax' && star[0].sig.dialHz === 8038100,
   'ONE row ★ with the bookmark\'s name; the decoder and dial kept');
ok(run('', { kind: 'bookmark' }).rows.some((r) => r.star && r.kind === 'wefax') && run('', { kind: 'bookmark' }).rows.some((r) => r.name === 'My net'),
   '★ Bookmarks chip: the starred known signal and the plain bookmark');
ok(oldRowShownHere(idx, { frequency: 8038100 }, true) && !oldRowShownHere(idx, { frequency: 3615000 }, true), 'the old list drops the merged bookmark only');
ok(oldRowShownHere(idx, stations[0], false) && !oldRowShownHere(idx, stations[5], false), '…and EiBi utility rows (shown here), never a broadcast');
const plain = run('net');
ok(plain.plain && !plain.rows.some((r) => r.name === 'My net'), 'plain text: the plain bookmark stays in the old list, not here');
// the spectrum: ONE label
const bms = bookmarkSignals(personal, [], false);
const list = knownSignalList(eibiKnownSignals(stations, now), bms);
const near = list.filter((s) => Math.abs(s.hz - 8040000) <= 2000);
ok(near.length === 1 && near[0].label.startsWith('Northwood fax') && near[0].bm?.name === near[0].label,
   `spectrum: one label at 8040 (${near.map((s) => s.label).join(' | ')})`);
ok(near[0].dec === 'wefax' && near[0].dialHz === 8038100 && near[0].preset?.wefaxLpm === 120, 'it keeps WEFAX, the dial and the preset');
ok(list.some((s) => s.label === 'My net' && s.src === 'personal'), 'a bookmark on nothing known is its own label');
const twoBm = knownSignalList([], bookmarkSignals([{ name: 'A', frequency: 4610000 }], [{ name: 'B', frequency: 4608100, manual: true, source: 'server' }], false));
ok(twoBm.filter((s) => Math.abs(s.hz - 4610000) < 3000).length === 1 && twoBm.find((s) => Math.abs(s.hz - 4610000) < 3000)!.label === 'A',
   'two bookmarks on one signal: one label, the personal one\'s name');
const dscBm = knownSignalList([], bookmarkSignals([{ name: 'DSC 8414.5', frequency: 8412800 }], [], false));
const dscHit = dscBm.filter((s) => s.bm);
ok(dscHit.length === 1 && dscHit[0].hz === 8414500, 'DSC channels 0.5 kHz apart: the NEAREST known signal takes the bookmark');

const sample: SigEntry | undefined = run('wefax').rows[0];
ok(!!sample && typeof sample.hay === 'string', 'entries carry their search text');

console.log(`\n${pass} passed, ${fail} failed`);
if (fail) process.exit(1);
