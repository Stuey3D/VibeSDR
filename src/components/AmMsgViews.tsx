/**
 * AmMsgViews.tsx — ★★★ b101 THE AMATEUR MAP's MESSAGES, LIVE, STATION CARD and BAND / MODE chips in the app (the web map's —
 * web/client/src/digiMapPage.ts — drawn in React Native over the shared models: src/utils/amMsgs.ts digiMsgRowModel /
 * amStationLines / amFacets, src/services/skimLive.ts skimRowModel). Rows are the LIST drawer's own lines (MapChrome
 * extraRows: paged 100 at a time, a pad walks them). docs/v12/APP-REST-PARITY.md.
 */
import { useEffect, useState } from 'react';
import { View, Text, TouchableOpacity, ScrollView, StyleSheet } from 'react-native';
import { NavRow, NavRing, useNavButton, useNavFocus } from './PanelNav';
import { DECODER_FONT } from './DecoderShell';
import type { DigiMsgRowModel, Facet } from '../utils/amMsgs';
import { amClockText } from '../utils/amCards';
import type { SkimRowModel } from '../services/skimLive';

const F = DECODER_FONT;
const C = { ink: '#e8eef5', dim: '#9fb0c2', faint: '#8a9aab', gold: '#ffd34d', expl: '#ffe7a8', raw: '#8fa2b5', rim: 'rgba(110,150,110,0.45)' };

/** One MESSAGES row: CALL · km | SNR … hh:mm:ss; collapsed, the message on one line; EXPAND, the detail line and the
 *  message line(s) (EXPLAIN's plain English, the message as sent under it, dim). A tap opens its station's card. */
export function DigiMsgRowView({ r, onPress }: { r: DigiMsgRowModel; onPress: () => void }) {
  const { focused, viewRef } = useNavButton(onPress);
  const { ring } = useNavFocus();
  return (
    <NavRow>
      <TouchableOpacity ref={viewRef as never} style={st.row} onPress={onPress} activeOpacity={0.7} accessibilityRole="button"
                        accessibilityLabel={`${r.call}, ${r.pill.join(', ')}, ${r.second || r.lines.map((l) => l.text).join('. ')}, ${r.day ? `${r.day} ` : ''}${r.time} UTC`}>
        <View style={{ flex: 1, minWidth: 0 }}>
          <View style={st.top}>
            <View style={[st.sw, { backgroundColor: r.colour }]} />
            <Text style={st.name} numberOfLines={1}>{r.call}</Text>
            {r.pill.length > 0 && <Text style={st.kv} numberOfLines={1}>{r.pill.join(' | ')}</Text>}
          </View>
          {!!r.second && <Text style={st.second} numberOfLines={1}>{r.second}</Text>}
          {!!r.detail && <Text style={st.detail}>{r.detail}</Text>}
          {r.lines.map((l, i) => <Text key={i} style={[st.msg, l.kind === 'expl' && { color: C.expl }, l.kind === 'raw' && st.raw]}>{l.text}</Text>)}
        </View>
        <View style={{ alignItems: 'flex-end' }}>
          {!!r.day && <Text style={st.age}>{r.day}</Text>}
          <Text style={st.age}>{r.time}</Text>
        </View>
        <NavRing on={focused} color={ring} radius={4} />
      </TouchableOpacity>
    </NavRow>
  );
}

/** One LIVE row: the call (— while unconfirmed) · MHz | band | CW / RTTY | speed | SNR … ● age; the text as it arrives
 *  (its END shown — ellipsised from the left). */
export function SkimRowView({ r, onPress }: { r: SkimRowModel; onPress: () => void }) {
  const { focused, viewRef } = useNavButton(onPress);
  const { ring } = useNavFocus();
  return (
    <NavRow>
      <TouchableOpacity ref={viewRef as never} style={[st.row, !r.active && { opacity: 0.6 }]} onPress={onPress} activeOpacity={0.7} accessibilityRole="button" accessibilityLabel={r.title}>
        <View style={{ flex: 1, minWidth: 0 }}>
          <View style={st.top}>
            <View style={[st.sw, { backgroundColor: r.colour }]} />
            <Text style={[st.name, !r.call && { color: C.faint }]} numberOfLines={1}>{r.call || '—'}</Text>
            <Text style={st.kv} numberOfLines={1}>{r.kv.join(' | ')}</Text>
          </View>
          <Text style={[st.msg, r.waiting && { color: C.faint, fontStyle: 'italic' }]} numberOfLines={1} ellipsizeMode="head">{r.shown || '…'}</Text>
        </View>
        <Text style={st.age}>{`${r.active ? '● ' : ''}${r.age}`}</Text>
        <NavRing on={focused} color={ring} radius={4} />
      </TouchableOpacity>
    </NavRow>
  );
}

/** A small key (the card's EXPAND / EXPLAIN, the chips). */
export function AmKey({ label, on, words, onPress, radio }: { label: string; on: boolean; words: string; onPress: () => void; radio?: boolean }) {
  const { focused, viewRef } = useNavButton(onPress);
  const { ring } = useNavFocus();
  return (
    <TouchableOpacity ref={viewRef as never} style={[st.key, on && st.keyOn]} onPress={onPress} accessibilityRole={radio ? 'radio' : 'switch'}
                      accessibilityState={radio ? { checked: on } : { checked: on }} accessibilityLabel={words}>
      <Text style={[st.keyTxt, on && { color: '#111' }]}>{label}</Text>
      <NavRing on={focused} color={ring} radius={6} />
    </TouchableOpacity>
  );
}

/** ★★★ 11-30 BAND / MODE (MAP CONTROLS): ALL at the head, then the chips the window holds, most heard first, each with its
 *  count; each toggles; ALL turns every one on (or, all on, every one off). */
export function AmFacetRow({ title, facets, off, onAll, onFlip }: { title: string; facets: readonly Facet[]; off: ReadonlySet<string>; onAll: () => void; onFlip: (id: string) => void }) {
  // ★★ 12-14 the web's rule: a row only with 2+ chips to choose between (or one switched off — the way back on)
  if (facets.length < 2 && !facets.some((x) => off.has(x[0]))) return null;
  const all = facets.every((x) => !off.has(x[0]));
  return (
    <View style={{ paddingVertical: 4 }}>
      <Text style={st.title}>{title}</Text>
      <NavRow>
        <ScrollView horizontal showsHorizontalScrollIndicator={false} contentContainerStyle={{ gap: 5 }} keyboardShouldPersistTaps="handled">
          <AmKey label="ALL" on={all} words={all ? `${title}: turn every one off` : `${title}: turn every one on`} onPress={onAll} />
          {facets.map(([id, n]) => <AmKey key={id} label={`${id} · ${n}`} on={!off.has(id)} words={`${title} ${id}: ${n} station${n === 1 ? '' : 's'}`} onPress={() => onFlip(id)} />)}
        </ScrollView>
      </NavRow>
    </View>
  );
}

/** ★★ 12-14 MAP CONTROLS' foot (the web's amNote + amClock): the notes (only this radio's own · this session since …) and the
 *  clock, UTC and this device's own time, ticking once a second only while the card is open. */
export function AmCtlFoot({ notes }: { notes: string }) {
  const [now, setNow] = useState(() => Date.now());
  useEffect(() => { const t = setInterval(() => setNow(Date.now()), 1000); return () => clearInterval(t); }, []);
  return (
    <View style={{ paddingHorizontal: 4, paddingTop: 6 }}>
      {!!notes && <Text style={st.note}>{notes}</Text>}
      <Text style={st.clock} accessibilityLabel={`Time now: ${amClockText(now)}`}>{amClockText(now)}</Text>
    </View>
  );
}

/** ★★★ 11-30 A STATION's CARD body: its details, then MESSAGES · N with EXPAND / EXPLAIN, its messages, the way to its day. */
export function AmStationBody({ lines, msgsOn, total, rows, empty, more, expand, explain, onExpand, onExplain, onMore, onMsg }: {
  lines: Array<{ text: string; dim: boolean }>; msgsOn: boolean; total: number; rows: DigiMsgRowModel[]; empty: string; more: string;
  expand: boolean; explain: boolean; onExpand: () => void; onExplain: () => void; onMore: () => void; onMsg: () => void }) {
  return (
    <View style={{ paddingBottom: 6 }}>
      {lines.map((l, i) => <Text key={i} style={[st.cardL, l.dim && { color: C.dim }]}>{l.text}</Text>)}
      {msgsOn && (
        <>
          <View style={st.cardS}>
            <Text style={st.cardSTxt}>{`MESSAGES · ${total.toLocaleString('en-GB')}`}</Text>
            {/* ★★ 12-14 THE KEYS WRAP UNDER THE TITLE when the card is narrow (Stuart, iPhone on its side: COLLAPSE and
                RAW ran off the card's edge) — right-aligned either way */}
            {rows.length > 0 && <NavRow><View style={{ flexDirection: 'row', gap: 5, marginLeft: 'auto' }}>
              <AmKey label={expand ? 'COLLAPSE' : 'EXPAND'} on={expand} words={expand ? 'One line a message' : 'Show each message’s locator, distance, bearing, exact time, SNR, DT and frequency'} onPress={onExpand} />
              <AmKey label={explain ? 'RAW' : 'EXPLAIN'} on={explain} words={explain ? 'Show the messages as sent' : 'Explain the messages in plain English'} onPress={onExplain} />
            </View></NavRow>}
          </View>
          {rows.map((r) => <DigiMsgRowView key={r.key} r={r} onPress={onMsg} />)}
          {!!empty && <Text style={[st.cardL, { color: C.dim }]}>{empty}</Text>}
          {!!more && <MoreLink words={more} onPress={onMore} />}
        </>
      )}
    </View>
  );
}
function MoreLink({ words, onPress }: { words: string; onPress: () => void }) {
  const { focused, viewRef } = useNavButton(onPress);
  const { ring } = useNavFocus();
  return (
    <NavRow>
      <TouchableOpacity ref={viewRef as never} onPress={onPress} accessibilityRole="link" accessibilityLabel={words} style={{ paddingVertical: 6 }}>
        <Text style={st.more}>{words}</Text>
        <NavRing on={focused} color={ring} radius={4} />
      </TouchableOpacity>
    </NavRow>
  );
}

const st = StyleSheet.create({
  row: { minHeight: 40, flexDirection: 'row', alignItems: 'center', gap: 6, paddingHorizontal: 8, paddingVertical: 4 },
  top: { flexDirection: 'row', alignItems: 'center', gap: 4, minWidth: 0 },
  sw: { width: 8, height: 8, borderRadius: 4 },
  // ★ 12-14 every size ~+25 % (Stuart on the M5 Pro: "fonts are tiny in the list too") — the SPOTS rows' scale
  name: { fontFamily: F, fontSize: 15, color: C.ink, flexShrink: 0.15 },
  kv: { fontFamily: F, fontSize: 12.5, color: C.dim, flexShrink: 1, marginLeft: 4 },
  second: { fontFamily: F, fontSize: 12, color: C.faint, marginTop: 1 },
  detail: { fontFamily: F, fontSize: 12.5, color: '#93a3b4', marginTop: 2 },
  msg: { fontFamily: F, fontSize: 14, color: C.ink, marginTop: 2 },
  raw: { color: C.raw, fontSize: 12.5 },
  age: { fontFamily: F, fontSize: 12.5, color: C.dim, minWidth: 30, textAlign: 'right' },
  title: { fontSize: 11.5, letterSpacing: 1.2, color: C.faint, paddingHorizontal: 4, paddingBottom: 3 },
  key: { height: 28, minWidth: 34, paddingHorizontal: 8, borderRadius: 7, borderWidth: 1, borderColor: C.rim, alignItems: 'center', justifyContent: 'center' },
  keyOn: { backgroundColor: C.gold, borderColor: C.gold },
  keyTxt: { fontSize: 12.5, letterSpacing: 0.6, color: C.ink },
  cardL: { fontFamily: F, fontSize: 14, color: '#dfe7ef', marginBottom: 2 },
  cardS: { flexDirection: 'row', flexWrap: 'wrap', alignItems: 'center', gap: 6, rowGap: 4, marginTop: 8, paddingTop: 7, borderTopWidth: 1, borderTopColor: '#243243' },
  cardSTxt: { fontFamily: F, fontSize: 12, letterSpacing: 0.8, color: '#b9c6d3', fontWeight: '700' },
  more: { fontFamily: F, fontSize: 13.5, color: C.gold, fontWeight: '700' },
  note: { fontFamily: F, fontSize: 13, color: '#ffcf7a', marginBottom: 4 },
  clock: { fontFamily: F, fontSize: 13, color: '#93a3b4' },
});
