// test_owner_only.ts — the owner-only controls come from the SERVER's list (Stuart 12-03: on the RX888 a listener who
// was not signed in saw the AGC lit and could toggle it). src/utils/ownerOnly.ts: the signed-in admin is never locked;
// a server that sends `ownerOnly` is the authority; an older server (no list) keeps the client's old rule. Also checks
// that every key the server can send (local_sdr_shim.cpp ownerOnlyJson) is a known OwnerKey and that both clients read it.
//   node --no-warnings scripts/test_owner_only.ts
import { readFileSync } from 'node:fs';
import { ownerOnlyFrom, ownerLocked, antennaOwnerLocked, ownerOnlyTip } from '../src/utils/ownerOnly.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };

ok(ownerOnlyFrom(undefined) === null && ownerOnlyFrom('x') === null, 'absent / not a list = null (an older server)');
const L = ownerOnlyFrom(['frontEnd', 'biasT', 7]);
ok(!!L && L.has('frontEnd') && L.has('biasT') && L.size === 2, 'a list keeps its strings only');
ok(ownerLocked(L, 'frontEnd', false, false) === true, '★ the RX888 bug: frontEnd listed, a listener → locked (legacy said free)');
ok(ownerLocked(L, 'frontEnd', true, true) === false, 'the signed-in admin is never locked');
ok(ownerLocked(L, 'ppm', false, true) === false, 'a server list wins over the legacy rule (not listed = free)');
ok(ownerLocked(null, 'ppm', false, true) === true && ownerLocked(null, 'ppm', false, false) === false, 'no list = the legacy rule');
ok(ownerLocked(ownerOnlyFrom([]), 'biasT', false, true) === false, 'an empty list (the machine running it) = nothing locked');
ok(antennaOwnerLocked(ownerOnlyFrom(['frontEnd']), false, false) === true, 'the aerial follows a locked front end');
ok(antennaOwnerLocked(ownerOnlyFrom(['antenna']), false, false) === true, '…and its own pin');
ok(antennaOwnerLocked(ownerOnlyFrom(['antenna']), true, true) === false, '…never for the admin');
ok(ownerOnlyTip(true) === 'Owner only: sign in as ADMIN', 'the tooltip with a password');
ok(/machine running this server/.test(ownerOnlyTip(false)), 'the tooltip with none');

// ── the server's keys are the util's keys ──
const shim = readFileSync(new URL('../android/app/src/main/cpp/local_sdr_shim.cpp', import.meta.url), 'utf8');
const fnAt = shim.indexOf('std::string ownerOnlyJson(');
ok(fnAt > 0, 'the server has ownerOnlyJson');
const fn = shim.slice(fnAt, shim.indexOf('\n    }\n', fnAt));
const sent = [...fn.matchAll(/k\.push_back\("([A-Za-z]+)"\)/g)].map((m) => m[1]);
const util = readFileSync(new URL('../src/utils/ownerOnly.ts', import.meta.url), 'utf8');
const typeAt = util.indexOf('export type OwnerKey');
const typeSrc = util.slice(typeAt, util.indexOf(';', typeAt));
const known = new Set([...typeSrc.matchAll(/'([A-Za-z]+)'/g)].map((m) => m[1]));
ok(sent.length >= 12, `the server sends ${sent.length} keys`);
for (const k of sent) ok(known.has(k), `server key "${k}" is an OwnerKey`);
ok(/ownerOnlyJson\(sock\)/.test(shim), 'hwinfo carries it');
// ── both clients read it ──
const spectrum = readFileSync(new URL('../web/client/src/spectrum.ts', import.meta.url), 'utf8');
const wsApp = readFileSync(new URL('../src/services/VibeServerWsClient.ts', import.meta.url), 'utf8');
ok(/msg\.ownerOnly/.test(spectrum), 'the web client reads hwinfo ownerOnly');
ok(/msg\.ownerOnly/.test(wsApp), 'the app reads hwinfo ownerOnly');
const main = readFileSync(new URL('../web/client/src/main.ts', import.meta.url), 'utf8');
ok(/grey\(byId\('usrpAgc'\), front\)/.test(main), "the web greys the RX888 / USRP AGC switch on a locked front end");
ok(!/'directSampling', 'ahfPpb'/.test(main), "the web's old hand-kept list (with its dead 'directSampling' id) is gone");
const lhp = readFileSync(new URL('../src/components/LocalHardwarePanel.tsx', import.meta.url), 'utf8');
ok(/ownerLk\('agcSet', false\)/.test(lhp) && /disabled=\{agcSetLocked\}/.test(lhp), "app: the RSP AGC TARGET greys on the owner's lock (agcSet)");
ok(/\(!p\.rspVagcRunning \|\| vagcAimsAtSlider\)/.test(lhp), 'app: the AGC TARGET is live under VibeAGC on a server that aims at it');
const sdrApp = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
ok(/antennaLocked=\{antennaOwnerLocked\(/.test(sdrApp), "app: the menu's aerial list follows the server's list (antenna / frontEnd)");

console.log(`\nowner-only controls: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
