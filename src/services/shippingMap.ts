// shippingMap.ts — V12 2026-11-02 THE SHIPPING MAP: ships (AIS), DSC positions, NAVTEX stations, warnings and the weather
// on ONE map. ONE RULE, TWO READERS: the web client (web/client/src/main.ts) and the app (SDRScreen → MapOverlay).
// docs/v12/SHIPPING-MAP.md.
//
// ★★★ Stuart (2026-11-02): "rather than separate Navtex maps why dont we integrate Navtex with DSC and AIS and have a
//     complete shipping overview. In theory a user with a multi SDR server could have one set for Navtex and another for
//     AIS and or DSC and then you will see all ships and forecasts etc on one map."
//  · The layers: SHIPS (the live AIS report while this listener's radio is in AIS, and the gallery's SHIP STORE —
//    vibe_ais_store.h — which every radio on the server writes), DSC (the calls this listener's DSC box decoded, and the
//    gallery's pinned DSC alerts from any radio), STATIONS · WARNINGS · WEATHER (the NAVTEX map's, unchanged).
//  · A layer with no data on this server is ABSENT — no toggle at all (AGENTS.md: no dead controls). The layer the map
//    was opened for (NAVTEX's MAP → the NAVTEX layers, DSC's MAP → DSC, AIS mode → SHIPS) is always there, and first.
//  · ★★ THE TIME FILTER (1 h / 24 h / 7 d / 30 d / all) IS NAVTEX'S (Stuart, 2026-11-02: "the time selections 1hr 24hr
//    etc refer to Navtex and not AIS/DSC"). It chooses the NAVTEX stations / warnings / forecasts only. Ships and DSC have
//    their own fixed rules, below: a ship is drawn while it is recent (SHIP_KEEP_SEC; faded past an hour), a DSC call for
//    a day (DSC_KEEP_SEC) — a distress or urgency call for a week (DSC_ALERT_KEEP_SEC). Latest-message-wins stays the
//    NAVTEX layers' own rule; a ship is drawn as its latest report says (live wins over the store, per MMSI).
import { radiosOf } from './mapScope';
import { SHIP_KEEP_SEC } from './shipKeep';
import { esc, rangeBearing, compass8, ago, aisIcon, aisName, aisLabel, aisCard, aisListRows, aisSanitise,
         type AisVessel, type AisReport, type LatLon, type TrackItem, type TrackRow } from './tracks';
import { NAV_LAYERS } from './navtexLayers';   // ★ not navtexWarn: that would put all of it in the web page's first visit
import { DSC_PIN_COLOURS, type DscCall } from './dsc';
import { clientMapRows } from '../utils/mapCeiling';
import { coastLegendRows, coastShipWords, type CoastShipRow } from './dscCoast';   // ★★ V12 11-30 DSC COAST STATIONS   // ★★ beta98-2 the host's map ceiling (4 096 … 32 768), never a fixed count

export const SHIPPING_TITLE = 'SHIPPING MAP';

// ── the layers ─────────────────────────────────────────────────────────────────────────────────────────────────────
export type ShipLayerId = 'ships' | 'dsc' | 'coast' | 'stations' | 'warnings' | 'weather' | 'areas';
/** ★ beta96 `areasSet`: the listener chose SEA AREAS on or off themselves. Until they do, its default follows the coast
 *  (shipLayersFor): on where an area lies near the receiver, off inland. */
export type ShipLayers = Record<ShipLayerId, boolean> & { areasSet?: boolean };
export type ShipFocus = 'ships' | 'dsc' | 'navtex';
export const SHIP_LAYERS: Array<{ id: ShipLayerId; label: string; words: string }> = [
  { id: 'ships', label: 'SHIPS', words: 'Show the ships (AIS)' },
  { id: 'dsc', label: 'DSC', words: 'Show the positions sent in DSC calls' },
  // ★★ V12 11-30 the coast stations heard in DSC calls (dscCoast.ts) — the HFDL STATIONS layer's twin
  { id: 'coast', label: 'DSC COAST STATIONS', words: 'Show the DSC coast stations heard (as sender or addressee of a call)' },
  ...(NAV_LAYERS as Array<{ id: ShipLayerId; label: string; words: string }>),
  // ★ V12 2026-11-02 the SEA AREAS (services/seaAreas.ts): their own toggle beside WEATHER — geography, not weather
  { id: 'areas', label: 'SEA AREAS', words: 'Show the sea areas (the shipping forecast areas and the marine forecast zones)' },
];
/** Saved toggles (every layer on by default). The NAVTEX map's own saved toggles are read too, so a listener who switched
 *  WEATHER off there finds it off here. */
export function shipLayersOf(saved: string | null | undefined, navSaved?: string | null): ShipLayers {
  const d: ShipLayers = { ships: true, dsc: true, coast: true, stations: true, warnings: true, weather: true, areas: true, areasSet: false };
  for (const s of [navSaved, saved]) {
    try {
      const j = s ? JSON.parse(s) : null;
      if (j && typeof j === 'object') {
        for (const k of Object.keys(d) as ShipLayerId[]) if (k !== ('areasSet' as ShipLayerId) && typeof j[k] === 'boolean') d[k] = j[k];
        // ★ beta96: a saved choice; a beta95 save carried `areas` with no flag — only an OFF there can have been the listener's
        //   (the default was on, and an inland server had no switch to turn)
        if (typeof j.areasSet === 'boolean') d.areasSet = j.areasSet;
        else if (j.areas === false) d.areasSet = true;
      }
    } catch { /* default */ }
  }
  return d;
}
/** ★★ beta96 SEA AREAS ON EVERY SERVER (Stuart 11-26: "Sea areas on all servers since community map is on them"): the
 *  layers as drawn — SEA AREAS on by default for a COASTAL receiver (an area near it, seaAreasFor), off by default
 *  inland, and whatever the listener chose once they have touched the switch. */
export function shipLayersFor(layers: ShipLayers, coastal: boolean): ShipLayers {
  return layers.areasSet ? layers : { ...layers, areas: coastal };
}
/** The listener flips a layer: SEA AREAS remembers that it was their choice. */
export function shipToggle(layers: ShipLayers, id: string, on: boolean): ShipLayers {
  return { ...layers, [id]: on, ...(id === 'areas' ? { areasSet: true } : {}) };
}
/** ★ What each layer has on this server now (counts, not the data). */
export interface ShipHave { ships: number; dsc: number; coast?: number; stations: number; warnings: number; weather: number; aisMode: boolean; areas?: number }
const FOCUS_LAYERS: Record<ShipFocus, ShipLayerId[]> = { ships: ['ships'], dsc: ['dsc', 'coast'], navtex: ['stations', 'warnings', 'weather'] };
/** ★★ LAYERS WITH NO DATA ARE ABSENT: the layers drawn as toggles, in order — the opened layer first. The opened layer is
 *  always there (it is what the listener asked for; its empty words say why it is empty), and SHIPS always is in AIS mode. */
export function shipLayersPresent(have: ShipHave, focus: ShipFocus): ShipLayerId[] {
  const out: ShipLayerId[] = [];
  const add = (id: ShipLayerId) => { if (!out.includes(id)) out.push(id); };
  if (focus === 'navtex') { add('stations'); if (have.warnings > 0) add('warnings'); if (have.weather > 0) add('weather'); }
  else FOCUS_LAYERS[focus].forEach(add);
  if (have.ships > 0 || have.aisMode) add('ships');
  if (have.dsc > 0) add('dsc');
  if ((have.coast ?? 0) > 0) add('coast');
  if (focus !== 'navtex') {
    if (have.stations > 0) add('stations');
    if (have.warnings > 0) add('warnings');
    if (have.weather > 0) add('weather');
  }
  // ★★ beta96 the SEA AREAS: on EVERY server's map, inland too (they are drawn worldwide) — last, after the weather.
  //    `have.areas` (the areas near the receiver) now only sets the default (shipLayersFor).
  add('areas');
  return out;
}
/** The toggles for the view (the map's TOGGLES row), in the order present. One layer alone draws no toggle row at all. */
export function shipToggles(present: ShipLayerId[]): Array<{ id: string; label: string; words: string }> {
  if (present.length < 2) return [];
  return present.map((id) => SHIP_LAYERS.find((l) => l.id === id)!).filter(Boolean);
}
/** Is the layer drawn? Present AND toggled on. */
export function shipOn(id: ShipLayerId, present: ShipLayerId[], layers: ShipLayers): boolean {
  return present.includes(id) && (present.length < 2 || layers[id]);
}

// ── SHIPS: the live report and the store ───────────────────────────────────────────────────────────────────────────
export interface StoredShips { now: number; count: number; total: number; off: boolean; vessels: AisVessel[]; pts: Map<number, [number, number][]> }
/** ★ /vibeserver/gallery/ais-ships.json — the live report's vessel shape, sanitised the same way. */
export function storeSanitise(j: any): StoredShips | null {
  if (!j || typeof j !== 'object' || !Array.isArray(j.vessels)) return null;
  const r = aisSanitise({ type: 'ais', vessels: j.vessels.slice(0, clientMapRows()), snrv: j.snrv });   // ★ beta96 the store keeps each ship's SNR (snrv 2)
  const pts = new Map<number, [number, number][]>();
  for (const v of j.vessels.slice(0, clientMapRows())) {
    const m = Number(v?.mmsi);
    if (!(m > 0) || !Array.isArray(v.pts)) continue;
    const p: [number, number][] = [];
    for (const q of v.pts.slice(0, 64)) if (Array.isArray(q) && isFinite(q[0]) && isFinite(q[1]) && Math.abs(q[0]) <= 90 && Math.abs(q[1]) <= 180) p.push([Number(q[0]), Number(q[1])]);
    if (p.length) pts.set(m, p);
  }
  const n = (x: unknown) => (isFinite(Number(x)) ? Number(x) : 0);
  // ★★★ beta96 the radios that heard each ship (mapScope.ts — the maps' OTHER RADIOS switch)
  const rad = new Map<number, string[]>();
  for (const v of j.vessels.slice(0, clientMapRows())) { const m = Number(v?.mmsi); if (m > 0 && Array.isArray(v.radios)) { const ids = radiosOf(v.radios); if (ids.length) rad.set(m, ids); } }
  const vessels = r ? r.vessels.map((v) => (rad.has(v.mmsi) ? { ...v, radios: rad.get(v.mmsi) } : v)) : [];
  return { now: n(j.now), count: n(j.count), total: n(j.total), off: !!j.off, vessels, pts };
}
/** ★ Ships and DSC keep their OWN time rules — never the NAVTEX time filter (see the header). */
export { SHIP_KEEP_SEC };   // ★ 12-13 its value is in shipKeep.ts (why there)
export const DSC_KEEP_SEC = 24 * 3600;
export const DSC_ALERT_KEEP_SEC = 7 * 24 * 3600;
/** ★ The ships to draw: the live report's (every one — it is now) and the store's heard within SHIP_KEEP_SEC, not
 *  already live. Live first, then the store newest first. */
export function shipShips(live: AisReport | null, store: StoredShips | null): AisVessel[] {
  const out: AisVessel[] = live ? live.vessels.slice() : [];
  const have = new Set(out.map((v) => v.mmsi));
  if (store) for (const v of store.vessels) if (!have.has(v.mmsi) && v.seen <= SHIP_KEEP_SEC) { out.push(v); have.add(v.mmsi); }
  return out;
}
/** A ship heard over an hour ago is drawn faded (it may have moved on); the card says when. */
export function shipFaded(v: AisVessel): boolean { return v.seen > 3600; }
export function shipItems(vessels: AisVessel[], rx: LatLon | null): TrackItem[] {
  return vessels.filter((v) => v.lat != null && v.lon != null).map((v) => {
    const ic = aisIcon(v);
    const faded = shipFaded(v);
    return {
      key: `s:${v.mmsi}`, lat: v.lat as number, lon: v.lon as number,
      _ic: faded ? { ...ic, html: `<div style="opacity:.45">${ic.html}</div>` } : ic,
      _lb: aisLabel(v), _cd: aisCard(v, rx),
      // ★ the declutter: a ship's label above the weather's, below a distress; ★ beta95 a DX ship's above the other ships'
      _rk: (v.kind === 'sart' ? 2e13 : v.dx ? 1e12 : 5e11) - Math.min(v.seen, 1e6), _aria: `${aisName(v)}: ${v.line || v.kind}. Press Enter for the card.`,
    } as TrackItem;
  });
}
/** ★★ V12 11-30 `coast`: the ship's latest DSC call with a coast station (dscCoast.ts coastShipIndex) — its row says
 *  "DSC: called Lyngby Radio" (the server's DSC ship table carries the link; the AIS ship has the position). */
export function shipRows(vessels: AisVessel[], rx: LatLon | null, coast?: Map<string, CoastShipRow>): TrackRow[] {
  return aisListRows({ vessels } as AisReport, rx).map((r) => {
    const c = coast?.get(String(r.key).padStart(9, '0'));
    return { ...r, key: `s:${r.key}`, ...(c ? { second: [r.second, `DSC: ${coastShipWords(c)}`].filter(Boolean).join(' · ') } : {}) };
  });
}

// ── DSC: the box's calls and the gallery's pinned alerts ──────────────────────────────────────────────────────────
export interface DscPin { key: string; lat: number; lon: number; level: number; line: string; t: number; who: string; from: 'live' | 'gallery'; f?: string;
  /** ★★★ beta96 a gallery alert's radios (its "ri"; absent = unknown / this listener's own box) */
  radios?: string[] }
/** The calls this listener's DSC box decoded that sent a position (utc is milliseconds). */
export function dscPinsFromCalls(calls: readonly DscCall[]): DscPin[] {
  return calls.filter((c) => c.lat !== null && c.lon !== null).slice(0, clientMapRows()).map((c) => ({
    key: `d:${c.id}:${c.rf}`, lat: c.lat as number, lon: c.lon as number, level: c.level, line: c.line, t: Math.floor(c.utc / 1000),
    who: c.distressId || c.self || '', from: 'live' as const,
  }));
}
/** ★ /vibeserver/gallery.json?kind=dsc — the pinned items ("plat"/"plon", vibe_dsc_gallery.h): distress and urgency alerts,
 *  and (beta88) every routine or safety call that sent a position, from ANY radio on the server (background decoding too). */
export function dscPinsFromGallery(j: any): DscPin[] {
  if (!j || !Array.isArray(j.items)) return [];
  const out: DscPin[] = [];
  for (const it of j.items.slice(0, clientMapRows())) {
    if (!it || it.k !== 'dsc') continue;
    const lat = Number(it.plat), lon = Number(it.plon), t = Number(it.t);
    if (!isFinite(lat) || !isFinite(lon) || Math.abs(lat) > 90 || Math.abs(lon) > 180 || !(t > 0)) continue;
    const f = typeof it.f === 'string' && /^[A-Za-z0-9._-]{1,128}$/.test(it.f) ? it.f : '';
    const title = String(it.title ?? '').slice(0, 200);
    const lv = Number(it.lv);
    const m = /\b(\d{9})\b/.exec(title);
    const ri = radiosOf(it.ri);
    out.push({ key: `d:g:${f || t}`, lat, lon, level: isFinite(lv) && lv >= 0 ? Math.min(3, lv) : 0, line: title, t, who: m ? m[1] : '', from: 'gallery', f, ...(ri.length ? { radios: ri } : {}) });
  }
  return out;
}
/** ★★ beta88 THE GALLERY'S DSC ROW (Stuart, 2026-11-20: "i have no map button to view them from the gallery on the
 *  pi500"): on page 1 of ALL / DSC, a standing "AVIATION & MARITIME MAP · DSC calls with a position" row with MAP —
 *  NAVTEX's row's shape. ★ 12-14 the map it opens has been AVIATION & MARITIME since beta96 (the row said SHIPPING MAP). Drawn only when the gallery holds a pinned DSC call (no dead control); null = no row. */
export function dscGalSummary(pins: DscPin[]): string | null {
  const g = pins.filter((p) => p.from === 'gallery');
  if (!g.length) return null;
  const d = g.filter((p) => p.level >= 3).length, u = g.filter((p) => p.level === 2).length;
  return `AVIATION & MARITIME MAP · DSC calls with a position: ${g.length}${d ? ` · ${d} distress` : ''}${u ? ` · ${u} urgency` : ''}`;
}
export const DSC_GAL_WORDS = 'Every DSC call in this gallery that sent a position — distress, urgency, safety and routine (HF position replies) — a listener’s decoder and background decoding';
/** The SHIPPING MAP's DSC list with nothing in the time chosen (web and app). */
export const DSC_SHIP_EMPTY = 'No DSC call with a position in this time.';
/** ★ The two together, the same call heard both ways (the box and the gallery's alert) once: same position, within 2 min. */
export function dscPinsMerge(live: DscPin[], gal: DscPin[]): DscPin[] {
  const out = live.slice();
  for (const g of gal) if (!out.some((p) => Math.abs(p.t - g.t) <= 120 && Math.abs(p.lat - g.lat) < 1e-3 && Math.abs(p.lon - g.lon) < 1e-3)) out.push(g);
  return out.sort((a, b) => b.t - a.t);
}
/** ★ DSC's own rule: a call for a day, a distress or urgency call (level ≥ 2) for a week. `now` and `p.t` in seconds. */
export function dscInRange(pins: DscPin[], now: number): DscPin[] {
  return pins.filter((p) => now - p.t <= (p.level >= 2 ? DSC_ALERT_KEEP_SEC : DSC_KEEP_SEC));
}
const DSC_WORDS = ['call', 'safety', 'URGENCY', 'DISTRESS'];
/** ★ The DSC glyph — a map pin (not a hull, not a dot), its level's colour; distress bigger, with a ring. */
export function dscIcon(level: number): { html: string; w: number; h: number } {
  const col = DSC_PIN_COLOURS[Math.max(0, Math.min(3, level))];
  if (level >= 3) return { w: 30, h: 30, html: `<svg width="30" height="30" viewBox="0 0 30 30"><circle cx="15" cy="15" r="13" fill="none" stroke="${col}" stroke-width="2" opacity=".7"/>`
    + `<path d="M15 4 C10 4 7.5 7.5 7.5 11.5 C7.5 17 15 25 15 25 C15 25 22.5 17 22.5 11.5 C22.5 7.5 20 4 15 4 Z" fill="${col}" stroke="#000000aa" stroke-width="1.4"/>`
    + `<text x="15" y="14.5" text-anchor="middle" font-family="ui-monospace,Menlo,monospace" font-size="7" font-weight="800" fill="#fff">SOS</text></svg>` };
  return { w: 22, h: 22, html: `<svg width="22" height="22" viewBox="0 0 22 22"><path d="M11 2 C7 2 5 5 5 8.5 C5 13 11 20 11 20 C11 20 17 13 17 8.5 C17 5 15 2 11 2 Z" fill="${col}" stroke="#000000aa" stroke-width="1.3"/>`
    + `<circle cx="11" cy="8.5" r="2.4" fill="#0b1420"/></svg>` };
}
function utcText(t: number): string { return new Date(t * 1000).toISOString().slice(0, 16).replace('T', ' '); }
export function dscCard(p: DscPin, rx: LatLon | null, now: number, wrap: 'web' | 'app' = 'web'): string {
  const rows: string[] = [];
  const add = (k: string, v: string) => { if (v) rows.push(`<div class="r"><span class="k">${esc(k)}</span><span class="v">${esc(v)}</span></div>`); };
  add('Level', DSC_WORDS[Math.max(0, Math.min(3, p.level))]);
  if (p.who) add('MMSI', p.who);
  if (rx) { const rb = rangeBearing(rx, p.lat, p.lon); add('From here', `${rb.nm < 10 ? rb.nm.toFixed(1) : Math.round(rb.nm)} NM ${compass8(rb.brg)}`); }
  add('Heard', `${utcText(p.t)} UTC (${ago(Math.max(0, now - p.t))} ago)`);
  add('From', p.from === 'gallery' ? 'the gallery (any radio on this server)' : 'your DSC decoder');
  const body = `<div class="t"><b>DSC ${esc(DSC_WORDS[Math.max(0, Math.min(3, p.level))].toUpperCase())}</b></div>${rows.join('')}<div class="raw" style="white-space:pre-wrap">${esc(p.line)}</div>`;
  return wrap === 'app' ? `<div class="trkCard"><div style="white-space:normal;max-width:320px">${body}</div></div>` : `<div class="trkCard">${body}</div>`;
}
/** '#E8C547' → '232,197,71' (SNAP's glow and rings) */
export function hexRgb(h: string): string {
  const m = /^#?([0-9a-f]{6})$/i.exec(h); if (!m) return '255,211,77';
  const n = parseInt(m[1], 16); return `${(n >> 16) & 255},${(n >> 8) & 255},${n & 255}`;
}
export function dscPinItems(pins: DscPin[], rx: LatLon | null, now: number, wrap: 'web' | 'app' = 'web'): TrackItem[] {
  return pins.slice(0, clientMapRows()).map((p) => ({
    key: p.key, lat: p.lat, lon: p.lon, _ic: dscIcon(p.level), _lb: p.who ? `MMSI ${p.who}` : `DSC ${DSC_WORDS[Math.max(0, Math.min(3, p.level))]}`,
    _cd: dscCard(p, rx, now, wrap), _f: p.f,
    // ★★★ 12-15 SNAP follows DSC positions (mapSnap.ts)
    _snap: { kind: 'dsc' as const, t: p.t * 1000, cs: p.who ? `MMSI ${p.who}` : `DSC ${DSC_WORDS[Math.max(0, Math.min(3, p.level))]}`, rgb: hexRgb(DSC_PIN_COLOURS[Math.max(0, Math.min(3, p.level))]) },
    // ★ a distress or urgency call is never hidden by the declutter
    _rk: p.level >= 3 ? 3e13 : p.level === 2 ? 2.5e13 : 4e11, _aria: `DSC ${DSC_WORDS[Math.max(0, Math.min(3, p.level))]}${p.who ? ' from MMSI ' + p.who : ''}. Press Enter for the call.`,
  } as TrackItem));
}
export function dscPinRows(pins: DscPin[], rx: LatLon | null, now: number): TrackRow[] {
  return pins.slice(0, clientMapRows()).map((p) => {
    const rb = rx ? rangeBearing(rx, p.lat, p.lon) : null;
    return {
      key: p.key, colour: DSC_PIN_COLOURS[Math.max(0, Math.min(3, p.level))], flag: '', name: p.who ? `MMSI ${p.who}` : 'DSC call',
      second: [DSC_WORDS[Math.max(0, Math.min(3, p.level))].toUpperCase(), p.from === 'gallery' ? 'gallery' : ''].filter(Boolean).join(' · '),
      sp: '', trend: 0, range: rb ? `${rb.nm < 10 ? rb.nm.toFixed(1) : Math.round(rb.nm)} NM` : '', brg: rb ? compass8(rb.brg) : '',
      noPos: false, age: ago(Math.max(0, now - p.t)), em: p.level >= 2,
    } as TrackRow;
  });
}
export function shipStatus(vessels: AisVessel[], store: StoredShips | null, live: AisReport | null): string {
  if (!vessels.length) return '';
  const pos = vessels.filter((v) => v.lat != null).length;
  const stored = vessels.length - (live ? live.vessels.length : 0);
  return `${vessels.length} ${vessels.length === 1 ? 'ship' : 'ships'} (${pos} on the map${live && stored > 0 ? `, ${stored} from the store` : !live && store ? ', from the store' : ''})`;
}
export function dscStatus(pins: DscPin[]): string {
  if (!pins.length) return '';
  const d = pins.filter((p) => p.level >= 3).length, u = pins.filter((p) => p.level === 2).length;
  return `${pins.length} DSC ${pins.length === 1 ? 'position' : 'positions'}${d ? ` · ${d} DISTRESS` : ''}${u ? ` · ${u} URGENCY` : ''}`;
}

// ── the KEY: the ship and DSC glyphs beside the NAVTEX hazards ─────────────────────────────────────────────────────
/** ★ Rows of the legend [glyph html, words] — the web's KEY and the app's legend draw the same list. */
export function shipLegendRows(present: ShipLayerId[]): Array<[string, string]> {
  const rows: Array<[string, string]> = [];
  const v = (o: Partial<AisVessel>) => aisIcon({ mmsi: 1, kind: 'A', seen: 0, age: 0, posAge: 0, count: 1, sog: 10, cog: 45, hdg: 45, ...o } as AisVessel).html;
  const small = (h: string) => `<span style="display:inline-block;width:20px;height:20px;overflow:hidden;vertical-align:middle;transform:scale(.7);transform-origin:center">${h}</span>`;
  if (present.includes('ships')) {
    rows.push([small(v({ family: 'cargo' })), 'Ship under way, pointing along its heading (green cargo, red tanker, blue passenger, orange fishing, cyan tug, violet leisure)']);
    rows.push([small(v({ sog: 0 })), 'Ship still (moored or at anchor)']);
    rows.push([small(v({ kind: 'aton' })), 'Aid to navigation (dashed = virtual, red = off position)']);
    rows.push([small(v({ kind: 'sart' })), 'AIS distress beacon (SART / MOB / EPIRB)']);
    rows.push([`<span style="opacity:.45">${small(v({ family: 'cargo' }))}</span>`, 'Faded: last heard over an hour ago (from the ship store)']);
  }
  if (present.includes('dsc')) {
    rows.push([small(dscIcon(3).html), 'DSC DISTRESS position']);
    rows.push([small(dscIcon(2).html), 'DSC URGENCY position']);
    rows.push([small(dscIcon(0).html), 'DSC call that sent a position']);
  }
  if (present.includes('coast')) for (const [g, w] of coastLegendRows()) rows.push([small(g), w]);
  return rows;
}
export function shipLegendHtml(present: ShipLayerId[]): string {
  return shipLegendRows(present).map(([g, w]) => `<div class="kr">${g}<span>${esc(w)}</span></div>`).join('');
}
export { seaLegendRows } from './seaAreas';
/** The weather arrows' KEY rows (the WEATHER layer). */
export function windLegendRows(): Array<[string, string]> {
  const arrow = (col: string, len: number, sw: number) => `<svg width="22" height="22" viewBox="0 0 22 22"><g transform="rotate(45 11 11)"><line x1="11" y1="${11 + len / 2}" x2="11" y2="${11 - len / 2 + 4}" stroke="${col}" stroke-width="${sw}" stroke-linecap="round"/><path d="M11 ${11 - len / 2} L7.5 ${11 - len / 2 + 6} L14.5 ${11 - len / 2 + 6} Z" fill="${col}"/></g></svg>`;
  return [
    [arrow('#cfe6ff', 12, 2), 'Wind arrow: points DOWNWIND (SW 6–8 points north-east); longer and heavier for a stronger wind'],
    [arrow('#ffb74d', 16, 2.6), 'Force 7 (near gale): amber'],
    [arrow('#ff5a4a', 20, 3.2), 'Gale force 8 or more: red'],
    [`<svg width="22" height="22" viewBox="0 0 22 22"><circle cx="11" cy="11" r="8" fill="none" stroke="#cfe6ff" stroke-width="2" stroke-dasharray="3 3"/></svg>`, 'Variable wind (no one direction)'],
    [`<svg width="22" height="22" viewBox="0 0 22 22"><path d="M19 11 A8 8 0 1 0 11 19" fill="none" stroke="#cfe6ff" stroke-width="2"/><path d="M11 16 L15 19 L11 22 Z" fill="#cfe6ff"/></svg>`, 'Cyclonic wind'],
    [`<svg width="22" height="22" viewBox="0 0 22 22" opacity=".5"><line x1="4" y1="18" x2="16" y2="6" stroke="#cfe6ff" stroke-width="2" stroke-dasharray="3 3"/></svg>`, 'Faint dashed arrow: the wind later (veering, backing or becoming)'],
  ];
}
