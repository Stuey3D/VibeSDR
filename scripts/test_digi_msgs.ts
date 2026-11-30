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
