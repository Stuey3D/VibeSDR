/**
 * listPages.ts — ★★★ THE LIVE MAP LISTS IN PAGES OF 100 (Stuart, 2026-11-30: "message limit was removed but aircraft still
 * limited to 300" · "maybe the list needs to have a page system" · "100 the last line is the pages").
 *
 * Every live list — aircraft, ships, NAVTEX, messages, stored sondes / VOR stations, the community map's — holds EVERY
 * item it has, and draws one PAGE of LIST_PAGE_ROWS rows of it. The LAST LINE of the list is the page bar:
 * ◀ · 1 2 3 … 9 · ▶ · "422 aircraft". The tab counts and the list chip say the true total. Shared by the web client
 * (web/client/src/mapChrome.ts, and so the community map's map-chrome.js) and the app (src/components/MapChrome.tsx).
 *
 * ★★ THE ORDER IS HELD OFF PAGE 1. A live list re-sorts every second (nearest, latest); on page 3 that would move aircraft
 *    between pages under the reader's eye. Leaving page 1 takes a SNAPSHOT of the order (the keys); while it is held:
 *      · rows already in it keep their places and take their new content (FL, distance, age);
 *      · a NEW item that sorts after the last held one is added at the end (an older MESSAGES page fetched from the
 *        server, a far aircraft) — nothing above it moves; any other new one is HELD (counted: "+12 new"), not drawn;
 *      · an item that has GONE keeps its place on the page being read (dimmed, its last row) and still counts on the pages
 *        before it, so the page never shifts; gone ones on later pages are dropped.
 *    The hold ends on page 1, a new sort / tab / filter (the context), or after LIST_HOLD_IDLE_MS untouched — then the
 *    list goes back to page 1, live (a person who walked away comes back to the top, not to a stale page).
 * ★ Bounded: the page is at most LIST_PAGE_ROWS rows (DOM / React Native views) whatever the total; the snapshot is the
 *   keys of the list (strings it already holds) and at most one page of remembered rows.
 * ★ A paged view's whole state is { page, held keys } — a different presentation (a "show all" scroll) would only drop the
 *   page slice.
 */

/** Rows a page draws — the 1 GB phones' bound (DOM nodes on the web, views in the app). */
export const LIST_PAGE_ROWS = 100;
/** Untouched this long off page 1, the list goes back to page 1 and is live again. */
export const LIST_HOLD_IDLE_MS = 120_000;

/** One line of a page: a current item (its index in the keys given) or a GONE one held in place (its last row). */
export type PageEntry<T> = { i: number; key: string; stale?: false } | { i: -1; key: string; stale: true; last: T };

export interface PageView<T> {
  entries: PageEntry<T>[];
  /** 1-based; may be pages + 1 while an older page is being fetched (`beyond`) */
  page: number;
  pages: number;
  /** items in the list now (the true count, not the held order's length) */
  total: number;
  /** the order is held (off page 1) */
  held: boolean;
  /** new items held back while the order is held */
  newN: number;
  /** the first row's number on this page (1-based) — 0 when the page is empty */
  from: number;
  to: number;
}

const n0 = (x: number) => Math.round(x).toLocaleString('en-GB');

export class ListPager<T = unknown> {
  page = 1;
  private held: string[] | null = null;
  private ctx = '';
  private touched = 0;
  /** the last rows drawn on this page, by key — a gone item's place keeps its last row */
  private shown = new Map<string, T>();
  /** the order the last view drew (held keys, phantoms included) — where a key is, for reveal() */
  private lastOrder: string[] = [];
  private want = '';
  private lastPages = 1;
  private lastBeyond = false;

  /** The list's context — its tab, sort and filter: a new one is a new list (page 1, live). */
  context(sig: string): boolean {
    if (sig === this.ctx) return false;
    this.ctx = sig; this.page = 1; this.held = null; this.shown.clear(); this.want = '';
    return true;
  }
  /** Go to a page (1-based). Page 1 is live; any other holds the order. */
  go(p: number, now: number): void {
    const max = this.lastPages + (this.lastBeyond ? 1 : 0);
    const to = Math.max(1, Math.min(max, Math.round(p) || 1));
    this.touched = now;
    if (to === this.page) return;
    this.page = to;
    this.shown.clear();
    if (to === 1) this.held = null;
  }
  /** Step a page (±1) — the pad's shoulders, PageUp / PageDown, left / right on a row. */
  step(d: number, now: number): boolean {
    const before = this.page;
    this.go(this.page + d, now);
    return this.page !== before;
  }
  /** The reader did something with the list (a scroll, a row pressed): the hold's idle clock starts again. */
  touch(now: number): void { this.touched = now; }
  /** Back to page 1, live. */
  release(): void { this.page = 1; this.held = null; this.shown.clear(); }
  /** Show the page this key is on (an item tapped on the map) — at the next view. */
  reveal(key: string): void { this.want = key; }
  /** Is this key on the page shown now? */
  onPage(key: string): boolean {
    const i = this.lastOrder.indexOf(key);
    return i >= 0 && Math.floor(i / LIST_PAGE_ROWS) + 1 === this.page;
  }
  get isHeld(): boolean { return !!this.held; }

  /**
   * The page now. `keys`: the list in its live order (every item). `rowOf(i)`: the row for the i-th (remembered for a
   * gone item's place). `beyond`: more is available past the end (MESSAGES' older pages on the server) — one page past
   * the last may be asked for.
   */
  view(keys: readonly string[], now: number, rowOf: (i: number) => T, beyond = false): PageView<T> {
    const P = LIST_PAGE_ROWS;
    if (this.page > 1 && this.touched && now - this.touched > LIST_HOLD_IDLE_MS) this.release();
    const idx = new Map<string, number>();
    keys.forEach((k, i) => { if (!idx.has(k)) idx.set(k, i); });
    // ★ a key to reveal: the page it is on (in the held order if it is in it, else the live order — the hold let go)
    if (this.want) {
      const k = this.want; this.want = '';
      if (idx.has(k)) {
        let at = this.held ? this.held.indexOf(k) : -1;
        if (at < 0) { this.held = null; at = idx.get(k)!; }
        const p = Math.floor(at / P) + 1;
        if (p !== this.page) { this.page = p; this.shown.clear(); }
        if (p === 1) this.held = null;
        this.touched = now;
      }
    }
    if (this.page > 1 && !this.held) this.held = keys.slice();
    const order: string[] = [];
    const entries: PageEntry<T>[] = [];
    let newN = 0;
    const start = (this.page - 1) * P;
    const take = (k: string, e: PageEntry<T> | null) => {
      const pos = order.length;
      order.push(k);
      if (pos >= start && pos < start + P && e) entries.push(e);
    };
    if (!this.held) {
      keys.forEach((k, i) => take(k, { i, key: k }));
    } else {
      const inHeld = new Set(this.held);
      let lastHeldLive = -1;
      for (const k of this.held) {
        const i = idx.get(k);
        if (i !== undefined) { if (i > lastHeldLive) lastHeldLive = i; take(k, { i, key: k }); continue; }
        // ★ gone: before the page it still counts (the page never shifts); on the page its last row, dimmed; after it, dropped
        const pos = order.length;
        if (pos < start) { order.push(k); continue; }
        if (pos < start + P) { const last = this.shown.get(k); if (last !== undefined) take(k, { i: -1, key: k, stale: true, last }); }
      }
      // ★ new ones that sort after the last held one go at the end (older pages, far aircraft); the rest are held back
      keys.forEach((k, i) => {
        if (inHeld.has(k)) return;
        if (i > lastHeldLive) take(k, { i, key: k }); else newN++;
      });
      this.held = order.slice();
    }
    const pages = Math.max(1, Math.ceil(order.length / P));
    this.lastPages = pages; this.lastBeyond = beyond;
    if (this.page > pages + (beyond ? 1 : 0)) {   // ★ the list shrank under the page (a filter, items aged out): its last page
      this.page = pages; if (pages === 1) this.held = null;
      this.shown.clear();
      return this.view(keys, now, rowOf, beyond);
    }
    this.lastOrder = order;
    const shown = new Map<string, T>();
    for (const e of entries) shown.set(e.key, e.stale ? e.last : rowOf(e.i));
    this.shown = shown;
    const from = entries.length ? start + 1 : 0;
    return { entries, page: this.page, pages, total: keys.length, held: !!this.held, newN, from, to: entries.length ? start + entries.length : 0 };
  }
  /** The row remembered for an entry (a gone one's last, or the current row). */
  rowFor(e: PageEntry<T>, rowOf: (i: number) => T): T { return e.stale ? e.last : rowOf(e.i); }
}

/** The page bar's numbers: every page up to 7, else 1 … p−1 p p+1 … N (null = an ellipsis). */
export function pageBarItems(page: number, pages: number): Array<number | null> {
  if (pages <= 7) return Array.from({ length: pages }, (_, i) => i + 1);
  const out: Array<number | null> = [1];
  const a = Math.max(2, Math.min(page - 1, pages - 4)), b = Math.min(pages - 1, Math.max(page + 1, 5));
  if (a > 2) out.push(null);
  for (let p = a; p <= b; p++) out.push(p);
  if (b < pages - 1) out.push(null);
  out.push(pages);
  return out;
}

/** The total at the bar's end: "422 aircraft" (the noun as the list names its items). */
export function pageTotalWords(total: number, noun: string): string {
  return `${n0(total)} ${noun}`;
}
/** The quiet words beside it while the order is held: "order held" · "order held · 12 new on page 1". */
export function pageHeldWords(v: { held: boolean; newN: number }): string {
  if (!v.held) return '';
  return v.newN > 0 ? `order held · ${n0(v.newN)} new on page 1` : 'order held';
}
/** The words a screen reader hears for the bar: "Page 3 of 9, rows 201 to 300 of 822 aircraft". */
export function pageAriaWords(v: { page: number; pages: number; from: number; to: number; total: number }, noun: string): string {
  return v.from ? `Page ${v.page} of ${v.pages}, rows ${n0(v.from)} to ${n0(v.to)} of ${n0(v.total)} ${noun}` : `Page ${v.page} of ${v.pages}`;
}
