// check-icom-servermode.mjs — the app's OWN server screen (ServerModeScreen, which VibeServer Lite renders too) serves
// an Icom receive only, with the same five settings Android's server reads, and draws none of the IQ radio's cards
// for it (docs/ICOM-SUPPORT-PLAN.md "Phase 4 built", AGENTS.md "a control that only works on one radio should not be
// there"). A static check: each line below is one expression a later edit could quietly drop, and neither the app
// nor Lite can be driven headless here. The pure logic (icomPhoneFields, icomPresence) is in test_icom_radio.ts.
import fs from 'node:fs';
const read = (p) => fs.readFileSync(new URL(`../${p}`, import.meta.url), 'utf8');
const S = read('src/screens/ServerModeScreen.tsx');
const V = read('src/services/vibeServer.ts');
const R = read('src/services/icomRadio.ts');
const C = read('src/components/IcomSetupCard.tsx');
const A = read('src/services/androidIcom.ts');
const KT = read('android/app/src/main/java/com/vibesdr/app/VibeIcom.kt');
// ★ beta88: the server runs in its own process (":server") — the start path is VibeServerOps (Start) and VibeServerRestore
//   (a restore after a reboot, a kill or the watchdog), no longer VibeLocalSdrModule.
const OPS = read('android/app/src/main/java/com/vibesdr/app/VibeServerOps.kt');
const RESTORE = read('android/app/src/main/java/com/vibesdr/app/VibeServerRestore.kt');
const PAGE = read('android/app/src/main/cpp/vibe_setup_page.h');
const MODELS = read('android/app/src/main/cpp/icom_models.h');
const LITE = read('lite/app/index.js');
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const has = (src, needle, what) => ok(src.includes(needle), what);

console.log('Icom on the app\'s own server screen');

// ── the five keys: one list, three readers ──
const keys = JSON.parse(R.match(/ICOM_PHONE_KEYS = (\[[^\]]*\])/)[1].replace(/'/g, '"'));
ok(keys.length === 7, `ICOM_PHONE_KEYS has seven keys (${keys.join(', ')})`);
const prep = KT.slice(KT.indexOf('fun prepareStart'), KT.indexOf('fun onServerStarted'));
const ktKeys = [...prep.matchAll(/cfg\.opt(?:Int|Boolean)\("(icom\w+)"/g)].map((m) => m[1]);
ok(JSON.stringify([...ktKeys].sort()) === JSON.stringify([...keys].sort()),
   `VibeIcom.prepareStart reads exactly ICOM_PHONE_KEYS (Kotlin: ${ktKeys.join(', ')})`);
// ★ Defaults agree: the Kotlin optX default = what icomPhoneFields(null) gives.
const ktDefaults = Object.fromEntries([...prep.matchAll(/cfg\.opt(?:Int|Boolean)\("(icom\w+)", (\w+)\)/g)].map((m) => [m[1], m[2]]));
const want = { icomBaud: '115200', icomCiv: '0', icomScopeSpeed: '0', icomTuneLock: 'false', icomPowerOn: 'false', icomAutoOff: 'true', icomOffDelayMin: '5' };
ok(JSON.stringify(ktDefaults) === JSON.stringify(Object.fromEntries(Object.keys(ktDefaults).map((k) => [k, want[k]]))),
   `Kotlin defaults = the setup page's (tune lock OFF, power-on OFF, auto power-off ON after 5 min): ${JSON.stringify(ktDefaults)}`);
for (const k of keys) {
  has(V, `${k}?: `, `VibeServerConfig declares ${k}`);
  ok(new RegExp(`\\b${k}: cfg\\.${k} \\?\\? `).test(V), `nativeServerConfig sends ${k} at a definite value`);
  has(S, `${k}: icomSet.${k}`, `the screen's start config carries ${k}`);
}
has(OPS, 'if (icom) VibeIcom.prepareStart(cfg, dev)', 'the start path (VibeServerOps) hands the whole config to prepareStart');
has(RESTORE, 'if (icom) VibeIcom.prepareStart(cfg, dev)', '…and so does a restore (VibeServerRestore)');

// ── option lists from the radio's menu, not invented here ──
const pageSel = PAGE.slice(PAGE.indexOf('<select id="icomBaud">'), PAGE.indexOf('</select>', PAGE.indexOf('<select id="icomBaud">')));
const pageBauds = [...pageSel.matchAll(/value="(\d+)"/g)].map((m) => Number(m[1]));
const tsBauds = JSON.parse(R.match(/ICOM_BAUDS = (\[[^\]]*\])/)[1]);
ok(pageBauds.length > 0 && JSON.stringify(pageBauds) === JSON.stringify(tsBauds),
   `ICOM_BAUDS = the setup page's baud list, in order (${tsBauds.join(', ')})`);
const pageSpeeds = PAGE.match(/<select id="icomScopeSpeed">(.*?)<\/select>/s)[1];
ok(/value="0">Fast.*value="1">Mid.*value="2">Slow/s.test(pageSpeeds) && /\['Fast', 'Mid', 'Slow'\]/.test(R),
   'scope speed names and values = the setup page\'s');
const pageDelays = [...PAGE.match(/<select id="icomOffDelayMin">(.*?)<\/select>/s)[1].matchAll(/value="(\d+)"/g)].map((m) => Number(m[1]));
const tsDelays = JSON.parse(R.match(/ICOM_OFF_DELAYS = (\[[^\]]*\])/)[1]);
ok(JSON.stringify(pageDelays) === JSON.stringify(tsDelays) && JSON.stringify(tsDelays) === '[0,1,5,10,15,30,60]',
   `"How long after the last user leaves" = the setup page's list (${tsDelays.join(', ')})`);

// ── the copy names every supported Icom, and only those ──
const known = [...MODELS.matchAll(/\{0x[0-9A-Fa-f]+, "([^"]+)",\s*true,/g)].map((m) => m[1]);
const servable = S.match(/const SERVABLE_RADIOS = ([\s\S]*?);\n/)[1];
ok(known.length > 0 && known.every((m) => servable.includes(m)), `"what can be served" names each supported Icom (${known.join(', ')})`);
const unknown = [...MODELS.matchAll(/\{0x[0-9A-Fa-f]+, "([^"]+)",\s*false,/g)].map((m) => m[1]);
ok(unknown.every((m) => !new RegExp(`${m.replace(/[-]/g, '\\-')}(?![0-9A-Za-z])`).test(servable)),
   `…and none it refuses (${unknown.join(', ')})`);
has(servable, 'receive only', 'and says receive only');
ok((S.match(/SERVABLE_RADIOS/g) || []).length >= 3, 'said where no radio is found AND where a Start fails');

// ── the Icom branch comes first, and the IQ cards are behind it ──
ok(S.indexOf('const isIcom = icomHere !== ') > 0 && S.indexOf('const isIcom = icomHere !== ') < S.indexOf('const hasHwSetup = !isAhf && !isAudio;'),
   'isIcom is decided before the hardware cards (else means dongle)');
has(S, 'const hasHwSetup = !isAhf && !isAudio;', 'no converter / hardware cards (and so no bias-T) for an Icom');
has(S, "const radioUseEff: 'single' | 'locked' = isAudio ? 'single' : radioUse;", 'no locked centre for an Icom');
has(S, "const protoEff: Proto = isAudio ? 'vibeserver' : proto;", 'VibeServer only (no RTL-TCP) for an Icom');
has(S, "{isAudio ? (\n          <Text", 'the RTL-TCP card is replaced by a sentence for an Icom');
has(S, 'const secBody_howUsed = (advanced && !isAudio) ? (<>', 'HOW WILL IT BE USED hidden');   // ★ beta96 b96-setupux: each section's body keeps its condition
has(S, 'const secBody_fps = (!isAudio) ? (<>', 'WATERFALL RATE hidden');
has(S, 'const secBody_landing = (!isAudio) ? (<>', 'WHERE LISTENERS START hidden');
has(S, "!!radio && radio.driver !== 'airspyhf' && !isAudio && dabBlocks.length > 0", 'no DAB landing');
has(S, '{isIcom ? icomSetupBlock : isTef ? tefSetupBlock : isRtl ? (<>', 'the Icom card in place of the gain / VibeAGC / IF filter / DS / ppm block');
has(S, "{radioUseEff !== 'locked' && !isAudio && rateBlock}", 'CAPTURE WIDTH hidden');
has(S, 'const secBody_zoom = (advanced && !isAudio) ? (<>', 'ZOOM DETAIL hidden');
has(S, "const secBody_rawIq = (!isLite && !isAudio && capsAllowSetting(radioCapsNow, 'rawIq')) ? (<>", 'RAW IQ OUT hidden');
// ★★ V12 2026-11-05 (vibe_radio_caps.h): VFO A/B and the impulse blanker too — "people will think that they are setting up a standard USB port"
has(S, "{!isAudio && capsAllowSetting(radioCapsNow, 'vfoB') && (", 'VFO A/B hidden');
has(S, "const secBody_nb = (!isAudio && capsAllowSetting(radioCapsNow, 'nbWide')) ? (<>", 'IMPULSE NOISE BLANKER hidden');   // b100 regroup: its own section body
has(S, "const secBody_ceilings = (advanced && radioUseEff === 'single' && !isAudio) ? (<>", 'PER-BAND CEILINGS hidden');
has(S, '{!isAudio && <Row C={C} F={F} k="SAMPLE RATE"', 'no sample-rate row while serving an Icom');
// ★ e95282d89 (modes and decoders as a tree): the switches are modeTree() — BLOCKABLE plus the spots modes — filtered the same way.
// ★★ V12 2026-11-05: and then by the engine's own caps (vibe_radio_caps.h — the Setup page's answer) for EVERY radio
has(S, 'full.filter((m) => !(isIcom && ICOM_NEVER_MODES.includes(m.id)) && !(isTef && TEF_NEVER_MODES.includes(m.id))).filter((m) => modeCapShown(full, m))', 'no WFM / DAB / Adv RDS block chips; caps filter every radio');
has(S, "getRadioCapsFor(drv, String(radio?.model ?? '')", 'the caps come from the engine (vibe_radio_caps.h), not a table of the screen\'s own');

// ── what IS drawn ──
has(S, 'androidIcomFacts()', 'the facts come from androidIcomFacts()');
has(S, "if (!isIcom) { setIcomFacts(null); return; }", '…and only for an Icom');
has(S, 'onPress={() => icomAskForAudio()}', 'the permission is offered again while serving');
has(S, '{icomMicMissing && icomFacts?.audioSupported !== false && (', '…only when it is missing and could help');
has(S, "icomHere === 'maybe'", 'an unnamed CP210x is said to be "maybe an Icom"');
has(S, 'An Icom? Press Start and allow it.', '…in the words the plan gives');
has(S, '<IcomSettingsFields phone ', 'the shared settings, phone variant');
has(S, 'ink={icomInk} Input={TextInput} />', '…with the TV-safe text field (a remote can move past it)');
has(S, '<IcomFacts icom={icomRadioNow}', 'the shared facts while serving');
// ★★★ beta96 Start's refusals are one list (startBlocks, read by pressStart): the CI-V address is its 'hardware' entry
has(S, 'const civBad = isIcom && parseCivHex(icomCivTxt) === null;', 'Start refuses a CI-V address the radio could not have');
has(S, "block: civBad ? 'The Icom", '…named in the Icom transceiver section (red after a refused START)');
const fieldsFn = C.slice(C.indexOf('export function IcomSettingsFields'));
ok(fieldsFn.indexOf('{!phone && (<>') > 0 && fieldsFn.indexOf('{!phone && (<>') < fieldsFn.indexOf('icomAudio'),
   'the phone form draws no audio / port / serial-device (not settings on Android)');
has(LITE, "import ServerModeScreen from '../../src/screens/ServerModeScreen'", 'Lite renders this same screen');

// ★★★ receive only: nothing on this path builds a transmit message.
for (const [name, src] of [['ServerModeScreen', S], ['IcomSetupCard', C], ['androidIcom', A]]) {
  const bad = /type:\s*['"](ptt|tx|transmit)['"]|\bptt\s*:/i.test(src);
  ok(!bad, `${name}: no transmit message anywhere`);
}
console.log(`   ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
