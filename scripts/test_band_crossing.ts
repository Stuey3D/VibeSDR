/**
 * The band-crossing announcement (src/utils/bandCrossing.ts — b101 audit 12-05: the web and the app build it in one place).
 *
 * Proves:
 *   • the sentence: name first, then the range, "(ITU Rn)" only when bands overlap, then the conditions;
 *   • "Predicted: X / Actual: Word (N dB)" with the landing page's 15 / 9 / 4 dB words; prediction alone; nothing for
 *     a band the receiver does not measure;
 *   • /vibeserver/conditions parsing ignores junk and answers null for a reply that is not the document;
 *   • both clients use it (source checks), and the app's cache never reads faster than the web's 60 s timer.
 *
 * Run: node --no-warnings scripts/test_band_crossing.ts   (run-tests.sh does)
 */
import { readFileSync } from 'node:fs';
import { bandCrossingMessage, conditionWord, fmtBandFreq, parseBandConditions, vibeConditionsTail,
         BAND_CONDITIONS_REFRESH_MS } from '../src/utils/bandCrossing.ts';

let fails = 0;
const ok = (c: boolean, what: string) => { if (!c) fails++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const eq = (a: unknown, b: unknown, what: string) => { ok(a === b, `${what}${a === b ? '' : `  (got ${JSON.stringify(a)})`}`); };

console.log('── frequencies');
eq(fmtBandFreq(7_000_000), '7 MHz', 'whole MHz');
eq(fmtBandFreq(7_200_000), '7.200 MHz', 'below 10 MHz: three places');
eq(fmtBandFreq(14_350_000), '14.3 MHz', '10 MHz and up: one place');   // toFixed(1) of 14.35 → 14.3 (binary)
eq(fmtBandFreq(530_000), '530 kHz', 'kHz below 1 MHz');

console.log('── words');
eq(conditionWord(15), 'Excellent', '15 dB = Excellent');
eq(conditionWord(14.9), 'Good', '14.9 dB = Good');
eq(conditionWord(9), 'Good', '9 dB = Good');
eq(conditionWord(4), 'Fair', '4 dB = Fair');
eq(conditionWord(3.9), 'Poor', '3.9 dB = Poor');

console.log('── parsing');
const c = parseBandConditions({ measured: [{ band: '40m', snrDb: 6.4 }, { band: 7, snrDb: 3 }, { band: '20m', snrDb: 'x' }, null],
                                solar: { sfi: 140, bands: { '40m': 'Good', '20m': 'Fair', '10m': '' } } });
ok(!!c && Object.keys(c.measured).length === 1 && c.measured['40m'] === 6.4, 'junk rows dropped, the real one kept');
ok(!!c && c.predicted['40m'] === 'Good' && c.predicted['20m'] === 'Fair' && !('10m' in c.predicted), 'predictions kept, empty words dropped');
ok(parseBandConditions(null) === null && parseBandConditions({}) === null && parseBandConditions('x') === null, 'not the document → null');
ok(JSON.stringify(parseBandConditions({ measured: [] })) === '{"measured":{},"predicted":{}}', 'no solar block → no predictions');

console.log('── the sentence');
const b40 = { name: '40m Ham Band', lo: 7_000_000, hi: 7_200_000 };
eq(bandCrossingMessage(b40, true, 1, vibeConditionsTail(c, '40m')),
   '40m Ham Band · 7 MHz–7.200 MHz (ITU R1) — Conditions: Predicted: Good / Actual: Fair (6 dB)', 'measured + predicted, overlap → region');
eq(bandCrossingMessage(b40, false, 1, vibeConditionsTail(c, '40m')),
   '40m Ham Band · 7 MHz–7.200 MHz — Conditions: Predicted: Good / Actual: Fair (6 dB)', 'one band → no region');
eq(vibeConditionsTail(c, '20m'), ' — Conditions: Predicted: Fair', 'prediction only');
eq(vibeConditionsTail({ measured: { '15m': 16 }, predicted: {} }, '15m'), ' — Conditions: Predicted: — / Actual: Excellent (16 dB)', 'measured, no prediction');
eq(vibeConditionsTail(c, '80m'), '', 'a band this receiver says nothing about → silent');
eq(vibeConditionsTail(c, undefined), '', 'no band label (broadcast) → silent');
eq(vibeConditionsTail(null, '40m'), '', 'no reading yet → silent');
eq(bandCrossingMessage(b40, true, 0), '40m Ham Band · 7 MHz–7.200 MHz', 'no region known → none said');

console.log('── both clients use it');
const web = readFileSync(new URL('../web/client/src/main.ts', import.meta.url), 'utf8');
const app = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
const svc = readFileSync(new URL('../src/services/bandConditions.ts', import.meta.url), 'utf8');
ok(/vtsBandMsg = bandCrossingMessage\(/.test(web) && /parseBandConditions\(/.test(web), 'web: checkBandCrossing builds it here');
ok(/refreshBandConditions\(\); \}, BAND_CONDITIONS_REFRESH_MS\)/.test(web), 'web: refreshes on the shared period');
ok(/bandCrossingMessage\(primary, bands\.length > 1, ituRegion, tail\)/.test(app), 'app: showBandNotif builds it here');
ok(/getVibeConditions\(connectBase/.test(app), 'app: a VibeServer reads its conditions');
ok(/Date\.now\(\) - cacheAt <= BAND_CONDITIONS_REFRESH_MS\) return/.test(svc) && !/setInterval/.test(svc), 'app: cached, no timer, never faster than the web');
ok(BAND_CONDITIONS_REFRESH_MS >= 60_000, 'the period is at least a minute');

console.log(fails ? `\n✗ ${fails} failed` : '\n✓ all passed');
process.exit(fails ? 1 : 0);
