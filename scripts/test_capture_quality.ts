// test_capture_quality.ts — beta98 WAS IT THE SIGNAL OR US? the shared rules (src/utils/captureQuality.ts) the app and the web
// draw a gallery item's SNR chip, ⚠, verdict, strip and graph from. Run: node --no-warnings scripts/test_capture_quality.ts
//
// ★ The record below is what the SERVER writes (android/app/src/main/cpp/vibe_capture_quality.h Quality::json — produced by
//   that code for a 16-line SSTV picture: a fade in lines 4–7, 22 s lost on our side at line 10). Parity checks read the
//   C++ source for the threshold table and the ⚠ figure, so the two cannot drift apart silently.
import { readFileSync } from 'node:fs';
import {
  OURS_BAD_SEC, STRIP_NONE, CAPTURE_HELP, QUALITY_FILTERS, QUALITY_BAND, captureBand, captureChip, captureDetail, captureOf, captureOurs, captureVerdict,
  graphGeometry, qualityQuery, stripAt, stripCellWords, stripColour, stripRuns, unb64,
} from '../src/utils/captureQuality.ts';
import { SNR_COLOURS, SNR_SCALES } from '../src/utils/snrColour.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { if (c) pass++; else { fail++; console.log(`  ✗ ${what}`); } };

const server = JSON.parse('{"cq":{"v":1,"sm":"sstv","a":16.8,"lo":2.0,"hi":18.0,"n":8,"t0":1764342000,"t1":1764342008,"ls":22.0,"lc":22.0,"st":"Ojo6OioqKio6Oro6Ojo6Og","rows":16,"lg":16,"le":16,"tg":"OjoqKro6Ojo","tgn":"OjoqKjo6Ojo","tgx":"OjoqKjo6Ojo","tgs":1}}');
const q = captureOf(server)!;
ok(!!q, 'the server\'s record parses');
ok(q.mode === 'sstv' && q.avg === 16.8 && q.lo === 2 && q.hi === 18 && q.secs === 8, 'scale + avg / lowest / highest / seconds');
ok(q.strip!.length === 16 && q.rows === 16, 'a strip byte a line (16)');
ok(q.strip![0].db === 18 && q.strip![5].db === 2 && q.strip![10].lost && !q.strip![9].lost, 'line 0 18 dB, line 5 (the fade) 2 dB, line 10 lost on our side');
ok(q.got === 16 && q.expect === 16, 'lines 16 of 16');
ok(q.lost === 22 && q.sources.length === 1 && q.sources[0].key === 'lc', '22 s, from our capture queue');
ok(captureOurs(q), '⚠: ours');
ok(captureVerdict(q) === 'Signal 17 dB · 22 s of IQ lost on our side', `the verdict, word for word with the server's ("${captureVerdict(q)}")`);
const chip = captureChip(q)!;
ok(!!chip.snr && chip.snr.band === 'green' && chip.snr.text === '17 dB' && chip.ours, 'list chip: 17 dB green + ⚠');
ok(chip.oursTitle.includes('OUR side'), 'the ⚠ says what it means');
ok(captureDetail(q).some((l) => l.startsWith('SNR 16.8 dB avg · 2.0 lowest · 18.0 highest')), 'detail: SNR avg / lowest / highest');
ok(captureDetail(q).some((l) => l === 'Received 15:00:00–15:00:08 UTC (8 s)'), `detail: when (${captureDetail(q).join(' | ')})`);
ok(captureDetail(q).some((l) => l === 'Lines 16 of 16 (100 %)'), 'detail: completeness');
ok(captureDetail(q).some((l) => l.startsWith('Lost on our side: 22.0 s — 22.0 s our capture queue overflowed')), 'detail: what we lost and where');

// ── the strip ─────────────────────────────────────────────────────────────────────────────────────────────────────────
const runs = stripRuns(q);
ok(Math.abs(runs.reduce((s, r) => s + r.height, 0) - 1) < 1e-9 && runs[0].top === 0, 'runs cover the picture exactly, top to bottom');
ok(runs.every((r, i) => i === 0 || Math.abs(r.top - (runs[i - 1].top + runs[i - 1].height)) < 1e-9), 'runs are contiguous (no gaps, no overlap)');
const lostRun = runs.find((r) => r.lost)!;
ok(!!lostRun && Math.abs(lostRun.top - 10 / 16) < 1e-9 && Math.abs(lostRun.height - 1 / 16) < 1e-9, 'the lost run sits at line 10 of 16, one line tall');
ok(runs.find((r) => Math.abs(r.top - 4 / 16) < 1e-9)!.colour === SNR_COLOURS.red, 'the fade (2 dB on SSTV\'s 0 dB scale) is red');
ok(runs.length === 5, `merged into runs (green · red · green · green-lost · green = 5, got ${runs.length})`);
// ★ alignment at any scale: a picture drawn at 37 px or 2000 px, every line's centre lands in its own line's run
for (const H of [37, 256, 2000]) {
  let good = true;
  for (let line = 0; line < 16; line++) {
    const y = (line + 0.5) / 16 * H;
    const r = runs.find((x) => y >= x.top * H && y < (x.top + x.height) * H)!;
    const c = q.strip![line];
    if (!r || r.lost !== c.lost || r.colour !== stripColour(c, q.mode)) good = false;
  }
  ok(good, `drawn ${H} px tall: every line's centre is in the run of its own colour and loss`);
}
const at = stripAt(q, 10.5 / 16)!;
ok(at.line === 11 && at.cell.lost, 'a tap at line 10\'s height names line 11 (1-based) and its loss');
ok(stripCellWords(q, at) === 'Line 11 · 18 dB (green) · capture lost on our side here', `…in words ("${stripCellWords(q, at)}")`);
ok(stripColour({ db: null, lost: false }, 'sstv') === STRIP_NONE && stripColour({ db: 5, lost: false }, null) === STRIP_NONE, 'no measure / no scale: grey');
// ★ a 3000-line chart in 250 groups: the runs still span it exactly, and a group's lines map onto it
{
  const bytes = Array.from({ length: 250 }, (_, i) => (i === 120 ? 0x80 : 0) | (i === 60 ? 35 : 55));
  const st = Buffer.from(bytes).toString('base64url');
  const big = captureOf({ cq: { v: 1, sm: 'wefax', a: 14, st, rows: 3000 } })!;
  const a = stripAt(big, 0.5)!;
  ok(a.line === 1501 && a.lineTo === 1512, `3000 lines / 250 groups: halfway down is group 125, lines 1501–1512 (${a.line}–${a.lineTo})`);
  ok(stripRuns(big).filter((r) => r.lost).length === 1, 'one lost group, one striped run');
}

// ── no record: nothing ────────────────────────────────────────────────────────────────────────────────────────────────
ok(captureOf({}) === null && captureOf(null) === null && captureOf({ cq: { v: 2 } }) === null, 'no record (or a newer version) → nothing');
ok(captureChip(null) === null && captureVerdict(null) === '' && captureDetail(null).length === 0 && stripRuns(null).length === 0, '…draws nothing at all');
const healthOnly = captureOf({ cq: { v: 1, ls: 0 } })!;
ok(captureChip(healthOnly) === null && captureVerdict(healthOnly) === 'Clean capture', 'health only, clean: no chip (nothing to say in a row), "Clean capture" when opened');
const oursOnly = captureOf({ cq: { v: 1, ls: 3.2, lr: 3.2 } })!;
ok(captureChip(oursOnly)!.snr === null && captureChip(oursOnly)!.ours, 'no SNR but 3 s lost: the ⚠ alone');
ok(captureVerdict(oursOnly) === '3 s of IQ lost on our side', 'its verdict');
const unknown = captureOf({ cq: { v: 1, sm: 'futuremode', a: 9 } })!;
ok(captureChip(unknown) === null && captureBand(unknown) === null, 'a scale this client does not know: no colour guessed');
ok(captureOurs(captureOf({ cq: { v: 1, ls: OURS_BAD_SEC - 0.1 } })) === false, `under ${OURS_BAD_SEC} s: no ⚠ (minor, said in the detail)`);
ok(captureDetail(captureOf({ cq: { v: 1, ls: 0.2, ld: 0.2 } })).includes('Lost on our side: 0.2 s — 0.2 s the decoder fell behind'), 'a minor loss is still said');

// ── verdict bands per scale ─────────────────────────────────────────────────────────────────────────────────────────
const v = (sm: string, a: number) => captureVerdict(captureOf({ cq: { v: 1, sm, a, ls: 0 } }));
ok(v('sstv', 18) === 'Signal 18 dB · clean capture', 'Stuart\'s words: "Signal 18 dB · clean capture"');
ok(v('sstv', 4) === 'Signal 4 dB · marginal signal' && v('sstv', 1) === 'Signal 1 dB · weak signal', 'SSTV 4 dB marginal, 1 dB weak');
ok(v('ft8', -15) === 'Signal −15 dB · clean capture', 'FT8 −15 dB is clean (per-mode colours)');
ok(v('lrpt', 6) === 'Signal 6 dB · weak signal' && v('navtex', 20) === 'Signal 20 dB · clean capture', 'LRPT 6 weak; NAVTEX 20 clean');

// ── the graph ─────────────────────────────────────────────────────────────────────────────────────────────────────────
const g = graphGeometry(q, 300, 64)!;
ok(!!g && g.line.split(' ').length === 8, 'graph: a point per second (8)');
ok(g.lost.length === 1 && g.lost[0][0] >= 140 && g.lost[0][1] <= 200, 'graph: our loss shaded where it happened (the 5th second)');
ok(g.edges.length === 2 && g.edges[0].colour === SNR_COLOURS.red && g.edges[1].colour === SNR_COLOURS.green, 'graph: the scale\'s red / green edges');
ok(g.line.split(' ').every((p) => { const [x, y] = p.split(',').map(Number); return x >= 0 && x <= 300 && y >= 0 && y <= 64; }), 'graph: every point inside the box');
ok(graphGeometry(captureOf({ cq: { v: 1 } }), 300, 64) === null, 'no graph without one');

// ── base64url ─────────────────────────────────────────────────────────────────────────────────────────────────────────
ok(Array.from(unb64('-_8')).join(',') === '251,255', 'base64url: - and _ (the server\'s alphabet)');
ok(Array.from(unb64('+/8')).join(',') === '251,255', '…and + / read too');

// ── filters ───────────────────────────────────────────────────────────────────────────────────────────────────────────
ok(qualityQuery('', false) === '' && qualityQuery('good', true) === '&complete=1&q=good' && qualityQuery('poor', false, true) === '&clean=1&q=poor', 'the query (words; clean=1 its own switch)');
ok(QUALITY_FILTERS.map((f) => f.id).join(',') === ',good,moderate,poor' && QUALITY_FILTERS.map((f) => f.label).join(' · ') === 'ALL · GOOD · MODERATE · POOR',
   'the signal keys are WORDS: ALL · GOOD · MODERATE · POOR (Stuart 11-28)');
ok(QUALITY_BAND.good === 'green' && QUALITY_BAND.moderate === 'amber' && QUALITY_BAND.poor === 'red', '…each the chip\'s per-mode band');
ok(CAPTURE_HELP.includes('own scale') && /filter set narrower/.test(CAPTURE_HELP), 'the help says per-mode grading and the listener-filter caveat');
// ★ Stuart 11-28: every scale the server can write on a gallery item is a per-mode scale here (and its edge the server's)
{
  const bg = readFileSync(new URL('../android/app/src/main/cpp/vibe_bgdecode.h', import.meta.url), 'utf8');
  const sms = new Set<string>();
  for (const m of bg.matchAll(/rec_\.begin\((?:sstv_ \? "(\w+)" : "(\w+)"|"(\w+)")/g)) for (const k of [m[1], m[2], m[3]]) if (k) sms.add(k);
  for (const m of bg.matchAll(/q\.sm = "(\w+)"/g)) sms.add(m[1]);
  ok(sms.size >= 4 && ['sstv', 'wefax', 'lrpt', 'navtex'].every((k) => sms.has(k)), `the server's item scales found: ${[...sms].join(', ')}`);
  for (const k of sms) ok(!!(SNR_SCALES as Record<string, unknown>)[k], `${k}: graded on its own per-mode scale (snrColour.ts SNR_SCALES)`);
}
ok(CAPTURE_HELP.includes('⚠') && CAPTURE_HELP.includes('striped'), 'the help line explains the chip, the ⚠ and the stripes');

// ── parity with the server ────────────────────────────────────────────────────────────────────────────────────────────
const cpp = readFileSync(new URL('../android/app/src/main/cpp/vibe_capture_quality.h', import.meta.url), 'utf8');
const bad = Number(/kOursBadSec = ([\d.]+)/.exec(cpp)?.[1]);
ok(bad === OURS_BAD_SEC, `the ⚠ figure is the server's (${bad} s)`);
const table = /static const K ks\[\] = \{([^;]+)\};/.exec(cpp)?.[1] ?? '';
const pairs = Array.from(table.matchAll(/\{"(\w+)", (-?[\d.]+)\}/g)).map((m) => [m[1], Number(m[2])] as const);
ok(pairs.length >= 10, `the server's threshold table read (${pairs.length} scales)`);
for (const [k, t] of pairs) {
  const s = (SNR_SCALES as Record<string, { thr: number }>)[k];
  ok(!!s && s.thr === t, `${k}: the server's verdict edge (${t}) = the clients' snrColour threshold (${s?.thr})`);
}
const burn = readFileSync(new URL('../android/app/src/main/cpp/vibe_strip_burn.h', import.meta.url), 'utf8');
ok(burn.includes('0xe5, 0x48, 0x4d') && burn.includes('0xf0, 0xa0, 0x20') && burn.includes('0x3d, 0xbb, 0x5f') && burn.includes('0x5a, 0x5a, 0x5a'),
   'the downloaded strip uses the same red / amber / green / grey');
ok(SNR_COLOURS.red === '#e5484d' && SNR_COLOURS.amber === '#f0a020' && SNR_COLOURS.green === '#3dbb5f' && STRIP_NONE === '#5a5a5a', '…as these');

console.log(`capture quality: ${pass} passed, ${fail} failed`);
if (fail) process.exit(1);
