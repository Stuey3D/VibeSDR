/**
 * MeshLogView — THE HOURLY MESH LOG in the app's gallery (b98; Stuart 2026-11-28: "store these public messages in a time
 * stamped list in the gallery split every hour. same with the other mesh network public channel messages"). The web
 * viewer's twin (web/client/src/meshLogDom.ts); the rules are src/utils/meshLog.ts, shared by both.
 * An item of kind "meshlog" (vibe_mesh_gallery.h) opens as its messages as a CHAT THREAD (Stuart 11-28: "like an SMS chat
 * thread on a phone") — oldest at the top, the newest at the bottom, a bubble each with the sender and time above the
 * text; the running hour opens at its newest and new messages arrive below (the place is kept if you have scrolled up); LOCAL / UTC, the network chips
 * (when the same hour holds more than one network — ALL NETWORKS joins them), the channel chips, a search box, and
 * EXPORT .TXT / .CSV of exactly what is shown, handed to the phone's share sheet (save to Files, mail, …).
 * The hour still running grows: read again once a minute while it is open.
 * ★ Text from the air is shown as text — never parsed for links.
 */
import React, { useEffect, useMemo, useRef, useState } from 'react';
import { FlatList, Share, StyleSheet, Text, TextInput, TouchableOpacity, View } from 'react-native';
import type { PopupTokens } from './PopupShell';
import { scrollLane } from '../constants/popupTokens';
import { ModeLabel } from './ModeIcon';
import { MESH_VIEW_MAX, filterMeshRows, hhmmss, meshChannels, meshExportName, meshHopsText, meshIsLive, meshLogCsv, meshLogTitle,
         meshLogTxt, meshNetIconId, meshNetName, meshNetOf, meshNetsOf, meshShownLine, mergeMeshRows, parseMeshLog, sameHourItems,
         ymd, type MeshLogItem, type MeshRow } from '../utils/meshLog';

type Item = MeshLogItem & { f: string };
export default function MeshLogView({ item, body, readItem, listItems, pt }: {
  item: Item; body: string;
  /** An item's text by its file name (null = gone). */
  readItem: (f: string) => Promise<string | null>;
  /** The gallery's newest meshlog items (the same hour's other networks are found among them). */
  listItems: () => Promise<Item[]>;
  pt: PopupTokens;
}) {
  const s = useMemo(() => makeStyles(pt), [pt]);
  const [sources, setSources] = useState<{ it: Item; body: string }[]>([{ it: item, body }]);
  const [net, setNet] = useState(meshNetOf(item));
  const [channel, setChannel] = useState('');
  const [query, setQuery] = useState('');
  const [utc, setUtc] = useState(false);
  /* ★ where the thread sits: the running hour at its newest (the bottom), a finished hour at its start; a re-read keeps the
   *  reader's place unless they were at the bottom (then the new messages come into view) — the web's rule (meshLogDom.ts) */
  const listRef = useRef<FlatList<MeshRow>>(null);
  const atBottom = useRef(true);
  const follow = useRef(meshIsLive(item, Date.now() / 1000));
  useEffect(() => {   // ★ a new view (a chip, the search, LOCAL/UTC): the running hour to its newest, a finished one to its start
    follow.current = meshIsLive(item, Date.now() / 1000); atBottom.current = true;
    if (follow.current) listRef.current?.scrollToEnd({ animated: false }); else listRef.current?.scrollToOffset({ offset: 0, animated: false });
  }, [net, channel, query, utc]);   // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => {
    let live = true, timer: ReturnType<typeof setTimeout> | null = null;
    const others = async () => {
      try {
        const list = await listItems();
        const same = sameHourItems(list.find((x) => x.f === item.f) || item, list);
        const got: { it: Item; body: string }[] = [];
        for (const x of same) {
          const b = x.f === item.f && !meshIsLive(x, Date.now() / 1000) ? body : await readItem(x.f);
          if (b != null) got.push({ it: x, body: b });
        }
        if (live && got.length) setSources(got);
      } catch { /* the opened item alone */ }
      if (live && meshIsLive(item, Date.now() / 1000)) timer = setTimeout(() => { void others(); }, 60000);
    };
    void others();
    return () => { live = false; if (timer) clearTimeout(timer); };
  }, [item, body]);   // eslint-disable-line react-hooks/exhaustive-deps
  const rows = useMemo(() => mergeMeshRows(sources.map((x) => parseMeshLog(x.body, x.it.t, meshNetOf(x.it)))), [sources]);
  const nets = useMemo(() => meshNetsOf(rows), [rows]);
  const netNow = net && nets.length && !nets.includes(net) ? '' : net;
  const byNet = useMemo(() => filterMeshRows(rows, { net: netNow }), [rows, netNow]);
  const chans = useMemo(() => meshChannels(byNet), [byNet]);
  const chNow = channel && !chans.includes(channel) ? '' : channel;
  const shown = useMemo(() => filterMeshRows(byNet, { channel: chNow, query }), [byNet, chNow, query]);
  const head = sources.length > 1 && !netNow
    ? `Mesh public · ${ymd(item.t, utc)} ${hhmmss(item.t, utc).slice(0, 5)}–${hhmmss(item.t + 3600, utc).slice(0, 5)}${utc ? ' UTC' : ''} · every network`
    : meshLogTitle((sources.find((x) => meshNetOf(x.it) === netNow) || sources[0]).it, Date.now() / 1000, utc);
  const share = (ext: 'txt' | 'csv') => {
    const text = ext === 'txt' ? meshLogTxt(shown, head, utc) : meshLogCsv(shown);
    void Share.share({ title: meshExportName(netNow, item.t, ext, utc), message: text }).catch(() => {});
  };
  const chip = (label: string, on: boolean, a11y: string, press: () => void, icon = '') => (
    <TouchableOpacity key={a11y} onPress={press} accessibilityRole="button" accessibilityState={{ selected: on }} accessibilityLabel={a11y}
                      style={[s.key, on && { borderColor: pt.ink.selected, backgroundColor: pt.ink.selectedBg }]}>
      <ModeLabel id={icon} iconSize={12} color={on ? pt.ink.selected : pt.ink.key} style={[s.keyText, on && { color: pt.ink.selected }]}>{label}</ModeLabel>
    </TouchableOpacity>
  );
  const renderRow = ({ item: r }: { item: MeshRow }) => {
    const meta = [sources.length > 1 && !netNow ? meshNetName(r.net) : '', r.channel, meshHopsText(r), r.snr != null ? `SNR ${r.snr} dB` : '']
      .filter((x) => !!x).join('  ·  ');
    return (
      <View style={s.bubble} accessible accessibilityLabel={`${r.from || r.id || 'unknown sender'}, ${hhmmss(r.t, utc)}${r.channel ? `, on ${r.channel}` : ''}: ${r.text}`}>
        <View style={s.head}>
          <Text style={s.from} numberOfLines={1}>{r.from || r.id || 'unknown sender'}</Text>
          <Text style={s.time}>{hhmmss(r.t, utc)}</Text>
        </View>
        <Text style={s.text} selectable>{r.text}</Text>
        {!!meta && <Text style={s.meta}>{meta}</Text>}
      </View>
    );
  };
  return (
    <View style={{ flex: 1 }}>
      <Text style={s.dim}>{head}</Text>
      {nets.length > 1 && (
        <View style={s.bar} accessibilityRole="toolbar" accessibilityLabel="Network">
          {chip('ALL NETWORKS', !netNow, 'Every network heard this hour', () => setNet(''))}
          {nets.map((n) => chip(meshNetName(n), netNow === n, `Only ${meshNetName(n)}`, () => setNet(n), meshNetIconId(n)))}
        </View>
      )}
      {chans.length > 1 && (
        <View style={s.bar} accessibilityRole="toolbar" accessibilityLabel="Channel">
          {chip('ALL CHANNELS', !chNow, 'Every channel', () => setChannel(''))}
          {chans.slice(0, 12).map((c) => chip(c === '-' ? 'NO CHANNEL' : c, chNow === c, `Only channel ${c}`, () => setChannel(c)))}
        </View>
      )}
      <View style={s.bar}>
        <TextInput value={query} onChangeText={setQuery} placeholder="Search sender, channel or message…" placeholderTextColor={pt.ink.textFaint}
                   style={s.search} accessibilityLabel="Search the messages" autoCorrect={false} autoCapitalize="none" clearButtonMode="while-editing" />
        {chip(utc ? 'UTC' : 'LOCAL', utc, utc ? 'Times in UTC — show local time' : 'Times in your local time — show UTC', () => setUtc((v) => !v))}
        {chip('EXPORT .TXT', false, 'Share the messages shown as text', () => share('txt'))}
        {chip('EXPORT .CSV', false, 'Share the messages shown as a spreadsheet (CSV)', () => share('csv'))}
      </View>
      <FlatList ref={listRef} style={s.list} contentContainerStyle={[{ paddingVertical: 6 }, scrollLane]} data={shown.slice(-MESH_VIEW_MAX)}
                keyExtractor={(r, i) => `${r.t}-${r.net}-${i}`} renderItem={renderRow}
                initialNumToRender={40} windowSize={9} keyboardShouldPersistTaps="handled"
                onScroll={(e) => { const { contentOffset: o, contentSize: c, layoutMeasurement: l } = e.nativeEvent; atBottom.current = c.height - o.y - l.height < 24; }}
                scrollEventThrottle={100}
                onContentSizeChange={() => { if (follow.current && atBottom.current) listRef.current?.scrollToEnd({ animated: false }); }}
                ListEmptyComponent={<Text style={[s.dim, { padding: 10 }]}>{rows.length ? 'No message matches.' : 'No messages in this item.'}</Text>} />
      <Text style={s.dim}>{meshShownLine(shown.length, byNet.length, utc)
        + (shown.length > MESH_VIEW_MAX ? ` · the newest ${MESH_VIEW_MAX} drawn — search to narrow, or EXPORT for all` : '')}</Text>
    </View>
  );
}

function makeStyles(pt: PopupTokens) {
  return StyleSheet.create({
    bar: { flexDirection: 'row', flexWrap: 'wrap', alignItems: 'center', marginBottom: 4 },
    key: { borderWidth: 1, borderColor: pt.ink.keyBorder, borderRadius: 6, paddingHorizontal: 9, paddingVertical: 5, marginRight: 6, marginBottom: 6 },
    keyText: { color: pt.ink.key, fontSize: 12, letterSpacing: 1 },
    search: { flexGrow: 1, flexBasis: 160, minWidth: 0, borderWidth: 1, borderColor: pt.ink.keyBorder, borderRadius: 6, paddingHorizontal: 8,
              paddingVertical: 5, marginRight: 6, marginBottom: 6, color: pt.ink.text, fontSize: 13 },
    list: { flex: 1, borderWidth: 1, borderColor: pt.ink.border, borderRadius: 8, backgroundColor: 'rgba(0,0,0,0.25)' },
    // ★ a chat bubble: the sender and time above the text, the channel / hops / SNR small below
    bubble: { alignSelf: 'flex-start', maxWidth: '88%', minWidth: '45%', marginHorizontal: 8, marginBottom: 6, paddingHorizontal: 10, paddingVertical: 6,
              borderWidth: 1, borderColor: pt.ink.keyBorder, borderRadius: 12, borderBottomLeftRadius: 3, backgroundColor: 'rgba(255,255,255,0.04)' },
    head: { flexDirection: 'row', alignItems: 'baseline' },
    from: { color: pt.ink.selected, fontSize: 12, fontWeight: '600', flexShrink: 1, marginRight: 10 },
    time: { color: pt.gold.readout, fontSize: 12, fontVariant: ['tabular-nums'], marginLeft: 'auto' },
    text: { color: pt.ink.text, fontSize: 14, marginTop: 2, lineHeight: 19 },
    meta: { color: pt.ink.textDim, fontSize: 11, marginTop: 3 },
    dim: { color: pt.ink.textDim, fontSize: 12, marginVertical: 4 },
  });
}
