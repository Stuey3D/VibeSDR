// test_listener_place.ts — THE LISTENER'S PLACE ON THEIR OWN VFO (src/services/listenerPlace.ts, Stuart 12-12, build 632):
// "the app isn't remembering my place when I reconnect to the M1 Air … it's dropped me on Caroline" + "it's forgetting
// my NR settings too". One decision did both: the Air's RX888 (0–32.4 MHz LOCKED, 50 individual VFOs) reached without
// the door's card was judged by /vibeserver.json's maxUsers alone and called a SHARED DIAL.
//
// Proves:
//   • the decision, fed the Air's own answers (shapes recorded 12-12, serial replaced): locked range ≠ shared; an
//     unlocked multi-listener radio still is; a one-listener radio is not; unknown stays timid for the audio assert;
//   • fetchOccupancy reads rangeHi into `locked` (rangeLo 0 is a real window starting at DC), fetchRadioSelf finds the
//     radio's id + serial behind /r/<id>, the door parses `serial`;
//   • the key is the RADIO, not the URL: same serial over the LAN, the tunnel and a new tunnel → one key; no serial →
//     server name + radio id; nothing → null (old key kept); the serial is never in the key;
//   • the place: parse (old {frequency, mode} blobs too), clamp to the window;
//   • the wiring: SDRScreen decides with sharedBeforeConnect / mayAssertOnConnect, reads the place key first, applies
//     the place before connect, a deep link drops it; the client puts the passband back only on its own VFO; the screen
//     follows config.shared; the NR blob saves the CHOICE, never a report.
//
// Run: npx tsx scripts/test_listener_place.ts
import { readFileSync } from 'node:fs';
import { radioIdentity, placeKey, parsePlace, placeReachable, sharedBeforeConnect, mayAssertOnConnect, PLACE_PREFIX }
  from '../src/services/listenerPlace';
import { fetchOccupancy } from '../src/services/sdrTypes';
import { fetchRadioSelf, fetchFrontDoor, isSharedDial } from '../src/services/vibeserverRadios';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const src = (p: string) => readFileSync(`${__dirname}/../${p}`, 'utf8');
console.log('test_listener_place');

const SERIAL = '00000000DEADBEEF';
// The Air's answers, 12-12 (the radio's own /r/<id> address and the door), trimmed to the fields that matter.
const AIR_RADIO_JSON = { server: 'vibeserver', version: '12.0.0~beta103r5', maxUsers: 50, rangeLo: 0, rangeHi: 32400000,
  antenna: 'MLA30+', instance: '95bfc62d1dec-15afc' };
const AIR_RADIO_RADIOS = { frontDoor: false, name: 'Stuey3D M1 MacBook Air', radios: [
  { id: 'cf90608c', serial: SERIAL, label: 'RX888 MkII', driver: 'rx888', users: 50, locked: true,
    coverage: [[1000, 32400000]], allowed: [[1000, 32400000]], centreHz: 16200000, mode: 'am' }] };
const AIR_DOOR = { ...AIR_RADIO_RADIOS, frontDoor: true };

const routes: Record<string, unknown> = {};
(globalThis as any).fetch = async (url: string) => {
  const path = url.replace(/^https?:\/\/[^/]+/, '').replace(/\?.*$/, '');
  const body = routes[path];
  return { ok: body !== undefined, json: async () => body } as Response;
};

async function main() {
// ── 1. the decision, on the Air's own answers ──
routes['/r/cf90608c/vibeserver.json'] = AIR_RADIO_JSON;
routes['/r/cf90608c/vibeserver/radios'] = AIR_RADIO_RADIOS;
routes['/vibeserver/radios'] = AIR_DOOR;
const occ = await fetchOccupancy('https://air.example/r/cf90608c');
ok(!!occ && occ.maxUsers === 50 && occ.locked === true, 'fetchOccupancy: maxUsers 50 and LOCKED (rangeHi 32.4 MHz)');
ok(!!occ && !!occ.range && occ.range[0] === 0 && occ.range[1] === 32400000, '…the window [0, 32.4 MHz] — rangeLo 0 is a real edge, not "unlocked"');
ok(!sharedBeforeConnect(null, occ), 'THE BUG: the Air\'s locked RX888 is NOT a shared dial (was: maxUsers > 1 ⇒ shared)');
ok(mayAssertOnConnect(null, occ), '…so arriving may put the listener\'s own VFO back (assertTuneOk)');
ok(sharedBeforeConnect(null, { maxUsers: 10 }), 'an UNLOCKED radio for 10 (the XCover) is still a shared dial');
ok(sharedBeforeConnect(null, { maxUsers: 10, locked: false }), '…and says so when rangeHi is 0');
ok(!sharedBeforeConnect(null, { maxUsers: 1 }) && mayAssertOnConnect(null, { maxUsers: 1 }), 'a one-listener radio is the listener\'s');
ok(!sharedBeforeConnect(null, null) && !mayAssertOnConnect(null, null), 'no answer in time: not called shared, but the audio socket stays timid (the config restores)');
{
  routes['/x/vibeserver.json'] = { server: 'vibeserver', maxUsers: 4 };
  const old = await fetchOccupancy('https://old.example/x');
  ok(!!old && old.locked === undefined && sharedBeforeConnect(null, old), 'an older server with no rangeHi: today\'s answer (shared) is kept');
}
const door = await fetchFrontDoor('https://air.example');
const card = door?.radios[0];
ok(!!card && card.locked && card.serial === SERIAL, 'the door\'s card: locked, and its serial is read');
ok(!!card && !sharedBeforeConnect(card, null) && !isSharedDial(card) && mayAssertOnConnect(card, null), 'the card path agrees: own VFO');
ok(sharedBeforeConnect({ locked: false, users: 3 }, null) && !mayAssertOnConnect({ locked: false, users: 3 }, null), 'an unlocked card for 3 is shared');

// ── 2. who the radio is — never the URL ──
const self = await fetchRadioSelf('https://air.example/r/cf90608c');
ok(!!self && self.radioId === 'cf90608c' && self.serial === SERIAL && self.serverName === 'Stuey3D M1 MacBook Air',
   'fetchRadioSelf at /r/<id>: id, serial and the machine\'s name');
{
  routes['/vibeserver/radios'] = { name: 'Lone Pi', radios: [] };
  const lone = await fetchRadioSelf('http://192.168.1.5:48000');
  ok(!!lone && lone.serverName === 'Lone Pi' && lone.radioId === '' && lone.serial === '', 'a plain single-radio server: name only');
  routes['/vibeserver/radios'] = AIR_DOOR;
}
ok((await fetchRadioSelf('https://nothing.example/r/zz')) === null, 'no answer → null (the old key is kept)');
const kSerial = radioIdentity({ serial: SERIAL });
ok(!!kSerial && radioIdentity({ serial: SERIAL.toLowerCase(), serverName: 'renamed', radioId: 'other' }) === kSerial,
   'the serial decides: a rename, a new radio id, any case — one key');
ok(!!kSerial && !placeKey(kSerial).includes(SERIAL) && !placeKey(kSerial).toUpperCase().includes(SERIAL), 'the serial is never written into the key');
ok(placeKey(kSerial!).startsWith(PLACE_PREFIX) && !placeKey(kSerial!).includes('://'), 'no URL in the key (a quick tunnel changes on every restart)');
const kName = radioIdentity({ serverName: 'Stuey3D M1 MacBook Air', radioId: 'cf90608c' });
ok(!!kName && kName !== kSerial && kName === radioIdentity({ serverName: 'stuey3d m1 macbook air ', radioId: 'cf90608c' }),
   'no serial: server name + radio id (case / space tolerant)');
ok(kName !== radioIdentity({ serverName: 'Stuey3D M1 MacBook Air', radioId: 'aa11' }), '…two radios on one server keep two places');
ok(radioIdentity({}) === null && radioIdentity({ radioId: 'x' }) === null, 'nothing stable → null');

// ── 3. the place ──
const full = parsePlace(JSON.stringify({ frequency: 7074000.4, mode: 'usb', bwLow: 100, bwHigh: 2900, step: 500,
                                        viewCentre: 7100000, binBandwidth: 24.5, at: 1 }));
ok(!!full && full.frequency === 7074000 && full.mode === 'usb' && full.bwLow === 100 && full.bwHigh === 2900
   && full.step === 500 && full.viewCentre === 7100000 && full.binBandwidth === 24.5, 'a full place parses (frequency rounded)');
const old = parsePlace(JSON.stringify({ frequency: 909000, mode: 'am', at: 5 }));
ok(!!old && old.frequency === 909000 && old.bwLow === undefined && old.viewCentre === undefined, 'an old lsv_last_tune blob: frequency + mode only');
ok(parsePlace('{') === null && parsePlace(null) === null && parsePlace(JSON.stringify({ frequency: -1 })) === null, 'bad data → null');
ok(parsePlace(JSON.stringify({ frequency: 1e6, mode: 'am', bwLow: 5, bwHigh: 1 }))?.bwLow === undefined, 'an inverted passband is dropped');
ok(placeReachable(7074000, [[1000, 32400000]]) && !placeReachable(96600000, [[1000, 32400000]]), 'clamped to the window: 7.074 in, 96.6 out');
ok(placeReachable(96600000, null) && placeReachable(1, []), 'no window known: reachable (the config still checks)');
ok(placeReachable(5e6, [[1e6, 2e6], [4e6, 6e6]]), 'several allowed ranges');

// ── 4. the wiring ──
const scr = src('src/screens/SDRScreen.tsx');
ok(scr.includes('sharedNoDoorRef.current = sharedBeforeConnect(null, occ)') && !/sharedNoDoorRef\.current = !!occ && occ\.maxUsers > 1/.test(scr),
   'SDRScreen: the no-door decision is sharedBeforeConnect, not maxUsers alone');
ok(scr.includes('mayAssertOnConnect(chosenRadio, occ)'), 'SDRScreen: the audio assert follows the same rule');
ok(scr.includes('locked: occ.locked === true, restricted: false'), 'the invented door of one carries the server\'s lock');
ok(/AsyncStorage\.getItem\(placeKeyRef\.current\)[\s\S]{0,200}if \(j == null\) j = await AsyncStorage\.getItem\(tuneKey\)/.test(scr),
   'the place key is read first, the old key once as the migration');
ok(scr.includes('placeReachable(p.frequency, placeRanges)'), 'a remembered frequency outside the window is not restored');
ok(/initialFreq[\s\S]{0,400}restored = true; place = null;/.test(scr), 'a deep link / directory tune wins and drops the rest of the place');
ok(scr.includes('inner.setRestorePlace?.(place)') && scr.includes('if (place.step) setStep(place.step)'), 'passband + view to the client, the step to the screen');
ok(scr.includes('key: placeKeyRef.current ?? (') && scr.includes('flushTune(true)'), 'saved under the place key; the view is written on the way out');
ok(/onSharedDial: \(shared: boolean\) => \{[\s\S]{0,500}restateNrRef\.current\(\)/.test(scr), 'config.shared corrects the guess and states the skipped NR');
ok(scr.includes('nrLevel: nrLevelWantRef.current ?? hwNrLevel'), 'THE NR HALF: the blob saves the listener\'s CHOICE, never a painted report');
ok(/const onLocalNR[\s\S]{0,300}nrLevelWantRef\.current = level/.test(scr), '…set by the slider');
ok(scr.includes('const lvl = nrLevelWantRef.current ?? hwNrLevelRef.current'), '…and the restate states the choice');
const cl = src('src/services/VibeServerWsClient.ts');
ok(/if \(pb && reachable && msg\.shared !== true\) this\.setBandwidth\(pb\[0\], pb\[1\]\)/.test(cl), 'the client: the passband only on our own VFO, inside the window');
ok(/this\.placeBw = null;   \/\/ ★ no remembered tune/.test(cl), '…once, and never later');
ok(/typeof msg\.shared === 'boolean' && msg\.shared !== this\.cfgShared[\s\S]{0,120}onSharedDial/.test(cl), 'the client passes config.shared on');
ok(/if \(msg\.shared === true && !touched\)/.test(cl), 'the view restore still refuses a shared dial (unchanged)');

console.log(`test_listener_place: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
}
main().catch((e) => { console.error(e); process.exit(1); });
