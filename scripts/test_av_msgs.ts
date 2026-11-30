// test_av_msgs.ts — ★★★ beta97 hotfix THE DATALINK MESSAGES LIST from the server's log (src/services/avMsgs.ts; the server's
// half: vibeserver/test-avi-msglog.cpp). Every message counted (two from one aircraft between updates → two rows), the
// window following the map's time filter, the ceiling by device memory, the backfill + live de-duplicated, the tab's words,
// and an older server's fallback (no log → the live feed, "since opened").   npx tsx scripts/test_av_msgs.ts
import { readFileSync } from 'node:fs';
import { parseAvMsgs, avMsgMerge, avMsgCeiling, avMsgWindowS, avMsgInWindow, avMsgToLive, avMsgLabel, avMsgsQuery, avMsgKey, avLogNew, avLogNext, avLogApply, avLogCount, avLogEndWords, type AvMsg, type AvMsgPage } from '../src/services/avMsgs';
import { setClientMapRows, MAP_ROWS } from '../src/utils/mapCeiling';
import { msgFeedUpdate, type LiveMsg } from '../src/services/liveMaps';

let pass = 0, fail = 0;
const ok = (c: unknown, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const now = 1_800_000_000;
const msg = (id: number, ago: number, extra: Partial<AvMsg> = {}): AvMsg => ({ id, t: now - ago, icao: '4CA1B2', reg: '.EI-DCL', flight: 'RYR4KD', src: 'VDL2', label: 'H1', name: 'message to/from crew or ops', ...extra });

console.log('── every message, not each aircraft\'s latest ──');
{
  // the server's page as msgsJson writes it: two messages from one aircraft between two of the app's updates
  const page = parseAvMsgs({ seq: 2, keep: 86400, max: 1500, trunc: false, msgs: [{ id: 2, t: now - 1, icao: '4CA1B2', reg: '.EI-DCL', flight: 'RYR4KD', src: 'VDL2', label: 'QA', name: 'out of gate' },
                                                                                  { id: 1, t: now - 2, icao: '4CA1B2', reg: '.EI-DCL', flight: 'RYR4KD', src: 'VDL2', label: 'H1', text: 'FIRST' }] })!;
  const rows = avMsgMerge([], page.msgs, 500);
  ok(rows.length === 2 && rows[0].id === 2 && rows[1].text === 'FIRST', 'two messages from one aircraft between updates → TWO rows, newest first');
  // the old feed: the same two, seen as one aircraft's count going 0 → 2 between reports — ONE row (why the list showed so few)
  const old = msgFeedUpdate([], new Map(), [{ key: 'a:4CA1B2', who: 'RYR4KD', src: 'VDL2', n: 2, age: 1, label: 'QA' }], now * 1000);
  ok(old.length === 1, `the old feed made ${old.length} row of them (each aircraft's latest on change)`);
  const live: LiveMsg = avMsgToLive(rows[1]);
  ok(live.key === 'a:4CA1B2' && live.who === 'RYR4KD' && live.label === 'H1' && live.text === 'FIRST', 'as the list\'s rows (the aircraft\'s key, so tapping an aircraft still filters to it)');
  ok(avMsgKey(msg(9, 1, { icao: undefined })) === 'a:.EI-DCL', 'no ICAO address: keyed by the registration, as the merged table');
}

console.log('── the window follows the map\'s time filter ──');
{
  ok(avMsgWindowS('1h', now) === 3600 && avMsgWindowS('24h', now) === 86400 && avMsgWindowS('all', now) === 86400, '1 H · 24 H · ALL (all the server keeps: a day)');
  ok(avMsgWindowS('session', now, now - 900) === 900, 'THIS SESSION: since it began');
  const list = [msg(3, 100), msg(2, 4000), msg(1, 90000)];
  ok(avMsgInWindow(list, 3600, now).length === 1 && avMsgInWindow(list, 86400, now).length === 2, 'the list holds only what falls inside the window');
}

console.log('── the ceiling: the device\'s map ceiling (b101 — never 500 for an unknown memory) ──');
{
  setClientMapRows(MAP_ROWS.tiny);
  ok(avMsgCeiling() === 4096 && avMsgCeiling(null) === 4096, 'unknown memory / the smallest device: 4 096 (was 500 — Safari never says its memory)');
  setClientMapRows(MAP_ROWS.full);
  ok(avMsgCeiling() === 32768 && avMsgCeiling(1 * 2 ** 30) === 32768, 'a desktop: 32 768 (the old argument ignored)');
  setClientMapRows(MAP_ROWS.tiny);
  const many = Array.from({ length: 800 }, (_, i) => msg(i + 1, 800 - i));
  const kept = avMsgMerge([], many, 500);
  ok(kept.length === 500 && kept[0].id === 800 && kept[499].id === 301, 'a merge past its ceiling keeps the newest');
}

console.log('── backfill, then live, de-duplicated ──');
{
  const back = Array.from({ length: 5 }, (_, i) => msg(i + 1, 60 - i));
  const live = [msg(4, 56), msg(5, 55), msg(6, 2), msg(7, 1)];   // the first live call overlaps the backfill's newest
  const list = avMsgMerge(avMsgMerge([], back, 500), live, 500);
  ok(list.length === 7 && new Set(list.map((m) => m.id)).size === 7 && list[0].id === 7, 'backfill 1–5 + live 4–7 → 7 messages, each once, newest first');
  ok(avMsgsQuery({ windowS: 3600 }) === '/vibeserver/avmsgs.json?window=3600&max=300' && avMsgsQuery({ windowS: 3600, since: 42 }).endsWith('&since=42'), 'the backfill asks for the window; then only what came after the last number');
  ok(avMsgsQuery({ windowS: 86400, before: 900, key: '.G-EZ AB', max: 1500 }) === '/vibeserver/avmsgs.json?window=86400&max=1500&before=900&key=.G-EZ%20AB', 'before= and key= (encoded)');
}

console.log('── the tab says what it shows ──');
{
  ok(avMsgLabel({ windowS: 3600, shown: 120, capped: false, log: true }) === 'last 1 h', '"MESSAGES · last 1 h"');
  ok(avMsgLabel({ windowS: 86400, shown: 40, capped: false, log: true }) === 'last 24 h', 'ALL: the day the server keeps');
  ok(avMsgLabel({ windowS: 900, shown: 9, capped: false, log: true, session: true }) === 'this session', 'THIS SESSION');
  ok(avMsgLabel({ windowS: 3600, shown: 200, capped: false, log: false }) === 'since opened', 'an older server: "since opened" (the live feed)');
  // ★★★ b101 a v2 server: the window, and N of M ONLY when the device cannot hold them all
  ok(avMsgLabel({ windowS: 86400, held: 600, total: 466000, capped: false, log: true, v2: true, ceiling: 4096 }) === 'last 24 h', 'v2, 600 held of 466 000 but more can be fetched: just "last 24 h" (the count says 466,000)');
  ok(avMsgLabel({ windowS: 86400, held: 4096, total: 466000, capped: false, log: true, v2: true, ceiling: 4096 }) === 'last 24 h \u00b7 4,096 of', 'v2, the device full: "last 24 h · 4,096 of" + the tab\'s count 466,000');
  ok(avMsgLabel({ windowS: 86400, held: 6, total: 6, capped: true, log: true, v2: true, ceiling: 4096 }) === 'last 24 h', '★ Stuart\'s "latest 6 6": a filtered list of 6 says "last 24 h", never "latest 6"');
  ok(avMsgLabel({ windowS: 86400, held: 1500, shown: 6, capped: true, log: true }) === 'latest 1,500', 'an older server, capped: what it HOLDS (1,500), never the filtered 6');
  ok(avMsgLabel({ windowS: 86400, held: 100, total: 100, capped: false, log: true, v2: true, ceiling: 4096, coverS: 7 * 3600 }) === 'last 7 h', 'hours removed for space: says what is held ("last 7 h")');
}

console.log('── one list\'s state: backfill, new, older, a gap, one aircraft (b101) ──');
{
  const pg = (o: Partial<AvMsgPage> & { msgs: AvMsg[] }): AvMsgPage => ({ seq: 0, keep: 86400, trunc: false, v2: true, total: null, more: false, from: null, spaceTrim: false, ...o });
  let st = avLogNew();
  let ask = avLogNext(st, { windowS: 86400, ceiling: 4096, wantOlder: false });
  ok(ask.kind === 'back' && /window=86400&max=1500$/.test(ask.query), `on open: the newest page (${ask.query})`);
  const ids = (a: number, b: number) => Array.from({ length: b - a + 1 }, (_, i) => msg(b - i, (b - i) * -0 + 10));
  st = avLogApply(st, ask, pg({ seq: 5000, total: 5000, more: true, msgs: ids(3501, 5000) }), { windowS: 86400, ceiling: 4096 });
  ok(st.msgs.length === 1500 && st.total === 5000 && st.more && st.v2 && st.cur === 5000, '1 500 held, total 5 000, more on the server');
  ok(avLogCount(st, 1500) === 5000, 'the tab counts the server\'s 5 000');
  ok(avLogEndWords({ drawn: 300, held: 1500, st, ceiling: 4096 }) === 'Showing the newest 300 of 5,000 messages \u2014 scroll for more', 'the end line: more drawn as you scroll');
  ok(avLogEndWords({ drawn: 1500, held: 1500, st, ceiling: 4096 }) === 'Scroll for older messages (3,500 more on the server)', '…then older fetched');
  ask = avLogNext(st, { windowS: 86400, ceiling: 4096, wantOlder: false });
  ok(ask.kind === 'new' && /since=5000/.test(ask.query), 'then every 5 s only what is new');
  ask = avLogNext(st, { windowS: 86400, ceiling: 4096, wantOlder: true });
  ok(ask.kind === 'older' && /before=3501/.test(ask.query) && /max=1500/.test(ask.query), `the end reached: an OLDER page before the oldest held (${ask.query})`);
  st = avLogApply(st, ask, pg({ seq: 5000, total: 5000, more: true, msgs: ids(2001, 3500) }), { windowS: 86400, ceiling: 4096 });
  ok(st.msgs.length === 3000 && st.msgs[2999].id === 2001 && st.total === 5000, '3 000 held, contiguous down to 2 001');
  ask = avLogNext(st, { windowS: 86400, ceiling: 4096, wantOlder: true });
  st = avLogApply(st, ask, pg({ seq: 5000, total: 5000, more: true, msgs: ids(1001, 2000) }), { windowS: 86400, ceiling: 4096 });
  ask = avLogNext(st, { windowS: 86400, ceiling: 4096, wantOlder: true });
  ok(ask.kind === 'older' && /max=96/.test(ask.query), 'the last older page asks only for the room left (96)');
  st = avLogApply(st, ask, pg({ seq: 5000, total: 5000, more: true, msgs: ids(905, 1000) }), { windowS: 86400, ceiling: 4096 });
  ok(st.msgs.length === 4096 && avLogNext(st, { windowS: 86400, ceiling: 4096, wantOlder: true }).kind === 'new', 'the device full: no more older pages asked');
  ok(avMsgLabel({ windowS: 86400, held: st.msgs.length, total: st.total, capped: false, log: true, v2: true, ceiling: 4096 }) === 'last 24 h \u00b7 4,096 of' && avLogCount(st, 4096) === 5000
     && /tap an aircraft/.test(avLogEndWords({ drawn: 4096, held: 4096, st, ceiling: 4096 })), '…and it says so: "4,096 of" 5000, the end line points to an aircraft\'s own list');
  // a gap: a NEW page that could not carry everything since the cursor → start again (never a hole)
  const g = avLogApply(st, { kind: 'new', query: '' }, pg({ seq: 9000, total: 9000, more: true, msgs: ids(8701, 9000) }), { windowS: 86400, ceiling: 4096 });
  ok(g.msgs.length === 0 && g.cur === 0 && avLogNext(g, { windowS: 86400, ceiling: 4096, wantOlder: false }).kind === 'back', 'a gap (a sleeping tab): the list starts again from the newest');
  // the numbers went back (an older server restarted): start again
  const r = avLogApply(st, { kind: 'new', query: '' }, pg({ seq: 12, msgs: [] }), { windowS: 86400, ceiling: 4096 });
  ok(r.cur === 0 && r.msgs.length === 0, 'the server\'s numbers went back: start again');
  // one aircraft: its own state, key= on every call
  let k = avLogNew('4CA97B');
  const ka = avLogNext(k, { windowS: 86400, ceiling: 4096, wantOlder: false });
  ok(/key=4CA97B/.test(ka.query) && ka.kind === 'back', 'a tapped aircraft: its own list, key= (the whole window)');
  k = avLogApply(k, ka, pg({ seq: 5000, total: 270, more: false, msgs: [msg(4990, 5), msg(12, 80000)] }), { windowS: 86400, ceiling: 4096 });
  ok(k.total === 270 && avLogCount(k, 2) === 270 && /key=4CA97B/.test(avLogNext(k, { windowS: 86400, ceiling: 4096, wantOlder: false }).query), 'its total (270) from the server; polls keep the key');
  // an older server (no "v")
  const old = parseAvMsgs({ seq: 9, trunc: true, msgs: [{ id: 9, t: now, src: 'VDL2', label: 'H1' }] })!;
  ok(!old.v2 && old.more && old.total == null, 'an older server: no v2, its trunc read as more, no total');
  const o1 = avLogApply(avLogNew(), { kind: 'back', query: '' }, old, { windowS: 86400, ceiling: 4096 });
  ok(o1.capped && avLogNext(o1, { windowS: 86400, ceiling: 4096, wantOlder: true }).kind === 'new', 'an older server: never asked for older pages (it cannot)');
}

console.log('── an older server degrades to the live feed ──');
{
  ok(parseAvMsgs('<html>404</html>') === null && parseAvMsgs({ msgs: [] }) === null, 'not a log page → null (never trusted)');
  ok(parseAvMsgs({ seq: 3, msgs: [{ id: 'x' }, { id: 2, t: now }, null] })!.msgs.length === 1, 'bad entries dropped');
  const sdr = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
  ok(/if \(!r\.ok\) \{ if \(r\.status === 404\) \{ avLogS\.current = \{ \.\.\.avLogS\.current, ok: false \}/.test(sdr) && /msgFilter\(logMsgs \?\? asMsgs\.current, asMsgKey\)/.test(sdr),
     'a 404 (no log on that server) → the live feed, as before');
  ok(/label: t === 'messages' \? `\$\{TAB_LABEL\[t\]\} \\u00b7 \$\{msgWords\}` : TAB_LABEL\[t\]/.test(sdr), 'the tab: "MESSAGES · <what it shows>"');
  ok(/setInterval\(\(\) => \{ void tick\(\); \}, AV_MSGS_POLL_MS\)/.test(sdr) && /const avLogWanted = airSeaUp && isVibeServer && /.test(sdr), 'asked every 5 s only while a map that can hold datalink messages is up');
}

console.log('── the hosts use the shared state ──');
{
  const sdr = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
  const web = readFileSync(new URL('../web/client/src/main.ts', import.meta.url), 'utf8');
  for (const [nm, src] of [['app', sdr], ['web', web]] as const) {
    ok(/avLogNext\(/.test(src) && /avLogApply\(/.test(src) && /avMsgCeiling\(\)/.test(src), `${nm}: the shared AvLog (next / apply) and the map ceiling`);
    ok(/AV_MSGS_POLL_MS - 250/.test(src), `${nm}: the poll floor on every call (the end of the list and a filter wait for it)`);
    ok(!/deviceMemory\)\) \? |navigator as any\)\.deviceMemory/.test(src.slice(src.indexOf('avLogCeil'), src.indexOf('avLogCeil') + 300)), `${nm}: no deviceMemory guess for the ceiling`);
  }
  ok(/galUrl\(ask\.query\)/.test(web), 'web: this server\'s own HTTP (galUrl), never the Worker');
}

console.log(`test_av_msgs: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
