/**
 * WHERE THE HIGH DETAIL MAP COMES FROM (src/services/mapglDetailSource.ts) — b102, GitHub #77: the server had the pack, the
 * phone did not, and the app drew the coarse map.
 *
 * Proves the rule — phone current > server current > phone older > server older > none — the Content-Range parse the probe
 * and every range read rely on, the server URL (root /mapgl/, never the directory's Worker), and the byte-bounded LRU.
 *
 * Run: node --no-warnings scripts/test_map_detail_source.ts
 */
import { pickDetailSource, parseContentRange, serverDetailUrl, RangeLru } from '../src/services/mapglDetailSource.ts';

let fails = 0, passes = 0;
const ok = (c: boolean, what: string) => { if (c) passes++; else { fails++; console.error(`FAIL ${what}`); } };

const P = 250319197;
const pick = (phoneInstalled: boolean, phoneCurrent: boolean, serverBytes: number | null) =>
  pickDetailSource({ phoneInstalled, phoneCurrent, serverBytes }, P);

ok(pick(true, true, P) === 'phone', 'phone current beats the server');
ok(pick(true, true, null) === 'phone', 'phone current, server none');
ok(pick(false, false, P) === 'server', '#77: no phone copy, server has it → server');
ok(pick(true, false, P) === 'server', 'phone older, server current → server');
ok(pick(true, false, 123) === 'phone', 'phone older, server older → phone (no data)');
ok(pick(true, false, null) === 'phone', 'phone older, no server pack → phone');
ok(pick(false, false, 123) === 'server', 'no phone copy, server older → server');
ok(pick(false, false, null) === 'none', 'neither → basic map (older servers unchanged)');
ok(pick(false, false, 0) === 'none', 'a zero-size answer is no pack');

ok(JSON.stringify(parseContentRange('bytes 0-126/250319197')) === JSON.stringify({ first: 0, last: 126, total: P }), 'Content-Range parsed');
ok(parseContentRange('bytes */250319197') === null, '416 form is not a range');
ok(parseContentRange(null) === null, 'absent header');
ok(parseContentRange('bytes 10-5/100') === null, 'last before first');
ok(parseContentRange('bytes 0-99/99') === null, 'last past the end');

ok(serverDetailUrl('http://pi.local:8073') === 'http://pi.local:8073/mapgl/vibemap-detail.pmtiles', 'LAN server');
ok(serverDetailUrl('https://abc.trycloudflare.com/r/rtl0/') === 'https://abc.trycloudflare.com/mapgl/vibemap-detail.pmtiles', 'radio path → the machine root');
ok(serverDetailUrl('https://myslug.vibeserver.vibesdr.net') === null, 'never through the directory Worker');
ok(serverDetailUrl('https://localhost') === 'https://localhost/mapgl/vibemap-detail.pmtiles', 'plain host kept');
ok(serverDetailUrl('') === null && serverDetailUrl(null) === null && serverDetailUrl('file:///x') === null, 'not http(s)');
ok(serverDetailUrl('http://user@evil.example') === null, 'no userinfo');

const lru = new RangeLru(10);
lru.set('a', '12345'); lru.set('b', '12345');
ok(lru.size === 10 && lru.get('a') === '12345', 'fits');
lru.set('c', '123');   // evicts the least recent: b (a was just read)
ok(lru.get('b') === undefined && lru.get('a') === '12345' && lru.get('c') === '123' && lru.size <= 10, 'evicts least recent, stays bounded');
lru.set('big', '12345678901');
ok(lru.get('big') === undefined && lru.size <= 10, 'an entry bigger than the budget is not kept');
lru.clear();
ok(lru.size === 0, 'clear');

console.log(`${passes} passed, ${fails} failed`);
if (fails) process.exit(1);
