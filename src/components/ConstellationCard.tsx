/**
 * ★★ V12 beta98 THE CONSTELLATION CARD (app) — a PSK satellite decoder's symbol points and health, in the SATELLITE box
 * (docs/v12/CONSTELLATION.md; the server half vibe_constellation.h; the parser, words and drawing plan are shared with the
 * web client: services/constellation.ts — the web's twin is web/client/src/constellationCard.ts).
 *
 * ★ Cheap by construction: the frames come off the decoder socket into `constellationBus` (never React state of the
 *   screen — the SATELLITE box does not re-render 4 times a second); only this card re-renders, and it draws each layer
 *   of the persistence as ONE Skia Points primitive (the DabPanel lesson: never a node per point).
 * ★ Asks the server for frames only while it is OPEN and on screen (`visible`: the box open, not minimised, this
 *   decoder's area shown); otherwise {"on":false} and the server copies nothing.
 * ★ Standard font (a decoder box's dense text — feedback: the display font is for the main controls only); the chart
 *   colours are the decoder tokens' (plot / axis / dot / trace; the lights' meaning colours good / warn), so every chassis
 *   and transparency setting draws it in its own ink.
 */
import React, { useEffect, useMemo, useState } from 'react';
import { StyleSheet, Text, View, useWindowDimensions } from 'react-native';
import AsyncStorage from '@react-native-async-storage/async-storage';
import { Canvas, Circle, DashPathEffect, Path, Points, Rect, Skia } from '@shopify/react-native-skia';
import { DecoderKey, DECODER_FONT, useDecoderTokens } from './DecoderShell';
import {
  CONSTELLATION_HELP, CONSTELLATION_OPEN_KEY, ConstPersist, constCodeText, constFramesText, constModeText, constPixels,
  constShapeWords, constSnrText, constTargets, constVerdict, constellationBus, type ConstFrame,
} from '../services/constellation';

export interface ConstellationCardProps {
  /** On screen now (the box open and not minimised, this decoder's area shown) */
  visible: boolean;
  /** Ask the server for frames (on) or not — the screen passes it to its DecoderClient */
  onWant: (on: boolean) => void;
  /** the box is BIG (a little more room for the scatter) */
  big?: boolean;
}

export default function ConstellationCard({ visible, onWant, big }: ConstellationCardProps) {
  const tk = useDecoderTokens();
  const { width } = useWindowDimensions();
  const [open, setOpen] = useState(true);
  const [help, setHelp] = useState(false);
  const [frame, setFrame] = useState<ConstFrame | null>(null);
  const [hist, setHist] = useState<Array<number | null>>([]);
  const persist = useMemo(() => new ConstPersist(), []);
  useEffect(() => { void AsyncStorage.getItem(CONSTELLATION_OPEN_KEY).then((v) => { if (v === '0') setOpen(false); }).catch(() => {}); }, []);
  const want = visible && open;
  useEffect(() => { onWant(want); return () => { if (want) onWant(false); }; }, [want]);   // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => {
    if (!want) { persist.clear(); setFrame(null); return; }
    return constellationBus.on((f) => {
      persist.push(f.pts);
      if (f.health.hist.length) setHist(f.health.hist);
      setFrame(f);
    });
  }, [want, persist]);
  const toggle = () => { const v = !open; setOpen(v); void AsyncStorage.setItem(CONSTELLATION_OPEN_KEY, v ? '1' : '0').catch(() => {}); };
  if (!visible) return null;

  // ★ a phone: still side by side, smaller — the card must never push the decoder's own picture out of the box
  const S = big ? 160 : width < 420 ? 88 : 128;
  const h = frame?.health ?? null;
  const verdict = h ? constVerdict(h) : open ? 'waiting for the decoder…' : '';
  return (
    <View style={st.card} accessibilityLabel="The signal: the symbol points and how far down the decoder it gets">
      <View style={st.head}>
        <DecoderKey label="SIGNAL" active={open} onPress={toggle}
                    accessibilityLabel={open ? 'Hide the signal card (its frames stop)' : 'Show the signal card: the symbol points and the decoder\'s lights'}
                    accessibilityState={{ expanded: open }} />
        <Text style={[st.verdict, { color: tk.muted }]} numberOfLines={1}>{verdict}</Text>
        <DecoderKey label="?" active={help} onPress={() => setHelp((v) => !v)} accessibilityLabel="What this shows" accessibilityState={{ expanded: help }} />
      </View>
      {open && (
        <View style={st.body}>
          <Scatter frame={frame} persist={persist} size={S} />
          <View style={st.words}>
            {(
              <View style={st.lights}>
                {(h?.lights ?? []).map((l) => (
                  <View key={l.name} style={[st.light, { borderColor: tk.axis }]}
                        accessibilityLabel={`${l.name}: ${l.state === 2 ? 'locked' : l.state === 1 ? 'part of the way' : 'not yet'}`}>
                    <View style={[st.dot, { backgroundColor: l.state === 2 ? tk.good : l.state === 1 ? tk.warn : tk.axis }]} />
                    <Text style={[st.lightText, { color: tk.value }]}>{l.name}</Text>
                  </View>
                ))}
              </View>
            )}
            {/* ★★★ beta98 every line always there and one line long: a live readout never changes the panel's height */}
            <Text style={[st.line, { color: tk.value }]} numberOfLines={1}>{h ? constSnrText(h) : ' '}</Text>
            <Spark hist={hist} need={h?.need ?? null} width={width < 420 ? 140 : 170} />
            <Text style={[st.line, { color: tk.muted }]} numberOfLines={1}>{(h && constModeText(h)) || ' '}</Text>
            <Text style={[st.line, { color: tk.muted }]} numberOfLines={1}>{(h && constCodeText(h)) || ' '}</Text>
            <Text style={[st.line, { color: tk.muted }]} numberOfLines={1}>{h ? constFramesText(h) : ' '}</Text>
          </View>
        </View>
      )}
      {help && <Text style={[st.help, { color: tk.muted }]}>{CONSTELLATION_HELP}</Text>}
    </View>
  );
}

/** The scatter: the faint axes and target rings, then each persistence layer as ONE Points primitive. */
const Scatter = React.memo(function Scatter({ frame, persist, size }: { frame: ConstFrame | null; persist: ConstPersist; size: number }) {
  const tk = useDecoderTokens();
  const layers = useMemo(() => {
    if (!frame) return [];
    return persist.layers().map((L) => {
      const px = constPixels(L.pts, frame.scale, size), pts: { x: number; y: number }[] = [];
      for (let i = 0; i < px.length; i += 2) pts.push({ x: px[i], y: px[i + 1] });
      return { pts, alpha: L.alpha };
    });
  }, [frame, persist, size]);
  const targets = constTargets(frame?.clusters ?? 4, size);
  return (
    <Canvas style={{ width: size, height: size, borderRadius: 6 }}
            accessibilityLabel={frame ? `Constellation: ${constShapeWords(frame.pts, frame.clusters)} (${frame.clusters} expected)` : 'Constellation: no points yet'}>
      <Rect x={0} y={0} width={size} height={size} color={tk.plot} />
      <Rect x={size / 2 - 0.5} y={0} width={1} height={size} color={tk.axisFaint} />
      <Rect x={0} y={size / 2 - 0.5} width={size} height={1} color={tk.axisFaint} />
      {targets.map(([x, y], i) => (
        <Circle key={i} cx={x} cy={y} r={size * 0.07} style="stroke" strokeWidth={1} color={tk.axisStrong}>
          <DashPathEffect intervals={[3, 3]} />
        </Circle>
      ))}
      {layers.map((L, i) => (
        <Points key={i} points={L.pts} mode="points" style="stroke" strokeWidth={Math.max(2, size / 60)} strokeCap="round"
                color={tk.dot} opacity={L.alpha * 0.85} />
      ))}
    </Canvas>
  );
});

/** The SNR sparkline (the last minute, per second), the dashed line at what a decode needs. */
const Spark = React.memo(function Spark({ hist, need, width }: { hist: Array<number | null>; need: number | null; width: number }) {
  const tk = useDecoderTokens();
  const H = 24;
  const plan = useMemo(() => {
    let lo = 0, hi = 20;
    for (const v of hist) if (v != null) { lo = Math.min(lo, Math.floor(v)); hi = Math.max(hi, Math.ceil(v)); }
    const y = (v: number) => H - 1 - ((v - lo) / Math.max(1, hi - lo)) * (H - 2);
    let d = '', pen = false;
    hist.forEach((v, i) => {
      if (v == null) { pen = false; return; }
      const x = hist.length <= 1 ? width - 1 : (i / (hist.length - 1)) * (width - 1);
      d += `${pen ? 'L' : 'M'}${x.toFixed(1)} ${y(v).toFixed(1)}`; pen = true;
    });
    return { path: d ? Skia.Path.MakeFromSVGString(d) : null, needY: need != null ? y(need) : null };
  }, [hist, need, width]);
  return (
    <Canvas style={{ width, height: H, marginVertical: 2 }} accessibilityLabel="The signal over the last minute">
      {plan.needY != null && (
        <Rect x={0} y={plan.needY} width={width} height={1} color={tk.axis} />
      )}
      {!!plan.path && <Path path={plan.path} style="stroke" strokeWidth={1.6} color={tk.trace} />}
    </Canvas>
  );
});

const st = StyleSheet.create({
  card: { marginTop: 6 },
  head: { flexDirection: 'row', alignItems: 'center', gap: 6 },
  verdict: { flex: 1, fontFamily: DECODER_FONT, fontSize: 12 },
  body: { flexDirection: 'row', gap: 10, marginTop: 4, alignItems: 'flex-start' },
  words: { flex: 1, minWidth: 0 },
  lights: { flexDirection: 'row', flexWrap: 'wrap', gap: 4, marginBottom: 3, minHeight: 40 },   // ★ room for two rows always
  light: { flexDirection: 'row', alignItems: 'center', gap: 4, borderWidth: StyleSheet.hairlineWidth, borderRadius: 5, paddingHorizontal: 5, paddingVertical: 1 },
  dot: { width: 8, height: 8, borderRadius: 4 },
  lightText: { fontFamily: DECODER_FONT, fontSize: 10, letterSpacing: 0.5 },
  line: { fontFamily: DECODER_FONT, fontSize: 11, lineHeight: 15, fontVariant: ['tabular-nums'] },
  help: { fontFamily: DECODER_FONT, fontSize: 12, lineHeight: 16, marginTop: 4 },
});
