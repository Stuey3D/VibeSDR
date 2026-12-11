// test-amateur-spots.mjs — ★★ 12-10 the gallery's AMATEUR SPOTS tab, its rules (src/utils/amateurSpots.ts): the live
// readout's lines, the history's rows → hours (spots summed, countries a floor — never added across bands), the search by
// band and mode, the day words; and the web wiring (its own chunk, nosum=1 on every list, the live poll's gate).
import { build } from 'esbuild';
import fs from 'node:fs';

const src = new URL('../src/utils/amateurSpots.ts', import.meta.url);
const out = await build({ entryPoints: [src.pathname], bundle: true, write: false, format: 'esm', platform: 'neutral', logLevel: 'silent' });
const M = await import('data:text/javascript;base64,' + Buffer.from(out.outputFiles[0].text).toString('base64'));
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); };

console.log('── decoding now ──');
{
  const l = M.liveLines({ on: true, windowMin: 10, total: 4.5, spots: 45, countries: 4,
    modes: { FT8: { perMin: 3, spots: 30, countries: 2 }, RTTY: { perMin: 0.5, spots: 5, countries: 1 }, FT4: { perMin: 1, spots: 10, countries: 1 }, JS8: { perMin: 0, spots: 0, countries: 0 }, '<x>': { spots: 9 } } });
  ok(l.on && l.total === '4.5/min' && l.countries === 4 && l.windowMin === 10, 'the total a minute and the countries in all');
  ok(l.modes.map((m) => m.mode).join(',') === 'FT8,FT4,RTTY', 'every spotting mode with spots, busiest first (RTTY included); none / junk left out');
  ok(l.modes[2].rate === '<1/min' && l.modes[0].rate === '3.0/min', 'under one a minute is "<1/min"');
  ok(M.perMinText(1234) === '1,234/min' && M.perMinText(0) === '0/min', 'big rates grouped; zero says so');
  ok(M.liveLines(null) === null && M.liveLines({ on: true }) === null, 'no answer / an older server: nothing to say');
  ok(M.liveLines({ on: false, total: 0 }).on === false, 'off is said, not hidden');
  ok(M.LIVE_EVERY_MS === 10000, 'the refresh floor is 10 s');
}

console.log('── the hourly history ──');
const H = 3600, now = 1_800_000_000, h0 = now - (now % H) - H;
const ans = { rows: [
  { h: h0, b: '20m', m: 'FT8+FT4', s: 150, c: 20, n: 2, p: true, f: 'a.txt' },
  { h: h0, b: '40m', m: 'FT8', s: 30, c: 5, f: 'b.txt' },
  { h: h0, b: '20m', m: 'CW', s: 40, c: 9, f: 'c.txt' },
  { h: h0, b: '20m', m: 'RTTY', s: 6, c: 3, f: 'd.txt' },
  { h: h0 - H, b: '40m', m: 'FT8', s: 7, c: 1, f: 'e.txt' },
  { h: h0 - 30 * H, b: '160m', m: 'FT8+WSPR', s: 9, c: 2, f: 'f.txt' },
  { h: 'x', b: '20m', m: 'FT8', s: 1, c: 1 }, { h: h0, b: '20m', m: '<script>', s: 1, c: 1 },
] };
const rows = M.histRows(ans);
ok(rows.length === 6, 'junk rows dropped (a bad hour, a bad mode name)');
const hours = M.byHour(rows);
ok(hours.length === 3 && hours[0].h === h0 && hours[2].h === h0 - 30 * H, 'one entry an hour, newest first');
ok(hours[0].spots === 226, 'an hour\'s spots: every band and mode summed');
ok(hours[0].countriesFloor === 20, 'an hour\'s countries: the most on one band, a FLOOR — never the sum (36) that counts a country twice');
ok(hours[0].partial === true, 'a part hour is said');
ok(hours[0].rows.map((r) => `${r.b} ${r.m}`).join(',') === '40m FT8,20m FT8+FT4+CW+RTTY', 'inside an hour: ONE row a band (12-11), band low → high');
{ const b20 = hours[0].rows[1];
  ok(b20.s === 196 && b20.c === 20 && b20.n === 4 && b20.p === true && b20.f === 'a.txt',
     'a band\'s cards merged: spots added, countries the most one card heard, cards counted, the busiest card opens'); }
{ const long = M.histRows({ rows: [{ h: h0, b: '40m', m: 'FT8+FT4+WSPR+CW+JS8+RTTY+FT2+JTTY', s: 8441, c: 51, f: 'g.txt' }] });
  ok(long.length === 1, 'a busy band\'s long mode list is KEPT (12-11: 40 m vanished at > 12 characters)'); }
ok(M.modeTotals(rows)[0][0] === 'FT8+FT4' && M.modeTotals(rows).length === 5, 'the range\'s totals by mode label');

console.log('── the band ledger (12-11) ──');
{
  const ans2 = { rows: [
    { h: h0, b: '40m', m: 'FT8+FT4', s: 8441, c: 51, ms: { FT8: 6000, FT4: 2441 }, fs: [{ f: 'a.txt', k: 'ft8', s: 8441 }], f: 'a.txt' },
    { h: h0, b: '20m', m: 'FT8', s: 900, c: 30, ms: { FT8: 900 }, f: 'b.txt' },
    { h: h0 - H, b: '40m', m: 'FT8', s: 9000, c: 40, ms: { FT8: 9000 }, f: 'c.txt' },
    { h: h0 - H, b: '20m', m: 'FT8', s: 900, c: 20, f: 'd.txt' },
    { h: h0 - 30 * H, b: '160m', m: 'FT8', s: 9, c: 2, f: 'e.txt' },
  ], hours: [
    { h: h0, bands: ['160m', '80m', '40m', '20m', '10m'] },
    { h: h0 - H, bands: ['160m', '80m', '40m', '20m', '10m'] },
    { h: h0 - 2 * H, bands: ['160m', '80m', '40m', '20m', '10m'] },   // a silent hour: no rows at all
    { h: 'x', bands: ['20m'] }, { h: h0 - 3 * H, bands: ['<b>', '20m'] },
  ] };
  const led = M.hourBands(ans2);
  ok(led.size === 4 && led.get(h0 - 3 * H).join() === '20m', 'the server\'s band lists read; junk hours / names dropped');
  ok(M.hourBands({ rows: [] }).size === 0 && M.hourBands(null).size === 0, 'an older server: no lists');
  const hrs = M.byHour(M.histRows(ans2), led);
  ok(hrs.length === 5 && hrs[2].h === h0 - 2 * H && hrs[2].rows.length === 0 && hrs[2].bands.length === 5,
     '★ a SILENT saved hour is still an hour (Stuart: "even overnight … you just see 10m 0 spots 0 countries")');
  ok(hrs[4].h === h0 - 30 * H && hrs[4].bands === undefined, 'an hour from before the ledger has no list');
  const t0 = M.hourTable(hrs[0], hrs[1], []);
  ok(t0.map((l) => l.b).join() === '160m,80m,40m,20m,10m', '★ the table is the SERVER\'s list, in its order — 2200m … 10m, every band, zeros included');
  ok(t0[0].zero && t0[0].s === 0 && t0[0].c === 0 && t0[0].row === null && t0[4].zero, '★ a band with nothing: 0 spots 0 ctry, nothing to open');
  ok(t0[2].trend === '▼' && t0[2].before === 9000 && t0[3].trend === '=' && t0[0].trend === '=', '▲ ▼ against the same band the hour before (40 m fell; 20 m the same; 0 → 0 says nothing)');
  ok(M.hourTable(hrs[1], hrs[2], [])[2].trend === '▲', 'a band against a SILENT hour before: ▲ (from 0)');
  ok(M.hourTable(hrs[0], null, []).every((l) => l.trend === '' && l.before === null), 'no hour before in view: no arrows');
  ok(M.hourTable(hrs[2], hrs[3], []).every((l) => l.zero) && M.hourTable(hrs[2], hrs[3], []).length === 5, 'the silent hour: every band 0');
  ok(M.hourTable(hrs[4], null, ['160m', '40m']).map((l) => l.b).join() === '160m,40m', 'an hour before the ledger: the fallback list (the bands in view)');
  ok(M.hourTable(hrs[0], null, [], M.findWords('20m')).map((l) => l.b).join() === '20m'
     && M.hourTable(hrs[0], null, [], M.findWords('ft4')).map((l) => l.b).join() === '40m', 'the search narrows the table (a band, a mode)');
  ok(M.hourTable({ h: h0, rows: [{ h: h0, b: '6m', m: 'FT8', s: 3, c: 1 }], bands: ['20m'], spots: 3, countriesFloor: 1, partial: false }, null, []).map((l) => l.b).join() === '20m,6m',
     'a band with spots is never hidden, even if the list lacks it');
  ok(JSON.stringify(M.rowModeCounts(hrs[0].rows.find((r) => r.b === '40m'))) === '[["FT8",6000],["FT4",2441]]', '★ per-mode counts straight from the server\'s "ms" — no card read');
  ok(M.rowModeCounts({ h: 1, b: '20m', m: 'FT8', s: 1, c: 1 }) === null && M.rowModeCounts({ h: 1, b: '20m', m: 'FT8', s: 1, c: 1, ms: { '<x>': 4 } }) === null,
     'no "ms" (an older server / a card the ledger never named): null → the page reads the cards');
  ok(M.histRows({ rows: [{ h: h0, b: '20m', m: '', s: 2, c: 1 }] }).length === 1, 'a row with no mode label is kept');
  ok(M.trendOf(5, null) === '' && M.trendOf(5, 3) === '▲' && M.trendOf(1, 3) === '▼' && M.trendOf(2, 2) === '=', 'trendOf');
  ok(JSON.stringify(M.modeCountsOf('Spots heard:       6597 (FT8 4922, FT4 1329, WSPR 151, CW 132, JS8 56, PSK31 7) from 631 stations'))
     === '[["FT8",4922],["FT4",1329],["WSPR",151],["CW",132],["JS8",56],["PSK31",7]]' && M.modeCountsOf('Spots heard: 12 from 3 stations').length === 0,
     'modeCountsOf: a card\'s per-mode line (a CW card has none)');
  ok(JSON.stringify(M.sumModeCounts([[['FT8', 3], ['CW', 9]], [['FT8', 7]]])) === '[["FT8",10],["CW",9]]', 'sumModeCounts: added, busiest first');
  const lv = M.liveLines({ on: true, windowMin: 10, total: 4.5, spots: 45, countries: 4, modes: { FT8: { perMin: 4.5, spots: 45, countries: 4 } },
    bands: [{ b: '160m', perMin: 0, spots: 0, countries: 0 }, { b: '20m', perMin: 4.5, spots: 45, countries: 4 }, { b: '10m', spots: 0, countries: 3 }, { b: '<i>', spots: 9 }] });
  ok(lv.bands.map((b) => `${b.band}:${b.spots}:${b.countries}`).join() === '160m:0:0,20m:45:4,10m:0:0', '★ LIVE: the server\'s band table, its order, zeros kept (junk dropped)');
  ok(M.liveLines({ on: true, total: 1, modes: {} }).bands.length === 0, 'LIVE from an older server: no band table');
}

console.log('── the search ──');
const f = (q) => rows.filter((r) => M.rowMatches(r, M.findWords(q))).length;
ok(f('') === 6, 'no words: everything');
ok(f('20m') === 3 && f('20 m') === 3 && f('20') === 3, '"20m", "20 m" and "20" all mean the band');
ok(f('ft4') === 1 && f('ft8') === 4 && f('wspr') === 1, 'a mode word matches inside a label ("FT8+FT4")');
ok(f('cw 20m') === 1 && f('cw 40m') === 0, 'every word must match');
ok(f('rtty') === 1, 'RTTY spots are in the history (amateur RTTY — the weather RTTY key is separate)');

console.log('── words ──');
ok(M.hourText(h0).endsWith(':00 UTC') && M.hourText(Math.floor(now / 86400) * 86400 + 23 * H) === '23:00–00:00 UTC', 'an hour, across midnight');
ok(M.dayText(h0, now).startsWith('Today') || M.dayText(h0, now).startsWith('Yesterday'), 'today / yesterday by UTC day');
ok(/^[A-Z][a-z]{2} \d{1,2} [A-Z][a-z]{2}$/.test(M.dayText(h0 - 30 * H, now + 2 * 86400)), 'an older day: "Mon 8 Dec"');
ok(M.rowTitle(rows[1]) === `FT8 ${M.hourText(h0)} · 30 spots · 5 countries`.replace(' UTC UTC', ' UTC'), 'the opened card\'s title');
ok(M.bandWords('20m') === '20 m' && M.bandWords('70cm') === '70 cm' && M.bandWords('other') === 'other', 'band words');

console.log('── the web wiring ──');
{
  const gal = fs.readFileSync(new URL('../web/client/src/galleryPanel.ts', import.meta.url), 'utf8');
  const html = fs.readFileSync(new URL('../web/client/index.html', import.meta.url), 'utf8');
  const tab = fs.readFileSync(new URL('../web/client/src/lazy/amateurTab.ts', import.meta.url), 'utf8');
  ok(/data-kind="ft8">AMATEUR SPOTS</.test(html) && !/>DIGITAL SPOTS<\/button>\s*\n\s*<!-- ★★ V12 2026-10-25: CW/.test(html), 'the ft8 key is AMATEUR SPOTS (renamed, same kind: its count stays)');
  ok(/import\('\.\/lazy\/amateurTab'\)/.test(gal) && !/^import .*lazy\/amateurTab/m.test(gal), 'its drawing is its own chunk, fetched when it opens');
  ok(/galViewQ\(\) \+ '&nosum=1'/.test(gal) && /\(galSumOk \? '&nosum=1' : ''\)/.test(gal), 'every list asks nosum=1 (ALL too), and the clean-up\'s filter matches it');
  ok(/spots-live\.json/.test(gal) && /galKind === AM_KIND && galSumOk && !\$\('galList'\)\.hidden && \$\('galView'\)\.hidden/.test(gal), 'the live readout polls only while its tab shows in an open gallery');
  ok(/spots-history\.json\?v=1\$\{galleryRangeQuery\(galRange\)\}/.test(gal), 'the time range is the history\'s since=');
  ok(/galDigiRow\(\(row\) => \{ if \(seq === amSeq/.test(gal), 'the DIGI MODES MAP row stays, under the live readout');
  ok(/hourTable\(hr, prev, fallback, words\)/.test(tab) && /bandList\(hours\.filter\(\(x\) => !x\.bands\)\)/.test(tab), '12-11 the tab draws the server\'s list; bandList only for hours before the ledger');
  ok(/const ms = rowModeCounts\(r\);[^\n]*\n\s*if \(ms\) \{ modes\.textContent = said\(ms\); return; \}/.test(tab), '12-11 a band opens from "ms" with no fetch when the server sent it');
  ok(/startPoll<LiveAnswer>\(.*LIVE_EVERY_MS\)/.test(tab) && !/innerHTML = [^'']/.test(tab.replace(/innerHTML = ''/g, '')), 'floored poll; network text never set as HTML');
}
console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
