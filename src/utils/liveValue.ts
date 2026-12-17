/**
 * ★★★ 12-17 POTATO — A VALUE ONLY ITS OWN LEAF WATCHES. A readout that changes on its own (the lightning badge's rate and
 * seconds-ago) is held here, with one identity for the life of the screen; the parent passes the HOLDER down, never the
 * value, so a change re-renders only the small component that draws it (useLive) — not the 21k-line SDR screen and every
 * canvas on it.
 */
import { useSyncExternalStore } from 'react';

export interface LiveValue<T> {
  get(): T;
  set(v: T): void;
  subscribe(f: () => void): () => void;
}

export function makeLive<T>(init: T, same: (a: T, b: T) => boolean = Object.is): LiveValue<T> {
  let v = init;
  const subs = new Set<() => void>();
  return {
    get: () => v,
    set: (n: T) => { if (same(v, n)) return; v = n; subs.forEach((f) => f()); },
    subscribe: (f: () => void) => { subs.add(f); return () => { subs.delete(f); }; },
  };
}

/** The holder's value, re-rendering this component (only) when it changes. A null holder reads `fallback`. */
export function useLive<T>(l: LiveValue<T> | null | undefined, fallback: T): T {
  return useSyncExternalStore(
    (f) => (l ? l.subscribe(f) : () => {}),
    () => (l ? l.get() : fallback),
  );
}

/** A PRIMITIVE drawn from the holder (e.g. "is there a value?") — re-renders this component only when THAT changes. */
export function useLiveSelect<T, R extends string | number | boolean | null>(l: LiveValue<T> | null | undefined, sel: (v: T | null) => R): R {
  return useSyncExternalStore(
    (f) => (l ? l.subscribe(f) : () => {}),
    () => sel(l ? l.get() : null),
  );
}
