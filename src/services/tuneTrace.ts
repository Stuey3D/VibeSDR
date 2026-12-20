/**
 * tuneTrace.ts — ★ 12-18 TEST HOOK: the last 2 minutes of TUNING, in order, to the millisecond.
 *
 * Stuart 12-18 (7038, Air RX888, SAM on Radio Caroline 648): ZOOMED OUT, after FINE steps, the readout said 648 while the
 * radio stayed on 639 (once it stuck at 653, which no 9 kHz or FINE step from 648 can reach); zoomed in it is fine, and it
 * would not happen while OBS recorded — a race. Every step press, every tune handed to native, every frequency the server
 * reports (and whether it was adopted), every view sent: vibesdr://dev/tunetrace → Documents/tunetrace.json.
 * A push into an array while nobody reads it; nothing else. Remove with the other test hooks before a release.
 */
type Ev = { t: number; k: string } & Record<string, unknown>;
const KEEP_MS = 600_000;   // ★ 12-18 10 min (was 2): a repro told a few minutes late was already gone
const ring: Ev[] = [];
export function ttr(k: string, d: Record<string, unknown> = {}): void {
  const t = Date.now();
  ring.push({ t, k, ...d });
  while (ring.length && (t - ring[0].t > KEEP_MS || ring.length > 20000)) ring.shift();
}
export function tuneTraceJson(): string {
  const t0 = ring.length ? ring[0].t : Date.now();
  return '[\n' + ring.map((e) => JSON.stringify({ ...e, ms: e.t - t0 })).join(',\n') + '\n]';
}
