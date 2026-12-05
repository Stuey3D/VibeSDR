// test-on-tour.mjs — ★★ b101 ON TOUR (Stuart 12-02): a server listed away from its normal location.
//   1. The rule (src/tour.js): AUTO on beyond 25 km and off again on return — on COARSE positions (grid-square centres, the
//      home cut to the precision the listing publishes), Stuart's own examples (Milton Keynes, Leicester, South Holland →
//      Nottingham on; Rushden off), both sides of the threshold; the MANUAL switch; the home country.
//   2. The Worker against a real SQLite built from schema.sql + every migration (test-alias.mjs's D1 shim): register and
//      ping carry homeGrid / onTour; /api/directory and /api/community say onTour + homeCountry; back home → off; an older
//      server that sends nothing is not on tour; a Worker running before migration 0012 lists exactly as before.
//   3. ★★★ PRIVACY: the home grid is in NO response (register, ping, the directory API both ways, the community feed, a slug's
//      page, a dead slug's and an unknown slug's sorry pages, the name check) and in NO row of ANY table — even when a server
//      also stuffs it into its status.
//   4. The page (public/index.html) and the community map (public/community-map.html): the badge text, the parasol glyph in
//      the STATE colour (the spec's exact paths) — and, in a real (headless, MUTED) Edge, the badge in the rendered list and
//      the parasol as the map marker on both maps. Screenshots when a directory is given.
//   node directory/scripts/test-on-tour.mjs [screenshotDir]      (the Edge half is skipped, not failed, without Edge)
import { DatabaseSync } from 'node:sqlite';
import { readFileSync, readdirSync, existsSync, mkdirSync, writeFileSync, mkdtempSync, rmSync, statSync, createReadStream } from 'node:fs';
import { createHmac } from 'node:crypto';
import http from 'node:http';
import net from 'node:net';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { tourOf, tourOut, TOUR_KM } from '../src/tour.js';

const dir = new URL('../', import.meta.url);
const here = path.dirname(fileURLToPath(import.meta.url));
const SHOTS = process.argv[2] || '';
let pass = 0, fail = 0;
const ok = (c, m) => { if (c) { pass++; console.log('   ok  ', m); } else { fail++; console.log('   FAIL', m); } };

/** lat/lon → 6-character Maidenhead (the square a device would publish for that spot). */
function grid6(lat, lon) {
  const L = lon + 180, A = lat + 90;
  const f = (n) => String.fromCharCode(65 + n), s = (n) => String.fromCharCode(97 + n);
  return f(Math.floor(L / 20)) + f(Math.floor(A / 10)) + Math.floor((L % 20) / 2) + Math.floor(A % 10)
    + s(Math.floor((L % 2) * 12)) + s(Math.floor((A % 1) * 24));
}
/** The grid `dx` 6-char cells east and `dy` north of `g`. */
function shift(g, dx, dy) {
  const G = g.toUpperCase();
  const lon = (G.charCodeAt(0) - 65) * 20 + Number(G[2]) * 2 + (G.charCodeAt(4) - 65) / 12 + 1 / 24 + dx / 12 - 180;
  const lat = (G.charCodeAt(1) - 65) * 10 + Number(G[3]) + (G.charCodeAt(5) - 65) / 24 + 1 / 48 + dy / 24 - 90;
  return grid6(lat, lon);
}

// ═══ 1. the rule ═══
console.log('\n== 1. the rule (src/tour.js)');
const KETTERING = grid6(52.40, -0.73), MK = grid6(52.04, -0.76), LEICESTER = grid6(52.63, -1.13), RUSHDEN = grid6(52.29, -0.60);
const SPALDING = grid6(52.79, -0.15), NOTTINGHAM = grid6(52.95, -1.15);
ok(TOUR_KM === 25, 'the threshold is 25 km');
{
  const t = tourOf(MK, KETTERING, false);
  ok(t.onTour === 1 && t.homeCountry === 'GB', `Kettering home, at Milton Keynes: on tour, automatically (${t.km.toFixed(1)} km), home GB`);
  const l = tourOf(LEICESTER, KETTERING, false);
  ok(l.onTour === 1, `…at Leicester: on tour (${l.km.toFixed(1)} km)`);
  const n = tourOf(NOTTINGHAM, SPALDING, false);
  ok(n.onTour === 1, `South Holland home, at Nottingham: on tour (${n.km.toFixed(1)} km)`);
  const r = tourOf(RUSHDEN, KETTERING, false);
  ok(r.onTour === 0 && r.homeCountry === '', `…at Rushden: NOT on tour (${r.km.toFixed(1)} km — inside 25 km), no home country said`);
  const h = tourOf(KETTERING, KETTERING, false);
  ok(h.onTour === 0 && h.km === 0, '★ back home: off again');
}
console.log('-- either side of 25 km, on grid-square centres');
{
  const H = 'IO92PJ';
  const e4 = tourOf(shift(H, 4, 0), H, false), e5 = tourOf(shift(H, 5, 0), H, false);
  ok(e4.onTour === 0 && e4.km < TOUR_KM, `4 squares east: ${e4.km.toFixed(2)} km → off`);
  ok(e5.onTour === 1 && e5.km > TOUR_KM, `5 squares east: ${e5.km.toFixed(2)} km → on`);
  const n5 = tourOf(shift(H, 0, 5), H, false), n6 = tourOf(shift(H, 0, 6), H, false);
  ok(n5.onTour === 0 && n5.km < TOUR_KM, `5 squares north: ${n5.km.toFixed(2)} km → off`);
  ok(n6.onTour === 1 && n6.km > TOUR_KM, `6 squares north: ${n6.km.toFixed(2)} km → on`);
  // ★★★ coarse, never raw GPS: every raw position inside one published square gives the same answer (the rule cannot see
  //     anything finer — it is handed squares), and two raw spots 1 km apart in one square cannot flip it
  const a = grid6(52.401, -0.731), b = grid6(52.409, -0.739);
  ok(a === b && tourOf(a, H, false).km === tourOf(b, H, false).km, `two raw positions in ${a} measure the same distance — the flag cannot split one square`);
}
console.log('-- ★★★ the home square is cut to the precision the listing publishes');
{
  // IO92XA is the far corner of IO92: ~75 km from IO92's centre at six characters…
  const full = tourOf('IO92MM', 'IO92XA', false);
  ok(full.onTour === 1, `at six characters, IO92XA home and IO92MM now: on tour (${full.km.toFixed(1)} km)`);
  // …but a server that publishes only IO92 is compared at four: same square, not on tour — the flag says nothing finer
  const four = tourOf('IO92', 'IO92XA', false);
  ok(four.onTour === 0 && four.km === 0, '★★★ a server listing IO92 is compared with a FOUR-character home: same square → not on tour');
  const four2 = tourOf('IO91', 'IO92XA', false);
  ok(four2.onTour === 1, `…and a different 4-character square is on tour (${four2.km.toFixed(1)} km)`);
  const short = tourOf('IO92XA', 'IO92', false);
  ok(short.onTour === 0, 'a 4-character HOME compares at four characters too');
}
console.log('-- the manual switch, and junk');
{
  ok(tourOf(KETTERING, KETTERING, true).onTour === 2, 'the switch on, at home: on tour (manual)');
  ok(tourOf(KETTERING, '', true).onTour === 2 && tourOf(KETTERING, '', true).homeCountry === '', '…with no home set: on tour, no home country');
  ok(tourOf(KETTERING, KETTERING, 'true').onTour === 0 && tourOf(KETTERING, KETTERING, 1).onTour === 0, 'only a strict true counts ("true", 1 → off)');
  ok(tourOf(MK, KETTERING, true).onTour === 2, 'the switch wins over the rule (still on tour, marked manual)');
  ok(tourOf(KETTERING, undefined, undefined).onTour === 0, 'nothing sent (an older server): not on tour');
  ok(tourOf(KETTERING, 'ZZ99', false).onTour === 0 && tourOf(KETTERING, '<script>', false).onTour === 0, 'a junk home grid: not on tour');
  ok(tourOf('EN70VN', 'IO92PJ', false).homeCountry === 'GB' && tourOf('EN70VN', 'IO92PJ', false).onTour === 1, 'NickB: Ohio now, Northamptonshire home → on tour, home GB');
  ok(JSON.stringify(tourOut({ on_tour: 1, home_country: 'GB' })) === '{"onTour":true,"homeCountry":"GB"}'
     && JSON.stringify(tourOut({ on_tour: 0, home_country: 'GB' })) === '{"onTour":false}'
     && JSON.stringify(tourOut({})) === '{"onTour":false}' && JSON.stringify(tourOut({ on_tour: 2, home_country: 'x<' })) === '{"onTour":true}',
     'tourOut: {onTour:true, homeCountry} away, {onTour:false} at home or before the migration; a bad country is dropped');
}

// ═══ 2. the Worker ═══
console.log('\n== 2. the Worker');
function makeDb(withTour = true) {
  const db = new DatabaseSync(':memory:');
  db.exec(readFileSync(new URL('schema.sql', dir), 'utf8'));
  for (const f of readdirSync(new URL('migrations/', dir)).filter((f) => f.endsWith('.sql')).sort()) {
    if (!withTour && f.startsWith('0012')) continue;
    db.exec(readFileSync(new URL('migrations/' + f, dir), 'utf8'));
  }
  db.exec("ALTER TABLE servers ADD COLUMN verify_note TEXT NOT NULL DEFAULT ''");   // production has it (see test-gone)
  return db;
}
function envFor(db) {
  const stmt = (sql, args = []) => ({
    bind: (...a) => stmt(sql, a),
    first: async () => db.prepare(sql).get(...args) ?? null,
    all: async () => ({ results: db.prepare(sql).all(...args) }),
    run: async () => { const r = db.prepare(sql).run(...args); return { meta: { changes: r.changes } }; },
  });
  return {
    DB: { prepare: (sql) => stmt(sql),
          batch: async (list) => { db.exec('BEGIN'); try { const o = []; for (const s of list) o.push(await s.run()); db.exec('COMMIT'); return o; } catch (e) { db.exec('ROLLBACK'); throw e; } } },
    ASSETS: { fetch: async () => new Response('<html><body>directory page</body></html>', { status: 200, headers: { 'content-type': 'text/html' } }) },
  };
}
const cacheStore = new Map();
globalThis.caches = { default: { match: async () => undefined, put: async () => {} } };   // ★ never cached: every read is fresh
const worker = (await import(new URL('src/index.js', dir))).default;

const KEYS = new Map();   // url → key (each fake server answers the challenge with its own key)
const hmac = (k, m) => createHmac('sha256', k).update(m).digest('hex');
const realFetch = globalThis.fetch;   // ★ kept for the browser's debugging port (section 4)
globalThis.fetch = async (input) => {
  const u = new URL(typeof input === 'string' ? input : input.url);
  const nonce = u.searchParams.get('dirNonce');
  const key = KEYS.get(u.origin) || '';
  if (u.pathname === '/vibeserver.json') {
    return new Response(JSON.stringify({ name: 'x', ...(nonce ? { dirProof: hmac(key, nonce) } : {}) }), { headers: { 'content-type': 'application/json' } });
  }
  return new Response('<html><head><title>receiver</title></head><body>receiver page</body></html>', { headers: { 'content-type': 'text/html; charset=utf-8' } });
};
const BODIES = [];   // ★ every response body, for the privacy sweep
const seen = async (res) => { const t = await res.text(); BODIES.push(t); return { status: res.status, text: t, json: () => JSON.parse(t) }; };
let ipN = 1;
const post = async (env, p, body) => seen(await worker.fetch(new Request(`https://vibeserver.vibesdr.net${p}`, {
  method: 'POST', headers: { 'content-type': 'application/json', 'cf-connecting-ip': `81.2.69.${ipN++}` }, body: JSON.stringify(body) }), env));
const get = async (env, u, accept = 'application/json') => seen(await worker.fetch(new Request(u, { headers: { accept } }), env));
const V4 = { id: 'r1', name: 'RTL-SDR Blog V4', driver: 'rtlsdr', coverage: [[500000, 1766000000]] };
async function register(env, name, url, extra = {}) {
  const r = (await post(env, '/api/directory/register', { name, url, kind: 'tunnel', grid: 'EN70VN', status: { radios: [V4], communityMap: true, communityLayers: ['adsb'] }, ...extra })).json();
  KEYS.set(new URL(url).origin, r.key);
  return r;
}
const ping = async (env, reg, extra = {}) => (await post(env, '/api/directory/ping', { id: reg.id, key: reg.key, ...extra })).json();
const listing = async (env, q = '') => Object.fromEntries((await get(env, `https://vibeserver.vibesdr.net/api/directory${q}`)).json().servers.map((s) => [s.id, s]));
const community = async (env) => Object.fromEntries((await get(env, 'https://vibeserver.vibesdr.net/api/community')).json().servers.map((s) => [s.id, s]));

const HOME = 'IO92PJ';           // ★ the secret: no published square anywhere in this test is in IO92
const db = makeDb(), env = envFor(db);
const st = { radios: [V4], communityMap: true, communityLayers: ['adsb'] };
const nick = await register(env, 'NickB Holiday', 'https://nick-x.trycloudflare.com', { homeGrid: HOME });
ok(nick.key && nick.slug === 'nickb-holiday', 'registered with a home grid');
let p = await ping(env, nick, { grid: 'EN70VN', homeGrid: HOME, onTour: false, status: st });
ok(p.verified === true && p.onTour === true, '★ ping from Ohio with a Northamptonshire home: listed, and the owner is told onTour:true');
let L = await listing(env);
ok(L[nick.id].onTour === true && L[nick.id].homeCountry === 'GB' && L[nick.id].country === 'US',
   `/api/directory: onTour:true, homeCountry GB — and the country follows the CURRENT position (${L[nick.id].country})`);
let C = await community(env);
ok(C[nick.id] && C[nick.id].onTour === true && C[nick.id].homeCountry === 'GB', '/api/community: onTour + homeCountry too');
ok((await listing(env, '?proto=9'))[nick.id].onTour === true, 'the app\'s request (?proto=N) says the same');
ok(Number(db.prepare('SELECT on_tour FROM servers WHERE id = ?').get(nick.id).on_tour) === 1, 'stored as 1 (automatic)');

p = await ping(env, nick, { grid: HOME, homeGrid: HOME, onTour: false, status: st });
L = await listing(env);
ok(p.onTour === false && L[nick.id].onTour === false && !('homeCountry' in L[nick.id]), '★ back home: onTour:false and no home country published');
p = await ping(env, nick, { grid: 'IO92PK', homeGrid: HOME, status: st });   // one square north — still home
ok(p.onTour === false, 'a square away (inside 25 km): still not on tour');
p = await ping(env, nick, { grid: HOME, homeGrid: HOME, onTour: true, status: st });
L = await listing(env);
ok(p.onTour === true && L[nick.id].onTour === true && L[nick.id].homeCountry === 'GB'
   && Number(db.prepare('SELECT on_tour FROM servers WHERE id = ?').get(nick.id).on_tour) === 2, 'the manual switch at home: on tour (stored as 2), home GB');
p = await ping(env, nick, { grid: 'EN70VN', homeGrid: HOME, onTour: false, status: st });
ok(p.onTour === true, 'switch off, away again: on tour by the rule');
p = await ping(env, nick, { status: st });
ok(p.onTour === false && (await listing(env))[nick.id].onTour === false && (await listing(env))[nick.id].grid === 'EN70VN',
   'a ping that says nothing about home: not on tour (the rule needs a home), position kept');

const old = await register(env, 'Older Server', 'https://old-x.trycloudflare.com');
const po = await ping(env, old, { grid: 'FN31PR', status: st });
L = await listing(env);
ok(po.verified === true && L[old.id] && L[old.id].onTour === false && !('homeCountry' in L[old.id]), '★ an older server that sends nothing: listed, not on tour');

console.log('-- a Worker running before migration 0012');
{
  const db0 = makeDb(false), env0 = envFor(db0);
  const r0 = await register(env0, 'Before Migration', 'https://pre-x.trycloudflare.com', { homeGrid: HOME });
  const p0 = await ping(env0, r0, { grid: 'EN70VN', homeGrid: HOME, onTour: true, status: st });
  const L0 = await listing(env0), C0 = await community(env0);
  ok(r0.key && p0.verified === true && !('onTour' in p0), 'registers and pings as before (no onTour in the answer)');
  ok(L0[r0.id] && L0[r0.id].onTour === false && C0[r0.id] && C0[r0.id].onTour === false, 'listed on both feeds, not on tour');
  ok(!JSON.stringify(db0.prepare('SELECT * FROM servers').all()).includes(HOME), 'and the home grid is stored nowhere there either');
}

// ═══ 3. privacy ═══
console.log('\n== 3. ★★★ the home grid never leaves the Worker');
{
  // ★ A fresh directory whose servers are all AWAY (a server AT home publishes its home square as its position — that is
  //   the listing, not a leak), every response from here on collected.
  BODIES.length = 0;
  const db = makeDb(), env = envFor(db);
  const nick = await register(env, 'NickB Holiday', 'https://nick3-x.trycloudflare.com', { homeGrid: HOME });
  const old = await register(env, 'Older Server', 'https://old3-x.trycloudflare.com');
  await ping(env, old, { grid: 'FN31PR', status: st });
  // a server that ALSO put its home into its status, as a careless client might
  const leaky = await register(env, 'Leaky Client', 'https://leak-x.trycloudflare.com', { homeGrid: HOME, status: { radios: [V4], homeGrid: HOME, home: HOME, communityMap: true, communityLayers: ['adsb'] } });
  await ping(env, leaky, { grid: 'EN70VN', homeGrid: HOME, onTour: false, status: { radios: [V4], homeGrid: HOME, homeLocator: HOME, communityMap: true, communityLayers: ['adsb'] } });
  await ping(env, nick, { grid: 'EN70VN', homeGrid: HOME, status: st });
  // every reader
  await listing(env); await listing(env, '?proto=9'); await community(env);
  await get(env, 'https://nickb-holiday.vibeserver.vibesdr.net/', 'text/html');
  await get(env, 'https://never-was-here.vibeserver.vibesdr.net/', 'text/html');
  await get(env, `https://vibeserver.vibesdr.net/api/directory/name?name=nickb-holiday&locator=EN70VN`);
  await post(env, '/api/directory/delist', { id: old.id, key: old.key });
  await get(env, 'https://older-server.vibeserver.vibesdr.net/', 'text/html');   // the delisted one's sorry page
  const all = BODIES.join('\n');
  const needles = [HOME, HOME.toLowerCase(), HOME.slice(0, 4), HOME.slice(0, 4).toLowerCase()];
  ok(BODIES.length >= 14, `${BODIES.length} responses collected (register, ping, list ×2, community, slug page, sorry pages, name check, delist)`);
  ok(needles.every((n) => !all.includes(n)), `★★★ "${HOME}" (and its square ${HOME.slice(0, 4)}) is in NONE of them`);
  const L2 = await listing(env);
  ok(L2[leaky.id].onTour === true && L2[leaky.id].homeCountry === 'GB', 'the leaky client is still on tour (home country only)');
  const tables = db.prepare("SELECT name FROM sqlite_master WHERE type = 'table'").all().map((r) => r.name);
  const dump = tables.map((t) => JSON.stringify(db.prepare(`SELECT * FROM "${t}"`).all())).join('\n');
  ok(!dump.includes(HOME) && !dump.toLowerCase().includes(HOME.toLowerCase()), `★★★ and in NO row of ANY table (${tables.length} tables) — not even from the status it stuffed it into`);
  ok(!db.prepare("SELECT sql FROM sqlite_master WHERE name = 'servers'").get().sql.includes('home_grid'), 'the servers table has no home_grid column at all');
}

// ═══ 4. the page and the community map ═══
console.log('\n== 4. the page (public/index.html) and the community map (public/community-map.html)');
const html = readFileSync(new URL('public/index.html', dir), 'utf8');
const cmHtml = readFileSync(new URL('public/community-map.html', dir), 'utf8');
function lift(src, name, kind = 'function') {
  const at = src.indexOf(kind === 'function' ? `function ${name}(` : `const ${name} =`);
  if (at < 0) throw new Error(`${name} not found`);
  const arrow = src.indexOf('=>', at);
  if (kind !== 'function' && src.slice(arrow + 2).trimStart()[0] !== '{') return src.slice(at, src.indexOf('\n', arrow) + 1);
  let i = src.indexOf('{', kind === 'function' ? at : arrow), depth = 0;
  for (; i < src.length; i++) { if (src[i] === '{') depth++; else if (src[i] === '}' && --depth === 0) break; }
  return src.slice(at, i + 1);
}
const SPEC = ['<path d="M3 10a9 7 0 0 1 18 0z"/>', '<path d="M12 10v11"/>', '<path d="M7.5 10c0-3 1.5-5.5 4.5-7M16.5 10c0-3-1.5-5.5-4.5-7"/>',
  '<rect x="14" y="15" width="7" height="5" rx="1"/>', '<path d="M19 15l1.5-2.5"/>'];
{
  // eslint-disable-next-line no-new-func
  const P = new Function(`const esc = (s) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
    let countryNames = null; try { countryNames = new Intl.DisplayNames(['en-GB'], { type: 'region' }); } catch {}
    ${lift(html, 'countryName', 'const')}
    ${lift(html, 'radioGlyph')}\n${lift(html, 'tourGlyph')}\n${lift(html, 'tourText')}\n${lift(html, 'tourTag')}\n${lift(html, 'serverGlyph', 'const')}
    return { radioGlyph, tourGlyph, tourText, tourTag, serverGlyph };`)();
  ok(P.tourText({ onTour: true, homeCountry: 'GB' }) === 'On tour · home United Kingdom', `the badge: "${P.tourText({ onTour: true, homeCountry: 'GB' })}"`);
  ok(P.tourText({ onTour: true }) === 'On tour' && P.tourText({ onTour: false, homeCountry: 'GB' }) === '' && P.tourText({}) === '', '…"On tour" with no home country; nothing at home or from an older Worker');
  ok(P.tourTag({ onTour: true, homeCountry: 'GB' }).includes('class="tag tour"') && P.tourTag({}) === '', 'the tag is drawn only while on tour');
  for (const [k, col] of Object.entries({ free: '#28A745', busy: '#e05050', temp: '#4fc3f7', down: '#6b7785' })) {
    const g = P.tourGlyph(col, 24);
    ok(g.includes(`stroke="${col}"`) && g.includes(`<circle cx="16.3" cy="17.5" r=".8" fill="${col}"/>`) && SPEC.every((x) => g.includes(x))
       && g.includes('viewBox="0 0 24 24"') && g.includes('stroke-width="1.8"') && g.includes('stroke-linecap="round"') && g.includes('stroke-linejoin="round"')
       && g.includes('drop-shadow(0 0 2px rgba(0,0,0,.9))') && !/orange|#ff8|#f80/i.test(g), `the parasol in the ${k} colour ${col}: the spec's paths, stroke 1.8 round, radioGlyph's shadow`);
  }
  ok(P.serverGlyph({ onTour: true }, '#e05050', 18).includes('M3 10a9 7') && !P.serverGlyph({ onTour: false }, '#e05050', 18).includes('M3 10a9 7'), 'the list row draws the parasol only for an on-tour server');
  ok(/group\.every\(\(g\) => g\.onTour === true\) \? tourGlyph\(glyphCol, 24\)/.test(html), 'the map marker: the parasol, in the group\'s state colour');
  ok(/data-glyph="tour"/.test(html), 'the legend names it');
  ok(cmHtml.includes('s.onTour === true ? TOUR_PATHS : RADIO_PATHS') && SPEC.every((x) => cmHtml.includes(x)), 'the community map\'s receiver icon: the same paths when on tour');
}

// ── in a real browser ──
const EDGE = process.env.EDGE || '/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge';
if (!existsSync(EDGE)) { console.log('   .. Edge not found — the rendered half is not run'); }
else {
  if (SHOTS) mkdirSync(SHOTS, { recursive: true });
  const PUB = path.join(here, '..', 'public');
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
  const T = mkdtempSync(path.join(os.tmpdir(), 'ontour-'));
  const procs = [];
  process.on('exit', () => { for (const q of procs) { try { q.kill('SIGKILL'); } catch {} } try { rmSync(T, { recursive: true, force: true }); } catch {} });
  setTimeout(() => { console.log('   FAIL deadline (180 s)'); process.exit(1); }, 180000).unref();
  // ★ the listing the browser sees is the Worker's OWN answer, built above (plus a full on-tour server and an ordinary one)
  const now = Math.floor(Date.now() / 1000);
  await ping(env, nick, { grid: 'EN70VN', homeGrid: HOME, onTour: false, status: st });   // away again (section 2 ended at home)
  const busyTour = await register(env, 'Caravan RSP', 'https://van-x.trycloudflare.com');
  await ping(env, busyTour, { grid: 'EN71AB', homeGrid: 'JO22', status: { radios: [V4], listeners: 4, maxListeners: 4, communityMap: true, communityLayers: ['adsb'] } });
  const home = await register(env, 'Home Station', 'https://home-x.trycloudflare.com');
  await ping(env, home, { grid: 'EN80AA', homeGrid: 'EN80AA', status: st });
  const dirList = (await get(env, 'https://vibeserver.vibesdr.net/api/directory')).json();
  // ★ no `address` — the page then reads nothing live from the internet (withLiveCounts skips it); state comes from the listing
  for (const s of dirList.servers) { s.address = null; s.slug = null; s.url = 'http://127.0.0.1:9/'; }
  dirList.you = { country: 'US', lat: 40.9, lon: -84.2 };
  const commList = (await get(env, 'https://vibeserver.vibesdr.net/api/community')).json();
  let DP = 0;   // ★ each receiver's community data is answered (empty) by the stand-in itself, so none reads "not responding"
  const TYPES = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.png': 'image/png' };
  const srv = http.createServer((req, res) => {
    const u = new URL(req.url, 'http://x');
    if (/\/vibeserver\/community\.json$/.test(u.pathname)) {
      res.writeHead(200, { 'content-type': 'application/json', 'access-control-allow-origin': '*' });
      res.end(JSON.stringify({ v: 1, on: true, now: Math.floor(Date.now() / 1000), layers: ["adsb"] }));
      return;
    }
    if (u.pathname.startsWith('/api/')) {
      res.writeHead(200, { 'content-type': 'application/json' });
      res.end(JSON.stringify(u.pathname === '/api/directory' ? dirList : u.pathname === '/api/community' ? commList : { rows: [] }));
      return;
    }
    let p2 = decodeURIComponent(u.pathname);
    if (p2 === '/') p2 = '/index.html';
    if (p2 === '/community-map') p2 = '/community-map.html';
    const f = path.join(PUB, path.normalize(p2).replace(/^(\.\.[/\\])+/, ''));
    if (!f.startsWith(PUB) || !existsSync(f) || statSync(f).isDirectory()) { res.writeHead(404); res.end(); return; }
    const size = statSync(f).size, type = TYPES[path.extname(f)] || 'application/octet-stream';
    const m = /^bytes=(\d+)-(\d*)$/.exec(req.headers.range || '');
    if (m) {
      const a = Number(m[1]), b = m[2] ? Math.min(Number(m[2]), size - 1) : size - 1;
      res.writeHead(206, { 'content-type': type, 'content-range': `bytes ${a}-${b}/${size}`, 'content-length': b - a + 1, 'accept-ranges': 'bytes' });
      createReadStream(f, { start: a, end: b }).pipe(res);
    } else { res.writeHead(200, { 'content-type': type, 'content-length': size }); createReadStream(f).pipe(res); }
  });
  DP = await new Promise((r) => srv.listen(0, '127.0.0.1', () => r(srv.address().port)));
  for (const s of commList.servers) s.url = `http://127.0.0.1:${DP}`;
  const cdpPort = await new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const q = s.address().port; s.close(() => res(q)); }); });
  procs.push(spawn('nice', ['-n', '10', EDGE, '--headless=new', '--mute-audio', '--disable-audio-output', '--no-first-run', '--no-default-browser-check',
    '--disable-extensions', '--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist',
    `--remote-debugging-port=${cdpPort}`, `--user-data-dir=${path.join(T, 'browser')}`, '--window-size=1280,900', 'about:blank'], { stdio: 'ignore' }));
  let target;
  for (let i = 0; i < 60 && !target; i++) { try { target = (await (await realFetch(`http://127.0.0.1:${cdpPort}/json`)).json()).find((t) => t.type === 'page'); } catch {} if (!target) await sleep(250); }
  const ws = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((r) => (ws.onopen = r));
  let id = 0; const pending = new Map();
  ws.onmessage = (ev) => { const m = JSON.parse(ev.data); if (m.id && pending.has(m.id)) { pending.get(m.id)(m); pending.delete(m.id); } };
  const call = (method, params = {}) => new Promise((r) => { const n = ++id; pending.set(n, r); ws.send(JSON.stringify({ id: n, method, params })); });
  const js = async (expr) => (await call('Runtime.evaluate', { expression: expr, awaitPromise: true, returnByValue: true })).result?.result?.value;
  const until = async (expr, ms = 20000) => { const end = Date.now() + ms; while (Date.now() < end) { if (await js(expr)) return true; await sleep(200); } return false; };
  const shot = async (name, clip) => { if (!SHOTS) return; const s = await call('Page.captureScreenshot', { format: 'png', ...(clip ? { clip: { ...clip, scale: 1 } } : {}) }); writeFileSync(path.join(SHOTS, name), Buffer.from(s.result.data, 'base64')); };
  await call('Runtime.enable'); await call('Page.enable');
  try {
    console.log('-- the directory page, rendered');
    await call('Page.navigate', { url: `http://127.0.0.1:${DP}/` });
    ok(await until(`document.querySelectorAll('details.srv').length >= 4`, 30000), 'the list drew the servers');
    // open every country card and every server row, so the badges are on screen
    await js(`document.querySelectorAll('details').forEach((d) => d.open = true), true`);
    const tags = await js(`[...document.querySelectorAll('.tag.tour')].map((t) => t.textContent.trim())`);
    ok(Array.isArray(tags) && tags.includes('On tour · home United Kingdom') && tags.includes('On tour · home Netherlands'),
       `the "On tour · home <country>" badges in the list: ${JSON.stringify(tags)}`);
    const rowGlyph = await js(`(() => { const d = [...document.querySelectorAll('details.srv')].find((x) => x.textContent.includes('Caravan RSP'));
      const g = d && d.querySelector('summary .dot svg'); return g ? g.outerHTML : ''; })()`);
    ok(rowGlyph.includes('M3 10a9 7') && rowGlyph.includes('stroke="#e05050"'), 'the full on-tour server\'s row: the parasol, in BUSY red');
    const homeGlyph = await js(`(() => { const d = [...document.querySelectorAll('details.srv')].find((x) => x.textContent.includes('Home Station'));
      return d ? d.querySelector('summary .dot svg').outerHTML + '|' + !!d.querySelector('.tag.tour') : ''; })()`);
    ok(homeGlyph && !homeGlyph.includes('M3 10a9 7') && homeGlyph.endsWith('|false'), 'a server at home: the radio, no badge');
    // ★ what the page DREW (its own source mentions squares like IO92 in comments): the list, and every marker's popup
    const pageText = await js(`document.getElementById('list').innerHTML + JSON.stringify(dirListSeen())`.replace('dirListSeen()', 'ALL'));
    ok(!pageText.includes(HOME) && !pageText.includes(HOME.slice(0, 4)), '★★★ the rendered list and the page\'s copy of the listing hold no home grid');
    const row = await js(`(() => { const d = [...document.querySelectorAll('details.srv')].find((x) => x.textContent.includes('NickB Holiday'));
      d.scrollIntoView({ block: 'center' }); const r = d.querySelector('summary').getBoundingClientRect(); return { x: 0, y: Math.max(0, r.top - 70) + scrollY, width: 1280, height: 200 }; })()`);
    await sleep(300);
    await shot('on-tour-list-badge.png', row);
    // the map: zoom to Ohio, where the three on-tour servers are listed (EN70/EN71) and the one at home (EN80)
    const mapUp = await until(`typeof map !== 'undefined' && !!document.querySelector('.mkGlyph')`, 30000);
    ok(mapUp, 'the map drew its markers');
    await js(`document.getElementById('map').scrollIntoView({ block: 'center' }), map.setView([40.6, -83.2], 8), true`);
    await sleep(1500);
    const marks = await js(`[...document.querySelectorAll('.mkGlyph')].map((m) => ({ tour: !!m.querySelector('svg.tourGlyph'), html: m.innerHTML, title: m.getAttribute('title') }))`);
    const tours = (marks || []).filter((m) => m.tour);
    ok(tours.length >= 2, `the map: ${tours.length} parasol marker(s) among ${(marks || []).length}`);
    ok(tours.some((m) => m.html.includes('stroke="#e05050"')) && tours.some((m) => m.html.includes('stroke="#28A745"')),
       '★ the parasol keeps the STATE colour: red for the full one, green for the free one');
    ok((marks || []).some((m) => !m.tour && m.html.includes('M14.6 8.5 19.3 3.2')), 'the server at home keeps the plain radio');
    const mr = await js(`(() => { const r = document.getElementById('map').getBoundingClientRect(); return { x: Math.max(0, r.left), y: Math.max(0, r.top) + scrollY, width: Math.min(1280, r.width), height: Math.min(900, r.height) }; })()`);
    await shot('on-tour-directory-map.png', mr);
    // the legend
    const lg = await js(`(() => { const e = document.querySelector('.legend .lg[data-glyph="tour"]'); if (!e) return null; e.scrollIntoView({ block: 'center' }); const r = e.parentElement.getBoundingClientRect(); return { x: r.left, y: r.top + scrollY, width: Math.min(1280, r.width), height: r.height }; })()`);
    ok(!!lg, 'the legend shows "On tour"');
    if (lg) { await sleep(200); await shot('on-tour-legend.png', lg); }

    console.log('-- the community map, rendered');
    await call('Page.navigate', { url: `http://127.0.0.1:${DP}/community-map` });
    ok(await until(`typeof SERVERS !== 'undefined' && SERVERS.length >= 3 && typeof GLVM !== 'undefined' && GLVM && GLVM.map && GLVM.map.loaded()`, 30000), 'the community map loaded its receivers');
    await until(`SERVERS.length >= 3 && SERVERS.every((s) => s.unreachable === false)`, 20000);   // ★ each one's (empty) data answered
    const rx = await js(`(() => { const s = SERVERS.find((x) => x.name === 'NickB Holiday'), b = SERVERS.find((x) => x.name === 'Caravan RSP'), h = SERVERS.find((x) => x.name === 'Home Station');
      return { t: RX_SVG(s, false), b: RX_SVG(b, false), h: RX_SVG(h, false) }; })()`);
    if (!(rx && rx.t.includes('M3 10a9 7') && rx.t.includes('28A745'))) console.log(rx && rx.t, '      (receivers:', JSON.stringify(await js(`SERVERS.map((s) => [s.name, s.onTour, s.pin, s.unreachable, s.why, s.url, s.listeners, s.maxListeners, s.temporary])`)), ')');
    ok(rx && rx.t.includes('M3 10a9 7') && rx.t.includes('stroke="#28A745"'), 'the on-tour receiver\'s icon: the parasol in free green');
    ok(rx && rx.b.includes('M3 10a9 7') && rx.b.includes('stroke="#e05050"'), '…the full one: the parasol in busy red');
    ok(rx && !rx.h.includes('M3 10a9 7'), '…the one at home: the radio');
    const feat = await js(`(() => { const src = GLVM.map.getSource('cm-rx') || null; return !!src; })()`);
    await js(`GLVM.map.jumpTo({ center: [-83.4, 40.9], zoom: 7 }), true`);
    await js(`new Promise((r) => { GLVM.map.once('idle', () => r(true)); GLVM.map.triggerRepaint(); setTimeout(() => r(false), 8000); })`);
    const drawn = await js(`(() => { try { return GLVM.map.queryRenderedFeatures().filter((f) => String(f.properties && f.properties.id).startsWith('rx:')).map((f) => f.properties.id + '=' + f.properties.ic); } catch (e) { return String(e); } })()`);
    ok(Array.isArray(drawn) && drawn.length >= 2, `the receivers are drawn on the GPU map (${Array.isArray(drawn) ? drawn.length : drawn})${feat ? '' : ''}`);
    await shot('on-tour-community-map.png');
  } finally {
    ws.close();
    srv.close();
  }
}

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
