/* test_gallery_live.ts — ★★ b101 LIVE NOW, the clients' half (src/utils/galleryLive.ts — the web gallery and the app share it;
 * the server half is vibeserver/test-gallery-live.cpp).
 *   · NO CAPABILITY, NO STREAM: an older server's gallery.json (no "live") → no LIVE NOW, no list read, "· N live now" never;
 *     a live.json from nowhere ("live" absent / false) → null.
 *   · The list is sanitised: ids 12 hex, routes /r/<id> only, control characters out of the air's titles.
 *   · The landing's caption: "12 today · newest METEOR 3 h ago · 2 live now" from the ONE read it already makes.
 *   · No tight polling: the list's delay is ≥ 45 s and doubles on failures to 10 min; a dropped socket waits 2 s → 60 s.
 *   · The stream: hello / text / status (+ the clean-up strip's words, the receiver's own) / done / ended / full / gone; a
 *     binary strip's row and PNG; a text delta never duplicates (a reconnect's at:0 replaces).
 *   · The socket's address: the server's root + the item's own radio route.
 * Silent, no network. */
import { applyLiveText, galleryKnowsLive, galleryLiveNow, galleryLiveViewersOf, liveCleanupWords, liveHeading, liveListDelay, liveReconnectDelay,
         liveRowLine, liveItemGone, liveShouldCheck, liveSocketPath, liveStatusWords, liveWatchingLine, parseLiveList, parseLiveMsg, parseLiveStrip, savedItemOf, serverRoot, toWs,
         withLiveNow, GALLERY_LIVE_VIEWERS_DEFAULT, LIVE_LIST_REFRESH_MS } from '../src/utils/galleryLive';
import { galleryOffer } from '../src/services/galleryOffer';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };

async function main() {
  console.log('── capability');
  ok(!galleryKnowsLive({ items: [], enabled: true, qf: true }) && galleryLiveNow({ items: [], liveNow: 3 }) === 0, 'an older server (no "live"): no LIVE NOW, and a stray liveNow is ignored');
  ok(galleryKnowsLive({ live: true, liveNow: 2 }) && galleryLiveNow({ live: true, liveNow: 2 }) === 2, '"live":true, "liveNow":2');
  ok(parseLiveList({ items: [] }) === null && parseLiveList({ live: false, items: [] }) === null && parseLiveList(null) === null, 'live.json without "live":true → nothing');

  console.log('── the list');
  const l = parseLiveList({ live: true, max: 10, watching: 3, items: [
    { id: '0123456789ab', kind: 'wefax', title: 'WEFAX · Northwood\u0007', progress: 'drawing, line 412', o: 'background', p: 'Profile 1', hz: 4610000, started: 1790000000, idle: 2, via: '/r/abc123' },
    { id: 'nothex!!', kind: 'sstv', title: 'x', via: '' },
    { id: 'fedcba987654', kind: 'navtex', title: 'NAVTEX · G · Cullercoats', progress: 'receiving · 312 characters', o: 'live', p: '', via: '../etc' },
    { id: 'aaaaaaaaaaaa', kind: 'navtex', title: 'NAVTEX', progress: 'receiving', o: 'live', p: '', via: '' },
  ] });
  ok(!!l && l.items.length === 2 && l.items[0].id === '0123456789ab' && l.items[1].id === 'aaaaaaaaaaaa', 'bad ids and routes are dropped (2 of 4 kept)');
  ok(!!l && l.items[0].title === 'WEFAX · Northwood ', 'control characters from the air are blanked');
  ok(liveHeading(2) === 'LIVE NOW · 2' && liveWatchingLine(l) === '3 watching now of 10', 'heading "LIVE NOW · 2"; the owner\'s "3 watching now of 10"');
  ok(liveWatchingLine(parseLiveList({ live: true, items: [] })) === '', 'no "watching" (anyone but the owner): no line');
  ok(liveRowLine(l!.items[0]) === 'drawing, line 412 · background decoding (Profile 1)' && liveRowLine(l!.items[1]) === 'receiving · a listener’s decoder',
     `row lines: "${liveRowLine(l!.items[0])}" / "${liveRowLine(l!.items[1])}"`);

  console.log('── the landing caption (the one read it already makes)');
  ok(withLiveNow('12 today', 2) === '12 today · 2 live now' && withLiveNow('12 today', 0) === '12 today' && withLiveNow('', 1) === '1 live now', 'withLiveNow');
  const now = 1790000000;
  const asked: string[] = [];
  const mk = (ans: any) => async (p: string) => { asked.push(p); return ans; };
  const o = await galleryOffer(mk({ enabled: true, since: 86400, total: 12, count: 340, live: true, liveNow: 2, items: [{ k: 'lrpt', t: now - 3 * 3600 - 60, f: 'x.png' }] }), now);
  ok(asked.length === 1 && o.line === '12 today · newest METEOR 3 h ago · 2 live now' && o.liveNow === 2, `"${o.line}" — from one read`);
  const o2 = await galleryOffer(mk({ enabled: true, since: 86400, total: 12, count: 340, items: [{ k: 'lrpt', t: now - 3 * 3600 - 60, f: 'x.png' }] }), now);
  ok(o2.line === '12 today · newest METEOR 3 h ago' && o2.liveNow === 0, 'an older server: the caption as before');
  const o3 = await galleryOffer(mk({ enabled: true, since: 86400, total: 0, count: 0, live: true, liveNow: 1, items: [] }), now);
  ok(o3.show && o3.line === '1 live now', 'nothing kept yet but a chart drawing: the button, "1 live now"');

  console.log('── no tight polling');
  ok(liveListDelay(0) === LIVE_LIST_REFRESH_MS && LIVE_LIST_REFRESH_MS >= 45000, 'the list is read again at most every 45 s');
  ok(liveListDelay(1) === 90000 && liveListDelay(5) === 600000 && liveListDelay(50) === 600000, 'failures double it, to 10 minutes');
  ok(liveReconnectDelay(0) === 2000 && liveReconnectDelay(3) === 16000 && liveReconnectDelay(20) === 60000, 'a dropped socket: 2 s, doubling, at most a minute');

  console.log('── the stream');
  const h = parseLiveMsg('{"t":"hello","id":"0123456789ab","kind":"wefax","title":"WEFAX","o":"background","image":true,"w":905,"ch":1,"rows":150,"h":0,"strip":32,"hz":4610000,"started":1790000000}');
  ok(!!h && h.t === 'hello' && h.image && h.w === 905 && h.ch === 1, 'hello');
  const st = parseLiveMsg('{"t":"status","phase":"receiving chart","mode":"","lines":412,"snr":14.2,"cleanup":{"on":true,"active":true,"note":"radar 40 Hz −16 dB"}}');
  ok(!!st && st.t === 'status' && liveStatusWords(st, 'wefax') === 'receiving chart · line 412 · SNR 14 dB', `status words: "${st && st.t === 'status' ? liveStatusWords(st, 'wefax') : ''}"`);
  ok(!!st && st.t === 'status' && liveCleanupWords(st.cleanup) === 'Auto Interference Removal Active · radar 40 Hz −16 dB', 'the clean-up strip — the receiver\'s own words');
  ok(liveCleanupWords({ on: true, active: false, note: '' }) === 'Auto Interference Removal Standing By' && liveCleanupWords(undefined) === '', '…Standing By; none = no strip (a decoder without it)');
  ok(liveStatusWords({ phase: 'receiving', mode: '', lines: 312 }, 'navtex') === 'receiving · 312 characters', 'NAVTEX counts characters');
  const d = parseLiveMsg('{"t":"done","name":"20261204-031353-wefax-4610k0-ab12.png","title":"WEFAX · Northwood"}');
  ok(!!d && d.t === 'done' && d.name.endsWith('.png'), 'done carries the saved item\'s name');
  const it = savedItemOf(h && h.t === 'hello' ? h : null, d && d.t === 'done' ? d : { name: '', title: '' });
  ok(it.f === '20261204-031353-wefax-4610k0-ab12.png' && it.k === 'wefax' && it.hz === 4610000 && it.t === 1790000000, 'the saved item it becomes (opened in place)');
  ok(parseLiveMsg('{"t":"full","n":10,"max":10}')?.t === 'full' && parseLiveMsg('{"t":"gone"}')?.t === 'gone' && parseLiveMsg('{"t":"ended"}')?.t === 'ended', 'full / gone / ended');
  ok(parseLiveMsg('not json') === null && parseLiveMsg('{"t":"nonsense"}') === null, 'anything else: ignored');
  const png = new Uint8Array([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0, 0, 0, 13]);
  const frame = new Uint8Array(9 + png.length); frame[0] = 1; new DataView(frame.buffer).setUint32(1, 128); new DataView(frame.buffer).setUint32(5, 32); frame.set(png, 9);
  const sp = parseLiveStrip(frame.buffer);
  ok(!!sp && sp.row0 === 128 && sp.rows === 32 && sp.png[1] === 0x50, 'a binary strip: row 128, 32 rows, its PNG');
  ok(parseLiveStrip(new Uint8Array([2, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8])) === null, 'not ours: ignored');
  ok(applyLiveText('', { at: 0, s: 'ZCZC GA12\r\n' }) === 'ZCZC GA12\r\n' && applyLiveText('ZCZC GA12\r\n', { at: 11, s: 'NAV' }) === 'ZCZC GA12\r\nNAV', 'text deltas append at their offset');
  ok(applyLiveText('ZCZC GA12\r\nNAV', { at: 0, s: 'ZCZC GA12\r\nNAVAREA' }) === 'ZCZC GA12\r\nNAVAREA', 'a reconnect\'s snapshot (at 0) replaces — never doubled');

  console.log('── the socket\'s address');
  ok(serverRoot('https://x.trycloudflare.com/r/abc123') === 'https://x.trycloudflare.com' && serverRoot('http://10.0.0.5:8073/') === 'http://10.0.0.5:8073', 'a radio\'s base → its server\'s root');
  ok(toWs('https://x/y') === 'wss://x/y' && toWs('http://x/y') === 'ws://x/y', 'http(s) → ws(s)');
  ok(liveSocketPath({ id: '0123456789ab', via: '/r/abc123' }) === '/r/abc123/vibeserver/gallery/live/ws?id=0123456789ab' && liveSocketPath({ id: '0123456789ab', via: '' }) === '/vibeserver/gallery/live/ws?id=0123456789ab',
     'to the radio process that holds the item');

  console.log('── the owner\'s limit');
  ok(GALLERY_LIVE_VIEWERS_DEFAULT === 10 && galleryLiveViewersOf('') === 10 && galleryLiveViewersOf('0') === 0 && galleryLiveViewersOf('5000') === 1000, '10 by default, 0 = no limit, clamped');

  console.log('── a view that keeps failing stops (retryOrGone, web + app)');
  ok(!liveShouldCheck(0) && !liveShouldCheck(1) && liveShouldCheck(2) && liveShouldCheck(9), 'live.json asked only after two failed reconnects');
  const lj = { live: true, items: [{ id: '0123456789ab', kind: 'wefax', title: 'x', via: '/r/abc' }] };
  ok(!liveItemGone(lj, '0123456789ab'), 'still on LIVE NOW → keep trying');
  ok(liveItemGone(lj, 'fedcba987654') && liveItemGone({ live: true, items: [] }, '0123456789ab'), 'not on LIVE NOW → gone, stop');
  ok(!liveItemGone(null, 'fedcba987654') && !liveItemGone({ items: [] }, 'fedcba987654'), 'no answer / an older server → unknown, keep trying');
  {
    const { readFileSync } = await import('node:fs');
    const web = readFileSync(new URL('../web/client/src/galleryLive.ts', import.meta.url), 'utf8');
    const app = readFileSync(new URL('../src/components/GalleryLiveView.tsx', import.meta.url), 'utf8');
    ok(/liveShouldCheck\(v\.attempt\)/.test(web) && /liveItemGone\(/.test(web), 'web: retryOrGone decides with the shared helpers');
    ok(/liveShouldCheck\(attempt\.current\)/.test(app) && /liveItemGone\(await r\.json\(\), row\.id\)/.test(app)
       && /setNote\(LIVE_LOST_WORDS\); void retryOrGone\(\)/.test(app), 'app: a dropped socket goes through retryOrGone');
  }

  console.log(`\n${pass} passed, ${fail} failed`);
  process.exit(fail ? 1 : 0);
}
void main();
