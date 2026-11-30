/**
 * spotDetail.ts — ★★★ b101 THE SPOTS' EXPAND AND EXPLAIN, ONE CODE FOR EVERY LIST (Stuart 2026-11-30: the amateur map's
 * MESSAGES "with the expand and explain buttons" — the decoder box's). Moved out of web/client/src/main.ts (the spots list's
 * renderSpotsRowsInto / spotMsgHtml / fmtSpotTimeSec / spotBearingDeg) so the decoder box, the AMATEUR map's MESSAGES tab
 * (web/client/src/digiMsgsStandalone.ts) and the app say the same words in the same order:
 *
 *   · EXPAND — the DETAIL line: via · mode · band · locator · distance · bearing° · hh:mm:ssz · SNR · DT · RF, any piece that is
 *     missing simply DROPS OUT (a report or a 73 carries no locator: no gap where it would have been). The decoder box passes
 *     only what its columns do not already show (via, mode, locator, bearing, time) — its line is as it was.
 *   · EXPLAIN — the MESSAGE line(s): the message in plain English (src/utils/amateurExplain.ts explainSpot), the message as
 *     decoded kept under it (dim) where it says more; RAW is the message exactly as decoded. A skimmer's spot with no message:
 *     what it heard the station doing (its `how`).
 * Pure; the explainer is handed in (the web page fetches it lazily — main.ts explainNow).
 */
import { spotViaText } from '../services/satTune';

/** hh:mm:ssz — the exact time (UTC), for an expanded row. `tMs`: ms since 1970. */
export function fmtSpotTimeSec(tMs: number): string {
  const d = new Date(tMs);
  if (Number.isNaN(d.getTime())) return '';
  const p = (n: number) => String(n).padStart(2, '0');
  return `${p(d.getUTCHours())}:${p(d.getUTCMinutes())}:${p(d.getUTCSeconds())}z`;
}

/** Great-circle initial bearing from `a` to `b`, degrees true (0–360). */
export function bearingDeg(a: { lat: number; lon: number }, b: { lat: number; lon: number }): number {
  const φ1 = a.lat * Math.PI / 180, φ2 = b.lat * Math.PI / 180;
  const Δλ = (b.lon - a.lon) * Math.PI / 180;
  const y = Math.sin(Δλ) * Math.cos(φ2);
  const x = Math.cos(φ1) * Math.sin(φ2) - Math.sin(φ1) * Math.cos(φ2) * Math.cos(Δλ);
  return (Math.atan2(y, x) * 180 / Math.PI + 360) % 360;
}

const sgn = (v: number) => (v > 0 ? `+${v}` : String(v));

/** EXPAND's detail line, as its parts (the caller joins them with " · " and escapes them). */
export function spotDetailParts(o: { via?: string | null; mode: string; band?: string | null; grid?: string | null; km?: number | null;
  bearing?: number | null; tMs: number; snr?: number | null; dt?: number | null; rfHz?: number | null; extra?: string[] }): string[] {
  return [
    spotViaText(o.via), o.mode, o.band ?? '', o.grid ?? '',
    o.km != null && Number.isFinite(o.km) ? `${Math.round(o.km).toLocaleString('en-GB')} km` : '',
    o.bearing != null && Number.isFinite(o.bearing) ? `${Math.round(o.bearing)}°` : '',
    fmtSpotTimeSec(o.tMs),
    o.snr != null && Number.isFinite(o.snr) ? `${sgn(Math.round(o.snr))} dB` : '',
    o.dt != null && Number.isFinite(o.dt) ? `DT ${o.dt >= 0 ? '+' : ''}${o.dt.toFixed(1)} s` : '',
    o.rfHz != null && Number.isFinite(o.rfHz) && o.rfHz > 0 ? `${(o.rfHz / 1e6).toFixed(6).replace(/0{1,3}$/, '')} MHz` : '',
    ...(o.extra ?? []),
  ].filter(Boolean);
}

/** The explainer's two calls (src/utils/amateurExplain.ts) — handed in, so a page can fetch it lazily. */
export interface SpotExplainer {
  explainSpot: (sp: { mode: string; msg?: string; how?: string; callsign?: string }, text?: string, countryOf?: (c: string) => string) => string;
  showRawUnder: (raw: string, explained: string) => boolean;
}
export interface SpotMsgLine { kind: 'msg' | 'expl' | 'raw'; text: string }
/** The message line(s) of an expanded row: EXPLAIN on (an explainer given) — the plain reading, the message as decoded under
 *  it where it says more; else the message as decoded. [] when there is nothing to say (no gap). */
export function spotMsgLines(sp: { mode: string; msg?: string | null; how?: string | null; callsign: string }, ex: SpotExplainer | null,
  countryOf?: (c: string) => string): SpotMsgLine[] {
  const m = typeof sp.msg === 'string' ? sp.msg.trim() : '';
  if (ex) {
    const x = ex.explainSpot({ mode: sp.mode, msg: m, how: sp.how ?? undefined, callsign: sp.callsign }, undefined, countryOf);
    if (x) return [{ kind: 'expl', text: x }, ...(ex.showRawUnder(m, x) ? [{ kind: 'raw' as const, text: m }] : [])];
  }
  return m ? [{ kind: 'msg', text: m }] : [];
}
