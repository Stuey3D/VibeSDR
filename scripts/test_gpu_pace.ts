/* test_gpu_pace.ts — ★★★ 12-17 the native GPU renderer's pacer (android/app/src/main/cpp/spectrum/gpu_pace.h) must give
 * the SAME rows as the worklet pacer it replaces (src/utils/wfPace.ts through WaterfallView's paceTick + easeStep). This
 * drives the TS pacer through 60 s of mixed conditions (120/60/90 Hz panels with jitter, NATIVE and clocked rates, tunes
 * with continuous drawing, fans' eases, stalls) and writes every frame's inputs and outputs; test_gpu_pace.cpp replays the
 * inputs through the C++ and compares. Run: npx tsx scripts/test_gpu_pace.ts <out.log> && test_gpu_pace <out.log> */
import * as fs from 'fs';
import { rowRate, rowPace, contPace, paceToCont, shownRate, contAtWholeRow, paceToSettled, easeAt, easeCompose } from '../src/utils/wfPace';

const sv = (v: number) => ({ value: v });
const pRate = sv(0.03), pRateN = sv(0), pRateT = sv(0), pShown = sv(0), pAcc = sv(0), pLead = sv(0), pCool = sv(0), pMode = sv(0);
const pPos = sv(0), pCLead = sv(0), pCTgt = sv(1), pSRate = sv(0), pSN = sv(0), pST = sv(0), pWrote = sv(0);
let pCont = false;
const zA0 = sv(1), zB0 = sv(0), zT0 = sv(0), zDur = sv(0); let zOn = false;
let uHead = 0, scrollFrac = 1, uQuantDraw = 1, uZA = 1, uZB = 0;

function easeStep(k: number, c: number, ts: number) {
  if (k === 1 && c === 0) return;
  let a = 1, b = 0;
  if (zOn) { const e = easeAt(zA0.value, zB0.value, zT0.value, zDur.value, ts); a = e[0]; b = e[1]; }
  const nx = easeCompose(a, b, k, c);
  zA0.value = nx[0]; zB0.value = nx[1]; zT0.value = ts;
  zDur.value = Math.max(40, Math.min(250, 1 / Math.max(1e-4, pRate.value)));
  zOn = true;
}
function paceTick(avail: number, ts: number, gap: number, interacting: boolean, quantAsked: number, tgt: number, clocked: boolean) {
  rowRate(avail, ts, pRate, pRateN, pRateT, interacting);
  const wantCont = quantAsked < 0.5;
  const cRate = clocked && tgt > 0 ? tgt : (pSRate.value > 0 ? pSRate.value : pRate.value);
  if (wantCont && !pCont) { paceToCont(pShown, pPos, pLead, pCLead, pCTgt); pCont = true; uQuantDraw = 0; }
  if (pCont) {
    const land = !wantCont && contAtWholeRow(pPos.value, cRate, gap);
    const pos = contPace(avail, pPos, pCLead, cRate, gap, pCTgt.value);
    if (land) {
      paceToSettled(avail, pPos, pShown, pAcc, pLead, pCLead, pMode);
      if (clocked && tgt > 0) pAcc.value = Math.min(0.5, tgt * gap / 2);
      pCont = false; uQuantDraw = 1; uHead = pShown.value; scrollFrac = 1;
    } else if (interacting || ts - pWrote.value >= 12) {
      pWrote.value = ts; const w = Math.floor(pos); uHead = w + 1; scrollFrac = pos - w;
    }
  } else {
    const shown = rowPace(avail, pShown, pAcc, pLead, pCool, pMode, tgt > 0 ? tgt : pRate.value, gap, true, clocked && tgt > 0);
    shownRate(shown, ts, pSRate, pSN, pST);
    uHead = shown; scrollFrac = 1;
  }
  if (zOn) { const e = easeAt(zA0.value, zB0.value, zT0.value, zDur.value, ts); uZA = e[0]; uZB = e[1]; if (e[0] === 1 && e[1] === 0) zOn = false; }
}

let seed = 12345; const rnd = () => { seed = (seed * 1664525 + 1013904223) >>> 0; return seed / 4294967296; };
const out: string[] = [];
let ts = 1000, avail = 0, nextRow = 1000;
for (let f = 0; f < 6000; f++) {
  const seg = Math.floor(f / 1000);                       // six conditions, 1000 frames each
  const panel = [120, 60, 90, 120, 60, 120][seg];
  const clocked = seg === 1 || seg === 3 || seg === 5;
  const rate = [20, 30, 25, 60, 20, 10][seg];             // rows/s
  const gap = 1000 / panel * (0.9 + rnd() * 0.2);
  ts += gap;
  const interacting = (f % 1000) > 400 && (f % 1000) < 520;
  const quant = interacting || (seg === 4 && f % 1000 > 700) ? 0 : 1;
  const stall = seg === 2 && f % 1000 > 600 && f % 1000 < 640;
  while (!stall && ts >= nextRow) { avail++; nextRow += 1000 / rate * (0.85 + rnd() * 0.3); }
  if (stall) nextRow = ts;
  let k = 1, c = 0;
  if (f % 97 === 50) { k = 0.5 + rnd(); c = (rnd() - 0.5) * 0.2; easeStep(k, c, ts); }
  const tgt = clocked ? rate / 1000 : 0;
  if (avail > 0) paceTick(avail, ts, gap, interacting, quant, tgt, clocked);
  out.push([ts, gap, avail, interacting ? 1 : 0, quant, tgt, clocked ? 1 : 0, k, c, uHead, scrollFrac, uQuantDraw, uZA, uZB].join(' '));
}
fs.writeFileSync(process.argv[2], out.join('\n') + '\n');
console.log(`test_gpu_pace: ${out.length} frames written to ${process.argv[2]} (final head ${uHead})`);
