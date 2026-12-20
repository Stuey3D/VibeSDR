// oneSurface.ts — ★★ 12-20 ANDROID: THE TRACE AND THE WATERFALL ON ONE SURFACE, A TRIAL SWITCH. Off unless vibesdr://dev/onesurface?on=1 was
// opened in this run of the app (useDeepLinks); ?on=0 goes back, live. Measured on the Moto G35 with Stuart before it becomes the way.
let on = false;
const subs = new Set<() => void>();
export const oneSurface = {
  get: (): boolean => on,
  set: (v: boolean): void => { if (v !== on) { on = v; subs.forEach((f) => f()); } },
  subscribe: (f: () => void): (() => void) => { subs.add(f); return () => { subs.delete(f); }; },
};
