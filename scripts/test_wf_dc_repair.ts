/**
 * THE DC-LINE REPAIR AND THE WATERFALL AUTO-RANGE (vibe_dc_bin_repair.h, b101 — Sloper's RSPdx, 12-03).
 * The server now bridges the tuner's DC line in the spectrum ROW; at the wire's 1024 bins over a full RSP span that is one
 * or two bins (test-dc-bin-repair). The auto-range (src/assets/signalProcessor.ts — M9PSY's, untouchable) is NOT changed;
 * this runs the real SignalProcessor over the same rows with the line and with it bridged, and reports what it sees:
 *   • a band with signals on it (any band with ≥ a handful of bins above the line): every range BIT-IDENTICAL;
 *   • an EMPTY band — Stuart's recording of Sloper's radio on a dead 27 MHz — where the line was the strongest thing in
 *     view: the ceiling may differ by its 1 dB histogram bucket at most, because PEAK_EXCLUDE_FRAC's top ~3 bins were
 *     partly the line; the floor (10th percentile) bit-identical. That is the algorithm, unchanged, reading a row without
 *     the line in it, and the gate is held: never more than 1 dB, never the floor.
 * Run: node --no-warnings scripts/test_wf_dc_repair.ts
 */
let T = 1000;
Object.defineProperty(globalThis, 'performance', { configurable: true, value: { now: () => T } });
const { SignalProcessor } = await import('../src/assets/signalProcessor.ts');

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };

const N = 1024, DC = [512, 513];   // the two wire bins the 2 MS/s gap (bins 16379..16389 of 32768) lands in
let seed = 7;
const rnd = () => { seed = (seed * 1664525 + 1013904223) >>> 0; return seed / 2 ** 32; };
/** A wire row (whole dB, as the u8 wire carries it): a floor near −110 with peak-held noise, `carriers` signals, and the
 *  DC line `lineDb` over the floor in the DC bins — or, `repaired`, those bins at the floor like their neighbours. */
function row(carriers: number, lineDb: number, repaired: boolean): Float32Array {
  const b = new Float32Array(N);
  for (let i = 0; i < N; i++) b[i] = Math.round(-110 + rnd() * 6);
  for (let c = 0; c < carriers; c++) { const at = 120 + ((c * 131) % 780); for (let k = 0; k < 3; k++) b[at + k] = Math.round(-60 - rnd() * 4); }
  const fill = [b[510], b[511], b[514], b[515]].sort((x, y) => x - y)[1];
  for (const i of DC) b[i] = repaired ? fill : Math.round(-110 + lineDb);
  return b;
}
type SP = InstanceType<typeof SignalProcessor>;
const run = (p: SP, rows: Float32Array[]) => { T = 1000; return rows.map((r) => { T += 50; const f = p.process(r, 27.0e6, 2.0e6); return { min: f.dbMin, max: f.dbMax }; }); };

for (const [name, carriers, line] of [['a band with signals (8 carriers, line +25 dB)', 8, 25], ['a band with signals (3 carriers, line +25 dB)', 3, 25]] as const) {
  seed = 99; const a = Array.from({ length: 120 }, () => row(carriers, line, false));
  seed = 99; const b = Array.from({ length: 120 }, () => row(carriers, line, true));
  const ra = run(new SignalProcessor(), a), rb = run(new SignalProcessor(), b);
  ok(JSON.stringify(ra) === JSON.stringify(rb), `${name}: every frame's range bit-identical (${ra.length} frames)`);
}
{
  seed = 5; const a = Array.from({ length: 120 }, () => row(0, 25, false));
  seed = 5; const b = Array.from({ length: 120 }, () => row(0, 25, true));
  const ra = run(new SignalProcessor(), a), rb = run(new SignalProcessor(), b);
  let dMin = 0, dMax = 0;
  for (let i = 0; i < ra.length; i++) { dMin = Math.max(dMin, Math.abs(ra[i].min - rb[i].min)); dMax = Math.max(dMax, Math.abs(ra[i].max - rb[i].max)); }
  ok(dMin === 0, `an empty band, the line the strongest thing in view: the floor bit-identical (max |Δ| ${dMin})`);
  ok(dMax <= 1.0, `and the ceiling within its 1 dB bucket (max |Δ| ${dMax.toFixed(3)} dB)`);
}
console.log(`dc repair vs auto-range: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
