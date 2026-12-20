/** The receiver's time zone from its position (src/services/zoneForCoord.ts, 12-20). Run: npx tsx scripts/test_zone_for_coord.ts */
import { zoneForCoord } from '../src/services/zoneForCoord';
import { serverZoneAt, clientOffsetMin } from '../src/utils/serverZone';
let pass = 0, fail = 0; const ok = (c: boolean, m: string) => { c ? pass++ : fail++; console.log(`  ${c ? 'ok  ' : 'FAIL'} ${m}`); };
const at = (la: number, lo: number, want: string, who: string) => { const z = zoneForCoord(la, lo); ok(z === want, `${who}: ${z || '(none)'}`); };
at(53.36, 6.18, 'Europe/Amsterdam', 'Dokkum, the server that read GMT');
at(52.4, -0.7, 'Europe/London', 'Northamptonshire'); at(48.6, 7.7, 'Europe/Paris', 'Strasbourg, nearer Zurich than Paris');
at(43.3, -8.4, 'Europe/Madrid', 'A Coruna, at Portugal\'s longitude'); at(-25.4, -49.3, 'America/Sao_Paulo', 'Curitiba');
at(40.7, -74, 'America/New_York', 'New York'); at(34, -118.2, 'America/Los_Angeles', 'Los Angeles'); at(41.9, -87.6, 'America/Chicago', 'Chicago');
at(28.6, 77.2, 'Asia/Kolkata', 'Delhi'); at(-33.9, 151.2, 'Australia/Sydney', 'Sydney'); at(-31.9, 115.9, 'Australia/Perth', 'Perth');
at(0, 0, '', 'a position left at 0,0'); at(-40, -120, '', 'the middle of the Pacific');
ok(zoneForCoord(undefined, 6) === '' && zoneForCoord(NaN, 6) === '' && zoneForCoord(95, 6) === '', 'no latitude, or nonsense, says nothing');
const w = new Date('2026-12-20T15:21:00Z'), s = new Date('2026-07-01T12:00:00Z'), z = 'Europe/Amsterdam';
const r = serverZoneAt(w, z, clientOffsetMin(z, w)!, ''); ok(r.offsetMin === 60, `Dokkum at 15:21 UTC is 16:21 (${r.abbr})`);
ok(serverZoneAt(s, z, 60, '').offsetMin === 120, 'and two hours ahead in summer');
console.log(`test_zone_for_coord: ${pass} passed, ${fail} failed`); process.exit(fail ? 1 : 0);
