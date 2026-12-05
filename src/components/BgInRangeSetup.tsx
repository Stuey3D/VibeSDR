/**
 * ★★★ b101-setup-parity DECODE EVERYTHING IN RANGE on the phone's own server screen (Stuart 12-05: "The setup screens need
 * full feature parity regardless if on the phone tv or web"). The Setup page's box (vibe_setup_page.h #bgEvBox,
 * b101-bg-in-range) drawn in React Native, for the main app's Server mode AND VibeServer Lite (TV boxes):
 *   1. RF Centre — a locked range shows its lock, read-only; an unlocked radio types it (famCentre);
 *   2. Sample rate — a locked range's span, or a rate pinned under CAPTURE WIDTH, or an Airspy HF+'s, greyed; otherwise
 *      the rate background decoding sets while nobody is listening (famRate);
 *   3. [x] Decode everything in range — every decodable thing in centre ± usable span / 2, grouped: each group's
 *      "Enable all", stations with their own frequencies, shared channels as a row of frequencies, and the amateur
 *      band skimmers as ONE band × mode matrix; the decoders / VFOs / CPU estimate; "Left out, and why".
 * The LOGIC is the page's own (utils/bgInRange.ts — one rule, two readers, held together by test_bg_in_range_native.ts); the
 * PLAN is the server's planner through JNI (services/vibeServer getBgPlan → LocalSdrShim::bgPlanJson), because this screen is
 * drawn while the server is stopped and GET /vibeserver/bgplan has nobody to answer it.
 * Saved where the page saves it: inside bgDecode as everything / skip / famCentre / famRate (BgModel.keep, which
 * services/bgDecode carries); the run-or-wait question stays BackgroundDecodingSetup's (lockedWait).
 * ★ D-pad: every control is a TouchableOpacity or a Switch (TvNav's focus search reaches them); no gestures.
 */
import React, { useEffect, useRef, useState } from 'react';
import { View, Text, TouchableOpacity, Switch, StyleSheet, ScrollView } from 'react-native';
import TextInput from './TvTextInput';
import type { BgModel } from '../services/bgDecode';
import { getBgPlan } from '../services/vibeServer';
import {
  BG_FAM_NAMES, BG_MODE_FAMS, bgInRangeFlow, bgItemOn, bgItemSet, bgGroupSet, bgStationSet, bgGroupState, bgStationsOf,
  bgPlanCost, bgBandRows, bgBandRowState, bgBandRowSet, bgAllSet,
} from '../utils/bgInRange';

/** The page's short column heads (bgBandMatrixHtml SHORT). */
const SHORT: Record<string, string> = { ft8: 'FT8', ft4: 'FT4', wspr: 'WSPR', fst4: 'FST4', js8: 'JS8', ft2: 'FT2', jtty: 'JTTY', psk: 'PSK',
  q65: 'Q65', msk144: 'MSK', cw: 'CW', rttyham: 'RTTY' };

type Props = {
  C: any; F: string | undefined;
  model: BgModel;
  onChange: (m: BgModel) => void;
  driver: string;
  /** A locked range: its centre (Hz); 0 = not locked. */
  lockCentre: number;
  /** The capture rate the radio runs at (Hz) — the locked span, or the pinned rate, or the radio's default. */
  rate: number;
  /** The rate is pinned under CAPTURE WIDTH (the page's "Lock the rate"). */
  rateLock: boolean;
  /** The rates this radio offers (Hz, label) — CAPTURE WIDTH's list without "client-controlled". */
  rateOptions: { value: number; label: string }[];
  /** Decoder slots ("Decoders at once", or this device's default). */
  slots: number;
  /** The phone's last benchmark (lastBenchmark JSON) or null. */
  bench: any;
  /** The owner's place (the region's 2 m APRS channel); undefined = the server's own as last set. */
  lat?: number; lon?: number;
  /** The plan as drawn (the question's N lives in BackgroundDecodingSetup). */
  onPlan?: (plan: any | null) => void;
};

const clone = (m: BgModel): BgModel => JSON.parse(JSON.stringify(m));

export default function BgInRangeSetup(p: Props) {
  const { C, F, model } = p;
  const keep: any = model.keep || {};
  const everything = keep.everything === true;
  const skip: string[] = Array.isArray(keep.skip) ? keep.skip.map(String) : [];
  const famCentre = Number(keep.famCentre) > 0 ? Number(keep.famCentre) : 0;
  const famRate = Number(keep.famRate) > 0 ? Number(keep.famRate) : 0;
  const locked = p.lockCentre > 0;
  const flow = bgInRangeFlow({ driver: p.driver, locked, lockFreqHz: p.lockCentre, lockRate: p.rate, rate: p.rate, rateLock: p.rateLock,
                               rateFixed: p.driver === 'airspyhf', famCentre, famRate });
  const [plan, setPlan] = useState<any | null>(null);
  const [open, setOpen] = useState<Record<string, boolean>>({});
  const [showLeft, setShowLeft] = useState(false);
  const seq = useRef(0);
  const setKeep = (f: (k: any) => void) => { const m = clone(model); m.keep = { ...(m.keep || {}) }; f(m.keep); p.onChange(m); };

  // ★ the plan for the window, debounced like the page's bgFamRefresh (300 ms), always the latest answer
  const key = Math.round(flow.centre || 0) + '|' + Math.round(flow.rate || 0) + '|' + skip.join(',');
  useEffect(() => {
    if (!(flow.centre > 0 && flow.rate > 0)) { setPlan(null); p.onPlan?.(null); return; }
    const my = ++seq.current;
    const t = setTimeout(() => {
      void getBgPlan(flow.centre, flow.rate, skip, p.lat, p.lon).then((pl) => {
        if (my !== seq.current) return;
        setPlan(pl); p.onPlan?.(pl);
      });
    }, 300);
    return () => clearTimeout(t);
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [key, p.lat, p.lon]);

  if (!flow.show) return null;
  const hint = [st.hint, { color: C.textDim, fontFamily: F }];
  const bad = [st.hint, { color: C.bad ?? C.warn ?? C.text, fontFamily: F }];
  const chip = (label: string, onPress: () => void, active: boolean, k: string, small = false) => (
    <TouchableOpacity key={k} onPress={onPress} accessibilityRole="button" accessibilityState={{ checked: active }}
      style={[st.chip, small && st.chipSmall, { borderColor: active ? C.keyBorderAct : C.keyBorder }]}>
      <Text style={{ color: active ? C.keyAct : C.keyQuiet ?? C.key, fontFamily: F, fontSize: small ? 11 : 12 }}>{label}</Text>
    </TouchableOpacity>
  );
  const mhz = (r: number) => (r / 1e6).toFixed(3).replace(/\.?0+$/, '') + ' MS/s';
  const setSkip = (s: string[]) => setKeep((k) => { k.skip = s; });

  const cats: any[] = plan && Array.isArray(plan.cats) ? plan.cats : [];
  const shown = cats.filter((c) => (c.items || []).some((it: any) => it.in));
  const modeCats = shown.filter((c) => BG_MODE_FAMS.indexOf(c.id) >= 0);
  const every = plan ? bgPlanCost(cats, p.bench, p.slots, Number(plan.vfos)) : null;

  const group = (c: any) => {
    const gs = bgGroupState(skip, c);
    const isOpen = !!open[c.id];
    const cost = bgPlanCost([c], p.bench, 0);
    const stations: string[] = bgStationsOf(c);
    const tick = (it: any) => chip((it.f || it.l) + (it.sos ? ' · SOS' : ''), () => setSkip(bgItemSet(skip, c, it.k, !bgItemOn(skip, c, it))), bgItemOn(skip, c, it), it.k, true);
    return (
      <View key={c.id} style={[st.grp, { borderColor: C.border }]}>
        <View style={st.row}>
          <TouchableOpacity onPress={() => setOpen({ ...open, [c.id]: !isOpen })} accessibilityRole="button" accessibilityLabel={(isOpen ? 'Fold ' : 'Open ') + (BG_FAM_NAMES[c.id] || c.name)} style={{ flex: 1, flexDirection: 'row', alignItems: 'center', gap: 6, paddingVertical: 4 }}>
            <Text style={{ color: C.text, fontFamily: F }}>{isOpen ? '▾' : '▸'}</Text>
            <Text style={{ color: C.text, fontFamily: F, fontWeight: '700' }}>{BG_FAM_NAMES[c.id] || c.name}</Text>
            <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>{'· ' + gs.nOn + ' of ' + gs.nIn}</Text>
            {cost.notRec && c.decoders > 0 && <Text style={[st.notRec, { color: C.warn ?? C.text, borderColor: C.warn ?? C.border, fontFamily: F }]}>Not recommended</Text>}
          </TouchableOpacity>
          <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>Enable all</Text>
          <Switch value={gs.all} disabled={!gs.nIn} onValueChange={(v) => setSkip(bgGroupSet(skip, c, v))}
            trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} accessibilityLabel={'Enable all ' + (BG_FAM_NAMES[c.id] || c.name)} />
        </View>
        {isOpen && (stations.length ? (<>
          {stations.map((s) => {
            const ss = bgGroupState(skip, c, s);
            return (
              <View key={s} style={{ gap: 4, marginTop: 4 }}>
                <View style={st.row}>
                  <Text style={{ color: C.text, fontFamily: F, fontWeight: '700', flex: 1 }}>{s}</Text>
                  <Switch value={ss.all} onValueChange={(v) => setSkip(bgStationSet(skip, c, s, v))}
                    trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} accessibilityLabel={s} />
                </View>
                <View style={st.wrap}>{(c.items || []).filter((it: any) => it.in && Array.isArray(it.s) && it.s.indexOf(s) >= 0).map(tick)}</View>
              </View>);
          })}
          {(() => { const loose = (c.items || []).filter((it: any) => it.in && !(Array.isArray(it.s) && it.s.length)); return loose.length ? <View style={st.wrap}>{loose.map(tick)}</View> : null; })()}
        </>) : (
          <View style={st.wrap}>{(c.items || []).filter((it: any) => it.in).map(tick)}</View>
        ))}
      </View>
    );
  };

  /* The amateur band skimmers as ONE matrix (the page's bgBandMatrixHtml): rows = the bands in range, columns = the modes;
   * the All row ticks a mode on every band, a band's own key ticks its every mode. */
  const matrix = () => {
    const cols = modeCats;
    const rows: string[] = bgBandRows(cols);
    let nIn = 0, nOn = 0;
    for (const c of cols) { const g = bgGroupState(skip, c); nIn += g.nIn; nOn += g.nOn; }
    const isOpen = !!open.bands;
    const mc = bgPlanCost(cols, p.bench, 0);
    const cell = (on: boolean, press: () => void, label: string, k: string) => (
      <TouchableOpacity key={k} onPress={press} accessibilityRole="checkbox" accessibilityState={{ checked: on }} accessibilityLabel={label}
        style={[st.cell, { borderColor: on ? C.keyBorderAct : C.keyBorder, backgroundColor: on ? C.trackOn : 'transparent' }]}>
        <Text style={{ color: on ? C.keyAct : C.textDim, fontSize: 11, fontFamily: F }}>{on ? '✓' : ''}</Text>
      </TouchableOpacity>);
    return (
      <View key="bands" style={[st.grp, { borderColor: C.border }]}>
        <View style={st.row}>
          <TouchableOpacity onPress={() => setOpen({ ...open, bands: !isOpen })} accessibilityRole="button" style={{ flex: 1, flexDirection: 'row', alignItems: 'center', gap: 6, paddingVertical: 4 }}>
            <Text style={{ color: C.text, fontFamily: F }}>{isOpen ? '▾' : '▸'}</Text>
            <Text style={{ color: C.text, fontFamily: F, fontWeight: '700' }}>Amateur band skimming</Text>
            <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>{'· ' + nOn + ' of ' + nIn}</Text>
            {mc.notRec && mc.decoders > 0 && <Text style={[st.notRec, { color: C.warn ?? C.text, borderColor: C.warn ?? C.border, fontFamily: F }]}>Not recommended</Text>}
          </TouchableOpacity>
          <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>Enable all</Text>
          <Switch value={nIn > 0 && nOn === nIn} disabled={!nIn} onValueChange={(v) => setSkip(bgAllSet(skip, cols, v))}
            trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} accessibilityLabel="Enable all amateur band skimming" />
        </View>
        {isOpen && (
          <ScrollView horizontal style={{ marginTop: 4 }}><View>
            <View style={st.row}>
              <Text style={[st.band, { color: C.textDim, fontFamily: F }]} />
              {cols.map((c) => <Text key={c.id} style={[st.head, { color: C.textDim, fontFamily: F }]}>{SHORT[c.id] || c.id}</Text>)}
            </View>
            <View style={st.row}>
              <Text style={[st.band, { color: C.text, fontFamily: F }]}>All</Text>
              {cols.map((c) => { const g = bgGroupState(skip, c); return cell(g.all, () => setSkip(bgGroupSet(skip, c, !g.all)), (SHORT[c.id] || c.id) + ' on every band', 'a' + c.id); })}
            </View>
            {rows.map((b) => {
              const rs = bgBandRowState(skip, cols, b);
              return (
                <View key={b} style={st.row}>
                  <TouchableOpacity onPress={() => setSkip(bgBandRowSet(skip, cols, b, !rs.all))} accessibilityRole="checkbox" accessibilityState={{ checked: rs.all }} style={st.band}>
                    <Text style={{ color: rs.all ? C.keyAct : C.text, fontFamily: F, fontSize: 12 }}>{(rs.all ? '✓ ' : '') + b}</Text>
                  </TouchableOpacity>
                  {cols.map((c) => {
                    const it = (c.items || []).find((x: any) => x.in && x.k === c.id + ':' + b);
                    return it ? cell(bgItemOn(skip, c, it), () => setSkip(bgItemSet(skip, c, it.k, !bgItemOn(skip, c, it))), it.l, it.k)
                              : <View key={c.id + b} style={[st.cell, { borderColor: 'transparent' }]} />;
                  })}
                </View>);
            })}
          </View></ScrollView>)}
      </View>
    );
  };

  const left = plan ? (plan.left || []).filter((l: any) => !/outside this radio/.test(l.why)) : [];
  let matrixDone = false;
  return (
    <View style={[st.box, { borderLeftColor: C.keyBorderAct }]}>
      <Text style={{ color: C.text, fontFamily: F, fontSize: 14, fontWeight: '700' }}>Decode everything in range</Text>
      {/* 1. RF Centre */}
      <View style={[st.row, { flexWrap: 'wrap', marginTop: 4 }]}>
        <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>RF Centre</Text>
        {flow.centreRO
          ? <Text style={{ color: C.text, fontFamily: F }}>{flow.centre > 0 ? String(Math.round(flow.centre / 1e3)) : '—'}</Text>
          : <TextInput defaultValue={famCentre > 0 ? String(Math.round(famCentre / 1e3)) : ''} key={'fc' + (famCentre > 0 ? 1 : 0)}
              keyboardType="number-pad" placeholder="e.g. 6000" placeholderTextColor={C.placeholderDim}
              onEndEditing={(e) => { const v = parseFloat(e.nativeEvent.text || '0'); setKeep((k) => { if (v > 0) k.famCentre = Math.round(v * 1e3); else delete k.famCentre; }); }}
              onSubmitEditing={(e) => { const v = parseFloat(e.nativeEvent.text || '0'); setKeep((k) => { if (v > 0) k.famCentre = Math.round(v * 1e3); else delete k.famCentre; }); }}
              style={[st.input, { width: 110, color: C.text, borderColor: C.border, fontFamily: F }]} />}
        <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>kHz</Text>
      </View>
      <Text style={hint}>{flow.centreRO
        ? 'This radio’s range is locked: background decoding uses it as it is and never moves it.'
        : 'This radio is not a locked range, so background decoding tunes it here while nobody is listening — a listener’s dial is never moved.'}</Text>
      {/* 2. Sample rate */}
      <View style={[st.row, { flexWrap: 'wrap', marginTop: 4 }]}>
        <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12 }}>Sample rate</Text>
        {flow.rateRO
          ? <Text style={{ color: C.text, fontFamily: F }}>{flow.rate > 0 ? mhz(flow.rate) : '—'}</Text>
          : p.rateOptions.map((o) => chip(o.label, () => setKeep((k) => {
              // ★ the radio's own rate = nothing stored (the page's bgFamRate change)
              if (Math.abs(o.value - p.rate) > 1) k.famRate = Math.round(o.value); else delete k.famRate;
            }), Math.round(flow.rate) === Math.round(o.value), 'r' + o.value, true))}
      </View>
      <Text style={hint}>{flow.rateRO ? flow.rateWhy.charAt(0).toUpperCase() + flow.rateWhy.slice(1) + '.'
        : 'Background decoding sets this rate while nobody is listening, and gives the radio back at its own rate the moment anybody connects.'}</Text>
      {/* 3. the tick */}
      <View style={[st.row, { marginTop: 8 }]}>
        <Text style={{ color: C.text, fontFamily: F, fontSize: 14, fontWeight: '700', flex: 1 }}>Decode everything in range</Text>
        {every && every.notRec && <Text style={[st.notRec, { color: C.warn ?? C.text, borderColor: C.warn ?? C.border, fontFamily: F }]}>Not recommended</Text>}
        <Switch value={everything} onValueChange={(v) => setKeep((k) => { k.everything = v; })}
          trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} accessibilityLabel="Decode everything in range" />
      </View>
      {every && every.notRec && <Text style={bad}>{every.reason}</Text>}
      <Text style={hint}>Every decoder this server can run in the background, on every frequency it knows inside this radio’s range, all at
        once — listed below by group; untick a whole group with Enable all, a station with its own switch, or any single
        frequency. The server works out the VFOs. Listeners still come first; if the CPU or the decoder slots run short, decode
        depth drops first and then the lowest rows wait. PSK Reporter stays as you set it. Off: add your own RF centre and VFOs
        below.</Text>
      {everything && (!plan ? (
        <Text style={hint}>{flow.centre > 0 ? 'Working out what is in range…' : 'Type the RF centre above and everything in range appears here.'}</Text>
      ) : (<>
        {shown.length === 0 && <Text style={hint}>Nothing this server decodes in the background is inside this range.</Text>}
        {shown.map((c) => {
          if (BG_MODE_FAMS.indexOf(c.id) >= 0) { if (matrixDone) return null; matrixDone = true; return matrix(); }
          return group(c);
        })}
        {Array.isArray(plan.whole) && plan.whole.length > 0 && (
          <Text style={hint}>{'Also in this range, as a whole-radio mode (choose it under BACKGROUND DECODING instead — it takes the whole radio): '
            + plan.whole.map((w: any) => w.name).join(', ') + '.'}</Text>)}
        {every && (
          <Text style={[st.hint, { color: every.notRec ? (C.warn ?? C.text) : C.text, fontFamily: F, marginTop: 4 }]}>
            {every.decoders + ' decoder' + (every.decoders === 1 ? '' : 's') + ' in ' + every.vfos + ' VFO' + (every.vfos === 1 ? '' : 's')
              + (p.slots > 0 ? ' (each VFO takes one decoder slot; this server has ' + p.slots + ')' : '')
              + (every.measured ? ' · about ' + Math.round(every.machinePct) + '% of this device (benchmark estimate)'
                                : ' · not measured yet: run the benchmark (PERFORMANCE) for a CPU estimate')}
          </Text>)}
        {left.length > 0 && (<>
          <TouchableOpacity onPress={() => setShowLeft(!showLeft)} accessibilityRole="button" style={{ paddingVertical: 6 }}>
            <Text style={{ color: C.key, fontFamily: F, fontSize: 12, textDecorationLine: 'underline' }}>{(showLeft ? '▾ ' : '▸ ') + 'Left out, and why'}</Text>
          </TouchableOpacity>
          {showLeft && left.map((l: any, i: number) => <Text key={i} style={hint}>{'• ' + l.what + ' — ' + l.why}</Text>)}
        </>)}
        <Text style={hint}>While this is on it runs instead of your own profiles below (the advanced, VFO-by-VFO way), which are kept
          exactly as they are and run again when it is off.</Text>
      </>))}
    </View>
  );
}

const st = StyleSheet.create({
  box: { borderLeftWidth: 3, paddingLeft: 10, paddingVertical: 6, gap: 4, marginVertical: 6 },
  row: { flexDirection: 'row', alignItems: 'center', gap: 6 },
  wrap: { flexDirection: 'row', flexWrap: 'wrap', gap: 6, marginTop: 4 },
  grp: { borderTopWidth: 1, paddingTop: 6, marginTop: 4 },
  chip: { borderWidth: 1, borderRadius: 14, paddingHorizontal: 10, paddingVertical: 6 },
  chipSmall: { paddingHorizontal: 8, paddingVertical: 4 },
  cell: { width: 30, height: 26, borderWidth: 1, borderRadius: 4, alignItems: 'center', justifyContent: 'center' },
  head: { width: 30, fontSize: 10, textAlign: 'center' },
  band: { width: 58 },
  notRec: { fontSize: 10, borderWidth: 1, borderRadius: 4, paddingHorizontal: 4 },
  input: { borderWidth: 1, borderRadius: 8, paddingHorizontal: 10, paddingVertical: 6, fontSize: 15 },
  hint: { fontSize: 11.5, lineHeight: 16 },
});
