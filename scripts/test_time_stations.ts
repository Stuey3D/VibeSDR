// test_time_stations.ts — the TIME decoder's station hints (src/utils/timeStations.ts), moved out of the web's main.ts so the
// app's STATION row says the same. Run: npx tsx scripts/test_time_stations.ts
import { readFileSync } from 'node:fs';
import { TIME_STATIONS, timeHintHtml, timeHintText } from '../src/utils/timeStations';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { if (c) pass++; else { fail++; console.log(`FAIL ${what}`); } };

ok(timeHintHtml('msf') === 'MSF, Anthorn — tune <b>60.000 kHz</b> in <b>CW</b>. The fields fill in as they arrive; a reading is only shown once a second minute confirms it.', 'web: MSF, as #timeHint drew it');
ok(timeHintHtml('rwm').endsWith('so none can be shown. The fields fill in as they arrive.'), 'web: RWM has no "second minute" clause');
ok(timeHintText('wwv').startsWith('WWV, Fort Collins — 2.5 / 5 / 10 / 15 / 20 MHz in AM (not CW)') && !/<b>/.test(timeHintText('wwv')), 'app: plain text');
ok(/^AUTO picks the station from the dial/.test(timeHintText('auto')), 'app: AUTO says how it picks');
ok(timeHintHtml('nonsense') === '' && timeHintText('nonsense') === '', 'unknown: nothing');
for (const k of ['msf', 'dcf77', 'tdf', 'wwv', 'wwvb', 'jjy', 'rwm']) ok(!!TIME_STATIONS[k], `a hint for ${k} (every app STATION key)`);
const web = readFileSync('web/client/src/main.ts', 'utf8'), ms = readFileSync('src/components/ModeSelector.tsx', 'utf8');
ok(/timeHintHtml\(String\(v\)\)/.test(web) && !/const TIME_STATIONS/.test(web), 'web: one table (no copy left in main.ts)');
ok(/timeHintText\(dc\.timeStation \?\? 'auto'\)/.test(ms), 'app: the hint under STATION');

console.log(`\n${fail ? '✗' : '✓'} test_time_stations: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
