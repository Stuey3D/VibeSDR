/**
 * test-rtty-explain.ts — b101 (Stuart 2026-12-03, DDH47 on 147.3 kHz): RTTY's EXPLAIN reading must never fire on garbage.
 *
 * His screenshot: a garbled RTTY copy with "(over, only the station I am working)" and "(end of message)" through it —
 * ITA2 figures put "(" and "+" into noise, and the CW reading split them off any word and expanded them. The CW-style
 * reading of REAL RTTY text stays (Stuart likes "KN" → over…); for a teleprinter (cwVocab plainEnglish
 * { teleprinter: true }, amateurExplain explainFreeText / explainMessage for RTTY) a code is read only as its own word
 * and only on a line that reads as text.
 *
 * Covered: real RTTY QSO lines still expand; CW keeps its old reading (glued "(" still split for CW); random ITA2 (letters
 * and figures, ~2 M characters, fixed seeds) is NEVER changed; DWD-style weather text with "(" "+" "=" stays as sent;
 * the clients pass the teleprinter option for RTTY (web main.ts, app DecoderPanel / CwView); the ENCODING keys say ITA2 5-BIT.
 *
 * Run: npx tsx scripts/test-rtty-explain.ts   (run-tests.sh does)
 */
import { readFileSync } from 'node:fs';
import { plainEnglish, readsAsTeleprinterText } from '../src/utils/cwVocab.ts';
import { explainFreeText, explainMessage } from '../src/utils/amateurExplain.ts';

let fails = 0, passes = 0;
function ok(c: boolean, what: string) { if (c) passes++; else { fails++; console.log('  [FAIL]', what); } }
const TP = { teleprinter: true };

// ── real RTTY text still explained ──
{
  const a = plainEnglish('CQ CQ CQ DE G4ABC G4ABC KN', TP);
  ok(a.includes('calling anyone') && a.includes('only the station I am working') && a.includes('G4ABC'), `QSO line explained: ${a}`);
  const b = plainEnglish('TNX FER CALL BOB UR RST 599 599 AR', TP);
  ok(b.includes('thanks for the call') && b.includes('end of message') && b.includes('599'), `QSO line 2 explained: ${b}`);
  const c = explainMessage('RTTY', 'G4ABC DE DL1XYZ TNX QSO 73 SK');
  ok(/thank|73|best regards/i.test(c), `RTTY spot message explained: ${c}`);
  ok(readsAsTeleprinterText('UR 599 599 KN'), 'short report line reads as text');
}
// ── a teleprinter's punctuation is never split off a word; CW's still is ──
{
  ok(plainEnglish('NAME BOB(', TP) === 'NAME BOB(', 'RTTY: "BOB(" stays as sent');
  ok(plainEnglish('NAME BOB(').includes('only the station'), 'CW: "BOB(" is still BOB + KN');
  const w = 'DWD WETTERBERICHT (AMTLICH) 12+3 =';
  ok(plainEnglish(w, TP) === w, `German weather text with brackets stays: ${plainEnglish(w, TP)}`);
  const syn = 'SYNOP 10384 41/96 82508 10118 20072 =';
  ok(plainEnglish(syn, TP) === syn, 'synop line stays');
}
// ── garbled lines (the screenshot's shape) stay exactly as received ──
for (const g of ['XK( QJ+ (Z KN VBT', 'R3( E (FQ + AR', '=( KN', 'KN', 'AR', '( +', 'E E T', 'TZ(X KN 8(-']) {
  ok(plainEnglish(g, TP) === g, `garble stays: "${g}" → "${plainEnglish(g, TP)}"`);
  ok(explainFreeText(g, TP) === g, `garble stays (explainFreeText): "${g}"`);
}
// ── random ITA2: never an expansion ──
{
  // ITU-T S.2 (US figures), the test's own copy
  const LT = '\0E\nA SIU\rDRJNFCKTZLWHYPQOBG\0MXV\0';
  const FG = '\0' + '3\n- \x0787\r$4\',!:(5")2#6019?&\0./;\0';
  let changed = 0, lines = 0, worst = '';
  for (const unshiftOnSpace of [false, true]) for (let seed = 1; seed <= 4; seed++) {
    let x = seed * 2654435761 >>> 0;
    const rnd = () => { x ^= x << 13; x >>>= 0; x ^= x >>> 17; x ^= x << 5; x >>>= 0; return x; };
    let fig = false, out = '';
    for (let i = 0; i < 250000; i++) {
      const c = rnd() & 31;
      if (c === 31) { fig = false; continue; }
      if (c === 27) { fig = true; continue; }
      if (c === 0) continue;
      const ch = (fig ? FG : LT)[c];
      if (ch === '\0' || ch === '\x07') continue;
      if (ch === ' ' && unshiftOnSpace) fig = false;
      out += ch;
    }
    for (const l of out.replace(/\r/g, '').split('\n')) {
      lines++;
      const p = plainEnglish(l, TP), e = explainFreeText(l, TP);
      if (p !== l || e !== l) { changed++; if (!worst) worst = `"${l}" → "${p}"`; }
    }
  }
  ok(changed === 0, `random ITA2: ${changed} of ${lines} lines changed${worst ? ' — e.g. ' + worst : ''}`);
  console.log(`  random ITA2: ${lines} lines, ${changed} changed`);
}
// ── the clients ask for the teleprinter reading on RTTY ──
{
  const web = readFileSync(new URL('../web/client/src/main.ts', import.meta.url), 'utf8');
  ok(/plainEnglish\(t, teleprinterOpts\(\)\)/.test(web) && /plainEnglish\(raw, teleprinterOpts\(\)\)/.test(web), 'web: one-signal + skimmer rows');
  ok(/explainFreeText\(t, \{ teleprinter: sg\.mode === 'RTTY' \}\)/.test(web), 'web: band skimmer rows');
  const dp = readFileSync(new URL('../src/components/DecoderPanel.tsx', import.meta.url), 'utf8');
  ok(!/plainEnglish\(decoderText\)/.test(dp) && (dp.match(/plainEnglish\(decoderText, \{ teleprinter: true \}\)/g) || []).length === 2, 'app: one-signal text');
  const cv = readFileSync(new URL('../src/components/CwView.tsx', import.meta.url), 'utf8');
  ok(/plainEnglish\(t, rtty \? \{ teleprinter: true \} : undefined\)/.test(cv), 'app: RTTY skimmer rows');
}
// ── ★★ b101 the ENCODING keys say the code's length, app and web alike ──
{
  const web = readFileSync(new URL('../web/client/index.html', import.meta.url), 'utf8');
  ok(/data-enc="ITA2">ITA2 5-BIT</.test(web) && /data-enc="ASCII">ASCII 7\/8-BIT</.test(web), 'web: ITA2 5-BIT / ASCII 7/8-BIT keys');
  // ★ MenuSheet's RttySettingsRows was never drawn (orphaned) and went in the dead-code pass (984abcdf7, 12-15):
  //   the app's RTTY settings live in ModeSelector only.
  for (const f of ['ModeSelector']) {
    const t = readFileSync(new URL(`../src/components/${f}.tsx`, import.meta.url), 'utf8');
    ok(/label=\{RTTY_ENCODING_LABELS\[v\]\}/.test(t), `app ${f}: the encoding keys from RTTY_ENCODING_LABELS`);
  }
  const spec = readFileSync(new URL('../src/utils/rttySpec.ts', import.meta.url), 'utf8');
  ok(/ITA2: 'ITA2 5-BIT', ASCII: 'ASCII 7\/8-BIT', CCIR476: 'SITOR-B'/.test(spec), 'rttySpec: the labels');
  const hh = readFileSync(new URL('../handheld-ui/src/dec_box.h', import.meta.url), 'utf8');
  ok(/"ITA2 5-BIT", "ASCII 7\/8-BIT", "SITOR-B"/.test(hh), 'R36S: the same keys');
}
console.log(`test-rtty-explain: ${passes} passed, ${fails} failed`);
process.exit(fails ? 1 : 0);
