/**
 * test_paging_rec.ts — V12 PAGE: the law's notice and RECORDINGS SILENT WHILE PAGE RUNS, on the app's side (2026-11-16).
 *
 * Stuart: "Decoding pagers is illegal in certain countries — please check the laws in your country before using it." and
 * "Recording should be silent for pager that way nobody can record and decode again later."
 *
 * ★★★ THE ANDROID RECORDER RULE. The app's recorder (VibeStreamService recTapShorts — REC, the record buffer) and a VFO's
 *     own track (VfoTrack, format 5) record what the phone's own engine sends on /ws/audio; they record THROUGH a mute on
 *     purpose. So the rule lives in the engine: while its paging receiver runs, every audio stream it sends is silence
 *     (vibe_paging_gate.h pagingAudioOut — run end to end by vibeserver/test-paging-gate.cpp). This pins, in the sources:
 *       · every function in local_sdr_shim.cpp that sends PCM-derived audio (Out::Audio) passes it through pagingAudioOut;
 *         the only other Out::Audio senders are named here with why (DAB+'s own AAC, raw IQ's stream — refused / closed);
 *       · raw IQ out is refused while PAGE runs, closed when PAGE starts, and queues nothing in between;
 *       · the Android recorder takes the engine's stream (no other source to leak from);
 *     and the app's words: the law in the hint, the tour and About; REC's note; the banner.
 * Run: npx tsx scripts/test_paging_rec.ts   (run-tests.sh does)
 */
import { readFileSync } from 'node:fs';
import {
  PAGING_HINT, PAGING_LAW_NOTICE, PAGING_REC_SILENT, PAGING_REC_NOTE, pagingHintFor, pagingRecSilent,
  PAGING_DEMOD, PAGING_PASSBAND, pagingVfoFor, pagingVfoRestore, pageRowView, pageRowsAdd, pagingTimeUtc, PAGING_ROWS_MAX,
} from '../src/services/paging';

let fails = 0, passes = 0;
const ok = (c: boolean, what: string) => { if (c) passes++; else { fails++; console.log('  FAIL ' + what); } };
const read = (p: string) => readFileSync(new URL('../' + p, import.meta.url), 'utf8');

// ── the words (paging.ts — one copy) ──
ok(PAGING_LAW_NOTICE === 'Decoding pagers is illegal in certain countries — please check the laws in your country before using it.',
  "the law's notice is Stuart's sentence");
ok(PAGING_HINT.startsWith(PAGING_LAW_NOTICE + ' '), 'the hint under PAGE starts with it');
ok(pagingHintFor('PROTOCOL', 'RATE').startsWith(PAGING_LAW_NOTICE), "…and the R36S's hint (its row names) too");
ok(/recordings are silent/.test(PAGING_HINT), 'the hint says recordings are silent while PAGE runs');
ok(PAGING_REC_SILENT === 'REC · silent while PAGE runs', 'REC\'s short note');
ok(/record buffer/.test(PAGING_REC_NOTE) && /raw IQ out is off/.test(PAGING_REC_NOTE) && /Normal audio comes back/.test(PAGING_REC_NOTE),
  'REC\'s note names the buffer, raw IQ out and that audio comes back');
ok(!/\b(color|center|analyze)\b/i.test(PAGING_HINT + PAGING_REC_NOTE + PAGING_LAW_NOTICE), 'UK English');

// ── when REC is silent: PAGE only (APRS mutes the speaker; its audio records as ever) ──
ok(pagingRecSilent('paging') === true, 'PAGE open: REC silent');
ok(pagingRecSilent('aprs') === false && pagingRecSilent('rtty') === false && pagingRecSilent(null) === false && pagingRecSilent(undefined) === false,
  'anything else: REC records the audio');

// ── the app shows them where PAGE is offered or described ──
const sdr = read('src/screens/SDRScreen.tsx'), about = read('src/components/AboutOverlay.tsx');
const modeSel = read('src/components/ModeSelector.tsx'), audio = read('src/components/AudioSheet.tsx');
ok(/<Text style=\{capText\}>\{PAGING_HINT\}<\/Text>/.test(modeSel), 'the PAGE key\'s hint is PAGING_HINT (the law first)');
// ★ the mode card is a short overview now (Stuart 2026-11-16) — its Android-only PAGE sentence still carries the law
// ★★★ b104 the sentence only where PAGE is offered to this listener (pagingModes from hwinfo / the phone's own engine)
const tour = sdr.match(/\{ id: 'mode', title:[^]*?pagingModes\.length > 0 \? '[^']*PAGE[^]*? : ''\)/)?.[0] ?? '';
ok(tour.includes('PAGING_LAW_NOTICE') && tour.includes('recordings are silent'), "the tour's mode card: the law and REC's silence");
const aboutPaging = about.slice(about.indexOf('PAGING ON ANDROID'), about.indexOf('MSK144 FOR METEOR SCATTER'));
ok(aboutPaging.includes('PAGING_LAW_NOTICE') && /recording made while PAGE runs is silent/.test(aboutPaging) && /REC records silence/.test(aboutPaging),
  'About: the law, and REC silent on Android and on the R36S');
ok(/pagingRecSilent=\{pagingRecSilent\(activeDecoder\)\}/.test(sdr) && /\{PAGING_REC_SILENT\}\. \{PAGING_REC_NOTE\}/.test(audio),
  'the Audio sheet says REC is silent while PAGE runs');
ok(!/pagingMutedBanner/.test(sdr) && /paging: pagingOn,/.test(sdr), 'beta98-2: no PAGE banner — PAGE holds the mute, its status line says so');

// ── ★★★ THE ENGINE: what the Android recorder (and the R36S's tap) records is silence while PAGE runs ──
const shim = read('android/app/src/main/cpp/local_sdr_shim.cpp');
const lines = shim.split('\n');
/** A method of the shim's Impl: 4 spaces, a return type, the name — the signature may run on to the next lines. */
const sig = /^ {4}(?:static |inline )?(?:void|bool|int|double|size_t|std::[^\s(]+)\s+([A-Za-z_]\w*)\(/;
/** The method a line sits in. */
const enclosing = (i: number) => { for (let j = i; j >= 0; j--) { const m = sig.exec(lines[j]); if (m) return m[1]; } return '?'; };
const body = (name: string) => {
  const i = lines.findIndex(l => sig.exec(l)?.[1] === name);
  if (i < 0) return '';
  const e = lines.findIndex((l, k) => k > i && l === '    }');
  return lines.slice(i, e + 1).join('\n');
};
// ★★ V12 dabOwnSend: a DAB own station's stream to its listeners (docs/v12/DAB-OWN-STATION.md) — silenced like the rest
const SILENCED = ['sendClientAudio', 'sendAudioPcmSquelchAware', 'sendAudioPcm', 'watchSendRec', 'watchSendPrivate', 'dabOwnSend', 'cleanSendOne'];   // ★ + the clean feed (b104)
/** Out::Audio senders that carry no PCM of the channel: DAB+'s own AAC (the decoded broadcast service — not the paging
 *  channel; its PCM path goes through sendClientAudio and IS silenced) and raw IQ out (refused and closed while PAGE runs). */
const NOT_PCM: Record<string, string> = { pumpDabPlusAudio: "DAB+'s own AAC", iqWriteLoop: 'raw IQ out', acceptIqWs: 'raw IQ out (header)' };
const senders = new Set<string>();
lines.forEach((l, i) => { if (/sendWs\(.*Out::Audio\)/.test(l)) senders.add(enclosing(i)); });
ok(senders.size >= 6, `the audio senders were found (${[...senders].join(', ')})`);
for (const s of senders) ok(SILENCED.includes(s) || s in NOT_PCM, `${s}: an audio sender this test knows (silenced, or ${Object.values(NOT_PCM).join(' / ')})`);
// ★★★ b104 pagingAudioOutFor + pagingMutes: one pipeline → every stream; a per-listener radio → the paging listener's own
for (const f of SILENCED) ok(/vibe::pagingAudioOutFor\([^;]*pagingMutes\(/.test(body(f)), `${f} sends silence while a paging receiver runs (pagingAudioOutFor + pagingMutes)`);
ok(/bool pagingMutes\(const std::string& session\)/.test(shim) && /if \(!perClientDsp\(\)\) return true;/.test(body('pagingMutes')),
   'pagingMutes: one pipeline (a shared dial / one listener) → every stream silent, as before');
ok(/pagingAllowsIqOut\([\s\S]*?return refuse\(pagingOfferTo\(sock\) \? vibe::pagingIqOutRefusal\(\) : vibe::pagingIqOutRefusalPlain\(\)\)/.test(body('iqStartFor')),
   'raw IQ out is refused while PAGE runs (named PAGE only to a listener PAGE is offered to)');
ok(/if \(!vibe::pagingAllowsIqOut\(.*\)\) return;/.test(body('iqTapInto')), '…and queues not a sample while it runs');
ok(/iqOffForPaging\(\);/.test(shim) && /void iqOffForPaging\(\)/.test(shim), '…and a stream already on is closed when PAGE starts');
const gate = read('android/app/src/main/cpp/vibe_paging_gate.h');
ok(/inline bool pagingSilencesOutput\(int pagingRunning\) \{ return pagingRunning > 0; \}/.test(gate), 'the rule is the running-receiver count');

// ── the Android recorder takes the engine's stream ──
const svc = read('android/app/src/main/java/com/vibesdr/app/VibeStreamService.kt');
ok(/\/ws\/audio/.test(svc) && /startLocalAudio/.test(svc), "the phone's radio is heard through its engine's /ws/audio");
ok(/if \(tapOn\) recTapShorts\(pcm, pcmN, pcmCh, item\.first\)/.test(svc), 'REC and the record buffer take that stream (the ext writer)');
const rec = read('handheld-ui/src/audio_rec.h');
ok(/bool pcm\(const std::string& d, bool silent = false\)/.test(rec), "the R36S's recorder writes silence while PAGE runs, too");

// ── ★★★ b104 PAGE SETS ITS VFO (Stuart 12-13: "auto switch to the correct demodulator … make the VFO the correct size") ──
ok(PAGING_DEMOD === 'nfm', 'PAGE switches to NFM');
{ const [lo, hi] = PAGING_PASSBAND, w = hi - lo;
  ok(lo === -hi, 'the paging passband is symmetric about the dial');
  ok(w >= 12800 && w <= 16000, `…${w / 1000} kHz: holds FLEX 3200 baud at ±4.8 kHz (Carson 12.8 kHz) and stays in the NFM 8–16 kHz chain band`); }
const P = { mode: PAGING_DEMOD as string, lo: PAGING_PASSBAND[0], hi: PAGING_PASSBAND[1] };
ok(JSON.stringify(pagingVfoFor({ mode: 'usb', lo: 50, hi: 2700 })) === JSON.stringify(P), 'from USB: NFM at the paging width');
ok(JSON.stringify(pagingVfoFor({ mode: 'am', lo: -5000, hi: 5000 })) === JSON.stringify(P), 'from AM: likewise');
ok(JSON.stringify(pagingVfoFor({ mode: 'nfm', lo: -5000, hi: 5000 })) === JSON.stringify(P), 'NFM at its default ±5 kHz: widened to the paging width');
ok(JSON.stringify(pagingVfoFor({ mode: 'nfm', lo: -12500, hi: 12500 })) === JSON.stringify(P), 'NFM at ±12.5 kHz: brought to the paging width');
ok(pagingVfoFor({ ...P }) === null, 'already there: nothing to send');
ok(JSON.stringify(pagingVfoRestore({ mode: 'usb', lo: 50, hi: 2700 }, P)) === JSON.stringify({ mode: 'usb', lo: 50, hi: 2700 }),
  'closing PAGE, untouched since: USB and its width come back');
ok(pagingVfoRestore({ mode: 'usb', lo: 50, hi: 2700 }, { mode: 'nfm', lo: -9000, hi: 9000 }) === null, '…the listener changed the width meanwhile: theirs stands');
ok(pagingVfoRestore({ mode: 'usb', lo: 50, hi: 2700 }, { mode: 'am', lo: -5000, hi: 5000 }) === null, '…or the mode: theirs stands');
ok(pagingVfoRestore(null, P) === null, 'PAGE changed nothing (it was already NFM at the width): nothing put back');
// the hint: the app and the web say PAGE sets the VFO; the R36S (which does not) still asks for NFM — and stays golden
ok(!/in NFM with the filter at 12\.5 kHz/.test(PAGING_HINT) && /PAGE switches the VFO to NFM at 14 kHz itself/.test(PAGING_HINT),
  'the app/web hint: no "choose NFM first" — PAGE switches the VFO itself');
ok(/come back as they were when you close it/.test(PAGING_HINT) && /demodulator/.test(PAGING_HINT), '…and says the demodulator comes back on close');
ok(/Tune a paging channel in NFM with the filter at 12\.5 kHz or wider\./.test(pagingHintFor('PROTOCOL', 'RATE')),
  "the R36S's hint (handheld-ui paging.h, golden) is unchanged — the handheld does not switch");
// ★ the clients: web and app, the same rule
const web = read('web/client/src/main.ts');
const pageKey = web.slice(web.indexOf("b.dataset.dec = 'paging'"), web.indexOf("host.insertBefore(b, ale!.nextSibling)"));
ok(/activeDec = 'paging';\s*pagingVfoSync\(\);[^]*decoders!\.attach\('paging'/.test(pageKey), 'web: the PAGE key sets the VFO BEFORE the attach');
ok(/decStep\('pagingVfoSync', pagingVfoSync\)/.test(web), "web: syncDecButtons runs it (so any close — the key, another decoder, the key taken away — puts it back)");
const wsync = web.slice(web.indexOf('function pagingVfoSync()'), web.indexOf('/** The web\'s hint'));
ok(/pagingVfoFor\(/.test(wsync) && /pagingVfoRestore\(/.test(wsync) && /spec\.selectVfo\('A'\)/.test(wsync), 'web: pagingVfoSync uses paging.ts (one rule) on VFO A');
ok(/const pagingVfoOpenRef = useRef\(false\);[^]*pagingVfoFor\(now\)[^]*pagingVfoRestore\(was, vfoNow\(\)\)[^]*\}, \[activeDecoder, onMode, onFilterBoth, abClient\]\);/.test(sdr),
  'app: an effect on PAGE opening/closing sets the VFO through onMode + onFilterBoth (paging.ts, one rule)');
ok(/if \(type === 'paging' && !roomJoin\) \{[^\n]*abSelect\?\.\('A'\)/.test(sdr) && /const v = roomJoin \|\| type === 'paging' \? 'A' : abStartVfo\(\);/.test(sdr),
  'app: PAGE runs on VFO A (the server refuses B) — as the web page');

// ── ★★★ b104 ONE PAGE, ONE ROW (Stuart 12-13: pages ran together in one text flow) ──
{ const a = pageRowView('[POCSAG 1200 · 1234567 · F3] VIBE PAGE TEST ALPHA\n'), n = pageRowView('[FLEX 1600/2 · 0012345 · A] 0123456789\n');
  ok(a.head === 'POCSAG 1200 · 1234567 · F3' && a.body === 'VIBE PAGE TEST ALPHA' && !a.numeric, 'a text page: its header and its body apart');
  ok(a.lead + a.body + '\n' === '[POCSAG 1200 · 1234567 · F3] VIBE PAGE TEST ALPHA\n', '…lead + body + newline rebuild the line exactly (the text the web row holds)');
  ok(n.head === 'FLEX 1600/2 · 0012345 · A' && n.numeric, 'a FLEX numeric page: compact (on the header line)');
  ok(!pageRowView('[POCSAG 512 · 0000001 · F0] (tone only)\n').numeric, '"(tone only)" is not a number');
  ok(pageRowView('stray text\n').head === '' && pageRowView('stray text\n').body === 'stray text', 'a line without a header: body only');
  ok(pagingTimeUtc(Date.UTC(2026, 11, 13, 14, 2, 37)) === '14:02:37Z', 'the row time: UTC, hh:mm:ssZ');
  let rows = pageRowsAdd(pageRowsAdd([], '[POCSAG 1200 · 1234567 · F3] VIBE PAGE TEST ALPHA\n', 1), '[POCSAG 1200 · 0654321 · F0] 0123456789\n', 2);
  ok(rows.length === 2 && pageRowView(rows[0].line).head !== pageRowView(rows[1].line).head, 'two pages → two rows, each its own header (append order)');
  for (let i = 0; i < PAGING_ROWS_MAX + 5; i++) rows = pageRowsAdd(rows, `[POCSAG 1200 · ${String(i).padStart(7, '0')} · F0] ${i}\n`, i);
  ok(rows.length === PAGING_ROWS_MAX && rows[rows.length - 1].t === PAGING_ROWS_MAX + 4, `capped at ${PAGING_ROWS_MAX} rows, the oldest dropped`); }
const panel = read('src/components/DecoderPanel.tsx');
ok(/const PagingRows = React\.memo/.test(panel) && /activeDecoder === 'paging' && !!pageRows && pageRows\.length > 0/.test(panel)
   && /\{pagingRowsEl \?\? <Text/.test(panel) && /const flowText = pagingRowsEl \? pagingRowsEl/.test(panel), 'app: PAGE draws PagingRows in both text bodies (the box and the split view)');
ok(/if \(activeDecRef\.current === 'paging'\) \{ const t = Date\.now\(\); setPageRows\(\(prev\) => pageRowsAdd\(prev, text, t\)\); \}/.test(sdr)
   && /useEffect\(\(\) => \{ if \(!decoderText\) setPageRows\(\[\]\); \}, \[decoderText\]\);/.test(sdr) && /pageRows=\{pageRows\}/.test(sdr),
   'app: each page a row; CLR / open / close (the text cleared) clears them; the text itself unchanged');
ok(/if \(activeDec === 'paging'\) \{ pagingRowAdd\(\$\('decText'\), t\); return; \}/.test(web) && /function pagingRowAdd\(/.test(web), 'web: each page a row (pagingRowAdd; test-web-paging.mjs draws it)');

console.log(`${fails ? 'FAIL' : 'ok'}  paging rec + law: ${passes} passed, ${fails} failed`);
process.exit(fails ? 1 : 0);
