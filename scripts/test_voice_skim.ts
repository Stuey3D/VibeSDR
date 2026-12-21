/**
 * ★★★ b101 the HF voice skimmer's client half (src/services/voiceSkim.ts): parse, labels by stage, marks, the tap's tune,
 * the colours kept equal with knownSignals.ts, the subscription and channel-check messages. Run: npx tsx scripts/test_voice_skim.ts
 */
import { parseVoices, voiceLabel, voiceTune, snapSsbCarrier, VoiceCarrierVote, voiceMarks, voiceSkimMsg, scanWatchMsg, parseScanAct, VOICE_LABEL_COLOUR, VOICE_FAST_COLOUR, VOICE_STALE_MS } from '../src/services/voiceSkim.ts';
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
// ★★★ 12-21 THE AIR'S REAL READINGS for Stuart's 3690 voice (every 2 s, 60 s; he landed on 3689.5; 7 of 31 called USB
//     because of a thin signal at its lower edge): latest reading wrong 8/31; the vote must be right 31/31, LSB 31/31.
{
  const rows: [number, number, number, string][] = [
    [3690300,3687449,3690002,'L'],[3689910,3687196,3689614,'L'],[3689900,3686929,3689596,'L'],[3686610,3686912,3689295,'U'],
    [3686680,3686981,3689362,'U'],[3686700,3686995,3689537,'U'],[3686700,3686998,3689445,'U'],[3686700,3686998,3689517,'U'],
    [3689910,3687243,3689611,'L'],[3689910,3687219,3689609,'L'],[3690110,3687227,3689806,'L'],[3690270,3687388,3689974,'L'],
    [3690320,3687549,3690017,'L'],[3690320,3687530,3690025,'L'],[3690330,3687412,3690026,'L'],[3686980,3687276,3689694,'U'],
    [3686950,3687248,3689652,'U'],[3689730,3686920,3689430,'L'],[3690230,3686885,3689926,'L'],[3690300,3687249,3690003,'L'],
    [3690090,3687329,3689794,'L'],[3690120,3687103,3689824,'L'],[3690040,3687008,3689742,'L'],[3690170,3687271,3689872,'L'],
    [3690300,3687105,3690000,'L'],[3690320,3687010,3690022,'L'],[3690330,3687070,3690025,'L'],[3690330,3687287,3690026,'L'],
    [3690060,3687378,3689756,'L'],[3690170,3687256,3689867,'L'],[3690300,3687383,3689999,'L']];
  const vv = new VoiceCarrierVote();
  let latestWrong = 0, hzWrong = 0, sbWrong = 0;
  rows.forEach(([hz, lo, hi, sb], i) => {
    vv.note(i * 2000, [{ id: 7, hz, lo, hi, sb, band: '80m' }]);
    if (sb !== 'L' || snapSsbCarrier(hz, 'L') !== 3_690_000) latestWrong++;
    const p = vv.pick(7)!;
    if (p.hz !== 3_690_000) hzWrong++;
    if (p.sb !== 'L') sbWrong++;
  });
  ok(`the 3690 voice: latest reading wrong ${latestWrong}/${rows.length}; the vote: carrier wrong ${hzWrong}, sideband wrong ${sbWrong}`, hzWrong === 0 && sbWrong === 0 && latestWrong > 0);
  // a REAL USB voice in 80 m (Stuart: "I do see the occasional USB signal in the 40/80m bands"): USB from its 2nd reading
  const u = new VoiceCarrierVote(); const got: string[] = [];
  ['U','U','U','L','U','U'].forEach((sb, i) => { u.note(i * 2000, [{ id: 9, hz: sb === 'U' ? 3_760_100 : 3_763_200, lo: 3_760_400, hi: 3_762_900, sb, band: '80m' }]); const p = u.pick(9)!; got.push(p.sb + (p.hz === 3_760_000 ? '' : '?')); });
  ok(`a real USB voice in 80 m: ${got.join(' ')} (USB from its 3rd reading, ~4 s; a stray L does not flip it back for long)`, got[2] === 'U' && got[5] === 'U');
  // 60 m: no lean — one USB reading is USB
  const s60 = new VoiceCarrierVote(); s60.note(0, [{ id: 3, hz: 5_357_100, lo: 5_357_400, hi: 5_359_800, sb: 'U', band: '60m' }]);
  ok('60 m: no LSB lean', s60.pick(3)?.sb === 'U');
}
// ★★★ 12-21 labels hold through a pause: a voice heard 12 s ago is still labelled, one 25 s ago is not
{
  const row = (id: number, on: boolean, ago: number) => ({ id, band: '80m', hz: 3_690_000 + id * 5000, lo: 3_687_300 + id * 5000, hi: 3_689_900 + id * 5000, sb: 'L', sure: true, st: 2, conf: 90, snr: 8, on, ago, age: 300 });
  const L = parseVoices({ on: true, why: '', tier: 'B', binHz: 988, cap: [0, 32_400_000], v: [row(1, true, 0), row(2, false, 12), row(3, false, 25)] }, 1000)!;
  const ids = voiceMarks(L, 1000).map((m) => m.dialHz);
  ok(`labels: on now + 12 s ago shown, 25 s ago gone (${ids.length})`, ids.length === 2);
  ok('…and the 12 s one goes once the hold runs out', voiceMarks(L, 1000 + 9000).length === 1);
}
console.log(`\ntest_voice_skim: ${passes} passed, ${fails} failed`);
process.exit(fails ? 1 : 0);
