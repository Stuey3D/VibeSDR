/**
 * test_nr_one_place.ts — ★★★ 12-12 THE APP's NR = THE WEB's, ON EVERY PATH, AND IN EXACTLY ONE PLACE (Stuart: "the app's NR
 * match the web on ALL paths" — SDR FM, FM-DX, a VibeServer TEF).
 *
 *  1. The phone's frame plan (clientNrMode.ts appFramePlan — what VibePowerModule.swift / VibeClientNr.kt run) = the web's
 *     clientNrPlan (web/client/src/clientNr.ts) on every flag byte × 1/2 channels × WFM or not × NR / Adaptive on or off:
 *     the same frames get NR, FM's two ears get G, AM stereo gets LINKED, mono gets VoiceNR.
 *  2. G's figure: an SDR's frame (no kClientFx) = clamp(3.1 + 1.6·sig.snr, 0, 60), a TEF's = as is — the web's gSnr.
 *  3. SDR WFM on each kind of server — a locked range (own VFO), a one-listener radio, a shared dial, an older server —
 *     stereo and mono: the server's NR (modelled from local_sdr_shim.cpp, its lines checked below) and the phone's (route
 *     from nrRoute + the frame plan) never both run, and the phone does exactly what the web page does.
 *  4. The native readers carry the rule (source checks).
 */
import { readFileSync } from 'node:fs';
import { appFramePlan, gSnrOf, nrRoute, nrMessage, NR_SIDE_FLAG, NR_FLAG_STEREO_OK, NR_FLAG_AUTO_ASIDE, NR_FLAG_CLIENT_FX } from '../src/services/clientNrMode.ts';
import { clientNrPlan } from '../web/client/src/clientNr.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string, extra = '') => { if (c) pass++; else { fail++; console.log(`  FAIL ${what} ${extra}`); } };
const F = NR_SIDE_FLAG;

console.log('── 1. the phone\'s frame plan = the web\'s ──');
{
  let n = 0, bad = '';
  for (let flags = 0; flags < 256; flags++) for (const ch of [1, 2]) for (const wfm of [false, true]) for (const nr of [false, true]) for (const auto of [false, true]) {
    const side = { gainDb: 0, carrierDb: NaN, snrDb: 10, flags, ver: 2, hissDb: 0, hissHz: 0 };
    const web = clientNrPlan(side, { nr, strength: 0.9375, auto, notch: true, mains: true, mainsHz: 50, wfm }, ch);
    const app = appFramePlan(flags, ch, { nr, auto, notch: true, mains: true, wfm });
    const mono = (flags & F.mono) !== 0;
    // the web runs: mono → vnr_process; two ears without kServerNotch → vnr_side (G); with it → vnr_process_linked
    const webEngine = !(web.nr && (mono || web.stereo)) ? null : mono ? 'mono' : (flags & F.serverNotch) === 0 ? 'g' : 'linked';
    if (webEngine !== app.engine || web.notch !== app.notch || web.mains !== app.mains) { bad ||= `flags ${flags} ch ${ch} wfm ${wfm} nr ${nr} auto ${auto}: web ${webEngine} app ${app.engine}`; }
    n++;
  }
  ok(!bad, `the same engine on the same frames over ${n} cases`, bad);
  // the cases this is about, by name
  const sdrStereo = appFramePlan(0, 2, { nr: true, auto: true, notch: false, mains: false, wfm: true });
  ok(sdrStereo.engine === 'g', 'an SDR\'s WFM stereo frame (flags 0) with wfm → G');
  ok(appFramePlan(0, 2, { nr: true, auto: true, notch: false, mains: false, wfm: false }).engine === null, '…not without wfm (DAB, or not WFM): as the web');
  ok(appFramePlan(F.broadcast | NR_FLAG_STEREO_OK | NR_FLAG_CLIENT_FX, 2, { nr: true, auto: true, notch: false, mains: false, wfm: false }).engine === 'g', 'a TEF\'s two ears → G (kStereoOk, no wfm needed)');
  ok(appFramePlan(NR_FLAG_STEREO_OK | F.serverNotch, 2, { nr: true, auto: true, notch: false, mains: false, wfm: true }).engine === 'linked', 'AM stereo / Binaural AM (kServerNotch) → LINKED, wfm or not');
  ok(appFramePlan(F.serverNr, 2, { nr: true, auto: true, notch: false, mains: false, wfm: true }).engine === null, 'a frame the server NR\'d → nothing here');
  ok(appFramePlan(NR_FLAG_STEREO_OK | NR_FLAG_AUTO_ASIDE | NR_FLAG_CLIENT_FX, 2, { nr: true, auto: true, notch: false, mains: false, wfm: false }).engine === null, 'Adaptive aside → nothing');
}

console.log('── 2. G\'s figure ──');
{
  ok(gSnrOf(0, 10) === 19.1 && gSnrOf(0, 40) === 60 && gSnrOf(0, -5) === 0, 'an SDR: clamp(3.1 + 1.6·snr, 0, 60)');
  ok(gSnrOf(NR_FLAG_CLIENT_FX | NR_FLAG_STEREO_OK, 24) === 24, 'a TEF: the figure as is');
  ok(Number.isNaN(gSnrOf(0, NaN)), 'unknown stays unknown (G then uses the whole slider, as the web)');
  // the web's own line (clientNr.ts ClientNrEngine.apply), held against this
  const web = readFileSync(new URL('../web/client/src/clientNr.ts', import.meta.url), 'utf8');
  ok(web.includes('gSnr = (side.flags & NR_FLAG_CLIENT_FX) !== 0 ? side.snrDb : Math.min(60, Math.max(0, 3.1 + 1.6 * side.snrDb))'), 'the web\'s gSnr is still this rule');
}

console.log('── 3. SDR WFM: NR in exactly one place, as on the web ──');
{
  /* THE SERVER, per frame — local_sdr_shim.cpp (checked below):
   *  own VFO (locked range) + one-listener radio: `at` ignored; NR runs on ch == 1 (and AM stereo); WFM stereo carries the
   *    values (flags 0) to an nrside socket and gets no server NR; mono frames carry no values.
   *  shared dial (sharedFxPerListener): every frame carries values; mono — the listener's NR unless at:'client'; WFM stereo
   *    goes out raw (no NR); a message without `at` is the older apps' master (never for a client that asked nrside).
   *  older server (pre-12-09 locked range / pre-b101): no values at all; NR on mono as the message says. */
  type Kind = 'locked' | 'single' | 'shared' | 'old';
  type Frame = 'wfm-stereo' | 'wfm-mono' | 'usb';
  const server = (k: Kind, f: Frame) => {
    const ch = f === 'wfm-stereo' ? 2 : 1;
    const values = k === 'shared' || ((k === 'locked' || k === 'single') && f === 'wfm-stereo');
    const flags = values ? (ch === 1 ? F.mono : 0) : -1;
    const runsNr = (at: string | undefined, nrOn: boolean) => nrOn && ch === 1 && (k === 'shared' ? at !== 'client' : true);
    return { ch, values, flags, runsNr };
  };
  const offer = (k: Kind) => (k === 'shared' ? 1 : 0);
  let cases = 0;
  for (const k of ['locked', 'single', 'shared', 'old'] as Kind[]) for (const f of ['wfm-stereo', 'wfm-mono', 'usb'] as Frame[]) {
    const s = server(k, f);
    const wfm = f !== 'usb';
    // the APP: route from the values' freshness (+ the offer), the message it sends, the pump's plan
    const route = nrRoute('vibeserver', offer(k), s.values);
    const msg = nrMessage(route, true, 0.9375, true, true)!;
    const appRuns = s.values && appFramePlan(s.flags, s.ch, { nr: true, auto: false, notch: false, mains: false, wfm }).engine !== null;
    const srvForApp = s.runsNr(msg.at as string | undefined, true);
    // the WEB: at = 'client' while values arrive (ClientNrMode), its Worker's plan
    const webAt = s.values ? 'client' : 'server';
    const webRuns = s.values && (() => {
      const side = { gainDb: 0, carrierDb: NaN, snrDb: 10, flags: s.flags, ver: 2, hissDb: 0, hissHz: 0 };
      const p = clientNrPlan(side, { nr: true, strength: 0.9375, auto: false, notch: false, wfm }, s.ch);
      return p.nr && (p.stereo || (s.flags & F.mono) !== 0);
    })();
    const srvForWeb = s.runsNr(webAt, true);
    const label = `${k} ${f}`;
    ok(!(appRuns && srvForApp), `${label}: never both (app)`);
    ok(appRuns === webRuns && srvForApp === srvForWeb, `${label}: the app = the web`, `app ${appRuns}/${srvForApp} web ${webRuns}/${srvForWeb}`);
    // exactly one, wherever the web has one (an OLDER server never NRs WFM stereo — the web has none there either)
    if (webRuns || srvForWeb) ok((appRuns ? 1 : 0) + (srvForApp ? 1 : 0) === 1, `${label}: exactly one`);
    cases++;
  }
  ok(cases === 12, '12 server × frame cases');
  // the headline: an SDR's WFM stereo on a locked range and a shared dial → G on the phone, the server none
  for (const k of ['locked', 'shared'] as Kind[]) {
    const s = server(k, 'wfm-stereo');
    const p = appFramePlan(s.flags, 2, { nr: true, auto: true, notch: false, mains: false, wfm: true });
    ok(nrRoute('vibeserver', offer(k), true) === 'client' && p.engine === 'g' && !s.runsNr('client', true), `${k} WFM stereo: G on the phone, none on the server`);
  }
  // the shim's lines the model reads
  const shim = readFileSync(new URL('../android/app/src/main/cpp/local_sdr_shim.cpp', import.meta.url), 'utf8');
  ok(shim.includes('const bool gOn = nrSideOk && ch == 2 && !c->forceMono && c->wfmNow.load(std::memory_order_relaxed) && c->rx && !c->rx->amSyncActive();'),
     'shim, own VFO: WFM stereo carries the values (G on a locked range)');
  ok(shim.includes('} else if (ch == 1 && (lmsNotch || c->nrOn.load())) {') && shim.includes('if (amStereo && c->nrOn.load()) {'),
     'shim, own VFO: NR on mono (and AM stereo) only — `at` not read');
  ok(shim.includes('if (ch != 1 && !stereoAm) {') && shim.includes('tag.side.flags = (uint8_t)((amFam && vibebands::inAmBroadcastBand(audioFreq.load()) ? kBroadcast : 0) | (ch == 1 ? kMono : (amFam ? kStereoOk : 0)));'),
     'shim, shared dial: WFM stereo raw, flags 0 (never kStereoOk)');
  ok(shim.includes('if (f && f->nrSet) { w.nr = f->nrOn && !f->nrAtClient;'), 'shim, shared dial: at:\'client\' = no server NR on mono');
}

console.log('── 4. the native readers ──');
{
  const sw = readFileSync(new URL('../ios/VibeSDR/VibePowerModule.swift', import.meta.url), 'utf8');
  const m = readFileSync(new URL('../ios/VibeSDR/VibePowerModule.m', import.meta.url), 'utf8');
  const kt = readFileSync(new URL('../android/app/src/main/java/com/vibesdr/app/VibeClientNr.kt', import.meta.url), 'utf8');
  const km = readFileSync(new URL('../android/app/src/main/java/com/vibesdr/app/VibeStreamModule.kt', import.meta.url), 'utf8');
  const ws = readFileSync(new URL('../src/services/VibeServerWsClient.ts', import.meta.url), 'utf8');
  const scr = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
  ok(/let two = !mono && ch == 2 && \(side\.flags & ClientNrSide\.stereoOk != 0\s*\|\| \(cnrWfm && side\.flags & \(ClientNrSide\.serverNr \| ClientNrSide\.serverNotch\) == 0\)\)/.test(sw), 'iOS: two ears = kStereoOk or (wfm, not server-NR\'d / notched)');
  ok(m.includes('RCT_EXTERN_METHOD(setVibeClientWfm:(BOOL)on)') && sw.includes('@objc func setVibeClientWfm(_ on: Bool)'), 'iOS: setVibeClientWfm bridged');
  ok(/val two = !mono && ch == 2 && \(\(side\.flags and F_STEREO_OK\) != 0 \|\|\s*\(wfm && \(side\.flags and \(F_SERVER_NR or F_SERVER_NOTCH\)\) == 0\)\)/.test(kt), 'Android: the same');
  ok(/@ReactMethod\s*fun setVibeClientWfm\(on: Boolean\) \{ VibeClientNr\.wfm = on \}/.test(km), 'Android: setVibeClientWfm bridged');
  ok(sw.includes('let gSnr: Float = fx || !side.snrDb.isFinite ? side.snrDb : min(60, max(0, 3.1 + 1.6 * side.snrDb))')
     && kt.includes('if ((side.flags and F_CLIENT_FX) != 0) side.snrDb else (3.1f + 1.6f * side.snrDb).coerceIn(0f, 60f)'), 'both: G\'s figure as gSnrOf');
  ok(ws.includes('setVibeClientWfm?.(this.nrWfm && !dg)')   /* ★★★ 12-12 never on a digital mode (setDigitalAudio) */ && /private _pushClientNr\(\) \{\s*if \(!nativeOwnedBy\(this\.uuid\)\)/.test(ws), 'ws client: says wfm, and pushes without an offer (a locked range)');
  ok(/if \(!this\.clientNrUnsub\) this\.clientNrUnsub = onClientNrFresh\([^\n]*\n\s*if \(v !== this\.clientNrV\)/.test(ws), 'ws client: hears the values whatever the offer');
  ok(scr.includes("setClientNrWfm?.(status.mode === 'wfm' && !dabOn)"), 'SDRScreen: wfm = mode WFM and not DAB (the web\'s bcastFm)');
}

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
