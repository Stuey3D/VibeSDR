import React, { useEffect, useRef, useState } from 'react';
import { Animated, Easing, Image, StyleSheet, Text, View } from 'react-native';
import { RdsQuality, pctColour, rdsqColour, progTextShown, tefProgUrl, type TefReadoutRow } from '../utils/tefVibe';

/**
 * AdvRdsReadout — ★★ 12-10 THE ADVANCED RDS block, the web's way (tefUi renderRds + lazy/tefRadioVis):
 *   • the STATION NAME big and bold in the listener's STATION NAME colour, an RDS SIGNAL meter (5 phone bars, the recent
 *     good-block share) beside its label; RADIOTEXT / RT+ / LONG PS in the NOW PLAYING colour; the stats in the RDS STATS
 *     colour; MULTIPATH · USN with a green / amber / red bar each;
 *   • RadioDNS (the server follows the PI): a NOW row (hidden when it only repeats the radiotext — its space kept, so the
 *     card does not jump) and the programme IMAGE — a new one DROPS the old out (0.7 s) and RISES in once it has loaded.
 * Colours are 'r,g,b' strings or undefined (the theme's).
 * ★★ 12-11 (Stuart: "the TEF screen in the app is wasting lots of space compared to the web client") the readings flow as
 *  the web's do — each cell as wide as its value, side by side, wrapping — not two half-width columns with gaps; and the
 *  programme image is its own piece (ProgArt), so the screen stacks it under the station logo BESIDE the readings.
 */
interface Props {
  rows: TefReadoutRow[];
  prog?: { img: string; text: string } | null;
  psRgb?: string; npRgb?: string; rtRgb?: string;
  keyColor: string; valColor: string; font?: string;
}

/** ★★ 12-11 THE RDS SIGNAL meter on its own, so the card can put it beside the PI with TP · TA · AF (Stuart). Give the
 *  readout `meter={false}` when this is drawn, so the meter's history is pushed once a render. */
export function RdsSignal({ rows, keyColor, font }: { rows: Props['rows']; keyColor: string; font?: string }) {
  const meter = useRef(new RdsQuality()).current;
  const ps = rows.find((r) => r.kind === 'ps');
  const lit = ps?.rdsq ? meter.push(ps.rdsq.freq, ps.rdsq.groups, ps.rdsq.bad, Date.now()) : -1;
  if (lit < 0) return null;
  return (
    <View style={s.meter} accessibilityLabel={`RDS signal ${lit} of 5`}>
      <Text style={[s.key, { color: keyColor, fontFamily: font, marginRight: 4 }]}>RDS SIGNAL</Text>
      {[0, 1, 2, 3, 4].map((i) => (
        <View key={i} style={[s.bar, { height: 4 + i * 2.5, backgroundColor: i < lit ? rdsqColour(lit) : 'rgba(255,255,255,0.14)' }]} />
      ))}
    </View>
  );
}

export default function AdvRdsReadout({ rows, prog, psRgb, npRgb, rtRgb, keyColor, valColor, font, meter: showMeter = true }: Props & { meter?: boolean }) {
  const meter = useRef(new RdsQuality()).current;
  const ps = rows.find((r) => r.kind === 'ps');
  const lit = showMeter && ps?.rdsq ? meter.push(ps.rdsq.freq, ps.rdsq.groups, ps.rdsq.bad, Date.now()) : -1;
  const rt = rows.find((r) => r.k === 'RADIOTEXT')?.v ?? '';
  const rtp = rows.find((r) => r.k === 'RT+ · NOW PLAYING')?.v ?? '';
  const progText = prog?.text ?? '';
  const showNow = !!progText && progTextShown(progText, rt, rtp);
  const col = (rgb: string | undefined, fallback: string) => (rgb ? `rgb(${rgb})` : fallback);
  const statCol = col(rtRgb, valColor);

  return (
    <View>
      <View style={s.box} accessibilityLabel="Advanced RDS readout">
        {rows.map((row) => {
          const isPs = row.kind === 'ps';
          const c = isPs ? col(psRgb, valColor) : row.kind === 'np' ? col(npRgb, valColor) : statCol;
          return (
            <React.Fragment key={row.k}>
              <View style={[s.cell, row.wide && s.wide, !!row.pct && !row.wide && s.pctCell]}>
                <View style={s.keyRow}>
                  <Text style={[s.key, { color: keyColor, fontFamily: font }]}>{row.k}</Text>
                  {isPs && lit >= 0 && (
                    <View style={s.meter} accessibilityLabel={`RDS signal ${lit} of 5`}>
                      <Text style={[s.key, { color: keyColor, fontFamily: font, marginRight: 4 }]}>RDS SIGNAL</Text>
                      {[0, 1, 2, 3, 4].map((i) => (
                        <View key={i} style={[s.bar, { height: 4 + i * 2.5, backgroundColor: i < lit ? rdsqColour(lit) : 'rgba(255,255,255,0.14)' }]} />
                      ))}
                    </View>
                  )}
                </View>
                <Text style={[isPs ? s.ps : s.val, { color: c, fontFamily: font }]} selectable>{row.v}</Text>
                {!!row.pct && (
                  <View style={s.pctRow}>
                    {row.pct.map((p, i) => (
                      <View key={i} style={s.pctTrack}>
                        <View style={[s.pctFill, { width: `${Math.max(2, Math.min(100, p))}%`, backgroundColor: pctColour(p) }]} />
                      </View>
                    ))}
                  </View>
                )}
              </View>
              {/* ★ the RadioDNS NOW line rides under the radiotext; its space is kept while it repeats nothing */}
              {row.k === 'RADIOTEXT' && !!progText && (
                <View style={[s.cell, s.wide, !showNow && { opacity: 0 }]} accessibilityElementsHidden={!showNow}>
                  <Text style={[s.key, { color: keyColor, fontFamily: font }]}>NOW · RadioDNS</Text>
                  <Text style={[s.val, { color: col(npRgb, valColor), fontFamily: font }]} numberOfLines={2}>{progText}</Text>
                </View>
              )}
            </React.Fragment>
          );
        })}
      </View>
    </View>
  );
}

/** ★★ 12-11 THE RadioDNS PROGRAMME IMAGE on its own (was inside the readout, centred above it): a new one DROPS the old
 *  out (0.7 s) and RISES in once it has loaded. The screen puts it under the station logo, beside the readings (the
 *  web's .tefRdsSec: logo + art stacked on the right). Draws nothing while there is no image. */
export function ProgArt({ prog, artSize, onArt }: {
  prog?: { img: string; text: string } | null;
  /** the image's box (px) */
  artSize: number;
  /** told when the programme image shows / goes — the card shrinks the logo meanwhile */
  onArt?: (shown: boolean) => void;
}) {
  // ── the programme image: drop the old, rise the new once loaded ──
  const want = prog?.img ? tefProgUrl(prog.img) : '';
  const [shown, setShown] = useState('');
  const y = useRef(new Animated.Value(0)).current;
  const op = useRef(new Animated.Value(0)).current;
  const busy = useRef(false);
  useEffect(() => {
    if (want === shown || busy.current) return;
    busy.current = true;
    const rise = () => {
      if (!want) { setShown(''); busy.current = false; onArt?.(false); return; }
      Image.prefetch(want).then((ok) => {
        if (!ok) { busy.current = false; return; }
        setShown(want); onArt?.(true);
        y.setValue(artSize); op.setValue(0);   // ★★ 12-11 slides in FROM THE RIGHT (Stuart), was a rise
        Animated.parallel([
          Animated.timing(y, { toValue: 0, duration: 700, easing: Easing.out(Easing.cubic), useNativeDriver: true }),
          Animated.timing(op, { toValue: 1, duration: 700, useNativeDriver: true }),
        ]).start(() => { busy.current = false; });
      }).catch(() => { busy.current = false; });
    };
    if (!shown) { rise(); return; }
    Animated.parallel([
      Animated.timing(y, { toValue: artSize, duration: 700, easing: Easing.in(Easing.cubic), useNativeDriver: true }),   // out to the right
      Animated.timing(op, { toValue: 0, duration: 700, useNativeDriver: true }),
    ]).start(rise);
  }, [want, shown]);   // eslint-disable-line react-hooks/exhaustive-deps

  if (!shown) return null;
  return (
    <View style={[s.artBox, { width: artSize, height: artSize }]} accessibilityLabel="Programme image from RadioDNS">
      <Animated.View style={{ transform: [{ translateX: y }], opacity: op }}>
        <Image source={{ uri: shown }} style={{ width: artSize, height: artSize }} resizeMode="contain" />
      </Animated.View>
    </View>
  );
}

const s = StyleSheet.create({
  artBox: { alignItems: 'center', justifyContent: 'center', overflow: 'hidden' },
  // ★★ 12-11 the web's dense row: each cell its value's width, a fixed gap between, wrapping as the width needs
  box: { flexDirection: 'row', flexWrap: 'wrap', rowGap: 6, columnGap: 18, marginTop: 2 },
  cell: { flexShrink: 1, maxWidth: '100%' },
  /** a cell with % bars needs a width of its own (the bars have none) */
  pctCell: { width: 150 },
  wide: { width: '100%' },
  keyRow: { flexDirection: 'row', alignItems: 'flex-end', justifyContent: 'space-between' },
  key: { fontSize: 9, fontWeight: 'bold', letterSpacing: 1.2, opacity: 0.8 },
  val: { fontSize: 13, marginTop: 2, fontVariant: ['tabular-nums'] },   // ★★ 12-11 equal-width digits: the padded figures (tefVibe fx) hold their slot
  ps: { fontSize: 22, fontWeight: '800', letterSpacing: 1, marginTop: 2 },
  meter: { flexDirection: 'row', alignItems: 'flex-end', gap: 2 },
  bar: { width: 4, borderRadius: 1 },
  pctRow: { flexDirection: 'row', gap: 6, marginTop: 4 },
  pctTrack: { flex: 1, height: 4, borderRadius: 2, backgroundColor: 'rgba(255,255,255,0.12)', overflow: 'hidden' },
  pctFill: { height: 4, borderRadius: 2 },
});
