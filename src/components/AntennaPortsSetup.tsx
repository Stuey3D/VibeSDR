/**
 * ★★★ b101-setup-parity THE ANTENNA PORTS CARD on the phone's own server screen (main app + Lite) — the Setup page's
 * #antPortCard (Stuart 2026-12-03), the same words: which ports are in use, the default antenna, automatic switching by
 * frequency rows, return to default after the listener leaves, and (an Airspy HF+) "This is an HF+ Dual Port". Shown only
 * where there is a CHOICE — a radio listing two or more ports — or, for the Dual Port tick, an HF+ (AGENTS.md: no control
 * that does nothing on this radio). "Allow users to manually change antenna" stays the SDRplay card's (antennaPortLocked).
 * Pure state in utils/antennaPorts.ts (the page's rules, test_bg_in_range_native.ts holds them together); stored as
 * antennaPorts (vs_antcover) and applied by VibeServerBoot (setAntennaPorts).
 * ★ D-pad: TouchableOpacity / Switch / TvTextInput only.
 */
import React from 'react';
import { View, Text, TouchableOpacity, Switch, StyleSheet } from 'react-native';
import TextInput from './TvTextInput';
import { antAutoMsgText, antInUse, antPortsCollect, antPortsParse, antToggleInUse, type AntPortsState } from '../utils/antennaPorts';

export default function AntennaPortsSetup({ C, F, json, onChange, ports, names, driver }: {
  C: any; F: string | undefined;
  /** antennaPorts as stored ('' = never set: all ports in use, default the first, no automatic switching). */
  json: string;
  onChange: (json: string) => void;
  /** The radio's own ports as it last listed them (hwinfo antennas). */
  ports: string[];
  /** The owner's port names (antennaNames), for the labels. */
  names: Record<string, string>;
  driver: string;
}) {
  const st = antPortsParse(json);
  const put = (n: AntPortsState) => onChange(antPortsCollect({ ...n, saved: true }));
  const choice = ports.length > 1;
  const hf = driver === 'airspyhf';
  if (!choice && !hf) return null;
  const lbl = (p: string) => (names[p] ? (/\)$/.test(p) ? names[p] + ' · ' + p : names[p] + ' (' + p + ')') : 'Antenna ' + p);
  const inUse = ports.filter((p) => antInUse(st, p));
  const def = st.def && antInUse(st, st.def) ? st.def : inUse[0];
  const hint = [s.hint, { color: C.textDim, fontFamily: F }];
  const chip = (label: string, on: boolean, press: () => void, k: string) => (
    <TouchableOpacity key={k} onPress={press} accessibilityRole="button" accessibilityState={{ selected: on }}
      style={[s.chip, { borderColor: on ? C.keyBorderAct : C.keyBorder }]}>
      <Text style={{ color: on ? C.keyAct : C.key, fontFamily: F, fontSize: 12 }}>{label}</Text>
    </TouchableOpacity>);
  const sw = (label: string, v: boolean, f: (v: boolean) => void) => (
    <View style={[s.row, { justifyContent: 'space-between', marginTop: 10 }]}>
      <Text style={{ color: C.text, fontFamily: F, fontSize: 13, flex: 1, paddingRight: 12 }}>{label}</Text>
      <Switch value={v} onValueChange={f} trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} accessibilityLabel={label} />
    </View>);
  const msg = antAutoMsgText(st);
  return (
    <View style={{ gap: 4 }}>
      {hf && (<>
        {sw('This is an HF+ Dual Port (separate HF and VHF inputs)', st.hfDual, (v) => put({ ...st, hfDual: v }))}
        <Text style={hint}>An Airspy HF+ Dual Port has separate HF and VHF inputs the radio picks by frequency; the driver cannot tell it
          from a Discovery (one input), so say so here. Its aerials are then described one by one below.</Text>
      </>)}
      {choice && (<>
        <Text style={{ color: C.text, fontFamily: F, fontSize: 14, fontWeight: '700', marginTop: 6 }}>Antenna ports</Text>
        <Text style={hint}>{'This radio has ' + ports.length + ' sockets: ' + ports.join(', ') + '.'
          + (driver === 'sdrplay' && ports.some((p) => /^Tuner /.test(p)) ? ' On an RSPduo each is a tuner, so a change restarts the radio for a moment.' : '')}</Text>
        <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12, marginTop: 6 }}>Antenna ports in use</Text>
        {ports.map((p) => (
          <View key={p} style={[s.row, { justifyContent: 'space-between' }]}>
            <Text style={{ color: C.text, fontFamily: F, fontSize: 13, flex: 1 }}>{p}</Text>
            <Switch value={antInUse(st, p)} onValueChange={(v) => put(antToggleInUse(st, ports, p, v))}
              trackColor={{ false: C.trackOff, true: C.trackOn }} thumbColor={C.thumb} accessibilityLabel={'Port ' + p + ' in use'} />
          </View>))}
        <Text style={{ color: C.textDim, fontFamily: F, fontSize: 12, marginTop: 6 }}>Default antenna</Text>
        <View style={[s.row, { flexWrap: 'wrap' }]}>{inUse.map((p) => chip(lbl(p), p === def, () => put({ ...st, def: p }), 'd' + p))}</View>
        <Text style={hint}>Where the radio starts, where “return to default” goes, and the antenna outside every range below. An unticked
          port is hidden from listeners and from every choice.</Text>
        {sw('Auto switch antenna based on frequency range', st.auto, (v) => put({ ...st, auto: v }))}
        {st.auto && (<>
          <Text style={hint}>Enter a frequency range and pick the antenna for it. Where rows overlap, the first row wins. Outside every row:
            the default antenna.</Text>
          {st.rows.map((row, i) => {
            const setRow = (p: Partial<typeof row>) => put({ ...st, rows: st.rows.map((x, k) => (k === i ? { ...x, ...p } : x)) });
            const opts = inUse.slice();
            if (row.port && !opts.some((p) => p.toLowerCase() === row.port.toLowerCase())) opts.push(row.port);
            return (
              <View key={`${i}:${st.rows.length}`} style={[s.rowBox, { borderColor: C.border }]}>
                <View style={[s.row, { flexWrap: 'wrap' }]}>
                  <TextInput defaultValue={row.from} placeholder="From" placeholderTextColor={C.placeholderDim} keyboardType="decimal-pad"
                    onEndEditing={(e) => setRow({ from: e.nativeEvent.text.trim() })} onSubmitEditing={(e) => setRow({ from: e.nativeEvent.text.trim() })}
                    style={[s.input, { width: 84, color: C.text, borderColor: C.border, fontFamily: F }]} />
                  <Text style={{ color: C.textDim, fontFamily: F }}>–</Text>
                  <TextInput defaultValue={row.to} placeholder="To" placeholderTextColor={C.placeholderDim} keyboardType="decimal-pad"
                    onEndEditing={(e) => setRow({ to: e.nativeEvent.text.trim() })} onSubmitEditing={(e) => setRow({ to: e.nativeEvent.text.trim() })}
                    style={[s.input, { width: 84, color: C.text, borderColor: C.border, fontFamily: F }]} />
                  {['kHz', 'MHz', 'GHz'].map((u) => chip(u, (row.unit || 'MHz') === u, () => setRow({ unit: u }), 'u' + u))}
                  <TouchableOpacity onPress={() => put({ ...st, rows: st.rows.filter((_, k) => k !== i) })} accessibilityRole="button" accessibilityLabel="Remove" style={{ padding: 6 }}>
                    <Text style={{ color: C.key, fontFamily: F }}>✕</Text>
                  </TouchableOpacity>
                </View>
                <View style={[s.row, { flexWrap: 'wrap' }]}>
                  {opts.map((p) => chip(lbl(p) + (antInUse(st, p) && ports.indexOf(p) >= 0 ? '' : ' (not in use)'),
                                        (row.port || opts[0]) === p, () => setRow({ port: p }), 'p' + p))}
                </View>
              </View>);
          })}
          <TouchableOpacity onPress={() => put({ ...st, rows: [...st.rows, { from: '', to: '', unit: 'MHz', port: inUse[0] || '' }] })}
            accessibilityRole="button" style={{ paddingVertical: 8 }}>
            <Text style={{ color: C.key, fontFamily: F, fontSize: 13, textDecorationLine: 'underline' }}>+ Add range</Text>
          </TouchableOpacity>
          {!!msg && <Text style={[s.hint, { color: C.warn ?? C.text, fontFamily: F }]}>{msg}</Text>}
        </>)}
        {sw('Return to default antenna after user leaves', st.ret, (v) => put({ ...st, ret: v }))}
        <Text style={hint}>When the listener who changed the aerial leaves, go back to the default — or, with automatic switching on, to the
          antenna for wherever the next listener tunes. Off, it stays where they left it.</Text>
      </>)}
    </View>
  );
}

const s = StyleSheet.create({
  row: { flexDirection: 'row', alignItems: 'center', gap: 6 },
  rowBox: { borderTopWidth: 1, paddingTop: 6, marginTop: 6, gap: 6 },
  chip: { borderWidth: 1, borderRadius: 14, paddingHorizontal: 10, paddingVertical: 6 },
  input: { borderWidth: 1, borderRadius: 8, paddingHorizontal: 8, paddingVertical: 6, fontSize: 14 },
  hint: { fontSize: 11.5, lineHeight: 16 },
});
