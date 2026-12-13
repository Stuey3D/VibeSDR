/**
 * sondes.ts — ★ V12 RADIOSONDES (docs/v12/RS41.md): the words and shapes both clients use for a VibeServer's SONDES
 * whole-radio mode ({"type":"sondes"}: weather balloons on 400–406 MHz — Vaisala RS41, Graw DFM, Meteomodem M10 / M20,
 * the type found per sonde by the server, docs/v12/SONDES-TYPES.md). One copy (the app's SondesPanel and the web's
 * sondes.ts), so every screen says the same thing.
 * ★ tracks.ts's range and bearing; the map's icon and card are HTML strings (the web's TrackView and the app's MapOverlay
 *   WebView draw the same ones), every field escaped.
 * ★ NEVER A GUESSED PTU: the server sends `temp` only once the sonde's whole calibration is in (`cal` of `calOf`: 51
 *   subframes for an RS41, 6 channels for a DFM; calOf 0 = this type's temperature is not decoded); until then the line
 *   says how much has arrived. ★ b101 the same for an RS41's humidity (`rh`, with its dew point `dew`) and, on an
 *   RS41-SGP, its pressure (`pres`) — vibe_rs41.h, UNVERIFIED ON AIR; absent until the calibration is whole.
 * ★ b101 TRACKS ON EVERY SONDE (Stuart 12-01: "can we put trails on all of them, as unlike aircraft the map shouldn't get
 *   too busy with them"): sondeAllTrails — each segment in its own ALTITUDE's colour, the aircraft scale (adsbList.ts
 *   ALT_HUES) carried on above its top for the stratosphere (sondeAltColour).
 */

import { rangeBearing, type LatLon } from './trackBasics';   // ★★ 12-13 not tracks.ts' code (the map's): trackBasics.ts
import type { TrackItem, TrackRow } from './tracks';
import { ALT_HUES } from './adsbList';
import type { KnownSignal } from '../utils/knownSignals';
import type { MapWfModel } from '../utils/mapWfModel';

/** One sonde from the report (vibe_rs41_service.h Tracker::json). */
export interface Sonde {
  serial: string; kind: string; model?: string; hz: number; txHz?: number;
  age: number; n: number; frame: number; cal: number; calOf: number;
  lat?: number; lon?: number; alt?: number; climb?: number; speed?: number; heading?: number; sats?: number;
  posAge?: number; maxAlt?: number; temp?: number; batt?: number; enc?: boolean; gpsTime?: number;
  /** ★ b101 relative humidity % (over water), its dew point °C, and an RS41-SGP's pressure hPa — RS41 only, only with the
   *  whole calibration (the server sends none before); unverified on air */
  rh?: number; dew?: number; pres?: number;
  /** ★ b101 the server HOLDS an RS41's PTU while it is on the ground (no GPS fix ever, start phase): its readings there
   *  were not trustworthy on air (−70 °C on a +5 °C night, Stuart's Sony 12-02) */
  held?: boolean;
  /** ★ b101 status: flight mode (else start phase), the inside temperature °C, the burst-kill timer and countdown (s) */
  flight?: boolean; intT?: number; killTimer?: number; killIn?: number;
  /** ★ beta96 the last frame's SNR: S/N in the scan's box (dB) — only from a server that says so (report snrv ≥ 2; an
   *  older one sent the demodulator's eye figure, which saturates near 5 dB) */
  snr?: number;
  track: [number, number, number][];
}
/** A band the server steps through (hwinfo / vibeserver.json sondesBands). */
export interface SondeBand { id: string; name: string; hz: number; lo: number; hi: number }
/** {"type":"sondes", band, bandName, hz, lo, hi, dropped, chans, frames, sondes, gain?, gainAuto?} */
export interface SondeReport {
  band: string; bandName: string; hz: number; lo: number; hi: number; dropped: number; frames: number;
  chans: Array<{ hz: number; db: number; n: number }>;
  sondes: Sonde[]; gain?: number; gainAuto?: number;
}

const str = (v: unknown, max = 40): string | undefined =>
  typeof v === 'string' && v.length ? v.replace(/[\u0000-\u001f\u007f]/g, '').slice(0, max) : undefined;
const num = (v: unknown): number | undefined => (typeof v === 'number' && isFinite(v) ? v : undefined);
const lat = (v: unknown) => { const x = num(v); return x != null && Math.abs(x) <= 90 ? x : undefined; };
const lon = (v: unknown) => { const x = num(v); return x != null && Math.abs(x) <= 180 ? x : undefined; };

const inR = (v: unknown, lo: number, hi: number) => { const x = num(v); return x != null && x >= lo && x <= hi ? x : undefined; };
function ptuOf(s: Record<string, unknown>): Pick<Sonde, 'rh' | 'dew' | 'pres'> {
  const o: Pick<Sonde, 'rh' | 'dew' | 'pres'> = {};
  const rh = inR(s.rh, 0, 100), dew = inR(s.dew, -120, 60), pres = inR(s.pres, 1, 1100);
  if (rh != null) o.rh = rh;
  if (dew != null && rh != null) o.dew = dew;
  if (pres != null) o.pres = pres;
  return o;
}
/** Parse a report defensively (bounded; control characters out; bad numbers dropped). Null = not one. */
export function parseSondeReport(m: unknown): SondeReport | null {
  const o = m as Record<string, unknown> | null;
  if (!o || o.type !== 'sondes' || !Array.isArray(o.sondes)) return null;
  const sondes: Sonde[] = [];
  const snrOk = (num(o.snrv) ?? 0) >= 2;
  for (const s0 of (o.sondes as unknown[]).slice(0, 64)) {
    const s = s0 as Record<string, unknown>;
    if (!s || typeof s !== 'object') continue;
    const serial = str(s.serial, 12);
    if (!serial) continue;
    const track: [number, number, number][] = [];
    if (Array.isArray(s.track))
      for (const p of (s.track as unknown[]).slice(0, 400)) {
        if (!Array.isArray(p)) continue;
        const a = lat(p[0]), b = lon(p[1]), h = num(p[2]);
        if (a != null && b != null) track.push([a, b, h ?? 0]);
      }
    const la = lat(s.lat), lo = lon(s.lon);
    // ★ calOf: what this type's calibration needs (an older server sends none: an RS41's 51)
    const calOf = Math.max(0, Math.min(64, num(s.calOf) ?? 51)), cal = Math.max(0, Math.min(calOf || 64, num(s.cal) ?? 0));
    sondes.push({
      serial, kind: str(s.kind, 10) ?? 'RS41', model: str(s.model, 16), hz: num(s.hz) ?? 0, txHz: num(s.txHz),
      age: num(s.age) ?? 0, n: num(s.n) ?? 0, frame: num(s.frame) ?? -1, cal, calOf,
      lat: la != null && lo != null ? la : undefined, lon: la != null && lo != null ? lo : undefined,
      alt: num(s.alt), climb: num(s.climb), speed: num(s.speed), heading: num(s.heading), sats: num(s.sats),
      posAge: num(s.posAge), maxAlt: num(s.maxAlt),
      temp: calOf > 0 && cal >= calOf ? num(s.temp) : undefined,   // ★ a temperature with an incomplete calibration is not shown
      batt: num(s.batt), enc: s.enc === true, gpsTime: num(s.gpsTime), track,
      // ★ b101 humidity / dew point / pressure: only beside a whole calibration, and only where the air can hold them
      ...(calOf > 0 && cal >= calOf ? ptuOf(s) : {}),
      ...(s.ptuHeld === true ? { held: true } : {}),
      ...(typeof s.flight === 'boolean' ? { flight: s.flight } : {}),
      ...(inR(s.intT, -99, 99) != null ? { intT: inR(s.intT, -99, 99) } : {}),
      ...(inR(s.killTimer, 1, 65535) != null ? { killTimer: inR(s.killTimer, 1, 65535) } : {}),
      ...(inR(s.killIn, 0, 65535) != null ? { killIn: inR(s.killIn, 0, 65535) } : {}),
      ...(snrOk && num(s.snr) != null ? { snr: num(s.snr) } : {}),
    });
  }
  const chans: SondeReport['chans'] = [];
  if (Array.isArray(o.chans))
    for (const c0 of (o.chans as unknown[]).slice(0, 16)) {
      const c = c0 as Record<string, unknown>;
      const hz = num(c?.hz);
      if (hz != null) chans.push({ hz, db: num(c.db) ?? 0, n: num(c.n) ?? 0 });
    }
  return { band: str(o.band, 10) ?? '', bandName: str(o.bandName, 24) ?? '', hz: num(o.hz) ?? 0, lo: num(o.lo) ?? 0, hi: num(o.hi) ?? 0,
           dropped: num(o.dropped) ?? 0, frames: num(o.frames) ?? 0, chans, sondes, gain: num(o.gain), gainAuto: num(o.gainAuto) };
}
export function parseSondeBands(v: unknown): SondeBand[] {
  if (!Array.isArray(v)) return [];
  const out: SondeBand[] = [];
  for (const b0 of v.slice(0, 8)) {
    const b = b0 as Record<string, unknown>;
    const id = str(b?.id, 10), name = str(b?.name, 24);
    if (id && name) out.push({ id, name, hz: num(b.hz) ?? 0, lo: num(b.lo) ?? 0, hi: num(b.hi) ?? 0 });
  }
  return out;
}

/** ★★ V12 The map's band keys — the web's sondeRanges (web/client/src/sondes.ts), the same words. */
export function sondeRanges(bands: SondeBand[]): Array<{ id: string; label: string; words: string }> {
  return bands.map((b) => ({ id: b.id, label: b.name.replace(' MHz', ''), words: `Search ${b.name}` }));
}

/** "403.300 MHz" — the frequency the sonde was heard on (to the kHz). */
export function sondeMHz(hz: number): string { return `${(Math.round(hz / 1e3) / 1e3).toFixed(3)} MHz`; }
/** "12 s ago" / "4 min ago" / "2 h ago". */
export function sondeAge(s: number): string {
  const v = Math.max(0, Math.round(s));
  return v < 60 ? `${v} s ago` : v < 3600 ? `${Math.round(v / 60)} min ago` : `${Math.floor(v / 3600)} h ago`;
}
/** "+5.2 m/s" climbing, "−14.0 m/s" falling. */
export function sondeClimb(v?: number): string {
  if (v == null) return '';
  return `${v >= 0 ? '+' : '−'}${Math.abs(v).toFixed(1)} m/s`;
}
/** ★ beta96 the SNR scale for a sonde's type (src/utils/snrColour.ts: each type's own threshold, read off test-rs41 /
 *  test-sondes-types). */
export function sondeSnrMode(s: Sonde): 'rs41' | 'dfm' | 'm10' | 'm20' | null {
  const k = (s.kind || 'RS41').toUpperCase();
  return k === 'RS41' ? 'rs41' : k === 'DFM' ? 'dfm' : k === 'M10' ? 'm10' : k === 'M20' ? 'm20' : null;
}
/** The sonde's type as the list shows it: the finer model where the server knows it ("DFM-09", "M10+"), else the kind. */
export function sondeType(s: Sonde): string { return s.model || s.kind || 'RS41'; }
/** The list's first line (★ b101 Stuart 12-02 — two short lines, never truncated): serial · altitude · climb. The type is
 *  on the card. */
export function sondeLine(s: Sonde): string {
  const parts = [s.serial];
  if (s.alt != null) parts.push(`${Math.round(s.alt).toLocaleString('en-GB')} m`);
  if (s.climb != null) parts.push(sondeClimb(s.climb));
  return parts.join(' · ');
}
/** The temperature, or how far the calibration has got — never a guess. */
export function sondeTemp(s: Sonde): string {
  if (s.temp != null) return `${s.temp < 0 ? '\u2212' : ''}${Math.abs(s.temp).toFixed(1)} \u00b0C`;
  if (s.held) return 'weather readings held until launch (no GPS fix yet)';
  if (!s.calOf) return 'temperature not decoded for this type';
  // ★ b101 each server gathers a sonde's calibration from the frames IT hears — a server that joined late is part-way
  //   while another has it whole: the words say it is in progress, never a fault
  return s.cal >= s.calOf ? 'temperature not decoded' : `calibrating (${s.cal} of ${s.calOf} received)`;
}
/** ★ b101 "−64.0 °C" with a real minus. */
function degC(v: number): string { return `${v < 0 ? '−' : ''}${Math.abs(v).toFixed(1)} °C`; }
/** ★ b101 The weather the sonde measures, for its card: "−64.0 °C · 12 %RH · dew point −79.3 °C · 85.3 hPa" — or the
 *  calibration's progress, never a guess. Humidity and pressure are UNVERIFIED ON AIR (vibe_rs41.h). */
export function sondeWeather(s: Sonde): string {
  if (s.temp == null) return sondeTemp(s);
  const parts = [degC(s.temp)];
  if (s.rh != null) parts.push(`${Math.round(s.rh)} %RH`);
  if (s.dew != null) parts.push(`dew point ${degC(s.dew)}`);
  if (s.pres != null) parts.push(`${s.pres < 100 ? s.pres.toFixed(1) : Math.round(s.pres)} hPa`);
  return parts.join(' · ');
}
/** ★ b101 The list's second line (Stuart 12-02: "trim it rather than add to it"): frequency · temperature (once calibrated) ·
 *  ONE short state — "encrypted", "on the ground", "no GPS fix", "burst 17.7 km", "descending", "calibrating 22/51".
 *  The long words (the calibration's progress, the highest heard, why it is held) are on the card. */
export function sondeState(s: Sonde): string {
  if (s.enc) return 'encrypted';
  if (s.held) return 'on the ground';
  if (s.lat == null) return 'no GPS fix';
  if (sondeDescending(s)) { const b = sondeBurst(s); return b ? `burst ${(b.alt / 1000).toFixed(1)} km` : 'descending'; }
  if (s.temp == null && s.calOf > 0 && s.cal < s.calOf) return `calibrating ${s.cal}/${s.calOf}`;
  return '';
}
export function sondeDetail(s: Sonde): string {
  const parts = [sondeMHz(s.hz)];
  if (s.temp != null && !s.enc) parts.push(degC(s.temp));
  const st = sondeState(s);
  if (st) parts.push(st);
  return parts.join(' · ');
}
/** The status line: the band, how many, the gain. */
export function sondeStatus(r: SondeReport | null): string {
  if (!r) return 'taking the receiver to the radiosonde band…';
  const n = r.sondes.length;
  return `${r.bandName} · ${n} sonde${n === 1 ? '' : 's'} · listening on ${r.chans.length} signal${r.chans.length === 1 ? '' : 's'}`
    + (r.gain != null ? ` · gain ${r.gain.toFixed(1)} dB${r.gainAuto ? ' auto' : ''}` : '') + (r.dropped ? ' · fell behind' : '');
}
/** What the empty list says. */
export function sondeEmpty(r: SondeReport | null): string {
  if (!r) return 'Taking the receiver to the radiosonde band…';
  const span = r.lo && r.hi ? `${(r.lo / 1e6).toFixed(1)}–${(r.hi / 1e6).toFixed(1)} MHz` : r.bandName;
  return `Searching ${span} for radiosondes (RS41, DFM, M10 and M20 — the type is found for each). Weather services launch them twice a day (around 11:15 and 23:15 UTC in `
    + 'much of Europe) and each is heard for one to three hours; an aerial for 400 MHz with a clear view of the sky hears them '
    + 'furthest. Step the band if your nearest launch site uses another frequency.';
}

function esc(v: unknown): string {
  return String(v ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c] as string));
}
/** ★ Falling = the climb rate below −2 m/s: after the balloon burst, on its way down. */
export function sondeFalling(s?: Sonde): boolean { return !!s && s.climb != null && s.climb < -2; }
/** A balloon: falling ones orange, pointing down (the climb rate's sign is the one thing a glance must get). */
export function sondeIcon(s?: Sonde): { html: string; w: number; h: number } {
  const down = sondeFalling(s);
  const fill = down ? '#ff8a4d' : '#7fd4ff';
  return { html: `<svg width="20" height="22" viewBox="0 0 20 22" aria-hidden="true"><ellipse cx="10" cy="8" rx="6.5" ry="7.2" fill="${fill}" stroke="#000" stroke-width="0.9"/>`
    + `<path d="M10 15.2v4.3" stroke="#000" stroke-width="1"/><rect x="7.6" y="19" width="4.8" height="2.6" fill="#fff" stroke="#000" stroke-width="0.7"/>`
    + (down ? '<path d="M10 4.5v6M7.4 8.3 10 11l2.6-2.7" stroke="#000" stroke-width="1.2" fill="none"/>' : '') + '</svg>', w: 20, h: 22 };
}
/** ★★ b101 THE CARD HOLDS EVERYTHING (Stuart 12-02: the row stays two lines, "put the full field list on the CARD"),
 *  grouped — POSITION & MOTION · WEATHER · SONDE · RECEPTION — each line only where the report has it (never a blank).
 *  `rx` = the receiver's place, for the distance and bearing. Pure, so both clients' cards say the same. */
export function sondeCardRows(s: Sonde, rx: LatLon | null = null): Array<{ group: string; rows: Array<[string, string]> }> {
  const g: Array<{ group: string; rows: Array<[string, string]> }> = [];
  const m = (v: number) => `${Math.round(v).toLocaleString('en-GB')} m`;
  const utc = (t: number) => `${new Date(t * 1000).toISOString().slice(11, 19)} UTC`;
  const pos: Array<[string, string]> = [];
  if (s.lat != null && s.lon != null) pos.push(['Position', `${s.lat.toFixed(5)}, ${s.lon.toFixed(5)}`]);
  else pos.push(['Position', s.enc ? 'encrypted (military RS41-SGM)' : 'no GPS fix yet']);
  if (s.alt != null) pos.push(['Altitude', m(s.alt)]);
  if (s.climb != null) pos.push([s.climb < 0 ? 'Descent' : 'Climb', sondeClimb(s.climb)]);
  if (s.speed != null) pos.push(['Drift', `${s.speed.toFixed(1)} m/s towards ${Math.round(s.heading ?? 0)}° ${COMPASS[Math.round((s.heading ?? 0) / 45) % 8]}`]);
  if (sondeDescending(s)) { const b = sondeBurst(s); pos.push(b ? ['Burst', `near ${m(b.alt)}`] : ['Highest heard', m(s.maxAlt!)]); }
  else if (s.maxAlt != null && s.alt != null && s.maxAlt - s.alt > 50) pos.push(['Highest heard', m(s.maxAlt)]);
  if (rx && s.lat != null && s.lon != null) {
    const rb = rangeBearing(rx, s.lat, s.lon);
    pos.push(['From here', `${rb.km < 10 ? rb.km.toFixed(1) : Math.round(rb.km)} km ${COMPASS[Math.round(rb.brg / 45) % 8]} (${Math.round(rb.brg)}°)`]);
  }
  g.push({ group: 'POSITION & MOTION', rows: pos });
  if (!s.enc) {
    const wx: Array<[string, string]> = [];
    if (s.temp != null) {
      wx.push(['Temperature', degC(s.temp)]);
      if (s.rh != null) wx.push(['Humidity', `${Math.round(s.rh)} %RH`]);
      if (s.dew != null) wx.push(['Dew point', degC(s.dew)]);
      if (s.pres != null) wx.push(['Pressure', `${s.pres < 100 ? s.pres.toFixed(1) : Math.round(s.pres)} hPa`]);
      if (s.rh != null || s.pres != null) wx.push(['', 'humidity and pressure: unverified on air']);
    } else wx.push(['Weather', sondeTemp(s)]);
    g.push({ group: 'WEATHER', rows: wx });
  }
  const st: Array<[string, string]> = [];
  st.push(['Type', `${sondeType(s)}${s.flight === true ? ' · in flight' : s.flight === false ? ' · start phase (ground)' : ''}`]);
  if (s.batt != null) st.push(['Battery', `${s.batt.toFixed(1)} V`]);
  if (s.intT != null) st.push(['Inside', `${s.intT} °C`]);
  if (s.killIn != null) st.push(['Burst-kill', `in ${sondeDur(s.killIn)}`]);
  else if (s.killTimer != null) st.push(['Burst-kill timer', sondeDur(s.killTimer)]);
  if (s.sats != null) st.push(['GPS', `${s.sats} satellites${s.gpsTime ? ` · ${utc(s.gpsTime)}` : ''}`]);
  else if (s.gpsTime) st.push(['GPS time', utc(s.gpsTime)]);
  if (s.enc && s.calOf && s.cal < s.calOf) st.push(['Calibration', `${s.cal} of ${s.calOf} received`]);
  g.push({ group: 'SONDE', rows: st });
  const rc: Array<[string, string]> = [['Heard on', sondeMHz(s.hz)]];
  if (s.txHz && Math.abs(s.txHz - s.hz) > 500) rc.push(['Its own frequency', sondeMHz(s.txHz)]);
  if (s.snr != null) rc.push(['Signal', `${s.snr.toFixed(1)} dB SNR`]);
  rc.push(['Frames', `${s.n.toLocaleString('en-GB')} heard`]);
  rc.push(['Last heard', sondeAge(s.age)]);
  g.push({ group: 'RECEPTION', rows: rc });
  return g;
}
/** "8 h 30 min", "12 min", "40 s". */
export function sondeDur(sec: number): string {
  const v = Math.max(0, Math.round(sec));
  return v >= 3600 ? `${Math.floor(v / 3600)} h ${Math.round((v % 3600) / 60)} min` : v >= 60 ? `${Math.round(v / 60)} min` : `${v} s`;
}
/** The map's card (HTML, escaped): the title, then the groups (sondeCardRows). It scrolls in its own frame (tracklayer.js
 *  .vtl-sc), so a phone gets all of it. */
export function sondeCard(s: Sonde, rx: LatLon | null = null): string {
  const body = sondeCardRows(s, rx).map((g) => `<div style="margin-top:6px;font-size:10px;letter-spacing:.06em;opacity:.7">${esc(g.group)}</div>`
    + g.rows.map(([k, v]) => (k ? `<div><span style="opacity:.75">${esc(k)}</span> ${esc(v)}</div>` : `<div style="font-size:10px;opacity:.6">${esc(v)}</div>`)).join('')).join('');
  return `<b>${esc(`${sondeType(s)} ${s.serial}`)}</b>${body}`;
}
/** A sonde's track, [lat, lon] oldest first (the map's trail — from the report, never a request). */
export function sondeTrail(r: SondeReport | null, key: string): [number, number][] {
  const s = r?.sondes.find((x) => x.serial === key);
  return s ? s.track.map((p) => [p[0], p[1]] as [number, number]) : [];
}
/* ★★ b101 THE ALTITUDE COLOUR FOR A SONDE (Stuart 12-01): the aircraft scale UNCHANGED up to its top (40 000 ft ≈ 12.2 km,
 *  adsbList.ts ALT_HUES — orange-red at the ground through to violet), then carried on for the stratosphere where only
 *  balloons go: violet → magenta by 20 km, then paling towards white by 35 km (a burst height). The hue never wraps
 *  back to red, so the ground and the top of a flight are never confused. Dark theme's lightness (62 %), as the aircraft
 *  list's own copy; the trails are drawn on a dark casing so the pale top still reads on a light map. */
export const SONDE_ALT_TOP_M = 35000;
const FT = 0.3048;
export function sondeAltColour(m: number): string {
  const ft = Math.round((Number.isFinite(m) ? Math.max(0, m) : 0) / FT * 100) / 100;   // (to 0.01 ft: a metres round trip lands on the aircraft scale exactly)
  const top = ALT_HUES[ALT_HUES.length - 1];
  if (ft <= top[0] + 1e-6) {   // (metres → feet round trips land a hair over)
    let h = top[1];
    for (let i = 1; i < ALT_HUES.length; i++) {
      const [a0, h0] = ALT_HUES[i - 1], [a1, h1] = ALT_HUES[i];
      if (ft <= a1) { h = h0 + (h1 - h0) * (ft - a0) / (a1 - a0); break; }
    }
    return `hsl(${h.toFixed(0)},90%,62%)`;
  }
  const topM = top[0] * FT, mid = 20000, am = ft * FT;
  if (am <= mid) { const k = (am - topM) / (mid - topM); return `hsl(${(top[1] + 35 * k).toFixed(0)},90%,${(62 + 6 * k).toFixed(0)}%)`; }
  const k = Math.min(1, (am - mid) / (SONDE_ALT_TOP_M - mid));
  return `hsl(320,${(90 - 40 * k).toFixed(0)}%,${(68 + 22 * k).toFixed(0)}%)`;
}
/** ★ b101 The KEY's lines for the sonde tracks: the scale from the ground to 35 km, the aircraft part marked. */
export function sondeAltLegend(): string {
  const stops = [0, 1219, 3048, 6096, 9144, 12192, 16000, 20000, 27500, 35000];
  const grad = stops.map((m) => `${sondeAltColour(m)} ${(m / SONDE_ALT_TOP_M * 100).toFixed(1)}%`).join(',');
  return '<div><b>Sonde tracks</b> — coloured by altitude: the aircraft colours to 12 km, then on to 35 km</div>'
    + `<div><i style="display:inline-block;width:160px;height:7px;border-radius:3px;vertical-align:middle;background:linear-gradient(90deg,${grad})"></i></div>`
    + '<div style="display:flex;width:160px;justify-content:space-between;font-size:10px;opacity:.85"><span>0</span><span>12 km</span><span>20</span><span>35 km</span></div>'
    + `<div>${sondeBurstIcon(30000).html.replace('width="16" height="16"', 'width="11" height="11"')} Where a falling sonde burst (its highest point)</div>`;
}
/** ★ b101 One sonde's track for the all-tracks layer: its points and each SEGMENT's colour (the altitude it starts at). */
/** ★ b101 a segment takes the colour of its altitude to the nearest 250 m: the hue still moves smoothly to the eye, and
 *  neighbouring segments of one band join into one line (tracklayer.js draws a line per colour run, not per point). */
export const SONDE_TRAIL_STEP_M = 250;
export interface SondeTrailLine { key: string; pts: [number, number][]; cols: string[] }
/** ★ b101 Every sonde's track at once (the map's `allTrails`), the live position appended where it has moved on. */
export function sondeAllTrails(r: SondeReport | null, prefix = ''): SondeTrailLine[] {
  if (!r) return [];
  const out: SondeTrailLine[] = [];
  for (const s of r.sondes) {
    const tr = s.track.slice();
    if (s.lat != null && s.lon != null) { const l = tr[tr.length - 1]; if (!l || l[0] !== s.lat || l[1] !== s.lon) tr.push([s.lat, s.lon, s.alt ?? l?.[2] ?? 0]); }
    if (tr.length < 2) continue;
    out.push({ key: prefix + s.serial, pts: tr.map((p) => [p[0], p[1]] as [number, number]), cols: tr.slice(0, -1).map((p) => sondeAltColour(Math.round(p[2] / SONDE_TRAIL_STEP_M) * SONDE_TRAIL_STEP_M)) });
  }
  return out;
}
/** Falling faster than 2 m/s and more than 300 m below the highest this server heard it. */
export function sondeDescending(s: Sonde): boolean {
  return s.climb != null && s.climb < -2 && s.maxAlt != null && s.alt != null && s.maxAlt - s.alt > 300;
}
/** ★ b101 how much CLIMB this server must have seen below the peak before it calls the peak a burst. */
export const SONDE_BURST_CLIMB_M = 500;
/** ★★ b101 Where a FALLING sonde burst — only where THIS server saw the transition: its track rises at least
 *  SONDE_BURST_CLIMB_M to its highest point before the fall (Stuart's Sony 12-02 first heard Y1713001 on its way down and
 *  called 12,018 m the burst; the Pi 500, which tracked the climb, had 17,717 m). Null otherwise. */
export function sondeBurst(s: Sonde): { lat: number; lon: number; alt: number } | null {
  if (!sondeDescending(s) || s.track.length < 3) return null;
  let bi = 0;
  for (let i = 1; i < s.track.length; i++) if (s.track[i][2] > s.track[bi][2]) bi = i;
  const peak = s.track[bi];
  let low = peak[2];
  for (let i = 0; i < bi; i++) low = Math.min(low, s.track[i][2]);
  if (bi === 0 || peak[2] - low < SONDE_BURST_CLIMB_M || bi === s.track.length - 1) return null;
  return { lat: peak[0], lon: peak[1], alt: Math.max(peak[2], s.maxAlt ?? peak[2]) };
}
/** ★ b101 The burst's mark on the map: a small star in the burst height's colour. */
export function sondeBurstIcon(altM: number): { html: string; w: number; h: number } {
  return { html: `<svg width="16" height="16" viewBox="0 0 16 16" aria-hidden="true"><path d="M8 .8 9.6 5.6 14.6 4.2 11.2 8 14.6 11.8 9.6 10.4 8 15.2 6.4 10.4 1.4 11.8 4.8 8 1.4 4.2 6.4 5.6Z" fill="${sondeAltColour(altM)}" stroke="#000" stroke-width=".9"/></svg>`, w: 16, h: 16 };
}
/** ★ b101 The burst mark's card (escaped). */
export function sondeBurstCard(s: Sonde, b: { alt: number }): string {
  return `<b>${esc(`${sondeType(s)} ${s.serial}`)} burst here</b><br>${esc(`near ${Math.round(b.alt).toLocaleString('en-GB')} m — the highest point of its track; now falling at ${Math.abs(s.climb ?? 0).toFixed(1)} m/s`)}`;
}
/** The app's map (MapOverlay 'sondes', the shared track layer): the sondes with a position. */
export function sondeTrackItems(r: SondeReport | null, rx: LatLon | null = null): TrackItem[] {
  if (!r) return [];
  return r.sondes.filter((s) => s.lat != null && s.lon != null)
    .map((s) => {
      // ★★ b101 each sonde's whole track rides with it (_trk → MapOverlay's allTrails), coloured by altitude as on the web
      const t = sondeAllTrails({ ...r, sondes: [s] })[0];
      return { key: s.serial, lat: s.lat as number, lon: s.lon as number, _ic: sondeIcon(s), _lb: s.serial, _cd: sondeCard(s, rx), ...(t ? { _trk: { pts: t.pts, cols: t.cols } } : {}) };
    });
}
const COMPASS = ['N', 'NE', 'E', 'SE', 'S', 'SW', 'W', 'NW'];
/** The app's map list (TrackLiveList): nearest first where the receiver's place is known, else the newest. */
export function sondeTrackRows(r: SondeReport | null, rx: LatLon | null): TrackRow[] {
  if (!r) return [];
  const rows = r.sondes.map((s) => ({ s, rb: rx && s.lat != null && s.lon != null ? rangeBearing(rx, s.lat, s.lon) : null }));
  if (rx) rows.sort((a, b) => (a.rb && b.rb ? a.rb.km - b.rb.km : a.rb ? -1 : b.rb ? 1 : a.s.age - b.s.age));
  return rows.map(({ s, rb }) => ({
    key: s.serial, colour: sondeFalling(s) ? '#ff8a4d' : '#7fd4ff', flag: '', name: sondeLine(s), second: sondeDetail(s),
    sp: s.speed != null ? `${s.speed.toFixed(0)} m/s` : '', trend: (s.climb == null ? 0 : s.climb > 1 ? 1 : s.climb < -1 ? -1 : 0) as -1 | 0 | 1,
    range: rb ? `${rb.km < 10 ? rb.km.toFixed(1) : Math.round(rb.km)} km` : s.lat == null ? 'no position' : '',
    brg: rb ? COMPASS[Math.round(rb.brg / 45) % 8] : '', noPos: s.lat == null, age: sondeAge(s.age), em: false,
    ...(s.snr != null && sondeSnrMode(s) ? { snr: s.snr, snrMode: sondeSnrMode(s)! } : {}),   // ★ beta96 the last frame's SNR
  }));
}

/* ★★ b101 THE SONDES ON THE WATERFALL (Stuart 12-02: label each decoded sonde at its frequency — the main spectrum's label
 *  layer and the map drawer's sonde-band waterfall, the same groups). Only the live report's sondes heard in the last
 *  SONDE_LABEL_STALE_S (a remembered serial never sits on a frequency a new sonde now uses); launch sites share
 *  frequencies (403.5 MHz at several), so sondes within SONDE_LABEL_MERGE_HZ are ONE label, the most recently heard first
 *  ("Y1713137 / Y4312280", "+N" beyond two), at the newest one's frequency; dimmed once none of them was heard for
 *  SONDE_LABEL_HEARD_S. `hz` is the decoder's measured channel (the report's), not the sonde's nominal. */
export const SONDE_LABEL_MERGE_HZ = 10e3, SONDE_LABEL_HEARD_S = 30, SONDE_LABEL_STALE_S = 180;
export interface SondeLabelGroup { hz: number; serials: string[]; heard: boolean; label: string; alts: string[] }
export function sondeLabelGroups(r: SondeReport | null): SondeLabelGroup[] {
  if (!r) return [];
  const live = r.sondes.filter((s) => s.hz > 0 && s.age <= SONDE_LABEL_STALE_S).sort((a, b) => a.age - b.age);
  const gs: Array<{ hz: number; ss: Sonde[] }> = [];
  for (const s of live) {
    const g = gs.find((x) => Math.abs(x.hz - s.hz) <= SONDE_LABEL_MERGE_HZ);
    if (g) g.ss.push(s); else gs.push({ hz: s.hz, ss: [s] });
  }
  return gs.sort((a, b) => a.hz - b.hz).map((g) => {
    const serials = g.ss.map((s) => s.serial), first = g.ss[0];
    const alt = first.alt != null && first.lat != null ? ` ${(first.alt / 1000).toFixed(1)} km` : '';
    const label = serials.length === 1 ? `${serials[0]}${alt}` : serials.length === 2 ? `${serials[0]} / ${serials[1]}` : `${serials[0]} +${serials.length - 1}`;
    const alts = serials.length === 1 ? (alt ? [serials[0]] : []) : [`${serials[0]} +${serials.length - 1}`, serials[0]];
    return { hz: g.hz, serials, heard: first.age <= SONDE_LABEL_HEARD_S, label, alts };
  });
}
/** ★ b101 The groups as spectrum labels (knownSignals.ts): display only (no tap, no decoder), the ISM decoder channels'
 *  rule and colours — bright while heard, dim when quiet. */
export function sondeLabelSignals(r: SondeReport | null): KnownSignal[] {
  return sondeLabelGroups(r).map((g) => ({
    hz: g.hz, lo: Math.round(g.hz - 5e3), hi: Math.round(g.hz + 5e3), label: g.label, alts: g.alts,
    dec: '', dialHz: g.hz, mode: 'nfm', prio: g.heard ? 6 : 5, src: 'ism', ism: { net: 'sonde', bw: 10e3, heard: g.heard },
  }));
}
/** A key that changes only when what is drawn changes. */
export function sondeLabelsKey(list: readonly KnownSignal[]): string { return list.map((s) => `${s.hz}:${s.label}:${s.ism?.heard ? 1 : 0}`).join(','); }
/** ★★ b101 The map drawer's waterfall in SONDES (Stuart 12-02: "that waterfall needs to show the full span and say
 *  sonde"): the WHOLE band the radio searches (the report's lo–hi, e.g. 404–406 MHz) — a 1 MHz slice round the dial hid
 *  a sonde at its edge — every sonde labelled at its frequency, and the bar naming the mode and the band. */
export function sondeWfModel(r: SondeReport | null): MapWfModel | null {
  if (!r || !(r.hi > r.lo)) return null;
  const gs = sondeLabelGroups(r);
  const n = gs.reduce((a, g) => a + g.serials.length, 0);
  return { lo: r.lo, hi: r.hi, key: `sondes:${r.band}:${Math.round(r.lo)}-${Math.round(r.hi)}`, stamps: [],
           marks: gs.map((g) => ({ hz: g.hz, label: g.label, alts: g.alts, active: g.heard, loHz: g.hz - 5e3, hiHz: g.hz + 5e3 })),
           info: `SONDES ${r.bandName || `${(r.lo / 1e6).toFixed(0)}–${(r.hi / 1e6).toFixed(0)} MHz`} · ${n ? `${n} sonde${n === 1 ? '' : 's'} heard` : 'searching'}` };
}

