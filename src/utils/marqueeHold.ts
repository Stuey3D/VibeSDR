// marqueeHold.ts — ★★★ A SCROLLING LINE WHOSE NUMBER TICKS KEEPS SCROLLING (Stuart 12-20: the DAB transmitter lines "scroll a few
// characters then snap back like it was only given 1 second to scroll its entire line"). Each ends in a live dB figure, so its
// text was new every second and every new text began the sweep again. The same words with other digits are the same line.

/** The text with its figures blanked: runs of digits, the figure / plain spaces that pad them, signs and decimal points. */
export function marqueeShape(text: string): string {
  return text.replace(/[\s\u2007]*[+\-−]?\d+(?:[.,]\d+)*/g, '#');
}

/** True = leave the sweep that is running alone. `over` = how far each text overruns its box (dp). */
export function marqueeHold(prev: { shape: string; over: number } | null, shape: string, over: number): boolean {
  return !!prev && prev.shape === shape && over > 4 && prev.over > 4 && Math.abs(prev.over - over) <= 24;
}

/** Where a line is after `el` ms of its sweep: hold 1.2 s, across, hold, back, hold … `over` = how far it overruns (dp); ~36 dp/s. */
export function marqueeAt(el: number, over: number): number {
  'worklet';
  const ms = Math.max(1500, over * 28), hold = 1200;
  const t = el % (2 * (hold + ms));
  if (t < hold) return 0;
  if (t < hold + ms) return -over * (t - hold) / ms;
  if (t < 2 * hold + ms) return -over;
  return -over * (1 - (t - 2 * hold - ms) / ms);
}

/**
 * ★★★ DOES THE TEXT MOVE ON THIS DISPLAY FRAME? Never faster than the FRAME RATE cap (60 at most: 36 dp/s needs no more), and on the
 * frames the spectrum trace draws on: at a 30 cap each draws on every other frame, and on OPPOSITE ones the window is still redrawn
 * 60 times a second (Moto G35 12-20: 60.5 under a 30 lock). `last` = the text's own last frame, `trace` = the trace's (0 = none), ms.
 */
export function marqueeRuns(ts: number, last: number, capHz: number, trace: number): boolean {
  'worklet';
  const every = 1000 / (capHz > 0 ? Math.min(60, capHz) : 60);
  if (last > 0 && ts - last < 0.75 * every) return false;
  // the trace drew less than its interval ago (its own rule: the interval less 2 ms): the text waits for its next frame with it.
  // No cap = the trace draws on every frame, so any frame will do. A trace that has stopped is not waited for.
  const since = ts - trace;
  if (capHz > 0 && trace > 0 && since >= 2 && since < every - 2) return false;
  return true;
}
