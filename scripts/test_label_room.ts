// test_label_room.ts — b101 MORE LABELS WHERE THERE IS ROOM (Stuart 12-01: "with the entire CB band in view it would only
// show labels for channels 1-10"). labelMaxFor follows the view's CSS width, never below LABEL_MAX; the stacking rows and
// overlap rules still decide what fits.   npx tsx scripts/test_label_room.ts
import { labelMaxFor, LABEL_MAX, type KnownSignal } from '../src/utils/knownSignals.ts';
import { vfoLabelLayout } from '../src/utils/tunedStation.ts';
let pass = 0, fail = 0;
const ok = (c: boolean, w: string) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${w}`); c ? pass++ : fail++; };
ok(labelMaxFor(360) === LABEL_MAX && labelMaxFor(0) === LABEL_MAX && labelMaxFor(NaN) === LABEL_MAX && labelMaxFor(390) === 13, 'a phone, or no width: about the old cap (12–13)');
ok(labelMaxFor(1200) === 40 && labelMaxFor(2400) === 80, `wider views allow more (1200 px → ${labelMaxFor(1200)}, 2400 px → ${labelMaxFor(2400)})`);
// the UK 27/81 CB band: 40 channels, 10 kHz apart, 27.60125 … 27.99125 MHz, the whole band in view
const cb: KnownSignal[] = Array.from({ length: 40 }, (_, i) => ({ hz: 27_601_250 + i * 10_000, label: `CB ${i + 1}`, kind: 'bookmark' } as unknown as KnownSignal));
const lo = 27_580_000, span = 440_000;
const measure = (s: string) => s.length * 7 + 6;      // ≈ the waterfall's small type, CSS px
const run = (width: number, max?: number) => vfoLabelLayout(cb, lo, span, width, measure, 27_605_000, [], null, () => ({ highlight: -1 } as any), 3, undefined, max).placed.length;
const narrowOld = run(1200);
const wide = run(1200, labelMaxFor(1200));
ok(narrowOld <= LABEL_MAX, `before: the whole CB band at 1200 px showed ${narrowOld} labels`);
ok(wide === 40, `now: ${wide} of 40 channel labels at 1200 px (they fit — the rows stack)`);
ok(run(390, labelMaxFor(390)) <= 13, `a phone keeps about its cap (${run(390, labelMaxFor(390))})`);
console.log(`\n   ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
