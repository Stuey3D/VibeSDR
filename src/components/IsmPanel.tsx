/**
 * ISM on a VibeServer (V12, docs/v12/ISM-DECODER.md) — the box over the lower waterfall, the web client's IsmBox.
 *
 *   header: the band · BANDS (the list — beta72, replacing ◀ ▶) · BIG/SMALL · MAP · EXIT ISM
 *   the status: "433.92 MHz ISM · 6 devices · 41 bursts (3 unidentified) · gain 33.8 dB auto · capture 100 %"
 *   chips:  ALL WEATHER TPMS SENSOR DOORBELL ENERGY KEY FOB METER · KM/H|MPH · PSI|KPA|BAR
 *   ★ V12 meters (wM-Bus, 868 band): a tap on a meter's row opens its detail (mode, signal, reception, readings)
 *   ★ V12 LoRa (docs/v12/LORA-MESH.md): MESHTASTIC / MESHCORE / LORAWAN chips, a tap on a node opens its detail (radio,
 *     hardware, battery, position, range, its recent public messages), MESSAGES lists the public messages, and MAP (in the
 *     header, only while something listed has a position — no dead key) opens the nodes on the map (MapOverlay 'ism')
 *   list:   newest first (the server's order), "now / 12 s / 3 min" last heard, the readable line in the listener's units
 *
 * ★★ THE WATERFALL STAYS LIVE above it — the bursts on it are half of what the mode is for (Stuart). So this is a box, not
 *    a full screen like ADS-B's map.
 * ★★ THE SERVER OWNS THE BAND (the shared-dial contract): ◀ ▶ send a step, the next report says where the radio is; they
 *    grey at the ends (the server clamps, so a press there would be a dead send). The deck's own tune keys / drum / pad
 *    step bands too (SDRScreen ismStep).
 * ★★★ PRIVACY IS THE SERVER'S: a TPMS or a key fob arrives as "TPMS #2" / "Key fob #3" — no ID, no code.
 * ★ NO ✕, for the DAB box's reason: closing the window would leave the receiver in a mode with nothing on screen to control
 *   it. EXIT ISM leaves the mode and the box together. After a refusal (nothing to leave) the key reads CLOSE.
 * ★ The decoder font throughout (DecoderShell) — the display font is for the main controls only. Pure logic: services/ism.ts.
 */
import { useEffect, useRef, useState } from 'react';
import { ScrollView, StyleSheet, Text, TouchableOpacity, View, useWindowDimensions } from 'react-native';
import AsyncStorage from '@react-native-async-storage/async-storage';
import { DecoderShell, DecoderHeader, DecoderTitle, DecoderKey, DecoderBody, DECODER_FONT, decoderBodyInset,
         useDecoderTokens, useDecoderStyles, engraveStyle, type DecoderTokens } from './DecoderShell';
import { scrollLane } from '../constants/popupTokens';
import { captureRegion, capturedRegion, useKeyboardMode, useListNav, useNavFocus } from './PanelNav';
import { screenNavRef, screenNavFocus } from './ScreenNav';
import { ISM_KINDS, ismAged, ismAgo, ismBandLabel, ismBandText, ismEmptyText, ismLine, ismMeterDetail, ismRows, ismStatus, nextPressure, parseIsmPrefs,
         ismNavKeys, ismLoraDetail, ismMsgLines, ismOnMap, ismPosSplit, ismMapLabel, ismUnkRows, LORA_KINDS, type IsmDevice, type IsmNavKey, type IsmReport,
         type IsmUnits, type IsmBand, ISM_PREF_KEY, ismMilesSet, ismPage } from '../services/ism';
import IsmBandSheet from './IsmBandSheet';
import { SnrChip } from './SnrChip';   // ★ beta96 the colour-coded SNR per message
import { ismSnrMode, loraSnrMode } from '../utils/snrColour';

const ISM_MAX_W = 760;
const PREF_KEY = ISM_PREF_KEY;   // ★★ beta96 shared with the mesh maps (ismMilesSet)

export interface IsmPanelProps {
  report: IsmReport | null;
  /** The server's refusal (`ism_error`), shown in the body. */
  error?: string;
  /** True while the receiver is in ISM; false after a refusal (the exit key then only closes). */
  on: boolean;
  onExit: () => void;
  /** ★★ V12 THE ONLY MODE: the note ("ADS-B only on this receiver") when this mode is the receiver's only one — EXIT is
   *  not drawn (CLOSE puts the box away; the mode carries on). */
  only?: string;
  /** ★ beta72 (Stuart 11-13): the BANDS list replaces the box's ◀ ▶, which only duplicated the main tune keys. Every band
   *  this radio reaches, with its region; a pick jumps there (the screen's stepper — one retune). */
  bands: IsmBand[];
  currentBand: string;
  onPickBand: (id: string) => void;
  bottomOffset: number;
  tall: boolean;
  onTall: (v: boolean) => void;
  topLimit?: number;
  topSafe?: number;
  /** ★ V12: MAP — the nodes with a position on the map. Null where there is no map (Apple TV): the key is not drawn.
   *  ★ `key`: a node's position link in the list (Stuart, 2026-11-01: "make the coordinates clickable") — the map opens on
   *  that node, selected, its card open. Undefined = the MAP key (every node, fitted). */
  onMap?: ((key?: string) => void) | null;
  /** ★ beta92 the gallery holds nodes of this band heard in the last 24 h — MAP is offered for them too. */
  remembered?: boolean;
  /** The receiver's position (range and bearing in a node's detail). */
  rx?: { lat: number; lon: number } | null;
}

export default function IsmPanel(p: IsmPanelProps) {
  const s = useDecoderStyles(makeStyles);
  const tk = useDecoderTokens();
  const { height: winH } = useWindowDimensions();
  const [filter, setFilter] = useState('all');
  const [openKey, setOpenKey] = useState('');
  const [bandsOpen, setBandsOpen] = useState(false);   // ★ beta72: the BANDS list (IsmBandSheet)   // ★ the meter row whose detail is open
  const [units, setUnits] = useState<IsmUnits>({ mph: false, pressure: 'psi' });
  useEffect(() => {
    AsyncStorage.getItem(PREF_KEY).then((v) => { const pr = parseIsmPrefs(v); setFilter(pr.filter); setUnits(pr.units); ismMilesSet(pr.units.mph); }).catch(() => {});
  }, []);
  const save = (f: string, u: IsmUnits) => {
    AsyncStorage.setItem(PREF_KEY, JSON.stringify({ filter: f, mph: u.mph, pressure: u.pressure })).catch(() => {});
  };
  const pickFilter = (f: string) => { setFilter(f); setPage(0); save(f, units); };
  const pickUnits = (u: IsmUnits) => { setUnits(u); save(filter, u); ismMilesSet(u.mph); };   // ★★ beta96 the mesh maps follow

  /* ★ The DAB box's sizing (AdsbPanel): SMALL 230 or the room down from topLimit; BIG up to the status row, offered only
   *  where it gains 40 pt. The header here is two rows (keys, then the status), and the chips a third. */
  const HEADER_H = 46 + 22 + 40;
  const smallBody = p.topLimit != null
    ? Math.max(90, winH - p.bottomOffset - p.topLimit - HEADER_H - decoderBodyInset(tk)) : 200;
  const bigBody = p.topSafe != null
    ? Math.max(120, winH - p.bottomOffset - p.topSafe - HEADER_H - decoderBodyInset(tk))
    : Math.max(120, winH - p.bottomOffset - 300);
  const bigUseful = bigBody >= smallBody + 40;
  const tall = p.tall && bigUseful;
  const bodyH = Math.round(tall ? bigBody : smallBody);

  /* ★ V12: between reports — 5 s apart on a busy meter band (local_sdr_shim.cpp ismTick) — the ages tick on here */
  const [arrived, setArrived] = useState(0);
  const [, setTick] = useState(0);
  useEffect(() => { setArrived(Date.now()); }, [p.report]);
  useEffect(() => { const t = setInterval(() => setTick((n) => n + 1), 1000); return () => clearInterval(t); }, []);
  const r = p.report && arrived ? ismAged(p.report, Math.floor((Date.now() - arrived) / 1000)) : p.report;
  /* ★★ 12-12 PAGES (Stuart 12-12: "scroll 100 then the rest are pages" — a radio with ~964 nodes drew every row each
   *  second): `rows` is the page shown; every row index below (keys, rowY, rowsRef) is the page's own. */
  const [page, setPage] = useState(0);
  const allRows = ismRows(r, filter);
  const pg = ismPage(allRows.length, page);
  const rows = allRows.slice(pg.from, pg.to);
  const msgLines = filter === 'msgs' ? ismMsgLines(r, p.bands) : [];
  const unkRows = filter === 'unk' ? ismUnkRows(r) : [];   // ★ beta94 UNIDENTIFIED
  const canMap = !!p.onMap && !p.error && !!r && (!!p.remembered || r.devices.some(ismOnMap));
  // ★ a row with a detail: a meter, or a LoRa row (a node / a LoRaWAN device)
  const detailOf = (d: IsmDevice): string[] => (d.kind === 'meter' ? ismMeterDetail(d) : LORA_KINDS.includes(d.kind) ? ismLoraDetail(d, p.rx ?? null, true, units.mph) : []);
  const rowsRef = useRef(rows);
  rowsRef.current = rows;
  const band = p.error ? 'not available' : r ? ismBandText(r) : 'finding the band…';

  /* ── BY PAD AND KEYBOARD (the DAB box's rule): the box TAKES the keys once on arrival when they are in use (the band is
   *  the tuning, so the box IS the interface); the arrows walk ismNavKeys, Enter presses, Back hands the keys back to the
   *  screen — whose highlight can come back to it ('ismBox'), Enter taking them again. A touch hands them back too. The
   *  screen's tune keys still step bands from anywhere. ── */
  const kbOn = useKeyboardMode();
  const ring = useNavFocus().ring;
  const [grab, setGrab] = useState(false);
  const autoGrabbed = useRef(false);
  useEffect(() => { if (grab) captureRegion('ism'); else if (capturedRegion() === 'ism') captureRegion(null); }, [grab]);
  useEffect(() => () => { if (capturedRegion() === 'ism') captureRegion(null); }, []);
  useEffect(() => {
    if (!kbOn) { setGrab(false); return; }
    if (autoGrabbed.current) return;
    autoGrabbed.current = true;
    setGrab(true);
  }, [kbOn]);
  // ★ the rows whose line carries a position link (only where there is a map to open)
  const posRows = p.onMap && !p.error && r && filter !== 'msgs'
    ? rows.map((d, i) => (ismOnMap(d) && ismPosSplit(ismLine(d, units)) ? i : -1)).filter((i) => i >= 0) : [];
  const keys = ismNavKeys({ on: p.on, bands: p.bands.length > 1, big: bigUseful, chips: !p.error, rows: p.error || !r ? 0 : rows.length, map: canMap, pos: posRows,
    prev: !p.error && !!r && filter !== 'msgs' && filter !== 'unk' && pg.page > 0, next: !p.error && !!r && filter !== 'msgs' && filter !== 'unk' && pg.page < pg.pages - 1 });
  const nav = useRef({ keys, filter, units }); nav.current = { keys, filter, units };
  const listRef = useRef<ScrollView | null>(null);
  const rowY = useRef<number[]>([]);
  const turnPage = (d: number) => { setPage(pg.page + d); setOpenKey(''); rowY.current = []; listRef.current?.scrollTo({ y: 0, animated: false }); };
  const press = (k: IsmNavKey) => {
    const { units: u } = nav.current;
    if (k === 'bands') { if (p.bands.length > 1) setBandsOpen(true); }
    else if (k === 'big') p.onTall(!tall);
    else if (k === 'map') p.onMap?.();
    else if (k.startsWith('p:')) { const d = rowsRef.current[Number(k.slice(2))]; if (d) p.onMap?.(d.key); }
    else if (k === 'exit') { setGrab(false); p.onExit(); }
    else if (k === 'pg:prev' || k === 'pg:next') turnPage(k === 'pg:next' ? 1 : -1);
    else if (k === 'u:speed') pickUnits({ ...u, mph: !u.mph });
    else if (k === 'u:pressure') pickUnits({ ...u, pressure: nextPressure(u.pressure) });
    else if (k.startsWith('k:')) pickFilter(k.slice(2));
    else if (k.startsWith('r:')) {
      // ★ Enter on a METER row opens / closes its detail (the touch press's twin); other rows are read, not pressed
      const d = rowsRef.current[Number(k.slice(2))];
      if (d && (d.kind === 'meter' || LORA_KINDS.includes(d.kind))) setOpenKey((o) => (o === d.key ? '' : d.key));
    }
  };
  const chipsRef = useRef<ScrollView | null>(null);
  const chipX = useRef<Record<string, number>>({});
  const focus = useListNav(
    grab && !bandsOpen, keys.length,   // ★ the BANDS list owns the keys while it is open
    (i) => { const k = nav.current.keys[i]; if (k) press(k.key); },
    (i) => {
      const k = nav.current.keys[i];
      if (k && (k.key.startsWith('k:') || k.key.startsWith('u:'))) {
        const x = chipX.current[k.key];   // ★ the chips scroll sideways on a phone — bring the highlighted one into view
        if (x != null) chipsRef.current?.scrollTo({ x: Math.max(0, x - 40), animated: false });
        return;
      }
      if (!k || !(k.key.startsWith('r:') || k.key.startsWith('p:'))) return;
      const y = rowY.current[Number(k.key.slice(2))];
      if (y != null) listRef.current?.scrollTo({ y: Math.max(0, y - 40), animated: false });
    },
    undefined,
    () => { setGrab(false); screenNavFocus('ismBox'); return true; },   // ★ 12-23 the highlight back on the box
    { rowOf: (i) => nav.current.keys[i]?.row ?? 0, startAt: Math.max(0, keys.findIndex((k) => k.key === 'exit')) },
  );
  const hl = (k: IsmNavKey) => (grab && keys[focus]?.key === k ? { borderColor: ring, borderWidth: 2 } : null);

  return (
    <DecoderShell bottom={p.bottomOffset} maxWidth={ISM_MAX_W} tall={tall} borderColor={grab ? ring : undefined}>
      <View pointerEvents="none" style={StyleSheet.absoluteFill} ref={screenNavRef('ismBox', () => setGrab(true))} />
      <DecoderHeader>
        <View style={[s.dot, p.on && !!r?.devices.length && s.dotOn]} />
        <DecoderTitle>ISM</DecoderTitle>
        {/* ★ The band name gives way, never the keys: EXIT must always be reachable (the DAB box's SE lesson). */}
        <View style={s.bandRow}>
          <Text style={s.band} numberOfLines={1}>{band}</Text>
          {p.on && p.bands.length > 1 && <DecoderKey onPress={() => setBandsOpen(true)} label="BANDS" style={hl('bands')}
                               accessibilityLabel="Every ISM band this receiver reaches, and where each is used" />}
        </View>
        {bigUseful && <DecoderKey active={tall} onPress={() => p.onTall(!tall)} label={tall ? 'SMALL' : 'BIG'} style={hl('big')} />}
        {canMap && <DecoderKey onPress={() => p.onMap?.()} label="MAP" style={hl('map')}
                               accessibilityLabel="Everything heard with a position, on a map" />}
        <DecoderKey onPress={p.onExit} label={p.on && !p.only ? 'EXIT ISM' : 'CLOSE'} style={hl('exit')}
                    accessibilityLabel={p.on && !p.only ? 'Leave ISM — the receiver goes back to where it was' : 'Close'} />
      </DecoderHeader>
      {/* ★★ V12 THE ONLY MODE: no EXIT — say why once, so nobody hunts for it (CLOSE only puts the box away) */}
      {!!p.only && <Text style={{ color: '#ffffff', opacity: 0.75, fontSize: 11, paddingHorizontal: 10, paddingBottom: 4 }} accessibilityRole="text">{p.only}</Text>}
      {!!r && !p.error && <Text style={s.status} numberOfLines={1}>{ismStatus(r)}</Text>}
      {!p.error && (
        <ScrollView ref={chipsRef} horizontal showsHorizontalScrollIndicator={false} style={s.chips} contentContainerStyle={s.chipsIn}
                    keyboardShouldPersistTaps="handled">
          {ISM_KINDS.map((k) => (
            <Chip key={k.id} s={s} label={k.label} on={filter === k.id} onPress={() => pickFilter(k.id)} hl={hl(`k:${k.id}`)}
                  onX={(x) => { chipX.current[`k:${k.id}`] = x; }} />
          ))}
          <View style={s.gap} />
          <Chip s={s} label={units.mph ? 'MPH' : 'KM/H'} on={false} a11y="Speed and distance units: km/h and km, or mph and miles (the mesh maps too)"
                onPress={() => pickUnits({ ...units, mph: !units.mph })} hl={hl('u:speed')} onX={(x) => { chipX.current['u:speed'] = x; }} />
          <Chip s={s} label={units.pressure.toUpperCase()} on={false} a11y="Tyre pressure units"
                onPress={() => pickUnits({ ...units, pressure: nextPressure(units.pressure) })} hl={hl('u:pressure')} onX={(x) => { chipX.current['u:pressure'] = x; }} />
        </ScrollView>
      )}
      <DecoderBody>
        <ScrollView ref={listRef} style={{ maxHeight: bodyH, ...(tall ? { height: bodyH } : null) }} contentContainerStyle={scrollLane}
                    showsVerticalScrollIndicator>
          {p.error ? (
            <Text style={s.note}>{p.error}</Text>
          ) : !r ? (
            <Text style={s.note}>Taking the receiver to the ISM band…</Text>
          ) : filter === 'unk' ? (unkRows.length ? unkRows.map((u, i) => (
            /* ★★ beta94 UNIDENTIFIED: steady carriers, then the bursts nothing named — each described; the owner's IQ link */
            <View key={u.key} style={[s.row, i % 2 === 0 && s.rowAlt]}>
              <Text style={s.ago} numberOfLines={1}>{ismAgo(u.ago)}</Text>
              <Text style={s.rowBand} numberOfLines={1}>{ismBandLabel(u.hz, p.bands)}</Text>
              <View style={s.txtCol}>
                <Text style={s.txt}>{u.text}</Text>
              </View>
              <View style={s.snrCol}><SnrChip mode="ism" db={u.snr} /></View>
            </View>
          )) : <Text style={s.note}>{ismEmptyText(filter)}</Text>
          ) : filter === 'msgs' ? (msgLines.length ? msgLines.map((m, i) => (
            <View key={i} style={[s.row, i % 2 === 0 && s.rowAlt]}>
              <Text style={s.ago} numberOfLines={1}>{m.ago}</Text>
              <Text style={s.rowBand} numberOfLines={1}>{m.band}</Text>
              <View style={s.txtCol}><Text style={s.txt}>{m.text}</Text></View>
              {/* ★ beta96 the frame's SNR, coloured by its margin over that spreading factor's threshold */}
              <View style={s.snrCol}>{loraSnrMode(m.sf) ? <SnrChip mode={loraSnrMode(m.sf)!} db={m.snr} /> : null}</View>
            </View>
          )) : <Text style={s.note}>{ismEmptyText(filter)}</Text>
          ) : rows.length ? <>{rows.map((d, i) => {
            const detail = detailOf(d);
            const meter = detail.length > 0;
            const open = meter && openKey === d.key;
            const label = `${ismLine(d, units)}, heard ${ismAgo(d.seen)}${d.seen >= 2 ? ' ago' : ''}, `
              + `${(d.freq / 1e6).toFixed(3)} megahertz, ${Math.round(d.snr)} dB over the noise, ${d.count} ${d.count === 1 ? 'time' : 'times'}`;
            // ★★ the position as a link (the QRZ callsign links' look, CwView CallLink): the map, on this node
            const line = ismLine(d, units);
            const sp = p.onMap && ismOnMap(d) ? ismPosSplit(line) : null;
            const posHl = grab && keys[focus]?.key === `p:${i}`;
            const body = (
              <>
                <Text style={s.ago} numberOfLines={1}>{ismAgo(d.seen)}</Text>
                <Text style={s.rowBand} numberOfLines={1}>{ismBandLabel(d.freq, p.bands)}</Text>
                <View style={s.txtCol}>
                  {sp ? (
                    <Text style={s.txt}>{sp.pre}<Text style={[s.txt, s.posLink, posHl && { backgroundColor: ring, color: '#000' }]} suppressHighlighting={false}
                      accessibilityRole="link" accessibilityLabel={`Show ${ismMapLabel(d)} on the map`}
                      onPress={(e: any) => { e?.stopPropagation?.(); p.onMap?.(d.key); }}>{sp.pos}</Text>{sp.post}</Text>
                  ) : <Text style={s.txt}>{line}</Text>}
                  {open && detail.map((t, k) => <Text key={k} style={s.detail}>{t}</Text>)}
                </View>
                {/* ★ beta92 (Stuart 11-23): each reading's SNR, measured per burst by the server — blank where not known.
                     ★★ beta96 the shared chip (src/utils/snrColour.ts): coloured by the margin over THIS row's threshold — a
                     sensor's burst gate, a LoRa node's spreading factor (a LoRa SNR below zero is shown, never hidden) */}
                <View style={s.snrCol}>{ismSnrMode(d.kind, d.sf) ? <SnrChip mode={ismSnrMode(d.kind, d.sf)!} db={LORA_KINDS.includes(d.kind) || d.snr > 0 ? d.snr : undefined} /> : null}</View>
              </>
            );
            // ★ a meter row opens its detail on a press; every other row is read, not pressed
            return meter ? (
              <TouchableOpacity key={d.key || String(i)} style={[s.row, i % 2 === 0 && s.rowAlt, hl(`r:${i}`)]} activeOpacity={0.7}
                                onLayout={(e) => { rowY.current[i] = e.nativeEvent.layout.y; }}
                                onPress={() => setOpenKey(open ? '' : d.key)} accessibilityRole="button"
                                accessibilityLabel={open ? `${label}. ${detail.join('. ')}` : label}
                                accessibilityHint={d.kind === 'meter' ? "Shows the meter's detail" : 'Shows the detail'}
                                // ★ a screen reader reaches the position link as the row's action (the row groups its text)
                                accessibilityActions={sp ? [{ name: 'showOnMap', label: `Show ${ismMapLabel(d)} on the map` }] : undefined}
                                onAccessibilityAction={sp ? (ev) => { if (ev.nativeEvent.actionName === 'showOnMap') p.onMap?.(d.key); } : undefined}>
                {body}
              </TouchableOpacity>
            ) : (
              <View key={d.key || String(i)} style={[s.row, i % 2 === 0 && s.rowAlt, hl(`r:${i}`)]}
                    onLayout={(e) => { rowY.current[i] = e.nativeEvent.layout.y; }} accessibilityLabel={label}>
                {body}
              </View>
            );
          })}{pg.pages > 1 ? (
            <View style={s.pager}>
              <TouchableOpacity style={[s.pageKey, hl('pg:prev'), pg.page === 0 && s.pageKeyOff]} disabled={pg.page === 0} onPress={() => turnPage(-1)}
                                accessibilityRole="button" accessibilityLabel="Previous page"><Text style={s.pageKeyTxt}>{'\u2039 PREV'}</Text></TouchableOpacity>
              <Text style={s.pageTxt}>{`${pg.from + 1}\u2013${pg.to} of ${allRows.length} \u00b7 page ${pg.page + 1} of ${pg.pages}`}</Text>
              <TouchableOpacity style={[s.pageKey, hl('pg:next'), pg.page >= pg.pages - 1 && s.pageKeyOff]} disabled={pg.page >= pg.pages - 1} onPress={() => turnPage(1)}
                                accessibilityRole="button" accessibilityLabel="Next page"><Text style={s.pageKeyTxt}>{'NEXT \u203a'}</Text></TouchableOpacity>
            </View>
          ) : null}</> : (
            <Text style={s.note}>{ismEmptyText(filter)}</Text>
          )}
        </ScrollView>
      </DecoderBody>
      <IsmBandSheet visible={bandsOpen} bands={p.bands} currentId={p.currentBand}
                    onPick={(id) => { if (id !== p.currentBand) p.onPickBand(id); }} onClose={() => setBandsOpen(false)} />
    </DecoderShell>
  );
}

type S = ReturnType<typeof makeStyles>;
function Chip({ s, label, on, onPress, a11y, hl, onX }: { s: S; label: string; on: boolean; onPress: () => void; a11y?: string;
                                                    hl?: object | null; onX?: (x: number) => void }) {
  return (
    <TouchableOpacity style={[s.chip, on && s.chipOn, hl]} onLayout={onX ? (e) => onX(e.nativeEvent.layout.x) : undefined} onPress={onPress} activeOpacity={0.7} accessibilityRole="button"
                      accessibilityLabel={a11y ?? label} accessibilityState={{ selected: on }}>
      <Text style={[s.chipTxt, on && s.chipTxtOn]}>{label}</Text>
    </TouchableOpacity>
  );
}

const F = DECODER_FONT;
const makeStyles = (T: DecoderTokens) => StyleSheet.create({
  dot:     { width: 8, height: 8, borderRadius: 4, backgroundColor: T.muted, opacity: 0.6 },
  dotOn:   { backgroundColor: T.good, opacity: 1 },
  bandRow: { flex: 1, flexShrink: 1, minWidth: 0, flexDirection: 'row', alignItems: 'center', justifyContent: 'center', gap: 4 },
  band:    { flexShrink: 1, minWidth: 0, fontFamily: F, fontSize: 13, letterSpacing: 1, color: T.hdrValue, textAlign: 'center',
             ...engraveStyle(T) },
  off:     { opacity: 0.35 },
  status:  { fontFamily: F, fontSize: 11, color: T.muted, paddingHorizontal: 12, paddingBottom: 4 },
  chips:   { flexGrow: 0, maxHeight: 40 },
  chipsIn: { alignItems: 'center', gap: 6, paddingHorizontal: 10, paddingVertical: 4 },
  // ★ 32 pt chips (the web's 30 px), inside the box on the glass or the dark window: outline chips (decoderTokens chip*)
  chip:    { minHeight: 32, justifyContent: 'center', paddingHorizontal: 10, borderRadius: 6, borderWidth: 1, borderColor: T.chipBorder },
  chipOn:  { borderColor: T.chipBorderAct, backgroundColor: T.chipBgAct },
  chipTxt: { fontFamily: F, fontSize: 11, letterSpacing: 1, color: T.keyText },
  chipTxtOn: { color: T.keyTextAct },
  gap:     { width: 8 },
  row:     { flexDirection: 'row', gap: 10, paddingHorizontal: 10, paddingVertical: 4 },
  rowAlt:  { backgroundColor: T.rowActive },
  ago:     { width: 54, textAlign: 'right', fontFamily: F, fontSize: 12, color: T.muted, fontVariant: ['tabular-nums'] },
  // ★ the band it was heard on (ismBandLabel) — between the age and the reading, Stuart's "3sec ago | 868 | Meshcore Message"
  rowBand: { width: 32, textAlign: 'right', fontFamily: F, fontSize: 12, color: T.muted, fontVariant: ['tabular-nums'] },
  txt:     { fontFamily: F, fontSize: 12, lineHeight: 17, color: T.value },
  txtCol:  { flex: 1, minWidth: 0 },
  snr:     { width: 40, textAlign: 'right', fontFamily: F, fontSize: 12, color: T.muted, fontVariant: ['tabular-nums'] },
  snrCol:  { width: 44, alignItems: 'flex-end', justifyContent: 'flex-start', paddingTop: 2 },   // ★ beta96 the chip's column
  posLink: { textDecorationLine: 'underline' },
  detail:  { fontFamily: F, fontSize: 11, lineHeight: 15, color: T.muted, marginTop: 2 },
  note:    { fontFamily: F, fontSize: 13, color: T.muted, padding: 12, lineHeight: 18 },
  // ★★ 12-12 the page keys under the rows
  pager:   { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', paddingHorizontal: 8, paddingVertical: 8, gap: 8 },
  pageKey: { borderWidth: 1, borderColor: T.chipBorder, borderRadius: 6, paddingHorizontal: 12, paddingVertical: 6 },
  pageKeyOff: { opacity: 0.35 },
  pageKeyTxt: { fontFamily: F, fontSize: 12, color: T.keyText, letterSpacing: 1 },
  pageTxt: { fontFamily: F, fontSize: 12, color: T.muted, flex: 1, textAlign: 'center' },
});
