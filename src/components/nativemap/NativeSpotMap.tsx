/**
 * NativeSpotMap.tsx — ★★★ 12-15 THE SPOTS MAPS ON MAPLIBRE NATIVE: the AMATEUR / DIGI MODES map (kind 'digi' — an UberSDR's
 * digital spots, a VibeServer's stations with APRS, MESH and BEACONS, the app's own FT8 decoder's) and the CW spots map
 * (kind 'cw'). It replaces the WebView page for those kinds (the page stays the fallback: NATIVE MAPS off, a fallback tier,
 * or this map failing to start — onFail).
 *
 * ★★★ THE SAME BRIDGE AS THE PAGE. MapOverlay talks to it exactly as it talks to the page — the page's function names through
 *     `call(fn, …args)` (__cardsCtl, __cardsZoom, __cardsKey, __credits, __pageFocus, __digiSet, __amFocus, __amListWH,
 *     __amRoute, __cardsArea) — and it answers with the page's messages (cardsState, mapTap, credits, legend, pageRows, amStats,
 *     amStation, digiWindow, amRoute), so the MAP CARDS (MapChrome) are the WebView map's, unchanged. What the page was pushed
 *     as JSON (the spots on the app's own decoder, APRS, mesh / beacons, the overlay, the RADIO choices, the scope, SHOW, the
 *     BAND / MODE chips, the window) comes in as props.
 * ★★ WHAT IS DRAWN: src/mapkit/spotFeatures.ts — the page's own rules. ONE GeoJSON point per station, its circle in its
 *    properties; MapLibre's own clustering below the page's cluster zoom (DIGI_CLUSTER_ZOOM 7 = GL 6, 18 pt apart) — never a
 *    view per spot, never a count cap. The tier's ceiling ("N of M on the map" when it cuts — the LIST keeps every row).
 * ★★ THE POPUP sits in MapChrome's card room (__cardsArea) — never mid-screen, never under a cutout (PopCardView).
 */
/* eslint-disable @typescript-eslint/no-explicit-any */
import React, { forwardRef, useEffect, useImperativeHandle, useMemo, useRef, useState } from 'react';
import { PixelRatio, Platform, StyleSheet, Text, View } from 'react-native';
import { Camera, Images, Map as MLMap, type CameraRef, type MapRef } from '@maplibre/maplibre-react-native';
import { Src, Lyr, geoJsonOf, useMapFps } from './mlSource';
import { probeRender } from '../../mapkit/mapProbe';
import { useMapAway } from './useMapAway';
import { nightRing } from '../../mapkit/nativeMapStyle';
import { EMPTY_FC, fcSig, mppOf, project, rxFeature, rxSvg, type View as MapView } from '../../mapkit/airSeaFeatures';
import { frameVerdict, onMapWords, type TierParams } from '../../mapkit/mapTier';
import { meshRouteFeatures, meshRouteTicks, meshRouteFitPts } from '../../mapkit/trackFeatures';
import {
  SpotStore, FirstSeenMap, normSpot, spotPasses, spotFeatures, spotBudget, spotCard, spotRows, spotStats, statItemsOf, amStatsMsg, spotKeyOf,
  digiLegendItems, cwLegendHtml, modeStyleOf, aprsClean, aprsFeatures, aprsCard, amClean, meshFeatures, meshCard, beaconFeatures, beaconCard,
  overlayClean, spotFitPoints, amKeepOf, scopeRadiosOk, sessionOk, spotRowToData, CLUSTER_ZOOM_GL, CLUSTER_PX, SPOT_FIT_MAX_ZOOM_GL, SHOW_ALL,
  type MapSpot, type SpotFilter, type SpotScope, type SpotShow, type PopCard, type MeshPt, type BcnPt, type AprsPt,
} from '../../mapkit/spotFeatures';
import { legendFromHtml } from '../../mapkit/trackLegend';
import { clientMapRows } from '../../utils/mapCeiling';
import { APRS_LEGEND, aprsIcon } from '../../utils/aprsSymbols';
import type { SpotRow } from '../../services/DecoderClient';
import { SpotSocket, spotSocketUrl, hostJson } from '../../services/spotMapFeed';
import { rxOfDescription } from '../../mapkit/hfdlFeatures';
import { svgRaster } from './iconRaster';
import { BASE_ICONS, useBasemapStyle } from './basemap';
import { AutoFit } from './autoFit';
import PopCardView, { type CardArea } from './PopCardView';
import type { NativeTrackHandle } from './NativeTrackMap';

export type NativeSpotHandle = NativeTrackHandle;
export interface NativeSpotProps {
  kind: 'digi' | 'cw';
  /** an UberSDR / VibeServer's own spots: its /ws/dxcluster (the registered session). null = the app's own decoder (`pushed`). */
  remote: { wsBase: string; uuid: string; baseUrl: string } | null;
  /** the app's own decoder's spots (local) — every report the screen holds; the new ones are taken */
  pushed: readonly SpotRow[] | null;
  /** the receiver's place (local; a remote one is asked of /api/description) */
  rx: { lat: number; lon: number } | null;
  /** the MODE families (the page's FAMS: this server's spotModes, upper case) */
  fams: readonly string[];
  /** a VibeServer's station store: the HEARD IN window is the server's (digiWindow) */
  storeWin: boolean;
  /** the window shown (MAP CONTROLS → TIME), when storeWin */
  win: string | null;
  aprs: unknown[] | null; aprsFocus: string;
  amateur: unknown | null;
  overlay: unknown | null;
  /** the RADIO choices (logRadio.ts) — fewer than 2: no RADIO filter, the pick cleared */
  radios: Array<{ id: string; name?: string }> | null;
  scope: SpotScope; show: SpotShow;
  off: { band: readonly string[]; mode: readonly string[] };
  /** the station card exists (the popup's MESSAGES key) */
  msgsOk: boolean;
  tier: TierParams;
  onMessage: (m: Record<string, unknown>) => void;
  onBudget: (words: string) => void;
  onFail: (why: string) => void;
  onReady?: () => void;
  onSlow: () => void;
}

const FONT_B = ['JetBrains Mono Bold'];
const AGE_DEF = (kind: 'digi' | 'cw', storeWin: boolean) => (kind === 'digi' ? (storeWin ? '24h' : '2m') : '15m');
const AGE_OPTS = (kind: 'digi' | 'cw', storeWin: boolean) => (kind === 'digi' ? (storeWin ? ['2m', '15m', '1h', '24h', '7d', '30d', 'ALL'] : ['ALL', '2m', '5m', '15m', '30m', '1h']) : ['ALL', '15m', '30m', '1h', '3h']);
const MESH_INK = '#cfe8d5';

type Sel = { k: string; what: 'spot' | 'aprs' | 'mesh' | 'bcn' | 'ov' } | null;

const NativeSpotMap = forwardRef<NativeSpotHandle, NativeSpotProps>(function NativeSpotMap(p, ref) {
  probeRender('NativeSpotMap');   // ★ dev only (mapProbe)
  const cw = p.kind === 'cw';
  const { style, firstSymbol } = useBasemapStyle('spots', p.onFail);
  const mapFps = useMapFps();   // ★★★ 12-21 ≤30, FRAME RATE obeyed (mlSource.ts)
  const camRef = useRef<CameraRef>(null), mapRef = useRef<MapRef>(null), spotSrc = useRef<any>(null);
  const pr = useRef(p); pr.current = p;
  const scale = Math.min(3, Math.max(1, PixelRatio.get()));
  const view = useRef<MapView | null>(null);
  const size = useRef({ w: 0, h: 0 });
  const [viewTick, setViewTick] = useState(0);

  // ── the receiver: the screen's (local), else the server's /api/description (the page's addRx) ──
  const [rxFetched, setRxFetched] = useState<{ lat: number; lon: number } | null>(null);
  useEffect(() => {
    if (!p.remote || p.rx) return;
    let live = true;
    hostJson(p.remote.baseUrl, '/api/description').then((d) => { if (live) setRxFetched(rxOfDescription(d)); });
    return () => { live = false; };
  }, [p.remote?.baseUrl, !!p.rx]);   // eslint-disable-line react-hooks/exhaustive-deps
  const rx = p.rx ?? rxFetched;
  const rxRef = useRef(rx); rxRef.current = rx;

  // ── THE STORE: one spot per call|band|MODE (the page's spots / byKey), fed by the socket or the screen ──
  const store = useRef(new SpotStore());
  const seen = useRef(new FirstSeenMap());
  const [storeV, setStoreV] = useState(0);
  const bumpT = useRef<ReturnType<typeof setTimeout> | null>(null);
  /* ★★ 12-15 (Stuart, Mac: 50–100 % CPU, 2.3 GB on a 10,433-spot day) — the page's 0.4 s pass rebuilt + re-sent EVERY spot
   *  (and MapLibre re-clustered them all) 2.5×/s. Spots land in 15 s FT8/FT4 bursts: one pass per 2 s shows a new spot just as
   *  soon to the eye, and none runs while the camera moves (the Air & Sea lesson) — it waits for the camera to settle. */
  const camMoveAt = useRef(0);
  const awayStale = useRef(false);
  const away = useMapAway((a) => { if (!a && awayStale.current) { awayStale.current = false; setStoreV(store.current.v); } });
  const bump = () => {
    if (bumpT.current) return;
    // ★★ 12-15 nor while the app is in the background (MapLibre draws nothing there): the pass runs on the way back
    const go = () => { if (Date.now() - camMoveAt.current < 350) { bumpT.current = setTimeout(go, 400); return; } bumpT.current = null; if (away.current) { awayStale.current = true; return; } setStoreV(store.current.v); };
    bumpT.current = setTimeout(go, 2000);
  };
  useEffect(() => () => { if (bumpT.current) clearTimeout(bumpT.current); }, []);
  useEffect(() => {
    if (!p.remote) return;
    const s = new SpotSocket(spotSocketUrl(p.remote.wsBase, p.remote.uuid), cw, (d) => { if (store.current.ingest(normSpot(d, cw, rxRef.current))) bump(); });
    return () => s.close();
  }, [p.remote?.wsBase, p.remote?.uuid, cw]);   // eslint-disable-line react-hooks/exhaustive-deps
  const injected = useRef(new Set<string>());
  useEffect(() => {
    if (p.remote || !p.pushed) return;
    let any = false;
    // ★ oldest first, so the newest ends at the head (the page took the screen's newest-first list in order: ingest unshifts)
    for (let i = p.pushed.length - 1; i >= 0; i--) {
      const s = p.pushed[i], k = `${s.time}-${s.call}-${s.freqHz}`;
      if (injected.current.has(k)) continue;
      injected.current.add(k);
      if (store.current.ingest(normSpot(spotRowToData(s), false, rxRef.current))) any = true;
    }
    if (any) bump();
  }, [p.pushed, !!p.remote]);   // eslint-disable-line react-hooks/exhaustive-deps

  // ── THE FILTERS (MAP CONTROLS: MODE / BAND / RADIO / the window — __digiSet; the chips, scope and SHOW are props) ──
  const [fl, setFl] = useState(() => ({ mode: 'ALL', band: 'ALL', radio: '', age: AGE_DEF(p.kind, p.storeWin) }));
  const flRef = useRef(fl); flRef.current = fl;
  const [forceOn, setForceOn] = useState<Partial<Record<'aprs' | 'mesh' | 'beacons', boolean>>>({});   // ★ a row asked for a layer that was off
  const showKey = JSON.stringify(p.show);   // ★ by value: a caller may hand a new object each render
  useEffect(() => { setForceOn({}); }, [showKey]);
  const show: SpotShow = { ...SHOW_ALL, ...p.show, ...forceOn };
  useEffect(() => {   // ★ the window (MAP CONTROLS → TIME): the age filter follows (__digiWin)
    if (!p.storeWin || !p.win) return;
    const v = p.win === 'all' ? 'ALL' : p.win;
    if (AGE_OPTS(p.kind, p.storeWin).includes(v)) setFl((f) => (f.age === v ? f : { ...f, age: v }));
  }, [p.win, p.storeWin]);   // eslint-disable-line react-hooks/exhaustive-deps
  const radiosOk = (p.radios ?? []).filter((r) => r && /^[0-9a-z]{1,16}$/.test(String(r.id || ''))).slice(0, 32);
  const radioOffered = radiosOk.length >= 2 && !(p.scope.mine && !p.scope.others);
  useEffect(() => { if (!radioOffered && fl.radio) setFl((f) => ({ ...f, radio: '' })); else if (fl.radio && !radiosOk.some((r) => r.id === fl.radio)) setFl((f) => ({ ...f, radio: '' })); }, [radioOffered, JSON.stringify(radiosOk)]);   // eslint-disable-line react-hooks/exhaustive-deps
  const offKey = JSON.stringify(p.off);
  const famsKey = p.fams.join(',');
  const filt = useMemo<SpotFilter>(() => ({
    cw, fams: p.fams, mode: fl.mode, band: fl.band, radio: fl.radio, age: fl.age,
    bOff: new Set(p.off.band.slice(0, 64).map((b) => String(b).slice(0, 12))), mOff: new Set(p.off.mode.slice(0, 64).map((m) => String(m).slice(0, 16).toUpperCase())),
    scope: p.scope, show,
  }), [cw, famsKey, fl, offKey, p.scope.mine, p.scope.others, p.scope.t0, show.spots]);   // eslint-disable-line react-hooks/exhaustive-deps
  const winNow = p.scope.t0 ? 'ALL' : (fl.age === 'ALL' ? 'all' : fl.age);   // the page's amWin (w0 with a session)
  // ★ the age filter refresh (the page's setInterval(rebuild, 30000))
  const [ageTick, setAgeTick] = useState(0);
  useEffect(() => { const t = setInterval(() => setAgeTick((x) => x + 1), 30_000); return () => clearInterval(t); }, []);

  // ── WHAT IS SHOWN ──
  const shownAll = useMemo(() => { const now = Date.now(); return store.current.spots.filter((s) => spotPasses(s, filt, seen.current, now)); }, [storeV, filt, ageTick]);
  const budgetN = spotBudget(p.tier.maxMarkers);
  const shown = useMemo(() => (shownAll.length > budgetN ? shownAll.slice(0, budgetN) : shownAll), [shownAll, budgetN]);
  const budgetWords = shown.length < shownAll.length ? onMapWords(shown.length, shownAll.length) : '';
  useEffect(() => { pr.current.onBudget(budgetWords); }, [budgetWords]);
  const aprs = useMemo(() => aprsClean(p.aprs, clientMapRows()), [p.aprs]);
  const aprsIn = useMemo(() => {
    const nowS = Math.round(Date.now() / 1000);
    return aprs.filter((a) => { const f = seen.current.at('aprs:' + a.key, null, nowS); return p.scope.t0 ? sessionOk(p.scope, f) : amKeepOf(a.age, winNow); });
  }, [aprs, p.scope.t0, winNow, ageTick]);   // eslint-disable-line react-hooks/exhaustive-deps
  const am = useMemo(() => amClean(p.amateur), [p.amateur]);
  const meshIn = useMemo(() => {
    const nowS = Math.round(Date.now() / 1000);
    return am.mesh.filter((x) => { const f = seen.current.at(x.key, x.fa != null ? nowS - x.fa : null, nowS); return scopeRadiosOk(p.scope, x.radios) && (!p.scope.t0 || sessionOk(p.scope, f)); })
      .filter((x) => amKeepOf(x.age, winNow));
  }, [am, p.scope.mine, p.scope.others, p.scope.t0, winNow, ageTick]);   // eslint-disable-line react-hooks/exhaustive-deps
  const bcnIn = useMemo(() => {
    const nowS = Math.round(Date.now() / 1000);
    return am.beacons.filter((x) => { const f = seen.current.at(x.key, null, nowS); return !p.scope.t0 || sessionOk(p.scope, f); }).filter((x) => amKeepOf(x.age, winNow));
  }, [am, p.scope.t0, winNow, ageTick]);   // eslint-disable-line react-hooks/exhaustive-deps
  const ov = useMemo(() => overlayClean(p.overlay, clientMapRows()), [p.overlay]);

  // ── the selection (the page's open popup) ──
  const [sel, setSel] = useState<Sel>(null);
  const selRef = useRef(sel); selRef.current = sel;

  // ── THE FEATURES (sent only when they change — fcSig) ──
  const keep = <T extends { features: any[] },>(r: { current: { sig: string; v: T } | null }, v: T): T => {
    const sig = fcSig(v, 1e-6), last = r.current;
    if (last && last.sig === sig) return last.v;
    r.current = { sig, v }; return v;
  };
  const spotsL = useRef<any>(null), aprsPL = useRef<any>(null), aprsTL = useRef<any>(null), meshL = useRef<any>(null), bcnL = useRef<any>(null), bcnLnL = useRef<any>(null);
  //   ★ no fcSig on the spots: `shown` only changes on a real pass (store / filter / age), and a signature over 10k spots
  //     cost as much as the send it saved
  const spotFc = useMemo(() => spotFeatures(shown, cw, null) as any, [shown, cw]);   // eslint-disable-line react-hooks/exhaustive-deps   // eslint-disable-line react-hooks/exhaustive-deps
  const images = useRef<Record<string, { source: unknown; sdf?: boolean }>>({ ...BASE_ICONS });
  const [imagesV, setImagesV] = useState(0);
  const addImage = (id: string, mk: () => { uri: string; scale: number } | null): boolean => {
    if (images.current[id]) return false;
    const r = mk();
    if (!r) return false;
    images.current = { ...images.current, [id]: { source: { uri: r.uri, scale: r.scale } } };
    return true;
  };
  useEffect(() => { addImage('rx', () => svgRaster('rx', rxSvg(), 22, 22, scale)); setImagesV((x) => x + 1); }, []);   // eslint-disable-line react-hooks/exhaustive-deps
  const aprsF = useMemo(() => {
    const f = show.aprs ? aprsFeatures(aprsIn, null) : { points: EMPTY_FC, trails: EMPTY_FC, svgs: new Map<string, string>() };
    let added = false;
    for (const [id, svg] of f.svgs) added = addImage(id, () => svgRaster(id, svg, 28, 28, scale)) || added;
    if (added) setTimeout(() => setImagesV((x) => x + 1), 0);
    return { points: keep(aprsPL, f.points as any), trails: keep(aprsTL, f.trails as any) };
  }, [aprsIn, show.aprs]);   // eslint-disable-line react-hooks/exhaustive-deps
  const meshFc = useMemo(() => keep(meshL, (show.mesh ? meshFeatures(meshIn, am.live === 'mesh', null) : EMPTY_FC) as any), [meshIn, show.mesh, am.live]);   // eslint-disable-line react-hooks/exhaustive-deps
  const bcnF = useMemo(() => {
    const f = show.beacons ? beaconFeatures(bcnIn, am.live === 'beacons', rx, null) : { points: EMPTY_FC, lines: EMPTY_FC };
    return { points: keep(bcnL, f.points as any), lines: keep(bcnLnL, f.lines as any) };
  }, [bcnIn, show.beacons, am.live, rx?.lat, rx?.lon]);   // eslint-disable-line react-hooks/exhaustive-deps
  const rxFc = useMemo(() => rxFeature(rx), [rx?.lat, rx?.lon]);   // eslint-disable-line react-hooks/exhaustive-deps
  const [night, setNight] = useState(() => nightFcOf());
  useEffect(() => { const t = setInterval(() => setNight(nightFcOf()), 60_000); return () => clearInterval(t); }, []);

  // ── THE LIST's rows, the STATS, the KEY (the page's pageRowsTell / amStatsTell / legTell) ──
  const rowsSig = useRef('');
  useEffect(() => {
    const t = setTimeout(() => {
      const r = spotRows(shownAll, clientMapRows()), sig = JSON.stringify(r);
      if (sig !== rowsSig.current) { rowsSig.current = sig; pr.current.onMessage({ t: 'pageRows', n: r.n, rows: r.rows }); }
    }, 700);
    return () => clearTimeout(t);
  }, [shownAll]);
  const famAll = useMemo(() => p.fams.map((m) => m.toUpperCase()), [famsKey]);   // eslint-disable-line react-hooks/exhaustive-deps
  const stats = useMemo(() => spotStats(statItemsOf(shownAll, famAll), rx), [shownAll, famAll, rx?.lat, rx?.lon]);   // eslint-disable-line react-hooks/exhaustive-deps
  const statsSig = useRef('');
  useEffect(() => {
    const t = setTimeout(() => {
      const ak = show.aprs ? aprs.filter((a) => a.km != null && Number.isFinite(a.km)).sort((a, b) => (b.km as number) - (a.km as number)) : [];
      const m = amStatsMsg(stats, ak.length ? { call: ak[0].call, km: ak[0].km as number } : null, aprs.length);
      if (cw) m.modes = [];   // ★ CW: one mode — no MODES section
      const sig = JSON.stringify(m);
      if (sig !== statsSig.current) { statsSig.current = sig; pr.current.onMessage(m); }
    }, 400);
    return () => clearTimeout(t);
  }, [stats, aprs, show.aprs, cw]);
  const legendOn = useRef(false);
  const legendItems = () => {
    if (cw) return legendFromHtml(cwLegendHtml());
    const rs = rxRef.current ? rxSvg().replace('width="22" height="22"', 'width="12" height="12"') : null;
    return digiLegendItems(stats.modeN, {
      modes: famAll.map((m) => { const s = modeStyleOf(m); return { m, colour: s.colour, ink: s.ink, letter: s.letter }; }), rxSvg: rs,
      aprs: { n: aprs.length, on: show.aprs && aprs.length > 0, leg: APRS_LEGEND.map((r) => ({ svg: aprsIcon(r, 16).html, words: r.words })) },
      overlay: ov ? { label: ov.label, colour: ov.colour } : null,
    });
  };
  const legSig = useRef('');
  const sendLegend = (force: boolean) => { const it = legendItems(), s = JSON.stringify(it); if (!force && s === legSig.current) return; legSig.current = s; pr.current.onMessage({ t: 'legend', items: it }); };
  useEffect(() => { if (legendOn.current) sendLegend(false); }, [stats, aprs.length, show.aprs, ov]);   // eslint-disable-line react-hooks/exhaustive-deps

  // ── THE CAMERA ──
  const fitRef = useRef<AutoFit | null>(null);
  if (!fitRef.current) fitRef.current = new AutoFit({
    view: () => view.current, cam: () => camRef.current, animate: () => pr.current.tier.animate, rx: () => rxRef.current, maxZoom: SPOT_FIT_MAX_ZOOM_GL,
    points: () => fitPtsRef.current(), onState: () => tell(true),
  });
  const fit = fitRef.current;
  const fitPtsRef = useRef<() => Array<{ lat: number; lon: number }>>(() => []);
  fitPtsRef.current = () => spotFitPoints(shown, aprsIn, meshIn, bcnIn, show, 'all');
  useEffect(() => { const t = setInterval(() => fit.tick(), 1000); return () => clearInterval(t); }, []);   // eslint-disable-line react-hooks/exhaustive-deps
  const flyTo = (lat: number, lon: number, zoomGL: number) => { const v = view.current; fit.pause(); fit.glide({ lat, lon }, Math.max(v?.zoom ?? 0, zoomGL), false, 800); };

  const sig = useRef('');
  const tell = (force = false) => {
    const v = view.current;
    const o = { t: 'cardsState', auto: fit.auto, aircraft: false, autoOk: true, mpp: v ? Math.round(mppOf(v) * 100) / 100 : 0 };
    const s = JSON.stringify(o);
    if (!force && s === sig.current) return;
    sig.current = s; pr.current.onMessage(o);
  };
  useEffect(() => { const t = setInterval(() => tell(false), 1000); return () => clearInterval(t); }, []);   // eslint-disable-line react-hooks/exhaustive-deps

  // ── THE MESH ROUTE (AMATEUR_JS amRouteShow) — a node chosen holds the view until its card closes ──
  const [route, setRoute] = useState<{ key: string; rt: any } | null>(null);
  const routeKey = useRef<string | null>(null);
  const held = useRef(false);
  const hold = () => { if (fit.auto === 'on') { fit.pause(); held.current = true; } else if (fit.auto === 'paused') held.current = true; };
  const release = () => { if (!held.current) return; held.current = false; fit.resume(); };
  const routeShow = (n: MeshPt | null) => {
    const was = routeKey.current;
    routeKey.current = null; setRoute(null);
    if (n && n.rt && was !== n.key) {
      routeKey.current = n.key; setRoute({ key: n.key, rt: n.rt }); hold();
      const pts = meshRouteFitPts(n.rt);
      if (pts.length > 1) setTimeout(() => { if (routeKey.current === n.key) { const c = fit.camFor(pts, 48, 10); if (c) { fit.pause(); fit.glide(c.center, c.zoom, false, pr.current.tier.animate ? 800 : 0); } } }, 60);
    }
    if (was !== routeKey.current) pr.current.onMessage({ t: 'amRoute', key: routeKey.current });
  };
  const [routeTick, setRouteTick] = useState(0);
  useEffect(() => {
    const n = meshRouteTicks(route?.rt ?? null);
    if (!n) { setRouteTick(0); return; }
    if (!pr.current.tier.animate) { setRouteTick(n); return; }
    let t = 1; setRouteTick(1);
    const iv = setInterval(() => { t++; setRouteTick(t); if (t >= n) clearInterval(iv); }, 300);
    return () => clearInterval(iv);
  }, [route]);
  const routeFc = useMemo(() => {
    const r = meshRouteFeatures(route?.rt ?? null, routeTick);
    let added = false;
    for (const im of r.images) added = addImage(im.id, () => svgRaster(im.id, im.svg, im.w, im.h, scale)) || added;
    if (added) setTimeout(() => setImagesV((x) => x + 1), 0);
    return r;
  }, [route, routeTick]);   // eslint-disable-line react-hooks/exhaustive-deps

  // ── PICKS ──
  const selAt = useRef(0);
  const pickSpot = (k: string) => { setSel({ k, what: 'spot' }); };
  const pickMesh = (k: string, fly: boolean) => {
    const n = am.mesh.find((x) => x.key === k); if (!n) return;
    selAt.current = Date.now();
    if (routeKey.current && routeKey.current !== n.key) routeShow(null);
    hold();
    if (fly) flyTo(n.lat, n.lon, 8);
    setSel({ k, what: 'mesh' });
    if (n.rt && routeKey.current !== n.key) routeShow(n);
  };
  const closeCard = () => {
    const was = selRef.current;
    setSel(null);
    if (was?.what === 'mesh' || held.current) { if (routeKey.current) routeShow(null); release(); }
  };
  const onFeature = (f: GeoJSON.Feature | undefined, what: 'spot' | 'aprs' | 'mesh' | 'bcn' | 'ov') => {
    const k = (f?.properties as any)?.k;
    if (typeof k !== 'string') return;
    if (what === 'mesh') { pickMesh(k, true); return; }
    if (selRef.current?.what === 'mesh') closeCard();
    setSel({ k, what });
  };
  const pressCluster = async (f: GeoJSON.Feature) => {
    const v = view.current;
    if (!v || f.geometry?.type !== 'Point') return;
    const c = (f.geometry as GeoJSON.Point).coordinates;
    // ★ digiClusterZoomIn: the badge's place, two steps in, never past the cluster zoom
    fit.pause(); fit.glide({ lat: c[1], lon: c[0] }, Math.min(CLUSTER_ZOOM_GL, v.zoom + 2), false, pr.current.tier.animate ? 500 : 0);
  };

  // ── the card ──
  const cardOf = (): { card: PopCard; at: { lat: number; lon: number } } | null => {
    const s = sel;
    if (!s) return null;
    if (s.what === 'spot') {
      const sp = store.current.byKey.get(s.k.replace(/^spot:/, '')); if (!sp) return null;
      return { card: spotCard(sp, store.current.tally(sp.call), p.msgsOk && !cw), at: { lat: sp.plat, lon: sp.plon } };
    }
    if (s.what === 'aprs') { const a = aprs.find((x) => 'aprs:' + x.key === s.k); return a ? { card: aprsCard(a), at: a } : null; }
    if (s.what === 'mesh') { const n = am.mesh.find((x) => x.key === s.k); return n ? { card: meshCard(n, routeKey.current === n.key, MESH_INK), at: n } : null; }
    if (s.what === 'bcn') { const b = am.beacons.find((x) => x.key === s.k); return b ? { card: beaconCard(b, MESH_INK), at: b } : null; }
    if (s.what === 'ov' && ov) {
      const f = ov.points.features.find((x) => (x.properties as any)?.k === s.k); if (!f) return null;
      const c = (f.geometry as GeoJSON.Point).coordinates;
      return { card: { key: s.k, title: String((f.properties as any)?.lb || ov.label), titleColour: ov.colour, titleSize: 13, lines: [], ink: ov.colour }, at: { lat: c[1], lon: c[0] } };
    }
    return null;
  };
  const cur = cardOf();
  // ★★★ 12-15 MapChrome hears the card open / shut: where there is no room beside the LIST, the LIST folds under it
  const curOpen = !!cur;
  useEffect(() => { pr.current.onMessage({ t: 'itemCard', open: curOpen }); }, [curOpen]);
  useEffect(() => () => pr.current.onMessage({ t: 'itemCard', open: false }), []);
  const [area, setArea] = useState<CardArea>({ t: 10, r: 10, b: 10, l: 10 });
  const cardAt = cur && view.current ? project(view.current, cur.at.lat, cur.at.lon) : null;
  const onCardKey = (id: string) => {
    if (id === 'msgs' && sel?.what === 'spot') {
      const sp = store.current.byKey.get(sel.k.replace(/^spot:/, ''));
      setSel(null);   // ★ the STATION card opens in its slot — the popup goes (never two cards)
      if (sp) pr.current.onMessage({ t: 'amStation', call: String(sp.call || '').slice(0, 16) });
      return;
    }
    if (id === 'route' && sel?.what === 'mesh') { const n = am.mesh.find((x) => x.key === sel.k); if (n) { selAt.current = Date.now(); routeShow(n); } }
  };

  // ── a focus that arrived before its station (the page's aprsWant) ──
  const aprsWant = useRef<string | null>(null);
  useEffect(() => {
    const w = aprsWant.current;
    if (!w) return;
    const f = aprs.find((x) => x.key === w || x.call === w);
    if (f) { aprsWant.current = null; fit.pause(); fit.glide({ lat: f.lat, lon: f.lon }, 8, false, 800); }
  }, [aprs]);   // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => { if (p.aprsFocus) { aprsWant.current = String(p.aprsFocus).slice(0, 40); setForceOn((o) => ({ ...o, aprs: true })); } }, [p.aprsFocus]);

  // ── THE BRIDGE ──
  const setAge = (v: string) => {
    setFl((f) => ({ ...f, age: v || 'ALL' }));
    if (pr.current.storeWin) { const w = v === 'ALL' ? 'all' : (v === '24h' || v === '7d' || v === '30d') ? v : '1h'; pr.current.onMessage({ t: 'digiWindow', w }); }
  };
  useImperativeHandle(ref, () => ({
    call: (fn: string, ...a: unknown[]) => {
      const v = view.current;
      switch (fn) {
        case '__cardsCtl': {
          const k = String(a[0]);
          if (k === 'auto') { held.current = false; fit.toggle(); }
          else if (k === 'fit') { held.current = false; fit.fit(); }
          else if (k === 'centre') { const r = rxRef.current; if (r && v) { fit.pause(); fit.glide(r, Math.max(v.zoom, 4), false, 600); } }
          tell(true); return;
        }
        case '__cardsZoom': if (v) { fit.pause(); camRef.current?.zoomTo(Math.max(0, Math.min(14, v.zoom + (Number(a[0]) > 0 ? 1 : -1))), { duration: 300 }); } return;
        case '__cardsKey': legendOn.current = !!a[0]; if (a[0]) sendLegend(true); return;
        case '__credits': void mapRef.current?.showAttribution().catch(() => {}); return;
        case '__cardsArea': setArea({ t: Math.max(0, Number(a[0]) || 0), r: Math.max(0, Number(a[1]) || 0), b: Math.max(0, Number(a[2]) || 0), l: Math.max(0, Number(a[3]) || 0) }); return;
        case '__amListWH': fit.footprint(Number(a[0]) || 0, Number(a[1]) || 0); return;
        case '__cardShut': closeCard(); return;   // ★★★ 12-15 the folded LIST's chip pressed: the card gives way
        case '__pageFocus': {
          const k = String(a[0] ?? '').replace(/^spot:/, ''), s = store.current.byKey.get(k);
          if (!s) return;
          flyTo(s.plat, s.plon, 4); pickSpot(k); return;
        }
        case '__amFocus': {
          const k = String(a[0] ?? '').slice(0, 120);
          fit.pause();
          if (k.startsWith('spot:')) { const sk = k.slice(5), s = store.current.byKey.get(sk); if (s) { flyTo(s.plat, s.plon, 4); pickSpot(sk); } return; }
          if (k.startsWith('aprs:')) { aprsWant.current = k.slice(5); setForceOn((o) => ({ ...o, aprs: true }));
            const f = aprs.find((x) => x.key === aprsWant.current || x.call === aprsWant.current); if (f) { aprsWant.current = null; fit.glide({ lat: f.lat, lon: f.lon }, 8, false, 800); } return; }
          if (k.startsWith('mesh:')) { setForceOn((o) => ({ ...o, mesh: true })); const n = am.mesh.find((x) => x.key === k); if (n) { flyTo(n.lat, n.lon, 8); setSel({ k, what: 'mesh' }); } return; }
          if (k.startsWith('bcn:')) { setForceOn((o) => ({ ...o, beacons: true })); const b = am.beacons.find((x) => x.key === k); if (b) { flyTo(b.lat, b.lon, 3); setSel({ k, what: 'bcn' }); } return; }
          return;
        }
        case '__amRoute': { const n = am.mesh.find((x) => x.key === String(a[0])); if (n) { selAt.current = Date.now(); routeShow(n); } return; }
        case '__digiSet': {
          const k = String(a[0]), val = String(a[1] == null ? '' : a[1]).slice(0, 20);
          if (k === 'mode') setFl((f) => ({ ...f, mode: val || 'ALL' }));
          else if (k === 'band') setFl((f) => ({ ...f, band: val || 'ALL' }));
          else if (k === 'radio') setFl((f) => ({ ...f, radio: val }));
          else if (k === 'age') setAge(val);
          return;
        }
        case '__digiWin': { const w = String(a[0]) === 'all' ? 'ALL' : String(a[0]); if (AGE_OPTS(pr.current.kind, pr.current.storeWin).includes(w)) setFl((f) => ({ ...f, age: w })); return; }
        default: return;   // __cardsBr / __legCheck: nothing on this map needs them
      }
    },
  }));

  // ── the first seconds' frames (one tier step down if it struggles) ──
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
    if (s.userInteraction) fit.pause();
    if (!done) camMoveAt.current = Date.now();
    view.current = { lat: s.center[1], lon: s.center[0], zoom: s.zoom, w: size.current.w, h: size.current.h };
    if (selRef.current) setViewTick((x) => x + 1);   // ★ the wide card rides the camera with its station
    if (done) { setViewTick((x) => x + 1); tell(); }
  };
  void viewTick; void imagesV;

  if (!style) return <View style={StyleSheet.absoluteFill} />;
  return (
    <View style={StyleSheet.absoluteFill} onLayout={(e) => { size.current = { w: e.nativeEvent.layout.width, h: e.nativeEvent.layout.height }; if (view.current) { view.current.w = size.current.w; view.current.h = size.current.h; } }}>
      <MLMap ref={mapRef} style={StyleSheet.absoluteFill} mapStyle={geoJsonOf(style)} preferredFramesPerSecond={mapFps} attribution={false} logo={false} compass={false} touchRotate={false} touchPitch={false}
        onDidFailLoadingMap={() => p.onFail('map failed to load')}
        onDidFinishLoadingMap={() => { startCheck(); setTimeout(() => pr.current.onReady?.(), 0); mapRef.current?.getViewState().then((vs) => onRegion({ center: vs.center, zoom: vs.zoom }, true), () => {}); }}
        onRegionIsChanging={(e) => onRegion(e, false)}
        onRegionDidChange={(e) => onRegion(e, true)}
        onPress={() => { if (Date.now() - selAt.current < 400) return; closeCard(); pr.current.onMessage({ t: 'mapTap' }); }}>
        <Camera ref={camRef} initialViewState={rx ? { center: [rx.lon, rx.lat], zoom: 3 } : { center: [0, 30], zoom: 1.5 }} minZoom={1} maxZoom={14} />
        <Images images={images.current as any} />
        <Src id="vs-night" data={night}>
          <Lyr id="vs-night" type="fill" beforeId={firstSymbol} paint={{ 'fill-color': '#000', 'fill-opacity': 0.28, 'fill-antialias': false }} />
        </Src>
        {ov && (
          <>
            <Src id="sm-ov-f" data={ov.fills}>
              <Lyr id="sm-ov-fill" type="fill" paint={{ 'fill-color': ov.colour, 'fill-opacity': 0.08 }} />
              <Lyr id="sm-ov-ring" type="line" paint={{ 'line-color': ov.colour, 'line-width': 1.5 }} />
            </Src>
            <Src id="sm-ov-l" data={ov.lines}>
              <Lyr id="sm-ov-line" type="line" paint={{ 'line-color': ov.colour, 'line-width': 2, 'line-opacity': 0.85 }} />
            </Src>
          </>
        )}
        <Src id="sm-aprs-t" data={aprsF.trails}>
          <Lyr id="sm-aprs-trail" type="line" paint={{ 'line-color': '#88CCEE', 'line-width': 1.5, 'line-opacity': 0.7 }} />
        </Src>
        <Src id="sm-bcn-l" data={bcnF.lines}>
          <Lyr id="sm-bcn-line" type="line" paint={{ 'line-color': '#d2a8ff', 'line-width': 1, 'line-opacity': 0.45, 'line-dasharray': [3, 5] }} />
        </Src>
        {/* ★★ THE SPOTS: one circle layer, their style in their properties; clustered below the page's cluster zoom */}
        <Src id="sm-spots" ref={spotSrc} data={spotFc} cluster clusterRadius={CLUSTER_PX} clusterMaxZoom={CLUSTER_ZOOM_GL - 1}
          onPress={(e) => {
            e.stopPropagation();
            const f = e.nativeEvent.features?.[0];
            if (!f) return;
            if ((f.properties as any)?.cluster) { void pressCluster(f); return; }
            onFeature(f, 'spot');
          }}>
          <Lyr id="sm-cl" type="circle" filter={['has', 'point_count']}
            paint={{ 'circle-radius': ['min', 17, ['+', 8, ['*', 1.2, ['/', ['ln', ['get', 'point_count']], ['ln', 2]]]]] as any,
                     'circle-color': '#ece6d2', 'circle-opacity': 0.93, 'circle-stroke-color': '#151515', 'circle-stroke-width': 1.5, 'circle-stroke-opacity': 0.95 }} />
          <Lyr id="sm-cl-n" type="symbol" filter={['has', 'point_count']}
            layout={{ 'text-field': ['case', ['>=', ['get', 'point_count'], 1000], ['concat', ['to-string', ['floor', ['/', ['get', 'point_count'], 1000]]], 'k'], ['to-string', ['get', 'point_count']]] as any,
                      'text-font': FONT_B, 'text-size': 10, 'text-allow-overlap': true, 'text-ignore-placement': true }}
            paint={{ 'text-color': '#000000' }} />
          <Lyr id="sm-spot" type="circle" filter={['!', ['has', 'point_count']]}
            layout={{ 'circle-sort-key': ['get', 't'] } as any}
            paint={{ 'circle-radius': ['get', 'r'], 'circle-color': ['get', 'c'], 'circle-opacity': ['get', 'fo'],
                     'circle-stroke-color': ['get', 's'], 'circle-stroke-width': ['get', 'sw'], 'circle-stroke-opacity': ['get', 'so'] }} />
          {!cw && (
            <Lyr id="sm-spot-l" type="symbol" filter={['all', ['!', ['has', 'point_count']], ['has', 'l']]}
              layout={{ 'text-field': ['get', 'l'], 'text-font': FONT_B, 'text-size': ['get', 'ls'], 'text-allow-overlap': true, 'text-ignore-placement': true, 'symbol-sort-key': ['get', 't'] }}
              paint={{ 'text-color': ['get', 'lc'] }} />
          )}
        </Src>
        <Src id="sm-aprs" data={aprsF.points} onPress={(e) => { e.stopPropagation(); onFeature(e.nativeEvent.features?.[0], 'aprs'); }}>
          <Lyr id="sm-aprs-img" type="symbol" filter={['has', 'img']} layout={{ 'icon-image': ['get', 'img'], 'icon-allow-overlap': true, 'icon-ignore-placement': true }} />
          <Lyr id="sm-aprs-dot" type="circle" filter={['!', ['has', 'img']]} paint={{ 'circle-radius': 9, 'circle-color': '#88CCEE', 'circle-opacity': 0.95, 'circle-stroke-color': '#1A1A1A', 'circle-stroke-width': 1.5 }} />
          <Lyr id="sm-aprs-a" type="symbol" filter={['!', ['has', 'img']]} layout={{ 'text-field': 'A', 'text-font': FONT_B, 'text-size': 10, 'text-allow-overlap': true, 'text-ignore-placement': true }} paint={{ 'text-color': '#000000' }} />
          <Lyr id="sm-aprs-lb" type="symbol" minzoom={7}
            layout={{ 'text-field': ['get', 'lb'], 'text-font': FONT_B, 'text-size': 10, 'text-anchor': 'top', 'text-offset': [0, 1.3], 'text-allow-overlap': false }}
            paint={{ 'text-color': '#e8eef5', 'text-halo-color': '#000', 'text-halo-width': 1.4 }} />
        </Src>
        <Src id="sm-mesh" data={meshFc} onPress={(e) => { e.stopPropagation(); selAt.current = Date.now(); onFeature(e.nativeEvent.features?.[0], 'mesh'); }}>
          <Lyr id="sm-mesh" type="circle" paint={{ 'circle-radius': ['get', 'r'], 'circle-color': ['get', 'c'], 'circle-opacity': ['get', 'fo'], 'circle-stroke-color': '#1A1A1A', 'circle-stroke-width': 1.2 }} />
          <Lyr id="sm-mesh-l" type="symbol" layout={{ 'text-field': 'M', 'text-font': FONT_B, 'text-size': 9, 'text-allow-overlap': true, 'text-ignore-placement': true }} paint={{ 'text-color': '#000000' }} />
        </Src>
        <Src id="sm-bcn" data={bcnF.points} onPress={(e) => { e.stopPropagation(); onFeature(e.nativeEvent.features?.[0], 'bcn'); }}>
          <Lyr id="sm-bcn" type="circle" paint={{ 'circle-radius': ['get', 'r'], 'circle-color': ['get', 'c'], 'circle-opacity': ['get', 'fo'], 'circle-stroke-color': '#1A1A1A', 'circle-stroke-width': 1.2 }} />
          <Lyr id="sm-bcn-l" type="symbol" layout={{ 'text-field': 'B', 'text-font': FONT_B, 'text-size': 9, 'text-allow-overlap': true, 'text-ignore-placement': true }} paint={{ 'text-color': '#000000' }} />
        </Src>
        {ov && (
          <Src id="sm-ov-p" data={ov.points} onPress={(e) => { e.stopPropagation(); onFeature(e.nativeEvent.features?.[0], 'ov'); }}>
            <Lyr id="sm-ov-pt" type="circle" paint={{ 'circle-radius': 6, 'circle-color': ov.colour, 'circle-opacity': 0.95, 'circle-stroke-color': '#1A1A1A', 'circle-stroke-width': 1.2 }} />
          </Src>
        )}
        {route && (
          <>
            <Src id="sm-route-l" data={routeFc.lines}>
              <Lyr id="sm-route-solid" type="line" filter={['==', ['get', 'd'], 0]} layout={{ 'line-cap': 'round', 'line-join': 'round' }} paint={{ 'line-color': ['get', 'c'], 'line-width': ['get', 'w'], 'line-opacity': ['get', 'o'] }} />
              <Lyr id="sm-route-dash" type="line" filter={['==', ['get', 'd'], 1]} paint={{ 'line-color': ['get', 'c'], 'line-width': ['get', 'w'], 'line-opacity': ['get', 'o'], 'line-dasharray': [8 / 3, 2] }} />
              <Lyr id="sm-route-gap" type="line" filter={['==', ['get', 'd'], 2]} paint={{ 'line-color': ['get', 'c'], 'line-width': ['get', 'w'], 'line-opacity': ['get', 'o'], 'line-dasharray': [1, 3.5] }} />
            </Src>
            <Src id="sm-route-a" data={routeFc.arrows}>
              <Lyr id="sm-route-a" type="symbol" layout={{ 'icon-image': ['get', 'img'], 'icon-rotate': ['get', 'rot'], 'icon-rotation-alignment': 'map', 'icon-allow-overlap': true, 'icon-ignore-placement': true }} paint={{ 'icon-opacity': ['get', 'op'] }} />
            </Src>
            <Src id="sm-route-b" data={routeFc.badges}>
              <Lyr id="sm-route-b" type="symbol"
                layout={{ 'icon-image': ['get', 'img'], 'icon-offset': ['array', 'number', 2, ['get', 'off']] as any, 'icon-allow-overlap': true, 'icon-ignore-placement': true,
                          'text-field': ['get', 't'], 'text-font': FONT_B, 'text-size': 10, 'text-offset': ['array', 'number', 2, ['get', 'toff']] as any, 'text-allow-overlap': true, 'text-ignore-placement': true }}
                paint={{ 'text-color': ['get', 'tc'] }} />
            </Src>
          </>
        )}
        <Src id="sm-rx" data={rxFc}>
          <Lyr id="sm-rx" type="symbol" layout={{ 'icon-image': 'rx', 'icon-anchor': 'bottom', 'icon-allow-overlap': true, 'icon-ignore-placement': true }} />
        </Src>
      </MLMap>
      {cur && <PopCardView card={cur.card} at={cardAt} area={area} w={size.current.w} h={size.current.h} onKey={onCardKey} onClose={closeCard} />}
      {/* ★★ the tier's ceiling, said on the map — never a silent cut (the LIST keeps every row) */}
      {!!budgetWords && <View pointerEvents="none" style={[st.note, { top: area.t }]}><Text style={st.noteTxt}>{budgetWords}</Text></View>}
    </View>
  );
});
export default React.memo(NativeSpotMap);

function nightFcOf(): GeoJSON.FeatureCollection {
  return { type: 'FeatureCollection', features: [{ type: 'Feature', properties: {}, geometry: { type: 'Polygon', coordinates: [nightRing(new Date())] } }] };
}
export { spotKeyOf };
export type { MapSpot, AprsPt, BcnPt };

const MONO = Platform.select({ ios: 'Menlo', android: 'monospace', default: 'monospace' });
const st = StyleSheet.create({
  note: { position: 'absolute', alignSelf: 'center', backgroundColor: 'rgba(10,14,20,0.9)', paddingVertical: 6, paddingHorizontal: 10, borderRadius: 6 },
  noteTxt: { color: '#dfe7ef', fontFamily: MONO, fontSize: 12 },
});
