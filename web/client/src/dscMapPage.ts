/**
 * dscMapPage.ts — the DSC calls' map window's page, as text (b100 main.ts split, Stuart 11-29). Moved out of dsc.ts unchanged
 * and fetched with the map's renderer when the map is opened (main.ts openPinsMap), so it — and the one auto fit it inlines
 * (src/utils/mapAutoFit MAP_AUTOFIT_JS) — is no longer part of every first visit.
 */
import { mapglVendor, type MapGLKit } from './mapgl';
import { MAP_AUTOFIT_JS } from '../../../src/utils/mapAutoFit';   // ★ beta92 ONE auto fit for every map (the ADS-B map's)
import { mapRows } from './memBudget';   // ★ beta98-2 this browser's map ceiling, not a fixed 300 / 200
import type { DscPin } from './dsc';

const PIN_COLOUR = ['#9fb3c8', '#E8C547', '#FF8A3D', '#FF4B4B'];

/** The map window's page: the pins, this receiver's house, the GPU map with the Leaflet fallback — every file from
 *  THIS server (never a CDN), as the spots map does. */
export function dscMapHtml(kit: MapGLKit | null, VIBEMAP_JS: string, pins: DscPin[], me: { lat: number; lon: number } | null,
                           leaflet: { js: string; css: string; jsSri: string; cssSri: string } | null, dataBase: string): string {
  const ES = '<' + '/script>';
  const safe = (v: unknown) => JSON.stringify(v).replace(/</g, '\\u003c');
  const glHead = kit ? `<link rel="stylesheet" href="${mapglVendor(kit.base, 'maplibre-gl.css')}">
<script src="${mapglVendor(kit.base, 'maplibre-gl.js')}">${ES}
<script src="${mapglVendor(kit.base, 'pmtiles.js')}">${ES}
<script src="${mapglVendor(kit.base, 'vibemapgl.js')}">${ES}
<script src="${mapglVendor(kit.base, 'vibemapgl-compat.js')}">${ES}` : '';
  const clean = pins.filter((p) => Number.isFinite(p.lat) && Number.isFinite(p.lon) && Math.abs(p.lat) <= 90 && Math.abs(p.lon) <= 180)
    .slice(0, mapRows()).map((p) => ({ lat: p.lat, lon: p.lon, label: String(p.label).slice(0, 400), colour: PIN_COLOUR[Math.max(0, Math.min(3, p.level))] }));
  return `<!doctype html><meta charset="utf-8"><title>VibeSDR — DSC positions</title>
${glHead}
<style>
  html,body{height:100%;margin:0;background:#080601;font:12px ui-monospace,"SF Mono",Menlo,monospace;color:#ffb833}
  #m{position:absolute;inset:0}
  #note{position:absolute;z-index:1000;left:10px;bottom:10px;max-width:min(560px,calc(100% - 40px));background:rgba(8,6,2,0.94);
    border:1px solid rgba(255,160,0,0.30);border-radius:8px;padding:8px 10px;line-height:1.4}
  .pop{font:12px ui-monospace,Menlo,monospace;max-width:320px;white-space:normal}
  /* ★ beta92 the FIT key — the shared auto fit's AUTO key (src/utils/mapAutoFit.ts): on, striped when paused, off */
  #fitBtn{position:absolute;z-index:1000;right:10px;top:10px;font:inherit;font-size:11px;letter-spacing:1px;color:#ffb833;
    background:rgba(8,6,2,0.94);border:1px solid rgba(255,160,0,0.30);border-radius:6px;padding:6px 12px;cursor:pointer}
  #fitBtn.on{border-color:#ffb833;background:rgba(255,160,0,0.16)}
</style>
<div id="m"></div><div id="note"></div><button type="button" id="fitBtn">FIT</button>
<script>
const PINS = ${safe(clean)};
const me = ${safe(me)};
const GL = ${kit ? safe(kit) : 'null'};
const VIBEMAP_SRC = ${safe(VIBEMAP_JS)};
const LEAFLET = ${safe(leaflet)};
const GL_DATA_BASE = ${safe(dataBase)};
function esc(v){return String(v==null?'':v).replace(/[&<>"']/g,function(c){return{'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c];});}
document.getElementById('note').innerHTML = PINS.length === 1 ? esc(PINS[0].label)
  : PINS.length + ' positions sent in DSC calls — tap a pin for its call.';
let L = null, map = null, vm = null;
var RX_HOUSE = '<svg xmlns="http://www.w3.org/2000/svg" width="22" height="22" viewBox="0 0 22 22"><polygon points="11,1 21,10 17,10 17,21 13,21 13,15 9,15 9,21 5,21 5,10 1,10" fill="rgba(255,200,60,0.85)" stroke="rgba(0,0,0,0.5)" stroke-width="1"/></svg>';
const first = PINS[0] || me || { lat: 50, lon: 0 };
function bootGPU() {
  if (!GL || !window.VibeMapGL || !window.VibeMapGLCompat) return false;
  try {
    const load = (path, kind) => fetch(path).then((r) => r.ok ? (kind === 'text' ? r.text() : r.arrayBuffer()) : null).catch(() => null);
    vm = VibeMapGL.createNow(document.getElementById('m'), { style: GL.style, load, base: GL.base, rangeBase: GL.base, detail: GL.detail,
      profile: 'spots', scale: 'nautical', center: [first.lon, first.lat], zoom: (PINS.length === 1 ? 6 : 4) - 1 });
    if (!vm) return false;
    L = VibeMapGLCompat.install(vm);
    vm.ready.catch((e) => console.error('GPU map: the style did not load', e));
    L.control.zoom({ position: 'topleft' }).addTo();
    return true;
  } catch (e) { console.error('GPU map unavailable — using the Leaflet map', e); vm = null; L = null; return false; }
}
function draw() {
  map = L.map('m', { worldCopyJump: true, preferCanvas: true });
  if (!vm) map.setView([first.lat, first.lon], PINS.length === 1 ? 6 : 4);
  if (me) L.marker([me.lat, me.lon], { zIndexOffset: 1000, icon: L.divIcon({ html: RX_HOUSE, className: '', iconSize: [22, 22],
    iconAnchor: [11, 22], popupAnchor: [0, -20] }) }).addTo(map).bindPopup('<div class="pop"><b>RX</b><br>This receiver</div>');
  for (const p of PINS) L.circleMarker([p.lat, p.lon], { radius: 9, color: '#000000aa', weight: 2, fillColor: p.colour, fillOpacity: 0.9 })
    .addTo(map).bindPopup('<div class="pop">' + esc(p.label) + '</div>');
}
function bootLeaflet() {
  if (!LEAFLET) { document.getElementById('note').textContent = 'The map could not be loaded.'; return; }
  const css = document.createElement('link'); css.rel = 'stylesheet'; css.crossOrigin = 'anonymous'; css.href = LEAFLET.css; css.integrity = LEAFLET.cssSri;
  document.head.appendChild(css);
  const js = document.createElement('script'); js.crossOrigin = 'anonymous'; js.src = LEAFLET.js; js.integrity = LEAFLET.jsSri;
  js.onload = () => {
    L = window.L;
    if (!window.VibeMap) { const s = document.createElement('script'); s.textContent = VIBEMAP_SRC; document.head.appendChild(s); }
    draw();
    window.VibeMap.attach(map, { dataBase: GL_DATA_BASE, profile: 'spots', scale: 'nautical' });
    autoFit();
  };
  js.onerror = () => { document.getElementById('note').textContent = 'The map could not be loaded from this server.'; };
  document.head.appendChild(js);
}
/* ★★★ beta92 THE AUTO FIT (src/utils/mapAutoFit.ts — the ADS-B map's glide): every pin and the receiver in view */
${MAP_AUTOFIT_JS}
function autoFit() {
  if (!map || !window.VibeAutoFit) return;
  try {
    const af = window.VibeAutoFit.attach(map, { points: () => PINS.map((p) => [p.lat, p.lon]), receiver: () => me,
                                                button: document.getElementById('fitBtn'), what: 'position' });
    af.poke();
  } catch (e) { console.error('auto fit', e); }
}
if (bootGPU()) { draw(); autoFit(); } else bootLeaflet();
${ES}`;
}
