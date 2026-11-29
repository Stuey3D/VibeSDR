/**
 * page-budget.mjs — THE FIRST VISIT'S SIZE BUDGET (b100 page diet). Pure: build-web.mjs hands it what a first visit
 * downloads, scripts/test_page_budget.mjs proves it fires.
 *
 * ★★★ Stuart, 2026-11-29: "we need to do an audit of the actual web page for vibeserver so that it hasnt gotten too big and
 *     bloated again" — a diet in October got the first visit to ~190 KB and it had regrown ~5× without anybody noticing,
 *     because nothing measured it. Many hosts are old phones and Pi 2s on poor links, many listeners on weak connections
 *     and low-end phones. Now the build measures it every time and STOPS when it grows past the budget.
 *  ★ THE FIRST VISIT = the page + every script it loads before the radio runs (the entry and each chunk it imports
 *    statically — build-web's `eager`). Chunks fetched with import() on first use are not in it: that is the point.
 *  ★ BOTH ENCODINGS are checked: gzip is the one that matters most (a vibesdr.net quick tunnel passes gzip only), brotli is
 *    what an https browser gets.
 *  ★ Each file has a KEY that survives a rebuild (a content-hashed name does not): 'page', 'app', or 'chunk:<the source
 *    that is most of it>'. The budget keeps each file's size when it was set, so a failure names what grew and by how much.
 */

/** @typedef {{ key: string, name: string, raw: number, gz: number, br: number }} FirstVisitFile */
/** @typedef {{ gz: number, br: number, files: Record<string, { gz: number, br: number }> }} PageBudget */

const kb = (n) => (n / 1024).toFixed(1);
const signed = (n) => (n >= 0 ? '+' : '') + kb(n);

/** The first visit's totals. */
export function firstVisitTotals(files) {
  return files.reduce((t, f) => ({ raw: t.raw + f.raw, gz: t.gz + f.gz, br: t.br + f.br }), { raw: 0, gz: 0, br: 0 });
}

/**
 * Check `files` against `budget`. Returns { ok, total, lines } — `lines` is the report (always: the table; on a failure,
 * first the encodings over budget, then every file that grew against the size it had when the budget was set, or is new).
 * @param {FirstVisitFile[]} files @param {PageBudget} budget
 */
export function checkPageBudget(files, budget) {
  const total = firstVisitTotals(files);
  const over = [];
  if (total.gz > budget.gz) over.push(`gzip ${kb(total.gz)} KB > budget ${kb(budget.gz)} KB (${signed(total.gz - budget.gz)} KB)`);
  if (total.br > budget.br) over.push(`brotli ${kb(total.br)} KB > budget ${kb(budget.br)} KB (${signed(total.br - budget.br)} KB)`);
  const grew = [];
  for (const f of files) {
    const was = budget.files[f.key];
    if (!was) { grew.push(`${f.key} (${f.name}) is NEW in the first visit: ${kb(f.gz)} KB gz, ${kb(f.br)} KB br`); continue; }
    if (f.gz > was.gz + 102 || f.br > was.br + 102) {   // ★ more than 0.1 KB: compression jitter is not growth
      grew.push(`${f.key} (${f.name}) grew: gz ${kb(was.gz)} -> ${kb(f.gz)} KB (${signed(f.gz - was.gz)}), br ${kb(was.br)} -> ${kb(f.br)} KB (${signed(f.br - was.br)})`);
    }
  }
  const lines = [];
  if (over.length) {
    lines.push('first visit over its size budget:', ...over.map((l) => '   ' + l));
    lines.push(grew.length ? 'what grew (against the sizes when the budget was set):' : 'no file grew past its size when the budget was set (the budget itself is lower, or many small ones grew):');
    lines.push(...grew.map((l) => '   ' + l));
  }
  lines.push(`first visit: ${files.length} file(s), ${kb(total.raw)} KB raw, gz ${kb(total.gz)} KB of ${kb(budget.gz)}, br ${kb(total.br)} KB of ${kb(budget.br)}`);
  return { ok: over.length === 0, total, lines, grew };
}
