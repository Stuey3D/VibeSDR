/**
 * renderTrace.ts — ★ 12-17 WHICH STATE RE-RENDERS SDRScreen (Stuart: the client must run on potato hardware; the Mac's
 * JS profile at rest found ~57 % of its JS re-rendering this one 21k-line screen, about once a second, cause unknown).
 *
 * SDRScreen's useState goes through useTrackedState: the hook's index (its order in the render — the same order every
 * render, as React requires) and a setter wrapped ONCE per hook (a WeakMap on React's own setter, so its identity stays
 * stable and no effect or memo sees a change). Off, the wrapper only passes the call on. On — vibesdr://dev/renders?s=20
 * (useDeepLinks) — it counts each setter's calls and the screen's renders for `s` seconds and writes
 * Documents/renders.json: { seconds, renders, setters: { "<hook index>": calls } }. The index maps to the n-th
 * `useState(` in SDRScreen's body (scripts: count them in order).
 */
import { useState as useStateRaw, type Dispatch, type SetStateAction } from 'react';

let on = false;
let ix = 0;
let renders = 0;
const counts = new Map<number, number>();
const wrapped = new WeakMap<object, { i: number; f: unknown }>();

/** First thing in SDRScreen's body: the hook order restarts. */
export function renderTraceBegin(): void { ix = 0; if (on) renders++; }

export function useTrackedState<S>(init: S | (() => S)): [S, Dispatch<SetStateAction<S>>] {
  const i = ix++;
  const [v, set] = useStateRaw(init);
  let w = wrapped.get(set);
  if (!w) {
    const f: Dispatch<SetStateAction<S>> = (x) => { if (on) counts.set(i, (counts.get(i) ?? 0) + 1); set(x); };
    w = { i, f };
    wrapped.set(set, w);
  }
  return [v, w.f as Dispatch<SetStateAction<S>>];
}

/** Count for `seconds`, then hand the result to `done`. */
export function renderTraceRun(seconds: number, done: (json: string) => void): void {
  counts.clear(); renders = 0; on = true;
  setTimeout(() => {
    on = false;
    const setters: Record<string, number> = {};
    for (const [k, n] of [...counts.entries()].sort((a, b) => b[1] - a[1])) setters[String(k)] = n;
    done(JSON.stringify({ seconds, renders, setters }));
  }, seconds * 1000);
}
