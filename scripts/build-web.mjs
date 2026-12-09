/**
 * build-web.mjs — bundle the VibeSDR web client: one HTML shell plus its script files, all compiled
 * into the server so a phone with no filesystem can still serve every byte.
 *
 *   node scripts/build-web.mjs          -> web/dist/vibesdr.html + web/dist/vs/*.js (+ .gz, .br)
 *   node scripts/build-web.mjs --serve  -> also serve them on :8080 for dev
 *
 * ★★★ THE PAGE AND ITS SCRIPT ARE SEPARATE FILES (2026-09-30). The script used to travel INSIDE the
 *     HTML as base64 and was eval()d — 885 KB of every visit, uncacheable because the HTML must be
 *     no-store (the directory injects a host that changes). Now the HTML is a shell of ~120 KB that
 *     is fetched every time, and the script is `/vs/app-<hash>.js`, served with `immutable`: a
 *     listener's second visit costs the shell and nothing else. Every file is also pre-compressed
 *     here (gzip, and brotli for https) — the server has no compressor and needs none.
 * ★★ STILL NO FILES ON DISK AT RUN TIME. emitCppHeader() compiles every output into
 *    vibe_web_page.h, as before; the page simply makes more than one request of it now.
 */

import { build } from 'esbuild';
import { shrinkHtml } from './lib/shrink-html.mjs';
import { checkPageBudget } from './lib/page-budget.mjs';
import { readFile, writeFile, mkdir, rm } from 'node:fs/promises';
import zlib from 'node:zlib';
import { createHash } from 'node:crypto';
import { createServer } from 'node:http';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

// ★★★ CATCH THE ONE MISTAKE esbuild CANNOT. esbuild does not type-check, so an identifier used
//     OUTSIDE the scope it was declared in bundles perfectly and throws ReferenceError at run
//     time — which kills the rest of that function and nothing else. It shipped a receiver whose
//     audio and RDS worked while the waterfall and the frequency never appeared, and the page
//     looked "completely broken" for a reason no log mentioned (2026-08-08).
// ★★ Deliberately NARROW: only "Cannot find name" (TS2304/TS2552). The tree is not clean under a
//    full strict check, and a gate that always fails is a gate everyone learns to skip.
import { execFileSync } from 'node:child_process';
function typeCheck() {
  // ★ No file arguments and no -p: tsc then finds the project's own tsconfig by walking up, which
  //   is what resolves the DOM/es2022 libs. Passing a file instead makes tsc refuse outright
  //   ("tsconfig.json is present but will not be loaded if files are specified") — and the first
  //   version of this guard swallowed that refusal and reported success on code that was broken.
  let out = '';
  try {
    execFileSync('npx', ['tsc', '--noEmit'],
                 { stdio: ['ignore', 'pipe', 'pipe'],
                   cwd: new URL('../web/client', import.meta.url).pathname });
  } catch (e) {
    out = String(e.stdout || '') + String(e.stderr || '');
  }
  // ★★ NARROW ON PURPOSE: only "Cannot find name". The tree has pre-existing type complaints, and
  //    a gate that always fails is a gate everyone learns to skip. This one catches the mistake
  //    esbuild cannot see and that costs a whole screen of the app at run time.
  const bad = out.split('\n').filter((l) => /TS2304|TS2552/.test(l));
  if (bad.length) {
    console.error('\n✗ undefined identifier(s) — these throw at RUN time, and esbuild cannot see them:\n');
    for (const l of bad.slice(0, 10)) console.error('   ' + l);
    process.exit(1);
  }
}
typeCheck();
// ★★★ b97 the map card system's standalone copies (the amateur map's window inlines one; the directory serves the other) are
//     written from mapChrome.ts / mapChromeApi.ts before the bundle — a page built here never carries a stale copy
execFileSync(process.execPath, [new URL('./gen-mapchrome-source.mjs', import.meta.url).pathname], { stdio: 'inherit' });

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const SRC_HTML = path.join(root, 'web/client/index.html');
const ENTRY    = path.join(root, 'web/client/src/main.ts');
const OUT_DIR  = path.join(root, 'web/dist');
const OUT_HTML = path.join(OUT_DIR, 'vibesdr.html');

const TARGET = ['chrome110', 'safari16', 'firefox115'];

const DEV = process.argv.includes('--dev');
const OUT_JS = path.join(OUT_DIR, 'vs');
/** ★★ WHERE THE SCRIPTS LIVE: `/vs/`, ABSOLUTE — the same URL whichever page asked, so a listener
 *  who arrives at a multi-radio server's front door and then opens a radio (/r/<id>/) already has
 *  the code in cache, and so does one who hops between radios. Every process of a server is the
 *  same binary with the same build, and the door answers /vs/ itself (local_sdr_shim.cpp).
 *  ★ If it does not — an update restarts the door and its radios a few seconds apart, so for a
 *    moment they can carry different builds — the page's own radio has the same files under its
 *    prefix, and the loader falls back to that (BASE_JS). */
const JS_DIR = '/vs/';

/** The page's own copy of BASE_PATH (web/client/src/main.ts) — the SAME regex, on purpose: the
 *  fallback must reach the process that served the page. See JS_DIR. */
const BASE_JS = `(location.pathname.match(/^\\/r\\/[^/]+/)||[''])[0]`;

const gzip = (b) => zlib.gzipSync(b, { level: 9 });
const brotli = (b) => zlib.brotliCompressSync(b, { params: {
  [zlib.constants.BROTLI_PARAM_QUALITY]: 11,
  [zlib.constants.BROTLI_PARAM_MODE]: zlib.constants.BROTLI_MODE_TEXT,
  [zlib.constants.BROTLI_PARAM_SIZE_HINT]: b.length,
} });

/**
 * ★★★ LEAFLET, SERVED BY THE RECEIVER ITSELF (security audit, 2026-10-03). It used to come from
 *     unpkg.com with no integrity and ran on the receiver's origin, where the admin ticket lives.
 *     The exact 1.9.4 files are the directory's vendored copy, CHECKED HERE against the SHA-256
 *     Leaflet publishes for them — a changed byte fails the build rather than shipping. They become
 *     /vs/ assets with content-hashed names (immutable, like the scripts), and their URLs and SRI
 *     hashes reach the bundle through `define` (web/client/src/leafletAsset.ts).
 *  ★ The CSS's url(images/…) icons are not shipped: no map here uses Leaflet's default marker or
 *    layer-switcher images (divIcons and circle markers only), so those rules simply never fire.
 */
const LEAFLET_DIR = path.join(root, 'directory/public/vendor/leaflet');
const LEAFLET_PINS = {
  'leaflet.js':  'sha256-20nQCchB9co0qIjJZRGuk2/Z9VM+kNiyxNV1lvTlZBo=',
  'leaflet.css': 'sha256-p4NxAoJBhIIN+hmNHrzRCf9tD/miZyoHS5obTRR9BMY=',
};
async function leafletFiles() {
  const out = {};
  for (const [file, pin] of Object.entries(LEAFLET_PINS)) {
    const bytes = await readFile(path.join(LEAFLET_DIR, file));
    const sri = 'sha256-' + createHash('sha256').update(bytes).digest('base64');
    if (sri !== pin) throw new Error(`Leaflet: ${file} is not the published 1.9.4 file (${sri} != ${pin})`);
    const ext = path.extname(file);
    const short = createHash('sha256').update(bytes).digest('hex').slice(0, 10);
    out[ext.slice(1)] = { name: `leaflet-1.9.4-${short}${ext}`, bytes, sri,
                          type: ext === '.css' ? 'text/css; charset=utf-8' : 'text/javascript; charset=utf-8' };
  }
  return out;
}

/** ★ The content revision of the GPU map's scripts the pages load from /mapgl/vendor/ (web/client/src/mapgl.ts
 *  mapglVendor — why). The server serves directory/public/mapgl, which check-map-overlay.mjs holds equal to these. */
async function mapglRev() {
  const h = createHash('sha1');
  for (const f of ['web/mapkit/vendor/maplibre-gl.js', 'web/mapkit/vendor/maplibre-gl.css', 'web/mapkit/vendor/pmtiles.js',
                   'web/mapkit/vibemapgl.js', 'web/mapkit/vibemapgl-compat.js']) h.update(await readFile(path.join(root, f)));
  return h.digest('hex').slice(0, 10);
}

/**
 * ★★★ b100 PAGE DIET — BIG DATA TABLES ON FIRST USE (Stuart 11-29: "an audit of the actual web page for vibeserver so that it
 *     hasnt gotten too big and bloated again … so that poor internet connections and low end devices can handle it").
 *     A shared module (src/) that the app bundles whole imports its generated table statically; for the WEB build that one
 *     import is answered by a stand-in under web/client/src/lazy/ whose `let` exports start empty and are filled by its own
 *     import() of the real table — which esbuild then makes a chunk of its own, fetched only when the feature opens.
 *  ★ The stand-in's OWN import() of the real file is the one import not redirected (it is how the real table is reached).
 *  ★ Every consumer must treat an empty table as "not here yet" (see each stand-in's header for who re-draws when it lands).
 */
const LAZY_DATA = {
  'src/utils/seaAreas.generated.ts': 'web/client/src/lazy/seaAreasData.ts',   // 144 KB gz — only the AIR & SEA map draws it
  'src/services/chatWords.generated.ts': 'web/client/src/lazy/chatWordsData.ts',   // ★ b101 the chat's 7 other languages, on first use
};
const lazyDataPlugin = {
  name: 'vibe-lazy-data',
  setup(b) {
    const real = new Map(Object.entries(LAZY_DATA).map(([k, v]) => [path.join(root, k), path.join(root, v)]));
    const stands = new Set(real.values());
    b.onResolve({ filter: /\.generated(\.ts)?$/ }, (args) => {
      if (stands.has(args.importer)) return undefined;   // the stand-in fetching the real table
      let p = path.resolve(args.resolveDir, args.path);
      if (!p.endsWith('.ts')) p += '.ts';
      const to = real.get(p);
      return to ? { path: to } : undefined;
    });
  },
};

async function bundle() {
  const leaflet = await leafletFiles();
  const res = await build({
    plugins: [lazyDataPlugin],
    define: {
      __VS_MAPGL_REV__: JSON.stringify(await mapglRev()),
      __VS_LEAFLET__: JSON.stringify({ js: JS_DIR + leaflet.js.name, css: JS_DIR + leaflet.css.name,
                                       jsSri: leaflet.js.sri, cssSri: leaflet.css.sri }),
    },
    entryPoints: { app: ENTRY },
    bundle: true,
    // ★★ ESM + splitting, so a module nobody needs yet can be a separate file fetched on demand
    //    (import()) — chunk URLs resolve against the importing module's own URL, so they follow
    //    the page's /r/<id>/ prefix with no help. Every target browser runs modules.
    format: 'esm',
    splitting: true,
    outdir: OUT_JS,
    entryNames: '[name]-[hash]',
    chunkNames: 'c-[hash]',
    platform: 'browser',
    // Let the web client import the APP's modules verbatim. userBookmarks.ts is
    // pure logic (YAML/JSON parsers, kHz heuristic, merge, UberSDR-compatible
    // export) apart from its AsyncStorage load/save — so we swap that one import
    // for a localStorage shim rather than forking the file and letting the two
    // drift. Nothing else React-Native is reachable from the web entry point.
    alias: {
      '@react-native-async-storage/async-storage':
        path.join(root, 'web/client/src/shims/asyncStorage.ts'),
    },
    target: TARGET,
    minify: !DEV,
    sourcemap: false,
    write: false,
    metafile: true,
    legalComments: 'none',
  });
  // ★★ b100 page audit (Stuart 11-29: "an audit of the actual web page … so that it hasnt gotten too big and bloated again"):
  //    VIBE_WEB_META=<file> keeps esbuild's metafile — which source makes up each bundle (scripts/web-page-audit.mjs reads it)
  if (process.env.VIBE_WEB_META) await writeFile(process.env.VIBE_WEB_META, JSON.stringify(res.metafile));
  const files = res.outputFiles.map((f) => ({ name: path.basename(f.path), bytes: Buffer.from(f.contents) }));
  const js = res.outputFiles.map((f) => f.text).join('\n');

  // ★★★ DO NOT REWRITE THE BUNDLE TEXT. The WASM Opus decoder embeds its module as a binary
  // string literal (simple-yenc) with a CRC32 over the decoded bytes, precisely so tampering
  // cannot pass silently — and it contains 206 raw NUL bytes. Escaping them to `\x00` looked
  // equivalent, built clean, and broke the decoder in the browser with `Decode failed crc32
  // validation`. The files must carry these bytes VERBATIM — which an EXTERNAL script does (the
  // NUL→U+FFFD rewrite is the HTML parser's, and applies only to script INSIDE the page), and the
  // header carries them as base64 with an explicit length.

  // A VibeServer is plain http:// on a LAN IP — NOT a secure context. Anything
  // gated on one is undefined there and throws at runtime, but works fine in dev
  // (localhost counts as secure), so it only ever fails on the real device.
  // Fail the build instead.
  // ★★★ WebCodecs belongs on this list and was missing for a week of debugging: AudioDecoder is
  // [SecureContext] too, so on http://vibeserver.local it is undefined — the client concluded the
  // browser could not do Opus, asked for uncompressed, and the server refused it. Silence, on
  // every real LAN listener, invisible from the dev Mac (loopback is a secure context AND exempt
  // from the codec policy). It is allowed ONLY behind a typeof guard, which is how audio.ts uses
  // it; the WASM decoder is the path that always works.
  const banned = [
    ['randomUUID',    'use getRandomValues(); randomUUID is secure-context-only'],
  ];
  // ★★ crypto.subtle is secure-context-only too — so it may appear ONLY in a file that also tests
  //    isSecureContext (chunkCache.ts does: the shared chunk cache exists only on https VibeSDR.net
  //    pages, and a LAN http page simply never uses it). For hashing on a LAN page use
  //    src/services/vibeAuth.ts (pure-JS HMAC) instead.
  for (const f of res.outputFiles) {
    if (f.text.includes('crypto.subtle') && !f.text.includes('isSecureContext')) {
      throw new Error(`crypto.subtle without an isSecureContext test in ${path.basename(f.path)} — `
                    + 'it is undefined on a plain-http LAN page; guard it, or use src/services/vibeAuth.ts');
    }
  }
  const guardedOnly = [
    ['AudioDecoder', 'WebCodecs is secure-context-only — guard with `typeof AudioDecoder === "undefined"` '
                   + 'and fall back to the WASM decoder (opus-decoder)'],
  ];
  // ★ Checked per FILE: with the bundle split, a chunk that mentions the API while its typeof
  //   guard lives in a different chunk would pass a check over the joined text.
  // ★ As a whole IDENTIFIER: the WASM decoder's own chunk is full of `WASMAudioDecoderCommon`,
  //   which contains the needle and is not WebCodecs at all.
  for (const [needle, hint] of guardedOnly) {
    // Every mention must sit next to a typeof test. Minified or not, esbuild keeps both tokens.
    const ident = new RegExp(`(?<![A-Za-z0-9_$])${needle}(?![A-Za-z0-9_$])`);
    for (const f of res.outputFiles) {
      if (ident.test(f.text) && !f.text.includes(`typeof ${needle}`)) {
        throw new Error(`unguarded secure-context-only API "${needle}" in ${path.basename(f.path)} — ${hint}`);
      }
    }
  }
  for (const [needle, hint] of banned) {
    if (js.includes(needle)) {
      throw new Error(`secure-context-only API "${needle}" in the bundle — ${hint}`);
    }
  }

  // The entry, and every chunk it imports STATICALLY — those are needed before anything runs, so
  // the page asks for them up front (modulepreload) instead of discovering them one round trip
  // at a time. Chunks reached only through import() are left for when they are wanted.
  const outKey = (name) => Object.keys(res.metafile.outputs).find((k) => path.basename(k) === name);
  const entry = files.find((f) => f.name.startsWith('app-') && f.name.endsWith('.js'));
  if (!entry) throw new Error('no app-*.js entry in the esbuild output');
  const eager = [];
  const walk = (name) => {
    if (eager.includes(name)) return;
    eager.push(name);
    for (const imp of res.metafile.outputs[outKey(name)].imports) {
      if (imp.kind === 'import-statement') walk(path.basename(imp.path));
    }
  };
  walk(entry.name);

  const chunkManifest = cacheManifest(res, files);

  // ★★ THE SHIPPED PAGE CARRIES NO COMMENTS AND NO INDENTATION — see scripts/lib/shrink-html.mjs.
  //    The ★ notes stay in index.html, where they are read; a listener's link never carried them
  //    to anybody. `--dev` keeps the page as written, so a dev build can still be read in devtools.
  const src = await readFile(SRC_HTML, 'utf8');
  const html0 = DEV ? src : await shrinkHtml(src, { target: TARGET });
  // ★ The RDS mark stays INLINE — it shows in the tuner bar the moment RDS locks, and at 512 bytes
  //   a request would cost more than it carries. Lossless WebP (web/client/rds-logo.webp, made
  //   with `cwebp -lossless -z 9 -exact` from assets/rds-logo.png, pixel-identical; every target
  //   browser decodes it): 1,838 -> 512 bytes.
  // ★★ Nothing else is inlined any more. The Now Playing artwork used to be — TWICE, 72 KB of
  //    base64 in every page — and is now /icon-512.png, fetched when the radio starts (buildArtwork
  //    in main.ts). The favicon is a real URL already (Safari refuses data: favicons).
  const dataUri = async (rel, type) =>
    `data:${type};base64,${(await readFile(path.join(root, rel))).toString('base64')}`;
  const html1 = html0.replaceAll('__RDS_LOGO__', await dataUri('web/client/rds-logo.webp', 'image/webp'));
  /* ★★★ b100 THE PAGE'S STYLES IN THEIR OWN CACHEABLE FILE (Stuart 11-29: "do the cached file thing"; measured against KiwiSDR /
   *  OpenWebRX+ / the Twente WebSDR, whose repeat visit is 0–30 KB: ours re-downloaded 51 KB of page EVERY visit, because ~126 KB
   *  of CSS rode inside the HTML, which is never cached). Every <style> block goes, in order, into /vs/page-<hash>.css — served
   *  like the scripts (immutable; the name changes whenever the styles do), loaded RENDER-BLOCKING in the head (document.write
   *  of a parser-inserted <link>, so the page never paints unstyled), from the tunnel when the page came through the directory
   *  (ORIGIN_JS, like the scripts), falling back to this server's /vs/. ONE block stays inline: the handheld boot rule
   *  (data-hh-boot), which must apply before anything is fetched. */
  let pageCss = '';
  const html = html1.replace(/<style>([\s\S]*?)<\/style>/g, (m, body) => {
    if (/data-hh-boot/.test(body)) return m;
    pageCss += body + '\n';
    return '';
  });
  const cssName = `page-${createHash('sha256').update(pageCss).digest('hex').slice(0, 12)}.css`;

  // ★★★ THE LOADER. The first half is plain markup in the head — modulepreload for the entry and
  //     every chunk it imports statically — so the browser starts the download while the rest of
  //     the HTML is still arriving (a slow link's whole problem is time). The second half, where
  //     the bundle used to be, runs it: everything it touches has been parsed by then, as before.
  //  ★★ A MODULE THAT WILL NOT LOAD TRIES THE PAGE'S OWN RADIO NEXT (see JS_DIR), then says so. On
  //     a link that drops, a page that silently never starts is the worst outcome; a sentence and
  //     a refresh is the cure. onerror fires only for a fetch or parse failure of the module graph,
  //     never after it has run, so a fallback can never run the client twice.
  //  ★ Replacer FUNCTIONS, not strings: in a replacement string "$&" means "the matched text".
  /* ★★★ beta93 — THE SCRIPTS FROM THE RECEIVER ITSELF WHEN THE PAGE CAME THROUGH THE DIRECTORY (Stuart 2026-11-24: "the
   *     gallery etc should all be handled via the free tunnel not the main workers — they should only establish the
   *     connection"). Only the HTML document needs the stable *.vibeserver.vibesdr.net origin (localStorage is keyed by
   *     it); the scripts are just bytes. The directory's Worker writes <meta name="vibe-direct-assets" content="<tunnel
   *     host>"> at the TOP of the head — and only when the receiver's own Content-Security-Policy already allows script
   *     from that host (local_sdr_shim.cpp adds it for a request the directory proxied) — so this runs before the
   *     preloads are wanted. No meta (a LAN page, an older directory, an older server): '' and everything is exactly as
   *     before. window.__vsJsOrigin tells the rest (web/client/src/origin.ts assetOrigin).
   *  ★ crossOrigin 'anonymous' on the preload AND the module (below) when direct: the two must share a credentials mode
   *    or the preload is fetched for nothing. A module that will not load from there falls back to /vs/ here. */
  const ORIGIN_JS = `var o='',m=document.querySelector('meta[name="vibe-direct-assets"]'),h=m?m.getAttribute('content')||'':'';`
                  + `if(location.protocol==='https:'&&/^[A-Za-z0-9.-]+(:\\d{1,5})?$/.test(h)&&h.toLowerCase()!==location.host.toLowerCase())o='https://'+h;`
                  + `window.__vsJsOrigin=o;`;
  const cssLocal = JS_DIR + cssName;
  const preload = `<script>(function(){var n=${JSON.stringify(eager)};${ORIGIN_JS}`
                // ★★★ b100 the styles: parser-inserted (document.write) so they block the first paint as inline CSS did; a
                //     direct-origin copy that will not load falls back to this server's own /vs/
                + `document.write('<link rel="stylesheet" href="'+o+${JSON.stringify(cssLocal)}+'"'+(o?' onerror="this.onerror=null;this.href=\\''+${JSON.stringify(cssLocal)}+'\\'"':'')+'>');`
                + `for(var i=0;i<n.length;i++){var l=document.createElement('link');l.rel='modulepreload';if(o)l.crossOrigin='anonymous';`
                + `l.href=o+${JSON.stringify(JS_DIR)}+n[i];document.head.appendChild(l)}})()</script>`;
  const run = `<script>(function(){var b=${BASE_JS},o=window.__vsJsOrigin||'',d=[o+${JSON.stringify(JS_DIR)}];if(o)d.push(${JSON.stringify(JS_DIR)});if(b)d.push(b+${JSON.stringify(JS_DIR)});`
            + `function go(i){var s=document.createElement('script');s.type='module';if(d[i].charAt(0)!=='/')s.crossOrigin='anonymous';s.src=d[i]+${JSON.stringify(entry.name)};`
            + `s.onerror=function(){s.remove();if(o&&i===0)window.__vsJsOrigin='';if(i+1<d.length)return go(i+1);var e=document.createElement('div');`
            + `e.textContent='This page did not finish loading. Refresh to try again.';`
            + `e.style.cssText='position:fixed;left:0;right:0;bottom:0;padding:12px;background:#300;color:#ffb833;font:14px monospace;text-align:center;z-index:99999';`
            + `document.body.appendChild(e)};document.body.appendChild(s)}go(0)})()</script>`;
  // ★★★ THE SHARED CHUNK CACHE's manifest (chunkCache.ts): the exact SHA-256 of each cacheable
  //     chunk this server serves. A copy from the cross-server store runs only if it hashes to THIS.
  //     In the HTML, not in a script: a chunk's hash cannot live inside a script that the chunk
  //     itself imports (the admin chunk imports the shared chunk by name — a cycle of hashes).
  const manifestTag = `<script type="application/json" id="vs-chunks">${JSON.stringify(chunkManifest)}</script>`;
  let out = html.replace(/<\/title>/, (m) => m + preload + manifestTag);
  if (out === html) throw new Error('no </title> in index.html — where does the preload go?');
  const out2 = out.replace(/<script type="module" src="\.\/src\/main\.ts"><\/script>\s*$/, () => run + '\n');
  if (out2 === out) throw new Error('script tag not found in index.html — did the tag change?');
  out = out2;

  // ★★★ THE FRONT DOOR'S COPY, STAMPED AT BUILD TIME. The door serves the same page as a radio but
  //     must hide the single-radio controls before first paint (html[data-frontdoor] in
  //     index.html; see the note at the page route in local_sdr_shim.cpp). The server used to
  //     insert this at request time — it cannot any more, because what it serves is compressed.
  //  ★ After the <meta charset>, never before: a byte ahead of it can change how the rest decodes.
  const kMeta = '<meta charset="utf-8">';
  if (!out.startsWith(kMeta)) throw new Error('the page must start with <meta charset="utf-8"> (the door stamp goes after it)');
  const door = kMeta + "<script>document.documentElement.setAttribute('data-frontdoor','1')</script>" + out.slice(kMeta.length);

  await rm(OUT_JS, { recursive: true, force: true });
  await mkdir(OUT_JS, { recursive: true });
  await writeFile(OUT_HTML, out);
  const assets = [
    { path: '', type: 'text/html; charset=utf-8', raw: Buffer.from(out, 'utf8') },
    { path: '', type: 'text/html; charset=utf-8', raw: Buffer.from(door, 'utf8') },
  ];
  for (const f of files) {
    assets.push({ path: JS_DIR + f.name, type: 'text/javascript; charset=utf-8', raw: f.bytes,
                  eager: eager.includes(f.name) });
  }
  // ★★★ b100 the page's styles (see cssName) — part of every first visit, cached after it
  assets.push({ path: cssLocal, type: 'text/css; charset=utf-8', raw: Buffer.from(pageCss, 'utf8'), eager: true });
  // ★ Leaflet's two files (see leafletFiles) — on demand, like the map renderer.
  for (const f of Object.values(leaflet)) assets.push({ path: JS_DIR + f.name, type: f.type, raw: f.bytes, eager: false });
  for (const a of assets) {
    a.gz = gzip(a.raw);
    a.br = brotli(a.raw);
    if (a.gz.length >= a.raw.length) a.gz = null;
    if (a.br.length >= (a.gz ?? a.raw).length) a.br = null;
    if (a.path) {
      const p = path.join(OUT_DIR, a.path);
      await writeFile(p, a.raw);
      if (a.gz) await writeFile(p + '.gz', a.gz);
      if (a.br) await writeFile(p + '.br', a.br);
    }
  }
  const kb = (n) => (n / 1024).toFixed(1);
  for (const a of assets.filter((x) => x !== assets[1])) {
    console.log(`built ${(a.path || path.relative(root, OUT_HTML)).padEnd(32)} ${kb(a.raw.length).padStart(7)} KB`
              + `  gz ${a.gz ? kb(a.gz.length) : '-'}  br ${a.br ? kb(a.br.length) : '-'}`
              + (a.path && !a.eager ? '  (on demand)' : ''));
  }

  // ★★★ THE FIRST VISIT'S SIZE BUDGET (scripts/lib/page-budget.mjs — why). The page + every eager script, gz AND br.
  const keyOf = (name) => {
    if (name.startsWith('app-')) return 'app';
    if (name.startsWith('page-') && name.endsWith('.css')) return 'css';   // ★★★ b100 the page's styles
    const o = res.metafile.outputs[outKey(name)];
    const big = Object.entries(o.inputs).sort((a, b) => b[1].bytesInOutput - a[1].bytesInOutput)[0];
    return 'chunk:' + (big ? big[0].replace(/^(\.\.\/)+/, '') : name);
  };
  const enc = (a, k) => (a[k] ?? (k === 'br' ? a.gz : null) ?? a.raw).length;   // what a browser that asks for it gets
  const first = [{ key: 'page', name: 'vibesdr.html', raw: assets[0].raw.length, gz: enc(assets[0], 'gz'), br: enc(assets[0], 'br') },
                 ...assets.filter((a) => a.eager).map((a) => { const name = path.basename(a.path);
                   return { key: keyOf(name), name, raw: a.raw.length, gz: enc(a, 'gz'), br: enc(a, 'br') }; })];
  await writeFile(path.join(OUT_DIR, 'first-visit.json'), JSON.stringify({ budget: PAGE_BUDGET, files: first }, null, 1));
  const verdict = checkPageBudget(first, PAGE_BUDGET);
  for (const l of verdict.lines) (verdict.ok ? console.log : console.error)((verdict.ok ? '' : '✗ ') + l);
  // ★ a --dev build is unminified on purpose (readable in devtools): measured and said, never failed
  if (!verdict.ok && DEV) console.error('✗ (a --dev build — unminified, so not held to the budget)');
  else if (!verdict.ok) {
    if (process.env.VIBE_PAGE_BUDGET_OVERRIDE === '1') {
      console.error('✗ VIBE_PAGE_BUDGET_OVERRIDE=1 — built anyway. An emergency only: put the page back under its budget, or raise PAGE_BUDGET with a reason.');
    } else {
      console.error('\n✗ the first visit is over its budget — nothing was written to vibe_web_page.h. Move the new weight behind an import()'
                  + ' (web/client/src/lazy/), or raise PAGE_BUDGET in scripts/build-web.mjs with a reason. Emergency: VIBE_PAGE_BUDGET_OVERRIDE=1');
      process.exit(1);
    }
  }

  await emitCppHeader(assets);
  return assets;
}

/**
 * ★★★ THE FIRST VISIT'S SIZE BUDGET — Stuart, 2026-11-29: "we need to do an audit of the actual web page for vibeserver so
 *     that it hasnt gotten too big and bloated again … so that poor internet connections and low end devices can handle it".
 *     The b100 page diet's first step (features fetched on first use — web/client/src/lazy/) took the first visit from
 *     942.7 KB gz / 775.5 KB br (page 60.4 / 50.9, app.js 840.8 / 687.8, one eager chunk
 *     40.9 / 36.3) to 683.4 KB gz / 566.8 KB br; this is what it achieved plus ~5 % headroom. The build FAILS above it
 *     (scripts/lib/page-budget.mjs names the files that grew). The target is still FernSDR-class (~130 KB): the deep split
 *     of main.ts is the next release's — LOWER these numbers as it lands, never raise them to fit a feature in.
 *  ★ `files` is each file's size when the budget was set (gz / br bytes), so a failure says what grew; its keys are
 *    'page', 'app' and 'chunk:<its biggest source>' (build-web's keyOf).
 *  ★ EMERGENCY ONLY: VIBE_PAGE_BUDGET_OVERRIDE=1 builds anyway (and says so). scripts/test_page_budget.mjs proves the check.
 */
const PAGE_BUDGET = {
  // achieved 683.4 KB gz / 566.8 KB br on 2026-11-29 (b100-page-diet); then 612.2 KB gz / 515.6 KB br the same day (b100-mainsplit:
  // the amateur map's and the DSC map's window pages, the GALLERY, EXPLAIN + the CW terms guide, NDB's view, the sky plot and
  // ORBCOMM view out of the first visit), + ~5 %. ★ Only ever lowered (Stuart's rule).
  // ★ b101-web-trim (2026-12-04): 639.9 → 594.6 KB gz, 538.8 → 502.7 KB br (DRM's box, the map drawer's waterfall, the
  //   handheld profile, the chat's other languages, Advanced RDS's drawing, ISM's box and cards on first use), + ~5 %.
  // ★ THE ONE RAISE (2026-12-09, Stuart, by name: "at the cost of 0.4KB I think we can live"): +0.5 KB gz (624.0 → 624.5)
  //   for the client-side FM STEREO SIDE NR (vibedsp/side_nr.h in the browser — "we are middle of the pack for SDRs and now we
  //   are adding an advanced client side browser NR system"). br +0.5 KB too (528.0 → 528.5: it sat exactly on its line and
  //   tipped 0.1 KB the same day — the same decision). Lower both again with the next trim.
  // ★ 12-09 +0.5 KB gz: the TEF readout's SNR = Adaptive NR's estimate, fixed figure slots, the sure-PI rule (Stuart: "set the SNR numbers to the correct readout"); the phone ticker is its own chunk
  gz: 640000, br: 541184,
  files: {
    "page": { gz: 36412, br: 30122 },
    "app": { gz: 383297, br: 317087 },
    "chunk:src/utils/amateurMap.ts": { gz: 6147, br: 5637 },
    "chunk:src/services/navtexWarn.ts": { gz: 34228, br: 30211 },
    "chunk:src/utils/aprsSymbols.ts": { gz: 7250, br: 6582 },
    "chunk:src/services/satellites.ts": { gz: 25744, br: 22247 },
    "chunk:src/services/constellation.ts": { gz: 6536, br: 5973 },
    "chunk:src/utils/logRadio.ts": { gz: 585, br: 526 },
    "chunk:web/client/src/menuCats.ts": { gz: 1622, br: 1416 },
    "chunk:src/services/callsignCountry.ts": { gz: 2344, br: 1951 },
    "chunk:src/utils/mapWfModel.ts": { gz: 2749, br: 2582 },
    "chunk:src/utils/knownSignals.ts": { gz: 6897, br: 6313 },
    "chunk:src/utils/navtexStations.generated.ts": { gz: 11184, br: 9817 },
    "chunk:src/utils/psPlaceholder.ts": { gz: 265, br: 226 },
    "chunk:src/utils/cwFormat.ts": { gz: 639, br: 550 },
    "chunk:web/client/src/tutorialSeen.ts": { gz: 158, br: 131 },
    "chunk:src/utils/drmQuality.ts": { gz: 2604, br: 2331 },
    "chunk:web/client/src/ismWire.ts": { gz: 2104, br: 1908 },
    "chunk:src/utils/snrColour.ts": { gz: 2741, br: 2466 },
    "chunk:web/client/src/ndb.ts": { gz: 2345, br: 2177 },
    "chunk:web/client/src/memBudget.ts": { gz: 512, br: 451 },
    "chunk:src/utils/mapCeiling.ts": { gz: 302, br: 259 },
    "chunk:src/services/dabBandScan.ts": { gz: 5027, br: 4288 },
    "chunk:src/utils/dabQuality.ts": { gz: 2204, br: 2024 },
    "chunk:src/utils/mapCards.ts": { gz: 6781, br: 6084 },
    "chunk:src/utils/modeIcons.ts": { gz: 3130, br: 2809 },
    "chunk:src/utils/meshRoute.ts": { gz: 6012, br: 5465 },
    "chunk:web/client/src/portable.ts": { gz: 3264, br: 2929 },
    "chunk:web/client/src/leafletAsset.ts": { gz: 435, br: 373 },
    "chunk:src/utils/settingsKeys.ts": { gz: 100, br: 100 },
    "chunk:web/client/src/mapgl.ts": { gz: 1089, br: 939 },
    "chunk:web/client/src/origin.ts": { gz: 1323, br: 1157 },
    "chunk:web/client/src/gamepad.ts": { gz: 14448, br: 13056 },
    "chunk:<define:__VS_LEAFLET__>": { gz: 566, br: 517 },
    "css": { gz: 27783, br: 24068 },
  },
};

/**
 * ★★★ THE CHUNKS EVERY VibeSDR.net SERVER SHARES THROUGH THE DIRECTORY'S STORE (chunkCache.ts) —
 *     name → the source module whose import() made the chunk. Only these; only by their exact hash.
 *  ★ The Opus decoder is left out on purpose — see chunkCache.ts.
 */
const CACHEABLE = {
  vibemap: 'web/client/src/generated/vibemapSource.ts',
  admin:   'web/client/src/admin.ts',
};

/** { name: { file, sha256, size, rewrite } } for every CACHEABLE chunk, checked so the page can run it
 *  from a blob: URL: every chunk it imports is listed (and present, quoted, in its text) for the page
 *  to make absolute, and nothing in it depends on its own URL. */
function cacheManifest(res, files) {
  const out = {};
  for (const [name, src] of Object.entries(CACHEABLE)) {
    const want = path.join(root, src);
    const hit = Object.entries(res.metafile.outputs)
      .find(([, o]) => o.entryPoint && path.resolve(o.entryPoint) === want);
    if (!hit) throw new Error(`chunk cache: no output chunk for ${src} — is it still loaded with import()?`);
    const [key, o] = hit;
    const file = path.basename(key);
    const f = files.find((x) => x.name === file);
    const text = f.bytes.toString('latin1');
    const rewrite = [...new Set(o.imports.map((i) => './' + path.basename(i.path)))];
    for (const spec of rewrite) {
      if (!/^\.\/c-[A-Z0-9]+\.js$/.test(spec)) throw new Error(`chunk cache: ${file} imports ${spec}, not a chunk`);
      if (!text.includes(JSON.stringify(spec))) throw new Error(`chunk cache: ${file} does not quote ${spec} as expected`);
    }
    // ★ A blob: module's import.meta.url is the blob, and a relative URL in it resolves to nothing.
    if (/import\.meta/.test(text)) throw new Error(`chunk cache: ${file} uses import.meta — it cannot run from a blob: URL`);
    const left = text.match(/"\.\.?\/c-[A-Z0-9]+\.js"/g)?.filter((m) => !rewrite.includes(m.slice(1, -1)));
    if (left?.length) throw new Error(`chunk cache: ${file} has chunk URLs nobody will rewrite: ${left.slice(0, 3).join(' ')}`);
    out[name] = { file, sha256: createHash('sha256').update(f.bytes).digest('hex'), size: f.bytes.length, rewrite };
  }
  return out;
}

/**
 * Emit the page and its scripts as a C++ header the shim compiles in, so a phone with no
 * filesystem to serve from can still hand out the whole client.
 */
async function emitCppHeader(assets) {
  // ★★★ BASE64, NOT A C STRING. The page used to be emitted as a raw string literal and served
  // with `std::string kPage(kVibeWebPage)` — i.e. strlen. The WASM Opus decoder's embedded module
  // contains NUL bytes, so the Pi served exactly 233,787 bytes of a 488,109-byte page and stopped:
  // no error at build time, none at run time, just a page that ends mid-script. Escaping the NULs
  // in the JS was the wrong end to fix it (it fails the decoder's own CRC32 — see bundle()).
  // Base64 is pure ASCII, cannot collide with a raw-string delimiter, and carries its own length,
  // so the bytes reach the browser exactly as built whatever they contain.
  // Chunked: MSVC caps string literals at 64 KB and a single 650 KB line is unreadable in a diff.
  // Adjacent string literals concatenate, so this is one literal to the compiler.
  const B64_LINE = 120;
  const literal = (buf) => {
    const b64 = buf.toString('base64');
    const lines = [];
    for (let i = 0; i < b64.length; i += B64_LINE) lines.push(`  "${b64.slice(i, i + B64_LINE)}"`);
    return lines.join('\n');
  };
  const decls = [];
  const rows = [];
  assets.forEach((a, i) => {
    const names = [];
    const lens = [];
    for (const [k, buf] of [['raw', a.raw], ['gz', a.gz], ['br', a.br]]) {
      if (!buf) { names.push('nullptr'); lens.push(0); continue; }
      const n = `kVibeWebA${i}_${k}`;
      decls.push(`static const char ${n}[] =\n${literal(buf)};`);
      names.push(n);
      lens.push(buf.length);
    }
    rows.push(`  { ${JSON.stringify(a.path)}, ${JSON.stringify(a.type)}, { ${names.join(', ')} }, { ${lens.join(', ')} } },`);
  });

  // Safari will NOT use a data: URI favicon — it silently falls back to its default
  // arrow. So the icon is also emitted as raw bytes and served from a real URL
  // (GET /favicon.png). Tiny (~1 KB), and it keeps the page self-contained.
  const favBytes = await readFile(path.join(root, 'assets/vibeserver-favicon.png'));
  const favArr = Array.from(favBytes).map(b => '0x' + b.toString(16).padStart(2, '0'));
  const favLines = [];
  for (let i = 0; i < favArr.length; i += 16) {
    favLines.push('  ' + favArr.slice(i, i + 16).join(', ') + ',');
  }
  const favCpp = `static const unsigned char kVibeFavicon[] = {\n${favLines.join('\n')}\n};\n` +
                 `static const unsigned int kVibeFaviconLen = ${favBytes.length};\n`;

  // PWA install needs an icon of at least 192px; 512 covers every surface (install prompt, dock,
  // task switcher) from one file, and browsers scale down happily.
  const iconBytes = await readFile(path.join(root, 'assets/vibeserver-art.png'));
  const iconArr = Array.from(iconBytes).map(b => '0x' + b.toString(16).padStart(2, '0'));
  const iconLines = [];
  for (let i = 0; i < iconArr.length; i += 16) {
    iconLines.push('  ' + iconArr.slice(i, i + 16).join(', ') + ',');
  }
  const iconCpp = `static const unsigned char kVibeIcon512[] = {\n${iconLines.join('\n')}\n};\n` +
                  `static const unsigned int kVibeIcon512Len = ${iconBytes.length};\n`;

  const N = assets.length;
  const header = `// GENERATED by scripts/build-web.mjs — DO NOT EDIT.
//
// The VibeSDR web client, compiled into the shim so the server can hand out the whole thing from a
// phone with no filesystem. Rebuild with:  node scripts/build-web.mjs
//
// Source: web/client/  — the page (${(assets[0].raw.length / 1024).toFixed(1)} KB) and ${N - 2} script file(s).
//
// ★★★ THE PAGE AND ITS SCRIPTS ARE SEPARATE ASSETS. Asset 0 is the page, asset 1 the same page
//     stamped for the front door, and the rest are the scripts it loads from /vs/ — hashed names,
//     so they are served \`immutable\` and a returning listener fetches only the page.
// ★★ EACH IN UP TO THREE ENCODINGS, compressed at build time: identity, gzip, brotli. The server
//    has no compressor; it picks the smallest one the client says it accepts.
// ★★★ Base64, because the scripts CONTAIN NUL BYTES (the WASM Opus decoder embeds its module as a
//     binary string). As a C string the page was served with strlen() and silently truncated to
//     the first one — 233 KB of 488 KB, with no error anywhere. Each body is decoded once, on first
//     use, by vibeWebAssetBody(), and knows its own length.
#pragma once

#include <mutex>
#include <string>

enum VibeWebEnc { kVibeEncIdentity = 0, kVibeEncGzip = 1, kVibeEncBrotli = 2 };

struct VibeWebAsset {
  const char* path;        // URL path below the page's base ("/vs/app-….js"); "" for the two pages
  const char* type;        // Content-Type
  const char* b64[3];      // by VibeWebEnc; nullptr = not carried in that encoding
  unsigned int len[3];     // decoded length of each
};

${decls.join('\n')}

static const VibeWebAsset kVibeWebAssets[] = {
${rows.join('\n')}
};
static const int kVibeWebAssetCount = ${N};
static const int kVibeWebPageIdx = 0;       // the receiver page
static const int kVibeWebDoorPageIdx = 1;   // the same page, stamped data-frontdoor

/** Asset \`idx\` in encoding \`enc\`, decoded once on first use and kept. Empty if not carried. */
inline const std::string& vibeWebAssetBody(int idx, int enc) {
  static std::once_flag once[${N}][3];
  static std::string body[${N}][3];
  std::call_once(once[idx][enc], [idx, enc] {
    const char* p = kVibeWebAssets[idx].b64[enc];
    if (!p) return;
    static const char kT[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    signed char rev[256];
    for (int i = 0; i < 256; i++) rev[i] = -1;
    for (int i = 0; i < 64; i++) rev[(unsigned char)kT[i]] = (signed char)i;
    std::string& out = body[idx][enc];
    out.reserve(kVibeWebAssets[idx].len[enc]);
    unsigned int acc = 0;
    int bits = 0;
    for (; *p; ++p) {
      const signed char v = rev[(unsigned char)*p];
      if (v < 0) continue;                       // '=' padding and any stray whitespace
      acc = (acc << 6) | (unsigned int)v;
      bits += 6;
      if (bits >= 8) {
        bits -= 8;
        out.push_back((char)((acc >> bits) & 0xFF));
      }
    }
  });
  return body[idx][enc];
}

/** The asset served at \`path\` (below the page's base), or -1. The pages have no path. */
inline int vibeWebAssetFind(const std::string& path) {
  if (path.empty()) return -1;
  for (int i = 0; i < kVibeWebAssetCount; i++)
    if (path == kVibeWebAssets[i].path) return i;
  return -1;
}

/** The smallest encoding of asset \`idx\` this client accepts. Identity is always carried. */
inline int vibeWebPickEnc(int idx, bool acceptsBr, bool acceptsGzip) {
  if (acceptsBr && kVibeWebAssets[idx].b64[kVibeEncBrotli]) return kVibeEncBrotli;
  if (acceptsGzip && kVibeWebAssets[idx].b64[kVibeEncGzip]) return kVibeEncGzip;
  return kVibeEncIdentity;
}

/** The receiver page, uncompressed — exactly ${assets[0].raw.length} bytes. */
inline const std::string& vibeWebPage() { return vibeWebAssetBody(kVibeWebPageIdx, kVibeEncIdentity); }

${favCpp}
${iconCpp}
`;
  const dst = path.join(root, 'android/app/src/main/cpp/vibe_web_page.h');
  await writeFile(dst, header);
  console.log(`wrote  ${path.relative(root, dst)}  (${(Buffer.byteLength(header) / 1024).toFixed(0)} KB of source)`);
}

let built = await bundle();

if (process.argv.includes('--serve')) {
  const port = 8080;
  createServer(async (req, res) => {
    if (req.url === '/rebuild') {
      built = await bundle();
      res.writeHead(204).end();
      return;
    }
    // ★ A script: served from THIS build, whatever prefix the page was opened under.
    const m = /^(?:\/r\/[^/]+)?(\/vs\/[^?#]+)/.exec(req.url || '');
    if (m) {
      const a = built.find((x) => x.path === m[1]);
      if (!a) { res.writeHead(404).end(); return; }
      res.writeHead(200, { 'Content-Type': a.type, 'Cache-Control': 'no-store' });
      res.end(a.raw);
      return;
    }
    // ALWAYS re-bundle on load, not just with --dev. A dev server that quietly
    // serves a stale build is worse than none — you end up debugging a page that
    // no longer exists.
    built = await bundle();
    res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8', 'Cache-Control': 'no-store' });
    res.end(built[0].raw);
  }).listen(port, () => {
    console.log(`dev server:  http://localhost:${port}`);
    console.log('(the page asks for the VibeServer host:port + PIN on its splash)');
  });
}
