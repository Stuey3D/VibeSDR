// test_listener_dsp.ts — THE LISTENER'S DSP SURVIVES DISCONNECT → RECONNECT ON EVERY SERVER (src/services/listenerDsp.ts,
// Stuart 12-12: "right now they are resetting to OFF when I disconnect and reconnect to a server").
//
// A fake VibeServer session starts every connection at its defaults (NR off, the owner's Broadcast FM row) and reports
// them in hwinfo, as the shim does. The listener's memory (FmMemory + the NR choice rule) is driven through press →
// disconnect → reconnect → relaunch (a fresh memory from the saved blob) on: an own-VFO radio (locked range / single),
// a SHARED dial with the owner's extras on and off, this phone's own dongle; the network servers' set (Kiwi / UberSDR /
// OpenWebRX) round-trips through storage; then the wiring in SDRScreen / TunerScreen.
//
// Run: npx tsx scripts/test_listener_dsp.ts
import { readFileSync } from 'node:fs';
import { FmMemory, WspOffSwitch, fmAffectsOthers, noiseIsListeners, FM_KEYS, FM_BLOB, FM_WSP_BLOB, FM_PAINT_HOLD_MS, parseNetDsp, NET_DSP_DEFAULT,
         type FmKey, type FmReport, type DspOwnerCtx } from '../src/services/listenerDsp';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const src = (p: string) => readFileSync(`${__dirname}/../${p}`, 'utf8');
console.log('test_listener_dsp');
const scr0 = readFileSync(`${__dirname}/../src/screens/SDRScreen.tsx`, 'utf8');

/** A server session: starts at the owner's defaults, applies what the listener sends — only where it is the listener's
 *  (on a shared dial the room-wide keys are refused here only because a correct client never sends them; we COUNT them). */
class FakeSession {
  fm: FmReport = { wsp: false, ims: true, ceq: true, nb: true, autobw: true };
  nr = false; nrLevel = 0; sql = -200;
  roomWide: string[] = [];
  constructor(readonly ctx: DspOwnerCtx) {}
  sendFm(k: FmKey, v: boolean) { if (fmAffectsOthers(k, this.ctx)) this.roomWide.push(k); (this.fm as any)[k] = v; }
}

/** The screen's NR rule as SDRScreen now has it: the CHOICE (slider / restore) is saved and re-stated; reports only paint. */
class NrMemory {
  want: number | null = null; painted = 0; sent = false;
  press(l: number) { this.want = l; this.painted = l; }
  load(b: Record<string, unknown>) { if (typeof b.nrLevel === 'number') this.want = b.nrLevel; }
  newConnection() { this.sent = false; }
  onReport(s: FakeSession, ctx: DspOwnerCtx) {
    if (!this.sent) { this.sent = true; if (noiseIsListeners('nr', ctx) && this.want !== null) { s.nr = this.want > 0; s.nrLevel = this.want; } }
    this.painted = s.nr ? s.nrLevel : 0;
  }
  blob() { return { nrLevel: this.want ?? this.painted }; }
}

type Kind = { name: string; ctx: DspOwnerCtx; wfm: boolean };
const kinds: Kind[] = [
  { name: 'own VFO (locked range / single)', ctx: { sharedDial: false }, wfm: true },
  { name: 'shared dial, extras ON', ctx: { sharedDial: true, sharedExtras: true }, wfm: true },
  { name: 'shared dial, extras OFF', ctx: { sharedDial: true, sharedExtras: false }, wfm: true },
  { name: 'shared dial, older server (no sharedExtras)', ctx: { sharedDial: true }, wfm: true },
  { name: 'this phone\'s dongle, HF (not WFM)', ctx: { sharedDial: false }, wfm: false },
];

for (const k of kinds) {
  console.log(` ── ${k.name}`);
  let t = 1_000_000;
  const fm = new FmMemory(), nr = new NrMemory();
  let blob: Record<string, unknown> = {};
  const save = () => { blob = { ...fm.blob(), ...nr.blob() }; };
  const connect = () => {
    const s = new FakeSession(k.ctx);
    fm.newConnection(); nr.newConnection();
    const r = fm.onReport(s.fm, { ...k.ctx, wfm: k.wfm, ready: true }, (t += 10));
    for (const key of Object.keys(r.send) as FmKey[]) s.sendFm(key, r.send[key]!);
    nr.onReport(s, k.ctx);
    // the server's next hwinfo, after the hold — what the screen paints and what would have been saved before
    const later = fm.onReport(s.fm, { ...k.ctx, wfm: k.wfm, ready: true }, (t += FM_PAINT_HOLD_MS + 1));
    nr.onReport(s, k.ctx);
    save();
    return { s, show: later.show };
  };
  // first visit: the listener presses
  let c = connect();
  fm.press('ims', false, (t += 1)); c.s.sendFm('ims', false);
  fm.press('ceq', false, (t += 1)); c.s.sendFm('ceq', false);
  if (k.wfm) { fm.press('autobw', false, (t += 1)); c.s.sendFm('autobw', false); }
  nr.press(15); c.s.nr = true; c.s.nrLevel = 15;
  save();
  const chosen = { ...blob };
  // disconnect → reconnect (twice), then a relaunch (a fresh memory from storage)
  for (const round of ['reconnect', 'reconnect again']) {
    c = connect();
    ok(blob.nrLevel === 15, `${round}: NR level still 15 in storage`);
    ok(blob.fmIms === false && blob.fmCeq === false && (!k.wfm || blob.fmAutoBw === false), `${round}: FM choices unchanged in storage`);
    ok(c.s.nr && c.s.nrLevel === 15, `${round}: the server runs NR 15 (re-stated — NR is the listener's on every server)`);
    const imsMine = !fmAffectsOthers('ims', k.ctx);
    ok(imsMine ? c.s.fm.ims === false && c.s.fm.ceq === false : c.s.fm.ims === true && c.s.fm.ceq === true,
       imsMine ? `${round}: IMS off, channel EQ off — re-stated` : `${round}: shared pipeline — the room's row is left alone`);
    ok(c.s.roomWide.length === 0, `${round}: nothing that moves other listeners was sent`);
    ok(c.show.ims === c.s.fm.ims, `${round}: the button shows what the server runs`);
  }
  const fm2 = new FmMemory(), nr2 = new NrMemory();
  fm2.load(blob); nr2.load(blob);
  ok(JSON.stringify(fm2.blob()) === JSON.stringify(fm.blob()) && nr2.blob().nrLevel === 15, 'relaunch: the same choices come back from storage');
  ok(JSON.stringify(chosen) === JSON.stringify(blob), 'storage after two reconnects = storage after the presses');
}

// ── the classification (Stuart's test: does changing it affect other users?) ──
const own: DspOwnerCtx = { sharedDial: false }, shOn: DspOwnerCtx = { sharedDial: true, sharedExtras: true },
      shOff: DspOwnerCtx = { sharedDial: true, sharedExtras: false };
for (const o of ['nr', 'notch', 'hetNotch', 'mains', 'squelch'] as const)
  ok(noiseIsListeners(o, own) && noiseIsListeners(o, shOn) && noiseIsListeners(o, shOff) && noiseIsListeners(o, { sharedDial: true }),
     `${o}: the listener's on every server, shared dials included`);
ok(noiseIsListeners('nbx', own) && noiseIsListeners('nbx', shOn) && !noiseIsListeners('nbx', shOff), 'NB: the room\'s only on a shared dial with the extras off');
for (const key of FM_KEYS) ok(!fmAffectsOthers(key, own), `${key}: the listener's on their own pipeline`);
for (const key of ['ims', 'ceq', 'autobw'] as FmKey[]) ok(fmAffectsOthers(key, shOn), `${key}: the shared pipeline on a shared dial — the room's`);
ok(!fmAffectsOthers('nb', shOn) && fmAffectsOthers('nb', shOff), 'FM blanker: per session with the extras on, the room\'s with them off');

// ── never a report into storage; unchosen keys are the owner's ──
{
  const m = new FmMemory();
  m.onReport({ wsp: false, ims: false, ceq: false, nb: false, autobw: false }, { sharedDial: false, wfm: true, ready: true }, 1);
  ok(FM_KEYS.every((k) => m.blob()[FM_BLOB[k]] === undefined), 'reports never become choices (the owner\'s defaults stand for unchosen keys)');
  const n = new FmMemory();
  const r = n.onReport({ wsp: false, ims: true, ceq: true, nb: true }, { sharedDial: false, wfm: true, ready: false }, 1);
  ok(Object.keys(r.send).length === 0, 'before the blob is read nothing is stated…');
  n.load({ fmCeq: false });
  const r2 = n.onReport({ wsp: false, ims: true, ceq: true, nb: true }, { sharedDial: false, wfm: true, ready: true }, 2);
  ok(r2.send.ceq === false, '…and the next report states it (the restate was not spent early)');
  const r3 = n.onReport({ wsp: false, ims: true, ceq: true, nb: true }, { sharedDial: false, wfm: true, ready: true }, 3);
  ok(Object.keys(r3.send).length === 0 && r3.show.ceq === false, 'once a connection; a stale report inside the hold paints the choice');
  const m2 = new FmMemory(); m2.load({ fmAutoBw: false });
  ok(m2.onReport({ wsp: false, ims: true, ceq: true, nb: true, autobw: true }, { sharedDial: false, wfm: false, ready: true }, 1).send.autobw === undefined,
     'A-BW is WFM\'s — not stated on an HF connection');
}


// ── ★★★ 12-12 THE RETIRED FM "NR" (wsp: the server's high-blend + high-cut) — gone from the app as from the web (Stuart) ──
{
  ok(!(FM_KEYS as readonly string[]).includes('wsp') && !Object.values(FM_BLOB).includes('fmNr'), 'wsp is no longer a remembered FM choice');
  // a listener who had it ON, on their OWN pipeline: OFF once, then forgotten
  const own1 = new FmMemory(); own1.load({ fmNr: true, fmCeq: false });
  ok(own1.blob()[FM_WSP_BLOB] === true, 'own VFO: kept in storage until it has been switched off');
  const s1 = new FakeSession({ sharedDial: false }); s1.fm.wsp = true;
  const a1 = own1.onReport(s1.fm, { sharedDial: false, wfm: true, ready: true }, 1);
  ok(a1.wspOff === true && a1.send.ceq === false && !('wsp' in a1.send), 'own VFO: a saved ON is sent OFF once (beside the real choices), never re-sent ON');
  own1.newConnection();
  ok(own1.onReport(s1.fm, { sharedDial: false, wfm: true, ready: true }, 2).wspOff === false, 'own VFO: …only once — the next connection says nothing');
  ok(own1.blob()[FM_WSP_BLOB] === undefined, 'own VFO: retired — gone from storage');
  // older report (no wsp key): sent to be sure; a server already OFF: nothing sent, still retired
  const own2 = new FmMemory(); own2.load({ fmNr: true });
  ok(own2.onReport({ ims: true, ceq: true, nb: true }, { sharedDial: false, wfm: true, ready: true }, 1).wspOff === true, 'own VFO, report without wsp: OFF sent to be sure');
  const own3 = new FmMemory(); own3.load({ fmNr: true });
  ok(own3.onReport({ wsp: false, ims: true, ceq: true, nb: true }, { sharedDial: false, wfm: true, ready: true }, 1).wspOff === false
     && own3.blob()[FM_WSP_BLOB] === undefined, 'own VFO, server already off: nothing sent, retired');
  // a SHARED dial: never touched, whatever the extras; still owed for the listener's next own-pipeline connection
  for (const ctx of [{ sharedDial: true, sharedExtras: true }, { sharedDial: true, sharedExtras: false }, { sharedDial: true }] as DspOwnerCtx[]) {
    const sh = new FmMemory(); sh.load({ fmNr: true });
    const r = sh.onReport({ wsp: true, ims: true, ceq: true, nb: true }, { ...ctx, wfm: true, ready: true }, 1);
    ok(r.wspOff === false && !('wsp' in r.send) && sh.blob()[FM_WSP_BLOB] === true,
       `shared dial (extras ${ctx.sharedExtras}): wsp never touched — it is everybody's`);
  }
  // a saved OFF, or never saved: nothing to retire, nothing sent
  for (const b of [{ fmNr: false }, {}]) {
    const m = new FmMemory(); m.load(b);
    ok(m.onReport({ wsp: true, ims: true, ceq: true, nb: true }, { sharedDial: false, wfm: true, ready: true }, 1).wspOff === false,
       `saved ${JSON.stringify(b)}: the owner's default stands — nothing sent`);
  }
  // the screen: no NR key, no wsp press / restate, OFF only through the retire
  const sheet = src('src/components/AudioSheet.tsx');
  ok(!/l: 'NR',\s+on: fmNr/.test(sheet) && !/\bonFmNr\b/.test(sheet), 'AudioSheet: the BCAST FM row has no NR ON/OFF toggle');
  ok(/l: 'NR',\s+on: true,\s+cb: onFmWspOff \? \(\) => onFmWspOff\(\) : undefined/.test(sheet),
     'AudioSheet: NR appears only as a lit OFF-switch, and only when the screen passes one');
  ok(!/\bonFmNr\b|setFmNr|press\('wsp'|noise:fmnr|r\.send\.wsp|wsp=\{/.test(scr0), 'SDRScreen: no FM NR toggle, remembered press, restate or controller action');
  const weak = scr0.match(/setWeakProc\?\.\([^)]*\)/g) ?? [];
  ok(weak.length === 2 && weak.every((w) => w === 'setWeakProc?.(false)'), 'SDRScreen: wsp is only ever sent OFF (the retire + the off-switch) — never ON');
  ok(/if \(r\.wspOff\) c\?\.setWeakProc\?\.\(false\);/.test(scr0), 'SDRScreen: the one-time retire is wired');
  ok(/onFmWspOff=\{vibeFmDsp && !icom && fmReach && fmWspOn \? askWrap\(onFmWspOff\) : undefined\}/.test(scr0)
     && /onFmIms=\{vibeFmDsp && !icom && fmReach \? askWrap\(onFmIms\)/.test(scr0),
     'SDRScreen: the off-switch is drawn only while reported ON, behind the same ask gate as IMS / CEQ (shared dials)');
  ok(/setFmWspOn\(wspSwRef\.current\.visible\(st\.wsp, Date\.now\(\)\)\)/.test(scr0), 'SDRScreen: every report decides the off-switch');
  ok(/wsp: typeof msg\.wsp === 'boolean' \? msg\.wsp : undefined/.test(src('src/services/VibeServerWsClient.ts')),
     'VibeServerWsClient: an absent wsp is "not said" (no key), no longer read as ON');
  ok(!/p\.wsp/.test(src('src/components/AdvRdsPanel.tsx')), 'Advanced RDS: no "bypassed" from a key that no longer exists');
}

// ── ★★★ 12-12 THE FM 'NR' OFF-SWITCH on servers that still run it (Stuart: "if the server still reports the control then
//    the button should appear in the app to deactivate it") ──
{
  const HOLD = FM_PAINT_HOLD_MS;
  for (const ctx of [{ sharedDial: false }, { sharedDial: true, sharedExtras: true }, { sharedDial: true, sharedExtras: false }] as DspOwnerCtx[]) {
    const name = ctx.sharedDial ? `shared dial (extras ${ctx.sharedExtras})` : 'own VFO';
    const sw = new WspOffSwitch();
    const s = new FakeSession(ctx); s.fm.wsp = true;     // an older server / an owner default: ON for this listener
    let t = 10_000;
    ok(sw.visible(s.fm.wsp, t), `${name}: reported ON → the key is shown`);
    // press → OFF sent (on a shared dial through the ask gate, like IMS / CEQ — the session counts it as room-wide)
    sw.press(t); s.sendFm('wsp' as FmKey, false);
    ok(s.fm.wsp === false, `${name}: the press sends OFF`);
    ok(!sw.visible(true, t + 100), `${name}: a stale ON inside the hold does not bring it back`);
    ok(!sw.visible(s.fm.wsp, t + HOLD + 1), `${name}: reported OFF → hidden`);
    ok(ctx.sharedDial ? s.roomWide.includes('wsp') : s.roomWide.length === 0,
       ctx.sharedDial ? `${name}: it is the room's — the press is the ask-gated kind (askWrap), as IMS / CEQ` : `${name}: the listener's own pipeline`);
    ok(sw.visible(true, t + HOLD + 1), `${name}: still reported ON after the hold (refused) → shown again, honestly`);
  }
  const sw = new WspOffSwitch();
  ok(!sw.visible(false, 1) && !sw.visible(undefined, 1), 'reported OFF or not reported (a newer server / no FM row): hidden — never offered to turn ON');
}

// ── the network servers' set ──
{
  const d = parseNetDsp(JSON.stringify({ nr: 'nr', nb: true, notch: true, kiwiSql: -110, snrSql: 6 }));
  ok(d.nr === 'nr' && d.nb && d.notch && d.kiwiSql === -110 && d.snrSql === 6, 'Kiwi / UberSDR / OWRX: NR, NB, notch and both squelches round-trip');
  ok(JSON.stringify(parseNetDsp(null)) === JSON.stringify(NET_DSP_DEFAULT) && parseNetDsp('{').nr === 'off', 'nothing stored / bad data: the defaults');
}

// ── the wiring ──
const scr = src('src/screens/SDRScreen.tsx');
ok(!scr.includes("if (!isLocal || route.params.localHost) return;\n    if (!vibeFmDsp"), 'the FM row is no longer stated to this phone\'s dongle only');
ok(/fmLastRepRef\.current = \{[^}]*\};\s*fmRestateRef\.current\(\);/.test(scr), 'onFmDsp paints through the memory and restates once a connection');
ok(scr.includes('...fmMemRef.current.blob(), fmNbx: nbxWantRef.current ?? undefined,') && !scr.includes('fmNr: fmNr, fmIms: fmIms'),
   'the blob writes FM CHOICES, never the painted state');
ok(/fmMemRef\.current\.newConnection\(\)[\s\S]{0,200}sqlSentRef\.current = false/.test(scr), 'every connection re-states the FM row and the squelch');
ok(/press\('ims', on[\s\S]{0,300}press\('ceq', on/.test(scr) && scr.includes("press('nb', on") && scr.includes("press('autobw', on"), 'every FM press is a choice');
ok(scr.includes("noiseIsListeners(o, { sharedDial: sharedDialKnownRef.current"), 'NR ownership: Stuart\'s rule (not the shared-dial skip)');
ok(scr.includes('nrLevel: nrLevelWantRef.current ?? hwNrLevel'), 'NR level: the choice is saved, never the report');
ok(/if \(rc && vsSqlOn\(db\)\)[\s\S]{0,200}setSquelchVfo/.test(scr), 'the remembered squelch is sent to a remote VibeServer each connection');
ok(scr.includes('AsyncStorage.getItem(NET_DSP_KEY)') && scr.includes('AsyncStorage.setItem(NET_DSP_KEY'), 'network servers: NR / NB / notch / squelch remembered');
ok(/route\.params\.localHost \? \(hwLoadedPrefsRef\.current as \{ aspGainMode\?: unknown \}\)\.aspGainMode : aspGainMode/.test(scr),
   'a remote radio\'s Airspy mode (hardware, everyone\'s) is not saved as this device\'s');
const tun = src('src/screens/TunerScreen.tsx');
ok(/useEffect\(\(\) => \{\s*if \(!vt \|\| !connected \|\| !tefDspLoaded\.current\) return;[\s\S]{0,200}setNrEnabled/.test(tun)
   && /const onTefNr = useCallback[\s\S]{0,120}saveTefDsp/.test(tun), 'TEF / FM-DX: saved on a press only, re-applied on every connection (unchanged — already right)');

console.log(`test_listener_dsp: ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
