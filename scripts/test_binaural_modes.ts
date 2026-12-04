/**
 * test_binaural_modes.ts — src/services/binauralModes.ts: the b101 BINAURAL AM / BINAURAL I/Q rows (shown only where
 * hwinfo `binaural` lists the mode), the one-feature-has-the-ears rule (lrTakeOver) and the once-a-connection restate;
 * plus the wiring in AudioSheet / SDRScreen / VibeServerWsClient and the BINAURAL → BINAURAL TUNING rename.
 *   Run: node --no-warnings --max-old-space-size=512 scripts/test_binaural_modes.ts
 * ★ SILENT: no audio, no network.
 */
import { readFileSync } from 'node:fs';
import { BINAURAL_AM_HELP, BINAURAL_IQ_HELP, binauralAmShown, binauralIqShown, binauralMessage, binauralRestate,
         binauralServerLive, lrTakeOver, parseBinauralCaps, type LrUse } from '../src/services/binauralModes.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { (c ? pass++ : fail++); console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const same = (a: unknown, b: unknown) => JSON.stringify(a) === JSON.stringify(b);

console.log('── hwinfo `binaural` ──');
ok(parseBinauralCaps(undefined) === null && parseBinauralCaps(null) === null && parseBinauralCaps([]) === null
   && parseBinauralCaps('x') === null, 'absent / not an object (an older server, any other backend) → null: neither row');
const caps = parseBinauralCaps({ amModes: ['AM', 'sam', 7, '<x>'], iqModes: ['usb', 'lsb', 'cwu', 'cwl'], am: true, iq: 'yes' })!;
ok(same(caps.amModes, ['am', 'sam']) && same(caps.iqModes, ['usb', 'lsb', 'cwu', 'cwl']), 'lists cleaned and lower-cased');
ok(caps.am === true && caps.iq === false, 'am / iq only when literally true');
const bare = parseBinauralCaps({})!;
ok(!!bare && bare.amModes.length === 0 && bare.iqModes.length === 0 && !bare.am && !bare.iq, 'an empty object → no modes, both off');

console.log('── which rows are drawn ──');
ok(binauralAmShown(caps, 'AM') && binauralAmShown(caps, 'sam') && !binauralAmShown(caps, 'usb'), 'BINAURAL AM: only in a listed mode');
ok(binauralIqShown(caps, 'usb') && binauralIqShown(caps, 'cwl') && !binauralIqShown(caps, 'am'), 'BINAURAL I/Q: only in a listed mode');
ok(!binauralAmShown(caps, 'wfm') && !binauralIqShown(caps, 'wfm') && !binauralAmShown(caps, 'amst') && !binauralIqShown(caps, 'amst'),
   'WFM / AM stereo (modes of their own) not listed → no binaural row');
const shared = parseBinauralCaps({ amModes: [], iqModes: ['usb'], am: false, iq: false })!;
ok(!binauralAmShown(shared, 'am') && binauralIqShown(shared, 'usb'), 'empty amModes (a shared dial) → no BINAURAL AM row; I/Q unaffected');
ok(!binauralAmShown(null, 'am') && !binauralIqShown(undefined, 'usb'), 'no caps → neither row');

console.log('── Binaural Tuning stands aside while the server makes binaural audio ──');
ok(binauralServerLive(caps, 'am') && !binauralServerLive(caps, 'usb'), 'AM on, in AM → live; in USB (not listed) → not');
ok(!binauralServerLive(null, 'am'), 'no caps → never');

console.log('── who has the ears (lrTakeOver) ──');
const all: LrUse = { binAm: true, binIq: true, vfoStereo: true, tuning: true };
const none: LrUse = { binAm: false, binIq: false, vfoStereo: false, tuning: false };
for (const k of ['binAm', 'binIq'] as const) {
  const n = lrTakeOver(all, k, true);
  ok(n[k] && Object.values(n).filter(Boolean).length === 1, `${k} ON → Binaural Tuning, VFO STEREO and the other OFF`);
}
ok(same(lrTakeOver(all, 'tuning', true), { binAm: false, binIq: false, vfoStereo: true, tuning: true }),
   'Binaural Tuning ON → AM / I/Q OFF, VFO STEREO left ON');
ok(same(lrTakeOver(all, 'vfoStereo', true), { binAm: false, binIq: false, vfoStereo: true, tuning: true }),
   'VFO STEREO ON → AM / I/Q OFF, Binaural Tuning left ON');
ok(same(lrTakeOver({ ...none, binAm: true }, 'tuning', true), { binAm: false, binIq: false, vfoStereo: false, tuning: true }),
   'Binaural Tuning ON over Binaural AM → AM OFF, VFO STEREO stays OFF');
ok(same(lrTakeOver({ ...none, vfoStereo: true }, 'tuning', true), { binAm: false, binIq: false, vfoStereo: true, tuning: true }),
   'Binaural Tuning ON with VFO STEREO ON → both on (the old relationship)');
for (const k of ['binAm', 'binIq', 'vfoStereo', 'tuning'] as const) {
  const off = lrTakeOver(all, k, false);
  ok(!off[k] && Object.values(off).filter(Boolean).length === 3, `${k} OFF → nothing else touched`);
}
ok(same(lrTakeOver(none, 'binIq', true), { binAm: false, binIq: true, vfoStereo: false, tuning: false }), 'from nothing: just that one');

console.log('── the wire ──');
ok(same(binauralMessage(true, false), { type: 'binaural', am: true, iq: false }), 'always both halves');

console.log('── the remembered choice, stated once a connection ──');
const srv = parseBinauralCaps({ amModes: ['am'], iqModes: ['usb'], am: false, iq: false })!;
ok(binauralRestate({ am: null, iq: null }, srv) === null, 'never chosen → the server\'s default stands, nothing sent');
ok(same(binauralRestate({ am: true, iq: false }, srv), { am: true, iq: false }), 'remembered AM on → sent');
ok(binauralRestate({ am: false, iq: false }, srv) === null, 'already what the server has → nothing sent');
ok(same(binauralRestate({ am: true, iq: true }, srv), { am: true, iq: false }), 'never both on (AM wins)');
ok(binauralRestate({ am: true, iq: null }, shared) === null, 'AM not offered here (shared dial) → not asked for');

console.log('── help text promises ──');
ok(/headphones/i.test(BINAURAL_AM_HELP) && /left/.test(BINAURAL_AM_HELP) && /carrier/.test(BINAURAL_AM_HELP), 'AM help: headphones, ears, carrier');
ok(/headphones/i.test(BINAURAL_IQ_HELP) && /90°/.test(BINAURAL_IQ_HELP) && /CW/.test(BINAURAL_IQ_HELP), 'I/Q help: headphones, 90°, CW');

console.log('── wiring ──');
const sheet = readFileSync(new URL('../src/components/AudioSheet.tsx', import.meta.url), 'utf8');
const scr = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
const ws = readFileSync(new URL('../src/services/VibeServerWsClient.ts', import.meta.url), 'utf8');
ok(/>BINAURAL TUNING<\/Text>/.test(sheet) && !/>BINAURAL<\/Text>/.test(sheet), 'AudioSheet: the row reads BINAURAL TUNING');
ok(/>BINAURAL AM<\/Text>/.test(sheet) && />BINAURAL I\/Q<\/Text>/.test(sheet), 'AudioSheet: BINAURAL AM and BINAURAL I/Q rows');
ok((sheet.match(/<Toggle label=\{binaural(Am|Iq) \? 'ON' : 'OFF'\}/g) || []).length === 2, 'AudioSheet: both are Toggles (registered with the pad)');
ok(/setBinaural\(am: boolean, iq: boolean\) \{ this\._sendCtl\(binauralMessage\(am, iq\)\); \}/.test(ws), 'ws client: setBinaural sends the pair');
ok(/parseBinauralCaps\(msg\.binaural\)/.test(ws), 'ws client: hwinfo `binaural` parsed');
ok(/const BINAURAL_KEY = 'lsv_binaural';/.test(scr), 'SDRScreen: Binaural Tuning\'s stored key unchanged (the choice carries over)');
ok(/binSentRef\.current = false;/.test(scr) && /binauralRestate\(binWantRef\.current, caps\)/.test(scr), 'SDRScreen: restated once per connection');
ok(/onBinauralAm=\{binauralAmShown\(binCaps, status\.mode\) \? onBinauralAm : undefined\}/.test(scr)
   && /onBinauralIq=\{binauralIqShown\(binCaps, status\.mode\) \? onBinauralIq : undefined\}/.test(scr), 'SDRScreen: rows only in listed modes');
ok(/onBinauralTuningPress : undefined/.test(scr) && /onVfoStereoPress : undefined/.test(scr), 'SDRScreen: Binaural Tuning and VFO STEREO go through the exclusivity too');
ok(/binauralLive = binaural && !abAudio && !binauralServerLive\(binCaps, status\.mode\)/.test(scr), 'SDRScreen: the pan stands aside while the server is binaural');

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
