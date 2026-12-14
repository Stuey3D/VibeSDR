/**
 * ★★ 12-14 A LIVE READOUT'S REFRESH in the app's gallery (the web's web/client/src/lazy/livePoll.ts, the same rule):
 * the PSK REPORTER tab's "currently sending" and AMATEUR SPOTS' "decoding now". Asked at once, then every `everyMs` at
 * most, ONLY while `alive` (the tab shows, the gallery is open, no item over it) and the app is in front — in the
 * background nothing is asked until it comes back (and the floor holds across that). Straight to the server.
 * Returns the last answer: undefined = not asked yet, null = asked and nothing came (a failure or no answer).
 */
import { useEffect, useRef, useState } from 'react';
import { AppState } from 'react-native';

export function useLivePoll<T>(get: () => Promise<T | null>, alive: boolean, everyMs: number, key = ''): T | null | undefined {
  const [val, setVal] = useState<T | null | undefined>(undefined);
  const getRef = useRef(get); getRef.current = get;
  useEffect(() => { setVal(undefined); }, [key]);
  useEffect(() => {
    if (!alive) return;
    const every = Math.max(1000, everyMs);
    let stopped = false, busy = false, last = 0;
    let timer: ReturnType<typeof setTimeout> | null = null;
    const tick = async () => {
      timer = null;
      if (stopped || AppState.currentState !== 'active') return;   // ★ back in front → onState
      busy = true; last = Date.now();
      const j = await getRef.current().catch(() => null);
      busy = false;
      if (stopped) return;
      setVal(j);
      if (AppState.currentState === 'active') timer = setTimeout(() => { void tick(); }, every);
    };
    const sub = AppState.addEventListener('change', (st) => {
      if (stopped || st !== 'active' || timer || busy) return;
      timer = setTimeout(() => { void tick(); }, Math.max(0, every - (Date.now() - last)));
    });
    void tick();
    return () => { stopped = true; if (timer) clearTimeout(timer); sub.remove(); };
  }, [alive, everyMs, key]);
  return val;
}
