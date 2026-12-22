/**
 * NativeHfdlMap.tsx — ★★★ 12-15 THE HFDL MAP ON MAPLIBRE NATIVE (an UberSDR's HFDL addon: the aircraft reporting by HF data
 * link and the ground stations they talk to). It replaces the WebView page for kind 'hfdl' (the page stays the fallback:
 * NATIVE MAPS off, a fallback tier, or this map failing to start — onFail).
 *
 * ★★★ THE SAME BRIDGE AS THE PAGE: `call(fn, …)` for __cardsCtl (AUTO = SNAP, follow the latest flight; FIT = every aircraft
 *     and the receiver), __cardsZoom, __cardsKey, __credits, __pageFocus, __amListWH, __cardsArea — and the page's messages
 *     back (cardsState, mapTap, legend, pageRows). React Native polls the addon itself (the page's hostFetch): /aircraft every
 *     5 s, /groundstations after each, /api/description once for the receiver.
 * ★★ WHAT IS DRAWN (hfdlFeatures.ts, the page's own rules): aircraft by AGE, turned to their track; stations by SIGNAL, a ✕
 *    when silent; the LATEST FLIGHT glowing (and its station), its pill at the foot ("callsign via station · age" — a tap frames
 *    it and opens its card), rings on arrival; SNAP frames the flight and its station.
 * ★★ The cards sit in MapChrome's card room (PopCardView); the pill stands above the LIST and inside the safe area.
 */
/* eslint-disable @typescript-eslint/no-explicit-any */
import React, { forwardRef, useEffect, useImperativeHandle, useMemo, useRef, useState } from 'react';
import { PixelRatio, Platform, Pressable, StyleSheet, Text, View } from 'react-native';
import AsyncStorage from '@react-native-async-storage/async-storage';
import { Camera, Images, Map as MLMap, type CameraRef, type MapRef } from '@maplibre/maplibre-react-native';
import { Src, Lyr, geoJsonOf, useMapFps } from './mlSource';
import { probeRender } from '../../mapkit/mapProbe';
import { useMapAway } from './useMapAway';
import { SnapHome } from '../../mapkit/mapSnap';
import { nightRing } from '../../mapkit/nativeMapStyle';
import { EMPTY_FC, fcSig, mppOf, project, rxFeature, rxSvg, type View as MapView } from '../../mapkit/airSeaFeatures';
import { frameVerdict, onMapWords, type TierParams } from '../../mapkit/mapTier';
import {
  AC_TONES, GS_TONES, acImg, gsImg, acToneIx, gsToneIx, hfAcSvg, hfGsSvg, hfdlAircraftClean, hfdlGroundClean, rxOfDescription, hfdlLatest, hfdlAcFeatures,
  hfdlGsFeatures, hfdlAcCard, hfdlGsCard, hfdlToast, hfdlAge, hfdlRows, hfdlSnapBox, hfdlLegendHtml, HFDL_SNAP_MAX_GL, HFDL_FIT_MAX_GL, HFDL_FLY_GL, HFDL_FOCUS_GL,
  type HfAc, type HfGs,
} from '../../mapkit/hfdlFeatures';
import { legendFromHtml } from '../../mapkit/trackLegend';
import { clientMapRows } from '../../utils/mapCeiling';
import { hostJson } from '../../services/spotMapFeed';
import { acRaster, svgRaster } from './iconRaster';
import { BASE_ICONS, useBasemapStyle } from './basemap';
import { AutoFit } from './autoFit';
import PopCardView, { type CardArea } from './PopCardView';
import type { NativeTrackHandle } from './NativeTrackMap';
import { GLOW_FADE, useGlowBreath, PULSE_OK, PulseGlows, PulseRings, useSnapLit } from './SnapMarks';

export type NativeHfdlHandle = NativeTrackHandle;
export interface NativeHfdlProps {
  /** the instance (UberSDR) the addon is on */
  baseUrl: string;
  /** the receiver's place when the screen knows it; else /api/description */
  rx: { lat: number; lon: number } | null;
  /** the map's ink (MapOverlay ink.x — '255,180,60' on the aviation maps) */
  inkRgb: string;
  insets: { top: number; bottom: number; left: number; right: number };
  tier: TierParams;
  onMessage: (m: Record<string, unknown>) => void;
  onBudget: (words: string) => void;
  onFail: (why: string) => void;
  onReady?: () => void;
  onSlow: () => void;
}

const SNAP_KEY = 'lsv_hfdl_snap';   // ★ the page's localStorage key, kept on this device
const MONO = Platform.select({ ios: 'Menlo', android: 'monospace', default: 'monospace' });

const NativeHfdlMap = forwardRef<NativeHfdlHandle, NativeHfdlProps>(function NativeHfdlMap(p, ref) {
  probeRender('NativeHfdlMap');   // ★ dev only (mapProbe)
  const { style, firstSymbol } = useBasemapStyle('aero', p.onFail);
  const mapFps = useMapFps();   // ★★★ 12-21 ≤30, FRAME RATE obeyed (mlSource.ts)
  const camRef = useRef<CameraRef>(null), mapRef = useRef<MapRef>(null);
  const pr = useRef(p); pr.current = p;
  const scale = Math.min(3, Math.max(1, PixelRatio.get()));
  const view = useRef<MapView | null>(null);
  const size = useRef({ w: 0, h: 0 });
  const [, setViewTick] = useState(0);
  const ink = (a: number) => `rgba(${p.inkRgb},${a})`;

  // ── THE FEEDS ──
  const [rxFetched, setRxFetched] = useState<{ lat: number; lon: number } | null>(null);
  useEffect(() => {
    if (p.rx) return;
    let live = true;
    hostJson(p.baseUrl, '/api/description').then((d) => { if (live) setRxFetched(rxOfDescription(d)); });
    return () => { live = false; };
  }, [p.baseUrl, !!p.rx]);   // eslint-disable-line react-hooks/exhaustive-deps
  const rx = p.rx ?? rxFetched;
  const rxRef = useRef(rx); rxRef.current = rx;
  const [ac, setAc] = useState<HfAc[]>([]);
  const [gs, setGs] = useState<HfGs[]>([]);
  const [failed, setFailed] = useState(false);
  useEffect(() => {
    let live = true;
    const poll = async () => {
      const a = await hostJson(p.baseUrl, '/addon/hfdl/aircraft');
      if (!live) return;
      if (a == null) { setFailed(true); return; }
      setFailed(false);
      setAc(hfdlAircraftClean(a));
      const g = await hostJson(p.baseUrl, '/addon/hfdl/groundstations');
      if (live && g != null) setGs(hfdlGroundClean(g));
    };
    void poll();
    const t = setInterval(() => { void poll(); }, 5000);
    return () => { live = false; clearInterval(t); };
  }, [p.baseUrl]);
  const gsNames = useMemo(() => new Map(gs.map((s) => [s.id, s.name])), [gs]);

  // ── SNAP (the MAP card's AUTO): follow the latest flight; remembered on this device ──
  const [snap, setSnap] = useState(true);
  const snapRef = useRef(snap); snapRef.current = snap;
  useEffect(() => { AsyncStorage.getItem(SNAP_KEY).then((v) => { if (v != null) setSnap(v === '1'); }).catch(() => {}); }, []);
  const setSnapSaved = (v: boolean) => { setSnap(v); AsyncStorage.setItem(SNAP_KEY, v ? '1' : '0').catch(() => {}); if (!v) homeOff(); };
  /* ★★ 12-16 SNAP goes HOME a few seconds after it lands (Stuart: "time out after a few seconds and return to the full zoomed
   *  out level rather than waiting for another signal") — the view the first flight left (mapSnap.ts SnapHome) */
  const home = useRef(new SnapHome<{ center: { lat: number; lon: number }; zoom: number }>());
  const homeT = useRef<ReturnType<typeof setTimeout> | null>(null);
  const homeOff = () => { home.current.touch(); if (homeT.current) { clearTimeout(homeT.current); homeT.current = null; } };

  // ── THE LATEST FLIGHT ──
  const [latest, setLatest] = useState<{ cs: string; gs: string; t: number; key: string; gsid: string | null } | null>(null);
  const latestRef = useRef(latest); latestRef.current = latest;
  const pendingFit = useRef<{ key: string; gsid: string | null } | null>(null);
  useEffect(() => {
    const l = hfdlToast(hfdlLatest(ac), gsNames);
    if (!l) return;
    const was = latestRef.current;
    if (!was || l.t > was.t) {
      setLatest(l);
      if (snapRef.current) pendingFit.current = { key: l.key, gsid: l.gsid };
    } else if (was.key === l.key && was.gs !== l.gs) setLatest({ ...was, gs: l.gs });   // ★ the station's name came after the flight
  }, [ac, gsNames]);
  useEffect(() => {   // ★ the page: the fit waits for the station list (fetchGS → pendingFit)
    const pf = pendingFit.current;
    if (!pf) return;
    pendingFit.current = null;
    fitToLatest(pf.key, pf.gsid);
  }, [gs]);   // eslint-disable-line react-hooks/exhaustive-deps
  const [ageTick, setAgeTick] = useState(0);
  useEffect(() => { const t = setInterval(() => setAgeTick((x) => x + 1), 15_000); return () => clearInterval(t); }, []);
  void ageTick;

  // ── the selection (the page's open popup) ──
  const [sel, setSel] = useState<string | null>(null);   // 'ac:KEY' | 'gs:ID'
  const selAt = useRef(0);

  // ── pictures: 4 aircraft tones × glow, 4 station tones × glow ──
  const images = useRef<Record<string, { source: unknown; sdf?: boolean }>>({ ...BASE_ICONS });
  const [imagesV, setImagesV] = useState(0);
  useEffect(() => {
    const put = (id: string, r: { uri: string; scale: number } | null) => { if (r) images.current = { ...images.current, [id]: { source: { uri: r.uri, scale: r.scale } } }; };
    put('rx', svgRaster('rx', rxSvg(), 22, 22, scale));
    AC_TONES.forEach((t, i) => { put(acImg(i, false), svgRaster(acImg(i, false), hfAcSvg(i), 26, 26, scale)); put(acImg(i, true), acRaster(acImg(i, true), hfAcSvg(i), t.rgb, true, scale)); });
    GS_TONES.forEach((t, i) => { put(gsImg(i, false), svgRaster(gsImg(i, false), hfGsSvg(i), 30, 36, scale)); put(gsImg(i, true), acRaster(gsImg(i, true), hfGsSvg(i), t.rgb, true, scale)); });
    setImagesV((x) => x + 1);
  }, []);   // eslint-disable-line react-hooks/exhaustive-deps
  void imagesV;

  // ── THE FEATURES (the tier's ceiling: "N of M on the map"; sent only when they change) ──
  const acL = useRef<any>(null), gsL = useRef<any>(null);
  const keep = <T extends { features: any[] },>(r: { current: { sig: string; v: T } | null }, v: T): T => {
    const sig = fcSig(v, 1e-6), last = r.current;
    if (last && last.sig === sig) return last.v;
    r.current = { sig, v }; return v;
  };
  const selAc = sel?.startsWith('ac:') ? sel.slice(3) : null, selGs = sel?.startsWith('gs:') ? sel.slice(3) : null;
  const drawn = useMemo(() => {
    const max = p.tier.maxMarkers;
    if (ac.length <= max) return ac;
    // ★ the newest kept first (the latest, the picked always)
    const keepK = new Set([latest?.key, selAc].filter(Boolean) as string[]);
    return [...ac.filter((a) => keepK.has(a.key)), ...ac.filter((a) => !keepK.has(a.key)).sort((a, b) => b.lastSeen - a.lastSeen)].slice(0, max);
  }, [ac, p.tier.maxMarkers, latest?.key, selAc]);   // eslint-disable-line react-hooks/exhaustive-deps
  const budgetWords = drawn.length < ac.length ? onMapWords(drawn.length, ac.length) : '';
  useEffect(() => { pr.current.onBudget(budgetWords); }, [budgetWords]);
  const acFc = useMemo(() => keep(acL, hfdlAcFeatures(drawn, latest?.key ?? null, selAc) as any), [drawn, latest?.key, selAc, ageTick]);   // eslint-disable-line react-hooks/exhaustive-deps
  const gsFc = useMemo(() => keep(gsL, hfdlGsFeatures(gs, latest?.gsid ?? null, selGs) as any), [gs, latest?.gsid, selGs]);   // eslint-disable-line react-hooks/exhaustive-deps
  const rxFc = useMemo(() => rxFeature(rx), [rx?.lat, rx?.lon]);   // eslint-disable-line react-hooks/exhaustive-deps
  const [night, setNight] = useState(() => nightFcOf());
  useEffect(() => { const t = setInterval(() => setNight(nightFcOf()), 60_000); return () => clearInterval(t); }, []);

  // ── THE GLOW's breath (the page's 1.2 s pulse) and the RINGS on arrival (×3, 1.4 s) — only where the tier animates ──
  const lit = useSnapLit(latest ? `${latest.key}|${(latest as { t?: unknown }).t ?? ''}|${latest.gsid ?? ''}` : '');   // ★★★ 12-17 the marks time out (SnapMarks useSnapLit)
  const glowFc = useMemo(() => {
    const f: GeoJSON.Feature[] = [];
    if (!lit) return { type: 'FeatureCollection', features: f } as GeoJSON.FeatureCollection;
    const a = latest ? ac.find((x) => x.key === latest.key) : null;
    if (a) f.push({ type: 'Feature', properties: { c: `rgb(${AC_TONES[acToneIx(a.lastSeen)].rgb})` }, geometry: { type: 'Point', coordinates: [a.lon, a.lat] } });
    const g = latest?.gsid != null ? gs.find((x) => x.id === latest.gsid) : null;
    if (g) f.push({ type: 'Feature', properties: { c: `rgb(${GS_TONES[gsToneIx(g.sig)].rgb})`, gs: 1 }, geometry: { type: 'Point', coordinates: [g.lon, g.lat] } });
    return { type: 'FeatureCollection', features: f } as GeoJSON.FeatureCollection;
  }, [lit, latest?.key, latest?.gsid, ac, gs]);   // eslint-disable-line react-hooks/exhaustive-deps
  // ★★ 12-15 the glow's breath stops while the app is in the background (MapLibre draws nothing there)
  // ★★★ 12-17 the breath is MapLibre's own fade, flipped every 0.6 s (SnapMarks useGlowBreath) — no longer a 10 Hz JS clock
  const [awayV, setAwayV] = useState(0);
  const away = useMapAway(() => setAwayV((x) => x + 1));
  const breath = useGlowBreath(!PULSE_OK && p.tier.animate && glowFc.features.length > 0 && !away.current, undefined, 0);   // awayV re-renders on leave/return
  /* ★★★ 12-17 THE RINGS ARE MAPLIBRE'S TRANSITION (SnapMarks' twin, Stuart 12-17 "could old code be the cause"): a 66 ms
   *  setInterval set a new radius / opacity 15 times a second through MapLibre RN — each a render + a style across the
   *  bridge (the heap creep with the map open). Now per pulse: 'a' small and bright, no transition; then 'b' (ph 1)
   *  large and clear, MapLibre drawing the 1.4 s grow-and-fade itself. Same 13 → 39 px, 0.8 → 0, three times. */
  const [rings, setRings] = useState<{ fc: GeoJSON.FeatureCollection; ph: number } | null>(null);
  const ringIv = useRef<ReturnType<typeof setTimeout>[] | null>(null);
  const ringSeq = useRef(0);
  const [pRings, setPRings] = useState<{ fc: GeoJSON.FeatureCollection; seq: number } | null>(null);
  const startRings = (acKey: string, gsid: string | null) => {
    if (ringIv.current) { ringIv.current.forEach(clearTimeout); ringIv.current = null; }
    if (!pr.current.tier.animate) { setRings(null); return; }
    const a = acNow.current.find((x) => x.key === acKey), g = gsid != null ? gsNow.current.find((x) => x.id === gsid) : null;
    const f: GeoJSON.Feature[] = [];
    if (a) f.push({ type: 'Feature', properties: { c: `rgba(${AC_TONES[acToneIx(a.lastSeen)].rgb},0.85)` }, geometry: { type: 'Point', coordinates: [a.lon, a.lat] } });
    if (g) f.push({ type: 'Feature', properties: { c: `rgba(${GS_TONES[gsToneIx(g.sig)].rgb},0.85)` }, geometry: { type: 'Point', coordinates: [g.lon, g.lat] } });
    if (!f.length) return;
    const fcR = { type: 'FeatureCollection', features: f } as GeoJSON.FeatureCollection;
    if (PULSE_OK) { ringSeq.current++; setPRings({ fc: fcR, seq: ringSeq.current }); return; }   // ★★★ 12-17 Core Animation rings (VibePulse)
    const ts: ReturnType<typeof setTimeout>[] = [];
    for (let i = 0; i < 3; i++) {
      ts.push(setTimeout(() => setRings({ fc: fcR, ph: 0 }), i * 1400));
      ts.push(setTimeout(() => setRings({ fc: fcR, ph: 1 }), i * 1400 + 34));
    }
    ts.push(setTimeout(() => { ringIv.current = null; setRings(null); }, 3 * 1400));
    ringIv.current = ts;
  };
  useEffect(() => () => { if (ringIv.current) ringIv.current.forEach(clearTimeout); }, []);
  const acNow = useRef(ac); acNow.current = ac;
  const gsNow = useRef(gs); gsNow.current = gs;

  // ── THE CAMERA ──
  const fitRef = useRef<AutoFit | null>(null);
  if (!fitRef.current) fitRef.current = new AutoFit({
    view: () => view.current, cam: () => camRef.current, animate: () => pr.current.tier.animate, rx: () => rxRef.current, maxZoom: HFDL_FIT_MAX_GL,
    points: () => acNow.current.map((a) => ({ lat: a.lat, lon: a.lon })), onState: () => tell(true),
  });
  const fit = fitRef.current;
  fit.auto = 'off';   // ★ HFDL has no auto fit of its own: its AUTO is SNAP
  const ringAfter = useRef<ReturnType<typeof setTimeout> | null>(null);
  const fitToLatest = (key: string, gsid: string | null, stay = false) => {
    const a = acNow.current.find((x) => x.key === key);
    if (!a) return;
    if (homeT.current) { clearTimeout(homeT.current); homeT.current = null; }
    const v0 = view.current;
    home.current.leave(v0 ? { center: { lat: v0.lat, lon: v0.lon }, zoom: v0.zoom } : null);
    if (stay) homeOff();   // ★ the PILL pressed: they asked to see it — it stays
    const g = gsid != null ? gsNow.current.find((x) => x.id === gsid) : null;
    let ms = 800;
    if (g) {
      const cam = fit.camFor(hfdlSnapBox(a, g), 60, HFDL_SNAP_MAX_GL);
      if (cam) { ms = 900; fit.glide(cam.center, cam.zoom, false, ms); }
    } else fit.glide({ lat: a.lat, lon: a.lon }, HFDL_FLY_GL, false, ms);
    // ★ the rings once the move ends (the page's moveend)
    if (ringAfter.current) clearTimeout(ringAfter.current);
    ringAfter.current = setTimeout(() => { startRings(key, gsid); goHomeSoon(); }, pr.current.tier.animate ? ms + 100 : 0);
  };
  const goHomeSoon = () => {
    const H = home.current;
    H.landed(Date.now());
    const due = H.dueIn(Date.now());
    if (due == null) return;
    if (homeT.current) clearTimeout(homeT.current);
    homeT.current = setTimeout(() => {
      homeT.current = null;
      if (!snapRef.current) { H.touch(); return; }
      const h = H.take();
      if (h) fit.glide(h.center, h.zoom, false, 900);
    }, due);
  };
  useEffect(() => () => { if (ringAfter.current) clearTimeout(ringAfter.current); if (homeT.current) clearTimeout(homeT.current); }, []);
  // ★ the page's opening view: the receiver at Leaflet zoom 4 — once it is known (a remote one comes from /api/description)
  const opened = useRef(!!p.rx);
  useEffect(() => { if (rx && !opened.current && !latestRef.current) { opened.current = true; fit.glide(rx, 3, true); } }, [rx?.lat, rx?.lon]);   // eslint-disable-line react-hooks/exhaustive-deps

  const sig = useRef('');
  const tell = (force = false) => {
    const v = view.current;
    const o = { t: 'cardsState', auto: snapRef.current ? 'on' : 'off', aircraft: false, autoOk: true, mpp: v ? Math.round(mppOf(v) * 100) / 100 : 0 };
    const s = JSON.stringify(o);
    if (!force && s === sig.current) return;
    sig.current = s; pr.current.onMessage(o);
  };
  useEffect(() => { tell(true); }, [snap]);   // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => { const t = setInterval(() => tell(false), 1000); return () => clearInterval(t); }, []);   // eslint-disable-line react-hooks/exhaustive-deps

  // ── THE LIST's rows (pageRowsTell) ──
  const rowsSig = useRef('');
  useEffect(() => {
    const r = hfdlRows(ac, rx, clientMapRows()), s = JSON.stringify(r);
    if (s !== rowsSig.current) { rowsSig.current = s; pr.current.onMessage({ t: 'pageRows', n: r.n, rows: r.rows }); }
  }, [ac, rx?.lat, rx?.lon]);   // eslint-disable-line react-hooks/exhaustive-deps

  // ── THE BRIDGE ──
  const [area, setArea] = useState<CardArea>({ t: 10, r: 10, b: 10, l: 10 });
  const [foot, setFoot] = useState({ w: 0, h: 0, x: 0 });
  useImperativeHandle(ref, () => ({
    call: (fn: string, ...a: unknown[]) => {
      const v = view.current;
      switch (fn) {
        case '__cardsCtl': {
          const k = String(a[0]);
          if (k === 'auto') setSnapSaved(!snapRef.current);
          else if (k === 'fit') { const pts = acNow.current.map((x) => ({ lat: x.lat, lon: x.lon })); const r = rxRef.current; if (r) pts.push(r); const c = fit.camFor(pts, 40, HFDL_FIT_MAX_GL); if (c) fit.glide(c.center, c.zoom, false, 900); }
          else if (k === 'centre') { const r = rxRef.current; if (r && v) fit.glide(r, Math.max(v.zoom, 4), false, 600); }
          tell(true); return;
        }
        case '__cardsZoom': if (v) camRef.current?.zoomTo(Math.max(0, Math.min(14, v.zoom + (Number(a[0]) > 0 ? 1 : -1))), { duration: 300 }); return;
        case '__cardsKey': if (a[0]) pr.current.onMessage({ t: 'legend', items: legendFromHtml(hfdlLegendHtml()) }); return;
        case '__credits': void mapRef.current?.showAttribution().catch(() => {}); return;
        case '__cardShut': setSel(null); return;   // ★★★ 12-15 the folded LIST's chip pressed: the card gives way
        case '__cardsArea': setArea({ t: Math.max(0, Number(a[0]) || 0), r: Math.max(0, Number(a[1]) || 0), b: Math.max(0, Number(a[2]) || 0), l: Math.max(0, Number(a[3]) || 0) }); return;
        case '__amListWH': setFoot({ w: Math.max(0, Number(a[0]) || 0), h: Math.max(0, Number(a[1]) || 0), x: Math.max(0, Number(a[2]) || 0) }); fit.footprint(Number(a[0]) || 0, Number(a[1]) || 0); return;
        case '__pageFocus': {
          const k = String(a[0] ?? ''), x = acNow.current.find((q) => q.key === k);
          if (!x) return;
          fit.glide({ lat: x.lat, lon: x.lon }, Math.max(v?.zoom ?? 0, HFDL_FOCUS_GL), false, 600);
          selAt.current = Date.now(); setSel('ac:' + k); return;
        }
        default: return;
      }
    },
  }));

  // ── the card ──
  const card = (() => {
    if (!sel) return null;
    if (sel.startsWith('ac:')) { const a = ac.find((x) => x.key === sel.slice(3)); return a ? { card: hfdlAcCard(a, gsNames, rx, ink(0.95)), at: a } : null; }
    const g = gs.find((x) => x.id === sel.slice(3)); return g ? { card: hfdlGsCard(g, rx, ink(0.95)), at: g } : null;
  })();
  const cardAt = card && view.current ? project(view.current, card.at.lat, card.at.lon) : null;
  // ★★★ 12-15 MapChrome hears the card open / shut: where there is no room beside the LIST, the LIST folds under it
  const cardOpen = !!card;
  useEffect(() => { pr.current.onMessage({ t: 'itemCard', open: cardOpen }); }, [cardOpen]);
  useEffect(() => () => pr.current.onMessage({ t: 'itemCard', open: false }), []);

  const checked = useRef(false);
  const startCheck = () => {
    if (checked.current) return;
    checked.current = true;
    const ivs: number[] = []; let last = 0, t0 = 0;
    const step = (t: number) => { if (last) ivs.push(t - last); last = t; if (!t0) t0 = t; if (t - t0 < 5000) requestAnimationFrame(step); else if (frameVerdict(ivs) === 'slow') pr.current.onSlow(); };
    setTimeout(() => requestAnimationFrame(step), 1500);
  };
  const onRegion = (e: any, done: boolean) => {
    const s = e?.nativeEvent ?? e;
    if (!s?.center) return;
    if (s.userInteraction) homeOff();   // ★★ 12-16 a hand on the map: the view is theirs, no going home
    view.current = { lat: s.center[1], lon: s.center[0], zoom: s.zoom, w: size.current.w, h: size.current.h };
    if (sel || done) setViewTick((x) => x + 1);
    if (done) tell();
  };
  const press = (f: GeoJSON.Feature | undefined) => { const k = (f?.properties as any)?.k; if (typeof k === 'string') { selAt.current = Date.now(); setSel(k); } };
  const tapPill = () => {
    const l = latestRef.current;
    if (!l) return;
    fitToLatest(l.key, l.gsid, true);
    selAt.current = Date.now(); setSel('ac:' + l.key);   // ★ and its card, now (Stuart 2026-09-28)
  };

  if (!style) return <View style={StyleSheet.absoluteFill} />;
  const ins = p.insets;
  // ★ the pill: the foot of the map, above the LIST when it is open (the page's body.amL), clear of the zoom stack (right 52)
  //   ★★ 12-15 (Stuart, Mac): on a wide map the LIST is a COLUMN down the left, its footprint nearly the map's height — lifting
  //   the pill over it put it mid-screen. A column (taller than half the map) moves the pill RIGHT of it instead, kept at the
  //   foot, centred in the map that is left; only a drawer across the foot lifts it.
  const listCol = foot.h > 0 && size.current.h > 0 && foot.h > size.current.h * 0.5;
  const pillBottom = foot.h > 0 && !listCol ? foot.h + 18 : Math.max(10, ins.bottom);
  const pillLeft = listCol ? Math.max(10 + ins.left, foot.x + 10) : Math.max(10, ins.left);
  const ringR = rings ? 13 + rings.ph * 26 : 0, ringO = rings ? 0.8 * (1 - rings.ph) : 0;
  const ringT = rings?.ph === 1 ? { duration: 1400 - 34, delay: 0 } : { duration: 0, delay: 0 };
  return (
    <View style={StyleSheet.absoluteFill} onLayout={(e) => { size.current = { w: e.nativeEvent.layout.width, h: e.nativeEvent.layout.height }; if (view.current) { view.current.w = size.current.w; view.current.h = size.current.h; } }}>
      <MLMap ref={mapRef} style={StyleSheet.absoluteFill} mapStyle={geoJsonOf(style)} preferredFramesPerSecond={mapFps} attribution={false} logo={false} compass={false} touchRotate={false} touchPitch={false}
        onDidFailLoadingMap={() => p.onFail('map failed to load')}
        onDidFinishLoadingMap={() => { startCheck(); setTimeout(() => pr.current.onReady?.(), 0); mapRef.current?.getViewState().then((vs) => onRegion({ center: vs.center, zoom: vs.zoom }, true), () => {}); }}
        onRegionIsChanging={(e) => onRegion(e, false)}
        onRegionDidChange={(e) => onRegion(e, true)}
        onPress={() => { if (Date.now() - selAt.current < 400) return; setSel(null); pr.current.onMessage({ t: 'mapTap' }); }}>
        {/* ★ the page's opening: the receiver at Leaflet zoom 4 (GL 3), else the world */}
        <Camera ref={camRef} initialViewState={rx ? { center: [rx.lon, rx.lat], zoom: 3 } : { center: [0, 30], zoom: 1 }} minZoom={1} maxZoom={14} />
        <Images images={images.current as any} />
        <Src id="vs-night" data={night}>
          <Lyr id="vs-night" type="fill" beforeId={firstSymbol} paint={{ 'fill-color': '#000', 'fill-opacity': 0.28, 'fill-antialias': false }} />
        </Src>
        {PULSE_OK && <PulseGlows fc={p.tier.animate ? glowFc : EMPTY_FC} animate={p.tier.animate && !away.current} idp="hf" />}
        {PULSE_OK && <PulseRings fc={pRings?.fc ?? null} seq={pRings?.seq ?? 0} animate={p.tier.animate} idp="hf" />}
        <Src id="hf-glow" data={p.tier.animate && !PULSE_OK ? glowFc : EMPTY_FC}>
          <Lyr id="hf-glow" type="circle" paint={{ 'circle-radius': ['case', ['has', 'gs'], 30, 26] as any, 'circle-color': ['get', 'c'], 'circle-blur': 0.8, 'circle-opacity': 0.35 + 0.5 * breath, 'circle-opacity-transition': GLOW_FADE, 'circle-translate': [0, 0] }} />
        </Src>
        {/* ★★ 12-16 the TARGET RING, on every tier (SnapMarks' — "very difficult to see what the zoom is trying to highlight") */}
        <Src id="hf-target" data={glowFc}>
          <Lyr id="hf-target-edge" type="circle" paint={{ 'circle-radius': ['case', ['has', 'gs'], 25, 22] as any, 'circle-color': 'rgba(0,0,0,0)', 'circle-stroke-color': 'rgba(0,0,0,0.7)', 'circle-stroke-width': 6 }} />
          <Lyr id="hf-target" type="circle" paint={{ 'circle-radius': ['case', ['has', 'gs'], 25, 22] as any, 'circle-color': 'rgba(0,0,0,0)', 'circle-stroke-color': '#ffffff', 'circle-stroke-width': 3 }} />
        </Src>
        <Src id="hf-gs" data={gsFc} onPress={(e) => { e.stopPropagation(); press(e.nativeEvent.features?.[0]); }}>
          <Lyr id="hf-gs" type="symbol" layout={{ 'icon-image': ['get', 'img'], 'icon-anchor': 'bottom', 'icon-allow-overlap': true, 'icon-ignore-placement': true }} />
        </Src>
        <Src id="hf-ac" data={acFc} onPress={(e) => { e.stopPropagation(); press(e.nativeEvent.features?.[0]); }}>
          <Lyr id="hf-ac" type="symbol" layout={{ 'icon-image': ['get', 'img'], 'icon-rotate': ['get', 'rot'], 'icon-rotation-alignment': 'map', 'icon-allow-overlap': true, 'icon-ignore-placement': true, 'symbol-sort-key': ['get', 'z'] }} />
        </Src>
        <Src id="hf-rings" data={rings?.fc ?? EMPTY_FC}>
          <Lyr id="hf-rings" type="circle" paint={{ 'circle-radius': ringR, 'circle-radius-transition': ringT, 'circle-color': 'rgba(0,0,0,0)', 'circle-stroke-color': ['get', 'c'], 'circle-stroke-width': 2, 'circle-stroke-opacity': ringO, 'circle-stroke-opacity-transition': ringT }} />
        </Src>
        <Src id="hf-rx" data={rxFc}>
          <Lyr id="hf-rx" type="symbol" layout={{ 'icon-image': 'rx', 'icon-anchor': 'bottom', 'icon-allow-overlap': true, 'icon-ignore-placement': true }} />
        </Src>
      </MLMap>
      {card && <PopCardView card={card.card} at={cardAt} area={area} w={size.current.w} h={size.current.h} onClose={() => setSel(null)}
        theme={{ bg: 'rgba(9,6,2,0.94)', border: ink(0.30) }} />}
      {latest && (
        <View pointerEvents="box-none" style={[st.pill, { bottom: pillBottom, left: pillLeft, right: 52 + ins.right }]}>
          <Pressable onPress={tapPill} accessibilityRole="button" accessibilityLabel={`Latest flight ${latest.cs}${latest.gs ? ' via ' + latest.gs : ''}, ${hfdlAge(latest.t, Date.now())}. Show it`}
            style={[st.pillIn, { borderColor: ink(0.30) }]}>
            <Text style={[st.tf, { color: ink(1) }]}>{latest.cs}</Text>
            {!!latest.gs && <Text style={[st.tg, { color: ink(0.70) }]} numberOfLines={1}>{'via ' + shortStation(latest.gs, size.current.w)}</Text>}
            <Text style={[st.ta, { color: ink(0.60) }]}>{hfdlAge(latest.t, Date.now())}</Text>
          </Pressable>
        </View>
      )}
      {failed && !ac.length && (
        <View pointerEvents="none" style={[st.note, { top: area.t }]}><Text style={st.noteTxt}>{'HFDL: no answer from this receiver’s HFDL addon'}</Text></View>
      )}
      {!!budgetWords && <View pointerEvents="none" style={[st.note, { top: area.t + (failed && !ac.length ? 36 : 0) }]}><Text style={st.noteTxt}>{budgetWords}</Text></View>}
    </View>
  );
});
export default React.memo(NativeHfdlMap);

/** ★★ the page's fitToastStation: a long station shortens to its first part before it ellipsises (a narrow screen) */
function shortStation(gs: string, w: number): string {
  if (w >= 560 || gs.length <= 18) return gs;
  return String(gs).split(',')[0].trim() || gs;
}
function nightFcOf(): GeoJSON.FeatureCollection {
  return { type: 'FeatureCollection', features: [{ type: 'Feature', properties: {}, geometry: { type: 'Polygon', coordinates: [nightRing(new Date())] } }] };
}

const st = StyleSheet.create({
  pill: { position: 'absolute', alignItems: 'center' },
  pillIn: { flexDirection: 'row', alignItems: 'baseline', maxWidth: '100%', backgroundColor: 'rgba(9,6,2,0.93)', borderWidth: 1, borderColor: 'rgba(255,160,0,0.30)',
            borderRadius: 20, paddingVertical: 6, paddingHorizontal: 14, overflow: 'hidden' },
  tf: { fontFamily: MONO, fontSize: 14, letterSpacing: 1, marginRight: 8 },
  tg: { fontFamily: MONO, fontSize: 13, letterSpacing: 1, flexShrink: 1, marginRight: 8 },
  ta: { fontFamily: MONO, fontSize: 12, letterSpacing: 1 },
  note: { position: 'absolute', alignSelf: 'center', backgroundColor: 'rgba(10,14,20,0.9)', paddingVertical: 6, paddingHorizontal: 10, borderRadius: 6 },
  noteTxt: { color: '#dfe7ef', fontFamily: MONO, fontSize: 12 },
});
