// marqueeClock.ts — ★★★ ONE CLOCK FOR EVERY SCROLLING LINE (Stuart 12-20, the Moto G35 on the B210's 30-station list).
//
// Each line was a Reanimated withRepeat: every over-long one ran on every display frame — in view or not, whatever the FRAME RATE cap —
// so DAB redrew the whole window 60 times a second under a 30 lock (window drawing 38 % of a core, main thread 26 %, against 19 and 7
// on an ordinary radio). Now one frame callback advances `marqueeNow` on the frames marqueeRuns allows, and a line is a function of it.
// No line overrunning = the callback is off.
import { useEffect } from 'react';
import { makeMutable, useFrameCallback } from 'react-native-reanimated';
import { marqueeRuns } from '../utils/marqueeHold';
import { uiFrameCapHz } from './uiCadence';

/** ms the scrolling text has run (only ever advances; a long pause counts as 100 ms). */
export const marqueeNow = makeMutable(0);
const last = makeMutable(0);

type Beat = { gpuShown?(): [number, number, number, number?] };
const beat = makeMutable<{ e: Beat | null }>({ e: null });
let holder: Beat | null = null;
/** The renderer whose frames the text keeps to. Returns its undo. */
export function setMarqueeBeat(e: Beat): () => void {
  holder = e; beat.value = { e };
  return () => { if (holder === e) { holder = null; beat.value = { e: null }; } };
}

let moving = 0;
const wake = new Set<(on: boolean) => void>();
/** A line that overruns its box starts / stops needing the clock. */
export function marqueeMoving(on: boolean): void {
  const was = moving > 0;
  moving = Math.max(0, moving + (on ? 1 : -1));
  if (was !== moving > 0) wake.forEach((f) => f(moving > 0));
}

/** Runs the clock while mounted and any line moves. Draws nothing. */
export function MarqueeClock(): null {
  const frame = useFrameCallback((f) => {
    'worklet';
    const ts = f.timestamp;
    const trace = beat.value.e?.gpuShown?.()[3] ?? 0;
    if (!marqueeRuns(ts, last.value, uiFrameCapHz.value, trace)) return;
    marqueeNow.value += last.value > 0 ? Math.min(100, Math.max(0, ts - last.value)) : 16;
    last.value = ts;
  }, false);
  useEffect(() => {
    const f = (on: boolean) => frame.setActive(on);
    wake.add(f); f(moving > 0);
    return () => { wake.delete(f); frame.setActive(false); };
  }, [frame]);
  return null;
}
