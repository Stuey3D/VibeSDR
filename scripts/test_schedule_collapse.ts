// test_schedule_collapse.ts — ★★ 12-16 ONE ROW A STATION A FREQUENCY in the search (src/utils/scheduleCollapse.ts), with
// ON AIR / "off air (on @1400)" (Stuart). Fixture: the Air's real /stations rows for 12015 kHz (17 slots, 2 programmes).
import { collapseSchedule, nextStart, onAirMarker } from '../src/utils/scheduleCollapse.ts';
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
ok(c.length === 5, `20 rows → 5 (VoK 12015, KCBS 12015, VoK 13650, 2 bookmarks untouched): ${c.length}`);
ok(c[0].row === rows[0] && c[1].row === rows[4], 'a group sits where its first row was, and tunes as that row');
ok(c[0].times.length === 11 && c[1].times.length === 3, `times kept, no repeats: ${c[0].times.length} / ${c[1].times.length}`);
ok(c[0].onAir === true && c[1].onAir === false && c[2].onAir === false, 'ON AIR when any slot covers 16:54');
ok(c[3].onAir === null && c[4].onAir === null, 'a bookmark is not a schedule row (and never merged)');
ok(collapseSchedule(rows, view, at(1, 0))[0].onAir === false, '01:00: VoK 12015 off air');

console.log('── the marker (Stuart: "On Air (EN)", "Off Air (On @1800 FR)") ──');
const m = (g: number, h: number, mm = 0) => onAirMarker(collapseSchedule(rows, view, at(h, mm))[g].onAir!, c[g].slots, at(h, mm));
ok(m(0, 13, 30) === 'ON AIR (EN)', `VoK 13:30 → ${m(0, 13, 30)}`);
ok(m(0, 16, 54) === 'ON AIR (FR/DE)', `VoK 16:54, two slots at once → ${m(0, 16, 54)}`);
ok(m(0, 23, 10) === 'off air (on @1300 EN)', `VoK 23:10 → tomorrow ${m(0, 23, 10)}`);
ok(m(1, 16, 54) === 'off air (on @1700 KO)', `KCBS 16:54 → ${m(1, 16, 54)}`);
ok(m(1, 17, 50) === 'off air (on @2000 KO)', 'just after a slot ends → the next one');
ok(m(0, 2, 0) === 'off air (on @1300 EN)', '02:00 → 1300');
ok(onAirMarker(false, [], at(12)) === 'off air', 'no time known → plain off air');
ok(onAirMarker(true, [{ langs: [] }], at(12)) === 'ON AIR', 'no language known → plain ON AIR');
ok(onAirMarker(true, [{ langs: ['EN', 'ES'] }], at(12)) === 'ON AIR (EN/ES)', 'the app\'s own schedule (no time, on air) → its languages');
ok(nextStart(['0000-0100'], at(23, 59)) === '0000', '0000 next after 23:59');
ok(nextStart(['1400-1500'], at(14, 0)) === '1400', 'a slot starting now → a day ahead, still 1400');

console.log('── the languages ──');
ok(eibiLangsOf('1400-1500 · F').join() === 'FR', 'server comment "1400-1500 · F" → FR');
ok(eibiLangsOf('E,S').join() === 'EN,ES', 'the app\'s bare column "E,S" → EN, ES');
ok(eibiLangsOf('M').join() === 'ZH' && eibiLangsOf('1300-1400 · K').join() === 'KO', 'M → ZH, K → KO');
ok(eibiLangsOf('1300-1400 · XYZ').join() === 'XYZ', 'an unknown code shows as EiBi wrote it');
ok(eibiLangsOf('1300-1400').length === 0 && eibiLangsOf(undefined).length === 0, 'no language → none');

console.log(`\nschedule collapse: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
