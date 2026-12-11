/**
 * tefDial.ts — ★★ THE TEF DIAL'S STATION LIST AND DX LOG WORDS, ONE COPY for the web page (lazy/tefDialLazy.ts, which
 * re-exports these) and the app (TunerScreen / FmdxDial) — moved here 12-10 so the two dials name the same stations with
 * the same tags. Pure: no DOM, no React (scripts/test_tef_dial.ts).
 *
 *   • the server's bookmarks (every radio's manual / imported ones, this TEF's learned ones) and this device's
 *   • EiBi's schedule, ON AIR NOW, on AM / HF (a bookmark wins on the same channel)
 *   • the DX Log's verdicts: "(L)" / "(DX n|age)" on the station it classed, and its own catches added
 */
/** ★ 12-08 src: where the name came from — the dial draws its icon (user / server / RDS / EiBi) */
export type TefSrc = 'user' | 'server' | 'rds' | 'eibi';
export interface TefDialStation { hz: number; name: string; prio: number; tag?: string; src?: TefSrc }
export interface TefDxEntry { freqKhz?: number; ps?: string; pi?: string; class?: string; timesHeard?: number; lastHeard?: number; unid?: boolean }
interface Bm { frequency: number; name?: string; manual?: boolean }
interface Sta { frequency: number; name?: string; source?: string; comment?: string }

const TEF_DIAL_DX_SEC = 24 * 3600;
export function tefDialList(srv: Bm[], mine: Bm[], sta: Sta[], eibiOnAir: (comment: string | undefined, nowMin: number) => boolean,
                            dx: TefDxEntry[], d: Date): TefDialStation[] {
  const inBand = (hz: number) => (hz >= 64e6 && hz <= 108e6) || (hz >= 144e3 && hz <= 27e6);
  const list: TefDialStation[] = [];
  // ★ 12-08 the receiver's own: the owner's saved (manual) = SERVER, learnt from RDS (manual false) = RDS; this browser's = USER
  for (const b of srv) if (b.name && inBand(b.frequency)) list.push({ hz: b.frequency, name: b.name, prio: 1, src: b.manual === false ? 'rds' : 'server' });
  for (const b of mine) if (b.name && inBand(b.frequency)) list.push({ hz: b.frequency, name: b.name, prio: 1, src: 'user' });
  const nowMin = d.getUTCHours() * 60 + d.getUTCMinutes();
  for (const r of sta) {
    if (r.source !== 'eibi' || !r.name || !(r.frequency >= 144e3 && r.frequency <= 27e6) || !eibiOnAir(r.comment, nowMin)) continue;
    if (list.some((x) => Math.abs(x.hz - r.frequency) <= 1000)) continue;
    list.push({ hz: r.frequency, name: r.name, prio: 3, src: 'eibi' });
  }
  /* ★★ 12-08 CO-CHANNEL (Stuart: "if multiple stations on one frequency, they sit as a 2-tier block"): a channel where the
   *  DX Log has TWO OR MORE stations with different PIs shows EACH as its own line with its own verdict (the dial stacks
   *  them under one marker) — the log's own evidence, so a bookmark spelled unlike the RDS name never makes a phantom
   *  second station. Such a channel's other names give way to the log's lines. */
  // ★ 12-08 (Stuart: "the log should keep all DX, the dial maybe shows the last 24 h") — a DX catch leaves the DIAL a day
  //   after it was last heard (the log keeps it; it returns the moment it is heard again, by the scanner or a listener).
  //   Locals always show. The tag carries the age, so a night-old catch reads as one: (DX 3|20h).
  const nowS = Date.now() / 1000;
  dx = dx.filter((e) => e.class !== 'dx' || !(Number(e.lastHeard) > 0) || nowS - Number(e.lastHeard) <= TEF_DIAL_DX_SEC);
  const chan = (hz: number) => Math.round(hz / 1e5);
  const byChan = new Map<number, TefDxEntry[]>();
  for (const e of dx) {
    const hz = (Number(e.freqKhz) || 0) * 1000;
    if (!(hz >= 64e6 && hz <= 108e6) || (e.class !== 'dx' && e.class !== 'local') || !e.pi) continue;
    const k = chan(hz), arr = byChan.get(k) ?? [];
    if (!arr.some((x) => x.pi === e.pi)) arr.push(e);
    byChan.set(k, arr);
  }
  const multi = new Set([...byChan].filter(([, a]) => a.length > 1).map(([k]) => k));
  for (let i = list.length - 1; i >= 0; i--) if (list[i].hz >= 64e6 && multi.has(chan(list[i].hz))) list.splice(i, 1);
  for (const k of multi) {
    for (const e of byChan.get(k)!) {
      const n = Number(e.timesHeard) || 1;
      const name = (e.ps || '').trim() || `PI: ${e.pi}`;
      list.push({ hz: k * 1e5, name, prio: 1, src: 'rds', tag: tefDxTag(e.class, n, e.lastHeard) });
    }
  }
  // ★★ the DX Log's verdicts: tag the station on that channel, or add it when nothing else names it
  for (const e of dx) {
    if ((Number(e.freqKhz) || 0) * 1000 >= 64e6 && multi.has(chan((Number(e.freqKhz) || 0) * 1000))) continue;   // (above)
    const hz = (Number(e.freqKhz) || 0) * 1000;
    if (!(hz > 0) || !inBand(hz) || (e.class !== 'dx' && e.class !== 'local')) continue;
    const n = Number(e.timesHeard) || 1;
    const tag = tefDxTag(e.class, n, e.lastHeard);
    const tol = hz >= 30e6 ? 20000 : 1000;
    const had = list.find((x) => Math.abs(x.hz - hz) <= tol && x.prio < 3);
    if (had) { if (!had.tag || e.class === 'dx') had.tag = tag; }
    else {
      // ★★ 12-10 the weak-signal path's catch has no name to show and is never given one: UNIDENTIFIED, in the DX colour
      //   ★★ 12-11 drawn as a DX POINTER on the scale, not a row of text, until it is tuned (tefDialLayout tefDialBare)
      const name = (e.ps || '').trim() || (e.unid ? 'UNIDENTIFIED' : e.pi ? `PI: ${e.pi}` : '');
      if (name) list.push({ hz, name, prio: 2, tag, src: 'rds' });
    }
  }
  return list;
}

/** The dial's corner: "DX Log learning locals · DX ready in 21 h" while the first day builds the baseline, then the counts. */
/** ★ 12-08 (Stuart: "(L)" / "(DX 4)" — the long "(Local)" / "(DX heard 4 times)" made the labels too wide); the dial's
 *  foot carries the key (tefDxStatusText). */
// ★ 12-08 (Stuart: "(DX7|1h) — DX, heard n times, last heard") — how long since it was last heard: now · 25m · 1h · 3d
//   (the dial's list is rebuilt each minute — main.ts tefDialStations — so the age keeps up)
export const tefAge = (t?: number) => {
  const s = t ? Date.now() / 1000 - t : NaN;
  if (!(s >= 0)) return '';
  return s < 120 ? 'now' : s < 3600 ? `${Math.floor(s / 60)}m` : s < 172800 ? `${Math.floor(s / 3600)}h` : `${Math.floor(s / 86400)}d`;
};
export const tefDxTag = (cls: string | undefined, n: number, last?: number) => {
  if (cls === 'local') return '(L)';
  const a = tefAge(last);
  return a ? `(DX ${n}|${a})` : `(DX ${n})`;
};
export function tefDxStatusText(dx: { entries: TefDxEntry[]; bootstrap: boolean; ends: number; now: number; at: number }, nowMs: number): string {
  if (dx.bootstrap) {
    const left = dx.ends - (dx.now + (nowMs - dx.at) / 1000);
    const h = Math.max(1, Math.ceil(left / 3600));
    // ★ 12-08 (Stuart: "no stations show (L) yet, so either both show or neither — don't show the key until the DX Log is
    //   ready") — while it learns, no tags and no key: only when it will be ready
    return `DX Log learning · ready ${left > 0 ? `in ${h} h` : 'soon'}`;
  }
  // ★ 12-08 the KEY to the labels' tags (Stuart: "a little legend … word it better and more compact"); n counts the
  //   scanner's catches AND a listener's (vibe_dxscan.h noteListenerFm — at most one per 10 minutes a station)
  return '(L) local \u00b7 (DX n|age) DX, heard n times, last heard';
}
