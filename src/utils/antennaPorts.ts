/**
 * ★★★ b101-setup-parity THE ANTENNA PORTS CARD for the phone's own server screen — the Setup page's antennaPorts state
 * (vibe_setup_page.h antPortsState / antPortsCommit / antAutoRowHz / antRowFromHz / antInUse / antAutoMsg, b101 Stuart 12-03),
 * as pure functions. ONE RULE, TWO READERS: scripts/test_bg_in_range_native.ts runs the page's copies and these on the same
 * inputs. The server's own rules are vibe_antenna_ports.h (it cleans, bounds and drops bad rows again).
 * Stored as RadioConfig::antennaPorts — on the phone vs_antcover, sent by every Start, applied by VibeServerBoot
 * (setAntennaPorts).
 */
export type AntRow = { from: string; to: string; unit: string; port: string };
export type AntPortsState = { saved: boolean; inUse: string[] | null; def: string; auto: boolean; ret: boolean; hfDual: boolean; lost: number; rows: AntRow[] };

const AP_UNIT: Record<string, number> = { khz: 1e3, mhz: 1e6, ghz: 1e9 };
const AP_UNAME: Record<string, string> = { khz: 'kHz', mhz: 'MHz', ghz: 'GHz' };

/** Hz → a row in the unit it reads best in (the page's antRowFromHz). */
export function antRowFromHz(lo: number, hi: number, unit: string, port: string): AntRow {
  const u = unit && AP_UNIT[unit.toLowerCase()] ? unit.toLowerCase()
          : hi >= 1e11 ? (lo >= 1e9 ? 'ghz' : lo >= 1e6 ? 'mhz' : 'khz') : hi >= 1e9 && lo % 1e9 === 0 ? 'ghz' : hi >= 1e6 ? 'mhz' : 'khz';
  const n = (v: number) => String(Math.round(v / AP_UNIT[u] * 1e6) / 1e6);
  return { from: n(lo), to: hi >= 1e11 ? '' : n(hi), unit: AP_UNAME[u], port };
}
/** A row's Hz, or null while unfinished / invalid (from < to; an empty To = "and upwards"). */
export function antAutoRowHz(row: AntRow): { lo: number; hi: number } | null {
  const k = AP_UNIT[String(row.unit || 'MHz').toLowerCase()];
  const a = String(row.from == null ? '' : row.from).trim(), b = String(row.to == null ? '' : row.to).trim();
  if (!k || !/^\d+(\.\d+)?$/.test(a)) return null;
  const lo = parseFloat(a) * k;
  if (!b) return { lo, hi: 1e12 };
  if (!/^\d+(\.\d+)?$/.test(b)) return null;
  const hi = parseFloat(b) * k;
  return hi > lo ? { lo, hi } : null;
}
/** The stored JSON → the editor's state. Never saved = today's behaviour: all in use, default the first, auto off. (The page
 *  also turns an old typed per-band list into rows; on the phone that list is the SDRplay card's own, edited there.) */
export function antPortsParse(json: string): AntPortsState {
  let j: any = null;
  try { j = json ? JSON.parse(json) : null; } catch { j = null; }
  if (j && typeof j === 'object' && !Array.isArray(j)) {
    return { saved: true, inUse: Array.isArray(j.inUse) && j.inUse.length ? j.inUse.filter((x: unknown) => typeof x === 'string') : null,
             def: typeof j.default === 'string' ? j.default : '', auto: j.auto === true, ret: j.returnDefault === true,
             hfDual: j.hfDual === true, lost: 0,
             rows: (Array.isArray(j.rows) ? j.rows : []).filter((x: any) => x && typeof x.port === 'string' && isFinite(x.lo) && isFinite(x.hi))
               .map((x: any) => antRowFromHz(Number(x.lo), Number(x.hi), x.unit || '', x.port)) };
  }
  return { saved: false, inUse: null, def: '', auto: false, ret: false, hfDual: false, rows: [], lost: 0 };
}
export function antInUse(st: AntPortsState, port: string): boolean {
  return !st.inUse || st.inUse.some((p) => p.toLowerCase() === String(port).toLowerCase());
}
/** The state → the JSON the page writes (antPortsCommit), key for key. */
export function antPortsCollect(st: AntPortsState): string {
  const rows = st.rows.map((x) => { const hz = antAutoRowHz(x); return hz && x.port ? { lo: hz.lo, hi: hz.hi, unit: x.unit, port: x.port } : null; })
    .filter(Boolean);
  return JSON.stringify({ inUse: st.inUse || [], default: st.def, auto: !!st.auto, returnDefault: !!st.ret,
                          rows, ...(st.hfDual ? { hfDual: true } : {}) });
}
/** Tick / untick a port in use — at least one stays; all ticked = null (every port); a default no longer in use is cleared. */
export function antToggleInUse(st: AntPortsState, ports: string[], port: string, on: boolean): AntPortsState {
  const cur = ports.filter((x) => antInUse(st, x));
  const next = on ? cur.concat([port]) : cur.filter((x) => x !== port);
  if (!next.length) return st;
  const out = { ...st, inUse: next.length === ports.length ? null : ports.filter((x) => next.indexOf(x) >= 0) };
  if (out.def && !antInUse(out, out.def)) out.def = '';
  return out;
}
/** What the rows will do, in words (the page's antAutoMsg). */
export function antAutoMsgText(st: AntPortsState): string {
  const say: string[] = [];
  const hz = st.rows.map(antAutoRowHz);
  const bad = hz.filter((x) => !x).length;
  if (bad) say.push(bad + (bad === 1 ? ' row is' : ' rows are') + ' not finished (From must be below To) and will not be saved.');
  const ov: string[] = [];
  hz.forEach((a, i) => { if (!a) return; for (let k = 0; k < i; k++) { const b = hz[k]; if (b && a.lo < b.hi && b.lo < a.hi) { ov.push((k + 1) + ' and ' + (i + 1)); break; } } });
  if (ov.length) say.push('Rows ' + ov.join(', ') + ' overlap: where they do, the first row wins.');
  if (!st.saved && st.lost) say.push(st.lost + ' of your typed rules could not become a row; enter ' + (st.lost === 1 ? 'it' : 'them') + ' again here.');
  return say.join(' ');
}
