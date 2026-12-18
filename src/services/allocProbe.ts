/** ★ 12-17 TEST HOOK — WHO ALLOCATES (Stuart's Mac, the map open: Hermes allocated ~40 MB/s, 14 % busy). Each labelled
 *  block adds the bytes Hermes allocated while it ran (its own total, before → after; nested blocks count in both).
 *  Off: one boolean test per call. vibesdr://dev/alloc?s=N → Documents/alloc.json. */
import { useLayoutEffect, useMemo, type DependencyList } from 'react';

const g = globalThis as unknown as { __vibeJsProfile?: (cmd: string) => unknown };
let on = false;
const acc = new Map<string, { b: number; n: number }>();
export function allocNow(): number { const v = on ? g.__vibeJsProfile?.('alloc') : NaN; return typeof v === 'number' ? v : NaN; }
function add(label: string, a: number): void {
  if (!on || !Number.isFinite(a)) return;
  const b = allocNow();
  if (!(b >= a)) return;
  const e = acc.get(label);
  if (e) { e.b += b - a; e.n++; } else acc.set(label, { b: b - a, n: 1 });
}
export function allocProbe<T>(label: string, fn: () => T): T {
  if (!on) return fn();
  const a = allocNow();
  try { return fn(); } finally { add(label, a); }
}
/** useMemo whose factory is measured */
export function useMemoP<T>(label: string, fn: () => T, deps: DependencyList): T {
  // eslint-disable-next-line react-hooks/exhaustive-deps
  return useMemo(() => allocProbe(label, fn), deps);
}
/** call at the top of a component: its render + its subtree's render and commit, to its layout effect */
export function useRenderProbe(label: string): void {
  const a = on ? allocNow() : NaN;
  useLayoutEffect(() => { add(label, a); });
}
export function allocProbeRun(seconds: number, done: (out: unknown) => void): void {
  if (!g.__vibeJsProfile) return;
  acc.clear(); on = true;
  const t0 = allocNow();
  setTimeout(() => {
    const total = allocNow();
    on = false;
    const rows = [...acc].map(([k, v]) => ({ k, mb: Math.round(v.b / 1e4) / 100, n: v.n, kbEach: Math.round(v.b / v.n / 1e2) / 10 })).sort((x, y) => y.mb - x.mb);
    done({ seconds, totalMB: Math.round((total - t0) / 1e4) / 100, mbPerSec: Math.round((total - t0) / seconds / 1e4) / 100, rows });
  }, seconds * 1000);
}

