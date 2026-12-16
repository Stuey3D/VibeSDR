// scheduleCollapse.ts — ★★ ONE ROW A STATION A FREQUENCY in the search's station list (Stuart 12-16: "on the search we
// need to cut down the duplicates … show all the frequencies once and put a On Air, Off Air marker").
//
// EiBi lists every slot of a schedule as its own row — Voice of Korea on 12015 kHz is 14 rows, one an hour and language
// ("1300-1400 · E", "1400-1500 · F" …) — and the search listed every one of them, so a search for a broadcaster was a
// wall of the same name. A station on a frequency is one row now, with ON AIR when ANY of its slots covers the time
// (eibiOnAir — the rule the known-signal list's broadcast rows already use) and off air otherwise. Tuning is identical:
// the rows merged share the frequency, the name and the mode.
//
// ★ The key is the frequency AND the name: "Voice of Korea KCBS" on 12015 is a different programme and keeps its row.
// ★ Only the schedule (eibi) rows merge. A bookmark, a heard station or a band is never touched or reordered.
// ★ One module for both clients — web/client/src/search.ts and the app's services/stations.ts call it.

import { eibiOnAir } from './knownSignals';
import { eibiLangsOf } from './eibiLang';

export interface ScheduleView { hz: number; name?: string; comment?: string; eibi: boolean }
export interface CollapsedRow<T> {
  /** The first row of its group — the tune target. */
  row: T;
  /** Schedule rows: on air now (any slot)? null for a row that is not from the schedule. */
  onAir: boolean | null;
  /** Every "HHMM-HHMM" of the group, in schedule order, no repeats (for a tooltip). */
  times: string[];
  /** ★★ 12-16 every slot with its languages ("EN", "FR" — eibiLang), for the marker's language. */
  slots: { t?: string; langs: string[] }[];
}

const TIME_RE = /\d{4}-\d{4}/;

/** Merge the schedule rows that share a frequency and a name. Order is kept: a group sits where its first row was. */
export function collapseSchedule<T>(rows: readonly T[], view: (r: T) => ScheduleView, nowMin: number): CollapsedRow<T>[] {
  const out: CollapsedRow<T>[] = [];
  const at = new Map<string, number>();
  for (const r of rows) {
    const v = view(r);
    if (!v.eibi) { out.push({ row: r, onAir: null, times: [], slots: [] }); continue; }
    const key = `${Math.round(v.hz)}|${String(v.name || '').trim().toLowerCase()}`;
    const air = eibiOnAir(v.comment, nowMin);
    const t = TIME_RE.exec(v.comment || '')?.[0];
    const slot = { t, langs: eibiLangsOf(v.comment) };
    const i = at.get(key);
    if (i === undefined) {
      at.set(key, out.length);
      out.push({ row: r, onAir: air, times: t ? [t] : [], slots: [slot] });
      continue;
    }
    const g = out[i];
    g.onAir = g.onAir === true || air;
    if (t && !g.times.includes(t)) g.times.push(t);
    g.slots.push(slot);
  }
  return out;
}

/** ★★ The slot that starts next after `nowMin` (minutes past 00:00 UTC), as "HHMM" — the soonest start ahead, through
 *  midnight. undefined when no slot has a time. */
export function nextStart(times: readonly string[], nowMin: number): string | undefined {
  let best: string | undefined, bestIn = Infinity;
  for (const t of times) {
    const m = /^(\d{2})(\d{2})/.exec(t);
    if (!m) continue;
    const s = (+m[1] * 60 + +m[2]) % 1440;
    const ahead = (s - nowMin + 1440) % 1440 || 1440;
    if (ahead < bestIn) { bestIn = ahead; best = m[1] + m[2]; }
  }
  return best;
}

/** The languages of the given slots, no repeats, joined "EN/FR"; '' when none is known. */
function langsOf(slots: readonly { langs: string[] }[]): string {
  const out: string[] = [];
  for (const s of slots) for (const l of s.langs) if (!out.includes(l)) out.push(l);
  return out.join('/');
}

/** The marker a station row shows (Stuart 12-16: "On Air (EN)", "Off Air (On @1800 FR)"): "ON AIR (EN)" — the
 *  languages on now —, "off air (on @1800 FR)" — the next slot and its language —, or plain "ON AIR" / "off air" where
 *  EiBi gives no language or no time. The same words on the web and in the app. */
export function onAirMarker(onAir: boolean, slots: readonly { t?: string; langs: string[] }[], nowMin: number): string {
  if (onAir) {
    const now = slots.filter((s) => !s.t || eibiOnAir(s.t, nowMin));
    const l = langsOf(now);
    return l ? `ON AIR (${l})` : 'ON AIR';
  }
  const n = nextStart(slots.map((s) => s.t || '').filter(Boolean), nowMin);
  if (!n) return 'off air';
  const l = langsOf(slots.filter((s) => s.t?.startsWith(n)));
  return `off air (on @${n}${l ? ' ' + l : ''})`;
}

/** Minutes past 00:00 UTC now. */
export function utcMinNow(d: Date = new Date()): number {
  return d.getUTCHours() * 60 + d.getUTCMinutes();
}
