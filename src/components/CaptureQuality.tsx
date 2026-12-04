/**
 * CaptureQuality — beta98 (Stuart 2026-11-28): WAS IT THE SIGNAL OR US? A gallery item's SNR + capture health in the app,
 * drawn as the web client draws it (web/client/src/captureQualityDom.ts). The rules — the record, colours, words, strip
 * runs, the graph — are src/utils/captureQuality.ts, shared, so the two say the same thing.
 *
 *  · CaptureChipInline — the LIST row's chip inside its title Text: THE SNR chip's colours (snrColour.ts) + the ⚠ "ours".
 *  · CaptureVerdict    — the open item's line (chip, ⚠, words) and a DETAILS key: the figures and the SNR over time.
 *  · CaptureStrip      — the strip down the LEFT of a picture, `height` px tall (the picture's own drawn height), runs placed
 *                        in fractions of it so it lines up line for line; striped where WE lost capture; a tap names the
 *                        lines under the finger.
 * ★ Decoder-box text sizes: the standard decoder font (feedback_display_font_everywhere), never the display font.
 */
import React, { useMemo, useState } from 'react';
import { Pressable, StyleSheet, Text, TouchableOpacity, View } from 'react-native';
import Svg, { Defs, Line, Pattern, Polygon, Polyline, Rect } from 'react-native-svg';
import { DECODER_FONT } from './DecoderShell';
import { ACT_RADAR, ACT_TRACK, CAPTURE_HELP, actRuns, actWords, captureChip, captureDetail, captureVerdict, graphGeometry, stripAt,
         stripCellWords, stripRuns, type CaptureQuality } from '../utils/captureQuality';

export const OURS_BADGE = { bg: '#111111', fg: '#ffd23f' };

/** Inside a Text (the list row's title line): " 17 dB " on its colour and " ⚠ " — nothing without a record. */
export function CaptureChipInline({ q, size = 11 }: { q: CaptureQuality | null; size?: number }) {
  const c = captureChip(q);
  if (!c) return null;
  return (
    <>
      <Text>{'  '}</Text>
      {!!c.snr && (
        <Text accessibilityLabel={c.snr.title} style={[st.inline, { fontSize: size, backgroundColor: c.snr.bg, color: c.snr.fg }]}>{` ${c.snr.text} `}</Text>
      )}
      {c.ours && (
        <Text accessibilityLabel={c.oursTitle} style={[st.inline, { fontSize: size, backgroundColor: OURS_BADGE.bg, color: OURS_BADGE.fg }]}>{' ⚠ '}</Text>
      )}
    </>
  );
}

/** The open item's verdict and its DETAILS (the figures, the graph, what the colours mean). */
export function CaptureVerdict({ q, origin, originStyle, color, dim, keyStyle, keyText, width }:
  { q: CaptureQuality | null; origin?: string; originStyle?: any; color: string; dim: string; keyStyle: any; keyText: any; width: number }) {
  const [more, setMore] = useState(false);
  // ★★ (Stuart 11-28) the ORIGIN badge always — beside the chip when measured, alone when the item has no record
  if (!q) return origin ? <View style={st.verdict}><Text style={originStyle}>{origin}</Text></View> : null;
  const c = captureChip(q);
  const gw = Math.max(160, Math.min(520, Math.round(width)));
  const g = more ? graphGeometry(q, gw, 64) : null;
  return (
    <View style={st.verdict}>
      <View style={st.vRow}>
        <Text style={[st.vWords, { color }]}>
          {!!origin && <Text style={originStyle}>{`${origin}  `}</Text>}
          {!!c?.snr && <Text accessibilityLabel={c.snr.title} style={[st.inline, { fontSize: 13, backgroundColor: c.snr.bg, color: c.snr.fg }]}>{` ${c.snr.text} `}</Text>}
          {!!c?.ours && <Text accessibilityLabel={c.oursTitle} style={[st.inline, { fontSize: 13, backgroundColor: OURS_BADGE.bg, color: OURS_BADGE.fg }]}>{' ⚠ '}</Text>}
          {`${c ? '  ' : ''}${captureVerdict(q)}`}
        </Text>
        <TouchableOpacity onPress={() => setMore((v) => !v)} style={[keyStyle, st.moreKey]} accessibilityRole="button"
                          accessibilityState={{ expanded: more }} accessibilityLabel={more ? 'Hide the capture details' : 'Show the capture details: SNR, when, lines, what was lost'}>
          <Text style={keyText}>{more ? 'LESS' : 'DETAILS'}</Text>
        </TouchableOpacity>
      </View>
      {more && (
        <View>
          {captureDetail(q).map((l, i) => <Text key={i} style={[st.detail, { color }]}>{l}</Text>)}
          {!!g && (
            <Svg width={gw} height={64} style={st.graph} accessibilityLabel="SNR over the time it was received: the line is the mean, the band the lowest to highest; shaded where capture was lost on our side">
              {g.lost.map(([a, b], i) => <Rect key={`l${i}`} x={a} y={0} width={Math.max(1, b - a)} height={64} fill="rgba(229,72,77,0.28)" />)}
              {g.edges.map((e, i) => <Line key={`e${i}`} x1={0} x2={gw} y1={e.y} y2={e.y} stroke={e.colour} strokeWidth={1} strokeDasharray="3 3" opacity={0.8} />)}
              {!!g.band && <Polygon points={g.band} fill="rgba(232,232,232,0.18)" />}
              {!!g.line && <Polyline points={g.line} fill="none" stroke="#e8e8e8" strokeWidth={1.5} />}
            </Svg>
          )}
          <Text style={[st.detail, { color: dim }]}>{CAPTURE_HELP}</Text>
        </View>
      )}
    </View>
  );
}

/** The strip beside a picture drawn `height` px tall. Nothing without a strip. */
export function CaptureStrip({ q, height, onPick, width = 8 }: { q: CaptureQuality | null; height: number; onPick?: (words: string) => void; width?: number }) {
  const runs = useMemo(() => stripRuns(q), [q]);
  if (!q || !runs.length || !(height > 0)) return null;
  const bad = runs.filter((r) => r.lost).length;
  return (
    <Pressable onPress={(e) => { const at = stripAt(q, e.nativeEvent.locationY / height); if (at && onPick) onPick(stripCellWords(q, at)); }}
               accessibilityRole="image" style={[st.strip, { width, height }]}
               accessibilityLabel={`SNR strip, line by line: ${runs.length} section${runs.length === 1 ? '' : 's'}${bad ? `, ${bad} where capture was lost on our side (striped)` : ''}`}>
      <Svg width={width} height={height}>
        <Defs>
          <Pattern id="capOurs" patternUnits="userSpaceOnUse" width={6} height={6} patternTransform="rotate(45)">
            <Rect x={0} y={0} width={3} height={6} fill="#000000" />
          </Pattern>
        </Defs>
        {runs.map((r, i) => (
          <React.Fragment key={i}>
            <Rect x={0} y={r.top * height} width={width} height={Math.max(0.5, r.height * height)} fill={r.colour} />
            {r.lost && <Rect x={0} y={r.top * height} width={width} height={Math.max(3, r.height * height)} fill="url(#capOurs)" />}
          </React.Fragment>
        ))}
      </Svg>
    </Pressable>
  );
}

/** ★★ b101 THE ACTIVITY BAR beside the strip (`left` px in): where the radar canceller (violet, left half) and, on an OLDER
 *  item, the since-removed tracking filter (teal, right half) were active, line by line; a tap names the lines. No record of it: nothing. */
export function CaptureActivity({ q, height, left = 10, width = 4, onPick }: { q: CaptureQuality | null; height: number; left?: number; width?: number; onPick?: (words: string) => void }) {
  const runs = useMemo(() => actRuns(q), [q]);
  if (!q || !runs.length || !(height > 0)) return null;
  return (
    <Pressable onPress={(e) => { if (onPick) onPick(actWords(q, e.nativeEvent.locationY / height)); }}
               accessibilityRole="image" style={[st.act, { left, width, height }]}
               accessibilityLabel={`Interference clean-up, line by line: active in ${runs.length} section${runs.length === 1 ? '' : 's'} (violet the radar canceller, teal the tracking filter on older pictures)`}>
      <Svg width={width} height={height}>
        {runs.map((r, i) => (
          <React.Fragment key={i}>
            {r.radar && <Rect x={0} y={r.top * height} width={width / 2} height={Math.max(2, r.height * height)} fill={ACT_RADAR} />}
            {r.track && <Rect x={width / 2} y={r.top * height} width={width / 2} height={Math.max(2, r.height * height)} fill={ACT_TRACK} />}
          </React.Fragment>
        ))}
      </Svg>
    </Pressable>
  );
}
/** Does this record have an activity bar to draw? (The picture's box makes room for it.) */
export const captureHasActivity = (q: CaptureQuality | null | undefined) => actRuns(q).length > 0;

const st = StyleSheet.create({
  act: { position: 'absolute', top: 0, borderRadius: 1, overflow: 'hidden', backgroundColor: 'rgba(128,128,128,0.25)' },
  inline: { fontFamily: DECODER_FONT, fontWeight: '700' },
  verdict: { marginBottom: 8 },
  vRow: { flexDirection: 'row', alignItems: 'center', flexWrap: 'wrap' },
  vWords: { fontFamily: DECODER_FONT, fontSize: 13, flexShrink: 1, flexGrow: 1, marginRight: 6 },
  moreKey: { marginBottom: 0, paddingVertical: 4 },
  detail: { fontFamily: DECODER_FONT, fontSize: 12, marginTop: 3 },
  graph: { marginTop: 6, backgroundColor: 'rgba(0,0,0,0.25)', borderRadius: 4 },
  strip: { position: 'absolute', left: 0, top: 0, borderRadius: 2, overflow: 'hidden', backgroundColor: '#5a5a5a' },
});
