// check-remote-keys.mjs — "Remote access to server settings" (beta88; EVERY setting since 2026-11-20). The same settings
// live in several lists, and they must agree or a setting changed on the /setup page never reaches the phone's screen (or
// the other way round), or — worse — a new setting on the phone's screen is simply not on the page and nobody notices:
//   1. vibe_android_setup.h settingsPatch() — the Android keys a page save may set;
//   2. src/services/serverSettingsMirror.ts — the keys the phone's screen takes back from the server (REMOTE_KEYS plain,
//      SPECIAL_KEYS in the screen's own shape), and what is device-only or not a setting (DEVICE_ONLY, NOT_SETTINGS);
//   3. ServerModeScreen's K table (and the name / location / public-name keys it reads beside it);
//   4. nativeServerConfig (vibeServer.ts) — the config every Start writes WHOLE into the phone's settings store, so a
//      mirrored key it does not send would be wiped by the next Start;
//   5. the header's capture-width lists against the screen's RATE_OPTIONS_*.
//   6. ★★★ b101 every control id of the Setup page (vibe_setup_page.h) against the phone's control table — on it, or listed
//      in NOT_ON_ANDROID with why (Decode everything in range and the heat rule were pruned from the phone in silence).
// ★★★ AND THE GUARD STUART ASKED FOR: a key in the screen's K table that is neither remote nor listed (with why) as
//     device-only or not a setting FAILS here — a future setting cannot be forgotten on the page.
// node scripts/check-remote-keys.mjs
import fs from 'node:fs';
const rd = (p) => fs.readFileSync(new URL('../' + p, import.meta.url), 'utf8');
const header = rd('android/app/src/main/cpp/vibe_android_setup.h');
const mirror = rd('src/services/serverSettingsMirror.ts');
const screen = rd('src/screens/ServerModeScreen.tsx');
const vibeServer = rd('src/services/vibeServer.ts');
const rtlTcp = rd('src/services/rtlTcpServer.ts');
const doc = rd('docs/v12/ANDROID-SERVER-PROCESS.md');
let fail = 0, pass = 0;
const ok = (c, what) => { if (!c || process.env.VERBOSE) console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); c ? pass++ : fail++; };

// ── the constants the files name by identifier ──
const constOf = (src, name) => (src.match(new RegExp(`export const ${name}\\s*=\\s*'([^']+)'`)) || [])[1];
const IDS = { NAME_KEY: constOf(rtlTcp, 'NAME_KEY'), PUBLIC_NAME_KEY: constOf(rtlTcp, 'PUBLIC_NAME_KEY'),
              LOC_KEY: constOf(vibeServer, 'LOC_KEY'), LOCMODE_KEY: constOf(vibeServer, 'LOCMODE_KEY'), LOC_MOVING_KEY: constOf(vibeServer, 'LOC_MOVING_KEY') };
ok(Object.values(IDS).every(Boolean), `the storage-key constants are found (${Object.entries(IDS).map(([k, v]) => k + '=' + v).join(' ')})`);

// ── 1. the header: what a page save sets ──
const patchFn = header.slice(header.indexOf('inline bool settingsPatch(const std::string& body, const std::string& current'));
const patched = new Set([
  ...[...patchFn.matchAll(/p\.set\("([A-Za-z0-9]+)"/g)].map((m) => m[1]),
  ...[...patchFn.matchAll(/(?:str|num|flag|jsonText)\((?:&b|r|b), *"[A-Za-z0-9]+", *"([A-Za-z0-9]+)"/g)].map((m) => m[1]),
  ...[...patchFn.matchAll(/for \(const char\* k : \{([^}]*)\}\)\s*flag\(r, k, k\)/g)].flatMap((m) => [...m[1].matchAll(/"([A-Za-z0-9]+)"/g)].map((x) => x[1])),
]);
// Actions (not stored) and keys derived from another one.
const ACTIONS = new Set(['publicListed']);

// ── 2. the mirror ──
const remote = [...mirror.matchAll(/\{ native: '([A-Za-z0-9]+)',\s*storage: ([A-Za-z_]+|'[a-z_0-9]+'),\s*enc: '([a-z0-9]+)' \}/g)]
  .map((m) => ({ native: m[1], storage: m[2].startsWith("'") ? m[2].slice(1, -1) : IDS[m[2]], enc: m[3] }));
const specialBlock = mirror.slice(mirror.indexOf('export const SPECIAL_KEYS'), mirror.indexOf('};', mirror.indexOf('export const SPECIAL_KEYS')));
const special = new Map([...specialBlock.matchAll(/([A-Za-z0-9]+): \[([^\]]*)\]/g)].map((m) => [m[1], [...m[2].matchAll(/'([a-z_0-9]+)'/g)].map((x) => x[1])]));
const listOf = (name) => {
  const b = mirror.slice(mirror.indexOf(`export const ${name}`), mirror.indexOf('};', mirror.indexOf(`export const ${name}`)));
  return new Map([...b.matchAll(/(vs_[a-z0-9]+): '([^']+)'/g)].map((m) => [m[1], m[2]]));
};
const DEVICE_ONLY = listOf('DEVICE_ONLY'), NOT_SETTINGS = listOf('NOT_SETTINGS');
const mirroredNative = new Set([...remote.map((r) => r.native), ...special.keys()]);
console.log(`remote settings: ${patched.size} keys a page save sets, ${remote.length} plain + ${special.size} special the screen takes back`);
ok(remote.length >= 60 && special.size >= 40, 'the mirror is the whole screen, not the first 28');
for (const k of patched) if (!ACTIONS.has(k)) ok(mirroredNative.has(k), `${k}: set by the page AND taken back by the screen`);
for (const k of mirroredNative) ok(patched.has(k), `${k}: taken back by the screen AND settable from the page`);
ok([...ACTIONS].every((k) => patched.has(k)) && /p\.remove\("publicListed"\)/.test(rd('android/app/src/main/java/com/vibesdr/app/VibeRemoteSetup.kt')),
   'the listing switch is an action: VibeRemoteSetup takes it out and acts, never stores it');

// ── 3. the screen: every storage key the mirror writes is one the screen reads, and every screen key is accounted for ──
const kBlock = screen.slice(screen.indexOf('const K = {'), screen.indexOf('};', screen.indexOf('const K = {')));
const kValues = new Set([...kBlock.matchAll(/'(vs_[a-z0-9]+)'/g)].map((m) => m[1]));
if (/PUBLIC_NAME_KEY/.test(kBlock)) kValues.add(IDS.PUBLIC_NAME_KEY);
const screenReads = new Set([...kValues, IDS.NAME_KEY, IDS.LOC_KEY, IDS.LOCMODE_KEY, IDS.LOC_MOVING_KEY]);
ok(/readPrefs\(AsyncStorage, \[NAME_KEY, LOC_KEY, LOCMODE_KEY, LOC_MOVING_KEY, \.\.\.Object\.values\(K\)\]\)/.test(screen), 'the screen reads its K table, the name and the location in one read');
const mirrorStorage = new Set([...remote.map((r) => r.storage), ...[...special.values()].flat()]);
for (const k of mirrorStorage) ok(screenReads.has(k), `${k} (written by the mirror) is a key the screen reads`);
console.log(`the screen: ${screenReads.size} stored settings`);
const unaccounted = [...screenReads].filter((k) => !mirrorStorage.has(k) && !DEVICE_ONLY.has(k) && !NOT_SETTINGS.has(k));
ok(unaccounted.length === 0, `★ every ServerModeScreen setting is on the remote page, or listed as device-only / not a setting with why`
   + (unaccounted.length ? ` — NOT ACCOUNTED FOR: ${unaccounted.join(', ')}. Put it on the page (vibe_android_setup.h table + pageConfig + settingsPatch, the mirror) or list it in DEVICE_ONLY / NOT_SETTINGS with the reason.` : ''));
for (const [k, why] of [...DEVICE_ONLY, ...NOT_SETTINGS]) ok(why.length > 20 && screenReads.has(k), `${k}: not remote, and says why (and is still a key of the screen's)`);
for (const k of DEVICE_ONLY.keys()) ok(doc.includes(k), `${k}: the device-only list in docs/v12/ANDROID-SERVER-PROCESS.md names it`);
// Not every phone-only fact is a stored key: Android's own permission prompts and switches. The doc and the page's card list them.
for (const w of ['Battery optimisation', 'Start when power returns', 'USB permission', 'Keep radio alive', 'Microphone', 'Remote access to server settings', 'Admin password'])
  ok(rd('android/app/src/main/cpp/vibe_setup_page.h').includes(`"${w}`) && doc.toLowerCase().includes(w.toLowerCase()), `"${w}" is on the page's read-only card and in the doc`);

// ── 4. every mirrored key is in the config every Start writes whole ──
const nsc = vibeServer.slice(vibeServer.indexOf('export function nativeServerConfig('), vibeServer.indexOf('\n}\n', vibeServer.indexOf('export function nativeServerConfig(')));
const fmKeys = rd('src/services/fmDefaults.ts'), rspKeys = rd('src/services/rspCard.ts');
const sentByStart = (k) => new RegExp(`\\b${k}:`).test(nsc) || new RegExp(`\\b${k}:`).test(fmKeys.slice(fmKeys.indexOf('fmDefaultsKeys')))
  || new RegExp(`\\b${k}:`).test(rspKeys.slice(rspKeys.indexOf('rspConfigKeys'))) || /\.\.\.\(cfg\.ppm != null/.test(nsc) && k === 'ppm'
  || (k === 'antennaSwitch' || k === 'antennaMap' || k === 'antennaLocked') && new RegExp(`\\b${k}:`).test(nsc);
for (const k of mirroredNative) {
  if (k === 'publicShareSec') continue;   // ★ the page's own share length: the screen's comes from the running tunnel, so Start does not send it
  ok(sentByStart(k), `${k}: sent by every Start (nativeServerConfig), so a Start never wipes what the page set`);
}

// ── 5. the capture widths ──
const screenRates = (name) => { const b = screen.slice(screen.indexOf(`const ${name} = [`), screen.indexOf('];', screen.indexOf(`const ${name} = [`)));
  return [...b.matchAll(/value: ([0-9_]+)/g)].map((m) => Number(m[1].replace(/_/g, ''))).filter((v) => v > 0); };
const headerRates = (name) => { const m = header.match(new RegExp(`static const std::vector<double> ${name} = \\{([^}]*)\\}`));
  return m ? m[1].split(',').map((x) => Number(x.trim())) : []; };
for (const [scr, hdr] of [['RATE_OPTIONS_RTL', 'rtl'], ['RATE_OPTIONS_HRF', 'hrf'], ['RATE_OPTIONS_RSP', 'rsp'], ['RATE_OPTIONS_AHF', 'ahf'], ['RATE_OPTIONS_ASP', 'asp']]) {
  const a = screenRates(scr).sort((x, y) => x - y).join(','), b = headerRates(hdr).sort((x, y) => x - y).join(',');
  ok(a && a === b, `${scr} = the header's ${hdr} list (${a})`);
}

// ── 6. ★★★ b101 (audit 12-05) EVERY SETUP-PAGE CONTROL REACHES THE PHONE'S PAGE, OR SAYS WHY NOT ──
// The guards above start from the PHONE's screen; a control added to the Linux Setup page (vibe_setup_page.h) that the phone's
// control table forgets is pruned from the phone's /setup page in silence (androidPrune) — Decode everything in range and the
// heat rule both slipped through that way in b101. So every <input>/<select>/<textarea> id the page draws must be a row of
// vibe_android_setup.h's controlTable() or listed here with the reason it is not on Android. A new Setup-page control FAILS
// here until it is one or the other. (AGENTS.md: a control works where it is shown, or it is not shown.)
const NOT_ON_ANDROID = {
  // ★ b103 a TEF6686 receiver (b103): a USB serial port + a soundcard line-in on a Linux/Mac server; Android has no TEF driver
  tefPort: 'TEF6686 onboarding (b104: the phone serves a TEF, but its serial port and sound input are the USB devices Android hands over — nothing to choose, test or level here)',
  tefAudioPick: 'TEF6686 onboarding (b104: the phone serves a TEF, but its serial port and sound input are the USB devices Android hands over — nothing to choose, test or level here)',
  tefAudio: 'TEF6686 onboarding (b104: the phone serves a TEF, but its serial port and sound input are the USB devices Android hands over — nothing to choose, test or level here)',
  tefLiveVol: 'TEF6686 onboarding (b104: the phone serves a TEF, but its serial port and sound input are the USB devices Android hands over — nothing to choose, test or level here)',
  tefInput: 'TEF6686 onboarding (b104: the phone serves a TEF, but its serial port and sound input are the USB devices Android hands over — nothing to choose, test or level here)',
  tefMixerVal: 'TEF6686 onboarding (b104: the phone serves a TEF, but its serial port and sound input are the USB devices Android hands over — nothing to choose, test or level here)',
  tefTuneTo: 'TEF6686 onboarding (b104: the phone serves a TEF, but its serial port and sound input are the USB devices Android hands over — nothing to choose, test or level here)',
  tefTuneLock: 'TEF6686 "only I may tune" — not on the phone yet (b104 serves a TEF with the ordinary dial rules); owed',
  tefModeAuto: 'TEF6686 onboarding (b104: the phone serves a TEF, but its serial port and sound input are the USB devices Android hands over — nothing to choose, test or level here)',
  tefModeManual: 'TEF6686 onboarding (b104: the phone serves a TEF, but its serial port and sound input are the USB devices Android hands over — nothing to choose, test or level here)',
  tefLevelMode: 'TEF6686 onboarding (b104: the phone serves a TEF, but its serial port and sound input are the USB devices Android hands over — nothing to choose, test or level here)',
  tefLevelCal: 'TEF6686 onboarding (b104: the phone serves a TEF, but its serial port and sound input are the USB devices Android hands over — nothing to choose, test or level here)',
  tefClipGuard: 'TEF6686 onboarding (b104: the phone serves a TEF, but its serial port and sound input are the USB devices Android hands over — nothing to choose, test or level here)',
  tefLevelRanges: 'TEF6686 onboarding (b104: the phone serves a TEF, but its serial port and sound input are the USB devices Android hands over — nothing to choose, test or level here)',
  // the page's own doors — sign-in, first-run claim, the one-time setup code: on the phone its own screen is the setup
  claimPass: 'the first-run claim password — the phone\'s screen sets the admin password on the device itself',
  claimPass2: 'the first-run claim password, typed twice — the phone\'s screen sets it on the device',
  claimPin: 'the first-run claim PIN — the phone\'s screen is the first run',
  pass: 'the admin sign-in box — a door to the page, not a setting',
  adminLapsePass: 'the admin re-sign-in after an idle lapse — a door to the page, not a setting',
  setupCode: 'the one-time setup code — the way IN from another device, not a setting',
  codePw: 'the setup code\'s first admin password — on the phone the screen sets it',
  codePw2: 'the setup code\'s first admin password, typed twice — on the phone the screen sets it',
  codeRemote: 'the setup code\'s remote-access tick at Finish — the phone\'s screen has its own switch',
  // the machine: an Android app cannot reach these
  winAutoOn: 'Start with Windows — a Windows server\'s Scheduled Task; no such thing on a phone',
  cpuGovernor: 'the Linux cpufreq governor — an Android app cannot set one',
  wifiIgnore: 'Pocket (Pi image) Wi-Fi — Android owns its own network',
  apSsid: 'Pocket (Pi image) hotspot name — Android owns its own network',
  apPsk: 'Pocket (Pi image) hotspot password — Android owns its own network',
  wifiCountry: 'Pocket (Pi image) Wi-Fi country — Android owns its own radio regulations',
  sshPass: 'Pocket (Pi image) SSH password — there is no SSH on a phone',
  sshPass2: 'Pocket (Pi image) SSH password, typed twice — there is no SSH on a phone',
  srvPort: 'the listening port — the phone takes the first free one of 48000-48049 itself',
  benchWideRadio: 'the WIDE benchmark\'s radio — only the desktop server offers a wide benchmark (vsWideOffer)',
  benchWideRate: 'the WIDE benchmark\'s rate — only the desktop server offers a wide benchmark (vsWideOffer)',
  fpsDefault: 'the machine\'s frame rate for every radio — a phone serves one radio, so its maxFps IS the server\'s',
  // the listing: the phone registers only the Automatic tunnel (VibeTunnel.kt)
  reachAuto: 'how listeners reach it — the phone server is always the Automatic tunnel',
  reachOwn: 'an own address — the phone cannot make a direct listing',
  reachHttps: 'an own HTTPS address — the phone cannot make a direct listing',
  dirAlias: 'the vibesdr.net alias opt-out — the phone always lists through the tunnel',
  dirPublicUrl: 'the public address — the phone\'s comes from its running tunnel (androidPrune hides it on purpose)',
  tunnelResume: 'resume the tunnel — the phone\'s tunnel follows its own start (androidPrune hides it on purpose)',
  batteryResumeAt: 'battery resume — derived on the phone as pause + 20 (androidPrune hides it on purpose)',
  homeLocator: 'On tour\'s home box — a phone\'s home IS its place, which follows its moves (VibeTunnel.setTour)',
  // multi-radio boxes and radios the app cannot serve
  rtlSerialNow: 'the RTL serial that tells several radios apart — a phone serves one radio',
  serialA: 'a radio serial on a multi-radio box — a phone serves one radio',
  serialB: 'a radio serial on a multi-radio box — a phone serves one radio',
  releaseWhenIdle: 'let another program use this radio — no other program can take a USB radio the app holds',
  icomAudio: 'the Icom\'s Linux audio device — Android finds the Icom\'s audio itself',
  icomPort: 'the Icom\'s serial port — Android finds the Icom on USB itself',
  icomTtyOk: 'the Linux tty permission for an Icom — not a thing on Android',
  rx888Ppm: 'RX888 — served by rx888_source on 64-bit Linux only; not in the app\'s CMakeLists',
  rx888AgcTarget: 'RX888 VibeAGC level — RX888 is 64-bit Linux only; not in the app\'s CMakeLists',
  usrpRxBw: 'USRP — UHD is not built for Android',
  autoStepDown: 'RX888/USRP have no Android driver — drop to a lower rate automatically (b101, owner-only, the RX888 / USRP cards)',
  usrpImgName: 'USRP FPGA image — UHD is not built for Android',
  usrpImgFile: 'USRP FPGA image upload — UHD is not built for Android',
  // ★★★ b101-setup-parity dcRepair, sharedExtras, dabOwnStation and afServeOwn are no longer here: each is a row of the
  //     phone's table, a switch on its screen and applied by VibeServerBoot. What stays: the phone keeps it in another place.
  autoPpm: 'auto-PPM — on by default; its switch lives in the radio menu (hwinfo afc), not the server page',
};
{
  const PAGE = rd('android/app/src/main/cpp/vibe_setup_page.h');
  const pageIds = new Set([...PAGE.matchAll(/<(?:input|select|textarea)\b[^>]*\bid="([A-Za-z][\w-]*)"/g)].map((m) => m[1]));
  const tab = header.slice(header.indexOf('controlTable()'), header.indexOf('inline std::vector<std::string> splitIds'));
  const table = new Set();
  for (const m of tab.matchAll(/\{\s*((?:"[^"]*"\s*)+),\s*D_/g))
    for (const s of m[1].matchAll(/"([^"]*)"/g)) for (const id of s[1].split(/\s+/)) if (id) table.add(id);
  console.log(`the Setup page: ${pageIds.size} control ids; the phone's control table: ${table.size} ids; not on Android (with why): ${Object.keys(NOT_ON_ANDROID).length}`);
  ok(pageIds.size > 200 && table.size > 150, 'read the Setup page\'s controls and the phone\'s control table');
  const missing = [...pageIds].filter((id) => !table.has(id) && !(id in NOT_ON_ANDROID));
  ok(missing.length === 0, '★★★ every Setup-page control is on the phone\'s /setup page (vibe_android_setup.h controlTable) or listed as not on Android, with why'
     + (missing.length ? ` — NEITHER: ${missing.join(', ')}. Add a row to controlTable() (+ pageConfig/settingsPatch, the mirror, the screen) or list it in NOT_ON_ANDROID here with the reason.` : ''));
  for (const [id, why] of Object.entries(NOT_ON_ANDROID)) {
    ok(why.length > 20, `${id}: not on Android, and says why`);
    ok(pageIds.has(id), `${id}: still a control of the Setup page (else drop it from NOT_ON_ANDROID)`);
    ok(!table.has(id), `${id}: listed as not on Android but IS in the phone's control table — one or the other`);
  }
}

console.log(fail ? `   ${pass} passed, ${fail} FAILED` : `   all ${pass} passed`);
process.exit(fail ? 1 : 0);
