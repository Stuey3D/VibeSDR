/**
 * The signal bar's OVERLOAD EDGE (src/constants/sigBar.ts, Stuart 12-02): the hard red edge is where the RAW channel
 * level reaches the radio's own dBFS figure (sig.ovlDbfs), placed on the bar through the SAME calibration as the reading
 * (sig.cal, + the app's visual trim) — so it moves with the gain. No figure → the fixed S9+40 edge, exactly as before.
 *
 * Run: npx tsx scripts/test_sigBarOvl.ts   (run-tests.sh does)
 */
import {
  ovlEdgeDb, zonesWithEdge, sigBarStops, sigBarCss, sScaleNorm, appBarStops, snrOvlEdge, sigBarAdcOvlStops,
  SIG_BAR_ZONES_DB, SIG_BAR_COLOURS, SIG_BAR_ADC_OVL_HOLD_MS, SIG_OVL_WORD,
} from '../src/constants/sigBar.ts';
import { SEG_READ_CELLS, SEG_READ_OVER, segReadingCells } from '../src/constants/segField.ts';
import { DOT_READ_CELLS, DOT_READ_OVER, dotReadingCells } from '../src/constants/dotField.ts';
import { S9_DB } from '../src/constants/meters.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { if (c) pass++; else { fail++; console.log('FAIL', what); } };
const near = (a: number, b: number, eps = 1e-6) => Math.abs(a - b) <= eps;
/** The hard edge's position: the first doubled stop whose colour changes to overload red. */
const edgePos = (st: { colors: string[]; positions: number[] }) => {
  for (let i = 1; i < st.colors.length; i++)
    if (st.colors[i] === SIG_BAR_COLOURS[4] && st.colors[i - 1] !== SIG_BAR_COLOURS[4] && st.positions[i] === st.positions[i - 1])
      return st.positions[i];
  return NaN;
};

// ── 1. the edge EQUALS the raw −20 dBFS point, through the reading's own calibration ──
{
  // An RSP: cal = 27 − system gain 25.6 = 1.4. Raw −20 is displayed at −18.6, so that is where the edge must sit.
  const cal = 1.4;
  const e = ovlEdgeDb(-20, cal)!;
  ok(near(e, -18.5, 0.51), `RSP edge −20 + 1.4 → ${e}`);
  const st = sigBarStops(sScaleNorm, zonesWithEdge(SIG_BAR_ZONES_DB, e));
  ok(near(edgePos(st), sScaleNorm(e)), 'web: the edge is drawn at the position of the raw −20 point as the reading maps it');
  // A raw reading AT the edge fills the bar exactly to the edge: the same map, the same calibration.
  ok(near(sScaleNorm(-20 + cal), sScaleNorm(-18.6)), 'a reading at raw −20 sits where the edge is (pre-rounding)');
  ok(Math.abs(sScaleNorm(-20 + cal) - edgePos(st)) < 0.003, 'reading at the edge ≈ edge position (0.5 dB rounding)');
}

// ── 2. the edge MOVES WITH GAIN (cal = K − gain): less gain → the edge further right (more green) ──
{
  const K = -1;   // RTL
  const pos = [0, 13, 30, 49.6].map(g => edgePos(sigBarStops(sScaleNorm, zonesWithEdge(SIG_BAR_ZONES_DB, ovlEdgeDb(-6, K - g)))));
  // gain 0 → edge at −7 dB calibrated: past +60 (−13), in the bar's last few per cent (the S scale runs on to 0 dB)
  ok(pos[0] > 0.95 && pos[0] > pos[1], `RTL gain 0: edge right at the top (${pos[0]})`);
  // and past the very top (an edge above 0 dB calibrated) it is not drawn at all — green to the end
  ok(Number.isNaN(edgePos(sigBarStops(sScaleNorm, zonesWithEdge(SIG_BAR_ZONES_DB, 3)))), 'edge past the top: not drawn');
  ok(pos[1] > pos[2] && pos[2] > pos[3], `RTL: the edge moves left as gain rises ${pos.map(p => p.toFixed(3)).join(' ')}`);
  // and a 1 dB gain step moves the calibrated edge by 1 dB
  ok(near(ovlEdgeDb(-6, K - 20)! - ovlEdgeDb(-6, K - 21)!, 1), '1 dB more gain = edge 1 dB lower');
}

// ── 3. no figure → the fixed S9+40 edge, exactly as before (other server types, older VibeServers) ──
{
  ok(ovlEdgeDb(undefined, 5) === undefined && ovlEdgeDb(NaN, 5) === undefined && ovlEdgeDb(null, 5) === undefined, 'no figure → undefined');
  ok(zonesWithEdge(SIG_BAR_ZONES_DB, undefined) === SIG_BAR_ZONES_DB, 'zones untouched without an edge');
  ok(sigBarCss(sScaleNorm) === sigBarCss(sScaleNorm, zonesWithEdge(SIG_BAR_ZONES_DB, undefined)), 'CSS identical without an edge');
  ok(near(edgePos(sigBarStops(sScaleNorm)), sScaleNorm(S9_DB + 40)), 'default edge = S9+40');
  for (const m of ['dbf'] as const)
    ok(JSON.stringify(appBarStops(m)) === JSON.stringify(appBarStops(m, SIG_BAR_COLOURS, -60)), `app '${m}' ignores an edge (safe defaults)`);
  ok(JSON.stringify(appBarStops('level')) === JSON.stringify(appBarStops('level', SIG_BAR_COLOURS, undefined)), "app 'level' unchanged without an edge");
  // ★★★ b101 the app's level bar IS the web's bar: the same stops, the fixed S9+40 edge on it
  ok(JSON.stringify(appBarStops('level')) === JSON.stringify(sigBarStops(sScaleNorm)), "app 'level' = the web's S-scale stops");
  ok(near(edgePos(appBarStops('level')), sScaleNorm(S9_DB + 40)), "app 'level': the fixed S9+40 edge is drawn, where the web draws it");
}

// ── 4. the app's level map (b101: the S scale): the edge at raw + trim + cal ──
{
  const vg = 3 - 33;    // trim 3, cal −33 (an RSP at 60 dB of system gain, HF)
  const e = ovlEdgeDb(-20, vg)!;
  const st = appBarStops('level', SIG_BAR_COLOURS, e);
  ok(near(edgePos(st), sScaleNorm(e)), "app 'level': edge at sScaleNorm(raw −20 + trim + cal)");
  ok(edgePos(appBarStops('level', SIG_BAR_COLOURS, ovlEdgeDb(-20, 1.4))) > 0.9, "app 'level': an RSP edge at −18.5 now lands inside the bar (S9+54)");
  ok(Number.isNaN(edgePos(appBarStops('level', SIG_BAR_COLOURS, ovlEdgeDb(-6, 4)))), "app 'level': an edge past −3 (its top) is not drawn");
}

// ── 5. the app's SNR map: the SNR at which the channel reaches the raw edge ──
{
  // chan −60 raw, SNR 30 → noise −90; the raw −20 edge is reached at SNR 70 → past the SNR bar's 55 top: not drawn
  ok(snrOvlEdge(-20, -60, 30) === 70, 'SNR edge = snr + ovl − chan');
  ok(Number.isNaN(edgePos(appBarStops('snr', SIG_BAR_COLOURS, 70))), 'SNR 70 edge past the top → not drawn');
  const e = snrOvlEdge(-20, -40, 20)!;   // noise −60 → edge at SNR 40, inside the bar
  ok(e === 40 && edgePos(appBarStops('snr', SIG_BAR_COLOURS, e)) > 0.8, `SNR edge 40 dB inside the bar (${e})`);
  ok(snrOvlEdge(undefined, -40, 20) === undefined && snrOvlEdge(-20, NaN, 20) === undefined, 'SNR edge needs ovl + chan + snr');
}

// ── 6. an edge BELOW S9 (very high gain) cuts the green short honestly; stops stay well-formed ──
{
  const e = S9_DB - 12;   // S7
  const st = sigBarStops(sScaleNorm, zonesWithEdge(SIG_BAR_ZONES_DB, e));
  ok(st.colors.length === st.positions.length, 'colours and positions the same length');
  ok(st.positions.every((p, i) => i === 0 || p >= st.positions[i - 1]), 'positions non-decreasing');
  ok(near(edgePos(st), sScaleNorm(e)), 'edge at S7 where it belongs, not pushed to S9');
  ok(!st.colors.includes(SIG_BAR_COLOURS[3]), 'no full green before an S7 edge');
}

// ── 7. the converter's own overload: a solid overload-red fill, held ~1 s ──
{
  const st = sigBarAdcOvlStops();
  ok(st.colors.every(c => c === SIG_BAR_COLOURS[4]) && st.positions.length === st.colors.length, 'ADC overload = solid overload red');
  ok(SIG_BAR_ADC_OVL_HOLD_MS >= 800 && SIG_BAR_ADC_OVL_HOLD_MS <= 1500, 'hold ≈ 1 s');
}

// ── ★★★ b101 THE WORD WHERE THERE IS NO BAR (LED VU / ANALOGUE — Stuart 12-02): "OVER" in the readout's FIXED cells ──
{
  ok(SIG_OVL_WORD === 'OVER', 'the word is OVER (fits every face: the VFD readout is sized for S9+99)');
  ok(SEG_READ_OVER.length === SEG_READ_CELLS, 'VCR: OVER fills exactly the six fixed cells (no cell added)');
  ok(SEG_READ_OVER.join('') === SIG_OVL_WORD, 'VCR: the cells spell OVER');
  // right-aligned like the numbers: "S9+99" ends in the last cell, and so does OVER
  const s999 = segReadingCells('S9+99', 'smeter').cells;
  ok(s999[SEG_READ_CELLS - 1] !== '' && SEG_READ_OVER[SEG_READ_CELLS - 1] === 'R', 'VCR: OVER ends where S9+99 ends');
  ok(SEG_READ_OVER.filter(c => c !== '').length <= s999.filter(c => c !== '').length, 'VCR: no wider than S9+99');
  ok(DOT_READ_OVER.length === DOT_READ_CELLS, 'DOT: OVER fills exactly the ten fixed cells');
  ok(DOT_READ_OVER.join('') === SIG_OVL_WORD, 'DOT: the cells spell OVER');
  const d999 = dotReadingCells('S9+99', 'smeter').cells;
  ok(d999[4] !== '' && DOT_READ_OVER[4] === 'R' && DOT_READ_OVER.slice(5).every(c => c === ''),
     'DOT: OVER right-aligned in the value cells (0…4) like S9+99, the unit cells dark');
}

console.log(`test_sigBarOvl: ${pass} passed, ${fail} failed`);
if (fail) process.exit(1);
