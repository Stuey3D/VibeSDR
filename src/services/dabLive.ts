// dabLive.ts — ★★★ A DAB REPORT GOES TO THE DAB PANEL, NOT THROUGH THE WHOLE SCREEN (Stuart 12-20, profiling the Moto G35).
//
// The server reports the multiplex about twice a second and every report changes: frame counters, null depth, offsets. As
// SDRScreen state each one re-rendered the screen — measured ~140 ms of JavaScript a report on the G35, ~27 % of a core for as
// long as DAB played. The screen itself reads a dozen fields that rarely change. So: every report is published here (the
// panel and the quality meter read it), and the screen's own copy is replaced only when dabScreenSame says one of ITS fields
// moved. The amSyncStore idea, but one per screen: two servers can be open at once.
// ★ A field SDRScreen starts reading must be added to SCREEN_KEYS, or the screen will show an old one. scripts/test_dab_live.ts
//   reads SDRScreen.tsx and fails when one is missing.
import type { DabState } from './dabTypes';
import { sameDabValue } from './dabShareServices';

export const SCREEN_KEYS: readonly (keyof DabState)[] = [
  'channel', 'centreHz', 'rfCentreHz', 'rfRateHz', 'label', 'sid', 'own', 'blocks', 'aacServerSide', 'dls',
  'stereo', 'codecDetail',
];

/** A service as the screen shows it. Its live text's age ticks every report, and the OTHER stations' live texts (thirty of them on
 *  11A, one or another new every few seconds) are drawn by the panel alone: only the tuned one's counts here. */
function sameService(a: DabState['services'][number], b: DabState['services'][number], tuned: boolean): boolean {
  return a === b || sameDabValue({ ...a, dlsAge: 0, dls: tuned ? a.dls : '' }, { ...b, dlsAge: 0, dls: tuned ? b.dls : '' });
}

/** The block marks as drawn: the grade and the whole dB. Their `t` is re-stamped while a block decodes; nothing shows it. */
function sameGrades(a: DabState['blockQ'], b: DabState['blockQ']): boolean {
  if (a === b) return true;
  const ka = Object.keys(a ?? {}), kb = Object.keys(b ?? {});
  return ka.length === kb.length && ka.every((k) => !!b![k] && a![k].g === b![k].g && Math.round(a![k].mer) === Math.round(b![k].mer));
}

/** True when nothing the SCREEN reads differs (the panel reads the rest from the store). */
export function dabScreenSame(a: DabState | null, b: DabState | null): boolean {
  if (a === b) return true;
  if (!a || !b) return false;
  for (const k of SCREEN_KEYS) if (!sameDabValue(a[k], b[k])) return false;
  if (!sameGrades(a.blockQ, b.blockQ)) return false;
  if (((a.sfTried ?? 0) > 0) !== ((b.sfTried ?? 0) > 0)) return false;   // "no decoder" (the watch) needs only whether any were tried
  if (a.services !== b.services) {
    if (a.services.length !== b.services.length) return false;
    for (let i = 0; i < a.services.length; i++) if (!sameService(a.services[i], b.services[i], a.services[i].sid === a.sid)) return false;
  }
  return true;
}

/** One station as its ROW shows it. */
export function sameServiceShown(a: DabState['services'][number], b: DabState['services'][number]): boolean {
  return a === b || sameDabValue({ ...a, dlsAge: 0 }, { ...b, dlsAge: 0 });
}
/** What a station's row takes from the rest of the report. The TUNED row (its text, its programme) follows every report. */
export function sameForService(a: DabState, b: DabState, sv: DabState['services'][number]): boolean {
  if (a === b) return true;
  if (a.sid === sv.sid || b.sid === sv.sid) return false;
  if (a.eid !== b.eid || a.ecc !== b.ecc) return false;   // the logo's key
  const ann = (d: DabState) => (d.announce ?? []).filter((x) => x.subChId === sv.subch && x.types.length);
  const n = (d: DabState) => (d.own?.on ? (d.playing ?? []).find((x) => x.sid === sv.sid)?.n ?? 0 : 0);
  return n(a) === n(b) && sameDabValue(ann(a), ann(b));
}

export class DabLive {
  private cur: DabState | null = null;
  private subs = new Set<() => void>();
  get = (): DabState | null => this.cur;
  subscribe = (f: () => void): (() => void) => { this.subs.add(f); return () => { this.subs.delete(f); }; };
  publish(next: DabState | null): void {
    if (next === this.cur) return;
    this.cur = next;
    this.subs.forEach((f) => f());
  }
}
