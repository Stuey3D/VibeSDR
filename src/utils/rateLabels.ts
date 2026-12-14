/**
 * ★★ 12-14 THE SAMPLE-RATE PICKER'S WORDS, one copy for the web page (main.ts, SDR HARDWARE) and the app
 * (LocalHardwarePanel) — each a fact about ONE radio, so each is branched on the driver (AGENTS.md: a control or a
 * caveat that only holds on one radio is drawn only for that radio).
 *  • An RTL-SDR cannot sustain more than 2.4 MS/s over USB: above it the dongle drops samples silently — RTL ONLY. Every
 *    other radio the server offers a rate for runs it (the server leaves out what a radio cannot sustain). An older server
 *    that names no driver is a dongle (the only radio it served).
 *  • An RSP trades resolution for bandwidth in its converter (RSP1A specs): 14-bit to 6.048 MS/s, 12-bit to 8.064, 10-bit
 *    to 9.216, 8-bit above — the most consequential thing about the choice there. RSP ONLY (an RTL is 8-bit at every rate).
 *  • An RX888's ADC takes 64.8 MS/s REAL; the front end hands on 32.4 MS/s COMPLEX for the same 0–32.4 MHz — said both
 *    ways (Stuart 11-30: "32.4msps i thought it was running 64").
 * Pure: no DOM, no React (scripts/test_rate_labels.ts).
 */
export const RTL_SAFE_RATE = 2_400_000;

/** "2.4", "8", "10.66" — MS/s without trailing zeros (the web's own format). */
export function msps(hz: number): string {
  return (hz / 1e6).toFixed(3).replace(/0+$/, '').replace(/\.$/, '');
}
/** The dongle's caveat applies: an RTL (or a driver-less older server) above 2.4 MS/s. */
export function rateMayDrop(driver: string | null | undefined, rate: number): boolean {
  return (driver || 'rtl') === 'rtl' && rate > RTL_SAFE_RATE;
}
/** An RSP's converter resolution at this rate; 0 = not an RSP (say nothing). */
export function rspAdcBits(driver: string | null | undefined, rate: number): number {
  if (driver !== 'sdrplay') return 0;
  return rate <= 6_048_000 ? 14 : rate <= 8_064_000 ? 12 : rate <= 9_216_000 ? 10 : 8;
}
/** The picker's suffix for a rate: " (may drop samples)" on a dongle, " — 12-bit ADC" on an RSP, else "". */
export function rateSuffix(driver: string | null | undefined, rate: number): string {
  if (rateMayDrop(driver, rate)) return ' (may drop samples)';
  const bits = rspAdcBits(driver, rate);
  return bits ? ` — ${bits}-bit ADC` : '';
}
/** A rate the server set (pinned / the owner's), in words: an RX888 says the ADC and the IQ rate and the span. */
export function pinnedRateText(driver: string | null | undefined, iqRate: number): string {
  if (!(iqRate > 0)) return 'Set by the server.';
  return `${rateText(driver, iqRate)} — set by the server.`;
}
/** A rate in words, no "set by": an RX888 as "ADC 64.8 MS/s → IQ 32.4 MS/s (0 – 32.4 MHz)", any other radio "2.4 MS/s". */
export function rateText(driver: string | null | undefined, iqRate: number): string {
  return driver === 'rx888'
    ? `ADC ${msps(iqRate * 2)} MS/s → IQ ${msps(iqRate)} MS/s (0 – ${msps(iqRate)} MHz)`
    : `${msps(iqRate)} MS/s`;
}
