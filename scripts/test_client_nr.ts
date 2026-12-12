/**
 * test_client_nr.ts — src/services/clientNrMode.ts: where the APP's noise reduction runs on every kind of server, the
 * never-blind rule, and the format-6 frame (android/app/src/main/cpp/vibe_nr_side.h).
 *   Run: node --no-warnings --max-old-space-size=512 scripts/test_client_nr.ts
 * ★ SILENT: no audio, no network.
 */
import { CLIENT_NR_STALE_MS, NR_SIDE_FLAG, NrValuesFreshness, clientNrOffered, clientNrState, clientShouldRunNotch,
         clientShouldRunNr, notchMessage, nrMessage, nrRoute, onClientNrFresh, parseNrSideFrame, setClientNrState, nrLiveShown }
  from '../src/services/clientNrMode.ts';
import { readFileSync } from 'node:fs';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { (c ? pass++ : fail++); console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const J = (x: unknown) => JSON.stringify(x);

/** A format-6 frame as vibe_nr_side.h header() builds it. */
function frame(gainDb: number, carrierDb: number, snrDb: number, flags: number, payload: number[] = [0xfc, 1, 2], sideLen = 8) {
  const b = new Uint8Array(8 + sideLen + payload.length);
  b[0] = 2; b[1] = 6; b[2] = 0x80; b[3] = 0xbb; b[4] = 0; b[5] = 0; b[6] = 3; b[7] = sideLen;
  const w = (o: number, v: number) => { const u = v & 0xffff; b[8 + o] = u & 0xff; b[9 + o] = u >> 8; };
  const q = (v: number) => (Number.isFinite(v) ? Math.round(v * 100) : -32768);
  w(0, q(gainDb)); w(2, q(carrierDb)); w(4, q(snrDb)); b[14] = flags; b[15] = 1;
  b.set(payload, 8 + sideLen);
  return b;
}

console.log('── the decision table (Stuart 12-02) ──');
const newShared = { clientNr: { v: 1 } };
ok(clientNrOffered(newShared) === 1, 'row 1: a new shared-tuner VibeServer offers clientNr v1');
ok(clientNrOffered({ nr: true, nrStrength: 0.5 }) === 0, 'row 2: an older VibeServer (no field) → 0');
ok(clientNrOffered({ nrAuto: false }) === 0 && clientNrOffered(null) === 0 && clientNrOffered(undefined) === 0, 'row 3: a locked-range radio sends no field → 0');
ok(clientNrOffered({ clientNr: { v: 'x' } }) === 0 && clientNrOffered({ clientNr: true }) === 0, 'a malformed field is not an offer');
ok(nrRoute('vibeserver', 1, true) === 'client', 'row 1, values arriving → client NR');
ok(nrRoute('vibeserver', 1, false) === 'server', 'row 1, values NOT arriving → the server runs this listener\'s NR');
ok(nrRoute('vibeserver', 0, false) === 'server-legacy', 'rows 2 + 3 without values → the old server path');
// ★★★ 12-12 a locked range's WFM stereo frames carry the values (no clientNr offer): the client's, as the web's ClientNrMode
ok(nrRoute('vibeserver', 0, true) === 'client', 'row 3 with values arriving (locked range, WFM stereo) → client NR (G), as the web');
ok(nrRoute('other', 1, true) === 'on-device' && nrRoute('other', 0, false) === 'on-device', 'row 4: Kiwi / UberSDR / OWRX → the existing on-device path');

console.log('── the messages ──');
ok(J(nrMessage('server-legacy', true, 1.4, true)) === J({ type: 'nr', on: true, strength: 1.4, auto: true }), 'legacy `nr` is byte-for-byte the old one — no `at`');
ok(J(nrMessage('server-legacy', false)) === J({ type: 'nr', on: false }), 'legacy toggle stays a toggle (no strength invented)');
ok(J(nrMessage('client', true, 1.0, false)) === J({ type: 'nr', on: true, strength: 1, auto: false, at: 'client' }), 'client → at:client');
ok(J(nrMessage('server', true, 1.0)) === J({ type: 'nr', on: true, strength: 1, at: 'server' }), 'server fallback → at:server');
ok(nrMessage('on-device', true, 1) === null && notchMessage('on-device', true) === null, 'on-device sends nothing to a server');
ok(J(notchMessage('server-legacy', true)) === J({ type: 'notch', on: true }), 'legacy notch unchanged');
ok(J(notchMessage('client', true)) === J({ type: 'notch', on: true, at: 'client' }), 'client notch → at:client');

console.log('── the frame ──');
const f = parseNrSideFrame(frame(-23.45, -61.2, 17.5, NR_SIDE_FLAG.mono | NR_SIDE_FLAG.broadcast));
ok(!!f && Math.abs(f.side.gainDb + 23.45) < 1e-9 && Math.abs(f.side.carrierDb + 61.2) < 1e-9 && Math.abs(f.side.snrDb - 17.5) < 1e-9, 'gain / carrier / SNR in dB×100');
ok(!!f && f.inner === 3 && f.payloadOffset === 16 && f.side.version === 1, 'inner Opus, payload after the 16-byte header');
const n = parseNrSideFrame(frame(12, NaN, NaN, NR_SIDE_FLAG.mono));
ok(!!n && Number.isNaN(n.side.carrierDb) && Number.isNaN(n.side.snrDb) && n.side.gainDb === 12, 'NaN carrier (not AM) and NaN SNR survive');
const longer = parseNrSideFrame(frame(1, 2, 3, NR_SIDE_FLAG.mono, [9, 9], 12));
ok(!!longer && longer.payloadOffset === 20 && longer.side.gainDb === 1, 'a later, longer side block is skipped by its length');
ok(parseNrSideFrame(new Uint8Array([2, 3, 0x80, 0xbb, 0, 0, 1, 2, 3])) === null, 'a plain Opus frame (format 3) is not a values frame');
ok(parseNrSideFrame(frame(0, 0, 0, 2).slice(0, 12)) === null, 'a truncated frame is refused');
ok(parseNrSideFrame(Object.assign(frame(0, 0, 0, 2), { 7: 4 })) === null, 'a side block shorter than v1 is refused');

console.log('── NEVER BLIND: NR runs only on frames that carry the values ──');
ok(!clientShouldRunNr(null) && !clientShouldRunNr(undefined), 'no values → NR refuses to run');
ok(clientShouldRunNr(f!.side), 'values + mono → runs');
ok(!clientShouldRunNr(parseNrSideFrame(frame(0, NaN, NaN, 0))!.side), 'stereo content (WFM) → never (the server never NR\'d stereo either)');
ok(!clientShouldRunNr(parseNrSideFrame(frame(0, NaN, NaN, NR_SIDE_FLAG.mono | NR_SIDE_FLAG.serverNr))!.side), 'the server already ran it (its fallback) → not twice');
ok(clientShouldRunNotch(f!.side) && !clientShouldRunNotch(parseNrSideFrame(frame(0, NaN, NaN, NR_SIDE_FLAG.mono | NR_SIDE_FLAG.serverNotch))!.side), 'notch: same rule, its own flag');

console.log('── the stale rule ──');
const fr = new NrValuesFreshness();
ok(!fr.fresh && !fr.noteFrame(false, 0), 'starts NOT fresh: at:client is never claimed before values arrive');
ok(fr.noteFrame(true, 100) && fr.fresh, 'the first frame with values → fresh');
ok(!fr.noteFrame(false, 100 + CLIENT_NR_STALE_MS) && fr.fresh, 'audio without values for exactly 1 s → still fresh');
ok(fr.noteFrame(false, 101 + CLIENT_NR_STALE_MS) && !fr.fresh, '…for more than 1 s → stale (ask the server)');
ok(fr.noteFrame(true, 5000) && fr.fresh, 'values back → fresh again (take it back)');
ok(fr.reset() && !fr.fresh, 'a new audio connection starts not fresh');
ok(!fr.noteFrame(false, 1e9), 'no values ever → never fresh, no flapping');

console.log('── the per-session store ──');
let calls = 0;
const off = onClientNrFresh('s1', () => { calls++; });
setClientNrState('s1', { live: 0.8 });
ok(calls === 0 && clientNrState('s1').live === 0.8, 'a live level alone notifies nobody');
setClientNrState('s1', { fresh: true });
setClientNrState('s1', { fresh: true });
ok(calls === 1 && clientNrState('s1').fresh, 'a freshness CHANGE notifies once');
ok(!clientNrState('s2').fresh, 'another listener (the second server) is not affected');
off(); setClientNrState('s1', { fresh: false });
ok(calls === 1, 'unsubscribed');


console.log('\n── ★★★ b101 Adaptive NR\u2019s level for the badge on either route (audit 12-05 #14b) ──');
{
  const now = 1_000_000;
  ok(nrLiveShown('client', { live: 0.8, at: now - 200 }, 0.4, now) === 0.8, 'client route, its engine running: the engine\u2019s level');
  ok(nrLiveShown('client', { live: 0.8, at: now - 5000 }, 0.4, now) === 0.4, 'client route, its engine idle (stereo AM / kServerNr): the server\u2019s sig.nrLive — never frozen');
  ok(Number.isNaN(nrLiveShown('client', { live: 0.8, at: now - 5000 }, NaN, now)), 'neither fresh: NaN (the badge shows the slider)');
  ok(nrLiveShown('server', { live: 0.8, at: now }, 0.3, now) === 0.3, 'server route: the server\u2019s');
  ok(nrLiveShown('client', { live: -1, at: now }, 0.3, now) === 0.3, 'no client level (−1): the server\u2019s');
  setClientNrState('s9', { fresh: true, live: 0.6 });
  const st = clientNrState('s9');
  ok(st.live === 0.6 && Math.abs(st.liveAt - Date.now()) < 1000, 'a live level is stamped');
  setClientNrState('s9', { fresh: true, live: NaN });
  ok(clientNrState('s9').liveAt === st.liveAt, 'no level (the pump\u2019s −1): the stamp stays (so it goes stale)');
  const fs = { readFileSync };
  const ad = fs.readFileSync('src/services/VibeServerAdapter.ts', 'utf8'), wm = fs.readFileSync('web/client/src/main.ts', 'utf8');
  ok(/return nrLiveShown\(c\.nrRouteNow\(\), c\.clientNrLiveAt\(\), srv, now, maxAgeMs\)/.test(ad), 'the app\u2019s nrLive uses it');
  ok(/nrLevelInUse\(audio\?\.cnrAt === 'client' \? 'client' : 'server'/.test(wm) && /cnrLiveAt = Date\.now\(\)/.test(fs.readFileSync('web/client/src/audio.ts', 'utf8')), 'the web page uses it (the engine\u2019s level stamped)');
}

console.log('\n── ★★★ b101 ONE AUTO NOTCH preference in the app (audit 12-05 #8) ──');
{
  const fs = { readFileSync };
  const sc = fs.readFileSync('src/screens/SDRScreen.tsx', 'utf8');
  ok(/const AUTO_NOTCH_KEY = 'lsv_auto_notch';/.test(sc) && /AsyncStorage\.multiGet\(\[AUTO_NOTCH_KEY, HET_NOTCH_KEY\]\)/.test(sc), 'one key; the old whistle key read once as its first value');
  ok(/const nWant = notchWantRef\.current \?\? hwNotchRef\.current;/.test(sc) && /if \(rep\.notch !== undefined && nWant !== rep\.notch\) c\?\.setNotch\?\.\(nWant\);/.test(sc), 'the NR restate states the LMS notch from it');
  ok(/const want = notchWantRef\.current \?\? false;/.test(sc), 'the first hwinfo states the whistle notch from it');
  ok(/const notch = notchWantRef\.current \?\? false;/.test(sc) && /notchWantRef\.current === null && typeof prefs\.notch === 'boolean'/.test(sc), 'the per-radio blob no longer decides it (it seeds it once)');
  ok(/if \(rc\) hetNotchOnly\(on\);/.test(sc) && !/rc && hetNotchKnown\) hetNotchOnly/.test(sc), 'a press before hetNotchKnown sets both (the restate sends the preference)');
  ok(/if \(hetNotchSentRef\.current\) \(client\.current/.test(sc), 'the whistle half is sent once this connection stated it, never twice');
  ok(!/HET_NOTCH_KEY, on \? '1' : '0'/.test(sc), 'nothing writes the old key');
}
{ // ★★★ 12-09 (Stuart: the app stuck on NR75) a server's REPORT of Adaptive paints; only a press or the restore is remembered
  const sd = readFileSync('src/screens/SDRScreen.tsx', 'utf8');
  ok(/nrAuto: nrAutoWantRef\.current \?\? hwNrAuto,/.test(sd), 'the saved Adaptive is the listener\'s choice, not the last report');
  ok(/hwNrAutoRef\.current = on; nrAutoWantRef\.current = on;/.test(sd), 'a press sets the choice');
  ok(/if \(prefs\.nrAuto !== undefined\) nrAutoWantRef\.current = prefs\.nrAuto === true;/.test(sd), 'the restore sets the choice');
  ok(/const auto = hasAuto && \(nrAutoWantRef\.current \?\? hwNrAutoRef\.current\) && lvl > 0;/.test(sd), 'the restate on connect states the choice');
  ok(!/nrAutoWantRef\.current = au\b|nrAutoWantRef\.current = st\./.test(sd), 'no report writes the choice');
}
console.log(`\n${pass} passed, ${fail} failed`);
if (fail) process.exit(1);
