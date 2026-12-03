/**
 * ★★ b101 EXPERIMENTAL "EXP AGC" in DAB — the owner's live switch for the RTL's tight IF filter + gain climb (Stuart 12-03),
 * and its row in the SIGNAL pane. Server: android/app/src/main/cpp/vibe_agc_experimental.h + vibe_agc_experimental_impl.inc.
 * WEB ONLY (Stuart: the app does not need it — it is for his Pi 500 testing).
 *
 *  - hwinfo `agcExp` {dabTightIf} — sent only for an RTL-SDR, so EXP AGC is never drawn on a radio it does nothing for
 *    (AGENTS.md). Absent = no button.
 *  - {"type":"agcexp","dabTightIf","mode":"dab","gain","dab":{…}} every 2 s while DAB runs on an RTL.
 *  - the button sends {"type":"agcexp","dabTightIf":0|1}; owner only (hwinfo ownerOnly "agcExp", adminGate).
 *  ★ The burst AGC (ADS-B / AIS / VDL2 / airband / FM) and its map buttons were retired 12-03.
 *
 * Pure: no DOM.
 */

export type AgcExpState = { dabTightIf: boolean };
export type AgcExpDab = {
  block: string; locked: boolean; mer: number; fibOk: number; auDue: number; auBad: number;
  lockFic: number; lockAudio: number; since: number; ifHz: number;
  /** ★ the climb: the gain it took the block at and where it is now (dB); -1 = not climbing */
  ber: number; expGain0: number; expGain: number;
};
export type AgcExpReadout = AgcExpState & { gain: number; dab: AgcExpDab | null };

const num = (v: unknown, d = 0) => (typeof v === 'number' && Number.isFinite(v) ? v : d);
const on = (v: unknown) => v === 1 || v === true;

/** hwinfo `agcExp` (or the readout message) → the switch; null = not an RTL / an older server: no button. */
export function agcExpFrom(v: unknown): AgcExpState | null {
  if (!v || typeof v !== 'object') return null;
  return { dabTightIf: on((v as Record<string, unknown>).dabTightIf) };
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
  return { ...st, gain: num(o.gain, -1), dab };
}

/** The message a press sends (toggles). */
export function agcExpToggleMsg(st: AgcExpState | null): Record<string, unknown> {
  return { type: 'agcexp', dabTightIf: st?.dabTightIf ? 0 : 1 };
}

export const AGC_EXP_LABEL = 'EXP AGC';

/** The button's tooltip: what it does, and that it is the owner's. */
export function agcExpTip(lit: boolean, locked: boolean, ownerTip: string): string {
  const what = 'Experimental: narrows the tuner’s IF filter from 2.048 to 1.6 MHz around the multiplex, to keep strong neighbouring blocks out of a weak one, then raises the gain a step at a time into the room that frees, keeping a step only if MER holds and the error rate does not rise. The SIGNAL pane shows what it did.';
  if (locked) return `${what} ${ownerTip}`;
  return what + (lit ? ' ON — press to go back to the standard filter and gain.' : ' OFF — press to try it.');
}

const secs = (s: number) => (s >= 0 ? `${s.toFixed(1)} s` : '—');
/** The SIGNAL pane's row while the experiment is on: "gain 8.7→20.7 dB · lock FIC 1.2 s · audio 2.9 s". */
export function agcExpSignalText(r: AgcExpReadout | null): string {
  const d = r?.dab;
  if (!d) return '';
  const gain = d.expGain >= 0 && d.expGain0 >= 0 ? `gain ${d.expGain0.toFixed(1)}→${d.expGain.toFixed(1)} dB`
    : r && r.gain >= 0 ? `gain ${r.gain.toFixed(1)} dB (climb not started)` : 'gain —';
  return `${gain} · lock FIC ${secs(d.lockFic)} · audio ${secs(d.lockAudio)}`;
}
