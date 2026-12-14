/**
 * ★★ 12-14 THE APP GALLERY'S AMATEUR SPOTS TAB — the web's (web/client/src/lazy/amateurTab.ts) in React Native, the rules
 * shared (src/utils/amateurSpots.ts). Stuart 12-10: DIGITAL SPOTS renamed (it holds CW, PSK and RTTY spots too); on a
 * server that leaves the spot summary cards out of its lists (gallery.json "sum":true, ?nosum=1) this tab shows:
 *  • DECODING NOW — spots a minute and countries over the last 10 min, every band the server is set to decode (zeros
 *    dimmed) and every spotting mode; /vibeserver/gallery/spots-live.json, every 10 s at most while the tab shows.
 *  • the DIGI MODES MAP row (the overlay's own, handed in as `mapRow`).
 *  • THE HOURLY HISTORY — a bar a UTC hour, then each hour (newest open): its FULL band table as the server saved it
 *    (2200m … 10m then VHF/UHF, zeros dimmed and not pressable), ▲▼ against the hour before; a band opens its modes and
 *    its cards. /vibeserver/gallery/spots-history.json?since= (the time range); the search narrows by band and mode.
 *  ★ Light: the history is shaped once per answer / search (useMemo); a band table is built only for an OPEN hour; the
 *    hours are a FlatList (a 30-day range is hundreds of hours).
 */
import React, { useCallback, useMemo, useState } from 'react';
import { FlatList, StyleSheet, Text, TouchableOpacity, View } from 'react-native';
import Svg, { Rect, Text as SvgText } from 'react-native-svg';
import { scrollLane, type PopupTokens } from './PopupShell';
import { useLivePoll } from '../hooks/useLivePoll';
import { LIVE_EVERY_MS, bandList, byHour, bandWords, hourBands, hourTable, modeCountsOf, rowModeCounts, sumModeCounts, dayText, findWords, fmtN,
         histRows, hourText, liveLines, rowMatches, type HistAnswer, type HistRow, type Hour, type LiveAnswer } from '../utils/amateurSpots';

export const AM_FIND_PLACEHOLDER = 'Band or mode — 20m, FT8, CW…';
export const AM_NOTE = 'Spots from background decoding and listeners’ decoders, every radio on this server. Times are UTC.';

type HourItem = { hr: Hour; prev: Hour | null; day: string | null };

export default function GalleryAmateurTab({ pt, getJson, getText, range, rangeWords, find, active, onOpen, mapRow }: {
  pt: PopupTokens;
  /** a server path → its JSON (null = failed); the overlay's fetch with its auth */
  getJson: (path: string) => Promise<any>;
  /** a gallery file's text (a card's per-mode counts), null = could not read */
  getText: (f: string) => Promise<string | null>;
  /** the gallery's time range query part ("&since=86400") and its phrase ("in the last 24 hours"; '' = ALL) */
  range: string; rangeWords: string;
  /** the gallery's search */
  find: string;
  /** the tab shows (the gallery open, no item over it): the live readout is asked only then */
  active: boolean;
  /** a band-hour's card opened */
  onOpen: (r: HistRow) => void;
  mapRow?: React.ReactNode;
}) {
  const s = useMemo(() => makeStyles(pt), [pt]);
  const [hist, setHist] = useState<HistAnswer | null | undefined>(undefined);
  const [nowSec, setNowSec] = useState(() => Date.now() / 1000);
  const [w, setW] = useState(320);
  // ★ the history: asked when the tab opens and on a new range (the search narrows what came, as on the web)
  React.useEffect(() => {
    let live = true;
    setHist(undefined);
    getJson(`/vibeserver/gallery/spots-history.json?v=1${range}`).then((j) => { if (live) { setHist(j ?? null); setNowSec(Date.now() / 1000); } });
    return () => { live = false; };
  }, [range]);   // eslint-disable-line react-hooks/exhaustive-deps
  const liveJ = useLivePoll<LiveAnswer>(() => getJson('/vibeserver/gallery/spots-live.json'), active, LIVE_EVERY_MS);

  const words = useMemo(() => findWords(find), [find]);
  const shaped = useMemo(() => {
    if (!hist) return null;
    const all = histRows(hist);
    const rows = all.filter((r) => rowMatches(r, words));
    const ledger = hourBands(hist);
    // ★ a saved hour with no spots on any band shows (every band 0); while searching, only hours with a band it matches
    const hours = byHour(rows, ledger).filter((hr) => hr.rows.length || !words.length || (hr.bands ?? []).some((b) => rowMatches({ h: hr.h, b, m: '', s: 0, c: 0 }, words)));
    const fallback = bandList(hours.filter((x) => !x.bands));
    const sum = rows.reduce((t, r) => t + r.s, 0);
    const items: HourItem[] = [];
    let day = -1;
    hours.forEach((hr, i) => {
      const d = Math.floor(hr.h / 86400);
      const prev = hours[i + 1] && hours[i + 1].h === hr.h - 3600 ? hours[i + 1] : null;
      items.push({ hr, prev, day: d !== day ? dayText(hr.h, nowSec) : null });
      day = d;
    });
    return { anyRows: all.length > 0, hours, fallback, sum, items, more: !!hist.more };
  }, [hist, words, nowSec]);

  // ★ the newest hour open, as the web's; others on a press
  const [openH, setOpenH] = useState<ReadonlySet<number>>(new Set());
  const newest = shaped?.hours[0]?.h ?? 0;
  React.useEffect(() => { setOpenH(new Set(newest ? [newest] : [])); }, [newest]);
  const toggleH = useCallback((h: number) => setOpenH((o) => { const n = new Set(o); if (n.has(h)) n.delete(h); else n.add(h); return n; }), []);

  const head = (
    <View>
      <LiveBox j={liveJ} s={s} w={w} />
      {mapRow ? <View style={{ marginTop: 8 }}>{mapRow}</View> : null}
      <Text style={s.h3} accessibilityRole="header">HOURLY HISTORY</Text>
      {hist === undefined ? <Text style={s.note}>Loading…</Text>
        : !hist ? <Text style={s.note}>The history did not load — try again.</Text>
        : !shaped || !shaped.hours.length ? (
          <Text style={s.note}>{shaped?.anyRows && words.length ? `No hours match “${find.trim()}” ${rangeWords || 'in the gallery'}.`
            : `No hourly spot cards ${rangeWords || 'in the gallery'}. An hour is written when it closes, for each dial background decoding or a listener spotted on.`}</Text>
        ) : (<>
          <HourChart hours={shaped.hours} w={w} pt={pt} />
          <Text style={s.tot}><Text style={s.big2}>{fmtN(shaped.sum)}</Text>{` spots in ${shaped.hours.length} hour${shaped.hours.length === 1 ? '' : 's'}`}</Text>
          <Text style={s.note}>{`${rangeWords ? `Hours ${rangeWords}` : 'Every hour still in the gallery'}${words.length ? ` · matching “${find.trim()}”` : ''}. `
            + 'Countries are counted per band: an hour’s “≥” is the most on one band (a country heard on two bands is not counted twice). Press an hour for its bands; ▲ ▼ is each band against the hour before; press a band for its modes and cards.'
            + (shaped.more ? ' The oldest hours are not shown — choose a shorter range.' : '')}</Text>
        </>)}
    </View>
  );
  return (
    <View style={{ flex: 1 }} onLayout={(e) => setW(e.nativeEvent.layout.width)}>
      <FlatList data={shaped?.items ?? []} keyExtractor={(x) => String(x.hr.h)} contentContainerStyle={scrollLane}
                extraData={openH} ListHeaderComponent={head} initialNumToRender={12} windowSize={7}
                renderItem={({ item }) => (
                  <HourRow it={item} open={openH.has(item.hr.h)} onToggle={toggleH} fallback={shaped!.fallback} words={words}
                           s={s} onOpen={onOpen} getText={getText} />
                )} />
    </View>
  );
}

/** DECODING NOW (the web's paintLive). */
function LiveBox({ j, s, w }: { j: LiveAnswer | null | undefined; s: Styles; w: number }) {
  const r = useMemo(() => liveLines(j), [j]);
  const cols = Math.max(1, Math.floor((w - 20) / 170));
  let body: React.ReactNode;
  if (!r) body = <Text style={s.dim}>{j == null ? 'Waiting for the server…' : 'This server does not say what it is decoding (an older version).'}</Text>;
  else if (!r.on || (!r.modes.length && !r.bands.length)) {
    body = <Text style={s.dim}>{r.on ? `Nothing spotted in the last ${r.windowMin} minutes.` : 'No spotting decoder has run in the last 20 minutes — background decoding or a listener’s FT8 / CW / PSK / RTTY decoder fills this.'}</Text>;
  } else {
    body = (<>
      <View style={s.liveHead} accessible accessibilityLabel={`${r.total} spots in all, ${r.countries} countries, last ${r.windowMin} minutes, every radio`}>
        <Text style={s.text}><Text style={s.big}>{r.total}</Text>{' spots in all'}</Text>
        <Text style={s.text}><Text style={s.big}>{fmtN(r.countries)}</Text>{` countr${r.countries === 1 ? 'y' : 'ies'}`}</Text>
        <Text style={s.dim}>{`last ${r.windowMin} min · every radio`}</Text>
      </View>
      {r.bands.map((b) => (
        <View key={b.band} style={[s.tr, !b.spots && s.zero]} accessible
              accessibilityLabel={b.spots ? `${bandWords(b.band)}: ${fmtN(b.spots)} spots, ${b.rate}, ${fmtN(b.countries)} countries` : `${bandWords(b.band)}: nothing`}>
          <Text style={[s.text, s.cBand]}>{bandWords(b.band)}</Text>
          <Text style={[s.text, s.cNum]}>{`${fmtN(b.spots)} spots`}</Text>
          <Text style={[s.dim, s.cRate]}>{b.spots ? b.rate : ''}</Text>
          <Text style={[s.text, s.cNum]}>{`${fmtN(b.countries)} ctry`}</Text>
        </View>
      ))}
      <View style={s.modes}>
        {r.modes.map((m) => (
          <View key={m.mode} style={[s.mode, { width: `${100 / cols}%` }]} accessible
                accessibilityLabel={`${m.mode}: ${m.rate}, ${fmtN(m.countries)} countries`}>
            <Text style={s.modeName}>{m.mode}</Text>
            <Text style={s.text}>{`${m.rate} · ${fmtN(m.countries)} ctry`}</Text>
          </View>
        ))}
      </View>
    </>);
  }
  return (
    <View style={s.live}>
      <Text style={[s.h3, { marginTop: 0 }]} accessibilityRole="header">DECODING NOW</Text>
      {body}
    </View>
  );
}

/** Spots per hour, oldest left → newest right, up to 48 bars; a tick every 6 UTC hours (the web's chart). */
const HourChart = React.memo(function HourChart({ hours, w, pt }: { hours: Hour[]; w: number; pt: PopupTokens }) {
  const H = 64, B = 14;
  const bars = useMemo(() => {
    const list = hours.slice(0, 48).reverse();
    if (!list.length) return null;
    const first = list[0].h, last = list[list.length - 1].h, span = Math.max(1, (last - first) / 3600 + 1);
    const max = Math.max(1, ...list.map((x) => x.spots));
    const bw = w / span;
    const rects = list.map((x) => {
      const i = (x.h - first) / 3600, hgt = Math.max(1, (x.spots / max) * (H - B - 4));
      return { k: x.h, x: i * bw + 0.5, w: Math.max(1, bw - 1), y: H - B - hgt, h: hgt };
    });
    const ticks: { x: number; t: string }[] = [];
    for (let i = 0; i < span; i++) {
      const hh = new Date((first + i * 3600) * 1000).getUTCHours();
      if (hh % 6 === 0) ticks.push({ x: i * bw + 1, t: String(hh).padStart(2, '0') });
    }
    return { rects, ticks, n: list.length, max };
  }, [hours, w]);
  if (!bars) return null;
  return (
    <View accessible accessibilityRole="image" accessibilityLabel={`Spots an hour, ${bars.n} hours, the most ${fmtN(bars.max)}`}
          style={{ backgroundColor: 'rgba(0,0,0,0.25)', borderRadius: 4, marginBottom: 4 }}>
      <Svg width={w} height={H}>
        {bars.rects.map((r) => <Rect key={r.k} x={r.x} y={r.y} width={r.w} height={r.h} fill={pt.gold.readout} opacity={0.75} />)}
        {bars.ticks.map((t) => <SvgText key={t.x} x={t.x} y={H - 2} fontSize={11} fill={pt.ink.textDim}>{t.t}</SvgText>)}
      </Svg>
    </View>
  );
});

/** One hour: its line (totals), pressed its band table; a band with spots opens its modes and cards. */
const HourRow = React.memo(function HourRow({ it, open, onToggle, fallback, words, s, onOpen, getText }: {
  it: HourItem; open: boolean; onToggle: (h: number) => void; fallback: string[]; words: string[]; s: Styles;
  onOpen: (r: HistRow) => void; getText: (f: string) => Promise<string | null>;
}) {
  const { hr, prev, day } = it;
  const lines = useMemo(() => (open ? hourTable(hr, prev, fallback, words) : []), [open, hr, prev, fallback, words]);
  const [subs, setSubs] = useState<Record<string, string>>({});   // band → its modes' words ('Reading…' while read)
  const toggleBand = (r: HistRow) => {
    if (subs[r.b] !== undefined) { setSubs((x) => { const n = { ...x }; delete n[r.b]; return n; }); return; }
    const said = (l: [string, number][]) => (l.length ? l.map(([m, n]) => `${m} ${fmtN(n)}`).join(' · ') : r.m.split('+').join(' · '));
    const ms = rowModeCounts(r);   // ★★ 12-11 the server's ledger counts: nothing to read
    if (ms) { setSubs((x) => ({ ...x, [r.b]: said(ms) })); return; }
    setSubs((x) => ({ ...x, [r.b]: 'Reading…' }));
    void Promise.all(cardsOf(r).map((c) => getText(c.f).then((t) => (t ? modeCountsOf(t) : [])))).then((ls) => {
      setSubs((x) => (x[r.b] === undefined ? x : { ...x, [r.b]: said(sumModeCounts(ls)) }));
    });
  };
  return (
    <View>
      {!!day && <Text style={s.day} accessibilityRole="header">{day}</Text>}
      <TouchableOpacity onPress={() => onToggle(hr.h)} accessibilityRole="button" accessibilityState={{ expanded: open }}
                        accessibilityLabel={`${hourText(hr.h)}: ${fmtN(hr.spots)} spots, at least ${fmtN(hr.countriesFloor)} countries${hr.partial ? ', part of the hour' : ''}`}
                        style={s.hh}>
        <Text style={[s.read, { flex: 1 }]}>
          <Text style={s.dim}>{open ? '▾ ' : '▸ '}</Text>{hourText(hr.h)}
          {hr.partial && <Text style={s.part}>{'  PART'}</Text>}
        </Text>
        <Text style={s.read}>{`${fmtN(hr.spots)} spots · ≥${fmtN(hr.countriesFloor)} countr${hr.countriesFloor === 1 ? 'y' : 'ies'}`}</Text>
      </TouchableOpacity>
      {open && (
        <View style={{ marginBottom: 6 }}>
          {lines.map((ln) => {
            const r = ln.row;
            const trend = ln.trend === '=' ? '' : ln.trend;
            const cells = (<>
              <Text style={[s.text, s.cBand]}>{bandWords(ln.b)}</Text>
              <Text style={[s.text, s.cTr, trend === '▲' ? s.up : trend === '▼' ? s.dn : null]}>{trend}</Text>
              <Text style={[s.text, s.cNum]}>{`${fmtN(ln.s)} spots`}</Text>
              <Text style={[s.text, s.cNum]}>{`${fmtN(ln.c)} ctry`}</Text>
              <Text style={[s.dim, s.cGo]}>{r ? (subs[r.b] !== undefined ? '▾' : '▸') : ''}</Text>
            </>);
            if (!r) return <View key={ln.b} style={[s.tr, s.zero]} accessible accessibilityLabel={`${bandWords(ln.b)}: 0 spots`}>{cells}</View>;
            const sub = subs[r.b];
            const cards = sub !== undefined ? cardsOf(r) : [];
            return (
              <View key={ln.b}>
                <TouchableOpacity onPress={() => toggleBand(r)} style={s.tr} accessibilityRole="button" accessibilityState={{ expanded: sub !== undefined }}
                                  accessibilityLabel={`${bandWords(ln.b)} ${hourText(r.h)}: ${r.s} spots, ${r.c} countries${trend && ln.before !== null ? `, ${fmtN(ln.before)} the hour before` : ''} — show its modes`}>
                  {cells}
                </TouchableOpacity>
                {sub !== undefined && (
                  <View style={s.sub}>
                    <Text style={s.dim}>{sub}</Text>
                    <View style={{ flexDirection: 'row', flexWrap: 'wrap' }}>
                      {cards.map((c) => (
                        <TouchableOpacity key={c.f} onPress={() => onOpen({ ...r, f: c.f, k: c.k })} accessibilityRole="link" style={s.cardLink}>
                          <Text style={s.read}>{`${cards.length > 1 ? (/-(\d\d)(\d\d)\d\d-/.exec(c.f)?.slice(1, 3).join(':') ?? 'card') + ' card' : 'Open the card'} ›`}</Text>
                        </TouchableOpacity>
                      ))}
                    </View>
                  </View>
                )}
              </View>
            );
          })}
        </View>
      )}
    </View>
  );
});
const cardsOf = (r: HistRow) => (r.fs && r.fs.length ? r.fs : r.f ? [{ f: r.f, k: r.k || 'ft8', s: r.s }] : []);

type Styles = ReturnType<typeof makeStyles>;
function makeStyles(pt: PopupTokens) {
  const line = 'rgba(255,160,0,0.12)';
  return StyleSheet.create({
    h3: { color: pt.ink.textDim, fontSize: 12, letterSpacing: 2, marginTop: 14, marginBottom: 6 },
    text: { color: pt.ink.text, fontSize: 13, fontVariant: ['tabular-nums'] },
    read: { color: pt.gold.readout, fontSize: 13, fontVariant: ['tabular-nums'] },
    dim: { color: pt.ink.textDim, fontSize: 12 },
    note: { color: pt.ink.textDim, fontSize: 12, lineHeight: 17, marginVertical: 6 },
    big: { color: pt.gold.readout, fontSize: 22, fontVariant: ['tabular-nums'] },
    big2: { color: pt.gold.readout, fontSize: 15, fontVariant: ['tabular-nums'] },
    tot: { color: pt.gold.readout, fontSize: 13, marginTop: 4 },
    live: { borderWidth: 1, borderColor: pt.ink.border, borderRadius: 6, paddingHorizontal: 10, paddingVertical: 8, backgroundColor: 'rgba(255,184,51,0.03)' },
    liveHead: { flexDirection: 'row', flexWrap: 'wrap', alignItems: 'baseline', columnGap: 14, rowGap: 2, marginBottom: 4 },
    tr: { flexDirection: 'row', alignItems: 'center', paddingVertical: 4, borderTopWidth: StyleSheet.hairlineWidth, borderTopColor: line },
    zero: { opacity: 0.5 },
    cBand: { flex: 1, minWidth: 52 },
    cTr: { width: 18, textAlign: 'center' },
    cNum: { minWidth: 70, textAlign: 'right', marginLeft: 6 },
    cRate: { minWidth: 60, textAlign: 'right', marginLeft: 6 },
    cGo: { width: 18, textAlign: 'right' },
    up: { color: pt.ink.m.good }, dn: { color: pt.ink.m.bad },
    modes: { flexDirection: 'row', flexWrap: 'wrap', marginTop: 4 },
    mode: { flexDirection: 'row', justifyContent: 'space-between', paddingVertical: 3, paddingRight: 14, borderTopWidth: StyleSheet.hairlineWidth, borderTopColor: line },
    modeName: { color: pt.gold.readout, fontSize: 13 },
    day: { color: pt.ink.textDim, fontSize: 12, letterSpacing: 1, marginTop: 12, marginBottom: 4, paddingBottom: 2,
           borderBottomWidth: StyleSheet.hairlineWidth, borderBottomColor: pt.ink.border },
    hh: { flexDirection: 'row', flexWrap: 'wrap', paddingVertical: 6, columnGap: 10, borderBottomWidth: StyleSheet.hairlineWidth, borderBottomColor: 'rgba(255,160,0,0.10)' },
    part: { color: '#e0c97a', fontSize: 11 },
    sub: { paddingLeft: 18, paddingBottom: 8, paddingTop: 2 },
    cardLink: { marginRight: 14, marginTop: 4, paddingVertical: 4 },
  });
}
