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
export function useAmSyncShown(): AmSyncState | null { return useSyncExternalStore(subscribe, getAmSyncShown, getAmSyncShown); }
