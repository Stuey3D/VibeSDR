// test_dab_agc_row.ts — the RTL DAB AGC's row in the DAB SIGNAL pane, on BOTH clients (src/utils/dabAgc.ts): the readout's
// words, and that the app wires {"type":"dabagc"} → DabPanel's AGC row (fresh ≤ 6 s) as the web's SIGNAL pane does.
// No EXP AGC key anywhere (retired). Display only.
//   node --no-warnings scripts/test_dab_agc_row.ts
import { readFileSync } from 'node:fs';
import { dabAgcFrom, dabAgcSignalText } from '../src/utils/dabAgc.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };

ok(dabAgcFrom(null) === null && dabAgcFrom('x') === null, 'not a message = null');
const climbed = dabAgcFrom({ type: 'dabagc', gain: 20.7, block: '12B', lockFic: 1.2, lockAudio: 2.9, gain0: 8.7, gainNow: 20.7 });
ok(dabAgcSignalText(climbed) === 'gain 8.7→20.7 dB · lock FIC 1.2 s · audio 2.9 s', 'climbed: from → to, both locks');
const climbing = dabAgcFrom({ type: 'dabagc', gain: 14.4, block: '11D', lockFic: -1, lockAudio: -1, gain0: -1, gainNow: -1 });
ok(dabAgcSignalText(climbing) === 'gain 14.4 dB · lock FIC — · audio —', 'still climbing: where the gain is, locks not yet');
ok(dabAgcSignalText(dabAgcFrom({ type: 'dabagc' })) === 'gain — · lock FIC — · audio —', 'an empty report reads as dashes');

const ws = readFileSync('src/services/VibeServerWsClient.ts', 'utf8');
ok(/msg\.type === 'dabagc'/.test(ws) && /onDabAgc\?\.\(r\)/.test(ws), 'app client: dabagc → onDabAgc');
const sdr = readFileSync('src/screens/SDRScreen.tsx', 'utf8');
ok(/onDabAgc: \(r\) =>/.test(sdr) && /agcText=\{dabAgc \? dabAgcSignalText\(dabAgc\.r\) : ''\}/.test(sdr), 'SDRScreen keeps the readout and hands DabPanel its words');
const dp = readFileSync('src/components/DabPanel.tsx', 'utf8');
ok(/Date\.now\(\) - \(p\.agcAt \?\? 0\) < 6000 && <Row label="AGC"/.test(dp), 'DabPanel: an AGC row only while fresh (≤ 6 s), as the web');
ok(!/EXP AGC/.test(dp) && !/EXP AGC/.test(sdr), 'no EXP AGC key in the app (retired)');
const web = readFileSync('web/client/src/main.ts', 'utf8');
ok(/row\('AGC', escapeHtml\(dabAgcSignalText\(dabAgcRd\)\)\)/.test(web), 'the web draws the same words from the same util');

console.log(`\ntest_dab_agc_row: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
