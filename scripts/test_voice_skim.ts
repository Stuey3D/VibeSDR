/**
 * ★★★ b101 the HF voice skimmer's client half (src/services/voiceSkim.ts): parse, labels by stage, marks, the tap's tune,
 * the colours kept equal with knownSignals.ts, the subscription and channel-check messages. Run: npx tsx scripts/test_voice_skim.ts
 */
import { parseVoices, voiceLabel, voiceTune, snapSsbCarrier, voiceMarks, voiceSkimMsg, scanWatchMsg, parseScanAct, VOICE_LABEL_COLOUR, VOICE_FAST_COLOUR, VOICE_STALE_MS } from '../src/services/voiceSkim.ts';
import { readFileSync } from 'node:fs';
import { knownLabelColour, VOICE_MARK_COLOUR, VOICE_MARK_FAST_COLOUR } from '../src/utils/knownSignals.ts';

let fails = 0, passes = 0;
const ok = (what: string, c: boolean, d = '') => { if (c) { passes++; console.log(`   ok   ${what}`); } else { fails++; console.error(`   FAIL ${what} ${d}`); } };

const msg = { on: true, why: '', tier: 'B', binHz: 989.0, cap: [0, 32400000], v: [
  { id: 1000001, band: '40m', hz: 7080000, lo: 7077300, hi: 7079700, sb: 'L', sure: true, st: 2, conf: 85, snr: 21, on: true, ago: 0.5, age: 40 },
  { id: 1000002, band: '40m', hz: 7120000, lo: 7120300, hi: 7122600, sb: 'U', sure: true, st: 2, conf: 60, snr: 14, on: true, ago: 0, age: 12 },
  { id: 1000003, band: '40m', hz: 7160000, lo: 7157400, hi: 7159700, sb: 'L', sure: false, st: 2, conf: 70, snr: 12, on: true, ago: 0, age: 6 },
  { id: 1000004, band: '20m', hz: 14200000, lo: 14200300, hi: 14202600, sb: 'U', sure: false, st: 1, conf: 25, snr: 9, on: true, ago: 0, age: 1 },
  { id: 1000005, band: '20m', hz: 14250000, lo: 14250300, hi: 14252600, sb: 'U', sure: true, st: 2, conf: 90, snr: 9, on: false, ago: 30, age: 200 },
  { id: 9, hz: 'x' }, { id: 10, hz: 7000000, lo: 7100000, hi: 7090000 },
] };
const l = parseVoices(msg, 1000)!;
ok('parsed: five rows, the malformed two dropped', l.v.length === 5 && l.tier === 'B' && l.cap[1] === 32400000);
ok('labels: "LSB Voice 85%", "USB Voice 60%", "LSB? Voice 70%", "SSB Voice"',
   voiceLabel(l.v[0]) === 'LSB Voice 85%' && voiceLabel(l.v[1]) === 'USB Voice 60%' && voiceLabel(l.v[2]) === 'LSB? Voice 70%' && voiceLabel(l.v[3]) === 'SSB Voice');
ok('a tap tunes the carrier in its own sideband', JSON.stringify(voiceTune(l.v[1])) === JSON.stringify({ frequency: 7120000, mode: 'usb' }) && voiceTune(l.v[0]).mode === 'lsb');
// ★★★ 12-21 the 500 Hz grid (Stuart: the scanner stopped on 3737.170 and 7101.640; labels 3718.25, 3779.94 — all garbled)
ok('LSB readings sit high: 3737.170 → 3737.0, 7101.640 → 7101.5, 3718.250 → 3718.0 (Stuart), 3779.940 → 3780.0',
   snapSsbCarrier(3737170, 'L') === 3737000 && snapSsbCarrier(7101640, 'L') === 7101500 && snapSsbCarrier(3718250, 'L') === 3718000 && snapSsbCarrier(3779940, 'L') === 3780000);
ok('on the grid stays (7120.000, 7120.500 LSB; 14250.000 USB)', snapSsbCarrier(7120100, 'L') === 7120000 && snapSsbCarrier(7120600, 'L') === 7120500 && snapSsbCarrier(14249900, 'U') === 14250000);
ok('Stuart by ear, 12-21 00:15: 3779.800 → 3780.0, 3718.250 → 3718.0, 3690.330 → 3690.0, 3695.290 → 3695.0',
   snapSsbCarrier(3779800, 'L') === 3780000 && snapSsbCarrier(3718250, 'L') === 3718000 && snapSsbCarrier(3690330, 'L') === 3690000 && snapSsbCarrier(3695290, 'L') === 3695000);
ok('USB mirrored: 14250.250 → 14250.500', snapSsbCarrier(14250250, 'U') === 14250500);
ok('the whole kHz is preferred: LSB 3712.380 → 3712.0 (not .5); …5 only when clearly nearer: 3712.420 → 3712.5', snapSsbCarrier(3712380, 'L') === 3712000 && snapSsbCarrier(3712420, 'L') === 3712500);
ok('a tapped label tunes the snapped carrier', voiceTune({ hz: 3718250, sb: 'L' }).frequency === 3718000 && voiceMarks({ ...l, v: [{ ...l.v[0], hz: 7101640, sb: 'L' }] }, l.at)[0]?.dialHz === 7101500);
const m = voiceMarks(l, 2000);
ok('marks: the four heard now, sorted, at the speech\'s middle, dial = the carrier', m.length === 4 && m[0].hz === 7078500 && m[0].dialHz === 7080000 && m.every((x, i) => !i || x.hz >= m[i - 1].hz));
ok('a mark\'s colour: amber, dim while FAST (both tables agree)', VOICE_LABEL_COLOUR === VOICE_MARK_COLOUR && VOICE_FAST_COLOUR === VOICE_MARK_FAST_COLOUR
   && knownLabelColour(m[0]) === VOICE_MARK_COLOUR && knownLabelColour(m[3]) === VOICE_MARK_FAST_COLOUR);
ok('a stale list draws nothing', voiceMarks(l, 1000 + VOICE_STALE_MS + 1).length === 0);
ok('switched off: nothing', voiceMarks(parseVoices({ ...msg, on: false }, 1000), 1000).length === 0);
ok('an old server (no message): nothing', voiceMarks(null).length === 0 && parseVoices('x') === null);
ok('the subscription', JSON.stringify(voiceSkimMsg(true, { watch: [[4721000, 4727000], [5, 2e6]] })) === '{"type":"voiceskim","on":1,"watch":[[4721000,4727000]]}');
ok('the channel check', JSON.stringify(scanWatchMsg(true, { lo: 144e6, hi: 146e6, step: 12500, pbLo: -6000, pbHi: 6000 })) === '{"type":"scanwatch","on":1,"lo":144000000,"hi":146000000,"step":12500,"pbLo":-6000,"pbHi":6000}'
   && JSON.stringify(scanWatchMsg(false)) === '{"type":"scanwatch","on":0}');
const a = parseScanAct({ cap: [144.37e6, 146.63e6], n: 130, floor: -110, ch: [[145512500, 30], [145600000, 15], ['x', 1]] }, 5)!;
ok('scanact parsed', a.n === 130 && a.ch.length === 2 && a.ch[0].hz === 145512500 && a.at === 5);
{
  const scr = readFileSync('src/screens/SDRScreen.tsx', 'utf8'), web = readFileSync('web/client/src/main.ts', 'utf8');
  ok('web: a list 30 s old is dropped on a 5 s timer', /voiceStaleTimer = window\.setInterval\([^\n]*30_000\)[^\n]*voiceList = null/.test(web));
  ok('app: the same — every 5 s, a list VOICE_STALE_MS old is dropped and the marks redrawn (setVoiceList(null))',
     /Date\.now\(\) - l\.at > VOICE_STALE_MS\) \{ voiceListRef\.current = null; voiceKeyRef\.current = ''; voiceLive\.set\(null\); \}\s*\}, 5000\)/.test(scr));
}
console.log(`\ntest_voice_skim: ${passes} passed, ${fails} failed`);
process.exit(fails ? 1 : 0);
