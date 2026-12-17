/**
 * ★★★ 12-17 POTATO — STATE THAT RE-RENDERS ONLY WHILE SOMETHING SHOWS IT (Stuart: "the GAIN reading isnt even on the
 * screen all the time"). A live readout the server sends every second or two — the RX888's AGC gain, its status line —
 * is drawn only in the hardware panel, the map cards or the DAB window. As plain state, every change re-rendered the whole
 * 21k-line SDR screen and redrew every canvas on it, with all of those closed.
 *
 *   const [gain, setGain, gainGate] = useGatedState(-1);
 *   useEffect(() => gainGate(hwOpen), [hwOpen, gainGate]);
 *
 * The setter ALWAYS keeps the newest value; it schedules a render only while the gate is open. The value returned is the
 * newest one at every render — so anything else that renders the screen (and every callback built in it) sees it exactly
 * as before; opening the gate renders once with what arrived while it was shut. Same values, same timing while shown.
 */
import { useCallback, useRef, useState } from 'react';

/** [value, set, gate, get] — `get` reads the newest value at call time (for a callback that must never be a render behind). */
export function useGatedState<T>(init: T): [T, (v: T | ((p: T) => T)) => void, (open: boolean) => void, () => T] {
  const [, bump] = useState(0);
  const cur = useRef<T>(init);
  const open = useRef(false);
  const set = useCallback((v: T | ((p: T) => T)) => {
    const nv = typeof v === 'function' ? (v as (p: T) => T)(cur.current) : v;
    if (Object.is(nv, cur.current)) return;
    cur.current = nv;
    if (open.current) bump((n) => n + 1);
  }, []);
  const gate = useCallback((o: boolean) => {
    const was = open.current;
    open.current = o;
    if (o && !was) bump((n) => n + 1);   // what arrived while shut, shown now
  }, []);
  const get = useCallback(() => cur.current, []);
  return [cur.current, set, gate, get];
}
