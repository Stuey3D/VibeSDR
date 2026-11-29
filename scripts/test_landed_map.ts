// test_landed_map.ts — ★★ b98-2 THE OWNER'S LANDING MAP, OPENED (src/utils/landedMap.ts; Stuart 11-29: the radio landed on ISM 868
// but the map stayed shut). The latch: once per landing, never forced back, an older server changes nothing; plus the wiring
// in the web page, the app and the server.   npx tsx scripts/test_landed_map.ts
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { LandedMapLatch, landedSanitise, LANDED_WAIT_MS } from '../src/utils/landedMap';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const MSG = { type: 'landed', map: 'amateur', mode: 'ism', band: '868' };

// ── the message ──
ok(JSON.stringify(landedSanitise(MSG)) === JSON.stringify({ map: 'amateur', mode: 'ism', band: '868' }), 'the server\'s message read');
ok(landedSanitise({ ...MSG, type: 'ism' }) === null && landedSanitise(null) === null && landedSanitise('x') === null, 'anything else: null');
ok(landedSanitise({ ...MSG, map: 'evil' }) === null && landedSanitise({ ...MSG, mode: '<b>' }) === null, 'an unknown map or a bad mode word: null');

// ── the latch ──
{ const L = new LandedMapLatch(); const t = 1000;
  ok(!L.landed(landedSanitise(MSG)!, t, false) && L.pending === 'ism', 'landed before the first ISM report: armed, nothing opened yet');
  ok(L.modeOn('ism', t + 800), 'the first ISM report opens the map');
  ok(!L.modeOn('ism', t + 1800) && !L.modeOn('ism', t + 60_000), 'every later report: never again (a closed map stays closed)');
  ok(!L.landed(landedSanitise(MSG)!, t + 90_000, true), 'a second landing message on the same page (a reconnect): never re-opens');
}
{ const L = new LandedMapLatch();
  ok(L.landed(landedSanitise(MSG)!, 0, true) && L.used, 'landed with ISM already showing (kept running, the map warm): opens at once');
  ok(!L.modeOn('ism', 10), '…and only that once');
}
{ const L = new LandedMapLatch();
  L.landed(landedSanitise(MSG)!, 0, false);
  ok(!L.modeOn('ism', LANDED_WAIT_MS + 1) && L.pending === '', `no ISM within ${LANDED_WAIT_MS / 1000} s (the entry refused): it lapses`);
  ok(!L.modeOn('ism', LANDED_WAIT_MS + 2), '…and a later ISM entry by the listener opens nothing');
}
{ const L = new LandedMapLatch();
  L.landed(landedSanitise(MSG)!, 0, false);
  ok(!L.modeOn('adsb', 10) && L.pending === 'ism', 'another mode\'s report: not this landing');
}
{ const L = new LandedMapLatch();
  ok(!L.landed(landedSanitise({ ...MSG, map: 'avmar', mode: 'adsb' })!, 0, false) && L.pending === '', 'ADS-B / AIS / VDL2 / the VOR map: their mode opens the map already — the latch stays out');
}
{ const L = new LandedMapLatch();
  ok(!L.modeOn('ism', 0) && !L.modeOn('ism', 1), 'an older server (no message): ISM reports never open the map');
}

// ── the wiring ──
const shim = fs.readFileSync(path.join(root, 'android/app/src/main/cpp/local_sdr_shim.cpp'), 'utf8');
const web = fs.readFileSync(path.join(root, 'web/client/src/main.ts'), 'utf8');
const spec = fs.readFileSync(path.join(root, 'web/client/src/spectrum.ts'), 'utf8');
const sdr = fs.readFileSync(path.join(root, 'src/screens/SDRScreen.tsx'), 'utf8');
const cli = fs.readFileSync(path.join(root, 'src/services/VibeServerClient.ts'), 'utf8');
const lm = shim.indexOf('if (landOnMap) {'), lmEnd = shim.indexOf('if (sharedDialNow && firstOfSession', lm);
const block = lm > 0 && lmEnd > lm ? shim.slice(lm, lmEnd) : '';
ok(/sendText\(sock, landedJ\)/.test(block) && /\\"type\\":\\"landed\\"/.test(block), 'server: the landOnMap block tells that one socket it was landed');
ok((block.match(/sendText\(sock, landedJ\)/g) || []).length === 1 && block.indexOf('sendText(sock, landedJ)') > block.lastIndexOf('landedSession = session'), '…once, only after the landing took (landedSession set)');
ok(/s_landed\[session\] = \{ landedJ,/.test(block) && /if \(!again\.empty\(\) && sock\) sendText\(sock, again\);/.test(shim) && shim.indexOf('sendText(sock, again)') < lm,
   'server: the same session\'s NEXT spectrum socket within 30 s is told too (the page drops the first one at START)');
ok(/case 'landed':/.test(spec) && /onLanded/.test(spec), 'web: spectrum.ts passes the message on');
ok(/landedLatch\.landed\(/.test(web) && /landedLatch\.modeOn\('ism'/.test(web) && /ismMapOpen\(\)/.test(web.slice(web.indexOf('landedLatch.modeOn'), web.indexOf('landedLatch.modeOn') + 200)),
   'web: the latch opens ismMapOpen() on the first ISM report after a landing');
ok(/case 'landed':/.test(cli) && /onLanded/.test(cli), 'app: VibeServerClient passes the message on');
ok(/landedLatch\.current\.landed\(/.test(sdr) && /landedLatch\.current\.modeOn\('ism'/.test(sdr) && /setIsmMapOpen\(true\)/.test(sdr.slice(sdr.indexOf("landedLatch.current.modeOn('ism'"), sdr.indexOf("landedLatch.current.modeOn('ism'") + 200)),
   'app: the latch opens the ISM map on the first ISM report after a landing');

console.log(`\ntest_landed_map: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
