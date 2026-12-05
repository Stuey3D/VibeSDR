/**
 * PointerFreqTag — ★★ b101 FREQUENCY AT POINTER in the app (the web's #ptrFreq, main.ts initPointerFreq): a small label beside
 * a mouse or trackpad pointer over the waterfall and spectrum, reading what a click there would tune to, and the bookmark
 * under it (GitHub #60). WaterfallView drives it imperatively (show / hide) from its pointer events, one update per frame,
 * so a moving mouse re-renders this little box and never the waterfall.
 *  ★ Standard font (a pill, not a main control — the display font is for the main controls only). The glass skin's ink,
 *    so a colour change reaches it. Over dead space (a click parks on the edge) it is dimmed, as on the web.
 */
import React, { forwardRef, useImperativeHandle, useRef, useState } from 'react';
import { StyleSheet, Text, View } from 'react-native';
import { useGlassTheme } from './PopupShell';
import { pointerTagPlace } from '../utils/pointerFreq';

export interface PointerFreqTagHandle {
  show: (x: number, y: number, W: number, H: number, f: { main: string; fine: string; unit: string }, bm: string, out: boolean) => void;
  hide: () => void;
}

interface TagState { x: number; y: number; main: string; fine: string; unit: string; bm: string; out: boolean }

const PointerFreqTag = forwardRef<PointerFreqTagHandle>(function PointerFreqTag(_p, ref) {
  const pt = useGlassTheme();
  const [st, setSt] = useState<TagState | null>(null);
  const size = useRef({ w: 0, h: 0 });
  useImperativeHandle(ref, () => ({
    show: (x, y, W, H, f, bm, out) => {
      const p = pointerTagPlace(x, y, W, H, size.current.w, size.current.h);
      setSt((c) => (c && c.x === p.x && c.y === p.y && c.main === f.main && c.fine === f.fine && c.unit === f.unit
                     && c.bm === bm && c.out === out) ? c : { x: p.x, y: p.y, main: f.main, fine: f.fine, unit: f.unit, bm, out });
    },
    hide: () => setSt((c) => (c ? null : c)),
  }), []);
  if (!st) return null;
  return (
    <View pointerEvents="none"
          onLayout={(e) => { size.current = { w: e.nativeEvent.layout.width, h: e.nativeEvent.layout.height }; }}
          style={[styles.box, { transform: [{ translateX: st.x }, { translateY: st.y }], opacity: st.out ? 0.6 : 1,
                                borderColor: pt.ink.border }]}>
      <Text style={[styles.t, { color: pt.ink.text }]} numberOfLines={1}>
        {st.main}
        {!!st.fine && <Text style={{ opacity: 0.68 }}>{st.fine}</Text>}
        <Text style={{ color: pt.ink.textDim }}>{` ${st.unit}`}</Text>
        {!!st.bm && <Text style={{ color: pt.ink.textDim }}>{'  │  '}</Text>}
        {!!st.bm && <Text>{st.bm}</Text>}
      </Text>
    </View>
  );
});

export default PointerFreqTag;

const styles = StyleSheet.create({
  box: {
    position: 'absolute', left: 0, top: 0, zIndex: 30,
    paddingHorizontal: 7, paddingVertical: 2, borderRadius: 6, borderWidth: 1,
    backgroundColor: 'rgba(8,6,2,0.96)',
    shadowColor: '#000', shadowOpacity: 0.55, shadowRadius: 4, shadowOffset: { width: 0, height: 2 }, elevation: 4,
  },
  t: { fontSize: 11, lineHeight: 15, letterSpacing: 0.3, fontVariant: ['tabular-nums'], maxWidth: 360 },
});
