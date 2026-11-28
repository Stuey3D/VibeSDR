/**
 * ★★ V12 beta98 THE PASS RECORD in the gallery viewer (app) — a satellite pass's signal timeline and its constellation
 * snapshots (vibe_constellation.h PassRecord → services/constellation.ts parsePassRecord; the web draws the same:
 * web/client/src/passRecordDom.ts). Above a METEOR picture whose pass has a record ("hl"), and above the short report a
 * pass with NO picture leaves — so a failed pass shows why. Skia: one canvas for the timeline (a path + one rect a run),
 * one per snapshot (one Points primitive).
 */
import React, { useMemo } from 'react';
import { StyleSheet, Text, View } from 'react-native';
import { Canvas, Circle, DashPathEffect, Path, Points, Rect, Skia } from '@shopify/react-native-skia';
import { DECODER_FONT, useDecoderTokens } from './DecoderShell';
import { PASS_STAGES, constPixels, constTargets, passRuns, passSnapCaption, passSummaryText, type PassRecord } from '../services/constellation';

const STAGE_INK = ['#8fb3ff', '#c99bff', '#ffd166', '#5fd38a'];

export default function PassRecordView({ rec, width }: { rec: PassRecord; width: number }) {
  const tk = useDecoderTokens();
  const W = Math.max(200, Math.min(width, 720)), H = 118;
  const plan = useMemo(() => {
    const lanes = PASS_STAGES.length, laneH = 7, top = H - lanes * (laneH + 2) - 2;
    let lo = 0, hi = 15;
    for (const v of rec.snr) if (v != null) { lo = Math.min(lo, Math.floor(v)); hi = Math.max(hi, Math.ceil(v)); }
    const x = (s: number) => (s / Math.max(1, rec.secs - 1)) * (W - 1);
    const y = (v: number) => top - 3 - ((v - lo) / Math.max(1, hi - lo)) * (top - 8);
    let d = '', pen = false;
    rec.snr.forEach((v, i) => { if (v == null) { pen = false; return; } d += `${pen ? 'L' : 'M'}${x(i).toFixed(1)} ${y(v).toFixed(1)}`; pen = true; });
    const runs = PASS_STAGES.map((s, k) => ({ y: top + k * (laneH + 2), h: laneH, ink: STAGE_INK[k], runs: passRuns(rec.flags, s.bit).map(([a, b]) => [x(a), Math.max(2, x(b) - x(a))]) }));
    return { path: d ? Skia.Path.MakeFromSVGString(d) : null, needY: rec.need != null ? y(rec.need) : null, runs, top, lo, hi, snapX: rec.snaps.map((s) => x(s.t)) };
  }, [rec, W]);
  return (
    <View style={st.wrap} accessibilityLabel={`The pass record: ${passSummaryText(rec)}`}>
      <Text style={[st.sum, { color: tk.muted }]}>{passSummaryText(rec) + (rec.verdict ? ` · ${rec.verdict}` : '')}</Text>
      <Canvas style={{ width: W, height: H, borderRadius: 6 }}>
        <Rect x={0} y={0} width={W} height={H} color={tk.plot} />
        {plan.needY != null && <Rect x={0} y={plan.needY} width={W} height={1} color={tk.axisStrong} />}
        {!!plan.path && <Path path={plan.path} style="stroke" strokeWidth={1.6} color={tk.trace} />}
        {plan.snapX.map((sx, i) => <Rect key={`s${i}`} x={sx} y={0} width={1} height={plan.top} color={tk.axis} />)}
        {plan.runs.map((r, k) => (
          <React.Fragment key={k}>
            <Rect x={0} y={r.y} width={W} height={r.h} color={tk.axisFaint} />
            {r.runs.map(([rx, rw], i) => <Rect key={i} x={rx} y={r.y} width={rw} height={r.h} color={r.ink} />)}
          </React.Fragment>
        ))}
      </Canvas>
      <View style={st.key}>
        <Text style={[st.keyText, { color: tk.trace }]}>— SNR {plan.lo}…{plan.hi} dB</Text>
        {rec.need != null && <Text style={[st.keyText, { color: tk.muted }]}>· line = needed</Text>}
        {PASS_STAGES.map((s, k) => <Text key={s.name} style={[st.keyText, { color: STAGE_INK[k] }]}>■ {s.name}</Text>)}
      </View>
      <View style={st.snaps}>
        {rec.snaps.map((sn, i) => <Snap key={i} rec={rec} i={i} />)}
      </View>
    </View>
  );
}

function Snap({ rec, i }: { rec: PassRecord; i: number }) {
  const tk = useDecoderTokens();
  const S = 132, sn = rec.snaps[i];
  const pts = useMemo(() => {
    const px = constPixels(sn.pts, rec.scale, S), out: { x: number; y: number }[] = [];
    for (let k = 0; k < px.length; k += 2) out.push({ x: px[k], y: px[k + 1] });
    return out;
  }, [sn, rec.scale]);
  return (
    <View style={st.snap}>
      <Canvas style={{ width: S, height: S, borderRadius: 6 }} accessibilityLabel={`Constellation ${sn.why === 'peak' ? 'at the best signal' : 'mid-pass'}`}>
        <Rect x={0} y={0} width={S} height={S} color={tk.plot} />
        <Rect x={S / 2 - 0.5} y={0} width={1} height={S} color={tk.axisFaint} />
        <Rect x={0} y={S / 2 - 0.5} width={S} height={1} color={tk.axisFaint} />
        {constTargets(rec.clusters, S).map(([x, y], k) => (
          <Circle key={k} cx={x} cy={y} r={S * 0.07} style="stroke" strokeWidth={1} color={tk.axisStrong}><DashPathEffect intervals={[3, 3]} /></Circle>
        ))}
        <Points points={pts} mode="points" style="stroke" strokeWidth={2.2} strokeCap="round" color={tk.dot} opacity={0.75} />
      </Canvas>
      <Text style={[st.cap, { color: tk.muted }]}>{passSnapCaption(sn, rec)}</Text>
    </View>
  );
}

const st = StyleSheet.create({
  wrap: { marginVertical: 6 },
  sum: { fontFamily: DECODER_FONT, fontSize: 12, lineHeight: 16, marginBottom: 4 },
  key: { flexDirection: 'row', flexWrap: 'wrap', gap: 8, marginTop: 3, marginBottom: 6 },
  keyText: { fontFamily: DECODER_FONT, fontSize: 11 },
  snaps: { flexDirection: 'row', flexWrap: 'wrap', gap: 10 },
  snap: { alignItems: 'center', maxWidth: 150 },
  cap: { fontFamily: DECODER_FONT, fontSize: 11, textAlign: 'center', marginTop: 2 },
});
