/* scripts/test_rate_labels.ts — src/utils/rateLabels.ts: each caveat only on its own radio (12-14). */
import { rateMayDrop, rspAdcBits, rateSuffix, pinnedRateText, rateText, msps } from '../src/utils/rateLabels';
let pass = 0, fail = 0;
const eq = (name: string, got: unknown, want: unknown) => {
  if (got === want) pass++; else { fail++; console.log(`FAIL ${name}: got ${JSON.stringify(got)} want ${JSON.stringify(want)}`); }
};
eq('msps 2.4', msps(2_400_000), '2.4');
eq('msps 8', msps(8_000_000), '8');
eq('msps 32.4', msps(32_400_000), '32.4');
// the dongle caveat: RTL (and a driver-less older server) only — the web's old `driver !== 'sdrplay'` bug
eq('rtl 3.2 drops', rateMayDrop('rtl', 3_200_000), true);
eq('rtl 2.4 fine', rateMayDrop('rtl', 2_400_000), false);
eq('no driver = rtl', rateMayDrop(undefined, 3_200_000), true);
eq('airspyhf never', rateMayDrop('airspyhf', 3_200_000), false);
eq('rx888 never', rateMayDrop('rx888', 32_400_000), false);
eq('sdrplay never', rateMayDrop('sdrplay', 8_000_000), false);
// RSP bits
eq('rsp 2M 14', rspAdcBits('sdrplay', 2_000_000), 14);
eq('rsp 6.048 14', rspAdcBits('sdrplay', 6_048_000), 14);
eq('rsp 8 12', rspAdcBits('sdrplay', 8_000_000), 12);
eq('rsp 9 10', rspAdcBits('sdrplay', 9_000_000), 10);
eq('rsp 10 8', rspAdcBits('sdrplay', 10_000_000), 8);
eq('rtl no bits', rspAdcBits('rtl', 2_000_000), 0);
eq('suffix rtl', rateSuffix('rtl', 3_200_000), ' (may drop samples)');
eq('suffix rsp', rateSuffix('sdrplay', 8_000_000), ' — 12-bit ADC');
eq('suffix hf+', rateSuffix('airspyhf', 912_000), '');
// RX888 ADC→IQ
eq('rx888 text', rateText('rx888', 32_400_000), 'ADC 64.8 MS/s → IQ 32.4 MS/s (0 – 32.4 MHz)');
eq('rtl text', rateText('rtl', 2_400_000), '2.4 MS/s');
eq('rx888 pinned', pinnedRateText('rx888', 32_400_000), 'ADC 64.8 MS/s → IQ 32.4 MS/s (0 – 32.4 MHz) — set by the server.');
eq('rsp pinned', pinnedRateText('sdrplay', 8_000_000), '8 MS/s — set by the server.');
eq('pinned none', pinnedRateText('rtl', 0), 'Set by the server.');
console.log(`${pass} passed, ${fail} failed`);
if (fail) process.exit(1);
