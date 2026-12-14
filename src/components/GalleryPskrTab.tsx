/**
 * ★★ 12-14 THE APP GALLERY'S PSK REPORTER TAB — the web's (web/client/src/lazy/pskrTab.ts) in React Native, the rules
 * shared (src/utils/pskrTab.ts). Stuart's design, modelled on his UberSDR badge (the rank idea is M9PSY's; our own code);
 * it replaces beta90's one-line RANK card. Drawn only while the server reports to PSK Reporter (ranks.json "on").
 *  • The head: the call, when PSK Reporter's figures were fetched, "currently sending" (pskr-rate.json, every 10 s at
 *    most while the tab shows).
 *  • OVERALL — LAST 24 HOURS: reports and countries — the place, ▲▼ against the previous snapshot, the day's trend, the
 *    24 h graph, start / previous / current (held) / best; NOT in the top 50: No. 50's figure, and (opt-in) PSK
 *    Reporter's own 24 h total for this server against it — "ahead of No. 50" when ours is fresher than its table.
 *  • BY BAND: exactly the bands this server reports, each with both measures; WSPR (wspr.live) when listed.
 *  ★★★ ONLY PSK REPORTER'S OWN FIGURES, NO INVENTED PLACES (Stuart 12-10: "I'd rather it said nothing than lie").
 *  ★ Light: the whole tab's model is built once per answer (useMemo); the graphs are a few SVG paths.
 */
import React, { useMemo, useState } from 'react';
import { ActivityIndicator, ScrollView, StyleSheet, Text, View } from 'react-native';
import Svg, { Circle, Line, Path, Text as SvgText } from 'react-native-svg';
import { scrollLane, type PopupTokens } from './PopupShell';
import { useLivePoll } from '../hooks/useLivePoll';
import { DAY, TOP_LISTED, ago, bandName, best24, dayClose, dayTrend, utcDate, droppedOut, fmtDur, fmtN, gaps, gridBands, heldFor, last24, overall,
         series, snapTime, stepTrend, wsprSeries, isBand, bandOrder, reportBands, reportBandsLine, rateLines, RATE_EVERY_MS,
         ownTotals, notListedLine, ownOnlyLine, ownSourceLines, type RateAnswer, type Measure, type Pt, type RanksHistory, type RanksNow } from '../utils/pskrTab';

const hm = (t: number) => { const d = new Date(t * 1000); return `${String(d.getHours()).padStart(2, '0')}:${String(d.getMinutes()).padStart(2, '0')}`; };
const WORD: Record<Measure, [string, string]> = { reports: ['report', 'reports'], countries: ['country', 'countries'] };
const nWord = (n: number, m: Measure) => `${fmtN(n)} ${n === 1 ? WORD[m][0] : WORD[m][1]}`;
const heldWords = (sec: number) => (sec >= DAY ? 'all 24 h' : fmtDur(sec));
const arrow = (dir: 'up' | 'down' | 'same') => (dir === 'up' ? '▲' : dir === 'down' ? '▼' : '●');

/** Everything the tab draws, from one pair of answers (built once). */
type MeasureModel = { m: Measure; pts: Pt[]; rank: number | null; n: number | null; bar: number | undefined; you: number | null };
function buildModel(now: RanksNow, hist: RanksHistory | null, nowSec: number) {
  const call = (now.call || hist?.call || '').toUpperCase();
  const r = now.ranks;
  const psk = r?.psk ?? null;
  const own = ownTotals(now, nowSec);
  const times = (hist?.snaps ?? []).map((x) => snapTime(x));
  const gp = gaps(times, nowSec);
  const ov = (['reports', 'countries'] as Measure[]).map((m) => {
    const o = overall(r, m);
    const you = own.state === 'ok' ? (m === 'reports' ? own.reports : own.countries) : null;
    return { m, fromAll: o.fromAll, mm: { m, pts: o.fromAll ? last24(series(hist, call, 'all', m), nowSec) : [], rank: o.rank, n: o.n, bar: psk?.top50?.all?.[m], you } as MeasureModel };
  });
  const rb = reportBands(now);
  const bands = gridBands(now, hist, nowSec).map((b) => {
    const cur = psk?.bands?.[b] ?? {};
    const ms = (['reports', 'countries'] as Measure[]).map((m) => {
      const n = cur[m === 'reports' ? 'reportsN' : 'countriesN'];
      return { m, pts: last24(series(hist, call, b, m), nowSec), rank: typeof cur[m] === 'number' ? cur[m]! : null, n: typeof n === 'number' ? n : null,
               bar: psk?.top50?.[b]?.[m], you: null } as MeasureModel;   // ★ per band: PSK Reporter gives no per-band total for us
    });
    const listedNow = cur.reports != null || cur.countries != null;
    return { b, ms, out: !listedNow && !!droppedOut(ms[0].pts, nowSec) };
  });
  const ws = r?.wspr;
  const wspr = ws ? Object.keys(ws.bands ?? {}).filter((b) => isBand(b) && (!rb || rb.includes(b))).sort(bandOrder)
    .filter((b) => typeof ws.bands![b].rank === 'number')
    .map((b) => ({ b, rank: ws.bands![b].rank!, n: ws.bands![b].n, pts: last24(wsprSeries(hist, call, b), nowSec) })) : [];
  const notes: string[] = [
    `PSK Reporter lists the top ${TOP_LISTED} receivers per band (and overall), never more. Outside it there is no place to show, so the tab shows `
      + `No. ${TOP_LISTED}’s figure` + (own.state === 'off' ? '.' : ', and overall this server’s own 24 h totals as PSK Reporter counts them.'),
    own.state === 'off'
      ? 'This server’s own 24 h totals can be shown overall: switch on “Show this server’s own 24-hour totals from PSK Reporter” in the server’s PSK Reporter settings.'
      : 'This server’s own totals are PSK Reporter’s figures (as its map shows them), fetched hourly; nothing is shown when the last fetch failed or is over 2 h old. PSK Reporter gives no per-band total for a receiver, so the bands show No. 50’s figure only.',
  ];
  if (!psk || (!Object.keys(psk.bands ?? {}).length && !psk.all)) notes.unshift(`${call} is not in PSK Reporter’s top ${TOP_LISTED} on any band right now.`);
  return { call, psk, own, gp, hasTimes: times.length > 0, ov, rb, bands, wspr, notes, fetched: now.fetched };
}

export default function GalleryPskrTab({ pt, getJson, active }: {
  pt: PopupTokens;
  getJson: (path: string) => Promise<any>;
  /** the tab shows (the gallery open): "currently sending" is asked only then */
  active: boolean;
}) {
  const s = useMemo(() => makeStyles(pt), [pt]);
  const [ans, setAns] = useState<{ now: RanksNow | null; hist: RanksHistory | null; nowSec: number } | null>(null);
  const [w, setW] = useState(320);
  React.useEffect(() => {   // ★ asked each time the tab opens, as the web's
    let live = true;
    void Promise.all([getJson('/vibeserver/gallery/ranks.json'), getJson('/vibeserver/gallery/ranks-history.json')]).then(([now, hist]) => {
      if (live) setAns({ now, hist: hist && hist.on === true ? hist : null, nowSec: Date.now() / 1000 });
    });
    return () => { live = false; };
  }, []);   // eslint-disable-line react-hooks/exhaustive-deps
  const on = !!ans?.now && ans.now.on === true;
  const rate = useLivePoll<RateAnswer>(() => getJson('/vibeserver/gallery/pskr-rate.json'), active && on, RATE_EVERY_MS);
  const model = useMemo(() => (ans && on ? buildModel(ans.now!, ans.hist, ans.nowSec) : null), [ans, on]);

  if (!ans) return <ActivityIndicator style={{ marginTop: 24 }} />;
  if (!model) return <Text style={s.note}>This server is not reporting to PSK Reporter.</Text>;
  const nowSec = ans.nowSec;
  const ctx: Ctx = { s, pt, nowSec, rankFetched: model.psk?.fetched || 0 };
  const rl = rateLines(rate);
  // ★ the web's auto-fit grids: overall minmax(260px), bands minmax(230px) — one column on a phone
  const ovCols = Math.max(1, Math.floor((w + 8) / (260 + 8))), bandCols = Math.max(1, Math.floor((w + 8) / (230 + 8)));
  const cardW = (cols: number) => (cols > 1 ? (w - 8 * (cols - 1)) / cols : w);

  return (
    <ScrollView style={{ flex: 1 }} contentContainerStyle={scrollLane}>
      <View onLayout={(e) => setW(e.nativeEvent.layout.width)}>
        <View style={s.head}>
          {!!model.call && <Text style={s.call}>{model.call}</Text>}
          {!!model.psk?.fetched && <Text style={s.dim}>{`PSK Reporter updated ${hm(model.psk.fetched)} (${ago(model.psk.fetched, nowSec)})`}</Text>}
          {!!model.fetched && <Text style={s.dim}>{`checked ${hm(model.fetched)}`}</Text>}
        </View>
        {!!rl && (
          <View style={s.rate} accessible accessibilityLabel={`Currently sending to PSK Reporter: ${rl.total} in total${rl.modes.map(([m, v]) => `, ${v} ${m}`).join('')}`}>
            <Text style={s.dim}>Currently sending:</Text>
            <Text style={s.text}><Text style={s.read}>{rl.total}</Text>{' total'}</Text>
            {rl.modes.map(([m, v]) => <Text key={m} style={s.text}><Text style={s.read}>{v}</Text>{` ${m}`}</Text>)}
          </View>
        )}
        {!model.call ? (
          <Text style={s.note}>This server has not fetched its PSK Reporter places yet — they are asked for a few minutes after reporting starts, then hourly.</Text>
        ) : (<>
          {model.hasTimes && (model.gp.gaps.length > 0 || model.gp.covers < 23) && (
            <Text style={s.gap}>{`⚠ ${[
              ...model.gp.gaps.map((g) => (g.to >= nowSec - 60 ? `no new snapshot since ${when(g.from, nowSec)}` : `no snapshots ${when(g.from, nowSec)} – ${when(g.to, nowSec)}`)),
              ...(model.gp.covers < 23 ? [`the history covers ${model.gp.covers} h of the 24 (it builds up hourly)`] : []),
            ].join(' · ')} — trends and “held for” are less certain until the gap leaves the 24 h window.`}</Text>
          )}
          <Text style={s.h3} accessibilityRole="header">OVERALL — LAST 24 HOURS</Text>
          <View style={s.grid}>
            {model.ov.map((o) => (
              <View key={o.m} style={[s.card, { width: cardW(ovCols) }]}>
                {o.fromAll ? <MeasureView mm={o.mm} big ctx={ctx} width={cardW(ovCols) - 22} /> : (<>
                  {/* ★★ 12-10 without PSK Reporter's all-bands row the box says NOTHING about a place */}
                  <Text style={s.t}>{o.m === 'reports' ? 'Reports' : 'Countries'}</Text>
                  {o.mm.you != null && <Text style={s.short}>{ownOnlyLine(o.m, o.mm.you)}</Text>}
                  <Text style={s.note}>The all-bands place is not known yet — it comes with the directory’s next hourly fetch from PSK Reporter.</Text>
                </>)}
              </View>
            ))}
          </View>
          {ownSourceLines(model.own, hm).map((l) => <Text key={l} style={s.note}>{l}</Text>)}
          {(model.bands.length > 0 || !!model.rb) && <Text style={s.h3} accessibilityRole="header">BY BAND</Text>}
          {!!model.rb && <Text style={s.note}>{reportBandsLine(model.rb)}</Text>}
          {model.bands.length > 0 && (
            <View style={s.grid}>
              {model.bands.map((bd) => (
                <View key={bd.b} style={[s.card, bd.out && s.cardOut, { width: cardW(bandCols) }]}>
                  <Text style={s.call}>{bandName(bd.b)}</Text>
                  {bd.ms.map((mm, i) => (
                    <View key={mm.m} style={i > 0 ? s.mSep : null}>
                      <MeasureView mm={mm} big={false} ctx={ctx} width={cardW(bandCols) - 22} />
                    </View>
                  ))}
                </View>
              ))}
            </View>
          )}
          {model.wspr.length > 0 && (<>
            <Text style={s.h3} accessibilityRole="header">WSPR — WSPR.LIVE, LAST 24 HOURS</Text>
            <View style={s.grid}>
              {model.wspr.map((x) => (
                <View key={x.b} style={[s.card, { width: cardW(bandCols) }]}>
                  <Text style={s.call}>{bandName(x.b)}</Text>
                  <View style={s.row}>
                    <Text style={s.call}>{`No. ${x.rank}`}</Text>
                    <StepText pts={x.pts} s={s} />
                    {typeof x.n === 'number' && <Text style={s.dim}>{`${fmtN(x.n)} stations heard`}</Text>}
                  </View>
                  <RankGraph pts={x.pts} big={false} nowSec={nowSec} width={cardW(bandCols) - 22} pt={pt} />
                </View>
              ))}
            </View>
          </>)}
          {model.notes.map((n) => <Text key={n} style={s.note}>{n}</Text>)}
          <Text style={s.note}>Sources: PSK Reporter’s statistics page and wspr.live, read hourly by the VibeSDR directory. History: one snapshot an hour, kept on this server.</Text>
        </>)}
      </View>
    </ScrollView>
  );
}

type Ctx = { s: Styles; pt: PopupTokens; nowSec: number; rankFetched: number };
/** ★ a time in the 24 h window: "15:50", or "15:50 yesterday" (the window spans two days) */
const when = (t: number, nowSec: number) => hm(t) + (new Date(t * 1000).toDateString() !== new Date(nowSec * 1000).toDateString() ? ' yesterday' : '');

function StepText({ pts, s }: { pts: Pt[]; s: Styles }) {
  const st = stepTrend(pts);
  if (!st) return null;
  return <Text style={[s.text, st.dir === 'up' ? s.up : st.dir === 'down' ? s.down : s.same]} accessibilityLabel={`previous snapshot No. ${st.prev}`}>
    {/* ★ 12-14 the arrow is the last hourly step — said so (Stuart: "Improving today with a red down arrow") */}
    {st.dir === 'same' ? `${arrow('same')} same this hour` : `${arrow(st.dir)} ${st.delta > 0 ? '+' : '−'}${Math.abs(st.delta)} this hour`}</Text>;
}

/** One measure of one band (or the overall row): listed → place, trend, graph; not listed → the No. 50 line (the web's measureEl). */
function MeasureView({ mm, big, ctx, width }: { mm: MeasureModel; big: boolean; ctx: Ctx; width: number }) {
  const { s, nowSec } = ctx;
  const name = mm.m === 'reports' ? 'Reports' : 'Countries';
  const pts = mm.pts;
  if (mm.rank != null) {
    const d = dayTrend(pts), dc = dayClose(pts);
    const b = best24(pts, nowSec), held = heldFor(pts, nowSec), st2 = stepTrend(pts);
    const listed = pts.filter((p) => p.rank != null);
    return (
      <View>
        <View style={s.row}>
          <Text style={big ? s.t : s.dim}>{name}</Text>
          <Text style={big ? s.big : s.call}>{`No. ${mm.rank}`}</Text>
          <StepText pts={pts} s={s} />
          {/* ★ 12-14 NUMBERS, NOT A WORD: the day's best and where it stood 24 h ago, coloured by the day's direction */}
          {!!d && <Text style={[s.text, d.word === 'Improving' ? s.up : d.word === 'Declining' ? s.down : s.same]}
                        accessibilityLabel={`${d.word} over 24 h: ${b ? `best No. ${b.rank}, ` : ''}No. ${d.start} 24 hours ago`}>
            {`${b ? `Best 24 h No. ${b.rank} \u00b7 ` : ''}24 h ago No. ${d.start}`}</Text>}
          {/* ★★ 12-14 today against yesterday's close (00:00 UTC) — positions only (pskrTab dayClose) */}
          {!!dc && <Text style={[s.text, dc.word === 'Improving' ? s.up : dc.word === 'Declining' ? s.down : s.same]}
                         accessibilityLabel={`${dc.word} today: No. ${dc.cur} now, No. ${dc.close} at the close of ${utcDate(dc.closeT)}`}>
            {`${dc.word} today`}</Text>}
          {mm.n != null && <Text style={s.dim}>{`${nWord(mm.n, mm.m)} in 24 h`}</Text>}
        </View>
        <RankGraph pts={pts} big={big} nowSec={nowSec} width={width} pt={ctx.pt} />
        {big ? (
          <View style={{ marginVertical: 4 }}>
            {listed.length > 0 && <Kv k="Start" v={`No. ${listed[0].rank} at ${when(listed[0].t, nowSec)}`} s={s} />}
            {!!st2 && <Kv k="Previous" v={`No. ${st2.prev}`} s={s} />}
            <Kv k="Current" v={`No. ${mm.rank}${held ? ` · held ${heldWords(held)}` : ''}`} s={s} />
            {!!b && <Kv k="Best 24 h" v={`No. ${b.rank} at ${when(b.t, nowSec)}`} s={s} />}
          </View>
        ) : (() => {
          const bits: string[] = [];
          if (held) bits.push(`held ${heldWords(held)}`);
          if (b && b.rank !== mm.rank) bits.push(`best reached ${when(b.t, nowSec)}`);   // ★ 12-14 the place is on the line above
          return bits.length ? <Text style={s.dim}>{bits.join(' · ')}</Text> : null;
        })()}
      </View>
    );
  }
  const out = droppedOut(pts, nowSec);
  // ★★ 12-12 when the top 50 was fetched and when the next (hourly) fetch is due
  const tbl = ctx.rankFetched > 0 ? { at: hm(ctx.rankFetched), inMin: Math.max(0, Math.ceil((ctx.rankFetched + 3600 - nowSec) / 60)) } : null;
  return (
    <View>
      <View style={s.row}><Text style={big ? s.t : s.dim}>{name}</Text></View>
      {!!out && <Text style={[s.text, s.down]}>{`Left the top ${TOP_LISTED} at ${when(out.at, nowSec)} (was No. ${out.was})`}</Text>}
      <Text style={s.short}>{notListedLine(mm.m, mm.bar, mm.you, tbl)}</Text>
    </View>
  );
}
function Kv({ k, v, s }: { k: string; v: string; s: Styles }) {
  return <View style={{ flexDirection: 'row' }}><Text style={[s.dim, { width: 76 }]}>{k}</Text><Text style={[s.text, { flex: 1 }]}>{v}</Text></View>;
}

/** A place-over-time line (the web's rankSvg): No. best at the top, a curve coloured by direction, a dot where the place
 *  changed, a ring on the best; gaps where not listed. `big` = the headline graph with its labels. */
const RankGraph = React.memo(function RankGraph({ pts, big, nowSec, width, pt }: { pts: Pt[]; big: boolean; nowSec: number; width: number; pt: PopupTokens }) {
  const W = Math.max(120, Math.round(width)), H = big ? Math.round(W * 76 / 320) + 10 : 30;
  const g = useMemo(() => {
    const ps = pts.filter((p) => p.rank != null) as { t: number; rank: number }[];
    if (ps.length < 2) return null;
    const L = big ? 52 : 3, R = 4, T = big ? 10 : 4, B = big ? 18 : 4;
    const t0 = Math.min(ps[0].t, nowSec - DAY), t1 = Math.max(nowSec, ps[ps.length - 1].t);
    let lo = Infinity, hi = -Infinity;
    for (const p of ps) { lo = Math.min(lo, p.rank); hi = Math.max(hi, p.rank); }
    if (hi - lo < 2) { lo = Math.max(1, lo - 1); hi = lo + 2; }
    const x = (t: number) => L + ((t - t0) / Math.max(1, t1 - t0)) * (W - L - R);
    const y = (r: number) => T + ((r - lo) / (hi - lo)) * (H - T - B);
    const runs: { x: number; y: number; r: number }[][] = [];
    let run: { x: number; y: number; r: number }[] = [];
    for (const p of pts) {
      if (p.rank == null) { if (run.length) runs.push(run); run = []; continue; }
      run.push({ x: x(p.t), y: y(p.rank), r: p.rank });
    }
    if (run.length) runs.push(run);
    const f = (v: number) => v.toFixed(1);
    const segs: { d: string; c: 'up' | 'down' | 'same' }[] = [];
    const dots: { x: number; y: number }[] = [];
    for (const rn of runs) {
      if (rn.length === 1) { dots.push(rn[0]); continue; }
      for (let i = 1; i < rn.length; i++) {
        const p0 = rn[Math.max(0, i - 2)], a = rn[i - 1], b = rn[i], p3 = rn[Math.min(rn.length - 1, i + 1)], k = 0.2;
        segs.push({ d: `M${f(a.x)},${f(a.y)} C${f(a.x + (b.x - p0.x) * k)},${f(a.y + (b.y - p0.y) * k)} ${f(b.x - (p3.x - a.x) * k)},${f(b.y - (p3.y - a.y) * k)} ${f(b.x)},${f(b.y)}`,
                    c: b.r < a.r ? 'up' : b.r > a.r ? 'down' : 'same' });
      }
      for (let i = 0; i < rn.length; i++) {
        if ((i > 0 && rn[i - 1].r !== rn[i].r) || (i < rn.length - 1 && rn[i + 1].r !== rn[i].r)) dots.push(rn[i]);
      }
    }
    const best = ps.reduce((a, b) => (b.rank < a.rank ? b : a));
    return { L, R, T, B, lo, hi, t0, t1, segs, dots, best: { x: x(best.t), y: y(best.rank), rank: best.rank }, first: ps[0].rank, last: ps[ps.length - 1].rank };
  }, [pts, big, nowSec, W, H]);
  if (!g) return null;
  const col = { up: pt.ink.m.good, down: pt.ink.m.bad, same: '#c49a3a' };
  return (
    <View accessible accessibilityRole="image" style={big ? { backgroundColor: 'rgba(0,0,0,0.25)', borderRadius: 4, marginVertical: 4 } : { marginTop: 3, marginBottom: 1 }}
          accessibilityLabel={`Place over the last 24 hours: from No. ${g.first} to No. ${g.last}, best No. ${g.best.rank}`}>
      <Svg width={W} height={H}>
        {big && (<>
          <Line x1={g.L} y1={g.T} x2={g.L} y2={H - g.B} stroke="rgba(255,184,51,0.25)" />
          <Line x1={g.L} y1={H - g.B} x2={W - g.R} y2={H - g.B} stroke="rgba(255,184,51,0.25)" />
          <SvgText x={g.L - 4} y={g.T + 4} textAnchor="end" fontSize={11} fill={pt.ink.textDim}>{`No. ${g.lo}`}</SvgText>
          <SvgText x={g.L - 4} y={H - g.B + 3} textAnchor="end" fontSize={11} fill={pt.ink.textDim}>{`No. ${g.hi}`}</SvgText>
          <SvgText x={g.L} y={H - 3} fontSize={11} fill={pt.ink.textDim}>{when(g.t0, nowSec)}</SvgText>
          <SvgText x={W - g.R} y={H - 3} textAnchor="end" fontSize={11} fill={pt.ink.textDim}>{`now ${hm(g.t1)}`}</SvgText>
        </>)}
        {g.segs.map((sg, i) => <Path key={i} d={sg.d} fill="none" stroke={col[sg.c]} strokeWidth={big ? 2 : 1.5} strokeLinecap="round" />)}
        {g.dots.map((d, i) => <Circle key={`d${i}`} cx={d.x} cy={d.y} r={big ? 2.2 : 1.6} fill="#ffb833" />)}
        <Circle cx={g.best.x} cy={g.best.y} r={big ? 4 : 3} fill="none" stroke="#FFD700" strokeWidth={1.3} />
      </Svg>
    </View>
  );
});

type Styles = ReturnType<typeof makeStyles>;
function makeStyles(pt: PopupTokens) {
  return StyleSheet.create({
    head: { flexDirection: 'row', flexWrap: 'wrap', alignItems: 'baseline', columnGap: 10, rowGap: 4, marginTop: 2, marginBottom: 8 },
    call: { color: pt.gold.readout, fontSize: 15, letterSpacing: 1, fontVariant: ['tabular-nums'] },
    text: { color: pt.ink.text, fontSize: 13, fontVariant: ['tabular-nums'] },
    read: { color: pt.gold.readout, fontSize: 13, fontVariant: ['tabular-nums'] },
    dim: { color: pt.ink.textDim, fontSize: 12 },
    note: { color: pt.ink.textDim, fontSize: 12, lineHeight: 17, marginVertical: 6 },
    rate: { flexDirection: 'row', flexWrap: 'wrap', alignItems: 'baseline', columnGap: 12, marginBottom: 8 },
    gap: { borderWidth: 1, borderColor: '#e0c97a', backgroundColor: 'rgba(224,201,122,0.08)', color: '#e0c97a', borderRadius: 6,
           paddingHorizontal: 8, paddingVertical: 6, marginVertical: 6, fontSize: 13, lineHeight: 18 },
    h3: { color: pt.ink.textDim, fontSize: 12, letterSpacing: 2, marginTop: 14, marginBottom: 6 },
    grid: { flexDirection: 'row', flexWrap: 'wrap', gap: 8 },
    card: { borderWidth: 1, borderColor: pt.ink.keyBorder, borderRadius: 6, paddingHorizontal: 10, paddingVertical: 8, backgroundColor: 'rgba(255,184,51,0.03)' },
    cardOut: { borderColor: 'rgba(255,90,90,0.5)', backgroundColor: 'rgba(255,90,90,0.05)' },
    t: { color: pt.ink.textDim, fontSize: 12, letterSpacing: 1 },
    big: { color: pt.gold.readout, fontSize: 22, fontVariant: ['tabular-nums'] },
    row: { flexDirection: 'row', flexWrap: 'wrap', alignItems: 'baseline', columnGap: 8, rowGap: 2, marginVertical: 2 },
    up: { color: pt.ink.m.good }, down: { color: pt.ink.m.bad }, same: { color: pt.ink.textDim },
    mSep: { borderTopWidth: StyleSheet.hairlineWidth, borderTopColor: 'rgba(255,160,0,0.25)', paddingTop: 4, marginTop: 4 },
    short: { color: pt.ink.text, fontSize: 13, lineHeight: 18 },
  });
}
