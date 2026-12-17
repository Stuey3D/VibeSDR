// ★★★ ASK BEFORE TUNING — the clients' half (src/services/dialChat.ts, read by the app AND the browser). Pure: no
// server, no network. The rule itself (ranks, the 15 s window, the 5-minute NO) is the server's and is pinned by
// vibeserver/test-tune-etiquette.cpp; end to end through a real vibeserver: scripts/test-ask-before-tuning.mjs.
//   1. the dial message is READ, never inferred — an old server's silence means "not locked";
//   2. the banner says what to do now, and never runs longer than today's widest banner;
//   3. both web and app gate their tuning sends on the same reader.
import fs from 'node:fs';
import { parseAsk, askLocked, askBannerText, ASK_NUDGE_TEXT, ASK_SHARED_SETTINGS, dialSummary, DIAL_PHRASES, bannerLine, askGateControls, ASK_SHEET_FREE, askHoldsFrame } from '../src/services/dialChat.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };

// ── 1. reading the dial message ──
{
  const old = parseAsk({ type: 'dial', mode: 'open', tuner: 0, listeners: 3 });
  ok(!askLocked(old) && old.askFirst === false, 'an OLD server (no ask fields): not locked — a new client dims nothing');
  ok(!askLocked(parseAsk({ type: 'dial', tuneLocked: true })), 'tuneLocked without askFirst is ignored (the lock is not in force)');
  const t0 = 1_000_000;
  const open = parseAsk({ type: 'dial', askFirst: true, tuneLocked: true, askState: 'open', askSecs: 12 }, t0);
  ok(askLocked(open) && open.askState === 'open' && open.askUntil === t0 + 12_000, 'asked: locked, waiting, and when the wait ends');
  const no = parseAsk({ type: 'dial', askFirst: true, tuneLocked: true, askState: 'no', askSecs: 300 }, t0);
  ok(no.askState === 'no' && no.askUntil === t0 + 300_000, 'told no: locked until the server\'s five minutes are up');
  const free = parseAsk({ type: 'dial', askFirst: true, tuneLocked: false }, t0);
  ok(!askLocked(free) && free.askFirst === true, 'let in (or the longest-connected): in force, not locked');
  ok(parseAsk({ type: 'dial', askFirst: true, tuneLocked: true, askState: '<b>x</b>' }).askState === '', 'an unknown askState is dropped, not shown');
}

// ── 2. the banner ──
{
  const widestToday = 'SHARED TUNER · ASK TO TUNE · 10/10 👤'.length;
  const base = { askFirst: true, tuneLocked: true } as const;
  const lines = [
    askBannerText({ ...base }, false),
    askBannerText({ ...base, askState: 'open', askUntil: 1 }, false),
    askBannerText({ ...base, askState: 'no', askUntil: Date.now() + 300_000 }, false),
  ];
  ok(lines[0] === 'SHARED TUNER · ASK IN CHAT TO TUNE', `locked: "${lines[0]}"`);
  ok(lines[1] === 'SHARED TUNER · AWAITING A REPLY', `asked: "${lines[1]}"`);
  ok(/^SHARED TUNER · YOURS TO TUNE \d\d:\d\d$/.test(lines[2] ?? ''), `told no: "${lines[2]}" — a clock time, so nothing has to tick`);
  ok(lines.every((l) => (l ?? '').length <= widestToday), `no ask banner is wider than today's widest (${widestToday})`);
  ok(askBannerText({ ...base }, true) === 'ASK IN CHAT TO TUNE', 'tight (SE in Display Zoom): the prefix goes, the words stay');
  ok(askBannerText({ askFirst: true, tuneLocked: false }, false) === null, 'not locked: the ordinary banner');
  ok(ASK_NUDGE_TEXT.length <= widestToday, `the nudge fits: "${ASK_NUDGE_TEXT}"`);
  const d = { mode: 'open', tuner: 0, mine: false, you: 2, listeners: 2, decoding: false };
  ok(dialSummary(d).includes('nobody is tuning — go ahead'), 'unlocked strip unchanged');
  ok(!dialSummary({ ...d, ...base }).includes('go ahead'), 'locked strip never says "go ahead"');
}

// ── 3. the vocabulary and the gates ──
{
  const p = DIAL_PHRASES.find((x) => x.id === 'listening_few_min');
  ok(!!p && /listening/i.test(p.text) && !/do you mind/i.test(p.text), `the gentle NO: "${p?.text}"`);
  ok((bannerLine(9, 'listening_few_min') ?? '').length <= 28, 'it fits the banner when it arrives');
  const app = fs.readFileSync(new URL('../src/services/VibeServerWsClient.ts', import.meta.url), 'utf8');
  const web = fs.readFileSync(new URL('../web/client/src/spectrum.ts', import.meta.url), 'utf8');
  for (const [name, src] of [['app', app], ['web', web]] as const) {
    ok(/this\.tuneLocked = askLocked\(ask\)/.test(src), `${name}: the lock comes from the dial message, through parseAsk`);
    // ★ The gate must come before the method's first send. A fixed 900-character window stopped fitting once the web's
    //   tune() grew VFO B's branch ahead of it (387ff7cd4) — a watch aim moves nothing shared, so it needs no ask.
    const gated = ['tune(', 'setMode(', 'setBandwidth('].every((m) => {
      const i = src.indexOf(`\n  ${m}`); if (i < 0) return false;
      const body = src.slice(i, src.indexOf('\n  }', i));
      const g = body.indexOf('askBlocked()');
      // every send except VFO B's own watch aim (sendWatchAim — B's channel, nothing shared) waits for the gate
      const sends = [...body.matchAll(/this\.(?!sendWatchAim)\w*[sS]end\w*\(|\.send\(/g)].map((x) => x.index!);
      return g >= 0 && sends.every((x) => x > g);
    });
    ok(gated, `${name}: tune / setMode / setBandwidth all ask the gate first`);
  }
}

// ── 4. "lock gain too" (Stuart, 2026-10-21): ONE list of the room's receiver settings, in three places ──
{
  const read = (f: string) => fs.readFileSync(new URL(`../${f}`, import.meta.url), 'utf8');
  const shim = read('android/app/src/main/cpp/local_sdr_shim.cpp');
  const s = shim.indexOf('kGated = {'), e = shim.indexOf('};', s);
  const server = [...shim.slice(s, e).matchAll(/"([A-Za-z_]+)"/g)].map((m) => m[1])
    // ★ 'adsb', 'ism', 'ndb', 'ais' and 'mode_resume' (V12) are dial moves like 'dab': the client gates them in adsb()/ism()/
    //   ndb()/ais()/modeResume() with askBlocked, not by this list (NDB/AIS e41b23dee+, mode_resume 8b63720b9).
    //   ★ 'avdata' and 'sondes' (V12 2026-11-16) likewise — the web's avdata()/sondes() askBlocked.
    //   ★ 'sat' (V12 2026-11-19, the Doppler lock) likewise — satLock() askBlocked; sat_list (the picker) is free.
    //   ★ 'vormap' (V12 2026-11-24, the VOR / ILS map) likewise — vormap() askBlocked in both clients.
    .filter((t) => !['tune', 'mode', 'bandwidth', 'dab', 'dab_service', 'adsb', 'ism', 'ndb', 'ais', 'mode_resume', 'iqtune', 'avdata', 'sondes', 'vormap', 'sat'].includes(t)).sort();
  const jr = read('spike/WristSDR/WristSDR/UberClient.swift');
  const js = jr.indexOf('askSharedSettings: Set<String> = ['), je = jr.indexOf(']', js + 40);
  const jrList = [...jr.slice(js, je).matchAll(/"([A-Za-z_]+)"/g)].map((m) => m[1]).sort();
  const app = [...ASK_SHARED_SETTINGS].sort();
  ok(server.length >= 20 && server.join() === app.join(), `the server and the app/web refuse the same ${app.length} settings`);
  ok(jrList.join() === app.join(), 'Jr refuses the same list');
  for (const t of ['gain', 'agc', 'rsp_control', 'ahf_control', 'airspy_control', 'hackrf_control', 'tunerbw', 'nr', 'notch', 'deemph', 'stereo'])
    if (!app.includes(t)) ok(false, `${t} is missing from the locked list`);
  for (const t of ['zoom', 'reset', 'squelch', 'fftRate', 'set_rate', 'rdsx', 'say', 'state', 'iqout'])
    ok(!app.includes(t) && !server.includes(t), `${t} stays free (a view, or this listener's own)`);
  const appWs = read('src/services/VibeServerWsClient.ts'), web = read('web/client/src/spectrum.ts');
  ok(/_sendCtl\(obj[^)]*\) \{\s*\/\/[^\n]*\n\s*if \(this\.tuneLocked && askHoldsFrame\(obj, this\.sharedExtrasNow\)\)/.test(appWs), 'app: the control sender drops a locked setting');
  ok(/_send\(obj[^)]*\) \{[\s\S]{0,400}if \(this\.tuneLocked && askHoldsFrame\(obj, this\.sharedExtrasNow\)\)/.test(web), 'web: the one sender drops a locked setting');
  // ★★★ 12-09 (Adaptive NR stuck on NR75 on a shared, ask-first RSP1A): a listener's OWN NR / notch / blanker is never held
  ok(!askHoldsFrame({ type: 'nr', on: true, strength: 0.9375, auto: true, at: 'client' }, true)
     && !askHoldsFrame({ type: 'nr', on: true, at: 'server' }, undefined) && !askHoldsFrame({ type: 'notch', on: true, at: 'client' }, false),
     'a current client\'s nr / notch (with `at`) passes the lock — it is this listener\'s own (sessionFx_)');
  ok(askHoldsFrame({ type: 'nr', on: true, strength: 0.5 }, true), 'an older client\'s nr without `at` (the room\'s one master NR) is still held');
  ok(!askHoldsFrame({ type: 'nbx', on: true }, true) && !askHoldsFrame({ type: 'nb', on: true }, true) && askHoldsFrame({ type: 'nbx', on: true }, false)
     && askHoldsFrame({ type: 'nbx', on: true }, undefined), 'the blanker passes only where the server runs it per listener (sharedExtras)');
  ok(askHoldsFrame({ type: 'gain', v: 30 }, true) && askHoldsFrame({ type: 'agc', on: true }, true) && askHoldsFrame({ type: 'deemph', us: 50 }, true) && !askHoldsFrame({ type: 'zoom' }, true), 'everything else as before');
  ok(/if \(askOwnFrame\(sock, type, msg\)\) return false;/.test(read('android/app/src/main/cpp/local_sdr_shim.cpp'))
     && /bool askOwnFrame\([\s\S]{0,320}if \(!sharedFxPerListener\(\)\) return false;\n\s*if \(\(type == "nr" \|\| type == "notch"\) && msg\.find\("\\"at\\""\) != std::string::npos\) return true;\n\s*if \(\(type == "nb" \|\| type == "nbx"\) && g_vsSharedExtras/.test(read('android/app/src/main/cpp/local_sdr_shim.cpp')),
     'the server\'s gate lets the same frames through (askOwnFrame — one rule, three readers)');
}

// ── 5. ★★★ HELD BACK, YOU CAN STILL LOOK (Stuart, 2026-11-27: "i have no way of getting to the gallery" … "we want to
//       prevent decoder/demodulator changing but still need access to the maps/gallery") — the app's mode sheet ──
{
  const read = (f: string) => fs.readFileSync(new URL(`../${f}`, import.meta.url), 'utf8');
  let locked = true, nudges = 0;
  const gate = () => { if (!locked) return false; nudges++; return true; };
  const ran: string[] = [];
  const ctl = askGateControls({
    decOn: false, label: 'x',
    onDecToggle: (m: string) => { ran.push('dec:' + m); }, onDab: () => { ran.push('dab'); }, onScan: () => { ran.push('scan'); },
    onRttySettings: () => { ran.push('rttyOpt'); },
    onGallery: () => { ran.push('gallery'); }, onDxLog: () => { ran.push('dxlog'); }, onAirSeaView: () => { ran.push('airsea'); },
    onDecWhy: () => { ran.push('why'); },
    band: { ok: true, on: false, hint: '', onPress: () => { ran.push('band'); } },
  }, gate)!;
  ctl.onDecToggle('rtty'); ctl.onDab(); ctl.onScan(); ctl.onRttySettings(); ctl.band.onPress();
  ok(ran.length === 0 && nudges === 5, `★ locked: a decoder toggle, its options, DAB, the scanner and BAND change nothing — each nudges (${nudges})`);
  ctl.onGallery(); ctl.onDxLog(); ctl.onAirSeaView(); ctl.onDecWhy();
  ok(ran.join() === 'gallery,dxlog,airsea,why' && nudges === 5, '★ locked: GALLERY, DX LOG, the AIR & SEA viewer and a reason key open, unasked');
  ok(ctl.decOn === false && ctl.label === 'x', 'the values ride through untouched');
  locked = false; ran.length = 0;
  ctl.onDecToggle('navtex'); ctl.band.onPress();
  ok(ran.join() === 'dec:navtex,band', 'let in: every handler runs as it always did');
  ok(askGateControls(null, gate) === null, 'no row, no wrapping');
  // ★ every free key is one the sheet is really given (a renamed prop would otherwise be gated without anyone noticing)
  const ms = read('src/components/ModeSelector.tsx'), sdr = read('src/screens/SDRScreen.tsx');
  for (const k of ASK_SHEET_FREE) ok(new RegExp(`\\b${k}\\??:`).test(ms), `${k} is a ModeSelector handler`);
  ok(/decoderControls=\{askLockCtl\(/.test(sdr) && /spotsControls=\{askLockCtl\(/.test(sdr), 'SDRScreen gates the sheet\'s decoder and spots rows');
  ok(/askLocked=\{askLocked\(dialState\) \|\| scanLockMine\}/.test(sdr) && /askLocked = false[^}]*\}: ModeSelectorProps/.test(ms), '…and tells the sheet to dim them');
  ok(/const onModeOpen *= *useCallback\(\(\) => setModeSelOpen\(true\)/.test(sdr), 'the mode key still OPENS the sheet while locked (it is the way to the views)');
  // ★ the web's twin
  const main = read('web/client/src/main.ts'), mob = read('web/client/src/mobile.ts'), html = read('web/client/index.html');
  const shield = /const ASK_SHIELD_SEL = ([^;]+);/.exec(main)?.[1] ?? '';
  ok(!!shield && !/#mMode\b/.test(shield), 'web: the mode pill is no longer shielded');
  ok(/const ASK_MENU_SEL = '#mModeMenu, #decodersPanel'/.test(main) && /\[data-askok\]/.test(main), 'web: the menu and the decoders panel are shielded but for data-askok');
  ok(/decRow\.dataset\.askok/.test(mob) && /id="viewsRow" data-askok/.test(html), 'web: MORE… and the VIEWS are marked free');
  ok(/vg\.id = 'mModeViews'/.test(mob), 'web: with one decoder left (or none) the menu carries the VIEWS');
}

console.log(`test_ask_before_tuning: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
