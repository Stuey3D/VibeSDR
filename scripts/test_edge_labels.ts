/**
 * The passband readout at its edges + AUTO's drawn-edge hysteresis (src/utils/edgeLabels.ts — the web's b101 edgeLabels /
 * passbandDrawn, ported to the app 12-02). Run: node --no-warnings scripts/test_edge_labels.ts
 */
import { edgeInfoFor, edgeLabelPlan, edgeWidthText, PassbandGlide } from '../src/utils/edgeLabels.ts';

let fails = 0, passes = 0;
function eq(what: string, got: unknown, want: unknown) {
  const g = JSON.stringify(got), w = JSON.stringify(want);
  if (g === w) { passes++; return; }
  fails++; console.error(`FAIL ${what}\n   got  ${g}\n   want ${w}`);
}
eq('50 Hz', edgeWidthText(-50), '50 Hz');
eq('2.5 kHz', edgeWidthText(-2500), '2.5 kHz');
eq('3 kHz', edgeWidthText(3000), '3 kHz');
eq('info manual', edgeInfoFor({ low: -2500, high: 2700 }, 'usb', false, null, false),
   { lo: '2.5 kHz', hi: '2.7 kHz', how: 'Manual', cutting: false });
eq('info auto cutting', edgeInfoFor({ low: -2000, high: 2000 }, 'am', true, { on: true, cut: true }, false)?.cutting, true);
// ★★ b101 the SERVER's report decides Auto / Manual and cutting (bcb7a192d); the key only before the first report
eq('server says on, key not yet', edgeInfoFor({ low: -4400, high: 4400 }, 'am', false, { on: true, cut: true }, false)?.how, 'Auto');
eq('server says off, key still lit', edgeInfoFor({ low: -5000, high: 5000 }, 'am', true, { on: false, cut: false }, false)?.how, 'Manual');
eq('key lit, server on but not cutting', edgeInfoFor({ low: -5000, high: 5000 }, 'am', true, { on: true, cut: false }, false)?.cutting, false);
eq('no report yet: the key', edgeInfoFor({ low: -5000, high: 5000 }, 'am', true, null, false)?.how, 'Auto');
eq('none for DRM', edgeInfoFor({ low: -5000, high: 5000 }, 'drm', false, null, false), null);
eq('none for a whole-radio view', edgeInfoFor({ low: -5000, high: 5000 }, 'am', false, null, true), null);

const e = edgeInfoFor({ low: -2500, high: 2700 }, 'usb', true, null, false)!;
const meas = (t: string) => t.length * 6;
const open = edgeLabelPlan(e, 200, 260, 400, meas, 0, [], null, () => true);
eq('blocks outside the edges', [open?.lower.x, open?.upper.x], [200 - 5 - 42, 265]);
eq('low block flush right, high flush left', [open?.lower.flushRight, open?.upper.flushRight], [true, false]);
eq('foot on the base row', open?.r, 0);
const nearLeft = edgeLabelPlan(e, 10, 80, 400, meas, 0, [], null, () => true);
eq('flipped inside near the left side', [nearLeft?.lower.x, nearLeft?.lower.flushRight], [15, false]);
const lifted = edgeLabelPlan(e, 200, 260, 400, meas, 0, [{ x0: 150, x1: 199, r0: 0, r1: 1 }], null, () => true);
eq('lifted together clear of an obstacle', lifted?.r, 2);
const placed = edgeLabelPlan(e, 200, 260, 400, meas, 0, [], [{ lx: 270, w: 40, row: 0, span: 1 }], () => true);
eq('clear of a placed label', placed?.r, 1);
eq('no clean place → nothing', edgeLabelPlan(e, 200, 260, 400, meas, 0, [], null, () => false), null);
eq('too narrow → nothing', edgeLabelPlan(e, 200, 205, 400, meas, 0, [], null, () => true), null);

const g = new PassbandGlide();
eq('first frame lands', g.step(-2500, 2700), { low: -2500, high: 2700 });
eq('a small AUTO nudge stays put', g.step(-2550, 2700), { low: -2500, high: 2700 });
const v = g.step(-1800, 2700);
eq('a real cut glides a fifth', v.low, -2500 + (700 * 0.2));
let n = 0; while (!g.settled() && n < 100) { g.step(-1800, 2700); n++; }
eq('…and settles', [g.low, n < 60], [-1800, true]);

console.log(`${fails ? 'FAIL' : 'ok  '} edge labels: ${passes} passed, ${fails} failed`);
if (fails) process.exit(1);
