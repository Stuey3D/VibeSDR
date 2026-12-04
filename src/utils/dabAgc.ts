/**
 * ★★★ b101 THE RTL DAB AGC's row in the DAB SIGNAL pane (Stuart 12-03 — the AGC is the standard for an RTL whose tuner can
 * narrow its IF filter: android/app/src/main/cpp/vibe_dab_agc.h). The server sends {"type":"dabagc", gain, block, lockFic,
 * lockAudio, gain0, gainNow} every 2 s while DAB runs on such a radio, and nothing elsewhere — so the row shows only there.
 * Both clients: the web's DAB SIGNAL pane (main.ts) and the app's (DabPanel, via SDRScreen). Pure: no DOM.
 */

export type DabAgcReadout = { gain: number; block: string; lockFic: number; lockAudio: number; gain0: number; gainNow: number };

const num = (v: unknown, d = -1) => (typeof v === 'number' && Number.isFinite(v) ? v : d);

/** {"type":"dabagc",…} → the readout; null when it is not one. */
export function dabAgcFrom(msg: unknown): DabAgcReadout | null {
  if (!msg || typeof msg !== 'object') return null;
  const o = msg as Record<string, unknown>;
  return { gain: num(o.gain), block: typeof o.block === 'string' ? o.block : '', lockFic: num(o.lockFic), lockAudio: num(o.lockAudio),
           gain0: num(o.gain0), gainNow: num(o.gainNow) };
}

const secs = (s: number) => (s >= 0 ? `${s.toFixed(1)} s` : '—');
/** "gain 8.7→20.7 dB · lock FIC 1.2 s · audio 2.9 s" — the climb's from→to once it holds the gain, else where the gain is. */
export function dabAgcSignalText(r: DabAgcReadout | null): string {
  if (!r) return '';
  const gain = r.gainNow >= 0 && r.gain0 >= 0 ? `gain ${r.gain0.toFixed(1)}→${r.gainNow.toFixed(1)} dB`
    : r.gain >= 0 ? `gain ${r.gain.toFixed(1)} dB` : 'gain —';
  return `${gain} · lock FIC ${secs(r.lockFic)} · audio ${secs(r.lockAudio)}`;
}
