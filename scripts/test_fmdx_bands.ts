/**
 * MW / SW on an FM-DX server — src/utils/fmdxBands.ts (GitHub discussion #80, Stuart 12-06).
 *
 * Proves the capability rule ("never offer MW/SW where it cannot work"):
 *   • an owner's limit that reaches below 30 MHz offers exactly that much AM (within the hardware);
 *   • a limit that starts above 30 MHz offers NONE — even with a stored sighting — unless seen there THIS session;
 *   • a learned sighting offers AM on any server whose limit does not rule it out;
 *   • a TEF / XDR with NO limit offers AM; an SDR / Si47xx / unknown device does not until learned;
 *   • an unknown limit (unlisted, page unreadable) offers nothing on device alone;
 * and the index-page reader, the band split, the steps, the clamp across the FM/AM gap and the readout.
 *
 * Run: node --no-warnings scripts/test_fmdx_bands.ts   (run-tests.sh does)
 */
import {
  fmdxAmReach, learnAm, fmdxBandOf, amBandRange, mwStepFor, amSteps, amDefaultStep, clampToReach, fmtFmdxFreq,
  parseFmdxIndex, FMDX_AM_HW, type FmdxAmEvidence,
} from '../src/utils/fmdxBands.ts';

let fails = 0, passes = 0;
function ok(what: string, cond: boolean, detail = '') {
  if (cond) { passes++; return; }
  fails++;
  console.error(`FAIL ${what}${detail ? `\n   ${detail}` : ''}`);
}
const ev = (p: Partial<FmdxAmEvidence>): FmdxAmEvidence =>
  ({ limitKnown: false, limit: null, device: '', learned: null, liveAm: false, ...p });
const js = (x: unknown) => JSON.stringify(x);

// ── (1) the owner's limit ─────────────────────────────────────────────────────
{
  const r = fmdxAmReach(ev({ limitKnown: true, limit: { lo: 100_000, hi: 108_000_000 }, device: 'tef' }));
  ok('limit 0.1–108 on a TEF → AM 144 kHz–27 MHz (hardware bounds the limit)',
     !!r && r.source === 'limit' && r.range.lo === 144_000 && r.range.hi === 27_000_000, js(r));
  const r2 = fmdxAmReach(ev({ limitKnown: true, limit: { lo: 500_000, hi: 1_800_000 }, device: 'tef' }));
  ok('limit 0.5–1.8 → AM exactly 0.5–1.8', !!r2 && r2.range.lo === 500_000 && r2.range.hi === 1_800_000, js(r2));
  const r3 = fmdxAmReach(ev({ limitKnown: true, limit: { lo: 87_500_000, hi: 108_000_000 }, device: 'tef' }));
  ok('limit 87.5–108 on a TEF → NO AM (the server would drop it)', r3 === null, js(r3));
  const r4 = fmdxAmReach(ev({ limitKnown: true, limit: { lo: 65_000_000, hi: 108_000_000 }, device: 'tef',
                               learned: { lo: 999_000, hi: 999_000 } }));
  ok('limit 65–108 beats an OLD stored sighting', r4 === null, js(r4));
  const r5 = fmdxAmReach(ev({ limitKnown: true, limit: { lo: 65_000_000, hi: 108_000_000 }, device: 'tef',
                               learned: { lo: 999_000, hi: 999_000 }, liveAm: true }));
  ok('…but a sighting THIS session beats the limit (it changed)', !!r5 && r5.source === 'learned', js(r5));
}

// ── (2) learned ──────────────────────────────────────────────────────────────
{
  const r = fmdxAmReach(ev({ learned: { lo: 6_070_000, hi: 6_070_000 } }));
  ok('unknown limit + seen on 6070 → AM (learned), TEF reach', !!r && r.source === 'learned'
     && r.range.lo === 144_000 && r.range.hi === 27_000_000, js(r));
  const r2 = fmdxAmReach(ev({ limitKnown: true, device: 'sdr', learned: { lo: 28_500_000, hi: 28_500_000 } }));
  ok('an SDR seen on 28.5 MHz → reach stretched to cover it', !!r2 && r2.range.hi === 28_500_000, js(r2));
  ok('learnAm ignores FM', learnAm(null, 95_000_000) === null);
  const a = learnAm(null, 999_000);
  ok('learnAm starts a range', js(a) === js({ lo: 999_000, hi: 999_000 }));
  ok('learnAm widens', js(learnAm(a, 7_300_000)) === js({ lo: 999_000, hi: 7_300_000 }));
  ok('learnAm keeps the same object when inside', learnAm(a, 999_000) === a);
}

// ── (3) device ───────────────────────────────────────────────────────────────
{
  const t = fmdxAmReach(ev({ limitKnown: true, limit: null, device: 'tef' }));
  ok('TEF, no limit → AM by device', !!t && t.source === 'device' && js(t.range) === js(FMDX_AM_HW.tef), js(t));
  const x = fmdxAmReach(ev({ limitKnown: true, limit: null, device: 'xdr' }));
  ok('XDR, no limit → AM 100 kHz–30 MHz', !!x && js(x.range) === js(FMDX_AM_HW.xdr), js(x));
  ok('SDR, no limit → nothing until learned', fmdxAmReach(ev({ limitKnown: true, device: 'sdr' })) === null);
  ok('Si47xx, no limit → nothing until learned', fmdxAmReach(ev({ limitKnown: true, device: 'si47xx' })) === null);
  ok('TEF but limit UNKNOWN → nothing (device alone is not enough)',
     fmdxAmReach(ev({ limitKnown: false, device: 'tef' })) === null);
  ok('nothing known → nothing', fmdxAmReach(ev({})) === null);
}

// ── the index page (web/index.ejs, as rendered) ─────────────────────────────
{
  const page = (limit: boolean, dev = 'TEF668x') => `<div class="tuner-desc">
        <p>My <b>TEF</b> receiver</p>
        ${limit ? '<br><span class="text-small">Limit: <span class="color-4">0.144 MHz - 108 MHz</span></span><br>' : ''}
      </div>
      <div>
            <span class="">Device</span><br>
            <span class="text-small color-4">
              ${dev}



            </span>
          </div>`;
  const a = parseFmdxIndex(page(false));
  ok('index: TEF, no limit line → device tef, limit null', !!a && a.device === 'tef' && a.limit === null, js(a));
  const b = parseFmdxIndex(page(true, 'Sony XDR'));
  ok('index: XDR with limit 0.144–108', !!b && b.device === 'xdr' && b.limit?.lo === 144_000
     && b.limit?.hi === 108_000_000, js(b));
  ok('index: an unrecognised page → null (limit NOT known)', parseFmdxIndex('<html><body>502 Bad Gateway</body></html>') === null);
  ok('index: empty → null', parseFmdxIndex('') === null);
}

// ── bands, steps, clamp, readout ─────────────────────────────────────────────
{
  ok('band: 999 kHz is MW', fmdxBandOf(999_000) === 'mw');
  ok('band: 198 kHz (LW) is on the MW dial', fmdxBandOf(198_000) === 'mw');
  ok('band: 6.07 MHz is SW', fmdxBandOf(6_070_000) === 'sw');
  ok('band: 95 MHz is FM', fmdxBandOf(95_000_000) === 'fm');
  const tef = FMDX_AM_HW.tef;
  ok('MW dial on a TEF = 144–1710 kHz', js(amBandRange('mw', tef)) === js({ lo: 144_000, hi: 1_710_000 }));
  ok('SW dial on a TEF = 1.71–27 MHz', js(amBandRange('sw', tef)) === js({ lo: 1_710_000, hi: 27_000_000 }));
  ok('a MW-only limit has no SW dial', amBandRange('sw', { lo: 520_000, hi: 1_710_000 }) === null);
  ok('no AM → no MW dial', amBandRange('mw', null) === null);
  ok('MW step: Region 1 → 9 kHz', mwStepFor(1) === 9_000);
  ok('MW step: Region 2 → 10 kHz', mwStepFor(2) === 10_000);
  ok('MW step: Region 3 → 9 kHz', mwStepFor(3) === 9_000);
  ok('MW step: unknown → 9 kHz', mwStepFor(0) === 9_000);
  ok('SW default 5 kHz', amDefaultStep('sw', 2) === 5_000);
  ok('MW ladder offers 9 and 10', amSteps('mw').includes(9_000) && amSteps('mw').includes(10_000));
  const fm = { lo: 64_000_000, hi: 108_000_000 };
  ok('clamp: no AM → FM floor', clampToReach(999_000, fm, null) === 64_000_000);
  ok('clamp: AM kept', clampToReach(999_000, fm, tef) === 999_000);
  ok('clamp: 40 MHz → nearer edge (27 MHz)', clampToReach(40_000_000, fm, tef) === 27_000_000);
  ok('clamp: 60 MHz → nearer edge (64 MHz)', clampToReach(60_000_000, fm, tef) === 64_000_000);
  ok('clamp: SW drum past 27 MHz stops at 27', clampToReach(27_005_000, fm, tef) === 27_000_000);
  ok('readout MW', fmtFmdxFreq(999_000) === '999 kHz');
  ok('readout SW', fmtFmdxFreq(6_070_000) === '6.070 MHz');
  ok('readout FM', fmtFmdxFreq(95_000_000) === '95.0 MHz' && fmtFmdxFreq(95_050_000) === '95.050 MHz');
}

console.log(`test_fmdx_bands: ${passes} passed, ${fails} failed`);
if (fails) process.exit(1);
