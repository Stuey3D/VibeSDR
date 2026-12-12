/**
 * test_vts_layout.ts — the station strip's (VTS) FIXED layout (Stuart 12-12, the Mac at a ~590 pt strip on Horizon
 * 104.7): ◄ [RDS mark][flag] | text window | [TP TA AF] ►. The side blocks stay whatever the text's length; they drop
 * only when the STRIP is too narrow for them plus VTS_MIN_CELLS cells. Reduce Motion: no marquee, the line ellipsizes.
 * Run: node --no-warnings scripts/test_vts_layout.ts
 */
import { readFileSync } from 'node:fs';
import { vtsTextOnly, vfdEllipsize, VTS_MIN_CELLS, VTS_PLAIN_CELL, VTS_SIDES_HYSTERESIS } from '../src/utils/vtsLayout.ts';

let fails = 0, passes = 0;
const ok = (name: string, cond: boolean, extra = '') => {
  if (cond) passes++; else { fails++; console.log(`FAIL ${name} ${extra}`); }
};

const DOT = 10.5;                     // Doto's measured cell on iOS (~0.5 em of 19 pt + 1 pt spacing)
const SIDES = 2 * 85 + 8;             // RDS picto mark + ISO cell, mirrored against TP·TA·AF, + the legends' margins

// ── the width decides; the text is not even an input ──
{
  ok('no text argument (width only)', vtsTextOnly.length === 4);
  // Stuart's Mac: a ~590 pt strip leaves ~330 pt beside the sides — kept, short line or long
  ok('590 pt strip keeps the sides', vtsTextOnly(330, false, SIDES, DOT) === false);
  // the same strip, the old rule's trap: hidden once (by anything), it comes straight back — the room is there
  ok('590 pt strip brings hidden sides back', vtsTextOnly(330 + SIDES, true, SIDES, DOT) === false);
  ok('plain style at 590 keeps them', vtsTextOnly(300, false, 2 * 110 + 8, VTS_PLAIN_CELL) === false);
}

// ── the threshold ──
{
  const edge = VTS_MIN_CELLS * DOT;
  ok('threshold is 16 cells', VTS_MIN_CELLS === 16);
  ok('exactly 16 cells beside the sides: kept', vtsTextOnly(edge, false, SIDES, DOT) === false);
  ok('a hair under 16 cells: dropped', vtsTextOnly(edge - 0.5, false, SIDES, DOT) === true);
  // an upright phone (390 pt: ~104 pt beside the sides = 9 cells) drops them, as Stuart's 2026-10-03 rule
  ok('upright phone drops them', vtsTextOnly(104, false, SIDES, DOT) === true);
  // hysteresis: hidden sides return only with VTS_SIDES_HYSTERESIS to spare
  ok('hysteresis: just over, still hidden', vtsTextOnly(edge + 10 + SIDES, true, SIDES, DOT) === true);
  ok('hysteresis: with the spare, back', vtsTextOnly(edge + VTS_SIDES_HYSTERESIS + SIDES, true, SIDES, DOT) === false);
  ok('not measured yet: unchanged', vtsTextOnly(0, false, SIDES, DOT) === false && vtsTextOnly(0, true, SIDES, DOT) === true);
}

// ── Reduce Motion: the VFD window ellipsizes ──
{
  const cells = Array.from('PI C0BB / HORIZON - THIS IS HORIZON RADIO');
  const dot = vfdEllipsize(cells, 12, false);
  ok('dot: 12 cells, last is …', dot.length === 12 && dot.join('') === 'PI C0BB / H…');
  const seg = vfdEllipsize(cells, 12, true);
  ok('seg: 12 cells, last three are points', seg.length === 12 && seg.slice(9).every(c => c === '!.') && seg.slice(0, 9).join('') === 'PI C0BB /');
  ok('a line that fits is untouched', vfdEllipsize(Array.from('HORIZON'), 12, false).join('') === 'HORIZON');
}

// ── VTSBar wires it: no text-length rule, Reduce Motion honoured ──
{
  const src = readFileSync(new URL('../src/components/VTSBar.tsx', import.meta.url), 'utf8');
  ok('VTSBar decides by vtsTextOnly', /vtsTextOnly\(areaW, textOnly, sidesW, vfd \? cellW : VTS_PLAIN_CELL\)/.test(src));
  ok('VTSBar: no line-width (needW) in the side rule', !/needW/.test(src));
  ok('VTSBar: no "phone in portrait" winW < 600 rule', !/winW < 600/.test(src));
  ok('VTSBar: Reduce Motion read via useMotionEffects', /const motion = useMotionEffects\(\);/.test(src));
  ok('VTSBar: VFD strip held still under Reduce Motion', /still=\{!motion\}/.test(src) && /if \(still \|\| count <= n/.test(src));
  ok('VTSBar: plain strip ellipsizes under Reduce Motion', /ellipsizeMode="tail"/.test(src) && /if \(!motion\) \{ slide\.setValue\(0\); return; \}/.test(src));
  // the same component draws the SDR screen's strip
  const sdr = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
  const tef = readFileSync(new URL('../src/screens/TunerScreen.tsx', import.meta.url), 'utf8');
  ok('SDR + TEF screens both use VTSBar', /<VTSBar\b/.test(sdr) && /<VTSBar\b/.test(tef));
}

console.log(`${passes} passed, ${fails} failed`);
if (fails) process.exit(1);
