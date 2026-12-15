#!/usr/bin/env node
/* ══════════════════════════════════════════════════════════════════════════════════════════════
 * build-public.mjs — the directory's assets, MINIFIED, into dist-public/ (what the Worker serves).
 *
 *   node scripts/build-public.mjs        (wrangler runs it before every deploy / dev: wrangler.jsonc "build")
 *
 * ★★ Stuart 2026-12-09 ("may as well minify that whilst you are at it"): Cloudflare compresses the directory's pages but
 *    nothing minified them — index.html 280 KB went out as ~80 KB br, 35 KB br minified. public/ stays the ONLY copy
 *    anyone edits (its ★ notes are read there); dist-public/ is generated and git-ignored.
 *
 * WHAT IT TOUCHES, exactly — the same tools and limits as the server web client (scripts/build-web.mjs):
 *   • .html  → scripts/lib/shrink-html.mjs (comments, indentation, <style> through esbuild's CSS minifier; never inside a
 *              tag), then each inline <script> (no attributes) the same way as a .js.
 *   • .js    → esbuild's JS minifier, whitespace + syntax only: NO name is renamed (other scripts and pages call them).
 *              A file that is already minified (long lines: maplibre, pmtiles) is linked as it is.
 *   • .json  → re-serialised without whitespace (the same value).
 *   • .css   → esbuild's CSS minifier.
 *   • EVERYTHING ELSE (the 280 MB of map tiles, fonts, icons, _headers, .assetsignore) is HARD-LINKED: no copy, no space.
 * A file that fails to minify is linked unchanged and named — the deploy never breaks on one odd file.
 * ══════════════════════════════════════════════════════════════════════════════════════════════ */
import { readdirSync, statSync, mkdirSync, rmSync, linkSync, copyFileSync, readFileSync, writeFileSync, lstatSync } from 'node:fs';
import { join, dirname, extname, relative } from 'node:path';
import { fileURLToPath } from 'node:url';
import { transformSync } from 'esbuild';
import { shrinkHtml } from '../../scripts/lib/shrink-html.mjs';

const here = dirname(fileURLToPath(import.meta.url));
const SRC = join(here, '..', 'public');
const OUT = join(here, '..', 'dist-public');
const TARGET = ['chrome110', 'safari16', 'firefox115'];   // ★ the server web client's (scripts/build-web.mjs)

const already = (s) => { const lines = s.split('\n'); return s.length > 2000 && s.length / lines.length > 400; };
// ★★ NEVER RENAMES: whitespace + syntax only. esbuild's identifier minifier renamed TOP-LEVEL names in a classic script
//    (store.html's KEY, chunkPut…) — anything calling them by name (onclick=, a second <script>, another file) would break.
const js = (s) => transformSync(s, { minifyWhitespace: true, minifySyntax: true, minifyIdentifiers: false, target: TARGET, loader: 'js', legalComments: 'none' }).code;

rmSync(OUT, { recursive: true, force: true });
let raw = 0, out = 0, mini = 0, linked = 0;
const odd = [];
async function walk(dir) {
  for (const name of readdirSync(dir)) {
    const p = join(dir, name), q = join(OUT, relative(SRC, p));
    const st = lstatSync(p);
    if (st.isDirectory()) { mkdirSync(q, { recursive: true }); await walk(p); continue; }
    if (st.isSymbolicLink()) { copyFileSync(p, q); ++linked; continue; }   // ★ resolved: wrangler gets the file
    mkdirSync(dirname(q), { recursive: true });
    const ext = extname(name).toLowerCase();
    if (['.html', '.js', '.json', '.css'].includes(ext)) {
      const src = readFileSync(p, 'utf8');
      try {
        let m = null;
        if (ext === '.js' && !already(src)) m = js(src);
        else if (ext === '.json') m = JSON.stringify(JSON.parse(src));
        else if (ext === '.css') m = transformSync(src, { minify: true, loader: 'css', target: TARGET }).code;
        else if (ext === '.html') {
          m = (await shrinkHtml(src, { target: TARGET }))
            .replace(/<script>([\s\S]*?)<\/script\s*>/gi, (all, body) => `<script>${js(body).replace(/;?\n?$/, '')}</script>`);   // ★ 12-15 CodeQL js/bad-tag-filter: any case, </script >
        }
        if (m != null && m.length < src.length) {
          writeFileSync(q, m); raw += src.length; out += m.length; ++mini; continue;
        }
      } catch (e) { odd.push(`${relative(SRC, p)}: ${String(e.message || e).split('\n')[0]}`); }
    }
    try { linkSync(p, q); } catch { copyFileSync(p, q); }
    ++linked;
  }
}
statSync(SRC);
mkdirSync(OUT, { recursive: true });
await walk(SRC);
console.log(`build-public: ${mini} file(s) minified ${(raw / 1024).toFixed(0)} → ${(out / 1024).toFixed(0)} KB; ${linked} linked as they are`);
for (const o of odd) console.log(`  ⚠ left as written (did not minify): ${o}`);
