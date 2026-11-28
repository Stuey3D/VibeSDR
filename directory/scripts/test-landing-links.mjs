// beta98 MAPS / GALLERY links beside LISTEN (Stuart 11-28: "sharing and maps need an option for showing the gallery and map
// buttons on the landing screen, and I am thinking of adding a direct link in the directory too").
//
//   node directory/scripts/test-landing-links.mjs
//
// ★ What has to hold:
//   1. the Worker keeps `dirMaps` / `dirGallery` from a server's status only as strict booleans, and an older server
//      (neither sent) stays without them;
//   2. the page draws MAPS / GALLERY only when the listing says true — neither for an older server or false, MAPS alone
//      when only maps is on — each pointing at the server's OWN address (the LISTEN address) with ?open=map / ?open=gallery;
//   3. no request is made to draw them (the page's functions read only the listing it already has).
import { readFileSync } from 'node:fs';
import { landingViewersOf } from '../src/index.js';

let pass = 0, fail = 0;
const ok = (c, m) => { if (c) { pass++; console.log('   ok  ', m); } else { fail++; console.log('   FAIL', m); } };

console.log('\nThe Worker keeps the two flags');
{
  const d = (x) => JSON.stringify(landingViewersOf(x));
  ok(d({ dirMaps: true, dirGallery: true }) === '{"dirMaps":true,"dirGallery":true}', 'both true kept');
  ok(d({ dirMaps: true, dirGallery: false }) === '{"dirMaps":true,"dirGallery":false}', 'maps only kept');
  ok(d({ dirMaps: false, dirGallery: false }) === '{"dirMaps":false,"dirGallery":false}', 'both false kept');
  ok(d({}) === '{}' && d(null) === '{}' && d(undefined) === '{}', '★ an older server: nothing said, nothing invented');
  ok(d({ landingGallery: true, landingMaps: true }) === '{}', 'other names are not these flags');
  ok(d({ dirMaps: 'true', dirGallery: 1 }) === '{}', 'a string or a number is not a boolean: dropped');
  ok(d({ dirMaps: '<script>', dirGallery: { x: 1 } }) === '{}', 'junk dropped');
  ok(d({ dirMaps: null, dirGallery: [] }) === '{}', 'null / array dropped');
}
{
  const src = readFileSync(new URL('../src/index.js', import.meta.url), 'utf8');
  ok(/\.\.\.landingViewersOf\(status\)/.test(src), 'list() spreads landingViewersOf(status) into each listed server');
}

// ── The page's own functions, lifted out of index.html and run as written ────────────────────────────────
const html = readFileSync(new URL('../public/index.html', import.meta.url), 'utf8');
function lift(name) {
  const at = html.indexOf(`function ${name}(`);
  if (at < 0) throw new Error(`${name} not found in index.html`);
  let i = html.indexOf('{', at), depth = 0;
  for (; i < html.length; i++) {
    if (html[i] === '{') depth++;
    else if (html[i] === '}' && --depth === 0) break;
  }
  return html.slice(at, i + 1);
}
const escAt = html.indexOf('const esc = ');
const escLine = html.slice(escAt, html.indexOf('[c]));', escAt) + 6);
let fetched = 0;
const fakeFetch = () => { fetched++; return Promise.reject(new Error('no network in this test')); };
// eslint-disable-next-line no-new-func
const { viewerLinks, viewerUrl } = new Function('fetch',
  `${escLine}\n${lift('listenUrl')}\n${lift('viewerUrl')}\n${lift('viewerLinks')}\nreturn { viewerLinks, viewerUrl };`)(fakeFetch);

const hrefs = (h) => [...h.matchAll(/href="([^"]*)"/g)].map((m) => m[1].replace(/&amp;/g, '&'));
const labels = (h) => [...h.matchAll(/>([^<]+)<\/a>/g)].map((m) => m[1]);
const srv = (extra) => ({ name: 'Test', address: 'demo-box.vibeserver.vibesdr.net', url: 'https://x.trycloudflare.com', ...extra });

console.log('\nThe page draws them only when allowed');
{
  const both = viewerLinks(srv({ dirMaps: true, dirGallery: true }));
  ok(labels(both).join(',') === 'Maps,Gallery', `both on → MAPS and GALLERY (${labels(both).join(',')})`);
  ok(hrefs(both).join(' ') === 'https://demo-box.vibeserver.vibesdr.net/?open=map https://demo-box.vibeserver.vibesdr.net/?open=gallery',
     `★ each goes to the server's own address, not the tunnel or the Worker: ${hrefs(both).join(' ')}`);
  ok(/target="_blank" rel="noopener noreferrer"/.test(both), 'a new tab with no opener, as LISTEN');
  const maps = viewerLinks(srv({ dirMaps: true, dirGallery: false }));
  ok(labels(maps).join(',') === 'Maps' && hrefs(maps)[0].endsWith('/?open=map'), 'maps only → MAPS alone');
  ok(viewerLinks(srv({ dirMaps: false, dirGallery: false })) === '', 'both false: no links');
  ok(viewerLinks(srv({})) === '', '★ an older server (no flags): no links');
  ok(viewerLinks(srv({ dirMaps: 'true', dirGallery: 1 })) === '', 'only a real true draws a link');
  const galOnly = viewerLinks(srv({ dirMaps: false, dirGallery: true }));
  ok(labels(galOnly).join(',') === 'Gallery', 'each drawn on its own flag (the server ties them, the page does not)');
  ok(viewerLinks(srv({ pin: true, dirMaps: false, dirGallery: false })) === '', '★★★ a WHOLE-SERVER PIN: the server sends false — no links (Stuart 11-28: it blocks everything)');
  ok(labels(viewerLinks(srv({ pin: true, dirMaps: true, dirGallery: true }))).length === 2,
     '★★ a one-radio server whose RADIO has a PIN (listing pin true, the server\'s flags true): the links stay');
  ok(labels(viewerLinks(srv({ radios: [{ id: 'a', pinLocked: true }, { id: 'b', pinLocked: true }], dirMaps: true, dirGallery: true }))).length === 2,
     '★★ every RADIO behind its own PIN: the links stay (the viewers take no radio)');
  ok(viewerLinks(srv({ demo: true, dirMaps: true, dirGallery: true })) === '', 'the simulated demo entry: none');
  ok(viewerLinks(srv({ unreachable: true, dirMaps: true, dirGallery: true })) === '', 'a server not responding: none');
}
console.log('\nThe address');
{
  const h = viewerLinks({ name: 'Direct', url: 'https://radio.example.org:8073/?lang=en', dirMaps: true, dirGallery: true });
  ok(hrefs(h).join(' ') === 'https://radio.example.org:8073/?lang=en&open=map https://radio.example.org:8073/?lang=en&open=gallery',
     `no stable address: the published URL, its own query kept: ${hrefs(h).join(' ')}`);
  ok(viewerLinks({ name: 'Bad', url: 'javascript:alert(1)', dirMaps: true, dirGallery: true }) === '', 'not http(s): no link');
  ok(viewerLinks({ name: 'None', dirMaps: true, dirGallery: true }) === '', 'no address at all: no link');
  ok(viewerUrl(srv({}), 'map') === 'https://demo-box.vibeserver.vibesdr.net/?open=map', 'viewerUrl = the LISTEN address + ?open=');
  ok(!/"/.test(hrefs(viewerLinks({ name: 'q', url: 'https://a.example/"><b>', dirMaps: true }))[0] || ''), 'an awkward URL stays inside its attribute');
}
{
  ok(/>Listen<\/a>`}\$\{viewerLinks\(s\)\}/.test(html), 'the card draws viewerLinks(s) right after LISTEN / PIN REQUIRED');
  ok(fetched === 0, '★ no request made to draw them');
}

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
