import React, { useEffect, useRef, useState } from 'react';
import { AccessibilityInfo, Animated, Easing, Image, StyleSheet, Text, View, type TextStyle } from 'react-native';
import { RdsQuality, pctColour, rdsqColour, progTextShown, tefProgUrl, progArtFit, type TefReadoutRow } from '../utils/tefVibe';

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

/* ★★ 12-11 THE PHONE'S ONE-LINE TICKER (the web's lazy/tefMarquee.ts — Stuart 12-09): on a phone-width screen a long
 *  RadioText / RT+ / Long PS / NOW line CIRCLES on one line instead of wrapping and moving the RDS block — the text, a gap,
 *  the text again, scrolled left one copy's width at ~42 pt/s (the VTS's pace), seamless, no dwell. Phased per ROW from
 *  when it began circling, so RadioText assembling in pieces never restarts it (the web's rule). A line that fits sits
 *  still; Reduce Motion: no movement, the line ends in an ellipsis. */
const MQ_PACE = 42;
const MQ_GAP = '\u00a0\u00a0\u2022\u00a0\u00a0';
const mqStart = new Map<string, number>();   // row → when it began circling (ms)
let reduceMotion = false;
AccessibilityInfo.isReduceMotionEnabled?.().then((v) => { reduceMotion = !!v; }).catch(() => {});
function Ticker({ row, text, style }: { row: string; text: string; style: TextStyle | TextStyle[] }) {
  const [boxW, setBoxW] = useState(0);
  const [lineW, setLineW] = useState(0);   // the text alone, laid out on a line of its own
  const [textW, setTextW] = useState(0);   // one copy + the gap = one revolution
  const x = useRef(new Animated.Value(0)).current;
  const runs = boxW > 0 && textW > 0 && lineW > boxW + 4 && !reduceMotion;
  useEffect(() => () => { mqStart.delete(row); }, [row]);
  useEffect(() => {
    if (!runs) { mqStart.delete(row); x.stopAnimation(); x.setValue(0); return; }
    const now = Date.now();
    if (!mqStart.has(row)) mqStart.set(row, now);
    const dur = (textW / MQ_PACE) * 1000;
    const phase = ((now - mqStart.get(row)!) % dur) / dur;
    x.setValue(-phase * textW);
    const lap = Animated.loop(Animated.timing(x, { toValue: -textW, duration: dur, easing: Easing.linear, useNativeDriver: true,
                                                   isInteraction: false }), { resetBeforeIteration: true });
    // ★ the first lap from where the phase put it, then whole laps from 0
    const first = Animated.timing(x, { toValue: -textW, duration: dur * (1 - phase), easing: Easing.linear, useNativeDriver: true, isInteraction: false });
    let alive = true;
    first.start(({ finished }) => { if (finished && alive) { x.setValue(0); lap.start(); } });
    return () => { alive = false; first.stop(); lap.stop(); };
  }, [runs, textW, row, x]);
  const one = text + MQ_GAP;
  return (
    <View style={{ overflow: 'hidden', alignSelf: 'stretch' }} onLayout={(e) => setBoxW(Math.round(e.nativeEvent.layout.width))}>
      {/* the measure: the line laid out unconstrained, invisible */}
      <View style={{ position: 'absolute', left: 0, top: 0, width: 8000, flexDirection: 'row', opacity: 0 }} pointerEvents="none"
            accessibilityElementsHidden importantForAccessibility="no-hide-descendants">
        <Text style={style} numberOfLines={1} onLayout={(e) => setLineW(Math.round(e.nativeEvent.layout.width))}>{text}</Text>
      </View>
      <View style={{ position: 'absolute', left: 0, top: 0, width: 8000, flexDirection: 'row', opacity: 0 }} pointerEvents="none"
            accessibilityElementsHidden importantForAccessibility="no-hide-descendants">
        <Text style={style} numberOfLines={1} onLayout={(e) => setTextW(Math.round(e.nativeEvent.layout.width))}>{one}</Text>
      </View>
      {runs ? (
        <Animated.View style={{ flexDirection: 'row', width: textW * 2 + 8, transform: [{ translateX: x }] }} accessibilityLabel={text}>
          <Text style={style} numberOfLines={1}>{one}</Text>
          <Text style={style} numberOfLines={1}>{one}</Text>
        </Animated.View>
      ) : (
        <Text style={style} numberOfLines={1} ellipsizeMode="tail" selectable>{text}</Text>
      )}
    </View>
  );
}

export default function AdvRdsReadout({ rows, prog, psRgb, npRgb, rtRgb, keyColor, valColor, font, meter: showMeter = true, oneLine = false }:
    Props & { meter?: boolean;
      /** ★★ 12-11 a phone-width screen: the now-playing lines (RADIOTEXT, RT+, LONG PS, NOW) circle on one line (Ticker) */
      oneLine?: boolean }) {
  const meter = useRef(new RdsQuality()).current;
  const ps = rows.find((r) => r.kind === 'ps');
  // ★★ 12-14 each cell's widest width so far (the row stops wobbling) — forgotten on a retune, a new station's own widths
  const [held, setHeld] = useState<Record<string, number>>({});
  const heldFreq = ps?.rdsq?.freq;
  useEffect(() => { setHeld({}); }, [heldFreq]);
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
              {/* ★★ 12-14 A CELL KEEPS THE WIDEST IT HAS BEEN (Stuart: "signal readout causes the entire line on the tef
                  screen to wobble"). The row wraps cell after cell, each its value's width; SIGNAL's figures change
                  length (6.7 → 16.7 dBµV, S9 → S9+10) and every cell after it moved with them. Widths only grow, so a
                  cell settles at its widest within a moment and nothing after it moves again. */}
              <View style={[s.cell, row.wide && s.wide, !!row.pct && !row.wide && s.pctCell, !row.wide && held[row.k] ? { minWidth: held[row.k] } : null]}
                    onLayout={row.wide ? undefined : (e) => { const w = e.nativeEvent.layout.width; setHeld((h) => (w > (h[row.k] ?? 0) + 0.5 ? { ...h, [row.k]: w } : h)); }}>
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
                {oneLine && row.kind === 'np'
                  ? <Ticker row={row.k} text={row.v} style={[s.val, { color: c, fontFamily: font }]} />
                  : <Text style={[isPs ? s.ps : s.val, { color: c, fontFamily: font }]} selectable>{row.v}</Text>}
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
                  {oneLine
                    ? <Ticker row="NOW · RadioDNS" text={progText} style={[s.val, { color: col(npRgb, valColor), fontFamily: font }]} />
                    : <Text style={[s.val, { color: col(npRgb, valColor), fontFamily: font }]} numberOfLines={2}>{progText}</Text>}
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
export function ProgArt({ prog, artSize, artH, onArt }: {
  prog?: { img: string; text: string } | null;
  /** the image's box (px) */
  artSize: number;
  /** ★ 12-11 the box's height when it is not square (the card caps it to the readings beside it) — the image keeps its aspect */
  artH?: number;
  /** told when the programme image shows / goes — the card shrinks the logo meanwhile */
  onArt?: (shown: boolean) => void;
}) {
  // ── the programme image: drop the old, rise the new once loaded ──
  const want = prog?.img ? tefProgUrl(prog.img) : '';
  const [shown, setShown] = useState('');
  /** the shown picture's width / height (0 = not known yet: the whole box, as before) */
  const [ar, setAr] = useState(0);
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
        setAr(0); setShown(want); onArt?.(true);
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

  // ★★★ 12-12 (Stuart, the Mac at a wide window: "the radiodns programme info and logo are misaligned") the image is FITTED
  //    to its own shape and set to the column's RIGHT edge — it was `contain` in a column-wide box, so a picture shorter than
  //    the box sat CENTRED in it, left of the logo's edge, and looked small. Now it takes the column's full width (the web's
  //    .tefProg width:clamp(…), height:auto) unless the height cap (artH) stops it first; the box is exactly the picture.
  const fit = progArtFit(ar, artSize, artH ?? artSize);
  if (!shown) return null;
  return (
    <View style={[s.artBox, { width: artSize, height: fit.h }]} accessibilityLabel="Programme image from RadioDNS">
      <Animated.View style={{ transform: [{ translateX: y }], opacity: op }}>
        <Image source={{ uri: shown }} style={{ width: fit.w, height: fit.h, borderRadius: 6 }} resizeMode="contain"
          onLoad={(e) => { const src = e?.nativeEvent?.source; if (src && src.width > 0 && src.height > 0) setAr(src.width / src.height); }} />
      </Animated.View>
    </View>
  );
}

const s = StyleSheet.create({
  artBox: { alignItems: 'flex-end', justifyContent: 'center', overflow: 'hidden' },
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
