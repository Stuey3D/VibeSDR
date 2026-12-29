// test-other-servers.mjs — 12-20 "Other servers I host" on the directory: what the Worker keeps of a server's list, and what the page draws.
// Run: node --no-warnings directory/scripts/test-other-servers.mjs
import fs from 'node:fs';
import { otherServersOf, OTHER_SERVER_TYPES } from '../src/index.js';
let pass = 0, fail = 0; const ok = (c, m) => { c ? pass++ : fail++; console.log(`  ${c ? 'ok  ' : 'FAIL'} ${m}`); };
const html = fs.readFileSync(new URL('../public/index.html', import.meta.url), 'utf8');
const src = html.slice(html.indexOf('const OTHER_SERVER_NAMES'), html.indexOf('/* ── otherServers:end'));
const esc = (s) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
const draw = new Function('esc', src + '; return otherServers;')(esc);
const one = [{ type: 'ubersdr', url: 'https://example.org/', desc: 'Full HF' }];
ok(JSON.stringify(otherServersOf({ otherServers: one })) === JSON.stringify({ otherServers: one }), 'a good row is kept as it was sent');
ok(!('otherServers' in otherServersOf({})) && !('otherServers' in otherServersOf({ otherServers: 'x' })) && !('otherServers' in otherServersOf(null)), 'a server with none adds nothing');
const bad = ['javascript:alert(1)', 'data:text/html,x', 'ftp://a.b', 'https://a"onclick=x', 'https://a b', 'https://', "https://a'b", '', 5, null].map((url) => ({ type: 'kiwi', url, desc: 'd' }));
ok(!('otherServers' in otherServersOf({ otherServers: bad })), 'anything that is not a plain web address is dropped');
ok(draw({ otherServers: bad }) === '', '…and the page refuses them again');
ok(otherServersOf({ otherServers: Array(40).fill(one[0]) }).otherServers.length === 12, 'twelve at most');
const x = otherServersOf({ otherServers: [{ type: '<img>', url: 'https://a.b/', desc: '<script>alert(1)</script>' + 'y'.repeat(200) }] }).otherServers[0];
ok(x.type === 'other' && x.desc.length <= 80, 'an unknown type is "other", a long description is cut');
const h = draw({ otherServers: [x, ...one] });
ok(!/<script|<img>/i.test(h) && h.includes('&lt;script&gt;'), 'a description is text, never markup');
ok(h.includes('rel="noopener noreferrer"') && h.includes('target="_blank"') && !h.includes('>https://'), 'links open in a new tab, and the raw address is not shown');
ok(h.includes('Other servers I host') && h.includes('/server-logos/ubersdr.png') && h.includes('<b>UberSDR</b>') && h.includes('Full HF'), 'heading, logo, name and description');
ok(OTHER_SERVER_TYPES.every((t) => fs.existsSync(new URL(`../public/server-logos/${t}.png`, import.meta.url))), 'every type has its logo');
console.log(`test-other-servers: ${pass} passed, ${fail} failed`); process.exit(fail ? 1 : 0);
