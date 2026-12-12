/**
 * ★★ 12-11 FINE BY SPEED for controller WHEELS (src/utils/fineBySpeed.ts has the rule, the thresholds and the gate): a wheel
 * or knob on the 'tune' target turned slowly steps a tenth of the step. Its own file so the web page's first visit carries
 * only the gate (gamepad.ts) — this rides in with the lazily loaded controllers layer. Tested by scripts/test_fine_by_speed.ts.
 */
import { FineGate, type FineSens } from '../fineBySpeed.ts';   // ★ .ts: node scripts/test_fine_by_speed.ts loads this file directly

/** A pause this long and the next click starts a fresh turn. */
export const DETENT_PAUSE_MS = 1500;
/** ★ A wheel's detent rate, from the time between its steps. The first detent after a pause is slow by definition (a
 *  lone click is a fine step); a burst (n > 1 in one message) counts all its detents. */
export class DetentRate {
  rate = 0;
  private last: number | null = null;
  reset() { this.rate = 0; this.last = null; }
  feed(n: number, now: number): number {
    const gap = this.last === null ? Infinity : now - this.last;
    this.last = now;
    if (gap > DETENT_PAUSE_MS) { this.rate = 0; return 0; }
    const inst = Math.max(1, Math.abs(n)) * 1000 / Math.max(1, gap);
    this.rate = this.rate === 0 ? inst : (this.rate + inst) / 2;
    return this.rate;
  }
}

/** The encoder's whole decision: a step of the 'tune' target turned by a wheel / knob (not a button). */
export class EncoderFine {
  private rate = new DetentRate();
  private gate = new FineGate('encoder');
  feed(n: number, now: number, sens: FineSens): boolean {
    return this.gate.feed(this.rate.feed(n, now), sens);
  }
}

/** ★ A rule that TURNS the dial (an encoder, a knob, an axis) rather than pressing it: the ones fine-by-speed applies to —
 *  the controllers card shows SLOW WHEEL = FINE only when there is one (no dead control). */
export function tunesByTurning(b: { src: string; enc?: string; target: string }): boolean {
  if (b.target !== 'tune') return false;
  if (b.enc === 'button') return false;
  if (/^(btn|key|pc):/.test(b.src)) return false;
  if (b.src.startsWith('note:')) return b.enc === 'incdec' || b.enc === 'pulse';
  return true;
}
