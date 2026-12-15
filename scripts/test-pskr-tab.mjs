// test-pskr-tab.mjs — ★★ 12-10 the gallery's PSK REPORTER tab, its rules (src/utils/pskrTab.ts): the trend, the day's
// direction, best in 24 h, held for, a band that dropped out, gaps in the history, the overall basis, and the No. 50 bar
// (never an invented place). Pure functions — no page, no server.
import { build } from 'esbuild';

const src = new URL('../src/utils/pskrTab.ts', import.meta.url);
const out = await build({ entryPoints: [src.pathname], bundle: true, write: false, format: 'esm', platform: 'neutral', logLevel: 'silent' });
const M = await import('data:text/javascript;base64,' + Buffer.from(out.outputFiles[0].text).toString('base64'));

let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const H = 3600, now = 1_800_000_000;
// a history: 26 hourly snapshots; 40 m reports climbs 30 → 21 and holds 21 for the last 3; 20 m listed until 5 h ago
const snaps = [];
for (let i = 25; i >= 0; i--) {
  const t = now - i * H - 300;
  const r40 = i >= 3 ? 30 - Math.floor((25 - i) / 2.5) : 21;
  const bands = { '40m': { reports: Math.max(21, r40), reportsN: 3000, countries: 9 } };
  if (i > 5) bands['20m'] = { reports: 48, countries: 50 };
  snaps.push({ t: t + 60, r: { call: 'G4ABC', psk: { fetched: t, bands, all: { reports: 40 - Math.min(i, 5), countries: 12 } } } });
}
const hist = { on: true, call: 'G4ABC', snaps };

console.log('── series + last 24 h ──');
const s40 = M.series(hist, 'G4ABC', '40m', 'reports');
ok(s40.length === 26 && s40[0].t === now - 25 * H - 300, 'one point per snapshot, at the DIRECTORY\'s time (PSK Reporter\'s figures are that old)');
const w40 = M.last24(s40, now);
ok(w40[0].t < now - 24 * H && w40[1].t >= now - 24 * H && w40.length === 25, 'the last 24 h plus one start anchor before it');
ok(M.series(hist, 'M0XYZ', '40m', 'reports').length === 0, 'another callsign\'s snapshots are not ours');

console.log('── trend, day, best, held ──');
const st = M.stepTrend(w40);
ok(st && st.dir === 'same' && st.delta === 0, 'previous → current: the same place');
const climb = [{ t: 1, rank: 25 }, { t: 2, rank: 22 }];
ok(M.stepTrend(climb).dir === 'up' && M.stepTrend(climb).delta === 3, 'a smaller number is better: 25 → 22 = up 3');
ok(M.stepTrend([{ t: 1, rank: 5 }, { t: 2, rank: null }]) === null, 'no trend across an unlisted point');
ok(M.dayTrend(w40).word === 'Improving', 'the day: start → now, improving');
ok(M.dayTrend([{ t: 1, rank: 10 }, { t: 2, rank: 11 }]).word === 'Stable' && M.dayTrend([{ t: 1, rank: 10 }, { t: 2, rank: 12 }]).word === 'Declining',
   'one place either way is stable; two is a direction');
const b = M.best24(w40, now);
ok(b && b.rank === 21, 'best in 24 h');
ok(M.best24([{ t: now - 30 * H, rank: 1 }, { t: now - H, rank: 9 }], now).rank === 9, 'the anchor before the window never wins best-in-24 h');
// ★★ 12-15 the day line: best of this 24 h against the best of the 24 h before (Stuart's card: 18 now, 14 the day before)
{
  const full = [{ t: now - 40 * H, rank: 20 }, { t: now - 30 * H, rank: 14 }, { t: now - 23 * H, rank: 19 }, { t: now - 10 * H, rank: 18 }, { t: now - H, rank: 33 }];
  ok(M.bestPrev24(full, now)?.rank === 14, 'the previous 24 h best: 48 h → 24 h ago only');
  const l = M.dayLine(M.last24(full, now), full, now);
  ok(l && l.text === 'Best in current 24 h No. 18 \u00b7 Best previous 24 h No. 14' && l.dir === 'down', `the day line says both bests, red when worse (${l && l.text} ${l && l.dir})`);
  const short = full.slice(2);   // ★ no history before the window: falls back to where it stood 24 h ago
  const l2 = M.dayLine(M.last24(short, now), short, now);
  ok(l2 && l2.text === 'Best in current 24 h No. 18 \u00b7 24 h ago No. 19', `no previous day: best now + 24 h ago (${l2 && l2.text})`);
}
const held = M.heldFor(w40, now);
ok(held === 2 * H + 300, `held for: back to the first snapshot of the current place (${M.fmtDur(held)})`);
ok(M.heldFor([{ t: now - H, rank: 4 }, { t: now - 60, rank: null }], now) === 0, 'not listed now: nothing held');

console.log('── dropped out ──');
const w20 = M.last24(M.series(hist, 'G4ABC', '20m', 'reports'), now);
const d = M.droppedOut(w20, now);
ok(d && d.was === 48 && d.at === now - 5 * H - 300, 'listed in the 24 h, not now: when it left (the first snapshot without it) and its last place');
ok(M.droppedOut(w40, now) === null, 'still listed: not dropped');
ok(M.droppedOut([{ t: now - 30 * H, rank: 9 }, { t: now - H, rank: null }], now) === null, 'last listed before the 24 h window: not shown as dropped');

console.log('── gaps ──');
const tt = snaps.map((s) => M.snapTime(s));
ok(M.gaps(tt, now).gaps.length === 0 && M.gaps(tt, now).covers === 24, 'hourly and whole: no gap, 24 h covered');
const holed = tt.filter((t) => t < now - 15 * H || t > now - 10 * H);
const g = M.gaps(holed, now);
ok(g.gaps.length === 1 && g.gaps[0].to - g.gaps[0].from === 6 * H, 'a missing stretch inside the 24 h is named, from → to');
const stale = M.gaps(tt.filter((t) => t < now - 4 * H), now);
ok(stale.gaps.some((x) => x.to === now), 'a history that stopped (nothing for hours): a gap up to now');
ok(M.gaps([now - 2 * H, now - H], now).covers === 2, 'a young history says how much of the 24 h it covers');

console.log('── overall + the No. 50 bar ──');
const o = M.overall(snaps.at(-1).r, 'reports');
ok(o.fromAll && o.rank === 40 && o.band === null, 'overall = PSK Reporter\'s all-bands row when the directory sends it');
const o2 = M.overall({ psk: { bands: { '40m': { reports: 21, reportsN: 3000 }, '80m': { reports: 9 } } } }, 'reports');
ok(!o2.fromAll && o2.rank === null && o2.band === null, 'no all-bands row yet: NO overall place — never a band\'s place passed off as the overall one (Stuart 12-10)');
const o3 = M.overall({ psk: { bands: { '40m': { countries: 9 } }, top50: {} } }, 'countries');
ok(!o3.fromAll && o3.rank === null, 'an EMPTY top50 (fetched before the directory carried the row) is no overall row: says nothing, never "not in the top 50" (Stuart 12-10, No. 38 by countries)');
const sh = M.shortOf(9800, 4210);
ok(sh.bar === 9800 && sh.you === 4210 && sh.short === 5590, '20 m: No. 50 has 9,800, we sent 4,210: 5,590 short');
ok(M.shortOf(undefined, 4210) === null, 'no bar (PSK Reporter\'s list was not full): nothing invented');
ok(M.shortOf(61, 70).short === 0, 'past No. 50\'s figure by our count but not listed: 0 short, never a place');

console.log('── the grid\'s bands ──');
const gb = M.gridBands({ ranks: { psk: { bands: { '40m': {}, all: {} }, top50: { '2m': { reports: 9 } } } }, sent: { bands: { '20m': { reports: 4210 }, '6m': { reports: 0 } } } }, hist, now);
ok(gb.join() === '40m,20m', 'listed now, dropped out, or sent from — longest wavelength first; a silent band and "all" are not grid bands');
ok(M.bandName('70cm') === '70 cm' && M.bandOrder('160m', '70cm') < 0, 'band names and order');

console.log('── 12-10 exactly the bands this server reports ──');
{
  const air = { reportBands: ['40m', '2200m', '630m', '160m', '80m', '60m', '30m', '20m', '17m', '15m', '12m', '10m', 'bogus'],
    ranks: { psk: { bands: { '40m': { reports: 40 }, '6m': { reports: 3 } } } }, sent: { bands: { '40m': { reports: 12400 } } } };
  const gb2 = M.gridBands(air, hist, now);
  ok(gb2[0] === '2200m' && gb2.includes('630m') && gb2.length === 12, 'every reported band gets a card, 2200 m too with no data at all, low → high');
  ok(!gb2.includes('6m'), 'a band the server does not report is never shown, even where PSK Reporter lists the call');
  ok(M.reportBandsLine(M.reportBands(air)) === 'This server reports 2200 / 630 / 160 / 80 / 60 / 40 / 30 / 20 / 17 / 15 / 12 / 10 m', 'the note line (the Air)');
  const lenovo = { reportBands: ['2200m', '630m', '160m', '80m', '60m', '40m', '30m'], ranks: { psk: { bands: { '20m': { reports: 5 } } } } };
  ok(M.gridBands(lenovo, hist, now).join() === '2200m,630m,160m,80m,60m,40m,30m', 'the Lenovo: nothing from 20 m up, though the history lists 20 m');
  ok(M.reportBandsLine(M.reportBands(lenovo)) === 'This server reports 2200 / 630 / 160 / 80 / 60 / 40 / 30 m', 'the note line (the Lenovo)');
  ok(M.reportBands({}) === null && M.gridBands({ ranks: { psk: { bands: { '40m': {} } } } }, null, now).join() === '40m', 'an older server (no reportBands): today\'s rule');
  ok(M.gridBands({ reportBands: [] }, hist, now).length === 0 && /no bands/.test(M.reportBandsLine([])), 'background decoding reports nothing: no band cards, and it says so');
  ok(M.shortOf(undefined, 0) === null, 'the "no data" card has no bar and nothing invented (it reads "No reports in 24 h")');
  const fs = await import('node:fs');
  const tab = fs.readFileSync(new URL('../web/client/src/lazy/pskrTab.ts', import.meta.url), 'utf8');
  ok(!/'No reports in 24 h'/.test(tab) && !/sent in 24 h/.test(tab) && /rb\.includes\(b\)/.test(tab), 'web: only PSK Reporter\'s own figures — never this server\'s restart-reset sent count as a 24 h figure (Stuart 12-10); WSPR filtered to the reported bands');
}

// ★★ 12-10 "currently sending": the readout's lines (rateLines / perMin) — busiest first, zero modes and junk names left out
console.log('── currently sending ──');
{
  const r = M.rateLines({ on: true, total: 10543.4, modes: { FT8: 8543.2, CW: 0.4, FT4: 1999.8, WSPR: 0, '<b>': 5 } });
  ok(r && r.total === '10,543/min', 'the total, whole and grouped');
  ok(r && r.modes.map(([m]) => m).join(',') === 'FT8,FT4,CW', 'busiest first; a zero mode and a junk name are left out');
  ok(r && r.modes[2][1] === '<1/min', 'under one a minute says "<1/min", never "0/min"');
  ok(M.rateLines({ on: false }) === null && M.rateLines(null) === null, 'off (or no answer): nothing drawn');
  ok(M.RATE_EVERY_MS === 10000, 'the refresh floor is 10 s');
  const fs = await import('node:fs');
  const poll = fs.readFileSync(new URL('../web/client/src/lazy/livePoll.ts', import.meta.url), 'utf8');
  ok(/Math\.max\(floorMs, everyMs/.test(poll) && /document\.hidden\) return/.test(poll) && /if \(!alive\(\)\) \{ stop\(\)/.test(poll), 'web: the poll is floored, skips a hidden page and stops when its tab closes');
}

// ★ the web wiring: the tab replaces the card, in its own chunk
{
  const fs = await import('node:fs');
  const gal = fs.readFileSync(new URL('../web/client/src/galleryPanel.ts', import.meta.url), 'utf8');
  const html = fs.readFileSync(new URL('../web/client/index.html', import.meta.url), 'utf8');
  ok(!/galRank|rankCard/.test(gal), 'web: the one-line RANK card is gone');
  ok(/import\('\.\/lazy\/pskrTab'\)/.test(gal) && !/^import .*lazy\/pskrTab/m.test(gal), 'web: the tab\'s drawing is fetched when it opens (its own chunk)');
  ok(/data-kind="pskr" hidden>PSK REPORTER</.test(html), 'web: the PSK REPORTER key, hidden until ranks.json says reporting is on');
}
// ★★ 12-10 PSK Reporter's own 24 h totals (ranks.json "own", opt-in): fresh, failed, stale, off — and the words
console.log('── own 24 h totals ──');
{
  const T = now - 600;
  const fresh = { own: { attemptAt: T, fetched: T, reports24: 58551, countries24: 159, reportsWeek: 335466, countriesWeek: 175 } };
  ok(M.ownTotals({}, now).state === 'off' && M.ownTotals(null, now).state === 'off', 'no "own" (the setting is off, or an older server): off — nothing said about it');
  const o = M.ownTotals(fresh, now);
  ok(o.state === 'ok' && o.reports === 58551 && o.countries === 159 && o.reportsWeek === 335466, 'a fresh fetch: PSK Reporter\'s own figures');
  const st = M.ownTotals({ own: { ...fresh.own, fetched: now - 2 * H - 60, attemptAt: now - 2 * H - 60 } }, now);
  ok(st.state === 'unavailable' && /over 2 h old/.test(st.why), 'older than 2 h (even if the server sent it): not shown, says why');
  ok(M.ownTotals({ own: { attemptAt: T, staleSince: now - 3 * H } }, now).state === 'unavailable', 'the server says stale: not shown');
  const fl = M.ownTotals({ own: { ...fresh.own, error: 'PSK Reporter did not answer within 60 s' } }, now);
  ok(fl.state === 'unavailable' && /last fetch failed \(PSK Reporter did not answer within 60 s\)/.test(fl.why), 'a failed fetch: no figure, the reason in words');
  ok(M.ownTotals({ own: { attemptAt: 0 } }, now).state === 'unavailable' && /not fetched yet/.test(M.ownTotals({ own: {} }, now).why), 'switched on, not fetched yet: says so');
  ok(M.ownTotals({ own: { fetched: T, reports24: -5, countries24: 3 } }, now).state === 'unavailable', 'nonsense figures are not shown');

  ok(M.notListedLine('reports', 61158, 58551) === 'Not in the top 50 · you: 58,551 reports · No. 50 has 61,158 · 2,607 short', 'reports: the line Stuart asked for');
  ok(M.notListedLine('countries', 169, 159) === 'Not in the top 50 · you: 159 countries · No. 50 has 169 · 10 short', 'countries: the same, both PSK Reporter\'s');
  ok(M.notListedLine('reports', 61158, 62000) === "Ahead of No. 50 · you: 62,000 reports · No. 50 had 61,158 · your place is confirmed when PSK Reporter's top 50 next updates"
    && M.notListedLine('reports', 61158, 62000, { at: '14:41', inMin: 5 }) === "Ahead of No. 50 · you: 62,000 reports · No. 50 had 61,158 at 14:41 · your place is confirmed when PSK Reporter's top 50 updates, in about 5 min"
    && /any minute now$/.test(M.notListedLine('reports', 61158, 62000, { at: '14:41', inMin: 0 })), 'past No. 50\'s figure but not listed (the tables are older): no "short", never a place');
  ok(M.notListedLine('reports', undefined, 58551) === 'Not in the top 50 · you: 58,551 reports', 'no No. 50 figure: ours only, nothing invented');
  ok(M.notListedLine('reports', 61158, null) === 'Not in the top 50 · No. 50 has 61,158 reports' && M.notListedLine('countries', undefined, null) === 'Not in the top 50',
     'without our figure (off, stale, failed): exactly the old words');
  ok(M.ownOnlyLine('reports', 58551) === 'You: 58,551 reports in the last 24 h', 'no all-bands row yet: our total only, no top-50 claim');
  const hm = () => '22:58';
  const src = M.ownSourceLines(o, hm);
  ok(src[0] === 'Your totals: PSK Reporter, last 24 h, fetched 22:58.' && src[1] === 'Last week (PSK Reporter): 335,466 reports, 175 countries.', 'the source line names PSK Reporter, the window and the fetch time; the week below');
  ok(M.ownSourceLines(fl, hm)[0].startsWith('This server’s own 24 h totals from PSK Reporter are unavailable: the last fetch failed') && M.ownSourceLines({ state: 'off' }, hm).length === 0,
     'unavailable says so; off says nothing');
  const fs = await import('node:fs');
  const tab = fs.readFileSync(new URL('../web/client/src/lazy/pskrTab.ts', import.meta.url), 'utf8');
  ok(/psk\?\.top50\?\.\[b\]\?\.\[m\], null, false/.test(tab) && !/sent\?\./.test(tab), 'web: per band unchanged (no figure of ours — PSK Reporter gives no per-band total); the sent count is read nowhere');
  ok(/notListedLine\(m, bar, you, tbl\)/.test(tab) && /ownSourceLines\(own, hm\)/.test(tab), 'web: the overall boxes use the rules above, and the source line is drawn');
}

console.log('── today against yesterday\'s close (00:00 UTC) ──');
{
  const D = 86400, mid = Math.floor(now / D) * D;   // today's 00:00 UTC
  const P = (t, rank) => ({ t, rank });
  const close = mid - 30 * 60;   // the 23:30 fetch
  ok(M.dayClose([P(close - 3600, 20), P(close, 15), P(mid + 1800, 13)])?.word === 'Improving', '15 at close → 13 now: Improving');
  ok(M.dayClose([P(close, 15), P(mid + 1800, 18)])?.word === 'Declining', '15 at close → 18 now: Declining');
  ok(M.dayClose([P(close, 15), P(mid + 1800, 15)])?.word === 'Holding', 'same place: Holding');
  const r = M.dayClose([P(close - 3600, 9), P(close, 15), P(mid + 1800, 13), P(mid + 5400, 12)]);
  ok(r && r.close === 15 && r.closeT === close && r.cur === 12, 'the close is the LAST snapshot before 00:00, today is the latest');
  ok(M.dayClose([P(close - 3600, 20), P(close, 15)]) === null, 'just after midnight, before today\'s first fetch: no verdict');
  ok(M.dayClose([P(close, null), P(mid + 1800, 13)]) === null && M.dayClose([P(close, 15), P(mid + 1800, null)]) === null, 'outside the top 50 either side: no verdict');
  ok(M.utcDate(Date.UTC(2026, 11, 12, 23, 59) / 1000) === '12/12/26', 'the close\'s date reads DD/MM/YY in UTC');
}

console.log('── 12-14 close of play: the saved days (ranks-days.json) ──');
{
  const D = 86400, d12 = Date.UTC(2026, 11, 12) / 1000, nowS = d12 + 2 * D + 3 * 3600;   // 14/12/26 03:00 UTC
  const rec = (day, x = {}) => ({ v: 1, day, call: 'G4ABC', t: day + D - 1500, data: day + D - 1800, psk: 1, allKnown: 1,
    all: { reports: 49, reportsN: 58000, countries: 32, countriesN: 156 }, bands: { '40m': { reports: 12, reportsN: 9000, countries: 7, countriesN: 80 }, '2200m': { reports: 1 } },
    own: { reports: 58000, countries: 156, fetched: day + D - 3000 }, rb: ['40m', '160m', '2200m'], ...x });
  const j = { days: [rec(d12 - 3 * D, { all: { reports: 60 } }), rec(d12 - D, { all: { reports: 52, countries: 30 }, bands: { '40m': { reports: 15, countries: 7 } } }), rec(d12),
    { day: d12 + 5 }, { day: d12, t: 1, data: 1 }, 'x', null, rec(d12 + D, { bands: { 'x<b>': { reports: 1 }, '20m': { reports: 'no' } } })] };
  const days = M.parseDays(j);
  ok(days.length === 4 && days.map((d) => d.day).join() === [d12 + D, d12, d12 - D, d12 - 3 * D].join(), 'parsed newest first; a day twice, an odd day, junk left out');
  ok(Object.keys(days[0].bands).length === 0, 'a band name that is not a band, a place that is not a number: dropped');
  const rows = M.dayRows(days, nowS);
  ok(rows.length === 5 && rows[0].kind === 'day' && rows[0].rec.day === d12 + D, 'yesterday (13/12) first');
  ok(rows[3].kind === 'missing' && rows[3].days === 1 && M.missingWords(rows[3]) === '10/12/26 · no record saved', 'a day with no record is SAID, never filled in');
  ok(rows[4].kind === 'day' && rows[4].prev === null && rows[1].prev?.day === d12 - D, 'the day before linked only when it is the previous date');
  ok(M.dayRows(days.slice(1), nowS)[0].kind === 'missing' && M.dayRows([], nowS).length === 0, 'yesterday missing: its row says so; no records: no rows');
  const r12 = days[1];
  ok(M.daySummary(r12) === '12/12/26 · 58,000 reports No. 49 · 156 countries No. 32', 'the row: "12/12/26 · 58,000 reports No. 49 · 156 countries No. 32"');
  const out = M.parseDays({ days: [rec(d12, { all: { reports: 40 }, own: null })] })[0];
  ok(M.daySummary(out) === '12/12/26 · Reports No. 40 · Countries not in the top 50', 'no own totals: the place alone; unlisted = "not in the top 50"');
  const unk = M.parseDays({ days: [rec(d12, { allKnown: 0, all: undefined, own: { reports: 5000, countries: 60, fetched: d12 } })] })[0];
  ok(M.daySummary(unk) === '12/12/26 · 5,000 reports · 60 countries', 'the all-bands row unknown that day: totals, no place and no top-50 claim');
  ok(M.dayPlace(r12, '160m', 'reports').rank === null && M.dayPlace(r12, '160m', 'reports').known, '160 m reported but unlisted: "Not in the top 50"');
  ok(M.dayBands(r12).join() === '2200m,160m,40m', 'the day\'s bands: reported then ∪ listed, 2200 m first');
  ok(M.closeHeading(r12).title === 'Close of play 12/12/26 23:59 UTC' && M.closeHeading(r12).early === null, 'heading at the 23:30 round');
  const early = M.parseDays({ days: [rec(d12, { data: d12 + 9 * 3600 + 1800 })] })[0];
  ok(/09:30 UTC round/.test(M.closeHeading(early).early ?? ''), 'a day whose last ranking came early says when');
  const st = M.dayStep(r12, days[2], '40m', 'reports');
  ok(st && st.dir === 'up' && st.words === '▲ +3 on 11/12', 'against the day before\'s close: "▲ +3 on 11/12"');
  ok(M.dayStep(r12, days[2], 'all', 'countries')?.words === '▼ −2 on 11/12', 'overall countries 30 → 32: down 2');
  ok(M.dayStep(r12, days[2], '2200m', 'reports') === null && M.dayStep(days[3], null, 'all', 'reports') === null, 'unlisted the day before / no day before: no step');
}

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
