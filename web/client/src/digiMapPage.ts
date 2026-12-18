/**
 * digiMapPage.ts — the DIGI MODES (amateur) map window's whole page, as text (b100 main.ts split, Stuart 11-29: the web page
 * "as small as we can make it"). Moved out of main.ts unchanged: it is written into the window only when the map is opened
 * (main.ts openDigiModesMapImpl fetches this module with the renderer), so its ~60 KB of script and styles — and the map's
 * stats, fit and amateur-layer code it inlines — are no longer part of every first visit.
 *  ★ What it used to read from main.ts's own state is handed in, read at the same moment as before (DigiMapPage).
 */
import type { MapGLKit } from './mapgl';
import { mapglVendor } from './mapgl';
import { DIGI_WINDOWS, type DigiMapLayer, type DigiMapOverlay } from './digiMap';
import { AMAP_CHANNEL } from './viewTab';
import { APRS_LEGEND, aprsIcon as aprsLegendIcon } from '../../../src/utils/aprsSymbols';
import { AM_LAYER_COLOUR, AMATEUR_JS, type AmLayer, type AmMeshPoint, type AmBeaconPoint } from '../../../src/utils/amateurMap';
import { OTHER_RADIOS_KEY, OTHER_RADIOS_LABEL, OTHER_RADIOS_WORDS, SESSION_WORDS } from '../../../src/services/mapScope';
import { DIGI_MODE_STYLE, spotsListModes, digiModeStyle, DIGI_MARKER_RIM } from '../../../src/utils/digiModes';
import { FMT_SPOT_TIME_JS } from '../../../src/utils/spotTime';
import { dataUrl, assetOrigin } from './origin';
import { LEAFLET_ASSET } from './leafletAsset';
import { mapRows } from './memBudget';
import { DIGI_FIT_JS, DIGI_FIT_MAX_ZOOM, DIGI_CLUSTER_JS } from '../../../src/utils/digiMapShared';
import { DIGI_STATS_JS } from '../../../src/utils/digiMapStats';

/** What the page is written with — main.ts's state at the moment the window opens. */
export interface DigiMapPage {
  me: { lat: number; lon: number; approx?: string } | null;
  pts: unknown;
  aprsPts: unknown;
  am: { mesh: AmMeshPoint[]; beacons: AmBeaconPoint[]; live: AmLayer | '' };
  srvUrl: string;
  overlay: DigiMapOverlay | null;
  mine: string;
  radioCount: number;
  onRadio: boolean;
  spotModes: string[];
  tzOff: number | null;
  tzAbbr: string;
  /** ★★★ b101 this server's digital spots' message log (/vibeserver/digimsgs.json), absolute — the MESSAGES tab; '' = none */
  msgUrl?: string;
}

export function spotsMapHtml(c: DigiMapPage, kit: MapGLKit | null, VIBEMAP_JS: string, open: { layer: DigiMapLayer; focus: string; window: string } = { layer: 'spots', focus: '', window: '24h' }, CHROME_JS = '', MSGS_JS = '', TRACK_JS = ''): string {
  const me = c.me;
  const pts = c.pts;
  const aprsPts = c.aprsPts;
  const am = c.am;   // ★ beta96 stage 7 MESH, BEACONS and the live layer
  // ★ This server's station store (vibe_station_store.h), absolute — the window is about:blank. readAuthUrl: a private
  //   gallery's stations need the owner's read ticket, as the gallery's own requests do.
  const srvUrl = c.srvUrl;

  // Closing tags assembled at runtime — a literal </script> or </style> here would
  // terminate the page's OWN inline <script> when the bundle is inlined.
  const ES = '<' + '/script>';
  const ST = '<' + '/style>';

  // ★ The GPU map's files from THIS server, loaded by the parser in order before the page's script.
  const glHead = kit ? `<link rel="stylesheet" href="${mapglVendor(kit.base, 'maplibre-gl.css')}">
<script src="${mapglVendor(kit.base, 'maplibre-gl.js')}">${ES}
<script src="${mapglVendor(kit.base, 'pmtiles.js')}">${ES}
<script src="${mapglVendor(kit.base, 'vibemapgl.js')}">${ES}
<script src="${mapglVendor(kit.base, 'vibemapgl-compat.js')}">${ES}` : '';
  const safe = (v: unknown) => JSON.stringify(v).replace(/</g, '\\u003c');

  return `<!doctype html><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover"><title>VibeSDR — Amateur Map</title>
${glHead}
<style>
  /* ★★★ 11-30 the window's own VIEWPORT (it had none: a phone laid it out 980 px wide, never the map cards' phone layout —
   *  one card at a time, the station card fitting); cover, as every map (mapChrome.ts coverOn). */
  /* ★★★ b97 THE MAP CARD SYSTEM (docs/v12/MAP-CONTROL-CARDS.md; window.VibeMapChrome = mapChrome.ts, inlined below): the map
   *  takes the window; ✕ (closes it) top-left; LAYERS / STATS / MAP CONTROLS chips pop out their cards; the LIST drawer
   *  bottom-left; RATE top-right while this radio decodes; HELP and the scale bottom-right. The old top bar (count, SHOW,
   *  windows, radios, scope, FIT, the Stats / Summary / Legend / List ticks, the clock) and the stats / legend / summary / list
   *  panels are DELETED (not hidden). Only what the map itself draws is styled here. */
  :root{--amber:#ffb833;--dim:rgba(255,160,0,0.45)}
  html,body{height:100%;margin:0;background:#0b1014}
  .pop{font:12px ui-monospace,Menlo,monospace;color:#111;line-height:1.5}
  .mkl{pointer-events:none}
  .mkl b{display:block;width:12px;height:12px;font:bold 9px/12px ui-monospace,Menlo,monospace;text-align:center}
  /* ★★ beta92 an APRS symbol (src/utils/aprsSymbols.ts, 28 px) and its callsign under it from zoom 8 (body.aprsLb) */
  .apk{position:relative;width:28px;height:28px}
  .apk svg{display:block}
  .apk .apl{display:none;position:absolute;top:29px;left:50%;transform:translateX(-50%);white-space:nowrap;pointer-events:none;
    font:bold 11px/1.15 ui-monospace,Menlo,monospace;letter-spacing:.5px;color:#fff;padding:1px 3px;border-radius:3px;
    background:rgba(8,10,12,0.62);text-shadow:0 0 2px #000,0 1px 2px #000}
  body.aprsLb .apk .apl{display:block}
  /* the KEY (digiMapStats.ts legend rows, in MAP CONTROLS) */
  .lrow{display:flex;align-items:center;gap:7px;padding:2px 0;white-space:nowrap;font-size:12px}
  .lrow .rx{display:inline-flex;width:12px;height:12px}
  .lrow .lc{margin-left:auto;padding-left:8px;color:#93a3b4}
  .lrow.foot{color:#93a3b4;font-size:10px;margin-top:4px}
  .lrow .asym{display:inline-flex;width:16px;height:16px;flex:0 0 16px}
  /* ★ 11-30 the KEY's swatches only (.lrow): a bare .sw also caught the LIST bar's sort label (mapChrome .srtT .sw — "LATEST"
   *  squeezed to 11 px, cut under the next key) */
  .lrow .sw{width:11px;height:11px;border-radius:50%;flex:0 0 11px}
  .lrow .sw.mk{width:14px;height:14px;flex:0 0 14px;box-shadow:0 0 0 1.2px #1a1a1a;font:bold 9px/14px ui-monospace,Menlo,monospace;text-align:center}
  /* MAP CONTROLS: our filters (band, mode, radio, sources) and the clock */
  .amSel{display:flex;flex-wrap:wrap;gap:4px}
  .amClock{font:12px ui-monospace,Menlo,monospace;color:#93a3b4;margin-top:8px}
  .amNote{color:#ffcf7a;font-size:11px;margin-top:6px}.amNote:empty{display:none}
  .maplibregl-ctrl-attrib,.maplibregl-ctrl-attrib.maplibregl-compact{background:rgba(0,0,0,0.6);color:#9fb0c2;font-size:9px}
  .maplibregl-ctrl-attrib a{color:#9fb0c2}
  /* ★★★ b101 the MESSAGES tab's rows (digiMsgsStandalone.ts rowHtml): EXPAND's detail line and the message (EXPLAIN's plain
   *  English, the message as decoded under it, dim) wrap — the row's one-line rule is for its title lines only */
  :is(.trkList,.stCard) .trkRow.dmRow .id small.dmDet{white-space:normal;color:#93a3b4;font-size:10.5px;margin-top:2px}
  :is(.trkList,.stCard) .trkRow.dmRow .id small.dmMsg{white-space:normal;overflow-wrap:anywhere;color:#e8eef5;font-size:11.5px;margin-top:2px}
  :is(.trkList,.stCard) .trkRow.dmRow .id small.dmExpl{color:#ffe7a8}
  :is(.trkList,.stCard) .trkRow.dmRow .id small.dmRaw{color:#8fa2b5;font-size:10.5px;margin-top:1px}
  /* ★★★ 11-30 a CW / RTTY over is the station's sent text (up to 120 characters): the collapsed row's line wraps too */
  :is(.trkList,.stCard) .trkRow.dmRow .id small.dmSec{white-space:normal;overflow-wrap:anywhere}
  /* ★★★ 11-30 LIVE (skimLive.ts skimRowHtml): the skimmer's text as it arrives — its END shown, ellipsised from the left */
  .trkList .trkRow.skRow .id small.skTx{direction:rtl;text-align:left;color:#e8eef5;font:11.5px/1.35 ui-monospace,Menlo,monospace;margin-top:2px}
  .trkList .trkRow.skRow .id small.skTx bdi{direction:ltr;unicode-bidi:isolate}
  .trkList .trkRow.skRow .id small.skTx.wait{color:#8fa2b5;font-style:italic}
  .trkList .trkRow.skRow.gone{opacity:.62}
  .trkList .trkRow.skRow .nmT.none{color:#8fa2b5}
  .pop a.dmLink{color:#1a5fb4;font-weight:bold;cursor:pointer}
  /* ★★★ 11-30 A STATION's CARD (stationCardHtml) in the track layer's card frame (.vtl-card, mapChrome itemCard) */
  .stCard .stH{display:flex;align-items:center;gap:7px;font-weight:700;font-size:14px;color:#fff;margin-bottom:3px}
  .stCard .stH .sw{display:inline-block;width:10px;height:10px;border-radius:50%;flex:none}
  .stCard .stL{color:#dfe7ef;font-size:11.5px;overflow-wrap:anywhere}
  .stCard .stL.d{color:#93a3b4}
  .stCard .stS{display:flex;align-items:center;gap:6px;margin:9px 0 4px;padding-top:7px;border-top:1px solid #243243;font:700 10px/1 ui-monospace,Menlo,monospace;letter-spacing:.08em;color:#b9c6d3}
  .stCard .stS .sp{flex:1}
  .stCard .stS button{background:#1e2a36;color:#cfd9e3;border:1px solid #33475a;border-radius:4px;font:700 9.5px/1 ui-monospace,Menlo,monospace;padding:3px 5px;cursor:pointer}
  .stCard .stS button[aria-pressed="true"]{background:#ffd34d;color:#111;border-color:#ffd34d}
  .stCard .trkRow{padding:4px 2px;cursor:default}
  .stCard .stMore{display:block;margin-top:6px;color:#ffd34d;font-weight:700;font-size:11px;cursor:pointer;text-decoration:none}
${ST}
</head><body>
<script>${TRACK_JS.replace(/<\/script/gi, '<\\/script')}${ES}
<script>${CHROME_JS.replace(/<\/script/gi, '<\\/script')}${ES}
<script>${MSGS_JS.replace(/<\/script/gi, '<\\/script')}${ES}
<script>
// ★★ MUTABLE, and everything that reads it lives in render(). The page used to be top-level
//    procedural code over a const, which is exactly why it could never update.
let spots = [];
/* ★★★ 12-18 HEARD WITHOUT A LOCATOR — IN THE LIST (Stuart, after Mac Ha's first ever JTTY: a CQ with no locator, counted
 *  "JTTY 1" by the MODE chip and the gallery, on no map and in no list — no way back to it). The window's stations that
 *  gave no locator (the BAND / MODE chips honoured): never drawn, but SPOTS rows like the rest, "no locator · not on the
 *  map", whose card has its messages. */
let noLoc = [];
// ★★ beta90 THE DIGI MODES MAP's data: this page's LIVE spots (pushed by the opener), this server's STORED stations
//    (polled from the station store — every radio, background decoding and listeners), APRS (pushed), an OVERLAY.
let live = ${safe(pts)};
let aprs = ${safe(aprsPts)};
let overlay = ${safe(c.overlay)};
/* ★★★ beta96 stage 7 THE AMATEUR MAP (src/utils/amateurMap.ts): MESH and BEACONS (pushed), the LIVE layer (what this
 *  receiver's decoder feeds — emphasised only), and Stuart's rule: EVERY layer shows what was heard in the HEARD IN window,
 *  background decoding's and every listener's alike (amKeep). */
let mesh = ${safe(am.mesh)};
let beacons = ${safe(am.beacons)};
let liveLayer = ${safe(am.live)};
let openedOn = ${safe(open.layer)};
let tabPick = '';
const SRV = ${safe(srvUrl)};
const WINDOWS = ${safe(DIGI_WINDOWS)};
let win = ${safe(open.window)};
const FOCUS0 = ${safe(open.focus)};
const APRS_LEG = ${safe(APRS_LEGEND.map((r) => ({ svg: aprsLegendIcon(r, 16).html, words: r.words })))};
let show = { spots: true, aprs: true, mesh: true, beacons: true, overlay: true };   // ★ beta96 every layer in the window
const AM_DOT = ${safe(AM_LAYER_COLOUR)};   // ★★★ beta96 the SHOW chips' colour dots (amateurMap.ts)
let stored = new Map(), srvOk = false, srvNow = 0, unplaced = 0;
/* ★★ beta91 (Stuart: "get the reported totals right"): the server's own counts — every reception today (UTC), the ones the
 *  day's full list could not keep, and how many stations the window holds against how many came in the answer. */
let decodesToday = -1, notKeptToday = 0, falseToday = 0, srvTotal = 0, srvTrunc = false, spotsSent = 0;
/* ★★ beta92 THE RADIO FILTER (src/utils/logRadio.ts — the same rule, written out here because this page is its own
 *  document): the store is one per server; each station says which radio(s) heard it, and the server names the radios.
 *  Offered only when 2+ radios hold stations in the window; a view, client-side — a station with no radio (kept before
 *  beta92) and this page's own live spots show under every radio. */
let radios = null, radioPick = '';
const RID = /^[0-9a-z]{1,16}$/;
/* ★★★ beta96 THE MAPS' SCOPE (src/services/mapScope.ts — the same rule, written out here because this page is its own document):
 *  OTHER RADIOS ON THIS SERVER — on by default, remembered in this browser (the opener's key: this window shares its
 *  storage), never sent; off = only THIS radio's own (a station another radio or a feed heard is hidden; an untagged one is
 *  unknown and stays). Drawn only with 2+ sources. THIS SESSION beside the window: only what was first heard since this map
 *  was opened (a new live layer is a re-entry). Both only on a map on a radio. */
const MINE = ${safe(c.mine)};
const RADIO_COUNT = ${safe(c.radioCount)};
const ON_RADIO = ${safe(c.onRadio)};
const OTHERS_KEY = ${safe(OTHER_RADIOS_KEY)};
const OTHERS_LABEL = ${safe(OTHER_RADIOS_LABEL)};
const OTHERS_WORDS = ${safe(OTHER_RADIOS_WORDS)};
const SESSION_WORDS = ${safe(SESSION_WORDS)};
let others = true; try { others = localStorage.getItem(OTHERS_KEY) !== '0'; } catch (e) { /* private window */ }
let sess = false, t0 = Math.round(Date.now() / 1000), srvSkew = 0;
const seenAt = new Map();
function othersOffered() {
  if (!ON_RADIO || !MINE) return false;
  if (RADIO_COUNT >= 2) return true;
  const other = (l) => l && l.some((id) => id !== MINE);
  for (const s of stored.values()) if (other(s.radios)) return true;
  for (const x of mesh) if (other(x.radios)) return true;
  return false;
}
function scopeR(r) { return others || !othersOffered() || !r || !r.length || r.indexOf(MINE) >= 0; }
/** first heard (s, this page's clock): the entry's own where it says, else when this page first saw it */
function firstAt(key, f) {
  if (f != null && isFinite(f) && f > 0) return f;
  if (!seenAt.has(key)) { if (seenAt.size > 6000) seenAt.clear(); seenAt.set(key, Math.round(Date.now() / 1000)); }
  return seenAt.get(key);
}
function sessOk(f) { return !sess || (f != null && f >= t0 - 2); }
/** the window the store is asked for: THIS SESSION's covering one while it is picked */
function fwin() {
  if (!sess) return win;
  const sp = Math.round(Date.now() / 1000) - t0 + 60;
  return sp <= 3600 ? '1h' : sp <= 86400 ? '24h' : sp <= 8 * 86400 ? '7d' : sp <= 31 * 86400 ? '30d' : 'all';
}
function cleanRadios(list) {
  if (!Array.isArray(list)) return null;
  const out = [];
  for (const r of list.slice(0, 32)) {
    if (!r || typeof r !== 'object' || !RID.test(String(r.id || '')) || out.some((o) => o.id === r.id)) continue;
    const n = Number(r.n);
    if (isFinite(n) && n <= 0) continue;
    out.push({ id: String(r.id), name: okStr(r.name, /[<>&"'\`]/g, 60) || String(r.id), n: isFinite(n) ? n : null });
  }
  return out.length >= 2 ? out : null;
}
function radioOk(s) { return !radioPick || !s.radios || !s.radios.length || s.radios.indexOf(radioPick) >= 0; }
function heardBy(s) {
  if (!radios || !s.radios || s.radios.length < 2) return '';
  const n = s.radios.map((id) => { const r = radios.find((x) => x.id === id); return r ? r.name : id; });
  return 'Heard by ' + (n.length === 2 ? n.join(' and ') : n.slice(0, -1).join(', ') + ' and ' + n[n.length - 1]);
}
const STYLE = ${safe(DIGI_MODE_STYLE)};
${FMT_SPOT_TIME_JS}   // ★ the popups' time: HH:MM:SS UTC, the slot's start (src/utils/spotTime.ts)
const me = ${safe(me)};
// ★ V12: the MODES' colours and letters (src/utils/digiModes.ts), for the legend and the BY MODE bars — the markers carry
//   their own (spotsMapPoints). The rim keeps pale fills readable on a light map.
const MODES = ${safe(spotsListModes(c.spotModes).map((m) => ({ m, ...digiModeStyle(m) })))};
const RIM = ${safe(DIGI_MARKER_RIM)};
function modeColour(m) { for (const x of MODES) if (x.m === m) return x.colour; const st = styleOf(m); return st ? st.colour : null; }
// ★ src/utils/digiModes.ts digiModeFamily / digiModeStyle, for a stored station of any mode (CW, RTTY … grey + a letter)
const FAMS = Array.from(new Set(MODES.map((x) => x.m).concat(Object.keys(STYLE)))).map((x) => String(x).toUpperCase());
function famOf(mode) {
  const m = String(mode || '').toUpperCase();
  if (FAMS.indexOf(m) >= 0) return m;
  for (const k of FAMS) if (m.indexOf(k + '-') === 0 || (m.indexOf(k) === 0 && /^[0-9]+$/.test(m.slice(k.length)))) return k;
  return m;
}
function styleOf(mode) {
  const m = String(mode || '').toUpperCase();
  if (STYLE[m]) return STYLE[m];
  const f = famOf(m);
  if (STYLE[f]) return STYLE[f];
  return { colour: '#9E9E9E', ink: '#000000', letter: (m.match(/[A-Z0-9]/) || ['?'])[0] };
}
// ★ The GPU map's kit, from the page that opened this one: where /mapgl/ is, the style, and whether
//   the detail pack is installed. null = the Leaflet map.
const GL = ${kit ? safe(kit) : 'null'};
// ★ The receiver's clock, handed over as it stood when this window opened (the old code read the
//   opener's variables by name, which do not exist in this window).
const TZ_OFF = ${safe(c.tzOff)};
const TZ_ABBR = ${safe(c.tzAbbr)};
// ★ The Leaflet fallback's renderer (web/mapkit/vibemap.js), as a string for a script element.
const VIBEMAP_SRC = ${safe(VIBEMAP_JS)};
// ★ Its data, on the server that opened this window — absolute, since this window is about:blank.
const GL_DATA_BASE = ${safe(/^https?:$/.test(location.protocol) ? dataUrl(location.origin + '/mapdata/v1/') : '/mapdata/v1/')};
// ★★★ LEAFLET FROM THE SERVER THAT OPENED THIS WINDOW, with its SRI hash — never a CDN. This
//     window is about:blank and shares the receiver's origin, so a script it loads runs as the owner.
const LEAFLET = ${safe(LEAFLET_ASSET ? { js: (/^https?:$/.test(location.protocol) ? (assetOrigin() || location.origin) : '') + LEAFLET_ASSET.js,
                                          css: (/^https?:$/.test(location.protocol) ? (assetOrigin() || location.origin) : '') + LEAFLET_ASSET.css,
                                          jsSri: LEAFLET_ASSET.jsSri, cssSri: LEAFLET_ASSET.cssSri } : null)};
// ★ The origin of the page that opened this one. location.origin here is "null" (about:blank), so it is
//   handed over rather than read.
const OPENER_ORIGIN = ${safe(location.origin)};

/* ★★★ EVERY FIELD IS UNTRUSTED, AND IS CLEANED AGAIN HERE. The opener sanitises the spots before it
 *     sends them (spotsMapPoints), but this page must not rely on that: a message is checked for its
 *     sender, re-cleaned to the same allow-lists, and every value is escaped where it meets
 *     innerHTML or a popup. Off-air text (callsigns, grids) is whatever a transmitter sent. */
function esc(v) {
  return String(v == null ? '' : v).replace(/[&<>"']/g, function (c) {
    return { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c];
  });
}
function okStr(v, re, max) { return String(v == null ? '' : v).replace(re, '').slice(0, max); }
function okNum(v) { const n = Number(v); return isFinite(n) ? n : 0; }
function okColour(v) { return /^#[0-9a-fA-F]{3,8}$/.test(String(v)) ? String(v) : '#aaaaaa'; }
function cleanSpots(list) {
  if (!Array.isArray(list)) return [];
  return list.slice(0, ${mapRows()}).filter(function (s) { return s && typeof s === 'object'; }).map(function (s) {
    const lat = okNum(s.lat), lon = okNum(s.lon);
    return {
      callsign: okStr(s.callsign, /[^A-Za-z0-9/\\-]/g, 16),
      grid: okStr(s.grid, /[^A-Za-z0-9]/g, 8),
      mode: okStr(s.mode, /[^A-Za-z0-9+-]/g, 12),
      fam: okStr(s.fam || s.mode, /[^A-Za-z0-9+-]/g, 12),
      band: okStr(s.band, /[^A-Za-z0-9]/g, 8),
      snr: okNum(s.snr), frequency: okNum(s.frequency), timestamp: okNum(s.timestamp),
      lat: Math.max(-90, Math.min(90, lat)), lon: Math.max(-540, Math.min(540, lon)),
      country: okStr(s.country, /[<>&"'\`]/g, 40),
      km: s.km == null ? null : Math.round(okNum(s.km)),
      colour: okColour(s.colour),
      letter: okStr(s.letter, /[^A-Za-z0-9?]/g, 1),
      ink: okColour(s.ink),
    };
  });
}
live = cleanSpots(live);

/* ★★ beta90 THE STORED STATIONS (vibe_station_store.h /vibeserver/stations.json): one entry per call over the window,
 *  cleaned to the same allow-lists as a live spot. A station heard without a grid (CW, PSK, RTTY — no locator on air)
 *  has no place on the map: it is counted ("heard without a locator"), never placed at a guessed spot. */
function cleanStations(list) {
  if (!Array.isArray(list)) return [];
  const out = [];
  for (const s of list.slice(0, ${mapRows()})) {
    if (!s || typeof s !== 'object') continue;
    const callsign = okStr(s.call, /[^A-Za-z0-9/\-]/g, 16);
    if (!callsign) continue;
    const mode = okStr(s.mode, /[^A-Za-z0-9+-]/g, 12);
    const st = styleOf(mode);
    const placed = s.lat != null && s.lon != null && isFinite(Number(s.lat)) && isFinite(Number(s.lon));
    out.push({
      callsign: callsign, grid: okStr(s.grid, /[^A-Za-z0-9]/g, 8), mode: mode, fam: famOf(mode),
      band: okStr(s.band, /[^A-Za-z0-9]/g, 8), snr: okNum(s.snr), frequency: okNum(s.freq), timestamp: okNum(s.last) * 1000,
      first: okNum(s.first) * 1000, count: Math.max(0, Math.round(okNum(s.count))), src: okNum(s.src),
      modes: Array.isArray(s.modes) ? s.modes.slice(0, 8).map((m) => okStr(m, /[^A-Za-z0-9+-]/g, 12)) : [],
      bands: Array.isArray(s.bands) ? s.bands.slice(0, 8).map((m) => okStr(m, /[^A-Za-z0-9]/g, 8)) : [],
      lat: placed ? Math.max(-90, Math.min(90, okNum(s.lat))) : null, lon: placed ? Math.max(-180, Math.min(180, okNum(s.lon))) : null,
      country: okStr(s.country, /[<>&"'\`]/g, 40), km: s.km == null ? null : Math.round(okNum(s.km)),
      colour: okColour(st.colour), letter: okStr(st.letter, /[^A-Za-z0-9?]/g, 1), ink: okColour(st.ink), stored: true,
      radios: Array.isArray(s.radios) ? s.radios.slice(0, 8).map(String).filter((x) => RID.test(x)) : [],   // ★ beta92
    });
  }
  return out;
}
/** ★★★ 12-18 THE WINDOW WITH ITS DATES (Stuart: Mac Ha, in Vietnam, read the 24H filter beside a UTC clock with no date
 *  as "from that minute to that minute"): " · since Thu 17 Dec 04:20 UTC" — the window's start, always with its day. */
function winSinceWords() {
  const nowMs = srvNow ? srvNow * 1000 : Date.now();
  const startMs = sess ? (t0 > 0 ? t0 * 1000 : 0) : winSec() ? nowMs - winSec() * 1000 : 0;
  if (!startMs) return '';
  const d = new Date(startMs);
  const DAY = ['Sun', 'Mon', 'Tue', 'Wed', 'Thu', 'Fri', 'Sat'], MON = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'];
  return ' \u00b7 since ' + DAY[d.getUTCDay()] + ' ' + d.getUTCDate() + ' ' + MON[d.getUTCMonth()] + ' ' + d.toISOString().slice(11, 16) + ' UTC';
}
function winSec() { return win === '1h' ? 3600 : win === '24h' ? 86400 : win === '7d' ? 8 * 86400 : win === '30d' ? 31 * 86400 : 0; }
/* ★★★ b97 BAND and MODE (MAP CONTROLS): this viewer's own filter of the spots, remembered in this browser */
const FILT_KEY = 'vibesdr.digiMapFilter';
let bandOff = new Set(), modeOff = new Set(), FACETS = { bands: [], modes: [] };
try { const f = JSON.parse(localStorage.getItem(FILT_KEY) || '{}') || {}; bandOff = new Set(Array.isArray(f.bandOff) ? f.bandOff : []); modeOff = new Set(Array.isArray(f.modeOff) ? f.modeOff : []); } catch (e) { /* private window */ }
function filtSave() { try { localStorage.setItem(FILT_KEY, JSON.stringify({ bandOff: Array.from(bandOff), modeOff: Array.from(modeOff) })); } catch (e) { /* private window */ } }
/** The bands and modes the window holds (before the filter), most heard first — the BAND and MODE chips. */
function facetsOf(all) {
  const b = new Map(), m = new Map();
  for (const s of all) { const bk = s.band || '?', mk = s.fam || s.mode || '?'; b.set(bk, (b.get(bk) || 0) + 1); m.set(mk, (m.get(mk) || 0) + 1); }
  const order = (mp) => Array.from(mp).sort((x, y) => y[1] - x[1] || String(x[0]).localeCompare(String(y[0])));
  return { bands: order(b), modes: order(m) };
}
/* ★★★ 11-30 the ALL chip at the head of the BAND and MODE rows: pressed while every chip of its row is on (pressing it turns
 *  them all off); otherwise pressing it turns them all on — one press, never one chip at a time */
function allOn(facets, off) { return facets.every((x) => !off.has(x[0])); }
function allFlip(facets, off) {
  if (allOn(facets, off)) for (const x of facets) off.add(x[0]);
  else off.clear();
}
function filtOk(s) { return !bandOff.has(s.band || '?') && !modeOff.has(s.fam || s.mode || '?'); }
/* ★ STORED + LIVE, each station once: the newer report wins the marker (its mode, band, SNR, time); a stored station
 *  keeps its count and its modes. Live spots are this page's own, all recent, and honour the window too. */
function mergeSpots() {
  const by = new Map();
  const nowMs = srvNow ? srvNow * 1000 : Date.now();
  const w = sess ? 0 : winSec();
  // ★ beta96 stage 7 the window holds for a stored station between polls too (the server answers for the window; a station
  //   that ages out of a sliding window leaves at once, as APRS, MESH and BEACONS do — amKeep)
  for (const s of stored.values()) if (radioOk(s) && scopeR(s.radios) && (sess ? sessOk((s.first || s.timestamp || 0) / 1000 - srvSkew) : amKeep((nowMs - (s.timestamp || 0)) / 1000, win))) by.set(s.callsign, s);   // ★ beta92 the radio filter (a view); ★★★ beta96 the scope
  for (const s of live) {
    const fs0 = firstAt('spot:' + s.callsign, null);   // ★ observed always (THIS SESSION picked later knows what came before)
    if (sess ? !sessOk(fs0) : (w && s.timestamp && s.timestamp < nowMs - w * 1000)) continue;
    const o = by.get(s.callsign);
    if (!o) { by.set(s.callsign, s); continue; }
    if ((s.timestamp || 0) >= (o.timestamp || 0)) {
      const m = Object.assign({}, o, s, { count: o.count, modes: o.modes, bands: o.bands, stored: true });
      if (m.modes && m.modes.indexOf(s.mode) < 0 && m.modes.length < 8) m.modes = m.modes.concat([s.mode]);
      by.set(s.callsign, m);
    }
  }
  const all = Array.from(by.values());
  FACETS = facetsOf(all);   // ★★★ b97 BAND and MODE in MAP CONTROLS: a view filter, this viewer's own
  noLoc = all.filter((s) => (s.lat == null || s.lon == null) && filtOk(s));
  unplaced = noLoc.length;
  spots = all.filter((s) => s.lat != null && s.lon != null && filtOk(s));
  for (const s of spots) { const q = placeIn(s); s.plat = q[0]; s.plon = q[1]; }
}
/* ★★ SPREAD ACROSS THE SQUARE, NOT STACKED ON ITS CENTRE (Stuart 2026-11-22: "our map seems rather too neat and
 *  gridlike compared to what we send to pskr"). FT8/FT4/JS8 send a 4-character locator — a square 2° of longitude by 1°
 *  of latitude, ~140 × 110 km here — so every station in IO91 landed on ONE point and Europe drew as a lattice of
 *  stacked markers. Each is now drawn at a point INSIDE its own square, fixed by its callsign (the same call is always
 *  in the same place, a reload does not shuffle the map), never outside it: the square is all the station told us, and
 *  the popup still names it. A 6-character locator (WSPR, some JS8) is already ~9 × 5 km and is drawn where it says.
 *  Distances, bearings and the stats stay on the square's centre — only the marker moves. */
function placeIn(s) {
  const g = String(s.grid || '');
  if (g.length !== 4) return [s.lat, s.lon];
  let h = 2166136261;
  const c = String(s.callsign || '');
  for (let i = 0; i < c.length; i++) { h ^= c.charCodeAt(i); h = Math.imul(h, 16777619) >>> 0; }
  const u = (h & 0xffff) / 65536, v = (h >>> 16) / 65536;
  return [s.lat + (v - 0.5) * 0.9, s.lon + (u - 0.5) * 1.8];   // inside the 1° × 2° square, a 5 % margin each side
}
mergeSpots();

/* ★★ APRS (the box's stations, pushed by the opener) — cleaned again here, every field. The symbol is our own SVG
 *  (tracks.ts aprsIcon); anything else in its place is dropped for the plain marker. */
function okSvg(v) {
  const x = String(v == null ? '' : v);
  return x.length < 4000 && /^<svg [^]*<\\/svg>$/.test(x) && !/<script|<foreignObject|\\son\\w+\\s*=|javascript:|href\\s*=/i.test(x) ? x : '';
}
function cleanAprs(list) {
  if (!Array.isArray(list)) return [];
  return list.slice(0, ${mapRows()}).filter((a) => a && typeof a === 'object' && isFinite(Number(a.lat)) && isFinite(Number(a.lon))).map((a) => ({
    key: okStr(a.key, /[<>&"'\`]/g, 40), call: okStr(a.call, /[<>&"'\`]/g, 40),
    lat: Math.max(-90, Math.min(90, okNum(a.lat))), lon: Math.max(-180, Math.min(180, okNum(a.lon))), age: okNum(a.age),
    kind: okStr(a.kind, /[^A-Za-z0-9 -]/g, 16), symName: okStr(a.symName, /[<>&"'\`]/g, 40),
    comment: okStr(a.comment, /[<>&"'\`]/g, 120), status: okStr(a.status, /[<>&"'\`]/g, 120), wx: okStr(a.wx, /[<>&"'\`]/g, 120),
    km: a.km == null ? null : Math.round(okNum(a.km)), speed: a.speed == null ? null : okNum(a.speed),
    course: a.course == null ? null : okNum(a.course), alt: a.alt == null ? null : okNum(a.alt), svg: okSvg(a.svg), count: Math.max(0, okNum(a.count)),
    trail: Array.isArray(a.trail) ? a.trail.slice(-200).filter((p) => Array.isArray(p) && isFinite(Number(p[0])) && isFinite(Number(p[1])))
      .map((p) => [Math.max(-90, Math.min(90, Number(p[0]))), Math.max(-180, Math.min(180, Number(p[1])))]) : [],
    // ★★ b101 where it was heard ("HF 10147.6 kHz · via F1ZXR-3"), remembered or live, and by which radios
    band: okStr(a.band, /[<>&"'\`]/g, 24), heard: okStr(a.heard, /[<>&"'\`]/g, 80), stored: a.stored === true,
    radios: Array.isArray(a.radios) ? a.radios.slice(0, 8).map(String).filter((x) => RID.test(x)) : [],
  }));
}
aprs = cleanAprs(aprs);
/* ★ A caller's OVERLAY (digiMap.ts DigiMapOverlay — the satellite client's pass): numbers and short labels only. */
function cleanOverlay(o) {
  if (!o || typeof o !== 'object') return null;
  const ll = (p) => (Array.isArray(p) && isFinite(Number(p[0])) && isFinite(Number(p[1])) ? [Math.max(-90, Math.min(90, Number(p[0]))), Math.max(-540, Math.min(540, Number(p[1])))] : null);
  const lines = Array.isArray(o.lines) ? o.lines.slice(0, 16).map((l) => (Array.isArray(l) ? l.slice(0, 2000).map(ll).filter(Boolean) : [])).filter((l) => l.length >= 2) : [];
  const circles = Array.isArray(o.circles) ? o.circles.slice(0, 16).filter((c) => c && isFinite(Number(c.lat)) && isFinite(Number(c.lon)) && isFinite(Number(c.km)))
    .map((c) => ({ lat: Number(c.lat), lon: Number(c.lon), km: Math.max(0, Math.min(20000, Number(c.km))) })) : [];
  const points = Array.isArray(o.points) ? o.points.slice(0, 500).filter((p) => p && isFinite(Number(p.lat)) && isFinite(Number(p.lon)))
    .map((p) => ({ lat: Number(p.lat), lon: Number(p.lon), label: okStr(p.label, /[<>&"'\`]/g, 32) })) : [];
  if (!lines.length && !circles.length && !points.length) return null;
  return { label: okStr(o.label, /[<>&"'\`]/g, 24) || 'OVERLAY', lines: lines, circles: circles, points: points,
           colour: /^#[0-9a-fA-F]{3}([0-9a-fA-F]{3})?$/.test(String(o.colour || '')) ? String(o.colour) : '#88CCEE' };
}
overlay = cleanOverlay(overlay);

/* ★★ THE STORE, POLLED WHILE THIS WINDOW IS OPEN: the whole window on opening and on a window change, then every 15 s
 *  only the calls heard since (?since=), merged in — so the map keeps up with background decoding and every listener,
 *  not just this page. An older server (no store) answers 404: no window control, this page's live spots only. */
let polling = false, pollT = null;
async function fetchStations(full) {
  if (!SRV || polling) return;
  polling = true;
  try {
    const q = (SRV.indexOf('?') >= 0 ? '&' : '?') + 'window=' + encodeURIComponent(fwin()) + (!full && srvNow ? '&since=' + (srvNow - 30) : '');
    const r = await fetch(SRV + q, { cache: 'no-store' });
    if (!r.ok) { if (full) { srvOk = false; stored = new Map(); } return; }
    const j = await r.json();
    if (!j || j.off) { srvOk = false; stored = new Map(); return; }
    srvOk = true;
    if (full) stored = new Map();
    for (const s of cleanStations(j.stations)) stored.set(s.callsign, s);
    srvNow = okNum(j.now) || Math.round(Date.now() / 1000);
    srvSkew = srvNow - Date.now() / 1000;   // ★ beta96 the store's clock onto ours (THIS SESSION)
    if (j.decodesToday != null) decodesToday = Math.max(0, Math.round(okNum(j.decodesToday)));
    notKeptToday = Math.max(0, Math.round(okNum(j.notKeptToday)));
    falseToday = Math.max(0, Math.round(okNum(j.falseToday)));   // ★ beta92: false decodes the server set aside (DIGI-MAP-FILTER.md)
    spotsSent = Math.max(0, Math.round(okNum(j.spotsSent)));     // ★ beta92: reports sent to PSK Reporter over the window
    if (full) { srvTotal = Math.max(0, Math.round(okNum(j.total))); srvTrunc = okNum(j.truncated) > 0; }
    // ★ beta92 the radios the window holds (every answer carries them for the whole window); a pick gone → all
    radios = cleanRadios(j.radios);
    if (radioPick && !(radios && radios.some((r) => r.id === radioPick))) radioPick = '';
    // ★ a live poll: the ones that aged out of a sliding window go
    const w = sess ? 0 : winSec();
    if (w) for (const [k, s] of stored) if (s.timestamp < (srvNow - w) * 1000) stored.delete(k);
  } catch (e) { /* a dropped poll: the next one catches up */ }
  finally { polling = false; mergeSpots(); paintChrome(); render(); }
}
function schedulePoll() {
  clearTimeout(pollT);
  pollT = setTimeout(() => { if (document.visibilityState === 'visible') fetchStations(false).then(schedulePoll); else schedulePoll(); }, 15000);
}
/* ★★★ b97 THE CHROME IS THE MAP CARD SYSTEM (window.VibeMapChrome — mapChrome.ts, docs/v12/MAP-CONTROL-CARDS.md):
 *   LAYERS        SPOTS · APRS · MESH · BEACONS (and a caller's overlay), each with its count; LIVE on what this radio decodes
 *   MAP CONTROLS  TIME (1 H … ALL, THIS SESSION), then ours: SOURCES (other radios), RADIO, BAND, MODE, the clock; AUTO / FIT;
 *                 the KEY
 *   LIST          the stations, in tabs (SPOTS · APRS · MESH · BEACONS), latest or nearest first
 *   STATS         the summary, each mode's newest and furthest, the furthest per band, range and bearing, countries, totals
 *   RATE          stations a minute THIS radio decodes, by mode; the others (background decoding, other radios) in its card
 *  A layer key only for a layer that has something (or that the map was opened on — never a dead key); the time window only
 *  where this server keeps stations. ✕ closes this window. No TUNE, no CHAT, no waterfall: nothing here moves the radio. */
let MC = null;
function paintChrome() {
  if (!MC) return;
  let have = [];
  const n = amCounts();
  if (n.spots || srvOk || liveLayer === 'spots' || openedOn === 'spots') have.push(['spots', 'SPOTS']);
  if (n.aprs || liveLayer === 'aprs' || openedOn === 'aprs') have.push(['aprs', 'APRS']);
  if (n.mesh || liveLayer === 'mesh' || openedOn === 'mesh') have.push(['mesh', 'MESH']);
  if (n.beacons || liveLayer === 'beacons' || openedOn === 'beacons') have.push(['beacons', 'BEACONS']);
  have = have.filter((h) => h[0] === liveLayer).concat(have.filter((h) => h[0] !== liveLayer));
  if (overlay) have.push(['overlay', overlay.label]);
  const WORDS = { spots: 'Digital spots: stations heard with a locator (FT8, FT4, WSPR, JS8 …)', aprs: 'APRS stations with a position', mesh: 'MeshCore and Meshtastic nodes', beacons: 'NCDXF beacons heard' };
  // ★★★ beta96 SHOW (Stuart 11-26): this viewer's own filter — nothing here tunes the radio (a spot is a station heard)
  // ★ one layer alone (the spots) draws no LAYERS chip — never a dead key (AGENTS.md)
  const many = have.length >= 2 || !!(have[0] && have[0][0] !== 'spots');
  if (many !== paintChrome.many) { paintChrome.many = many; MC.chips({ layers: many }); }
  MC.layers(many ? have.map((h) => ({ id: h[0], label: h[1], words: WORDS[h[0]] || h[1], live: h[0] === liveLayer,
    n: h[0] === 'overlay' ? undefined : (n[h[0]] || 0), colour: h[0] === 'overlay' ? overlay.colour : AM_DOT[h[0]], glyph: h[0] === 'beacons' ? 'beacon' : 'dot' })) : [],
    Object.fromEntries(have.map((h) => [h[0], !!show[h[0]]])), (id, on) => { show[id] = on; paintChrome(); render(); });
  // ★ TIME (MAP CONTROLS): the store's windows, and THIS SESSION on a map over a radio (beta96) — every layer follows it
  const wOn = srvOk || aprs.length || mesh.length || beacons.length;
  MC.ranges(wOn ? WINDOWS.map((w) => ({ id: w.id, label: w.label, words: w.words })).concat(ON_RADIO ? [{ id: 'session', label: 'THIS SESSION', words: SESSION_WORDS }] : []) : [],
    sess ? 'session' : win, pickWindow, 'Show what was heard in…');
  ctlSync();
}
function pickWindow(id) {
  if (id === 'session') { if (sess) return; sess = true; mergeSpots(); paintChrome(); render(); fetchStations(true); return; }
  if (id === win && !sess) return;
  sess = false;
  win = id;
  try { if (window.opener) window.opener.postMessage({ type: 'vibesdr-digimap-window', window: win }, OPENER_ORIGIN); } catch (e) { /* the opener went */ }
  amapPost({ type: 'vibesdr-digimap-window', window: win });   // ★★★ 11-30 the radio tabs, over the channel (this map's own tab)
  paintChrome();
  render();   // ★ beta96 APRS, MESH and BEACONS follow at once (they are this page's); the spots when the store answers
  fetchStations(true);
}
/** Our section of MAP CONTROLS: SOURCES (other radios on this server), RADIO, BAND, MODE (the spots' own filters), the clock. */
let ctlSig = '';
function ctlSync() {
  const host = MC.controls();
  const offered = othersOffered();
  const rOn = srvOk && show.spots && !!radios && !(offered && !others);
  const sig = JSON.stringify([offered, others, rOn && radios, radioPick, FACETS.bands.map((x) => x[0]), FACETS.modes.map((x) => x[0]), Array.from(bandOff), Array.from(modeOff), sess]);
  if (sig !== ctlSig) {
    ctlSig = sig;
    const chip = (attr, id, label, on, title) => '<button type="button" class="btn chip" ' + attr + '="' + esc(id) + '" aria-pressed="' + (on ? 'true' : 'false') + '"' + (title ? ' title="' + esc(title) + '"' : '') + '>' + esc(label) + '<span class="n"></span></button>';
    const notes = [];
    if (offered && !others) notes.push('Only this radio’s own decodes');
    if (sess) notes.push('Only what was first heard since ' + new Date(t0 * 1000).toISOString().slice(11, 16) + ' UTC (this session)');
    host.innerHTML = (offered ? '<div class="sh">SOURCES</div><div class="amSel" data-navrow>' + chip('data-others', '1', OTHERS_LABEL, others, OTHERS_WORDS) + '</div>' : '')
      + (rOn ? '<div class="sh" style="margin-top:8px">RADIO</div><div class="amSel" data-navrow role="group" aria-label="Radio">' + chip('data-radio', '', 'ALL RADIOS', !radioPick, 'Every radio on this server')
        + radios.map((r) => chip('data-radio', r.id, r.name + (r.n != null ? ' · ' + r.n : ''), r.id === radioPick, 'Only the stations ' + r.name + ' heard')).join('') + '</div>' : '')
      + (FACETS.bands.length > 1 || bandOff.size ? '<div class="sh" style="margin-top:8px">BAND</div><div class="amSel" data-navrow role="group" aria-label="Bands">'
        + chip('data-band-all', '1', 'ALL', allOn(FACETS.bands, bandOff), allOn(FACETS.bands, bandOff) ? 'Turn every band off' : 'Turn every band on')
        + FACETS.bands.map((x) => chip('data-band', x[0], x[0], !bandOff.has(x[0]), x[1] + ' station' + (x[1] === 1 ? '' : 's') + ' on ' + x[0])).join('') + '</div>' : '')
      + (FACETS.modes.length > 1 || modeOff.size ? '<div class="sh" style="margin-top:8px">MODE</div><div class="amSel" data-navrow role="group" aria-label="Modes">'
        + chip('data-mode-all', '1', 'ALL', allOn(FACETS.modes, modeOff), allOn(FACETS.modes, modeOff) ? 'Turn every mode off' : 'Turn every mode on')
        + FACETS.modes.map((x) => chip('data-mode', x[0], x[0], !modeOff.has(x[0]), x[1] + ' station' + (x[1] === 1 ? '' : 's') + ' in ' + x[0])).join('') + '</div>' : '')
      + '<div class="amNote">' + esc(notes.join(' · ')) + '</div><div class="amClock" id="amClock"></div>';
    tick();
  }
  const bn = new Map(FACETS.bands), mn = new Map(FACETS.modes);
  for (const b of host.querySelectorAll('[data-band] .n')) { const v = String(bn.get(b.parentElement.dataset.band) || 0); if (b.textContent !== v) b.textContent = v; }
  for (const b of host.querySelectorAll('[data-mode] .n')) { const v = String(mn.get(b.parentElement.dataset.mode) || 0); if (b.textContent !== v) b.textContent = v; }
}
function ctlWire() {
  MC.controls().addEventListener('click', (e) => {
    const t = e.target.closest('button'); if (!t) return;
    if (t.dataset.others) {
      others = !others;
      try { if (others) localStorage.removeItem(OTHERS_KEY); else localStorage.setItem(OTHERS_KEY, '0'); } catch (e2) { /* private window */ }
      if (!others) radioPick = '';
    } else if (t.dataset.radio !== undefined) { if ((t.dataset.radio || '') === radioPick) return; radioPick = t.dataset.radio || ''; }
    else if (t.dataset.bandAll !== undefined) { allFlip(FACETS.bands, bandOff); filtSave(); refitWanted = true; }
    else if (t.dataset.modeAll !== undefined) { allFlip(FACETS.modes, modeOff); filtSave(); refitWanted = true; }
    else if (t.dataset.band !== undefined) { const b = t.dataset.band; if (bandOff.has(b)) bandOff.delete(b); else bandOff.add(b); filtSave(); refitWanted = true; }
    else if (t.dataset.mode !== undefined) { const m = t.dataset.mode; if (modeOff.has(m)) modeOff.delete(m); else modeOff.add(m); filtSave(); refitWanted = true; }
    else return;
    mergeSpots(); paintChrome(); render();
  });
}
/* ★★★ b101 THE MESSAGES TAB (Stuart 11-30: "save the ft8 etc messages and view them in the list on the map with the expand
 *  and explain buttons" — docs/v12/DIGI-MSGS.md). Every FT8 / FT4 / WSPR / JS8 / Q65 / FST4 / JTTY / PSK … decode this server
 *  made, from its log (/vibeserver/digimsgs.json, 24 h, RAM + disk), by window.VibeDigiMsgs (digiMsgsStandalone.ts — the AIR &
 *  SEA map's MESSAGES logic and the decoder box's EXPAND / EXPLAIN, bundled, never a copy): the newest page on open, what is new
 *  every 5 s (never faster), an older page from the list's last page; a STATION chosen (its SPOTS row, its popup's MESSAGES)
 *  → its own messages from the server (what it sent and what was sent to it); a message tapped → its station on the map.
 *  This server's own HTTP (MSG_URL — the stations' host), never the Worker; nothing while this window is hidden. An older
 *  server (no log): no tab. */
const DM = window.VibeDigiMsgs || null;
const MSG_URL = ${safe(c.msgUrl || '')};
const DM_CEIL = DM ? DM.ceiling() : 0;
const DM_EXPAND_KEY = 'vibesdr.digiMsgsExpand', DM_EXPLAIN_KEY = 'vibe.cwPlain';   // ★ EXPLAIN is the decoder box's own setting (one key)
let dmExpand = false, dmExplain = false, msgKey = '';
try { dmExpand = localStorage.getItem(DM_EXPAND_KEY) === '1'; dmExplain = localStorage.getItem(DM_EXPLAIN_KEY) === '1'; } catch (e) { /* private window */ }
if (dmExplain) dmExpand = true;   // ★ the box's rule: EXPLAIN reads the expanded rows
const DMF = DM && MSG_URL ? new DM.DigiLogFollower({
  fetchJson: (q) => {
    const url = MSG_URL + (MSG_URL.indexOf('?') >= 0 ? '&' : '?') + q.slice(q.indexOf('?') + 1);
    return fetch(url, { cache: 'no-store' }).then((r) => (r.ok ? r.json().then((j) => ({ ok: true, status: r.status, json: j })) : { ok: false, status: r.status, json: null }));
  },
  ceiling: DM_CEIL,
  wanted: () => document.visibilityState === 'visible',
  onChange: () => { listSync(); },
}) : null;
function dmWindow() { return DM.digiMsgWindowS(win, Date.now() / 1000, sess ? t0 : null); }
let dmTimer = null;
function dmStart() {
  if (!DMF || dmTimer) return;
  DMF.setWindow(dmWindow()); DMF.tick();
  dmTimer = setInterval(() => { DMF.setWindow(dmWindow()); DMF.tick(); }, 5000);   // ★ the follower floors it too (AV_MSGS_POLL_MS)
}
/** The station the MESSAGES are filtered to ('' = every message): the server's key= (its call). */
function msgPick(call) { msgKey = String(call || '').toUpperCase(); if (DMF) DMF.setKey(msgKey); }
/** A station's popup's MESSAGES: its messages, the LIST open on them. */
function msgOpen(call) { msgPick(call); tabPick = 'messages'; MC.card('list', true); listSync(); }
document.addEventListener('click', (e) => { const a = e.target && e.target.closest ? e.target.closest('[data-dmcall]') : null; if (!a) return; e.preventDefault(); msgOpen(a.getAttribute('data-dmcall')); });
/** Held messages that name the station (the server's own rule — vibe_digi_msglog.h keys — for what is held before it answers). */
function dmHas(m, k) {
  const g = String(m.grid || '').toUpperCase();
  return m.call === k || g === k || g.slice(0, 4) === k || (' ' + String(m.msg || '').toUpperCase().replace(/[<>]/g, '') + ' ').indexOf(' ' + k + ' ') >= 0;
}
/** What the tab shows: the list (the window, the station, the BAND / MODE chips), its words and its count. */
function dmView() {
  const nowS = Date.now() / 1000, w = dmWindow();
  const st = DMF.shown(), useKey = st !== DMF.all;
  let list = DM.avMsgInWindow(st.msgs, w, nowS);
  if (msgKey && !useKey) list = list.filter((m) => dmHas(m, msgKey));
  const filt = bandOff.size > 0 || modeOff.size > 0;
  if (filt) list = list.filter((m) => !bandOff.has(m.band || '?') && !modeOff.has(famOf(m.mode) || '?'));
  const words = DM.avMsgLabel({ windowS: w, held: useKey ? list.length : DMF.all.msgs.length, total: st.total, capped: DMF.all.capped, log: true,
    session: sess, v2: DMF.all.v2, ceiling: DM_CEIL, coverS: DMF.all.spaceTrim && DMF.all.from ? nowS - DMF.all.from : null });
  const count = filt ? list.length : (DMF.all.v2 && (!msgKey || useKey) ? DM.avLogCount(st, list.length) : list.length);
  return { list: list, words: words, count: count, st: st, filt: filt };
}
function dmKeyPress(id) {
  if (id === 'live') { liveFlip(); return; }
  if (id === 'expand') { dmExpand = !dmExpand; try { localStorage.setItem(DM_EXPAND_KEY, dmExpand ? '1' : '0'); } catch (e) { /* private */ } }
  else if (id === 'explain') {
    dmExplain = !dmExplain;
    if (dmExplain) dmExpand = true;
    try { localStorage.setItem(DM_EXPLAIN_KEY, dmExplain ? '1' : '0'); } catch (e) { /* private */ }
    // ★ one setting: the decoder box in the page that opened this window follows at once (main.ts 'vibe:cwplain')
    try { if (window.opener) window.opener.dispatchEvent(new window.opener.CustomEvent('vibe:cwplain', { detail: dmExplain })); } catch (e) { /* the opener went */ }
    amapPost({ type: 'vibesdr-cwplain', on: dmExplain });   // ★★★ 11-30 …and the radio tabs (this map's own tab: no opener)
  } else return;
  listSync();
}
// ★ …and the box's EXPLAIN pressed there reaches here (the storage event of the same origin)
addEventListener('storage', (e) => { if (e.key !== DM_EXPLAIN_KEY) return; dmExplain = e.newValue === '1'; if (dmExplain) dmExpand = true; listSync(); });

/* ★★★ 11-30 LIVE — a key in the list's bottom bar, beside the sort (Stuart: the list box switches, like a live view, to the
 *  CW / RTTY SKIMMER VIEW): every signal this server's background CW and RTTY skimmers are decoding now, unconfirmed ones (no
 *  call yet) included — window.VibeDigiMsgs SkimLivePoller / skimRowHtml (web/client/src/skimLive.ts, the decoder box's
 *  row pieces). The map and the other tabs stay CONFIRMED spots only. GET skimlive.json beside digimsgs.json (this server's
 *  own HTTP) every 2 s, never faster, only while LIVE is on and this window is shown. Offered once the server answers it (an
 *  older server: no key — AGENTS.md). Remembered per viewer. */
const SKIM_URL = DM && MSG_URL ? DM.skimLiveUrl(MSG_URL) : '';
const LIVE_KEY = 'vibesdr.digiMapLive';
var liveOn = false;
try { liveOn = localStorage.getItem(LIVE_KEY) === '1'; } catch (e) { /* private window */ }
var SKP = SKIM_URL ? new DM.SkimLivePoller({   // ★ var: listSync may run before this line (it reads SKP && …)
  url: SKIM_URL,
  fetchJson: (u) => fetch(u, { cache: 'no-store' }).then((r) => (r.ok ? r.json().then((j) => ({ ok: true, status: r.status, json: j })) : { ok: false, status: r.status, json: null })),
  wanted: () => liveOn && document.visibilityState === 'visible',
  onChange: () => { liveSync(); listSync(); },
}) : null;
let liveProbed = false;
/** The poll to the key's state: running while LIVE is on (and the server answers it); one ask to learn whether it does. */
function liveSync() {
  if (!SKP) return;
  if (liveOn && SKP.ok !== false) SKP.start(); else SKP.stop();
  if (!liveOn && !liveProbed) { liveProbed = true; SKP.tick(true); }
}
function liveFlip() {
  liveOn = !liveOn;
  try { localStorage.setItem(LIVE_KEY, liveOn ? '1' : '0'); } catch (e) { /* private window */ }
  liveSync(); listSync();
}
document.addEventListener('visibilitychange', () => { if (SKP && liveOn && document.visibilityState === 'visible') SKP.tick(); });
function liveView(keys) {
  const rows = SKP.rows, nowMs = Date.now();
  MC.listTabs([], 'live', () => {});
  MC.listKeys(keys.concat([{ id: 'explain', label: dmExplain ? 'RAW' : 'EXPLAIN', on: dmExplain, title: dmExplain ? 'Show the CW and RTTY as sent' : 'Explain the CW and RTTY in plain English (press again for the text as sent)' }]), dmKeyPress);
  MC.filter('', () => {});
  const act = rows.filter((r) => r.sig.active).length, unc = rows.filter((r) => !r.sig.call).length;
  MC.list({ items: [], count: rows.length, rx: me,
    rows: rows.length ? { keys: rows.map((r) => r.key), html: (i) => DM.skimRowHtml(rows[i], { explain: dmExplain, plain: DM.plainEnglish, now: nowMs }), noun: 'signals', total: rows.length, ctx: 'live' } : undefined,
    rowsHtml: rows.length ? undefined : '<div class="trkRow" style="cursor:default"><span class="id"><small>' + esc(SKP.ok === null ? 'Asking the server for its skimmers\u2019 signals\u2026'
      : 'No CW or RTTY signal is being decoded right now \u2014 the background skimmers list each one here as soon as it is heard.') + '</small></span></div>',
    status: 'LIVE \u00b7 ' + rows.length.toLocaleString('en-GB') + ' CW / RTTY signal' + (rows.length === 1 ? '' : 's') + ' (' + act + ' heard now' + (unc ? ', ' + unc + ' not yet confirmed' : '') + ')' });
  MC.listSort(null, () => {}, 'signals');
}

/* ★★★ 11-30 A STATION's CARD (Stuart: "clicking a row in the SPOTS list should open a DETAIL CARD, the way the AIR & SEA map
 *  does for an aircraft"): its details (call, country, locator, distance + bearing, bands, modes, SNR, last heard, how heard)
 *  and its messages — the MESSAGES rows (EXPAND / EXPLAIN as set, CW / RTTY overs too), newest first. In the track layer's
 *  card frame through the chrome (MC.itemCard: the same frame, place and rules as a ship's or a node's card; a phone shows
 *  one card at a time). A SPOTS row and a MESSAGES row (and a LIVE row with a call) open it; the map still centres on it.
 *  Its messages are the station's own day from the server once its SPOTS row chose it (msgPick → DMF's key=, the one
 *  floored follower — never a second poll), else the ones held that name it, with the way to its whole day. */
let cardCall = '';
const CARD_ROWS = 50;
function stationOf(call) { return spots.find((x) => x.callsign === call) || stored.get(call) || live.find((x) => x.callsign === call) || null; }
function stationCardHtml(call) {
  const s = stationOf(call), nowMs = srvNow ? srvNow * 1000 : Date.now();
  const st = s && STYLE[s.fam || s.mode] ? STYLE[s.fam || s.mode] : null;
  const col = s && s.colour ? s.colour : st ? st.colour : '#9fb0c2';
  const country = (s && s.country) || (DM ? DM.countryOf(call) : '') || '';
  const L = [];
  const line = (t, d) => { if (t) L.push('<div class="stL' + (d ? ' d' : '') + '">' + esc(t) + '</div>'); };
  line(country);
  if (s) {
    const brg = me && s.lat != null && DM ? Math.round(DM.bearingDeg(me, { lat: s.lat, lon: s.lon })) : null;
    line([s.grid, s.km != null ? Number(s.km).toLocaleString('en-GB') + ' km' : '', brg != null ? brg + '\u00b0' : ''].filter(Boolean).join(' \u00b7 '));
    line([s.mode, s.band, s.snr != null ? (s.snr > 0 ? '+' : '') + s.snr + ' dB' : '', s.frequency ? (s.frequency / 1e6).toFixed(4) + ' MHz' : ''].filter(Boolean).join(' \u00b7 '));
    if ((s.bands && s.bands.length > 1) || (s.modes && s.modes.length > 1)) line(['Bands ' + (s.bands || [s.band]).join(' '), 'Modes ' + (s.modes || [s.mode]).join(' ')].join(' \u00b7 '), true);
    line('Last heard ' + fmtSpotTime(s.timestamp) + ' UTC (' + amAgo((nowMs - s.timestamp) / 1000) + ')' + (s.stored && s.count ? ' \u00b7 heard ' + s.count + '\u00d7' : ''), true);
    line([s.stored ? amSrcWords(s.src) : 'Heard by this page\u2019s decoder', heardBy(s)].filter(Boolean).join(' \u00b7 '), true);
  } else line('No locator from it in this window \u2014 not on the map.', true);
  let msgs = '';
  if (DMF && DMF.all.ok === true) {
    const nowS = Date.now() / 1000, w = dmWindow();
    const own = DMF.one && DMF.one.ok && DMF.one.key === call;
    const src = own ? DMF.one.msgs : DMF.all.msgs.filter((m) => dmHas(m, call));
    const list = DM.avMsgInWindow(src, w, nowS);
    const total = own ? Math.max(list.length, DMF.one.total || 0) : list.length;
    const keys = '<button type="button" data-stk="expand" aria-pressed="' + dmExpand + '">' + (dmExpand ? 'COLLAPSE' : 'EXPAND') + '</button>'
      + '<button type="button" data-stk="explain" aria-pressed="' + dmExplain + '">' + (dmExplain ? 'RAW' : 'EXPLAIN') + '</button>';
    msgs = '<div class="stS"><span>MESSAGES \u00b7 ' + total.toLocaleString('en-GB') + '</span><span class="sp"></span>' + (list.length ? keys : '') + '</div>'
      + (list.length ? list.slice(0, CARD_ROWS).map((m) => DM.rowHtml(m, { me: me, expand: dmExpand, explain: dmExplain })).join('')
        : '<div class="stL d">' + esc(own || DMF.one ? 'No messages from or to ' + call + ' in this window.' : 'Fetching its messages\u2026') + '</div>')
      + (list.length > CARD_ROWS || !own ? '<a class="stMore" href="#" data-stmsgs="1">' + esc(own ? 'All ' + total.toLocaleString('en-GB') + ' in the MESSAGES tab \u203a' : 'Its whole day in the MESSAGES tab \u203a') + '</a>' : '');
  }
  return '<div class="stCard"><div class="stH"><i class="sw" style="background:' + (/^#[0-9a-fA-F]{3,8}$/.test(col) ? col : '#9fb0c2') + '"></i><span>' + esc(call) + '</span></div>' + L.join('') + msgs + '</div>';
}
function cardSync() { if (cardCall && MC) cardShow(); }   // ★ its × / BACK / another card clear cardCall (onClose)
function cardShow() {
  const k = cardCall;
  MC.itemCard(k, stationCardHtml(k), {
    aria: k + ' \u2014 station details and messages',
    onFill: (body) => {
      for (const b of body.querySelectorAll('[data-stk]')) b.onclick = () => dmKeyPress(b.getAttribute('data-stk'));
      const a = body.querySelector('[data-stmsgs]'); if (a) a.onclick = (e) => { e.preventDefault(); const c = cardCall; MC.itemCardShut(); msgOpen(c); };
    },
    onClose: () => { if (cardCall === k) cardCall = ''; },
  });
}
function cardOpen(call) {
  if (!call || !MC) return;
  cardCall = call;
  cardShow();
}

/* ── THE LIST: a tab per layer with something in the window (and the live one); latest or nearest first; every row, pages of 100 ── */
let listSort = 'latest';
function listSync() {
  cardSync();   // ★★★ 11-30 an open station card follows (its messages, EXPAND / EXPLAIN)
  const n = amCounts();
  const onMapSpots = n.spots;
  n.spots += noLoc.length;   // ★★★ 12-18 the SPOTS tab counts (and lists) the no-locator stations too
  const tabs = ['spots', 'aprs', 'mesh', 'beacons'].filter((t) => n[t] > 0 || t === liveLayer || t === openedOn);
  // ★★★ b101 MESSAGES beside the stations, wherever this server keeps the log (its first answer came back)
  const dmOn = !!(DMF && DMF.all.ok === true);
  const dv = dmOn ? dmView() : null;
  if (dmOn) { tabs.splice(tabs.indexOf('spots') + 1, 0, 'messages'); n.messages = dv.count; }
  const tab = tabs.indexOf(tabPick) >= 0 ? tabPick : tabs.indexOf(liveLayer) >= 0 ? liveLayer : tabs.indexOf(openedOn) >= 0 ? openedOn : tabs[0] || 'spots';
  const LBL = { spots: 'SPOTS', aprs: 'APRS', mesh: 'MESH', beacons: 'BEACONS', messages: dv ? 'MESSAGES \u00b7 ' + dv.words : 'MESSAGES' };
  const liveKeys = SKP && SKP.ok === true ? [{ id: 'live', label: 'LIVE', on: liveOn, title: liveOn ? 'Back to the lists (confirmed spots)' : 'Every CW and RTTY signal the skimmers are decoding now, unconfirmed ones too' }] : [];
  if (liveOn && liveKeys.length) { liveView(liveKeys); return; }
  MC.listTabs(tabs.length > 1 ? tabs.map((t) => ({ id: t, label: LBL[t], n: n[t] })) : [], tab, (id) => { tabPick = id; listSync(); });
  MC.listKeys(liveKeys.concat(tab === 'messages' ? [
    { id: 'expand', label: dmExpand ? 'COLLAPSE' : 'EXPAND', on: dmExpand, title: dmExpand ? 'One line a message' : 'Show each message\u2019s locator, distance, bearing, exact time, SNR, DT and frequency' },
    { id: 'explain', label: dmExplain ? 'RAW' : 'EXPLAIN', on: dmExplain, title: dmExplain ? 'Show the messages as sent' : 'Explain the messages in plain English (press again for the messages as sent)' },
  ] : []), dmKeyPress);
  MC.filter(tab === 'messages' && msgKey ? 'Messages with ' + msgKey : '', () => { msgPick(''); listSync(); });
  if (tab === 'messages') {
    const msgs = dv.list;
    const endW = DM.avLogEndWords({ drawn: msgs.length, held: msgs.length, st: dv.st, ceiling: DM_CEIL, who: 'a station' });
    MC.list({ items: [], count: dv.count, rx: me,
      rows: msgs.length ? { keys: msgs.map((m) => 'm:' + m.id), html: (i) => DM.rowHtml(msgs[i], { me: me, expand: dmExpand, explain: dmExplain }), noun: 'messages',
        total: Math.max(dv.count, msgs.length), ctx: 'messages|' + msgKey, tail: endW ? '<div class="trkEmpty trkMore">' + esc(endW) + '</div>' : '',
        beyond: !!dv.st.v2 && !!dv.st.more && msgs.length < DM_CEIL, onBeyond: () => DMF.older(), fetching: 'Fetching older messages from the server\u2026' } : undefined,
      rowsHtml: msgs.length ? undefined : '<div class="trkRow" style="cursor:default"><span class="id"><small>' + esc(msgKey ? 'No messages with ' + msgKey + ' in this window.'
        : 'No decodes in this window yet \u2014 every FT8, FT4, WSPR, JS8 \u2026 message this server decodes is kept here for 24 hours.') + '</small></span></div>',
      status: dv.count.toLocaleString('en-GB') + ' message' + (dv.count === 1 ? '' : 's') + (msgKey ? ' with ' + msgKey : '') + (dv.filt ? ' (BAND / MODE filtered)' : '') + winSinceWords() });
    MC.listSort(null, () => {}, 'messages');
    return;
  }
  const nowMs = srvNow ? srvNow * 1000 : Date.now();
  const near = listSort === 'nearest';
  const by = (a, b, ka, kb) => (near ? ((ka == null ? 1e9 : ka) - (kb == null ? 1e9 : kb)) : 0);
  const kmOf = (x) => (x.km != null ? x.km : null);
  /* ★★★ 11-30 EVERY ROW, A PAGE OF 100 DRAWN (src/utils/listPages.ts through the chrome's own pager — the MESSAGES tab's path,
   *  the community map's): the 300-row cap is gone; the chip and the tab say the true total, the page bar is the list's last
   *  line, the order is held off page 1. A row's HTML is made only for the page drawn. */
  let src = [], rowOf = null;
  if (tab === 'spots') {
    src = spots.concat(noLoc).sort((a, b) => by(a, b, kmOf(a), kmOf(b)) || b.timestamp - a.timestamp);
    rowOf = (s) => {
      const off = s.lat == null || s.lon == null;   // ★★★ 12-18 heard without a locator: listed, not drawn
      return { key: s.callsign, colour: s.colour || (STYLE[s.fam || s.mode] || {}).colour, name: s.callsign,
        second: [s.mode, s.band, s.country, off ? 'no locator · not on the map' : s.stored ? amSrcWords(s.src) : 'Heard by this page’s decoder'].filter(Boolean).join(' · '),
        pill: [s.km != null ? s.km + ' km' : '', s.snr != null ? (s.snr > 0 ? '+' : '') + s.snr + ' dB' : ''], age: amAgo((nowMs - s.timestamp) / 1000) };
    };
  } else if (tab === 'aprs') {
    src = aprsIn().slice().sort((a, b) => by(a, b, a.km, b.km) || a.age - b.age);
    rowOf = (a) => ({ key: a.key, colour: '#88CCEE', name: a.call, second: [a.band, a.symName || 'APRS', a.comment].filter(Boolean).join(' · '), pill: [a.km != null ? a.km + ' km' : ''], age: amAgo(a.age) });
  } else if (tab === 'mesh') {
    src = meshIn().slice().sort((a, b) => by(a, b, parseFloat(a.dist) || null, parseFloat(b.dist) || null) || a.age - b.age);
    rowOf = (x) => ({ key: x.key, colour: AM_MESH_COL[x.net] || '#67ea94', name: x.name, second: [x.net, x.what, x.live ? 'heard now' : 'remembered'].filter(Boolean).join(' · '), pill: [x.dist || ''], age: amAgo(x.age) });
  } else {
    src = beaconsIn().slice().sort((a, b) => a.age - b.age);
    rowOf = (x) => ({ key: x.key, colour: '#d2a8ff', name: x.call, second: x.where + ' · ' + x.bands.join(' '), age: amAgo(x.age) });
  }
  const keyOf = (x) => String(tab === 'spots' ? x.callsign : x.key);
  const empty = '<div class="trkRow" style="cursor:default"><span class="id"><small>' + esc(tab === 'mesh' ? 'No mesh node with a position in this window — ISM mode hears MeshCore and Meshtastic.'
    : tab === 'beacons' ? 'No NCDXF beacon heard in this window — the NCDXF decoder tracks them.' : tab === 'aprs' ? 'No APRS station with a position in this window.' : 'No station with a locator in this window.') + '</small></span></div>';
  const shownN = (show.spots ? onMapSpots : 0) + (show.aprs ? n.aprs : 0) + (show.mesh ? n.mesh : 0) + (show.beacons ? n.beacons : 0);
  MC.list({ items: [], count: src.length, rx: me,
    rows: src.length ? { keys: src.map(keyOf), html: (i) => VibeMapChrome.mapRowHtml(rowOf(src[i])), noun: tab === 'mesh' ? 'nodes' : tab === 'beacons' ? 'beacons' : 'stations',
      total: src.length, ctx: tab + '|' + listSort + '|' + radioPick + '|' + Array.from(bandOff).join(',') + '|' + Array.from(modeOff).join(',') } : undefined,
    rowsHtml: src.length ? undefined : empty,
    status: shownN + ' station' + (shownN === 1 ? '' : 's') + ' on the map' + (unplaced ? ' · ' + unplaced + ' heard without a locator (listed)' : '')
    + (srvOk ? ' · ' + ((WINDOWS.find((w) => w.id === win) || { words: '' }).words) : '') + winSinceWords() });
  MC.listSort(tab === 'beacons' ? null : listSort, (s2) => { listSort = s2; listSync(); }, 'stations');
}
function rowPick(key) {
  // ★★★ b101 a MESSAGE → its station on the map (where it gave a locator in this window)
  // ★★★ 11-30 …and a LIVE row (s:) the same: its station, where it is on the map
  if (key && (key.indexOf('m:') === 0 || key.indexOf('s:') === 0)) {
    const row = Array.from(MC.root.querySelectorAll('.trkRow[data-key]')).find((r) => r.getAttribute('data-key') === key);
    const call = row ? row.getAttribute('data-call') || '' : '';
    if (!call) { if (key.indexOf('s:') === 0) MC.view.note('Not confirmed yet \u2014 no call heard from this signal.', 2500); return; }
    cardOpen(call);   // ★★★ 11-30 its station's card
    if (!spots.some((s) => s.callsign === call)) { MC.view.note('Not on the map \u2014 no locator from ' + call + ' in this window.', 2500); return; }
    focusKey = call; MC.fitPause(); focusOnce();
    return;
  }
  // ★★★ b101 a STATION → its messages are the MESSAGES tab's (as the AIR & SEA map's aircraft)
  if (key && (stored.has(key) || live.some((s) => s.callsign === key))) { msgPick(key); cardOpen(key); }   // ★★★ 11-30 …and its card
  if (key && !spots.some((s) => s.callsign === key) && noLoc.some((s) => s.callsign === key)) {   // ★★★ 12-18 nothing to fly to
    MC.view.note('Not on the map \u2014 no locator from ' + key + ' in this window. Its messages are in its card.', 3000);
    return;
  }
  focusKey = key || ''; MC.fitPause(); focusOnce();
}
/* ── STATS (digiMapStats.ts digiStats — the app's same numbers), as the card system's tabs of rows ── */
function statsSync(st, aw, ak) {
  const km = (v) => Math.round(v).toLocaleString('en-GB') + ' km';
  const who = (x) => [x.grid, x.country, x.band, x.mode].filter(Boolean).join(' · ');
  const row = (label, value, name, key, x) => ({ key: key || '', label, value: String(value), name: name || '', lat: x && x.lat, lon: x && x.lon });
  const secs = [];
  const sum = [];
  if (st.latest) sum.push(row('LATEST', st.latest.call, who(st.latest), st.latest.call, st.latest));
  if (st.farthest) sum.push(row('FURTHEST', km(st.farthest.km), st.farthest.call + ' · ' + who(st.farthest), st.farthest.call, st.farthest));
  if (st.closest) sum.push(row('CLOSEST', km(st.closest.km), st.closest.call + ' · ' + who(st.closest), st.closest.call, st.closest));
  if (st.rarest) sum.push(row('RAREST', st.rarest[0], st.rarest[1] + ' station' + (st.rarest[1] === 1 ? '' : 's')));
  sum.push(row('ON THE MAP', st.n, 'transmitters with a locator · ' + st.nCountries + ' countries · ' + st.nBands + ' bands'));
  if (spotsSent > 0) sum.push(row('SENT', spotsSent.toLocaleString('en-GB'), 'spots to PSK Reporter' + (radioPick ? ' (every radio on this server)' : '')));
  if (unplaced) sum.push(row('NO LOCATOR', unplaced, 'heard, not drawn: nothing to place them by'));
  if (srvOk && decodesToday >= 0) sum.push(row('TODAY', decodesToday.toLocaleString('en-GB'), 'decodes (UTC)'));
  if (srvOk && falseToday > 0) sum.push(row('FALSE', falseToday, 'decodes set aside today: no country holds the call'));
  if (srvOk && notKeptToday > 0) sum.push(row('NOT KEPT', notKeptToday, 'today: the day’s list was full'));
  if (srvOk && srvTrunc && srvTotal > stored.size) sum.push(row('DRAWN', stored.size + ' / ' + srvTotal, 'the newest in this window'));
  secs.push({ mode: 'SUMMARY', rows: sum });
  // ★ each MODE its newest and its furthest (Stuart's spec: "furthest spot per band/mode, newest")
  const fams = Array.from(new Set(spots.map((s) => s.fam || s.mode))).sort((a, b) => (st.modeN[b] || 0) - (st.modeN[a] || 0));
  for (const f of fams.slice(0, 8)) {
    const its = spots.filter((s) => (s.fam || s.mode) === f);
    const nw = its.reduce((a, b) => (b.timestamp > a.timestamp ? b : a));
    const far = its.filter((s) => s.km != null).reduce((a, b) => (!a || b.km > a.km ? b : a), null);
    secs.push({ mode: f, rows: [row('NEWEST', nw.callsign, who(nw), nw.callsign, nw), far ? row('FURTHEST', km(far.km), far.callsign + ' · ' + who(far), far.callsign, far) : null,
      row('STATIONS', its.length, '')].filter(Boolean) });
  }
  const bands = Array.from(new Set(spots.map((s) => s.band).filter(Boolean)));
  const fb = bands.map((b) => spots.filter((s) => s.band === b && s.km != null).reduce((a, x) => (!a || x.km > a.km ? x : a), null)).filter(Boolean).sort((a, b) => b.km - a.km);
  if (fb.length) secs.push({ mode: 'BANDS', rows: fb.map((s) => row(s.band, km(s.km), s.callsign + ' · ' + [s.mode, s.country].filter(Boolean).join(' · '), s.callsign, s)) });
  const rg = (st.dist || []).map((d) => row(d.lo + '–' + d.hi + ' km', d.n + ' (' + d.pct + '%)', '')).concat((st.bearing || []).map((b) => row('BEARING ' + b.d, b.n + ' (' + b.pct + '%)', '')));
  if (rg.length) secs.push({ mode: 'RANGE', rows: rg });
  if (st.countries.length) secs.push({ mode: 'COUNTRIES', rows: st.countries.slice(0, 12).map((c) => row(c[0], c[1], '')) });
  if (show.aprs && aw.length) secs.push({ mode: 'APRS', rows: [row('STATIONS', aw.length, ''), aw[0] ? row('NEWEST', aw[0].call, aw[0].symName || '', aw[0].key, aw[0]) : null,
    ak.length ? row('FURTHEST', km(ak[0].km), ak[0].call, ak[0].key, ak[0]) : null].filter(Boolean) });
  MC.stats(secs.filter((x) => x.rows.length), (key) => { if (key) rowPick(key); });
}
/* ── RATE: what THIS radio decodes a minute (this page's own live spots, the last 5 min), by mode; the others — background
 *  decoding and the server's other radios (the store's stations last heard in the last 5 min) — in its card. Nothing live:
 *  no chip. ── */
/* ★★★ b98 each source in its own unit — mapCards.ts rateUnit, said again here (this window's own page text): 1 a second or
 *  more a second, under that a minute, "0/min" only for nothing, "<1/min" for a trickle */
function rateU(ps) {
  var n = isFinite(ps) && ps > 0 ? ps : 0;
  if (n >= 1) return (n >= 100 ? Math.round(n).toLocaleString('en-GB') : n.toFixed(n < 10 ? 1 : 0)) + '/s';
  var m = n * 60;
  return m === 0 ? '0/min' : m < 0.5 ? '<1/min' : Math.round(m) + '/min';
}
function rateSync() {
  const nowMs = Date.now(), W = 300000;
  const mine = new Map();
  for (const s of live) if (s.timestamp && nowMs - s.timestamp <= W) { const f = s.fam || s.mode || '?'; mine.set(f, (mine.get(f) || 0) + 1); }
  // ★★★ b98 in its own unit (rateUnit: a minute under 1 a second) — c spots in the last 300 s
  const rows = Array.from(mine).sort((a, b) => b[1] - a[1]).map(([f, c]) => ({ name: f, rate: rateU(c / 300), live: true, mine: true, words: f + ': stations this radio decoded a ' + (c / 300 >= 1 ? 'second' : 'minute') + ' (the last 5 minutes)' }));
  const nowS = srvNow || nowMs / 1000, oth = new Map();
  const liveCalls = new Set(live.map((s) => s.callsign));
  for (const s of stored.values()) {
    if (!s.timestamp || nowS * 1000 - s.timestamp > W || liveCalls.has(s.callsign)) continue;
    const ids = s.radios && s.radios.length ? s.radios.filter((r) => r !== MINE) : [];
    // ★★ 12-14 a radio not in the list is never shown as its bare id (src/utils/amCards.ts amRateRows, the app's)
    const named = ids.map((id) => ((radios || []).find((r) => r.id === id) || { name: '' }).name).find(Boolean);
    const name = named || (s.src & 1 ? 'Background decoding' : ids.length ? 'Another radio' : 'This server');
    oth.set(name, (oth.get(name) || 0) + 1);
  }
  for (const [name, c] of Array.from(oth).sort((a, b) => b[1] - a[1])) rows.push({ name, rate: rateU(c / 300), live: true, words: name + ': stations heard a ' + (c / 300 >= 1 ? 'second' : 'minute') + ' (the last 5 minutes)' });
  MC.rate(rows);
}
/** ★ the card system, once: the map is made in its holder (makeMap) when it shows. */
function mountChrome() {
  MC = VibeMapChrome.mountMapChrome({
    title: 'AMATEUR MAP', exitLabel: 'Close the map', listTitle: 'STATIONS', profile: 'spots',
    onExit: () => { window.close(); },
    // the stations are drawn by this page's own layers (and their popups) — the chrome draws none
    icon: () => ({ html: '', w: 0, h: 0 }), label: () => '', card: () => '',
    hostMap: makeMap,
  });
  MC.chips({ layers: false, stats: true });
  MC.onRow(rowPick);
  ctlWire();
  MC.show(me);
}
/* ★★★ preferCanvas IS AN AUDIO FIX, WHICH IS NOT WHERE ANYONE WOULD LOOK FOR ONE. This map is a
 *     SAME-ORIGIN window.open, so it shares its main thread with the page that is playing the
 *     radio — the audio WebSocket is received and Opus is decoded on that same event loop. Leaflet
 *     defaults circleMarker to SVG, one DOM node per spot, every one of them repositioned on every
 *     pan frame; on a busy band that is hundreds of nodes churning while the audio ring drains.
 *     The playout worklet has its own thread and keeps pulling, so what the listener hears is not
 *     the map stuttering, it is the AUDIO cutting in and out while they drag (Stuart, 2026-08-26,
 *     zooming in on an odd spot location).
 *  ★★ Canvas draws every spot into ONE element instead, which is the same picture for a fraction
 *     of the main-thread work. It does not make the window stop sharing the thread — that would
 *     mean moving audio receive and decode into a Worker — it makes the work small enough to fit
 *     between frames.
 *  ★ updateWhenZooming:false for the same reason and not for the tiles' sake: it stops Leaflet
 *    issuing tile work mid-animation that it is only going to throw away. */
/* ★ THE LEAFLET FALLBACK'S RENDERER, evaluated once into this page. A script element with
 *  textContent runs synchronously on append, so VibeMap exists by the time attach() is called.
 *  ★★ This used to be the OPENER's TypeScript pasted into this page's template — a type annotation
 *     and the opener's VIBEMAP_JS identifier, neither of which exists here — so the whole script
 *     was a SyntaxError and the page drew NOTHING: no map, no stats, no legend (found 2026-09-28).
 *     Plain JavaScript now, and the source arrives as data (VIBEMAP_SRC above). */
function ensureVibeMap() {
  if (window.VibeMap) return;
  const el = document.createElement('script');
  el.textContent = VIBEMAP_SRC;
  document.head.appendChild(el);
}
/* ★★★ NO {s} SUBDOMAIN SHARDING. (✗ NO BACKTICKS IN THIS COMMENT: it lives inside a template
 *  literal, and a backtick here CLOSES the string and breaks the build — which it did, silently,
 *  until a type-check hours later. Same trap as MapOverlay.tsx the same morning.) a/b/c.tile.openstreetmap.org is DEPRECATED — the OSM
 *  Foundation asks clients to stop using it, and under HTTP/2 it is actively harmful: three
 *  hostnames means three TLS handshakes and three connection pools for one server that would
 *  have multiplexed the lot down one. We were using it in the web client, the admin page AND
 *  the app.
 *  ★★ WE WERE BLOCKED FOR THIS (2026-09-26). Stuart's PC showed the blocked-tile image while
 *  his Mac still drew the map — same house, same public IP, because the Mac was serving cached
 *  tiles and the PC was asking for fresh ones. A free service we had been hammering.
 *  ★ Attribution is a LICENCE CONDITION, not decoration (ODbL) — it stays whatever we host. */
/* ★★★ OUR OWN VECTOR BASEMAP — NO TILES, NO THIRD PARTY, AND IT WORKS OFFLINE. The note above
 *  records why this had to change: we were BLOCKED by openstreetmap.org for hammering a free
 *  service from three clients at once. The data is served by this very server at /mapdata/v1/, so
 *  a LAN listener with no internet still gets a map.
 *  ★★ The 'spots' PROFILE: cities and towns and the locator grid, no airports, ports, rail or
 *     roads — for a digital-modes map the question is WHERE SOMEBODY IS (Stuart, 2026-09-27:
 *     "amateur radio spots too ... countries cities and small towns").
 *  ★ ONE renderer for three hosts. The directory loads it as a file, the app injects it into a
 *    WebView, and this page carries it as a string because it is one compiled bundle with no file
 *    server of its own — all three from web/mapkit/vibemap.js via gen-vibemap-source.mjs. */

// ★ Filled by boot below: the GPU adapter's L, or Leaflet's. Everything that draws waits for it.
let L = null, map = null, spotLayer = null, aprsLayer = null, overlayLayer = null, vm = null, meshLayer = null, beaconLayer = null;

/* ★★★ THE GPU MAP FIRST — every file from the server that opened this window (GL.base). The
 *     adapter (vibemapgl-compat.js) answers the same L.map / circleMarker / circle / layerGroup
 *     calls, so the spots, the receiver and the range rings below are drawn by one piece of code
 *     whichever map is underneath. The spots are GPU circles; the greyline is on (Stuart wants it on
 *     digital spots too — HF propagates differently either side of it). */
function bootGPU(holder) {
  if (!GL || !window.VibeMapGL || !window.VibeMapGLCompat) return false;
  try {
    const load = (path, kind) => fetch(path).then((r) => {
      if (!r.ok) { console.error('GPU map: ' + path + ' answered HTTP ' + r.status); return null; }
      return kind === 'text' ? r.text() : r.arrayBuffer();
    }).catch((e) => { console.error('GPU map: ' + path + ' could not be fetched', e); return null; });
    // ★ Created AT the view it opens on (MapLibre zooms are one below Leaflet's).
    vm = VibeMapGL.createNow(holder, {
      style: GL.style, load, base: GL.base, rangeBase: GL.base, detail: GL.detail, profile: 'spots', scale: false,   // ★ b97 the SCALE chip draws ours
      center: me ? [me.lon, me.lat] : [5, 25], zoom: (me ? 4 : 3) - 1,
    });
    if (!vm) return false;                         // no WebGL 2 after all
    L = VibeMapGLCompat.install(vm);
    vm.ready.catch((e) => console.error('GPU map: the style did not load', e));
    vm.setNight(true);
    L.control.zoom({ position: 'topleft' }).addTo();
    return true;
  } catch (e) {
    console.error('GPU map unavailable — using the Leaflet map', e);
    try { if (vm) vm.destroy(); } catch (e2) { console.error('GPU map: tidy-up failed', e2); }
    vm = null; L = null;
    return false;
  }
}

/* The Leaflet map — Leaflet from the receiver's own /vs/ (SRI-checked), our vector basemap from /mapdata/v1/. */
function bootLeaflet(holder, done) {
  if (!LEAFLET) {
    MC.view.note('The map could not be loaded — the list and the statistics still update.');
    done(null);
    return;
  }
  const css = document.createElement('link');
  css.rel = 'stylesheet'; css.crossOrigin = 'anonymous'; css.href = LEAFLET.css; css.integrity = LEAFLET.cssSri;
  document.head.appendChild(css);
  const js = document.createElement('script');
  js.crossOrigin = 'anonymous'; js.src = LEAFLET.js; js.integrity = LEAFLET.jsSri;
  js.onload = () => {
    L = window.L;
    ensureVibeMap();
    setupMap(holder);
    window.VibeMap.attach(map, { dataBase: GL_DATA_BASE, profile: 'spots', scale: false });
    done(hostOf());
    render();
  };
  js.onerror = () => {
    console.error('Spots map: Leaflet could not be loaded from this server, and the GPU map is not available here');
    MC.view.note('The map could not be loaded — the list and the statistics still update.');
    done(null);
  };
  document.head.appendChild(js);
}

var RX_HOUSE = '<svg xmlns="http://www.w3.org/2000/svg" width="22" height="22" viewBox="0 0 22 22"><polygon points="11,1 21,10 17,10 17,21 13,21 13,15 9,15 9,21 5,21 5,10 1,10" fill="rgba(255,200,60,0.85)" stroke="rgba(0,0,0,0.5)" stroke-width="1"/></svg>';
function setupMap(holder) {
  map = L.map(holder, { worldCopyJump: true, preferCanvas: true });
  if (!vm) map.setView(me ? [me.lat, me.lon] : [25, 5], me ? 4 : 3);
  spotLayer = L.layerGroup().addTo(map);
  // ★ beta90 the other layers, each its own group so a toggle or a redraw touches only it
  overlayLayer = L.layerGroup().addTo(map);
  aprsLayer = L.layerGroup().addTo(map);
  meshLayer = L.layerGroup().addTo(map);      // ★ beta96 stage 7
  amRouteBind();                              // ★★ beta96 a click on the empty map clears a mesh route
  beaconLayer = L.layerGroup().addTo(map);
  map.on('zoomend', aprsLabels); aprsLabels();
  // ★★ 12-12 the spot badges are per zoom: redrawn when the zoom changes on the clustered side of DIGI_CLUSTER_ZOOM
  map.on('zoomend', () => { const z = map.getZoom(); if (z !== clZoom && (z < DIGI_CLUSTER_ZOOM || clZoom < DIGI_CLUSTER_ZOOM)) drawMarkers(); });
  if (me) {
    // ★ The receiver is the app's little house (Stuart, 2026-09-28), not a red dot — the same icon on
    //   every map, anchored at its doorstep.
    L.marker([me.lat, me.lon], { zIndexOffset: 1000, icon: L.divIcon({ html: RX_HOUSE, className: '',
      iconSize: [22, 22], iconAnchor: [11, 22], popupAnchor: [0, -20] }) }).addTo(map)
      .bindPopup('<div class="pop"><b>RX</b><br>Receiver</div>');
    for (const km of [1000, 2500, 5000]) {
      L.circle([me.lat, me.lon], { radius: km * 1000, color: 'rgba(255,160,0,0.30)',
        weight: 1, fill: false, dashArray: '4 6' }).addTo(map);
    }
  }
}
function radius(snr) {
  const s = Math.max(-24, Math.min(12, snr));
  return 4 + ((s + 24) / 36) * 9;
}
// Spot markers live in their own layer so a redraw can replace them without touching the
// receiver marker, the range rings or the tile layer.
var clZoom = 99;   // ★ 12-12 the zoom the spots were last clustered for
function drawMarkers() {
  if (!spotLayer) return;                        // the map is still loading; render() runs again then
  spotLayer.clearLayers();
  drawAprs();
  drawOverlay();
  if (meshLayer) { if (show.mesh) amDrawMesh(meshLayer, mesh, win, liveLayer === 'mesh'); else meshLayer.clearLayers(); }
  if (beaconLayer) { if (show.beacons) amDrawBeacons(beaconLayer, beacons, win, liveLayer === 'beacons', me); else beaconLayer.clearLayers(); }
  if (!show.spots) return;
  /* ★★★ 12-12 zoomed out, close spots gather into a numbered badge (src/utils/digiMapShared.ts DIGI_CLUSTER_JS — Stuart:
   *  10,870 spots packed solid); a tap zooms in on it. clZoom: the zoom this drawing was clustered for. */
  clZoom = map.getZoom();
  const cl = digiCluster(spots.map((s) => ({ lat: s.plat, lon: s.plon, t: s.timestamp })), clZoom);
  for (const h of cl.heads) {
    if (h.n < 2) continue;
    L.circleMarker([h.lat, h.lon], digiClusterStyle(h.n)).addTo(spotLayer).on('click', () => digiClusterZoomIn(map, h));
  }
  for (let si = 0; si < spots.length; si++) {
    const s = spots[si];
    if (cl.of[si] >= 0 && cl.heads[cl.of[si]].n > 1) continue;   // ★ 12-12 inside a badge
    // ★★ V12: the MODE's colour, a dark rim, and (on the GPU map) the mode's LETTER inside — colour is never the only cue.
    L.circleMarker([s.plat, s.plon], {
      radius: Math.max(6.5, radius(s.snr)), color: RIM, weight: 1.2,
      fillColor: s.colour, fillOpacity: 0.9, label: s.letter, labelColor: s.ink,
    }).addTo(spotLayer).bindPopup(
      '<div class="pop"><b>' + esc(s.callsign) + '</b><br>' +
      (s.country ? esc(s.country) + '<br>' : '') + esc(s.grid) +
      (s.km != null ? ' · ' + esc(s.km) + ' km' : '') + '<br>' +
      esc(s.mode) + ' · ' + esc(s.band) + ' · ' + (s.snr > 0 ? '+' : '') + esc(s.snr) + ' dB<br>' +
      esc((s.frequency / 1e6).toFixed(3)) + ' MHz<br>' + esc(fmtSpotTime(s.timestamp)) + ' UTC' +
      // ★ beta90 a stored station: how often, which modes and bands, since when (the window's)
      (s.stored && s.count ? '<br>Heard ' + esc(s.count) + '×' + (s.modes && s.modes.length > 1 ? ' · ' + esc(s.modes.join(' ')) : '') +
        (s.bands && s.bands.length > 1 ? ' · ' + esc(s.bands.join(' ')) : '') +
        (s.first ? '<br>First ' + esc(new Date(s.first).toISOString().slice(0, 16).replace('T', ' ')) + ' UTC' : '') : '') +
      (heardBy(s) ? '<br>' + esc(heardBy(s)) : '') +   // ★ beta92 more than one radio heard it
      (DMF && DMF.all.ok === true ? '<br><a class="dmLink" href="#" data-dmcall="' + esc(s.callsign) + '">MESSAGES \u203a</a>' : '') + '</div>');   // ★★★ b101 its messages
  }
  // ★★ THE LETTER ON THE LEAFLET FALLBACK (no WebGL 2): its canvas circles cannot carry text, so the newest 200 markers get
  //    a small non-interactive letter above them — a mode is never told by colour alone. Capped, because each is a DOM
  //    node and this window shares the radio's main thread (the preferCanvas note above): past 200 the legend and the
  //    colours carry it, as the GPU map's letter layer does for any number.
  if (!vm) {
    const recent = spots.filter((s, si) => !(cl.of[si] >= 0 && cl.heads[cl.of[si]].n > 1)).sort((a, b) => b.timestamp - a.timestamp).slice(0, 200);
    for (const s of recent) {
      if (!s.letter) continue;
      L.marker([s.plat, s.plon], { interactive: false, keyboard: false, icon: L.divIcon({ className: 'mkl', iconSize: [12, 12],
        html: '<b style="color:' + okColour(s.ink) + '">' + esc(s.letter) + '</b>' }) }).addTo(spotLayer);
    }
  }
}
/* ★★ beta90 APRS: each station its symbol (our own SVG) — or a cyan "A" where it has none — its track, and its card. */
function aprsCard(a) {
  const ago = a.age < 90 ? Math.round(a.age) + ' s ago' : a.age < 5400 ? Math.round(a.age / 60) + ' min ago' : Math.round(a.age / 3600) + ' h ago';
  return '<div class="pop"><b>' + esc(a.call) + '</b>' + (a.symName ? ' · ' + esc(a.symName) : '') + '<br>' +
    (a.wx ? 'Weather: ' + esc(a.wx) + '<br>' : '') +
    (a.comment ? esc(a.comment) + '<br>' : '') + (a.status ? esc(a.status) + '<br>' : '') +
    (a.speed != null ? esc(Math.round(a.speed)) + ' km/h' + (a.course != null ? ' · ' + esc(Math.round(a.course)) + '°' : '') + '<br>' : '') +
    (a.alt != null ? esc(Math.round(a.alt)) + ' m<br>' : '') +
    (a.heard ? esc(a.heard) + '<br>' : '') +   // ★★ b101 "HF 10147.6 kHz · via F1ZXR-3": HF told from VHF
    (a.km != null ? esc(a.km) + ' km · ' : '') + 'APRS · heard ' + esc(ago) + (a.stored ? ' · remembered' : '') + '</div>';
}
function drawAprs() {
  if (!aprsLayer) return;
  aprsLayer.clearLayers();
  if (!show.aprs) return;
  for (const a of aprsIn()) {
    if (a.trail && a.trail.length >= 2) L.polyline(a.trail, { color: '#88CCEE', weight: 1.5, opacity: 0.7 }).addTo(aprsLayer);
    // ★★ beta92 the symbol at 28 px (src/utils/aprsSymbols.ts), its callsign under it from zoom 8 (aprsLabels)
    const m = a.svg
      ? L.marker([a.lat, a.lon], { icon: L.divIcon({ html: '<div class="apk">' + a.svg + '<span class="apl">' + esc(a.call) + '</span></div>',
          className: 'aprsMk', iconSize: [28, 28], iconAnchor: [14, 14], popupAnchor: [0, -13] }) })
      : L.circleMarker([a.lat, a.lon], { radius: 9, color: RIM, weight: 1.5, fillColor: '#88CCEE', fillOpacity: 0.95, label: 'A', labelColor: '#000000' });
    m.addTo(aprsLayer).bindPopup(aprsCard(a));
  }
}
/* ★ A caller's overlay (the satellite client's pass): its track, footprint and points. */
function drawOverlay() {
  if (!overlayLayer) return;
  overlayLayer.clearLayers();
  if (!overlay || !show.overlay) return;
  const c = overlay.colour;
  for (const l of overlay.lines) L.polyline(l, { color: c, weight: 2, opacity: 0.85 }).addTo(overlayLayer);
  for (const k of overlay.circles) L.circle([k.lat, k.lon], { radius: k.km * 1000, color: c, weight: 1.5, fill: true, fillColor: c, fillOpacity: 0.08 }).addTo(overlayLayer);
  for (const p of overlay.points) L.circleMarker([p.lat, p.lon], { radius: 6, color: RIM, weight: 1.2, fillColor: c, fillOpacity: 0.95 })
    .addTo(overlayLayer).bindPopup('<div class="pop"><b>' + esc(p.label) + '</b></div>');
}
function aprsLabels() { try { document.body.classList.toggle('aprsLb', map.getZoom() >= 8); } catch (e) { /* no map yet */ } }
/* ★★ beta92 THE FIT KEY (Stuart 11-23: "spots map could do with the auto fit button too") — the app's same code
 *  (src/utils/digiMapShared.ts DIGI_FIT_JS): every station the layers, the window and the radio filter SHOW, padded,
 *  never past zoom DIGI_FIT_MAX_ZOOM. Spots are already the filtered list (mergeSpots); APRS while its layer is on. */
${DIGI_FIT_JS}
${DIGI_CLUSTER_JS}
/* ★★★ beta92 …and AUTO, as the ADS-B map's (src/utils/mapAutoFit.ts, the app's same code): it glides to every station
 *  shown AND the receiver (Stuart 11-23: "include the receiver"), keeps doing so as stations come and go, and pauses when
 *  the map is moved by hand. ★★★ b97 it is the CARD SYSTEM's now (MAP CONTROLS: AUTO and FIT) — the same auto fit, attached
 *  by mountMapChrome to this window's map (hostMap) with these points; never past DIGI_FIT_MAX_ZOOM. */
let refitWanted = false;
function digiFitPoints() {
  return digiShownPoints(show.spots ? spots : [], () => true, aprsIn(), show.aprs)
    .concat(show.mesh ? meshIn().map((x) => [x.lat, x.lon]) : []).concat(show.beacons ? beaconsIn().map((x) => [x.lat, x.lon]) : []);
}
/** The map, made in the card system's holder: the GPU map, else Leaflet. What the chrome needs of it (hostMap's MapHost). */
function hostOf() {
  const scaleMap = vm ? { getCenter: () => vm.map.getCenter(), getZoom: () => vm.map.getZoom() + 1,
    on: (evs, f) => { for (const e of String(evs).split(' ')) if (e) vm.map.on(e === 'zoomend' ? 'zoom' : e === 'moveend' ? 'move' : e, f); } } : map;
  return { map: scaleMap, fitMap: map, gl: vm, points: digiFitPoints, receiver: () => me, maxZoom: ${DIGI_FIT_MAX_ZOOM}, what: 'station shown',
           destroy: () => { try { if (vm) vm.destroy(); else if (map) map.remove(); } catch (e) { /* tidy */ } } };
}
function makeMap(holder) {
  if (bootGPU(holder)) { setupMap(holder); setTimeout(render, 0); return hostOf(); }
  return new Promise((done) => bootLeaflet(holder, done));
}
/* ★ OPENED ON SOMETHING (an APRS station row, a call): centred on it, once it is there. */
let focusKey = FOCUS0;
function focusOnce() {
  if (!focusKey || !map) return;
  const a = aprs.find((x) => x.key === focusKey || x.call === focusKey)
    || mesh.find((x) => x.key === focusKey || x.name === focusKey) || beacons.find((x) => x.key === focusKey || x.call === focusKey);
  const s = a ? null : spots.find((x) => x.callsign === focusKey);
  const p = a || s;
  if (!p) return;
  focusKey = '';
  fitted = true;
  MC.fitPause();   // ★ a station chosen is where the person wants the map (ADS-B's focus) — FIT brings AUTO back
  map.setView(s ? [s.plat, s.plon] : [p.lat, p.lon], 9);   // ★ a station: where its marker is drawn
}
// ★★★ beta92 NO LONGER "FIT ONCE": re-fitting on every update used to yank the map from under the user every FT8 cycle,
//     so it fitted once. The shared AUTO FIT (digiFitMake) keeps the map framed WITHOUT that: its hysteresis moves only
//     when a station leaves the view (out) or the view has been too wide for 4 s (in), with a 2.2 s glide — and any
//     move by hand pauses it until FIT. (fitted only gates the focus now.)
let fitted = false;
function fitOnce() {
  focusOnce();
  // ★ the auto fit does the framing (its first view, then its glides); a layer opened again = FIT
  if (refitWanted) { refitWanted = false; MC.fitNow(); } else MC.fitPoke();
}

// ── Stats ────────────────────────────────────────────────────────────────────
/* ★★★ beta92 THE NUMBERS AND THE PANELS ARE src/utils/digiMapStats.ts (DIGI_STATS_JS) — the app's map runs the same text,
 *  so the two cannot drift (Stuart 11-23: the app's map "is missing stuff"). This page maps its spots to the items. */
${DIGI_STATS_JS}
function statItems() {
  return spots.map((s) => ({ call: s.callsign, grid: s.grid, country: s.country, band: s.band, mode: s.mode, fam: s.fam || s.mode,
    snr: s.snr, km: s.km, lat: s.lat, lon: s.lon, t: s.timestamp }));
}

// ★ Everything below reads the spots list, so it all has to live in here to be re-runnable.
// (No backticks in this comment: it sits inside a template literal and would end the string.)
/* ★★★ beta96 stage 7 THE WINDOW FOR EVERY LAYER (amKeep, src/utils/amateurMap.ts AMATEUR_JS): APRS, MESH and BEACONS
 *  show what was heard in the HEARD IN window — the same window as the spots (whose store answers for it). */
${AMATEUR_JS}
// ★★★ beta96 the scope on every layer: APRS and BEACONS are this radio's own decoders (THIS SESSION only); MESH's remembered
//     nodes carry their card's radios
// (each entry is OBSERVED on every pass — firstAt — so THIS SESSION picked later knows what came before)
function aprsIn() { return aprs.filter((a) => { const f = firstAt('aprs:' + a.key, null); return scopeR(a.radios) && (sess ? sessOk(f) : amKeep(a.age, win)); }); }
function meshIn() { return mesh.filter((x) => { const f = firstAt('mesh:' + x.key, x.fa != null ? Math.round(Date.now() / 1000) - x.fa : null); return scopeR(x.radios) && (sess ? sessOk(f) : amKeep(x.age, win)); }); }
function beaconsIn() { return beacons.filter((x) => { const f = firstAt('bcn:' + x.key, null); return sess ? sessOk(f) : amKeep(x.age, win); }); }
function amCounts() { return { spots: spots.length, aprs: aprsIn().length, mesh: meshIn().length, beacons: beaconsIn().length }; }
function cleanMesh(list) {
  if (!Array.isArray(list)) return [];
  return list.slice(0, 1000).filter((x) => x && isFinite(Number(x.lat)) && isFinite(Number(x.lon))).map((x) => amMeshExtra(x, {
    key: okStr(x.key, /[<>&"'\`]/g, 48), name: String(x.name || '?').slice(0, 40), net: x.net === 'MeshCore' ? 'MeshCore' : 'Meshtastic',   // ★★ beta96 the name as advertised (esc() where shown)
    lat: Math.max(-90, Math.min(90, okNum(x.lat))), lon: Math.max(-180, Math.min(180, okNum(x.lon))), age: Math.max(0, okNum(x.age)),
    approx: !!x.approx, what: okStr(x.what, /[<>&"'\`]/g, 40), live: !!x.live,
    radios: Array.isArray(x.radios) ? x.radios.slice(0, 8).map(String).filter((r) => RID.test(r)) : undefined, fa: x.fa != null && isFinite(Number(x.fa)) ? Math.max(0, Number(x.fa)) : null }));
}
function cleanBeacons(list) {
  if (!Array.isArray(list)) return [];
  return list.slice(0, 18).filter((x) => x && isFinite(Number(x.lat)) && isFinite(Number(x.lon))).map((x) => ({
    key: okStr(x.key, /[<>&"'\`]/g, 20), call: okStr(x.call, /[^A-Za-z0-9/]/g, 12), where: okStr(x.where, /[<>&"'\`]/g, 60),
    lat: Math.max(-90, Math.min(90, okNum(x.lat))), lon: Math.max(-180, Math.min(180, okNum(x.lon))), age: Math.max(0, okNum(x.age)),
    bands: Array.isArray(x.bands) ? x.bands.slice(0, 5).map((b) => okStr(b, /[^0-9a-z ]/g, 8)) : [], best: Math.max(0, Math.min(4, Math.round(okNum(x.best)))) }));
}
mesh = cleanMesh(mesh); beacons = cleanBeacons(beacons);
function render() {
const nc = amCounts();
const shown = (show.spots ? nc.spots : 0) + (show.aprs ? nc.aprs : 0) + (show.mesh ? nc.mesh : 0) + (show.beacons ? nc.beacons : 0);
const emptyWords = shown ? ''
  : show.aprs && !show.spots ? 'No APRS station with a position in ' + (WINDOWS.find((w) => w.id === win) || { words: 'this window' }).words + ' — leave the APRS decoder running.'
  : 'No stations with a locator in ' + (WINDOWS.find((w) => w.id === win) || { words: 'this window' }).words + (srvOk ? '' : ' yet') + ' — leave DIGITAL SPOTS running.';
if (emptyWords !== render.empty) { render.empty = emptyWords; MC.view.note(emptyWords); }
drawMarkers();
fitOnce();
const st = digiStats(statItems(), me);
const aw = aprsIn();
const ak = aw.filter((a) => a.km != null).sort((a, b) => b.km - a.km);
const pan = digiStatsHtml(st, {
  modes: MODES, modeColour: modeColour,
  rx: me ? RX_HOUSE.replace('width="22" height="22"', 'width="12" height="12"') : '',
  aprs: { n: aw.length, on: show.aprs, far: ak.length ? { km: ak[0].km, call: ak[0].call } : null, leg: APRS_LEG,
          only: !show.spots && show.aprs, newest: aw.length ? aw[0].call : '', today: digiAprsToday(aprs, Date.now()) },   // ★ beta95 · beta96 the window
  svgOk: okSvg, overlay: overlay,
  tot: { srvOk: srvOk, winWords: (WINDOWS.find((w) => w.id === win) || { words: '' }).words, drawn: stored.size, total: srvTotal, trunc: srvTrunc,
         unplaced: unplaced, decodesToday: decodesToday, falseToday: falseToday, notKeptToday: notKeptToday, spotsSent: spotsSent,
         radioOnly: !!radioPick },
});
MC.legend(pan.legend);                           // ★★★ b97 the KEY: a fold in MAP CONTROLS
statsSync(st, aw, ak);                           // ★★★ b97 STATS: the summary, per mode, per band, range, countries, totals
listSync();                                      // ★★★ b97 the LIST drawer, in tabs
rateSync();                                      // ★★★ b97 RATE: what THIS radio decodes a minute, the others in its card
}
mountChrome();                                   // ★★★ b97 the card system, and the map in its holder (makeMap)
render();                                        // the statistics at once, map or no map

// ★★★ LIVE. The radio page pushes a fresh point list whenever a spot arrives. EVERY FIELD IS CLEANED AGAIN (applyPush).
function applyPush(d) {
  if (!d || typeof d !== 'object' || d.type !== 'vibesdr-spots') return;
  if ('spots' in d) live = cleanSpots(d.spots);
  if ('aprs' in d) aprs = cleanAprs(d.aprs);
  if ('overlay' in d) overlay = cleanOverlay(d.overlay);
  if ('mesh' in d) mesh = cleanMesh(d.mesh);           // ★ beta96 stage 7
  if ('beacons' in d) beacons = cleanBeacons(d.beacons);
  if ('live' in d) {
    const nl = ['spots', 'aprs', 'mesh', 'beacons'].indexOf(d.live) >= 0 ? d.live : '';
    if (nl !== liveLayer) { t0 = Math.round(Date.now() / 1000); seenAt.clear(); }   // ★★★ beta96 a new live layer = re-entry: THIS SESSION starts again
    liveLayer = nl;
  }
  // ★ opened again from somewhere else: that layer shown (and fitted), its tab, that station centred
  if (d.layer === 'aprs' || d.layer === 'spots' || d.layer === 'mesh' || d.layer === 'beacons') {
    const l = d.layer;
    openedOn = l; tabPick = '';
    if (!show[l]) { show[l] = true; fitted = false; refitWanted = true; }
  }
  if (typeof d.focus === 'string' && d.focus) focusKey = okStr(d.focus, /[<>&"'\`]/g, 40);
  mergeSpots();
  paintChrome();
  render();
}
// ★★★ ONLY FROM THE PAGE THAT OPENED THIS ONE, on its origin — any other window can post here too. (An older radio page's
//     popup; this map's own tab has no opener, so this is silent there.)
addEventListener('message', (ev) => {
  if (!window.opener || ev.source !== window.opener || ev.origin !== OPENER_ORIGIN) return;
  applyPush(ev.data);
});
/* ★★★ 11-30 THIS MAP's OWN TAB (main.ts bootAmateurTab, viewTab.ts — Stuart: the maps open in a separate tab, so a busy map
 *  never stalls a plain-http page's audio): the radio tabs talk to it over a same-origin BroadcastChannel. HELLO on open
 *  (each radio tab answers with its whole picture) and to a radio tab's WHO (it reloaded), a BEAT every 10 s so they keep
 *  pushing, a PONG to an "opened again" press, BYE when this tab goes. The browser delivers the channel to this origin only;
 *  the payload is still untrusted and goes through applyPush's cleaning like the opener's. */
const AMAP_ID = Math.random().toString(36).slice(2, 12) + Date.now().toString(36).slice(-4);
let amapBc = null;
try { amapBc = typeof BroadcastChannel === 'function' ? new BroadcastChannel(${safe(AMAP_CHANNEL)}) : null; } catch (e) { amapBc = null; }
function amapPost(m) { try { if (amapBc) amapBc.postMessage(Object.assign({ id: AMAP_ID }, m)); } catch (e) { /* closed */ } }
if (amapBc) {
  amapBc.onmessage = (ev) => {
    const d = ev.data;
    if (!d || typeof d !== 'object') return;
    if (d.type === 'vibesdr-amap-who') { amapPost({ type: 'vibesdr-amap-hello' }); return; }
    if (d.type !== 'vibesdr-spots') return;
    applyPush(d);
    if (typeof d.ping === 'number' && isFinite(d.ping)) amapPost({ type: 'vibesdr-amap-beat', pong: d.ping });
  };
  amapPost({ type: 'vibesdr-amap-hello' });
  setInterval(() => amapPost({ type: 'vibesdr-amap-beat' }), 10000);
  addEventListener('pagehide', () => amapPost({ type: 'vibesdr-amap-bye' }));
}
paintChrome();
fetchStations(true).then(schedulePoll);
dmStart();   // ★★★ b101 the MESSAGES tab's log
liveSync();  // ★★★ 11-30 LIVE: the skimmers' list (one ask to learn the server has it; polled while on)

// Clock + panel toggles
function tick() {
  const d = new Date();
  let right;
  if (TZ_OFF === null) {
    right = d.toLocaleTimeString();                       // no server clock yet — show the browser's
  } else {
    /* ★ Shift UTC by the server's offset and read the result back in UTC: that gives the
     *  receiver's wall clock without needing an IANA zone name or the browser's tz database. */
    const at = new Date(d.getTime() + TZ_OFF * 60000);
    const hhmmss = at.toISOString().slice(11, 19);
    /* ★ The ABBREVIATION IS THE LABEL — no "Server:" prefix and no glyph, so the row costs exactly
     *  what it did before. On a UK receiver it reads "18:13:22 BST", unchanged and correct; on
     *  Kiko's it reads "14:13:22 -03", which is unmistakably not your own clock. */
    const label = TZ_ABBR || (TZ_OFF === 0 ? 'UTC'
      : (TZ_OFF > 0 ? '+' : '-')
        + String(Math.floor(Math.abs(TZ_OFF) / 60)).padStart(2, '0')
        + (Math.abs(TZ_OFF) % 60 ? ':' + String(Math.abs(TZ_OFF) % 60).padStart(2, '0') : ''));
    right = hhmmss + ' ' + label;
  }
  const ck = document.getElementById('amClock');
  // ★★★ 12-18 the UTC clock says its DATE too (a 24H window read against a dateless clock looked like minute-to-minute)
  if (ck) ck.textContent = 'UTC ' + d.getUTCDate() + ' ' + ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'][d.getUTCMonth()] + ' ' + d.toISOString().slice(11, 19) + ' · ' + right;
}
tick(); setInterval(tick, 1000);
${ES}`;
}
