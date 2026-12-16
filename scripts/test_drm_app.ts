/**
 * The app's DRM box (src/services/drm.ts drmView, drawn by DrmPanel) against the web client's (web/client/src/drm.ts
 * drmRender) — ONE RULE, TWO READERS (V12 app parity, 2026-10-26). Both run on the same reports; the web's HTML is reduced
 * to its text and must say exactly what the app's box says, in the same order. Also: the sanitiser, the lights, the SNR
 * quality, the capability (`modes` lists "drm"), and that the app offers DRM only through that.
 *
 * Run: npx tsx scripts/test_drm_app.ts   (run-tests.sh does)
 */
import { readFileSync } from 'node:fs';
import { drmSanitise, drmView, drmViewText, drmOffered, drmSignalRows, DRM_LIGHTS, DRM_ZOOM_NOTE, DRM_PS_NOTE, DRM_PS_NOTE_MONO, type DrmState,
         drmIqSanitise, drmIqLegend, drmQamGrid } from '../src/services/drm';
import { drmRender, drmSignalRows as webSignalRows, drmSignalRender, DRM_ZOOM_NOTE as WEB_ZOOM_NOTE } from '../web/client/src/drm';

let fails = 0, passes = 0;
const eq = (what: string, got: unknown, want: unknown) => {
  if (JSON.stringify(got) === JSON.stringify(want)) { passes++; return; }
  fails++; console.error(`FAIL ${what}\n   got  ${JSON.stringify(got)}\n   want ${JSON.stringify(want)}`);
};
const ok = (what: string, c: boolean) => eq(what, c, true);

/** The web box's text: tags dropped, entities read, whitespace gone (the comparison is of words and their order). */
function webText(s: DrmState | null): string {
  const host = { innerHTML: '' } as unknown as HTMLElement;
  drmRender(host, s);
  return host.innerHTML.replace(/<[^>]+>/g, '').replace(/&lt;/g, '<').replace(/&gt;/g, '>').replace(/&quot;/g, '"')
    .replace(/&amp;/g, '&').replace(/\s+/g, '');
}
const appText = (s: DrmState | null) => drmViewText(drmView(s)).join('').replace(/\s+/g, '');

const RRI: DrmState = {
  type: 'drm', sync: true, freq: true, frame: true, fac: true, sdc: true, msc: true, locked: true,
  robustness: 'B', bwKhz: 10, mscQam: 16, sdcQam: 4, interleave: 'long', codeRate: 0.62, snr: 17.4, offsetHz: -3.25,
  serviceId: '3E1C2', label: 'RRI', language: 'English', country: 'ro', programme: 'News', text: 'Radio Romania International <live>',
  utc: '2026-10-26 14:32', codec: 'AAC', audioMode: 'mono', audioRate: 12000, bitrate: 16300, playable: true, decoder: 'FAAD2',
  facOk: 40, facBad: 2,
};
const cases: Array<[string, DrmState | null]> = [
  ['nothing yet', null],
  ['no timing', { type: 'drm' }],
  ['timing, no lock', { type: 'drm', sync: true, freq: true }],
  ['timing + label, no lock', { type: 'drm', sync: true, freq: true, frame: true, fac: true, sdc: true, label: 'Funklust' }],
  ['RRI playing via FAAD2', RRI],
  ['xHE-AAC not playable', { ...RRI, codec: 'xHE-AAC', audioRate: 24000, bitrate: 22100, playable: false, decoder: undefined,
                             why: 'This station uses xHE-AAC. This server was built without an xHE-AAC decoder, so the audio cannot be played.' }],
  ['locked, fair SNR, no codec yet', { type: 'drm', sync: true, freq: true, frame: true, fac: true, locked: true, robustness: 'A', snr: 11 }],
  ['locked, poor SNR, no meta', { type: 'drm', sync: true, freq: true, frame: true, fac: true, locked: true, snr: 4.2, offsetHz: 2 }],
  ['lang3 only', { ...RRI, language: undefined, lang3: 'deu', country: undefined, programme: undefined }],
  // ★★ 12-16 the programme keys: two audio services (one unnamed yet) plus a data service; a lone audio service draws none
  ['two programmes', { ...RRI, svc: 1, services: [{ i: 0, audio: true, label: 'RRI', lang: 'English', id: '3E1C2' },
                                                   { i: 1, audio: true, lang: 'French' }, { i: 2, audio: false, label: 'Journaline' }] }],
  ['one audio + data', { ...RRI, svc: 0, services: [{ i: 0, audio: true, label: 'RRI' }, { i: 1, audio: false, label: 'Journaline' }] }],
];
for (const [what, s] of cases) eq(`box text: ${what}`, appText(s), webText(s));
{ // ★★ 12-16 the programme keys: which, named how, which one lit; none for one programme, none before the lock
  const two = cases.find(([w]) => w === 'two programmes')![1]!;
  eq('programmes: two audio, the second lit, the unnamed one numbered', drmView(two).programmes,
     [{ i: 0, on: false, name: 'RRI', tip: 'RRI · English · service 3E1C2' }, { i: 1, on: true, name: 'Programme 2', tip: 'Programme 2 · French' }]);
  ok('programmes: none for one audio service + data', !drmView(cases.find(([w]) => w === 'one audio + data')![1]).programmes);
  ok('programmes: none before the lock', !drmView({ ...two, locked: undefined }).programmes);
  const h = { innerHTML: '' } as unknown as HTMLElement; drmRender(h, two);
  ok('web: a key per programme, data-drmsvc, the playing one pressed',
     /data-drmsvc="0" aria-pressed="false"/.test(h.innerHTML) && /data-drmsvc="1" aria-pressed="true"/.test(h.innerHTML) && !/data-drmsvc="2"/.test(h.innerHTML));
  eq('sanitise: services kept, junk dropped', drmSanitise({ type: 'drm', svc: 1, services: [{ i: 1, audio: true, label: 'X\u0001', id: '123456' }, { i: 9 }, null, 'z'] }),
     { type: 'drm', svc: 1, services: [{ i: 1, audio: true, label: 'X ', id: '123456' }] });
}

// ── ★★ V12 THE ZOOM NOTE (2026-10-29): shown only on the server's word (`zoomMovesRadio`), the same sentence on both ──
eq('the zoom note: one sentence, two readers', DRM_ZOOM_NOTE, WEB_ZOOM_NOTE);
for (const [what, s] of cases) {
  if (!s) continue;
  const z = { ...s, zoomMovesRadio: true };
  eq(`box text with the zoom note: ${what}`, appText(z), webText(z));
  ok(`the note shows with the field: ${what}`, drmView(z).note === DRM_ZOOM_NOTE && webText(z).endsWith(DRM_ZOOM_NOTE.replace(/\s+/g, '')));
  ok(`no note without it: ${what}`, !drmView(s).note && !drmView({ ...s, zoomMovesRadio: false }).note
     && !webText(s).includes('Zoominghere') && !webText({ ...s, zoomMovesRadio: false }).includes('Zoominghere'));
}
ok('no report yet: no note', !drmView(null).note && !webText(null).includes('Zoominghere'));

// ── ★★ V12 THE OUT-OF-SPEC PS NOTE (Stuart 2026-12-03): only on the server's word (`psFix`) and only while the audio plays;
//    "re-centred", or "blended to mono" only while the fallback runs; the web's RAW / CORRECTED keys show the choice ──
{
  const PS: DrmState = { ...RRI, codec: 'HE-AAC v2', audioMode: 'parametric stereo', audioRate: 24000, bitrate: 20900, label: 'SNR Saftica' };
  const html = (st: DrmState, raw = false) => { const h = { innerHTML: '' } as unknown as HTMLElement; drmRender(h, st, raw); return h.innerHTML; };
  const keyless = (t: string) => t.replace('RAWCORRECTED', '');
  for (const [fix, note] of [['recentre', DRM_PS_NOTE], ['mono', DRM_PS_NOTE_MONO]] as const) {
    const on = { ...PS, psFix: fix };
    eq(`PS note (${fix}): box text, app = web (less the keys)`, appText(on), keyless(webText(on)));
    ok(`PS note (${fix}): the sentence on both`, drmView(on).psNote === note && webText(on).includes(note.replace(/\s+/g, '')));
    ok(`PS note (${fix}): under the audio line, keys after the sentence`, /drmCodec[\s\S]*drmPsNote[\s\S]*data-drmps="raw"[\s\S]*data-drmps="fix"/.test(html(on)));
    ok(`PS note (${fix}): CORRECTED lit by default`, /class="btn on" data-drmps="fix"/.test(html(on)) && !/class="btn on" data-drmps="raw"/.test(html(on)));
    ok(`PS note (${fix}): RAW lit when chosen`, /class="btn on" data-drmps="raw"/.test(html(on, true)) && !/class="btn on" data-drmps="fix"/.test(html(on, true)));
    ok(`PS note (${fix}): none while not playable`, !drmView({ ...on, playable: false, why: 'x' }).psNote && !webText({ ...on, playable: false, why: 'x' }).includes('outofspec'));
  }
  ok('PS note: "re-centred" is the default wording, "blended to mono" only for the fallback',
     /re-centred/.test(DRM_PS_NOTE) && !/mono/.test(DRM_PS_NOTE) && /blended to mono/.test(DRM_PS_NOTE_MONO));
  ok('PS note: none without psFix', !drmView(PS).psNote && !webText(PS).includes('outofspec'));
  eq('sanitised: psFix kept for recentre / mono, dropped otherwise', [drmSanitise({ type: 'drm', psFix: 'recentre' })?.psFix,
     drmSanitise({ type: 'drm', psFix: 'mono' })?.psFix, drmSanitise({ type: 'drm', psFix: 'x' })?.psFix, drmSanitise({ type: 'drm', psFix: true })?.psFix],
     ['recentre', 'mono', undefined, undefined]);
  const panelSrc = readFileSync(new URL('../src/components/DrmPanel.tsx', import.meta.url), 'utf8');
  ok('app: the note and both keys drawn in the box', /\{!!v\.psNote && \(/.test(panelSrc) && /label="RAW"/.test(panelSrc) && /label="CORRECTED"/.test(panelSrc));
}
eq('sanitised: zoomMovesRadio kept when true, dropped otherwise', [drmSanitise({ type: 'drm', zoomMovesRadio: true })?.zoomMovesRadio,
   drmSanitise({ type: 'drm', zoomMovesRadio: false })?.zoomMovesRadio, drmSanitise({ type: 'drm', zoomMovesRadio: 'yes' })?.zoomMovesRadio], [true, undefined, undefined]);
{
  const pane = (st: DrmState) => { const h = { innerHTML: '', dataset: {} as Record<string, string>, querySelectorAll: () => [] } as unknown as HTMLElement;
                                    drmSignalRender(h, st); return h.innerHTML; };
  ok('web Signal pane: the note under the rows with the field', /<\/div><div class="drmNote">Zooming here/.test(pane({ ...RRI, zoomMovesRadio: true })));
  ok('web Signal pane: no note without it', !/drmNote/.test(pane(RRI)));
  const panelSrc = readFileSync(new URL('../src/components/DrmPanel.tsx', import.meta.url), 'utf8');
  ok('app: the note drawn in the box and under the Signal pane', (panelSrc.match(/\{!!v\.note && <Text style=\{\[s\.note/g) || []).length === 2);
}

// The quality bands (the web's: ≥ 15 good, ≥ 9 fair, else poor) and the lights' order.
eq('SNR good', drmView(RRI).sig?.q, 'good');
eq('SNR fair', drmView({ ...RRI, snr: 9 }).sig?.q, 'fair');
eq('SNR poor', drmView({ ...RRI, snr: 8.9 }).sig?.q, 'poor');
eq('lights in the order a receiver gains them', DRM_LIGHTS.map((l) => l[1]), ['Time', 'Freq', 'Frame', 'FAC', 'SDC', 'MSC']);
const web = readFileSync(new URL('../web/client/src/drm.ts', import.meta.url), 'utf8');
for (const [k, name, tip] of DRM_LIGHTS) ok(`the web's light ${name}`, web.includes(`['${String(k)}', '${name}', '${tip.replace(/'/g, "\\'")}']`));
eq('the why only when not playable', drmView({ ...RRI, why: 'x' }).why, undefined);

// The sanitiser: plain fields of the types read, control characters out, strings cut short.
const dirty = drmSanitise({ type: 'drm', sync: 1, locked: true, snr: 'x', label: 'R\u0007RI'.padEnd(200, 'x'), country: 'gbr', playable: 'yes',
                            bwKhz: 10, text: 7, why: 'w' });
eq('sanitised', dirty, { type: 'drm', locked: true, bwKhz: 10, label: ('R RI'.padEnd(200, 'x')).slice(0, 64), country: 'gb', why: 'w' });
eq('not a report', drmSanitise(null), null);

// The capability: only where the radio's vibeserver.json `modes` lists "drm".
ok('offered where listed', drmOffered(['nfm', 'am', 'drm']));
ok('not on an older server', !drmOffered(['nfm', 'am']) && !drmOffered(undefined));
const scr = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
// ★ 8f0e275dd wraps the list in withAmSync (the AM sync modes, also by capability) — DRM's gate is unchanged inside it.
// ★ V12 FreeDV wraps it again (withFreeDv, by its own capability) — DRM's gate is unchanged inside it.
ok('the app offers DRM only through the capability', /withAmSync\(drmCapable \? withDrm\(LOCAL_MODES\) : LOCAL_MODES, amSyncCap\)/.test(scr));
// ★ V12 M17 then DV ID add their own conditions after FreeDV's — DRM's is unchanged at the front
ok('the width row goes in DRM', /onFilterBoth=\{status\.mode === 'drm' (\|\| \(status\.mode === 'freedv' && freedvCap\.length\) )?(\|\| \(status\.mode === 'm17' && m17Cap\) )?(\|\| \(status\.mode === 'dvsig' && dvsigCap\) )?\? undefined : onFilterBoth\}/.test(scr));
ok('the shim lists drm in its modes', readFileSync(new URL('../android/app/src/main/cpp/local_sdr_shim.cpp', import.meta.url), 'utf8').match(/"ncdxf",[^}]*"drm",[^}]*\}/) !== null);   // ★ balloon / tones now sit between ncdxf and drm

// ── ★★ V12 THE SIGNAL PANE (2026-10-26): the app's rows ARE the web's — same headings, labels, values, tones, tooltips ──
const NEW: DrmState = {
  ...RRI, so: 3, sdcQam: 16, codeRateA: 0.5, sdcRate: 0.5, mscMer: 13.1, sdcMer: 14.2, clockPpm: -1.5, delayMs: 0.46, dopplerHz: 0.29,
  sbr: false, ps: false, audioUnits: 1500, audioBad: 12, concealed: 3, underruns: 1, sdcOk: 40, sdcBad: 1, superFrames: 41,
  lockS: [0.9, 0.9, 0.9, 1.6, 2.8, 4.0], reacq: 1, lostWhy: 'fac', lostAtS: 31.2, blankedPct: 0.4, iqGaps: 2, dropped: 0,
};
const sigCases: Array<[string, DrmState | null]> = [
  ['nothing yet', null],
  ['searching, new server', { type: 'drm', reacq: 0, dropped: 0 }],
  ['re-acquiring after a loss', { type: 'drm', sync: true, freq: true, lockS: [0.8, 1.2, -1, -1, -1, -1], reacq: 2, lostWhy: 'fac', dropped: 3 }],
  ['RRI on an OLDER server (none of the new fields)', RRI],
  ['RRI, every field', NEW],
  ['xHE-AAC not playable', { ...NEW, codec: 'xHE-AAC', sbr: undefined, ps: undefined, playable: false, decoder: undefined, why: 'This server was built without an xHE-AAC decoder.' }],
  ['bad channel', { ...NEW, snr: 7, mscMer: 6, sdcMer: 3, delayMs: 5.1, dopplerHz: 2.4, facBad: 30, blankedPct: 12, mscQam: 64, robustness: 'B' }],
  ['mode D, not measured yet', { ...NEW, robustness: 'D', delayMs: undefined, dopplerHz: undefined }],
];
for (const [what, st] of sigCases) eq(`signal rows: ${what}`, drmSignalRows(st), webSignalRows(st));
const rowsOf = (st: DrmState | null) => drmSignalRows(st).filter((r): r is { k: string; v: string; tone?: 'ok' | 'warn' | 'bad'; tip: string } => !('h' in r));
const get = (st: DrmState | null, k: string) => rowsOf(st).find((r) => r.k === k);
eq('the groups, in order', drmSignalRows(NEW).filter((r) => 'h' in r).map((r) => (r as { h: string }).h), ['LOCK', 'SIGNAL', 'QUALITY', 'ERRORS', 'AUDIO', 'STATION']);
ok('every row has a plain-English tooltip', rowsOf(NEW).every((r) => r.tip.length > 20 && !/undefined/.test(r.tip + r.v)));
eq('the six lock times, as the lights', rowsOf(NEW).filter((r) => / after$/.test(r.k)).map((r) => `${r.k}=${r.v}`),
   ['Time after=0.9 s', 'Freq after=0.9 s', 'Frame after=0.9 s', 'FAC after=1.6 s', 'SDC after=2.8 s', 'MSC after=4.0 s']);
eq('re-acquisitions say why', get(NEW, 'Re-acquisitions')?.v, '1 · last: the FAC failed 16 frames running');
eq('delay spread against the guard', [get(NEW, 'Delay spread')?.v, get(NEW, 'Delay spread')?.tone], ['0.46 ms of 5.33 ms guard', 'ok']);
eq('Doppler', [get(NEW, 'Doppler spread')?.v, get(NEW, 'Doppler spread')?.tone], ['0.29 Hz', 'ok']);
eq('a bad channel is coloured bad', ['SNR', 'MSC MER', 'Delay spread', 'Doppler spread', 'FAC', 'Pulse blanker'].map((k) => get(sigCases[6][1], k)?.tone),
   ['bad', 'bad', 'bad', 'bad', 'bad', 'bad']);
eq('errors, not passes', get(NEW, 'FAC')?.v, '2 bad of 42 (4.8 %)');
eq('MSC MER judged by its QAM (16-QAM needs ~12 dB)', get(NEW, 'MSC MER')?.tone, 'ok');
eq('not measured yet says so', get(sigCases[7][1], 'Delay spread')?.v, 'measuring…');
ok('an OLDER server: no row it cannot fill (no lock times, delay, Doppler, SDC MER, gaps)',
   !rowsOf(RRI).some((r) => / after$|Re-acq|Delay|Doppler|SDC MER|IQ gaps|Audio gaps/.test(r.k)));
ok('no codec yet: no Decoder row', !get({ type: 'drm', sync: true, locked: true, reacq: 0 }, 'Decoder'));
// the web renderer: rows patched in place on the same skeleton (DOM-free check of the built HTML)
{
  const host = { innerHTML: '', dataset: {} as Record<string, string>, querySelectorAll: () => [] } as unknown as HTMLElement;
  drmSignalRender(host, NEW);
  const h = host.innerHTML;
  ok('web pane: headings, rows with tooltips, traffic lights', /<h4>LOCK<\/h4>/.test(h) && /class="row" title="[^"]{20,}"/.test(h) && /class="tl ok"/.test(h));
  ok('web pane: values escaped', !/<live>/.test(h) && /&lt;live&gt;/.test(h));
}
// sanitiser: the new fields kept when well formed, dropped when not
eq('sanitised new fields', drmSanitise({ type: 'drm', reacq: 2, lockS: [1, 2, 3, 4, 5, 6], lostWhy: 'fac\u0007', delayMs: 0.5, sbr: true, ps: 'no', iqGaps: 1 }),
   { type: 'drm', delayMs: 0.5, sbr: true, lockS: [1, 2, 3, 4, 5, 6], reacq: 2, lostWhy: 'fac ', iqGaps: 1 });
eq('a malformed lockS is dropped', drmSanitise({ type: 'drm', lockS: [1, 'x', 3, 4, 5, 6] })?.lockS, undefined);
// the panels: the pane key in the header, reachable by pad and keyboard
const panel = readFileSync(new URL('../src/components/DrmPanel.tsx', import.meta.url), 'utf8');
ok('app: SIGNAL / STATION key in the header', /label=\{pane === 'signal' \? 'STATION' : 'SIGNAL'\}/.test(panel));
ok('app: the screen highlight can land on the box, Enter takes the keys', /screenNavRef\('drmBox', \(\) => setGrab\(true\)\)/.test(panel) && /useListNav\(/.test(panel));
ok('app: the pane draws drmSignalRows', /drmSignalRows\(state\)/.test(panel));
const main = readFileSync(new URL('../web/client/src/main.ts', import.meta.url), 'utf8');
ok('web: the box is one pad stop (data-navbox) with its pane key', /box\.setAttribute\('data-navbox', ''\)/.test(main) && /id="drmPane"/.test(main));
ok('the app passes the box its height limit', /<DrmPanel state=\{drmState\} topLimit=\{boxTopLimit\}/.test(scr));


// ── ★★ V12 THE CONSTELLATION (2026-11-12): the one checker both clients use, and how each asks for it ──
{
  const msc = Array.from({ length: 600 }, (_, i) => (i % 3 ? 40 : -300));
  const q = drmIqSanitise({ type: 'drm_iq', scale: 60, mscQam: 16, sdcQam: 4, msc, sdc: [1, 2, 3], fac: [5, -5, 7.6, 'x'] });
  eq('drm_iq: the MSC cut to its budget (256 points)', q?.msc?.length, 512);
  ok('drm_iq: values clipped to ±127', !!q?.msc && q.msc.every((v) => v >= -127 && v <= 127) && q.msc.includes(-127));
  eq('drm_iq: an odd array loses its half point', q?.sdc, [1, 2]);
  eq('drm_iq: junk reads as 0, fractions round', q?.fac, [5, -5, 8, 0]);
  eq('drm_iq: the legend names what is there', drmIqLegend(q!).map((l) => l.text), ['MSC 16-QAM', 'SDC 4-QAM', 'FAC 4-QAM']);
  eq('drm_iq: a channel not decoded is not in the legend', drmIqLegend(drmIqSanitise({ type: 'drm_iq', scale: 60, fac: [1, 1] })!).map((l) => l.ch), ['fac']);
  eq('drm_iq: no cells at all is not a picture', drmIqSanitise({ type: 'drm_iq', scale: 60 }), null);
  eq('drm_iq: another type is not one', drmIqSanitise({ type: 'drm', msc: [1, 2] }), null);
  eq('drm_iq: a bad QAM is dropped', drmIqSanitise({ type: 'drm_iq', mscQam: 32, msc: [1, 2] })?.mscQam, undefined);
  eq('the 16-QAM grid: 16 points at ±1/√10·scale and ±3/√10·scale', drmQamGrid(16, 60).length, 32);
  ok('the 64-QAM grid reaches 7/√42 of unit power', Math.abs(Math.max(...drmQamGrid(64, 60)) - 7 * 60 / Math.sqrt(42)) < 1e-9);
  // ★ asked for only while the pane is open, in both clients; an older server's pane has no picture
  ok('app: the pane asks (onSignalPane) only while it is the Signal pane, and stops when the box goes',
     /useEffect\(\(\) => \{ onSignalPane\?\.\(sig\); \}, \[sig, onSignalPane\]\)/.test(panel) && /useEffect\(\(\) => \(\) => \{ onSignalPane\?\.\(false\); \}/.test(panel));
  ok('app: no picture without a fresh drm_iq (an older server never sends one)', /const showIq = sig && !!iq && !!state\?\.sync && Date\.now\(\) - iqAt < DRM_IQ_STALE_MS \? iq : null/.test(panel));
  ok('app: one Skia Points node per channel, never a node per point', /<Points key=\{c\} points=\{p\}/.test(panel));
  ok('web: asked for only while the Signal pane is on screen', /spec\?\.drmScopes\(on && drmPane === 'signal'\)/.test(main));
  ok('web: hidden with no fresh picture', /if \(sc\.hidden !== !drawn\) sc\.hidden = !drawn;/.test(main));
  ok('app: the screen hands the panel the picture and the pane hook', /iq=\{drmIq\?\.q \?\? null\} iqAt=\{drmIq\?\.at \?\? 0\} onSignalPane=\{onDrmSignalPane\}/.test(scr));
  ok('app: DRM\'s meter goes to the controls', /drmOn=\{status\.mode === 'drm' && !dabOn\}/.test(scr) && /drmMeter=\{drmQuality\}/.test(scr));
}

console.log(`test_drm_app: ${passes} passed, ${fails} failed`);
process.exit(fails ? 1 : 0);
