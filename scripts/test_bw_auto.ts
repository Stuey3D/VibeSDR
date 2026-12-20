/**
 * test_bw_auto.ts — src/services/bwAuto.ts, the rules the app's ModeSelector and the web client's bandwidth row both read
 * for the V12 AUTO key (docs/v12/AM-SYNC.md §11), and the wiring that keeps the row unchanged where AUTO is not offered.
 *   Run: node --no-warnings --max-old-space-size=512 scripts/test_bw_auto.ts
 * ★ SILENT: no audio, no network.
 */
import { readFileSync } from 'node:fs';
import { AUTO_BW_HELP, autoBwOffered, bwAutoFor, autoBwPassMode, autoBwRestate, autoBwSender, ceilingMoved, dragKeepsAuto, parseAutoBwModes, parseBwAuto, shownEdges } from '../src/services/bwAuto.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { (c ? pass++ : fail++); console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); };

console.log('── offered only where the server lists the mode ──');
ok(parseAutoBwModes(undefined).length === 0 && parseAutoBwModes('usb').length === 0, 'no list / not a list (an older server) → none');
ok(JSON.stringify(parseAutoBwModes(['USB', 'cwu', 7, '<x>', 'wfm'])) === JSON.stringify(['usb', 'cwu', 'wfm']), 'cleaned and lower-cased');
ok(!autoBwOffered([], 'usb') && !autoBwOffered(null, 'usb'), 'an older server: no AUTO key — the row is SYNC alone');
ok(autoBwOffered(['usb', 'lsb'], 'USB') && !autoBwOffered(['usb', 'lsb'], 'nfm'), 'the current mode, and only it');

console.log('── the bwauto message ──');
ok(parseBwAuto({ type: 'amsync', on: true }) === null && parseBwAuto({ type: 'bwauto' }) === null, 'not one → null');
const cut = parseBwAuto({ type: 'bwauto', on: true, cut: true, lo: 125, hi: 2675 });
ok(!!cut && cut.cut && cut.lo === 125 && cut.hi === 2675, 'a cut, with its edges');
const nul = parseBwAuto({ type: 'bwauto', on: true, cut: true, lo: null, hi: 4500 });
ok(!!nul && nul.lo === null && nul.hi === 4500, 'null = that edge is the listener\'s own (ECSS-U cuts only its top)');
const wide = parseBwAuto({ type: 'bwauto', on: true, cut: false, lo: 1, hi: 2 });
ok(!!wide && wide.lo === null && wide.hi === null, 'not cutting → no edges, whatever was sent');
ok(parseBwAuto({ type: 'bwauto', on: true, cut: true, lo: 1e9, hi: 'x' })?.lo === null, 'nonsense edges dropped');

console.log('── what the sliders show ──');
const own = { low: 50, high: 2700 };
ok(JSON.stringify(shownEdges(own, true, cut)) === JSON.stringify({ low: 125, high: 2675 }), 'AUTO on and cutting → AUTO\'s edges');
ok(JSON.stringify(shownEdges(own, false, cut)) === JSON.stringify({ low: 125, high: 2675 }), 'the SERVER says on and cutting → its edges, whatever this page\'s key shows (b101 12-03)');
ok(JSON.stringify(shownEdges(own, true, { on: false, cut: false, lo: null, hi: null })) === JSON.stringify(own), 'the server says AUTO off → the listener\'s own, even with the key lit here');
ok(JSON.stringify(shownEdges(own, true, wide)) === JSON.stringify(own), 'AUTO on, not cutting → the listener\'s own');
ok(bwAutoFor(['usb', 'lsb'], 'lsb', cut) === cut && bwAutoFor(['usb', 'lsb'], 'freedv', cut) === null && bwAutoFor([], 'lsb', cut) === null, 'B105: AUTO\'s edges are drawn only in a mode the server offers it for (never FreeDV)');
ok(JSON.stringify(shownEdges(own, true, nul)) === JSON.stringify({ low: 50, high: 4500 }), 'a null edge keeps the listener\'s');
ok(JSON.stringify(shownEdges(own, true, { on: true, cut: true, lo: 3000, hi: 2000 })) === JSON.stringify(own), 'an impossible pair is ignored');

console.log('── one message per burst (b101 12-03: "on / off / on" in one second in the server log) ──');
{
  const sent: boolean[] = []; let pending: (() => void) | null = null;
  const s = autoBwSender((on) => sent.push(on), 250, (fn) => { pending = fn; });
  s.set(true); s.set(false); s.set(true);
  (pending as unknown as () => void)(); pending = null;
  ok(JSON.stringify(sent) === '[true]', 'on, off, on within the window → ONE message, the last value');
  s.set(true); if (pending) (pending as unknown as () => void)();
  ok(sent.length === 1, '…and the same value again sends nothing');
  s.set(false); s.set(true); if (pending) (pending as unknown as () => void)();
  ok(sent.length === 1, 'off then back on before it went → nothing (the server already has on)');
  s.reset(); s.set(true); if (pending) (pending as unknown as () => void)();
  ok(sent.length === 2 && sent[1] === true, 'a new receiver: stated again');
  // ★★ b101 app parity: the server's report is what the next press is judged against
  s.heard(false); s.set(true); if (pending) (pending as unknown as () => void)();
  ok(sent.length === 3 && sent[2] === true, 'the server turned it off by itself (heard) → a press of on is sent again');
  s.heard(true); s.set(true); if (pending) (pending as unknown as () => void)();
  ok(sent.length === 3, 'the server already applying on → a press of on sends nothing');
  const appTs = readFileSync('src/screens/SDRScreen.tsx', 'utf8');
  ok(!/(fmClient\(\)|\bc)\?\.setAutoBw\?\.\(/.test(appTs), 'app: every AUTO message goes through the one sender (autoBwOut)');
  ok(/autoBwOut\.heard\(st\.autobw\)/.test(appTs) && /autoBwOut\.reset\(\)/.test(appTs), 'app: the report feeds the sender; a new socket / mode resets it');
  const mainTs = readFileSync('web/client/src/main.ts', 'utf8');
  ok(/autoBwOut\.heard\(s\.autobw\)/.test(mainTs), "web: the server's report feeds the sender (a server-side off cannot swallow the next on)");
  ok(!/spec!?\.setAutoBw\(/.test(mainTs.replace('autoBwSender((on) => spec?.setAutoBw(on))', '')), 'web: every AUTO message goes through the one sender');
}

console.log('── wiring ──');
const ms = readFileSync('src/components/ModeSelector.tsx', 'utf8');
ok(/\{autoBw \? \(/.test(ms) && /\) : \(\s*\n\s*<NavRow><NavItem onPress=\{\(\) => setBwSync/.test(ms), 'app: without autoBw the middle column is the old SYNC key alone');
ok((ms.match(/dragBw\(/g) || []).length >= 4 && /autoBw\.onToggle\(false\)/.test(ms), 'app: every slider drag goes through the manual override');
ok(/label="AUTO"/.test(ms) && />AUTO<\/Text>/.test(ms), 'app: AUTO in both faceplate styles (PopupKey and the default key)');
const scr = readFileSync('src/screens/SDRScreen.tsx', 'utf8');
ok(/autoBw=\{autoBwOffered\(icom \? \[\] : autoBwModes, status\.mode\)/.test(scr), 'app: offered from the server\'s list, never on an Icom');
const html = readFileSync('web/client/index.html', 'utf8'), main = readFileSync('web/client/src/main.ts', 'utf8');
ok(/<button class="btn" id="bwAuto" hidden/.test(html) && !/id="amAutoBwRow"/.test(html), 'web: the AUTO key starts hidden; the AM AUTO BW row is gone (moved)');
ok(/setHidden\(\$\('bwAuto'\), !autoBwOffered\(autoBwModesSrv, spec\.mode\)\)/.test(main), 'web: shown from the server\'s list');
ok((main.match(/dragEdge\('(low|high)'\);/g) || []).length === 2 && /function dragEdge[^]*?autoOffForDrag\(\);/.test(main), 'web: both sliders go through dragEdge — a manual override unless it is SSB\'s voice top');
const shim = readFileSync('android/app/src/main/cpp/local_sdr_shim.cpp', 'utf8');
ok(/"autoBwModes\\":/.test(shim) && /\{\\"type\\":\\"bwauto\\"/.test(shim), 'server: lists the modes and reports what AUTO did');
ok(!/"nfm"/.test(shim.slice(shim.indexOf('const char* fam[]'), shim.indexOf('const char* fam[]') + 200)), 'server: NFM is not listed (no automatic width helped it)');

console.log('── b101 the listener\'s AUTO, remembered between sessions (Stuart 12-02) ──');
const MODES = ['wfm', 'am', 'sam', 'sau', 'sal', 'ecssu', 'ecssl', 'amst', 'dsb', 'usb', 'lsb', 'cwu', 'cwl'];
ok(autoBwPassMode(MODES, 'am') && autoBwPassMode(MODES, 'USB') && autoBwPassMode(MODES, 'cwl') && autoBwPassMode(MODES, 'ecssu'),
   'the AM family, SSB and CW: remembered');
ok(!autoBwPassMode(MODES, 'wfm') && !autoBwPassMode(MODES, 'nfm'), 'WFM (the Broadcast FM row, the server\'s) and NFM (no AUTO): not');
ok(!autoBwPassMode([], 'usb') && !autoBwPassMode(null, 'am'), 'a server that offers no AUTO (older, Icom, OWRX/Kiwi/UberSDR): nothing');
const R = (want: unknown, server: boolean | undefined, mode = 'usb', joiner = false, modes: string[] | null = MODES) =>
  autoBwRestate({ modes, mode, want, server, joiner });
ok(R(undefined, false) === null && R('1', false) === null, 'never pressed (or junk stored): the server\'s default stands, nothing sent');
ok(R(true, false) === true && R(false, true) === false, 'remembered ≠ what the server says → stated');
ok(R(true, true) === null && R(false, false) === null, 'remembered = what the server says → nothing sent');
ok(R(true, undefined) === true, 'no report for this mode yet (a mode change on one shared pipeline) → stated');
ok(R(true, false, 'usb', true) === null, 'a JOINER on a shared dial with others: adopts the room\'s, sends nothing');
ok(R(true, false, 'wfm') === null && R(true, false, 'usb', false, []) === null, 'in WFM, or on a server with no AUTO: nothing');
/* ★ The sessions themselves: a browser's storage and a server that starts every new listener at its default (off — a
 *  fresh ClientDsp), driven through press → reload → connect, for each family and both ways. */
type Srv = { on: boolean };
const connect = (store: Map<string, unknown>, mode: string): Srv => {
  const srv: Srv = { on: false };                       // a new session: the server's default
  const w = autoBwRestate({ modes: MODES, mode, want: store.get('autoBwPass'), server: srv.on, joiner: false });
  if (w !== null) srv.on = w;
  return srv;
};
const press = (store: Map<string, unknown>, srv: Srv, mode: string, on: boolean) => {
  srv.on = on;
  if (autoBwPassMode(MODES, mode)) store.set('autoBwPass', on);
};
for (const [fam, mode] of [['AM family', 'am'], ['SSB', 'usb'], ['CW', 'cwu']] as const) {
  const store = new Map<string, unknown>();
  let srv = connect(store, mode);
  press(store, srv, mode, true);
  srv = connect(store, mode);                           // reload
  const onKept = srv.on === true;
  press(store, srv, mode, false);
  srv = connect(store, mode);                           // reconnect
  ok(onKept && srv.on === false, `${fam}: AUTO on → reload → on; off → reconnect → off`);
}
{ // a drag is "off for this session": the remembered choice is untouched
  const store = new Map<string, unknown>(); let srv = connect(store, 'usb');
  press(store, srv, 'usb', true); srv.on = false;         // the drag (autoOffForDrag / onDragOff) saves nothing
  srv = connect(store, 'usb');
  ok(srv.on === true, 'a slider drag turns AUTO off for this session only — the next session has the listener\'s ON back');
}
{ // a press in WFM is FM's A-BW: the passband choice is not touched
  const store = new Map<string, unknown>(); const srv = connect(store, 'wfm');
  press(store, srv, 'wfm', true);
  ok(!store.has('autoBwPass'), 'a press of A-BW in WFM is not remembered as the passband choice');
}
console.log('── b101 wiring ──');
ok(/function rememberAutoBw\(on: boolean\) \{\s*\n\s*if \(!spec \|\| !autoBwPassMode\(autoBwModesSrv, spec\.mode\)\) return;\s*\n\s*savePref\(AUTO_BW_PASS_KEY, on\);/.test(main),
   'web: the choice is saved only in a passband mode');
ok((main.match(/rememberAutoBw\(on\);/g) || []).length === 2, 'web: by BOTH presses (the AUTO key and AUTO BW)');
ok(!/autoOffForDrag\(\) \{[^}]*rememberAutoBw/.test(main) && !/savePref\(AUTO_BW_PASS_KEY/.test(main.slice(main.indexOf('function setToggleTo'), main.indexOf('function setToggleTo') + 600)),
   'web: never by a drag, never by a server report (setToggleTo)');
ok(/restateAutoBw\(typeof s\.autobw === 'boolean' \? s\.autobw : undefined\)/.test(main) && /restateAutoBw\(srvAutoBwMode === String\(spec\.mode\) \? srvAutoBw : undefined\)/.test(main),
   'web: stated on the server\'s report and on a mode change (the report counts only if made in this mode)');
ok(/autoBwRestated = false;\s+\/\/ ★★ b101 a new receiver/.test(main), 'web: once per receiver connection');
ok(/AsyncStorage\.setItem\(AUTO_BW_PASS_KEY/.test(scr) && /onToggle: askWrap\(onAutoBwPress\), onDragOff: askWrap\(\(\) => onFmAutoBw\(false\)\)/.test(scr),
   'app: a press is remembered (AsyncStorage); the drag\'s off is not');
ok(/autoBwPassSentRef\.current = false; autoBwReportRef\.current = null;/.test(scr) && /tryRestateAutoBw\(\);   \/\/ ★★ b101/.test(scr),
   'app: stated again on every connect, from the server\'s report');
ok(/if \(autoBw\.onDragOff\) autoBw\.onDragOff\(\); else autoBw\.onToggle\(false\);/.test(ms), 'app: ModeSelector\'s drag uses onDragOff');
ok(/impl->rx\.setAmAutoBandwidth\(g_autoBwPassOn\.load/.test(shim), 'server: a fresh Impl gets the passband AUTO back (it reported on, ran off)');

ok(JSON.stringify(shownEdges({ low: 50, high: 2700 }, true, { on: true, cut: true, lo: null, hi: 4275 })) === JSON.stringify({ low: 50, high: 4275 }),
   'b101 opened in a broadcast band: the server reports a top ABOVE the listener\'s — the sliders and edge labels show it as reported');
ok(/filterLow > ownLow \|\| filterHigh < ownHigh/.test(ms), 'app: "narrowed" only when narrower than the listener\'s own (opened is wider)');
console.log('── b101 SSB: dragging the voice\'s top keeps AUTO on as its ceiling (Stuart 12-04) ──');
ok(dragKeepsAuto('usb', 'high', false) && dragKeepsAuto('USB', 'high', false), 'USB, the high edge (the voice\'s top): AUTO stays on');
ok(dragKeepsAuto('lsb', 'low', false), 'LSB, the low edge (its top — the edges are negative): AUTO stays on');
ok(!dragKeepsAuto('usb', 'low', false) && !dragKeepsAuto('lsb', 'high', false), 'the inner edge (by the carrier): still a manual override');
ok(!dragKeepsAuto('usb', 'high', true), 'SYNC on (a linked drag moves both edges): a manual override');
ok(['cwu', 'cwl', 'am', 'sam', 'sau', 'ecssu', 'ecssl', 'dsb', 'wfm', 'nfm'].every((m) => !dragKeepsAuto(m, 'high', false) && !dragKeepsAuto(m, 'low', false)),
   'CW, the AM family (ECSS too), DSB, WFM, NFM: every drag is still a manual override');
const was = { on: true, cut: true, lo: 125, hi: 2275 };
const now = ceilingMoved(was);
ok(!!now && now.on && !now.cut && now.lo === null && now.hi === null, 'the old cut is dropped from the drawing at once (the server restarts under the new top)');
ok(JSON.stringify(shownEdges({ low: 50, high: 4500 }, true, now)) === JSON.stringify({ low: 50, high: 4500 }), '…so the slider shows the dragged top, not the old cut');
ok(ceilingMoved(null) === null && JSON.stringify(ceilingMoved({ on: false, cut: false, lo: null, hi: null })) === JSON.stringify({ on: false, cut: false, lo: null, hi: null }),
   'no report / AUTO off: nothing invented');
{ // the session: AUTO pressed on (remembered), the voice\'s top dragged → the server still on, the choice still on
  const store = new Map<string, unknown>(); const srv = connect(store, 'usb');
  press(store, srv, 'usb', true);
  if (!dragKeepsAuto('usb', 'high', false)) srv.on = false;
  ok(srv.on && store.get('autoBwPass') === true, 'the drag of the top: AUTO on at the server, the remembered choice untouched');
}
const dragFn = main.slice(main.indexOf('function dragEdge'), main.indexOf('function fmtHz'));
ok(/dragKeepsAuto\(spec\.mode, edge, bwSync\)/.test(dragFn) && /bwAutoState = ceilingMoved\(bwAutoState\); return;/.test(dragFn),
   'web: the top\'s drag keeps AUTO and redraws without the old cut');
ok(!/autoBwOut|recentPress|setToggleTo|rememberAutoBw|savePref/.test(dragFn.slice(0, dragFn.indexOf('autoOffForDrag();'))),
   'web: …sending no AUTO message, touching neither the key, its 4-s press guard nor the remembered choice');
ok(/if \(autoBw\?\.on && dragKeepsAuto\(current, edge, bwSync\)\) \{ autoBw\.onCeiling\?\.\(\); onFilterBoth\?\.\(low, high\); return; \}/.test(ms)
   && (ms.match(/dragBw\([^)]*, '(low|high)'\)/g) || []).length === 4, 'app: ModeSelector\'s drag — the same rule, every slider naming its edge');
ok(/onCeiling: \(\) => \{ if \(!scanLockRef\.current && !askLocked\(dialStateRef\.current\)\) setBwAutoState\(ceilingMoved\); \}/.test(scr),
   'app: the screen drops the old cut (not while the dial is held back — the width is then not sent)');

ok(html.includes(`id="bwAuto" hidden title="${AUTO_BW_HELP.replace(/'/g, '&#39;')}"`) && (ms.match(/accessibilityHint=\{AUTO_BW_HELP\}/g) || []).length === 2,
   'the AUTO key\'s help: the web title and both app keys\' hint are the one text (AUTO_BW_HELP)');

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
