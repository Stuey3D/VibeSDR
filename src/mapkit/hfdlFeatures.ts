/**
 * hfdlFeatures.ts — ★★★ 12-15 THE HFDL MAP ON MAPLIBRE NATIVE (an UberSDR's HFDL addon — src/components/nativemap/
 * NativeHfdlMap.tsx). The page's own rules (MapOverlay buildHtml, `if(KIND==='hfdl')`) as pure TypeScript, so the native map
 * draws what the page drew and node can test it (scripts/test_native_spotmaps.ts):
 *
 *   · the feeds, cleaned: {base}/addon/hfdl/aircraft (every 5 s) and /groundstations (after each) — React Native's fetch,
 *     as the page's hostFetch was (no CORS, the instance's own origin);
 *   · the aircraft (skin _acSVG: fuselage, swept wings, tail) coloured by AGE (< 2 min · < 5 · < 15 · older), turned to its
 *     track; the ground stations (the lattice tower with its wave arcs) coloured by SIGNAL, a ✕ when silent;
 *   · the LATEST FLIGHT (the newest position report): its aircraft and its ground station glow; the pill says
 *     "callsign via station · age"; SNAP (the MAP card's AUTO) frames the two (30 % padding, at least 4°, no closer than
 *     Leaflet zoom 6);
 *   · the cards: an aircraft's (Freq · Via · Signal · Distance · Tracked · Msgs · Seen — NM, as the aviation maps) and a
 *     station's (signal or how long silent, NM from the receiver, its frequencies ON / off);
 *   · the LIST's rows (newest first) and the KEY (AIRCRAFT AGE · GND STATION — one copy, the page draws it too).
 */
import type { PopCard } from './spotFeatures';

type F = GeoJSON.Feature;
type FC = GeoJSON.FeatureCollection;
const fc = (features: F[]): FC => ({ type: 'FeatureCollection', features });
const numOr = (v: unknown, d: number): number => { const n = typeof v === 'number' ? v : parseFloat(String(v)); return Number.isFinite(n) ? n : d; };

/** The four age tones (the page's acTone) — index = the picture's name. */
export const AC_TONES: ReadonlyArray<{ rgb: string; a: number }> = [
  { rgb: '80,255,120', a: 0.92 }, { rgb: '180,255,80', a: 0.88 }, { rgb: '255,190,40', a: 0.85 }, { rgb: '255,80,60', a: 0.75 }];
export function acToneIx(lastSeen: number, nowS = Math.floor(Date.now() / 1000)): number {
  const a = nowS - lastSeen;
  return a < 120 ? 0 : a < 300 ? 1 : a < 900 ? 2 : 3;
}
/** The station tones (the page's gsTone): strong · medium · weak · no signal (✕). */
export const GS_TONES: ReadonlyArray<{ rgb: string; a: number; x?: boolean }> = [
  { rgb: '60,220,80', a: 0.92 }, { rgb: '220,200,40', a: 0.92 }, { rgb: '255,100,60', a: 0.85 }, { rgb: '120,120,140', a: 0.60, x: true }];
export function gsToneIx(sig: number | null | undefined): number {
  if (sig == null || sig === 0) return 3;
  return sig > -40 ? 0 : sig > -55 ? 1 : 2;
}
/** skin _acSVG, un-rotated (the map turns it — icon-rotate) */
export function hfAcSvg(ix: number): string {
  const t = AC_TONES[ix] ?? AC_TONES[3], c = `rgba(${t.rgb},${t.a})`;
  return '<svg xmlns="http://www.w3.org/2000/svg" width="26" height="26" viewBox="0 0 26 26"><g>'
    + `<ellipse cx="13" cy="13" rx="2.5" ry="9" fill="${c}" stroke="rgba(0,0,0,0.3)" stroke-width="0.5"/>`
    + `<polygon points="13,10 24,17 24,19 13,15 2,19 2,17" fill="${c}" stroke="rgba(0,0,0,0.3)" stroke-width="0.5"/>`
    + `<polygon points="13,20 17,24 17,25 13,23 9,25 9,24" fill="${c}" stroke="rgba(0,0,0,0.3)" stroke-width="0.5"/>`
    + '</g></svg>';
}
/** skin _gsSVG verbatim: the lattice tower, its wave arcs, a ✕ when silent */
export function hfGsSvg(ix: number): string {
  const t = GS_TONES[ix] ?? GS_TONES[3], c = `rgba(${t.rgb},${t.a})`;
  const L = (x1: number, y1: number, x2: number, y2: number, w: number, op = '') => `<line x1="${x1}" y1="${y1}" x2="${x2}" y2="${y2}" stroke="${c}" stroke-width="${w}" stroke-linecap="round"${op}/>`;
  let svg = '<svg xmlns="http://www.w3.org/2000/svg" width="30" height="36" viewBox="0 0 30 36">'
    + `<path d="M10,11 A7,7 0 0,0 10,1" fill="none" stroke="${c}" stroke-width="2" stroke-linecap="round"/>`
    + `<path d="M20,11 A7,7 0 0,1 20,1" fill="none" stroke="${c}" stroke-width="2" stroke-linecap="round"/>`
    + `<path d="M7,14 A11,11 0 0,0 7,-2" fill="none" stroke="${c}" stroke-width="1.3" stroke-linecap="round" opacity="0.55"/>`
    + `<path d="M23,14 A11,11 0 0,1 23,-2" fill="none" stroke="${c}" stroke-width="1.3" stroke-linecap="round" opacity="0.55"/>`
    + `<circle cx="15" cy="6" r="2.8" fill="${c}"/>`
    + L(15, 6, 15, 30, 1.8) + L(15, 8, 4, 30, 1.8) + L(15, 8, 26, 30, 1.8) + L(8, 19, 22, 19, 1.4) + L(5, 26, 25, 26, 1.4)
    + L(8, 19, 15, 26, 1, ' opacity="0.7"') + L(22, 19, 15, 26, 1, ' opacity="0.7"') + L(5, 26, 15, 30, 1, ' opacity="0.7"') + L(25, 26, 15, 30, 1, ' opacity="0.7"')
    + L(1, 30, 29, 30, 2.2) + L(4, 30, 2, 34, 1.8) + L(26, 30, 28, 34, 1.8);
  if (t.x) {
    svg += '<circle cx="24" cy="30" r="6" fill="rgba(9,6,2,0.90)" stroke="rgba(200,40,40,0.90)" stroke-width="1.2"/>'
      + '<line x1="20.5" y1="26.5" x2="27.5" y2="33.5" stroke="rgba(220,50,50,0.95)" stroke-width="1.8" stroke-linecap="round"/>'
      + '<line x1="27.5" y1="26.5" x2="20.5" y2="33.5" stroke="rgba(220,50,50,0.95)" stroke-width="1.8" stroke-linecap="round"/>';
  }
  return svg + '</svg>';
}

// ── THE FEEDS, CLEANED (nothing from a server is trusted) ─────────────────────────────────────────────────────────────
export interface HfAc { key: string; flight: string; reg: string; icao: string; type: string; lat: number; lon: number; hdg: number; lastSeen: number;
  freqKhz: number; gsId: string | null; sig: number; trackedKm: number; spdKts: number; msgs: number }
export interface HfGs { id: string; name: string; lat: number; lon: number; sig: number | null; lastHeard: number; freqs: Array<{ khz: number; on: boolean }> }
const txt = (v: unknown, n: number) => String(v ?? '').replace(/[\u0000-\u001f\u007f]/g, '').slice(0, n);
export function hfdlAircraftClean(j: unknown): HfAc[] {
  if (!Array.isArray(j)) return [];
  const out: HfAc[] = [];
  for (const a of j.slice(0, 20000)) {
    if (!a || typeof a !== 'object' || a.lat == null || a.lon == null) continue;
    const lat = Number(a.lat), lon = Number(a.lon), key = txt(a.key, 40);
    if (!key || !Number.isFinite(lat) || !Number.isFinite(lon) || Math.abs(lat) > 90 || Math.abs(lon) > 180) continue;
    const hdg = a.true_trk_valid && a.true_trk_deg != null ? numOr(a.true_trk_deg, 0) : numOr(a.bearing, 0);
    out.push({ key, flight: txt(a.flight, 16), reg: txt(a.reg, 16), icao: txt(a.icao, 12), type: txt(a.type, 16), lat, lon, hdg,
      lastSeen: numOr(a.last_seen, 0), freqKhz: numOr(a.freq_khz, 0), gsId: a.gs_id == null ? null : txt(a.gs_id, 12), sig: numOr(a.sig_level, 0),
      trackedKm: numOr(a.tracked_km, 0), spdKts: numOr(a.gnd_spd_kts, 0), msgs: numOr(a.msg_count, 0) });
  }
  return out;
}
export function hfdlGroundClean(j: unknown): HfGs[] {
  if (!Array.isArray(j)) return [];
  const out: HfGs[] = [];
  for (const s of j.slice(0, 200)) {
    if (!s || typeof s !== 'object' || s.lat == null || s.lon == null) continue;
    const lat = Number(s.lat), lon = Number(s.lon);
    if (!Number.isFinite(lat) || !Number.isFinite(lon)) continue;
    const id = txt(s.gs_id, 12);
    out.push({ id, name: txt(s.location, 60) || 'GS ' + id, lat, lon, sig: numOr(s.last_sig_level, 0) || null, lastHeard: numOr(s.last_heard, 0),
      freqs: (Array.isArray(s.frequencies) ? s.frequencies : []).slice(0, 40).map((f: any) => ({ khz: numOr(f && f.freq_khz, 0), on: !f || f.enabled !== false })) });
  }
  return out;
}
/** /api/description → the receiver's place (receiver.gps), or null. */
export function rxOfDescription(d: unknown): { lat: number; lon: number } | null {
  const g = (d as any)?.receiver?.gps;
  if (!g || !(g.lat || g.lon)) return null;
  const lat = Number(g.lat), lon = Number(g.lon);
  return Number.isFinite(lat) && Number.isFinite(lon) ? { lat, lon } : null;
}
/** The newest position report (the page's latest). */
export function hfdlLatest(ac: readonly HfAc[]): HfAc | null {
  let l: HfAc | null = null;
  for (const a of ac) if (!l || a.lastSeen > l.lastSeen) l = a;
  return l;
}

// ── THE MAP ─────────────────────────────────────────────────────────────────────────────────────────────────────────
export const acImg = (ix: number, glow: boolean) => `hf-ac-${ix}${glow ? '-g' : ''}`;
export const gsImg = (ix: number, glow: boolean) => `hf-gs-${ix}${glow ? '-g' : ''}`;
export function hfdlAcFeatures(ac: readonly HfAc[], glowKey: string | null, sel: string | null, nowS = Math.floor(Date.now() / 1000)): FC {
  return fc(ac.map((a) => {
    const ix = acToneIx(a.lastSeen, nowS), g = a.key === glowKey;
    return { type: 'Feature', properties: { k: 'ac:' + a.key, img: acImg(ix, g), rot: Math.round(a.hdg / 3) * 3, z: g ? 2 : a.key === sel ? 1 : 0, ...(a.key === sel ? { sel: 1 } : {}) },
             geometry: { type: 'Point', coordinates: [a.lon, a.lat] } } as F;
  }));
}
export function hfdlGsFeatures(gs: readonly HfGs[], glowId: string | null, sel: string | null): FC {
  return fc(gs.map((s) => ({ type: 'Feature', properties: { k: 'gs:' + s.id, img: gsImg(gsToneIx(s.sig), s.id === glowId), ...(s.id === sel ? { sel: 1 } : {}) },
                             geometry: { type: 'Point', coordinates: [s.lon, s.lat] } }) as F));
}

// ── THE CARDS ───────────────────────────────────────────────────────────────────────────────────────────────────────
export function sigBars(dbfs: number | null | undefined): number { if (dbfs == null || dbfs === 0) return 0; if (dbfs > -40) return 3; if (dbfs > -55) return 2; return 1; }
const BAR_COL = ['rgba(255,60,60,0.85)', 'rgba(255,200,40,0.85)', 'rgba(60,220,80,0.85)'];
/** the 3-bar meter as text (▮▮▯) and its colour — the same thresholds as the station's (sigMeterHTML) */
export function sigMeter(dbfs: number | null | undefined): { bars: string; colour: string } {
  const b = sigBars(dbfs);
  if (!b) return { bars: '✕ NO SIG', colour: 'rgba(255,60,60,0.8)' };
  return { bars: '▮'.repeat(b) + '▯'.repeat(3 - b), colour: BAR_COL[b - 1] };
}
function distKm(rx: { lat: number; lon: number } | null, lat: number, lon: number): number | null {
  if (!rx || (!rx.lat && !rx.lon)) return null;
  const R = 6371, r = Math.PI / 180, dLat = (lat - rx.lat) * r, dLon = (lon - rx.lon) * r;
  const a = Math.sin(dLat / 2) ** 2 + Math.cos(rx.lat * r) * Math.cos(lat * r) * Math.sin(dLon / 2) ** 2;
  return Math.round(R * 2 * Math.atan2(Math.sqrt(a), Math.sqrt(1 - a)));
}
function ageOf(ms: number, now: number): string {
  const s = Math.floor((now - ms) / 1000);
  if (s < 5) return 'just now'; if (s < 60) return s + 's ago';
  const m = Math.floor(s / 60); return m < 60 ? m + 'm ago' : Math.floor(m / 60) + 'h ago';
}
/** skin _buildACPopup (the Alt row dropped — it never populates upstream; Tracked in its place) */
export function hfdlAcCard(a: HfAc, gsNames: ReadonlyMap<string, string>, rx: { lat: number; lon: number } | null, ink: string, now = Date.now()): PopCard {
  const fl = a.flight || a.reg || a.key, d = distKm(rx, a.lat, a.lon);
  const spd = a.spdKts ? Math.round(a.spdKts) + ' kts' : '';
  const tracked = a.trackedKm ? Math.round(a.trackedKm / 1.852).toLocaleString('en-GB') + ' NM' + (spd ? ' • ' + spd : '') : spd;
  const m = sigMeter(a.sig);
  const rows: Array<[string, string, string?]> = [];
  const add = (k: string, v: string, c?: string) => { if (v) rows.push([k, v, c]); };
  add('Freq', a.freqKhz ? (a.freqKhz / 1000).toFixed(3) + ' MHz' : '');
  add('Via', a.gsId != null ? gsNames.get(a.gsId) ?? '' : '');
  if (a.sig) rows.push(['Signal', m.bars + '  ' + a.sig.toFixed(1) + ' dBFS', m.colour]);
  add('Distance', d ? Math.round(d / 1.852) + ' NM' : '');
  add('Tracked', tracked);
  add('Msgs', a.msgs ? String(a.msgs) : '');
  add('Seen', ageOf(a.lastSeen * 1000, now));
  return { key: 'ac:' + a.key, title: fl, sub: a.icao && a.icao !== fl ? a.icao : '', titleColour: ink, titleSize: 15, lines: [], table: rows, ink };
}
export function hfdlGsCard(s: HfGs, rx: { lat: number; lon: number } | null, ink: string, nowS = Math.floor(Date.now() / 1000)): PopCard {
  const lines: PopCard['lines'] = [];
  if (s.sig) { const m = sigMeter(s.sig); lines.push({ t: 'Signal: ' + m.bars + '  ' + s.sig.toFixed(1) + ' dBFS', colour: m.colour, size: 12 }); }
  else if (s.lastHeard > 0) {
    const el = Math.floor(nowS - s.lastHeard);
    const w = el < 60 ? el + 's ago' : el < 3600 ? Math.floor(el / 60) + 'm ago' : el < 86400 ? Math.floor(el / 3600) + 'h ' + Math.floor((el % 3600) / 60) + 'm ago' : Math.floor(el / 86400) + 'd ago';
    lines.push({ t: 'Signal: ✕ No sig — last ' + w, colour: 'rgba(255,80,60,0.70)', size: 12 });
  } else lines.push({ t: 'Signal: ✕ Never heard', colour: 'rgba(180,80,60,0.55)', size: 12 });
  const d = distKm(rx, s.lat, s.lon);
  if (d) lines.push({ t: Math.round(d / 1.852) + ' NM from receiver', size: 12, a: 0.65 });
  const table: Array<[string, string, string?]> = s.freqs.length
    ? s.freqs.map((f) => [f.khz ? (f.khz / 1000).toFixed(3) + ' MHz' : '?', f.on ? '● ON' : '○ off', f.on ? 'rgba(80,220,80,0.7)' : 'rgba(255,80,80,0.35)'])
    : [];
  if (!s.freqs.length) lines.push({ t: 'No frequencies listed', size: 12, a: 0.55 });
  return { key: 'gs:' + s.id, title: s.name, titleColour: ink, titleSize: 14, lines, table, ink };
}
/** The latest flight's pill: callsign · via station (its first part when the whole will not fit — the host decides) · age */
export function hfdlToast(a: HfAc | null, gsNames: ReadonlyMap<string, string>): { cs: string; gs: string; t: number; key: string; gsid: string | null } | null {
  if (!a) return null;
  return { cs: a.flight || a.reg || a.key || '???', gs: a.gsId != null ? gsNames.get(a.gsId) ?? '' : '', t: a.lastSeen * 1000, key: a.key, gsid: a.gsId };
}
export { ageOf as hfdlAge };

// ── THE LIST, SNAP, FIT ─────────────────────────────────────────────────────────────────────────────────────────────
export function hfdlRows(ac: readonly HfAc[], rx: { lat: number; lon: number } | null, ceiling: number):
  { rows: Array<{ key: string; name: string; second: string; t: number; km: number | null }>; n: number } {
  const all = ac.slice().sort((a, b) => (b.lastSeen || 0) - (a.lastSeen || 0));
  return { n: all.length, rows: all.slice(0, Math.max(1, ceiling)).map((a) => ({ key: a.key, name: (a.flight || a.reg || a.key || 'aircraft').slice(0, 16),
    second: [a.reg && a.reg !== a.flight ? a.reg : '', a.type, 'HFDL'].filter(Boolean).join(' · ').slice(0, 60), t: (a.lastSeen || 0) * 1000, km: distKm(rx, a.lat, a.lon) })) };
}
/** skin _fitToLatest's box: the aircraft and its station, padded 30 % (at least 4°) each way. */
export function hfdlSnapBox(ac: { lat: number; lon: number }, gs: { lat: number; lon: number }): Array<{ lat: number; lon: number }> {
  const s = Math.min(ac.lat, gs.lat), n = Math.max(ac.lat, gs.lat), w = Math.min(ac.lon, gs.lon), e = Math.max(ac.lon, gs.lon);
  const lp = Math.max((n - s) * 0.3, 4), op = Math.max((e - w) * 0.3, 4);
  return [{ lat: Math.max(-85, s - lp), lon: w - op }, { lat: Math.min(85, n + lp), lon: e + op }];
}
/** SNAP's closest (Leaflet 6) and FIT's (Leaflet 7), and the arrival zoom with no station (Leaflet 5), in MapLibre zooms */
export const HFDL_SNAP_MAX_GL = 5, HFDL_FIT_MAX_GL = 6, HFDL_FLY_GL = 4, HFDL_FOCUS_GL = 4;

/** ★ The HFDL map's KEY (the page's #legbody for 'hfdl' — one copy: the page draws this, the native map reads it). */
export function hfdlLegendHtml(): string {
  const r = (c: string, w: string) => `<div class="lg-row"><span class="lg-dot" style="background:${c};"></span><span>${w}</span></div>`;
  return `
      <div class="lg-sec">AIRCRAFT AGE</div>
      ${r('rgba(80,255,120,0.92)', '&lt; 2 min')}
      ${r('rgba(180,255,80,0.88)', '&lt; 5 min')}
      ${r('rgba(255,190,40,0.85)', '&lt; 15 min')}
      ${r('rgba(255,80,60,0.75)', 'older')}
      <div class="lg-sec">GND STATION</div>
      ${r('rgba(60,220,80,0.92)', 'strong')}
      ${r('rgba(220,200,40,0.92)', 'medium')}
      ${r('rgba(255,100,60,0.85)', 'weak')}
      ${r('rgba(120,120,140,0.60)', 'no sig')}
      `;
}
