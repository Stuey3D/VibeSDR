// test_schedule_collapse.ts — ★★ 12-16 ONE ROW A STATION A FREQUENCY in the search (src/utils/scheduleCollapse.ts), with
// ON AIR / "off air (on @1400)" (Stuart). Fixture: the Air's real /stations rows for 12015 kHz (17 slots, 2 programmes).
import { collapseSchedule, nextStart, onAirMarker, sameStation } from '../src/utils/scheduleCollapse.ts';
import { eibiLangsOf } from '../src/utils/eibiLang.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
type R = { name: string; frequency: number; comment?: string; source: string };
const vok = (t: string, l: string): R => ({ name: 'Voice of Korea', frequency: 12015000, comment: `${t} · ${l}`, source: 'eibi' });
const kcbs = (t: string): R => ({ name: 'Voice of Korea KCBS', frequency: 12015000, comment: `${t} · K`, source: 'eibi' });
const rows: R[] = [
  vok('1300-1400', 'E'), vok('1400-1500', 'F'), vok('1500-1600', 'E'), vok('1600-1700', 'F'), kcbs('1700-1750'),
  vok('1800-1900', 'E'), vok('1900-2000', 'S'), vok('2000-2100', 'F'), vok('2100-2200', 'E'), vok('2200-2300', 'S'),
  kcbs('2300-2350'), vok('1400-1600', 'R'), vok('1600-1700', 'D'), vok('1700-1800', 'R'), vok('1800-1900', 'D'),
  vok('1900-2000', 'D'), kcbs('2000-2050'),
  { name: 'Voice of Korea', frequency: 13650000, comment: '0300-0400 · E', source: 'eibi' },
  { name: 'My Korea bookmark', frequency: 12015000, source: 'user' },
  { name: 'My Korea bookmark', frequency: 12015000, source: 'user' },
];
const view = (r: R) => ({ hz: r.frequency, name: r.name, comment: r.comment, eibi: r.source === 'eibi' });
const at = (h: number, m = 0) => h * 60 + m;

console.log('── collapse ──');
const c = collapseSchedule(rows, view, at(16, 54));
ok(c.length === 4, `20 rows → 4 (VoK+KCBS 12015 one station, VoK 13650, 2 bookmarks untouched): ${c.length}`);
ok(c[0].name === 'Voice of Korea', `the group takes the shorter name: ${c[0].name}`);
ok(c[0].row === rows[0] && c[1].row === rows[17], 'a group sits where its first row was, and tunes as that row');
ok(c[0].times.length === 14, `times kept, no repeats (11 + KCBS 3): ${c[0].times.length}`);
ok(c[0].onAir === true && c[1].onAir === false, 'ON AIR when any slot covers 16:54');
ok(c[2].onAir === null && c[3].onAir === null, 'a bookmark is not a schedule row (and never merged)');
ok(collapseSchedule(rows, view, at(1, 0))[0].onAir === false, '01:00: VoK 12015 off air');

console.log('── the marker (Stuart: "On Air (EN)", "Off Air (On @1800 FR)") ──');
const m = (h: number, mm = 0) => { const g = collapseSchedule(rows, view, at(h, mm))[0]; return onAirMarker(g.onAir!, g.slots, at(h, mm)); };
ok(m(13, 30) === 'ON AIR (EN)', `13:30 → ${m(13, 30)}`);
ok(m(16, 54) === 'ON AIR (FR/DE)', `16:54, two slots at once → ${m(16, 54)}`);
ok(m(17, 10) === 'ON AIR (KO/RU)', `17:10, KCBS + the Russian hour → ${m(17, 10)}`);
ok(m(23, 10) === 'ON AIR (KO)', `23:10 KCBS → ${m(23, 10)}`);
ok(m(23, 55) === 'off air (on @1300 EN)', `23:55 → tomorrow ${m(23, 55)}`);
ok(m(2, 0) === 'off air (on @1300 EN)', '02:00 → 1300');
ok(onAirMarker(false, [], at(12)) === 'off air', 'no time known → plain off air');
ok(onAirMarker(true, [{ langs: [] }], at(12)) === 'ON AIR', 'no language known → plain ON AIR');
ok(onAirMarker(true, [{ langs: ['EN', 'ES'] }], at(12)) === 'ON AIR (EN/ES)', 'the app\'s own schedule (no time, on air) → its languages');
ok(nextStart(['0000-0100'], at(23, 59)) === '0000', '0000 next after 23:59');
ok(nextStart(['1400-1500'], at(14, 0)) === '1400', 'a slot starting now → a day ahead, still 1400');

console.log('── the same station ──');
ok(sameStation('Voice of Korea', 'Voice of Korea KCBS') && sameStation('voice of  korea', 'Voice of Korea'), 'a longer name, whole words');
ok(!sameStation('Radio France', 'Radio France Internationale') === false, 'RFI joins Radio France on one carrier (a prefix)');
ok(!sameStation('Radio Free Asia', 'Radio France') && !sameStation('Voice of Korea', 'Voice of Koreans'), 'different words stay apart');
const two = collapseSchedule([vok('1300-1400', 'E'), { name: 'Voice of Korea KCBS', frequency: 12015200, comment: '1700-1750 · K', source: 'eibi' },
  { name: 'Voice of Korea', frequency: 12016000, comment: '0100-0200 · E', source: 'eibi' }], view, at(12));
ok(two.length === 2, `15245 / 15245.2 one carrier; a whole kHz away is another: ${two.length}`);

console.log('── the languages ──');
ok(eibiLangsOf('1400-1500 · F').join() === 'FR', 'server comment "1400-1500 · F" → FR');
ok(eibiLangsOf('E,S').join() === 'EN,ES', 'the app\'s bare column "E,S" → EN, ES');
ok(eibiLangsOf('M').join() === 'ZH' && eibiLangsOf('1300-1400 · K').join() === 'KO', 'M → ZH, K → KO');
ok(eibiLangsOf('1300-1400 · XYZ').join() === 'XYZ', 'an unknown code shows as EiBi wrote it');
ok(eibiLangsOf('1300-1400').length === 0 && eibiLangsOf(undefined).length === 0, 'no language → none');

console.log(`\nschedule collapse: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
