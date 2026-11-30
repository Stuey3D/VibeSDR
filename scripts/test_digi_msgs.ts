// test_digi_msgs.ts — ★★★ b101 THE AMATEUR MAP's MESSAGES, the shared client half (src/services/digiMsgs.ts over avMsgs.ts;
// src/utils/spotDetail.ts — the decoder box's EXPAND / EXPLAIN; the server's half: vibeserver/test-digi-msglog.cpp; the page:
// scripts/test-web-digimsgs.mjs). The answer checked field by field (off-air text cleaned), the AvLog logic on the spots' path,
// the window, the follower's floor and one call at a time, a station's own list, and the EXPAND / EXPLAIN words.
//   npx tsx scripts/test_digi_msgs.ts
import { readFileSync } from 'node:fs';
import { parseDigiMsgs, digiLogNew, digiMsgWindowS, DigiLogFollower, DIGI_MSGS_PATH } from '../src/services/digiMsgs';
import { avLogNew, avLogNext, avLogApply, avLogEndWords, AV_MSGS_PATH } from '../src/services/avMsgs';
import { spotDetailParts, spotMsgLines, fmtSpotTimeSec, bearingDeg } from '../src/utils/spotDetail';
import { explainSpot, showRawUnder } from '../src/utils/amateurExplain';
import { countryForCallsign } from '../src/services/callsignCountry';
import { plainEnglish } from '../src/utils/cwVocab';
import { skimRows, skimRowHtml, skimLiveUrl, SkimLivePoller, SKIM_LIVE_POLL_MS } from '../web/client/src/skimLive';

let pass = 0, fail = 0;
const ok = (c: unknown, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const now = 1_800_000_000;

async function main() {
console.log('── the server\'s answer, checked ──');
{
  const p = parseDigiMsgs({ v: 2, seq: 9, keep: 86400, total: 3, more: false, from: now - 3600, disk: true, msgs: [
    { id: 9, t: now - 15, mode: 'FT8', call: 'dl7arv', grid: 'JO62', band: '20m', snr: -12, hz: 14075123, dt: 0.2, msg: 'CQ DX DL7ARV JO62' },
    { id: 8, t: now - 30, mode: 'PSK31', call: 'OH2BH', band: '20m', snr: 9, hz: 14070500, how: 'CQ' },
    { id: 7, t: now - 45, mode: 'FT8', call: 'M0X<b>Y', snr: 0, hz: 0, msg: 'M0XYZ "\u0001<script> RR73' },
    { id: 0, t: now, mode: 'FT8', call: 'BAD' }, { id: 6, t: now, mode: '', call: 'NOMODE' }, { id: 5, t: now, mode: 'FT8', call: '' }] })!;
  ok(p && p.v2 && p.total === 3 && p.msgs.length === 3, `three kept (no id, no mode, no call: dropped) — ${p?.msgs.length}`);
  ok(p.msgs[0].call === 'DL7ARV' && p.msgs[0].dt === 0.2 && p.msgs[0].msg === 'CQ DX DL7ARV JO62' && p.msgs[0].grid === 'JO62', 'the call upper-cased; DT, message, locator');
  ok(p.msgs[1].how === 'CQ' && p.msgs[1].msg === undefined && p.msgs[1].grid === undefined, 'a skimmer\'s spot: its how, no message');
  ok(p.msgs[2].call === 'M0XBY' && !/[\u0001]/.test(p.msgs[2].msg!), 'off-air text: the call to its whitelist, control bytes gone (escaped where drawn)');
  ok(parseDigiMsgs({ msgs: [] }) === null && parseDigiMsgs('x') === null, 'not a log page: null');
}

console.log('── the AvLog logic on the spots\' path ──');
{
  const st = digiLogNew();
  ok(st.path === DIGI_MSGS_PATH && avLogNext(st, { windowS: 86400, ceiling: 4096, wantOlder: false }).query.startsWith(DIGI_MSGS_PATH + '?window=86400'), 'the backfill asks digimsgs.json, not avmsgs.json');
  ok(!('path' in avLogNew()) && avLogNext(avLogNew(), { windowS: 3600, ceiling: 4096, wantOlder: false }).query.startsWith(AV_MSGS_PATH), 'the datalink\'s list is as it was (no path field, avmsgs.json)');
  const k = digiLogNew('dl7arv');
  ok(k.key === 'DL7ARV' && avLogNext(k, { windowS: 86400, ceiling: 4096, wantOlder: false }).query.includes('&key=DL7ARV'), 'a station\'s list: key= its call');
  const ask = avLogNext(st, { windowS: 86400, ceiling: 4096, wantOlder: false });
  const pg = parseDigiMsgs({ v: 2, seq: 3000, keep: 86400, total: 3000, more: true, msgs: Array.from({ length: 1500 }, (_, i) => ({ id: 3000 - i, t: now - i, mode: 'FT8', call: 'G4ABC', snr: -10, hz: 14074000 })) })!;
  const s1 = avLogApply(st, ask, pg, { windowS: 86400, ceiling: 4096 });
  ok(s1.msgs.length === 1500 && s1.more && s1.cur === 3000 && s1.total === 3000 && s1.path === DIGI_MSGS_PATH, 'the newest page applied; more on the server');
  const older = avLogNext(s1, { windowS: 86400, ceiling: 4096, wantOlder: true });
  ok(older.kind === 'older' && older.query.includes('before=1501') && older.query.startsWith(DIGI_MSGS_PATH), 'an older page: before= the oldest held');
  const reset = avLogApply(s1, { kind: 'new', query: '' }, { ...pg, seq: 10, msgs: [] }, { windowS: 86400, ceiling: 4096 });
  ok(reset.path === DIGI_MSGS_PATH && reset.msgs.length === 0, 'numbers went back (an older server restarted): the list starts again — on the same log');
  ok(/tap a station to see all of its messages/.test(avLogEndWords({ drawn: 4096, held: 4096, st: { ...s1, more: true }, ceiling: 4096, who: 'a station' })), 'the end words: "tap a station"');
}

console.log('── the window ──');
ok(digiMsgWindowS('1h', now) === 3600 && digiMsgWindowS('24h', now) === 86400 && digiMsgWindowS('7d', now) === 86400 && digiMsgWindowS('all', now) === 86400, '1 H = an hour; 24 H, 7 D, 30 D, ALL = the day the log keeps');
ok(digiMsgWindowS('24h', now, now - 600) === 600, 'THIS SESSION: since it began');

console.log('── the follower: the 5 s floor, one call at a time, a station ──');
{
  let t = 1_000_000; const asked: string[] = []; let changes = 0;
  const f = new DigiLogFollower({ ceiling: 4096, now: () => t, wanted: () => true, onChange: () => { changes++; },
    fetchJson: async (q) => { asked.push(q); return { ok: true, status: 200, json: { v: 2, seq: 5, keep: 86400, total: 5, more: false, msgs: [{ id: 5, t: now, mode: 'FT8', call: 'G4ABC', snr: 0, hz: 1 }] } }; } });
  await f.tick(); await f.tick(); t += 1000; await f.tick();
  ok(asked.length === 1 && changes === 1 && f.all.ok === true, `ticks inside 5 s ask once (${asked.length})`);
  t += 5000; await f.tick();
  ok(asked.length === 2 && /since=5/.test(asked[1]), 'after the floor: what is new (since=)');
  f.setKey('g4abc'); f.stop(); t += 5000; await f.tick();
  ok(/key=G4ABC/.test(asked[2]) && f.shown().key === 'G4ABC', 'a station chosen: its own list (key=), shown once answered');
  f.setKey(''); f.stop();
  ok(f.shown() === f.all, '× ALL: every message again');
  const g = new DigiLogFollower({ ceiling: 4096, now: () => t, wanted: () => true, onChange: () => {}, fetchJson: async () => ({ ok: false, status: 404, json: null }) });
  await g.tick(); t += 6000; await g.tick();
  ok(g.all.ok === false, 'an older server (404): no log — the tab is not offered, and it is not asked again');
  const h = new DigiLogFollower({ ceiling: 4096, now: () => t, wanted: () => false, onChange: () => {}, fetchJson: async (q) => { asked.push(q); return { ok: true, status: 200, json: null }; } });
  const n0 = asked.length; await h.tick();
  ok(asked.length === n0, 'not wanted (the window hidden): nothing asked');
}

console.log('── EXPAND and EXPLAIN: the decoder box\'s words ──');
{
  const parts = spotDetailParts({ mode: 'FT8', band: '20m', grid: 'JO62', km: 976.4, bearing: 75.4, tMs: Date.UTC(2026, 10, 30, 16, 12, 45), snr: -12, dt: 0.1, rfHz: 14075450, extra: ['Germany'] });
  ok(parts.join(' · ') === 'FT8 · 20m · JO62 · 976 km · 75° · 16:12:45z · -12 dB · DT +0.1 s · 14.07545 MHz · Germany', `the detail line: "${parts.join(' · ')}"`);
  const box = spotDetailParts({ via: 'JO-97', mode: 'FT4', grid: 'IO91', bearing: 12, tMs: Date.UTC(2026, 10, 30, 1, 2, 3), extra: ['14.08 kHz'] });
  ok(box.join(' · ') === 'via JO-97 · FT4 · IO91 · 12° · 01:02:03z · 14.08 kHz', 'the decoder box\'s own line (what its columns do not show) — as before');
  ok(spotDetailParts({ mode: 'FT8', tMs: 0 }).join() === 'FT8,00:00:00z', 'a missing piece drops out (no gap)');
  ok(fmtSpotTimeSec(NaN) === '' && Math.round(bearingDeg({ lat: 51, lon: 0 }, { lat: 52, lon: 13 })) === 78, 'time and bearing helpers');
  const EX = { explainSpot, showRawUnder };
  const ex = spotMsgLines({ mode: 'FT8', msg: 'CQ DX DL7ARV JO62', callsign: 'DL7ARV' }, EX, countryForCallsign);
  ok(ex.length === 2 && ex[0].kind === 'expl' && /DL7ARV in Germany/.test(ex[0].text) && /long-distance/.test(ex[0].text) && ex[1].kind === 'raw' && ex[1].text === 'CQ DX DL7ARV JO62', `EXPLAIN: "${ex[0]?.text}" + the message as decoded`);
  const raw = spotMsgLines({ mode: 'FT8', msg: 'CQ DX DL7ARV JO62', callsign: 'DL7ARV' }, null);
  ok(raw.length === 1 && raw[0].kind === 'msg' && raw[0].text === 'CQ DX DL7ARV JO62', 'RAW: the message exactly as decoded');
  const how = spotMsgLines({ mode: 'PSK31', msg: '', how: 'CQ', callsign: 'OH2BH' }, EX, countryForCallsign);
  ok(how.length >= 1 && /OH2BH/.test(how[0].text), `a skimmer's spot, no message: what it heard ("${how[0]?.text}")`);
  ok(spotMsgLines({ mode: 'FT8', msg: '', callsign: 'X' }, null).length === 0, 'nothing to say: no line');
}

console.log('── ★ 11-30 CW and RTTY overs in the MESSAGES (how TEXT, the sent text up to 120) ──');
{
  const long = 'CQ CQ DE G4ABC G4ABC PSE K TNX FER CALL UR RST 599 599 NAME IS JOHN QTH IS LONDON HW CPY? BK DE G4ABC K 73 ES GL OM';
  const p = parseDigiMsgs({ v: 2, seq: 2, total: 2, msgs: [{ id: 2, t: now, mode: 'CW', call: 'G4ABC', band: '40m', snr: 12, hz: 7023400, how: 'TEXT', msg: long + ' EXTRA WORDS PAST THE CAP' },
    { id: 1, t: now, mode: 'RTTY', call: 'DL1XYZ', band: '20m', snr: 8, hz: 14085000, how: 'TEXT', msg: 'CQ TEST DL1XYZ DL1XYZ' }] })!;
  ok(p && p.msgs.length === 2 && p.msgs[0].msg!.length === 120 && p.msgs[0].how === 'TEXT' && p.msgs[0].mode === 'CW', `a CW over kept to 120 characters (${p?.msgs[0].msg?.length})`);
  const EX = { explainSpot, showRawUnder };
  const cw = spotMsgLines({ mode: 'CW', msg: long, how: 'TEXT', callsign: 'G4ABC' }, EX, countryForCallsign);
  ok(cw[0]?.kind === 'expl' && cw[0].text === plainEnglish(long) && cw[1]?.kind === 'raw' && cw[1].text === long, `EXPLAIN on a CW over: the decoder box's CW reader (cwVocab plainEnglish) — "${cw[0]?.text.slice(0, 60)}…"`);
  const rt = spotMsgLines({ mode: 'RTTY', msg: 'CQ TEST DL1XYZ DL1XYZ', how: 'TEXT', callsign: 'DL1XYZ' }, null);
  ok(rt.length === 1 && rt[0].text === 'CQ TEST DL1XYZ DL1XYZ', 'RAW on an RTTY over: as sent');
}
console.log('── ★ 11-30 LIVE: the skimmers\' rows (skimlive.json) ──');
{
  ok(skimLiveUrl('http://h:8073/vibeserver/digimsgs.json?x=1') === 'http://h:8073/vibeserver/skimlive.json' && skimLiveUrl('') === '', 'the URL: the same host, its own path');
  const T = 1_800_000_000_000;
  const rows = skimRows({ v: 1, t: T, lists: [
    { kind: 'cw', band: '40m', centre: 7030000, width: 48000, signals: [
      { id: 1, hz: 7021000, audio: 0, wpm: 22, wpmLo: 20, wpmHi: 24, snr: 14, q: 'high', active: false, last: T - 30000, first: T - 90000, call: 'G4ABC', country: 'England', text: 'TU 5NN' },
      { id: 2, hz: 7025500, audio: 0, wpm: 18, snr: 6, q: 'low', active: true, last: T - 1000, first: T - 5000, call: '', country: '', text: 'X'.repeat(500) + ' CQ CQ' }] },
    { kind: 'rtty', band: '20m', centre: 14085000, width: 48000, signals: [
      { id: 7, hz: 14083000, audio: 0, shift: 170, set: true, baud: 45.45, reverse: false, settings: '45.45 baud · 170 Hz', snr: 9, q: 'medium', active: true, last: T - 500, first: T - 9000, call: 'DL1XYZ', country: 'Germany', text: 'CQ TEST DL1XYZ' },
      { id: 8, hz: 14090000, audio: 0, shift: 170, set: false, baud: 0, reverse: false, settings: '', snr: 3, q: 'poor', active: true, last: T - 800, first: T - 2000, call: '', country: '', text: '' },
      null, 'junk'] },
    { kind: 'ft8', signals: [{ id: 1 }] }] });
  ok(rows.length === 4 && rows.map((r) => r.key).join() === 's:rtty:20m:7,s:rtty:20m:8,s:cw:40m:2,s:cw:40m:1', `every signal, heard now first then the latest: ${rows.map((r) => r.key).join()}`);
  ok(rows[2].sig.text.length === 160 && rows[2].sig.text.endsWith('CQ CQ'), 'the live tail kept (its last 160 characters)');
  const h = skimRowHtml(rows[3], { explain: false, now: T });
  ok(/G4ABC/.test(h) && /7\.0210 MHz/.test(h) && /40m/.test(h) && />CW</.test(h) && /20–24 wpm/.test(h) && /\+14 dB/.test(h) && /30s/.test(h) && /TU 5NN/.test(h) && / gone/.test(h), 'a CW row: call, MHz, band, CW, the speed range, SNR, when, its text');
  const u = skimRowHtml(rows[2], { explain: false, now: T });
  ok(/nmT none">—</.test(u) && /skTx/.test(u) && /●/.test(u), 'unconfirmed (no call yet): — , heard now');
  const r1 = skimRowHtml(rows[0], { explain: false, now: T });
  ok(/RTTY/.test(r1) && /45\/170/.test(r1) && /DL1XYZ/.test(r1), 'an RTTY row: its settings (the box\'s rttyShort)');
  ok(/waiting for parameter detection/.test(skimRowHtml(rows[1], { explain: false, now: T })), 'RTTY still finding its settings: the box\'s words');
  const ex = skimRowHtml(rows[3], { explain: true, plain: plainEnglish, now: T });
  ok(ex.includes(plainEnglish('TU 5NN').replace(/&/g, '&amp;')) && plainEnglish('TU 5NN') !== 'TU 5NN', `EXPLAIN: the box's reader ("${plainEnglish('TU 5NN')}")`);
  ok(skimRows(null).length === 0 && skimRows({ lists: 'x' }).length === 0, 'not an answer: no rows');
  // the floor: never faster than 2 s, one ask in flight, nothing while not wanted
  let t = 0, asks = 0, wanted = true;
  const P = new SkimLivePoller({ url: 'http://h/vibeserver/skimlive.json', now: () => t, wanted: () => wanted, onChange: () => {},
    fetchJson: async () => { asks++; return { ok: true, status: 200, json: { v: 1, t: 1, lists: [] } }; } });
  P.tick(); await new Promise((r) => setTimeout(r, 0));
  t = 500; P.tick(); await new Promise((r) => setTimeout(r, 0));
  t = SKIM_LIVE_POLL_MS; P.tick(); await new Promise((r) => setTimeout(r, 0));
  wanted = false; t = 10 * SKIM_LIVE_POLL_MS; P.tick(); await new Promise((r) => setTimeout(r, 0));
  ok(asks === 2 && P.ok === true, `the floor: ${asks} asks (0 ms, 500 ms refused, 2 s, hidden refused)`);
  const P4 = new SkimLivePoller({ url: 'u', wanted: () => true, onChange: () => {}, fetchJson: async () => ({ ok: false, status: 404, json: null }) });
  P4.tick(); await new Promise((r) => setTimeout(r, 0));
  ok(P4.ok === false, 'an older server (404): no LIVE');
}

console.log('── one code: the decoder box and the map ──');
{
  const main = readFileSync(new URL('../web/client/src/main.ts', import.meta.url), 'utf8');
  ok(/from '..\/..\/..\/src\/utils\/spotDetail'/.test(main) && /spotDetailParts\(\{ via: sp\.via/.test(main) && /spotMsgLines\(\{ mode: sp\.mode/.test(main) && !/function fmtSpotTimeSec/.test(main),
    'main.ts\'s spots list draws EXPAND / EXPLAIN through spotDetail.ts (its own copies gone)');
  const sa = readFileSync(new URL('../web/client/src/digiMsgsStandalone.ts', import.meta.url), 'utf8');
  ok(/spotDetailParts/.test(sa) && /spotMsgLines/.test(sa) && /DigiLogFollower/.test(sa), 'the map\'s window runs the same (digiMsgsStandalone.ts)');
  const gen = readFileSync(new URL('../web/client/src/generated/digiMsgsSource.ts', import.meta.url), 'utf8');
  ok(gen.includes('VibeDigiMsgs') && gen.length < 90_000, `…bundled for the window (${(gen.length / 1024).toFixed(1)} KB, with the map only)`);
  const page = readFileSync(new URL('../web/client/src/digiMapPage.ts', import.meta.url), 'utf8');
  ok(/galUrl\('\/vibeserver\/digimsgs\.json'\)/.test(main) && /MSG_URL/.test(page) && !/vibeserver\.vibesdr\.net/.test(page), 'this server\'s own HTTP (galUrl), never the Worker');
}

console.log(`test_digi_msgs: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
}
void main();
