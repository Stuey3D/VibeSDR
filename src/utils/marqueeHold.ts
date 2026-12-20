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
