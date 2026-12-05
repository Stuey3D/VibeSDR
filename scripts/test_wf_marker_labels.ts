/**
 * The waterfall needles' words (src/utils/wfMarkerLabels.ts — b101 audit 12-05): web and app say the same thing.
 * Run: node --no-warnings scripts/test_wf_marker_labels.ts   (run-tests.sh does)
 */
import { readFileSync } from 'node:fs';
import { listenLabel, rfCentreLabel } from '../src/utils/wfMarkerLabels.ts';

let fails = 0;
const ok = (c: boolean, what: string) => { if (!c) fails++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };

ok(listenLabel(7_174_000) === 'LISTEN 7.174M', 'LISTEN 7.174M (no colon)');
ok(listenLabel(648_000) === 'LISTEN 0.648M', 'MW in MHz too, as the web: LISTEN 0.648M');
ok(listenLabel(1_090_000_000) === 'LISTEN 1090.000M', 'above 1 GHz still MHz');
ok(rfCentreLabel(100_000_000) === 'RF CENTRE 100.000M', 'RF CENTRE 100.000M');
ok(rfCentreLabel(7e6, ' — controlled by VibeClarity') === 'RF CENTRE 7.000M — controlled by VibeClarity', 'the web\'s note appended');
const web = readFileSync(new URL('../web/client/src/waterfall.ts', import.meta.url), 'utf8');
const app = readFileSync(new URL('../src/components/WaterfallView.tsx', import.meta.url), 'utf8');
ok(/listenLabel\(this\.vfoHz\)/.test(web) && /rfCentreLabel\(this\.rfCenterHz/.test(web), 'web canvas uses them');
ok((app.match(/listenLabel\(tuneHz\)/g) || []).length === 2 && /rfCentreLabel\(centerMarkerHz/.test(app) && !/'LISTEN: '/.test(app), 'app uses them, no "LISTEN: " left');

console.log(fails ? `\n✗ ${fails} failed` : '\n✓ all passed');
process.exit(fails ? 1 : 0);
