/** ★★ 12-17 (potato) THE AM-SYNC READOUT, OUT OF THE SDR SCREEN'S STATE. The server reports the carrier lock once a
 *  second; as SDRScreen state each changed figure (SYNC +3.2 Hz → +3.3 Hz) re-rendered the whole screen. Here it is a
 *  tiny store: only its readers (ControlsBar's supplemental line, the AUDIO sheet's line) redraw. A report that changes
 *  nothing shown (amSyncSameShown) wakes nobody. */
import { useSyncExternalStore } from 'react';
import { amSyncSameShown, type AmSyncState } from './amSync';

let cur: AmSyncState | null = null;
const subs = new Set<() => void>();

export function setAmSyncShown(next: AmSyncState | null): void {
  if (amSyncSameShown(cur, next)) return;
  cur = next;
  subs.forEach((f) => f());
}
export function getAmSyncShown(): AmSyncState | null { return cur; }
const subscribe = (f: () => void) => { subs.add(f); return () => { subs.delete(f); }; };
/** ★★ 12-20 A yes/no (or word) read from it: re-renders its caller only when THAT changes — the bar asks "is the line up?", and
 *  only the line's own text follows the figure (the whole bar redrew once a second for SYNC +3.2 → +3.3). */
export function useAmSyncSelect<R extends string | boolean>(sel: (s: AmSyncState | null) => R): R {
  return useSyncExternalStore(subscribe, () => sel(cur), () => sel(cur));
}
export function useAmSyncShown(): AmSyncState | null { return useSyncExternalStore(subscribe, getAmSyncShown, getAmSyncShown); }
