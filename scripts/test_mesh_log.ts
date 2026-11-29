// test_mesh_log.ts — THE HOURLY MESH LOG, the clients' half (b98; src/utils/meshLog.ts — the web viewer meshLogDom.ts and the
// app's MeshLogView both draw with it). The server half is vibeserver/test-mesh-gallery.cpp.
//   · the parse of the server's lines (the exact line test-mesh-gallery pins), a " · " inside a message, a damaged line
//   · the list's title in the VIEWER's zone (Europe/London in BST and GMT, and America/New_York), UTC on request, "so far"
//   · the network from "mnet", the slot or the title; each network's glyph is one of ours (modeIcons.ts)
//   · channel / network / search filters; the same hour's other networks (≤ 5)
//   · the exports: .txt in the chosen zone; .csv with a header, quotes, and a formula-looking message defused
//   · wiring: the MESH chip on the web page and in the app, the viewers used, the app's TRANSLATE never drawn for a mesh log
import fs from 'node:fs';
import { filterMeshRows, isMeshLog, meshChannels, meshCountOf, meshExportName, meshHopsText, meshIsLive, meshLogCsv, meshLogTitle,
         meshLogTxt, meshNetIconId, meshNetOf, meshNetsOf, mergeMeshRows, parseMeshLog, sameHourItems, MESH_NETS } from '../src/utils/meshLog';
import { modeIconFor } from '../src/utils/modeIcons';

let fail = 0;
const ok = (c: boolean, what: string) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fail++; };

const H14 = Date.UTC(2026, 10, 28, 14) / 1000;   // 2026-11-28 14:00 UTC (GMT: 14:00 in London)
const body = 'MeshCore public messages · 2026-11-28 14:00–15:00 UTC\nEvery public-channel message …\nColumns: time (UTC) · channel · …\n\n'
  + '14:03:12 · Public · Alice · - · 0 · - · 7.5 · -42 · 869.525 · hello from the hill\n'
  + '14:03:17 · Public · Bob · - · 2 · a3 9f · 7.5 · -42 · 869.525 · a · dot inside\n'
  + '14:10:00 · #hamradio · Carol · c0ffee12 · - · - · - · - · - · =SUM(A1)\n'
  + '14:11:00 · broken line\n'
  + '(This hour keeps the first 2000 messages; any later ones are counted in the title, not stored.)\n';
console.log('the parse');
const rows = parseMeshLog(body, H14, 'meshcore');
ok(rows.length === 3, `3 messages; the head, a damaged line and the note skipped (${rows.length})`);
ok(rows[0].t === H14 + 3 * 60 + 12 && rows[0].from === 'Alice' && rows[0].id === '' && rows[0].hops === 0 && rows[0].snr === 7.5 && rows[0].level === -42
   && rows[0].mhz === 869.525 && rows[0].text === 'hello from the hill', 'every field of the server\'s line ("-" = not known)');
ok(rows[1].text === 'a · dot inside' && rows[1].route === 'a3 9f' && meshHopsText(rows[1]) === '2 hops via a3 9f', 'a " · " inside a message is the message; hops + route in words');
ok(meshHopsText(rows[0]) === 'direct' && rows[2].hops === null && rows[2].snr === null && rows[2].mhz === null, 'direct; unknowns are null');

console.log('the title, in the viewer\'s zone');
const it = { k: 'meshlog', t: H14, title: 'MeshCore public · 14:00–15:00 UTC · 37 messages', mnet: 'meshcore', mn: 37, mx: 0, s: 'meshlog-meshcore-2026-11-28-14', f: 'a.txt' };
process.env.TZ = 'Europe/London';
ok(meshLogTitle(it, H14 + 7200) === 'MeshCore public · 14:00–15:00 · 37 messages', `London in November (GMT): ${meshLogTitle(it, H14 + 7200)}`);
ok(meshLogTitle(it, H14 + 600) === 'MeshCore public · 14:00–15:00 · 37 messages so far', 'the hour still running says "so far"');
const summer = { ...it, t: Date.UTC(2026, 6, 1, 14) / 1000 };
ok(meshLogTitle(summer, summer.t + 7200) === 'MeshCore public · 15:00–16:00 · 37 messages', `London in July (BST): ${meshLogTitle(summer, summer.t + 7200)}`);
process.env.TZ = 'America/New_York';
ok(meshLogTitle(it, H14 + 7200) === 'MeshCore public · 09:00–10:00 · 37 messages', `New York: ${meshLogTitle(it, H14 + 7200)}`);
ok(meshLogTitle(it, H14 + 7200, true) === 'MeshCore public · 14:00–15:00 UTC · 37 messages', 'UTC when asked');
ok(meshLogTitle({ ...it, mx: 12, mn: 2000 }, H14 + 7200, true).endsWith('2000 messages · 12 more not stored'), 'past the cap: "12 more not stored"');
process.env.TZ = 'Europe/London';
ok(meshIsLive(it, H14 + 3599) && !meshIsLive(it, H14 + 3600), 'live for exactly its UTC hour');
ok(meshCountOf({ k: 'meshlog', t: H14, title: 'Meshtastic public · 14:00–15:00 UTC · 1 message' }).n === 1, 'the count from the title when an index line has no "mn"');

console.log('the network and its glyph');
ok(meshNetOf(it) === 'meshcore' && meshNetOf({ k: 'meshlog', t: 0, s: 'meshlog-meshtastic-2026-11-28-14' }) === 'meshtastic'
   && meshNetOf({ k: 'meshlog', t: 0, title: 'MeshCom public · …' }) === 'meshcom', 'from "mnet", the slot, or the title');
ok(MESH_NETS.every((n) => !!modeIconFor(meshNetIconId(n))) && !!modeIconFor('meshlog'), 'every network, and the MESH chip, has a glyph');
ok(new Set(MESH_NETS.filter((n) => n !== 'loraaprs').map((n) => modeIconFor(meshNetIconId(n)))).size === 4 && modeIconFor(meshNetIconId('loraaprs')) === 'aprs',
   'each mesh network its own glyph; LoRa APRS wears APRS\'s');
ok(modeIconFor('meshcore') === null && modeIconFor('mesh') === null, 'the bare ids other screens use are untouched (no glyph appears elsewhere)');
ok(isMeshLog(it) && !isMeshLog({ k: 'ism' }), 'isMeshLog');

console.log('filters');
const mt = parseMeshLog('14:20:00 · LongFast · Dave · !a1b2c3d4 · 1 · - · -3.3 · - · 869.525 · LongFast check\n', H14, 'meshtastic');
const all = mergeMeshRows([rows, mt]);
ok(all.length === 4 && all[0].text === 'hello from the hill' && all[3].text === 'LongFast check', 'merged OLDEST first — a chat thread, the newest at the bottom');
ok(meshLogCsv(all).trim().split('\r\n')[1].includes('hello from the hill') && /LongFast check: |LongFast check$/m.test(meshLogTxt(all, 'h', true).trim().split('\n').pop() || ''),
   'the exports in the same order (oldest first)');
ok(meshNetsOf(all).join() === 'meshcore,meshtastic' && filterMeshRows(all, { net: 'meshtastic' }).length === 1, 'the network chips');
ok(meshChannels(rows).join() === 'Public,#hamradio' && filterMeshRows(rows, { channel: '#hamradio' }).length === 1, 'the channel chips, busiest first');
ok(filterMeshRows(all, { query: 'HILL' }).length === 1 && filterMeshRows(all, { query: 'a1b2' }).length === 1 && filterMeshRows(all, { query: 'zzz' }).length === 0,
   'search: text, sender id, any case');
const list = [it, { ...it, f: 'b.txt', mnet: 'meshtastic', s: 'meshlog-meshtastic-2026-11-28-14' }, { ...it, f: 'c.txt', t: H14 - 3600 }, { ...it, f: 'd.txt', k: 'ism' }];
ok(sameHourItems(it, list).map((x) => x.f).join() === 'a.txt,b.txt', 'the same hour\'s other networks (not another hour, not another kind, each network once)');

console.log('the exports');
const txt = meshLogTxt(rows, 'MeshCore public · 14:00–15:00 · 3 messages', false);
ok(txt.includes('Times: Europe/London.') && txt.includes('2026-11-28 14:03:12 · MeshCore · Public · Alice · direct · SNR 7.5 dB: hello from the hill'), '.txt: one line a message, in the chosen zone');
ok(meshLogTxt(rows, 'h', true).includes('Times: UTC.'), '.txt in UTC');
const csv = meshLogCsv(rows);
const lines = csv.trim().split('\r\n');
ok(lines[0] === 'utc,local,network,channel,sender,sender_id,hops,route,snr_db,level_dbfs,mhz,message' && lines.length === 4, '.csv: a header, one row a message');
ok(lines[1].startsWith('2026-11-28T14:03:12Z,2026-11-28 14:03:12,MeshCore,Public,Alice,,0,,7.5,-42,869.525,hello from the hill'), `.csv row: ${lines[1]}`);
ok(lines[3].endsWith(`"'=SUM(A1)"`), '★ a message that looks like a formula is defused (no CSV injection)');
ok(meshExportName('meshcore', H14, 'csv', false) === 'MeshCore public 2026-11-28 1400.csv' && meshExportName('', H14, 'txt', true) === 'Mesh public 2026-11-28 1400 UTC.txt', 'the file names');

console.log('wiring');
const html = fs.readFileSync('web/client/index.html', 'utf8'), main = fs.readFileSync('web/client/src/main.ts', 'utf8') + fs.readFileSync('web/client/src/galleryPanel.ts', 'utf8');   // ★ b100 the gallery's code moved
const app = fs.readFileSync('src/components/GalleryOverlay.tsx', 'utf8');
ok(/data-kind="meshlog">MESH</.test(html) && /#galText, #galMeshList/.test(html), 'the web page: the MESH chip; the list scrolls in the scrollbar lane');
ok(/isMeshLog\(it\)\) \{ galShowMesh\(it, body\); return; \}/.test(main) && /meshLogTitle\(it, Date\.now\(\) \/ 1000\)/.test(main), 'the web: a mesh log opens as its list; its row titled in local time');
ok(/\{ id: 'meshlog', label: 'MESH' \}/.test(app) && /<MeshLogView /.test(app), 'the app: the MESH chip and MeshLogView');
ok(/isImage\(open\) \|\| isMeshLog\(open\)\) return;/.test(app), 'the app: no TRANSLATE key on a mesh log (it would be dead: the list shows the original)');
const setup = fs.readFileSync('android/app/src/main/cpp/vibe_setup_page.h', 'utf8'), sms = fs.readFileSync('src/screens/ServerModeScreen.tsx', 'utf8');
ok(setup.includes('{ id: "lora-meshlog", label: "Keep public mesh messages in the gallery", parent: "lora" }')
   && sms.includes("{ id: 'lora-meshlog', label: 'Keep public mesh messages in the gallery', parent: 'lora' }"), 'the owner\'s switch, under LoRa, on the Setup page and in the app');
const note = (s: string) => /MESHLOG_NOTICE = ["'](.*?)["']\s*\n\s*\+ ["'](.*?)["']\s*\n\s*\+ ["'](.*?)["'];/s.exec(s)?.slice(1).join('');
ok(!!note(setup) && note(setup) === note(sms), 'its note: one text, two readers');

console.log(fail ? `\n${fail} FAILED` : '\nall passed');
process.exit(fail ? 1 : 0);
