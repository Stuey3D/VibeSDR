/**
 * PopCardView.tsx — ★★ 12-15 the spot / HFDL maps' popup (the page's Leaflet popup: a spot's, an APRS station's, a mesh node's,
 * a beacon's, an aircraft's, a ground station's — spotFeatures.ts / hfdlFeatures.ts PopCard), drawn in the room MapChrome
 * gives the cards (__cardsArea: below the top corners, clear of the chips and the LIST — never mid-screen on a phone, never
 * under the notch or the home indicator). On a wide map (≥ 700 × 500) it opens beside what was tapped and rides the camera
 * with it, as the track maps' card does (NativeTrackMap itemCardView); narrow, it sits in the top-right of that room.
 */
import React, { useRef, useState } from 'react';
import { Platform, Pressable, ScrollView, StyleSheet, Text, View } from 'react-native';
import type { PopCard } from '../../mapkit/spotFeatures';

export interface CardArea { t: number; r: number; b: number; l: number }

export default function PopCardView(p: { card: PopCard; at: { x: number; y: number } | null; area: CardArea; w: number; h: number;
  onKey?: (id: string) => void; onClose: () => void; theme?: { bg: string; border: string } }) {
  const { card, area, w: W, h: H } = p;
  const hRef = useRef(140);
  const [, bump] = useState(0);
  const cw = Math.max(160, Math.min(card.table ? 300 : 280, W - area.r - area.l)), maxH = Math.max(110, H - area.t - area.b);
  let pos: { top: number; right: number } = { top: area.t, right: area.r };
  if (p.at && W >= 700 && H >= 500) {
    const lo = area.l, hi = W - area.r - cw, GAPX = 22;
    let x = p.at.x + GAPX;
    if (x > hi) x = p.at.x - GAPX - cw;
    x = Math.max(lo, Math.min(hi, x));
    const h = Math.min(maxH, hRef.current);
    const y = Math.max(area.t, Math.min(H - area.b - h, p.at.y - 28));
    pos = { top: y, right: W - x - cw };
  }
  const words = [card.title, card.sub, ...card.lines.map((l) => l.t), ...(card.table ?? []).map((r) => r[0] + ' ' + r[1])].filter(Boolean).join('. ');
  return (
    <View onLayout={(e) => { const h = e.nativeEvent.layout.height; if (h > 0 && Math.abs(h - hRef.current) > 1) { hRef.current = h; bump((x) => x + 1); } }}
      style={[st.card, p.theme && { backgroundColor: p.theme.bg, borderColor: p.theme.border }, { top: pos.top, right: pos.right, width: cw, maxHeight: maxH }]} accessibilityLabel={words}>
      <ScrollView contentContainerStyle={st.sc} bounces={false} automaticallyAdjustContentInsets={false} contentInsetAdjustmentBehavior="never">
        <Text style={[st.title, { color: card.titleColour, fontSize: card.titleSize ?? 15 }]} numberOfLines={2}>{card.title}</Text>
        {!!card.sub && <Text style={[st.line, { color: card.ink, opacity: 0.7 }]}>{card.sub}</Text>}
        {card.lines.map((l, i) => (
          <Text key={i} style={[st.line, { color: l.colour ?? card.ink, fontSize: l.size ?? 12, opacity: l.a ?? 1 }]}>{l.t}</Text>
        ))}
        {!!card.table?.length && (
          <View style={st.tbl}>
            {card.table.map((r, i) => (
              <View key={i} style={st.tr}>
                <Text style={[st.tk, { color: card.ink }]}>{r[0]}</Text>
                <Text style={[st.tv, { color: r[2] ?? card.ink }]}>{r[1]}</Text>
              </View>
            ))}
          </View>
        )}
        {!!card.keys?.length && (
          <View style={st.keys}>
            {card.keys.map((k) => (
              <Text key={k.id} accessibilityRole="button" accessibilityState={{ selected: !!k.on }} onPress={() => p.onKey?.(k.id)}
                style={[st.key, k.on && st.keyOn]}>{k.label}</Text>
            ))}
          </View>
        )}
      </ScrollView>
      <Pressable onPress={p.onClose} style={st.x} hitSlop={4} accessibilityRole="button" accessibilityLabel="Close">
        <Text style={st.xt}>{'×'}</Text>
      </Pressable>
    </View>
  );
}

const MONO = Platform.select({ ios: 'Menlo', android: 'monospace', default: 'monospace' });
const st = StyleSheet.create({
  card: { position: 'absolute', backgroundColor: 'rgba(8,14,10,0.94)', borderWidth: 1, borderColor: 'rgba(80,200,80,0.35)', borderRadius: 8, overflow: 'hidden',
          shadowColor: '#000', shadowOpacity: 0.5, shadowRadius: 12, shadowOffset: { width: 0, height: 6 }, elevation: 8 },
  sc: { paddingVertical: 10, paddingLeft: 12, paddingRight: 40 },
  title: { fontFamily: MONO, fontWeight: '600', letterSpacing: 1 },
  line: { fontFamily: MONO, marginTop: 3 },
  tbl: { marginTop: 6 },
  tr: { flexDirection: 'row', paddingVertical: 2 },
  tk: { fontFamily: MONO, fontSize: 12, opacity: 0.6, width: 74 },
  tv: { fontFamily: MONO, fontSize: 12, flex: 1 },
  keys: { flexDirection: 'row', flexWrap: 'wrap', marginTop: 8 },
  key: { marginRight: 8, marginTop: 2, backgroundColor: 'rgba(30,60,34,0.9)', color: 'rgba(130,245,130,1)', borderWidth: 1, borderColor: 'rgba(130,245,130,0.5)', borderRadius: 5,
         fontFamily: MONO, fontWeight: '600', fontSize: 13, letterSpacing: 1, paddingVertical: 6, paddingHorizontal: 10, overflow: 'hidden' },
  keyOn: { backgroundColor: 'rgba(130,245,130,1)', color: '#08110a' },
  x: { position: 'absolute', top: 0, right: 0, minWidth: 40, minHeight: 40, alignItems: 'center', justifyContent: 'center' },
  xt: { color: '#9fb0c2', fontSize: 20, lineHeight: 22 },
});
