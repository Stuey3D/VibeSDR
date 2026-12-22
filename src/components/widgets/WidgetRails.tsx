/**
 * ★★★ WIDGET CARDS — the edge rails (Stuart 12-22, his mockup: "edge panels like those old samsung phones where the cards
 * pop out of like the server health card does now").
 *
 *  ★★★ NEVER ON THE CONTROL DECK. The rails run from below the spectrum to above the deck (railTop … railBottom, worked out
 *      by SDRScreen from the deck's own measured top). Nothing here is ever drawn below railBottom.
 *  ★★ The screen's height decides how many tabs show; the rail scrolls for more.
 *  ★★ A decoder window opening slides every open card away; the user may open one again over it (cards are the top layer).
 *  ★★ A card draws ONLY while open. The one thing alive while closed: the RECORDER tab breathes while recording.
 *  ★ A narrow window (a phone) opens one card at a time; a wide one, one per side.
 */
import React, { useEffect, useMemo, useRef, useState } from 'react';
import { Animated, Image, NativeEventEmitter, NativeModules, ScrollView, StyleSheet, Text, TextInput, TouchableOpacity, View } from 'react-native';
import Svg, { Path, Line, Defs, LinearGradient, Stop } from 'react-native-svg';
import { AlphaType, Canvas, ColorType, Image as SkImage, Skia, type SkImage as SkImageT } from '@shopify/react-native-skia';
import { DEFAULT_PALETTE, getColorLUT } from '../../assets/colormapUtils';
import { useDual } from '../../services/dualServer';
import { earIcon } from '../../services/dualMix';
import { SIG_BAR_ZONES_SNR, SIG_BAR_ZONES_SNR_PK } from '../../constants/sigBar';
import Slider from '@react-native-community/slider';
import { useSafeAreaInsets } from 'react-native-safe-area-context';
import WidgetIcon, { PersonIcon } from './WidgetIcon';
import SectionIcon from '../SectionIcon';
import { serverZoneAt } from '../../utils/serverZone';
import { WIDGETS, widgetColour, type WidgetId, type WidgetPick, type WidgetSide } from './widgetPrefs';
import { SquelchBar } from '../AudioSheet';
import { useMeters, type MeterBus } from '../ControlsBar';
import { NATIVE_METERS } from '../nativeMetersOn';
import { useNativeMeterValues } from '../../hooks/useNativeMeterValues';
import { meterRead } from '../../services/nativeMeter';
import { setMacAudioVolume, toggleMacAudioMute, useMacAudio } from '../../services/macAudio';
import { withReadAuth } from '../../services/vibeAuth';

const TAB_W = 26, TAB_H = 44, TAB_GAP = 6;
/** ★★ 12-22 Stuart: "cards dont have to be a thin fixed size they can size based on what they are displaying". */
const CARD_W: Partial<Record<WidgetId, number>> = { snr: 250, sql: 280, noise: 250, spec: 250, wf: 300, vol: 230, clock: 170, gallery: 260,
  now: 260, bm: 250, peak: 210 };

export type WidgetHooks = {
  avail: Partial<Record<WidgetId, boolean>>;
  rec: { on: boolean; startedAt: number | null; toggle: () => void };
  meterBus: MeterBus;
  sql: { onDrag?: (x: number) => void; onDragEnd?: () => void; auto: boolean; onAuto?: (on: boolean) => void; autoOk: boolean;
         margin: number; onMargin?: (db: number) => void };
  noise: { nr?: { on: boolean; set: (on: boolean) => void }; nb?: { on: boolean; set: (on: boolean) => void };
           notch?: { on: boolean; set: (on: boolean) => void };
           /** ★ 12-22 Stuart: a VibeServer's NR is a LEVEL (0…20, shown 0–100 % as the audio menu) + ADAPTIVE where offered */
           nrLevel?: { level: number; set: (level: number) => void; auto?: { on: boolean; set: (on: boolean) => void } } };
  gallery: { base: string; readAuth: string; onOpen: () => void };
  /** ★ 12-22 NOW PLAYING: what the screen already knows about the station (RDS / DAB), else the bookmark the dial is on. */
  now: { name?: string; text?: string; prog?: string; freqHz: number; mode: string; bmName?: string; bmSrc?: 'user' | 'server' | 'eibi';
         /** ★ 12-22 this screen's side when two servers are paired (dualServer) — the card then shows both, by ear */
         dualId?: string | null };
  /** ★ 12-22 AUDIO WATERFALL: the top of the listener's audio (the filter's outer edge, Hz) and their waterfall palette. */
  wf: { topHz: number; palette: string };
  /** ★ 12-22 BOOKMARKS: this server's own list (global + this server), tapped = the frequency card's tune. */
  bm: { list: { name: string; frequency: number; mode: string; mine: boolean }[]; tune: (i: number) => void;
        /** ★ 12-22 Stuart: "the bookmarks should be able to trigger a save from here" — saved for this server, as the frequency card */
        save: (name: string) => void; suggest: string };
  /** The receiver's zone, as the status row's clock (null offset = the server never said). */
  srvTz: { offsetMin: number | null | undefined; abbr?: string; id?: string };
};

export default function WidgetRails({ picks, railTop, railBottom, screenW, anyBoxOpen, hooks }: {
  picks: WidgetPick[]; railTop: number; railBottom: number; screenW: number; anyBoxOpen: boolean; hooks: WidgetHooks;
}) {
  const insets = useSafeAreaInsets();
  const shown = picks.filter((p) => hooks.avail[p.id]);
  const [open, setOpen] = useState<{ L: WidgetId | null; R: WidgetId | null }>({ L: null, R: null });
  const wide = screenW >= 700;
  // ★★ a decoder window opening slides the cards away (the health card's rule); the user can open one again over it
  const prevBox = useRef(anyBoxOpen);
  useEffect(() => { if (anyBoxOpen && !prevBox.current) setOpen({ L: null, R: null }); prevBox.current = anyBoxOpen; }, [anyBoxOpen]);
  // a widget switched off (or not on this server) closes its card
  useEffect(() => {
    setOpen((o) => ({ L: o.L && shown.some((p) => p.id === o.L) ? o.L : null, R: o.R && shown.some((p) => p.id === o.R) ? o.R : null }));
  }, [shown.map((p) => p.id + p.side).join(',')]);   // eslint-disable-line react-hooks/exhaustive-deps
  const [scroll, setScroll] = useState<{ L: number; R: number }>({ L: 0, R: 0 });
  /* ★★ 12-22 Stuart: "if SNR history is in the widget card it should be populating regardless of if the card is open or not".
   *  The second thing alive while closed (after the recorder's breathing): two reads a second of a number the meter already
   *  holds — no drawing, no render. The graph is drawn only while the card is open. Off the rail = no sampling. */
  const snrOn = shown.some((p) => p.id === 'snr');
  useEffect(() => {
    if (!snrOn) return;
    const f = () => {
      const v = readSnr(hooks.meterBus); const t = Date.now();
      if (v != null) snrHist.push({ t, v });
      while (snrHist.length && snrHist[0].t < t - 600_000) snrHist.shift();
    };
    f(); const i = setInterval(f, 500); return () => clearInterval(i);
  }, [snrOn, hooks.meterBus]);
  const railH = railBottom - railTop;
  if (railH < TAB_H + 8 || shown.length === 0) return null;   // ★ too small a window: the waterfall and the deck win

  const toggle = (side: WidgetSide, id: WidgetId) => {
    // ★★ 12-22 Stuart: the RECORDER is not a card — the tab IS the button: tap to start, tap again to stop
    if (id === 'rec') { hooks.rec.toggle(); return; }
    setOpen((o) => {
    const now = o[side] === id ? null : id;
    return wide ? { ...o, [side]: now } : { L: side === 'L' ? now : null, R: side === 'R' ? now : null };
    });
  };

  const rail = (side: WidgetSide) => {
    const list = shown.filter((p) => p.side === side);
    if (!list.length) return null;
    const h = Math.min(railH, list.length * (TAB_H + TAB_GAP) - TAB_GAP);
    const edge = side === 'L' ? { left: insets.left } : { right: insets.right };
    return (
      <View key={'rail' + side} style={[styles.rail, edge, { top: railTop, height: h }]}>
        <ScrollView showsVerticalScrollIndicator={false} scrollEventThrottle={32} bounces={false}
          onScroll={(e) => { const y = e.nativeEvent.contentOffset.y; setScroll((s) => ({ ...s, [side]: y })); }}>
          {list.map((p, i) => (
            <RailTab key={p.id} id={p.id} side={side} active={open[side] === p.id} first={i === 0}
              recording={p.id === 'rec' && hooks.rec.on} onPress={() => toggle(side, p.id)} />
          ))}
        </ScrollView>
      </View>
    );
  };

  const card = (side: WidgetSide) => {
    const id = open[side];
    if (!id) return null;
    const idx = shown.filter((p) => p.side === side).findIndex((p) => p.id === id);
    const tabY = railTop + idx * (TAB_H + TAB_GAP) - scroll[side];
    const x = (side === 'L' ? insets.left : insets.right) + TAB_W + 6;
    return (
      <WidgetCard key={'card' + side + id} id={id} side={side} x={x} tabY={tabY} railTop={railTop} railBottom={railBottom}
        width={Math.min(CARD_W[id] ?? 240, screenW - 2 * (TAB_W + 12))} onClose={() => setOpen((o) => ({ ...o, [side]: null }))} hooks={hooks} />
    );
  };

  return (<>{rail('L')}{rail('R')}{card('L')}{card('R')}</>);
}

function RailTab({ id, side, active, first, recording, onPress }: {
  id: WidgetId; side: WidgetSide; active: boolean; first: boolean; recording: boolean; onPress: () => void;
}) {
  const c = widgetColour(id);
  // ★★ the ONLY thing alive while a card is closed: the recorder breathing while it records (native driver, the AUDIO key's 2.5 s)
  const pulse = useRef(new Animated.Value(1)).current;
  useEffect(() => {
    if (!recording) { pulse.setValue(1); return; }
    const a = Animated.loop(Animated.sequence([
      Animated.timing(pulse, { toValue: 0.35, duration: 2500, useNativeDriver: true }),
      Animated.timing(pulse, { toValue: 1, duration: 2500, useNativeDriver: true }),
    ]));
    a.start();
    return () => { a.stop(); pulse.setValue(1); };
  }, [recording, pulse]);
  const round = side === 'L' ? { borderTopRightRadius: 8, borderBottomRightRadius: 8, borderLeftWidth: 0 }
                             : { borderTopLeftRadius: 8, borderBottomLeftRadius: 8, borderRightWidth: 0 };
  const label = WIDGETS.find((w) => w.id === id)?.label ?? id;
  return (
    <TouchableOpacity onPress={onPress} activeOpacity={0.7} accessibilityRole="button"
      accessibilityLabel={id === 'rec' ? (recording ? 'stop recording' : 'start recording') : `${label.toLowerCase()} widget`}
      style={[styles.tab, round, { marginTop: first ? 0 : TAB_GAP, borderColor: c + (active ? 'ff' : '88') },
              active && { backgroundColor: c + '33' }, recording && { backgroundColor: '#B3261E', borderColor: '#ff5a4f' }]}>
      <Animated.View style={{ opacity: pulse }}>
        <WidgetIcon id={id} colour={recording ? '#fff' : c} size={17} />
      </Animated.View>
    </TouchableOpacity>
  );
}

function WidgetCard({ id, side, x, tabY, railTop, railBottom, width, onClose, hooks }: {
  id: WidgetId; side: WidgetSide; x: number; tabY: number; railTop: number; railBottom: number; width: number;
  onClose: () => void; hooks: WidgetHooks;
}) {
  const [h, setH] = useState(0);
  const slide = useRef(new Animated.Value(side === 'L' ? -(width + 40) : width + 40)).current;
  useEffect(() => { Animated.timing(slide, { toValue: 0, duration: 220, useNativeDriver: true }).start(); }, [slide]);
  const maxH = railBottom - railTop;
  const top = Math.max(railTop, Math.min(tabY, railBottom - Math.min(h || 0, maxH)));
  const c = widgetColour(id);
  const w = WIDGETS.find((v) => v.id === id)!;
  return (
    <Animated.View onLayout={(e) => setH(e.nativeEvent.layout.height)}
      style={[styles.card, side === 'L' ? { left: x } : { right: x }, { top, width, maxHeight: maxH, borderColor: c + 'aa',
               transform: [{ translateX: slide }] }]}>
      <View style={styles.head}>
        <WidgetIcon id={id} colour={c} size={15} />
        <Text style={[styles.title, { color: c }]} numberOfLines={1}>{w.label}</Text>
        <TouchableOpacity onPress={onClose} hitSlop={10} accessibilityLabel={`close ${w.label.toLowerCase()}`}>
          <Text style={styles.close}>×</Text>
        </TouchableOpacity>
      </View>
      <ScrollView bounces={false} showsVerticalScrollIndicator={false}>
        {id === 'snr' && <SnrBody bus={hooks.meterBus} colour={c} width={width - 20} />}
        {id === 'sql' && <SqlBody bus={hooks.meterBus} {...hooks.sql} />}
        {id === 'noise' && <NoiseBody {...hooks.noise} colour={c} />}
        {id === 'spec' && <SpecBody colour={c} width={width - 20} />}
        {id === 'vol' && <VolBody colour={c} />}
        {id === 'wf' && <WfBody colour={c} width={width - 20} topHz={hooks.wf.topHz} palette={hooks.wf.palette} />}
        {id === 'now' && <NowBody {...hooks.now} colour={c} />}
        {id === 'bm' && <BmBody {...hooks.bm} colour={c} />}
        {id === 'peak' && <PeakBody bus={hooks.meterBus} colour={c} />}
        {id === 'clock' && <ClockBody srvTz={hooks.srvTz} />}
        {id === 'gallery' && <GalleryBody {...hooks.gallery} colour={c} width={width - 20} />}
      </ScrollView>
    </Animated.View>
  );
}

// ── the cards ────────────────────────────────────────────────────────────────────────────────

/** SNR samples (10 min), taken by the rails while the SNR widget is on one — open or not. */
const snrHist: { t: number; v: number }[] = [];
const SNR_WIN_S = 120;
function readSnr(bus: MeterBus): number | null {
  if (NATIVE_METERS) { const r = meterRead(); const v = r?.snrShowDb ?? r?.snrDb; return v != null && isFinite(v) ? v : null; }
  const v = bus.value?.snr; return v != null && isFinite(v) && bus.value.active !== false ? v : null;
}
function SnrBody({ bus, colour, width }: { bus: MeterBus; colour: string; width: number }) {
  const [, tick] = useState(0);
  // ★ the rails sample (open or not); the open card only redraws what they gathered
  useEffect(() => { const i = setInterval(() => tick((n) => n + 1), 500); return () => clearInterval(i); }, []);
  const now = Date.now(), H = 70;
  const win = snrHist.filter((p) => p.t >= now - SNR_WIN_S * 1000);
  const vs = win.map((p) => p.v);
  const top = Math.max(30, Math.ceil(((vs.length ? Math.max(...vs) : 0) + 5) / 10) * 10);
  let d = ''; let prev = 0;
  for (const p of win) {
    const x = ((p.t - (now - SNR_WIN_S * 1000)) / (SNR_WIN_S * 1000)) * width;
    const y = H - (Math.max(0, Math.min(top, p.v)) / top) * H;
    d += (d && p.t - prev < 2000 ? 'L' : 'M') + x.toFixed(1) + ' ' + y.toFixed(1);   // a gap where the card was shut
    prev = p.t;
  }
  /* ★ 12-22 Stuart: TRAFFIC-LIGHT colours, on the signal bar's own SNR zones (red below "weak", amber, green at solid copy);
   *  a VibeServer's display SNR (snrpk) reads higher and has its own zones, as the bar. */
  const pk = (NATIVE_METERS ? meterRead()?.barMap : bus.value?.barMap) === 'snrpk';
  const z = pk ? SIG_BAR_ZONES_SNR_PK : SIG_BAR_ZONES_SNR;
  const RED = '#E5322B', AMB = '#F5A623', GRN = '#3DDC57';
  const tl = (v: number | null) => (v == null ? '#ffffff88' : v < z.redTo ? RED : v < z.greenAt ? AMB : GRN);
  const fr = (v: number) => Math.max(0, Math.min(1, v / top));
  const cur = vs.length ? vs[vs.length - 1] : null;
  const avg = vs.length ? vs.reduce((a, b) => a + b, 0) / vs.length : null;
  const f1 = (v: number | null) => (v == null ? '—' : v.toFixed(1));
  return (
    <View>
      <View style={styles.row}><Text style={[styles.big, { color: tl(cur) }]}>{f1(cur)}</Text><Text style={styles.unit}> dB</Text></View>
      <Svg width={width} height={H + 2}>
        <Defs>
          <LinearGradient id="snrTl" gradientUnits="userSpaceOnUse" x1={0} y1={H} x2={0} y2={0}>
            <Stop offset={0} stopColor={RED} /><Stop offset={fr(z.redTo)} stopColor={RED} />
            <Stop offset={fr(z.redTo)} stopColor={AMB} /><Stop offset={fr(z.greenAt)} stopColor={AMB} />
            <Stop offset={fr(z.greenAt)} stopColor={GRN} /><Stop offset={1} stopColor={GRN} />
          </LinearGradient>
        </Defs>
        {[0.25, 0.5, 0.75].map((f) => <Line key={f} x1={0} x2={width} y1={H * f} y2={H * f} stroke="#ffffff18" strokeWidth={1} />)}
        <Line x1={0} x2={width} y1={H} y2={H} stroke="#ffffff40" strokeWidth={1} />
        {[z.redTo, z.greenAt].map((v) => <Line key={v} x1={0} x2={width} y1={H - fr(v) * H} y2={H - fr(v) * H} stroke={tl(v - 0.01) + '55'} strokeWidth={1} strokeDasharray="3 3" />)}
        {!!d && <Path d={d} stroke="url(#snrTl)" strokeWidth={1.8} fill="none" strokeLinejoin="round" />}
      </Svg>
      <Text style={styles.note}>{`last ${SNR_WIN_S / 60} min · avg ${f1(avg)} · min ${f1(vs.length ? Math.min(...vs) : null)} · max ${f1(vs.length ? Math.max(...vs) : null)} · scale 0–${top} dB`}</Text>
    </View>
  );
}

function SqlBody({ bus, onDrag, onDragEnd, auto, onAuto, autoOk, margin, onMargin }: { bus: MeterBus } & WidgetHooks['sql']) {
  const jsM = useMeters(!NATIVE_METERS ? bus : undefined);
  const natM = useNativeMeterValues(NATIVE_METERS);
  const m = NATIVE_METERS ? natM : jsM;
  /* ★★ 12-22 Stuart "auto squelch is greyed out": SDRScreen reads the native core's sqlAutoOk only while the AUDIO panel is
   *  open (12-18) — so the card asks the core itself, once a second, while it is open. */
  const [natOk, setNatOk] = useState<boolean | null>(null);
  useEffect(() => {
    if (!NATIVE_METERS) return;
    const r = () => setNatOk(!!meterRead()?.sqlAutoOk);
    r(); const i = setInterval(r, 1000); return () => clearInterval(i);
  }, []);
  autoOk = NATIVE_METERS && natOk != null ? natOk : autoOk;
  return (
    <View style={{ paddingTop: 4 }}>
      <SquelchBar level={m?.level ?? 0} raw={m?.raw} pos={m?.sql ?? -1} gate={m?.gate} auto={auto} onDrag={onDrag} onDragEnd={onDragEnd} />
      {onAuto && (
        <TouchableOpacity disabled={!autoOk} onPress={() => onAuto(!auto)}
          style={[styles.key, auto && styles.keyOn, !autoOk && { opacity: 0.4 }, { marginTop: 8 }]}>
          <Text style={[styles.keyTxt, auto && styles.keyTxtOn]}>AUTO SQUELCH</Text>
        </TouchableOpacity>
      )}
      {/* ★ 12-22 Stuart: the auto squelch's trim — ABOVE NOISE, as the audio menu (shown only while auto is on: off, it sets nothing) */}
      {onAuto && auto && onMargin && (
        <View style={[styles.row, { marginTop: 6 }]}>
          <Text style={[styles.tiny, { width: 46 }]}>ABOVE NOISE</Text>
          <Slider style={{ flex: 1, height: 30 }} minimumValue={4} maximumValue={20} step={1}
            value={Math.max(4, Math.min(20, margin))} onValueChange={(v: number) => onMargin(v)}
            minimumTrackTintColor="#4FD1E8" maximumTrackTintColor="#ffffff30" thumbTintColor="#4FD1E8" />
          <Text style={[styles.unit, { width: 44, textAlign: 'right' }]}>{`+${Math.round(margin)} dB`}</Text>
        </View>
      )}
      <Text style={styles.note}>{auto ? 'The threshold follows the noise. Drag to set it by hand.' : 'Drag the bar to set the squelch; left of the signal is open.'}</Text>
    </View>
  );
}

function NoiseBody({ nr, nb, notch, nrLevel, colour }: WidgetHooks['noise'] & { colour: string }) {
  // ★ ON = FILLED (Stuart 12-22: lit keys read as off when only the text was coloured)
  const k = (label: string, c?: { on: boolean; set: (on: boolean) => void }, dim = false) => c && (
    <TouchableOpacity key={label} onPress={() => c.set(!c.on)}
      style={[styles.key, { flex: 1 }, c.on && !dim && { backgroundColor: colour, borderColor: colour }, dim && { opacity: 0.45 }]}
      accessibilityRole="switch" accessibilityState={{ checked: c.on }}>
      <Text style={[styles.keyTxt, c.on && !dim && { color: '#06201d' }]}>{label}</Text>
    </TouchableOpacity>
  );
  const pct = nrLevel ? Math.round(nrLevel.level * 5) : 0;
  return (
    <View style={{ paddingTop: 2 }}>
      {nrLevel && (<>
        <View style={styles.row}>
          <Text style={[styles.keyTxt, { width: 26 }]}>NR</Text>
          <Slider style={{ flex: 1, height: 30 }} minimumValue={0} maximumValue={100} step={1} value={pct}
            onValueChange={(v: number) => nrLevel.set(v / 5)}
            minimumTrackTintColor={pct > 0 ? colour : '#ffffff30'} maximumTrackTintColor="#ffffff30" thumbTintColor={colour} />
          <Text style={[styles.unit, { width: 40, textAlign: 'right' }]}>{pct <= 0 ? 'Off' : `${pct}%`}</Text>
        </View>
        {/* ★★★ never lit while the slider is off (the audio menu's rule): the preference stays, it lights again with the slider */}
        {nrLevel.auto && (
          <View style={[styles.row, { marginBottom: 6 }]}>
            {k('ADAPTIVE NR', { on: nrLevel.auto.on && pct > 0, set: (on) => { if (pct > 0) nrLevel.auto!.set(on); } }, pct <= 0)}
          </View>
        )}
      </>)}
      <View style={[styles.row, { gap: 6 }]}>
        {!nrLevel && k('NR', nr)}{k('NB', nb)}{k('NOTCH', notch)}
      </View>
    </View>
  );
}

const BANDS = ['25', '40', '63', '100', '160', '250', '400', '630', '1k', '1.6k', '2.5k', '4k', '6.3k', '10k', '16k'];
function SpecBody({ colour, width }: { colour: string; width: number }) {
  const [lv, setLv] = useState<number[]>(() => BANDS.map(() => 0));
  const held = useRef<number[]>(BANDS.map(() => 0));
  useEffect(() => {
    const mod = NativeModules.VibePowerModule as { setAudioAnalyser?: (on: boolean) => void } | undefined;
    if (!mod?.setAudioAnalyser) return;
    const em = new NativeEventEmitter(NativeModules.VibePowerModule);
    let last = 0;
    const sub = em.addListener('VibeAudioBands', (b: { l?: number[]; r?: number[] }) => {
      if (!b?.l || !b?.r) return;
      const n = Date.now(); if (n - last < 40) return; last = n;   // ~25 a second is plenty for a card
      held.current = held.current.map((h, i) => {
        const db = (b.l![i] + b.r![i]) / 2; const v = Math.max(0, Math.min(1, (db + 70) / 60));
        return Math.max(v, h - 0.04);
      });
      setLv(held.current);
    });
    mod.setAudioAnalyser(true);
    return () => { sub.remove(); mod.setAudioAnalyser!(false); };
  }, []);
  const bw = (width - (BANDS.length - 1) * 3) / BANDS.length, H = 80;
  return (
    <View>
      <View style={{ height: H, flexDirection: 'row', alignItems: 'flex-end', gap: 3 }}>
        {lv.map((v, i) => <View key={i} style={{ width: bw, height: Math.max(2, v * H), backgroundColor: colour, opacity: 0.35 + 0.65 * v, borderRadius: 1.5 }} />)}
      </View>
      <View style={[styles.row, { justifyContent: 'space-between', marginTop: 3 }]}>
        <Text style={styles.tiny}>25 Hz</Text><Text style={styles.tiny}>1 kHz</Text><Text style={styles.tiny}>16 kHz</Text>
      </View>
    </View>
  );
}

/** ★★ 12-22 AUDIO WATERFALL — FINE (Stuart: the 15-band version "is far too coarse"). The native analyser's own 4096-point
 *  FFT kept fine (VibePowerModule setAudioAnalyserFine): WF_COLS linear columns from 0 Hz to the top of the listener's audio
 *  filter, ~10 rows a second, newest on top, in the user's waterfall palette; levels follow the audio (its floor low in
 *  the palette, 50 dB above it at the top). One Skia image, redrawn only while the card is open. */
const WF_COLS = 160, WF_ROWS = 90, WF_H = 120;
function WfBody({ colour, width, topHz, palette }: { colour: string; width: number; topHz: number; palette: string }) {
  const lut = useMemo(() => getColorLUT(palette || DEFAULT_PALETTE), [palette]);
  const ring = useRef(new Uint8Array(WF_COLS * WF_ROWS));
  const seq = useRef(0);
  const floor = useRef(NaN);
  const noise = useRef(NaN);
  const [img, setImg] = useState<SkImageT | null>(null);
  const [tick, setTick] = useState(0);
  useEffect(() => {
    const mod = NativeModules.VibePowerModule as { setAudioAnalyser?: (on: boolean) => void; setAudioAnalyserFine?: (hz: number, cols: number) => void } | undefined;
    if (!mod?.setAudioAnalyser || !mod.setAudioAnalyserFine) return;
    const em = new NativeEventEmitter(NativeModules.VibePowerModule);
    const sub = em.addListener('VibeAudioBands', (b: { f?: number[] }) => {
      const f = b?.f; if (!f || f.length !== WF_COLS) return;
      /* ★★ 12-22 LEVELS FROM THE TOP, NOT THE FLOOR (Stuart, 7072 on DAB: "may need to look into the contrast" — solid white
       *  to 15 kHz). The 20th-percentile floor sat in the empty band above the encoder's cut-off, so all the music was 50 dB
       *  over it and saturated. Now: the row's 97th percentile, eased, is the top of the palette and 60 dB under it the
       *  bottom — music's own slope, harmonics and drum hits show as shades, and the cut-off band stays dark. */
      const srt = f.filter((v) => v > -190).sort((a, z) => a - z);
      if (srt.length) {
        const q = srt[Math.min(srt.length - 1, Math.floor(srt.length * 0.97))];
        floor.current = isNaN(floor.current) ? q : floor.current + (q > floor.current ? 0.25 : 0.04) * (q - floor.current);
        // ★★ 12-22 (Stuart, SSB on 40 m: between overs the noise filled the card bright) — the BOTTOM follows the noise too:
        //    the row's 30th percentile, eased slowly, a few dB up, is the palette's floor, so hiss sits dark and a voice
        //    stands out of it. Kept 20–60 dB under the top: never a flat white wall on pure noise, never a cut-off band
        //    above a DAB encoder's edge setting the scale (the reason the top leads).
        const n = srt[Math.floor(srt.length * 0.3)] + 4;
        noise.current = isNaN(noise.current) ? n : noise.current + 0.03 * (n - noise.current);
      }
      const top = isNaN(floor.current) ? -30 : floor.current;
      const lo = Math.max(top - 60, Math.min(top - 20, isNaN(noise.current) ? top - 60 : noise.current));
      const span = top - lo;
      const row = (seq.current % WF_ROWS) * WF_COLS;
      for (let c = 0; c < WF_COLS; c++) {
        const x = (f[c] - lo) / span;   // 0 … 1 from the noise (or 60 dB down) to the top
        const v = f[c] <= -190 || x <= 0 ? 1 : Math.round(1 + Math.pow(Math.min(1, x), 1.4) * 254);
        ring.current[row + c] = v;
      }
      seq.current++;
      setTick((t) => (t + 1) & 0xffff);
    });
    mod.setAudioAnalyser(true);
    return () => { sub.remove(); mod.setAudioAnalyserFine!(0, 0); mod.setAudioAnalyser!(false); };
  }, []);
  // ★ the filter's top decides the span: told again whenever it changes (a new mode, a dragged passband)
  useEffect(() => {
    const mod = NativeModules.VibePowerModule as { setAudioAnalyserFine?: (hz: number, cols: number) => void } | undefined;
    mod?.setAudioAnalyserFine?.(topHz, WF_COLS);
    seq.current = 0; ring.current.fill(0);
  }, [topHz]);
  useEffect(() => {
    const n = Math.min(seq.current, WF_ROWS);
    const rgba = new Uint8Array(WF_COLS * WF_ROWS * 4);
    for (let y = 0; y < WF_ROWS; y++) {
      const o = y * WF_COLS * 4;
      if (y >= n) { for (let c = 0; c < WF_COLS; c++) { rgba[o + c * 4 + 3] = 255; } continue; }
      const src = ((seq.current - 1 - y) % WF_ROWS) * WF_COLS;
      for (let c = 0; c < WF_COLS; c++) {
        const li = ring.current[src + c] * 4, p = o + c * 4;
        rgba[p] = lut[li]; rgba[p + 1] = lut[li + 1]; rgba[p + 2] = lut[li + 2]; rgba[p + 3] = 255;
      }
    }
    const data = Skia.Data.fromBytes(rgba);
    const next = Skia.Image.MakeImage({ width: WF_COLS, height: WF_ROWS, colorType: ColorType.RGBA_8888, alphaType: AlphaType.Opaque }, data, WF_COLS * 4);
    data.dispose();
    setImg((prev) => { if (prev) setTimeout(() => prev.dispose(), 300); return next; });
  }, [tick, lut]);
  useEffect(() => () => { setImg((prev) => { if (prev) setTimeout(() => prev.dispose(), 300); return null; }); }, []);
  const kHz = (hz: number) => (hz >= 1000 ? `${(hz / 1000).toFixed(hz % 1000 ? 1 : 0)} kHz` : `${Math.round(hz)} Hz`);
  return (
    <View>
      <View style={{ height: WF_H, width, backgroundColor: '#000', borderRadius: 3, overflow: 'hidden' }}>
        {img && <Canvas style={StyleSheet.absoluteFill}><SkImage image={img} x={0} y={0} width={width} height={WF_H} fit="fill" /></Canvas>}
      </View>
      <View style={[styles.row, { justifyContent: 'space-between', marginTop: 3 }]}>
        <Text style={styles.tiny}>0</Text><Text style={styles.tiny}>{kHz(topHz / 2)}</Text><Text style={[styles.tiny, { color: colour }]}>{kHz(topHz)}</Text>
      </View>
    </View>
  );
}

const fmtMHz = (hz: number) => (hz >= 1e6 ? `${(hz / 1e6).toFixed(hz % 1000 === 0 ? 3 : 4)} MHz` : `${(hz / 1e3).toFixed(hz % 1000 === 0 ? 0 : 2)} kHz`);

/** ★ 12-22 NOW PLAYING: the station's name + text where RDS / DAB carry them; on any other signal the bookmark the dial
 *  is on, else just the frequency and mode — so the card is never blank. */
const SRC_WORD = { user: 'your bookmark', server: "the server's bookmark", eibi: 'EiBi schedule' } as const;
function NowBody(p: WidgetHooks['now'] & { colour: string }) {
  /* ★★ 12-22 TWO SERVERS (Stuart: "the now playing card should show the double connected servers" — LEFT EAR / RIGHT EAR):
   *  side 0 is the left ear, side 1 the right (dualMix.earIcon); this screen's own side from its live hooks, the other
   *  from the pairing's store (its parked adapter keeps the name and text live). Mono output: both "BOTH EARS". */
  const st = useDual();
  if (st.phase === 'paired' && p.dualId && st.sides.length === 2) {
    return (
      <View style={{ gap: 10 }}>
        {st.sides.map((sd, k) => {
          const me = sd.id === p.dualId;
          const ear = earIcon(st.output, k as 0 | 1);
          const title = me ? (p.name || p.bmName) : sd.nowName || sd.station;
          const sub = me ? (p.text || p.prog) : sd.nowText;
          return (
            <View key={sd.id}>
              <Text style={[styles.tiny, { color: p.colour, letterSpacing: 1 }]}>{ear === 'mono' ? 'BOTH EARS' : ear === 'L' ? 'LEFT EAR' : 'RIGHT EAR'} · {sd.name}</Text>
              <Text style={[styles.nowName, { color: title ? p.colour : '#ffffff99' }]} numberOfLines={1}>{title || 'No station name'}</Text>
              {!!sub && <Text style={styles.nowText} numberOfLines={2}>{sub}</Text>}
              <Text style={styles.tiny}>{fmtMHz(me ? p.freqHz : sd.freqHz)} · {(me ? p.mode : sd.mode).toUpperCase()}</Text>
            </View>
          );
        })}
      </View>
    );
  }
  const { name, text, prog, freqHz, mode, bmName, bmSrc, colour } = p;
  const title = name || bmName;
  const sub = text || prog;
  return (
    <View style={{ paddingTop: 2 }}>
      <Text style={[styles.nowName, { color: title ? colour : '#8a95a0' }]} numberOfLines={2}>{title || 'No station name'}</Text>
      {!!sub && <Text style={styles.nowText} numberOfLines={4}>{sub}</Text>}
      <Text style={[styles.tiny, { marginTop: 5 }]}>{fmtMHz(freqHz)} · {mode.toUpperCase()}{!name && bmName && bmSrc ? ` · ${SRC_WORD[bmSrc]}` : ''}</Text>
    </View>
  );
}

/** ★ 12-22 BOOKMARKS: this server's list; a tap tunes exactly as the frequency card's list does (name, mode, passband). */
function BmBody({ list, tune, save, suggest, colour }: WidgetHooks['bm'] & { colour: string }) {
  const [naming, setNaming] = useState<string | null>(null);
  const [saved, setSaved] = useState('');
  const mine = list.filter((b) => b.mine).length;
  const row = (b: WidgetHooks['bm']['list'][number], i: number) => (
    <TouchableOpacity key={`${b.name}|${b.frequency}|${i}`} onPress={() => tune(i)} style={styles.bmRow} accessibilityLabel={`tune to ${b.name}`}>
      <Text style={[styles.bmName, { color: b.mine ? colour : '#e8ecef' }]} numberOfLines={1}>{b.name}</Text>
      <Text style={styles.tiny}>{fmtMHz(b.frequency)} {b.mode.toUpperCase()}</Text>
    </TouchableOpacity>
  );
  const doSave = () => {
    const n = (naming ?? '').trim(); if (!n) return;
    save(n); setNaming(null); setSaved(n); setTimeout(() => setSaved(''), 2500);
  };
  return (
    <View style={{ gap: 4 }}>
      {naming == null ? (
        <TouchableOpacity onPress={() => setNaming(suggest)} style={[styles.key, { borderColor: colour, marginBottom: 4 }]}
          accessibilityLabel="save a bookmark here">
          <Text style={[styles.keyTxt, { color: colour }]}>{saved ? `SAVED · ${saved}` : '+ SAVE THIS FREQUENCY'}</Text>
        </TouchableOpacity>
      ) : (
        <View style={[styles.row, { gap: 6, marginBottom: 4 }]}>
          <TextInput value={naming} onChangeText={setNaming} autoFocus placeholder="Name" placeholderTextColor="#ffffff55"
            onSubmitEditing={doSave} returnKeyType="done" style={[styles.bmInput, { borderColor: colour }]} />
          <TouchableOpacity onPress={doSave} style={[styles.key, { borderColor: colour, paddingHorizontal: 10 }]}><Text style={[styles.keyTxt, { color: colour }]}>SAVE</Text></TouchableOpacity>
          <TouchableOpacity onPress={() => setNaming(null)} hitSlop={8}><Text style={styles.close}>×</Text></TouchableOpacity>
        </View>
      )}
      {!list.length && <Text style={styles.tiny}>No bookmarks here yet.</Text>}
      {mine > 0 && <Text style={styles.tiny}>YOURS</Text>}
      {list.slice(0, mine).map((b, i) => row(b, i))}
      {list.length > mine && <Text style={[styles.tiny, { marginTop: 4 }]}>THIS SERVER'S</Text>}
      {list.slice(mine, mine + 60).map((b, k) => row(b, mine + k))}
    </View>
  );
}

/** ★ 12-22 PEAK HOLD: the strongest signal (S-units) and the best SNR since the card opened or RESET was tapped —
 *  4 reads a second, only while open. */
function readLevelDbm(bus: MeterBus): number | null {
  if (NATIVE_METERS) { const v = meterRead()?.levelDbm; return v != null && isFinite(v) ? v : null; }
  const v = bus.value?.level; return v != null && isFinite(v) && v < 0 && bus.value.active !== false ? v : null;
}
const sText = (dbm: number) => { const s = (dbm + 127) / 6; if (s <= 9) return `S ${Math.max(0, Math.round(s))}`; return `S 9+${Math.round(dbm + 73)}`; };
function PeakBody({ bus, colour }: { bus: MeterBus; colour: string }) {
  const [pk, setPk] = useState<{ lv: number | null; snr: number | null; at: number }>({ lv: null, snr: null, at: Date.now() });
  useEffect(() => {
    const i = setInterval(() => {
      const lv = readLevelDbm(bus), sn = readSnr(bus);
      setPk((p) => {
        const nl = lv != null && (p.lv == null || lv > p.lv) ? lv : p.lv;
        const ns = sn != null && (p.snr == null || sn > p.snr) ? sn : p.snr;
        return nl === p.lv && ns === p.snr ? p : { ...p, lv: nl, snr: ns };
      });
    }, 250);
    return () => clearInterval(i);
  }, [bus]);
  const z = NATIVE_METERS && meterRead()?.barMap === 'snrpk' ? SIG_BAR_ZONES_SNR_PK : SIG_BAR_ZONES_SNR;
  const sc = pk.snr == null ? '#8a95a0' : pk.snr < z.redTo ? '#E5322B' : pk.snr < z.greenAt ? '#F5A623' : '#3DDC57';
  const mins = Math.floor((Date.now() - pk.at) / 60000);
  return (
    <View style={{ gap: 6 }}>
      <View style={[styles.row, { justifyContent: 'space-between' }]}>
        <Text style={styles.tiny}>SIGNAL</Text>
        <Text style={[styles.peakBig, { color: colour }]}>{pk.lv == null ? '—' : `${sText(pk.lv)}`}<Text style={styles.tiny}>{pk.lv == null ? '' : `  ${Math.round(pk.lv)} dBm`}</Text></Text>
      </View>
      <View style={[styles.row, { justifyContent: 'space-between' }]}>
        <Text style={styles.tiny}>SNR</Text>
        <Text style={[styles.peakBig, { color: sc }]}>{pk.snr == null ? '—' : pk.snr.toFixed(1)}<Text style={styles.tiny}>{pk.snr == null ? '' : ' dB'}</Text></Text>
      </View>
      <View style={[styles.row, { justifyContent: 'space-between' }]}>
        <Text style={styles.tiny}>held {mins < 1 ? 'under a minute' : `${mins} min`}</Text>
        <TouchableOpacity onPress={() => setPk({ lv: null, snr: null, at: Date.now() })} style={[styles.key, { borderColor: colour, paddingHorizontal: 12 }]}
          accessibilityLabel="reset peak hold"><Text style={[styles.keyTxt, { color: colour }]}>RESET</Text></TouchableOpacity>
      </View>
    </View>
  );
}

function VolBody({ colour }: { colour: string }) {
  const mac = useMacAudio();
  return (
    <View>
      <View style={styles.row}>
        <Slider style={{ flex: 1, height: 34 }} minimumValue={0} maximumValue={1} value={mac.state.volume}
          onValueChange={setMacAudioVolume} minimumTrackTintColor={colour} maximumTrackTintColor="#ffffff30" thumbTintColor={colour} />
        <Text style={[styles.unit, { width: 42, textAlign: 'right' }]}>{Math.round(mac.state.volume * 100)}%</Text>
      </View>
      <TouchableOpacity onPress={toggleMacAudioMute} style={[styles.key, mac.state.muted && styles.keyMute]}>
        <Text style={[styles.keyTxt, mac.state.muted && { color: '#fff' }]}>{mac.state.muted ? 'MUTED' : 'MUTE'}</Text>
      </TouchableOpacity>
    </View>
  );
}

/** ★★ 12-22 Stuart: UTC, then the time LOCAL TO YOU (head and shoulders) and LOCAL TO THE SERVER (the status row's node mark);
 *  when the two are the same zone they share one line with both marks, to save room. */
function ClockBody({ srvTz }: { srvTz: WidgetHooks['srvTz'] }) {
  const [now, setNow] = useState(() => new Date());
  useEffect(() => { const i = setInterval(() => setNow(new Date()), 1000); return () => clearInterval(i); }, []);
  const p = (n: number) => String(n).padStart(2, '0');
  const utc = `${p(now.getUTCHours())}:${p(now.getUTCMinutes())}:${p(now.getUTCSeconds())}`;
  const myOff = -now.getTimezoneOffset();
  const myAbbr = now.toLocaleDateString([], { timeZoneName: 'short' }).split(', ')[1] || '';
  const hm = (offMin: number) => { const a = new Date(now.getTime() + offMin * 60_000); return `${p(a.getUTCHours())}:${p(a.getUTCMinutes())}`; };
  const srv = srvTz.offsetMin == null ? null : serverZoneAt(now, srvTz.id, srvTz.offsetMin, srvTz.abbr ?? '');
  const same = !!srv && srv.offsetMin === myOff;
  const C = '#CFD8DC';
  const line = (marks: React.ReactNode, t: string, z: string) => (
    <View style={[styles.row, { marginTop: 4, gap: 6 }]}>
      <View style={[styles.row, { gap: 3, minWidth: 30 }]}>{marks}</View>
      <Text style={styles.mid}>{t}</Text><Text style={styles.unit}>{z}</Text>
    </View>
  );
  const you = <PersonIcon key="you" colour={C} />;
  const node = <SectionIcon key="srv" name="instance" size={14} color={C} />;
  return (
    <View>
      <Text style={styles.huge}>{utc}<Text style={styles.unit}> UTC</Text></Text>
      {same ? line([you, node], hm(myOff), myAbbr)
        : (<>
          {line([you], hm(myOff), myAbbr)}
          {srv && line([node], hm(srv.offsetMin), srv.abbr)}
        </>)}
      <Text style={styles.note}>{now.toISOString().slice(0, 10)}</Text>
    </View>
  );
}

const GAL_KINDS: { k: string; label: string }[] = [{ k: 'sstv', label: 'SSTV' }, { k: 'wefax', label: 'WEFAX' }, { k: 'navtex', label: 'NAVTEX' }];
let galKind = 'sstv';
type GalItem = { f: string; k: string; t: number; hz?: number; title?: string };
function GalleryBody({ base, readAuth, onOpen, colour, width }: WidgetHooks['gallery'] & { colour: string; width: number }) {
  const [kind, setKind] = useState(galKind);
  const [item, setItem] = useState<GalItem | null | undefined>(undefined);
  const [text, setText] = useState('');
  const [ar, setAr] = useState(0.8);
  useEffect(() => {
    let live = true;
    const load = async () => {
      try {
        const r = await fetch(withReadAuth(`${base}/vibeserver/gallery.json?offset=0&limit=1&kind=${kind}&nosum=1`, readAuth), { cache: 'no-store' } as any);
        const j = await r.json();
        const it: GalItem | null = Array.isArray(j?.items) && j.items.length ? j.items[0] : null;
        if (!live) return;
        setItem((old) => (old && it && old.f === it.f ? old : it));
        if (it && !/\.(png|jpg)$/i.test(it.f)) {
          const tr = await fetch(withReadAuth(`${base}/vibeserver/gallery/file/${encodeURIComponent(it.f)}`, readAuth));
          const s = await tr.text(); if (live) setText(s.slice(0, 600));
        }
      } catch { if (live) setItem(null); }
    };
    load(); const i = setInterval(load, 20_000);   // ★ only while the card is open
    return () => { live = false; clearInterval(i); };
  }, [base, readAuth, kind]);
  const url = item && /\.(png|jpg)$/i.test(item.f) ? withReadAuth(`${base}/vibeserver/gallery/file/${encodeURIComponent(item.f)}`, readAuth) : null;
  useEffect(() => { if (url) Image.getSize(url, (w, h) => setAr(h / w), () => {}); }, [url]);
  const when = item ? new Date(item.t * 1000) : null;
  return (
    <View>
      <View style={[styles.row, { gap: 5, marginBottom: 6 }]}>
        {GAL_KINDS.map((g) => (
          <TouchableOpacity key={g.k} onPress={() => { galKind = g.k; setKind(g.k); setItem(undefined); setText(''); }}
            style={[styles.key, { flex: 1, paddingVertical: 4 }, kind === g.k && { backgroundColor: colour + '33', borderColor: colour }]}>
            <Text style={[styles.keyTxt, { fontSize: 10 }, kind === g.k && { color: colour }]}>{g.label}</Text>
          </TouchableOpacity>
        ))}
      </View>
      {item === undefined ? <Text style={styles.note}>Loading…</Text>
        : item === null ? <Text style={styles.note}>Nothing in this server's gallery yet.</Text>
        : (
          <TouchableOpacity onPress={onOpen} activeOpacity={0.8} accessibilityLabel="open the gallery">
            {url ? <Image source={{ uri: url }} style={{ width, height: Math.min(220, width * ar), borderRadius: 4, backgroundColor: '#000' }} resizeMode="contain" />
                 : <Text style={styles.mono} numberOfLines={12}>{text}</Text>}
            <Text style={styles.note}>{`${when!.toISOString().slice(11, 16)} UTC${item.hz ? ` · ${(item.hz / 1e3).toFixed(1)} kHz` : ''} · tap for the gallery`}</Text>
          </TouchableOpacity>
        )}
    </View>
  );
}

const styles = StyleSheet.create({
  rail: { position: 'absolute', width: TAB_W, zIndex: 300 },
  tab: { width: TAB_W, height: TAB_H, alignItems: 'center', justifyContent: 'center', backgroundColor: '#0d130fe6', borderWidth: 1.2 },
  card: { position: 'absolute', zIndex: 301, backgroundColor: '#0b100cf2', borderWidth: 1.2, borderRadius: 10, padding: 10,
          shadowColor: '#000', shadowOpacity: 0.5, shadowRadius: 8, shadowOffset: { width: 0, height: 3 }, elevation: 12 },
  head: { flexDirection: 'row', alignItems: 'center', gap: 6, marginBottom: 6 },
  title: { flex: 1, fontSize: 11, fontWeight: '700', letterSpacing: 1 },
  close: { color: '#ffffffaa', fontSize: 20, lineHeight: 20, paddingHorizontal: 2 },
  row: { flexDirection: 'row', alignItems: 'center' },
  big: { color: '#fff', fontSize: 22, fontWeight: '700', fontVariant: ['tabular-nums'] },
  mid: { color: '#fff', fontSize: 17, fontWeight: '700', fontVariant: ['tabular-nums'] },
  huge: { color: '#fff', fontSize: 28, fontWeight: '700', fontVariant: ['tabular-nums'] },
  unit: { color: '#ffffffaa', fontSize: 12 },
  note: { color: '#ffffff99', fontSize: 11, marginTop: 5, lineHeight: 15 },
  tiny: { color: '#ffffff77', fontSize: 9 },
  mono: { color: '#e8ecef', fontSize: 10, fontFamily: 'Menlo', lineHeight: 13 },
  key: { borderWidth: 1, borderColor: '#ffffff40', borderRadius: 6, paddingVertical: 7, alignItems: 'center' },
  keyOn: { backgroundColor: '#4FD1E833', borderColor: '#4FD1E8' },
  keyMute: { backgroundColor: '#B3261E', borderColor: '#ff5a4f' },
  keyTxt: { color: '#ffffffcc', fontSize: 11, fontWeight: '700', letterSpacing: 0.8 },
  keyTxtOn: { color: '#4FD1E8' },
  recBtn: { width: 58, height: 58, borderRadius: 29, borderWidth: 3, borderColor: '#E6E9EC', alignItems: 'center', justifyContent: 'center', marginBottom: 6 },
  recBtnOn: { borderColor: '#ff5a4f' },
  recDot: { width: 30, height: 30, borderRadius: 15, backgroundColor: '#E5322B' },
  stopSq: { width: 22, height: 22, borderRadius: 3, backgroundColor: '#E5322B' },
  nowName: { fontSize: 17, fontWeight: '700' },
  nowText: { color: '#e8ecef', fontSize: 12, lineHeight: 16, marginTop: 4 },
  bmRow: { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', gap: 8, paddingVertical: 6, paddingHorizontal: 8,
           borderRadius: 6, backgroundColor: '#ffffff0d' },
  bmName: { flex: 1, fontSize: 12, fontWeight: '700' },
  bmInput: { flex: 1, color: '#fff', fontSize: 12, borderWidth: 1, borderRadius: 6, paddingHorizontal: 8, paddingVertical: 5 },
  peakBig: { fontSize: 19, fontWeight: '700', fontVariant: ['tabular-nums'] },
});
