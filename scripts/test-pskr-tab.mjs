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
ok(!o2.fromAll && o2.rank === 9 && o2.band === '80m', 'an older directory (no all-bands row): the best band, and the tab says so');
const sh = M.shortOf(9800, 4210);
ok(sh.bar === 9800 && sh.you === 4210 && sh.short === 5590, '20 m: No. 50 has 9,800, we sent 4,210: 5,590 short');
ok(M.shortOf(undefined, 4210) === null, 'no bar (PSK Reporter\'s list was not full): nothing invented');
ok(M.shortOf(61, 70).short === 0, 'past No. 50\'s figure by our count but not listed: 0 short, never a place');

console.log('── the grid\'s bands ──');
const gb = M.gridBands({ ranks: { psk: { bands: { '40m': {}, all: {} }, top50: { '2m': { reports: 9 } } } }, sent: { bands: { '20m': { reports: 4210 }, '6m': { reports: 0 } } } }, hist, now);
ok(gb.join() === '40m,20m', 'listed now, dropped out, or sent from — longest wavelength first; a silent band and "all" are not grid bands');
ok(M.bandName('70cm') === '70 cm' && M.bandOrder('160m', '70cm') < 0, 'band names and order');

// ★ the web wiring: the tab replaces the card, in its own chunk
{
  const fs = await import('node:fs');
  const gal = fs.readFileSync(new URL('../web/client/src/galleryPanel.ts', import.meta.url), 'utf8');
  const html = fs.readFileSync(new URL('../web/client/index.html', import.meta.url), 'utf8');
  ok(!/galRank|rankCard/.test(gal), 'web: the one-line RANK card is gone');
  ok(/import\('\.\/lazy\/pskrTab'\)/.test(gal) && !/^import .*lazy\/pskrTab/m.test(gal), 'web: the tab\'s drawing is fetched when it opens (its own chunk)');
  ok(/data-kind="pskr" hidden>PSK REPORTER</.test(html), 'web: the PSK REPORTER key, hidden until ranks.json says reporting is on');
}
console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
