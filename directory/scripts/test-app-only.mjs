// test-app-only.mjs — ★★ b100 AN APP-ONLY SERVER (Stuart 11-30: "not sure how the directory handles a setup where the user has
// disabled the web client but enabled advertise on vibesdr.net … if they do the server doesnt get listed on the web directory
// page but it does appear in the app list").
//   1. The Worker, against a real SQLite built from schema + migrations (test-gone.mjs's D1 shim): /api/directory carries
//      `web` — false only when the server said web:false, true for web:true AND for an older server that says nothing; the
//      app's request (?proto=N) gets the same servers as the page's (nothing is filtered server-side). /api/community says it
//      too. A sorry page (dead / unknown address) never suggests an app-only server.
//   2. The page (public/index.html): webListed() drops web:false, keeps true and absent; load() runs every listing through it.
//   3. The community map (public/community-map.js): no LISTEN link for an app-only contributor; others unchanged.
//   4. The website's taste of the directory (website/index.html) filters the same way.
//   5. Both publishers copy vibeserver.json's `web` into what they post (directory.cpp, VibeTunnel.kt) — only when said.
//   node directory/scripts/test-app-only.mjs
import { DatabaseSync } from 'node:sqlite';
import { readFileSync, readdirSync, existsSync } from 'node:fs';
import { createHash } from 'node:crypto';
import vm from 'node:vm';

let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const dir = new URL('../', import.meta.url);
const repo = new URL('../../', import.meta.url);

// ── 1. the Worker ──
console.log('== 1. the Worker');
const db = new DatabaseSync(':memory:');
db.exec(readFileSync(new URL('schema.sql', dir), 'utf8'));
for (const f of readdirSync(new URL('migrations/', dir)).filter((f) => f.endsWith('.sql')).sort()) db.exec(readFileSync(new URL('migrations/' + f, dir), 'utf8'));
db.exec("ALTER TABLE servers ADD COLUMN verify_note TEXT NOT NULL DEFAULT ''");
const stmt = (sql, args = []) => ({ bind: (...a) => stmt(sql, a), first: async () => db.prepare(sql).get(...args) ?? null,
  all: async () => ({ results: db.prepare(sql).all(...args) }), run: async () => ({ meta: { changes: db.prepare(sql).run(...args).changes } }) });
const env = { DB: { prepare: (sql) => stmt(sql), batch: async (l) => { for (const s of l) await s.run(); } }, ASSETS: { fetch: async () => new Response('asset') } };
const cacheStore = new Map();
globalThis.caches = { default: { match: async (k) => { const r = cacheStore.get(k.url); return r ? r.clone() : undefined; }, put: async (k, r) => { cacheStore.set(k.url, r.clone()); } } };
const mod = await import(new URL('src/index.js', dir));
const worker = mod.default;
const T = Math.floor(Date.now() / 1000);
const V4 = { id: 'r1', name: 'RTL-SDR Blog V4', driver: 'rtlsdr', coverage: [[500000, 1766000000]] };
const add = (id, status, o = {}) => db.prepare(`INSERT INTO servers (id,key_hash,name,url,kind,grid,lat,lon,country,status_json,created_at,updated_at,expires_at,slug,verified,until)
    VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)`).run(id, createHash('sha256').update(id).digest('hex'), o.name || id, `https://${id}-x.trycloudflare.com`, 'tunnel',
    'IO92NH', 52.32, -1.38, 'GB', JSON.stringify(status), T - 30 * 86400, o.updated ?? T - 60, o.expires ?? T + 1800, id, 1, 0);
add('apponly', { web: false, radios: [V4], communityMap: true, communityLayers: ['adsb'] }, { name: 'App only' });
add('webon',   { web: true,  radios: [V4], communityMap: true, communityLayers: ['adsb'] }, { name: 'Web on' });
add('older',   { radios: [V4], communityMap: true, communityLayers: ['adsb'] }, { name: 'Older server' });
add('junk',    { web: 'no', radios: [V4] }, { name: 'Junk flag' });
// a dead address, past its hold, whose sorry page suggests others
add('oldone',  { radios: [V4] }, { name: 'Gone one', updated: T - 30 * 86400, expires: T - 30 * 86400 + 1800 });

ok(JSON.stringify(mod.webClientOf({ web: false })) === '{"web":false}', 'webClientOf: web:false → {web:false}');
ok(mod.webClientOf({ web: true }).web === true && mod.webClientOf({}).web === true && mod.webClientOf(null).web === true
   && mod.webClientOf({ web: 'false' }).web === true && mod.webClientOf({ web: 0 }).web === true,
   '★ only an explicit boolean false is app-only: true, absent, null, "false", 0 → web:true (listed as today)');

const get = async (u, init) => { const res = await worker.fetch(new Request(u, init), env); return { status: res.status, text: await res.text() }; };
const byId = (list) => Object.fromEntries((list || []).map((s) => [s.id, s]));
const page = JSON.parse((await get('https://vibeserver.vibesdr.net/api/directory')).text);
const app  = JSON.parse((await get('https://vibeserver.vibesdr.net/api/directory?proto=9')).text);
const P = byId(page.servers), A = byId(app.servers);
ok(P.apponly && P.apponly.web === false, '/api/directory: the app-only server is in the list, saying web:false');
ok(P.webon && P.webon.web === true && P.older && P.older.web === true && P.junk && P.junk.web === true,
   '/api/directory: web:true, an older server (no flag) and a junk flag all say web:true');
ok(A.apponly && A.apponly.web === false && app.servers.length === page.servers.length,
   `★★ the APP's request (?proto=N) gets the app-only server too — same ${app.servers.length} servers as the page's request`);
ok(page.count === page.servers.length, `count is every live server, app-only included (${page.count})`);

const comm = JSON.parse((await get('https://vibeserver.vibesdr.net/api/community')).text);
const C = byId(comm.servers);
ok(C.apponly && C.apponly.web === false && C.webon && C.webon.web === true && C.older && C.older.web === true,
   '/api/community: an app-only contributor still contributes (its map data is not the web client) and says web:false');

const sorry = await get('https://oldone.vibeserver.vibesdr.net/');
const sugg = [...sorry.text.matchAll(/href="https:\/\/([a-z0-9-]+)\.vibeserver\.vibesdr\.net\/"/g)].map((m) => m[1]);
ok(sorry.status === 410 && sugg.includes('webon') && sugg.includes('older'), `the dead address's page suggests web servers (${sugg.join(', ')})`);
ok(!sugg.includes('apponly'), '★★ …and never the app-only one (its address answers 403 to a browser)');
const unknown = await get('https://never-was-here.vibeserver.vibesdr.net/');
const sugg2 = [...unknown.text.matchAll(/href="https:\/\/([a-z0-9-]+)\.vibeserver\.vibesdr\.net\/"/g)].map((m) => m[1]);
ok(unknown.status === 404 && sugg2.length > 0 && !sugg2.includes('apponly'), `an unknown address's page: no app-only suggestion (${sugg2.join(', ')})`);

// ── 2. the directory page ──
console.log('== 2. the directory page (public/index.html)');
const html = readFileSync(new URL('public/index.html', dir), 'utf8');
function lift(src, name) {
  const at = src.indexOf(`function ${name}(`);
  if (at < 0) throw new Error(`${name} not found`);
  let i = src.indexOf('{', at), depth = 0;
  for (; i < src.length; i++) { if (src[i] === '{') depth++; else if (src[i] === '}' && --depth === 0) break; }
  return src.slice(at, i + 1);
}
// eslint-disable-next-line no-new-func
const webListed = new Function(`${lift(html, 'webListed')}\nreturn webListed;`)();
const shown = webListed(page.servers).map((s) => s.id).sort();
ok(JSON.stringify(shown) === JSON.stringify(['junk', 'older', 'webon']), `webListed keeps web:true and no-flag servers, drops web:false (${shown.join(', ')})`);
ok(webListed([{ id: 'x' }, null, { id: 'y', web: false }]).length === 2, 'a listing with no `web` at all (an older Worker) is kept');
ok(/withLiveCounts\(ownAddresses\(webListed\((?:list|Array\.isArray\(d\.servers\) \? d\.servers : \[\])\)\)\)/.test(html),
   '★ load() runs the listing through webListed before ALL is set — list, map, counts and search all read ALL');
ok((html.match(/fetch\('\/api\/directory'\)/g) || []).length === 1, 'the page reads /api/directory in one place only (load)');

// ── 3. the community map ──
console.log('== 3. the community map (public/community-map.js)');
{
  const sandbox = {};
  vm.runInNewContext(readFileSync(new URL('public/community-kit.js', dir), 'utf8') + ';globalThis.CommunityKit = CommunityKit;', sandbox);
  vm.runInNewContext(readFileSync(new URL('public/community-map.js', dir), 'utf8'), sandbox);
  const CM = sandbox.CommunityMap;
  ok(CM.listenUrl(C.apponly) === '', 'no LISTEN link for an app-only contributor');
  ok(CM.listenUrl(C.webon) === 'https://webon.vibeserver.vibesdr.net/' && CM.listenUrl(C.older) === 'https://older.vibeserver.vibesdr.net/',
     'web and older contributors keep their LISTEN link');
  ok(CM.dataUrl(C.apponly, 'https:', ['adsb']).startsWith('https://apponly-x.trycloudflare.com/'), '…and the app-only one is still READ for its map data');
}

// ── 4. the website ──
console.log('== 4. the website (website/index.html)');
{
  const w = readFileSync(new URL('website/index.html', repo), 'utf8');
  ok(/const servers = \(Array\.isArray\(d\.servers\) \? d\.servers : \[\]\)\.filter\(\(s\) => !\(s && s\.web === false\)\);/.test(w),
     'the website\'s directory taste (bar, counts, list) drops web:false the same way');
}

// ── 5. the publishers ──
console.log('== 5. the publishers copy vibeserver.json\'s `web`');
// ★ The directory DEPLOYS from main, whose servers are the 11.x line: the publisher half lives on the V12 tree only (the tree
//   that carries scripts/test-dir-app-only.mjs). On main the Worker/page half above is the whole of it.
if (!existsSync(new URL('scripts/test-dir-app-only.mjs', repo))) console.log('   .. not this tree (main: the directory only) — the publishers are checked on V12');
else {
  const cpp = readFileSync(new URL('vibeserver/directory.cpp', repo), 'utf8');
  const kt = readFileSync(new URL('android/app/src/main/java/com/vibesdr/app/VibeTunnel.kt', repo), 'utf8');
  const shim = readFileSync(new URL('android/app/src/main/cpp/local_sdr_shim.cpp', repo), 'utf8');
  ok(/",\\"web\\":"\s*\n?\s*\+ \(g_vsWebEnabled\.load\(\) \? "true" : "false"\)/.test(shim), 'vibeserver.json says "web" from g_vsWebEnabled (the source)');
  ok(/if \(ident\.find\("\\"web\\":"\) != std::string::npos\)\s*\n\s*j \+= std::string\(",\\"web\\":"\) \+ \(jsonBool\(ident, "web"\) \? "true" : "false"\);/.test(cpp),
     'directory.cpp (Linux/Mac): copies `web` into the posted status, only when vibeserver.json has it');
  ok(/if \(j\.has\("web"\)\) out\.put\("web", j\.optBoolean\("web", true\)\)/.test(kt), 'VibeTunnel.kt (Android): the same');
}

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
