// test_other_servers.ts — ★★★ "OTHER SERVERS I HOST" (Stuart 12-20): the clients' rule (src/utils/otherServers.ts), the directory
// Worker's (otherServersOf) and the directory page's drawing (between its otherServers:start/end markers), over the same cases;
// the five copies of the type list agree; every type has its picture on every surface.
//   usage: npx tsx scripts/test_other_servers.ts          (the server's own copy: vibeserver/test-other-servers.cpp)
import fs from 'node:fs';
import { OTHER_SERVER_TYPES, nativeServerType, otherServerRowWhy, otherServersOf, otherServersText, otherServerText } from '../src/utils/otherServers';
import { otherServersOf as workerOf, OTHER_SERVER_TYPES as WORKER_TYPES } from '../directory/src/index.js';
import { SERVER_LOGOS } from '../web/client/src/lazy/serverLogosData';

let pass = 0, fail = 0;
const ok = (c: unknown, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const eq = (a: unknown, b: unknown, what: string) => ok(JSON.stringify(a) === JSON.stringify(b), `${what}${JSON.stringify(a) === JSON.stringify(b) ? '' : ` — got ${JSON.stringify(a)}`}`);
const one = { type: 'ubersdr', url: 'https://radio.example.org/', desc: '0-30MHz RX888' };
const read = (f: string) => fs.readFileSync(new URL(`../${f}`, import.meta.url), 'utf8');
const worker = (l: unknown) => (workerOf({ otherServers: l }) as { otherServers?: unknown[] }).otherServers ?? [];

for (const [who, f] of [['app and web', otherServersOf], ['the Worker', worker]] as const) {
  eq(f([one]), [one], `${who}: a good row is kept as it is`);
  eq(f([{ ...one, type: 'brandnew' }]), [{ ...one, type: 'other' }], `${who}: an unknown type is "other", not lost`);
  for (const bad of ['javascript:alert(1)', 'JavaScript:alert(1)', 'data:text/html,x', 'radio.example.org', 'https://', 'https:///x', 'http://a b', 'https://a"onclick=1', "https://a'b", 'https://a<b', 'ftp://a', '', 7, null, 'https://' + 'a'.repeat(300)])
    eq(f([{ ...one, url: bad }, one]), [one], `${who}: ${JSON.stringify(String(bad).slice(0, 30))} is dropped and the next row stays`);
  eq(f([{ ...one, url: '  HTTP://radio.example.org:8073  ' }])[0], { ...one, url: 'HTTP://radio.example.org:8073' }, `${who}: trimmed; the scheme's case does not matter`);
  ok(f(Array.from({ length: 40 }, () => one)).length === 12, `${who}: at most 12`);
  for (const junk of [undefined, null, 'x', 5, {}, [null, 1, 'a', []]]) eq(f(junk), [], `${who}: ${JSON.stringify(junk) ?? 'undefined'} = none`);
  ok((f([{ ...one, desc: 'x'.repeat(300) }])[0] as typeof one).desc.length === 80, `${who}: the description is cut at 80`);
}
eq(otherServersOf(JSON.stringify([one])), [one], 'the stored text reads the same as the published list');
eq(otherServersText([one, { type: 'owrx', url: 'nope', desc: 'x' }, { type: 'owrx', url: '', desc: '' }]), JSON.stringify([one]), 'the editor stores only usable rows');
eq(otherServersText([]), '', 'no rows = nothing stored');
ok(otherServerRowWhy({ url: '', desc: '' }) === '' && !!otherServerRowWhy({ url: '', desc: 'x' }) && !!otherServerRowWhy({ url: 'radio.org', desc: '' }) && otherServerRowWhy(one) === '', 'the editor says why a row will not be saved, and nothing on an untouched one');
eq(otherServerText({ type: 'owrx', url: one.url, desc: '' }), 'OpenWebRX+', 'no description: the software’s name, never the raw link');
eq(OTHER_SERVER_TYPES.map(([t]) => t).filter((t) => nativeServerType(t)), ['ubersdr', 'owrx', 'kiwi', 'web888', 'fmdx', 'vibeserver'], 'the types the app opens itself');

const want = OTHER_SERVER_TYPES.map(([t]) => t);
const names = Object.fromEntries(OTHER_SERVER_TYPES);
eq(WORKER_TYPES, want, 'the Worker’s types');
const hdr = read('android/app/src/main/cpp/vibe_other_servers.h');
eq([...hdr.slice(hdr.indexOf('t = {'), hdr.indexOf('};', hdr.indexOf('t = {'))).matchAll(/"(\w+)"/g)].map((m) => m[1]), want, 'the server’s types');
const setup = read('android/app/src/main/cpp/vibe_setup_page.h'); const si = setup.indexOf('const OTHER_SERVER_TYPES = [');
eq([...setup.slice(si, setup.indexOf(']];', si) + 2).matchAll(/\["(\w+)", "([^"]+)"\]/g)].map((m) => [m[1], m[2]]), OTHER_SERVER_TYPES, 'the Setup page’s types and names');
const page = read('directory/public/index.html');
const src = page.slice(page.indexOf('/* ── otherServers:start'), page.indexOf('/* ── otherServers:end'));
const esc = (s: unknown) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]!));
const dir = new Function('esc', `${src}\nreturn { draw: otherServers, names: OTHER_SERVER_NAMES };`)(esc) as { draw(s: unknown): string; names: Record<string, string> };
eq(dir.names, names, 'the directory page’s types and names');
for (const t of want) ok(SERVER_LOGOS[t]?.startsWith('data:image/') && fs.existsSync(new URL(`../assets/server-logos/${t}.png`, import.meta.url)) && fs.existsSync(new URL(`../directory/public/server-logos/${t}.png`, import.meta.url)), `${t}: a logo on the web, in the app and on the directory`);
ok(dir.draw({}) === '' && dir.draw({ otherServers: [] }) === '', 'the directory draws no heading for a server with none');
const h = dir.draw({ otherServers: [{ ...one, desc: '<img src=x onerror=1>' }, { ...one, url: 'javascript:1' }, { ...one, type: 'constructor', desc: '' }] });
ok(!h.includes('<img src=x') && !h.includes('javascript:') && h.includes('&lt;img') && h.includes('/server-logos/other.png') && (h.match(/rel="noopener noreferrer"/g) ?? []).length === 2, 'owner text is text, a bad link draws nothing, a strange type gets the plain mark');
ok(h.includes('&gt;</span><span class="otherSrvType">UberSDR<img') && h.includes('in a new tab"><span class="otherSrvType">Other SDR server<img'), 'the software’s name beside its logo; with no description, only those');
ok(h.includes('<b>Other servers I host</b>, clicking these will take you to the servers own page'), 'the heading is Stuart’s words');
console.log(`\n${pass} passed, ${fail} failed`); process.exit(fail ? 1 : 0);
