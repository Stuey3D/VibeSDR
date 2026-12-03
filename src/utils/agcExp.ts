/**
 * ★★ b101 EXPERIMENTAL "EXP AGC" — the owner's live switches for the burst-tolerant AGC (ADS-B, AIS, VDL2; optionally airband
 * and FM listening) and DAB's tight IF filter, and the readouts beside them (Stuart 12-03). Server:
 * android/app/src/main/cpp/vibe_agc_experimental.h + vibe_agc_experimental_impl.inc.
 *
 *  - hwinfo `agcExp` {burst, listen, dabTightIf, active} — sent only for an RTL-SDR, so no client draws EXP AGC on a radio it
 *    does nothing for (AGENTS.md). Absent = no button.
 *  - {"type":"agcexp", …the same, mode, rate10, clip, gain, dab?} every 2 s while ADS-B / AIS / VDL2 / DAB / airband / FM runs.
 *  - the button sends {"type":"agcexp","burst"|"dabTightIf": 0|1}; owner only (hwinfo ownerOnly "agcExp", adminGate).
 *
 * Shared by the web client (web/client/src/main.ts) and the app (SDRScreen / DabPanel). Pure: no DOM, no React.
 */

export type AgcExpState = { burst: boolean; listen: boolean; dabTightIf: boolean; active: string };
export type AgcExpDab = {
  block: string; locked: boolean; mer: number; fibOk: number; auDue: number; auBad: number;
  lockFic: number; lockAudio: number; since: number; ifHz: number;
  /** ★ the experimental DAB climb: the gain it took the block at and where it is now (dB); -1 = not climbing */
  ber: number; expGain0: number; expGain: number;
};
export type AgcExpReadout = AgcExpState & { mode: string; rate10: number; clip: number; gain: number; dab: AgcExpDab | null };
/** Where the button is: the AIS / VDL2 map, the DAB panel's header. */
export type AgcExpWhere = 'ais' | 'vdl2' | 'dab';   // ★ not ADS-B (12-03: its own message-count search decodes more)

const num = (v: unknown, d = 0) => (typeof v === 'number' && Number.isFinite(v) ? v : d);
const on = (v: unknown) => v === 1 || v === true;

/** hwinfo `agcExp` (or the readout message) → the switches; null = not an RTL / an older server: no button. */
export function agcExpFrom(v: unknown): AgcExpState | null {
  if (!v || typeof v !== 'object') return null;
  const o = v as Record<string, unknown>;
  return { burst: on(o.burst), listen: on(o.listen), dabTightIf: on(o.dabTightIf), active: typeof o.active === 'string' ? o.active : '' };
}

/** {"type":"agcexp",…} → the readout. */
export function agcExpReadoutFrom(msg: unknown): AgcExpReadout | null {
  const st = agcExpFrom(msg);
  if (!st) return null;
  const o = msg as Record<string, unknown>;
  let dab: AgcExpDab | null = null;
  if (o.dab && typeof o.dab === 'object') {
    const d = o.dab as Record<string, unknown>;
    dab = { block: typeof d.block === 'string' ? d.block : '', locked: on(d.locked), mer: num(d.mer), fibOk: num(d.fibOk),
      auDue: num(d.auDue), auBad: num(d.auBad), lockFic: num(d.lockFic, -1), lockAudio: num(d.lockAudio, -1),
      since: num(d.since), ifHz: num(d.ifHz), ber: num(d.ber, -1), expGain0: num(d.expGain0, -1), expGain: num(d.expGain, -1) };
  }
  return { ...st, mode: typeof o.mode === 'string' ? o.mode : '', rate10: num(o.rate10), clip: num(o.clip, -1), gain: num(o.gain, -1), dab };
}

/** The wire key each place's button flips. */
export function agcExpKey(where: AgcExpWhere): 'burst' | 'dabTightIf' {
  return where === 'dab' ? 'dabTightIf' : 'burst';
}
/** Is the experiment for this place on? */
export function agcExpLit(st: AgcExpState | null, where: AgcExpWhere): boolean {
  return !!st && (where === 'dab' ? st.dabTightIf : st.burst);
}
/** The message a press sends (toggles). */
export function agcExpToggleMsg(st: AgcExpState | null, where: AgcExpWhere): Record<string, unknown> {
  return { type: 'agcexp', [agcExpKey(where)]: agcExpLit(st, where) ? 0 : 1 };
}

export const AGC_EXP_LABEL = 'EXP AGC';

/** The button's tooltip: what it does, and that it is the owner's. */
export function agcExpTip(where: AgcExpWhere, lit: boolean, locked: boolean, ownerTip: string): string {
  const what = where === 'dab'
    ? 'Experimental: narrows the tuner’s IF filter from 2.048 to 1.6 MHz around the multiplex, to keep strong neighbouring blocks out of a weak one. VibeAGC itself is unchanged.'
    : 'Experimental burst-tolerant AGC for AIS and VDL2: holds the gain high and steps down only when a real share of what is heard clips, instead of backing off for the single loudest ship or ground station.';
  const state = lit ? ' ON — press to go back to the standard gain rule.' : ' OFF (the standard gain rule) — press to try it.';
  return locked ? `${what} ${ownerTip}` : what + state;
}

/** Messages a second, the rolling 10 s average, for the maps. Blank before the server has two readings. */
export function agcExpRateText(r: AgcExpReadout | null): string {
  if (!r || !(r.rate10 > 0)) return '';
  return `${r.rate10 >= 100 ? r.rate10.toFixed(0) : r.rate10.toFixed(1)} msg/s`;
}

const secs = (s: number) => (s >= 0 ? `${s.toFixed(1)} s` : '—');
/** The DAB header's readout: the signal and how long this multiplex took to lock. */
export function agcExpDabText(r: AgcExpReadout | null): string {
  const d = r?.dab;
  if (!d) return '';
  const parts: string[] = [];
  parts.push(d.block || '?');
  if (d.locked) parts.push(`MER ${d.mer.toFixed(1)} dB`, ...(d.ber >= 0 ? [`BER ${(d.ber * 100).toFixed(1)} %`] : []), `FIC ${(d.fibOk * 100).toFixed(0)} %`);
  else parts.push('no lock');
  if (d.auDue > 0) parts.push(`audio lost ${d.auBad}/${d.auDue}`);
  parts.push(`lock FIC ${secs(d.lockFic)} · audio ${secs(d.lockAudio)}`);
  if (d.expGain >= 0 && d.expGain0 >= 0) parts.push(`EXP gain ${d.expGain0.toFixed(1)}\u2192${d.expGain.toFixed(1)} dB`);
  return parts.join(' · ');
}

/** The deck chip's word for the listening AGC: "AGC (burst)" while the experiment holds the gain, else "AGC". */
export function agcChipWord(st: AgcExpState | null): string {
  return st && st.active === 'listen' ? 'AGC (burst)' : 'AGC';
}
