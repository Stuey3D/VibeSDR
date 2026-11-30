/* test_list_pages.ts — the live map lists in pages of 100 (src/utils/listPages.ts; Stuart 2026-11-30 "100 the last line is
 * the pages"): every item reachable, the order held off page 1, new / gone items, reveal, the idle release, the bar. */
import { ListPager, LIST_PAGE_ROWS, LIST_HOLD_IDLE_MS, pageBarItems, pageTotalWords, pageHeldWords, pageAriaWords } from '../src/utils/listPages';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { if (c) { pass++; } else { fail++; console.log(`   FAIL ${what}`); } };
const eq = (a: unknown, b: unknown, what: string) => ok(JSON.stringify(a) === JSON.stringify(b), `${what}: ${JSON.stringify(a)} ≠ ${JSON.stringify(b)}`);

const keysOf = (n: number, p = 'k') => Array.from({ length: n }, (_, i) => `${p}${i}`);
const rowOf = (keys: string[]) => (i: number) => keys[i];

// ── 4,000 aircraft: 40 pages, every one reachable, 100 a page at most ──
{
  const pg = new ListPager<string>(); pg.context('aircraft|nearest');
  const keys = keysOf(4000);
  let v = pg.view(keys, 0, rowOf(keys));
  eq([v.page, v.pages, v.total, v.entries.length, v.from, v.to], [1, 40, 4000, 100, 1, 100], 'page 1 of 40');
  ok(!v.held, 'page 1 is live');
  const seen = new Set<string>();
  for (let p = 1; p <= v.pages; p++) { pg.go(p, 1000); v = pg.view(keys, 1000, rowOf(keys)); ok(v.entries.length <= LIST_PAGE_ROWS, `page ${p}: ≤ 100 rows`); v.entries.forEach((e) => seen.add(e.key)); }
  eq(seen.size, 4000, 'every one of 4,000 reached by paging');
  eq([v.page, v.from, v.to], [40, 3901, 4000], 'the last page');
  pg.go(99, 1000); eq(pg.page, 40, 'past the end: the last page');
  pg.go(0, 1000); eq(pg.page, 1, 'before the start: page 1');
}

// ── the order held off page 1 ──
{
  const pg = new ListPager<string>(); pg.context('a');
  let keys = keysOf(300);
  pg.view(keys, 0, rowOf(keys));
  pg.go(2, 10);
  let v = pg.view(keys, 10, rowOf(keys));
  eq(v.entries[0].key, 'k100', 'page 2 starts at row 101');
  ok(v.held, 'page 2: the order held');
  // the live order reverses (a re-sort): page 2 keeps its rows
  keys = keys.slice().reverse();
  v = pg.view(keys, 20, rowOf(keys));
  eq([v.entries[0].key, v.entries[99].key], ['k100', 'k199'], 'a re-sort does not move rows between pages');
  eq(v.entries[0].stale ? '' : keys[v.entries[0].i], 'k100', '…and each row still reads its CURRENT content');
  // new ones: one sorting first (held back), one sorting last (added at the end)
  keys = ['new-first', ...keys, 'new-last'];
  // after the reverse, the last held key in live order is k0 (index 300) → new-last (301) sorts after it
  v = pg.view(keys, 30, rowOf(keys));
  eq(v.newN, 1, 'a new one sorting before the held ones is held back (counted)');
  eq(pageHeldWords(v), 'order held · 1 new on page 1', 'the quiet words');
  pg.go(4, 40); v = pg.view(keys, 40, rowOf(keys));
  eq(v.entries.at(-1)!.key, 'new-last', 'a new one sorting after the last held one is added at the end');
  // gone: one on the page read keeps its place (dimmed), one before it still counts
  pg.go(2, 50); v = pg.view(keys, 50, rowOf(keys));
  keys = keys.filter((k) => k !== 'k150' && k !== 'k5');
  v = pg.view(keys, 60, rowOf(keys));
  eq(v.entries[0].key, 'k100', 'an item gone from page 1 does not shift page 2');
  const e150 = v.entries[50];
  ok(e150.key === 'k150' && e150.stale === true && e150.last === 'k150', 'a gone one on this page keeps its place, dimmed, with its last row');
  eq(v.total, 300, 'the total is what is there now (300 + 2 new − 2 gone)');
  // page 1 releases
  pg.go(1, 70); v = pg.view(keys, 70, rowOf(keys));
  ok(!v.held && v.entries[0].key === 'new-first', 'page 1: live, the held-back one in');
}

// ── context: a new sort / tab is page 1, live ──
{
  const pg = new ListPager<string>(); pg.context('aircraft|nearest');
  const keys = keysOf(250); pg.view(keys, 0, rowOf(keys)); pg.go(3, 1); pg.view(keys, 1, rowOf(keys));
  ok(pg.context('aircraft|latest') && pg.page === 1 && !pg.isHeld, 'a new sort: page 1, live');
  ok(!pg.context('aircraft|latest'), 'the same context: nothing changes');
}

// ── idle: back to page 1 ──
{
  const pg = new ListPager<string>(); pg.context('a');
  const keys = keysOf(250); pg.view(keys, 0, rowOf(keys)); pg.go(2, 1000);
  let v = pg.view(keys, 1000 + LIST_HOLD_IDLE_MS - 1, rowOf(keys)); eq(v.page, 2, 'still page 2 just before the idle time');
  pg.touch(1000 + LIST_HOLD_IDLE_MS); v = pg.view(keys, 1000 + LIST_HOLD_IDLE_MS + 10, rowOf(keys)); eq(v.page, 2, 'a touch restarts the clock');
  v = pg.view(keys, 1000 + 2 * LIST_HOLD_IDLE_MS + 11, rowOf(keys)); ok(v.page === 1 && !v.held, 'untouched past the idle time: page 1, live');
}

// ── reveal: an item tapped on the map → its page ──
{
  const pg = new ListPager<string>(); pg.context('a');
  const keys = keysOf(1000); pg.view(keys, 0, rowOf(keys));
  pg.reveal('k734'); let v = pg.view(keys, 5, rowOf(keys));
  ok(v.page === 8 && v.entries.some((e) => e.key === 'k734') && pg.onPage('k734'), 'the page with k734 (8)');
  ok(v.held, '…held there');
  pg.reveal('k3'); v = pg.view(keys, 6, rowOf(keys)); ok(v.page === 1 && !v.held, 'k3 → page 1, live');
  pg.reveal('nope'); v = pg.view(keys, 7, rowOf(keys)); eq(v.page, 1, 'an unknown key: nothing moves');
}

// ── beyond: MESSAGES' older page on the server ──
{
  const pg = new ListPager<string>(); pg.context('m');
  let keys = keysOf(200); pg.view(keys, 0, rowOf(keys), true);
  pg.go(3, 1); let v = pg.view(keys, 1, rowOf(keys), true);
  ok(v.page === 3 && v.pages === 2 && v.entries.length === 0, 'one page past the last while older ones are fetched');
  keys = [...keys, ...keysOf(100, 'old')]; v = pg.view(keys, 2, rowOf(keys), true);
  ok(v.page === 3 && v.entries.length === 100 && v.entries[0].key === 'old0', 'the older page arrives at the end, under the page asked for');
  v = pg.view(keysOf(150), 3, rowOf(keysOf(150)), false);
  ok(v.page === 3 && v.entries.length === 100 && v.entries.every((e) => e.stale), 'items gone while held: the page read keeps them, dimmed');
  pg.release(); v = pg.view(keysOf(150), 4, rowOf(keysOf(150)), false); eq([v.page, v.pages], [1, 2], 'released: live, two pages');
}

// ── a short list, an empty one ──
{
  const pg = new ListPager<string>(); pg.context('s');
  let v = pg.view([], 0, () => ''); eq([v.page, v.pages, v.total, v.from], [1, 1, 0, 0], 'empty: page 1 of 1');
  v = pg.view(keysOf(7), 0, rowOf(keysOf(7))); eq([v.pages, v.entries.length], [1, 7], 'seven: one page');
}

// ── the bar ──
eq(pageBarItems(1, 1), [1], 'one page');
eq(pageBarItems(3, 5), [1, 2, 3, 4, 5], 'five pages: all');
eq(pageBarItems(1, 40), [1, 2, 3, 4, 5, null, 40], 'page 1 of 40');
eq(pageBarItems(20, 40), [1, null, 19, 20, 21, null, 40], 'page 20 of 40');
eq(pageBarItems(40, 40), [1, null, 36, 37, 38, 39, 40], 'page 40 of 40');
eq(pageTotalWords(4000, 'aircraft'), '4,000 aircraft', 'the total');
eq(pageAriaWords({ page: 3, pages: 9, from: 201, to: 300, total: 822 }, 'aircraft'), 'Page 3 of 9, rows 201 to 300 of 822 aircraft', 'the bar for a screen reader');

console.log(`list pages: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
