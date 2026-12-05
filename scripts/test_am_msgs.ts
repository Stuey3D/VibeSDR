// test_am_msgs.ts — ★★★ b101 THE AMATEUR MAP's MESSAGES / STATION CARD / BAND-MODE chips / LIVE rows as data (src/utils/amMsgs.ts,
// src/services/skimLive.ts) — one model for the web map's window (digiMsgsStandalone.ts rowHtml, skimLive.ts skimRowHtml) and
// the app's amateur map (MapOverlay + AmMsgViews.tsx). docs/v12/APP-REST-PARITY.md.
//   npx tsx scripts/test_am_msgs.ts
import { readFileSync } from 'node:fs';
import { digiMsgRowModel, digiMsgHas, digiMsgRange, amFacets, facetAllOn, facetAllFlip, facetFlip, facetOk, amStationLines, amStationMsgs, amSrcText, hmsUtc, AM_CARD_ROWS } from '../src/utils/amMsgs';
import { skimRows, skimRowModel, skimStatusWords, skimEmptyWords, rttyShort, RTTY_WAITING } from '../src/services/skimLive';
import { explainSpot, showRawUnder } from '../src/utils/amateurExplain';
import { countryForCallsign } from '../src/services/callsignCountry';
import type { DigiMsg } from '../src/services/digiMsgs';

let pass = 0, fail = 0;
const ok = (c: unknown, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const me = { lat: 51.5, lon: -0.12 };
const T = 1_800_000_000;
const ft8: DigiMsg = { id: 7, t: T, mode: 'FT8', call: 'JA1ABC', grid: 'PM95', band: '20m', snr: -12, hz: 14075500, dt: 0.3, msg: 'CQ JA1ABC PM95' };
const cw: DigiMsg = { id: 8, t: T + 1, mode: 'CW', call: 'G4XYZ', snr: 5, hz: 7012000, how: 'TEXT', msg: 'CQ CQ DE G4XYZ K' };
const sat: DigiMsg = { id: 9, t: T + 2, mode: 'FT4', call: 'K1AA', band: '15m', snr: 0, hz: 21140000, via: 'JO-97', msg: 'K1AA G0ABC -10' };

console.log('── a MESSAGES row ──');
{
  const r = digiMsgRowModel(ft8, { me, expand: false, explain: null });
  ok(r.key === 'm:7' && r.call === 'JA1ABC' && /^#[0-9a-f]{3,8}$/i.test(r.colour), 'its key, call and its mode\u2019s colour');
  ok(r.pill.length === 2 && / km$/.test(r.pill[0]) && r.pill[1] === '-12 dB', `the pill: km and SNR — ${r.pill.join(' | ')}`);
  ok(r.second === 'FT8 · 20m · CQ JA1ABC PM95' && !r.detail && !r.lines.length, 'collapsed: mode · band · the message, one line');
  ok(r.time === hmsUtc(T) && /^\d\d:\d\d:\d\d$/.test(r.time), 'the time hh:mm:ss UTC');
  const n = digiMsgRowModel(ft8, { me: null, expand: false, explain: null });
  ok(n.pill.length === 1 && n.pill[0] === '-12 dB', 'no receiver place: no distance');
  const x = digiMsgRowModel(ft8, { me, expand: true, explain: null, countryOf: countryForCallsign });
  ok(!x.second && x.detail.includes('PM95') && x.detail.includes('DT\u00a0+0.3\u00a0s') && !/ (?!·)/.test(x.detail.replace(/ · /g, '')), 'EXPAND: the detail line, each part unbreakable');
  ok(x.lines.length === 1 && x.lines[0].kind === 'msg' && x.lines[0].text === 'CQ JA1ABC PM95', 'EXPAND: the message as decoded');
  const e = digiMsgRowModel(ft8, { me, expand: true, explain: { explainSpot, showRawUnder }, countryOf: countryForCallsign });
  ok(e.lines[0].kind === 'expl' && e.lines[0].text.length > 0, `EXPLAIN: the plain English first — "${e.lines[0].text}"`);
  const s = digiMsgRowModel(sat, { me, expand: false, explain: null });
  ok(s.second.startsWith('via JO-97 · FT4 · K1AA'), 'heard through a satellite: "via" first, no band');
  const c = digiMsgRowModel(cw, { me, expand: false, explain: null });
  ok(c.second === 'CW · CQ CQ DE G4XYZ K' && c.pill.length === 1, 'a CW over: its text; no locator, no km');
  ok(digiMsgRange(ft8, me).km! > 9000 && digiMsgRange(cw, me).km === null, 'the range: from the locator, or none');
}

console.log('── which held messages name a station ──');
{
  ok(digiMsgHas(ft8, 'JA1ABC') && digiMsgHas(ft8, 'PM95'), 'its call; its locator');
  ok(digiMsgHas(sat, 'G0ABC') && !digiMsgHas(sat, 'G0AB'), 'a call named in the message (a whole word only)');
  ok(digiMsgHas({ call: 'X', msg: '<G4XYZ> W1AW R-10' }, 'G4XYZ'), 'a hashed call (<…>) counts');
}

console.log('── BAND / MODE chips (the web\u2019s ALL rule) ──');
{
  const items = [{ band: '20m', mode: 'FT8' }, { band: '20m', mode: 'FT8' }, { band: '40m', mode: 'PSK31' }, { band: '20m', mode: 'QPSK63' }, { band: '', mode: 'FT4' }];
  const f = amFacets(items, ['FT8', 'FT4', 'PSK']);
  ok(f.bands[0][0] === '20m' && f.bands[0][1] === 3 && f.bands.some((b) => b[0] === '?'), `bands most heard first, '?' for none — ${JSON.stringify(f.bands)}`);
  ok(f.modes.find((m) => m[0] === 'PSK')?.[1] === 2, 'PSK31 and QPSK63 are the PSK family');
  const off0 = new Set<string>();
  ok(facetAllOn(f.bands, off0), 'nothing off: ALL is pressed');
  const allOff = facetAllFlip(f.bands, off0);
  ok(allOff.size === f.bands.length && !facetAllOn(f.bands, allOff), 'ALL pressed while all on: every one off');
  const one = facetFlip(off0, '40m');
  ok(one.has('40m') && !off0.has('40m'), 'a chip toggles (a new set; the old untouched)');
  ok(facetAllFlip(f.bands, one).size === 0, 'ALL pressed with some off: every one on');
  ok(facetFlip(one, '40m').size === 0, 'pressed again: on');
  ok(!facetOk({ band: '40m', mode: 'PSK31' }, one, off0) && facetOk({ band: '20m', mode: 'FT8' }, one, off0), 'through the chips');
  ok(!facetOk({ band: '20m', mode: 'QPSK31' }, off0, new Set(['PSK']), ['FT8', 'PSK']), 'a mode chip off hides its family');
}

console.log('── a STATION\u2019s card ──');
{
  const none = amStationLines('W1AW', null, { me, nowMs: T * 1000, countryOf: countryForCallsign });
  ok(none.length === 2 && none[1].text.startsWith('No locator from it') && none[1].dim, 'heard without a locator: says so');
  const L = amStationLines('JA1ABC', { call: 'JA1ABC', mode: 'FT8', band: '20m', grid: 'PM95', km: 9560, lat: 35.6, lon: 139.7, snr: -12, freqHz: 14075500,
    timeMs: (T - 120) * 1000, src: 1, bands: ['20m', '17m'], modes: ['FT8'] }, { me, nowMs: T * 1000 });
  const txt = L.map((l) => l.text);
  ok(txt.some((t) => /^PM95 · 9,560 km · \d+°$/.test(t)), `locator · km · bearing — ${txt[1]}`);
  ok(txt.some((t) => t === 'FT8 · 20m · -12 dB · 14.0755 MHz'), 'mode · band · SNR · MHz');
  ok(txt.some((t) => t.startsWith('Bands 20m 17m')), 'two bands: the bands line');
  ok(txt.some((t) => /^Last heard \d\d:\d\d UTC \(2 min ago\)$/.test(t)), 'last heard');
  ok(txt.includes('Heard by background decoding') && amSrcText(3) === 'Heard by background decoding and a listener\u2019s decoder', 'who heard it');
  const many: DigiMsg[] = Array.from({ length: 60 }, (_, i) => ({ ...ft8, id: 100 + i }));
  const held = amStationMsgs('JA1ABC', { own: null, held: [...many, cw], asked: false });
  ok(held.list.length === 60 && held.shown.length === AM_CARD_ROWS && held.more === 'Its whole day in the MESSAGES tab \u203a', 'before the server answers: the held ones that name it, the way to its day');
  const own = amStationMsgs('JA1ABC', { own: { msgs: many, total: 240 }, held: [], asked: true });
  ok(own.total === 240 && own.more === 'All 240 in the MESSAGES tab \u203a', 'its own day: the server\u2019s total');
  const empty = amStationMsgs('ZZ9ZZ', { own: { msgs: [], total: 0 }, held: [], asked: true });
  ok(empty.empty === 'No messages from or to ZZ9ZZ in this window.' && !empty.more, 'none: says so');
  ok(amStationMsgs('ZZ9ZZ', { own: null, held: [], asked: false }).empty === 'Fetching its messages\u2026', 'not asked yet: fetching');
}

console.log('── LIVE rows ──');
{
  const rows = skimRows({ lists: [{ kind: 'cw', band: '40m', signals: [{ id: 1, hz: 7012000, wpm: 22, wpmLo: 20, wpmHi: 24, snr: 9, q: 'high', active: true, last: 1000, call: 'G4XYZ', country: 'England', text: 'CQ DE G4XYZ' },
    { id: 2, hz: 7013000, wpm: 18, snr: -2, q: 'low', active: false, last: 500, call: '', text: '' }] },
    { kind: 'rtty', band: '20m', signals: [{ id: 4, hz: 14081000, set: false, snr: 1, q: 'poor', active: true, last: 990, text: 'xx' }] }] });
  ok(rows.length === 3 && rows[0].sig.active && !rows[2].sig.active, 'heard now first');
  const a = skimRowModel(rows[0], { explain: false, now: 2000 });
  ok(a.call === 'G4XYZ' && a.kv.includes('7.0120 MHz') && a.kv.includes('20–24 wpm') && a.kv.includes('+9 dB') && a.active, `a CW row — ${a.kv.join(' | ')}`);
  ok(skimRowModel(rows[0], { explain: true, plain: (t) => t.toLowerCase(), now: 2000 }).shown === 'cq de g4xyz', 'EXPLAIN reads the text in plain English');
  const r = rows.find((x) => x.kind === 'rtty')!;
  const m = skimRowModel(r, { explain: false, now: 2000 });
  ok(m.waiting && m.shown === RTTY_WAITING && !m.call && m.title.startsWith('Not yet confirmed'), 'RTTY before its settings: waiting, unconfirmed');
  ok(rttyShort({ set: true, shift: 170, baud: 45.45, reverse: true }) === '45/170 R' && rttyShort(undefined) === '…', 'the short RTTY settings');
  ok(skimStatusWords(rows) === 'LIVE · 3 CW / RTTY signals (2 heard now, 2 not yet confirmed)', `status — ${skimStatusWords(rows)}`);
  ok(skimEmptyWords(null).startsWith('Asking') && skimEmptyWords(true).startsWith('No CW or RTTY'), 'empty words');
}

console.log('── wired: the web window and the app draw the same models ──');
{
  const web = readFileSync('web/client/src/digiMsgsStandalone.ts', 'utf8'), skl = readFileSync('web/client/src/skimLive.ts', 'utf8');
  ok(/digiMsgRowModel\(/.test(web) && !/spotDetailParts\(/.test(web), 'the web\u2019s MESSAGES rows from digiMsgRowModel (no second copy)');
  ok(/skimRowModel\(/.test(skl) && !/class SkimLivePoller/.test(skl), 'the web\u2019s LIVE rows from skimRowModel; the poll is the shared one');
  const mo = readFileSync('src/components/MapOverlay.tsx', 'utf8');
  ok(/new DigiLogFollower\(/.test(mo) && /new SkimLivePoller\(/.test(mo), 'the app follows the log and polls LIVE with the shared classes');
  ok(/'messages'/.test(mo) && /card: amCardEl/.test(mo) && /AmFacetRow title="BAND"/.test(mo) && /AmFacetRow title="MODE"/.test(mo), 'the app: MESSAGES tab, station card, BAND / MODE chips');
  ok(/window\.__digiOff=function/.test(mo) && /bOff\[spotBand\(s\)/.test(mo), 'the app\u2019s page draws through the chips');
  ok(/DM_EXPLAIN_KEY = 'vibe_cw_plain'/.test(mo) && /CW_PLAIN_KEY = 'vibe_cw_plain'/.test(readFileSync('src/components/DecoderPanel.tsx', 'utf8')), 'EXPLAIN is the decoder box\u2019s own setting (one key)');
  const sdr = readFileSync('src/screens/SDRScreen.tsx', 'utf8');
  ok(/amHttp=\{digiStorePolling \? amHttp : null\}/.test(sdr) && /\(digimsgs\|skimlive\)/.test(sdr), 'this server\u2019s own HTTP, only those two paths');
}

console.log(`test_am_msgs: ${pass} passed, ${fail} failed`);
if (fail) process.exit(1);
