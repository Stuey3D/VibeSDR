// test_constellation_app.ts — ★★ V12 beta98 THE CONSTELLATION CARD, the clients' half (src/services/constellation.ts —
// shared by the web card and the app's): REAL frames and pass records written by the server's own decoder
// (vibeserver/test-constellation --write-fixtures test/fixtures/constellation) parsed defensively; four clusters on a good
// METEOR feed, a smear on a bad one; the lights from the server's names (no dead light); the words; the drawing plan
// (pixels in the box, targets, persistence); the subscribe message; the pass record (timeline, runs, snapshots); and
// hostile input (wrong opcode, short, lying lengths, bad JSON, absurd values) refused or bounded.
import fs from 'node:fs';
import path from 'node:path';
import {
  CONSTELLATION_OP, CONST_PERSIST, ConstBus, ConstPersist, constCodeText, constFramesText, constModeText, constPixels, constSnrText,
  constTargets, constVerdict, constellationFor, constellationMsg, parseConstFrame, parseConstHealth, parsePassRecord, passRecordOfItem,
  passRuns, passSnapCaption, passSummaryText, sparkPath,
} from '../src/services/constellation';

let fail = 0;
const ok = (c: boolean, what: string) => { console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fail++; };
const FIX = path.join(__dirname, '..', 'test', 'fixtures', 'constellation');
const rd = (n: string) => fs.readFileSync(path.join(FIX, n));

/** The folded-cluster EVM (dB) of int8 points — the same statistic as the server's clusterStats. */
function evm(pts: Int8Array, clusters: 2 | 4): { evm: number; balance: number } {
  const n = pts.length >> 1; let sx = 0, sy = 0; const q = [0, 0, 0, 0];
  for (let k = 0; k < n; k++) {
    const i = pts[2 * k], v = pts[2 * k + 1];
    if (clusters === 4) { sx += Math.abs(i); sy += Math.abs(v); q[(i >= 0 ? 0 : 1) + (v >= 0 ? 0 : 2)]++; }
    else { sx += Math.abs(i); sy += i >= 0 ? v : -v; q[i >= 0 ? 0 : 1]++; }
  }
  const cI = sx / n, cQ = sy / n; let e = 0;
  for (let k = 0; k < n; k++) {
    const i = pts[2 * k], v = pts[2 * k + 1];
    const fi = Math.abs(i), fq = clusters === 4 ? Math.abs(v) : (i >= 0 ? v : -v);
    e += (fi - cI) ** 2 + (fq - cQ) ** 2;
  }
  const m = clusters;
  return { evm: 10 * Math.log10((cI * cI + cQ * cQ) / Math.max(1e-9, e / n)), balance: Math.min(...q.slice(0, m)) * m / n };
}

console.log('── real frames (the server\'s decoder, synthetic METEOR) ──');
const good = parseConstFrame(rd('lrpt-good.bin')), poor = parseConstFrame(rd('lrpt-poor.bin'));
ok(!!good && good.clusters === 4 && good.scale === 45 && good.pts.length === 512, `the good frame parses: ${good?.clusters} clusters, ${good ? good.pts.length / 2 : 0} points`);
ok(!!poor && poor.clusters === 4, 'the poor frame parses');
if (good && poor) {
  const g = evm(good.pts, 4), p = evm(poor.pts, 4);
  ok(g.evm > 8.5 && g.balance > 0.7, `good: four tight clusters (EVM ${g.evm.toFixed(1)} dB, balance ${g.balance.toFixed(2)})`);
  ok(p.evm < 4.5, `poor: a smear (EVM ${p.evm.toFixed(1)} dB)`);
  const h = good.health;
  ok(h.dec === 'lrpt' && h.mod === 'OQPSK' && h.sym === 72000, `the health: ${h.dec} ${h.mod} ${h.sym}`);
  ok(h.lights.map((l) => `${l.name}:${l.state}`).join(' ') === 'DEMOD:2 VITERBI:2 SYNC:2 RS:2', `the lights from the server's names: ${h.lights.map((l) => `${l.name}:${l.state}`).join(' ')}`);
  ok(h.rsb.length === 4 && h.frames > 0 && h.hist.length > 0, `RS per block (${h.rsb.length}), frames ${h.frames}, a sparkline of ${h.hist.length}`);
  ok(constVerdict(h) === 'decoding cleanly', `the verdict: ${constVerdict(h)}`);
  ok(/^SNR \d+\.\d dB · peak/.test(constSnrText(h)) && constSnrText(h).includes('needs ~4'), `the SNR line: ${constSnrText(h)}`);
  ok(constModeText(h).startsWith('OQPSK 72k · carrier ') && constModeText(h).includes(' Hz · lock '), `the mode line: ${constModeText(h)}`);
  ok(/^Viterbi BER \d+\.\d % · RS \d+\/\d+ \d+\/\d+ \d+\/\d+ \d+\/\d+$/.test(constCodeText(h)), `the code line: ${constCodeText(h)}`);
  ok(/^frames \d+ good · \d+ failed$/.test(constFramesText(h)), `the frames line: ${constFramesText(h)}`);
  const v = constVerdict(poor.health);
  ok(v.startsWith('no signal') || v.startsWith('a signal, carrier not locked'), `poor's verdict: ${v}`);
  ok(poor.health.lights.every((l) => l.state === 0), 'poor: every light off');
  // the drawing plan
  const px = constPixels(good.pts, good.scale, 132);
  let inBox = true; for (let i = 0; i < px.length; i++) if (px[i] < 0 || px[i] > 131) inBox = false;
  ok(inBox && px.length === good.pts.length, 'every point lands in the 132 px box');
  let near = 0; const T = constTargets(4, 132);
  for (let i = 0; i < px.length; i += 2) if (T.some(([x, y]) => Math.hypot(px[i] - x, px[i + 1] - y) < 132 * 0.12)) near++;
  ok(near / (px.length / 2) > 0.8, `good: ${Math.round(near / (px.length / 2) * 100)} % of the dots inside the four target rings`);
  near = 0; const pp = constPixels(poor.pts, poor.scale, 132);
  for (let i = 0; i < pp.length; i += 2) if (T.some(([x, y]) => Math.hypot(pp[i] - x, pp[i + 1] - y) < 132 * 0.12)) near++;
  ok(near / (pp.length / 2) < 0.5, `poor: only ${Math.round(near / (pp.length / 2) * 100)} % near a target (a smear)`);
  ok(constTargets(2, 100).length === 2 && constTargets(2, 100)[0][1] === 50, 'two targets on the I axis for BPSK');
}

console.log('── the health, defensively ──');
const h0 = parseConstHealth({ dec: 'orbcomm', mod: 'SDPSK', sym: 4800, lk: [2, -1, 2, 1], lkn: 'DEMOD,,SYNC,CHECK', fr: 919, bad: 3, carriers: 2, cn: '137.2512 MHz' });
ok(h0.lights.map((l) => l.name).join() === 'DEMOD,SYNC,CHECK', 'a stage the decoder has not got is no light (ORBCOMM: no Viterbi)');
ok(constFramesText(h0) === 'packets 919 good · 3 failed' && constModeText(h0) === 'SDPSK 4.8k · 137.2512 MHz · 2 carriers', `ORBCOMM's words: ${constModeText(h0)} / ${constFramesText(h0)}`);
ok(constCodeText(h0) === '', 'no code line without a Viterbi or RS');
const hj = parseConstHealth({ dec: 'x'.repeat(99), snr: 'nan', lk: [9, 'a', null], lkn: 'A,B,C', rsb: [[1, -5], 'x', [2]], hist: new Array(500).fill(3), fr: -4 });
ok(hj.dec.length <= 12 && hj.snr === null && hj.lights.length === 1 && hj.lights[0].state === 2, 'junk: bounded, NaN read as not measured, an unknown light dropped');
ok(hj.rsb.length === 1 && hj.rsb[0][1] === 0 && hj.hist.length === 60 && hj.frames === 0, 'junk: RS clamped, the sparkline bounded to a minute, negative counts 0');
ok(parseConstHealth(null).lights.length === 0 && parseConstHealth('x').frames === 0, 'not an object: nothing');

console.log('── hostile frames ──');
const gb = new Uint8Array(rd('lrpt-good.bin'));
ok(parseConstFrame(new Uint8Array([0x01, 1, 4, 45, 0, 0, 0, 0])) === null, 'another opcode: refused');
ok(parseConstFrame(gb.slice(0, 7)) === null, 'short: refused');
{ const b = gb.slice(); b[5] = (b[5] + 1) & 0xff; ok(parseConstFrame(b) === null, 'a lying point count: refused'); }
{ const b = gb.slice(); b[2] = 3; ok(parseConstFrame(b) === null, 'three clusters: refused'); }
{ const b = gb.slice(); b[1] = 9; ok(parseConstFrame(b) === null, 'a future version: refused (never misread)'); }
{ const j = Buffer.from('{not json'); const b = new Uint8Array(8 + j.length); b.set([CONSTELLATION_OP, 1, 2, 48, 0, 0, 0, j.length]); b.set(j, 8);
  ok(parseConstFrame(b) === null, 'bad JSON: refused'); }

console.log('── the plan: persistence, sparkline, the message ──');
const P = new ConstPersist();
for (let k = 0; k < 10; k++) P.push(new Int8Array([k, k]));
const L = P.layers();
ok(L.length === CONST_PERSIST && L[L.length - 1].alpha === 1 && L[0].alpha < 0.3 && L[0].pts[0] === 10 - CONST_PERSIST, `the last ${CONST_PERSIST} frames kept, the newest brightest`);
const sp = sparkPath([1, 2, null, 4, 5], 100, 20);
ok(sp.d.startsWith('M0.0 ') && (sp.d.match(/M/g) || []).length === 2 && sp.lo === 0 && sp.hi === 20, `a gap breaks the line: ${sp.d}`);
ok(sp.needY(4) > sp.needY(10), 'higher SNR is higher on the line');
ok(JSON.stringify(constellationMsg(true)) === '{"type":"constellation","on":true,"points":256}' && JSON.stringify(constellationMsg(false)) === '{"type":"constellation","on":false}', 'the subscribe / unsubscribe messages');
ok((constellationMsg(true, 9999) as any).points === 512 && (constellationMsg(true, 1) as any).points === 64, 'points bounded 64–512');
ok(constellationFor('lrpt') && constellationFor('fctlm') && constellationFor('orbcomm') && !constellationFor('sstv') && !constellationFor(null), 'which decoders draw the card');
{ const bus = new ConstBus(); let got = 0; const off = bus.on(() => got++); bus.emit(good!); off(); bus.emit(good!);
  ok(got === 1 && bus.listeners === 0, 'the app\'s bus: a frame to the card listening, none after it goes'); }

console.log('── the pass record ──');
const rec = parsePassRecord(rd('pass-record.json').toString()), none = parsePassRecord(rd('pass-record-nopicture.json').toString());
ok(!!rec && rec.dec === 'lrpt' && rec.clusters === 4 && rec.secs > 30 && rec.snr.length === rec.secs && rec.flags.length === rec.secs, `a pass with pictures: ${rec?.secs} s`);
if (rec) {
  const peak = rec.snaps.find((s) => s.why === 'peak');
  ok(!!peak && peak.pts.length === 1024 && evm(peak.pts, 4).evm > 8.5, `its peak snapshot: four clusters (EVM ${peak ? evm(peak.pts, 4).evm.toFixed(1) : '-'} dB)`);
  const runs = passRuns(rec.flags, 8);
  ok(runs.length >= 1 && runs.every(([a, b]) => b > a), `the seconds with frames as runs: ${JSON.stringify(runs)}`);
  ok(/^\d+ min \d\d s · best \d+\.\d dB · \d+ s at or above the \+4 a decode needs · frames in \d+ s$/.test(passSummaryText(rec)), `its line: ${passSummaryText(rec)}`);
  ok(!!peak && /^at the best signal · \d+:\d\d in · \d+\.\d dB · 4 clusters expected$/.test(passSnapCaption(peak, rec)), `the caption: ${peak ? passSnapCaption(peak, rec) : ''}`);
  ok(rec.verdict.startsWith('decoded'), `the verdict: ${rec.verdict}`);
}
ok(!!none && none.verdict.startsWith('nothing heard') && passSummaryText(none).endsWith('no frame decoded'), `a pass with none: ${none?.verdict} / ${none ? passSummaryText(none) : ''}`);
ok(!!none && none.snaps.length >= 1 && evm(none.snaps[0].pts, 4).evm < 4.5, 'its snapshot is a smear');
ok(parsePassRecord('{') === null && parsePassRecord({ v: 2 }) === null && parsePassRecord({ v: 1, clusters: 3 }) === null, 'not a record: null');
{ const big = parsePassRecord({ v: 1, clusters: 2, snr: 'A'.repeat(9000), snaps: new Array(20).fill({ why: 'peak', pts: 'AAAA' }) });
  ok(!!big && big.secs <= 1800 && big.snaps.length <= 4, `bounded: ${big?.secs} s, ${big?.snaps.length} snapshots`); }
ok(passRecordOfItem({ hl: '20261128-140000-sathealth-137900k0-ab12.json' }) !== '' && passRecordOfItem({ hl: '../etc/passwd"' }) === '' && passRecordOfItem({}) === '', 'the item\'s record name: validated');

console.log(fail ? `\n${fail} FAILED` : '\nall passed');
process.exit(fail ? 1 : 0);
