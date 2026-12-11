// test_rx888_status.ts — the RX888's AGC STATUS line, one rule for the web and the app (src/utils/rx888Status.ts), and the
// app's locked-range zoom-out (VibeServerWsClient.fitLocked, the web's spectrum.ts b273bebcc).
//   node --no-warnings scripts/test_rx888_status.ts
import { readFileSync } from 'node:fs';
import { rx888StatusLine } from '../src/utils/rx888Status.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };

const a = rx888StatusLine({ agc: 1, att: 0, vga: 23.1, rmsDbfs: -18.4, agcTarget: -18, peakDbfs: -3.2, ovrPerSec: 0, clipWinPerMin: 2, stableS: 40 }, null, 1000);
ok(a.text === 'VibeAGC · ATT −0.0 dB · VGA 23.1 dB · level -18.4 dBFS (target -18) · peak -3.2 dBFS · over-ranges 0/s, 2/min · last 40 s ago', `b101 line: "${a.text}"`);
ok(!a.amber, 'within the budget: not amber');
ok(rx888StatusLine({ agc: 1, clipWinPerMin: 18 }, null, 0).amber, '≥ 18 clipping windows a minute: amber');
const m = rx888StatusLine({ agc: 0, att: 10, vga: 5, clips: 1000 }, null, 0);
const o = rx888StatusLine({ agc: 0, att: 10, vga: 5, clips: 3000 }, m.mark, 1000);
ok(o.text.startsWith('MANUAL') && o.text.includes('over-ranges 2,000/s') && o.amber, 'an older server: the rate from the running total');
ok(rx888StatusLine({ usbDrops: 2, convDrops: 1 }, null, 0).text.endsWith(' · drops 3'), 'drops summed');

// ★★ b101 a USB 2 link: the reduced rate and its span come first on the line; a step-down is amber
const u2 = rx888StatusLine({ agc: 1, att: 0, vga: 20, linkLimited: true, adcRate: 16200000, stepped: false, clipWinPerMin: 0 }, null, 0);
ok(u2.text.startsWith('USB 2 · ADC 16.2 MS/s, 0–8.1 MHz · VibeAGC') && !u2.amber, `USB 2: "${u2.text.slice(0, 40)}…"`);
const st = rx888StatusLine({ agc: 1, linkLimited: true, adcRate: 8100000, stepped: true, clipWinPerMin: 0 }, null, 0);
ok(st.text.startsWith('USB 2 · ADC 8.1 MS/s, 0–4.05 MHz (stepped down) · ') && st.amber, 'stepped down: said, amber');
ok(!rx888StatusLine({ agc: 1, linkLimited: false, adcRate: 64800000 }, null, 0).text.startsWith('USB 2'), 'USB 3: no prefix');
// ★★ b101 rate-step: a CPU saver chosen on USB 3 (no "USB 2"), and the WARN half of the owner's choice (dropping)
const u3 = rx888StatusLine({ agc: 1, linkLimited: false, adcRate: 16200000, clipWinPerMin: 0 }, null, 0);
ok(u3.text.startsWith('ADC 16.2 MS/s, 0–8.1 MHz (CPU saver) · VibeAGC') && !u3.amber, `USB 3 CPU saver: "${u3.text.slice(0, 44)}…"`);
const dr = rx888StatusLine({ agc: 1, linkLimited: false, adcRate: 64800000, dropping: true, stepped: false, stepNote: 'It is losing samples at 64.8 MS/s', clipWinPerMin: 0 }, null, 0);
ok(dr.text.startsWith('LOSING SAMPLES · VibeAGC') && dr.amber && !dr.text.includes('stepped'), `warned, never called a step: "${dr.text.slice(0, 30)}…"`);
const d2 = rx888StatusLine({ agc: 1, linkLimited: true, adcRate: 16200000, dropping: true, stepNote: 'x', clipWinPerMin: 0 }, null, 0);
ok(d2.text.startsWith('USB 2 · ADC 16.2 MS/s, 0–8.1 MHz · LOSING SAMPLES · ') && d2.amber, 'USB 2 + warned: the span, then LOSING SAMPLES');
ok(!rx888StatusLine({ agc: 1, linkLimited: false, adcRate: 64800000 }, null, 0).amber, 'USB 3 full rate, clean: nothing said, not amber');
const web = readFileSync('web/client/src/main.ts', 'utf8');
ok(/rx888StatusLine\(rx, rx888ClipLast/.test(web), 'web: the SDR HARDWARE row draws the shared line');
const sdr = readFileSync('src/screens/SDRScreen.tsx', 'utf8');
ok(/rx888Status=\{radioCaps\?\.driver === 'rx888' \? rx888Line : null\}/.test(sdr), 'app: RX888 only');
const lhp = readFileSync('src/components/LocalHardwarePanel.tsx', 'utf8');
ok(/AGC STATUS/.test(lhp) && /p\.radio\?\.driver === 'rx888'/.test(lhp), 'app: the panel shows AGC STATUS on an RX888');

const ws = readFileSync('src/services/VibeServerWsClient.ts', 'utf8');
ok(/if \(span >= fs \* 0\.98\) return Math\.round\(this\.lockedCentreHz\);/.test(ws), 'app: fitLocked — a span covering the capture → the locked centre');
// ★★ 12-11 a narrower view stays inside the window (MW on the Air: half the screen was below 0 Hz) — run the rule itself
{
  const fit = (lc: number, fs: number, span: number, c: number) => {
    if (span >= fs * 0.98) return lc;
    const lo = lc - fs / 2 + span / 2, hi = lc + fs / 2 - span / 2;
    return lo <= hi ? Math.min(hi, Math.max(lo, c)) : c;
  };
  ok(/const lo = this\.lockedCentreHz - fs \/ 2 \+ span \/ 2, hi = this\.lockedCentreHz \+ fs \/ 2 - span \/ 2;/.test(ws)
     && /return lo <= hi \? Math\.min\(hi, Math\.max\(lo, centreHz\)\) : centreHz;/.test(ws), 'app: fitLocked clamps a narrower view inside the window');
  ok(fit(16.2e6, 32.4e6, 16.2e6, 648e3) === 8.1e6, 'MW one click in: 0–16.2 MHz, not −7.4 MHz');
  ok(fit(16.2e6, 32.4e6, 16.2e6, 10e6) === 10e6, 'mid-window: the dial stays centred');
  ok(fit(16.2e6, 32.4e6, 1e6, 29.9e6) === 31.9e6 || fit(16.2e6, 32.4e6, 1e6, 29.9e6) === 29.9e6, 'near the top: inside');
  ok(fit(16.2e6, 32.4e6, 32.4e6, 648e3) === 16.2e6, 'fully out: the whole window');
}
ok(/this\.fitLocked\(frequency, binBandwidth\)/.test(ws) && /const fit = this\.fitLocked\(msg\.centerFreq, msg\.binBandwidth\)/.test(ws),
   "app: zoom() and the server's view echo both go through it (the web's two places)");
ok(/this\.lockedCentreHz = Number\(msg\.lockedCentre\) > 0/.test(ws), 'app: the locked centre from hwinfo (0 = free-running, as before)');

console.log(`\ntest_rx888_status: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
