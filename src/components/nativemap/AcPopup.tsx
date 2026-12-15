/* ══════════════════════════════════════════════════════════════════════════════════════════════════════════════════
 * AcPopup — THE AIRCRAFT CARD on the native AIR & SEA map: adsblayer's popup (cardHtml + its .vsadsb-pop CSS, the dark
 * theme) drawn natively, anchored to the aircraft by MapLibre's own popup rule (popupPlace). The amber card, the hex
 * beside the callsign, the identity block, the rows, the look-it-up links and the Mictronics / VRS credits — the same
 * words as the WebView's (acCardModel reads them from the layer's own helpers). Links open in the phone's browser, as
 * the WebView hands every http(s) tap to it. The fold key (–/+) folds it to its name; × closes it.
 * Not carried: the Planespotters photo (the page's own fetch per card).
 * ══════════════════════════════════════════════════════════════════════════════════════════════════════════════════ */
import React, { useState } from 'react';
import { Image, Linking, Platform, Pressable, ScrollView, StyleSheet, Text, View, useWindowDimensions } from 'react-native';
import { AC_CREDIT, adsb, popupPlace, type AcCardModel, type PopAnchor } from '../../mapkit/airSeaFeatures';

// ★ adsblayer THEME.dark — read from the layer, never a copy
const T = (): { bg: string; ink: string; hi: string; border: string } => adsb().shared.THEME.dark;
const MONO = Platform.select({ ios: 'Menlo', android: 'monospace', default: 'monospace' });
const TIP = 10;      // MapLibre's .maplibregl-popup-tip: a 10 px border triangle
const CHAR = 0.6;    // Menlo's advance, em — the key column is as wide as its longest key (an HTML table's auto width)

export default function AcPopup(p: {
  model: AcCardModel; at: { x: number; y: number } | null; mapW: number; mapH: number;
  folded: boolean; onFold: () => void; onClose: () => void;
  /** ★★★ 12-15 the room MapChrome gives the cards (itemCardRoom: clear of the chips, the LIST and the bars) — the card rides
   *  its aircraft but never leaves it; past its edge it slides along it (its tip then points from the edge) */
  area?: { t: number; r: number; b: number; l: number };
}) {
  const { height: winH } = useWindowDimensions();
  const [size, setSize] = useState<{ w: number; h: number } | null>(null);
  if (!p.at) return null;
  const t = T(), m = p.model;
  const ink = (a: number) => `rgba(${t.ink},${a})`, hi = (a: number) => `rgba(${t.hi},${a})`, bg = `rgba(${t.bg},0.96)`;
  const place0 = size ? popupPlace(p.at, size.w, size.h + TIP, p.mapW, p.mapH) : null;
  const A = p.area;
  const place = place0 && size && A ? { ...place0,
    x: Math.max(A.l, Math.min(p.mapW - A.r - size.w, place0.x)),
    y: Math.max(A.t, Math.min(p.mapH - A.b - size.h - TIP, place0.y)) } : place0;
  const anchor: PopAnchor = place?.anchor ?? 'bottom';
  const open = (u: string) => { void Linking.openURL(u).catch(() => {}); };
  const keyW = Math.ceil(Math.max(0, ...m.rows.filter((r) => !r.sec).map((r) => r.k.length)) * 13 * CHAR) + 10;
  const tipV = anchor.startsWith('top') ? 'up' : anchor.startsWith('bottom') ? 'down' : null;
  const tipSide = anchor.endsWith('left') ? 'flex-start' : anchor.endsWith('right') ? 'flex-end' : 'center';
  const tip = (dir: 'up' | 'down' | 'left' | 'right') => (
    <View style={[s.tip, dir === 'down' ? { borderTopColor: bg, borderBottomWidth: 0 } : dir === 'up' ? { borderBottomColor: bg, borderTopWidth: 0 }
      : dir === 'left' ? { borderRightColor: bg, borderLeftWidth: 0 } : { borderLeftColor: bg, borderRightWidth: 0 },
      { alignSelf: tipV ? tipSide : 'center' }]} />
  );
  const card = (
    <View style={[s.card, { backgroundColor: bg, borderColor: `rgba(${t.border},0.30)` }]}>
      <ScrollView style={{ maxHeight: Math.min(winH * 0.46, 360) }} contentContainerStyle={s.pad} bounces={false}
        automaticallyAdjustContentInsets={false} contentInsetAdjustmentBehavior="never">
        {!!m.em && !p.folded && <Text style={s.em}>{m.em}</Text>}
        <Text style={[s.title, { color: hi(1) }, p.folded && { marginBottom: 0 }]}>
          {m.name}{!!m.sub && !p.folded && <Text style={[s.sub, { color: ink(0.65) }]}>{'  ' + m.sub}</Text>}
        </Text>
        {!p.folded && (
          <>
            {(m.logo || m.badge || m.sil) && (
              <View style={s.op}>
                {m.logo ? <Image source={{ uri: m.logo }} style={s.logo} resizeMode="contain" />
                  : m.badge ? <Text style={[s.badge, { borderColor: `rgba(${t.border},0.55)`, color: hi(0.95) }]}>{m.badge}</Text> : null}
                {m.sil ? <Image source={{ uri: m.sil }} style={[s.logo, { marginLeft: 'auto' }]} resizeMode="contain" /> : null}
              </View>
            )}
            {m.ids.length > 0 && (
              <View style={[s.idb, { borderBottomColor: `rgba(${t.border},0.18)` }]}>
                {m.ids.map((l, i) => (
                  <Text key={i} style={[s.idl, { color: l.cls === 'rt' ? hi(0.95) : l.cls === 'd' ? ink(0.65) : ink(0.95) },
                    l.cls === 'd' && { fontSize: 12 }, l.cls === 'off' && { textDecorationLine: 'line-through', opacity: 0.6 }]}>{l.t}</Text>
                ))}
              </View>
            )}
            {m.rows.map((r, i) => r.sec
              ? <Text key={i} style={[s.sec, { color: ink(0.65) }]}>{r.k}</Text>
              : (
                <View key={i} style={s.row}>
                  <Text style={[s.k, { width: keyW, color: ink(0.65) }]}>{r.k}</Text>
                  <Text style={[s.v, { color: ink(0.95) }]}>
                    {r.snr ? <Text style={[s.snr, { backgroundColor: r.snr.bg }]}>{' ' + r.snr.text + ' '}</Text> : null}
                    {r.snr ? <Text style={{ opacity: 0.7 }}>{' ' + r.v}</Text>
                      : <Text style={r.ra ? s.ra : undefined}>{r.v}</Text>}
                    {r.dim ? <Text style={[s.dim, { color: ink(0.65) }]}>{' ' + r.dim}</Text> : null}
                  </Text>
                </View>
              ))}
            {m.links.length > 0 && (
              <Text style={[s.lk, { color: ink(0.9) }]}>
                {m.links.map((l, i) => (
                  <Text key={l.label}>
                    {i > 0 ? ' · ' : ''}
                    <Text accessibilityRole="link" onPress={() => open(l.url)} style={[s.a, { color: hi(0.95) }]}>{l.label}</Text>
                  </Text>
                ))}
              </Text>
            )}
            {m.credit && (
              <Text style={[s.cr, { color: ink(0.9) }]}>
                {'Aircraft data: '}<Text onPress={() => open(AC_CREDIT.mictronics)} style={[s.a, { color: hi(0.95) }]}>Mictronics</Text>
                {' (contains information from Mictronics aircraft database, which is made available under the '}
                <Text onPress={() => open(AC_CREDIT.odc)} style={[s.a, { color: hi(0.95) }]}>ODC Attribution License</Text>
                {') · '}<Text onPress={() => open(AC_CREDIT.vrs)} style={[s.a, { color: hi(0.95) }]}>VRS standing data</Text>{' (CC0)'}
              </Text>
            )}
          </>
        )}
      </ScrollView>
      {/* ★★ 12-14 ON TOUCH-DOWN (Stuart: "minimise button isnt working on the card" — yet it did on another aircraft). The
          card rides its aircraft, re-placed every frame; on a MOVING one it slid out from under the finger between down and
          up and the press was cancelled. A still one (no track) worked. Both keys act on the touch itself. */}
      <Pressable onPressIn={p.onFold} hitSlop={8} style={s.min} accessibilityRole="button" accessibilityLabel={p.folded ? 'Show the card' : 'Fold the card'}>
        <Text style={[s.key, { color: ink(0.5) }]}>{p.folded ? '+' : '–'}</Text>
      </Pressable>
      <Pressable onPressIn={p.onClose} hitSlop={8} style={s.x} accessibilityRole="button" accessibilityLabel="Close">
        <Text style={[s.key, { color: ink(0.5) }]}>{'×'}</Text>
      </Pressable>
    </View>
  );
  const sideTip = anchor === 'left' ? 'left' : anchor === 'right' ? 'right' : null;
  return (
    <View pointerEvents="box-none" onLayout={(e) => { const { width, height } = e.nativeEvent.layout; const h = height - TIP;
      if (!size || Math.abs(size.w - width) > 0.5 || Math.abs(size.h - h) > 0.5) setSize({ w: width, h }); }}
      style={[s.wrap, { left: place?.x ?? -9999, top: place?.y ?? -9999, opacity: place ? 1 : 0, flexDirection: sideTip ? 'row' : 'column' }]}>
      {tipV === 'up' && tip('up')}
      {sideTip === 'left' && tip('left')}
      {card}
      {sideTip === 'right' && tip('right')}
      {tipV === 'down' && tip('down')}
    </View>
  );
}

const s = StyleSheet.create({
  wrap: { position: 'absolute', maxWidth: 280, alignItems: 'center' },
  card: { borderWidth: 1, borderRadius: 8, maxWidth: 280, shadowColor: '#000', shadowOpacity: 0.5, shadowRadius: 12, shadowOffset: { width: 0, height: 6 }, elevation: 8 },
  pad: { paddingVertical: 10, paddingHorizontal: 12 },
  tip: { width: 0, height: 0, borderWidth: TIP, borderColor: 'transparent' },
  em: { color: '#ff6a50', fontWeight: '600', letterSpacing: 1, marginBottom: 4, fontFamily: MONO, fontSize: 13 },
  title: { fontFamily: MONO, fontSize: 15, fontWeight: '600', letterSpacing: 0.8, marginBottom: 6, paddingRight: 38 },
  sub: { fontSize: 12, fontWeight: '400', letterSpacing: 0 },
  op: { flexDirection: 'row', alignItems: 'center', marginTop: -2, marginBottom: 6, minHeight: 20 },
  logo: { width: 85, height: 20 },
  badge: { borderWidth: 1, borderRadius: 3, paddingHorizontal: 4, fontSize: 11, letterSpacing: 1, fontFamily: MONO },
  idb: { marginBottom: 7, paddingBottom: 6, borderBottomWidth: 1 },
  idl: { fontFamily: MONO, fontSize: 13, lineHeight: 16 },
  row: { flexDirection: 'row', paddingVertical: 1 },
  k: { fontFamily: MONO, fontSize: 13 },
  v: { flex: 1, fontFamily: MONO, fontSize: 13 },
  sec: { fontFamily: MONO, fontSize: 11, paddingTop: 5 },
  ra: { color: '#ff6a50', fontWeight: '600' },
  dim: { fontSize: 11 },
  snr: { color: '#111111', fontWeight: '700', borderRadius: 3, overflow: 'hidden' },
  lk: { marginTop: 8, fontFamily: MONO, fontSize: 11, lineHeight: 18 },
  a: { textDecorationLine: 'underline' },
  cr: { marginTop: 7, fontFamily: MONO, fontSize: 9.5, lineHeight: 12, opacity: 0.6 },
  min: { position: 'absolute', top: 3, right: 24, paddingVertical: 2, paddingHorizontal: 6 },
  x: { position: 'absolute', top: 0, right: 0, paddingVertical: 3, paddingHorizontal: 7 },
  key: { fontFamily: MONO, fontSize: 16, lineHeight: 18 },
});
