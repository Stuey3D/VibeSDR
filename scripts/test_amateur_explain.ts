/**
 * test_amateur_explain.ts — beta98 EXPLAIN FOR EVERY AMATEUR MESSAGING MODE (Stuart 2026-11-28: "explain/raw should apply
 * to all amateur messaging modes including ft8 etc"): src/utils/amateurExplain.ts, every message type of every mode —
 *   FT8 family (FT8 / FT4 / FT2 / FST4 / Q65 / MSK144): CQ and each modifier, QRZ, DE, reply + locator, report, R-report,
 *     RRR, RR73, 73, R + locator, Field Day, RTTY Roundup (state and serial), TU;, EU VHF, DXpedition, nonstandard and
 *     hashed calls, /P /MM /AM /R suffixes and a prefix, telemetry, free text, WSJT-X's a1 / ? marks;
 *   WSPR / FST4W: the three message types, an unresolved hash, power in watts, balloon telemetry, SMOM not mistaken;
 *   JS8: @ALLCALL CQ variants, heartbeat, every directed command, relay, groups, compound frames, a submode;
 *   CW / RTTY / PSK / JTTY free text: codes in words, callsigns / numbers as sent, a garbled line left as sent;
 *   a skimmer spot's `how`; the RAW line rule; and that the web page and the app both read it (ONE explainer).
 *
 * Run: npx tsx scripts/test_amateur_explain.ts   (run-tests.sh does)
 */
import { readFileSync } from 'node:fs';
import {
  explainMessage, explainFtx, explainBeacon, explainJs8, explainFreeText, explainHow, explainSpot, explainFamily,
  isExplainMode, isCallToken, isGarbled, dbText, dbmToWatts, describeCall, showRawUnder, JS8_COMMANDS,
} from '../src/utils/amateurExplain';

let fails = 0, passes = 0;
const eq = (what: string, got: unknown, want: unknown) => {
  if (JSON.stringify(got) === JSON.stringify(want)) { passes++; return; }
  fails++; console.error(`FAIL ${what}\n   got  ${JSON.stringify(got)}\n   want ${JSON.stringify(want)}`);
};
const ok = (what: string, c: boolean) => { if (c) passes++; else { fails++; console.error(`FAIL ${what}`); } };
const has = (what: string, got: string, ...parts: (string | RegExp)[]) => {
  const bad = parts.filter((p) => (typeof p === 'string' ? !got.includes(p) : !p.test(got)));
  if (!bad.length) { passes++; return; }
  fails++; console.error(`FAIL ${what}\n   got  ${JSON.stringify(got)}\n   missing ${bad.map(String).join(' | ')}`);
};
const ft8 = (m: string) => explainMessage('FT8', m);

// ── 0. which modes ──
for (const m of ['FT8', 'FT4', 'FT2', 'FST4', 'Q65', 'Q65-60A', 'MSK144']) eq(`family ${m}`, explainFamily(m), 'ftx');
for (const m of ['WSPR', 'FST4W']) eq(`family ${m}`, explainFamily(m), 'beacon');
eq('family JS8', explainFamily('JS8'), 'js8');
for (const m of ['CW', 'RTTY', 'PSK', 'PSK31', 'PSK63', 'QPSK31', 'PSKW', 'JTTY']) eq(`family ${m}`, explainFamily(m), 'text');
ok('not an amateur mode: ADS-B / NAVTEX', !isExplainMode('ADSB') && !isExplainMode('NAVTEX') && !isExplainMode(''));

// ── 1. tokens ──
for (const c of ['K1ABC', 'PE1NPS', '9A3EYA', 'S57CNT', '2E0ABC', 'YW18FIFA', 'G4ABC/P', 'PJ4/K1ABC', 'G4ABC/MM', '<...>', '<KH1/KH7Z>', 'TA1MB'])
  ok(`call: ${c}`, isCallToken(c));
for (const c of ['JO22', 'RR73', 'RRR', '73', '-07', 'R-07', '5NN', '6A', '590003', 'IO91NP', 'CQ', 'DX', 'TEST'])
  ok(`not a call: ${c}`, !isCallToken(c));
eq('dB -07', dbText('-07'), '−7 dB');
eq('dB +03', dbText('+03'), '+3 dB');
eq('dB -00', dbText('-00'), '0 dB');
eq('37 dBm', dbmToWatts(37), '5 W');
eq('23 dBm', dbmToWatts(23), '200 mW');
eq('30 dBm', dbmToWatts(30), '1 W');
eq('0 dBm', dbmToWatts(0), '1 mW');
eq('60 dBm', dbmToWatts(60), '1 kW');
eq('47 dBm', dbmToWatts(47), '50 W');

// ── 2. callsigns ──
eq('a plain call', describeCall('LA1AAA'), { name: 'LA1AAA', country: 'Norway', notes: [] });
eq('the Netherlands', describeCall('PE1NPS').country, 'the Netherlands');
eq('/P', describeCall('G4ABC/P'), { name: 'G4ABC/P', country: 'England', notes: ['portable'] });
has('/MM', describeCall('G4ABC/MM').notes.join(), 'maritime mobile');
has('/AM', describeCall('G4ABC/AM').notes.join(), 'aeronautical mobile');
has('/R', describeCall('G4ABC/R').notes.join(), 'rover');
has('/QRP', describeCall('G4ABC/QRP').notes.join(), 'low power');
eq('a prefix: operating from its country', describeCall('PJ4/K1ABC').notes[0], 'operating from Curacao');
eq('a prefix the table only knows by its letter is not misplaced (KH1 ≠ the United States)', describeCall('KH1/KH7Z').notes[0], 'operating under the KH1 prefix');
eq('DL/G4ABC: from Germany', describeCall('DL/G4ABC').notes[0], 'operating from Germany');
eq('<...>: unidentified', describeCall('<...>').name, 'an unidentified station');
eq('<PJ4/K1ABC>: the resolved call', describeCall('<PJ4/K1ABC>').name, 'PJ4/K1ABC');

// ── 3. FT8 family: the standard message ──
eq('CQ DX (Stuart\'s example)', ft8('CQ DX LA1AAA JO49'), 'LA1AAA in Norway (JO49) is calling for long-distance (DX) contacts.');
eq('reply with a locator (Stuart\'s example)', ft8('SP9HPI PE1NPS JO22'), 'PE1NPS in the Netherlands (JO22) answers SP9HPI.');
eq('R-report (Stuart\'s example)', ft8('S57CNT 9A3EYA R-07'), '9A3EYA in Croatia tells S57CNT: roger, report received — and S57CNT\'s signal here is −7 dB.');
eq('plain CQ', ft8('CQ EA4GA IN80'), 'EA4GA in Spain (IN80) is calling anyone for a contact (CQ).');
eq('CQ without a locator', ft8('CQ G4ABC'), 'G4ABC in England is calling anyone for a contact (CQ).');
eq('report', ft8('W9XYZ K1ABC -11'), 'K1ABC in the United States gives W9XYZ a signal report of −11 dB.');
eq('positive report', ft8('W9XYZ K1ABC +05'), 'K1ABC in the United States gives W9XYZ a signal report of +5 dB.');
eq('RRR', ft8('K1ABC W9XYZ RRR'), 'W9XYZ in the United States tells K1ABC: roger, everything received.');
eq('RR73', ft8('9A3NM TA1MB RR73'), 'TA1MB in Turkey tells 9A3NM: roger, everything received, best regards (73) — the contact is complete.');
eq('73', ft8('HA7NB IV3IHV 73'), 'IV3IHV in Italy sends HA7NB best regards (73) — the contact is over.');
eq('a bare call', ft8('K1ABC W9XYZ'), 'W9XYZ in the United States calls K1ABC.');
eq('R + locator', ft8('G4ABC/MM W9XYZ R EN37'), 'W9XYZ in the United States tells G4ABC/MM: roger — locator EN37.');
eq('QRZ', ft8('QRZ G4ABC IO92'), 'G4ABC in England (IO92) asks who is calling (QRZ?).');
eq('DE', ft8('DE G4ABC IO92'), 'This is G4ABC in England (IO92).');
eq('a 6-character locator', ft8('CQ G4ABC IO92NH'), 'G4ABC in England (IO92NH) is calling anyone for a contact (CQ).');
// every CQ modifier
has('CQ TEST', ft8('CQ TEST K1ABC FN42'), 'contest contacts');
has('CQ FD', ft8('CQ FD K1ABC FN42'), 'Field Day');
has('CQ RU', ft8('CQ RU K1ABC FN42'), 'RTTY Roundup');
has('CQ WW', ft8('CQ WW K1ABC FN42'), 'World Wide');
has('CQ NA', ft8('CQ NA K1ABC FN42'), 'North America only');
has('CQ EU', ft8('CQ EU G4ABC IO92'), 'Europe only');
has('CQ POTA', explainMessage('FT4', 'CQ POTA K1ABC FN42'), 'from a park (Parks on the Air)');
has('CQ SOTA', ft8('CQ SOTA G4ABC IO92'), 'from a summit');
has('CQ QRP', ft8('CQ QRP G4ABC IO92'), 'low power');
has('CQ + 3 figures (reply frequency)', ft8('CQ 290 K1ABC FN42'), 'frequency ending .290 MHz');
has('CQ + an unknown modifier', ft8('CQ XY G4ABC IO92'), '"XY" stations', 'directed CQ');
// contests
eq('Field Day', ft8('K1ABC W9XYZ 6A WI'), 'W9XYZ in the United States gives K1ABC the Field Day exchange: class 6A (6 transmitters, a club or group station, portable), section WI (Wisconsin).');
has('Field Day with R', ft8('W9XYZ K1ABC R 17B EMA'), 'confirms theirs (roger)', '17 transmitters', 'one or two operators', 'Eastern Massachusetts');
has('Field Day: one transmitter, home on emergency power', ft8('W9XYZ K1ABC 1E ENY'), '1 transmitter,', 'emergency power', 'Eastern New York');
has('Field Day: DX', ft8('W9XYZ G4ABC 1B DX'), 'outside the US and Canada');
eq('RTTY Roundup: state', ft8('K1ABC W9XYZ 579 WI'), 'W9XYZ in the United States gives K1ABC the RTTY Roundup exchange: report 579, WI (Wisconsin).');
has('RTTY Roundup: serial (DX)', ft8('K1ABC G4ABC 559 0013'), 'RTTY Roundup', 'serial number 0013');
has('RTTY Roundup: province', ft8('K1ABC VE3ABC R 589 ON'), 'Ontario', 'roger');
has('RTTY Roundup: TU;', ft8('TU; KA0DEF K1ABC R 569 MA'), /^Thank you for the last contact\. K1ABC/, 'Massachusetts');
eq('EU VHF contest', ft8('<PA3XYZ> <G4ABC/P> R 590003 IO91NP'), 'G4ABC/P (portable) in England gives PA3XYZ the VHF contest exchange and confirms theirs (roger): report 59, serial number 0003, locator IO91NP.');
// DXpedition, nonstandard, hashed
has('DXpedition double message', ft8('K1ABC RR73; W9XYZ <KH1/KH7Z> -08'), 'KH1/KH7Z', 'DXpedition', 'tells K1ABC: roger', 'gives W9XYZ a signal report of −8 dB');
eq('nonstandard call answering a hash', ft8('<W9XYZ> PJ4/K1ABC RRR'), 'PJ4/K1ABC (operating from Curacao) tells W9XYZ: roger, everything received.');
eq('CQ from a nonstandard call', ft8('CQ PJ4/K1ABC'), 'PJ4/K1ABC (operating from Curacao) is calling anyone for a contact (CQ).');
eq('to an unresolved hash', ft8('<...> G4ABC -12'), 'G4ABC in England gives an unidentified station a signal report of −12 dB.');
has('from an unresolved hash', ft8('G4ABC <...> RR73'), /^An unidentified station \(its callsign was sent as a short code/);
has('a special-event call', ft8('CQ YW18FIFA FK60'), 'YW18FIFA');
// telemetry, free text, WSJT-X marks
eq('telemetry', ft8('123456789ABCDEF012'), 'Telemetry: 18 hexadecimal digits of data (not a contact message).');
eq('free text with codes', ft8('TNX BOB 73 GL'), 'Free text: thanks BOB best regards good luck');
eq('free text with none', ft8('HELLO WORLD'), 'Free text, as typed: HELLO WORLD');
eq('a1 (a-priori) mark dropped', ft8('CQ G4ABC IO92 a1'), 'G4ABC in England (IO92) is calling anyone for a contact (CQ).');
eq('? mark dropped', ft8('W9XYZ K1ABC -11 ?'), 'K1ABC in the United States gives W9XYZ a signal report of −11 dB.');
eq('lower case read', ft8('cq dx la1aaa jo49'), 'LA1AAA in Norway (JO49) is calling for long-distance (DX) contacts.');
for (const m of ['FT4', 'FT2', 'FST4', 'Q65', 'MSK144']) eq(`${m} shares the grammar`, explainMessage(m, 'W9XYZ K1ABC RR73'), ft8('W9XYZ K1ABC RR73'));
eq('explainFtx: not a message → null', explainFtx(''), null);
eq('an empty message → nothing', explainMessage('FT8', '  '), '');

// ── 4. WSPR / FST4W ──
eq('WSPR type 1', explainMessage('WSPR', 'K1ABC FN42 37'), 'K1ABC in the United States (FN42) is a WSPR beacon (an automatic signal for testing propagation), transmitting 37 dBm (5 W).');
has('WSPR type 2 (compound, no locator)', explainMessage('WSPR', 'PJ4/K1ABC 37'), 'PJ4/K1ABC (operating from Curacao) is a WSPR beacon', '37 dBm (5 W)');
has('WSPR type 3 (hashed, 6-character)', explainMessage('WSPR', '<PJ4/K1ABC> FK52UD 37'), 'PJ4/K1ABC (operating from Curacao, FK52UD)', 'WSPR beacon');
has('WSPR unresolved hash', explainMessage('WSPR', '<...> FK52UD 23'), /^An unidentified station/, '23 dBm (200 mW)');
has('WSPR portable', explainMessage('WSPR', 'G4ABC/P IO92 10'), 'portable', '10 dBm (10 mW)');
has('FST4W', explainMessage('FST4W', 'G4ABC IO92 30'), 'an FST4W beacon', '30 dBm (1 W)');
has('balloon telemetry', explainMessage('WSPR', 'Q01ABC JO22 23'), /^Probably pico-balloon telemetry/, 'not an issued callsign');
has('balloon telemetry (0-prefix)', explainBeacon('0A1BCD IO91 13') ?? '', 'pico-balloon');
has('1A0KM (SMOM) is a real station', explainBeacon('1A0KM JN61 37') ?? '', 'WSPR beacon');
eq('not a WSPR message', explainBeacon('CQ G4ABC'), null);
eq('a power over 60 dBm is not WSPR', explainBeacon('G4ABC IO92 99'), null);

// ── 5. JS8 ──
eq('@ALLCALL CQ', explainMessage('JS8', 'G4ABC: @ALLCALL CQ CQ CQ IO92 (Normal)'), 'G4ABC in England (IO92) is calling anyone for a contact (CQ) — to all stations (JS8 Normal speed).');
has('@ALLCALL CQ DX', explainJs8('G4ABC: @ALLCALL CQ DX IO92') ?? '', 'long-distance');
has('@ALLCALL CQ CONTEST', explainJs8('G4ABC: @ALLCALL CQ CONTEST IO92') ?? '', 'contest');
has('@ALLCALL CQ FD', explainJs8('G4ABC: @ALLCALL CQ FD') ?? '', 'Field Day');
has('@ALLCALL CQ QRP', explainJs8('G4ABC: @ALLCALL CQ QRP IO92') ?? '', 'low power');
has('@ALLCALL CQ FIELD', explainJs8('G4ABC: @ALLCALL CQ FIELD IO92') ?? '', 'from the field');
eq('heartbeat', explainMessage('JS8', 'G4ABC: @HB HEARTBEAT IO92 (Fast)'), 'G4ABC in England (IO92) sends a heartbeat — an automatic "I am on the air and listening" (JS8 Fast speed).');
eq('SNR', explainMessage('JS8', 'G4ABC: M0XYZ SNR -12 (Normal)'), 'G4ABC tells M0XYZ: your signal here is −12 dB (JS8 Normal speed).');
eq('SNR?', explainMessage('JS8', 'G4ABC: M0XYZ SNR? (Normal)'), 'G4ABC asks M0XYZ how strong its signal is (JS8 Normal speed).');
eq('heartbeat answered', explainMessage('JS8', 'G4ABC: M0XYZ HEARTBEAT SNR -08 (Normal)'), 'G4ABC answers M0XYZ\'s heartbeat: heard here at −8 dB (JS8 Normal speed).');
eq('relay', explainMessage('JS8', 'G4ABC: M0XYZ> (Normal)'), 'G4ABC asks M0XYZ to relay (pass on) a message (JS8 Normal speed).');
eq('a bare directed call', explainJs8('G4ABC: M0XYZ'), 'G4ABC calls M0XYZ.');
has('a group', explainJs8('G4ABC: @RAYNET HEARING?') ?? '', 'RAYNET (the UK amateur emergency network)', 'which stations it can hear');
has('an unnamed group', explainJs8('G4ABC: @GROUP/3 STATUS?') ?? '', 'the @GROUP/3 group');
has('@ALLCALL as an addressee', explainJs8('G4ABC: @ALLCALL') ?? '', 'calls all stations');
eq('compound with its locator', explainMessage('JS8', 'G4ABC/P: IO92 (Slow)'), 'G4ABC/P (portable) in England (IO92) identifies itself with its locator (JS8 Slow speed).');
has('compound with a report, no addressee', explainMessage('JS8', 'G4ABC/P SNR -12 (Turbo)'), 'reports a signal heard at −12 dB', 'JS8 Turbo speed');
// every one of the protocol's directed commands reads as words (not the bare command)
for (const c of JS8_COMMANDS) {
  const m = `G4ABC: M0XYZ ${c.cmd}${c.db ? ' -10' : ''}`;
  const x = explainJs8(m) ?? '';
  ok(`JS8 command "${c.cmd}" explained (${x})`, /^G4ABC /.test(x) && x.includes('M0XYZ') && x !== m);
}
has('a command with a message', explainJs8('G4ABC: M0XYZ MSG HELLO BOB') ?? '', 'a message to store', '"HELLO BOB"');
has('JS8 free text falls back to words', explainMessage('JS8', 'TNX FER QSO (Normal)'), /^Free text: thanks for the contact/);

// ── 6. CW / RTTY / PSK / JTTY free text ──
eq('CW CQ', explainMessage('CW', 'CQ CQ DE G4ABC G4ABC K'), 'calling anyone this is G4ABC G4ABC over');
eq('CW contest (5NN)', explainMessage('CW', 'TU 5NN 14'), 'thank you 599 14');
eq('RTTY CQ TEST', explainMessage('RTTY', 'CQ TEST DE K1ABC K1ABC'), 'calling, contest this is K1ABC K1ABC');
eq('PSK report and QTH', explainMessage('PSK31', 'UR RST 599 QTH LONDON NAME JOHN'), 'your signal report is 599 my location is LONDON my name is JOHN');
eq('JTTY', explainMessage('JTTY', 'TNX FER CALL 73'), 'thanks for the call best regards');
eq('QRZ? and QSL?', explainMessage('CW', 'QRZ? PSE QSL'), 'who is calling me? please confirm');
eq('a garbled CW decode stays as sent', explainMessage('CW', 'E T I EEE T N TTT E I'), 'E T I EEE T N TTT E I');
ok('…and is called garbled', isGarbled('E T I EEE T N TTT E I'));
ok('a real exchange is not garbled', !isGarbled('CQ CQ DE G4ABC G4ABC K') && !isGarbled('UR RST 599 QTH LONDON NAME JOHN'));
ok('a short line is never called garbled', !isGarbled('TU 5NN'));
eq('multi-line: only the garbled line kept', explainFreeText('TNX FER QSO\nE T I EEE T N TTT E I'), 'thanks for the contact\nE T I EEE T N TTT E I');
eq('callsigns and numbers as sent', explainMessage('CW', 'G4ABC 599 3560'), 'G4ABC 599 3560');

// ── 7. a skimmer spot's `how`, and the spot entry point ──
eq('how CQ', explainHow('CQ', 'G4ABC'), 'G4ABC was calling anyone for a contact (CQ).');
eq('how TEST', explainHow('TEST', 'G4ABC'), 'G4ABC was calling in a contest (CQ TEST).');
eq('how DE', explainHow('DE', 'G4ABC'), 'G4ABC identified itself ("DE G4ABC" = "this is G4ABC").');
eq('how QSO', explainHow('QSO', 'G4ABC'), 'G4ABC was in a contact (QSO) with another station.');
eq('no how', explainHow('', 'G4ABC'), '');
eq('a PSK spot with no message: its how', explainSpot({ mode: 'PSK31', how: 'CQ', callsign: 'G4ABC' }), 'G4ABC was calling anyone for a contact (CQ).');
eq('an FT8 spot: its message', explainSpot({ mode: 'FT8', msg: 'CQ DX LA1AAA JO49', callsign: 'LA1AAA' }), ft8('CQ DX LA1AAA JO49'));
eq('a band skimmer\'s text wins', explainSpot({ mode: 'CW', how: 'CQ', callsign: 'G4ABC' }, 'TNX FER QSO'), 'thanks for the contact');
eq('nothing to say', explainSpot({ mode: 'FT8', callsign: 'G4ABC' }), '');
ok('the country lookup can be supplied', explainSpot({ mode: 'FT8', msg: 'CQ G4ABC IO92' }, undefined, () => 'Testland').includes('in Testland'));
// RAW under the explanation
ok('raw shown under a different reading', showRawUnder('CQ DX LA1AAA JO49', ft8('CQ DX LA1AAA JO49')));
ok('raw not repeated when nothing changed', !showRawUnder('G4ABC 599', 'G4ABC 599'));
ok('raw not shown for a spot with no message', !showRawUnder('', 'G4ABC was calling anyone for a contact (CQ).'));

// ── 8. ONE explainer: the web page and the app both read it, behind the CW box's one key ──
const web = readFileSync(new URL('../web/client/src/main.ts', import.meta.url), 'utf8')
  + readFileSync(new URL('../web/client/src/lazy/explainText.ts', import.meta.url), 'utf8');   // ★ b100 the readers load on first use
const app = readFileSync(new URL('../src/components/DecoderPanel.tsx', import.meta.url), 'utf8');
const cwv = readFileSync(new URL('../src/components/CwView.tsx', import.meta.url), 'utf8');
const dcl = readFileSync(new URL('../src/services/DecoderClient.ts', import.meta.url), 'utf8');
ok('web imports the shared explainer', /from '(\.\.\/)+src\/utils\/amateurExplain'/.test(web));   // ★ b100 via lazy/explainText.ts
// ★★★ b101 the lines are src/utils/spotDetail.ts spotMsgLines (shared with the amateur map's MESSAGES), which calls explainSpot
ok('web: a spot\'s message line explained (explainSpot), the raw kept under it (sraw)', /function spotMsgHtml[\s\S]{0,900}spotMsgLines\([\s\S]{0,400}sraw/.test(web)
   && /ex\.explainSpot\([\s\S]{0,300}showRawUnder/.test(readFileSync(new URL('../src/utils/spotDetail.ts', import.meta.url), 'utf8')));
ok('web: EXPLAIN on every spots list, PSK too', /activeDec === 'psk' \|\| spotsShown\(\)/.test(web));
ok('web: EXPLAIN on a collapsed list expands it', /if \(cwPlainOn && spotsShown\(\) && !spotsExpanded\) \$\('sfExpand'\)\.click\(\)/.test(web));
ok('web: one stored setting (vibe.cwPlain)', /const CW_PLAIN_KEY = 'vibe\.cwPlain'/.test(web));
ok('app imports the shared explainer', /from '\.\.\/utils\/amateurExplain'/.test(app));
ok('app: the key on every digital spots list', /const explainSpots = isSpotsMode && spotsKind === 'digi'/.test(app) && /\(isCwOnly \|\| explainSpots\) &&/.test(app));
ok('app: rows explained (explainSpot) with the raw under (spotRawUnder)', /explainSpot\(\{ mode: s\.mode, msg: rawMsg, how: s\.how/.test(app) && /dp\.spotRawUnder/.test(app));
ok('app: EXPLAIN on a collapsed list expands it', /if \(next && explainSpots && !spotsExpanded\) setSpotsExpanded\(true\)/.test(app));
ok('app: PSK\'s text read too', /const read = \(t: string\) => \(plain \? plainEnglish\(t, rtty \? \{ teleprinter: true \} : undefined\) : t\)/.test(cwv));
ok('app: a spot keeps its how', /how: d\.how/.test(dcl));
ok('no network in the explainer', !/fetch\(|XMLHttpRequest|WebSocket/.test(readFileSync(new URL('../src/utils/amateurExplain.ts', import.meta.url), 'utf8')));

console.log(`${fails ? '✗' : '✓'} test_amateur_explain: ${passes} passed, ${fails} failed`);
process.exit(fails ? 1 : 0);
