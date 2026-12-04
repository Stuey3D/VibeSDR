/**
 * lazy/lazyModule.ts — ONE shape for a feature whose code is fetched the first time it is used (b100 page diet, Stuart
 * 11-29: a FernSDR-class first visit "so that poor internet connections and low end devices can handle it").
 *
 *   const sat = lazyModule(() => import('../satellites'));
 *   sat.now()     the module if it is in, else null — for a caller that must answer NOW (an event, a draw)
 *   sat.load()    fetch it, once; a failed fetch (a link that dropped) is forgotten, so the next call tries again
 *   sat.when(f)   f now if it is in, else once it lands — a key pressed before the chunk arrived still does its job
 *                 (never a dead key); a failure says so on the console, runs `failed` (a caller's own "asked" flag back)
 *                 and leaves the key working for another press
 *   sat.need(redo) the module if it is in; else null, and `redo` runs once it lands (b101 web trim) — for a draw that is
 *                 called often (every report, every status line): one fetch, ONE pending redo per function however many
 *                 times it is asked, and a failure clears it so the next call asks again
 *
 * ★★ The chunk is served like every other /vs/ file (build-web.mjs registers every esbuild output in vibe_web_page.h), from
 *    the page's own server — a vibesdr.net page's chunk URLs resolve against the module's own URL (the tunnel host, never
 *    the Worker: index.html's loader and origin.ts assetOrigin).
 */
export interface LazyModule<T> {
  now(): T | null;
  load(): Promise<T>;
  when(f: (m: T) => void, failed?: () => void): void;
  need(redo: () => void): T | null;
}
/* ★★ b100 A WAIT IS SAID, NEVER SILENT (the diet's own report: on a slow link the first press of a map key or SATELLITE waited
 *  for its download with nothing on screen — a key that looks dead; AGENTS.md / "never a dead button"). The page registers how
 *  to say it (main.ts: its pill); a fetch still going after LAZY_NOTICE_MS says "Loading the map…", clears when it lands, and a
 *  failure says to press again. A fast link never sees it. */
export const LAZY_NOTICE_MS = 350;
let notice: ((text: string | null) => void) | null = null;
export function setLazyNotice(f: ((text: string | null) => void) | null): void { notice = f; }
/** Say a wait for `what` if `p` takes longer than LAZY_NOTICE_MS (any fetch — a lazy module or a data table). */
export function lazyNotice<T>(what: string, p: Promise<T>): Promise<T> {
  let shown = false;
  const t = setTimeout(() => { shown = true; notice?.(`Loading ${what}\u2026`); }, LAZY_NOTICE_MS);
  p.then(() => { clearTimeout(t); if (shown) notice?.(null); },
         () => { clearTimeout(t); notice?.(`${what.charAt(0).toUpperCase() + what.slice(1)} did not load \u2014 press again`); });
  return p;
}
export function lazyModule<T>(fetch: () => Promise<T>, what = 'a feature'): LazyModule<T> {
  let mod: T | null = null;
  let loading: Promise<T> | null = null;
  const load = () => loading ??= lazyNotice(what, fetch()).then((m) => (mod = m), (e) => { loading = null; throw e; });
  const pending = new Set<() => void>();
  return {
    now: () => mod,
    load,
    need(redo) {
      if (mod) return mod;
      if (!pending.has(redo)) {
        pending.add(redo);
        load().then(() => { pending.delete(redo); redo(); },
                    (e) => { pending.delete(redo); console.warn(`${what} did not load — it will be asked for again`, e); });
      }
      return null;
    },
    when(f, failed) {
      if (mod) { f(mod); return; }
      load().then(f, (e) => { console.warn(`${what} did not load — try again`, e); failed?.(); });
    },
  };
}
