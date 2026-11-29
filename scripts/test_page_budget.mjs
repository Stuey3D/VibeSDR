// test_page_budget.mjs — b100 page diet (Stuart 11-29: "an audit of the actual web page … so that it hasnt gotten too big
// and bloated again"). Proves the FIRST VISIT budget (scripts/lib/page-budget.mjs, PAGE_BUDGET in scripts/build-web.mjs):
//   · an over-budget first visit FAILS and names the file that grew, by how much, and a file that is new;
//   · gzip and brotli are each held (one over is enough to fail);
//   · a first visit at the budget passes;
//   · THE REAL BUILD passes: web/dist/first-visit.json (written by node scripts/build-web.mjs) against the budget it was
//     built with — and that budget is the one in build-web.mjs now (a stale web/dist says so rather than passing).
//   · build-web.mjs really exits non-zero over budget, and VIBE_PAGE_BUDGET_OVERRIDE is documented there.
// Fast (no build): node scripts/test_page_budget.mjs
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { checkPageBudget } from './lib/page-budget.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
let pass = 0, fail = 0;
const ok = (c, what) => { if (c) { pass++; console.log(`  \x1b[32mok\x1b[0m   ${what}`); } else { fail++; console.log(`  \x1b[31mFAIL\x1b[0m ${what}`); } };

const budget = { gz: 300_000, br: 250_000, files: { page: { gz: 60_000, br: 50_000 }, app: { gz: 200_000, br: 160_000 } } };
const at = [{ key: 'page', name: 'vibesdr.html', raw: 240_000, gz: 60_000, br: 50_000 },
            { key: 'app', name: 'app-AAAA.js', raw: 900_000, gz: 200_000, br: 160_000 }];
{
  const v = checkPageBudget(at, budget);
  ok(v.ok, 'a first visit under its budget passes');
  ok(v.lines.some((l) => /gz 253\.9 KB of 293\.0/.test(l)), 'the report gives the gz total against the budget');
}
{
  const grown = [at[0], { ...at[1], name: 'app-BBBB.js', gz: 260_000, br: 190_000 }];
  const v = checkPageBudget(grown, budget);
  ok(!v.ok, 'an over-budget first visit FAILS');
  ok(v.lines.some((l) => /gzip .* > budget/.test(l)), '… saying gzip is over');
  ok(v.grew.some((l) => l.startsWith('app (app-BBBB.js) grew') && l.includes('(+58.6)')), '… naming the file that grew and by how much (+58.6 KB gz)');
  ok(!v.grew.some((l) => l.startsWith('page')), '… and not the file that did not');
}
{
  const brOnly = [at[0], { ...at[1], br: 210_000 }];
  const v = checkPageBudget(brOnly, budget);
  ok(!v.ok && v.lines.some((l) => /brotli .* > budget/.test(l)) && !v.lines.some((l) => /gzip .* > budget/.test(l)), 'brotli alone over budget fails too');
}
{
  const added = [...at, { key: 'chunk:web/client/src/mapChrome.ts', name: 'c-XYZ.js', raw: 180_000, gz: 50_000, br: 40_000 }];
  const v = checkPageBudget(added, budget);
  ok(!v.ok && v.grew.some((l) => l.startsWith('chunk:web/client/src/mapChrome.ts (c-XYZ.js) is NEW')), 'a chunk that became eager is named as NEW');
}
{
  const jitter = [at[0], { ...at[1], gz: 200_050 }];
  ok(checkPageBudget(jitter, budget).grew.length === 0, 'compression jitter (≤ 0.1 KB) is not called growth');
}

// ── the real build ──
const src = fs.readFileSync(path.join(root, 'scripts/build-web.mjs'), 'utf8');
ok(/process\.exit\(1\)/.test(src.slice(src.indexOf('checkPageBudget(first'))), 'build-web.mjs exits non-zero when the budget check fails');
ok(src.includes("VIBE_PAGE_BUDGET_OVERRIDE === '1'") && /EMERGENCY ONLY: VIBE_PAGE_BUDGET_OVERRIDE=1/.test(src), 'the override env var is checked and documented beside PAGE_BUDGET');
const m = /const PAGE_BUDGET = \{[^]*?\n  gz: (\d+), br: (\d+),/.exec(src);
ok(!!m, 'PAGE_BUDGET is one constant in build-web.mjs');
const fv = path.join(root, 'web/dist/first-visit.json');
if (!fs.existsSync(fv)) {
  console.log('   not run — the real build: no web/dist/first-visit.json (run node scripts/build-web.mjs)');
} else {
  const j = JSON.parse(fs.readFileSync(fv, 'utf8'));
  ok(m && j.budget.gz === +m[1] && j.budget.br === +m[2], 'web/dist was built with the budget build-web.mjs has now (else rebuild)');
  const v = checkPageBudget(j.files, j.budget);
  for (const l of v.lines) console.log('       ' + l);
  ok(v.ok, 'THE REAL BUILD\'s first visit is within its budget');
  ok(j.files[0].key === 'page' && j.files.some((f) => f.key === 'app'), '… and it counts the page and the entry script');
}
console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
